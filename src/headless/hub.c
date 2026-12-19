/* hub.c — see hub.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA.
 *
 * The accept side is a GThreadedSocketService on the hub's own context
 * thread; each connection runs in a service thread of its own (link_run):
 * the handshake, then a loop that writes the queued IQ blocks and reads the
 * worker's lines. push() converts a block to int24 once and queues it on
 * the link that has the band; it never blocks.
 */
#include "hub.h"

#include <gio/gio.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "json.h"
#include "web.h"

#define WORKER_QUEUE_S  2.0          /* the most IQ a link may hold back     */
#define HELLO_WAIT_S    5
#define SEND_WAIT_S     5            /* a worker that takes nothing that long is gone */

typedef struct {
  SkimHdHub    *hub;
  char          name[40];
  char          addr[64];
  GSocket      *sock;                /* borrowed from the connection         */
  gboolean      assigned;            /* got a CONFIG                         */
  gboolean      auto_join;           /* HELLO auto=1: a helper that joined   */
  gboolean      files;               /* HELLO files=1: takes file frames     */
  gboolean      ab;                  /* HELLO ab=1: takes a phased band's A and B */
  gboolean      takes_ctl;           /* HELLO ctl=1: takes control frames    */
  GQueue        ctl;                 /* GBytes: file frames, never dropped   */
  int           k_of[SKIM_HD_MAX_BANDS];   /* hub band → fragment index, -1  */
  GMutex        lock;                /* queue, counters, status              */
  GCond         cond;
  GQueue        queue;               /* GBytes                               */
  gsize         queued, cap;
  guint64       seq[SKIM_HD_MAX_BANDS];
  guint64       dropped, sent_bytes, spots;
  guint64       sent_prev;
  gint64        sent_prev_us;
  double        mbps;
  char         *status_json;
  int           active[SKIM_HD_MAX_BANDS][2];
  gboolean      dead;
} Link;

struct _SkimHdHub {
  GMainContext    *ctx;
  GMainLoop       *loop;
  GThread         *thread;
  GSocketService  *svc;
  guint16          port;
  char           **allow;
  char             band_worker[SKIM_HD_MAX_BANDS][32];
  guint            band_rate[SKIM_HD_MAX_BANDS];
  gboolean         band_phased[SKIM_HD_MAX_BANDS];   /* two antennas (ip=ab, in=12) */
  char             band_name[SKIM_HD_MAX_BANDS][24];
  Link            *held[SKIM_HD_MAX_BANDS];   /* an offered band's helper (lock) */
  guint            nb;
  SkimHdHubAssign  assign;
  SkimHdHubSpot    spot;
  gpointer         user;
  SkimHdHubLine    line_cb;          /* every other line (set before a link) */
  gpointer         line_user;
  SkimHdHubJoined  joined_cb;        /* a worker that takes files connected  */
  gpointer         joined_user;
  GMutex           lock;             /* links                                */
  GPtrArray       *links;            /* Link*                                */
  volatile gint    stopping;
  volatile gint    running;          /* link threads inside link_run         */
};

/* ---- the link's thread ----------------------------------------------------------- */

static gboolean send_all(GSocket *s, const char *p, gsize n) {
  while (n) {
    const gssize w = g_socket_send(s, p, n, NULL, NULL);
    if (w <= 0) { return FALSE; }
    p += w;
    n -= (gsize)w;
  }
  return TRUE;
}

static gboolean send_str(GSocket *s, const char *str) { return send_all(s, str, strlen(str)); }

/* A line from the socket (blocking with the socket's timeout); NULL on EOF. */
static char *read_line(GSocket *s, GString *buf) {
  for (;;) {
    char *nl = strchr(buf->str, '\n');
    if (nl) {
      char *line = g_strndup(buf->str, (gsize)(nl - buf->str));
      g_string_erase(buf, 0, (gssize)(nl - buf->str) + 1);
      g_strchomp(line);
      return line;
    }
    if (buf->len > 1 << 20) { return NULL; }             /* no line that long */
    char tmp[4096];
    const gssize n = g_socket_receive(s, tmp, sizeof(tmp), NULL, NULL);
    if (n <= 0) { return NULL; }
    g_string_append_len(buf, tmp, n);
  }
}

