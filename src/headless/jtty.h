/* jtty.h — JTTY beside the skimmer (a band's `jtty` in [bands]).
 *
 * JTTY is WSJT-X 3.3's asynchronous keyboard mode (4-GFSK, 31.25 Bd, 1.888 s
 * frames; no UTC cycles). Every JTTY dial (WSJT-X's frequency list) a
 * received band holds is decoded all the time: its 12 kHz USB audio
 * (digi_rx.c, as a stream) goes to ionospotter-jttyd's stdin as it comes — WSJT-X's
 * own receiver (vendor/wsjtx-jtty), one process a dial, kept running — and
 * the messages it prints grow in place (growing → complete, or expired when
 * no frame follows for ~8 s). A message that names its sender — "CQ … CALL",
 * "… DE CALL", "CALL CQ" — is a spot, once a call and band in 10 min, at the
 * dial + its audio frequency. JTTY checks each frame (FEC, CRC-12, the source
 * grammar) before it shows a letter; a call is read only from a closed word
 * (a message still growing may end inside one), and a message of one frame
 * — a call atom, which noise passes the CRC as now and then — only once the
 * call is confirmed: another message within 30 min, MASTER.SCP, or
 * <state>/jtty-known.tsv (confirmed on JTTY in 90 days). Two frames or more
 * are taken as decoded. The call must look like a callsign.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_JTTY_MAX_SLOTS 48          /* dials × streams (merged: 3 a dial)    */
#define SKIM_JTTY_KEEP_S    900         /* messages kept for the page (15 min)   */
#define SKIM_JTTY_FOLD_S    600         /* a call+band spotted once in 10 min    */
#define SKIM_JTTY_LO_HZ     200         /* the window above each dial            */
#define SKIM_JTTY_HI_HZ     2800
#define SKIM_JTTY_F0        1500        /* the decoder's own channel: F0 ± FTOL  */
#define SKIM_JTTY_FTOL      300         /* (the calling window, 1200–1800 Hz);   */
                                        /* fixed channels search all LO … HI     */
#define SKIM_JTTY_FRAME_S   1.888       /* a frame: 59 symbols of 32 ms          */
#define SKIM_JTTY_CONFIRM_S 1800        /* a one-frame call read again within    */
#define SKIM_JTTY_KNOWN_DAYS 90         /* confirmed calls kept (jtty-known.tsv) */

typedef struct {
  const char *band;
  double      dial_hz;
} SkimJttyDial;

/* WSJT-X's JTTY dials (models/FrequencyList.cpp, v3.3.0-beta14), NULL-terminated. */
extern const SkimJttyDial SKIM_JTTY_DIALS[];

/* The dial's window lies inside 45 % of the rate around the receiver's centre. */
gboolean skim_jtty_covers(double centre, double rate, double dial_hz);

/* One line of ionospotter-jttyd ("U id state freq snr start latest text"). */
typedef struct {
  gint64 id;
  int    state;                        /* 0 growing, 1 complete, 2 expired, 3 ended */
  double freq;                         /* audio Hz, the latest frame's lowest tone  */
  int    snr;                          /* dB, the first frame's                     */
  double start, latest;                /* s from the stream's first sample          */
  char   text[96];
} SkimJttyUpdate;
gboolean skim_jtty_parse_line(const char *line, SkimJttyUpdate *out);

/* The sender a message's text names (a valid callsign) into call; *cq when
 * it calls CQ. whole: the message complete — else its last word counts only
 * with a space after it. FALSE: none (yet). */
gboolean skim_jtty_sender(const char *text, gboolean whole, char *call, gsize size, gboolean *cq);

/* A spot (a reader thread): its call, RF Hz, dB, CQ or DE, band, the time,
 * the message so far (it may still grow). */
typedef void (*SkimHdJttySpotCb)(const char *call, double freq_hz, int snr_db, gboolean cq,
                                 const char *band, gint64 t, const char *msg, gpointer user);

/* The cluster (docs/HUB.md): a line a worker's helper printed for a dial's
 * stream — its run (a new helper = a new run, ids start again) and the wall
 * time of its first sample */
typedef struct {
  double      dial_hz;
  guint       src;                     /* SKIM_JTTY_SRC_*                       */
  guint       run;
  gint64      origin_ms;
  const char *line;                    /* "U id state freq snr start latest text" */
} SkimHdJttyTap;

