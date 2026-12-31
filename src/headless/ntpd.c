/* ntpd.c — see ntpd.h; docs/NTP.md.
 *
 * One socket for both IPs, one thread. A question's arrival is the kernel's
 * stamp, taken over to the raw clock; its answer leaves from the address it
 * was sent to (this computer may have several).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "ntpd.h"

#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "json.h"
#include "timesig.h"

#define NTP_UNIX    2208988800.0        /* 1900 → 1970, s                         */
#define PRECISION   (-19)               /* 2 µs: what reading the clock takes     */
#define RETRY_US    (60 * (gint64)G_USEC_PER_SEC)
#define CLIENTS_MAX 512u                /* addresses remembered                   */
#define KEEP_US     (24 * 3600 * (gint64)G_USEC_PER_SEC)
#define HOUR_US     (3600 * (gint64)G_USEC_PER_SEC)
#define BURST       24.0                /* questions at once from one address …   */
#define PER_S       2.0                 /* … and then so many a second            */
#define ALL_PER_S   400u                /* all together                           */

typedef struct {
  guint64 n;                            /* answered                               */
  gint64  first, last;                  /* monotonic                              */
  gint64  last_real;
  double  left;                         /* of the burst                           */
  gint64  left_at;
  guint8  version;
} Client;

struct _SkimHdNtpd {
  SkimHdNtpdConfig cfg;
  GThread    *thread;
  gint        stop;
  GMutex      lock;                     /* what follows: the JSON reads it        */
  gboolean    up, denied;               /* denied: the port wants a right         */
  char       *why;
  GHashTable *clients;                  /* address text → Client                  */
  guint64     asked, refused;
};

static gint64 ts_us(const struct timespec *t) { return (gint64)t->tv_sec * G_USEC_PER_SEC + t->tv_nsec / 1000; }

/* ---- the packet ------------------------------------------------------------------------------ */

static void put32(guint8 *p, guint32 v) {
  p[0] = (guint8)(v >> 24);
  p[1] = (guint8)(v >> 16);
  p[2] = (guint8)(v >> 8);
  p[3] = (guint8)v;
}

static void put_time(guint8 *p, double unix_us) {        /* 32.32 s since 1900, its era left out */
  const double us = floor(unix_us), s = floor(us / 1e6), f = (unix_us - s * 1e6) / 1e6;
  put32(p, (guint32)(guint64)(s + NTP_UNIX));
  put32(p + 4, (guint32)CLAMP(f * 4294967296.0, 0.0, 4294967295.0));
}

gboolean skim_ntp_answer(const guint8 *q, gsize n, const SkimNtpTime *rx, double tx_us, guint8 o[SKIM_NTP_LEN]) {
  if (n < SKIM_NTP_LEN) { return FALSE; }
  const guint vn = (q[0] >> 3) & 7;
  if ((q[0] & 7) != 3 || vn < 1 || vn > 4) { return FALSE; }
  memset(o, 0, SKIM_NTP_LEN);
  o[0] = (guint8)((!rx->on ? 3u : rx->leap ? 1u : 0u) << 6 | vn << 3 | 4u);
  o[1] = rx->on ? 1 : 0;                /* 0 = 16, not synchronised (RFC 5905)    */
  o[2] = (guint8)CLAMP((gint8)q[2], 4, 17);
  o[3] = (guint8)(gint8)PRECISION;
  put32(o + 8, (guint32)CLAMP(rx->disp_us * 65536e-6, 1.0, 4294967295.0));   /* the root delay stays 0 */
  memcpy(o + 12, rx->on ? rx->refid : "INIT", 4);
  if (rx->on) { put_time(o + 16, rx->ref_us); }
  memcpy(o + 24, q + 40, 8);            /* the client's own stamp back to it      */
  put_time(o + 32, rx->utc_us);
  put_time(o + 40, tx_us);
  return TRUE;
}

/* ---- who is answered --------------------------------------------------------------------------- */

