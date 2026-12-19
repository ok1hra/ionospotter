/* p1ddc_test.c — gate p1-ddc: the shared IQ's virtual DDC (src/headless/p1ddc.c).
 *
 * Tones through every pair of rates (48–384 kHz, the band's × the client's)
 * against what must come out: the tone at its frequency from the
 * receiver's, its amplitude × both filters' response, its phase the
 * absolute sample's. Nothing from the band's other edge (a receiver that
 * reaches past the band), nothing from the band's edge zone, nothing folded
 * into the receiver; a receiver on the band's centre at its rate gives the
 * band's own samples (no delay); IN1 and IN2 in step over retunes made in
 * different frames; a frame alone as in a run; and what it costs.
 *
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include <glib.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "headless/p1ddc.h"

static int fails;

static void ok(gboolean c, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void ok(gboolean c, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char *m = g_strdup_vprintf(fmt, ap);
  va_end(ap);
  printf("%s %s\n", c ? "  ok  " : "FAIL:", m);
  if (!c) { fails++; }
  g_free(m);
}

static const guint RATES[4] = { 48000, 96000, 192000, 384000 };

typedef struct {
  double f, a, ph;                         /* Hz from the band's centre, amplitude, rad */
} Tone;

static double db(double x) { return 20 * log10(MAX(x, 1e-30)); }

/* the band's samples [n0, n0 + n) of the tones, 2 floats each; whole Hz and
 * whole-number arithmetic where `exact` (an index far from 0) */
static void tones_at(const Tone *t, guint nt, guint rb, gint64 n0, guint n, gboolean exact, float *out) {
  for (guint i = 0; i < n; i++) {
    const gint64 nn = n0 + i;
    double re = 0, im = 0;
    for (guint k = 0; k < nt; k++) {
      double cyc;
      if (exact) {
        const gint64 f = (gint64)t[k].f;
        gint64 r = (f % (gint64)rb) * (nn % (gint64)rb) % (gint64)rb;
        if (r < 0) { r += rb; }
        cyc = (double)r / rb;
      } else {
        cyc = fmod(t[k].f * (double)nn, (double)rb) / rb;
      }
      const double th = t[k].ph + 2 * G_PI * cyc;
      re += t[k].a * cos(th);
      im += t[k].a * sin(th);
    }
    out[2 * i] = (float)re;
    out[2 * i + 1] = (float)im;
  }
}

/* What a receiver at shift s gives at client position N: each tone's
 * amplitude × the band's edge at it × the client's filter around its own
 * centre (nothing beyond its bins, ±rc/2: they are cut, not folded), at
 * the tone's frequency from the receiver's, its phase the position's. */
typedef struct {
  double g[8];
} Gains;

static Gains gains(const SkimP1Ddc *d, const Tone *t, guint nt, gint64 s) {
  Gains x;
  const double c = skim_p1ddc_centre(d, s);
  for (guint k = 0; k < nt; k++) {
    const double off = t[k].f - c;
    x.g[k] = fabs(off) >= d->rc / 2.0 ? 0
                                      : skim_p1ddc_band_gain(d, t[k].f) * skim_p1ddc_client_gain(d, off);
  }
  return x;
}

static void expect(const SkimP1Ddc *d, const Tone *t, guint nt, const Gains *g, gint64 s, gint64 N,
                   gboolean exact, double *re, double *im) {
  *re = *im = 0;
  for (guint k = 0; k < nt; k++) {
    double cyc;
    if (exact) {
      const gint64 rc = d->rc;
      gint64 f = ((gint64)t[k].f - s) % rc;
      if (f < 0) { f += rc; }
      cyc = (double)(f * (N % rc) % rc) / rc;
    } else {
      cyc = fmod((t[k].f - (double)s) * (double)N, (double)d->rc) / d->rc;
    }
    const double th = t[k].ph + 2 * G_PI * cyc;
    *re += t[k].a * g->g[k] * cos(th);
    *im += t[k].a * g->g[k] * sin(th);
  }
}

typedef struct {
  double err;                              /* the largest error, of Σ amplitudes */
  double peak;                             /* the largest output, of Σ amplitudes */
} Run;

