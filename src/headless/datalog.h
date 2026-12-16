/* datalog.h — [datalog]: what the decoders saw and decided, kept for
 * analysis and development (Dan, 2026-12-04: "vedle ukládání IQ dat …
 * ukládat nezávisle raw metadata a všechna související data extraktoru a
 * výstupu + data z RBN pro pozdější analýzu").
 *
 * Independent of [record] (the IQ): each start opens a session directory,
 * <dir>/YYYYMMDD-HHMMSSZ/, and writes into it what `what` names:
 *
 *   meta        meta.jsonl — a JSON line: {"t":<unix ms>,"kind":…,"data":…};
 *               "start" (version, build, the config's text, the bands),
 *               then "status" once a minute (status.json as a manager sees it)
 *   words       words-cw.wtap / words-rtty.wtap — every CW v4 and DeepRTTY
 *               word as the evidence extractor gets it (SKIM_DCW4_WTAP's and
 *               SKIM_DRTTY_WTAP's record), and words-<band>[-rtty].map —
 *               which word ids each band took, when, in which slot and where
 *               (ionospotter-callev-replay reads a band's pair as words.wtap +
 *               words.wtap.map)
 *   trace       callev-<band>[-rtty].jsonl — the evidence extractor's
 *               decisions (SKIM_CALLEV_TRACE's lines)
 *   tap         tap-<band>[-rtty].log — every decode the text extractors
 *               eat ("# skimmer tap", ionospotter-tap-replay replays it)
 *   decodes     decodes-<band>[-rtty].log — the decoders' raw text
 *   spots       spots-YYYYMMDD.tsv — every spot the feed's tap sees (ours,
 *               workers', peers', the stations heard not calling), its time
 *               in ms: t_ms, khz, call, mode, snr_db, speed, band, source,
 *               nocq (1/0), phase_db, phase_a_db, ab_db, ab_deg, share_a,
 *               ab_meter_db, held, how (a phased band's: rbn_feed.h's
 *               SkimRbnPhase; empty = none. held: 0 = the combiner held no
 *               station there, 1 = it did and the three dB are its
 *               estimates, 2 = they were MEASURED on the station's own
 *               keying. how: what combined the station's channel — mrc,
 *               mvdr, a or b (one antenna alone), fixed — Auto resolved)
 *   rbn         rbn-<host>-<port>-YYYYMMDD.txt — the RBN's telnet feed,
 *               every line as it came, after its arrival time in unix ms and
 *               a tab (logged in under [feed] call; reconnects every minute)
 *   phase       phase-<band>.jsonl — a phased band's combiner, a JSON line:
 *               {"t":<unix ms>,"kind":…,…}. "state" every 10 s: the mode, the
 *               band's sums (status.json's phase), every noise group (its
 *               edges, coherence, reference antenna, whether its noise is
 *               nulled, what the reference was decided from) and every
 *               channel that holds something (a station steering, a
 *               measurement, a guard, a hand-set weight: the weight applied,
 *               the station on A and B, the SNRs measured on its keying).
 *               And a line at once for each event: "mode" (Settings, a try
 *               in the waterfall, its going back), "watchdog" (on / off),
 *               "b_missing", "ref" (a group's reference antenna changed),
 *               "corr" (a group's null on / off), "guard" (a channel put on
 *               one antenna / freed), "manual" (hand-set channels), and
 *               "digi" (a digital mode's cycle on that band: what each
 *               antenna and the combination decoded — headless_main.c)
 *
 * Every file is appended a line at a time and flushed, so a restart (an
 * exec) or a crash loses nothing written. The words take the most (a few
 * GB a day on busy bands).
 *
 * The disk (2026-12-14, Dan: "mazat staré záznamy po překročení zaplnění
 * 80 % disku — v settings jen volba, zda se má po naplnění 80 % přestat
 * ukládat, nebo mazat staré, žádná jiná možnost"): every 10 s the
 * filesystem under dir is read (df's Use%: used / (used + available to us)).
 * At SKIM_DL_FULL_PCT or more, `when_full` decides:
 *   stop    the datalog HOLDS (devlog.h): every one of its files drops its
 *           lines — the session stays as it is — until the disk is under
 *           SKIM_DL_FULL_PCT − SKIM_DL_RESUME_GAP; meta.jsonl says when
 *           ("disk" {"held":true|false,"pct":…})
 *   delete  the oldest session directory under dir is deleted (only a
 *           directory named YYYYMMDD-HHMMSSZ, never the running session),
 *           then the disk read again, until it is under the limit; with no
 *           old session left it holds as stop does. meta.jsonl's "disk"
 *           {"deleted":"<name>","bytes":…} a directory.
 * Nothing else is ever deleted: another program filling the disk costs the
 * old sessions too — that is what "delete" asks for.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>
#include "rbn_feed.h"

G_BEGIN_DECLS

enum {
  SKIM_DL_META = 1 << 0,
  SKIM_DL_WORDS = 1 << 1,
  SKIM_DL_TRACE = 1 << 2,
  SKIM_DL_TAP = 1 << 3,
  SKIM_DL_DECODES = 1 << 4,
  SKIM_DL_SPOTS = 1 << 5,
  SKIM_DL_RBN = 1 << 6,
  SKIM_DL_PHASE = 1 << 7,
  SKIM_DL_ALL = (1 << 8) - 1,
};

/* [datalog] when_full */
typedef enum { SKIM_DL_FULL_STOP = 0, SKIM_DL_FULL_DELETE = 1 } SkimDlFull;
#define SKIM_DL_FULL_PCT    80.0       /* the disk's Use% that is full        */
#define SKIM_DL_RESUME_GAP   2.0       /* held until under 78 %               */

