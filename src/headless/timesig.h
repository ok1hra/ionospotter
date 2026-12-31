/* timesig.h — the long-wave time signals of one receiver (a band's `time` in
 * [bands], docs/TIMESIGNALS.md): MSF, RBU, DCF77, ALS162, PCSK225 and RTZ all
 * at once, and how far apart their seconds come.
 *
 * Each station's 2 kHz around its carrier goes to its decoder (timesig_dec.h)
 * — the same filter for all, on one sample clock, so the filter's delay and
 * the computer's clock are the same for every one and fall out of what they
 * differ by. What a station's way to here takes is taken off by the distance.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

#include "timesig_dec.h"

G_BEGIN_DECLS

/* The centre the band is offered at: RTZ's 50 kHz to PCSK225's 225 kHz lie
 * inside it at 192 kHz, and no station's carrier on the centre itself. */
#define SKIM_TIMESIG_CENTRE_HZ 138000.0
/* The filter down to 2 kHz: flat to CUT_HZ, its length (its edge at 1.1 kHz). */
#define SKIM_TIMESIG_CUT_HZ  900.0
#define SKIM_TIMESIG_TAPS_MS 11.7
#define SKIM_TIMESIG_HALF_HZ   1000.0   /* what a station takes to each side      */
#define SKIM_TIMESIG_KEEP_MIN  2880     /* minutes kept for the page (48 h)       */
#define SKIM_TIMESIG_FILES_DAYS 31      /* … and in the state dir's day files     */

typedef struct {
  const gboolean *band_on;              /* the matrix: per receiver               */
  const char     *dir;                  /* the day files' (NULL = none kept)      */
  gboolean        have_pos;
  double          lat, lon;             /* the station's place: the way's length  */
  double          lat_out, lon_out;     /* … as visitors from outside have it (the
                                         * map's centre, WEB-SECURITY.md)         */
  double          clock_ppm;            /* the correction the receivers are tuned
                                         * with (skim_hd_timesig_set_ppm)         */
  gint64          now_us;               /* 0 = this computer's clock (a gate's)   */
} SkimHdTimesigConfig;

typedef struct _SkimHdTimesig SkimHdTimesig;

/* names[]/centres[]/rates[] of the nb receivers. A station goes to the first
 * receiver with `time` that holds it. */
SkimHdTimesig *skim_hd_timesig_new(const SkimHdTimesigConfig *cfg, guint nb, const char *const *names,
                                   const double *centres, const double *rates);
void     skim_hd_timesig_free(SkimHdTimesig *h);
/* Receiver b's IQ (interleaved float), its last frame arrived at t_end_us. */
void     skim_hd_timesig_push_at(SkimHdTimesig *h, guint b, const float *iq, guint n, gint64 t_end_us);
/* … with the monotonic time too (0 = now): the gate's way. */
void     skim_hd_timesig_push_mono(SkimHdTimesig *h, guint b, const float *iq, guint n, gint64 t_end_us,
                                   gint64 mono_us);
gboolean skim_hd_timesig_band_used(SkimHdTimesig *h, guint b);
/* Is this station inside a receiver centre ± what its rate keeps clean? */
gboolean skim_timesig_covers(double centre, double rate, double hz);
/* A station's way to a place along the ground, µs. */
double   skim_timesig_way_us(SkimTsId id, double lat, double lon);
void     skim_hd_timesig_set_ppm(SkimHdTimesig *h, double ppm);
/* The main loop, once a second: the finished minutes to the day's file. */
void     skim_hd_timesig_tick(SkimHdTimesig *h, gint64 now_us);
/* status.json's: {"on":true,"band":…,"stations":N (inside the band),
 * "locked":N} */
char    *skim_hd_timesig_status_json(SkimHdTimesig *h);
/* /api/time. hours 0 = now only, else the minutes of that long too (≤ 48;
 * ref = whose seconds the others are compared with, NULL = the best).
 * coarse: for a visitor from outside — every time to a whole millisecond, as
 * the ways from several transmitters would say where the station stands. */
char    *skim_hd_timesig_json(SkimHdTimesig *h, guint hours, const char *ref, gboolean coarse, gint64 now_us);

G_END_DECLS
