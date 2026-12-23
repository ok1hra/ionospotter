/* ohfd_main.c — ionospotter-ohfd: open-hf-2800 (OHF) heard on one dial.
 *
 * stdin: the dial's USB audio, signed 16-bit little-endian mono at --rate
 * (12000: digi_rx's), as it comes, for as long as the dial is received.
 * stdout: a line an event, fields separated by a TAB (text and file names
 * in base64, so a line never holds a TAB or a newline of the sender's):
 *
 *   B t hz narrow hdr pay gear call seq rv len beacon grid pwr caps snr evm cfo
 *       a burst the detector framed (hdr/pay: header/payload decoded); gear SS
 *       = a Compact Narrow Short-SACK (open-hf-2800 v0.6.1: 12 bytes, no header
 *       and no callsign — call -, seq the acknowledged one, len 12, pay 1)
 *   F t hz snr call ftype src dst stream session bytes dup
 *       an L2 frame (call = the burst header's sender; bytes = its
 *       application bytes; dup = the same frame heard before)
 *   T t hz snr ftype src dst stream b64
 *       text a station sent: a datagram, a link's chat / APRS / … in order
 *   X t hz snr src dst b64name size sha256 sha_ok complete b64data
 *       a file of a link (whole, or given up on after 15 min of quiet)
 *   S samples bursts headers payloads decode_ms
 *       counters, every minute of audio
 *
 * --deep (open-hf-2800 v0.6.0's Deep-SNR beacons, OHFD30/60/120 in 2500–2700
 * Hz; src/ohf/ohf_deep.c, on a thread of its own so a scan never holds up the
 * bursts) adds the lines below. With --digi-agc the audio is digi_rx's stream
 * (ohf.c's: its slow AGC, headless/digi_rx.h) and OHFD gets it with that AGC
 * undone — a frame of 27–110 s must keep one level, as upstream reads it from
 * the sound card; the bursts get it as it came.
 *
 *   D t hz tier snr drift stage call grid pwr seq schema raw brief json
 *       a frame heard, each transmission once: t its start (s from the first
 *       sample), hz tone 0's audio Hz, tier OHFD30|60|120, snr in 2500 Hz,
 *       drift Hz/min, stage bp|osd0..osd3, call the whole (suffix, -SSID),
 *       grid and pwr (dBm) or -, raw the 15 bytes in hex, brief "BEACON
 *       POTA" and json the payload (ohfd_payload_json) — neither holds a TAB
 *   E scans scan_ms frames dropped_s
 *       its counters, every minute of audio (dropped_s: audio the scans
 *       fell behind on and let go — the window started again; never when
 *       stdin is a file: a replay waits for its scans)
 *
 * --streams 3 (merged decoding on a phased band — [phase] merged_ohf; Dan,
 * 2026-12-11): stdin carries the dial's audio three times, the band's
 * combination (stream 0) and antenna A's (1) and B's (2) own, as chunks
 * "OHF" + the stream's byte + a u32 LE sample count + the samples ("OHJ" +
 * the byte + a count: that stream's clock jumps on, a fresh receiver — an
 * antenna back after more than a minute without it). Each
 * stream has its own receiver; a burst the streams heard is one — the same
 * header (call, seq, gear, rv, beacon) within 3 s of their clocks, a burst
 * without a header by its time and carrier — and is written once, HOLD_S
 * after the first stream reported it, its B line with three fields more:
 * the streams that detected it, read its header, decoded its payload
 * (bit 0 the combination, 1 A, 2 B); its SNR the best of them. Its payload
 * goes to the one layer 2 once, from any stream that decoded it — so a
 * link's file is put together from the chunks each antenna heard. With
 * --deep the three streams' windows are scanned together, on the
 * combination's turn, and a frame they heard is one D line with a field
 * more: the streams that decoded it.
 *
 * t is in seconds from the first sample. The receiver is src/ohf (the C
 * port of open-hf-2800's PHY), the layer 2 src/headless/ohf_l2.c. Exits on
 * EOF after the last audio was decoded.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <sys/stat.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ohf_deep.h"
#include "ohf_rx.h"
#include "headless/digi_rx.h"
#include "headless/ohf_l2.h"

/* the bursts' lines (the main thread) and OHFD's (its own) never interleave */
static GMutex out_mu;

