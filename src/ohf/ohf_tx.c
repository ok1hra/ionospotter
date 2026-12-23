/* ohf_tx.c — see ohf_tx.h. A port of WIFILT data/ohf-phy.js.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#include "ohf_tx.h"
#include "ohf_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tag_for_rv(int rv) { return (rv & 3) + 1; }

/* coded payload bits for one RV, padded to whole blocks with LFSR filler */
static bool payload_symbols(OhfArena *a, const uint8_t *payload, size_t n, int gi, int rv,
                            OhfCx *syms, int *nBlocksOut, int *nCwOut) {
  const OhfGear *gear = &OHF_GEARS[gi];
  OhfGeom g = ohf_payload_geom(gi);           /* v0.6.1: N0 N1H N2H N4 N5 widen the payload blocks */
  const OhfConst *cst = ohf_const(gear->modulation);
  const OhfHarq *codec = ohf_harq(gear->rate);
  uint8_t *pc = OA_NEW(a, uint8_t, n + 4);
  ohf_pack_payload_crc(payload, n, pc);
  size_t infoN = (n + 4) * 8;
  uint8_t *info = OA_NEW(a, uint8_t, infoN);
  ohf_bytes_to_bits(pc, n + 4, info);
  int K = codec->base->K;
  int nCw = (int)((infoN + K - 1) / K); if (nCw < 1) nCw = 1;
  int per = ohf_harq_rv_len(codec, rv);
  uint8_t *coded = OA_NEW(a, uint8_t, (size_t)nCw * per), *u = OA_NEW(a, uint8_t, K);
  for (int c = 0; c < nCw; c++) {
    memset(u, 0, K);
    size_t lo = (size_t)c * K, hi = lo + K < infoN ? lo + K : infoN;
    if (hi > lo) memcpy(u, info + lo, hi - lo);
    ohf_harq_encode_rv(codec, u, rv, coded + (size_t)c * per);
  }
  int m = cst->bps, total = nCw * per;
  int nBlocks = (int)ceil(ceil((double)total / m) / g.nData); if (nBlocks < 1) nBlocks = 1;
  if (nBlocks > 255) return false;
  int slot = nBlocks * g.nData * m;
  uint8_t *bits = OA_NEW(a, uint8_t, slot);
  const OhfIlv *il = ohf_interleaver(total, tag_for_rv(rv));
  for (int i = 0; i < total; i++) bits[i] = coded[il->perm[i]];
  if (slot > total) ohf_filler_bits(slot - total, rv, bits + total);
  *syms = ohf_map_bits(a, bits, slot, cst, 0);
  *nBlocksOut = nBlocks; *nCwOut = nCw;
  return true;
}

static OhfCx header_symbols(OhfArena *a, const uint8_t hb[18]) {
  const OhfLdpc *l = ohf_ldpc("1/4");
  uint8_t *u = OA_NEW(a, uint8_t, l->K), *coded = OA_NEW(a, uint8_t, l->N), *bits = OA_NEW(a, uint8_t, l->N);
  ohf_bytes_to_bits(hb, 18, u);
  ohf_ldpc_encode(l, u, coded);
  const OhfIlv *il = ohf_interleaver(l->N, OHF_TAG_HEADER);
  for (int i = 0; i < l->N; i++) bits[i] = coded[il->perm[i]];
  return ohf_map_bits(a, bits, l->N, ohf_const("pi2_bpsk"), 0);
}

/* preamble + UW + (header block_i + UW) × nHdr + (payload block_j + UW) × nPay — the header's
 * blocks hdrNData long, the payload's payNData (v0.6.1 split geometry; equal for the others) */
static OhfCx frame_stream(OhfArena *a, bool narrow, OhfCx hdr, int nHdr, int hdrNData, OhfCx pay, int nPay, int payNData) {
  OhfGeom g = ohf_mode_geom(narrow);
  OhfCx pre = ohf_preamble(narrow), uw = ohf_zadoff_chu(g.nUw, OHF_ZC_ROOT);
  int n = pre.n + g.nUw + nHdr * (hdrNData + g.nUw) + nPay * (payNData + g.nUw), o = 0;
  OhfCx out = ohf_cx(a, n);
#define PUT(src, at, len) do { for (int k_ = 0; k_ < (len); k_++, o++) { out.re[o] = (src).re[(at) + k_]; out.im[o] = (src).im[(at) + k_]; } } while (0)
  PUT(pre, 0, pre.n);
  PUT(uw, 0, g.nUw);
  for (int b = 0; b < nHdr; b++) { PUT(hdr, b * hdrNData, hdrNData); PUT(uw, 0, g.nUw); }
  for (int b = 0; b < nPay; b++) { PUT(pay, b * payNData, payNData); PUT(uw, 0, g.nUw); }
#undef PUT
  return out;
}

