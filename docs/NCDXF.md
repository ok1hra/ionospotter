# NCDXF beacons: how strong the world arrives

Eighteen transmitters around the world, run by NCDXF with the IARU, take
turns on five frequencies. IonoSpotter measures each of them wherever a band
it receives holds one of the five, and Statistics shows how strong each was
over time (proposed and approved by Dan, 2027-01-02). Since the same day the
waterfall has a palette that shows the detector at work, the map has the
beacons on it, and the band's conditions count them in. Nothing is spotted and
nothing is sent, and **nothing of it needs the internet**. What the user sees is
MANUAL.md "NCDXF beacons", "The NCDXF palette" and "The map".

| File | What is in it |
| --- | --- |
| `src/headless/ncdxf_det.c` / `.h` | the schedule, the beacons' table, the detector: one slot's samples → is it there, how strong |
| `src/headless/ncdxf.c` / `.h` | the module: the front end, the slots, what is known of each transmitter, the history's file, NCDXF's list, the JSON |
| `src/headless/ncdxf_synth.c` | a beacon made up, for the gates and the mock |
| `src/ncdxf_test.c` | gates `ncdxf` (the detector) and `ncdxf-module` |
| `src/ncdxf_replay_main.c` | `ionospotter-ncdxf-replay`: recordings through the module |
| `web/ncdxf.js`, `Charts.beacons` in `web/charts.js` | the schedule and the words all of the page uses, the card in Statistics, the map's feed |
| `web/ncdxf-palette.js` | `NcdxfPal`: the palette over the waterfall |
| `web/map.js` (`SkMap.beacons`) | the beacons on the map |
| `src/headless/prop.c` | the beacons in the band's conditions (CONDITIONS.md) |

## The schedule

14100, 18110, 21150, 24930 and 28200 kHz; a slot is 10 s, a cycle 180 s from
a UTC time that divides by it. On frequency k (0 … 4) the slot s belongs to
beacon `(s − k) mod 18`: each goes up one band every ten seconds. In its slot
a beacon sends its call at 22.2 words a minute (a 54-ms dot) with 100 W, then
four dashes of a second with 100, 10, 1 and 0.1 W.

So nothing has to be decoded: at every moment it is known who sends, what and
where. The question is only whether it arrives, so a beacon is measured far
below what can be read.

A band holds a frequency when it lies within 45 % of the rate around its
centre, less 500 Hz (`skim_ncdxf_covers`; the page's `ncdxfShow` has the same
rule). 20 m from its low edge needs 192 kHz. The first receiver that holds a
frequency measures it.

## Is it there

`skim_ncdxf_detect` looks over frequency and delay for the place where the
power follows the call best:

- **marks**: the call's dots and dashes and the 100-W dash; **spaces**: the
  gaps between letters and words, 0.18 s before the start, and the places of
  the 1-W and 0.1-W dashes;
- **score** = (marks' power − spaces' power) / its spread in the noise;
- **noise** from 32 frequencies beside the search, in 64-ms Hann-windowed
  pieces, median of medians. The windows matter: without them a strong beacon
  leaked into its own noise and its dashes read 2 dB low. A segment more than
  1.6 × noisier than the slot (a pulse) counts less;
- two refusals: more than 0.3 of the marks' power in the spaces = a carrier;
  the call and the long dash not both there (one under a tenth of the
  other) = not a beacon. A carrier 1–2 Hz off the searched place passed
  before this rule;
- **match** and **rival**: how well the power follows this call's keying dot by
  dot, and how well it follows the best of the other seventeen. The score
  alone cannot tell them apart, because the long dash carries most of the
  power.
- **two antennas** (`in=12`, `ip=ab`): both are given, and the detector finds
  the weight with the best marks over spaces itself. Common noise goes away
  with it (gate `ncdxf`: +9.7 dB). The band's phasing has no part in it.

