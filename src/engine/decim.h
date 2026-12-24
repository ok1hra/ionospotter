/* decim.h — WDSP's resampler (create_resample, xresample) for a whole ratio
 * M, block by block, several outputs at once: the same design and the same
 * sums in the same order, so the same bits (gate digi-rx).
 *
 *   y[o] = Σ_j h[j] · x[oM − j], j = 0 … ncoef
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#ifndef SKIMMER_DECIM_H
#define SKIMMER_DECIM_H

#include <glib.h>

typedef struct _SkimDecim SkimDecim;

/* create_resample(1, n_out · M, …, M · out_rate, out_rate, fc, ncoef, 1.0).
 * n_out: a block's outputs, a multiple of 4. */
SkimDecim *skim_decim_new(guint M, guint n_out, double out_rate, double fc, guint ncoef);
void       skim_decim_free(SkimDecim *d);

/* The block's next n samples (a block: n_out · M of them): as they are, or
 * shifted — sample · phasor, the phasor · step after each (re, im). */
void skim_decim_put(SkimDecim *d, const double *in, guint n);
void skim_decim_shift(SkimDecim *d, const float *iq, guint n, double ph[2], const double step[2]);

/* The full block's n_out complex outputs; the next block may come. */
void skim_decim_run(SkimDecim *d, double *out);

#endif /* SKIMMER_DECIM_H */