typedef struct {
  double t, hz, snr;
  char   call[16];
} Ctx;

static char *b64(const guint8 *p, gsize n) {
  return n ? g_base64_encode(p, n) : g_strdup("-");
}

static const char *dash(const char *s) { return s && *s ? s : "-"; }

static void on_event(const OhfEvent *ev, gpointer user) {
  const Ctx *c = user;
  const char *ft = ohf_l2_frame_name(ev->ftype);
  const char *st = ev->stream_id >= 0 ? ohf_l2_stream_name(ev->stream_id) : "-";
  if (ev->kind == OHF_EV_FRAME) {
    printf("F\t%.3f\t%.1f\t%.1f\t%s\t%s\t%s\t%s\t%s\t%u\t%zu\t%d\n", c->t, c->hz, c->snr, dash(c->call),
           ft ? ft : "RAW", dash(ev->src), dash(ev->dst), st, ev->session, ev->len, ev->dup ? 1 : 0);
  } else if (ev->kind == OHF_EV_TEXT) {
    char *d = b64(ev->data, ev->len);
    printf("T\t%.3f\t%.1f\t%.1f\t%s\t%s\t%s\t%s\t%s\n", c->t, c->hz, c->snr, ft ? ft : "RAW", dash(ev->src),
           dash(ev->dst), st, d);
    g_free(d);
  } else {
    char *nm = b64((const guint8 *)ev->name, strlen(ev->name)), *d = b64(ev->data, ev->len);
    printf("X\t%.3f\t%.1f\t%.1f\t%s\t%s\t%s\t%" G_GUINT64_FORMAT "\t%s\t%d\t%d\t%s\n", c->t, c->hz, c->snr,
           dash(ev->src), dash(ev->dst), nm, ev->size, dash(ev->sha256), ev->sha_ok ? 1 : 0, ev->complete ? 1 : 0, d);
    g_free(nm);
    g_free(d);
  }
}

/* one burst out: its B line (masks: merged decoding's three fields, or
 * none) and its payload into the layer 2 */
static void put_burst(OhfMon *mon, Ctx *ctx, const OhfBurst *x, const guint *masks) {
  const OhfHeader *h = &x->header;
  printf("B\t%.3f\t%.1f\t%d\t%d\t%d\t%s\t%s\t%u\t%d\t%u\t%d\t%s\t%d\t%u\t%.1f\t%.1f\t%.1f", x->t, x->carrier_hz,
         x->narrow ? 1 : 0, x->header_ok ? 1 : 0, x->payload_ok ? 1 : 0, x->header_ok ? dash(h->gear) : "-",
         x->header_ok ? dash(h->callsign) : "-", x->header_ok ? h->seq : 0, x->rv, x->header_ok ? h->payload_len : 0,
         x->header_ok && h->is_beacon ? 1 : 0, x->header_ok && h->is_beacon ? dash(h->grid) : "-",
         x->header_ok ? h->pwr_dbm : 0, x->header_ok ? h->caps : 0, isfinite(x->snr_db) ? x->snr_db : -99.0,
         isfinite(x->evm_db) ? x->evm_db : 0.0, isfinite(x->cfo_hz) ? x->cfo_hz : 0.0);
  if (masks) { printf("\t%u\t%u\t%u", masks[0], masks[1], masks[2]); }
  putchar('\n');
  if (x->payload_ok && x->payload && x->payload_n) {
    ctx->t = x->t;
    ctx->hz = x->carrier_hz;
    ctx->snr = isfinite(x->snr_db) ? x->snr_db : -99;
    g_strlcpy(ctx->call, h->callsign, sizeof ctx->call);
    ohf_mon_feed(mon, h->callsign, x->payload, x->payload_n, x->t);
  }
}

static void take(OhfMon *mon, Ctx *ctx, OhfBurst *b, size_t n) {
  for (size_t i = 0; i < n; i++) { put_burst(mon, ctx, &b[i], NULL); }
  ohf_bursts_free(b, n);
  fflush(stdout);
}

/* ---- merged decoding: one burst from the streams that heard it ---------------- */

#define MAXS   3
#define HOLD_S 3.0                     /* s of the leading stream after the first report */

