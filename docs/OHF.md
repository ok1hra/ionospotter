# OHF — open-hf-2800 heard on the air

OHF is NT7S's open-hf-2800 (Jason Milldrum NT7S, MIT): an HF data modem in
an SSB channel — bursts with no time slots, 2.8 kHz wide or in four 500-Hz
slots, LDPC with incremental redundancy, a layer 2 that carries datagrams,
chats and files, and since upstream 0.6 the slow Deep-SNR beacons (OHFD).
IonoSpotter only listens. This file keeps how the receiver was ported and
is kept in step with upstream, the dials, what a burst or frame becomes,
OHFD, the reference bench against upstream's own modem and the cost work.
What a user sees: README "What it does", MANUAL.md "The decoder palettes"
(OHF); a band on both antennas: PHASING.md "OHF merged"; APRS-IS,
SondeHub and ohfd.org: [IGATE.md](IGATE.md); messages to the station:
[DIGITAL.md](DIGITAL.md) "The inbox".

Dan, 2026-12-11: "přidat nový dekodér OHF z WIFILT — originální verzi do
core, wifilt portovanou do js do prohlížeče … v DX clusteru jen velikost …
zprávy ukládat na disk (ne do tmp)"; then "po prvním přihlášení defaultně
aktivovaný/viditelný mód" — so OHF is on every band of the default ini and
on in the DX cluster at a first look (skdxc v8, once).

## The port and where it lives

- `src/ohf/` — the receive path in C: `ohf_core` (LDPC, IR-HARQ,
  constellations, interleaver, preambles, CRCs, the 18-byte header, the
  DSP kit), `ohf_demod` (detector, acquisition, equaliser, HARQ),
  `ohf_rx` (the streaming receiver), `ohf_deep` (OHFD); `ohf_tx` only for
  the gates — IonoSpotter never transmits. Built `-O3 -ffp-contract=off`.
  It follows WIFILT's JavaScript port (`web/ohf/`) function for function,
  in doubles, in the same operation order.
- `ionospotter-ohfd` — `src/ohfd_main.c` + the layer 2
  `src/headless/ohf_l2.c`: one kept-running helper a dial on digi_rx's
  12 kHz stream (DIGITAL.md "The front end"), as JTTY's; its output lines
  `B` (a burst), `F` (an L2 frame), `T` (text), `X` (a file), `S`
  (counters), and with `--deep` `D` (an OHFD frame) and `E` (its counters)
  are described in ohfd_main.c's head. A helper whose stdin is a pipe lets
  go of audio it falls 60 s behind on; one reading a file waits — the gates
  give it a file.
- `src/headless/ohf.c` — the product side: slots, spots, PSK Reporter,
  what is kept, `/api/ohf`, status.json `ohf`; the dials in `ohf_dials.c`
  (apart, so the config parser needs nothing else of OHF).
- **One change, both ports.** A change that alters a decode goes to WIFILT
  first, is copied into `web/ohf/` unchanged and made in `src/ohf/` the
  same way, or the `ohf-js` gate fails (`web/ohf/VENDOR.md`).
- Gates: `ohf` (upstream's golden and Open Spec vectors, its Rust RX
  fixtures `tests/ohf/rx/`, WIFILT's captures, upstream's own receiver
  tests — `tests/ohf/README.md`), `ohf-js` (the browser's `web/ohf/` on
  the same stream, burst for burst), `ohf-l2`, `ohf-product`,
  `ohf-browser`, `ohfd`, `ohfd-generic`, `ohfd-js`, `ohf-ref` (+ `-tx`,
  `-noisy`).

## The pins and what each upstream version changed

Now: upstream **fe174cd, v0.7.1-beta.2** (`OHF_UPSTREAM_COMMIT` in
`src/ohf/ohf_rx.h`); WIFILT's commit is in VENDOR.md. Every earlier pin,
with what each changed in the browser's files: `web/ohf/VENDOR.md`; which pin made which
test input: `tests/ohf/README.md`. What reached the C:

- **v0.5** (2026-12-15, Dan: "co je v novem vydani OHF … aktualizovany
  seznam kmitoctu"). Upstream is Rust since (its Python is the reference no
  more); the wire did not change. Its receiver fixes are in the C: a header
  whose block count does not add up is refused (`header_is_consistent` —
  the C read past its LLRs before), a CW carrier in the wide channel is
  notched (`suppress_narrowband_qrm`, ≤ 2 notches, the raw burst tried too:
  `OhfDecodeResult.notches`), the coherence over the active taps debiased,
  each HARQ candidate on its own copy (`ohf_harq_entry_clone`).
