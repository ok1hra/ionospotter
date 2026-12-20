/* ohfd_test.c — the gate for OHFD (ohf_deep.c), open-hf-2800 v0.6.0's
 * Deep-SNR beacons: upstream's C99 reference encoder's eight vectors
 * (native/crates/ohf-phy/c_ref/ohf_deep_c_test.c, one a schema) symbol for
 * symbol, its own decode tests (deep_snr.rs's tests: an async baseband frame
 * with CFO and drift, 48 kHz audio, the drifting CW birdies, the streaming
 * decimator, the hum sideband's duplicate), and ours: every tier through AWGN
 * near its edge, noise alone, two frames at once (SIC), the scanner on a
 * 12 kHz stream (what ionospotter-ohfd runs) with its dedup.
 *
 *   ionospotter-ohfd-test            the gate
 *   ionospotter-ohfd-test --sweep    decode rate against SNR, each tier (a bench)
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "ohf_deep.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int pass, fail;
static void check(int ok, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  if (ok) pass++;
  else {
    fail++;
    printf("FAIL ");
    vprintf(fmt, ap);
    printf("\n");
  }
  va_end(ap);
}

static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }

/* xorshift64 + Box-Muller */
static uint64_t rng = 0x9E3779B97F4A7C15ull;
static double urand(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (double)(rng >> 11) / (double)(1ull << 53); }
static void gauss2(double *a, double *b) {
  double u1 = urand();
  if (u1 < 1e-12) u1 = 1e-12;
  const double u2 = urand(), g = sqrt(-2.0 * log(u1));
  *a = g * cos(2 * M_PI * u2);
  *b = g * sin(2 * M_PI * u2);
}

typedef struct {
  const char *call, *suffix, *grid;
  int ssid, power, seq, schema;
  unsigned long long p38;
  OhfdTier tier;
  const char *syms;
} Vec;

#define NA 127
static const Vec VECS[8] = {
  { "NT7S", "", "CN85kc", 0, 10, 3, 0, 0x0ADA65E2EAull, OHFD_T30,
    "0153624115454637611267535327226441456315730353577271011015362457303747754612277026411020171556317344714207661101536246202135572020577214537147272362731103223223175060153624" },
  { "VK2FABC", "", "QF56od", 11, -10, 7, 1, 0x17B3831B8Dull, OHFD_T60,
    "0164352455305024256236614631666026172352444164371073575016435262477107576313612723774752207515521403124373025601643521027644277456764525146326020330714216465402604540164352" },
  { "4U1UN", "", "", 13, NA, 0, 2, 0x2021BB11C5ull, OHFD_T120,
    "1325604070042345254205756345000341577607425707561532260132560452330375316703543462772027163305205461304551324513256042455764042011261021346365545374156753550644701261325604" },
  { "W0/AA0NT", "", "DM79lv", 7, -30, 2, 3, 0x03203FC02Aull, OHFD_T30,
    "0153624222133025624474020364364145120462546404455521557015362410465647500731054716241253106543663560104105476701536247650315467625352745154741047046516557072253712040153624" },
  { "DL0NGCAT", "", "JO62qm", 15, 60, 5, 4, 0x17DD102247ull, OHFD_T60,
    "0164352455550303653113477742736547011372340613526543353016435215017415724530546454236277155656170635057575616001643523441652533022721562177060226764766263160501726010164352" },
  { "VP2E/W1A", "B/P", "FK88lf", 15, 37, 1, 5, 0x1252105234ull, OHFD_T120,
    "1325604133534103006333121062010733740706276450211462534132560476477534024022124252601135416506242130564616175713256043556353437644624420466135663210370273146442450141325604" },
  { "GB100BBC", "", "IO91wm", 9, 23, 4, 6, 0x269FB529E7ull, OHFD_T30,
    "0153624450032241725521566120606330325474673672516672320015362402176605705454732405652315146676137322356416615201536244732576702267564633447154212467654373631623473750153624" },
  { "K1ABC/P", "", "FN42gv", 1, 0, 6, 7, 0x2A55AA1234ull, OHFD_T60,
    "0164352033507663437610376062716672020364236056327257522016435274463043353756712411343756402762573627637437747401643520302611200100204711353405714775445150757462637100164352" },
};

static OhfdFrame vec_frame(const Vec *v) {
  OhfdFrame f;
  memset(&f, 0, sizeof f);
  snprintf(f.call, sizeof f.call, "%s", v->call);
  snprintf(f.suffix, sizeof f.suffix, "%s", v->suffix);
  snprintf(f.grid, sizeof f.grid, "%s", v->grid);
  f.ssid = (uint8_t)v->ssid;
  f.has_power = v->power != NA;
  f.power_dbm = (int8_t)(v->power != NA ? v->power : 0);
  f.seq = (uint8_t)v->seq;
  f.schema = (uint8_t)v->schema;
  f.p38 = v->p38;
  return f;
}