/* A worker's line (its thread). */
static void link_line(Link *l, const char *line, char **names) {
  SkimHdHub *h = l->hub;
  if (g_str_has_prefix(line, "SPOT ")) {
    char call[24], mode[12];
    double f, snr, speed;
    if (sscanf(line + 5, "%23s %11s %lf %lf %lf", call, mode, &f, &snr, &speed) == 5) {
      g_mutex_lock(&l->lock);
      l->spots++;
      g_mutex_unlock(&l->lock);
      h->spot(l->name, call, mode, f, snr, speed, h->user);
    }
  } else if (g_str_has_prefix(line, "STAT ")) {
    char band[24], mode[8];
    unsigned dec, act, st, sp;
    if (sscanf(line + 5, "%23s %7s %u %u %u %u", band, mode, &dec, &act, &st, &sp) == 6) {
      for (guint b = 0; b < h->nb; b++) {
        if (l->k_of[b] >= 0 && names[b] && strcmp(names[b], band) == 0) {
          g_mutex_lock(&l->lock);
          l->active[b][strcmp(mode, "rtty") == 0] = (int)act;
          g_mutex_unlock(&l->lock);
        }
      }
    }
  } else if (g_str_has_prefix(line, "STATUS {")) {
    g_mutex_lock(&l->lock);
    g_free(l->status_json);
    l->status_json = g_strdup(line + 7);
    g_mutex_unlock(&l->lock);
  } else {
    if (g_str_has_prefix(line, "SPOTX ")) {
      g_mutex_lock(&l->lock);
      l->spots++;
      g_mutex_unlock(&l->lock);
    }
    if (h->line_cb) { h->line_cb(l->name, line, h->line_user); }
  }
}

static gboolean is_offer(const SkimHdHub *h, guint b) {
  return strcmp(h->band_worker[b], SKIM_HD_HUB_AUTO) == 0;
}

/* The bands for a HELLO (h->lock held): those named for it, and for a helper
 * (auto=1) up to want free offered bands — the ones in prefer first, then in
 * band order. A worker that takes several rates (HELLO rates=1, 2026-12-17)
 * gets them at their own rates; an older one at the rate of the first band
 * it has only (its config takes one). The offered ones are marked held by l
 * at once, so two helpers never take one band. */
static guint32 pick_bands(SkimHdHub *h, Link *l, const char *name, gboolean helper, guint want,
                          char **prefer, gboolean rates) {
  guint32 m = 0;
  guint rate = 0;
  for (guint b = 0; b < h->nb; b++) {
    if (strcmp(h->band_worker[b], name) == 0) {
      if (!rate) { rate = h->band_rate[b]; }
      if (rates || h->band_rate[b] == rate) { m |= 1u << b; }
    }
  }
  if (!helper) { return m; }
  guint got = 0;
  for (int pass = 0; pass < 2; pass++) {
    for (guint b = 0; b < h->nb && (!want || got < want); b++) {
      if (!is_offer(h, b) || h->held[b] || (m & (1u << b))) { continue; }
      if (pass == 0 && !(prefer && g_strv_contains((const char *const *)prefer, h->band_name[b]))) {
        continue;
      }
      if (!rates && rate && h->band_rate[b] != rate) { continue; }
      if (!rate) { rate = h->band_rate[b]; }
      h->held[b] = l;
      m |= 1u << b;
      got++;
    }
  }
  return m;
}

static void link_free(Link *l) {
  GBytes *b;
  while ((b = g_queue_pop_head(&l->queue))) { g_bytes_unref(b); }
  while ((b = g_queue_pop_head(&l->ctl))) { g_bytes_unref(b); }
  g_mutex_clear(&l->lock);
  g_cond_clear(&l->cond);
  g_free(l->status_json);
  g_free(l);
}

