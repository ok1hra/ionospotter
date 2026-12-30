/* ohf_test.c — the `ohf` gate: the C port of open-hf-2800's PHY against
 * upstream's own golden vectors and RX captures (tests/ohf/vectors.txt,
 * cap-*.s16 — converted from WIFILT's tools/fixtures/ohf by convert.py), the
 * same receiver checks as WIFILT's tools/ohf-demod-test.js (same PRNG, so the
 * same noise), and the streaming Receiver at 12 kHz — IonoSpotter's rate —
 * for every gear, a beacon and the narrow slots, plus IR-HARQ repair.
 *
 *   ionospotter-ohf-test TESTDIR                 the gate
 *   ionospotter-ohf-test TESTDIR --emit OUTDIR    also write the 12 kHz stream
 *                                                and the C decodes for ohf-js
 *   ionospotter-ohf-test --bench SECONDS          CPU of the Receiver at 12 kHz
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "ohf_core.h"
#include "ohf_demod.h"
#include "ohf_rx.h"
#include "ohf_tx.h"

#include <glib.h>
#include <stdarg.h>
#include <stddef.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define FS12 12000.0
static int pass, fail;
static void check(const char *name, bool ok, const char *fmt, ...) G_GNUC_PRINTF(3, 4);
static void check(const char *name, bool ok, const char *fmt, ...) {
  if (ok) { pass++; return; }
  fail++;
  printf("FAIL %s", name);
  if (fmt && *fmt) {
    va_list ap; va_start(ap, fmt);
    printf(": ");
    vprintf(fmt, ap);
    va_end(ap);
  }
  printf("\n");
}

/* ── helpers ──────────────────────────────────────────────────────────── */
static char *hex(const uint8_t *b, size_t n) {
  char *s = g_malloc(2 * n + 1);
  for (size_t i = 0; i < n; i++) sprintf(s + 2 * i, "%02x", b[i]);
  s[2 * n] = 0;
  return s;
}
static uint8_t *unhex(const char *h, size_t *n) {
  size_t l = strlen(h) / 2;
  uint8_t *b = g_malloc(l ? l : 1);
  for (size_t i = 0; i < l; i++) { unsigned v; sscanf(h + 2 * i, "%2x", &v); b[i] = (uint8_t)v; }
  *n = l;
  return b;
}
static char *sha_hex(const void *d, size_t n) {
  return g_compute_checksum_for_data(G_CHECKSUM_SHA256, d, n);
}
/* np.round(x*1e6).astype(int64), column_stack(re, im) → sha256 */
static char *sha_cx(const double *re, const double *im, int n) {
  int64_t *q = g_new(int64_t, 2 * (size_t)n);
  for (int i = 0; i < n; i++) { q[2 * i] = (int64_t)nearbyint(re[i] * 1e6); q[2 * i + 1] = (int64_t)nearbyint(im[i] * 1e6); }
  char *s = sha_hex(q, sizeof(int64_t) * 2 * (size_t)n);
  g_free(q);
  return s;
}
static double *parse_list(const char *s, int *n) {
  gchar **p = g_strsplit(s, ",", -1);
  int c = (int)g_strv_length(p);
  double *v = g_new(double, c ? c : 1);
  for (int i = 0; i < c; i++) v[i] = g_ascii_strtod(p[i], NULL);
  g_strfreev(p);
  *n = c;
  return v;
}

/* xorshift + Box-Muller, the JS test's own, so the noise is the same */
static uint32_t seed = 0x2800;
static double rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed / 4294967296.0; }
static double gauss(void) { double u = 0; while (u == 0) u = rnd(); return sqrt(-2 * log(u)) * cos(2 * M_PI * rnd()); }

/* complex 19.2 kHz baseband → real audio at fs with CFO and AWGN at snrDb (2.5 kHz ref) */
static double *to_audio(const OhfTxBurst *tx, double fs, double snrDb, double cfoHz, double leadSec, int *nOut) {
  OhfArena *a = ohf_arena_new();
  int lead = (int)ohf_jsround(leadSec * OHF_FS_BB);
  OhfCx x = ohf_cx(a, tx->n + 2 * lead);
  memcpy(x.re + lead, tx->re, sizeof(double) * tx->n); memcpy(x.im + lead, tx->im, sizeof(double) * tx->n);
  OhfCx y = ohf_resample_fft_arbitrary(a, x, OHF_FS_BB, fs);
  int n = y.n;
  double *out = g_new(double, n), w = 2 * M_PI * (OHF_CARRIER_HZ + cfoHz) / fs;
  for (int i = 0; i < n; i++) out[i] = y.re[i] * cos(w * i) - y.im[i] * sin(w * i);
  double sigP = 0.5, noiseP = sigP / pow(10, snrDb / 10) * (fs / 2) / 2500, sd = sqrt(noiseP);
  for (int i = 0; i < n; i++) out[i] += sd * gauss();
  ohf_arena_free(a);
  *nOut = n;
  return out;
}

static void decode_audio(OhfHarqRx *h, const double *audio, int n, double fs, int mode, OhfDecodeResult *r) {
  OhfArena *a = ohf_arena_new();
  OhfCx bb = ohf_audio_to_baseband(a, audio, n, fs, OHF_CARRIER_HZ);
  OhfDecodeOpts o = { mode, 0, 0, 0, 0 };
  ohf_harqrx_decode(h, bb, &o, r);
  ohf_arena_free(a);
}

