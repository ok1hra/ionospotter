# Fast RX — the board's low-latency receivers

Dan, 2026-12-07: a receiver of its own from both inputs, 160–6 m, 150 Hz –
3 kHz audio, phased in the FPGA (for the most signal, or a null on the
interference), straight to the browser with the shortest delay; tuned from
a page of its own (the menu, or a DX cluster spot); off in the FPGA while
nobody listens. Four of them, on an alternative bitstream with fewer band
slots.

## Decisions

- **Every board has a fast variant** (2026-12-14, Dan: "alternativa s 4
  fast rx pro všechny typy HW … neřešíme, kolik zbude slotů, je to varianta,
  která se může a nemusí použít"; until then the 122.88-16 only). The 4 fast
  receivers ride the shared chain as 8 slots, so what is left for the bands
  depends on the chip: the 122.88-16 and the 125-14 Z7020 keep **16** band
  slots, the Zynq-7010 boards (the 125-14 and the TRX-duo) **none** — 4
  slots + 4 fast receivers needed 94 of its 80 DSPs, 20.4 k of its 17.6 k
  LUTs and 133 of its 120 BRAM18 (2026-12-14, routed). There the fast
  variant is **Fast RX alone**: IonoSpotter runs with no band (`[bands]`
  empty is fine with `[rp] stream=skrs-fast`), the agent takes an SKRS
  session of no band stream (agent 0.10), and the page has Fast RX and
  nothing to decode. `rp/agent/boards.h` `fast_slots` says each board's.
  Run on the TRX-duo on 2026-12-14: 4 receivers at 12 kHz, 12 000 samples
  a second, none lost (BOARDS.md "Live checks", 6).
- **An alternative bitstream, not slots borrowed from the 24** (Dan):
  `ionospotter_rp_122_88_fast` = 16 band slots + 4 fast receivers. The
  24-slot bitstream stays; Settings → Receiver → Stream picks one. Each
  fast receiver is one DDS feeding a mixer on IN1 and one on IN2, so A and
  B are coherent by construction (3 DSP saved per receiver against two
  slots).
- **Not enough room = refused** (Dan): a fifth page is told every receiver is
  taken. The spotter's bands are never cut for a fast receiver.
- **Who may tune one is a setting** (Dan): `[fastrx] access = manager | lan |
  visitors`, default `lan`; `[fastrx] enabled` (default on) = whether the
  page offers them at all (Settings → Receiver → Fast receivers). The tile
  takes a change only while the form's Stream is `skrs-fast` and says so
  otherwise (Dan, 2027-01-01; before, the switch stood on over a 24-slot
  board and did nothing). It goes by the form, not by what the board runs,
  so the stream and the switch are set and saved together.
  status.json `fastrx` carries the receivers to whoever may tune one (null
  to everyone else); while it is there the menu's **Fast RX ↗**
  (`#nav-fastrx`) and a ⚡ beside a CW or RTTY spot's speaker in the DX
  cluster (`Dxc.setFast`) open the page (`openFastRx` in app.js).
- **The weights are worked out on the ARM, applied in the FPGA.** The FPGA
  does the per-sample part (`y = ca·A + cb·B`, a complex MAC at 12 kHz);
  the agent looks at A and B 20 times a second and writes the weights. The
  2×2 algebra is the PC combiner's own (`src/engine/phase2x2.h`, shared).
  A covariance accumulator in the FPGA was dropped from the plan: the agent
  needs the spectrum (passband against the noise around it), not the
  wideband covariance, and A and B reach it anyway.
- **The band-pass is the browser's.** The board sends 12 kHz complex IQ
  (±6 kHz); the page filters it to the passband (`web/rx-dsp.js`). That adds
  no delay against filtering on the board: the filter's delay is the same
  wherever it runs, and IIR in place of the waterfall's linear-phase FIR is
  where the time is won.

## The delay, part by part

The waterfall's sound, from the code (CW 250 Hz, AudioWorklet, LAN):

| Part | waterfall 48 kHz | waterfall 192 kHz | Fast RX |
|---|---|---|---|
| FPGA filters (CIC → FIR → half-bands) | 2.4 | 0.5 | 2.4 + 2 half-bands to 12 kHz ≈ 3.6 |
| the agent's datagram (240 samples, only full) + 1 ms polls | ≤ 5 + 2 | ≤ 1.3 + 2 | 12 samples = 1 + 0.2 |
| `rp_stream.c` BLOCK 2048 | **42.7** | 10.7 | 0 (each datagram on) |
| pairer A + B (phased) | 0 – 43 | 0 – 11 | 0 (A and B in one FPGA block) |
| `band_combine` STFT (Σ of a phased band) | **42.7** | 20.8 | 0 (phased per sample) |
| decimator to 8 kHz (WDSP, 241 taps) | 2.5 | 0.6 | 0 |
| the narrow filter | 26 (CW 50 Hz: 132; SSB 16.5) | 26 | IIR: 3.8 (CW 50 Hz 19, SSB 0.8) |
| the 20 ms tick (mean) | 10 | 10 | 0 |
| network LAN + WebSocket | ~1 | ~1 | ~1 (no Nagle) |
| jitter buffer (NetEq: starts at 80, higher with 43 ms bursts) | 60 – 80 | 40 – 60 | the arrivals' spread + 3 ms: 6 – 20 |
| render quantum | 16 (8 kHz context) | 16 | 2.7 (48 kHz) |
| **sum without the sound card** | ~130 – 170; phased Σ ~170 – 260 | ~110 – 150 | **~22 – 35** |

The sound card and the OS add the same 10 – 40 ms to both
(`AudioContext.outputLatency`, shown apart on the page). Over the
internet the jitter buffer grows with the link (+30 – 80 ms typical).

The FPGA's own share of the saving is ~5 ms. The 2048-frame blocks, the
STFT, the linear-phase filter and NetEq's buffer are where it goes —
FPGA phasing is what makes it possible to drop the STFT and the pairer.

Measured by the gates (before a board had the block): a packet every 1.0 ms
from the simulated agent to the page (99 % within 2.5 ms on loopback); in
the browser's DSP a key-down is heard 13.9 ms after its packet arrives with
a 12 ms buffer (filter 3.8, resampler 0.7, the card's block 2.7).

**Four receivers beside 16 slots fill the board** (122.88-16, 2.7 MS/s,
measured 2026-12-31, agents 0.12 and 0.14 alike; not 0.15, below): 5–14 % of
the CPUs idle, 99 % of the packets within 40–90 ms in place of 8 with one
receiver (16–18 with two), and the station itself loses about 0.1 % of its
samples meanwhile. Each receiver costs `fast-ctl` 11 % of a CPU and the ring's
reader 3 %.

**Agent 0.15 has room for them** (the same board and streams, the same day;
REDPITAYA.md "The word a slot waits for"): with four, 99 % of the packets
at most 17 ms later than the earliest and half of them 1.1, about a fifth of the CPUs idle, and
no sample of the station lost in the minute it was measured.

## The wire

### SKRC (PC → agent, port 1025, from the SKRS client only)

- start's answer (`SKRC 1 0x81 ok n`): byte 7 = the fast receivers the board
  has (0 on the 24-slot bitstream or an agent before 0.8).
- **5 set**: `"SKRC" 1 5 rx hz(4 BE) mode(1: 0 gain, 1 null, 2 fixed, 3 A,
  4 B) g(i16 BE, dB × 100) φ(i16 BE, ° × 10) lo(i16 BE) hi(i16 BE)` — lo/hi
  the passband around hz in Hz, for the weights. Answer `"SKRC" 1 0x85 rx
  on why` (why: 0 ok, 1 no fast receivers, 2 no such receiver, 3 short).
- **6 off**: `"SKRC" 1 6 rx`.
- The PC repeats a receiver's setting with every keep-alive (1 s); the
  agent's 5-s keep-alive timeout stops SKRS and every fast receiver.

### SKRX, SKRM (agent → PC)

- `"SKRX" 1 rx mode flags(bit 0 lost, 1–2 clip) epoch(4 BE) index(8 BE)
  count(2 BE)` + count × 6 bytes I/Q (24-bit BE, RF-inverted as SKRS):
  receiver rx's y, 12 samples (1 ms) a datagram, sent the moment they are in.
- `"SKRM" 1 rx` + a JSON object, ten a second: the meters (mode, reference
  antenna, `corr`, `guard`, coherences, passband power and noise of A, B, y,
  each one's SNR, `gain` measured, `est`imated, `drop` (null mode), the
  weight `w_db`/`w_deg` = cb/ca; since agent 0.11 the gain taken apart —
  `div` combining, `canc` cancelled, `bound`, `best` — `off` a gain refused
  and `pulse` = this moment held for a pulse).

### `/ws/fastrx` (PC → page)

`src/headless/fastrx.h`: admitted as `/ws/waterfall` (origin, sign-in,
seat, sockets an address) and then `[fastrx] access`. Text in:
`f=HZ&mode=gain|null|fixed|a|b&lo=&hi=[&g=&ph=]`, `off`, `p=N`. Out: `hello`,
`tuned`, `error` (why: busy, none, frequency), `meters`, `pong`, and binary
packets v6: `u8 6 | u8 rx | u8 flags | u8 shift | u32 index LE | u16 n LE |
u16 0 | n × (i16 I, i16 Q) LE`, a sample = v · 2^shift / 2²³. One socket
holds one receiver while it is open; closed or `off` = off on the board.

On the PC nothing holds a datagram back: `rp_stream.c`'s receive thread
hands SKRX and SKRM to the callback at once (`skim_rp_stream_set_fast_cb`
— no work thread, no BLOCK 2048), `src/headless/fastrx.c` puts each packet
on the web's context at `G_PRIORITY_HIGH`, and the socket has TCP_NODELAY.
Gates `fastrx` (the simulated agent → the page's socket) and `rx-dsp`
(node: the browser's DSP).

## The FPGA block (projects/ionospotter_rp_122_88_fast)

`block_design.tcl` with `N=16`, `NFAST=4` (the `_fast` project sets them):
the shared chain carries `NT = N + 2·NFAST` = 24 slots as before; a fast
receiver r is slots N + 2r (IN1) and N + 2r + 1 (IN2) with one DDS on both
mixers, its enable cfg 9 bit r (off: the DDS in reset, the mixers fed 0).
`hdl/skr_fast.v` takes channels 2N … 2N + 4·NFAST − 1 from the last
half-band (`skr_pack`'s `t3_*` pass-through):

- two time-shared half-bands 48 → 24 → 12 kHz (`filters/fast_hb.py` →
  `hdl/skr_fast_coef.v`: 19 and 51 taps, 18-bit coefficients, ≥ 81.7 and
  84.6 dB from where they alias onto ±4.5 kHz, flat to 4.5 kHz within
  0.001 dB, 1.23 ms), one tap a clock, the delay lines in RAM;
- y = ca·A + cb·B, one 24 × 25 multiplier time-shared (8 products a
  receiver), weights Q4.20 latched at the receiver's next vector after a
  rising edge of cfg 10 bit r (or when it is switched on);
- A, B and y of every receiver that is on as ring words (byte 7 = `10 rr ss
  vv`, byte 6 the 12 kHz vector's bits 9:2), into `skr_pack`'s fifth FIFO
  (`FAST = 1`; `FAST = 0` merges four as before).

The 125-14 Z7020's fast variant is the same N = 16; the Zynq-7010 boards'
are N = 0 (BOARDS.md "Fast RX alone"): NT = 8, fast receiver r on slots 2r
and 2r + 1, its registers from 11.

Registers: 9 enable, 10 apply, **11 + N + 8r** (27 for N = 16): + 0 the
phase increment (taken at control's apply, as the slots'), + 1 … + 4 ca I,
ca Q, cb I, cb Q. Status 7 = `0x4641` << 16 | NFAST (0 without fast
receivers); the version is the bitstream's (sts 1: 0.6 then, 0.9 now —
FPGA.md). The block
works on the RF-inverted samples, so the agent writes conj(c).

`fpga/sim/run.sh skr_fast_tb`: unity gain (a −12.04 dB tone out at −12.04),
15 kHz 129 dB down, a null 136 dB deep, the weights only after an apply;
`skr_pack_tb` unchanged.

**Off is off** (Dan, 2026-12-08: "fast rx má být vypnutý, pokud se
nepoužívá … pokud se použije jeden, má se v FPGA zapnout jen jeden"). Live
on hra3 the fast variant, with the same 8 bands × 2 slots as the 24-slot
one, ran the FPGA at 80 → 84 °C against 76–77 the day before at the same
hours, and the FPGA guard paused 30 m and 17 m. A receiver that was off
already had its DDS in reset and its mixers fed 0, and the sequencer
skipped it — but the two half-bands took every vector of all 16 streams
into their delay lines and computed all 16 every round, with or without a
receiver on (14 880 writes and reads in 0.83 ms with none on, in the
testbench). Since then (`skr_fast.v`): a stream of a receiver that is off
is never written (`smask`), a round passes it over in a clock without a
read (`rmask`, latched at the round's start; `out_last` with the last
stream computed, `rlast`), and with none on no vector starts a round — the
block's BRAMs and multipliers stand. One receiver on = its four streams.
The testbench checks it: none on — no write, read or word for 40 vectors;
no write or read of a receiver that is off (a round under way when `en`
changes finishes with its mask); receiver 1 alone after 0 and 2. The fast
variant reported version 0.7 (sts 1; the 24-slot one stayed 0.6 — every
variant has been 0.8 since 2026-12-11 and 0.9 since 2026-12-13, FPGA.md),
the agent's status carries it (`fpga.version` → /api/redpitaya
`bit_version`), and Statistics → Red Pitaya marks a fast variant older
than 0.7 "old — reinstall". On the air (hra3, the FPGA's temperature an
hour a bucket, the median of a UTC day): the 24-slot bitstream 77.3 °C on
2026-12-07, the fast 0.6 79.9 (84.0 at most) on 12-08, the fast 0.7 and on
77.8–79.1 every day 12-09…12-21 (no day over 82.7) — back at the 24-slot
one's, the room's season aside (Dan, 2026-12-23: closed; skrf-fast 0.9 on
the board that day; cooler since the board moved on 12-22).

## The agent's weights (rp/agent/ionospotter-rp.c, "Fast RX")

Every 50 ms: the new frames of A, B, y (256-point FFT, 47 Hz bins, Hann,
half overlap) into each bin's covariance (time constant 0.5 s). The
passband's bins summed; the noise = the quietest 30 % of the bins outside
it (100 Hz off its edges, within ±5 kHz).

- **gain**: v = the principal eigenvector of R_pass − n·R_noise (when it
  stands 10 % over the noise), w = R_noise⁻¹ v with R_noise's correlation
  only once its coherence held 0.4 for 2 s (MVDR; else MRC), loaded 0.2 %;
  the estimate against each antenna alone — 1 dB worse → the better antenna
  (`guard`).
- **null**: the minor eigenvector of R_pass (coherence ≥ 0.3): the
  strongest coherent source in the passband nulled.
- **fixed**: y = a + g·e^{jφ}·b. **A, B**: one antenna.
- Turned to the weight in use, towards the reference antenna by ≤ 10° a
  step (`turn_to`), scaled to the reference antenna's noise.

The measured gain (agent 0.11, 2026-12-15, Dan: "je ve fast rx také
opraven výpočet fázování, jako jsme opravovali v DX clusteru?") is the PC
combiner's measurement, from phase2x2.h's `p2_split`
(PHASING.md "Combining and cancelling"): only where the better antenna or
y stands −6 dB over the noise (`P2_MEAS_MIN_SNR`; before, the ratio of two
near-zero SNRs could read anything on an empty passband), taken apart into
combining — at most (SNR_A + SNR_B) / max, +3 dB — and the noise both
antennas hear alike that a null cancelled, and refused (`gain` null, `off`
the reading) where it is more than 1 dB over what the best one weight gives
on the same bins (λ_max of R_n⁻¹R_s, the passband's bin against the quiet
bins). The page writes it as the DX cluster's Φ dB, "+2.9 ⊘+1.9", and
puts the S-meter's green marks only on a measurement.

**A pulse teaches nothing** (`FX_PULSE_REL`, `FX_PULSE_MAX_S`; the PC's
`PULSE_REL`): a tick whose own quietest 30 % of the bins outside the
passband stand together 6 dB over the estimates' noise (A and B each
against its own) is a broadband pulse — its frames go into no estimate and
the weight holds, up to 3 s in a row (a noise that stays is the noise).
Not the noise alone, as on the PC: here the passband is a sum of the same
bins, and a pulse learnt there but not in the noise became the "station"
of R_pass − n·R_noise, the weight pointed at the pulse. The status's
`fast.rx[].pulses` counts the ticks held.

Simulated scene (`--sim-skrf-fast`): a station 700 Hz up (B 70° ahead), a
carrier at +1500 Hz 9 dB over it (B 0.8 × at −110°), each input's own
noise; tuned on 160 m broadband pulses besides (1.5 s every 8 s, 18 dB
over the noise, both antennas alike, B 60° ahead — near the station's
direction), on 80 m a local noise both antennas hear (6 dB over their own,
B 0.9 × at −100°). Gate `fastrx`: null takes the carrier 32 dB down and the
station +3 dB; gain over 550 – 850 Hz measures +2.9 dB (MRC's +3 in
theory), all of it combining (bound 2.9, cancelled 0.0); an empty passband
measures nothing; on 80 m +8.7 … 8.9 dB = 2.7 combining + 5.9 … 6.2
cancelled (|γ|² 0.58, the best one weight 8.9 — the noise's phase across
the antennas lies 170° from the station's, so the weight for the station
takes most of it out before Auto's MVDR adds the rest); on 160 m 169 meters
over 17 s, 30 held for a pulse, no null, the gain 2.2 … 3.1 dB, the weight's
phase within 1°. Without the pulse rule the same pulses brought Auto's null
in 26 of them, the gain down to −0.35 dB and the weight's phase round 355°.
(With pulses of 0.5 s, as heard on 160 m, the 0.5-s estimates never held
the coherence the 2 s Auto waits for: no null, only the meter fell to
+0.3 dB during each pulse.)

## The page (web/rx.html)

`rx-dsp.js` (shared by the AudioWorklet, the ScriptProcessor fallback and
the gate `rx-dsp`): the jitter buffer's target from the arrivals' spread
(99th percentile over the earliest of 3 s + 3 ms, + 5 ms for a while after
an under-run), a windowed-sinc resampler 12 kHz → the card's rate whose
ratio (±0.5 %) holds the buffer there, Butterworth 4 for CW (no ringing on
the keying), Chebyshev I 8 (0.5 dB) for SSB and AM (the other sideband 70 dB
down, 40 dB 450 Hz past the edge), an AGC without look-ahead, the S-meter
before it. Without a secure context (http:// on a LAN address) no
AudioWorklet: a ScriptProcessor of 256 frames on the page's thread, said on
the page.

### The page's shape (2026-12-08, Dan's round)

A popup of its own (`window.open`, `popup,width=600`; it resizes its height
to the page as palettes open and close), as small as it goes: the frequency,
▶ and the volume on one line, pitch and step under ⚙; a 12 kHz spectrum and
a short waterfall under it from one 1024-point FFT every 80 ms (only on new
samples, never while the window is hidden); the waterfall's S-meter (its
scale, blocks and ballistics) with a row per antenna — y's
own level (the DSP's, or the FFT's passband power before the sound runs)
plus the board's `pa − py` / `pb − py`, less that antenna's noise against
the output's (`na − ny` / `nb − ny`; 2026-12-09, Dan: the DX cluster said
95|5 and the meter showed the other antenna 3 S weaker): the rows stand
on one noise floor and part by how much better an antenna hears the
station, not by the antennas' own levels (a receive loop lies 10–20 dB
under a full-size antenna, noise and station alike); each input's level
in the tip; a green mark at `snr_y − snr_x`
over it; Φ coloured by whether it pays. The sound starts at load; a browser
that holds the AudioContext suspended is resumed by the first pointer or key
in the window. The decoder palettes are the waterfall's own (`cw-palette.js`,
`rtty-palette.js`, `jtty-palette.js`), docked: `rx.js` gives them a `Wf`
stand-in and, while CW or RTTY is open, the IQ as the waterfall's audio (a
complex Butterworth 4 at ± 650 Hz, + 600 Hz, the real part, 12 → 8 kHz,
a slow AGC) on the page's thread. JTTY decodes in the browser too (since
0.14.0: WIFILT's port, USB audio, the tuned frequency as its dial). Since
0.14.1 (Dan): one palette at a time — CW / RTTY / JTTY a switch, OHF too
since 2026-12-11 (the 2.8-kHz channel as the waterfall gives it,
`ohfFeed` in rx.js); DeepCW's
strip is not shown, its tone and decoded bin are drawn on the page's own
waterfall (`CwPal.marks()`, `cwMarks` in rx.js — that waterfall is finer);
▴ folds the open palette (height 0, it keeps decoding) and the popup
shrinks; the phasor and its numbers stand beside the S-meter for good (a
fixed-width column, no wrap).

### The delay seen on the page (hra3, 2026-12-08)

Dan read 180 ms on Fast RX against 200 on the waterfall, Fast RX sometimes
slower. Two causes:

- **A fork every 10 s.** `rp_manage` asked the agent for its status over
  ssh every 10 s, started by GSubprocess — a fork of the whole ~2.6 GB
  process, which stands every thread ~100 ms (helper_run.c). Measured from a
  client on the LAN: packets 1 ms apart, but a 102–111 ms gap exactly every
  10 s, the pongs on the same socket held as long; the jitter buffer's
  99th-percentile target then sat at 35–100 ms, plus 5 ms an under-run (up
  to 60, back at 0.5 ms a second). `rp_manage` now starts ssh by
  clone(CLONE_VFORK) (`skim_hd_spawn_run`), and the boost is ≤ 30 ms, back
  at 2 ms a second.
- **Not the same number.** Fast RX's total included the browser's
  `outputLatency` (the "sound card"), the waterfall's does not; the page now
  shows it apart (`N ms + card M`).

On http:// from a LAN address the browser gives no AudioWorklet: the sound
runs in a ScriptProcessor on the page's thread (256 frames now, 512
before). HTTPS itself costs nothing measurable on a LAN — it is the secure
context that matters. So the page has an https port of its own since
0.14.0 (`[status] https_port`, 8443, a self-signed certificate —
`tls_cert.h`, WEB-SECURITY.md "HTTPS"), and Fast RX opened from an http
page goes there (`openFastRx` in app.js; status.json `https_port`). Fast
RX's TCP_NODELAY reaches the socket under the TLS (`base-io-stream`).

## Not done yet

- The board diagram's fast receivers: its legend counts them, it draws no
  cell of them. (The guide offers the fast variant since 2026-12-14, as
  Settings → Receiver → Stream: *… with the fast receivers*, `[rp]
  stream=skrs-fast`; Install puts the board's own `_fast.bit` on the card
  beside its other one, `--redpitaya install-fpga-fast`.)
- The delay measured end to end on the air (the page's numbers are the
  computed board share + RTT/2 + what the browser reports).
- The sound itself heard: headless Chromium has no sound device; the
  AudioWorklet was checked in an OfflineAudioContext (a 30 Hz-off station
  at 630 Hz, −40 dBFS as fed).
