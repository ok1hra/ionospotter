/* ohf_demod.c — see ohf_demod.h. A port of WIFILT data/ohf-demod.js
 * (open-hf-2800 5ae4fb7: bench/open_hf_bench/{sync,modem,audio_io}.py,
 * sim/open_hf_sim/blanker.py, modem/open_hf_l2/phy_bridge.py,
 * modem/open_hf_l2/rig_io.py), function for function; WIFILT 1b34d67's
 * receiver fixes of v0.5.2-beta.3 (915d574): the header consistency check,
 * the narrowband QRM notcher with an un-notched retry, the debiased
 * coherence; v0.5.3's (57656a8, in v0.5.4-beta.1 c1f4a3d): a narrow
 * burst's UW channel estimate and SNR with the LS noise taken out.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#include "ohf_demod.h"
#include "ohf_fftw.h"
#include "ohf_rx.h"

#include <fftw3.h>
#if defined(__x86_64__) && defined(__GNUC__)
#include <immintrin.h>
#endif
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FS     OHF_FS_BB
#define TWO_PI (2 * M_PI)

static pthread_mutex_t dmu = PTHREAD_MUTEX_INITIALIZER;

/* ── FFTW for the burst search ──────────────────────────────────────────────
 * The preamble search (ohf_acquire_preamble) is what the receiver spends its
 * time on while nothing is sent — a CFO bank of an inverse FFT a hypothesis,
 * every scan, every slot: 92 % of a dial's CPU on noise (2026-12-16). Its
 * transforms run on FFTW; every other transform of the receiver stays
 * ohf_fft_pow2, the JS's own arithmetic. An unnormalised backward FFTW is
 * the JS's inverse times n, and |·|² / n² of it is exact in the scaling (n a
 * power of two) or as near (n = 5·2^k); the CFO bank's product and inverse
 * transform are single precision (below), its metrics double — the search
 * decides as the JS's did: ionospotter-ohf-sens's 2233 bursts heard of 2484
 * with the same time, carrier, CFO, SNR and EVM to 6 decimals as before
 * FFTW. A size is planned FFTW_ESTIMATE at
 * once and FFTW_MEASURE (≤ 0.25 s) at its 64th use: the scans' few sizes get
 * the fast plan (32768: 100 vs 226 µs), a decode's window of its own length
 * never pays for measuring (the old plan is kept: another thread may run it). */
static pthread_mutex_t fxmu = PTHREAD_MUTEX_INITIALIZER;
/* ohf_fftw.h: the planner's lock for all of src/ohf — this one (OHFD's planner on its own thread takes it too) */
void ohf_fftw_lock(void) { pthread_mutex_lock(&fxmu); }
void ohf_fftw_unlock(void) { pthread_mutex_unlock(&fxmu); }
typedef struct FxPlan { struct FxPlan *next; int n, sign, uses; fftw_plan p; } FxPlan;
static FxPlan *fx_plans;
#define FX_MEASURE_AT 64
static fftw_plan fx_make(int n, int sign, unsigned flags) {
  fftw_complex *buf = fftw_alloc_complex((size_t)n);
  if (!buf) abort();
  fftw_set_timelimit(0.25);
  fftw_plan p = fftw_plan_dft_1d(n, buf, buf, sign, flags);
  fftw_free(buf);
  if (!p) abort();
  return p;
}
static fftw_plan fx_plan(int n, int sign) {
  pthread_mutex_lock(&fxmu);
  FxPlan *q = fx_plans;
  while (q && !(q->n == n && q->sign == sign)) q = q->next;
  if (!q) {
    q = calloc(1, sizeof(FxPlan));
    if (!q) abort();
    q->n = n; q->sign = sign; q->p = fx_make(n, sign, FFTW_ESTIMATE);
    q->next = fx_plans; fx_plans = q;
  } else if (q->uses < FX_MEASURE_AT && ++q->uses == FX_MEASURE_AT) {
    q->p = fx_make(n, sign, FFTW_MEASURE);
  }
  fftw_plan p = q->p;
  pthread_mutex_unlock(&fxmu);
  return p;
}
/* in place, x from fftw_alloc_complex(n) */
static void fx_run(fftw_complex *x, int n, int sign) { fftw_execute_dft(fx_plan(n, sign), x, x); }
static fftw_complex *fx_alloc(int n) {
  fftw_complex *x = fftw_alloc_complex((size_t)(n > 0 ? n : 1));
  if (!x) abort();
  return x;
}
/* the same in single precision: the CFO bank's inverse transforms */
typedef struct FxfPlan { struct FxfPlan *next; int n, sign, uses; fftwf_plan p; } FxfPlan;
static FxfPlan *fxf_plans;
static fftwf_plan fxf_make(int n, int sign, unsigned flags) {
  fftwf_complex *buf = fftwf_alloc_complex((size_t)n);
  if (!buf) abort();
  fftwf_set_timelimit(0.25);
  fftwf_plan p = fftwf_plan_dft_1d(n, buf, buf, sign, flags);
  fftwf_free(buf);
  if (!p) abort();
  return p;
}
static fftwf_plan fxf_plan(int n, int sign) {
  pthread_mutex_lock(&fxmu);
  FxfPlan *q = fxf_plans;
  while (q && !(q->n == n && q->sign == sign)) q = q->next;
  if (!q) {
    q = calloc(1, sizeof(FxfPlan));
    if (!q) abort();
    q->n = n; q->sign = sign; q->p = fxf_make(n, sign, FFTW_ESTIMATE);
    q->next = fxf_plans; fxf_plans = q;
  } else if (q->uses < FX_MEASURE_AT && ++q->uses == FX_MEASURE_AT) {
    q->p = fxf_make(n, sign, FFTW_MEASURE);
  }
  fftwf_plan p = q->p;
  pthread_mutex_unlock(&fxmu);
  return p;
}
static void fxf_run(fftwf_complex *x, int n, int sign) { fftwf_execute_dft(fxf_plan(n, sign), x, x); }
static fftwf_complex *fxf_alloc(int n) {
  fftwf_complex *x = fftwf_alloc_complex((size_t)(n > 0 ? n : 1));
  if (!x) abort();
  return x;
}
/* a double spectrum rounded to single, into a new buffer */
static fftwf_complex *to_f(const fftw_complex *X, int n) {
  fftwf_complex *Y = fxf_alloc(n);
  for (int i = 0; i < n; i++) { Y[i][0] = (float)X[i][0]; Y[i][1] = (float)X[i][1]; }
  return Y;
}

/* ── small helpers ──────────────────────────────────────────────────────── */
static int dcmp(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y ? 1 : 0;
}
static double median(const double *arr, int n) {
  if (n <= 0) return 0;
  double *a = malloc(sizeof(double) * n);
  if (!a) abort();
  memcpy(a, arr, sizeof(double) * n);
  qsort(a, n, sizeof(double), dcmp);
  double r = (n & 1) ? a[n >> 1] : 0.5 * (a[n / 2 - 1] + a[n / 2]);
  free(a);
  return r;
}
static double clip(double x, double lo, double hi) { return x < lo ? lo : (x > hi ? hi : x); }
static double parabolic(double ym1, double y0, double yp1) {
  double d = ym1 - 2 * y0 + yp1;
  if (fabs(d) < 1e-18) return 0;
  return clip(0.5 * (ym1 - yp1) / d, -0.5, 0.5);
}
static int next_pow2(int n) { int m = 1; while (m < n) m <<= 1; return m; }
static double dmax(double a, double b) { return a > b ? a : b; }
static double dmin(double a, double b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }

/* x * exp(-j 2 pi f t), t = i / fs (new array) */
static OhfCx rotate(OhfArena *a, OhfCx x, double f, double fs) {
  int n = x.n;
  OhfCx out = ohf_cx(a, n);
  double w = -TWO_PI * f / (fs ? fs : FS);
  for (int i = 0; i < n; i++) {
    double c = cos(w * i), s = sin(w * i);
    out.re[i] = x.re[i] * c - x.im[i] * s; out.im[i] = x.re[i] * s + x.im[i] * c;
  }
  return out;
}

/* FFT linear convolution of complex x with real h, 'same' centered */
static OhfCx conv_same_real(OhfArena *a, OhfCx x, const double *h, int nh, double scale) {
  int nx = x.n, outLen = nx + nh - 1, n = next_pow2(outLen);
  double *ar = calloc(n, sizeof(double)), *ai = calloc(n, sizeof(double));
  double *br = calloc(n, sizeof(double)), *bi = calloc(n, sizeof(double));
  if (!ar || !ai || !br || !bi) abort();
  memcpy(ar, x.re, sizeof(double) * nx); memcpy(ai, x.im, sizeof(double) * nx);
  memcpy(br, h, sizeof(double) * nh);
  ohf_fft_pow2(ar, ai, n, false); ohf_fft_pow2(br, bi, n, false);
  for (int k = 0; k < n; k++) { double r = ar[k] * br[k] - ai[k] * bi[k]; ai[k] = ar[k] * bi[k] + ai[k] * br[k]; ar[k] = r; }
  ohf_fft_pow2(ar, ai, n, true);
  int half = (nh - 1) >> 1;
  OhfCx out = ohf_cx(a, nx);
  for (int i = 0; i < nx; i++) { out.re[i] = ar[half + i] * scale; out.im[i] = ai[half + i] * scale; }
  free(ar); free(ai); free(br); free(bi);
  return out;
}

/* Matched filter at 19.2 kHz ('same', / sqrt(sps)) evaluated lazily */
typedef struct {
  OhfCx bb; const double *h; int nh, half; double g; int n;
  double *re, *im; uint8_t *ok;
} LazyMF;

static LazyMF *lazymf(OhfArena *a, OhfCx bb, int sps, double alpha) {
  LazyMF *m = OA_NEW(a, LazyMF, 1);
  m->bb = bb; m->h = ohf_rrc_taps(sps, alpha, OHF_RRC_SPAN, &m->nh); m->half = (m->nh - 1) >> 1;
  m->g = 1 / sqrt((double)sps); m->n = bb.n;
  m->re = OA_NEW(a, double, m->n); m->im = OA_NEW(a, double, m->n); m->ok = OA_NEW(a, uint8_t, m->n);
  return m;
}
static int mf_at(LazyMF *m, long long ii) {
  int i;
  if (ii < 0) i = 0; else if (ii >= m->n) i = m->n - 1; else i = (int)ii;
  if (m->n <= 0) return 0;
  if (!m->ok[i]) {
    const double *h = m->h, *xr = m->bb.re, *xi = m->bb.im;
    int c = i + m->half;
    int k0 = imax(0, c - (m->n - 1)), k1 = imin(m->nh - 1, c);
    double sr = 0, si = 0;
    for (int k = k0; k <= k1; k++) { int j = c - k; sr += h[k] * xr[j]; si += h[k] * xi[j]; }
    m->re[i] = sr * m->g; m->im[i] = si * m->g; m->ok[i] = 1;
  }
  return i;
}
/* conj(uw) . mf[idx0 + j*step] */
static void mf_vdot_uw(LazyMF *m, OhfCx uw, long long idx0, int step, double *outr, double *outi) {
  double sr = 0, si = 0;
  for (int j = 0; j < uw.n; j++) {
    int i = mf_at(m, idx0 + (long long)j * step);
    double ur = uw.re[j], ui = uw.im[j], yr = m->re[i], yi = m->im[i];
    sr += ur * yr + ui * yi; si += ur * yi - ui * yr;
  }
  *outr = sr; *outi = si;
}

static OhfCx sample_symbols(OhfArena *a, LazyMF *mf, double start, int nSym, int sps) {
  OhfCx out = ohf_cx(a, nSym);
  for (int s = 0; s < nSym; s++) {
    double t = start + (double)s * sps, k0d = floor(t), f = t - k0d, f2 = f * f, f3 = f2 * f;
    long long k0 = (long long)k0d;
    int i0 = mf_at(mf, k0 - 1), i1 = mf_at(mf, k0), i2 = mf_at(mf, k0 + 1), i3 = mf_at(mf, k0 + 2);
    for (int part = 0; part < 2; part++) {
      const double *ar = part ? mf->im : mf->re;
      double p0 = ar[i0], p1 = ar[i1], p2 = ar[i2], p3 = ar[i3];
      double v = 0.5 * (2 * p1 + (-p0 + p2) * f + (2 * p0 - 5 * p1 + 4 * p2 - p3) * f2 + (-p0 + 3 * p1 - 3 * p2 + p3) * f3);
      if (part) out.im[s] = v; else out.re[s] = v;
    }
  }
  return out;
}

/* ── complex dense linear algebra (row-major) ──────────────────────────── */
typedef struct { double *re, *im; int r, c; } CM;
static CM cm(OhfArena *a, int r, int c) { CM m = { OA_NEW(a, double, r * c), OA_NEW(a, double, r * c), r, c }; return m; }

/* Solve A X = B (A n×n, B n×m), Gaussian elimination, partial pivoting */
static CM csolve(OhfArena *a, CM A, CM B) {
  int n = A.r, m = B.c;
  double *ar = OA_NEW(a, double, n * n), *ai = OA_NEW(a, double, n * n);
  double *br = OA_NEW(a, double, n * m), *bi = OA_NEW(a, double, n * m);
  memcpy(ar, A.re, sizeof(double) * n * n); memcpy(ai, A.im, sizeof(double) * n * n);
  memcpy(br, B.re, sizeof(double) * n * m); memcpy(bi, B.im, sizeof(double) * n * m);
  for (int k = 0; k < n; k++) {
    int p = k; double best = -1;
    for (int i = k; i < n; i++) { double v = ar[i * n + k] * ar[i * n + k] + ai[i * n + k] * ai[i * n + k]; if (v > best) { best = v; p = i; } }
    if (p != k) {
      for (int j = 0; j < n; j++) { double t = ar[k * n + j]; ar[k * n + j] = ar[p * n + j]; ar[p * n + j] = t; t = ai[k * n + j]; ai[k * n + j] = ai[p * n + j]; ai[p * n + j] = t; }
      for (int j = 0; j < m; j++) { double t = br[k * m + j]; br[k * m + j] = br[p * m + j]; br[p * m + j] = t; t = bi[k * m + j]; bi[k * m + j] = bi[p * m + j]; bi[p * m + j] = t; }
    }
    double pr = ar[k * n + k], pi = ai[k * n + k], d = pr * pr + pi * pi;
    if (d == 0) d = 1e-300;
    double ir = pr / d, ii = -pi / d;
    for (int i = k + 1; i < n; i++) {
      double xr = ar[i * n + k], xi = ai[i * n + k];
      if (xr == 0 && xi == 0) continue;
      double fr = xr * ir - xi * ii, fi = xr * ii + xi * ir;
      for (int j = k; j < n; j++) {
        double yr = ar[k * n + j], yi = ai[k * n + j];
        ar[i * n + j] -= fr * yr - fi * yi; ai[i * n + j] -= fr * yi + fi * yr;
      }
      for (int j = 0; j < m; j++) {
        double yr = br[k * m + j], yi = bi[k * m + j];
        br[i * m + j] -= fr * yr - fi * yi; bi[i * m + j] -= fr * yi + fi * yr;
      }
    }
  }
  CM X = cm(a, n, m);
  for (int j = 0; j < m; j++) {
    for (int i = n - 1; i >= 0; i--) {
      double sr = br[i * m + j], si = bi[i * m + j];
      for (int k = i + 1; k < n; k++) {
        double a_r = ar[i * n + k], a_i = ai[i * n + k], xr = X.re[k * m + j], xi = X.im[k * m + j];
        sr -= a_r * xr - a_i * xi; si -= a_r * xi + a_i * xr;
      }
      double pr = ar[i * n + i], pi = ai[i * n + i], d = pr * pr + pi * pi;
      if (d == 0) d = 1e-300;
      X.re[i * m + j] = (sr * pr + si * pi) / d; X.im[i * m + j] = (si * pr - sr * pi) / d;
    }
  }
  return X;
}
/* A^H A + reg I */
static CM gram(OhfArena *a, CM A, double reg) {
  int r = A.r, c = A.c;
  CM G = cm(a, c, c);
  for (int i = 0; i < c; i++) for (int j = i; j < c; j++) {
    double sr = 0, si = 0;
    for (int k = 0; k < r; k++) {
      double xr = A.re[k * c + i], xi = -A.im[k * c + i], yr = A.re[k * c + j], yi = A.im[k * c + j];
      sr += xr * yr - xi * yi; si += xr * yi + xi * yr;
    }
    G.re[i * c + j] = sr; G.im[i * c + j] = si; G.re[j * c + i] = sr; G.im[j * c + i] = -si;
  }
  for (int i = 0; i < c; i++) G.re[i * c + i] += reg;
  return G;
}
static CM herm(OhfArena *a, CM A) {
  int r = A.r, c = A.c;
  CM H = cm(a, c, r);
  for (int i = 0; i < r; i++) for (int j = 0; j < c; j++) { H.re[j * r + i] = A.re[i * c + j]; H.im[j * r + i] = -A.im[i * c + j]; }
  return H;
}
/* A (r×c) times x (c) → r */
static OhfCx mul_vec(OhfArena *a, CM A, const double *xr, const double *xi) {
  int r = A.r, c = A.c;
  OhfCx o = ohf_cx(a, r);
  for (int i = 0; i < r; i++) {
    double sr = 0, si = 0;
    for (int k = 0; k < c; k++) { double ar = A.re[i * c + k], ai = A.im[i * c + k]; sr += ar * xr[k] - ai * xi[k]; si += ar * xi[k] + ai * xr[k]; }
    o.re[i] = sr; o.im[i] = si;
  }
  return o;
}

/* ── UW channel model (uw_sc_fde._uw_toeplitz_matrix) ───────────────────── */
#define PINV_MAX 64
typedef struct UwModel {
  struct UwModel *next;
  int nUw, lPre, lPost;
  CM U, Uh;
  int nStart, nObs, nTaps;
  OhfCx uw;
  OhfArena *ar;                         /* the model's own memory */
  int npinv; char pkey[PINV_MAX][24]; CM pinv[PINV_MAX]; OhfArena *par;
} UwModel;
static UwModel *uw_list;

static UwModel *uw_model(int nUw, int lPre, int lPost) {
  pthread_mutex_lock(&dmu);
  for (UwModel *m = uw_list; m; m = m->next)
    if (m->nUw == nUw && m->lPre == lPre && m->lPost == lPost) { pthread_mutex_unlock(&dmu); return m; }
  UwModel *m = calloc(1, sizeof(UwModel));
  if (!m) abort();
  m->nUw = nUw; m->lPre = lPre; m->lPost = lPost;
  m->ar = ohf_arena_new(); m->par = ohf_arena_new();
  m->uw = ohf_zadoff_chu(nUw, OHF_ZC_ROOT);
  m->nStart = lPost; m->nObs = nUw - lPre - lPost; m->nTaps = lPre + lPost + 1;
  m->U = cm(m->ar, m->nObs, m->nTaps);
  for (int row = 0; row < m->nObs; row++) for (int col = 0; col < m->nTaps; col++) {
    int lag = col - lPre, src = m->nStart + row - lag;
    m->U.re[row * m->nTaps + col] = m->uw.re[src]; m->U.im[row * m->nTaps + col] = m->uw.im[src];
  }
  m->Uh = herm(m->ar, m->U);
  m->next = uw_list; uw_list = m;
  pthread_mutex_unlock(&dmu);
  return m;
}
/* the regularised pseudo-inverse, copied into the caller's arena */
static CM uw_pinv(OhfArena *a, UwModel *m, double reg) {
  char key[24];
  snprintf(key, sizeof key, "%.11e", reg);   /* 12 significant digits, as toPrecision(12) */
  pthread_mutex_lock(&dmu);
  int hit = -1;
  for (int i = 0; i < m->npinv; i++) if (!strcmp(m->pkey[i], key)) { hit = i; break; }
  if (hit < 0) {
    if (m->npinv == PINV_MAX) { ohf_arena_free(m->par); m->par = ohf_arena_new(); m->npinv = 0; }
    hit = m->npinv++;
    snprintf(m->pkey[hit], sizeof m->pkey[hit], "%s", key);
    m->pinv[hit] = csolve(m->par, gram(m->par, m->U, reg), m->Uh);
  }
  CM src = m->pinv[hit], out = cm(a, src.r, src.c);
  memcpy(out.re, src.re, sizeof(double) * src.r * src.c); memcpy(out.im, src.im, sizeof(double) * src.r * src.c);
  pthread_mutex_unlock(&dmu);
  return out;
}
static OhfCx uw_obs(OhfCx rx, int k, int nBlock, const UwModel *m) {
  int off = k * nBlock + m->nStart;
  OhfCx v = { rx.re + off, rx.im + off, m->nObs };
  return v;
}
static double resid_power(OhfArena *a, const UwModel *m, OhfCx y, OhfCx h) {
  OhfCx yh = mul_vec(a, m->U, h.re, h.im);
  double e = 0;
  for (int i = 0; i < m->nObs; i++) { double dr = y.re[i] - yh.re[i], di = y.im[i] - yh.im[i]; e += dr * dr + di * di; }
  return e;
}
static double coherence(const OhfCx *hs, int nh) {
  double nr = 0, ni = 0, den = 0;
  for (int k = 0; k + 1 < nh; k++) {
    OhfCx a = hs[k], b = hs[k + 1];
    for (int t = 0; t < a.n; t++) {
      nr += a.re[t] * b.re[t] + a.im[t] * b.im[t]; ni += a.re[t] * b.im[t] - a.im[t] * b.re[t];
      den += hypot(a.re[t], a.im[t]) * hypot(b.re[t], b.im[t]);
    }
  }
  (void)ni;
  /* v0.6.1: Re(sum), max 0 — it runs after the CFO is removed, so a residual rotation (a
   * mid-burst CFO step, TCXO drift) lowers it by cos(dphi) instead of reading ~1.0 */
  return dmax(0, nr / dmax(den, 1e-12));
}

typedef struct {
  OhfCx *hUws; int nH;                  /* nBlocks + 1 */
  OhfCx *Hb;                            /* nBlocks */
  double noise, snrDb, coh;
  UwModel *m;
} UwEst;

