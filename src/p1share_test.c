/*
 * ionospotter-p1share-test — the gate p1-share: this PC as a Red Pitaya
 * (src/headless/p1share.c, docs/SHARE.md). No radio and no IonoSpotter
 * around it: the module on 127.0.0.1, a feeder thread a band pushing its
 * blocks as the source does, and raw UDP clients speaking Protocol 1 as the
 * programs do (odd C0s, the ADC word or none, one start and then silence).
 *   - the wire: discovery as Pavel Demin's server answers it (but the MAC),
 *     busy only when full; an IonoSpotter's (SKRP) busy + SKSH, read by the
 *     engine's own client as this process's own share;
 *   - pass-through byte for byte: every frame of a band to a receiver on its
 *     centre and rate as the board sent it — the extremes, the orientation
 *     (Q negated on the wire) —, IN1 and IN2 sample for sample on one index,
 *     a receiver off the bands' centres the DDC's ("ddc"), on none zeros
 *     ("noband"); a receiver that leaves the centre moves no cursor;
 *   - the virtual DDC through the wire: tones where they must be, at their
 *     level, nothing folded; no delay beside a pass-through; IN1 and IN2
 *     sample for sample, retuned in different packets; 48 → 192 and
 *     192 → 48 kHz; a new DDC receiver refused while a guard holds a
 *     decoder off ("thermal") or the CPU has no room ("cpu"), taken once
 *     that is over, a pass-through always;
 *   - the ADC word strictly, the default input for a program without one;
 *   - a foreign EP2 and a foreign stop change nothing; nrx changed mid-run:
 *     the seq goes on, the C&C cycle as Pavel's;
 *   - the pace: packets per 2 s ±1 % with a 48-kHz band's 43-ms blocks and a
 *     150-ms hiccup (no zeros: under the buffer); a stall past the buffer
 *     with the backlog after it: zeros as long, the late frames skipped,
 *     none twice; frames the source lost (its index short of the time):
 *     zeros, then every frame once, in order;
 *   - sign of life: port-unreachable → stopped; a keep-alive client silent
 *     5 s → stopped; at an address's two the oldest is replaced; full = a
 *     start ignored and the discovery busy;
 *   - a restart: the clients written down stream on, the seq on by the time
 *     away; a file 6 min old or an address outside the LAN is not resumed;
 *   - the LAN table.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <arpa/inet.h>
#include <complex.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "engine/hpsdr_p1.h"
#include "headless/p1share.h"
#include "headless/share_hist.h"
#include "../rp/agent/p1_wire.h"
#include "test_tmp.h"

static int fails;
#define CHECK(cond, ...)                                                   \
  do {                                                                     \
    if (cond) { printf("  ok   "); } else { printf("  FAIL "); fails++; }  \
    printf(__VA_ARGS__);                                                   \
    printf("\n");                                                          \
    fflush(stdout);                                                        \
  } while (0)

/* ---- the pattern: frame k of (band, input) as the board's wire --------------- */

