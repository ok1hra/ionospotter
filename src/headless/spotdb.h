/* spotdb.h — every spot, kept for good in a database (docs/SPOTDB.md).
 *
 * <dir>/spots.db, SQLite (the system's libsqlite3), the everyday part: a spot
 * a row in small integer columns — the call, the band, the mode and the
 * source each once in a dictionary — so a year of spots stays a file of a
 * few hundred MB that a search by call, band, mode or time answers from an
 * index. Beside it an hourly aggregate (spots and SNR a band and mode) kept
 * even when old spots are let go, and the totals the page shows.
 *
 *   spots(id, t unix s, call_id, freq Hz, band_id, mode_id, snr 0.1 dB,
 *         speed 0.1 WPM|Bd, src_id, flags, phase_db, phase_a_db, ab_db 0.1 dB,
 *         share_a ‰, msg)
 *   calls(id, call, cont)   dict(id, kind, name)   hourly(hour, band_id, mode_id, …)
 *            — cont the call's continent (dxcc.c's, worked out by the writer)
 *   meta(k, v)        — version (the schema's); n_spots, n_calls, oldest_t,
 *            updated_t: the totals (each flush); cont_sig: what calls.cont
 *            was worked out from (another one = all of them again)
 *   blocks(id, day, band_id, mode_id, n, t0, t1, id0, id1, raw, z)
 *   block_calls(call_id, block_id) — the days older than
 *            pack_after_days, packed (spotpack.h): a block a UTC day × band
 *            × mode; a call's blocks found by block_calls
 *
 * A spot goes into a queue from any thread and never waits for the disk: the
 * writer's own thread ("skim-db") takes the queue in one transaction every
 * 2 s (or at 2000 spots). A refused disk keeps the spots queued (at most
 * SKIM_HD_SPOTDB_WAIT_MAX) for the next try.
 *
 * Beside it <dir>/analysis.db (attached to the writer's connection), the rest
 * for analysis, kept keep_analysis_days:
 *
 *   spot_ctx(spot_id = spots.id, t, engine_id, extractor_id, score, gate_p,
 *            hearings, reports, cq, addressed, snr2_db, snr2_a_db, snr2_b_db,
 *            ab_deg, ab_meter_db, phase_meter_db, p_call, pcal, reads, shadow, shadow2) —
 *            what the decoder knew (shadow: the shadow extractor had spotted
 *            the call on the band in the 15 min before, 1/0; NULL = no
 *            shadow — one it spots later is its event's seen; shadow2 the
 *            second shadow's, 2026-12-13)
 *   sessions(id, t_start, t_end, version, host) — each start
 *   config(id, t, session_id, origin, sha256, z, n, diff) — headless.ini as it
 *            was (zlib), each start that changed it and each live save;
 *            diff "group.key: before → now" a line
 *   events(id, t ms, session_id, band, kind, json) — what changed while it
 *            ran: phasing (mode, watchdog, ref, corr, guard, b_missing,
 *            manual), a band or mode paused and why, the receiver offline,
 *            the digital cycles' "who decoded" (digi), the shadow extractor's
 *            spots (shadow: call, x = its preset, slot 1/2, main = the one in use,
 *            seen = that one had the call in the last 15 min, freq, snr,
 *            wpm, p, pcal, reads)
 *   candidates(id, t ms, session_id, call, band, mode, freq, why, a, b) —
 *            what the decoders read but did not spot, and why ([db]
 *            candidates, off by default: ~10× the spots)
 *   phase_state(band, t, z, n) — phasing's whole state once a minute (zlib
 *            JSON; n = its length unpacked, for the compression's ratio)
 *
 * The two files commit separately (SQLite's WAL): a crash may leave a
 * spot without its context or a context without its spot, never a torn row.
 *
 * Only this writer writes. Anything that reads the file opens it read-only
 * (WAL: readers never block the writer) — the web page through its own
 * sandboxed helper, never in the web server's process.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>
#include <stdio.h>

#include "spotlog.h"

G_BEGIN_DECLS

#define SKIM_HD_SPOTDB_WAIT_MAX 100000

/* spots.flags */
enum {
  SKIM_HD_SPOTDB_NOCQ   = 1 << 0,   /* heard not calling CQ                    */
  SKIM_HD_SPOTDB_PHASED = 1 << 1,   /* a phased band's: the phase_* columns     */
  SKIM_HD_SPOTDB_HELD   = 1 << 2,   /* the combiner held the station            */
  SKIM_HD_SPOTDB_MEAS   = 1 << 3,   /* phasing's gain measured on marks/spaces  */
  SKIM_HD_SPOTDB_DE     = 1 << 4,   /* a digital mode's DE spot (on the feed)   */
};

