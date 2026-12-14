/*
 * ionospotter-phase-truth — what phasing really gave, counted on the samples
 * (docs/PHASING.md, "The truth bench").
 *
 *   SKIM_DUMP_PHASE=DIR ionospotter-replay A.cf32      (a pair, any mode)
 *   ionospotter-phase-truth DIR [--label NAME] [--gap S] [--min-mark S]
 *
 * The replay's dump holds every channel's samples of antenna A, antenna B
 * and the combiner's output, the coefficients each block was made with, the
 * decoder's mark probability, the combiner's numbers after each update
 * (upd.tsv) and what every station report was told (ev.tsv). This tool
 * needs none of the combiner's estimates: it finds the keying itself and
 * measures A, B and the output on the very same samples.
 *
 * The keying (mask E): each antenna's power against its own floor (the
 * lower quartile of 10-s blocks), the two summed, averaged over 3 frames;
 * a mark starts over HI and lasts while over LO. Nothing of the output or
 * the weights is in it, so every way of combining is judged on the same
 * samples. Marks closer than --gap (0.7 s) are one transmission. Its
 * signal = the marks' covariance (2 frames off each edge) − the noise's;
 * its noise = the frames of the transmission ± 2 s that lie 8 frames or
 * more from any mark (the channel filter rings past a key-up).
 *
 * Per transmission (a "T" line):
 *   snr_a, snr_b, snr_y   (mark − space) / space of A, B and the output
 *   g_y                   the output over the better antenna
 *   g_mrc, g_opt          the best one weight for the whole transmission
 *                         could give: noise taken as independent / with its
 *                         correlation — what there was to gain
 *   share_a               A's branch of the output's signal power, exact:
 *                         Σ Re(ca·a·y*) in marks − in spaces, of the same
 *                         for both branches (they add up to the output)
 *   coh                   |S_ab|² / (S_aa·S_bb) of the signal: under 1 = its
 *                         phase or the antennas' ratio moved meanwhile
 *   m_*                   the combiner's own measured numbers at its end
 *   wchg                  how far the weight moved over it and the 2 s
 *                         before (whose spaces are its noise): the largest
 *                         1 − |w₀ᴴw|² / (|w₀|²·|w|²) against the weight 2 s
 *                         before it (0 = one weight all through, 1 = a
 *                         weight at right angles — a null turned on or off)
 * and the same with the decoder's marks in place of mask E ("D" lines): what
 * the combiner's measurement converges to.
 *
 * Per station report (an "S" line): what the report said (gain, B − A,
 * A's share, how) beside the truth of the transmission it belongs to — the
 * latest one keyed in its channel (± 1) in the 4 s before it.
 *
 * Plain C + GLib; reads a channel at a time.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <complex.h>
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/phase2x2.h"

#define HI        6.0     /* a mark starts: the whitened sum (2 in noise) over this */
#define LO        3.5     /* … and lasts while over this                           */
#define MIN_MARK  4       /* frames                                                */
#define ERODE     2       /* frames off each edge of a mark                        */
#define REPORT_LAG_S 4.0  /* a report names the transmission keyed this long before it, at most */
#define GUARD     8       /* a space counts this far from any mark                 */
#define FLOOR_S   10.0    /* the floor's blocks                                    */

typedef struct {
  guint   n;
  float  *a, *b, *y;      /* interleaved I/Q */
  float  *ca, *cb;        /* the coefficients a frame was made with */
  float  *p;              /* the decoder's mark probability, shifted to its frame */
} Chan;

typedef struct {
  char   kind;            /* 'E' or 'D' */
  guint  chan;
  double hz, t0, t1, mark_s;
  double snr_a, snr_b, snr_y, g_y, g_mrc, g_opt, ab, share_a, coh, deg;
  double rec_err;
  double d_mark, d_space, d_held;   /* mask E's marks the decoder called marks, its
                                     * spaces it called spaces; the marks it judged at all */
  /* the combiner's own, at the end */
  gboolean have_m;
  double m_a, m_b, m_y, m_gain, m_ab;
  int    m_meas, m_guard, m_layer2;
  char   m_how[8];
  /* the channel's own noise (the transmission's spaces), and the combiner's
   * noise there, B over A, dB; its estimate of B − A and of its own gain */
  double n_ba, m_n_ba, m_est_ab, m_est_gain;
  int    m_steered;
  /* its keying: marks, their median and longest, ms — a CW station's are
   * many and short; a noise pulse or a carrier is one long one */
  guint  n_el;
  double el_med_ms, el_max_ms;
  double wchg;
} Tx;

