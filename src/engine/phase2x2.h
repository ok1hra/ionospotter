/* phase2x2.h — the 2×2 Hermitian algebra of two-antenna phasing.
 *
 * Header-only, plain C99 (no GLib): the engine's combiner (combiner.c) and
 * the Red Pitaya agent's fast receivers (rp/agent/ionospotter-rp.c) share it,
 * so a weight is computed the same way on the PC and on the board. Moved out
 * of combiner.c verbatim (2026-12-07, Fast RX) — the golden gate holds it
 * byte for byte.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#ifndef SKIM_PHASE2X2_H
#define SKIM_PHASE2X2_H

#include <complex.h>
#include <math.h>

typedef double complex p2_cplx;

typedef struct {
  double  r11, r22;
  p2_cplx r12;             /* E[a·b*]                                       */
} P2Cov;

/* wᴴ R w */
static inline double p2_quad(const P2Cov *r, const p2_cplx w[2]) {
  return creal(conj(w[0]) * w[0]) * r->r11 + creal(conj(w[1]) * w[1]) * r->r22 +
         2.0 * creal(conj(w[0]) * r->r12 * w[1]);
}

/* SINR of weight w for a station λ·v·vᴴ in noise r. */
static inline double p2_sinr(const P2Cov *r, double lam, const p2_cplx v[2], const p2_cplx w[2]) {
  const p2_cplx wv = conj(w[0]) * v[0] + conj(w[1]) * v[1];
  const double q = creal(conj(w[0]) * w[0]) * r->r11 + creal(conj(w[1]) * w[1]) * r->r22 +
                   2.0 * creal(conj(w[0]) * r->r12 * w[1]);
  return q > 0 ? lam * creal(wv * conj(wv)) / q : 0;
}

/* w = R⁻¹ v for a 2×2 Hermitian R (loaded); 0 when singular. */
static inline int p2_solve(const P2Cov *r, const p2_cplx v[2], p2_cplx w[2]) {
  const double det = r->r11 * r->r22 - creal(r->r12 * conj(r->r12));
  if (!(det > 0))
    return 0;
  w[0] = (r->r22 * v[0] - r->r12 * v[1]) / det;
  w[1] = (-conj(r->r12) * v[0] + r->r11 * v[1]) / det;
  return 1;
}

/* The principal eigenvector of a 2×2 Hermitian matrix; its eigenvalue. */
static inline double p2_principal(const P2Cov *r, p2_cplx v[2]) {
  const double m = 0.5 * (r->r11 + r->r22);
  const double d = 0.5 * (r->r11 - r->r22);
  const double lam = m + sqrt(d * d + creal(r->r12 * conj(r->r12)));
  const p2_cplx u0[2] = { r->r12, lam - r->r11 };
  const p2_cplx u1[2] = { lam - r->r22, conj(r->r12) };
  const double n0 = cabs(u0[0]) + cabs(u0[1]), n1 = cabs(u1[0]) + cabs(u1[1]);
  const p2_cplx *u = n0 >= n1 ? u0 : u1;
  const double nn = sqrt(creal(u[0] * conj(u[0])) + creal(u[1] * conj(u[1])));
  if (!(nn > 0)) {
    v[0] = 1.0;
    v[1] = 0.0;
  } else {
    v[0] = u[0] / nn;
    v[1] = u[1] / nn;
  }
  return lam;
}

/* The minor eigenvector (smallest eigenvalue) of a 2×2 Hermitian matrix —
 * the weight that nulls the strongest coherent source of r; its eigenvalue.
 * Orthogonal to the principal one: (−conj(v1), conj(v0)). */
static inline double p2_minor(const P2Cov *r, p2_cplx v[2]) {
  p2_cplx u[2];
  const double lam = p2_principal(r, u);
  v[0] = -conj(u[1]);
  v[1] = conj(u[0]);
  return r->r11 + r->r22 - lam;
}

/* |γ|² of r: the share of the two antennas' power one source explains. */
static inline double p2_coherence(const P2Cov *r) {
  const double d = r->r11 * r->r22;
  return d > 0 ? creal(r->r12 * conj(r->r12)) / d : 0.0;
}

/* ---- A measured gain taken apart (docs/PHASING.md "Combining and cancelling")
 * Two antennas whose noise is independent give at most the sum of their
 * SNRs — MRC, (SNR_A + SNR_B) / max: +3 dB where they hear the station
 * alike, +0.8 dB where one is 7 dB worse. Anything over that comes from
 * noise the two antennas hear ALIKE (a local source), which a weight
 * subtracts — a canceller, not combining. And no weight can give more than
 * the largest eigenvalue of R_n⁻¹·R_s on the same samples: a gain over that
 * (by P2_MEAS_OVER_DB) is a measurement gone wrong, never phasing. Moved
 * here from combiner.c (2026-12-15, Dan) so that the Red Pitaya's fast
 * receivers take their gain apart the same way. */

