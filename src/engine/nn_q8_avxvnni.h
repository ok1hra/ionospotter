/* nn_q8_avxvnni.h — the integer half of the API conformer_q8.inc is written
 * against, on AVX-VNNI (vpdpbusd on ymm, VEX: Intel's 12th generation and
 * N100, Zen 5): 8 int32 lanes, one __m256i. The float half is nn_v8_avx2.h.
 * Compile only with -mavx2 -mfma.
 * After Vojtěch Bubník OK1IAK's int8 recipe (subnoise, GPL-3.0-or-later).
 * Copyright (C) 2027 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <immintrin.h>
#include <stdint.h>

typedef __m256i I8;

static inline I8 izero(void) { return _mm256_setzero_si256(); }
static inline I8 iload(const void *p) { return _mm256_loadu_si256((const __m256i *)p); }
static inline void istore(void *p, I8 a) { _mm256_storeu_si256((__m256i *)p, a); }
static inline I8 isub(I8 a, I8 b) { return _mm256_sub_epi32(a, b); }
static inline V8 icvt(I8 a) { return _mm256_cvtepi32_ps(a); }
/* 4 bytes in every lane */
static inline I8 ibcast4(const void *p) { return _mm256_castps_si256(_mm256_broadcast_ss((const float *)p)); }
/* a + Σ of 4 products u8 · s8, a lane. By hand: GCC 14 copies the
 * accumulator and writes it to the stack around the intrinsic. */
static inline __attribute__((always_inline)) I8 idp(I8 a, I8 u, I8 s) {
  __asm__("%{vex%} vpdpbusd %2, %1, %0" : "+x"(a) : "x"(u), "xm"(s));
  return a;
}
/* 8 floats to the nearest integers (ties to even), + add, a byte each */
static inline void iround8(V8 v, int add, uint8_t *q) {
  const __m256i pick = _mm256_setr_epi8(0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
                                        0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
  const __m256i b = _mm256_shuffle_epi8(_mm256_add_epi32(_mm256_cvtps_epi32(v), _mm256_set1_epi32(add)), pick);
  _mm_storel_epi64((__m128i *)q, _mm_unpacklo_epi32(_mm256_castsi256_si128(b), _mm256_extracti128_si256(b, 1)));
}
static inline V8 vabs(V8 a) { return _mm256_andnot_ps(_mm256_set1_ps(-0.0f), a); }
static inline V8 vdiv(V8 a, V8 b) { return _mm256_div_ps(a, b); }
/* 4 rows of 16 bytes -> 16 groups of 4 */
static inline void iweave(const int8_t b[4][16], int8_t *d) {
  const __m128i r0 = _mm_loadu_si128((const __m128i *)b[0]), r1 = _mm_loadu_si128((const __m128i *)b[1]);
  const __m128i r2 = _mm_loadu_si128((const __m128i *)b[2]), r3 = _mm_loadu_si128((const __m128i *)b[3]);
  const __m128i l0 = _mm_unpacklo_epi8(r0, r1), h0 = _mm_unpackhi_epi8(r0, r1);
  const __m128i l1 = _mm_unpacklo_epi8(r2, r3), h1 = _mm_unpackhi_epi8(r2, r3);
  _mm_storeu_si128((__m128i *)d, _mm_unpacklo_epi16(l0, l1));
  _mm_storeu_si128((__m128i *)(d + 16), _mm_unpackhi_epi16(l0, l1));
  _mm_storeu_si128((__m128i *)(d + 32), _mm_unpacklo_epi16(h0, h1));
  _mm_storeu_si128((__m128i *)(d + 48), _mm_unpackhi_epi16(h0, h1));
}