typedef struct {
  double t;
  guint  chan;
  double ca[2], cb[2];
  int    steered, layer2, corr, meas, guard;
  char   how[8];
  double msnr[3], mgain, mab;
  double sig_a, sig_b, noise_a, noise_b, gain_app;
} Upd;

static double g_rate = 250.0, g_spacing = 125.0, g_gap_s = 0.7, g_min_mark_s = 0.5;
static guint  g_nchan, g_delay;
static double g_centre;
static GArray *g_tx, *g_upd;
static const char *g_label = "";

static double db(double x) { return x > 0 ? 10.0 * log10(x) : -99.0; }

static int cmp_f(const void *x, const void *y) {
  const float a = *(const float *)x, b = *(const float *)y;
  return a < b ? -1 : a > b;
}

static gboolean chan_load(const char *dir, guint c, Chan *ch) {
  char name[32];
  g_snprintf(name, sizeof name, "ch%04u.f32", c);
  char *fn = g_build_filename(dir, name, NULL);
  char *raw = NULL;
  gsize len = 0;
  const gboolean ok = g_file_get_contents(fn, &raw, &len, NULL);
  g_free(fn);
  memset(ch, 0, sizeof(*ch));
  if (!ok) { return FALSE; }
  const guint nrec = (guint)(len / (7 * sizeof(float)));
  const float *r = (const float *)raw;
  ch->a = g_new(float, 2 * nrec);
  ch->b = g_new(float, 2 * nrec);
  ch->y = g_new(float, 2 * nrec);
  ch->ca = g_new(float, 2 * nrec);
  ch->cb = g_new(float, 2 * nrec);
  float *praw = g_new(float, nrec);
  guint n = 0;
  float pca[2] = { 1, 0 }, pcb[2] = { 0, 0 };
  for (guint i = 0; i < nrec;) {
    if (r[7 * i + 6] != -100.0f) { i++; continue; }      /* not a header: skip */
    const guint m = (guint)r[7 * i];
    const float eca[2] = { r[7 * i + 1], r[7 * i + 2] }, ecb[2] = { r[7 * i + 3], r[7 * i + 4] };
    i++;
    for (guint k = 0; k < m && i < nrec; k++, i++) {
      const float *x = r + 7 * i;
      const float t = (float)(k + 1) / (float)m;
      ch->a[2 * n] = x[0];
      ch->a[2 * n + 1] = x[1];
      ch->b[2 * n] = x[2];
      ch->b[2 * n + 1] = x[3];
      ch->y[2 * n] = x[4];
      ch->y[2 * n + 1] = x[5];
      ch->ca[2 * n] = pca[0] + t * (eca[0] - pca[0]);
      ch->ca[2 * n + 1] = pca[1] + t * (eca[1] - pca[1]);
      ch->cb[2 * n] = pcb[0] + t * (ecb[0] - pcb[0]);
      ch->cb[2 * n + 1] = pcb[1] + t * (ecb[1] - pcb[1]);
      praw[n] = x[6];
      n++;
    }
    pca[0] = eca[0];
    pca[1] = eca[1];
    pcb[0] = ecb[0];
    pcb[1] = ecb[1];
  }
  ch->n = n;
  ch->p = g_new(float, MAX(n, 1u));
  for (guint j = 0; j < n; j++) { ch->p[j] = j + g_delay < n ? praw[j + g_delay] : -2.0f; }
  g_free(praw);
  g_free(raw);
  return n > 0;
}

static void chan_free(Chan *ch) {
  g_free(ch->a);
  g_free(ch->b);
  g_free(ch->y);
  g_free(ch->ca);
  g_free(ch->cb);
  g_free(ch->p);
}

