/* digi_rx.c — one dial's 12 kHz USB audio cut into UTC periods (digi_rx.h).
 * Lifted out of ft8.c unchanged for one period (FT8's output stays byte for
 * byte), so JS8's four periods share one front end.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "digi_rx.h"

#include <fftw3.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "decim.h"
#include "fftw_lock.h"
#include "simd.h"

/* WDSP (vendor/wdsp): the resampler, as wspr.c and waterfall.c use it, and
 * its FIR designer for the sharp filter */
extern void   *create_resample(int run, int size, double *in, double *out, int in_rate,
                               int out_rate, double fc, int ncoef, double gain);
extern void    destroy_resample(void *a);
extern int     xresample(void *a);
extern double *fir_bandpass(int N, double f_low, double f_high, double samplerate, int wintype,
                            int rtype, double scale);

#define TAPS1   240                     /* rate → 12 k: only ±12 k multiples fold */
#define FC1     4500.0
#define TAPS2   800                     /* 12 k → 12 k: the window, ~120 Hz edges */
#define EDGE2   60.0                    /* the sharp filter's cut beyond the window */
#define PCM_RMS SKIM_DIGI_STREAM_RMS    /* the WAV's level (the decoders normalise) */

/* The sharp filter is WDSP's own (create_resample at 12 k → 12 k makes
 * TAPS2 + 1 taps with fir_bandpass, Blackman-Harris 7-term) but run as a
 * uniformly partitioned overlap-save convolution (2026-12-06, Dan: the
 * front ends were ~1.2 cores on hra3, ¾ of it this filter as a direct
 * 801-tap sum in double for every sample): a partition = the 10-ms block
 * of 120 samples, FFT 240, 7 partitions — the same y[n] = Σ h[j]·x[n−j]
 * block for block, no added delay, ~12× fewer operations. Rounding differs
 * from the direct sum at ~1e-15 of the signal (gate digi-rx). */
#define NC2     (TAPS2 + 1)             /* create_resample's ncoef for L = 1      */
#define PB      (SKIM_DIGI_RATE / 100)  /* a partition = one 10-ms block (120)    */
#define PN      (2 * PB)                /* its FFT                                */
#define NPART   ((NC2 + PB - 1) / PB)   /* 7                                      */

typedef struct {
  gboolean capturing;
  gint64   cap_cycle, done_cycle;       /* in periods since the epoch            */
  double   period_us;
  float   *cap;
  guint    cap_n, cap_len;
} Period;

struct _SkimDigiRx {
  double  rate, offset, mid;            /* dial + mid − centre; mid above the dial */
  void   *r1;                           /* WDSP's, where the ratio is not whole   */
  SkimDecim *d1;                        /* … else the same, faster (decim.h)      */
  double *b1, *m1, *m2;
  fftw_complex *xf, *tin, *tout, *acc;  /* the sharp filter (NPART × PN spectra)  */
  double       *hf;                     /* its H, [NPART][2][2 PN]: re twice, ∓im */
  fftw_plan     fwd, inv;
  guint         xhead;
  guint   blk_n, fill, mid_n;
  double  ph[2], st[2];                 /* the shift's phasor and its step (re, im) */
  double  up_re, up_im, us_re, us_im;   /* … and the one back up (12 kHz)        */
  double  delay_us;                     /* the two filters' group delay          */
  gboolean anchored;                    /* the clock, as wspr.c                  */
  double  anchor_us;
  guint64 frames;
  Period  per[SKIM_DIGI_MAX_PERIODS];
  guint   nper;
  SkimDigiCycleCb cb;
  gpointer user;
  /* the stream (skim_digi_rx_set_stream): 100 ms blocks, a slow AGC */
  SkimDigiStreamCb scb;
  gpointer suser;
  double   s_ms;                        /* the audio's mean square, ~5 s         */
  gint16   sbuf[SKIM_DIGI_RATE / 10];
  guint    sn;
  double   s_t0_us;                     /* the block's first sample              */
};