/* The least an SNR counts as ((signal + noise − noise) / noise). */
#define P2_MEAS_EPS     0.02
/* A measurement needs the better antenna or the output this far over the
 * noise (−6 dB): below it the gain is the ratio of two near-zero numbers. */
#define P2_MEAS_MIN_SNR 0.25
/* A gain over what the best one weight gives on the same samples by more
 * than this is no measurement. The truth bench, 2026-12-13: a spot on 160 m
 * read +16.6 dB where its transmission had −9.0 — neither antenna's marks
 * stood over the noise of the seconds around, both SNRs fell to the floor
 * and the output's became the "gain". */
#define P2_MEAS_OVER_DB 1.0

typedef struct {
  double div_db;           /* the part combining gives: the gain, at most
                            * the independent-noise bound below             */
  double canc_db;          /* the rest: noise both antennas hear alike,
                            * cancelled (0 where the gain is within the
                            * bound)                                         */
  double bound_db;         /* (SNR_A + SNR_B) / max(SNR_A, SNR_B), dB         */
  double best_db;          /* what the best one weight gives on these same
                            * samples over the better antenna, dB (NAN: the
                            * noise one source through and through)         */
  double ncoh;             /* |γ|² of the noise: 0 independent, 1 one source */
} P2Split;

/* (signal + noise − noise) / noise of one stream; 0 where there is none. */
static inline double p2_ms_snr(double pm, double ps) {
  return ps > 0 && pm > ps ? (pm - ps) / ps : 0.0;
}

/* gain_db (over the better antenna) taken apart, from the covariances of A
 * and B with the station (m: the marks, a passband) and without it (n: the
 * spaces, the quiet bins) — both per sample, per frame or per bin alike. */
static inline void p2_split(double gain_db, const P2Cov *m, const P2Cov *n, P2Split *o) {
  o->div_db = o->canc_db = o->bound_db = o->best_db = o->ncoh = NAN;
  if (!isfinite(gain_db) || !(n->r11 > 0) || !(n->r22 > 0))
    return;
  o->ncoh = p2_coherence(n);
  const double sa0 = p2_ms_snr(m->r11, n->r11), sb0 = p2_ms_snr(m->r22, n->r22);
  const double sa = sa0 > P2_MEAS_EPS ? sa0 : P2_MEAS_EPS, sb = sb0 > P2_MEAS_EPS ? sb0 : P2_MEAS_EPS;
  const double best = sa > sb ? sa : sb;
  o->bound_db = 10.0 * log10((sa + sb) / best);
  o->div_db = gain_db < o->bound_db ? gain_db : o->bound_db;
  o->canc_db = gain_db - o->div_db;
  /* the best one weight: max λ of det(R_s − λ·R_n) = 0, R_s = marks − noise */
  const double s11 = m->r11 - n->r11 > 0.0 ? m->r11 - n->r11 : 0.0;
  const double s22 = m->r22 - n->r22 > 0.0 ? m->r22 - n->r22 : 0.0;
  p2_cplx s12 = m->r12 - n->r12;
  /* a signal's covariance is positive semi-definite: where the marks hold
   * less than the noise on an antenna, what they share is capped too (else
   * a "station" that neither antenna shows has an eigenvalue of its own) */
  const double m12a = cabs(s12), cap = sqrt(s11 * s22);
  if (m12a > cap) { s12 = m12a > 0 ? s12 * (cap / m12a) : 0; }
  const double a = n->r11 * n->r22 - creal(n->r12 * conj(n->r12));
  const double b = -(s11 * n->r22 + s22 * n->r11) + 2.0 * creal(s12 * conj(n->r12));
  const double cc = s11 * s22 - creal(s12 * conj(s12));
  if (a > 1e-9 * n->r11 * n->r22) {
    const double disc = b * b - 4.0 * a * cc;
    const double lam = (-b + sqrt(disc > 0.0 ? disc : 0.0)) / (2.0 * a);
    o->best_db = lam > 0 ? 10.0 * log10(lam / best) : -INFINITY;
  }
}

/* A measured gain some one weight can give on its own samples: else the
 * measurement went wrong (the station and its noise through different
 * weights, the noise of the seconds around not the station's) — never
 * phasing. A best_db of NAN (the noise one source) refuses nothing. */
static inline int p2_split_ok(const P2Split *s, double gain_db) {
  return !(gain_db > s->best_db + P2_MEAS_OVER_DB);
}

#endif
