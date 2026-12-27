/* ohf.h — OHF (open-hf-2800) beside the skimmer (a band's `ohf` in [bands]).
 *
 * open-hf-2800 (Jason Milldrum NT7S, MIT) is an HF data modem for a 2.8 kHz
 * SSB channel: bursts with no time slots (sent whenever the channel is
 * clear), gears G1–G7 wide (dial + 200…2800 Hz, the carrier at 1500 Hz) and
 * G0, N1–N3 in four 500 Hz slots (600, 1150, 1700, 2250 Hz). The dials are
 * the calling frequencies of upstream's band plan profiles, every region's
 * (SKIM_OHF_DIALS), or the manager's own ([ohf] dials).
 *
 * Every dial a received band holds is decoded all the time: its 12 kHz USB
 * audio (digi_rx.c, as a stream) goes to ionospotter-ohfd's stdin — the C
 * port of open-hf-2800's receiver (src/ohf) and its layer 2 (ohf_l2.c), one
 * process a dial, kept running — which prints the bursts, frames, texts and
 * files it heard. A burst header's sender (CRC-24 over an R=1/4 LDPC code,
 * a callsign that looks like one) is a spot, once a call and band in 10 min,
 * at the dial + the burst's carrier; the spot's message says only what was
 * sent and how big ("DGRAM 42 B", "FILE 8768 B", "BEACON") — never what.
 * What was sent is kept on disk ([ohf] save, default on):
 * <state>/ionospotter/ohf/YYYYMMDD.tsv a line a frame / text / file, and
 * the files of overheard links under ohf/files/YYYYMMDD/ — for the manager
 * only (/api/ohf/saved, /api/ohf/file).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_OHF_MAX_SLOTS  48          /* the default list is 31 dials          */
#define SKIM_OHF_KEEP_S     7200        /* events kept for the page (2 h)        */
#define SKIM_OHF_KEEP_N     4000
#define SKIM_OHF_FOLD_S     600         /* a call+band spotted once in 10 min    */
#define SKIM_OHF_LO_HZ      200         /* the window above each dial            */
#define SKIM_OHF_HI_HZ      2800

typedef struct {
  const char *band;
  double      dial_hz;
  gboolean    narrow;                   /* the four 500 Hz slots only            */
  gboolean    deep;                     /* a Deep-SNR (OHFD) calling frequency:
                                         * the band plans' "500 Hz + OHFD" and
                                         * "shared Narrow/OHFD" — any narrow dial,
                                         * one written with d                     */
} SkimOhfDial;

/* open-hf-2800's calling frequencies, 160 to 6 m, the union of its band
 * plan profiles (v0.6.0-beta.3, revised 2026-12-19: us-fcc, uk-rsgb, iaru-r1/r2/r3,
 * unrestricted), NULL-terminated; tools/ohf-dials.py makes it. */
extern const SkimOhfDial SKIM_OHF_DIALS[];
/* "7.088 10.145n 14.115d 28110" (MHz, or kHz over 1000; a trailing n = the
 * 500 Hz slots only, d = the Deep-SNR beacons too — they are also on every
 * narrow dial and where SKIM_OHF_DIALS has them) → up to max dials,
 * the band named from the frequency ("" when outside every band). NULL or blank = SKIM_OHF_DIALS, "none" = none (0).
 * Returns the count;
 * *bad = the first word not read (NULL = none; free it). */
guint skim_ohf_parse_dials(const char *text, SkimOhfDial *out, char (*bands)[8], guint max, char **bad);
/* The default list as [ohf] dials would write it. */
char *skim_ohf_default_dials(void);

gboolean skim_ohf_covers(double centre, double rate, double dial_hz);

/* A spot (a reader thread): its call, RF Hz, dB, CQ or DE, band, the time,
 * what was sent ("DGRAM 42 B"), and — merged decoding — the antennas that
 * alone had it, the combination not (bit 0 A, bit 1 B; 0 = the combination
 * had it, or not merged). */
typedef void (*SkimHdOhfSpotCb)(const char *call, double freq_hz, int snr_db, gboolean cq,
                                const char *band, gint64 t, const char *msg, guint alone, gpointer user);

/* A station to report to PSK Reporter (a reader thread), as open-hf-2800's
 * own reporter picks them (v0.5.3, ohf-modemd pskreporter.rs): a beacon or a
 * burst whose payload decoded — never a header alone (its CRC can pass on
 * noise) — and every OHFD frame (v0.6.0: CRC-24 under an LDPC code), none of
 * the DX cluster's folding; its call (SSID gone), the RF (dial + carrier +
 * the burst's CFO; OHFD: dial + tone 0), the SNR as the receiver measured it
 * (a narrow burst's in its 500 Hz, OHFD's in 2500 Hz), the mode — OHF2800,
 * OHF500, OHFD30, OHFD60, OHFD120 —, the locator ("" = none). */
