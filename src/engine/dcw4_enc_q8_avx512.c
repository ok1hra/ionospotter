/* dcw4_enc_q8_avx512.c — the DeepCW v2 narrow encoder in int8 on AVX-512 VNNI
 * (vpdpbusd on zmm: Intel's Ice, Tiger and Rocket Lake, Zen 4 and 5):
 * conformer_q8.inc on 16 lanes, its bits the same (gate dcw4-kernel): the
 * integer sums are exact, the float steps are that file's in its order, a
 * sum across the lanes on its 8. dcw4_kernel.c runs it only where the CPU has
 * AVX-512 F, DQ, VL, BW and VNNI. docs/DEEPCW-V4.md ("Int8").
 *
 * After Vojtěch Bubník OK1IAK's recipe (subnoise, GPL-3.0-or-later).
 * Copyright (C) 2027 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "dcw4_cf.h"
#include "dcw4_int8.h"

#if defined(__AVX512VNNI__) && defined(__AVX512BW__) && defined(__AVX512VL__) && defined(__AVX512DQ__)

#include "nn_v16_avx512.h"

#define CW_GEMM_NV 4
#define CW_ROWS    6
#define CW_KEY_NV  4
#include "conformer16.inc"

/* vpdpbusd by hand: GCC 14 copies the accumulator and writes it to the stack
 * around every _mm512_dpbusd_epi32 (2.6 times the cycles of the block). */
static inline __attribute__((always_inline)) __m512i q8_dp(__m512i a, __m512i u, __m512i s) {
  __asm__("vpdpbusd %2, %1, %0" : "+v"(a) : "v"(u), "vm"(s));
  return a;
}

#define QROW 128                      /* a quantised row's bytes (the widest: CF_FF) */

int dcw4_q8_avx512_compiled(void) { return 1; }

/* M rows to u8 = q + 128, their scales to sx. */
CF_INLINE void q8_rows(const float *X, unsigned ldx, unsigned M, unsigned K, uint8_t *qx, float *sx) {
  const __m512i off = _mm512_set1_epi32(128);
  for (unsigned m = 0; m < M; m++) {
    const float *x = X + (size_t)m * ldx;
    __m512 mx = _mm512_setzero_ps();
    for (unsigned k = 0; k < K; k += 16)
      mx = _mm512_max_ps(mx, _mm512_abs_ps(_mm512_loadu_ps(x + k)));
    const float a = _mm512_reduce_max_ps(mx);
    const float s = (a > 1e-12f ? a : 1e-12f) / 127.0f;
    const __m512 vs = _mm512_set1_ps(s);
    uint8_t *q = qx + (size_t)m * QROW;
    for (unsigned k = 0; k < K; k += 64) {
      __m512i v0 = _mm512_cvtps_epi32(_mm512_div_ps(_mm512_loadu_ps(x + k), vs));
      __m512i v1 = _mm512_cvtps_epi32(_mm512_div_ps(_mm512_loadu_ps(x + k + 16), vs));
      __m512i v2 = _mm512_cvtps_epi32(_mm512_div_ps(_mm512_loadu_ps(x + k + 32), vs));
      __m512i v3 = _mm512_cvtps_epi32(_mm512_div_ps(_mm512_loadu_ps(x + k + 48), vs));
      _mm_storeu_si128((__m128i *)(q + k), _mm512_cvtepi32_epi8(_mm512_add_epi32(v0, off)));
      _mm_storeu_si128((__m128i *)(q + k + 16), _mm512_cvtepi32_epi8(_mm512_add_epi32(v1, off)));
      _mm_storeu_si128((__m128i *)(q + k + 32), _mm512_cvtepi32_epi8(_mm512_add_epi32(v2, off)));
      _mm_storeu_si128((__m128i *)(q + k + 48), _mm512_cvtepi32_epi8(_mm512_add_epi32(v3, off)));
    }
    sx[m] = s;
  }
}