/* frames k0 … k0 + nk − 1 of one receiver at shift s */
static Run run(SkimP1Ddc *d, const Tone *t, guint nt, gint64 s, gint64 k0, guint nk, gboolean exact) {
  float *in = g_new(float, 2 * (gsize)d->nf);
  fftw_complex *xb = fftw_alloc_complex(d->nf), *out = fftw_alloc_complex(d->lc);
  const Gains g = gains(d, t, nt, s);
  double sa = 0;
  for (guint k = 0; k < nt; k++) { sa += t[k].a; }
  Run r = { 0, 0 };
  for (gint64 k = k0; k < k0 + (gint64)nk; k++) {
    tones_at(t, nt, d->rb, k * (gint64)d->l, d->nf, exact, in);
    skim_p1ddc_spectrum(d, in, xb);
    skim_p1ddc_out(d, xb, k, s, out);
    for (guint j = 0; j < d->lc; j++) {
      double re, im;
      expect(d, t, nt, &g, s, k * (gint64)d->lc + d->oc + j, exact, &re, &im);
      r.err = MAX(r.err, hypot(out[j][0] - re, out[j][1] - im));
      r.peak = MAX(r.peak, hypot(out[j][0], out[j][1]));
    }
  }
  r.err /= sa;
  r.peak /= sa;
  g_free(in);
  fftw_free(xb);
  fftw_free(out);
  return r;
}

static guint code(guint rate) {
  for (guint i = 0; i < 4; i++) {
    if (RATES[i] == rate) { return i; }
  }
  return 0;
}

