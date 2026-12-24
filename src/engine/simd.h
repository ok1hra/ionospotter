/* simd.h — a hot loop on every CPU's widest vectors with one source.
 *
 * SKIM_CLONES compiles a function for AVX-512, AVX2 and the baseline and
 * lets the loader pick; the body is written on SkimV16f (GCC's vector
 * extension: one zmm, two ymm or four xmm). The result is the same bits on
 * every CPU: a lane is a column of its own, summed in one order, and the
 * engine is compiled with -ffp-contract=off, so a·b + c is rounded twice
 * everywhere (AVX-512 brings FMA with it).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#ifndef SKIMMER_SIMD_H
#define SKIMMER_SIMD_H

#include <string.h>

#if defined(__x86_64__) && defined(__GNUC__) && !defined(__clang__)
#define SKIM_CLONES \
  __attribute__((target_clones("avx512f", "avx2", "default"), \
                 optimize("no-tree-vectorize")))
#else
#define SKIM_CLONES
#endif

typedef float  SkimV16f __attribute__((vector_size(64)));
typedef double SkimV8d  __attribute__((vector_size(64)));

/* Unaligned loads and stores (memcpy: one instruction). Macros, not
 * functions: a vector argument has no one ABI across the clones. */
#define SKIM_LOAD(v, p)  memcpy(&(v), (p), sizeof(v))
#define SKIM_STORE(p, v) memcpy((p), &(v), sizeof(v))

#endif /* SKIMMER_SIMD_H */
