/* ohf_deep.h — OHFD30 / OHFD60 / OHFD120, open-hf-2800's Deep-SNR beacon and
 * telemetry mode (v0.7.1), ported to C from upstream's Rust
 * (native/crates/ohf-phy/src/deep_snr.rs, the scan loop of
 * native/crates/ohf-modemd/src/ohfd.rs; pin OHF_UPSTREAM_COMMIT in ohf_rx.h).
 *
 * A frame: 120 information bits (an 8-character Base-38 callsign, SSID, a
 * 6-character grid or none, TX power, a 3-bit sequence, a schema 0..7 and its
 * 38-bit payload) + CRC-24Q, QC-LDPC(432,144), whitened and interleaved,
 * Gray-coded continuous-phase 8-FSK: 144 data symbols and four 7-symbol
 * Costas arrays, 172 symbols. Three tiers by symbol time — 160 / 320 / 640
 * ms, 6.25 / 3.125 / 1.5625 Hz tone spacing, 27.52 / 55.04 / 110.08 s — in a
 * 200 Hz sub-band at 2500–2700 Hz of the USB dial, sent at any time (no clock).
 *
 * The receiver works on 800 Hz complex baseband: the sub-band's audio mixed
 * down and decimated (ohfd_decim_*), every tier searched asynchronously over
 * the whole buffer (Costas sync in time × frequency × drift), each candidate
 * refined and demodulated four ways (non-coherent, coherent pairs,
 * Costas-tracked, OSD on the first pass's posterior), BP then OSD-3 over the
 * LDPC code, every decode checked by CRC-24Q, the frame's canonical form and
 * a z-score over its 144 data tones; decodes subtracted and the buffer
 * scanned again (SIC). ohfd_scan_* is the daemon's rolling 130-s window,
 * scanned every 15 s of audio, a frame reported once.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#ifndef OHF_DEEP_H
#define OHF_DEEP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OHFD_FS_HZ         800.0       /* the receiver's complex baseband */
#define OHFD_CENTER_HZ     2600.0      /* the sub-band's centre in USB audio */
#define OHFD_SUBBAND_HZ    200.0
#define OHFD_INFO_BYTES    15
#define OHFD_MSG_BYTES     18
#define OHFD_CODE_BITS     432
#define OHFD_CODE_BYTES    54
#define OHFD_MSG_BITS      144
#define OHFD_PARITY_BITS   288
#define OHFD_DATA_SYMBOLS  144
#define OHFD_SYMBOLS       172

typedef enum { OHFD_T30 = 0, OHFD_T60 = 1, OHFD_T120 = 2 } OhfdTier;

const char *ohfd_tier_name(OhfdTier t);         /* "OHFD30" … */
int    ohfd_tier_sps(OhfdTier t);               /* samples a symbol at 800 Hz: 128 / 256 / 512 */
double ohfd_tier_df(OhfdTier t);                /* tone spacing, Hz */
double ohfd_tier_frame_sec(OhfdTier t);
int    ohfd_tier_frame_samples(OhfdTier t);     /* at 800 Hz */

/* A frame. The payload is kept as its schema and 38 bits; ohfd_payload_json
 * says what they mean. call: the 8-character base (2..8 of [0-9A-Z/]); an
 * extended call's 3 more characters (schema 7, sub-type 2) are in suffix.
 * The schemas are v0.7.0's: 1, 2, 5, 6 and 7 are other fields than before it,
 * and a frame does not say which it is — an older sender is read wrong. */
typedef struct {
  char     call[9];
  char     suffix[4];        /* schema 7.2 (extended call): chars 9..11, else "" */
  uint8_t  ssid;             /* 0..15 */
  char     grid[7];          /* "" = NO_FIX; 6 characters, the last two lower case */
  bool     has_power;
  int8_t   power_dbm;
  uint8_t  seq;              /* 0..7 */
  uint8_t  schema;           /* 0..7 */
  uint64_t p38;              /* the schema's 38 bits */
} OhfdFrame;

/* "CALL" + suffix + "-SSID" (SSID 0: none) */
void ohfd_full_call(const OhfdFrame *f, char *out, size_t n);
/* schema 0: caps + a tag of ≤ 5 characters of the 6-bit alphabet (false: not one) */
bool ohfd_payload_beacon(OhfdFrame *f, uint8_t caps, const char *tag);
/* schema 4: category 0..3 + a text of ≤ 6 characters */
bool ohfd_payload_text(OhfdFrame *f, uint8_t category, const char *text);
/* the payload as upstream's ohfd_payload_to_json writes it ({"kind":"beacon",…}) */
void ohfd_payload_json(const OhfdFrame *f, char *out, size_t n);
/* a short line: "BEACON POTA", "BALLOON 12340 m", "SPOT 14062.0 CW US-3186" …
 * (no tier). Its first word — BEACON BALLOON WEATHER TELEMETRY TEXT SPOT
 * POSITION PAGE SITREP CONTROL — is what a public spot says, never the rest. */
void ohfd_payload_brief(const OhfdFrame *f, char *out, size_t n);
const char *ohfd_schema_name(uint8_t schema);   /* "beacon", "balloon", … */

/* the 15 information bytes of a frame (false: a field it cannot carry) */
bool ohfd_pack(const OhfdFrame *f, uint8_t out[OHFD_INFO_BYTES]);
/* 15 bytes → a frame, strictly canonical (false: noise, not a frame) */
bool ohfd_unpack(const uint8_t raw[OHFD_INFO_BYTES], OhfdFrame *f);
/* the frame's 172 channel symbols (tones 0..7) */
bool ohfd_encode_symbols(const OhfdFrame *f, OhfdTier tier, uint8_t syms[OHFD_SYMBOLS]);

