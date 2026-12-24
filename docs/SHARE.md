# The shared IQ — this PC as a Red Pitaya

`[share]` (2026-12-19, Dan: "sdílet vstupní IQ data ze SDR dalším
uživatelům v síti … ideálně by se IonoSpotter měl chovat stejně jako samotné
SDR … dej pozor na konzistenci dat, už toho zpracováváme hodně"). The board
belongs to IonoSpotter alone, and IonoSpotter itself answers on the LAN as
a Red Pitaya running Pavel Demin's `sdr_receiver_hpsdr` (HPSDR Protocol 1,
UDP 1024). Other programs — CW Skimmer Server (HermesIntf), Thetis, SDR
Console, Quisk, another IonoSpotter — connect to it as to a board and get
the IQ of the bands IonoSpotter receives. The board is not touched and the
decoders lose nothing. `src/headless/p1share.c` (its thread
`skim-p1share`), the wire in `rp/agent/p1_wire.h`, the client side in
`src/engine/hpsdr_p1.c` (F0).

**A client of the shared IQ never reaches the radio** — the project's
ground rule (CLAUDE.md "Ground rules", read-only to the radio): its
receivers are virtual; nothing it sends changes the board, the bands, their
rates or what the decoders get. Its EP2 moves its own receivers only.

Why: until now the board was either IonoSpotter's (its own bitstream, both
IPs) or shared with programs that took it from each other — SkimSrv held
.21 for 15 h, and a foreign EP2 rewrote SkimSrv's layout 7 → 8 receivers
for a day.

Dan's decisions (2026-12-19): Protocol 1 exactly as Pavel's server;
a program's receiver anywhere in a shared band at 48/96/192/384 kHz (a
virtual DDC — the band's own centre and rate is a pass-through, byte for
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
- **Sent in batches**: up to 63 datagrams in one UDP GSO send
  (`UDP_SEGMENT`, `send_batch`, ≤ 64 KiB); where the kernel refuses GSO the
  log says so once and the share goes on with `sendmmsg`. What a full
  socket did not take is built again at the next tick (2 ms; the client's
  state rolled back, `snap_back`) — the same packets.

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
   edge IonoSpotter keeps everywhere) reaches a program off the centre: the
   edge holds the board's filter slope and its aliases, and a program would
   decode stations there on wrong frequencies — into the RBN. A receiver
   that reaches past the band gets zeros there, never the band's other
   edge.
7. **No loops.** `SKSH` carries the instance's nonce: our source never reads
   its own share, not through 127.0.0.1 nor its own addresses; `host=auto`
   never takes a share (it says it once: "<host> is an IonoSpotter sharing
   its IQ — host=auto leaves it; name it in [radio] host to receive from
   it"); `rp_manage` refuses one ("… is an IonoSpotter sharing its IQ, not
   a Red Pitaya — there is no board to set up there"); a source that is
   itself a share is not shared on. `--find-radios` and `/api/radios` list a
   share as one ("IonoSpotter X.Y.Z sharing its IQ (HPSDR P1), N bands, k of
   n clients", "no room", "this IonoSpotter's own"; JSON `share`,
   `share_version`, `clients`, `clients_max`, `bands`, `own`).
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
- **A receiver's band**: its frequency = a shared band's centre and its
  rate = the band's rate → **pass**, the band's IQ as the board sent it;
  else the shared band whose usable part overlaps the receiver's (±0.45 of
  its own rate) most — the one it had while that gives 90 % as much (a VFO
  on a border does not hop), of two alike the lower rate — → **ddc** (the
  virtual DDC, below); or zeros: `noband`, `noinput`, `cpu`, `thermal`.
  **Its input**: a program that sent the ADC word (an IonoSpotter) chooses,
  strictly — an input not shared gives zeros; one that never sent it gets
  `default_input` on a band shared on both, else the one shared.
- **The board's guards**: a band a program takes stays received outside its
  schedule, while Closed bands would park it and while the CPU's thermal
  guard holds it off; never past the FPGA's (`fpga-hot`, Dan): the program
  gets zeros and the page says why.

## The virtual DDC

`src/headless/p1ddc.c` (F2, 2026-12-19, Dan: "pokračuj F2 – virtuální
DDC"). A receiver off its band's centre or rate gets the band's IQ moved
to its frequency and brought to its rate in the frequency domain —
overlap-save, as `digi_rx.c`; FFTW in double, its plans made once a pair
of rates under `skim_fftw_lock` before the share's thread runs (never in
it: a planner held elsewhere would stall the packets).

