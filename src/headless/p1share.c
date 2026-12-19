/* p1share.c — the shared IQ: this PC as a Red Pitaya (p1share.h, docs/SHARE.md).
 *
 * One UDP socket on port 1024, one thread. What a client sees is Pavel
 * Demin's sdr_receiver_hpsdr (rp/agent/p1_wire.h): the discovery reply, EP2
 * taken as he takes it, EP6 in his frames and C&C cycle, a start that
 * streams to whoever sent it. Two things are not his and are on purpose:
 * every client's receivers are its own (address and port — EP2, start and
 * stop from anyone else never touch them), and a discovery says busy only
 * when there is no room.
 *
 * The data: a band's ring is made when a client's receiver first takes the
 * band, and lives as long as this object (the source pushes into it without
 * a lock — two counters, the frames being written and the frames written).
 * A client's receivers on one band read it at one cursor; the cursor starts
 * D behind the newest frame and is moved by the client's own clock: packets
 * at the client's rate, the rate pulled ±ADJ_MAX by how full its buffer is
 * (the board's clock and this PC's are not the same). A cursor that runs
 * past the newest frame (the source stalled, a band off) gives zeros and
 * keeps time; frames that come late for it are skipped; frames that come
 * fresh but behind it (the source lost them, no fill) anchor it anew.
 *
 * A receiver off its band's centre or rate is the virtual DDC's (p1ddc.c):
 * its group's cursor is in the client's samples, and reaches as far as the
 * ring's whole frames give (a group of pass-through receivers alone is in
 * the band's frames, as the ring — the same numbers where the rates are
 * equal, so a receiver that leaves the centre moves no cursor). A frame is
 * computed when a packet first needs it — one spectrum for a group's
 * input, one output for a receiver — and kept for the next packets (a
 * packet sent again after a full socket is the same bytes). A new DDC
 * receiver takes the CPU it will cost only while the thread stays under
 * 0.8 of a core and no guard holds a decoder off for heat or load (then
 * zeros, and why); a pass-through is always taken.
 *
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "p1share.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/errqueue.h>
#include <math.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/udp.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <gio/gio.h>
#include <glib/gstdio.h>

#include "../../rp/agent/p1_wire.h"
#include "../engine/hpsdr_p1.h"
#include "json.h"
#include "p1ddc.h"

#ifndef UDP_SEGMENT
#define UDP_SEGMENT 103
#endif

#define TICK_MS          2
#define IDLE_MS          100              /* no client: the thread wakes so often */
#define D_US             250000           /* a client's buffer behind the newest frame */
#define D_PHASED_US      400000           /* … with a phased band: the pairer holds A 0.25 s */
#define RING_S           1.4              /* a ring: the buffer, a band's blocks, a stall */
#define PENDING_MAX      16               /* EP2 before a start, remembered … */
#define PENDING_US       (10 * G_USEC_PER_SEC)   /* … so long                          */
#define SILENT_US        (5 * G_USEC_PER_SEC)    /* a client that keeps EP2 going: gone after */
#define PERIODIC_S       30               /* EP2 in so many seconds in a row = it keeps them going */
#define ICMP_GAP_US      (3 * G_USEC_PER_SEC)    /* a run of port-unreachable ends after */
#define DEAD_US          (3 * G_USEC_PER_SEC)    /* port-unreachable so recent: a start replaces it */
#define RESUME_MAX_S     300              /* a client written down so long ago: not resumed */
#define FRESH_HOLD_US    250000           /* fresh frames behind the cursor so long: anchored anew */
#define BACKLOG_US       G_USEC_PER_SEC   /* packets due beyond (this thread stalled): clock anew */
#define BATCH_MAX        63               /* GSO segments a send (≤ 64 KiB)              */
#define ADJ_MAX          500e-6           /* the client's clock pulled at most            */
#define LEVEL_TAU_S      5.0              /* its buffer, smoothed                          */
#define ADJ_TAU_S        30.0             /* … and brought to D in about                   */
#define SAVE_US          G_USEC_PER_SEC   /* changes to the clients written after          */
#define REFUSED_LOG_US   (60 * G_USEC_PER_SEC)
#define DDC_LOAD_MAX     0.8              /* a new DDC receiver only while the thread stays under */
#define DDC_NS_PRIOR     1.0              /* ns a unit of p1ddc's work until measured here (hra3 0.35) */
#define READMIT_US       (2 * G_USEC_PER_SEC)   /* receivers refused the DDC: tried again so often */
#define RX_FLOATS        (2 * 2 * 63)     /* a receiver's samples of a packet: ≤ 2 × 63 frames */

enum { HOW_PASS, HOW_DDC, HOW_NOBAND, HOW_NOINPUT, HOW_CPU, HOW_THERMAL };
static const char *const HOW_NAME[] = { "pass", "ddc", "noband", "noinput", "cpu", "thermal" };

typedef struct {
  guint   cap, mask;                       /* frames                                  */
  float  *iq[2];                           /* IN1, IN2: 2 floats a frame, NULL = not kept */
  gint64  wr_begin;                        /* frames written or being written (atomic) */
  gint64  wr_end;                          /* frames written (atomic)                 */
  gint64  t_end_us;                        /* the newest push, monotonic (atomic)     */
  GMutex  wlock;                           /* the source's threads among themselves   */
} Ring;

typedef struct {
  char        name[16];
  gint64      centre;                      /* Hz                                       */
  guint       rate;
  gboolean    phased;
  guint       input;                       /* not phased: the input the IQ is          */
  guint8      shared;                      /* bit k = input k shared                   */
  Ring       *ring;                        /* atomic: NULL until a client takes it      */
  char        why[24];                     /* the main loop's word (lock), "" = none     */
} Band;

typedef struct {
  int      band;
  gboolean anchored;
  gint64   cur;                            /* the next frame it reads                  */
  gint64   hole_us;                        /* it ran past the newest frame: since      */
  gint64   hole_end;                       /* … the newest frame then                  */
  gint64   fresh_us;                       /* frames came again behind it: since       */
  gint64   data_hi;                        /* frames below were sent: never twice      */
  double   level;                          /* its buffer, s, smoothed                  */
  gboolean level_set;
  guint64  anchors;
  SkimP1Ddc *geo;                          /* a DDC receiver in it: its frames (the cursor in
                                            * the client's samples); NULL: the band's frames */
} Group;

typedef struct {                           /* a group's input: a frame's spectrum      */
  fftw_complex *xb;
  guint         n;                         /* bins allocated                           */
  int           band;
  const SkimP1Ddc *geo;
  gint64        k;
  gboolean      ok;                        /* the ring held the frame whole            */
} DdcIn;

typedef struct {                           /* a receiver: a frame of its outputs       */
  fftw_complex *out;
  guint         n;
  int           band;
  guint         in;
  const SkimP1Ddc *geo;
  gint64        k, shift;
  gboolean      ok;
} DdcRx;

typedef struct {
  int    band;
  guint8 in, how;
  int    grp;
} Rx;

typedef struct {
  struct sockaddr_in addr;                 /* the key, with the port                   */
  struct in_pktinfo  pi;                   /* the address and interface its start reached */
  P1wLayout lay;
  gboolean  marked, keepalive;             /* an IonoSpotter's SKSH start              */
  gboolean  stamp;                         /* … asking for the stamps (its phasing)    */
  guint8    epoch;                         /* the stamps' epoch: a start, a new layout  */
  guint64   ix;                            /* the next packet's first sample in it      */
  Rx        rx[8];
  Group     grp[8];
  guint     ngrp;
  guint     map_rate;                      /* the rate its receivers were mapped at    */
  DdcIn     din[8][2];
  DdcRx     drx[8];
  guint32   seq;
  guint     hdr;                           /* the C&C cycle                            */
  double    due;                           /* packets due and not sent                 */
  gint64    clock_us;
  double    adj;                           /* its clock's pull                         */
  gint64    start_real_us;
  gint64    heard_us;                      /* monotonic: its last packet (0 = none)    */
  gint64    ep2_sec;
  guint     ep2_streak;
  gboolean  periodic;                      /* it keeps its EP2 going (Thetis, Quisk)   */
  gint64    icmp_first_us, icmp_last_us;   /* port-unreachable, or a send refused      */
  guint64   skipped;                       /* packets this thread was too late for     */
  gboolean  resumed, confirmed;
  gboolean  loop;                          /* on this machine: not counted in mbps     */
  guint64   pkts, samples, zeros;          /* receiver-samples sent, of them zeros    */
  guint64   pkts_was, zeros_was, samples_was, skipped_was;
  double    mbps_now, zeros_now;
} Client;

struct _SkimHdShare {
  Band               band[SKIM_HD_SHARE_MAX_BANDS];
  guint              nb;
  SkimHdShareLimits  lim;
  char              *bind_text;
  char              *path;                 /* share-clients.tsv                       */
  int                fd;
  guint16            port;
  struct sockaddr_in local;
  GThread           *thread;
  volatile gint      run;
  GMutex             lock;                 /* everything below; the thread's work too  */
  GPtrArray         *clients;
  struct { struct sockaddr_in a; gint64 t_us; P1wLayout l; } pend[PENDING_MAX];
  guint              npend;
  volatile guint     used;                 /* bit b = a receiver takes band b          */
  char              *offline;
  char              *disabled;             /* not serving, and why (NULL = serving)    */
  guint64            refused;
  char               refused_why[64];
  gint64             refused_log_us;
  gboolean           dirty;
  gint64             dirty_us;
  gboolean           gso;
  gint64             last_house_us, last_rate_us;
  struct { int ifindex; guint8 mac[6]; gboolean wifi; } ifc[16];
  guint              nifc;
  guint32            own[32];
  guint              nown;
  gint64             own_us;
  gint64             busy_us, load_t0_us;
  double             load;
  SkimP1Ddc         *geo[4][4];            /* the DDC's frames, a (band's, client's) rate */
  float             *frame;                /* a frame's band samples (the thread's)     */
  char               ddc_no[16];           /* new DDC receivers refused, why ("" = taken) */
  double             ddc_ns;               /* ns a unit of its work, learnt here         */
  double             ddc_acc_ns, ddc_acc_units;
  double             ddc_load;             /* its share of a core, measured              */
  gint64             readmit_us;
  guint8             nonce[P1W_SKSH_NONCE_BYTES];
  /* the minute's sums for the history (skim_hd_share_minute) */
  struct {
    gint64  t0_us;
    guint   clients, rx;                   /* the most at once                          */
    guint64 pkts, skipped, samples, zeros;
    gint64  busy_us, span_us;              /* the thread's work over the spans measured */
    double  ddc_ns;
  } m;
};

/* ---- the LAN, this machine's addresses, the interfaces ------------------------------- */

gboolean skim_hd_share_lan(guint32 addr_be) {
  const guint32 a = ntohl(addr_be);
  return (a >> 24) == 127 || (a >> 24) == 10 || (a >> 20) == (172u << 4 | 1) ||
         (a >> 16) == (192u << 8 | 168) || (a >> 16) == (169u << 8 | 254);
}