static gboolean link_run(GThreadedSocketService *svc, GSocketConnection *conn,
                         GObject *src, gpointer data) {
  (void)svc; (void)src;
  SkimHdHub *h = data;
  g_atomic_int_inc(&h->running);
  GSocket *sock = g_socket_connection_get_socket(conn);
  GSocketAddress *ra = g_socket_connection_get_remote_address(conn, NULL);
  GInetAddress *ia = ra && G_IS_INET_SOCKET_ADDRESS(ra)
                         ? g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(ra)) : NULL;
  char *addr = ia ? g_inet_address_to_string(ia) : g_strdup("?");
  const gboolean ok_addr = ia && skim_hd_web_addr_allowed((const char *const *)h->allow, ia);
  g_clear_object(&ra);
  g_socket_set_timeout(sock, HELLO_WAIT_S);
  GString *rx = g_string_new(NULL);
  char *hello = ok_addr ? read_line(sock, rx) : NULL;
  char name[40] = "", pref[256] = "";
  const char *np = hello ? strstr(hello, " name=") : NULL;
  if (np) { sscanf(np + 6, "%39[A-Za-z0-9._-]", name); }
  /* a helper that joined by itself: auto=1, want=<bands, 0 = all>, prefer=<b,b> */
  const gboolean helper = hello && strstr(hello, " auto=1") != NULL;
  const gboolean files = hello && strstr(hello, " files=1") != NULL;
  const gboolean ab = hello && strstr(hello, " ab=1") != NULL;   /* a phased band's A and B */
  const gboolean ctl = hello && strstr(hello, " ctl=1") != NULL;  /* control frames (SKCT) */
  const gboolean rates = hello && strstr(hello, " rates=1") != NULL;   /* bands of several rates */
  const gboolean ver = hello && strstr(hello, " ver=1") != NULL;       /* the hub's version, to follow */
  guint want = 0;
  const char *wp = hello ? strstr(hello, " want=") : NULL;
  if (wp) { want = (guint)g_ascii_strtoull(wp + 6, NULL, 10); }
  const char *pp = hello ? strstr(hello, " prefer=") : NULL;
  if (pp) { sscanf(pp + 8, "%255[A-Za-z0-9._,-]", pref); }
  if (!ok_addr) {
    send_str(sock, SKIM_HD_HUB_PROTO " REFUSED this address may not connect ([hub] allow)\n");
    g_message("hub: %s refused ([hub] allow)", addr);
  } else if (!hello || !g_str_has_prefix(hello, SKIM_HD_HUB_PROTO " HELLO") || !name[0]) {
    send_str(sock, SKIM_HD_HUB_PROTO " REFUSED no HELLO name=…\n");
  } else if (strcmp(name, SKIM_HD_HUB_AUTO) == 0) {
    send_str(sock, SKIM_HD_HUB_PROTO " REFUSED \"" SKIM_HD_HUB_AUTO "\" names the offered bands, no worker\n");
  } else {
    Link *l = g_new0(Link, 1);
    g_strlcpy(l->name, name, sizeof(l->name));        /* held[] names it at once */
    char **prefer = pref[0] ? g_strsplit(pref, ",", -1) : NULL;
    g_mutex_lock(&h->lock);
    gboolean dup = FALSE;
    for (guint i = 0; i < h->links->len && !dup; i++) {
      const Link *o = h->links->pdata[i];
      dup = !o->dead && strcmp(o->name, name) == 0;
    }
    const guint32 mask = dup ? 0 : pick_bands(h, l, name, helper, want, prefer, rates);
    GString *left = g_string_new(NULL);       /* named for it, another rate: an older worker's */
    for (guint b = 0; !dup && b < h->nb; b++) {
      if (strcmp(h->band_worker[b], name) == 0 && !(mask & (1u << b))) {
        g_string_append_printf(left, "%s%s (%u kHz)", left->len ? ", " : "", h->band_name[b], h->band_rate[b] / 1000);
      }
    }
    g_mutex_unlock(&h->lock);
    g_strfreev(prefer);
    char *frag = dup || !mask ? NULL : h->assign(name, mask, ab, h->user);
    if (dup) {
      g_free(l);
      send_str(sock, SKIM_HD_HUB_PROTO " REFUSED a worker of that name is connected already\n");
      g_message("hub: %s from %s refused — that name is connected already", name, addr);
    } else {
      l->hub = h;
      l->auto_join = helper;
      l->files = files;
      l->ab = ab;
      l->takes_ctl = ctl;
      g_queue_init(&l->ctl);
      g_strlcpy(l->name, name, sizeof(l->name));
      g_strlcpy(l->addr, addr, sizeof(l->addr));
      l->sock = sock;
      g_mutex_init(&l->lock);
      g_cond_init(&l->cond);
      g_queue_init(&l->queue);
      for (guint b = 0; b < SKIM_HD_MAX_BANDS; b++) {
        l->k_of[b] = -1;
        l->active[b][0] = l->active[b][1] = -1;
      }
      char *names[SKIM_HD_MAX_BANDS] = { NULL };
      guint k = 0;
      double bps = 0;                          /* its bands' bytes a second */
      /* the fragment lists the bands in mask in hub order: the k-th of
       * them is the worker's band k (and its name, for STAT lines) */
      if (frag) {
        SkimHdConfig fc;
        if (skim_hd_config_parse(&fc, frag, strlen(frag), "fragment", NULL)) {
          for (guint b = 0; b < h->nb && k < fc.nb; b++) {
            if (mask & (1u << b)) {
              names[b] = g_strdup(fc.band[k].name);
              bps += (double)fc.band[k].rate * (ab && h->band_phased[b] ? 12 : 6);
              l->k_of[b] = (int)k++;
              if (!ab && h->band_phased[b]) {
                g_warning("hub: %s takes one antenna only (an older version) — %s goes to it "
                          "unphased, as antenna A alone; update it to phase the band there",
                          name, h->band_name[b]);
              }
            }
          }
          skim_hd_config_clear(&fc);
        }
        l->assigned = k > 0;
      }
      /* the queue holds WORKER_QUEUE_S of its bands, each at its rate: frames
       * × 6 bytes (12 a phased band's, A and B) + headers */
      l->cap = (gsize)(WORKER_QUEUE_S * MAX(bps, 96000.0 * 6)) + 64 * 1024;
      /* the hub's version to a worker that asks (HELLO ver=1, 2026-12-19): it
       * installs it ([update] follow_hub). An older one reads "CONFIG <n>" by
       * sscanf and "NONE" whole — it gets the words of before. */
      const char *vt = ver ? " version=" SKIMMER_VERSION : "";
      char *head = frag ? g_strdup_printf(SKIM_HD_HUB_PROTO " CONFIG %zu%s\n", strlen(frag), vt)
                        : g_strdup_printf(SKIM_HD_HUB_PROTO " NONE%s\n", vt);
      gboolean alive = send_str(sock, head) && (!frag || send_str(sock, frag));
      g_free(head);
      g_message("hub: %s %s from %s %s", helper ? "helper" : "worker", name, addr,
                !alive ? "lost at once" : k ? "connected" : "connected, nothing assigned to it");
      if (left->len) {
        g_warning("hub: %s takes one rate only (an older version) — %s not sent to it; update it "
                  "to decode bands of several rates", name, left->str);
      }
      g_mutex_lock(&h->lock);
      g_ptr_array_add(h->links, l);
      g_mutex_unlock(&h->lock);
      g_socket_set_timeout(sock, SEND_WAIT_S);
      l->sent_prev_us = g_get_monotonic_time();
      if (alive && files && h->joined_cb) { h->joined_cb(name, h->joined_user); }   /* its files */
      while (alive && !g_atomic_int_get(&h->stopping)) {
        g_mutex_lock(&l->lock);
        if (!l->queue.length && !l->ctl.length) {
          g_cond_wait_until(&l->cond, &l->lock, g_get_monotonic_time() + 100 * 1000);
        }
        GQueue out = l->ctl;                 /* the files first, then the IQ, */
        g_queue_init(&l->ctl);               /* all taken, written unlocked   */
        for (GList *q = l->queue.head; q; q = q->next) { g_queue_push_tail(&out, q->data); }
        g_queue_clear(&l->queue);
        l->queued = 0;
        g_mutex_unlock(&l->lock);
        GBytes *b;
        while ((b = g_queue_pop_head(&out))) {
          gsize n = 0;
          const char *p = g_bytes_get_data(b, &n);
          if (alive && !send_all(sock, p, n)) { alive = FALSE; }
          if (alive) {
            g_mutex_lock(&l->lock);
            l->sent_bytes += n;
            g_mutex_unlock(&l->lock);
          }
          g_bytes_unref(b);
        }
        /* the worker's lines, as far as they are here */
        while (alive && g_socket_condition_check(sock, G_IO_IN | G_IO_HUP | G_IO_ERR)) {
          char tmp[4096];
          GError *e = NULL;
          const gssize n = g_socket_receive_with_blocking(sock, tmp, sizeof(tmp), FALSE, NULL, &e);
          if (n <= 0) {
            if (!g_error_matches(e, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) { alive = FALSE; }
            g_clear_error(&e);
            break;
          }
          const gsize was = rx->len;                 /* a long line: look at what came only */
          g_string_append_len(rx, tmp, n);
          char *nl = memchr(rx->str + was, '\n', rx->len - was);
          while (nl) {
            *nl = '\0';
            char *line = g_strdup(rx->str);
            g_string_erase(rx, 0, (gssize)(nl - rx->str) + 1);
            g_strchomp(line);
            link_line(l, line, names);
            g_free(line);
            nl = memchr(rx->str, '\n', rx->len);
          }
          if (rx->len > 1 << 20) { alive = FALSE; }
        }
      }
      if (!g_atomic_int_get(&h->stopping)) { g_message("hub: worker %s (%s) gone", name, addr); }
      g_mutex_lock(&h->lock);
      g_ptr_array_remove(h->links, l);
      for (guint b = 0; b < h->nb; b++) {          /* its offered bands are free again */
        if (h->held[b] == l) { h->held[b] = NULL; }
      }
      g_mutex_unlock(&h->lock);
      for (guint b = 0; b < SKIM_HD_MAX_BANDS; b++) { g_free(names[b]); }
      link_free(l);
    }
    g_free(frag);
    g_string_free(left, TRUE);
  }
  g_free(hello);
  g_string_free(rx, TRUE);
  g_free(addr);
  g_io_stream_close(G_IO_STREAM(conn), NULL, NULL);
  g_atomic_int_add(&h->running, -1);
  return TRUE;
}

