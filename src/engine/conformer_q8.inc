/* conformer_q8.inc — conformer.inc's encoder with its products in int8, on
 * 8 lanes; included after it, with the integer API of nn_q8_{avxvnni,
 * generic}.h and CF_ENCODE_Q8 the entry's name. dcw4_enc_q8_avx512.c is the
 * same on 16 lanes, the bits the same (gate dcw4-kernel).
 *
 * After Vojtěch Bubník OK1IAK's recipe (subnoise, quant.py and
 * deepcw_narrow_kernel.inc, GPL-3.0-or-later):
 *  - the matrix layers (both FFNs, QKV, the attention's output, the
 *    pointwise convs): the weights int8 a column (max |w| / 127), a frame's
 *    row int8 when used (max |x| / 127, nearest even), the sums in int32;
 *  - the attention's products (mode 2): a head's q, k and v vectors int8, one
 *    scale each; the softmax in float; the weights p_j · s_vj to uint8 a
 *    query, the row's largest = 255.
 * The input projection, the classifier, the norms, the depthwise conv, the
 * activations and the front end stay float.
 *
 * Every integer sum is exact, so only the float steps round, and those are
 * the same operations in the same order on 8 and on 16 lanes.
 *
 * Copyright (C) 2027 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */

#if CF_HEAD_DIM != 16 || CF_HEAD_PAD != 16 || CF_D % 16 != 0 || CF_FF % 16 != 0
#error "conformer_q8.inc: heads of 16, widths of whole 16s"
#endif

#define Q8_CHUNK 36                              /* a GEMM's rows a pass       */
#define Q8_ROW (CF_FF > CF_D ? CF_FF : CF_D)     /* a quantised row's bytes    */

/* K floats (whole 8s) to q = round(x / s) + add, s = max |x| / 127. */
CF_INLINE float q8_row(const float *x, unsigned K, int add, uint8_t *q) {
  V8 mx = vzero();
  for (unsigned k = 0; k < K; k += 8)
    mx = vmax(mx, vabs(vload(x + k)));
  const float a = vhmax(mx);
  const float s = (a > 1e-12f ? a : 1e-12f) / 127.0f;
  const V8 vs = vset1(s);
  for (unsigned k = 0; k < K; k += 8)
    iround8(vdiv(vload(x + k), vs), add, q + k);
  return s;
}

/* R rows of a GEMM: y = (Σ − 128 Σ w) · s_x s_w + b, 16 columns at a time. */
CF_INLINE void q8_rows(const int R, const int E, const uint8_t *qx, const float *sx, unsigned K,
                       const Dcw4Q8 *W, unsigned N, const float *bias, float *Y, unsigned ldy,
                       float scale) {
  for (unsigned n = 0; n < N; n += 16) {
    I8 a[6][2];
    CF_UNROLL
    for (int r = 0; r < R; r++)
      a[r][0] = a[r][1] = izero();
    const int8_t *w = W->w + (size_t)n * 4;
    for (unsigned k = 0; k < K; k += 4, w += (size_t)N * 4) {
      const I8 w0 = iload(w), w1 = iload(w + 32);
      CF_UNROLL
      for (int r = 0; r < R; r++) {
        const I8 x = ibcast4(qx + (size_t)r * Q8_ROW + k);
        a[r][0] = idp(a[r][0], x, w0);
        a[r][1] = idp(a[r][1], x, w1);
      }
    }
    CF_UNROLL
    for (int c = 0; c < 2; c++) {
      const unsigned at = n + 8 * (unsigned)c;
      const I8 cs = iload(W->cs + at);
      const V8 s = vload(W->s + at), b = vload(bias + at);
      CF_UNROLL
      for (int r = 0; r < R; r++) {
        float *y = Y + (size_t)r * ldy + at;
        V8 v = vfma(icvt(isub(a[r][c], cs)), vmul(vset1(sx[r]), s), b);
        if (E == CF_RESIDUAL)
          v = vfma(v, vset1(scale), vload(y));
        vstore(y, v);
      }
    }
  }
}