/* An antenna's noise a frame: the lower quartile of 10-s blocks as a mean
 * (exponential power: P25 = 0.2877·mean), each block the median of itself
 * and its neighbours. */
static void floor_of(const float *x, guint n, float *out) {
  const guint blk = (guint)(FLOOR_S * g_rate);
  const guint nb = MAX(1u, (n + blk / 2) / blk);
  double *f = g_new(double, nb);
  float *tmp = g_new(float, blk * 2 + 2);
  for (guint k = 0; k < nb; k++) {
    const guint i0 = k * blk, i1 = k + 1 == nb ? n : MIN(n, (k + 1) * blk);
    guint m = 0;
    for (guint i = i0; i < i1 && m < blk * 2; i++) {
      tmp[m++] = x[2 * i] * x[2 * i] + x[2 * i + 1] * x[2 * i + 1];
    }
    qsort(tmp, m, sizeof(float), cmp_f);
    f[k] = m ? tmp[m / 4] / 0.2877 : 0.0;
  }
  for (guint k = 0; k < nb; k++) {
    double v[3] = { f[k ? k - 1 : k], f[k], f[k + 1 < nb ? k + 1 : k] };
    if (v[0] > v[1]) { const double t = v[0]; v[0] = v[1]; v[1] = t; }
    if (v[1] > v[2]) { const double t = v[1]; v[1] = v[2]; v[2] = t; }
    if (v[0] > v[1]) { const double t = v[0]; v[0] = v[1]; v[1] = t; }
    const guint i0 = k * blk, i1 = k + 1 == nb ? n : MIN(n, (k + 1) * blk);
    for (guint i = i0; i < i1; i++) { out[i] = (float)v[1]; }
  }
  g_free(tmp);
  g_free(f);
}

/* mask E: 1 = mark */
static void mask_energy(const Chan *ch, guint8 *mk) {
  const guint n = ch->n;
  float *na = g_new(float, n), *nb = g_new(float, n), *e = g_new(float, n);
  floor_of(ch->a, n, na);
  floor_of(ch->b, n, nb);
  for (guint i = 0; i < n; i++) {
    const double pa = (double)ch->a[2 * i] * ch->a[2 * i] + (double)ch->a[2 * i + 1] * ch->a[2 * i + 1];
    const double pb = (double)ch->b[2 * i] * ch->b[2 * i] + (double)ch->b[2 * i + 1] * ch->b[2 * i + 1];
    e[i] = (float)((na[i] > 0 ? pa / na[i] : 0) + (nb[i] > 0 ? pb / nb[i] : 0));
  }
  gboolean on = FALSE;
  for (guint i = 0; i < n; i++) {
    const double s = (e[i ? i - 1 : i] + e[i] + e[i + 1 < n ? i + 1 : i]) / 3.0;
    if (!on && s > HI) { on = TRUE; } else if (on && s < LO) { on = FALSE; }
    mk[i] = on;
  }
  /* marks shorter than MIN_MARK go */
  for (guint i = 0; i < n;) {
    if (!mk[i]) { i++; continue; }
    guint j = i;
    while (j < n && mk[j]) { j++; }
    if (j - i < MIN_MARK) { memset(mk + i, 0, j - i); }
    i = j;
  }
  g_free(na);
  g_free(nb);
  g_free(e);
}

/* mask D: the decoder's own (1 mark, 0 space, 2 neither) */
static void mask_decoder(const Chan *ch, guint8 *mk) {
  for (guint i = 0; i < ch->n; i++) { mk[i] = ch->p[i] >= 0.75f ? 1 : ch->p[i] >= 0 && ch->p[i] <= 0.25f ? 0 : 2; }
}

typedef struct {
  P2Cov  r;
  double py, ya, yb;       /* the output's power; A's and B's branch of it */
  guint  n;
} Acc;

