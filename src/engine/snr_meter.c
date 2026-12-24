/* snr_meter.c — see snr_meter.h.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "snr_meter.h"
#include "simd.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* A channel's noise: the median of its 32 ms mean powers over the last
 * 4 s. Not the mean: a strong neighbour's keying sidebands splash into the
 * channel at every edge, and a busy band then has no clean channel left by
 * mean power (snr_test: 22 keyed +30 dB neighbours lifted it 14 dB). */
#define WIN_S        0.032
#define RING         128    /* windows: 4 s                                */
#define RING_READY   32     /* windows before a channel counts: 1 s        */
/* median / mean of a noise-only window ring (snr_test, white noise: -0.4 dB) */
#define MEDIAN_BIAS  0.912
#define PEAK_TAU_S   3.0    /* peak hold decay                             */
#define MARK_TAU_S   0.25   /* mark power, over mark samples only          */
#define MARK_REL     0.25   /* a mark sample: within 6 dB of the peak      */
#define FLOOR_HALF   32     /* neighbours each side: ±4 kHz at 125 Hz      */
/* The floor's percentile among them: at least a fifth of the neighbours
 * must be clean — one in four channels free between strong keyed stations
 * is (snr_test); a station every 375 Hz leaves none, and the floor rises. */
#define FLOOR_RANK   0.2

/* Eight channels side by side: a sample of each costs one vector's work
 * (push_row). seen says it all: the MA's slot is seen % 3, the window's
 * sample seen % win, the windows written seen / win. */
#define LANES 8
typedef struct {
  float   ma[3][LANES];     /* 3-tap MA of |x|² (the decoders' smoothing)  */
  double  win[LANES];       /* the window being summed                     */
  double  peak[LANES], mark[LANES];
  guint64 seen[LANES];
} __attribute__((aligned(64))) SnrGrp;

struct _SkimSnrMeter {
  guint   nchan;
  double  to_2500_db;       /* channel noise bandwidth → 2500 Hz           */
  double  a_peak, a_mark;
  guint   win;              /* samples per window                          */
  SnrGrp *grp;              /* [(nchan + 7) / 8]                           */
  float  *ring;             /* [nchan][RING] window mean powers            */
  double *scratch;
  double *medv;             /* refresh: every channel's noise              */
  double *floor;            /* refresh: every channel's band floor         */
};

SkimSnrMeter *skim_snr_meter_new(guint nchan, double rate, double enbw_hz) {
  if (nchan == 0 || rate <= 0 || enbw_hz <= 0)
    return NULL;
  SkimSnrMeter *m = g_new0(SkimSnrMeter, 1);
  m->nchan  = nchan;
  m->to_2500_db = 10.0 * log10(enbw_hz / 2500.0);
  m->win    = MAX(1u, (guint)lround(WIN_S * rate));
  m->a_peak = 1.0 / (PEAK_TAU_S * rate);
  m->a_mark = 1.0 / (MARK_TAU_S * rate);
  m->grp = g_aligned_alloc0((nchan + LANES - 1) / LANES, sizeof(SnrGrp), 64);
  m->ring = g_new0(float, (gsize)nchan * RING);
  m->scratch = g_new(double, 2 * FLOOR_HALF + 1);
  m->medv = g_new(double, nchan);
  m->floor = g_new(double, nchan);
  for (guint c = 0; c < nchan; c++) { m->floor[c] = NAN; }
  return m;
}

void skim_snr_meter_free(SkimSnrMeter *m) {
  if (!m)
    return;
  g_aligned_free(m->grp);
  g_free(m->ring);
  g_free(m->scratch);
  g_free(m->medv);
  g_free(m->floor);
  g_free(m);
}

/* Windows channel c has written. */
static guint64 windows(const SkimSnrMeter *m, guint c) {
  return m->grp[c / LANES].seen[c % LANES] / m->win;
}