static int same_frame(const OhfdFrame *a, const OhfdFrame *b) {
  return !strcmp(a->call, b->call) && !strcmp(a->suffix, b->suffix) && a->ssid == b->ssid && !strcasecmp(a->grid, b->grid) &&
         a->has_power == b->has_power && (!a->has_power || a->power_dbm == b->power_dbm) && a->seq == b->seq &&
         a->schema == b->schema && a->p38 == b->p38;
}

static void t_vectors(void) {
  for (int i = 0; i < 8; i++) {
    const Vec *v = &VECS[i];
    OhfdFrame f = vec_frame(v);
    uint8_t syms[OHFD_SYMBOLS];
    int ok = ohfd_encode_symbols(&f, v->tier, syms);
    char s[OHFD_SYMBOLS + 1];
    for (int k = 0; k < OHFD_SYMBOLS; k++) s[k] = (char)('0' + syms[k]);
    s[OHFD_SYMBOLS] = 0;
    check(ok && !strcmp(s, v->syms), "vector %d (%s, schema %d): symbols differ from upstream's C99 encoder", i, v->call, v->schema);
    uint8_t raw[OHFD_INFO_BYTES];
    OhfdFrame back;
    check(ohfd_pack(&f, raw) && ohfd_unpack(raw, &back) && same_frame(&f, &back), "vector %d: pack → unpack", i);
    char js[256];
    ohfd_payload_json(&back, js, sizeof js);
    check(strstr(js, ohfd_schema_name(back.schema)) != NULL, "vector %d: json %s", i, js);
  }
  /* edge cases of the frame: rejected calls, a 4-character grid, the reserved power indexes */
  OhfdFrame f;
  memset(&f, 0, sizeof f);
  uint8_t raw[OHFD_INFO_BYTES];
  snprintf(f.call, sizeof f.call, "K");
  check(!ohfd_pack(&f, raw), "a one-character call packs");
  snprintf(f.call, sizeof f.call, "OK1HRA");
  snprintf(f.grid, sizeof f.grid, "JO60");
  OhfdFrame back;
  check(ohfd_pack(&f, raw) && ohfd_unpack(raw, &back) && !strcmp(back.grid, "JO60mm"), "a 4-character grid → %s", back.grid);
  /* power index 28 (reserved): bits 71..75 */
  ohfd_pack(&f, raw);
  for (int b = 71; b < 76; b++) raw[b / 8] &= (uint8_t)~(1u << (7 - b % 8));
  const int idx = 28;
  for (int b = 0; b < 5; b++) if ((idx >> (4 - b)) & 1) raw[(71 + b) / 8] |= (uint8_t)(1u << (7 - (71 + b) % 8));
  check(!ohfd_unpack(raw, &back), "a reserved power index unpacks");
  char brief[64];
  ohfd_payload_beacon(&f, 0x2B, "POTA!");
  ohfd_payload_brief(&f, brief, sizeof brief);
  check(!strcmp(brief, "BEACON POTA!"), "brief %s", brief);
}

static double *g_re, *g_im;
static size_t g_n;
static void buf_new(size_t n) {
  free(g_re); free(g_im);
  g_re = calloc(n, sizeof(double)); g_im = calloc(n, sizeof(double)); g_n = n;
}
static void add_awgn(double sigma) {
  for (size_t i = 0; i < g_n; i++) { double a, b; gauss2(&a, &b); g_re[i] += a * sigma; g_im[i] += b * sigma; }
}
/* a frame added at start (samples), amplitude amp */
static void add_frame(const OhfdFrame *f, OhfdTier t, double carrier, double drift, size_t start, double amp) {
  uint8_t syms[OHFD_SYMBOLS];
  ohfd_encode_symbols(f, t, syms);
  double *re, *im;
  size_t n = ohfd_modulate(syms, t, OHFD_FS_HZ, carrier, drift, &re, &im);
  for (size_t i = 0; i < n && start + i < g_n; i++) { g_re[start + i] += amp * re[i]; g_im[start + i] += amp * im[i]; }
  free(re); free(im);
}
/* complex noise sigma per axis for SNR in 2500 Hz with a unit-power signal at 800 Hz */
static double sigma_for(double snr_db) { return sqrt(800.0 / (2500.0 * pow(10.0, snr_db / 10.0)) / 2.0); }