typedef void (*SkimHdOhfReportCb)(const char *call, double freq_hz, double snr_db, const char *mode,
                                  const char *grid, const char *band, gint64 t, gpointer user);

/* An OHFD frame whole (a reader thread), for the igate (igate.h): the D
 * line's fields — tier (OHFD30/60/120), RF (dial + tone 0), SNR in 2500 Hz,
 * drift Hz/min, the full call (suffix, -SSID), grid ("" = no fix), power
 * (has_pwr), seq, schema, ohfd_payload_json's object — the receiver's band
 * and the frame's start (unix s). Every frame, none of the cluster's fold. */
typedef struct {
  const char *tier;
  double      rf, snr, drift;
  const char *call, *grid;
  gboolean    has_pwr;
  int         pwr;
  guint       seq, schema;
  const char *payload;
  const char *band;
  gint64      start;
} SkimHdOhfDeep;
typedef void (*SkimHdOhfDeepCb)(const SkimHdOhfDeep *d, gpointer user);

/* A DGRAM on stream 11 (APRS) — its payload a TNC2 information field — the
 * sender (the L2 source, SSID kept), its bytes, the band (a reader thread). */
typedef void (*SkimHdOhfAprsCb)(const char *src, const guint8 *info, gsize n, const char *band, gpointer user);

/* What a station sent to an addressee (a reader thread), for the inbox
 * (inbox.h): every T and X line — the L2 source and destination ("CQ",
 * "#NAME" and the other broadcasts too: the caller matches dst), kind the
 * frame or stream ("DGRAM", "CHAT", "FILE" …), its words (valid UTF-8; a
 * file's "name · size"), file the saved file relative to the OHF dir (NULL =
 * not kept), link TRUE for a link's stream in order (a chat comes in
 * pieces), whole FALSE for a file not whole or its SHA-256 wrong; RF and
 * SNR of the burst, its band, the time (unix s). */
typedef struct {
  const char *src, *dst, *kind, *text, *file, *band;
  double      rf, snr;
  gint64      t;
  gboolean    link, whole;
} SkimHdOhfText;
typedef void (*SkimHdOhfTextCb)(const SkimHdOhfText *m, gpointer user);

/* A sender heard (a reader thread): a burst whose header was read, its call
 * (SSID gone), band and SNR — the statistics' "calls decoded". */
typedef void (*SkimHdOhfHeardCb)(const char *call, const char *band, double snr_db, gpointer user);

/* The cluster (docs/HUB.md): a line a worker's helper printed for a dial —
 * its run (a new helper = a new run) and the wall time of its first sample */
typedef struct {
  double      dial_hz;
  guint       run;
  gint64      origin_ms;
  const char *line;                    /* ohfd_main.c's: B / F / T / X / D / E / S … */
} SkimHdOhfTap;

typedef struct {
  const gboolean *band_on;             /* the matrix: per receiver (NULL = none) */
  const char     *dials;               /* [ohf] dials (NULL/blank = the default) */
  gboolean        narrow;              /* listen to the 500 Hz slots too ([ohf] narrow) */
  gboolean        deep;                /* the Deep-SNR beacons (OHFD30/60/120) on the
                                        * dials that carry them ([ohf] deep)     */
  const char     *decoder;             /* NULL = skim_ohf_find_decoder()        */
  const char     *save_dir;            /* where messages are kept (NULL = not)   */
  guint           keep_days;           /* 0 = 90                                 */
  guint           max_mb;              /* 0 = 1000                               */
  const gboolean *band_merged;         /* per receiver: antenna A's and B's own
                                        * decoded beside the combination, a burst
                                        * once ([phase] merged_ohf; NULL = none) */
  SkimHdOhfSpotCb spot;
  SkimHdOhfHeardCb heard;              /* NULL = none                            */
  SkimHdOhfReportCb report;            /* PSK Reporter's stations (NULL = none)  */
  SkimHdOhfDeepCb deep_frame;          /* the igate's OHFD frames (NULL = none)  */
  SkimHdOhfAprsCb aprs;                /* the igate's APRS stream (NULL = none)  */
  SkimHdOhfTextCb text;                /* the inbox's: texts and files (NULL = none) */
  gpointer        user;
  /* the cluster: a hub's receivers a worker decodes — fed no IQ here, their
   * lines come in by skim_hd_ohf_inject_line (NULL = none) */
  const gboolean *band_remote;
  /* … a worker's: every line of every helper, for its hub (a reader
   * thread, user; NULL = none) */
  void          (*tap)(const SkimHdOhfTap *t, gpointer user);
} SkimHdOhfConfig;

