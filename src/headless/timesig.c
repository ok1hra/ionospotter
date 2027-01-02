/* timesig.c — see timesig.h.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "timesig.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "decim.h"
#include "json.h"

#define OUT_RATE   2000.0
#define N_OUT      40u                  /* the decimator's block: 20 ms           */
#define GAP_US     250000               /* the wire's delay may jump by this much */
#define GAP_LOOK   3000000              /* … and that long before it is a loss    */
#define FILL_MAX_S 60.0                 /* a longer one: the decoders start again */
#define BASES      8u                   /* windows whose arrival is remembered    */
#define C_KM_S     299792.458
/* a band on both antennas: which one a station is taken from */
#define ANTS          2u
#define NO_PICK       2u                /* not chosen yet                         */
#define PICK_ROWS     15u               /* minutes the two are judged over        */
#define PICK_LEAST    5u                /* … at least so many to leave one        */
#define PICK_BETTER   1.4               /* … for one whose error is so many times smaller */
#define PICK_SNR_DB   3.0               /* no seconds measured: the stronger carrier */
#define PICK_AFTER_S  15.0              /* a window's measures are all in by then */
#define DRY_S         2.0               /* antenna B not there: said after that   */
/* the averaged clock */
/* the receive path beside its filters (skim_timesig_path_us), µs. SKRS: on hra3
 * against NTP servers over the internet, 2026-12-31 (docs/TIMESIGNALS.md); P1:
 * not measured */
#define PATH_SKRS_US  500.0
#define PATH_SKRS_SD  200.0
#define PATH_P1_US    900.0
#define PATH_P1_SD    500.0
#define AVG_ROWS      20u               /* minutes the line is laid through       */
#define AVG_LEAST     3u                /* … at least, before it counts           */
#define AVG_NEAR_US   50.0              /* two stations agree within 3 σ and this */
#define AVG_STEP_US   1000.0            /* a minute off the line by more is odd … */
#define AVG_ODD       3u                /* … and so many in a row are a new time  */
#define AVG_RATE_PPM  100.0             /* a computer's crystal is that good      */
#define AVG_WANDER    0.2               /* … and changes its rate by so many ppm  */
#define AVG_SE_MIN    20.0              /* a minute is never surer than this, µs  */
#define AVG_HOLD_S    180.0             /* no new minute for so long: said        */
#define AVG_GONE_S    14400.0           /* … and for so long: no clock any more   */
#define LEAP_SAID     5u                /* codes in a row that announce a leap second */
#define LEAP_REST_S   300               /* after one: until the decoders count right again */

typedef struct {                        /* one station's minute                   */
  double at;                            /* its marks' place after the window's start,
                                         * s, by the board's clock as it says     */
  double pc;                            /* … against the computer's clock, µs late */
  gint64 utc;                           /* the UTC second of that mark, 0 = not known */
  float  se, cn0, clock;                /* µs; dB-Hz; ppm of the board's clock    */
  guint8 marks;                         /* 0 = no measurement                     */
} Cell;

typedef struct {
  gint64 t;                             /* unix time of the window's middle       */
  guint32 run;                          /* the receiver and its start: the places of
                                         * one run compare                        */
  double clk;                           /* the board's clock in this minute by all
                                         * its carriers, ppm: takes `at` to true time */
  guint8 both;                          /* its receiver has both antennas         */
  guint8 ant[SKIM_TS_N];                /* the antenna chosen for this minute (0 A, 1 B, NO_PICK) */
  Cell   c[ANTS][SKIM_TS_N];
} Row;

typedef struct {                        /* a front end: one carrier               */
  gboolean   on;
  SkimDecim *dec;
  double     ph[2], step[2];
} Front;

typedef struct {
  gboolean used;
  char     name[16];
  double   centre, rate;
  guint    M, taps;
  guint    ants;                        /* 1, or 2: antenna A's and B's own IQ    */
  guint32  run;
  Front    f[ANTS][SKIM_TS_N];
  guint    in;                          /* samples in the block now               */
  float   *zeros;
  guint64  n;                           /* samples in, since the run's start      */
  gboolean have_mono;
  double   mono_min;                    /* the wire's least delay, µs             */
  double   mono_low;                    /* … of the look under way                */
  gint64   mono_from;
  guint64  base_w[BASES];
  double   base[BASES];                 /* window w: its first sample's arrival, µs */
  double   base_raw[BASES];             /* … by the raw clock                     */
  double   path_us, path_sd;            /* what the receive path takes            */
  guint64  lost;                        /* samples filled in                      */
  guint64  dry;                         /* samples since antenna B last came      */
  guint64  pick_w;                      /* the window the antennas were judged after */
} Rx;

typedef struct { SkimHdTimesig *h; guint b, a; } DecUser;

typedef struct {                        /* a station's newest minute, by the raw clock */
  gint64   row;                         /* the row's time; 0 = none               */
  gint64   utc;                         /* the mark's second                      */
  double   raw;                         /* its arrival, µs                        */
  gboolean locked;
} Late;

typedef struct {                        /* a minute of the averaged clock         */
  double   raw;                         /* the raw clock at its marks, µs         */
  double   d;                           /* the raw clock less UTC, less d0, µs    */
  double   se;                          /* the measurement's scatter              */
} AvgMin;

typedef struct {                        /* the line through them                  */
  gboolean on;
  double   raw0, a, b;                  /* less UTC at raw0 (+ d0), µs; its slope */
  double   vaa, vab, vbb;               /* how sure                               */
  double   sys;                         /* what no averaging takes away, µs       */
  double   d0;
  guint    minutes;
  guint32  used;
  int      best;
  gint64   leap;                        /* the UTC midnight a leap second precedes, 0 */
  guint32  said;                        /* who spoke in the newest minute, bits   */
  float    off[SKIM_TS_N], sd[SKIM_TS_N];   /* … how far from the line, how sure  */
} AvgFit;

struct _SkimHdTimesig {
  GMutex   lock;
  guint    nb;
  Rx      *rx;
  int      at[SKIM_TS_N];               /* the receiver a station is on, −1       */
  gboolean near[SKIM_TS_N];             /* … one of those had here (skim_timesig_near) */
  SkimTsDec *d[ANTS][SKIM_TS_N];        /* [1]: of a receiver with both antennas  */
  DecUser  du[ANTS][SKIM_TS_N];
  SkimTsState was[ANTS][SKIM_TS_N];
  guint8   pick[SKIM_TS_N];             /* the antenna a station is taken from    */
  gboolean have_pos;
  double   way_us[SKIM_TS_N], way_out_us[SKIM_TS_N], km[SKIM_TS_N], km_out[SKIM_TS_N];
  double   ppm;                         /* what the receivers are tuned with      */
  double   clock;                       /* the board's clock by the carriers, ppm; NAN */
  Row     *row;                         /* [SKIM_TIMESIG_KEEP_MIN], a ring        */
  guint    nrow, head;                  /* head: the next one's place             */
  /* the averaged clock */
  Late     late[ANTS][SKIM_TS_N];
  gboolean ideal, sim;                  /* the test signal; a gate's clock        */
  gint64   last_real, last_raw;         /* the newest block's, for a gate's clock */
  gint64   avg_row;                     /* the newest row taken in                */
  AvgMin   avg[AVG_ROWS];
  guint    navg, odd;
  double   avg_d0;                      /* taken off every d: what is left is small */
  guint    leap_n[ANTS][SKIM_TS_N];     /* codes in a row that announced one      */
  gint64   leap;                        /* … believed: that midnight              */
  gboolean avg_said;
  GMutex   fit_mx;                      /* the line: read by the NTP server's thread */
  AvgFit   fit;
  char    *dir;
  GString *out;                         /* lines for the day's file               */
  gint64   out_row;                     /* the newest row written: its time       */
};

gboolean skim_timesig_covers(double centre, double rate, double hz) {
  return fabs(hz - centre) + SKIM_TIMESIG_HALF_HZ <= 0.474 * rate;
}

static double way_km(double la1, double lo1, double la2, double lo2) {
  const double r = G_PI / 180, dl = (lo2 - lo1) * r, a = sin(la1 * r) * sin(la2 * r) + cos(la1 * r) * cos(la2 * r) * cos(dl);
  return 6371.0 * acos(CLAMP(a, -1, 1));
}

double skim_timesig_way_us(SkimTsId id, double lat, double lon) {
  return 1e6 * way_km(lat, lon, SKIM_TS_STATION[id].lat, SKIM_TS_STATION[id].lon) / C_KM_S;
}

gboolean skim_timesig_near(SkimTsId id, gboolean have_pos, double lat, double lon) {
  for (int k = 0; k < SKIM_TS_N; k++) {
    const SkimTsStation *a = &SKIM_TS_STATION[id], *b = &SKIM_TS_STATION[k];
    if (fabs(a->hz - b->hz) >= SKIM_TIMESIG_HALF_HZ || (a->lat == b->lat && a->lon == b->lon)) { continue; }
    if (!have_pos) { return id < (SkimTsId)k; }
    if (way_km(lat, lon, b->lat, b->lon) < way_km(lat, lon, a->lat, a->lon)) { return FALSE; }
  }
  return TRUE;
}

char *skim_timesig_near_json(gboolean have_pos, double lat, double lon) {
  GString *o = g_string_new("[");
  for (int i = 0; i < SKIM_TS_N; i++) {
    if (skim_timesig_near((SkimTsId)i, have_pos, lat, lon)) { g_string_append_printf(o, "%s\"%s\"", o->len > 1 ? "," : "", SKIM_TS_STATION[i].key); }
  }
  g_string_append_c(o, ']');
  return g_string_free(o, FALSE);
}

gint64 skim_timesig_raw_us(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC_RAW, &t);
  return (gint64)t.tv_sec * G_USEC_PER_SEC + t.tv_nsec / 1000;
}

