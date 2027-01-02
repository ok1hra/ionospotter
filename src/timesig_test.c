/* timesig_test.c — the gate `timesig`: every long-wave time signal as its
 * transmitter sends it (timesig_synth.c), late by a known way, on a sample
 * clock that is off, under noise — read, and its marks measured where they
 * are; noise and a bare carrier read as nothing; the RS code and the CRC;
 * and all of them in one 192 kHz band through the product's module, a
 * station made late on purpose found late; and a band on both antennas, each
 * station taken from the one that measures it better (docs/TIMESIGNALS.md).
 *
 *   ionospotter-timesig-test [decoders | band | ab | na]
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decim.h"
#include "headless/timesig.h"
#include "headless/timesig_synth.h"
#include "test_tmp.h"

#define AIR_UTC G_GINT64_CONSTANT(1798680870)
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

typedef struct {
  gint64   t0;                          /* sample 0's UTC second                  */
  double   fs, late;                    /* samples a true second; the way, s      */
  guint    times, wrong, measures;
  double   err, se, freq;               /* the last measure's                     */
  SkimTsTime last;
} Got;

static void on_time(SkimTsDec *d, const SkimTsTime *t, double n, gpointer user) {
  (void)d;
  Got *g = user;
  const double utc = (double)g->t0 + n / g->fs - g->late;
  g->times++;
  if (fabs(utc - (double)t->utc) > 0.02) { g->wrong++; }
  g->last = *t;
}

static void on_measure(SkimTsDec *d, const SkimTsMeasure *m, gpointer user) {
  (void)d;
  Got *g = user;
  const double x = m->n / g->fs - g->late;
  g->measures++;
  g->err = 1e6 * (m->utc ? (double)g->t0 + x - (double)m->utc : x - rint(x));
  g->se = 1e6 * m->se / g->fs;
  g->freq = m->freq_hz;
}

typedef enum { ALL, BARE, NOISE } What;

/* secs of a station at 2 kHz: C/N0 dB-Hz, the clock off by ppm; sent: the signal, id's own or another's */
static SkimTsStatus run_on(SkimTsId id, SkimTsId sent, gint64 t0, guint secs, double cn0, double ppm, double late, What what, Got *g) {
  const double fs = 2000 * (1 + ppm * 1e-6), df = -ppm * 1e-6 * SKIM_TS_STATION[id].hz;
  *g = (Got){ .t0 = t0, .fs = fs, .late = late };
  const SkimTsCb cb = { on_time, on_measure, g };
  SkimTsDec *d = skim_ts_dec_new(id, 2000, 0, &cb);
  SkimTsSynth *s = skim_ts_synth_new(sent);
  const double sig = sqrt(2000 / pow(10, cn0 / 10) / 2), amp = what == NOISE ? 0 : 0.01;
  float iq[2 * 200];
  const guint OS = 32;                  /* an edge falls anywhere in a sample     */
  for (guint64 n = 0; n < (guint64)secs * 2000; ) {
    for (guint k = 0; k < 200; k++, n++) {
      double re = 0, im = 0;
      for (guint o = 0; o < OS && what == ALL; o++) {     /* the mean over a sample   */
        const double t = ((double)n + (o + 0.5) / OS - 0.5) / fs - late + 100;
        double v[2];
        skim_ts_synth_at(s, t0 - 100 + (gint64)floor(t), t - floor(t), v);
        re += v[0] / OS;
        im += v[1] / OS;
      }
      if (what == BARE) { re = 1; }
      const double a = 2 * G_PI * (df * (double)n / 2000 + 0.3), c = cos(a), q = sin(a);
      iq[2 * k] = (float)(amp * (re * c - im * q) + 0.01 * sig * gauss());
      iq[2 * k + 1] = (float)(amp * (re * q + im * c) + 0.01 * sig * gauss());
    }
    skim_ts_dec_push(d, iq, 200);
  }
  SkimTsStatus st;
  skim_ts_dec_status(d, &st);
  skim_ts_dec_free(d);
  skim_ts_synth_free(s);
  return st;
}

static SkimTsStatus run(SkimTsId id, gint64 t0, guint secs, double cn0, double ppm, double late, What what, Got *g) {
  return run_on(id, id, t0, secs, cn0, ppm, late, what, g);
}

static void codes(void) {
  /* a frame off the air (Austria, 2026-12-31 01:34:30 UTC) */
  static const guint8 AIR[12] = { 0x55, 0x55, 0x60, 0xA2, 0x31, 0xE9, 0xBC, 0x6B, 0x02, 0x20, 0x7B, 0xD9 };
  guint8 f[12];
  SkimTsTime t;
  memcpy(f, AIR, 12);
  CHECK(skim_ts_pcsk_decode(f, &t) && t.utc == AIR_UTC && !t.fixed && t.offset_min == 60, "the frame off the air: %" G_GINT64_FORMAT, t.utc);
  guint fixed = 0;
  for (guint i = 0; i < 300; i++) {     /* up to three symbols wrong: put right   */
    memcpy(f, AIR, 12);
    for (guint e = 0; e < 1 + i % 3; e++) {
      const guint sy = (guint)(uni() * 15), bit = sy < 9 ? 27 + 4 * sy : 64 + 4 * (sy - 9), x = 1 + (guint)(uni() * 15);
      for (guint b = 0; b < 4; b++) { if (x >> b & 1) { f[(bit + b) / 8] ^= (guint8)(0x80 >> ((bit + b) % 8)); } }
    }
    const gboolean ok = skim_ts_pcsk_decode(f, &t);
    CHECK(ok && t.utc == AIR_UTC, "RS, case %u", i);
    fixed += ok && t.fixed;
  }
  CHECK(fixed > 200, "RS fixed only %u of 300", fixed);
  CHECK(skim_ts_unix(2026, 12, 31, 1, 34, 30) == AIR_UTC, "dates");
}

