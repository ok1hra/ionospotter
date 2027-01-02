/* source_mock.c — synthetic CW (and RTTY) on every band, in real time
 * ([radio] type=mock). Not a radio: the headless gate runs the whole
 * skimmer with it — config, pipelines, feed, status — on a machine with no
 * Red Pitaya.
 *
 * Each band carries one keyed tone MOCK_OFFSET_HZ above its centre: "CQ CQ
 * DE OK1MCK OK1MCK K" at MOCK_WPM, a pause, again — over a little noise. A
 * band that decodes RTTY also gets "CQ CQ DE OK1RTY OK1RTY K" in 45.45 Bd
 * FSK, 170 Hz shift, MOCK_RTTY_OFFSET_HZ from its centre (mark high).
 * Blocks leave at the wall-clock pace of the configured rate, so the feed's
 * settle timers (monotonic clock) see the same time as on air. A phased
 * band (ip=ab, in=12) gets a second antenna: the same stations MOCK_B_GAIN
 * weaker and MOCK_B_DEG ahead, its own noise (a generator of its own: the
 * first antenna's samples stay as they were) — to iq2_cb, as a Red Pitaya's
 * two inputs (2026-12-17: the hub hands such a band's both antennas to a
 * worker, the gate hub-phase follows it there). A band with `time` gets the
 * long-wave time signals inside it (timesig_synth.c) as they would come here
 * now, the ways from their transmitters included — and two of them sent
 * late on purpose (MOCK_LATE_US), so the page has something to find. It has
 * nothing else in it, and may have a rate of its own (rate=). On both
 * antennas each station comes as strong as MOCK_TIME_B says of the second
 * against the first, and MOCK_TIME_A of the first. A band that holds a
 * frequency of the NCDXF beacons has ten of them in their slots
 * (ncdxf_synth.c), stronger and weaker with the hours.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "source.h"

#include <math.h>
#include <string.h>

#include "timesig.h"
#include "timesig_synth.h"
#include "ncdxf.h"
#include "ncdxf_synth.h"
#include "voacap.h"

#define MOCK_CALL      "OK1MCK"
#define MOCK_TEXT      "CQ CQ DE " MOCK_CALL " " MOCK_CALL " K"
#define MOCK_WPM       25.0
#define MOCK_OFFSET_HZ 1000.0
#define MOCK_PAUSE_S   3.0
#define MOCK_AMP       0.05f
#define MOCK_NOISE     0.004
#define MOCK_BLOCK     1024             /* frames per block                  */
#define MOCK_RTTY_CALL "OK1RTY"
#define MOCK_RTTY_TEXT "CQ CQ DE " MOCK_RTTY_CALL " " MOCK_RTTY_CALL " K"
#define MOCK_RTTY_OFFSET_HZ (-10000.0)
#define MOCK_BAUD      45.45
#define MOCK_SHIFT_HZ  170.0
#define MOCK_B_GAIN    0.7f             /* a phased band's B: the stations   */
#define MOCK_B_DEG     70.0             /* that much weaker, that far ahead  */
#define MOCK_TIME_AMP  0.02
#define MOCK_TIME_OS   8
static const double MOCK_LATE_US[SKIM_TS_N] = { [SKIM_TS_MSF] = -60, [SKIM_TS_RBU] = 180 };
/* both antennas: the first deaf to the lowest, the second weaker on the highest */
static const double MOCK_TIME_A[SKIM_TS_N] = { 0.02, 0.1, 0.1, 0.3, 0.4, 0, 1, 1 }, MOCK_TIME_B[SKIM_TS_N] = { 1, 1, 1, 1, 1, 0, 0.5, 0.2 };

typedef struct {
  SkimIqSource  base;
  GThread      *th;
  volatile gint stop;
  volatile gint on;                     /* the bands received now ([rotation]) */
  gint          blocks;                 /* blocks sent (atomic)              */
  float        *env;                    /* one keyed message + pause         */
  guint         env_n;
  float        *fsk;                    /* RTTY: one message + pause, IQ     */
  guint         fsk_n;                  /* frames                            */
  char          state[160];
} Mock;