- **A frame**: nf band samples on the band's absolute index (frame k from
  k·l), its spectrum × **the band's edge** — 381 taps at the band's rate
  (WDSP `fir_bandpass`, Blackman-Harris 4-term, zero-phase): flat
  ±0.0001 dB to ±0.45 of the rate, ≥ 102 dB down from ±0.47. One spectrum a
  (program, band, input), for all its receivers there.
- **A receiver** takes those bins moved by its offset to the nearest bin,
  ks = round((F − Cb)·nf/rb) — **never around the circle**: past the band's
  edge is zero; circular would bring the band's other edge in. × **its own
  filter**, 301 taps at its rate: flat ±0.0001 dB to ±0.474 of it (CW
  Skimmer's usable part, as IonoSpotter's bitstream), ≥ 102 dB down at
  ±0.5. **Cut** to its m = nf·rc/rb bins, zero-padded where it
  interpolates — nothing folds into it (one design for decimation and
  interpolation). An IFFT of m.
- **Its phase** is the absolute index's: output N gets
  θ = −2π·(F − Cb)·N/rc + 2π·ks·i/m (i its place in the IFFT), the start
  exact in whole numbers (mod rc, mod m), then a phasor renewed every 256
  samples. A tone at RF f comes out at f − F, its level × both filters'
  response, its phase the absolute time's. Both kernels are zero-phase: no
  delay — a receiver beside a pass-through is in step with it, IN1 and IN2
  or two receivers on one frequency stay sample for sample and phase for
  phase over retunes made in different packets.
- **The client's filter sits on the band's bins**: its centre is the
  offset rounded to a bin, ≤ rb/2nf off the receiver's frequency (≤ 94 Hz:
  384 kHz at 384 kHz). Its flat part is ±0.474·rc less that on one side;
  the frequencies and phases are the receiver's own (the residual is in
  θ), and what lies past its cut is ≥ 95 dB down.
- **The geometry** of a (rb, rc): τ = 190 + ⌈150·rb/rc⌉ band samples (both
  kernels' halves), outputs from o = τ up to a multiple of 8, the step
  l = nf − o − τ down to a multiple of 8, nf the smallest power of two
  ≥ 1024 with l ≥ 0.6·nf — 2048 at an equal rate and interpolating, 4096
  for ÷2 and ÷4, 8192 for ÷8 (384 → 48). Frame k gives the client's
  positions [k·lc + oc, (k + 1)·lc + oc), lc = l·rc/rb, oc = o·rc/rb.
- **The cursor** of a program's group with a DDC receiver is in the
  client's samples, and the group reaches as far as the ring's whole frames
  give: (⌊(end − nf)/l⌋ + 1)·lc + oc. Holes, late frames, the re-anchor and
  the pace (D behind that reach) work in those units. A group of
  pass-throughs alone stays in the band's frames — at equal rates the same
  numbers, so a receiver that leaves the centre moves no cursor (its
  neighbour's bytes go on, none twice). A frame the ring does not hold
  whole gives zeros, never a frame filtered in part.
- **Computed when a packet needs it**, frame by frame, and kept: a
  receiver's frame of outputs for the next packets (a packet sent again
  after a full socket is the same bytes), an input's spectrum for every
  receiver on it. A retune changes ks and θ only — nothing is designed
  again; Thetis' 381 EP2 a second map the layout again only on a change.
- **A new DDC receiver** is taken while the share's thread (measured: its
  packets and sends) plus the cost of all DDC work with it stays ≤ 0.8 of a
  core, and while no guard holds a decoder off — the CPU's thermal guard
  (`thermal`) or CW v4's load guard (`cpu`): the decoders first. Refused =
  zeros and the reason, tried again every 2 s. A receiver running stays
  (the same band, input and rate: a VFO that moves keeps it); a
  pass-through is always taken. The cost is p1ddc's units (≈ a complex
  multiply-add: a spectrum nf·log₂nf + 3nf, a receiver's frame
  m·log₂m + 3m + lc) × ns a unit — 1 ns until measured, then learnt every
  2 s from the time the DDC took (hra3 0.35).
- **Measured** (gate `p1-ddc`, hra3, % of a core): a stream's spectra
  0.01–0.41 % (384 → 48 the most), a receiver 0.03–0.42 % (48 → 384 the
  most); 384 → 96 kHz 0.21 + 0.07 %. CW Skimmer Server's eight 96-kHz
  receivers on eight 192-kHz bands ≈ 8 × (0.09 + 0.06) ≈ 1.2 %. Exact to
  −145 dB on float input (16 pairs of rates), −133 dB through the wire
  (int24); the band's other edge −145 dB, its edge zone −109 dB, a tone
  past a decimating receiver's edge −127 dB.