static void acc_add(Acc *q, const Chan *ch, guint i, double *err) {
  const p2_cplx a = ch->a[2 * i] + I * ch->a[2 * i + 1], b = ch->b[2 * i] + I * ch->b[2 * i + 1];
  const p2_cplx y = ch->y[2 * i] + I * ch->y[2 * i + 1];
  const p2_cplx ca = ch->ca[2 * i] + I * ch->ca[2 * i + 1], cb = ch->cb[2 * i] + I * ch->cb[2 * i + 1];
  q->r.r11 += creal(a * conj(a));
  q->r.r22 += creal(b * conj(b));
  q->r.r12 += a * conj(b);
  q->py += creal(y * conj(y));
  q->ya += creal(ca * a * conj(y));
  q->yb += creal(cb * b * conj(y));
  q->n++;
  if (err) {
    const double d = cabs(ca * a + cb * b - y), m = cabs(y);
    if (m > 0 && d / m > *err) { *err = d / m; }
  }
}

static void acc_mean(Acc *q) {
  if (!q->n) { return; }
  q->r.r11 /= q->n;
  q->r.r22 /= q->n;
  q->r.r12 /= q->n;
  q->py /= q->n;
  q->ya /= q->n;
  q->yb /= q->n;
}

/* The best SINR one weight gives a signal S in noise N: the largest
 * eigenvalue of N^-1/2 S N^-1/2 (N as given: with r12, or without). The
 * weight's SINR is then counted on the true S and N. */
static double best_sinr(const P2Cov *S, const P2Cov *Ntrue, gboolean corr) {
  P2Cov N = *Ntrue;
  if (!corr) { N.r12 = 0; }
  /* Cholesky N = L·Lᴴ, L = [[l11, 0], [l21, l22]] */
  if (!(N.r11 > 0)) { return 0; }
  const double l11 = sqrt(N.r11);
  const p2_cplx l21 = conj(N.r12) / l11;
  const double d = N.r22 - creal(l21 * conj(l21));
  if (!(d > 0)) { return 0; }
  const double l22 = sqrt(d);
  /* M = L⁻¹ S L⁻ᴴ */
  const p2_cplx s11 = S->r11, s12 = S->r12, s22 = S->r22;
  const p2_cplx x11 = s11 / l11, x12 = s12 / l11;                       /* L⁻¹ S, row 1 */
  const p2_cplx x21 = (conj(s12) - l21 * x11) / l22, x22 = (s22 - l21 * x12) / l22;
  P2Cov M;
  M.r11 = creal(x11 / l11);
  const p2_cplx m12 = (x12 - x11 * conj(l21) / l11) / l22;
  M.r12 = m12;
  M.r22 = creal((x22 - x21 * conj(l21) / l11) / l22);
  p2_cplx u[2];
  p2_principal(&M, u);
  /* w = L⁻ᴴ u */
  p2_cplx w[2];
  w[1] = u[1] / l22;
  w[0] = (u[0] - conj(l21) * w[1]) / l11;
  const double num = creal(conj(w[0]) * w[0]) * S->r11 + creal(conj(w[1]) * w[1]) * S->r22 +
                     2.0 * creal(conj(w[0]) * S->r12 * w[1]);
  const double den = p2_quad(Ntrue, w);
  return den > 0 ? num / den : 0;
}

static const Upd *upd_at(guint chan, double t) {
  const Upd *best = NULL;
  for (guint i = 0; i < g_upd->len; i++) {
    const Upd *u = &g_array_index(g_upd, Upd, i);
    if (u->chan != chan || u->t > t + 1.5) { continue; }
    if (u->t < t - 3.0) { continue; }
    if (!best || fabs(u->t - t) < fabs(best->t - t)) { best = u; }
  }
  return best;
}

