# The shared IQ — this PC as a Red Pitaya

`[share]` (2026-12-19, Dan: "sdílet vstupní IQ data ze SDR dalším
uživatelům v síti … ideálně by se IonoSpotter měl chovat stejně jako samotné
SDR … dej pozor na konzistenci dat, už toho zpracováváme hodně"). The board
belongs to IonoSpotter alone, and IonoSpotter itself answers on the LAN as
a Red Pitaya running Pavel Demin's `sdr_receiver_hpsdr` (HPSDR Protocol 1,
UDP 1024). Other programs — CW Skimmer Server (HermesIntf), Thetis, SDR
Console, Quisk, another IonoSpotter — connect to it as to a board and get
the IQ of the bands IonoSpotter receives. The board is not touched and the
decoders lose nothing. `src/headless/p1share.c`, the wire in
`rp/agent/p1_wire.h`, the client side in `src/engine/hpsdr_p1.c` (F0).

Why: until now the board was either IonoSpotter's (its own bitstream, both
IPs) or shared with programs that took it from each other — SkimSrv held
.21 for 15 h, and a foreign EP2 rewrote SkimSrv's layout 7 → 8 receivers
for a day.

Dan's decisions (2026-12-19): Protocol 1 exactly as Pavel's server;
a program's receiver anywhere in a shared band at 48/96/192/384 kHz (a
virtual DDC, F2 — the band's own centre and rate is a pass-through, byte for
byte); the inputs IN1 and IN2 — on a phased band both, never the combination
Φ; several programs at once, the LAN only; a program that cannot choose the
input gets the one `[share] default_input` names; the board's FPGA thermal
guard wins over the share.

## On the wire

- **A plain discovery** (`EF FE 02`) gets Pavel's 60 bytes:
  `EF FE <2 idle | 3 busy> mac[6] 25 1 "R_PITAYA" 8`. Busy only while no
  start from that address would be taken (the share full; one of its own
  two streams would be replaced, so an address with streams sees room). The
  MAC is the interface's with the locally administered bit (no clash with
  the board's), from `/etc/machine-id` on loopback; a program that keeps a
  radio by its MAC finds it again.
- **Only a wired interface answers a broadcast**: a Wi-Fi one loses 27–33 %
  of a 192 kHz stream (HPSDR-P1.md), and hra3 has Wi-Fi .203 beside the wire
  .202 in one network. A unicast discovery is answered on any interface.
- **An IonoSpotter's discovery** (`SKRP` in bytes 4..7) gets byte 2 = 3
  always — an IonoSpotter older than the share never takes it by itself —
  and `SKSH` at 0x14: protocol, state (room / full), clients, the most,
  the instance's nonce (8 bytes), its version, the bands shared
  (`P1W_SKSH_*`). A newer one reads the real state from there.
- **EP2** as Pavel's server reads it (`p1w_ep2_frame`): C0 at +11 and +523,
  the low bit (MOX) ignored, rate C1[1:0], receivers C4[5:3] + 1, RX1–7 at
  0x04–0x10, RX8 at 0x24, the ADC word 0x1C (C1 RX1–4, C2 RX5–8, two bits a
  receiver, 1 = IN2), a frequency over 61.44 MHz keeps the one before.
- **EP6** as Pavel's: `EF FE 01 06` + seq + two 512-byte frames, `7F 7F 7F`
  C0–C4, then 504/(6N+2) samples, each I[3] Q[3] a receiver + a 2-byte mic
  word. The C&C headers cycle through Pavel's five: header = (2·seq + f) mod
  5. The seq starts at 0 at a start and goes up by one; a change of the
  receivers' count goes on with it.
- **RF-inverted, full scale 2^23**, as the board: the source's float is
  int24 / 2^23 with Q negated at ingest, so the wire gets I, −Q — negated
  first, then clamped (a Q of +1.0 is −8388608 on the wire; hub.c's put24
  clamps first: not used). A pass-through is the board's bytes, from P1 and
  from SKRS alike.
- **Replies and streams leave from port 1024** (our own `stop_orphan`
  matches a stream by its source port) **and from the address the program
  sent to** (`IP_PKTINFO`): our client takes EP6 only from there, and the
  kernel would send from .203 for .202 on hra3.

## Data consistency

1. **The decoders never wait and lose nothing.** The share's tap is right
   after `skim_rec_push2` in `rx_iq2_cb` — the samples [record] writes,
   before the waterfall and before a paused band returns. A band nobody
   takes costs one atomic pointer read. A taken one: a copy into its ring
   (both inputs, one write counter, a seqlock) and no lock the share's
   thread ever takes — `rx_iq2_cb` of a phased band runs under the pairer's
   `emit` lock, a blocking push would stop both IPs' threads. A slow program
   loses its own packets only.
2. **The same samples as the decoders**: gate `p1-share-e2e` finds the
   probe's IQ through the share in [record]'s file, byte for byte.
3. **Programs share nothing.** EP2, start and stop go strictly by (address,
   port); a stop from another port stops nothing; no "probably the same
   program" (that was the SkimSrv 7 → 8 incident).