CF_INLINE void q8_gemm(const int E, const float *X, unsigned ldx, unsigned M, unsigned K,
                       const Dcw4Q8 *W, unsigned N, const float *bias, float *Y, unsigned ldy,
                       float scale) {
  _Alignas(64) uint8_t qx[Q8_CHUNK * Q8_ROW];
  float sx[Q8_CHUNK];
  for (unsigned m = 0; m < M; m += Q8_CHUNK) {
    const unsigned mm = M - m < Q8_CHUNK ? M - m : Q8_CHUNK;
    float *y = Y + (size_t)m * ldy;
    for (unsigned r = 0; r < mm; r++)
      sx[r] = q8_row(X + (size_t)(m + r) * ldx, K, 128, qx + (size_t)r * Q8_ROW);
    unsigned r = 0;
    for (; r + 6 <= mm; r += 6)
      q8_rows(6, E, qx + (size_t)r * Q8_ROW, sx + r, K, W, N, bias, y + (size_t)r * ldy, ldy, scale);
    for (; r < mm; r++)
      q8_rows(1, E, qx + (size_t)r * Q8_ROW, sx + r, K, W, N, bias, y + (size_t)r * ldy, ldy, scale);
    if (E == CF_SILU) {
      for (r = 0; r < mm; r++)
        cf_silu_inplace(y + (size_t)r * ldy, N);
    }
  }
}

static void q8_store(const float *X, unsigned ldx, unsigned M, unsigned K, const Dcw4Q8 *W,
                     unsigned N, const float *b, float *Y, unsigned ldy) {
  q8_gemm(CF_STORE, X, ldx, M, K, W, N, b, Y, ldy, 1.0f);
}
static void q8_silu(const float *X, unsigned ldx, unsigned M, unsigned K, const Dcw4Q8 *W,
                    unsigned N, const float *b, float *Y, unsigned ldy) {
  q8_gemm(CF_SILU, X, ldx, M, K, W, N, b, Y, ldy, 1.0f);
}
static void q8_residual(const float *X, unsigned ldx, unsigned M, unsigned K, const Dcw4Q8 *W,
                        unsigned N, const float *b, float *Y, unsigned ldy, float scale) {
  q8_gemm(CF_RESIDUAL, X, ldx, M, K, W, N, b, Y, ldy, scale);
}

/* 16 keys of a head: their bytes by fours, 128 · Σ and the scale of each */
typedef struct {
  _Alignas(64) int32_t k[4][16];
  int32_t cs[16];
  float   s[16];
} Q8Keys;