/* R rows × 64 columns from n. */
CF_INLINE void q8_block(const int R, const int E, const uint8_t *qx, const float *sx, unsigned K,
                        const Dcw4Q8 *W, unsigned N, unsigned n, const float *bias, float *Y,
                        unsigned ldy, float scale) {
  __m512i a[6][4];
  CF_UNROLL
  for (int r = 0; r < R; r++) {
    CF_UNROLL
    for (int c = 0; c < 4; c++)
      a[r][c] = _mm512_setzero_si512();
  }
  const int8_t *w = W->w + (size_t)n * 4;
  for (unsigned k = 0; k < K; k += 4, w += (size_t)N * 4) {
    __m512i wv[4];
    CF_UNROLL
    for (int c = 0; c < 4; c++)
      wv[c] = _mm512_loadu_si512(w + 64 * c);
    CF_UNROLL
    for (int r = 0; r < R; r++) {
      int32_t x4;
      __builtin_memcpy(&x4, qx + (size_t)r * QROW + k, 4);
      const __m512i x = _mm512_set1_epi32(x4);
      CF_UNROLL
      for (int c = 0; c < 4; c++)
        a[r][c] = q8_dp(a[r][c], x, wv[c]);
    }
  }
  CF_UNROLL
  for (int c = 0; c < 4; c++) {
    const __m512i cs = _mm512_loadu_si512(W->cs + n + 16 * c);
    const __m512 s = _mm512_loadu_ps(W->s + n + 16 * c), b = _mm512_loadu_ps(bias + n + 16 * c);
    CF_UNROLL
    for (int r = 0; r < R; r++) {
      float *y = Y + (size_t)r * ldy + n + 16 * c;
      __m512 v = _mm512_fmadd_ps(_mm512_cvtepi32_ps(_mm512_sub_epi32(a[r][c], cs)),
                                 _mm512_mul_ps(_mm512_set1_ps(sx[r]), s), b);
      if (E == CF_RESIDUAL)
        v = _mm512_fmadd_ps(v, _mm512_set1_ps(scale), _mm512_loadu_ps(y));
      _mm512_storeu_ps(y, v);
    }
  }
}

CF_INLINE void q8_gemm(const int E, const float *X, unsigned ldx, unsigned M, unsigned K,
                       const Dcw4Q8 *W, unsigned N, const float *bias, float *Y, unsigned ldy,
                       float scale) {
  _Alignas(64) uint8_t qx[CW_CHUNK * QROW];
  float sx[CW_CHUNK];
  for (unsigned m = 0; m < M; m += CW_CHUNK) {
    const unsigned mm = M - m < CW_CHUNK ? M - m : CW_CHUNK;
    float *y = Y + (size_t)m * ldy;
    q8_rows(X + (size_t)m * ldx, ldx, mm, K, qx, sx);
    for (unsigned n = 0; n < N; n += 64) {
      unsigned r = 0;
      for (; r + 6 <= mm; r += 6)
        q8_block(6, E, qx + (size_t)r * QROW, sx + r, K, W, N, n, bias, y + (size_t)r * ldy, ldy, scale);
      const uint8_t *q = qx + (size_t)r * QROW;
      switch (mm - r) {
      case 5: q8_block(5, E, q, sx + r, K, W, N, n, bias, y + (size_t)r * ldy, ldy, scale); break;
      case 4: q8_block(4, E, q, sx + r, K, W, N, n, bias, y + (size_t)r * ldy, ldy, scale); break;
      case 3: q8_block(3, E, q, sx + r, K, W, N, n, bias, y + (size_t)r * ldy, ldy, scale); break;
      case 2: q8_block(2, E, q, sx + r, K, W, N, n, bias, y + (size_t)r * ldy, ldy, scale); break;
      case 1: q8_block(1, E, q, sx + r, K, W, N, n, bias, y + (size_t)r * ldy, ldy, scale); break;
      default: break;
      }
    }
    if (E == CF_SILU) {
      for (unsigned r = 0; r < mm; r++) {
        float *q = y + (size_t)r * ldy;
        for (unsigned c = 0; c < N; c += 16) {
          const V16 v = wload(q + c);
          wstore(q + c, wmul(v, cw_sigmoid(v)));
        }
      }
    }
  }
}

