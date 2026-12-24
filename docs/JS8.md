# JS8 — decisions, numbers, rejected paths

`[js8]` decodes JS8 (JS8Call) beside CW/RTTY/FT8/WSPR. Dan's brief
(2026-11-24): put it in every statistic and bar like the other modes,
and design it for **deep detection below the noise on chosen bands,
without compromise**. Code: `src/headless/js8.c`, `js8_unpack.c`,
`js8_aprs.c`, `js8_inbox.c`, `digi_rx.c`, `vendor/js8call/`,
`web/js8-palette.js`, `web/js8/`. The rules every digital mode shares (the
helper programs, the 10-minute fold, uploads under `[feed] call`, a hub's
worker): [DIGITAL.md](DIGITAL.md) "Rules for every digital mode".

## The decoder: JS8Call-improved, through WIFILT's shim

- **Chosen:** the decoder core of JS8Call-improved (`JS8_Mode/JS8.cpp`,
  C++20). It is the maintained JS8Call, and its decoder is the most
  sensitive one: soft combining of repeated frames, LDPC feedback and
  rescue passes, SIC, frequency/timing tracking, whitening. It is built
  without Qt as WIFILT (ok1hra/wifilt) builds it natively and as WASM
  (`prototype/js8-core-prototype/decoder_shim`): the same pinned upstream
  subset (JS8.cpp sha256 `b72787f6…86bf1`), the same cut. Both projects
  read the same frames from the same air.
- **Rejected: js8call 2.x's Fortran** (`lib/js8/*.f90`, the old WSJT-X 1.9
  FT8 code, depth up to 4 with OSD). OSD over JS8's 12-bit CRC makes false
  frames — the reason JS8Call-improved left OSD out ("depth fixed at 2") —
  and a skimmer must not spot them. It would have fitted the gfortran
  toolchain, but its sensitivity is below the improved decoder's.
