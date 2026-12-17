/* extcmp.c — see extcmp.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "extcmp.h"

#include <gio/gio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RBN_HOST   "telnet.reversebeacon.net"
#define RBN_PORT   7000
#define JUDGE_S    1800           /* a spot is judged 30 min after it          */
#define LINK_PRE_S 600            /* … the RBN link up since 10 min before it  */
#define EP_GAP_S   1200           /* an episode: spots under 20 min apart      */
#define HOUR_DONE_S (3600 + EP_GAP_S + JUDGE_S)   /* an hour is summed then     */
#define CONF_KHZ   1.0
#define CONF_S     1800
#define BUST_KHZ   1.0
#define BUST_S     900
#define HELD_KHZ   0.3
#define HELD_S     180
#define RBN_KEEP_S 3700
#define RBN_MAX    300000
#define KEEP_DAYS  90
#define SAVE_S     300            /* the state on disk: every 5 min and at the end */
#define RESUME_S   600            /* … taken back by a start within 10 min        */
#define RESUME_LINK_S 120         /* the RBN link one, if back within 2 min        */
#define NMODES     2

enum { F_CONF = 1, F_BUST = 2, F_HELD = 4 };

static const char *const MODE[NMODES] = { "CW", "RTTY" };

static int mode_ix(const char *m) {
  for (int i = 0; i < NMODES; i++) {
    if (m && g_ascii_strcasecmp(m, MODE[i]) == 0) { return i; }
  }
  return -1;
}

typedef struct {
  gint64 t;
  double khz;
  char   call[16], spotter[16];
  guint8 mode;
} Rbn;

typedef struct {
  char   key[64];
  char   band[8], call[16];
  guint8 mode, xi;
  gint8  role;
  gint64 first, last, hour;
  guint8 flags;
  guint  npend, njudged;
  gboolean counted;
} Ep;

typedef struct {
  gint64 t;
  double khz;
  Ep    *ep;
} Pend;

typedef struct {
  gint64 hour;
  guint8 mode;
  gint8  role;
  char   band[8], x[16];
  guint  v[7];                    /* eps conf held bust unconf found basis */
} Row;

/* the extractors a mode was set to run, from t on (extcmp-roles.tsv): the
 * first line of a mode says only "since then at least" */
typedef struct {
  gint64   t;
  guint8   mode;
  gboolean first;
  char     fam[3][16];            /* in use, shadow 1, shadow 2 ("" = none) */
} RoleEnt;

struct _SkimHdExtcmp {
  GMutex     lock;
  char      *path, *call, *host;
  guint16    port;
  GThread   *thread;
  volatile gint stop;
  gint64     link_since;          /* 0 = the RBN link is down              */
  gboolean   link_fixed;          /* a gate drives it                      */
  guint64    rbn_n;
  GArray    *rbn;                 /* Rbn, in arrival order                  */
  GQueue     pend;                /* Pend*, in time order                   */
  GPtrArray *eps;                 /* Ep* (owned)                            */
  GHashTable *cur;                /* key → its episode now                  */
  GPtrArray *xnames;              /* extractor names: an episode's xi        */
  char      *roles[NMODES][3];
  GArray    *rows;                /* Row                                    */
  gint64     closed_to;           /* hours before this are summed           */
  char      *state_path;          /* extcmp-state.tsv: a restart goes on    */
  gint64     saved_at;
  gint64     resume_since, resume_until;   /* the link before the restart    */
  GArray    *rlog;                /* RoleEnt, in time order                 */
  char      *rlog_path;           /* extcmp-roles.tsv                       */
  gboolean   roles_dirty;         /* set_roles since the last tick          */
};

static guint8 xname_ix(SkimHdExtcmp *x, const char *name);

/* ---- the RBN's telnet feed ------------------------------------------------------------- */

/* "DX de SPOTTER-#:  14025.1  OK1ABC  CW 12 dB 25 WPM CQ 1234Z" */
static gboolean parse_line(const char *line, char *spotter, gsize ss, char *call, gsize cs, double *khz,
                           int *mode) {
  while (*line == ' ' || *line == '\a') { line++; }
  if (g_ascii_strncasecmp(line, "DX de ", 6) != 0) { return FALSE; }
  const char *colon = strchr(line + 6, ':');
  if (!colon || colon - line - 6 <= 0) { return FALSE; }
  g_strlcpy(spotter, line + 6, MIN(ss, (gsize)(colon - line - 6) + 1));
  char *dash = strchr(spotter, '-');
  if (dash) { *dash = '\0'; }
  for (char *c = spotter; *c; c++) { *c = g_ascii_toupper(*c); }
  char **t = g_strsplit_set(colon + 1, " \t\r\n", -1);
  GPtrArray *tok = g_ptr_array_new();
  for (char **q = t; *q; q++) {
    if (**q) { g_ptr_array_add(tok, *q); }
  }
  gboolean ok = FALSE;
  if (tok->len >= 3) {
    char *end = NULL;
    *khz = g_ascii_strtod(tok->pdata[0], &end);
    *mode = mode_ix(tok->pdata[2]);
    if (end && !*end && *khz > 1000 && *khz < 60000 && *mode >= 0) {
      g_strlcpy(call, tok->pdata[1], cs);
      for (char *c = call; *c; c++) { *c = g_ascii_toupper(*c); }
      ok = TRUE;
    }
  }
  g_ptr_array_free(tok, TRUE);
  g_strfreev(t);
  return ok;
}

static void link_set(SkimHdExtcmp *x, gint64 since) {
  g_mutex_lock(&x->lock);
  if (!x->link_fixed) { x->link_since = since; }
  g_mutex_unlock(&x->lock);
}

static gboolean wait_s(SkimHdExtcmp *x, int s) {
  for (int i = 0; i < s * 10 && !g_atomic_int_get(&x->stop); i++) { g_usleep(100000); }
  return !g_atomic_int_get(&x->stop);
}