static __attribute__((noinline)) void q8_store(const float *X, unsigned ldx, unsigned M, unsigned K,
    const Dcw4Q8 *W, unsigned N, const float *b, float *Y, unsigned ldy) {
  q8_gemm(CF_STORE, X, ldx, M, K, W, N, b, Y, ldy, 1.0f);
}
static __attribute__((noinline)) void q8_silu(const float *X, unsigned ldx, unsigned M, unsigned K,
    const Dcw4Q8 *W, unsigned N, const float *b, float *Y, unsigned ldy) {
  q8_gemm(CF_SILU, X, ldx, M, K, W, N, b, Y, ldy, 1.0f);
}
static __attribute__((noinline)) void q8_residual(const float *X, unsigned ldx, unsigned M, unsigned K,
    const Dcw4Q8 *W, unsigned N, const float *b, float *Y, unsigned ldy, float scale) {
  q8_gemm(CF_RESIDUAL, X, ldx, M, K, W, N, b, Y, ldy, scale);
}

/* ---- the attention in int8 ------------------------------------------------ */

/* a head's 16 floats -> 16 int8, *s the scale */
CF_INLINE __m128i q8_vec(const float *x, float *s) {
  const __m512 v = _mm512_loadu_ps(x);
  const __m512 a = _mm512_abs_ps(v);
  const __m256 m8 = _mm256_max_ps(_mm512_castps512_ps256(a), _mm512_extractf32x8_ps(a, 1));
  const __m128 m4 = _mm_max_ps(_mm256_castps256_ps128(m8), _mm256_extractf128_ps(m8, 1));
  const __m128 m2 = _mm_max_ps(m4, _mm_movehl_ps(m4, m4));
  const __m128 m1 = _mm_max_ss(m2, _mm_movehdup_ps(m2));
  const __m128 sc = _mm_div_ss(_mm_max_ss(m1, _mm_set_ss(1e-12f)), _mm_set_ss(127.0f));
  *s = _mm_cvtss_f32(sc);
  return _mm512_cvtepi32_epi8(_mm512_cvtps_epi32(_mm512_div_ps(v, _mm512_broadcastss_ps(sc))));
}

typedef struct {
  _Alignas(64) int8_t  k[4 * 64 * 4];      /* a block of 64 keys: [4][64][4] */
  _Alignas(64) int32_t cs[64];             /* 128 · Σ k                      */
  _Alignas(64) float   s[64];
} KBlock;