/* The time signals of a band: each one's level and phase 8 times a ms on
 * lines between (the page's own clock says when: this computer's). */
typedef struct {
  SkimTsSynth *sy[SKIM_TS_N];
  double late[SKIM_TS_N], turn[SKIM_TS_N][2], step[SKIM_TS_N][2], a[SKIM_TS_N][2], b[SKIM_TS_N][2];
  double rate;
  gint64 t0_us;
  guint  up, at;                        /* samples a line; the place in it   */
  guint64 lines;
} MockTime;

static void time_line(MockTime *t) {
  for (int i = 0; i < SKIM_TS_N; i++) {
    if (!t->sy[i]) { continue; }
    t->a[i][0] = t->b[i][0];
    t->a[i][1] = t->b[i][1];
    t->b[i][0] = t->b[i][1] = 0;
    for (int o = 0; o < MOCK_TIME_OS; o++) {              /* the mean over a line: an edge within 8 µs */
      const double x = 1e-6 * (double)(t->t0_us % G_USEC_PER_SEC) +
                       ((double)t->lines + (o + 0.5) / MOCK_TIME_OS - 0.5) * t->up / t->rate - t->late[i];
      double v[2];
      skim_ts_synth_at(t->sy[i], t->t0_us / G_USEC_PER_SEC + (gint64)floor(x), x - floor(x), v);
      t->b[i][0] += v[0] / MOCK_TIME_OS;
      t->b[i][1] += v[1] / MOCK_TIME_OS;
    }
  }
  t->lines++;
}

static MockTime *time_new(const SkimHdConfig *c, const SkimHdBand *b, double rate, gint64 now_us) {
  MockTime *t = g_new0(MockTime, 1);
  double lat = 50, lon = 15;
  const gboolean pos = skim_hd_voacap_locator(c->locator, &lat, &lon);
  if (!pos) { lat = 50; lon = 15; }
  t->rate = rate;
  t->t0_us = now_us;
  t->up = (guint)lrint(rate / 8000);
  for (int i = 0; i < SKIM_TS_N; i++) {
    const double f = SKIM_TS_STATION[i].hz - b->centre_hz, w = 2 * G_PI * f / rate;
    /* DCF77's own signal carries its phase; of two on one frequency the one a receiver there has */
    if (i == SKIM_TS_DCF77P || fabs(f) > 0.49 * rate || !skim_timesig_near((SkimTsId)i, pos, lat, lon)) { continue; }
    t->sy[i] = skim_ts_synth_new((SkimTsId)i);
    t->late[i] = 1e-6 * (skim_timesig_way_us((SkimTsId)i, lat, lon) + MOCK_LATE_US[i]);
    t->turn[i][0] = 1;
    t->step[i][0] = cos(w);
    t->step[i][1] = sin(w);
  }
  time_line(t);
  time_line(t);
  return t;
}

static void time_free(MockTime *t) {
  if (!t) { return; }
  for (int i = 0; i < SKIM_TS_N; i++) { skim_ts_synth_free(t->sy[i]); }
  g_free(t);
}