What is reported is the **SNR in 2500 Hz with the key down** of the 100-W
signal (`SNR_2500`; Es/N0 of a dot is 21.3 dB more), the level in dBFS (the
page adds the board's `fs_dbm`), and the four dashes, each by itself.

**The four powers** (Dan, 2027-01-02: "který z výkonů prochází v jaké síle").
Each dash of a second is measured alone over the noise and heard from 7 × the
noise in 1 Hz (`SKIM_NCDXF_DASH_ON`), which is −25.5 dB in 2500 Hz. They
count from the strongest down to the first that is lost: a pulse in the place
of the 0.1-W dash is no 0.1 W when the 1 W did not come. On an even path they
stand 10 dB apart; fading within the four seconds moves them.

## Heard, maybe, silent

| | score | match |
| --- | --- | --- |
| heard | ≥ 14 | ≥ 0.30 and 0.05 over the rival |
| maybe | ≥ 8 | ≥ 0.20 |
| one to learn from (the wide search) | ≥ 20 | ≥ 0.30 and 0.10 over the rival |

Two maybes within four cycles on one frequency (± 1.5 Hz) are both heard. A
maybe alone is stored, and shown as not heard.

## Where a transmitter stands

Each transmitter is a few ppm off its frequency, and so is the board's
crystal. Nothing of it is set by the user:

- **Nothing known**: looked for within ± 8 ppm (± 5 around the others once two
  are known) and ± 250 ms. Found twice within 40 minutes at the same offset
  and the same delay, on whatever band, it is known. What was found once is
  kept for each frequency apart: its turns on two bands are ten seconds apart,
  and one place for both was overwritten by the other band each time when they
  did not quite agree.
- **Known**: looked for within ± 2.5 Hz + 0.10 ppm of its place, more with
  every hour unheard (at most 0.6 ppm), and ± 25 ms around its way: the great
  circle, from 9000 km on the long way round too. ZL6B comes here the long
  way in the morning, about 100 ms late.
- **Our own crystal moves them all.** When a beacon that is heard moves, those
  not heard in the last two hours are moved with it (`move_others`); each of
  the heard gives its share, so the shares add up to what they moved
  together. Without this rule each had to be found anew by the wide search.
- **Our clock's correction changed** (`clock_ppm`, `host@ppm`): the offsets are
  kept without it. The same board set right stands where it stood; another
  board stands where its own correction puts it. Both places are tried.

`<state>/ncdxf-known.tsv` holds them: the call, the offset in ppm, when it was
last heard, how often, the clock's correction then; and `lag_ms`, how late the
slots come beside the way.

## Measured

Two recordings of the station's own air, both antennas, 20, 17, 15 and 10 m,
replayed together by the time of their samples, as a station has them.

**2026-12-18 07:00–07:40 UTC** (13 cycles), the offsets known, 152 cycles heard:

| Band | Cycles heard |
| --- | --- |
| 20 m | ZL6B 13, RR9O 13, 4X6TU 13, OH2B 10, JA2IGY 8, LU4AA 8, ZS6DN 7, 4S7B 6 |
| 17 m | RR9O 13, 4X6TU 13, 4S7B 12, JA2IGY 8, ZS6DN 8 |
| 15 m | 4X6TU 13, 4S7B 7 |
| 10 m | none |

Starting with nothing known: 125. The strong ones miss one cycle; a weak one
waits until it was found twice, OH2B and LU4AA nearly to the end.

**2026-12-23 09:00–09:21 UTC**, 20, 17 and 15 m, with the offsets of 12-18: all
of them stood 0.4–0.8 ppm lower, which was the board's crystal. 17 cycles
heard without `move_others`, a place for each frequency and the wider window,
39 with them. The beacons wandered by 2–3 Hz from cycle to cycle that day.

**False ones**: five beacons were off the air by NCDXF's list. Looked for at
four sets of invented offsets on 12-18 (1072 slots), none was heard and two
were maybes. The window was chosen on a replay of a band after another:
± 1 Hz 1 heard, ± 2.5 Hz 1, ± 4 Hz 2, and ± 4 Hz gave hardly more of the real
ones. So ± 2.5 Hz, and about one wrong cell in a thousand or fewer.

**A recording's start** is stamped by `[record]` when its first block is whole:
a band at 48 kHz is some 34 ms later than one at 192 kHz. The live program
takes the block's length off; the replay takes it as `17m@34000`.

**On made-up air** (gate `ncdxf`): −8 dB all eighteen found with nothing
known, frequency to 0.15 Hz, delay to 3 ms, SNR to 1.4 dB; −17 dB 90 of 90
with the place known; another beacon's call never taken; carriers and pulses 0
of 60; noise alone 0 of 250.

**CPU**: 0.3–0.5 % of a core for a band at 48 kHz, 0.6–0.9 % at 192 kHz, 1.5 %
at 384 kHz, two antennas each. It runs on the source's digital thread beside
the other front ends.

## When it is not measured

A cell is empty, not silent, when the slot was not received whole: the band
was paused (schedule, rotation, thermal guard), IQ was lost in it, the station
transmitted (`/api/ptt`), or the program did not run. A hub measures the bands
it gives to its workers; a worker measures nothing. Off: `[ncdxf]
enabled=false` (Settings → Decoders).

## The history's file

`<state>/ncdxf.bin` (about 22 MB, fixed): 43 200 cycles (90 days) and 17 520
hours (2 years), rings in place, 368 bytes a row: 5 frequencies × 18 beacons.
A cycle's cell holds the state, the weakest dash, the SNR in half dB, the
level, and how much better the second antenna was. An hour's holds how many
cycles were measured, how many heard, and the means over those heard. Written
a cycle at a time from the main loop's tick. Disk (Statistics) counts it among
the statistics.

`<state>/ncdxf-power.bin` (about 29 MB, fixed) holds the four powers beside it, in
rings of the same length: 368 bytes a cycle (a half dB each, 0 = not
heard), 728 an hour (the mean over the cycles heard, and how many). A file of
its own and not a wider row: the history kept before 2027-01-02 stays as it
was, its powers are simply not known.

## NCDXF's list of the silent: an option, off

`[ncdxf] list=true` (Settings → Decoders → NCDXF beacons) fetches
`https://www.ncdxf.org/beacon/IBPStatus.csv`, once a day at most (they ask
for that), by libcurl on the thread `skim-ncdxf`, kept as `ncdxf-status.csv`.
**Off unless the user switches it on, and nothing may depend on it** (Dan,
2027-01-02: "stahování seznamu majáků z ncdxf má být jako option, na které
nestojí žádná funkcionalita — ionospotter je konstruován jako offline
nástroj"). Off, or not fetched: a beacon is simply "not heard", and a list kept
from before is not shown. The list only dims a row and writes *off* there; a
beacon on it is measured, drawn and counted as any other. The conditions do not
read it: what a beacon that broke down does to them is taken care of by their
median (CONDITIONS.md). The test signal (`type=mock`) fetches nothing;
`SKIM_NCDXF_URL` is the gates' stand-in.

## The palette

**NCDXF** in the waterfall's bar (there while a band holds one of the five
frequencies, `Wf.bandsAt`), *watch the detector* in Statistics, or a link
`#listen=18110000&mode=NCDXF`. It measures nothing: it draws what the detector
looked at and decided, from `/api/ncdxf?scope=<band>&since=<seq>` once a second.
From the top:

- whose turn it is, by the schedule and the station's clock; where it stands,
  how far, which way, who comes next;
- **the slot running**: the power at the beacon's place, a dot's length every
  half a dot, in dB over the noise of the slot before; behind it the call's
  dots and dashes and the four powers as they should come. Only for a beacon
  whose place is known, and only kept while somebody asks (6 s, `WATCH_US`);
- **the turn before** with its verdict, the same trace at the place found;
- **which power got through**: the four as bars in dB, a line at the least a
  dash needs;
- **where**: the score at each frequency looked at, with the lines for maybe
  and heard; **whose**: how well the keying is each of the eighteen calls;
- the numbers: score, likeness, off frequency in Hz and ppm, when it came and
  how long its way takes, each antenna alone, the noise, how widely it was
  looked for;
- **every beacon's last turn on every band**, the cell framed where it sends
  now. A band's name switches the palette to it.

On the waterfall a faint line marks each slot and each turn gets its call (and
its dB, when heard) beside the frequency. Its speaker is the bar's own, CW in
250 Hz (`Wf.timeListen`, as TIME's). A frequency that is not measured
(`[ncdxf] enabled=false`) opens all the same and says so.

`SkimNcdxfView` is the detector's second output: filled by `skim_ncdxf_detect`
as it goes, read by nobody but the palette; it changes no verdict.

## On the map

The eighteen beacons where they stand (Dan, 2027-01-02: "nevýrazné ty, co
nejsou slyšet, výrazné ty, co slyšet jsou, a mají se podle časového plánu měnit
značky, ideálně na to přidat filtr"). A mast: filled = heard in its last turn, an
outline = heard within the hour but not then, small and faint = not heard. Its
colour is the band that carries it best. A ring in a band's colour: it sends
there now; every ten seconds the rings move on. The layer *NCDXF* and beside it
the filter: all, heard only, or one band.

They lie on a canvas of their own over the map (`.map-bcn`), so a turn redraws
nothing else. Their marks keep the spots' labels off, their calls take only what
room is left. They never widen the automatic zoom and are in no count. Under
heat and VOACAP they are off. `ncdxf.js` asks `/api/ncdxf?now=1&since=` once a
slot, 2.5 s after it ended, and only while the map is looked at with the layer on.
The Panorama and a map in a frame get no data and show no button.

## The API

`GET /api/ncdxf?t0=<unix s>&step=<s>&n=<buckets>[&band=20m][&call=OH2B]`, the
buckets those of stats.json so that the card stands on the charts' own time
axis (at most 2000; the same question within 20 s is answered from memory).

```
{"on":true, "bands":[{"band":"20m","khz":14100,"on":"20m","heard":9,"measured":18}],
 "band":"20m", "off_at":"2026-12-16", "t0":…, "step_s":720, "n":120,
 "beacons":[{"call":"OH2B","place":"Lohja, Finland","cont":"EU","at":130,"off":false,"km":1300,
   "st":"hh-.", "snr":[-3.5,…], "dash":"3200", "heard":[4,…], "n":[4,…]}, …18],
 "one":{"call":"OH2B","bands":{"20m":{"st":…,"snr":…,"lvl":[-98,…],"dash":…,"heard":…,"n":…}},
        "watts":[{"snr":[-3.5,…],"heard":[4,…]}, …4]}}
```

`st` a letter a bucket: h heard, - listened in vain, . not measured. `dash`
1 … 4 = heard down to 100, 10, 1, 0.1 W (not in the hours' ring). `heard` and
`n` only when a bucket holds more than one cycle. `watts`: the one beacon's 100, 10,
1 and 0.1 W on the band asked for. The distances (hundreds of km) and the
bearings `az` are from the middle of the locator's 4-character square, for
everyone. status.json has `ncdxf` {on, bands}.

`band=all`: each beacon on the band that carried it best in each bucket; `best` a
character a bucket (0 … 4 = 20, 17, 15, 12, 10 m, `.` none), `on` every band it was
heard on, a base-32 digit a bucket (bit 0 = 20 m …). `watts` is then of the best
band.

`?now=1[&since=<seq>]`: every beacon's last turn on every band, for the map.
`seq` goes up with each slot decided; `beacons` is left out while it is the one
given.

```
{"on":true, "now":<ms>, "bands":[…], "seq":41,
 "beacons":[{"call":"OH2B","place":…,"cont":"EU","off":false,"km":1300,"az":23,"lat":60.31,"lon":24.38,
   "on":{"20m":{"st":"h","at":<utc>,"heard":<utc>,"snr":-3.5,"w":[-3.1,-13.8]}}}, …18 in the schedule's order]}
```

`w`: dB of 100, 10, 1, 0.1 W down to the first that was lost; `heard`, `snr`, `w` only
when it was heard within the hour. `?scope=20m[&since=]` adds what the palette draws:
`live` (the slot running) and `last` (the one decided, only while it is new). The
arrival is in whole milliseconds.

```
"band":"20m", "khz":14100, "maybe":8, "heard":14, "wide":20, "key":0.30,          the limits
"live":{"utc":…,"call":"OH2B","known":true,"marks":[[0,162],…]  ms, the call and the four dashes
        "hz":1.2,"t_ms":74,"from_ms":-189,"step_ms":27,"v":[dB over the noise,…]},
"last":{"utc":…,"call":…,"st":"h|m|-","wide":false,"long":false,"marks":…,
        "score":31.2,"match":0.88,"rival":0.41,"hz":1.2,"ppm":0.085,"t_ms":74,
        "snr":-3.5,"a":-4.1,"b":-9.0,"noise":-142.3 (dBFS in 1 Hz),
        "dashes":2,"w":[-3.1,-13.8,null,null],"w_min":-25.5,
        "look":{"hz","pm_hz","t_ms","t2_ms" (the long way round),"pm_ms"},
        "trace":{"from_ms","step_ms","v"}, "by_hz":{"from","step","v"}, "keys":[18]}
```

## Tried and left

- **The score alone** (no `match`): the long dash makes a beacon out of any
  carrier that comes and goes with the slot.
- **Measuring the band's phased combination**: its weights are for the
  stations of the band, and it would be one more thing that is or is not on.
  The detector's own weight per slot is better and always there.
- **Showing maybes**: at a score of 8 about 1.4 % of the slots of silent
  beacons pass.
- **Beacons as spots**: they are always there and call nobody.
- **NCDXF's list in the conditions** (leave out who is off the air): a function
  hanging on a download. The weighted median does without it.
- **Yellow for the palette's colour**: it differs best from the other modes',
  but it is the watched calls' gold. `--ncdxf` is teal.
