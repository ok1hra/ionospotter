/* ohf_ref.c — ionospotter-ohf-ref: the C port against open-hf-2800's own
 * modem, libohf.
 *
 * libohf is upstream's C ABI SDK (Jason Milldrum NT7S, MIT): the Rust stack
 * of ohf-modemd behind a C header. Here it is a reference only (Dan,
 * 2026-12-18: "libohf jen jako referenci"): opened with dlopen at run time,
 * never linked, never shipped — the station's decoder stays src/ohf/. Its
 * ABI-1 types are declared below from the SDK's include/ohf.h (MIT), so the
 * build needs nothing of it.
 *
 *   ionospotter-ohf-ref [LIBOHF.so] [--part 1|2|3] [--reps N] [--seed N] [--verbose]
 *   (--part: one of the three below — the gate runs them beside each other)
 *
 * The library: the argument, else SKIM_LIBOHF, else
 * /var/tmp/skimmer-iq/libohf/0.7.1-beta.2/lib/libohf.so (tools/fetch-libohf.sh
 * puts upstream's SDK there, its sha256 checked). None: exit 77, the gate
 * `ohf-ref` skips. An ABI other than 1: exit 1.
 *
 * 1. libohf → ours: every gear (G0…G7, N1…N3, v0.6.1's N0 N1H N2H N4 N5, v0.7.0's G1H; a narrow one on each slot,
 *    600 1150 1500 1700 2250 Hz) at two payload sizes and both beacons —
 *    libohf's 48 kHz audio brought to 12 kHz (the helper's rate) and through
 *    our streaming receiver, as ionospotter-ohfd runs it: the header (gear,
 *    sender, seq), the payload byte for byte, a beacon's grid, power and caps.
 * 2. ours → libohf: the same from ohf_tx at 48 kHz into
 *    ohf_phy_decode_audio_f32.
 * 3. One noisy 12 kHz stream (our transmitter, AWGN at a known SNR — a wide
 *    burst's in 2.5 kHz, a narrow one's in its 500 Hz, as ionospotter-ohf-sens
 *    —, a CFO within ±60 Hz) to both: ours streaming, libohf a burst at a
 *    time given its carrier. What each decoded, and how far its SNR and CFO
 *    lie from the truth and from each other. The gate holds 1 and 2 whole and
 *    the two SNR readings within 1 dB of each other (v0.5.4's narrow debias:
 *    before it ours read a narrow burst ~2 dB high); the counts are printed.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * The ABI-1 declarations: open-hf-2800 (C) Jason Milldrum NT7S, MIT
 * (src/ohf/LICENSE).
 */
#include "ohf_rx.h"
#include "ohf_tx.h"
#include "ohf_demod.h"

#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── libohf's ABI 1 (include/ohf.h: the 0.5.4-beta.1 … 0.7.1-beta.2 SDK alike — 0.6.1 added gears 11..15, 0.7.0 16) ── */
#define LIBOHF_ABI 1u
enum { OHF_MODE_AUTO = 0, OHF_MODE_WIDE = 1, OHF_MODE_NARROW = 2 };
typedef struct ohf_phy ohf_phy_t;
typedef struct {
  float   *audio;
  size_t   audio_len;
  uint32_t sample_rate_hz;
  double   duration_sec;
} ohf_tx_burst_t;
typedef struct {
  int32_t  detected, header_ok, payload_ok, is_beacon, narrow_mode, harq_combined;
  int32_t  gear_id;                     /* 0..7 = G0..G7, 8..10 = N1..N3, 11..15 = N0 N1H N2H N4 N5, 16 = G1H, -1 none */
  uint16_t seq_num;
  uint8_t  rv, next_rv_needed;
  double   snr_db, evm_db, cfo_hz, sro_ppm, carrier_hz, delay_spread_ms, doppler_coherence;
  char     src_callsign[16];
  char     beacon_grid[12];
  uint8_t  beacon_pwr_dbm, beacon_caps;
  uint8_t *payload;
  size_t   payload_len;
} ohf_rx_result_t;

