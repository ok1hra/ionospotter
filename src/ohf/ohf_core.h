/* ohf_core.h — the frozen L1 pieces of open-hf-2800 in C (internal).
 *
 * A port of WIFILT's data/ohf-core.js (itself a port of open-hf-2800 at
 * 5ae4fb7: sim/open_hf_sim/{l1_tables,fec,constellations,filters}.py,
 * bench/open_hf_bench/framing.py, modem/open_hf_l2/harq.py): QC-LDPC tables,
 * encoder and normalized min-sum decoder, the Type-II IR-HARQ extended
 * graphs and soft accumulator, constellations and soft demapping,
 * interleaver, filler, preamble, Zadoff-Chu, CRCs, the 18-byte burst header
 * (base-38 call, micro-beacon), and the small DSP kit (radix-2 FFT, Bluestein,
 * RRC, Kaiser resampler). Function for function with the JS, doubles, the
 * same operation order.
 *
 * Conventions: bits are uint8_t 0/1, MSB first in every byte; complex
 * vectors are OhfCx {re, im, n}; LLR > 0 means bit 0.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define OHF_Z            24
#define OHF_N_CW         576
#define OHF_IR_EXT_MB    12
#define OHF_IR_EXT_BITS  288
#define OHF_FS_BB        19200.0
#define OHF_FS_AUDIO     48000.0
#define OHF_CARRIER_HZ   1500.0
#define OHF_RRC_SPAN     24
#define OHF_ZC_ROOT      5
#define OHF_TAG_HEADER   0
#define OHF_N_GEARS      17
#define OHF_GRID_NONE    0x1FFFFFF

/* ── arena: every temporary of one decode, freed at once ─────────────── */
typedef struct OhfArena OhfArena;
OhfArena *ohf_arena_new(void);
void      ohf_arena_free(OhfArena *a);
void     *ohf_arena_alloc(OhfArena *a, size_t bytes);      /* zeroed */
#define OA_NEW(a, type, n) ((type *)ohf_arena_alloc((a), sizeof(type) * (size_t)((n) > 0 ? (n) : 1)))

typedef struct { double *re, *im; int n; } OhfCx;
OhfCx ohf_cx(OhfArena *a, int n);                          /* zeroed */
OhfCx ohf_cx_copy(OhfArena *a, OhfCx x);
OhfCx ohf_cx_slice(OhfArena *a, OhfCx x, int lo, int hi);  /* copy of [lo, hi) clipped */
OhfCx ohf_cx_view(OhfCx x, int lo, int hi);                /* no copy */

double ohf_jsround(double x);                              /* JS Math.round */

/* ── gears ────────────────────────────────────────────────────────────── */
typedef struct {
  const char *id, *modulation, *rate;
  bool narrow;
} OhfGear;
extern const OhfGear OHF_GEARS[OHF_N_GEARS];               /* G0..G7, N1..N3, N0 N1H N2H N4 N5, G1H */
int ohf_gear_index(const char *id);                         /* -1 = none */

typedef struct {
  int baud; double alpha; int nData, nUw, hdrBlocks, lPre, lPost, sps;
} OhfGeom;
OhfGeom ohf_mode_geom(bool narrow);
/* v0.6.1: the payload's geometry (ohf_phy::payload_geom). The header keeps the mode's
 * 24/16 (narrow) or 96/32 (wide) blocks; the Phase B narrow gears widen their payload
 * blocks: N0 32/16, N2H 40/16, N1H N4 N5 48/16. */
OhfGeom ohf_payload_geom(int gearIdx);

/* ── interleaver, filler, preamble, ZC ─────────────────────────────────── */
typedef struct { int n; int *perm, *inv; } OhfIlv;
const OhfIlv *ohf_interleaver(int n, int tag);             /* cached */
void ohf_filler_bits(int n, int rv, uint8_t *out);
OhfCx ohf_preamble(bool narrow);                           /* cached, 256 symbols, do not free */
OhfCx ohf_zadoff_chu(int len, int root);                   /* cached, do not free */

/* ── QC-LDPC ───────────────────────────────────────────────────────────── */
typedef struct OhfGraph OhfGraph;
typedef struct {
  int  label;                         /* 0..5 = 1/4 1/3 1/2 2/3 3/4 5/6 */
  int  kb, mb, rMid, K, M, N;
  int *hd;                            /* mb × kb shifts, -1 = zero block */
  int *full;                          /* mb × (kb+mb) */
  OhfGraph *g;                        /* lazily compiled */
} OhfLdpc;
int  ohf_rate_label(const char *rate);                     /* -1 = unknown */
const OhfLdpc *ohf_ldpc(const char *rate);
void ohf_ldpc_encode(const OhfLdpc *c, const uint8_t *u, uint8_t *out);
/* Decode: coded (nTot bits) and ext (nTot) into caller buffers (may be NULL);
 * returns converged. nTot = the graph's variable count. */
bool ohf_ldpc_decode(const OhfLdpc *c, const double *llr, int maxIter, double alpha, double clip,
                     uint8_t *coded, double *ext);

typedef struct {
  const OhfLdpc *base;
  int *h1, *h2;                       /* 12 × kb ext tables */
  OhfGraph *g1, *g2;
} OhfHarq;
const OhfHarq *ohf_harq(const char *rate);
int  ohf_harq_rv_len(const OhfHarq *h, int rv);
void ohf_harq_encode_rv(const OhfHarq *h, const uint8_t *u, int rv, uint8_t *out);
bool ohf_harq_decode_joint1(const OhfHarq *h, const double *llr, int maxIter, double alpha, double clip,
                            uint8_t *coded, double *ext);