typedef struct {
  OhfBurst b;                          /* the burst as written (payload owned)  */
  double   emit;                       /* the reporting stream's clock, first   */
  guint    det, hdr, pay;              /* the streams that detected / read / decoded it */
} Group;

static gboolean same_burst(const Group *g, const OhfBurst *x, double clock) {
  if (fabs(clock - g->emit) > 3.0) { return FALSE; }
  if (g->b.header_ok && x->header_ok) {
    const OhfHeader *a = &g->b.header, *c = &x->header;
    return !strcmp(a->callsign, c->callsign) && a->seq == c->seq && !strcmp(a->gear, c->gear) &&
           a->is_beacon == c->is_beacon && g->b.rv == x->rv;
  }
  return fabs(g->b.t - x->t) < 0.4 && fabs(g->b.carrier_hz - x->carrier_hz) < 25;
}

/* a stream's bursts (k: its index, clock: its seconds) into the groups */
static void group_take(GPtrArray *gs, guint k, double clock, OhfBurst *b, size_t n) {
  for (size_t i = 0; i < n; i++) {
    OhfBurst *x = &b[i];
    const guint bit = 1u << k;
    Group *g = NULL;
    for (guint j = 0; j < gs->len && !g; j++) {
      if (same_burst(gs->pdata[j], x, clock)) { g = gs->pdata[j]; }
    }
    if (!g) {
      g = g_new0(Group, 1);
      g->b = *x;
      x->payload = NULL;                       /* the group owns it now    */
      g->emit = clock;
      g_ptr_array_add(gs, g);
    } else {
      if (!g->b.header_ok && x->header_ok) {  /* a header read elsewhere: its fields */
        const double snr = g->b.snr_db;
        uint8_t *pl = g->b.payload;
        const size_t pn = g->b.payload_n;
        const bool pok = g->b.payload_ok;
        g->b = *x;
        g->b.payload = pl;
        g->b.payload_n = pn;
        g->b.payload_ok = pok;
        if (isfinite(snr) && !(snr <= x->snr_db)) { g->b.snr_db = snr; }
      } else if (isfinite(x->snr_db) && !(x->snr_db <= g->b.snr_db)) {
        g->b.snr_db = x->snr_db;               /* the best SNR of those who heard it */
      }
      if (!g->b.payload_ok && x->payload_ok && x->payload) {
        free(g->b.payload);
        g->b.payload = x->payload;
        g->b.payload_n = x->payload_n;
        g->b.payload_ok = TRUE;
        x->payload = NULL;
      }
    }
    g->det |= bit;
    if (x->header_ok) { g->hdr |= bit; }
    if (x->payload_ok) { g->pay |= bit; }
  }
  ohf_bursts_free(b, n);
}

/* the groups the leading stream passed by HOLD_S (all: at the end), in order */
static void group_flush(GPtrArray *gs, OhfMon *mon, Ctx *ctx, double lead, gboolean all) {
  for (guint j = 0; j < gs->len;) {
    Group *g = gs->pdata[j];
    if (!all && lead < g->emit + HOLD_S) { j++; continue; }
    const guint masks[3] = { g->det, g->hdr, g->pay };
    put_burst(mon, ctx, &g->b, masks);
    free(g->b.payload);
    g_free(g);
    g_ptr_array_remove_index(gs, j);         /* keeps the order          */
  }
  fflush(stdout);
}

static gboolean read_all(void *p, size_t n) { return fread(p, 1, n, stdin) == n; }

/* ---- OHFD: the Deep-SNR beacons, on a thread of its own -------------------------- */

#define DEEP_BEHIND_S 60.0             /* more audio than this waiting: let go     */
#define DEEP_RECENT   64

typedef struct {
  guint    k, n;                       /* the stream; samples (a jump: skipped)    */
  gboolean jump, stop;
  float    x[];
} DChunk;

typedef struct { char call[24]; guint8 seq; int tier; double hz, t; } Recent;