static OhfdFrame test_frame(const char *call, int seq) {
  OhfdFrame f;
  memset(&f, 0, sizeof f);
  snprintf(f.call, sizeof f.call, "%s", call);
  snprintf(f.grid, sizeof f.grid, "JN79mm");
  f.has_power = true;
  f.power_dbm = 37;
  f.seq = (uint8_t)seq;
  ohfd_payload_beacon(&f, 0, "TEST");
  return f;
}

static void t_upstream_async(void) {
  /* deep_snr.rs clean_async_baseband…: CFO +37.4 Hz, +2.2 Hz/min, 1.73 s in */
  OhfdFrame f;
  memset(&f, 0, sizeof f);
  snprintf(f.call, sizeof f.call, "NT7S");
  f.ssid = 11;
  snprintf(f.grid, sizeof f.grid, "CN85kc");
  f.has_power = true;
  f.power_dbm = 10;
  f.seq = 5;
  f.schema = 1;
  f.p38 = ((uint64_t)42 << 31) | ((uint64_t)380 << 21) | ((uint64_t)16 << 14) | ((uint64_t)28 << 8) | ((uint64_t)13 << 3) | 4;
  const size_t pre = (size_t)llround(1.73 * 800), post = (size_t)llround(2.10 * 800);
  buf_new(pre + (size_t)ohfd_tier_frame_samples(OHFD_T30) + post);
  add_frame(&f, OHFD_T30, 37.4, 2.2, pre, 1.0);
  for (size_t i = 0; i < g_n; i++) {
    const double v = ((double)((i * 2654435761u) >> 24 & 0xFF) / 255.0 - 0.5) * 1e-3;
    g_re[i] += v; g_im[i] -= v;
  }
  OhfdRxConfig cfg;
  ohfd_rx_config_default(&cfg);
  cfg.tiers[1] = cfg.tiers[2] = false;
  OhfdResult *r;
  size_t n = ohfd_decode(g_re, g_im, g_n, &cfg, &r);
  check(n == 1 && same_frame(&r[0].frame, &f), "async baseband: %zu frames", n);
  if (n == 1) {
    check(fabs(r[0].carrier_hz - 37.4) < 1.0, "async baseband: carrier %.2f", r[0].carrier_hz);
    check(fabs(r[0].start_sec - 1.73) < 0.15, "async baseband: start %.3f", r[0].start_sec);
    char js[256];
    ohfd_payload_json(&r[0].frame, js, sizeof js);
    check(strstr(js, "\"altitude_m\":11400") && strstr(js, "\"temp_c\":-48") && strstr(js, "\"voltage_mv\":3480") &&
          strstr(js, "\"speed_kt\":65") && strstr(js, "\"gps_live\":true"), "balloon json %s", js);
  }
  free(r);

  /* 48 kHz real USB audio, tone 0 at 2618.5 Hz, through the decimator at 2600 */
  uint8_t syms[OHFD_SYMBOLS];
  ohfd_encode_symbols(&f, OHFD_T30, syms);
  double *re;
  size_t na = ohfd_modulate(syms, OHFD_T30, 48000.0, 2618.5, 0.0, &re, NULL);
  const size_t tot = 48000 + na + 48000;
  double *aud = calloc(tot, sizeof(double));
  for (size_t i = 0; i < na; i++) aud[48000 + i] = re[i];
  for (size_t i = 0; i < tot; i++) aud[i] += ((double)((i * 1664525u) >> 24 & 0xFF) / 255.0 - 0.5) * 1e-3;
  free(re);
  OhfdDecim *d = ohfd_decim_new(48000.0, 2600.0);
  const double *br, *bi;
  size_t nb = ohfd_decim_push(d, aud, tot, &br, &bi);
  n = ohfd_decode(br, bi, nb, &cfg, &r);
  check(n == 1 && same_frame(&r[0].frame, &f) && fabs(r[0].carrier_hz - 18.5) < 1.5, "48 kHz audio: %zu frames, carrier %.2f",
        n, n ? r[0].carrier_hz : 0.0);
  free(r);
  ohfd_decim_free(d);
  free(aud);
}