- **Rejected**: WDSP's `create_resample` a receiver — real symmetric taps
  only, so no band edge off the centre: a shift before it folds the band's
  edge into the program's range (a band at 7100 kHz/192 k, a program at
  7000/96 k would show the stations of 7149–7196 kHz at 6957–7004); 384 →
  96 k 5–6 % of a core a receiver (SkimSrv's eight ~25 %); a retune near an
  edge would design the filter again 381 times a second (Thetis). Folding
  the bins instead of cutting them: aliases, and a design for each ratio.
  Blackman-Harris 7-term: 551 and 441 taps for the same edges.

## Phasing over a share

F3 (2026-12-19, Dan: "pokračuj F3"). Another IonoSpotter phases a band over
a share as over the board: its pairer (`source_hpsdr_p1.c`) lines up IN1
and IN2 by the agent's stamps — without them `b_live` stays FALSE and the
band goes on from IN1 alone.

- **Asked for, not imposed.** An IonoSpotter with a phased band sets
  `P1W_START_F_STAMP` (0x02) in its SKSH start (`send_start_share`, from
  `skim_hpsdr_client_set_paired`); the share then writes the agent's marked
  stream's C&C headers into every packet of that client (`p1w_ep6_stamp`,
  REDPITAYA.md "Paired streams"): frame 1 `7F 7F 7F 78 epoch idx[47:40]
  idx[39:32] flags`, frame 2 `7F 7F 7F 80 idx[31:0]`, flags 0. Any other
  program keeps Pavel's C&C cycle.
- **The index is the client's time**: the packet's first sample since its
  epoch — a packet's samples on (2 × 504/(6N+2)), and as many packets' as a
  stall skipped (the seq skips them too), so the client fills a hole by the
  index as on the board. 64 bits on the share's side (32 would wrap after
  3 h at 384 kHz); the wire's 48 after 23 years.