static gpointer rbn_thread(gpointer data) {
  SkimHdExtcmp *x = data;
  char *login = g_strdup_printf("%s\r\n", x->call);
  while (!g_atomic_int_get(&x->stop)) {
    GSocketClient *cl = g_socket_client_new();
    g_socket_client_set_timeout(cl, 15);
    GError *err = NULL;
    GSocketConnection *c = g_socket_client_connect_to_host(cl, x->host, x->port, NULL, &err);
    if (!c) {
      g_message("extractors' comparison: the RBN %s:%u: %s", x->host, x->port, err->message);
      g_clear_error(&err);
    } else {
      GSocket *sock = g_socket_connection_get_socket(c);
      g_socket_set_timeout(sock, 2);
      gboolean sent = FALSE;
      gint64 quiet = g_get_monotonic_time();
      GString *buf = g_string_new(NULL);
      char rd[4096];
      while (!g_atomic_int_get(&x->stop)) {
        const gssize n = g_socket_receive(sock, rd, sizeof rd, NULL, &err);
        if (n < 0 && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
          g_clear_error(&err);
          if (!sent) {
            g_socket_send(sock, login, strlen(login), NULL, NULL);
            sent = TRUE;
          }
          if (g_get_monotonic_time() - quiet > 300 * G_USEC_PER_SEC) { break; }   /* 5 min silent: again */
          continue;
        }
        if (n <= 0) {
          g_clear_error(&err);
          break;
        }
        g_string_append_len(buf, rd, n);
        if (!sent && (strstr(buf->str, "call") || strstr(buf->str, "login"))) {
          g_socket_send(sock, login, strlen(login), NULL, NULL);
          sent = TRUE;
          g_string_truncate(buf, 0);
          continue;
        }
        char *nl;
        while ((nl = strchr(buf->str, '\n'))) {
          *nl = '\0';
          char spotter[32] = "", call[16] = "";
          double khz = 0;
          int mode = -1;
          if (parse_line(buf->str, spotter, sizeof spotter, call, sizeof call, &khz, &mode)) {
            const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
            quiet = g_get_monotonic_time();
            g_mutex_lock(&x->lock);
            if (!x->link_since && !x->link_fixed) {
              /* back within RESUME_LINK_S of the run before: the same link */
              x->link_since = x->resume_since && now <= x->resume_until ? x->resume_since : now;
              x->resume_since = 0;
            }
            g_mutex_unlock(&x->lock);
            skim_hd_extcmp_rbn(x, spotter, MODE[mode], call, khz, now);
          }
          g_string_erase(buf, 0, (gssize)(nl - buf->str) + 1);
        }
        if (buf->len > 65536) { g_string_truncate(buf, 0); }
      }
      g_string_free(buf, TRUE);
      g_io_stream_close(G_IO_STREAM(c), NULL, NULL);
      g_object_unref(c);
    }
    g_object_unref(cl);
    link_set(x, 0);
    if (!wait_s(x, 60)) { break; }
  }
  g_free(login);
  return NULL;
}

/* ---- the hourly rows on disk ----------------------------------------------------------- */

static void row_line(GString *s, const Row *r) {
  g_string_append_printf(s, "%" G_GINT64_FORMAT "\t%s\t%s\t%s\t%d\t%u\t%u\t%u\t%u\t%u\t%u\t%u\n", r->hour,
                         MODE[r->mode], r->band, r->x, r->role, r->v[0], r->v[1], r->v[2], r->v[3], r->v[4],
                         r->v[5], r->v[6]);
}

static void rows_write_all(SkimHdExtcmp *x) {
  if (!x->path) { return; }
  GString *s = g_string_new("# extcmp v1: hour mode band extractor role eps conf held bust unconf found basis\n");
  for (guint i = 0; i < x->rows->len; i++) { row_line(s, &g_array_index(x->rows, Row, i)); }
  GError *e = NULL;
  if (!g_file_set_contents(x->path, s->str, (gssize)s->len, &e)) {
    g_warning("extractors' comparison: %s", e->message);
    g_clear_error(&e);
  }
  g_string_free(s, TRUE);
}

