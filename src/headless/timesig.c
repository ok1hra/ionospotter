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

#include "decim.h"
#include "json.h"

#define OUT_RATE   2000.0
#define N_OUT      40u                  /* the decimator's block: 20 ms           */
#define GAP_US     250000               /* the wire's delay may jump by this much */
#define GAP_LOOK   3000000              /* … and that long before it is a loss    */
#define FILL_MAX_S 60.0                 /* a longer one: the decoders start again */
#define BASES      8u                   /* windows whose arrival is remembered    */
#define C_KM_S     299792.458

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
  Cell   c[SKIM_TS_N];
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
  guint32  run;
  Front    f[SKIM_TS_N];
  guint    in;                          /* samples in the block now               */
  float   *zeros;
  guint64  n;                           /* samples in, since the run's start      */
  gboolean have_mono;
  double   mono_min;                    /* the wire's least delay, µs             */
  double   mono_low;                    /* … of the look under way                */
  gint64   mono_from;
  guint64  base_w[BASES];
  double   base[BASES];                 /* window w: its first sample's arrival, µs */
  guint64  lost;                        /* samples filled in                      */
} Rx;

typedef struct { SkimHdTimesig *h; guint b; } DecUser;

struct _SkimHdTimesig {
  GMutex   lock;
  guint    nb;
  Rx      *rx;
  int      at[SKIM_TS_N];               /* the receiver a station is on, −1       */
  SkimTsDec *d[SKIM_TS_N];
  DecUser  du[SKIM_TS_N];
  SkimTsState was[SKIM_TS_N];
  gboolean have_pos;
  double   way_us[SKIM_TS_N], way_out_us[SKIM_TS_N], km[SKIM_TS_N], km_out[SKIM_TS_N];
  double   ppm;                         /* what the receivers are tuned with      */
  double   clock;                       /* the board's clock by the carriers, ppm; NAN */
  Row     *row;                         /* [SKIM_TIMESIG_KEEP_MIN], a ring        */
  guint    nrow, head;                  /* head: the next one's place             */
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

/* ---- the measured minutes ---------------------------------------------------------------- */

static double wrap_us(double v) { return v - 1e6 * rint(v / 1e6); }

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

static Row *row_of(SkimHdTimesig *h, gint64 t, guint32 run) {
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
  return r;
}

/* the board's clock in a minute by its carriers: their median */
static void clock_by_carriers(SkimHdTimesig *h, Row *r) {
  double v[SKIM_TS_N];
  guint n = 0;
  for (guint i = 0; i < SKIM_TS_N; i++) {
    if (r->c[i].marks && isfinite(r->c[i].clock) && r->c[i].cn0 > 30) { v[n++] = r->c[i].clock; }
  }
  if (!n) { return; }
  for (guint i = 1; i < n; i++) {
    for (guint j = i; j > 0 && v[j] < v[j - 1]; j--) { const double t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
  }
  const double m = n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
  h->clock = r->clk = m;
  for (guint i = 0; i < SKIM_TS_N; i++) {
    if (h->d[i]) { skim_ts_dec_set_clock(h->d[i], m * 1e-6); }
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
  Row *r = row_of(h, (gint64)llrint(mid / 1e6), x->run);
  Cell *c = &r->c[id];
  c->at = (m->n - n0) / fo;
  c->utc = m->utc;
  c->se = (float)(1e6 * m->se / fo);
  c->cn0 = (float)m->cn0;
  c->marks = (guint8)MIN(m->seconds, 255u);
  c->clock = m->have_freq ? (float)(1e6 * (lo_off(h, x) - m->freq_hz) / SKIM_TS_STATION[id].hz) : NAN;
  clock_by_carriers(h, r);
  const double pc = x->base[k] + after_start(x, m->n, m->window) * sample_us(h, x);
  c->pc = m->utc ? pc - 1e6 * (double)m->utc : wrap_us(pc);
}

static void on_time(SkimTsDec *d, const SkimTsTime *t, double n, gpointer user) {
  (void)n;
  const DecUser *u = user;
  SkimHdTimesig *h = u->h;
  const SkimTsId id = skim_ts_dec_id(d);
  SkimTsStatus s;
  skim_ts_dec_status(d, &s);
  if (s.state == SKIM_TS_LOCKED && h->was[id] != SKIM_TS_LOCKED) {
    h->was[id] = SKIM_TS_LOCKED;
    g_message("time: %s — %04d-%02d-%02d %02d:%02d local (UTC%+d:%02d), read twice the same", SKIM_TS_STATION[id].name,
              t->year, t->mon, t->day, t->hour, t->min, t->offset_min / 60, ABS(t->offset_min) % 60);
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
  for (guint i = 0; i < SKIM_TS_N; i++) {
    if (h->at[i] != (int)b) { continue; }
    skim_ts_dec_free(h->d[i]);
    h->du[i] = (DecUser){ h, b };
    const SkimTsCb cb = { on_time, on_measure, &h->du[i] };
    h->d[i] = skim_ts_dec_new((SkimTsId)i, x->rate / x->M, lo_off(h, x), &cb);
    if (!isnan(h->clock)) { skim_ts_dec_set_clock(h->d[i], h->clock * 1e-6); }
    h->was[i] = SKIM_TS_NOTHING;
    const guint fe = i == SKIM_TS_DCF77P && h->at[SKIM_TS_DCF77] == (int)b ? SKIM_TS_DCF77 : i;
    if (fe != i) { continue; }          /* DCF77's phase: its amplitude's front end */
    Front *f = &x->f[i];
    skim_decim_free(f->dec);
    f->on = TRUE;
    f->dec = skim_decim_new(x->M, N_OUT, x->rate / x->M, SKIM_TIMESIG_CUT_HZ, x->taps);
    f->ph[0] = 1;
    f->ph[1] = 0;
    const double a = -2 * G_PI * (SKIM_TS_STATION[i].hz - x->centre) / x->rate;
    f->step[0] = cos(a);
    f->step[1] = sin(a);
  }
}

static void rx_feed(SkimHdTimesig *h, guint b, const float *iq, guint n) {
  Rx *x = &h->rx[b];
  const guint block = N_OUT * x->M;
  while (n) {
    const guint k = MIN(n, block - x->in);
    for (guint i = 0; i < SKIM_TS_N; i++) {
      if (x->f[i].on) { skim_decim_shift(x->f[i].dec, iq, k, x->f[i].ph, x->f[i].step); }
    }
    x->in += k;
    iq += 2 * k;
    n -= k;
    if (x->in < block) { break; }
    x->in = 0;
    for (guint i = 0; i < SKIM_TS_N; i++) {
      if (!x->f[i].on) { continue; }
      double o[2 * N_OUT];
      float y[2 * N_OUT];
      skim_decim_run(x->f[i].dec, o);
      for (guint j = 0; j < 2 * N_OUT; j++) { y[j] = (float)o[j]; }
      skim_ts_dec_push(h->d[i], y, N_OUT);
      if (i == SKIM_TS_DCF77 && h->at[SKIM_TS_DCF77P] == (int)b) { skim_ts_dec_push(h->d[SKIM_TS_DCF77P], y, N_OUT); }
    }
  }
}

/* Samples lost on the way are put in as zeros, so that the clock goes on: a
 * delay on the wire that jumps up and stays there. */
static void rx_gap(SkimHdTimesig *h, guint b, guint n, gint64 mono) {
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
    rx_feed(h, b, x->zeros, k);
    x->n += k;
    fill -= k;
  }
}

void skim_hd_timesig_push_mono(SkimHdTimesig *h, guint b, const float *iq, guint n, gint64 t_end_us, gint64 mono_us) {
  if (!h || b >= h->nb || !h->rx[b].used || !n) { return; }
  Rx *x = &h->rx[b];
  g_mutex_lock(&h->lock);
  rx_gap(h, b, n, mono_us ? mono_us : g_get_monotonic_time());
  rx_feed(h, b, iq, n);
  x->n += n;
  /* the window's first sample's arrival by this block, on the clock the
   * carriers say: the least of a window's blocks is the one held up least */
  const guint64 w = (guint64)((double)(x->n - 1) / (SKIM_TS_WINDOW_S * x->rate));
  const double at = (double)t_end_us - ((double)x->n - (double)w * SKIM_TS_WINDOW_S * x->rate) * sample_us(h, x);
  const guint i = (guint)(w % BASES);
  if (x->base_w[i] != w) {
    x->base_w[i] = w;
    x->base[i] = at;
  } else if (at < x->base[i]) {
    x->base[i] = at;
  }
  g_mutex_unlock(&h->lock);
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
 * board's clock by its carrier (ppm), marks. */

static void row_line(GString *o, const Row *r) {
  for (guint i = 0; i < SKIM_TS_N; i++) {
    const Cell *c = &r->c[i];
    if (!c->marks) { continue; }
    char a[4][G_ASCII_DTOSTR_BUF_SIZE], w[24];
    gint64 whole;
    if (cell_whole(r, c, &whole)) { g_snprintf(w, sizeof w, "%" G_GINT64_FORMAT, whole); } else { g_strlcpy(w, "-", sizeof w); }
    g_string_append_printf(o, "%" G_GINT64_FORMAT "\t%u\t%s\t%s\t%s\t%s\t%s\t%s\t", r->t, r->run, SKIM_TS_STATION[i].key,
                           g_ascii_formatd(a[0], sizeof a[0], "%.2f", cell_ph(r, c)), g_ascii_formatd(a[1], sizeof a[1], "%.1f", c->pc),
                           w, isfinite(c->se) ? g_ascii_formatd(a[2], sizeof a[2], "%.2f", c->se) : "-",
                           g_ascii_formatd(a[3], sizeof a[3], "%.1f", c->cn0));
    if (isfinite(c->clock)) {
      g_string_append_printf(o, "%s\t%u\n", g_ascii_formatd(a[0], sizeof a[0], "%.4f", c->clock), c->marks);
    } else {
      g_string_append_printf(o, "-\t%u\n", c->marks);
    }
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
  if (!h || !h->dir) { return; }
  const gint64 now = now_us / G_USEC_PER_SEC;
  g_mutex_lock(&h->lock);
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
        if (g_strv_length(v) == 10) {
          const gint64 t = g_ascii_strtoll(v[0], NULL, 10);
          int id = -1;
          for (int i = 0; i < SKIM_TS_N; i++) { if (!strcmp(v[2], SKIM_TS_STATION[i].key)) { id = i; } }
          if (id >= 0 && t > now - 60 * SKIM_TIMESIG_KEEP_MIN && t <= now) {
            Row *r = row_of(h, t, (guint32)g_ascii_strtoull(v[1], NULL, 10));
            Cell *c = &r->c[id];                 /* (its row's clk stays 0: `at` is true time) */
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
  h->nb = nb;
  h->rx = g_new0(Rx, MAX(nb, 1u));
  h->ppm = isfinite(cfg->clock_ppm) ? cfg->clock_ppm : 0;
  h->clock = NAN;
  h->row = g_new0(Row, SKIM_TIMESIG_KEEP_MIN);
  h->out = g_string_new(NULL);
  h->have_pos = cfg->have_pos;
  for (guint i = 0; i < SKIM_TS_N; i++) {
    const SkimTsStation *s = &SKIM_TS_STATION[i];
    h->at[i] = -1;
    if (cfg->have_pos) {
      h->km[i] = way_km(cfg->lat, cfg->lon, s->lat, s->lon);
      h->km_out[i] = way_km(cfg->lat_out, cfg->lon_out, s->lat, s->lon);
      h->way_us[i] = 1e6 * h->km[i] / C_KM_S;
      h->way_out_us[i] = 1e6 * h->km_out[i] / C_KM_S;
    }
    for (guint b = 0; b < nb && h->at[i] < 0; b++) {
      if (cfg->band_on[b] && skim_timesig_covers(centres[b], rates[b], s->hz)) { h->at[i] = (int)b; }
    }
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
    x->zeros = g_new0(float, 2 * 4096);
    for (guint i = 0; i < SKIM_TS_N; i++) { x->used |= h->at[i] == (int)b; }
    if (x->used) { rx_run(h, b); }
  }
  return h;
}

void skim_hd_timesig_free(SkimHdTimesig *h) {
  if (!h) { return; }
  skim_hd_timesig_tick(h, g_get_real_time());
  for (guint b = 0; b < h->nb; b++) {
    for (guint i = 0; i < SKIM_TS_N; i++) { skim_decim_free(h->rx[b].f[i].dec); }
    g_free(h->rx[b].zeros);
  }
  for (guint i = 0; i < SKIM_TS_N; i++) { skim_ts_dec_free(h->d[i]); }
  g_free(h->rx);
  g_free(h->row);
  g_free(h->dir);
  g_string_free(h->out, TRUE);
  g_mutex_clear(&h->lock);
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
  static const guint8 ORDER[] = { SKIM_TS_DCF77P, SKIM_TS_DCF77, SKIM_TS_MSF, SKIM_TS_ALS162, SKIM_TS_RBU, SKIM_TS_RTZ,
                                  SKIM_TS_PCSK225 };
  if (want >= 0) { return r->c[want].marks ? want : -1; }
  for (guint i = 0; i < sizeof ORDER; i++) {
    if (r->c[ORDER[i]].marks) { return ORDER[i]; }
  }
  return -1;
}

/* station i against ref in a row, the ways taken off, µs; NAN = neither */
static double dev_us(const SkimHdTimesig *h, const Row *r, int i, int ref, gboolean coarse) {
  if (ref < 0 || !r->c[i].marks || !r->c[ref].marks) { return NAN; }
  const double *w = coarse ? h->way_out_us : h->way_us;
  return wrap_us(cell_ph(r, &r->c[i]) - cell_ph(r, &r->c[ref]) - (w[i] - w[ref]));
}

static double pc_us(const SkimHdTimesig *h, const Row *r, int i, gboolean coarse) {
  return r->c[i].marks ? r->c[i].pc - (coarse ? h->way_out_us : h->way_us)[i] : NAN;
}

static double ppb_off(const Row *r, int i, int ref) {   /* the carrier against the ref's, ppb */
  return ref >= 0 && r->c[i].marks && r->c[ref].marks ? 1000 * ((double)r->c[ref].clock - (double)r->c[i].clock) : NAN;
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

typedef enum { H_DEV, H_PC, H_CLOCK, H_CN0 } Hist;

static void hist_put(const SkimHdTimesig *h, GString *o, Hist what, gint64 t0, guint step, guint n, int want, gboolean coarse) {
  static const char *const KEY[] = { "dev", "pc", "clock", "cn0" };
  g_string_append_printf(o, ",\"%s\":{", KEY[what]);
  double *v = g_new(double, 16);
  guint shown = 0;
  for (int i = 0; i < SKIM_TS_N; i++) {
    if (h->at[i] < 0) { continue; }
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
        const double x = what == H_DEV ? dev_us(h, r, i, ref_of(r, want), coarse) : what == H_PC ? pc_us(h, r, i, coarse)
                       : !r->c[i].marks ? NAN : what == H_CLOCK ? r->c[i].clock : r->c[i].cn0;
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
    SkimTsStatus s;
    skim_ts_dec_status(h->d[i], &s);
    lk += s.state == SKIM_TS_LOCKED;
  }
  char *nm = skim_json_str(b >= 0 ? h->rx[b].name : "");
  char *out = g_strdup_printf("{\"on\":true,\"band\":\"%s\",\"stations\":%u,\"locked\":%u}", nm, n, lk);
  g_free(nm);
  g_mutex_unlock(&h->lock);
  return out;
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
  g_string_append(o, ",\"bands\":[");
  guint k = 0;
  for (guint b = 0; b < h->nb; b++) {
    const Rx *x = &h->rx[b];
    if (!x->used) { continue; }
    char *nm = skim_json_str(x->name);
    g_string_append_printf(o, "%s{\"band\":\"%s\",\"centre_hz\":%.0f,\"rate\":%.0f,\"filled\":%" G_GUINT64_FORMAT "}", k++ ? "," : "",
                           nm, x->centre, x->rate, x->lost);
    g_free(nm);
  }
  g_string_append(o, "],\"stations\":[");
  for (int i = 0; i < SKIM_TS_N; i++) {
    const SkimTsStation *s = &SKIM_TS_STATION[i];
    g_string_append_printf(o, "%s{\"key\":\"%s\",\"name\":\"%s\",\"place\":\"%s\",\"how\":\"%s\",\"hz\":%.1f,\"rx\":%s", i ? "," : "",
                           s->key, s->name, s->place, s->how, s->hz, h->at[i] >= 0 ? "true" : "false");
    if (h->have_pos) {                  /* the way: tens of km, no finer          */
      g_string_append_printf(o, ",\"km\":%.0f,", 10 * rint((coarse ? h->km_out : h->km)[i] / 10));
      num(o, "way_us", 10 * rint((coarse ? h->way_out_us : h->way_us)[i] / 10), "%.0f");
    }
    if (h->at[i] < 0) { g_string_append_c(o, '}'); continue; }
    SkimTsStatus t;
    skim_ts_dec_status(h->d[i], &t);
    const Rx *x = &h->rx[h->at[i]];
    g_string_append_printf(o, ",\"state\":\"%s\",", skim_ts_state_name(t.state));
    num(o, "snr", t.cn0 - 10 * log10(2500), "%.1f");
    g_string_append_printf(o, ",\"ok\":%u,\"bad\":%u,\"sec\":%u,\"bits\":\"%s\",", t.ok, t.bad, t.minute_sec, t.bits);
    num(o, "match", t.match, "%.2f");
    if (t.utc) {                        /* its newest second and when it was here */
      const guint64 w = (guint64)((double)(x->n ? x->n - 1 : 0) / (SKIM_TS_WINDOW_S * x->rate));
      const double at = x->base[w % BASES] + after_start(x, t.n, w) * sample_us(h, x);
      g_string_append_printf(o, ",\"utc\":%" G_GINT64_FORMAT ",\"utc_at\":%.0f", t.utc, at / 1000);
    }
    if (t.last.utc) {
      const SkimTsTime *l = &t.last;
      g_string_append_printf(o, ",\"last\":{\"utc\":%" G_GINT64_FORMAT ",\"local\":\"%04d-%02d-%02d %02d:%02d:%02d\",\"wday\":%d,"
                             "\"offset_min\":%d,\"dst\":%s,\"dst_change\":%s,\"leap\":%s,\"fixed\":%s,\"dut1_ms\":", l->utc, l->year,
                             l->mon, l->day, l->hour, l->min, l->sec, l->wday, l->offset_min, l->dst ? "true" : "false",
                             l->dst_change ? "true" : "false", l->leap ? "true" : "false", l->fixed ? "true" : "false");
      if (l->have_dut1) { g_string_append_printf(o, "%d}", l->dut1_ms); } else { g_string_append(o, "null}"); }
    }
    if (nr && nr->c[i].marks) {
      const Cell *c = &nr->c[i];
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
      const gboolean both = rf >= 0 && cell_whole(nr, c, &mine) && cell_whole(nr, &nr->c[rf], &its);
      g_string_append_printf(o, ",\"marks\":%u,\"seconds_off\":", c->marks);
      if (both) {
        g_string_append_printf(o, "%.0f}", rint((cell_ph(nr, c) - cell_ph(nr, &nr->c[rf])) / 1e6 - (double)(mine - its)) + 0.0);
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
    g_string_append_c(o, '}');
  }
  g_string_append_c(o, '}');
  g_mutex_unlock(&h->lock);
  return g_string_free(o, FALSE);
}