typedef struct _SkimHdOhf SkimHdOhf;

SkimHdOhf *skim_hd_ohf_new(const SkimHdOhfConfig *cfg, guint nb, const char *const *names,
                           const double *centres, const double *rates);
void       skim_hd_ohf_free(SkimHdOhf *o);
void       skim_hd_ohf_push_at(SkimHdOhf *o, guint b, const float *iq, guint n, gint64 t_end_us);
gboolean   skim_hd_ohf_band_used(SkimHdOhf *o, guint b);
/* receiver b's dials, Hz (each once, at most max) */
guint skim_hd_ohf_band_dials(SkimHdOhf *o, guint b, double *out, guint max);
/* The cluster: a worker's line (skim_hd_ohf_tap_line's text after its
 * "OHFX "), taken as if this helper printed it — the bursts, the texts, the
 * files saved here, the spots; FALSE when it does not parse or no dial has
 * it. Any thread. */
gboolean   skim_hd_ohf_inject_line(SkimHdOhf *o, const char *line);
/* … "OHFX <dial Hz> <run> <origin ms>", a TAB, the helper's line. */
char      *skim_hd_ohf_tap_line(const SkimHdOhfTap *t);
/* Merged decoding: antenna A's (src 1) or B's (src 2) own block of band b,
 * fed after the combination's with the same time — one helper a dial takes
 * all three (ionospotter-ohfd --streams 3), a burst once, its payload into
 * the one layer 2 (a file put together from what each antenna heard). */
enum { SKIM_OHF_SRC_SUM = 0, SKIM_OHF_SRC_A = 1, SKIM_OHF_SRC_B = 2 };
void       skim_hd_ohf_push_div(SkimHdOhf *o, guint b, guint src, const float *iq, guint n, gint64 t_end_us);
gboolean   skim_hd_ohf_band_merged(SkimHdOhf *o, guint b);
/* The cluster: n frames at rate of band b, both antennas, went to the
 * worker that decodes it merged — the minutes its streams were decoded
 * (status.json rx[].div cycles). */
void       skim_hd_ohf_remote_took(SkimHdOhf *o, guint b, guint n, double rate);
/* {"on":true,"decoder":bool,"save":bool,"dials":[{band,mode:"OHF",dial_hz,rx,
 *  lo_hz,hi_hz,narrow,deep}],"rx":[{band,div:{mode:"merged",cycles (minutes all
 *  three streams were fed),all,sum,a,b,only_sum,only_a,only_b (bursts whose
 *  header was read),since}}…] (merged receivers),"bursts":N,"headers":N,"payloads":N,"frames":N,
 *  "texts":N,"files":N,"spots":N,"restarts":N,"saved_bytes":N,
 *  "deep":{dials,frames,scans,scan_ms (a scan's mean),dropped_s},
 *  "recent":[{call,band}…]} */
char      *skim_hd_ohf_status_json(SkimHdOhf *o);
/* The Deep-SNR dials OHFD is scanned on now — a helper here or a worker's
 * (its lines come in) printed its minute's E line, or a frame, within
 * 150 s: their dials (Hz), at most max. Any thread. */
guint      skim_hd_ohf_deep_live(SkimHdOhf *o, double *dials, guint max);
/* What was heard on one dial (0 = all) after since_ms, for the palette:
 * {"now":ms,"items":[{id,t,dial,band,hz,snr,kind (burst|frame|text|file|deep),
 *  call,gear,ft,src,dst,st,bytes,…}]} — a deep one: tier, call, grid, pwr, seq,
 *  schema, what (BEACON, BALLOON, …), stage, drift — with_content: a text's
 *  "text", a file's name and id, a deep frame's "brief" and "payload" (the
 *  manager); without, sizes only. */
char      *skim_hd_ohf_items_json(SkimHdOhf *o, double dial_hz, gint64 since_ms, gboolean with_content);
/* The manager's: the days kept ({"days":[{day,bytes,lines}]}), or one day's
 * lines ({"day":…,"items":[…]} with the texts). NULL day = the list. */
char      *skim_hd_ohf_saved_json(SkimHdOhf *o, const char *day);
/* A saved file by its path under files/ (as the day's lines name it):
 * its bytes and base name, or NULL. */
GBytes    *skim_hd_ohf_file(SkimHdOhf *o, const char *rel, char **name);
char      *skim_ohf_find_decoder(void);

G_END_DECLS
