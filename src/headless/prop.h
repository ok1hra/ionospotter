/* prop.h — each band's conditions, judged by its own history (2026-12-07, Dan).
 *
 * Every spot the page sees is counted on its band and mode through one
 * "opening" of the band: a day band (centre ≥ 13 MHz — 20 m and up) from
 * one evening's close to the next, a night band (160–30 m) from one
 * morning's close to the next; a day band closes an hour after sunset, a
 * night band an hour after sunrise, at the station's locator (none: 18 and
 * 06 UTC + 1 h). At the close the opening is summed up a mode at a time —
 * the stations heard (calls), their median SNR (a call's mean, calls heard
 * twice), the median distance of their DXCCs from the station, the DXCCs,
 * the share of the minutes the mode decoded that had a spot — and each of
 * these is ranked against the same band and mode's last 30 openings
 * (percentile 0–100). A mode's index is the mean of its ranks; a contest
 * (calls over 3× the usual) ranks SNR and distance only. The band's index is
 * the mean of its modes' indices, each weighted by the stations it usually
 * hears there, n / (n + 20) (2026-12-22, Dan): a mode heard by one or two
 * stations hardly counts, the well-heard ones count alike — each normalised
 * on its own, so FT8's hundreds of stations do not drown CW. Under 5
 * openings of history a mode has no index yet ("learning").
 *
 * The NCDXF beacons are one mode more (2027-01-02, Dan), counted not from
 * spots but from their turns (ncdxf.h, asked at the close): each beacon is
 * ranked against its own last 30 openings — the same transmitter at the same
 * power every three minutes, so nobody's being on the air or not is in it, and
 * a contest never —, and their median taken, weighted by the turns each is usually
 * heard in (one that broke down must not move the band: nobody tells us); in
 * the band's score a beacon usually heard weighs as ten stations.
 *
 * Those means stay near 50 (hra3's first two weeks: 26–63), so the index
 * shown is ranked once more (2026-12-22, Dan: the categories are fifths): a
 * band's score among every band's scores of the 30 days before it, a mode's
 * among the same mode's on every band — 0 … 100 spread evenly, poor the
 * worst fifth, excellent the best. Each score is already against its own
 * band's usual, so they compare; under 10 of them, no index yet. The file
 * keeps the scores; the second rank is worked out as it is read.
 *
 * A mode counts in an opening only for the minutes it decoded (the owner
 * says which, a minute at a time): a band paused by a guard, a schedule or a
 * receiver offline is no bad conditions. An opening decoded for less than
 * 60 % of its time is kept as partial and never part of the history the
 * next ones are ranked against.
 *
 * Kept in <dir>/prop-hist.tsv (an opening a line per mode, 400 days) and
 * <dir>/prop-acc.tsv (the opening running now, so a restart loses nothing).
 * Thread-safe: spot() from any thread, the rest from the main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

#include "ncdxf.h"

G_BEGIN_DECLS

#define SKIM_PROP_MODES 9            /* CW RTTY FT8 FT4 JS8 WSPR JTTY OHF, the beacons */
#define SKIM_PROP_NCDXF 8            /* … counted by skim_hd_prop_set_beacons, never by spots */
extern const char *const SKIM_PROP_MODE[SKIM_PROP_MODES];

typedef struct _SkimHdProp SkimHdProp;

/* bands: the received bands' names and centres (nb). has_loc: lat/lon is
 * the station (sun and distances). dir: where the files are kept (NULL =
 * nothing kept). now: unix s. */
SkimHdProp *skim_hd_prop_new(const char *const *names, const double *centre_hz, guint nb,
                             gboolean has_loc, double lat, double lon, const char *dir, gint64 now);
void        skim_hd_prop_free(SkimHdProp *p);      /* the running opening kept */

/* A spot: band index, mode ("CW", "FT8", …; others are ignored), call, SNR. */
void skim_hd_prop_spot(SkimHdProp *p, gint64 t, guint band, const char *mode, const char *call,
                       double snr_db);

/* Who knows the beacons over an opening of a band, [t0, t1) unix s (ncdxf.h;
 * NULL = nobody). Called with the lock held at a close: it must not come back here. */
typedef gboolean (*SkimHdPropBeaconsCb)(guint band, gint64 t0, gint64 t1, SkimHdNcdxfOpening *out, gpointer user);
void skim_hd_prop_set_beacons(SkimHdProp *p, SkimHdPropBeaconsCb cb, gpointer user);

/* Once a minute: on[band] = the SKIM_PROP_MODE bits that decoded this minute;
 * closes the openings whose time came. */
void skim_hd_prop_minute(SkimHdProp *p, gint64 t, const guint *on);

/* The band's latest closed opening for status.json: {"idx":62.5,"raw":47.1,
 * "cat":4,"t":<close>,"n":<openings of history>,"partial":false,
 * "contest":false,"night":false,"next":<next close>} — idx the second rank
 * (its category a fifth), raw the mean of the ranks; idx null while
 * learning. */
char *skim_hd_prop_band_json(SkimHdProp *p, guint band);

/* GET /api/prop?band=: the band's openings (newest last, up to days back):
 * {"band","night","next","sessions":[{"t","idx","raw","partial","contest",
 * "modes":{"CW":{"idx","raw","w","calls","snr","km","dxcc","act","on",
 * "spots","contest"},…}},…] (w: the mode's weight in the band's score),"typical":{"CW":{"calls","snr","km","dxcc","act"},…},
 * "now":{"CW":{"calls","spots","on","act"},…}}. NULL: no band.
 * NCDXF's: calls the beacons heard, spots the turns they were heard in. */
char *skim_hd_prop_hist_json(SkimHdProp *p, const char *band, guint days);

/* The index's words: 1 poor … 5 excellent (0 = none). */
int skim_hd_prop_cat(double idx);

G_END_DECLS