void skim_snr_meter_push(SkimSnrMeter *m, guint chan, const float *iq,
                         guint nframes) {
  if (!m || chan >= m->nchan)
    return;
  SnrGrp *g = &m->grp[chan / LANES];
  const guint l = chan % LANES;
  for (guint n = 0; n < nframes; n++) {
    const float i = iq[2 * n], q = iq[2 * n + 1];
    const guint64 seen = g->seen[l]++;
    g->ma[seen % 3][l] = i * i + q * q;
    const double p = (g->ma[0][l] + g->ma[1][l] + g->ma[2][l]) / (double)MIN(seen + 1, 3);
    g->win[l] += i * i + q * q;
    if ((seen + 1) % m->win == 0) {
      m->ring[(gsize)chan * RING + (seen / m->win) % RING] = (float)(g->win[l] / m->win);
      g->win[l] = 0;
    }
    if (seen == 0) {
      g->peak[l] = g->mark[l] = p;
      continue;
    }
    g->peak[l] = p > g->peak[l] ? p : g->peak[l] + m->a_peak * (p - g->peak[l]);
    if (p > MARK_REL * g->peak[l]) { g->mark[l] += m->a_mark * (p - g->mark[l]); }
  }
}

typedef float   V8f __attribute__((vector_size(32)));
typedef gint64  V8l __attribute__((vector_size(64)));
#define PICK(mask, a, b) ((SkimV8d)(((mask) & (V8l)(a)) | (~(mask) & (V8l)(b))))

/* One sample of a group's eight channels, all of them past their first and
 * at the same count: skim_snr_meter_push's arithmetic, a channel a lane. */
SKIM_CLONES
static void push_grp(SnrGrp *g, const float *iq, guint slot, double n_ma, double a_peak,
                     double a_mark) {
  SkimV16f x;
  SKIM_LOAD(x, iq);
  x *= x;
  const V8f v = __builtin_shufflevector(x, x, 0, 2, 4, 6, 8, 10, 12, 14) +
                __builtin_shufflevector(x, x, 1, 3, 5, 7, 9, 11, 13, 15);
  SKIM_STORE(g->ma[slot], v);
  V8f m0, m1, m2;
  SKIM_LOAD(m0, g->ma[0]);
  SKIM_LOAD(m1, g->ma[1]);
  SKIM_LOAD(m2, g->ma[2]);
  SkimV8d win, peak, mark;
  SKIM_LOAD(win, g->win);
  SKIM_LOAD(peak, g->peak);
  SKIM_LOAD(mark, g->mark);
  win += __builtin_convertvector(v, SkimV8d);
  const SkimV8d p = __builtin_convertvector(m0 + m1 + m2, SkimV8d) / n_ma;
  peak = PICK((V8l)(p > peak), p, peak + a_peak * (p - peak));
  mark = PICK((V8l)(p > MARK_REL * peak), mark + a_mark * (p - mark), mark);
  SKIM_STORE(g->win, win);
  SKIM_STORE(g->peak, peak);
  SKIM_STORE(g->mark, mark);
}

void skim_snr_meter_push_row(SkimSnrMeter *m, guint c0, guint nch, const float *row) {
  if (!m || c0 >= m->nchan)
    return;
  nch = MIN(nch, m->nchan - c0);
  guint c = 0;
  while (c < nch) {
    const guint at = c0 + c;
    SnrGrp *g = &m->grp[at / LANES];
    const guint64 seen = g->seen[0];
    gboolean same = at % LANES == 0 && nch - c >= LANES && seen > 0;
    for (guint l = 1; same && l < LANES; l++) { same = g->seen[l] == seen; }
    if (!same) {
      skim_snr_meter_push(m, at, row + 2 * c, 1);
      c++;
      continue;
    }
    push_grp(g, row + 2 * c, (guint)(seen % 3), (double)MIN(seen + 1, 3), m->a_peak, m->a_mark);
    const gboolean full = (seen + 1) % m->win == 0;
    const guint slot = (guint)((seen / m->win) % RING);
    for (guint l = 0; l < LANES; l++) {
      g->seen[l] = seen + 1;
      if (full) {
        m->ring[(gsize)(at + l) * RING + slot] = (float)(g->win[l] / m->win);
        g->win[l] = 0;
      }
    }
    c += LANES;
  }
}

typedef gint32 V16i __attribute__((vector_size(64)));

/* The k-th smallest of n ≤ RING powers: its bits one after another, each
 * from how many of them lie under. Compared as integers, which orders
 * numbers of 0 and more as floats are ordered. */