/* _estimate_uw_cirs */
static UwEst estimate_uw_cirs(OhfArena *a, OhfCx rx, int nBlocks, int nData, int nUw, int lPre, int lPost) {
  int nBlock = nData + nUw;
  UwModel *m = uw_model(nUw, lPre, lPost);
  CM pls = uw_pinv(a, m, 1e-4);
  double *resid = OA_NEW(a, double, nBlocks + 1), *sigp = OA_NEW(a, double, nBlocks + 1);
  double *pdp = OA_NEW(a, double, m->nTaps);
  for (int t = 0; t < m->nTaps; t++) pdp[t] = 0;
  for (int k = 0; k <= nBlocks; k++) {
    OhfCx y = uw_obs(rx, k, nBlock, m), h = mul_vec(a, pls, y.re, y.im);
    resid[k] = resid_power(a, m, y, h) / imax(m->nObs - m->nTaps, 1);
    double s = 0;
    for (int t = 0; t < m->nTaps; t++) { double p = h.re[t] * h.re[t] + h.im[t] * h.im[t]; s += p; pdp[t] += p; }
    sigp[k] = s;
  }
  for (int t = 0; t < m->nTaps; t++) pdp[t] *= 1.0 / (nBlocks + 1);
  double sigRaw = dmax(median(sigp, nBlocks + 1), 1e-18);
  double noise = dmax(dmax(median(resid, nBlocks + 1), sigRaw * 1e-6), 1e-18);
  double snrDb;
  CM pl;
  if (nData <= 48) {                    /* v0.6.1: the split-geometry narrow payloads (≤ 48/16) too */
    /* v0.5.3 (57656a8): narrow (a 16-symbol UW, 6 taps, 11 observations,
     * 5 degrees of freedom) — the LS estimate's noise taken out of the SNR
     * and of an Empirical-Bayes prior a tap, so the empty taps bring no noise
     * into the TV-MMSE and the real paths stay as they are */
    double *gain = OA_NEW(a, double, m->nTaps), gainSum = 0;
    for (int t = 0; t < m->nTaps; t++) {
      double g = 0;
      for (int i = 0; i < m->nObs; i++) { double r = pls.re[t * m->nObs + i], q = pls.im[t * m->nObs + i]; g += r * r + q * q; }
      gain[t] = g; gainSum += g;
    }
    double sig = dmax(dmax(sigRaw - noise * gainSum, 0.05 * sigRaw), 1e-18);
    double floor_ = dmax(sig * 1e-3, 1e-18), mainFloor = dmax(sig / m->nTaps, 1e-18);
    CM G = gram(a, m->U, 0);
    for (int t = 0; t < m->nTaps; t++) {
      double prior = dmax(pdp[t] - noise * gain[t], floor_);
      if (t == lPre) prior = dmax(prior, mainFloor);
      G.re[t * m->nTaps + t] += clip(noise / prior, 1e-6, 1e3);
    }
    pl = csolve(a, G, m->Uh);
    snrDb = 10 * log10(sig / noise);
  } else {
    /* wide: one prior for every tap (an IF filter's edge ringing stays seen) */
    double reg = clip(noise / dmax(sigRaw / m->nTaps, 1e-18), 1e-6, 4.0);
    pl = uw_pinv(a, m, reg);
    snrDb = 10 * log10(sigRaw / noise);
  }
  UwEst e;
  e.nH = nBlocks + 1;
  e.hUws = OA_NEW(a, OhfCx, nBlocks + 1);
  for (int k = 0; k <= nBlocks; k++) { OhfCx y = uw_obs(rx, k, nBlock, m); e.hUws[k] = mul_vec(a, pl, y.re, y.im); }
  double coh = nBlocks >= 2 ? coherence(e.hUws, nBlocks + 1) : 0;
  e.Hb = OA_NEW(a, OhfCx, nBlocks);
  for (int k = 0; k < nBlocks; k++) {
    OhfCx hm = ohf_cx(a, m->nTaps);
    if (coh > 0.96) {
      int lo = imax(0, k - 2), hi = imin(nBlocks + 1, k + 4);
      for (int j = lo; j < hi; j++) for (int t = 0; t < m->nTaps; t++) { hm.re[t] += e.hUws[j].re[t] / (hi - lo); hm.im[t] += e.hUws[j].im[t] / (hi - lo); }
    } else {
      for (int t = 0; t < m->nTaps; t++) { hm.re[t] = 0.5 * (e.hUws[k].re[t] + e.hUws[k + 1].re[t]); hm.im[t] = 0.5 * (e.hUws[k].im[t] + e.hUws[k + 1].im[t]); }
    }
    OhfCx circ = ohf_cx(a, nBlock);
    for (int t = 0; t < m->nTaps; t++) { int lag = t - lPre, idx = ((lag % nBlock) + nBlock) % nBlock; circ.re[idx] = hm.re[t]; circ.im[idx] = hm.im[t]; }
    e.Hb[k] = ohf_fft(a, circ, false);
  }
  e.noise = noise; e.snrDb = snrDb; e.coh = coh; e.m = m;
  return e;
}

double ohf_uw_cir_probe(OhfCx rx, int nBlocks, int nData, int nUw, int lPre, int lPost, double *pw) {
  OhfArena *a = ohf_arena_new();
  UwEst e = estimate_uw_cirs(a, rx, nBlocks, nData, nUw, lPre, lPost);
  const int nTaps = lPre + lPost + 1;
  for (int k = 0; k <= nBlocks; k++)
    for (int t = 0; t < nTaps; t++) pw[k * nTaps + t] = e.hUws[k].re[t] * e.hUws[k].re[t] + e.hUws[k].im[t] * e.hUws[k].im[t];
  const double snr = e.snrDb;
  ohf_arena_free(a);
  return snr;
}

typedef struct { CM H; OhfCx yc; } TvBlk;

/* _build_tv_mmse_blocks */
static TvBlk *build_tv_blocks(OhfArena *a, OhfCx rx, const UwEst *est, int nBlocks, int nData, int nUw, int lPre, int lPost) {
  const UwModel *m = est->m;
  int nBlock = nData + nUw, nTaps = m->nTaps;
  OhfCx uw = m->uw;
  double uwCenter = m->nStart + 0.5 * (m->nObs - 1);
  int yLo = nUw - lPre, yHi = nUw + nData + lPost, nY = yHi - yLo;
  TvBlk *out = OA_NEW(a, TvBlk, nBlocks);
  double *hr = OA_NEW(a, double, nY * nTaps), *hi_ = OA_NEW(a, double, nY * nTaps);
  OhfCx avg = ohf_cx(a, nTaps);
  for (int k = 0; k < nBlocks; k++) {
    bool mean = (est->coh > 0.996 && nBlocks >= 4);      /* v0.6.1: 0.985 → 0.996 */
    if (mean) {
      memset(avg.re, 0, sizeof(double) * nTaps); memset(avg.im, 0, sizeof(double) * nTaps);
      int lo = imax(0, k - 2), hi = imin(nBlocks + 1, k + 4);
      for (int j = lo; j < hi; j++) for (int t = 0; t < nTaps; t++) { avg.re[t] += est->hUws[j].re[t] / (hi - lo); avg.im[t] += est->hUws[j].im[t] / (hi - lo); }
    }
    OhfCx p0 = est->hUws[imax(0, k - 1)], p1 = est->hUws[k], p2 = est->hUws[k + 1], p3 = est->hUws[imin(nBlocks, k + 2)];
    for (int row = 0; row < nY; row++) {
      double t = (yLo + row - uwCenter) / nBlock, t2 = t * t, t3 = t2 * t;
      for (int q = 0; q < nTaps; q++) {
        double vr, vi;
        if (mean) { vr = avg.re[q]; vi = avg.im[q]; }
        else if (nBlocks >= 3 && est->snrDb >= 10) {
#define F4(a0, a1, a2, a3) (0.5 * (2 * (a1) + (-(a0) + (a2)) * t + (2 * (a0) - 5 * (a1) + 4 * (a2) - (a3)) * t2 + (-(a0) + 3 * (a1) - 3 * (a2) + (a3)) * t3))
          vr = F4(p0.re[q], p1.re[q], p2.re[q], p3.re[q]); vi = F4(p0.im[q], p1.im[q], p2.im[q], p3.im[q]);
#undef F4
        } else { vr = (1 - t) * p1.re[q] + t * p2.re[q]; vi = (1 - t) * p1.im[q] + t * p2.im[q]; }
        hr[row * nTaps + q] = vr; hi_[row * nTaps + q] = vi;
      }
    }
    CM H = cm(a, nY, nData);
    OhfCx yc = ohf_cx(a, nY);
    int base = k * nBlock;
    for (int row = 0; row < nY; row++) {
      int r = yLo + row;
      double ur = 0, ui = 0;
      for (int q = 0; q < nTaps; q++) {
        int lag = q - lPre, src = r - lag;
        double vr = hr[row * nTaps + q], vi = hi_[row * nTaps + q];
        if (src >= 0 && src < nUw) { ur += vr * uw.re[src] - vi * uw.im[src]; ui += vr * uw.im[src] + vi * uw.re[src]; }
        else if (src >= nUw && src < nUw + nData) { H.re[row * nData + src - nUw] += vr; H.im[row * nData + src - nUw] += vi; }
        else if (src >= nUw + nData && src < nUw + nData + nUw) {
          int s2 = src - nUw - nData; ur += vr * uw.re[s2] - vi * uw.im[s2]; ui += vr * uw.im[s2] + vi * uw.re[s2];
        }
      }
      yc.re[row] = rx.re[base + r] - ur; yc.im[row] = rx.im[base + r] - ui;
    }
    out[k].H = H; out[k].yc = yc;
  }
  return out;
}

/* TV-MMSE pass 0 for one block */
static void tv_pass0(OhfArena *a, const TvBlk *blk, double noise, int nData, double *xr, double *xi, double *v) {
  CM H = blk->H;
  CM A = gram(a, H, noise), Hh = herm(a, H);
  OhfCx rhs = mul_vec(a, Hh, blk->yc.re, blk->yc.im);
  CM B = cm(a, nData, nData + 1);
  for (int i = 0; i < nData; i++) { B.re[i * (nData + 1) + i] = 1; B.re[i * (nData + 1) + nData] = rhs.re[i]; B.im[i * (nData + 1) + nData] = rhs.im[i]; }
  CM X = csolve(a, A, B);
  for (int i = 0; i < nData; i++) {
    double d = dmax(X.re[i * (nData + 1) + i], 1e-12), bias = clip(1 - noise * d, 1e-6, 1 - 1e-9);
    xr[i] = X.re[i * (nData + 1) + nData] / bias; xi[i] = X.im[i * (nData + 1) + nData] / bias;
    v[i] = dmax((1 - bias) / bias, 1e-6);
  }
}
/* Wang-Poor soft-IC TV-MMSE pass for one block */
static void tv_pass_ic(OhfArena *a, const TvBlk *blk, double noise, int nData, const double *smr, const double *smi,
                       const double *sv, double *xr, double *xi, double *ov) {
  CM H = blk->H;
  int nY = H.r;
  double *v = OA_NEW(a, double, nData);
  for (int i = 0; i < nData; i++) v[i] = dmax(sv[i], 1e-5);
  OhfCx hs = mul_vec(a, H, smr, smi);
  CM Cy = cm(a, nY, nY);
  for (int p = 0; p < nY; p++) for (int b = p; b < nY; b++) {
    double sr = 0, si = 0;
    for (int k = 0; k < nData; k++) {
      double ar = H.re[p * nData + k], ai = H.im[p * nData + k], br = H.re[b * nData + k], bi = -H.im[b * nData + k];
      sr += v[k] * (ar * br - ai * bi); si += v[k] * (ar * bi + ai * br);
    }
    Cy.re[p * nY + b] = sr; Cy.im[p * nY + b] = si; Cy.re[b * nY + p] = sr; Cy.im[b * nY + p] = -si;
  }
  for (int p = 0; p < nY; p++) Cy.re[p * nY + p] += noise;
  CM B = cm(a, nY, nData + 1);
  for (int p = 0; p < nY; p++) {
    for (int k = 0; k < nData; k++) { B.re[p * (nData + 1) + k] = H.re[p * nData + k]; B.im[p * (nData + 1) + k] = H.im[p * nData + k]; }
    B.re[p * (nData + 1) + nData] = blk->yc.re[p] - hs.re[p]; B.im[p * (nData + 1) + nData] = blk->yc.im[p] - hs.im[p];
  }
  CM X = csolve(a, Cy, B);
  for (int k = 0; k < nData; k++) {
    double beta = 0, nr = 0, ni = 0;
    for (int p = 0; p < nY; p++) {
      double hr = H.re[p * nData + k], hi = -H.im[p * nData + k];
      double cr = X.re[p * (nData + 1) + k], ci = X.im[p * (nData + 1) + k];
      beta += hr * cr - hi * ci;
      double rr = X.re[p * (nData + 1) + nData], ri = X.im[p * (nData + 1) + nData];
      nr += hr * rr - hi * ri; ni += hr * ri + hi * rr;
    }
    beta = dmax(beta, 1e-6);
    xr[k] = smr[k] + nr / beta; xi[k] = smi[k] + ni / beta;
    ov[k] = dmax(1 / beta - v[k], 1e-5);
  }
}

typedef struct { OhfCx m; double *v; } SoftF;

/* FFT-FDE pass over all blocks; soft = NULL for pass 0 */
static void fde_pass(OhfArena *a, OhfCx rx, const UwEst *est, int nBlocks, int nData, int nUw, const SoftF *soft,
                     OhfCx eq, double *ev) {
  int nBlock = nData + nUw;
  double noise = est->noise;
  OhfCx W = ohf_cx(a, nBlock), X = ohf_cx(a, nBlock), R = ohf_cx(a, nBlock);
  for (int k = 0; k < nBlocks; k++) {
    OhfCx Y = ohf_fft(a, ohf_cx_view(rx, nUw + k * nBlock, nUw + (k + 1) * nBlock), false);
    OhfCx H = est->Hb[k];
    double alpha = 0, vbar = 1;
    if (soft) {
      double s = 0; for (int i = 0; i < nBlock; i++) s += soft->v[k * nBlock + i];
      vbar = dmax(s / nBlock, 1e-4);
    }
    for (int i = 0; i < nBlock; i++) {
      double a2 = H.re[i] * H.re[i] + H.im[i] * H.im[i], d = (soft ? vbar * a2 : a2) + noise;
      W.re[i] = H.re[i] / d; W.im[i] = -H.im[i] / d;
      alpha += W.re[i] * H.re[i] - W.im[i] * H.im[i];
    }
    alpha = dmax(alpha / nBlock, 1e-6);
    OhfCx Rr = Y;
    if (soft) {
      OhfCx S = ohf_fft(a, ohf_cx_view(soft->m, k * nBlock, (k + 1) * nBlock), false);
      for (int i = 0; i < nBlock; i++) {
        R.re[i] = Y.re[i] - (H.re[i] * S.re[i] - H.im[i] * S.im[i]);
        R.im[i] = Y.im[i] - (H.re[i] * S.im[i] + H.im[i] * S.re[i]);
      }
      Rr = R;
    }
    for (int i = 0; i < nBlock; i++) { X.re[i] = W.re[i] * Rr.re[i] - W.im[i] * Rr.im[i]; X.im[i] = W.re[i] * Rr.im[i] + W.im[i] * Rr.re[i]; }
    OhfCx x = ohf_fft(a, X, true);
    double pv = soft ? dmax(1 / alpha - vbar, 1e-5) : dmax((1 - alpha) / alpha, 1e-6);
    for (int i = 0; i < nData; i++) {
      double r = x.re[i] / alpha, im = x.im[i] / alpha;
      if (soft) { r += soft->m.re[k * nBlock + i]; im += soft->m.im[k * nBlock + i]; }
      eq.re[k * nData + i] = r; eq.im[k * nData + i] = im; ev[k * nData + i] = pv;
    }
  }
}

static double evm_db(OhfCx eq, const OhfConst *cst) {
  int n = eq.n;
  if (!n) return 0;
  double e = 0;
  for (int s = 0; s < n; s++) {
    double yr = eq.re[s], yi = eq.im[s];
    if (cst->pi2 && (s & 1)) { double t = yr; yr = yi; yi = -t; }
    double best = INFINITY;
    for (int k = 0; k < cst->order; k++) { double dr = yr - cst->re[k], di = yi - cst->im[k], d = dr * dr + di * di; if (d < best) best = d; }
    e += best;
  }
  return 10 * log10(dmax(e / n, 1e-12));
}

typedef struct { double *llrs; OhfCx eq; double noise, snrDb, evmDb; const OhfCx *Hb; } EqLlr;

/* equalize_blocks_to_llrs (1 pass); cir = a channel estimated elsewhere (the preamble's,
 * equalize_blocks_to_llrs_with_cir), NULL = the UWs' */
static EqLlr equalize_to_llrs(OhfArena *a, OhfCx rx, int nBlocks, int nData, int nUw, int lPre, int lPost,
                              const char *constName, double llrClip, const UwEst *cir) {
  const OhfConst *cst = ohf_const(constName);
  UwEst est = cir ? *cir : estimate_uw_cirs(a, rx, nBlocks, nData, nUw, lPre, lPost);
  bool useTv = nData <= 48 || (est.coh <= 0.96 && est.snrDb >= 6);
  OhfCx eq = ohf_cx(a, nBlocks * nData);
  double *ev = OA_NEW(a, double, nBlocks * nData);
  if (useTv) {
    TvBlk *blks = build_tv_blocks(a, rx, &est, nBlocks, nData, nUw, lPre, lPost);
    for (int k = 0; k < nBlocks; k++) tv_pass0(a, &blks[k], est.noise, nData, eq.re + k * nData, eq.im + k * nData, ev + k * nData);
  } else fde_pass(a, rx, &est, nBlocks, nData, nUw, NULL, eq, ev);
  EqLlr r;
  r.llrs = OA_NEW(a, double, nBlocks * nData * cst->bps);
  ohf_demap_llr(eq, 0, ev, cst, 0, llrClip, r.llrs);
  r.eq = eq; r.noise = est.noise; r.snrDb = est.snrDb; r.evmDb = evm_db(eq, cst); r.Hb = est.Hb;
  return r;
}

typedef struct { uint8_t *bits; OhfCx eq; bool allConv; double snrDb, evmDb; const OhfCx *Hb; } EqDec;

/* _equalize_and_decode_blocks: Turbo TV-MMSE / FDE + QC-LDPC (cir as equalize_to_llrs) */
static EqDec equalize_and_decode(OhfArena *a, OhfCx rx, int nBlocks, int nData, int nUw, int lPre, int lPost,
                                 const char *constName, const char *codeRate, int nCw, int tag, int turboPasses,
                                 double llrClip, int maxIter, const UwEst *cir) {
  int nBlock = nData + nUw;
  const OhfConst *cst = ohf_const(constName);
  const OhfLdpc *ldpc = ohf_ldpc(codeRate);
  UwEst est = cir ? *cir : estimate_uw_cirs(a, rx, nBlocks, nData, nUw, lPre, lPost);
  int total = nCw * ldpc->N;
  const OhfIlv *il = ohf_interleaver(total, tag);
  int m = cst->bps, slotBits = nBlocks * nData * m;
  bool useTv = nData <= 48 || (est.coh <= 0.96 && est.snrDb >= 6);
  int iters = imax(25, maxIter ? maxIter : 15);
  OhfCx eq = ohf_cx(a, nBlocks * nData);
  double *ev = OA_NEW(a, double, nBlocks * nData);
  uint8_t *info = OA_NEW(a, uint8_t, nCw * ldpc->K);
  bool *conv = OA_NEW(a, bool, nCw);
  TvBlk *blks = useTv ? build_tv_blocks(a, rx, &est, nBlocks, nData, nUw, lPre, lPost) : NULL;
  OhfCx softTvM = { 0 }; double *softTvV = NULL;
  SoftF softF = { { 0 }, NULL };
  bool haveSoftF = false;
  int passes = imax(1, turboPasses);
  double *llrAll = OA_NEW(a, double, slotBits), *ext = OA_NEW(a, double, total), *l = OA_NEW(a, double, ldpc->N);
  uint8_t *coded = OA_NEW(a, uint8_t, ldpc->N);
  double *extc = OA_NEW(a, double, ldpc->N);
  for (int p = 0; p < passes; p++) {
    if (useTv) {
      for (int k = 0; k < nBlocks; k++) {
        if (p == 0) tv_pass0(a, &blks[k], est.noise, nData, eq.re + k * nData, eq.im + k * nData, ev + k * nData);
        else tv_pass_ic(a, &blks[k], est.noise, nData, softTvM.re + k * nData, softTvM.im + k * nData, softTvV + k * nData,
                        eq.re + k * nData, eq.im + k * nData, ev + k * nData);
      }
    } else fde_pass(a, rx, &est, nBlocks, nData, nUw, (p == 0 || !haveSoftF) ? NULL : &softF, eq, ev);
    ohf_demap_llr(eq, 0, ev, cst, 0, llrClip, llrAll);
    bool all = true;
    for (int c = 0; c < nCw; c++) {
      for (int i = 0; i < ldpc->N; i++) l[i] = llrAll[il->inv[c * ldpc->N + i]];
      conv[c] = ohf_ldpc_decode(ldpc, l, iters, 0.75, llrClip, coded, extc);
      memcpy(info + c * ldpc->K, coded, ldpc->K);
      memcpy(ext + c * ldpc->N, extc, sizeof(double) * ldpc->N);
      if (!conv[c]) all = false;
    }
    if (all || p == passes - 1) break;
    double *extFull = OA_NEW(a, double, slotBits);
    for (int i = 0; i < total; i++) extFull[i] = 0.85 * ext[il->perm[i]];
    int nsym = slotBits / m;
    OhfCx ssm = ohf_cx(a, nsym);
    double *ssv = OA_NEW(a, double, nsym);
    ohf_soft_symbols(extFull, slotBits, cst, 0, ssm, ssv);
    if (useTv) { softTvM = ssm; softTvV = ssv; }
    else {
      OhfCx sm = ohf_cx(a, nBlocks * nBlock);
      double *sv = OA_NEW(a, double, nBlocks * nBlock);
      OhfCx uw = ohf_zadoff_chu(nUw, OHF_ZC_ROOT);
      for (int k = 0; k < nBlocks; k++) {
        for (int i = 0; i < nData; i++) { sm.re[k * nBlock + i] = ssm.re[k * nData + i]; sm.im[k * nBlock + i] = ssm.im[k * nData + i]; sv[k * nBlock + i] = ssv[k * nData + i]; }
        for (int i = 0; i < nUw; i++) { sm.re[k * nBlock + nData + i] = uw.re[i]; sm.im[k * nBlock + nData + i] = uw.im[i]; }
      }
      softF.m = sm; softF.v = sv; haveSoftF = true;
    }
  }
  EqDec r;
  r.bits = info; r.eq = eq; r.snrDb = est.snrDb; r.evmDb = evm_db(eq, cst); r.Hb = est.Hb;
  r.allConv = true;
  for (int c = 0; c < nCw; c++) if (!conv[c]) r.allConv = false;
  return r;
}

/* summarize_h_profile_db (16 bins, fftshifted, the median taken out, 0.1 dB as Rust rounds)
 * → has_both_edges: both ends of the passband 3 dB or more down — a sharp SSB filter's
 * edges, where the preamble's longer CIR may help */
