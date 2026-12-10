/* store.h — the IonoSpotter Server's spots kept (docs/SERVER.md "The
 * database"): every station's every spot and when it decoded which band
 * and mode, in <state>/spots.db (SQLite, WAL) — what the comparison reads
 * through the sandboxed helper ionospotter-server-q (the server's process
 * writes, never answers a question from it).
 *
 *   stations(id, call)
 *   spots(t, st, call, band, mode, hz, snr, wpm, nocq)    t unix s
 *   active(st, band, mode, a, b)                          UTC minutes a..b
 *
 * A station's state (every 30 s: the band × mode it decodes) extends its
 * open interval while it comes within 3 min, else opens a new one. Spots
 * and intervals older than keep_days go, once a day.
 *
 * Threading: add/state from any thread (a queue); a thread of its own
 * writes a transaction every 2 s.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include "../headless/uplink_proto.h"

G_BEGIN_DECLS

typedef struct _SkimSrvStore SkimSrvStore;

SkimSrvStore *skim_srv_store_open(const char *dir, guint keep_days, GError **error);
void          skim_srv_store_free(SkimSrvStore *s);    /* what waits is written */

void skim_srv_store_spot(SkimSrvStore *s, const char *station, const SkimUpSpot *sp, const char *band);
/* items "20m:CW"…, at unix t */
void skim_srv_store_state(SkimSrvStore *s, const char *station, const char *const *items, gint64 t);

/* Written so far (spots, intervals) — the gate's and the status'. */
void skim_srv_store_counts(SkimSrvStore *s, guint64 *spots, guint64 *intervals);
/* Everything queued written now (the gate's). */
void skim_srv_store_flush(SkimSrvStore *s);

G_END_DECLS
