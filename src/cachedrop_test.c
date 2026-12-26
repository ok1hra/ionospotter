/*
 * ionospotter-cachedrop-test — the page cache of what is only written
 * (src/headless/cachedrop.h).
 *
 * On a real file system (the directory it runs in: a tmpfs has no page cache
 * to let go; an overlay does, a container's volatile one too): 8 MiB
 * appended by a writer that knows nothing of it are in
 * the cache; the first pass that sees them sends them to the disk, the next
 * lets them go; what is appended later goes the same way, the bytes stay
 * byte for byte; a file that was there before the first pass keeps its
 * cache; a file cut short and written anew starts again; one two
 * directories down is found, a symlink's target is not touched; a file read
 * whole (skim_hd_cache_drop_file) goes at once; a pass sends to the disk by
 * itself, with no sync of anybody's; the thread works by itself
 * and stops at once; no directory = no thread.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE                    /* mincore, syncfs */
#endif
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#include "headless/cachedrop.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

#define MIB (1 << 20)

static char *top;                      /* everything of this run */

static void rm_all(void) {
  if (!top) { return; }
  char *argv[] = { (char *)"rm", (char *)"-rf", (char *)"--", top, NULL };
  g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL);
}

static void append(const char *path, guint mib, guint8 seed, const char *mode) {
  guint8 *b = g_malloc(MIB);
  FILE *f = fopen(path, mode);
  for (guint i = 0; f && i < mib; i++) {
    for (guint k = 0; k < MIB; k++) { b[k] = (guint8)(seed + i * 31 + k * 7 + (k >> 9)); }
    if (fwrite(b, 1, MIB, f) != MIB) { perror("fwrite"); }
  }
  if (f) { fclose(f); }
  g_free(b);
}

/* how much of the file is in the page cache, 0…1 */
static double cached(const char *path) {
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  struct stat st;
  if (fd < 0 || fstat(fd, &st) != 0 || st.st_size == 0) { if (fd >= 0) { close(fd); } return 0; }
  const gsize page = (gsize)sysconf(_SC_PAGESIZE), n = ((gsize)st.st_size + page - 1) / page;
  void *m = mmap(NULL, (gsize)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
  unsigned char *v = g_malloc0(n);
  gsize in = 0;
  if (m != MAP_FAILED && mincore(m, (gsize)st.st_size, v) == 0) {
    for (gsize i = 0; i < n; i++) { in += v[i] & 1; }
  }
  if (m != MAP_FAILED) { munmap(m, (gsize)st.st_size); }
  g_free(v);
  close(fd);
  return (double)in / (double)n;
}

static gboolean overlay;               /* the build's container (packaging/appimage) */

/* What was written is on the disk. `podman run --rm` mounts its overlay
 * volatile: there syncfs and fsync return 0 and write nothing (every page
 * stays dirty, so in the cache) — only sync() reaches the file system below. */
static void settle(void) {
  if (overlay) { sync(); return; }
  const int fd = open(top, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd >= 0) { syncfs(fd); close(fd); }
}

static char *sha(const char *path) {
  char *d = NULL, *s = NULL;
  gsize n;
  if (g_file_get_contents(path, &d, &n, NULL)) { s = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (guchar *)d, n); }
  g_free(d);
  return s;
}