/* ── 1. vectors ───────────────────────────────────────────────────────── */
static void vectors(const char *dir) {
  char *path = g_build_filename(dir, "vectors.txt", NULL), *txt = NULL;
  if (!g_file_get_contents(path, &txt, NULL, NULL)) { check("vectors.txt", false, "%s", path); g_free(path); return; }
  gchar **lines = g_strsplit(txt, "\n", -1);
  OhfHarqRx *rx = ohf_harqrx_new(3);
  const char *msgTxt = "CQ CQ DE NT7S OPEN-HF-2800 L1 V2 GOLDEN VECTOR 73";
  for (int li = 0; lines[li]; li++) {
    if (!lines[li][0]) continue;
    gchar **f = g_strsplit(lines[li], " ", -1);
    int nf = (int)g_strv_length(f);
    char name[96];
    snprintf(name, sizeof name, "%s %s%s%s", f[0], nf > 1 ? f[1] : "", nf > 2 ? " " : "", nf > 2 && strlen(f[2]) < 12 ? f[2] : "");
    if (!strcmp(f[0], "ldpc")) {
      const OhfLdpc *c = ohf_ldpc(f[1]);
      uint8_t *info = g_new0(uint8_t, c->K), *cw = g_new0(uint8_t, c->N), *by = g_new0(uint8_t, (c->N + 7) / 8);
      for (int i = 0; i < c->K; i++) info[i] = ((i * 7 + 3) >> 2) & 1;
      ohf_ldpc_encode(c, info, cw);
      ohf_bits_to_bytes(cw, c->N, by);
      char *hx = hex(by, (c->N + 7) / 8), *sh = sha_hex(by, (c->N + 7) / 8);
      check(name, c->N == atoi(f[2]) && c->K == atoi(f[3]) && !strcmp(hx, f[4]) && !strcmp(sh, f[5]), "n %d k %d", c->N, c->K);
      g_free(hx); g_free(sh); g_free(info); g_free(cw); g_free(by);
    } else if (!strcmp(f[0], "harq")) {
      const OhfHarq *h = ohf_harq(f[1]);
      int rv = atoi(f[2]), len = ohf_harq_rv_len(h, rv);
      uint8_t *info = g_new0(uint8_t, h->base->K), *cw = g_new0(uint8_t, len), *by = g_new0(uint8_t, (len + 7) / 8);
      for (int i = 0; i < h->base->K; i++) info[i] = ((i * 11 + 5) >> 1) & 1;
      ohf_harq_encode_rv(h, info, rv, cw);
      ohf_bits_to_bytes(cw, len, by);
      char *sh = sha_hex(by, (len + 7) / 8), *pre = hex(by, 16);
      check(name, len == atoi(f[3]) && !strcmp(sh, f[4]) && !strcmp(pre, f[5]), "len %d", len);
      g_free(sh); g_free(pre); g_free(info); g_free(cw); g_free(by);
    } else if (!strcmp(f[0], "ilv")) {
      const OhfIlv *il = ohf_interleaver(atoi(f[1]), atoi(f[2]));
      int32_t *p = g_new(int32_t, il->n ? il->n : 1);
      for (int i = 0; i < il->n; i++) p[i] = il->perm[i];
      char *sh = sha_hex(p, sizeof(int32_t) * il->n);
      GString *first = g_string_new(NULL);
      for (int i = 0; i < 16 && i < il->n; i++) g_string_append_printf(first, i ? ",%d" : "%d", il->perm[i]);
      check(name, !strcmp(sh, f[3]) && !strcmp(first->str, f[4]), "%s", first->str);
      g_free(sh); g_free(p); g_string_free(first, TRUE);
    } else if (!strcmp(f[0], "filler")) {
      uint8_t bits[128], by[16];
      ohf_filler_bits(128, atoi(f[1]), bits);
      ohf_bits_to_bytes(bits, 128, by);
      char *hx = hex(by, 16);
      check(name, !strcmp(hx, f[2]), "%s", hx);
      g_free(hx);
    } else if (!strcmp(f[0], "preamble")) {
      OhfCx p = ohf_preamble(!strcmp(f[1], "narrow"));
      char *sh = sha_cx(p.re, p.im, p.n);
      check(name, !strcmp(sh, f[2]), NULL);
      g_free(sh);
    } else if (!strcmp(f[0], "hdr")) {
      OhfHdr h = { 0 };
      h.gearIdx = ohf_gear_index(f[3]); h.narrow = atoi(f[4]); h.nPayloadBlocks = atoi(f[5]); h.payloadLen = (unsigned)atoi(f[6]);
      snprintf(h.callsign, sizeof h.callsign, "%s", strcmp(f[7], "-") ? f[7] : "");
      h.seqNum = (unsigned)atoi(f[8]); h.rv = atoi(f[9]); h.isBeacon = atoi(f[10]);
      snprintf(h.grid, sizeof h.grid, "%s", strcmp(f[11], "-") ? f[11] : "");
      h.pwrDbm = atoi(f[12]); h.caps = (unsigned)atoi(f[13]); h.beaconSeq = (unsigned)atoi(f[14]);
      uint8_t raw[18];
      bool ok = ohf_pack_header(&h, raw);
      char *hx = hex(raw, 18);
      check(name, ok && !strcmp(hx, f[2]), "%s vs %s", hx, f[2]);
      g_free(hx);
      size_t n; uint8_t *b = unhex(f[2], &n);
      OhfHdr back;
      bool u = ohf_unpack_header(b, &back);
      char un[96]; snprintf(un, sizeof un, "hdr unpack %s", f[1]);
      check(un, u && !strcmp(back.callsign, h.callsign) && back.gearIdx == h.gearIdx &&
                back.seqNum == (h.isBeacon ? h.beaconSeq : h.seqNum) &&
                (!h.isBeacon || (!strcmp(back.grid, h.grid) && back.caps == h.caps && back.pwrDbm == h.pwrDbm)),
            "%s %s", back.callsign, back.grid);
      g_free(b);
    } else if (!strcmp(f[0], "const")) {
      const OhfConst *c = ohf_const(f[1]);
      int nr, ni; double *re = parse_list(f[2], &nr), *im = parse_list(f[3], &ni);
      double me = 0;
      for (int i = 0; i < nr && c; i++) me = fmax(me, fmax(fabs(c->re[i] - re[i]), fabs(c->im[i] - im[i])));
      check(name, c && c->order == nr && me < 1e-12, "maxErr %g", me);
      g_free(re); g_free(im);
    } else if (!strcmp(f[0], "demap16")) {
      double nv = g_ascii_strtod(f[1], NULL);
      int n, n2, nl; double *yr = parse_list(f[2], &n), *yi = parse_list(f[3], &n2), *ll = parse_list(f[4], &nl);
      double *out = g_new(double, nl);
      OhfCx y = { yr, yi, n };
      ohf_demap_llr(y, nv, NULL, ohf_const("16apsk"), 0, 20, out);
      double me = 0; for (int i = 0; i < nl; i++) me = fmax(me, fabs(out[i] - ll[i]));
      check("demap 16apsk", me < 1e-9, "maxErr %g", me);
      g_free(yr); g_free(yi); g_free(ll); g_free(out);
    } else if (!strcmp(f[0], "ldpcdec")) {
      const OhfLdpc *c = ohf_ldpc(f[1]);
      int n; double *llr = parse_list(f[4], &n);
      uint8_t *cw = g_new0(uint8_t, c->N), *by = g_new0(uint8_t, (c->N + 7) / 8);
      bool conv = ohf_ldpc_decode(c, llr, 15, 0.75, 25, cw, NULL);
      ohf_bits_to_bytes(cw, c->N, by);
      char *hx = hex(by, (c->N + 7) / 8);
      check(name, !strcmp(hx, f[3]) && conv == (bool)atoi(f[2]), "conv %d/%s", conv, f[2]);
      g_free(hx); g_free(llr); g_free(cw); g_free(by);
    } else if (!strcmp(f[0], "burst")) {
      char gid[4] = ""; int rv = -1;
      const char *u = strstr(f[1], "_rv");                 /* "G0_rv0", "N1H_rv1" */
      if (u && u - f[1] < (ptrdiff_t)sizeof gid) { memcpy(gid, f[1], (size_t)(u - f[1])); gid[u - f[1]] = 0; rv = atoi(u + 3); }
      OhfTxBurst tx;
      bool ok = ohf_tx_burst((const uint8_t *)msgTxt, strlen(msgTxt), gid, "NT7S-7", 1234, rv, &tx);
      char *hh = hex(tx.header, 18), *sh = sha_cx(tx.re, tx.im, tx.n);
      double est = ohf_tx_burst_seconds(gid, strlen(msgTxt), rv);
      check(name, ok && !strcmp(hh, f[2]) && tx.n_payload_blocks == atoi(f[3]) && tx.n == atoi(f[4]) && !strcmp(sh, f[5]) &&
                  fabs(est - tx.duration_sec) < 1e-9,
            "hdr %s blocks %d n %d sha %s", hh, tx.n_payload_blocks, tx.n, sh);
      g_free(hh); g_free(sh);
      ohf_tx_free(&tx);
    } else if (!strcmp(f[0], "ssack")) {
      /* ssack NAME packed_hex n_bb bb_sha session ack ok next_rv sub bitmap rec_gear snr evm robust (v0.6.1) */
      OhfShortSack ss = { (unsigned)strtoul(f[5], NULL, 0), (unsigned)strtoul(f[6], NULL, 0), atoi(f[7]) != 0, atoi(f[14]) != 0,
                          atoi(f[8]), atoi(f[9]), (int)strtol(f[10], NULL, 0), ohf_gear_index(f[11]), true, true,
                          atof(f[12]), atof(f[13]) };
      uint8_t pk[OHF_SSACK_BYTES];
      ohf_pack_short_sack(&ss, pk);
      char *ph = hex(pk, OHF_SSACK_BYTES);
      OhfShortSack back;
      bool un = ohf_unpack_short_sack(pk, &back);
      bool same = un && back.session == ss.session && back.ackSeq == ss.ackSeq && back.ok == ss.ok && back.robust == ss.robust &&
                  back.nextRv == ss.nextRv && back.subCount == ss.subCount && back.ackBitmap == ss.ackBitmap &&
                  back.recGear == ss.recGear && back.haveSnr && fabs(back.snrDb - ss.snrDb) < 0.26 && back.haveEvm &&
                  fabs(back.evmDb - ss.evmDb) < 0.13;
      uint8_t bad[OHF_SSACK_BYTES];
      memcpy(bad, pk, sizeof bad); bad[4] ^= 1;
      OhfTxBurst tx;
      bool ok = ohf_tx_short_sack(&ss, &tx);
      char *sh = ok ? sha_cx(tx.re, tx.im, tx.n) : g_strdup("-");
      check(name, !strcmp(ph, f[2]) && same && !ohf_unpack_short_sack(bad, &back) && ok && tx.n == atoi(f[3]) && !strcmp(sh, f[4]),
            "packed %s round trip %d n %d sha %s", ph, same, ok ? tx.n : -1, sh);
      g_free(ph); g_free(sh);
      if (ok) ohf_tx_free(&tx);
    } else if (!strcmp(f[0], "beacon")) {
      OhfTxBurst tx;
      bool ok = ohf_tx_beacon(g_str_has_prefix(f[1], "narrow"), "NT7S/P", "CN85kc", 37, 0x83, 42, &tx);
      char *hh = hex(tx.header, 18), *sh = sha_cx(tx.re, tx.im, tx.n);
      check(name, ok && !strcmp(hh, f[2]) && !strcmp(sh, f[3]), "hdr %s", hh);
      g_free(hh); g_free(sh);
      ohf_tx_free(&tx);
    } else if (!strcmp(f[0], "cap")) {
      char *p = g_strdup_printf("%s/cap-%s.s16", dir, f[1]), *raw = NULL;
      gsize len = 0;
      if (!g_file_get_contents(p, &raw, &len, NULL)) { check(name, false, "no %s", p); g_free(p); g_strfreev(f); continue; }
      int n = (int)(len / 2);
      double *audio = g_new(double, n);
      for (int i = 0; i < n; i++) { int16_t v; memcpy(&v, raw + 2 * i, 2); audio[i] = v / 32768.0; }
      OhfDecodeResult r;
      double t0 = g_get_monotonic_time();
      decode_audio(rx, audio, n, atof(f[2]), 0, &r);
      if (g_getenv("OHF_VERBOSE")) printf("cap %s det %d hdr %d pay %d snr %.1f cfo %.2f %.0f ms\n", f[1], r.detected, r.headerOk, r.payloadOk, r.snrDb, r.totalCfoHz, (g_get_monotonic_time() - t0) / 1e3);
      if (!strcmp(f[3], "beacon")) {
        check(name, r.headerOk && r.header.isBeacon && !strcmp(r.header.callsign, "OK1HRA") && !strcmp(r.header.grid, f[4]) &&
                    r.header.caps == (unsigned)atoi(f[6]) && r.header.pwrDbm == atoi(f[5]),
              "hdr %d call %s grid %s", r.headerOk, r.header.callsign, r.header.grid);
      } else {
        char *ph = r.payloadOk ? hex(r.payload, r.payload_n) : g_strdup("");
        bool ok = r.payloadOk && !strcmp(ph, f[6]) && !strcmp(r.header.callsign, "OK1HRA-1") && r.header.seqNum == 77;
        check(name, ok, "det %d hdr %d pay %d cfo %.2f", r.detected, r.headerOk, r.payloadOk, r.totalCfoHz);
        if (ok) { char cn[64]; snprintf(cn, sizeof cn, "cap %s cfo", f[1]); check(cn, fabs(r.totalCfoHz - atof(f[5])) < 1.0, "%.3f", r.totalCfoHz); }
        g_free(ph);
      }
      free(r.payload);
      g_free(audio); g_free(raw); g_free(p);
    }
    g_strfreev(f);
  }
  /* CRCs, FFT */
  check("crc32", ohf_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u, NULL);
  check("crc16", ohf_crc16ccitt((const uint8_t *)"123456789", 9) == 0x29B1, NULL);
  check("crc24q", ohf_crc24q((const uint8_t *)"123456789", 9) == 0x21CF02, NULL);
  static const int fsz[3] = { 40, 128, 300 };
  for (int t = 0; t < 3; t++) {
    int n = fsz[t];
    OhfArena *a = ohf_arena_new();
    OhfCx x = ohf_cx(a, n);
    for (int i = 0; i < n; i++) { x.re[i] = sin(i * 0.37); x.im[i] = cos(i * 1.1); }
    OhfCx y = ohf_fft(a, ohf_fft(a, x, false), true);
    double e = 0; for (int i = 0; i < n; i++) e = fmax(e, fmax(fabs(y.re[i] - x.re[i]), fabs(y.im[i] - x.im[i])));
    char nm[32]; snprintf(nm, sizeof nm, "fft roundtrip %d", n);
    check(nm, e < 1e-9, "err %g", e);
    ohf_arena_free(a);
  }
  /* 2. the JS test's loopback (16 kHz, one shot decode), every gear */
  static const char *msg = "OHF loopback: the quick brown fox jumps over the lazy dog 0123456789 73";
  static const struct { const char *g; double snr; } cases[] = {
    { "G0", 2 }, { "G1", 4 }, { "G2", 10 }, { "G3", 14 }, { "G4", 18 }, { "G5", 22 }, { "G6", 27 }, { "G7", 31 },
    { "N1", 6 }, { "N2", 11 }, { "N3", 15 },
    /* v0.6.1's split-geometry narrow gears */
    { "N0", 3 }, { "N1H", 9 }, { "N2H", 13 }, { "N4", 17 }, { "N5", 24 },
    /* v0.7.0's wide gear between G1 and G2 */
    { "G1H", 7 } };
  for (size_t c = 0; c < G_N_ELEMENTS(cases); c++) {
    OhfTxBurst tx;
    ohf_tx_burst((const uint8_t *)msg, strlen(msg), cases[c].g, "OK1HRA-7", 4242, 0, &tx);
    int n; double *audio = to_audio(&tx, 16000, cases[c].snr, 17.5, 0.4, &n);
    OhfDecodeResult r;
    double t0 = g_get_monotonic_time();
    decode_audio(rx, audio, n, 16000, 0, &r);
    if (g_getenv("OHF_VERBOSE")) printf("loop %s %.0f dB pay %d snr %.1f evm %.1f %.0f ms\n", cases[c].g, cases[c].snr, r.payloadOk, r.snrDb, r.evmDb, (g_get_monotonic_time() - t0) / 1e3);
    char nm[48]; snprintf(nm, sizeof nm, "loopback16k %s @%.0f dB", cases[c].g, cases[c].snr);
    check(nm, r.payloadOk && r.payload_n == strlen(msg) && !memcmp(r.payload, msg, r.payload_n),
          "det %d hdr %d cfo %.2f snr %.1f", r.detected, r.headerOk, r.totalCfoHz, r.snrDb);
    free(r.payload); g_free(audio); ohf_tx_free(&tx);
  }
  /* 4. IR-HARQ repair (the JS test's numbers) */
  {
    OhfHarqRx *h = ohf_harqrx_new(3);
    uint8_t big[200];
    for (int i = 0; i < 200; i++) big[i] = (uint8_t)((i * 37 + 11) & 0xFF);
    double snr = 14.5;
    bool firstOk = false, comb = false, combOk = false;
    for (int att = 0; att < 4 && !comb; att++) {
      OhfTxBurst t0, t1;
      ohf_tx_burst(big, 200, "G4", "OK1HRA", 900 + att, 0, &t0);
      int n0; double *a0 = to_audio(&t0, 16000, snr - 4, 0, 0.3, &n0);
      OhfDecodeResult r0;
      decode_audio(h, a0, n0, 16000, 1, &r0);
      g_free(a0); ohf_tx_free(&t0);
      if (r0.payloadOk) { firstOk = true; free(r0.payload); continue; }
      if (!r0.headerOk) continue;
      check("harq rv0 asks for rv1", r0.nextRvNeeded == 1, "next %d", r0.nextRvNeeded);
      ohf_tx_burst(big, 200, "G4", "OK1HRA", 900 + att, 1, &t1);
      int n1; double *a1 = to_audio(&t1, 16000, snr, 0, 0.3, &n1);
      OhfDecodeResult r1;
      decode_audio(h, a1, n1, 16000, 1, &r1);
      comb = true; combOk = r1.payloadOk && r1.harqCombined && r1.payload_n == 200 && !memcmp(r1.payload, big, 200);
      free(r1.payload); g_free(a1); ohf_tx_free(&t1);
    }
    check("harq rv0+rv1 combined decode", comb && combOk, "comb %d first ok %d", comb, firstOk);
    ohf_harqrx_free(h);
  }
  ohf_harqrx_free(rx);
  g_strfreev(lines); g_free(txt); g_free(path);
}