static void rows_load(SkimHdExtcmp *x, gint64 now) {
  char *text = NULL;
  if (!x->path || !g_file_get_contents(x->path, &text, NULL, NULL)) { return; }
  gboolean dropped = FALSE;
  char **lines = g_strsplit(text, "\n", -1);
  for (char **l = lines; *l; l++) {
    if (!**l || **l == '#') { continue; }
    char **f = g_strsplit(*l, "\t", -1);
    if (g_strv_length(f) == 12 && mode_ix(f[1]) >= 0) {
      Row r = { .hour = g_ascii_strtoll(f[0], NULL, 10), .mode = (guint8)mode_ix(f[1]),
                .role = (gint8)g_ascii_strtoll(f[4], NULL, 10) };
      g_strlcpy(r.band, f[2], sizeof r.band);
      g_strlcpy(r.x, f[3], sizeof r.x);
      for (int k = 0; k < 7; k++) { r.v[k] = (guint)g_ascii_strtoull(f[5 + k], NULL, 10); }
      if (r.hour >= now - KEEP_DAYS * 86400) {
        g_array_append_val(x->rows, r);
      } else {
        dropped = TRUE;
      }
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(text);
  if (dropped) { rows_write_all(x); }
}

/* ---- which extractors ran together ---------------------------------------------------- */

/* An extractor's family: its tag without the version of what it spots
 * (callev.c's preset tags: strict-0.1 → strict, v2.1 → v2, learned-0.1o →
 * learned; gated, balanced as they are) — extractors.js's fam(). A new
 * version is the same extractor; another one in a role is new settings. */
static void xfam(const char *tag, char *out, gsize n) {
  g_strlcpy(out, tag ? tag : "", n);
  gsize e = strlen(out);
  if (e && (out[e - 1] == 'k' || out[e - 1] == 'o')) { e--; }
  gsize d = e;
  while (d && g_ascii_isdigit(out[d - 1])) { d--; }
  if (d == e || !d || out[d - 1] != '.') { return; }                /* no ".N" at the end */
  gsize cut = d - 1, q = cut;
  while (q && g_ascii_isdigit(out[q - 1])) { q--; }
  if (q < cut && q && out[q - 1] == '-') { cut = q - 1; }           /* "-0.1" */
  out[cut] = '\0';
}

/* two sets of extractors the same, whatever their roles (a role swapped
 * runs the same extractors on the same air) */
static gboolean same_set(const char a[3][16], const char b[3][16]) {
  for (int pass = 0; pass < 2; pass++) {
    const char (*p)[16] = pass ? b : a, (*o)[16] = pass ? a : b;
    for (int i = 0; i < 3; i++) {
      if (!p[i][0]) { continue; }
      gboolean in = FALSE;
      for (int j = 0; j < 3 && !in; j++) { in = strcmp(p[i], o[j]) == 0; }
      if (!in) { return FALSE; }
    }
  }
  return TRUE;
}

static void rlog_load(SkimHdExtcmp *x) {
  char *text = NULL;
  if (!x->rlog_path || !g_file_get_contents(x->rlog_path, &text, NULL, NULL)) { return; }
  gboolean seen[NMODES] = { FALSE };
  char **lines = g_strsplit(text, "\n", -1);
  for (char **l = lines; *l; l++) {
    if (!**l || **l == '#') { continue; }
    char **f = g_strsplit(*l, "\t", -1);
    const int m = g_strv_length(f) == 5 ? mode_ix(f[1]) : -1;
    if (m >= 0) {
      RoleEnt e = { .t = g_ascii_strtoll(f[0], NULL, 10), .mode = (guint8)m, .first = !seen[m] };
      for (int k = 0; k < 3; k++) {
        if (strcmp(f[2 + k], "-") != 0) { xfam(f[2 + k], e.fam[k], sizeof e.fam[k]); }
      }
      seen[m] = TRUE;
      g_array_append_val(x->rlog, e);
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(text);
}

/* the roles set since the last tick: a line where a mode's set changed (or
 * its first) — at a tick, so the bands' pipelines starting one by one write
 * one line, the set they settled on */
static void rlog_note(SkimHdExtcmp *x, gint64 now) {
  x->roles_dirty = FALSE;
  for (int m = 0; m < NMODES; m++) {
    if (!x->roles[m][0]) { continue; }
    RoleEnt e = { .t = now, .mode = (guint8)m };
    for (int k = 0; k < 3; k++) {
      if (x->roles[m][k]) { xfam(x->roles[m][k], e.fam[k], sizeof e.fam[k]); }
    }
    const RoleEnt *last = NULL;
    for (guint i = 0; i < x->rlog->len; i++) {
      if (g_array_index(x->rlog, RoleEnt, i).mode == m) { last = &g_array_index(x->rlog, RoleEnt, i); }
    }
    if (last && same_set(last->fam, (const char (*)[16])e.fam)) { continue; }
    e.first = last == NULL;
    g_array_append_val(x->rlog, e);
    if (!x->rlog_path) { continue; }
    FILE *f = fopen(x->rlog_path, "a");
    if (!f) { continue; }
    if (ftell(f) == 0) {
      fputs("# extcmp roles v1: t mode in-use shadow1 shadow2 — a line where a mode's extractors changed; "
            "its first line: since then at least\n", f);
    }
    fprintf(f, "%" G_GINT64_FORMAT "\t%s\t%s\t%s\t%s\n", now, MODE[m], x->roles[m][0],
            x->roles[m][1] ? x->roles[m][1] : "-", x->roles[m][2] ? x->roles[m][2] : "-");
    fclose(f);
  }
}

typedef struct {
  gint64 hour;
  gint8  role;
  char   fam[16];
} RoleSeen;

static gint seen_newest(gconstpointer a, gconstpointer b) {
  const gint64 p = ((const RoleSeen *)a)->hour, q = ((const RoleSeen *)b)->hour;
  return p < q ? 1 : p > q ? -1 : 0;
}

#define SAME_ADDED_H 3            /* a role missing from 3 hours with rows: not running */

/* The extractors a mode ran at T (the range's end) and the hour from which
 * they ran together, so a total counts them on the same air (2026-12-17,
 * Dan: "jen rovnocenné podmínky, od poslední změny nastavení extraktorů a
 * jejich shadow"): the roles log's last line at or before T — a change: the
 * next whole hour after it (the hour it fell in ran both sets; why "set",
 * *set_at its time) —, else its first line or, before the log, the hourly
 * rows (why "log" / "rows"), back from T while each role's rows are of the
 * same extractor: one of another ends it, so does a role first seen after
 * SAME_ADDED_H hours with rows but none of it (a shadow added — its first
 * hour not whole). Returns the first hour; fams the set ("" = none). */
static gint64 same_since(SkimHdExtcmp *x, int m, gint64 T, char fams[3][16], const char **why,
                         gint64 *set_at) {
  const RoleEnt *E = NULL;
  for (guint i = 0; i < x->rlog->len; i++) {
    const RoleEnt *e = &g_array_index(x->rlog, RoleEnt, i);
    if (e->mode == m && e->t <= T) { E = e; }
  }
  memset(fams, 0, 3 * 16);
  *set_at = 0;
  if (E) {
    memcpy(fams, E->fam, sizeof E->fam);
    if (!E->first) {
      *why = "set";
      *set_at = E->t;
      return (E->t + 3599) / 3600 * 3600;
    }
  }
  *why = E ? "log" : "rows";
  GArray *rs = g_array_new(FALSE, FALSE, sizeof(RoleSeen));
  for (guint i = 0; i < x->rows->len; i++) {
    const Row *r = &g_array_index(x->rows, Row, i);
    if (r->mode != m || r->hour > T || r->role < 0 || r->role > 2) { continue; }
    RoleSeen s = { .hour = r->hour, .role = r->role };
    xfam(r->x, s.fam, sizeof s.fam);
    g_array_append_val(rs, s);
  }
  g_array_sort(rs, seen_newest);
  if (!E) {                                      /* the set at T: each role's newest of 6 hours */
    gint64 hr = -1;
    int nh = 0;
    for (guint i = 0; i < rs->len; i++) {
      const RoleSeen *s = &g_array_index(rs, RoleSeen, i);
      if (s->hour != hr && ++nh > 6) { break; }
      hr = s->hour;
      if (!fams[s->role][0]) { g_strlcpy(fams[s->role], s->fam, 16); }
    }
  }
  gint64 from = E ? (E->t + 3599) / 3600 * 3600 : T - T % 3600 + 3600;
  gint64 seen[3] = { 0 };
  int miss[3] = { 0 };
  guint i = 0;
  while (i < rs->len) {
    const gint64 hr = g_array_index(rs, RoleSeen, i).hour;
    gboolean has[3] = { FALSE }, bad = FALSE, added = FALSE;
    for (; i < rs->len && g_array_index(rs, RoleSeen, i).hour == hr; i++) {
      const RoleSeen *s = &g_array_index(rs, RoleSeen, i);
      has[s->role] = TRUE;
      if (!fams[s->role][0] || strcmp(fams[s->role], s->fam) != 0) { bad = TRUE; }
    }
    if (bad) { break; }
    for (int k = 0; k < 3; k++) {
      if (!fams[k][0]) { continue; }
      if (has[k]) {
        seen[k] = hr;
        miss[k] = 0;
      } else if (seen[k] && ++miss[k] >= SAME_ADDED_H) {
        added = TRUE;
        from = seen[k] + 3600;
      }
    }
    if (added) { break; }
    from = MIN(from, hr);
  }
  g_array_free(rs, TRUE);
  return from;
}

/* ---- the state across a restart ------------------------------------------------------ */

/* What only memory held — the spots waiting for their judgment, the episodes
 * not done with, the RBN's last hour, the hour to close next and the link's
 * start — in extcmp-state.tsv, so a restart (an update, a save of the
 * settings) loses no hour: before, every hour still open when the process
 * ended was never judged. A line a thing, tab-separated:
 *   S saved_at closed_to link_since
 *   X name                                   (an extractor; its index = order)
 *   R t khz mode call spotter
 *   E xi mode role first last hour flags njudged counted band call
 *   P t khz episode                         (the episode's index = E order) */
static GString *state_text(SkimHdExtcmp *x, gint64 now) {
  GString *s = g_string_new("# extcmp state v1\n");
  g_string_append_printf(s, "S\t%" G_GINT64_FORMAT "\t%" G_GINT64_FORMAT "\t%" G_GINT64_FORMAT "\n", now,
                         x->closed_to, x->link_fixed ? 0 : x->link_since);
  for (guint i = 0; i < x->xnames->len; i++) { g_string_append_printf(s, "X\t%s\n", (char *)x->xnames->pdata[i]); }
  char kb[G_ASCII_DTOSTR_BUF_SIZE];
  for (guint i = 0; i < x->rbn->len; i++) {
    const Rbn *r = &g_array_index(x->rbn, Rbn, i);
    g_string_append_printf(s, "R\t%" G_GINT64_FORMAT "\t%s\t%u\t%s\t%s\n", r->t,
                           g_ascii_formatd(kb, sizeof kb, "%.2f", r->khz), r->mode, r->call, r->spotter);
  }
  GHashTable *ix = g_hash_table_new(NULL, NULL);
  for (guint i = 0; i < x->eps->len; i++) {
    const Ep *ep = x->eps->pdata[i];
    g_hash_table_insert(ix, (gpointer)ep, GUINT_TO_POINTER(i));
    g_string_append_printf(s, "E\t%u\t%u\t%d\t%" G_GINT64_FORMAT "\t%" G_GINT64_FORMAT "\t%" G_GINT64_FORMAT
                           "\t%u\t%u\t%d\t%s\t%s\n", ep->xi, ep->mode, ep->role, ep->first, ep->last, ep->hour,
                           ep->flags, ep->njudged, ep->counted ? 1 : 0, ep->band, ep->call);
  }
  for (GList *l = x->pend.head; l; l = l->next) {
    const Pend *p = l->data;
    g_string_append_printf(s, "P\t%" G_GINT64_FORMAT "\t%s\t%u\n", p->t,
                           g_ascii_formatd(kb, sizeof kb, "%.4f", p->khz),
                           GPOINTER_TO_UINT(g_hash_table_lookup(ix, p->ep)));
  }
  g_hash_table_unref(ix);
  return s;
}

static void state_save(SkimHdExtcmp *x, gint64 now) {
  if (!x->state_path) { return; }
  g_mutex_lock(&x->lock);
  GString *s = state_text(x, now);
  x->saved_at = now;
  g_mutex_unlock(&x->lock);
  GError *e = NULL;
  if (!g_file_set_contents(x->state_path, s->str, (gssize)s->len, &e)) {
    g_warning("extractors' comparison: %s", e->message);
    g_clear_error(&e);
  }
  g_string_free(s, TRUE);
}

static void state_load(SkimHdExtcmp *x, gint64 now) {
  char *text = NULL;
  if (!g_file_get_contents(x->state_path, &text, NULL, NULL)) { return; }
  char **lines = g_strsplit(text, "\n", -1);
  g_free(text);
  gint64 saved = 0, closed = 0, link = 0;
  GPtrArray *names = g_ptr_array_new();       /* the saved xi → this run's */
  GPtrArray *eps = g_ptr_array_new();         /* the saved episodes, in order */
  guint nr = 0, np = 0;
  gboolean ok = FALSE;
  for (char **l = lines; *l; l++) {
    char **f = g_strsplit(*l, "\t", -1);
    const guint n = g_strv_length(f);
    if (n == 4 && strcmp(f[0], "S") == 0) {
      saved = g_ascii_strtoll(f[1], NULL, 10);
      closed = g_ascii_strtoll(f[2], NULL, 10);
      link = g_ascii_strtoll(f[3], NULL, 10);
      /* too old: the hours between were not watched — as a first start */
      ok = saved >= now - RESUME_S && closed > 0;
      if (!ok) {
        g_strfreev(f);
        break;
      }
    } else if (!ok) {
      /* nothing before S */
    } else if (n == 2 && strcmp(f[0], "X") == 0 && x->xnames->len <= 32) {
      g_ptr_array_add(names, GUINT_TO_POINTER(xname_ix(x, f[1])));
    } else if (n == 6 && strcmp(f[0], "R") == 0 && x->rbn->len < RBN_MAX) {
      Rbn r = { .t = g_ascii_strtoll(f[1], NULL, 10), .khz = g_ascii_strtod(f[2], NULL),
                .mode = (guint8)g_ascii_strtoull(f[3], NULL, 10) };
      g_strlcpy(r.call, f[4], sizeof r.call);
      g_strlcpy(r.spotter, f[5], sizeof r.spotter);
      if (r.mode < NMODES) {
        g_array_append_val(x->rbn, r);
        nr++;
      }
    } else if (n == 12 && strcmp(f[0], "E") == 0) {
      const guint xi = (guint)g_ascii_strtoull(f[1], NULL, 10), m = (guint)g_ascii_strtoull(f[2], NULL, 10);
      if (xi >= names->len || m >= NMODES) {
        g_ptr_array_add(eps, NULL);
        g_strfreev(f);
        continue;
      }
      Ep *ep = g_new0(Ep, 1);
      ep->xi = (guint8)GPOINTER_TO_UINT(names->pdata[xi]);
      ep->mode = (guint8)m;
      ep->role = (gint8)g_ascii_strtoll(f[3], NULL, 10);
      ep->first = g_ascii_strtoll(f[4], NULL, 10);
      ep->last = g_ascii_strtoll(f[5], NULL, 10);
      ep->hour = g_ascii_strtoll(f[6], NULL, 10);
      ep->flags = (guint8)g_ascii_strtoull(f[7], NULL, 10);
      ep->njudged = (guint)g_ascii_strtoull(f[8], NULL, 10);
      ep->counted = g_ascii_strtoll(f[9], NULL, 10) != 0;
      g_strlcpy(ep->band, f[10], sizeof ep->band);
      g_strlcpy(ep->call, f[11], sizeof ep->call);
      g_snprintf(ep->key, sizeof ep->key, "%u\t%d\t%s\t%s", ep->xi, ep->mode, ep->band, ep->call);
      g_ptr_array_add(x->eps, ep);
      g_ptr_array_add(eps, ep);
      /* the key's episode now: the latest begun */
      Ep *was = g_hash_table_lookup(x->cur, ep->key);
      if (!was || was->first <= ep->first) { g_hash_table_replace(x->cur, ep->key, ep); }
    } else if (n == 4 && strcmp(f[0], "P") == 0) {
      const guint e = (guint)g_ascii_strtoull(f[3], NULL, 10);
      Ep *ep = e < eps->len ? eps->pdata[e] : NULL;
      if (ep) {
        Pend *p = g_new(Pend, 1);
        *p = (Pend){ g_ascii_strtoll(f[1], NULL, 10), g_ascii_strtod(f[2], NULL), ep };
        ep->npend++;
        g_queue_push_tail(&x->pend, p);
        np++;
      }
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  if (ok) {
    x->closed_to = closed;
    if (link) {
      x->resume_since = link;
      x->resume_until = saved + RESUME_LINK_S;
    }
    g_message("extractors' comparison: went on from %" G_GINT64_FORMAT " s ago — %u spots waiting, "
              "%u episodes, %u RBN spots", now - saved, np, eps->len, nr);
  }
  g_ptr_array_free(names, TRUE);
  g_ptr_array_free(eps, TRUE);
}

/* ---- life ------------------------------------------------------------------------------ */

SkimHdExtcmp *skim_hd_extcmp_new(const char *dir, const char *call, const char *rbn) {
  SkimHdExtcmp *x = g_new0(SkimHdExtcmp, 1);
  g_mutex_init(&x->lock);
  x->rbn = g_array_new(FALSE, FALSE, sizeof(Rbn));
  x->eps = g_ptr_array_new_with_free_func(g_free);
  x->cur = g_hash_table_new(g_str_hash, g_str_equal);
  x->xnames = g_ptr_array_new_with_free_func(g_free);
  x->rows = g_array_new(FALSE, FALSE, sizeof(Row));
  x->rlog = g_array_new(FALSE, FALSE, sizeof(RoleEnt));
  g_queue_init(&x->pend);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  x->closed_to = now - now % 3600;             /* an hour begun before the start is not whole */
  if (dir) {
    g_mkdir_with_parents(dir, 0755);
    x->path = g_build_filename(dir, "extcmp.tsv", NULL);
    rows_load(x, now);
    x->rlog_path = g_build_filename(dir, "extcmp-roles.tsv", NULL);
    rlog_load(x);
  }
  if (!rbn || !*rbn) { rbn = g_getenv("SKIM_EXTCMP_RBN"); }
  if (call && *call) {
    x->call = g_ascii_strup(call, -1);
    char *slash = strchr(x->call, '-');
    if (slash) { *slash = '\0'; }
    x->host = g_strdup(RBN_HOST);
    x->port = RBN_PORT;
    if (rbn && *rbn) {
      const char *colon = strrchr(rbn, ':');
      g_free(x->host);
      x->host = colon ? g_strndup(rbn, (gsize)(colon - rbn)) : g_strdup(rbn);
      if (colon) { x->port = (guint16)g_ascii_strtoull(colon + 1, NULL, 10); }
    }
    /* a live one (its own link) goes on from the run before */
    if (x->path) {
      x->state_path = g_build_filename(dir, "extcmp-state.tsv", NULL);
      state_load(x, now);
    }
    x->thread = g_thread_new("skim-extcmp", rbn_thread, x);
  }
  return x;
}

SkimHdExtcmp *skim_hd_extcmp_new_replay(const char *dir, const char *call, gint64 start) {
  SkimHdExtcmp *x = skim_hd_extcmp_new(dir, NULL, NULL);
  if (call && *call) {
    x->call = g_ascii_strup(call, -1);
    char *dash = strchr(x->call, '-');
    if (dash) { *dash = '\0'; }
  }
  x->closed_to = start - start % 3600;
  x->link_fixed = TRUE;
  x->link_since = 0;
  return x;
}

gboolean skim_hd_extcmp_rbn_line(SkimHdExtcmp *x, const char *line, gint64 t) {
  char spotter[32] = "", call[16] = "";
  double khz = 0;
  int mode = -1;
  if (!x || !parse_line(line, spotter, sizeof spotter, call, sizeof call, &khz, &mode)) { return FALSE; }
  skim_hd_extcmp_rbn(x, spotter, MODE[mode], call, khz, t);
  return TRUE;
}

void skim_hd_extcmp_free(SkimHdExtcmp *x) {
  if (!x) { return; }
  g_atomic_int_set(&x->stop, 1);
  if (x->thread) { g_thread_join(x->thread); }
  state_save(x, g_get_real_time() / G_USEC_PER_SEC);   /* the next run goes on */
  g_queue_clear_full(&x->pend, g_free);
  g_array_unref(x->rbn);
  g_hash_table_unref(x->cur);
  g_ptr_array_unref(x->eps);
  g_ptr_array_unref(x->xnames);
  g_array_unref(x->rows);
  g_array_unref(x->rlog);
  g_free(x->rlog_path);
  for (int m = 0; m < NMODES; m++) {
    for (int k = 0; k < 3; k++) { g_free(x->roles[m][k]); }
  }
  g_free(x->path);
  g_free(x->state_path);
  g_free(x->call);
  g_free(x->host);
  g_mutex_clear(&x->lock);
  g_free(x);
}

void skim_hd_extcmp_set_roles(SkimHdExtcmp *x, const char *mode, const char *const names[3]) {
  const int m = mode_ix(mode);
  if (!x || m < 0) { return; }
  g_mutex_lock(&x->lock);
  for (int k = 0; k < 3; k++) {
    g_free(x->roles[m][k]);
    x->roles[m][k] = names[k] && *names[k] ? g_strdup(names[k]) : NULL;
  }
  x->roles_dirty = TRUE;                         /* the log at the next tick */
  g_mutex_unlock(&x->lock);
}

static guint8 xname_ix(SkimHdExtcmp *x, const char *name) {
  for (guint i = 0; i < x->xnames->len; i++) {
    if (strcmp(x->xnames->pdata[i], name) == 0) { return (guint8)i; }
  }
  g_ptr_array_add(x->xnames, g_strndup(name, 15));
  return (guint8)(x->xnames->len - 1);
}

void skim_hd_extcmp_spot(SkimHdExtcmp *x, int slot, const char *extractor, const char *mode, const char *band,
                         const char *call, double freq_hz, gint64 t) {
  const int m = mode_ix(mode);
  if (!x || m < 0 || !extractor || !band || !call || !*call || x->xnames->len > 32) { return; }
  g_mutex_lock(&x->lock);
  const guint8 xi = xname_ix(x, extractor);
  char key[64];
  g_snprintf(key, sizeof key, "%u\t%d\t%s\t%s", xi, m, band, call);
  Ep *ep = g_hash_table_lookup(x->cur, key);
  if (!ep || t - ep->last >= EP_GAP_S) {
    ep = g_new0(Ep, 1);
    g_strlcpy(ep->key, key, sizeof ep->key);
    g_strlcpy(ep->band, band, sizeof ep->band);
    g_strlcpy(ep->call, call, sizeof ep->call);
    ep->mode = (guint8)m;
    ep->xi = xi;
    ep->role = (gint8)slot;
    ep->first = t;
    ep->hour = t - t % 3600;
    g_ptr_array_add(x->eps, ep);
    g_hash_table_replace(x->cur, ep->key, ep);
  }
  ep->last = MAX(ep->last, t);
  ep->npend++;
  Pend *p = g_new(Pend, 1);
  *p = (Pend){ t, freq_hz / 1000.0, ep };
  g_queue_push_tail(&x->pend, p);
  g_mutex_unlock(&x->lock);
}

void skim_hd_extcmp_rbn(SkimHdExtcmp *x, const char *spotter, const char *mode, const char *call, double khz,
                        gint64 t) {
  const int m = mode_ix(mode);
  if (!x || m < 0 || !call || !*call) { return; }
  if (x->call && spotter && g_ascii_strcasecmp(spotter, x->call) == 0) { return; }   /* our own */
  Rbn r = { .t = t, .khz = khz, .mode = (guint8)m };
  g_strlcpy(r.call, call, sizeof r.call);
  g_strlcpy(r.spotter, spotter ? spotter : "", sizeof r.spotter);
  g_mutex_lock(&x->lock);
  if (x->rbn->len < RBN_MAX) { g_array_append_val(x->rbn, r); }
  g_mutex_unlock(&x->lock);
}

void skim_hd_extcmp_link(SkimHdExtcmp *x, gint64 since) {
  g_mutex_lock(&x->lock);
  x->link_fixed = TRUE;
  x->link_since = since;
  g_mutex_unlock(&x->lock);
}

/* ---- the referee ----------------------------------------------------------------------- */

static guint edits(const char *a, const char *b) {
  const gsize n = strlen(a), m = strlen(b);
  if (n > 15 || m > 15) { return 99; }
  guint d[16][16];
  for (gsize i = 0; i <= n; i++) { d[i][0] = (guint)i; }
  for (gsize j = 0; j <= m; j++) { d[0][j] = (guint)j; }
  for (gsize i = 1; i <= n; i++) {
    for (gsize j = 1; j <= m; j++) {
      const guint sub = d[i - 1][j - 1] + (a[i - 1] != b[j - 1]);
      d[i][j] = MIN(sub, MIN(d[i - 1][j], d[i][j - 1]) + 1);
    }
  }
  return d[n][m];
}

static guint8 judge(SkimHdExtcmp *x, const Pend *p) {
  const Ep *ep = p->ep;
  guint8 f = 0;
  GPtrArray *near = g_ptr_array_new();         /* other calls on the frequency, for held */
  for (guint i = 0; i < x->rbn->len; i++) {
    const Rbn *r = &g_array_index(x->rbn, Rbn, i);
    if (r->mode != ep->mode) { continue; }
    const double dk = fabs(r->khz - p->khz);
    const gint64 dt = ABS(r->t - p->t);
    if (dk > CONF_KHZ || dt > CONF_S) { continue; }
    if (strcmp(r->call, ep->call) == 0) {
      f |= F_CONF;
      break;
    }
    if (dk <= BUST_KHZ && dt <= BUST_S) {
      const guint e = edits(r->call, ep->call);
      if (e >= 1 && e <= 2) { f |= F_BUST; }
    }
    if (dk <= HELD_KHZ && dt <= HELD_S) { g_ptr_array_add(near, (gpointer)r); }
  }
  if (!(f & F_CONF)) {
    for (guint i = 0; i < near->len && !(f & F_HELD); i++) {
      const Rbn *a = near->pdata[i];
      for (guint j = i + 1; j < near->len; j++) {
        const Rbn *b = near->pdata[j];
        if (strcmp(a->call, b->call) == 0 && strcmp(a->spotter, b->spotter) != 0) {
          f |= F_HELD;
          break;
        }
      }
    }
  }
  g_ptr_array_free(near, TRUE);
  return f & F_CONF ? F_CONF : f;
}

typedef struct {
  guint  v[7];
  gboolean any;
  gint8  role;
} Acc;

/* hour h: every episode begun in it, summed by mode × band × extractor */
static void close_hour(SkimHdExtcmp *x, gint64 h, GString *out) {
  GHashTable *mb = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);   /* "m\tband" → 1 */
  for (guint i = 0; i < x->eps->len; i++) {
    Ep *ep = x->eps->pdata[i];
    if (ep->hour != h || ep->counted) { continue; }
    ep->counted = TRUE;
    if (ep->njudged) { g_hash_table_add(mb, g_strdup_printf("%u\t%s", ep->mode, ep->band)); }
  }
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, mb);
  while (g_hash_table_iter_next(&it, &k, NULL)) {
    const char *tab = strchr(k, '\t');
    const guint8 m = (guint8)atoi(k);
    const char *band = tab + 1;
    const guint nx = x->xnames->len;
    Acc *acc = g_new0(Acc, nx);
    GHashTable *conf = g_hash_table_new(g_str_hash, g_str_equal);        /* call → mask */
    for (guint i = 0; i < x->eps->len; i++) {
      const Ep *ep = x->eps->pdata[i];
      if (ep->hour != h || !ep->njudged || ep->mode != m || strcmp(ep->band, band) != 0) { continue; }
      Acc *a = &acc[ep->xi];
      a->any = TRUE;
      a->role = ep->role;
      a->v[0]++;
      a->v[ep->flags & F_CONF ? 1 : ep->flags & F_BUST ? 3 : ep->flags & F_HELD ? 2 : 4]++;
      if (ep->flags & F_CONF) {
        const guint mask = GPOINTER_TO_UINT(g_hash_table_lookup(conf, ep->call));
        g_hash_table_replace(conf, (gpointer)ep->call, GUINT_TO_POINTER(mask | (1u << ep->xi)));
      }
    }
    const guint basis = g_hash_table_size(conf);
    GHashTableIter ci;
    gpointer cv;
    g_hash_table_iter_init(&ci, conf);
    while (g_hash_table_iter_next(&ci, NULL, &cv)) {
      for (guint xi = 0; xi < nx; xi++) {
        if (GPOINTER_TO_UINT(cv) & (1u << xi)) { acc[xi].v[5]++; }
      }
    }
    for (guint xi = 0; xi < nx; xi++) {
      if (!acc[xi].any) { continue; }
      Row r = { .hour = h, .mode = m, .role = acc[xi].role };
      g_strlcpy(r.band, band, sizeof r.band);
      g_strlcpy(r.x, x->xnames->pdata[xi], sizeof r.x);
      memcpy(r.v, acc[xi].v, sizeof r.v);
      r.v[6] = basis;
      g_array_append_val(x->rows, r);
      row_line(out, &r);
    }
    g_hash_table_unref(conf);
    g_free(acc);
  }
  g_hash_table_unref(mb);
}

void skim_hd_extcmp_tick(SkimHdExtcmp *x, gint64 now) {
  if (!x) { return; }
  GString *out = g_string_new(NULL);
  gboolean prune = FALSE;
  g_mutex_lock(&x->lock);
  if (x->roles_dirty) { rlog_note(x, now); }
  /* the spots due: judged, or let go where the RBN link did not hold */
  Pend *p;
  while ((p = g_queue_peek_head(&x->pend)) && p->t + JUDGE_S <= now) {
    g_queue_pop_head(&x->pend);
    Ep *ep = p->ep;
    ep->npend--;
    if (!ep->counted && x->link_since && x->link_since <= p->t - LINK_PRE_S) {
      ep->flags |= judge(x, p);
      ep->njudged++;
    }
    g_free(p);
  }
  /* the RBN's spots no judgment needs any more */
  guint drop = 0;
  while (drop < x->rbn->len && g_array_index(x->rbn, Rbn, drop).t < now - RBN_KEEP_S) { drop++; }
  if (drop) { g_array_remove_range(x->rbn, 0, drop); }
  /* the hours whose episodes are judged */
  while (x->closed_to + HOUR_DONE_S <= now) {
    close_hour(x, x->closed_to, out);
    if ((x->closed_to / 3600) % 24 == 0) { prune = TRUE; }
    x->closed_to += 3600;
  }
  /* the episodes done with */
  for (guint i = x->eps->len; i-- > 0;) {
    Ep *ep = x->eps->pdata[i];
    if ((ep->counted || ep->hour < x->closed_to) && !ep->npend && now - ep->last > EP_GAP_S) {
      if (g_hash_table_lookup(x->cur, ep->key) == ep) { g_hash_table_remove(x->cur, ep->key); }
      g_ptr_array_remove_index_fast(x->eps, i);
    }
  }
  if (prune) {
    guint keep = 0;
    for (guint i = 0; i < x->rows->len; i++) {
      if (g_array_index(x->rows, Row, i).hour >= now - KEEP_DAYS * 86400) {
        g_array_index(x->rows, Row, keep++) = g_array_index(x->rows, Row, i);
      }
    }
    prune = keep != x->rows->len;
    g_array_set_size(x->rows, keep);
  }
  if (prune) {
    rows_write_all(x);
  } else if (out->len && x->path) {
    FILE *f = fopen(x->path, "a");
    if (f) {
      if (ftell(f) == 0) {
        fputs("# extcmp v1: hour mode band extractor role eps conf held bust unconf found basis\n", f);
      }
      fputs(out->str, f);
      fclose(f);
    }
  }
  const gboolean save = x->state_path && now - x->saved_at >= SAVE_S;
  g_mutex_unlock(&x->lock);
  g_string_free(out, TRUE);
  if (save) { state_save(x, now); }     /* a crash loses at most SAVE_S */
}

/* ---- the page's data ------------------------------------------------------------------- */

static void json_modes(SkimHdExtcmp *x, GString *s, gboolean history) {
  gboolean has[NMODES] = { FALSE };
  for (int m = 0; m < NMODES; m++) { has[m] = x->roles[m][0] != NULL; }
  if (history) {
    for (guint i = 0; i < x->rows->len; i++) { has[g_array_index(x->rows, Row, i).mode] = TRUE; }
  }
  g_string_append(s, "[");
  gboolean first = TRUE;
  for (int m = 0; m < NMODES; m++) {
    if (!has[m]) { continue; }
    g_string_append_printf(s, "%s\"%s\"", first ? "" : ",", MODE[m]);
    first = FALSE;
  }
  g_string_append(s, "]");
}

static gboolean comparing(SkimHdExtcmp *x, int m) { return x->roles[m][1] || x->roles[m][2]; }

char *skim_hd_extcmp_status_json(SkimHdExtcmp *x) {
  if (!x) { return g_strdup("null"); }
  g_mutex_lock(&x->lock);
  gboolean any = FALSE;
  for (int m = 0; m < NMODES; m++) { any |= comparing(x, m); }
  GString *s = g_string_new(NULL);
  if (!any) {
    g_string_append(s, "null");
  } else {
    g_string_append(s, "{\"modes\":[");
    gboolean first = TRUE;
    for (int m = 0; m < NMODES; m++) {
      if (!comparing(x, m)) { continue; }
      g_string_append_printf(s, "%s\"%s\"", first ? "" : ",", MODE[m]);
      first = FALSE;
    }
    g_string_append(s, "]}");
  }
  g_mutex_unlock(&x->lock);
  return g_string_free(s, FALSE);
}

static void json_vec(GString *s, const guint *v) {
  g_string_append_printf(s, "[%u,%u,%u,%u,%u,%u,%u]", v[0], v[1], v[2], v[3], v[4], v[5], v[6]);
}

typedef struct {
  guint basis;
  guint v[3][6];                  /* each of the set: eps conf held bust unconf found */
} SameBh;

/* "same": the totals of equal conditions — the extractors that ran together
 * at the range's end (same_since), from the hour they did on: each band-hour
 * once, every one of them its stations (basis) whether it had a row there or
 * not (it spotted nothing: found 0 of them, not a band-hour missing from its
 * recall); found ≤ basis where two versions of one shared an hour (the
 * upgrade's). basis[] by the range's hours (null before it), so the page's
 * hourly lines take the same; tot and bands by family. */
static void json_same(SkimHdExtcmp *x, GString *s, int m, gint64 wfrom, gint64 now, GArray *hrs) {
  char fams[3][16];
  const char *why = "rows";
  gint64 set_at = 0;
  const gint64 since = same_since(x, m, now, fams, &why, &set_at);
  const gint64 cfrom = MAX(wfrom, since);
  GHashTable *bh = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);   /* "hour\tband" */
  for (guint i = 0; i < x->rows->len; i++) {
    const Row *r = &g_array_index(x->rows, Row, i);
    if (r->mode != m || r->hour < cfrom || r->hour > now) { continue; }
    char *key = g_strdup_printf("%" G_GINT64_FORMAT "\t%s", r->hour, r->band);
    SameBh *b = g_hash_table_lookup(bh, key);
    if (!b) {
      b = g_new0(SameBh, 1);
      g_hash_table_insert(bh, key, b);
    } else {
      g_free(key);
    }
    b->basis = MAX(b->basis, r->v[6]);
    char f[16];
    xfam(r->x, f, sizeof f);
    for (int k = 0; k < 3; k++) {
      if (!fams[k][0] || strcmp(fams[k], f) != 0) { continue; }
      for (int j = 0; j < 6; j++) { b->v[k][j] += r->v[j]; }
    }
  }
  guint tot[3][7] = { { 0 } };
  GHashTable *bands = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);   /* band → guint[3][7] */
  GHashTable *hb = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);  /* hour → basis */
  GHashTableIter it;
  gpointer kp, vp;
  g_hash_table_iter_init(&it, bh);
  while (g_hash_table_iter_next(&it, &kp, &vp)) {
    const SameBh *b = vp;
    const char *band = strchr(kp, '\t') + 1;
    gint64 hour = g_ascii_strtoll(kp, NULL, 10);
    guint (*bv)[7] = g_hash_table_lookup(bands, band);
    if (!bv) {
      bv = (guint (*)[7])g_new0(guint, 3 * 7);
      g_hash_table_insert(bands, g_strdup(band), bv);
    }
    guint *n = g_hash_table_lookup(hb, &hour);
    if (!n) {
      gint64 *hk = g_new(gint64, 1);
      *hk = hour;
      n = g_new0(guint, 1);
      g_hash_table_insert(hb, hk, n);
    }
    *n += b->basis;
    for (int k = 0; k < 3; k++) {
      if (!fams[k][0]) { continue; }
      const guint v[7] = { b->v[k][0], b->v[k][1], b->v[k][2], b->v[k][3], b->v[k][4],
                           MIN(b->v[k][5], b->basis), b->basis };
      for (int j = 0; j < 7; j++) {
        tot[k][j] += v[j];
        bv[k][j] += v[j];
      }
    }
  }
  g_string_append_printf(s, ",\"same\":{\"from\":%" G_GINT64_FORMAT ",\"why\":\"%s\",\"set_at\":%" G_GINT64_FORMAT
                         ",\"roles\":[", since, why, set_at);
  for (int k = 0; k < 3; k++) {
    if (fams[k][0]) {
      g_string_append_printf(s, "%s\"%s\"", k ? "," : "", fams[k]);
    } else {
      g_string_append_printf(s, "%snull", k ? "," : "");
    }
  }
  g_string_append(s, "],\"basis\":[");
  for (guint h = 0; h < hrs->len; h++) {
    gint64 hour = g_array_index(hrs, gint64, h);
    const guint *n = hour >= cfrom ? g_hash_table_lookup(hb, &hour) : NULL;
    if (h) { g_string_append_c(s, ','); }
    if (n) { g_string_append_printf(s, "%u", *n); } else { g_string_append(s, "null"); }
  }
  g_string_append(s, "],\"tot\":{");
  gboolean first = TRUE;
  for (int k = 0; k < 3; k++) {
    if (!fams[k][0]) { continue; }
    g_string_append_printf(s, "%s\"%s\":", first ? "" : ",", fams[k]);
    json_vec(s, tot[k]);
    first = FALSE;
  }
  g_string_append(s, "},\"bands\":{");
  first = TRUE;
  g_hash_table_iter_init(&it, bands);
  while (g_hash_table_iter_next(&it, &kp, &vp)) {
    guint (*bv)[7] = vp;
    g_string_append_printf(s, "%s\"%s\":{", first ? "" : ",", (const char *)kp);
    gboolean f1 = TRUE;
    for (int k = 0; k < 3; k++) {
      if (!fams[k][0]) { continue; }
      g_string_append_printf(s, "%s\"%s\":", f1 ? "" : ",", fams[k]);
      json_vec(s, bv[k]);
      f1 = FALSE;
    }
    g_string_append(s, "}");
    first = FALSE;
  }
  g_string_append(s, "}}");
  g_hash_table_unref(hb);
  g_hash_table_unref(bands);
  g_hash_table_unref(bh);
}

char *skim_hd_extcmp_json(SkimHdExtcmp *x, const char *mode, guint hours, gint64 now) {
  /* now: the range's end (the page's time bar moves it back) */
  int m = mode_ix(mode);
  if (m < 0) { m = 0; }
  hours = CLAMP(hours ? hours : 48, 1, KEEP_DAYS * 24);
  const gint64 from = now - now % 3600 - (gint64)(hours - 1) * 3600;
  g_mutex_lock(&x->lock);
  GString *s = g_string_new(NULL);
  g_string_append_printf(s, "{\"mode\":\"%s\",\"modes\":", MODE[m]);
  json_modes(x, s, TRUE);
  g_string_append_printf(s, ",\"rbn\":{\"link\":%s,\"since\":%" G_GINT64_FORMAT ",\"spots\":%u},"
                         "\"judge_s\":%d,\"closed_to\":%" G_GINT64_FORMAT ",\"roles\":[",
                         x->call ? "true" : "false", x->link_since, x->rbn->len, HOUR_DONE_S, x->closed_to);
  for (int k = 0; k < 3; k++) {
    if (x->roles[m][k]) {
      g_string_append_printf(s, "%s\"%s\"", k ? "," : "", x->roles[m][k]);
    } else {
      g_string_append_printf(s, "%snull", k ? "," : "");
    }
  }
  g_string_append(s, "]");
  /* the extractors of the range: those running now first, then the others */
  GPtrArray *xs = g_ptr_array_new();
  for (int k = 0; k < 3; k++) {
    if (x->roles[m][k]) { g_ptr_array_add(xs, x->roles[m][k]); }
  }
  GArray *hrs = g_array_new(FALSE, FALSE, sizeof(gint64));
  GPtrArray *bands = g_ptr_array_new();
  for (guint i = 0; i < x->rows->len; i++) {
    const Row *r = &g_array_index(x->rows, Row, i);
    if (r->mode != m || r->hour < from || r->hour > now) { continue; }
    gboolean have = FALSE;
    for (guint j = 0; j < xs->len && !have; j++) { have = strcmp(xs->pdata[j], r->x) == 0; }
    if (!have) { g_ptr_array_add(xs, (gpointer)r->x); }
    have = FALSE;
    for (guint j = 0; j < hrs->len && !have; j++) { have = g_array_index(hrs, gint64, j) == r->hour; }
    if (!have) { g_array_append_val(hrs, r->hour); }
    have = FALSE;
    for (guint j = 0; j < bands->len && !have; j++) { have = strcmp(bands->pdata[j], r->band) == 0; }
    if (!have) { g_ptr_array_add(bands, (gpointer)r->band); }
  }
  /* hours ascending */
  for (guint i = 1; i < hrs->len; i++) {
    for (guint j = i; j > 0 && g_array_index(hrs, gint64, j - 1) > g_array_index(hrs, gint64, j); j--) {
      const gint64 t = g_array_index(hrs, gint64, j);
      g_array_index(hrs, gint64, j) = g_array_index(hrs, gint64, j - 1);
      g_array_index(hrs, gint64, j - 1) = t;
    }
  }
  g_string_append(s, ",\"x\":[");
  for (guint j = 0; j < xs->len; j++) { g_string_append_printf(s, "%s\"%s\"", j ? "," : "", (char *)xs->pdata[j]); }
  g_string_append(s, "],\"hours\":[");
  for (guint i = 0; i < hrs->len; i++) {
    g_string_append_printf(s, "%s%" G_GINT64_FORMAT, i ? "," : "", g_array_index(hrs, gint64, i));
  }
  /* series: each extractor's counts an hour, all bands summed (null: no row) */
  g_string_append(s, "],\"series\":{");
  const guint nh = hrs->len;
  for (guint j = 0; j < xs->len; j++) {
    guint *v = g_new0(guint, (gsize)nh * 7 + 1);
    gboolean *got = g_new0(gboolean, nh + 1);
    for (guint i = 0; i < x->rows->len; i++) {
      const Row *r = &g_array_index(x->rows, Row, i);
      if (r->mode != m || r->hour < from || r->hour > now || strcmp(r->x, xs->pdata[j]) != 0) { continue; }
      for (guint h = 0; h < nh; h++) {
        if (g_array_index(hrs, gint64, h) != r->hour) { continue; }
        got[h] = TRUE;
        for (int k = 0; k < 7; k++) { v[h * 7 + k] += r->v[k]; }
      }
    }
    g_string_append_printf(s, "%s\"%s\":[", j ? "," : "", (char *)xs->pdata[j]);
    for (guint h = 0; h < nh; h++) {
      if (h) { g_string_append_c(s, ','); }
      if (got[h]) { json_vec(s, &v[h * 7]); } else { g_string_append(s, "null"); }
    }
    g_string_append(s, "]");
    g_free(v);
    g_free(got);
  }
  /* by band: each extractor's sums over the range */
  g_string_append(s, "},\"bands\":{");
  for (guint b = 0; b < bands->len; b++) {
    g_string_append_printf(s, "%s\"%s\":{", b ? "," : "", (char *)bands->pdata[b]);
    gboolean first = TRUE;
    for (guint j = 0; j < xs->len; j++) {
      guint v[7] = { 0 };
      gboolean got = FALSE;
      for (guint i = 0; i < x->rows->len; i++) {
        const Row *r = &g_array_index(x->rows, Row, i);
        if (r->mode != m || r->hour < from || r->hour > now || strcmp(r->x, xs->pdata[j]) != 0 ||
            strcmp(r->band, bands->pdata[b]) != 0) {
          continue;
        }
        got = TRUE;
        for (int k = 0; k < 7; k++) { v[k] += r->v[k]; }
      }
      if (!got) { continue; }
      g_string_append_printf(s, "%s\"%s\":", first ? "" : ",", (char *)xs->pdata[j]);
      json_vec(s, v);
      first = FALSE;
    }
    g_string_append(s, "}");
  }
  g_string_append(s, "}");
  json_same(x, s, m, from, now, hrs);
  g_string_append(s, "}");
  g_ptr_array_free(xs, TRUE);
  g_ptr_array_free(bands, TRUE);
  g_array_unref(hrs);
  g_mutex_unlock(&x->lock);
  return g_string_free(s, FALSE);
}