static void shape_unit_rms(OhfArena *a, OhfCx stream, bool narrow, OhfTxBurst *out) {
  OhfGeom g = ohf_mode_geom(narrow);
  OhfCx bb = ohf_rrc_upsample(a, stream, g.sps, g.alpha, OHF_RRC_SPAN);
  int trim = OHF_RRC_SPAN * g.sps, n = bb.n;
  double e = 0;
  for (int i = trim; i < n - trim; i++) e += bb.re[i] * bb.re[i] + bb.im[i] * bb.im[i];
  int cnt = n - 2 * trim; if (cnt < 1) cnt = 1;
  double rms = sqrt(e / cnt), s = 1 / fmax(rms, 1e-12);
  out->re = malloc(sizeof(double) * n); out->im = malloc(sizeof(double) * n);
  if (!out->re || !out->im) abort();
  for (int i = 0; i < n; i++) { out->re[i] = bb.re[i] * s; out->im[i] = bb.im[i] * s; }
  out->n = n;
  out->duration_sec = n / OHF_FS_BB;
}

static bool tx_burst(const uint8_t *payload, size_t n, const char *gearId, const char *callsign,
                     unsigned seq, int rv, size_t claimLen, OhfTxBurst *out) {
  memset(out, 0, sizeof *out);
  int gi = ohf_gear_index(gearId ? gearId : "G4");
  if (gi < 0 || rv < 0 || rv > 3) return false;
  const OhfGear *gear = &OHF_GEARS[gi];
  OhfGeom g = ohf_mode_geom(gear->narrow), pg = ohf_payload_geom(gi);
  OhfArena *a = ohf_arena_new();
  OhfCx pay; int nBlocks, nCw;
  if (!payload_symbols(a, payload, n, gi, rv, &pay, &nBlocks, &nCw)) { ohf_arena_free(a); return false; }
  OhfHdr h = { 0 };
  h.gearIdx = gi; h.narrow = gear->narrow; h.nPayloadBlocks = nBlocks; h.payloadLen = (unsigned)claimLen;
  snprintf(h.callsign, sizeof h.callsign, "%s", callsign ? callsign : "NOCALL");
  h.seqNum = seq & 0xFFFF; h.rv = rv;
  if (!ohf_pack_header(&h, out->header)) { ohf_arena_free(a); return false; }
  OhfCx hs = header_symbols(a, out->header);
  OhfCx st = frame_stream(a, gear->narrow, hs, g.hdrBlocks, g.nData, pay, nBlocks, pg.nData);
  shape_unit_rms(a, st, gear->narrow, out);
  out->n_payload_blocks = nBlocks; out->n_cw = nCw;
  ohf_arena_free(a);
  return true;
}

bool ohf_tx_burst(const uint8_t *payload, size_t n, const char *gearId, const char *callsign,
                  unsigned seq, int rv, OhfTxBurst *out) {
  return tx_burst(payload, n, gearId, callsign, seq, rv, n, out);
}

bool ohf_tx_burst_claim(const uint8_t *payload, size_t n, const char *gearId, const char *callsign,
                        unsigned seq, int rv, size_t claim_len, OhfTxBurst *out) {
  return claim_len <= 0xFFFF && tx_burst(payload, n, gearId, callsign, seq, rv, claim_len, out);
}

bool ohf_tx_beacon(bool narrow, const char *callsign, const char *grid, int pwr_dbm,
                   unsigned caps, unsigned seq, OhfTxBurst *out) {
  memset(out, 0, sizeof *out);
  OhfGeom g = ohf_mode_geom(narrow);
  OhfHdr h = { 0 };
  h.gearIdx = narrow ? 0 : 1; h.narrow = narrow; h.isBeacon = true;
  snprintf(h.callsign, sizeof h.callsign, "%s", callsign ? callsign : "NOCALL");
  snprintf(h.grid, sizeof h.grid, "%s", grid ? grid : "");
  h.pwrDbm = pwr_dbm; h.caps = caps & 0xFF; h.beaconSeq = seq & 0xFF; h.seqNum = h.beaconSeq;
  if (!ohf_pack_header(&h, out->header)) return false;
  OhfArena *a = ohf_arena_new();
  OhfCx hs = header_symbols(a, out->header);
  OhfCx st = frame_stream(a, narrow, hs, g.hdrBlocks, g.nData, hs, 0, g.nData);
  shape_unit_rms(a, st, narrow, out);
  ohf_arena_free(a);
  return true;
}