static void t_decimator(void) {
  const double rates[2] = { 48000.0, 12000.0 };
  for (int k = 0; k < 2; k++) {
    const double fs = rates[k];
    const size_t n = (size_t)fs * 3;
    double *sig = malloc(sizeof(double) * n);
    for (size_t i = 0; i < n; i++) {
      const double t = (double)i / fs;
      sig[i] = cos(2 * M_PI * 2612.3 * t) * 0.5 + cos(2 * M_PI * 2470.0 * t) * 0.4;
    }
    OhfdDecim *a = ohfd_decim_new(fs, 2600.5), *b = ohfd_decim_new(fs, 2600.5);
    const double *ar, *ai, *br, *bi;
    const size_t na = ohfd_decim_push(a, sig, n, &ar, &ai);
    double *sr = malloc(sizeof(double) * (na + 16)), *si = malloc(sizeof(double) * (na + 16));
    size_t ns = 0;
    for (size_t p = 0; p < n;) {
      size_t c = 1 + (size_t)(urand() * 4000);
      if (c > n - p) c = n - p;
      const size_t got = ohfd_decim_push(b, sig + p, c, &br, &bi);
      for (size_t q = 0; q < got && ns < na + 16; q++, ns++) { sr[ns] = br[q]; si[ns] = bi[q]; }
      p += c;
    }
    double err = 0;
    for (size_t q = 0; q < na && q < ns; q++) err = fmax(err, hypot(ar[q] - sr[q], ai[q] - si[q]));
    check(na == ns && err < 1e-10, "decimator %.0f Hz: streamed %zu vs %zu, max err %g", fs, ns, na, err);
    /* 2450 Hz (−150 Hz, the narrow slot's side) walled off, 2612.3 (+12.3) kept: their powers over
     * the last second (upstream: −35 dB at ±130 Hz, −124 dB at ±150 Hz) */
    OhfdDecim *c1 = ohfd_decim_new(fs, 2600.0);
    double *t1 = malloc(sizeof(double) * n);
    for (size_t i = 0; i < n; i++) t1[i] = cos(2 * M_PI * 2450.0 * (double)i / fs);
    const size_t m = ohfd_decim_push(c1, t1, n, &br, &bi);
    double p_out = 0;
    for (size_t q = m - 800; q < m; q++) p_out += br[q] * br[q] + bi[q] * bi[q];
    ohfd_decim_free(c1);
    c1 = ohfd_decim_new(fs, 2600.0);
    for (size_t i = 0; i < n; i++) t1[i] = cos(2 * M_PI * 2612.3 * (double)i / fs);
    ohfd_decim_push(c1, t1, n, &br, &bi);
    double p_in = 0;
    for (size_t q = m - 800; q < m; q++) p_in += br[q] * br[q] + bi[q] * bi[q];
    const double rej = 10 * log10(p_in / fmax(p_out, 1e-300));
    check(rej > 100.0 && fabs(p_in / 800.0 - 1.0) < 0.01, "decimator %.0f Hz: 2450 Hz only %.1f dB down, passband %.4f", fs,
          rej, p_in / 800.0);
    /* and the far side (350 Hz audio, the first stage's alias at 12 kHz) */
    ohfd_decim_free(c1);
    c1 = ohfd_decim_new(fs, 2600.0);
    for (size_t i = 0; i < n; i++) t1[i] = cos(2 * M_PI * 350.0 * (double)i / fs);
    ohfd_decim_push(c1, t1, n, &br, &bi);
    double p_far = 0;
    for (size_t q = m - 800; q < m; q++) p_far += br[q] * br[q] + bi[q] * bi[q];
    check(10 * log10(p_in / fmax(p_far, 1e-300)) > 100.0, "decimator %.0f Hz: 350 Hz only %.1f dB down", fs,
          10 * log10(p_in / fmax(p_far, 1e-300)));
    ohfd_decim_free(c1);
    free(t1);
    ohfd_decim_free(a); ohfd_decim_free(b);
    free(sig); free(sr); free(si);
  }
}

static void t_cw_excision(void) {
  /* deep_snr.rs drifting_cw_excision…: amplitude 10 CW at +2 Hz drifting 0/1/2/5 Hz/min in pseudo-noise */
  const size_t n = (size_t)(58.0 * 800);
  const double drifts[4] = { 0, 1, 2, 5 };
  for (int k = 0; k < 4; k++) {
    buf_new(n);
    const double dr = drifts[k] / 60.0;
    double ph = 0;
    for (size_t i = 0; i < n; i++) {
      const double t = (double)i / 800.0, f = 2.0 + dr * t;
      ph += 2 * M_PI * f / 800.0;
      const uint32_t nu = (uint32_t)i;
      const double u1 = (double)((uint32_t)(nu * 2654435761u) >> 16) / 65535.0 - 0.5;
      const double u2 = (double)((uint32_t)(nu * 1664525u + 1013904223u) >> 16) / 65535.0 - 0.5;
      g_re[i] = 10.0 * cos(ph) + u1 * 15.0;
      g_im[i] = 10.0 * sin(ph) + u2 * 15.0;
    }
    ohfd_excise_cw_test(g_re, g_im, n);
    double p = 0;
    for (size_t i = 0; i < n; i++) p += g_re[i] * g_re[i] + g_im[i] * g_im[i];
    p /= (double)n;
    check(p < 39.0, "CW drifting %.0f Hz/min not excised: %.1f", drifts[k], p);
  }
}

