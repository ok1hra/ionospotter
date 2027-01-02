/* ncdxf_test.c — the gates `ncdxf` and `ncdxf-module` (docs/NCDXF.md).
 *
 *   detector  the schedule; each of the eighteen found where it is, as strong as
 *             it is; weak ones; the four powers; two antennas with a noise both
 *             have; and what must pass for none of them: noise, a carrier,
 *             pulses, another beacon.
 *   module    a receiver's IQ of half an hour: a transmitter's offset learned and
 *             kept over a restart, a gap and a silent hour told from "not heard",
 *             the file, its hours, the JSON, NCDXF's list.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "headless/ncdxf.h"
#include "headless/ncdxf_synth.h"
#include "test_tmp.h"

static guint bad;
#define CHECK(ok, ...) do { if (!(ok)) { bad++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static guint64 rng = 88172645463325252u;
static double uni(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (double)(rng >> 11) / 9007199254740992.0; }
static double gauss(void) {
  static double keep;
  static gboolean have;
  if (have) { have = FALSE; return keep; }
  const double r = sqrt(-2 * log(1 - uni())), a = 2 * G_PI * uni();
  keep = r * sin(a);
  have = TRUE;
  return r * cos(a);
}
static void noise(float *x, guint n, double sigma) { for (guint i = 0; i < 2 * n; i++) { x[i] = (float)(sigma * gauss()); } }

/* ---- the detector ---------------------------------------------------------------- */

#define FS   1000.0
#define LEAD 300u
#define NS   9950u
#define SIG  0.01
#define AIR  G_GINT64_CONSTANT(1797577200)       /* a multiple of 180 */

static SkimNcdxfDet *det;
static float A[2 * NS], B[2 * NS];

/* beacon b's slot on frequency k, as `what` says each of them arrives */
static gboolean slot(guint k, guint b, const SkimNcdxfSynth *what, gboolean two, double f0, double df, SkimNcdxfHit *o) {
  const gint64 utc = AIR + skim_ncdxf_slot_s(k, b);
  skim_ncdxf_synth_add(what, k, SKIM_NCDXF_HZ[k], FS, utc, -(double)LEAD / FS, A, two ? B : NULL, NS);
  const SkimNcdxfSlot s = { .iq = { A, two ? B : NULL }, .n = NS, .lead = LEAD, .fs = FS };
  const SkimNcdxfWhere w = { .f0 = f0, .df = df, .t0 = 0.05, .t1 = -1, .dt = 0.025 };
  return skim_ncdxf_detect(det, &s, b, &w, o);
}

static gboolean heard(const SkimNcdxfHit *o) { return o->score >= 14 && o->match >= 0.3 && o->match > o->rival; }

static void schedule(void) {
  /* ncdxf.org's table: 4U1UN opens the cycle on 14.100, 10 s later it is on 18.110 */
  CHECK(skim_ncdxf_who(0, AIR) == 0 && skim_ncdxf_who(0, AIR + 10) == 1 && skim_ncdxf_who(1, AIR + 10) == 0, "the first slots");
  CHECK(skim_ncdxf_who(4, AIR + 40) == 0 && skim_ncdxf_who(1, AIR) == 17 && skim_ncdxf_who(4, AIR) == 14, "the other bands' first slots");
  for (guint k = 0; k < SKIM_NCDXF_BANDS; k++) {
    for (guint b = 0; b < SKIM_NCDXF_N; b++) { CHECK(skim_ncdxf_who(k, AIR + 360 + skim_ncdxf_slot_s(k, b)) == b, "slot of %u on %u", b, k); }
  }
  double m[SKIM_NCDXF_MARKS][2];
  for (guint b = 0; b < SKIM_NCDXF_N; b++) {
    const guint n = skim_ncdxf_marks(SKIM_NCDXF_BEACON[b].call, m);
    CHECK(n > 10 && m[n - 1][1] > 7 && m[n - 1][1] < 9, "%s lasts %.2f s", SKIM_NCDXF_BEACON[b].call, m[n - 1][1]);
  }
  /* OH2B: --- .... ..--- -... = 51 dots, 7 of space, then a second */
  const guint n = skim_ncdxf_marks("OH2B", m);
  CHECK(n == 3 + 4 + 5 + 4 + 4 && fabs(m[16][0] - 58 * 0.054) < 1e-9 && fabs(m[17][0] - m[16][1] - 0.162) < 1e-9, "OH2B's marks");
  CHECK(skim_ncdxf_find("oh2b") == 13 && skim_ncdxf_find("OK1HRA") == -1 && skim_ncdxf_find(NULL) == -1, "find");
  const double km = skim_ncdxf_km(50.5, 13, SKIM_NCDXF_BEACON[13].lat, SKIM_NCDXF_BEACON[13].lon);
  CHECK(km > 1200 && km < 1400, "to OH2B %.0f km", km);
}

