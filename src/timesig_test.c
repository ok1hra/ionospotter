/* timesig_test.c — the gate `timesig`: every long-wave time signal as its
 * transmitter sends it (timesig_synth.c), late by a known way, on a sample
 * clock that is off, under noise — read, and its marks measured where they
 * are; noise and a bare carrier read as nothing; the RS code and the CRC;
 * and all of them in one 192 kHz band through the product's module, a
 * station made late on purpose found late (docs/TIMESIGNALS.md).
 *
 *   ionospotter-timesig-test [decoders | band DIR]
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

/* secs of a station at 2 kHz: C/N0 dB-Hz, the clock off by ppm */
static SkimTsStatus run(SkimTsId id, gint64 t0, guint secs, double cn0, double ppm, double late, What what, Got *g) {
  const double fs = 2000 * (1 + ppm * 1e-6), df = -ppm * 1e-6 * SKIM_TS_STATION[id].hz;
  *g = (Got){ .t0 = t0, .fs = fs, .late = late };
  const SkimTsCb cb = { on_time, on_measure, g };
  SkimTsDec *d = skim_ts_dec_new(id, 2000, 0, &cb);
  SkimTsSynth *s = skim_ts_synth_new(id);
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
    [SKIM_TS_RTZ] = { 42, 60 }, [SKIM_TS_MSF] = { 45, 90 }, [SKIM_TS_RBU] = { 42, 60 }, [SKIM_TS_DCF77] = { 45, 90 },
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

static void band(const char *dir) {
  const gint64 t0 = skim_ts_unix(2026, 12, 31, 22, 56, 47);
  const double centre = SKIM_TIMESIG_CENTRE_HZ, rate = RATE, lat = 50.1, lon = 14.4;
  const gboolean on = TRUE;
  const char *name = "LF";
  const SkimHdTimesigConfig cfg = { .band_on = &on, .dir = dir, .have_pos = TRUE, .lat = lat, .lon = lon, .lat_out = 50.5, .lon_out = 15,
                                    .clock_ppm = KNOWN, .now_us = (t0 + SECS) * G_USEC_PER_SEC };
  SkimHdTimesig *h = skim_hd_timesig_new(&cfg, 1, &name, &centre, &rate);
  /* each station's way here, as the module will take it off */
  char *j = skim_hd_timesig_json(h, 0, NULL, FALSE, t0 * G_USEC_PER_SEC);
  double late[SKIM_TS_N], c[SKIM_TS_N][2], st[SKIM_TS_N][2];
  SkimTsSynth *sy[SKIM_TS_N];
  const double word = (double)llround(centre / (1 + KNOWN * 1e-6)), ft = RATE * (1 + PPM * 1e-6);
  for (int i = 0; i < SKIM_TS_N; i++) {
    late[i] = 1e-6 * field(j, SKIM_TS_STATION[i].key, "way_us") + (i == SKIM_TS_RBU ? ON_PURPOSE : 0);
    CHECK(late[i] > 0.0005 && late[i] < 0.02, "%s: a way of %.0f us", SKIM_TS_STATION[i].key, 1e6 * late[i]);
    const double a = 2 * G_PI * (SKIM_TS_STATION[i].hz - word * (1 + PPM * 1e-6)) / ft;
    c[i][0] = 1; c[i][1] = 0; st[i][0] = cos(a); st[i][1] = sin(a);
    sy[i] = skim_ts_synth_new((SkimTsId)i);
  }
  g_free(j);
  enum { UP = 24, BLOCK = 24 * 40, OS = 4 };            /* the envelopes at 8 kHz, lines between */
  float *iq = g_new(float, 2 * BLOCK);
  double e0[SKIM_TS_N][2] = { { 0 } }, e1[SKIM_TS_N][2] = { { 0 } };
  for (guint64 n = 0; n < (guint64)SECS * RATE; ) {
    memset(iq, 0, 2 * BLOCK * sizeof(float));
    for (guint g = 0; g < BLOCK / UP; g++) {
      for (int i = 0; i < SKIM_TS_N; i++) {
        if (i == SKIM_TS_DCF77P) { continue; }           /* one transmitter: DCF77's      */
        memcpy(e0[i], e1[i], sizeof e0[i]);
        e1[i][0] = e1[i][1] = 0;
        for (guint o = 0; o < OS; o++) {
          const double t = ((double)(n + (g + 1) * UP) + ((o + 0.5) / OS - 0.5) * UP) / ft - late[i] + 100;
          double v[2];
          skim_ts_synth_at(sy[i], t0 - 100 + (gint64)floor(t), t - floor(t), v);
          e1[i][0] += v[0] / OS;
          e1[i][1] += v[1] / OS;
        }
        for (guint k = 0; k < UP; k++) {
          const double f = (double)k / UP, a = e0[i][0] + f * (e1[i][0] - e0[i][0]), b = e0[i][1] + f * (e1[i][1] - e0[i][1]);
          float *y = iq + 2 * (g * UP + k);
          y[0] += (float)(0.01 * (a * c[i][0] - b * c[i][1]));
          y[1] += (float)(0.01 * (a * c[i][1] + b * c[i][0]));
          const double re = c[i][0] * st[i][0] - c[i][1] * st[i][1];
          c[i][1] = c[i][0] * st[i][1] + c[i][1] * st[i][0];
          c[i][0] = re;
        }
      }
    }
    for (guint k = 0; k < 2 * BLOCK; k++) { iq[k] += (float)(0.01 * 1.0 * (uni() + uni() + uni() - 1.5)); }   /* ~ 53 dB-Hz */
    n += BLOCK;
    for (int i = 0; i < SKIM_TS_N; i++) {                /* the turning kept on its circle */
      const double m = 1 / hypot(c[i][0], c[i][1]);
      c[i][0] *= m;
      c[i][1] *= m;
    }
    const double at = (double)n / ft;
    if (at > 100.2 && at < 101.4) { continue; }          /* 1.2 s of the wire lost         */
    const gint64 now = t0 * G_USEC_PER_SEC + (gint64)llrint(1e6 * (at + WIRE + 0.004 * uni() * uni()));
    skim_hd_timesig_push_mono(h, 0, iq, BLOCK, now, now - 5000000);
  }
  g_free(iq);
  for (int i = 0; i < SKIM_TS_N; i++) { skim_ts_synth_free(sy[i]); }
  const gint64 end = (t0 + SECS) * G_USEC_PER_SEC;
  j = skim_hd_timesig_json(h, 1, NULL, FALSE, end);
  char *co = skim_hd_timesig_json(h, 1, NULL, TRUE, end), *sj = skim_hd_timesig_status_json(h);
  CHECK(strstr(j, "\"ref\":\"dcf77p\"") && strstr(sj, "\"band\":\"LF\",\"stations\":6,\"locked\":6}"), "the band: %s", sj);
  for (int i = 0; i < SKIM_TS_N; i++) {
    const char *k = SKIM_TS_STATION[i].key;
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

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  if (argc > 1 && !strcmp(argv[1], "band")) {
    char *dir = skim_test_tmpdir("timesig-XXXXXX", NULL);
    band(dir);
    g_free(dir);
  } else if (argc > 1 && !strcmp(argv[1], "sweep")) {
    sweep(argc > 2 ? argv[2] : NULL);
  } else {
    decoders(argc > 2 ? argv[2] : NULL);
  }
  printf(bad ? "timesig: %u FAILED\n" : "timesig: ok\n", bad);
  return bad ? 1 : 0;
}
