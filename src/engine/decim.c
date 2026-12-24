/* decim.c — see decim.h. The samples lie in M columns: column r holds
 * x[mM − r] for every m, so that with j = qM + r a step of the sum over j is
 * one straight run over the outputs.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "decim.h"

#include <stdlib.h>
#include <string.h>

#include "simd.h"

/* WDSP (vendor/wdsp) */
extern double *fir_bandpass(int N, double f_low, double f_high, double samplerate, int wintype,
                            int rtype, double scale);

struct _SkimDecim {
  guint   M, nc, n_out;
  guint   Q;                    /* rows of history                           */
  guint   stride;               /* a column's complex samples                */
  guint   fill;                 /* samples of the block that are in          */
  double *h;                    /* [nc]                                      */
  double *x;                    /* [M][stride] complex, row m at m + Q       */
};

SkimDecim *skim_decim_new(guint M, guint n_out, double out_rate, double fc, guint ncoef) {
  g_return_val_if_fail(M > 0 && n_out > 0 && n_out % 4 == 0, NULL);
  SkimDecim *d = g_new0(SkimDecim, 1);
  d->M = M;
  d->n_out = n_out;
  d->nc = ncoef + 1;                                  /* calc_resample's, L = 1 */
  d->Q = (d->nc + M - 1) / M;
  /* whole cache lines, an odd number of them: the columns' heads spread
   * over the cache's sets */
  d->stride = (d->Q + 1 + n_out + 3) / 4 * 4;
  if (d->stride / 4 % 2 == 0) { d->stride += 4; }
  d->x = g_aligned_alloc0((gsize)M * d->stride, 2 * sizeof(double), 64);
  const double fn = fc / ((double)M * out_rate);
  d->h = fir_bandpass((int)d->nc, -fn, fn, 1.0, 1, 0, 1.0);
  return d;
}

void skim_decim_free(SkimDecim *d) {
  if (!d)
    return;
  free(d->h);
  g_aligned_free(d->x);
  g_free(d);
}

/* Where the block's sample `fill` goes: column r = −fill mod M, row
 * ⌈fill / M⌉ (its column 0 returned). */
static double *place(const SkimDecim *d, guint *r) {
  *r = (d->M - d->fill % d->M) % d->M;
  return d->x + 2 * (gsize)((d->fill + d->M - 1) / d->M + d->Q);
}

void skim_decim_put(SkimDecim *d, const double *in, guint n) {
  guint r;
  double *row = place(d, &r);
  const gsize stride = d->stride;
  for (guint i = 0; i < n; i++) {
    double *o = row + 2 * r * stride;
    o[0] = in[2 * i];
    o[1] = in[2 * i + 1];
    if (r == 0) {
      r = d->M - 1;
      row += 2;
    } else {
      r--;
    }
  }
  d->fill += n;
}

void skim_decim_shift(SkimDecim *d, const float *iq, guint n, double ph[2],
                      const double step[2]) {
  guint r;
  double *row = place(d, &r);
  const gsize stride = d->stride;
  const guint last = d->M - 1;
  double pr = ph[0], pi = ph[1];
  const double sr = step[0], si = step[1];
  for (guint i = 0; i < n; i++) {
    const double re = iq[2 * i], im = iq[2 * i + 1];
    double *o = row + 2 * r * stride;
    o[0] = re * pr - im * pi;
    o[1] = re * pi + im * pr;
    const double p = pr * sr - pi * si;
    pi = pr * si + pi * sr;
    pr = p;
    if (r == 0) {
      r = last;
      row += 2;
    } else {
      r--;
    }
  }
  d->fill += n;
  ph[0] = pr;
  ph[1] = pi;
}

/* NV · 4 outputs from output o on. */
#define RUN(NV)                                                                \
  do {                                                                         \
    SkimV8d a[NV];                                                             \
    for (guint i = 0; i < NV; i++) { a[i] = (SkimV8d){ 0 }; }                  \
    const double *c = d->x + 2 * (gsize)(o + d->Q), *x = c;                    \
    guint r = 0;                                                               \
    for (guint j = 0; j < d->nc; j++) {                                        \
      const double h = d->h[j];                                                \
      _Pragma("GCC unroll 8")                                                  \
      for (guint i = 0; i < NV; i++) {                                         \
        SkimV8d v;                                                             \
        SKIM_LOAD(v, x + 8 * i);                                               \
        a[i] += h * v;                                                         \
      }                                                                        \
      if (++r == d->M) {                                                       \
        r = 0;                                                                 \
        c -= 2;                                                                \
        x = c;                                                                 \
      } else {                                                                 \
        x += 2 * (gsize)d->stride;                                             \
      }                                                                        \
    }                                                                          \
    _Pragma("GCC unroll 8")                                                    \
    for (guint i = 0; i < NV; i++) { SKIM_STORE(out + 2 * o + 8 * i, a[i]); }  \
    o += 4 * NV;                                                               \
  } while (0)

SKIM_CLONES
static void run(const SkimDecim *d, double *out) {
  guint o = 0;
  while (o + 20 <= d->n_out) { RUN(5); }
  while (o < d->n_out) { RUN(1); }
}

void skim_decim_run(SkimDecim *d, double *out) {
  run(d, out);
  for (guint r = 0; r < d->M; r++) {
    double *x = d->x + 2 * (gsize)r * d->stride;
    memmove(x, x + 2 * d->n_out, 2 * (gsize)(d->Q + 1) * sizeof(double));
  }
  d->fill = 0;
}