static struct {
  uint32_t (*abi_version)(void);
  const char *(*version_string)(void);
  const char *(*simd_backend)(void);
  const char *(*last_error)(void);
  ohf_phy_t *(*phy_new)(size_t);
  void (*phy_free)(ohf_phy_t *);
  int32_t (*phy_clear_harq)(ohf_phy_t *);
  int32_t (*phy_encode_burst)(const ohf_phy_t *, const uint8_t *, size_t, int32_t, const char *, uint16_t, uint8_t,
                              double, double, ohf_tx_burst_t *);
  int32_t (*phy_encode_beacon)(const ohf_phy_t *, const char *, const char *, uint8_t, uint8_t, uint16_t, int32_t,
                               double, double, ohf_tx_burst_t *);
  void (*tx_burst_free)(ohf_tx_burst_t *);
  int32_t (*phy_decode_audio_f32)(ohf_phy_t *, const float *, size_t, double, double, int32_t, double, size_t,
                                  ohf_rx_result_t *);
  void (*rx_result_free)(ohf_rx_result_t *);
} L;

static bool load(const char *path) {
  void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!h) return false;
#define SYM(f, n) if (!(*(void **)&L.f = dlsym(h, n))) { fprintf(stderr, "libohf: no %s\n", n); exit(1); }
  SYM(abi_version, "ohf_abi_version") SYM(version_string, "ohf_version_string") SYM(simd_backend, "ohf_simd_backend")
  SYM(last_error, "ohf_last_error") SYM(phy_new, "ohf_phy_new") SYM(phy_free, "ohf_phy_free")
  SYM(phy_clear_harq, "ohf_phy_clear_harq") SYM(phy_encode_burst, "ohf_phy_encode_burst")
  SYM(phy_encode_beacon, "ohf_phy_encode_beacon") SYM(tx_burst_free, "ohf_tx_burst_free")
  SYM(phy_decode_audio_f32, "ohf_phy_decode_audio_f32") SYM(rx_result_free, "ohf_rx_result_free")
#undef SYM
  return true;
}
static const char *lerr(void) { const char *e = L.last_error(); return e ? e : "?"; }

/* ── the bench's own bits ───────────────────────────────────────────────── */
#define FS12  12000.0
#define FS48  48000.0
#define NOISE 0.01

static uint64_t rs = 0x2800;
static double rnd(void) {
  rs ^= rs >> 12; rs ^= rs << 25; rs ^= rs >> 27;
  return (double)((rs * 2685821657736338717ULL) >> 11) / 9007199254740992.0;
}
static double gauss(void) { double u = 0; while (u == 0) u = rnd(); return sqrt(-2 * log(u)) * cos(2 * M_PI * rnd()); }

static int fails = 0, checks = 0;
static bool verbose = false;
static void check(bool ok, const char *fmt, const char *what, const char *detail) {
  checks++;
  if (!ok) { fails++; printf("FAIL "); printf(fmt, what); printf(" %s\n", detail ? detail : ""); }
  else if (verbose) { printf("  ok "); printf(fmt, what); printf("\n"); }
}

static const char *GEARS[] = { "G0", "G1", "G2", "G3", "G4", "G5", "G6", "G7", "N1", "N2", "N3", "N0", "N1H", "N2H", "N4", "N5", "G1H" };
#define NGEARS 17
static int gear_id(const char *g) { for (int i = 0; i < NGEARS; i++) if (!strcmp(GEARS[i], g)) return i; return -1; }
static bool gear_narrow(const char *g) { return OHF_GEARS[ohf_gear_index(g)].narrow; }
static const double SLOTS[5] = { 600, 1150, 1500, 1700, 2250 };

/* a growing float stream */
typedef struct { float *x; size_t n, cap; } Stream;
static void put(Stream *s, double v) {
  if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 1 << 20; s->x = realloc(s->x, sizeof(float) * s->cap); if (!s->x) abort(); }
  s->x[s->n++] = (float)v;
}