static void detector(void) {
  det = skim_ncdxf_det_new(FS, NS);
  schedule();
  SkimNcdxfHit o;
  double worst_f = 0, worst_t = 0, worst_s = 0, low = 1;
  for (guint b = 0; b < SKIM_NCDXF_N; b++) {     /* each at −8 dB */
    SkimNcdxfSynth w[SKIM_NCDXF_N] = { 0 };
    const double ppm = -6 + 12 * uni(), late = 0.005 + 0.045 * uni();
    const guint k = b % SKIM_NCDXF_BANDS;
    w[b] = (SkimNcdxfSynth){ .amp = { skim_ncdxf_synth_amp(-8, SIG, FS) }, .ppm = ppm, .late = late };
    const double f = ppm * SKIM_NCDXF_HZ[k] * 1e-6;
    noise(A, NS, SIG);
    CHECK(slot(k, b, w, FALSE, rint(f), 2.5, &o) && heard(&o), "%s at -8 dB: score %.1f match %.2f rival %.2f", SKIM_NCDXF_BEACON[b].call, o.score, o.match, o.rival);
    worst_f = MAX(worst_f, fabs(o.f - f));
    worst_t = MAX(worst_t, fabs(o.t - late - SKIM_NCDXF_KEY_S));
    worst_s = MAX(worst_s, fabs(o.snr + 8));
    low = MIN(low, o.match - o.rival);
    CHECK(fabs(o.noise - 10 * log10(2 * SIG * SIG / FS)) < 1, "the noise %.1f dB", o.noise);
    CHECK(isnan(o.snr_ant[1]) && fabs(o.snr_ant[0] - o.snr) < 0.1, "one antenna %.1f", o.snr_ant[0]);
  }
  printf("at -8 dB: off by at most %.2f Hz, %.0f ms, %.1f dB; the keying ahead by %.2f\n", worst_f, 1000 * worst_t, worst_s, low);
  CHECK(worst_f < 0.6 && worst_t < 0.012 && worst_s < 2, "how exact");

  guint found = 0, wrong = 0, n = 0, loud = 0;
  for (guint i = 0; i < 90; i++) {               /* −17 dB; and the same slot with another beacon's call in it */
    const guint b = i % SKIM_NCDXF_N, x = (b + 1 + i / 18) % SKIM_NCDXF_N;
    SkimNcdxfSynth w[SKIM_NCDXF_N] = { 0 };
    w[b] = (SkimNcdxfSynth){ .amp = { skim_ncdxf_synth_amp(-17, SIG, FS) }, .late = 0.03 };
    noise(A, NS, SIG);
    slot(0, b, w, FALSE, 0.3, 2.5, &o);
    found += o.score >= 8 && o.match >= 0.2;
    w[b].amp[0] = skim_ncdxf_synth_amp(0, SIG, FS);
    noise(A, NS, SIG);
    const gint64 utc = AIR + skim_ncdxf_slot_s(0, b);
    skim_ncdxf_synth_add(w, 0, SKIM_NCDXF_HZ[0], FS, utc, -(double)LEAD / FS, A, NULL, NS);
    const SkimNcdxfSlot s = { .iq = { A }, .n = NS, .lead = LEAD, .fs = FS };
    const SkimNcdxfWhere at = { .f0 = 0, .df = 2.5, .t0 = 0.05, .t1 = -1, .dt = 0.025 };
    skim_ncdxf_detect(det, &s, x, &at, &o);
    wrong += heard(&o);
  }
  printf("at -17 dB: %u of 90 found; another call in the slot taken for it %u times\n", found, wrong);
  CHECK(found >= 80 && wrong == 0, "weak ones, other calls");

  const SkimNcdxfSynth none[SKIM_NCDXF_N] = { 0 };
  double top = 0;
  for (guint i = 0; i < 250; i++) {              /* noise alone */
    noise(A, NS, SIG);
    slot(0, i % SKIM_NCDXF_N, none, FALSE, 0, 2.5, &o);
    n += o.score >= 8 && o.match >= 0.2;
    top = MAX(top, o.score);
  }
  printf("noise alone: %u of 250 maybe, the highest score %.1f\n", n, top);
  CHECK(n <= 3 && top < 14, "noise");
  n = 0;
  for (guint i = 0; i < 60; i++) {
    const double amp = skim_ncdxf_synth_amp(-15 + i / 2, SIG, FS), f = -2 + 4 * uni();
    noise(A, NS, SIG);
    if (i & 1) {                                 /* a carrier, −15 … +15 dB */
      for (guint j = 0; j < NS; j++) { A[2 * j] += (float)(amp * cos(2 * G_PI * f * j / FS)); A[2 * j + 1] += (float)(amp * sin(2 * G_PI * f * j / FS)); }
    } else {                                     /* pulses of 0.05–1 s, 20 dB over the noise */
      for (guint j = 0; j < 8; j++) {
        const guint a = (guint)(uni() * (NS - 1100)), len = (guint)(50 + 950 * uni());
        for (guint q = a; q < a + len; q++) { A[2 * q] += (float)(10 * SIG * gauss()); A[2 * q + 1] += (float)(10 * SIG * gauss()); }
      }
    }
    slot(0, i % SKIM_NCDXF_N, none, FALSE, 0, 2.5, &o);
    n += o.score >= 8 && o.match >= 0.2;
    loud += heard(&o);
    if (o.score >= 8) { printf("  %s %u: score %.1f match %.2f rival %.2f snr %.1f\n", i & 1 ? "carrier" : "pulses", i, o.score, o.match, o.rival, o.snr); }
  }
  printf("carriers and pulses: %u of 60 maybe, %u heard\n", n, loud);
  CHECK(n <= 3 && loud == 0, "carriers and pulses");
  memset(A, 0, sizeof A);
  CHECK(!slot(0, 0, none, FALSE, 0, 2.5, &o), "zeros");

  SkimNcdxfSynth w[SKIM_NCDXF_N] = { 0 };        /* the four powers */
  w[12] = (SkimNcdxfSynth){ .amp = { skim_ncdxf_synth_amp(18, SIG, FS) }, .late = 0.02 };
  noise(A, NS, SIG);
  slot(2, 12, w, FALSE, 0, 2.5, &o);
  printf("at +18 dB the dashes %+.1f %+.1f %+.1f %+.1f\n", o.dash[0], o.dash[1], o.dash[2], o.dash[3]);
  CHECK(o.dashes == 4 && fabs(o.dash[0] - 18) < 1 && fabs(o.dash[1] - 8) < 1 && fabs(o.dash[2] + 2) < 1 && fabs(o.dash[3] + 12) < 2, "the dashes");

  /* wide: nothing known but that it is within 113 Hz */
  w[12].amp[0] = skim_ncdxf_synth_amp(-6, SIG, FS);
  w[12].ppm = 4.4;
  noise(A, NS, SIG);
  slot(0, 12, w, FALSE, 0, 113, &o);
  CHECK(heard(&o) && fabs(o.f - 62.04) < 0.6, "wide: %.1f Hz, score %.0f", o.f, o.score);

  /* two antennas: a noise both have, 12 dB over each one's own; the beacon at another angle */
  double gain = 0;
  for (guint i = 0; i < 10; i++) {
    w[12] = (SkimNcdxfSynth){ .amp = { skim_ncdxf_synth_amp(-4, SIG, FS), skim_ncdxf_synth_amp(-4, SIG, FS) }, .phase = 2.0 };
    noise(A, NS, SIG / 4);
    noise(B, NS, SIG / 4);
    for (guint j = 0; j < 2 * NS; j++) { const float c = (float)(SIG * gauss()); A[j] += c; B[j] += c; }
    slot(0, 12, w, TRUE, 0, 2.5, &o);
    CHECK(heard(&o) && fabs(o.snr_ant[0] + 4.2) < 2 && fabs(o.snr_ant[1] + 4.2) < 2, "two antennas: %.1f and %.1f", o.snr_ant[0], o.snr_ant[1]);
    gain += (o.snr - MAX(o.snr_ant[0], o.snr_ant[1])) / 10;
  }
  printf("two antennas over a noise both have: %.1f dB better than the better one\n", gain);
  CHECK(gain > 9 && gain < 17, "the two together");
  skim_ncdxf_det_free(det);
}