typedef struct {
  GAsyncQueue *q;
  GThread  *th;
  OhfdScan *sc[MAXS];
  guint     ns;
  double    rate;
  gint      queued;                    /* samples waiting (atomic)                 */
  gint      dropped;                   /* samples a stream let go (atomic), per ns */
  guint64   next_e;                    /* samples of stream 0 at the next E line   */
  guint64   fed0;
  Recent    recent[DEEP_RECENT];
  guint     nrecent, rpos;
  double    last_total;                /* ms of all scans by the last merged one   */
  gboolean  agc_undo;                  /* --digi-agc: digi_rx's AGC taken out      */
  gboolean  replay;                    /* stdin a file: the scans wait, never let go */
  double    agc_m[MAXS];               /* … its mean square, each stream (0 = not yet) */
} Deep;

static void deep_line(const OhfdHeard *h, guint mask, gboolean merged) {
  const OhfdFrame *f = &h->r.frame;
  char call[24], raw_hex[2 * OHFD_INFO_BYTES + 1], brief[48], json[384], pwr[8];
  guint8 raw[OHFD_INFO_BYTES];
  ohfd_full_call(f, call, sizeof call);
  if (ohfd_pack(f, raw)) {
    for (int i = 0; i < OHFD_INFO_BYTES; i++) { g_snprintf(raw_hex + 2 * i, 3, "%02X", raw[i]); }
  } else {
    g_strlcpy(raw_hex, "-", sizeof raw_hex);
  }
  ohfd_payload_brief(f, brief, sizeof brief);
  ohfd_payload_json(f, json, sizeof json);
  if (f->has_power) { g_snprintf(pwr, sizeof pwr, "%d", f->power_dbm); }
  else { g_strlcpy(pwr, "-", sizeof pwr); }
  printf("D\t%.3f\t%.2f\t%s\t%.1f\t%.2f\t%s\t%s\t%s\t%s\t%u\t%u\t%s\t%s\t%s", h->r.start_sec, h->carrier_hz,
         ohfd_tier_name(h->r.tier), h->r.snr_db, h->r.drift_hz_per_min, ohfd_stage_name(h->r.stage), call,
         f->grid[0] ? f->grid : "-", pwr, f->seq, f->schema, raw_hex, brief, json);
  if (merged) { printf("\t%u", mask); }
  putchar('\n');
}

static void deep_stats(Deep *d) {
  guint64 scans = 0, frames = 0;
  double ms = 0;
  for (guint k = 0; k < d->ns; k++) {
    guint64 a, c;
    double b;
    ohfd_scan_stats(d->sc[k], &a, &b, &c);
    scans += a;
    ms += b;
    frames += c;
  }
  g_mutex_lock(&out_mu);
  printf("E\t%" G_GUINT64_FORMAT "\t%.0f\t%" G_GUINT64_FORMAT "\t%.0f\n", scans, ms, frames,
         (double)(guint)g_atomic_int_get(&d->dropped) / d->rate / d->ns);
  fflush(stdout);
  g_mutex_unlock(&out_mu);
}

/* merged: a frame another stream gave in an earlier scan */
static gboolean deep_recent(Deep *d, const OhfdHeard *h, const char *call) {
  for (guint i = 0; i < d->nrecent; i++) {
    const Recent *e = &d->recent[i];
    if (!strcmp(e->call, call) && e->seq == h->r.frame.seq && e->tier == (int)h->r.tier &&
        fabs(e->hz - h->carrier_hz) <= 3.0 && fabs(e->t - h->r.start_sec) <= 3.0) {
      return TRUE;
    }
  }
  Recent *e = &d->recent[d->rpos];
  d->rpos = (d->rpos + 1) % DEEP_RECENT;
  if (d->nrecent < DEEP_RECENT) { d->nrecent++; }
  g_strlcpy(e->call, call, sizeof e->call);
  e->seq = h->r.frame.seq;
  e->tier = (int)h->r.tier;
  e->hz = h->carrier_hz;
  e->t = h->r.start_sec;
  return FALSE;
}

