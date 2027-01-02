/* ncdxf.h — the NCDXF / IARU beacons ([ncdxf], docs/NCDXF.md): every band
 * that holds one of their five frequencies is watched there, each ten-second
 * slot measured for the beacon whose turn it is, and what came of it kept —
 * how strong each of the eighteen was, every three minutes for 90 days and
 * hour by hour for two years (Statistics → NCDXF beacons).
 *
 * Nothing is spotted and nothing leaves this PC; the one thing fetched, once
 * a day, is NCDXF's own list of the beacons that are off the air.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

#include "ncdxf_det.h"

G_BEGIN_DECLS

#define SKIM_NCDXF_STATUS_URL "https://www.ncdxf.org/beacon/IBPStatus.csv"

typedef struct {
  const char   *dir;                    /* the state dir (NULL = nothing kept)    */
  gboolean      have_pos;               /* the station's place, as anybody may    */
  double        lat, lon;               /* see it (the map's centre from outside) */
  double        clock_ppm;              /* what the receivers are tuned with      */
  const double *path_us;                /* per receiver: from the antenna's socket
                                         * to t_end_us (skim_timesig_path_us)     */
  const char   *status_url;             /* NCDXF's list; NULL = not fetched, and none shown: it only writes "off" */
} SkimHdNcdxfConfig;

typedef struct _SkimHdNcdxf SkimHdNcdxf;

/* names[]/centres[]/rates[] of the nb receivers; a frequency goes to the first
 * receiver that holds it. NULL: none holds any. */
SkimHdNcdxf *skim_hd_ncdxf_new(const SkimHdNcdxfConfig *cfg, guint nb, const char *const *names,
                               const double *centres, const double *rates);
void     skim_hd_ncdxf_free(SkimHdNcdxf *h);      /* writes what is not yet */
gboolean skim_hd_ncdxf_band_used(const SkimHdNcdxf *h, guint b);
/* Receiver b's IQ (interleaved float), its last frame arrived at t_end_us (wall
 * clock): a band on two antennas gives both (iq_b NULL = one, or B missing).
 * What is not given — a pause, the station transmitting — is not measured.
 * One thread a receiver. */
void     skim_hd_ncdxf_push(SkimHdNcdxf *h, guint b, const float *iq, const float *iq_b, guint n,
                            gint64 t_end_us);
/* Samples were left out before receiver b's next push (that thread's). */
void     skim_hd_ncdxf_break(SkimHdNcdxf *h, guint b);
void     skim_hd_ncdxf_set_ppm(SkimHdNcdxf *h, double clock_ppm);
/* The main loop's, every few seconds: the finished cycles to the disk, the
 * list of the silent ones once a day. */
void     skim_hd_ncdxf_tick(SkimHdNcdxf *h, gint64 now_us);

/* status.json's "ncdxf": the bands measured, how many were heard in the last hour. */
char    *skim_hd_ncdxf_status_json(SkimHdNcdxf *h);
/* GET /api/ncdxf: n buckets of step_s from t0 — every beacon on `band` (NULL =
 * the first), and the beacon `call` (NULL = none) on every band. */
#define SKIM_NCDXF_MAX_BUCKETS 2000u
char    *skim_hd_ncdxf_json(SkimHdNcdxf *h, const char *band, const char *call, gint64 t0, guint step_s, guint n);

/* … with band "all": each beacon on the band that carried it best in each bucket
 * ("best" its number), "on" the bands it was heard on (a base-32 digit of bits). */

/* GET /api/ncdxf?now=1 and ?scope=20m: the schedule's clock, the bands, each beacon's
 * last turn on each of them (the map); with a band what its detector sees — the slot
 * running, as far as it has come, and the last one measured and why it was decided so
 * (the waterfall's palette). since: the "seq" of the answer before; with nothing new
 * since then, only the slot running. */
char    *skim_hd_ncdxf_now_json(SkimHdNcdxf *h, const char *band, gint64 since, gint64 now_us);

/* The beacons over an opening of receiver b's band, [t0, t1) unix s, for the band's
 * conditions (prop.h). FALSE: nothing of it was measured. */
typedef struct {
  guint cycles;                         /* three minutes each                       */
  struct {
    guint    n, heard;                  /* turns measured, turns heard              */
    double   snr;                       /* the mean of the heard, dB in 2500 Hz; NAN */
    double   strength;                  /* dB over −25, a turn not heard as 0, over all turns */
    double   km;                        /* NAN: no locator                          */
  } b[SKIM_NCDXF_N];
} SkimHdNcdxfOpening;
gboolean skim_hd_ncdxf_opening(SkimHdNcdxf *h, guint b, gint64 t0, gint64 t1, SkimHdNcdxfOpening *out);

/* A receiver's frequency k inside what its rate keeps clean? */
gboolean skim_ncdxf_covers(double centre, double rate, guint k);
/* NCDXF's list (IBPStatus.csv): which beacons are off, its date; FALSE: not it. */
gboolean skim_ncdxf_parse_status(const char *text, guint32 *off, char date[11]);

/* The gate's and the bench's: a slot as it was measured (the measuring thread). */
typedef void (*SkimHdNcdxfHitCb)(guint k, guint b, gint64 utc, int state, const SkimNcdxfHit *hit, gpointer user);
void     skim_hd_ncdxf_set_hit_cb(SkimHdNcdxf *h, SkimHdNcdxfHitCb cb, gpointer user);
enum { SKIM_NCDXF_NONE = 0, SKIM_NCDXF_SILENT = 1, SKIM_NCDXF_MAYBE = 2, SKIM_NCDXF_HEARD = 3 };

G_END_DECLS
