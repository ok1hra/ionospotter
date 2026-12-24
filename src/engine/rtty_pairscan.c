/* rtty_pairscan.c — see rtty_pairscan.h. The arithmetic is decode_rtty.c's
 * pair_scan, bin_at, tone_centroid and nth_smallest (where each choice is
 * explained); decode_rtty.c keeps its own copy, so the classic engine stays
 * byte for byte as it was.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "rtty_pairscan.h"

#include <fftw3.h>
#include <math.h>
#include <string.h>

#include "fftw_lock.h"
#include "select.h"
#include "simd.h"

#define HALF     85.0              /* half the 170 Hz shift              */
#define TONE_WIN 2                 /* a tone: the strongest of ± 2 bins  */

struct _SkimRttyPairScan {
  SkimRttyPairScanCfg c;
  fftwf_complex *fin, *fout;
  fftwf_plan     plan;
  float   *win, *wbuf;             /* window [fft], input ring [2 fft]   */
  double  *psd, *sorted, *near_max;
  guint    wpos, wfill, hop_fill;
  gboolean primed;
  double   alpha;
  gboolean acq;
  double   centre_hz, pair_q, lost_s, level;
  /* the centres an idle channel tries, and the bins of their tones */
  guint    ncand;
  double  *cand;
  guint   *cand_m, *cand_p;
};

static guint bin_at(const SkimRttyPairScan *ps, double hz);
static double centre_lim(const SkimRttyPairScan *ps);

SkimRttyPairScan *skim_rtty_pairscan_new(const SkimRttyPairScanCfg *cfg) {
  SkimRttyPairScan *ps = g_new0(SkimRttyPairScan, 1);
  ps->c = *cfg;
  const guint N = cfg->fft;
  ps->fin = fftwf_alloc_complex(N);
  ps->fout = fftwf_alloc_complex(N);
  skim_fftw_lock();
  ps->plan = fftwf_plan_dft_1d((int)N, ps->fin, ps->fout, FFTW_FORWARD, FFTW_ESTIMATE);
  skim_fftw_unlock();
  ps->win = g_new(float, N);
  ps->wbuf = g_new0(float, 2 * N);
  ps->psd = g_new0(double, N);
  ps->sorted = g_new(double, N);
  ps->near_max = g_new(double, N);
  for (guint i = 0; i < N; i++) { ps->win[i] = 0.5f - 0.5f * cosf(2.0f * (float)G_PI * i / (N - 1)); }
  ps->alpha = (double)cfg->hop / (cfg->rate * 0.8);
  const double bin_hz = cfg->rate / N, lim = centre_lim(ps);
  const guint most = lim > 0 ? (guint)(2.0 * lim / bin_hz) + 2 : 1;
  ps->cand = g_new(double, most);
  ps->cand_m = g_new(guint, most);
  ps->cand_p = g_new(guint, most);
  for (double c = -lim; c <= lim && ps->ncand < most; c += bin_hz) {
    if (fabs(c) > lim) { continue; }
    ps->cand[ps->ncand] = c;
    ps->cand_m[ps->ncand] = bin_at(ps, c + HALF);
    ps->cand_p[ps->ncand++] = bin_at(ps, c - HALF);
  }
  return ps;
}

void skim_rtty_pairscan_free(SkimRttyPairScan *ps) {
  if (!ps) { return; }
  skim_fftw_lock();
  fftwf_destroy_plan(ps->plan);
  skim_fftw_unlock();
  fftwf_free(ps->fin);
  fftwf_free(ps->fout);
  g_free(ps->win); g_free(ps->wbuf); g_free(ps->psd); g_free(ps->sorted); g_free(ps->near_max);
  g_free(ps->cand); g_free(ps->cand_m); g_free(ps->cand_p);
  g_free(ps);
}

static guint bin_at(const SkimRttyPairScan *ps, double hz) {
  const gint N = (gint)ps->c.fft;
  const gint b = (gint)floor(hz / (ps->c.rate / N) + 0.5);
  return (guint)((b % N + N) % N);
}

