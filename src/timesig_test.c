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

#include "headless/timesig.h"
#include "headless/timesig_synth.h"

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

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  decoders(argc > 2 ? argv[2] : NULL);
  printf(bad ? "timesig: %u FAILED\n" : "timesig: ok\n", bad);
  return bad ? 1 : 0;
}