CF_INLINE void q8_attn_rows(const int R, const float *qkv, unsigned i, unsigned T1, unsigned h,
                            const KBlock *kb, const int8_t *v8, const float *sv, float *sc,
                            uint8_t *pu, float *out) {
  const unsigned T1p = cf_round16(T1);
  const __m128i x80 = _mm_set1_epi8((char)0x80);
  _Alignas(16) int32_t q[6][4];
  float sq[6];
  for (int r = 0; r < R; r++) {
    float s;
    const __m128i b = q8_vec(qkv + (size_t)(i + r) * 3 * CF_D + h * CF_HEAD_DIM, &s);
    _mm_store_si128((__m128i *)q[r], _mm_xor_si128(b, x80));      /* q + 128 */
    sq[r] = s * 0.25f;
  }
  __m512 mx[6];
  CF_UNROLL
  for (int r = 0; r < R; r++)
    mx[r] = _mm512_set1_ps(-3.0e38f);
  for (unsigned j = 0; j < T1p; j += 64) {
    const KBlock *B = kb + j / 64;
    const int nv = T1p - j < 64 ? (int)(T1p - j) / 16 : 4;
    for (int c = 0; c < nv; c++) {
      const unsigned left = T1 - j - 16 * c;                      /* > 0 */
      const __mmask16 real = left >= 16 ? 0xffff : (__mmask16)((1u << left) - 1);
      __m512i k[4];
      CF_UNROLL
      for (int g = 0; g < 4; g++)
        k[g] = _mm512_load_si512(B->k + (size_t)g * 256 + 64 * c);
      const __m512i cs = _mm512_load_si512(B->cs + 16 * c);
      const __m512 s = _mm512_load_ps(B->s + 16 * c);
      CF_UNROLL
      for (int r = 0; r < R; r++) {
        __m512i a = _mm512_setzero_si512();
        CF_UNROLL
        for (int g = 0; g < 4; g++)
          a = q8_dp(a, _mm512_set1_epi32(q[r][g]), k[g]);
        const __m512 y = _mm512_mul_ps(_mm512_cvtepi32_ps(_mm512_sub_epi32(a, cs)),
                                       _mm512_mul_ps(_mm512_set1_ps(sq[r]), s));
        _mm512_storeu_ps(sc + (size_t)r * T1p + j + 16 * c, y);
        mx[r] = _mm512_mask_max_ps(mx[r], real, mx[r], y);
      }
    }
  }
  float os[6];
  for (int r = 0; r < R; r++) {
    float *s = sc + (size_t)r * T1p;
    uint8_t *p = pu + (size_t)r * T1p;
    const __m512 m = _mm512_set1_ps(_mm512_reduce_max_ps(mx[r]));
    V8 sum = vzero();                            /* 8 lanes, in conformer_q8.inc's order */
    __m512 wm = _mm512_setzero_ps();
    for (unsigned j = 0; j < T1p; j += 16) {
      const unsigned left = T1 - j;
      const __mmask16 real = left >= 16 ? 0xffff : (__mmask16)((1u << left) - 1);
      const __m512 e = _mm512_maskz_mov_ps(real, wexp(_mm512_sub_ps(_mm512_loadu_ps(s + j), m)));
      const __m512 w = _mm512_mul_ps(e, _mm512_loadu_ps(sv + j));
      sum = vadd(vadd(sum, wlo(e)), whi(e));
      wm = _mm512_max_ps(wm, w);
      _mm512_storeu_ps(s + j, w);
    }
    const float wmax = _mm512_reduce_max_ps(wm);
    const float u = (wmax > 1e-30f ? wmax : 1e-30f) / 255.0f;
    const __m512 iu = _mm512_set1_ps(1.0f / u);
    for (unsigned j = 0; j < T1p; j += 16)
      _mm_storeu_si128((__m128i *)(p + j),
                       _mm512_cvtusepi32_epi8(_mm512_cvtps_epi32(_mm512_mul_ps(_mm512_loadu_ps(s + j), iu))));
    os[r] = u / vhsum(sum);
  }
  __m512i o[6][2];
  CF_UNROLL
  for (int r = 0; r < R; r++)
    o[r][0] = o[r][1] = _mm512_setzero_si512();
  for (unsigned j = 0; j < T1p; j += 8) {
    const __m512i v0 = _mm512_load_si512(v8 + (size_t)j * 16), v1 = _mm512_load_si512(v8 + (size_t)j * 16 + 64);
    CF_UNROLL
    for (int r = 0; r < R; r++) {
      int32_t a, b;
      __builtin_memcpy(&a, pu + (size_t)r * T1p + j, 4);
      __builtin_memcpy(&b, pu + (size_t)r * T1p + j + 4, 4);
      o[r][0] = q8_dp(o[r][0], _mm512_set1_epi32(a), v0);
      o[r][1] = q8_dp(o[r][1], _mm512_set1_epi32(b), v1);
    }
  }
  CF_UNROLL
  for (int r = 0; r < R; r++)
    _mm512_storeu_ps(out + (size_t)(i + r) * CF_ZD + h * CF_HEAD_PAD,
                     _mm512_mul_ps(_mm512_cvtepi32_ps(_mm512_add_epi32(o[r][0], o[r][1])), _mm512_set1_ps(os[r])));
}

