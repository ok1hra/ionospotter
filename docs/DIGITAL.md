# The digital modes — FT8, FT4, WSPR, JTTY, PSK Reporter, the inbox

IonoSpotter decodes the digital modes beside CW and RTTY, from the same IQ,
with no receiver of their own: each dial a band holds goes through one
front end (`digi_rx`, WSPR its own) to the mode's own decoder, run as a
helper program. This file keeps the rules, decisions and numbers of FT8,
FT4, WSPR and JTTY, of PSK Reporter and of the inbox. JS8 is in
[JS8.md](JS8.md), OHF in [OHF.md](OHF.md), what goes on to APRS-IS,
SondeHub and ohfd.org in [IGATE.md](IGATE.md), a band on both antennas in
[PHASING.md](PHASING.md) ("FT8, FT4 and JS8 on both antennas", "WSPR and
JTTY merged"). What a user sees: README "What it does", MANUAL.md "The
decoder palettes", "Messages to the station".

## Rules for every digital mode

- **Not reimplemented.** Each mode runs its reference decoder — WSJT-X's
  for FT8/FT4 (`vendor/wsjtx-ft`), WSPR (`vendor/wsprd`) and JTTY
  (`vendor/wsjtx-jtty`), JS8Call-improved's for JS8 (`vendor/js8call`), a
  C port of open-hf-2800 for OHF (`src/ohf/`). The vendored files are
  byte-identical subsets, warnings silenced in `meson.build`, never
  patched; a fix goes upstream (or to WIFILT, for what came through it)
  and is copied back. Each `VENDOR.md` names the pin and what is ours.
- **A decoder is a helper program**, never code in the big process: nice 10
  (`helper_run.c`; `jtty.c` and `ohf.c` start theirs through `nice -n 10`).
  Where a decoder keeps state across periods it stays running: JS8
  (`--serve`, `SkimHdHelperServer`: jobs on stdin, each answer ends with
  `<DecodeFinished>`), JTTY and OHF (the audio on stdin as it comes).
- **The band × mode matrix decides the bands** (a band's `ft8`, `ft4`,
  `js8`, `wspr`, `jtty`, `ohf` token), the routes where each mode goes,
  and every upload goes under `[feed] call` and the locator's first 4
  characters — `[ft8]` / `[wspr]` `call` and `locator` of before are read
  and left: SPOTS.md "The band × mode matrix", "Where each mode goes".
- **Never the RBN Aggregator's port.** FT8 and FT4 reach the RBN only
  through the Aggregator's FT# tab (RBN.md "FT8 and FT4"); JS8, JTTY, WSPR
  and OHF never go there.
- **Once a call and band in 10 minutes** on the telnet feed and the page
  (`SKIM_FT8_FOLD_S` a band and mode, `SKIM_JS8_FOLD_S`,
  `SKIM_JTTY_FOLD_S`, `SKIM_OHF_FOLD_S`, `WSPR_FOLD_S` in headless_main.c —
  all 600 s); the feed's line is `skim_rbn_feed_spot_digital`'s
  (`FT8  -12 dB  CQ` / `DE`; the CW line stays byte-identical).
  **MANUAL.md "How often a spot goes out" tells the user these timings:
  a change to a `*_FOLD_S`, `RBN_RESPOT_S` (src/engine/pipeline.c) or PSK
  Reporter's `SKIM_PSKR_INTERVAL_S` / `SKIM_PSKR_REPEAT_S` changes that
  table too** (SPOTS.md "Where each mode goes" too).
- **A weak decode of a weak check is held.** JS8 (a 12-bit CRC) and a JTTY
  message of one frame (a call atom under CRC-12) reach the feed and the
  uploads only once the call is confirmed: read again within 30 min, in
  MASTER.SCP, or confirmed on the mode within 90 days
  (`<state>/js8-known.tsv`, `<state>/jtty-known.tsv`). The page shows them
  at once.
- **On a hub's worker** the digital modes decode there; each cycle, period
  or helper line goes up the link (`FT8X`, `WSPRX`, `JS8X`, `JTTYX`,
  `OHFX`) and the hub's dials for that band are `remote`: the hub spots,
  uploads, igates and keeps the inbox, the worker sends nothing out
  (`SKIM_HD_CLUSTER_OFF`: the uploads, `ohf.save`, the igate, ohfd.org and
  the inbox off) — HUB.md "The cluster".
- **A band off is off for its digital modes too**: the thermal guard's
  band, a schedule's window, Closed bands — no IQ pushed, the slot free
  (`bands_in_use()` in headless_main.c). JTTY and OHF have no schedule of
  their own (no `20m.jtty=`; SPOTS.md "Schedules").

## The front end: digi_rx

`src/headless/digi_rx.c` is one dial's 12 kHz USB audio, shared by FT8/FT4
and JS8 (cut into UTC periods, several from one dial: JS8's four submodes)
and by JTTY and OHF (`skim_digi_rx_set_stream`: the audio as it comes,
100 ms at a time). It was lifted out of ft8.c for JS8 with FT8's WAVs
byte-identical to before (JS8.md "Depth").

- A dial is taken when its window (dial + `lo_hz` … `hi_hz`; FT8/JS8
  200–3500 Hz, JTTY and OHF 200–2800) lies within 45 % of the rate around a
  received band's centre — the first receiver that has it, once.
- The chain: shift the window's middle to 0, WDSP's resampler to 12 kHz
  (240 taps: only what folds around ±12 kHz must go), a sharp 12 k → 12 k
  filter (800 taps: nothing below the dial, whose mirror USB would hear),
  back up, the real part = USB audio with the dial at 0 Hz. The arrival
  clock is smoothed as wspr.c's; a capture may start 0.5 s late (zeros).
- **The sharp filter is a partitioned FFT convolution** (2026-12-06, Dan:
  the front ends were ~1.2 cores on hra3, ¾ of it this filter as a direct
  801-tap sum): WDSP's own taps, 10-ms partitions of 120 samples, FFT 240,
  7 partitions — the same sum block for block, no added delay, ~1e-15 off
  the direct sum (gate `digi-rx`). A front end went 1.3 → 0.4 % of a core
  at 96 kHz, 1.5 → 0.6 % at 384 kHz; what is left is the shift and the
  240-tap decimator.
- **The decimator is `src/engine/decim.c`** (2026-12-24) where the rate is a
  whole multiple of 12 kHz: WDSP's taps and sums in its order, several
  outputs at once — the same bits (gate `digi-rx`), a front end at 384 kHz
  0.83 → 0.18 % of a core on hra3. WDSP's own runs at any other rate.
  WSPR's first resampler is the same (0.63 → 0.19 %).
- The stream's AGC is slow (RMS 1500 over ~5 s, `SKIM_DIGI_STREAM_RMS`,
  `_TAU_S`) and exactly invertible from its output: OHFD undoes it
  (OHF.md "OHFD").
- The front ends run on a thread a band (`skim-digi-<band>`), off the
  source's thread, a block more than 2 s behind dropped and counted —
  HPSDR-P1.md.

## FT8 and FT4

`src/headless/ft8.c`, `vendor/wsjtx-ft/` (→ `ionospotter-ft8d`). Why
WSJT-X's classic decoder and not ft8_lib (half the decodes on a busy band),
how `ft8d_main.f90` drives it as `jt9` does, and the OSD in C:
`vendor/wsjtx-ft/VENDOR.md`.

- Every FT8/FT4 dial of WSJT-X's list (`SKIM_FT8_DIALS`, the same list as
  `FT8_DIALS` in app.js) a band holds. **6 m has two FT8 dials**
  (2026-12-27): 50.313 and 50.323, the intercontinental one, both in
  WSJT-X's own list for every region. A receiver takes them at 384 kHz from
  the band's edge, or at a lower rate with its centre near them. So band + mode
  does not name a dial: what must tell two apart uses the frequency (the
  kept WAVs' directory, the name of the RBN's WSJT-X, the run line in
  Settings). The 10-minute fold stays a call once a band and mode, on
  whichever of the two it was heard first.
  Each UTC cycle (15 s / 7.5 s) → a WAV → `ionospotter-ft8d` on a pool of
  `[ft8] threads` (0, the default = a thread a CPU — Dan, 2026-12-04). A
  cycle still waiting when its dial's next one is complete is skipped and
  counted (`ft8_skip`): a busy machine falls one cycle behind at most.