/* merged: the three windows scanned together, a frame once with the streams that had it */
static void deep_merged(Deep *d, gboolean flush) {
  OhfdHeard *h[MAXS] = { 0 };
  size_t n[MAXS] = { 0 };
  for (guint k = 0; k < d->ns; k++) {
    n[k] = flush ? ohfd_scan_flush(d->sc[k], &h[k]) : ohfd_scan_run(d->sc[k], &h[k]);
  }
  double total = 0;
  for (guint k = 0; k < d->ns; k++) { double b; ohfd_scan_stats(d->sc[k], NULL, &b, NULL); total += b; }
  ohfd_scan_set_load(d->sc[0], total - d->last_total);   /* the cadence by all three scans' time */
  d->last_total = total;
  g_mutex_lock(&out_mu);
  for (guint k = 0; k < d->ns; k++) {
    for (size_t i = 0; i < n[k]; i++) {
      OhfdHeard *x = &h[k][i];
      if (x->r.tier > OHFD_T120) { continue; }        /* taken into a group already */
      guint mask = 1u << k;
      OhfdHeard best = *x;
      char call[24], c2[24];
      ohfd_full_call(&x->r.frame, call, sizeof call);
      for (guint j = k + 1; j < d->ns; j++) {
        for (size_t q = 0; q < n[j]; q++) {
          OhfdHeard *y = &h[j][q];
          if (y->r.tier > OHFD_T120 || y->r.tier != x->r.tier || y->r.frame.seq != x->r.frame.seq) { continue; }
          ohfd_full_call(&y->r.frame, c2, sizeof c2);
          if (strcmp(call, c2) || fabs(y->carrier_hz - x->carrier_hz) > 3.0 || fabs(y->r.start_sec - x->r.start_sec) > 3.0) {
            continue;
          }
          mask |= 1u << j;
          if (y->r.snr_db > best.r.snr_db) { best = *y; }
          y->r.tier = (OhfdTier)99;
        }
      }
      if (!deep_recent(d, &best, call)) { deep_line(&best, mask, TRUE); }
    }
    free(h[k]);
  }
  fflush(stdout);
  g_mutex_unlock(&out_mu);
}

static gpointer deep_main(gpointer p) {
  Deep *d = p;
  for (;;) {
    DChunk *c = g_async_queue_pop(d->q);
    if (c->stop) { g_free(c); break; }
    if (c->jump) {
      ohfd_scan_reset(d->sc[c->k], c->n / d->rate);
      if (c->k == 0) { d->fed0 += c->n; }
      g_free(c);
      continue;
    }
    g_atomic_int_add(&d->queued, -(gint)c->n);
    if (d->ns == 1) {
      OhfdHeard *h = NULL;
      const size_t m = ohfd_scan_push(d->sc[0], c->x, c->n, &h);
      if (m) {
        g_mutex_lock(&out_mu);
        for (size_t i = 0; i < m; i++) { deep_line(&h[i], 0, FALSE); }
        fflush(stdout);
        g_mutex_unlock(&out_mu);
      }
      free(h);
    } else {
      ohfd_scan_feed(d->sc[c->k], c->x, c->n);
      if (c->k == 0 && ohfd_scan_due(d->sc[0])) { deep_merged(d, FALSE); }
    }
    if (c->k == 0) {
      d->fed0 += c->n;
      if (d->fed0 >= d->next_e) {
        while (d->fed0 >= d->next_e) { d->next_e += (guint64)(60 * d->rate); }   /* once, after a jump too */
        deep_stats(d);
      }
    }
    g_free(c);
  }
  if (d->ns == 1) {                              /* the end: a last scan */
    OhfdHeard *h = NULL;
    const size_t m = ohfd_scan_flush(d->sc[0], &h);
    g_mutex_lock(&out_mu);
    for (size_t i = 0; i < m; i++) { deep_line(&h[i], 0, FALSE); }
    fflush(stdout);
    g_mutex_unlock(&out_mu);
    free(h);
  } else {
    deep_merged(d, TRUE);
  }
  deep_stats(d);
  return NULL;
}