static void t_hum_sideband(void) {
  /* deep_snr.rs simultaneous_hum_sideband…: the same frame 120 Hz up, −10.7 dB, 40 ms later */
  OhfdFrame f;
  memset(&f, 0, sizeof f);
  snprintf(f.call, sizeof f.call, "NT7S");
  snprintf(f.grid, sizeof f.grid, "CN85kc");
  f.has_power = true;
  f.power_dbm = 10;
  f.seq = 4;
  ohfd_payload_text(&f, 0, "D60 OK");
  buf_new((size_t)ohfd_tier_frame_samples(OHFD_T60) + 3200);
  add_awgn(0.4);
  add_frame(&f, OHFD_T60, -65.0, 0.0, 1600, 0.5);
  add_frame(&f, OHFD_T60, 55.0, 0.0, 1632, 0.5 * pow(10.0, -10.7 / 20.0));
  OhfdRxConfig cfg;
  ohfd_rx_config_default(&cfg);
  OhfdResult *r;
  const size_t n = ohfd_decode(g_re, g_im, g_n, &cfg, &r);
  check(n == 1 && fabs(r[0].carrier_hz + 65.0) < 1.0, "hum sideband: %zu frames, carrier %.1f", n, n ? r[0].carrier_hz : 0.0);
  free(r);
}

/* trials frames of a tier at snr (random start, carrier ±60 Hz, drift ±1 Hz/min): decoded */
static int awgn_trials(OhfdTier t, double snr, int trials, double *snr_err, int *wrong) {
  int ok = 0;
  *wrong = 0;
  double se = 0;
  const size_t fl = (size_t)ohfd_tier_frame_samples(t);
  for (int k = 0; k < trials; k++) {
    char call[16];
    snprintf(call, sizeof call, "OK%dABC", k % 10);
    const OhfdFrame f = test_frame(call, k & 7);
    const size_t pre = 400 + (size_t)(urand() * 3200);
    buf_new(pre + fl + 1600);
    add_awgn(sigma_for(snr));
    const double car = -60.0 + urand() * 120.0, dr = -1.0 + 2.0 * urand();
    add_frame(&f, t, car, dr, pre, 1.0);
    OhfdRxConfig cfg;
    ohfd_rx_config_default(&cfg);
    for (int q = 0; q < 3; q++) cfg.tiers[q] = q == (int)t;
    OhfdResult *r;
    const size_t n = ohfd_decode(g_re, g_im, g_n, &cfg, &r);
    int got = 0;
    for (size_t i = 0; i < n; i++) {
      if (same_frame(&r[i].frame, &f) && fabs(r[i].carrier_hz - car) < fmax(1.0, 0.3 * ohfd_tier_df(t))) { got = 1; se = fmax(se, fabs(r[i].snr_db - snr)); }
      else {
        (*wrong)++;
        if (getenv("OHFD_DEBUG"))
          printf("  wrong: %s seq %d %s at %.2f Hz (sent %.2f), start %.2f (sent %.2f), snr %.1f, stage %s\n", r[i].frame.call,
                 r[i].frame.seq, ohfd_tier_name(r[i].tier), r[i].carrier_hz, car, r[i].start_sec, pre / 800.0, r[i].snr_db,
                 ohfd_stage_name(r[i].stage));
      }
    }
    ok += got;
    free(r);
  }
  if (snr_err) *snr_err = se;
  return ok;
}

static void t_awgn(void) {
  /* 2 dB over where half get through (measured with --sweep: −22, −24.5, −27.7 dB;
   * upstream's reach −21.8 … −28.2 dB) */
  const double lv[3] = { -20.0, -22.5, -25.5 };
  for (int t = 0; t < 3; t++) {
    double se;
    int wrong;
    const int n = 6, ok = awgn_trials((OhfdTier)t, lv[t], n, &se, &wrong);
    check(ok >= n - 1 && !wrong, "%s at %.0f dB: %d of %d, %d wrong", ohfd_tier_name((OhfdTier)t), lv[t], ok, n, wrong);
    check(se < 2.5, "%s: SNR read %.1f dB off", ohfd_tier_name((OhfdTier)t), se);
  }
}