static void decoders(const char *only) {
  codes();
  static const struct { double cn0, se; } LIM[SKIM_TS_N] = {      /* C/N0 of the test; µs allowed */
    [SKIM_TS_RTZ] = { 42, 60 }, [SKIM_TS_MSF] = { 45, 90 }, [SKIM_TS_WWVB] = { 45, 90 },
    [SKIM_TS_RBU] = { 42, 60 }, [SKIM_TS_DCF77] = { 45, 90 },
    [SKIM_TS_DCF77P] = { 45, 15 }, [SKIM_TS_ALS162] = { 45, 90 }, [SKIM_TS_PCSK225] = { 52, 400 },
  };
  const gint64 eve = skim_ts_unix(2026, 12, 31, 22, 57, 20), jul = skim_ts_unix(2027, 7, 4, 10, 58, 43);
  for (int i = 0; i < SKIM_TS_N; i++) {
    if (only && strcmp(only, SKIM_TS_STATION[i].key)) { continue; }
    for (guint k = 0; k < 2; k++) {
      Got g;
      const gint64 t0 = k ? jul : eve;
      const double late = k ? 0.0071234 : 0.0018765, ppm = k ? -12.5 : 3.8;
      const SkimTsStatus s = run((SkimTsId)i, t0, 245, LIM[i].cn0 + (getenv("TS_UP") ? atof(getenv("TS_UP")) : 0), ppm, late, ALL, &g);
      printf("%-8s %s: %-7s codes %u (%u wrong, %u failed), mark %+7.1f us (se %.1f), clock %+.3f ppm, C/N0 %.1f, match %.2f\n",
             SKIM_TS_STATION[i].key, k ? "summer" : "winter", skim_ts_state_name(s.state), g.times, g.wrong, s.bad, g.err, g.se,
             -1e6 * g.freq / SKIM_TS_STATION[i].hz, s.cn0, s.match);
      CHECK(s.state == SKIM_TS_LOCKED, "%s not locked", SKIM_TS_STATION[i].key);
      CHECK(g.times >= 2 && !g.wrong, "%s: %u times, %u wrong", SKIM_TS_STATION[i].key, g.times, g.wrong);
      CHECK(g.measures >= 2 && fabs(g.err) < LIM[i].se, "%s: the mark %.1f us off", SKIM_TS_STATION[i].key, g.err);
      CHECK(fabs(-1e6 * g.freq / SKIM_TS_STATION[i].hz - ppm) < 0.1, "%s: the clock %.3f ppm", SKIM_TS_STATION[i].key,
            -1e6 * g.freq / SKIM_TS_STATION[i].hz);
      CHECK(g.last.offset_min == skim_ts_synth_offset((SkimTsId)i, t0), "%s: offset %d", SKIM_TS_STATION[i].key, g.last.offset_min);
      CHECK(fabs(s.cn0 - LIM[i].cn0) < 4, "%s: C/N0 %.1f", SKIM_TS_STATION[i].key, s.cn0);
    }
    Got g;
    SkimTsStatus s = run((SkimTsId)i, eve, 200, 45, 1, 0, BARE, &g);
    CHECK(s.state == SKIM_TS_CARRIER && !g.times && !g.measures, "%s: a bare carrier is %s", SKIM_TS_STATION[i].key, skim_ts_state_name(s.state));
    s = run((SkimTsId)i, eve, 200, 45, 1, 0, NOISE, &g);
    CHECK(s.state == SKIM_TS_NOTHING && !g.times, "%s: noise is %s", SKIM_TS_STATION[i].key, skim_ts_state_name(s.state));
  }
  /* another's signal on the frequency (60 kHz has more than one) says no time: ten minutes of it, strong */
  static const guint8 PAIR[][2] = { { SKIM_TS_WWVB, SKIM_TS_MSF }, { SKIM_TS_WWVB, SKIM_TS_DCF77 }, { SKIM_TS_WWVB, SKIM_TS_RBU }, { SKIM_TS_MSF, SKIM_TS_WWVB } };
  for (guint k = 0; k < G_N_ELEMENTS(PAIR); k++) {
    const SkimTsId i = (SkimTsId)PAIR[k][0];
    if (only && strcmp(only, SKIM_TS_STATION[i].key)) { continue; }
    Got g;
    const SkimTsStatus s = run_on(i, (SkimTsId)PAIR[k][1], eve, 600, 50, 2, 0.003, ALL, &g);
    printf("%-8s on %s: %s, codes %u, failed %u\n", SKIM_TS_STATION[i].key, SKIM_TS_STATION[PAIR[k][1]].name, skim_ts_state_name(s.state), g.times, s.bad);
    CHECK(!g.times && s.state < SKIM_TS_TIME, "%s reads a time in %s", SKIM_TS_STATION[i].key, SKIM_TS_STATION[PAIR[k][1]].name);
  }
}

/* By hand (`ionospotter-timesig-test sweep [station]`): the method's own
 * error — a strong signal through the module's own filter, its marks at places
 * all over a 2-kHz sample (docs/TIMESIGNALS.md). */
static void sweep(const char *only) {
  enum { M = 16, IN = 40 * M, OS = 4 };
  const double fs = 2000.0 * M;
  const guint taps = (guint)(SKIM_TIMESIG_TAPS_MS * 1e-3 * fs / 2) * 2;
  for (int i = 0; i < SKIM_TS_N; i++) {
    if (only && strcmp(only, SKIM_TS_STATION[i].key)) { continue; }
    double lo = INFINITY, hi = -INFINITY;
    GString *l = g_string_new(NULL);
    for (guint k = 0; k < 8; k++) {
      const gint64 t0 = skim_ts_unix(2027, 7, 4, 10, 58, 43);
      const double late = 0.004 + k * 0.0005 / 8;
      Got g = { .t0 = t0, .fs = 2000, .late = late + taps / 2.0 / fs };
      const SkimTsCb cb = { on_time, on_measure, &g };
      SkimTsDec *d = skim_ts_dec_new((SkimTsId)i, 2000, 0, &cb);
      SkimTsSynth *sy = skim_ts_synth_new((SkimTsId)i);
      SkimDecim *dec = skim_decim_new(M, 40, 2000, SKIM_TIMESIG_CUT_HZ, taps);
      double ph[2] = { 1, 0 };
      const double step[2] = { 1, 0 };
      for (guint64 n = 0; n < (guint64)(245 * fs); ) {
        float iq[2 * IN], y[80];
        double o[80];
        for (guint q = 0; q < IN; q++, n++) {
          double re = 0, im = 0;
          for (guint e = 0; e < OS; e++) {
            const double t = ((double)n + (e + 0.5) / OS - 0.5) / fs - late + 100;
            double v[2];
            skim_ts_synth_at(sy, t0 - 100 + (gint64)floor(t), t - floor(t), v);
            re += v[0] / OS;
            im += v[1] / OS;
          }
          iq[2 * q] = (float)(0.01 * re + 1e-4 * gauss());
          iq[2 * q + 1] = (float)(0.01 * im + 1e-4 * gauss());
        }
        skim_decim_shift(dec, iq, IN, ph, step);
        skim_decim_run(dec, o);
        for (guint q = 0; q < 80; q++) { y[q] = (float)o[q]; }
        skim_ts_dec_push(d, y, 40);
      }
      skim_decim_free(dec);
      skim_ts_dec_free(d);
      skim_ts_synth_free(sy);
      g_string_append_printf(l, " %+6.1f", g.err);
      lo = MIN(lo, g.err);
      hi = MAX(hi, g.err);
    }
    printf("%-8s%s  us: %.1f to %.1f\n", SKIM_TS_STATION[i].key, l->str, lo, hi);
    g_string_free(l, TRUE);
  }
}