static void own_refresh(SkimHdShare *sh, gint64 now) {
  if (sh->own_us && now - sh->own_us < 30 * G_USEC_PER_SEC) { return; }
  sh->own_us = now;
  sh->nown = 0;
  struct ifaddrs *ifs = NULL;
  if (getifaddrs(&ifs) != 0) { return; }
  for (struct ifaddrs *i = ifs; i && sh->nown < G_N_ELEMENTS(sh->own); i = i->ifa_next) {
    if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET) {
      sh->own[sh->nown++] = ((const struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr;
    }
  }
  freeifaddrs(ifs);
}

static gboolean own_addr(SkimHdShare *sh, guint32 a, gint64 now) {
  own_refresh(sh, now);
  if ((ntohl(a) >> 24) == 127) { return TRUE; }
  for (guint i = 0; i < sh->nown; i++) {
    if (sh->own[i] == a) { return TRUE; }
  }
  return FALSE;
}

/* The MAC a reply on interface ifindex gives: its own with the locally
 * administered bit (none — loopback — from the machine's id), and whether
 * the interface is wireless. */
static void iface_info(SkimHdShare *sh, int ifindex, guint8 mac[6], gboolean *wifi) {
  for (guint i = 0; i < sh->nifc; i++) {
    if (sh->ifc[i].ifindex == ifindex) {
      memcpy(mac, sh->ifc[i].mac, 6);
      *wifi = sh->ifc[i].wifi;
      return;
    }
  }
  guint8 m[6] = { 0 };
  gboolean w = FALSE, got = FALSE;
  char name[IF_NAMESIZE + 1] = "";
  if (ifindex > 0 && if_indextoname((unsigned)ifindex, name)) {
    char *p = g_strdup_printf("/sys/class/net/%s/address", name);
    char *txt = NULL;
    if (g_file_get_contents(p, &txt, NULL, NULL)) {
      unsigned v[6];
      if (sscanf(txt, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6) {
        for (int k = 0; k < 6; k++) {
          m[k] = (guint8)v[k];
          got |= v[k] != 0;
        }
      }
    }
    g_free(txt);
    g_free(p);
    char *wd = g_strdup_printf("/sys/class/net/%s/wireless", name);
    char *ph = g_strdup_printf("/sys/class/net/%s/phy80211", name);
    w = g_file_test(wd, G_FILE_TEST_EXISTS) || g_file_test(ph, G_FILE_TEST_EXISTS);
    g_free(wd);
    g_free(ph);
  }
  if (!got) {                                     /* loopback: the machine's id   */
    char *id = NULL;
    if (g_file_get_contents("/etc/machine-id", &id, NULL, NULL)) {
      for (int k = 0; k < 6 && id[2 * k] && id[2 * k + 1]; k++) {
        unsigned x = 0;
        sscanf(id + 2 * k, "%2x", &x);
        m[k] = (guint8)x;
      }
    }
    g_free(id);
  }
  m[0] = (guint8)((m[0] | 0x02) & ~0x01);         /* locally administered, unicast */
  if (sh->nifc < G_N_ELEMENTS(sh->ifc)) {
    sh->ifc[sh->nifc].ifindex = ifindex;
    memcpy(sh->ifc[sh->nifc].mac, m, 6);
    sh->ifc[sh->nifc].wifi = w;
    sh->nifc++;
  }
  memcpy(mac, m, 6);
  *wifi = w;
}

/* ---- sending ------------------------------------------------------------------------ */

/* n datagrams of `seg` bytes in buf to a, from where its start came (pi):
 * one GSO send where the kernel takes it. Returns those sent: 0 = the
 * socket full, -1 = refused (no route, the interface gone). */
static int send_batch(SkimHdShare *sh, const struct sockaddr_in *a, const struct in_pktinfo *pi,
                        const guint8 *buf, guint n, gsize seg) {
  if (!n) { return 0; }
  union {
    char           b[CMSG_SPACE(sizeof(struct in_pktinfo)) + CMSG_SPACE(sizeof(guint16))];
    struct cmsghdr align;
  } ctl;
  memset(&ctl, 0, sizeof(ctl));
  struct in_pktinfo spi = { .ipi_ifindex = pi->ipi_ifindex, .ipi_spec_dst = pi->ipi_addr };
  if (spi.ipi_spec_dst.s_addr == 0 || IN_MULTICAST(ntohl(spi.ipi_spec_dst.s_addr)) ||
      spi.ipi_spec_dst.s_addr == INADDR_BROADCAST) {
    spi.ipi_spec_dst = pi->ipi_spec_dst;
  }
  if (sh->gso && n > 1) {
    struct iovec iov = { (void *)buf, n * seg };
    struct msghdr mh = { .msg_name = (void *)a, .msg_namelen = sizeof(*a), .msg_iov = &iov, .msg_iovlen = 1,
                         .msg_control = ctl.b, .msg_controllen = sizeof(ctl.b) };
    struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
    cm->cmsg_level = IPPROTO_IP;
    cm->cmsg_type = IP_PKTINFO;
    cm->cmsg_len = CMSG_LEN(sizeof(spi));
    memcpy(CMSG_DATA(cm), &spi, sizeof(spi));
    cm = CMSG_NXTHDR(&mh, cm);
    cm->cmsg_level = SOL_UDP;
    cm->cmsg_type = UDP_SEGMENT;
    cm->cmsg_len = CMSG_LEN(sizeof(guint16));
    const guint16 s16 = (guint16)seg;
    memcpy(CMSG_DATA(cm), &s16, sizeof(s16));
    if (sendmsg(sh->fd, &mh, MSG_DONTWAIT) >= 0) { return (int)n; }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) { return 0; }
    if (errno == EINVAL || errno == ENOPROTOOPT || errno == EIO || errno == EOPNOTSUPP || errno == EMSGSIZE) {
      g_message("share: UDP GSO refused (%s) — sendmmsg from now on", g_strerror(errno));
      sh->gso = FALSE;
    } else {
      return -1;
    }
  }
  struct mmsghdr mm[BATCH_MAX];
  struct iovec iov[BATCH_MAX];
  union {
    char           b[CMSG_SPACE(sizeof(struct in_pktinfo))];
    struct cmsghdr align;
  } c1;
  memset(&c1, 0, sizeof(c1));
  struct msghdr proto = { .msg_name = (void *)a, .msg_namelen = sizeof(*a), .msg_iovlen = 1,
                          .msg_control = c1.b, .msg_controllen = sizeof(c1.b) };
  struct cmsghdr *cm = CMSG_FIRSTHDR(&proto);
  cm->cmsg_level = IPPROTO_IP;
  cm->cmsg_type = IP_PKTINFO;
  cm->cmsg_len = CMSG_LEN(sizeof(spi));
  memcpy(CMSG_DATA(cm), &spi, sizeof(spi));
  n = MIN(n, (guint)BATCH_MAX);
  for (guint i = 0; i < n; i++) {
    iov[i].iov_base = (void *)(buf + i * seg);
    iov[i].iov_len = seg;
    mm[i].msg_hdr = proto;
    mm[i].msg_hdr.msg_iov = &iov[i];
    mm[i].msg_len = 0;
  }
  const int k = sendmmsg(sh->fd, mm, n, MSG_DONTWAIT);
  if (k > 0) { return k; }
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS ? 0 : -1;
}

static void reply_to(SkimHdShare *sh, const struct sockaddr_in *a, const struct in_pktinfo *pi,
                     const guint8 *buf, gsize len) {
  struct in_pktinfo spi = { .ipi_ifindex = pi->ipi_ifindex, .ipi_spec_dst = pi->ipi_spec_dst };
  union {
    char           b[CMSG_SPACE(sizeof(struct in_pktinfo))];
    struct cmsghdr align;
  } ctl;
  memset(&ctl, 0, sizeof(ctl));
  struct iovec iov = { (void *)buf, len };
  struct msghdr mh = { .msg_name = (void *)a, .msg_namelen = sizeof(*a), .msg_iov = &iov, .msg_iovlen = 1,
                       .msg_control = ctl.b, .msg_controllen = sizeof(ctl.b) };
  struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
  cm->cmsg_level = IPPROTO_IP;
  cm->cmsg_type = IP_PKTINFO;
  cm->cmsg_len = CMSG_LEN(sizeof(spi));
  memcpy(CMSG_DATA(cm), &spi, sizeof(spi));
  (void)sendmsg(sh->fd, &mh, MSG_DONTWAIT);
}

/* ---- the rings ------------------------------------------------------------------------ */

static Ring *ring_get(SkimHdShare *sh, int b) {
  Band *bd = &sh->band[b];
  Ring *r = g_atomic_pointer_get(&bd->ring);
  if (r) { return r; }
  r = g_new0(Ring, 1);
  guint cap = 1;
  while (cap < (guint)(bd->rate * RING_S)) { cap <<= 1; }
  r->cap = cap;
  r->mask = cap - 1;
  for (guint k = 0; k < 2; k++) {
    const gboolean recv = bd->phased || bd->input == k;
    if (recv && (bd->shared >> k & 1)) { r->iq[k] = g_malloc0(sizeof(float) * 2 * cap); }
  }
  g_mutex_init(&r->wlock);
  g_atomic_pointer_set(&bd->ring, r);
  return r;
}

static void ring_put(Ring *r, guint k, gint64 w, const float *src, guint n) {
  if (!r->iq[k]) { return; }
  const guint at = (guint)(w & r->mask);
  const guint first = MIN(n, r->cap - at);
  if (src) {
    memcpy(r->iq[k] + 2 * (gsize)at, src, sizeof(float) * 2 * first);
    if (n > first) { memcpy(r->iq[k], src + 2 * (gsize)first, sizeof(float) * 2 * (n - first)); }
  } else {
    memset(r->iq[k] + 2 * (gsize)at, 0, sizeof(float) * 2 * first);
    if (n > first) { memset(r->iq[k], 0, sizeof(float) * 2 * (n - first)); }
  }
}

void skim_hd_share_push(SkimHdShare *sh, guint b, const float *iq, const float *iq_b, guint n) {
  if (!sh || b >= sh->nb || !n) { return; }
  Band *bd = &sh->band[b];
  Ring *r = g_atomic_pointer_get(&bd->ring);
  if (!r) { return; }
  if (n > r->cap) {                              /* never: a block is far less than a ring */
    iq += 2 * (gsize)(n - r->cap);
    if (iq_b) { iq_b += 2 * (gsize)(n - r->cap); }
    n = r->cap;
  }
  g_mutex_lock(&r->wlock);
  const gint64 w = __atomic_load_n(&r->wr_end, __ATOMIC_RELAXED);
  __atomic_store_n(&r->wr_begin, w + n, __ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_RELEASE);       /* announced before it is overwritten */
  if (bd->phased) {
    ring_put(r, 0, w, iq, n);
    ring_put(r, 1, w, iq_b, n);                  /* B missing: zeros                */
  } else {
    ring_put(r, bd->input, w, iq, n);
  }
  __atomic_store_n(&r->wr_end, w + n, __ATOMIC_RELEASE);
  __atomic_store_n(&r->t_end_us, g_get_monotonic_time(), __ATOMIC_RELAXED);
  g_mutex_unlock(&r->wlock);
}

/* Frames [k, k + len) of input `in` into out (2 floats each): what the ring
 * does not hold — not written yet (≥ end), before it or overwritten — as
 * zeros. Returns the frames that were data. */
static guint ring_read(const Ring *r, guint in, gint64 k, guint len, gint64 end, float *out) {
  memset(out, 0, sizeof(float) * 2 * len);
  if (!r || !r->iq[in]) { return 0; }
  gint64 lo = MAX(k, MAX((gint64)0, end - (gint64)r->cap)), hi = MIN(k + (gint64)len, end);
  if (hi <= lo) { return 0; }
  for (gint64 j = lo; j < hi;) {
    const guint at = (guint)(j & r->mask);
    const guint run = (guint)MIN(hi - j, (gint64)(r->cap - at));
    memcpy(out + 2 * (gsize)(j - k), r->iq[in] + 2 * (gsize)at, sizeof(float) * 2 * run);
    j += run;
  }
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  const gint64 bgn = __atomic_load_n(&r->wr_begin, __ATOMIC_RELAXED);
  const gint64 torn = bgn - (gint64)r->cap;      /* frames below: overwritten meanwhile */
  if (torn > lo) {
    const gint64 z = MIN(torn, hi);
    memset(out + 2 * (gsize)(lo - k), 0, sizeof(float) * 2 * (gsize)(z - lo));
    lo = z;
  }
  return hi > lo ? (guint)(hi - lo) : 0;
}

/* ---- clients ----------------------------------------------------------------------------- */

static guint client_rate(const Client *c) { return p1w_rate_hz(c->lay.rate_code); }

static double layout_mbps(const P1wLayout *l) {
  return p1w_pps(p1w_rate_hz(l->rate_code), l->nrx) * (P1W_PKT_BYTES + 42) * 8 / 1e6;
}

static double d_us(const SkimHdShare *sh, const Client *c) {
  for (guint g = 0; g < c->ngrp; g++) {
    if (c->grp[g].band >= 0 && sh->band[c->grp[g].band].phased) { return D_PHASED_US; }
  }
  return D_US;
}

static int band_at(const SkimHdShare *sh, guint32 hz, guint rate) {
  for (guint b = 0; b < sh->nb; b++) {
    if (sh->band[b].centre == (gint64)hz && sh->band[b].rate == rate && sh->band[b].shared) { return (int)b; }
  }
  return -1;
}

/* The shared band whose usable part (±0.45 of its rate) the receiver's
 * overlaps most — the one it had while that gives 90 % as much (a VFO on
 * a border does not hop), of two alike the lower rate (less to compute). */
static int band_near(const SkimHdShare *sh, guint32 hz, guint rate, int had) {
  int best = -1;
  double over = 0, over_had = 0;
  for (guint b = 0; b < sh->nb; b++) {
    const Band *bd = &sh->band[b];
    if (!bd->shared) { continue; }
    const double lo = MAX((double)hz - 0.45 * rate, (double)bd->centre - 0.45 * bd->rate);
    const double hi = MIN((double)hz + 0.45 * rate, (double)bd->centre + 0.45 * bd->rate);
    const double v = hi - lo;
    if (v <= 0) { continue; }
    if ((int)b == had) { over_had = v; }
    if (best < 0 || v > over + 1 || (v > over - 1 && bd->rate < sh->band[best].rate)) {
      over = v;
      best = (int)b;
    }
  }
  return had >= 0 && over_had > 0 && over_had >= 0.9 * over ? had : best;
}

static int rate_code(guint r) { return r == 48000 ? 0 : r == 96000 ? 1 : r == 192000 ? 2 : r == 384000 ? 3 : -1; }

static SkimP1Ddc *geo_for(const SkimHdShare *sh, guint rb, guint rc) {
  const int a = rate_code(rb), b = rate_code(rc);
  return a < 0 || b < 0 ? NULL : sh->geo[a][b];
}

/* Client c's DDC work a second, in p1ddc's units — each receiver's
 * outputs, each of its (band, input) streams' spectra once: receiver `as`
 * as a DDC receiver at band/in (band < 0: not counted), the others as they
 * stand (in map_client: those before it mapped anew, those after it as
 * they were — most of them kept, and a kept one is not asked again). */
static double ddc_units(const SkimHdShare *sh, const Client *c, int as, int band, guint in) {
  guint64 streams = 0;
  double u = 0;
  const guint rate = client_rate(c);
  for (guint r = 0; r < c->lay.nrx && r < 8; r++) {
    const int b = (int)r == as ? band : c->rx[r].how == HOW_DDC ? c->rx[r].band : -1;
    const guint i = (int)r == as ? in : c->rx[r].in;
    if (b < 0) { continue; }
    const SkimP1Ddc *d = geo_for(sh, sh->band[b].rate, rate);
    if (!d) { continue; }
    u += skim_p1ddc_units(d, FALSE);
    const guint key = (guint)b * 2 + i;
    if (!(streams >> key & 1)) {
      streams |= (guint64)1 << key;
      u += skim_p1ddc_units(d, TRUE);
    }
  }
  return u;
}

/* Receiver r of client c (its receivers below r mapped already) as a new
 * DDC receiver on band b, input in: NULL = taken, else the reason. */
static const char *ddc_admit(SkimHdShare *sh, const Client *c, guint r, int b, guint in) {
  if (sh->ddc_no[0]) { return sh->ddc_no; }
  double u = ddc_units(sh, c, (int)r, b, in);
  for (guint i = 0; i < sh->clients->len; i++) {
    const Client *o = g_ptr_array_index(sh->clients, i);
    if (o != c) { u += ddc_units(sh, o, -1, -1, 0); }
  }
  const double rest = MAX(0.0, sh->load - sh->ddc_load);   /* the packets, the sends: measured */
  return rest + u * sh->ddc_ns * 1e-9 <= DDC_LOAD_MAX ? NULL : "cpu";
}

static void used_update(SkimHdShare *sh) {
  guint m = 0;
  for (guint i = 0; i < sh->clients->len; i++) {
    const Client *c = g_ptr_array_index(sh->clients, i);
    for (guint g = 0; g < c->ngrp; g++) {
      if (c->grp[g].band >= 0 && c->grp[g].band < 32) { m |= 1u << c->grp[g].band; }
    }
  }
  g_atomic_int_set(&sh->used, (gint)m);
}

/* The receivers' bands and inputs from the layout; a group a band (kept
 * — anchored — where the band stays). A receiver on its band's centre at
 * its rate passes the band's IQ on; one anywhere else in a band is the
 * DDC's — taken if it was before (the same band and rate: a VFO that moves
 * keeps it), else if the CPU has room. */
static void map_client(SkimHdShare *sh, Client *c, gboolean reanchor) {
  Group old[8];
  Rx was[8];
  const guint nold = c->ngrp;
  memcpy(old, c->grp, sizeof(old));
  memcpy(was, c->rx, sizeof(was));
  c->ngrp = 0;
  const guint rate = client_rate(c);
  const gboolean same_rate = c->map_rate == rate;
  for (guint r = 0; r < 8; r++) {
    c->rx[r].band = -1;
    c->rx[r].grp = -1;
    c->rx[r].in = 0;
    c->rx[r].how = HOW_NOBAND;
    if (r >= c->lay.nrx) { continue; }
    const guint32 hz = c->lay.hz[r];
    int b = band_at(sh, hz, rate);
    const gboolean ddc = b < 0;
    if (ddc) {
      b = band_near(sh, hz, rate, was[r].band);
      if (b < 0 || !geo_for(sh, sh->band[b].rate, rate)) { continue; }
    }
    const guint8 sh_in = sh->band[b].shared;
    guint in;
    if (c->lay.adc_seen) {                       /* it chooses: strictly          */
      in = p1w_layout_in2(&c->lay, r) ? 1 : 0;
    } else {                                     /* it cannot: the default         */
      in = sh_in == 3 ? sh->lim.default_input : (sh_in & 1) ? 0 : 1;
    }
    c->rx[r].band = b;
    c->rx[r].in = (guint8)in;
    if (!(sh_in >> in & 1)) {
      c->rx[r].how = HOW_NOINPUT;
      continue;
    }
    if (ddc && !(same_rate && was[r].how == HOW_DDC && was[r].band == b && was[r].in == in)) {
      const char *no = ddc_admit(sh, c, r, b, in);
      if (no) {
        c->rx[r].how = strcmp(no, "thermal") == 0 ? HOW_THERMAL : HOW_CPU;
        continue;
      }
    }
    c->rx[r].how = ddc ? HOW_DDC : HOW_PASS;
    int g = -1;
    for (guint k = 0; k < c->ngrp && g < 0; k++) {
      if (c->grp[k].band == b) { g = (int)k; }
    }
    if (g < 0) {
      g = (int)c->ngrp++;
      memset(&c->grp[g], 0, sizeof(Group));
      c->grp[g].band = b;
      for (guint k = 0; k < nold && !reanchor; k++) {
        if (old[k].band == b) { c->grp[g] = old[k]; }   /* the band stays: its cursor too */
      }
      ring_get(sh, b);
    }
    c->rx[r].grp = g;
  }
  for (guint g = 0; g < c->ngrp; g++) {          /* a DDC receiver in it: the DDC's frames */
    c->grp[g].geo = NULL;
    for (guint r = 0; r < c->lay.nrx; r++) {
      if (c->rx[r].grp == (int)g && c->rx[r].how == HOW_DDC) {
        c->grp[g].geo = geo_for(sh, sh->band[c->grp[g].band].rate, rate);
      }
    }
  }
  c->map_rate = rate;
  used_update(sh);
}

static void ffree(void *p) {
  if (p) { fftw_free(p); }
}

static void client_free(gpointer p) {
  Client *c = p;
  for (guint g = 0; g < 8; g++) {
    for (guint k = 0; k < 2; k++) { ffree(c->din[g][k].xb); }
    ffree(c->drx[g].out);
  }
  g_free(c);
}

static Client *client_find(SkimHdShare *sh, const struct sockaddr_in *a) {
  for (guint i = 0; i < sh->clients->len; i++) {
    Client *c = g_ptr_array_index(sh->clients, i);
    if (c->addr.sin_addr.s_addr == a->sin_addr.s_addr && c->addr.sin_port == a->sin_port) { return c; }
  }
  return NULL;
}

static double mbps_total(const SkimHdShare *sh, const Client *but) {
  double t = 0;
  for (guint i = 0; i < sh->clients->len; i++) {
    const Client *c = g_ptr_array_index(sh->clients, i);
    if (c != but && !c->loop) { t += layout_mbps(&c->lay); }
  }
  return t;
}

/* What c sent since the last take, into the minute's sums (the history). */
static void minute_take(SkimHdShare *sh, Client *c) {
  sh->m.pkts += c->pkts - c->pkts_was;
  sh->m.samples += c->samples - c->samples_was;
  sh->m.zeros += c->zeros - c->zeros_was;
  sh->m.skipped += c->skipped - c->skipped_was;
  c->pkts_was = c->pkts;
  c->samples_was = c->samples;
  c->zeros_was = c->zeros;
  c->skipped_was = c->skipped;
}

static void client_remove(SkimHdShare *sh, Client *c, const char *why) {
  minute_take(sh, c);                            /* its last second counts too    */
  char a[INET_ADDRSTRLEN];
  inet_ntop(AF_INET, &c->addr.sin_addr, a, sizeof(a));
  g_message("share: %s:%u %s", a, ntohs(c->addr.sin_port), why);
  g_ptr_array_remove(sh->clients, c);
  used_update(sh);
  sh->dirty = TRUE;
}

/* Gone by the signs it gives: port-unreachable a moment ago, resumed and
 * never heard since, silent where it keeps its EP2 going. */
static gboolean looks_dead(const Client *c, gint64 now) {
  return (c->icmp_last_us && now - c->icmp_last_us < DEAD_US) || (c->resumed && !c->confirmed) ||
         ((c->keepalive || c->periodic) && c->heard_us && now - c->heard_us > 2 * G_USEC_PER_SEC);
}

/* The entry of address a a start from it replaces (NULL = none): at the
 * address's cap the deadest, then the oldest (as on the board, the last
 * start takes the stream); with the share full, only one that looks dead. */
static Client *victim_for(SkimHdShare *sh, guint32 a, gint64 now, gboolean full) {
  Client *v = NULL;
  int vr = -1;
  guint n = 0;
  for (guint i = 0; i < sh->clients->len; i++) {
    Client *c = g_ptr_array_index(sh->clients, i);
    if (c->addr.sin_addr.s_addr != a) { continue; }
    n++;
    const int rank = (c->resumed && !c->confirmed) ? 3
                     : (c->icmp_last_us && now - c->icmp_last_us < DEAD_US) ? 2
                     : looks_dead(c, now) ? 1 : 0;
    if (rank > vr || (rank == vr && v && c->start_real_us < v->start_real_us)) {
      v = c;
      vr = rank;
    }
  }
  if (n >= SKIM_HD_SHARE_PER_ADDR) { return v; }
  return full && vr > 0 ? v : NULL;
}

static gboolean room_for(SkimHdShare *sh, guint32 a, gint64 now) {
  return sh->clients->len < sh->lim.clients || victim_for(sh, a, now, TRUE) != NULL;
}

static void refuse(SkimHdShare *sh, const struct sockaddr_in *a, const char *why, gint64 now) {
  sh->refused++;
  g_strlcpy(sh->refused_why, why, sizeof(sh->refused_why));
  if (now - sh->refused_log_us > REFUSED_LOG_US) {
    char t[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &a->sin_addr, t, sizeof(t));
    g_message("share: a start from %s:%u not taken — %s", t, ntohs(a->sin_port), why);
    sh->refused_log_us = now;
  }
}

static void stream_reset(Client *c, gint64 now) {
  c->seq = 0;
  c->hdr = 0;
  c->epoch++;                                    /* the stamps count afresh            */
  c->ix = 0;
  c->due = 0;
  c->clock_us = now;
  c->adj = 0;
  for (guint g = 0; g < c->ngrp; g++) {
    c->grp[g].anchored = FALSE;
    c->grp[g].level_set = FALSE;
    c->grp[g].hole_us = c->grp[g].fresh_us = 0;
    c->grp[g].data_hi = 0;
  }
}

static void on_start(SkimHdShare *sh, const struct sockaddr_in *a, const struct in_pktinfo *pi,
                     const guint8 *buf, gssize n, gint64 now) {
  Client *c = client_find(sh, a);
  const gboolean marked = n >= 10 && memcmp(buf + 4, "SKSH", 4) == 0;
  if (!c) {
    const gboolean full = sh->clients->len >= sh->lim.clients;
    Client *v = victim_for(sh, a->sin_addr.s_addr, now, full);
    if (full && !v) {
      refuse(sh, a, "no room ([share] clients)", now);
      return;
    }
    P1wLayout lay;
    p1w_layout_init(&lay);
    for (guint i = 0; i < sh->npend; i++) {
      if (sh->pend[i].a.sin_addr.s_addr == a->sin_addr.s_addr && sh->pend[i].a.sin_port == a->sin_port) {
        lay = sh->pend[i].l;
        sh->pend[i] = sh->pend[--sh->npend];
        break;
      }
    }
    const gboolean loop = (ntohl(a->sin_addr.s_addr) >> 24) == 127 || own_addr(sh, a->sin_addr.s_addr, now);
    if (!loop && mbps_total(sh, v) + layout_mbps(&lay) > sh->lim.mbps) {
      refuse(sh, a, "over [share] mbps", now);
      return;
    }
    if (v) { client_remove(sh, v, "replaced by a new start from its address"); }
    c = g_new0(Client, 1);
    c->addr = *a;
    c->lay = lay;
    c->loop = loop;
    g_ptr_array_add(sh->clients, c);
    char t[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &a->sin_addr, t, sizeof(t));
    g_message("share: %s:%u streams — %u RX × %u kHz%s", t, ntohs(a->sin_port), lay.nrx,
              p1w_rate_hz(lay.rate_code) / 1000, marked ? " (an IonoSpotter)" : "");
  }
  c->pi = *pi;
  c->marked = marked;
  c->keepalive = marked && (buf[P1W_START_SKSH_FLAGS] & P1W_START_F_KEEPALIVE);
  c->stamp = marked && (buf[P1W_START_SKSH_FLAGS] & P1W_START_F_STAMP);
  c->start_real_us = g_get_real_time();
  c->heard_us = now;
  c->resumed = FALSE;
  c->confirmed = TRUE;
  c->icmp_first_us = c->icmp_last_us = 0;
  map_client(sh, c, TRUE);
  stream_reset(c, now);
  sh->dirty = TRUE;
}

static void heard(Client *c, gint64 now, gboolean ep2) {
  c->heard_us = now;
  c->confirmed = TRUE;
  if (!ep2) { return; }
  const gint64 sec = now / G_USEC_PER_SEC;
  if (sec == c->ep2_sec) { return; }
  c->ep2_streak = sec == c->ep2_sec + 1 ? c->ep2_streak + 1 : 1;
  c->ep2_sec = sec;
  if (c->ep2_streak >= PERIODIC_S) { c->periodic = TRUE; }
}

static void on_ep2(SkimHdShare *sh, const struct sockaddr_in *a, const guint8 *buf, gint64 now) {
  Client *c = client_find(sh, a);
  P1wLayout *l;
  if (c) {
    l = &c->lay;
    heard(c, now, TRUE);
  } else {
    guint i = 0;
    while (i < sh->npend &&
           !(sh->pend[i].a.sin_addr.s_addr == a->sin_addr.s_addr && sh->pend[i].a.sin_port == a->sin_port)) {
      i++;
    }
    if (i == sh->npend) {
      if (sh->npend == PENDING_MAX) {            /* the oldest makes room        */
        guint o = 0;
        for (guint k = 1; k < sh->npend; k++) {
          if (sh->pend[k].t_us < sh->pend[o].t_us) { o = k; }
        }
        i = o;
      } else {
        i = sh->npend++;
      }
      sh->pend[i].a = *a;
      p1w_layout_init(&sh->pend[i].l);
    }
    sh->pend[i].t_us = now;
    l = &sh->pend[i].l;
  }
  const unsigned nrx0 = l->nrx, rc0 = l->rate_code;
  const int ch = p1w_ep2_frame(l, buf + 11) | p1w_ep2_frame(l, buf + 523);
  if (!c || !ch) { return; }
  if (!c->loop && mbps_total(sh, c) + layout_mbps(&c->lay) > sh->lim.mbps) {
    client_remove(sh, c, "stopped: its new layout is over [share] mbps");
    return;
  }
  const gboolean relayout = l->nrx != nrx0 || l->rate_code != rc0;
  map_client(sh, c, relayout);                   /* a new count or rate: all anew   */
  if (relayout) {                                /* the seq goes on, as Pavel's      */
    const guint32 seq = c->seq;
    const guint hdr = c->hdr;
    stream_reset(c, now);
    c->seq = seq;
    c->hdr = hdr;
  }
  sh->dirty = TRUE;
}

static void on_stop(SkimHdShare *sh, const struct sockaddr_in *a) {
  Client *c = client_find(sh, a);
  if (c) { client_remove(sh, c, "stopped"); }    /* its own stop only               */
}

static void on_discovery(SkimHdShare *sh, const struct sockaddr_in *a, const struct in_pktinfo *pi,
                         const guint8 *buf, gssize n, gint64 now) {
  guint8 mac[6];
  gboolean wifi;
  iface_info(sh, pi->ipi_ifindex, mac, &wifi);
  /* a broadcast (not to one of this machine's addresses) is answered on a
   * wire only: Wi-Fi loses a quarter of a fast stream (HPSDR-P1.md) */
  if (wifi && !own_addr(sh, pi->ipi_addr.s_addr, now)) { return; }
  const gboolean room = room_for(sh, a->sin_addr.s_addr, now);
  guint8 out[P1W_DISC_BYTES];
  p1w_discovery_reply(out, mac, !room);
  if (n >= 8 && memcmp(buf + 4, "SKRP", 4) == 0) {   /* an IonoSpotter asks         */
    out[2] = 3;
    memcpy(out + P1W_SKSH_OFF, "SKSH", 4);
    out[P1W_SKSH_PROTO] = P1W_SKSH_PROTO_NOW;
    out[P1W_SKSH_STATE] = room ? 0 : 1;
    out[P1W_SKSH_CLIENTS] = (guint8)sh->clients->len;
    out[P1W_SKSH_MAX] = (guint8)sh->lim.clients;
    memcpy(out + P1W_SKSH_NONCE, sh->nonce, P1W_SKSH_NONCE_BYTES);
    memcpy(out + P1W_SKSH_VERSION, sh->lim.version, 3);
    guint nb = 0;
    for (guint b = 0; b < sh->nb; b++) { nb += sh->band[b].shared != 0; }
    out[P1W_SKSH_BANDS] = (guint8)nb;
  }
  reply_to(sh, a, pi, out, sizeof(out));
}

static void on_packet(SkimHdShare *sh, const guint8 *buf, gssize n, const struct sockaddr_in *a,
                      const struct in_pktinfo *pi, gint64 now) {
  if (n < 4 || buf[0] != 0xEF || buf[1] != 0xFE || sh->disabled) { return; }
  if (!skim_hd_share_lan(a->sin_addr.s_addr)) { return; }   /* the LAN only          */
  if (a->sin_port == sh->local.sin_port && own_addr(sh, a->sin_addr.s_addr, now)) { return; }
  if (buf[2] == 0x02 && buf[3] == 0x00) {
    on_discovery(sh, a, pi, buf, n, now);
  } else if (buf[2] == 0x01 && buf[3] == 0x02 && n >= P1W_PKT_BYTES) {
    on_ep2(sh, a, buf, now);
  } else if (buf[2] == 0x04) {
    if (buf[3] == 0x00) {
      on_stop(sh, a);
    } else if (buf[3] <= 0x03) {
      on_start(sh, a, pi, buf, n, now);
    }
  }
}

/* ICMP errors: port or host unreachable, or refused by a firewall, about a
 * client's address and port — its run counts toward "gone". Returns the
 * errors read (whosever they were). */
static guint read_errqueue(SkimHdShare *sh, gint64 now) {
  guint got = 0;
  for (guint k = 0; k < 64; k++, got++) {
    guint8 buf[64], cbuf[512];
    struct sockaddr_in from;
    struct iovec iov = { buf, sizeof(buf) };
    struct msghdr mh = { .msg_name = &from, .msg_namelen = sizeof(from), .msg_iov = &iov, .msg_iovlen = 1,
                         .msg_control = cbuf, .msg_controllen = sizeof(cbuf) };
    if (recvmsg(sh->fd, &mh, MSG_ERRQUEUE | MSG_DONTWAIT) < 0) { return got; }
    for (struct cmsghdr *cm = CMSG_FIRSTHDR(&mh); cm; cm = CMSG_NXTHDR(&mh, cm)) {
      if (cm->cmsg_level != IPPROTO_IP || cm->cmsg_type != IP_RECVERR) { continue; }
      const struct sock_extended_err *ee = (const void *)CMSG_DATA(cm);
      if (ee->ee_origin != SO_EE_ORIGIN_ICMP || ee->ee_type != 3 ||
          (ee->ee_code != 1 && ee->ee_code != 3 && ee->ee_code != 10 && ee->ee_code != 13)) {
        continue;
      }
      Client *c = client_find(sh, &from);
      if (!c) { continue; }
      if (!c->icmp_first_us || now - c->icmp_last_us > ICMP_GAP_US) { c->icmp_first_us = now; }
      c->icmp_last_us = now;
    }
  }
  return got;
}

/* An ICMP error about one client also sets the socket's error (IP_RECVERR
 * on a socket with no peer), and the next send — to whichever client —
 * returns it: a client's port closed made every other client "refused" too
 * and gone 2 s later (the e2e gate under load, 2026-12-19). So the socket's
 * error is taken off before each send, the queue (which names the address
 * and port) read, and a send that still fails with the queue empty is its
 * own destination's (no route, a firewall here). */
static gboolean error_pending(SkimHdShare *sh) {
  int e = 0;
  socklen_t l = sizeof(e);
  return getsockopt(sh->fd, SOL_SOCKET, SO_ERROR, &e, &l) == 0 && e != 0;
}

/* ---- serving ------------------------------------------------------------------------------- */

static void put24(guint8 *p, float v) {
  long x = lrintf(v * 8388608.0f);
  x = CLAMP(x, -8388608L, 8388607L);
  p[0] = (guint8)(x >> 16);
  p[1] = (guint8)(x >> 8);
  p[2] = (guint8)x;
}

static gint64 floor_div(gint64 a, gint64 b) {
  gint64 q = a / b;
  if ((a % b) != 0 && ((a < 0) != (b < 0))) { q--; }
  return q;
}

/* A group's reach in its own units: pass-through alone, the band's frames
 * as the ring has them; with a DDC receiver, the client's samples that the
 * ring's whole frames give (frame k gives [k·lc + oc, (k + 1)·lc + oc)). */
typedef struct {
  gint64 end;                              /* the first it cannot give yet             */
  gint64 cap;                              /* how far behind that it still can         */
  guint  rate;
} Reach;

static Reach group_reach(const SkimHdShare *sh, const Group *g, const Ring *r, gint64 ring_end) {
  if (!g->geo) { return (Reach){ ring_end, r ? (gint64)r->cap : 0, sh->band[g->band].rate }; }
  const SkimP1Ddc *d = g->geo;
  return (Reach){ (floor_div(ring_end - d->nf, d->l) + 1) * d->lc + d->oc,
                  r ? ((gint64)r->cap - d->nf) / d->l * d->lc : 0, d->rc };
}

static double ts_ns(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec * 1e9 + (double)t.tv_nsec;
}

/* Receiver rx's outputs of frame k (its group gi's DDC): kept from the
 * packet before where they are the same — frame, band, input, frequency —,
 * else from its input's spectrum of the frame (kept too: every receiver
 * on that input uses it). Not ok = the ring did not hold the frame whole:
 * zeros, never a frame filtered in part. */
static const DdcRx *ddc_rx(SkimHdShare *sh, Client *c, guint gi, guint rx, const Ring *r, gint64 ring_end,
                           gint64 k) {
  const Group *g = &c->grp[gi];
  SkimP1Ddc *d = g->geo;
  const guint in = c->rx[rx].in;
  const gint64 shift = (gint64)c->lay.hz[rx] - sh->band[g->band].centre;
  DdcRx *x = &c->drx[rx];
  if (x->geo == d && x->k == k && x->shift == shift && x->band == g->band && x->in == in) { return x; }
  const double t0 = ts_ns();
  double units = 0;
  DdcIn *s = &c->din[gi][in];
  if (s->geo != d || s->k != k || s->band != g->band) {
    if (s->n < d->nf) {
      ffree(s->xb);
      s->xb = fftw_alloc_complex(d->nf);
      s->n = d->nf;
    }
    s->ok = ring_read(r, in, k * (gint64)d->l, d->nf, ring_end, sh->frame) == d->nf;
    if (s->ok) {
      skim_p1ddc_spectrum(d, sh->frame, s->xb);
      units += skim_p1ddc_units(d, TRUE) * d->l / d->rb;
    }
    s->geo = d;
    s->k = k;
    s->band = g->band;
  }
  if (x->n < d->lc) {
    ffree(x->out);
    x->out = fftw_alloc_complex(d->lc);
    x->n = d->lc;
  }
  x->ok = s->ok;
  if (s->ok) {
    skim_p1ddc_out(d, s->xb, k, shift, x->out);
    units += skim_p1ddc_units(d, FALSE) * d->l / d->rb;
  }
  x->geo = d;
  x->k = k;
  x->shift = shift;
  x->band = g->band;
  x->in = in;
  sh->ddc_acc_ns += ts_ns() - t0;
  sh->ddc_acc_units += units;
  return x;
}

/* The DDC receivers dr[] of group gi: their samples [cur, cur + len) —
 * frame by frame, so that every receiver's frame comes from one spectrum;
 * at and past the group's reach, zeros. */
static void ddc_samples(SkimHdShare *sh, Client *c, guint gi, const Ring *r, gint64 ring_end, gint64 end,
                        const guint *dr, guint ndr, guint len, float (*out)[RX_FLOATS]) {
  const Group *g = &c->grp[gi];
  const SkimP1Ddc *d = g->geo;
  const gint64 stop = g->cur + (gint64)len;
  for (gint64 pos = g->cur; pos < stop;) {
    const gint64 k = floor_div(pos - d->oc, d->lc);
    const gint64 f0 = k * (gint64)d->lc + d->oc;
    const guint run = (guint)(MIN(stop, f0 + (gint64)d->lc) - pos);
    const guint at = (guint)(pos - g->cur);
    for (guint i = 0; i < ndr; i++) {
      float *o = out[dr[i]] + 2 * (gsize)at;
      const DdcRx *x = pos < end ? ddc_rx(sh, c, gi, dr[i], r, ring_end, k) : NULL;
      if (!x || !x->ok) {
        memset(o, 0, sizeof(float) * 2 * run);
        continue;
      }
      const fftw_complex *src = x->out + (pos - f0);
      for (guint j = 0; j < run; j++) {
        o[2 * j] = (float)src[j][0];
        o[2 * j + 1] = (float)src[j][1];
      }
    }
    pos += run;
  }
}

/* Group gi's next len samples from its cursor — the band's frames of its
 * pass-through receivers' inputs into pass[in], its DDC receivers' into
 * ddc[rx] —, the cursor moved on: zeros where there are none. */
static void group_frames(SkimHdShare *sh, Client *c, guint gi, guint len, float (*pass)[RX_FLOATS],
                         float (*ddc)[RX_FLOATS], gint64 now) {
  Group *g = &c->grp[gi];
  Band *bd = &sh->band[g->band];
  const Ring *r = g_atomic_pointer_get(&bd->ring);
  const gint64 ring_end = r ? __atomic_load_n(&r->wr_end, __ATOMIC_ACQUIRE) : 0;
  const gint64 t_end = r ? __atomic_load_n(&r->t_end_us, __ATOMIC_RELAXED) : 0;
  const Reach x = group_reach(sh, g, r, ring_end);
  const gint64 end = x.end;
  const gint64 dfr = (gint64)(d_us(sh, c) * 1e-6 * x.rate);
  if (!g->anchored && ring_end > 0 && now - t_end < G_USEC_PER_SEC) {
    g->cur = end - dfr;                          /* D behind the newest frame          */
    g->anchored = TRUE;
    g->anchors++;
    g->hole_us = g->fresh_us = 0;
  }
  if (g->anchored) {
    if (end - g->cur > x.cap - (gint64)len) {    /* fell behind the ring               */
      g->cur = end - dfr;
      g->anchors++;
    }
    if (g->cur + (gint64)len > end) {            /* past the newest frame: a hole       */
      if (!g->hole_us) {
        g->hole_us = now;
        g->hole_end = end;
        g->fresh_us = 0;
      } else if (end > g->hole_end && !g->fresh_us) {
        g->fresh_us = now;                       /* frames come again, behind the cursor */
      }
      if (g->fresh_us && now - g->fresh_us > FRESH_HOLD_US) {
        /* fresh, not late: the source lost them (its index short of the
         * time) — on from the first frame not sent, so none is skipped,
         * unless that leaves the buffer past twice its size */
        const gboolean from_hi = g->data_hi > 0 && end - g->data_hi <= 2 * dfr &&
                                 g->data_hi >= end - x.cap + (gint64)len;
        g->cur = from_hi ? MIN(g->data_hi, end - dfr) : end - dfr;
        g->anchors++;
        g->hole_us = g->fresh_us = 0;
      }
    } else {
      g->hole_us = g->fresh_us = 0;
    }
    const double level = (double)(end - g->cur) / x.rate;
    if (!g->level_set) {
      g->level = level;
      g->level_set = TRUE;
    }
  }
  gboolean want[2] = { FALSE, FALSE };
  guint dr[8], ndr = 0;
  for (guint k = 0; k < c->lay.nrx; k++) {
    if (c->rx[k].grp != (int)gi) { continue; }
    if (c->rx[k].how == HOW_DDC) {
      dr[ndr++] = k;
    } else {
      want[c->rx[k].in] = TRUE;
    }
  }
  if (!g->anchored) {
    for (guint k = 0; k < 2; k++) {
      if (want[k]) { memset(pass[k], 0, sizeof(float) * 2 * len); }
    }
    for (guint i = 0; i < ndr; i++) { memset(ddc[dr[i]], 0, sizeof(float) * 2 * len); }
    return;
  }
  for (guint k = 0; k < 2; k++) {
    if (want[k]) { ring_read(r, k, g->cur, len, end, pass[k]); }
  }
  if (ndr) { ddc_samples(sh, c, gi, r, ring_end, end, dr, ndr, len, ddc); }
  /* anchored anew behind frames already sent (the source lost some: its
   * index is short of the time): those go as zeros, so the client's
   * samples stay its time and none comes twice */
  if (g->cur < g->data_hi) {
    const guint z = (guint)MIN(g->data_hi - g->cur, (gint64)len);
    for (guint k = 0; k < 2; k++) {
      if (want[k]) { memset(pass[k], 0, sizeof(float) * 2 * z); }
    }
    for (guint i = 0; i < ndr; i++) { memset(ddc[dr[i]], 0, sizeof(float) * 2 * z); }
  }
  if (end > g->cur) { g->data_hi = MAX(g->data_hi, MIN(g->cur + (gint64)len, end)); }   /* sent as data */
  g->cur += len;
}

/* One EP6 packet of client c into pkt. */
static void build_packet(SkimHdShare *sh, Client *c, guint8 *pkt, gint64 now) {
  const guint nrx = c->lay.nrx, n = p1w_per_frame(nrx), slot = 6 * nrx + 2, len = 2 * n;
  memset(pkt, 0, P1W_PKT_BYTES);
  pkt[0] = 0xEF;
  pkt[1] = 0xFE;
  pkt[2] = 0x01;
  pkt[3] = 0x06;
  const guint32 be = htonl(c->seq++);
  memcpy(pkt + 4, &be, 4);
  if (c->stamp) {                                /* an IonoSpotter that phases: the epoch and */
    p1w_ep6_stamp(pkt + 8, pkt + 8 + P1W_FRAME_BYTES, c->epoch, c->ix, 0);   /* the sample's index */
  } else {
    for (guint f = 0; f < 2; f++) {
      memcpy(pkt + 8 + f * P1W_FRAME_BYTES, P1W_EP6_HEADER + 8 * c->hdr, 8);
      c->hdr = (c->hdr + 1) % P1W_EP6_HEADERS;
    }
  }
  c->ix += len;
  float pass[8][2][RX_FLOATS];                   /* a group's inputs: len ≤ 2 × 63 frames */
  float ddc[8][RX_FLOATS];                       /* a DDC receiver's samples              */
  for (guint g = 0; g < c->ngrp; g++) { group_frames(sh, c, g, len, pass[g], ddc, now); }
  for (guint r = 0; r < nrx; r++) {
    const int g = c->rx[r].grp;
    c->samples += len;
    if (g < 0) {
      c->zeros += len;
      continue;
    }
    const float *iq = c->rx[r].how == HOW_DDC ? ddc[r] : pass[g][c->rx[r].in];
    for (guint j = 0; j < len; j++) {
      guint8 *p = pkt + 8 + (j / n) * P1W_FRAME_BYTES + 8 + (j % n) * slot + 6 * r;
      const float i = iq[2 * j], q = iq[2 * j + 1];
      if (i == 0.0f && q == 0.0f) { c->zeros++; }
      put24(p, i);
      put24(p + 3, -q);                          /* the wire is RF-inverted          */
    }
  }
}

/* The client's clock: its buffer (the first anchored band's) pulls it;
 * every band's buffer smoothed, for the status. */
static void clock_adjust(SkimHdShare *sh, Client *c, double dt) {
  gboolean set = FALSE;
  c->adj = 0;
  for (guint g = 0; g < c->ngrp; g++) {
    Group *gr = &c->grp[g];
    if (!gr->anchored || gr->hole_us) { continue; }
    Band *bd = &sh->band[gr->band];
    const Ring *r = g_atomic_pointer_get(&bd->ring);
    if (!r) { continue; }
    const Reach x = group_reach(sh, gr, r, __atomic_load_n(&r->wr_end, __ATOMIC_ACQUIRE));
    const double level = (double)(x.end - gr->cur) / x.rate;
    if (!gr->level_set) {
      gr->level = level;
      gr->level_set = TRUE;
    }
    gr->level += (level - gr->level) * MIN(1.0, dt / LEVEL_TAU_S);
    if (!set) {
      c->adj = CLAMP((gr->level - d_us(sh, c) * 1e-6) / ADJ_TAU_S, -ADJ_MAX, ADJ_MAX);
      set = TRUE;
    }
  }
}

/* What a packet moves on: kept before each packet of a batch, so that what
 * the socket does not take is sent again (none skipped, none twice). */
typedef struct {
  guint32 seq;
  guint   hdr;
  guint64 ix;
  Group   grp[8];
  guint64 samples, zeros;
} Snap;

static void snap_take(Snap *s, const Client *c) {
  s->seq = c->seq;
  s->hdr = c->hdr;
  s->ix = c->ix;
  memcpy(s->grp, c->grp, sizeof(s->grp));
  s->samples = c->samples;
  s->zeros = c->zeros;
}

static void snap_back(Client *c, const Snap *s) {
  c->seq = s->seq;
  c->hdr = s->hdr;
  c->ix = s->ix;
  memcpy(c->grp, s->grp, sizeof(s->grp));
  c->samples = s->samples;
  c->zeros = s->zeros;
}

/* k packets this thread was too late for: gone, as on a board's wire — the
 * seq, the C&C cycle and the cursors on by them, so its time stays. */
static void skip_packets(Client *c, guint64 k) {
  const guint len = 2 * p1w_per_frame(c->lay.nrx);
  c->seq += (guint32)k;
  c->hdr = (guint)((c->hdr + 2 * k) % P1W_EP6_HEADERS);
  c->ix += k * len;                              /* the stamps' index: time, as the seq     */
  for (guint g = 0; g < c->ngrp; g++) {
    if (c->grp[g].anchored) { c->grp[g].cur += (gint64)(k * len); }
  }
  c->skipped += k;
}

static void serve(SkimHdShare *sh, gint64 now) {
  static guint8 out[BATCH_MAX * P1W_PKT_BYTES];
  static Snap snap[BATCH_MAX + 1];
  for (guint i = 0; i < sh->clients->len; i++) {
    Client *c = g_ptr_array_index(sh->clients, i);
    const double pps = p1w_pps(client_rate(c), c->lay.nrx);
    const double dt = (double)(now - c->clock_us) / G_USEC_PER_SEC;
    c->clock_us = now;
    clock_adjust(sh, c, dt);
    c->due += dt * pps * (1.0 + c->adj);
    if (c->due > pps * BACKLOG_US / G_USEC_PER_SEC) {   /* this thread stalled          */
      const guint64 k = (guint64)c->due - 1;
      skip_packets(c, k);
      c->due -= (double)k;
    }
    for (guint rounds = 0; c->due >= 1.0 && rounds < 4; rounds++) {
      const guint m = MIN((guint)c->due, (guint)BATCH_MAX);
      for (guint k = 0; k < m; k++) {
        snap_take(&snap[k], c);
        build_packet(sh, c, out + k * P1W_PKT_BYTES, now);
      }
      snap_take(&snap[m], c);
      if (error_pending(sh)) { read_errqueue(sh, now); }
      const int r = send_batch(sh, &c->addr, &c->pi, out, m, P1W_PKT_BYTES);
      const guint sent = r > 0 ? (guint)r : 0;
      if (sent < m) { snap_back(c, &snap[sent]); }   /* the rest again, next tick       */
      if (r < 0 && read_errqueue(sh, now) == 0) {   /* its own refusal: a run of it = gone */
        if (!c->icmp_first_us || now - c->icmp_last_us > ICMP_GAP_US) { c->icmp_first_us = now; }
        c->icmp_last_us = now;
      }
      c->pkts += sent;
      c->due -= sent;
      if (sent < m) { break; }
    }
  }
}

/* ---- housekeeping, the clients' file ---------------------------------------------------- */

static void save_clients(SkimHdShare *sh) {
  if (!sh->path) { return; }
  GString *s = g_string_new("# IonoSpotter's shared IQ: the clients streaming, for the next process "
                            "(docs/SHARE.md)\n");
  const gint64 real = g_get_real_time();
  g_string_append_printf(s, "v1\t%" G_GINT64_FORMAT "\n", real);
  for (guint i = 0; i < sh->clients->len; i++) {
    const Client *c = g_ptr_array_index(sh->clients, i);
    char a[INET_ADDRSTRLEN], l[INET_ADDRSTRLEN], d[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &c->addr.sin_addr, a, sizeof(a));
    inet_ntop(AF_INET, &c->pi.ipi_addr, l, sizeof(l));
    inet_ntop(AF_INET, &c->pi.ipi_spec_dst, d, sizeof(d));
    g_string_append_printf(s, "%s\t%u\t%s\t%s\t%d\t%u\t%u\t%u,%u,%u,%u,%u,%u,%u,%u\t%d\t%u\t%u\t%d\t%d\t%u\t%u\t%"
                           G_GINT64_FORMAT "\t%d\t%u\n", a, ntohs(c->addr.sin_port), l, d, c->pi.ipi_ifindex,
                           c->lay.nrx, c->lay.rate_code, c->lay.hz[0], c->lay.hz[1], c->lay.hz[2],
                           c->lay.hz[3], c->lay.hz[4], c->lay.hz[5], c->lay.hz[6], c->lay.hz[7],
                           c->lay.adc_seen, c->lay.adc[0], c->lay.adc[1], c->marked,
                           c->keepalive ? 1 : c->periodic ? 2 : 0, c->seq,
                           c->hdr, c->start_real_us, c->stamp, c->epoch);
  }
  GError *e = NULL;
  if (!g_file_set_contents(sh->path, s->str, (gssize)s->len, &e)) {
    g_warning("share: %s: %s", sh->path, e->message);
    g_clear_error(&e);
  }
  g_string_free(s, TRUE);
}

/* The clients written down by the process before (a restart, an update):
 * streaming on where they were — the seq by the time since. */
static void load_clients(SkimHdShare *sh, gint64 now) {
  if (!sh->path) { return; }
  char *txt = NULL;
  if (!g_file_get_contents(sh->path, &txt, NULL, NULL)) { return; }
  char **lines = g_strsplit(txt, "\n", -1);
  g_free(txt);
  gint64 saved = 0;
  const gint64 real = g_get_real_time();
  for (char **ln = lines; *ln; ln++) {
    if (!**ln || **ln == '#') { continue; }
    char **f = g_strsplit(*ln, "\t", -1);
    const guint nf = g_strv_length(f);
    if (nf == 2 && strcmp(f[0], "v1") == 0) {
      saved = g_ascii_strtoll(f[1], NULL, 10);
    } else if ((nf == 16 || nf == 18) && saved && real - saved >= 0 && real - saved < (gint64)RESUME_MAX_S * G_USEC_PER_SEC &&
               sh->clients->len < sh->lim.clients) {
      Client *c = g_new0(Client, 1);
      c->addr.sin_family = AF_INET;
      gboolean ok = inet_pton(AF_INET, f[0], &c->addr.sin_addr) == 1 &&
                    inet_pton(AF_INET, f[2], &c->pi.ipi_addr) == 1 &&
                    inet_pton(AF_INET, f[3], &c->pi.ipi_spec_dst) == 1 &&
                    skim_hd_share_lan(c->addr.sin_addr.s_addr);
      c->addr.sin_port = htons((guint16)g_ascii_strtoull(f[1], NULL, 10));
      c->pi.ipi_ifindex = (int)g_ascii_strtoll(f[4], NULL, 10);
      p1w_layout_init(&c->lay);
      c->lay.nrx = CLAMP((guint)g_ascii_strtoull(f[5], NULL, 10), 1u, 8u);
      c->lay.rate_code = (guint)g_ascii_strtoull(f[6], NULL, 10) & 3;
      char **hz = g_strsplit(f[7], ",", -1);
      ok &= g_strv_length(hz) == 8;
      for (guint r = 0; ok && r < 8; r++) { c->lay.hz[r] = (guint32)g_ascii_strtoull(hz[r], NULL, 10); }
      g_strfreev(hz);
      c->lay.adc_seen = (int)g_ascii_strtoll(f[8], NULL, 10);
      c->lay.adc[0] = (guint8)g_ascii_strtoull(f[9], NULL, 10);
      c->lay.adc[1] = (guint8)g_ascii_strtoull(f[10], NULL, 10);
      c->marked = g_ascii_strtoll(f[11], NULL, 10) != 0;
      const gint64 alive = g_ascii_strtoll(f[12], NULL, 10);   /* 1 keep-alive, 2 its EP2 all along */
      c->keepalive = alive == 1;
      c->periodic = alive == 2;
      const double pps = p1w_pps(client_rate(c), c->lay.nrx);
      const double gone = (double)(real - saved) / G_USEC_PER_SEC;
      const guint64 skip = (guint64)llround(gone * pps);   /* the restart's time, as lost packets */
      c->seq = (guint32)(g_ascii_strtoull(f[13], NULL, 10) + skip);
      c->hdr = (guint)((g_ascii_strtoull(f[14], NULL, 10) + 2 * skip) % P1W_EP6_HEADERS);
      c->start_real_us = g_ascii_strtoll(f[15], NULL, 10);
      if (nf == 18) {                            /* its stamps: a new epoch from here (the  */
        c->stamp = g_ascii_strtoll(f[16], NULL, 10) != 0;   /* process before's samples end) */
        c->epoch = (guint8)(g_ascii_strtoull(f[17], NULL, 10) + 1);
      }
      c->loop = (ntohl(c->addr.sin_addr.s_addr) >> 24) == 127 || own_addr(sh, c->addr.sin_addr.s_addr, now);
      c->resumed = TRUE;
      c->clock_us = now;
      c->heard_us = now;                         /* one that gives a sign of life: 5 s to give it again */
      if (ok && !client_find(sh, &c->addr)) {
        g_ptr_array_add(sh->clients, c);
        map_client(sh, c, TRUE);
        g_message("share: %s:%s streams on after a restart (%u RX × %u kHz, %.1f s away)", f[0], f[1],
                  c->lay.nrx, client_rate(c) / 1000, gone);
      } else {
        client_free(c);
      }
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  (void)g_unlink(sh->path);
}

static void housekeeping(SkimHdShare *sh, gint64 now) {
  for (guint i = 0; i < sh->clients->len;) {
    Client *c = g_ptr_array_index(sh->clients, i);
    if (c->icmp_first_us && now - c->icmp_last_us > ICMP_GAP_US) { c->icmp_first_us = c->icmp_last_us = 0; }
    char why[80] = "";
    if (c->icmp_first_us && c->icmp_last_us - c->icmp_first_us >= (gint64)sh->lim.orphan_s * G_USEC_PER_SEC) {
      g_snprintf(why, sizeof(why), "gone: it answers only port-unreachable for %u s", sh->lim.orphan_s);
    } else if ((c->keepalive || c->periodic) && now - c->heard_us > SILENT_US) {
      g_snprintf(why, sizeof(why), "gone: no control words for %d s", (int)(SILENT_US / G_USEC_PER_SEC));
    }
    if (why[0]) {
      client_remove(sh, c, why);
      continue;
    }
    i++;
  }
  for (guint i = 0; i < sh->npend;) {
    if (now - sh->pend[i].t_us > PENDING_US) {
      sh->pend[i] = sh->pend[--sh->npend];
    } else {
      i++;
    }
  }
  if (now - sh->last_rate_us >= G_USEC_PER_SEC) {     /* the clients' Mb/s and zeros  */
    const double dt = (double)(now - sh->last_rate_us) / G_USEC_PER_SEC;
    guint rx = 0;
    for (guint i = 0; i < sh->clients->len && sh->last_rate_us; i++) {
      Client *c = g_ptr_array_index(sh->clients, i);
      c->mbps_now = (double)(c->pkts - c->pkts_was) * (P1W_PKT_BYTES + 42) * 8 / 1e6 / dt;
      const guint64 ds = c->samples - c->samples_was;
      c->zeros_now = ds ? (double)(c->zeros - c->zeros_was) / (double)ds : 0;
      minute_take(sh, c);                          /* … and the minute's (the history) */
      rx += c->lay.nrx;
    }
    sh->m.clients = MAX(sh->m.clients, sh->clients->len);
    sh->m.rx = MAX(sh->m.rx, rx);
    sh->last_rate_us = now;
  }
  if (now - sh->readmit_us >= READMIT_US) {      /* receivers refused the DDC: again */
    sh->readmit_us = now;
    for (guint i = 0; i < sh->clients->len; i++) {
      Client *c = g_ptr_array_index(sh->clients, i);
      for (guint r = 0; r < c->lay.nrx; r++) {
        if (c->rx[r].how == HOW_CPU || c->rx[r].how == HOW_THERMAL) {
          map_client(sh, c, FALSE);
          break;
        }
      }
    }
  }
  if (sh->dirty) {
    if (!sh->dirty_us) { sh->dirty_us = now; }
    if (now - sh->dirty_us >= SAVE_US) {
      save_clients(sh);
      sh->dirty = FALSE;
      sh->dirty_us = 0;
    }
  }
}

static gpointer share_thread(gpointer data) {
  SkimHdShare *sh = data;
  guint8 buf[2048];
  sh->load_t0_us = g_get_monotonic_time();
  while (g_atomic_int_get(&sh->run)) {
    struct pollfd p = { .fd = sh->fd, .events = POLLIN };
    g_mutex_lock(&sh->lock);
    const gboolean idle = sh->clients->len == 0;
    g_mutex_unlock(&sh->lock);
    poll(&p, 1, idle ? IDLE_MS : TICK_MS);
    const gint64 t0 = g_get_monotonic_time();
    g_mutex_lock(&sh->lock);
    if (p.revents & POLLERR) { read_errqueue(sh, t0); }
    for (guint k = 0; k < 256; k++) {
      union {
        char           b[CMSG_SPACE(sizeof(struct in_pktinfo))];
        struct cmsghdr align;
      } ctl;
      struct sockaddr_in from;
      struct iovec iov = { buf, sizeof(buf) };
      struct msghdr mh = { .msg_name = &from, .msg_namelen = sizeof(from), .msg_iov = &iov, .msg_iovlen = 1,
                           .msg_control = ctl.b, .msg_controllen = sizeof(ctl.b) };
      const gssize n = recvmsg(sh->fd, &mh, MSG_DONTWAIT);
      if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) { break; }
        read_errqueue(sh, t0);                   /* an error queued: it is told there  */
        continue;
      }
      struct in_pktinfo pi = { 0 };
      for (struct cmsghdr *cm = CMSG_FIRSTHDR(&mh); cm; cm = CMSG_NXTHDR(&mh, cm)) {
        if (cm->cmsg_level == IPPROTO_IP && cm->cmsg_type == IP_PKTINFO) { memcpy(&pi, CMSG_DATA(cm), sizeof(pi)); }
      }
      on_packet(sh, buf, n, &from, &pi, t0);
    }
    serve(sh, t0);
    if (t0 - sh->last_house_us >= 100000) {
      housekeeping(sh, t0);
      sh->last_house_us = t0;
    }
    g_mutex_unlock(&sh->lock);
    const gint64 t1 = g_get_monotonic_time();
    sh->busy_us += t1 - t0;
    if (t1 - sh->load_t0_us >= 2 * G_USEC_PER_SEC) {
      g_mutex_lock(&sh->lock);
      const double span = (double)(t1 - sh->load_t0_us);
      sh->load = (double)sh->busy_us / span;
      sh->ddc_load = sh->ddc_acc_ns * 1e-3 / span;
      sh->m.busy_us += sh->busy_us;                /* the minute's (the history)   */
      sh->m.span_us += t1 - sh->load_t0_us;
      sh->m.ddc_ns += sh->ddc_acc_ns;
      if (sh->ddc_acc_units > 1e6) {             /* enough work to say what a unit costs */
        sh->ddc_ns += (sh->ddc_acc_ns / sh->ddc_acc_units - sh->ddc_ns) * 0.3;
      }
      sh->ddc_acc_ns = sh->ddc_acc_units = 0;
      g_mutex_unlock(&sh->lock);
      sh->busy_us = 0;
      sh->load_t0_us = t1;
    }
  }
  return NULL;
}

/* ---- the API ----------------------------------------------------------------------------- */

SkimHdShare *skim_hd_share_new(const SkimHdShareBand *bands, guint nb, const SkimHdShareLimits *lim,
                               GError **error) {
  struct sockaddr_in local = { .sin_family = AF_INET, .sin_port = htons(SKIM_HD_SHARE_PORT),
                               .sin_addr.s_addr = htonl(INADDR_ANY) };
  if (lim->bind && lim->bind[0]) {
    char *h = g_strdup(lim->bind);
    char *colon = strrchr(h, ':');
    if (colon) {
      local.sin_port = htons((guint16)g_ascii_strtoull(colon + 1, NULL, 10));
      *colon = '\0';
    }
    if (h[0] && inet_pton(AF_INET, h, &local.sin_addr) != 1) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "share: bad address %s", lim->bind);
      g_free(h);
      return NULL;
    }
    g_free(h);
  }
  const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (fd < 0) {
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "share: socket: %s", g_strerror(errno));
    return NULL;
  }
  if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
    const int e = errno;
    char a[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &local.sin_addr, a, sizeof(a));
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(e), "UDP %s:%u: %s", a, ntohs(local.sin_port),
                e == EADDRINUSE ? "in use (another program is a Red Pitaya here)" : g_strerror(e));
    close(fd);
    return NULL;
  }
  const int one = 1;
  setsockopt(fd, IPPROTO_IP, IP_PKTINFO, &one, sizeof(one));
  setsockopt(fd, IPPROTO_IP, IP_RECVERR, &one, sizeof(one));
  const int sndbuf = 4 << 20;                    /* ≤ net.core.wmem_max: the pace is even */
  setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
  socklen_t ll = sizeof(local);
  getsockname(fd, (struct sockaddr *)&local, &ll);

  SkimHdShare *sh = g_new0(SkimHdShare, 1);
  sh->fd = fd;
  sh->local = local;
  sh->port = ntohs(local.sin_port);
  sh->lim = *lim;
  sh->lim.clients = CLAMP(lim->clients ? lim->clients : 4u, 1u, 8u);
  sh->lim.orphan_s = lim->orphan_s ? lim->orphan_s : 10;
  sh->lim.default_input = lim->default_input ? 1 : 0;
  sh->lim.bind = NULL;
  sh->lim.state_dir = NULL;
  sh->bind_text = lim->bind ? g_strdup(lim->bind) : NULL;
  sh->path = lim->state_dir ? g_build_filename(lim->state_dir, "share-clients.tsv", NULL) : NULL;
  sh->gso = TRUE;
  sh->nb = MIN(nb, (guint)SKIM_HD_SHARE_MAX_BANDS);
  for (guint b = 0; b < sh->nb; b++) {
    Band *bd = &sh->band[b];
    g_strlcpy(bd->name, bands[b].name, sizeof(bd->name));
    bd->centre = llround(bands[b].centre_hz);
    bd->rate = bands[b].rate;
    bd->phased = bands[b].phased;
    bd->input = bands[b].phased ? 0 : MIN(bands[b].input, 1u);
    /* what is shared, of what the band is received on */
    const guint8 recv = bd->phased ? 3 : (guint8)(1u << bd->input);
    bd->shared = bands[b].shared & recv;
  }
  /* the DDC's frames for every client rate from each shared band's (FFTW's
   * planner here, before the thread: never in it) */
  guint nf_max = 0;
  for (guint b = 0; b < sh->nb; b++) {
    const int a = rate_code(sh->band[b].rate);
    if (a < 0 || !sh->band[b].shared) { continue; }
    for (guint k = 0; k < 4; k++) {
      if (!sh->geo[a][k]) {
        sh->geo[a][k] = skim_p1ddc_new(sh->band[b].rate, 48000u << k);
        if (sh->geo[a][k]) { nf_max = MAX(nf_max, sh->geo[a][k]->nf); }
      }
    }
  }
  sh->frame = g_new0(float, 2 * (gsize)MAX(nf_max, 1u));
  sh->ddc_ns = lim->ddc_ns > 0 ? lim->ddc_ns : DDC_NS_PRIOR;
  skim_hpsdr_own_nonce(sh->nonce);
  g_mutex_init(&sh->lock);
  sh->clients = g_ptr_array_new_with_free_func(client_free);
  sh->m.t0_us = g_get_monotonic_time();          /* the history's first minute     */
  load_clients(sh, g_get_monotonic_time());
  g_atomic_int_set(&sh->run, 1);
  sh->thread = g_thread_new("skim-p1share", share_thread, sh);
  return sh;
}