/* dict.kind */
enum { SKIM_HD_SPOTDB_BAND = 1, SKIM_HD_SPOTDB_MODE = 2, SKIM_HD_SPOTDB_SRC = 3 };

/* dict.kind beyond those: the context's */
enum { SKIM_HD_SPOTDB_ENGINE = 4, SKIM_HD_SPOTDB_EXTRACTOR = 5 };

typedef struct _SkimHdSpotDb SkimHdSpotDb;

typedef struct {
  guint       keep_days;           /* spots older leave (hourly stays); 0 = for good */
  gboolean    analysis;            /* analysis.db beside                       */
  guint       keep_analysis_days;  /* its rows older leave; 0 = for good       */
  const char *version;             /* this build's, for sessions               */
  guint       pack_after_days;     /* days older than this are packed (spotpack.h); 0 = never */
} SkimHdSpotDbOpts;

/* What the decoder knew of a spot (analysis.db spot_ctx); NAN / 0 = not known. */
/* gate_p: the learned feed gate's p — NAN since it left (2026-12-24); the
 * column keeps the older rows' (and an older worker's "gp"). */
typedef struct {
  char     engine[16], extractor[16];
  double   score, gate_p, snr2_db, snr2_a_db, snr2_b_db, ab_deg, ab_meter_db, phase_meter_db;
  double   call_p, call_pcal;           /* the evidence extractor's (callev.h); NAN elsewhere */
  guint    call_reads;                  /* … its group's readings, 0 = none   */
  int      shadow;                      /* the shadow extractor spotted it too
                                         * (1) or not (0); -1 = no shadow     */
  int      shadow2;                     /* … the second shadow, the same way  */
  guint    hearings, reports;
  gboolean cq, addressed;
} SkimHdSpotCtx;

/* A call's continent for calls.cont ("EU" … "OC", "" unknown; the search's
 * continent filter) and what its answers stand on: a sig other than the one
 * the file was filled by = every call's continent again, by the writer at
 * its start (2026-12-15). Set once, before any open or import; unset = the
 * column stays NULL (dxcc.h's skim_hd_dxcc_cont / _sig in ionospotter). */
typedef const char *(*SkimHdSpotDbContFn)(const char *call);
void          skim_hd_spotdb_set_cont(SkimHdSpotDbContFn fn, const char *sig);

/* Open (or make) <dir>/spots.db (and analysis.db) and start its writer;
 * retention is checked at open and hourly. NULL + error when it cannot be. */
SkimHdSpotDb *skim_hd_spotdb_open(const char *dir, const SkimHdSpotDbOpts *o, GError **error);
/* Stop the writer (what is queued is written first), close. */
void          skim_hd_spotdb_free(SkimHdSpotDb *db);

/* One spot (any thread, copied): band "" = none known; ctx NULL = none. */
void skim_hd_spotdb_add(SkimHdSpotDb *db, const SkimHdSpot *s, const char *band,
                        const SkimHdSpotCtx *ctx);

