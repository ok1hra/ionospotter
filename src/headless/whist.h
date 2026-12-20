/* whist.h — the cluster's workers' machines in their hub's history.
 *
 * A worker needs no page of its own (Dan, 2026-12-16: "sub teoreticky
 * nepotřebuje web rozhraní … všechno by mělo být vidět v main, například
 * teplota sub CPU"): each minute it sends its hub, with its losses (MING),
 * its CPU load, its helpers' load, its hottest CPU sensor, the IQ it missed,
 * how many CPUs it has and, since 2026-12-19 (Dan: "k workers grafu i graf
 * ram memory"), the memory its IonoSpotter takes (memuse.h: the process
 * resident and in swap, its helper programs). The hub keeps them a worker
 * by name, in the same three rings as its own history (stats.h: a minute ×
 * 7 days, a quarter hour × 90 days, an hour × 2 years), and /stats.json
 * gives them on the same buckets as everything else (the LAN and the
 * manager only):
 *
 *   "workers": { "<name>": { "cpu": [v|null × n], "cpu_helpers": …,
 *                            "cpu_temp": …, "lost": …, "cpus": …,
 *                            "mem_anon": …, "mem_swap": …, "mem_helpers": …,
 *                            "pipe_drop": …, …, "v4_late_mean": … }, … }
 *
 * cpu and cpu_helpers are % of one core (a bucket's mean), cpu_temp °C and
 * lost % the bucket's worst minute, cpus its last, mem_* MiB (a bucket's
 * mean; stats.json's own series of the same names are this PC's). A worker
 * without a record in the window is left out; an older worker sends no
 * memory (null).
 *
 * Its losses (2026-12-20, Dan: "zobrazují se někde losses na workerech?"):
 * what its decoders let go, as stats.json's own series of the same names
 * (the hub's include them, summed: hub_min) — pipe_drop … js8_periods the
 * bucket's sum, digi_drop and v4_late its worst minute, lost_mean,
 * digi_drop_mean and v4_late_mean the mean of its minutes. Taken from the
 * MING line's losses (a worker of 0.17.0 on sends them), never sent again
 * as its machine: SKIM_WH_MACHINE_N.
 *
 * A file a worker, <dir>/<name>.bin, written every 10 minutes and at the
 * end (whole, to a temp file renamed over it: ~4.5 MB). A version-1 file
 * (until 2026-12-19, no memory) and a version-2 one (until 2026-12-20, no
 * losses) are carried over, what they did not keep null.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

enum {
  SKIM_WH_CPU,                         /* % of one core, its process          */
  SKIM_WH_CPU_HELPERS,                 /* % of one core, its helper decoders  */
  SKIM_WH_CPU_TEMP,                    /* °C, the hottest sensor's peak       */
  SKIM_WH_LOST,                        /* % of the IQ it missed, worst        */
  SKIM_WH_CPUS,                        /* its CPUs                            */
  SKIM_WH_MEM_ANON,                    /* MiB, its process resident (RssAnon) */
  SKIM_WH_MEM_SWAP,                    /* MiB, … in swap (VmSwap)             */
  SKIM_WH_MEM_HELPERS,                 /* MiB, its helper programs (RssAnon + VmSwap) */
  SKIM_WH_MACHINE_N,                   /* the ones above: MING's machine part  */
  SKIM_WH_PIPE_DROP = SKIM_WH_MACHINE_N, /* CW/RTTY blocks dropped, the sum    */
  SKIM_WH_PIPE_BLOCKS,                 /* … of the blocks handed over          */
  SKIM_WH_FT8_SKIP,                    /* FT8/FT4 cycles skipped, the sum      */
  SKIM_WH_FT8_CYCLES,                  /* … of the cycles                      */
  SKIM_WH_JS8_SKIP,                    /* JS8 periods skipped, the sum         */
  SKIM_WH_JS8_PERIODS,                 /* … of the periods                     */
  SKIM_WH_DIGI_DROP,                   /* % of the digital front ends' IQ dropped, worst */
  SKIM_WH_V4_LATE,                     /* % of CW v4's windows late, worst     */
  SKIM_WH_LOST_MEAN,                   /* lost, the mean of its minutes        */
  SKIM_WH_DIGI_DROP_MEAN,              /* digi_drop, … the mean                */
  SKIM_WH_V4_LATE_MEAN,                /* v4_late, … the mean                  */
  SKIM_WH_N,
};
/* the names, as in MING and stats.json */
extern const char *const SKIM_WH_KEY[SKIM_WH_N];

typedef struct _SkimHdWhist SkimHdWhist;

/* The files under dir loaded (dir made when written). */
SkimHdWhist *skim_hd_whist_new(const char *dir);
/* Saves, frees. */
void         skim_hd_whist_free(SkimHdWhist *w);
/* A worker's minute (unix minute; NAN = not known). Any thread. */
void         skim_hd_whist_put(SkimHdWhist *w, const char *worker, gint64 minute, const float v[SKIM_WH_N]);
/* Every worker's file whose rings changed. */
gboolean     skim_hd_whist_save(SkimHdWhist *w, GError **error);
/* ,"workers":{…} on stats.json's buckets: t0 unix s, step and res in
 * minutes (res picks the ring: 1, 15 or 60), n buckets. Nothing without a
 * worker that has a record there. */
void         skim_hd_whist_json(SkimHdWhist *w, GString *o, gint64 t0, guint step_min, guint res_min, guint n);

G_END_DECLS
