/* ohf_sens.c — ionospotter-ohf-sens: how far down the OHF receiver hears, and
 * what its search costs.
 *
 * A bench, not a gate: a long 12 kHz stream (the helper's rate) of noise with
 * open-hf-2800 bursts in it — every gear and both beacons, their SNR swept
 * over the edge of decoding, a random CFO over the search's whole span (wide
 * ±225 Hz, narrow ±108 Hz), the narrow ones on a random slot (600 1150 1500
 * 1700 2250 Hz), on a flat channel or a Watterson two-path one (1 ms / 0.5 Hz
 * "moderate", 2 ms / 1 Hz "disturbed") — through the streaming Receiver in
 * 100-ms chunks, as ionospotter-ohfd takes digi_rx's audio. For each burst:
 * framed (the detector), header read, payload decoded; the bursts framed that
 * were none (false); the receiver's CPU. A change to the search must leave
 * these counts as they were (--out FILE: a line a burst, to diff two builds;
 * --bursts FILE: a line a burst the receiver gave, its time, carrier, CFO,
 * SNR and EVM to 6 decimals — the estimates, not only the decisions) and
 * lower the CPU.
 *
 *   ionospotter-ohf-sens [--seed N] [--reps N] [--out FILE] [--bursts FILE] [--only wide|narrow]
 *   ionospotter-ohf-sens --noise SECONDS [--narrow-only | --no-narrow]   (after 30 s unmeasured)
 *
 * SNR as the gates': a wide burst's in 2.5 kHz, a narrow one's in its 500 Hz.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "ohf_rx.h"
#include "ohf_tx.h"
#include "ohf_demod.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define FS12   12000.0
#define NOISE  0.01                    /* the floor's sd; every SNR is over it */

static uint64_t rs = 0x2800;
static double rnd(void) {              /* xorshift64*, [0, 1) */
  rs ^= rs >> 12; rs ^= rs << 25; rs ^= rs >> 27;
  return (double)((rs * 2685821657736338717ULL) >> 11) / 9007199254740992.0;
}
static double gauss(void) { double u = 0; while (u == 0) u = rnd(); return sqrt(-2 * log(u)) * cos(2 * M_PI * rnd()); }

static double cpu_s(void) {
  struct timespec t;
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
  return t.tv_sec + t.tv_nsec * 1e-9;
}

/* ── the channel ─────────────────────────────────────────────────────────── */
typedef struct { const char *name; double delay_ms, spread_hz; } Chan;
static const Chan CHANS[] = { { "awgn", 0, 0 }, { "moderate", 1, 0.5 }, { "disturbed", 2, 1 } };
#define NCHAN 3

/* a Rayleigh tap: Clarke's sum of sinusoids, unit mean power; Watterson's
 * Gaussian Doppler spread is near enough for a bench */
typedef struct { double f[16], ph[16], qh[16]; } Tap;
static void tap_init(Tap *t, double spread) {
  for (int k = 0; k < 16; k++) {
    t->f[k] = spread * cos(2 * M_PI * rnd());
    t->ph[k] = 2 * M_PI * rnd();
    t->qh[k] = 2 * M_PI * rnd();
  }
}
static void tap_at(const Tap *t, double s, double *gr, double *gi) {
  double r = 0, i = 0;
  for (int k = 0; k < 16; k++) { r += cos(2 * M_PI * t->f[k] * s + t->ph[k]); i += sin(2 * M_PI * t->f[k] * s + t->qh[k]); }
  *gr = r / sqrt(16.0); *gi = i / sqrt(16.0);   /* E|g|² = 1 */
}

/* the burst's baseband through the channel (in place: a new array) */
static void channel(OhfTxBurst *tx, const Chan *c) {
  if (c->spread_hz <= 0) return;
  int d = (int)lround(c->delay_ms * 1e-3 * OHF_FS_BB), n = tx->n + d;
  double *re = calloc(n, sizeof(double)), *im = calloc(n, sizeof(double));
  if (!re || !im) abort();
  Tap a, b;
  tap_init(&a, c->spread_hz); tap_init(&b, c->spread_hz);
  for (int i = 0; i < n; i++) {
    double s = i / OHF_FS_BB, ar, ai, br, bi;
    tap_at(&a, s, &ar, &ai); tap_at(&b, s, &br, &bi);
    ar *= M_SQRT1_2; ai *= M_SQRT1_2; br *= M_SQRT1_2; bi *= M_SQRT1_2;   /* two paths, unit power */
    double xr = 0, xi = 0;
    if (i < tx->n) { xr += ar * tx->re[i] - ai * tx->im[i]; xi += ar * tx->im[i] + ai * tx->re[i]; }
    if (i >= d && i - d < tx->n) { xr += br * tx->re[i - d] - bi * tx->im[i - d]; xi += br * tx->im[i - d] + bi * tx->re[i - d]; }
    re[i] = xr; im[i] = xi;
  }
  free(tx->re); free(tx->im);
  tx->re = re; tx->im = im; tx->n = n;
}

