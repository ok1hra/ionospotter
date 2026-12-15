/* extcmp.h — the extractors compared against the RBN (2026-12-13, Dan: "pokud
 * bude jeden z shadow extractor aktivni, vytvori se samostatna srovnavaci
 * stranka s porovnanim vsech tri extraktoru").
 *
 * While a shadow extractor runs (pipeline.h: cfg.ev_shadow, ev_shadow2,
 * rtty_ev_shadow), every spot of the extractor in use and of its shadows
 * (skim_pipeline_set_xspot_cb) is judged against the Reverse Beacon
 * Network's own telnet feed (telnet.reversebeacon.net:7000, logged in under
 * [feed] call, this station's own spots left out) — the referee of the
 * comparison "Extractor v2 beside balanced, live":
 *
 *   episode      one call on one band by one extractor, its spots less than
 *                20 min apart; it counts in the UTC hour it began, judged by
 *                its spots up to 20 min after that hour's end
 *   confirmed    the RBN spotted that call within 1 kHz, 30 min before to
 *                30 min after one of the episode's spots
 *   bust         else: the RBN had a call 1–2 edits away within 1 kHz and
 *                15 min — a misread
 *   held         else: another call within 0.3 kHz and 3 min, heard by at
 *                least 2 of the RBN's skimmers — a caller or a misread on a
 *                frequency someone else holds
 *   unconfirmed  none of these
 *   recall       of the stations (call × band × hour) any extractor had
 *                confirmed, the share this one had confirmed too
 *
 * A spot is judged 30 min after it, and only while the RBN link held from
 * 10 min before it until then (a restart or a lost link costs those spots,
 * every extractor alike). Kept as hourly rows (hour, mode, band, extractor,
 * its role, the counts) in <dir>/extcmp.tsv, 90 days.
 *
 * Thread-safe: spot() from the engine threads, the RBN on its own thread,
 * tick() and json() from the main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct _SkimHdExtcmp SkimHdExtcmp;

/* dir: where extcmp.tsv lives; call: the RBN login ([feed] call; NULL/empty
 * = no RBN link: history only); rbn: "host:port" (NULL = the RBN's, or
 * SKIM_EXTCMP_RBN — the gate's stand-in). With a call it goes on from
 * dir/extcmp-state.tsv when that is under 10 min old (written by _free and
 * every 5 min by _tick): an hour open across a restart is still judged. */
SkimHdExtcmp *skim_hd_extcmp_new(const char *dir, const char *call, const char *rbn);
void          skim_hd_extcmp_free(SkimHdExtcmp *x);

/* The extractors a mode ("CW", "RTTY") runs now: [0] the one in use, [1] and
 * [2] its shadows (NULL: none). A mode never named is not compared. */
void skim_hd_extcmp_set_roles(SkimHdExtcmp *x, const char *mode, const char *const names[3]);

/* An extractor's spot (slot 0 = in use, 1/2 = a shadow); t unix s. */
void skim_hd_extcmp_spot(SkimHdExtcmp *x, int slot, const char *extractor, const char *mode,
                         const char *band, const char *call, double freq_hz, gint64 t);

/* An RBN spot (the link's thread; a gate feeds its own). */
void skim_hd_extcmp_rbn(SkimHdExtcmp *x, const char *spotter, const char *mode, const char *call,
                        double khz, gint64 t);
/* A replay's (ionospotter-extcmp-retro: the datalog's words and RBN feed
 * judged after the fact): no link of its own — skim_hd_extcmp_link() drives
 * it —, the hours counted from `start` (unix s) on, the RBN's spots by `call`
 * (this station's own) left out. */
SkimHdExtcmp *skim_hd_extcmp_new_replay(const char *dir, const char *call, gint64 start);
/* A line of the RBN's telnet feed at t (unix s): TRUE = a spot, taken. */
gboolean skim_hd_extcmp_rbn_line(SkimHdExtcmp *x, const char *line, gint64 t);

/* The gate's clock: the RBN link up since `since` (0 = down). */
void skim_hd_extcmp_link(SkimHdExtcmp *x, gint64 since);

/* Each minute (main loop): judge what is due, close hours. */
void skim_hd_extcmp_tick(SkimHdExtcmp *x, gint64 now);

/* GET /api/extcmp?mode=CW&hours=48[&end=T]: the page's data — counts, the
 * page makes the shares; the hours up to now (the range's end: the hour
 * holding it, the last). Public (no address, no path). */
char *skim_hd_extcmp_json(SkimHdExtcmp *x, const char *mode, guint hours, gint64 now);

/* status.json's "extcmp": the modes compared now ({"modes":["CW"]}), or
 * "null". */
char *skim_hd_extcmp_status_json(SkimHdExtcmp *x);

G_END_DECLS
