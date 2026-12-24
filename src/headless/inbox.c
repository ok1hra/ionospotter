/* inbox.c — the messages to the station's own call (see inbox.h).
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later. */
#include "headless/inbox.h"

#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

#include "headless/json.h"

typedef struct {
  guint64  id;
  gint64   t, t_last;
  char     mode[8], band[12];
  double   freq;
  int      snr;
  char     from[24], to[24], via[24], kind[24];
  guint    flags;
  gboolean merge;                 /* a link's chat: pieces may still come */
  char    *text, *file;
} Rec;

struct _SkimHdInbox {
  GMutex     lock;
  char      *path;
  GStrv      calls;               /* upper-cased, checked                 */
  GPtrArray *recs;                /* oldest first                         */
  guint64    next_id;
};

static void rec_free(gpointer p) {
  Rec *r = p;
  g_free(r->text);
  g_free(r->file);
  g_free(r);
}

/* ---- calls --------------------------------------------------------------------- */

static void upper_into(const char *in, char *out, gsize size) {
  gsize k = 0;
  while (*in == ' ') { in++; }
  for (; *in && k + 1 < size; in++) { out[k++] = g_ascii_toupper(*in); }
  out[k] = 0;
  g_strstrip(out);
}

/* a call's station: any -SSID gone (OHF's OK1HRA-7), then its longest
 * /-part (OK1HRA/P, OL/OK1HRA → OK1HRA; the first of equal ones) */
static void base_call(const char *in, char *out, gsize size) {
  char c[32];
  upper_into(in, c, sizeof c);
  char *dash = strrchr(c, '-');
  if (dash && dash[1]) {
    gboolean digits = strlen(dash + 1) <= 2;
    for (const char *p = dash + 1; *p && digits; p++) { digits = g_ascii_isdigit(*p); }
    if (digits) { *dash = 0; }
  }
  const char *best = "", *p = c;
  gsize bn = 0;
  while (*p) {
    const char *e = strchr(p, '/');
    const gsize n = e ? (gsize)(e - p) : strlen(p);
    if (n > bn) {
      best = p;
      bn = n;
    }
    if (!e) { break; }
    p = e + 1;
  }
  g_strlcpy(out, best, MIN(size, bn + 1));
}

gboolean skim_hd_inbox_call_match(const char *watched, const char *call) {
  if (!watched || !call) { return FALSE; }
  char w[32], c[32];
  upper_into(watched, w, sizeof w);
  upper_into(call, c, sizeof c);
  if (!w[0] || !c[0]) { return FALSE; }
  if (w[0] == '@' || w[0] == '#') { return strcmp(w, c) == 0; }   /* a group: itself only */
  if (c[0] == '@' || c[0] == '#' || c[0] == '<') { return FALSE; }
  char bw[32], bc[32];
  base_call(w, bw, sizeof bw);
  base_call(c, bc, sizeof bc);
  return bw[0] && strcmp(bw, bc) == 0;
}

gboolean skim_hd_inbox_match(SkimHdInbox *ib, const char *call) {
  if (!ib || !call || !call[0]) { return FALSE; }
  for (char **w = ib->calls; w && *w; w++) {     /* immutable after new: no lock */
    if (skim_hd_inbox_call_match(*w, call)) { return TRUE; }
  }
  return FALSE;
}

/* ---- the file ------------------------------------------------------------------ */

static const char *dash(const char *s) { return s && s[0] ? s : "-"; }
static const char *undash(const char *s) { return s && strcmp(s, "-") ? s : ""; }

/* one line a message: id t t_last mode band freq snr from to via kind flags
 * merge text(b64) file(b64) — TABs only between the fields */
