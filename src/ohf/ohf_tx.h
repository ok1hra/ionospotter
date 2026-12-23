/* ohf_tx.h — the open-hf-2800 transmitter (PHY) in C: a payload burst or a
 * micro-beacon to complex 19.2 kHz baseband, and that to real USB audio at
 * any rate. A port of WIFILT data/ohf-phy.js (HARQPhyModem.encode_harq_burst,
 * BenchModem.encode_beacon, audio_io.baseband_to_usb_audio) at upstream
 * 5ae4fb7. IonoSpotter never transmits: this is for the gates and for
 * synthesising traffic.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  double  *re, *im;                     /* baseband at 19.2 kHz, unit RMS        */
  int      n;
  uint8_t  header[18];                  /* the packed burst header               */
  int      n_payload_blocks;
  int      n_cw;
  double   duration_sec;
} OhfTxBurst;

/* FALSE: an unknown gear, a callsign longer than 11, more than 255 blocks. */
bool ohf_tx_burst(const uint8_t *payload, size_t n, const char *gear, const char *callsign,
                  unsigned seq, int rv, OhfTxBurst *out);
/* The gates' liar: a burst of payload whose CRC-valid header claims claim_len
 * bytes (its block count stays the payload's) — what header_is_consistent
 * refuses. */
bool ohf_tx_burst_claim(const uint8_t *payload, size_t n, const char *gear, const char *callsign,
                        unsigned seq, int rv, size_t claim_len, OhfTxBurst *out);
bool ohf_tx_beacon(bool narrow, const char *callsign, const char *grid, int pwr_dbm,
                   unsigned caps, unsigned seq, OhfTxBurst *out);
/* a Compact Narrow Short-SACK (v0.6.1; ohf_core.h) — the gates' transmitter */
struct OhfShortSack;
bool ohf_tx_short_sack(const struct OhfShortSack *ss, OhfTxBurst *out);
void ohf_tx_free(OhfTxBurst *b);

/* Real USB audio at fs_out (any rate whose ratio to 19200 is rational), the
 * carrier at carrier_hz, peak-normalised to peak_dbfs (-1.5 upstream). The
 * 48 kHz output is upstream's baseband_to_usb_audio. malloc'd, *n samples. */
float *ohf_tx_audio(const OhfTxBurst *b, double fs_out, double carrier_hz, double peak_dbfs, size_t *n);

/* Airtime without building the burst. */
double ohf_tx_burst_seconds(const char *gear, size_t payload_len, int rv);

#ifdef __cplusplus
}
#endif
