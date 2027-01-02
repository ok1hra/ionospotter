# NCDXF beacons: how strong the world arrives

Eighteen transmitters around the world, run by NCDXF with the IARU, take
turns on five frequencies. IonoSpotter measures each of them wherever a band
it receives holds one of the five, and Statistics shows how strong each was
over time (proposed and approved by Dan, 2027-01-02). Nothing is spotted and
nothing is sent. What the user sees is MANUAL.md "NCDXF beacons".

| File | What is in it |
| --- | --- |
| `src/headless/ncdxf_det.c` / `.h` | the schedule, the beacons' table, the detector: one slot's samples → is it there, how strong |
| `src/headless/ncdxf.c` / `.h` | the module: the front end, the slots, what is known of each transmitter, the history's file, NCDXF's list, the JSON |
| `src/headless/ncdxf_synth.c` | a beacon made up, for the gates and the mock |
| `src/ncdxf_test.c` | gates `ncdxf` (the detector) and `ncdxf-module` |
| `src/ncdxf_replay_main.c` | `ionospotter-ncdxf-replay`: recordings through the module |
| `web/ncdxf.js`, `Charts.beacons` in `web/charts.js` | the card in Statistics |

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
page adds the board's `fs_dbm`), and the weakest dash that stands over the
noise.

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

## NCDXF's list of the silent

`https://www.ncdxf.org/beacon/IBPStatus.csv`, once a day at most (they ask
for that), by libcurl on the thread `skim-ncdxf`, kept as `ncdxf-status.csv`.
Not fetched: a beacon is simply "not heard". The list only dims a row and
writes *off* there; a beacon on the list is still measured. The test signal
(`type=mock`) fetches nothing; `SKIM_NCDXF_URL` is the gates' stand-in.

## The API

`GET /api/ncdxf?t0=<unix s>&step=<s>&n=<buckets>[&band=20m][&call=OH2B]`, the
buckets those of stats.json so that the card stands on the charts' own time
axis (at most 2000; the same question within 20 s is answered from memory).

```
{"on":true, "bands":[{"band":"20m","khz":14100,"on":"20m","heard":9,"measured":18}],
 "band":"20m", "off_at":"2026-12-16", "t0":…, "step_s":720, "n":120,
 "beacons":[{"call":"OH2B","place":"Lohja, Finland","cont":"EU","at":130,"off":false,"km":1300,
   "st":"hh-.", "snr":[-3.5,…], "dash":"3200", "heard":[4,…], "n":[4,…]}, …18],
 "one":{"call":"OH2B","bands":{"20m":{"st":…,"snr":…,"lvl":[-98,…],"dash":…,"heard":…,"n":…}}}}
```

`st` a letter a bucket: h heard, - listened in vain, . not measured. `dash`
1 … 4 = heard down to 100, 10, 1, 0.1 W (not in the hours' ring). `heard` and
`n` only when a bucket holds more than one cycle. The distances are in
hundreds of km from the middle of the locator's square, for everyone.
status.json has `ncdxf` {on, bands}.

## Tried and left

- **The score alone** (no `match`): the long dash makes a beacon out of any
  carrier that comes and goes with the slot.
- **Measuring the band's phased combination**: its weights are for the
  stations of the band, and it would be one more thing that is or is not on.
  The detector's own weight per slot is better and always there.
- **Showing maybes**: at a score of 8 about 1.4 % of the slots of silent
  beacons pass.
- **Beacons as spots**: they are always there and call nobody.