/* iq_b: the second antenna's too (NULL: one antenna, all of them alike) */
static void time_add(MockTime *t, float *iq, float *iq_b, guint n) {
  for (guint k = 0; k < n; k++) {
    const double f = (double)t->at / t->up;
    double re = 0, im = 0, reb = 0, imb = 0;
    for (int i = 0; i < SKIM_TS_N; i++) {
      if (!t->sy[i]) { continue; }
      const double a = t->a[i][0] + f * (t->b[i][0] - t->a[i][0]), b = t->a[i][1] + f * (t->b[i][1] - t->a[i][1]);
      double *c = t->turn[i];
      const double u = a * c[0] - b * c[1], v = a * c[1] + b * c[0];
      re += iq_b ? MOCK_TIME_A[i] * u : u;
      im += iq_b ? MOCK_TIME_A[i] * v : v;
      reb += MOCK_TIME_B[i] * u;
      imb += MOCK_TIME_B[i] * v;
      const double x = c[0] * t->step[i][0] - c[1] * t->step[i][1];
      c[1] = c[0] * t->step[i][1] + c[1] * t->step[i][0];
      c[0] = x;
    }
    iq[2 * k] += (float)(MOCK_TIME_AMP * re);
    iq[2 * k + 1] += (float)(MOCK_TIME_AMP * im);
    if (iq_b) {
      iq_b[2 * k] += (float)(MOCK_TIME_AMP * reb);
      iq_b[2 * k + 1] += (float)(MOCK_TIME_AMP * imb);
    }
    if (++t->at == t->up) {
      t->at = 0;
      time_line(t);
      for (int i = 0; i < SKIM_TS_N; i++) {               /* the turning stays on its circle */
        const double m = t->sy[i] ? 1 / hypot(t->turn[i][0], t->turn[i][1]) : 1;
        t->turn[i][0] *= m;
        t->turn[i][1] *= m;
      }
    }
  }
}

static const struct { char ch; const char *m; } MORSE[] = {
  { 'A', ".-" }, { 'B', "-..." }, { 'C', "-.-." }, { 'D', "-.." }, { 'E', "." },
  { 'F', "..-." }, { 'G', "--." }, { 'H', "...." }, { 'I', ".." }, { 'J', ".---" },
  { 'K', "-.-" }, { 'L', ".-.." }, { 'M', "--" }, { 'N', "-." }, { 'O', "---" },
  { 'P', ".--." }, { 'Q', "--.-" }, { 'R', ".-." }, { 'S', "..." }, { 'T', "-" },
  { 'U', "..-" }, { 'V', "...-" }, { 'W', ".--" }, { 'X', "-..-" }, { 'Y', "-.--" },
  { 'Z', "--.." }, { '0', "-----" }, { '1', ".----" }, { '2', "..---" },
  { '3', "...--" }, { '4', "....-" }, { '5', "....." }, { '6', "-...." },
  { '7', "--..." }, { '8', "---.." }, { '9', "----." },
};

/* The NCDXF beacons of a band that holds their frequency: who is heard, how
 * strong, comes and goes with the hour — one path for all bands, weaker the
 * higher. */
static const struct { const char *call; double db, ppm; } MOCK_BEACON[] = {
  { "4X6TU", 12, -1.4 }, { "OH2B", 2, -0.6 }, { "CS3B", 0, 0.9 }, { "RR9O", 4, 2.1 }, { "ZS6DN", -6, -2.6 },
  { "4S7B", -5, -1.3 }, { "JA2IGY", -9, -1.0 }, { "W6WX", -12, 0.4 }, { "LU4AA", -13, -1.2 }, { "ZL6B", -14, -1.0 },
};

static void beacons_set(SkimNcdxfSynth *w, const SkimHdConfig *c, guint k, double rate, gint64 utc) {
  double lat = 50, lon = 15;
  if (!skim_hd_voacap_locator(c->locator, &lat, &lon)) { lat = 50; lon = 15; }
  for (guint i = 0; i < G_N_ELEMENTS(MOCK_BEACON); i++) {
    const int b = skim_ncdxf_find(MOCK_BEACON[i].call);
    const double db = MOCK_BEACON[i].db - 3 * k + 8 * sin(2 * G_PI * ((double)(utc % 86400) / 21600 + 0.13 * i));
    const double amp = db > -22 ? skim_ncdxf_synth_amp(db, MOCK_NOISE, rate) : 0;
    w[b] = (SkimNcdxfSynth){ .amp = { amp, MOCK_B_GAIN * amp }, .phase = MOCK_B_DEG * G_PI / 180, .ppm = MOCK_BEACON[i].ppm,
                             .late = skim_ncdxf_km(lat, lon, SKIM_NCDXF_BEACON[b].lat, SKIM_NCDXF_BEACON[b].lon) * 1.04 / 299792 };
  }
}

