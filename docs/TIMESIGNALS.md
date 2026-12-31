# The long-wave time signals (`time`)

Dan, 2026-12-31: "implementuj dekodery pro signaly od nejspodnejsiho pri
pouziti jednoho 192k pasma … a merit mezi nimi pripadne odchylky". One band of
192 kHz round 138 kHz holds six transmitters that send UTC; each is decoded, its
second is timed, and the page Time signals shows how far they are apart.

| | |
|---|---|
| Config | a band's mode `time`: `LF=138000 time,rate=192`. Off unless a band has it |
| Decoder | `src/headless/timesig_dec.c`/`.h`: one signal from its baseband at 2 kHz; pure (samples in, marks and codes out), no thread, no clock |
| Product | `src/headless/timesig.c`/`.h`: the front ends, the board's clock, the comparison, the day files, the JSON |
| Test signal | `src/headless/timesig_synth.c`: the signals as sent — for the gate and `[radio] type=mock`; the decoder never uses it |
| Page | `web/timesig.js`, `#tab-time`; the rail's button only while a band decodes them |
| Endpoint | `GET /api/time?hours=&ref=`; status.json `timesig`, a band's `time_only` |
| Gates | `timesig` (each decoder), `timesig-band` (all of them at 192 kHz through the module), `config` |
| By hand | `ionospotter-timesig-replay` (a recording), `ionospotter-timesig-test sweep [station]` (the method's own error) |

## Rules

- **One antenna, on the PC with the radio.** `ip=ab`, `in=12` and `@worker` are
  config errors with `time`: the deviations are measured on one receiver's
  sample clock and against this PC's clock, and a hub's wire or a phased pair
  would put its own delays in. The band's schedule and the thermal guard hold
  for it as for any band.
- **The deviation between two stations never uses the PC's clock.** Both are
  timed on the same samples in the same minute. "Late here" does use it, and
  carries the network's and the board's delay.
- **No spots.** A band with only `time` (`time_only`) is left out of the lists
  of spots (Status' bands, Statistics, the search).
- **A time counts as read** once its own checks pass (parity, weekday against
  date; PCSK225: CRC-8 and Reed–Solomon); **locked** once a second code says
  the same time. A bare carrier or noise never locks (gate).
- **From outside** (a visitor) every time is a whole millisecond, there is no
  standard error, and the ways are worked out from the place the map already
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
- **Under 100 kHz nothing has been measured on the board yet** (RTZ, MSF,
  RBU, DCF77): Fast RX tunes from 100 kHz (`fastrx.c`), and 225 and 162 kHz
  do not say how much the input takes away at 77.5.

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

## The signals

| | kHz | from | carries |
|---|---|---|---|
| RTZ | 50 | Irkutsk | as RBU; silent 19–20 UTC |
| MSF | 60 | Anthorn | the carrier off 100 ms (500 ms at the minute), bit A and bit B in the next 100-ms slots; odd parity; DUT1 |
| RBU | 66.667 | Taldom | ten slots a second, each 100 ms: phase tones of 100 Hz (0) or 312.5 Hz (1), 80 ms, index 0.698; the last 5 ms no carrier; even parities; DUT1 and dUT1 |
| DCF77 | 77.5 | Mainflingen | the carrier at 15 % for 100 ms (0) or 200 ms (1); none in second 59 |
| DCF77 phase | 77.5 | the same | ±15.6° by 512 chips of 120 cycles from 200 ms on, turned round for a 1 |
| ALS162 | 162 | Allouis | phase ramps of ±1 rad round the second, twice for a 1; DCF77's code; off on Tuesdays 8–12 h French time |
| PCSK225 | 225 | Solec Kujawski | phase data at 50 bit/s, 96-bit frames; a time frame begins at seconds 0, 3, 6 … |

Not built: BPC (68.5 kHz, China), EFR (129.1, 135.6, 139 kHz), JJY and WWVB on
60 kHz (they share it with MSF).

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

Read on the air: MSF, RBU, DCF77, DCF77 phase, ALS162, PCSK225. **RTZ has only
been read synthetic** (its code is RBU's).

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
DCF77 0 … +7, its phase −4 … +8, ALS162 ±18, PCSK225 −35 … +1.

The reference, unless one is picked: the first that has the minute of DCF77
phase, DCF77, MSF, ALS162, RBU, RTZ, PCSK225 (the smallest error first).

## Losses and restarts

Lost IQ (the monotonic clock ahead of the samples by over 0.25 s for 3 s) is
filled with zeros, so the seconds go on; over 60 s the decoders start again.
A new run has a new number: the places of two runs are never compared.

## Kept

`<state>/ionospotter/timesig/YYYY-MM-DD.tsv`, 31 days: unix time of the
minute's middle, run, station, place in the second µs, against the PC µs, whole
seconds, standard error µs, C/N0 dB-Hz, the board's clock ppm, marks. The last
48 h are read back at the start. About 0.7 MB a day.

## Sources

The formats: PTB (DCF77), NPL (MSF), VNIIFTRI's bulletins (RBU, RTZ),
ANFR/LNE (ALS162), GUM's description of e-Czas and Wojciech Kaczmarski SP5WWP's
and SP6HFE's published work on it (PCSK225), Pieter-Tjerk de Boer PA3FWM's
analyses of DCF77's and ALS162's phase. The code is ours. How far each
laboratory's UTC(k) is from UTC (nanoseconds) is in BIPM's Circular T: nothing
that shows here.