int main(void) {
  SkimP1Ddc *dd[4][4];
  printf("  the frames (band samples nf, step l, outputs from o; client bins m, a frame's lc from oc):\n");
  gboolean geo_ok = TRUE;
  for (guint a = 0; a < 4; a++) {
    for (guint b = 0; b < 4; b++) {
      SkimP1Ddc *d = dd[a][b] = skim_p1ddc_new(RATES[a], RATES[b]);
      if (!d) {
        geo_ok = FALSE;
        continue;
      }
      const guint tau = (SKIM_P1DDC_BAND_TAPS - 1) / 2 +
                        (guint)ceil((SKIM_P1DDC_CLIENT_TAPS - 1) / 2.0 * d->rb / d->rc);
      const gboolean g = d->l % 8 == 0 && d->o >= tau && d->o + d->l + tau <= d->nf && d->l >= 0.6 * d->nf &&
                         (guint64)d->lc * d->rb == (guint64)d->l * d->rc &&
                         (guint64)d->m * d->rb == (guint64)d->nf * d->rc &&
                         (guint64)d->oc * d->rb == (guint64)d->o * d->rc;
      geo_ok &= g;
      printf("    %3u → %3u kHz: nf %5u  l %5u  o %4u  m %5u  lc %5u  oc %4u%s\n", RATES[a] / 1000,
             RATES[b] / 1000, d->nf, d->l, d->o, d->m, d->lc, d->oc, g ? "" : "  ← wrong");
    }
  }
  ok(geo_ok, "every pair of rates: whole frames, outputs where both filters' halves fit, a step of ≥ 60 %%");
  ok(skim_p1ddc_new(44100, 48000) == NULL && skim_p1ddc_new(48000, 768000) == NULL,
     "a rate Protocol 1 has not: no DDC");

  /* the filters themselves */
  {
    double bp = 0, bs = 1e9, cp = 0;
    const SkimP1Ddc *d = dd[3][1];
    for (int i = -1000; i <= 1000; i++) {
      bp = MAX(bp, fabs(db(skim_p1ddc_band_gain(d, 0.45 * d->rb * i / 1000.0))));
      cp = MAX(cp, fabs(db(skim_p1ddc_client_gain(d, 0.474 * d->rc * i / 1000.0))));
    }
    for (int i = 0; i <= 300; i++) {
      bs = MIN(bs, -db(fabs(skim_p1ddc_band_gain(d, (0.47 + 0.03 * i / 300.0) * d->rb))));
    }
    const double cs = -db(fabs(skim_p1ddc_client_gain(d, 0.5 * d->rc)));
    /* the client's cut sits on the band's bins: up to half a bin inside its
     * edge, what lies there folds — how far down is it, at the worst pair */
    double cut = 1e9;
    for (guint a = 0; a < 4; a++) {
      for (guint b = 0; b < 4; b++) {
        const SkimP1Ddc *e = dd[a][b];
        const double half_bin = e->rb / (2.0 * e->nf);
        cut = MIN(cut, -db(fabs(skim_p1ddc_client_gain(e, 0.5 * e->rc - half_bin))));
      }
    }
    ok(cut >= 95, "the client's cut half a bin inside its edge (the residual's worst): %.1f dB down", cut);
    ok(bp <= 0.0002 && cp <= 0.0002,
       "flat: the band's edge ±%.5f dB to 0.45 of its rate, the client's ±%.5f dB to 0.474 of its own", bp, cp);
    ok(bs >= 100 && cs >= 100, "gone: the band's edge %.1f dB down from 0.47 of its rate, the client's %.1f dB at 0.5",
       bs, cs);
  }

  /* tones where both filters pass, every pair of rates */
  {
    double worst = 0;
    gboolean all = TRUE;
    for (guint a = 0; a < 4; a++) {
      for (guint b = 0; b < 4; b++) {
        SkimP1Ddc *d = dd[a][b];
        const double rb = d->rb, rc = d->rc;
        const gint64 s = (gint64)(0.21 * rb) + 37;
        const double lo = MAX(-0.44 * rb, s - 0.46 * rc), hi = MIN(0.44 * rb, s + 0.46 * rc);
        const Tone t[3] = { { lo + 0.13 * (hi - lo) + 0.37, 0.30, 0.3 },
                            { lo + 0.52 * (hi - lo) + 0.37, 0.20, 1.7 },
                            { lo + 0.91 * (hi - lo) + 0.37, 0.10, -2.2 } };
        const Run r = run(d, t, 3, s, 3, 5, FALSE);
        worst = MAX(worst, r.err);
        if (r.err > 1e-5) {
          all = FALSE;
          printf("    %u → %u kHz: error %.2e\n", d->rb / 1000, d->rc / 1000, r.err);
        }
      }
    }
    ok(all, "three tones through all 16 pairs of rates, a receiver off the band's centre: as they must come out "
            "(the largest error %.1e of their amplitude, %.0f dB)", worst, db(worst));
  }

  /* a receiver on the band's centre at its rate: the band's own samples */
  {
    double worst = 0;
    for (guint a = 0; a < 4; a++) {
      SkimP1Ddc *d = dd[a][a];
      const double rb = d->rb;
      const Tone t[3] = { { -0.41 * rb + 0.7, 0.30, 0.1 }, { 0.05 * rb + 0.7, 0.30, 2.0 }, { 0.43 * rb + 0.7, 0.30, -1.0 } };
      float *in = g_new(float, 2 * (gsize)d->nf);
      fftw_complex *xb = fftw_alloc_complex(d->nf), *out = fftw_alloc_complex(d->lc);
      for (gint64 k = 2; k < 6; k++) {
        tones_at(t, 3, d->rb, k * (gint64)d->l, d->nf, FALSE, in);
        skim_p1ddc_spectrum(d, in, xb);
        skim_p1ddc_out(d, xb, k, 0, out);
        for (guint j = 0; j < d->lc; j++) {   /* output N is band sample N: frame k's sample N − k·l */
          const guint i = d->o + j;
          worst = MAX(worst, hypot(out[j][0] - in[2 * i], out[j][1] - in[2 * i + 1]) / 0.9);
        }
      }
      g_free(in);
      fftw_free(xb);
      fftw_free(out);
    }
    ok(worst < 2e-5, "a receiver on the band's centre at its rate: the band's own samples, the same instant "
                     "(no delay beside a pass-through; %.1e off)", worst);
  }

  /* the band's other edge: a receiver past the band's top must not see its bottom */
  {
    double worst = 0;
    for (guint a = 0; a < 4; a++) {
      for (guint b = 0; b < 4; b++) {
        SkimP1Ddc *d = dd[a][b];
        const double rb = d->rb, rc = d->rc;
        const double fb = -0.43 * rb + 0.3, img = fb + rb;   /* where a wrap would put it */
        const gint64 s = (gint64)llround(img - 0.2 * rc);
        const Tone t[1] = { { fb, 1.0, 0.4 } };
        const Run r = run(d, t, 1, s, 2, 4, FALSE);
        /* the tone itself may be in the receiver (an interpolating one is wide):
         * then it is expected, and the error is what a wrap would add */
        worst = MAX(worst, r.err);
      }
    }
    ok(worst < 3e-5, "a receiver reaching past the band's edge: nothing of the band's other edge there "
                     "(%.0f dB of a tone at −0.43 of the band's rate)", db(worst));
  }

  /* the band's edge zone: the board's slope and its aliases are not passed on */
  {
    double worst = 0;
    for (guint a = 0; a < 4; a++) {
      for (guint b = 0; b < 4; b++) {
        SkimP1Ddc *d = dd[a][b];
        const double f = 0.471 * d->rb + 0.3;
        const Tone t[1] = { { f, 1.0, 0 } };
        const Run r = run(d, t, 1, (gint64)llround(f), 2, 3, FALSE);
        worst = MAX(worst, r.peak);
      }
    }
    ok(worst < 3e-5, "a tone in the band's edge zone (0.471 of its rate), a receiver on it: %.0f dB", db(worst));
  }

  /* folding: a tone beside a decimating receiver's range */
  {
    double worst = 0;
    guint n = 0;
    for (guint a = 0; a < 4; a++) {
      for (guint b = 0; b < a; b++) {
        SkimP1Ddc *d = dd[a][b];
        const double rc = d->rc;
        for (guint w = 0; w < 2; w++) {
          const Tone t[1] = { { (w ? 0.505 : 0.62) * rc + 0.3, 1.0, 0 } };
          const Run r = run(d, t, 1, 0, 2, 3, FALSE);
          worst = MAX(worst, r.peak);
          n++;
        }
      }
    }
    ok(worst < 3e-5, "decimating 2, 4 and 8 times: a tone just past the receiver's edge (0.505 and 0.62 of its "
                     "rate) does not fold into it (%u cases, %.0f dB)", n, db(worst));
  }

  /* the sign of a tone */
  {
    SkimP1Ddc *d = dd[2][1];
    const gint64 s = 12345;
    float *in = g_new(float, 2 * (gsize)d->nf);
    fftw_complex *xb = fftw_alloc_complex(d->nf), *out = fftw_alloc_complex(d->lc);
    const Tone t[1] = { { s + 1234.5, 0.5, 0 } };
    tones_at(t, 1, d->rb, 4 * (gint64)d->l, d->nf, FALSE, in);
    skim_p1ddc_spectrum(d, in, xb);
    skim_p1ddc_out(d, xb, 4, s, out);
    const double step = atan2(out[11][1] * out[10][0] - out[11][0] * out[10][1],
                              out[11][0] * out[10][0] + out[11][1] * out[10][1]);
    const double hz = step / (2 * G_PI) * d->rc;
    ok(fabs(hz - 1234.5) < 0.01, "a tone 1234.5 Hz above the receiver's frequency: +%.2f Hz in its IQ", hz);
    g_free(in);
    fftw_free(xb);
    fftw_free(out);
  }

  /* IN1 and IN2: two receivers on one frequency, retuned in different frames */
  {
    SkimP1Ddc *d = dd[2][1];
    const double rho_a = 0.7, rho_p = 0.9;            /* B = ρ·A */
    const Tone ta[2] = { { 21000.3, 0.4, 0.2 }, { 30111.7, 0.3, 1.1 } };
    Tone tb[2];
    for (guint k = 0; k < 2; k++) { tb[k] = (Tone){ ta[k].f, ta[k].a * rho_a, ta[k].ph + rho_p }; }
    const gint64 s1 = 20000, s2 = 26789;
    float *in = g_new(float, 2 * (gsize)d->nf);
    fftw_complex *xa = fftw_alloc_complex(d->nf), *xbb = fftw_alloc_complex(d->nf);
    fftw_complex *oa = fftw_alloc_complex(d->lc), *ob = fftw_alloc_complex(d->lc);
    double ratio = 0, err = 0;
    for (gint64 k = 0; k < 6; k++) {
      const gint64 sa = k < 2 ? s1 : s2, sb = k < 4 ? s1 : s2;   /* RX1 retuned at frame 2, RX2 at 4 */
      tones_at(ta, 2, d->rb, k * (gint64)d->l, d->nf, FALSE, in);
      skim_p1ddc_spectrum(d, in, xa);
      tones_at(tb, 2, d->rb, k * (gint64)d->l, d->nf, FALSE, in);
      skim_p1ddc_spectrum(d, in, xbb);
      skim_p1ddc_out(d, xa, k, sa, oa);
      skim_p1ddc_out(d, xbb, k, sb, ob);
      const Gains ga = gains(d, ta, 2, sa);
      for (guint j = 0; j < d->lc; j++) {
        double re, im;
        expect(d, ta, 2, &ga, sa, k * (gint64)d->lc + d->oc + j, FALSE, &re, &im);
        err = MAX(err, hypot(oa[j][0] - re, oa[j][1] - im) / 0.7);
        if (sa == sb) {
          const double pr = rho_a * cos(rho_p), pi = rho_a * sin(rho_p);
          const double er = oa[j][0] * pr - oa[j][1] * pi, ei = oa[j][0] * pi + oa[j][1] * pr;
          ratio = MAX(ratio, hypot(ob[j][0] - er, ob[j][1] - ei) / 0.7);
        }
      }
    }
    ok(err < 1e-5, "retuned: the phase is the absolute sample's, before and after (%.1e)", err);
    ok(ratio < 1e-6, "IN1 and IN2 on one frequency, retuned in different frames: B/A as it came, sample for "
                     "sample (%.1e)", ratio);
    g_free(in);
    fftw_free(xa);
    fftw_free(xbb);
    fftw_free(oa);
    fftw_free(ob);
  }

  /* far from the start: a ring days old */
  {
    double worst = 0;
    for (guint a = 0; a < 4; a++) {
      SkimP1Ddc *d = dd[a][code(96000)];
      const Tone t[2] = { { 0.11 * d->rb, 0.4, 0.5 }, { -0.07 * d->rb + 17, 0.4, -0.5 } };
      const Run r = run(d, t, 2, (gint64)(0.02 * d->rb) + 3, (gint64)1 << 26, 2, TRUE);
      worst = MAX(worst, r.err);
    }
    ok(worst < 1e-5, "frame 2^26 (days of a band's samples): the same, whole-number phases (%.1e)", worst);
  }

  /* a frame alone is the frame in a run */
  {
    SkimP1Ddc *d1 = dd[3][1], *d2 = skim_p1ddc_new(384000, 96000);
    const Tone t[1] = { { 51234.5, 0.6, 0.1 } };
    float *in = g_new(float, 2 * (gsize)d1->nf);
    fftw_complex *xb = fftw_alloc_complex(d1->nf), *o1 = fftw_alloc_complex(d1->lc), *o2 = fftw_alloc_complex(d1->lc);
    for (gint64 k = 0; k < 4; k++) {
      tones_at(t, 1, d1->rb, k * (gint64)d1->l, d1->nf, FALSE, in);
      skim_p1ddc_spectrum(d1, in, xb);
      skim_p1ddc_out(d1, xb, k, 50000 - 3 * (gint64)k, o1);
    }
    tones_at(t, 1, d2->rb, 3 * (gint64)d2->l, d2->nf, FALSE, in);
    skim_p1ddc_spectrum(d2, in, xb);
    skim_p1ddc_out(d2, xb, 3, 50000 - 9, o2);
    ok(memcmp(o1, o2, sizeof(fftw_complex) * d1->lc) == 0,
       "a frame computed alone (another object, after nothing) is bit for bit the one in a run");
    g_free(in);
    fftw_free(xb);
    fftw_free(o1);
    fftw_free(o2);
    skim_p1ddc_free(d2);
  }

  /* what it costs */
  {
    printf("  the cost on this CPU (a stream's spectra, a receiver's outputs; %% of a core):\n");
    double units = 0, ns = 0;
    for (guint a = 0; a < 4; a++) {
      for (guint b = 0; b < 4; b++) {
        SkimP1Ddc *d = dd[a][b];
        float *in = g_new0(float, 2 * (gsize)d->nf);
        for (guint i = 0; i < 2 * d->nf; i++) { in[i] = (float)g_random_double_range(-0.1, 0.1); }
        fftw_complex *xb = fftw_alloc_complex(d->nf), *out = fftw_alloc_complex(d->lc);
        const guint reps = 200;
        gint64 t0 = g_get_monotonic_time();
        for (guint r = 0; r < reps; r++) { skim_p1ddc_spectrum(d, in, xb); }
        gint64 t1 = g_get_monotonic_time();
        for (guint r = 0; r < reps; r++) { skim_p1ddc_out(d, xb, r, 12345 + r, out); }
        gint64 t2 = g_get_monotonic_time();
        const double fs = (double)d->rb / d->l;      /* frames a second */
        const double cs = (double)(t1 - t0) / reps * 1e-6 * fs, cr = (double)(t2 - t1) / reps * 1e-6 * fs;
        printf("    %3u → %3u kHz: stream %.2f %%, receiver %.2f %%\n", d->rb / 1000, d->rc / 1000, 100 * cs, 100 * cr);
        units += skim_p1ddc_units(d, TRUE) / fs * reps + skim_p1ddc_units(d, FALSE) / fs * reps;
        ns += (double)(t2 - t0) * 1e3;
        g_free(in);
        fftw_free(xb);
        fftw_free(out);
      }
    }
    printf("    %.2f ns a unit\n", ns / units);
  }

  for (guint a = 0; a < 4; a++) {
    for (guint b = 0; b < 4; b++) { skim_p1ddc_free(dd[a][b]); }
  }
  if (fails) {
    printf("%d FAILED\n", fails);
    return 1;
  }
  printf("p1-ddc: all ok\n");
  return 0;
}