/* The transmissions of a channel under one mask. */
static void transmissions(const Chan *ch, guint c, double hz, const guint8 *mk, char kind) {
  const guint n = ch->n;
  const guint gap = (guint)(g_gap_s * g_rate), pad = (guint)(2.0 * g_rate);
  /* how far each frame is from a mark (capped) */
  guint8 *far = g_new(guint8, n);
  {
    guint d = 255;
    for (guint i = 0; i < n; i++) {
      d = mk[i] == 1 ? 0 : MIN(d + 1, 255u);
      far[i] = (guint8)d;
    }
    d = 255;
    for (guint i = n; i-- > 0;) {
      d = mk[i] == 1 ? 0 : MIN(d + 1, 255u);
      if (d < far[i]) { far[i] = (guint8)d; }
    }
  }
  const guint erode = kind == 'E' ? ERODE : 0, guard = kind == 'E' ? GUARD : 1;
  for (guint i = 0; i < n;) {
    if (mk[i] != 1) { i++; continue; }
    /* a transmission: marks no further apart than gap */
    guint i0 = i, i1 = i, last = i;
    for (guint j = i; j < n; j++) {
      if (mk[j] == 1) { last = j; } else if (j - last > gap) { break; }
      i1 = last + 1;
    }
    i = i1;
    Acc m = { 0 }, s = { 0 };
    double err = 0;
    guint dmm = 0, dmj = 0, dss = 0, dsj = 0;
    for (guint j = i0; j < i1; j++) {
      if (mk[j] != 1) { continue; }
      /* inside its mark by erode frames */
      gboolean in = TRUE;
      for (guint e = 1; e <= erode && in; e++) {
        in = j >= e && j + e < n && mk[j - e] == 1 && mk[j + e] == 1;
      }
      if (in) {
        acc_add(&m, ch, j, &err);
        if (ch->p[j] >= 0) { dmj++; dmm += ch->p[j] >= 0.75f; }
      }
    }
    const guint s0 = i0 > pad ? i0 - pad : 0, s1 = MIN(n, i1 + pad);
    for (guint j = s0; j < s1; j++) {
      if (mk[j] == 0 && far[j] >= guard) {
        acc_add(&s, ch, j, NULL);
        if (ch->p[j] >= 0) { dsj++; dss += ch->p[j] <= 0.25f; }
      }
    }
    if (m.n < g_min_mark_s * g_rate || s.n < 0.5 * g_rate) { continue; }
    guint nel = 0, elmax = 0, els[512];
    for (guint j = i0; j < i1;) {
      if (mk[j] != 1) { j++; continue; }
      guint e = j;
      while (e < i1 && mk[e] == 1) { e++; }
      if (nel < 512) { els[nel++] = e - j; }
      elmax = MAX(elmax, e - j);
      j = e;
    }
    for (guint a2 = 1; a2 < nel; a2++) {             /* sorted: few of them */
      const guint v = els[a2];
      guint b2 = a2;
      while (b2 > 0 && els[b2 - 1] > v) { els[b2] = els[b2 - 1]; b2--; }
      els[b2] = v;
    }
    double wchg = 0;
    {
      const guint w0 = i0 > pad ? i0 - pad : 0;
      const double complex a0 = ch->ca[2 * w0] + I * ch->ca[2 * w0 + 1];
      const double complex b0 = ch->cb[2 * w0] + I * ch->cb[2 * w0 + 1];
      const double n0 = creal(a0 * conj(a0)) + creal(b0 * conj(b0));
      for (guint j = w0; j < i1 && n0 > 0; j++) {
        const double complex aj = ch->ca[2 * j] + I * ch->ca[2 * j + 1];
        const double complex bj = ch->cb[2 * j] + I * ch->cb[2 * j + 1];
        const double nj = creal(aj * conj(aj)) + creal(bj * conj(bj));
        const double complex d = conj(a0) * aj + conj(b0) * bj;
        if (nj > 0) { wchg = MAX(wchg, 1.0 - creal(d * conj(d)) / (n0 * nj)); }
      }
    }
    acc_mean(&m);
    acc_mean(&s);
    const P2Cov S = { m.r.r11 - s.r.r11, m.r.r22 - s.r.r22, m.r.r12 - s.r.r12 };
    Tx t = { .kind = kind, .chan = c, .hz = hz, .t0 = i0 / g_rate, .t1 = i1 / g_rate,
             .mark_s = m.n / g_rate, .rec_err = err,
             .d_mark = dmj ? (double)dmm / dmj : NAN, .d_space = dsj ? (double)dss / dsj : NAN,
             .d_held = m.n ? (double)dmj / m.n : 0.0,
             .n_el = nel, .el_med_ms = nel ? 1e3 * els[nel / 2] / g_rate : 0.0,
             .el_max_ms = 1e3 * elmax / g_rate, .wchg = wchg };
    const double sa = S.r11 / s.r.r11, sb = S.r22 / s.r.r22, sy = (m.py - s.py) / s.py;
    const double best = MAX(sa, sb);
    if (!(best > 0.05)) { continue; }                /* nothing there on either antenna */
    t.snr_a = db(sa);
    t.snr_b = db(sb);
    t.snr_y = db(sy);
    t.g_y = db(sy) - db(best);
    t.ab = db(sb) - db(sa);
    t.g_mrc = db(best_sinr(&S, &s.r, FALSE)) - db(best);
    t.g_opt = db(best_sinr(&S, &s.r, TRUE)) - db(best);
    const double ya = m.ya - s.ya, yb = m.yb - s.yb;
    t.share_a = ya + yb > 0 ? CLAMP(ya / (ya + yb), 0.0, 1.0) : NAN;
    t.coh = S.r11 > 0 && S.r22 > 0 ? creal(S.r12 * conj(S.r12)) / (S.r11 * S.r22) : NAN;
    t.deg = carg(conj(S.r12)) * 180.0 / G_PI;        /* B against A */
    const Upd *u = upd_at(c, t.t1);
    if (u) {
      t.have_m = TRUE;
      t.m_meas = u->meas;
      t.m_guard = u->guard;
      t.m_layer2 = u->layer2;
      t.m_a = u->msnr[0];
      t.m_b = u->msnr[1];
      t.m_y = u->msnr[2];
      t.m_gain = u->mgain;
      t.m_ab = u->mab;
      g_strlcpy(t.m_how, u->how, sizeof t.m_how);
      t.m_steered = u->steered;
      t.m_n_ba = u->noise_a > 0 && u->noise_b > 0 ? db(u->noise_b / u->noise_a) : NAN;
      t.m_est_ab = u->sig_a > 0 && u->sig_b > 0 && u->noise_a > 0 && u->noise_b > 0
                       ? db((u->sig_b / u->noise_b) / (u->sig_a / u->noise_a)) : NAN;
      t.m_est_gain = u->gain_app;
    } else {
      t.m_n_ba = t.m_est_ab = t.m_est_gain = NAN;
    }
    t.n_ba = s.r.r11 > 0 && s.r.r22 > 0 ? db(s.r.r22 / s.r.r11) : NAN;
    g_array_append_val(g_tx, t);
  }
  g_free(far);
}

