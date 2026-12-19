/* p1ddc.h — the shared IQ's virtual DDC (docs/SHARE.md "The virtual DDC").
 *
 * A client's receiver anywhere in a shared band, at any of Protocol 1's
 * rates: the band's IQ (rate rb, around its centre) moved to the
 * receiver's frequency and brought to its rate rc, in the frequency domain
 * (overlap-save). One FFT a frame for a (client, band, input); a receiver
 * takes the band's bins moved by its offset — never around the circle:
 * what lies past the band's edge is zero, not the band's other edge —, its
 * own filter's mask and an IFFT of its rate's size. A tone at RF f comes
 * out at f, its level as it came (±0.0001 dB) wherever both filters pass.
 *
 * The two filters (WDSP's fir_bandpass, Blackman-Harris 4-term):
 *   the band's edge, at rb: flat to ±0.45 rb, ≤ −102 dB from ±0.47 rb —
 *     the board's slope and its aliases are never passed on as stations
 *     (on frequencies where they are not);
 *   the client's, at rc: flat to ±0.474 rc (CW Skimmer's usable part, as
 *     IonoSpotter's own bitstream), ≤ −102 dB from ±0.5 rc — nothing
 *     folds into the receiver (its bins are cut there, not folded).
 *
 * Frames sit on the band's absolute sample index and a receiver's phase is
 * the absolute index's, so two receivers on one frequency (IN1, IN2) stay
 * sample for sample and phase for phase, retuned or not, and the outputs
 * are the filtered signal at the sample's own time (no delay: a receiver
 * on the band's centre at its rate, which passes the bytes on, is in step
 * with one beside it).
 *
 * One object a (rb, rc), made before the share's thread runs (the FFTW
 * planner takes skim_fftw_lock); its scratch is one thread's.
 *
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <fftw3.h>
#include <glib.h>

#define SKIM_P1DDC_BAND_TAPS   381        /* the band's edge                 */
#define SKIM_P1DDC_CLIENT_TAPS 301        /* the client's filter, at its rate */

typedef struct {
  guint         rb, rc;                  /* the band's rate, the client's                    */
  guint         nf, l, o;                /* a frame, its step, its outputs' start (band samples) */
  guint         m, lc, oc;               /* the client's bins; a frame's outputs, their start
                                          * (client samples)                                  */
  double       *hb;                      /* nf: the band's edge, zero-phase, × 1/nf          */
  double       *hc;                      /* m: the client's filter, zero-phase               */
  fftw_plan     fwd, inv;
  fftw_complex *x, *y, *z;               /* scratch: nf, m, m                                */
} SkimP1Ddc;

/* rb, rc: 48, 96, 192 or 384 kHz. NULL for any other. */
SkimP1Ddc *skim_p1ddc_new(guint rb, guint rc);
void       skim_p1ddc_free(SkimP1Ddc *d);

/* The frame a client position (client samples, absolute) is an output of;
 * frame k reads the band's samples [k·l, k·l + nf) and gives the client
 * positions [k·lc + oc, (k + 1)·lc + oc). */
gint64 skim_p1ddc_frame(const SkimP1Ddc *d, gint64 pos);

/* Frame k's spectrum: in = its nf band samples (2 floats each) → xb (nf
 * bins, from fftw_alloc_complex: the plan's alignment), the band's edge
 * applied. */
void skim_p1ddc_spectrum(SkimP1Ddc *d, const float *in, fftw_complex *xb);

/* A receiver shift_hz from the band's centre (its frequency − the band's):
 * frame k's lc outputs into out, from that frame's spectrum. Bins past the
 * band's edge are zero (a receiver that reaches beyond the band gets
 * nothing there — never the band's other edge). */
void skim_p1ddc_out(SkimP1Ddc *d, const fftw_complex *xb, gint64 k, gint64 shift_hz, fftw_complex *out);

/* The client's filter sits on the band's bins: its centre, Hz from the
 * band's, is the receiver's shift to the nearest bin (rb/nf apart — up to
 * half of that off the receiver's frequency: its flat part ±0.474·rc less
 * so much on one side; the frequencies and phases are the receiver's own). */
double skim_p1ddc_centre(const SkimP1Ddc *d, gint64 shift_hz);

/* The two filters' response (amplitude) at a frequency, Hz: the band's
 * at f from its centre, the client's at g from its own centre — the gate's. */
double skim_p1ddc_band_gain(const SkimP1Ddc *d, double f_hz);
double skim_p1ddc_client_gain(const SkimP1Ddc *d, double g_hz);

/* The work a second, in units (≈ a complex multiply-add): a stream's
 * spectra (spectrum TRUE) or a receiver's outputs — for a CPU's cost
 * learnt in ns a unit. */
double skim_p1ddc_units(const SkimP1Ddc *d, gboolean spectrum);
