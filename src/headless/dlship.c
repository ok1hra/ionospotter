/* dlship.c — a worker's [datalog] session to its hub (dlship.h).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "dlship.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "devlog.h"

struct _SkimHdDlShip {
  char            *dir, *session;
  SkimHdDlShipSend send;
  gpointer         user;
  GHashTable      *sent;               /* file → gint64 *: bytes sent        */
  char            *buf;                /* a chunk read                       */
  GThread         *thread;
  GMutex           lock;               /* stop, the counts                   */
  GCond            cond;
  gboolean         stop;
  guint64          bytes, refused;
};

gboolean skim_hd_dlship_name_ok(const char *n) {
  const gsize len = n ? strlen(n) : 0;
  if (!len || len > 64 || n[0] == '.') { return FALSE; }
  for (const char *c = n; *c; c++) {
    if (!g_ascii_isalnum(*c) && *c != '.' && *c != '_' && *c != '-') { return FALSE; }
  }
  return TRUE;
}

/* YYYYMMDD-HHMMSSZ (datalog.c's) */
static gboolean session_ok(const char *n) {
  if (strlen(n) != 16 || n[8] != '-' || n[15] != 'Z') { return FALSE; }
  for (int i = 0; i < 15; i++) {
    if (i != 8 && !g_ascii_isdigit(n[i])) { return FALSE; }
  }
  return TRUE;
}

/* ---- the worker ------------------------------------------------------------------ */

/* one file's new bytes, at most left of them; FALSE: the link refused a line */
static gboolean ship_file(SkimHdDlShip *s, const char *name, gsize *left, gsize *sent) {
  char *path = g_build_filename(s->dir, name, NULL);
  const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  g_free(path);
  if (fd < 0) { return TRUE; }
  struct stat st;
  gint64 *at = g_hash_table_lookup(s->sent, name);
  if (!at) {
    at = g_new0(gint64, 1);
    g_hash_table_insert(s->sent, g_strdup(name), at);
  }
  gboolean ok = TRUE;
  if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
    if (st.st_size < *at) { *at = 0; }           /* cut short (a new file of the name) */
    char *buf = s->buf;
    while (*left && *at < st.st_size) {
      const gsize want = (gsize)MIN((gint64)MIN((gsize)SKIM_HD_DLSHIP_CHUNK, *left), st.st_size - *at);
      const gssize n = pread(fd, buf, want, *at);
      if (n <= 0) { break; }
      char *b64 = g_base64_encode((const guchar *)buf, (gsize)n);
      char *line = g_strdup_printf("DLF %s %s %" G_GINT64_FORMAT " %s\n", s->session, name, *at, b64);
      g_free(b64);
      ok = s->send(line, s->user);
      g_free(line);
      if (!ok) {
        g_mutex_lock(&s->lock);
        s->refused++;
        g_mutex_unlock(&s->lock);
        break;
      }
      *at += n;
      *left -= (gsize)n;
      *sent += (gsize)n;
    }
  }
  close(fd);
  return ok;
}

gsize skim_hd_dlship_round(SkimHdDlShip *s, gsize budget) {
  GDir *d = g_dir_open(s->dir, 0, NULL);
  if (!d) { return 0; }
  GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
  for (const char *n; (n = g_dir_read_name(d));) {
    if (skim_hd_dlship_name_ok(n)) { g_ptr_array_add(names, g_strdup(n)); }
  }
  g_dir_close(d);
  gsize left = budget, sent = 0;
  for (guint i = 0; i < names->len && left; i++) {
    if (!ship_file(s, names->pdata[i], &left, &sent)) { break; }   /* the link away: next round */
  }
  g_ptr_array_unref(names);
  g_mutex_lock(&s->lock);
  s->bytes += sent;
  g_mutex_unlock(&s->lock);
  return sent;
}