static void upd_load(const char *dir) {
  char *fn = g_build_filename(dir, "upd.tsv", NULL), *body = NULL;
  g_upd = g_array_new(FALSE, TRUE, sizeof(Upd));
  if (g_file_get_contents(fn, &body, NULL, NULL)) {
    gchar **lines = g_strsplit(body, "\n", -1);
    for (gchar **l = lines; *l; l++) {
      if (!**l || **l == '#') { continue; }
      gchar **f = g_strsplit(*l, "\t", -1);
      if (g_strv_length(f) >= 26) {
        Upd u = { 0 };
        u.t = g_ascii_strtod(f[0], NULL);
        u.chan = (guint)g_ascii_strtoull(f[1], NULL, 10);
        u.ca[0] = g_ascii_strtod(f[3], NULL);
        u.ca[1] = g_ascii_strtod(f[4], NULL);
        u.cb[0] = g_ascii_strtod(f[5], NULL);
        u.cb[1] = g_ascii_strtod(f[6], NULL);
        u.steered = atoi(f[7]);
        u.layer2 = atoi(f[8]);
        u.corr = atoi(f[9]);
        g_strlcpy(u.how, f[10], sizeof u.how);
        u.sig_a = g_ascii_strtod(f[11], NULL);
        u.sig_b = g_ascii_strtod(f[12], NULL);
        u.noise_a = g_ascii_strtod(f[13], NULL);
        u.noise_b = g_ascii_strtod(f[14], NULL);
        u.gain_app = g_ascii_strtod(f[15], NULL);
        u.meas = atoi(f[17]);
        u.msnr[0] = g_ascii_strtod(f[18], NULL);
        u.msnr[1] = g_ascii_strtod(f[19], NULL);
        u.msnr[2] = g_ascii_strtod(f[20], NULL);
        u.mgain = g_ascii_strtod(f[21], NULL);
        u.mab = g_ascii_strtod(f[23], NULL);
        u.guard = atoi(f[24]);
        g_array_append_val(g_upd, u);
      }
      g_strfreev(f);
    }
    g_strfreev(lines);
  }
  g_free(body);
  g_free(fn);
}