/* ---- the module --------------------------------------------------------------------- */

#define RATE   12000.0
#define BLK    1200u
#define K      1u                                  /* 18.110 */
#define CENTRE (18110000.0 - 1700)
#define LAT    50.5
#define LON    13.0

typedef struct { guint n[SKIM_NCDXF_N][4]; double f, snr; } Seen;
static void on_hit(guint k, guint b, gint64 utc, int state, const SkimNcdxfHit *o, gpointer user) {
  (void)utc;
  Seen *s = user;
  CHECK(k == K, "band %u", k);
  s->n[b][state]++;
  if (b == 12) { s->f = o->f; s->snr = o->snr; }
}

static double path_us = 700;
static SkimHdNcdxf *start(const char *dir, const char *url, double ppm) {
  const SkimHdNcdxfConfig c = { .dir = dir, .have_pos = TRUE, .lat = LAT, .lon = LON, .clock_ppm = ppm, .path_us = (const double[]){ 0, path_us }, .status_url = url };
  return skim_hd_ncdxf_new(&c, 2, (const char *const[]){ "80m", "17m" }, (const double[]){ 3540000, CENTRE }, (const double[]){ 96000, RATE });
}

/* secs of air from t0 on */
static void air(SkimHdNcdxf *h, const SkimNcdxfSynth *w, gint64 t0, guint secs, gboolean two) {
  float *a = g_new(float, 2 * BLK), *b = g_new(float, 2 * BLK);
  for (guint i = 0; i < secs * (guint)RATE / BLK; i++) {
    const double t = i * BLK / RATE;
    noise(a, BLK, SIG);
    if (two) { noise(b, BLK, SIG); }
    skim_ncdxf_synth_add(w, K, CENTRE, RATE, t0, t, a, two ? b : NULL, BLK);
    /* each block a little late by itself */
    skim_hd_ncdxf_push(h, 1, a, two ? b : NULL, BLK, t0 * G_USEC_PER_SEC + (gint64)(1e6 * (t + (BLK - 1) / RATE) + path_us + 3000 * uni() * uni()));
  }
  g_free(a);
  g_free(b);
}

