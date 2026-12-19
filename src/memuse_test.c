/*
 * ionospotter-memuse-test — how much memory the process takes, and what
 * malloc does with it (src/headless/memuse.h).
 *
 * 62.5 MiB in 32-KiB chunks: in use and resident; every other chunk freed:
 * in use down by half, the arena not, malloc's free up by that half (the
 * holes between live chunks — what a peak leaves behind); a thread's chunks
 * (its own arena) counted too; a chunk over mmap's threshold in mmap; the
 * JSON one level (status_public cuts it whole), null with no reading; the
 * thread's first reading at once, its stop at once.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "headless/memuse.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

#define MIB (1024.0 * 1024.0)
#define CHUNK (32 * 1024)
#define NCHUNK 2000
#define TCHUNK 512

static char *chunk[NCHUNK];            /* global: the compiler keeps them */
static char *tchunk[TCHUNK];

static void show(const char *what, const SkimHdMemUse *m) {
  printf("  %-22s in_use %7.1f  free %6.1f  arena %7.1f  mmap %6.1f (%" G_GUINT64_FORMAT ")  "
         "chunks %6" G_GUINT64_FORMAT "  rss_anon %7.1f  huge %6.1f MiB  %.2f + %.2f ms\n",
         what, m->in_use / MIB, m->free / MIB, m->arena / MIB, m->mmap / MIB, m->mmap_n,
         m->free_chunks, m->rss_anon / MIB, m->anon_huge / MIB, m->malloc_ms, m->smaps_ms);
}

typedef struct {
  GMutex lock;
  GCond  cond;
  int    phase;                        /* 1 allocated, 2 may free */
} Sync;

static gpointer other(gpointer user) {
  Sync *s = user;
  for (int i = 0; i < TCHUNK; i++) {
    tchunk[i] = malloc(CHUNK);
    memset(tchunk[i], i, CHUNK);
  }
  g_mutex_lock(&s->lock);
  s->phase = 1;
  g_cond_signal(&s->cond);
  while (s->phase != 2) { g_cond_wait(&s->cond, &s->lock); }
  g_mutex_unlock(&s->lock);
  for (int i = 0; i < TCHUNK; i++) { free(tchunk[i]); }
  return NULL;
}

/* "key":N of a one-level object (-2: no key, -1: null) */
static gint64 jnum(const char *j, const char *key) {
  char *k = g_strdup_printf("\"%s\":", key);
  const char *v = strstr(j, k);
  const size_t kl = strlen(k);
  g_free(k);
  if (!v) { return -2; }
  if (strncmp(v + kl, "null", 4) == 0) { return -1; }
  return g_ascii_strtoll(v + kl, NULL, 10);
}