SKIM_CLONES
static float kth_power(const float *v, guint n, guint k) {
  gint32 pad[RING] __attribute__((aligned(64)));
  if (n < RING) {
    memcpy(pad, v, n * sizeof(float));
    for (guint i = n; i < RING; i++) { pad[i] = G_MAXINT32; }
    v = (const float *)pad;
  }
  gint32 lo = 0;                             /* the answer is lo or more    */
  for (gint32 bit = 1 << 30; bit; bit >>= 1) {
    const gint32 t = lo | bit;
    V16i under = { 0 };
    for (guint i = 0; i < RING; i += 16) {
      V16i x;
      SKIM_LOAD(x, v + i);
      under += x < t;                        /* −1 a lane                   */
    }
    gint32 u[16], cnt = 0;
    SKIM_STORE(u, under);
    for (guint i = 0; i < 16; i++) { cnt -= u[i]; }
    if ((guint)cnt <= k) { lo = t; }
  }
  float r;
  memcpy(&r, &lo, sizeof r);
  return r;
}

static int cmp_double(const void *a, const void *b) {
  const double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}

/* One channel's noise power: its window median, unbiased. */
static double chan_noise(const SkimSnrMeter *m, guint c) {
  const guint n = (guint)MIN(windows(m, c), RING);
  return kth_power(m->ring + (gsize)c * RING, n, n / 2) / MEDIAN_BIAS;
}

double skim_snr_meter_db(SkimSnrMeter *m, guint chan) {
  if (!m || chan >= m->nchan || windows(m, chan) < RING_READY)
    return NAN;
  /* refreshed floors (a set_floor backend asked for them) are at most a
   * second old: no median over the neighbours per decode event */
  if (!isnan(m->floor[chan]) && m->floor[chan] > 0) {
    const double noise = m->floor[chan];
    const double sig = m->grp[chan / LANES].mark[chan % LANES] - noise;
    return 10.0 * log10(MAX(sig, 1e-3 * noise) / noise) + m->to_2500_db;
  }
  const gint M = (gint)m->nchan;
  const gint half = MIN(FLOOR_HALF, (M - 1) / 2);
  guint k = 0;
  for (gint d = -half; d <= half; d++) {
    const guint c = (guint)(((gint)chan + d % M + M) % M);
    if (windows(m, c) >= RING_READY) { m->scratch[k++] = chan_noise(m, c); }
  }
  if (k == 0)
    return NAN;
  qsort(m->scratch, k, sizeof(double), cmp_double);
  const double noise = m->scratch[(guint)(FLOOR_RANK * (k - 1))];
  if (noise <= 0)
    return NAN;
  const double sig = m->grp[chan / LANES].mark[chan % LANES] - noise;
  return 10.0 * log10(MAX(sig, 1e-3 * noise) / noise) + m->to_2500_db;
}

/* v[0..k), ascending: x's place, x put in, x (one that is there) taken out;
 * a NAN is no reading. */
static guint place(const double *v, guint k, double x) {
  guint i = 0;
  for (guint j = 0; j < k; j++) { i += v[j] < x; }
  return i;
}

static guint put(double *v, guint k, double x) {
  if (isnan(x))
    return k;
  const guint i = place(v, k, x);
  memmove(v + i + 1, v + i, (k - i) * sizeof(double));
  v[i] = x;
  return k + 1;
}

static guint take(double *v, guint k, double x) {
  if (isnan(x))
    return k;
  const guint i = place(v, k, x);
  memmove(v + i, v + i + 1, (k - i - 1) * sizeof(double));
  return k - 1;
}

void skim_snr_meter_refresh(SkimSnrMeter *m) {
  if (!m)
    return;
  for (guint c = 0; c < m->nchan; c++) {
    m->medv[c] = windows(m, c) >= RING_READY ? chan_noise(m, c) : NAN;
  }
  /* the neighbours in order of power, one in and one out a channel */
  const guint M = m->nchan;
  const guint half = MIN((guint)FLOOR_HALF, (M - 1) / 2);
  guint k = 0;
  for (guint d = 0; d < 2 * half; d++) { k = put(m->scratch, k, m->medv[(M - half + d) % M]); }
  for (guint c = 0; c < M; c++) {
    k = put(m->scratch, k, m->medv[(c + half) % M]);
    m->floor[c] = k ? m->scratch[(guint)(FLOOR_RANK * (k - 1))] : NAN;
    k = take(m->scratch, k, m->medv[(c + M - half) % M]);
  }
}

double skim_snr_meter_noise(const SkimSnrMeter *m, guint chan) {
  return m && chan < m->nchan ? m->floor[chan] : NAN;
}

double skim_snr_esn0_dot(double snr2500_db, double wpm) {
  return wpm > 0 ? snr2500_db + 10.0 * log10(2500.0 * 1.2 / wpm) : NAN;
}
