/* dbq.c — see dbq.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "dbq.h"

#include <errno.h>
#include <gio/gio.h>
#include <sys/wait.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

typedef struct {
  char         *line;
  SkimHdDbqDone done;
  gpointer      user;
} Job;

struct _SkimHdDbq {
  char        *exe, *dir;
  gboolean     manager;
  GAsyncQueue *jobs;
  GThread     *thread;
  GPid         pid;                   /* the thread's helper, 0 = none          */
  int          in_fd, out_fd;
  GString     *rest;                  /* read past the last line               */
  gint64       fails_at[5];           /* the last restarts (monotonic µs)      */
  guint        starts, restarts, refused;
  GMutex       lock;                  /* the counters                          */
};

static Job STOP;

static void proc_kill(SkimHdDbq *q) {
  if (!q->pid) { return; }
  kill(q->pid, SIGKILL);
  waitpid(q->pid, NULL, 0);
  g_spawn_close_pid(q->pid);
  q->pid = 0;
  if (q->in_fd >= 0) { close(q->in_fd); }
  if (q->out_fd >= 0) { close(q->out_fd); }
  q->in_fd = q->out_fd = -1;
  g_string_truncate(q->rest, 0);
}

static gboolean proc_start(SkimHdDbq *q) {
  /* five restarts within a minute: down for that minute */
  const gint64 now = g_get_monotonic_time();
  if (q->fails_at[0] && now - q->fails_at[0] < 60 * G_TIME_SPAN_SECOND) { return FALSE; }
  const char *argv[] = { q->exe, "--dir", q->dir, "--role", q->manager ? "manager" : "public", NULL };
  GError *e = NULL;
  /* stderr stays ours (the log): the helper says there what its sandbox is */
  if (!g_spawn_async_with_pipes(NULL, (char **)argv, NULL,
                                G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_CLOEXEC_PIPES, NULL, NULL,
                                &q->pid, &q->in_fd, &q->out_fd, NULL, &e)) {
    g_warning("db: %s: %s", q->exe, e->message);
    g_clear_error(&e);
    q->pid = 0;
    q->in_fd = q->out_fd = -1;
    return FALSE;
  }
  g_mutex_lock(&q->lock);
  q->starts++;
  g_mutex_unlock(&q->lock);
  return TRUE;
}

static void failed(SkimHdDbq *q, const char *why) {
  g_warning("db: the %s query helper %s — restarted", q->manager ? "manager's" : "public", why);
  proc_kill(q);
  memmove(q->fails_at, q->fails_at + 1, sizeof(q->fails_at) - sizeof(q->fails_at[0]));
  q->fails_at[G_N_ELEMENTS(q->fails_at) - 1] = g_get_monotonic_time();
  g_mutex_lock(&q->lock);
  q->restarts++;
  g_mutex_unlock(&q->lock);
}

/* One question to the helper: its answer line, or NULL. */
static char *ask_one(SkimHdDbq *q, const char *line) {
  if (!q->pid && !proc_start(q)) { return NULL; }
  /* out: the line and its newline (a pipe: whole for a line this short) */
  char *l = g_strconcat(line, "\n", NULL);
  const size_t n = strlen(l);
  size_t done = 0;
  while (done < n) {
    const ssize_t w = write(q->in_fd, l + done, n - done);
    if (w < 0 && errno == EINTR) { continue; }
    if (w <= 0) { break; }
    done += (size_t)w;
  }
  g_free(l);
  if (done < n) { failed(q, "did not take a question"); return NULL; }
  /* back: up to the newline, within the timeout */
  const gint64 until = g_get_monotonic_time() + SKIM_HD_DBQ_TIMEOUT_MS * 1000;
  for (;;) {
    char *nl = memchr(q->rest->str, '\n', q->rest->len);
    if (nl) {
      char *ans = g_strndup(q->rest->str, (gsize)(nl - q->rest->str));
      g_string_erase(q->rest, 0, nl - q->rest->str + 1);
      return ans;
    }
    if (q->rest->len > (4u << 20)) { failed(q, "answered too much"); return NULL; }
    const gint64 left = (until - g_get_monotonic_time()) / 1000;
    if (left <= 0) { failed(q, "did not answer in time"); return NULL; }
    struct pollfd p = { .fd = q->out_fd, .events = POLLIN };
    const int pr = poll(&p, 1, (int)MIN(left, 1000));
    if (pr < 0 && errno == EINTR) { continue; }
    if (pr <= 0) { continue; }
    char buf[65536];
    const ssize_t r = read(q->out_fd, buf, sizeof(buf));
    if (r < 0 && errno == EINTR) { continue; }
    if (r <= 0) { failed(q, "ended"); return NULL; }
    g_string_append_len(q->rest, buf, r);
  }
}

static gpointer worker(gpointer user) {
  SkimHdDbq *q = user;
  for (;;) {
    Job *j = g_async_queue_pop(q->jobs);
    if (j == &STOP) { break; }
    char *ans = ask_one(q, j->line);
    j->done(ans, ans ? 200 : 503, j->user);
    g_free(j->line);
    g_free(j);
  }
  proc_kill(q);
  return NULL;
}

