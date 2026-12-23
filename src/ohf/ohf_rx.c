/* ohf_rx.c — see ohf_rx.h: the Receiver of WIFILT data/ohf-modem.js in C.
 *
 * Audio → multi-slot burst detector (wide at 1500 Hz + the 500 Hz slots) →
 * HARQ-aware burst decoder; every framed burst comes back as one OhfBurst.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#include "ohf_rx.h"
#include "ohf_demod.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const double DEFAULT_SLOTS[4] = { 600, 1150, 1700, 2250 };

struct OhfRx {
  OhfRxConfig cfg;
  OhfMultiDet *det;
  OhfHarqRx   *harq;
  OhfRxStats   st;
};

void ohf_rx_config_default(OhfRxConfig *c) {
  memset(c, 0, sizeof *c);
  c->fs_audio = 16000;
  c->wide = true;
  c->narrow_slots = true;
  c->n_narrow = 4;
  for (int i = 0; i < 4; i++) c->narrow_slots_hz[i] = DEFAULT_SLOTS[i];
  c->wide_carrier_hz = OHF_CARRIER_HZ;
  c->max_cfo_hz = 250;
  c->turbo_passes = 3;
}

OhfRx *ohf_rx_new(const OhfRxConfig *cfg) {
  OhfRx *rx = calloc(1, sizeof(OhfRx));
  if (!rx) abort();
  OhfRxConfig d;
  ohf_rx_config_default(&d);
  rx->cfg = cfg ? *cfg : d;
  OhfRxConfig *c = &rx->cfg;
  if (c->fs_audio <= 0) c->fs_audio = d.fs_audio;
  if (c->wide_carrier_hz <= 0) c->wide_carrier_hz = d.wide_carrier_hz;
  if (c->max_cfo_hz <= 0) c->max_cfo_hz = d.max_cfo_hz;
  if (c->turbo_passes <= 0) c->turbo_passes = d.turbo_passes;
  if (c->n_narrow <= 0) { c->n_narrow = 4; for (int i = 0; i < 4; i++) c->narrow_slots_hz[i] = DEFAULT_SLOTS[i]; }
  if (c->n_narrow > OHF_MAX_NARROW_SLOTS) c->n_narrow = OHF_MAX_NARROW_SLOTS;
  rx->det = ohf_mdet_new(c->fs_audio, c->wide_carrier_hz, c->narrow_slots_hz, c->narrow_slots ? c->n_narrow : 0,
                         c->wide, c->max_cfo_hz, c->narrow_slots ? 0.35 : 0.25, 0);
  rx->harq = ohf_harqrx_new(c->turbo_passes);
  return rx;
}

void ohf_rx_free(OhfRx *rx) {
  if (!rx) return;
  ohf_mdet_free(rx->det);
  ohf_harqrx_free(rx->harq);
  free(rx);
}

static double now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static void decode_packet(OhfRx *rx, const OhfPacket *p, OhfBurst *b) {
  double t0 = now_ms();
  memset(b, 0, sizeof *b);
  rx->st.bursts++;
  OhfArena *a = ohf_arena_new();
  OhfCx bb = ohf_audio_to_baseband(a, p->samples, p->n, p->fsHz, p->carrierHz);
  double tBurst = (double)(p->startAbs + (long long)floor(0.1 * p->fsHz)) / p->fsHz;
  OhfDecodeOpts o = { p->narrow ? 2 : 1, p->carrierHz, rx->cfg.max_cfo_hz, p->narrow ? 1.6 : 0.9, tBurst };
  OhfDecodeResult r;
  ohf_harqrx_decode(rx->harq, bb, &o, &r);
  ohf_arena_free(a);
  if (r.headerOk) rx->st.headers++;
  if (r.payloadOk) rx->st.payloads++;
  b->t = tBurst;
  b->carrier_hz = p->carrierHz;
  b->narrow = p->narrow;
  b->detected = r.detected; b->header_ok = r.headerOk; b->payload_ok = r.payloadOk;
  if (r.shortSack) {
    rx->st.short_sacks++;
    b->short_sack = true; b->ss_ok = r.ss.ok; b->ss_robust = r.ss.robust; b->ss_session = r.ss.session;
    b->ss_next_rv = r.ss.nextRv; b->ss_sub_count = r.ss.subCount; b->ss_bitmap = r.ss.ackBitmap; b->ss_rec_gear = r.ss.recGear;
  }
  if (r.headerOk) {
    const OhfHdr *h = &r.header;
    snprintf(b->header.gear, sizeof b->header.gear, "%s", r.shortSack ? "SS" : OHF_GEARS[h->gearIdx].id);
    b->header.narrow = h->narrow;
    snprintf(b->header.callsign, sizeof b->header.callsign, "%s", h->callsign);
    b->header.seq = h->seqNum;
    b->header.rv = h->rv;
    b->header.payload_len = h->payloadLen;
    b->header.n_payload_blocks = h->nPayloadBlocks;
    b->header.is_beacon = h->isBeacon;
    if (h->isBeacon) {
      snprintf(b->header.grid, sizeof b->header.grid, "%s", h->grid);
      b->header.pwr_dbm = h->pwrDbm;
      b->header.caps = h->caps;
    }
  }
  b->payload = r.payload; b->payload_n = r.payload_n;
  b->rv = r.rv; b->harq_rv_count = r.harqRvCount; b->next_rv_needed = r.nextRvNeeded; b->harq_combined = r.harqCombined;
  b->cfo_hz = r.totalCfoHz; b->snr_db = r.snrDb; b->evm_db = r.evmDb; b->delay_spread_ms = r.delaySpreadMs;
  rx->st.decode_ms += now_ms() - t0;
}

static size_t finish(OhfRx *rx, OhfPacket *pk, int np, OhfBurst **out) {
  *out = NULL;
  if (np <= 0) { free(pk); return 0; }
  OhfBurst *b = calloc(np, sizeof(OhfBurst));
  if (!b) abort();
  for (int i = 0; i < np; i++) decode_packet(rx, &pk[i], &b[i]);
  ohf_packets_free(pk, np);
  *out = b;
  return (size_t)np;
}

size_t ohf_rx_push(OhfRx *rx, const float *x, size_t n, OhfBurst **out) {
  rx->st.samples += n;
  OhfPacket *pk = NULL;
  int np = 0;
  double buf[4096];
  for (size_t i = 0; i < n;) {
    size_t m = n - i < 4096 ? n - i : 4096;
    for (size_t k = 0; k < m; k++) buf[k] = x[i + k];
    np = ohf_mdet_push(rx->det, buf, (int)m, false, &pk, np);
    i += m;
  }
  return finish(rx, pk, np, out);
}

size_t ohf_rx_gap(OhfRx *rx, size_t n, OhfBurst **out) {
  OhfPacket *pk = NULL;
  int np = 0;
  size_t step = (size_t)fmax(1, ohf_jsround(rx->cfg.fs_audio / 50));
  double *z = calloc(step, sizeof(double));
  if (!z) abort();
  for (size_t left = n; left > 0;) {
    size_t m = left < step ? left : step;
    np = ohf_mdet_push(rx->det, z, (int)m, true, &pk, np);
    left -= m;
  }
  free(z);
  return finish(rx, pk, np, out);
}

void ohf_bursts_free(OhfBurst *b, size_t n) {
  if (!b) return;
  for (size_t i = 0; i < n; i++) free(b[i].payload);
  free(b);
}

void ohf_rx_stats(const OhfRx *rx, OhfRxStats *st) { *st = rx->st; }
