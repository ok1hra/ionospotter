/* js8_inbox — JS8 messages to the station put together (see js8_inbox.h).
 * The channel and frame rules are js8_aprs.c's (WIFILT's js8-protocol.js
 * ActivityStore); the relay and MSG TO: shapes are WIFILT's js8-relay.js
 * splitHop and js8-inbox.js parseMsgTo, which follow JS8Call's own
 * (processCommandActivity.cpp). Copyright (C) 2026 Dan Pech OK1HRA. Part of
 * IonoSpotter. GPL-3.0-or-later. */
#include "js8_inbox.h"

#include <math.h>
#include <string.h>

#define MAX_FRAMES 64          /* a message of ~900 characters             */
#define TIMEOUT_PERIODS 4      /* WIFILT's REASSEMBLY_TIMEOUT_PERIODS      */

typedef struct {
  gint64   slot;
  int      snr;
  gboolean ok;                 /* its text read                            */
  char     text[80];
} Part;

typedef struct {
  guint    dial, sub;
  double   df;                 /* its first frame's                        */
  gint64   period_ms, newest_ms;
  gboolean head;               /* the addressee and the command are known  */
  gboolean trusted, single;    /* its sender believed; a header alone (no data frames) */
  char     from[20], to[20], cmd[20];
  char     rest[48];           /* the header's own text after the addressee ("SNR -12") */
  gint64   first, data0, last; /* slots; data0 the first data frame's; last = -1 until the marked one */
  int      snr;                /* the newest frame's                       */
  Part     part[MAX_FRAMES];
  guint    np;
} Chan;

/* a transmission put out: its header again (the other antenna's stream,
 * merged decoding) opens nothing — kept two periods after its newest frame */
typedef struct { guint dial, sub; gint64 first, until_ms; double df; } Done;

struct _SkimJs8Inbox {
  const SkimJs8Jsc *jsc;
  SkimJs8InboxMatch match;
  gpointer user;
  GPtrArray *chans;
  GArray *done;                                     /* Done */
};

SkimJs8Inbox *skim_js8_inbox_new(const SkimJs8Jsc *jsc, SkimJs8InboxMatch match, gpointer user) {
  SkimJs8Inbox *a = g_new0(SkimJs8Inbox, 1);
  a->jsc = jsc;
  a->match = match;
  a->user = user;
  a->chans = g_ptr_array_new_with_free_func(g_free);
  a->done = g_array_new(FALSE, FALSE, sizeof(Done));
  return a;
}

void skim_js8_inbox_free(SkimJs8Inbox *a) {
  if (!a) { return; }
  g_ptr_array_unref(a->chans);
  g_array_unref(a->done);
  g_free(a);
}

static gboolean match(SkimJs8Inbox *a, const char *call) {
  return call && call[0] && a->match && a->match(call, a->user);
}

/* the commands that may carry a message for a third station */
static gboolean relayish(const char *cmd) {
  return !strcmp(cmd, ">") || !strcmp(cmd, "MSG") || !strcmp(cmd, "MSG TO:");
}

/* Varicode's checksummed commands (5, 9, 10, 11, 12, 13, 24): the text ends
 * " XYZ", its checksum16 */
static gboolean checksummed(const char *cmd) {
  static const char *const C[] = { ">", "MSG", "MSG TO:", "QUERY", "QUERY MSGS", "QUERY CALL", "CMD" };
  for (guint i = 0; i < G_N_ELEMENTS(C); i++) {
    if (!strcmp(cmd, C[i])) { return TRUE; }
  }
  return FALSE;
}

/* the same channel: dial, submode, the frequency within 5 Hz */
static Chan *find(SkimJs8Inbox *a, guint dial, guint sub, double df) {
  for (guint i = 0; i < a->chans->len; i++) {
    Chan *c = a->chans->pdata[i];
    if (c->dial == dial && c->sub == sub && fabs(c->df - df) <= 5) { return c; }
  }
  return NULL;
}

static void drop(SkimJs8Inbox *a, Chan *c) { g_ptr_array_remove_fast(a->chans, c); }

/* a transmission handed on (or refused): remembered, so its header decoded
 * again on another stream does not start it over */
static void done(SkimJs8Inbox *a, const Chan *c) {
  if (a->done->len >= 256) { g_array_remove_index(a->done, 0); }
  const Done d = { c->dial, c->sub, c->first, c->newest_ms + 2 * c->period_ms, c->df };
  g_array_append_val(a->done, d);
}

static gboolean was_done(const SkimJs8Inbox *a, guint dial, guint sub, gint64 slot, double df) {
  for (guint i = 0; i < a->done->len; i++) {
    const Done *d = &g_array_index(a->done, Done, i);
    if (d->dial == dial && d->sub == sub && d->first == slot && fabs(d->df - df) <= 5) { return TRUE; }
  }
  return FALSE;
}

