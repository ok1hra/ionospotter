/* merge.h — the stations' spots as one stream (docs/SERVER.md "One
 * station, many spotters"): a spot joins the entry of the same call, band
 * and mode while its frequency is within 300 Hz (CW, RTTY) or 50 Hz (the
 * digital modes: dial + audio) of the entry's and it came within 10 min of
 * the entry's newest; the entry keeps each spotter once, at its newest spot.
 * The page lists an entry once, its first spotter in From, the others
 * behind a "+N"; entries 2 h old go.
 *
 * Threading: one thread (the server's main loop).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include "../headless/uplink_proto.h"

G_BEGIN_DECLS

#define SKIM_SRV_MERGE_S      600
#define SKIM_SRV_MERGE_KEEP_S (2 * 3600)

typedef struct _SkimSrvMerge SkimSrvMerge;

SkimSrvMerge *skim_srv_merge_new(void);
void          skim_srv_merge_free(SkimSrvMerge *m);

/* station's spot s (checked) on band. TRUE = a new entry. */
gboolean skim_srv_merge_add(SkimSrvMerge *m, const char *station, const SkimUpSpot *s, const char *band);

/* {"now":…,"minutes":…,"spots":[{"t","call","mode","khz","snr","speed",
 *   "band","src","n","nocq"?,"msg"?,"phase"?,"how"?,"alone"?,
 *   "reporters":[{"src","t","khz","snr","speed","phase"?,"how"?,"alone"?},…]},…]}
 * — the entries with a spot in the last `minutes`, newest first; a row's
 * numbers are its first spotter's, the reporters oldest first. alone:
 * merged decoding, only that station's antenna A and/or B decoded it, its
 * combination did not ("a", "b", "ab"). */
char *skim_srv_merge_json(SkimSrvMerge *m, gint64 now, gint64 minutes);

/* The entries each station spotted since `since` (station → count, the
 * table owns its keys): the header's bars. */
GHashTable *skim_srv_merge_counts(SkimSrvMerge *m, gint64 since);

/* Entries older than SKIM_SRV_MERGE_KEEP_S dropped. */
void skim_srv_merge_expire(SkimSrvMerge *m, gint64 now);

G_END_DECLS