/* flat over the window, gone before the dial (whose mirror it would be):
 * fc as create_resample(12 k, 12 k, fc, TAPS2, 1.0) designs it */
static void sharp_init(SkimDigiRx *rx, double fc) {
  rx->hf = g_aligned_alloc(NPART * 4 * PN, sizeof(double), 64);
  rx->xf = fftw_alloc_complex(NPART * PN);
  rx->tin = fftw_alloc_complex(PN);
  rx->tout = fftw_alloc_complex(PN);
  rx->acc = fftw_alloc_complex(PN);
  memset(rx->xf, 0, sizeof(fftw_complex) * NPART * PN);
  memset(rx->tin, 0, sizeof(fftw_complex) * PN);
  skim_fftw_lock();
  rx->fwd = fftw_plan_dft_1d(PN, rx->tin, rx->tout, FFTW_FORWARD, FFTW_ESTIMATE);
  rx->inv = fftw_plan_dft_1d(PN, rx->acc, rx->tout, FFTW_BACKWARD, FFTW_ESTIMATE);
  skim_fftw_unlock();
  const double fn = fc / SKIM_DIGI_RATE;
  double *h = fir_bandpass(NC2, -fn, fn, 1.0, 1, 0, 1.0);
  fftw_complex *t = fftw_alloc_complex(PN);
  for (guint p = 0; p < NPART; p++) {
    memset(t, 0, sizeof(fftw_complex) * PN);
    for (guint j = 0; j < PB && p * PB + j < NC2; j++) { t[j][0] = h[p * PB + j] / PN; }
    fftw_execute_dft(rx->fwd, t, rx->tout);
    double *hr = rx->hf + p * 4 * PN, *hi = hr + 2 * PN;
    for (guint k = 0; k < PN; k++) {
      hr[2 * k] = hr[2 * k + 1] = rx->tout[k][0];
      hi[2 * k] = -rx->tout[k][1];
      hi[2 * k + 1] = rx->tout[k][1];
    }
  }
  fftw_free(t);
  free(h);
  memset(rx->tin, 0, sizeof(fftw_complex) * PN);
  rx->xhead = 0;
}

/* acc[k] += x[k] · h[k], k < PN */
SKIM_CLONES
static void spec_mac(double *acc, const double *x, const double *h) {
  for (guint i = 0; i < 2 * PN; i += 8) {
    SkimV8d a, v, hr, hi;
    SKIM_LOAD(a, acc + i);
    SKIM_LOAD(v, x + i);
    SKIM_LOAD(hr, h + i);
    SKIM_LOAD(hi, h + 2 * PN + i);
    a += v * hr + __builtin_shufflevector(v, v, 1, 0, 3, 2, 5, 4, 7, 6) * hi;
    SKIM_STORE(acc + i, a);
  }
}

/* m1 (PB complex) → m2 (PB complex): one partition of the convolution */
static void sharp_run(SkimDigiRx *rx) {
  fftw_complex *tin = rx->tin;
  for (guint j = 0; j < PB; j++) {                 /* [the block before | this one] */
    tin[j][0] = tin[PB + j][0];
    tin[j][1] = tin[PB + j][1];
    tin[PB + j][0] = rx->m1[2 * j];
    tin[PB + j][1] = rx->m1[2 * j + 1];
  }
  fftw_execute_dft(rx->fwd, tin, rx->xf + rx->xhead * PN);
  fftw_complex *acc = rx->acc;
  memset(acc, 0, sizeof(fftw_complex) * PN);
  for (guint p = 0; p < NPART; p++) {              /* X of p blocks ago × H_p */
    const fftw_complex *x = rx->xf + ((rx->xhead + NPART - p) % NPART) * PN;
    spec_mac((double *)acc, (const double *)x, rx->hf + p * 4 * PN);
  }
  rx->xhead = (rx->xhead + 1) % NPART;
  fftw_execute(rx->inv);
  for (guint j = 0; j < PB; j++) {                 /* the circular part's tail is linear */
    rx->m2[2 * j] = rx->tout[PB + j][0];
    rx->m2[2 * j + 1] = rx->tout[PB + j][1];
  }
}

