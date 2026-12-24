/* inbox.h — the messages to the station's own call (Dan, 2026-12-24:
 * "na js8 a ohf sledovat adresáty zpráv, a pokud bude odpovídat uložené
 * značce (defaultně předvyplněná station call) uloží se do inboxu a lokálně
 * nebo po zalogování managerem se zobrazí v hlavičce výrazné upozornění").
 *
 * [inbox] calls names what the station watches (blank = [feed] call's base):
 * a call matches itself in any form — OK1HRA is OK1HRA/P, OL/OK1HRA and
 * OHF's OK1HRA-7 too (the longest /-part, any -SSID gone, as WIFILT's
 * js8-inbox.js sameStation) — a group (@EMCOMM, JS8) or an OHF broadcast
 * name (#NET) only itself. What JS8 (js8_inbox.h: a directed message, a
 * relay or MSG TO: for it further on) and OHF (ohf.c: a DGRAM, a link's chat
 * or file to it) carry for a watched addressee is kept in
 * <state>/ionospotter/inbox.tsv, the newest SKIM_HD_INBOX_MAX — across
 * restarts, an id a message that only grows (the page's "new since").
 *
 * Who sees it: the LAN and the manager (web.c's SKIM_HD_WEB_LOCAL and
 * _MANAGER) — status.json `inbox` and GET /api/inbox; never a visitor from
 * outside. A manager may delete. Read or not is the browser's own (the
 * highest id it has shown, localStorage): nothing a viewer does changes the
 * file. Thread-safe: the decoders' threads add, the main loop reads.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_HD_INBOX_MAX      1000   /* messages kept, the oldest go          */
#define SKIM_HD_INBOX_CALLS    16     /* [inbox] calls at most                 */
#define SKIM_HD_INBOX_DUP_S    1800   /* the same text again within: once      */
#define SKIM_HD_INBOX_MERGE_S  300    /* a link's chat: pieces into one        */
#define SKIM_HD_INBOX_TEXT     4096   /* a message's text at most (bytes)      */

#define SKIM_HD_INBOX_F_PARTIAL     1u   /* frames missing ("…" in the text)   */
#define SKIM_HD_INBOX_F_CHECKSUM    2u   /* JS8's checksum16 did not match     */
#define SKIM_HD_INBOX_F_UNCONFIRMED 4u   /* JS8: a deep, unconfirmed sender    */
#define SKIM_HD_INBOX_F_INCOMPLETE  8u   /* OHF: a file not whole / SHA-256 bad */

typedef struct {
  gint64      t;                 /* unix s (its first frame's)                 */
  const char *mode;              /* "JS8", "OHF"                               */
  const char *band;              /* "40m" (NULL = none)                        */
  double      freq_hz;           /* RF (0 = not known)                         */
  int         snr;
  const char *from, *to;         /* the sender; the addressee the station watches */
  const char *via;               /* the station it went to on its way (a JS8 relay,
                                  * MSG TO:) — NULL/"" = none                   */
  const char *kind;              /* JS8's command ("" = text, "MSG", ">", "SNR" …);
                                  * OHF's DGRAM / CHAT / FILE / …              */
  const char *text;              /* what it says (UTF-8, made valid here)      */
  const char *file;              /* OHF: the saved file, relative to the OHF dir
                                  * (/api/ohf/file?path=, the manager's)       */
  guint       flags;             /* SKIM_HD_INBOX_F_*                          */
  gboolean    merge;             /* a piece of a link's chat: appended to the
                                  * last message of the same link within
                                  * SKIM_HD_INBOX_MERGE_S                      */
} SkimHdInboxIn;

typedef struct _SkimHdInbox SkimHdInbox;

/* path: the file (NULL = memory only, the gates); calls: what is watched
 * (NULL-terminated; the caller's blank = [feed] call's base). */
SkimHdInbox *skim_hd_inbox_new(const char *path, const char *const *calls);
void         skim_hd_inbox_free(SkimHdInbox *ib);

/* Does the station watch this addressee? */
gboolean skim_hd_inbox_match(SkimHdInbox *ib, const char *call);
/* … one entry of [inbox] calls against an addressee (the rule above). */
gboolean skim_hd_inbox_call_match(const char *watched, const char *call);
/* An entry of [inbox] calls as it may be written: a call (A–Z, 0–9, / and
 * an -SSID; a letter and a digit, 3–15), "@GROUP" or "#NAME" (2–15) —
 * upper-cased into out; FALSE = not one. Inline: config.c checks it, and
 * config.c is in many gates. */
static inline gboolean skim_hd_inbox_call_ok(const char *in, char *out, gsize size) {
  char c[32];
  gsize n = 0;
  if (!in) { return FALSE; }
  while (*in == ' ') { in++; }
  for (; *in && n + 1 < sizeof c; in++) { c[n++] = g_ascii_toupper(*in); }
  if (*in) { return FALSE; }
  while (n && c[n - 1] == ' ') { n--; }
  c[n] = 0;
  if (c[0] == '@' || c[0] == '#') {
    if (n < 2 || n > 15) { return FALSE; }
    for (const char *p = c + 1; *p; p++) {
      if (!g_ascii_isalnum(*p) && *p != '/' && *p != '-' && *p != '_') { return FALSE; }
    }
  } else {
    gboolean letter = FALSE, digit = FALSE;
    if (n < 3 || n > 15) { return FALSE; }
    for (const char *p = c; *p; p++) {
      if (g_ascii_isalpha(*p)) { letter = TRUE; }
      else if (g_ascii_isdigit(*p)) { digit = TRUE; }
      else if (*p != '/' && *p != '-') { return FALSE; }
    }
    if (!letter || !digit) { return FALSE; }
  }
  g_strlcpy(out, c, size);
  return TRUE;
}

/* A message for a watched addressee (m->to): its id, or 0 — not watched,
 * the same text from the same sender within SKIM_HD_INBOX_DUP_S, empty. */
guint64      skim_hd_inbox_add(SkimHdInbox *ib, const SkimHdInboxIn *m);

/* GET /api/inbox: {"calls":[…],"n":…,"last":id,"msgs":[newest first …]} —
 * the messages after id `after`, `limit` at most (0 = all); a file's path
 * for the manager, `true` for the LAN. */
char        *skim_hd_inbox_json(SkimHdInbox *ib, guint64 after, guint limit, gboolean manager);
/* status.json's: {"calls":[…],"n":…,"last":id,"last_t":…,"last_from":…,"last_mode":…} */
char        *skim_hd_inbox_status_json(SkimHdInbox *ib);
/* The manager's: one message (id) or all (0) away; FALSE = none was there. */
gboolean     skim_hd_inbox_delete(SkimHdInbox *ib, guint64 id);

G_END_DECLS
