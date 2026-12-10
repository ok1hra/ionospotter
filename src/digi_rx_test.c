/* digi_rx_test.c — gate digi-rx: the front end's sharp filter (digi_rx.c,
 * a partitioned FFT convolution since 2026-12-06) against what it replaced,
 * WDSP's create_resample at 12 k → 12 k with the same taps, sample for
 * sample on noise and tones, for each window the decoders use; and how much
 * faster it is.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <math.h>
#include <stdio.h>

#include "headless/digi_rx.h"

extern void *create_resample(int run, int size, double *in, double *out, int in_rate,
                             int out_rate, double fc, int ncoef, double gain);
extern int   xresample(void *a);
SkimDigiRx *skim_digi_rx_test_sharp_new(double fc);
void        skim_digi_rx_test_sharp(SkimDigiRx *rx, const double *in, double *out);

#define PB     120
#define BLOCKS 3000                      /* 30 s */

static int one(double lo, double hi) {
  const double fc = (hi - lo) / 2 + 60.0;
  double in[2 * PB], ref[2 * PB + 16], out[2 * PB];
  void *r = create_resample(1, PB, in, ref, SKIM_DIGI_RATE, SKIM_DIGI_RATE, fc, 800, 1.0);
  SkimDigiRx *s = skim_digi_rx_test_sharp_new(fc);
  GRand *g = g_rand_new_with_seed(7);
  double emax = 0, pw = 0, t_ref = 0, t_new = 0;
  guint64 n = 0;
  for (int b = 0; b < BLOCKS; b++) {
    for (int j = 0; j < PB; j++) {
      const double t = (double)(b * PB + j) / SKIM_DIGI_RATE;
      in[2 * j] = g_rand_double_range(g, -1, 1) + 3 * cos(2 * G_PI * 700 * t) +
                  (b > 1500 ? 50 * cos(2 * G_PI * 2300 * t) : 0);
      in[2 * j + 1] = g_rand_double_range(g, -1, 1) + 3 * sin(2 * G_PI * 700 * t);
    }
    gint64 t0 = g_get_monotonic_time();
    const int m = xresample(r);
    gint64 t1 = g_get_monotonic_time();
    skim_digi_rx_test_sharp(s, in, out);
    gint64 t2 = g_get_monotonic_time();
    t_ref += t1 - t0;
    t_new += t2 - t1;
    if (m != PB) { printf("FAIL resample gave %d\n", m); return 1; }
    for (int j = 0; j < 2 * PB; j++) {
      emax = fmax(emax, fabs(out[j] - ref[j]));
      pw += ref[j] * ref[j];
      n++;
    }
  }
  const double rms = sqrt(pw / n), rel = emax / rms;
  const int ok = rel < 1e-9;
  printf("%s window %.0f–%.0f Hz (fc %.0f): max |Δ| %.2e of rms %.3f (%.1e), direct %.0f ms, "
         "partitioned %.0f ms (×%.1f)\n", ok ? "ok  " : "FAIL", lo, hi, fc, emax, rms, rel,
         t_ref / 1e3, t_new / 1e3, t_ref / fmax(t_new, 1));
  g_rand_free(g);
  return !ok;
}

int main(void) {
  int fail = 0;
  fail |= one(200, 3500);                /* FT8/FT4, JS8 */
  fail |= one(200, 2800);                /* JTTY */
  fail |= one(1000, 1200);               /* a narrow one */
  printf(fail ? "FAIL\n" : "PASS\n");
  return fail;
}
