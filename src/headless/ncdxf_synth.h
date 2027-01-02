/* ncdxf_synth.h — the NCDXF beacons as they would arrive: for the gate `ncdxf`
 * and the test signal ([radio] type=mock), never for the detector
 * (docs/NCDXF.md).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

#include "ncdxf_det.h"

G_BEGIN_DECLS

typedef struct {
  double amp[2];                        /* the key down at 100 W, in the samples'
                                         * units, by antenna; 0 = not heard       */
  double phase;                         /* antenna B ahead by, radians            */
  double ppm;                           /* the transmitter's and our clock's, together */
  double late;                          /* the way here, s                        */
} SkimNcdxfSynth;

/* Adds frequency k's beacons to n frames of a receiver; frame 0 is at t0 s
 * after the UTC second `utc`. b NULL = one antenna. */
void   skim_ncdxf_synth_add(const SkimNcdxfSynth what[SKIM_NCDXF_N], guint k, double centre, double rate, gint64 utc, double t0,
                            float *a, float *b, guint n);
/* The amplitude of a beacon `snr_db` over a noise of `sigma` a component (I, Q)
 * at this rate, in 2500 Hz. */
double skim_ncdxf_synth_amp(double snr_db, double sigma, double rate);

G_END_DECLS