- **v0.5.4-beta.1** (2026-12-18, Dan: "zkontroluj zda se zmeny netykaji
  implementace … jak jadra tak webove paletky", then "udělej 1 až 3,
  včetně WIFILT"): a narrow burst's UW channel estimate debiased (upstream
  57656a8; `estimate_uw_cirs` for nData ≤ 32: each tap's prior from the UW
  power-delay profile less its LS noise gain, a per-tap regularisation, the
  SNR from the debiased power — it read ~2 dB high on G0; upstream's own
  test through `ohf_uw_cir_probe`), the new band plans (below), v0.5.3's
  file abort (below).
- **v0.6.0-beta.3** (d9922de, 2026-12-20): the bursts and the layer 2
  unchanged (libohf 0.6 decodes as ours), OHFD added (below).
- **v0.6.1-beta.3** (2026-12-23, Dan: "udělej port přijímače 0.6.1"; the
  Open Spec `spec/OHF-001` with its golden vectors — gates `ohf`,
  `ohf-l2`): the narrow split-geometry gears 11–15 (N0, N1H, N2H, N4, N5:
  a payload block longer than the header's), the 12-byte Short-SACK (1.5 /
  1.9 s; status.json `ohf.sacks`), a wide burst's 25-tap preamble
  equaliser (PRE25), the coherence on Re(), the TV threshold 0.996, the
  narrow debias up to nData 48, `HDR_COMBINE_TTL` 45 s — the same in
  WIFILT's JS and checked against libohf 0.6.1.
- **v0.7.1-beta.2** (2026-12-30, Dan: "vysla nova verze OHF, zkontroluj co
  vse je potreba updatovat … a nezapomen na vykonovou optimalizaci"):
  - **G1H**, a wide gear between G1 and G2 (QPSK R1/3; index 16, in the
    header 8 without the narrow flag). A 0.6 receiver takes such a header
    for N1 and loses the payload.
  - **OHFD's schemas 1, 2, 5, 6 and 7 have other fields** and a frame does
    not say which version it is: a 0.7 balloon read by a 0.6 decoder has a
    wrong altitude and position (and the other way round) — an igate must
    not run on the old one.
  - OHFD's blanking by 2-s blocks, the LLRs capped, BP's channel input
    clamped, the SNR over the quiet bins (below, "OHFD").
  - Layer 2: the capability flags WIDE_G1H and FAST_TURN, a SACK's
    recommended G1H. Nothing changes for a listener.
  - The band plan profiles: unchanged (2026-12-19.2).
  - Not taken: the burst equaliser's rework (below, "Not ported").

## The layer 2

`src/headless/ohf_l2.c` (gate `ohf-l2`): L2 Wire v2, CBOR, zlib and zstd;
the files of an overheard link put together from its DATA bursts and
checked against their SHA-256. Of v0.5's newer layer: QSY_REQ / QSY_ACK
read; the streams BULLETIN (13) and RELAY (14) — a relay's text as "from
ORIG: …", a bulletin's header as "BULLETIN title — N B in K blocks, by
ORIG" (`ohf_l2_dgram_text`), its blocks not put together; at most 16 KiB
unpacked a subframe (`OHF_L2_MAX_DECOMP`). v0.5.3's file abort: a
STREAM_RESUME {abort, side, epoch} closes the stream that side names
(`stream_abort`), its half file kept as `.incomplete`; a new epoch, or
offset 0 after it, starts the next file whole.

## The dials

- `[ohf] dials` blank = every calling frequency of upstream's band plan
  profiles (us-fcc, uk-rsgb, iaru-r1/r2/r3, unrestricted): a spotter hears
  every region's stations, not one licence's. Today 31 dials, 1.845 to
  50.335 MHz, 11 of them narrow only (the four 500-Hz slots: where every
  profile naming the dial calls it narrow; a dial any profile calls wide is
  decoded whole), 13 carrying OHFD (every narrow one + US 60 m channels 2
  and 4, 5.3465 / 5.3715 MHz, "quiet shared Narrow/OHFD"). `none` = none;
  own dials in MHz or kHz, `n` = narrow only, `d` = OHFD too.
  `SKIM_OHF_MAX_SLOTS` 48 (dials × streams).
- **The table is made, never typed**: `tools/ohf-dials.py UPSTREAM_CHECKOUT`
  prints it from upstream's `profiles/*.toml` for both
  `SKIM_OHF_DIALS` (`src/headless/ohf_dials.c`) and `OHF_DIALS` in
  `web/app.js` — **the two must stay equal** (deep is C's 4th field, JS's
  6th). A new band plan = run it again, paste both.
- Settings → Decoders → OHF shows the dials as a table, a tick each, the
  D column OHFD (Dan, 2026-12-15: "seznam kmitoctu a zaskrtavatko pro
  enable"; `ohfDialsFill` / `ohfDialsCompose` in app.js, the hidden
  `ohf.dials` field): every tick on and no dial of one's own saves blank,
  so a new band plan dial comes by itself; else the ticked ones and "Other
  frequencies" are written out. Save's summary says which go on and off.
- `[ohf] narrow` (on) = the 500-Hz slots too; `[ohf] deep` (on) = OHFD on
  the dials that carry it.

## Spots and PSK Reporter

- A spot is a burst header's sender (SSID stripped): a beacon (CQ, msg
  `BEACON`), a datagram to CQ / QST / ALL (CQ), a station sending a file,
  chat or data (DE), an OHFD frame (CQ, msg `OHFD60 TEXT`). **The msg says
  only the kind and size** (`DGRAM 21 B`, `FILE 8768 B`), never what was
  sent. Once a call and band in 10 min, a file once more (fold key
  `" file"`). Route bit `SKIM_HD_R_OHF`: telnet, archive, PSK Reporter,
  ohfd.org, APRS-IS, SondeHub — never the RBN.
