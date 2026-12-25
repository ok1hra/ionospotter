/* memuse.c — how much memory the process takes, and what malloc does with it
 * (memuse.h).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "headless/memuse.h"

#include <stdio.h>
#include <string.h>

#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
#include <malloc.h>
#define HAVE_MALLINFO2 1
#endif

/* "Key:   1234 kB" lines of a /proc file: each key asked, in bytes (-1: not there). */
static void proc_kb(const char *path, const char *const *keys, gint64 *out, guint n) {
  for (guint i = 0; i < n; i++) { out[i] = -1; }
  FILE *f = fopen(path, "r");
  if (!f) { return; }
  char line[256];
  while (fgets(line, sizeof(line), f)) {
    for (guint i = 0; i < n; i++) {
      const size_t kl = strlen(keys[i]);
      unsigned long long kb;
      if (strncmp(line, keys[i], kl) == 0 && line[kl] == ':' &&
          sscanf(line + kl + 1, "%llu", &kb) == 1) {
        out[i] = (gint64)kb * 1024;
      }
    }
  }
  fclose(f);
}

/* RssAnon + VmSwap of pid's children and theirs (depth ≤ 4), into *sum, *n. */
static void children_mem(const char *pid, guint depth, gint64 *sum, guint *n) {
  char *tdir = g_strdup_printf("/proc/%s/task", pid);
  GDir *d = g_dir_open(tdir, 0, NULL);
  const char *tid;
  while (d && (tid = g_dir_read_name(d))) {       /* a child hangs off the thread that forked it */
    char *cf = g_strdup_printf("%s/%s/children", tdir, tid), *kids = NULL;
    if (g_file_get_contents(cf, &kids, NULL, NULL)) {
      char **v = g_strsplit_set(kids, " \n", -1);
      for (char **k = v; *k; k++) {
        if (!**k) { continue; }
        static const char *const KEYS[] = { "RssAnon", "VmSwap" };
        gint64 kv[2];
        char *st = g_strdup_printf("/proc/%s/status", *k);
        proc_kb(st, KEYS, kv, 2);
        g_free(st);
        if (kv[0] >= 0) {                         /* a zombie has none: not counted */
          *sum += kv[0] + MAX(kv[1], 0);
          (*n)++;
        }
        if (depth < 4) { children_mem(*k, depth + 1, sum, n); }
      }
      g_strfreev(v);
      g_free(kids);
    }
    g_free(cf);
  }
  if (d) { g_dir_close(d); }
  g_free(tdir);
}

/* A cgroup v2 file's number in bytes; -1: none, unreadable or "max". */
static gint64 cg_bytes(const char *dir, const char *name) {
  char *p = g_build_filename(dir, name, NULL), *v = NULL;
  gint64 r = -1;
  if (g_file_get_contents(p, &v, NULL, NULL) && g_ascii_isdigit(v[0])) {
    r = (gint64)g_ascii_strtoull(v, NULL, 10);
  }
  g_free(v);
  g_free(p);
  return r;
}

/* Its cgroup's memory.current and memory.high (else memory.max). */
static void cgroup_mem(gint64 *current, gint64 *limit) {
  *current = *limit = -1;
  char *cg = NULL;
  if (!g_file_get_contents("/proc/self/cgroup", &cg, NULL, NULL)) { return; }
  char *line = strstr(cg, "0::");                 /* the v2 hierarchy's line */
  if (line && (line == cg || line[-1] == '\n')) {
    char *end = strchr(line, '\n');
    if (end) { *end = '\0'; }
    const char *fake = g_getenv("SKIM_MEMUSE_CGROUP");   /* the gate's stand-in directory */
    char *dir = fake ? g_strdup(fake) : g_build_filename("/sys/fs/cgroup", line + 3, NULL);
    *current = cg_bytes(dir, "memory.current");
    *limit = cg_bytes(dir, "memory.high");
    if (*limit < 0) { *limit = cg_bytes(dir, "memory.max"); }
    g_free(dir);
  }
  g_free(cg);
}

