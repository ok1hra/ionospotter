/* ncdxf_det.h — the NCDXF / IARU International Beacon Project: who sends when
 * and where, what a transmission looks like, and whether it is there
 * (docs/NCDXF.md).
 *
 * Eighteen transmitters share five frequencies. Each has ten seconds on each
 * of them every three minutes, by GPS: its call at 22 words a minute and a
 * one-second dash at 100 W, then three more at 10, 1 and 0.1 W. So nothing is
 * decoded here: the slot says whose turn it is, and the detector says how
 * much of the slot's power lies where that call's marks are and not where its
 * spaces are.
 *
 * No thread, no clock and no file: samples in, a measure out. One antenna or
 * two of one clock (a phased band's A and B): then the weight that serves the
 * beacon best against the noise both have is worked out from the slot itself.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_NCDXF_N       18u          /* the beacons, in the order they send    */
#define SKIM_NCDXF_BANDS   5u           /* 14.100 18.110 21.150 24.930 28.200 MHz */
#define SKIM_NCDXF_SLOT_S  10
#define SKIM_NCDXF_CYCLE_S 180          /* from a UTC time that divides by it     */
#define SKIM_NCDXF_DASHES  4u           /* 100, 10, 1, 0.1 W                      */
#define SKIM_NCDXF_DOT_S   0.054        /* 22.2 words a minute                    */
#define SKIM_NCDXF_KEY_S   0.020        /* the transmitter's keying delay         */

typedef struct {
  const char *call, *place, *cont;      /* "OH2B", "Lohja, Finland", "EU"         */
  double      lat, lon;                 /* its locator's middle                   */
} SkimNcdxfBeacon;
extern const SkimNcdxfBeacon SKIM_NCDXF_BEACON[SKIM_NCDXF_N];
extern const double      SKIM_NCDXF_HZ[SKIM_NCDXF_BANDS];
extern const char *const SKIM_NCDXF_BAND[SKIM_NCDXF_BANDS];   /* "20m" …          */

/* Whose slot on frequency k begins at this UTC second (a multiple of ten). */
guint  skim_ncdxf_who(guint k, gint64 utc);
/* The place of beacon b's slot in a cycle on frequency k, s. */
guint  skim_ncdxf_slot_s(guint k, guint b);
int    skim_ncdxf_find(const char *call);       /* −1: none of them               */

/* The marks of a beacon's transmission, s from its start: the call's elements,
 * then the four dashes. Returns how many (≤ SKIM_NCDXF_MARKS). */
#define SKIM_NCDXF_MARKS 40u
guint  skim_ncdxf_marks(const char *call, double t[][2]);

/* ---- the detector ------------------------------------------------------------ */

/* A slot's samples: the complex baseband at `fs` (about 1 kHz), 0 Hz = the
 * beacons' nominal frequency, the sample [lead] the one at the slot's UTC
 * start. iq[1] NULL = one antenna. */
typedef struct {
  const float *iq[2];                   /* interleaved I/Q                        */
  guint  n, lead;
  double fs;
} SkimNcdxfSlot;

/* Where to look: around f0 Hz ± df, t0 s ± dt after the slot's start (the way
 * here, the keying delay). Two places in time at most (the short way round the
 * world, the long one): t1 < 0 = none. */
typedef struct { double f0, df, t0, t1, dt; } SkimNcdxfWhere;

typedef struct {
  double score;                         /* the marks' power over the spaces', in
                                         * what noise alone scatters it by        */
  double match, rival;                  /* how well the keying is that call's (1 =
                                         * exactly), and the best any other makes */
  double f, t;                          /* where: Hz, s after the slot's start    */
  double snr;                           /* dB, key-down over the noise in 2500 Hz,
                                         * both antennas at their best together   */
  double snr_ant[2];                    /* … each alone; NAN = not there          */
  double noise;                         /* dBFS in 1 Hz (the better antenna's)    */
  double dash[SKIM_NCDXF_DASHES];       /* each dash as snr; NAN under the noise  */
  guint  dashes;                        /* how many are heard, from 100 W down    */
} SkimNcdxfHit;

typedef struct _SkimNcdxfDet SkimNcdxfDet;
SkimNcdxfDet *skim_ncdxf_det_new(double fs, guint max_n);
void     skim_ncdxf_det_free(SkimNcdxfDet *d);
/* Beacon b in the slot. FALSE: the slot is too short, or nothing but zeros. */
gboolean skim_ncdxf_detect(SkimNcdxfDet *d, const SkimNcdxfSlot *s, guint b, const SkimNcdxfWhere *w,
                           SkimNcdxfHit *out);

/* A dash is heard at so many times the noise in 1 Hz: −25.5 dB in 2500 Hz. */
#define SKIM_NCDXF_DASH_ON 7.0

/* What the last skim_ncdxf_detect went by, for who wants to watch it work (the
 * waterfall's palette NCDXF): the power at the place found, a dot's length at a
 * time; the best score at each frequency looked at; how well the keying is that
 * of each of the eighteen calls. */
#define SKIM_NCDXF_TRACE   352u
#define SKIM_NCDXF_LOOK    480u
#define SKIM_NCDXF_TRACE_T0 (-0.2)      /* the first one's middle, s after the slot's start */
typedef struct {
  guint  n;                             /* the trace: one every half a dot        */
  gint8  db[SKIM_NCDXF_TRACE];          /* dB over the noise a dot holds          */
  guint  nf;                            /* the search: nf frequencies from f0, every df Hz */
  double f0, df;
  float  score[SKIM_NCDXF_LOOK];
  double key[SKIM_NCDXF_N];             /* match, for each call                   */
  double n0[2];                         /* the noise density of each antenna (FS²/Hz), 0 = not there */
} SkimNcdxfView;
const SkimNcdxfView *skim_ncdxf_det_view(const SkimNcdxfDet *d);

/* The great circle between two places, km, and the bearing it leaves the first by, °. */
double skim_ncdxf_km(double lat1, double lon1, double lat2, double lon2);
double skim_ncdxf_az(double lat1, double lon1, double lat2, double lon2);

G_END_DECLS