/* a station's text in the minute's JSON (?minute=1); "" = none; static */
static const char *word(const char *json, const char *key, const char *name) {
  static char out[80];
  char *k = g_strdup_printf("\"key\":\"%s\"", key), *f = g_strdup_printf("\"%s\":\"", name);
  const char *a = strstr(json, k), *b = a ? strstr(a, f) : NULL;
  g_snprintf(out, sizeof out, "%.*s", b ? (int)strcspn(b + strlen(f), "\"") : 0, b ? b + strlen(f) : "");
  g_free(k);
  g_free(f);
  return out;
}

/* ---- the band: all of them at 192 kHz through the product's module ------------------------ */

#define RATE   192000u
#define SECS   260u
#define PPM    2.6                       /* the board's clock; 1.5 of it known     */
#define KNOWN  1.5
#define WIRE   0.0031                    /* the wire's delay at its best, s        */
#define ON_PURPOSE 0.000500              /* RBU sent that much late                */

static double field(const char *json, const char *key, const char *name) {   /* a station's number */
  char *k = g_strdup_printf("\"key\":\"%s\"", key), *f = g_strdup_printf("\"%s\":", name);
  const char *a = strstr(json, k), *end = a ? strstr(a + 1, "\"key\":") : NULL, *b = a ? strstr(a, f) : NULL;
  const double v = b && (!end || b < end) && strncmp(b + strlen(f), "null", 4) ? g_ascii_strtod(b + strlen(f), NULL) : NAN;
  g_free(k);
  g_free(f);
  return v;
}

/* Everything the band's transmitters send, as it comes here: the way each
 * takes, the board's clock PPM off, its oscillator's word by the KNOWN part. */
enum { LINE = 40, OS = 4 };              /* a block: 40 lines, the envelopes at 8 kHz between them */
typedef struct {
  SkimTsSynth *sy[SKIM_TS_N];
  double late[SKIM_TS_N], c[SKIM_TS_N][2], st[SKIM_TS_N][2], e0[SKIM_TS_N][2], e1[SKIM_TS_N][2];
  double ft;
  gint64 t0;
  guint64 n;
  guint  up;
} Air;

static void air_init(Air *s, SkimHdTimesig *h, double centre, guint rate, gint64 t0) {
  /* each station's way here, as the module will take it off */
  char *j = skim_hd_timesig_json(h, 0, NULL, FALSE, t0 * G_USEC_PER_SEC);
  memset(s, 0, sizeof *s);
  s->ft = rate * (1 + PPM * 1e-6);
  s->t0 = t0;
  s->up = rate / 8000;
  const double word = (double)llround(centre / (1 + KNOWN * 1e-6));
  for (int i = 0; i < SKIM_TS_N; i++) {
    if (!skim_timesig_covers(centre, rate, SKIM_TS_STATION[i].hz) || isnan(field(j, SKIM_TS_STATION[i].key, "way_us"))) { continue; }   /* (WWVB or MSF) */
    s->late[i] = 1e-6 * field(j, SKIM_TS_STATION[i].key, "way_us") + (i == SKIM_TS_RBU ? ON_PURPOSE : 0);
    CHECK(s->late[i] > 0.0005 && s->late[i] < 0.04, "%s: a way of %.0f us", SKIM_TS_STATION[i].key, 1e6 * s->late[i]);
    const double a = 2 * G_PI * (SKIM_TS_STATION[i].hz - word * (1 + PPM * 1e-6)) / s->ft;
    s->c[i][0] = 1;
    s->st[i][0] = cos(a);
    s->st[i][1] = sin(a);
    if (i != SKIM_TS_DCF77P) { s->sy[i] = skim_ts_synth_new((SkimTsId)i); }   /* one transmitter: DCF77's */
  }
  g_free(j);
}

static void air_free(Air *s) {
  for (int i = 0; i < SKIM_TS_N; i++) { skim_ts_synth_free(s->sy[i]); }
}

/* The next LINE·up samples; ga, gb: each station's strength on the two
 * antennas (iq_b NULL: one antenna, every one 1). */
static void air_block(Air *s, float *iq, float *iq_b, const double *ga, const double *gb) {
  const guint up = s->up, len = LINE * up;
  memset(iq, 0, 2 * len * sizeof(float));
  if (iq_b) { memset(iq_b, 0, 2 * len * sizeof(float)); }
  for (guint g = 0; g < LINE; g++) {
    for (int i = 0; i < SKIM_TS_N; i++) {
      if (!s->sy[i]) { continue; }
      double *c = s->c[i], *e0 = s->e0[i], *e1 = s->e1[i];
      memcpy(e0, e1, sizeof s->e0[i]);
      e1[0] = e1[1] = 0;
      for (guint o = 0; o < OS; o++) {
        const double t = ((double)(s->n + (g + 1) * up) + ((o + 0.5) / OS - 0.5) * up) / s->ft - s->late[i] + 100;
        double v[2];
        skim_ts_synth_at(s->sy[i], s->t0 - 100 + (gint64)floor(t), t - floor(t), v);
        e1[0] += v[0] / OS;
        e1[1] += v[1] / OS;
      }
      for (guint k = 0; k < up; k++) {
        const double f = (double)k / up, a = e0[0] + f * (e1[0] - e0[0]), b = e0[1] + f * (e1[1] - e0[1]);
        const double u = 0.01 * (a * c[0] - b * c[1]), v = 0.01 * (a * c[1] + b * c[0]);
        float *y = iq + 2 * (g * up + k);
        y[0] += (float)(iq_b ? ga[i] * u : u);
        y[1] += (float)(iq_b ? ga[i] * v : v);
        if (iq_b) {
          y = iq_b + 2 * (g * up + k);
          y[0] += (float)(gb[i] * u);
          y[1] += (float)(gb[i] * v);
        }
        const double re = c[0] * s->st[i][0] - c[1] * s->st[i][1];
        c[1] = c[0] * s->st[i][1] + c[1] * s->st[i][0];
        c[0] = re;
      }
    }
  }
  s->n += len;
  for (int i = 0; i < SKIM_TS_N; i++) {                  /* the turning kept on its circle */
    if (!s->sy[i]) { continue; }
    const double m = 1 / hypot(s->c[i][0], s->c[i][1]);
    s->c[i][0] *= m;
    s->c[i][1] *= m;
  }
}

