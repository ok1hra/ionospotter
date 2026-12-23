/* ohf_demod.h — the open-hf-2800 receiver internals (C port of WIFILT
 * data/ohf-demod.js at upstream 5ae4fb7 + the receiver fixes of v0.5.2-beta.3
 * and v0.5.4-beta.1):
 * preamble acquisition, the HARQ-aware burst decoder, the audio front ends and
 * the streaming burst detectors.
 * Internal to src/ohf (ohf_rx.c and the gates).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#pragma once

#include "ohf_core.h"

typedef struct {
  bool   detected, narrow, segmented;
  double metricZ, thresholdZ, cfoHz, startSample, payloadStart;
} OhfSync;

OhfSync ohf_acquire_preamble(OhfArena *a, OhfCx sig, bool narrow, double maxCfo, double thresholdZ);

/* audio_io.usb_audio_to_baseband (general path): real audio → 19.2 kHz complex */
OhfCx ohf_audio_to_baseband(OhfArena *a, const double *audio, int n, double fsAudio, double carrierHz);
OhfCx ohf_resample_fft_arbitrary(OhfArena *a, OhfCx x, double fsIn, double fsOut);

/* ── the HARQ-aware burst decoder (phy_bridge.HARQPhyModem) ────────────── */
typedef struct OhfHarqRx OhfHarqRx;
OhfHarqRx *ohf_harqrx_new(int turboPasses);
void       ohf_harqrx_free(OhfHarqRx *h);
void       ohf_harqrx_set_turbo(OhfHarqRx *h, int turboPasses);
int        ohf_harqrx_entries(const OhfHarqRx *h);

typedef struct {
  int    mode;                          /* 0 auto, 1 wide, 2 narrow */
  double carrierHz;                     /* for the header-combine key */
  double maxCfoHz;
  double acqWindowSec;                  /* 0 = the whole capture */
  double now;                           /* s, the header combine TTL's clock */
} OhfDecodeOpts;

typedef struct {
  bool     detected, headerOk, payloadOk, harqCombined;
  OhfHdr   header;
  uint8_t *payload;                     /* malloc'd when payloadOk (payload_n bytes) */
  size_t   payload_n;
  int      rv, harqRvCount, nextRvNeeded;
  int      notches;                     /* the payload's narrowband QRM notches (0–2) */
  double   totalCfoHz, sroPpm, snrDb, evmDb, humHz, humGainDb, delaySpreadMs, dopplerCoherence;
  bool     shortSack;                   /* v0.6.1: a Compact Narrow Short-SACK, in ss; header = upstream's
                                           synthetic one (N0 fast / G0 robust, 12 B, seq = ack), no payload */
  OhfShortSack ss;
} OhfDecodeResult;

void ohf_harqrx_decode(OhfHarqRx *h, OhfCx sig, const OhfDecodeOpts *o, OhfDecodeResult *res);

/* The gates' look at _estimate_uw_cirs (v0.5.3's narrow debias test): a
 * UW + data stream of nBlocks blocks → |h|² of each UW's CIR into pw
 * ((nBlocks + 1) × (lPre + lPost + 1)), the SNR (dB) returned. */
double ohf_uw_cir_probe(OhfCx rx, int nBlocks, int nData, int nUw, int lPre, int lPost, double *pw);

/* ── streaming detectors (rig_io.MultiSlotBurstDetector & co.) ────────── */
typedef struct {
  double   *samples;                    /* malloc'd audio, 0.1 s pads included */
  int       n;
  double    fsHz, carrierHz;
  bool      narrow, headerPrecheckOk;
  long long startAbs;                   /* absolute audio sample of samples[0] (may be < 0) */
} OhfPacket;

typedef struct OhfMultiDet OhfMultiDet;
OhfMultiDet *ohf_mdet_new(double fs, double wideHz, const double *slots, int nSlots, bool enableWide,
                          double maxCfo, double scanIntervalSec, double busyOffsetDb);
void ohf_mdet_free(OhfMultiDet *d);
void ohf_mdet_reset(OhfMultiDet *d);
/* push audio; packets appended to *out (realloc'd), returns the new count */
int  ohf_mdet_push(OhfMultiDet *d, const double *c, int n, bool skipIdle, OhfPacket **out, int count);
bool ohf_mdet_active(const OhfMultiDet *d);
bool ohf_mdet_busy(const OhfMultiDet *d);
void ohf_mdet_levels(const OhfMultiDet *d, double *levelDb, double *floorDb, bool *channelBusy);
void ohf_packets_free(OhfPacket *p, int n);
