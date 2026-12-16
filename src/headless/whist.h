/* whist.h — the cluster's workers' machines in their hub's history.
 *
 * A worker needs no page of its own (Dan, 2026-12-16: "sub teoreticky
 * nepotřebuje web rozhraní … všechno by mělo být vidět v main, například
 * teplota sub CPU"): each minute it sends its hub, with its losses (MING),
 * its CPU load, its helpers' load, its hottest CPU sensor, the IQ it missed
 * and how many CPUs it has. The hub keeps them a worker by name, in the
 * same three rings as its own history (stats.h: a minute × 7 days, a
 * quarter hour × 90 days, an hour × 2 years), and /stats.json gives them on
 * the same buckets as everything else (the LAN and the manager only):
 *
 *   "workers": { "<name>": { "cpu": [v|null × n], "cpu_helpers": …,
 *                            "cpu_temp": …, "lost": …, "cpus": … }, … }
 *
 * cpu and cpu_helpers are % of one core (a bucket's mean), cpu_temp °C and
 * lost % the bucket's worst minute, cpus its last. A worker without a record
 * in the window is left out.
 *
 * A file a worker, <dir>/<name>.bin, written every 10 minutes and at the
 * end (whole, to a temp file renamed over it: ~1.2 MB).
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