void skim_hd_memuse_read(SkimHdMemUse *out) {
  memset(out, 0, sizeof(*out));
  gint64 t0 = g_get_monotonic_time();
#ifdef HAVE_MALLINFO2
  const struct mallinfo2 mi = mallinfo2();
  out->have_malloc = TRUE;
  out->arena = mi.arena;
  out->in_use = (guint64)mi.uordblks + mi.hblkhd;
  out->free = mi.fordblks;
  out->mmap = mi.hblkhd;
  out->mmap_n = mi.hblks;
  out->free_chunks = mi.ordblks;
  out->top_free = mi.keepcost;
  out->malloc_ms = (g_get_monotonic_time() - t0) / 1000.0;
#endif
  static const char *const ST[] = { "RssAnon", "RssFile", "VmSwap" };
  gint64 st[G_N_ELEMENTS(ST)];
  proc_kb("/proc/self/status", ST, st, G_N_ELEMENTS(ST));
  out->rss_anon = st[0];
  out->rss_file = st[1];
  out->swap = st[2];
  static const char *const SR[] = { "AnonHugePages" };
  t0 = g_get_monotonic_time();
  proc_kb("/proc/self/smaps_rollup", SR, &out->anon_huge, 1);
  out->smaps_ms = (g_get_monotonic_time() - t0) / 1000.0;
  children_mem("self", 1, &out->helpers, &out->helpers_n);
  cgroup_mem(&out->cgroup, &out->limit);
  out->t = g_get_real_time() / G_USEC_PER_SEC;
}

static void num(GString *json, const char *key, gint64 v) {
  if (v < 0) {
    g_string_append_printf(json, ",\"%s\":null", key);
  } else {
    g_string_append_printf(json, ",\"%s\":%" G_GINT64_FORMAT, key, v);
  }
}

void skim_hd_memuse_json(const SkimHdMemUse *m, GString *json) {
  if (!m || !m->t) {
    g_string_append(json, "null");
    return;
  }
  char a[G_ASCII_DTOSTR_BUF_SIZE], b[G_ASCII_DTOSTR_BUF_SIZE];
  g_string_append_printf(json, "{\"t\":%" G_GINT64_FORMAT, m->t);
  const gboolean mk = m->have_malloc;            /* no mallinfo2: those null */
  num(json, "in_use", mk ? (gint64)m->in_use : -1);
  num(json, "free", mk ? (gint64)m->free : -1);
  num(json, "arena", mk ? (gint64)m->arena : -1);
  num(json, "free_chunks", mk ? (gint64)m->free_chunks : -1);
  num(json, "top_free", mk ? (gint64)m->top_free : -1);
  num(json, "mmap", mk ? (gint64)m->mmap : -1);
  num(json, "mmap_n", mk ? (gint64)m->mmap_n : -1);
  num(json, "rss_anon", m->rss_anon);
  num(json, "rss_file", m->rss_file);
  num(json, "swap", m->swap);
  num(json, "anon_huge", m->anon_huge);
  num(json, "helpers", m->helpers);
  num(json, "helpers_n", m->helpers_n);
  num(json, "cgroup", m->cgroup);
  num(json, "limit", m->limit);
  g_ascii_formatd(a, sizeof(a), "%.2f", m->malloc_ms);
  g_ascii_formatd(b, sizeof(b), "%.2f", m->smaps_ms);
  g_string_append_printf(json, ",\"malloc_ms\":%s,\"smaps_ms\":%s", m->have_malloc ? a : "null", b);
  num(json, "trims", m->trims);
  num(json, "trim_t", m->trims ? m->trim_t : -1);
  num(json, "trim_bytes", m->trims ? m->trim_bytes : -1);
  g_ascii_formatd(a, sizeof(a), "%.1f", m->trim_ms);
  g_string_append_printf(json, ",\"trim_ms\":%s", m->trims ? a : "null");
  num(json, "cache_dropped", (gint64)m->cache_dropped);
  g_string_append_c(json, '}');
}

struct _SkimHdMem {
  GMutex       lock;
  GCond        cond;
  GThread     *thread;
  gboolean     stop;
  guint        every_s;
  SkimHdMemUse last;
  const gint  *calm;                   /* NULL: never trims */
};

