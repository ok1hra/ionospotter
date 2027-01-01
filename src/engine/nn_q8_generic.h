/* nn_q8_generic.h — the integer half of the API conformer_q8.inc is written
 * against, on plain arrays: every CPU, the reference. The sums are the
 * vector encoders' exactly; the float half (nn_v8_generic.h) rounds its own
 * way. Build with -ffp-contract=off.
 * After Vojtěch Bubník OK1IAK's int8 recipe (subnoise, GPL-3.0-or-later).
 * Copyright (C) 2027 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

typedef struct { int32_t v[8]; } I8;

static inline I8 izero(void) { I8 r; memset(&r, 0, sizeof r); return r; }
static inline I8 iload(const void *p) { I8 r; memcpy(&r, p, sizeof r); return r; }
static inline void istore(void *p, I8 a) { memcpy(p, &a, sizeof a); }
static inline I8 isub(I8 a, I8 b) { for (int i = 0; i < 8; i++) a.v[i] -= b.v[i]; return a; }
static inline V8 icvt(I8 a) { V8 r; for (int i = 0; i < 8; i++) r.v[i] = (float)a.v[i]; return r; }
static inline I8 ibcast4(const void *p) { I8 r; for (int i = 0; i < 8; i++) memcpy(&r.v[i], p, 4); return r; }
static inline I8 idp(I8 a, I8 u, I8 s) {
  uint8_t x[32];
  int8_t w[32];
  memcpy(x, &u, 32);
  memcpy(w, &s, 32);
  /* a loop, not the four products written out: those end GCC 14.2 at -O2
   * with an internal error (expand_expr_real_2) */
  for (int i = 0; i < 8; i++)
    for (int j = 4 * i; j < 4 * i + 4; j++) a.v[i] += x[j] * w[j];
  return a;
}
static inline void iround8(V8 v, int add, uint8_t *q) {
  for (int i = 0; i < 8; i++) q[i] = (uint8_t)((int)nearbyintf(v.v[i]) + add);
}
static inline V8 vabs(V8 a) { for (int i = 0; i < 8; i++) a.v[i] = fabsf(a.v[i]); return a; }
static inline V8 vdiv(V8 a, V8 b) { for (int i = 0; i < 8; i++) a.v[i] /= b.v[i]; return a; }
static inline void iweave(const int8_t b[4][16], int8_t *d) {
  for (int i = 0; i < 16; i++)
    for (int t = 0; t < 4; t++) d[4 * i + t] = b[t][i];
}
