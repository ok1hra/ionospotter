# The waterfall and the decoder palettes over it

The page's Waterfall tab: one band live — a spectrum, a waterfall of the
receiver's IQ, sound in the browser — and the palettes that float over it,
three of which decode the sound in the browser itself (CW, RTTY with its
four-decoder merge, JTTY). This file is the server's side
(`src/headless/waterfall.c`, `waterfall.h`, WebSocket `/ws/waterfall`), the
page's (`web/waterfall.js`) and each of those palettes: what they are built
of, the rules that hold, the numbers behind the choices. The user's view is
MANUAL.md "Waterfall". Elsewhere: the sound's jitter buffer — NETEQ.md; a
phased band's monitor Σ | A | B and the phasing panel — PHASING.md "The
waterfall"; who may watch from outside (the seats) — WEB-SECURITY.md;
DeepRTTY in the palette — DEEPRTTY.md "In the RTTY palette"; the palettes
docked in Fast RX — FASTRX.md "The page's shape"; the JS8 palette — JS8.md
"The palette"; the OHF palette — OHF.md.

## Rules

- **Nothing is computed for a band nobody watches.** The source thread's
  push checks one counter and returns.
- **A listener never holds up the IQ.** Each listener's demodulator runs on
  its band's audio thread, never on the IQ source's; a listener can delay
  its own sound, never the decoding.