static guint32 mix(guint32 x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

/* I: a ramp that names k (mod 2^21), the band and the input; Q: anything in
 * the 24 bits; every 997th frame the extremes (I −1.0 and Q +1.0 as floats,
 * then the largest positive words) */
static void wire_of(guint band, guint in, gint64 k, gint32 *wi, gint32 *wq) {
  if (k % 997 == 0) {
    *wi = -8388608;
    *wq = -8388608;
    return;
  }
  if (k % 997 == 1) {
    *wi = 8388607;
    *wq = 8388607;
    return;
  }
  *wi = (gint32)(((guint32)(k & 0x1FFFFF) << 3 | (band & 3) << 1 | (in & 1))) - 8388608;
  *wq = (gint32)(mix((guint32)k * 2654435761u ^ band * 0x9e3779b9u ^ in * 0x85ebca6bu) & 0xFFFFFF) - 8388608;
}

/* the frame a sample names: k, or -1 (an extreme: by its neighbours) */
static gint64 k_of(gint32 wi, guint *band, guint *in) {
  if (wi == -8388608 || wi == 8388607) { return -1; }
  const guint32 raw = (guint32)(wi + 8388608);
  *in = raw & 1;
  *band = (raw >> 1) & 3;
  return raw >> 3;
}

/* ---- the feeder: a band's blocks at its rate, as the source pushes them ---- */

typedef struct {
  SkimHdShare *sh;
  guint        band, rate, block, input;
  gboolean     phased;
  double       ppm;
  volatile gint run, stall_ms, backlog;
  gint64       k;
  GThread     *t;
  guint        nt;                       /* tones in place of the pattern: Hz from the centre, */
  double       tf[3], ta[3], tp[3];      /* amplitude, phase; B = ρ·A                          */
  double complex rho;
} Feed;

static gpointer feed_thread(gpointer data) {
  Feed *f = data;
  float *a = g_new(float, 2 * f->block), *b = g_new(float, 2 * f->block);
  gint64 t0 = g_get_monotonic_time();
  while (g_atomic_int_get(&f->run)) {
    const gint st = g_atomic_int_get(&f->stall_ms);
    if (st > 0) {
      g_usleep((gulong)st * 1000);
      if (!g_atomic_int_get(&f->backlog)) { t0 += (gint64)st * 1000; }   /* lost: the index short */
      g_atomic_int_set(&f->stall_ms, 0);
    }
    const double due = (double)(g_get_monotonic_time() - t0) * 1e-6 * f->rate * (1.0 + f->ppm * 1e-6);
    if ((double)(f->k + f->block) > due) {
      g_usleep(1000);
      continue;
    }
    for (guint j = 0; j < f->block; j++) {
      if (f->nt) {
        double complex x = 0;
        for (guint t = 0; t < f->nt; t++) {
          x += f->ta[t] * cexp(I * (f->tp[t] + 2 * G_PI * fmod(f->tf[t] * (double)(f->k + j), f->rate) / f->rate));
        }
        const double complex y = f->rho * x;
        a[2 * j] = (float)creal(x);
        a[2 * j + 1] = (float)cimag(x);
        b[2 * j] = (float)creal(y);
        b[2 * j + 1] = (float)cimag(y);
        continue;
      }
      gint32 wi, wq;
      wire_of(f->band, f->phased ? 0 : f->input, f->k + j, &wi, &wq);
      a[2 * j] = (float)wi / 8388608.0f;
      a[2 * j + 1] = -(float)wq / 8388608.0f;
      if (f->phased) {
        wire_of(f->band, 1, f->k + j, &wi, &wq);
        b[2 * j] = (float)wi / 8388608.0f;
        b[2 * j + 1] = -(float)wq / 8388608.0f;
      }
    }
    skim_hd_share_push(f->sh, f->band, a, f->phased ? b : NULL, f->block);
    f->k += f->block;
  }
  g_free(a);
  g_free(b);
  return NULL;
}

static Feed *feed_new(SkimHdShare *sh, guint band, guint rate, gboolean phased, guint input) {
  Feed *f = g_new0(Feed, 1);
  f->sh = sh;
  f->band = band;
  f->rate = rate;
  f->block = 2048;
  f->phased = phased;
  f->input = input;
  f->run = 1;
  return f;
}

static Feed *feed_start(SkimHdShare *sh, guint band, guint rate, gboolean phased, guint input) {
  Feed *f = feed_new(sh, band, rate, phased, input);
  f->t = g_thread_new("feed", feed_thread, f);
  return f;
}

/* a band of tones (B = ρ·A where phased) */
static Feed *feed_tones(SkimHdShare *sh, guint band, guint rate, gboolean phased, guint input, guint nt,
                        const double *tf, const double *ta, const double *tp, double complex rho) {
  Feed *f = feed_new(sh, band, rate, phased, input);
  f->nt = nt;
  for (guint t = 0; t < nt; t++) {
    f->tf[t] = tf[t];
    f->ta[t] = ta[t];
    f->tp[t] = tp[t];
  }
  f->rho = rho;
  f->t = g_thread_new("feed", feed_thread, f);
  return f;
}

static void feed_stop(Feed *f) {
  if (!f) { return; }
  g_atomic_int_set(&f->run, 0);
  g_thread_join(f->t);
  g_free(f);
}

/* ---- a client: a raw socket ------------------------------------------------- */

typedef struct {
  int     fd;
  guint16 port;
  struct sockaddr_in to;
  guint32 ep2_seq;
} Cli;

static Cli cli_open(const char *addr, guint16 share_port) {
  Cli c = { .fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0) };
  struct sockaddr_in a = { .sin_family = AF_INET };
  inet_pton(AF_INET, addr, &a.sin_addr);
  if (bind(c.fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
    printf("bind %s: %s\n", addr, g_strerror(errno));
    exit(1);
  }
  socklen_t l = sizeof(a);
  getsockname(c.fd, (struct sockaddr *)&a, &l);
  c.port = ntohs(a.sin_port);
  const int big = 8 << 20;
  setsockopt(c.fd, SOL_SOCKET, SO_RCVBUF, &big, sizeof(big));
  c.to.sin_family = AF_INET;
  c.to.sin_port = htons(share_port);
  inet_pton(AF_INET, "127.0.0.1", &c.to.sin_addr);
  return c;
}

static void cli_close(Cli *c) {
  if (c->fd >= 0) { close(c->fd); }
  c->fd = -1;
}

static void cli_send(Cli *c, const guint8 *b, gsize n) {
  (void)sendto(c->fd, b, n, 0, (struct sockaddr *)&c->to, sizeof(c->to));
}

static void cli_drain(Cli *c) {
  guint8 b[2048];
  while (recv(c->fd, b, sizeof(b), MSG_DONTWAIT) > 0) {}
}

static void put_frame(guint8 *f, guint8 c0, guint32 v) {
  f[0] = f[1] = f[2] = 0x7F;
  f[3] = c0;
  f[4] = (guint8)(v >> 24);
  f[5] = (guint8)(v >> 16);
  f[6] = (guint8)(v >> 8);
  f[7] = (guint8)v;
}

static void ep2_send(Cli *c, guint8 c0a, guint32 va, guint8 c0b, guint32 vb) {
  guint8 p[P1W_PKT_BYTES] = { 0xEF, 0xFE, 0x01, 0x02 };
  const guint32 be = htonl(c->ep2_seq++);
  memcpy(p + 4, &be, 4);
  put_frame(p + 8, c0a, va);
  put_frame(p + 520, c0b, vb);
  cli_send(c, p, sizeof(p));
}

/* the layout in five packets: rate and count, the eight frequencies, the
 * ADC word (adc < 0: none — a program for one ADC); mox: the odd C0s */
static void layout(Cli *c, guint nrx, guint rc, const guint32 hz[8], int adc, gboolean mox) {
  const guint8 m = mox ? 1 : 0;
  const guint32 w0 = (guint32)(rc & 3) << 24 | (guint32)((nrx - 1) & 7) << 3;
  ep2_send(c, 0x00 | m, w0, 0x04 | m, hz[0]);
  ep2_send(c, 0x06 | m, hz[1], 0x08 | m, hz[2]);
  ep2_send(c, 0x0A | m, hz[3], 0x0C | m, hz[4]);
  ep2_send(c, 0x0E | m, hz[5], 0x10 | m, hz[6]);
  if (adc >= 0) {
    ep2_send(c, 0x24 | m, hz[7], 0x1C | m, (guint32)(adc & 0xFF) << 24 | (guint32)((adc >> 8) & 0xFF) << 16);
  } else {
    ep2_send(c, 0x24 | m, hz[7], 0x12 | m, 0);   /* the drive level: not ours */
  }
}

static void start_flags(Cli *c, gboolean sksh, guint8 flags) {
  guint8 p[64] = { 0xEF, 0xFE, 0x04, 0x01 };
  if (sksh) {
    memcpy(p + 4, "SKSH", 4);
    p[P1W_START_SKSH_PROTO] = P1W_SKSH_PROTO_NOW;
    p[P1W_START_SKSH_FLAGS] = flags;
  }
  cli_send(c, p, sizeof(p));
}

static void start(Cli *c, gboolean sksh, gboolean keepalive) {
  start_flags(c, sksh, keepalive ? P1W_START_F_KEEPALIVE : 0);
}

static void stop(Cli *c) {
  guint8 p[64] = { 0xEF, 0xFE, 0x04, 0x00 };
  cli_send(c, p, sizeof(p));
}

/* ---- what a client receives --------------------------------------------------- */

typedef struct {
  guint     nrx;
  GArray   *s[8];                  /* gint32 pairs: I, Q as the wire has them */
  GArray   *seq;                   /* guint32 a packet                        */
  GArray   *t;                     /* gint64: its arrival                     */
  GArray   *ix;                    /* guint64 a packet: its stamp's index (G_MAXUINT64: none) */
  GArray   *ep;                    /* guint8 a packet: its stamp's epoch      */
  guint     stamped;               /* packets with the agent's stamps         */
  guint     bad_hdr, bad_cc;       /* not EF FE 01 06 / 7F 7F 7F; a C&C header not in Pavel's cycle */
} Rx;

static void rx_init(Rx *r, guint nrx) {
  memset(r, 0, sizeof(*r));
  r->nrx = nrx;
  for (guint k = 0; k < 8; k++) { r->s[k] = g_array_new(FALSE, FALSE, sizeof(gint32)); }
  r->seq = g_array_new(FALSE, FALSE, sizeof(guint32));
  r->t = g_array_new(FALSE, FALSE, sizeof(gint64));
  r->ix = g_array_new(FALSE, FALSE, sizeof(guint64));
  r->ep = g_array_new(FALSE, FALSE, sizeof(guint8));
}

static void rx_clear(Rx *r) {
  for (guint k = 0; k < 8; k++) { g_array_unref(r->s[k]); }
  g_array_unref(r->seq);
  g_array_unref(r->t);
  g_array_unref(r->ix);
  g_array_unref(r->ep);
}

static gint32 get24(const guint8 *p) {
  gint32 v = (gint32)((guint32)p[0] << 16 | (guint32)p[1] << 8 | p[2]);
  return v & 0x800000 ? v - 0x1000000 : v;
}

static void rx_take(Rx *r, const guint8 *b, gssize n, gint64 now) {
  if (n != P1W_PKT_BYTES || b[0] != 0xEF || b[1] != 0xFE || b[2] != 0x01 || b[3] != 0x06) {
    r->bad_hdr++;
    return;
  }
  guint32 seq;
  memcpy(&seq, b + 4, 4);
  seq = ntohl(seq);
  g_array_append_val(r->seq, seq);
  g_array_append_val(r->t, now);
  /* the agent's stamps (docs/REDPITAYA.md): 78 epoch idx[47:32] flags, 80 idx[31:0] */
  const guint8 *f1 = b + 8, *f2 = b + 8 + P1W_FRAME_BYTES;
  const gboolean st = f1[3] == 0x78 && f2[3] == 0x80;
  const guint64 ix = st ? (guint64)f1[5] << 40 | (guint64)f1[6] << 32 | (guint64)f2[4] << 24 |
                          (guint64)f2[5] << 16 | (guint64)f2[6] << 8 | f2[7] : G_MAXUINT64;
  const guint8 ep = st ? f1[4] : 0;
  g_array_append_val(r->ix, ix);
  g_array_append_val(r->ep, ep);
  if (st) { r->stamped++; }
  const guint per = p1w_per_frame(r->nrx), slot = 6 * r->nrx + 2;
  for (guint f = 0; f < 2; f++) {
    const guint8 *fr = b + 8 + f * P1W_FRAME_BYTES;
    if (fr[0] != 0x7F || fr[1] != 0x7F || fr[2] != 0x7F) { r->bad_hdr++; }
    if (!st && memcmp(fr, P1W_EP6_HEADER + 8 * ((2 * seq + f) % P1W_EP6_HEADERS), 8) != 0) { r->bad_cc++; }
    for (guint j = 0; j < per; j++) {
      for (guint x = 0; x < r->nrx; x++) {
        const guint8 *p = fr + 8 + j * slot + 6 * x;
        const gint32 iq[2] = { get24(p), get24(p + 3) };
        g_array_append_vals(r->s[x], iq, 2);
      }
    }
  }
}

/* read for ms milliseconds, every client given (NULL-ended) into its Rx */
static void read_for(int ms, Cli **c, Rx **r) {
  const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
  guint n = 0;
  while (c[n]) { n++; }
  struct pollfd pf[8];
  guint8 buf[2048];
  for (;;) {
    const gint64 now = g_get_monotonic_time();
    if (now >= end) { break; }
    for (guint i = 0; i < n; i++) { pf[i] = (struct pollfd){ .fd = c[i]->fd, .events = POLLIN }; }
    if (poll(pf, n, (int)MAX(1, (end - now) / 1000)) <= 0) { continue; }
    for (guint i = 0; i < n; i++) {
      if (!(pf[i].revents & POLLIN)) { continue; }
      for (;;) {
        const gssize k = recv(c[i]->fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (k < 0) { break; }
        if (r[i]) { rx_take(r[i], buf, k, g_get_monotonic_time()); }
      }
    }
  }
}

static void read1(int ms, Cli *c, Rx *r) {
  Cli *cc[2] = { c, NULL };
  Rx *rr[2] = { r, NULL };
  read_for(ms, cc, rr);
}

/* a receiver's samples against the pattern of (band, in) */
typedef struct {
  guint64 n, data, lead, zeros;    /* samples, data, zeros before the first data, after it */
  guint   mism, back, skips, holes, wrong;   /* data not the pattern; k not rising; k jumping
                                              * with no zeros between; runs of zeros; another band/input */
  gint64  k_first, k_last, j_first;
  gint64  hole_len[4], hole_jump[4]; /* the first holes: zeros, and k after − k before */
  guint   extremes;
} Ana;

static void analyse(const GArray *s, guint band, guint in, Ana *a) {
  memset(a, 0, sizeof(*a));
  a->k_first = a->k_last = a->j_first = -1;
  const guint n = s->len / 2;
  const gint32 *w = (const gint32 *)s->data;
  a->n = n;
  gint64 *k = g_new(gint64, n);
  for (guint j = 0; j < n; j++) {
    if (w[2 * j] == 0 && w[2 * j + 1] == 0) {
      k[j] = -2;                                 /* a zero sample                    */
      continue;
    }
    guint b = 0, i = 0;
    k[j] = k_of(w[2 * j], &b, &i);
    if (k[j] >= 0 && (b != band || i != in)) { a->wrong++; }
  }
  for (guint j = 0; j < n; j++) {               /* an extreme: by a neighbour        */
    if (k[j] != -1) { continue; }
    if (j + 1 < n && k[j + 1] >= 0) { k[j] = k[j + 1] - 1; }
    else if (j + 2 < n && k[j + 1] == -1 && k[j + 2] >= 0) { k[j] = k[j + 2] - 2; }
    else if (j > 0 && k[j - 1] >= 0) { k[j] = k[j - 1] + 1; }
  }
  gint64 prev = -1, zrun = 0;
  for (guint j = 0; j < n; j++) {
    if (k[j] == -2) {
      if (a->data) {
        a->zeros++;
        zrun++;
      } else {
        a->lead++;
      }
      continue;
    }
    if (k[j] < 0) {
      a->mism++;
      continue;
    }
    gint32 ei, eq;
    wire_of(band, in, k[j], &ei, &eq);
    if (ei != w[2 * j] || eq != w[2 * j + 1]) { a->mism++; }
    if ((ei == -8388608 && eq == -8388608) || (ei == 8388607 && eq == 8388607)) { a->extremes++; }
    if (!a->data) {
      a->k_first = k[j];
      a->j_first = j;
    }
    a->data++;
    if (prev >= 0) {
      if (k[j] <= prev) { a->back++; }
      if (zrun) {
        if (a->holes < 4) {
          a->hole_len[a->holes] = zrun;
          a->hole_jump[a->holes] = k[j] - prev;
        }
        a->holes++;
      } else if (k[j] != prev + 1) {
        a->skips++;
      }
    }
    zrun = 0;
    prev = k[j];
    a->k_last = k[j];
  }
  g_free(k);
}

static gboolean all_zero(const GArray *s) {
  const gint32 *w = (const gint32 *)s->data;
  for (guint j = 0; j < s->len; j++) {
    if (w[j]) { return FALSE; }
  }
  return s->len > 0;
}

/* packets in [t0, t0 + 2 s) of the arrivals */
static guint count_window(const Rx *r, gint64 t0) {
  guint n = 0;
  for (guint i = 0; i < r->t->len; i++) {
    const gint64 t = g_array_index(r->t, gint64, i);
    n += t >= t0 && t < t0 + 2 * G_USEC_PER_SEC;
  }
  return n;
}

static gboolean seq_runs(const Rx *r) {
  for (guint i = 1; i < r->seq->len; i++) {
    if (g_array_index(r->seq, guint32, i) != g_array_index(r->seq, guint32, i - 1) + 1) { return FALSE; }
  }
  return r->seq->len > 0;
}

static char *share_json(SkimHdShare *sh) {
  GString *o = g_string_new(NULL);
  skim_hd_share_json(sh, o, TRUE);
  return g_string_free(o, FALSE);
}

static guint count_of(const char *hay, const char *needle) {
  guint n = 0;
  for (const char *p = strstr(hay, needle); p; p = strstr(p + 1, needle)) { n++; }
  return n;
}

static guint clients_of(SkimHdShare *sh) {
  char *j = share_json(sh);
  const guint n = count_of(j, "\"since\":");
  g_free(j);
  return n;
}

/* ---- tones through the DDC, as a client reads them ----------------------------- */

/* receiver sample j as the true IQ (the wire is RF-inverted: Q negated) */
static double complex iq_at(const GArray *s, guint j) {
  const gint32 *w = (const gint32 *)s->data;
  return (w[2 * j] - I * w[2 * j + 1]) / 8388608.0;
}

/* the first sample of data, and a margin after it (n_skip) */
static guint data_from(const GArray *s, guint n_skip) {
  const guint n = s->len / 2;
  for (guint j = 0; j < n; j++) {
    if (cabs(iq_at(s, j)) > 1e-3) { return MIN(n, j + n_skip); }
  }
  return n;
}

/* samples [j0, j0 + n) as tones d[] Hz from the receiver's frequency at
 * rate rc: their complex amplitudes c[] (least squares, the samples' own
 * index from j0) and the largest residual over Σ|c| */
static double tone_fit(const GArray *s, guint j0, guint n, guint rc, const double *d, guint nt,
                       double complex *c) {
  double complex g[3][4] = { { 0 } };
  for (guint j = 0; j < n; j++) {
    const double complex z = iq_at(s, j0 + j);
    double complex e[3];
    for (guint t = 0; t < nt; t++) { e[t] = cexp(I * 2 * G_PI * fmod(d[t] * j, rc) / rc); }
    for (guint a = 0; a < nt; a++) {
      for (guint b = 0; b < nt; b++) { g[a][b] += conj(e[a]) * e[b]; }
      g[a][nt] += conj(e[a]) * z;
    }
  }
  for (guint a = 0; a < nt; a++) {                /* Gauss-Jordan, nt ≤ 3 */
    const double complex pv = g[a][a];
    for (guint b = a; b <= nt; b++) { g[a][b] /= pv; }
    for (guint r = 0; r < nt; r++) {
      if (r == a) { continue; }
      const double complex f = g[r][a];
      for (guint b = a; b <= nt; b++) { g[r][b] -= f * g[a][b]; }
    }
  }
  double sum = 0, worst = 0;
  for (guint t = 0; t < nt; t++) {
    c[t] = g[t][nt];
    sum += cabs(c[t]);
  }
  for (guint j = 0; j < n; j++) {
    double complex m = 0;
    for (guint t = 0; t < nt; t++) { m += c[t] * cexp(I * 2 * G_PI * fmod(d[t] * j, rc) / rc); }
    worst = MAX(worst, cabs(iq_at(s, j0 + j) - m));
  }
  return worst / MAX(sum, 1e-30);
}

/* the largest |b − ρ·a| over [j0, j0 + n), of the largest |a| */
static double ratio_err(const GArray *a, const GArray *b, guint j0, guint n, double complex rho) {
  double worst = 0, big = 0;
  for (guint j = 0; j < n; j++) {
    worst = MAX(worst, cabs(iq_at(b, j0 + j) - rho * iq_at(a, j0 + j)));
    big = MAX(big, cabs(iq_at(a, j0 + j)));
  }
  return worst / MAX(big, 1e-30);
}

static double dbv(double x) { return 20 * log10(MAX(x, 1e-30)); }

/* ---- the share ---------------------------------------------------------------- */

static const SkimHdShareBand BANDS[] = {
  { "20m", 14091000.0, 192000, TRUE, 0, 3 },      /* phased: IN1 and IN2           */
  { "40m", 7045500.0, 96000, FALSE, 0, 1 },       /* IN1                           */
  { "160m", 1822750.0, 48000, FALSE, 1, 2 },      /* IN2 only                      */
  { "17m", 18090750.0, 48000, TRUE, 0, 3 },       /* phased, 48 kHz                */
};
#define NB G_N_ELEMENTS(BANDS)

static SkimHdShare *share_up(const char *dir, guint clients, guint dflt) {
  SkimHdShareLimits lim = { .clients = clients, .mbps = 1000, .default_input = dflt, .bind = "127.0.0.1:0",
                            .orphan_s = 2, .state_dir = dir, .version = { 0, 18, 0 } };
  GError *e = NULL;
  SkimHdShare *sh = skim_hd_share_new(BANDS, NB, &lim, &e);
  if (!sh) {
    printf("share: %s\n", e->message);
    exit(1);
  }
  return sh;
}

/* ---- the sections ---------------------------------------------------------------- */

static void t_wire(const char *dir) {
  printf("the wire: discovery\n");
  SkimHdShare *sh = share_up(dir, 3, 0);
  const guint16 port = skim_hd_share_port(sh);
  Cli w = cli_open("127.0.0.1", port);
  guint8 q[63] = { 0xEF, 0xFE, 0x02, 0x00 };
  cli_send(&w, q, sizeof(q));
  guint8 r[256] = { 0 };
  struct pollfd pf = { .fd = w.fd, .events = POLLIN };
  gssize n = poll(&pf, 1, 1000) > 0 ? recv(w.fd, r, sizeof(r), 0) : -1;
  static const guint8 pav[] = { 25, 1, 'R', '_', 'P', 'I', 'T', 'A', 'Y', 'A', 8 };
  gboolean zero_tail = TRUE;
  for (int i = 20; i < 60; i++) { zero_tail &= r[i] == 0; }
  CHECK(n == 60 && r[0] == 0xEF && r[1] == 0xFE && r[2] == 2 && memcmp(r + 9, pav, sizeof(pav)) == 0 && zero_tail,
        "a plain discovery: Pavel's 60 bytes, idle (%zd bytes, byte 2 = %u)", n, r[2]);
  CHECK((r[3] & 0x03) == 0x02, "… its MAC locally administered and unicast (%02x:%02x:…)", r[3], r[4]);
  memcpy(q + 4, "SKRP", 4);
  cli_send(&w, q, sizeof(q));
  memset(r, 0, sizeof(r));
  n = poll(&pf, 1, 1000) > 0 ? recv(w.fd, r, sizeof(r), 0) : -1;
  guint8 nonce[8];
  skim_hpsdr_own_nonce(nonce);
  CHECK(n == 60 && r[2] == 3 && p1w_is_sksh(r, n) && r[P1W_SKSH_PROTO] == 1 && r[P1W_SKSH_STATE] == 0 &&
        r[P1W_SKSH_CLIENTS] == 0 && r[P1W_SKSH_MAX] == 3 && memcmp(r + P1W_SKSH_NONCE, nonce, 8) == 0 &&
        r[P1W_SKSH_VERSION] == 0 && r[P1W_SKSH_VERSION + 1] == 18 && r[P1W_SKSH_BANDS] == NB,
        "an IonoSpotter's discovery: busy to it, SKSH — room, 0 of 3 clients, this process's nonce, 0.18.0, %u bands",
        (guint)NB);
  SkimHpsdrInfo info;
  GError *e = NULL;
  const gboolean got = skim_hpsdr_discover("127.0.0.1", port, 1000, &info, &e);
  CHECK(got && info.share && info.share_own && !info.busy && info.share_max == 3 && info.share_bands == NB,
        "the engine's client reads it: a share, its own, not busy (%s)", got ? "answered" : e->message);
  g_clear_error(&e);
  cli_close(&w);
  skim_hd_share_free(sh);
}

static void t_pass(const char *dir) {
  printf("pass-through, inputs, foreign packets, nrx changed\n");
  SkimHdShare *sh = share_up(dir, 4, 0);
  const guint16 port = skim_hd_share_port(sh);
  Feed *f0 = feed_start(sh, 0, 192000, TRUE, 0);
  Feed *f1 = feed_start(sh, 1, 96000, FALSE, 0);
  Feed *f2 = feed_start(sh, 2, 48000, FALSE, 1);
  CHECK(!skim_hd_share_band_used(sh, 0) && !skim_hd_share_band_used(sh, 1),
        "no client: no band taken (the pushes are a pointer read)");
  /* A: 192 kHz, 4 RX — 20m IN1, 20m IN2 (the ADC word), 40m (96 kHz: the
   * DDC's), 21.0 MHz (no band); half the C0s odd (MOX) */
  Cli a = cli_open("127.0.0.1", port);
  guint32 hz[8] = { 14091000, 14091000, 7045500, 21000000 };
  layout(&a, 4, 2, hz, 0x04, TRUE);
  start(&a, FALSE, FALSE);
  Rx ra;
  rx_init(&ra, 4);
  read1(2600, &a, &ra);
  Ana a1, a2;
  analyse(ra.s[0], 0, 0, &a1);
  analyse(ra.s[1], 0, 1, &a2);
  CHECK(ra.seq->len > 1000 && g_array_index(ra.seq, guint32, 0) == 0 && seq_runs(&ra) && !ra.bad_hdr && !ra.bad_cc,
        "the stream: %u packets, seq from 0 one by one, Pavel's frames and C&C cycle", ra.seq->len);
  CHECK(a1.data > 100000 && !a1.mism && !a1.back && !a1.skips && !a1.holes && !a1.wrong && a1.extremes > 50,
        "RX1 = 20m IN1 byte for byte: %" G_GUINT64_FORMAT " frames, the extremes too (%u), none missing or twice",
        a1.data, a1.extremes);
  CHECK(a2.data == a1.data && !a2.mism && !a2.back && !a2.skips && !a2.holes && !a2.wrong,
        "RX2 = 20m IN2 byte for byte");
  CHECK(a1.j_first == a2.j_first && a1.k_first == a2.k_first,
        "IN1 and IN2 sample for sample (both from frame %" G_GINT64_FORMAT " at sample %" G_GINT64_FORMAT ")",
        a1.k_first, a1.j_first);
  CHECK(!all_zero(ra.s[2]) && all_zero(ra.s[3]), "RX3 (40m, a 96-kHz band, at 192 kHz): the DDC's samples; RX4 "
        "(no band): zeros");
  CHECK(skim_hd_share_band_used(sh, 0) && skim_hd_share_band_used(sh, 1) && !skim_hd_share_band_used(sh, 2),
        "the bands taken: 20m and 40m (the DDC's receiver takes its band)");
  {
    const double pps = p1w_pps(192000, 4);
    const gint64 t_last = g_array_index(ra.t, gint64, ra.t->len - 1);
    const guint w = count_window(&ra, t_last - 2 * G_USEC_PER_SEC);
    CHECK(fabs(w / (2.0 * pps) - 1.0) < 0.01, "the pace: %u packets in the last 2 s for %.0f (±1 %%)", w, 2 * pps);
  }
  char *j = share_json(sh);
  CHECK(count_of(j, "\"how\":\"pass\"") == 2 && count_of(j, "\"how\":\"ddc\"") == 1 &&
        count_of(j, "\"how\":\"noband\"") == 1, "the status: pass, pass, ddc, noband");
  g_free(j);

  /* B: 48 kHz, no ADC word — 160m (IN2 only: that one), 20m at 48 kHz (DDC);
   * C: the ADC word asks IN1 of 160m: not shared there */
  Cli b = cli_open("127.0.0.2", port), c = cli_open("127.0.0.3", port);   /* an address's two at most */
  guint32 hzb[8] = { 1822750, 14091000 }, hzc[8] = { 1822750 };
  layout(&b, 2, 0, hzb, -1, FALSE);
  start(&b, FALSE, FALSE);
  layout(&c, 1, 0, hzc, 0x00, FALSE);
  start(&c, FALSE, FALSE);
  /* X: a foreign EP2 (one RX, 48 kHz) and a stop, from a port of its own */
  Cli x = cli_open("127.0.0.1", port);           /* A's address: its EP2 and stop must not touch A */
  guint32 hzx[8] = { 3500000 };
  layout(&x, 1, 0, hzx, -1, FALSE);
  stop(&x);
  cli_drain(&a);
  Rx ra2, rb, rc;
  rx_init(&ra2, 4);
  rx_init(&rb, 2);
  rx_init(&rc, 1);
  Cli *cs[] = { &a, &b, &c, NULL };
  Rx *rs[] = { &ra2, &rb, &rc, NULL };
  read_for(1500, cs, rs);
  Ana b1, a3;
  analyse(rb.s[0], 2, 1, &b1);
  analyse(ra2.s[0], 0, 0, &a3);
  CHECK(b1.data > 20000 && !b1.mism && !b1.wrong && !b1.holes && !all_zero(rb.s[1]),
        "a program without the ADC word: 160m's only input (IN2); 20m at 48 kHz the DDC's (192 → 48)");
  CHECK(all_zero(rc.s[0]), "IN1 asked of 160m (shared on IN2 only): zeros");
  CHECK(ra2.seq->len > 500 && seq_runs(&ra2) && a3.data > 50000 && !a3.mism && !a3.wrong,
        "A after a foreign EP2 and a foreign stop: its stream and its 4-RX layout go on");
  j = share_json(sh);
  CHECK(count_of(j, "\"since\":") == 3 && count_of(j, "\"how\":\"noinput\"") == 1,
        "the status: three clients (X none), C's receiver \"noinput\"");
  g_free(j);

  /* A: two receivers now, the rate the same — the seq goes on */
  const guint32 last = ra2.seq->len ? g_array_index(ra2.seq, guint32, ra2.seq->len - 1) : 0;
  guint32 hz2[8] = { 14091000, 14091000 };
  layout(&a, 2, 2, hz2, 0x04, FALSE);
  read1(400, &a, NULL);
  Rx ra3;
  rx_init(&ra3, 2);
  read1(1200, &a, &ra3);
  Ana a4, a5;
  analyse(ra3.s[0], 0, 0, &a4);
  analyse(ra3.s[1], 0, 1, &a5);
  const guint32 first3 = ra3.seq->len ? g_array_index(ra3.seq, guint32, 0) : 0;
  CHECK(ra3.seq->len > 500 && first3 > last && seq_runs(&ra3) && !ra3.bad_cc,
        "2 RX now: the seq goes on (%u after %u), the C&C cycle too", first3, last);
  CHECK(a4.data > 50000 && !a4.mism && !a4.wrong && !a5.mism && !a5.wrong && a4.j_first == a5.j_first,
        "… 20m IN1 and IN2 in the 2-RX frames, sample for sample");
  /* RX2 leaves the centre (the DDC's now, in RX1's group): RX1 goes on
   * byte for byte, none skipped, none twice, no hole — the cursor stays */
  Rx ra4;
  rx_init(&ra4, 2);
  read1(300, &a, &ra4);
  guint32 hz3[8] = { 14091000, 14101000 };
  layout(&a, 2, 2, hz3, 0x04, FALSE);
  read1(900, &a, &ra4);
  Ana a6;
  analyse(ra4.s[0], 0, 0, &a6);
  CHECK(a6.data > 50000 && !a6.mism && !a6.wrong && !a6.back && !a6.skips && !a6.holes && !a6.zeros,
        "RX2 off the centre (the DDC's, in RX1's group): RX1 on byte for byte across it, no frame skipped or "
        "twice, no hole (%" G_GUINT64_FORMAT " frames)", a6.data);
  rx_clear(&ra4);
  stop(&a);
  stop(&b);
  stop(&c);
  g_usleep(200 * 1000);
  CHECK(clients_of(sh) == 0, "each one's stop ends its own stream");
  rx_clear(&ra);
  rx_clear(&ra2);
  rx_clear(&ra3);
  rx_clear(&rb);
  rx_clear(&rc);
  cli_close(&a);
  cli_close(&b);
  cli_close(&c);
  cli_close(&x);
  feed_stop(f0);
  feed_stop(f1);
  feed_stop(f2);
  skim_hd_share_free(sh);

  /* the default input: a program without the ADC word on a band shared on
   * both gets [share] default_input */
  for (guint d = 0; d < 2; d++) {
    sh = share_up(dir, 4, d);
    Feed *f3 = feed_start(sh, 3, 48000, TRUE, 0);
    Cli p = cli_open("127.0.0.1", skim_hd_share_port(sh));
    guint32 hzp[8] = { 18090750 };
    layout(&p, 1, 0, hzp, -1, FALSE);
    start(&p, FALSE, FALSE);
    Rx rp;
    rx_init(&rp, 1);
    read1(900, &p, &rp);
    Ana ap;
    analyse(rp.s[0], 3, d, &ap);
    CHECK(ap.data > 10000 && !ap.mism && !ap.wrong, "default_input = IN%u: a program without the ADC word gets IN%u",
          d + 1, d + 1);
    stop(&p);
    rx_clear(&rp);
    cli_close(&p);
    feed_stop(f3);
    skim_hd_share_free(sh);
  }
}

static void t_ddc(const char *dir) {
  printf("the virtual DDC through the wire\n");
  SkimHdShare *sh = share_up(dir, 4, 0);
  const guint16 port = skim_hd_share_port(sh);
  /* 20m (192 kHz, IN1 and IN2: B = ρ·A) and 160m (48 kHz, IN2) as tones */
  const double tf0[2] = { 31234.5, -17654.25 }, ta0[2] = { 0.3, 0.2 }, tp0[2] = { 0.4, -1.1 };
  const double complex rho = 0.6 * cexp(I * 0.8);
  const double tf2[2] = { 5321.75, -8123.5 }, ta2[2] = { 0.25, 0.25 }, tp2[2] = { 1.3, 0.2 };
  Feed *f0 = feed_tones(sh, 0, 192000, TRUE, 0, 2, tf0, ta0, tp0, rho);
  Feed *f2 = feed_tones(sh, 2, 48000, FALSE, 1, 2, tf2, ta2, tp2, 1);
  /* D: 192 kHz — RX1 20m's centre IN1 (pass), RX2 +10 kHz IN1 and RX3
   * +10 kHz IN2 (the DDC's, 192 → 192), RX4 160m +3 kHz IN2 (48 → 192);
   * E: 48 kHz, no ADC word — 20m +50 kHz (192 → 48, its default input) */
  Cli d = cli_open("127.0.0.1", port), e = cli_open("127.0.0.1", port);
  guint32 hzd[8] = { 14091000, 14101000, 14101000, 1825750 }, hze[8] = { 14141000 };
  layout(&d, 4, 2, hzd, 0x50, FALSE);            /* the ADC word: RX3, RX4 on ADC 2 (IN2) */
  start(&d, FALSE, FALSE);
  layout(&e, 1, 0, hze, -1, FALSE);
  start(&e, FALSE, FALSE);
  Rx rd, re;
  rx_init(&rd, 4);
  rx_init(&re, 1);
  Cli *cs[] = { &d, &e, NULL };
  Rx *rs[] = { &rd, &re, NULL };
  read_for(2200, cs, rs);
  char *j = share_json(sh);
  CHECK(count_of(j, "\"how\":\"pass\"") == 1 && count_of(j, "\"how\":\"ddc\"") == 4,
        "the status: one pass-through, four DDC receivers");
  g_free(j);
  const guint j0 = data_from(rd.s[1], 4096), n = MIN(rd.s[1]->len / 2 - j0, 60000u);
  double complex c1[2], c2[2], c3[2], c4[2];
  const double d1[2] = { tf0[0], tf0[1] }, d2[2] = { tf0[0] - 10000, tf0[1] - 10000 };
  const double r1 = tone_fit(rd.s[0], j0, n, 192000, d1, 2, c1);
  const double r2 = tone_fit(rd.s[1], j0, n, 192000, d2, 2, c2);
  CHECK(n > 40000 && r2 < 1e-5 && fabs(dbv(cabs(c2[0]) / ta0[0])) < 0.001 && fabs(dbv(cabs(c2[1]) / ta0[1])) < 0.001,
        "RX2, 10 kHz off the centre: the two tones 10 kHz lower, their level ±%.4f dB, nothing else (%.0f dB; "
        "the pass-through beside %.0f dB)", MAX(fabs(dbv(cabs(c2[0]) / ta0[0])), fabs(dbv(cabs(c2[1]) / ta0[1]))),
        dbv(r2), dbv(r1));
  {
    const double complex q0 = c2[0] / c1[0], q1 = c2[1] / c1[1];
    CHECK(cabs(q0 - q1) < 1e-4,
          "… no delay beside the pass-through (RX1): the same phase step for both tones (%.1e apart; one "
          "sample would be %.2f)", cabs(q0 - q1), cabs(cexp(I * 2 * G_PI * (tf0[0] - tf0[1]) / 192000) - 1));
  }
  CHECK(ratio_err(rd.s[1], rd.s[2], j0, n, rho) < 1e-5, "RX3 = ρ·RX2: IN2 and IN1 sample for sample (%.1e)",
        ratio_err(rd.s[1], rd.s[2], j0, n, rho));
  const double d4[2] = { tf2[0] - 3000, tf2[1] - 3000 };
  const guint j4 = data_from(rd.s[3], 4096);
  const double r4 = tone_fit(rd.s[3], j4, MIN(rd.s[3]->len / 2 - j4, 60000u), 192000, d4, 2, c4);
  CHECK(r4 < 1e-5 && fabs(dbv(cabs(c4[0]) / ta2[0])) < 0.001,
        "RX4, 160m (48 kHz) at 192 kHz 3 kHz up: its tones where they must be, at their level (%.0f dB)", dbv(r4));
  {
    const guint je = data_from(re.s[0], 2048), ne = MIN(re.s[0]->len / 2 - je, 30000u);
    const double de[1] = { tf0[0] - 50000 };
    double complex ce[1];
    const double rr = tone_fit(re.s[0], je, ne, 48000, de, 1, ce);
    CHECK(ne > 20000 && rr < 1e-5 && fabs(dbv(cabs(ce[0]) / ta0[0])) < 0.001,
          "E, 20m at 48 kHz 50 kHz up: the tone 18.8 kHz down at its level, the one 67.7 kHz down not folded in "
          "(%.0f dB)", dbv(rr));
  }
  /* retuned in two packets: RX2 first, RX3 300 ms later */
  ep2_send(&d, 0x06, 14081000, 0x06, 14081000);
  read1(300, &d, NULL);
  ep2_send(&d, 0x08, 14081000, 0x08, 14081000);
  read1(300, &d, NULL);
  Rx rd2;
  rx_init(&rd2, 4);
  read1(1200, &d, &rd2);
  {
    const guint m = MIN(rd2.s[1]->len / 2, 100000u);
    const double dn[2] = { tf0[0] + 10000, tf0[1] + 10000 };
    const double rn = tone_fit(rd2.s[1], 0, m, 192000, dn, 2, c3);
    CHECK(m > 50000 && rn < 1e-5, "retuned 20 kHz down: RX2's tones 10 kHz up now (%.0f dB)", dbv(rn));
    CHECK(ratio_err(rd2.s[1], rd2.s[2], 0, m, rho) < 1e-5,
          "RX2 and RX3 retuned in packets 300 ms apart: RX3 = ρ·RX2 again, sample for sample (%.1e)",
          ratio_err(rd2.s[1], rd2.s[2], 0, m, rho));
  }
  rx_clear(&rd2);

  /* a guard holds a decoder off: no new DDC receiver, a pass-through yes,
   * D's run on; over: taken within a few seconds */
  skim_hd_share_tick(sh, NULL, NULL, "thermal");
  Cli f = cli_open("127.0.0.2", port);
  guint32 hzf[8] = { 14091000, 14096000 };
  layout(&f, 2, 2, hzf, 0x00, FALSE);
  start(&f, FALSE, FALSE);
  Rx rf, rd3;
  rx_init(&rf, 2);
  rx_init(&rd3, 4);
  Cli *cs2[] = { &d, &f, NULL };
  Rx *rs2[] = { &rd3, &rf, NULL };
  read_for(1200, cs2, rs2);
  j = share_json(sh);
  CHECK(count_of(j, "\"how\":\"thermal\"") == 1 && count_of(j, "\"ddc_no\":\"thermal\"") == 1 &&
        all_zero(rf.s[1]) && !all_zero(rf.s[0]) && !all_zero(rd3.s[1]),
        "the CPU's guard holds a band off: a new DDC receiver refused (\"thermal\", zeros), a pass-through "
        "taken, the DDC receivers running go on");
  g_free(j);
  skim_hd_share_tick(sh, NULL, NULL, NULL);
  read1(2600, &f, NULL);
  rx_clear(&rf);
  rx_init(&rf, 2);
  read1(800, &f, &rf);
  j = share_json(sh);
  CHECK(count_of(j, "\"how\":\"thermal\"") == 0 && !all_zero(rf.s[1]),
        "… the guard's band back: the receiver taken within 3 s");
  g_free(j);
  stop(&d);
  stop(&e);
  stop(&f);
  g_usleep(200 * 1000);
  rx_clear(&rd);
  rx_clear(&re);
  rx_clear(&rf);
  rx_clear(&rd3);
  cli_close(&d);
  cli_close(&e);
  cli_close(&f);
  feed_stop(f0);
  feed_stop(f2);
  skim_hd_share_free(sh);

  /* a CPU with no room (a unit costing a second): a new DDC receiver
   * refused ("cpu"), a pass-through taken */
  SkimHdShareLimits lim = { .clients = 4, .mbps = 1000, .bind = "127.0.0.1:0", .orphan_s = 2, .state_dir = dir,
                            .version = { 0, 18, 0 }, .ddc_ns = 1e9 };
  sh = skim_hd_share_new(BANDS, NB, &lim, NULL);
  f0 = feed_tones(sh, 0, 192000, TRUE, 0, 2, tf0, ta0, tp0, rho);
  Cli g = cli_open("127.0.0.1", skim_hd_share_port(sh));
  layout(&g, 2, 2, hzf, 0x00, FALSE);
  start(&g, FALSE, FALSE);
  Rx rg;
  rx_init(&rg, 2);
  read1(1000, &g, &rg);
  j = share_json(sh);
  CHECK(count_of(j, "\"how\":\"cpu\"") == 1 && all_zero(rg.s[1]) && !all_zero(rg.s[0]),
        "no room on the CPU: the DDC receiver refused (\"cpu\", zeros), the pass-through beside it taken");
  g_free(j);
  stop(&g);
  g_usleep(100 * 1000);
  rx_clear(&rg);
  cli_close(&g);
  feed_stop(f0);
  skim_hd_share_free(sh);
}

/* the stamps an IonoSpotter that phases asks for (docs/SHARE.md "Phasing
 * over a share"): the agent's marked stream, the index = time */
static void t_stamp(const char *dir) {
  printf("the stamps (phasing over a share)\n");
  SkimHdShare *sh = share_up(dir, 4, 0);
  const guint16 port = skim_hd_share_port(sh);
  Feed *f = feed_start(sh, 3, 48000, TRUE, 0);     /* 17m phased, 48 kHz          */
  Cli a = cli_open("127.0.0.1", port), p = cli_open("127.0.0.1", port);
  guint32 hz[8] = { 18090750, 18090750 };
  layout(&a, 2, 0, hz, 0x04, FALSE);                /* RX1 IN1, RX2 IN2            */
  start_flags(&a, TRUE, P1W_START_F_STAMP);
  layout(&p, 2, 0, hz, 0x04, FALSE);                /* the same, without the flag  */
  start_flags(&p, TRUE, 0);
  Rx r, q;
  rx_init(&r, 2);
  rx_init(&q, 2);
  Cli *cc[3] = { &a, &p, NULL };
  Rx *rr[3] = { &r, &q, NULL };
  read_for(1500, cc, rr);
  const guint spp = 2 * p1w_per_frame(2);
  guint wrong = 0, ep_other = 0;
  const guint8 ep0 = r.ep->len ? g_array_index(r.ep, guint8, 0) : 0;
  for (guint i = 0; i < r.seq->len; i++) {
    if (g_array_index(r.ix, guint64, i) != (guint64)g_array_index(r.seq, guint32, i) * spp) { wrong++; }
    if (g_array_index(r.ep, guint8, i) != ep0) { ep_other++; }
  }
  CHECK(r.seq->len > 400 && r.stamped == r.seq->len && !wrong && !ep_other && !r.bad_cc && seq_runs(&r),
        "asked for: every packet stamped (%u of %u), one epoch, the index the packet's first sample since the start "
        "(seq × %u: %u wrong)", r.stamped, r.seq->len, spp, wrong);
  Ana a1, a2;
  analyse(r.s[0], 3, 0, &a1);
  analyse(r.s[1], 3, 1, &a2);
  CHECK(a1.data > 20000 && !a1.mism && !a1.wrong && !a2.mism && !a2.wrong && a1.k_first == a2.k_first,
        "… RX1 = 17m IN1, RX2 = 17m IN2, sample for sample (the pair a phasing IonoSpotter lines up)");
  CHECK(q.seq->len > 400 && !q.stamped && !q.bad_cc, "not asked for: Pavel's C&C cycle, no stamp (%u packets)",
        q.seq->len);
  char *j = share_json(sh);
  CHECK(count_of(j, "\"stamped\":true") == 1 && count_of(j, "\"stamped\":false") == 1,
        "the status: one stamped, one not");
  g_free(j);
  /* a new layout (3 receivers): the seq goes on, a new epoch from 0 */
  const guint32 last = r.seq->len ? g_array_index(r.seq, guint32, r.seq->len - 1) : 0;
  hz[2] = 18090750;
  layout(&a, 3, 0, hz, 0x04, FALSE);
  g_usleep(300 * 1000);
  cli_drain(&a);
  Rx r3;
  rx_init(&r3, 3);
  read1(800, &a, &r3);
  const guint spp3 = 2 * p1w_per_frame(3);
  const guint32 s0 = r3.seq->len ? g_array_index(r3.seq, guint32, 0) : 0;
  const guint64 i0 = r3.ix->len ? g_array_index(r3.ix, guint64, 0) : 0;
  const guint8 e3 = r3.ep->len ? g_array_index(r3.ep, guint8, 0) : ep0;
  guint wrong3 = 0;
  for (guint i = 0; i < r3.seq->len; i++) {
    if (g_array_index(r3.ix, guint64, i) - i0 != (guint64)(g_array_index(r3.seq, guint32, i) - s0) * spp3 ||
        g_array_index(r3.ep, guint8, i) != e3) {
      wrong3++;
    }
  }
  /* the packets in flight at the change still carry the old layout: the
   * first of the new epoch counts from 0 */
  guint64 first_new = G_MAXUINT64;
  guint32 first_seq = 0;
  for (guint i = 0; i < r3.seq->len && first_new == G_MAXUINT64; i++) {
    if (g_array_index(r3.ep, guint8, i) == (guint8)(ep0 + 1)) {
      first_new = g_array_index(r3.ix, guint64, i);
      first_seq = g_array_index(r3.seq, guint32, i);
    }
  }
  CHECK(r3.stamped == r3.seq->len && e3 == (guint8)(ep0 + 1) && first_new < (guint64)spp3 * 400 && !wrong3 &&
        s0 > last && seq_runs(&r3),
        "3 RX now: a new epoch (%u after %u), the index from %" G_GUINT64_FORMAT " (seq %u), the seq on", e3, ep0,
        first_new, first_seq);
  rx_clear(&r3);
  /* a restart of the share: written down with its stamps, a new epoch after */
  stop(&p);
  cli_drain(&p);
  g_usleep(200 * 1000);
  feed_stop(f);
  skim_hd_share_free(sh);
  char *path = g_build_filename(dir, "share-clients.tsv", NULL);
  gchar *txt = NULL;
  g_file_get_contents(path, &txt, NULL, NULL);
  gchar **ln = txt ? g_strsplit(txt, "\n", -1) : NULL;
  guint fields = 0;
  for (guint i = 0; ln && ln[i]; i++) {
    if (g_str_has_prefix(ln[i], "127.0.0.1\t")) {
      gchar **fl = g_strsplit(ln[i], "\t", -1);
      fields = g_strv_length(fl);
      g_strfreev(fl);
    }
  }
  g_strfreev(ln);
  g_free(txt);
  CHECK(fields == 18, "freed: written down with its stamps (%u fields)", fields);
  char bind[32];
  g_snprintf(bind, sizeof(bind), "127.0.0.1:%u", port);
  SkimHdShareLimits lim = { .clients = 4, .mbps = 1000, .bind = bind, .orphan_s = 2, .state_dir = dir };
  GError *e = NULL;
  sh = skim_hd_share_new(BANDS, NB, &lim, &e);
  if (!sh) {
    printf("share: %s\n", e->message);
    exit(1);
  }
  f = feed_start(sh, 3, 48000, TRUE, 0);
  cli_drain(&a);
  Rx r4;
  rx_init(&r4, 3);
  read1(1000, &a, &r4);
  const guint8 e4 = r4.ep->len ? g_array_index(r4.ep, guint8, 0) : e3;
  const guint64 i4 = r4.ix->len ? g_array_index(r4.ix, guint64, 0) : G_MAXUINT64;
  CHECK(r4.seq->len > 100 && r4.stamped == r4.seq->len && e4 == (guint8)(e3 + 1) && i4 == 0,
        "the next process: stamped on, a new epoch (%u), the index from %" G_GUINT64_FORMAT, e4, i4);
  rx_clear(&r4);
  stop(&a);
  g_usleep(200 * 1000);
  feed_stop(f);
  skim_hd_share_free(sh);
  g_unlink(path);
  g_free(path);
  rx_clear(&r);
  rx_clear(&q);
  cli_close(&a);
  cli_close(&p);
}

static char *hist_json(SkimHdShareHist *h, gint64 t0, guint step, guint res, guint n) {
  GString *o = g_string_new(NULL);
  skim_hd_share_hist_json(h, o, t0, step, res, n);
  return g_string_free(o, FALSE);
}

/* what the share did, a minute of its history (skim_hd_share_minute), and
 * the history's rings (share_hist.h) */
static void t_hist(const char *dir) {
  printf("the history\n");
  SkimHdShare *sh = share_up(dir, 4, 0);
  const guint16 port = skim_hd_share_port(sh);
  Feed *f = feed_start(sh, 1, 96000, FALSE, 0);    /* 40m IN1 at 96 kHz             */
  g_usleep(300 * 1000);
  SkimHdShareMinute m;
  skim_hd_share_minute(sh, &m);                    /* the sums from here            */
  const gint64 t0 = g_get_monotonic_time();
  CHECK(m.clients == 0 && m.rx == 0 && m.mbps == 0 && isnan(m.zeros) && isnan(m.late),
        "no client yet: 0 clients, 0 Mb/s, zeros and late not known");
  Cli a = cli_open("127.0.0.1", port);
  guint32 hz[8] = { 7045500, 7050000 };            /* RX1 the band's own, RX2 4.5 kHz up */
  layout(&a, 2, 1, hz, -1, FALSE);
  start(&a, TRUE, TRUE);
  Rx r;
  rx_init(&r, 2);
  read1(2600, &a, &r);
  skim_hd_share_minute(sh, &m);
  const double span = (double)(g_get_monotonic_time() - t0) / G_USEC_PER_SEC;
  const double want = (double)r.seq->len * (P1W_PKT_BYTES + 42) * 8 / 1e6 / span;
  CHECK(m.clients == 1 && m.rx == 2, "a client streaming: 1 client, 2 receivers the most at once (%u, %u)", m.clients,
        m.rx);
  CHECK(fabs(m.mbps - want) <= 0.05 * want, "… the Mb/s it sent (%.2f; the packets read say %.2f)", m.mbps, want);
  guint64 zn = 0, sn = 0;                          /* the zeros the client got        */
  for (guint k = 0; k < 2; k++) {
    for (guint j = 0; j + 1 < r.s[k]->len; j += 2) {
      zn += g_array_index(r.s[k], gint32, j) == 0 && g_array_index(r.s[k], gint32, j + 1) == 0;
      sn++;
    }
  }
  const double zgot = sn ? 100.0 * (double)zn / (double)sn : 0;
  CHECK(fabs(m.zeros - zgot) <= 0.5 && zgot * span / 100 < 0.4 && m.late == 0,
        "… zeros %.2f %% — those the client got (%.2f %%: the buffer's first %.0f ms), none late", m.zeros, zgot,
        zgot * span * 10);
  CHECK(isfinite(m.cpu) && m.cpu > 0 && m.cpu < 100 && m.ddc > 0 && m.ddc <= m.cpu,
        "… its thread %.2f %% of a core, the DDC (RX2) %.3f %% of it", m.cpu, m.ddc);
  /* stopped within the minute: every packet it got still counted in it */
  Rx r2;
  rx_init(&r2, 2);
  const gint64 t2 = g_get_monotonic_time();
  read1(700, &a, &r2);
  stop(&a);
  g_usleep(300 * 1000);
  skim_hd_share_minute(sh, &m);
  const double span2 = (double)(g_get_monotonic_time() - t2) / G_USEC_PER_SEC;
  const double wmb2 = (double)r2.seq->len * (P1W_PKT_BYTES + 42) * 8 / 1e6 / span2;
  CHECK(m.clients == 1 && fabs(m.mbps - wmb2) <= 0.1 * wmb2,
        "the client stopped in the minute: counted in it, to its last packet (%.2f Mb/s; the packets read say %.2f)",
        m.mbps, wmb2);
  skim_hd_share_minute(sh, &m);
  CHECK(m.clients == 0 && m.mbps == 0 && isnan(m.zeros) && isnan(m.late), "… and the next minute: none");
  rx_clear(&r2);
  rx_clear(&r);
  cli_close(&a);
  feed_stop(f);
  skim_hd_share_free(sh);

  char *hp = g_build_filename(dir, "share-hist.bin", NULL);
  SkimHdShareHist *h = skim_hd_share_hist_new(hp);
  const gint64 m0 = 29600040;                      /* a unix minute, divisible by 15 and 60 */
  const float v1[SKIM_SHH_N] = { 1, 2, 10, 0.5f, 0, 3, 1 }, v2[SKIM_SHH_N] = { 2, 9, 30, 1.5f, 0.2f, 5, 2 },
              v3[SKIM_SHH_N] = { 0, 0, 0, NAN, NAN, 1, 0 }, v4[SKIM_SHH_N] = { NAN, NAN, NAN, NAN, NAN, NAN, NAN };
  skim_hd_share_hist_put(h, m0, v1);
  skim_hd_share_hist_put(h, m0 + 1, v2);
  skim_hd_share_hist_put(h, m0 + 2, v3);
  skim_hd_share_hist_put(h, m0 + 3, v4);
  char *j = hist_json(h, m0 * 60, 2, 1, 3);
  const char *want2 = ",\"share\":{\"clients\":[2,0,null],\"rx\":[9,0,null],\"mbps\":[20,0,null],"
                      "\"zeros\":[1,null,null],\"late\":[0.2,null,null],\"cpu\":[4,1,null],\"ddc\":[1.5,0,null]}";
  CHECK(strcmp(j, want2) == 0, "two-minute buckets: clients, receivers and late the most, the rest the mean; a minute "
        "not known (NAN) nothing");
  if (strcmp(j, want2) != 0) { printf("    got  %s\n    want %s\n", j, want2); }
  g_free(j);
  j = hist_json(h, m0 * 60, 15, 15, 1);
  const char *want15 = ",\"share\":{\"clients\":[2],\"rx\":[9],\"mbps\":[13.33],\"zeros\":[1],\"late\":[0.2],"
                       "\"cpu\":[3],\"ddc\":[1]}";
  CHECK(strcmp(j, want15) == 0, "the quarter-hour ring: the four minutes in one bucket");
  if (strcmp(j, want15) != 0) { printf("    got  %s\n    want %s\n", j, want15); }
  g_free(j);
  j = hist_json(h, (m0 + 100) * 60, 1, 1, 5);
  CHECK(j[0] == '\0', "a window without any record: nothing at all");
  g_free(j);
  char *before = hist_json(h, m0 * 60, 2, 1, 3);
  GError *e = NULL;
  CHECK(skim_hd_share_hist_save(h, &e), "saved");
  g_clear_error(&e);
  skim_hd_share_hist_free(h);
  h = skim_hd_share_hist_new(hp);
  char *after = hist_json(h, m0 * 60, 2, 1, 3);
  CHECK(strcmp(before, after) == 0, "loaded again: the same answer");
  g_free(before);
  g_free(after);
  skim_hd_share_hist_free(h);
  g_file_set_contents(hp, "SHSH", 4, NULL);        /* another layout                 */
  h = skim_hd_share_hist_new(hp);
  j = hist_json(h, m0 * 60, 2, 1, 3);
  CHECK(j[0] == '\0', "a file of another layout: started again");
  g_free(j);
  skim_hd_share_hist_free(h);
  g_unlink(hp);
  g_free(hp);
}

static void t_time(const char *dir) {
  printf("the pace, a hiccup, a stall, frames lost\n");
  SkimHdShare *sh = share_up(dir, 4, 0);
  Feed *f = feed_start(sh, 2, 48000, FALSE, 1);
  Cli a = cli_open("127.0.0.1", skim_hd_share_port(sh));
  guint32 hz[8] = { 1822750 };
  layout(&a, 1, 0, hz, -1, FALSE);
  start(&a, FALSE, FALSE);
  Rx r;
  rx_init(&r, 1);
  read1(2000, &a, &r);
  g_atomic_int_set(&f->backlog, 1);
  g_atomic_int_set(&f->stall_ms, 150);            /* under the buffer         */
  read1(3000, &a, &r);
  Ana an;
  analyse(r.s[0], 2, 1, &an);
  const double pps = p1w_pps(48000, 1);
  const gint64 t0 = g_array_index(r.t, gint64, 0);
  const guint w1 = count_window(&r, t0 + G_USEC_PER_SEC), w2 = count_window(&r, t0 + 3 * G_USEC_PER_SEC);
  CHECK(!an.mism && !an.holes && !an.skips && !an.back && an.data > 150000,
        "43-ms blocks and a 150-ms hiccup: no zeros, every frame once (%" G_GUINT64_FORMAT ")", an.data);
  CHECK(fabs(w1 / (2 * pps) - 1) < 0.01 && fabs(w2 / (2 * pps) - 1) < 0.01,
        "… the pace: %u and %u packets in 2 s for %.0f (±1 %%)", w1, w2, 2 * pps);
  CHECK(seq_runs(&r), "… the seq one by one");

  /* past the buffer, the backlog after it: zeros for the time not covered,
   * the late frames skipped — the cursor is the time */
  rx_clear(&r);
  rx_init(&r, 1);
  g_atomic_int_set(&f->backlog, 1);
  g_atomic_int_set(&f->stall_ms, 600);
  read1(2500, &a, &r);
  analyse(r.s[0], 2, 1, &an);
  const double hole_s = an.holes ? (double)an.hole_len[0] / 48000 : 0;
  CHECK(an.holes == 1 && !an.mism && !an.back && !an.skips && hole_s > 0.25 && hole_s < 0.5,
        "a 600-ms stall, the backlog after it: one hole of %.0f ms (600 − the buffer)", 1e3 * hole_s);
  CHECK(an.holes == 1 && an.hole_jump[0] == an.hole_len[0] + 1,
        "… the frames late for it skipped: k on by the hole exactly (%" G_GINT64_FORMAT " = %" G_GINT64_FORMAT " + 1)",
        an.hole_jump[0], an.hole_len[0]);
  CHECK(seq_runs(&r), "… the seq one by one");

  /* lost: the source's index short of the time — zeros as long, then every
   * frame once, in order */
  rx_clear(&r);
  rx_init(&r, 1);
  g_atomic_int_set(&f->backlog, 0);
  g_atomic_int_set(&f->stall_ms, 600);
  read1(3000, &a, &r);
  analyse(r.s[0], 2, 1, &an);
  const double lost_s = an.holes ? (double)an.hole_len[0] / 48000 : 0;
  CHECK(an.holes == 1 && !an.mism && !an.back && !an.skips && an.hole_jump[0] == 1,
        "600 ms the source lost: then every frame once, in order (k on by %" G_GINT64_FORMAT ")",
        an.holes ? an.hole_jump[0] : -1);
  CHECK(lost_s > 0.55 && lost_s < 0.75, "… zeros as long as the loss: %.0f ms", 1e3 * lost_s);
  char *j = share_json(sh);
  const char *lv = strstr(j, "\"level_ms\":");
  const double level = lv ? g_ascii_strtod(lv + 11, NULL) : -1;
  CHECK(level > 200 && level < 320, "… the buffer back at %.0f ms (250)", level);
  g_free(j);
  stop(&a);
  rx_clear(&r);
  cli_close(&a);
  feed_stop(f);
  skim_hd_share_free(sh);
}

static void t_life(const char *dir) {
  printf("sign of life, limits\n");
  SkimHdShare *sh = share_up(dir, 2, 0);
  const guint16 port = skim_hd_share_port(sh);
  Feed *f = feed_start(sh, 2, 48000, FALSE, 1);
  guint32 hz[8] = { 1822750 };

  /* gone: its port answers port-unreachable ([share] orphan 2 s here) —
   * and only it: another client from the same address streams on (each
   * port-unreachable also sets the socket's error, which the next send to
   * anyone returns) */
  Cli e = cli_open("127.0.0.1", port), sv = cli_open("127.0.0.1", port);
  layout(&e, 1, 0, hz, -1, FALSE);
  start(&e, FALSE, FALSE);
  layout(&sv, 1, 0, hz, -1, FALSE);
  start(&sv, FALSE, FALSE);
  Cli *both[] = { &e, &sv, NULL };
  Rx *none[] = { NULL, NULL, NULL };
  read_for(400, both, none);
  CHECK(clients_of(sh) == 2, "two clients stream from one address");
  cli_close(&e);
  Rx rv;
  rx_init(&rv, 1);
  const gint64 t0 = g_get_monotonic_time();
  while (clients_of(sh) > 1 && g_get_monotonic_time() - t0 < 6 * G_USEC_PER_SEC) { read1(50, &sv, &rv); }
  const double gone = (double)(g_get_monotonic_time() - t0) / G_USEC_PER_SEC;
  CHECK(clients_of(sh) == 1 && gone > 1.5 && gone < 4.5, "… one's socket closed: stopped by port-unreachable in %.1f s",
        gone);
  const gint64 t0b = g_get_monotonic_time();
  read1(1500, &sv, &rv);
  const guint late = count_window(&rv, t0b + 500 * G_USEC_PER_SEC / 1000);
  const double pps1 = p1w_pps(48000, 1);
  CHECK(clients_of(sh) == 1 && seq_runs(&rv) && fabs(late - pps1) < 0.05 * pps1,
        "… the other streamed on all along, the seq unbroken (%u packets in the last second, %.0f a second)", late,
        pps1);
  rx_clear(&rv);
  stop(&sv);
  cli_close(&sv);
  g_usleep(200 * 1000);

  /* gone: an IonoSpotter that keeps its control words going falls silent */
  Cli k = cli_open("127.0.0.1", port);
  layout(&k, 1, 0, hz, -1, FALSE);
  start(&k, TRUE, TRUE);
  for (int i = 0; i < 3; i++) {
    read1(1000, &k, NULL);
    layout(&k, 1, 0, hz, -1, FALSE);
  }
  char *j = share_json(sh);
  CHECK(strstr(j, "\"alive\":\"keepalive\"") && strstr(j, "\"ionospotter\":true"),
        "an IonoSpotter's SKSH start: keep-alive");
  g_free(j);
  const gint64 t1 = g_get_monotonic_time();
  while (clients_of(sh) && g_get_monotonic_time() - t1 < 8 * G_USEC_PER_SEC) { read1(50, &k, NULL); }
  const double quiet = (double)(g_get_monotonic_time() - t1) / G_USEC_PER_SEC;
  CHECK(clients_of(sh) == 0 && quiet > 4.5 && quiet < 6.5, "… silent: stopped after %.1f s (5)", quiet);
  cli_close(&k);

  /* an address's two: a third start replaces its oldest */
  Cli g1 = cli_open("127.0.0.1", port), g2 = cli_open("127.0.0.1", port), g3 = cli_open("127.0.0.1", port);
  layout(&g1, 1, 0, hz, -1, FALSE);
  start(&g1, FALSE, FALSE);
  g_usleep(100 * 1000);
  layout(&g2, 1, 0, hz, -1, FALSE);
  start(&g2, FALSE, FALSE);
  g_usleep(100 * 1000);
  layout(&g3, 1, 0, hz, -1, FALSE);
  start(&g3, FALSE, FALSE);
  g_usleep(300 * 1000);
  cli_drain(&g1);
  cli_drain(&g2);
  cli_drain(&g3);
  Rx r1, r2, r3;
  rx_init(&r1, 1);
  rx_init(&r2, 1);
  rx_init(&r3, 1);
  Cli *cs[] = { &g1, &g2, &g3, NULL };
  Rx *rs[] = { &r1, &r2, &r3, NULL };
  read_for(600, cs, rs);
  CHECK(r1.seq->len == 0 && r2.seq->len > 100 && r3.seq->len > 100,
        "a third start from one address: its oldest stream replaced (%u, %u, %u packets)", r1.seq->len, r2.seq->len,
        r3.seq->len);

  /* full (clients = 2): another address's start ignored, its discovery busy;
   * the address that holds two is told there is room (it replaces its own) */
  Cli h = cli_open("127.0.0.2", port);
  layout(&h, 1, 0, hz, -1, FALSE);
  start(&h, FALSE, FALSE);
  Rx rh;
  rx_init(&rh, 1);
  read1(500, &h, &rh);
  j = share_json(sh);
  CHECK(rh.seq->len == 0 && strstr(j, "\"refused\":1") && clients_of(sh) == 2,
        "full: a start from 127.0.0.2 ignored, counted as refused");
  g_free(j);
  guint8 q[63] = { 0xEF, 0xFE, 0x02, 0x00 }, rr[128];
  cli_send(&h, q, sizeof(q));
  struct pollfd pf = { .fd = h.fd, .events = POLLIN };
  gssize n = poll(&pf, 1, 1000) > 0 ? recv(h.fd, rr, sizeof(rr), 0) : -1;
  CHECK(n == 60 && rr[2] == 3, "… its discovery: busy");
  cli_drain(&g2);
  cli_send(&g2, q, sizeof(q));
  guint8 got = 0;
  for (int i = 0; i < 400 && !got; i++) {        /* its own stream comes in between */
    pf.fd = g2.fd;
    if (poll(&pf, 1, 5) > 0 && recv(g2.fd, rr, sizeof(rr), 0) == 60) { got = rr[2]; }
  }
  CHECK(got == 2, "… 127.0.0.1's discovery: room (a start would replace its own)");
  stop(&g2);
  stop(&g3);
  rx_clear(&r1);
  rx_clear(&r2);
  rx_clear(&r3);
  rx_clear(&rh);
  cli_close(&g1);
  cli_close(&g2);
  cli_close(&g3);
  cli_close(&h);
  feed_stop(f);
  skim_hd_share_free(sh);
}

static void t_resume(const char *dir) {
  printf("a restart\n");
  SkimHdShare *sh = share_up(dir, 4, 0);
  const guint16 port = skim_hd_share_port(sh);
  Feed *f = feed_start(sh, 2, 48000, FALSE, 1);
  /* HermesIntf's way: the layout and the start once, then only listening */
  Cli a = cli_open("127.0.0.1", port);
  guint32 hz[8] = { 1822750 };
  layout(&a, 1, 0, hz, -1, FALSE);
  start(&a, FALSE, FALSE);
  Rx r;
  rx_init(&r, 1);
  read1(1200, &a, &r);
  const guint32 before = r.seq->len ? g_array_index(r.seq, guint32, r.seq->len - 1) : 0;
  feed_stop(f);
  skim_hd_share_free(sh);                         /* the clients written down    */
  char *path = g_build_filename(dir, "share-clients.tsv", NULL);
  CHECK(g_file_test(path, G_FILE_TEST_EXISTS), "freed: its clients written down");
  g_usleep(500 * 1000);
  /* the next process: the same port (bound again by the old one's number) */
  char bind[32];
  g_snprintf(bind, sizeof(bind), "127.0.0.1:%u", port);
  SkimHdShareLimits lim = { .clients = 4, .mbps = 1000, .bind = bind, .orphan_s = 2, .state_dir = dir };
  GError *e = NULL;
  sh = skim_hd_share_new(BANDS, NB, &lim, &e);
  CHECK(sh != NULL, "the next one binds the same port (%s)", sh ? "ok" : e->message);
  if (!sh) { exit(1); }
  f = feed_start(sh, 2, 48000, FALSE, 1);
  cli_drain(&a);
  Rx r2;
  rx_init(&r2, 1);
  read1(1500, &a, &r2);
  const guint32 after = r2.seq->len ? g_array_index(r2.seq, guint32, 0) : 0;
  const double away = (double)(after - before - 1) / p1w_pps(48000, 1);
  Ana an;
  analyse(r2.s[0], 2, 1, &an);
  CHECK(r2.seq->len > 300 && seq_runs(&r2) && !an.mism && !an.wrong && an.data > 10000,
        "a client that sent its start once streams on after the restart, nothing sent by it");
  CHECK(after > before && away > 0.4 && away < 1.5, "… its seq on by the time away (%u after %u: %.2f s)", after,
        before, away);
  char *j = share_json(sh);
  CHECK(strstr(j, "\"resumed\":true") != NULL, "… the status: resumed");
  g_free(j);
  CHECK(!g_file_test(path, G_FILE_TEST_EXISTS), "… the file taken");
  stop(&a);
  g_usleep(200 * 1000);
  feed_stop(f);
  skim_hd_share_free(sh);
  g_unlink(path);

  /* two IonoSpotters written down (keep-alive): the one whose control words
   * go on stays, the silent one goes 5 s after the start — not at once */
  const gint64 real = g_get_real_time();
  {
    Cli k1 = cli_open("127.0.0.1", port), k2 = cli_open("127.0.0.1", port);
    char *kt = g_strdup_printf("v1\t%" G_GINT64_FORMAT "\n"
                               "127.0.0.1\t%u\t127.0.0.1\t127.0.0.1\t1\t1\t0\t1822750,0,0,0,0,0,0,0\t1\t0\t0\t1\t1\t5\t0\t%" G_GINT64_FORMAT "\n"
                               "127.0.0.1\t%u\t127.0.0.1\t127.0.0.1\t1\t1\t0\t1822750,0,0,0,0,0,0,0\t1\t0\t0\t1\t1\t5\t0\t%" G_GINT64_FORMAT "\n",
                               real, k1.port, real, k2.port, real);
    g_file_set_contents(path, kt, -1, NULL);
    g_free(kt);
    sh = skim_hd_share_new(BANDS, NB, &lim, &e);   /* the port they know */
    if (!sh) { printf("bind: %s\n", e->message); exit(1); }
    f = feed_start(sh, 2, 48000, FALSE, 1);
    Rx k1r, k2r;
    rx_init(&k1r, 1);
    rx_init(&k2r, 1);
    Cli *kc[3] = { &k1, &k2, NULL };
    Rx *kr[3] = { &k1r, &k2r, NULL };
    const guint both = clients_of(sh);
    guint at3 = 0;
    for (int s = 0; s < 8; s++) {                  /* k1: its control words every second */
      layout(&k1, 1, 0, hz, 0x00, FALSE);
      read_for(1000, kc, kr);
      if (s == 2) { at3 = clients_of(sh); }
    }
    const gint64 t_end = g_get_monotonic_time();
    CHECK(both == 2 && at3 == 2 && clients_of(sh) == 1, "two IonoSpotters written down: both streams on, after 3 s both still (%u, %u)", both, at3);
    CHECK(count_window(&k1r, t_end - 2 * G_USEC_PER_SEC) > 600 && count_window(&k2r, t_end - 2 * G_USEC_PER_SEC) == 0,
          "… the silent one gone after 5 s, the one whose control words go on streams");
    feed_stop(f);
    skim_hd_share_free(sh);
    g_unlink(path);
    rx_clear(&k1r);
    rx_clear(&k2r);
    cli_close(&k1);
    cli_close(&k2);
  }

  /* 6 min old, or an address outside the LAN: not resumed */
  char *txt = g_strdup_printf("v1\t%" G_GINT64_FORMAT "\n"
                              "127.0.0.1\t%u\t127.0.0.1\t127.0.0.1\t1\t1\t0\t1822750,0,0,0,0,0,0,0\t0\t0\t0\t0\t0\t5\t0\t%"
                              G_GINT64_FORMAT "\n", real - 360 * G_USEC_PER_SEC, a.port, real);
  g_file_set_contents(path, txt, -1, NULL);
  g_free(txt);
  sh = share_up(dir, 4, 0);
  CHECK(clients_of(sh) == 0, "a client written down 6 min ago: not resumed");
  skim_hd_share_free(sh);
  g_unlink(path);
  txt = g_strdup_printf("v1\t%" G_GINT64_FORMAT "\n"
                        "192.0.2.7\t1024\t127.0.0.1\t127.0.0.1\t1\t1\t0\t1822750,0,0,0,0,0,0,0\t0\t0\t0\t0\t0\t5\t0\t%"
                        G_GINT64_FORMAT "\n", real, real);
  g_file_set_contents(path, txt, -1, NULL);
  g_free(txt);
  sh = share_up(dir, 4, 0);
  CHECK(clients_of(sh) == 0, "a client outside the LAN in the file: not resumed");
  skim_hd_share_free(sh);
  g_unlink(path);
  g_free(path);
  rx_clear(&r);
  rx_clear(&r2);
  cli_close(&a);
}

static void t_lan(void) {
  printf("the LAN\n");
  static const struct { const char *a; gboolean lan; } T[] = {
    { "127.0.0.1", TRUE }, { "10.1.2.3", TRUE }, { "172.16.0.1", TRUE }, { "172.31.255.255", TRUE },
    { "172.32.0.1", FALSE }, { "172.15.255.255", FALSE }, { "192.168.1.2", TRUE }, { "192.169.0.1", FALSE },
    { "169.254.3.4", TRUE }, { "8.8.8.8", FALSE }, { "100.64.0.1", FALSE },
  };
  guint bad = 0;
  for (guint i = 0; i < G_N_ELEMENTS(T); i++) {
    struct in_addr x;
    inet_pton(AF_INET, T[i].a, &x);
    if (skim_hd_share_lan(x.s_addr) != T[i].lan) {
      printf("       %s: %s\n", T[i].a, T[i].lan ? "not taken as the LAN" : "taken as the LAN");
      bad++;
    }
  }
  CHECK(!bad, "127/8, 10/8, 172.16/12, 192.168/16, 169.254/16 — and nothing else");
}

/* --client ADDR:PORT SECONDS RATE_CODE HZ [HZ…]: a raw program as
 * HermesIntf is one — its layout (a receiver an HZ, up to 8, no ADC word)
 * and its start once, then nothing at all; what came, as one line
 * (tests/p1-share.sh reads it) */
static int client_main(int argc, char **argv) {
  if (argc < 6 || argc > 13 || !strrchr(argv[2], ':')) {
    fprintf(stderr, "usage: %s --client ADDR:PORT SECONDS RATE_CODE HZ [HZ…] (up to 8)\n", argv[0]);
    return 2;
  }
  char *colon = strrchr(argv[2], ':');
  *colon = '\0';
  const guint16 port = (guint16)atoi(colon + 1);
  const int secs = atoi(argv[3]);
  const guint rc = (guint)atoi(argv[4]) & 3;
  guint32 hz[8] = { 0 };
  const guint nrx = (guint)(argc - 5);
  for (guint r = 0; r < nrx; r++) { hz[r] = (guint32)strtoul(argv[5 + r], NULL, 10); }
  Cli c = cli_open("127.0.0.1", port);
  if (inet_pton(AF_INET, argv[2], &c.to.sin_addr) != 1) {
    fprintf(stderr, "not an IPv4 address: %s\n", argv[2]);
    return 2;
  }
  layout(&c, nrx, rc, hz, -1, FALSE);
  start(&c, FALSE, FALSE);
  const gint64 t0 = g_get_monotonic_time(), end = t0 + (gint64)secs * G_USEC_PER_SEC;
  guint packets = 0, bad = 0, back = 0, last3 = 0, data = 0;
  gint64 prev_t = 0, gap = 0;
  guint32 prev_seq = 0;
  guint8 b[2048];
  for (;;) {
    const gint64 now = g_get_monotonic_time();
    if (now >= end) { break; }
    struct pollfd pf = { .fd = c.fd, .events = POLLIN };
    if (poll(&pf, 1, (int)MAX(1, (end - now) / 1000)) <= 0) { continue; }
    for (;;) {
      const gssize k = recv(c.fd, b, sizeof(b), MSG_DONTWAIT);
      if (k < 0) { break; }
      const gint64 t = g_get_monotonic_time();
      if (k != P1W_PKT_BYTES || memcmp(b, "\xEF\xFE\x01\x06", 4) != 0) { bad++; continue; }
      guint32 seq;
      memcpy(&seq, b + 4, 4);
      seq = ntohl(seq);
      if (packets && (gint32)(seq - prev_seq) <= 0) { back++; }
      if (packets) { gap = MAX(gap, t - prev_t); }
      for (guint f = 0; f < 2 && !data; f++) {
        for (guint j = 8; j < P1W_FRAME_BYTES; j++) {
          if (b[8 + f * P1W_FRAME_BYTES + j]) { data = packets + 1; break; }
        }
      }
      prev_seq = seq;
      prev_t = t;
      packets++;
      if (t >= end - 3 * G_USEC_PER_SEC) { last3++; }
    }
  }
  printf("packets=%u bad=%u seq_back=%u longest_gap_ms=%.0f last3=%u pps=%.0f first_data=%u\n", packets, bad, back,
         (double)gap / 1000.0, last3, p1w_pps(p1w_rate_hz(rc), nrx), data);
  cli_close(&c);
  return 0;
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "--client")) { return client_main(argc, argv); }
  GError *e = NULL;
  char *dir = skim_test_tmpdir("p1share-XXXXXX", &e);
  if (!dir) {
    printf("tmpdir: %s\n", e->message);
    return 1;
  }
  t_wire(dir);
  t_pass(dir);
  t_ddc(dir);
  t_stamp(dir);
  t_time(dir);
  t_life(dir);
  t_resume(dir);
  t_hist(dir);
  t_lan();
  g_free(dir);
  printf(fails ? "FAIL (%d)\n" : "PASS\n", fails);
  return fails ? 1 : 0;
}
