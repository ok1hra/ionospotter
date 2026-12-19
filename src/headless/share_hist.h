/* share_hist.h — the shared IQ's history (docs/SHARE.md "The history").
 *
 * What the share (p1share.h) did each minute, in the same three rings as
 * the station's own history (stats.h: a minute × 7 days, a quarter hour ×
 * 90 days, an hour × 2 years), and /stats.json gives it on the same
 * buckets as everything else (the LAN and the manager only — the clients
 * are the LAN's own programs):
 *
 *   "share": { "clients": [v|null × n], "rx": …, "mbps": …, "zeros": …,
 *              "late": …, "cpu": …, "ddc": … }
 *
 * clients and rx are the most at once (a bucket's busiest minute); mbps the
 * Mb/s it sent (UDP with its headers, every client, a bucket's mean); zeros
 * the % of the receiver-samples sent that held no IQ (a band paused, the
 * board offline, a receiver off the bands, a copy torn — a bucket's mean,
 * minutes without a client left out); late the % of the packets due that
 * its thread was too late for and skipped (the clients' time goes on: they
 * fill them with zeros — a bucket's worst minute); cpu its thread's work in
 * % of one core and ddc the DDC's part of it (a bucket's mean).
 *
 * One file, <state>/ionospotter/share-hist.bin, written every 10 minutes
 * and at the end (whole, to a temp file renamed over it: ~2 MB). Nothing
 * in stats.json without a record in the window.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

enum {
  SKIM_SHH_CLIENTS,                    /* programs streaming, the most at once */
  SKIM_SHH_RX,                         /* their receivers, the most at once    */
  SKIM_SHH_MBPS,                       /* Mb/s sent                            */
  SKIM_SHH_ZEROS,                      /* % of the samples sent: no IQ         */
  SKIM_SHH_LATE,                       /* % of the packets due: skipped, late  */
  SKIM_SHH_CPU,                        /* % of one core, its thread            */
  SKIM_SHH_DDC,                        /* % of one core, the DDC's part of it  */
  SKIM_SHH_N,
};
/* the names, as in stats.json */
extern const char *const SKIM_SHH_KEY[SKIM_SHH_N];

typedef struct _SkimHdShareHist SkimHdShareHist;

/* The file at path loaded (its dir made when written). */
SkimHdShareHist *skim_hd_share_hist_new(const char *path);
/* Saves, frees. */
void             skim_hd_share_hist_free(SkimHdShareHist *h);
/* A minute (unix minute; NAN = not known). Any thread. */
void             skim_hd_share_hist_put(SkimHdShareHist *h, gint64 minute, const float v[SKIM_SHH_N]);
/* The file, when the rings changed. */
gboolean         skim_hd_share_hist_save(SkimHdShareHist *h, GError **error);
/* ,"share":{…} on stats.json's buckets: t0 unix s, step and res in minutes
 * (res picks the ring: 1, 15 or 60), n buckets. Nothing without a record
 * there. */
void             skim_hd_share_hist_json(SkimHdShareHist *h, GString *o, gint64 t0, guint step_min, guint res_min,
                                         guint n);

G_END_DECLS