/* buf: DCW4_Q8_ATT_BYTES(T1), 64-byte aligned */
static void q8_attention(const float *qkv, unsigned T1, float *out, float *sc, uint8_t *buf) {
  const unsigned T1p = cf_round16(T1), nb = (T1p + 63) / 64;
  KBlock *kb = (KBlock *)(void *)buf;
  int8_t *v8 = (int8_t *)(kb + nb);
  float *sv = (float *)(void *)(v8 + (size_t)(T1p + 16) * 16);
  uint8_t *pu = (uint8_t *)(sv + T1p);
  const __m512i ones = _mm512_set1_epi8(1);
  for (unsigned h = 0; h < CF_HEADS; h++) {
    for (unsigned j = 0; j < T1p; j += 16) {
      KBlock *B = kb + j / 64;
      const unsigned c = j % 64;
      __m128i b[16];
      for (unsigned t = 0; t < 16; t++) {
        if (j + t < T1)
          b[t] = q8_vec(qkv + (size_t)(j + t) * 3 * CF_D + CF_D + h * CF_HEAD_DIM, &B->s[c + t]);
        else {
          b[t] = _mm_setzero_si128();
          B->s[c + t] = 0.0f;
        }
      }
      /* [16 keys][4 groups] of int32 -> [4 groups][16 keys] */
      __m512i r[4];
      for (int z = 0; z < 4; z++)
        r[z] = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_set_m128i(b[4 * z + 1], b[4 * z])),
                                  _mm256_set_m128i(b[4 * z + 3], b[4 * z + 2]), 1);
      const __m512i ix = _mm512_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28, 1, 5, 9, 13, 17, 21, 25, 29);
      const __m512i iy = _mm512_setr_epi32(2, 6, 10, 14, 18, 22, 26, 30, 3, 7, 11, 15, 19, 23, 27, 31);
      const __m512i p0 = _mm512_permutex2var_epi32(r[0], ix, r[1]), p1 = _mm512_permutex2var_epi32(r[2], ix, r[3]);
      const __m512i p2 = _mm512_permutex2var_epi32(r[0], iy, r[1]), p3 = _mm512_permutex2var_epi32(r[2], iy, r[3]);
      const __m512i g[4] = { _mm512_shuffle_i64x2(p0, p1, 0x44), _mm512_shuffle_i64x2(p0, p1, 0xee),
                             _mm512_shuffle_i64x2(p2, p3, 0x44), _mm512_shuffle_i64x2(p2, p3, 0xee) };
      __m512i sum = _mm512_setzero_si512();
      for (int z = 0; z < 4; z++) {
        _mm512_store_si512(B->k + (size_t)z * 256 + 4 * c, g[z]);
        sum = q8_dp(sum, ones, g[z]);
      }
      _mm512_store_si512(B->cs + c, _mm512_slli_epi32(sum, 7));
    }
    for (unsigned j = 0; j < T1p; j += 4) {
      __m128i b[4];
      for (unsigned t = 0; t < 4; t++) {
        if (j + t < T1)
          b[t] = q8_vec(qkv + (size_t)(j + t) * 3 * CF_D + 2 * CF_D + h * CF_HEAD_DIM, &sv[j + t]);
        else {
          b[t] = _mm_setzero_si128();
          sv[j + t] = 0.0f;
        }
      }
      const __m128i l0 = _mm_unpacklo_epi8(b[0], b[1]), h0 = _mm_unpackhi_epi8(b[0], b[1]);
      const __m128i l1 = _mm_unpacklo_epi8(b[2], b[3]), h1 = _mm_unpackhi_epi8(b[2], b[3]);
      __m128i *d = (__m128i *)(void *)(v8 + (size_t)j * 16);
      _mm_store_si128(d, _mm_unpacklo_epi16(l0, l1));
      _mm_store_si128(d + 1, _mm_unpackhi_epi16(l0, l1));
      _mm_store_si128(d + 2, _mm_unpacklo_epi16(h0, h1));
      _mm_store_si128(d + 3, _mm_unpackhi_epi16(h0, h1));
    }
    unsigned i = 0;
    for (; i + 6 <= T1; i += 6)
      q8_attn_rows(6, qkv, i, T1, h, kb, v8, sv, sc, pu, out);
    switch (T1 - i) {
    case 5: q8_attn_rows(5, qkv, i, T1, h, kb, v8, sv, sc, pu, out); break;
    case 4: q8_attn_rows(4, qkv, i, T1, h, kb, v8, sv, sc, pu, out); break;
    case 3: q8_attn_rows(3, qkv, i, T1, h, kb, v8, sv, sc, pu, out); break;
    case 2: q8_attn_rows(2, qkv, i, T1, h, kb, v8, sv, sc, pu, out); break;
    case 1: q8_attn_rows(1, qkv, i, T1, h, kb, v8, sv, sc, pu, out); break;
    default: break;
    }
  }
}

CF_INLINE void q8_ffn(float *h, unsigned T1, const float *ng, const float *nb, const Dcw4Q8 *w1,
                      const float *b1, const Dcw4Q8 *w2, const float *b2, float *y, float *big) {
  for (unsigned m = 0; m < T1; m += CW_CHUNK, h += CW_CHUNK * CF_D) {
    const unsigned mm = T1 - m < CW_CHUNK ? T1 - m : CW_CHUNK;
    cw_layer_norm(h, mm, ng, nb, y);
    q8_silu(y, CF_D, mm, CF_D, w1, CF_FF, b1, big, CF_FF);
    q8_residual(big, CF_FF, mm, CF_FF, w2, CF_D, b2, h, CF_D, 0.5f);
  }
}

