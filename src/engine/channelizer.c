/* channelizer.c — 2×-oversampled polyphase filter bank (M2).
 *
 * Geometry: M = in_rate/chan_bw channels, prototype lowpass of K·M taps
 * (WDSP fir_bandpass, Blackman-Harris 4-term, cutoff ±chan_bw/2 by default,
 * DC gain normalised to 1), hop H = M/2 → output rate 2·chan_bw per channel.
 * The _ex constructor opens the cutoff (up to the output Nyquist) and
 * lengthens the prototype — the RTTY bank runs 250 Hz spacing with a
 * ±225 Hz passband so both FSK tones of a station anywhere between two
 * channel centres stay inside one channel (see channelizer.h).
 *
 * Per hop: the newest K·M input frames are folded branch-wise,
 *   acc[m] = Σ_k hist[P−1−(kM+m)] · h[kM+m],      m = 0..M−1,
 * then an unnormalised BACKWARD M-point FFT (fftw3f) evaluates all channels
 * at once: channel c ⇔ +c·chan_bw (c ≤ M/2), c−M below centre — matching the
 * true-orientation IQ the TCI client delivers. A centred unit tone comes out
 * with unit amplitude (Σh = 1 lands whole in its bin).
 *
 * Oversampling phase fix: hopping by H = M/2 rotates channel c by e^{jπc}
 * between hops, so on odd hops odd channels are negated — without it every
 * odd channel's baseband would sit at ±chan_bw instead of near DC.
 *
 * Memory: the history is a ring of 2K half-hops, each newest frame first, so
 * the fold reads both it and the taps straight through; the output is a ring
 * of rows, a row a hop with every channel in it, and starts over at its
 * first row whenever every channel has been read — a pipeline drains each
 * block, so its rows stay in the cache and the rest of the ring is never
 * touched.
 *
 * Part of skimmer-for-linux. GPL-3.0-or-later.
 */
#include "channelizer.h"

#include <fftw3.h>
#include "fftw_lock.h"
#include "simd.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* WDSP subset (vendor/wdsp): its headers need the GNU dialect, so the one
 * call we use is declared here instead of pulling comm.h into c11 code. */
extern double *fir_bandpass(int N, double f_low, double f_high,
                            double samplerate, int wintype, int rtype,
                            double scale);

#define TAPS_PER_BRANCH 8
#define BLK             32        /* branches a fold block (four zmm)            */
#define RING_CAP        4096      /* frames/channel ≈ 8 s at 2×250 Hz        */

struct _SkimChannelizer {
  guint  M;                 /* channels                                       */
  guint  H;                 /* hop = M/2                                      */
  guint  K;                 /* taps per branch                                */
  guint  P;                 /* prototype taps = K·M                           */
  double in_rate;
  double chan_bw;

  float *taps;              /* the prototype (Σ = 1) in the fold's order: a
                             * block of BLK branches after another, in it a
                             * row a k, each tap twice (I and Q)              */
  float *hist;              /* 2K half-hops of H complex frames, each newest
                             * first                                          */
  guint  hist_at;           /* the half-hop being staged                      */
  guint  staged;            /* frames accumulated toward the next hop         */
  guint  hop_odd;           /* parity of the running hop counter              */

  fftwf_complex *fft_in;
  fftwf_complex *fft_out;
  fftwf_plan     plan;

  float   *ring;            /* RING_CAP rows of M complex frames              */
  guint64  wr;              /* rows written                                   */
  guint64  base;            /* the row that lies at the ring's start          */
  guint64 *rd;              /* per channel: the next row to read              */
  guint64 *lost;            /* per channel: rows overwritten unread           */
};

SkimChannelizer *skim_channelizer_new(double in_rate, double chan_bw_hz) {
  return skim_channelizer_new_ex(in_rate, chan_bw_hz, 0.0, 0);
}

