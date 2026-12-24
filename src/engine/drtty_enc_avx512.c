/* drtty_enc_avx512.c — the DeepRTTY encoder on AVX-512 (16 lanes, one
 * __m512): conformer16.inc, bit for bit the AVX2 encoder's logits. This
 * library alone is compiled with -mavx512*; drtty_kernel.c runs it only where
 * the CPU has them. A GEMM block: 48 columns (144, 288, 432 and 48 are
 * whole ones) × 8 rows, 24 accumulators.
 *
 * After Vojtěch Bubník OK1IAK's encoder (SDRIAK, GPL-3.0-or-later).
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "drtty_cf.h"

#if defined(__AVX512F__) && defined(__AVX512DQ__) && defined(__AVX512VL__) && defined(__FMA__)

#include "nn_v16_avx512.h"

#define CF_ENCODE  drtty_encode_avx512
#define CF_MATMUL  drtty_matmul_avx512
#define CW_GEMM_NV 3
#define CW_ROWS    8
#define CW_KEY_NV  4
#include "conformer16.inc"

#else

void drtty_encode_avx512(const DrttyNet *n, const float *f, const float *p, unsigned t, float *l,
                       float *w) { (void)n; (void)f; (void)p; (void)t; (void)l; (void)w; }
void drtty_matmul_avx512(const float *x, unsigned m, unsigned k, const float *w, unsigned n,
                       const float *b, float *y) {
  (void)x; (void)m; (void)k; (void)w; (void)n; (void)b; (void)y;
}

#endif