int main(void) {
  char *cwd = g_get_current_dir();
  top = g_build_filename(cwd, "cachedrop-gate-XXXXXX", NULL);
  g_free(cwd);
  if (!g_mkdtemp(top)) { perror(top); return 1; }
  atexit(rm_all);
  struct statfs fs = { 0 };
  if (statfs(top, &fs) == 0 && (fs.f_type == 0x01021994 || fs.f_type == (__typeof__(fs.f_type))0x858458f6)) {
    printf("SKIP: %s is on a tmpfs — no page cache to let go\n", top);
    return 77;
  }
  overlay = fs.f_type == 0x794c7630;
  char *root = g_build_filename(top, "data", NULL), *deep = g_build_filename(root, "pc2", "20261225-000000Z", NULL),
       *old = g_build_filename(root, "old.bin", NULL), *a = g_build_filename(root, "a.bin", NULL),
       *b = g_build_filename(deep, "b.bin", NULL), *out = g_build_filename(top, "outside.bin", NULL),
       *ln = g_build_filename(root, "link.bin", NULL), *want = g_build_filename(top, "want.bin", NULL);
  g_mkdir_with_parents(deep, 0700);
  append(old, 4, 1, "wb");
  append(out, 4, 2, "wb");
  settle();
  if (symlink(out, ln) != 0) { perror("symlink"); }

  SkimHdCacheDrop *d = skim_hd_cache_drop_new();
  skim_hd_cache_drop_add(d, root);
  skim_hd_cache_drop_add(d, "/nonexistent/ionospotter");
  skim_hd_cache_drop_pass(d);
  append(a, 8, 3, "ab");
  append(b, 8, 4, "ab");
  const double before = cached(a);
  skim_hd_cache_drop_pass(d);
  check("written: in the cache", before > 0.99);
  check("the pass that first sees it lets nothing go", skim_hd_cache_drop_bytes(d) == 0);
  settle();
  skim_hd_cache_drop_pass(d);
  printf("  a %.3f, two down %.3f, old %.3f, outside %.3f in the cache\n", cached(a), cached(b), cached(old), cached(out));
  check("the next pass: gone from the cache", cached(a) < 0.05);
  check("… two directories down too", cached(b) < 0.05);
  check("… counted", skim_hd_cache_drop_bytes(d) == 16u * MIB);
  check("a file of before the first pass keeps its cache", cached(old) > 0.99);
  check("a symlink's target too", cached(out) > 0.99);

  append(a, 2, 9, "ab");
  skim_hd_cache_drop_pass(d);
  settle();
  skim_hd_cache_drop_pass(d);
  check("what is appended later goes as well", cached(a) < 0.05 && skim_hd_cache_drop_bytes(d) == 18u * MIB);
  skim_hd_cache_drop_pass(d);
  check("nothing new: nothing done", skim_hd_cache_drop_bytes(d) == 18u * MIB);
  append(want, 8, 3, "wb");
  append(want, 2, 9, "ab");
  char *s1 = sha(a), *s2 = sha(want);
  check("the file is byte for byte what was written", s1 && g_strcmp0(s1, s2) == 0);
  g_free(s1);
  g_free(s2);

  append(a, 1, 5, "wb");                           /* cut and written anew, shorter */
  skim_hd_cache_drop_pass(d);
  settle();
  skim_hd_cache_drop_pass(d);
  check("cut and written anew: from its beginning", cached(a) < 0.05 && skim_hd_cache_drop_bytes(d) == 19u * MIB);
  g_unlink(a);
  skim_hd_cache_drop_pass(d);                      /* a deleted file: no more of it */

  /* The passes alone, no sync: a slow disk gets a longer try, but all of them
   * end before the kernel writes by itself (dirty_expire, 30 s). */
  double left = 1;
  for (guint t = 1; t <= 4 && left >= 0.05; t++) {
    append(a, 2, (guint8)(20 + t), "wb");
    skim_hd_cache_drop_pass(d);
    g_usleep(t * G_USEC_PER_SEC / 2);
    skim_hd_cache_drop_pass(d);
    left = cached(a);
    g_unlink(a);
    skim_hd_cache_drop_pass(d);
  }
  check("a pass sends it to the disk by itself", left < 0.05);
  skim_hd_cache_drop_free(d);

  check("before: the old file in the cache", cached(old) > 0.99);
  skim_hd_cache_drop_file(old);
  check("a file read whole: out at once", cached(old) < 0.05);
  skim_hd_cache_drop_file(NULL);
  skim_hd_cache_drop_file("/nonexistent/ionospotter");

  d = skim_hd_cache_drop_new();
  skim_hd_cache_drop_add(d, root);
  skim_hd_cache_drop_start(d, 1);
  g_usleep(300000);
  append(a, 4, 6, "ab");
  gint64 t0 = g_get_monotonic_time();
  while (skim_hd_cache_drop_bytes(d) < 4u * MIB && g_get_monotonic_time() - t0 < 10 * G_USEC_PER_SEC) { g_usleep(50000); }
  check("the thread does it by itself", skim_hd_cache_drop_bytes(d) == 4u * MIB);
  skim_hd_cache_drop_free(d);
  d = skim_hd_cache_drop_new();
  skim_hd_cache_drop_add(d, root);
  skim_hd_cache_drop_start(d, 3600);
  g_usleep(100000);
  t0 = g_get_monotonic_time();
  skim_hd_cache_drop_free(d);
  check("its stop does not wait out the hour", g_get_monotonic_time() - t0 < G_USEC_PER_SEC);
  d = skim_hd_cache_drop_new();
  skim_hd_cache_drop_start(d, 1);                  /* no directory: no thread */
  skim_hd_cache_drop_free(d);
  check("no object: nothing", skim_hd_cache_drop_bytes(NULL) == 0);
  g_free(root); g_free(deep); g_free(old); g_free(a); g_free(b); g_free(out); g_free(ln); g_free(want);
  printf("%d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
