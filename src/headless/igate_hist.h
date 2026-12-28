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
 * Beside the counts the messages themselves (2026-12-27, Dan: "není jasné co
 * se odesílá do aprs-is, a pokud je to třeba poloha, kde tu stanici v aprs.fi
 * najdu"; 2026-12-28 those to SondeHub and ohfd.org too: "jejich obsah, kam
 * se odeslaly, odkazy na data na cilovych serverech"): what each service got,
 * as it was sent — APRS-IS its packet's line, the others their JSON — in a
 * file of its own beside the counts' (<state>/igate-packets.tsv: unix s, kind
 * and the message's id, the text) — appended to, written anew with the newest
 * at each start and every PACKETS_REWRITE appends. One frame heard goes to
 * more than one service: the same id makes them one message. Kept: every
 * message among the last SKIM_IGATE_MESSAGES of any service — a balloon now
 * and then is not pushed out by the beacons, and no message loses a part of
 * where it went.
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
  SKIM_IGATE_SENT_OHFD_HAD,            /* … it had from this station already (its "deduped":
                                        * call, SSID, tier, our call, the same 25 s)      */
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
/* What went then, as it was sent: APRS-IS's line (no CRLF), SondeHub's and
 * ohfd.org's JSON body. id: the frame's own, the same for every service it
 * goes to, over restarts too (µs of its time); 0 = went to this one alone.
 * The last SKIM_IGATE_MESSAGES to each service are kept. The count is
 * skim_igate_hist_add's. */
#define SKIM_IGATE_MESSAGES 100
void           skim_igate_hist_message(SkimIgateHist *h, SkimIgateSent kind, gint64 id, gint64 t_s, const char *text);

/* ,"igate":{"since":…,"total":[a kind each],"last":[unix s or null each],
 * "days":[["2026-12-26",a kind each],…]} for stats.json — the newest day
 * first, only days something went, SKIM_IGATE_HIST_DAYS at most (total holds
 * every day), "messages":[[unix s,[kind,"text"],… one a service],…] the newest
 * first. pub (a visitor from outside): an APRS message's text is left out of
 * its line — who wrote to whom stays; it is between two people, or a phone
 * number for a gateway.
 * The leading comma included; nothing without h. */
#define SKIM_IGATE_HIST_DAYS 400
void           skim_igate_hist_json(SkimIgateHist *h, GString *o, gboolean pub);

G_END_DECLS
