/* ohf_rx.h — the open-hf-2800 receiver (PHY) in C.
 *
 * open-hf-2800 (Jason Milldrum NT7S, MIT; https://github.com/NT7S/open-hf-2800)
 * is an HF data modem for a 2.8 kHz SSB channel: single-carrier UW-SC-FDE
 * bursts, APSK, QC-LDPC with Type-II IR-HARQ, gears G0…G7 (G0 500 Hz) and
 * N1…N3 (500 Hz). Its DSP is Python + NumPy upstream (and Rust since v0.5); this
 * is a C port of the receive path at upstream commit 5ae4fb7 with the receiver
 * fixes of v0.5.2-beta.3 (915d574) and v0.5.4-beta.1 (c1f4a3d: the narrow UW
 * estimate debiased; the wire unchanged); v0.6.0-beta.3 (d9922de) changed
 * nothing in it (its SDK's libohf decodes as ours, gate ohf-ref) and added
 * the Deep-SNR beacons, OHFD, in ohf_deep.h; v0.6.1-beta.3 (50a75f4) added the
 * Phase B narrow gears N0 N1H N2H N4 N5 (payload blocks 32/40/48 symbols under
 * the same 24/16 header), the Compact Narrow Short-SACK, coherences from
 * Re(sum), the TV-MMSE boxcar at 0.996, the narrow debias up to 48 symbols,
 * header combining 45 s and the wide preamble's 25-tap CIR fallback;
 * v0.7.1-beta.2 (fe174cd): the wide gear G1H (index 16) and OHFD's new schemas,
 * blanking and SNR — its rework of the burst equaliser is not here
 * (docs/OHF.md "Not ported"). Written from WIFILT's JavaScript port function
 * for function (data/ohf-*.js; the pin: web/ohf/VENDOR.md —
 * bit-compatible, checked against upstream's own vectors), so the two decode
 * alike: the burst detector (wide at 1500 Hz + the four 500 Hz slots),
 * acquisition, UW channel estimate, FDE / Turbo-FDE, header (R=1/4, π/2-BPSK,
 * Chase-combined), payload LDPC with HARQ soft combining across RVs.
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

#define OHF_UPSTREAM_COMMIT "fe174cd9a12f5e241c39877482543a87e2d057dd"   /* v0.7.1-beta.2 */
#define OHF_HEADER_BYTES 18
#define OHF_MAX_NARROW_SLOTS 8

typedef struct {
  double fs_audio;                      /* input rate (Hz), e.g. 12000 or 16000      */
  bool   wide;                          /* decode wide bursts at wide_carrier_hz      */
  bool   narrow_slots;                  /* scan the 500 Hz slots too                  */
  int    n_narrow;                      /* 0 = the default four (600 1150 1700 2250)  */
  double narrow_slots_hz[OHF_MAX_NARROW_SLOTS];
  double wide_carrier_hz;               /* 0 = 1500                                   */
  double max_cfo_hz;                    /* 0 = 250                                    */
  int    turbo_passes;                  /* 0 = 3                                      */
} OhfRxConfig;

void ohf_rx_config_default(OhfRxConfig *cfg);   /* the JS Receiver's DEFAULTS at 16 kHz */

typedef struct {
  char     gear[4];                     /* "G0".."G7", "G1H", "N1".."N3", "N0" "N1H" "N2H" "N4" "N5",
                                         * "SS" = a Short-SACK                           */
  bool     narrow;
  char     callsign[16];                /* the header's sender, "CALL" or "CALL-N"    */
  unsigned seq;                         /* frame seq (beacon: its beacon seq)         */
  int      rv;                          /* redundancy version 0..3                    */
  unsigned payload_len;                 /* bytes                                      */
  int      n_payload_blocks;
  bool     is_beacon;
  char     grid[8];                     /* beacon: "" or 4/6 characters               */
  int      pwr_dbm;                     /* beacon                                     */
  unsigned caps;                        /* beacon: QRP 1, POTA 2, SOTA 4, IGATE 8,
                                         * BBS 16, WINLINK 32, WIDE 64, SPOTTER 128   */
} OhfHeader;

typedef struct {
  double   t;                           /* s from the stream's first sample (the
                                         * detector's packet time)                     */
  double   carrier_hz;                  /* audio Hz of the burst's carrier            */
  bool     narrow;                      /* the detector's mode hint                   */
  bool     detected, header_ok, payload_ok;
  OhfHeader header;                     /* valid when header_ok                       */
  uint8_t *payload;                     /* payload_ok: payload_len bytes (malloc'd)   */
  size_t   payload_n;
  int      rv, harq_rv_count, next_rv_needed;
  bool     harq_combined;
  double   cfo_hz, snr_db, evm_db, delay_spread_ms;
  /* v0.6.1: a Compact Narrow Short-SACK (12 bytes, no BurstHeader): header_ok, gear "SS",
   * no callsign, header.seq = the acknowledged seq, payload_len 12, no payload */
  bool     short_sack, ss_ok, ss_robust;
  unsigned ss_session;
  int      ss_next_rv, ss_sub_count, ss_bitmap, ss_rec_gear;
} OhfBurst;

typedef struct OhfRx OhfRx;

OhfRx *ohf_rx_new(const OhfRxConfig *cfg);
void   ohf_rx_free(OhfRx *rx);

/* Feed audio (any length). Every burst the detector framed and the decoder
 * tried comes back in *out (malloc'd array of *n_out, NULL when none); free
 * with ohf_bursts_free. Returns the count. */
size_t ohf_rx_push(OhfRx *rx, const float *x, size_t n, OhfBurst **out);
/* n samples of silence the clock runs over (a gap in the IQ). */
size_t ohf_rx_gap(OhfRx *rx, size_t n, OhfBurst **out);
void   ohf_bursts_free(OhfBurst *b, size_t n);

/* Counters since the start (the JS Receiver's stats()). */
typedef struct { uint64_t bursts, headers, payloads, samples, short_sacks; double decode_ms; } OhfRxStats;
void ohf_rx_stats(const OhfRx *rx, OhfRxStats *st);

#ifdef __cplusplus
}
#endif
