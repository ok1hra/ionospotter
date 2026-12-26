/* igate_hist.h — how much the igate passed on, kept (Statistics → Passed on;
 * docs/IGATE.md, "The counts kept").
 *
 * status.json counts what went to APRS-IS, SondeHub and ohfd.org since the
 * start, and a restart — every settings change, every update — began at zero
 * (2026-12-26, Dan: "přidej trvalé počty do Statistics"). Here each one sent
 * is counted into its UTC day, kept for good: a few tens of frames a day at
 * most, a line a day.
 *
 * The file (<state>/igate-hist.tsv) is only appended to: a day's line again
 * with its new counts, the highest of each column counting — so nothing is
 * lost in a crash but a torn last line's one frame, and the order two threads
 * wrote in does not matter. Opening it writes it anew, a line a day.
 *
 * Threading: any thread (the igate's senders add, the main loop reads); the
 * disk is never written under the lock the reader takes.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef enum {
  SKIM_IGATE_SENT_APRS_OHF,            /* to APRS-IS: OHF's frames (OHFD, its APRS stream) */
  SKIM_IGATE_SENT_APRS_JS8,            /* … JS8's @APRSIS messages                         */
  SKIM_IGATE_SENT_SONDEHUB,            /* OHFD balloons SondeHub took                      */
  SKIM_IGATE_SENT_OHFD,                /* OHFD frames ohfd.org took                        */
  SKIM_IGATE_SENT_OHFD_HAD,            /* … it had from another station already            */
  SKIM_IGATE_SENT_N
} SkimIgateSent;

typedef struct _SkimIgateHist SkimIgateHist;

/* The counts kept in path (made when there is none: since = now_s). Never
 * NULL: a file that cannot be read or written costs only the keeping (a
 * warning), one that is not ours is set aside as path.old. */
SkimIgateHist *skim_igate_hist_open(const char *path, gint64 now_s);
void           skim_igate_hist_free(SkimIgateHist *h);

/* One more sent, at t_s (unix s). */
void           skim_igate_hist_add(SkimIgateHist *h, SkimIgateSent kind, gint64 t_s);

/* ,"igate":{"since":…,"total":[a kind each],"last":[unix s or null each],
 * "days":[["2026-12-26",a kind each],…]} for stats.json — the newest day
 * first, only days something went, SKIM_IGATE_HIST_DAYS at most (total holds
 * every day). The leading comma included; nothing without h. */
#define SKIM_IGATE_HIST_DAYS 400
void           skim_igate_hist_json(SkimIgateHist *h, GString *o);

G_END_DECLS