static void save(SkimHdInbox *ib) {               /* lock held */
  if (!ib->path) { return; }
  /* the last id given goes with them: deleted messages' ids are never given
   * again (a browser counts what is newer than the newest it showed) */
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "# ionospotter inbox v1 next=%" G_GUINT64_FORMAT "\n", ib->next_id);
  for (guint i = 0; i < ib->recs->len; i++) {
    const Rec *r = ib->recs->pdata[i];
    char *t64 = r->text && r->text[0] ? g_base64_encode((const guchar *)r->text, strlen(r->text)) : g_strdup("-");
    char *f64 = r->file && r->file[0] ? g_base64_encode((const guchar *)r->file, strlen(r->file)) : g_strdup("-");
    char fq[32];
    g_ascii_formatd(fq, sizeof fq, "%.0f", r->freq);
    g_string_append_printf(o, "%" G_GUINT64_FORMAT "\t%" G_GINT64_FORMAT "\t%" G_GINT64_FORMAT "\t%s\t%s\t%s\t%d\t%s\t%s\t%s\t%s\t%u\t%d\t%s\t%s\n",
                           r->id, r->t, r->t_last, dash(r->mode), dash(r->band), fq, r->snr, dash(r->from), dash(r->to),
                           dash(r->via), dash(r->kind), r->flags, r->merge ? 1 : 0, t64, f64);
    g_free(t64);
    g_free(f64);
  }
  char *dir = g_path_get_dirname(ib->path);
  g_mkdir_with_parents(dir, 0700);
  g_free(dir);
  GError *e = NULL;
  if (!g_file_set_contents_full(ib->path, o->str, (gssize)o->len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, &e)) {
    g_warning("inbox: %s", e->message);
    g_error_free(e);
  } else {
    g_chmod(ib->path, 0600);                     /* GLib keeps a file's mode of before: the messages are the station's */
  }
  g_string_free(o, TRUE);
}

static char *unb64(const char *s) {
  if (!s || !strcmp(s, "-")) { return g_strdup(""); }
  gsize n = 0;
  guchar *b = g_base64_decode(s, &n);
  char *v = g_utf8_make_valid((const char *)b, (gssize)n);
  g_free(b);
  return v;
}