/* ── the cases ─────────────────────────────────────────────────────────── */
typedef struct { const char *gear; bool beacon; double snr0, snr1; int reps; } Kind;
/* the SNR spans: from where nothing decodes to where everything does (the
 * gates' stream SNRs are at the top); the robust gears, whose edge is the
 * detector's own, three times as often */
static const Kind KINDS[] = {
  { "G0", false, -12, 4, 3 }, { "G1", false, -9, 7, 3 },  { "G2", false, 0, 16, 1 },  { "G3", false, 4, 20, 1 },
  { "G4", false, 8, 24, 1 },  { "G5", false, 12, 28, 1 }, { "G6", false, 16, 32, 1 }, { "G7", false, 20, 36, 1 },
  { "N1", false, -10, 6, 3 }, { "N2", false, 0, 16, 1 },  { "N3", false, 4, 20, 1 },
  { "G0", true, -12, 4, 3 },  { "G1", true, -9, 7, 3 },
  { "G1H", false, -5, 11, 2 },
};
#define NKIND (int)(sizeof KINDS / sizeof KINDS[0])
#define NSNR 9                          /* snr0 … snr1 in 2-dB steps */
static const double SLOTS[5] = { 600, 1150, 1500, 1700, 2250 };

typedef struct {
  int kind, snr_i, chan;
  double snr, cfo, carrier, t0, t1;   /* t0/t1: the burst in the stream (s) */
  unsigned seq;
  bool det, hdr, pay;
} Case;

static bool kind_narrow(int k) { return OHF_GEARS[ohf_gear_index(KINDS[k].gear)].narrow; }

/* ── the noise bench ─────────────────────────────────────────────────────── */
static int noise_bench(double secs, bool narrow_only, bool no_narrow) {
  OhfRxConfig cfg;
  ohf_rx_config_default(&cfg);
  cfg.fs_audio = FS12;
  cfg.wide = !narrow_only;
  cfg.narrow_slots = !no_narrow;
  OhfRx *rx = ohf_rx_new(&cfg);
  /* the first 30 s of audio unmeasured: FFTW plans its sizes once a helper
   * (~1-2 s of CPU), which would be most of a short run */
  size_t warm = (size_t)(30 * FS12), n = (size_t)(secs * FS12) + warm, chunk = 1200, fb = 0;
  float *x = malloc(sizeof(float) * chunk);
  double t0 = cpu_s(), w0 = t0;
  for (size_t i = 0; i < n; i += chunk) {
    if (i == warm) t0 = cpu_s();
    for (size_t k = 0; k < chunk; k++) x[k] = (float)(NOISE * gauss());
    OhfBurst *b;
    size_t nb = ohf_rx_push(rx, x, chunk, &b);
    fb += nb;
    ohf_bursts_free(b, nb);
  }
  double cpu = cpu_s() - t0;
  printf("noise: %.0f s at 12 kHz (%s): CPU %.2f s = %.2f %% of a core, %zu bursts framed (the 30 s before: %.2f s)\n",
         secs, narrow_only ? "narrow slots only" : no_narrow ? "wide only" : "wide + slots", cpu, 100 * cpu / secs, fb,
         t0 - w0);
  free(x);
  ohf_rx_free(rx);
  return 0;
}