/* analysis.db (any thread, copied; nothing without analysis): an event — json
 * the members of an object without its braces, as datalog.h takes them;
 * phasing's whole state (kept once a minute a band, the rest dropped); the
 * config's text (origin "start", "live" …: kept when it differs from the
 * last one kept). */
void skim_hd_spotdb_event(SkimHdSpotDb *db, const char *band, const char *kind, const char *json);
void skim_hd_spotdb_phase_state(SkimHdSpotDb *db, const char *band, const char *json);
void skim_hd_spotdb_config(SkimHdSpotDb *db, const char *origin, const char *text);

/* A candidate that did not become a spot (pipeline.h SkimPipelineRejectCb;
 * [db] candidates): analysis.db candidates(t ms, session_id, call, band,
 * mode, freq, why, a, b), once a call, band and reason in
 * SKIM_HD_SPOTDB_CAND_FOLD_S (the rest only counted). Any thread. */
#define SKIM_HD_SPOTDB_CAND_FOLD_S 600
void skim_hd_spotdb_candidate(SkimHdSpotDb *db, const char *call, const char *mode, const char *band,
                              double freq_hz, const char *why, double a, double b);

/* What changed from one headless.ini text to the next: "group.key: before →
 * now" a line, sorted, "–" for a key not there; NULL when nothing did
 * (comments and blank lines are no change). */
char *skim_hd_spotdb_config_diff(const char *before, const char *now);

/* Pack every day before before_t now (gates, the CLI; the writer packs
 * the days older than pack_after_days by itself): one block a UTC day ×
 * band × mode, the rows gone. *days: how many days were packed. */
gboolean skim_hd_spotdb_pack(SkimHdSpotDb *db, gint64 before_t, guint *days, GError **error);

/* Every spot from `from` to `to` (unix s, inclusive), live and packed, as
 * TSV to out, day by day in time order (for analysis by hand: the packed
 * days are not rows SQL sees):
 *   # id  time_utc  khz  call  mode  band  snr_db  speed  source  flags  phase_db  phase_a_db  ab_db  share_a  msg
 * Its own read-only connection; any time. *n: spots written. */
gboolean skim_hd_spotdb_export(const char *dir, gint64 from, gint64 to, FILE *out, guint64 *n, GError **error);

/* Write what is queued now, on the caller's thread (gates; the writer does
 * it by itself). */
gboolean skim_hd_spotdb_flush(SkimHdSpotDb *db, GError **error);

typedef struct {
  char   *path;            /* <dir>/spots.db                                  */
  guint64 spots, calls;    /* in the file                                     */
  gint64  oldest_t;        /* unix s, 0 = no spot                             */
  guint64 written;         /* since the start                                 */
  guint   waiting;         /* queued                                          */
  guint64 bytes;           /* the file + its WAL                              */
  guint64 analysis_bytes;  /* analysis.db + its WAL (0 = none)                */
  guint64 ctx_rows, events, configs;   /* analysis.db's rows (each recount)  */
  guint64 packed_spots, blocks, packed_bytes;   /* the packed days (each recount) */
  guint64 candidates, cand_folded;     /* since the start: kept, folded (once in 10 min) */
  char   *error;           /* the last write's, NULL = fine                   */
} SkimHdSpotDbStatus;

void skim_hd_spotdb_status(SkimHdSpotDb *db, SkimHdSpotDbStatus *st);
void skim_hd_spotdb_status_clear(SkimHdSpotDbStatus *st);

/* Read a file of spots into the database (its own connection, any time):
 * an [archive] day file (YYYYMMDD-spots.gz, also as .tsv) or the page's
 * spots.tsv (fields of before and after the phase/nocq/msg columns). A spot
 * already there (the same call, second, frequency and mode) is skipped, so a
 * file may be read twice. added/skipped may be NULL. */
gboolean skim_hd_spotdb_import(const char *dir, const char *file, guint64 *added,
                               guint64 *skipped, GError **error);

G_END_DECLS
