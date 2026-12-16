/* own_calls.h — IonoSpotter's own dictionary: the calls this station spotted
 * itself in the UTC days before, and what the learned extractor takes from
 * it about a candidate (2026-12-15, Dan: "udělej slovník z vlastních spotů a
 * přeuč model" — every function works offline, so the RBN may teach the
 * model, never feed it at run time).
 *
 * A bust repeats on its band (the same station misread again), seldom on
 * another, and never in a digital mode (a CRC): a call's record of a UTC day
 * is the bands it was spotted on in CW (a mask, OWN_BANDS) and whether a
 * digital mode (FT8, FT4, JS8, WSPR, JTTY, OHF) had it; any other spot of it
 * (RTTY, a band not in the list) makes the day's record without either.
 *
 * Nine features of a candidate at time t, from the `days` UTC days before
 * t's day (never its own day):
 *   ob    the CW bands it was spotted on,
 *   od    the days it was spotted on,
 *   og    the days a digital mode had it,
 *   e1b, e1g   the best other call one edit away: its ob, its og,
 *   e2b, e2g   … two edits away (both ≥ 5 characters),
 *   eeb, eeg   … one or two characters longer or shorter at the edges.
 * tools/pileup-sim/nn/own.py is the same, bit for bit (gate own-calls); the
 * model that reads them: docs/EXTRACTOR.md, "Its own dictionary".
 *
 * A day is a file YYYYMMDD.tsv of "CALL<TAB>cwmask<TAB>digital" lines.
 * Thread-safe: the collector adds, the pipelines ask.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_OWN_NF 9                  /* ob od og e1b e1g e2b e2g eeb eeg    */

typedef struct _SkimOwn SkimOwn;

SkimOwn *skim_own_new(guint days);
void     skim_own_free(SkimOwn *k);

/* A UTC day as a number: unix time / 86400. */
gint     skim_own_day(double t);

/* A spot of `call` (a valid-looking call: 3–15 of A–Z 0–9 /, a digit in it)
 * at unix time t, kHz, mode as IonoSpotter names it ("CW", "FT8" …). FALSE:
 * not taken (not a call). */
gboolean skim_own_spot(SkimOwn *k, double t, const char *call, double khz, const char *mode);
/* a day's record as read: the bits or'ed in */
void     skim_own_put(SkimOwn *k, gint day, const char *call, guint cwmask, gboolean dig);

/* Every YYYYMMDD.tsv of `dir` (a missing dir is empty): the days read. */
guint    skim_own_load_dir(SkimOwn *k, const char *dir);
/* One day's file (named YYYYMMDD.tsv), added to what is known — a cluster's
 * worker takes its hub's days so (headless_main.c). FALSE: not a day's
 * name, or not read. */
gboolean skim_own_load_file(SkimOwn *k, const char *path);
/* YYYYMMDD.tsv of a real day */
gboolean skim_own_day_name_ok(const char *name);
/* `day` to dir/YYYYMMDD.tsv (whole, through a temporary file). */
gboolean skim_own_save_day(SkimOwn *k, const char *dir, gint day, GError **error);
/* Days before `day` - keep dropped (from memory; the files are the caller's). */
void     skim_own_prune(SkimOwn *k, gint day, guint keep);

/* The days of the window before `day` that hold any spot. */
guint    skim_own_history(SkimOwn *k, gint day);

/* The features of `cand` at unix time `t` into out[SKIM_OWN_NF]. FALSE (out
 * untouched): under `min_days` days with spots in the window — the learned
 * extractor then decides without them. */
gboolean skim_own_feats(SkimOwn *k, const char *cand, double t, guint min_days, double *out);

/* The process's one (as MASTER.SCP is): NULL = none. The caller keeps it alive. */
void     skim_own_set_global(SkimOwn *k);
SkimOwn *skim_own_global(void);

G_END_DECLS