static gboolean addr_private(const struct in6_addr *a) {
  if (IN6_IS_ADDR_V4MAPPED(a)) {
    const guint8 *b = a->s6_addr + 12;
    return b[0] == 127 || b[0] == 10 || (b[0] == 172 && (b[1] & 0xf0) == 16) || (b[0] == 192 && b[1] == 168) ||
           (b[0] == 169 && b[1] == 254);
  }
  return IN6_IS_ADDR_LOOPBACK(a) || IN6_IS_ADDR_LINKLOCAL(a) || (a->s6_addr[0] & 0xfe) == 0xfc;
}

static gboolean addr_self(const struct in6_addr *a) {
  return IN6_IS_ADDR_LOOPBACK(a) || (IN6_IS_ADDR_V4MAPPED(a) && a->s6_addr[12] == 127);
}

/* room for one more: those of over a day ago go, else the one heard longest
 * ago — made-up addresses never keep a new client out */
static void client_room(SkimHdNtpd *n, gint64 now) {
  if (g_hash_table_size(n->clients) < CLIENTS_MAX) { return; }
  GHashTableIter it;
  gpointer k, v, oldest = NULL;
  gint64 at = G_MAXINT64;
  g_hash_table_iter_init(&it, n->clients);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const gint64 last = ((Client *)v)->last;
    if (now - last > KEEP_US) { g_hash_table_iter_remove(&it); continue; }
    if (last < at) { at = last; oldest = k; }
  }
  if (g_hash_table_size(n->clients) >= CLIENTS_MAX) { g_hash_table_remove(n->clients, oldest); }
}

/* n->lock held: may this address have an answer now? */
static gboolean client_may(SkimHdNtpd *n, const struct in6_addr *a, guint8 version, gint64 now) {
  char txt[INET6_ADDRSTRLEN];
  if (IN6_IS_ADDR_V4MAPPED(a)) {
    inet_ntop(AF_INET, a->s6_addr + 12, txt, sizeof txt);
  } else {
    inet_ntop(AF_INET6, a, txt, sizeof txt);
  }
  Client *c = g_hash_table_lookup(n->clients, txt);
  if (!c) {
    client_room(n, now);
    c = g_new0(Client, 1);
    c->first = c->left_at = now;
    c->left = BURST;
    g_hash_table_insert(n->clients, g_strdup(txt), c);
  }
  c->left = MIN(BURST, c->left + PER_S * (double)(now - c->left_at) * 1e-6);
  c->left_at = c->last = now;
  c->last_real = g_get_real_time();
  c->version = version;
  if (c->left < 1) { return FALSE; }
  c->left -= 1;
  c->n++;
  return TRUE;
}

/* ---- the socket -------------------------------------------------------------------------------- */

static void say_state(SkimHdNtpd *n, gboolean up, gboolean denied, const char *why) {
  g_mutex_lock(&n->lock);
  n->up = up;
  n->denied = denied;
  if (g_strcmp0(n->why, why) != 0) {
    g_free(n->why);
    n->why = g_strdup(why);
    if (why) { g_warning("ntp: %s", why); }
  }
  g_mutex_unlock(&n->lock);
}

static int sock_open(SkimHdNtpd *n) {
  int fam = AF_INET6, fd = socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0), r = -1;
  const int one = 1, off = 0;
  if (fd >= 0) {
    setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof off);
    const struct sockaddr_in6 a = { .sin6_family = AF_INET6, .sin6_port = htons(n->cfg.port), .sin6_addr = in6addr_any };
    r = bind(fd, (const struct sockaddr *)&a, sizeof a);
    if (r < 0 && errno == EADDRNOTAVAIL) {               /* IPv6 is off here       */
      close(fd);
      fd = -1;
    }
  }
  if (fd < 0) {
    fam = AF_INET;
    fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    const struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(n->cfg.port), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (fd >= 0) { r = bind(fd, (const struct sockaddr *)&a, sizeof a); }
  }
  if (fd < 0 || r < 0) {
    const int e = errno;
    char *why = e == EACCES ? g_strdup_printf("UDP port %u needs a right this service does not have", n->cfg.port)
              : e == EADDRINUSE ? g_strdup_printf("UDP port %u is taken: another NTP server runs on this computer", n->cfg.port)
                                : g_strdup_printf("UDP port %u: %s", n->cfg.port, g_strerror(e));
    say_state(n, FALSE, e == EACCES, why);
    g_free(why);
    if (fd >= 0) { close(fd); }
    return -1;
  }
  setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPNS, &one, sizeof one);
  if (fam == AF_INET6) {
    setsockopt(fd, IPPROTO_IPV6, IPV6_RECVPKTINFO, &one, sizeof one);
  }
  setsockopt(fd, IPPROTO_IP, IP_PKTINFO, &one, sizeof one);
  say_state(n, TRUE, FALSE, NULL);
  g_message("ntp: UDP %u answers the home network with the averaged long-wave time%s", n->cfg.port,
            n->cfg.this_pc ? " — the test signal's, so this computer alone" : "");
  return fd;
}