/* ---- push (the source's thread) ------------------------------------------------- */

static inline void put24(guint8 *p, float v) {
  float x = v * SKIM_HD_HUB_FULLSCALE;
  x = x > 8388607.0f ? 8388607.0f : x < -8388608.0f ? -8388608.0f : x;
  const gint32 i = (gint32)lrintf(x);
  p[0] = (guint8)(i & 0xff);
  p[1] = (guint8)((i >> 8) & 0xff);
  p[2] = (guint8)((i >> 16) & 0xff);
}

void skim_hd_hub_push(SkimHdHub *h, guint band, const float *iq, const float *iq_b, guint n,
                      double rate, double centre_hz, gboolean tx) {
  if (band >= h->nb || !h->band_worker[band][0]) { return; }
  g_mutex_lock(&h->lock);
  for (guint i = 0; i < h->links->len; i++) {
    Link *l = h->links->pdata[i];
    const int k = l->k_of[band];
    if (k < 0) { continue; }
    /* a phased band's A and B to a worker that phases it (ab=1) */
    const gboolean two = iq_b && l->ab && h->band_phased[band];
    const gsize len = SKIM_HD_HUB_HDR + (gsize)n * (two ? 12 : 6);
    g_mutex_lock(&l->lock);
    const guint64 seq = l->seq[band];
    l->seq[band] += n;
    if (l->queued + len > l->cap) {          /* the worker lags: drop, count  */
      l->dropped += n;
      g_mutex_unlock(&l->lock);
      continue;
    }
    g_mutex_unlock(&l->lock);
    guint8 *buf = g_malloc(len);
    const guint32 magic = GUINT32_TO_LE(SKIM_HD_HUB_MAGIC), fr = GUINT32_TO_LE(n),
                  rt = GUINT32_TO_LE((guint32)rate);
    const guint64 sq = GUINT64_TO_LE(seq);
    union { double d; guint64 u; } c = { .d = centre_hz };
    const guint64 cu = GUINT64_TO_LE(c.u);
    memset(buf, 0, SKIM_HD_HUB_HDR);
    memcpy(buf, &magic, 4);
    buf[4] = (guint8)k;
    buf[5] = (guint8)((tx ? SKIM_HD_HUB_F_TX : 0) | (two ? SKIM_HD_HUB_F_AB : 0));
    memcpy(buf + 8, &fr, 4);
    memcpy(buf + 12, &rt, 4);
    memcpy(buf + 16, &sq, 8);
    memcpy(buf + 24, &cu, 8);
    guint8 *p = buf + SKIM_HD_HUB_HDR;
    if (two) {                               /* frame by frame: I_A Q_A I_B Q_B */
      for (guint j = 0; j < n; j++, p += 12) {
        put24(p, iq[2 * j]);
        put24(p + 3, iq[2 * j + 1]);
        put24(p + 6, iq_b[2 * j]);
        put24(p + 9, iq_b[2 * j + 1]);
      }
    } else {
      for (guint j = 0; j < 2 * n; j++, p += 3) { put24(p, iq[j]); }
    }
    g_mutex_lock(&l->lock);
    g_queue_push_tail(&l->queue, g_bytes_new_take(buf, len));
    l->queued += len;
    g_cond_signal(&l->cond);
    g_mutex_unlock(&l->lock);
  }
  g_mutex_unlock(&h->lock);
}

