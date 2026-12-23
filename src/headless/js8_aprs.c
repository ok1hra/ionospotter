/* js8_aprs — JS8's @APRSIS messages put together (see js8_aprs.h). WIFILT's
 * js8-protocol.js ActivityStore + assembledDirectedPayload and its
 * js8-aprs-gate.js rules. Copyright (C) 2026 Dan Pech OK1HRA. Part of
 * IonoSpotter. GPL-3.0-or-later. */
#include "js8_aprs.h"

#include <math.h>
#include <string.h>

#define MAX_FRAMES 24          /* a CMD of 67 characters is ~10 frames      */
#define TIMEOUT_PERIODS 4

typedef struct {
  gint64 slot;                 /* t_ms / period_ms                          */
  int    type, snr;
  char   text[80];
} Part;

typedef struct {
  guint    dial, sub;
  double   df;                 /* its first frame's                         */
  gint64   period_ms, newest_ms;
  gboolean head, trusted, bad; /* the directed frame came; its sender; a frame unreadable */
  char     from[20], cmd[8];
  gint64   first, last;        /* slots; last = -1 until the marked last frame */
  Part     part[MAX_FRAMES];
  guint    np;
} Chan;

struct _SkimJs8Aprs {
  const SkimJs8Jsc *jsc;
  GPtrArray *chans;
  SkimJs8AprsCounts n;
};

SkimJs8Aprs *skim_js8_aprs_new(const SkimJs8Jsc *jsc) {
  SkimJs8Aprs *a = g_new0(SkimJs8Aprs, 1);
  a->jsc = jsc;
  a->chans = g_ptr_array_new_with_free_func(g_free);
  return a;
}

void skim_js8_aprs_free(SkimJs8Aprs *a) {
  if (!a) { return; }
  g_ptr_array_unref(a->chans);
  g_free(a);
}

void skim_js8_aprs_counts(const SkimJs8Aprs *a, SkimJs8AprsCounts *c) { *c = a->n; }

/* the same channel: dial, submode, the frequency within 5 Hz (WIFILT rounds
 * to 5 Hz steps; a drifting station's frames stay within 5 Hz of the first) */
static Chan *find(SkimJs8Aprs *a, guint dial, guint sub, double df) {
  for (guint i = 0; i < a->chans->len; i++) {
    Chan *c = a->chans->pdata[i];
    if (c->dial == dial && c->sub == sub && fabs(c->df - df) <= 5) { return c; }
  }
  return NULL;
}

static void drop(SkimJs8Aprs *a, Chan *c) { g_ptr_array_remove_fast(a->chans, c); }

/* the message whole? Then its payload (assembledDirectedPayload) → out */
static void finish(SkimJs8Aprs *a, Chan *c, GArray *out) {
  if (!c->head || c->last < 0) { return; }
  for (gint64 s = c->first; s <= c->last; s++) {   /* every period between: else wait */
    gboolean have = FALSE;
    for (guint i = 0; i < c->np && !have; i++) { have = c->part[i].slot == s; }
    if (!have) { return; }
  }
  if (c->bad) {
    a->n.nojsc++;
    drop(a, c);
    return;
  }
  if (!c->trusted) {
    a->n.untrusted++;
    drop(a, c);
    return;
  }
  GString *t = g_string_new(NULL);
  int snr = 0;
  for (gint64 s = c->first + 1; s <= c->last; s++) {
    for (guint i = 0; i < c->np; i++) {
      if (c->part[i].slot == s) {
        g_string_append(t, c->part[i].text);
        snr = c->part[i].snr;
        break;
      }
    }
  }
  g_strstrip(t->str);
  t->len = strlen(t->str);
  /* CMD carries JS8Call's checksum16 after a space (Varicode's checksummed
   * commands; @APRSIS skips it only for MSG): "<payload> XYZ" */
  if (!strcmp(c->cmd, "CMD")) {
    const char *sp = strrchr(t->str, ' ');
    char got[4] = "", want[4];
    if (sp && strlen(sp + 1) == 3) {
      g_strlcpy(got, sp + 1, sizeof got);
      g_string_truncate(t, (gsize)(sp - t->str));
    }
    skim_js8_checksum16(t->str, want);
    if (!got[0] || strcmp(want, got) != 0) {
      a->n.checksum++;
      g_string_free(t, TRUE);
      drop(a, c);
      return;
    }
  }
  SkimJs8AprsMsg m = { 0 };
  g_strlcpy(m.from, c->from, sizeof m.from);
  g_strlcpy(m.cmd, c->cmd, sizeof m.cmd);
  g_strlcpy(m.payload, t->str, sizeof m.payload);
  m.df = c->df;
  m.snr = snr;
  m.dial = c->dial;
  m.sub = c->sub;
  m.t_ms = c->last * c->period_ms;
  g_array_append_val(out, m);
  a->n.whole++;
  g_string_free(t, TRUE);
  drop(a, c);
}

