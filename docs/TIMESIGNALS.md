# The long-wave time signals (`time`)

Dan, 2026-12-31: "implementuj dekodery pro signaly od nejspodnejsiho pri
pouziti jednoho 192k pasma … a merit mezi nimi pripadne odchylky". One band of
192 kHz round 138 kHz holds six transmitters that send UTC (in North America
WWVB in MSF's place: "Two on 60 kHz"); each is decoded, its second is timed, and the page Time signals shows how far they are apart.

| | |
|---|---|
| Config | a band's mode `time`: `LF=138000 time,rate=192`. Off unless a band has it. On both antennas: `in=12` (or `ip=ab`) |
| Decoder | `src/headless/timesig_dec.c`/`.h`: one signal from its baseband at 2 kHz; pure (samples in, marks and codes out), no thread, no clock |
| Product | `src/headless/timesig.c`/`.h`: the front ends, the board's clock, the comparison, the day files, the JSON |
| Test signal | `src/headless/timesig_synth.c`: the signals as sent — for the gate and `[radio] type=mock`; the decoder never uses it |
| Page | `web/timesig.js`, `#tab-time`, its three pictures `web/time-dial.js`; the rail's button only while a band decodes them. `web/time-palette.js`: the waterfall's palette TIME |
| Endpoint | `GET /api/time?hours=&ref=`, `?minute=1` (the tape), `?scope=<station>&since=<n>` (the palette); status.json `timesig`, a band's `time_only` |
| The clock's use | `[ntp]`: docs/NTP.md |
| Gates | `timesig` (each decoder), `timesig-band` (all of them at 192 kHz through the module), `timesig-ab` (a band on both antennas), `timesig-na` (a station in North America), `config` |
| By hand | `ionospotter-timesig-replay` (a recording), `ionospotter-timesig-test sweep [station]` (the method's own error) |

## Rules

- **On the PC with the radio.** `@worker` is a config error with `time`: the
  deviations are measured on one board's sample clock and against this PC's
  clock, and a hub's wire would put its own delays in. The band's schedule and
  the thermal guard hold for it as for any band.
- **Two antennas are never combined** ("Both antennas"): a sum with weights
  that follow the signal would turn its phase and move its second.
- **The deviation between two stations never uses the PC's clock.** Both are
  timed on the same samples in the same minute. "Late here" does use it, and
  carries the network's and the board's delay.
- **No spots.** A band with only `time` (`time_only`) is left out of the lists
  of spots (Status' bands, Statistics, the search).
- **A time counts as read** once its own checks pass (parity, weekday against
  date; PCSK225: CRC-8 and Reed–Solomon; WWVB has neither: "Two on 60 kHz"); **locked** once a second code says
  the same time. A bare carrier or noise never locks (gate).
- **From outside** (a visitor) every time is a whole millisecond, no station
  has its standard error, and the ways are worked out from the place the map already
  gives outsiders: microseconds from several transmitters would say where the
  station stands.
- **Through the Panorama** the page comes as to any visitor from outside,
  while the station shares its pages there (`[server] waterfall`):
  docs/SERVER.md ("The waterfall through the server").
- Long wave is under what the STEMlab 122.88-16 is made for: its product sheet
  gives 300 kHz – 550 MHz (a transformer, AC-coupled). The strong stations
  should come through weakened. An active antenna or a preamplifier may have a
  high-pass of its own too. The config takes centres from 50 kHz
  (`SKIM_HD_CENTRE_MIN_HZ`).
- **225 kHz on the board** (a STEMlab 122.88-16, 2026-12-31 09:07–09:11 UTC,
  one Fast RX receiver, 125 s an antenna; dBm = dBFS + 10, the HF full
  scale): −62 dBm from a transmitting antenna (IN1), −42 dBm from a receiving
  loop (IN2); the carrier's SNR_2500 24 and 26 dB. PCSK225 locked on both,
  8 and 12 time codes read, none bad. The quietest 600 Hz lay at −131 and
  −114 dBFS/Hz, so the board's own noise is at most −131: on the loop at
  least 17 dB under what the antenna brings.
- **162 kHz the same way** (09:40–09:45 UTC the same day): −73 dBm from the
  transmitting antenna, −53 from the loop, SNR_2500 26 and 34 dB, the second
  marks matched 1.00 on both. 125 s hold no whole minute after the decoder
  has locked, so the recording was played twice in a row: each antenna's
  whole minute was read, and right. The quietest 600 Hz: −143 and −132
  dBFS/Hz. ALS162 comes 11 dB under PCSK225 on both antennas; its way is
  twice as long (−6 dB by the distance alone), so the input shows no steep
  fall between 225 and 162 kHz. The transmitters' powers, the ground and the
  antennas are not taken apart in that.
- **Under 100 kHz DCF77 is read on the board** (hra3, v0.22.0, 2026-12-31,
  half an hour from about 19:10Z, one antenna): locked by its amplitude and by
  its phase, C/N0 40 dB-Hz against 51 of ALS162 and 54 of PCSK225, the
  second to ± 16–35 µs and ± 3–13 µs a minute. RTZ showed a carrier at most,
  MSF and RBU nothing: whether that is the input, the antenna or the way is
  not taken apart.

## The band

`time` decodes what lies within 0.474 of the rate from the centre, ± 1 kHz. The
row LF in Settings moves its centre with its rate to hold the most:

| rate | centre | inside |
|---|---|---|
| 48 kHz | 68 kHz | RTZ, MSF, RBU, DCF77 |
| 96 kHz | 94 kHz | the same four |
| 192 kHz | 138 kHz | all six |
| 384 kHz | 200 kHz | all six |

Several bands may have `time`; a station is taken by the first that holds it.
Stations of two bands are not compared with each other (two receivers).

In North America 48 kHz round 68 kHz is enough: WWVB is the only one that
reaches there.

## Two on 60 kHz: MSF or WWVB

Dan, 2027-01-01: "pridej jeste casove zdroje pro severni ameriku, ktere se
aktivuji podle lokatoru ionospotteru (6 nejblizsich?)". North America has one
long-wave transmitter, WWVB, and it is on MSF's frequency.

- **Six transmitters a station, everywhere** (Dan: "i v evrope muzeme aktivovat
  jen sest nejblizsich stanic"). The table has seven and two share a frequency:
  the nearer of those by the locator is the station's (`skim_timesig_near`). In
  Europe these are the six nearest, WWVB the farthest (gate `timesig-na`) — but
  for Portugal, Iceland, Madeira, the Azores and the Canaries, where RTZ is a
  little farther than WWVB and stays, since WWVB could only come in MSF's place.
  DCF77 is one transmitter on two rows, its amplitude and its phase; in
  America RTZ stays in place of the nearer MSF, which WWVB covers. An eighth
  transmitter needs the count itself. No locator: MSF. Halfway lies in the Atlantic: Iceland has MSF, Boston WWVB.
- The other one has no decoder, no row on the page, no name in the waterfall,
  no line in the palette. status.json's `time_near` lists the keys a station
  has, also while no band decodes them (the page's Settings and waterfall go
  by it; a station older than v0.22.2 has none = MSF).
- **WWVB has no parity and no weekday.** In their place: the seven markers
  every ten seconds and the eleven seconds that are always 0 must be what the
  signal itself fits best there (an MSF signal was once read as a time when they
  were only taken for granted; gate `timesig`), every digit under 10 and in range, the day of the year within the year, the DUT1's sign one of
  its two patterns, the leap-year bit against the year — and each symbol surer
  than its second-best by a margin (`NO_PARITY_SURE`). As everywhere it locks
  only on a second frame that says the same.
- **The frame names the minute it is sent in** (its own second 0), DCF77's and
  MSF's the one that follows.
- **Its phase turns by 180°** for the second code it carries since 2012, 100 ms
  after the second. The carrier is followed on the square of the signal, where
  the half turns are gone, and each 100 ms are turned back before the level is
  read. The phase code itself is not read: it says the same minute.

The rest of America's time stations are on **short wave**: WWV and WWVH (2.5, 5,
10, 15, 20 MHz), CHU (3.33, 7.85, 14.67 MHz). Not built: each frequency takes a
receiver of its own, another decoder (ticks and a 100-Hz subcarrier; CHU 300 Bd
FSK), and the ionosphere moves its second by about a millisecond.

## Both antennas

`in=12` or `ip=ab` on the band's line (Settings → Bands & modes → LF: *both —
the better*), Dan, 2026-12-31: "dopiš dekódování obou antén zvlášť s
výběrem lepší". Refused until then.

- **Each antenna has decoders of its own**, fed its own IQ (`rx_iq2_cb`'s A and
  B, never the band's combination, also when CW is phased on the same band).
  One index is one instant on both: one ADC clock, two slots of the bitstream
  under one sample counter, or the agent's stamps (docs/PHASING.md). So two
  stations taken from different antennas are still compared on one clock.
- **A station is taken from the antenna whose second is the surer**
  (`pick_ants`, once a minute): the ratio of the two standard errors, its
  median over the last 15 minutes; a minute that one antenna alone measured
  counts for that one. The error, not the SNR: it is what the page compares,
  and it sees a pulse or a neighbour that the carrier's SNR does not. With no
  second measured on either (a bare carrier) the stronger carrier, by 3 dB.
- **It leaves an antenna only for one 1.4 times better**, on at least 5
  minutes. One minute's standard error comes from six parts of it, so it
  scatters by about a third; the median of 15 log ratios by some 0.15, and
  log 1.4 is over twice that: two equal antennas seldom change places. The
  choice counts for the minutes after it, never for those it was made of.
- **A minute the chosen antenna did not measure** is taken from the other. The
  state and the code shown are the chosen antenna's, unless the other has
  read more.
- **IN2 after IN1** on the page is what the two differ by for one station (the
  median of the last 15 minutes both measured). It stays in *late by* when a
  station and the reference come from different antennas; nothing is taken off
  for it. An untuned antenna should make it a few µs at most; a tuned loop or a
  narrow preamplifier can make more.
- **Antenna B gone** (IP B taken by another, a stream lost): zeros to its
  decoders, IN1 goes on alone, the page says so (`b_missing`, after 2 s).
- It costs a second slot (or receiver) and the decoders' CPU twice.
- The band's waterfall shows IN1. The band is in no list of phased bands.
- A band on one antenna is as before, its files too.

`GET /api/time` then has a band's `ants`, `b_missing`, a station's `ant` (0 =
IN1, 1 = IN2), `ants` (each one's state, SNR, error), `ab_us`, the minute's
`ant`, and over time `cn0_a`, `cn0_b`, `ant`. From outside no `se_us`, no
`ab_us`.

The gate's stations are synthetic: one on each antenna alone, two on both with
one 14 dB down, and one that changes sides, which the choice follows after some
5 minutes.

**On the air** (hra3, v0.22.1, a STEMlab 122.88-16, IN1 a transmitting antenna,
IN2 a receiving loop, 2026-12-31 22:32 – 2027-01-01 00:23 UTC): five of the six
locked, 111 minutes' codes read whole from each and none failed (PCSK225: 525
frames). MSF and RBU came on the loop alone (SNR 3 and 11 dB) and had not been
read there on one antenna; DCF77, ALS162 and PCSK225 on both. IN2 after IN1:
+12 µs by DCF77's phase, +23 ALS162, −60 PCSK225. The choice held: ALS162
was taken from IN2 in 4 % of the minutes, DCF77's phase in 5 %, the others from
one antenna throughout.
RTZ: no carrier.

## The signals

| | kHz | from | carries |
|---|---|---|---|
| RTZ | 50 | Irkutsk | as RBU; silent 19–20 UTC |
| MSF | 60 | Anthorn | the carrier off 100 ms (500 ms at the minute), bit A and bit B in the next 100-ms slots; odd parity; DUT1 |
| WWVB | 60 | Fort Collins | the carrier 17 dB down for 200 ms (0), 500 ms (1) or 800 ms (a marker); half turns of its phase for a second code; UTC, the day of the year, DUT1 |
| RBU | 66.667 | Taldom | ten slots a second, each 100 ms: phase tones of 100 Hz (0) or 312.5 Hz (1), 80 ms, index 0.698; the last 5 ms no carrier; even parities; DUT1 and dUT1 |
| DCF77 | 77.5 | Mainflingen | the carrier at 15 % for 100 ms (0) or 200 ms (1); none in second 59 |
| DCF77 phase | 77.5 | the same | ±15.6° by 512 chips of 120 cycles from 200 ms on, turned round for a 1 |
| ALS162 | 162 | Allouis | phase ramps of ±1 rad round the second, twice for a 1; DCF77's code; off on Tuesdays 8–12 h French time |
| PCSK225 | 225 | Solec Kujawski | phase data at 50 bit/s, 96-bit frames; a time frame begins at seconds 0, 3, 6 … |

Not built: BPC (68.5 kHz, China), EFR (129.1, 135.6, 139 kHz), JJY (40 kHz,
and 60 kHz, which it shares with MSF and WWVB).

What the air says otherwise than the texts (recordings from Austria and
Fulda, 2026-12-31 — KiwiSDRs of others, not kept in git):

- **DCF77's phase code** has the opposite sign of the usual description: chip
  1 of the generator is the phase ahead for a data 0. Its seconds 0–9 are 1,
  10–14 and 59 are 0.
- **DCF77's amplitude comes 90–105 µs after its phase code** at both places: the
  carrier's fall is timed at its template's half, the transmitter's is not
  instant. It is a property of the signal, not of a decoder.
- **RBU's tones** are −0.698·sin from 10 ms in the slot on.
- **PCSK225** slews its phase over the whole 20 ms of a bit; the mark is where
  the phase begins to move for the first bit. So timed it is some 5.5 ms
  late, and it steps by ±0.25 ms between minutes.
- A KiwiSDR puts about 1.5 ms of its own on every arrival.
- **WWVB** (KiwiSDRs of others in Alberta and Indiana, 1350 and 1480 km, 2026-12-31
  from 23:45 UTC, by night): C/N0 47 and 31 dB-Hz, five whole minutes of five
  read on both, none failed, and in Alberta over the new year (2026-12-31 23:59,
  2027-01-01 00:00). Its second came 1.57 and 1.61 ms after the ground's way:
  70–110 µs over the KiwiSDR's own, and the sky wave is some 70 µs longer.
  In Louisiana its carrier was too weak to read.

Read on the air: MSF, WWVB, RBU, DCF77, DCF77 phase, ALS162, PCSK225. **RTZ has
only been read synthetic** (its code is RBU's). **WWVB has not been read on a Red
Pitaya**: no board of ours stands in America.

## How a second is timed

The carrier is followed and turned away; each second is laid over what this
station's second may look like, at every shift, until one shift stands out
(a rank test: ties count half, or a bare carrier would pass). Over 60 s of
samples the fits of all seconds are added up on a grid of a tenth of a sample,
the grid's peak is the mark, and the spread of six parts of the window its
standard error. The board's clock comes from the carriers (the median of those
over 30 dB-Hz): it takes the marks to true seconds, and it is a check of
`[radio] clock_ppm`.

The deviation = (mark − reference's mark) − (its way − the reference's way), each way
along the ground at the speed of light. By night a sky wave comes later than
that: a deviation that grows after sunset is the path's, not the transmitter's.

The method's own error, a strong signal at every place in a sample
(`sweep`, through the product's filter), µs: RTZ and RBU −2 … +6, MSF ±4,
WWVB −3 … +4, DCF77 0 … +7, its phase −4 … +8, ALS162 ±18, PCSK225 −35 … +1.

The reference, unless one is picked: the first that has the minute of DCF77
phase, DCF77, MSF or WWVB, ALS162, RBU, RTZ, PCSK225 (the smallest error first).

## The averaged clock

One UTC from all of them (Dan, 2026-12-31): the page's large clock and the NTP
server's (`avg_minute`, `avg_line` in timesig.c). It is kept against
`CLOCK_MONOTONIC_RAW`, which nothing sets or slews. This computer's own clock
would not do: on hra3 it went 5 ms aside in a quarter of an hour under
systemd-timesyncd.

Each minute, for each **locked** station: when its second came (raw) − the
UTC it is − its way here (the ground, the speed of light) − the receive path −
what the signal itself comes late by. Then:

1. The largest set that agrees (each within what it is known to) is taken; the
   rest is left out of this minute. A station that sends wrong, or comes by the
   sky, does not pull the clock.
2. Their mean, each weighed by 1/(its error² + how well its lateness is
   known²). DCF77 counts once, by its phase when it has it.
3. A weighted line through the last 20 minutes gives the clock and the
   computer's rate; a minute over 1 ms off the line is skipped, three in a row
   start it anew.

It runs after three minutes. With no station it goes on by its line, less and
less sure (0.2 ppm of the time gone), says so after 3 minutes, and stops after
4 hours. It needs the locator. A leap second: told by the stations, believed
after five codes in a row and before 1 January or 1 July alone; from that
second the clock is off for 5 minutes, then starts anew.

**How sure.** σ on the page = the scatter, what the signals' lateness is known
to, and the receive path's own error, which is most of it (±200 µs).

**Each station against it.** `/api/time` `avg.says`: of the newest minute, how
much later than the averaged clock's each station's second begins, all that is
known of it taken off (`off_us`), how sure that is (`sd_us`: its error, its
signal's lateness, its way; not the receive path, which is common to all), and
whether it counted (`in`). Not while the clock goes on without a station, and
**never from outside**: beside the whole milliseconds a visitor has, worked
out with the way from the map's own place, a number in µs worked out with the
true way would say the difference of the two ways, so where the station
stands. A rounder number would not help: watched for a day it crosses its
step.

### What a signal comes late by

A decoder times its template; a transmitter is not one. Measured on hra3 on
2026-12-31 from 19 UTC against DCF77's phase, whose chips are the sharpest,
medians of minutes (`SIGNAL[]`):

| | late, µs | taken as known to, µs |
|---|---|---|
| DCF77 phase | 0 (the reference) | 10 |
| DCF77 | +90 (84 there; 90–105 at two places before) | 25 |
| ALS162 | −420 (the middle 80 %: −472 … −371) | 150 |
| PCSK225 | +5490 (its phase slews over a whole bit) | 200 |
| MSF, RTZ, RBU | 0: MSF +294 and RBU −332 in one night (hra3, 111 minutes each), the sky wave in them; not taken over until a day says the same. RTZ not heard | 150, 300, 300 |
| WWVB | 0: roughly, above ("What the air says") | 300 |

One receiver, one evening. The sky wave is in it for the far ones: by day
ALS162 may read otherwise.

### The receive path

From the antenna to the computer's clock (`skim_timesig_path_us`). On
IonoSpotter's own bitstream the filters are worked out from their lengths (the
CIC stages, the FIR, a half-band a halving of the rate):

| rate | filters, µs |
|---|---|
| 384 kHz | 180 |
| 192 kHz | 490 |
| 96 kHz | 800 |
| 48 kHz | 1419 |

To that the agent's reading (it polls the DMA), the wire, the threads.
Measured whole at 192 kHz on hra3 (2026-12-31 19:56–20:11 UTC, 15 rounds
against the NTP servers of CESNET, CZ.NIC and PTB, 5.7 ms there and back):
DCF77's phase came 1026 µs late in the median, scatter 229 µs. So **500 µs
beside the filters, known to ±200** — the internet's own asymmetry is in both
numbers. HPSDR Protocol 1 (Pavel Demin's bitstream): 900 ± 500 µs, **not
measured**. `[ntp] path_us` replaces it all: whoever has a GPS clock on the
LAN compares and puts the right one there.

An exact one would need the agent to send pairs (its time, its sample count):
not built.

## The page

- **The large clock** is a studio clock (Dan, 2027-01-02, picked of six
  drawn): the time in lamps, a lamp a second round it, twelve that always
  burn, the colon out for the second half of each second. As large as the
  column beside it is high, and never higher than the window. It is the averaged clock; before it runs the best
  station's own as it is read, and the words beside it say which. The time
  stands in `#time-clock` as a text too, for a reader of the screen, and its
  class is the colour. Green = averaged from
  what is measured now, yellow = going on without a station, white = one
  station's time as read (Dan, 2027-01-01: a colour that stands out, and how
  exact it is). σ stands under it as a figure (`#time-sure`), from outside and
  in the Panorama too ("at je videt co to umi"), there to 10 µs: it holds
  nothing of the station's place, unlike a time. The browser puts it
  onto its own clock by the quickest of its last ten answers (half the way
  there and back).
- **This minute** (`#time-tape`; `/api/time?minute=1` once a second while the
  page is looked at, the palette's own pace): a row a transmitter, a bar a
  second as wide as its symbol says, the newest white, pale grey the minute
  before until this one is read; over them what the first row's code says
  where (`TimePal.parts`: a part once it is whole and its check does not say
  no). A symbol is there 3 to 4 s after it was sent, so the hand runs ahead of
  the bars. PCSK225 has a bar of three seconds where a frame with the time
  was read, a hairline where there was none (it sends other frames too).
- **Where each station puts the second** (`#time-spread`): `avg.says` on ±1 ms,
  a point and its ±σ a station, the averaged clock's own σ as the band, the
  computer's clock as a square. The scale steps up (2, 5, 10 ms …) when the
  band or a station that counts would not fit; one that does not count, or the
  computer, is an arrow at the edge with its number. Hollow = left out of the
  average. **Early is left**: a computer's clock that is ahead begins its
  second early. At home and for the manager only ("Each station against it").
- Both have the same rows, **the surest station first**; two within a quarter
  of each other keep their places. Where that is not told (from outside,
  before the average runs) the one whose code is written over the tape is
  first, then the strongest. DCF77 is one row, by its amplitude or its
  phase. A row is there while the station is read, or while the clock still
  stands on it.
- **In the top bar** on every tab, with the date, only while the averaged
  clock runs (status.json `lf_clock`; WEB.md "The top bar").
- **Sorted by SNR**, as it is shown (whole dB, so two alike do not change
  places at every answer), what is not heard last. **The best** = the
  strongest that is locked: its row lit in every table and its plot marked.
  It is not the reference, nor the one that weighs the most in the clock:
  DCF77's phase is the exactest at any strength.
- **One station alone** (WWVB in North America) has nothing to be compared with:
  *Over time* then opens on *late here*, and *late by* says why it is empty.
- **No empty rows**: a plot only for a station with a point in the range, a
  code only for one something was read of; the others are named under them.
  The clocks' table keeps all, for their state.
- A name, with the waterfall's icon before it, is a link to the waterfall on
  its carrier (`#listen=77500&mode=TIME`), for the stations with the palette
  (Europe's and WWVB).

## The palette TIME

How a signal is read (Dan, 2026-12-31: "vizualizace dekodovani evropskych
stanic (bez ruska)"): MSF, DCF77 by its amplitude and by its phase, ALS162,
PCSK225; in North America WWVB (its two codes: the level, the half turns taken
off). Every second from its own mark on, as the decoder has it
(`skim_ts_dec_scope`, 100 points of 10 ms from −100 ms on), never against
another clock:

- **the newest second**: the level, the phase, or for DCF77's phase the sum
  along the 512 chips; under it dashed what the symbol read should look like,
  shaded where a 0 and a 1 differ;
- **the minute**, a column a second, under each its symbol, and the fields
  they make; the last minute's pale until this one gets there;
- **the fields**, each with its value and its parity;
- **PCSK225**: a frame of 96 bits, the last ten, and the five bytes of time
  turned back (the scrambling, the count of 3 s since 2000).
- **the transmitter** beside the list in its head: where it is and how far
  from the receiver (Dan, 2027-01-01: "jeho umisteni a vzdalenost v km"), the
  same number as on Time signals: by the locator, to 10 km. A palette under
  640 px has it with the state on the head's second line; a station not decoded shows none
  (the server says nothing of it);
- **the speaker** in its head: the station heard, off whenever it opens
  (WATERFALL.md "The palettes and the sound").

`/api/time?scope=<station>&since=<n>` once a second while it is open: the
seconds since number n (14 kept). In it only what is on the air, so outsiders
get it whole, and the distance, for them from the place the map gives them. In
the picture itself each field stands beside the carrier once it is whole ("hour
22"); from 12 rows a second on each symbol too.

## Losses and restarts

Lost IQ (the monotonic clock ahead of the samples by over 0.25 s for 3 s) is
filled with zeros, so the seconds go on; over 60 s the decoders start again.
A new run has a new number: the places of two runs are never compared.

## Kept

`<state>/ionospotter/timesig/YYYY-MM-DD.tsv`, 31 days: unix time of the
minute's middle, run, station, place in the second µs, against the PC µs, whole
seconds, standard error µs, C/N0 dB-Hz, the board's clock ppm, marks. A band on
both antennas has a line for each, with two more columns: `a` or `b`, and 1 at
the one the minute was taken from. The last 48 h are read back at the start,
and a station goes on from the antenna it was on. About 0.7 MB a day an antenna.

## Sources

The formats: PTB (DCF77), NPL (MSF), VNIIFTRI's bulletins (RBU, RTZ),
ANFR/LNE (ALS162), NIST's
"Enhanced WWVB Broadcast Format" 1.01 (WWVB), GUM's description of e-Czas and Wojciech Kaczmarski SP5WWP's
and SP6HFE's published work on it (PCSK225), Pieter-Tjerk de Boer PA3FWM's
analyses of DCF77's and ALS162's phase. The code is ours. How far each
laboratory's UTC(k) is from UTC (nanoseconds) is in BIPM's Circular T: nothing
that shows here.