- **PSK Reporter as upstream's own reporter** (ohf-modemd's
  pskreporter.rs; 2026-12-18, Dan: "aktivuj posilani spotu do
  pskreporteru" — on by default): mode OHF2800, OHF500 (a narrow burst,
  its SNR moved 7.8 dB down to the wide one's bandwidth,
  `OHF_NARROW_SNR_OFFSET_DB`), OHFD30/60/120 (its SNR as read, in
  2500 Hz); the frequency dial + carrier + CFO (OHFD: dial + tone 0), a
  beacon's grid; a header alone (its CRC can pass on noise) and a
  non-beacon without payload are spotted but not reported.
  `SkimHdOhfConfig.report` → `ohf_report` in headless_main.c, the hub's
  `OHFX` lines too.
- Statistics: stats.bin v14's mode 6 (`SKIM_STATS_OHF`): its spots, the
  calls whose burst header was read in the minute, their median SNR.

## What is kept

`[ohf] save` (on), `keep_days` 90, `max_mb` 1000: the texts a UTC day a
file, `<state>/ionospotter/ohf/YYYYMMDD.tsv` (texts in base64), the files
under `ohf/files/YYYYMMDD/HHMMSS-<src>-<name>[.incomplete]` — **on the
state disk, never `/tmp`** (Dan). `/api/ohf` is everyone's without texts or
names (the manager's with them, not gzipped); `/api/ohf/saved` and
`/api/ohf/file` are the manager's only — the rules in WEB-SECURITY.md.
Statistics' Disk card has a category `ohf` (disk-hist.tsv a column more;
the old 7-column lines still read).

## OHFD — the Deep-SNR beacons