void skim_js8_aprs_frame(SkimJs8Aprs *a, guint dial, guint sub, gint64 period_ms, gint64 t_ms, double df,
                         int snr, const char *raw, int type, const SkimJs8Frame *f, gboolean trusted,
                         GArray *out) {
  if (period_ms <= 0) { return; }
  const gint64 slot = t_ms / period_ms;
  const gboolean head = (f->kind == SKIM_JS8_DIRECTED || f->kind == SKIM_JS8_COMPOUND_DIRECTED) &&
                        !strcmp(f->to, "@APRSIS") && (!strcmp(f->cmd, "GRID") || !strcmp(f->cmd, "CMD"));
  Chan *c = find(a, dial, sub, df);
  if (head && (type & SKIM_JS8_TYPE_FIRST)) {
    /* a new message takes the channel (WIFILT finalises the one before:
     * here it was not whole, so it goes) */
    if (c) { drop(a, c); }
    c = g_new0(Chan, 1);
    c->dial = dial;
    c->sub = sub;
    c->df = df;
    c->period_ms = period_ms;
    c->first = slot;
    c->last = -1;
    c->head = TRUE;
    c->trusted = trusted && f->from[0] && strcmp(f->from, "<....>") != 0;
    g_strlcpy(c->from, f->from, sizeof c->from);
    g_strlcpy(c->cmd, f->cmd, sizeof c->cmd);
    g_ptr_array_add(a->chans, c);
  } else if (!c) {
    return;                                    /* not an @APRSIS transmission */
  } else if (f->kind != SKIM_JS8_DATA || slot <= c->first) {
    if (type & SKIM_JS8_TYPE_FIRST) { drop(a, c); }   /* another message on the channel */
    return;
  }
  for (guint i = 0; i < c->np; i++) {
    if (c->part[i].slot == slot) { return; }   /* the same period again (merged) */
  }
  if (c->np == MAX_FRAMES) {
    drop(a, c);
    return;
  }
  Part *p = &c->part[c->np++];
  p->slot = slot;
  p->type = type;
  p->snr = snr;
  if (!head && !skim_js8_data_text(raw, type, a->jsc, p->text, sizeof p->text)) { c->bad = TRUE; }
  if (!head && strlen(p->text) >= sizeof p->text - 1) { c->bad = TRUE; }
  if (t_ms > c->newest_ms) { c->newest_ms = t_ms; }
  if (type & SKIM_JS8_TYPE_LAST) {
    if (head) {                                /* a message of the header alone: no payload */
      drop(a, c);
      return;
    }
    c->last = slot;
  }
  finish(a, c, out);
}

guint skim_js8_aprs_expire(SkimJs8Aprs *a, gint64 now_ms) {
  guint n = 0;
  for (guint i = a->chans->len; i-- > 0;) {
    Chan *c = a->chans->pdata[i];
    if (now_ms - c->newest_ms > (TIMEOUT_PERIODS + 1) * c->period_ms) {
      gboolean gap = c->last >= 0;
      if (gap) { a->n.gap++; } else { a->n.expired++; }
      g_ptr_array_remove_index_fast(a->chans, i);
      n++;
    }
  }
  return n;
}