/* beacon `call`'s "st" in the answer */
static char *st_of(const char *js, const char *call) {
  char *key = g_strdup_printf("{\"call\":\"%s\",\"place\"", call);
  const char *p = strstr(js, key), *q = p ? strstr(p, "\"st\":\"") : NULL;
  g_free(key);
  return q ? g_strndup(q + 6, strcspn(q + 6, "\"")) : g_strdup("?");
}

static void module(void) {
  char *dir = skim_test_tmpdir("skimmer-ncdxf-XXXXXX", NULL), *csv = g_build_filename(dir, "IBPStatus.csv", NULL);
  /* NCDXF's list, as its own page gives it */
  const char *list = "2026-12-16 20:14\n4U1UN,OFF,1\nVE8AT,OFF,2\nW6WX,OK,\nKH6RS,OK,\nZL6B,OK,\nVK6RBP,OK,\nJA2IGY,OK,\nRR9O,OK,\nVR2B,OFF,3\n"
                     "4S7B,OK,\nZS6DN,OK,\n5Z4B,OFF,\n4X6TU,OK,\nOH2B,OK,\nCS3B,OK,\nLU4AA,OK,\nOA4B,OK,\nYV5B,OFF,\n";
  guint32 off = 0;
  char date[11];
  CHECK(skim_ncdxf_parse_status(list, &off, date) && off == (1u << 0 | 1u << 1 | 1u << 8 | 1u << 11 | 1u << 17) && !strcmp(date, "2026-12-16"), "the list: %x %s", off, date);
  CHECK(!skim_ncdxf_parse_status("<html>not found</html>", &off, date), "not the list");
  g_file_set_contents(csv, list, -1, NULL);
  CHECK(skim_ncdxf_covers(14091000, 192000, 0) && !skim_ncdxf_covers(14045500, 96000, 0) && !skim_ncdxf_covers(14091000, 192000, 5), "what a band holds");
  const SkimHdNcdxfConfig no = { 0 };
  CHECK(!skim_hd_ncdxf_new(&no, 1, (const char *const[]){ "40m" }, (const double[]){ 7020000 }, (const double[]){ 48000 }), "40 m holds none");

  /* half an hour that begins with an hour, over by now */
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC, t0 = (now / 3600 - 1) * 3600;
  SkimNcdxfSynth w[SKIM_NCDXF_N] = { 0 };
  const double km = skim_ncdxf_km(LAT, LON, SKIM_NCDXF_BEACON[12].lat, SKIM_NCDXF_BEACON[12].lon), kmj = skim_ncdxf_km(LAT, LON, SKIM_NCDXF_BEACON[6].lat, SKIM_NCDXF_BEACON[6].lon);
  w[12] = (SkimNcdxfSynth){ .amp = { skim_ncdxf_synth_amp(2, SIG, RATE), skim_ncdxf_synth_amp(-3, SIG, RATE) }, .phase = 1, .ppm = -5.2, .late = km * 1.04 / 299792 };
  w[6] = (SkimNcdxfSynth){ .amp = { skim_ncdxf_synth_amp(-6, SIG, RATE) }, .ppm = -3.1, .late = (40030 - kmj) * 1.03 / 299792 };   /* the long way round */
  char *url = g_strdup_printf("file://%s", csv);
  Seen s = { 0 };
  SkimHdNcdxf *h = start(dir, url, 1.0);
  CHECK(h && !skim_hd_ncdxf_band_used(h, 0) && skim_hd_ncdxf_band_used(h, 1), "on 17 m");
  skim_hd_ncdxf_set_hit_cb(h, on_hit, &s);
  air(h, w, t0, 900, TRUE);                      /* five cycles */
  skim_hd_ncdxf_tick(h, (t0 + 920) * G_USEC_PER_SEC);
  CHECK(s.n[12][SKIM_NCDXF_HEARD] >= 4, "4X6TU heard %u times of 5", s.n[12][3]);
  CHECK(s.n[6][SKIM_NCDXF_HEARD] >= 3, "JA2IGY, the long way, heard %u times of 5", s.n[6][3]);
  CHECK(fabs(s.f + 5.2 * 18.11) < 0.6 && fabs(s.snr - 3.2) < 1.5, "4X6TU at %.1f Hz, %.1f dB", s.f, s.snr);
  for (guint b = 0; b < SKIM_NCDXF_N; b++) { CHECK(b == 12 || b == 6 || !s.n[b][3], "%s heard, it does not send", SKIM_NCDXF_BEACON[b].call); }
  for (guint i = 0; i < 100; i++) {              /* the list is fetched on a thread of its own */
    char *j = skim_hd_ncdxf_json(h, "17m", NULL, t0, 180, 1);
    const gboolean got = strstr(j, "\"off_at\":\"2026-12-16\"") != NULL;
    g_free(j);
    if (got) { break; }
    g_usleep(50000);
  }

  /* a gap of 135 s: the slots in it are not measured; then the beacon falls silent */
  air(h, w, t0 + 1035, 45, TRUE);                /* (4X6TU's begins 130 s after the cycle, OH2B's 140) */
  w[12].amp[0] = w[12].amp[1] = 0;
  air(h, w, t0 + 1080, 360, TRUE);
  char *js = skim_hd_ncdxf_json(h, "17m", "4X6TU", t0, 180, 10);
  char *x = st_of(js, "4X6TU"), *v = st_of(js, "OH2B");
  printf("4X6TU %s, OH2B %s\n", x, v);
  CHECK(!strcmp(x, "hhhhh.--.."), "4X6TU %s", x);
  CHECK(strlen(v) == 10 && !strchr(v, 'h'), "OH2B %s", v);
  CHECK(strstr(js, "{\"call\":\"VR2B\",\"place\":\"Hong Kong\",\"cont\":\"AS\",\"off\":true,\"km\":8900,\"az\":67,\"at\":90,") &&
        strstr(js, "{\"call\":\"OH2B\",\"place\":\"Lohja, Finland\",\"cont\":\"EU\",\"off\":false,\"km\":1300,\"az\":29,\"at\":140,"),
        "the beacons' own: %.300s", js);
  CHECK(strstr(js, "\"one\":{\"call\":\"4X6TU\",\"bands\":{\"17m\":{\"st\":\"hhhhh.--..\"") && strstr(js, "\"lvl\":[-"), "one beacon, every band");
  CHECK(strstr(js, "\"bands\":[{\"band\":\"17m\",\"khz\":18110,\"on\":\"17m\""), "the bands");
  /* its four powers: 100 W about +2 on A and −3 on B, together +3, each other 10 dB under the one before */
  double w0[4] = { NAN, NAN, NAN, NAN };
  const char *wp = strstr(js, "\"watts\":[");
  for (guint q = 0; wp && q < 4; q++) {
    wp = strstr(wp, "{\"snr\":[");
    if (wp) { wp += 8; w0[q] = g_ascii_strtod(wp, NULL); }
  }
  printf("4X6TU's powers in the first cycle %.1f %.1f %.1f %.1f\n", w0[0], w0[1], w0[2], w0[3]);
  CHECK(fabs(w0[0] - 3.2) < 1.5 && fabs(w0[1] + 6.8) < 1.5 && fabs(w0[2] + 16.8) < 3, "the four powers: %.1f %.1f %.1f", w0[0], w0[1], w0[2]);
  g_free(x);
  g_free(v);
  g_free(js);
  /* every band at once: here there is one, so it is its best */
  js = skim_hd_ncdxf_json(h, "all", "4X6TU", t0, 180, 10);
  x = st_of(js, "4X6TU");
  CHECK(!strcmp(x, "hhhhh.--..") && strstr(js, "\"band\":\"all\"") && strstr(js, "\"best\":\"11111.....\",\"on\":\"22222.00..\"") == NULL && strstr(js, "\"best\":\"11111.....\",\"on\":\"2222200000\""), "all: %s %.400s", x, strstr(js, "4X6TU"));
  g_free(x);
  g_free(js);
  /* an opening's worth: for the band's conditions */
  SkimHdNcdxfOpening e;
  CHECK(!skim_hd_ncdxf_opening(h, 0, t0, t0 + 1440, &e) && skim_hd_ncdxf_opening(h, 1, t0, t0 + 1440, &e), "an opening");
  printf("the opening: %u cycles, 4X6TU %u of %u, %.1f dB, strength %.1f, %.0f km\n", e.cycles, e.b[12].heard, e.b[12].n, e.b[12].snr, e.b[12].strength, e.b[12].km);
  CHECK(e.cycles == 8 && e.b[12].n == 7 && e.b[12].heard == 5 && fabs(e.b[12].snr - 3.2) < 1.5 &&
        fabs(e.b[12].strength - (e.b[12].snr + 25) * 5 / 7) < 0.01 && e.b[13].heard == 0 && e.b[13].strength == 0 && e.b[13].n >= 6, "its numbers");
  /* what the detector saw last, and why */
  js = skim_hd_ncdxf_now_json(h, "17m", -1, now * G_USEC_PER_SEC);
  CHECK(strstr(js, "\"beacons\":[{\"call\":\"4U1UN\"") && strstr(js, "\"last\":{\"utc\":") && strstr(js, "\"trace\":{\"from_ms\":-200,\"step_ms\":27,\"v\":[") &&
        strstr(js, "\"keys\":[") && strstr(js, "\"by_hz\":{\"from\":") && strstr(js, "\"marks\":[[0,"), "the detector's view: %.600s", js);
  const char *seq = strstr(js, "\"seq\":");
  const gint64 sq = seq ? g_ascii_strtoll(seq + 6, NULL, 10) : -1;
  g_free(js);
  js = skim_hd_ncdxf_now_json(h, "17m", sq, now * G_USEC_PER_SEC);
  CHECK(sq > 0 && !strstr(js, "\"last\"") && !strstr(js, "\"beacons\""), "nothing new: %s", js);
  g_free(js);
  /* somebody watches: the slot running, while it runs */
  w[12].amp[0] = skim_ncdxf_synth_amp(2, SIG, RATE);
  const gint64 t4 = t0 + 1440 + skim_ncdxf_slot_s(1, 12);
  air(h, w, t4 - 15, 20, TRUE);                  /* five seconds into 4X6TU's turn */
  js = skim_hd_ncdxf_now_json(h, "17m", sq, (t4 + 5) * G_USEC_PER_SEC);
  const char *lv = strstr(js, "\"live\":{");
  CHECK(lv && strstr(lv, "\"call\":\"4X6TU\",\"known\":true") && strstr(lv, "\"v\":["), "live: %.600s", js);
  if (lv) {                                      /* the 100-W dash stands over the rest */
    double top = -99;
    guint n = 0;
    for (const char *c = strstr(lv, "\"v\":[") + 5; *c && *c != ']'; c = strpbrk(c, ",]")) {
      if (*c == ',') { c++; }
      top = MAX(top, g_ascii_strtod(c, NULL));
      n++;
    }
    printf("live: %u points, the top %+.0f dB over the noise of a dot\n", n, top);
    CHECK(n > 150 && n < 200 && top > 18 && top < 30, "live: %u points, top %.1f", n, top);
  }
  g_free(js);
  w[12].amp[0] = 0;
  skim_hd_ncdxf_free(h);

  /* a restart, our clock corrected by other 0.7 ppm: heard at once, far weaker */
  char *known = NULL, *kp = g_build_filename(dir, "ncdxf-known.tsv", NULL);
  CHECK(g_file_get_contents(kp, &known, NULL, NULL) && strstr(known, "4X6TU\t-6.2") && strstr(known, "lag_ms\t"), "what is known: %s", known);
  g_free(known);
  g_free(kp);
  memset(&s, 0, sizeof s);
  w[12].ppm = -4.5;
  w[6].ppm = -2.4;                               /* (both: it is our clock) */
  w[12].amp[0] = skim_ncdxf_synth_amp(-13, SIG, RATE);
  h = start(dir, NULL, 1.7);
  skim_hd_ncdxf_set_hit_cb(h, on_hit, &s);
  air(h, w, t0 + 1620, 540, FALSE);
  CHECK(s.n[12][SKIM_NCDXF_HEARD] == 3, "after the restart heard %u times of 3", s.n[12][3]);
  js = skim_hd_ncdxf_json(h, "17m", NULL, t0, 180, 12);
  x = st_of(js, "4X6TU");
  CHECK(!strcmp(x, "hhhhh.--.hhh"), "over the restart: %s", x);
  CHECK(strstr(js, "\"off_at\":\"\"") && !strstr(js, "\"off\":true"), "without the list nothing is off");
  g_free(x);
  g_free(js);
  js = skim_hd_ncdxf_json(h, NULL, "nobody", t0, 3600, 1);         /* more cycles than one a bucket */
  x = st_of(js, "4X6TU");
  CHECK(!strcmp(x, "h") && strstr(js, "\"heard\":[8],\"n\":[10]") && !strstr(js, "\"one\""), "an hour in one bucket: %s", js);
  g_free(x);
  g_free(js);
  skim_hd_ncdxf_tick(h, now * G_USEC_PER_SEC);
  js = skim_hd_ncdxf_json(h, "17m", "4X6TU", t0 - 29 * 86400, 86400, 30);   /* a month: the hours' ring */
  x = st_of(js, "4X6TU");
  CHECK(strlen(x) == 30 && x[29] == 'h' && strspn(x, ".") == 29 && strstr(js, "\"heard\":[0,0"), "the hours: %s", x);
  CHECK(strstr(js, ",8],\"n\":"), "the hours' count");
  g_free(x);
  g_free(js);
  char *sj = skim_hd_ncdxf_status_json(h);
  CHECK(g_str_has_prefix(sj, "{\"on\":true,\"bands\":[{\"band\":\"17m\""), "status: %s", sj);
  g_free(sj);
  skim_hd_ncdxf_free(h);
  sj = skim_hd_ncdxf_status_json(NULL);
  CHECK(!strcmp(sj, "{\"on\":false}"), "off: %s", sj);
  g_free(sj);
  g_free(url);
  g_free(csv);
  g_free(dir);
}