/* real 48 kHz audio → real 12 kHz (the burst is far under 6 kHz) */
static double *to12(const float *x, size_t n, size_t *out_n) {
  OhfArena *a = ohf_arena_new();
  OhfCx c = ohf_cx(a, (int)n);
  for (size_t i = 0; i < n; i++) c.re[i] = x[i];
  OhfCx y = ohf_resample_fft_arbitrary(a, c, FS48, FS12);
  double *r = malloc(sizeof(double) * y.n);
  for (int i = 0; i < y.n; i++) r[i] = y.re[i];
  *out_n = y.n;
  ohf_arena_free(a);
  return r;
}

/* ── the cases of 1 and 2 ───────────────────────────────────────────────── */
typedef struct {
  const char *gear;                     /* NULL = a beacon */
  bool narrow;                          /* the beacon's width */
  double carrier;
  size_t len;
  uint8_t payload[400];
  unsigned seq;
  char grid[8];
  int pwr, caps;
  double t0, t1;
  bool hdr, pay;                        /* ours, in 1 */
} Clean;

static int clean_cases(Clean *cs) {
  int n = 0;
  unsigned seq = 100;
  for (int g = 0; g < NGEARS; g++) {
    bool nar = gear_narrow(GEARS[g]);
    for (int sz = 0; sz < 2; sz++)
      for (int s = 0; s < (nar ? 5 : 1); s++) {
        Clean *c = &cs[n++];
        memset(c, 0, sizeof *c);
        c->gear = GEARS[g];
        c->carrier = nar ? SLOTS[s] : 1500;
        c->len = sz ? (nar ? 120 : 360) : 24;
        for (size_t i = 0; i < c->len; i++) c->payload[i] = (uint8_t)(rnd() * 256);
        c->seq = seq++;
      }
  }
  for (int b = 0; b < 6; b++) {             /* beacons: wide at 1500, narrow on each slot */
    Clean *c = &cs[n++];
    memset(c, 0, sizeof *c);
    c->narrow = b > 0;
    c->carrier = b ? SLOTS[b - 1] : 1500;
    c->seq = 200 + b;
    snprintf(c->grid, sizeof c->grid, "%s", (b & 1) ? "JO60" : "DN31");
    c->pwr = 10 + 7 * b;
    c->caps = (0x81 >> b) | 1;
  }
  return n;
}
static const char *CALL = "NT7S-1";