static void noise(float *iq, guint n, double amp) {
  for (guint k = 0; k < 2 * n; k++) { iq[k] += (float)(amp * (uni() + uni() + uni() - 1.5)); }
}

static void band(const char *dir) {
  const gint64 t0 = skim_ts_unix(2026, 12, 31, 22, 56, 47);
  const double centre = SKIM_TIMESIG_CENTRE_HZ, rate = RATE, lat = 50.1, lon = 14.4;
  const gboolean on = TRUE;
  const char *name = "LF";
  const SkimHdTimesigConfig cfg = { .band_on = &on, .dir = dir, .have_pos = TRUE, .lat = lat, .lon = lon, .lat_out = 50.5, .lon_out = 15,
                                    .clock_ppm = KNOWN, .now_us = (t0 + SECS) * G_USEC_PER_SEC };
  SkimHdTimesig *h = skim_hd_timesig_new(&cfg, 1, &name, &centre, &rate);
  Air air;
  air_init(&air, h, centre, RATE, t0);
  enum { BLOCK = LINE * RATE / 8000 };
  float *iq = g_new(float, 2 * BLOCK);
  while (air.n < (guint64)SECS * RATE) {
    air_block(&air, iq, NULL, NULL, NULL);
    noise(iq, BLOCK, 0.01);                              /* ~ 53 dB-Hz                     */
    const double at = (double)air.n / air.ft;
    if (at > 100.2 && at < 101.4) { continue; }          /* 1.2 s of the wire lost         */
    const gint64 now = t0 * G_USEC_PER_SEC + (gint64)llrint(1e6 * (at + WIRE + 0.004 * uni() * uni()));
    skim_hd_timesig_push_mono(h, 0, iq, BLOCK, now, now - 5000000);
  }
  g_free(iq);
  air_free(&air);
  const gint64 end = (t0 + SECS) * G_USEC_PER_SEC;
  char *j = skim_hd_timesig_json(h, 1, NULL, FALSE, end);
  char *co = skim_hd_timesig_json(h, 1, NULL, TRUE, end), *sj = skim_hd_timesig_status_json(h);
  CHECK(strstr(j, "\"ref\":\"dcf77p\"") && strstr(sj, "\"band\":\"LF\",\"stations\":6,\"locked\":6}"), "the band: %s", sj);
  CHECK(!strstr(j, "\"wwvb\""), "band: WWVB is another continent's");
  for (int i = 0; i < SKIM_TS_N; i++) {
    const char *k = SKIM_TS_STATION[i].key;
    if (i == SKIM_TS_WWVB) { continue; }
    const double dev = field(j, k, "dev_us"), pc = field(j, k, "pc_us"), clk = field(j, k, "clock_ppm"), so = field(j, k, "seconds_off");
    printf("band     %-8s %+7.1f us against dcf77p, %+7.1f against this computer, clock %+.3f ppm, snr %.0f, off %g s\n", k, dev, pc, clk,
           field(j, k, "snr"), so);
    const double want = i == SKIM_TS_RBU ? 1e6 * ON_PURPOSE : 0;
    CHECK(fabs(dev - want) < (i == SKIM_TS_PCSK225 ? 250 : 60), "band: %s is %.1f us off, not %.0f", k, dev, want);
    CHECK(fabs(pc - want - 1e6 * WIRE) < (i == SKIM_TS_PCSK225 ? 300 : 110), "band: %s is %.1f us late here", k, pc);
    CHECK(fabs(clk - PPM) < 0.05, "band: %s's clock %.3f", k, clk);
    CHECK(so == 0, "band: %s is %.0f s off", k, so);
    CHECK(fmod(field(co, k, "dev_us"), 1000) == 0 && fmod(field(co, k, "pc_us"), 1000) == 0 && isnan(field(co, k, "se_us")),
          "from outside: %s", k);
  }
  CHECK(fabs(field(co, "rbu", "pc_us") - 1000 * rint((1e6 * (WIRE + ON_PURPOSE)) / 1000)) < 1100, "from outside, RBU here");
  /* the minute for the page's tape: every station's symbols up to its second (here
   * the eighth of a minute), the last minute's whole; PCSK225 by its 3-s steps */
  char *mi = skim_hd_timesig_minute_json(h);
  for (int i = 0; i < SKIM_TS_N; i++) {
    const char *k = SKIM_TS_STATION[i].key;
    if (i == SKIM_TS_WWVB) { continue; }
    const guint step = i == SKIM_TS_PCSK225 ? 3 : 1;
    char *now = g_strdup(word(mi, k, "bits")), *was = g_strdup(word(mi, k, "was"));
    const double sec = field(mi, k, "sec");
    printf("band     %-8s its second %.0f: %s, the minute before %s\n", k, sec, now, was);
    CHECK(sec >= 1 && sec <= 7 && strlen(was) == 60 / step && strlen(now) == (step == 3 ? 20 : sec + 1), "band: %s's minute", k);
    /* the synthesizer sends the time in these four of the twenty, other frames or nothing in the rest */
    CHECK(step == 1 || (!strcmp(was, "10100000000010000100") && (now[0] == '1' || now[0] == ' ') && now[4] == ' '), "band: %s's steps: %s", k, was);
    g_free(now);
    g_free(was);
  }
  CHECK(!strstr(mi, "\"wwvb\"") && !strstr(mi, "utc"), "band: the minute holds no time");
  g_free(mi);
  g_free(sj);
  g_free(co);
  skim_hd_timesig_tick(h, end + 60 * G_USEC_PER_SEC);
  skim_hd_timesig_free(h);
  h = skim_hd_timesig_new(&cfg, 1, &name, &centre, &rate);    /* the next start has the minutes */
  char *j2 = skim_hd_timesig_json(h, 1, NULL, FALSE, end);
  const char *a = strstr(j, "\"hist\":"), *b = strstr(j2, "\"hist\":");
  guint num = 0;
  for (const char *x = a; x && *x; x++) { num += *x == '.'; }
  CHECK(a && b && num > 40, "the hour's minutes: %u numbers", num);
  if (a && b && strcmp(a, b)) {          /* the file's two digits: the last one may differ */
    guint n1 = 0;
    for (const char *x = b; *x; x++) { n1 += *x == '.'; }
    CHECK(n1 == num, "read back %u of %u numbers", n1, num);
  }
  g_free(j);
  g_free(j2);
  skim_hd_timesig_free(h);
}

/* ---- a band on both antennas: the lower four at 48 kHz, each antenna alone ---------------- */

#define AB_RATE 48000u
#define AB_SECS 860u
#define AB_RAW_US 5000000                /* the raw clock is that far behind UTC   */
#define AB_SET 345.0                     /* s: this computer's clock is set …      */
#define AB_SET_US 300000                 /* … that far ahead                       */
#define AB_TURN 330.0                    /* s: from then on MSF is the stronger on IN2 */

