/* memuse.h — how much memory the process takes, and what malloc does with it.
 *
 * status.json "memory" (2026-12-19, Dan: "připrav mallinfo2 do status.json"),
 * for the LAN and the manager only. hra3's process grew from 0.9 GB
 * (2026-12-03) to 5.4 GB (12-17), in steps with the load (the sunrise
 * interferer: +0.8 GB in a minute) that never came back, and from outside
 * nobody could tell the data the decoders hold from what malloc keeps
 * after a peak. This says it:
 *
 *   in_use      bytes malloc handed out and the program still holds
 *               (mallinfo2 uordblks + hblkhd: in the arenas and mmapped)
 *   free        bytes malloc keeps in its arenas, handed out to nobody
 *               (fordblks — freed after a peak, or between live chunks)
 *   arena       bytes of the arenas (sbrk'd main + every thread's heaps;
 *               mallinfo2 sums them all), free_chunks the free chunks in them
 *   mmap        bytes of the chunks malloc mmapped on their own (≥ its
 *               threshold), mmap_n how many
 *   top_free    of free, what the main arena could give back (keepcost)
 *   rss_anon, rss_file, swap   /proc/self/status (RssAnon, RssFile, VmSwap)
 *   anon_huge   of rss_anon, in transparent huge pages (smaps_rollup
 *               AnonHugePages)
 *   helpers, helpers_n   the helper programs it runs (its children and
 *               theirs: ionospotter-ft8d, -js8d, -jttyd, -ohfd, -wsprd, -dbq …),
 *               RssAnon + VmSwap summed, and how many
 *   cgroup, limit        its cgroup (v2): memory.current — the page cache
 *               too, which the kernel takes back first — and memory.high,
 *               else memory.max (a systemd unit's MemoryHigh / MemoryMax);
 *               null when there is none (no cgroup v2, or "max")
 *   malloc_ms, smaps_ms        what reading them took
 *
 * A reading a minute on its own thread: mallinfo2 walks every arena's free
 * lists under that arena's lock, smaps_rollup the page tables — never on the
 * main loop, never on a request. Without glibc ≥ 2.33 the malloc numbers are
 * null and the rest is there.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  gint64   t;                          /* the reading's UTC s (0: none yet)   */
  gboolean have_malloc;                /* mallinfo2 there (glibc ≥ 2.33)     */
  guint64  arena, in_use, free, mmap, mmap_n, free_chunks, top_free;
  gint64   rss_anon, rss_file, swap, anon_huge;   /* bytes, -1 unknown        */
  gint64   helpers;                    /* bytes (0: none running)            */
  guint    helpers_n;
  gint64   cgroup, limit;              /* bytes, -1 none                     */
  double   malloc_ms, smaps_ms;
} SkimHdMemUse;

/* A reading now, on the caller's thread. */
void skim_hd_memuse_read(SkimHdMemUse *out);

/* {"t":…,…} — one level, no object inside (status_public cuts it whole);
 * null while m->t is 0. */
void skim_hd_memuse_json(const SkimHdMemUse *m, GString *json);

typedef struct _SkimHdMem SkimHdMem;

SkimHdMem *skim_hd_mem_new(guint every_s);     /* its thread: a reading at once, then every_s (0: 60) */
void       skim_hd_mem_get(SkimHdMem *m, SkimHdMemUse *out);   /* the last reading (t 0: none) */
void       skim_hd_mem_free(SkimHdMem *m);

G_END_DECLS
