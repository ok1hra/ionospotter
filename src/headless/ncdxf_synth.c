/* ncdxf_synth.c — see ncdxf_synth.h. Written from the project's own timing:
 * 22.2 words a minute, four dashes of a second, 100 W to 0.1 W in steps of
 * 10 dB, a transmitter keyed 20 ms after GPS.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "ncdxf_synth.h"

#include <math.h>

#define EDGE_S 0.005                    /* a raised edge: no clicks               */

double skim_ncdxf_synth_amp(double snr_db, double sigma, double rate) {
  return sqrt(pow(10, snr_db / 10) * 2500 * 2 * sigma * sigma / rate);
}

void skim_ncdxf_synth_add(const SkimNcdxfSynth what[SKIM_NCDXF_N], guint k, double centre, double rate, gint64 utc, double t0,
                          float *a, float *b, guint n) {
  double m[SKIM_NCDXF_MARKS][2];
  const gint64 first = (utc + (gint64)floor(t0)) / SKIM_NCDXF_SLOT_S * SKIM_NCDXF_SLOT_S - SKIM_NCDXF_SLOT_S;
  for (gint64 slot = first; (double)(slot - utc) < t0 + n / rate; slot += SKIM_NCDXF_SLOT_S) {
    const guint w = skim_ncdxf_who(k, slot);
    const SkimNcdxfSynth *s = &what[w];
    if (!(s->amp[0] > 0) && !(s->amp[1] > 0)) { continue; }
    const guint nm = skim_ncdxf_marks(SKIM_NCDXF_BEACON[w].call, m);
    const double f = SKIM_NCDXF_HZ[k] * (1 + s->ppm * 1e-6) - centre, c = cos(s->phase), d = sin(s->phase);
    const double at = (double)(slot - utc) + s->late + SKIM_NCDXF_KEY_S - t0;   /* the slot's start after frame 0, s */
    for (guint i = 0; i < nm; i++) {
      const double p = i + SKIM_NCDXF_DASHES < nm ? 1 : pow(10, -0.5 * (double)(i + SKIM_NCDXF_DASHES - nm));   /* −10 dB a dash */
      const double e0 = at + m[i][0], e1 = at + m[i][1];
      const gint64 j0 = MAX((gint64)0, (gint64)ceil(e0 * rate)), j1 = MIN((gint64)n, (gint64)ceil(e1 * rate));
      for (gint64 j = j0; j < j1; j++) {
        const double t = j / rate, edge = MIN(1.0, MIN(t - e0, e1 - t) / EDGE_S);
        const double ph = 2 * G_PI * fmod(f * (t - at), 1.0), g = p * edge, re = g * cos(ph), im = g * sin(ph);
        a[2 * j] += (float)(s->amp[0] * re);
        a[2 * j + 1] += (float)(s->amp[0] * im);
        if (b) {
          b[2 * j] += (float)(s->amp[1] * (re * c - im * d));
          b[2 * j + 1] += (float)(s->amp[1] * (re * d + im * c));
        }
      }
    }
  }
}