Upstream v0.6.0 (2026-12-20, Dan: "vysla nova verze OHF … implementuj
je"). `src/ohf/ohf_deep.c` is the port of `ohf-phy/src/deep_snr.rs` and the
daemon's scan in `ohf-modemd/src/ohfd.rs`.

- The frame: 120 bits (Base-38 call + SSID, grid, power, seq 3 bits,
  schema 0–7 + 38 bits) + CRC-24Q, QC-LDPC(432,144) decoded by BP + OSD
  ≤ 3, 8-FSK of 172 symbols; OHFD30/60/120 last 27.5 / 55 / 110 s, at
  2500–2700 Hz over the dial, with no clock. Gate `ohfd`: upstream's 11
  vectors and its tests (an async 48-kHz round trip, drifting CW excision,
  a hum sideband, two at once, AWGN, noise, the blanking, a strong frame,
  lightning, Doppler, the scanner).
- The schemas since v0.7.0: 0 a beacon, 1 a balloon (its GPS fix live or
  not, the second of the minute it is from), 2 weather, 3 telemetry, 4 a
  short text, 5 a self-spot (frequency, mode, activity), 6 a precise
  position with course, speed and check-in, 7 control (a page's answer, a
  situation report, an extended call). A spot's msg says only the kind
  (`deep_what` in ohf.c: the brief's first word).
- **The blanking is upstream's and one step of ours.** v0.7.1 blanks by
  2-s blocks against each block's own level, so a strong frame is no
  longer zeroed as noise. But a strong *wide* burst — an OHF burst on the
  same dial — then stays in, and a weak frame elsewhere in the 130 s is
  lost with it (gate `ohf-product` lost its frame; upstream's own code the
  same). `blank_wide` first zeroes runs of ≥ 3 100-ms blocks more than
  10 dB over the ring's median whose ±100 Hz are flat; a frame's tones are
  a line there and stay. Its own test in `ohfd` (t_wide_bursts) fails with
  upstream's blanker alone.
- In the helper (`--deep --digi-agc`) on a thread of its own (a
  GAsyncQueue): the last 130 s scanned every 15 s of audio, or 2.5 × the
  last scan's time when that is longer (≤ 60 s; `SKIM_OHFD_SCAN_S` = a
  fixed cadence, for the gates); a frame once (call, seq, tier, ±3 Hz,
  start ±3 s) as a `D` line; audio more than 60 s behind let go and
  counted (`E` dropped_s), never when stdin is a file.
- **`--digi-agc` undoes digi_rx's stream AGC exactly** (u = y²(1−α)m /
  (P² − αy²), `SKIM_DIGI_STREAM_RMS` / `_TAU_S` in digi_rx.h): its
  0.87 dB/s recovery after a loud burst ramped a frame's level, which then
  decoded by OSD only, in the last scan — or not at all. The bursts get the
  audio as it came.
- **One FFTW planner lock for src/ohf** (`ohf_fftw.h`, ohf_demod.c's):
  ASan caught the OHFD thread's plan racing the bursts' (a double free).
  Plan lookups stay lock-free.
- A frame is a spot, `/api/ohf` kind `deep` (tier, call, grid, pwr, seq,
  schema, what, stage, drift; brief, raw and payload for the manager),
  status.json `ohf.deep` {dials, frames, scans, scan_ms, dropped_s}, PSK
  Reporter as above, and the igate's input (IGATE.md).
- `ionospotter-ohfd-test --gen FILE [RATE [CENTER]]` writes the reference
  air (four frames and a birdie); `ionospotter-ohfd-test --sweep` the
  decode rate against SNR, each tier (a bench).
- **Its cost** (2026-12-20, Dan: "jestli je to kvuli OHF, tak ho
  optimalizuj" — live 0.17.8 had 7 deep dials merged on both antennas at
  ~21 % of a core each, ≈ 1.5 cores in the cluster): a stream's scans on
  the reference air's 280 s went 23.2 → 6.8 s of CPU, recorded 80 m 48 →
  14 s / 600 s, 20 m 16.6 → 5.7 s (~1 % of a core on a quiet band,
  2–2.5 % on a busy one; merged × 3), with every frame, the sweep and the
  recorded bands' lines the same: a symbol's 8 bins as the first radix-8
  stage (not an FFT of n), the chirp searches several chains side by side,
  BP's vector maths by libmvec (dlopen, AVX2), OSD's elimination word by
  word and its distances from byte tables, the candidate search a row of
  bins at once, the refinement's 4 repeated points skipped.
- **v0.7.1's price and what paid for it** (2026-12-30; recorded air, 600 s
  a slice, ms a scan in C). The new blanking leaves more false candidates
  over the sync threshold (612 → 1460 on one slice), and each costs BP
  twice and OSD four times before it fails: as ported 255 → 335 (20 m day)
  and 197 → 294 (40 m RTTY), 533 → 515 on a noisy night. Then BP's check
  nodes as log((D + N)/(D − N)) of products of e^x ∓ 1 — an exp and a log
  an edge for a tanh and an atanh, the same value to rounding: 12.3 →
  6.6 µs an iteration, on the plain kernels 43 → 14 — and a pair's 64
  likelihoods with one exp each instead of six: v0.6.1's 250 / 276 / 503 /
  207 became 275 / 251 / 414 / 256 on the four slices, 3 % less in all. The
  browser's the same, and its OSD as the C's (byte tables, words from the
  pivot's on): 844 / 2244 / 1044 → 715 / 1447 / 1362, 15 % less. The
  posteriors differ by ≤ 3e-7, as the two kernels did before; no word
  decoded differently.
- **Its kernels twice, AVX2 and plain**, the same numbers either way (a
  CPU without AVX2: 2581 → 1812 ms a gate scan, AVX2 781);
  `SKIM_OHFD_GENERIC=1` = the plain kernels and libm (gate
  `ohfd-generic`).
- Merged (three streams): the scanners scan together on stream 0's turn,
  a frame once, its mask → `alone` (PHASING.md "OHF merged").

## The palette in the browser

`web/ohf-palette.js` is IonoSpotter's own; `web/ohf/` is WIFILT's port,
copied unchanged (VENDOR.md there). HERE runs WIFILT's receiver in a Web
Worker on the waterfall's audio tuned 200 Hz under the dial, USB 3 kHz
(`OhfPal.OFF`), or on Fast RX (`RxDsp.feed(1500, 1450, 1700)`); STATION is
`/api/ohf`; texts only for the manager. On a D dial (`deepDial`) a second
worker runs WIFILT's `ohf-deep.js` (`OhfDeep.Scanner`, a port of
ohf_deep.c with a pruned 8-bin DFT: 4–8 % of a core on recorded air) behind
`ohf-modem.js`'s `deep` / `bursts: false` / `deepFixedSec`, its frames as
`"ohfd"` events and `oh-deep` lines. Gates `ohf-js`, `ohfd-js` (upstream's
vectors and the reference air at 12 and 8 kHz against the helper, SNR within
0.05 dB), `ohf-browser` (µ-law and Fast RX, the helper's four frames).

**Fast RX's 12 → 8 kHz** (`makeFeed` in `web/rx-dsp.js`, every palette's
audio there) is a windowed sinc in two phases since 2026-12-30. It was a
line between two samples, whose image held every burst's EVM at −22 dB
(−32 now, as through the waterfall): of 24 G7 bursts 1–2 lost their
payload at any SNR, 33 to 37 dB alike. `ohf-browser` had passed by luck of
its noise.