/* Our own crystal went 0.8 ppm in five days: one beacon found again tells where
 * the other is, too weak to be found by itself. */
static void moved(void) {
  char *dir = skim_test_tmpdir("skimmer-ncdxf-XXXXXX", NULL), *kp = g_build_filename(dir, "ncdxf-known.tsv", NULL), *t = NULL;
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC, t0 = (now / 3600 - 1) * 3600;
  char *known = g_strdup_printf("lag_ms\t3.0\n4X6TU\t-5.200\t%" G_GINT64_FORMAT "\t9\t0.000\nRR9O\t-1.700\t%" G_GINT64_FORMAT "\t9\t0.000\n", t0 - 5 * 86400, t0 - 5 * 86400);
  g_file_set_contents(kp, known, -1, NULL);
  g_free(known);
  SkimNcdxfSynth w[SKIM_NCDXF_N] = { 0 };
  const double ka = skim_ncdxf_km(LAT, LON, SKIM_NCDXF_BEACON[12].lat, SKIM_NCDXF_BEACON[12].lon), kb = skim_ncdxf_km(LAT, LON, SKIM_NCDXF_BEACON[7].lat, SKIM_NCDXF_BEACON[7].lon);
  w[12] = (SkimNcdxfSynth){ .amp = { skim_ncdxf_synth_amp(2, SIG, RATE) }, .ppm = -6.0, .late = ka * 1.04 / 299792 };
  w[7] = (SkimNcdxfSynth){ .ppm = -2.5, .late = kb * 1.04 / 299792 };
  Seen s = { 0 };
  SkimHdNcdxf *h = start(dir, NULL, 0);
  skim_hd_ncdxf_set_hit_cb(h, on_hit, &s);
  air(h, w, t0, 540, FALSE);
  skim_hd_ncdxf_tick(h, (t0 + 560) * G_USEC_PER_SEC);
  CHECK(g_file_get_contents(kp, &t, NULL, NULL) && (strstr(t, "RR9O\t-2.4") || strstr(t, "RR9O\t-2.5")), "RR9O, unheard, moved with our crystal: %s", t);
  g_free(t);
  w[7].amp[0] = skim_ncdxf_synth_amp(-16, SIG, RATE);
  air(h, w, t0 + 540, 720, FALSE);
  CHECK(s.n[12][SKIM_NCDXF_HEARD] >= 5 && s.n[7][SKIM_NCDXF_HEARD] >= 3, "our crystal moved: 4X6TU heard %u times of 7, RR9O %u of 4", s.n[12][3], s.n[7][3]);
  skim_hd_ncdxf_free(h);
  g_free(kp);
  g_free(dir);
}

