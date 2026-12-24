/* drtty_front.c — see drtty_front.h.
 *
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "drtty_front.h"
#include "drtty_kernel.h"
#include "simd.h"

#include <math.h>
#include <string.h>

#define BINS  SKIM_DRTTY_BINS
#define HALF  (BINS / 2)                 /* 6: bins k = −6 … +6 */
#define WIN   SKIM_DRTTY_IQ_WIN
#define HOP   SKIM_DRTTY_IQ_HOP
#define FFT   32                         /* the model's 128 at a quarter */
#define LANES 16                         /* the bins side by side, the rest 0 */

struct _SkimDrttyFront {
  guint           ring_n;
  float          *ring;                  /* [ring_n][13] magnitudes        */
  guint64         frames;
  float complex   buf[2 * WIN];          /* the last 24 mixed samples, twice */
  guint           wr, fill, since;       /* next write; samples in buf (≤ 24); since a frame */
  double          centre_hz, phase;      /* the mixer                      */
  gboolean        reversed;
  double          tw[WIN][2][LANES] __attribute__((aligned(64)));
                                         /* window × e^{−2πi k (n+4) / 32}: re, im */
};

SkimDrttyFront *skim_drtty_front_new(guint ring_frames) {
  SkimDrttyFront *f = g_aligned_alloc0(1, sizeof(SkimDrttyFront), 64);
  f->ring_n = MAX(ring_frames, 1u);
  f->ring = g_new0(float, (gsize)f->ring_n * BINS);
  /* the window sits at offset 4 of the 32-point frame, as the model's 96
   * at 16 of 128; the phase of that offset leaves the magnitudes alone,
   * kept for an exact correspondence */
  for (int k = -HALF; k <= HALF; k++) {
    for (int n = 0; n < WIN; n++) {
      const double w = 0.5 - 0.5 * cos(2.0 * G_PI * n / WIN);
      const double a = -2.0 * G_PI * k * (n + (FFT - WIN) / 2) / FFT;
      const float complex t = (float complex)(w * (cos(a) + I * sin(a)));
      f->tw[n][0][k + HALF] = (double)crealf(t);
      f->tw[n][1][k + HALF] = (double)cimagf(t);
    }
  }
  return f;
}

void skim_drtty_front_free(SkimDrttyFront *f) {
  if (!f) { return; }
  g_free(f->ring);
  g_aligned_free(f);
}

void skim_drtty_front_set_pair(SkimDrttyFront *f, double centre_hz, gboolean reversed) {
  f->centre_hz = centre_hz;
  f->reversed = reversed;
}

/* Σ_n buf[n] · tw[k][n] of every bin k at once, in double, n ascending. */
SKIM_CLONES
static void bins(const float complex *buf, const double (*tw)[2][LANES], double *re, double *im) {
  SkimV8d r0 = { 0 }, r1 = { 0 }, i0 = { 0 }, i1 = { 0 };
  const float *s = (const float *)buf;
  for (guint n = 0; n < WIN; n++) {
    const double x = (double)s[2 * n], y = (double)s[2 * n + 1];
    SkimV8d a0, a1, b0, b1;
    SKIM_LOAD(a0, tw[n][0]);
    SKIM_LOAD(a1, tw[n][0] + 8);
    SKIM_LOAD(b0, tw[n][1]);
    SKIM_LOAD(b1, tw[n][1] + 8);
    r0 += x * a0 - y * b0;
    r1 += x * a1 - y * b1;
    i0 += x * b0 + y * a0;
    i1 += x * b1 + y * a1;
  }
  SKIM_STORE(re, r0);
  SKIM_STORE(re + 8, r1);
  SKIM_STORE(im, i0);
  SKIM_STORE(im + 8, i1);
}

static void frame(SkimDrttyFront *f) {
  float *out = f->ring + (gsize)(f->frames % f->ring_n) * BINS;
  /* buf holds the 24 samples oldest first from wr on */
  double re[LANES], im[LANES];
  bins(f->buf + f->wr, (const double (*)[2][LANES])f->tw, re, im);
  for (int k = 0; k < BINS; k++) {
    /* bin k ↔ baseband (k − 6) · 25 Hz; normal: the model's bin 0 is +150 */
    const int o = f->reversed ? k : BINS - 1 - k;
    out[o] = (float)hypot(re[k], im[k]);     /* cabs */
  }
  f->frames++;
}

