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

#endif