void dcw4_encode_q8_avx512(const Dcw4Net *net, const Dcw4NetQ8 *q8, int mode, const float *feat,
                         const float *pe, unsigned T1, float *logits, float *work, unsigned char *att) {
  const unsigned T1p = cf_round16(T1);
  float *h   = work;
  float *y   = h + (size_t)T1 * CF_D;
  float *z   = y + (size_t)T1 * CF_D;
  float *big = z + (size_t)T1 * CF_ZD;
  float *kt  = big + (size_t)T1 * 3 * CF_D;
  float *vh  = kt + (size_t)CF_HEAD_DIM * T1p;
  float *sc  = vh + (size_t)CF_HEAD_PAD * T1p;
  cw_gemm_store(feat, CF_FEAT, T1, CF_FEAT, net->proj_w, CF_D, net->proj_b, h, CF_D);
  cw_layer_norm(h, T1, net->proj_ng, net->proj_nb, h);
  for (size_t i = 0; i < (size_t)T1 * CF_D; i += 16)
    wstore(h + i, wadd(wload(h + i), wload(pe + i)));
  for (unsigned l = 0; l < CF_LAYERS; l++) {
    const Dcw4Layer *L = &net->layer[l];
    const Dcw4LayerQ8 *Q = &q8->layer[l];
    q8_ffn(h, T1, L->ffn1_ng, L->ffn1_nb, &Q->ffn1_w1, L->ffn1_b1, &Q->ffn1_w2, L->ffn1_b2, y, big);
    for (unsigned m = 0; m < T1; m += CW_CHUNK) {
      const unsigned mm = T1 - m < CW_CHUNK ? T1 - m : CW_CHUNK;
      cw_layer_norm(h + (size_t)m * CF_D, mm, L->attn_ng, L->attn_nb, y);
      q8_store(y, CF_D, mm, CF_D, &Q->qkv, 3 * CF_D, L->qkv_b, big + (size_t)m * 3 * CF_D, 3 * CF_D);
    }
    if (mode >= 2)
      q8_attention(big, T1, z, sc, att);
    else
      cw_attention(big, T1, z, kt, vh, sc);
    q8_residual(z, CF_ZD, T1, CF_ZD, &Q->out, CF_D, L->out_b, h, CF_D, 1.0f);
    for (unsigned m = 0; m < T1; m += CW_CHUNK) {
      const unsigned mm = T1 - m < CW_CHUNK ? T1 - m : CW_CHUNK;
      cw_layer_norm(h + (size_t)m * CF_D, mm, L->conv_ng, L->conv_nb, y);
      q8_store(y, CF_D, mm, CF_D, &Q->pwin, CF_FF, L->pwin_b, big, CF_FF);
      cw_glu(big, mm, z + (size_t)m * CF_D);
    }
    cw_dwconv_silu(z, T1, L->dw_w, L->dw_b, y);
    q8_residual(y, CF_D, T1, CF_D, &Q->pwout, CF_D, L->pwout_b, h, CF_D, 1.0f);
    q8_ffn(h, T1, L->ffn2_ng, L->ffn2_nb, &Q->ffn2_w1, L->ffn2_b1, &Q->ffn2_w2, L->ffn2_b2, y, big);
    cw_layer_norm(h, T1, L->final_ng, L->final_nb, h);
  }
  cw_layer_norm(h, T1, net->out_ng, net->out_nb, h);
  cw_gemm_store(h, CF_D, T1, CF_D, net->cls_w, CF_CLASSES_PAD, net->cls_b, logits, CF_CLASSES_PAD);
}

#else

int dcw4_q8_avx512_compiled(void) { return 0; }
void dcw4_encode_q8_avx512(const Dcw4Net *net, const Dcw4NetQ8 *q8, int mode, const float *feat,
                         const float *pe, unsigned T1, float *logits, float *work, unsigned char *att) {
  (void)net; (void)q8; (void)mode; (void)feat; (void)pe; (void)T1; (void)logits; (void)work; (void)att;
}

#endif