/* ---- relay paths --------------------------------------------------------------- */

static void upper_word(const char *s, gsize n, char *out, gsize size) {
  gsize k = 0;
  for (gsize i = 0; i < n && k + 1 < size; i++) { out[k++] = g_ascii_toupper(s[i]); }
  out[k] = 0;
  g_strstrip(out);
}

/* WIFILT's CALL_RE: a packable base call, an optional /P-style suffix */
static gboolean call_shape(const char *c) {
  const char *slash = strchr(c, '/');
  const gsize n = slash ? (gsize)(slash - c) : strlen(c);
  if (n < 2 || n > 6) { return FALSE; }
  for (gsize i = 0; i < n; i++) {
    if (!g_ascii_isalnum(c[i])) { return FALSE; }
  }
  if (!slash) { return TRUE; }
  const gsize m = strlen(slash + 1);
  if (m < 1 || m > 2) { return FALSE; }
  for (gsize i = 0; i < m; i++) {
    if (!g_ascii_isalnum(slash[1 + i])) { return FALSE; }
  }
  return TRUE;
}

/* … and STRICT_CALL_RE: a real call's shape, a digit between letters — the
 * first word before a space is a hop only then ("MSG TEST" is no hop MSG):
 * [A-Z0-9]{1,2}[0-9][A-Z]{1,3}, a /suffix of 1–2 */
static gboolean strict_call(const char *p) {
  const char *s2 = strchr(p, '/');
  const gsize n = s2 ? (gsize)(s2 - p) : strlen(p);
  if (n < 3 || n > 6) { return FALSE; }
  gssize dig = -1;                     /* the last digit: letters only after it */
  for (gsize i = 0; i < n; i++) {
    if (g_ascii_isdigit(p[i])) { dig = (gssize)i; }
    else if (!g_ascii_isalpha(p[i])) { return FALSE; }
  }
  if (dig < 1 || dig > 2) { return FALSE; }
  const gsize letters = n - (gsize)dig - 1;
  if (letters < 1 || letters > 3) { return FALSE; }
  if (s2) {
    const gsize m = strlen(s2 + 1);
    if (m < 1 || m > 2) { return FALSE; }
  }
  return TRUE;
}

guint skim_js8_inbox_hops(const char *text, char hops[][20], gsize *ends, guint max) {
  guint n = 0;
  gsize at = 0;
  while (n < max) {
    while (text[at] == ' ') { at++; }
    const char *t = text + at;
    const char *gt = strchr(t, '>');
    const char *sp = strchr(t, ' ');
    char w[24];
    gsize took = 0;                    /* the hop and its separator */
    if (gt && gt > t && (gsize)(gt - t) < sizeof w) {
      upper_word(t, (gsize)(gt - t), w, sizeof w);
      if (call_shape(w)) { took = (gsize)(gt - t) + 1; }
    }
    if (!took && sp && sp > t && (gsize)(sp - t) < sizeof w) {
      upper_word(t, (gsize)(sp - t), w, sizeof w);
      if (call_shape(w) && strict_call(w)) { took = (gsize)(sp - t) + 1; }
    }
    if (!took) { break; }
    g_strlcpy(hops[n], w, 20);
    at += took;
    while (text[at] == ' ') { at++; }
    ends[n++] = at;
  }
  return n;
}

/* ---- a message out ------------------------------------------------------------- */

/* The text is whole (or as whole as it came): whose is it? To the station
 * itself, or a relay / MSG TO: for a station it watches further on. */