/* ---- the server ------------------------------------------------------------------ */

static gpointer hub_thread(gpointer data) {
  SkimHdHub *h = data;
  g_main_context_push_thread_default(h->ctx);
  g_main_loop_run(h->loop);
  g_main_context_pop_thread_default(h->ctx);
  return NULL;
}

SkimHdHub *skim_hd_hub_new(guint16 port, const char *const *allow, const SkimHdHubBand *bands,
                           guint nb, SkimHdHubAssign assign, SkimHdHubSpot spot, gpointer user,
                           GError **error) {
  SkimHdHub *h = g_new0(SkimHdHub, 1);
  h->allow = g_strdupv((char **)allow);
  h->nb = MIN(nb, (guint)SKIM_HD_MAX_BANDS);
  for (guint b = 0; b < h->nb; b++) {
    g_strlcpy(h->band_worker[b], bands[b].worker ? bands[b].worker : "", 32);
    g_strlcpy(h->band_name[b], bands[b].name ? bands[b].name : "", 24);
    h->band_rate[b] = bands[b].rate;
    h->band_phased[b] = bands[b].phased;
  }
  h->assign = assign;
  h->spot = spot;
  h->user = user;
  g_mutex_init(&h->lock);
  h->links = g_ptr_array_new();
  h->ctx = g_main_context_new();
  h->loop = g_main_loop_new(h->ctx, FALSE);
  g_main_context_push_thread_default(h->ctx);
  h->svc = g_threaded_socket_service_new(SKIM_HD_MAX_BANDS + 4);
  gboolean ok;
  if (port == 0) {
    h->port = g_socket_listener_add_any_inet_port(G_SOCKET_LISTENER(h->svc), NULL, error);
    ok = h->port != 0;
  } else {
    ok = g_socket_listener_add_inet_port(G_SOCKET_LISTENER(h->svc), port, NULL, error);
    h->port = port;
  }
  g_signal_connect(h->svc, "run", G_CALLBACK(link_run), h);
  g_main_context_pop_thread_default(h->ctx);
  if (!ok) {
    g_object_unref(h->svc);
    g_main_loop_unref(h->loop);
    g_main_context_unref(h->ctx);
    g_ptr_array_unref(h->links);
    g_strfreev(h->allow);
    g_free(h);
    return NULL;
  }
  h->thread = g_thread_new("skim-hub", hub_thread, h);
  return h;
}