/* ── 2b. upstream's own RX fixtures (v0.5: native/test_vectors/rx_fixtures,
 * Python's transmitter → its receiver; golden_parity.rs's checks and
 * tolerances, golden_l1_l2_v2.json's rx_fixtures) ───────────────────── */
static OhfCx read_cf32(OhfArena *a, const char *dir, const char *name) {
  char *p = g_build_filename(dir, "rx", name, NULL);
  gchar *raw = NULL;
  gsize len = 0;
  OhfCx x = { NULL, NULL, 0 };
  if (g_file_get_contents(p, &raw, &len, NULL) && len % 8 == 0) {
    x = ohf_cx(a, (int)(len / 8));
    for (int i = 0; i < x.n; i++) {
      float f[2];
      memcpy(f, raw + 8 * (size_t)i, 8);
      x.re[i] = f[0]; x.im[i] = f[1];
    }
  }
  g_free(raw);
  g_free(p);
  return x;
}
static bool rx_cf32(OhfHarqRx *h, const char *dir, const char *name, int mode, double now, OhfDecodeResult *r) {
  OhfArena *a = ohf_arena_new();
  OhfCx x = read_cf32(a, dir, name);
  memset(r, 0, sizeof *r);
  if (!x.n) { check(name, false, "no %s", name); ohf_arena_free(a); return false; }
  OhfDecodeOpts o = { mode, OHF_CARRIER_HZ, 250, 0, now };
  ohf_harqrx_decode(h, x, &o, r);
  ohf_arena_free(a);
  return true;
}
static bool pay_is(const OhfDecodeResult *r, const char *hx) {
  char *h = r->payloadOk ? hex(r->payload, r->payload_n) : g_strdup("");
  bool ok = !strcmp(h, hx);
  g_free(h);
  return ok;
}
static void upstream_rx(const char *dir) {
  static const char *CQ = "4351204351204445204e543753204f50454e2d48462d32383030204c3120563220474f4c44454e20564543544f52203733";
  OhfDecodeResult r;
  OhfHarqRx *h = ohf_harqrx_new(3);
  if (rx_cf32(h, dir, "g4_hostile.cf32", 1, 0, &r))      /* CFO +87.5 Hz, SRO +55 ppm, 2 paths, 18 dB */
    check("rx g4_hostile", r.payloadOk && r.header.gearIdx == ohf_gear_index("G4") && !strcmp(r.header.callsign, "NT7S-7") &&
          r.header.seqNum == 1234 && pay_is(&r, CQ) && fabs(r.totalCfoHz - 87.51709873599174) < 0.25 &&
          fabs(r.sroPpm - 58.040857842378756) < 1.0 && fabs(r.snrDb - 14.556037443238036) < 0.5,
          "pay %d cfo %.3f sro %.2f snr %.2f", r.payloadOk, r.totalCfoHz, r.sroPpm, r.snrDb);
  free(r.payload);
  ohf_harqrx_free(h);
  h = ohf_harqrx_new(3);
  if (rx_cf32(h, dir, "g7_hum120.cf32", 1, 0, &r))       /* 128-APSK with 120 Hz PSU hum */
    check("rx g7_hum120", r.payloadOk && pay_is(&r, CQ) && fabs(r.humHz - 60.0) < 0.1 && fabs(r.humGainDb - 4.974921410572021) < 0.5,
          "pay %d hum %.3f Hz %.2f dB", r.payloadOk, r.humHz, r.humGainDb);
  free(r.payload);
  ohf_harqrx_free(h);
  h = ohf_harqrx_new(3);
  if (rx_cf32(h, dir, "beacon_wide.cf32", 1, 0, &r))
    check("rx beacon_wide", r.payloadOk && r.header.isBeacon && !strcmp(r.header.callsign, "VP2E/W1AB/P") &&
          !strcmp(r.header.grid, "FK88") && r.header.pwrDbm == 37 && r.header.caps == 5 && r.header.beaconSeq == 7,
          "hdr %d %s %s", r.headerOk, r.header.callsign, r.header.grid);
  free(r.payload);
  ohf_harqrx_free(h);
  h = ohf_harqrx_new(3);                                  /* RV0 fails at 8 dB, RV0 + RV1 repairs */
  if (rx_cf32(h, dir, "g4_harq_rv0.cf32", 1, 0, &r)) {
    check("rx g4_harq rv0 alone fails", r.detected && r.headerOk && !r.payloadOk && r.nextRvNeeded == 1,
          "hdr %d pay %d next %d", r.headerOk, r.payloadOk, r.nextRvNeeded);
    free(r.payload);
    if (rx_cf32(h, dir, "g4_harq_rv1.cf32", 1, 1, &r))
      check("rx g4_harq rv0+rv1", r.payloadOk && r.harqCombined &&
            pay_is(&r, "545950452d49492049522d4841525120474f4c44454e205245504149522054455354204e543753203733"),
            "pay %d comb %d", r.payloadOk, r.harqCombined);
    free(r.payload);
  }
  ohf_harqrx_free(h);
  h = ohf_harqrx_new(3);
  if (rx_cf32(h, dir, "n3_narrow.cf32", 0, 0, &r))       /* N3, 400 Bd 16-APSK, found by Auto */
    check("rx n3_narrow", r.payloadOk && r.header.gearIdx == ohf_gear_index("N3") && r.header.narrow &&
          !strcmp(r.header.callsign, "NT7S-2") && r.header.seqNum == 321 && pay_is(&r, "504f5441204445204e54375320434e3835") &&
          fabs(r.totalCfoHz - 22.497766305900324) < 0.25 && fabs(r.snrDb - 16.95470040604142) < 0.5,
          "pay %d cfo %.3f snr %.2f", r.payloadOk, r.totalCfoHz, r.snrDb);
  free(r.payload);
  ohf_harqrx_free(h);
  h = ohf_harqrx_new(3);                                  /* header Chase combining at −5 dB */
  if (rx_cf32(h, dir, "chase_hdr_1.cf32", 1, 1, &r))
    check("rx chase retry 1 alone fails", r.detected && !r.headerOk, "hdr %d", r.headerOk);
  ohf_harqrx_free(h);
  h = ohf_harqrx_new(3);
  if (rx_cf32(h, dir, "chase_hdr_0.cf32", 1, 0, &r)) {
    check("rx chase retry 0 alone fails", r.detected && !r.headerOk, "hdr %d", r.headerOk);
    if (rx_cf32(h, dir, "chase_hdr_1.cf32", 1, 1, &r))
      check("rx chase 0+1 combined", r.headerOk && r.header.isBeacon && !strcmp(r.header.callsign, "NT7S") &&
            !strcmp(r.header.grid, "CN85kc") && r.header.pwrDbm == 40 && r.header.caps == 66 && r.header.beaconSeq == 88,
            "hdr %d %s %s", r.headerOk, r.header.callsign, r.header.grid);
  }
  ohf_harqrx_free(h);
}