/* R queries of one head. */
CF_INLINE void q8_attn_rows(const int R, const float *qkv, unsigned i, unsigned T1, unsigned h,
                            const Q8Keys *kb, const int8_t *v8, const float *sv, float *sc,
                            uint8_t *pu, float *out) {
  const unsigned T1p = cf_round16(T1), full = T1 & ~15u;
  _Alignas(16) uint8_t q[6][16];
  float sq[6], os[6];
  for (int r = 0; r < R; r++)
    sq[r] = q8_row(qkv + (size_t)(i + r) * 3 * CF_D + h * CF_HEAD_DIM, 16, 128, q[r]) * 0.25f;
  V8 vmx[6];
  CF_UNROLL
  for (int r = 0; r < R; r++)
    vmx[r] = vset1(-3.0e38f);
  for (unsigned j = 0; j < T1p; j += 16) {
    const Q8Keys *B = kb + j / 16;
    I8 a[6][2];
    CF_UNROLL
    for (int r = 0; r < R; r++)
      a[r][0] = a[r][1] = izero();
    CF_UNROLL
    for (int g = 0; g < 4; g++) {
      const I8 k0 = iload(B->k[g]), k1 = iload(B->k[g] + 8);
      CF_UNROLL
      for (int r = 0; r < R; r++) {
        const I8 x = ibcast4(q[r] + 4 * g);
        a[r][0] = idp(a[r][0], x, k0);
        a[r][1] = idp(a[r][1], x, k1);
      }
    }
    CF_UNROLL
    for (int c = 0; c < 2; c++) {
      const I8 cs = iload(B->cs + 8 * c);
      const V8 s = vload(B->s + 8 * c);
      CF_UNROLL
      for (int r = 0; r < R; r++) {
        const V8 y = vmul(icvt(isub(a[r][c], cs)), vmul(vset1(sq[r]), s));
        vstore(sc + (size_t)r * T1p + j + 8 * c, y);
        if (j < full)
          vmx[r] = vmax(vmx[r], y);
      }
    }
  }
  for (int r = 0; r < R; r++) {
    float *s = sc + (size_t)r * T1p;
    uint8_t *p = pu + (size_t)r * T1p;
    float mx = vhmax(vmx[r]);
    for (unsigned j = full; j < T1; j++)
      mx = s[j] > mx ? s[j] : mx;
    const V8 m = vset1(mx);
    V8 sum = vzero(), wm = vzero();
    for (unsigned j = 0; j < T1p; j += 8) {
      V8 e = vexp(vsub(vload(s + j), m));
      if (j + 8 > T1) {                          /* no weight past the window */
        float t[8];
        vstore(t, e);
        for (unsigned l = T1 > j ? T1 - j : 0; l < 8; l++)
          t[l] = 0.0f;
        e = vload(t);
      }
      const V8 w = vmul(e, vload(sv + j));
      sum = vadd(sum, e);
      wm = vmax(wm, w);
      vstore(s + j, w);
    }
    const float top = vhmax(wm);
    const float u = (top > 1e-30f ? top : 1e-30f) / 255.0f;
    const V8 iu = vset1(1.0f / u);
    for (unsigned j = 0; j < T1p; j += 8)
      iround8(vmul(vload(s + j), iu), 0, p + j);
    os[r] = u / vhsum(sum);
  }
  I8 o[6][2];
  CF_UNROLL
  for (int r = 0; r < R; r++)
    o[r][0] = o[r][1] = izero();
  for (unsigned j = 0; j < T1p; j += 4) {
    const I8 v0 = iload(v8 + (size_t)j * 16), v1 = iload(v8 + (size_t)j * 16 + 32);
    CF_UNROLL
    for (int r = 0; r < R; r++) {
      const I8 x = ibcast4(pu + (size_t)r * T1p + j);
      o[r][0] = idp(o[r][0], x, v0);
      o[r][1] = idp(o[r][1], x, v1);
    }
  }
  CF_UNROLL
  for (int r = 0; r < R; r++) {
    float *d = out + (size_t)(i + r) * CF_ZD + h * CF_HEAD_PAD;
    vstore(d, vmul(icvt(o[r][0]), vset1(os[r])));
    vstore(d + 8, vmul(icvt(o[r][1]), vset1(os[r])));
  }
}

/* cf_attention in int8; buf: DCW4_Q8_ATT_BYTES(T1), 64-byte aligned. */
static void q8_attention(const float *qkv, unsigned T1, float *out, float *sc, uint8_t *buf) {
  const unsigned T1p = cf_round16(T1);
  Q8Keys *kb = (Q8Keys *)(void *)buf;
  int8_t *v8 = (int8_t *)(kb + T1p / 16);
  float *sv = (float *)(void *)(v8 + (size_t)T1p * 16);
  uint8_t *pu = (uint8_t *)(sv + T1p);
  for (unsigned h = 0; h < CF_HEADS; h++) {
    for (unsigned j = 0; j < T1p; j += 16) {
      Q8Keys *B = kb + j / 16;
      for (unsigned t = 0; t < 16; t++) {
        _Alignas(16) uint8_t b[16] = { 0 };
        B->s[t] = j + t < T1 ? q8_row(qkv + (size_t)(j + t) * 3 * CF_D + CF_D + h * CF_HEAD_DIM, 16, 0, b) : 0.0f;
        int32_t g[4];
        __builtin_memcpy(g, b, 16);
        int sum = 0;
        for (int c = 0; c < 16; c++)
          sum += (int8_t)b[c];
        B->cs[t] = 128 * sum;
        for (int c = 0; c < 4; c++)
          B->k[c][t] = g[c];
      }
    }
    for (unsigned j = 0; j < T1p; j += 4) {
      int8_t b[4][16] = { { 0 } };
      for (unsigned t = 0; t < 4; t++)
        sv[j + t] = j + t < T1 ? q8_row(qkv + (size_t)(j + t) * 3 * CF_D + 2 * CF_D + h * CF_HEAD_DIM, 16, 0,
                                        (uint8_t *)b[t]) : 0.0f;
      iweave((const int8_t (*)[16])b, v8 + (size_t)j * 16);
    }
    unsigned i = 0;
    for (; i + 6 <= T1; i += 6)
      q8_attn_rows(6, qkv, i, T1, h, kb, v8, sv, sc, pu, out);
    for (; i < T1; i++)
      q8_attn_rows(1, qkv, i, T1, h, kb, v8, sv, sc, pu, out);
  }
}

