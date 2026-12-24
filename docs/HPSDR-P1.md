# HPSDR Protocol 1 source — Red Pitaya: protocol facts and measurements

IonoSpotter's radio source (`src/engine/hpsdr_p1.c`, through
`src/headless/source_hpsdr_p1.c`; `[radio] type=hpsdr-p1`, the default). The
engine's first source was TCI; the GUI that offered both (Preferences → Radio →
IQ source) went on 2026-10-22, and the product takes no TCI radio — the client
is still in `src/engine/`. The product's other sources are `type=mock` (no
radio: the gates) and `type=hub` (a worker fed by a hub, `docs/HUB.md`).
This one reads straight from a receiver that speaks openHPSDR Protocol 1
over UDP. It was written for, and measured against,
**Pavel Demin's Red Pitaya `sdr_receiver_hpsdr`** (red-pitaya-notes,
`projects/sdr_receiver_hpsdr/server/sdr-receiver-hpsdr.c`). That is the server
Quisk's "Red Pitaya" profile (`hermes/quisk_hardware.py`, `use_rx_udp = 10`)
and CW Skimmer Server's HermesIntf talk to. There is no TCI server in front of
such a receiver, and sdr-for-linux does not drive it (on P1 it supports only
the Hermes Lite 2), so the skimmer drives the radio itself. On IonoSpotter's
own bitstream its agent serves the same Protocol 1 on the slots (`docs/FPGA.md`
"The ARM side"); `[rp] stream=skrs` takes the slots over SKRS instead
(`src/engine/rp_stream.c`).

## Why a direct source rather than a bridge

A bridge (an HPSDR → TCI relay) would have kept the engine TCI-only. It would
also have added a second process and a WebSocket hop just to deliver one
receiver. The P1 client was ~500 lines of GLib + POSIX UDP (~1 100 now). It
hands the pipeline the same callback shape as the TCI client (`iq, nframes,
rate, centre`), so nothing downstream changed. Multi-band skimming uses the
same client with N receivers, see below.

## Facts about the server (read from the source, confirmed live 2026-09-29)

- **Discovery** `EF FE 02` + 60 zero bytes → a 60-byte reply:
  `EF FE <2+streaming> mac[6] code(25) board(1) "R_PITAYA" nrx(8)`. Byte 2 is
  **3 while the server streams to anyone**. It does not say to whom, so a
  stream left running by our own crashed session looks exactly like Quisk's.
- **One client.** A start (`EF FE 04 01..03`) points EP6 at the start's
  sender address **and port**. Whoever streamed before simply stops receiving.
  The server has **no watchdog**: a stream to a dead client runs until someone
  sends a stop.
- **Our own orphan is ours to stop** (2026-11-23, after hra2 sat 11 h on
  "no free radio" behind the stream of a run that had aborted). Discovery
  cannot tell whose stream it is, but the stream's packets can: each stream
  the source runs is noted as `host port` in `<state>/hpsdr-streams`, and the
  line goes when the client is freed. A radio that answers busy while its
  line is still there gets `skim_hpsdr_stop_orphan()`: bind that port of
  this machine **without** SO_REUSEADDR (a live socket that holds it — any
  client — makes the bind fail, and nothing is sent), wait up to 1.5 s for
  three EP6 packets from that radio, and only then send the stop from that
  same port. Someone else's stream goes to their address and port, so it
  never arrives there and is never stopped; the line is dropped either way.
  A stream lost **while we run** keeps its line (2026-11-24): the client's
  2 s watchdog cannot tell a radio taken from a stall of this process, and
  hra2 (out of memory at 07:37Z) dropped a stream the radio kept sending to
  the port it had just closed — busy, the note gone, every restart gave up
  for 36 min. The search after the loss judges the line like any other.
- **EP2 control and stop are accepted from ANY address.** A second client that
  keeps refreshing its control frames would retune the owner's receivers, and a
  stop from anyone kills the owner's stream. So after our stream is gone, the
  client sends nothing: no refresh, and no stop on free (gated by
  `hpsdr-client`).
