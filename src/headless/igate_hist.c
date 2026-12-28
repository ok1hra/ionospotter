/* igate_hist.c — how much the igate passed on, by the UTC day (igate_hist.h).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "igate_hist.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define DAY_S 86400
#define MAGIC "# ionospotter igate v1"
#define PMAGIC "# ionospotter igate packets v1"
#define PACKETS_REWRITE 1000             /* appended since the file was written anew */
#define TEXT_MAX_B 2048                  /* APRS-IS's line ends at 512; the JSON bodies stay under 1 kB */

typedef struct {
  gint64  day;                         /* unix s / 86400                     */
  guint64 n[SKIM_IGATE_SENT_N];
  gint64  last[SKIM_IGATE_SENT_N];     /* the day's last, unix s (0: none)   */
} Day;

enum { TO_APRS, TO_SONDEHUB, TO_OHFD, TO_N };   /* the services */

typedef struct {
  gint64 id;                           /* the frame's, 0: alone              */
  struct {
    gint64        t;                   /* unix s                             */
    SkimIgateSent kind;
    char         *text;                /* as it was sent: printable ASCII; NULL: not sent there */
  } to[TO_N];
} Message;

struct _SkimIgateHist {
  GMutex  lock;
  char   *path;                        /* NULL: not kept                     */
  gint64  since;
  GArray *d;                           /* Day, by day                        */
  GMutex  plock;                       /* the messages' file: one writer at a time (taken before lock) */
  char   *ppath;                       /* NULL: not kept                     */
  guint   pappended;
  GQueue  m;                           /* Message, the oldest first          */
};

/* the day's row, made in its place when there is none */
static Day *day_at(GArray *d, gint64 day) {
  guint i = d->len;
  while (i > 0 && g_array_index(d, Day, i - 1).day > day) { i--; }
  if (i == 0 || g_array_index(d, Day, i - 1).day != day) {
    const Day z = { .day = day };
    g_array_insert_val(d, i, z);
    return &g_array_index(d, Day, i);
  }
  return &g_array_index(d, Day, i - 1);
}

/* YYYY-MM-DD */
static void day_text(gint64 day, char out[11]) {
  GDateTime *t = g_date_time_new_from_unix_utc(day * DAY_S);
  char *s = t ? g_date_time_format(t, "%Y-%m-%d") : NULL;
  g_strlcpy(out, s ? s : "1970-01-01", 11);
  g_free(s);
  if (t) { g_date_time_unref(t); }
}

static gint64 day_of(const char *s) {
  int y, m, d;
  char end;
  if (sscanf(s, "%4d-%2d-%2d%c", &y, &m, &d, &end) != 3) { return -1; }
  GDateTime *t = g_date_time_new_utc(y, m, d, 0, 0, 0);
  if (!t) { return -1; }
  const gint64 r = g_date_time_to_unix(t) / DAY_S;
  g_date_time_unref(t);
  return r;
}

static void line_of(GString *o, const Day *x) {
  char day[11];
  day_text(x->day, day);
  g_string_append(o, day);
  for (guint k = 0; k < SKIM_IGATE_SENT_N; k++) { g_string_append_printf(o, "\t%" G_GUINT64_FORMAT, x->n[k]); }
  for (guint k = 0; k < SKIM_IGATE_SENT_N; k++) { g_string_append_printf(o, "\t%" G_GINT64_FORMAT, x->last[k]); }
  g_string_append_c(o, '\n');
}

/* a line a day (at the start; the file's own appends are many) */
static gboolean rewrite(SkimIgateHist *h) {
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, MAGIC "\tsince\t%" G_GINT64_FORMAT "\n", h->since);
  g_string_append(o, "# UTC day\taprs_ohf\taprs_js8\tsondehub\tohfd\tohfd_had\tthe last of each, unix s …\n");
  for (guint i = 0; i < h->d->len; i++) { line_of(o, &g_array_index(h->d, Day, i)); }
  GError *e = NULL;
  const gboolean ok = g_file_set_contents(h->path, o->str, (gssize)o->len, &e);
  if (!ok) {
    g_warning("igate: %s: %s — what is sent is not kept", h->path, e->message);
    g_error_free(e);
  }
  g_string_free(o, TRUE);
  return ok;
}