int main(int argc, char **argv) {
  int reps = 2;
  const char *out = NULL, *only = NULL, *bursts = NULL;
  double noise = 0;
  bool narrow_only = false, no_narrow = false;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--seed") && i + 1 < argc) rs = strtoull(argv[++i], NULL, 0) * 0x9E3779B97F4A7C15ULL + 1;
    else if (!strcmp(argv[i], "--reps") && i + 1 < argc) reps = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
    else if (!strcmp(argv[i], "--bursts") && i + 1 < argc) bursts = argv[++i];
    else if (!strcmp(argv[i], "--only") && i + 1 < argc) only = argv[++i];
    else if (!strcmp(argv[i], "--noise") && i + 1 < argc) noise = atof(argv[++i]);
    else if (!strcmp(argv[i], "--narrow-only")) narrow_only = true;
    else if (!strcmp(argv[i], "--no-narrow")) no_narrow = true;
    else {
      fprintf(stderr, "usage: %s [--seed N] [--reps N] [--out FILE] [--bursts FILE] [--only wide|narrow]\n"
                      "       %s --noise SECONDS [--narrow-only | --no-narrow]\n", argv[0], argv[0]);
      return 2;
    }
  }
  if (noise > 0) return noise_bench(noise, narrow_only, no_narrow);

  /* the cases, shuffled */
  int nc = 0, cap = NKIND * NSNR * NCHAN * 3 * (reps > 0 ? reps : 1);
  Case *cs = calloc(cap, sizeof(Case));
  if (!cs) abort();
  for (int k = 0; k < NKIND; k++) {
    bool nar = kind_narrow(k);
    if (only && strcmp(only, nar ? "narrow" : "wide")) continue;
    for (int s = 0; s < NSNR; s++)
      for (int c = 0; c < NCHAN; c++)
        for (int r = 0; r < reps * KINDS[k].reps; r++) cs[nc++] = (Case){ .kind = k, .snr_i = s, .chan = c };
  }
  for (int i = nc - 1; i > 0; i--) { int j = (int)(rnd() * (i + 1)); Case t = cs[i]; cs[i] = cs[j]; cs[j] = t; }

  /* the stream */
  size_t sn = 0, scap = 1 << 20;
  float *st = malloc(sizeof(float) * scap);
  if (!st) abort();