static bool h_both_edges(const OhfCx *Hb, int nBlocks, int nBlock) {
  if (!Hb || nBlocks <= 0 || nBlock <= 0) return false;
  double pwr[1024];
  if (nBlock > 1024) return false;
  for (int f = 0; f < nBlock; f++) pwr[f] = 0;
  const double inv = 1.0 / nBlocks;
  for (int k = 0; k < nBlocks; k++)
    for (int f = 0; f < nBlock; f++) pwr[f] += (Hb[k].re[f] * Hb[k].re[f] + Hb[k].im[f] * Hb[k].im[f]) * inv;
  const int half = nBlock / 2, nb = imin(16, nBlock);
  double db[16], sh[1024];
  for (int f = 0; f < nBlock; f++) sh[f] = pwr[(f + half) % nBlock];
  for (int b = 0; b < nb; b++) {
    int lo = (b * nBlock) / nb, hi = imin(nBlock, imax(lo + 1, ((b + 1) * nBlock) / nb));
    double m = 0;
    for (int f = lo; f < hi; f++) m += sh[f];
    db[b] = 10 * log10(dmax(m / (hi - lo), 1e-12));
  }
  const double med = median(db, nb);
  if (nb < 4) return false;
  const double p0 = round((db[0] - med) * 10) / 10, p1 = round((db[nb - 1] - med) * 10) / 10;
  return -p0 >= 3.0 && -p1 >= 3.0;
}

/* estimate_preamble_wide_cir (v0.6.1, equalizer.rs): a 25-tap (−8..+16 symbols) wide CIR from the
 * 256-symbol known preamble, Empirical-Bayes per tap, with a smoothed complex gain a UW (g_k) for the
 * AGC's settling and a slow phase wander — rescues a sharp ~2.4 kHz SSB filter or a long echo that
 * rings past the UW's 15 taps. Wide only (nData > 48); false = degenerate, or the UW gains' coherence
 * under 0.95 (a fading channel stays on the UWs). The estimate is for the FDE (coh 0.99). */
static bool estimate_preamble_wide_cir(OhfArena *a, OhfCx pre_rx, OhfCx pay, int nBlocks, int nData, int nUw,
                                       int lPreUw, int lPostUw, UwEst *out) {
  OhfCx pre = ohf_preamble(false);
  if (pre_rx.n < pre.n || nData <= 48 || nBlocks == 0) return false;
  const int nBlock = nData + nUw;
  if (pay.n < nUw + nBlocks * nBlock) return false;
  const int lPre = 8, lPost = 16, nTaps = lPre + lPost + 1;
  const int rowLo = lPost, rowHi = pre.n - lPre;
  if (rowHi <= rowLo + nTaps) return false;
  const int nObs = rowHi - rowLo;
  CM A = cm(a, nObs, nTaps);
  for (int r = 0; r < nObs; r++) for (int t = 0; t < nTaps; t++) {
    int src = rowLo + r - (t - lPre);
    A.re[r * nTaps + t] = pre.re[src]; A.im[r * nTaps + t] = pre.im[src];
  }
  CM Ah = herm(a, A), G0 = gram(a, A, 0), Gls = gram(a, A, 1e-4);
  OhfCx ahy = mul_vec(a, Ah, pre_rx.re + rowLo, pre_rx.im + rowLo);
  CM rhs = cm(a, nTaps, 1);
  memcpy(rhs.re, ahy.re, sizeof(double) * nTaps); memcpy(rhs.im, ahy.im, sizeof(double) * nTaps);
  CM hls = csolve(a, Gls, rhs);
  OhfCx pred = mul_vec(a, A, hls.re, hls.im);
  double res2 = 0, sigP = 0;
  for (int i = 0; i < nObs; i++) {
    double dr = pre_rx.re[rowLo + i] - pred.re[i], di = pre_rx.im[rowLo + i] - pred.im[i];
    res2 += dr * dr + di * di;
  }
  for (int t = 0; t < nTaps; t++) sigP += hls.re[t] * hls.re[t] + hls.im[t] * hls.im[t];
  if (!isfinite(sigP) || sigP <= 1e-18) return false;
  const double nvPre = dmax(dmax(res2 / imax(nObs - nTaps, 1), sigP * 1e-6), 1e-18);
  CM I = cm(a, nTaps, nTaps);
  for (int t = 0; t < nTaps; t++) I.re[t * nTaps + t] = 1;
  CM Ginv = csolve(a, Gls, I), Geb = cm(a, nTaps, nTaps);
  memcpy(Geb.re, G0.re, sizeof(double) * nTaps * nTaps); memcpy(Geb.im, G0.im, sizeof(double) * nTaps * nTaps);
  const double tapFloor = dmax(sigP * 1e-4, 1e-18);
  for (int t = 0; t < nTaps; t++) {
    double ng = dmax(Ginv.re[t * nTaps + t], 0);
    double prior = dmax(hls.re[t] * hls.re[t] + hls.im[t] * hls.im[t] - nvPre * ng, tapFloor);
    Geb.re[t * nTaps + t] += clip(nvPre / prior, 1e-4, 50.0);
  }
  CM hp = csolve(a, Geb, rhs);
  /* the UW as this CIR delivers it: g_k on [14, 29), the residual on the ISI-free [16, 24) */
  OhfCx uw = ohf_zadoff_chu(nUw, OHF_ZC_ROOT), uh = ohf_cx(a, nUw);
  for (int i = 0; i < nUw; i++) for (int t = 0; t < nTaps; t++) {
    int j = i - (t - lPre);
    if (j < 0 || j >= nUw) continue;
    uh.re[i] += hp.re[t] * uw.re[j] - hp.im[t] * uw.im[j]; uh.im[i] += hp.re[t] * uw.im[j] + hp.im[t] * uw.re[j];
  }
  const int i0 = imin(14, nUw), i1 = imin(29, nUw), r0 = imin(lPost, nUw), r1 = imax(0, nUw - lPre);
  if (i1 <= i0 + 4 || r1 <= r0 + 4) return false;
  double den = 0;
  for (int i = i0; i < i1; i++) den += uh.re[i] * uh.re[i] + uh.im[i] * uh.im[i];
  if (!isfinite(den) || den <= 1e-18) return false;
  double *gr = OA_NEW(a, double, nBlocks + 1), *gi = OA_NEW(a, double, nBlocks + 1), *ur2 = OA_NEW(a, double, nBlocks + 1);
  for (int k = 0; k <= nBlocks; k++) {
    const int off = k * nBlock;
    double nr = 0, ni = 0;
    for (int i = i0; i < i1; i++) {
      double yr = pay.re[off + i], yi = pay.im[off + i];
      nr += uh.re[i] * yr + uh.im[i] * yi; ni += uh.re[i] * yi - uh.im[i] * yr;
    }
    gr[k] = nr / den; gi[k] = ni / den;
    double e = 0;
    for (int i = r0; i < r1; i++) {
      double er = pay.re[off + i] - (gr[k] * uh.re[i] - gi[k] * uh.im[i]), ei = pay.im[off + i] - (gr[k] * uh.im[i] + gi[k] * uh.re[i]);
      e += er * er + ei * ei;
    }
    ur2[k] = e / (r1 - r0);
  }
  double gcoh = 1;
  {
    double nr = 0, dn = 0;
    for (int k = 0; k < nBlocks; k++) {
      nr += gr[k] * gr[k + 1] + gi[k] * gi[k + 1];
      dn += hypot(gr[k], gi[k]) * hypot(gr[k + 1], gi[k + 1]);
    }
    gcoh = dmax(0, nr / dmax(dn, 1e-12));
    if (gcoh < 0.95) return false;
  }
  double mg2 = 0;
  for (int k = 0; k <= nBlocks; k++) mg2 += gr[k] * gr[k] + gi[k] * gi[k];
  mg2 /= nBlocks + 1;
  if (!isfinite(mg2) || mg2 <= 1e-18) return false;
  const double nvUw = dmax(dmax(median(ur2, nBlocks + 1), nvPre * mg2 * 0.25), 1e-18);
  OhfCx circ = ohf_cx(a, nBlock);
  for (int t = 0; t < nTaps; t++) {
    int idx = (((t - lPre) % nBlock) + nBlock) % nBlock;
    circ.re[idx] = hp.re[t]; circ.im[idx] = hp.im[t];
  }
  OhfCx h1 = ohf_fft(a, circ, false);
  UwEst e;
  memset(&e, 0, sizeof e);
  e.m = uw_model(nUw, lPreUw, lPostUw);
  e.nH = nBlocks + 1;
  e.hUws = OA_NEW(a, OhfCx, nBlocks + 1);
  for (int k = 0; k <= nBlocks; k++) e.hUws[k] = ohf_cx(a, e.m->nTaps);      /* unused: coh 0.99 → the FDE */
  e.Hb = OA_NEW(a, OhfCx, nBlocks);
  for (int k = 0; k < nBlocks; k++) {
    double ar, ai;
    if (gcoh >= 0.995) {
      int lo = imax(0, k - 4), hi = imin(nBlocks + 1, k + 6);
      ar = ai = 0;
      for (int j = lo; j < hi; j++) { ar += gr[j]; ai += gi[j]; }
      ar /= hi - lo; ai /= hi - lo;
    } else { ar = 0.5 * (gr[k] + gr[k + 1]); ai = 0.5 * (gi[k] + gi[k + 1]); }
    OhfCx H = ohf_cx(a, nBlock);
    for (int f = 0; f < nBlock; f++) { H.re[f] = h1.re[f] * ar - h1.im[f] * ai; H.im[f] = h1.re[f] * ai + h1.im[f] * ar; }
    e.Hb[k] = H;
  }
  double hp2 = 0;
  for (int t = 0; t < nTaps; t++) hp2 += hp.re[t] * hp.re[t] + hp.im[t] * hp.im[t];
  e.noise = nvUw;
  e.snrDb = 10 * log10(dmax(hp2 * mg2, 1e-18) / nvUw);
  e.coh = 0.99;
  *out = e;
  return true;
}

/* ── channel metrics + hum ─────────────────────────────────────────────── */
static void channel_metrics(OhfArena *a, OhfCx rx, int nBlocks, int nData, int nUw, int lPre, int lPost, int baud,
                            double *tauMs, double *cohOut) {
  int nBlock = nData + nUw;
  *tauMs = 0; *cohOut = 0;
  if (nBlocks < 1 || rx.n < nUw + nBlocks * nBlock) return;
  UwModel *m = uw_model(nUw, lPre, lPost);
  CM pls = uw_pinv(a, m, 1e-4);
  OhfCx *hs = OA_NEW(a, OhfCx, nBlocks + 1);
  double *res = OA_NEW(a, double, nBlocks + 1);
  for (int k = 0; k <= nBlocks; k++) {
    OhfCx y = uw_obs(rx, k, nBlock, m), h = mul_vec(a, pls, y.re, y.im);
    hs[k] = h; res[k] = resid_power(a, m, y, h) / imax(m->nObs - m->nTaps, 1);
  }
  double noise = dmax(median(res, nBlocks + 1), 1e-8);
  double *pdp = OA_NEW(a, double, m->nTaps);
  for (int k = 0; k <= nBlocks; k++) for (int t = 0; t < m->nTaps; t++) pdp[t] += (hs[k].re[t] * hs[k].re[t] + hs[k].im[t] * hs[k].im[t]) / (nBlocks + 1);
  double pmax = 0;
  int argmax = 0;
  for (int t = 0; t < m->nTaps; t++) if (pdp[t] > pmax) { pmax = pdp[t]; argmax = t; }
  double th = dmax(0.05 * pmax, 3 * noise / imax(m->nObs, 1));
  /* v0.5: adjacent-UW coherence over the active taps, debiased by the LS noise (ohf-phy::equalizer) */
  int *active = OA_NEW(a, int, m->nTaps), na = 0;
  for (int t = 0; t < m->nTaps; t++) if (pdp[t] >= th) active[na++] = t;
  if (!na && m->nTaps > 0) active[na++] = argmax;
  double coh = 1;
  if (nBlocks >= 2) {
    double nr = 0, ni = 0, pt = 0;
    for (int k = 0; k < nBlocks; k++) {
      const OhfCx A = hs[k], B = hs[k + 1];
      for (int q = 0; q < na; q++) {
        int t = active[q];
        nr += A.re[t] * B.re[t] + A.im[t] * B.im[t]; ni += A.re[t] * B.im[t] - A.im[t] * B.re[t];
        pt += A.re[t] * A.re[t] + A.im[t] * A.im[t] + B.re[t] * B.re[t] + B.im[t] * B.im[t];
      }
    }
    (void)ni;
    double numMean = dmax(0, nr) / nBlocks, pTot = 0.5 * pt / nBlocks, tr = 0;   /* v0.6.1: Re, max 0 */
    for (int q = 0; q < na; q++) for (int j = 0; j < pls.c; j++) { int i = active[q] * pls.c + j; tr += pls.re[i] * pls.re[i] + pls.im[i] * pls.im[i]; }
    coh = clip(numMean / dmax(dmax(pTot - noise * tr, 0.15 * pTot), 1e-12), 0, 1);
  }
  double ps = 0, mu = 0;
  for (int t = 0; t < m->nTaps; t++) if (pdp[t] >= th) { ps += pdp[t]; mu += pdp[t] * ((double)(t - lPre) / baud * 1000); }
  *cohOut = coh;
  if (ps <= 1e-12) return;
  mu /= ps;
  double vr = 0;
  for (int t = 0; t < m->nTaps; t++) if (pdp[t] >= th) { double d = (double)(t - lPre) / baud * 1000 - mu; vr += pdp[t] * d * d; }
  *tauMs = sqrt(dmax(vr / ps, 0));
}

/* least squares via normal equations */
static OhfCx lstsq(OhfArena *a, const OhfCx *cols, int n, OhfCx y) {
  int N = y.n;
  CM A = cm(a, n, n), b = cm(a, n, 1);
  for (int i = 0; i < n; i++) {
    for (int j = 0; j < n; j++) {
      double sr = 0, si = 0;
      for (int k = 0; k < N; k++) { double ar = cols[i].re[k], ai = -cols[i].im[k], br = cols[j].re[k], bi = cols[j].im[k]; sr += ar * br - ai * bi; si += ar * bi + ai * br; }
      A.re[i * n + j] = sr; A.im[i * n + j] = si;
    }
    double sr = 0, si = 0;
    for (int k = 0; k < N; k++) { double ar = cols[i].re[k], ai = -cols[i].im[k]; sr += ar * y.re[k] - ai * y.im[k]; si += ar * y.im[k] + ai * y.re[k]; }
    b.re[i] = sr; b.im[i] = si;
    A.re[i * n + i] += 1e-12;
  }
  CM x = csolve(a, A, b);
  OhfCx r = { x.re, x.im, n };
  return r;
}

/* _cancel_uw_mains_hum */
static OhfCx cancel_hum(OhfArena *a, OhfCx rx, int nBlocks, int nData, int nUw, int lPre, int lPost, int baud,
                        double *f0Out, double *gainOut) {
  int nBlock = nData + nUw;
  *f0Out = 0; *gainOut = 0;
  if (nBlocks < 4 || rx.n < nUw + nBlocks * nBlock) return rx;
  UwModel *m = uw_model(nUw, lPre, lPost);
  CM pls = uw_pinv(a, m, 1e-4);
  int nObs = m->nObs, K = nBlocks + 1, N = K * nObs;
  OhfCx *hs = OA_NEW(a, OhfCx, K);
  OhfCx y = ohf_cx(a, N);
  double *t = OA_NEW(a, double, N);
  for (int k = 0; k < K; k++) {
    OhfCx o = uw_obs(rx, k, nBlock, m);
    hs[k] = mul_vec(a, pls, o.re, o.im);
    for (int i = 0; i < nObs; i++) { y.re[k * nObs + i] = o.re[i]; y.im[k * nObs + i] = o.im[i]; t[k * nObs + i] = (double)(k * nBlock + m->nStart + i) / baud; }
  }
  if (coherence(hs, K) < 0.94) return rx;
  OhfCx hMean = ohf_cx(a, m->nTaps);
  for (int k = 0; k < K; k++) for (int q = 0; q < m->nTaps; q++) { hMean.re[q] += hs[k].re[q] / K; hMean.im[q] += hs[k].im[q] / K; }
#define TILE(h, o) do { OhfCx u_ = mul_vec(a, m->U, (h).re, (h).im); o = ohf_cx(a, N); \
    for (int k_ = 0; k_ < K; k_++) { memcpy(o.re + k_ * nObs, u_.re, sizeof(double) * nObs); memcpy(o.im + k_ * nObs, u_.im, sizeof(double) * nObs); } } while (0)
  OhfCx yhat;
  TILE(hMean, yhat);
  OhfCx r0 = ohf_cx(a, N);
  double yn = 0;
  for (int i = 0; i < N; i++) { r0.re[i] = y.re[i] - yhat.re[i]; r0.im[i] = y.im[i] - yhat.im[i]; yn += yhat.re[i] * yhat.re[i] + yhat.im[i] * yhat.im[i]; }
  yn = dmax(yn, 1e-12);
  double bestF = 60, bestS = -1;
  static const double fns[2] = { 60, 50 };
  for (int fi = 0; fi < 2; fi++) {
    double fn = fns[fi];
    if (2 * (fn + 0.4) >= 0.45 * baud) continue;
    for (int s = 0; s < 33; s++) {
      double f0 = fn - 0.4 + 0.8 * s / 32;
      double pr = 0, pi = 0, mr = 0, mi = 0;
      for (int i = 0; i < N; i++) {
        double an = TWO_PI * 2 * f0 * t[i], c = cos(an), sn = sin(an);
        double epr = yhat.re[i] * c - yhat.im[i] * sn, epi = yhat.re[i] * sn + yhat.im[i] * c;
        double emr = yhat.re[i] * c + yhat.im[i] * sn, emi = -yhat.re[i] * sn + yhat.im[i] * c;
        pr += epr * r0.re[i] + epi * r0.im[i]; pi += epr * r0.im[i] - epi * r0.re[i];
        mr += emr * r0.re[i] + emi * r0.im[i]; mi += emr * r0.im[i] - emi * r0.re[i];
      }
      double sc = (pr * pr + pi * pi + mr * mr + mi * mi) / yn;
      if (sc > bestS) { bestS = sc; bestF = f0; }
    }
  }
  if (bestS < 0) return rx;
  double harm[8]; int nH = 0;
  static const int hk[8] = { -4, -3, -2, -1, 1, 2, 3, 4 };
  for (int i = 0; i < 8; i++) { double f = hk[i] * bestF; if (fabs(f) < 0.45 * baud) harm[nH++] = f; }
  if (!nH || N < 4 * (m->nTaps + nH)) return rx;
  OhfCx g = ohf_cx(a, N);
  for (int i = 0; i < N; i++) g.re[i] = 1;
  OhfCx c = ohf_cx(a, nH);
  OhfCx *cols = OA_NEW(a, OhfCx, nH);
  for (int it = 0; it < 3; it++) {
    OhfCx avg = ohf_cx(a, nObs);
    for (int i = 0; i < N; i++) {
      double d = g.re[i] * g.re[i] + g.im[i] * g.im[i];
      double qr = (y.re[i] * g.re[i] + y.im[i] * g.im[i]) / d, qi = (y.im[i] * g.re[i] - y.re[i] * g.im[i]) / d;
      avg.re[i % nObs] += qr / K; avg.im[i % nObs] += qi / K;
    }
    OhfCx hm = mul_vec(a, pls, avg.re, avg.im);
    TILE(hm, yhat);
    OhfCx rn = ohf_cx(a, N);
    for (int i = 0; i < N; i++) { rn.re[i] = y.re[i] - yhat.re[i]; rn.im[i] = y.im[i] - yhat.im[i]; }
    for (int h = 0; h < nH; h++) {
      OhfCx col = ohf_cx(a, N);
      for (int i = 0; i < N; i++) { double an = TWO_PI * harm[h] * t[i], cc = cos(an), ss = sin(an); col.re[i] = yhat.re[i] * cc - yhat.im[i] * ss; col.im[i] = yhat.re[i] * ss + yhat.im[i] * cc; }
      cols[h] = col;
    }
    c = lstsq(a, cols, nH, rn);
    g = ohf_cx(a, N);
    for (int i = 0; i < N; i++) g.re[i] = 1;
    for (int h = 0; h < nH; h++) for (int i = 0; i < N; i++) { double an = TWO_PI * harm[h] * t[i], cc = cos(an), ss = sin(an); g.re[i] += c.re[h] * cc - c.im[h] * ss; g.im[i] += c.re[h] * ss + c.im[h] * cc; }
  }
#undef TILE
  double pb = 0, pa = 0, maxMod = 0;
  for (int i = 0; i < N; i++) {
    pb += r0.re[i] * r0.re[i] + r0.im[i] * r0.im[i];
    double er = y.re[i] - (g.re[i] * yhat.re[i] - g.im[i] * yhat.im[i]), ei = y.im[i] - (g.re[i] * yhat.im[i] + g.im[i] * yhat.re[i]);
    pa += er * er + ei * ei;
    maxMod = dmax(maxMod, hypot(g.re[i] - 1, g.im[i]));
  }
  double f = ((pb - pa) / nH) / dmax(pa / imax(N - m->nTaps - nH, 1), 1e-12);
  double gainDb = 10 * log10(dmax(pb, 1e-12) / dmax(pa, 1e-12));
  if (f < 8 || gainDb < 0.8 || maxMod > 0.35) return rx;
  OhfCx out = ohf_cx(a, rx.n);
  for (int i = 0; i < rx.n; i++) {
    double gr = 1, gi = 0, tt = (double)i / baud;
    for (int h = 0; h < nH; h++) { double an = TWO_PI * harm[h] * tt, cc = cos(an), ss = sin(an); gr += c.re[h] * cc - c.im[h] * ss; gi += c.re[h] * ss + c.im[h] * cc; }
    double d = gr * gr + gi * gi;
    out.re[i] = (rx.re[i] * gr + rx.im[i] * gi) / d; out.im[i] = (rx.im[i] * gr - rx.re[i] * gi) / d;
  }
  *f0Out = bestF; *gainOut = gainDb;
  return out;
}

/* ── QRN blanker (sim/open_hf_sim/blanker.py) ───────────────────────────── */
#define BLANKER_SIGMA 4.5
#define BLANKER_LLR_CLIP 20
#define BLANKER_KURT 2.5
static double blanker(OhfCx x, int a0, int b0) {
  int n = b0 - a0;
  if (n <= 0) return 0;
  double m2 = 0, m4 = 0;
  for (int i = a0; i < b0; i++) { double p = x.re[i] * x.re[i] + x.im[i] * x.im[i]; m2 += p; m4 += p * p; }
  m2 /= n; m4 /= n;
  if (m2 <= 1e-18 || (m4 / (m2 * m2)) - 2 < BLANKER_KURT) return 0;
  double *mags = malloc(sizeof(double) * n);
  if (!mags) abort();
  for (int i = 0; i < n; i++) mags[i] = hypot(x.re[a0 + i], x.im[a0 + i]);
  double th = BLANKER_SIGMA * dmax(median(mags, n) / 0.8325546111576977, 1e-12);
  int cnt = 0;
  for (int i = 0; i < n; i++) if (mags[i] > th) { double s = th / mags[i]; x.re[a0 + i] *= s; x.im[a0 + i] *= s; cnt++; }
  free(mags);
  return (double)cnt / n;
}