static void load(SkimIgateHist *h, const char *txt) {
  char **ln = g_strsplit(txt, "\n", -1);
  const char *s = strstr(ln[0] ? ln[0] : "", "\tsince\t");
  const gint64 since = s ? g_ascii_strtoll(s + 7, NULL, 10) : 0;
  for (guint i = 0; ln[i] && ln[i + 1]; i++) {   /* the last piece has no newline: torn, or empty */
    if (!ln[i][0] || ln[i][0] == '#') { continue; }
    char **f = g_strsplit(ln[i], "\t", -1);
    const gint64 day = g_strv_length(f) == 1 + 2 * SKIM_IGATE_SENT_N ? day_of(f[0]) : -1;
    if (day >= 0) {
      Day *x = day_at(h->d, day);
      for (guint k = 0; k < SKIM_IGATE_SENT_N; k++) {   /* a day's counts only grow: the highest */
        x->n[k] = MAX(x->n[k], g_ascii_strtoull(f[1 + k], NULL, 10));
        x->last[k] = MAX(x->last[k], g_ascii_strtoll(f[1 + SKIM_IGATE_SENT_N + k], NULL, 10));
      }
    }
    g_strfreev(f);
  }
  g_strfreev(ln);
  if (since > 0) { h->since = since; }
  if (h->d->len) { h->since = MIN(h->since, (g_array_index(h->d, Day, 0).day + 1) * DAY_S - 1); }
}

/* ---- the messages ---- */

static guint service_of(SkimIgateSent kind) {
  return kind == SKIM_IGATE_SENT_APRS_OHF || kind == SKIM_IGATE_SENT_APRS_JS8 ? TO_APRS
       : kind == SKIM_IGATE_SENT_SONDEHUB ? TO_SONDEHUB : TO_OHFD;
}

static void message_free(gpointer p) {
  Message *m = p;
  for (guint i = 0; i < TO_N; i++) { g_free(m->to[i].text); }
  g_free(m);
}

/* one line as the file and the page take it: printable ASCII, no tab */
static char *clean_text(const char *s) {
  char *o = g_strndup(s, TEXT_MAX_B);
  for (char *p = o; *p; p++) { if ((guchar)*p < 0x20 || (guchar)*p > 0x7e) { *p = ' '; } }
  return o;
}

/* text (taken) into its message, a new one when no service has had it; then
 * those no longer among the last of any service go */
static void message_push(SkimIgateHist *h, SkimIgateSent kind, gint64 id, gint64 t_s, char *text) {
  const guint to = service_of(kind);
  Message *m = NULL;
  for (GList *l = h->m.tail; l && id && !m; l = l->prev) {
    Message *x = l->data;
    if (x->id == id && !x->to[to].text) { m = x; }
  }
  if (!m) {
    m = g_new0(Message, 1);
    m->id = id;
    g_queue_push_tail(&h->m, m);
  }
  m->to[to].t = t_s;
  m->to[to].kind = kind;
  m->to[to].text = text;
  guint n[TO_N] = { 0 };
  for (GList *l = h->m.tail, *prev; l; l = prev) {
    prev = l->prev;
    const Message *x = l->data;
    gboolean keep = FALSE;
    for (guint i = 0; i < TO_N; i++) { keep |= x->to[i].text && ++n[i] <= SKIM_IGATE_MESSAGES; }
    if (!keep) {
      message_free(l->data);
      g_queue_delete_link(&h->m, l);
    }
  }
}

/* (an older version reads "kind id" as the kind and passes over the kinds it
 * does not know: an update taken back loses nothing it had) */
static void text_line(GString *o, SkimIgateSent kind, gint64 id, gint64 t_s, const char *text) {
  g_string_append_printf(o, "%" G_GINT64_FORMAT "\t%d %" G_GINT64_FORMAT "\t%s\n", t_s, (int)kind, id, text);
}

/* the newest alone, written anew (plock held, or nobody else there yet) */
static void messages_rewrite(SkimIgateHist *h) {
  GString *o = g_string_new(PMAGIC "\n# unix s\tkind (0 APRS-IS from OHF, 1 from JS8, 2 SondeHub, 3 ohfd.org, 4 it had it)"
                            " and the message's id\tas it was sent\n");
  g_mutex_lock(&h->lock);
  for (GList *l = h->m.head; l; l = l->next) {
    const Message *m = l->data;
    for (guint i = 0; i < TO_N; i++) {
      if (m->to[i].text) { text_line(o, m->to[i].kind, m->id, m->to[i].t, m->to[i].text); }
    }
  }
  g_mutex_unlock(&h->lock);
  GError *e = NULL;
  if (!g_file_set_contents(h->ppath, o->str, (gssize)o->len, &e)) {
    g_warning("igate: %s: %s — the messages are not kept", h->ppath, e->message);
    g_error_free(e);
    g_clear_pointer(&h->ppath, g_free);
  }
  h->pappended = 0;
  g_string_free(o, TRUE);
}