static double ab_of(const char *json, const char *key, guint ant, const char *name) {   /* one antenna's number */
  char *k = g_strdup_printf("\"key\":\"%s\"", key), *f = g_strdup_printf("\"%s\":", name);
  const char *a = strstr(json, k), *b = a ? strstr(a, "\"ants\":[{") : NULL;
  if (b && ant) { b = strstr(b + 1, "},{"); }
  b = b ? strstr(b, f) : NULL;
  const double v = b && strncmp(b + strlen(f), "null", 4) ? g_ascii_strtod(b + strlen(f), NULL) : NAN;
  g_free(k);
  g_free(f);
  return v;
}

static guint lines_of(const char *dir, gint64 t, const char *key, const char *tail) {   /* the day's file */
  GDateTime *d = g_date_time_new_from_unix_utc(t);
  char *n = g_date_time_format(d, "%Y-%m-%d.tsv"), *p = g_build_filename(dir, "timesig", n, NULL), *txt = NULL, *k = g_strdup_printf("\t%s\t", key);
  guint got = 0;
  if (g_file_get_contents(p, &txt, NULL, NULL)) {
    char **l = g_strsplit(txt, "\n", -1);
    for (char **x = l; *x; x++) { got += strstr(*x, k) && g_str_has_suffix(*x, tail); }
    g_strfreev(l);
  }
  g_free(txt);
  g_free(k);
  g_free(p);
  g_free(n);
  g_date_time_unref(d);
  return got;
}

static double kms(const char *json) {   /* the palette's "km"                     */
  const char *p = strstr(json, "\"km\":");
  return p ? g_ascii_strtod(p + 5, NULL) : NAN;
}

static double km_to(SkimTsId id, double lat, double lon) { return 10 * rint(skim_timesig_way_us(id, lat, lon) * 0.299792458 / 10); }