static void t_noise(void) {
  int falses = 0;
  double worst = 0;
  for (int k = 0; k < 3; k++) {
    buf_new(130 * 800);
    add_awgn(1.0);
    OhfdRxConfig cfg;
    ohfd_rx_config_default(&cfg);
    const double t0 = now_s();
    OhfdResult *r;
    falses += (int)ohfd_decode(g_re, g_im, g_n, &cfg, &r);
    worst = fmax(worst, now_s() - t0);
    free(r);
  }
  check(!falses, "noise alone: %d frames", falses);
  printf("noise: a 130 s window, all tiers, %.2f s at most\n", worst);
}

static void t_two_at_once(void) {
  /* two OHFD60 frames at once, 40 Hz apart, 6 dB apart, and an OHFD30 over them */
  const OhfdFrame a = test_frame("OK1HRA", 1), b = test_frame("OK1BR", 2), c = test_frame("OK2ZAW", 3);
  buf_new(1600 + (size_t)ohfd_tier_frame_samples(OHFD_T60) + 1600);
  add_awgn(sigma_for(-12.0));
  add_frame(&a, OHFD_T60, -30.0, 0.0, 1600, 1.0);
  add_frame(&b, OHFD_T60, 10.0, 0.5, 1700, 0.5);
  add_frame(&c, OHFD_T30, 50.0, 0.0, 5000, 0.7);
  OhfdRxConfig cfg;
  ohfd_rx_config_default(&cfg);
  OhfdResult *r;
  const size_t n = ohfd_decode(g_re, g_im, g_n, &cfg, &r);
  int ga = 0, gb = 0, gc = 0;
  for (size_t i = 0; i < n; i++) {
    ga += same_frame(&r[i].frame, &a) && r[i].tier == OHFD_T60;
    gb += same_frame(&r[i].frame, &b) && r[i].tier == OHFD_T60;
    gc += same_frame(&r[i].frame, &c) && r[i].tier == OHFD_T30;
  }
  check(n == 3 && ga == 1 && gb == 1 && gc == 1, "three at once: %zu frames (%d %d %d)", n, ga, gb, gc);
  free(r);
}

static void t_scanner(void) {
  /* 12 kHz USB audio, 4 minutes: an OHFD30 at 20 s, an OHFD60 at 70 s, the OHFD30 again at 150 s
   * (seq the same, another transmission: heard again), in noise; pushed 200 ms at a time */
  const double fs = 12000.0;
  const size_t n = (size_t)(240 * fs);
  float *aud = calloc(n, sizeof(float));
  for (size_t i = 0; i < n; i++) { double a, b; gauss2(&a, &b); aud[i] = (float)(a * 0.05); }
  const OhfdFrame f1 = test_frame("OK1HRA", 1), f2 = test_frame("OK1KZ", 2);
  const struct { const OhfdFrame *f; OhfdTier t; double at, tone; } tx[3] = {
    { &f1, OHFD_T30, 20.0, 2585.0 }, { &f2, OHFD_T60, 70.0, 2620.0 }, { &f1, OHFD_T30, 150.0, 2585.0 } };
  for (int k = 0; k < 3; k++) {
    uint8_t syms[OHFD_SYMBOLS];
    ohfd_encode_symbols(tx[k].f, tx[k].t, syms);
    double *re;
    const size_t m = ohfd_modulate(syms, tx[k].t, fs, tx[k].tone, 0.0, &re, NULL);
    const size_t s0 = (size_t)(tx[k].at * fs);
    for (size_t i = 0; i < m && s0 + i < n; i++) aud[s0 + i] += (float)(0.02 * re[i]);
    free(re);
  }
  OhfdScan *s = ohfd_scan_new(fs, OHFD_CENTER_HZ);
  ohfd_scan_set_fixed(s, 15.0);
  int h1 = 0, h2 = 0, other = 0;
  double st1 = -1, st2 = -1;
  const size_t blk = (size_t)(0.2 * fs);
  for (size_t p = 0; p < n; p += blk) {
    OhfdHeard *h;
    const size_t k = ohfd_scan_push(s, aud + p, n - p < blk ? n - p : blk, &h);
    for (size_t i = 0; i < k; i++) {
      if (getenv("OHFD_DEBUG")) printf("heard %s seq %d %s at %.2f s, %.2f Hz, snr %.1f\n", h[i].r.frame.call, h[i].r.frame.seq, ohfd_tier_name(h[i].r.tier), h[i].r.start_sec, h[i].carrier_hz, h[i].r.snr_db);
      if (same_frame(&h[i].r.frame, &f1)) { h1++; st1 = h[i].r.start_sec; check(fabs(h[i].carrier_hz - 2585.0) < 1.0, "scan: f1 at %.1f Hz", h[i].carrier_hz); }
      else if (same_frame(&h[i].r.frame, &f2)) { h2++; st2 = h[i].r.start_sec; check(fabs(h[i].carrier_hz - 2620.0) < 1.0, "scan: f2 at %.1f Hz", h[i].carrier_hz); }
      else other++;
    }
    free(h);
  }
  uint64_t scans, frames;
  double ms;
  ohfd_scan_stats(s, &scans, &ms, &frames);
  check(h1 == 2 && h2 == 1 && !other, "scan: f1 %d, f2 %d, other %d", h1, h2, other);
  check(fabs(st1 - 150.0) < 0.05 && fabs(st2 - 70.0) < 0.05, "scan: starts %.2f %.2f", st1, st2);
  printf("scan: %llu scans, %.0f ms each, %.2f %% of a core\n", (unsigned long long)scans, scans ? ms / (double)scans : 0.0,
         100.0 * ms / 1000.0 / 240.0);
  ohfd_scan_free(s);
  free(aud);
}

