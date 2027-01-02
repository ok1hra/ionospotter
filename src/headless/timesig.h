/* timesig.h — the long-wave time signals of one receiver (a band's `time` in
 * [bands], docs/TIMESIGNALS.md): MSF or WWVB, RBU, DCF77, ALS162, PCSK225 and RTZ all
 * at once, and how far apart their seconds come.
 *
 * Each station's 2 kHz around its carrier goes to its decoder (timesig_dec.h)
 * — the same filter for all, on one sample clock, so the filter's delay and
 * the computer's clock are the same for every one and fall out of what they
 * differ by. What a station's way to here takes is taken off by the distance.
 *
 * A band on both antennas (in=12, ip=ab): each antenna's IQ goes to decoders of
 * its own, never a sum of the two, and a station is taken from the antenna
 * whose second is the surer (timesig.c, pick_ants).
 *
 * All the locked stations together keep a clock of their own (the averaged
 * clock, skim_hd_timesig_now): UTC against a clock of the computer that nothing
 * sets, each station's way, the receive path and what its signal is known to
 * come late by taken off. The page's big clock and the NTP server (ntpd.h)
 * read it.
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
  const gboolean *band_ab;              /* … on both antennas: push2_mono (NULL = none) */
  const char     *dir;                  /* the day files' (NULL = none kept)      */
  gboolean        have_pos;
  double          lat, lon;             /* the station's place: the way's length  */
  double          lat_out, lon_out;     /* … as visitors from outside have it (the
                                         * map's centre, WEB-SECURITY.md)         */
  double          clock_ppm;            /* the correction the receivers are tuned
                                         * with (skim_hd_timesig_set_ppm)         */
  const double   *path_us, *path_sd_us; /* per receiver: what the way from the antenna's
                                         * socket to t_end_us takes, and how sure
                                         * that is (skim_timesig_path_us; NULL = none) */
  gboolean        ideal;                /* the test signal: no signal comes late by itself */
  gint64          now_us;               /* 0 = this computer's clock (a gate's: the raw
                                         * clock then goes by the blocks' own)    */
} SkimHdTimesigConfig;

typedef struct _SkimHdTimesig SkimHdTimesig;

/* names[]/centres[]/rates[] of the nb receivers. A station goes to the first
 * receiver with `time` that holds it. */
SkimHdTimesig *skim_hd_timesig_new(const SkimHdTimesigConfig *cfg, guint nb, const char *const *names,
                                   const double *centres, const double *rates);
void     skim_hd_timesig_free(SkimHdTimesig *h);
/* Receiver b's IQ (interleaved float), its last frame arrived at t_end_us. */
void     skim_hd_timesig_push_at(SkimHdTimesig *h, guint b, const float *iq, guint n, gint64 t_end_us);
/* … with the raw time too (skim_timesig_raw_us then; 0 = now): the gate's way. */
void     skim_hd_timesig_push_mono(SkimHdTimesig *h, guint b, const float *iq, guint n, gint64 t_end_us,
                                   gint64 raw_us);
/* … of a receiver on both antennas: the same n samples of A and of B, NULL =
 * B did not come (it is given zeros, A goes on). */
void     skim_hd_timesig_push2_mono(SkimHdTimesig *h, guint b, const float *iq, const float *iq_b, guint n,
                                    gint64 t_end_us, gint64 raw_us);
gboolean skim_hd_timesig_band_used(SkimHdTimesig *h, guint b);
/* Is this station inside a receiver centre ± what its rate keeps clean? */
gboolean skim_timesig_covers(double centre, double rate, double hz);
/* Is it one of those a receiver at this place has? Of two that send on one
 * frequency (MSF and WWVB, 60 kHz) the nearer; with no place known MSF. So a
 * band holds the six nearest transmitters of those here. */
gboolean skim_timesig_near(SkimTsId id, gboolean have_pos, double lat, double lon);
/* … their keys, ["rtz","msf",…] (status.json's time_near: what the page
 * names on a waterfall, whether a band decodes them or not). */