static void messages_open(SkimIgateHist *h, const char *path) {
  char *dir = g_path_get_dirname(path), *txt = NULL;
  h->ppath = g_build_filename(dir, "igate-packets.tsv", NULL);
  g_free(dir);
  GError *e = NULL;
  if (!g_file_get_contents(h->ppath, &txt, NULL, &e)) {
    if (!g_error_matches(e, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {   /* there, but not to be read: left alone */
      g_warning("igate: %s — the messages are not kept", e->message);
      g_clear_pointer(&h->ppath, g_free);
    }
    g_error_free(e);
    return;                                      /* none yet: made with the first message */
  }
  char **ln = g_strsplit(txt, "\n", -1);
  for (guint i = 0; ln[i] && ln[i + 1]; i++) {   /* the last piece has no newline: torn, or empty */
    if (!ln[i][0] || ln[i][0] == '#') { continue; }
    char **f = g_strsplit(ln[i], "\t", 3);
    const gint64 t = g_strv_length(f) == 3 ? g_ascii_strtoll(f[0], NULL, 10) : 0;
    char *end = NULL;
    const gint64 k = t > 0 ? g_ascii_strtoll(f[1], &end, 10) : -1;
    if (k >= 0 && k < SKIM_IGATE_SENT_N && end != f[1] && f[2][0]) {   /* before 2026-12-28 no id: 0 */
      message_push(h, (SkimIgateSent)k, MAX(0, g_ascii_strtoll(end, NULL, 10)), t, clean_text(f[2]));
    }
    g_strfreev(f);
  }
  g_strfreev(ln);
  g_free(txt);
  messages_rewrite(h);
}

void skim_igate_hist_message(SkimIgateHist *h, SkimIgateSent kind, gint64 id, gint64 t_s, const char *text) {
  if (!h || !text || !*text || t_s <= 0 || (guint)kind >= SKIM_IGATE_SENT_N) { return; }
  id = MAX(id, 0);
  char *own = clean_text(text);
  GString *o = g_string_new(NULL);
  text_line(o, kind, id, t_s, own);
  g_mutex_lock(&h->plock);
  g_mutex_lock(&h->lock);
  message_push(h, kind, id, t_s, own);
  g_mutex_unlock(&h->lock);
  if (h->ppath) {
    if (h->pappended >= PACKETS_REWRITE || !g_file_test(h->ppath, G_FILE_TEST_EXISTS)) {
      messages_rewrite(h);                     /* it holds this one too */
    } else {
      const int fd = g_open(h->ppath, O_WRONLY | O_APPEND | O_CLOEXEC, 0644);
      if (fd < 0 || write(fd, o->str, o->len) != (gssize)o->len) {
        g_warning("igate: %s: %s", h->ppath, g_strerror(errno));
      }
      if (fd >= 0) { close(fd); }
      h->pappended++;
    }
  }
  g_mutex_unlock(&h->plock);
  g_string_free(o, TRUE);
}

/* how much of a packet's line a visitor from outside gets: a message
 * (SRC>PATH::ADDRESSEE:text) up to its text, anything else whole */
static gsize public_len(const char *line) {
  const char *c = strchr(line, ':');
  if (!c || c[1] != ':') { return strlen(line); }
  const char *e = strchr(c + 2, ':');
  return e ? (gsize)(e - line) + 1 : (gsize)(c - line) + 2;
}

SkimIgateHist *skim_igate_hist_open(const char *path, gint64 now_s) {
  SkimIgateHist *h = g_new0(SkimIgateHist, 1);
  g_mutex_init(&h->lock);
  g_mutex_init(&h->plock);
  g_queue_init(&h->m);
  h->path = g_strdup(path);
  h->since = now_s;
  h->d = g_array_new(FALSE, TRUE, sizeof(Day));
  char *txt = NULL;
  GError *e = NULL;
  if (g_file_get_contents(path, &txt, NULL, &e)) {
    if (g_str_has_prefix(txt, MAGIC "\t")) {
      load(h, txt);
    } else if (*txt) {
      char *old = g_strconcat(path, ".old", NULL);
      g_warning("igate: %s is not this version's: kept as %s, counting anew", path, old);
      if (g_rename(path, old) != 0) { g_clear_pointer(&h->path, g_free); }
      g_free(old);
    }
    g_free(txt);
  } else {
    if (!g_error_matches(e, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {   /* there, but not to be read: left alone */
      g_warning("igate: %s — what is sent is not kept", e->message);
      g_clear_pointer(&h->path, g_free);
    }
    g_error_free(e);
  }
  if (h->path && !rewrite(h)) { g_clear_pointer(&h->path, g_free); }
  messages_open(h, path);
  return h;
}

void skim_igate_hist_free(SkimIgateHist *h) {
  if (!h) { return; }
  g_array_unref(h->d);
  g_free(h->path);
  g_queue_clear_full(&h->m, message_free);
  g_free(h->ppath);
  g_mutex_clear(&h->plock);
  g_mutex_clear(&h->lock);
  g_free(h);
}

void skim_igate_hist_add(SkimIgateHist *h, SkimIgateSent kind, gint64 t_s) {
  if (!h || (guint)kind >= SKIM_IGATE_SENT_N || t_s < 0) { return; }
  GString *o = g_string_new(NULL);
  g_mutex_lock(&h->lock);
  Day *x = day_at(h->d, t_s / DAY_S);
  x->n[kind]++;
  x->last[kind] = MAX(x->last[kind], t_s);
  line_of(o, x);
  g_mutex_unlock(&h->lock);
  if (h->path) {                               /* one write(): two senders' lines never mix */
    const int fd = g_open(h->path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0 || write(fd, o->str, o->len) != (gssize)o->len) {
      g_warning("igate: %s: %s", h->path, g_strerror(errno));
    }
    if (fd >= 0) { close(fd); }
  }
  g_string_free(o, TRUE);
}

void skim_igate_hist_json(SkimIgateHist *h, GString *o, gboolean pub) {
  if (!h) { return; }
  guint64 n[SKIM_IGATE_SENT_N] = { 0 };
  gint64 last[SKIM_IGATE_SENT_N] = { 0 };
  g_mutex_lock(&h->lock);
  for (guint i = 0; i < h->d->len; i++) {
    const Day *x = &g_array_index(h->d, Day, i);
    for (guint k = 0; k < SKIM_IGATE_SENT_N; k++) {
      n[k] += x->n[k];
      last[k] = MAX(last[k], x->last[k]);
    }
  }
  g_string_append_printf(o, ",\"igate\":{\"since\":%" G_GINT64_FORMAT ",\"total\":[", h->since);
  for (guint k = 0; k < SKIM_IGATE_SENT_N; k++) { g_string_append_printf(o, "%s%" G_GUINT64_FORMAT, k ? "," : "", n[k]); }
  g_string_append(o, "],\"last\":[");
  for (guint k = 0; k < SKIM_IGATE_SENT_N; k++) {
    if (last[k]) {
      g_string_append_printf(o, "%s%" G_GINT64_FORMAT, k ? "," : "", last[k]);
    } else {
      g_string_append(o, k ? ",null" : "null");
    }
  }
  g_string_append(o, "],\"days\":[");
  const guint nd = MIN(h->d->len, SKIM_IGATE_HIST_DAYS);
  for (guint i = 0; i < nd; i++) {
    const Day *x = &g_array_index(h->d, Day, h->d->len - 1 - i);
    char day[11];
    day_text(x->day, day);
    g_string_append_printf(o, "%s[\"%s\"", i ? "," : "", day);
    for (guint k = 0; k < SKIM_IGATE_SENT_N; k++) { g_string_append_printf(o, ",%" G_GUINT64_FORMAT, x->n[k]); }
    g_string_append_c(o, ']');
  }
  g_string_append(o, "],\"messages\":[");
  for (GList *l = h->m.tail; l; l = l->prev) {
    const Message *m = l->data;
    gint64 t = 0;                                /* when the first of the services got it */
    for (guint i = 0; i < TO_N; i++) { if (m->to[i].text && (!t || m->to[i].t < t)) { t = m->to[i].t; } }
    g_string_append_printf(o, "%s[%" G_GINT64_FORMAT, l->next ? "," : "", t);
    for (guint i = 0; i < TO_N; i++) {
      const char *x = m->to[i].text;
      if (!x) { continue; }
      g_string_append_printf(o, ",[%d,\"", (int)m->to[i].kind);
      const gsize nx = pub && i == TO_APRS ? public_len(x) : strlen(x);
      for (gsize k = 0; k < nx; k++) {           /* printable ASCII (clean_text) */
        if (x[k] == '"' || x[k] == '\\') { g_string_append_c(o, '\\'); }
        g_string_append_c(o, x[k]);
      }
      g_string_append(o, "\"]");
    }
    g_string_append_c(o, ']');
  }
  g_string_append(o, "]}");
  g_mutex_unlock(&h->lock);
}
