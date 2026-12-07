# Fast RX — the board's low-latency receivers

Dan, 2026-12-07: a receiver of its own from both inputs, 160–6 m, 150 Hz –
3 kHz audio, phased in the FPGA (for the most signal, or a null on the
interference), straight to the browser with the shortest delay; tuned from
a page of its own (the menu, or a DX cluster spot); off in the FPGA while
nobody listens. Four of them, on an alternative bitstream with fewer band
slots.

## Decisions

- **An alternative bitstream, not slots borrowed from the 24** (Dan):
  `ionospotter_rp_122_88_fast` = 16 band slots + 4 fast receivers. The
  24-slot bitstream stays; Settings → Receiver → Stream picks one. Each
  fast receiver is one DDS feeding a mixer on IN1 and one on IN2, so A and
  B are coherent by construction (3 DSP saved per receiver against two
  slots).
- **Not enough room = refused** (Dan): a fifth page is told every receiver is
  taken. The spotter's bands are never cut for a fast receiver.
- **Who may tune one is a setting** (Dan): `[fastrx] access = manager | lan |
  visitors`, default `lan`.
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

Measured by the gates (no board yet): a packet every 1.0 ms from the
simulated agent to the page (99 % within 2.5 ms on loopback); in the
browser's DSP a key-down is heard 13.9 ms after its packet arrives with a
12 ms buffer (filter 3.8, resampler 0.7, the card's block 2.7).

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
  weight `w_db`/`w_deg` = cb/ca).

### `/ws/fastrx` (PC → page)

`src/headless/fastrx.h`: admitted as `/ws/waterfall` (origin, sign-in,
seat, sockets an address) and then `[fastrx] access`. Text in:
`f=HZ&mode=gain|null|fixed|a|b&lo=&hi=[&g=&ph=]`, `off`, `p=N`. Out: `hello`,
`tuned`, `error` (why: busy, none, frequency), `meters`, `pong`, and binary
packets v6: `u8 6 | u8 rx | u8 flags | u8 shift | u32 index LE | u16 n LE |
u16 0 | n × (i16 I, i16 Q) LE`, a sample = v · 2^shift / 2²³. One socket
holds one receiver while it is open; closed or `off` = off on the board.

## The FPGA block (for the fast variant's build)

Not built yet — the agent and its simulation (`--sim-skrf-fast`) follow
this map, so the build only has to meet it.

- Build: `SKR_N=16`, `SKR_FAST=4` (block_design.tcl), the shared CIC ÷ 20,
  FIR and half-band chain carrying the fast receivers' 2 × 4 IQ pairs in
  the channels the 8 dropped slots leave. Output `ionospotter_rp_122_88_fast.bit`.
- Per receiver: one DDS (its phase increment), two mixers (IN1, IN2), the
  CIC ÷ 8, into the shared chain at 48 kHz; then the fast block: two
  half-bands 48 → 24 → 12 kHz (time-shared; the passband ±3 kHz of ±6 kHz
  leaves them short, ~31 and ~23 taps), the complex MAC y = ca·A + cb·B
  (time-shared: 1280 clocks a sample), A, B and y into the ring.
- Ring words: byte 7 = `10 rr ss vv` (rr receiver, ss 0 A / 1 B / 2 y, vv
  the 12 kHz vector's bits 1:0), byte 6 = its bits 9:2, bytes 0–5 I/Q 24-bit
  BE, RF-inverted as the slots'.
- Registers (cfg at 0x40000000): 9 = bit r receiver r on (off: its DDS in
  reset, its mixers fed 0, its part of the block idle — no words); 10 = a
  write of bit r takes receiver r's new weights at its next vector;
  44 + 8r + 0 the phase increment (f / 122.88 MHz · 2³²), + 1 … + 4 ca I, ca Q,
  cb I, cb Q (signed, 1.0 = 2²⁰). Status 7 = `0x4641` << 16 | the fast
  receivers ("FA").
- Expected cost: 12 DSP fewer (DDS) + ~6 (the block), BRAM + 2 – 4; cooler
  than the 24-slot build (fewer DDS). Measure and write it into FPGA.md.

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

Simulated scene (`--sim-skrf-fast`): a station 700 Hz up (B 70° ahead), a
carrier at +1500 Hz 9 dB over it (B 0.8 × at −110°), each input's own
noise. Gate `fastrx`: null takes the carrier 32 dB down and the station
+3 dB; gain over 550 – 850 Hz measures +3.0 dB (MRC's +3 in theory).

## The page (web/rx.html)

`rx-dsp.js` (shared by the AudioWorklet, the ScriptProcessor fallback and
the gate `rx-dsp`): the jitter buffer's target from the arrivals' spread
(99th percentile over the earliest of 3 s + 3 ms, + 5 ms for a while after
an under-run), a windowed-sinc resampler 12 kHz → the card's rate whose
ratio (±0.5 %) holds the buffer there, Butterworth 4 for CW (no ringing on
the keying), Chebyshev I 8 (0.5 dB) for SSB and AM (the other sideband 70 dB
down, 40 dB 450 Hz past the edge), an AGC without look-ahead, the S-meter
before it. Without a secure context (http:// on a LAN address) no
AudioWorklet: a ScriptProcessor of 512 frames, ~11 ms more, said on the
page.

## Not done yet

- The FPGA block and the fast build (Vivado on hra2, the service stopped),
  `--fpga skrf-fast` on the board, `rp_manage` install-fpga-fast, Settings →
  Receiver → Stream's third choice, the board diagram's fast receivers, the
  guide's plan with 16 slots.
- The delay measured end to end on the air (the page's numbers are the
  computed board share + RTT/2 + what the browser reports).
- The sound itself heard: headless Chromium has no sound device; the
  AudioWorklet was checked in an OfflineAudioContext (a 30 Hz-off station
  at 630 Hz, −40 dBFS as fed).