void skim_hd_share_free(SkimHdShare *sh) {
  if (!sh) { return; }
  g_atomic_int_set(&sh->run, 0);
  g_thread_join(sh->thread);
  save_clients(sh);                              /* for the next process          */
  close(sh->fd);
  for (guint b = 0; b < sh->nb; b++) {
    Ring *r = sh->band[b].ring;
    if (!r) { continue; }
    g_free(r->iq[0]);
    g_free(r->iq[1]);
    g_mutex_clear(&r->wlock);
    g_free(r);
  }
  g_ptr_array_unref(sh->clients);
  for (guint a = 0; a < 4; a++) {
    for (guint k = 0; k < 4; k++) { skim_p1ddc_free(sh->geo[a][k]); }
  }
  g_free(sh->frame);
  g_mutex_clear(&sh->lock);
  g_free(sh->offline);
  g_free(sh->disabled);
  g_free(sh->bind_text);
  g_free(sh->path);
  g_free(sh);
}

gboolean skim_hd_share_band_used(SkimHdShare *sh, guint b) {
  return sh && b < 32 && ((guint)g_atomic_int_get(&sh->used) >> b & 1);
}

guint16 skim_hd_share_port(SkimHdShare *sh) { return sh ? sh->port : 0; }

void skim_hd_share_tick(SkimHdShare *sh, const char *offline, const char *const *band_why, const char *ddc_no) {
  if (!sh) { return; }
  g_mutex_lock(&sh->lock);
  g_strlcpy(sh->ddc_no, ddc_no ? ddc_no : "", sizeof(sh->ddc_no));
  if (g_strcmp0(offline, sh->offline) != 0) {
    g_free(sh->offline);
    sh->offline = g_strdup(offline);
  }
  for (guint b = 0; b < sh->nb; b++) {
    g_strlcpy(sh->band[b].why, band_why && band_why[b] ? band_why[b] : "", sizeof(sh->band[b].why));
  }
  g_mutex_unlock(&sh->lock);
}