/* How far from the channel's middle a pair's centre is looked for. */
static double centre_lim(const SkimRttyPairScan *ps) {
  return MIN(ps->c.rate / 2.0 - HALF - TONE_WIN * (ps->c.rate / ps->c.fft), ps->c.centre_lim_hz);
}

static double tone_centroid(const SkimRttyPairScan *ps, double hz, double floor_p) {
  const guint N = ps->c.fft, c = bin_at(ps, hz);
  const double bin_hz = ps->c.rate / N;
  double psum = 0.0, wsum = 0.0;
  for (gint d = -TONE_WIN; d <= TONE_WIN; d++) {
    const guint b = (c + (guint)(d + (gint)N)) % N;
    const double w = MAX(ps->psd[b] - floor_p, 0.0);
    psum += w;
    wsum += w * ((b <= N / 2) ? (double)b : (double)b - N) * bin_hz;
  }
  return psum > 0.0 ? wsum / psum : hz;
}

SKIM_DEFINE_SELECT(nth_smallest, double)

/* fin[i] = x[i] · win[i], x the N samples from wpos on in a ring of N. */
static void windowed(const SkimRttyPairScan *ps) {
  const guint N = ps->c.fft, n0 = N - ps->wpos;
  const float *a = ps->wbuf + 2 * ps->wpos, *b = ps->wbuf, *w = ps->win;
  float *o = (float *)ps->fin;
  for (guint i = 0; i < n0; i++) {
    o[2 * i] = a[2 * i] * w[i];
    o[2 * i + 1] = a[2 * i + 1] * w[i];
  }
  for (guint i = n0; i < N; i++) {
    o[2 * i] = b[2 * (i - n0)] * w[i];
    o[2 * i + 1] = b[2 * (i - n0) + 1] * w[i];
  }
}

typedef gint64 V8l __attribute__((vector_size(64)));

/* psd follows |X|² by alpha (primed), or is it; N a multiple of 8. Returns
 * its largest. */
SKIM_CLONES
static double psd_step(const float *X, double *psd, guint N, double alpha, gboolean primed) {
  SkimV8d top = { 0 };
  for (guint i = 0; i < N; i += 8) {
    SkimV16f x;
    SKIM_LOAD(x, X + 2 * i);
    const SkimV8d re = __builtin_convertvector(__builtin_shufflevector(x, x, 0, 2, 4, 6, 8, 10, 12, 14), SkimV8d);
    const SkimV8d im = __builtin_convertvector(__builtin_shufflevector(x, x, 1, 3, 5, 7, 9, 11, 13, 15), SkimV8d);
    SkimV8d p = re * re + im * im;
    if (primed) {
      SkimV8d o;
      SKIM_LOAD(o, psd + i);
      p = o + alpha * (p - o);
    }
    SKIM_STORE(psd + i, p);
    const V8l m = (V8l)(p > top);
    top = (SkimV8d)((m & (V8l)p) | (~m & (V8l)top));
  }
  double t[8], best = 0.0;
  SKIM_STORE(t, top);
  for (guint i = 0; i < 8; i++) { best = MAX(best, t[i]); }
  return best;
}

/* How many of psd[0..N) lie under thr. */
SKIM_CLONES
static guint count_under(const double *psd, guint N, double thr) {
  V8l n = { 0 };
  for (guint i = 0; i < N; i += 8) {
    SkimV8d v;
    SKIM_LOAD(v, psd + i);
    n -= (V8l)(v < thr);
  }
  gint64 u[8], s = 0;
  SKIM_STORE(u, n);
  for (guint i = 0; i < 8; i++) { s += u[i]; }
  return (guint)s;
}

