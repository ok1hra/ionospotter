# Two-antenna phasing for the skimmer: the design

Status: built and on the air (designed 2026-11-25, Dan; phased bands on
rp-f08908 since 2026-11-26, Auto the default since 2026-12-05). The engine:
the combiner and its meters (`src/engine/combiner.c`, `phase_meter.c`,
`phase2x2.h`, gate `phase`) and P0's tool (`ionospotter-phase-bench`, gate
`phase-bench`); the pipeline phases a band its config puts on both inputs
(`skim_pipeline_feed2`/`push2`, `ionospotter-replay` with `SKIM_REPLAY_B`).
The agent pairs two streams and stamps them with an epoch and a sample index
(agent 0.4, on the board since 2026-11-26; 0.5 releases both FIFO resets
together). ionospotter runs a band from both inputs with `ip=ab` or `in=12`
(P2): `[phase]`, the client's stamps, a pairer per band, status.json's
`phase`; the band's own IQ (waterfall, FT8/JS8/WSPR) is the band-level
combination (P4), and the waterfall's Φ opens the phasing panel (`POST
/api/phase` from there, live; since 2026-12-04 the waterfall no longer turns
phasing off — A or B alone is a Settings choice, Dan). Tried on rp-f08908
(agent 0.4) 2026-11-26 with IN2 empty: both IPs paired, one epoch, coherence
0.00, gain 0 — MVDR gives A, as it should. Since 2026-12-05 (Dan: "aby
nebyla kontraproduktivní"): the reference antenna, mode Auto, the gain
measured on the decoders' own marks, the watchdog, the waterfall's monitor Σ
| A | B — "The better antenna, Auto and the measured gain" below; since
2026-12-09 the contest of weights ("Numbers that are true, weights that are
judged"), since 2026-12-13 the gain taken apart ("Combining and
cancelling"). The dated sections win where an older paragraph says
otherwise; the plan at the end ("What changes where", "Phases") is kept as
written, with what was built otherwise said in place. It was written so that
another agent could implement it phase by phase. Each phase ends with an
offline gate, as the rest of the engine does (CLAUDE.md). Sources: Linrad's
phasing window (SM5BSZ, "Linrad phasing window v6",
sm5bsz.com/linuxdsp/run/phasing/), the F0 measurements in
`docs/REDPITAYA.md`, and the standard results for two-element arrays
(maximal-ratio combining, MVDR). A choice made here rests on one of these;
where a number is a guess it says so.

## The rules that hold

- **A band on one input is byte for byte as before.** Only a band on both
  inputs (`ip=ab`, `in=12`) sets `SkimPipelineConfig.phased`; FALSE, the
  pipeline is what it was — no second channelizer, no meters, no history
  file, nothing extra on the waterfall socket, status.json's band `phase`
  null. The golden gate holds it; inside the combiner, mode A is y = a bit
  for bit (gate `phase`).
- **Any change to the combiner goes through both benches** before it is
  kept: `tools/phase-calls-bench.sh BUILDDIR PAIRDIR` (what a spotter is
  for: CW calls, FT8 messages, as A / B / each mode — "The standing bench")
  AND `tools/phase-truth-bench.sh BUILDDIR PAIRDIR [OUTDIR]` (the dB on the
  same transmissions — "The truth bench"): the calls bench cannot tell 35
  calls from 36.
- **The digital modes never get a station's weight**
  (`skim_combiner_digi_coef`; "The band's own IQ: two sets of
  coefficients").
- **What a page leads with is measured**, on the stations' keying; an
  estimate is drawn as one (`meas` false), and a reading over the best one
  weight by more than `P2_MEAS_OVER_DB` is no measurement ("Measured on the
  keying", "Combining and cancelling").
- **`src/engine/phase2x2.h` is shared with the board's agent**
  (`rp/agent/ionospotter-rp.c` includes it; the agent's meson target
  depends on it): the 2×2 algebra, the gain's split and its check serve
  Fast RX's own estimator too. A change there changes the agent — rebuilt,
  reinstalled on the board; its details are `docs/FASTRX.md` ("The agent's
  weights").

## The question

The board has two coherent inputs (IN1, IN2: two antennas, or one
antenna's two polarisations) and up to 16 DDCs on Pavel's bitstream (24
slots on IonoSpotter's own, `docs/FPGA.md`). Where should the two be
combined, so that each signal is as strong as it can be and the
interference (a local noise source, a broadcast splatter, a powerline) as
weak as it can be?

- **In the FPGA.** It knows nothing about the signals. A combination there
  is one fixed weight (or one filter) for the whole band, and it has to be
  steered from outside. This is Linrad's "Fixed" and an MFJ-1026 in
  hardware. It can null one interferer for the whole band. It cannot make
  every station strong at once, because each station arrives with its own
  phase and amplitude difference between the antennas.
- **Before each decoder, one phaser per signal.** Correct in principle, but
  it raises the question of how many phasers and what happens to the rest
  of the band.
- **Inside the decoder** (diversity: decode A and B and pick, or combine
  the soft decisions). That is 2–3× the decoder CPU, and it is still worse
  than combining first.

**Answer: combine in the skimmer, per channelizer channel, with adaptive
weights. Then every channel of the band is phased at once.** The channelizer
already splits each band into 768 channels of 125 Hz at 96 kHz (CW; 384 ×
250 Hz for RTTY). Run it on both antennas' IQ. Then, in every channel,
combine the two channel signals with the weights that are best for that
channel. "One phaser per signal" then costs a few multiply-adds per channel
sample: 2 complex MACs for the output and 3 for the covariance. That is tiny
next to the decoders. No channel is left unphased, and none is phased for a
station it does not carry. A band-wide interferer is nulled in the same step
(MVDR below). The decoders stay as they are: they get one channel signal, as
today.

The consumers that read the band's IQ rather than the channels (the
waterfall, FT8/FT4, JS8, JTTY and OHF through `digi_rx`, WSPR) get a
band-level combination: per-frequency weights W(f) on an FFT of the band,
derived from the same estimates. See "Band-level output". (`[record]`
writes the two antennas themselves, a pair of files.)

## Why adaptive weights need no calibration

The F0 measurement on the stock bitstream (2026-11-25): RX1 of both
instances on IN1, one frequency, FIFOs reset back to back. The result was
sample lag 0, a phase difference of 39.7–40.3° that repeated over three
resets, a standard deviation ≤ 0.27° over 2 s, and equal levels. The
phase offset after a retune is not known: the NCO accumulators are not
reset.

Adaptive weights estimate the relative gain and phase of each channel
from the data itself. A constant offset, wherever it comes from (cables,
NCO phase, the antennas' own delays, which grow linearly with frequency),
is part of what they estimate, and it falls out. What the design needs
from the hardware is only this:

1. **One clock**: the board's single ADC clock, which is a given.
2. **Sample alignment** between the two streams, known to within a
   sample. Lag 0 after a common reset was measured. A drift or an unknown
   offset would decorrelate the channels.
3. **Stable offsets** over the estimation window (seconds). Measured
   drift was < 1° over 2 s.

So the stock bitstream is enough for phasing itself. The FPGA of our own
(`docs/FPGA.md`) comes for capacity — every HF band from both inputs needs
20–22 DDCs at a rate each — and it brings the three things below with it.

### Calibration: what needs it, and what the FPGA gives instead

The design needs no calibration of the two receive paths, and no injected
signal (a TX output fed back into the inputs, say). Every constant or
slowly changing difference between the paths — cables, input
transformers, the board's anti-alias filters, the NCOs' phase, the
antennas themselves — is inside what the weights estimate. The weights
do not separate "hardware" from "antenna and path"; they find the
combination that lifts a station or takes an interferer out, and the
hardware is part of what they measure. A cable-length difference turns
into a phase that grows with frequency (20 m of cable ≈ 14° across
384 kHz); the weights are per channel, so that is absorbed too.

Calibration would matter only for two things this design does not do or
does not depend on:

- **Steering by geometry** (a beam or a null "at azimuth X°" computed from
  where the antennas stand) needs the paths' absolute phase, cables
  included. The design never uses geometry: the steering vector comes from
  the signal itself.
- **Weights kept across a restart** (Fixed mode, the memories M1–M3, a
  learned null on a local interferer) are only valid while the two NCOs
  keep their phase relation. On stock the relation after a retune is not
  known, so a kept weight may need re-tuning; MVDR/MRC re-converge in a
  second or two.

What the hardware must give phasing, and the FPGA of our own provides by
construction:

1. **A fixed relation between the two inputs' DDCs**: one clock (given),
   both NCOs reset by one strobe and new frequencies applied by one strobe,
   and a hardware sample counter latched at that reset and stamped into
   the stream. The sample index then is exact by construction, not by the
   agent's bookkeeping. F0 measured lag 0 and ±0.27° within one run; it did
   not measure across restarts — the common reset makes that question go
   away.
2. **Equal frequency and rate on both inputs** for every phased band (two
   slots, one per input, written in one apply).
3. **ADC overload per input**: a peak register and a sticky clip flag for
   IN1 and IN2, stamped into the stream. Clipping breaks the linear
   relation between the inputs and every null with it; the skimmer must
   know, show it beside the coherence, and fall back to IN1 while it lasts.

**A test tone on OUT1 (optional, for the bench).** The STEMlab 122.88-16
has two DAC outputs, and a DDS → DAC tone costs the FPGA little (one NCO,
the DAC interface). It is for measurements on the bench, not operation:
OUT1 through a splitter into IN1 and IN2 measures both paths' phase and
gain against frequency, their stability across restarts and retunes (the
NCO reset's own test), and gives a self-test of the whole chain. Not in
operation: the inputs sit on antennas, so injecting needs a coupler on each
input; the tone would occupy a frequency, show up in the skimmer as a
carrier, and leak to the antenna as a (tiny) emission.
It was in bitstream 0.3 and left in 0.4 (2026-11-27): clocking the DAC
for it all the time heated a board that already ran at the Zynq's limit
(`docs/FPGA.md`, "Heat"), and nobody had a cable at the bench. Should the
bench measurement be wanted, it comes back as a bitstream of its own, the
DAC clocked only there.

## The combiner, per channel

Notation: in channel k, x(n) = [a(n), b(n)]ᵀ, the two antennas' complex
channel samples. The output is y(n) = wᴴ x(n).

### Estimates

Use exponentially averaged 2×2 covariances. The time constant T is 1 s to
start with, at the channel's sample rate.

- **R_s(k)**: covariance in channel k, updated only while the channel
  carries a signal (its power more than 6 dB over the noise — on either
  antenna against its OWN noise, or on both together, see "The gate" below:
  key-down for CW, both tones for RTTY), and held otherwise. CW keying
  would otherwise average the station with the noise between its
  elements.
- **R_n(k)**: covariance of the noise and interference near channel k,
  from the quiet channels of its neighbourhood: e.g. the 30 % lowest-power
  channels of a group of 32 (4 kHz), averaged, then interpolated across
  groups. A local broadband interferer dominates exactly these quiet
  channels. That is how R_n learns its spatial signature without being
  told. The phase of R_n varies slowly with frequency (the interferer's
  path difference is a delay). Groups of a few kHz keep up with that.
  Fitting a delay τ and a phase φ across the band is the refinement if
  groups prove too coarse.

### Weights

Use **MVDR / maximum SINR**, w(k) ∝ R_n(k)⁻¹ v(k), where v(k) is the
principal eigenvector of R_s(k) (the station's spatial signature).

Closed form for 2×2 Hermitian R = [[r11, r12], [r12*, r22]]: the largest
eigenvalue is λ = (r11 + r22)/2 + √(((r11 − r22)/2)² + |r12|²), and
v = [r12, λ − r11]ᵀ (or [λ − r22, r12*]ᵀ when that is better
conditioned), normalised. R_n⁻¹ for a 2×2 needs one division. Regularise
it (diagonal loading) so that a near-singular R_n (one overwhelming
interferer, or B a copy of A) does not blow the weights up. The loading is
0.1 % of the trace, not 1 %: at 30 dB INR the trace is the interferer's,
and 1 % of it costs ~4 dB of null depth, 0.1 % ~1 dB (gate `phase`: B a
copy of A stays finite with no gain).

What this does in each case:

| case | result |
|---|---|
| no interferer, noise equal and independent on the two antennas | R_n ∝ I, w = v: **maximal-ratio combining**, up to +3 dB SNR, much more when one antenna fades (QSB, polarisation) |
| one strong local interferer | R_n⁻¹ puts a null on it in every channel, and the station keeps as much of its signal as the null allows |
| the station and the interferer from the same "direction" (identical signatures) | nothing can separate them. MVDR then keeps the station, so it degrades to no gain rather than to a loss |

Other modes, as Linrad has them:

- **Fixed**: a manual gain (dB) and phase (°) of B against A for the whole
  band, the same weight in every channel. Linrad's procedure carries over:
  equalise the noise levels, then turn the phase towards the null. Keep
  Linrad's "O" (swap the outputs: the orthogonal combination, which
  carries what the null removed), "T" (A alone / B alone) and three
  memories.
- **A only / B only**: for comparison and diagnosis.
- **Adapt then fix** (Linrad's semi-automatic way): take the band-wide
  weight MVDR found on the interferer and hold it.

### Who decides between "enhance" and "null"? Nobody: one objective, two layers

There is no switch to choose between "enhance the signal" and "null the
interference". A decoder needs the highest **signal to interference plus
noise ratio** (SINR) at its input, and the max-SINR weight w ∝ R_n⁻¹ v
does both at once, in the proportion that pays:

- no interferer: R_n ∝ I, and the weight is MRC (enhancement);
- one interferer above the noise: R_n⁻¹ turns the weight towards its
  null, as far as the signal can afford;
- a weak signal next to an interferer: still the same formula. It may
  even lower the signal's power when it lowers the interference more,
  because the SINR is what decodes. Normalising the output noise keeps the
  levels the decoders and the gates expect.

What differs between signals is not the goal but **how well v and R_n can
be estimated**. A strong station gives v at once. A weak one does not:
from power alone, its marks cannot be told from the noise. Hence two
layers.

**Layer 1: the group's interference canceller, for everything.** Per group
of channels (a few kHz), R_n comes from the quiet channels, and the
weights null what dominates there. With no station known, the steering is
"no preference": antenna A, or the whitened sum. This layer runs on every
channel and on the band-level output. It lowers the floor everywhere, so
that weak stations rise out of it and get **detected** in the first
place. Detection, the waterfall and FT8/JS8/WSPR live on this layer.

**Layer 2: per decoder, decision-directed: we know what we decode.** Once
a decoder (CW v3/v4 on its channel, an RTTY pair) locks on a station, its
own decisions steer that channel's weights:

- The decoder's mark probability p(n) (CW: the keyed envelope / Viterbi
  path; RTTY: the tone decisions) gates the covariances in that very
  channel: R_s += α·p·x xᴴ during marks, R_n += α·(1 − p)·x xᴴ during
  spaces. R_n then holds exactly what disturbs this station at its
  frequency (in-channel QRM included). R_s − R_n is the station alone.
- Integrating over many marks (seconds; tens of seconds for a deep-weak
  station) gives v even where a power gate never could. That is where a
  weak station gains most.
- w = R_n⁻¹ v (max SINR), with the phase reference on antenna A and the
  output noise normalised as below.
- **Safety**: decision-directed loops can chase their own errors. Adapt
  slowly, weight by the decoder's confidence, fall back to layer 1 when
  the decoder loses lock or when the combined SINR estimate is not above
  layer 1's, and never let layer 2's weight leave the channel (each
  decoder steers only its own input).

So the channel in a group where a strong station, a weak one and an
interferer sit side by side gets: layer 1 for the whole group (the
interferer nulled), and each locked decoder's own refinement in its own
channel. The other channels keep layer 1. "One phaser per decoder input"
is exactly layer 2. Its cost is the same few MACs per channel sample, plus
a probability stream from the decoder to the combiner, which needs a small
hook in `decode.h` (an optional `mark_prob` output per sample block).
Implement layer 1 first (P3), then layer 2 (P3b).

**Built (2026-11-26).** `decode.h` `mark_prob`: each sample's mark
probability, −1 where the backend holds no keyed station, and how many
frames its envelope lags (the combiner keeps 64 frames of A and B to pair
them). CW v2 and v3: their soft envelope between their space and mark
levels while the lattice holds a station (lag 2). CW v4 (the network
decides nothing per sample): its front end's line bin (12.5 Hz) between
twice the floor and the peak while the line is keyed or in its hangover,
each 16 ms frame for the middle of its 80 ms window (lag N/2 + hop, 14
frames at 250 Hz). DeepCW v1 and RTTY give none yet. The combiner (`skim_combiner_mark`)
learns R_mark and R_space in the channel (p ≥ 0.75 / ≤ 0.25, τ 5 s); after
3 s of marks R_mark − R_space gives v, R_space⁻¹·v the weight, which
replaces layer 1's only while it promises 0.5 dB more SINR on the same
estimates, and lets go 30 s after the decoder lost the station.
`[phase] layer2` (default true); status.json's `phase.layer2` counts the
channels on it. What it is for, measured: with ONE strong interferer two
antennas have one null and nulling it fixes the weight's direction, so
layer 1 is already near the optimum there (a station 12° from a 40 dB
interferer: both ≈ 8 dB in theory; gate: layer 2 engages, decodes, no
worse). Its own case is the interference in the station's channel that
the group's quiet channels never see: as loud as the station, its own
signature — layer 1 −5.6 dB SINR, layer 2 +21.1 dB (gate `phase`, true
marks, measured on the components).

**Since 2026-12-09** the channel's marks and spaces are kept a tick an
update, a space counts only clear of a key edge, and what layer 2 learns
from them is no longer taken on its own estimate: it is one of five
weights whose outputs are measured on the marks that follow ("Numbers that
are true, weights that are judged" below). The interface and `[phase]
layer2` are as above; the τ 5 s is now the window's (`tc2_s`), told from
0.3 s of marks and of clear spaces. The gate's own case is keyed as Morse
since then (dit, dah, dit and a letter's gap at 25 WPM — a dit's gap alone
is all key edge and gives no clear space): layer 1 −2.2 dB SINR, layer 2
+19.8 dB.

### What two antennas can and cannot do

Two antennas give two degrees of freedom **at each frequency**. Per
channel that means one null while the wanted signal is kept, or the
wanted signal maximised (MRC). Never two nulls in the same channel. What
the per-channel design adds over one band-wide weight (Linrad's Fixed, or
a weight applied in the FPGA):

- **Each station its own weight**: MRC/MVDR per channel lifts every
  station at once, each with its own arrival phase and amplitude
  (diversity against QSB and polarisation). A band-wide weight helps one
  direction and can hurt the rest.
- **Different interferers in different parts of the band**: each channel
  nulls whatever dominates its own neighbourhood (R_n is estimated in
  groups of a few kHz). Two sources that occupy different frequencies are
  both nulled, each where it is.
- **Not possible with two antennas**: two interferers on the same
  frequencies from different directions (e.g. two broadband noise sources
  both covering the whole band). The channel can null only one of them,
  and MVDR then finds the best compromise. More nulls at one frequency
  need more antennas (N antennas → N − 1 nulls), so a third input and
  another board.
- **Null depth** is limited by how well the estimate holds. Linrad's
  figure: a 1 % amplitude mismatch leaves about −40 dB. The interferer
  must also stand above the noise in the quiet channels to be learned at
  all.

### Continuity

The decoders see one stream, and the weights must not modulate it:

- **Phase reference.** A new weight is first turned to the one in use
  (wᴴ_old·w real and positive: an eigenvector's own phase is free), then
  towards its anchor — the reference antenna's component real and positive
  — by at most 10° an update (`TURN_MAX`). The output phase then follows
  the reference antenna's, continuously, as the weights move. RTTY (and any
  future PSK) needs this. Anchoring on A whatever the weight (before
  2026-12-05) turned the output by a random angle every second for a
  station A does not hear at all: that component's phase is the noise's.
- **Hold on key-up.** R_s is gated, so the weights do not move between
  elements.
- **Slow adaptation**: T ≈ 0.5–2 s, to be measured on recordings.
  Faster tracks QSB better but adds amplitude noise.
- **A new weight is reached in 0.25 s, the same weight retouched over
  the whole second** (`RAMP_S`, `RAMP_SAME`, 2026-12-09), linearly from
  the one in use. Until then every weight took the whole second to the
  next update, so a weight was only half there through the first second
  of a transmission that lasts three; but 0.25 s for every update lets
  the same weight's jitter from update to update through, and that is
  lost on every long transmission. So: where the new weight points
  elsewhere (|w_oldᴴ·w_new|² / (|w_old|²·|w_new|²) under 0.9) 0.25 s,
  else the whole tick. The truth bench, median / mean over the better
  antenna: ten short pairs (648 transmissions) the whole second +0.65 /
  +0.67 dB, 0.25 s always +0.69 / +0.71, by the change +0.67 / +0.69
  (10 m +0.97 / +1.58 / +1.43); eight pairs of the live hra3's 10 and 15 m
  (28 770 transmissions, "The truth bench" below) +0.29 / +0.29, +0.24 /
  +0.24, +0.28 / +0.29.
- **Normalise the output noise**, so that the band's noise floor, and
  with it the decoders' SNR thresholds and the gates, stays where it was
  with one antenna: the output's noise is scaled to antenna A's
  (s = √(R_n,aa / wᴴ R_n w)), whichever antenna the weight rests on.

### Cost

Per channel and sample: 2 complex MACs for y, about 3 complex
accumulations for R_s and R_n (gated), and a 2×2 eigen solve plus inverse
a few times a second, not every sample. Measured on hra2 with
`ionospotter-phase-bench` (a 48 kHz synthetic pair, 30 s): the second
channelizer costs 0.3 % of one core, the combiner with its three SNR
meters 0.8 %. Both scale with the rate (×4 at 192 kHz). The channelizer
is not what limits the number of phased bands; the board's receivers are
(8 phased bands on Pavel's two IPs, 12 on IonoSpotter's 24 slots).

## Band-level output

For the waterfall, `digi_rx` (FT8, FT4, JS8, JTTY, OHF) and WSPR
(`[record]` writes the pair):

- **W(f) on an FFT** of the band, one complex weight per bin, applied as
  y(f) = W(f)ᴴ X(f). The design said overlap-save at N = 8192; built as
  WOLA, √Hann, half overlapping, N = 2048 at 96 kHz (P4 below).
- **Where W comes from**:
  - *interference null*: from R_n(f) alone, MVDR towards a "no preferred
    direction" signature, or simply the minimum-output-power combination
    in the bins where the coherence |γ(f)|² = |r12|²/(r11 r22) is high,
    smoothed over frequency;
  - *Fixed*: the manual weight;
  - *follow the channels*: W interpolated from the per-channel weights
    (smoothed so that the band output has no steps).
- **Per digital dial (optional, later)**: FT8, JS8 and WSPR each look at a
  3 kHz window. A small dedicated combiner per dial (the same MVDR on the
  window's FFT bins of each period) is cheap and gives every station of
  that window its own phasing in one go. Built otherwise: the window's
  antenna measured, or each antenna decoded beside the combination —
  `[phase] digital`, `merged_*` ("FT8, FT4 and JS8 on both antennas"
  below).

Diagnostics: the **coherence spectrum |γ(f)|²** across the band is the
picture of the common interference (near 1 = one source both antennas
hear alike: nullable). Show it in the waterfall as an extra trace, beside
A / B / combined selectors. Built: the Φ line over the spectrum (gain /
interference / coherence) and the monitor Σ | A | B ("The waterfall"
below).

## Measuring what it gives

The combiner has both antennas' channels and its output at the same
instants, so A alone, B alone and the combination are compared on the same
stations at the same time — no second decoder (Dan, 2026-11-25: no shadow
decoder). `src/engine/phase_meter.c` runs three shadow SNR meters
(SNR_2500, each against its own band floor) on A, B and Y.

Locally (a station, a channel):

- **G = SNR_Y − max(SNR_A, SNR_B)**, the gain over the better antenna,
  where the channel carries a station; **G_A = SNR_Y − SNR_A**, the gain
  over today's skimmer (IN1 only). Each spot of a phased band carries its
  station's G and G_A as the spot went out (the DX cluster's Φ dB column,
  G_A in its tip; never in the telnet line).
- **share_B**: B's part of the output noise (which antenna "carried" it).
- **align = |vᴴ·u_n|²**: the station's signature against the noise's
  principal direction. Near 1, nothing can separate the two.
- Estimates from the combiner's own covariances, of the adaptive weight
  whatever the mode applies (**gain_est**, **drop_est**): in modes A, B
  and Fixed they show what phasing *would* give while the operator compares
  by ear.

Broadly (a noise group of 32 channels, the band):

- **|γ|²**, the coherence of the quiet channels, and **D_max =
  −10·log10(1 − |γ|²)**: the deepest null the interference allows.
- **drop**: the floor the weight takes off the reference antenna's
  (antenna A's until 2026-12-05), that antenna's own signals kept at their
  gain — the interference suppression actually reached; on the channels
  no station holds only (below). drop / D_max is how much of the possible
  the estimate gets.
- A band summary a minute: medians of G, G_A, drop (and p90), the share of
  groups whose drop is ≥ 3 dB, |γ|², D_max, share_B, same_dir (the share of
  stations with align > 0.99).

What the numbers tell (gate `phase`, all against the synthetic truth within
1 dB): no interferer → G ≈ +3 dB on equal antennas, drop 0, |γ|² 0; a
coherent interferer → drop ≈ D_max; IN2 empty → |γ|² ≈ 0 and G ≈ 0 (the
page can say so); B a copy of A (a splitter) → |γ|² ≈ 1, same_dir ≈ 1 and
G ≈ 0 — drop then reads huge but means nothing, since every signal comes as
the noise does. The per-channel "stations" include a band-limited
interferer's edges (they look like signals against the quiet neighbours;
same_dir tells them); the statistics of stations therefore count the spots,
each with its channel's numbers.

**The drop only where no station is held** (2026-12-22, Dan: "vysvětli mi
graf interference off the floor na pásmu 80m"). The meter took the drop on
every channel it did not count as a station — a held station under the
gain meters' 6 dB included. On such a channel the weight serves the
station: under MRC with independent noise, drop = 10·log10(SNR_ref /
(SNR_A + SNR_B)) — −3 dB on equal antennas, the exact mirror of the
station's +3 dB — so the history painted 80 m's nights red (hra3, 24 h:
33 % of the pixels, 77 % from 00 to 02 UTC, every one of them a held
channel, its estimated gain +2 dB). Now the drop is read on the channels
no station holds only, as drop_est always was: one antenna alone there
(0 dB) or a null (≥ 0) — red means an empty channel's null that missed.
The summary's drop, p90 and groups ≥ 3 dB follow (status.json
`phase.drop_db`; 80 m's −3.0 dB that night was this). The history's row
flag bit 3 (`quiet` in the JSON) marks the rows written so; in a row of
before, the page draws a held station's channel under −1 dB as held. A
held channel is drawn dark teal in the interference plane (`PHASE_HELD`,
`phaseImage` in app.js): its number is the gain plane's.
Gate `phase`: "a held station's channel has no floor drop" (the old meter:
6 of 11 held channels had one).

Where they show:

- **A second line in the waterfall's spectrum** for a phased band: per
  channel, Gain (G where a station is) / Interference (drop) / Coherence,
  one byte a channel (0.25 dB) once a second over the waterfall socket.
- **A coarse waterfall in Statistics** (built: `src/headless/phase_hist.c`,
  `GET /api/phase_hist`, Statistics → Phasing): channel = pixel, row =
  minute, two planes (G, drop), 7 days by the minute and 90 days by the
  quarter hour, `<state>/phase-<band>.bin`, only for phased bands (≈ 30 MB
  a band at 768 channels); rows in modes A or B are estimates and
  drawn greyed. The band's summary of each row (medians of gain, gain over
  A, drop and its p90, coherence, D_max, B's share, stations) lives in the
  same file and is drawn beside it — not in stats.bin (no stats v9: the
  history concerns phased bands only, and stats.bin's 84 MB need no
  migration for it).
  **All bands side by side** (2026-12-22, Dan: "všechna pásma naskládaná
  vedle sebe … aby se zjistilo, jak jsou rušení rozprostřena … tato volba
  bude defaultní"): `band=all&cols=N` gives every phased band low to high,
  the same rows each, neighbouring channels averaged into at most N
  columns (the page asks its canvas's width over the bands; one band's
  1536 channels × 720 rows were 3 MB of JSON); the page draws them side
  by side, a line between, each named under its middle — the default
  view. The window is at least **48 h** (Statistics' range when longer):
  two evenings one over the other.
- The spots: SNR_A, SNR_B and G with each spot (the station table, the
  archive's extra columns, a tooltip in the DX cluster).

`ionospotter-phase-bench A.cf32 B.cf32` prints the same numbers for a recorded
pair (rp-spike pair or `[record]`): summary lines in time for MVDR and MRC
side by side, the groups, the stations, the measured lag and the CPU.

## The better antenna, Auto and the measured gain (2026-12-05)

Dan, 2026-12-05: "aby byla efektivní, nebyla kontraproduktivní" — phasing
must be effective and never counter-productive, and the page must say
plainly whether it pays. What came of it was judged on the air: P6, closed
2026-12-23 (Dan) on hra3's 7 days, +0.19 … +1.65 dB over the better
antenna on all eight bands ("Phases, each with its gate"). A week on the
air with a TX antenna on IN1 and a wideband RX loop on IN2 showed where
the first design lost; each point below is one of those places and what
replaced it. The constants are in `combiner.c`, each with the measurement
it came from.

### The reference antenna

Everything the combiner did not steer on a station was **antenna A**,
whatever A heard: the channels where nobody is held yet (the weakest
stations, before a decoder locks) and the band's own IQ. With the better
antenna on IN2 that is the worse half of the band.

Now it is `e_ref`, the antenna the band's stations are better on:

- each update, the median over the steered channels of the station's power
  on B against A (10·log10(λ|v_B|² / λ|v_A|²)), from updates that hold at
  least 3 stations (`REF_MIN_N`), averaged over 30 s (`REF_TC_S`), used
  after 10 s of them (`REF_MIN_S`);
- per noise group, plus that group's noise on A against B: the stations'
  SNR on B against A there. Past +1 dB the group's reference is B, past
  −1 dB it is A (`REF_HYST_DB`); in between it stays. Nothing learnt: A;
- a group that itself holds 3 stations goes by its own median (an FT8
  window can prefer the other antenna than the band's CW stations — 30 m,
  2026-11-26: CW alike on both, the FT8 window 40 messages on B against 27
  on A), until 600 s without (`REF_IDLE_S`);
- a channel keeps its reference while it holds a station, layer 2 or a
  measurement, and takes the group's when it is empty.

With a correlated noise the unsteered weight is the reference antenna's
canceller (what that antenna hears kept at its gain, what dominates the
quiet channels taken out). Reference B is scaled by √(R_n,aa / R_n,bb): the
floor stays A's.

### The gate

A signal sample was one standing `gate_db` over the group's noise **summed
over both antennas**. An antenna whose floor lies 10 dB under the other's
never passed it — its stations taught R_s nothing. Now a sample passes on
either antenna against its own noise (|a|²/R_n,aa or |b|²/R_n,bb over the
gate), or on both together (the sum of the two over 1.5 × the gate,
`SUM_REL`: as rare in noise alone as the one-antenna test, and it takes a
station 3 dB on each). The quiet channels of a group are picked the same
way, each antenna against its own noise, and the diagonal loading is each
antenna's own (0.1 % of its noise, not of the trace: the trace's loading
halved the weight of an antenna 30 dB quieter).

### Mode Auto

MVDR on a diffuse noise is the trap: the noise of every direction leaves a
weak group correlation that wanders past the old 0.3 for seconds, MVDR
"cancels" it, and the stations lose (80 m, 2026-12-05: |γ|² 0.31, MVDR
3.4 dB under the better antenna). MRC never nulls, and loses where a real
interferer sits (40 m, 7053–7077 kHz).

`[phase] mode=auto` (the default for a config without the key; an explicit
`mode=mrc` stays MRC) is MRC, and a group's noise is taken as one source —
its correlation used: a null — only once its coherence held **0.4 for 2 s**
(`COH_ON`, `COH_ON_S`), until it falls under 0.3 (`COH_MIN`). Layer 2's own
spaces (another station on the frequency) are used the same way from 0.4.
The proposal said 0.5 for 10 s; the bench below chose: FT8 messages / CW v4
calls over eight pairs — 0.5 / 10 s 1253 / 35, 0.5 / 2 s 1265 / 35,
0.4 / 2 s 1276 / 36 (an interferer that comes and goes by the quarter
minute is gone before 10 s are over).

MVDR, MRC, Fixed, A and B stay as they were, for trying things out.
`SKIM_PHASE_AUTO` is the enum's last (5, after the five of before). The
engine's own default stays MVDR (`skim_combiner_config_default`, taken
where no `SkimCombinerConfig` is given); the product's Auto comes from
`config.c`.

### Never below the better antenna

Per channel, only in the adaptive modes and never over a hand-set weight:

- **by the estimates**: a weight that leaves the noise's correlation out
  (no null) and that its own estimates (λ, v, R_n) put under one antenna
  alone gives way to that antenna, the same update;
- **by the measurement**: antenna A alone and antenna B alone are two of
  the weights whose output is measured on the station's keying, and the
  channel takes one of them as soon as it measures best ("The contest"
  below). chan_info `guard`, status `guarded` = the channels on one
  antenna by that.

Until 2026-12-09 the second was a guard of its own: the output measured
1 dB under the better antenna for 5 s put the channel on that antenna for
60 s, then the weight was tried again. It acted on a measurement that read
a lost 2.6 dB as +0.7 … −0.4 (below), late, and its 60 s were blind — on
the recorded pairs the channels it held on B alone lost a median 1.7 dB.

### The band's own IQ: two sets of coefficients

The band-level combination feeds two kinds of listener, and they want
different things (`skim_combiner_band_coef` / `skim_combiner_digi_coef`,
`phase_bc` holds both, `headless_main.c` makes each only while someone
takes it, and one when they are identical):

- **the waterfall and its sound**: in MRC and Auto the channel's own
  weight — a station stands in the picture as it is decoded;
- **FT8/FT4, JS8, WSPR, JTTY**: never a station's weight. An FT8 window
  holds several senders a channel, each from its own direction; a weight
  steered on the loudest takes the others down, and one that changes every
  second marks every signal it carries. Eight pairs, 2026-12-05: the
  per-station weights decoded 2–5 % FEWER messages than one antenna alone
  on 160 and 80 m. They get the reference antenna, and its canceller only
  where the group's noise is one source.

### Measured on the keying

The three shadow SNR meters each keep their own floor, peak and history,
and on a station that comes and goes they part by dBs: G read +1.5 dB on
bands where nothing was gained. The number the page leads with is
measured with no model in it (`skim_combiner_mark`, chan_info `meas_*`):

- the channel's CW decoder says which samples were key-down (p ≥ 0.75) and
  which key-up (p ≤ 0.25); on those very samples the power of A, of B and
  of the output Y is summed; (mark − space) / space is each one's SNR;
- a key-up sample counts for the noise only **clear of a key edge**:
  20 ms after the last sample that was no space and as long before the
  next (`SPACE_GUARD_S`; the channel filter rings past a key-up, and the
  decoder's edge is a frame early or late), and within 4 × the running
  mean of the spaces that counted (`SPACE_TRIM`);
- an update's sums are a tick, 32 of them kept (`NTICK`) — the 2×2
  covariances of A and B over its marks and over its clear spaces, the
  output's power over each, the coefficients' means and second moments
  while they ramped, and how the weight was made (`Tick` in combiner.c,
  what "The contest" and "What a spot says" below read); the channel's
  number is the ticks summed by their age (exp(−age / 10 s), `MEAS_TC_S`), told
  from 1 s of marks and 0.5 s of clear spaces, only where the best of the
  three reaches −6 dB;
- **meas_gain** = SNR_Y − max(SNR_A, SNR_B), **meas_gain_a** = SNR_Y −
  SNR_A, **meas_ab** = SNR_B − SNR_A; the band's medians over the stations
  measured in status.json `phase.meas_db`, `meas_a_db`, `meas_b_db`,
  `meas_ab_db`, `meas_n`, `meas_lost` (the share measured 0.5 dB or more
  under the better antenna).

Gate `phase`: five stations, +3.0 and +1.0 dB true — read +2.99, +3.27,
+2.88, +0.88, +0.80. Until 2026-12-09 it read +2.0 … +2.3 for +3.0: every
key-up sample counted that passed the trim, an update counted only if it
held 25 marks AND 25 spaces, and each such update weighed the same. The
spaces that got in were the ones beside the edges, the station's own tail
in them, and the SNRs were squeezed: one 160 m station measured 14.4 dB
on A where the same marks and spaces summed directly say 18.6, and a
combination truly 2.6 dB under the better antenna read +0.7 … −0.4.

What is left of a bias, towards the output at the edge of copy: the
decoder heard Y, so the marks it found are the ones Y carried; a station
on the edge reads a little in Y's favour.

CW stations only (v2, v3, v4 give `mark_prob`); a band with no CW held has
no measured number, and the page says so instead of showing an estimate as
one. The spots' Φ dB carries a `meas` flag when it is the measured one.

### The watchdog

`phase_watch_tick` (headless_main.c, the main loop): a band in an adaptive
mode whose measured gain, over 600 measured seconds with 3 stations or
more each (`WATCH_S`, `WATCH_MIN_N`), averages −0.5 dB or worse
(`WATCH_BAD_DB`) runs on the better antenna alone for 30 minutes
(`WATCH_HOLD_S`; the better one by `meas_ab`), then phased again. Not
while a manager tries a mode from the waterfall, not while B is missing; a
manager's change clears it. status.json `phase.watchdog` {ant, until,
gain_db}; Status says "Φ → IN2 alone" with the reason; the history marks
the minutes (flag 4, `held`).

### The verdict

`<state>/phase-<band>.bin` is version 2: 14 summary series a row (the
measured ones added: `meas_db`, `meas_a_db`, `meas_b_db`, `meas_lost`,
`meas_n`, `ref_b`); a version-1 file is carried over (`carry_v1`), the new
series empty. `GET /api/phase_hist?verdict=1&hours=168` gives each phased
band's means over the window (the minutes in modes A or B and with B
missing left out) and the minutes the watchdog held it. Statistics →
Phasing leads with that table: measured hours, the gain over the better
antenna, over IN1, over IN2, and one sentence — it pays / nothing either
way / it costs — against what a phased band costs (a second receiver of
the board, about twice the band's CPU). Where it does not pay, a manager's
button sets that band's antenna column in Settings → Bands & modes to the
better antenna, unsaved.

### The waterfall

- **Φ is one number**: the measured gain over the better antenna ("Φ
  +1.3 dB": green from +0.5, red from −0.5, grey between; smoothed over the
  status polls, 3 stations at least), "Φ → B" while the watchdog holds,
  "try" while a manager's change from the panel is on, ✎N for N channels
  with a hand-set weight.
- **The monitor Σ | A | B** beside it: what THIS viewer sees and hears —
  the combination as it is decoded, or one antenna alone. `src=s|a|b` on
  `/ws/waterfall`; `waterfall.c` keeps a picture per source and band
  (`skim_hd_waterfall_push3`, computed only while someone asks for it) and
  answers `{"type":"src","band":N,"src":"a"}` where the new rows begin.
  Never the decoding, never another viewer. Holding the A or B key is a
  quick listen; a coloured edge and a badge mark one antenna's rows. This
  is how antennas are compared by ear — "Φ is a sign, not a switch" (Dan,
  2026-12-04) holds.
- **The panel** floats over the waterfall in three layers: for everyone the
  tuned station on A, on B and combined (three bars, dB in 500 Hz: measured
  on its keying, else the combiner's estimate, said which); for a manager a
  try of Auto / MRC / MVDR on this band (it changes the decoding while the
  band is watched, then goes back — labelled TRY — with the link to the
  setting); folded, the expert's Fixed weight, the memories and the phasor
  ("Find the null" = the weight that takes the most out of the band's
  noise now, offered from coherence 0.3; a click in the phasor needs "edit
  by a click" ticked).
- **The Φ line** defaults to the gain: thick where it is measured, thin
  where it is the estimate; the interference line is not offered while no
  null can exist (MRC, or Auto with none steered).

How the pages were looked at (2026-12-05): headless Chromium driven over
its DevTools port against the simulated board as `tests/rp-two-ip.sh`
starts it — Status, the waterfall's bar, panel and monitor, Statistics →
Phasing, the Settings panes. The simulated board plays noise only, so the
measured numbers were put into the JSON the page fetched. Not tried there:
the sound, dragging the panel, a phone's width.

### The standing bench: counted in calls

`tools/phase-calls-bench.sh BUILDDIR PAIRDIR [OUTDIR]` replays every
recorded pair of a directory as antenna A alone, antenna B alone and
phased in each mode through the whole CW pipeline, and the band's own IQ
of each through the FT8 decoder (`SKIM_REPLAY_PHASE`, `SKIM_REPLAY_BAND_OUT`;
`ENGINES`, `MODES`, `JOBS`). It counts what a spotter is for: the calls in
the station table and on the feed, the FT8 senders and messages, and what
each phased mode lost or won against A ∪ B. No SNR meter answers "should
this band be phased"; this does. A change to the combiner is run through
it before it is kept — and through `tools/phase-truth-bench.sh` ("The
truth bench" below), which tells a tenth of a dB where this one tells a
call. `DIGI="window merged"` (the default) adds the two
other ways of `[phase] digital` (below) to the FT8 tables, each run on the
pair as the product runs it (`ionospotter-ft8-replay A.cf32 --b B.cf32
--phase auto --digital window|merged`).

Eight pairs of 3 minutes (rp-f08908, 2026-11-26; 160, 80, 40 and 30 m; CW
v4), 2026-12-05:

| | A alone | B alone | Auto | MVDR | MRC |
|---|---|---|---|---|---|
| CW calls in the table | 36 | 32 | 36 | 37 | 35 |
| CW calls on the feed | 13 | 12 | 15 | 16 | 15 |
| FT8 senders | 356 | 341 | 364 | 362 | 359 |
| FT8 messages | 1254 | 1224 | 1276 | 1275 | 1264 |

FT8 messages by band (A / B / Auto / MVDR / MRC): 160 m 294 / 292 / 291 /
287 / 295; 80 m 654 / 665 / 642 / 621 / 652; 40 m 271 / 218 / 302 / 326 /
276; 30 m 27 / 40 / 31 / 31 / 31. Read: the whole gain is 40 m's
interfered window (MVDR's case, and Auto follows most of it); on 160 and
80 m nothing is gained over one antenna and MVDR costs; on 30 m B alone
beats every combination — the group's own reference did not switch there
in 3 minutes (too few stations steered). The sample is small (24 minutes
of one evening): it ranks the modes, it does not prove a dB.

### FT8, FT4 and JS8 on both antennas: `[phase] digital` (2026-12-05)

The digital modes' combination is the reference antenna (and its
canceller where the group's noise is one source), and the reference is
learnt from the CW stations the decoders hold. An FT8 window holds none,
and it can prefer the other antenna: on 30 m B alone decoded 40 messages
and every combination 31. `[phase] digital` (Settings → Bands & modes,
"FT8, FT4 and JS8 on both antennas"; a restart) is what the digital modes
do about it on a phased band:

- **`combined`** (the default): the combination alone, as before.
- **`window`** (FT8 and FT4; JS8 stays on the combination): each dial
  takes antenna A's and antenna B's IQ through a
  front end of its own beside the combination's
  (`skim_hd_ft8_push_div`), and every cycle the window's stations are
  measured on B against A without a decoder (`src/headless/win_snr.c`):
  bins of 23 Hz over the seconds the stations send, each bin's mean power
  over its own floor — the 20th-percentile bin within ±375 Hz, the floor
  between the stations, as WSJT-X's decoder takes its baseline — and the
  median, over the bins a station holds on either antenna, of
  SNR_B / SNR_A. The pipeline averages the cycles (a quarter of each new
  one) and after three of them, past ±2 dB, gives the window's channels
  that antenna as the digital modes' reference
  (`skim_pipeline_phase_ref_hint` → `skim_combiner_set_digi_ref`; only
  `skim_combiner_digi_coef` takes it, the CW decoders and the waterfall do
  not; inside ±2 dB what it had, first the group's; a window not measured
  for 5 min is forgotten). Cost: two more front ends a dial, about 1.5 %
  of a CPU core each at 96 kHz.
- **`merged`**: … and both antennas are decoded beside the combination
  (three decoder runs a cycle), a message kept once — the same dial,
  cycle and text — with who decoded it (`SkimFt8Decode.src`, `/api/ft8`
  `"src":"sab"`) and its
  best SNR, spotted once; an a-priori decode of one stream is made good by
  a clean one of another. What each stream gave is counted over the cycles
  all three decoded (status.json `ft8.rx[].div`: all, sum, a, b, only_*;
  Statistics → Phasing shows it), so the gain is read off the running
  station, not assumed. JS8 is merged the same way (below).

Measured against the decoder's own SNR of the messages both antennas
decoded (the medians of the cycles): 30 m FT8 +6.8 dB (the decoder +6.5),
40 m FT8 −3.2 (−2.0), 40 m FT4 −2.5 (−2.0), 80 m FT8 +0.9 (+1.0), 80 m FT4
+2.1 (+3.2), 160 m FT8 +1.8 (+1.0): the same sign everywhere, within
1.2 dB; one cycle alone scatters (30 m: 2 to 14 dB with 5 to 11 stations).
Two floors that do not work: the slot's silent gap (the last second of an
FT8 cycle) reads the thermal noise — right on a sparse window (30 m +5.6),
wrong on a full one, where what limits a station is the others (40 m +1.8
where A decodes more, single slots from −14 to +19); and one floor for the
whole window, whose empty top (few stations send above 3 kHz) is the
thermal noise again (40 m −0.2).

FT8 + FT4 messages of the five bands' pairs (3 minutes each; mode Auto,
`ionospotter-ft8-replay --b`):

| | combined | window | merged | A alone | B alone |
|---|---|---|---|---|---|
| 160 m | 288 | 288 | 317 | 294 | 292 |
| 80 m | 649 | 651 | 726 | 654 | 665 |
| 40 m | 308 | 307 | 323 | 271 | 218 |
| 30 m | 31 | 39 | 41 | 27 | 40 |
| 20 m | 9 | 9 | 11 | 8 | 9 |
| all | 1285 | 1294 | 1418 | 1254 | 1224 |

Read: merging gives 10 % more messages than the combination alone (+133),
on every band — on 160 and 80 m from the other antenna's own catch (only
B decoded 16 and 46), on 40 m the canceller's (only the combination 40);
the window's own antenna is 30 m's whole case (31 → 39, B alone 40) and
changes nothing elsewhere. The windows decided B on 30 m FT8 (+6.5 dB),
20 m FT8 (+2.8) and 80 m FT4, A on 40 m (−4.6, −4.1), and stayed with
their group's on 160 m and 80 m FT8 (+1.8, +1.1). Merging costs the FT8
decoders' CPU three times: 76 → 203 s of `ionospotter-ft8d` for the five
bands' 180 s (0.42 → 1.13 of a core; 80 m, the fullest window, 17 → 49 %).

**JS8, merged** (Dan, 2026-12-05: "finish merged decoding for JS8";
`src/headless/js8.c`). A JS8 dial of a band on both antennas takes antenna
A's and antenna B's IQ beside the band's own (`skim_hd_js8_push_div`), each
through a front end and a kept-running `ionospotter-js8d` of its own — the
decoder's soft combining over a dial's earlier periods is a stream's own —
and every period of every submode is decoded three times. A frame is kept
once: the same dial, period, submode, frame (its 12 characters and
transmission bits) and frequency (within 4 tones: a data frame names nobody,
so two stations may send the same one), with who decoded it
(`SkimJs8Decode.src`, `/api/js8` `"src":"sab"`), its best SNR and its best
quality (`merge_frame`). The deep-frame rule (docs/JS8.md) holds across the
streams: a frame deep in one stream and clean in another is clean — its call
confirmed, to the feed; the same deep frame on two or three streams of one
period confirms nothing, because the combination is made of the two antennas
and a false decode of one is the other's too. That still takes another
period, MASTER.SCP or js8-known.tsv. A compound call's two frames may come
from different streams. What each stream gave is counted over the periods
all three decoded (status.json `js8.rx[].div`, FT8's fields and `snr_ba_db`;
Statistics → Phasing, the JS8 table). While antenna B does not come, the
periods are decoded from what came and not counted.

**The counts are kept** (2026-12-08, Dan: yesterday's FT8 table was full,
today's empty — status.json's `div` is counted from the start, and the
service had restarted). Every cycle (FT8/FT4) and period (JS8) all three
streams decoded goes into `<state>/digi-<band>.bin`
(`src/headless/digi_hist.c`): a row a UTC minute for 7 days and a quarter
hour for 90, FT8 + FT4 as one mode and JS8 as the other, its messages by
who decoded them and B − A summed; a row written in place as each cycle
adds to it. `GET /api/phase_hist?digi=1&hours=&end=` sums them over
Statistics' range, status.json's fields; the page's tables read that (the
`div` of status.json only says which bands decode merged, and stands in
while a band has no history). Gate `digi-hist`.

What it gives on JS8 is **not measured on air**: the eight recorded pairs
hold one JS8 frame in 24 minutes — 40 m, G5NGL at −14 dB, a deep frame.
Only antenna A decoded it; the combination did not, so `combined` gives 0
frames there and `merged` 1 (`ionospotter-js8-replay A.cf32 --b B.cf32
--digital merged`, the pair the product's way). FT8's +10 % is the
nearest figure — JS8 normal is the same 8-FSK at the same rate, in a far
emptier window — and no measurement of JS8; the page's count on the
running station is one. The cost is measured: `ionospotter-js8d` 4.7 →
14.1 s of CPU for the pair's 180 s (2.6 → 7.8 % of a core a dial, all four
submodes), two more front ends a dial (about 1.4 % of a core each at
96 kHz), three kept-running helpers a dial instead of one. The js8 gate
has the mechanism on three synthetic streams: a station on all three, one
on each alone, a frame deep on two and clean on the third, the same deep
frame on all three, antenna B missing. The deep-then-clean case is a fake
decoder that answers by the stream's work dir (`div-js8d` in
`src/js8_test.c`: deep in the combination and on A, clean on B), not a
signal: a frame on the edge of decoding (deep at −19 dB, clean at −17,
nothing at −20) is no gate.

**WSPR and JTTY merged** (Dan, 2026-12-09: a tick each, `[phase]
merged_wspr`, `merged_jtty`, off by default, independent of `[phase]
digital`, which leaves them on the combination; Settings → Bands & modes
under the digital modes' choice, "×3" under the mode's tick in the band ×
mode matrix). WSPR: each dial of a merged band captures the combination, A
and B (three `SkimWsprRx` fed the same blocks); the three captures of a
cycle end in the same block and go to the decoder thread as one job
(`pend_flush` in wspr.c) — or with what there is when the next cycle's first
one comes (B missing) — wsprd runs on each, a call once a cycle at its best
SNR; `wspr.rx[].div` counts the cycles all three were decoded in (gate
`wspr`: the combination hears nothing, A one station, B another → both,
counted A alone 1, B alone 1). JTTY: three slots a dial — each its own front
end and `ionospotter-jttyd`, `SKIM_JTTY_MAX_SLOTS` 48 dials × streams — and
a new message joins the group (`Group`, `gid` in jtty.c) of one on another
stream of the dial whose frames overlap (±1 s) and whose tones lie within
20 Hz; `/api/jtty` gives a group once (the copy with the most text, src "SAB" =
who decoded it), a call is spotted once (the fold), and a one-frame call is
confirmed only by another transmission — never by the same frame on another
stream; `jtty.rx[].div` counts the transmissions by stream once quiet for
30 s, `cycles` = the minutes the antennas were decoded (gate `jtty`, fake
helpers). Neither is measured on air; their counts live in status.json only
(since the start — not in `digi-<band>.bin`). The `[datalog]` item `phase`
keeps a `digi` line a cycle (the window's measure, the reference, and
merged: the messages by who decoded them; for JS8 a line for each period
that held a frame, `"mode":"JS8"` with its `sub`) beside the combiner's
states and events.

**OHF merged** (Dan, 2026-12-11: "doplň slučování"; `[phase] merged_ohf`,
off by default, a tick beside JTTY's). Unlike JTTY, ONE helper a dial takes
all three streams: `ionospotter-ohfd --streams 3` reads framed chunks
("OHF" + the stream + a count + samples; "OHJ" = that stream jumped on, a
fresh receiver for it), runs a receiver a stream and groups their bursts —
the same header (call, seq, gear, beacon, rv) within 3 s of the streams'
clocks, a headerless one by time and carrier — flushed 3 s after the first
stream reported it; the B line carries three masks (detected, header,
payload; bit 0 the combination, 1 A, 2 B) and the best SNR. The payload
goes to the one L2 reader once, so a link's file is put together from the
chunks either antenna heard (gate `ohf-product`: a beacon on A only, a
datagram on all three, a file whose first two chunks only A and the rest
only B heard — three spots, alone A / none / alone B, the file whole). A
spot's `alone` is the header's mask for a beacon or a bare header, the
payload's for a frame or a file; `ohf.rx[].div` counts the bursts by
stream (`cycles` = the minutes all three were fed). Not measured on air;
counted since the start (status.json only). The Deep-SNR beacons (OHFD,
open-hf-2800 0.6; 2026-12-20) ride in the same helper: a scanner a stream,
all three scanned together on the combination's turn (so their windows end
at the same sample), a frame once — call, seq, tier, ±3 Hz, start ±3 s —
at its best SNR, the D line's mask the streams that decoded it, so `alone`
as a burst's; not in `div` (a frame is not a burst).

### A spot an antenna alone gave (2026-12-11)

Dan, 2026-12-11: a spot that exists only because the antennas were decoded
beside the combination is marked. Merged FT8/FT4, JS8 and WSPR (and OHF,
above) hand the spot callback `alone` — bit 0 A, bit 1 B: the antennas that
decoded it, where the combination decoded the cycle and has not the
message. For the bits to be whole, ft8.c and js8.c hold such a spot
(`held`, `held_due`) until the streams of its cycle that came have ended —
an antenna that gives nothing never comes — or a minute (FT8/FT4), two
(JS8) have passed (`HELD_MAX_MS`); a spot the combination gave goes out at
once, as before. WSPR decodes a cycle as one job, so its call's `by` says
it. JTTY has none: a message grows on each stream on its own, and no moment
says the combination will not have it.

It travels as `SkimHdSpot.alone`: /api/spots `alone` ("a", "b", "ab"),
spots.tsv's 9th field a second word (`…,a`), status.json's band `alone`
{FT8, FT4, JS8, WSPR, OHF} (counted since the start); the DX cluster draws
a mast and the letter at the message's right end (`aloneIcon` in dxc.js);
Statistics → Phasing's head sums CW's mean gain, the messages merging
added and these spots (`phaseSummary` in app.js). The IonoSpotter Panorama
gets it too: SkimUpSpot `alone` (uplink_proto.c: "a", "b" or "ab",
anything else dropped on parse), merge.c's entry with its first spotter's
(as its numbers) and each reporter's, "A alone" in server-app.js's +N
palette. Gates `ft8`, `js8`, `wspr`, `spotlog`, `server-uplink`,
`server-merge`.

Holding a spot until its cycle is over moves when it goes out, not how
often. How often each destination gets a station again is the manual's
table (MANUAL.md "How often a spot goes out"), kept in step with the
code's constants — `RBN_RESPOT_S` (pipeline.c), the decoders'
`SKIM_*_FOLD_S`, PSK Reporter's timer: a change to one of them changes the
table.

## Numbers that are true, weights that are judged (2026-12-09)

Dan, 2026-12-09: "v DX clusteru hlásí poměr 95|5, ale na S-metru ve Fast
RX je druhá anténa slabší o 3 S"; "zahlédl jsem i hodnotu, která měla
větší procenta vlevo, ale proužek ukazoval doprava"; "zda hodnota
neukazuje nějaký okamžitý krátkodobý stav namísto průměru na jednotlivých
částech (dit, dah) nosné" — and the aim: "zdokonalit algoritmus, aby
ukazoval pravdu a efektivně fázoval". An audit of the combiner, of what
the spots are told and of the pages, on the recorded pairs and on 23 381
spots of the live station.

### What was wrong

- **A spot's three numbers came from three estimators at three moments.**
  Φ dB was the channel's 10-s measurement or the weight's estimate; A↔B
  the measurement, else the power gate's R_s (τ 1 s), else the meters;
  A|B % the weight the output was *heading for* when the spot was written
  times that R_s. Live, 8.9 % of the spots had A|B % on one side and the
  bar on the other; on the recorded pairs 7.8 %. The live station's
  datalog of 2026-12-08/09 (0.14.1, two nights, 1918 CW spots of phased
  bands): 13.0 % contradicting themselves — 16 % of those measured and
  combined by MRC, 35 % of those with a null; of the 1117 measured MRC
  spots a third read 95|5 or more, 188 of them for a station the two
  antennas heard within 6 dB of each other (MRC's share at 6 dB is
  80|20). One of them, 80 m: B − A +2.4 dB, A|B 99|1.
- **A|B % was a share of power.** Under MRC that is SNR_A² : SNR_B² ("MRC
  squares it"): 95|5 for a station heard 6.4 dB better on A.
- **The measured numbers were squeezed** ("Measured on the keying": the
  spaces beside the key edges, an update a vote).
- **Layer 2 was judged on its own estimate**, against layer 1 alone:
  with a correlation of the spaces that was a burst's or the station's own
  tail its MVDR weight ran 2 … 7 dB under the better antenna for a quarter
  minute; the guard by the estimates did not look at a weight with a null.
- **The guard by the measurement** came late and held blind ("Never
  below the better antenna").
- **A channel's own noise is not its group's**: 8 … 23 dB over it in some
  channels (a carrier on one antenna, a neighbour's splatter). R_s − R_n
  with the group's R_n then takes that for the station.
- **Fast RX's S-meter rows are levels**, the DX cluster's columns are
  signal over noise: a receive loop lies 10 … 20 dB under a full-size
  antenna, noise and station alike ("What the pages show" below).

### The contest

Five weights a channel, made at each update and frozen until the next:
antenna **A alone**, antenna **B alone**, **layer 1's** (the power gate's
station against the group's noise), and two from the keyed window (the
ticks of the last `hold_s`, summed with exp(−age / `tc2_s`), from 0.3 s of
marks and of clear spaces, `L2_MIN_S`): the window's signature against the
channel's OWN noise taken as independent between the antennas (**MRC2**),
and with that noise's correlation (**MVDR2**: in mode MVDR always, in Auto
where it is 0.4 coherent, in MRC never). Neither of the two is offered
under the better antenna on its own numbers.

Each update, the marks and the clear spaces of the tick that just ended go
through all five as they stood BEFORE it (`cw[]`, `sc_pm`, `sc_ps`): what
each would have given on samples it has not seen. The sums decay with 4 s
(`SCORE_TC_S`) and count from 0.4 s of marks and of spaces
(`SCORE_MIN_S`). The channel moves to another candidate only where that
one measured 0.3 dB better than the one in use (`SCORE_HYST`); too weak to
tell (the one in use under −6 dB): layer 1's. chan_info `layer2` = MRC2 or
MVDR2 is in use, `guard` = one antenna alone is.

Why out of sample: a weight fitted to a window always wins on that window
— the old test of layer 2 was that. Why the two antennas are candidates:
"never below the better antenna" is then a measurement of the last
seconds and ends when it stops being true, not after a fixed time.

### What a spot says

One measurement for Φ dB, A↔B, A|B %, the phase and what combined it
(`skim_combiner_keyed`, `phase_fill` in pipeline.c):

- **the marks**: the channel's ticks of the station's own word — the
  evidence extractor gives its keyed time (`SkimCallevSpot.t0`, `t1`); the
  text path has none and takes the last 8 s — and the channel's other
  marks within 24 s that carry the **same signature**: a tick whose signal
  (both antennas, each over its own noise) lies by 85 % along the
  window's principal direction (`KEYED_SAME`). That is the station's
  transmission, an average over its dits and dahs, and not the station it
  answers on the same frequency, whose amplitude and phase on B against A
  are its own. A station that happens to share the signature is heard by
  the two antennas alike and changes nothing read here;
- **the noise**: the channel's clear spaces of that window and, while
  they are under 1.5 s, of the seconds around it, the nearest first
  (`KEYED_NOISE_S`): a word holds a second of marks and a few frames of
  clear space;
- **the output's noise**: that noise through the coefficients that were
  in effect under each mark (a tick keeps their means and second moments
  along the ramp) — the output's own key-up of another second went through
  another weight;
- **A|B %** = each antenna's part of the station's *signal* in the
  output, the two adding up to it: A's |ca|²·S_aa + Re(ca·cb*·S_ab), B's
  |cb|²·S_bb + the same cross term, tick by tick with that tick's
  coefficients. Under MRC that is SNR_A : SNR_B — 50|50 where the antennas
  hear it alike, 80|20 at 6 dB, 95|5 at 12.8 dB, the 12.8 dB the bar
  draws;
- its channel, else the neighbour that held more of it; no keyed
  measurement: the channel's 10 s; none either (RTTY, a station no decoder
  held): the weight's estimate, and the page draws it as one (`meas`
  false: fainter, slanted).

### What the pages show

- **DX cluster**: A|B % and Φ dB slanted and fainter where they are the
  estimate (the cell's class `est`, a spot's `meas` false — dxc.js); the
  tips say what was measured and that the two parts add in voltage; A↔B's
  head says "signal over each antenna's own noise, not the level an
  S-meter shows".
- **Fast RX's S-meter**: the two rows stand on ONE noise floor — each
  antenna's passband level with its noise taken to the output's (the
  board's `na`, `nb`, `ny`): they part by how much better one antenna
  HEARS the station, which is what A↔B and A|B % say; the level at each
  input is in the tip. Before, a loop 12 dB down in level and equal in SNR
  read two S-units "weaker". The board's own weights for a fast receiver
  (agent, spectra 20 × a second) are another estimator and were not
  touched (its gain's split, the refusal and the pulse rule came on
  2026-12-15, agent 0.11 — "Combining and cancelling", Fast RX).

The manual's DX cluster screenshot was retaken for this on 2026-12-13
from hra3 (headless Chromium driven by the puppeteer-core that ships
inside Vitis there, `~/Xilinx/2025.2/Vitis/ide/browser-app/lnx64/
node_modules`; Statistics → Phasing again on 2026-12-23); its Fast RX one
(`docs/manual/fastrx.png`, 2026-12-08) is from before these rows and
before "+2.9 ⊘+1.9".

### The truth bench

`tools/phase-truth-bench.sh BUILDDIR PAIRDIR [OUTDIR]`, tables by
`tools/phase-truth-sum.py OUTDIR…` (several runs on the first's
transmissions; `--losers`, `--all`). A replay with `SKIM_DUMP_PHASE=DIR`
writes every channel's samples of A, B and the output with the
coefficients and the decoder's marks, the combiner's numbers after each
update and what every station report was told;
`ionospotter-phase-truth DIR` needs none of the combiner's estimates: it
finds the keying itself — each antenna's power over its own floor, the two
summed, nothing of the output or the weights in it — and measures A, B
and the output on the same samples, a transmission (marks no more than
0.7 s apart) at a time: `g_y` = the output over the better antenna, and
what one fixed weight for the whole transmission would have given
(`g_mrc`, `g_opt`). A station report is set beside the transmission keyed
when it was read (the latest in its channel ± 1 in the 4 s before it).
`phase-calls-bench.sh` counts what a spotter is for and cannot tell 35
calls from 36; this one says where the dB went.

Ten pairs of 3 minutes (the eight of the calls bench and two more of 160
and 40 m; rp-f08908, 2026-11-26), CW v4, mode Auto: 648 CW transmissions
the decoder held, the better antenna 3 … 32 dB over the noise in the
channel.

| the output over the better antenna | main 9ccfdbe | 2026-12-09 |
|---|---|---|
| median | +0.48 dB | +0.67 dB |
| mean (each within ±10 dB) | +0.29 dB | +0.69 dB |
| 0.5 dB or more under it | 17.6 % | 9.6 % |
| 1 dB or more under it | 10.6 % | 5.9 % |
| 3 dB or more under it | 5.2 % | 3.4 % |
| 1 dB or more over it | 32.4 % | 38.4 % |

One fixed MRC weight a transmission, known in advance, would give a median
+0.72 dB: what there is to gain on these antennas is being gained, and
the rest of the work was not to lose. By class, median / share 0.5 dB
under (before → now): B − A under 1 dB +1.85 / 6 % → +2.20 / 5 %; B − A
over 10 dB −0.11 / 34 % → 0.00 / 14 % (one antenna is all there is: the
contest puts the channel on it); 20 m +0.05 / 29 % → +0.33 / 5 %; 10 m
+0.46 / 17 % → +1.43 / 6 %; 30 m +2.34 → +5.45 (an interferer in the
stations' own channels); the transmissions combined with a null, all
bands: 46 at a median +0.3 dB and 39 % of them losing → 57 at +3.4 dB and
7 %; those steered by their decoder: 115 at 0.0 dB and 32 % losing → 278
at +1.0 dB and 3 %; transmissions under 1 s of marks +0.39 / 16 % →
+0.66 / 6 %. Not better:
160 m (+0.04 → +0.01, nothing to gain there), the weakest (3 … 10 dB:
+0.97 / 11 % → +1.09 / 13 %, 116 transmissions), and one channel of 15 m
that holds a steady carrier on both antennas and something keyed on B
(30 % losing before and after; the decoder calls all of it a mark).

What the numbers say against the truth:

| | main 9ccfdbe | 2026-12-09 |
|---|---|---|
| the channel's measured gain at a transmission's end, \|error\| median / 90 % | 0.37 / 1.88 dB | 0.27 / 1.49 dB |
| … its B − A | 0.92 / 4.04 dB | 0.73 / 3.83 dB |
| a report's A\|B % (A's part), points | 13.3 / 34.1 | 5.6 / 22.3 |
| a report's Φ dB | 0.66 / 2.59 dB | 0.57 / 2.30 dB |
| a report's B − A | 1.15 / 4.62 dB | 1.34 / 6.12 dB |
| … naming the wrong antenna better (both past 1 dB) | 4.1 % | 5.1 % |
| a report with A\|B % on one side and B − A on the other | 7.8 % | 0.9 % |

(Reports: the text extractor's, about 1100 a run, 700 with a transmission
and a held station; the evidence extractor gives 13 in these thirty
minutes.) A report's B − A did not get nearer the truth: it is no longer
squeezed towards 0 (it read 0.7 dB short where the antennas differ by
3 … 10 dB) and scatters a little more. Windows of 2 … 30 s, with and without the same-signature
reach, all land within 1.1 … 1.6 dB median: what is left is not the
window. Where a strong, clean station reads 6 dB off, every window agrees
with every other and disagrees with the truth — the bench takes the noise
from the frames clear of ANY keying, the combiner from this station's
key-up, in which another station on the frequency is noise. For the
decoder the second is the one that matters.

The calls bench (eight pairs, above), main 9ccfdbe → 2026-12-09, both run
the same day:

| | A alone | B alone | Auto | MVDR | MRC |
|---|---|---|---|---|---|
| CW calls in the table | 36 → 36 | 32 → 32 | 36 → 35 | 37 → 36 | 35 → 35 |
| CW calls on the feed | 13 → 13 | 12 → 12 | 15 → 15 | 16 → 15 | 15 → 15 |
| FT8 messages | 1254 → 1254 | 1224 → 1224 | 1276 → 1277 | 1274 → 1276 | 1264 → 1263 |

Nothing in it moved by more than its own noise. The call Auto and MVDR
no longer find is E3WMS on 80 m, which neither antenna alone read (a bust,
most likely); on 160 m B3WSNN became B3WSN. The digital modes were not the
subject (their coefficients are never a station's weight).

**The live pairs.** hra3's own recordings (`[record]` of its phased 10 and
15 m: 2026-12-07 06:40 … 08:00Z, the sunrise with its PV-like interferer,
and 12-08 15:39 … 17:00Z; eight files), main 9ccfdbe → 2026-12-09, 28 770 CW
transmissions the decoder held:

| the output over the better antenna | main 9ccfdbe | 2026-12-09 |
|---|---|---|
| median | +0.27 dB | +0.28 dB |
| mean (each within ±10 dB) | +0.15 dB | +0.29 dB |
| 0.5 dB or more under it | 10.8 % | 8.1 % |
| 1 dB or more under it | 5.9 % | 3.5 % |
| 3 dB or more under it | 2.5 % | 1.1 % |
| 1 dB or more over it | 14.3 % | 14.7 % |

One fixed MRC weight a transmission would give +0.30: these antennas,
on these bands, have little to give — the work here is not to lose it.
Every class the same or better (B − A over 10 dB −0.15 / 29 % → 0.00 /
23 %, 6 … 10 dB −0.02 / 16 % → 0.00 / 9 %, 15 m 16 % → 11 % losing, the
transmissions with 3 … 8 s of marks 17 % → 14 %); steered by their
decoder 2848 at −0.15 dB and 40 % losing → 8251 at +0.30 dB and 8 %; with
a null 7983 at +0.18 / 18 % → 5639 at +0.28 / 11 %. The measured gain at
a transmission's end is off by 0.27 dB median (0.30 before). Where the
contest leaves a channel on one antenna (A 661 → 3797 transmissions) it
is on the right one: one MRC weight would give it −0.01 dB median. The
worst losses left (−17 … −28 dB) are channels with something keyed on
one antenna only — on 15 m every 2.5 s, 0.9 s on, the other antenna 20 dB
lower: local pulses the combination keeps out, not a station lost.
On the way the plain 0.25-s ramp read +0.24 / +0.24 here (the median
under main's): the same weight's jitter, let through on every update —
hence `RAMP_SAME` (Continuity, above).

### Tried, and what is open

- `SCORE_TC_S` 2 and 6 s, `SCORE_HYST` 0.1 and 0.6 dB: the truth bench
  within ±0.05 dB of the median and the mean. With each of them, and with
  the space guard at 12 and 32 ms, the calls bench gave 35 … 36 calls in
  the table and 14 … 15 on the feed in Auto — the constants are not on an
  edge, and one call is that bench's noise.
- The contest without the two single antennas: no difference that can be
  measured on these pairs (layer 1 and MRC2 already fall back to the
  better antenna on their own numbers). Kept, for the reason given.
- A choice kept for `hold_s` without fresh marks: it deadlocks on the
  wrong antenna when the station comes back from another direction. The
  score decays with 4 s instead and the channel is on layer 1 until 0.4 s
  of the next transmission are in.
- **Not done — layer 1 against the channel's own floor** (a minimum
  statistic a channel in place of the group's R_n where the two differ by
  6 dB or more, so a steady carrier is noise). It would serve the stations
  no decoder holds yet, and these pairs cannot judge it: of 9259 keyed
  things in the CW parts that no decoder held, 8195 began in a second in
  which 12 channels or more did (broadband pulses on 160 and 80 m every
  8 … 20 s — `phase-truth-sum.py --all`); keyed as CW, narrow and never
  judged: six. More recorded pairs first (`[record]` of a phased band,
  other evenings, a contest).
- The truth tool's `snr_y` reads nothing (−99) where the weight changes
  within 2 s of a transmission and a carrier stands in the channel: the
  output's "noise" then holds two weights' worth of it.

## Combining and cancelling (2026-12-13)

Dan posted the panel of a 40 m station — A (TX ANT) 13.3 dB, B (RX Loop)
5.9 dB, Σ 28.9 dB in 500 Hz, "+15.7 dB over the better antenna" — and was
told by people who know arrays that this cannot be: two channels with
uncorrelated noise give at most 3 dB (S +6 dB, N +3 dB). They are right for
uncorrelated noise, and the page did not say which kind of gain it showed.

**The bound.** With independent noise the best weight (MRC) gives the sum
of the two SNRs: (SNR_A + SNR_B) / max(SNR_A, SNR_B) over the better
antenna — +3.0 dB where both hear the station alike, +1.0 dB at 6 dB
apart, and +0.7 dB for 13.3 against 5.9 dB. Beyond it a weight can only
gain where the two antennas' noise is one source (coherence |γ|² near 1):
the weight then subtracts it, a canceller (MFJ-1026, the NCC-2) rather
than combining. In the screenshot the weight was "B, and A × 0.26 at 84°"
with "a null in 100 % of the band": the RX loop as a noise reference for
the TX antenna. For +15.7 dB the noise in that channel had to be
|γ|² ≈ 0.94–0.99 coherent — A's floor dominated by about 15 dB by a local
source the loop hears too. Half an hour later 40 m read |γ|² 0.21, no
null, +0.55 dB.

**What the page says now** (`SkimCombinerSplit`, `skim_combiner_split`):
a measured gain is taken apart into

- `div_db` — combining: the gain, but never more than `bound_db`, the
  independent-noise bound above, from the same measurement's SNR_A and
  SNR_B;
- `canc_db` — the rest: noise both antennas hear alike, cancelled; with
  `ncoh`, the measured |γ|² of the noise in the same spaces;
- `best_db` — what the best one weight gives on the same marks and
  spaces: the largest eigenvalue of R_n⁻¹·R_s (R_s = marks − noise, made
  positive semi-definite), over the better antenna. A fixed weight's
  measured SNR can never exceed it; a reading over it by more than
  `P2_MEAS_OVER_DB` (1 dB, phase2x2.h) compared marks and noise through different weights
  or different noise, and is **no measurement**: the channel's `meas` and a
  spot's keyed reading are dropped (the page then shows the estimate, a spot
  takes the channel's last ten seconds or the estimate).

The panel splits Σ's bar (the cancelled part striped) and writes "= +0.7
combining (…) + +15.0 cancelled: noise both antennas hear alike (|γ|² …)";
the band's line and Φ's tip add how many stations had noise cancelled
(status.json `meas_div_db`, `meas_canc_db`, `meas_canc_n`; /api/phase's
`chan.meas` `div_db` … `ncoh`; the datalog's channel `meas_canc_db`,
`meas_best_db`, `meas_ncoh`). The DX cluster takes a spot apart from its
own Φ dB and A↔B (the bound needs only B − A): where part of it was
cancelled the cell reads "+2.9 ⊘+1.9" — the combining part, then after ⊘
in amber the cancelled one (2026-12-14, Dan; dotted underline before) —
and its tip says the same in short lines.

**The spot that was not a measurement.** The truth bench (eight 3-minute
pairs, 555 station reports measured on their keying, the text extractor)
held one report under MVDR, K4PN on 160 m: +16.6 dB over the better
antenna for a transmission that had **−9.0**. Its window's marks on A and
on B stood under the noise of the seconds around: both SNRs fell to
`MEAS_EPS` (−17 dB; `P2_MEAS_EPS` in phase2x2.h since), B − A read 0.00,
and the output's SNR + 17 dB became the "gain". The best weight on those
samples gives nothing, so the report is refused now; it reads −0.5 dB from
the channel's last seconds. The largest over-report of the bench fell
from +24.5 to +10.2 dB; the rest unchanged (|err| median 0.52 dB, p90
1.91).

**The −9 dB was true** (2026-12-14). Taken frame by frame (the dump's
coefficients, A, B and the output a quarter second at a time), K4PN's
channel ran MRC (B against A at 54°, measured +0.9 … +1.2 dB) until a
broadband pulse — 0.5 s, 18 dB over the floor on both antennas alike;
on 160 and 80 m one every 8–20 s — made the group's noise "one source":
its coherence stayed over `COH_ON` for the 2 s Auto waits, Auto put a null
on it (MVDR, 143°) a quarter second before his call, the null took part
of his signal with it, and B's noise came in 7 dB over the spaces before.
At 49 s the coherence fell and MRC came back. The reports read about 0
because the text extractor measures the last 8 s: MRC's good seconds and
the null's bad ones together. The truth bench says now how far a
transmission's weight moved over it and the 2 s before (`wchg`, the
largest 1 − |w₀ᴴw|² / (|w₀|²·|w|²); phase-truth-sum.py splits steady /
moved / turned): on the short pairs 154 of 631 moved by 0.1 or more,
21 % of them under −0.5 dB (steady ones 6 %), 6.5 % under −3 dB (2.3 %).

**A pulse teaches the noise nothing** (`PULSE_REL`, `PULSE_MAX_S`): a
tick in which the group's quiet channels stand together 6 dB over their
averaged noise (A and B each against its own) leaves the group's noise
and coherence as they were, up to 3 s in a row — a noise that stays is
the noise, 3 s later. K4PN −9.0 → −6.8 dB (the rest is the channel's
weight, made for the station before him). Ten short pairs, 631
transmissions: median +0.67 either way, mean +0.69 → +0.71, under −1 dB
5.7 → 4.9 %, under −3 dB 3.3 → 3.2 %; 160 m under −0.5 dB 15 → 8 %. The
reports: gain |err| median 0.57 → 0.54 dB, A's part 5.8 → 4.9 points.
hra3's sunrise pairs (7347 transmissions, an interferer that stays):
unchanged — median +0.00, mean +0.11, under −1 dB 7.3 → 7.2 %, the
reports' gain |err| median 0.50 → 0.42 dB. Gate `phase`: pulses 20 dB over a weak noise of the
same source (|γ|² 0.33) held Auto's null on all along; now MRC — and an
interferer that comes to stay is still nulled.

**Tried and not taken**: a keyed channel holding its layer-1 weight until
a new one that points elsewhere (by 0.1) measured 0.3 dB better, as the
contest's candidates are. K4PN −2.9 dB, but the short pairs got worse:
under −3 dB 3.3 → 4.0 %, median +0.63 — the weight held is more often the
stale one (another station's) than the new one is wrong.

**Tried and not taken**: the output's noise in a spot's measurement
measured (its own power in the spaces) instead of A's and B's noise through
the coefficients (wᴴ·R_n·w) — the suspect under a null, as a difference of
two large numbers. On a steady synthetic interferer both read the truth
within 1.5 dB; on the pairs the model was a little better (|err| median
0.52 vs 0.56 dB, bias +0.06 vs +0.12). Kept as it was.

**On the air.** hra3's sunrise pairs (2026-12-09, 12-10, 12-12 15 m and
12-09 10 m, 20 min each, the inverter-like interferer coherent on both
antennas; 7347 CW transmissions): the best one fixed weight on a
transmission's own samples gave more than +3 dB over the better antenna
for 635 of the 18 945 transmissions both antennas heard at 0 dB or more,
more than +6 dB for 226, up to +12.7 dB (15 m, A 10.7 and B 10.1 dB) —
the bound broken where the noise is one source, as it should be; the
median under a null stays +0.04 dB. The check dropped 166 of 5792
channel measurements there (|err| against the truth median 0.27 → 0.26,
p90 1.54 → 1.33 dB) and none of the 411 station reports.

**Fast RX** (2026-12-15, Dan, agent 0.11): the split and its check live in
phase2x2.h now (`p2_split`, `p2_split_ok`, `P2_MEAS_*`; combiner.c's
`skim_combiner_split` calls it, the golden byte for byte), and the board's
fast receivers measure their gain the same way — only with a station in
the passband (−6 dB), taken apart, refused over the best one weight — and
keep a pulse out of their estimates (all of them there: FASTRX.md "The
agent's weights"). The page writes Φ as the DX cluster does,
"+2.9 ⊘+1.9". Gate `fastrx` (simulated: a local noise on 80 m, pulses on
160 m).

## Settings and coexistence

- **Off by default.** A band on one input (neither `ip=ab` nor `in=12`)
  is byte for byte as before: no second channelizer, no meters, no
  history file, nothing extra on the waterfall socket (the golden gate);
  status.json's band `phase` is null.
- `[bands] 20m=14045500 cw ip=ab`: one receiver
  on IP A (IN1) and one on IP B (IN2) at one centre; `in=` not allowed on
  that line.
- `[bands] 20m=14045500 cw in=12` (2026-11-26; `ip=b in=12` on IP B): two
  receivers of ONE IP at the centre, IN1 and IN2. One stream, so the two
  are aligned by themselves (the same packets, the same FIFO reset), and
  the other IP stays free — SkimSrv keeps IP B. It costs two of that IP's
  eight receivers; `[rp] mode=extended` (an input per IP) refuses it. The
  pairer, the pipeline and everything after are the same. Settings →
  Bands & modes: antenna "both — combined Φ" with IP "A · 2 receivers" (or
  B). `[phase]` (config.c; blank = the default): mode (auto), digital
  (combined), merged_wspr, merged_jtty, merged_ohf (off), layer2 (on),
  tc_s (1 s), gate_db (6 dB), fixed_gain_db, fixed_phase_deg (0).
  `[phase.<band>]`: the Fixed weight and its memories (the panel writes
  them).
- **The antennas' names** (`[rp] in1_name`, `in2_name`, at most 24
  characters, one line; Settings → Station): status.json `antennas` [IN1,
  IN2] for everyone who may see the phasing (null where unnamed); app.js's
  `antIn` ("IN1 · Beverage NE", or just "IN1") and `antAB` ("antenna A
  (IN1 · …)") label IN1/IN2 and A/B wherever phasing is switched or shown —
  the Status table, the waterfall's panel, Statistics → Phasing, the
  DX cluster's tips.
- Refused by the config check (exit 2; greyed out in the form with the
  reason): `in=` beside `ip=ab`, different rates on the two IPs (`ip=ab`),
  no room — a phased band takes one receiver on each IP (`ip=ab`: 8 at
  most), two of one IP (`in=12`) or two slots of IonoSpotter's bitstream —,
  `in=12` with `[rp] mode=extended`, and IP B where the board's receiver
  has one IP (a 125-MHz board's own; `skim_hd_config_board_misfit`, while
  `[rp] board` names it — auto warns). Without the agent's stamps (Pavel's
  own servers) a phased band is not refused: it runs on IN1 alone, its
  state "(no agent 0.4 stamps)".
- A phased band may be decoded by a worker (`@name`, `@auto`; since
  2026-12-17 — before, refused: v1 phased locally only): the hub receives
  both antennas and sends them both, the worker phases the band as here,
  its spots come back with what phasing gave them, and the hub's page —
  Φ, the panel (a try, Save), the waterfall's Σ, Statistics → Phasing —
  shows and changes the worker's phasing; its digital modes on both
  antennas are decoded there, stream by stream, and merged at the hub
  (docs/HUB.md "A phased band on a worker").
- Settings → Bands & modes: one antenna column — IN1, IN2, or "both —
  combined Φ"; for a band on both, the IP column offers "A + B · 1 on each"
  (`ip=ab`; refused while the two IPs run two rates) beside "A · 2
  receivers" / "B · 2 receivers" (`in=12`). On IonoSpotter's own bitstream
  there is no IP column (two slots, `in=12`). A band's old `phase=` is
  read and dropped (below).
- The waterfall's phasing panel (a click on Φ; its layout: "The waterfall"
  above): a try of Auto / MRC / MVDR (A and B alone only in Settings since
  2026-12-04), the Fixed weight as Linrad has it (gain dB and phase °, fine
  and coarse steps, the mouse wheel; "Find the null" takes the weight that
  takes the most out of the band's noise now as the fixed one — adapt, then
  fix), three memories, Save: `[phase.<band>]` (fixed_gain_db,
  fixed_phase_deg, m1..m3) into the config with a backup, no restart —
  never the mode. In Fixed the line shows what the hand-set weight does; in
  A and B what phasing would give.
- Adding or removing `ip=ab` is a settings change (a restart). The mode and
  the Fixed weight change live from the panel (POST `/api/phase`,
  managers), saved to the config only on Save; the meters keep running in
  mode A, so the line and the history show what phasing would give.
- **The mode's preset and the waterfall's change** (2026-12-04, Dan):
  `[phase] mode` (auto | mvdr | mrc | fixed | a | b; **Auto** since
  2026-12-05, MRC from 2026-12-04 until then) is set in Settings → Bands &
  modes, under the bands' table (shown while a band is on both antennas),
  for every phased band; a band's own `phase=` is read and dropped since
  2026-12-05. A change from the
  waterfall (Φ, the panel without Save) is one band's and lasts while
  someone watches that band there: 15 s after its last viewer left
  (`PHASE_REVERT_S`, the main loop's tick) the band is back to its preset.
  status.json `phase.mode` (now), `preset`, `live` (changed, not saved);
  the Status bands table says it quietly in its status column — the mode,
  a star while live, and the measured gain over the better antenna once 3
  stations are measured, green from +0.5, red from −0.5 ("ΦAuto +1.3 dB";
  `renderStatus` in app.js).
- **The waterfall's line, fitted** (2026-12-04, Dan): its scale is no longer
  a fixed +40 … −10 dB (a few dB hugged the 0 line and every line looked
  like the spectrum) but the visible channels' 2nd … 98th percentile, 0
  always in, at least 4 dB tall, an area filled from 0; the label names the
  top and bottom dB.
- **The phasor and a channel's own weight** (2026-12-04, Dan: "vizualizace
  na způsob osciloskopu nebo vektoru … ladit i klepnutím do obrazce"): the
  panel draws the tuned channel (`GET /api/phase?band=&hz=` → `chan`: the
  station's power on A and on B — λ|v_A|², λ|v_B|² —, each antenna's noise,
  B's phase against A, the coefficients applied, `gain_db` = the SINR the
  APPLIED weight gives over the better antenna, `gain_est_db` the adaptive
  one's, `manual`). A along +x, B turned by its phase, B' = (cb/ca)·B, Σ =
  A + B'. A click puts Σ's tip there: `POST /api/phase chan=set hz= gain_db=
  phase_deg=` gives that channel alone y = a + g·e^{jφ}·b, g·e^{jφ} = (P −
  A)/B (`skim_combiner_set_manual`; scaled to A's noise as every weight;
  over MVDR, MRC and Fixed, not in A or B), in the decoders and in the
  band-level coefficients (the waterfall, its sound). The pipeline keeps
  them by frequency (`skim_pipeline_phase_manual`, at most 16, re-applied
  at every update, so a reset or a retune keeps them); `chan=clear` /
  `clear_all` free them. Never saved: they go with the band's other
  waterfall changes 15 s after nobody watches it. The arrows are the
  signal's amplitude only; Σ dB counts the noise too.
- **MRC in the band's own IQ** (2026-12-04, Dan): with MRC the default, the
  band-level coefficients (`band_weight`: the waterfall, its sound,
  FT8/JS8/WSPR) were A alone — MRC has no null to steer without a station.
  Now a channel with a station takes its MRC weight scaled to A's noise
  (the floor stays A's, the station stands higher by MRC's gain); one
  without stays A. Since 2026-12-05 that is the waterfall's only: the
  digital modes take coefficients of their own, never a station's weight,
  and the reference antenna in place of A ("The band's own IQ: two sets of
  coefficients").
- **The band never fails because of B**: IP B taken by another client, its
  stream lost, or the alignment lost (a new epoch) → the band decodes A,
  the weights reset, and phasing resumes when B is back and aligned
  (`skim_pipeline_push2` with B NULL). The source's state says which
  ("40m phased: IN1 alone (IP B missing)", "(IN2 missing)" for `in=12`,
  "(no agent 0.4 stamps)"; source_hpsdr_p1.c), status.json's `phase`
  `b_missing`, and the Status table "Φ off · IN2 missing". An empty IN2
  needs no rule: MVDR degrades to A by itself.
- Thermal guard / v4_guard: they pause a phased band as any other. A first
  step that would drop a phased band to A (its second channelizer stopped)
  before any band is paused was planned and left out (2026-12-23, Dan): the
  second channelizer and the combiner cost about 1 % of a core ("Cost"),
  so it would cool nothing a pause does not.
- Downstream: decoders, feed and statistics count the band once (spots
  from Y). FT8/FT4, JS8, WSPR, JTTY, OHF and the waterfall take the
  band-level combination (P4) — merged, each antenna besides; `[record]`
  writes the pair, a file a UTC hour each: `YYYYMMDD-<band>-HHMMZ.cf32`
  and `…-b.cf32`, each .meta naming the other (record.c).

## What changes where

The plan of 2026-11-25. All of it is built; where it was built otherwise,
the item says so.

### The board (agent, `rp/agent/ionospotter-rp.c`)

1. **Paired streams.** When one marked (SKRP) client asks for the same
   frequencies on both instances (A on IN1, B on IN2), the agent resets
   both FIFO sets in one register sequence (as `rp-spike pair` did, lag 0)
   and starts both EP6 threads at once.
2. **A sample index in the stream**, for marked clients only (built in
   agent 0.4: the wire format is in `docs/REDPITAYA.md`). Pavel's EP6
   C&C bytes are constant, and CW Skimmer reads some of them, so the
   index must not appear for anyone else. Put a 48–64-bit "samples since
   the paired reset" counter, plus an epoch number, in the C&C bytes of a
   frame. The client then aligns the two streams exactly, whatever the
   packet loss or start skew. A FIFO overflow on either side resets both
   and bumps the epoch, and the client restarts the alignment and the
   weights' averages.
3. **Rates**: both streams of a phased band at one rate (any of
   48–384 kHz). The ARM budget from F0 applies to each IP: with agent 0.3,
   8 × 192 kHz on each. That allows 8 phased bands at 96–192 kHz, using
   all 16 DDCs (IonoSpotter's bitstream: 24 slots, 12 phased bands).
4. **The FPGA of our own (`docs/FPGA.md`)**: NCO phase reset and a
   hardware sample counter make the index exact by construction, and
   per-input ADC peak/overload registers tell whether one antenna is
   overdriven ("Calibration" above). Phasing works without it on stock;
   the FPGA came for capacity and brought these with it (built since
   2026-11-27: a hardware index in every word, ADC peaks and clips per
   input).

### The skimmer

1. **Config**: a band taken from both inputs, e.g. `20m=14045500 cw
   ip=ab` (IP A on IN1 and IP B on IN2 at one centre; `in=12` — two
   receivers of one IP — came beside it). `SkimHdBand` already has room
   for this (`stream[2]` was planned). `[phase]` holds the defaults: mode =
   auto | mvdr | mrc | fixed | a | b (the mode of every phased band since
   2026-12-05, a band's own `phase=` dropped), T, the gate in dB; and per
   band `[phase.<band>]` with the Fixed weight and its memories.
2. **Source** (`source_hpsdr_p1.c`): start A and B as a pair, align by
   the sample index, and hand the band two IQ blocks with one timestamp
   (a new callback `iq2_cb`; a band from one input keeps `iq_cb`). Loss is
   zero-filled on both, aligned.
3. **Engine**: a `SkimCombiner` between two channelizers and the band's
   decoders (`src/engine/combiner.c`, GLib-only). `decode.h` is
   unchanged. The pipeline gets "two channelizers + combiner" in place of
   one channelizer when the band is phased.
4. **Band level**: `src/engine/band_combine.c` (W(f), built as WOLA)
   feeds `waterfall`, `digi_rx` and `wspr`; `record` takes the pair.
5. **Recording**: `[record]` writes both inputs (a .cf32 pair, each .meta
   naming the other). Recorded pairs are what every later measurement and
   gate runs on.
6. **Web**: a phasing panel per band, modelled on Linrad's window: gain
   dB, phase °, slow and fast arrows, O / T / − / I, three memories, and
   Adapt / Fixed per band. The waterfall gets A / B / combined and the
   coherence trace. Built otherwise: the panel's three layers (the tuned
   station's bars; a try of Auto / MRC / MVDR; folded, Fixed, "Find the
   null", M1–M3, the phasor), the monitor Σ | A | B, the Φ line ("The
   waterfall" above).
7. **Statistics**: see "Measuring what it gives" below.

## An FPGA of our own: what changes, what does not

The design runs on the stock bitstream, and nothing in it waits for an
FPGA of our own. Since 2026-11-27 there is one anyway (`docs/FPGA.md`:
every HF band from both inputs does not fit the stock 16 DDCs), behind the
same interfaces. Required of it for phasing: the
common NCO reset and apply strobe, the hardware sample counter in the
stream, equal frequency and rate for a pair, ADC overload per input
("Calibration" above); optional: the OUT1 test tone for the bench (in
0.3 only, removed for its heat).

- **The sample index is an interface, not an implementation.** The
  skimmer aligns the two streams by (epoch, sample index) from the stream.
  On Pavel's bitstream the agent counts samples since the paired FIFO
  reset; IonoSpotter's stamps a hardware index into every word
  (`docs/FPGA.md`). The client and the combiner do not change.
- **Adaptive weights make the NCO phase irrelevant.** On stock, the phase
  offset between the instances after a retune is unknown, and the weights
  absorb it in a second or two. An FPGA that resets both NCOs together
  would make the offset reproducible. That serves **Fixed** mode and
  memories (a manual null stays put across retunes) and saves the
  re-convergence after a retune. It is not needed for MVDR/MRC.
- **More phased bands, wider bands.** A phased band takes two DDCs, one on
  each IP. On stock, with agent 0.3, that means 8 phased bands at up to
  192–384 kHz. DMA in our own FPGA makes it cheap for the ARM: 24 slots, 12
  phased bands. Wider DDCs (768 kHz – 3 MHz) would phase a whole band in one
  go (10 m, 80 m). The skimmer side already works per band and per rate, so
  it only sees more or wider streams.
- **ADC overload per input.** It does not change the combining, but it
  tells when one antenna overdrives the ADC: an overdriven input ruins
  every null. Show it beside the coherence.
- **Combining in the FPGA (a hybrid, considered and not chosen as the
  base).** The skimmer would estimate a band-wide weight W (or a short
  FIR, for the frequency-dependent phase) and the FPGA would apply it
  before the DDC output. That sends one stream per band instead of two,
  halving the link load, the ARM load and the channelizers. But it gives
  up per-channel MVDR/MRC: one weight for the band can null one
  interferer, not lift every station. It is worth having **as an option**
  for bands that only need an interference null when the board runs out
  of DDCs or the PC out of CPU. The weights come from the same R_n
  estimate, through the agent (a register write), so it is an
  "apply here or apply there" switch, not another design. Fast RX does
  it for its four receivers (`docs/FASTRX.md`: y = ca·A + cb·B in the
  FPGA, the weights from the agent).
- **What the FPGA cannot do** is the per-station part. It sees no signal,
  and that is why the base design combines in the skimmer.

## Phases, each with its gate

| | what | gate (offline) |
|---|---|---|
| P0 | **Measure first.** Record pairs on real air with `rp-spike pair` (longer, 96 kHz, two real antennas, or the antenna and its interference); `ionospotter-phase-bench` (built) computes MRC and MVDR per channel, the groups' coherence and the measured lag | numbers: the SNR gain and null depth on real air (if both are small for the station's antennas, stop here) |
| P1 | agent: paired start, sample index, epoch — **built** (agent 0.4, `docs/REDPITAYA.md`; on the board since 2026-11-26, 0.5 releasing both FIFO resets together) | `rp-agent`: both sim streams carry one epoch and a contiguous index, the same index is the same instant (phase 0.000°, a sample off = 3.75°); an overflow on A starts a new epoch on both, aligned again; an unmarked stream keeps Pavel's C&C; a paired start beside it resets nothing |
| P2 | config `ip=ab`, `[phase]`, `phase=`; the client's paired start and stamps (`set_rx_iq_ix_cb`: blocks with epoch + index, loss filled by the index); a pairer per band in `source_hpsdr_p1.c` (same epoch, same index → `iq2_cb`; A's unmatched front and A while B is missing, late past 0.25 s or unstamped go alone); status.json `phase` — **built**. `[record]` writes the pair (`-b.cf32`, each .meta naming the other: replay and bench find B from A's file) | `rp-two-ip`: a phased band streams paired from both IPs (one epoch, IN1 at A, IN2 at B); the agent sim's noise (a function of the sample number, on both inputs) stays coherent end to end (\|γ\|² 0.99, nulled 47 dB — a pairer off by 4096 samples reads 0.00); IP B taken → IN1 alone, said so; B back → phased again; two rates refused. `config`: ip=ab and its refusals |
| P3 | `SkimCombiner` (MVDR/MRC/fixed, gating, phase reference, noise normalisation), `SkimPhaseMeter`, and the pipeline (`SkimPipelineConfig.phased`: B's channelizer, the combiner in the drain, the Y meter as the band's shadow SNR, B missing → A, `push2`/`feed2`, a snapshot for the page, the spots' SNR_A/SNR_B/gain) — **built** | gate `phase`: MRC ≥ 2.5 dB, one interferer nulled ≥ 20 dB, two in two halves each where it is, B a copy of A, empty IN2, mode A bit for bit, Fixed, the meters against the truth; the whole pipeline spots a CW station 8 dB under a common interferer on each antenna (neither alone does), B missing decodes A, mode A shows the estimates. **Golden byte-identical** |
| P4 | band-level W(f): waterfall, digi_rx, WSPR — **built** (`band_combine.c`: WOLA, √Hann, half overlapping, N = 2048 at 96 kHz; the weights per channel from the combiner's group canceller, MVDR towards e_A with no station steering, scaled to w_A = 1 so A's signals keep their gain and the interference leaves the floor; interpolated to every bin; A itself while the weights are A alone). The waterfall's Φ shows the band's mode and opens the panel, the line over the spectrum shows gain / interference / coherence per channel (`GET /api/phase`) | gate `phase`: unit weights give A back exactly (2048 frames late), mode A changes nothing, MVDR takes a 30 dB interferer 18.6 dB off the band. Since then the `ft8` and `wspr` gates decode a synthetic pair merged (each antenna beside the combination); the combination's FT8 is counted on the recorded pairs (`tools/phase-calls-bench.sh`) |
| P5 | web panel, coherence trace, stats v9 — **built** otherwise: the panel and the Φ line, Statistics → Phasing from `phase_hist.c` (its own files, no stats v9: "Measuring what it gives") | headless Chrome screenshots; `phase-hist` (the files, v1 carried over) |
| P6 | live: one band phased against the same band single (skimmer-compare: spots, calls, SNR) — offline first on the P0 pairs (2026-11-26, CW v3, 3 min, 160/80/40 m open): calls spotted IN1 alone 27, IN2 alone 25, MRC 30, MVDR 32 (+19 % over IN1; a small sample). **Closed 2026-12-23** (Dan): it pays — hra3's last 7 days, Auto, the measured gain over the better antenna on every band (`/api/phase_hist?verdict=1&hours=168`): 160 m +0.50, 80 m +1.39, 40 m +1.65, 30 m +0.49, 20 m +0.24, 17 m +0.49, 15 m +0.19, 10 m +0.33 dB | Dan's verdict on air: done |

## P0 on the air (rp-f08908, 2026-11-26 19:22Z)

IN1 = the station's antenna, IN2 = a wideband receive antenna (Dan,
2026-11-26). Eight segments 160–10 m phased at once for 3 min (agent 0.4,
[record] pairs in `/var/tmp/skimmer-iq/phase-p0/`), ionospotter-phase-bench on
each pair; the medians of 5-s snapshots (SNR_2500, the stations' gain):

| band | over IN1 alone | over the better antenna | B carries | MVDR: the drop in the worst groups |
|---|---|---|---|---|
| 160 m | +2.9 dB | +0.9 dB (MRC) | 67 % | 6 dB |
| 80 m | +1.6 dB | +0.6 dB (MRC) | 34 % | 5 dB |
| 40 m | +1.5 dB | +1.1 dB (MVDR) | 5 % | 12 dB |
| 30 m | +0.7 dB | +0.4 dB | 88 % | — |
| 20 m | +1.6 dB | +0.7 dB | 72 % | — |
| 17 m | +0.4 dB | −0.1 dB | 79 % | 3 dB |
| 15 m | −0.1 dB | −0.1 dB | 48 % | — |
| 10 m | +1.3 dB | +1.3 dB | 100 % | — |

What the air taught, and what changed for it:
- **The noise is diffuse.** Most groups' coherence is 0.01–0.2: noise from
  every direction, whose group correlation fits no channel. "Cancelling"
  it added B's noise (80 m: the floor 0.6 dB up, the stations 2 dB down
  against MRC). Now a group below |γ|² 0.3 (D_max 1.5 dB) — on its average
  or on the last tick — takes the antennas' noise as independent: MVDR
  becomes MRC there, the canceller A.
- **Interference comes and goes.** On 80 m a common interferer came up
  every ~40 s (coherence 0.01 ↔ 0.5): nulled while there (1.7–3.3 dB),
  but for a second after it went the weight still nulled nothing and
  added B's noise. Hence the last tick's coherence too. Still, on such a
  band MRC is the better default (`phase=mrc`); MVDR earns its keep where
  the interference sits steady (40 m: up to 12 dB in the worst groups).
- **A rising broadband noise is no station.** When it came up, its
  samples crossed the gate of the averaged floor in every channel and
  700+ channels "steered" on it. A channel's gated samples now teach R_s
  only while the channel stands 2× over its group's quiet channels in the
  same tick.
- **A noise channel reads 3–4 dB SNR_2500** (a held peak): the meter
  counts a station from 6 dB.
- **The lag between A and B** cannot be measured on the air by
  correlation: the strongest signals dominate it, and the cross-spectrum's
  phase follows each station's direction. The agent (0.5) now releases
  both FIFO resets together, as rp-spike pair did when F0 measured lag 0
  on a common signal.
- **What it gives on this pair**: +1.5 dB over IN1 alone on most bands,
  +3 dB on 160 m, and the wideband antenna is the better one for most
  stations on 160, 30, 20, 17 and 10 m. Modest — two antennas this
  different give diversity more than nulls.

## Open questions for P0

- IN2 carries a wideband receive antenna since 2026-11-26 (P0 above).
- Does the phase offset between the two instances change at a retune? F0
  could not tell. With adaptive weights it does not matter, but Fixed mode
  would need re-tuning after each retune. The FPGA of our own resets both
  NCOs together (from 0.4 a pair switched on together starts at phase 0
  on one clock); measuring it on the bench needs the OUT1 tone, which
  left with 0.4 (above). **Closed 2026-12-23** (Dan), not measured: Auto,
  MRC and MVDR do not need it; Fixed on Pavel's bitstream is re-found
  after a retune ("Find the null").
- The channelizer's real CPU cost per band, measured on this machine:
  that decides how many bands can be phased at once. Answered ("Cost"
  above): the second channelizer and the combiner are about 1 % of a core
  at 48 kHz; the board's receivers limit, not the PC.