- **Rejected: decoding in the browser** (WIFILT's WASM decoder on the
  waterfall's audio, as the RTTY palette decodes). The waterfall audio is
  8 kHz µ-law with an AGC, only while a palette is open, only the band the
  audio carries; the server decodes the full IQ of every dial all the time.
  The browser gets raw frames and only reads them (WIFILT's
  js8-protocol.js + the JSC dictionary): no 0.9 MB WASM for visitors.

## Depth

- **Every submode, every period:** normal (15 s, 6.25 Hz tones), fast
  (10 s), turbo (6 s) and slow (30 s, 3.125 Hz — JS8Call's −28 dB). A
  skimmer cannot know which one a station uses; slow is the deepest and
  is decoded too. Ultra (4 s) is disabled in JS8Call itself — left out.
- **One front end a dial** (`digi_rx.c`): the shift, WDSP to 12 kHz, the
  sharp window filter, USB audio, cut into each submode's UTC periods.
  FT8 uses the same code with one period; its WAVs are byte-identical to
  before (`ionospotter-ft8-replay --decoder /bin/true --keep` on golden 20 m).
- **The window:** 200–3500 Hz above the dial (as FT8's).
- **One decoder process a dial kept running** (`serve=true`): upstream's
  `DecodeMode` keeps its soft combiner between calls, so a repeated frame
  (a heartbeat every period) is combined across periods. It is also ten
  times cheaper than one run a period (the FFTW plans and tables are built
  once): golden g20m-day, 600 s, all four submodes — 14.4 s CPU kept
  running, 144 s once a period, the same 9 frames.
- **Not done (yet):** patching upstream's thresholds (ASYNCMIN, candidate
  counts) or an a-priori pass on known calls. Both change JS8.cpp, which
  stays byte-identical; to be measured on recordings with weak JS8 before.

## Deep frames and the feed

JS8 carries a 12-bit CRC only. The decoder reports quality = 1 − hard
errors/60 (bpdecode's mismatches against the codeword it found, of 174).

- `clean` (default **0.80** = up to 12 hard errors): from it a frame is
  clean and its sender goes to the feed at once.
- Under it the frame is **deep**: the call is on the page (spot log, DX
  cluster, map, stats, palette — faded with "?") at once, on the telnet
  feed and PSK Reporter only once **confirmed**: a second decode of the
  call in another period within 30 min, MASTER.SCP, or `js8-known.tsv`
  (calls confirmed on JS8 in the last 90 days, kept in the state dir).
- Golden 40 m night: deep frames at −19…−22 dB (SNR as the decoder
  reports it, in 2500 Hz) with quality 0.68–0.78 — M9RIP, KN4AM, VO1PAT:
  real calls, held for the page until a second decode or the SCP.
- A directed frame to `@APRSIS` (2026-12-23, the igate; `js8_aprs.c`,
  WIFILT's js8-aprs-gate.js rules) counts only from a sender clean or
  confirmed as above; its GRID or CMD goes to APRS-IS once every frame of
  the message came on the same dial, submode and ±5 Hz (IGATE.md "JS8's
  @APRSIS").
- A message for the station's call (`[inbox]`, `js8_inbox.c`) is kept
  however it came — cut, a wrong checksum, a deep sender not confirmed —
  and marked so (DIGITAL.md "The inbox").

## The helper, its frames and the keys

- The dials: JS8Call's list (`SKIM_JS8_DIALS` in js8.h; Settings shows
  app.js's `JS8_DIALS`), every one a received band holds — the matrix's
  `js8`, or `[js8] bands=` of before as `[ft8]`'s.
- `ionospotter-js8d --serve` (`vendor/js8call/js8d_main.cpp`, its line
  format in its head; `SkimHdHelperServer` in helper_run.c): a job a line
  on stdin ("SUBMODE LO HI FILE.wav"), every answer — an error too — ends
  with `<DecodeFinished>`, so the caller never waits for one that will not
  come. A decode is a raw frame: 12 characters of JS8's alphabet72 (72
  bits), its 3 transmission bits (1 first, 2 last, 4 fast data) and the
  quality.
- `js8_unpack.c` reads the sender as JS8Call's Varicode does: a heartbeat
  or CQ, a compound sender, a directed frame's from, a compound-directed
  frame through the compound frame before it; data frames are only marked
  (the browser reads their text, `web/js8/js8-protocol.js`). The `js8` gate
  checks it against that module's output.
- `[js8]`: `clean` 0.80 (0.50–1.00), `serve` on, `lo_hz` 200, `hi_hz` 3500,
  `threads` 0 (= a thread a CPU — Dan, 2026-12-04), `submodes` (normal,
  fast, turbo, slow; all by default).
- The feed line `JS8  -18 dB  CQ|DE`; PSK Reporter (the routes' `[feed]
  pskreporter`) under `[feed] call` and the 4-character locator, as every
  upload. status.json `js8`, `/api/js8?dial=&since=` (raw frames, 15 min),
  Statistics' mode 3 (the digital chart: FT8 up, JS8 down).
- On a hub's worker JS8 decodes there and each period goes up as a `JS8X`
  line; the hub spots, uploads and gates it (HUB.md "The cluster").
- The bench: `ionospotter-js8-replay FILE.cf32` (a pair: "On both
  antennas" below). Gates `js8` (built only with C++20 and Boost's
  headers), `js8-aprs`, `inbox`.

## Measured (golden recordings, 96 kHz, 600 s each, all four submodes)

| recording | frames | senders spotted | decoder CPU | DSP |
|---|---|---|---|---|
| g20m-day | 9 | 2 | 14.4 s | 10.6 s |
| g40m-night | 12 | 7 | 13.7 s | 10.2 s |
| g30m-day | 1 | 1 | 12.3 s | 10.5 s |

≈ 2.3 % of a core a band for the decoder, ≈ 1.8 % for the front end
(hra2, Intel, one thread each). Slow (submode 4) was in use on 40 m
(M0IQF). Synthetic CPFSK through ionospotter-js8d alone (normal, two
heartbeats, white noise, SNR in 2500 Hz by the signal's power): 10/10 at
−16 dB, 8/10 at −18, 7/10 at −19; the decoder's own SNR reads ~7 dB
lower than that definition.

## On both antennas

A band on both antennas with `[phase] digital = merged` decodes JS8 on the
combination, on antenna A and on antenna B and keeps every frame once
(docs/PHASING.md, "JS8, merged"): three front ends and three kept-running
decoders a dial, so three times the figures above — measured 4.7 → 14.1 s
of decoder CPU on a 180 s pair. A deep frame that another stream read clean
is clean; the same deep frame on several streams of one period is still one
decode of the call. `/api/js8` frames then carry `"src"` (who decoded it,
of `s`, `a`, `b`), status.json `js8.rx[].div` the counts. The recorded
pairs hold one JS8 frame, so what merging gives JS8 is counted on the
running station (Statistics → Phasing), not known from a bench.
`ionospotter-js8-replay A.cf32 --b B.cf32 [--digital merged]` runs a
recorded pair the product's way.

## The palette

`web/js8-palette.js` polls `/api/js8?dial=&since=` (the last 90 s again
each time: a slow period's frames come after a faster one's of a later
start) and feeds WIFILT's `Js8Protocol.ActivityStore`, which puts frames
back into messages (first/last flags, compound pairs, gaps, the directed
checksum) and unpacks Huffman and JSC text with `js8-jsc.bin` (JSC3,
262 144 words, 1.9 MB, fetched when the palette first opens). On golden
20 m: "F4LPU: DJ3EI INFO YAESY FT-891 (30W)- MFC-750 - JN15QS".

## Still open

- A live check on air (`needs-live-check`): frames, deep frames held and
  confirmed, CPU and temperature on the live station.
- A bench against JS8Call itself on the same audio (not installed here):
  replay `--keep` WAVs into JS8Call-improved through a PulseAudio null
  sink, compare frame by frame.