/* ── 2b. v0.5.3's narrow UW estimate (57656a8; upstream's own test,
 * bench/tests/test_wave3_l1_v2.py / equalizer.rs): a 16-symbol UW + 24 BPSK
 * symbols a block through a fixed CIR + AWGN — the SNR without the LS
 * noise's bias, the empty taps shrunk, two real paths kept ──────────── */
static OhfCx narrow_stream(int nBlocks, const int *lag, const double *hr, const double *hi, int nt, double snrDb) {
  const int nData = 24, nUw = 16, n = nUw + nBlocks * (nData + nUw);
  OhfCx uw = ohf_zadoff_chu(nUw, OHF_ZC_ROOT);
  double *tr = g_new0(double, n), *ti = g_new0(double, n);
  int p = 0;
  for (int i = 0; i < nUw; i++, p++) { tr[p] = uw.re[i]; ti[p] = uw.im[i]; }
  for (int b = 0; b < nBlocks; b++) {
    for (int i = 0; i < nData; i++, p++) tr[p] = rnd() < 0.5 ? -1.0 : 1.0;
    for (int i = 0; i < nUw; i++, p++) { tr[p] = uw.re[i]; ti[p] = uw.im[i]; }
  }
  OhfCx rx = { g_new0(double, n), g_new0(double, n), n };
  double pw = 0;
  for (int j = 0; j < nt; j++) {
    pw += hr[j] * hr[j] + hi[j] * hi[j];
    for (int i = lag[j]; i < n; i++) {
      rx.re[i] += hr[j] * tr[i - lag[j]] - hi[j] * ti[i - lag[j]];
      rx.im[i] += hr[j] * ti[i - lag[j]] + hi[j] * tr[i - lag[j]];
    }
  }
  const double sd = sqrt(pw / pow(10, snrDb / 10) / 2);
  for (int i = 0; i < n; i++) { rx.re[i] += sd * gauss(); rx.im[i] += sd * gauss(); }
  g_free(tr);
  g_free(ti);
  return rx;
}
static void narrow_uw_debias(void) {
  const int nBlocks = 24, nData = 24, nUw = 16, lPre = 2, lPost = 3, nTaps = lPre + lPost + 1;
  double *pw = g_new(double, (nBlocks + 1) * nTaps);
  /* 1. flat AWGN +2 dB, 16 streams */
  double snrSum = 0, mainP = 0, sideP = 0;
  for (int s = 0; s < 16; s++) {
    const int lag[] = { 0 };
    const double hr[] = { 1 }, hi[] = { 0 };
    OhfCx rx = narrow_stream(nBlocks, lag, hr, hi, 1, 2.0);
    snrSum += ohf_uw_cir_probe(rx, nBlocks, nData, nUw, lPre, lPost, pw);
    for (int k = 0; k <= nBlocks; k++)
      for (int t = 0; t < nTaps; t++) { if (t == lPre) mainP += pw[k * nTaps + t]; else sideP += pw[k * nTaps + t]; }
    g_free(rx.re);
    g_free(rx.im);
  }
  const double mean = snrSum / 16, sideRel = sideP / (nTaps - 1) / fmax(mainP, 1e-12);
  check("narrow UW: +2 dB AWGN's SNR unbiased (±1 dB)", fabs(mean - 2.0) < 1.0, "%.2f dB", mean);
  check("narrow UW: the empty taps shrunk (< 3 % of the main one)", sideRel < 0.03, "%.4f", sideRel);
  /* 2. two equal paths (lag 0 and +2) at +10 dB: both kept, the rest shrunk */
  {
    const int lag[] = { 0, 2 };
    const double hr[] = { M_SQRT1_2, 0 }, hi[] = { 0, M_SQRT1_2 };
    OhfCx rx = narrow_stream(nBlocks, lag, hr, hi, 2, 10.0);
    ohf_uw_cir_probe(rx, nBlocks, nData, nUw, lPre, lPost, pw);
    double avg[6] = { 0 };
    for (int k = 0; k <= nBlocks; k++) for (int t = 0; t < nTaps; t++) avg[t] += pw[k * nTaps + t] / (nBlocks + 1);
    check("narrow UW: two paths kept, the other four taps shrunk",
          avg[2] > 0.35 && avg[4] > 0.35 && avg[0] < 0.02 && avg[1] < 0.02 && avg[3] < 0.02 && avg[5] < 0.02,
          "%.3f %.3f %.3f %.3f %.3f %.3f", avg[0], avg[1], avg[2], avg[3], avg[4], avg[5]);
    g_free(rx.re);
    g_free(rx.im);
  }
  g_free(pw);
}

