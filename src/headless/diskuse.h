/* diskuse.h — how much disk IonoSpotter's own data takes, over time.
 *
 * Statistics → CPU's card shows it under the CPU (2026-12-09, Dan: "graf
 * zaplnění disku daty z ionospotteru (metadata, spoty, iq nahrávky...) který
 * bude vidět jen lokálně"): the LAN and the manager get it in stats.json
 * ("disk"), a visitor from outside never.
 *
 * A sample every 10 min on its own thread (a walk of the directories: lstat,
 * st_blocks — what the files take on the disk, not their length; symlinks
 * not followed), the categories:
 *
 *   db        the spot database (<db dir> but analysis.db*)
 *   analysis  analysis.db* (the development database)
 *   archive   [archive] dir (the spots, a gzip file a day)
 *   record    [record] dir (IQ recordings)
 *   datalog   [datalog] dir (data for development)
 *   stats     the state dir's histories: stats.bin*, phase-*.bin, digi-*.bin,
 *             prop-*.tsv, disk-hist.tsv, igate-hist.tsv
 *   ohf       what OHF kept (<state>/ohf: the frames' day logs, a link's files)
 *   other     the rest of the state dir (spot log, WSPR/JS8/JTTY lists,
 *             VOACAP, TLS, …)
 *
 * A directory inside another category's (the db dir inside the state dir) is
 * counted only in its own; two categories on the same directory count once
 * (the first). free/total = the file system the state dir is on.
 * <state>/disk-hist.tsv keeps the samples: every one for 14 days, then one an
 * hour, 2 years.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

enum {
  SKIM_DISK_DB, SKIM_DISK_ANALYSIS, SKIM_DISK_ARCHIVE, SKIM_DISK_RECORD, SKIM_DISK_DATALOG,
  SKIM_DISK_STATS, SKIM_DISK_OTHER,
  SKIM_DISK_OHF,                       /* last: a history file of before (7 categories) still reads */
  SKIM_DISK_NCAT
};

typedef struct {
  const char *state_dir;               /* <state>/ionospotter                */
  const char *db_dir;                  /* NULL: none                         */
  const char *archive_dir;
  const char *record_dir;
  const char *datalog_dir;
  const char *ohf_dir;                 /* NULL: none (OHF keeps nothing)     */
  const char *hist_path;               /* NULL: <state_dir>/disk-hist.tsv    */
  guint       every_s;                 /* 0: 600; G_MAXUINT: 600, no thread (a gate samples) */
  guint       first_s;                 /* the first sample after the start (0: at once) */
} SkimHdDiskConfig;

typedef struct _SkimHdDisk SkimHdDisk;

SkimHdDisk *skim_hd_disk_new(const SkimHdDiskConfig *cfg);   /* starts its thread */
void        skim_hd_disk_free(SkimHdDisk *d);

/* One sample now, on the caller's thread (the gate's). */
void        skim_hd_disk_sample(SkimHdDisk *d, gint64 now_s);

/* ,"disk":{…} for stats.json's buckets (t0 unix s, step s, n): each
 * category's bytes, free and total — the bucket's last sample, null where it
 * has none — and "now" (the newest sample, with "fs": each directory's file
 * system once). The leading comma included; "" before any sample. */
void        skim_hd_disk_json(SkimHdDisk *d, GString *o, gint64 t0, guint step, guint n);

G_END_DECLS
