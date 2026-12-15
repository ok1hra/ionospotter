/* known_calls.h — the air's own dictionary: the calls the RBN spotted on CW
 * in the UTC days before, and what the learned extractor takes from it about
 * a candidate (2026-12-12, Dan: "cesta (b)" — IonoSpotter keeps them from the
 * RBN's telnet feed itself, src/headless/rbn_calls.c).
 *
 * Four features of a candidate at time t, from the spots of the `days` UTC
 * days before t's day (never t's own day), each log1p of a spot count:
 *   kn     the candidate itself,
 *   ke1    the best other call one edit away,
 *   ke2    the best call two edits away (both of ≥ 5 characters),
 *   kedge  the best call one or two characters longer or shorter at its
 *          edges (EA1E ↔ EA1EYL, N3TWX ↔ IN3TWX, ON5SECQ ↔ ON5SE).
 * tools/pileup-sim/nn/known.py is the same, bit for bit (gate known-calls);
 * the learned model that reads them: docs/EXTRACTOR.md, "The air's
 * dictionary".
 *
 * A day is a file YYYYMMDD.tsv: "# seconds S" (how long that day was
 * listened to) and "CALL<TAB>N" lines. Thread-safe: the collector adds,
 * the pipelines ask.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_KNOWN_NF 4                /* kn, ke1, ke2, kedge                  */

typedef struct _SkimKnown SkimKnown;

/* A dictionary over the `days` days before each day asked about. */
SkimKnown *skim_known_new(guint days);
void       skim_known_free(SkimKnown *k);

/* A UTC day as a number: unix time / 86400. */
gint       skim_known_day(double t);

/* n spots of `call` on `day`; `seconds` more of that day listened to. */
void       skim_known_add(SkimKnown *k, gint day, const char *call, guint n);
void       skim_known_cover(SkimKnown *k, gint day, double seconds);

/* Every YYYYMMDD.tsv of `dir` (a missing dir is empty): the days read. */
guint      skim_known_load_dir(SkimKnown *k, const char *dir);
/* `day` to dir/YYYYMMDD.tsv (whole, through a temporary file). */
gboolean   skim_known_save_day(SkimKnown *k, const char *dir, gint day, GError **error);
/* Days before `day` - keep dropped (from memory; the files are the caller's). */
void       skim_known_prune(SkimKnown *k, gint day, guint keep);

/* How many days the window before `day` was listened to (seconds / 86400). */
double     skim_known_history(SkimKnown *k, gint day);

/* The features of `cand` at unix time `t` into out[SKIM_KNOWN_NF]. FALSE (out
 * untouched): under `min_days` of listening in the window — the learned
 * extractor then decides without them. */
gboolean   skim_known_feats(SkimKnown *k, const char *cand, double t, double min_days, double *out);

/* The process's one (as MASTER.SCP is): NULL = none. The caller keeps it alive. */
void       skim_known_set_global(SkimKnown *k);
SkimKnown *skim_known_global(void);

G_END_DECLS