int main(void) {
  SkimHdMemUse r0, r1, r2, r3, r4;
  skim_hd_memuse_read(&r0);
  show("at the start", &r0);
  check("a reading has its time", r0.t > 1700000000);
  check("RssAnon, RssFile and VmSwap read", r0.rss_anon > 0 && r0.rss_file > 0 && r0.swap >= 0);
  check("smaps_rollup's AnonHugePages read", r0.anon_huge >= 0);

  for (int i = 0; i < NCHUNK; i++) {
    chunk[i] = malloc(CHUNK);
    memset(chunk[i], i, CHUNK);
  }
  skim_hd_memuse_read(&r1);
  show("62.5 MiB allocated", &r1);
  const double all = (double)NCHUNK * CHUNK;
  check("resident by them", r1.rss_anon - r0.rss_anon >= 0.9 * all);

  for (int i = 0; i < NCHUNK; i += 2) { free(chunk[i]); chunk[i] = NULL; }
  skim_hd_memuse_read(&r2);
  show("every other freed", &r2);

  if (r0.have_malloc) {
    check("in use up by them", (double)r1.in_use - r0.in_use >= 0.98 * all);
    check("in use down by the half freed", (double)r1.in_use - r2.in_use >= 0.48 * all);
    check("malloc's free up by that half", (double)r2.free - r1.free >= 0.48 * all);
    check("the holes counted as free chunks", r2.free_chunks >= r1.free_chunks + NCHUNK / 2 - 10);
    check("the arena not given back", (double)r2.arena >= (double)r1.arena - 0.02 * all);
    check("arena = in use (but mmap) + free", r2.arena == r2.in_use - r2.mmap + r2.free);
    check("still resident", (double)r2.rss_anon >= (double)r1.rss_anon - 0.02 * all);

    Sync s = { 0 };
    g_mutex_init(&s.lock);
    g_cond_init(&s.cond);
    GThread *th = g_thread_new("memuse-other", other, &s);
    g_mutex_lock(&s.lock);
    while (s.phase != 1) { g_cond_wait(&s.cond, &s.lock); }
    g_mutex_unlock(&s.lock);
    skim_hd_memuse_read(&r3);
    show("+16 MiB in a thread", &r3);
    check("another thread's arena counted", (double)r3.in_use - r2.in_use >= 0.98 * TCHUNK * CHUNK);
    g_mutex_lock(&s.lock);
    s.phase = 2;
    g_cond_signal(&s.cond);
    g_mutex_unlock(&s.lock);
    g_thread_join(th);
    g_mutex_clear(&s.lock);
    g_cond_clear(&s.cond);

    const size_t big = 40u << 20;      /* over the threshold's ceiling (32 MiB) */
    char *b = malloc(big);
    b[0] = 1;
    b[big - 1] = 1;
    skim_hd_memuse_read(&r4);
    show("+40 MiB in one", &r4);
    check("a big chunk in mmap", r4.mmap >= r3.mmap + big && r4.mmap_n >= r3.mmap_n + 1);
    check("… and in use (the thread's chunks freed, headers and all)",
          r4.in_use + (guint64)TCHUNK * (CHUNK + 64) >= r3.in_use + big);
    free(b);
    check("reading it takes under a second", r4.malloc_ms < 1000 && r4.smaps_ms < 1000);
  } else {
    printf("  (no mallinfo2 here: the malloc numbers are not checked)\n");
  }

  GString *j = g_string_new(NULL);
  skim_hd_memuse_json(&r2, j);
  printf("  %s\n", j->str);
  check("JSON: an object", j->str[0] == '{' && j->str[j->len - 1] == '}');
  check("JSON: one level, nothing nested", !strchr(j->str + 1, '{') && strchr(j->str, '}') == j->str + j->len - 1);
  check("JSON: in_use as read", !r2.have_malloc ? jnum(j->str, "in_use") == -1
                                                : jnum(j->str, "in_use") == (gint64)r2.in_use);
  check("JSON: free, rss_anon, swap, anon_huge there",
        jnum(j->str, "free") != -2 && jnum(j->str, "rss_anon") == r2.rss_anon &&
        jnum(j->str, "swap") == r2.swap && jnum(j->str, "anon_huge") == r2.anon_huge);
  SkimHdMemUse none = { 0 };
  g_string_truncate(j, 0);
  skim_hd_memuse_json(&none, j);
  check("JSON: null before the first reading", strcmp(j->str, "null") == 0);
  g_string_truncate(j, 0);
  skim_hd_memuse_json(NULL, j);
  check("JSON: null without one", strcmp(j->str, "null") == 0);
  g_string_free(j, TRUE);

  SkimHdMem *m = skim_hd_mem_new(3600);
  SkimHdMemUse got = { 0 };
  for (int i = 0; i < 500 && !got.t; i++) {
    g_usleep(10000);
    skim_hd_mem_get(m, &got);
  }
  check("the thread's first reading at once", got.t > 0 && got.rss_anon > 0);
  const gint64 t0 = g_get_monotonic_time();
  skim_hd_mem_free(m);
  check("its stop does not wait out the hour", g_get_monotonic_time() - t0 < G_USEC_PER_SEC);
  skim_hd_mem_get(NULL, &got);
  check("no object: no reading", got.t == 0);

  for (int i = 1; i < NCHUNK; i += 2) { free(chunk[i]); }
  printf("%d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