bool ohf_harq_decode_joint2(const OhfHarq *h, const double *llr, int maxIter, double alpha, double clip,
                            uint8_t *coded, double *ext);

typedef struct {
  unsigned seq; int gearIdx; unsigned payloadLen; char rate[4]; int nCw;
  double *l0, *l1, *l2;               /* nCw×576, nCw×288, nCw×288 (NULL = none) */
  int rvCount;
} OhfHarqEntry;
OhfHarqEntry *ohf_harq_entry_new(unsigned seq, int gearIdx, unsigned payloadLen, const char *rate, int nCw);
void ohf_harq_entry_free(OhfHarqEntry *e);
void ohf_harq_entry_add(OhfHarqEntry *e, int rv, const double *llrs /* nCw × rvlen */);
OhfHarqEntry *ohf_harq_entry_clone(const OhfHarqEntry *e);   /* a deep copy */
int  ohf_harq_entry_next_rv(const OhfHarqEntry *e);
/* info: nCw × K bits */
void ohf_harq_entry_decode(const OhfHarqEntry *e, int maxIter, double clip, uint8_t *info);

/* ── constellations ───────────────────────────────────────────────────── */
typedef struct {
  char name[12];
  int bps, order;
  double *re, *im;
  bool pi2;
} OhfConst;
const OhfConst *ohf_const(const char *name);               /* cached */
OhfCx ohf_map_bits(OhfArena *a, const uint8_t *bits, int nbits, const OhfConst *c, int startIndex);
/* noiseVar: nv (scalar) when nva == NULL, else per symbol */
void ohf_demap_llr(OhfCx sym, double nv, const double *nva, const OhfConst *c, int startIndex,
                   double clip, double *out);
void ohf_soft_symbols(const double *llrs, int nllr, const OhfConst *c, int startIndex,
                      OhfCx mean, double *var);

/* ── CRCs, bits ─────────────────────────────────────────────────────────── */
unsigned ohf_crc16ccitt(const uint8_t *d, size_t n);
unsigned ohf_crc24q(const uint8_t *d, size_t n);
uint32_t ohf_crc32(const uint8_t *d, size_t n);
void ohf_bytes_to_bits(const uint8_t *b, size_t n, uint8_t *bits);
void ohf_bits_to_bytes(const uint8_t *bits, size_t nbits, uint8_t *b);  /* ceil(nbits/8) */

/* ── burst header ─────────────────────────────────────────────────────── */
typedef struct {
  int  gearIdx;                       /* 0..16: OHF_GEARS, not the header's 4 bits */
  bool narrow;
  int  nPayloadBlocks;
  unsigned payloadLen;
  char callsign[16];
  unsigned seqNum;
  int  rv;
  bool isBeacon;
  char grid[8]; int pwrDbm; unsigned caps; unsigned beaconSeq;
} OhfHdr;
/* FALSE: the callsign or grid does not fit (as the JS throws) */
bool ohf_pack_header(const OhfHdr *h, uint8_t out[18]);
bool ohf_unpack_header(const uint8_t raw[18], OhfHdr *h);
bool ohf_pack_grid(const char *grid, unsigned *code, bool *is6);
void ohf_unpack_grid(unsigned code, bool is6, char out[8]);
void ohf_pack_payload_crc(const uint8_t *p, size_t n, uint8_t *out /* n+4 */);
bool ohf_unpack_payload_crc(const uint8_t *raw, size_t rawn, size_t len);

/* ── Compact Narrow Short-SACK (v0.6.1, framing.rs; OHF-003 §4.3): 12 bytes, no
 * BurstHeader, right after the narrow preamble + UW — fast QPSK R1/2 shortened in
 * 8 blocks (1.48 s) or robust π/2-BPSK R2/3 shortened in 12 (1.88 s). Sent only in a
 * session both sides opened with FLAG_NARROW_V2. */
#define OHF_SSACK_BYTES 12
#define OHF_SSACK_FAST_BLOCKS 8
#define OHF_SSACK_ROBUST_BLOCKS 12
typedef struct OhfShortSack {
  unsigned session, ackSeq;
  bool ok, robust;
  int nextRv, subCount, ackBitmap, recGear;   /* recGear 0..15 */
  bool haveSnr, haveEvm;
  double snrDb, evmDb;
} OhfShortSack;
void ohf_pack_short_sack(const OhfShortSack *s, uint8_t out[OHF_SSACK_BYTES]);
bool ohf_unpack_short_sack(const uint8_t raw[OHF_SSACK_BYTES], OhfShortSack *s);

/* ── DSP kit ──────────────────────────────────────────────────────────── */
void  ohf_fft_pow2(double *re, double *im, int n, bool inverse);
OhfCx ohf_fft(OhfArena *a, OhfCx x, bool inverse);         /* any length, new array */
const double *ohf_rrc_taps(int sps, double alpha, int span, int *ntaps);   /* cached */
OhfCx ohf_rrc_upsample(OhfArena *a, OhfCx sym, int sps, double alpha, int span);
double ohf_bessel_i0(double x);
double ohf_sinc(double x);
void  ohf_kaiser_lpf(double cut, int nTaps, double beta, double *h);
OhfCx ohf_resample_rational(OhfArena *a, OhfCx x, int up, int down);