/* ── preamble acquisition (sync.acquire_preamble) ───────────────────────── */
typedef struct { OhfCx p; double e; } Pre2x;
static Pre2x pre2x_cache[2];
static bool pre2x_ok[2];
static Pre2x preamble2x(bool narrow) {
  pthread_mutex_lock(&dmu);
  int k = narrow ? 1 : 0;
  if (!pre2x_ok[k]) {
    OhfArena *a = ohf_arena_new();
    OhfCx sym = ohf_preamble(narrow), up = ohf_rrc_upsample(a, sym, 2, narrow ? 0.18 : 0.15, 12);
    int trim = 24, n = up.n - 2 * trim;
    OhfCx p = { malloc(sizeof(double) * n), malloc(sizeof(double) * n), n };
    if (!p.re || !p.im) abort();
    memcpy(p.re, up.re + trim, sizeof(double) * n); memcpy(p.im, up.im + trim, sizeof(double) * n);
    double e = 0; for (int i = 0; i < n; i++) e += p.re[i] * p.re[i] + p.im[i] * p.im[i];
    pre2x_cache[k].p = p; pre2x_cache[k].e = e; pre2x_ok[k] = true;
    ohf_arena_free(a);
  }
  Pre2x r = pre2x_cache[k];
  pthread_mutex_unlock(&dmu);
  return r;
}
typedef struct LpfSpec { struct LpfSpec *next; int n; fftw_complex *H; } LpfSpec;
typedef struct LpfNode { struct LpfNode *next; double cut, beta; int nTaps; double *h; double enbw; LpfSpec *spec; } LpfNode;
static LpfNode *lpf_list;
static const LpfNode *decim_lpf(double cut, int nTaps, double beta) {
  pthread_mutex_lock(&dmu);
  for (LpfNode *l = lpf_list; l; l = l->next)
    if (l->cut == cut && l->nTaps == nTaps && l->beta == beta) { pthread_mutex_unlock(&dmu); return l; }
  LpfNode *l = calloc(1, sizeof(LpfNode));
  if (!l) abort();
  l->cut = cut; l->nTaps = nTaps; l->beta = beta;
  l->h = calloc(nTaps, sizeof(double));
  ohf_kaiser_lpf(cut, nTaps, beta, l->h);
  double s2 = 0, s = 0; for (int i = 0; i < nTaps; i++) { s2 += l->h[i] * l->h[i]; s += l->h[i]; }
  l->enbw = s2 / dmax(s * s, 1e-18);
  l->next = lpf_list; lpf_list = l;
  pthread_mutex_unlock(&dmu);
  return l;
}

/* smallest n >= min that is a multiple of mult and 2^a 3^b 5^c (FFTW's
 * fast sizes; at 16-32 k they beat the power of two: 30720 157 µs, 32768
 * 245 µs, 15360 68 µs, 16384 108 µs) */
static int smooth_size(int min, int mult) {
  for (int n = ((min + mult - 1) / mult) * mult;; n += mult) {
    int m = n;
    while (m % 2 == 0) m /= 2;
    while (m % 3 == 0) m /= 3;
    while (m % 5 == 0) m /= 5;
    if (m == 1) return n;
  }
}

/* the filter's spectrum at FFT size n (forward, zero-padded) times
 * e^{j2π k half/n} — the 'same' convolution's centring — made once a size */
static const fftw_complex *lpf_spec(const LpfNode *l, int n) {
  LpfNode *m = (LpfNode *)l;
  pthread_mutex_lock(&fxmu);
  for (LpfSpec *q = m->spec; q; q = q->next) if (q->n == n) { pthread_mutex_unlock(&fxmu); return q->H; }
  pthread_mutex_unlock(&fxmu);
  fftw_complex *H = fx_alloc(n);
  for (int i = 0; i < n; i++) { H[i][0] = i < l->nTaps ? l->h[i] : 0; H[i][1] = 0; }
  fx_run(H, n, FFTW_FORWARD);
  int half = (l->nTaps - 1) >> 1;
  for (int k = 0; k < n; k++) {
    double an = TWO_PI * (double)(((long long)k * half) % n) / n, c = cos(an), sn = sin(an), hr = H[k][0], hi = H[k][1];
    H[k][0] = hr * c - hi * sn; H[k][1] = hr * sn + hi * c;
  }
  LpfSpec *q = calloc(1, sizeof(LpfSpec));
  if (!q) abort();
  q->n = n; q->H = H;
  pthread_mutex_lock(&fxmu);
  q->next = m->spec; m->spec = q;
  pthread_mutex_unlock(&fxmu);
  return H;
}

/* conv_same_real(x, lp->h, 1) at every decim-th sample, n2x of them, from X
 * = FFT_n(x zero-padded), n >= nx + taps - 1 and a multiple of decim — the
 * search's low-pass and 2x decimation. The decimated samples of an inverse
 * DFT are the inverse DFT of the spectrum folded n/decim wide: one small
 * transform. sb: x rotated by -sb bins first (x[m]·e^{-j2π sb m/n}, the
 * spectrum read sb bins up) — a narrow slot's carrier off the shared one. */
static OhfCx lpf_fold(OhfArena *a, const fftw_complex *X, int n, int sb, const LpfNode *lp, int decim, int n2x) {
  int K = n / decim;
  const fftw_complex *H = lpf_spec(lp, n);
  fftw_complex *Z = fx_alloc(K);
  memset(Z, 0, sizeof(fftw_complex) * (size_t)K);
  int sh = ((sb % n) + n) % n;
  for (int l = 0; l < decim; l++) {
    const fftw_complex *Hl = H + (size_t)l * K;
    int j = l * K + sh;
    if (j >= n) j -= n;
    for (int k0 = 0; k0 < K; k0++) {
      double xr = X[j][0], xi = X[j][1], hr = Hl[k0][0], hi = Hl[k0][1];
      Z[k0][0] += xr * hr - xi * hi; Z[k0][1] += xr * hi + xi * hr;
      if (++j == n) j = 0;
    }
  }
  fx_run(Z, K, FFTW_BACKWARD);
  double g = 1.0 / n;
  OhfCx out = ohf_cx(a, n2x);
  for (int i = 0; i < n2x; i++) { out.re[i] = Z[i][0] * g; out.im[i] = Z[i][1] * g; }
  fftw_free(Z);
  return out;
}

static OhfCx lpf_decimate(OhfArena *a, OhfCx x, const LpfNode *lp, int decim, int n2x) {
  int n = smooth_size(x.n + lp->nTaps - 1, decim);
  fftw_complex *X = fx_alloc(n);
  for (int i = 0; i < x.n; i++) { X[i][0] = x.re[i]; X[i][1] = x.im[i]; }
  for (int i = x.n; i < n; i++) { X[i][0] = 0; X[i][1] = 0; }
  fx_run(X, n, FFTW_FORWARD);
  OhfCx out = lpf_fold(a, X, n, 0, lp, decim, n2x);
  fftw_free(X);
  return out;
}

/* ── one scan tick's baseband window, its spectrum made once ───────────────
 * The narrow slots of a tick all search the same shared window, each rotated
 * to its own carrier: rotation + low-pass + decimation were 0.7 ms a slot a
 * scan (2026-12-16). At n = 30720 (a multiple of 384: the default slots'
 * offsets from 1500 Hz — -900 -350 0 +200 +750 — are whole bins of
 * 0.625 Hz) the window's one spectrum serves every slot: its rotation is a
 * shift of the spectrum, its filter and decimation a fold. A slot whose
 * offset is no whole bin takes the time path. */
#define NARROW_LP_TAPS 513
typedef struct {
  OhfCx bb;                             /* the window, centred on the shared carrier */
  int n;                                /* 0 = not made yet */
  fftw_complex *X;
  double inPwr;                         /* mean |bb|² */
} SpecWin;

static const fftw_complex *specwin_X(SpecWin *w) {
  if (!w->X) {
    int n = smooth_size(w->bb.n + NARROW_LP_TAPS - 1, 384);
    fftw_complex *X = fx_alloc(n);
    double p = 0;
    for (int i = 0; i < w->bb.n; i++) {
      X[i][0] = w->bb.re[i]; X[i][1] = w->bb.im[i];
      p += w->bb.re[i] * w->bb.re[i] + w->bb.im[i] * w->bb.im[i];
    }
    for (int i = w->bb.n; i < n; i++) { X[i][0] = 0; X[i][1] = 0; }
    fx_run(X, n, FFTW_FORWARD);
    w->X = X; w->n = n; w->inPwr = p / w->bb.n;
  }
  return w->X;
}
static void specwin_free(SpecWin *w) { if (w->X) fftw_free(w->X); w->X = NULL; w->n = 0; }
/* the spectrum's bins of a rotation by shiftHz, or INT_MIN when it is none */
static int specwin_bins(SpecWin *w, double shiftHz) {
  specwin_X(w);
  double sb = shiftHz * w->n / FS, r = round(sb);
  return fabs(sb - r) < 1e-6 ? (int)r : INT_MIN;
}

static void vdot(OhfCx a, int aOff, OhfCx b, int bOff, int n, double *outr, double *outi) {
  double sr = 0, si = 0;
  for (int i = 0; i < n; i++) { double ar = a.re[aOff + i], ai = a.im[aOff + i], br = b.re[bOff + i], bi = b.im[bOff + i]; sr += ar * br + ai * bi; si += ar * bi - ai * br; }
  *outr = sr; *outi = si;
}

/* prod[k] = conj(PF[(k - b) mod n]) * RX[k], all interleaved; two runs
 * without the wrap, so each is one SIMD loop (AVX2 where there is one; no
 * FMA — -ffp-contract=off — so the same products) */
#if defined(__x86_64__) && defined(__GNUC__)
__attribute__((target_clones("avx2", "default")))
#endif
static void shift_mul_run(const float *restrict P, const float *restrict X, float *restrict o, int n) {
  for (int k = 0; k < n; k++) {
    float a = P[2 * k], c = -P[2 * k + 1], xr = X[2 * k], xi = X[2 * k + 1];
    o[2 * k] = a * xr - c * xi; o[2 * k + 1] = a * xi + c * xr;
  }
}
static void shift_mul(const fftwf_complex *PF, const fftwf_complex *RX, int n, int b, fftwf_complex *prod) {
  int sh = ((b % n) + n) % n;
  /* k < sh: j = k - sh + n; k >= sh: j = k - sh */
  shift_mul_run((const float *)(PF + n - sh), (const float *)RX, (float *)prod, sh);
  shift_mul_run((const float *)PF, (const float *)(RX + sh), (float *)(prod + sh), n - sh);
}

/* ── the bank's spectra at a smaller size ─────────────────────────────────
 * The bank's grid is the JS's: bin b is the CFO b·fs2x/ng, ng =
 * next_pow2(n2x + L) — zero padding that only sets how fine the grid is (a
 * lag the search keeps, i < n2x - L + 1, never wraps once the FFT holds n2x
 * samples). The transforms run at nc = ng·5/8 where that holds n2x (narrow
 * 2048 → 1280; FFTW: 2.25 vs 3.13 µs — 3·2^k and 7·2^k sizes measured no
 * faster than the power of two, 3584 twice as slow as 4096, so the wide bank
 * stays at 4096): bin b is b·q/8 of nc's bins, an integer b' and r/8 of
 * one, and r/8 is put into the signal (rx2[n] · e^{-j2π (r/8) n/nc}, a
 * spectrum each r, made when first needed). Σ_j p*_j rx2_{i+j} e^{-j2π b j/ng}
 * is the same sum at every size; only the FFT's rounding differs. */
typedef struct Twid { struct Twid *next; int nc; double *w; } Twid;   /* e^{-j2π m/(8 nc)}, m < 8 nc */
static Twid *twids;
static const double *twid(int nc) {
  pthread_mutex_lock(&fxmu);
  for (Twid *t = twids; t; t = t->next) if (t->nc == nc) { pthread_mutex_unlock(&fxmu); return t->w; }
  Twid *t = calloc(1, sizeof(Twid));
  if (!t) abort();
  t->nc = nc;
  t->w = malloc(sizeof(double) * 16 * (size_t)nc);
  if (!t->w) abort();
  for (int m = 0; m < 8 * nc; m++) { double an = -TWO_PI * m / (8.0 * nc); t->w[2 * m] = cos(an); t->w[2 * m + 1] = sin(an); }
  t->next = twids; twids = t;
  pthread_mutex_unlock(&fxmu);
  return t->w;
}

/* a template's spectrum at nc (forward, zero-padded), kept: the preamble at
 * 2x whole (seg -1) or its seg'th quarter, placed at 0 */
typedef struct TplSpec { struct TplSpec *next; bool narrow; int nc, seg; fftwf_complex *F; } TplSpec;
static TplSpec *tpl_specs;
static const fftwf_complex *tpl_spec(OhfCx pre2x, bool narrow, int nc, int seg, int segLen) {
  pthread_mutex_lock(&fxmu);
  for (TplSpec *t = tpl_specs; t; t = t->next)
    if (t->narrow == narrow && t->nc == nc && t->seg == seg) { pthread_mutex_unlock(&fxmu); return t->F; }
  pthread_mutex_unlock(&fxmu);
  int off = seg < 0 ? 0 : seg * segLen, len = seg < 0 ? pre2x.n : segLen;
  fftw_complex *F = fx_alloc(nc);
  for (int i = 0; i < nc; i++) {
    F[i][0] = i < len ? pre2x.re[off + i] : 0;
    F[i][1] = i < len ? pre2x.im[off + i] : 0;
  }
  fx_run(F, nc, FFTW_FORWARD);
  TplSpec *t = calloc(1, sizeof(TplSpec));
  if (!t) abort();
  t->narrow = narrow; t->nc = nc; t->seg = seg; t->F = to_f((const fftw_complex *)F, nc);
  fftw_free(F);
  pthread_mutex_lock(&fxmu);
  t->next = tpl_specs; tpl_specs = t;
  pthread_mutex_unlock(&fxmu);
  return t->F;
}

typedef struct {
  int ng, nc, q;
  OhfCx rx2;
  fftwf_complex *RX[8];
} Spec;

static void spec_init(Spec *S, OhfCx rx2, int ng) {
  memset(S, 0, sizeof *S);
  S->rx2 = rx2; S->ng = ng; S->q = 8; S->nc = ng;
  if (ng % 8 == 0 && (ng / 8) * 5 >= rx2.n) { S->q = 5; S->nc = (ng / 8) * 5; }
}
static const fftwf_complex *spec_rx(Spec *S, int r) {
  if (S->RX[r]) return S->RX[r];
  int nc = S->nc, n = S->rx2.n;
  fftw_complex *X = fx_alloc(nc);
  if (r == 0) for (int i = 0; i < n; i++) { X[i][0] = S->rx2.re[i]; X[i][1] = S->rx2.im[i]; }
  else {
    const double *w = twid(nc);
    long long m8 = 8LL * nc;
    for (int i = 0; i < n; i++) {
      long long m = ((long long)r * i) % m8;
      double c = w[2 * m], sn = w[2 * m + 1], xr = S->rx2.re[i], xi = S->rx2.im[i];
      X[i][0] = xr * c - xi * sn; X[i][1] = xr * sn + xi * c;
    }
  }
  for (int i = n; i < nc; i++) { X[i][0] = 0; X[i][1] = 0; }
  fx_run(X, nc, FFTW_FORWARD);
  S->RX[r] = to_f((const fftw_complex *)X, nc);
  fftw_free(X);
  return S->RX[r];
}
static void spec_free(Spec *S) { for (int r = 0; r < 8; r++) if (S->RX[r]) fftwf_free(S->RX[r]); }

/* The bank's coarse step, in fine bins: a coarse bin at or over `pre` (the
 * threshold × 0.75 × the scalloping between the coarse and the fine grid)
 * has its neighbours evaluated too. Upstream's 3 everywhere put the wide
 * bank's pre at 8.1 and the segments' at 14.2, under the noise's own maxima
 * (a bin's best lag on noise: wide 8-12, up to 20; segments 12-14, up to
 * 24), so on noise nearly every wide bin was refined (142 of 143 evaluated)
 * and a third of the segments' — the coarse pass bought nothing. At 2 their
 * pre is 15.1 and 26.1, over the noise: the coarse pass alone, and every bin a
 * signal at the threshold reaches is still refined (2026-12-16). The narrow
 * full bank keeps 3 (pre 13.7, already over its noise, 4-9). */
#define ACQ_COARSE_WIDE   2
#define ACQ_COARSE_NARROW 3
#define ACQ_COARSE_SEG    2
static double sinc_sq(double x) { if (fabs(x) < 1e-9) return 1; double v = sin(M_PI * x) / (M_PI * x); return v * v; }

typedef struct { const fftwf_complex *F; int off; double *inv; } Tpl;
typedef struct { double z; int idx; double cfo; } BankRes;

typedef struct {
  Spec *S; fftwf_complex *prod; const Tpl *tpls; int ntpl, valid, maxBins, stepBins;
  double *zsum; uint8_t *done;
  double bestZ, bestB; int bestIdx;
} Bank;

/* |IFFT|² = |backward FFTW|² / n² (n = nc, the compute size: the
 * correlation itself does not depend on it). The bank's product and its
 * inverse transform are single precision (FFTW's float: 1280 points 1.0 vs
 * 2.2 µs); its spectra are made in double and rounded once, and every
 * metric is double from there: z = ((re² + im²)·sc)·inv of the float output,
 * its maximum and the first lag of it (mz -1, lag 0 over none) — on AVX2 four
 * lags a step, each lane its own first maximum: the scalar's products in its
 * order, so the same bits either way. */
static inline double zval(const fftwf_complex *P, int i, double sc, const double *inv) {
  double re = P[i][0], im = P[i][1];
  return ((re * re + im * im) * sc) * inv[i];
}
static double zmax_c(const fftwf_complex *P, const double *inv, int n, double sc, int *mi) {
  double mz = -1; int m = 0;
  for (int i = 0; i < n; i++) { double z = zval(P, i, sc, inv); if (z > mz) { mz = z; m = i; } }
  *mi = m;
  return mz;
}
static double zsum_max_c(const double *z, int n, int *mi) {
  double mz = -1; int m = 0;
  for (int i = 0; i < n; i++) if (z[i] > mz) { mz = z[i]; m = i; }
  *mi = m;
  return mz;
}
/* zsum[i] += ((re² + im²)·sc)·inv[i], P from lag 0 */
static void zacc_c(const fftwf_complex *P, const double *inv, int n, double sc, double *zsum) {
  for (int i = 0; i < n; i++) zsum[i] += zval(P, i, sc, inv);
}
#if defined(__x86_64__) && defined(__GNUC__)
#define ZMAX_AVX2 1
__attribute__((target("avx2"))) static double lanes_max(__m256d vm, __m256d vi, int *mi) {
  double ms[4], is[4], mz = -1;
  int m = 0;
  _mm256_storeu_pd(ms, vm); _mm256_storeu_pd(is, vi);
  for (int l = 0; l < 4; l++) if (ms[l] > mz || (ms[l] == mz && (int)is[l] < m)) { mz = ms[l]; m = (int)is[l]; }
  *mi = m;
  return mz;
}
/* |P[i..i+3]|² in double, in lag order */
__attribute__((target("avx2"))) static inline __m256d pow4(const float *p) {
  __m256d a = _mm256_cvtps_pd(_mm_loadu_ps(p)), b = _mm256_cvtps_pd(_mm_loadu_ps(p + 4));
  return _mm256_permute4x64_pd(_mm256_hadd_pd(_mm256_mul_pd(a, a), _mm256_mul_pd(b, b)), 0xD8);
}
__attribute__((target("avx2"))) static double zmax_avx2(const fftwf_complex *P, const double *inv, int n, double sc, int *mi) {
  const float *p = (const float *)P;
  __m256d vm = _mm256_set1_pd(-1), vi = _mm256_setzero_pd(), vsc = _mm256_set1_pd(sc);
  __m256d idx = _mm256_setr_pd(0, 1, 2, 3), four = _mm256_set1_pd(4);
  int i = 0;
  for (; i + 4 <= n; i += 4) {
    __m256d z = _mm256_mul_pd(_mm256_mul_pd(pow4(p + 2 * i), vsc), _mm256_loadu_pd(inv + i));
    __m256d gt = _mm256_cmp_pd(z, vm, _CMP_GT_OQ);
    vm = _mm256_blendv_pd(vm, z, gt); vi = _mm256_blendv_pd(vi, idx, gt);
    idx = _mm256_add_pd(idx, four);
  }
  int m;
  double mz = lanes_max(vm, vi, &m);
  for (; i < n; i++) { double z = zval(P, i, sc, inv); if (z > mz) { mz = z; m = i; } }
  *mi = m;
  return mz;
}
__attribute__((target("avx2"))) static double zsum_max_avx2(const double *z, int n, int *mi) {
  __m256d vm = _mm256_set1_pd(-1), vi = _mm256_setzero_pd(), idx = _mm256_setr_pd(0, 1, 2, 3), four = _mm256_set1_pd(4);
  int i = 0;
  for (; i + 4 <= n; i += 4) {
    __m256d v = _mm256_loadu_pd(z + i), gt = _mm256_cmp_pd(v, vm, _CMP_GT_OQ);
    vm = _mm256_blendv_pd(vm, v, gt); vi = _mm256_blendv_pd(vi, idx, gt);
    idx = _mm256_add_pd(idx, four);
  }
  int m;
  double mz = lanes_max(vm, vi, &m);
  for (; i < n; i++) if (z[i] > mz) { mz = z[i]; m = i; }
  *mi = m;
  return mz;
}
__attribute__((target("avx2"))) static void zacc_avx2(const fftwf_complex *P, const double *inv, int n, double sc, double *zsum) {
  const float *p = (const float *)P;
  __m256d vsc = _mm256_set1_pd(sc);
  int i = 0;
  for (; i + 4 <= n; i += 4) {
    __m256d z = _mm256_mul_pd(_mm256_mul_pd(pow4(p + 2 * i), vsc), _mm256_loadu_pd(inv + i));
    _mm256_storeu_pd(zsum + i, _mm256_add_pd(_mm256_loadu_pd(zsum + i), z));
  }
  for (; i < n; i++) zsum[i] += zval(P, i, sc, inv);
}
#endif
static void zacc(const fftwf_complex *P, const double *inv, int n, double sc, double *zsum) {
#ifdef ZMAX_AVX2
  if (__builtin_cpu_supports("avx2")) { zacc_avx2(P, inv, n, sc, zsum); return; }
#endif
  zacc_c(P, inv, n, sc, zsum);
}
static double zmax(const fftwf_complex *P, const double *inv, int n, double sc, int *mi) {
#ifdef ZMAX_AVX2
  if (__builtin_cpu_supports("avx2")) return zmax_avx2(P, inv, n, sc, mi);
#endif
  return zmax_c(P, inv, n, sc, mi);
}
static double zsum_max(const double *z, int n, int *mi) {
#ifdef ZMAX_AVX2
  if (__builtin_cpu_supports("avx2")) return zsum_max_avx2(z, n, mi);
#endif
  return zsum_max_c(z, n, mi);
}