- A spot is every station that sends — the CQ caller, the second call of a
  standard message — at the dial + its audio frequency; never a hashed
  call `<…>`, never an a-priori decode.
- `[ft8]`: `depth` 2 (1–3), `lo_hz` 200, `hi_hz` 3500, `ft8` and `ft4` on.
  Decodes of 15 min for the page (`skim_hd_ft8_decodes_json`,
  `/api/ft8?dial=&since=`), status.json `ft8`.
- `[ft8] bands=` of before named the bands whose dials decode (Dan,
  2026-11-22: one band first, hra2 ran hot).
- The page: FT8 and FT4 parts in the bands' ladder, FT8/FT4 in the heat map
  weighed as WSPR, the DX cluster's SNR floor −30 dB since FT8, the windows
  violet on the waterfall ("FT8 RX"), the FT8 palette (`web/ft8-palette.js`,
  MANUAL.md "The decoder palettes").
- The bench: `ionospotter-ft8-replay FILE.cf32 [--keep DIR]` (`--b B.cf32
  --digital …` a recorded pair, `--wsjtx HOST:PORT` the RBN's FT# tab).
- Gates: `ft8d`, `ft8` (synthetic signals from upstream's `ft8code` /
  `ft4code`), `osd-c`, `osd-c-k77`, `digi-rx`. `ft8d` and `ft8` exist only
  with gfortran.
- Real air (golden, depth 2): a busy 20 m ≈ 41 FT8 decodes a cycle; the
  decoder ≈ 16 % of a core for 20 m FT8 + FT4, the DSP ≈ 3 % a band.
- Not checked on air against WSJT-X itself (`needs-live-check`).

### Where the decoder's time goes (2026-12-05)

Dan: "navrhy na zmeny v workflow dekodovani, pripadne prekladu do C". The
build (`-O3 -funroll-loops` for every Fortran/C++ decoder) and the OSD
ported to C (`osd174_91_c.c`, its output upstream's bit for bit, **never
`-ffast-math` on it**: its sums are upstream's, in order) are in
`vendor/wsjtx-ft/VENDOR.md`. The rest of what was measured on the eight
recorded phase-P0 pairs (3 min each, FT8, messages and the decoder's CPU):

| | depth 1 | depth 2 | depth 3 |
|---|---|---|---|
| the combination | 884 for 12 s | 1110 for 32 s | 1169 for 94 s |
| merged (PHASING.md) | 1022 for 32 s | 1251 for 94 s | 1314 for 277 s |

Merged at depth 2 costs what the combination does at depth 3 and decodes
7 % more. Depth 3 on a band with nothing costs 0.5 s a cycle and stream
(syncmin 1.3 sends noise candidates through the OSD), against 0.05 s at
depth 2.

Tried and **not worth it**:

- the antennas at depth 1 beside the combination at 2 — 1172 messages for
  53 s: −6 % of the messages for −43 % of the CPU; the crowded 80 m pays;
- one decode of the whole cycle in place of jt9's three stages — 55 % of
  the CPU, but −6…−10 % of the messages on a crowded 80 m: depth 2 in three
  stages decodes more than depth 3 in one for the same CPU;
- one decoder process kept over the cycles — −5…−10 % CPU and the hashed
  calls resolved, the same messages otherwise;
- for merged, the combination first and its messages subtracted from each
  antenna's audio before that is decoded (`ft8d_main` with `subtractft8`,
  40/30/80 m) — 95 % of the CPU for 95 % of the messages: the time is not
  in the signals that decode, it is the OSD on the candidates that do not.

Only that routine was ported: gfortran's code is gcc's, the OSD was the
time. What leads the profile now is `gen_ft8wave` (the waveform for the
subtraction).

## WSPR

`src/headless/wspr.c`, `vendor/wsprd/` (→ `ionospotter-wsprd`, C only:
the Fortran OSD is a stub wsprd never calls without `-o` —
`vendor/wsprd/VENDOR.md`).

- Every WSPR-2 dial of WSJT-X's list (`SKIM_WSPR_DIALS`) whose dial +
  1500 ± 150 Hz lies within 45 % of the rate around a received band's
  centre, the first receiver once. At 96 kHz from each band's low edge that
  leaves out 20, 15 and 10 m (README).
- Its own front end: shift, WDSP to 12 kHz, then 375 Hz; a 114-s capture
  from each even UTC minute (the wall clock, the arrival smoothed) → a
  `.c2` file → `ionospotter-wsprd -C 500 -w` (`[wspr] deep` adds `-d`,
  `subtract=false` adds `-s`), on one thread, band after band.
- **The `.c2` stores Q negated** (wsprd's convention). The `wspr` gate
  decodes two synthetic signals at 48 and 192 kHz, so a mirrored spectrum
  fails it.
- Spots 24 h in memory and in `<state>/wspr.tsv`; `/api/wspr` = the
  stations (Statistics, the ladder's WSPR part, the WSPR palette). Each
  decode also goes to the page's spot log (`wspr_spot`: `[filter]`, once a
  call and band in 10 min), so the map and the DX cluster show WSPR as they
  show FT8; the heat map counts the stations, not those spots. On the
  telnet feed `WSPR -21 dB DE` when `[feed] telnet` has WSPR.
- WSPRnet: `[feed] wsprnet` posts each spot as WSJT-X does
  (`function=wspr`); a refused or unreachable server keeps it for the next
  cycle (24 h at most). `[wspr] upload_url` is the gate's stand-in.
- Not measured on air (`needs-live-check`).

## JTTY

WSJT-X 3.3's asynchronous keyboard mode. `src/headless/jtty.c`, the
receiver `vendor/wsjtx-jtty/` at v3.3.0-beta14 70cbf732 — WIFILT's browser
port's pin, so the station and the palette decode alike — and our driver
`vendor/wsjtx-jtty/jttyd_main.c` (→ `ionospotter-jttyd`; what it searches
and its line format: `vendor/wsjtx-jtty/VENDOR.md`).

- Every JTTY dial of WSJT-X's FrequencyList (`SKIM_JTTY_DIALS`) a band
  holds, decoded all the time: digi_rx's stream → a queue → a writer thread
  → the helper's stdin (one process a dial, kept running) → a reader
  thread. An IQ gap is written as that much silence, so the helper's clock
  stays the dial's; a gap over a minute (or a helper that died) starts a
  new one.
- A spot is at the dial + the line's frequency + 47 Hz (the middle of four
  31.25-Hz tones).
- **It searches 200–2800 Hz** (since 2026-12-24, beta14; beta5 only
  1200–1800 Hz, the calling window): a loose channel on 1500 ± 300 Hz and
  nine fixed ones over the whole band. Measured against beta5: the calling
  window the same (at −11/−12/−13 dB 29/25/14 of 30 against 29/26/15;
  known messages in an hour of real band noise 32 of 34 in both); outside
  it 78 of 86 against 1, at −10 dB 27 of 30 on five frequencies against 0;
  no false message in 36 min of white noise and none new in that hour of
  real audio (which held no JTTY); WSJT-X's own sample recording 6 messages
  against 5. 2400 Hz is the weak spot of both.
- **Who sends** (`skim_jtty_sender`; the palette's `senderOf` is the same
  rule, gate `jtty-browser`): `CALL: …` (WSJT-X since beta11 puts it before
  a chat's messages) is that call whatever the text names, a CQ when CQ
  follows it; else `… DE CALL`; else `CQ … CALL` / `CALL CQ`; else `CALL1
  CALL2 …` at the message's start is from CALL2, as in FT8, and a call
  said twice and no other its own. The last form waits, while the message
  grows, for a word after CALL2 that is no `DE`: a spot is not taken back.
  A band, a power, a report or a locator is no call.
- **A call only from a closed word, a one-frame message only once
  confirmed** (2026-12-09, Dan: "zda se mit ech znacek malo"): of hra3's
  last 200 JTTY spots, 124 were one-frame "TU/CQ X CQ" messages, 96 of them
  at −16/−17 dB with calls like P50EKO, ZZ9ZZW, and OK7P, I4K, F8CP were
  cut off a growing message. Since then `skim_jtty_sender` reads only a
  whole word, and a message whose frames span less than one frame (latest
  − start) needs its call confirmed as above; status.json `jtty.held`
  counts those not confirmed.
- Routes: telnet (`JTTY -12 dB CQ|DE`, route bit `SKIM_HD_R_JTTY`), the
  archive, **PSK Reporter as mode `JTTY`** (2026-12-20, Dan: "přidej JTTY
  do pskreporteru" — no ADIF mode yet, but PSK Reporter's map had 16 JTTY
  reports of other receivers in a day): on by default, a config that names
  its modes keeps them; the spot's frequency, the locator the one kept for
  the call (gates `config`, `pskreporter`).
- status.json `jtty`, `/api/jtty?dial=&since=` (15 min).
- Cost: ~8 % of a core a dial on noise (2026-12, with the front end as it
  was then); the decoder alone on real band audio 1.7–2.3 % (beta5 1.5–1.9 %,
  for a fourth of the band).
- **The browser's port** (`web/jtty/`): until its beta14 a message in a
  fixed channel below the last one (a station at 1200–1400 Hz) stopped the
  receiver for good — it handed the next channel no sync surface, threw,
  and tried the same window for ever. Fixed in WIFILT (c5239a9), with a
  faster FFT and upstream's work kept between passes: the same updates to
  the bit, 200–2800 Hz at 8–14 % of a core (22 % on a crowded recording),
  1200–1800 Hz 5–6 %. Against the station's decoder on 120 known
  messages: 111 to 110.
- Gates: `jtty` (upstream's `sjtty` → IQ → spot, at 1500, 620 and 2650 Hz),
  `jtty-browser` (node; seven stations over 260–2650 Hz at once).
- Not measured on air (`needs-live-check`).

## PSK Reporter

`src/headless/pskreporter.c` reports the stations heard as WSJT-X does:
IPFIX over UDP to report.pskreporter.info:4739, by the rules of
pskreporter.info/pskdev.html (the header comment of `pskreporter.h`: one
source port, a datagram every 5 min — never on the clock's minute — or
when full at 1400 B, the templates in the first three datagrams and
hourly, each call once an hour a band and mode, a locator heard from a
call kept for its later reports).

- Which modes go is `[feed] pskreporter`; its CW and RTTY are this
  station's and its workers' spots, never a peer's (SPOTS.md "Where each
  mode goes"). JS8 and a one-frame JTTY call only once confirmed; OHF as
  upstream's own reporter picks (OHF.md "Spots and PSK Reporter").
- `[ft8] pskreporter=host:port` is the gates' stand-in (a datagram a
  second).
- While it uploads, Status links the station's own PSK Reporter map
  beside the WSPR link: status.json `pskreporter` (call + the 4-character
  square), app.js builds `pskmap#preset` with `callsign`, `azcenter` and
  `mapCenter` 27.44° south and 20.1° east of the square (as Dan's JO60
  link) — in the links' colour, not red (2026-12-02).

## The inbox

Dan, 2026-12-24: "na js8 a ohf sledovat adresáty zpráv, a pokud bude
odpovídat uložené značce (defaultně předvyplněná station call) uloží se do
inboxu a lokálně nebo po zalogování managerem se zobrazí v hlavičce výrazné
upozornění". What a user sees: MANUAL.md "Messages to the station", README
"What it does"; who may read it: WEB-SECURITY.md (`/api/inbox`).

- `src/headless/inbox.c` keeps; `js8_inbox.c` puts JS8 messages together;
  OHF's come from ohf.c's text callback. `[inbox] enabled` (on), `calls`
  (blank = `[feed] call`'s base; calls — and `@GROUP`s, `#NAME`s as
  before), `groups` (2026-12-24, Dan: "přidej do inbox hlídání skupin,
  oddělených mezerou … například @EMCOMM": `@GROUP`s and `#NAME`s only,
  watched beside the calls, so a group never takes the station's own call
  out — headless_main.c joins the two, each once). Both separated by
  spaces or commas, 16 in all (a blank `calls` counts as one), each
  checked by `skim_hd_inbox_call_ok`, inline in inbox.h because config.c
  is in many gates.
- **A call matches by its base**: any -SSID gone, the longest /-part —
  OK1ABC = OK1ABC/P = OL/OK1ABC = OK1ABC-7 (WIFILT's js8-inbox.js
  `sameStation`); a group or broadcast name only itself
  (`skim_hd_inbox_call_match`).
- **JS8** (js8.c's `inbox_frame` beside `aprs_frame`, after WIFILT's
  js8-inbox.js and js8-relay.js): a directed or compound-directed message
  put together from its frames — a channel = dial + submode + offset
  ±5 Hz, 4 quiet periods close it; a frame missing = "…" and the message
  marked partial; a wrong checksum16 and a deep, unconfirmed sender marked
  — never dropped for being imperfect, unlike the igate's; a header decoded
  again (merged streams) within 2 periods of a message's end opens no new
  one (`Done`). Kept: one for the call, `>` relayed for it (its hop in
  the text), `MSG TO:` left with another station for it (via = that one);
  a HEARTBEAT's SNR answer is not. Vectors: `tests/js8/make-inbox-vectors.js`
  from WIFILT's js8-protocol.js.
- **OHF**: every T and X line of the helper (source, destination, kind,
  text, the saved file's path; `link` = a chat's pieces merged within
  300 s; `whole`), the hub's injected lines too.
- `<state>/ionospotter/inbox.tsv` (0600): the newest 1000, the same text
  from the same sender once in 30 min, the last id in its header — an id is
  never given twice.
- status.json `inbox` {calls, n, last, last_t, last_from, last_mode} for
  the LAN and the manager, null from outside; `GET /api/inbox` and
  `POST /api/inbox` (delete=, clear=1) as WEB-SECURITY.md says.
- **Read is per browser**: localStorage `skinbox` holds the highest id
  shown; a viewer never POSTs anything. The header's `#inbox-note` sits in
  `.title` so a phone sees it; its dialog `#inbox`. Settings → Station →
  Inbox shows the station's call while the field is blank and saves blank
  while it is that (`inboxPrefill`).
- Off on a worker (`SKIM_HD_CLUSTER_OFF`): the hub's decoders get its
  frames and keep the messages.
- Gates `inbox`, `ohf-product`, `headless-mock`.