static Deep *deep_new(double rate, guint ns, gboolean agc) {
  Deep *d = g_new0(Deep, 1);
  d->rate = rate;
  d->ns = ns;
  d->agc_undo = agc;
  struct stat st;
  d->replay = fstat(0, &st) == 0 && S_ISREG(st.st_mode);
  d->next_e = (guint64)(60 * rate);
  for (guint k = 0; k < ns; k++) {
    if (!(d->sc[k] = ohfd_scan_new(rate, OHFD_CENTER_HZ))) {
      fprintf(stderr, "ionospotter-ohfd: --deep needs a rate of a whole multiple of 800 Hz (not %g)\n", rate);
      for (guint j = 0; j < k; j++) { ohfd_scan_free(d->sc[j]); }
      g_free(d);
      return NULL;
    }
    const char *fx = g_getenv("SKIM_OHFD_SCAN_S");   /* the gates: a fixed cadence */
    if (fx && g_ascii_strtod(fx, NULL) > 0) { ohfd_scan_set_fixed(d->sc[k], g_ascii_strtod(fx, NULL)); }
  }
  d->q = g_async_queue_new();
  d->th = g_thread_new("ohfd-deep", deep_main, d);
  return d;
}

/* digi_rx's stream AGC undone (digi_rx.h), every sample in order, kept or not:
 * the level as it came up to one constant — a gap's zeros or a clipped sample
 * only move that constant */
static void agc_undo(Deep *d, guint k, const float *x, float *out, guint n) {
  const double P = SKIM_DIGI_STREAM_RMS, al = 1.0 / (SKIM_DIGI_STREAM_TAU_S * d->rate);
  double m = d->agc_m[k];
  for (guint i = 0; i < n; i++) {
    const double y = (double)x[i] * 32768.0;
    if (!(m > 1e-30)) { m = (P / 32768.0) * (P / 32768.0); }   /* the start: y / 32768 as it is */
    const double u = y * y * (1.0 - al) * m / (P * P - al * y * y);
    m = (1.0 - al) * m + al * u;
    if (out) { out[i] = (float)copysign(sqrt(u), y); }
  }
  d->agc_m[k] = m;
}

/* n samples of stream k; the scans behind by more than DEEP_BEHIND_S: let go */
static void deep_push(Deep *d, guint k, const float *x, guint n) {
  if (!d) { return; }
  DChunk *c;
  const gint behind = (gint)(DEEP_BEHIND_S * d->rate * d->ns);
  while (d->replay && g_atomic_int_get(&d->queued) > behind) { g_usleep(5000); }   /* a file: no hurry */
  if (g_atomic_int_get(&d->queued) > behind) {
    c = g_malloc0(sizeof *c);
    c->jump = TRUE;
    g_atomic_int_add(&d->dropped, (gint)n);       /* wraps after 2^32 samples: 33 h of three streams let go */
    if (d->agc_undo) { agc_undo(d, k, x, NULL, n); }
  } else {
    c = g_malloc(sizeof *c + n * sizeof(float));
    c->jump = c->stop = FALSE;
    if (d->agc_undo) { agc_undo(d, k, x, c->x, n); }
    else { memcpy(c->x, x, n * sizeof(float)); }
    g_atomic_int_add(&d->queued, (gint)n);
  }
  c->k = k;
  c->n = n;
  g_async_queue_push(d->q, c);
}

static void deep_jump(Deep *d, guint k, guint n) {
  if (!d) { return; }
  d->agc_m[k] = 0;                               /* a fresh receiver: its AGC from its start */
  DChunk *c = g_malloc0(sizeof *c);
  c->k = k;
  c->n = n;
  c->jump = TRUE;
  g_async_queue_push(d->q, c);
}

static void deep_free(Deep *d) {
  if (!d) { return; }
  DChunk *c = g_malloc0(sizeof *c);
  c->stop = TRUE;
  g_async_queue_push(d->q, c);
  g_thread_join(d->th);
  g_async_queue_unref(d->q);
  for (guint k = 0; k < d->ns; k++) { ohfd_scan_free(d->sc[k]); }
  g_free(d);
}

