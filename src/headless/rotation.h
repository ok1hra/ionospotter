/* rotation.h — [rotation]: sets of bands that take turns on the receiver
 * (Dan, 2027-01-01: a 125-14 has 8 slots, the bands worth hearing are more;
 * the RBN Aggregator's "ini rotation" for CW Skimmer Server).
 *
 * A set = a start and the bands received from it to the next set's start:
 *   day=sunrise-30 40m,30m,20m,17m,15m,12m,10m
 *   night=1700 160m,80m,60m
 *   contest=0000 weekend 80m,40m,20m,15m,10m
 * The start: HHMM / HH:MM (UTC), or sunrise / sunset ±N minutes or ±Nh
 * (schedule.h's words; the sun at the station). One set is on at any time —
 * so the board's slots are counted set by set, whatever the sun does. Before
 * the day's first start the day's last set goes on (it began yesterday).
 * weekend: while a file has such sets, they alone take turns from Saturday
 * 00:00 to Monday 00:00 UTC (the Aggregator's contest rotation), the others
 * the rest of the week. A band no set names is on all the time.
 *
 * Copyright (C) 2027 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

#include "schedule.h"

G_BEGIN_DECLS

#define SKIM_ROT_MAX 8                   /* sets, as the Aggregator has        */

typedef struct {
  char         name[24];                 /* [A-Za-z0-9_-]                      */
  SkimSchedEnd start;
  gboolean     weekend;
  guint32      listed;                   /* config.c: the [bands] lines it names */
  guint32      bands;                    /* … the bands received in it (bit =
                                          * band index), the ones no set names
                                          * with them                          */
} SkimRotSet;

/* One line: *bands = the names after the start (g_strfreev). FALSE: *why. */
gboolean skim_rot_parse(const char *name, const char *text, SkimRotSet *s, char ***bands, char **why);
/* The start written back ("1700", "sunrise-30"). */
char    *skim_rot_start_text(const SkimRotSet *s);

/* The set on at unix time t (the sun at lat/lon; unused without a sun
 * start); -1 = none (no sets). */
int      skim_rot_at(const SkimRotSet *s, guint n, gint64 t, double lat, double lon);
/* The next change after t: its unix time (a whole minute) and the set that
 * comes on; 0 = none in the 8 days ahead. */
gint64   skim_rot_next(const SkimRotSet *s, guint n, gint64 t, double lat, double lon, int *next);

G_END_DECLS