static void q8_ffn(float *h, unsigned T1, const float *ng, const float *nb, const Dcw4Q8 *w1,
                   const float *b1, const Dcw4Q8 *w2, const float *b2, float *y, float *big) {
  cf_layer_norm(h, T1, ng, nb, y);
  q8_silu(y, CF_D, T1, CF_D, w1, CF_FF, b1, big, CF_FF);
  q8_residual(big, CF_FF, T1, CF_FF, w2, CF_D, b2, h, CF_D, 0.5f);
}

/* CF_ENCODE's steps in the same work buffer; att: the int8 attention's. */
void CF_ENCODE_Q8(const CF_NET *net, const Dcw4NetQ8 *q8, int mode, const float *feat,
                  const float *pe, unsigned T1, float *logits, float *work, unsigned char *att) {
  const unsigned T1p = cf_round16(T1);
  float *h   = work;
  float *y   = h + (size_t)T1 * CF_D;
  float *z   = y + (size_t)T1 * CF_D;
  float *big = z + (size_t)T1 * CF_ZD;
  float *kt  = big + (size_t)T1 * (3 * CF_D > CF_FF ? 3 * CF_D : CF_FF);
  float *vh  = kt + (size_t)CF_HEAD_DIM * T1p;
  float *sc  = vh + (size_t)CF_HEAD_PAD * T1p;

  cf_gemm_store(feat, CF_FEAT, T1, CF_FEAT, net->proj_w, CF_D, net->proj_b, h, CF_D);
  cf_layer_norm(h, T1, net->proj_ng, net->proj_nb, h);
  for (size_t i = 0; i < (size_t)T1 * CF_D; i += 8)
    vstore(h + i, vadd(vload(h + i), vload(pe + i)));

  for (unsigned l = 0; l < CF_LAYERS; l++) {
    const CF_LAYER *L = &net->layer[l];
    const Dcw4LayerQ8 *Q = &q8->layer[l];
    q8_ffn(h, T1, L->ffn1_ng, L->ffn1_nb, &Q->ffn1_w1, L->ffn1_b1, &Q->ffn1_w2, L->ffn1_b2, y, big);

    cf_layer_norm(h, T1, L->attn_ng, L->attn_nb, y);
    q8_store(y, CF_D, T1, CF_D, &Q->qkv, 3 * CF_D, L->qkv_b, big, 3 * CF_D);
    if (mode >= 2)
      q8_attention(big, T1, z, sc, att);
    else
      cf_attention(big, T1, z, kt, vh, sc);
    q8_residual(z, CF_ZD, T1, CF_ZD, &Q->out, CF_D, L->out_b, h, CF_D, 1.0f);

    cf_layer_norm(h, T1, L->conv_ng, L->conv_nb, y);
    q8_store(y, CF_D, T1, CF_D, &Q->pwin, CF_FF, L->pwin_b, big, CF_FF);
    cf_glu(big, T1, z);
    cf_dwconv_silu(z, T1, L->dw_w, L->dw_b, y);
    q8_residual(y, CF_D, T1, CF_D, &Q->pwout, CF_D, L->pwout_b, h, CF_D, 1.0f);

    q8_ffn(h, T1, L->ffn2_ng, L->ffn2_nb, &Q->ffn2_w1, L->ffn2_b1, &Q->ffn2_w2, L->ffn2_b2, y, big);
    cf_layer_norm(h, T1, L->final_ng, L->final_nb, h);
  }
  cf_layer_norm(h, T1, net->out_ng, net->out_nb, h);
  cf_gemm_store(h, CF_D, T1, CF_D, net->cls_w, CF_CLASSES_PAD, net->cls_b, logits, CF_CLASSES_PAD);
}