static double bank_eval(Bank *B, int m) {
  B->done[m] = 1;
  int b = -B->maxBins + m * B->stepBins, n = B->S->nc;
  /* the grid's bin b at nc: b·q/8 = bc + r/8 */
  int x = b * B->S->q, bc = x >= 0 ? x / 8 : -((-x + 7) / 8), r = x - 8 * bc;
  const fftwf_complex *RX = spec_rx(B->S, r);
  const double sc = 1.0 / ((double)n * n);
  fftwf_complex *P = B->prod;
  if (B->ntpl == 1) {
    const Tpl *t = &B->tpls[0];
    shift_mul(t->F, RX, n, bc, P); fxf_run(P, n, FFTW_BACKWARD);
    int mi;
    double mz = zmax(P, t->inv, B->valid, sc, &mi);
    if (mz > B->bestZ) { B->bestZ = mz; B->bestIdx = mi; B->bestB = b; }
    return mz;
  }
  memset(B->zsum, 0, sizeof(double) * B->valid);
  for (int q = 0; q < B->ntpl; q++) {
    const Tpl *t = &B->tpls[q];
    shift_mul(t->F, RX, n, bc, P); fxf_run(P, n, FFTW_BACKWARD);
    zacc(P + t->off, t->inv, B->valid, sc, B->zsum);
  }
  int mi;
  double mz = zsum_max(B->zsum, B->valid, &mi);
  if (mz > B->bestZ) { B->bestZ = mz; B->bestIdx = mi; B->bestB = b; }
  return mz;
}

static BankRes cfo_bank(OhfArena *a, Spec *S, const Tpl *tpls, int ntpl, int valid, int maxBins, int stepBins,
                        double df, double tCoh, double thresholdZ, int k, fftwf_complex *prod) {
  int M = (int)floor(2.0 * maxBins / stepBins) + 1;
  Bank B = { S, prod, tpls, ntpl, valid, maxBins, stepBins, OA_NEW(a, double, valid), OA_NEW(a, uint8_t, M), -1, 0, 0 };
  double u = stepBins * df * tCoh;
  double pre = k > 1 ? thresholdZ * 0.75 * sinc_sq(k * u / 2) / sinc_sq(u / 2) : -1;
  if (k <= 1) for (int m = 0; m < M; m++) bank_eval(&B, m);
  else {
    int *hot = OA_NEW(a, int, M + 1), nhot = 0;
    for (int m = 0; m < M; m += k) if (bank_eval(&B, m) >= pre) hot[nhot++] = m;
    if ((M - 1) % k && bank_eval(&B, M - 1) >= pre) hot[nhot++] = M - 1;
    for (int h = 0; h < nhot; h++) {
      int m = hot[h];
      for (int j = imax(0, m - k + 1); j <= imin(M - 1, m + k - 1); j++) if (!B.done[j]) bank_eval(&B, j);
    }
  }
  BankRes r = { B.bestZ, B.bestIdx, B.bestB * df };
  return r;
}

/* sig = the window; or win != NULL: the shared window rotated by winSb of
 * its spectrum's bins (sig unused) */
static OhfSync acquire(OhfArena *a, OhfCx sig, SpecWin *win, int winSb, double winShiftHz, bool narrow, double maxCfo,
                       double thresholdZ) {
  if (maxCfo <= 0) maxCfo = 250;
  if (thresholdZ <= 0) thresholdZ = 19.5;
  int baud = narrow ? 400 : 2400;
  double alpha = narrow ? 0.18 : 0.15;
  int sps = (int)ohf_jsround(FS / baud);
  OhfCx preSym = ohf_preamble(narrow);
  int nPre = preSym.n;
  int decim = sps >> 1;
  double fs2x = FS / decim;
  Pre2x P2 = preamble2x(narrow);
  OhfCx pre2x = P2.p;
  double ePre = P2.e;
  int L = pre2x.n;
  int nIn = win ? win->bb.n : sig.n, n2x = nIn / decim;
  OhfSync fail = { false, narrow, false, 0, thresholdZ, 0, 0, 0 };
  if (n2x < L + 4) return fail;
  double bwKeep = dmin((narrow ? 0.41 : 0.45) * fs2x, (narrow ? 0.55 : 0.60) * baud + maxCfo + (narrow ? 0 : 150));
  int nTapsLp = narrow ? 513 : 65;
  double betaLp = narrow ? 9 : 8;
  const LpfNode *lp = decim_lpf(ohf_jsround(bwKeep / FS * 1e6) / 1e6, nTapsLp, betaLp);
  OhfCx rx2 = win && nTapsLp == NARROW_LP_TAPS ? lpf_fold(a, specwin_X(win), win->n, winSb, lp, decim, n2x)
                                              : lpf_decimate(a, sig, lp, decim, n2x);
  double *csum = OA_NEW(a, double, n2x + 1);
  double mp2 = 0;
  for (int i = 0; i < n2x; i++) { double p = rx2.re[i] * rx2.re[i] + rx2.im[i] * rx2.im[i]; csum[i + 1] = csum[i] + p; mp2 += p; }
  mp2 /= n2x;
  double inPwr = 0;
  if (win) inPwr = win->inPwr;      /* |rotated|² = |bb|² */
  else { for (int i = 0; i < nIn; i++) inPwr += sig.re[i] * sig.re[i] + sig.im[i] * sig.im[i]; inPwr /= nIn; }
  int valid = n2x - L + 1;
  double eFloor = dmax(dmax(1e-12, 1e-6 * mp2 * L), 1e-4 * inPwr * L);
  double enbwHz = FS * lp->enbw, norm = (enbwHz / fs2x) * L / dmax(ePre, 1e-18);
  double *invE = OA_NEW(a, double, valid);
  for (int i = 0; i < valid; i++) invE[i] = norm / dmax(csum[L + i] - csum[i], eFloor);
  int nFft = next_pow2(n2x + L);
  double df = fs2x / nFft, tPre = (double)nPre / baud;
  double stepHz = dmax(df, dmin(3.5, 0.35 / tPre));
  int stepBins = imax(1, (int)ohf_jsround(stepHz / df)), maxBins = (int)ceil(maxCfo / df);
  Spec S;
  spec_init(&S, rx2, nFft);
  fftwf_complex *prod = fxf_alloc(S.nc);
  int k = narrow ? ACQ_COARSE_NARROW : ACQ_COARSE_WIDE;
  Tpl t0 = { tpl_spec(pre2x, narrow, S.nc, -1, 0), 0, invE };
  BankRes full = cfo_bank(a, &S, &t0, 1, valid, maxBins, stepBins, df, L / fs2x, thresholdZ, k, prod);
  double bestZ = full.z, bestCfo = full.cfo;
  int bestIdx = full.idx;
  bool useSeg = false;
  int nSegs = 4, segLen = L / nSegs;
  double segThr = thresholdZ + 20.5;
  if (bestZ < thresholdZ && narrow && segLen >= 16) {
    double tSeg = (segLen / 2.0) / baud, stepS = dmax(df, dmin(3.5, 0.35 / tSeg));
    int stepBinsS = imax(1, (int)ohf_jsround(stepS / df));
    Tpl tpls[4];
    double normS = (enbwHz / fs2x) * segLen;
    for (int s = 0; s < nSegs; s++) {
      double e = 0;
      for (int i = 0; i < segLen; i++) { double fr = pre2x.re[s * segLen + i], fi = pre2x.im[s * segLen + i]; e += fr * fr + fi * fi; }
      e = dmax(e, 1e-18);
      double *inv = OA_NEW(a, double, valid);
      for (int i = 0; i < valid; i++) inv[i] = normS / (dmax(csum[(s + 1) * segLen + i] - csum[s * segLen + i], eFloor / nSegs) * e);
      tpls[s].F = tpl_spec(pre2x, narrow, S.nc, s, segLen); tpls[s].off = s * segLen; tpls[s].inv = inv;
    }
    BankRes sg = cfo_bank(a, &S, tpls, 4, valid, maxBins, stepBinsS, df, segLen / fs2x, segThr, ACQ_COARSE_SEG, prod);
    if (sg.z >= segThr) { bestZ = sg.z; bestIdx = sg.idx; bestCfo = sg.cfo; stepHz = stepS; useSeg = true; }
  }
  fftwf_free(prod);
  spec_free(&S);
  if (!useSeg && bestZ < thresholdZ) {
    fail.metricZ = bestZ; fail.cfoHz = bestCfo; fail.startSample = (double)bestIdx * decim;
    fail.payloadStart = (double)bestIdx * decim + (double)nPre * sps;
    return fail;
  }
  /* fine CFO on the 2x segment */
  OhfCx seg = ohf_cx_slice(a, rx2, bestIdx, bestIdx + L);
  double scores[17], grid[17];
  for (int f = 0; f < 17; f++) {
    grid[f] = bestCfo - 1.5 * stepHz + 3 * stepHz * f / 16;
    OhfCx d = rotate(a, seg, grid[f], fs2x);
    if (useSeg) {
      double s = 0;
      for (int q = 0; q < nSegs; q++) { double x, y; vdot(pre2x, q * segLen, d, q * segLen, segLen, &x, &y); s += x * x + y * y; }
      scores[f] = s;
    } else { double x, y; vdot(pre2x, 0, d, 0, L, &x, &y); scores[f] = x * x + y * y; }
  }
  int fb = 0; for (int f = 1; f < 17; f++) if (scores[f] > scores[fb]) fb = f;
  double cfo = grid[fb];
  if (fb > 0 && fb < 16) cfo += parabolic(scores[fb - 1], scores[fb], scores[fb + 1]) * (grid[1] - grid[0]);
  /* full-rate timing + earliest path */
  int coarse = bestIdx * decim, rad = imax(24, 14 * sps);
  int lo = imax(0, coarse - rad), hi = imin(nIn, coarse + (nPre + 16) * sps + rad);
  OhfCx reg;
  if (win) {                         /* the shared window rotated over [lo, hi): rotate()'s phase from its sample 0 */
    reg = ohf_cx(a, hi - lo);
    double w = -TWO_PI * winShiftHz / FS;
    for (int i = lo; i < hi; i++) {
      double c = cos(w * i), sn = sin(w * i), xr = win->bb.re[i], xi = win->bb.im[i];
      reg.re[i - lo] = xr * c - xi * sn; reg.im[i - lo] = xr * sn + xi * c;
    }
  } else reg = ohf_cx_view(sig, lo, hi);
  OhfCx loc = rotate(a, reg, cfo, FS);
  int nrrc;
  const double *rrc = ohf_rrc_taps(sps, alpha, 24, &nrrc);
  OhfCx mf = conv_same_real(a, loc, rrc, nrrc, 1 / sqrt((double)sps));
  int nValid = mf.n - (nPre - 1) * sps;
  double start;
  if (nValid <= 4) start = coarse;
  else {
    double *mag2 = OA_NEW(a, double, nValid);
    int segSyms = useSeg ? nPre / nSegs : nPre;
    for (int s = 0; s < (useSeg ? nSegs : 1); s++) {
      int so = s * segSyms;
      for (int i = 0; i < nValid; i++) {
        double cr = 0, ci = 0;
        for (int j = 0; j < segSyms; j++) {
          int q = i + (so + j) * sps;
          if (q >= mf.n) break;
          double pr = preSym.re[so + j], pi = preSym.im[so + j];
          cr += pr * mf.re[q] + pi * mf.im[q]; ci += pr * mf.im[q] - pi * mf.re[q];
        }
        mag2[i] += cr * cr + ci * ci;
      }
    }
    int pk = 0; for (int i = 1; i < nValid; i++) if (mag2[i] > mag2[pk]) pk = i;
    double vmax = mag2[pk];
    int er = (narrow ? 4 : 12) * sps, chosen = pk;
    for (int i = imax(1, pk - er); i <= pk; i++) {
      if (mag2[i] >= 0.22 * vmax && mag2[i] >= mag2[i - 1] && mag2[i] >= mag2[imin(i + 1, nValid - 1)]) { chosen = i; break; }
    }
    double frac = 0;
    if (chosen > 0 && chosen < nValid - 1) frac = parabolic(sqrt(mag2[chosen - 1]), sqrt(mag2[chosen]), sqrt(mag2[chosen + 1]));
    start = lo + chosen + frac;
  }
  OhfSync r = { true, narrow, useSeg, bestZ, thresholdZ, cfo, start, start + (double)nPre * sps };
  return r;
}

OhfSync ohf_acquire_preamble(OhfArena *a, OhfCx sig, bool narrow, double maxCfo, double thresholdZ) {
  return acquire(a, sig, NULL, 0, 0, narrow, maxCfo, thresholdZ);
}

/* ── UW refinement / tracking (sync.py) ─────────────────────────────────── */
static double uw_fit_residual(OhfArena *a, LazyMF *mf, double start, int nBlocks, int nData, int nUw, int sps, int lPre, int lPost) {
  UwModel *m = uw_model(nUw, lPre, lPost);
  CM pls = uw_pinv(a, m, 0);
  double tot = 0;
  OhfCx y = ohf_cx(a, m->nObs);
  for (int k = 0; k <= nBlocks; k++) {
    long long base = (long long)ohf_jsround(start) + (long long)(k * (nData + nUw) + m->nStart) * sps;
    for (int i = 0; i < m->nObs; i++) { int q = mf_at(mf, base + (long long)i * sps); y.re[i] = mf->re[q]; y.im[i] = mf->im[q]; }
    OhfCx h = mul_vec(a, pls, y.re, y.im);
    tot += resid_power(a, m, y, h);
  }
  return tot;
}

static double refine_earliest_path(OhfArena *a, LazyMF *mf, double payStart, int nBlocks, int nData, int nUw, int sps, int lPre, int lPost) {
  int nBlock = nData + nUw, nUws = nBlocks + 1;
  if (nUws < 2) return payStart;
  OhfCx uw = ohf_zadoff_chu(nUw, OHF_ZC_ROOT);
  int maxSh = imax(3, imin(12, lPost));
  int nsh = maxSh + 3, shifts[32];
  for (int s = -maxSh, i = 0; s < 3; s++, i++) shifts[i] = s;
  double pdp[32];
  for (int is = 0; is < nsh; is++) {
    int sh = shifts[is];
    double acc = 0; int cnt = 0;
    for (int k = 0; k < nUws; k++) {
      long long base = (long long)ohf_jsround(payStart + (double)(k * nBlock + sh) * sps);
      if (base < 0 || base + (long long)(nUw - 1) * sps >= mf->n) continue;
      double x, y; mf_vdot_uw(mf, uw, base, sps, &x, &y);
      acc += x * x + y * y; cnt++;
    }
    pdp[is] = acc / imax(cnt, 1);
  }
  double pk = 0; for (int i = 0; i < nsh; i++) if (pdp[i] > pk) pk = pdp[i];
  if (pk <= 1e-12) return payStart;
  double th = dmax(0.15 * pk, 6 * median(pdp, nsh));
  int chosen = 0;
  for (int is = 0; is < nsh; is++) {
    if (pdp[is] >= th && (is == 0 || pdp[is] >= pdp[is - 1]) && (is == nsh - 1 || pdp[is] >= pdp[is + 1])) { chosen = shifts[is]; break; }
  }
  if (chosen < -(lPre - 1) || chosen > 1) {
    double sh = payStart + (double)chosen * sps;
    if (uw_fit_residual(a, mf, sh, nBlocks, nData, nUw, sps, lPre, lPost) < uw_fit_residual(a, mf, payStart, nBlocks, nData, nUw, sps, lPre, lPost)) return sh;
  }
  return payStart;
}

typedef struct { double fineCfoHz, sroPpm, coherence; } Track;
static Track track_cfo_sro(OhfArena *a, LazyMF *mf, double payStart, int nTotBlocks, int nData, int nUw, int baud) {
  int sps = (int)ohf_jsround(FS / baud), nBlock = nData + nUw, nUws = nTotBlocks + 1;
  OhfCx uw = ohf_zadoff_chu(nUw, OHF_ZC_ROOT);
  int sh = imax(6, (int)ohf_jsround(1.5 * sps));
  double *peaks = OA_NEW(a, double, nUws), *cr = OA_NEW(a, double, nUws), *ci = OA_NEW(a, double, nUws), *wts = OA_NEW(a, double, nUws);
  double *mags = OA_NEW(a, double, 2 * sh + 1);
  for (int k = 0; k < nUws; k++) {
    double nomd = ohf_jsround(payStart + (double)k * nBlock * sps);
    long long nom = (long long)nomd;
    double bm = -1, bcr = 0, bci = 0;
    int bi = 0;
    memset(mags, 0, sizeof(double) * (2 * sh + 1));
    for (int i = 0; i <= 2 * sh; i++) {
      long long idx = nom + i - sh;
      if (idx < 0 || idx + (long long)(nUw - 1) * sps >= mf->n) continue;
      double x, y; mf_vdot_uw(mf, uw, idx, sps, &x, &y);
      double m2 = x * x + y * y;
      mags[i] = sqrt(m2);
      if (m2 > bm) { bm = m2; bcr = x; bci = y; bi = i; }
    }
    double frac = 0;
    if (bi > 0 && bi < 2 * sh) frac = parabolic(mags[bi - 1], mags[bi], mags[bi + 1]);
    peaks[k] = (nomd + bi - sh) + frac - (payStart + (double)k * nBlock * sps);
    cr[k] = bcr; ci[k] = bci; wts[k] = dmax(bm, 1e-12);
  }
  double ar = 0, ai = 0, den = 0;
  for (int k = 0; k + 1 < nUws; k++) {
    ar += cr[k] * cr[k + 1] + ci[k] * ci[k + 1]; ai += cr[k] * ci[k + 1] - ci[k] * cr[k + 1];
    den += hypot(cr[k], ci[k]) * hypot(cr[k + 1], ci[k + 1]);
  }
  Track t;
  t.coherence = clip(hypot(ar, ai) / dmax(den, 1e-12), 0, 1);
  t.fineCfoHz = atan2(ai, ar) / (TWO_PI * nBlock / baud);
  t.sroPpm = 0;
  if (nUws >= 3) {
    double ws = 0; for (int k = 0; k < nUws; k++) ws += wts[k];
    ws = dmax(ws, 1e-18);
    double kb = 0, yb = 0;
    for (int k = 0; k < nUws; k++) { kb += wts[k] / ws * k; yb += wts[k] / ws * peaks[k]; }
    double num = 0, dd = 0;
    for (int k = 0; k < nUws; k++) { double w = wts[k] / ws, d = k - kb; dd += w * d * d; num += w * d * (peaks[k] - yb); }
    t.sroPpm = clip((num / dmax(dd, 1e-12)) / ((double)nBlock * sps) * 1e6, -250, 250);
  }
  return t;
}

static OhfCx resample_sro(OhfArena *a, OhfCx x, double ratio) {
  if (fabs(ratio - 1) < 1e-8) return ohf_cx_copy(a, x);
  int n = x.n, nOut = (int)floor((n - 1) / ratio);
  if (nOut <= 0) return ohf_cx_copy(a, x);
  OhfCx out = ohf_cx(a, nOut);
  const int R = 8;
  for (int o = 0; o < nOut; o++) {
    double t = o * ratio, k0d = floor(t), fr = t - k0d;
    int k0 = (int)k0d;
    double sr = 0, si = 0, ks = 0;
    for (int off = -R + 1; off <= R; off++) {
      double dt = fr - off;
      if (fabs(dt) >= R) continue;
      double w = 0.5 * (1 + cos(M_PI * dt / R)) * ohf_sinc(dt);
      int idx = (int)clip(k0 + off, 0, n - 1);
      sr += x.re[idx] * w; si += x.im[idx] * w; ks += w;
    }
    ks = dmax(ks, 1e-12);
    out.re[o] = sr / ks; out.im[o] = si / ks;
  }
  return out;
}

/* ── narrowband CW/carrier QRM notcher (BenchModem._suppress_narrowband_qrm, v0.5) ──
 * Spectral-outlier gated, at most two one-pole notches, wide 2400-baud streams only. It can fire on a
 * low-entropy payload (no TX scrambler): the decoder then also tries the stream un-notched. The input
 * is never touched; with no notch the copy is returned. */
#define QRM_NFFT 128
#define QRM_HOP 64
#define QRM_POLE_R 0.86
/* apply_narrowband_notches (v0.6.1): the notcher's one-pole notches at omegas (rad/symbol), in place —
 * the same transfer function for the preamble's symbols as for the burst's */
static void apply_notches(OhfCx cur, const double *omegas, int nOm) {
  const double gain = 0.5 * (1 + QRM_POLE_R);
  for (int k = 0; k < nOm; k++) {
    double zr = cos(omegas[k]), zi = sin(omegas[k]), pr = zr * QRM_POLE_R, pi = zi * QRM_POLE_R;
    double xpr = 0, xpi = 0, ypr = 0, ypi = 0;
    for (int i = 0; i < cur.n; i++) {
      double xr = cur.re[i], xi = cur.im[i];
      double dr = xr - (zr * xpr - zi * xpi), di = xi - (zr * xpi + zi * xpr);
      double yr = dr * gain + (pr * ypr - pi * ypi), yi = di * gain + (pr * ypi + pi * ypr);
      xpr = xr; xpi = xi; ypr = yr; ypi = yi;
      cur.re[i] = yr; cur.im[i] = yi;
    }
  }
}
/* omegas (2, may be NULL): the notches' frequencies (suppress_narrowband_qrm_with_omegas) */
static OhfCx suppress_narrowband_qrm(OhfArena *a, OhfCx rx, bool narrow, int *notchesOut, double *omegas) {
  const int n = rx.n;
  *notchesOut = 0;
  if (narrow || n < QRM_NFFT * 4) return rx;
  double hann[QRM_NFFT];
  for (int i = 0; i < QRM_NFFT; i++) hann[i] = 0.5 * (1 - cos(2 * M_PI * i / QRM_NFFT));
  OhfCx cur = ohf_cx_copy(a, rx);
  int notches = 0;
  for (int pass = 0; pass < 2; pass++) {
    double psd[QRM_NFFT] = { 0 }, sr[QRM_NFFT], si[QRM_NFFT];
    int nSeg = 0;
    for (int off = 0; off + QRM_NFFT <= n; off += QRM_HOP) {
      for (int i = 0; i < QRM_NFFT; i++) { sr[i] = cur.re[off + i] * hann[i]; si[i] = cur.im[off + i] * hann[i]; }
      ohf_fft_pow2(sr, si, QRM_NFFT, false);
      for (int i = 0; i < QRM_NFFT; i++) psd[i] += sr[i] * sr[i] + si[i] * si[i];
      nSeg++;
    }
    if (!nSeg) break;
    const double gMed = dmax(median(psd, QRM_NFFT), 1e-18);
    int best = 0;
    double bestLocal = 0;
    static const int offs[4] = { -3, -2, 2, 3 };
    for (int b = 0; b < QRM_NFFT; b++) {
      if (psd[b] / gMed < 5.0) continue;
      double coll[4];
      for (int q = 0; q < 4; q++) coll[q] = psd[(b + offs[q] + QRM_NFFT) % QRM_NFFT];
      double lr = psd[b] / dmax(median(coll, 4), 1e-18);
      if (lr > bestLocal) { bestLocal = lr; best = b; }
    }
    if (bestLocal < 4.0) break;
    double ym = log(dmax(psd[(best - 1 + QRM_NFFT) % QRM_NFFT], 1e-30)), y0 = log(dmax(psd[best], 1e-30)),
           yp = log(dmax(psd[(best + 1) % QRM_NFFT], 1e-30));
    double den = ym - 2 * y0 + yp, delta = fabs(den) > 1e-12 ? clip(0.5 * (ym - yp) / den, -0.5, 0.5) : 0;
    double w0 = 2 * M_PI * (best + delta) / QRM_NFFT;
    apply_notches(cur, &w0, 1);
    if (omegas) omegas[notches] = w0;
    notches++;
  }
  *notchesOut = notches;
  return cur;
}