/* ── 2c. v0.5's receiver: a header that does not add up, a CW carrier ──── */
static void v05_receiver(void) {
  static const char *msg = "OHF v0.5: CQ CQ DE OK1HRA OK1HRA JO60 K";
  /* a CRC-valid header claiming 400 bytes over a 40-byte burst's blocks:
   * refused as a header, never read past the LLRs (an ASan build would say) */
  {
    OhfTxBurst tx;
    bool made = ohf_tx_burst_claim((const uint8_t *)msg, strlen(msg), "G4", "OK1HRA", 77, 0, 400, &tx);
    OhfHarqRx *h = ohf_harqrx_new(3);
    OhfDecodeResult r = { 0 };
    if (made) {
      int n; double *audio = to_audio(&tx, 16000, 25, 0, 0.3, &n);
      decode_audio(h, audio, n, 16000, 1, &r);
      g_free(audio);
    }
    check("inconsistent header refused", made && r.detected && !r.headerOk && !r.payloadOk, "det %d hdr %d pay %d",
          r.detected, r.headerOk, r.payloadOk);
    free(r.payload);
    ohf_harqrx_free(h);
    ohf_tx_free(&tx);
  }
  /* a steady carrier 400 Hz off the burst's (a CW station in the passband):
   * the notcher takes it out, the payload decodes */
  {
    const double cwDb = g_getenv("OHF_CW_DB") ? atof(g_getenv("OHF_CW_DB")) : 6.0;   /* over the burst's power */
    OhfTxBurst tx;
    ohf_tx_burst((const uint8_t *)msg, strlen(msg), "G4", "OK1HRA", 78, 0, &tx);
    int n; double *audio = to_audio(&tx, 16000, 22, 0, 0.3, &n);
    double w = 2 * M_PI * (OHF_CARRIER_HZ + 400) / 16000, amp = sqrt(2 * 0.5 * pow(10, cwDb / 10));
    for (int i = 0; i < n; i++) audio[i] += amp * cos(w * i + 0.3);
    OhfHarqRx *h = ohf_harqrx_new(3);
    OhfDecodeResult r;
    decode_audio(h, audio, n, 16000, 1, &r);
    check("cw carrier notched", r.payloadOk && r.notches >= 1 && r.payload_n == strlen(msg) && !memcmp(r.payload, msg, r.payload_n),
          "hdr %d pay %d notches %d snr %.1f", r.headerOk, r.payloadOk, r.notches, r.snrDb);
    free(r.payload);
    ohf_harqrx_free(h);
    g_free(audio);
    ohf_tx_free(&tx);
  }
}

/* ── 2c'. v0.6.1's wide preamble CIR (upstream modem.rs sharp_2400hz_ssb_filter_g4_decodes_via_preamble_cir,
 * issue #113): HB9AK-13's ~2.4 kHz SSB filter rings past the UW's 15 taps — a −9.4 dB EVM wall even
 * noiseless under the UW FDE; the preamble's 25-tap CIR + g_k equalizes it (RV0, a CW notch, HARQ) ── */