4. **Samples = time.** A program's packets go at its own clock: a buffer D
   (250 ms, 400 ms with a phased band — the pairer holds A up to 0.25 s),
   the nominal pace pulled by the buffer's level (±500 ppm, the level
   smoothed over 5 s, steered over 30 s: a 50-ppm drift sits 1.5 ms off). A
   hole (the band paused, its slot off, the source offline, a torn copy) is
   zeros, never skipped samples or seq; frames that come late for time
   already sent as zeros are skipped (each frame once: `data_hi`); what the
   source lost and never filled (a P1 resync) is not caught up — fresh
   frames still behind the cursor for 250 ms re-anchor the group at the
   newest minus D. A share thread that stalled over 1 s skips packets as a
   board that lost them (`skipped`).
5. **Aligned.** All of a program's receivers on one band share one cursor
   (a group a band), so IN1 and IN2, or two frequencies of one band, go
   sample for sample, also after a re-anchor. Bands have no common time
   (neither have a board's two IPs): within one block.
6. **Only the band's usable part** (±0.45 × its rate around the centre, the
   edge IonoSpotter keeps everywhere) will reach a program off the centre
   (F2): the edge holds the board's filter slope and its aliases, and a
   program would decode stations there on wrong frequencies — into the RBN.
7. **No loops.** `SKSH` carries the instance's nonce: our source never reads
   its own share, not through 127.0.0.1 nor its own addresses; `host=auto`
   never takes a share (it says it once: "<host> is an IonoSpotter sharing
   its IQ — name it as host to use it"); `rp_manage` refuses one ("not a
   board"); a source that is itself a share is not shared on.
8. **A restart does not drop a program.** P1 has no connection and
   HermesIntf sends its start once: every Save and every night's update
   would cut SkimSrv off for good. The programs are written to
   `<state>/ionospotter/share-clients.tsv` (a change, coalesced 1 s, and at
   the end); the next process takes those ≤ 5 min old from the LAN, the
   seq on by the time away × the pace (as a board that lost them), and says
   "streams on after a restart" (status `resumed`). One that gives a sign
   of life (below) has 5 s to give it again. A handoff of the UDP socket
   over exec was rejected: the AppImage runtime keeps a copy of every
   inherited fd, so the port would stay bound by a dead process.
9. **The config fits the bands.** `[share] bands` is checked against
   `[bands]`, the page writes it again whenever the bands' table changes,
   `[share]` is the hub's machine (`SKIM_HD_CLUSTER_KEEP`), and a worker
   does not share (its IQ is its hub's).

## Programs

- **A start** from a program already streaming = a restart (seq 0, the
  groups anchored anew). A new one is taken while there is room: `[share]
  clients` (4, 1–8), 2 an address, `mbps` (200, a program on this PC not
  counted). At an address's two a new start takes one of that address's
  streams — a resumed one nothing confirmed, then one with ICMP in the last
  3 s, then one that looks dead, then the oldest (as on a board: the last
  start wins; our own client restarts from a new port after its 2-s
  watchdog). Full, only a dead-looking stream is replaced; else the start
  is ignored (P1 has no refusal) and counted (`refused`, the log once a
  minute).
- **EP2 before the start** is kept (16, 10 s): our client sends it twice,
  then the start. Thetis, Quisk and SparkSDR send EP2 ~381 times a second
  (with their TX audio), HermesIntf once: the layout is mapped again only
  on a change.
- **A sign of life**: an ICMP port/host unreachable (codes 1, 3, 10, 13) or
  a send error for 10 s → stopped; an IonoSpotter (`SKSH` start, flag
  keep-alive) or a program whose EP2 came in 30 seconds running, silent
  for 5 s → stopped. HermesIntf on Windows (its firewall drops without
  ICMP) streams until the manager's **Stop** or a new start from its PC;
  the page says "none it gives".
- Never sent to a broadcast, multicast, 0.0.0.0 or our own port; nothing
  from outside the LAN (127/8, 10/8, 172.16/12, 192.168/16, 169.254/16) is
  read.
- **A receiver's band** (F1): its frequency = a shared band's centre and its
  rate = the band's rate → **pass**, the band's IQ as the board sent it;
  else zeros, `ddc` (F2 makes it the virtual DDC), `noband`, or `noinput`.
  **Its input**: a program that sent the ADC word (an IonoSpotter) chooses,
  strictly — an input not shared gives zeros; one that never sent it gets
  `default_input` on a band shared on both, else the one shared.
- **The board's guards**: a band a program takes stays received outside its
  schedule, while Closed bands would park it and while the CPU's thermal
  guard holds it off; never past the FPGA's (`fpga-hot`, Dan): the program
  gets zeros and the page says why.

## Setting a program up

- The PC's **wired** address and UDP 1024 open in its firewall; the home
  network only.
- The frequencies are true RF (IonoSpotter corrects the board's ppm): the
  program's frequency calibration **1.0**.
- A program that takes "the first free board" may find the board's own
  IP B free and take it instead — give it this PC's address.
- **CW Skimmer Server**: HermesIntf with this PC's address, the rate and
  each receiver's frequency on a band's centre and at its rate (Settings →
  Receiver → Share the IQ lists them) — the rest gives zeros until F2.
- **Another IonoSpotter**: `[radio] host=<this PC>` (named — `auto` never
  takes a share). It sends the ADC word, so it gets the input its band asks
  for; phasing over a share is F3 (no marked starts, no epoch stamps).

## Configuration

```
[share]
enabled       = false ; the tile's switch
bands         =       ; blank = every band received on every input it has
                      ;   (a band added later comes by itself); "20m, 40m:1,
                      ;   80m:2, 10m:12" (1 IN1, 2 IN2, 12 both; a bare name =
                      ;   all its inputs); "none" = nothing; a band switched
                      ;   off may be named (nothing of it is shared)
default_input = 1     ; a program that cannot choose, on a band shared on both
clients       = 4     ; programs at once (1–8; 2 an address, fixed)
mbps          = 200   ; all of them on the wire (a program on this PC not counted)
```

No `port`: a P1 program knows 1024 only. `SKIM_SHARE_BIND=addr:port` and
`SKIM_SHARE_ORPHAN_S` are the gates' stand-ins. Port 1024 taken: the share
is off with the reason (status, log) — no exit 2. Settings → Receiver →
**Share the IQ**: the switch, a band × IN1/IN2 table (the hidden
`share.bands` written from the ticks, kept in step with the bands' table),
"set the program to" and one receiver's Mb/s a row, the input for a program
that cannot choose (shown while a band has both ticked), the limits
(advanced), the programs streaming now with **Stop** (`POST /api/share`
`stop=addr:port`, the manager). status.json `share` (the LAN; the
manager's with the programs' addresses; outside: null); Status → Details
"shared IQ".

## Gates

- `p1-share` (`src/p1share_test.c`, the module called directly, raw
  sockets): Pavel's discovery bytes, SKSH, the engine's client reading it;
  pass-through byte for byte with the extremes, IN1 and IN2 sample for
  sample, RX8 and odd C0s, a foreign EP2 and stop without effect, the
  receivers' count changed with the seq going on, `default_input`; the pace
  ±1 % with 43-ms blocks and a 150-ms hiccup, a 600-ms stall (one hole,
  late frames skipped), 600 ms lost (zeros as long, every frame once, the
  buffer back); ICMP, a silent keep-alive, a third start from one address,
  full (refused, busy to that address, room to the other); a restart (the
  file, the same port, the seq on by the time away, a keep-alive program
  kept while it speaks and gone 5 s after when silent, 6 min old or outside
  the LAN not resumed); the LAN table. `--client ADDR:PORT S RC HZ` = a raw
  program for the shell gate.
- `p1-share-e2e` (`tests/p1-share.sh`): the agent's simulated board, A with
  [record] and [share]: the probe through the share = A's recording byte
  for byte; B naming the share streams (nobody reconfigured), `host=auto`
  says it once and never starts; a raw program streams on over A's restart
  from the page (180 ms without packets, the seq never back).
- `config` ([share] parsed and refused with reasons, not in a worker's
  fragment), `hpsdr-client` and `headless-mock` (F0: SKSH, the nonce,
  host=auto).

## Still to do

- **F2 — the virtual DDC**, one path only: overlap-save in the frequency
  domain (as `digi_rx.c`), FFTW plans made once a size under
  `skim_fftw_lock`; a stream (band, input) one forward FFT a frame times the
  band's usable part; a receiver takes the bins shifted by
  k = round((F − Cb)·Nf/Rb) — **not circularly** (outside the band: zero;
  circular would fold the band's far edge in) — times its own low-pass, cut
  or zero-padded to M = Nf·Rc/Rb bins, an IFFT of M, the frame's phase and
  a residual NCO for the fraction of a bin, its phase from the band's
  absolute index (A/B and two receivers keep their phase over a retune). A
  retune changes k and the residual only. Estimated ~0.25 % of a core a
  stream and ~0.07 % a receiver; a new DDC receiver taken while the thread's
  measured load + its learnt cost ≤ 0.8 of a core and the CPU's thermal
  guard holds no band off (`cpu`, `thermal` zeros). **Rejected:** WDSP's
  `create_resample` a receiver — real symmetric taps only (no band edge off
  the centre: a shift before it folds the band's edge into the program's
  range — a band at 7100 kHz/192 k, a program at 7000/96 k would show
  7149–7196 kHz stations at 6957–7004), 384 → 96 k is 5–6 % of a core a
  receiver (SkimSrv's eight ~25 %), and a retune near an edge would design
  the filter again 381 times a second (Thetis).
- **F3** — phasing over a share for an IonoSpotter (marked starts, epoch
  stamps: without them `b_live` stays FALSE); the share's history in
  Statistics.
- A live check on hra3: SkimSrv on the PC's wired address, the bands that
  match (F1); all 8 × 96 kHz after F2 — spots on the right frequencies
  against the RBN, the WPM ratio 1.0, IonoSpotter's losses 0, the CPU
  before and after, the delay.
