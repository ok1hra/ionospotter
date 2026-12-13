/* patt3ch.h — the RBN's call patterns for the Gated Rule (engine/gated.h).
 *
 * The Gated Rule (Chris White WX7V's and Fred Krause WF8Z's, from SparkGap) asks how common a
 * call's shape is: a pattern flagged "+" in the Reverse Beacon Network's
 * patt3ch.lst wants 2 reads, an unflagged one 3, a call of no pattern 5.
 * This keeps <dir>/patt3ch.lst from
 * https://data.reversebeacon.net/downloads/patt3ch/patt3ch.lst — loaded at
 * the start, fetched again when a week old (on a thread of its own, the old
 * file kept unless the new one looks like the list: 5000 lines and more of
 * "<flag> <pattern>"), and handed to the rule. Without the file the rule
 * takes MASTER.SCP's calls as the "+" shapes and any other as unflagged.
 * SKIM_PATT3CH_URL = the gate's stand-in.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* Load <dir>/patt3ch.lst (if there, the first call) and fetch a newer one
 * when it is a week old or missing (looked at once in 6 h however often it
 * is called: the main loop's minute tick may call it, dir NULL after the
 * first). Only where an extractor runs the Gated Rule. */
void skim_hd_patt3ch_start(const char *dir);

/* The check a download must pass (the gate's too). */
gboolean skim_hd_patt3ch_looks_right(const char *text, gsize len);

G_END_DECLS
