/* dcw4_int8.h — DeepCW v2 narrow's matrices in int8 and the encoders that
 * run on them (conformer_q8.inc): dcw4_kernel.c's private half, as
 * dcw4_encoder.h. Plain data and declarations only.
 * After Vojtěch Bubník OK1IAK's int8 recipe (subnoise, GPL-3.0-or-later).
 * Copyright (C) 2027 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <stdint.h>

#include "dcw4_encoder.h"

/* a float matrix [K][N] in int8: w [K / 4][N][4], a column's scale
 * (max |w| / 127) and 128 · its sum (the inputs go in + 128) */
typedef struct { const int8_t *w; const float *s; const int32_t *cs; } Dcw4Q8;
typedef struct { Dcw4Q8 ffn1_w1, ffn1_w2, qkv, out, pwin, pwout, ffn2_w1, ffn2_w2; } Dcw4LayerQ8;
typedef struct { Dcw4LayerQ8 layer[DCW4_LAYERS]; } Dcw4NetQ8;

/* the int8 attention's buffer for T1 frames: the keys (24 bytes each), the
 * values (16), their scales (4), 6 queries' weights (6), and slack */
#define DCW4_Q8_ATT_BYTES(T1) ((((size_t)(T1) + 15) / 16 * 16 + 64) * (24 + 16 + 4 + 6) + 4096)

/* mode: 1 the matrix layers, 2 the attention's products too */
typedef void (*Dcw4EncodeQ8Fn)(const Dcw4Net *net, const Dcw4NetQ8 *q8, int mode, const float *feat,
                               const float *pe, unsigned T1, float *logits, float *work,
                               unsigned char *att);
void dcw4_encode_q8_avx512(const Dcw4Net *net, const Dcw4NetQ8 *q8, int mode, const float *feat,
                           const float *pe, unsigned T1, float *logits, float *work, unsigned char *att);
void dcw4_encode_q8_avxvnni(const Dcw4Net *net, const Dcw4NetQ8 *q8, int mode, const float *feat,
                            const float *pe, unsigned T1, float *logits, float *work, unsigned char *att);
void dcw4_encode_q8_generic(const Dcw4Net *net, const Dcw4NetQ8 *q8, int mode, const float *feat,
                            const float *pe, unsigned T1, float *logits, float *work, unsigned char *att);
int  dcw4_q8_avx512_compiled(void);
int  dcw4_q8_avxvnni_compiled(void);