static const struct { int lag; double mag, deg; } HB9AK[] = {
  { -3, 0.00026, -9.6 }, { -2, 0.00073, -69.9 }, { -1, 0.00318, -69.3 }, { 0, 0.00673, -81.6 }, { 1, 0.00089, -67.0 },
  { 2, 0.00334, 91.1 }, { 3, 0.00284, -85.2 }, { 4, 0.00138, 95.5 }, { 5, 0.00025, -103.2 }, { 6, 0.00039, -125.2 },
  { 7, 0.00086, 72.1 }, { 8, 0.00104, -86.1 }, { 9, 0.00077, 93.4 }, { 10, 0.00091, -99.0 }, { 11, 0.00090, 87.1 },
  { 12, 0.00061, -84.3 }, { 13, 0.00054, 106.3 }, { 14, 0.00061, -58.3 }, { 15, 0.00078, 113.6 } };
static OhfCx hb9ak(OhfArena *a, const OhfTxBurst *tx) {
  const int sps = ohf_mode_geom(false).sps, nt = (int)G_N_ELEMENTS(HB9AK);
  double nrm = 0;
  for (int t = 0; t < nt; t++) nrm += HB9AK[t].mag * HB9AK[t].mag;
  nrm = 1 / sqrt(nrm);
  OhfCx y = ohf_cx(a, tx->n + 16 * sps);
  for (int n = 0; n < y.n; n++)
    for (int t = 0; t < nt; t++) {
      int src = n - HB9AK[t].lag * sps;
      if (src < 0 || src >= tx->n) continue;
      double m = HB9AK[t].mag * nrm, ph = HB9AK[t].deg * M_PI / 180, cr = m * cos(ph), ci = m * sin(ph);
      y.re[n] += cr * tx->re[src] - ci * tx->im[src]; y.im[n] += cr * tx->im[src] + ci * tx->re[src];
    }
  return y;
}
/* modem.rs's channel(): 2400 zeros each side, AWGN at snr in the symbol rate's band, a tone at f Hz × amp √P */
static OhfCx test_channel(OhfArena *a, OhfCx x, double snrDb, double toneHz, double toneAmp) {
  OhfCx r = ohf_cx(a, x.n + 4800);
  double p = 0;
  for (int i = 0; i < x.n; i++) { r.re[2400 + i] = x.re[i]; r.im[2400 + i] = x.im[i]; p += x.re[i] * x.re[i] + x.im[i] * x.im[i]; }
  p /= x.n;
  if (!isnan(snrDb)) {
    double sd = sqrt(p * (OHF_FS_BB / 2400.0) / pow(10, snrDb / 10) / 2);
    for (int i = 0; i < r.n; i++) { r.re[i] += gauss() * sd; r.im[i] += gauss() * sd; }
  }
  if (toneAmp > 0)
    for (int i = 0; i < r.n; i++) {
      double ph = 2 * M_PI * toneHz * i / OHF_FS_BB, am = toneAmp * sqrt(p);
      r.re[i] += am * cos(ph); r.im[i] += am * sin(ph);
    }
  return r;
}
static void sharp_ssb_filter(void) {
  uint8_t pay[1200];
  for (int i = 0; i < 1200; i++) pay[i] = (uint8_t)(rnd() * 256);
  static const struct { const char *what; double snr, toneHz, toneAmp, evmMax; } C[] = {
    { "noiseless, EVM < -25 dB", NAN, 0, 0, -25 }, { "+16 dB", 16, 0, 0, 0 }, { "+6 dB CW carrier at +500 Hz, notched", NAN, 500, 2, 0 } };
  for (size_t c = 0; c < G_N_ELEMENTS(C); c++) {
    OhfArena *a = ohf_arena_new();
    OhfTxBurst tx;
    ohf_tx_burst(pay, sizeof pay, "G4", "HB9AK-13", 58409, 0, &tx);
    OhfCx rx = test_channel(a, hb9ak(a, &tx), C[c].snr, C[c].toneHz, C[c].toneAmp);
    OhfHarqRx *h = ohf_harqrx_new(3);
    OhfDecodeOpts o = { 1, OHF_CARRIER_HZ, 250, 0, 0 };
    OhfDecodeResult r;
    ohf_harqrx_decode(h, rx, &o, &r);
    char nm[96];
    snprintf(nm, sizeof nm, "sharp 2.4 kHz SSB filter G4 (PRE25): %s", C[c].what);
    check(nm, r.payloadOk && r.payload_n == sizeof pay && !memcmp(r.payload, pay, sizeof pay) && (C[c].evmMax == 0 || r.evmDb < C[c].evmMax) &&
                (C[c].toneAmp == 0 || r.notches >= 1),
          "hdr %d pay %d evm %.2f notches %d", r.headerOk, r.payloadOk, r.evmDb, r.notches);
    free(r.payload);
    ohf_harqrx_free(h);
    ohf_tx_free(&tx);
    ohf_arena_free(a);
  }
  /* RV0 at +9.5 dB fails its CRC and seeds the buffer, RV1 combines through PRE25 */
  {
    OhfArena *a = ohf_arena_new();
    OhfTxBurst t0, t1;
    ohf_tx_burst(pay, sizeof pay, "G4", "HB9AK-13", 58411, 0, &t0);
    ohf_tx_burst(pay, sizeof pay, "G4", "HB9AK-13", 58411, 1, &t1);
    OhfCx r0x = test_channel(a, hb9ak(a, &t0), 9.5, 0, 0), r1x = test_channel(a, hb9ak(a, &t1), 9.5, 0, 0);
    OhfHarqRx *h = ohf_harqrx_new(3);
    OhfDecodeOpts o = { 1, OHF_CARRIER_HZ, 250, 0, 0 };
    OhfDecodeResult r0, r1;
    ohf_harqrx_decode(h, r0x, &o, &r0);
    ohf_harqrx_decode(h, r1x, &o, &r1);
    check("sharp 2.4 kHz SSB filter G4 (PRE25): RV0 +9.5 dB fails, + RV1 combined decodes",
          r0.headerOk && !r0.payloadOk && r1.payloadOk && r1.harqCombined && r1.payload_n == sizeof pay && !memcmp(r1.payload, pay, sizeof pay),
          "rv0 hdr %d pay %d, rv1 pay %d combined %d evm %.2f", r0.headerOk, r0.payloadOk, r1.payloadOk, r1.harqCombined, r1.evmDb);
    free(r0.payload); free(r1.payload);
    ohf_harqrx_free(h);
    ohf_tx_free(&t0); ohf_tx_free(&t1);
    ohf_arena_free(a);
  }
}

/* ── 2d. v0.6.1's Compact Narrow Short-SACK: the HARQ decoder's fast path (a capture shorter than the
 * 24 header blocks), its fallback after a failed header (a longer one), and the streaming
 * Receiver's early look — a Short-SACK followed 0.68 s later by a data burst on the same slot,
 * as a link answers (link_engine's turnaround), both decoded ─────────────────────────────────── */