SkimHdDbq *skim_hd_dbq_new(const char *exe, const char *dir, gboolean manager) {
  signal(SIGPIPE, SIG_IGN);                    /* a helper that died: write() fails, no signal */
  SkimHdDbq *q = g_new0(SkimHdDbq, 1);
  q->exe = g_strdup(exe);
  q->dir = g_strdup(dir);
  q->manager = manager;
  q->in_fd = q->out_fd = -1;
  q->rest = g_string_new(NULL);
  q->jobs = g_async_queue_new();
  g_mutex_init(&q->lock);
  q->thread = g_thread_new(manager ? "skim-dbq-m" : "skim-dbq", worker, q);
  return q;
}

void skim_hd_dbq_free(SkimHdDbq *q) {
  if (!q) { return; }
  /* questions still waiting are answered 503 first (their callers wait) */
  Job *j;
  while ((j = g_async_queue_try_pop(q->jobs))) {
    if (j == &STOP) { continue; }
    j->done(NULL, 503, j->user);
    g_free(j->line);
    g_free(j);
  }
  g_async_queue_push(q->jobs, &STOP);
  g_thread_join(q->thread);
  g_async_queue_unref(q->jobs);
  g_string_free(q->rest, TRUE);
  g_mutex_clear(&q->lock);
  g_free(q->exe);
  g_free(q->dir);
  g_free(q);
}

gboolean skim_hd_dbq_ask(SkimHdDbq *q, const char *line, SkimHdDbqDone done, gpointer user) {
  if (!q || !line) { return FALSE; }
  if (g_async_queue_length(q->jobs) >= SKIM_HD_DBQ_QUEUE) {
    g_mutex_lock(&q->lock);
    q->refused++;
    g_mutex_unlock(&q->lock);
    return FALSE;
  }
  Job *j = g_new0(Job, 1);
  j->line = g_strdup(line);
  j->done = done;
  j->user = user;
  g_async_queue_push(q->jobs, j);
  return TRUE;
}

typedef struct { GMutex m; GCond c; gboolean done; char *ans; guint status; } Sync;

static void sync_done(char *json, guint status, gpointer user) {
  Sync *s = user;
  g_mutex_lock(&s->m);
  s->ans = json;
  s->status = status;
  s->done = TRUE;
  g_cond_signal(&s->c);
  g_mutex_unlock(&s->m);
}

char *skim_hd_dbq_ask_sync(SkimHdDbq *q, const char *line, guint *status) {
  Sync s = { 0 };
  g_mutex_init(&s.m);
  g_cond_init(&s.c);
  if (!skim_hd_dbq_ask(q, line, sync_done, &s)) {
    if (status) { *status = 503; }
    g_mutex_clear(&s.m);
    g_cond_clear(&s.c);
    return NULL;
  }
  g_mutex_lock(&s.m);
  while (!s.done) { g_cond_wait(&s.c, &s.m); }
  g_mutex_unlock(&s.m);
  g_mutex_clear(&s.m);
  g_cond_clear(&s.c);
  if (status) { *status = s.status; }
  return s.ans;
}

void skim_hd_dbq_counts(SkimHdDbq *q, guint *starts, guint *restarts, guint *refused) {
  g_mutex_lock(&q->lock);
  if (starts) { *starts = q->starts; }
  if (restarts) { *restarts = q->restarts; }
  if (refused) { *refused = q->refused; }
  g_mutex_unlock(&q->lock);
}

char *skim_hd_dbq_find(void) {
  char *self = g_file_read_link("/proc/self/exe", NULL);
  if (self) {
    char *dir = g_path_get_dirname(self);
    const char *const tries[] = { "ionospotter-dbq", "../ionospotter-dbq", NULL };
    for (const char *const *t = tries; *t; t++) {
      char *p = g_build_filename(dir, *t, NULL);
      if (g_file_test(p, G_FILE_TEST_IS_EXECUTABLE) && !g_file_test(p, G_FILE_TEST_IS_DIR)) {
        char *c = g_canonicalize_filename(p, NULL);
        g_free(p); g_free(dir); g_free(self);
        return c;
      }
      g_free(p);
    }
    g_free(dir);
    g_free(self);
  }
  return g_find_program_in_path("ionospotter-dbq");
}

static gboolean ok_chars(const char *s, gboolean key, gsize max) {
  const gsize n = strlen(s);
  if (!n || n > max) { return FALSE; }
  for (const char *c = s; *c; c++) {
    const gboolean fine = key ? ((*c >= 'a' && *c <= 'z') || *c == '_')
                              : (g_ascii_isalnum(*c) || strchr("/*._-", *c));
    if (!fine) { return FALSE; }
  }
  return TRUE;
}

char *skim_hd_dbq_line(const char *verb, const char *const *kv) {
  GString *o = g_string_new(verb);
  for (const char *const *p = kv; p && p[0] && p[1]; p += 2) {
    if (!p[1][0]) { continue; }
    /* st = the server's comparison: up to eight calls (server_q_main.c VAL_MAX) */
    if (!ok_chars(p[0], TRUE, 15) || !ok_chars(p[1], FALSE, strcmp(p[0], "st") == 0 ? 127 : 40)) {
      g_string_free(o, TRUE);
      return NULL;
    }
    g_string_append_printf(o, " %s=%s", p[0], p[1]);
  }
  return g_string_free(o, FALSE);
}