#define PUT(v) do { if (sn == scap) { scap *= 2; st = realloc(st, sizeof(float) * scap); if (!st) abort(); } st[sn++] = (float)(v); } while (0)
  uint8_t payload[40];
  for (int i = 0; i < nc; i++) {
    Case *c = &cs[i];
    const Kind *k = &KINDS[c->kind];
    bool nar = kind_narrow(c->kind);
    int gap = (int)((1.5 + 1.5 * rnd()) * FS12);
    for (int g = 0; g < gap; g++) PUT(NOISE * gauss());
    c->snr = k->snr0 + c->snr_i * (k->snr1 - k->snr0) / (NSNR - 1);
    c->cfo = (2 * rnd() - 1) * (nar ? 108 : 225);
    c->carrier = nar ? SLOTS[(int)(rnd() * 5)] : 1500;
    c->seq = (unsigned)(k->beacon ? i & 0xFF : i & 0xFFF);   /* a beacon carries 8 bits of it */
    OhfTxBurst tx;
    bool ok;
    if (k->beacon) ok = ohf_tx_beacon(nar, "OK1HRA", "JO60", 30, 0x81, c->seq, &tx);
    else {
      for (int b = 0; b < 24; b++) payload[b] = (uint8_t)(rnd() * 256);
      ok = ohf_tx_burst(payload, 24, k->gear, "OK1HRA-7", c->seq, 0, &tx);
    }
    if (!ok) { fprintf(stderr, "tx %s failed\n", k->gear); return 1; }
    channel(&tx, &CHANS[c->chan]);
    /* 19.2 kHz baseband (unit RMS) → 12 kHz real at carrier + CFO, scaled to the SNR */
    OhfArena *a = ohf_arena_new();
    OhfCx x = { tx.re, tx.im, tx.n };
    OhfCx y = ohf_resample_fft_arbitrary(a, x, OHF_FS_BB, FS12);
    double bw = nar ? 500 : 2500, want = NOISE * NOISE * bw / (FS12 / 2) * pow(10, c->snr / 10), gain = sqrt(want / 0.5);
    double w = 2 * M_PI * (c->carrier + c->cfo) / FS12;
    c->t0 = sn / FS12;
    for (int j = 0; j < y.n; j++) PUT(gain * (y.re[j] * cos(w * j) - y.im[j] * sin(w * j)) + NOISE * gauss());
    c->t1 = sn / FS12;
    ohf_arena_free(a);
    ohf_tx_free(&tx);
  }
  for (int g = 0; g < (int)(4 * FS12); g++) PUT(NOISE * gauss());

  /* the receiver, as the helper runs it */
  OhfRxConfig cfg;
  ohf_rx_config_default(&cfg);
  cfg.fs_audio = FS12;
  OhfRx *rx = ohf_rx_new(&cfg);
  size_t chunk = 1200, nfalse = 0, nfalse_hdr = 0;
  FILE *bf = bursts ? fopen(bursts, "w") : NULL;
  if (bursts && !bf) { perror(bursts); return 1; }
  double t0 = cpu_s();
  for (size_t i = 0; i < sn; i += chunk) {
    OhfBurst *b;
    size_t nb = ohf_rx_push(rx, st + i, sn - i < chunk ? sn - i : chunk, &b);
    for (size_t q = 0; q < nb; q++) {
      const OhfBurst *x = &b[q];
      if (bf)
        fprintf(bf, "%.6f\t%.1f\t%.6f\t%.6f\t%.6f\t%d\t%d\t%s\t%u\n", x->t, x->carrier_hz, x->cfo_hz, x->snr_db, x->evm_db,
                x->header_ok, x->payload_ok, x->header_ok ? x->header.gear : "-", x->header_ok ? x->header.seq : 0);
      /* a header names its burst; else the time and the frequency heard
       * (a narrow burst a slot's CFO away is framed by the next slot) */
      Case *hit = NULL;
      double hz = x->carrier_hz + (isfinite(x->cfo_hz) ? x->cfo_hz : 0);
      for (int j = 0; j < nc && !hit; j++) {
        Case *c = &cs[j];
        if (x->t < c->t0 - 1.0 || x->t > c->t1) continue;
        if (x->header_ok) {
          const Kind *k = &KINDS[c->kind];
          if (!strcmp(x->header.gear, k->gear) && x->header.seq == c->seq && x->header.is_beacon == k->beacon) hit = c;
        } else if (fabs(hz - (c->carrier + c->cfo)) < 40 || fabs(x->carrier_hz - c->carrier) < 1) hit = c;
      }
      if (!hit) { nfalse++; if (x->header_ok) nfalse_hdr++; continue; }
      hit->det = true;
      if (x->header_ok) hit->hdr = true;
      if (x->payload_ok) hit->pay = true;
    }
    ohf_bursts_free(b, nb);
  }
  double cpu = cpu_s() - t0;
  ohf_rx_free(rx);
  if (bf) fclose(bf);

  /* the table: a kind a row, framed / header / payload by SNR step */
  printf("%-10s", "kind");
  for (int s = 0; s < NSNR; s++) printf("  step%-9d", s);
  printf("\n");
  int tot[3] = { 0 }, all = 0;
  for (int k = 0; k < NKIND; k++) {
    int n[NSNR] = { 0 }, d[NSNR] = { 0 }, h[NSNR] = { 0 }, p[NSNR] = { 0 };
    bool any = false;
    for (int i = 0; i < nc; i++) {
      if (cs[i].kind != k) continue;
      any = true;
      int s = cs[i].snr_i;
      n[s]++; d[s] += cs[i].det; h[s] += cs[i].hdr; p[s] += cs[i].pay;
    }
    if (!any) continue;
    printf("%s%-8s", KINDS[k].beacon ? "b" : " ", KINDS[k].gear);
    for (int s = 0; s < NSNR; s++) {
      double snr = KINDS[k].snr0 + s * (KINDS[k].snr1 - KINDS[k].snr0) / (NSNR - 1);
      printf(" %+3.0f:%2d/%2d/%2d", snr, d[s], h[s], p[s]);
      tot[0] += d[s]; tot[1] += h[s]; tot[2] += p[s]; all += n[s];
    }
    printf("\n");
  }
  printf("(each cell: SNR dB: framed/header/payload of %d channels × %d reps, the robust gears × 3)\n", NCHAN, reps);
  printf("total %d bursts: framed %d, header %d, payload %d; false framed %zu (with a header %zu)\n", all, tot[0], tot[1],
         tot[2], nfalse, nfalse_hdr);
  printf("stream %.1f s, receiver CPU %.2f s = %.2f %% of a core\n", sn / FS12, cpu, 100 * cpu / (sn / FS12));
  if (out) {
    FILE *f = fopen(out, "w");
    if (!f) { perror(out); return 1; }
    for (int i = 0; i < nc; i++) {
      const Case *c = &cs[i];
      fprintf(f, "%d\t%s%s\t%s\t%.1f\t%.1f\t%.0f\t%.2f\t%d\t%d\t%d\n", i, KINDS[c->kind].beacon ? "b" : "", KINDS[c->kind].gear,
              CHANS[c->chan].name, c->snr, c->cfo, c->carrier, c->t0, c->det, c->hdr, c->pay);
    }
    fclose(f);
  }
  free(cs);
  free(st);
  return 0;
}