static const OhfShortSack SSK[2] = {
  { 0x5150, 73, true, false, 0, 5, 0, 13, true, true, 13.5, -16.5 },      /* fast QPSK, rec N2H */
  { 0xBEEF, 421, false, true, 1, 6, 0x2D, 11, true, true, 2.5, -4.0 },    /* robust π/2-BPSK, rec N0 */
};
static bool ss_same(const OhfShortSack *a, const OhfShortSack *b) {
  return a->session == b->session && a->ackSeq == b->ackSeq && a->ok == b->ok && a->robust == b->robust && a->nextRv == b->nextRv &&
         a->subCount == b->subCount && a->ackBitmap == b->ackBitmap && a->recGear == b->recGear;
}
static void short_sack(void) {
  for (int k = 0; k < 2; k++) {
    const double snr = k ? -2.0 : 1.0;            /* in 2.5 kHz: +7 dB in the burst's own 500 Hz */
    for (int longCap = 0; longCap < 2; longCap++) {
      OhfTxBurst tx;
      ohf_tx_short_sack(&SSK[k], &tx);
      int n; double *audio = to_audio(&tx, 16000, snr, k ? -4.0 : 6.0, longCap ? 3.5 : 0.3, &n);
      OhfHarqRx *h = ohf_harqrx_new(3);
      OhfDecodeResult r;
      decode_audio(h, audio, n, 16000, longCap ? 0 : 2, &r);
      char nm[80];
      snprintf(nm, sizeof nm, "short-SACK %s, %s", k ? "robust" : "fast", longCap ? "a long capture (after the header failed), auto" : "a short capture");
      check(nm, r.shortSack && r.headerOk && r.payloadOk && ss_same(&r.ss, &SSK[k]) && r.header.seqNum == SSK[k].ackSeq &&
                r.header.payloadLen == OHF_SSACK_BYTES && r.payload_n == 0,
            "det %d hdr %d ss %d seq %u snr %.1f", r.detected, r.headerOk, r.shortSack, r.ss.ackSeq, r.snrDb);
      free(r.payload);
      ohf_harqrx_free(h);
      g_free(audio);
      ohf_tx_free(&tx);
    }
  }
  /* the stream: a Short-SACK, 0.68 s, a data burst — twice, on two slots */
  static const struct { int ss; double carrier; const char *gear; double ssSnr, dSnr; } SC[2] = {
    { 0, 1150, "N2H", 8, 17 }, { 1, 1700, "N1", 5, 10 } };
  GArray *s = g_array_new(FALSE, FALSE, sizeof(float));
  const double noiseSd = 0.01;
  char payload[2][64];
  for (int c = 0; c < 2; c++) {
    for (int i = 0; i < (int)(1.6 * FS12); i++) { float v = (float)(noiseSd * gauss()); g_array_append_val(s, v); }
    snprintf(payload[c], sizeof payload[c], "after the short-SACK %d: %s", c, SC[c].gear);
    for (int part = 0; part < 2; part++) {
      OhfTxBurst tx;
      if (part == 0) ohf_tx_short_sack(&SSK[SC[c].ss], &tx);
      else ohf_tx_burst((const uint8_t *)payload[c], strlen(payload[c]), SC[c].gear, "OK1HRA-5", 500 + c, 0, &tx);
      size_t n;
      float *au = ohf_tx_audio(&tx, FS12, SC[c].carrier + 2.0, -1.5, &n);
      double p = 0; for (size_t i = 0; i < n; i++) p += (double)au[i] * au[i];
      p /= n;
      double nP = noiseSd * noiseSd * 500 / (FS12 / 2), g = sqrt(nP * pow(10, (part ? SC[c].dSnr : SC[c].ssSnr) / 10) / p);
      for (size_t i = 0; i < n; i++) { float v = (float)(au[i] * g + noiseSd * gauss()); g_array_append_val(s, v); }
      free(au);
      ohf_tx_free(&tx);
      if (part == 0)
        for (int i = 0; i < (int)(0.68 * FS12); i++) { float v = (float)(noiseSd * gauss()); g_array_append_val(s, v); }
    }
  }
  for (int i = 0; i < (int)(3 * FS12); i++) { float v = (float)(noiseSd * gauss()); g_array_append_val(s, v); }
  OhfRxConfig cfg;
  ohf_rx_config_default(&cfg);
  cfg.fs_audio = FS12;
  OhfRx *rx = ohf_rx_new(&cfg);
  bool gotSs[2] = { false, false }, gotD[2] = { false, false };
  const float *x = (const float *)s->data;
  for (size_t i = 0; i < s->len; i += 1200) {
    OhfBurst *b;
    size_t nb = ohf_rx_push(rx, x + i, MIN((size_t)1200, s->len - i), &b);
    for (size_t q = 0; q < nb; q++) {
      if (g_getenv("OHF_VERBOSE"))
        printf("ss-stream t %.2f @%.0f hdr %d pay %d %s %s seq %u ss %d snr %.1f\n", b[q].t, b[q].carrier_hz, b[q].header_ok,
               b[q].payload_ok, b[q].header.gear, b[q].header.callsign, b[q].header.seq, b[q].short_sack, b[q].snr_db);
      for (int c = 0; c < 2; c++) {
        if (fabs(b[q].carrier_hz - SC[c].carrier) > 1 || !b[q].header_ok) continue;
        const OhfShortSack *w = &SSK[SC[c].ss];
        if (b[q].short_sack && !strcmp(b[q].header.gear, "SS") && b[q].header.seq == w->ackSeq && b[q].ss_session == w->session &&
            b[q].ss_robust == w->robust && b[q].ss_ok == w->ok && b[q].ss_bitmap == w->ackBitmap && b[q].ss_rec_gear == w->recGear)
          gotSs[c] = true;
        if (!b[q].short_sack && b[q].payload_ok && !strcmp(b[q].header.gear, SC[c].gear) && b[q].payload_n == strlen(payload[c]) &&
            !memcmp(b[q].payload, payload[c], b[q].payload_n))
          gotD[c] = true;
      }
    }
    ohf_bursts_free(b, nb);
  }
  for (int c = 0; c < 2; c++) {
    char nm[96];
    snprintf(nm, sizeof nm, "stream12k short-SACK %s @%.0f Hz, then %s 0.68 s later", SC[c].ss ? "robust" : "fast", SC[c].carrier, SC[c].gear);
    check(nm, gotSs[c] && gotD[c], "short-SACK %d data %d", gotSs[c], gotD[c]);
  }
  ohf_rx_free(rx);
  g_array_free(s, TRUE);
}

/* ── 3. the streaming Receiver at 12 kHz ────────────────────────────────── */
typedef struct { const char *gear; double carrier, snr, cfo; bool beacon; } StreamCase;
static const StreamCase SCASES[] = {
  { "G0", 600, 3, 4.0, false },  { "G1", 1500, 6, -6.5, false }, { "G2", 1500, 12, 3.0, false },
  { "G3", 1500, 16, 5.5, false }, { "G4", 1500, 20, -2.0, false }, { "G5", 1500, 24, 7.0, false },
  { "G6", 1500, 29, -4.5, false }, { "G7", 1500, 33, 2.5, false },
  { "N1", 1150, 9, -3.0, false }, { "N2", 1700, 13, 6.0, false }, { "N3", 2250, 17, -5.0, false },
  { "G0", 1700, 6, 2.0, true },   { "G1", 1500, 8, -3.0, true },
  /* v0.6.1's split-geometry narrow gears */
  { "N0", 600, 6, 3.5, false },   { "N1H", 1150, 13, -2.5, false }, { "N2H", 1700, 17, 4.0, false },
  { "N4", 2250, 21, -3.5, false }, { "N5", 1150, 27, 1.5, false },
  { "G1H", 1500, 9, -4.0, false },   /* v0.7.0 */
};