static void load(SkimHdInbox *ib) {
  char *text = NULL;
  if (!ib->path || !g_file_get_contents(ib->path, &text, NULL, NULL)) { return; }
  char **lines = g_strsplit(text, "\n", -1);
  for (char **l = lines; *l; l++) {
    if (g_str_has_prefix(*l, "# ionospotter inbox v1 next=")) {
      ib->next_id = MAX(ib->next_id, g_ascii_strtoull(*l + strlen("# ionospotter inbox v1 next="), NULL, 10));
    }
    if (!**l || **l == '#') { continue; }
    char **f = g_strsplit(*l, "\t", -1);
    if (g_strv_length(f) >= 15) {
      Rec *r = g_new0(Rec, 1);
      r->id = g_ascii_strtoull(f[0], NULL, 10);
      r->t = g_ascii_strtoll(f[1], NULL, 10);
      r->t_last = g_ascii_strtoll(f[2], NULL, 10);
      g_strlcpy(r->mode, undash(f[3]), sizeof r->mode);
      g_strlcpy(r->band, undash(f[4]), sizeof r->band);
      r->freq = g_ascii_strtod(f[5], NULL);
      r->snr = atoi(f[6]);
      g_strlcpy(r->from, undash(f[7]), sizeof r->from);
      g_strlcpy(r->to, undash(f[8]), sizeof r->to);
      g_strlcpy(r->via, undash(f[9]), sizeof r->via);
      g_strlcpy(r->kind, undash(f[10]), sizeof r->kind);
      r->flags = (guint)g_ascii_strtoull(f[11], NULL, 10);
      r->merge = atoi(f[12]) != 0;
      r->text = unb64(f[13]);
      r->file = unb64(f[14]);
      if (r->id && r->text[0]) {
        g_ptr_array_add(ib->recs, r);
        ib->next_id = MAX(ib->next_id, r->id);
      } else {
        rec_free(r);
      }
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(text);
  while (ib->recs->len > SKIM_HD_INBOX_MAX) { g_ptr_array_remove_index(ib->recs, 0); }
}

SkimHdInbox *skim_hd_inbox_new(const char *path, const char *const *calls) {
  SkimHdInbox *ib = g_new0(SkimHdInbox, 1);
  g_mutex_init(&ib->lock);
  ib->path = g_strdup(path);
  GPtrArray *c = g_ptr_array_new();
  for (const char *const *w = calls; w && *w && c->len < SKIM_HD_INBOX_CALLS; w++) {
    char ok[32];
    if (skim_hd_inbox_call_ok(*w, ok, sizeof ok)) { g_ptr_array_add(c, g_strdup(ok)); }
  }
  g_ptr_array_add(c, NULL);
  ib->calls = (GStrv)g_ptr_array_free(c, FALSE);
  ib->recs = g_ptr_array_new_with_free_func(rec_free);
  load(ib);
  if (ib->path && g_file_test(ib->path, G_FILE_TEST_IS_REGULAR)) { g_chmod(ib->path, 0600); }   /* the station's, whoever wrote it */
  return ib;
}

void skim_hd_inbox_free(SkimHdInbox *ib) {
  if (!ib) { return; }
  g_ptr_array_unref(ib->recs);
  g_strfreev(ib->calls);
  g_free(ib->path);
  g_mutex_clear(&ib->lock);
  g_free(ib);
}

/* ---- messages ------------------------------------------------------------------ */

/* valid UTF-8, no control characters but the line feed, ≤ SKIM_HD_INBOX_TEXT */
static char *clean_text(const char *in) {
  char *v = g_utf8_make_valid(in ? in : "", -1);
  for (char *p = v; *p; p++) {
    if ((guchar)*p < 0x20 && *p != '\n') { *p = ' '; }
    else if (*p == 0x7f) { *p = ' '; }
  }
  if (strlen(v) > SKIM_HD_INBOX_TEXT) {
    char *cut = g_utf8_find_prev_char(v, v + SKIM_HD_INBOX_TEXT);
    if (cut) { *cut = 0; }
  }
  return v;
}

static gboolean same_station(const char *a, const char *b) {
  return !g_strcmp0(a, b) || skim_hd_inbox_call_match(a, b);
}

guint64 skim_hd_inbox_add(SkimHdInbox *ib, const SkimHdInboxIn *m) {
  if (!ib || !m || !skim_hd_inbox_match(ib, m->to) || !m->text || !m->text[0]) { return 0; }
  char *text = clean_text(m->text);
  if (!m->merge) { g_strstrip(text); }           /* a chat's piece keeps its spaces: "Hello " + "Dan" */
  gboolean blank = TRUE;
  for (const char *p = text; *p && blank; p++) { blank = g_ascii_isspace(*p); }
  if (blank) {
    g_free(text);
    return 0;
  }
  const char *mode = m->mode ? m->mode : "";
  const char *kind = m->kind ? m->kind : "";
  char from[24], to[24];
  upper_into(m->from ? m->from : "", from, sizeof from);
  upper_into(m->to, to, sizeof to);
  g_mutex_lock(&ib->lock);
  guint64 id = 0;
  Rec *last = ib->recs->len ? ib->recs->pdata[ib->recs->len - 1] : NULL;
  if (m->merge && last && last->merge && !strcmp(last->mode, mode) && !strcmp(last->from, from) &&
      !strcmp(last->to, to) && !strcmp(last->kind, kind) && m->t - last->t_last <= SKIM_HD_INBOX_MERGE_S &&
      strlen(last->text) + strlen(text) <= SKIM_HD_INBOX_TEXT) {
    /* the next piece of a link's chat: one message, new again */
    char *joined = g_strconcat(last->text, text, NULL);
    g_free(last->text);
    last->text = joined;
    last->t_last = MAX(last->t_last, m->t);
    last->flags |= m->flags;
    last->id = id = ++ib->next_id;
    save(ib);
    g_mutex_unlock(&ib->lock);
    g_free(text);
    return id;
  }
  for (guint i = ib->recs->len; i-- > 0;) {         /* the same text again (a repeat, another antenna) */
    const Rec *r = ib->recs->pdata[i];
    if (m->t - r->t_last > SKIM_HD_INBOX_DUP_S) { break; }
    if (!strcmp(r->mode, mode) && !strcmp(r->from, from) && same_station(r->to, to) && !strcmp(r->text, text)) {
      g_mutex_unlock(&ib->lock);
      g_free(text);
      return 0;
    }
  }
  Rec *r = g_new0(Rec, 1);
  r->id = id = ++ib->next_id;
  r->t = r->t_last = m->t;
  g_strlcpy(r->mode, mode, sizeof r->mode);
  g_strlcpy(r->band, m->band ? m->band : "", sizeof r->band);
  r->freq = m->freq_hz;
  r->snr = m->snr;
  g_strlcpy(r->from, from, sizeof r->from);
  g_strlcpy(r->to, to, sizeof r->to);
  upper_into(m->via ? m->via : "", r->via, sizeof r->via);
  g_strlcpy(r->kind, kind, sizeof r->kind);
  r->flags = m->flags;
  r->merge = m->merge;
  r->text = text;
  r->file = g_strdup(m->file && m->file[0] ? m->file : "");
  g_ptr_array_add(ib->recs, r);
  while (ib->recs->len > SKIM_HD_INBOX_MAX) { g_ptr_array_remove_index(ib->recs, 0); }
  save(ib);
  g_mutex_unlock(&ib->lock);
  return id;
}

gboolean skim_hd_inbox_delete(SkimHdInbox *ib, guint64 id) {
  if (!ib) { return FALSE; }
  g_mutex_lock(&ib->lock);
  gboolean any = FALSE;
  for (guint i = ib->recs->len; i-- > 0;) {
    const Rec *r = ib->recs->pdata[i];
    if (!id || r->id == id) {
      g_ptr_array_remove_index(ib->recs, i);
      any = TRUE;
    }
  }
  if (any) { save(ib); }
  g_mutex_unlock(&ib->lock);
  return any;
}

/* ---- JSON ---------------------------------------------------------------------- */

static void calls_json(GString *o, const SkimHdInbox *ib) {
  g_string_append(o, "\"calls\":[");
  for (char **w = ib->calls; w && *w; w++) {
    g_string_append_printf(o, "%s\"", w == ib->calls ? "" : ",");
    skim_json_append(o, *w);
    g_string_append_c(o, '"');
  }
  g_string_append_c(o, ']');
}

static void str_field(GString *o, const char *key, const char *v) {
  g_string_append_printf(o, ",\"%s\":\"", key);
  skim_json_append(o, v);
  g_string_append_c(o, '"');
}

char *skim_hd_inbox_json(SkimHdInbox *ib, guint64 after, guint limit, gboolean manager) {
  GString *o = g_string_new("{");
  calls_json(o, ib);
  g_mutex_lock(&ib->lock);
  const Rec *nl = ib->recs->len ? ib->recs->pdata[ib->recs->len - 1] : NULL;
  g_string_append_printf(o, ",\"n\":%u,\"last\":%" G_GUINT64_FORMAT ",\"msgs\":[", ib->recs->len, nl ? nl->id : 0);
  guint k = 0;
  for (guint i = ib->recs->len; i-- > 0 && (!limit || k < limit);) {
    const Rec *r = ib->recs->pdata[i];
    if (r->id <= after) { break; }
    char fq[32];
    g_ascii_formatd(fq, sizeof fq, "%.0f", r->freq);
    g_string_append_printf(o, "%s{\"id\":%" G_GUINT64_FORMAT ",\"t\":%" G_GINT64_FORMAT ",\"t_last\":%" G_GINT64_FORMAT
                           ",\"freq\":%s,\"snr\":%d", k ? "," : "", r->id, r->t, r->t_last, fq, r->snr);
    str_field(o, "mode", r->mode);
    str_field(o, "band", r->band);
    str_field(o, "from", r->from);
    str_field(o, "to", r->to);
    str_field(o, "via", r->via);
    str_field(o, "kind", r->kind);
    str_field(o, "text", r->text);
    g_string_append(o, ",\"flags\":[");
    static const char *const FN[] = { "partial", "checksum", "unconfirmed", "incomplete" };
    guint nf = 0;
    for (guint b = 0; b < G_N_ELEMENTS(FN); b++) {
      if (r->flags & (1u << b)) { g_string_append_printf(o, "%s\"%s\"", nf++ ? "," : "", FN[b]); }
    }
    g_string_append_c(o, ']');
    if (r->file && r->file[0]) {
      if (manager) { str_field(o, "file", r->file); } else { g_string_append(o, ",\"file\":true"); }
    }
    g_string_append_c(o, '}');
    k++;
  }
  g_mutex_unlock(&ib->lock);
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

char *skim_hd_inbox_status_json(SkimHdInbox *ib) {
  GString *o = g_string_new("{");
  calls_json(o, ib);
  g_mutex_lock(&ib->lock);
  const Rec *r = ib->recs->len ? ib->recs->pdata[ib->recs->len - 1] : NULL;
  g_string_append_printf(o, ",\"n\":%u,\"last\":%" G_GUINT64_FORMAT ",\"last_t\":%" G_GINT64_FORMAT, ib->recs->len,
                         r ? r->id : 0, r ? r->t_last : 0);
  str_field(o, "last_from", r ? r->from : "");
  str_field(o, "last_mode", r ? r->mode : "");
  g_mutex_unlock(&ib->lock);
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}