static void one_question(SkimHdNtpd *n, int fd, struct msghdr *mh, const guint8 *q, gsize len, const struct sockaddr_storage *from,
                         guint *budget) {
  struct in6_addr who;
  if (from->ss_family == AF_INET6) {
    who = ((const struct sockaddr_in6 *)from)->sin6_addr;
  } else {
    memset(&who, 0, sizeof who);
    who.s6_addr[10] = who.s6_addr[11] = 0xff;
    memcpy(who.s6_addr + 12, &((const struct sockaddr_in *)from)->sin_addr, 4);
  }
  const gint64 now = g_get_monotonic_time();
  gboolean ok = len >= SKIM_NTP_LEN && (q[0] & 7) == 3 && (n->cfg.this_pc ? addr_self(&who) : addr_private(&who)) && *budget;
  g_mutex_lock(&n->lock);
  n->asked++;
  ok = ok && client_may(n, &who, (q[0] >> 3) & 7, now);
  if (!ok) { n->refused++; }
  g_mutex_unlock(&n->lock);
  if (!ok) { return; }
  (*budget)--;

  /* when it came: the kernel's stamp is by the clock NTP sets — how long ago
   * that was, off the raw clock now */
  struct timespec real;
  const gint64 raw = skim_timesig_raw_us();
  clock_gettime(CLOCK_REALTIME, &real);
  gint64 ago = 0;
  union { char b[CMSG_SPACE(sizeof(struct in6_pktinfo)) + CMSG_SPACE(sizeof(struct in_pktinfo))]; struct cmsghdr a; } ctl;
  memset(&ctl, 0, sizeof ctl);
  gsize clen = 0;
  for (struct cmsghdr *c = CMSG_FIRSTHDR(mh); c; c = CMSG_NXTHDR(mh, c)) {
    if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_TIMESTAMPNS) {
      struct timespec t;
      memcpy(&t, CMSG_DATA(c), sizeof t);
      ago = CLAMP(ts_us(&real) - ts_us(&t), 0, 100000);
    } else if (c->cmsg_level == IPPROTO_IPV6 && c->cmsg_type == IPV6_PKTINFO) {
      struct in6_pktinfo pi;
      memcpy(&pi, CMSG_DATA(c), sizeof pi);
      if (IN6_IS_ADDR_MULTICAST(&pi.ipi6_addr)) { return; }
      if (!IN6_IS_ADDR_LINKLOCAL(&pi.ipi6_addr)) { pi.ipi6_ifindex = 0; }
      ctl.a.cmsg_level = IPPROTO_IPV6;
      ctl.a.cmsg_type = IPV6_PKTINFO;
      ctl.a.cmsg_len = CMSG_LEN(sizeof pi);
      memcpy(CMSG_DATA(&ctl.a), &pi, sizeof pi);
      clen = CMSG_SPACE(sizeof pi);
    } else if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO && from->ss_family == AF_INET) {
      struct in_pktinfo pi;
      memcpy(&pi, CMSG_DATA(c), sizeof pi);
      pi.ipi_ifindex = 0;
      ctl.a.cmsg_level = IPPROTO_IP;
      ctl.a.cmsg_type = IP_PKTINFO;
      ctl.a.cmsg_len = CMSG_LEN(sizeof pi);
      memcpy(CMSG_DATA(&ctl.a), &pi, sizeof pi);
      clen = CMSG_SPACE(sizeof pi);
    }
  }
  SkimNtpTime rx = { 0 }, tx = { 0 };
  n->cfg.clock(raw - ago, &rx, n->cfg.user);
  guint8 out[SKIM_NTP_LEN];
  if (!rx.on) { rx.utc_us = tx.utc_us = 0; }
  if (rx.on) { n->cfg.clock(skim_timesig_raw_us(), &tx, n->cfg.user); }
  if (!skim_ntp_answer(q, len, &rx, tx.utc_us, out)) { return; }
  struct iovec iov = { out, sizeof out };
  struct msghdr am = { .msg_name = (void *)from, .msg_namelen = mh->msg_namelen, .msg_iov = &iov, .msg_iovlen = 1,
                       .msg_control = clen ? ctl.b : NULL, .msg_controllen = clen };
  if (sendmsg(fd, &am, MSG_DONTWAIT) < 0 && clen) {      /* from an address that is gone now */
    am.msg_control = NULL;
    am.msg_controllen = 0;
    if (sendmsg(fd, &am, MSG_DONTWAIT) < 0) { return; }
  }
}