typedef struct {
  const gboolean *band_on;             /* the matrix: per receiver (NULL = none) */
  const char     *decoder;             /* NULL = skim_jtty_find_decoder()       */
  const char     *dir;                 /* jtty-known.tsv's folder (NULL = none)  */
  const gboolean *band_merged;         /* per receiver: antenna A's and B's own
                                        * decoded beside the combination, a
                                        * transmission once ([phase]
                                        * merged_jtty; NULL = none)             */
  SkimHdJttySpotCb spot;
  gpointer        user;
  /* the cluster: a hub's receivers a worker decodes — fed no IQ here, their
   * lines come in by skim_hd_jtty_inject_line (NULL = none) */
  const gboolean *band_remote;
  /* … a worker's: every line of every helper, for its hub (a reader
   * thread, user; NULL = none) */
  void          (*tap)(const SkimHdJttyTap *t, gpointer user);
} SkimHdJttyConfig;

typedef struct _SkimHdJtty SkimHdJtty;

/* names[]/centres[]/rates[] of the nb receivers. */
SkimHdJtty *skim_hd_jtty_new(const SkimHdJttyConfig *cfg, guint nb, const char *const *names,
                             const double *centres, const double *rates);
void        skim_hd_jtty_free(SkimHdJtty *j);
/* Receiver b's IQ (interleaved float), the last frame arrived at t_end_us. */
void        skim_hd_jtty_push_at(SkimHdJtty *j, guint b, const float *iq, guint n, gint64 t_end_us);
gboolean    skim_hd_jtty_band_used(SkimHdJtty *j, guint b);
/* receiver b's dials, Hz (each once, at most max) */
guint skim_hd_jtty_band_dials(SkimHdJtty *j, guint b, double *out, guint max);
/* The cluster: a worker's line (skim_hd_jtty_tap_line's text after its
 * "JTTYX "), taken as if this helper printed it; FALSE when it does not
 * parse or no dial's stream has it. Any thread. */
gboolean    skim_hd_jtty_inject_line(SkimHdJtty *j, const char *line);
/* … "JTTYX <dial Hz> <src> <run> <origin ms>", a TAB, the helper's line. */
char       *skim_hd_jtty_tap_line(const SkimHdJttyTap *t);
/* Merged decoding: antenna A's (src 1) or B's (src 2) own block of band b,
 * fed after the combination's with the same time; each its own helper. */
enum { SKIM_JTTY_SRC_SUM = 0, SKIM_JTTY_SRC_A = 1, SKIM_JTTY_SRC_B = 2 };
void        skim_hd_jtty_push_div(SkimHdJtty *j, guint b, guint src, const float *iq, guint n, gint64 t_end_us);
gboolean    skim_hd_jtty_band_merged(SkimHdJtty *j, guint b);
/* The cluster: n frames of band b, both antennas, went to the worker that
 * decodes it merged — the minutes its streams were decoded (status.json
 * rx[].div cycles), as push_div counts them here. */
void        skim_hd_jtty_remote_took(SkimHdJtty *j, guint b, guint n);
/* {"on":true,"decoder":bool,"dials":[{band,dial_hz,rx,lo_hz,hi_hz}],"messages":N,
 *  "rx":[{band,div:{mode:"merged",cycles (minutes the antennas were
 *  decoded),all,sum,a,b,only_sum,only_a,only_b,since}}…] (merged receivers),
 *  "spots":N,"held":N (one-frame transmissions whose call was not confirmed),
 *  "restarts":N,"recent":[{call,band}…]} */
char       *skim_hd_jtty_status_json(SkimHdJtty *j);
/* The messages of one dial (0 = all) updated after since_ms, for the palette:
 * {"now":ms,"messages":[{id,dial,band,audioHz,snr,startT,latestT,updated,text,
 *  complete,status,call[,src]}…]} — startT/latestT in unix ms; a transmission
 *  once (merged: the stream with the most text, src "SAB" = who decoded it). */
char       *skim_hd_jtty_messages_json(SkimHdJtty *j, double dial_hz, gint64 since_ms);
char       *skim_jtty_find_decoder(void);

G_END_DECLS