/* header_is_consistent (v0.5): a CRC-valid header whose gear, mode or block count does not add up
 * would index past the equalized LLR buffer, so it counts as a failed header. */
static int expected_payload_blocks(const OhfGear *gear, unsigned payloadLen, int rv, int nData /* the payload's */) {
  const OhfLdpc *ldpc = ohf_ldpc(gear->rate);
  int nCw = imax(1, (int)ceil((double)(payloadLen + 4) * 8 / ldpc->K));
  int perCw = (rv == 0 || rv == 3) ? ldpc->N : OHF_IR_EXT_BITS;
  double syms = ceil((double)nCw * perCw / ohf_const(gear->modulation)->bps);
  return imax(1, (int)ceil(syms / nData));
}
static bool header_is_consistent(const OhfHdr *hdr, bool rxNarrow) {
  if (hdr->isBeacon || hdr->nPayloadBlocks == 0) return true;
  if (hdr->gearIdx < 0 || hdr->gearIdx >= OHF_N_GEARS || hdr->rv < 0 || hdr->rv > 3) return false;
  const OhfGear *gear = &OHF_GEARS[hdr->gearIdx];
  if (gear->narrow != rxNarrow || hdr->narrow != rxNarrow) return false;
  return hdr->nPayloadBlocks == expected_payload_blocks(gear, hdr->payloadLen, hdr->rv, ohf_payload_geom(hdr->gearIdx).nData);
}

/* ── HARQ-aware burst decoder (phy_bridge.HARQPhyModem) ─────────────────── */
#define HDR_COMBINE_TTL 45.0                  /* v0.6.1: 25 → 45 s */
#define HDR_N 576
typedef struct { char key[48]; OhfHarqEntry *e; } SoftSlot;
typedef struct { double ts; double llr[HDR_N]; } HdrHist;
typedef struct { char key[16]; int n; HdrHist h[4]; } HdrSlot;

struct OhfHarqRx {
  int maxEntries, turboPasses;
  SoftSlot *soft; int nsoft;            /* insertion order */
  HdrSlot *hdr; int nhdr;
};

OhfHarqRx *ohf_harqrx_new(int turboPasses) {
  OhfHarqRx *h = calloc(1, sizeof(OhfHarqRx));
  if (!h) abort();
  h->maxEntries = 16;
  h->turboPasses = turboPasses > 0 ? turboPasses : 3;
  h->soft = calloc(h->maxEntries + 1, sizeof(SoftSlot));
  return h;
}
void ohf_harqrx_free(OhfHarqRx *h) {
  if (!h) return;
  for (int i = 0; i < h->nsoft; i++) ohf_harq_entry_free(h->soft[i].e);
  free(h->soft); free(h->hdr); free(h);
}
void ohf_harqrx_set_turbo(OhfHarqRx *h, int t) { h->turboPasses = t > 0 ? t : 3; }
int ohf_harqrx_entries(const OhfHarqRx *h) { return h->nsoft; }

static int soft_find(OhfHarqRx *h, const char *key) {
  for (int i = 0; i < h->nsoft; i++) if (!strcmp(h->soft[i].key, key)) return i;
  return -1;
}
static void soft_delete(OhfHarqRx *h, int i) {
  ohf_harq_entry_free(h->soft[i].e);
  memmove(h->soft + i, h->soft + i + 1, sizeof(SoftSlot) * (h->nsoft - i - 1));
  h->nsoft--;
}
static HdrSlot *hdr_find(OhfHarqRx *h, const char *key, bool create) {
  for (int i = 0; i < h->nhdr; i++) if (!strcmp(h->hdr[i].key, key)) return &h->hdr[i];
  if (!create) return NULL;
  h->hdr = realloc(h->hdr, sizeof(HdrSlot) * (h->nhdr + 1));
  if (!h->hdr) abort();
  HdrSlot *s = &h->hdr[h->nhdr++];
  memset(s, 0, sizeof *s);
  snprintf(s->key, sizeof s->key, "%s", key);
  return s;
}
static void hdr_delete(OhfHarqRx *h, const char *key) {
  for (int i = 0; i < h->nhdr; i++) if (!strcmp(h->hdr[i].key, key)) {
    memmove(h->hdr + i, h->hdr + i + 1, sizeof(HdrSlot) * (h->nhdr - i - 1));
    h->nhdr--;
    return;
  }
}

static bool decode_header(OhfArena *a, OhfHarqRx *h, OhfCx hdrSyms, OhfGeom g, bool narrow, double carrierHz, double now,
                          OhfHdr *hdr, double *snrDb, double *evmDb) {
  EqDec r = equalize_and_decode(a, hdrSyms, g.hdrBlocks, g.nData, g.nUw, g.lPre, g.lPost, "pi2_bpsk", "1/4", 1, OHF_TAG_HEADER, 2, BLANKER_LLR_CLIP, 0, NULL);
  uint8_t raw[18];
  ohf_bits_to_bytes(r.bits, 144, raw);
  char key[16];
  snprintf(key, sizeof key, "%c%d", narrow ? 'n' : 'w', (int)ohf_jsround(carrierHz / 50));
  if (ohf_unpack_header(raw, hdr)) { hdr_delete(h, key); *snrDb = r.snrDb; *evmDb = r.evmDb; return true; }
  EqLlr e = equalize_to_llrs(a, hdrSyms, g.hdrBlocks, g.nData, g.nUw, g.lPre, g.lPost, "pi2_bpsk", BLANKER_LLR_CLIP, NULL);
  const OhfLdpc *ldpc = ohf_ldpc("1/4");
  const OhfIlv *il = ohf_interleaver(ldpc->N, OHF_TAG_HEADER);
  double cur[HDR_N], acc[HDR_N];
  for (int i = 0; i < ldpc->N; i++) cur[i] = e.llrs[il->inv[i]];
  *snrDb = e.snrDb; *evmDb = e.evmDb;
  /* hist = the slot's entries within the TTL, oldest first */
  HdrSlot *slot = hdr_find(h, key, false);
  HdrHist hist[5]; int nh = 0;
  if (slot) for (int i = 0; i < slot->n; i++) if (now - slot->h[i].ts <= HDR_COMBINE_TTL) hist[nh++] = slot->h[i];
  memcpy(acc, cur, sizeof acc);
  uint8_t coded[HDR_N];
  int first = nh > 3 ? nh - 3 : 0;
  for (int i = nh - 1; i >= first; i--) {
    for (int j = 0; j < HDR_N; j++) acc[j] += hist[i].llr[j];
    ohf_ldpc_decode(ldpc, acc, 35, 0.75, BLANKER_LLR_CLIP, coded, NULL);
    ohf_bits_to_bytes(coded, 144, raw);
    if (ohf_unpack_header(raw, hdr)) { hdr_delete(h, key); return true; }
  }
  hist[nh].ts = now; memcpy(hist[nh].llr, cur, sizeof cur); nh++;
  slot = hdr_find(h, key, true);
  int keep = nh > 4 ? 4 : nh;
  slot->n = keep;
  for (int i = 0; i < keep; i++) slot->h[i] = hist[nh - keep + i];
  return false;
}

/* a candidate symbol stream of the payload: the hum cancelled, its metrics, the payload's part.
 * v0.6.1: nBlocks/nData are what the tracking ran over — header + payload for the uniform gears,
 * the payload alone (from the header's trailing UW) for the split-geometry ones (paySymOff 0) */
typedef struct {
  OhfCx  pay;
  double humF, humG, tau, coh;
} Prep;
static void prep_payload(OhfArena *a, Prep *p, OhfCx syms, int nBlocks, int nData, OhfGeom g, int paySymOff) {
  OhfCx all = cancel_hum(a, syms, nBlocks, nData, g.nUw, g.lPre, g.lPost, g.baud, &p->humF, &p->humG);
  channel_metrics(a, all, nBlocks, nData, g.nUw, g.lPre, g.lPost, g.baud, &p->tau, &p->coh);
  p->pay = ohf_cx_view(all, paySymOff, all.n);
}
static void with_prep(OhfDecodeResult *res, const Prep *p) {
  res->humHz = p->humF; res->humGainDb = p->humG; res->delaySpreadMs = p->tau; res->dopplerCoherence = p->coh;
}

/* try_decode_narrow_short_sack_syms (v0.6.1): a Compact Narrow Short-SACK from nUw + nBlk·nBlock
 * narrow symbols — the shortened code's known-zero info bits as LLR 30 */
static bool ssack_from_syms(OhfArena *a, OhfCx syms, bool robust, double clip, OhfShortSack *ss, double *snr, double *evm) {
  OhfGeom g = ohf_mode_geom(true);
  const int nBlk = robust ? OHF_SSACK_ROBUST_BLOCKS : OHF_SSACK_FAST_BLOCKS, need = g.nUw + nBlk * (g.nData + g.nUw);
  if (syms.n < need) return false;
  EqLlr e = equalize_to_llrs(a, ohf_cx_view(syms, 0, need), nBlk, g.nData, g.nUw, g.lPre, g.lPost,
                             robust ? "pi2_bpsk" : "qpsk", clip, NULL);
  const OhfLdpc *l = ohf_ldpc(robust ? "2/3" : "1/2");
  const int mBits = l->N - l->K;
  const OhfIlv *il = ohf_interleaver(96 + mBits, OHF_TAG_HEADER);
  double *full = OA_NEW(a, double, l->N);
  for (int i = 0; i < l->N; i++) full[i] = 30.0;
  for (int i = 0; i < 96; i++) full[i] = e.llrs[il->inv[i]];
  for (int i = 0; i < mBits; i++) full[l->K + i] = e.llrs[il->inv[96 + i]];
  uint8_t *coded = OA_NEW(a, uint8_t, l->N), raw[OHF_SSACK_BYTES];
  ohf_ldpc_decode(l, full, 50, 0.75, clip, coded, NULL);
  ohf_bits_to_bytes(coded, 96, raw);
  if (!ohf_unpack_short_sack(raw, ss) || ss->robust != robust) return false;
  *snr = e.snrDb; *evm = e.evmDb;
  return true;
}

/* HarqPhyModem's try_short_sack_decode: fast (8 blocks) then robust (12), each where the capture holds it */
static bool try_ssack(OhfArena *a, OhfCx sig, const OhfSync *sync, OhfDecodeResult *res) {
  const OhfGeom g = ohf_mode_geom(true);
  const int sps = g.sps, nBlock = g.nData + g.nUw;
  const long long ps = (long long)floor(dmax(sync->payloadStart, 0));
  const int availSyms = sig.n > ps ? (int)((sig.n - ps) / sps) : 0;
  for (int rb = 0; rb < 2; rb++) {
    const bool robust = rb == 1;
    const int nBlk = robust ? OHF_SSACK_ROBUST_BLOCKS : OHF_SSACK_FAST_BLOCKS, need = g.nUw + nBlk * nBlock;
    if (availSyms + 4 < need) continue;
    OhfCx cl = ohf_cx_copy(a, sig);
    int lo = imax(0, (int)floor(sync->payloadStart) - 2 * sps);
    int hi = imin(cl.n, (int)ceil(sync->payloadStart + (double)(need + 4) * sps));
    if (hi > lo + 64) blanker(cl, lo, hi);
    LazyMF *mf1 = lazymf(a, rotate(a, cl, sync->cfoHz, FS), sps, g.alpha);
    double st = refine_earliest_path(a, mf1, sync->payloadStart, nBlk, g.nData, g.nUw, sps, g.lPre, g.lPost);
    Track trk = track_cfo_sro(a, mf1, st, nBlk, g.nData, g.nUw, g.baud);
    double fine = (trk.coherence >= 0.70 || fabs(trk.fineCfoHz) < 1.2) ? trk.fineCfoHz : 0, tot = sync->cfoHz + fine;
    LazyMF *mf2 = lazymf(a, rotate(a, cl, tot, FS), sps, g.alpha);
    OhfCx syms = sample_symbols(a, mf2, st, need, sps);     /* the notcher leaves a narrow stream as it is */
    OhfShortSack sk;
    double snr, evm;
    if (!ssack_from_syms(a, syms, robust, BLANKER_LLR_CLIP, &sk, &snr, &evm)) continue;
    double tau, coh;
    channel_metrics(a, syms, nBlk, g.nData, g.nUw, g.lPre, g.lPost, g.baud, &tau, &coh);
    res->detected = res->headerOk = res->payloadOk = true;
    memset(&res->header, 0, sizeof res->header);            /* the synthetic header upstream reports */
    res->header.gearIdx = robust ? ohf_gear_index("G0") : ohf_gear_index("N0");
    res->header.narrow = true; res->header.nPayloadBlocks = nBlk; res->header.payloadLen = OHF_SSACK_BYTES;
    res->header.seqNum = sk.ackSeq;
    res->rv = 0; res->harqRvCount = 1; res->harqCombined = false; res->nextRvNeeded = 0; res->notches = 0;
    res->totalCfoHz = tot; res->sroPpm = trk.sroPpm; res->snrDb = snr; res->evmDb = evm;
    res->humHz = res->humGainDb = 0; res->delaySpreadMs = tau; res->dopplerCoherence = coh;
    res->shortSack = true; res->ss = sk;
    return true;
  }
  return false;
}

/* the wide preamble's symbols for its CIR (v0.6.1), extracted once when first asked: off mfF where the
 * capture holds the preamble before startF, else from a local window resampled and derotated as the SRO
 * correction was (so mfF stays as it is); for stream 0 with the notches applied when the notcher fired */
typedef struct {
  bool narrow; int sps; double alpha;
  LazyMF *mfF; double startF, payOrigin; OhfCx fin;
  bool sroPre; double sroRatio, sroCfo;
  const double *omegas; int notches;
  bool done, have, doneN, haveN; OhfCx raw, nt;
} PreGet;
static bool pre_get(OhfArena *a, PreGet *p, int q, double effCoh, OhfCx *out) {
  if (p->narrow || effCoh < 0.96) return false;
  if (!p->done) {
    p->done = true;
    const int preLen = ohf_preamble(false).n, spanI = preLen * p->sps;
    const double span = spanI;
    if (p->startF >= span) { p->raw = sample_symbols(a, p->mfF, p->startF - span, preLen, p->sps); p->have = true; }
    else if (p->payOrigin >= span) {
      const int of = imax(0, (int)floor(p->payOrigin)), pad = 256;
      const int lo = imax(0, of - spanI - pad), hi = imin(p->fin.n, of + pad + 1);
      if (hi > lo) {
        OhfCx bb;
        double lp;
        if (p->sroPre) {
          bb = rotate(a, resample_sro(a, ohf_cx_view(p->fin, lo, hi), p->sroRatio), p->sroCfo, FS);
          lp = (p->payOrigin - lo) / p->sroRatio;
        } else { bb = ohf_cx_view(p->fin, lo, hi); lp = p->payOrigin - lo; }
        if (lp >= span) { p->raw = sample_symbols(a, lazymf(a, bb, p->sps, p->alpha), lp - span, preLen, p->sps); p->have = true; }
      }
    }
  }
  if (q == 0 && p->notches > 0) {
    if (!p->doneN) {
      p->doneN = true;
      if (p->have) { p->nt = ohf_cx_copy(a, p->raw); apply_notches(p->nt, p->omegas, p->notches); p->haveN = true; }
    }
    if (!p->haveN) return false;
    *out = p->nt;
    return true;
  }
  if (!p->have) return false;
  *out = p->raw;
  return true;
}