static void on_any(guint k, guint b, gint64 utc, int state, const SkimNcdxfHit *o, gpointer user) {
  (void)utc; (void)o;
  if (b == 7) { ((guint (*)[4])user)[k][state]++; }
}

/* Two bands at once, the transmitter 0.2 ppm otherwise on each and their turns ten
 * seconds apart: each finds it by its own two turns. */
static void two_bands(void) {
  const SkimHdNcdxfConfig c = { .have_pos = TRUE, .lat = LAT, .lon = LON, .path_us = (const double[]){ 0, 0 } };
  const double centre[2] = { 14100000 - 1700, CENTRE };
  SkimHdNcdxf *h = skim_hd_ncdxf_new(&c, 2, (const char *const[]){ "20m", "17m" }, centre, (const double[]){ RATE, RATE });
  guint n[2][4] = { { 0 } };
  skim_hd_ncdxf_set_hit_cb(h, on_any, n);
  const gint64 t0 = (g_get_real_time() / G_USEC_PER_SEC / 3600 - 1) * 3600;
  const double late = skim_ncdxf_km(LAT, LON, SKIM_NCDXF_BEACON[7].lat, SKIM_NCDXF_BEACON[7].lon) * 1.04 / 299792;
  float *a = g_new(float, 2 * BLK);
  for (guint i = 0; i < 540 * (guint)RATE / BLK; i++) {
    const double t = i * BLK / RATE;
    for (guint k = 0; k < 2; k++) {
      SkimNcdxfSynth w[SKIM_NCDXF_N] = { 0 };
      w[7] = (SkimNcdxfSynth){ .amp = { skim_ncdxf_synth_amp(0, SIG, RATE) }, .ppm = k ? -1.9 : -1.7, .late = late };
      noise(a, BLK, SIG);
      skim_ncdxf_synth_add(w, k, centre[k], RATE, t0, t, a, NULL, BLK);
      skim_hd_ncdxf_push(h, k, a, NULL, BLK, t0 * G_USEC_PER_SEC + (gint64)(1e6 * (t + (BLK - 1) / RATE)));
    }
  }
  CHECK(n[0][SKIM_NCDXF_HEARD] >= 2 && n[1][SKIM_NCDXF_HEARD] >= 2, "two bands: RR9O heard %u and %u times of 3", n[0][3], n[1][3]);
  g_free(a);
  skim_hd_ncdxf_free(h);
}

int main(int argc, char **argv) {
  if (argc < 2 || !strcmp(argv[1], "detector")) { detector(); }
  if (argc < 2 || !strcmp(argv[1], "module")) { module(); moved(); two_bands(); }
  printf(bad ? "%u FAILED\n" : "ok\n", bad);
  return bad ? 1 : 0;
}