static void libohf_to_ours(ohf_phy_t *phy, Clean *cs, int nc) {
  Stream st = { 0 };
  for (int g = 0; g < (int)(1.0 * FS12); g++) put(&st, NOISE * 0.01 * gauss());
  for (int i = 0; i < nc; i++) {
    Clean *c = &cs[i];
    ohf_tx_burst_t tb;
    int32_t r = c->gear
      ? L.phy_encode_burst(phy, c->payload, c->len, gear_id(c->gear), CALL, (uint16_t)c->seq, 0, c->carrier, 0, &tb)
      : L.phy_encode_beacon(phy, CALL, c->grid, (uint8_t)c->pwr, (uint8_t)c->caps, (uint16_t)c->seq, c->narrow, c->carrier, 0, &tb);
    if (r) { printf("FAIL libohf encode %s: %s\n", c->gear ? c->gear : "beacon", lerr()); fails++; continue; }
    size_t m;
    double *y = to12(tb.audio, tb.audio_len, &m);
    c->t0 = st.n / FS12;
    for (size_t j = 0; j < m; j++) put(&st, 0.25 * y[j] + NOISE * 0.01 * gauss());   /* ~+40 dB */
    c->t1 = st.n / FS12;
    for (int g = 0; g < (int)(1.5 * FS12); g++) put(&st, NOISE * 0.01 * gauss());
    free(y);
    L.tx_burst_free(&tb);
  }
  for (int g = 0; g < (int)(3 * FS12); g++) put(&st, NOISE * 0.01 * gauss());

  OhfRxConfig cfg;
  ohf_rx_config_default(&cfg);
  cfg.fs_audio = FS12;
  OhfRx *rx = ohf_rx_new(&cfg);
  for (size_t i = 0; i < st.n; i += 1200) {
    OhfBurst *b;
    size_t nb = ohf_rx_push(rx, st.x + i, st.n - i < 1200 ? st.n - i : 1200, &b);
    for (size_t q = 0; q < nb; q++) {
      const OhfBurst *x = &b[q];
      if (!x->header_ok) continue;
      for (int j = 0; j < nc; j++) {
        Clean *c = &cs[j];
        if (x->t < c->t0 - 1.0 || x->t > c->t1 || x->header.seq != (c->gear ? c->seq : (c->seq & 0xFF))) continue;
        if (x->header.is_beacon != !c->gear) continue;
        char what[96], d[160];
        snprintf(what, sizeof what, "%s %s @%.0f Hz", c->gear ? c->gear : (c->narrow ? "beacon narrow" : "beacon wide"),
                 c->gear ? (c->len > 24 ? "long" : "short") : "", c->carrier);
        c->hdr = true;
        snprintf(d, sizeof d, "(%s %s seq %u)", x->header.gear, x->header.callsign, x->header.seq);
        check(!strcmp(x->header.callsign, CALL) && (!c->gear || !strcmp(x->header.gear, c->gear)), "libohf → ours %s: the header",
              what, d);
        if (c->gear) {
          c->pay = x->payload_ok && x->payload_n == c->len && !memcmp(x->payload, c->payload, c->len);
          snprintf(d, sizeof d, "(payload_ok %d, %zu B)", x->payload_ok, x->payload_n);
          check(c->pay, "libohf → ours %s: the payload byte for byte", what, d);
        } else {
          c->pay = true;
          snprintf(d, sizeof d, "(%s %d dBm caps %u)", x->header.grid, x->header.pwr_dbm, x->header.caps);
          check(!strcmp(x->header.grid, c->grid) && x->header.pwr_dbm == c->pwr && (int)x->header.caps == c->caps,
                "libohf → ours %s: grid, power, caps", what, d);
        }
        break;
      }
    }
    ohf_bursts_free(b, nb);
  }
  ohf_rx_free(rx);
  free(st.x);
  int got = 0;
  for (int i = 0; i < nc; i++) {
    if (cs[i].hdr && cs[i].pay) got++;
    else if (!cs[i].hdr) {
      char what[64];
      snprintf(what, sizeof what, "%s @%.0f Hz seq %u", cs[i].gear ? cs[i].gear : "beacon", cs[i].carrier, cs[i].seq);
      check(false, "libohf → ours %s: heard", what, "(no header)");
    }
  }
  printf("1. libohf → ours (48 kHz → 12 kHz, streaming): %d of %d bursts whole\n", got, nc);
}

static void ours_to_libohf(ohf_phy_t *phy, Clean *cs, int nc) {
  int got = 0;
  for (int i = 0; i < nc; i++) {
    Clean *c = &cs[i];
    OhfTxBurst tx;
    bool ok = c->gear ? ohf_tx_burst(c->payload, c->len, c->gear, CALL, c->seq, 0, &tx)
                      : ohf_tx_beacon(c->narrow, CALL, c->grid, c->pwr, (unsigned)c->caps, c->seq, &tx);
    if (!ok) { printf("FAIL ohf_tx %s\n", c->gear ? c->gear : "beacon"); fails++; continue; }
    size_t n;
    float *a = ohf_tx_audio(&tx, FS48, c->carrier, -1.5, &n);
    size_t pad = (size_t)(0.3 * FS48), m = n + 2 * pad;
    float *x = malloc(sizeof(float) * m);
    for (size_t j = 0; j < m; j++) x[j] = (float)(NOISE * 0.03 * gauss() + (j >= pad && j < pad + n ? a[j - pad] : 0));
    bool nar = c->gear ? gear_narrow(c->gear) : c->narrow;
    L.phy_clear_harq(phy);
    ohf_rx_result_t r;
    memset(&r, 0, sizeof r);
    int32_t st = L.phy_decode_audio_f32(phy, x, m, FS48, c->carrier, nar ? OHF_MODE_NARROW : OHF_MODE_WIDE, 0, 0, &r);
    char what[96], d[200];
    snprintf(what, sizeof what, "%s %s @%.0f Hz", c->gear ? c->gear : (c->narrow ? "beacon narrow" : "beacon wide"),
             c->gear ? (c->len > 24 ? "long" : "short") : "", c->carrier);
    snprintf(d, sizeof d, "(status %d %s, det %d hdr %d pay %d, gear %d, %s seq %u, %zu B)", st, st ? lerr() : "",
             r.detected, r.header_ok, r.payload_ok, r.gear_id, r.src_callsign, r.seq_num, r.payload_len);
    bool whole;
    if (c->gear)
      whole = !st && r.header_ok && r.payload_ok && r.gear_id == gear_id(c->gear) && !strcmp(r.src_callsign, CALL) &&
              r.seq_num == c->seq && r.payload_len == c->len && !memcmp(r.payload, c->payload, c->len);
    else
      whole = !st && r.header_ok && r.is_beacon && !strcmp(r.src_callsign, CALL) && !strcmp(r.beacon_grid, c->grid) &&
              r.beacon_pwr_dbm == c->pwr && r.beacon_caps == c->caps;
    check(whole, "ours → libohf %s: decoded whole", what, d);
    if (whole) got++;
    L.rx_result_free(&r);
    free(x);
    free(a);
    ohf_tx_free(&tx);
  }
  printf("2. ours → libohf (48 kHz, a burst at a time): %d of %d bursts whole\n", got, nc);
}