#ifdef SKIM_DIGI_RX_TEST
/* the gate's way in: the sharp filter alone, PB samples a call */
SkimDigiRx *skim_digi_rx_test_sharp_new(double fc) {
  SkimDigiRx *rx = g_new0(SkimDigiRx, 1);
  rx->m1 = g_new0(double, 2 * PB);
  rx->m2 = g_new0(double, 2 * PB);
  sharp_init(rx, fc);
  return rx;
}
void skim_digi_rx_test_sharp(SkimDigiRx *rx, const double *in, double *out) {
  memcpy(rx->m1, in, sizeof(double) * 2 * PB);
  sharp_run(rx);
  memcpy(out, rx->m2, sizeof(double) * 2 * PB);
}
#endif

SkimDigiRx *skim_digi_rx_new(double rate, double centre, double dial_hz, double lo_hz,
                             double hi_hz, const guint *period_ms, guint nperiods,
                             SkimDigiCycleCb cb, gpointer user) {
  SkimDigiRx *rx = g_new0(SkimDigiRx, 1);
  rx->rate = rate;
  rx->mid = (lo_hz + hi_hz) / 2;
  rx->offset = dial_hz + rx->mid - centre;
  rx->blk_n = (guint)(rate / 100);                       /* 10 ms                */
  rx->mid_n = SKIM_DIGI_RATE / 100;                      /* 120                  */
  rx->b1 = g_new0(double, 2 * rx->blk_n);
  rx->m1 = g_new0(double, 2 * (rx->mid_n + 8));
  rx->m2 = g_new0(double, 2 * (rx->mid_n + 8));
  if (rate >= SKIM_DIGI_RATE && (guint)rate == rate && (guint)rate % SKIM_DIGI_RATE == 0) {
    rx->d1 = skim_decim_new((guint)rate / SKIM_DIGI_RATE, rx->mid_n, SKIM_DIGI_RATE, FC1, TAPS1);
  } else {
    rx->r1 = create_resample(1, (int)rx->blk_n, rx->b1, rx->m1, (int)rate, SKIM_DIGI_RATE, FC1,
                             TAPS1, 1.0);
  }
  /* flat over the window, gone before the dial (whose mirror it would be) */
  sharp_init(rx, (hi_hz - lo_hz) / 2 + EDGE2);
  rx->ph[0] = 1;
  const double w = -2 * G_PI * rx->offset / rate;
  rx->st[0] = cos(w);
  rx->st[1] = sin(w);
  rx->up_re = 1;
  const double u = 2 * G_PI * rx->mid / SKIM_DIGI_RATE;
  rx->us_re = cos(u);
  rx->us_im = sin(u);
  rx->delay_us = 1e6 * ((TAPS1 / 2.0) / rate + (TAPS2 / 2.0) / SKIM_DIGI_RATE);
  rx->nper = MIN(nperiods, SKIM_DIGI_MAX_PERIODS);
  for (guint k = 0; k < rx->nper; k++) {
    Period *p = &rx->per[k];
    p->done_cycle = G_MININT64;
    p->period_us = period_ms[k] * 1000.0;
    p->cap_len = period_ms[k] * (SKIM_DIGI_RATE / 1000);
    p->cap = g_new0(float, p->cap_len);
  }
  rx->cb = cb;
  rx->user = user;
  return rx;
}

void skim_digi_rx_set_stream(SkimDigiRx *rx, SkimDigiStreamCb cb, gpointer user) {
  rx->scb = cb;
  rx->suser = user;
  rx->sn = 0;
  rx->s_ms = 0;
}