static gboolean stop_cb(gpointer data) {
  SkimHdHub *h = data;
  g_socket_service_stop(h->svc);
  g_socket_listener_close(G_SOCKET_LISTENER(h->svc));
  g_main_loop_quit(h->loop);
  return G_SOURCE_REMOVE;
}

void skim_hd_hub_free(SkimHdHub *h) {
  if (!h) { return; }
  g_atomic_int_set(&h->stopping, 1);
  g_mutex_lock(&h->lock);
  for (guint i = 0; i < h->links->len; i++) {        /* wake the link threads */
    Link *l = h->links->pdata[i];
    g_socket_shutdown(l->sock, TRUE, TRUE, NULL);
    g_mutex_lock(&l->lock);
    g_cond_signal(&l->cond);
    g_mutex_unlock(&l->lock);
  }
  g_mutex_unlock(&h->lock);
  g_main_context_invoke(h->ctx, stop_cb, h);
  g_thread_join(h->thread);
  /* the link threads end — one still waiting for a HELLO within HELLO_WAIT_S */
  for (int t = 0; t < (HELLO_WAIT_S + 2) * 100 && g_atomic_int_get(&h->running); t++) {
    g_mutex_lock(&h->lock);
    for (guint i = 0; i < h->links->len; i++) {
      g_socket_shutdown(((Link *)h->links->pdata[i])->sock, TRUE, TRUE, NULL);
    }
    g_mutex_unlock(&h->lock);
    g_usleep(10 * 1000);
  }
  g_object_unref(h->svc);                            /* joins its threads     */
  g_main_loop_unref(h->loop);
  g_main_context_unref(h->ctx);
  g_ptr_array_unref(h->links);
  g_mutex_clear(&h->lock);
  g_strfreev(h->allow);
  g_free(h);
}