/* The bits' names, in their order. */
static const char *const SKIM_DL_NAMES[] = { "meta", "words", "trace", "tap", "decodes", "spots", "rbn", "phase", NULL };

/* "meta, words, rbn" → its bits; empty or NULL = all. FALSE and *bad (the
 * word not known; free it) for anything else. Inline: config.c parses it
 * without the rest of this module. */
static inline gboolean skim_hd_datalog_parse_what(const char *s, guint *what, char **bad) {
  *what = 0;
  *bad = NULL;
  char **w = g_strsplit_set(s ? s : "", ", \t", -1);
  for (char **x = w; *x && !*bad; x++) {
    if (!**x) { continue; }
    guint i = 0;
    while (SKIM_DL_NAMES[i] && g_ascii_strcasecmp(*x, SKIM_DL_NAMES[i]) != 0) { i++; }
    if (!SKIM_DL_NAMES[i]) { *bad = g_strdup(*x); } else { *what |= 1u << i; }
  }
  g_strfreev(w);
  if (*bad) { return FALSE; }
  if (!*what) { *what = SKIM_DL_ALL; }
  return TRUE;
}
/* The bits as names, comma separated (free it). */
char    *skim_hd_datalog_what_text(guint what);

typedef struct _SkimHdDatalog SkimHdDatalog;

/* A session under dir (created): <dir>/YYYYMMDD-HHMMSSZ/ of now (UTC). */
SkimHdDatalog *skim_hd_datalog_new(const char *dir, guint what, GError **error);
/* Stops the RBN readers, closes every file. */
void           skim_hd_datalog_free(SkimHdDatalog *d);

guint       skim_hd_datalog_what(const SkimHdDatalog *d);
const char *skim_hd_datalog_dir(const SkimHdDatalog *d);
/* <session>/<name> (free it); NULL when `bit` is not in what. */
char       *skim_hd_datalog_path(const SkimHdDatalog *d, guint bit, const char *name);

/* meta.jsonl: {"t":<now ms>,"kind":"<kind>","data":<json>} (main loop). */
void skim_hd_datalog_meta(SkimHdDatalog *d, const char *kind, const char *json);
/* spots-YYYYMMDD.tsv, one spot (any thread). t_ms: unix ms; ph NULL = not phased. */
void skim_hd_datalog_spot(SkimHdDatalog *d, gint64 t_ms, const char *call, const char *mode,
                          double freq_hz, double snr_db, double speed, const char *band,
                          const char *src, gboolean nocq, const SkimRbnPhase *ph);

/* phase-<band>.jsonl, one line (any thread): {"t":<now ms>,"kind":"<kind>"
 * and, when given, `members` — an object's members without its braces,
 * "\"a\":1,\"b\":2" — closed. Nothing without `phase` in what. */
void skim_hd_datalog_phase(SkimHdDatalog *d, const char *band, const char *kind,
                           const char *members);

/* The RBN's telnet feed: a reader a "host:port" (NULL = the RBN's
 * telnet.reversebeacon.net:7000), logged in as call. FALSE + error without
 * a call or with a host that does not parse. */
gboolean skim_hd_datalog_rbn_start(SkimHdDatalog *d, const char *const *hosts, const char *call,
                                   GError **error);

/* The disk's guard: a thread reads the disk every 10 s and acts as
 * when_full says (above). Call once, after new. */
void skim_hd_datalog_guard_start(SkimHdDatalog *d, SkimDlFull when_full);
/* One look with the disk at used_pct (the guard's thread; the gate calls it
 * with made-up numbers and no thread). delete: deletes at most ONE old
 * session and returns TRUE when it did — read the disk again then. */
gboolean skim_hd_datalog_guard_tick(SkimHdDatalog *d, SkimDlFull when_full, double used_pct);
/* The disk's Use% under dir (df's), NAN when it cannot be read;
 * SKIM_DL_DISK_PCT (a debug switch) says it instead — the gates' /tmp may be
 * fuller than 80 %. */
double skim_hd_datalog_disk_pct(const char *dir);

/* {"dir","what":"meta,…","rbn":[{"host","connected","lines","error"}],
 *  "disk":{"pct","limit","when_full":"stop|delete","held","held_since",
 *  "deleted","deleted_bytes"}} */
char *skim_hd_datalog_json(SkimHdDatalog *d);

G_END_DECLS