void skim_digi_rx_free(SkimDigiRx *rx) {
  if (!rx) { return; }
  if (rx->r1) { destroy_resample(rx->r1); }
  skim_fftw_lock();
  fftw_destroy_plan(rx->fwd);
  fftw_destroy_plan(rx->inv);
  skim_fftw_unlock();
  g_aligned_free(rx->hf);
  skim_decim_free(rx->d1);
  fftw_free(rx->xf);
  fftw_free(rx->tin);
  fftw_free(rx->tout);
  fftw_free(rx->acc);
  g_free(rx->b1);
  g_free(rx->m1);
  g_free(rx->m2);
  for (guint k = 0; k < rx->nper; k++) { g_free(rx->per[k].cap); }
  g_free(rx);
}

static void emit(SkimDigiRx *rx, guint k) {
  Period *p = &rx->per[k];
  double e = 0;
  for (guint i = 0; i < p->cap_n; i++) { e += (double)p->cap[i] * p->cap[i]; }
  const double rms = p->cap_n ? sqrt(e / p->cap_n) : 0;
  const double g = rms > 0 ? PCM_RMS / rms : 1.0;
  gint16 *pcm = g_new(gint16, p->cap_len);
  for (guint i = 0; i < p->cap_len; i++) {
    pcm[i] = (gint16)CLAMP(lround(p->cap[i] * g), -32767, 32767);
  }
  p->done_cycle = p->cap_cycle;
  p->capturing = FALSE;
  rx->cb(k, (gint64)llround(p->cap_cycle * p->period_us / 1000.0), pcm, p->cap_len, rx->user);
}

static void take(SkimDigiRx *rx, double t_us, double a) {
  if (rx->scb) {
    const double alpha = 1.0 / (SKIM_DIGI_STREAM_TAU_S * SKIM_DIGI_RATE);   /* digi_rx.h: undone by ohfd --digi-agc */
    rx->s_ms = rx->s_ms > 0 ? rx->s_ms + alpha * (a * a - rx->s_ms) : a * a;
    const double g = rx->s_ms > 0 ? PCM_RMS / sqrt(rx->s_ms) : 1.0;
    if (!rx->sn) { rx->s_t0_us = t_us; }
    rx->sbuf[rx->sn++] = (gint16)CLAMP(lround(a * g), -32767, 32767);
    if (rx->sn == G_N_ELEMENTS(rx->sbuf)) {
      rx->scb((gint64)llround(rx->s_t0_us / 1000.0), rx->sbuf, rx->sn, rx->suser);
      rx->sn = 0;
    }
  }
  for (guint k = 0; k < rx->nper; k++) {
    Period *p = &rx->per[k];
    const gint64 cyc = (gint64)floor(t_us / p->period_us);
    if (!p->capturing) {
      const double pos = t_us - (double)cyc * p->period_us;
      if (cyc == p->done_cycle || pos < 0 || pos >= 0.5e6) { continue; }
      p->capturing = TRUE;
      p->cap_cycle = cyc;
      p->cap_n = (guint)lround(pos * SKIM_DIGI_RATE / 1e6);   /* zeros: the late start */
      memset(p->cap, 0, sizeof(float) * p->cap_len);
    }
    p->cap[p->cap_n] = (float)a;
    if (++p->cap_n >= p->cap_len) { emit(rx, k); }
  }
}

/* n samples of the block, the dial's window shifted to 0 Hz, for xresample. */
static void shift(SkimDigiRx *rx, const float *iq, guint n) {
  double pr = rx->ph[0], pi = rx->ph[1];
  double *o = rx->b1 + 2 * (gsize)rx->fill;
  for (guint i = 0; i < n; i++) {
    const double re = iq[2 * i], im = iq[2 * i + 1];
    o[2 * i] = re * pr - im * pi;
    o[2 * i + 1] = re * pi + im * pr;
    const double p = pr * rx->st[0] - pi * rx->st[1];
    pi = pr * rx->st[1] + pi * rx->st[0];
    pr = p;
  }
  rx->ph[0] = pr;
  rx->ph[1] = pi;
}