/* The filters' group delays (linear phase: half their length): IonoSpotter's
 * bitstream — CIC ÷8 and ÷20, 271 taps at 768 kHz, 239 at each halving from
 * 384 kHz on (docs/FPGA.md); the 125-MS/s chain is 15 µs longer, inside
 * what is said to be not known. Pavel's — a CIC and 444 taps at twice the rate.
 * Then the way of the block's last sample: the DMA's batch, the agent's poll,
 * the wire, this program's threads — the least a minute has, as a window's base
 * is taken from the block that came the soonest. */
double skim_timesig_path_us(SkimTsPath kind, double rate, double *sd) {
  double v = 0;
  if (sd) { *sd = 0; }
  if (kind == SKIM_TS_PATH_NONE || rate <= 0) { return 0; }
  if (kind == SKIM_TS_PATH_SKRS) {
    v = 3.8 + 135 / 0.768;
    for (double r = 384000; r > rate * 1.01; r /= 2) { v += 119 / (r * 1e-6); }
    v += PATH_SKRS_US;
    if (sd) { *sd = PATH_SKRS_SD; }
  } else {
    v = 5 + 221.5 / (2 * rate * 1e-6) + PATH_P1_US;
    if (sd) { *sd = PATH_P1_SD; }
  }
  return v;
}

/* ---- the measured minutes ---------------------------------------------------------------- */

static double wrap_us(double v) { return v - 1e6 * rint(v / 1e6); }

/* The antenna a station's minute is taken from: the one chosen — before the
 * first choice the one with the smaller error —, or the other when the
 * chosen one measured nothing. */
static guint used_ant(const Row *r, int i) {
  const Cell *a = &r->c[0][i], *b = &r->c[1][i];
  if (!a->marks || !b->marks) { return b->marks ? 1 : 0; }
  return r->ant[i] < ANTS ? r->ant[i] : isfinite(b->se) && !(a->se <= b->se);
}

static const Cell *cell(const Row *r, int i) { return &r->c[used_ant(r, i)][i]; }

static guint ants_of(const SkimHdTimesig *h, guint i) { return h->at[i] < 0 ? 0 : h->rx[h->at[i]].ants; }

/* A sample of the wire, µs, by what the carriers say of the board's clock. */
static double sample_us(const SkimHdTimesig *h, const Rx *x) {
  return 1e6 / (x->rate * (1 + (isnan(h->clock) ? h->ppm : h->clock) * 1e-6));
}

/* The decoder's sample n came in as the wire's, less the start of window w. */
static double after_start(const Rx *x, double n, guint64 w) {
  return n * x->M - x->taps / 2.0 - (double)w * SKIM_TS_WINDOW_S * x->rate;
}

/* Where a mark lies in true seconds after the window's start. */
static double cell_s(const Row *r, const Cell *c) { return c->at / (1 + r->clk * 1e-6); }

static double cell_ph(const Row *r, const Cell *c) {
  const double t = cell_s(r, c);
  return 1e6 * (t - floor(t));
}

/* The UTC second less the window's own count: the same for all that agree. */
static gboolean cell_whole(const Row *r, const Cell *c, gint64 *o) {
  if (!c->utc) { return FALSE; }
  *o = c->utc - r->t - (gint64)floor(cell_s(r, c));
  return TRUE;
}

static Row *row_of(SkimHdTimesig *h, gint64 t, guint32 run, gboolean both) {
  for (guint i = 0; i < MIN(h->nrow, 4u); i++) {
    Row *r = &h->row[(h->head + SKIM_TIMESIG_KEEP_MIN - 1 - i) % SKIM_TIMESIG_KEEP_MIN];
    if (r->run == run && ABS(r->t - t) < SKIM_TS_WINDOW_S / 2) { return r; }
  }
  Row *r = &h->row[h->head];
  h->head = (h->head + 1) % SKIM_TIMESIG_KEEP_MIN;
  h->nrow = MIN(h->nrow + 1, SKIM_TIMESIG_KEEP_MIN);
  memset(r, 0, sizeof *r);
  r->t = t;
  r->run = run;
  r->both = both;
  if (both) { memcpy(r->ant, h->pick, sizeof r->ant); }
  return r;
}

