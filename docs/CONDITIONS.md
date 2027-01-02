# The band's conditions, by its own history

How IonoSpotter says whether a band was poor or good in its last opening —
not from a prediction (that is VOACAP, `docs/VOACAP.md`) but from what this
station heard, compared with what it usually hears there. Dan, 2026-12-07:
"porovnávat počet spotů a jejich snr … z historie predikovat podmínky … po
uzavření pásma"; then: all modes, each normalised on its own, 30 m a night
band, the state and a small chart with a clear trend. The user's view is
the manual's "The bands" (*cond.*) and README's Highlights; the code is
`src/headless/prop.c` (its head, `prop.h`, says the same in short).

## What is counted

Every spot `spot_log_add` sees (`skim_hd_prop_spot`; `docs/SPOTS.md` "One
path for every spot") on its band and mode — CW, RTTY, FT8, FT4, JS8, WSPR,
JTTY, OHF (`SKIM_PROP_MODE`), and the NCDXF beacons beside them ("The
beacons count too" below) — through one **opening** of the band:

- **A day band** (centre ≥ 13 MHz: 20 m and up) closes an hour after
  sunset, **a night band** (160–30 m — 30 m is one) an hour after sunrise,
  at `[station] locator`; without a locator 18 and 06 UTC + 1 h. An opening
  runs from one close to the next.
- **Only the minutes a mode decoded count** (`prop_on` in
  `headless_main.c`, a minute at a time: the band streaming, not out of its
  schedule, not paused by a guard, the mode's decoder or dial running): a
  pause is no bad conditions. An opening decoded for less than 60 % of its
  time (`FULL_SHARE`) is **partial** — kept, shown faded, and never part of
  the history the next ones are ranked against; the band's line is partial
  only when every mode was. The same `prop_on` tells the IonoSpotter
  Server's comparison what decodes (`uplink_tick`).

## A mode's score: its ranks against its own last 30 openings

At the close, each mode's opening is summed up — the stations heard
(calls), their median SNR (a call's mean; the calls heard twice when there
are three such, else every call), the median distance of their DXCCs from
the station, the DXCCs, the share of its decoding minutes that had a spot
— and each is ranked (percentile 0–100) against the same band and mode's
last 30 full openings (`HIST_N`). The mode's score is the mean of its
ranks, to 0.1. Under 5 openings of history (`HIST_MIN`) there is none
("learning") — it needs weeks on the air to say anything.

- **A contest** (a mode's calls over 3 × its usual, the usual at least 5 —
  `CONTEST_X`) ranks SNR and distance only: a contest's crowd is no
  opening.
- **The active share is compared in 0.5 % steps** (`act_share`): an
  opening's length moves with the sun a minute a day, and 601 of 1440
  minutes against 601 of 1441 ranked 100 against 0.

## A mode weighs by its stations (2026-12-22, Dan)

Dan: "uprav váhu módů podle počtu stanic". The band's score is its modes'
scores weighted n / (n + 20) (`mode_weight`, `WEIGHT_N0`, `band_score`), n
= the stations the mode **usually** hears there — the median of its last
full openings, never this opening's count (a poor opening must not weigh
less). One or two stations hardly count (hra3's 17 m JS8, one station, had
ranked 72), 20 count half, from about a hundred the modes count alike;
linear weights would have let FT8's thousands drown CW. The full modes'
scores when there are any; where none weighs anything, their plain mean.
`weights_fill` works them out again as the history is read — each band
line's score from its modes — so the 30 days the fifths look back over
never mix plain and weighted means. `/api/prop` modes carry `w`, the
palette's table a *weight* column (its part of the band's score). Gate
`prop`: JS8 of 1–3 stations against CW weighs 0.05.

## The beacons count too (2027-01-02, Dan)

Dan: "do conditions, jako další hodnotu podílející se na rozhodování". On a band
that holds a beacon frequency the NCDXF beacons (`docs/NCDXF.md`) are one more
mode, `NCDXF`. They tell what spots cannot: the same eighteen transmitters
at the same power every three minutes, whether anybody calls or not.

- **Each beacon against its own past.** Its strength in an opening (the mean
  over its turns, one not heard counting as nothing;
  `skim_hd_ncdxf_opening`) is ranked against its own in the band's last 30
  full openings, from 5 on. Ranking the number heard would say little: that it
  was ZL6B and not OH2B matters.
- **The index is the weighted median** of these ranks (`bcn_idx`), each weighing
  n / (n + 20) by the turns it is usually heard in. The median and not the mean: a
  beacon that broke down looks exactly like a closed path. NCDXF's list would
  tell them apart, but nothing may hang on a download. Gate `prop`: a good day
  73, the same day with the strongest beacon off the air 63, a poor day 21.
- **Its weight in the band**: a beacon usually heard (in 4 turns or more) weighs
  as ten stations (`BEACON_X`), then n / (n + 20) as any mode: two weigh as 20
  stations, half; ten as 100.
- **A contest** changes nothing for them, and the band's calls and spots do not
  have them in.
- Kept as a line of `prop-hist.tsv` with one column more, `heard:strength` of each of
  the eighteen (`-` = not measured). The minutes counted are the turns measured. An
  older version reads the file and leaves the column out.

Until five openings with beacons are known they say nothing and the band's score
is the spots' alone.

## The categories are fifths (2026-12-22, Dan)

Dan: "ano, předělej kategorie na pětiny". A mean of 3–5 ranks over up to 8
modes stays near 50 (hra3's first two weeks: 26–63), so poor and excellent
almost never came. The score (`raw`) is ranked once more (`pool_fill`): a
band's line among every band's lines, a mode among the same mode on every
band, of the 30 days before it (`POOL_S`), at least 10 of them
(`POOL_MIN`, else learning). Each score is already against its own band's
usual, so they compare. Scores a point apart or less are the same
(`POOL_TIE`, half each as a rank's ties): an unchanged mode drifted 48.9 →
49.3 and stood a fifth apart. The second rank is worked out at load and at
each close and **never kept** — the file keeps the scores — so status.json
and `/api/prop` `idx` is that rank (`raw` beside it) and 20 / 40 / 60 / 80
are quintiles: poor = the worst fifth of the openings, excellent the best.

Measured on hra3's history (2026-12-22): fifths alone — 20 m poor (its
lowest score, 26), 40 m and 15 m below usual, 17 m's 12-17…19 dip poor;
with the weights — 20 m 8 and 15 m 4 poor, 80/40/30 m 37 and 17 m 21 below
usual.

## Kept, served, shown

- `<state>/ionospotter/prop-hist.tsv` — an opening a line per mode and one
  for the band, its score to 0.1 as kept (read back after a restart, the
  band's score and the second rank come out as they were), 400 days
  (`KEEP_DAYS`); `prop-acc.tsv` — the opening running now, saved every
  10 min and at exit, so a restart loses nothing.
- status.json bands `prop` (`skim_hd_prop_band_json`: idx, raw, cat, t, n,
  partial, contest, night, next); `GET /api/prop?band=&days=` (default 90,
  at most 400; public as the spots are — the sign-in and a seat from
  outside, nothing of the machine): the openings, each mode's numbers, the
  usual, the opening running now.
- The page: the ladder's *cond.* column (`propCell` in `app.js`, five
  segments, `…` while learning, faded while partial); a click opens
  `#prop-pal` (`propOpen`, 60 days): the openings as dots over the five
  zones, the mean of 7 openings, the slope a month in words, and under it
  the last opening mode by mode against its median (`propTable`).
- **The palette's scale fits its openings** (2026-12-22, Dan: "graf zabírá
  sotva 40 % rozsahu"; `propChart`): Y in whole tens around them (40–60
  always in), the zones cut and named at the right; X from the first
  opening judged (a week at least), and "judged against its first N" said
  until it has all 30.
- Gate `prop`: the ranks, partial and contest openings, the fifths, the
  first score learning, the weights, the same answers after a restart.