static int run_merged(const OhfRxConfig *cfg, double rate, guint ns, gboolean deep_on, gboolean agc) {
  OhfRx *rx[MAXS] = { 0 };
  for (guint k = 0; k < ns; k++) {
    if (!(rx[k] = ohf_rx_new(cfg))) {
      fprintf(stderr, "ionospotter-ohfd: the receiver did not start\n");
      return 1;
    }
  }
  Ctx ctx = { 0 };
  OhfMon *mon = ohf_mon_new(on_event, &ctx);
  GPtrArray *gs = g_ptr_array_new();
  Deep *deep = deep_on ? deep_new(rate, ns, agc) : NULL;
  if (deep_on && !deep) { return 1; }
  guint64 total[MAXS] = { 0 }, next_s = (guint64)(60 * rate), next_tick = (guint64)(10 * rate);
  gint16 *pcm = NULL;
  float *x = NULL;
  guint cap = 0;
  for (;;) {
    guint8 hd[8];
    if (!read_all(hd, sizeof hd)) { break; }
    if (hd[0] != 'O' || hd[1] != 'H' || (hd[2] != 'F' && hd[2] != 'J') || hd[3] >= ns) {
      fprintf(stderr, "ionospotter-ohfd: a chunk that is not one (stream %u)\n", hd[3]);
      break;
    }
    const guint k = hd[3];
    const guint n = (guint)hd[4] | (guint)hd[5] << 8 | (guint)hd[6] << 16 | (guint)hd[7] << 24;
    if (hd[2] == 'J') {                          /* an antenna back after long: a fresh receiver, its clock on */
      ohf_rx_free(rx[k]);
      if (!(rx[k] = ohf_rx_new(cfg))) { fprintf(stderr, "ionospotter-ohfd: the receiver did not start\n"); break; }
      total[k] += n;
      deep_jump(deep, k, n);
      continue;
    }
    if (n > (guint)(10 * rate)) { fprintf(stderr, "ionospotter-ohfd: a chunk of %u samples\n", n); break; }
    if (n > cap) {
      cap = n;
      pcm = g_renew(gint16, pcm, cap);
      x = g_renew(float, x, cap);
    }
    if (n && !read_all(pcm, n * sizeof *pcm)) { break; }
    for (guint i = 0; i < n; i++) { x[i] = (float)(GINT16_FROM_LE(pcm[i]) / 32768.0); }
    deep_push(deep, k, x, n);
    OhfBurst *b = NULL;
    const size_t nb = ohf_rx_push(rx[k], x, n, &b);
    total[k] += n;
    g_mutex_lock(&out_mu);
    group_take(gs, k, total[k] / rate, b, nb);
    guint64 lead = 0;
    for (guint j = 0; j < ns; j++) { lead = MAX(lead, total[j]); }
    group_flush(gs, mon, &ctx, lead / rate, FALSE);
    if (lead >= next_tick) {
      next_tick += (guint64)(10 * rate);
      ohf_mon_tick(mon, lead / rate, 900);
      fflush(stdout);
    }
    if (lead >= next_s) {
      next_s += (guint64)(60 * rate);
      for (guint j = 0; j < ns; j++) {
        OhfRxStats st;
        ohf_rx_stats(rx[j], &st);
        printf("S\t%" G_GUINT64_FORMAT "\t%" G_GUINT64_FORMAT "\t%" G_GUINT64_FORMAT "\t%" G_GUINT64_FORMAT
               "\t%.0f\t%u\n", st.samples, st.bursts, st.headers, st.payloads, st.decode_ms, j);
      }
      fflush(stdout);
    }
    g_mutex_unlock(&out_mu);
  }
  g_mutex_lock(&out_mu);
  for (guint k = 0; k < ns; k++) {               /* the end: as one stream's */
    OhfBurst *b = NULL;
    const size_t nb = ohf_rx_gap(rx[k], (size_t)(6 * rate), &b);
    group_take(gs, k, total[k] / rate + 6, b, nb);
  }
  group_flush(gs, mon, &ctx, 0, TRUE);
  g_mutex_unlock(&out_mu);
  deep_free(deep);                               /* its last scan before the files' end */
  guint64 lead = 0;
  for (guint j = 0; j < ns; j++) { lead = MAX(lead, total[j]); }
  ohf_mon_tick(mon, lead / rate + 1e9, 0);
  fflush(stdout);
  g_ptr_array_free(gs, TRUE);
  ohf_mon_free(mon);
  for (guint k = 0; k < ns; k++) { ohf_rx_free(rx[k]); }
  g_free(pcm);
  g_free(x);
  return 0;
}

