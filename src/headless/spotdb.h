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
 *   calls(id, call)   dict(id, kind, name)   hourly(hour, band_id, mode_id, …)
 *   meta(k, v)        — n_spots, n_calls, oldest_t: the totals (each flush)
 *
 * A spot goes into a queue from any thread and never waits for the disk: the
 * writer's own thread ("skim-db") takes the queue in one transaction every
 * 2 s (or at 2000 spots). A refused disk keeps the spots queued (at most
 * SKIM_HD_SPOTDB_WAIT_MAX) for the next try.
 *
 * Only this writer writes. Anything that reads the file opens it read-only
 * (WAL: readers never block the writer) — the web page through its own
 * sandboxed helper, never in the web server's process.
 *
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

#include "spotlog.h"

G_BEGIN_DECLS

#define SKIM_HD_SPOTDB_WAIT_MAX 100000

/* spots.flags */
enum {
  SKIM_HD_SPOTDB_NOCQ   = 1 << 0,   /* heard not calling CQ                    */
  SKIM_HD_SPOTDB_PHASED = 1 << 1,   /* a phased band's: the phase_* columns     */
  SKIM_HD_SPOTDB_HELD   = 1 << 2,   /* the combiner held the station            */
  SKIM_HD_SPOTDB_MEAS   = 1 << 3,   /* phasing's gain measured on marks/spaces  */
};

/* dict.kind */
enum { SKIM_HD_SPOTDB_BAND = 1, SKIM_HD_SPOTDB_MODE = 2, SKIM_HD_SPOTDB_SRC = 3 };

typedef struct _SkimHdSpotDb SkimHdSpotDb;

/* Open (or make) <dir>/spots.db and start its writer. keep_days: spots older
 * than this many days leave (checked hourly; the hourly aggregate stays);
 * 0 = kept for good. NULL + error when it cannot be. */
SkimHdSpotDb *skim_hd_spotdb_open(const char *dir, guint keep_days, GError **error);
/* Stop the writer (what is queued is written first), close. */
void          skim_hd_spotdb_free(SkimHdSpotDb *db);

/* One spot (any thread, copied): band "" = none known. */
void skim_hd_spotdb_add(SkimHdSpotDb *db, const SkimHdSpot *s, const char *band);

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