static void band_ab(const char *dir) {
  const gint64 t0 = skim_ts_unix(2026, 12, 30, 10, 2, 13);
  const double centre = 68000, rate = AB_RATE;
  const gboolean on = TRUE;
  const char *name = "LF";
  const double path = 1e6 * WIRE, path_sd = 40;          /* the averaged clock takes the wire off */
  SkimHdTimesigConfig cfg = { .band_on = &on, .band_ab = &on, .dir = dir, .have_pos = TRUE, .lat = 50.1, .lon = 14.4, .lat_out = 50.5,
                              .lon_out = 15, .clock_ppm = KNOWN, .path_us = &path, .path_sd_us = &path_sd, .ideal = TRUE,
                              .now_us = (t0 + AB_SECS) * G_USEC_PER_SEC };
  SkimHdTimesig *h = skim_hd_timesig_new(&cfg, 1, &name, &centre, &rate);
  Air air;
  air_init(&air, h, centre, AB_RATE, t0);
  /* RTZ on IN1 alone, RBU on IN2 alone; DCF77 and at first MSF on both, one 14 dB
   * down (less by its SNR: a strong one's own modulation counts as noise) */
  double ga[SKIM_TS_N] = { [SKIM_TS_RTZ] = 1, [SKIM_TS_MSF] = 1, [SKIM_TS_DCF77] = 0.2 };
  double gb[SKIM_TS_N] = { [SKIM_TS_RBU] = 1, [SKIM_TS_MSF] = 0.2, [SKIM_TS_DCF77] = 1 };
  enum { BLOCK = LINE * AB_RATE / 8000 };
  float *iq = g_new(float, 2 * BLOCK), *iq_b = g_new(float, 2 * BLOCK);
  gboolean turned = FALSE;
  gint64 now = 0, raw = 0, ticked = 0;
  while (air.n < (guint64)AB_SECS * AB_RATE) {
    const double at = (double)(air.n + BLOCK) / air.ft;
    if (!turned && at > AB_TURN) {
      turned = TRUE;
      char *j = skim_hd_timesig_json(h, 0, NULL, FALSE, now);
      static const gint8 WANT[SKIM_TS_N] = { 0, 0, -1, 1, 1, 1, -1, -1 };
      for (int i = 0; i < SKIM_TS_N; i++) {
        const char *k = SKIM_TS_STATION[i].key;
        if (WANT[i] < 0) { continue; }
        printf("ab       %-8s from IN%.0f: %+7.1f us against %s, IN1 %.0f dB, IN2 %.0f dB, IN2 after IN1 %+.1f us\n", k, 1 + field(j, k, "ant"),
               field(j, k, "dev_us"), strstr(j, "\"ref\":\"dcf77p\"") ? "dcf77p" : "?", ab_of(j, k, 0, "snr"), ab_of(j, k, 1, "snr"), field(j, k, "ab_us"));
        CHECK(field(j, k, "ant") == WANT[i], "ab: %s is taken from IN%.0f", k, 1 + field(j, k, "ant"));
        CHECK(fabs(field(j, k, "dev_us") - (i == SKIM_TS_RBU ? 1e6 * ON_PURPOSE : 0)) < 60, "ab: %s is %.1f us off", k, field(j, k, "dev_us"));
        CHECK(field(j, k, "seconds_off") == 0, "ab: %s is %.0f s off", k, field(j, k, "seconds_off"));
        const gboolean both = i == SKIM_TS_MSF || i == SKIM_TS_DCF77 || i == SKIM_TS_DCF77P;
        CHECK(both ? fabs(field(j, k, "ab_us")) < 100 : isnan(field(j, k, "ab_us")), "ab: %s on IN2 %.1f us after IN1", k, field(j, k, "ab_us"));
        CHECK(!both || (ab_of(j, k, WANT[i], "se_us") < ab_of(j, k, !WANT[i], "se_us") &&
                        ab_of(j, k, WANT[i], "snr") > ab_of(j, k, !WANT[i], "snr") + 6), "ab: %s: the antennas' errors", k);
      }
      CHECK(strstr(j, "\"ants\":2,\"b_missing\":false"), "ab: antenna B is there");
      char *co = skim_hd_timesig_json(h, 0, NULL, TRUE, now), *sj = skim_hd_timesig_status_json(h);
      CHECK(isnan(ab_of(co, "msf", 0, "se_us")) && isnan(field(co, "msf", "ab_us")) && ab_of(co, "msf", 0, "snr") > 10, "ab: from outside");
      CHECK(strstr(sj, "\"stations\":4,\"locked\":4}"), "ab: %s", sj);
      g_free(sj);
      g_free(co);
      g_free(j);
      ga[SKIM_TS_MSF] = 0.2;
      gb[SKIM_TS_MSF] = 1;
    }
    air_block(&air, iq, iq_b, ga, gb);
    noise(iq, BLOCK, 0.005);
    noise(iq_b, BLOCK, 0.005);
    now = t0 * G_USEC_PER_SEC + (gint64)llrint(1e6 * (at + WIRE + 0.004 * uni() * uni()));
    raw = now - AB_RAW_US;
    if (at > AB_SET) { now += AB_SET_US; }               /* this computer's clock is set wrong */
    /* antenna B away for five seconds, and at the end */
    skim_hd_timesig_push2_mono(h, 0, iq, (at > 250 && at < 255) || at > AB_SECS - 8 ? NULL : iq_b, BLOCK, now, raw);
    if (now / G_USEC_PER_SEC != ticked) {
      ticked = now / G_USEC_PER_SEC;
      skim_hd_timesig_tick(h, now);
    }
  }
  /* the averaged clock: UTC off the raw clock, whatever this computer's says;
   * RBU, sent late on purpose, is not in it */
  SkimTimesigNow av;
  const gboolean runs = skim_hd_timesig_now(h, raw, &av);
  const double err = av.utc_us - (double)(raw + AB_RAW_US);
  printf("ab       the averaged clock: %+.1f us off, said to be sure to %.0f us, over %u minutes, by %s, stations 0x%x\n", err, av.sigma_us, av.minutes,
         av.best < 0 ? "-" : SKIM_TS_STATION[av.best].name, av.used);
  CHECK(runs && !av.hold && av.minutes >= 8, "ab: the averaged clock runs (%u minutes)", av.minutes);
  CHECK(fabs(err) < 60 && av.sigma_us > 40 && av.sigma_us < 90, "ab: the averaged clock is %.1f us off, sure to %.0f", err, av.sigma_us);
  CHECK(!(av.used & (1u << SKIM_TS_RBU)) && (av.used & (1u << SKIM_TS_DCF77P)) && (av.used & (1u << SKIM_TS_MSF)), "ab: averaged of 0x%x", av.used);
  CHECK(fabs(av.ppm) < 0.3, "ab: the raw clock's rate %.3f ppm", av.ppm);
  SkimTimesigNow hd;
  CHECK(skim_hd_timesig_now(h, raw + 1200 * (gint64)G_USEC_PER_SEC, &hd) && hd.hold && hd.sigma_us > av.sigma_us + 50 &&
        fabs(hd.utc_us - (double)(raw + 1200 * (gint64)G_USEC_PER_SEC + AB_RAW_US)) < 400, "ab: it goes on with no station");
  CHECK(!skim_hd_timesig_now(h, raw + 5 * 3600 * (gint64)G_USEC_PER_SEC, &hd), "ab: … but not for ever");
  /* the top bar's: UTC at this moment though this computer's clock is wrong; no
   * station for ten minutes is said; none for five hours, or no band: no clock */
  static const struct { gint64 on_s; const char *hold; } BAR[] = { { 0, "\"hold\":false," }, { 600, "\"hold\":true," }, { 5 * 3600, NULL } };
  for (guint i = 0; i < G_N_ELEMENTS(BAR); i++) {
    for (int coarse = 0; coarse < 2; coarse++) {
      const gint64 on = BAR[i].on_s * G_USEC_PER_SEC;
      char *c = skim_hd_timesig_clock_json(h, coarse, now + on);
      const double off = BAR[i].hold && g_str_has_prefix(c, "{\"utc_ms\":")
                           ? g_ascii_strtod(c + strlen("{\"utc_ms\":"), NULL) - (double)(raw + AB_RAW_US + on) / 1000 : NAN;
      CHECK(BAR[i].hold ? fabs(off) < (coarse ? 1.5 : 1) && strstr(c, BAR[i].hold) && strstr(c, "\"best\":\"dcf77p\"") : !strcmp(c, "null"),
            "ab: the top bar's clock %d s on: %s (%.3f ms off)", (int)BAR[i].on_s, c, off);
      g_free(c);
    }
  }
  char *none = skim_hd_timesig_clock_json(NULL, FALSE, now);
  CHECK(!strcmp(none, "null"), "ab: the top bar's clock with no band: %s", none);
  g_free(none);
  g_free(iq);
  g_free(iq_b);
  air_free(&air);
  const gint64 end = (t0 + AB_SECS) * G_USEC_PER_SEC;
  char *j = skim_hd_timesig_json(h, 1, NULL, FALSE, end);
  CHECK(field(j, "msf", "ant") == 1 && fabs(field(j, "msf", "dev_us")) < 60, "ab: MSF, now the stronger on IN2, is taken from IN%.0f, %.1f us off",
        1 + field(j, "msf", "ant"), field(j, "msf", "dev_us"));
  CHECK(field(j, "dcf77", "ant") == 1 && field(j, "rtz", "ant") == 0, "ab: the others stay where they were");
  CHECK(strstr(j, "\"b_missing\":true"), "ab: antenna B gone at the end");
  const char *avj = strstr(j, "\"avg\":{\"state\":\"on\""), *pcj = avj ? strstr(avj, "\"pc_us\":") : NULL;
  CHECK(pcj && fabs(g_ascii_strtod(pcj + 8, NULL) - AB_SET_US) < 60, "ab: this computer's clock is ahead by %.0f us", pcj ? g_ascii_strtod(pcj + 8, NULL) : NAN);
  char *co = skim_hd_timesig_json(h, 0, NULL, TRUE, end);
  avj = strstr(co, "\"avg\":{");
  pcj = avj ? strstr(avj, "\"pc_us\":") : NULL;
  const char *sgj = avj ? strstr(avj, "\"sigma_us\":") : NULL;
  const double sg = sgj ? g_ascii_strtod(sgj + 11, NULL) : 0;
  CHECK(pcj && fmod(g_ascii_strtod(pcj + 8, NULL), 1000) == 0 && strstr(avj, "\"path_us\":null"), "ab: averaged, from outside");
  /* each station against the averaged clock: RBU late by what it was sent, and
   * left out; from outside nothing of it, nor while the clock goes on alone */
  const char *sayj = strstr(j, "\"says\":{");
  static const SkimTsId SAYS[] = { SKIM_TS_RTZ, SKIM_TS_MSF, SKIM_TS_DCF77P, SKIM_TS_RBU };
  for (guint i = 0; i < G_N_ELEMENTS(SAYS); i++) {
    const char *k = SKIM_TS_STATION[SAYS[i]].key;
    const gboolean late = SAYS[i] == SKIM_TS_RBU;
    char *at = g_strdup_printf("\"%s\":{\"off_us\":", k);
    const char *o = sayj ? strstr(sayj, at) : NULL, *s = o ? strstr(o, "\"sd_us\":") : NULL;
    const double off = o ? g_ascii_strtod(o + strlen(at), NULL) : NAN, sd = s ? g_ascii_strtod(s + 8, NULL) : NAN;
    g_free(at);
    char *in = g_strdup_printf("\"sd_us\":%.0f,\"in\":%s}", sd, late ? "false" : "true");
    printf("ab       %-8s puts the second %+.1f us after the averaged clock, sure to %.0f\n", k, off, sd);
    CHECK(fabs(off - (late ? 1e6 * ON_PURPOSE : 0)) < 70 && sd >= 10 && sd < 130 && g_str_has_prefix(s, in), "ab: what %s says: %.1f, %.0f", k, off, sd);
    g_free(in);
  }
  CHECK(!strstr(co, "\"says\""), "ab: what each station says, from outside");
  char *ho = skim_hd_timesig_json(h, 0, NULL, FALSE, end + 1200 * (gint64)G_USEC_PER_SEC);
  CHECK(strstr(ho, "\"state\":\"hold\"") && !strstr(ho, "\"says\""), "ab: what each station said 20 minutes ago");
  g_free(ho);
  CHECK(sg >= 40 && sg <= 100 && fmod(sg, 10) == 0, "ab: how sure it is, from outside to 10 us: %.0f", sg);
  g_free(co);
  /* what the palette is given: seconds from their own marks */
  static const struct { const char *key; guint n; const char *kind; SkimTsId id; } SEE[] = { { "msf", 14, "level", SKIM_TS_MSF }, { "dcf77p", 14, "code", SKIM_TS_DCF77P } };
  for (guint i = 0; i < G_N_ELEMENTS(SEE); i++) {
    char *sc = skim_hd_timesig_scope_json(h, SEE[i].key, G_MININT64, FALSE, end);
    guint n = 0;
    for (const char *p = sc; (p = strstr(p, "\"v\":[")); p++) { n++; }
    const char *kd = strstr(sc, "\"kind\":\""), *was = strstr(sc, "\"was\":\"");
    CHECK(n >= SEE[i].n - 2 && n <= SEE[i].n && kd && g_str_has_prefix(kd + 8, SEE[i].kind) && was && strcspn(was + 7, "\"") == 60,
          "ab: %s seen: %u seconds", SEE[i].key, n);
    /* … where its transmitter is, and how far: from outside by the map's own place */
    char *out = skim_hd_timesig_scope_json(h, SEE[i].key, end, TRUE, end);
    const double km = kms(sc), km_out = kms(out), want = km_to(SEE[i].id, cfg.lat, cfg.lon), want_out = km_to(SEE[i].id, cfg.lat_out, cfg.lon_out);
    CHECK(strstr(sc, "\"place\":\"") && km == want && km_out == want_out && want != want_out, "ab: %s is %.0f km far, from outside %.0f",
          SEE[i].key, km, km_out);
    g_free(out);
    g_free(sc);
  }
  CHECK(strstr(j, "\"cn0_a\":{\"rtz\"") && strstr(j, "\"cn0_b\":{") && strstr(j, "\"ant\":{\"rtz\""), "ab: both antennas over time");
  skim_hd_timesig_tick(h, end + 60 * G_USEC_PER_SEC);
  skim_hd_timesig_free(h);
  const guint a0 = lines_of(dir, t0, "msf", "\ta\t0"), a1 = lines_of(dir, t0, "msf", "\ta\t1"), b0 = lines_of(dir, t0, "msf", "\tb\t0"),
              b1 = lines_of(dir, t0, "msf", "\tb\t1");
  printf("ab       msf in the day's file: IN1 %u minutes, %u of them used; IN2 %u, %u used\n", a0 + a1, a1, b0 + b1, b1);
  CHECK(a1 >= 5 && b1 >= 1 && b0 >= 5, "ab: the file's lines");
  CHECK(!lines_of(dir, t0, "rbu", "\ta\t1") && lines_of(dir, t0, "rbu", "\tb\t1") > 8, "ab: RBU in the file");
  h = skim_hd_timesig_new(&cfg, 1, &name, &centre, &rate);    /* the next start goes on from the same antennas */
  char *j2 = skim_hd_timesig_json(h, 1, NULL, FALSE, end);
  CHECK(field(j2, "msf", "ant") == 1 && field(j2, "rtz", "ant") == 0, "ab: read back, MSF from IN%.0f", 1 + field(j2, "msf", "ant"));
  const char *x = strstr(j, "\"ant\":{"), *y = strstr(j2, "\"ant\":{");
  CHECK(x && y && !strcmp(x, y), "ab: read back, the antennas over time");
  skim_hd_timesig_free(h);
  cfg.band_ab = NULL;                                   /* … and on one antenna the file is read just as well */
  h = skim_hd_timesig_new(&cfg, 1, &name, &centre, &rate);
  char *j3 = skim_hd_timesig_json(h, 1, NULL, FALSE, end);
  CHECK(!strstr(j3, "\"ant") && fabs(field(j3, "msf", "dev_us") - field(j2, "msf", "dev_us")) < 0.2, "ab: then on one antenna");
  skim_hd_timesig_free(h);
  g_free(j);
  g_free(j2);
  g_free(j3);
}