void ohf_harqrx_decode(OhfHarqRx *h, OhfCx sig, const OhfDecodeOpts *o, OhfDecodeResult *res) {
  memset(res, 0, sizeof *res);
  OhfArena *a = ohf_arena_new();
  double maxCfo = o->maxCfoHz > 0 ? o->maxCfoHz : 250, carrierHz = o->carrierHz > 0 ? o->carrierHz : OHF_CARRIER_HZ;
  int win = o->acqWindowSec > 0 ? imin(sig.n, (int)ohf_jsround(o->acqWindowSec * FS)) : sig.n;
  OhfCx acqSig = win < sig.n ? ohf_cx_view(sig, 0, win) : sig;
  OhfSync sync;
  if (o->mode == 1) sync = ohf_acquire_preamble(a, acqSig, false, maxCfo, 0);
  else if (o->mode == 2) sync = ohf_acquire_preamble(a, acqSig, true, maxCfo, 0);
  else {
    OhfSync w = ohf_acquire_preamble(a, acqSig, false, maxCfo, 0), n = ohf_acquire_preamble(a, acqSig, true, maxCfo, 0);
    sync = (w.detected && n.detected) ? (w.metricZ >= n.metricZ ? w : n) : w.detected ? w : n.detected ? n : (w.metricZ >= n.metricZ ? w : n);
  }
  res->totalCfoHz = sync.cfoHz; res->snrDb = -30;
  if (!sync.detected) { ohf_arena_free(a); return; }
  res->detected = true;
  bool narrow = sync.narrow;
  OhfGeom g = ohf_mode_geom(narrow);
  int sps = g.sps, nBlock = g.nData + g.nUw;
  /* v0.6.1: a narrow capture shorter than the 24 header blocks — a Compact Short-SACK */
  if (narrow) {
    const long long ps = (long long)floor(dmax(sync.payloadStart, 0));
    const int availSyms = sig.n > ps ? (int)((sig.n - ps) / sps) : 0;
    if (availSyms + 4 < g.nUw + g.hdrBlocks * nBlock && try_ssack(a, sig, &sync, res)) { ohf_arena_free(a); return; }
  }
  /* header window blanking */
  OhfCx clean = ohf_cx_copy(a, sig);
  int hLo = imax(0, (int)floor(sync.payloadStart) - 2 * sps);
  int hHi = imin(clean.n, (int)ceil(sync.payloadStart + (double)(g.nUw + g.hdrBlocks * nBlock + 4) * sps));
  if (hHi > hLo + 64) blanker(clean, hLo, hHi);
  OhfCx c1 = rotate(a, clean, sync.cfoHz, FS);
  LazyMF *mf1 = lazymf(a, c1, sps, g.alpha);
  double hdrStart = refine_earliest_path(a, mf1, sync.payloadStart, g.hdrBlocks, g.nData, g.nUw, sps, g.lPre, g.lPost);
  Track trkH = track_cfo_sro(a, mf1, hdrStart, g.hdrBlocks, g.nData, g.nUw, g.baud);
  double fineH = (trkH.coherence >= 0.70 || fabs(trkH.fineCfoHz) < 1.2) ? trkH.fineCfoHz : 0;
  double cfo1 = sync.cfoHz + fineH;
  LazyMF *mfH = lazymf(a, rotate(a, clean, cfo1, FS), sps, g.alpha);
  int hdrNotches;
  OhfCx hdrSyms = suppress_narrowband_qrm(a, sample_symbols(a, mfH, hdrStart, g.nUw + g.hdrBlocks * nBlock, sps),
                                          narrow, &hdrNotches, NULL);
  /* the header-combining slot as it was, for a Short-SACK found after all (narrow only) */
  char slotKey[16];
  snprintf(slotKey, sizeof slotKey, "%c%d", narrow ? 'n' : 'w', (int)ohf_jsround(carrierHz / 50));
  HdrSlot prevSlot;
  bool hadSlot = false;
  if (narrow) { HdrSlot *ps = hdr_find(h, slotKey, false); if (ps) { prevSlot = *ps; hadSlot = true; } }
  OhfHdr hdr;
  double hSnr, hEvm;
  bool hok = decode_header(a, h, hdrSyms, g, narrow, carrierHz, o->now, &hdr, &hSnr, &hEvm);
  res->totalCfoHz = cfo1; res->sroPpm = trkH.sroPpm; res->snrDb = hSnr;
  if (!hok) {
    if (narrow && try_ssack(a, sig, &sync, res)) {
      /* its LLRs never go into a BurstHeader's combining on this carrier */
      if (hadSlot) *hdr_find(h, slotKey, true) = prevSlot;
      else hdr_delete(h, slotKey);
    }
    ohf_arena_free(a);
    return;
  }
  res->headerOk = true; res->header = hdr;
  if (hdr.isBeacon || hdr.nPayloadBlocks == 0) {
    double tau, coh;
    channel_metrics(a, hdrSyms, g.hdrBlocks, g.nData, g.nUw, g.lPre, g.lPost, g.baud, &tau, &coh);
    res->payloadOk = true; res->harqRvCount = 1; res->evmDb = hEvm; res->delaySpreadMs = tau; res->dopplerCoherence = coh;
    ohf_arena_free(a);
    return;
  }
  if (!header_is_consistent(&hdr, narrow)) {
    res->headerOk = false; memset(&res->header, 0, sizeof res->header); res->evmDb = hEvm;
    ohf_arena_free(a);
    return;
  }
  /* full burst. v0.6.1 split geometry (N0 N1H N2H N4 N5): tracked over the payload blocks alone,
   * from the header's trailing UW (= the payload's leading one) */
  const OhfGeom pg = ohf_payload_geom(hdr.gearIdx);
  const int nPay = hdr.nPayloadBlocks, payNBlock = pg.nData + g.nUw;
  const bool split = pg.nData != g.nData;
  const double trkGuess = split ? hdrStart + (double)g.hdrBlocks * nBlock * sps : hdrStart;
  const int trkBlocks = split ? nPay : g.hdrBlocks + nPay, trkNData = split ? pg.nData : g.nData;
  const int trkNBlock = trkNData + g.nUw, paySymOff = split ? 0 : g.hdrBlocks * nBlock;
  int bLo = imax(0, (int)floor(trkGuess) - 4 * sps);
  int bHi = imin(sig.n, (int)ceil(trkGuess + (double)(g.nUw + trkBlocks * trkNBlock + 4) * sps));
  clean = ohf_cx_copy(a, sig);
  if (bHi > bLo + 64) blanker(clean, bLo, bHi);
  OhfCx c2 = rotate(a, clean, cfo1, FS);
  LazyMF *mf2 = lazymf(a, c2, sps, g.alpha);
  double payOrigin = refine_earliest_path(a, mf2, trkGuess, trkBlocks, trkNData, g.nUw, sps, g.lPre, g.lPost);
  Track trk = track_cfo_sro(a, mf2, payOrigin, trkBlocks, trkNData, g.nUw, g.baud);
  double fine = (trk.coherence >= 0.70 || fabs(trk.fineCfoHz) < 1.0) ? trk.fineCfoHz : 0;
  double totalCfo = cfo1 + fine, sro = trk.sroPpm;
  OhfCx fin = rotate(a, clean, totalCfo, FS);
  LazyMF *mfF;
  double startF;
  bool sroPre = false;
  double sroRatio = 1, sroCfo = 0;
  double drift = fabs(sro) * 1e-6 * trkBlocks * trkNBlock;
  if (drift > 0.04 && fabs(sro) > 5 && trk.coherence >= 0.65) {
    int prePad = imin((int)floor(payOrigin), 256), anchor = (int)floor(payOrigin) - prePad;
    double ratio = 1 + sro * 1e-6;
    OhfCx sub = resample_sro(a, ohf_cx_view(fin, anchor, fin.n), ratio);
    double ls = (payOrigin - anchor) / ratio;
    Track tp = track_cfo_sro(a, lazymf(a, sub, sps, g.alpha), ls, trkBlocks, trkNData, g.nUw, g.baud);
    totalCfo += tp.fineCfoHz;
    sub = rotate(a, sub, tp.fineCfoHz, FS);
    mfF = lazymf(a, sub, sps, g.alpha); startF = ls;
    sroPre = true; sroRatio = ratio; sroCfo = tp.fineCfoHz;
  } else { mfF = lazymf(a, fin, sps, g.alpha); startF = payOrigin; }
  OhfCx raw = sample_symbols(a, mfF, startF, g.nUw + trkBlocks * trkNBlock, sps);
  int notches;
  double omegas[2];
  OhfCx notched = suppress_narrowband_qrm(a, raw, narrow, &notches, omegas);
  /* A notch that fired may have hit a data line, not QRM: keep the un-notched stream as a fallback. */
  Prep preps[2];
  int np = 0;
  prep_payload(a, &preps[np++], notched, trkBlocks, trkNData, g, paySymOff);
  if (notches > 0) prep_payload(a, &preps[np++], raw, trkBlocks, trkNData, g, paySymOff);
  PreGet pre = { narrow, sps, g.alpha, mfF, startF, payOrigin, fin, sroPre, sroRatio, sroCfo, omegas, notches,
                 false, false, false, false, { 0 }, { 0 } };
  const OhfGear *gear = &OHF_GEARS[hdr.gearIdx];
  const OhfHarq *codec = ohf_harq(gear->rate);
  int K = codec->base->K;
  int nCw = imax(1, (int)ceil((double)(hdr.payloadLen + 4) * 8 / K)), rv = hdr.rv;
  int per = ohf_harq_rv_len(codec, rv), total = nCw * per, tag = (rv & 3) + 1;
  res->rv = rv; res->totalCfoHz = totalCfo; res->sroPpm = sro; res->notches = notches;
  with_prep(res, &preps[0]);
  char key[48];
  snprintf(key, sizeof key, "%s|%u|%s|%u", hdr.callsign, hdr.seqNum, gear->id, hdr.payloadLen);
  int ei = soft_find(h, key);
  size_t rawN = ((size_t)nCw * K + 7) / 8;
  if ((rv == 0 || rv == 3) && ei < 0) {
    uint8_t *bytes = OA_NEW(a, uint8_t, rawN), *altB = OA_NEW(a, uint8_t, rawN);
    for (int q = 0; q < np; q++) {
      EqDec d = equalize_and_decode(a, preps[q].pay, nPay, pg.nData, g.nUw, g.lPre, g.lPost, gear->modulation, gear->rate,
                                    nCw, tag, h->turboPasses, BLANKER_LLR_CLIP, 0, NULL);
      ohf_bits_to_bytes(d.bits, (size_t)nCw * K, bytes);
      bool ok = ohf_unpack_payload_crc(bytes, rawN, hdr.payloadLen);
      const double effCoh = (q == 0 && notches > 0) ? dmax(trk.coherence, preps[q].coh) : trk.coherence;
      /* v0.6.1: the wide preamble's 25-tap CIR (PRE25 + g_k) where the UWs' failed or look degraded */
      OhfCx ps;
      UwEst cir;
      if ((!ok || d.evmDb + d.snrDb > 2.5) && pre_get(a, &pre, q, effCoh, &ps) &&
          estimate_preamble_wide_cir(a, ps, preps[q].pay, nPay, g.nData, g.nUw, g.lPre, g.lPost, &cir)) {
        EqDec ad = equalize_and_decode(a, preps[q].pay, nPay, g.nData, g.nUw, g.lPre, g.lPost, gear->modulation, gear->rate,
                                       nCw, tag, h->turboPasses, BLANKER_LLR_CLIP, 0, &cir);
        ohf_bits_to_bytes(ad.bits, (size_t)nCw * K, altB);
        const bool aok = ohf_unpack_payload_crc(altB, rawN, hdr.payloadLen);
        const bool edges = h_both_edges(d.Hb, nPay, payNBlock);
        if ((aok && !ok) || (aok && ok && edges && effCoh >= 0.985 && ad.evmDb < d.evmDb - 1.5)) {
          d = ad; memcpy(bytes, altB, rawN); ok = true;
        }
      }
      if (ok) {
        with_prep(res, &preps[q]);
        res->payloadOk = true; res->harqRvCount = 1; res->snrDb = d.snrDb; res->evmDb = d.evmDb;
        res->payload = malloc(hdr.payloadLen ? hdr.payloadLen : 1);
        if (!res->payload) abort();
        memcpy(res->payload, bytes, hdr.payloadLen); res->payload_n = hdr.payloadLen;
        ohf_arena_free(a);
        return;
      }
    }
  }
  /* Soft combining: each candidate goes into a copy of the entry; the first that passes CRC wins,
   * otherwise the one with the best post-EQ EVM is kept in the HARQ buffer. v0.6.1: the preamble's
   * CIR only once the UWs' candidate failed its CRC, and taken over a failed UW one only where the
   * channel's edges are down, the channel static and its EVM 1.5 dB better. */
  const OhfIlv *il = ohf_interleaver(total, tag);
  int chosen = -1;
  OhfHarqEntry *chosenE = NULL;
  bool chosenOk = false, chosenPre = false;
  double chosenSnr = 0, chosenEvm = 0;
  uint8_t *chosenBytes = NULL;
  for (int q = 0; q < np; q++) {
    EqLlr eu = equalize_to_llrs(a, preps[q].pay, nPay, pg.nData, g.nUw, g.lPre, g.lPost, gear->modulation, BLANKER_LLR_CLIP, NULL);
    const bool uwEdges = h_both_edges(eu.Hb, nPay, payNBlock);
    const double effCoh = (q == 0 && notches > 0) ? dmax(trk.coherence, preps[q].coh) : trk.coherence;
    bool okq = false;
    for (int c = 0; c < 2 && !okq; c++) {
      EqLlr e = eu;
      const bool isPre = c == 1;
      if (isPre) {
        OhfCx ps;
        UwEst cir;
        if (!pre_get(a, &pre, q, effCoh, &ps) ||
            !estimate_preamble_wide_cir(a, ps, preps[q].pay, nPay, g.nData, g.nUw, g.lPre, g.lPost, &cir)) break;
        e = equalize_to_llrs(a, preps[q].pay, nPay, g.nData, g.nUw, g.lPre, g.lPost, gear->modulation, BLANKER_LLR_CLIP, &cir);
      }
      double *cws = OA_NEW(a, double, total);
      for (int cw = 0; cw < nCw; cw++) for (int i = 0; i < per; i++) cws[cw * per + i] = e.llrs[il->inv[cw * per + i]];
      OhfHarqEntry *entry = ei >= 0 ? ohf_harq_entry_clone(h->soft[ei].e)
                                    : ohf_harq_entry_new(hdr.seqNum, hdr.gearIdx, hdr.payloadLen, gear->rate, nCw);
      ohf_harq_entry_add(entry, rv, cws);
      uint8_t *info = OA_NEW(a, uint8_t, nCw * K), *bytes = OA_NEW(a, uint8_t, rawN);
      ohf_harq_entry_decode(entry, 35, BLANKER_LLR_CLIP, info);
      ohf_bits_to_bytes(info, (size_t)nCw * K, bytes);
      bool ok = ohf_unpack_payload_crc(bytes, rawN, hdr.payloadLen);
      bool better;
      if (chosen < 0) better = true;
      else if (ok) better = !chosenOk;
      else if (chosenOk) better = false;
      else if (isPre && !chosenPre) better = uwEdges && effCoh >= 0.985 && e.evmDb < chosenEvm - 1.5;
      else better = e.evmDb < chosenEvm;
      if (better) {
        ohf_harq_entry_free(chosenE);
        chosen = q; chosenE = entry; chosenOk = ok; chosenPre = isPre; chosenSnr = e.snrDb; chosenEvm = e.evmDb; chosenBytes = bytes;
      } else {
        ohf_harq_entry_free(entry);
      }
      okq = ok;
    }
    if (okq) break;
  }
  int rvCount = chosenE->rvCount, next = ohf_harq_entry_next_rv(chosenE);
  if (chosenOk) {
    if (ei >= 0) soft_delete(h, ei);
    ohf_harq_entry_free(chosenE);
  } else if (ei >= 0) {
    ohf_harq_entry_free(h->soft[ei].e);
    h->soft[ei].e = chosenE;
  } else {
    if (h->nsoft >= h->maxEntries) soft_delete(h, 0);
    ei = h->nsoft++;
    snprintf(h->soft[ei].key, sizeof h->soft[ei].key, "%s", key);
    h->soft[ei].e = chosenE;
  }
  with_prep(res, &preps[chosen]);
  res->payloadOk = chosenOk; res->harqCombined = rvCount > 1; res->harqRvCount = rvCount;
  res->nextRvNeeded = chosenOk ? 0 : next; res->snrDb = chosenSnr; res->evmDb = chosenEvm;
  if (chosenOk) {
    res->payload = malloc(hdr.payloadLen ? hdr.payloadLen : 1);
    if (!res->payload) abort();
    memcpy(res->payload, chosenBytes, hdr.payloadLen); res->payload_n = hdr.payloadLen;
  }
  ohf_arena_free(a);
}

/* ── audio front end (audio_io.usb_audio_to_baseband, general path) ─────── */
OhfCx ohf_resample_fft_arbitrary(OhfArena *a, OhfCx x, double fsIn, double fsOut) {
  if (fabs(fsIn - fsOut) < 1e-3) return ohf_cx_copy(a, x);
  int n = x.n, pad = imin(512, imax(64, n / 16));
  int nIn = n + pad, nOutPad = (int)ohf_jsround(nIn * fsOut / fsIn), nOut = (int)ohf_jsround(n * fsOut / fsIn);
  OhfCx xp = ohf_cx(a, nIn);
  memcpy(xp.re, x.re, sizeof(double) * n); memcpy(xp.im, x.im, sizeof(double) * n);
  OhfCx X = ohf_fft(a, xp, false), Y = ohf_cx(a, nOutPad);
  int keep = imin(nIn, nOutPad), nPos = (keep + 1) >> 1, nNeg = keep - nPos;
  for (int i = 0; i < nPos; i++) { Y.re[i] = X.re[i]; Y.im[i] = X.im[i]; }
  for (int i = 1; i <= nNeg; i++) { Y.re[nOutPad - i] = X.re[nIn - i]; Y.im[nOutPad - i] = X.im[nIn - i]; }
  OhfCx y = ohf_fft(a, Y, true);
  double s = (double)nOutPad / nIn;
  OhfCx out = ohf_cx(a, nOut);
  for (int i = 0; i < nOut && i < y.n; i++) { out.re[i] = y.re[i] * s; out.im[i] = y.im[i] * s; }
  return out;
}

OhfCx ohf_audio_to_baseband(OhfArena *a, const double *audio, int n, double fsAudio, double carrierHz) {
  if (n <= 0 || fsAudio < 7500) return ohf_cx(a, 0);
  int nFft = next_pow2(n + 512);
  double *ar = calloc(nFft, sizeof(double)), *ai = calloc(nFft, sizeof(double));
  if (!ar || !ai) abort();
  memcpy(ar, audio, sizeof(double) * n);
  ohf_fft_pow2(ar, ai, nFft, false);
  for (int k = 1; k < nFft / 2; k++) { ar[k] *= 2; ai[k] *= 2; }
  for (int k = nFft / 2 + 1; k < nFft; k++) { ar[k] = 0; ai[k] = 0; }
  ohf_fft_pow2(ar, ai, nFft, true);
  OhfCx z = ohf_cx(a, n);
  double w = -TWO_PI * carrierHz / fsAudio;
  for (int i = 0; i < n; i++) {
    double c = cos(w * i), s = sin(w * i);
    z.re[i] = ar[i] * c - ai[i] * s; z.im[i] = ar[i] * s + ai[i] * c;
  }
  free(ar); free(ai);
  return ohf_resample_fft_arbitrary(a, z, fsAudio, FS);
}

/* Streaming real audio → complex 19.2 kHz baseband around carrierHz */
static long long gcd_ll(double a, double b) {
  long long x = llround(a), y = llround(b);
  while (y) { long long t = x % y; x = y; y = t; }
  return x;
}
typedef struct {
  double fs, carrierHz;
  int up, down, T;
  double *hp;                           /* up × T */
  double delayAudio;
  double *xr, *xi; int xlen;            /* history, mixed */
  long long x0, nIn, nOut;
  double w; long long period;
  double *ct, *st;                      /* cos, sin(w·ph) for ph < period */
} BbStream;

static void bbs_init(BbStream *b, double fsAudio, double carrierHz) {
  memset(b, 0, sizeof *b);
  long long g = gcd_ll(FS, fsAudio);
  b->fs = fsAudio; b->up = (int)(llround(FS) / g); b->down = (int)(llround(fsAudio) / g); b->carrierHz = carrierHz;
  double fHi = fsAudio * b->up, df = 240, A = 60, beta = 0.1102 * (A - 8.7);
  int nt = (int)ceil((A - 7.95) / (2.285 * 2 * M_PI * df / fHi)) + 1;
  nt += b->up - (nt % b->up);
  if (!(nt & 1)) nt += b->up;
  double *h = calloc(nt, sizeof(double));
  if (!h) abort();
  ohf_kaiser_lpf(1510 / fHi, nt, beta, h);
  b->T = nt / b->up;
  b->hp = calloc((size_t)b->up * b->T, sizeof(double));
  for (int p = 0; p < b->up; p++) for (int t = 0; t < b->T; t++) b->hp[p * b->T + t] = h[p + t * b->up] * b->up;
  free(h);
  b->delayAudio = (nt - 1) / 2.0 / b->up;
  b->w = -TWO_PI * carrierHz / fsAudio;
  long long gc = gcd_ll(fsAudio, carrierHz);
  b->period = gc ? llround(fsAudio / (double)gc) : 0;
  if (fabs(carrierHz - round(carrierHz)) > 1e-9 || b->period > (1 << 20)) b->period = 0;
  if (b->period) {
    b->ct = malloc(sizeof(double) * (size_t)b->period); b->st = malloc(sizeof(double) * (size_t)b->period);
    if (!b->ct || !b->st) abort();
    for (long long ph = 0; ph < b->period; ph++) { b->ct[ph] = cos(b->w * ph); b->st[ph] = sin(b->w * ph); }
  }
}
static void bbs_free(BbStream *b) { free(b->hp); free(b->xr); free(b->xi); free(b->ct); free(b->st); memset(b, 0, sizeof *b); }

/* returns the new complex samples (malloc'd re/im into *out) */
static int bbs_push(BbStream *b, const double *x, int n, double **outRe, double **outIm) {
  int keep = b->T + 2, old = b->xlen - imax(0, b->xlen - keep);
  double *xr = malloc(sizeof(double) * (old + n)), *xi = malloc(sizeof(double) * (old + n));
  if (!xr || !xi) abort();
  if (old) { memcpy(xr, b->xr + b->xlen - old, sizeof(double) * old); memcpy(xi, b->xi + b->xlen - old, sizeof(double) * old); }
  b->x0 = b->nIn - old;
  if (b->period) {
    long long ph = b->nIn % b->period;
    for (int i = 0; i < n; i++) {
      xr[old + i] = x[i] * b->ct[ph]; xi[old + i] = x[i] * b->st[ph];
      if (++ph == b->period) ph = 0;
    }
  } else
    for (int i = 0; i < n; i++) {
      long long k = b->nIn + i;
      double c = cos(b->w * k), sn = sin(b->w * k);
      xr[old + i] = x[i] * c; xi[old + i] = x[i] * sn;
    }
  b->nIn += n;
  free(b->xr); free(b->xi);
  b->xr = xr; b->xi = xi; b->xlen = old + n;
  long long last = ((b->nIn - 1) * b->up) / b->down;
  int cnt = (int)(last - b->nOut + 1 > 0 ? last - b->nOut + 1 : 0);
  double *orr = malloc(sizeof(double) * (cnt ? cnt : 1)), *oi = malloc(sizeof(double) * (cnt ? cnt : 1));
  if (!orr || !oi) abort();
  int T = b->T, q = 0;
  /* four outputs at once: eight sums in flight, each in its own order (one
   * at a time the adds' latency was the cost) */
  while (q < cnt) {
    if (q + 4 <= cnt) {
      long long j[4]; const double *h[4]; bool whole = true;
      for (int l = 0; l < 4; l++) {
        long long m = (b->nOut + q + l) * b->down;
        int ph = (int)(m % b->up);
        j[l] = (m - ph) / b->up - b->x0;
        h[l] = b->hp + ph * T;
        if (j[l] < T - 1) whole = false;
      }
      if (whole) {
        const double *h0 = h[0], *h1 = h[1], *h2 = h[2], *h3 = h[3];
        const double *a0 = xr + j[0], *a1 = xr + j[1], *a2 = xr + j[2], *a3 = xr + j[3];
        const double *c0 = xi + j[0], *c1 = xi + j[1], *c2 = xi + j[2], *c3 = xi + j[3];
        double r0 = 0, r1 = 0, r2 = 0, r3 = 0, i0 = 0, i1 = 0, i2 = 0, i3 = 0;
        for (int t = 0; t < T; t++) {
          r0 += h0[t] * a0[-t]; i0 += h0[t] * c0[-t];
          r1 += h1[t] * a1[-t]; i1 += h1[t] * c1[-t];
          r2 += h2[t] * a2[-t]; i2 += h2[t] * c2[-t];
          r3 += h3[t] * a3[-t]; i3 += h3[t] * c3[-t];
        }
        orr[q] = r0; oi[q] = i0; orr[q + 1] = r1; oi[q + 1] = i1;
        orr[q + 2] = r2; oi[q + 2] = i2; orr[q + 3] = r3; oi[q + 3] = i3;
        q += 4;
        continue;
      }
    }
    long long m = (b->nOut + q) * b->down;
    int ph = (int)(m % b->up);
    long long j = (m - ph) / b->up - b->x0;
    const double *hp = b->hp + ph * T;
    double sr = 0, si = 0;
    for (int t = 0; t < T; t++) { long long jj = j - t; if (jj < 0) break; sr += hp[t] * xr[jj]; si += hp[t] * xi[jj]; }
    orr[q] = sr; oi[q] = si;
    q++;
  }
  b->nOut += cnt;
  *outRe = orr; *outIm = oi;
  return cnt;
}

/* ── channel busy detector (rig_io.ChannelBusyDetector, simplified) ─────── */
typedef struct {
  double fs; int block;
  double offsetDb; int votesNeeded, votesWindow;
  bool haveFloor; double floor;
  double acc; int cnt;
  int votes[16], nvotes;
  double hangUntil, t, lastDb;
} Busy;
static void busy_init(Busy *b, double fs, double offsetDb) {
  memset(b, 0, sizeof *b);
  b->fs = fs; b->block = (int)ohf_jsround(0.1 * fs);
  b->offsetDb = offsetDb; b->votesNeeded = 5; b->votesWindow = 7; b->lastDb = -120;
}
static void busy_push(Busy *b, const double *x, int n) {
  for (int i = 0; i < n; i++) {
    b->acc += x[i] * x[i]; b->cnt++;
    if (b->cnt >= b->block) {
      double db = 10 * log10(b->acc / b->cnt + 1e-20);
      b->acc = 0; b->cnt = 0; b->t += b->block / b->fs; b->lastDb = db;
      if (db < -100) continue;
      if (!b->haveFloor) { b->floor = db; b->haveFloor = true; }
      b->floor = db < b->floor ? b->floor + 0.3 * (db - b->floor) : b->floor + 0.01 * (db - b->floor);
      int hot = db > b->floor + 6 + b->offsetDb;
      if (b->nvotes == b->votesWindow) { memmove(b->votes, b->votes + 1, sizeof(int) * (b->nvotes - 1)); b->nvotes--; }
      b->votes[b->nvotes++] = hot;
      int s = 0; for (int k = 0; k < b->nvotes; k++) s += b->votes[k];
      if (s >= b->votesNeeded) b->hangUntil = b->t + 1.5;
    }
  }
}
static bool busy_is(const Busy *b) { return b->t < b->hangUntil; }
static void busy_reset_transient(Busy *b) { b->nvotes = 0; b->acc = 0; b->cnt = 0; }

/* ── a growing audio buffer (logical [off, off+len)) ────────────────────── */
typedef struct { double *d; int off, len, cap; } DBuf;
static void dbuf_append(DBuf *b, const double *x, int n) {
  if (b->off + b->len + n > b->cap) {
    if (b->off) { memmove(b->d, b->d + b->off, sizeof(double) * b->len); b->off = 0; }
    if (b->len + n > b->cap) {
      int cap = imax(b->cap * 2, b->len + n + 4096);
      b->d = realloc(b->d, sizeof(double) * cap);
      if (!b->d) abort();
      b->cap = cap;
    }
  }
  memcpy(b->d + b->off + b->len, x, sizeof(double) * n);
  b->len += n;
}
static void dbuf_drop(DBuf *b, int k) { if (k > b->len) k = b->len; b->off += k; b->len -= k; if (!b->len) b->off = 0; }
static double *dbuf_ptr(DBuf *b) { return b->d ? b->d + b->off : NULL; }

/* ── streaming burst detector (rig_io.StreamingBurstDetector) ───────────── */
#define NARROW_MAX_CADENCE 0.75
#define WIDE_SCAN_SEC 0.74

typedef struct {
  double fs, carrierHz, maxCfo;
  int step, everyN;
  bool enableWide, enableNarrow;
  DBuf buf; long long bufStart;
  int sinceScan, scanCount;
  bool active, activeNarrow, headerParsed, headerOk;
  bool ssFastChecked, ssRobustChecked;  /* v0.6.1: the early Short-SACK looks, once each a burst */
  long long burstStart, payStart, targetEnd, ignoreBefore;
  double activeCfo;
} SDet;

