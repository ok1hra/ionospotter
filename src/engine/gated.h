/* gated.h — the Gated Rule (WX7V/WF8Z): SparkGap's spot rule (spot_rule2.py,
 * GateSpotRule) on CW v4's words, as one of the evidence extractor's presets
 * ("gated", callev.h).
 *
 * Chris White WX7V's rule for SparkGap, with Fred Krause WF8Z's later
 * additions (github.com/hotairfred/SparkGap, spot_rule2.py and
 * docs/SPOT_RULES.md, GPL-3.0; both work on SparkGap): a call is spotted only when
 * every gate is true, checked in order — S the buffer (a signal's last 256
 * characters), 1 the call's shape, 2 not banned, 3 reads (patt3ch.lst: 2 for
 * a "+" pattern, 3 unflagged, 5 none), 4 the best reading (busted copies,
 * cut-off copies, one Morse error from a call read more), 5–8 tied to CQ /
 * TEST (the first call within 3 words, after DE, TU <call> TEST; not a QSO's
 * exchange; the words' own levels; QSO sign-offs), 9 the strongest copy on
 * the band, 10 not spotted in the last 10 min, 12 beacons, 13 nobody else
 * runs the frequency.
 *
 * How it sees our words (as WF8Z's converter, tools/eval/ionospotter_to_raw.py,
 * fed them to his rule — his measurements of 2026-12-12): a pipeline slot is a
 * decoder bin, its words gather into 30-s windows (by when they reached the
 * extractor), all bins' windows close together and are judged as one pass.
 * Beyond his converter each word carries its own level (lvl − flo), so gate
 * 7's level ties and QSO sign-offs work as on SparkGap's own decoder. The
 * node options are SparkGap's defaults: validation normal, no known-call
 * list, no MASTER.SCP filter, no Bad Calls / Notched Freqs files (the
 * operator's [filter] does that after us), no RBN beacon list (NCDXF and /B
 * only), no RBN clip strengths.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA; the rule's design and its Python
 * original: Chris White WX7V, with additions by Fred Krause WF8Z (SparkGap,
 * GPL-3.0).
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include "callev.h"

G_BEGIN_DECLS

typedef struct _SkimGated SkimGated;

SkimGated *skim_gated_new(SkimCallevSpotFn fn, gpointer user);
void       skim_gated_free(SkimGated *g);
void       skim_gated_set_callers(SkimGated *g, gboolean on);
void       skim_gated_set_reject(SkimGated *g, SkimCallevRejectFn fn, gpointer user);
/* callev.h's contract: takes the words */
void       skim_gated_feed(SkimGated *g, SkimCallevWord **w, guint n);
void       skim_gated_tick(SkimGated *g, double now);
void       skim_gated_flush(SkimGated *g);

/* RBN's patt3ch.lst (CW Skimmer's call patterns, data.reversebeacon.net):
 * gate 3's reads. Without it a MASTER.SCP call counts as a "+" pattern and
 * any other valid call as an unflagged one. Process-wide, any thread. */
gboolean   skim_gated_load_patterns(const char *path, GError **error);
guint      skim_gated_patterns(void);

/* Gate 3's pattern of a call: 2 "+" (active), 1 unflagged, 0 none (the
 * gate's own test) */
int        skim_gated_shape(const char *call);

/* One decoded text through the rule, as SparkGap's rule_replay feeds it (the
 * gate test): a window of a bin at kHz, its words' levels (NULL = none);
 * then end_pass. Spots go to the extractor's callback. */
void       skim_gated_feed_text(SkimGated *g, guint bin, gint64 window_key, double khz, const char *text,
                                const double *word_snr, guint n_snr, double now);
void       skim_gated_end_pass(SkimGated *g, double now);

G_END_DECLS