/* ── 3: the same noisy bursts to both ───────────────────────────────────── */
typedef struct { const char *gear; double snr[4]; } Kind;
static const Kind KINDS[] = {
  { "G0", { -6, -2, 2, 10 } }, { "G1", { -4, 0, 4, 12 } }, { "G2", { 4, 8, 12, 20 } },  { "G3", { 8, 12, 16, 24 } },
  { "G4", { 12, 16, 20, 28 } }, { "G5", { 16, 20, 24, 30 } }, { "G6", { 20, 24, 28, 34 } }, { "G7", { 24, 28, 32, 38 } },
  { "N1", { -4, 0, 4, 12 } }, { "N2", { 4, 8, 12, 20 } }, { "N3", { 8, 12, 16, 24 } },
  { "N0", { -6, -2, 2, 10 } }, { "N1H", { 0, 4, 8, 16 } }, { "N2H", { 6, 10, 14, 22 } }, { "N4", { 10, 14, 18, 26 } },
  { "N5", { 16, 20, 24, 32 } }, { "G1H", { -1, 3, 7, 15 } },
};
#define NKIND (int)(sizeof KINDS / sizeof KINDS[0])
typedef struct {
  int k, s;
  double snr, cfo, carrier, t0, t1;
  unsigned seq;
  uint8_t payload[24];
  bool ours, lib;
  double o_snr, o_cfo, l_snr, l_cfo;
} Noisy;