static void sdet_init(SDet *d, double fs, double carrierHz, double maxCfo, double scanIntervalSec, int checkNarrowEvery,
                      bool enableWide, bool enableNarrow) {
  memset(d, 0, sizeof *d);
  d->fs = fs; d->carrierHz = carrierHz; d->maxCfo = maxCfo > 0 ? maxCfo : 250;
  d->step = imax(1, (int)ohf_jsround((scanIntervalSec > 0 ? scanIntervalSec : 0.25) * fs));
  d->everyN = imax(1, checkNarrowEvery > 0 ? checkNarrowEvery : 2);
  d->enableWide = enableWide; d->enableNarrow = enableNarrow;
  if (enableNarrow) d->everyN = imin(d->everyN, imax(1, (int)floor(NARROW_MAX_CADENCE / (d->step / fs) + 1e-9)));
}
static void sdet_reset(SDet *d) {
  long long a = d->bufStart + d->buf.len;
  d->bufStart = a > d->ignoreBefore ? a : d->ignoreBefore;
  d->buf.len = 0; d->buf.off = 0;
  d->ignoreBefore = d->bufStart; d->sinceScan = 0; d->active = false; d->headerParsed = false;
  d->ssFastChecked = d->ssRobustChecked = false;
}

static bool try_hdr(OhfArena *a, OhfCx bb, OhfGeom g, int nBlock, double pStart, double cfo, OhfHdr *hdr) {
  OhfCx c1 = rotate(a, bb, cfo, FS);
  LazyMF *mf = lazymf(a, c1, g.sps, g.alpha);
  double st = refine_earliest_path(a, mf, pStart, g.hdrBlocks, g.nData, g.nUw, g.sps, g.lPre, g.lPost);
  Track trk = track_cfo_sro(a, mf, st, g.hdrBlocks, g.nData, g.nUw, g.baud);
  LazyMF *m2 = mf;
  if (trk.coherence >= 0.70 || fabs(trk.fineCfoHz) < 1.2) m2 = lazymf(a, rotate(a, c1, trk.fineCfoHz, FS), g.sps, g.alpha);
  OhfCx hs = sample_symbols(a, m2, st, g.nUw + g.hdrBlocks * nBlock, g.sps);
  EqDec r = equalize_and_decode(a, hs, g.hdrBlocks, g.nData, g.nUw, g.lPre, g.lPost, "pi2_bpsk", "1/4", 1, 0, 2, 20, 0, NULL);
  uint8_t raw[18];
  ohf_bits_to_bytes(r.bits, 144, raw);
  return ohf_unpack_header(raw, hdr);
}

/* StreamingBurstDetector::try_early_short_sack (v0.6.1): a Compact Short-SACK ends after 8 (fast) or
 * 12 (robust) narrow blocks — decoded there it is emitted at once, not after the 24 header blocks it
 * does not have (a slot waiting for them could miss the data burst that follows it 0.68 s later) */
static bool sdet_try_ssack(SDet *d, bool robust) {
  OhfGeom g = ohf_mode_geom(true);
  const int nBlock = g.nData + g.nUw, nBlk = robust ? OHF_SSACK_ROBUST_BLOCKS : OHF_SSACK_FAST_BLOCKS;
  const long long ssEnd = d->payStart + (long long)ceil((g.nUw + nBlk * nBlock + 32) / (double)g.baud * d->fs);
  if (d->bufStart + d->buf.len < ssEnd) return false;
  if (robust) d->ssRobustChecked = true;
  else d->ssFastChecked = true;
  int s0 = (int)(d->burstStart - d->bufStart > 0 ? d->burstStart - d->bufStart : 0);
  int s1 = (int)(ssEnd - d->bufStart < d->buf.len ? ssEnd - d->bufStart : d->buf.len);
  if (s1 <= s0) return false;
  int pad = (int)floor(0.05 * d->fs), segN = s1 - s0 + 2 * pad;
  OhfArena *a = ohf_arena_new();
  double *seg = OA_NEW(a, double, segN);
  memcpy(seg + pad, dbuf_ptr(&d->buf) + s0, sizeof(double) * (s1 - s0));
  OhfCx bb = ohf_audio_to_baseband(a, seg, segN, d->fs, d->carrierHz);
  double payBb = (double)((d->payStart - (d->bufStart + s0)) + pad) * (FS / d->fs);
  OhfCx c1 = rotate(a, bb, d->activeCfo, FS);
  LazyMF *mf = lazymf(a, c1, g.sps, g.alpha);
  double st = refine_earliest_path(a, mf, payBb, nBlk, g.nData, g.nUw, g.sps, g.lPre, g.lPost);
  Track trk = track_cfo_sro(a, mf, st, nBlk, g.nData, g.nUw, g.baud);
  if (trk.coherence >= 0.70 || fabs(trk.fineCfoHz) < 1.2) mf = lazymf(a, rotate(a, c1, trk.fineCfoHz, FS), g.sps, g.alpha);
  const int need = g.nUw + nBlk * nBlock;
  OhfCx syms = sample_symbols(a, mf, st, need, g.sps);
  OhfShortSack ss;
  double snr, evm;
  const bool ok = ssack_from_syms(a, syms, robust, 20, &ss, &snr, &evm);
  ohf_arena_free(a);
  if (!ok) return false;
  d->headerParsed = true; d->headerOk = true;
  d->targetEnd = d->payStart + (long long)ceil(((need + 36) / (double)g.baud + 0.06) * d->fs);
  return true;
}

static void sdet_parse_header_end(SDet *d) {
  if (d->activeNarrow) {
    if (!d->ssFastChecked && sdet_try_ssack(d, false)) return;
    if (!d->ssRobustChecked && sdet_try_ssack(d, true)) return;
  }
  OhfGeom g = ohf_mode_geom(d->activeNarrow);
  int nBlock = g.nData + g.nUw;
  long long hdrEnd = d->payStart + (long long)ceil((g.nUw + g.hdrBlocks * nBlock + 32) / (double)g.baud * d->fs);
  if (d->bufStart + d->buf.len < hdrEnd) return;
  int s0 = (int)(d->burstStart - d->bufStart > 0 ? d->burstStart - d->bufStart : 0);
  int s1 = (int)(hdrEnd - d->bufStart < d->buf.len ? hdrEnd - d->bufStart : d->buf.len);
  int pad = (int)floor(0.05 * d->fs);
  int segN = s1 - s0 + 2 * pad;
  OhfArena *a = ohf_arena_new();
  double *seg = OA_NEW(a, double, segN);
  if (s1 > s0) memcpy(seg + pad, dbuf_ptr(&d->buf) + s0, sizeof(double) * (s1 - s0));
  OhfCx bb = ohf_audio_to_baseband(a, seg, segN, d->fs, d->carrierHz);
  double payBb = (double)((d->payStart - (d->bufStart + s0)) + pad) * (FS / d->fs);
  OhfHdr hdr;
  bool ok = try_hdr(a, bb, g, nBlock, payBb, d->activeCfo, &hdr);
  if (!ok) {
    OhfSync rs = ohf_acquire_preamble(a, bb, d->activeNarrow, d->maxCfo, 24);
    if (rs.detected) {
      payBb = rs.payloadStart;
      d->payStart = (d->bufStart + s0) + (long long)ohf_jsround(payBb * (d->fs / FS)) - pad;
      d->activeCfo = rs.cfoHz;
      ok = try_hdr(a, bb, g, nBlock, payBb, d->activeCfo, &hdr);
    }
  }
  d->headerParsed = true; d->headerOk = ok;
  if (ok) {
    /* v0.6.1: a split-geometry gear's payload blocks are longer than the header's */
    const int payNData = (hdr.isBeacon || hdr.nPayloadBlocks == 0 || !d->activeNarrow) ? g.nData : ohf_payload_geom(hdr.gearIdx).nData;
    const int totSyms = g.nUw + g.hdrBlocks * nBlock + hdr.nPayloadBlocks * (payNData + g.nUw) + 36;
    d->targetEnd = d->payStart + (long long)ceil((totSyms / (double)g.baud + 0.08) * d->fs);
  } else d->targetEnd = hdrEnd;
  ohf_arena_free(a);
}

typedef struct { OhfCx bb; double carrierHz, delayAudio; bool have; SpecWin win; } Shared;

static void pkt_add(OhfPacket **out, int *count, OhfPacket p) {
  *out = realloc(*out, sizeof(OhfPacket) * (*count + 1));
  if (!*out) abort();
  (*out)[(*count)++] = p;
}

static void sdet_push(SDet *d, const double *c, int n, Shared *shared, bool skipIdle, OhfPacket **out, int *count) {
  if (!n) return;
  dbuf_append(&d->buf, c, n);
  d->sinceScan += n;
  if (!d->active) {
    int maxIdle = (int)floor(1.85 * d->fs);
    if (d->buf.len > maxIdle) { int drop = d->buf.len - maxIdle; dbuf_drop(&d->buf, drop); d->bufStart += drop; }
  }
  if (d->active) {
    if (!d->headerParsed) sdet_parse_header_end(d);
    long long curEnd = d->bufStart + d->buf.len;
    if (curEnd >= d->targetEnd) {
      int s0 = (int)(d->burstStart - d->bufStart > 0 ? d->burstStart - d->bufStart : 0);
      int s1 = (int)(d->targetEnd - d->bufStart < d->buf.len ? d->targetEnd - d->bufStart : d->buf.len);
      int pad = (int)floor(0.1 * d->fs);
      OhfPacket p;
      memset(&p, 0, sizeof p);
      p.n = s1 - s0 + 2 * pad;
      p.samples = calloc(p.n, sizeof(double));
      if (!p.samples) abort();
      if (s1 > s0) memcpy(p.samples + pad, dbuf_ptr(&d->buf) + s0, sizeof(double) * (s1 - s0));
      p.fsHz = d->fs; p.carrierHz = d->carrierHz; p.narrow = d->activeNarrow; p.headerPrecheckOk = d->headerOk;
      p.startAbs = d->bufStart + s0 - pad;
      pkt_add(out, count, p);
      d->ignoreBefore = d->targetEnd - (long long)floor(0.05 * d->fs);
      int keep = imax(0, s1 - (int)floor(0.15 * d->fs));
      dbuf_drop(&d->buf, keep); d->bufStart += keep;
      d->active = false; d->headerParsed = false; d->sinceScan = 0;
      d->ssFastChecked = d->ssRobustChecked = false;
    }
    return;
  }
  if (skipIdle) { if (d->sinceScan >= d->step) d->sinceScan = 0; return; }
  if (d->sinceScan < d->step || d->buf.len < (int)floor(0.45 * d->fs)) return;
  d->sinceScan = 0; d->scanCount++;
  bool doNarrow = d->enableNarrow && (d->scanCount % d->everyN == 0);
  if (!d->enableWide && !doNarrow) return;
  bool wideOnly = d->enableWide && !doNarrow;
  double target = wideOnly ? WIDE_SCAN_SEC : 1.55;
  OhfArena *a = ohf_arena_new();
  OhfCx bb;
  long long scanStart;
  int segLen, winSb = 0;
  bool useWin = false;
  double winShift = 0;
  if (shared && shared->have && shared->bb.n) {
    OhfCx src = shared->bb;
    if (wideOnly) { int mx = (int)ohf_jsround(target * FS); if (src.n > mx) src = ohf_cx_view(src, src.n - mx, src.n); }
    double shift = d->carrierHz - shared->carrierHz;
    /* a narrow slot on the full window: the window's spectrum, shifted */
    if (!d->enableWide && !wideOnly && src.n == shared->bb.n && (winSb = specwin_bins(&shared->win, shift)) != INT_MIN) {
      useWin = true; winShift = shift; bb = src;
    } else bb = fabs(shift) < 1e-6 ? src : rotate(a, src, shift, FS);
    segLen = (int)ohf_jsround(bb.n * (d->fs / FS));
    scanStart = (d->bufStart + d->buf.len) - segLen - (long long)ohf_jsround(shared->delayAudio);
  } else {
    segLen = imin(d->buf.len, (int)floor(target * d->fs));
    int off = d->buf.len - segLen;
    bb = ohf_audio_to_baseband(a, dbuf_ptr(&d->buf) + off, segLen, d->fs, d->carrierHz);
    scanStart = d->bufStart + off;
  }
  OhfSync sync; bool have = false;
  if (d->enableWide) {
    int mx = (int)ohf_jsround(WIDE_SCAN_SEC * FS);
    OhfCx bw = bb;
    long long trim = 0;
    if (bb.n > mx) { bw = ohf_cx_view(bb, bb.n - mx, bb.n); trim = (long long)ohf_jsround((bb.n - mx) * (d->fs / FS)); }
    OhfSync sw = ohf_acquire_preamble(a, bw, false, d->maxCfo, 28);
    if (sw.detected) { sync = sw; have = true; scanStart += trim; }
  }
  if (!have && doNarrow && segLen >= (int)floor(1.1 * d->fs)) {
    OhfSync sn = useWin ? acquire(a, bb, &shared->win, winSb, winShift, true, d->maxCfo, 28)
                        : ohf_acquire_preamble(a, bb, true, d->maxCfo, 28);
    if (sn.detected) { sync = sn; have = true; }
  }
  if (have) {
    double scale = d->fs / FS;
    int spsM = sync.narrow ? 48 : 8;
    long long preStartAbs = scanStart + (long long)ohf_jsround((sync.payloadStart - 256.0 * spsM) * scale);
    long long payAbs = scanStart + (long long)ohf_jsround(sync.payloadStart * scale), curEnd = d->bufStart + d->buf.len;
    long long edge = (long long)floor((sync.narrow ? 0.08 : 0.03) * d->fs);
    if (payAbs > curEnd - edge) { if (sync.narrow && d->everyN > 1) d->scanCount--; ohf_arena_free(a); return; }
    if (preStartAbs >= d->ignoreBefore) {
      d->active = true; d->headerParsed = false; d->activeNarrow = sync.narrow; d->activeCfo = sync.cfoHz;
      d->ssFastChecked = d->ssRobustChecked = false;
      long long bs = preStartAbs - (long long)floor(0.1 * d->fs);
      d->burstStart = bs > d->bufStart ? bs : d->bufStart;
      d->payStart = payAbs;
      d->targetEnd = payAbs + (long long)ohf_jsround((sync.narrow ? 5.5 : 2.2) * d->fs);
      ohf_arena_free(a);
      sdet_parse_header_end(d);
      return;
    }
  }
  ohf_arena_free(a);
}

/* rig_io.MultiSlotBurstDetector: wide at 1500 Hz + 500 Hz slots, one shared baseband per tick */
struct OhfMultiDet {
  double fs, wideHz;
  int nSlots; double slots[OHF_MAX_NARROW_SLOTS + 1];
  int step;
  long long sharedLen; int sinceScan;
  Busy busy;
  BbStream bbs;
  double *bbr, *bbi; int bbn;           /* the last 1.85 s of baseband */
  SDet *dets; int ndet;
  double scanInterval, maxCfo, busyOffset; bool enableWide;
};

static void mdet_build(OhfMultiDet *m) {
  double si = m->scanInterval, maxCfo = m->maxCfo;
  m->dets = calloc(m->nSlots + 3, sizeof(SDet));
  if (!m->dets) abort();
  m->ndet = 0;
  if (!m->nSlots) {
    sdet_init(&m->dets[m->ndet++], m->fs, m->wideHz, maxCfo > 0 ? maxCfo : 250, si, 0, m->enableWide, true);
  } else {
    if (m->enableWide) sdet_init(&m->dets[m->ndet++], m->fs, m->wideHz, maxCfo > 0 ? maxCfo : 250, si, 0, true, false);
    int ni = 0;
    bool near = false;
    for (int i = 0; i <= m->nSlots; i++) {
      double hz;
      if (i < m->nSlots) { hz = m->slots[i]; if (fabs(hz - m->wideHz) <= 50) near = true; }
      else { if (near) break; hz = m->wideHz; }
      SDet *d = &m->dets[m->ndet++];
      sdet_init(d, m->fs, hz, dmin(120, maxCfo > 0 ? maxCfo : 120), si, 2, false, true);
      d->scanCount = ni % d->everyN; ni++;
    }
  }
}

OhfMultiDet *ohf_mdet_new(double fs, double wideHz, const double *slots, int nSlots, bool enableWide,
                          double maxCfo, double scanIntervalSec, double busyOffsetDb) {
  OhfMultiDet *m = calloc(1, sizeof(OhfMultiDet));
  if (!m) abort();
  m->fs = fs; m->wideHz = wideHz > 0 ? wideHz : OHF_CARRIER_HZ;
  if (nSlots > OHF_MAX_NARROW_SLOTS) nSlots = OHF_MAX_NARROW_SLOTS;
  m->nSlots = nSlots > 0 ? nSlots : 0;
  for (int i = 0; i < m->nSlots; i++) m->slots[i] = slots[i];
  m->scanInterval = scanIntervalSec > 0 ? scanIntervalSec : 0.35;
  m->step = imax(1, (int)ohf_jsround(m->scanInterval * fs));
  m->maxCfo = maxCfo; m->busyOffset = busyOffsetDb; m->enableWide = enableWide;
  busy_init(&m->busy, fs, busyOffsetDb);
  bbs_init(&m->bbs, fs, m->wideHz);
  mdet_build(m);
  return m;
}
void ohf_mdet_free(OhfMultiDet *m) {
  if (!m) return;
  for (int i = 0; i < m->ndet; i++) free(m->dets[i].buf.d);
  free(m->dets); bbs_free(&m->bbs); free(m->bbr); free(m->bbi); free(m);
}
void ohf_mdet_reset(OhfMultiDet *m) {
  m->sharedLen = 0; m->sinceScan = 0; busy_reset_transient(&m->busy);
  bbs_free(&m->bbs); bbs_init(&m->bbs, m->fs, m->wideHz);
  free(m->bbr); free(m->bbi); m->bbr = m->bbi = NULL; m->bbn = 0;
  for (int i = 0; i < m->ndet; i++) { sdet_reset(&m->dets[i]); m->dets[i].bufStart = 0; m->dets[i].ignoreBefore = 0; }
}
bool ohf_mdet_active(const OhfMultiDet *m) { for (int i = 0; i < m->ndet; i++) if (m->dets[i].active) return true; return false; }
bool ohf_mdet_busy(const OhfMultiDet *m) { return ohf_mdet_active(m) || busy_is(&m->busy); }
void ohf_mdet_levels(const OhfMultiDet *m, double *levelDb, double *floorDb, bool *channelBusy) {
  *levelDb = m->busy.lastDb; *floorDb = m->busy.haveFloor ? m->busy.floor : -120; *channelBusy = busy_is(&m->busy);
}
void ohf_packets_free(OhfPacket *p, int n) {
  for (int i = 0; i < n; i++) free(p[i].samples);
  free(p);
}

static int mdet_push1(OhfMultiDet *m, const double *c, int n, bool skipIdle, OhfPacket **out, int count) {
  if (skipIdle) m->busy.t += n / m->fs;
  else busy_push(&m->busy, c, n);
  long long maxKeep = (long long)floor(1.85 * m->fs);
  m->sharedLen += n;
  if (m->sharedLen > maxKeep) m->sharedLen = maxKeep;
  m->sinceScan += n;
  double *nr, *ni;
  int nn = bbs_push(&m->bbs, c, n, &nr, &ni);
  int keepBb = (int)floor(1.85 * FS), oldBb = imin(m->bbn, imax(0, keepBb - nn));
  double *br = malloc(sizeof(double) * (oldBb + nn + 1)), *bi = malloc(sizeof(double) * (oldBb + nn + 1));
  if (!br || !bi) abort();
  if (oldBb) { memcpy(br, m->bbr + m->bbn - oldBb, sizeof(double) * oldBb); memcpy(bi, m->bbi + m->bbn - oldBb, sizeof(double) * oldBb); }
  if (nn) { memcpy(br + oldBb, nr, sizeof(double) * nn); memcpy(bi + oldBb, ni, sizeof(double) * nn); }
  free(nr); free(ni); free(m->bbr); free(m->bbi);
  m->bbr = br; m->bbi = bi; m->bbn = oldBb + nn;
  bool wideActive = false;
  for (int i = 0; i < m->ndet; i++) if (m->dets[i].active && m->dets[i].enableWide) wideActive = true;
  Shared sh = { { 0 }, 0, 0, false, { { 0 }, 0, NULL, 0 } };
  if (!skipIdle && m->sharedLen >= (long long)floor(0.45 * m->fs)) {
    bool anyN = false, anyW = false;
    for (int i = 0; i < m->ndet; i++) {
      SDet *d = &m->dets[i];
      if (d->active || d->sinceScan + n < d->step) continue;
      if (d->enableWide) anyW = true;
      if (d->enableNarrow && !wideActive && ((d->scanCount + 1) % d->everyN == 0)) anyN = true;
    }
    if (anyW || anyN) {
      double target = anyN ? 1.55 : WIDE_SCAN_SEC;
      int len = imin(m->bbn, (int)ohf_jsround(target * FS));
      OhfCx all = { m->bbr, m->bbi, m->bbn };
      sh.bb = ohf_cx_view(all, m->bbn - len, m->bbn);
      sh.carrierHz = m->wideHz; sh.delayAudio = m->bbs.delayAudio; sh.have = true; sh.win.bb = sh.bb;
      m->sinceScan = 0;
    }
  }
  int before = count;
  for (int i = 0; i < m->ndet; i++) {
    SDet *d = &m->dets[i];
    sdet_push(d, c, n, sh.have ? &sh : NULL, skipIdle || (wideActive && !d->enableWide), out, &count);
  }
  specwin_free(&sh.win);
  if (m->nSlots && count > before) {
    /* activeN + the valid narrow packets: their carriers */
    double validN[64]; int nv = 0;
    for (int i = before; i < count && nv < 64; i++) if ((*out)[i].narrow && (*out)[i].headerPrecheckOk) validN[nv++] = (*out)[i].carrierHz;
    bool anyActiveN = false;
    for (int i = 0; i < m->ndet; i++) {
      SDet *d = &m->dets[i];
      if (d->active && d->enableNarrow && !d->enableWide) {
        anyActiveN = true;
        if ((!d->headerParsed || d->headerOk) && nv < 64) validN[nv++] = d->carrierHz;
      }
    }
    bool nBusy = nv > 0 || anyActiveN;
    int w = before;
    for (int i = before; i < count; i++) {
      OhfPacket *p = &(*out)[i];
      bool drop = (nBusy && !p->narrow && !p->headerPrecheckOk);
      if (!drop && p->narrow && !p->headerPrecheckOk)
        for (int k = 0; k < nv; k++) if (fabs(validN[k] - p->carrierHz) > 1) { drop = true; break; }
      if (drop) free(p->samples);
      else (*out)[w++] = *p;
    }
    count = w;
  }
  return count;
}

int ohf_mdet_push(OhfMultiDet *m, const double *c, int n, bool skipIdle, OhfPacket **out, int count) {
  if (n <= 0) return count;
  if (n > m->step) {
    for (int i = 0; i < n; i += m->step) count = mdet_push1(m, c + i, imin(m->step, n - i), skipIdle, out, count);
    return count;
  }
  return mdet_push1(m, c, n, skipIdle, out, count);
}