static gpointer run(gpointer p) {
  SkimHdDlShip *s = p;
  for (;;) {
    const gsize sent = skim_hd_dlship_round(s, SKIM_HD_DLSHIP_BUDGET);
    g_mutex_lock(&s->lock);
    /* a second between rounds — less while there is more to send */
    const gint64 until = g_get_monotonic_time() + (sent >= SKIM_HD_DLSHIP_BUDGET ? G_USEC_PER_SEC / 4 : G_USEC_PER_SEC);
    while (!s->stop && g_cond_wait_until(&s->cond, &s->lock, until)) {}
    const gboolean stop = s->stop;
    g_mutex_unlock(&s->lock);
    if (stop) { break; }
  }
  return NULL;
}

SkimHdDlShip *skim_hd_dlship_new(const char *session_dir, SkimHdDlShipSend send, gpointer user,
                                 gboolean thread) {
  SkimHdDlShip *s = g_new0(SkimHdDlShip, 1);
  s->dir = g_strdup(session_dir);
  s->session = g_path_get_basename(session_dir);
  s->send = send;
  s->user = user;
  s->sent = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  s->buf = g_malloc(SKIM_HD_DLSHIP_CHUNK);
  g_mutex_init(&s->lock);
  g_cond_init(&s->cond);
  if (thread) { s->thread = g_thread_new("skim-dlship", run, s); }
  return s;
}

void skim_hd_dlship_free(SkimHdDlShip *s) {
  if (!s) { return; }
  if (s->thread) {
    g_mutex_lock(&s->lock);
    s->stop = TRUE;
    g_cond_signal(&s->cond);
    g_mutex_unlock(&s->lock);
    g_thread_join(s->thread);
  }
  g_hash_table_unref(s->sent);
  g_free(s->buf);
  g_mutex_clear(&s->lock);
  g_cond_clear(&s->cond);
  g_free(s->dir);
  g_free(s->session);
  g_free(s);
}

void skim_hd_dlship_counts(SkimHdDlShip *s, guint64 *bytes, guint64 *refused) {
  g_mutex_lock(&s->lock);
  if (bytes) { *bytes = s->bytes; }
  if (refused) { *refused = s->refused; }
  g_mutex_unlock(&s->lock);
}

/* ---- the hub --------------------------------------------------------------------- */

gboolean skim_hd_dlship_take(const char *root, const char *worker, const char *line, GError **error) {
  char **f = g_strsplit(line, " ", 4);
  gboolean ok = FALSE;
  char *dir = NULL, *path = NULL;
  guchar *data = NULL;
  gsize n = 0;
  gint64 off = -1;
  if (g_strv_length(f) != 4 || !session_ok(f[0]) || !skim_hd_dlship_name_ok(f[1]) ||
      !skim_hd_dlship_name_ok(worker)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "no session, file or worker name");
    goto out;
  }
  char *end = NULL;
  off = g_ascii_strtoll(f[2], &end, 10);
  if (!end || *end || off < 0 || off > ((gint64)1 << 40)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "offset %s", f[2]);
    goto out;
  }
  data = g_base64_decode(f[3], &n);
  if (skim_devlog_held()) {                    /* the disk full: dropped, as its own lines */
    ok = TRUE;
    goto out;
  }
  dir = g_build_filename(root, "workers", worker, f[0], NULL);
  if (g_mkdir_with_parents(dir, 0755) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s: %s", dir, g_strerror(errno));
    goto out;
  }
  path = g_build_filename(dir, f[1], NULL);
  const int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
  if (fd < 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s: %s", path, g_strerror(errno));
    goto out;
  }
  gsize done = 0;
  while (done < n) {
    const gssize w = pwrite(fd, data + done, n - done, off + (gint64)done);
    if (w <= 0) { break; }
    done += (gsize)w;
  }
  close(fd);
  ok = done == n;
  if (!ok) { g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "%s: %s", path, g_strerror(errno)); }
out:
  g_free(data);
  g_free(path);
  g_free(dir);
  g_strfreev(f);
  return ok;
}