/* The station reports beside the truth. */
static void events(const char *dir) {
  char *fn = g_build_filename(dir, "ev.tsv", NULL), *body = NULL;
  if (!g_file_get_contents(fn, &body, NULL, NULL)) { g_free(fn); return; }
  g_free(fn);
  gchar **lines = g_strsplit(body, "\n", -1);
  for (gchar **l = lines; *l; l++) {
    if (!**l || **l == '#') { continue; }
    gchar **f = g_strsplit(*l, "\t", -1);
    if (g_strv_length(f) < 17) { g_strfreev(f); continue; }
    const double t = g_ascii_strtod(f[0], NULL);
    const guint c = (guint)g_ascii_strtoull(f[1], NULL, 10);
    /* its transmission: the one keyed when the report was read — the
     * latest that had begun and was not over REPORT_LAG_S before (a decoder
     * reads a word after its end); its own channel before a neighbour.
     * Not "the most keyed time of the last 20 s": on a run frequency that
     * is the running station, whoever the report names. */
    const Tx *best = NULL;
    double bs = -1e300;
    for (guint i = 0; i < g_tx->len; i++) {
      const Tx *x = &g_array_index(g_tx, Tx, i);
      if (x->kind != 'E') { continue; }
      const guint dc = (x->chan + g_nchan - c) % g_nchan;
      if (!(dc == 0 || dc == 1 || dc == g_nchan - 1)) { continue; }
      if (x->t1 < t - REPORT_LAG_S || x->t0 > t) { continue; }
      const double w = MIN(x->t1, t) - (dc == 0 ? 0.0 : 2.0);
      if (w > bs) { bs = w; best = x; }
    }
    printf("S\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s", g_label, f[0], f[1], f[2], f[3], f[4], f[5],
           f[6], f[8], f[10], f[11], f[12], f[13], f[16]);
    if (best) {
      printf("\t%.1f\t%.1f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.3f\t%.2f\t%.2f\n", best->t0, best->t1, best->snr_a,
             best->snr_b, best->snr_y, best->g_y, best->ab, best->share_a, best->g_mrc, best->coh);
    } else {
      printf("\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\n");
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(body);
}

int main(int argc, char **argv) {
  const char *dir = NULL;
  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) { g_label = argv[++i]; }
    else if (strcmp(argv[i], "--gap") == 0 && i + 1 < argc) { g_gap_s = g_ascii_strtod(argv[++i], NULL); }
    else if (strcmp(argv[i], "--min-mark") == 0 && i + 1 < argc) { g_min_mark_s = g_ascii_strtod(argv[++i], NULL); }
    else if (argv[i][0] != '-' && !dir) { dir = argv[i]; }
    else {
      fprintf(stderr, "usage: ionospotter-phase-truth DIR [--label NAME] [--gap S] [--min-mark S]\n");
      return 2;
    }
  }
  if (!dir) {
    fprintf(stderr, "usage: ionospotter-phase-truth DIR [--label NAME] [--gap S] [--min-mark S]\n");
    return 2;
  }
  char *fn = g_build_filename(dir, "dump.meta", NULL), *body = NULL;
  if (!g_file_get_contents(fn, &body, NULL, NULL)) {
    fprintf(stderr, "%s: no dump.meta (SKIM_DUMP_PHASE of a phased replay)\n", dir);
    return 2;
  }
  g_free(fn);
  char mode[16] = "?";
  {
    gchar **lines = g_strsplit(body, "\n", -1);
    for (gchar **l = lines; *l; l++) {
      if (g_str_has_prefix(*l, "nchan ")) { g_nchan = (guint)g_ascii_strtoull(*l + 6, NULL, 10); }
      else if (g_str_has_prefix(*l, "rate ")) { g_rate = g_ascii_strtod(*l + 5, NULL); }
      else if (g_str_has_prefix(*l, "spacing ")) { g_spacing = g_ascii_strtod(*l + 8, NULL); }
      else if (g_str_has_prefix(*l, "mode ")) { g_strlcpy(mode, *l + 5, sizeof mode); }
    }
    g_strfreev(lines);
    g_free(body);
  }
  fn = g_build_filename(dir, "delay", NULL);
  if (g_file_get_contents(fn, &body, NULL, NULL)) {
    char *end = NULL;
    g_delay = (guint)g_ascii_strtoull(body, &end, 10);
    if (end && *end) { g_centre = g_ascii_strtod(end, NULL); }
    g_free(body);
  }
  g_free(fn);
  if (!g_nchan || !(g_rate > 0)) {
    fprintf(stderr, "%s: a bad dump.meta\n", dir);
    return 2;
  }
  upd_load(dir);
  g_tx = g_array_new(FALSE, TRUE, sizeof(Tx));
  printf("# %s: %u channels at %.0f Hz, mode %s, mark_prob lag %u frames\n", dir, g_nchan, g_rate, mode, g_delay);
  printf("# T label kind chan hz t0 t1 mark_s snr_a snr_b snr_y g_y g_mrc g_opt ab share_a coh deg | "
         "m_meas m_guard m_layer2 m_how m_a m_b m_y m_gain m_ab | rec_err d_held d_mark d_space n_ba m_n_ba m_est_ab m_est_gain m_steered n_el el_med_ms el_max_ms wchg\n");
  double worst = 0;
  for (guint c = 0; c < g_nchan; c++) {
    Chan ch;
    if (!chan_load(dir, c, &ch)) { chan_free(&ch); continue; }
    /* the channel's offset from the band's centre: index 0 = centre,
     * 1..M/2 above, M/2+1..M-1 below */
    const double hz = g_centre + (c <= g_nchan / 2 ? (double)c : (double)c - g_nchan) * g_spacing;
    guint8 *mk = g_new(guint8, ch.n);
    const guint before = g_tx->len;
    mask_energy(&ch, mk);
    transmissions(&ch, c, hz, mk, 'E');
    mask_decoder(&ch, mk);
    transmissions(&ch, c, hz, mk, 'D');
    for (guint i = before; i < g_tx->len; i++) {
      const Tx *t = &g_array_index(g_tx, Tx, i);
      printf("T\t%s\t%c\t%u\t%.0f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.3f\t%.3f\t%.0f", g_label,
             t->kind, t->chan, t->hz, t->t0, t->t1, t->mark_s, t->snr_a, t->snr_b, t->snr_y, t->g_y, t->g_mrc,
             t->g_opt, t->ab, t->share_a, t->coh, t->deg);
      if (t->have_m) {
        printf("\t%d\t%d\t%d\t%s\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f", t->m_meas, t->m_guard, t->m_layer2,
               t->m_how[0] ? t->m_how : "-", t->m_a, t->m_b, t->m_y, t->m_gain, t->m_ab);
      } else {
        printf("\t-\t-\t-\t-\t-\t-\t-\t-\t-");
      }
      printf("\t%.2g\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%d", t->rec_err, t->d_held, t->d_mark, t->d_space,
             t->n_ba, t->m_n_ba, t->m_est_ab, t->m_est_gain, t->m_steered);
      printf("\t%u\t%.0f\t%.0f\t%.3f\n", t->n_el, t->el_med_ms, t->el_max_ms, t->wchg);
      if (t->rec_err > worst) { worst = t->rec_err; }
    }
    g_free(mk);
    chan_free(&ch);
  }
  printf("# S label t chan hz call cq snr gain ab share held meas how meter | t0 t1 snr_a snr_b snr_y g_y ab share_a g_mrc coh\n");
  events(dir);
  printf("# %u transmissions; the output rebuilt from A, B and the coefficients: worst error %.2g of a frame\n",
         g_tx->len, worst);
  return 0;
}