static gpointer ntp_thread(gpointer user) {
  SkimHdNtpd *n = user;
  int fd = -1;
  gint64 again = 0, sec = 0;
  guint budget = ALL_PER_S;
  while (!g_atomic_int_get(&n->stop)) {
    const gint64 now = g_get_monotonic_time();
    if (fd < 0 && now >= again) {
      fd = sock_open(n);
      again = now + RETRY_US;
    }
    if (fd < 0) {
      g_usleep(200000);
      continue;
    }
    struct pollfd p = { .fd = fd, .events = POLLIN };
    if (poll(&p, 1, 250) <= 0) { continue; }
    if (g_get_monotonic_time() - sec > G_USEC_PER_SEC) {
      sec = g_get_monotonic_time();
      budget = ALL_PER_S;
    }
    for (guint k = 0; k < 64; k++) {
      guint8 q[128];
      union { char b[256]; struct cmsghdr a; } ctl;
      struct sockaddr_storage from;
      struct iovec iov = { q, sizeof q };
      struct msghdr mh = { .msg_name = &from, .msg_namelen = sizeof from, .msg_iov = &iov, .msg_iovlen = 1,
                           .msg_control = ctl.b, .msg_controllen = sizeof ctl.b };
      const gssize got = recvmsg(fd, &mh, MSG_DONTWAIT);
      if (got < 0) { break; }
      one_question(n, fd, &mh, q, (gsize)got, &from, &budget);
    }
  }
  if (fd >= 0) { close(fd); }
  return NULL;
}

/* ---- new, free, what it says -------------------------------------------------------------------- */

SkimHdNtpd *skim_hd_ntpd_new(const SkimHdNtpdConfig *cfg) {
  SkimHdNtpd *n = g_new0(SkimHdNtpd, 1);
  n->cfg = *cfg;
  g_mutex_init(&n->lock);
  n->clients = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  n->thread = g_thread_new("skim-ntp", ntp_thread, n);
  return n;
}

void skim_hd_ntpd_free(SkimHdNtpd *n) {
  if (!n) { return; }
  g_atomic_int_set(&n->stop, 1);
  g_thread_join(n->thread);
  g_hash_table_destroy(n->clients);
  g_free(n->why);
  g_mutex_clear(&n->lock);
  g_free(n);
}

static gint by_last(gconstpointer a, gconstpointer b, gpointer t) {
  const Client *x = g_hash_table_lookup(t, *(char *const *)a), *y = g_hash_table_lookup(t, *(char *const *)b);
  return x->last < y->last ? 1 : x->last > y->last ? -1 : 0;
}

/* The unit of a system service in /proc/self/cgroup ("0::/system.slice/x.service");
 * NULL: none, or a name no shell should get */
static char *system_unit(const char *cgroup) {
  char **l = g_strsplit(cgroup ? cgroup : "", "\n", -1), *unit = NULL;
  for (guint i = 0; l[i] && !unit; i++) {
    const char *p = strchr(l[i], ':');
    p = p ? strchr(p + 1, ':') : NULL;
    if (!p || !g_str_has_prefix(p + 1, "/system.slice/") || !g_str_has_suffix(p, ".service")) { continue; }
    const char *u = strrchr(p, '/') + 1;
    if (strspn(u, G_CSET_A_2_Z G_CSET_a_2_z G_CSET_DIGITS "@._-") == strlen(u) && g_ascii_isalnum(*u)) { unit = g_strdup(u); }
  }
  g_strfreev(l);
  return unit;
}