static void resolve(SkimJs8Inbox *a, Chan *c, const char *text, guint flags, GArray *out) {
  SkimJs8InboxMsg m = { 0 };
  const char *body = text;
  if (match(a, c->to)) {
    g_strlcpy(m.to, c->to, sizeof m.to);
  } else if (!strcmp(c->cmd, "MSG TO:") || (!strcmp(c->cmd, "MSG") && g_ascii_strncasecmp(text, "TO:", 3) == 0)) {
    /* the wire's MSG TO: carries no "TO:" (it is the command's); the
     * prefixed form is WIFILT's older one, still on the air */
    const char *p = text;
    if (g_ascii_strncasecmp(p, "TO:", 3) == 0) { p += 3; }
    while (*p == ' ') { p++; }
    const char *sp = strchr(p, ' ');
    char w[24];
    upper_word(p, sp ? (gsize)(sp - p) : strlen(p), w, sizeof w);
    if (!match(a, w)) { return; }
    g_strlcpy(m.to, w, sizeof m.to);
    g_strlcpy(m.via, c->to, sizeof m.via);
    body = sp ? sp + 1 : "";
  } else if (!strcmp(c->cmd, ">")) {
    char hops[8][20];
    gsize ends[8];
    const guint n = skim_js8_inbox_hops(text, hops, ends, G_N_ELEMENTS(hops));
    guint k = 0;
    while (k < n && !match(a, hops[k])) { k++; }
    if (k == n) { return; }
    g_strlcpy(m.to, hops[k], sizeof m.to);
    g_strlcpy(m.via, c->to, sizeof m.via);
    /* the text after its address: for a hop of the way the path still
     * ahead stays ("OK1XYZ>HELLO") */
    body = text + ends[k];
  } else {
    return;
  }
  g_strlcpy(m.from, c->from, sizeof m.from);
  g_strlcpy(m.cmd, c->cmd, sizeof m.cmd);
  while (*body == ' ') { body++; }
  g_strlcpy(m.text, body, sizeof m.text);
  g_strstrip(m.text);
  m.flags = flags | (c->trusted ? 0u : SKIM_JS8_INBOX_UNCONFIRMED);
  m.df = c->df;
  m.snr = c->snr;
  m.dial = c->dial;
  m.sub = c->sub;
  m.t_ms = c->first * c->period_ms;
  g_array_append_val(out, m);
}

static const Part *part_at(const Chan *c, gint64 s) {
  for (guint i = 0; i < c->np; i++) {
    if (c->part[i].slot == s) { return &c->part[i]; }
  }
  return NULL;
}

/* the checksum at the text's end: stripped; FALSE when it does not match */
static gboolean strip_checksum(GString *t) {
  const char *sp = strrchr(t->str, ' ');
  char got[4] = "", want[4];
  if (!sp || strlen(sp + 1) != 3) { return FALSE; }
  g_strlcpy(got, sp + 1, sizeof got);
  g_string_truncate(t, (gsize)(sp - t->str));
  skim_js8_checksum16(t->str, want);
  return strcmp(want, got) == 0;
}

/* The channel ends: whole (its last frame and every period between) or cut
 * (expired, taken by another transmission) — what it holds for the station. */
static void finish(SkimJs8Inbox *a, Chan *c, gboolean ending, GArray *out) {
  if (!c->head) {
    if (ending) { drop(a, c); }
    return;
  }
  if (c->single) {
    resolve(a, c, c->rest, 0, out);
    done(a, c);
    drop(a, c);
    return;
  }
  gint64 end = c->last;
  if (end < 0) {                                      /* no last frame: as far as any came */
    end = c->data0 - 1;
    for (guint i = 0; i < c->np; i++) { end = MAX(end, c->part[i].slot); }
  }
  gboolean whole = c->last >= 0;
  for (gint64 s = c->data0; whole && s <= c->last; s++) {
    const Part *p = part_at(c, s);
    whole = p && p->ok;
  }
  if (!whole && !ending) { return; }                  /* wait for the rest */
  GString *t = g_string_new(NULL);
  for (gint64 s = c->data0; s <= end; s++) {
    const Part *p = part_at(c, s);
    if (p && p->ok) {
      g_string_append(t, p->text);
    } else if (!t->len || !g_str_has_suffix(t->str, "…")) {
      g_string_append(t, "…");
    }
  }
  if (c->last < 0 && !g_str_has_suffix(t->str, "…")) { g_string_append(t, "…"); }   /* its end never came */
  g_strstrip(t->str);
  t->len = strlen(t->str);
  guint flags = whole ? 0u : SKIM_JS8_INBOX_PARTIAL;
  if (checksummed(c->cmd) && t->len) {
    if (whole) {
      if (!strip_checksum(t)) { flags |= SKIM_JS8_INBOX_CHECKSUM; }
    } else if (c->last >= 0) {
      strip_checksum(t);                              /* its end came: the checksum is there, unjudged */
    }
  }
  resolve(a, c, t->str, flags, out);
  g_string_free(t, TRUE);
  done(a, c);
  drop(a, c);
}

/* the header's own words after the addressee: "OK2ABC: OK1HRA SNR -12" → "SNR -12" */
static void head_rest(const SkimJs8Frame *f, char *out, gsize size) {
  const char *t = f->text;
  const gsize nf = strlen(f->from), nt = strlen(f->to);
  if (nf && strncmp(t, f->from, nf) == 0 && t[nf] == ':') { t += nf + 1; }
  while (*t == ' ') { t++; }
  if (nt && strncmp(t, f->to, nt) == 0) { t += nt; }
  g_strlcpy(out, t, size);
  g_strstrip(out);
}

