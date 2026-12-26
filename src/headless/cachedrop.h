/* cachedrop.h — the page cache of the files this program only writes.
 *
 * [datalog] and [record] append gigabytes a day and nothing here reads them
 * back; the kernel keeps them all in the page cache, charged to the
 * service's cgroup, until it stands at MemoryHigh and stays there — and a
 * reclaim at the limit takes a part of the process into swap beside the
 * cache (hra3 2026-12-25: 5.4 GB of cache at a 10-GB limit, 0.56 GB of the
 * process in swap). What was read whole into memory at the start (stats.bin,
 * the phasing and digital histories, over a gigabyte) stays there a second
 * time, too. docs/STATISTICS.md "Memory given back".
 *
 * The thread ("skim-cache") walks its directories every pass: what a file
 * grew by goes to the disk (sync_file_range, and on an overlay the advice
 * itself; not waited for), and the pass after lets it out of the cache
 * (POSIX_FADV_DONTNEED) — a page still dirty
 * or being written stays, nothing is ever lost by it. No writer knows of
 * it. A file already there at the first pass is left alone up to its size
 * then. Symlinks are not followed.
 *
 * SKIM_CACHE_DROP=0: no thread.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <fcntl.h>
#include <glib.h>
#include <unistd.h>

G_BEGIN_DECLS

/* A file just read whole into memory: its clean pages out of the cache. */
static inline void skim_hd_cache_drop_file(const char *path) {
  const int fd = path ? open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW) : -1;
  if (fd < 0) { return; }
  (void)posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
  close(fd);
}

typedef struct _SkimHdCacheDrop SkimHdCacheDrop;

SkimHdCacheDrop *skim_hd_cache_drop_new(void);
/* dir and what is under it (a missing one: looked for again each pass);
 * before _start */
void     skim_hd_cache_drop_add(SkimHdCacheDrop *d, const char *dir);
/* A pass now, on the caller's thread (the gate's; the thread's own). */
void     skim_hd_cache_drop_pass(SkimHdCacheDrop *d);
void     skim_hd_cache_drop_start(SkimHdCacheDrop *d, guint every_s);   /* no directory: no thread */
/* Bytes written by others that the passes have let go so far. */
guint64  skim_hd_cache_drop_bytes(SkimHdCacheDrop *d);
void     skim_hd_cache_drop_free(SkimHdCacheDrop *d);

G_END_DECLS
