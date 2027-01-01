# Band rotation (`[rotation]`)

Sets of bands that take turns on the receiver (Dan, 2027-01-01). A STEMlab
125-14 or a TRX-duo has 8 slots and the bands worth hearing are more: by day
the high ones, at night the low ones. CW Skimmer Server's users do it with
the RBN Aggregator, which starts SkimSrv with another .ini at set times ("ini
rotation"); IZ8JAI asked for the same here. A schedule (`docs/SPOTS.md`)
does not do it: a band out of its window keeps its place on the board, so its
slot is never another band's.

Code: `src/headless/rotation.c` (a set, which one is on), `config.c`
`parse_rotation`, `rotation_tick` in `headless_main.c`, `set_bands_on` of the
sources; the page's side `web/rotation.js` and `drawRot` in `app.js`.

## The file

```
[rotation]
enabled=true
day=sunrise-30 40m,30m,20m,17m,15m,12m,10m
night=sunset+30 160m,80m,60m,40m,30m
contest=0000 weekend 80m,40m,20m,15m,10m
```

- A set = a name (letters, digits, `-`, `_`), its start, then its bands. The
  start: `HHMM` or `HH:MM` in UTC, or `sunrise` / `sunset` ± N minutes or
  ± Nh, at most 12 h (the sun of `[station] locator`; without one a config
  error). Up to 8 sets, as the Aggregator has.
- **A set has a start and no end**: it is on until the next one starts, so
  one set is on at any time, whatever the sun does. Before the day's first
  start the day's last set goes on. Two sets with one start = a config error.
- **`weekend`**: while the file has such sets, they alone take turns from
  Saturday 00:00 to Monday 00:00 UTC, the others the rest of the week (the
  Aggregator's contest rotation). All of them weekend ones = a config error.
- **A band no set names is on all the time**, and takes its slot in every
  set. A band of a set that is `off` in `[bands]` stays off. A name that is
  no `[bands]` line = a config error.
- `enabled` without the key = on when there is a set. Switched off, the sets
  are kept and nothing in them is checked against the station.

## The rules that hold

- **The board is counted set by set** (`s_slots`, `s_ip` in config.c): each
  set with the always-on bands must fit the slots, or the receivers of each
  IP, by itself. `nslots` and `nb_ip` are the fullest set's. 16 bands in all
  (`SKIM_HD_MAX_BANDS`): every band has its pipeline from the start, resting
  or not, so its history and its statistics are one band's.
- **A resting band takes nothing of the board**: it is not in the stream. It
  has no IQ, so nothing of it is decoded, recorded, shown in the waterfall or
  passed on: a program on the shared IQ gets zeros there (`why` "rotation"),
  unlike with a schedule, which a client of the share overrides.
- **Order of the reasons**: `paused_why` says "rotation" before "schedule".
  A band's own `[schedule]` goes on inside its set. The guards never pick a
  resting band, and Closed bands does not count its rest.
- **The change** (`p1_set_bands_on`): the stream ends and starts again with
  the other bands on the same board, never a restart of the process; the
  always-on bands lose the same moment. On the simulated board 0.1 s over
  SKRS and 0.2 s over HPSDR P1 (a P1 server has to say idle first). Not
  measured on a real board yet. The counts of packets and losses go on over
  it.
- `rotation_tick` looks at each full minute, so a change is never later than
  that; the log says `rotation: the set night is on — 160m 80m …; resting: …`.
- **A hub's workers**: the rotation is the hub's. A worker's fragment gets
  `[rotation]` with its own bands; a set without any stays in it, empty. A
  worker whose bands all rest counts as streaming. A helper that joined by
  itself drops the `[rotation]` of its own file.
- **SKIMMER/SETT** on the RBN port names the bands of every set, always. The
  Aggregator asks once, after its login: with the bands of now it would keep
  the first set's for good. Whether it drops a spot outside them is not
  known, so none ever is.
- status.json `rotation`: `{set, sets, next: {set, at}, off: [bands]}`, null
  without one; `sched_off` holds the bands' own schedules only.

## The RBN Aggregator's rotation

Settings → Bands & modes → Band rotation → *From RBN Aggregator* reads the
files in the browser and sends them nowhere (Aggregator.ini holds more than
the rotation). From Aggregator 6.7:

| Aggregator.ini | Here |
| --- | --- |
| `[ini Files - ini N]` `.ini N Active` | only the active ones become sets |
| `.ini N Hours`, `.ini N Minutes`, `.ini N Use` = UTC | the start, UTC |
| `Use` = `SR-`, `SR+`, `SS-`, `SS+` | that much before or after sunrise or sunset |
| `.ini N Location` | the SkimSrv .ini it names, found by its file's name |
| 1–4 (normal) and 5–8 (contests) with `Switch Rotations On Weekends=True` | 5–8 become `weekend` sets |
| … with `False` | 1–4; 5–8 alone when no normal one is active |

- From each SkimSrv .ini come `Rate` and the segments switched on
  (`CenterFreqs…`, `SegmentSel…`), as in *From CW Skimmer*. IonoSpotter has one
  Rate for all: the highest of the files'; a file at a lower one gives the
  segments its own lie in, and the page says so.
- The files seldom lie in one folder, so they may be chosen in several goes;
  the page names the ones still missing and can go on without them.
- **Aggregator.ini alone is not enough**: it has the starts and the paths, the
  bands are only in the SkimSrv .ini files.
- **Only Aggregator.ini and the files its active entries name are let in**
  (`SkRot.sift`; Dan, 2027-01-01), by the file's name. Any other is turned
  away and named with the reason: no Aggregator.ini yet, not in its rotation,
  or no SkimSrv .ini inside. So a SkimSrv .ini without Aggregator.ini is not
  taken either.
- Tried on a user's own files (IZ8JAI, 2027-01-01: three sets of 8 segments at
  192 kHz, Aggregator 6.7): every segment as in its file, no change needed.
- The import turns on the bands the sets have and the others off, and keeps
  the modes a band had. Nothing is saved until Save.

## Gates

- `rotation` (`tests/rotation.sh`): a simulated TRX-duo over SKRS (12 bands on
  8 slots), P1 on two IPs, a hub with a worker; waits for a full minute.
- `schedule` (starts, weekends, the next change), `config` (what is refused,
  the count set by set, the worker's fragment), `rotation-js` (the page's
  reading of a start, of the sets, of the Aggregator's files).