guint16 skim_hd_hub_port(const SkimHdHub *h) { return h->port; }

void skim_hd_hub_set_line_cb(SkimHdHub *h, SkimHdHubLine cb, gpointer user) {
  h->line_cb = cb;
  h->line_user = user;
}

void skim_hd_hub_set_joined_cb(SkimHdHub *h, SkimHdHubJoined cb, gpointer user) {
  h->joined_cb = cb;
  h->joined_user = user;
}

gboolean skim_hd_hub_send_file(SkimHdHub *h, const char *worker, const char *name, const void *data,
                               gsize len) {
  const gsize nl = strlen(name);
  if (!h || !nl || nl > 128 || len + nl + 1 > SKIM_HD_HUB_FILE_MAX) { return FALSE; }
  const gsize total = SKIM_HD_HUB_HDR + nl + 1 + len;
  guint8 *buf = g_malloc0(total);
  const guint32 magic = GUINT32_TO_LE(SKIM_HD_HUB_FILE_MAGIC), n = GUINT32_TO_LE((guint32)(nl + 1 + len));
  memcpy(buf, &magic, 4);
  memcpy(buf + 8, &n, 4);
  memcpy(buf + SKIM_HD_HUB_HDR, name, nl + 1);
  if (len) { memcpy(buf + SKIM_HD_HUB_HDR + nl + 1, data, len); }
  GBytes *fb = g_bytes_new_take(buf, total);
  gboolean sent = FALSE;
  g_mutex_lock(&h->lock);
  for (guint i = 0; i < h->links->len; i++) {
    Link *l = h->links->pdata[i];
    if (l->dead || !l->files || (worker && strcmp(l->name, worker) != 0)) { continue; }
    g_mutex_lock(&l->lock);
    g_queue_push_tail(&l->ctl, g_bytes_ref(fb));
    g_cond_signal(&l->cond);
    g_mutex_unlock(&l->lock);
    sent = TRUE;
  }
  g_mutex_unlock(&h->lock);
  g_bytes_unref(fb);
  return sent;
}

gboolean skim_hd_hub_send_ctl(SkimHdHub *h, guint band, const char *line) {
  const gsize n = line ? strlen(line) : 0;
  if (!h || band >= h->nb || !n || n > SKIM_HD_HUB_CTL_MAX) { return FALSE; }
  guint8 *buf = g_malloc0(SKIM_HD_HUB_HDR + n);
  const guint32 magic = GUINT32_TO_LE(SKIM_HD_HUB_CTL_MAGIC), nl = GUINT32_TO_LE((guint32)n);
  memcpy(buf, &magic, 4);
  memcpy(buf + 8, &nl, 4);
  memcpy(buf + SKIM_HD_HUB_HDR, line, n);
  GBytes *cb = g_bytes_new_take(buf, SKIM_HD_HUB_HDR + n);
  gboolean sent = FALSE;
  g_mutex_lock(&h->lock);
  for (guint i = 0; i < h->links->len && !sent; i++) {
    Link *l = h->links->pdata[i];
    if (l->dead || !l->takes_ctl || l->k_of[band] < 0) { continue; }
    g_mutex_lock(&l->lock);
    g_queue_push_tail(&l->ctl, g_bytes_ref(cb));
    g_cond_signal(&l->cond);
    g_mutex_unlock(&l->lock);
    sent = TRUE;
  }
  g_mutex_unlock(&h->lock);
  g_bytes_unref(cb);
  return sent;
}