/* the board's clock in a minute by its carriers: their median */
static void clock_by_carriers(SkimHdTimesig *h, Row *r) {
  double v[SKIM_TS_N];
  guint n = 0;
  for (int i = 0; i < SKIM_TS_N; i++) {
    const Cell *c = cell(r, i);
    if (c->marks && isfinite(c->clock) && c->cn0 > 30) { v[n++] = c->clock; }
  }
  if (!n) { return; }
  for (guint i = 1; i < n; i++) {
    for (guint j = i; j > 0 && v[j] < v[j - 1]; j--) { const double t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
  }
  const double m = n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
  h->clock = r->clk = m;
  for (guint a = 0; a < ANTS; a++) {
    for (guint i = 0; i < SKIM_TS_N; i++) {
      if (h->d[a][i]) { skim_ts_dec_set_clock(h->d[a][i], m * 1e-6); }
    }
  }
}

/* what the receiver's oscillator is off the centre asked for: its word is
 * whole hertz, by the clock correction (hpsdr_p1.c, rp_stream.c) */
static double lo_off(const SkimHdTimesig *h, const Rx *x) {
  return x->centre - (double)llround(x->centre / (1.0 + h->ppm * 1e-6));
}

/* h->lock held: the decoders run inside push */
static void on_measure(SkimTsDec *d, const SkimTsMeasure *m, gpointer user) {
  const DecUser *u = user;
  SkimHdTimesig *h = u->h;
  Rx *x = &h->rx[u->b];
  const SkimTsId id = skim_ts_dec_id(d);
  const guint k = (guint)(m->window % BASES);
  if (x->base_w[k] != m->window) { return; }
  const double fo = x->rate / x->M, n0 = (double)m->window * SKIM_TS_WINDOW_S * fo;
  const double mid = x->base[k] + after_start(x, n0 + 0.5 * SKIM_TS_WINDOW_S * fo, m->window) * sample_us(h, x);
  Row *r = row_of(h, (gint64)llrint(mid / 1e6), x->run, x->ants > 1);
  Cell *c = &r->c[u->a][id];
  c->at = (m->n - n0) / fo;
  c->utc = m->utc;
  c->se = (float)(1e6 * m->se / fo);
  c->cn0 = (float)m->cn0;
  c->marks = (guint8)MIN(m->seconds, 255u);
  c->clock = m->have_freq ? (float)(1e6 * (lo_off(h, x) - m->freq_hz) / SKIM_TS_STATION[id].hz) : NAN;
  clock_by_carriers(h, r);
  const double pc = x->base[k] + after_start(x, m->n, m->window) * sample_us(h, x);
  c->pc = m->utc ? pc - 1e6 * (double)m->utc : wrap_us(pc);
  SkimTsStatus s;
  skim_ts_dec_status(d, &s);
  h->late[u->a][id] = (Late){ r->t, m->utc, x->base_raw[k] + after_start(x, m->n, m->window) * sample_us(h, x),
                              s.state == SKIM_TS_LOCKED };
}

/* ---- the averaged clock -------------------------------------------------------------------- */
/* Once a minute, when all its measures are in: every locked station says what
 * the raw clock is ahead of UTC by; the most that agree are averaged, each by
 * how sure it is, and a line through the last minutes gives the rate. */

/* What a signal comes late by as its second is timed here, and how sure that
 * is: measured against DCF77's phase (docs/TIMESIGNALS.md, "What a signal comes
 * late by"). MSF, RBU and RTZ were not; WWVB roughly, at receivers of others. */
static const struct { float late_us, sd_us; } SIGNAL[SKIM_TS_N] = {
  [SKIM_TS_RTZ] = { 0, 300 },     [SKIM_TS_MSF] = { 0, 150 },      [SKIM_TS_WWVB] = { 0, 300 },
  [SKIM_TS_RBU] = { 0, 300 },     [SKIM_TS_DCF77] = { 90, 25 },
  [SKIM_TS_DCF77P] = { 0, 10 },   [SKIM_TS_ALS162] = { -420, 150 }, [SKIM_TS_PCSK225] = { 5490, 200 },
};

typedef struct { int id; double raw, d, se, sys, v; } Say;

static double fit_at(const AvgFit *f, double raw, double *var) {
  const double x = (raw - f->raw0) * 1e-6;
  if (var) { *var = f->vaa + 2 * x * f->vab + x * x * f->vbb; }
  return f->a + f->b * x;
}

static void avg_reset(SkimHdTimesig *h) {
  h->navg = h->odd = 0;
  g_mutex_lock(&h->fit_mx);
  h->fit.on = FALSE;
  g_mutex_unlock(&h->fit_mx);
}

static void avg_line(SkimHdTimesig *h, double sys, guint32 used, int best, const Say *s, guint n) {
  AvgFit f = { .on = h->navg >= AVG_LEAST, .sys = sys, .d0 = h->avg_d0, .minutes = h->navg, .used = used, .best = best, .leap = h->leap };
  const AvgMin *l = &h->avg[h->navg - 1];
  f.raw0 = l->raw;
  double s0 = 0, s1 = 0, s2 = 1 / (AVG_RATE_PPM * AVG_RATE_PPM), sy = 0, sxy = 0;
  for (guint i = 0; i < h->navg; i++) {
    const AvgMin *m = &h->avg[i];
    const double w = 1 / (m->se * m->se + AVG_SE_MIN * AVG_SE_MIN), x = (m->raw - f.raw0) * 1e-6, y = m->d - l->d;
    s0 += w;
    s1 += w * x;
    s2 += w * x * x;
    sy += w * y;
    sxy += w * x * y;
  }
  const double det = s0 * s2 - s1 * s1;
  f.a = l->d + (s2 * sy - s1 * sxy) / det;
  f.b = (s0 * sxy - s1 * sy) / det;
  f.vaa = s2 / det;
  f.vab = -s1 / det;
  f.vbb = s0 / det;
  for (guint i = 0; i < n; i++) {
    f.said |= 1u << s[i].id;
    f.off[s[i].id] = (float)(s[i].d - fit_at(&f, s[i].raw, NULL));
    f.sd[s[i].id] = (float)sqrt(s[i].v);
  }
  g_mutex_lock(&h->fit_mx);
  h->fit = f;
  g_mutex_unlock(&h->fit_mx);
}

static void avg_minute(SkimHdTimesig *h, const Row *r) {
  Say s[SKIM_TS_N];
  guint n = 0;
  if (h->leap && r->t > h->leap - SKIM_TS_WINDOW_S) {   /* a leap second: all of it from the start */
    if (r->t < h->leap + LEAP_REST_S) {
      avg_reset(h);
      return;
    }
    h->leap = 0;
    memset(h->leap_n, 0, sizeof h->leap_n);
  }
  const gboolean phase = h->late[used_ant(r, SKIM_TS_DCF77P)][SKIM_TS_DCF77P].row == r->t &&
                         h->late[used_ant(r, SKIM_TS_DCF77P)][SKIM_TS_DCF77P].locked;
  for (int i = 0; i < SKIM_TS_N; i++) {
    const Cell *c = cell(r, i);
    const Late *l = &h->late[used_ant(r, i)][i];
    if (h->at[i] < 0 || !c->marks || l->row != r->t || !l->utc || !l->locked) { continue; }
    if (i == SKIM_TS_DCF77 && phase) { continue; }     /* one transmitter speaks once */
    const Rx *x = &h->rx[h->at[i]];
    const double way_sd = 10 + 0.02 * h->km[i], sd = h->ideal ? 10 : SIGNAL[i].sd_us;
    Say *q = &s[n++];
    q->id = i;
    q->raw = l->raw;
    if (!h->navg && n == 1) { h->avg_d0 = rint(l->raw - 1e6 * (double)l->utc); }
    q->d = l->raw - 1e6 * (double)l->utc - h->avg_d0 - h->way_us[i] - x->path_us - (h->ideal ? 0 : SIGNAL[i].late_us);
    q->se = isfinite(c->se) ? MAX(c->se, 3.0) : 100;
    q->sys = sqrt(way_sd * way_sd + sd * sd);
    q->v = q->se * q->se + q->sys * q->sys;
  }
  if (!n) { return; }
  /* the most that agree with one of them; of two camps as large the one the
   * clock itself is with, and with no clock yet neither */
  AvgFit *f = &h->fit;                  /* only this thread writes it             */
  guint32 set = 0;
  guint most = 0;
  double near = INFINITY;
  gboolean tie = FALSE;
  for (guint i = 0; i < n; i++) {
    guint32 in = 0;
    guint k = 0;
    for (guint j = 0; j < n; j++) {
      if (fabs(s[i].d - s[j].d) <= 3 * sqrt(s[i].v + s[j].v) + AVG_NEAR_US) {
        in |= 1u << j;
        k++;
      }
    }
    const double off = f->on ? fabs(s[i].d - fit_at(f, s[i].raw, NULL)) : 0;
    if (k > most || (k == most && in != set && off < near)) {
      tie = k == most && !f->on;
      most = k;
      set = in;
      near = off;
    } else if (k == most && in != set && !f->on && !(in & set)) {
      tie = TRUE;
    }
  }
  if (tie) { return; }
  double w = 0, d = 0, se = 0, sys = 0, raw = 0, top = 0;
  guint32 used = 0;
  int best = -1;
  for (guint i = 0; i < n; i++) {
    if (!(set & (1u << i))) { continue; }
    const double g = 1 / s[i].v;
    w += g;
    d += g * s[i].d;
    raw += g * (s[i].raw - s[0].raw);
    se += g * g * s[i].se * s[i].se;
    sys += g * g * s[i].sys * s[i].sys;
    used |= 1u << s[i].id;
    if (g > top) { top = g; best = s[i].id; }
  }
  d /= w;
  raw = s[0].raw + raw / w;
  se = sqrt(se) / w;
  sys = sqrt(sys) / w;
  if (f->on) {
    double var;
    const double off = d - fit_at(f, raw, &var);
    if (fabs(off) > AVG_STEP_US + 6 * sqrt(var + se * se + sys * sys)) {
      if (++h->odd < AVG_ODD) { return; }
      g_message("time: the averaged clock starts again: the stations have been %+.1f ms off it for %u minutes", -off / 1000, h->odd);
      avg_reset(h);
    }
  }
  h->odd = 0;
  while (h->navg && (h->navg == AVG_ROWS || raw - h->avg[0].raw > 60e6 * AVG_ROWS)) {
    memmove(h->avg, h->avg + 1, --h->navg * sizeof *h->avg);
  }
  h->avg[h->navg++] = (AvgMin){ raw, d, se };
  avg_line(h, sqrt(sys * sys + h->rx[h->at[best]].path_sd * h->rx[h->at[best]].path_sd), used, best, s, n);
  if (h->fit.on && !h->avg_said) {
    h->avg_said = TRUE;
    g_message("time: the averaged clock runs, mostly by %s", SKIM_TS_STATION[best].name);
  }
}

gboolean skim_hd_timesig_now(SkimHdTimesig *h, gint64 raw_us, SkimTimesigNow *o) {
  memset(o, 0, sizeof *o);
  o->best = -1;
  if (!h) { return FALSE; }
  g_mutex_lock(&h->fit_mx);
  const AvgFit f = h->fit;
  g_mutex_unlock(&h->fit_mx);
  if (!f.on) { return FALSE; }
  double var;
  const double d = fit_at(&f, (double)raw_us, &var), age = ((double)raw_us - f.raw0) * 1e-6;
  if (age > AVG_GONE_S || age < -60) { return FALSE; }
  o->utc_us = (double)raw_us - f.d0 - d;
  if (f.leap && o->utc_us >= 1e6 * (double)f.leap - 1e6) { return FALSE; }   /* the second itself, and what is after it */
  o->on = TRUE;
  o->leap = f.leap && o->utc_us > 1e6 * (double)(f.leap - 86400);
  o->hold = age > AVG_HOLD_S;
  o->age_s = MAX(age, 0);
  o->sigma_us = sqrt(var + f.sys * f.sys + AVG_WANDER * AVG_WANDER * age * age);
  o->ppm = f.b;
  o->minutes = f.minutes;
  o->used = f.used;
  o->best = f.best;
  o->said = f.said;
  memcpy(o->off_us, f.off, sizeof o->off_us);
  memcpy(o->sd_us, f.sd, sizeof o->sd_us);
  return TRUE;
}

static void on_time(SkimTsDec *d, const SkimTsTime *t, double n, gpointer user) {
  (void)n;
  const DecUser *u = user;
  SkimHdTimesig *h = u->h;
  const SkimTsId id = skim_ts_dec_id(d);
  SkimTsStatus s;
  skim_ts_dec_status(d, &s);
  /* a leap second: only where one can be — before the end of June or of
   * December, UTC — and said again and again: a wrong one here would step
   * every clock the NTP server serves */
  h->leap_n[u->a][id] = t->leap && s.state == SKIM_TS_LOCKED ? h->leap_n[u->a][id] + 1 : 0;
  if (h->leap_n[u->a][id] >= LEAP_SAID && !h->leap) {
    const gint64 mid = (t->utc / 86400 + 1) * 86400;
    GDateTime *g = g_date_time_new_from_unix_utc(mid);
    if (g && g_date_time_get_day_of_month(g) == 1 && (g_date_time_get_month(g) == 1 || g_date_time_get_month(g) == 7)) { h->leap = mid; }
    g_clear_pointer(&g, g_date_time_unref);
  }
  if (s.state == SKIM_TS_LOCKED && h->was[u->a][id] != SKIM_TS_LOCKED) {
    h->was[u->a][id] = SKIM_TS_LOCKED;
    g_message("time: %s%s — %04d-%02d-%02d %02d:%02d local (UTC%+d:%02d), read twice the same", SKIM_TS_STATION[id].name,
              h->rx[u->b].ants < 2 ? "" : u->a ? " (IN2)" : " (IN1)", t->year, t->mon, t->day, t->hour, t->min, t->offset_min / 60, ABS(t->offset_min) % 60);
  }
}

/* ---- the IQ in ------------------------------------------------------------------------------ */

static void rx_run(SkimHdTimesig *h, guint b) {       /* a new run of receiver b: all from the start */
  Rx *x = &h->rx[b];
  x->n = 0;
  x->in = 0;
  x->run = (guint32)((g_get_real_time() / G_USEC_PER_SEC) & 0x0fffffff) | (guint32)(b & 15u) << 28;
  x->have_mono = FALSE;
  x->mono_from = 0;
  for (guint i = 0; i < BASES; i++) { x->base_w[i] = G_MAXUINT64; }
  x->pick_w = 0;
  for (guint k = 0; k < x->ants * SKIM_TS_N; k++) {
    const guint a = k / SKIM_TS_N, i = k % SKIM_TS_N;
    if (h->at[i] != (int)b) { continue; }
    skim_ts_dec_free(h->d[a][i]);
    h->du[a][i] = (DecUser){ h, b, a };
    const SkimTsCb cb = { on_time, on_measure, &h->du[a][i] };
    h->d[a][i] = skim_ts_dec_new((SkimTsId)i, x->rate / x->M, lo_off(h, x), &cb);
    if (!isnan(h->clock)) { skim_ts_dec_set_clock(h->d[a][i], h->clock * 1e-6); }
    h->was[a][i] = SKIM_TS_NOTHING;
    const guint fe = i == SKIM_TS_DCF77P && h->at[SKIM_TS_DCF77] == (int)b ? SKIM_TS_DCF77 : i;
    if (fe != i) { continue; }          /* DCF77's phase: its amplitude's front end */
    Front *f = &x->f[a][i];
    skim_decim_free(f->dec);
    f->on = TRUE;
    f->dec = skim_decim_new(x->M, N_OUT, x->rate / x->M, SKIM_TIMESIG_CUT_HZ, x->taps);
    f->ph[0] = 1;
    f->ph[1] = 0;
    const double w = -2 * G_PI * (SKIM_TS_STATION[i].hz - x->centre) / x->rate;
    f->step[0] = cos(w);
    f->step[1] = sin(w);
  }
}

/* The same n samples of antenna A and, of a receiver with both, of B
 * (iq_b NULL: it did not come — zeros, so that both count alike). */
static void rx_feed(SkimHdTimesig *h, guint b, const float *iq, const float *iq_b, guint n) {
  Rx *x = &h->rx[b];
  const guint block = N_OUT * x->M;
  while (n) {
    const guint k = MIN(n, block - x->in);
    for (guint a = 0; a < x->ants; a++) {
      const float *s = !a ? iq : iq_b ? iq_b : x->zeros;
      for (guint i = 0; i < SKIM_TS_N; i++) {
        Front *f = &x->f[a][i];
        if (f->on) { skim_decim_shift(f->dec, s, k, f->ph, f->step); }
      }
    }
    x->in += k;
    iq += 2 * k;
    if (iq_b) { iq_b += 2 * k; }
    n -= k;
    if (x->in < block) { break; }
    x->in = 0;
    for (guint a = 0; a < x->ants; a++) {
      for (guint i = 0; i < SKIM_TS_N; i++) {
        if (!x->f[a][i].on) { continue; }
        double o[2 * N_OUT];
        float y[2 * N_OUT];
        skim_decim_run(x->f[a][i].dec, o);
        for (guint j = 0; j < 2 * N_OUT; j++) { y[j] = (float)o[j]; }
        skim_ts_dec_push(h->d[a][i], y, N_OUT);
        if (i == SKIM_TS_DCF77 && h->at[SKIM_TS_DCF77P] == (int)b) { skim_ts_dec_push(h->d[a][SKIM_TS_DCF77P], y, N_OUT); }
      }
    }
  }
}

/* Samples lost on the way are put in as zeros, so that the clock goes on: a
 * delay on the wire that jumps up and stays there. */
static void rx_gap(SkimHdTimesig *h, guint b, guint n, gint64 mono) {   /* mono: the raw clock */
  Rx *x = &h->rx[b];
  const double r = (double)mono - (double)(x->n + n) * 1e6 / x->rate;
  if (!x->have_mono || r < x->mono_min) {
    x->mono_min = r;
    x->have_mono = TRUE;
    x->mono_from = 0;
    return;
  }
  x->mono_min += (double)n * 1e6 / x->rate * 100e-6;      /* the clocks run apart, ≤ 100 ppm */
  if (r - x->mono_min < GAP_US) {
    x->mono_from = 0;
    return;
  }
  if (!x->mono_from) {
    x->mono_from = mono;
    x->mono_low = r;
    return;
  }
  x->mono_low = MIN(x->mono_low, r);
  if (mono - x->mono_from < GAP_LOOK) { return; }
  const double lost = (x->mono_low - x->mono_min) * 1e-6;
  x->mono_from = 0;
  if (lost > FILL_MAX_S) {
    rx_run(h, b);
    return;
  }
  guint64 fill = (guint64)(lost * x->rate);
  x->lost += fill;
  while (fill) {
    const guint k = (guint)MIN(fill, 4096u);
    rx_feed(h, b, x->zeros, x->zeros, k);
    x->n += k;
    fill -= k;
  }
}

static int cmp_double(const void *a, const void *b) {
  const double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}

static double median(double *v, guint n) {
  if (!n) { return NAN; }
  qsort(v, n, sizeof(double), cmp_double);
  return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

/* Which antenna each station of receiver b is taken from, once a minute
 * after its window is measured: the one whose second is the surer (the
 * standard errors' ratio, its median over the last PICK_ROWS minutes; a
 * minute only one measured counts for that one). The choice holds for the
 * minutes that follow, never for those it was made of, and leaves an antenna
 * only for one clearly better: the two arrive up to some µs apart, so each
 * change could be a step in what the page compares. */
static void pick_ants(SkimHdTimesig *h, guint b) {
  const Rx *x = &h->rx[b];
  for (guint i = 0; i < SKIM_TS_N; i++) {
    if (h->at[i] != (int)b) { continue; }
    const guint was = h->pick[i];
    double v[PICK_ROWS];
    guint n = 0;
    for (guint k = 0; k < MIN(h->nrow, PICK_ROWS); k++) {
      const Row *r = &h->row[(h->head + SKIM_TIMESIG_KEEP_MIN - 1 - k) % SKIM_TIMESIG_KEEP_MIN];
      const Cell *ca = &r->c[0][i], *cb = &r->c[1][i];
      if (r->run != x->run || (!ca->marks && !cb->marks)) { continue; }
      const double ea = ca->marks && isfinite(ca->se) ? MAX(ca->se, 1e-3) : INFINITY;
      const double eb = cb->marks && isfinite(cb->se) ? MAX(cb->se, 1e-3) : INFINITY;
      v[n++] = isinf(ea) && isinf(eb) ? 0 : isinf(eb) ? -10 : isinf(ea) ? 10 : log(ea / eb);
    }
    if (n) {
      const double m = median(v, n);                /* over 0: B's error is the smaller */
      if (was == NO_PICK) {
        h->pick[i] = m > 0;
      } else if (n >= PICK_LEAST && (was ? -m : m) > log(PICK_BETTER)) {
        h->pick[i] = !was;
        g_message("time: %s — from IN%u now, IN%u's second is the less sure (the last %u minutes)", SKIM_TS_STATION[i].name,
                  h->pick[i] + 1u, was + 1u, n);
      }
      continue;
    }
    SkimTsStatus s[ANTS];                           /* no second measured: by the carrier */
    for (guint a = 0; a < ANTS; a++) { skim_ts_dec_status(h->d[a][i], &s[a]); }
    const double sa = isfinite(s[0].cn0) ? s[0].cn0 : -INFINITY, sb = isfinite(s[1].cn0) ? s[1].cn0 : -INFINITY;
    if (isinf(sa) && isinf(sb)) { continue; }
    if (was == NO_PICK) { h->pick[i] = sb > sa; } else if ((was ? sa - sb : sb - sa) > PICK_SNR_DB) { h->pick[i] = !was; }
  }
}

void skim_hd_timesig_push2_mono(SkimHdTimesig *h, guint b, const float *iq, const float *iq_b, guint n, gint64 t_end_us,
                                gint64 raw_us) {
  if (!h || b >= h->nb || !h->rx[b].used || !n) { return; }
  Rx *x = &h->rx[b];
  if (!raw_us) { raw_us = skim_timesig_raw_us(); }
  g_mutex_lock(&h->lock);
  h->last_real = t_end_us;
  h->last_raw = raw_us;
  rx_gap(h, b, n, raw_us);
  rx_feed(h, b, iq, iq_b, n);
  x->n += n;
  if (x->ants > 1) {
    x->dry = iq_b ? 0 : x->dry + n;
    const guint64 pw = (guint64)(((double)x->n / x->rate + SKIM_TS_WINDOW_S - PICK_AFTER_S) / SKIM_TS_WINDOW_S);
    if (pw != x->pick_w) {
      x->pick_w = pw;
      pick_ants(h, b);
    }
  }
  /* the window's first sample's arrival by this block, on the clock the
   * carriers say: the least of a window's blocks is the one held up least */
  const guint64 w = (guint64)((double)(x->n - 1) / (SKIM_TS_WINDOW_S * x->rate));
  const double back = ((double)x->n - (double)w * SKIM_TS_WINDOW_S * x->rate) * sample_us(h, x);
  const double at = (double)t_end_us - back, at_raw = (double)raw_us - back;
  const guint i = (guint)(w % BASES);
  if (x->base_w[i] != w) {
    x->base_w[i] = w;
    x->base[i] = at;
    x->base_raw[i] = at_raw;
  } else {
    x->base[i] = MIN(x->base[i], at);
    x->base_raw[i] = MIN(x->base_raw[i], at_raw);
  }
  g_mutex_unlock(&h->lock);
}

void skim_hd_timesig_push_mono(SkimHdTimesig *h, guint b, const float *iq, guint n, gint64 t_end_us, gint64 raw_us) {
  skim_hd_timesig_push2_mono(h, b, iq, NULL, n, t_end_us, raw_us);
}

void skim_hd_timesig_push_at(SkimHdTimesig *h, guint b, const float *iq, guint n, gint64 t_end_us) {
  skim_hd_timesig_push_mono(h, b, iq, n, t_end_us, 0);
}

gboolean skim_hd_timesig_band_used(SkimHdTimesig *h, guint b) { return h && b < h->nb && h->rx[b].used; }

/* The receivers are tuned with another correction from now on (the source
 * knows the radio's own only once it streams): their carriers move. */
void skim_hd_timesig_set_ppm(SkimHdTimesig *h, double ppm) {
  if (!h || !isfinite(ppm)) { return; }
  g_mutex_lock(&h->lock);
  if (fabs(ppm - h->ppm) > 1e-6) {
    h->ppm = ppm;
    h->clock = NAN;
    for (guint b = 0; b < h->nb; b++) {
      if (h->rx[b].used) { rx_run(h, b); }
    }
  }
  g_mutex_unlock(&h->lock);
}

/* ---- the day files --------------------------------------------------------------------------- */
/* <state>/ionospotter/timesig/2026-12-31.tsv: a line a station and minute —
 * the minute's middle (unix time), the receiver's run (places of one run
 * compare), station, its mark's place in the run's second (µs), late against
 * this computer's clock (µs, the way here not taken off), its UTC second less
 * the run's own count (- = not read), standard error (µs), C/N0 (dB-Hz), the
 * board's clock by its carrier (ppm), marks. A band on both antennas: a line
 * an antenna, with two more — a or b, and 1 at the one the minute was taken
 * from. */

static void row_line(GString *o, const Row *r) {
  for (guint k = 0; k < SKIM_TS_N * ANTS; k++) {
    const guint i = k / ANTS, an = k % ANTS;
    const Cell *c = &r->c[an][i];
    if (!c->marks) { continue; }
    char a[4][G_ASCII_DTOSTR_BUF_SIZE], w[24];
    gint64 whole;
    if (cell_whole(r, c, &whole)) { g_snprintf(w, sizeof w, "%" G_GINT64_FORMAT, whole); } else { g_strlcpy(w, "-", sizeof w); }
    g_string_append_printf(o, "%" G_GINT64_FORMAT "\t%u\t%s\t%s\t%s\t%s\t%s\t%s\t", r->t, r->run, SKIM_TS_STATION[i].key,
                           g_ascii_formatd(a[0], sizeof a[0], "%.2f", cell_ph(r, c)), g_ascii_formatd(a[1], sizeof a[1], "%.1f", c->pc),
                           w, isfinite(c->se) ? g_ascii_formatd(a[2], sizeof a[2], "%.2f", c->se) : "-",
                           g_ascii_formatd(a[3], sizeof a[3], "%.1f", c->cn0));
    if (isfinite(c->clock)) {
      g_string_append_printf(o, "%s\t%u", g_ascii_formatd(a[0], sizeof a[0], "%.4f", c->clock), c->marks);
    } else {
      g_string_append_printf(o, "-\t%u", c->marks);
    }
    if (r->both) { g_string_append_printf(o, "\t%c\t%d", an ? 'b' : 'a', used_ant(r, (int)i) == an); }
    g_string_append_c(o, '\n');
  }
}

static char *day_file(const char *dir, gint64 t) {
  GDateTime *d = g_date_time_new_from_unix_utc(t);
  char *n = g_date_time_format(d, "%Y-%m-%d.tsv"), *p = g_build_filename(dir, n, NULL);
  g_free(n);
  g_date_time_unref(d);
  return p;
}

static void files_old(const char *dir, gint64 now) {
  char *oldest = day_file(dir, now - 86400 * (gint64)SKIM_TIMESIG_FILES_DAYS), *name = g_path_get_basename(oldest);
  GDir *d = g_dir_open(dir, 0, NULL);
  const char *f;
  while (d && (f = g_dir_read_name(d))) {
    if (strlen(f) == strlen(name) && g_str_has_suffix(f, ".tsv") && g_ascii_isdigit(f[0]) && strcmp(f, name) < 0) {
      char *p = g_build_filename(dir, f, NULL);
      g_unlink(p);
      g_free(p);
    }
  }
  if (d) { g_dir_close(d); }
  g_free(name);
  g_free(oldest);
}

void skim_hd_timesig_tick(SkimHdTimesig *h, gint64 now_us) {
  if (!h) { return; }
  const gint64 now = now_us / G_USEC_PER_SEC;
  g_mutex_lock(&h->lock);
  for (guint i = MIN(h->nrow, 4u); i > 0 && h->have_pos; i--) {      /* into the averaged clock */
    const Row *r = &h->row[(h->head + SKIM_TIMESIG_KEEP_MIN - i) % SKIM_TIMESIG_KEEP_MIN];
    if (r->t > h->avg_row && now - r->t > SKIM_TS_WINDOW_S / 2 + 12 && now - r->t < 2 * SKIM_TS_WINDOW_S) {
      h->avg_row = r->t;
      avg_minute(h, r);
    }
  }
  if (!h->dir) {
    g_mutex_unlock(&h->lock);
    return;
  }
  for (guint i = h->nrow; i > 0; i--) {   /* the minutes whose stations are all in */
    const Row *r = &h->row[(h->head + SKIM_TIMESIG_KEEP_MIN - i) % SKIM_TIMESIG_KEEP_MIN];
    if (r->t > h->out_row && now - r->t > SKIM_TS_WINDOW_S / 2 + 20) {
      row_line(h->out, r);
      h->out_row = r->t;
    }
  }
  char *txt = h->out->len ? g_strndup(h->out->str, h->out->len) : NULL;
  const gsize len = h->out->len;
  const gint64 day = h->out_row;
  g_mutex_unlock(&h->lock);
  if (!txt) { return; }
  char *p = day_file(h->dir, day);
  const gboolean fresh = !g_file_test(p, G_FILE_TEST_EXISTS);
  FILE *f = fopen(p, "ae");
  const gboolean ok = f && fwrite(txt, 1, len, f) == len;
  const gboolean closed = f && fclose(f) == 0;
  g_mutex_lock(&h->lock);               /* a refused disk: the lines wait, a day's worth */
  if (ok && closed) { g_string_erase(h->out, 0, (gssize)len); } else if (h->out->len > 1u << 20) { g_string_truncate(h->out, 0); }
  g_mutex_unlock(&h->lock);
  if (fresh) { files_old(h->dir, now); }
  g_free(p);
  g_free(txt);
}

static void files_read(SkimHdTimesig *h, gint64 now) {
  for (int back = 2; back >= 0; back--) {
    char *p = day_file(h->dir, now - 86400 * back), *txt = NULL;
    if (g_file_get_contents(p, &txt, NULL, NULL)) {
      char **ln = g_strsplit(txt, "\n", -1);
      for (char **l = ln; *l; l++) {
        char **v = g_strsplit(*l, "\t", -1);
        const guint nf = g_strv_length(v);
        if (nf == 10 || nf == 12) {
          const gint64 t = g_ascii_strtoll(v[0], NULL, 10);
          int id = -1;
          for (int i = 0; i < SKIM_TS_N; i++) { if (!strcmp(v[2], SKIM_TS_STATION[i].key)) { id = i; } }
          if (id >= 0 && t > now - 60 * SKIM_TIMESIG_KEEP_MIN && t <= now) {
            const guint an = nf == 12 && v[10][0] == 'b';
            Row *r = row_of(h, t, (guint32)g_ascii_strtoull(v[1], NULL, 10), nf == 12);
            if (nf == 12 && v[11][0] == '1') {   /* the last one says where to go on     */
              r->ant[id] = (guint8)an;
              if (ants_of(h, (guint)id) > 1) { h->pick[id] = (guint8)an; }
            }
            Cell *c = &r->c[an][id];                 /* (its row's clk stays 0: `at` is true time) */
            c->at = 1e-6 * g_ascii_strtod(v[3], NULL);
            c->pc = g_ascii_strtod(v[4], NULL);
            c->utc = v[5][0] == '-' && !v[5][1] ? 0 : g_ascii_strtoll(v[5], NULL, 10) + r->t;
            c->se = v[6][0] == '-' ? NAN : (float)g_ascii_strtod(v[6], NULL);
            c->cn0 = (float)g_ascii_strtod(v[7], NULL);
            c->clock = v[8][0] == '-' && !v[8][1] ? NAN : (float)g_ascii_strtod(v[8], NULL);
            c->marks = (guint8)CLAMP(g_ascii_strtoull(v[9], NULL, 10), 1, 255);
            h->out_row = MAX(h->out_row, t);
          }
        }
        g_strfreev(v);
      }
      g_strfreev(ln);
      g_free(txt);
    }
    g_free(p);
  }
}

/* ---- new, free ---------------------------------------------------------------------------------- */

SkimHdTimesig *skim_hd_timesig_new(const SkimHdTimesigConfig *cfg, guint nb, const char *const *names,
                                   const double *centres, const double *rates) {
  SkimHdTimesig *h = g_new0(SkimHdTimesig, 1);
  g_mutex_init(&h->lock);
  g_mutex_init(&h->fit_mx);
  h->nb = nb;
  h->ideal = cfg->ideal;
  h->sim = cfg->now_us != 0;
  h->rx = g_new0(Rx, MAX(nb, 1u));
  h->ppm = isfinite(cfg->clock_ppm) ? cfg->clock_ppm : 0;
  h->clock = NAN;
  h->row = g_new0(Row, SKIM_TIMESIG_KEEP_MIN);
  h->out = g_string_new(NULL);
  h->have_pos = cfg->have_pos;
  for (guint b = 0; b < nb; b++) {
    h->rx[b].ants = cfg->band_ab && cfg->band_ab[b] ? 2 : 1;
    h->rx[b].path_us = cfg->path_us ? cfg->path_us[b] : 0;
    h->rx[b].path_sd = cfg->path_sd_us ? cfg->path_sd_us[b] : 0;
  }
  for (guint i = 0; i < SKIM_TS_N; i++) {
    const SkimTsStation *s = &SKIM_TS_STATION[i];
    h->at[i] = -1;
    if (cfg->have_pos) {
      h->km[i] = way_km(cfg->lat, cfg->lon, s->lat, s->lon);
      h->km_out[i] = way_km(cfg->lat_out, cfg->lon_out, s->lat, s->lon);
      h->way_us[i] = 1e6 * h->km[i] / C_KM_S;
      h->way_out_us[i] = 1e6 * h->km_out[i] / C_KM_S;
    }
    h->near[i] = skim_timesig_near((SkimTsId)i, cfg->have_pos, cfg->lat, cfg->lon);
    for (guint b = 0; b < nb && h->at[i] < 0 && h->near[i]; b++) {
      if (cfg->band_on[b] && skim_timesig_covers(centres[b], rates[b], s->hz)) { h->at[i] = (int)b; }
    }
    h->pick[i] = ants_of(h, i) > 1 ? NO_PICK : 0;
  }
  if (cfg->dir) {
    h->dir = g_build_filename(cfg->dir, "timesig", NULL);
    if (g_mkdir_with_parents(h->dir, 0700) != 0) {
      g_warning("time: %s: %s — the minutes are kept in memory only", h->dir, g_strerror(errno));
      g_clear_pointer(&h->dir, g_free);
    } else {
      files_read(h, (cfg->now_us ? cfg->now_us : g_get_real_time()) / G_USEC_PER_SEC);
    }
  }
  for (guint b = 0; b < nb; b++) {
    Rx *x = &h->rx[b];
    g_strlcpy(x->name, names[b], sizeof x->name);
    x->centre = centres[b];
    x->rate = rates[b];
    x->M = (guint)lrint(rates[b] / OUT_RATE);
    x->taps = (guint)(SKIM_TIMESIG_TAPS_MS * 1e-3 * rates[b] / 2) * 2;
    x->zeros = g_new0(float, 2 * MAX(4096u, N_OUT * x->M));
    for (guint i = 0; i < SKIM_TS_N; i++) { x->used |= h->at[i] == (int)b; }
    if (x->used) { rx_run(h, b); }
  }
  return h;
}

void skim_hd_timesig_free(SkimHdTimesig *h) {
  if (!h) { return; }
  skim_hd_timesig_tick(h, g_get_real_time());
  for (guint b = 0; b < h->nb; b++) {
    for (guint i = 0; i < SKIM_TS_N; i++) {
      for (guint a = 0; a < ANTS; a++) { skim_decim_free(h->rx[b].f[a][i].dec); }
    }
    g_free(h->rx[b].zeros);
  }
  for (guint i = 0; i < SKIM_TS_N; i++) {
    for (guint a = 0; a < ANTS; a++) { skim_ts_dec_free(h->d[a][i]); }
  }
  g_free(h->rx);
  g_free(h->row);
  g_free(h->dir);
  g_string_free(h->out, TRUE);
  g_mutex_clear(&h->lock);
  g_mutex_clear(&h->fit_mx);
  g_free(h);
}

/* ---- the answers ----------------------------------------------------------------------------------- */

static void num(GString *o, const char *key, double v, const char *fmt) {
  char b[G_ASCII_DTOSTR_BUF_SIZE];
  if (key) { g_string_append_printf(o, "\"%s\":", key); }
  g_string_append(o, isfinite(v) ? g_ascii_formatd(b, sizeof b, fmt, v) : "null");
}

/* a time in µs: whole milliseconds for a visitor from outside */
static double told(double us, gboolean coarse) { return coarse ? 1000 * rint(us / 1000) : us; }

static void put_us(GString *o, const char *key, double us, gboolean coarse) {
  num(o, key, told(us, coarse) + 0.0, coarse ? "%.0f" : "%.1f");
}

/* What each station's seconds are compared with, in a row: the one asked
 * for, or the best there is. */
static int ref_of(const Row *r, int want) {
  static const guint8 ORDER[] = { SKIM_TS_DCF77P, SKIM_TS_DCF77, SKIM_TS_MSF, SKIM_TS_WWVB, SKIM_TS_ALS162, SKIM_TS_RBU, SKIM_TS_RTZ,
                                  SKIM_TS_PCSK225 };
  if (want >= 0) { return cell(r, want)->marks ? want : -1; }
  for (guint i = 0; i < sizeof ORDER; i++) {
    if (cell(r, ORDER[i])->marks) { return ORDER[i]; }
  }
  return -1;
}

/* station i against ref in a row, the ways taken off, µs; NAN = neither */
static double dev_us(const SkimHdTimesig *h, const Row *r, int i, int ref, gboolean coarse) {
  if (ref < 0 || !cell(r, i)->marks || !cell(r, ref)->marks) { return NAN; }
  const double *w = coarse ? h->way_out_us : h->way_us;
  return wrap_us(cell_ph(r, cell(r, i)) - cell_ph(r, cell(r, ref)) - (w[i] - w[ref]));
}

static double pc_us(const SkimHdTimesig *h, const Row *r, int i, gboolean coarse) {
  const Cell *c = cell(r, i);
  return c->marks ? c->pc - (coarse ? h->way_out_us : h->way_us)[i] : NAN;
}

static double ppb_off(const Row *r, int i, int ref) {   /* the carrier against the ref's, ppb */
  return ref >= 0 && cell(r, i)->marks && cell(r, ref)->marks ? 1000 * ((double)cell(r, ref)->clock - (double)cell(r, i)->clock) : NAN;
}

/* What antenna B's second comes after antenna A's, µs: the median over the
 * last PICK_ROWS minutes both measured (NAN: none). */
static double ab_us(const SkimHdTimesig *h, guint i) {
  double v[PICK_ROWS];
  guint n = 0;
  for (guint k = 0; k < MIN(h->nrow, PICK_ROWS); k++) {
    const Row *r = &h->row[(h->head + SKIM_TIMESIG_KEEP_MIN - 1 - k) % SKIM_TIMESIG_KEEP_MIN];
    if (r->both && r->c[0][i].marks && r->c[1][i].marks) { v[n++] = wrap_us(cell_ph(r, &r->c[1][i]) - cell_ph(r, &r->c[0][i])); }
  }
  return median(v, n);
}

/* The antenna whose decoder is shown: the one chosen, unless the other has
 * read more. s: both decoders' states. */
static guint ant_shown(const SkimHdTimesig *h, guint i, SkimTsStatus s[ANTS]) {
  const guint n = ants_of(h, i);
  for (guint a = 0; a < n; a++) { skim_ts_dec_status(h->d[a][i], &s[a]); }
  if (n < 2) { return 0; }
  const guint p = h->pick[i] < ANTS ? h->pick[i] : isfinite(s[1].cn0) && !(s[0].cn0 >= s[1].cn0);
  return s[!p].state > s[p].state ? !p : p;
}

typedef enum { H_DEV, H_PC, H_CLOCK, H_CN0, H_CN0_A, H_CN0_B, H_ANT } Hist;   /* the last three: a band on both antennas */

static double hist_of(const SkimHdTimesig *h, const Row *r, Hist what, int i, int want, gboolean coarse) {
  const Cell *c = what == H_CN0_A ? &r->c[0][i] : what == H_CN0_B ? &r->c[1][i] : cell(r, i);
  if (!c->marks || (what > H_CN0 && !r->both)) { return NAN; }
  return what == H_DEV ? dev_us(h, r, i, ref_of(r, want), coarse) : what == H_PC ? pc_us(h, r, i, coarse) : what == H_CLOCK ? c->clock
       : what == H_ANT ? used_ant(r, i) : c->cn0;
}

static void hist_put(const SkimHdTimesig *h, GString *o, Hist what, gint64 t0, guint step, guint n, int want, gboolean coarse) {
  static const char *const KEY[] = { "dev", "pc", "clock", "cn0", "cn0_a", "cn0_b", "ant" };
  g_string_append_printf(o, ",\"%s\":{", KEY[what]);
  double *v = g_new(double, 16);
  guint shown = 0;
  for (int i = 0; i < SKIM_TS_N; i++) {
    if (h->at[i] < 0 || (what > H_CN0 && ants_of(h, (guint)i) < 2)) { continue; }
    g_string_append_printf(o, "%s\"%s\":[", shown++ ? "," : "", SKIM_TS_STATION[i].key);
    guint k = h->nrow;                  /* rows, the oldest first                 */
    for (guint s = 0; s < n; s++) {
      const gint64 a = t0 + (gint64)s * step, b = a + step;
      guint m = 0;
      while (k > 0) {
        const Row *r = &h->row[(h->head + SKIM_TIMESIG_KEEP_MIN - k) % SKIM_TIMESIG_KEEP_MIN];
        if (r->t >= b) { break; }
        k--;
        if (r->t < a) { continue; }
        const double x = hist_of(h, r, what, i, want, coarse);
        if (isfinite(x) && m < 16) { v[m++] = x; }
      }
      if (s) { g_string_append_c(o, ','); }
      const double x = median(v, m);
      if (what <= H_PC) { put_us(o, NULL, x, coarse); } else { num(o, NULL, x, what == H_CLOCK ? "%.4f" : "%.1f"); }
    }
    g_string_append_c(o, ']');
  }
  g_string_append_c(o, '}');
  g_free(v);
}

char *skim_hd_timesig_status_json(SkimHdTimesig *h) {
  if (!h) { return g_strdup("{\"on\":false}"); }
  g_mutex_lock(&h->lock);
  guint n = 0, lk = 0;
  int b = -1;
  for (guint i = 0; i < SKIM_TS_N; i++) {
    if (h->at[i] < 0) { continue; }
    if (b < 0) { b = h->at[i]; }
    if (i == SKIM_TS_DCF77P) { continue; }        /* DCF77 once                   */
    n++;
    SkimTsStatus s[ANTS];
    lk += s[ant_shown(h, i, s)].state == SKIM_TS_LOCKED;
  }
  char *nm = skim_json_str(b >= 0 ? h->rx[b].name : "");
  char *out = g_strdup_printf("{\"on\":true,\"band\":\"%s\",\"stations\":%u,\"locked\":%u}", nm, n, lk);
  g_free(nm);
  g_mutex_unlock(&h->lock);
  return out;
}

/* now_us (this computer's clock) by the raw one; h->lock held */
static gint64 raw_at(const SkimHdTimesig *h, gint64 now_us) {
  return h->sim ? h->last_raw + (now_us - h->last_real) : skim_timesig_raw_us() + (now_us - g_get_real_time());
}

char *skim_hd_timesig_clock_json(SkimHdTimesig *h, gboolean coarse, gint64 now_us) {
  if (!h) { return g_strdup("null"); }
  g_mutex_lock(&h->lock);
  const gint64 raw = raw_at(h, now_us);
  g_mutex_unlock(&h->lock);
  SkimTimesigNow t;
  if (!skim_hd_timesig_now(h, raw, &t)) { return g_strdup("null"); }
  GString *o = g_string_new("{");
  num(o, "utc_ms", ((double)now_us - told((double)now_us - t.utc_us, coarse)) / 1000, coarse ? "%.0f" : "%.3f");
  g_string_append_printf(o, ",\"hold\":%s,\"minutes\":%u,\"best\":\"%s\"}", t.hold ? "true" : "false", t.minutes, SKIM_TS_STATION[t.best].key);
  return g_string_free(o, FALSE);
}

/* The averaged clock as the page has it: UTC at `now`, how far this
 * computer's clock is from it (+ = ahead), what it stands on. */
static void avg_put(SkimHdTimesig *h, GString *o, gboolean coarse, gint64 now_us) {
  const gint64 raw = raw_at(h, now_us);
  SkimTimesigNow t;
  const gboolean on = skim_hd_timesig_now(h, raw, &t);
  g_string_append_printf(o, ",\"avg\":{\"state\":\"%s\",\"minutes\":%u,\"need\":%u", on ? t.hold ? "hold" : "on" : h->have_pos ? "wait" : "place",
                         on ? t.minutes : h->navg, AVG_LEAST);
  if (on) {
    const double pc = told((double)now_us - t.utc_us, coarse);
    g_string_append_c(o, ',');
    num(o, "utc_ms", ((double)now_us - pc) / 1000, coarse ? "%.0f" : "%.3f");
    g_string_append_c(o, ',');
    put_us(o, "pc_us", pc, coarse);
    g_string_append_c(o, ',');
    num(o, "sigma_us", coarse ? 10 * rint(t.sigma_us / 10) : t.sigma_us, "%.0f");   /* how sure, for everyone: no place is in it */
    g_string_append_c(o, ',');
    num(o, "age_s", t.age_s, "%.0f");
    g_string_append_c(o, ',');
    num(o, "path_us", coarse ? NAN : h->rx[h->at[t.best]].path_us, "%.0f");
    g_string_append_printf(o, ",\"best\":\"%s\",\"used\":[", SKIM_TS_STATION[t.best].key);
    guint k = 0;
    for (guint i = 0; i < SKIM_TS_N; i++) {
      if (t.used & (1u << i)) { g_string_append_printf(o, "%s\"%s\"", k++ ? "," : "", SKIM_TS_STATION[i].key); }
    }
    g_string_append_c(o, ']');
    if (!coarse && !t.hold) {           /* each station against it: microseconds, so never from outside */
      g_string_append(o, ",\"says\":{");
      k = 0;
      for (guint i = 0; i < SKIM_TS_N; i++) {
        if (!(t.said & (1u << i))) { continue; }
        g_string_append_printf(o, "%s\"%s\":{", k++ ? "," : "", SKIM_TS_STATION[i].key);
        num(o, "off_us", t.off_us[i], "%.1f");
        g_string_append_c(o, ',');
        num(o, "sd_us", t.sd_us[i], "%.0f");
        g_string_append_printf(o, ",\"in\":%s}", t.used & (1u << i) ? "true" : "false");
      }
      g_string_append_c(o, '}');
    }
  }
  g_string_append_c(o, '}');
}

/* how far the transmitter is: tens of km, no finer; from outside by the map's own place */
static void km_put(const SkimHdTimesig *h, GString *o, int i, gboolean coarse) {
  if (h->have_pos) { g_string_append_printf(o, ",\"km\":%.0f", 10 * rint((coarse ? h->km_out : h->km)[i] / 10)); }
}

static void said_put(GString *o, const SkimTsTime *l) {   /* what a code said          */
  g_string_append_printf(o, ",\"last\":{\"utc\":%" G_GINT64_FORMAT ",\"local\":\"%04d-%02d-%02d %02d:%02d:%02d\",\"wday\":%d,"
                         "\"offset_min\":%d,\"dst\":%s,\"dst_change\":%s,\"leap\":%s,\"fixed\":%s,\"dut1_ms\":", l->utc, l->year,
                         l->mon, l->day, l->hour, l->min, l->sec, l->wday, l->offset_min, l->dst ? "true" : "false",
                         l->dst_change ? "true" : "false", l->leap ? "true" : "false", l->fixed ? "true" : "false");
  if (l->have_dut1) { g_string_append_printf(o, "%d}", l->dut1_ms); } else { g_string_append(o, "null}"); }
}

/* when a station's newest second was here, by this computer's clock, ms */
static double here_ms(const SkimHdTimesig *h, const Rx *x, const SkimTsStatus *t) {
  const guint64 w = (guint64)((double)(x->n ? x->n - 1 : 0) / (SKIM_TS_WINDOW_S * x->rate));
  return (x->base[w % BASES] + after_start(x, t->n, w) * sample_us(h, x)) / 1000;
}

/* … and which second it is */
static void utc_put(const SkimHdTimesig *h, GString *o, const Rx *x, const SkimTsStatus *t) {
  g_string_append_printf(o, ",\"utc\":%" G_GINT64_FORMAT ",\"utc_at\":%.0f", t->utc, here_ms(h, x, t));
}

#define SCOPE_SECS 14u                  /* what the decoder's ring holds          */

char *skim_hd_timesig_scope_json(SkimHdTimesig *h, const char *station, gint64 since, gboolean coarse, gint64 now_us) {
  if (!h) { return g_strdup("{\"on\":false}"); }
  int i = -1;
  for (int k = 0; k < SKIM_TS_N && station; k++) { if (!strcmp(station, SKIM_TS_STATION[k].key)) { i = k; } }
  if (i < 0) { return g_strdup("{\"on\":true,\"station\":null}"); }
  const SkimTsStation *s = &SKIM_TS_STATION[i];
  static const char *const KIND[SKIM_TS_N] = { [SKIM_TS_DCF77P] = "code", [SKIM_TS_ALS162] = "phase", [SKIM_TS_PCSK225] = "frame" };
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"on\":true,\"now\":%" G_GINT64_FORMAT ",\"station\":\"%s\",\"name\":\"%s\",\"place\":\"%s\",\"hz\":%.1f,"
                         "\"kind\":\"%s\"", now_us / 1000, s->key, s->name, s->place, s->hz, KIND[i] ? KIND[i] : "level");
  km_put(h, o, i, coarse);
  g_mutex_lock(&h->lock);
  if (h->at[i] < 0) {
    g_mutex_unlock(&h->lock);
    g_string_append(o, ",\"rx\":false}");
    return g_string_free(o, FALSE);
  }
  SkimTsStatus st[ANTS];
  const guint an = ant_shown(h, (guint)i, st);
  const SkimTsStatus t = st[an];
  const Rx *x = &h->rx[h->at[i]];
  const SkimTsDec *d = h->d[an][i];
  g_string_append_printf(o, ",\"rx\":true,\"state\":\"%s\",", skim_ts_state_name(t.state));
  num(o, "snr", t.cn0 - 10 * log10(2500), "%.1f");
  if (x->ants > 1) { g_string_append_printf(o, ",\"ant\":%u", an); }
  g_string_append_printf(o, ",\"ok\":%u,\"bad\":%u", t.ok, t.bad);
  if (t.utc) { utc_put(h, o, x, &t); }
  if (t.last.utc) { said_put(o, &t.last); }
  if (i == SKIM_TS_PCSK225) {
    SkimTsFrame f[4];
    const guint n = skim_ts_dec_frames(d, since, f, G_N_ELEMENTS(f));
    g_string_append(o, ",\"frames\":[");
    for (guint k = 0; k < n; k++) {
      g_string_append_printf(o, "%s{\"n\":%" G_GINT64_FORMAT ",\"ok\":%s,\"fixed\":%s,\"utc\":%" G_GINT64_FORMAT ",\"hex\":\"", k ? "," : "",
                             f[k].count, f[k].ok ? "true" : "false", f[k].fixed ? "true" : "false", f[k].utc);
      for (guint j = 0; j < sizeof f[k].f; j++) { g_string_append_printf(o, "%02x", f[k].f[j]); }
      g_string_append(o, "\",\"v\":[");
      for (guint j = 0; j < SKIM_TS_FRAME_BITS; j++) { g_string_append_printf(o, "%s%d", j ? "," : "", f[k].lv[j]); }
      g_string_append(o, "]}");
    }
    g_string_append(o, "]}");
  } else {
    char was[61];
    skim_ts_dec_minute_was(d, was);
    SkimTsScopeSec *q = g_new(SkimTsScopeSec, SCOPE_SECS);
    const guint n = skim_ts_dec_scope(d, since, q, SCOPE_SECS);
    if (t.state >= SKIM_TS_SECONDS) {                       /* which second when: the page stamps the picture with it */
      g_string_append_printf(o, ",\"at_n\":%" G_GINT64_FORMAT ",\"at\":%.0f", t.count, here_ms(h, x, &t));
    }
    g_string_append_printf(o, ",\"sec\":%u,\"bits\":\"%s\",\"was\":\"%s\",\"from_ms\":%.0f,\"step_ms\":%d,\"secs\":[", t.minute_sec, t.bits, was,
                           1000 * SKIM_TS_SCOPE_FROM_S, 1000 / SKIM_TS_SCOPE_N);
    for (guint k = 0; k < n; k++) {
      g_string_append_printf(o, "%s{\"n\":%" G_GINT64_FORMAT ",\"s\":%u,\"b\":\"%c\",\"v\":[", k ? "," : "", q[k].sec, q[k].minute_sec, q[k].sym);
      for (guint j = 0; j < SKIM_TS_SCOPE_N; j++) { g_string_append_printf(o, "%s%d", j ? "," : "", q[k].v[j]); }
      g_string_append(o, "]}");
    }
    g_string_append(o, "]}");
    g_free(q);
  }
  g_mutex_unlock(&h->lock);
  return g_string_free(o, FALSE);
}

char *skim_hd_timesig_minute_json(SkimHdTimesig *h) {
  if (!h) { return g_strdup("{\"on\":false}"); }
  GString *o = g_string_new("{\"on\":true,\"stations\":[");
  guint k = 0;
  g_mutex_lock(&h->lock);
  for (guint i = 0; i < SKIM_TS_N; i++) {
    if (!h->near[i] || h->at[i] < 0) { continue; }
    SkimTsStatus st[ANTS];
    const guint an = ant_shown(h, i, st);
    const SkimTsDec *d = h->d[an][i];
    char bits[61], was[61];
    guint sec = st[an].minute_sec;
    if (i == SKIM_TS_PCSK225) {
      sec = skim_ts_dec_steps(d, bits, was);
    } else {
      memcpy(bits, st[an].bits, sizeof bits);
      skim_ts_dec_minute_was(d, was);
    }
    if (sec >= 60) { continue; }
    g_string_append_printf(o, "%s{\"key\":\"%s\",\"step\":%d,\"sec\":%u,\"bits\":\"%s\",\"was\":\"%s\"}", k++ ? "," : "", SKIM_TS_STATION[i].key,
                           i == SKIM_TS_PCSK225 ? 60 / SKIM_TS_STEPS : 1, sec, bits, was);
  }
  g_mutex_unlock(&h->lock);
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

char *skim_hd_timesig_json(SkimHdTimesig *h, guint hours, const char *ref, gboolean coarse, gint64 now_us) {
  if (!h) { return g_strdup("{\"on\":false}"); }
  int want = -1;
  for (int i = 0; i < SKIM_TS_N && ref; i++) { if (!strcmp(ref, SKIM_TS_STATION[i].key)) { want = i; } }
  GString *o = g_string_new(NULL);
  g_mutex_lock(&h->lock);
  const Row *nr = NULL;                 /* the newest minute all could be in      */
  const gint64 now = now_us / G_USEC_PER_SEC;
  for (guint i = 0; i < MIN(h->nrow, 4u); i++) {
    const Row *r = &h->row[(h->head + SKIM_TIMESIG_KEEP_MIN - 1 - i) % SKIM_TIMESIG_KEEP_MIN];
    if (now - r->t > SKIM_TS_WINDOW_S / 2 + 12 && now - r->t < 4 * SKIM_TS_WINDOW_S) { nr = r; break; }
  }
  const int rf = nr ? ref_of(nr, want) : -1;
  g_string_append_printf(o, "{\"on\":true,\"now\":%" G_GINT64_FORMAT ",\"window_s\":%d,\"coarse\":%s,\"place\":%s,\"ref\":",
                         now_us / 1000, SKIM_TS_WINDOW_S, coarse ? "true" : "false", h->have_pos ? "true" : "false");
  if (rf >= 0) { g_string_append_printf(o, "\"%s\"", SKIM_TS_STATION[rf].key); } else { g_string_append(o, "null"); }
  g_string_append_printf(o, ",\"measured\":%" G_GINT64_FORMAT ",", nr ? nr->t : 0);
  num(o, "clock_ppm", h->clock, "%.3f");
  g_string_append_c(o, ',');
  num(o, "clock_set", h->ppm, "%.3f");
  avg_put(h, o, coarse, now_us);
  g_string_append(o, ",\"bands\":[");
  guint k = 0;
  for (guint b = 0; b < h->nb; b++) {
    const Rx *x = &h->rx[b];
    if (!x->used) { continue; }
    char *nm = skim_json_str(x->name);
    g_string_append_printf(o, "%s{\"band\":\"%s\",\"centre_hz\":%.0f,\"rate\":%.0f,\"filled\":%" G_GUINT64_FORMAT, k++ ? "," : "",
                           nm, x->centre, x->rate, x->lost);
    if (x->ants > 1) { g_string_append_printf(o, ",\"ants\":2,\"b_missing\":%s", x->dry > DRY_S * x->rate ? "true" : "false"); }
    g_string_append_c(o, '}');
    g_free(nm);
  }
  g_string_append(o, "],\"stations\":[");
  k = 0;
  for (int i = 0; i < SKIM_TS_N; i++) {
    const SkimTsStation *s = &SKIM_TS_STATION[i];
    if (!h->near[i]) { continue; }
    g_string_append_printf(o, "%s{\"key\":\"%s\",\"name\":\"%s\",\"place\":\"%s\",\"how\":\"%s\",\"hz\":%.1f,\"rx\":%s", k++ ? "," : "",
                           s->key, s->name, s->place, s->how, s->hz, h->at[i] >= 0 ? "true" : "false");
    km_put(h, o, i, coarse);
    if (h->have_pos) {
      g_string_append_c(o, ',');
      num(o, "way_us", 10 * rint((coarse ? h->way_out_us : h->way_us)[i] / 10), "%.0f");
    }
    if (h->at[i] < 0) { g_string_append_c(o, '}'); continue; }
    SkimTsStatus st[ANTS];
    const guint an = ant_shown(h, (guint)i, st);
    const SkimTsStatus t = st[an];
    const Rx *x = &h->rx[h->at[i]];
    g_string_append_printf(o, ",\"state\":\"%s\",", skim_ts_state_name(t.state));
    num(o, "snr", t.cn0 - 10 * log10(2500), "%.1f");
    g_string_append_printf(o, ",\"ok\":%u,\"bad\":%u,\"sec\":%u,\"bits\":\"%s\",", t.ok, t.bad, t.minute_sec, t.bits);
    num(o, "match", t.match, "%.2f");
    if (x->ants > 1) {                  /* both antennas: which is shown, and each  */
      g_string_append_printf(o, ",\"ant\":%u,\"ants\":[", an);
      for (guint a = 0; a < ANTS; a++) {
        g_string_append_printf(o, "%s{\"state\":\"%s\",\"ok\":%u,", a ? "," : "", skim_ts_state_name(st[a].state), st[a].ok);
        num(o, "snr", st[a].cn0 - 10 * log10(2500), "%.1f");
        g_string_append_c(o, ',');
        num(o, "se_us", !coarse && nr && nr->c[a][i].marks ? nr->c[a][i].se : NAN, "%.1f");
        g_string_append_c(o, '}');
      }
      g_string_append(o, "],");
      num(o, "ab_us", coarse ? NAN : ab_us(h, (guint)i), "%.1f");
    }
    if (t.utc) { utc_put(h, o, x, &t); }
    if (t.last.utc) { said_put(o, &t.last); }
    if (nr && cell(nr, i)->marks) {
      const Cell *c = cell(nr, i);
      g_string_append(o, ",\"min\":{");
      put_us(o, "dev_us", dev_us(h, nr, i, rf, coarse), coarse);
      g_string_append_c(o, ',');
      put_us(o, "pc_us", pc_us(h, nr, i, coarse), coarse);
      g_string_append_c(o, ',');
      num(o, "se_us", coarse ? NAN : c->se, "%.1f");
      g_string_append_c(o, ',');
      num(o, "clock_ppm", c->clock, "%.4f");
      g_string_append_c(o, ',');
      num(o, "carrier_ppb", ppb_off(nr, i, rf), "%.1f");
      gint64 mine, its;                 /* a whole second (or a minute) apart from the reference */
      const gboolean both = rf >= 0 && cell_whole(nr, c, &mine) && cell_whole(nr, cell(nr, rf), &its);
      if (x->ants > 1) { g_string_append_printf(o, ",\"ant\":%u", used_ant(nr, i)); }
      g_string_append_printf(o, ",\"marks\":%u,\"seconds_off\":", c->marks);
      if (both) {
        g_string_append_printf(o, "%.0f}", rint((cell_ph(nr, c) - cell_ph(nr, cell(nr, rf))) / 1e6 - (double)(mine - its)) + 0.0);
      } else {
        g_string_append(o, "null}");
      }
    }
    g_string_append_c(o, '}');
  }
  g_string_append_c(o, ']');
  if (hours) {
    hours = MIN(hours, SKIM_TIMESIG_KEEP_MIN / 60u);
    const guint step = hours <= 6 ? 60 : hours <= 24 ? 300 : 600, n = hours * 3600 / step;
    const gint64 t0 = (now / step + 1) * step - (gint64)n * step;
    g_string_append_printf(o, ",\"hist\":{\"t0\":%" G_GINT64_FORMAT ",\"step\":%u,\"n\":%u", t0, step, n);
    hist_put(h, o, H_DEV, t0, step, n, want, coarse);
    hist_put(h, o, H_PC, t0, step, n, want, coarse);
    hist_put(h, o, H_CLOCK, t0, step, n, want, coarse);
    hist_put(h, o, H_CN0, t0, step, n, want, coarse);
    gboolean two = FALSE;
    for (guint b = 0; b < h->nb; b++) { two |= h->rx[b].used && h->rx[b].ants > 1; }
    for (guint w = H_CN0_A; two && w <= H_ANT; w++) { hist_put(h, o, (Hist)w, t0, step, n, want, coarse); }
    g_string_append_c(o, '}');
  }
  g_string_append_c(o, '}');
  g_mutex_unlock(&h->lock);
  return g_string_free(o, FALSE);
}