static void key(GArray *env, double secs, double rate, float on) {
  const guint n = (guint)(secs * rate + 0.5);
  for (guint i = 0; i < n; i++) { g_array_append_val(env, on); }
}

/* The message keyed at MOCK_WPM (PARIS timing), a pause after it. */
static float *keyed(double rate, guint *n_out) {
  const double dit = 1.2 / MOCK_WPM;
  GArray *env = g_array_new(FALSE, FALSE, sizeof(float));
  for (const char *c = MOCK_TEXT; *c; c++) {
    if (*c == ' ') { key(env, 4 * dit, rate, 0); continue; }   /* + 3 after char = 7 */
    for (guint k = 0; k < G_N_ELEMENTS(MORSE); k++) {
      if (MORSE[k].ch != *c) { continue; }
      for (const char *e = MORSE[k].m; *e; e++) {
        key(env, (*e == '-' ? 3 : 1) * dit, rate, 1);
        key(env, dit, rate, 0);
      }
    }
    key(env, 2 * dit, rate, 0);
  }
  key(env, MOCK_PAUSE_S, rate, 0);
  /* a 4 ms moving average rounds the keying edges (no clicks) */
  const float *e = (const float *)env->data;
  const guint ramp = MAX(1u, (guint)(0.004 * rate));
  float *out = g_new0(float, env->len);
  double acc = 0;
  for (guint i = 0; i < env->len; i++) {
    acc += e[i] - (i >= ramp ? e[i - ramp] : 0.0f);
    out[i] = (float)(acc / ramp);
  }
  *n_out = env->len;
  g_array_free(env, TRUE);
  return out;
}

/* ITA2 letters (the figure shift only for digits) — mirrors decode_rtty.c */
static const char ITA2_LTRS[32] = {
  0,   'E', '\n', 'A', ' ', 'S', 'I', 'U', 0,   'D', 'R', 'J', 'N', 'F', 'C', 'K',
  'T', 'Z', 'L',  'W', 'H', 'Y', 'P', 'Q', 'O', 'B', 'G', 0,   'M', 'X', 'V', 0,
};
static const char ITA2_FIGS[32] = {
  0,   '3', '\n', '-', ' ', 0,   '8', '7', 0,   '$', '4', '\'', ',', '!', ':', '(',
  '5', '"', ')',  '2', '#', '6', '0', '1', '9', '?', '&', 0,   '.', '/', ';', 0,
};
#define ITA2_FIGS_CODE 0x1B
#define ITA2_LTRS_CODE 0x1F

/* One character: start (space), 5 bits LSB first, 1.5 stop bits (mark). */
static void fsk_code(GArray *bits, guint code) {
  const gint8 start = 0, stop = 1;
  g_array_append_val(bits, start);
  for (guint k = 0; k < 5; k++) {
    const gint8 b = (gint8)((code >> k) & 1u);
    g_array_append_val(bits, b);
  }
  g_array_append_val(bits, stop);            /* 1.5: a half bit more, below  */
  const gint8 half = 2;
  g_array_append_val(bits, half);
}

/* The message in 45.45 Bd FSK as complex baseband at the offset: LTRS
 * diddles first (the idle an op keys; both tones, so the pair finder locks),
 * then the text, then MOCK_PAUSE_S of nothing. Continuous phase. */
