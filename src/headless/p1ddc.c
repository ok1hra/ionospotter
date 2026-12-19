/* p1ddc.c — the shared IQ's virtual DDC (p1ddc.h, docs/SHARE.md).
 *
 * Frame k (the band's samples [k·l, k·l + nf)): X = FFT_nf, × the band's
 * edge (zero-phase, real) = xb. A receiver shift_hz off the band's centre:
 * ks = the shift in whole bins (Δ = rb/nf = rc/m: the same spacing on both
 * grids), Y[p] = xb[p + ks] · hc[p] for the client's bins p ∈ [−m/2, m/2)
 * — zero where p + ks leaves the band's bins (no wrap) —, z = IFFT_m(Y).
 * The circular convolution's valid outputs are the band positions
 * [k·l + o, k·l + o + l) (both filters' half-lengths before and after),
 * the client positions [k·lc + oc, …): out[j] = z[oc + j] · e^{iθ}, with
 * θ = −2π·shift·N/rc + 2π·ks·(oc + j)/m for the absolute client position
 * N: the tone at the band's f comes out as A·Hb(f)·Hc(f − shift)·
 * e^{2πi(f − shift)N/rc} — at its own frequency, its phase the absolute
 * time's.
 *
 * Exact as overlap-save with two finite kernels but for two cuts made
 * where a filter is ≤ −102 dB: the band's bins end at ±rb/2 and the
 * client's at ±rc/2 (the gate: tones to ~1e-8).
 *
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "p1ddc.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../engine/fftw_lock.h"

extern double *fir_bandpass(int N, double f_low, double f_high, double samplerate, int wintype, int rtype,
                            double scale);

#define BAND_FC   0.46                    /* the band's edge: 0.45 flat, 0.47 gone (of rb)  */
#define CLIENT_FC 0.487                   /* the client's: 0.474 flat, 0.5 gone (of rc)     */
#define MIN_NF    1024
#define MAX_NF    65536
#define MIN_STEP  0.6                     /* a frame's step at least so much of the frame  */
#define EXACT_EVERY 256                   /* the phasor computed anew so often             */

/* the taps by WDSP (Blackman-Harris 4-term), unity at DC: the half from
 * the centre, h[0] the centre */
static double *taps_half(int n, double fc) {
  double *t = fir_bandpass(n, -fc, fc, 1.0, 0, 0, 1.0);
  double dc = 0;
  for (int i = 0; i < n; i++) { dc += t[i]; }
  const int m = (n - 1) / 2;
  double *h = g_new(double, m + 1);
  for (int i = 0; i <= m; i++) { h[i] = t[m + i] / dc; }
  free(t);
  return h;
}

static double response(const double *h, int m, double f) {
  double s = h[0];
  for (int t = 1; t <= m; t++) { s += 2 * h[t] * cos(2 * G_PI * f * t); }
  return s;
}

static gboolean rate_ok(guint r) { return r == 48000 || r == 96000 || r == 192000 || r == 384000; }

static gint64 floor_div(gint64 a, gint64 b) {
  gint64 q = a / b;
  if ((a % b) != 0 && ((a < 0) != (b < 0))) { q--; }
  return q;
}

static gint64 pos_mod(gint64 a, gint64 b) {
  const gint64 r = a % b;
  return r < 0 ? r + b : r;
}

static gint64 shift_bins(const SkimP1Ddc *d, gint64 shift_hz) {
  return floor_div(2 * shift_hz * (gint64)d->nf + d->rb, 2 * (gint64)d->rb);   /* rounded */
}

/* the kept taps (for the gains) beside the object */
typedef struct {
  SkimP1Ddc d;
  double   *band, *client;
} Ddc;

SkimP1Ddc *skim_p1ddc_new(guint rb, guint rc) {
  if (!rate_ok(rb) || !rate_ok(rc)) { return NULL; }
  const int mb = (SKIM_P1DDC_BAND_TAPS - 1) / 2, mc = (SKIM_P1DDC_CLIENT_TAPS - 1) / 2;
  /* both kernels' half-length in band samples: the client's is at rc */
  const guint tau = (guint)mb + (guint)ceil((double)mc * rb / rc);
  const guint o = (tau + 7u) & ~7u;
  guint nf = MIN_NF, l = 0;
  for (; nf <= MAX_NF; nf <<= 1) {
    const gint64 room = (gint64)nf - o - tau;
    l = room > 0 ? (guint)(room & ~(gint64)7) : 0;
    if (l >= MIN_STEP * nf) { break; }
  }
  if (nf > MAX_NF) { return NULL; }
  Ddc *x = g_new0(Ddc, 1);
  SkimP1Ddc *d = &x->d;
  d->rb = rb;
  d->rc = rc;
  d->nf = nf;
  d->l = l;
  d->o = o;
  d->m = (guint)((guint64)nf * rc / rb);
  d->lc = (guint)((guint64)l * rc / rb);
  d->oc = (guint)((guint64)o * rc / rb);
  g_assert(d->m >= (guint)SKIM_P1DDC_CLIENT_TAPS && d->oc + d->lc <= d->m);
  x->band = taps_half(SKIM_P1DDC_BAND_TAPS, BAND_FC);
  x->client = taps_half(SKIM_P1DDC_CLIENT_TAPS, CLIENT_FC);
  d->x = fftw_alloc_complex(nf);
  d->y = fftw_alloc_complex(d->m);
  d->z = fftw_alloc_complex(d->m);
  fftw_complex *xo = fftw_alloc_complex(nf);
  skim_fftw_lock();
  d->fwd = fftw_plan_dft_1d((int)nf, d->x, xo, FFTW_FORWARD, FFTW_ESTIMATE);
  d->inv = fftw_plan_dft_1d((int)d->m, d->y, d->z, FFTW_BACKWARD, FFTW_ESTIMATE);
  skim_fftw_unlock();
  /* the masks: the zero-phase taps around the circle, transformed (a real
   * even sequence: either direction, a real result) */
  memset(d->x, 0, sizeof(fftw_complex) * nf);
  d->x[0][0] = x->band[0];
  for (int t = 1; t <= mb; t++) { d->x[t][0] = d->x[nf - (guint)t][0] = x->band[t]; }
  fftw_execute_dft(d->fwd, d->x, xo);
  d->hb = g_new(double, nf);
  for (guint i = 0; i < nf; i++) { d->hb[i] = xo[i][0] / nf; }
  memset(d->y, 0, sizeof(fftw_complex) * d->m);
  d->y[0][0] = x->client[0];
  for (int t = 1; t <= mc; t++) { d->y[t][0] = d->y[d->m - (guint)t][0] = x->client[t]; }
  fftw_execute_dft(d->inv, d->y, d->z);
  d->hc = g_new(double, d->m);
  for (guint i = 0; i < d->m; i++) { d->hc[i] = d->z[i][0]; }
  fftw_free(xo);
  return d;
}

