/* cachedrop.c — see cachedrop.h.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE                    /* sync_file_range */
#endif
#include "headless/cachedrop.h"

#include <dirent.h>
#include <string.h>
#include <sys/stat.h>

#define DEPTH 4                        /* <root>/workers/<worker>/<session>/<file> */

typedef struct { guint64 dev, ino; } Key;

typedef struct {
  Key    key;
  gint64 seen;                         /* its size at the last pass: up to here sent to the disk */
  gint64 done;                         /* up to here let out of the cache */
  guint  pass;
} File;

struct _SkimHdCacheDrop {
  GPtrArray  *dirs;                    /* char* */
  GHashTable *files;                   /* Key → File*: the passes' own */
  guint       pass;
  guint       every_s;
  GThread    *thread;
  GMutex      lock;                    /* bytes, stop */
  GCond       cond;
  gboolean    stop;
  guint64     bytes;
};

static guint key_hash(gconstpointer p) {
  const Key *k = p;
  const guint64 v = k->ino * 0x9E3779B97F4A7C15ull ^ k->dev;
  return (guint)(v ^ (v >> 32));
}

static gboolean key_equal(gconstpointer a, gconstpointer b) {
  const Key *x = a, *y = b;
  return x->dev == y->dev && x->ino == y->ino;
}

/* One regular file: what the last pass sent out goes from the cache, what
 * came since is sent out. */
static void one(SkimHdCacheDrop *d, int dfd, const char *name, const struct stat *st) {
  const Key k = { (guint64)st->st_dev, (guint64)st->st_ino };
  const gint64 size = st->st_size, page = sysconf(_SC_PAGESIZE);
  File *f = g_hash_table_lookup(d->files, &k);
  if (!f) {
    f = g_new0(File, 1);
    f->key = k;
    if (d->pass == 1) { f->seen = f->done = size / page * page; }   /* of before: not ours */
    g_hash_table_insert(d->files, &f->key, f);
  }
  f->pass = d->pass;
  if (size < f->seen) { f->seen = f->done = 0; }                     /* cut or written anew */
  const gint64 out = f->seen / page * page;                          /* the last page still grows */
  if (out <= f->done && size <= f->seen) { return; }
  const int fd = openat(dfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0) { return; }
  if (out > f->done && posix_fadvise(fd, f->done, out - f->done, POSIX_FADV_DONTNEED) == 0) {
    g_mutex_lock(&d->lock);
    d->bytes += (guint64)(out - f->done);
    g_mutex_unlock(&d->lock);
    f->done = out;
  }
  if (size > f->seen) {
    /* On an overlay (a container without a volume) sync_file_range returns 0
     * and sends nothing: it looks at the overlay's own, empty mapping. The
     * advice reaches the file below and starts its write-out too. Not for the
     * last page, which the writer still fills — and a length of 0 would be
     * the whole rest of the file. */
    const gint64 whole = size / page * page;
    (void)sync_file_range(fd, f->seen, size - f->seen, SYNC_FILE_RANGE_WRITE);
    if (whole > f->seen) { (void)posix_fadvise(fd, f->seen, whole - f->seen, POSIX_FADV_DONTNEED); }
    f->seen = size;
  }
  close(fd);
}

static void walk(SkimHdCacheDrop *d, int at, const char *name, guint depth) {
  const int fd = openat(at, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) { return; }
  DIR *dp = fdopendir(fd);
  if (!dp) { close(fd); return; }
  for (const struct dirent *e; (e = readdir(dp));) {
    struct stat st;
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 ||
        fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) { continue; }
    if (S_ISREG(st.st_mode)) {
      one(d, fd, e->d_name, &st);
    } else if (S_ISDIR(st.st_mode) && depth < DEPTH) {
      walk(d, fd, e->d_name, depth + 1);
    }
  }
  closedir(dp);
}

static gboolean gone(gpointer key, gpointer value, gpointer user) {
  (void)key;
  return ((const File *)value)->pass != ((const SkimHdCacheDrop *)user)->pass;
}

void skim_hd_cache_drop_pass(SkimHdCacheDrop *d) {
  d->pass++;
  for (guint i = 0; i < d->dirs->len; i++) { walk(d, AT_FDCWD, d->dirs->pdata[i], 1); }
  g_hash_table_foreach_remove(d->files, gone, d);      /* deleted ones */
}

static gpointer run(gpointer user) {
  SkimHdCacheDrop *d = user;
  g_mutex_lock(&d->lock);
  while (!d->stop) {
    g_mutex_unlock(&d->lock);
    skim_hd_cache_drop_pass(d);
    const gint64 next = g_get_monotonic_time() + (gint64)d->every_s * G_USEC_PER_SEC;
    g_mutex_lock(&d->lock);
    while (!d->stop && g_cond_wait_until(&d->cond, &d->lock, next)) { }
  }
  g_mutex_unlock(&d->lock);
  return NULL;
}

SkimHdCacheDrop *skim_hd_cache_drop_new(void) {
  SkimHdCacheDrop *d = g_new0(SkimHdCacheDrop, 1);
  d->dirs = g_ptr_array_new_with_free_func(g_free);
  d->files = g_hash_table_new_full(key_hash, key_equal, NULL, g_free);
  g_mutex_init(&d->lock);
  g_cond_init(&d->cond);
  return d;
}

void skim_hd_cache_drop_add(SkimHdCacheDrop *d, const char *dir) {
  if (d && dir && *dir) { g_ptr_array_add(d->dirs, g_strdup(dir)); }
}

void skim_hd_cache_drop_start(SkimHdCacheDrop *d, guint every_s) {
  const char *off = g_getenv("SKIM_CACHE_DROP");
  if (!d || d->thread || !d->dirs->len || (off && strcmp(off, "0") == 0)) { return; }
  d->every_s = MAX(every_s, 1u);
  d->thread = g_thread_new("skim-cache", run, d);
}

guint64 skim_hd_cache_drop_bytes(SkimHdCacheDrop *d) {
  if (!d) { return 0; }
  g_mutex_lock(&d->lock);
  const guint64 b = d->bytes;
  g_mutex_unlock(&d->lock);
  return b;
}

void skim_hd_cache_drop_free(SkimHdCacheDrop *d) {
  if (!d) { return; }
  g_mutex_lock(&d->lock);
  d->stop = TRUE;
  g_cond_signal(&d->cond);
  g_mutex_unlock(&d->lock);
  if (d->thread) { g_thread_join(d->thread); }
  g_hash_table_unref(d->files);
  g_ptr_array_unref(d->dirs);
  g_mutex_clear(&d->lock);
  g_cond_clear(&d->cond);
  g_free(d);
}