char    *skim_timesig_near_json(gboolean have_pos, double lat, double lon);
/* A station's way to a place along the ground, µs. */
double   skim_timesig_way_us(SkimTsId id, double lat, double lon);
/* The clock the averaged one leans on: CLOCK_MONOTONIC_RAW, µs — no NTP of
 * this computer sets or slews it. */
gint64   skim_timesig_raw_us(void);
/* What the receive path takes at a rate (the filters in the FPGA, the wire, this
 * program up to the block's stamp), µs; *sd: how sure that is.
 * docs/TIMESIGNALS.md, "The receive path". */
typedef enum { SKIM_TS_PATH_NONE, SKIM_TS_PATH_SKRS, SKIM_TS_PATH_P1 } SkimTsPath;
double   skim_timesig_path_us(SkimTsPath kind, double rate, double *sd);

/* The averaged clock at a raw time. */
typedef struct {
  gboolean on;                          /* it runs: the rest counts               */
  gboolean hold;                        /* no station lately: it goes on by itself */
  gboolean leap;                        /* this UTC day ends with a leap second   */
  double   utc_us;                      /* UTC then, unix µs                      */
  double   sigma_us;                    /* how sure (one standard deviation)      */
  double   age_s;                       /* since the newest minute in it          */
  double   ppm;                         /* the raw clock fast by                  */
  guint    minutes;                     /* … it stands on                         */
  guint32  used;                        /* the stations of the newest one, bits   */
  int      best;                        /* the one that weighs the most there     */
  guint32  said;                        /* those that said something then, bits   */
  float    off_us[SKIM_TS_N];           /* … how much later than this clock's its
                                         * second begins by it: its way, the receive
                                         * path and its signal's own lateness off  */
  float    sd_us[SKIM_TS_N];            /* … and how sure that is, the path's own
                                         * error not in it: it is common to all    */
} SkimTimesigNow;
gboolean skim_hd_timesig_now(SkimHdTimesig *h, gint64 raw_us, SkimTimesigNow *o);
void     skim_hd_timesig_set_ppm(SkimHdTimesig *h, double ppm);
/* The main loop, once a second: the finished minutes to the day's file. */
void     skim_hd_timesig_tick(SkimHdTimesig *h, gint64 now_us);
/* status.json's: {"on":true,"band":…,"stations":N (inside the band),
 * "locked":N} */
char    *skim_hd_timesig_status_json(SkimHdTimesig *h);
/* status.json's lf_clock, for the top bar: {"utc_ms":UTC at now_us,"hold":no
 * station measured now,"minutes":N,"best":"dcf77p"}; "null" while the averaged
 * clock does not run (h NULL too). coarse as below. */
char    *skim_hd_timesig_clock_json(SkimHdTimesig *h, gboolean coarse, gint64 now_us);
/* /api/time?scope=<station>&since=<n>: what its decoder sees, for the palette
 * TIME — the last seconds (those after number n), each laid from its own mark on
 * (never against another station's or this computer's clock), and the minute
 * so far; PCSK225: its last frames, bit by bit. With the transmitter's place
 * and how far it is ("km", with a locator); coarse as below. */
char    *skim_hd_timesig_scope_json(SkimHdTimesig *h, const char *station, gint64 since, gboolean coarse, gint64 now_us);
/* /api/time?minute=1: the minute as each station's code is read, for the page's
 * tape, once a second: the second it has come to, its symbols so far and those
 * of the minute before (PCSK225: "step":3, a character a 3-s step). No time of
 * day in it, so the same for everyone. */
char    *skim_hd_timesig_minute_json(SkimHdTimesig *h);
/* /api/time. hours 0 = now only, else the minutes of that long too (≤ 48;
 * ref = whose seconds the others are compared with, NULL = the best).
 * coarse: for a visitor from outside — every time to a whole millisecond, as
 * the ways from several transmitters would say where the station stands; how
 * sure the averaged clock is (sigma_us) to 10 us: that says nothing of it. What
 * each station says against it ("says") not at all. */
char    *skim_hd_timesig_json(SkimHdTimesig *h, guint hours, const char *ref, gboolean coarse, gint64 now_us);

G_END_DECLS