SkimChannelizer *skim_channelizer_new_ex(double in_rate, double chan_bw_hz,
                                         double passband_hz,
                                         guint taps_per_branch) {
  if (in_rate <= 0 || chan_bw_hz <= 0)
    return NULL;
  double md = in_rate / chan_bw_hz;
  guint  M  = (guint)(md + 0.5);
  if (fabs(md - (double)M) > 1e-6 || M < 8 || M > 16384 || (M & 1))
    return NULL;
  if (passband_hz <= 0) { passband_hz = chan_bw_hz / 2.0; }
  /* The output Nyquist is chan_bw (2× oversampled): a cutoff at or past it
   * cannot be anti-aliased by any prototype length. */
  if (passband_hz >= chan_bw_hz)
    return NULL;
  guint K = taps_per_branch ? taps_per_branch : TAPS_PER_BRANCH;
  if (K < 2 || K > 64)
    return NULL;

  SkimChannelizer *ch = g_new0(SkimChannelizer, 1);
  ch->M       = M;
  ch->H       = M / 2;
  ch->K       = K;
  ch->P       = K * M;
  ch->in_rate = in_rate;
  ch->chan_bw = chan_bw_hz;

  /* Prototype lowpass ±passband_hz, real taps (rtype 0), BH4 (wintype 0). */
  double *hd = fir_bandpass((int)ch->P, -passband_hz, passband_hz,
                            in_rate, 0, 0, 1.0);
  if (!hd) {
    g_free(ch);
    return NULL;
  }
  double sum = 0.0;
  for (guint i = 0; i < ch->P; i++) { sum += hd[i]; }
  /* whole blocks: the last one's lanes over M are 0 */
  ch->taps = g_new0(float, 2 * (gsize)K * ((M + BLK - 1) / BLK) * BLK);
  float *t = ch->taps;
  for (guint m0 = 0; m0 < M; m0 += BLK) {
    for (guint k = 0; k < K; k++, t += 2 * BLK) {
      for (guint m = m0; m < MIN(m0 + BLK, M); m++) {
        t[2 * (m - m0)] = t[2 * (m - m0) + 1] = (float)(hd[k * M + m] / sum);
      }
    }
  }
  free(hd);

  ch->hist    = g_new0(float, 2 * ch->P);
  ch->fft_in  = fftwf_alloc_complex(M);
  ch->fft_out = fftwf_alloc_complex(M);
  skim_fftw_lock();
  ch->plan    = fftwf_plan_dft_1d((int)M, ch->fft_in, ch->fft_out,
                                  FFTW_BACKWARD, FFTW_ESTIMATE);
  skim_fftw_unlock();
  ch->ring = g_new0(float, (gsize)M * RING_CAP * 2);
  ch->rd   = g_new0(guint64, M);
  ch->lost = g_new0(guint64, M);
  return ch;
}

void skim_channelizer_free(SkimChannelizer *ch) {
  if (!ch)
    return;
  skim_fftw_lock();
  fftwf_destroy_plan(ch->plan);
  skim_fftw_unlock();
  fftwf_free(ch->fft_in);
  fftwf_free(ch->fft_out);
  g_free(ch->taps);
  g_free(ch->hist);
  g_free(ch->ring);
  g_free(ch->rd);
  g_free(ch->lost);
  g_free(ch);
}

guint skim_channelizer_count(const SkimChannelizer *ch) { return ch->M; }

double skim_channelizer_out_rate(const SkimChannelizer *ch) {
  return 2.0 * ch->chan_bw;
}

double skim_channelizer_offset_hz(const SkimChannelizer *ch, guint chan) {
  gint c = (gint)chan;
  if (chan > ch->M / 2) { c -= (gint)ch->M; }
  return (double)c * ch->chan_bw;
}

/* n branches (≤ BLK) from one half-hop pair on: acc[i] = Σ_k x[k][i] · h[k][i],
 * k ascending. x: the half-hop of each k. */
SKIM_CLONES
static void fold(const float *const *x, guint off, const float *taps, guint K, guint blocks,
                 float *acc) {
  for (guint b = 0; b < blocks; b++, off += 2 * BLK, acc += 2 * BLK) {
    SkimV16f a0 = { 0 }, a1 = { 0 }, a2 = { 0 }, a3 = { 0 };
    for (guint k = 0; k < K; k++, taps += 2 * BLK) {
      const float *p = x[k] + off;
      SkimV16f w, v;
      SKIM_LOAD(w, taps);      SKIM_LOAD(v, p);      a0 += w * v;
      SKIM_LOAD(w, taps + 16); SKIM_LOAD(v, p + 16); a1 += w * v;
      SKIM_LOAD(w, taps + 32); SKIM_LOAD(v, p + 32); a2 += w * v;
      SKIM_LOAD(w, taps + 48); SKIM_LOAD(v, p + 48); a3 += w * v;
    }
    SKIM_STORE(acc, a0);
    SKIM_STORE(acc + 16, a1);
    SKIM_STORE(acc + 32, a2);
    SKIM_STORE(acc + 48, a3);
  }
}

