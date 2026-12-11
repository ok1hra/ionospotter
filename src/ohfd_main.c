/* ohfd_main.c — ionospotter-ohfd: open-hf-2800 (OHF) heard on one dial.
 *
 * stdin: the dial's USB audio, signed 16-bit little-endian mono at --rate
 * (12000: digi_rx's), as it comes, for as long as the dial is received.
 * stdout: a line an event, fields separated by a TAB (text and file names
 * in base64, so a line never holds a TAB or a newline of the sender's):
 *
 *   B t hz narrow hdr pay gear call seq rv len beacon grid pwr caps snr evm cfo
 *       a burst the detector framed (hdr/pay: header/payload decoded)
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
 * link's file is put together from the chunks each antenna heard.
 *
 * t is in seconds from the first sample. The receiver is src/ohf (the C
 * port of open-hf-2800's PHY), the layer 2 src/headless/ohf_l2.c. Exits on
 * EOF after the last audio was decoded.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ohf_rx.h"
#include "headless/ohf_l2.h"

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

static int run_merged(const OhfRxConfig *cfg, double rate, guint ns) {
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
    OhfBurst *b = NULL;
    const size_t nb = ohf_rx_push(rx[k], x, n, &b);
    total[k] += n;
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
  }
  for (guint k = 0; k < ns; k++) {               /* the end: as one stream's */
    OhfBurst *b = NULL;
    const size_t nb = ohf_rx_gap(rx[k], (size_t)(6 * rate), &b);
    group_take(gs, k, total[k] / rate + 6, b, nb);
  }
  group_flush(gs, mon, &ctx, 0, TRUE);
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
  gboolean narrow_only = FALSE, no_narrow = FALSE;
  guint streams = 1;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--rate") && i + 1 < argc) { rate = g_ascii_strtod(argv[++i], NULL); }
    else if (!strcmp(argv[i], "--narrow-only")) { narrow_only = TRUE; }
    else if (!strcmp(argv[i], "--no-narrow")) { no_narrow = TRUE; }
    else if (!strcmp(argv[i], "--streams") && i + 1 < argc) { streams = (guint)atoi(argv[++i]); }
    else if (!strcmp(argv[i], "--version")) { printf("ionospotter-ohfd open-hf-2800 %s\n", OHF_UPSTREAM_COMMIT); return 0; }
    else {
      fprintf(stderr, "usage: %s [--rate HZ] [--narrow-only | --no-narrow] [--streams 1..3] < s16le audio\n", argv[0]);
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
  if (streams > 1) { return run_merged(&cfg, rate, streams); }
  OhfRx *rx = ohf_rx_new(&cfg);
  if (!rx) {
    fprintf(stderr, "ionospotter-ohfd: the receiver did not start\n");
    return 1;
  }
  Ctx ctx = { 0 };
  OhfMon *mon = ohf_mon_new(on_event, &ctx);
  const size_t blk = (size_t)(rate / 5);          /* 200 ms */
  gint16 *pcm = g_new(gint16, blk);
  float *x = g_new(float, blk);
  guint64 total = 0, next_s = (guint64)(60 * rate), next_tick = (guint64)(10 * rate);
  for (;;) {
    size_t got = fread(pcm, sizeof *pcm, blk, stdin);
    if (!got) { break; }
    for (size_t i = 0; i < got; i++) { x[i] = (float)(GINT16_FROM_LE(pcm[i]) / 32768.0); }
    OhfBurst *b = NULL;
    const size_t n = ohf_rx_push(rx, x, got, &b);
    take(mon, &ctx, b, n);
    total += got;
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
  }
  /* the end: a burst still in the detector gets a few seconds of silence */
  OhfBurst *b = NULL;
  const size_t n = ohf_rx_gap(rx, (size_t)(6 * rate), &b);
  take(mon, &ctx, b, n);
  ohf_mon_tick(mon, total / rate + 1e9, 0);       /* files given up on: out */
  fflush(stdout);
  ohf_mon_free(mon);
  ohf_rx_free(rx);
  g_free(pcm);
  g_free(x);
  return 0;
}