gboolean skim_hd_mem_trim_due(const SkimHdMemUse *r, const SkimHdMemUse *last, guint64 min_free) {
  if (!min_free || !r->have_malloc || r->free < min_free || r->rss_anon < 0) { return FALSE; }
  if (!last->t) { return TRUE; }
  return r->t - last->t >= SKIM_MEM_TRIM_GAP_S &&
         r->rss_anon + MAX(r->swap, 0) >= last->rss_anon + MAX(last->swap, 0) + (gint64)(min_free / 2);
}

/* malloc's free pages back to the kernel; *r read again after it. */
static void trim(SkimHdMemUse *r) {
#ifdef HAVE_MALLINFO2
  const gint64 before = r->rss_anon + MAX(r->swap, 0), t0 = g_get_monotonic_time();
  malloc_trim(0);
  const double ms = (g_get_monotonic_time() - t0) / 1000.0;
  const guint n = r->trims + 1;
  skim_hd_memuse_read(r);
  r->trims = n;
  r->trim_t = r->t;
  r->trim_ms = ms;
  r->trim_bytes = MAX(before - r->rss_anon - MAX(r->swap, 0), 0);
  g_message("memory: malloc's free given back — the process %.0f MiB smaller, %.1f ms (%.0f MiB now)",
            r->trim_bytes / 1048576.0, ms, (r->rss_anon + MAX(r->swap, 0)) / 1048576.0);
#else
  (void)r;
#endif
}

static gpointer run(gpointer user) {
  SkimHdMem *m = user;
  const char *mib = g_getenv("SKIM_MEM_TRIM");
  const guint64 min_free = (mib && *mib ? g_ascii_strtoull(mib, NULL, 10) : SKIM_MEM_TRIM_MIB) << 20;
  SkimHdMemUse after = { 0 };                   /* the reading right after the last trim */
  gint64 next = g_get_monotonic_time();
  g_mutex_lock(&m->lock);
  while (!m->stop) {
    if (g_get_monotonic_time() < next) {
      g_cond_wait_until(&m->cond, &m->lock, next);
      continue;
    }
    const gint *calm = m->calm;
    g_mutex_unlock(&m->lock);
    SkimHdMemUse r;
    skim_hd_memuse_read(&r);
    r.trims = after.trims;
    r.trim_t = after.trim_t;
    r.trim_ms = after.trim_ms;
    r.trim_bytes = after.trim_bytes;
    if (calm && g_atomic_int_get(calm) && skim_hd_mem_trim_due(&r, &after, min_free)) {
      trim(&r);
      after = r;
    }
    next = g_get_monotonic_time() + (gint64)m->every_s * G_USEC_PER_SEC;
    g_mutex_lock(&m->lock);
    m->last = r;
  }
  g_mutex_unlock(&m->lock);
  return NULL;
}

SkimHdMem *skim_hd_mem_new(guint every_s) {
  SkimHdMem *m = g_new0(SkimHdMem, 1);
  m->every_s = every_s ? every_s : 60;
  g_mutex_init(&m->lock);
  g_cond_init(&m->cond);
  m->thread = g_thread_new("skim-mem", run, m);
  return m;
}

void skim_hd_mem_trim(SkimHdMem *m, const gint *calm) {
  g_mutex_lock(&m->lock);
  m->calm = calm;
  g_mutex_unlock(&m->lock);
}

void skim_hd_mem_get(SkimHdMem *m, SkimHdMemUse *out) {
  if (!m) {
    memset(out, 0, sizeof(*out));
    return;
  }
  g_mutex_lock(&m->lock);
  *out = m->last;
  g_mutex_unlock(&m->lock);
}

void skim_hd_mem_free(SkimHdMem *m) {
  if (!m) { return; }
  g_mutex_lock(&m->lock);
  m->stop = TRUE;
  g_cond_signal(&m->cond);
  g_mutex_unlock(&m->lock);
  g_thread_join(m->thread);
  g_mutex_clear(&m->lock);
  g_cond_clear(&m->cond);
  g_free(m);
}