/* HarqPhyModem::encode_narrow_short_sack: the 96 info bits + the shortened code's parity,
 * interleaved (tag 0), right after the narrow preamble + UW */
bool ohf_tx_short_sack(const OhfShortSack *ss, OhfTxBurst *out) {
  memset(out, 0, sizeof *out);
  uint8_t raw[OHF_SSACK_BYTES];
  ohf_pack_short_sack(ss, raw);
  const OhfLdpc *l = ohf_ldpc(ss->robust ? "2/3" : "1/2");
  const OhfConst *cst = ohf_const(ss->robust ? "pi2_bpsk" : "qpsk");
  int nBlk = ss->robust ? OHF_SSACK_ROBUST_BLOCKS : OHF_SSACK_FAST_BLOCKS;
  OhfGeom g = ohf_mode_geom(true);
  OhfArena *a = ohf_arena_new();
  uint8_t *u = OA_NEW(a, uint8_t, l->K), *cw = OA_NEW(a, uint8_t, l->N);
  ohf_bytes_to_bits(raw, OHF_SSACK_BYTES, u);
  ohf_ldpc_encode(l, u, cw);
  int mBits = l->N - l->K, txN = 96 + mBits;
  uint8_t *tx = OA_NEW(a, uint8_t, txN), *bits = OA_NEW(a, uint8_t, txN);
  memcpy(tx, cw, 96); memcpy(tx + 96, cw + l->K, mBits);
  const OhfIlv *il = ohf_interleaver(txN, OHF_TAG_HEADER);
  for (int i = 0; i < txN; i++) bits[i] = tx[il->perm[i]];
  OhfCx syms = ohf_map_bits(a, bits, txN, cst, 0);
  if (syms.n != nBlk * g.nData) { ohf_arena_free(a); return false; }
  OhfCx st = frame_stream(a, true, syms, nBlk, g.nData, syms, 0, g.nData);
  shape_unit_rms(a, st, true, out);
  ohf_arena_free(a);
  return true;
}

void ohf_tx_free(OhfTxBurst *b) {
  if (!b) return;
  free(b->re); free(b->im);
  b->re = b->im = NULL; b->n = 0;
}

static long gcd_l(long a, long b) { while (b) { long t = a % b; a = b; b = t; } return a; }

float *ohf_tx_audio(const OhfTxBurst *b, double fs_out, double carrier_hz, double peak_dbfs, size_t *nOut) {
  long fo = lround(fs_out), g = gcd_l(fo, (long)OHF_FS_BB);
  int up = (int)(fo / g), down = (int)((long)OHF_FS_BB / g);
  OhfArena *a = ohf_arena_new();
  OhfCx bb = { b->re, b->im, b->n };
  OhfCx x = ohf_resample_rational(a, bb, up, down);
  int n = x.n;
  float *out = malloc(sizeof(float) * (n ? n : 1));
  double *tmp = OA_NEW(a, double, n);
  if (!out) abort();
  double w = 2 * M_PI * carrier_hz / fs_out, peak = 0;
  for (int i = 0; i < n; i++) {
    double v = x.re[i] * cos(w * i) - x.im[i] * sin(w * i);
    tmp[i] = v; double av = fabs(v); if (av > peak) peak = av;
  }
  double gn = peak > 1e-12 ? pow(10, peak_dbfs / 20) / peak : 1;
  for (int i = 0; i < n; i++) out[i] = (float)(tmp[i] * gn);
  ohf_arena_free(a);
  *nOut = (size_t)n;
  return out;
}

double ohf_tx_burst_seconds(const char *gearId, size_t payloadLen, int rv) {
  int gi = ohf_gear_index(gearId);
  if (gi < 0) return 0;
  const OhfGear *gear = &OHF_GEARS[gi];
  OhfGeom g = ohf_mode_geom(gear->narrow), pg = ohf_payload_geom(gi);
  const OhfHarq *codec = ohf_harq(gear->rate);
  int m = ohf_const(gear->modulation)->bps;
  int nCw = (int)ceil((double)(payloadLen + 4) * 8 / codec->base->K); if (nCw < 1) nCw = 1;
  int nBlocks = (int)ceil(ceil((double)nCw * ohf_harq_rv_len(codec, rv) / m) / pg.nData); if (nBlocks < 1) nBlocks = 1;
  int nSym = 256 + g.nUw + g.hdrBlocks * (g.nData + g.nUw) + nBlocks * (pg.nData + g.nUw);
  return (double)(nSym * g.sps + OHF_RRC_SPAN * g.sps) / OHF_FS_BB;
}