/* one periodogram + scan; returns the event */
static guint scan(SkimRttyPairScan *ps) {
  const guint N = ps->c.fft;
  windowed(ps);
  fftwf_execute(ps->plan);
  const double top = psd_step((const float *)ps->fout, ps->psd, N, ps->alpha, ps->primed);
  ps->primed = TRUE;
  if (!ps->acq) {                  /* an idle channel decided cheaply first */
    if (count_under(ps->psd, N, top / (ps->c.acq_ratio - 0.1)) <= N / 2) { return 0; }
  }
  memcpy(ps->sorted, ps->psd, N * sizeof(double));
  const double floor_p = MAX(nth_smallest(ps->sorted, N, N / 2), 1e-30);
  if (!ps->acq && top / floor_p < ps->c.acq_ratio) { return 0; }
  const double bin_hz = ps->c.rate / N;
  const double lim = centre_lim(ps);
  for (guint b = 0; b < N; b++) {
    double p = 0.0;
    if (b >= TONE_WIN && b + TONE_WIN < N) {
      for (guint j = b - TONE_WIN; j <= b + TONE_WIN; j++) { p = MAX(p, ps->psd[j]); }
    } else {
      for (gint d = -TONE_WIN; d <= TONE_WIN; d++) { p = MAX(p, ps->psd[(b + (guint)(d + (gint)N)) % N]); }
    }
    ps->near_max[b] = p;
  }
  double best_q = 0.0, best_c = 0.0, best_sum = 0.0;
  const double hi = ps->centre_hz + 3.0 * bin_hz;
  double at = ps->centre_hz - 3.0 * bin_hz;        /* acquired: around it */
  for (guint i = 0; ps->acq ? at <= hi : i < ps->ncand; i++) {
    const double c = ps->acq ? at : ps->cand[i];
    at += bin_hz;
    if (ps->acq && fabs(c) > lim + 3.0 * bin_hz) { continue; }
    const double pm = ps->near_max[ps->acq ? bin_at(ps, c + HALF) : ps->cand_m[i]];
    const double pp = ps->near_max[ps->acq ? bin_at(ps, c - HALF) : ps->cand_p[i]];
    const double q = MIN(pm, pp) / floor_p;
    if (q > best_q || (q == best_q && pm + pp > best_sum)) {
      best_q = q;
      best_c = c;
      best_sum = pm + pp;
    }
  }
  ps->pair_q = best_q;
  if (!ps->acq && best_q < ps->c.acq_ratio) { return 0; }
  const double c_ref = 0.5 * (tone_centroid(ps, best_c + HALF, floor_p) +
                              tone_centroid(ps, best_c - HALF, floor_p));
  ps->level = 0.5 * best_sum;
  if (!ps->acq) {
    if (ps->c.acq_lim_hz > 0 && fabs(c_ref) > ps->c.acq_lim_hz) { return 0; }   /* the neighbour's */
    ps->acq = TRUE;
    ps->centre_hz = c_ref;
    ps->lost_s = 0.0;
    return SKIM_RTTY_PS_ACQUIRED;
  }
  ps->centre_hz += 0.3 * (c_ref - ps->centre_hz);
  if (best_q < ps->c.rel_ratio) {
    ps->lost_s += (double)ps->c.hop / ps->c.rate;
    if (ps->lost_s > ps->c.rel_secs) {
      ps->acq = FALSE;
      return SKIM_RTTY_PS_RELEASED;
    }
  } else {
    ps->lost_s = 0.0;
  }
  return 0;
}

guint skim_rtty_pairscan_push(SkimRttyPairScan *ps, const float *iq, guint n, guint *at) {
  guint ev = 0;
  const guint N = ps->c.fft;
  for (guint i = 0; i < n; i++) {
    ps->wbuf[2 * ps->wpos] = iq[2 * i];
    ps->wbuf[2 * ps->wpos + 1] = iq[2 * i + 1];
    if (++ps->wpos == N) { ps->wpos = 0; }
    if (ps->wfill < N) { ps->wfill++; }
    if (++ps->hop_fill >= ps->c.hop && ps->wfill == N) {
      ps->hop_fill = 0;
      const guint e = scan(ps);
      if (e) {
        ev |= e;
        if (at) { *at = i; }
      }
    }
  }
  return ev;
}

gboolean skim_rtty_pairscan_acquired(const SkimRttyPairScan *ps) { return ps->acq; }
double   skim_rtty_pairscan_centre(const SkimRttyPairScan *ps) { return ps->centre_hz; }
double   skim_rtty_pairscan_q(const SkimRttyPairScan *ps) { return ps->pair_q; }
double   skim_rtty_pairscan_level(const SkimRttyPairScan *ps) { return ps->acq ? ps->level : 0.0; }
