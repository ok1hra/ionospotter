/* dcw4_enc_q8_avxvnni.c — the DeepCW v2 narrow encoder in int8 on AVX2 +
 * FMA + AVX-VNNI (conformer_q8.inc). dcw4_kernel.c runs it only where the
 * CPU has all three.
 * After Vojtěch Bubník OK1IAK's int8 recipe (subnoise, GPL-3.0-or-later).
 * Copyright (C) 2027 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "dcw4_cf.h"
#include "dcw4_int8.h"

#if defined(__AVX2__) && defined(__FMA__)

#include "nn_v8_avx2.h"
#include "nn_q8_avxvnni.h"

#include "conformer.inc"
#define CF_ENCODE_Q8 dcw4_encode_q8_avxvnni
#include "conformer_q8.inc"

int dcw4_q8_avxvnni_compiled(void) { return 1; }

#else

int dcw4_q8_avxvnni_compiled(void) { return 0; }
void dcw4_encode_q8_avxvnni(const Dcw4Net *n, const Dcw4NetQ8 *q, int m, const float *f, const float *p,
                            unsigned t, float *l, float *w, unsigned char *a) {
  (void)n; (void)q; (void)m; (void)f; (void)p; (void)t; (void)l; (void)w; (void)a;
}

#endif