int main(int argc, char **argv) {
  double rate = 12000;
  gboolean narrow_only = FALSE, no_narrow = FALSE, deep_on = FALSE, digi_agc = FALSE;
  guint streams = 1;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--rate") && i + 1 < argc) { rate = g_ascii_strtod(argv[++i], NULL); }
    else if (!strcmp(argv[i], "--narrow-only")) { narrow_only = TRUE; }
    else if (!strcmp(argv[i], "--no-narrow")) { no_narrow = TRUE; }
    else if (!strcmp(argv[i], "--deep")) { deep_on = TRUE; }
    else if (!strcmp(argv[i], "--digi-agc")) { digi_agc = TRUE; }
    else if (!strcmp(argv[i], "--streams") && i + 1 < argc) { streams = (guint)atoi(argv[++i]); }
    else if (!strcmp(argv[i], "--version")) { printf("ionospotter-ohfd open-hf-2800 %s\n", OHF_UPSTREAM_COMMIT); return 0; }
    else {
      fprintf(stderr, "usage: %s [--rate HZ] [--narrow-only | --no-narrow] [--deep [--digi-agc]] [--streams 1..3] "
              "< s16le audio\n", argv[0]);
      return 2;
    }
  }
  if (streams < 1 || streams > MAXS) {
    fprintf(stderr, "ionospotter-ohfd: --streams %u out of 1..%d\n", streams, MAXS);
    return 2;
  }
  if (!(rate >= 8000 && rate <= 48000)) {
    fprintf(stderr, "ionospotter-ohfd: rate %g out of 8000..48000\n", rate);
    return 2;
  }
  OhfRxConfig cfg;
  ohf_rx_config_default(&cfg);
  cfg.fs_audio = rate;
  cfg.wide = !narrow_only;
  cfg.narrow_slots = !no_narrow;
  if (streams > 1) { return run_merged(&cfg, rate, streams, deep_on, digi_agc); }
  OhfRx *rx = ohf_rx_new(&cfg);
  if (!rx) {
    fprintf(stderr, "ionospotter-ohfd: the receiver did not start\n");
    return 1;
  }
  Ctx ctx = { 0 };
  OhfMon *mon = ohf_mon_new(on_event, &ctx);
  Deep *deep = deep_on ? deep_new(rate, 1, digi_agc) : NULL;
  if (deep_on && !deep) { return 1; }
  const size_t blk = (size_t)(rate / 5);          /* 200 ms */
  gint16 *pcm = g_new(gint16, blk);
  float *x = g_new(float, blk);
  guint64 total = 0, next_s = (guint64)(60 * rate), next_tick = (guint64)(10 * rate);
  for (;;) {
    size_t got = fread(pcm, sizeof *pcm, blk, stdin);
    if (!got) { break; }
    for (size_t i = 0; i < got; i++) { x[i] = (float)(GINT16_FROM_LE(pcm[i]) / 32768.0); }
    deep_push(deep, 0, x, (guint)got);
    OhfBurst *b = NULL;
    const size_t n = ohf_rx_push(rx, x, got, &b);
    total += got;
    g_mutex_lock(&out_mu);
    take(mon, &ctx, b, n);
    if (total >= next_tick) {
      next_tick += (guint64)(10 * rate);
      ohf_mon_tick(mon, total / rate, 900);
      fflush(stdout);
    }
    if (total >= next_s) {
      next_s += (guint64)(60 * rate);
      OhfRxStats st;
      ohf_rx_stats(rx, &st);
      printf("S\t%" G_GUINT64_FORMAT "\t%" G_GUINT64_FORMAT "\t%" G_GUINT64_FORMAT "\t%" G_GUINT64_FORMAT "\t%.0f\n",
             st.samples, st.bursts, st.headers, st.payloads, st.decode_ms);
      fflush(stdout);
    }
    g_mutex_unlock(&out_mu);
  }
  /* the end: a burst still in the detector gets a few seconds of silence */
  OhfBurst *b = NULL;
  const size_t n = ohf_rx_gap(rx, (size_t)(6 * rate), &b);
  g_mutex_lock(&out_mu);
  take(mon, &ctx, b, n);
  g_mutex_unlock(&out_mu);
  deep_free(deep);                                /* its last scan */
  ohf_mon_tick(mon, total / rate + 1e9, 0);       /* files given up on: out */
  fflush(stdout);
  ohf_mon_free(mon);
  ohf_rx_free(rx);
  g_free(pcm);
  g_free(x);
  return 0;
}