gboolean skim_hd_share_stop(SkimHdShare *sh, const char *key) {
  if (!sh || !key) { return FALSE; }
  gboolean done = FALSE;
  g_mutex_lock(&sh->lock);
  for (guint i = 0; i < sh->clients->len && !done; i++) {
    Client *c = g_ptr_array_index(sh->clients, i);
    char a[INET_ADDRSTRLEN + 8];
    inet_ntop(AF_INET, &c->addr.sin_addr, a, INET_ADDRSTRLEN);
    char k[INET_ADDRSTRLEN + 8];
    g_snprintf(k, sizeof(k), "%s:%u", a, ntohs(c->addr.sin_port));
    if (strcmp(k, key) == 0) {
      client_remove(sh, c, "stopped by the manager");
      done = TRUE;
    }
  }
  g_mutex_unlock(&sh->lock);
  return done;
}

void skim_hd_share_disable(SkimHdShare *sh, const char *why) {
  if (!sh) { return; }
  g_mutex_lock(&sh->lock);
  if (!sh->disabled) {
    sh->disabled = g_strdup(why ? why : "off");
    g_message("share: not serving — %s", sh->disabled);
    while (sh->clients->len) { client_remove(sh, g_ptr_array_index(sh->clients, 0), "stopped: the share is off"); }
    sh->npend = 0;
  }
  g_mutex_unlock(&sh->lock);
}