- **No fixed cap on viewers or listeners** (Dan, 2026-12-09: "strop nemá
  být v kódu pevný, ale vycházet z měření"). A listener more comes while
  the measured load leaves room; how many watch from outside is the seats.
- **The palettes hear the samples as they came**, never NetEq's stretched
  sound (NETEQ.md "Decisions").
- **One audio palette at a time** — CW, RTTY, JTTY HERE, OHF HERE: each
  needs the sound its own way.
- **An RTTY frequency is its MARK**, the pair's centre + 85 Hz, everywhere
  a station is reported; the decoders stay on the centre ("The RTTY
  palette" below).
- **WIFILT's files are copied unchanged** (`web/rtty/`, `web/jtty/`,
  `web/js8/`, each with its `VENDOR.md`): a fix goes to ok1hra/wifilt first
  and is copied back with a new pin. IonoTTY's decoders (`web/ionotty/`)
  the same way, to IonoTTY first, and CWformer with ONNX Runtime Web
  (`web/cwformer/`, to parsimo2010/CWformer first). What is IonoSpotter's
  own — the audio source, the tuning, the settings, the merge, the CW
  palette's rows — lives outside those directories.
- **The JavaScript ports are checked against their originals** by gates
  ("Gates" at the end): a change to one of them keeps its gate green.

## The server's side

`rx_iq_cb` (headless_main.c) hands every band's IQ to
`skim_hd_waterfall_push` — or, for a phased band, `skim_hd_waterfall_push3`
with the combination and each antenna (PHASING.md "The waterfall") — and it
returns at once while nobody watches. A band outside its schedule still
feeds a viewer (the push comes before the schedule's return), and a watched
band is "in use" for the board (`bands_in_use`: its SKRS slot stays on).

A watched band is windowed (4-term Blackman-Harris) and transformed in FFTs
of `SKIM_WF_FFT` = 8192 bins, twice that above 100 kHz (192 and 384 kHz;
11.7 Hz a bin at 192 kHz; `skim_hd_wf_fft_size`), half overlapping, the
power of the last 32 frames (~1.4 s) kept in a ring. Each viewer asks for
its own window (`band=&lo=&hi=&w=&rate=`, rows a second, `src=` for a phased
band); each of its rows is the mean of the frames since its last one, a byte
a pixel — the strongest bin under it, 0.5 dB a step from −160 dBFS, 2048
pixels at most. Every row is acknowledged (`a=SEQ`); a row goes out only
while fewer than max(4, 2 s of rows) wait unacknowledged, so a slow link
gets fewer, longer-averaged rows instead of a growing queue. While watched
the band also keeps a full-resolution row every 0.2 s for 4 minutes;
`hist=ROWS` with a new window answers the picture so far at that window, so
a zoom or a move is drawn sharp, never stretched (the page asks it on every
reframe, and back from another tab). The wire — hello, rows (version 1),
history (3), audio (4), stereo I/Q (5) — is written out in `waterfall.h`.

`p=N` is answered `{"type":"pong","p":N}` at once. The page pings every
2 s and smooths the round trip; the bar shows kB/s · the round trip ·
while listening the sound's delay = half the round trip + what the player
holds (NetEq or the I/Q player) — the sound card's own buffer left out
(Dan, 2026-12-02; Fast RX adds it, FASTRX.md "The delay seen on the page").

## The fast top

Quisk's `waterfall_scroll_mode` (2026-11-28 at Dan's request; Quisk is
credited in README): the newest row drawn K pixels tall, the next K − 1 …
down to one pixel, so a new signal shows at once and slows to the normal
speed going down. Quisk's K is 8; here the ramp is as deep as the spectrum
over it (`SPEC_H` 110 px → K = 14). Off by default since 2026-11-30 (Dan;
`skwf` v3 turned a kept one off once), "fast top" in the bar's ⚙, per
browser. While it is on the page asks M = min(4, 20 / speed) rows for each
row of the picture (`fineM`, `askRate` — the link carries M × more), draws
the ramp from those fine rows (`fine.cv`, the newest ~3.5 px, not 14 px
blocks) and builds the picture's row from their mean power (`coarseRow`).
Only the view changes (`compose()`): the picture `cv` stays a row a pixel at
the speed, so the palettes' lines and stamps, the history and a zoom work
on it as before.

## The sound

`audio=1&af=&bw=&mode=&pitch=` starts the viewer's own demodulator: the
band shifted, WDSP's resampler to 8 kHz, a second one at 8 kHz as the
narrow filter, a BFO, an AGC, G.711 µ-law — a packet every 20 ms
(`SKIM_WF_AUDIO_TICK_MS`) with a u32 timestamp, one count for the viewer
across retunings (NETEQ.md "Packet v4"). The modes (Dan, 2026-12-02; the
passband list in the bar):

- **CW** 50–500 Hz (default 250) at a pitch, 300–1200 Hz. The pitch's
  default is 500 since 2026-12-22 (Dan; 600 before): `skwf` v4 drops a kept
  600 once, as the old default saved with the rest, almost never a choice.
  The CW palette hears it at that pitch too (2026-12-27, Dan: opened from a
  spot it went to 600; `Wf.cwPitch`): its strip is the pitch ± 400 Hz, its
  tone search stands on the pitch, its passband is never wider than twice
  the pitch (under 0 Hz it would fold back). Both its decoders read at every
  pitch of the list (gate `cwformer-web`: 300, 500, 600, 1200 Hz). The RTTY
  palette always hears the pair around 600 Hz, and so does Fast RX's CW.
- **SSB** 2.4 / 2.7 kHz (auto: LSB under 10 MHz, USB over it), **USB**,
  **LSB**: the tuned frequency is the dial, as on a radio; the passband
  starts 300 Hz off it (`SKIM_WF_SSB_LOW`).
- **Stereo I/Q** 3 / 6 kHz around the tuned frequency (`mode=iq`, version-5
  packets, int16 I and Q, 32 kB/s), played past NetEq by
  `web/neteq/iqplayer.js` (NETEQ.md "Stereo I/Q goes past NetEq").

**The S-meter**: every audio packet ends with an f32 — the passband's
loudest 10 ms in dBFS, before the AGC. The page draws it as an ICOM
transceiver does: dBm = dBFS + status.json `fs_dbm` (the board's full
scale, or `[rp] fs_dbm`; +10 where it is absent — BOARDS.md "Levels"),
S9 = −73 dBm, 6 dB an S-unit. Fast RX uses the same meter (FASTRX.md).

**REC** writes what is heard as an 8 kHz WAV in the browser (an hour at
most); lost packets up to 2 s become silence where their timestamps say.

## The listeners

Each band × source has an audio thread (`SkimWfAudioThread`,
`skim-wf-au<N>`) while it has listeners. The source's thread only copies
the block into its queue (~30 µs a push); the thread feeds every listener,
drops a block older than `SKIM_WF_AUDIO_LATE_S` (2 s — the page's NetEq
conceals the gap; counted) and measures its load: the time it takes over
the blocks' IQ time, averaged over ~2 s. Until 2026-12-09 the demodulators
ran on the source's thread under the band's lock, each one more held up the
receive path, so 4 at most.

A new listener comes only while `skim_wf_audio_room` says so: its band's
thread — max(measured, n × the estimate) + one more listener's estimate —
stays ≤ `SKIM_WF_AUDIO_BUDGET` (0.5 of a core), and all audio threads
together ≤ max(1, CPUs / 4). A listener's estimate there is the band's
measured load / its listeners once settled, else `cost_hz` × the band's
rate — cores per Hz of IQ, learnt across bands from every settled thread,
a prior of 2 % of a core at 96 kHz until then. One already listening is
never turned away: a retune, another source (Σ | A | B) or another mode
restarts its demodulator without the test. A refusal is logged and sent as
`{"type":"audio","error":"too many listeners for this spotter's CPU — try
again later"}`. The 8 waterfall viewers of before went the same day: how
many watch from outside is the seats ([access], WEB-SECURITY.md).

status.json: `waterfall_viewers`, `waterfall_listeners`,
`waterfall_audio_cpu` (the threads' load in cores — a machine reading, cut
from the public status) and `waterfall_audio_dropped` (blocks dropped late
since the start). `SKIM_WF_AUDIO_SLOW_US` makes every listener cost that
many µs a block — the gate's costly listener.

## What the picture marks

- **The calls** spotted on the band, over the spectrum at their frequency,
  upright, a call once at its newest spot, fading with age; the tip at the
  mouse lists the calls near the cursor of the last 15 min.
- **The digital windows**, from status.json's decoders: FT8/FT4 violet
  (`ft8.dials[]` lo–hi), JS8 gold, WSPR dark red (`wspr.dials[].lo_hz /
  hi_hz`: dial + 1500 ± 150 Hz, the passband wsprd decodes, over the
  waterfall and the spectrum), JTTY teal (dial + 1200 … 1800 Hz, the
  calling window; it is decoded over 200 … 2800 Hz, a width that would lie
  over JS8's and FT8's windows), OHF yellow-green; each labelled "… RX", a dial its
  palette opens on but the station does not decode "· not decoded"
  (`idleDials`).
- **The long-wave time signals** (2026-12-31, Dan: "v LF waterfall maji byt
  oznacene time signaly svou callsign"; `timeHere`): RTZ, MSF (or
  WWVB, the nearer: status.json `time_near`), RBU, DCF77, ALS162 and PCSK225, each ± 500 Hz with its call, on any band whose picture
  has them, decoded or not. The call stands level beside the band's edge, or
  upright as the others where the next one is under 34 px away (a phone).
- **A strip in place of the calls** (2026-12-07, Dan: side by side they
  ran over half the band): a digital window whose calls do not fit its
  width (11 px a call) is drawn as a strip as wide as the window with
  their count on it (`callGroups`). Its tip (`stripTip`, `lastRun`, 5 s
  cached) is the decoder's last run: FT8/FT4 and WSPR from `/api/ft8` /
  `/api/wspr`'s newest cycle, the strongest first; JS8, JTTY and OHF the
  strip's own calls, the newest first.
- **The time down both edges** (2026-12-25, Dan: "časové značky po 15
  sekundách podobným písmem jako je kmitočet … tmavou vnější linku kvůli
  pozadí"; `drawTimes` in waterfall.js): a tick and the rows' UTC time
  (IonoSpotter's own stamps, `rowTimes`) every 15 s at the left and the
  right edge, in the frequency scale's letters (11 px RC, `#9fb0c4`, the
  full minute brighter) with a 3-px dark edge round them, so they read over
  a bright signal too. A canvas of its own over the picture (`#wf-time`, no
  pointer events) at the screen's resolution, drawn anew by every
  `compose()` — it follows the fast top's ramp (`rampY`). Rows that come
  slower take a longer step (30 s, 1 min …: the median row step, marks at
  least `TIME_GAP` 14 px apart — 15 s still at 1 row a second); no mark
  across a gap in the rows (a pause, the band back), where a time would lie.

## Listening from another tab

While the sound plays and the page shows another tab, a palette floats over
it (2026-12-05, Dan; `#wf-away`): the spot heard (the band's spots of
15 min within the passband, the nearest call), a live cut-out of the
waterfall ±1 kHz around the frequency heard with the passband's edges
(first filled from the picture's newest rows, `miniSeed`) and under it the
open decoder's last lines — each palette's `tail()`: CW's and RTTY's text,
FT8's and JS8's newest messages. Meanwhile the socket asks for that 2-kHz
window only; back on the tab `hist` redraws the full picture. Dragged by
its head, pulled wider; localStorage `skaway` keeps its x and its bottom
edge's distance, so a decoder opened or closed makes it grow up from where
it stands. Muted while away, the waterfall stops as away does (30 s).

## The palettes and the sound

`apal()` (the CW or the RTTY palette), `jp()` (JTTY decoding HERE) and
`op()` (OHF decoding HERE) in waterfall.js, `tp()` (TIME's station, which
decodes no sound): one at a time — `openAudioPal`
closes the other audio palette and JTTY and OHF, `jttyListen` /
`ohfListen` close CW and RTTY. While one is open the sound takes its
passband (the CW palette's bandwidth; the RTTY palette's; JTTY USB
2.7 kHz on its dial; OHF USB 3 kHz 200 Hz under its dial), the passband
list is locked to it, and every packet goes to it unstretched (`onAudio`).
With CW or RTTY open, a spot heard puts the view in the waterfall's left
half (`leftHalf`): the palette covers the right. FT8, JS8 and WSPR's
palettes show the station's own decodes of their dial and stand beside the
sound (MANUAL.md "The decoder palettes"); Fast RX docks CW, RTTY, JTTY
and OHF with a `Wf` stand-in and its own audio (FASTRX.md "The page's
shape").

The bar's digital buttons (RTTY, FT8, JS8, WSPR, JTTY, OHF) are always
there (Dan, 2026-11-30): a dial the station does not decode opens with the
view on its window and "· not decoded" (`idleDials`, the dial lists from
app.js). A list palette's dial — FT8, JS8, WSPR, JTTY, OHF — puts its window
in the waterfall's left half and the palette in the right
(`ft8Focus(d, true)`, `rightHalf`). The FT8 and JS8 palettes are as narrow
as their longest message on one line (`palNeed`: up to 40 characters for
FT8, 44 for JS8 — a longer one wraps), only wider while open, and not once
resized by hand (Dan, 2026-12-05). The WSPR palette (`web/wspr-palette.js`)
lists `/api/wspr?dial=&since=` over 3 h, as WSJT-X does.

**TIME** (`web/time-palette.js`, TIMESIGNALS.md "The palette TIME") is one of
the digital palettes too: its dials are the carriers ± 1 kHz, its button is
there only while a band received holds one of them (`Wf.bandsAt`). It tunes the
sound to the station's carrier and leaves it muted; the speaker in its head
(`.fp-snd`, `Wf.timeListen`) is the bar's own (Dan, 2027-01-01: "defaultne
vypnuty, ale ma jit zapnout"). While the carrier is what is tuned (`tp()`) the
passband is the station's (`SOUND`: CW 250 Hz, DCF77's phase 500, PCSK225 USB
2.7 kHz for the programme) and the list is locked; a click elsewhere in the
waterfall gives it back. A sound that was on before the palette opened stays
when it closes, unless its speaker took it over. It takes the height down to the window's edge, and for the first 9 s
goes with the picture (the page's own picture rolls up over it), unless it
was moved.

**NCDXF** (`web/ncdxf-palette.js`, NCDXF.md "The palette") is TIME's sister: a
palette of a fixed frequency with a speaker and no decoder in the browser. Its
dials are the five beacon frequencies ± 500 Hz, its button is there while a
band holds one. What the two have in common goes through `spal()` (the one
open), `tp()` (its frequency is what is tuned) and their `title`, `away` and
`sound()`. A frequency measured is marked on every waterfall that has it
(`ncdxfHere`, ± 100 Hz).

### The extractor's calls in the palettes

`web/spotcalls.js` (`SkCalls`; 0.14.0, 2026-12-08, Dan: "dekodéry CW, RTTY
a JTTY mají zobrazovat značku, kterou vyhodnotil extraktor, jinou barvou"):
the calls of `/api/spots?minutes=30`, a set a mode, fetched every 10 s
only while a palette asks (`want`) and the page is not hidden, never
otherwise; `has(word, mode)` matches the word whole or its longest part
around a / (OK1ABC/P, DL/OK1ABC), only a word of 3+ characters with a digit
and a letter. A word that is a spotted call of the palette's mode gets
`.sk-call` (the DX cluster's call colour, bold):

- CW: in cw-palette.js as a word ends (`wordEnd`) and again when the spots
  come after the words (`remark`, over the last lines);
- RTTY: on the call's box in Σ (`rt-call sk-call`, rtty-tape.js — the
  merge's `known` too, "The merge" below);
- JTTY: a class on WIFILT's `.jtty-tok` spans (`markCalls`) — the vendored
  files untouched; on HERE's and STATION's text alike;
- OHF: the sender's call (OHF.md).

A CQ in the CW palette — not one of a CQ CQ run — opens a line of its own
(the space before it becomes the line break). RTTY's tape is time-aligned:
no forced line there.

## The CW palette

`web/cw-palette.js` (`CwPal`; 2026-12-02, Dan: "a CW decoder palette in the
waterfall, ideally the original DeepCW for the web"): CW in the bar, or a
click on a CW spot (⚙ "opens on a CW spot"), decodes the frequency heard in
the browser with two decoders, a column each (2026-12-24, Dan: "implementuj
novy cw dekoder … do webove paletky vedle deepcw, vytvor dva bloky jako je
to v rtty paletce"): **D** DeepCW and **F** CWformer. Over each
column its letter, name and how fast this browser runs it; ⚙ switches
each off on its own (one always stays on), and with one alone the palette
is the single column it was. Credits: README and About (deepcw-engine,
web-deep-cw-decoder, the kernel after Vojta OK1IAK's SDRIAK; CWformer by
Harris Butler, ONNX Runtime Web by Microsoft).

### DeepCW

e04's DeepCW v2 narrow network — CW v4's own weights
(`weights/deepcw-v4-narrow.bin`, served as `cw/deepcw-v4-narrow.bin`, an
alias in `web/web.gresource.xml`), the engine's C kernel ported to plain
JavaScript (`web/cw/deepcw-net.js`: no ONNX Runtime, no wasm, no library;
float32 storage, double arithmetic between stores) in a Web Worker
(`web/cw/deepcw-worker.js`). The front end is e04 web-deep-cw-decoder's at
8 kHz: 640-sample (80 ms) Hann windows every 120 samples (15 ms), 12.5 Hz
bins, the tone's bin ± 1 the network's input.

- **The window**: the last 8 s every second, or twice the last run's time
  on a slow machine. What lies 2 s or more before the window's end is
  written for good (its context on both sides; the cut never goes through
  a character), the rest shows grey until the next window decides it.
  Its head says how long a window took.
- **The tone**: the loudest keyed bin (its 90th percentile over 3 s)
  within 100 Hz of the pitch and inside the passband; a new one only 3 dB
  louder. AUTOTUNE moves the frequency heard once after each tuning (the
  bin steady over two windows, ≥ 10 dB), or by the pill (≥ 6 dB). The
  tone and the key's threshold are DeepCW's even while it is off: the
  rows (below) and AUTOTUNE need them.
- **The text**: a character goes into the row of its time; key-up 2.5 s
  or longer inside one row (this window's threshold saw a pause the row's
  start did not) = a new line in its cell; 0.75 s (longer than a 5-WPM
  letter gap) = a space where the network gave none (it has no right
  context for the word space at a transmission's end). A character under
  p 0.8 is dimmer.
- **The passband** is 250 Hz by default (Dan, 2026-12-05: "why 500 Hz?" —
  500 let the neighbours into the sound); the network reads 37.5 Hz of it.
- **The noise** — the strip's floor and AUTOTUNE's SNR — is the median of
  the bins inside the audio's passband (`passBins` / `passMedian`,
  2026-12-05). Over the whole 200–1000 Hz strip it was the filter's
  stopband once the passband became 250 Hz: a band without a station was
  drawn white and read 44 dB of "SNR" on noise.
- Its settings and where it stands are per browser (localStorage `skcw`).

### CWformer

Harris Butler's (parsimo2010) CWformer field v5 (MIT, release v0.5.0):
a streaming Conformer, 12 blocks of d = 256 and 4 heads, ~20 M
parameters (int8 weights), trained on wideband 8 kHz audio: it reads the
palette's whole passband, not one bin. Its web receiver is copied
unchanged into `web/cwformer/` — `int8.onnx` (34 MB), `initial.bin` (its
start state), `receiver.json`, `receiver.mjs` — with ONNX Runtime Web
1.31.1 (`vendor/`: `ort.wasm.min.mjs`, `ort-wasm-simd-threaded.mjs` and
`.wasm`, byte for byte npm's `onnxruntime-web@1.31.1`), pinned by sha256
in `web/cwformer/VENDOR.md`. Ours is the worker `web/cw/cwformer-worker.js`
(an ES module worker; its `PIN` holds the same hashes) and the palette.

- **The one library of the page** (2026-12-24, Dan's choice over a
  port). A plain-JavaScript port as DeepCW's was measured
  first and given up: the model needs ~2.3 GFLOP/s in real time, the
  fastest plain-JavaScript matrix product here did 3.7 — no room. ONNX
  Runtime Web runs it on WebAssembly with SIMD, one thread
  (`numThreads = 1`: the page is not cross-origin isolated, so there is no
  SharedArrayBuffer). The page's CSP has `'wasm-unsafe-eval'` for it
  (WEB-SECURITY.md).
- **The stream**: a step takes 1392 samples and moves on by 960 (120 ms),
  six CTC frames, greedy over 65 tokens (letters, figures, prosigns such
  as `<AR>`); its attention keeps 250 frames. A character comes about
  0.2 s after its last element (gate: median 0.22 s, 0.14–0.29), and is
  placed at the block's end − 0.2 s on the rows' clock. Under 0.7 —
  upstream's "low confidence" — it is dimmer, under 0.4 dimmer still. It
  hears the word space itself (no space from the key's silence).
- **Its speed** (its head: seconds of compute a second of sound): on
  hra3's Ryzen 9 9955HX native ONNX Runtime took 9.2 ms a step (0.08),
  ONNX Runtime Web in node 20 ~27 ms (0.24), headless Chromium 0.21–0.36
  beside the live service. **Behind**: 25 blocks (3 s) waiting = its
  backlog is dropped (the worker skips blocks of an older stream by its
  generation), it starts again and says "fell behind"; three times in
  2 min = stopped, "too slow in this browser", until it is switched on
  again in ⚙.
- **A tuning** ends its stream (the old one flushed, its last characters
  written) and starts a new one from the start state.
- **On only for the LAN** (2026-12-24, Dan's choice): ⚙'s
  `cwformer` unset = on when status.json's `viewer` is `lan` or
  `manager`, off from outside and while the page does not know yet (a
  page from outside should not cost the station's upload 50 MB unasked).
  ⚙ says the size ("about 50 MB the first time"); a visitor who switches
  it on keeps that choice.
- **Fetched once**: the worker asks for the big files as
  `…?v=<sha256's first 16>` with `cache: 'force-cache'`, so the browser's
  copy is used even though the page's files go out `no-cache`, until a
  new pin changes the address (they are not in `HARD_EXTRA` for that
  reason; the small JavaScript files are). The download shows as
  "loading N of 50 MB" in its head.
- **Served apart**: its files are a GResource of their own
  (`web/cwformer.gresource.xml`, same prefix), linked into `ionospotter`
  alone — `web_res` is in five binaries, and 50 MB in each would be
  waste. web.c serves a static file without a copy and packs the wasm
  (14.8 → 4.5 MB, gzip level 1 above 4 MB: the main loop holds 0.18 s
  once, not 0.6), never the `.onnx` (int8 packs by 12 %). No brotli (Dan
  asked, 2026-12-24): browsers ask for it only over HTTPS, the LAN's page
  is http, and it would save 2 of the 50 MB.
- **Not through the IonoSpotter Panorama**: its relay passes .js .css .svg
  .ttf .png .bin of at most 8 MB (SERVER.md), so CWformer's files do not
  come that way and its column says it failed; there it is off unless the
  visitor switches it on (a relayed viewer is from outside).

### The rows

A row is a transmission, the same stretch of the air in every column (as
in the RTTY palette): a new one at a key-down after 2.5 s or longer of
key-up on the tone's bin (DeepCW's threshold, even while DeepCW is off),
and at a tuning. Each decoder's character goes into the row of its own
time on one clock (`clk`, samples since the palette opened; DeepCW's at
its frame's centre, CWformer's at its block's end − 0.2 s), a character up
to 0.3 s before a row's start still into that row. CWformer is quicker
than the key's reading: when a row starts behind characters it already
wrote, they move into the new row. The oldest rows go past 8000
characters; a CQ — not one of a CQ CQ run — still opens a line, inside
its cell.

Gates: `cw-palette-net` (node) — synthetic CW at 8 kHz through the
palette's own front end, then through the JavaScript network and through
CW v4's C kernel (`ionospotter-dcw4-ref`, the plain-array encoder): the
probabilities within 1e-4, the same greedy text, a clean signal read as
keyed. `cwformer-web` (node) — `VENDOR.md`'s hashes and the worker's
`PIN` against the files, the GResources listing them, then the worker
itself (its `fetch` from the files) on synthetic CW, plain and through a
250 Hz passband: the exact text, the characters' delay, a new stream's
old blocks skipped.

## The RTTY palette

`web/rtty-palette.js` (`RttyPal`): the waterfall's audio — 8 kHz µ-law, the
tuned frequency at the 600-Hz tone, so the mark at +85 Hz — decoded in the
browser. Opened by a click on an RTTY spot (the DX cluster's speaker, a call
over the waterfall; `[rtty_palette] open_on_spot`) or RTTY in the bar.
While it is open the sound takes its passband, AUTOTUNE centres a steady
mark/space pair once after each tuning and AFC follows it. WIFILT's
RTTY-ICOM modules — the ITA2 codec, AFC and AUTOTUNE, the audio scope — are
copied unchanged into `web/rtty/` (VENDOR.md; WIFILT's two-column tape
`rtty-rxlog.js` left on 2026-12-11 for the palette's own).

**The mark** (2026-12-06, Dan: a TS-480 in FSK, logs, RBN and CW Skimmer
all give it): the pipeline's station record — the table, the spots, the
heard, the rejects — is the pair's centre + 85 Hz (`out_hz`, `RTTY_MARK_HZ`
in `src/engine/pipeline.c`, both RTTY engines); the decoders, the frequency
lock, callev's words, the pairs (`rtty_pairs.c`) and Φ's channel stay on
the centre. In the page, while the palette is open the waterfall's
frequency field shows and takes the mark (`markOff` / `shownF` in
waterfall.js, `RTTY_MARK` 85); an RTTY spot tunes mark − 85; without "open
on spot" its mark itself, and a palette opened by hand on it then moves
the tuning to mark − 85 (`spotMark`, `paletteChanged`). `/api/spots` gives
kHz to 10 Hz (`spot_json` in headless_main.c, 2026-12-07) so the click lands
on the mark itself; the telnet line and the DX cluster's cell keep 0.1 kHz.

**Its settings**: `[rtty_palette]` (`open_on_spot` true, `bandwidth` 400
(250–500), `autotune`, `afc`, `afc_max_hz` 60, `afc_rate` 60, `reverse`,
`usos`, `squelch_db` 0, `clean` true, `sound`; `second_decoder` is no longer
read) reaches the page in status.json `rtty_palette`, for everyone; the
engine never reads them. They are the defaults: the palette's ⚙ keeps this
browser's own choices over them (localStorage `skrtty`; Dan, 2026-11-27:
"the palette's settings belong to the palette"), and Settings shows
`open_on_spot` only.

### Four decoders

The merge (2026-12-11, Dan: "automatický merge pod RTTY dekodéry …
zvýraznění a oddělení značek … za každý řádek %") runs four decoders on the
same audio, each a switch in ⚙ (all on by default; one always stays on; a
browser's `decoder = classic | deep` of before reads as DeepRTTY off or
on):

- **D** — DeepRTTY, e04's network in a Web Worker (`web/drtty/`,
  DEEPRTTY.md "In the RTTY palette"); it was the palette's one decoder by
  default from 2026-12-04 (Dan), the classic one the choice;
- **C** — WIFILT's classic decoder (`rtty-codec.js`), reading each bit at
  its centre or averaging with the character rhythm;
- **A** (ML) and **B** (ATC + Bayes) — IonoTTY's, by Jan OK2ZAW
  (GPL-3.0-or-later, pinned c5d6a1c): `web/ionotty/rtty-dec.js`, a step for
  step JavaScript port of its `core/rtty_dec.c` + `front.c` — itself a port
  of this project's `decode_rtty.c` — with the C build's characters and
  confidence byte for byte (`web/ionotty/VENDOR.md`). The port adds each
  character's `t`, the audio sample its start bit began at.

### The merge

`web/rtty-merge.js` (`RttyMerge`; pure, no DOM — its header is the full
account):

- **One clock**: every decoder counts the same audio samples. DeepRTTY's
  token at model sample s is at s × 2.5 − `DEEP_T` (756) audio samples, the
  classic decoder's frame start `CLASSIC_T` (100) late, A and B within 15 —
  measured. Characters gather into slots by time, a decoder at most once
  in a slot.
- **The vote** by calibrated log-likelihoods: per decoder, P(right) by its
  own certainty, P(it writes something) by its neighbours' certainty, its
  silence (P that it misses one, or makes one up) — a decoder's silence
  counts only where it has delivered around (squelch shut = no evidence, so
  a deep decoder alone under the noise is not outvoted by the shallow ones'
  silence). The three classical decoders are one witness (one noise makes
  them err alike): its best member + `BETA` 0.45 × the others, × `GAMMA`
  0.35 against DeepRTTY's. A tie goes to the deeper decoder.
- **A call whole from one decoder**: where one decoder's text over a word's
  slots holds a known call — spotted (`SkCalls`) or the merged text's own
  call heard twice — and the vote made something else of it, that
  decoder's characters are taken for those slots.
- **Final** once the slowest decoder in use has passed: each one's delay is
  measured (60-s window), DeepRTTY's floor from its compute time
  (`setLag`); until then the vote may still change.
- **A line feed is a character** ('\n'; a CR dropped): A and B print a
  space for it, so a space and a line feed are one reading (`same()`), and
  the line feed wins the tie.
- **The shares are against the OTHER decoders' vote**, without the decoder
  (`s.lo`, `voteAll`), never against the merge (2026-12-13, Dan: DeepRTTY
  stood at 100 % for good with visibly less text — the merge follows it, so
  it was measured against itself): TOTAL = what the others' vote printed,
  AGREE = what it read the same, ONLY = merged characters it alone had. A
  decoder silent where the others read text loses there; one reading alone
  under the noise neither wins nor loses.

Measured on synthetic RTTY (2026-12-11: 42 runs of 9 contest lines, +10 …
−11 dB, flat fading 0.8 Hz and selective 1.5 Hz at +9 … 0 dB;
`tests/rtty-synth.js`, `tests/rtty-merge-run.js`), CER: merged 18.2 %,
DeepRTTY 18.2 %, classic 46.5 %, A 48.6 %, B 48.8 %; without DeepRTTY merged
44.0 %. DeepRTTY reads what the others read and more in every condition
tried, so with it on the merge follows it; the others bring speed (their
text at once, DeepRTTY's seconds later) and a reading while DeepRTTY is
off, slow or loading. Not measured on the air yet: the shares on the tape
say what each one gave on the station heard.

### The tape

`web/rtty-tape.js` (`RttyTape`; plain DOM, draws only — the palette owns
the decoders and the merge). Since 2026-12-12 (Dan: "4 dekodéry jako 4
sloupce a pod nimi sum jako okénko přes všechny čtyři"):

- a column a decoder, side by side: its letter, name and share since tuning
  over it ("· N" its ONLY count), its text dim, a character the merge did
  not take on amber. A row is one stretch of the air as wide as a column,
  the same in every column (`layout()` at one column's width), so a
  character every decoder read stands at one height; a pause of up to
  three characters stays as blanks, a longer one or the merge's line feed
  starts a new row. A row's share is in its tip;
- under them, as wide as all, the window **Σ**: the merged text bright,
  what is not final grey, a call in a box of its own — bold in the call
  colour when spotted, a known call glued to its neighbours boxed apart, a
  call taken whole marked with its decoder's letter in its tip;
- **the calls in the columns** (2026-12-27, Dan: "detektor značek nejenom v
  merge okně ale i v jednotlivých dekodérech"): each decoder's calls are read
  from its own text alone (`spans()`, `callIn()`: a word ends at a space, a
  line feed or a pause of `WORD_GAP`) and boxed in its column as in Σ, a call
  over a row's end in both rows. Σ uses the same;
- the palette opens at the right edge, 640 wide with the columns (DEC), 420
  without, and **always as high as the waterfall** (2026-12-27, Dan; 420 and
  300 px before) — a resized window keeps it so until it is dragged or pulled;
  only a width pulled by hand is kept. Under a waterfall lower than 400 px (a
  phone) it goes on over what stands below, to the tabs at the foot;
- DEC off or one decoder = Σ alone; **CLEAN** = Σ as running text, a line
  feed a new line, calls with a space either side — on by default since
  2026-12-13 (`[rtty_palette] clean` true).

Gate `rtty-merge` (node): A and B against the C build's characters
(`tests/rtty-merge/ionotty-c.txt`, +10, −3, −6 dB), the vote on made-up
characters, the calls in Σ and in each decoder's own text, and the four
decoders + the merge on synthetic audio — the
merged text no worse than the best single decoder's + 2 characters.
DeepRTTY's own JavaScript: gate `rtty-palette-net` (DEEPRTTY.md).

## JTTY in the browser

`web/jtty-palette.js` (`JttyPal`; 0.14.0, 2026-12-08, Dan: "JTTY dekódování
v prohlížeči pro waterfall i fastrx"). The pill in its head (localStorage
`skjtty` `src`): **HERE** (the default) or **STATION** (`/api/jtty`, the
station's `ionospotter-jttyd`). HERE is WIFILT's JavaScript port of the
same WSJT-X receiver, at the same pin as `vendor/wsjtx-jtty`
(`web/jtty/jtty-modem.js`, `jtty-codec.js`, `jtty-rx.js` — copied
unchanged, `web/jtty/VENDOR.md`), in a Web Worker on 8 kHz USB audio — any
dial, decoded by the station or not:

- **the waterfall**: `Wf.jttyListen(dial)` tunes the sound to the dial in
  USB 2.7 kHz (dial + 300 … 3000 Hz; the receiver searches 200 … 2800 Hz,
  as the station's: `config` in `hereStart`) and locks the passband list; every packet comes with its
  timestamp, and a jump in it is a `gap` the receiver's clock keeps;
- **Fast RX**: `RxDsp.feed(1650, 1400, 1650)` (`web/rx-dsp.js`, from
  `rx.js`) makes USB audio 250–3050 Hz of its 12 kHz IQ; the palette's dial
  is Fast RX's own frequency (`openHere`, switched to USB) and follows the
  tuning 0.4 s after it rests (a new receiver each time).

Gate `jtty-browser` (node): WSJT-X's own modulator (`ionospotter-sjtty`)
at 1500 Hz, −10 dB in 2500 Hz, through the waterfall's µ-law 8 kHz and
through Fast RX's IQ and `RxDsp.feed` — the message back whole both ways;
seven stations over 260–2650 Hz at once, each once; the sender rule's
answers the station's.
The station's JTTY decoder and its spot rules: README's JTTY, MANUAL.md.

## Gates

| gate | what it holds |
|---|---|
| `waterfall` | a tone lands in its pixel at its level, 8192 / 16384 bins, the hop, true orientation, a zoom the same picture, a window past the edge empty; the audio's timestamps; `skim_wf_audio_room`'s cases |
| `wf-listen` | eight listeners at once on the mock, each its sound; a costly listener (`SKIM_WF_AUDIO_SLOW_US`): two come, the third refused, a retune never refused |
| `neteq-js` | NetEq in JavaScript, bit for bit with upstream (NETEQ.md) |
| `cw-palette-net` | the CW palette's network against CW v4's C kernel |
| `cwformer-web` | the CW palette's CWformer: the pins, then its worker on synthetic CW (the text, the delay, a restart) |
| `rtty-palette-net` | DeepRTTY in JavaScript against ONNX Runtime (DEEPRTTY.md) |
| `rtty-merge` | IonoTTY's A and B against their C build; the merge |
| `jtty-browser` | JTTY HERE on the waterfall's and Fast RX's sound |

The node gates skip without node.

Not checked live: the waterfall's sound through NetEq over a real link
(NETEQ.md), the merge on the air, CWformer on the air and in Firefox and
Safari (Chromium only).