char *skim_hd_hub_json(SkimHdHub *h) {
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"port\":%u,\"workers\":[", h->port);
  const gint64 now = g_get_monotonic_time();
  g_mutex_lock(&h->lock);
  for (guint i = 0; i < h->links->len; i++) {
    Link *l = h->links->pdata[i];
    g_mutex_lock(&l->lock);
    const double dt = (now - l->sent_prev_us) / 1e6;
    if (dt >= 0.5) {
      l->mbps = 8.0 * (double)(l->sent_bytes - l->sent_prev) / dt / 1e6;
      l->sent_prev = l->sent_bytes;
      l->sent_prev_us = now;
    }
    g_string_append_printf(o, "%s{\"name\":\"", i ? "," : "");
    skim_json_append(o, l->name);
    g_string_append(o, "\",\"addr\":\"");
    skim_json_append(o, l->addr);
    g_string_append_printf(o, "\",\"auto\":%s,\"assigned\":%s,\"ab\":%s,\"bands\":[",
                           l->auto_join ? "true" : "false", l->assigned ? "true" : "false",
                           l->ab ? "true" : "false");
    guint n = 0;
    for (guint b = 0; b < h->nb; b++) {
      if (l->k_of[b] >= 0) { g_string_append_printf(o, "%s%u", n++ ? "," : "", b); }
    }
    g_string_append_printf(o, "],\"mbps\":%.2f,\"dropped\":%" G_GUINT64_FORMAT
                           ",\"spots\":%" G_GUINT64_FORMAT ",\"status\":%s}",
                           l->mbps, l->dropped, l->spots, l->status_json ? l->status_json : "null");
    g_mutex_unlock(&l->lock);
  }
  g_string_append(o, "],\"offer\":[");
  guint no = 0;
  for (guint b = 0; b < h->nb; b++) {
    if (!is_offer(h, b)) { continue; }
    g_string_append_printf(o, "%s{\"band\":%u,\"worker\":\"", no++ ? "," : "", b);
    if (h->held[b]) { skim_json_append(o, h->held[b]->name); }
    g_string_append(o, "\"}");
  }
  g_mutex_unlock(&h->lock);
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

gboolean skim_hd_hub_band_holder(SkimHdHub *h, guint band, char *out, gsize size) {
  if (size) { out[0] = '\0'; }
  if (!h || band >= h->nb) { return FALSE; }
  gboolean got = FALSE;
  g_mutex_lock(&h->lock);
  if (h->held[band]) {                               /* an offered band: from its pick on */
    g_strlcpy(out, h->held[band]->name, size);
    got = TRUE;
  }
  for (guint i = 0; i < h->links->len && !got; i++) {
    const Link *l = h->links->pdata[i];
    if (l->k_of[band] >= 0) {
      g_strlcpy(out, l->name, size);
      got = TRUE;
    }
  }
  g_mutex_unlock(&h->lock);
  return got;
}

guint32 skim_hd_hub_offer_free(SkimHdHub *h) {
  guint32 m = 0;
  if (!h) { return 0; }
  g_mutex_lock(&h->lock);
  for (guint b = 0; b < h->nb && b < 32; b++) {
    if (is_offer(h, b) && !h->held[b]) { m |= 1u << b; }
  }
  g_mutex_unlock(&h->lock);
  return m;
}

int skim_hd_hub_band_active(SkimHdHub *h, guint band, guint mode) {
  int v = -1;
  if (band >= h->nb || mode > 1) { return -1; }
  g_mutex_lock(&h->lock);
  for (guint i = 0; i < h->links->len && v < 0; i++) {
    Link *l = h->links->pdata[i];
    if (l->k_of[band] < 0) { continue; }
    g_mutex_lock(&l->lock);
    v = l->active[band][mode];
    g_mutex_unlock(&l->lock);
  }
  g_mutex_unlock(&h->lock);
  return v;
}

char **skim_hd_hub_idle_workers(SkimHdHub *h) {
  GPtrArray *o = g_ptr_array_new();
  g_mutex_lock(&h->lock);
  for (guint i = 0; i < h->links->len; i++) {
    const Link *l = h->links->pdata[i];
    if (!l->assigned) { g_ptr_array_add(o, g_strdup(l->name)); }
  }
  g_mutex_unlock(&h->lock);
  g_ptr_array_add(o, NULL);
  return (char **)g_ptr_array_free(o, FALSE);
}
