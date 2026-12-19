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
  g_ascii_formatd(a, sizeof(a), "%.2f", m->malloc_ms);
  g_ascii_formatd(b, sizeof(b), "%.2f", m->smaps_ms);
  g_string_append_printf(json, ",\"malloc_ms\":%s,\"smaps_ms\":%s}", m->have_malloc ? a : "null", b);
}

struct _SkimHdMem {
  GMutex       lock;
  GCond        cond;
  GThread     *thread;
  gboolean     stop;
  guint        every_s;
  SkimHdMemUse last;
};

static gpointer run(gpointer user) {
  SkimHdMem *m = user;
  gint64 next = g_get_monotonic_time();
  g_mutex_lock(&m->lock);
  while (!m->stop) {
    if (g_get_monotonic_time() < next) {
      g_cond_wait_until(&m->cond, &m->lock, next);
      continue;
    }
    g_mutex_unlock(&m->lock);
    SkimHdMemUse r;
    skim_hd_memuse_read(&r);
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