/* ---- a station in North America: WWVB in MSF's place --------------------------------------- */

#define NA_SECS 330u

static void band_na(void) {
  /* who has which: 60 kHz is the nearer's, the rest everybody's */
  static const struct { double lat, lon; gboolean pos, wwvb; } WHO[] = {
    { 50.1, 14.4, TRUE, FALSE }, { 44.9, -93.3, TRUE, TRUE }, { 42.4, -71.1, TRUE, TRUE }, { 64.1, -21.9, TRUE, FALSE },   /* Prague, Minneapolis, Boston, Reykjavik */
    { 21.3, -157.9, TRUE, TRUE }, { 19.4, -99.1, TRUE, TRUE }, { 0, 0, FALSE, FALSE },                                  /* Honolulu, Mexico, no locator */
  };
  for (guint i = 0; i < G_N_ELEMENTS(WHO); i++) {
    guint n = 0;
    for (int k = 0; k < SKIM_TS_N; k++) { n += skim_timesig_near((SkimTsId)k, WHO[i].pos, WHO[i].lat, WHO[i].lon); }
    CHECK(n == SKIM_TS_N - 1 && skim_timesig_near(SKIM_TS_WWVB, WHO[i].pos, WHO[i].lat, WHO[i].lon) == WHO[i].wwvb &&
          skim_timesig_near(SKIM_TS_MSF, WHO[i].pos, WHO[i].lat, WHO[i].lon) != WHO[i].wwvb, "na: place %u has %u", i, n);
  }
  /* in Europe (Prague, London, Helsinki, Athens) these are the six nearest transmitters: the one left out is the farthest */
  static const double EU[][2] = { { 50.1, 14.4 }, { 51.5, -0.1 }, { 60.2, 24.9 }, { 38.0, 23.7 } };
  for (guint i = 0; i < G_N_ELEMENTS(EU); i++) {
    double in = 0, out = INFINITY;
    guint sites = 0;
    for (int k = 0; k < SKIM_TS_N; k++) {
      const double w = skim_timesig_way_us((SkimTsId)k, EU[i][0], EU[i][1]);
      if (!skim_timesig_near((SkimTsId)k, TRUE, EU[i][0], EU[i][1])) { out = MIN(out, w); continue; }
      in = MAX(in, w);
      sites += k != SKIM_TS_DCF77P;     /* DCF77's two are one transmitter */
    }
    CHECK(sites == 6 && in < out, "na: Europe's place %u has %u transmitters, the farthest %.0f us, left out %.0f", i, sites, in, out);
    printf("europe   place %u: %u transmitters, the farthest %.0f km, left out %.0f km\n", i, sites, in * 0.299792, out * 0.299792);
  }
  char *near = skim_timesig_near_json(TRUE, 44.9, -93.3), *none = skim_timesig_near_json(FALSE, 0, 0);
  CHECK(!strcmp(near, "[\"rtz\",\"wwvb\",\"rbu\",\"dcf77\",\"dcf77p\",\"als162\",\"pcsk225\"]"), "na: near %s", near);
  CHECK(!strcmp(none, "[\"rtz\",\"msf\",\"rbu\",\"dcf77\",\"dcf77p\",\"als162\",\"pcsk225\"]"), "na: with no locator %s", none);
  g_free(near);
  g_free(none);
  /* over the new year of a leap year's day 366 → 1 (2028-12-31): the day of the year, the year, the frame naming its own minute */
  const gint64 t0 = skim_ts_unix(2028, 12, 31, 23, 56, 41);
  const double centre = 68000, rate = AB_RATE, path = 1e6 * WIRE, path_sd = 40;
  const gboolean on = TRUE;
  const char *name = "LF";
  const SkimHdTimesigConfig cfg = { .band_on = &on, .have_pos = TRUE, .lat = 44.9, .lon = -93.3, .lat_out = 45, .lon_out = -93, .clock_ppm = KNOWN,
                                    .path_us = &path, .path_sd_us = &path_sd, .ideal = TRUE, .now_us = (t0 + NA_SECS) * G_USEC_PER_SEC };
  SkimHdTimesig *h = skim_hd_timesig_new(&cfg, 1, &name, &centre, &rate);
  Air air;
  air_init(&air, h, centre, AB_RATE, t0);
  double ga[SKIM_TS_N] = { [SKIM_TS_WWVB] = 0.3 };       /* the others do not reach over the ocean */
  enum { BLOCK = LINE * AB_RATE / 8000 };
  float *iq = g_new(float, 2 * BLOCK), *iq_b = g_new(float, 2 * BLOCK);
  gint64 now = 0, ticked = 0;
  while (air.n < (guint64)NA_SECS * AB_RATE) {
    const double at = (double)(air.n + BLOCK) / air.ft;
    air_block(&air, iq, iq_b, ga, ga);
    noise(iq, BLOCK, 0.005);
    now = t0 * G_USEC_PER_SEC + (gint64)llrint(1e6 * (at + WIRE + 0.004 * uni() * uni()));
    skim_hd_timesig_push_mono(h, 0, iq, BLOCK, now, now - AB_RAW_US);
    if (now / G_USEC_PER_SEC != ticked) {
      ticked = now / G_USEC_PER_SEC;
      skim_hd_timesig_tick(h, now);
    }
  }
  g_free(iq);
  g_free(iq_b);
  air_free(&air);
  char *j = skim_hd_timesig_json(h, 1, NULL, FALSE, now), *sj = skim_hd_timesig_status_json(h);
  printf("na       wwvb: %+.1f us late here, snr %.0f; %s\n", field(j, "wwvb", "pc_us"), field(j, "wwvb", "snr"), sj);
  CHECK(strstr(j, "\"ref\":\"wwvb\"") && !strstr(j, "\"msf\"") && strstr(sj, "\"stations\":4,\"locked\":1}"), "na: %s", sj);
  CHECK(fabs(field(j, "wwvb", "pc_us") - 1e6 * WIRE) < 110, "na: WWVB is %.1f us late here", field(j, "wwvb", "pc_us"));
  const char *w = strstr(j, "\"key\":\"wwvb\""), *said = w ? strstr(w, "\"local\":\"") : NULL;
  CHECK(said && g_str_has_prefix(said + 9, "2029-01-01 00:01:00\",\"wday\":1,\"offset_min\":0,"), "na: it said %.60s", said ? said : "nothing");
  SkimTimesigNow av;
  const gboolean runs = skim_hd_timesig_now(h, now - AB_RAW_US, &av);
  CHECK(runs && av.used == 1u << SKIM_TS_WWVB && av.best == SKIM_TS_WWVB && fabs(av.utc_us - (double)now) < 100, "na: the averaged clock is %.1f us off",
        av.utc_us - (double)now);
  char *sc = skim_hd_timesig_scope_json(h, "wwvb", G_MININT64, FALSE, now), *mf = skim_hd_timesig_scope_json(h, "msf", G_MININT64, FALSE, now);
  CHECK(strstr(sc, "\"kind\":\"level\"") && strstr(sc, "\"was\":\"M0") && strstr(mf, "\"rx\":false"), "na: the palette's");
  g_free(sc);
  g_free(mf);
  g_free(sj);
  g_free(j);
  skim_hd_timesig_free(h);
}

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  if (argc > 1 && !strcmp(argv[1], "band")) {
    char *dir = skim_test_tmpdir("timesig-XXXXXX", NULL);
    band(dir);
    g_free(dir);
  } else if (argc > 1 && !strcmp(argv[1], "ab")) {
    char *dir = skim_test_tmpdir("timesig-XXXXXX", NULL);
    band_ab(dir);
    g_free(dir);
  } else if (argc > 1 && !strcmp(argv[1], "na")) {
    band_na();
  } else if (argc > 1 && !strcmp(argv[1], "sweep")) {
    sweep(argc > 2 ? argv[2] : NULL);
  } else {
    decoders(argc > 2 ? argv[2] : NULL);
  }
  printf(bad ? "timesig: %u FAILED\n" : "timesig: ok\n", bad);
  return bad ? 1 : 0;
}