static void sweep(void) {
  for (int t = 0; t < 3; t++) {
    for (double snr = -17.0 - 3.0 * t; snr >= -31.0 - 3.0 * t; snr -= 1.0) {
      int wrong;
      double se;
      const int n = 20, ok = awgn_trials((OhfdTier)t, snr, n, &se, &wrong);
      printf("%-7s %6.1f dB  %2d/%d  wrong %d  snr err %.1f\n", ohfd_tier_name((OhfdTier)t), snr, ok, n, wrong, se);
      fflush(stdout);
      if (!ok) break;
    }
  }
}

/* --gen FILE [RATE [CENTER]]: the reference air of the gates — 280 s of real
 * s16le audio at RATE (a multiple of 800), the sub-band's centre at CENTER:
 * an OHFD30 beacon at 5 s (−16 dB), an OHFD60 text at 40 s (−21 dB, drifting
 * +2 Hz/min), an OHFD120 beacon of an extended call with an SSID at 100 s
 * (−25 dB, −1.5 Hz/min), an OHFD30 at 240 s (−20 dB) — SNR in 2500 Hz, noise
 * σ 0.05 — and a birdie (+16 dB in 2500 Hz) 75 Hz over the centre all along,
 * drifting +1 Hz/min (OHFD_GEN_NOCW: none). ohfd-js runs the browser's port
 * and ionospotter-ohfd --deep on the same file. (A carrier that comes on
 * mid-window, under 60 % of its segments, is not excised — upstream's rule —
 * and next to a tone takes the frame with it.) */