## libohf: a reference, never linked

Dan, 2026-12-18: "libohf jen jako referenci". Upstream's C ABI SDK (the
Rust modem, MIT) is **never linked and never shipped**: the station's
decoder stays `src/ohf/`. `ionospotter-ohf-ref` (`src/ohf/ohf_ref.c`)
opens it with dlopen, its ABI 1 declared in the file;
`tools/fetch-libohf.sh` puts the SDK, pinned by sha256, into
`/var/tmp/skimmer-iq/libohf/<version>/` (the asset's name changed with
0.6). Three gates, beside each other (skip without it): `ohf-ref` every
gear and beacon libohf → ours (48 → 12 kHz, streaming), `ohf-ref-tx` ours
→ libohf, both byte for byte; `ohf-ref-noisy` the same noisy bursts to
both, the median of the two SNR readings' difference within 1 dB a gear
(without the narrow debias G0 stood 1.2 dB apart and the gate failed), G6
and G7 within 2.5: libohf 0.7 estimates the channel another way and reads
them better, ours up to 4 dB high at 28 dB. A new upstream = a new
VER and SHA in the script, the ABI check and the default path.

## What the burst search costs

2026-12-16, Dan: "vetsinu casu nic nectou". The search on noise went from
8.7 to 0.95 % of a core a stream (a merged helper 71 → 11 s of CPU on
330 s; the browser's JS ~18 %), with the same bursts to 6 decimals at
every step (`ionospotter-ohf-sens --bursts`, 2484 synthetic bursts;
`--noise` = the search's cost): FFTW for the search (plans ESTIMATE,
MEASURE from the 64th use), the CFO bank's coarse step 2, the narrow bank
at 1280 points, one spectrum a scan for every narrow slot (decimation by
folding), the resampler four outputs at once, AVX2 maxima, the bank's
product and IFFT in float.

## Not ported

v0.7.0's rework of the burst receiver (`equalizer.rs`, `modem.rs`: the
channel from the energy bins, a Wiener smoother over the UWs, turbo
decoding with the demapper in the loop, interpolated blanking — some 4000
lines) is not in the C nor the JS. Measured 2026-12-30 against libohf
0.7.1 on 600 synthetic bursts through fading and QRN: headers 574 ours,
581 libohf; payloads 505 and 542. On white noise 165–167 and 168–171 of
204. A spot needs only the header (+1 %); the payloads (+7 %) are texts
and files. Our decode of a burst takes 1.5–2 × upstream's CPU.

## Not done

A per-mode schedule (OHF follows the band's window); HARQ rv2 in the
streaming receiver is not gated; an existing config gets OHF only once its
bands are ticked; nothing of it is measured on air.