/* the transmitter, for the gates: continuous-phase 8-FSK, tone 0 at
 * carrier_hz, at fs (800 for baseband, an audio rate for USB audio: the
 * real part), drift Hz/min, a 10-ms raised-cosine edge. n_out = the frame's
 * samples (172 × the symbol's). Returns malloc'd re, im (im NULL if not
 * wanted). */
size_t ohfd_modulate(const uint8_t syms[OHFD_SYMBOLS], OhfdTier tier, double fs, double carrier_hz,
                     double drift_hz_per_min, double **re, double **im);

/* ---- the receiver ------------------------------------------------------------------ */

/* USB audio at fs_in (8000, 12000, 16000, 24000, 48000 …: a whole multiple of
 * 800 Hz) → 800 Hz complex baseband around center_hz, stateful (NCO phase and
 * both FIR delay lines kept across pushes). At 48 kHz exactly upstream's
 * OhfdStreamingDecimator (÷15 ÷4); at another rate the same two
 * Blackman-Harris stages in Hz (passband ±105 Hz, stopband by ±150 Hz). */
typedef struct OhfdDecim OhfdDecim;
OhfdDecim *ohfd_decim_new(double fs_in, double center_hz);
void       ohfd_decim_free(OhfdDecim *d);
/* returns the samples produced; *re, *im point into the decimator (valid to the next push) */
size_t     ohfd_decim_push(OhfdDecim *d, const double *x, size_t n, const double **re, const double **im);

typedef enum { OHFD_STAGE_BP = 0, OHFD_STAGE_OSD0, OHFD_STAGE_OSD1, OHFD_STAGE_OSD2, OHFD_STAGE_OSD3 } OhfdStage;
const char *ohfd_stage_name(OhfdStage s);         /* "bp", "osd0" … "osd3" (upstream's stage_label) */

typedef struct {
  OhfdFrame frame;
  OhfdTier  tier;
  double    carrier_hz;      /* tone 0's offset in the baseband (Hz) */
  double    drift_hz_per_min;
  double    start_sec;       /* from the buffer's first sample */
  double    snr_db;          /* in 2500 Hz: the data tones over the quiet bins beside them, −35..45 */
  double    sync_score;
  OhfdStage stage;
} OhfdResult;

typedef struct {
  bool   tiers[3];
  double search_bw_hz;       /* 220 */
  double max_drift_hz_per_min;   /* 4 */
  int    osd_order;          /* 3 */
  int    max_candidates;     /* 32 a tier */
  double osd_max_norm_disc;  /* 0.30 */
  bool   qrm;                /* QRN blanking (by 2-s blocks) + CW excision */
  bool   sic;                /* up to 3 passes, decodes subtracted */
} OhfdRxConfig;
void ohfd_rx_config_default(OhfdRxConfig *c);

/* every tier's frames in an 800 Hz buffer (re/im, n samples); *out malloc'd */
size_t ohfd_decode(const double *re, const double *im, size_t n, const OhfdRxConfig *cfg, OhfdResult **out);

/* ---- the daemon's rolling scan (ohfd.rs) -------------------------------------------- */

typedef struct OhfdScan OhfdScan;
typedef struct {
  OhfdResult r;              /* r.start_sec: the frame's start in seconds of the audio pushed */
  double     carrier_hz;     /* tone 0 in the audio: center + r.carrier_hz */
  double     scan_ms;
} OhfdHeard;

OhfdScan *ohfd_scan_new(double fs_in, double center_hz);
void      ohfd_scan_free(OhfdScan *s);
/* audio in; every 15 s of it (or 2.5 × the last scan's time, ≤ 60 s) the last
 * 130 s are scanned. Returns the frames heard for the first time (*out
 * malloc'd, NULL when none): each transmission once — a rescan of it is
 * known by its start, ± 3 s. */
size_t    ohfd_scan_push(OhfdScan *s, const float *x, size_t n, OhfdHeard **out);
/* the same in parts (merged decoding: three streams scanned together on the
 * first one's turn): the audio into the window, whether a scan is due, a scan
 * now (nothing before 28.5 s of audio) */
void      ohfd_scan_feed(OhfdScan *s, const float *x, size_t n);
bool      ohfd_scan_due(const OhfdScan *s);
size_t    ohfd_scan_run(OhfdScan *s, OhfdHeard **out);
/* the end: a last scan when audio came after the last one */
size_t    ohfd_scan_flush(OhfdScan *s, OhfdHeard **out);
/* the audio's clock jumps on by skip_sec (an IQ gap): the window starts again */
void      ohfd_scan_reset(OhfdScan *s, double skip_sec);
/* scans so far, their time, frames reported */
void      ohfd_scan_stats(const OhfdScan *s, uint64_t *scans, double *scan_ms, uint64_t *frames);
/* fixed cadence: every interval_s of audio whatever a scan takes (the gates) */
void      ohfd_scan_set_fixed(OhfdScan *s, double interval_s);
/* the time the cadence follows (2.5 × it): merged decoding's three scans together */
void      ohfd_scan_set_load(OhfdScan *s, double scan_ms);

/* for the gate: the persistent-CW excision alone, in place */
void      ohfd_excise_cw_test(double *re, double *im, size_t n);
/* … and the QRN blanking of 2-s blocks */
void      ohfd_blank_test(double *re, double *im, size_t n, double sigma, double gate);

#endif
