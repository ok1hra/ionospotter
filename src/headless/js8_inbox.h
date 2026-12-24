/* js8_inbox — JS8 messages to the station put together for its inbox
 * (inbox.h; Dan, 2026-12-24: "sledovat adresáty zpráv … uloží se do inboxu").
 *
 * A JS8 transmission is a directed frame — "FROM: TO <command>", or a
 * compound sender's pair: COMPOUND then COMPOUND_DIRECTED — and the data
 * frames that follow in the next periods, the last one marked. This
 * collects the transmissions whose addressee the station watches (match:
 * its call, a /P or other form of it, a group it named) and those that may
 * carry a message for it further on: a relay (">": "OK1XYZ>HELLO", the
 * path ahead in the text), "MSG TO:" (stored for a third station: the
 * text's first word). A channel is a dial, a submode and the frequency
 * within 5 Hz (WIFILT's ActivityStore, as js8_aprs.c).
 *
 * Unlike the igate's, a message here is never thrown away for being
 * imperfect — a message for the station is worth seeing even cut: it comes
 * out whole (its last frame and every period between), or once the channel
 * fell quiet for 4 periods or another transmission took it with what did
 * arrive, marked PARTIAL ("…" where frames are missing); a checksummed
 * command (>, MSG, MSG TO:, QUERY…, CMD) whose checksum16 is wrong is marked
 * CHECKSUM, a sender js8.c did not confirm (a deep frame) UNCONFIRMED. A
 * HEARTBEAT SNR (JS8Call's automatic answer to a heartbeat) is no message.
 *
 * Not thread-safe: js8.c calls it under its lock. GLib only.
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later. */
#ifndef SKIM_JS8_INBOX_H
#define SKIM_JS8_INBOX_H

#include <glib.h>

#include "js8_unpack.h"

G_BEGIN_DECLS

#define SKIM_JS8_INBOX_PARTIAL     1u   /* frames missing (text has "…")     */
#define SKIM_JS8_INBOX_CHECKSUM    2u   /* its checksum16 did not match       */
#define SKIM_JS8_INBOX_UNCONFIRMED 4u   /* the sender's frame was deep, unconfirmed */

typedef struct {
  char   from[20];       /* the sender, as its directed (or compound) frame names it   */
  char   to[20];         /* the addressee the station watches: the frame's, or for a
                          * relay / MSG TO: the one in the text                       */
  char   via[20];        /* the station the frame went to when the message is for a
                          * third one (relay, MSG TO:) — "" when to is the frame's    */
  char   cmd[20];        /* the directed command ("" = free text, "MSG", ">", "SNR" …) */
  char   text[1024];     /* what it says: the data frames' text (a relay's / MSG TO:'s
                          * without the addressee, a checksum stripped), or a single
                          * frame's command and number ("SNR -12")                   */
  guint  flags;          /* SKIM_JS8_INBOX_*                                          */
  double df;             /* the audio frequency of its first frame, Hz               */
  int    snr;            /* its last frame's                                         */
  guint  dial, sub;
  gint64 t_ms;           /* its first frame's period start                           */
} SkimJs8InboxMsg;

/* Does the station watch this addressee? (a call, a group "@EMCOMM") */
typedef gboolean (*SkimJs8InboxMatch)(const char *call, gpointer user);

typedef struct _SkimJs8Inbox SkimJs8Inbox;

/* jsc: the JSC dictionary (NULL = JSC frames cannot be read: their text is
 * "…" and the message PARTIAL); it must outlive this. */
SkimJs8Inbox *skim_js8_inbox_new(const SkimJs8Jsc *jsc, SkimJs8InboxMatch match, gpointer user);
void          skim_js8_inbox_free(SkimJs8Inbox *a);

/* One decoded frame of a dial, as js8_aprs.h's: period_ms its submode's,
 * t_ms its period's start, f its unpacked frame (a compound-directed one's
 * from filled by the caller where known), trusted = its sender may be
 * believed. A message it completes (or one it ends: a new transmission on
 * the channel) is appended to out (SkimJs8InboxMsg). */
void  skim_js8_inbox_frame(SkimJs8Inbox *a, guint dial, guint sub, gint64 period_ms, gint64 t_ms, double df,
                           int snr, const char *raw, int type, const SkimJs8Frame *f, gboolean trusted,
                           GArray *out);

/* Channels with no frame since 4 periods before now_ms: what they hold for
 * the station appended to out (PARTIAL); returns how many channels ended. */
guint skim_js8_inbox_expire(SkimJs8Inbox *a, gint64 now_ms, GArray *out);

/* The hops ahead in a relay's text (exposed for the gate): "OK1ABC>OK1HRA>
 * HELLO", or a hop before a space when it has a real call's shape (WIFILT's
 * splitHop) — into hops (≤ max, each 20 B), ends[i] the offset of the text
 * after hop i; returns how many. */
guint skim_js8_inbox_hops(const char *text, char hops[][20], gsize *ends, guint max);

G_END_DECLS

#endif