void skim_hd_share_minute(SkimHdShare *sh, SkimHdShareMinute *m) {
  *m = (SkimHdShareMinute){ 0, 0, 0, NAN, NAN, NAN, NAN };
  if (!sh) { return; }
  g_mutex_lock(&sh->lock);
  const gint64 now = g_get_monotonic_time();
  guint rx = 0;
  for (guint i = 0; i < sh->clients->len; i++) {
    Client *c = g_ptr_array_index(sh->clients, i);
    minute_take(sh, c);
    rx += c->lay.nrx;
  }
  const double span_s = sh->m.t0_us ? (double)(now - sh->m.t0_us) / G_USEC_PER_SEC : 0;
  m->clients = MAX(sh->m.clients, sh->clients->len);
  m->rx = MAX(sh->m.rx, rx);
  m->mbps = span_s > 0 ? (double)sh->m.pkts * (P1W_PKT_BYTES + 42) * 8 / 1e6 / span_s : 0;
  if (sh->m.samples) { m->zeros = 100.0 * (double)sh->m.zeros / (double)sh->m.samples; }
  if (sh->m.pkts + sh->m.skipped) {
    m->late = 100.0 * (double)sh->m.skipped / (double)(sh->m.pkts + sh->m.skipped);
  }
  if (sh->m.span_us) {
    m->cpu = 100.0 * (double)sh->m.busy_us / (double)sh->m.span_us;
    m->ddc = 100.0 * sh->m.ddc_ns * 1e-3 / (double)sh->m.span_us;
  }
  memset(&sh->m, 0, sizeof sh->m);               /* the next minute's, from what runs now */
  sh->m.t0_us = now;
  sh->m.clients = sh->clients->len;
  sh->m.rx = rx;
  g_mutex_unlock(&sh->lock);
}