static int noisy(ohf_phy_t *phy, int reps) {
  int nc = NKIND * 4 * reps;
  Noisy *cs = calloc(nc, sizeof(Noisy));
  int i = 0;
  for (int k = 0; k < NKIND; k++)
    for (int s = 0; s < 4; s++)
      for (int r = 0; r < reps; r++) cs[i++] = (Noisy){ .k = k, .s = s };
  for (int j = nc - 1; j > 0; j--) { int q = (int)(rnd() * (j + 1)); Noisy t = cs[j]; cs[j] = cs[q]; cs[q] = t; }

  Stream st = { 0 };
  for (int g = 0; g < (int)(1.0 * FS12); g++) put(&st, NOISE * gauss());
  for (i = 0; i < nc; i++) {
    Noisy *c = &cs[i];
    const char *gear = KINDS[c->k].gear;
    bool nar = gear_narrow(gear);
    c->snr = KINDS[c->k].snr[c->s];
    c->cfo = (2 * rnd() - 1) * 60;
    c->carrier = nar ? SLOTS[(int)(rnd() * 5)] : 1500;
    c->seq = 1000 + i;
    for (int b = 0; b < 24; b++) c->payload[b] = (uint8_t)(rnd() * 256);
    OhfTxBurst tx;
    if (!ohf_tx_burst(c->payload, 24, gear, CALL, c->seq, 0, &tx)) { printf("FAIL ohf_tx %s\n", gear); return 1; }
    OhfArena *a = ohf_arena_new();
    OhfCx x = { tx.re, tx.im, tx.n };
    OhfCx y = ohf_resample_fft_arbitrary(a, x, OHF_FS_BB, FS12);
    double bw = nar ? 500 : 2500, want = NOISE * NOISE * bw / (FS12 / 2) * pow(10, c->snr / 10), gain = sqrt(want / 0.5);
    double w = 2 * M_PI * (c->carrier + c->cfo) / FS12;
    c->t0 = st.n / FS12;
    for (int j = 0; j < y.n; j++) put(&st, gain * (y.re[j] * cos(w * j) - y.im[j] * sin(w * j)) + NOISE * gauss());
    c->t1 = st.n / FS12;
    for (int g = 0; g < (int)((1.5 + rnd()) * FS12); g++) put(&st, NOISE * gauss());
    ohf_arena_free(a);
    ohf_tx_free(&tx);
  }
  for (int g = 0; g < (int)(3 * FS12); g++) put(&st, NOISE * gauss());

  /* ours: the stream through the receiver, as the helper */
  OhfRxConfig cfg;
  ohf_rx_config_default(&cfg);
  cfg.fs_audio = FS12;
  OhfRx *rx = ohf_rx_new(&cfg);
  for (size_t p = 0; p < st.n; p += 1200) {
    OhfBurst *b;
    size_t nb = ohf_rx_push(rx, st.x + p, st.n - p < 1200 ? st.n - p : 1200, &b);
    for (size_t q = 0; q < nb; q++) {
      const OhfBurst *x = &b[q];
      if (!x->payload_ok) continue;
      for (int j = 0; j < nc; j++) {
        Noisy *c = &cs[j];
        if (x->t < c->t0 - 1.0 || x->t > c->t1 || x->header.seq != c->seq) continue;
        if (x->payload_n == 24 && !memcmp(x->payload, c->payload, 24)) {
          c->ours = true;
          c->o_snr = x->snr_db;
          c->o_cfo = x->carrier_hz + x->cfo_hz - c->carrier;
        }
        break;
      }
    }
    ohf_bursts_free(b, nb);
  }
  ohf_rx_free(rx);

  /* libohf: each burst's stretch of the same samples, its carrier given */
  for (i = 0; i < nc; i++) {
    Noisy *c = &cs[i];
    size_t a = (size_t)fmax(0, (c->t0 - 0.5) * FS12), e = (size_t)fmin(st.n, (c->t1 + 0.5) * FS12);
    bool nar = gear_narrow(KINDS[c->k].gear);
    L.phy_clear_harq(phy);
    ohf_rx_result_t r;
    memset(&r, 0, sizeof r);
    int32_t s = L.phy_decode_audio_f32(phy, st.x + a, e - a, FS12, c->carrier, nar ? OHF_MODE_NARROW : OHF_MODE_WIDE, 0, 0, &r);
    if (s) { printf("FAIL libohf decode at 12 kHz: %s\n", lerr()); fails++; free(cs); free(st.x); return 1; }
    if (r.payload_ok && r.seq_num == c->seq && r.payload_len == 24 && !memcmp(r.payload, c->payload, 24)) {
      c->lib = true;
      c->l_snr = r.snr_db;
      c->l_cfo = r.carrier_hz + r.cfo_hz - c->carrier;
    }
    L.rx_result_free(&r);
  }
  free(st.x);

  printf("3. the same noisy 12 kHz bursts (%d a cell, CFO ±60 Hz): decoded ours / libohf; SNR read − truth ours / libohf;\n"
         "   |CFO error| ours / libohf\n", reps);
  printf("   gear   SNR  ours lib   ΔSNR ours  lib  (both)  |ΔCFO| ours  lib\n");
  int tot_o = 0, tot_l = 0;
  for (int k = 0; k < NKIND; k++) {
    double d[64];                       /* |ours − libohf| of the bursts both decoded */
    int nd = 0;
    for (int s = 0; s < 4; s++) {
      int no = 0, nl = 0, b = 0;
      double cso = 0, csl = 0, cco = 0, ccl = 0;
      for (i = 0; i < nc; i++) {
        Noisy *c = &cs[i];
        if (c->k != k || c->s != s) continue;
        no += c->ours; nl += c->lib;
        if (c->ours && c->lib) {
          b++;
          cso += c->o_snr - c->snr; csl += c->l_snr - c->snr;
          if (nd < 64) d[nd++] = fabs(c->o_snr - c->l_snr);
          cco += fabs(c->o_cfo - c->cfo); ccl += fabs(c->l_cfo - c->cfo);
        }
      }
      tot_o += no; tot_l += nl;
      if (b) {
        printf("   %-4s %5.0f  %3d %3d   %+6.2f %+6.2f  (%2d)   %6.2f %6.2f\n", KINDS[k].gear, KINDS[k].snr[s], no, nl,
               cso / b, csl / b, b, cco / b, ccl / b);
      } else
        printf("   %-4s %5.0f  %3d %3d   (none decoded by both)\n", KINDS[k].gear, KINDS[k].snr[s], no, nl);
    }
    char what[32], det[64];
    snprintf(what, sizeof what, "%s", KINDS[k].gear);
    /* the gate: the median burst — v0.7.1's receiver estimates a wide burst's
     * channel another way, so single bursts read a few dB apart (0.6.1: every one alike),
     * on G6 and G7 most of them */
    const double lim = !strcmp(KINDS[k].gear, "G6") || !strcmp(KINDS[k].gear, "G7") ? 2.5 : 1.0;
    for (int a = 1; a < nd; a++) for (int b = a; b > 0 && d[b] < d[b - 1]; b--) { double t = d[b]; d[b] = d[b - 1]; d[b - 1] = t; }
    const double med = nd ? d[nd / 2] : 0;
    snprintf(det, sizeof det, "(%.2f dB apart)", med);
    check(med <= lim, "3. %s: ours and libohf read the same SNR (the median burst within 1 dB, G6 and G7 2.5)", what, det);
  }
  printf("   decoded in all: ours %d, libohf %d of %d\n", tot_o, tot_l, nc);
  free(cs);
  return 0;
}