/* One hop over the newest P frames of history. */
static void hop(SkimChannelizer *ch) {
  const guint M = ch->M, H = ch->H, K = ch->K;
  /* branch m of tap row k is frame kM + m back: in the newest half-hop but
   * 2k for m < H, in the one before it for the rest */
  const float *lo[64], *hi[64];
  for (guint k = 0; k < K; k++) {
    lo[k] = ch->hist + 2 * (gsize)H * ((ch->hist_at + 2 * K - 2 * k) % (2 * K));
    hi[k] = ch->hist + 2 * (gsize)H * ((ch->hist_at + 2 * K - 2 * k - 1) % (2 * K));
  }
  float *acc = (float *)ch->fft_in;
  guint m = 0;
  if (H % BLK == 0) {
    const guint nb = H / BLK;
    fold(lo, 0, ch->taps, K, nb, acc);
    fold(hi, 0, ch->taps + 2 * (gsize)K * H, K, nb, acc + 2 * (gsize)H);
    m = M;
  } else {
    const guint nb = H / BLK;
    fold(lo, 0, ch->taps, K, nb, acc);
    m = nb * BLK;
  }
  for (; m < M; m++) {
    const float *t = ch->taps + 2 * ((gsize)(m / BLK) * BLK * K + m % BLK);
    float ar = 0.0f, ai = 0.0f;
    for (guint k = 0; k < K; k++, t += 2 * BLK) {
      const float *x = m < H ? lo[k] + 2 * m : hi[k] + 2 * (m - H);
      ar += t[0] * x[0];
      ai += t[0] * x[1];
    }
    acc[2 * m] = ar;
    acc[2 * m + 1] = ai;
  }
  fftwf_execute(ch->plan);

  const guint odd = ch->hop_odd;
  ch->hop_odd ^= 1;
  float *row = ch->ring + (gsize)((ch->wr - ch->base) % RING_CAP) * M * 2;
  if (odd) {
    for (guint c = 0; c < M; c += 2) {
      row[2 * c]     = ch->fft_out[c][0];
      row[2 * c + 1] = ch->fft_out[c][1];
      row[2 * c + 2] = -ch->fft_out[c + 1][0];
      row[2 * c + 3] = -ch->fft_out[c + 1][1];
    }
  } else {
    memcpy(row, ch->fft_out, 2 * (gsize)M * sizeof(float));
  }
  ch->wr++;
}

/* Every channel read to the end: the next row goes to the ring's start. */
static void rewind_if_read(SkimChannelizer *ch) {
  guint64 behind = 0;
  for (guint c = 0; c < ch->M; c++) { behind |= ch->wr ^ ch->rd[c]; }
  if (!behind) { ch->base = ch->wr; }
}

void skim_channelizer_push(SkimChannelizer *ch, const float *iq, guint nframes) {
  const guint H = ch->H;
  rewind_if_read(ch);
  while (nframes) {
    const guint take = MIN(nframes, H - ch->staged);
    float *w = ch->hist + 2 * ((gsize)H * (ch->hist_at + 1) - 1 - ch->staged);
    for (guint i = 0; i < take; i++, w -= 2) {
      w[0] = iq[2 * i];
      w[1] = iq[2 * i + 1];
    }
    iq         += 2 * take;
    nframes    -= take;
    ch->staged += take;
    if (ch->staged == H) {
      ch->staged = 0;
      hop(ch);
      ch->hist_at = (ch->hist_at + 1) % (2 * ch->K);
    }
  }
}

guint skim_channelizer_read(SkimChannelizer *ch, guint chan, float *iq,
                            guint max_frames) {
  if (chan >= ch->M)
    return 0;
  guint64 rd = ch->rd[chan];
  if (ch->wr - rd > RING_CAP) {              /* the oldest were overwritten  */
    ch->lost[chan] += ch->wr - rd - RING_CAP;
    rd = ch->wr - RING_CAP;
  }
  const guint n = (guint)MIN((guint64)max_frames, ch->wr - rd);
  const gsize M = ch->M;
  for (guint i = 0; i < n; i++, rd++) {
    const float *y = ch->ring + ((gsize)((rd - ch->base) % RING_CAP) * M + chan) * 2;
    iq[2 * i]     = y[0];
    iq[2 * i + 1] = y[1];
  }
  ch->rd[chan] = rd;
  return n;
}

guint skim_channelizer_read_rows(SkimChannelizer *ch, guint c0, guint nch,
                                 const float **row, guint max_rows) {
  if (nch == 0 || c0 >= ch->M || nch > ch->M - c0)
    return 0;
  const guint64 rd = ch->rd[c0], n = ch->wr - rd;
  if (n == 0 || n > RING_CAP)
    return 0;
  for (guint c = c0 + 1; c < c0 + nch; c++) {
    if (ch->rd[c] != rd)
      return 0;
  }
  if (!row)
    return (guint)n;
  const guint take = (guint)MIN(n, (guint64)max_rows);
  for (guint i = 0; i < take; i++) {
    row[i] = ch->ring + ((gsize)((rd + i - ch->base) % RING_CAP) * ch->M + c0) * 2;
  }
  for (guint c = c0; c < c0 + nch; c++) { ch->rd[c] = rd + take; }
  return take;
}

guint64 skim_channelizer_dropped(const SkimChannelizer *ch) {
  guint64 n = 0;
  for (guint c = 0; c < ch->M; c++) {
    const guint64 behind = ch->wr - ch->rd[c];
    n += ch->lost[c] + (behind > RING_CAP ? behind - RING_CAP : 0);
  }
  return n;
}