void skim_digi_rx_feed(SkimDigiRx *rx, const float *iq, guint n, gint64 t_end_us) {
  if (!n) { return; }
  /* the clock exactly as wspr.c's: a gap of a second or more starts it
   * again (and drops the captures), else the anchor follows the earliest
   * arrivals fast and the late ones slowly */
  const double t_meas = (double)t_end_us - (n - 1) * 1e6 / rx->rate;
  const double t_pred = rx->anchor_us + rx->frames * 1e6 / rx->rate;
  if (!rx->anchored || fabs(t_meas - t_pred) > 1e6) {
    rx->anchored = TRUE;
    rx->anchor_us = t_meas;
    rx->frames = 0;
    for (guint k = 0; k < rx->nper; k++) { rx->per[k].capturing = FALSE; }
  } else {
    const double e = t_meas - t_pred;
    rx->anchor_us += e < 0 ? 0.05 * e : 0.002 * e;
  }
  for (guint i = 0; i < n;) {
    const guint m1 = MIN(n - i, rx->blk_n - rx->fill);
    if (rx->d1) {
      skim_decim_shift(rx->d1, iq + 2 * i, m1, rx->ph, rx->st);
    } else {
      shift(rx, iq + 2 * i, m1);
    }
    i += m1;
    rx->fill += m1;
    rx->frames += m1;
    if (rx->fill < rx->blk_n) { break; }
    rx->fill = 0;
    double norm = 1.0 / hypot(rx->ph[0], rx->ph[1]);       /* the phasor stays on the circle */
    rx->ph[0] *= norm;
    rx->ph[1] *= norm;
    if (rx->d1) {
      skim_decim_run(rx->d1, rx->m1);
    } else if (xresample(rx->r1) != (int)rx->mid_n) {
      continue;
    }
    sharp_run(rx);
    const int m = (int)rx->mid_n;
    const double t_blk = rx->anchor_us + (rx->frames - 1) * 1e6 / rx->rate - rx->delay_us;
    for (int j = 0; j < m; j++) {
      /* back up by the window's middle: the real part is the USB audio */
      const double a = rx->m2[2 * j] * rx->up_re - rx->m2[2 * j + 1] * rx->up_im;
      const double ur = rx->up_re * rx->us_re - rx->up_im * rx->us_im;
      rx->up_im = rx->up_re * rx->us_im + rx->up_im * rx->us_re;
      rx->up_re = ur;
      take(rx, t_blk - (m - 1 - j) * 1e6 / SKIM_DIGI_RATE, a);
    }
    norm = 1.0 / hypot(rx->up_re, rx->up_im);
    rx->up_re *= norm;
    rx->up_im *= norm;
  }
}

char *skim_digi_write_wav(const char *dir, gint64 start_ms, const gint16 *pcm, guint n,
                          GError **error) {
  GDateTime *dt = g_date_time_new_from_unix_utc(start_ms / 1000);
  char *name = g_date_time_format(dt, "%y%m%d_%H%M%S.wav");
  g_date_time_unref(dt);
  char *path = g_build_filename(dir, name, NULL);
  g_free(name);
  const guint32 data = n * 2, riff = 36 + data, fmt = 16, rate = SKIM_DIGI_RATE,
                byte_rate = SKIM_DIGI_RATE * 2;
  const guint16 pcm_fmt = 1, ch = 1, align = 2, bits = 16;
  const gsize len = 44 + data;
  guint8 *buf = g_malloc(len), *p = buf;
#define PUT(src, k) do { memcpy(p, (src), (k)); p += (k); } while (0)
  PUT("RIFF", 4); PUT(&riff, 4); PUT("WAVEfmt ", 8); PUT(&fmt, 4); PUT(&pcm_fmt, 2);
  PUT(&ch, 2); PUT(&rate, 4); PUT(&byte_rate, 4); PUT(&align, 2); PUT(&bits, 2);
  PUT("data", 4); PUT(&data, 4); PUT(pcm, data);
#undef PUT
  const gboolean ok = g_file_set_contents(path, (const char *)buf, (gssize)len, error);
  g_free(buf);
  if (!ok) { g_clear_pointer(&path, g_free); }
  return path;
}