guint skim_drtty_front_push(SkimDrttyFront *f, const float complex *iq, guint n) {
  guint made = 0;
  const double dph = -2.0 * G_PI * f->centre_hz / SKIM_DRTTY_IQ_RATE;
  for (guint i = 0; i < n; i++) {
    f->buf[f->wr] = f->buf[f->wr + WIN] = iq[i] * (float complex)(cos(f->phase) + I * sin(f->phase));
    f->wr = (f->wr + 1) % WIN;
    f->phase += dph;
    if (f->phase > G_PI || f->phase < -G_PI) { f->phase = remainder(f->phase, 2.0 * G_PI); }
    if (f->fill < WIN && ++f->fill < WIN) { continue; }
    if (f->fill == WIN && f->since == 0 && f->frames == 0) {   /* the first full window */
      f->since = HOP;
    }
    if (++f->since >= HOP) {                                  /* then every 6 */
      f->since = 0;
      frame(f);
      made++;
    }
  }
  return made;
}

guint64 skim_drtty_front_frames(const SkimDrttyFront *f) { return f->frames; }

gboolean skim_drtty_front_tile(const SkimDrttyFront *f, guint64 first, guint n, float *tile) {
  if (first + n > f->frames || f->frames - first > f->ring_n) { return FALSE; }
  for (guint j = 0; j < n; j++) {
    memcpy(tile + (gsize)j * BINS, f->ring + (gsize)((first + j) % f->ring_n) * BINS,
           BINS * sizeof(float));
  }
  return TRUE;
}

guint skim_drtty_tile_from_iq(const float complex *iq, guint n, double centre_hz,
                              gboolean reversed, guint max_frames, float *tile) {
  if (n < WIN) { return 0; }
  const guint frames = MIN((n - WIN) / HOP + 1, max_frames);
  SkimDrttyFront *f = skim_drtty_front_new(frames);
  skim_drtty_front_set_pair(f, centre_hz, reversed);
  skim_drtty_front_push(f, iq, WIN + HOP * (frames - 1));
  skim_drtty_front_tile(f, 0, frames, tile);
  skim_drtty_front_free(f);
  return frames;
}

/* ---- e04's reference front end (rtty_stream.py) ------------------------ */

guint skim_drtty_spectrogram_ref(const float *audio, guint n, float *out) {
  enum { RFFT = 128, RWIN = 96, RHOP = SKIM_DRTTY_HOP, BIN0 = 26 };
  if (n == 0) { return 0; }
  const guint frames = 1 + n / RHOP;
  float window[RFFT] = { 0 };
  for (int i = 0; i < RWIN; i++) {
    window[(RFFT - RWIN) / 2 + i] = (float)(0.5 - 0.5 * cos(2.0 * G_PI * i / RWIN));
  }
  float frame_buf[RFFT];
  for (guint j = 0; j < frames; j++) {
    for (int i = 0; i < RFFT; i++) {
      /* np.pad(…, 64, mode="reflect"): index −1 is audio[1] */
      long s = (long)j * RHOP + i - RFFT / 2;
      while (s < 0 || s >= (long)n) {
        if (s < 0) { s = -s; }
        if (s >= (long)n) { s = 2 * ((long)n - 1) - s; }
      }
      frame_buf[i] = audio[s] * window[i];
    }
    for (int b = 0; b < BINS; b++) {
      const int k = BIN0 + b;
      double re = 0, im = 0;
      for (int i = 0; i < RFFT; i++) {
        const double a = -2.0 * G_PI * (double)k * i / RFFT;
        re += frame_buf[i] * cos(a);
        im += frame_buf[i] * sin(a);
      }
      out[(gsize)j * BINS + b] = (float)hypot(re, im);
    }
  }
  return frames;
}