- **The epoch** (a byte a client) goes up at every start and every new
  layout (the receivers' count or rate changed: the index from 0). A
  restart of the share writes the stamps' flag and the epoch into
  share-clients.tsv (fields 17 and 18; a file of 16 fields is read as
  before) and the next process goes on at epoch + 1, index 0: the client
  counts afresh, the pairer anchors anew.
- **One address.** A share is one stream: the IN1 and IN2 of a band come
  in the same packets, sample for sample (one cursor a client and band) —
  the alignment is the share's own, the stamps tell the client so. An
  `in=12` band takes two receivers of IP A as on the board. An `ip=ab` band
  (and an `ip=b` one) wants IP B, which a share does not have: when the
  host the source starts on is a share (its discovery's SKSH), `layout()`
  puts IP B's receivers on IP A beside its own — a band's whole, while IP A
  has room (8) and both IPs run at one rate; what does not fit stays on IP
  B, which gets no IQ (the log says which, IP B's state why) — nor from
  `[rp] b_host`: a second stream (the share's second client, a board's IP
  B) counts its own epochs and indexes, and the pairer would line up
  samples that are not simultaneous. A phased band whose IN2 found no room
  runs on IN1 alone. On a board (another host found later) the layout is
  the config's again.
- status.json's share client `stamped`; the programs table "· phasing". A
  phased band over a share that does not stamp (one before F3) runs on IN1
  alone and says "(the share sends no stamps)".

## Setting a program up

- The PC's **wired** address and UDP 1024 open in its firewall; the home
  network only.
- The frequencies are true RF (IonoSpotter corrects the board's ppm): the
  program's frequency calibration **1.0**.
- A program that takes "the first free board" may find the board's own
  IP B free and take it instead — give it this PC's address.
- **CW Skimmer Server**: HermesIntf with this PC's address, its rate and
  segments as usual — each receiver in a shared band (Settings → Receiver →
  Share the IQ lists the centres that pass the board's bytes on; anywhere
  else the DDC's).
- **Another IonoSpotter**: `[radio] host=<this PC>` (named — `auto` never
  takes a share). It sends the ADC word, so it gets the input its band asks
  for, and phases a band shared on both inputs as on the board (below).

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

## The history

Statistics → **Shared IQ** (`src/headless/share_hist.c`, F3): what the
share did each minute — `skim_hd_share_minute()`, sums its thread keeps
(a client that left within the minute counted to its last packet), taken by
the main loop at the minute's turn — in the station's three rings (a
minute × 7 days, a quarter hour × 90 days, an hour × 2 years),
`<state>/ionospotter/share-hist.bin` (~2 MB, written every 10 minutes and at
the end; the Disk card counts it among the histories). stats.json `share`,
the LAN and the manager only (the programs are the LAN's own): `clients`
and `rx` (the most at once), `mbps` (sent, every client, UDP with its
headers), `zeros` (% of the samples sent with no IQ — a band paused, the
board offline, a receiver off the bands, a torn copy, and every stream's
first quarter second while its buffer fills; minutes without a client left
out), `late` (% of the packets due that the thread skipped, the worst
minute), `cpu` and `ddc` (% of one core: the thread, the DDC's part of it).
The card: programs and receivers; the thread's CPU stacked (the DDC, the
rest) with the Mb/s on the right; zeros and late while the range has any.
Written while the share serves; with `[share]` off the card is hidden (the
file stays).

## Gates

- `p1-ddc` (`src/p1ddc_test.c`): every pair of rates (16) — the frames'
  geometry; the filters flat and gone; tones off the band's centre against
  the filters' response (−145 dB), a receiver on the centre at its rate =
  the band's own samples (no delay), the band's other edge, its edge zone,
  a tone past a decimating receiver's edge; the sign of a tone; IN1/IN2
  retuned in different frames; frame 2^26 in whole-number phases; a frame
  alone = the frame in a run, bit for bit; the cost a stream and a
  receiver on this CPU.
- `p1-share` (`src/p1share_test.c`, the module called directly, raw
  sockets): Pavel's discovery bytes, SKSH, the engine's client reading it;
  pass-through byte for byte with the extremes, IN1 and IN2 sample for
  sample, RX8 and odd C0s, a foreign EP2 and stop without effect, the
  receivers' count changed with the seq going on, a receiver leaving the
  centre (its neighbour on byte for byte), `default_input`; the DDC through
  the wire (tones as fed: 10 kHz off at 192 k, 48 → 192, 192 → 48 with a
  tone outside not folded in, no delay beside a pass-through, IN2 = ρ·IN1
  over retunes in two packets, a new one refused `thermal` / `cpu` and taken
  after); the pace
  ±1 % with 43-ms blocks and a 150-ms hiccup, a 600-ms stall (one hole,
  late frames skipped), 600 ms lost (zeros as long, every frame once, the
  buffer back); ICMP, a silent keep-alive, a third start from one address,
  full (refused, busy to that address, room to the other); a restart (the
  file, the same port, the seq on by the time away, a keep-alive program
  kept while it speaks and gone 5 s after when silent, 6 min old or outside
  the LAN not resumed); the stamps (asked for: every packet, the index =
  seq × the packet's samples, one epoch, IN1 and IN2 sample for sample; not
  asked for: Pavel's cycle; a new layout: a new epoch from 0; a restart:
  written down, epoch + 1, index 0); the history (a minute with a client:
  programs, receivers, the Mb/s against the packets read, the zeros the
  client got, the DDC's part of the CPU; a client stopped within the minute
  counted to its last packet; the rings: buckets, the quarter hour, saved
  and loaded, another layout started again); the LAN table. `--client
  ADDR:PORT S RC HZ…` = a raw program for the shell gate.
- `p1-share-e2e` (`tests/p1-share.sh`): the agent's simulated board, A with
  [record] and [share]: the probe through the share = A's recording byte
  for byte; B naming the share streams (nobody reconfigured), `host=auto`
  says it once and never starts; B phases over the share — A receives 40m
  on both inputs, B's `in=12` band, then its `ip=ab` band (IP B's receiver
  from the share's one address): paired, stamped, the sim's common noise
  coherent (|γ|² 0.99) — and with IP A full and `[rp] b_host` naming the
  share, no second stream for the IN2 that found no room (40m on IN1
  alone, one client at A's share); a raw program streams on over A's
  restart from the page (180 ms without packets, the seq never back).
- `config` ([share] parsed and refused with reasons, not in a worker's
  fragment), `hpsdr-client` and `headless-mock` (F0: SKSH, the nonce,
  host=auto).

## The live check

Not done, and closed (2026-12-23, Dan: the gates are enough): SkimSrv on
hra3 over the share, all 8 × 96 kHz, and a second IonoSpotter phasing a band
over it. `p1-share`, `p1-share-e2e` and `p1-ddc` cover the wire, the
pass-throughs and the virtual DDC, a second IonoSpotter (host=auto, the
probe through the share = [record] byte for byte) and phasing over a share
(paired, stamped, |γ|² 0.99). What the gates cannot tell — another
program's own view of the stream (SkimSrv's spots against the RBN, its WPM
ratio) — waits for the first one who uses it.