void skim_p1ddc_free(SkimP1Ddc *d) {
  if (!d) { return; }
  Ddc *x = (Ddc *)d;
  skim_fftw_lock();
  fftw_destroy_plan(d->fwd);
  fftw_destroy_plan(d->inv);
  skim_fftw_unlock();
  fftw_free(d->x);
  fftw_free(d->y);
  fftw_free(d->z);
  g_free(d->hb);
  g_free(d->hc);
  g_free(x->band);
  g_free(x->client);
  g_free(x);
}

gint64 skim_p1ddc_frame(const SkimP1Ddc *d, gint64 pos) { return floor_div(pos - d->oc, d->lc); }

void skim_p1ddc_spectrum(SkimP1Ddc *d, const float *in, fftw_complex *xb) {
  for (guint i = 0; i < d->nf; i++) {
    d->x[i][0] = in[2 * i];
    d->x[i][1] = in[2 * i + 1];
  }
  fftw_execute_dft(d->fwd, d->x, xb);
  for (guint i = 0; i < d->nf; i++) {
    xb[i][0] *= d->hb[i];
    xb[i][1] *= d->hb[i];
  }
}

void skim_p1ddc_out(SkimP1Ddc *d, const fftw_complex *xb, gint64 k, gint64 shift_hz, fftw_complex *out) {
  const gint64 nf = d->nf, m = d->m, rc = d->rc;
  const gint64 ks = shift_bins(d, shift_hz);
  /* Y[p] = xb[p + ks]·hc[p]: p over the client's bins, q = p + ks on the band's */
  const gint64 p_lo = MAX(-m / 2, -nf / 2 - ks), p_hi = MIN(m / 2, nf / 2 - ks);   /* [p_lo, p_hi) */
  memset(d->y, 0, sizeof(fftw_complex) * (gsize)m);
  for (gint64 p = p_lo; p < p_hi; p++) {
    const gint64 q = p + ks;
    const fftw_complex *s = &xb[q < 0 ? q + nf : q];
    const gsize i = (gsize)(p < 0 ? p + m : p);
    const double h = d->hc[i];
    d->y[i][0] = (*s)[0] * h;
    d->y[i][1] = (*s)[1] * h;
  }
  fftw_execute_dft(d->inv, d->y, d->z);
  /* θ(j) = −2π·shift·N/rc + 2π·ks·(oc + j)/m, N = k·lc + oc + j: its start
   * exact (whole numbers mod rc and m), its step δ */
  const gint64 n0 = k * (gint64)d->lc + d->oc;
  const double f0 = (double)((pos_mod(shift_hz, rc) * pos_mod(n0, rc)) % rc) / (double)rc;
  const double f1 = (double)((pos_mod(ks, m) * (gint64)d->oc) % m) / (double)m;
  const double th0 = 2 * G_PI * (f1 - f0);
  const double dl = -2 * G_PI * (double)(shift_hz * m - ks * rc) / ((double)rc * (double)m);
  const double sr = cos(dl), si = sin(dl);
  double pr = 1, pi = 0;
  for (guint j = 0; j < d->lc; j++) {
    if (j % EXACT_EVERY == 0) {
      const double th = th0 + dl * j;
      pr = cos(th);
      pi = sin(th);
    }
    const double *zz = d->z[d->oc + j];
    out[j][0] = zz[0] * pr - zz[1] * pi;
    out[j][1] = zz[0] * pi + zz[1] * pr;
    const double t = pr * sr - pi * si;
    pi = pr * si + pi * sr;
    pr = t;
  }
}

double skim_p1ddc_centre(const SkimP1Ddc *d, gint64 shift_hz) {
  return (double)shift_bins(d, shift_hz) * d->rb / d->nf;
}

double skim_p1ddc_units(const SkimP1Ddc *d, gboolean spectrum) {
  const double frames = (double)d->rb / d->l;
  if (spectrum) { return frames * (d->nf * log2(d->nf) + 3.0 * d->nf); }
  return frames * (d->m * log2(d->m) + 3.0 * d->m + d->lc);
}

double skim_p1ddc_band_gain(const SkimP1Ddc *d, double f_hz) {
  const Ddc *x = (const Ddc *)d;
  return response(x->band, (SKIM_P1DDC_BAND_TAPS - 1) / 2, f_hz / d->rb);
}

double skim_p1ddc_client_gain(const SkimP1Ddc *d, double g_hz) {
  const Ddc *x = (const Ddc *)d;
  return response(x->client, (SKIM_P1DDC_CLIENT_TAPS - 1) / 2, g_hz / d->rc);
}