static int gen(const char *path, double fs, double center) {
  if (fs < 800 || fmod(fs, 800) != 0) { fprintf(stderr, "--gen: a rate that is a multiple of 800\n"); return 2; }
  const double sig = 0.05, dur = 280;
  const size_t n = (size_t)(dur * fs);
  double *aud = calloc(n, sizeof(double));
  rng = 0x5DEECE66Dull;
  for (size_t i = 0; i < n; i += 2) {
    double a, b;
    gauss2(&a, &b);
    aud[i] = a * sig;
    if (i + 1 < n) aud[i + 1] = b * sig;
  }
  struct { const char *call, *suffix; int ssid, seq; OhfdTier t; double at, snr, off, drift; int text; } F[] = {
    { "OK1ABC", "", 0, 1, OHFD_T30, 5, -16, -10, 0, 0 },
    { "DL2XYZ", "", 0, 2, OHFD_T60, 40, -21, 5, 2.0, 1 },
    { "W1AW", "/P", 7, 3, OHFD_T120, 100, -25, 20, -1.5, 0 },
    { "JA1ZZZ", "", 0, 4, OHFD_T30, 240, -20, -40, 0, 0 },
  };
  for (size_t k = 0; k < sizeof F / sizeof F[0]; k++) {
    OhfdFrame f;
    memset(&f, 0, sizeof f);
    snprintf(f.call, sizeof f.call, "%s", F[k].call);
    f.ssid = (uint8_t)F[k].ssid;
    snprintf(f.grid, sizeof f.grid, "JN79mm");
    f.has_power = true;
    f.power_dbm = 37;
    f.seq = (uint8_t)F[k].seq;
    if (F[k].text) ohfd_payload_text(&f, 0, "QRV");
    else ohfd_payload_beacon(&f, 0, "TEST");
    if (F[k].suffix[0]) {                          /* ExtendedCall: the suffix in the payload (after it is set) */
      snprintf(f.suffix, sizeof f.suffix, "%s", F[k].suffix);
      f.schema = 5;
    }
    uint8_t syms[OHFD_SYMBOLS];
    if (!ohfd_encode_symbols(&f, F[k].t, syms)) { fprintf(stderr, "--gen: frame %zu not encoded\n", k); free(aud); return 2; }
    double *re;
    const size_t m = ohfd_modulate(syms, F[k].t, fs, center + F[k].off, F[k].drift, &re, NULL);
    const double amp = sqrt(2.0 * sig * sig * 5000.0 / fs * pow(10.0, F[k].snr / 10.0));
    const size_t at = (size_t)(F[k].at * fs);
    for (size_t i = 0; i < m && at + i < n; i++) aud[at + i] += amp * re[i];
    free(re);
  }
  /* a birdie all along, 75 Hz over the centre drifting +1 Hz/min (upstream's excision test's kind): excised */
  double ph = 0;
  for (size_t i = 0; !getenv("OHFD_GEN_NOCW") && i < n; i++) {
    const double t = (double)i / fs;
    ph += 2 * M_PI * (center + 75 + t / 60.0) / fs;
    aud[i] += 0.3 * cos(ph);
  }
  FILE *fp = fopen(path, "wb");
  if (!fp) { free(aud); return 2; }
  for (size_t i = 0; i < n; i++) {
    double v = aud[i] * 32767.0;
    v = v > 32767 ? 32767 : v < -32767 ? -32767 : v;
    const int16_t q = (int16_t)lrint(v);
    fwrite(&q, 2, 1, fp);
  }
  fclose(fp);
  free(aud);
  return 0;
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "--sweep")) { sweep(); return 0; }
  if (argc > 2 && !strcmp(argv[1], "--trials")) {
    int wrong;
    double se;
    const int ok = awgn_trials((OhfdTier)atoi(argv[2]), atof(argv[3]), atoi(argv[4]), &se, &wrong);
    printf("%d ok, %d wrong\n", ok, wrong);
    return 0;
  }
  if (argc > 1 && !strcmp(argv[1], "--scan")) { t_scanner(); return fail ? 1 : 0; }
  if (argc > 1 && !strcmp(argv[1], "--noise")) { t_noise(); return fail ? 1 : 0; }
  if (argc > 4 && !strcmp(argv[1], "--decode")) {     /* FILE RATE T0 LEN: one window, qrm on and off (a look) */
    const double fs = atof(argv[3]), t0 = atof(argv[4]), len = argc > 5 ? atof(argv[5]) : 130;
    FILE *fp = fopen(argv[2], "rb");
    if (!fp) return 2;
    const size_t n = (size_t)(len * fs);
    double *x = calloc(n, sizeof(double));
    int16_t v;
    fseek(fp, (long)(t0 * fs) * 2, SEEK_SET);
    for (size_t i = 0; i < n && fread(&v, 2, 1, fp) == 1; i++) x[i] = v / 32768.0;
    fclose(fp);
    OhfdDecim *d = ohfd_decim_new(fs, OHFD_CENTER_HZ);
    const double *re, *im;
    const size_t m = ohfd_decim_push(d, x, n, &re, &im);
    for (int q = 1; q >= 0; q--) {
      OhfdRxConfig cfg;
      ohfd_rx_config_default(&cfg);
      cfg.qrm = q;
      cfg.search_bw_hz = 200;
      OhfdResult *r = NULL;
      const size_t nr = ohfd_decode(re, im, m, &cfg, &r);
      for (size_t i = 0; i < nr; i++) {
        char c[24]; ohfd_full_call(&r[i].frame, c, sizeof c);
        printf("qrm=%d %s %s t=%.2f hz=%.2f snr=%.1f %s\n", q, ohfd_tier_name(r[i].tier), c, t0 + r[i].start_sec,
               OHFD_CENTER_HZ + r[i].carrier_hz, r[i].snr_db, ohfd_stage_name(r[i].stage));
      }
      if (!nr) printf("qrm=%d none\n", q);
      free(r);
    }
    ohfd_decim_free(d);
    free(x);
    return 0;
  }
  if (argc > 2 && !strcmp(argv[1], "--gen")) { return gen(argv[2], argc > 3 ? atof(argv[3]) : 12000, argc > 4 ? atof(argv[4]) : OHFD_CENTER_HZ); }
  const double t0 = now_s();
  t_vectors();
  t_decimator();
  t_upstream_async();
  t_cw_excision();
  t_hum_sideband();
  t_two_at_once();
  t_awgn();
  t_noise();
  t_scanner();
  printf("ohfd: %d passed, %d failed, %.1f s\n", pass, fail, now_s() - t0);
  return fail ? 1 : 0;
}