static float *fsk_iq(double rate, guint *n_out) {
  GArray *bits = g_array_new(FALSE, FALSE, sizeof(gint8));
  for (guint i = 0; i < 8; i++) { fsk_code(bits, ITA2_LTRS_CODE); }
  gboolean figs = FALSE;
  for (const char *c = MOCK_RTTY_TEXT; *c; c++) {
    for (guint k = 1; k < 32; k++) {
      const gboolean in_l = ITA2_LTRS[k] == *c, in_f = !in_l && ITA2_FIGS[k] == *c;
      if (!in_l && !in_f) { continue; }
      if (in_f && !figs) { fsk_code(bits, ITA2_FIGS_CODE); figs = TRUE; }
      if (in_l && figs && *c != ' ') { fsk_code(bits, ITA2_LTRS_CODE); figs = FALSE; }
      fsk_code(bits, k);
      if (*c == ' ') { figs = FALSE; }            /* unshift on space         */
      break;
    }
  }
  for (guint i = 0; i < 3; i++) { fsk_code(bits, ITA2_LTRS_CODE); }
  const double spb = rate / MOCK_BAUD;
  GArray *iq = g_array_new(FALSE, FALSE, sizeof(float));
  double phase = 0, t = 0;
  guint n = 0;
  gint8 last = 1;
  for (guint i = 0; i < bits->len; i++) {
    gint8 b = g_array_index(bits, gint8, i);
    double len = spb;
    if (b == 2) { b = last; len = spb / 2; }       /* the half stop bit        */
    last = b;
    const double f = MOCK_RTTY_OFFSET_HZ + (b ? 0.5 : -0.5) * MOCK_SHIFT_HZ;
    const double dphi = 2.0 * G_PI * f / rate;
    for (t += len; n < (guint)t; n++) {
      const float re = (float)(MOCK_AMP * cos(phase)), im = (float)(MOCK_AMP * sin(phase));
      g_array_append_val(iq, re);
      g_array_append_val(iq, im);
      phase = fmod(phase + dphi, 2.0 * G_PI);
    }
  }
  const guint pause = (guint)(MOCK_PAUSE_S * rate);
  const float zero = 0;
  for (guint i = 0; i < 2 * pause; i++) { g_array_append_val(iq, zero); }
  g_array_free(bits, TRUE);
  *n_out = iq->len / 2;
  return (float *)g_array_free(iq, FALSE);
}

static double gauss(GRand *r) {
  const double u = g_rand_double_range(r, 1e-12, 1.0), v = g_rand_double(r);
  return sqrt(-2.0 * log(u)) * cos(2.0 * G_PI * v);
}