void skim_hd_share_json(SkimHdShare *sh, GString *o, gboolean with_addr) {
  if (!sh) {
    g_string_append(o, "null");
    return;
  }
  g_mutex_lock(&sh->lock);
  const gint64 now = g_get_monotonic_time();
  char n[3][G_ASCII_DTOSTR_BUF_SIZE];
  g_string_append_printf(o, "{\"port\":%u,\"clients_max\":%u,\"mbps_max\":%s,\"default_input\":%u,"
                         "\"load\":%s,\"ddc_load\":%s,\"refused\":%" G_GUINT64_FORMAT ",",
                         sh->port, sh->lim.clients, g_ascii_formatd(n[0], sizeof n[0], "%.0f", sh->lim.mbps),
                         sh->lim.default_input + 1, g_ascii_formatd(n[1], sizeof n[1], "%.4f", sh->load),
                         g_ascii_formatd(n[2], sizeof n[2], "%.4f", sh->ddc_load), sh->refused);
  g_string_append_printf(o, "\"ddc_ns\":%s,", g_ascii_formatd(n[0], sizeof n[0], "%.3f", sh->ddc_ns));
  if (sh->ddc_no[0]) { g_string_append_printf(o, "\"ddc_no\":\"%s\",", sh->ddc_no); }
  g_string_append(o, "\"offline\":");
  if (sh->offline) {
    g_string_append_c(o, '"');
    skim_json_append(o, sh->offline);
    g_string_append_c(o, '"');
  } else {
    g_string_append(o, "null");
  }
  g_string_append(o, ",\"disabled\":");
  if (sh->disabled) {
    g_string_append_c(o, '"');
    skim_json_append(o, sh->disabled);
    g_string_append_c(o, '"');
  } else {
    g_string_append(o, "null");
  }
  if (sh->refused) { g_string_append_printf(o, ",\"refused_why\":\"%s\"", sh->refused_why); }
  g_string_append(o, ",\"bands\":[");
  for (guint b = 0; b < sh->nb; b++) {
    const Band *bd = &sh->band[b];
    g_string_append_printf(o, "%s{\"band\":\"%s\",\"hz\":%" G_GINT64_FORMAT ",\"rate\":%u,\"in\":[", b ? "," : "",
                           bd->name, bd->centre, bd->rate);
    gboolean first = TRUE;
    for (guint k = 0; k < 2; k++) {
      if (bd->shared >> k & 1) {
        g_string_append_printf(o, "%s%u", first ? "" : ",", k + 1);
        first = FALSE;
      }
    }
    g_string_append_printf(o, "],\"used\":%s", ((guint)g_atomic_int_get(&sh->used) >> b & 1) ? "true" : "false");
    if (bd->why[0]) {
      g_string_append(o, ",\"why\":\"");
      skim_json_append(o, bd->why);
      g_string_append_c(o, '"');
    }
    g_string_append_c(o, '}');
  }
  g_string_append(o, "],\"clients\":[");
  for (guint i = 0; i < sh->clients->len; i++) {
    const Client *c = g_ptr_array_index(sh->clients, i);
    g_string_append_printf(o, "%s{", i ? "," : "");
    if (with_addr) {
      char a[INET_ADDRSTRLEN];
      inet_ntop(AF_INET, &c->addr.sin_addr, a, sizeof(a));
      g_string_append_printf(o, "\"addr\":\"%s:%u\",", a, ntohs(c->addr.sin_port));
    }
    const char *alive = c->keepalive ? "keepalive" : c->periodic ? "ep2" : "none";
    g_string_append_printf(o, "\"since\":%" G_GINT64_FORMAT ",\"rate\":%u,\"nrx\":%u,\"mbps\":%s,\"zeros\":%s,"
                           "\"heard_s\":%s,\"alive\":\"%s\",\"resumed\":%s,\"ionospotter\":%s,\"local\":%s,"
                           "\"stamped\":%s,\"skipped\":%" G_GUINT64_FORMAT ",\"rx\":[",
                           c->start_real_us / G_USEC_PER_SEC, client_rate(c), c->lay.nrx,
                           g_ascii_formatd(n[0], sizeof n[0], "%.2f", c->mbps_now),
                           g_ascii_formatd(n[1], sizeof n[1], "%.4f", c->zeros_now),
                           c->heard_us ? g_ascii_formatd(n[2], sizeof n[2], "%.0f",
                                                         (double)(now - c->heard_us) / G_USEC_PER_SEC) : "null",
                           alive, c->resumed && !c->confirmed ? "true" : "false", c->marked ? "true" : "false",
                           c->loop ? "true" : "false", c->stamp ? "true" : "false", c->skipped);
    for (guint r = 0; r < c->lay.nrx; r++) {
      const int b = c->rx[r].band;
      g_string_append_printf(o, "%s{\"hz\":%u,\"band\":", r ? "," : "", c->lay.hz[r]);
      if (b >= 0) { g_string_append_printf(o, "\"%s\"", sh->band[b].name); } else { g_string_append(o, "null"); }
      g_string_append_printf(o, ",\"in\":%u,\"how\":\"%s\"", c->rx[r].in + 1u, HOW_NAME[c->rx[r].how]);
      if (c->rx[r].grp >= 0) {
        const Group *g = &c->grp[c->rx[r].grp];
        g_string_append_printf(o, ",\"anchors\":%" G_GUINT64_FORMAT ",\"hole\":%s,\"level_ms\":%s", g->anchors,
                               g->hole_us ? "true" : "false",
                               g->level_set ? g_ascii_formatd(n[0], sizeof n[0], "%.1f", 1e3 * g->level) : "null");
      }
      g_string_append_c(o, '}');
    }
    g_string_append(o, "]}");
  }
  g_string_append(o, "]}");
  g_mutex_unlock(&sh->lock);
}