char *skim_ntp_grant_command(guint port, const char *cgroup) {
  if (port >= 1024) { return NULL; }
  char *u = system_unit(cgroup), *cmd;
  if (u) {
    cmd = g_strdup_printf("sudo mkdir -p /etc/systemd/system/%s.d && "
                          "printf '[Service]\\nCapabilityBoundingSet=CAP_NET_BIND_SERVICE\\nAmbientCapabilities=CAP_NET_BIND_SERVICE\\n' | "
                          "sudo tee /etc/systemd/system/%s.d/ntp.conf >/dev/null && sudo systemctl daemon-reload && sudo systemctl restart %s", u, u, u);
  } else {
    cmd = g_strdup_printf("echo net.ipv4.ip_unprivileged_port_start=%u | sudo tee /etc/sysctl.d/60-ionospotter-ntp.conf && "
                          "sudo sysctl -p /etc/sysctl.d/60-ionospotter-ntp.conf", port);
  }
  g_free(u);
  return cmd;
}

char *skim_hd_ntpd_grant(SkimHdNtpd *n) {
  if (!n) { return NULL; }
  g_mutex_lock(&n->lock);
  const gboolean denied = n->denied;
  g_mutex_unlock(&n->lock);
  if (!denied) { return NULL; }
  char *cg = NULL;
  g_file_get_contents("/proc/self/cgroup", &cg, NULL, NULL);
  char *cmd = skim_ntp_grant_command(n->cfg.port, cg);
  g_free(cg);
  return cmd;
}

char *skim_hd_ntpd_json(SkimHdNtpd *n, gboolean list) {
  if (!n) { return g_strdup("{\"on\":false}"); }
  SkimNtpTime t = { 0 };
  n->cfg.clock(skim_timesig_raw_us(), &t, n->cfg.user);
  const gint64 now = g_get_monotonic_time();
  GString *o = g_string_new(NULL);
  g_mutex_lock(&n->lock);
  guint live = 0;
  GPtrArray *a = g_ptr_array_new();
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, n->clients);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    live += now - ((Client *)v)->last < HOUR_US;
    g_ptr_array_add(a, k);
  }
  g_string_append_printf(o, "{\"on\":true,\"port\":%u,\"up\":%s,\"why\":", n->cfg.port, n->up ? "true" : "false");
  if (n->why) {
    char *w = skim_json_str(n->why);
    g_string_append_printf(o, "\"%s\"", w);
    g_free(w);
  } else {
    g_string_append(o, "null");
  }
  g_string_append_printf(o, ",\"this_pc\":%s,\"synced\":%s,\"clients\":%u,\"asked\":%" G_GUINT64_FORMAT ",\"refused\":%" G_GUINT64_FORMAT,
                         n->cfg.this_pc ? "true" : "false", t.on ? "true" : "false", live, n->asked, n->refused);
  if (t.on) { g_string_append_printf(o, ",\"refid\":\"%s\",\"disp_us\":%.0f", t.refid, t.disp_us); }
  if (list) {
    g_ptr_array_sort_with_data(a, by_last, n->clients);
    g_string_append(o, ",\"list\":[");
    for (guint i = 0; i < MIN(a->len, 100u); i++) {
      const Client *c = g_hash_table_lookup(n->clients, a->pdata[i]);
      g_string_append_printf(o, "%s{\"addr\":\"%s\",\"n\":%" G_GUINT64_FORMAT ",\"last\":%" G_GINT64_FORMAT ",\"v\":%u}", i ? "," : "",
                             (const char *)a->pdata[i], c->n, c->last_real / 1000, c->version);
    }
    g_string_append_c(o, ']');
  }
  g_string_append_c(o, '}');
  g_mutex_unlock(&n->lock);
  g_ptr_array_free(a, TRUE);
  return g_string_free(o, FALSE);
}