int main(int argc, char **argv) {
  const char *path = NULL;
  int reps = 6, part = 0;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--reps") && i + 1 < argc) reps = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--part") && i + 1 < argc) part = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--seed") && i + 1 < argc) rs = strtoull(argv[++i], NULL, 0) * 0x9E3779B97F4A7C15ULL + 1;
    else if (!strcmp(argv[i], "--verbose")) verbose = true;
    else if (argv[i][0] != '-' && !path) path = argv[i];
    else { fprintf(stderr, "usage: %s [LIBOHF.so] [--part 1|2|3] [--reps N] [--seed N] [--verbose]\n", argv[0]); return 2; }
  }
  if (!path) path = getenv("SKIM_LIBOHF");
  if (!path || !*path) path = "/var/tmp/skimmer-iq/libohf/0.7.1-beta.2/lib/libohf.so";
  if (!load(path)) {
    printf("no libohf at %s (%s): skipped — tools/fetch-libohf.sh fetches upstream's SDK\n", path, dlerror());
    return 77;
  }
  if (L.abi_version() != LIBOHF_ABI) {
    printf("FAIL libohf ABI %u, this bench knows %u\n", L.abi_version(), LIBOHF_ABI);
    return 1;
  }
  printf("libohf %s (ABI %u, %s) at %s; ours follows %.7s\n", L.version_string(), L.abi_version(), L.simd_backend(), path,
         OHF_UPSTREAM_COMMIT);
  ohf_phy_t *phy = L.phy_new(0);
  if (!phy) { printf("FAIL ohf_phy_new: %s\n", lerr()); return 1; }

  static Clean cs[128];
  int nc = clean_cases(cs);
  if (!part || part == 1) libohf_to_ours(phy, cs, nc);
  if (!part || part == 2) ours_to_libohf(phy, cs, nc);
  if ((!part || part == 3) && reps > 0) noisy(phy, reps);
  L.phy_free(phy);
  printf("%d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