static gpointer run(gpointer data) {
  Mock *m = data;
  const SkimHdConfig *c = m->base.cfg;
  const double rate = c->rate;
  GRand *rng = g_rand_new_with_seed(1), *rng_b = g_rand_new_with_seed(2);
  float *iq = g_new(float, 2 * MOCK_BLOCK), *sig = g_new(float, 2 * MOCK_BLOCK),
        *iq_b = g_new(float, 2 * MOCK_BLOCK);
  const float gbr = MOCK_B_GAIN * (float)cos(MOCK_B_DEG * G_PI / 180.0),
              gbi = MOCK_B_GAIN * (float)sin(MOCK_B_DEG * G_PI / 180.0);
  double phase[SKIM_HD_MAX_BANDS] = { 0 };
  const double dphi = 2.0 * G_PI * MOCK_OFFSET_HZ / rate;
  guint pos = 0, fpos = 0;
  MockTime *ts[SKIM_HD_MAX_BANDS] = { NULL };
  int bk[SKIM_HD_MAX_BANDS];                     /* the beacons' frequency a band holds, −1: none */
  SkimNcdxfSynth (*bw)[SKIM_NCDXF_N] = g_malloc0_n(SKIM_HD_MAX_BANDS, sizeof *bw);
  const gint64 wall0 = g_get_real_time() - (gint64)(1e6 * MOCK_BLOCK / rate);
  gint64 bset = 0;
  for (guint b = 0; b < c->nb; b++) {
    bk[b] = -1;
    for (guint k = 0; k < SKIM_NCDXF_BANDS && !c->band[b].time; k++) { if (skim_ncdxf_covers(c->band[b].centre_hz, rate, k)) { bk[b] = (int)k; } }
  }
  const gint64 t0 = g_get_monotonic_time();
  for (guint b = 0; b < c->nb; b++) {
    if (c->band[b].time) { ts[b] = time_new(c, &c->band[b], c->band[b].rate, g_get_real_time() - (gint64)(1e6 * MOCK_BLOCK / rate)); }   /* a block goes out as its first sample is due: its own time is over */
  }
  guint64 sent = 0;
  while (!g_atomic_int_get(&m->stop)) {
    const guint on = (guint)g_atomic_int_get(&m->on);     /* [rotation]: the bands received now */
    const gint64 at_us = wall0 + (gint64)((double)sent / rate * G_USEC_PER_SEC), utc = at_us / G_USEC_PER_SEC;
    if (utc / SKIM_NCDXF_SLOT_S != bset) {       /* who is heard, by the slot */
      bset = utc / SKIM_NCDXF_SLOT_S;
      for (guint b = 0; b < c->nb; b++) { if (bk[b] >= 0) { beacons_set(bw[b], c, (guint)bk[b], rate, utc); } }
    }
    for (guint b = 0; b < c->nb; b++) {
      if (ts[b]) {                               /* the time signals' band: as many blocks as its rate asks */
        const gboolean ab = c->band[b].phased && m->base.iq2_cb;
        for (guint k = 0; k < MAX(1u, c->band[b].rate / c->rate); k++) {
          for (guint i = 0; i < 2 * MOCK_BLOCK; i++) { iq[i] = (float)(MOCK_NOISE * gauss(rng_b)); }
          for (guint i = 0; ab && i < 2 * MOCK_BLOCK; i++) { iq_b[i] = (float)(MOCK_NOISE * gauss(rng_b)); }
          time_add(ts[b], iq, ab ? iq_b : NULL, MOCK_BLOCK);
          if (!(on >> b & 1)) { continue; }      /* (its clock runs on) */
          if (ab) {
            m->base.iq2_cb(b, iq, iq_b, MOCK_BLOCK, c->band[b].rate, c->band[b].centre_hz, m->base.iq_user);
          } else {
            m->base.iq_cb(b, iq, MOCK_BLOCK, c->band[b].rate, c->band[b].centre_hz, m->base.iq_user);
          }
        }
        continue;
      }
      if (!(on >> b & 1)) { continue; }
      const gboolean two = c->band[b].phased && m->base.iq2_cb;
      guint p = pos;
      for (guint i = 0; i < MOCK_BLOCK; i++) {
        const float a = MOCK_AMP * m->env[p];
        sig[2 * i] = a * (float)cos(phase[b]);
        sig[2 * i + 1] = a * (float)sin(phase[b]);
        iq[2 * i] = sig[2 * i] + (float)(MOCK_NOISE * gauss(rng));
        iq[2 * i + 1] = sig[2 * i + 1] + (float)(MOCK_NOISE * gauss(rng));
        phase[b] = fmod(phase[b] + dphi, 2.0 * G_PI);
        if (++p == m->env_n) { p = 0; }
      }
      if (c->band[b].rtty) {
        guint q = fpos;
        for (guint i = 0; i < MOCK_BLOCK; i++) {
          iq[2 * i] += m->fsk[2 * q];
          iq[2 * i + 1] += m->fsk[2 * q + 1];
          sig[2 * i] += m->fsk[2 * q];
          sig[2 * i + 1] += m->fsk[2 * q + 1];
          if (++q == m->fsk_n) { q = 0; }
        }
      }
      if (two) {                                 /* the second antenna */
        for (guint i = 0; i < MOCK_BLOCK; i++) {
          const float re = sig[2 * i], im = sig[2 * i + 1];
          iq_b[2 * i] = gbr * re - gbi * im + (float)(MOCK_NOISE * gauss(rng_b));
          iq_b[2 * i + 1] = gbr * im + gbi * re + (float)(MOCK_NOISE * gauss(rng_b));
        }
        if (bk[b] >= 0) { skim_ncdxf_synth_add(bw[b], (guint)bk[b], c->band[b].centre_hz, rate, utc, 1e-6 * (double)(at_us - utc * G_USEC_PER_SEC), iq, iq_b, MOCK_BLOCK); }
        m->base.iq2_cb(b, iq, iq_b, MOCK_BLOCK, rate, c->band[b].centre_hz, m->base.iq_user);
      } else {
        if (bk[b] >= 0) { skim_ncdxf_synth_add(bw[b], (guint)bk[b], c->band[b].centre_hz, rate, utc, 1e-6 * (double)(at_us - utc * G_USEC_PER_SEC), iq, NULL, MOCK_BLOCK); }
        m->base.iq_cb(b, iq, MOCK_BLOCK, rate, c->band[b].centre_hz, m->base.iq_user);
      }
    }
    pos = (guint)(((guint64)pos + MOCK_BLOCK) % m->env_n);
    fpos = (guint)(((guint64)fpos + MOCK_BLOCK) % m->fsk_n);
    sent += MOCK_BLOCK;
    g_atomic_int_inc(&m->blocks);
    const gint64 due = t0 + (gint64)((double)sent / rate * G_USEC_PER_SEC);
    const gint64 wait = due - g_get_monotonic_time();
    if (wait > 0) { g_usleep((gulong)wait); }
  }
  g_free(iq);
  g_free(sig);
  g_free(iq_b);
  g_rand_free(rng);
  g_rand_free(rng_b);
  g_free(bw);
  for (guint b = 0; b < c->nb; b++) { time_free(ts[b]); }
  return NULL;
}