static void stream12k(const char *emitDir) {
  /* one continuous 12 kHz stream: noise, then each case's burst with 1.3–2.1 s of
   * noise between (a random length, so the symbol grid lands anywhere) */
  GArray *s = g_array_new(FALSE, FALSE, sizeof(float));
  double noiseSd = 0.01;               /* the floor; each burst's SNR in 2.5 kHz over it */
  int nCases = (int)G_N_ELEMENTS(SCASES);
  char payload[64];
  for (int c = 0; c < nCases; c++) {
    int gap = (int)((1.3 + 0.8 * rnd()) * FS12);
    for (int i = 0; i < gap; i++) { float v = (float)(noiseSd * gauss()); g_array_append_val(s, v); }
    OhfTxBurst tx;
    bool ok;
    if (SCASES[c].beacon) ok = ohf_tx_beacon(SCASES[c].gear[1] == '0', "OK1HRA/P", "JO60wa", 30 + c, 0x81, c, &tx);
    else {
      snprintf(payload, sizeof payload, "OHF stream case %02d %s at %.0f Hz", c, SCASES[c].gear, SCASES[c].carrier);
      ok = ohf_tx_burst((const uint8_t *)payload, strlen(payload), SCASES[c].gear, "OK1HRA-3", 100 + c, 0, &tx);
    }
    if (!ok) { check("stream tx", false, "case %d", c); continue; }
    size_t n;
    float *au = ohf_tx_audio(&tx, FS12, SCASES[c].carrier + SCASES[c].cfo, -1.5, &n);
    /* scale to the SNR: noise power in 2.5 kHz = sd² · 2500 / (fs/2) */
    double p = 0; for (size_t i = 0; i < n; i++) p += (double)au[i] * au[i];
    p /= n;
    bool nar = OHF_GEARS[ohf_gear_index(SCASES[c].gear)].narrow;
    double bw = nar ? 500 : 2500;      /* narrow: its SNR in its own 500 Hz */
    double nP = noiseSd * noiseSd * bw / (FS12 / 2), want = nP * pow(10, SCASES[c].snr / 10), g = sqrt(want / p);
    for (size_t i = 0; i < n; i++) { float v = (float)(au[i] * g + noiseSd * gauss()); g_array_append_val(s, v); }
    free(au);
    ohf_tx_free(&tx);
  }
  for (int i = 0; i < (int)(3 * FS12); i++) { float v = (float)(noiseSd * gauss()); g_array_append_val(s, v); }

  OhfRxConfig cfg;
  ohf_rx_config_default(&cfg);
  cfg.fs_audio = FS12;
  OhfRx *rx = ohf_rx_new(&cfg);
  bool *got = g_new0(bool, nCases);
  FILE *res = NULL;
  if (emitDir) {
    char *p = g_build_filename(emitDir, "stream-12k.f32", NULL);
    g_file_set_contents(p, (const char *)s->data, (gssize)(s->len * sizeof(float)), NULL);
    g_free(p);
    p = g_build_filename(emitDir, "c-decodes.txt", NULL);
    res = fopen(p, "w");
    g_free(p);
  }
  const float *x = (const float *)s->data;
  size_t chunk = 1200;                 /* 100 ms, as digi_rx's stream blocks */
  double t0 = (double)clock() / CLOCKS_PER_SEC;
  for (size_t i = 0; i < s->len; i += chunk) {
    OhfBurst *b;
    size_t nb = ohf_rx_push(rx, x + i, MIN(chunk, s->len - i), &b);
    for (size_t k = 0; k < nb; k++) {
      if (g_getenv("OHF_VERBOSE"))
        printf("burst t %.2f %s@%.0f det %d hdr %d pay %d %s %s seq %u snr %.1f evm %.1f cfo %.2f\n", b[k].t, b[k].narrow ? "n" : "w",
               b[k].carrier_hz, b[k].detected, b[k].header_ok, b[k].payload_ok, b[k].header.gear, b[k].header.callsign,
               b[k].header.seq, b[k].snr_db, b[k].evm_db, b[k].cfo_hz);
      if (res && b[k].header_ok) {
        char *ph = b[k].payload_ok ? hex(b[k].payload, b[k].payload_n) : g_strdup("-");
        fprintf(res, "%s %s %u %d %.0f %d %s %.3f %s %d %u\n", b[k].header.gear, b[k].header.callsign, b[k].header.seq,
                b[k].payload_ok, b[k].carrier_hz, b[k].header.is_beacon, b[k].header.is_beacon ? b[k].header.grid : "-",
                b[k].snr_db, ph, b[k].header.pwr_dbm, b[k].header.caps);
        g_free(ph);
      }
      if (!b[k].payload_ok || !b[k].header_ok) continue;
      for (int c = 0; c < nCases; c++) {
        if (got[c] || strcmp(SCASES[c].gear, b[k].header.gear) || fabs(SCASES[c].carrier - b[k].carrier_hz) > 1) continue;
        if (SCASES[c].beacon) {
          if (b[k].header.is_beacon && b[k].header.seq == (unsigned)c && !strcmp(b[k].header.grid, "JO60wa") &&
              b[k].header.caps == 0x81 && b[k].header.pwr_dbm == 30 + c && !strcmp(b[k].header.callsign, "OK1HRA/P")) got[c] = true;
        } else {
          snprintf(payload, sizeof payload, "OHF stream case %02d %s at %.0f Hz", c, SCASES[c].gear, SCASES[c].carrier);
          if (!b[k].header.is_beacon && b[k].header.seq == (unsigned)(100 + c) && b[k].payload_n == strlen(payload) &&
              !memcmp(b[k].payload, payload, b[k].payload_n) && !strcmp(b[k].header.callsign, "OK1HRA-3")) got[c] = true;
        }
      }
    }
    ohf_bursts_free(b, nb);
  }
  double cpu = (double)clock() / CLOCKS_PER_SEC - t0;
  if (res) fclose(res);
  for (int c = 0; c < nCases; c++) {
    char nm[64];
    snprintf(nm, sizeof nm, "stream12k %s%s @%.0f Hz %.0f dB", SCASES[c].beacon ? "beacon " : "", SCASES[c].gear, SCASES[c].carrier, SCASES[c].snr);
    check(nm, got[c], "not decoded");
  }
  OhfRxStats st;
  ohf_rx_stats(rx, &st);
  printf("stream12k: %.1f s of audio, %llu bursts framed, %llu headers, %llu payloads, CPU %.2f s\n",
         s->len / FS12, (unsigned long long)st.bursts, (unsigned long long)st.headers, (unsigned long long)st.payloads, cpu);
  ohf_rx_free(rx);
  g_free(got);
  g_array_free(s, TRUE);
}

/* ── the CPU bench: noise only at 12 kHz, wide + 4 slots ───────────────── */
static void bench(double secs) {
  OhfRxConfig cfg;
  ohf_rx_config_default(&cfg);
  cfg.fs_audio = FS12;
  OhfRx *rx = ohf_rx_new(&cfg);
  size_t n = (size_t)(secs * FS12), chunk = 1200;
  float *x = g_new(float, chunk);
  clock_t t0 = clock();
  size_t bursts = 0;
  for (size_t i = 0; i < n; i += chunk) {
    for (size_t k = 0; k < chunk; k++) x[k] = (float)(0.01 * gauss());
    OhfBurst *b;
    size_t nb = ohf_rx_push(rx, x, chunk, &b);
    bursts += nb;
    ohf_bursts_free(b, nb);
  }
  double cpu = (double)(clock() - t0) / CLOCKS_PER_SEC;
  printf("bench: %.0f s of noise at 12 kHz (wide + 4 slots): CPU %.2f s = %.2f %% of a core, %zu false bursts framed\n",
         secs, cpu, 100 * cpu / secs, bursts);
  g_free(x);
  ohf_rx_free(rx);
}

int main(int argc, char **argv) {
  if (argc >= 3 && !strcmp(argv[1], "--bench")) { bench(atof(argv[2])); return 0; }
  if (argc < 2) { fprintf(stderr, "usage: %s TESTDIR [--emit OUTDIR] | --bench SECONDS\n", argv[0]); return 2; }
  const char *emit = (argc >= 4 && !strcmp(argv[2], "--emit")) ? argv[3] : NULL;
  double t0 = g_get_monotonic_time();
  if (!g_getenv("OHF_ONLY_STREAM")) { vectors(argv[1]); upstream_rx(argv[1]); narrow_uw_debias(); v05_receiver(); sharp_ssb_filter(); short_sack(); }
  stream12k(emit);
  printf("%d/%d checks passed (%.1f s)\n", pass, pass + fail, (g_get_monotonic_time() - t0) / 1e6);
  return fail ? 1 : 0;
}