/* The addressee and the command are known: is the channel wanted? */
static gboolean set_head(SkimJs8Inbox *a, Chan *c, const SkimJs8Frame *f) {
  g_strlcpy(c->to, f->to, sizeof c->to);
  g_strlcpy(c->cmd, f->cmd, sizeof c->cmd);
  head_rest(f, c->rest, sizeof c->rest);
  c->head = TRUE;
  if (!strcmp(c->cmd, "HEARTBEAT SNR")) { return FALSE; }   /* JS8Call's automatic answer */
  return match(a, c->to) || relayish(c->cmd);
}

void skim_js8_inbox_frame(SkimJs8Inbox *a, guint dial, guint sub, gint64 period_ms, gint64 t_ms, double df,
                          int snr, const char *raw, int type, const SkimJs8Frame *f, gboolean trusted,
                          GArray *out) {
  if (period_ms <= 0 || !a->match) { return; }
  const gint64 slot = t_ms / period_ms;
  Chan *c = find(a, dial, sub, df);
  if (type & SKIM_JS8_TYPE_FIRST) {
    if (c && c->first == slot) {                      /* its header again (merged: the other antenna) */
      c->trusted = c->trusted || (trusted && f->from[0] && f->from[0] != '<');
      return;
    }
    if (!c && was_done(a, dial, sub, slot, df)) { return; }   /* … of one already handed on */
    if (c) { finish(a, c, TRUE, out); }               /* a new transmission takes the channel */
    const gboolean directed = f->kind == SKIM_JS8_DIRECTED || f->kind == SKIM_JS8_COMPOUND_DIRECTED;
    const gboolean compound = f->kind == SKIM_JS8_COMPOUND && !(type & SKIM_JS8_TYPE_LAST);
    if (!directed && !compound) { return; }
    c = g_new0(Chan, 1);
    c->dial = dial;
    c->sub = sub;
    c->df = df;
    c->period_ms = period_ms;
    c->first = slot;
    c->data0 = slot + 1;
    c->last = -1;
    c->newest_ms = t_ms;
    c->snr = snr;
    c->trusted = trusted && f->from[0] && f->from[0] != '<';
    g_strlcpy(c->from, f->from[0] ? f->from : "<....>", sizeof c->from);
    if (directed && !set_head(a, c, f)) {
      done(a, c);                                     /* not for the station: its repeat neither */
      g_free(c);
      return;
    }
    g_ptr_array_add(a->chans, c);
    if (directed && (type & SKIM_JS8_TYPE_LAST)) {    /* the header alone: "SNR -12", "73" */
      c->single = TRUE;
      finish(a, c, TRUE, out);
    }
    return;
  }
  if (!c) { return; }
  if (!c->head) {
    /* a compound sender's pair: the addressee in the period after it */
    if (f->kind != SKIM_JS8_COMPOUND_DIRECTED || slot != c->first + 1) { return; }
    SkimJs8Frame g = *f;
    g_strlcpy(g.from, c->from, sizeof g.from);
    if (!set_head(a, c, &g)) {
      drop(a, c);
      return;
    }
    c->data0 = slot + 1;
    c->newest_ms = MAX(c->newest_ms, t_ms);
    c->snr = snr;
    if (type & SKIM_JS8_TYPE_LAST) {
      c->single = TRUE;
      finish(a, c, TRUE, out);
    }
    return;
  }
  if (f->kind != SKIM_JS8_DATA || slot < c->data0) { return; }
  if (part_at(c, slot)) { return; }                   /* the same period again (merged) */
  if (c->np == MAX_FRAMES) {
    finish(a, c, TRUE, out);
    return;
  }
  Part *p = &c->part[c->np++];
  p->slot = slot;
  p->snr = snr;
  p->ok = skim_js8_data_text(raw, type, a->jsc, p->text, sizeof p->text) && strlen(p->text) < sizeof p->text - 1;
  if (!p->ok) { p->text[0] = 0; }
  if (t_ms >= c->newest_ms) {
    c->newest_ms = t_ms;
    c->snr = snr;
  }
  if (type & SKIM_JS8_TYPE_LAST) { c->last = slot; }
  finish(a, c, FALSE, out);
}

guint skim_js8_inbox_expire(SkimJs8Inbox *a, gint64 now_ms, GArray *out) {
  guint n = 0;
  for (guint i = a->done->len; i-- > 0;) {
    if (g_array_index(a->done, Done, i).until_ms < now_ms) { g_array_remove_index(a->done, i); }
  }
  for (guint i = a->chans->len; i-- > 0;) {
    Chan *c = a->chans->pdata[i];
    if (now_ms - c->newest_ms > (TIMEOUT_PERIODS + 1) * c->period_ms) {
      finish(a, c, TRUE, out);
      n++;
    }
  }
  return n;
}