- EP2 fields used (C0 with the MOX bit clear):
  - `C0=0x00`: `C1[1:0]` sets the rate, 0/1/2/3 = **48/96/192/384 kHz**. The
    122.88 MHz board's server (this one) has 384 kHz; the 125 MHz build this
    file was first written from had not. `C4[5:3]` sets the number of
    receivers minus one. (The config takes 384 kHz as any other rate, a
    band's engine threads growing with it; `docs/REDPITAYA.md` has what the
    board's ARM carries.) **The 125-MHz boards' own receiver** (the 125-14's
    `sdr_receiver_hpsdr`, the TRX-duo's fventuri port — docs/BOARDS.md)
    ignores code 3 and keeps its last rate, and its discovery reply is the
    122.88 server's byte for byte: the client cannot tell. The owner, who
    knows the board (`[rp] board`, rp_manage's probe, kept in
    `<state>/rp/board`), sets `skim_hpsdr_client_set_rate_max` (192 kHz);
    a start above it fails with the reason. IonoSpotter's agent (its SKRP
    reply) has no such limit.
  - `C0=0x04`: the RX1 frequency, **in Hz, big-endian**. RX2…RX7 are
    `0x06…0x10` and RX8 is `0x24`. The server itself turns Hz into a phase
    increment against its **nominal ADC clock** (122.88 MHz on the STEMlab
    122.88-16, 125 MHz on the others), so the clock error ends up in every
    frequency (see below).
- EP6: 1032-byte packets, `EF FE 01 06 seq[4]` + 2 × (`7F 7F 7F C0..C4` +
  504 bytes). Each sample carries `I[3] Q[3]` per receiver (24-bit big-endian,
  signed) plus a 16-bit mic word. With one receiver that is 63 samples per
  frame and 126 per packet, so 192 kHz means ~1524 packets/s (~12.6 Mb/s).
- ADC input selection per receiver (IN1/IN2) is a command-line argument of
  Pavel's server: it writes the register once. The register itself takes a
  write any time; the skimmer's agent (`rp/agent`, `docs/REDPITAYA.md`) sets
  it live — from its control socket, or over the wire from the skimmer's
  own client through the Hermes ADC word (`C0=0x1C`).

## Spectrum orientation — the wire is RF-inverted, ingest conjugates

Measured on the RP at 192.168.1.21, 2026-09-29, 96 kHz. Taking the EP6 data as
`I + jQ`, a +5 kHz centre step (14 040 → 14 045 kHz) moved every stable carrier
by **+10 kHz** (14 032 230 → 14 042 234, 14 050 441 → 14 060 516,
14 030 449 → 14 040 453 Hz). That is a mirror. After conjugating, the same
carriers kept their absolute frequency across both centres
(14 029 477/484, 14 047 770/766, 14 037 938/934 Hz). This matches the rest of
the HPSDR family: the raw DDC feed is RF-inverted, and sdr-for-linux
conjugates the same way before it puts IQ on TCI. `IQ_CONJ` in `hpsdr_p1.c` is
the one place this lives, and the `hpsdr-client` gate fails if it is flipped.
The 125-MHz boards' own receiver has the same sample path and DDS sign, and
on the TRX-duo it is inverted the same way (2026-12-13, a piece of wire on
each input): its strongest carriers stayed at the same absolute frequency
with the centre at 9 996 and 10 001 kHz, within the probe's 16 Hz — the
conjugate is right; IonoSpotter's bitstream on it too (BOARDS.md "Live
checks"). No RWM was heard there, so not to ±0.25 Hz yet.

## Clock correction (ppm)

The server computes the DDC phase from its nominal ADC clock, so a sampling clock
that runs `ppm` fast puts every signal `f·ppm·1e-6` Hz **low**. The client
sends `center / (1 + ppm·1e-6)` as the frequency word. The residual scaling of
the sample rate is ~0.02 Hz at ±6 kHz and is ignored.

Measured on the RP at 192.168.1.21, 2026-09-29, against the RWM carriers with
no correction: 4 996 kHz showed −19.2 Hz and 9 996 kHz showed −37.9 Hz. Both
give **+3.8 ppm**, and the error doubles with frequency, which marks a clock
error rather than a fixed offset. With `clock_ppm = 3.81` the 4 996 kHz carrier
sat at −1.4 Hz. Uncorrected, the error would reach ~107 Hz on 28 MHz, which is
more than the RBN tolerates. How to measure it: set 0, then compute
`ppm = (true − shown) / true × 10⁶` on a known carrier (RWM 4 996 / 9 996 /
14 996 kHz, or RBN spots of strong stations).

The correction is `[radio] clock_ppm`, or a radio's own `host@ppm` in
`[radio] host` (each board its own clock; `@ppm` wins over `clock_ppm`).

### Measured against the RBN (`src/headless/ppm_rbn.c`)

Settings → Receiver → Clock ppm → *Measure against the RBN* (Dan,
2026-11-27: "jak se kalibruje ppm, má na to být tlačítko"; `/api/ppm`,
managers): for 2–30 minutes a thread reads the RBN's telnet
(`telnet.reversebeacon.net:7000`, logged in under `[feed] call`) and keeps
the other skimmers' spots, and the spotter hands it its own spots as they
go out. A pair = the same call within 2 min and 1 kHz (the nearest), kept
only within 300 Hz (more is another station or a split); its offset in ppm
is (ours − theirs) / theirs × 10⁶. The RBN rounds to 100 Hz (±7 ppm at
7 MHz), so one pair says little: 10 % is cut off each end and the mean of
the rest, with its standard error, needs 20 pairs at least. The ppm to use
= the ppm in force − that mean; the page's *Use* writes it into the first
radio's `@ppm` when it has one, else into `clock_ppm` (unsaved).
Our own spots come back from the RBN under our call and never count as a
reference: the spotter `[feed] call` up to its `-` is left out
(`docs/RBN.md`). `SKIM_PPM_RBN_HOST=host[:port]` is a stand-in RBN for the
gates; gate `ppm-rbn` (the arithmetic, the pairing).

## Link budget — Wi-Fi

On the operator's Wi-Fi (−40 dBm, 144 Mb/s link rate) 48 and 96 kHz arrived
whole (0–0.3 % lost). 192 kHz lost **27–33 %** of its packets. The ceiling was
about 1100 packets/s, and the kernel reported `RcvbufErrors 0`, so the packets
never reached the machine at all. The client zero-fills sequence gaps to keep
stream time continuous for the decoders, counts them, and the status line shows
the percentage. 192 kHz wants a wired link. Eight receivers at 192 kHz would be
~77 Mb/s of UDP.

## Multi-band: ionospotter

`ionospotter` (`src/headless_main.c`, no GTK) starts a client an IP of the
board, each with up to 8 receivers (`skim_hpsdr_client_start_multi`; 16 on a
122.88-16's two IPs with `ip=b` / `ip=ab` bands, one IP on a 125-MHz board's
own receiver) and feeds each receiver into its
own pipeline (`SKIM_PIPELINE_SOURCE_EXTERNAL`, IQ via `skim_pipeline_push`).
All the pipelines spot into one telnet feed. Config lives in
`~/.config/ionospotter/headless.ini` (`[radio]`, `[bands]` in receiver
order, `[decode]`, `[feed]`, `[status]`). Status goes to a console table and to
a web page with `/status.json`.

- **Finding the board.** `[radio] host=auto` (blank = auto, the default)
  takes the first idle board a broadcast discovery finds (never an
  IonoSpotter's share, below); a list is tried in order
  (`host=192.168.1.21,auto`). `skim_hpsdr_discover_all` sends the
  discovery to every IPv4 interface's own broadcast (up, not loopback) and
  to 255.255.255.255 as well — that one leaves by the default route's
  interface only, and hra3's board on enp3s0 (the default route on enp4s0)
  was never heard (Dan, 2026-12-04). A board behind a router is not
  reached: name it. `--find-radios` (and Settings → Receiver → Find Red
  Pitayas, `GET /api/radios`) lists what answers, with busy or idle.
- **One pipeline per band and mode**: CW, and RTTY beside it on the same IQ
  where the band's `[bands]` line says `rtty`. RTTY spots skip the learned
  feed gate (a CW model: `.feed_gate = rtty ? NULL : …` in
  `headless_main.c`). The RTTY pipeline publishes the pairs it copies
  (`src/engine/rtty_pairs.c`); with `[decode] suppress_cw_on_rtty` (default
  off) the band's CW pipeline drops decodes on them — without it the CW
  pipeline is byte for byte what it was.
- **The digital modes' front ends run off the source's thread** (Dan,
  2026-11-28): FT8/FT4, JS8, WSPR, JTTY and OHF shift, filter and resample
  each band's IQ — a few % of a core a band, which on P1 ran in
  `skim-hpsdr` itself, between its packets. Now `digi_push` copies the
  block into the band's queue and the band's own thread (`skim-digi-<band>`,
  `digi_thread` in `headless_main.c`) runs them in order with the block's
  arrival time. A queue more than 2 s behind (`DIGI_BEHIND_S`) drops the
  block and counts it (`digi_dropped`): the decoders see a gap there, as
  for IQ lost on the wire.
- **The UDP receive buffer**: the P1 client and SKRS (`rp_stream.c`) each
  ask for 16 MB (Dan, 2026-11-28; 4 MB / 8 MB before) — `SO_RCVBUFFORCE`
  where the process may, else `SO_RCVBUF`, which the kernel caps at
  `net.core.rmem_max`; the log says once what it got. Why and how to raise
  rmem_max: `docs/REDPITAYA.md` "The PC's UDP buffer".
- A server has **one rate for all its receivers** (each IP's its own: IP
  B's is `[rp] b_rate`). EP2 carries rate + receiver count and every
  receiver's frequency, two control words per packet.
- **The FFTW planner is not thread-safe.** Six pipelines build their channel
  banks on six engine threads from the first IQ block, and they crashed inside
  `fftwf`'s planner (2026-09-29). Every plan create/destroy in the engine now
  takes `skim_fftw_lock()` (`src/engine/fftw_lock.c`). The `channelizer` gate
  builds 200 banks on 8 threads, and without the lock it segfaults 3 runs in 3.
- Measured on the RP at 192.168.1.21, 2026-09-29, **wired**, with 6 × 96 kHz
  (160/80/40/30/20/15 m): ~3 700 packets/s (26 samples per packet at 6 RX),
  **0 % lost**, 96 kS/s per band, no queue drops. The whole process used
  70–85 % of one core on an i5-10210U (8 threads). One 96 kHz pipeline
  replays at ~40× real time.
- "Active decoders" on the status page counts channels decoding running text.
  The decoders emit a one-character fragment on noise every now and then:
  160 m at night gave 1 895 fragments in 20 s, most of them single
  characters. A per-channel character score with a 10 s decay and a threshold
  of 8 tells those apart from keyed CW at 2–3 characters per second.

## The other way: IonoSpotter as the server

With `[share]` IonoSpotter itself answers on UDP 1024 as Pavel's server and
gives other programs the IQ of the bands it receives — the same wire, byte
for byte on a band's own centre and rate (`docs/SHARE.md`). Our client tells
such a share by `SKSH` in its discovery reply (the instance's nonce: never
its own), never takes one with `host=auto`, and sends it the ADC word so
that it gets the input its band asks for. With a phased band it sets the
SKSH start's stamp flag and the share stamps its packets as the agent's
marked stream (epoch, sample index — `docs/SHARE.md` "Phasing over a
share"); a share is one address, so IP B's receivers are taken from it
beside IP A's. For a program connecting to a
share: the PC's wired address (a program that takes "the first free board"
may find the board's own IP B free and take that), UDP 1024 open in the
PC's firewall, the program's frequency calibration 1.0.

## Tools

- `ionospotter-hpsdr-probe <host>[:port] [rate] [center_hz] [seconds] [dump.cf32] [ppm]`
  prints the discovery reply (and a share's SKSH), packets/s, losses, the
  effective rate and absolute spectrum peaks. It can also write cf32 +
  `.meta`, which `ionospotter-replay` and `SKIM_IQ_FILE` read unchanged. It
  refuses a busy radio; `:port` is for a share bound elsewhere in a gate.
- The `hpsdr-client` gate (`src/hpsdr_test.c`) runs a mock of the server with
  the semantics above.