static void mock_start(SkimIqSource *s) {
  Mock *m = (Mock *)s;
  gboolean rtty = FALSE;
  for (guint b = 0; b < s->cfg->nb; b++) { rtty |= s->cfg->band[b].rtty; }
  g_snprintf(m->state, sizeof(m->state),
             "streaming — mock: %u band%s of synthetic CW (%s, %.0f wpm)%s",
             s->cfg->nb, s->cfg->nb == 1 ? "" : "s", MOCK_CALL, MOCK_WPM,
             rtty ? " + RTTY (" MOCK_RTTY_CALL ")" : "");
  g_message("radio: %s", m->state);
  m->th = g_thread_new("mock-iq", run, m);
}

static void mock_tick(SkimIqSource *s) { (void)s; }

static void mock_status(SkimIqSource *s, SkimIqSourceStatus *o) {
  Mock *m = (Mock *)s;
  memset(o, 0, sizeof(*o));
  o->streaming = m->th != NULL;
  g_strlcpy(o->state, m->state, sizeof(o->state));
  g_strlcpy(o->host, "mock", sizeof(o->host));
  o->packets = (guint64)g_atomic_int_get(&m->blocks);
}

static void mock_free(SkimIqSource *s) {
  Mock *m = (Mock *)s;
  if (m->th) {
    g_atomic_int_set(&m->stop, 1);
    g_thread_join(m->th);
  }
  g_free(m->env);
  g_free(m->fsk);
  g_free(m);
}

static void mock_set_bands_on(SkimIqSource *s, guint32 bands) { g_atomic_int_set(&((Mock *)s)->on, (gint)bands); }

static const SkimIqSourceVtable MOCK_VT = { mock_start, mock_tick, mock_status, mock_free, NULL, mock_set_bands_on };

SkimIqSource *skim_iq_source_mock_new(const SkimHdConfig *cfg) {
  Mock *m = g_new0(Mock, 1);
  m->base.vt = &MOCK_VT;
  m->on = -1;
  m->env = keyed(cfg->rate, &m->env_n);
  m->fsk = fsk_iq(cfg->rate, &m->fsk_n);
  return &m->base;
}
