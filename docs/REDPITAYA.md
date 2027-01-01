# The managed Red Pitaya — the skimmer's own receiver

The skimmer can run its Red Pitaya itself instead of leaving it to whatever
image the board shipped with: it installs its agent (`rp/agent/ionospotter-rp.c`)
on Pavel Demin's Alpine image, sets the board's mode and each receiver's ADC
input, and reads the board's state for the Statistics page. This file keeps
the board facts, the agent's protocol and the measurements behind the
choices. Protocol 1 itself is in `docs/HPSDR-P1.md`. Written for the STEMlab
122.88-16; the STEMlab 125-14 and the TRX-duo are "The boards" below and
`docs/BOARDS.md`.

## Rules for work on the board

- What IonoSpotter may do to the board at all — the manager's explicit
  action, the password never stored, never while another client streams
  unless confirmed; by itself nothing but bringing an older agent of its
  own up to date — is CLAUDE.md's ground rule "Read-only to the radio".
- **The agent's version goes up with every change of the agent, of the
  start.sh the install writes and of a bitstream** (`SK_AGENT_MAJOR`,
  `SK_AGENT_MINOR` in `rp/agent/boards.h`): a board is brought up to date
  by that number alone ("The agent follows IonoSpotter").
- **After any change on the board** (the agent, start.sh, a bitstream, the
  install), run the new-user install check again before a release (Dan,
  2026-11-25): "Verified on rp-f08908" under "Managing the board" below.
- **Never a remote reboot without asking.** 2026-12-08 a forced `reboot -f`
  over ssh hung hra3's board with nobody at the station ("The hardware
  watchdog"); a board stuck in `ip` (state D) needs a power cycle at the
  station; fventuri's `/tmp/needs-reboot` is answered by the manager
  switching the board off and on (BOARDS.md "fventuri's reboot guard").
- **The first switch of bitstreams on a board IonoSpotter has not met is
  made with someone at it** (BOARDS.md "Live checks").
- **Never start a program from the big process with GSubprocess's fork on a
  timer**: rp_manage's ssh every 10 s, forked by GSubprocess, stood every
  thread of the ~2.6-GB process ~100 ms (FASTRX.md "The delay seen on the
  page"). Every helper run to its end goes through `skim_hd_spawn_run`
  (`src/headless/helper_run.c`: clone(CLONE_VM | CLONE_VFORK)).

## The board (measured on rp-f08908, 2026-11-24)

- **STEMlab 122.88-16 SDR v1.1** (EEPROM `hw_rev=STEM_122-16SDR_v1.1`): a
  Zynq-7020 (2 × Cortex-A9 at 667 MHz, 220 DSP48, 140 BRAM36), 465 MB RAM, a
  dual 16-bit ADC at **122.88 MHz** (0–61.44 MHz in the first Nyquist zone),
  IN1 and IN2.
- Pavel Demin's Alpine 3.12 image (kernel 5.4.49-xilinx, 2020-06-28). It runs
  from RAM; the SD card (`/media/mmcblk0p1`, FAT) is mounted **read-only**.
  A change outside the card is lost at a reboot unless `lbu commit` saves it
  (`LBU_MEDIA=mmcblk0p1`; `/root` is not in the backup until
  `lbu include /root/.ssh`). No compiler on the board: the agent is built
  static for armhf on the PC — meson's `ionospotter-rp-armhf` wherever
  `arm-linux-gnueabihf-gcc` is found (`-Drp_agent`, a feature, auto; a
  release enables it, `packaging/appimage/inside.sh`), shipped in the
  AppImage's `usr/share/ionospotter/` beside the bitstreams (the smoke test
  checks it is an ARM ELF); `rp/build-arm.sh` (a debian:12 podman
  container) builds the same and the bench tools (`skrf`, `rp-spike`).
- `start.sh` on the card loads `sdr_receiver_hpsdr_122_88.bit` into the FPGA
  (`cat … > /dev/xdevcfg`, no reboot), makes the macvlan `mvl0` (eth0's MAC
  with byte 5 = FF) and starts two `sdr-receiver-hpsdr` servers:
  **eth0 = DDC 0–7, mvl0 = DDC 8–15**, each with its own IP, MAC and client.
  One bitstream serves both: loading another stops both IPs' streams.
- The FPGA's XADC read 87 °C on 2026-11-24 (`in_temp0_raw + offset × scale`);
  the Zynq-7020's commercial grade is specified to 85 °C junction.

## Register map of the stock bitstream (from Pavel's server, MIT)

| | eth0 instance | mvl0 instance |
|---|---|---|
| FIFO reset (bit 0) | cfg + 0 | cfg + 40 |
| rate (u16, CIC decimation) | cfg + 4 | cfg + 44 |
| input select (u8, bit r = RX r on IN2) | cfg + 6 | cfg + 46 |
| phase increments (u32 × 8, f / 122.88 MHz · 2³⁰) | cfg + 8 | cfg + 48 |
| FIFO fill (u16 × 8, 32-bit halves) | sts + 12 | sts + 28 |
| FIFOs (u64 reads pop one I/Q sample) | 0x40010000 + r·0x2000 | 0x40020000 + r·0x2000 |

cfg = 0x40001000, sts = 0x40000000. The rate register is the CIC's
decimation; a ÷2 FIR follows: 1280/640/320/160 = **48/96/192/384 kHz** (the
122.88 MHz server has 384 kHz, unlike the 125 MHz one HPSDR-P1.md was
written from). The input select is a plain register: the stock server
writes it once from its command line, the agent writes it whenever asked.
The stock EP6 headers are constant — no ADC overflow bit reaches the client.

## The agent (`rp/agent/ionospotter-rp.c`)

One process replaces both stock servers on the same bitstream.

- **Protocol 1 as Pavel's, on each IP**: discovery, start/stop from anyone,
  EP2 (rate, receivers, frequencies), EP6 1032-byte packets built the same
  way. CW Skimmer's HermesIntf and Quisk cannot tell it from the stock
  server.
- **The marker**: a discovery with `SKRP` in bytes 4–7 of its padding gets
  `SKRP`, version major/minor, mode (0 = P1), the input mask and the
  instance (0 = eth0, 1 = mvl0) at bytes 0x14–0x1C. Byte 3 stays zero: it
  is part of the command word, and Pavel's server answers only `EF FE 02 00`.
  A plain discovery gets the stock reply byte for byte. The engine's client
  always asks with the marker (`SkimHpsdrInfo.agent`).
- **Inputs live**, two ways. The manager's: `ionospotter-rp ctl sel a|b MASK`
  (rp_manage's `sel`, kept in start.sh — what an external client such as
  SkimSrv gets). The skimmer's own, per stream, inside Protocol 1: the ADC
  assignment word of the multi-ADC Hermes boards (C0 = 0x1C, 2 bits a
  receiver, C1 RX1–4, C2 RX5–8 — RX8 beyond the standard's seven), sent
  only when the discovery showed the agent, with a start that carries
  `SKRP` in bytes 4–7. Only such a marked client's word counts (one that
  arrives before its start is kept for it); when its stream ends the
  manager's inputs come back. Another client's word is ignored: an
  external client's inputs are the manager's choice. Pavel's server never
  sees the word (`hpsdr_p1.c` sends it to the agent only).
- **Paired streams and the sample index** (agent 0.4, for two-antenna
  phasing, `docs/PHASING.md`): a marked start with bit 0 of byte 8 set is
  paired. While the same client address streams paired from both IPs,
  every FIFO reset (the second start, an overflow on either side, a new
  receiver count) resets both FIFO sets back to back and starts one new
  epoch on both; a reset waits for no batch read to be running (a read
  lock around each batch, a write lock around the reset), so no sample of
  the new epoch is ever consumed by a batch that gets dropped. A marked
  stream carries the epoch and the index of the packet's first sample in
  its EP6 C&C bytes — frame 1 `7F 7F 7F 78 epoch idx[47:40] idx[39:32]
  flags`, frame 2 `7F 7F 7F 80 idx[31:0]` — which the engine's client
  ignores until it pairs. An unmarked stream keeps Pavel's C&C; a paired
  start never resets a FIFO another client reads. `--sim` runs its tones on
  a common sample grid, so two instances reset together give the same
  sample at the same index, and `ctl sim-overflow a|b` forces an overflow
  (gate `rp-agent`: phase between A and B at one index 0.000°). An
  IonoSpotter's shared IQ writes the same stamps for a client that asks
  (`p1w_ep6_stamp` in `p1_wire.h`, `docs/SHARE.md` "Phasing over a share").
- **Its own orphan stop**: Protocol 1 has no watchdog and SkimSrv sends its
  EP2 once, so "no control for N s" cannot mean "dead". A dead client's port
  answers each datagram with ICMP port unreachable; the socket has
  IP_RECVERR, and a stream that hears only those for `--orphan-s` (10 s)
  is stopped. A live client never sends ICMP to its own stream.
- **`ionospotter-rp ctl status`**: one JSON line — board, agent version, mode,
  FPGA °C, load, memory, uptime, and per instance: streaming, client
  address/port, since, rate, receivers, input mask, frequencies, packets,
  FIFO overflows, orphan stops, the last FIFO reset (CLOCK_MONOTONIC ns),
  tx bytes/packets and link speed. The control socket is
  `/run/ionospotter-rp.sock` (root only); the skimmer reads it over SSH.
- **`ionospotter-rp ctl log`** (agent 0.13): its log and the kernel's to a
  PC as they are written — "The board's log on the PC" below.
- **`--sim`** replaces /dev/mem with synthetic FIFOs (receiver r: a tone
  (r+1) kHz above its centre, −12 dBFS on IN1, −26 dBFS on IN2), so the
  `rp-agent` gate runs the real agent against the engine's client on the
  build machine.

## The reader, and what it loses (agent 0.14)

On IonoSpotter's own bitstream the FPGA writes every sample into a ring of
8 MB; one thread of the agent (`sk_reader`, "ring") empties it, another
(`skrs-send`) sends. From Pavel OK2PMU's description of the agent on
OK2PMU's own 122.88-16 (2026-12-30), 22 slots at 4.2 MS/s:

- **A ring that ran over was nearly never counted** (until 0.13). The ring
  lasts 248 ms at 4 224 kS/s. The reader compared its place with the
  writer's only within the ring, so a lag was seen only when it happened to
  end in the ring's last 512 bursts of 65 536 — about 1 % of cases. Any
  other shifted every sample after it by whole rings: a word's own vector
  number has 7 bits and cannot tell. Nothing was lost by any counter, here
  or on the board, the samples only came 248 ms late (measured on a
  simulated ring: stalls of 260 to 1000 ms, 0 of them counted). Now the
  tick words tell: 48 000 a second, each with its count since the sync. A
  hole of 16 or more after 480 without one = the writer lapped the reader:
  counted, said in the log (a line at most every 10 s) and a new sync, so
  the streams start a new epoch as after any overrun. Gate `rp-stream`
  (`ctl sim-lag MS`): 150 ms loses nothing, 450, 800 and 1250 ms are each
  counted once.
- **How late it was** is said before it loses anything: `ctl status`
  "reader" {lag_ms, the worst of the last one to two minutes; lag_max_ms,
  since the agent started, and when; lag_late, looks more than 50 ms late;
  ring_ms, how long the ring lasts at the rate it runs; pin}. It goes on
  into status.json `redpitaya` (from outside null) and the tile *reader*
  in Statistics → Red Pitaya.
- **What the FPGA never sent** is told apart: `fpga.missing` counts the
  samples a slot lacks between two that came (the FPGA dropped them), and a
  ring that stood while no slot was on is no overrun (FPGA.md "The packer
  that stands"; the first 0.14 on a board counted one at every start).
- **A CPU each** (Pavel OK2PMU's): the reader on CPU 1, the sender on
  CPU 0 beside the network's interrupts, the rest where the kernel puts
  them (`pin_apply`, sched_setaffinity by thread). On by default on a
  board, off in a simulation; `--pin 0|1`, and live `ctl pin 0|1`, which
  starts the lag of the last minutes anew — so one evening on one board
  compares both. A refusal is said (`pin` null) and changes nothing else.
  Measured on hra3's 122.88-16 (2026-12-31, the fast bitstream, 16 slots,
  2.7 MS/s), pinned against not:

  | | pinned | not |
  |---|---|---|
  | the reader's worst lag, nobody on Fast RX | 15, 16 ms | 40, 42 ms |
  | Fast RX's packets, 99 % within, 1 receiver | 8 ms | 12 ms |
  | … 2 receivers | 16, 18 ms | 31 ms |
  | … 4 receivers | 62, 87, 88 ms | 68, 77, 79 ms (0.12: 40, 61, 73, 80) |
  | … 4 receivers, the median | 6.3, 6.7, 7.1 ms | 3.9, 4.8, 5.1 ms |

  With four both CPUs are full, so the threads are let go while three fast
  receivers or more run (`PIN_FX_MAX`) and pinned again after.
- **Every word counts**: 2.7 million a second come through the reader, and
  one instruction for each is some 0.4 % of a CPU. In 0.14 three more looks
  at each word took 8 % of a CPU more and doubled Fast RX's delay with four
  receivers. So `sk_word_next` (0.15) does nothing but put away the word its
  slot waits for: whatever else must be done goes into `sk_word` or
  `sk_word_odd`. Measure a change of it on a board.
- **Positions seen once a batch** (agent 0.15; Pavel OK2PMU's, 2026-12-31).
  Until 0.14 the reader showed a slot's new position (`SkSlot.wr`) to the
  other threads after every sample: a 64-bit store with its barrier (`dmb`,
  `ldrexd`/`strexd` on this ARM), 4.5 million a second at 4 512 kS/s. Now a
  sample still goes to its place at once, but its slot's position is shown
  at the end of at most 16 bursts (`SK_BATCH_BURSTS`; 0 = at every sample,
  as before). What must hold:
  - the reader never waits for a batch to fill, and holds nothing over a
    sleep or a sync: the last, shorter one is shown at once;
  - whether a word follows the one before it is asked of the position held
    back (`ahead.slot[].next`), never of `wr`, which lags on purpose;
  - whatever looks at `wr` or changes `gen` (a gap, a repeat, a new rate)
    ends the batch first. A word that is only left out does not: Pavel's
    text ends it there too, and with 48 kHz slots alone on the fast variant
    those words come all the time (FPGA.md "The packer that stands"), so the
    batch saved nothing (16 slots, 0.5 s: 384 016 positions either way,
    56 032 as it is now);
  - a hole in the ticks inside a batch stops the reading at the end of its
    burst, as before; the 16 of `SK_TICK_HOLE` has nothing to do with it;
  - the other threads read `wr` by atomic loads alone: a 64-bit read may
    tear on this ARM.

- **The word a slot waits for** (agent 0.15, `sk_word_next`, `ahead`). Until
  0.14, and with the batches at first, every word had its whole 64-bit index
  reckoned, its slot looked up and two counters moved: some 68 instructions.
  Nearly every word is the one that is due, so the reader keeps for each slot
  what that is (its stage and the low 32 bits of its index), compares, puts
  it away and is done: 33. What must hold:
  - any other word goes the whole way, `sk_word`, as before; a slot whose next
    word is not known has `SK_ANY` there, never 0 — a word of zeros begins
    with 0 too (the first try took it for a sample; the gate's `heads`);
  - a slot is not taken for the next in line when its stage has gone further
    than it: it has missed 128 samples, or 256, which the 7-bit number hides;
  - 32 bits are enough only while a stage cannot go round them between two
    words of a slot, so after every 4096 batches each slot's next word goes
    the whole way (`SK_AHEAD_FLUSHES`; the gate's `round`);
  - `sk.stale` is asked once a burst, after the burst is read: it is set
    before the packer goes on, so before any word it is about.
- **The EEPROM's CRC-32** (U-Boot's, over the 1020 bytes after it) is
  checked and said (`hw.eeprom_crc`), never acted on: which boards and
  clones ship with a wrong one is not known.

**Measured** on hra3's 122.88-16 (2026-12-31, the live streams: 16 slots,
2.7 MS/s; 1 to 2 min each, then 1 min with four fast receivers; the runs with
the batch alone lay within 40 min):

| | agent 0.14 | batch 0 | batch 16 alone | **0.15: both** |
| --- | --- | --- | --- | --- |
| the reader, % of a CPU | 57.8, 57.7 | 60.4, 60.4 | 51.1 … 52.5 (4 runs) | **27.7** |
| … with 4 fast receivers | 68.4 | 71.2, 71.5 | 62.3 … 64.9 | **39.0** |
| … its longest lag then | 215 ms | 256, 231 ms | 124 … 216 ms | **20 ms** |
| … Fast RX, 99 % of the packets\* | 176 ms | 199, 194 ms | 91 … 132 ms | **17 ms** |
| … Fast RX, the median\* | 3.8 ms | 3.8, 4.4 ms | 3.2 … 3.5 ms | **1.1 ms** |

\* How much later than the earliest packet they come, not the whole way from the
antenna.

No overrun, sync or missing tick in any of them, and the sender's CPU did not
change. Pavel measured the batches on OK2PMU's own board, in an agent 0.12: the
reader 94.9 % of a CPU → 65.3 % at 4 224 kS/s, 72.3 % at 4 512; the short way
has not been measured at such a rate.

- Batch 0 runs 0.14's instructions for every word and still took 2.6 points
  more: where the compiler puts the code and the data is worth that much, and
  a smaller difference between two builds says nothing.
- The next line of a slot's buffer fetched ahead (`pld`) for every word: 28.7
  and 40.3 %, no gain, not kept.
- The board's idle time in `/proc/stat` is no measure (0.14's run had 170 of
  its 200 ticks a second); the threads' times are.
- `PIN_FX_MAX` (the threads let go from three fast receivers on) was chosen
  with 0.14, when four filled both CPUs. It wants another look.

Gate `rp-batch` (`src/rp_batch_test.c`, with Pavel's two tests): both builds
give agent 0.14's datagrams byte for byte and the same state after 24 sequences
of random words and after a word of each of the 65 536 beginnings, with 506 940
positions shown instead of 5 775 382. After a change of the loop run a thousand
sequences by hand (`fuzz SEED`): 24 missed the word of zeros, 300 did not. It runs
the threads in turns and on x86: it says nothing about two threads at once on
the ARM.

## The hardware watchdog (agent 0.9)

2026-12-08, hra3's board: its kernel oopsed in `show_vfsmnt` (a corrupt
mount list, after a day of uptime and a burst of `cdns-i2c` timeouts), so
every read of `/proc/mounts` segfaulted. The fast-RX install's
`mount -o remount,rw` died with exit 139, and then `df` and `sync` did too.
A forced `reboot -f` over ssh hung the board, and nobody was at the station
to pull the plug. So the agent now drives the Zynq's own watchdog
(`/dev/watchdog`, cadence_wdt):

- start.sh passes `--watchdog 30` where `/dev/watchdog` exists.
- The agent arms it only after 120 s of running (`--watchdog-after`). An
  agent that crashes at boot never arms it, so a bad install cannot become
  a reboot loop.
- It arms only where the kernel's `nowayout` is 0
  (`/sys/class/watchdog/watchdog0/nowayout`, else cadence_wdt's module
  parameter); a kernel that does not say is left alone.
- A thread feeds it every 10 s while the P1 server's loop turns (at least
  once a second); 10 s without a turn = no more feeding.
- SIGTERM or SIGINT (stop.sh's killall: Uninstall, a reinstall) writes the
  magic `V` and closes it, so Pavel Demin's servers after an Uninstall are
  never reset by it. A crash leaves it armed: the board restarts and
  start.sh brings the agent back.

`ctl status` carries `watchdog` (off | waiting | armed | refused) and
`watchdog_s`; status.json `redpitaya.watchdog`; Statistics → Red Pitaya
shows a tile. Gate `rp-watchdog`, with a file as the device.

**Agent 0.12: the watchdog resets the board** (2026-12-17). Agents 0.9–0.11
armed and fed it, but on Pavel Demin's image a hung board would never have
restarted. cadence_wdt resets the board only where the device tree says
`reset-on-timeout`. Pavel Demin's 5.4.49-xilinx device tree does not (node
`amba/watchdog@f8005000`: `timeout-sec` only), so the driver starts the
Zynq's SWDT with its interrupt alone. The mode register then reads 0x35
(WDEN, IRQEN, a 16-clock reset pulse). On a timeout the kernel prints
"Watchdog timed out. Internal reset not enabled" (IRQ 48) and goes on. The
image has `/dev/watchdog` (misc 10:130 → watchdog0 →
`f8005000.watchdog`, driver `cdns-wdt`) and `cadence_wdt`'s `nowayout` is 0
(`/sys/module/cadence_wdt/parameters/nowayout`; no `CONFIG_WATCHDOG_SYSFS`,
so `/sys/class/watchdog/watchdog0/nowayout` is missing).

So, once armed, the agent turns the reset on itself:

- It does this only where `/dev/watchdog` is that device, bound to
  `cdns-wdt`, and the register says the watchdog runs (WDEN).
- It maps the SWDT (`0xF8005000`) through `/dev/mem` and writes the mode
  register (ZMR) with its key `0xABC << 12`: RSTEN on, IRQEN off, the pulse
  lengths kept. 0x35 becomes 0x33.
- It does this after its last ioctl, because `WDIOC_SETTIMEOUT` restarts
  the driver, which rewrites the register.
- The driver's keepalive writes only the restart register, so the bit stays.
  Every feed checks it again and sets it again if something rewrote it
  (logged once).
- The magic close (the driver's stop) clears the whole register as before,
  so an Uninstall still disarms it.

`ctl status` `watchdog_reset`: true = a hung board restarts (about 40 s:
10 s with the server stood, then the 30-s timeout), false = it is not
running, null = not the Zynq's own watchdog (or an agent before 0.12). The
page shows an armed watchdog without `watchdog_reset` true as a warning.
Gate `rp-watchdog`: a file stands in for the SWDT's page
(`--watchdog-regs`). Not seen on the board yet: a real reset by it (the agent
stopped with SIGSTOP; it needs someone at the station in case the board does
not come back).

The reason for a restart can be read afterwards from SLCR
`REBOOT_STATUS` (`0xF8000258`). Bits 16–22 are SWDT, AWDT0, AWDT1, SLC_RST
(the kernel's own restart: `reboot`, or a panic, since `kernel.panic=120`),
DBG, SRST_B and POR. They stay set until the next power-on. The image has
no `devmem`: agent 0.13 reads it at every start and says it in its log
(before that, a small static C program that maps the page). A second restart
for the same reason adds nothing to it: which one is new is told by what is
missing — no POR alone, no SLC_RST. The logs are in RAM (`/` is tmpfs) and
are gone after a restart; what 0.13 sent before it is on the PC (below). On
2026-12-17 hra3's board read 0x00480000 (POR + SLC_RST). Its stream had
stopped 2 minutes before the restart, which points to a kernel panic.

2026-12-28 it read 0x00410000 (SWDT + POR), as on 2026-12-23: with no other
reason in it, the restarts of 12-23 (two), 12-24 and 12-28 were all the
agent's watchdog. On 12-23 09:21Z the stream ran until the reset (a false
trip); on 12-28 it seems to have stopped about 10 s before. What stood was
never known — hence the next section.

## The board's log on the PC (agent 0.13)

(Dan, 2026-12-28.) The agent keeps its last 512 lines and the kernel's
(`/dev/kmsg`, with their level) and sends each to the PC that manages the
board the moment it is written; the PC keeps them in
`<state>/ionospotter/rp-log.txt`.

- **Who gets it**: `ctl log IP PORT TOKEN RUN SEQ`, on the root-only control
  socket. rp_manage says it over ssh with every status (10 s), before the
  status itself; only to an agent that says 0.13 or later. IP is this PC's
  address towards the board, TOKEN 128 random bits of this run of
  IonoSpotter, SEQ the last line up to which it has them all. Up to four
  listeners; one not heard for 10 min gets no more. `--redpitaya` on the
  command line never asks: it would write the service's file.
- **On the wire**: UDP, text, ≤ 1400 bytes —
  `SKRL1 <token> <run> <now ms> <oldest line kept>`, then a line each
  `<seq> <ms> <a | k0…k7> <text>`. ms is the board's uptime: it has no clock
  (its date is 2020), so the PC reckons UTC from "now" in the same datagram.
  run is a random number of the agent's start.
- **A lost datagram** is sent again with the next status: the PC says the
  last line without a hole before it, and writes nothing twice. A restart of
  IonoSpotter goes on from the file's last line.
- **Its own socket**, not the stream's (SKRS): the PC closes that one 2 s
  after the last packet, and what matters is written later.
- **What it says**: everything the agent logs; at its start the reasons in
  REBOOT_STATUS; every 1 s it looks whether the server's loop (what the
  watchdog waits for) and the stream's datagrams move — a stand of 3 s (the
  loop: again at 10 s) is a line, with every thread's name, state and the
  kernel function it waits in, and a line when it goes on. The watchdog
  gives up 10–20 s after the loop stops and resets 30 s after its last feed,
  so the lines have time to leave. A sleep of 1 s that took over 2 s = "the
  board stood". These looks take no lock (a lock may be what stands) and
  decide nothing: feeding the watchdog is as before.
- **The kernel's lines** are cut at 100 in 10 s (the boot's come whole), so a
  driver that repeats itself pushes nothing else out.
- **On the PC** (`src/headless/rp_log.c`, thread `rp-log`): the socket is
  bound to that one address, never to all of them; a datagram without the
  token is dropped; control bytes become spaces. The file is 1 MB at most,
  the one before it `rp-log.1.txt`. The agent's lines and the kernel's
  errors (levels 0–3) go to IonoSpotter's log as well (the Log tab, for the
  manager only: *redpitaya: its agent, 17:37:31Z: …*).
- **What it cannot catch**: a kernel that stops at once, and a dead network —
  a line that cannot leave goes with the reset. A file that ends without a
  word before a restart says just that.

Gates `rp-log` (the agent: tests/rp-log.sh), `rp-manage` (the PC, against
the real agent). Not on a board yet: which kernel functions its `wchan`
names, and whether its `/dev/kmsg` is there, the first install shows.

## The boards (agent 0.10, docs/BOARDS.md)

The agent runs on the STEMlab 122.88-16, the STEMlab 125-14 (Zynq-7010 or
7020) and the TRX-duo (Red Pitaya-compatible); one binary, one table
(`rp/agent/boards.h`, the same file the PC reads).

- **Which board** it finds itself at start: the Zynq's id (SLCR
  `PSS_IDCODE` at `0xF8000530`, 7z010 / 7z020), the EEPROM's `hw_rev`, and
  for a 7z010 without a Red Pitaya `hw_rev` the card's hints (hostname
  `trx-duo`, a `_trx_duo` app, `trx-duo.apkovl.tar.gz`); a 7z010 whose
  EEPROM says STEMlab 125-14 on a card of `_trx_duo` apps is a TRX-duo too
  (Dan's carries `STEM_125-14_v1.1`) — `sk_board_detect`, `source` hw_rev |
  zynq | image | guess | conflict | unsupported. `--board KEY`
  (122-16, 125-14, 125-14-z20, trx-duo) overrides it; `--sim-board` and
  `--sim-bit-board` are the gates' stand-ins.
- **Its bitstream must be the board's**: IonoSpotter's 0.8 says whose it
  is in status word 8 and its clock in word 9 (a 0.6/0.7 is the
  122.88-16's). Another board's bitstream is **not driven** — no register
  written, no Protocol 1, `mode` monitor, `fpga.mismatch` true — and the log
  says to reinstall. An unknown board takes the bitstream's (the
  configuration logic took it, so it is for this part).
- **The clock** of every phase increment, rate and Nyquist clamp is the
  bitstream's word 9 (else the board's): 125 MHz on the 125-14 and the
  TRX-duo.
- **8 slots** (the Zynq-7010's bitstreams): Protocol 1 instance A only (it
  serves slots 0–7); the second IP stays free and SKRS serves all eight.
- **Watching only** (`--fpga none`, and by itself on a 125-MHz board's
  stock bitstream or another board's bitstream): no Protocol 1, no
  register, no FIFO — the board's own receiver (Pavel Demin's
  `sdr_receiver_hpsdr`, fventuri's `_trx_duo` / `_125M`: one IP, its own
  register map) keeps its server; `ctl status` (temperature, load, uptime,
  the board) and the watchdog go on, `ctl sel` is refused.
- **The SKRP reply** adds 0x24 the board's id, 0x25 the ADC's bits, 0x26–0x29
  its clock in Hz (big-endian). A plain discovery is still Pavel's reply
  byte for byte. The PC reads them (`SkimHpsdrInfo.agent_board`,
  `agent_adc_bits`, `agent_adc_hz`) into the source's status.
- **The PC's side** (F4): status.json `rp_board` {key, name, from, adc_bits,
  adc_hz, f_max, fs_dbm, slots, fast, stock_rate_max} — the board as its
  agent says (`from` agent), else rp_manage's probe (`probe`), else the
  probe of an earlier run (`last`, `<state>/rp/board`); null = not known.
  The source takes the board's limits: on SKRS the bands' streams against
  the bitstream's slots (a TRX-duo's 8: "the bands take 11 slots …, the
  bitstream on the TRX-duo has 8"), on a 125-MHz board's own receiver
  192 kHz at most. Fast RX: the PC takes a tuning up to the highest
  Nyquist of a board with a fast variant (62.5 MHz; `fastrx.c`), the agent
  holds its own board's, the page tunes up to `rp_board.f_max` (every board
  has a fast variant since 2026-12-14). Gates `rp-boards` (the PC's discovery,
  the stock limit, the agent without it), `rp-skrs` (the TRX-duo's slots,
  `rp_board`).
- **The config** (F5): `[rp] board` = auto (blank, the default: found) or
  a key — `122-16`, `125-14`, `125-14-z20`, `trx-duo`. Named, it is the
  manager's word for rp_manage (`skim_hd_rp_set_board`, `--redpitaya` too,
  `--board` still wins), the source and `rp_board` (`from` config, after
  the agent's own word), and the config is counted against that board
  (`skim_hd_config_board_misfit`): SKRS's bands against its bitstream's
  slots (`band b9: the bitstream on the TRX-duo … has 8 slots`), no
  `skrs-fast` where it has no fast variant, on the board's own receiver
  no second IP on a 125-MHz board (no `ip=b`, `ip=ab`, `mode=extended`;
  `in=12` phases on its one IP), 192 kHz at most there, and none at all on
  the 125-14 Z7020 (stream=skrs). With auto the bands count against 24
  (`SKIM_HD_SLOTS`, the most a board has) and the board found is checked
  by the same function: a warning in the log, `rp_board.misfit` in
  status.json (null = it fits). `[rp] fs_dbm` (−30…+30, blank = the
  board's, boards.h) is the input's full scale for the S-meter:
  status.json `fs_dbm` (in effect, the board known or not),
  `rp_board.fs_dbm` and `fs_dbm_board`. Both keys are the page's to edit.
  Gates `config`, `rp-skrs`.
- **The page** (F6): `/api/config` carries the boards' table (`boards`, with
  `stock_name`); app.js's `boardNow()` = Settings → Receiver → Board (step 2,
  `rp.board`) or the board found (status.json `rp_board` from the agent or
  the probe, else `/api/redpitaya`'s probe — never `[rp] board`'s own echo).
  From it: `slotsMax()` (the board's slots, 16 on the fast variant), `twoIps()`
  (config.c's rule: on a 125-MHz board's own receiver IP B's receivers are
  0, the IP column's B and A + B disabled, the diagram one row), Stream's
  choices (the board's own receiver by its name and top rate, none on the
  125-14 Z7020; the fast variant only where it exists), the 384 kHz rate
  disabled on a 125-MHz board's own receiver, the free IPs for another
  client (an 8-slot bitstream has IP A's eight only), the inputs' note
  (the 125-14's 1 MΩ / LV-HV jumper also as a warning on Antennas), the
  `fs_dbm` field (advanced, under Rate, clock and inputs; its placeholder
  the board's), Install's words (beside the board's own receiver, not in
  place of it), the Fast receivers tile hidden without them; a warning
  under Board where the form does not fit it (config.c's misfit, by the
  form) or IonoSpotter found another board. The guide: the original
  receiver's name, size and rate by the board (one IP of 8 at most 192 kHz;
  shared = nothing left — it says so), the bitstream's slots. The
  S-meters (waterfall, Fast RX) are dBFS + status.json `fs_dbm`; Fast RX
  tunes up to `rp_board.f_max`. Statistics → Red Pitaya: a tile with the
  board, its ADC's bits and clock. Looked at in headless Chromium against
  the simulated TRX-duo and 122.88-16 (agent `--sim-board`) and with `[rp]
  board` naming another board than the one found.
- **`ctl status`** adds `hw` {id, key, name, zynq, idcode, source,
  trx_image, adc_bits, adc_hz}, `mode` p1 | monitor (+ `monitor`, why),
  `needs_reboot` (fventuri's `/tmp/needs-reboot`), and in `fpga` the
  bitstream's `board` and `adc_khz`; `board` stays the `hw_rev` string.
- **A stop turns the DMA off**: SIGTERM / SIGINT on IonoSpotter's bitstream
  writes control word 0 = 0 (slots and the ring writer off) before it
  goes, so a reload of the PL never meets the ACP writing (BOARDS.md
  "fventuri's reboot guard").

Gate `rp-boards` (`rp_agent_test --boards`): the detection on every
`hw_rev` and Zynq, the agent as a TRX-duo (8 slots, one instance, a stream's
tones), a 125-14 (14 bits), `--board`, another board's bitstream, a
125-MHz board's stock receiver and `--fpga none`. On a real TRX-duo the
agent 0.10 ran on 2026-12-13/14 (BOARDS.md "Live checks": the detection,
monitor mode beside the board's own receiver, bitstream 0.9, the fast
variant); nothing of it has run on a 125-14 yet.

## IonoSpotter's own bitstream (agent 0.6, `docs/FPGA.md`)

Settings → Receiver → Stream calls it **IonoSpotter's own bitstream**
("Decoder bitstream" until 2026-12-04, Dan); SKRS is the name of its wire
and of the config's value (`[rp] stream=skrs`), not of the choice.

`fpga/projects/ionospotter_rp_122_88` is a bitstream of our own: 24 slots
(DDCs) at a rate each, written by DMA into a ring in DDR, every sample
with its hardware index. Agent 0.6 tells it from the stock one by its
status word (`--fpga auto`), serves both P1 instances on its slots
exactly as on stock, and adds SKRS — every slot at its own rate to the
skimmer (`[rp] stream=skrs`). The design, the register map, the wire and
the measurements are in `docs/FPGA.md`. On stock the agent behaves as 0.5
(its look for the status word is a bus error there — caught since
2026-11-27, it killed 0.6 at once before).

**The PC's UDP buffer.** 13 SKRS streams are ~5 600 datagrams/s
(7.6 MB/s) on one socket; Debian's `net.core.rmem_max` (208 kB) holds
~30 ms of them, and hra2 lost 0.1–0.3 % of the IQ with all bands on. The
client asks for 16 MB, P1 and SKRS alike (8 MB until 2026-11-28;
`SO_RCVBUFFORCE` when allowed, else up to rmem_max);
`/etc/sysctl.d/90-ionospotter.conf` with `net.core.rmem_max=16777216`
gives it. `--install-service` offers to write it (sudo, on a yes), the log
and the Status page (local users) say when it is under 8 MB (`service.h`:
`skim_hd_rmem_max`, `SKIM_HD_RMEM_WANT` 16 MB, `SKIM_HD_RMEM_MIN` 8 MB;
status.json `rmem_max`, `rmem_command`).

## Both IPs for the skimmer (config, `source_hpsdr_p1.c`)

`[bands]` lines take `ip=b` (the band comes from IP B, mvl0, DDC 8–15) and
`in=2` (from the ADC input IN2): up to 8 bands an IP, 16 in all. IP A is
`[radio] host` as always (searched as before); once it streams, IP B starts
with the ip=b bands — its address from `[rp] b_host`, else from the agent's
discovery reply (bytes 0x1D–0x20: the other instance's IPv4), at `[rp]
b_rate` (default the radio's rate), with A's clock correction. B busy
(another client) or silent is retried every 3 s and never stops A or the
skimmer; it is taken over only with `--take-over` for that start. Every
band carries its own IP's rate (`SkimHdBand.rate`): the pipelines, the
waterfall (`hello.bands[].rate`), FT8/JS8/WSPR's dial coverage. `ip=b` is
`type=hpsdr-p1`'s only, and a config whose every band is ip=b is refused
(that is a single IP: put B's address in `[radio] host`). A worker takes
each band at its own rate (since 2026-12-17, `docs/HUB.md`; one rate
before). Gate `rp-two-ip`: ionospotter on the real agent in `--sim`.

The statistics (version 9) keep 16 bands and the board's series: FPGA °C
(peak), its load (managers and the LAN only), Mb/s from each IP (every
client's, from the agent's tx bytes), the FIFO overflows a minute (both
instances and the skimmer bitstream's ring overruns; managers and the LAN
only) and, on IonoSpotter's own bitstream, each input's loudest ADC peak (of
the 5-ms windows the statuses sample) and the 5.3-ms windows it clipped in
(the agent's `clip_n1`/`clip_n2` totals) — from the agent's status every
10 s while it runs the board; the counters as differences (an agent
started anew counts from zero).

## 384 kHz

Since 2026-11-25 the config takes 384 kHz (`[radio] rate`, `[rp] b_rate`)
with 4 receivers an IP at that rate (`SKIM_HD_IP_RX_384`: F0's safe
figure; agent 0.3 may carry more, not measured live). The engine already
ran 384 kHz from TCI: 3072 CW channels a band. The cost is on the PC:
one band with CW and RTTY took **54 % of a core at 384 kHz against 8 % at
96 kHz** (hra2, the agent's sim tone, 20 s) — about 7×, more than the 4× of
the rate. Settings says so beside the option. Worth a profile before
anyone runs several bands at 384 kHz.

## Live run of the skimmer on the agent (2026-11-25 22:16–22:28 UTC)

The development build replaced the hra2 service on its live config (5
bands on IP A, SkimSrv on IP B), with its own copy of the state.
- 10 min: 0 FIFO overflows, IQ lost 0 % (one minute 0.003 %, as on
  Pavel's server). The feed and skimmer-compare ran on. Stats v7 became
  v8 and the board's series filled (FPGA ~80 °C, load 0.4).
- `in=2` on 17 m: the agent showed RX5 on IN2 (`sel` 0x10), set by the
  skimmer's ADC word, and back to IN1 at the next start without it.
- **Counters**: eth0's `tx_bytes` is **32 bits** on the 32-bit ARM (it
  wraps every ~8 min at 68 Mb/s), mvl0's is 64. mvl0 (passthru macvlan)
  counts on eth0 too. So IP A's Mb/s = Δeth0 (mod 2³²) − Δmvl0: 27.5 and
  41.2 Mb/s, as 3200 and 4800 datagrams/s predict.
- Not run: both IPs for the skimmer (SkimSrv holds B), and CPU load on
  hra2 (the skimmer will run on a stronger PC — Dan).

## The page

- **Settings → Receiver**: Source and Hosts; Stream, Rate, Clock ppm;
  Inputs (`[rp] mode`: Custom = both inputs into one set of 16 receivers,
  each band its antenna; Split = IN1 → IP A, IN2 → IP B, the antenna then
  names the IP), Rate IP B, Address IP B (empty = the agent names it).
- **Stream** (Dan's test rounds, 2026-11-27): Original from Pavel Demin
  (P1, `[rp] stream=p1`) | IonoSpotter's own bitstream (`skrs`) | the same
  with the fast receivers (`skrs-fast`); the choices and their names go by
  the board (F6 above). Install takes the bitstream Stream asks for
  (`rpBitWant` in app.js: stock | ionospotter | ionospotter-fast →
  `/api/redpitaya` `action=install&fpga=…`; on the command line
  `--redpitaya install` keeps what the card loads, `install-fpga`,
  `install-fpga-fast`, `install-stock` choose), and the card warns while the
  board runs another bitstream than Stream asks for, or an older build's
  agent or bitstream ("— Install puts it right").
- **Settings → Receiver → Red Pitaya** (the board's card, `#rp-card`): a
  diagram drawn from the form as edited (below), the board's state, Connect
  (the password field appears only when the board does not know the key),
  Install/Reinstall, Uninstall, "even while another client streams", and
  on an IP this skimmer takes no band from the inputs another client gets
  (`sel`, kept on the board).
- **Four steps and Install** (0.14.0; Dan, 2026-12-08: "nemá tápat, má se
  to stát samo"): `.rp-steps` — 1 connect, 2 the stream chosen, 3 put it on
  the board, 4 save — each with its state in its row (`rpStep`) and a
  button of its own; **Install** (`rpGo`) runs them in order. Connect: with
  no key on the board yet, once more with the typed password, else
  `changeme` (`RP_PW_DEFAULT`, Pavel Demin's image's), never kept on the
  page. Step 3 is skipped while `rpUpToDate`: the board runs the bitstream
  wanted, and this build's agent and bitstream by SHA-256 — rp_manage's
  probe reads the card's `sha_agent`, `sha_bit`, `sha_bit_fast`,
  `/api/redpitaya` carries this build's `agent_sha`, `bit_sha`,
  `bit_fast_sha` (gate `rp-manage`); an install that ends without them
  says so. Step 4 is the form's own Save (the summary of what changes, the
  restart). The guide installs by its own way (`wzInstallFpga`, below).
- **The board's diagram** (`boardSvg` in app.js; Receiver, Bands & modes,
  and the guide's plan through `wzDiagram`): the antennas in their input's
  colour, a cell a receiver or slot in its band's colour with its input's
  stripe, Φ joining a phased band's cells, the IPs and who takes them
  (`ipWho`: this spotter, another program, free). Another program holding
  IP B while a band is phased on `ip=ab` = phasing on IN1 alone: said on
  the diagram, "⚠ Φ off" in Bands & modes, "Φ off · IN2 missing" on
  Status. An IP this spotter leaves to another program (or free) is fed by
  a dashed line from the input its receivers get (`otherInputs`, Dan,
  2026-11-28 — the diagram had IP B on IN2): Split → IN2 on B; else the
  agent's `sel=`; else Pavel's start.sh, which puts every receiver of both
  IPs on IN1. The fast receivers are counted in its legend, not drawn
  (FASTRX.md "Not done yet").
- **Settings → Bands & modes**: one antenna column (IN1, IN2, or "both —
  combined Φ") and, on Pavel Demin's original, an IP column that says where
  the band's receivers are taken (A, B; for both antennas "A · 2
  receivers", "B · 2 receivers" or "A + B · 1 on each"); receivers numbered
  per IP (A·RX1…, B·RX1…), 8 per IP; the Mb/s of each IP and both together.
  **Settings → Station → Antennas** names IN1 and IN2.
- **Statistics → Red Pitaya** (only with the agent, or its history): FPGA
  °C, uptime, load (not public), each IP streaming and its Mb/s (the
  client's address for managers only); FPGA °C and Mb/s A/B over time.
  status.json `redpitaya` carries it; `status_public` scrubs addresses and
  the load and memory. On IonoSpotter's own bitstream each band's slots on
  or off and why (status.json `rp_bands` {band, slots, on, why}: the pause's
  reason, else "unused" — FPGA.md "Heat"). The board's restarts are ↻ on
  its temperature chart (stats `rp_boot`, a sum a bucket): its uptime fell
  in the agent's status, or no IP answered for ≥ 90 s and then one did
  (its boot takes ~3 min) — one restart seen both ways within 30 min counts
  once. Why: 2026-12-02, four restarts in four days with nothing in its
  temperature, load or traffic before them. The reason itself is in SLCR
  REBOOT_STATUS ("The hardware watchdog").

## The setup guide (`wzOpen`, `wzPlan`, `wzApply`, `wzFinish` in app.js)

The guide (Dan's test rounds from 2026-11-27; what a user sees: MANUAL.md
"The setup guide") fills the Settings form; it never saves by a way of its
own. `wzOpen` reads the form into it; its steps (`WZ_STEPS`):

- **station** — call and locator, first (2026-12-05);
- **radio** — the source and the host;
- **board** — "Which board is it?" (2026-12-14): a card a board from
  `/api/config` `boards`, what was found and how (`wzFound`: the agent's
  word, rp_manage's probe, the last time), **Detect it over SSH**
  (rp_manage's connect and probe: the root password once, `changeme`
  first, the key left there as Install does); the pick saved as `[rp]
  board`;
- **ant** — one or two antennas, their names, phasing yes or no;
- **share** — the board shared with another program, asked only where the
  board has a second IP to leave it (the 122.88-16 on Pavel's receiver);
- **stream** — IonoSpotter's own bitstream, the same with the fast
  receivers, the board's own receiver, in this order (asked since 2026-11-30,
  Dan: the guide had chosen it by itself). The first is the one recommended
  and what a new spotter (no callsign yet) has chosen in advance (Dan,
  2027-01-01; before, the original while the bands fitted it); a running one
  keeps its own. The bitstream only while the board is not shared: then the
  board's own receiver is chosen, and the choice before comes back with *No*;
- **bands** and their width — on SKRS each band as wide as its CW and
  digital part (`WZ_FIT`, the rates of FPGA.md "Why"), its centre from the
  band's low edge; or one width for all;
- **modes** and the CW engine (a new spotter: v4.1 DeepCW, marked
  recommended — `.rec`);
- **server** — the IonoSpotter Panorama (`WZ_SERVER`, `wzSrvCap`): share
  the spots and the RX, or not now; nothing chosen in advance since
  2026-12-27 (SERVER.md "Asking");
- **plan** — what will be done, with the board's diagram.

`wzSkip`: board, stream and server only for a Red Pitaya (a worker's hub
sends, a test signal is never sent); a worker (`hub`) has no antennas; bands
and modes are skipped where the stream is a Zynq-7010's Fast RX alone (nothing
is decoded).

`wzPlan` places the bands: on Pavel's receiver shared with another program
a phased band takes both antennas on IP A (`in=12`), IP B left to the
other — 4 phased bands at most; alone, `ip=ab`, one receiver on each IP —
8; unphased bands fill IP A, then B; 4 receivers an IP at 384 kHz; a
125-MHz board's own receiver has one IP of 8, nothing left when shared
(the guide says so). On SKRS the bitstream's slots (`wzSlots`: the board's
`slots`, or `fast_slots` beside the fast receivers), a phased band
`in=12`.

`wzFinish`: **Save and start** — `wzApply` fills the form; where the plan
needs a bitstream other than the board's (`wzFpga`: SKRS wanted and not on
the board, or the board's receiver wanted while it runs ours) and *Install
it now* stays ticked, `wzInstallFpga` connects (the root password if
needed) and installs, and the guide waits for it (2026-12-04); a board that
did not take it means nothing is saved, the form stays filled. Then the
form's own submit: its checks, the summary of what changes, the restart.
**Review first** fills the form (and installs as asked) without saving.

## Managing the board from the skimmer (`src/headless/rp_manage.c`)

Settings (`/api/redpitaya`, managers) or `ionospotter --redpitaya CMD
[--board KEY] [HOST]`, CMD = connect, probe, status, install,
install-fpga, install-fpga-fast, install-stock or uninstall — the system's
`ssh`, no SSH library, started by
`skim_hd_spawn_run` (clone(CLONE_VFORK), never GSubprocess: "Rules for
work on the board"):

- **Connect.** The skimmer's own ed25519 key (`<state>/rp/id_ed25519`), the
  board's host key accepted on the first connect and checked after
  (`<state>/rp/known_hosts`; a re-imaged card needs that file removed), one
  ControlMaster connection kept 10 min (a probe then takes 0.6 s). When
  the board does not know the key, the root password is asked for once:
  ssh's askpass is the skimmer itself, fed over a unix socket — never in
  argv, the environment or a file, never stored — and that one run appends
  the key to `/root/.ssh/authorized_keys`. The page fills the field with `changeme`
  (Pavel Demin's image's default; Dan, 2026-12-04) — typed over when the
  board has another; it is still sent once and never kept.
- **Why no `lbu commit`.** The board runs from RAM; `lbu commit` would save
  the key, but also every other change pending in its /etc (rp-f08908 had
  some, `lbu status` 2026-11-25). Instead the install keeps the key on the
  card (`apps/ionospotter_rp/authorized_keys`) and the skimmer's start.sh puts
  it back at each boot. Until the install, a reboot forgets the key: the
  password once more. The install picks the key for the card by its body
  (plus any key tagged ionospotter or skimmer-for-linux), merged into what
  the card held — never by the comment alone: a key made before the rename
  says `skimmer-for-linux@…`, the 0.10.0 install's `grep ionospotter`
  wrote an empty file, and after rp-f08908 rebooted (2026-12-02 08:36Z)
  the decoder could no longer reach it — no FPGA °C, load or Mb/s in the
  Statistics. A password connect with the agent installed now writes the
  key to the card too, so the one password repairs such a board.
- **Probe.** EEPROM `hw_rev`, the Zynq's id (busybox `devmem 0xF8000530`,
  else the kernel's `/sys/devices/soc0/soc_id` — fventuri's busybox has no
  devmem),
  the hostname, `trx-duo.apkovl.tar.gz`, the stock apps on the card (every
  name any board's receiver has), `uname -m`, Alpine's release,
  `/dev/xdevcfg`, `/tmp/needs-reboot`, whether start.sh is ours and which
  bitstream it loads, the agent's version, the stock servers, the SHA-256 of
  every `ionospotter_rp_*.bit` on the card, eth0's and mvl0's addresses —
  and Protocol 1's busy byte from each IP. From these the board
  (`sk_board_detect`, the agent's own function — rp/agent/boards.h through
  `src/headless/rp_boards.c`): `board` {key, name, why, zynq, stock_app,
  fpga_board, …} in `/api/redpitaya`, with the table of every board
  (`boards`) and this build's file for the board found (`bit_file`,
  `bit_sha`). The manager's word wins: `[rp] board` (`skim_hd_rp_set_board`)
  or a job's `board=` / `--board` (why `config`) — unless the Zynq says the
  other part (`zynq_conflict`: that board's bitstream would not load).
- **Install, by the board** (docs/BOARDS.md). It refuses: a Red Pitaya
  model IonoSpotter does not run, a board not known (name it), `[rp] board`
  against the Zynq, a card without `/dev/xdevcfg`, **`/tmp/needs-reboot`**
  (fventuri's guard: the manager switches the board off and on — never a
  remote reboot), the board's own receiver where it has none (the 125-14
  Z7020) or is not on the card, a fast variant the board has not (every
  board has one since 2026-12-14; on a Zynq-7010 the 4 fast receivers
  alone, BOARDS.md "Fast RX alone"), a bitstream this build does not
  carry. What it
  writes:
  - **the 122.88-16**: as below — the agent in place of Pavel's two
    servers on his bitstream or IonoSpotter's, mvl0, both IPs; the backup
    `start.sh.pavel`.
  - **a 125-MHz board's own receiver** (the 125-14's Pavel
    `sdr_receiver_hpsdr`, the TRX-duo's fventuri receiver): start.sh runs
    that app's own start.sh (its bitstream, its server, its reboot guard),
    then the agent with `--fpga none` — watching only, eth0, no mvl0.
  - **IonoSpotter's bitstream for a 125-MHz board**
    (`ionospotter_rp_125_14.bit`, `_125_14_z20.bit`, `_trx_duo.bit`, each
    with its `_fast.bit`):
    loaded unless `/tmp/needs-reboot` is there or the file went missing —
    then the board's own receiver and the agent watching; 8 slots = eth0
    alone, no mvl0; the Z7020's 24 = both IPs. A board without a receiver
    of its own takes IonoSpotter's bitstream by default.
  - the backup on these boards is `start.sh.stock`; Uninstall puts back
    whichever is there (on the Z7020 nothing of its own is waited for).
  - every start.sh of ours stops the agent and waits for it (its `stop.sh`
    waits up to 5 s: a SIGTERM makes it stop the DMA) before the FPGA is
    loaded anew.
- **Install** (the 122.88-16 in detail): the agent to
  `apps/ionospotter_rp/` (sha256 checked after the copy) with a `stop.sh`, so
  that starting one of Pavel's apps from his web page stops it like any
  other; his start.sh kept once as `start.sh.pavel`; a start.sh that loads
  the same bitstream, makes mvl0 as his does and starts the agent with the
  inputs (`sel=` line); then that start.sh run. Another client streaming
  from either IP refuses it unless the manager confirms (`take_over`) —
  this skimmer's own stream does not count. A reinstall keeps the card's
  inputs and the first backup.
- **What start.sh checks** (agent 0.14; the checks are Pavel OK2PMU's, from
  the start.sh of OK2PMU's station — there a failed one stops the start,
  here none leaves a board without a receiver for something that is not
  sure). The install writes what it found and put there into start.sh
  (`was_hw`, `was_zynq`, `sum_agent`, `sum_bit`), and at each start:
  - a bitstream of another SHA-256 is not loaded: the board's own receiver
    in its place (Pavel Demin's bitstream on the 122.88-16);
  - an agent of another SHA-256 is said, and runs;
  - the card in another board — another Zynq, or an `hw_rev` of another
    clock (122 or 125) — loads nothing, the agent only watches. Another
    revision of the same board, or what cannot be read, says nothing;
  - `/tmp/needs-reboot` loads nothing, on the 122.88-16 too;
  - the FPGA loaded more than once since the board started is said.

  What it finds goes to `/tmp/ionospotter-rp.start`, which the agent reads
  at its start: into its log (so the PC's), `ctl status` "start_notes" and
  Settings, step 3. A file, not an option of the agent: a start.sh and an
  agent of two versions still go together.
- **One IP address, SSH by key alone** (Pavel OK2PMU's too; step 3, `adv`;
  `second_ip`, `key_only`; `--board-options one-ip|two-ips|key-only|password`).
  Both as the card has them until asked otherwise, at first two addresses
  and the password. One address (IonoSpotter's bitstream on a board of 16
  slots or more): `bind=eth0`, no mvl0 made — SKRS needs eth0 alone, and
  all 24 slots are its; an mvl0 already there is not deleted (it goes at
  the next power cycle). Key alone: start.sh puts `PasswordAuthentication
  no` before sshd's configuration at each start, only while the card holds
  a key and `sshd -t` takes it; Uninstall takes it out. The key lost: put
  the card into a PC and write `key_only=0` in its start.sh.
- **Whose start.sh.** The last line of ours is the SHA-256 of the rest
  (`# ionospotter-sum:`), so any PC tells it (`board.start_sh`): `ours`,
  `changed` since, `old` (written before 0.14, no sum), `other` (somebody's
  own that starts our agent), nothing (the card's own). A changed or other
  one goes only when the manager confirms it (`replace`; `--board-options
  replace-start`), and so does one that a boot script of the card checks
  (`boot_guard`: a `/etc/local.d/*.start` with sha256 in it, as OK2PMU's —
  with another start.sh that board would receive nothing after its next
  start). Whatever is not `ours` is kept beside as `start.sh.kept1`, `2` …,
  never over another. `sel` renews the sum, and leaves a checked start.sh
  alone: the inputs then hold until the next start, and it says so.
- **It does not run: the one before it back.** An install keeps what it
  replaces in `apps/ionospotter_rp/prev/`. When the new agent does not
  answer within 10 s of start.sh's end (40 s at most), is not this build's,
  or runs without the bitstream asked for, those files go back and their
  start.sh runs — never beside one still running: then only the card is put
  back, and it asks for the board to be switched off and on.
- **The agent follows IonoSpotter** (`[rp] auto_update`, default on; Dan,
  2026-12-30: "je potreba vyresit, aby po upgrade ionospotteru oslo
  automaticky take k update agenta"). A board whose agent is older than the
  one this build carries (by the version, never the hash: a newer one is
  never taken back, two PCs with two versions never fight) gets the same
  Install, by itself: from 20 s to 15 min after IonoSpotter starts (its own
  upgrade has just restarted it), else in the hour of `[update] hour_utc`,
  tried every 5 min. Never: while another client streams (this spotter's
  own streams, IP B's too, do not count), while somebody listens on Fast RX,
  over a start.sh that is not `ours` or `old` or that a boot script checks,
  with `/tmp/needs-reboot`, or without room on the card for the way back.
  Then it waits and says why (Settings, step 3; the log). One that did not
  run is put back and remembered (`<state>/rp/update-failed`): the same
  agent is not tried again by itself, the next one is, Install always. The
  source finds the board again by itself, `[hub] join` does not take it for
  lost meanwhile (4 min). An `old` start.sh edited by hand cannot be told
  from ours unless it has a sha256 in it; it is kept beside. Gates
  `rp-manage-start`, `rp-auto-update` (ionospotter against the fake board).
- **The board's SSH host keys.** Pavel's image makes new ones at every
  boot (only the RSA key is in its overlay — measured 2026-11-25: ed25519,
  ecdsa, dsa dated the boot), so a pinned host key fails after any reboot.
  The install copies `/etc/ssh/ssh_host_*` to `apps/ionospotter_rp/hostkeys/`
  and the skimmer's start.sh puts them back (and restarts sshd) when they
  differ: once installed, the board keeps one identity. Before the install
  a reboot shows a new key: the skimmer refuses it with the key alone
  (`host_key_changed`) and trusts it only when the root password is typed
  again (its old entry removed from known_hosts first).
- **Socket paths.** ssh's master socket and the askpass's live in
  `<runtime>/ionospotter-rp`, or `/tmp/ionospotter-rp-<uid>` (0700, ours, no
  symlink) when that path would pass a unix socket's 108 bytes; neither:
  no kept master.
- **Verified on rp-f08908, 2026-11-25** as a new user would: uninstall,
  reboot (the key gone from RAM), a skimmer state with no key and no
  known_hosts, connect with the password, install, reboot — the agent
  started by itself, the same host key, the skimmer's key still accepted;
  SkimSrv (mvl0, 8 RX) and the released skimmer (eth0, 5 RX) streamed from
  the agent with no client change, 0 FIFO overflows, the agent ≈ 38 % of a
  core for 13 × 96 kHz. A rule: after development on the board, run this
  again before a release (Dan, 2026-11-25).
- **The same with agent 0.14, hra3's 122.88-16, 2026-12-31** (Dan at the
  board; the command line, two states of their own, the live station's not
  touched): Uninstall refused while the station streamed, then done with
  `--take-over`; a power cycle: Pavel's two servers, a new host key, no key
  of ours. `install-fpga-fast` from an empty state: the root password once,
  5 s, the files on the card by their SHA-256, the station streaming again
  by itself within seconds. A restart of the board: the agent up from the
  card by itself, start.sh's checks with nothing to say, the same host key,
  no password asked, 0 overruns. (The `update` job itself, and `one-ip` and
  `key-only`, have not met a real board yet.)
  **The uninstall's `ip link del mvl0` oopsed the kernel** (5.4.49-xilinx,
  `count_subheaders` ← `unregister_sysctl_table` ← `addrconf_ifdown`), as a
  reinstall's did on 2026-12-14: the next `ip link del mvl0`, Pavel's own
  stop.sh's, in state D, his servers not started. The card was right, the
  job asked for the board to be switched off and on, and after that all was
  well. Only the kernel's luck decides (2026-12-02 it went through), so
  the uninstall deletes it no more ("Uninstall" below).
- **To give a board back to the PC that had it** after such a check: its
  `authorized_keys` and `hostkeys/` from a copy of the card into
  `apps/ionospotter_rp/`, `/root/.ssh` and `/etc/ssh`, sshd restarted.
- **Uninstall**: start.sh.pavel back, the agent stopped and waited for
  (killed after 5 s), its directory gone, then Pavel's start.sh run, with
  the agent's `mvl0` left where it is. The key stays in RAM until the next boot; the host
  keys kept on the card go, so after the next boot the board shows a new
  host key and the next connect asks for the root password (it trusts the
  new key on the password's word).
  **How `mvl0` stays** (since 2026-12-31): his start.sh runs every app's
  stop.sh — his own ends with `ip link del mvl0` — and then adds `mvl0`
  anew, and deleting it can oops the board's kernel. His files are not
  touched: for this one run, and only where `mvl0` is there, an `ip` of ours
  stands before the board's in `PATH` (`sh_keep_mvl0` in rp_manage.c, in the
  board's RAM, gone when start.sh ends) and does nothing for `link del` and
  `link add` of `mvl0`; the rest goes to the board's own. The agent's `mvl0`
  has the MAC his start.sh gives it. At the next boot there is none and he
  makes it as ever. Gate `rp-manage` runs his start.sh and stop.sh for real
  in its sandbox, with `mvl0` and without; the `ip` was tried in the board's
  own shell (a stand-in behind it). Verified on hra3's board, 2026-12-31
  00:34Z: uninstall in 4 s, no oops, `mvl0` the same interface (its ifindex),
  both his servers up and answering a discovery on their own IPs, the shim
  gone; then `install-fpga-fast` in 6 s and the station streaming again, no
  power cycle in between.
  Before: the job deleted `mvl0` first (2026-12-02, after his `ip link add`
  had hung in state D, every later `ip` behind it), which went through that
  day and oopsed on 2026-12-31. If his servers do not come up, the job says
  to switch the board off and on.
  Verified live on rp-f08908, 2026-12-02 00:59Z: Uninstall (`--take-over`,
  IonoSpotter on eth0 and SkimSrv on mvl0 streaming) done in 2 s, no process
  in state D, his two servers up, mvl0 back on 192.168.1.71 by DHCP, the
  board's load 0.5; IonoSpotter back on his server within 1 s; Install again
  (take_over) — agent 0.7 on both IPs, both clients streaming.
- **mvl0 is made once a boot and never deleted by IonoSpotter's start.sh**
  (0.16.1). Until then it ran the card's `apps/stop.sh`, which runs every
  app's stop.sh — Pavel's 122.88 one ends with `ip link del mvl0` — and
  then added mvl0 anew. On a reinstall from 0.16.0 (hra3's board,
  2026-12-14 12:22Z) that delete oopsed the board's kernel (5.4.49-xilinx:
  NULL pointer in `unregister_sysctl_table` ← `neigh_sysctl_unregister`,
  process `ip`) with the network's lock held: the next `ip link add mvl0`
  and every `ip` after it in state D, the agent never started, IP B gone,
  the board answering ping and ssh but no discovery — a power cycle at the
  station brought it back. Now start.sh runs each app's stop.sh without its
  `ip link del … mvl0` line and adds mvl0 only where `ip link show mvl0`
  finds none (at boot), keeping the one there on a reinstall, a switch of
  bitstream or of the inputs. Gate `rp-manage` runs the generated parts in a
  sandbox. The uninstall leaves it too ("Uninstall" above, since
  2026-12-31); what is started later from the board's own web page runs
  Pavel's stop.sh as it is, delete and all. A board whose reinstall hung like this needs a power cycle,
  never a remote reboot (`ip` holds the lock a reboot needs).
- **Inputs** (`sel`): live through `ctl sel`, and into start.sh's `sel=`
  when kept.
- **Status**: `ctl status` every 10 s while the agent runs the board.

The gate `rp-manage-start` runs the start.sh the install writes, whole, in a
sandbox under BusyBox's sh. The gate `rp-manage` runs all of it against a fake board (a fake ssh, the
real agent in `--sim`): the 122.88-16 as before, then the same card as a
TRX-duo (its receiver kept and watched, its bitstream and its fast
variant, `/tmp/needs-reboot`, `[rp] board` against the Zynq, an unknown
key), Dan's TRX-duo as it is (a 125-14's EEPROM on a card of `_trx_duo`
apps, why `image`; its FT8 image, whose start.sh starts no receiver), a
125-14 (a build without its bitstream), a 125-14 Z7020 (no stock receiver,
24 slots on both IPs) and a 250-12 (refused). On a real board: the
TRX-duo's probe, install, uninstall and new-user install with a power
cycle, 2026-12-13/14 (BOARDS.md "Live checks"); nothing of it has met a
125-14.

## F0 — what the stock bitstream can do beyond Protocol 1

`rp/spike/rp-spike` (run from /tmp, refuses any instance whose stock server
still runs) measured on 2026-11-25 19:06–19:09 UTC, both stock servers
stopped for it (antenna on IN1, centre 7.300 MHz / 7.030 MHz):

1. **Nothing above 384 kHz.** Rate register 80, 40 and 20 still give
   384 000 S/s (the FIFO fills at the reg-160 pace) and the samples are
   garbage: −3.4 dBFS rms, peaks over full scale, a flat spectrum without
   the broadcast carriers reg 160 shows 60–70 dB over the floor. 160 is the
   decimator's minimum. A channel wider than 384 kHz needs our own FPGA
   build — there is no "extended-lite" on the stock bitstream.
2. **The two instances are coherent.** RX1 of both on IN1, one frequency,
   FIFOs reset back to back, three resets in a row: sample lag 0, phase
   A·conj(B) 39.9° / 39.7° / 40.3° (std ≤ 0.27° over 2 s, drift < 1°),
   levels equal to 0.01 dB. A constant, calibratable offset — enough for the
   future phasing of two antennas at ≤ 384 kHz. Not yet known: whether the
   40° survives a retune (the NCO phase accumulators are not reset; a
   calibration after each tune is the safe assumption).
3. **The ARM is the limit, not the link.** One core reads ≈ 3.1 M FIFO
   words/s (8 RX × 384 kHz = 100 %; 8 × 192 k = 44 %, 8 × 96 k = 27 %,
   8 × 48 k = 18 %, the polling loop alone ≈ 18 %) — the same at reg 80/40,
   since the FIFO runs at 384 k. The UDP ceiling of 1032-byte datagrams
   (sendmmsg, 25 a call) is ≈ 28 000 pkt/s = 240 Mb/s a core, ≈ 470 Mb/s
   with two senders on the two cores (to hra2 at 1 Gb/s, 0 lost).

What an instance (one thread, one core, as in Pavel's server) can carry —
P1 puts 2 × ⌊504 / (6·n + 2)⌋ samples of n receivers in a datagram:

| receivers × rate | datagrams/s | Mb/s | FIFO + send ≈ core |
|---|---|---|---|
| 8 × 96 kHz | 4 800 | 41 | 27 + 17 = 45 % |
| 8 × 192 kHz | 9 600 | 83 | 44 + 34 = 80 % |
| 4 × 384 kHz | 10 100 | 87 | 47 + 36 = 85 % |
| 8 × 384 kHz | 19 200 | 165 | 100 + 69 — does not fit |

So both IPs together: up to 16 × 192 kHz (≈ 165 Mb/s, both cores ≈ 80 %),
384 kHz only with ≤ 4 receivers on that IP. Settings must enforce it. Ways
to more, untried: UDP GSO (`UDP_SEGMENT`, kernel 5.4 has it) for the send
side; for the FIFO side only our own FPGA (DMA instead of word reads).

**Agent 0.3 (measured 2026-11-25 21:19–21:20 UTC, rp-spike `burst`,
`rdcost`, `blast … gso`):**

- **FIFO reads.** A NEON load of 128 or 256 bits at a FIFO's base pops 2
  or 4 samples: the same spectrum as 64-bit loads, no repeated word. LDM
  (32-bit beats) reads garbage. 8 RX × 384 kHz cost 81 % of a core with
  64-bit loads and 54 % with 256-bit ones. 8 × 96 kHz: 27 % polling every
  200 µs, 20 % sleeping until a 256-sample batch is due, 14 % with 256-bit
  loads on top.
- **Only the active FIFOs.** 5 RX instead of 8 at 96 kHz: 13 %.
- **UDP GSO** (one send a batch, cut into 1032-byte datagrams by the
  kernel). 200 Mb/s cost 39 % of a core instead of 86 % with sendmmsg. The
  ceiling rises from 240 to 580 Mb/s a core, 0 lost.
- **Live, both clients** (the skimmer's 5 RX + SkimSrv's 8 RX at 96 kHz):
  the board ~22 % busy (two cores) with 0.3, against ~43 % with 0.2.
  So both IPs at 8 × 384 kHz (≈ 330 Mb/s) now fit in the ARM's budget on
  paper; not yet run live.

What this means for the modes: the **extended mode on the stock bitstream**
is P1 with the input chosen per IP (IN1 → IP A, IN2 → IP B), 8 × ≤ 384 kHz
each — the agent already does that (`ctl sel`). Wider channels
(768 k–3 M a slot) wait for our own FPGA (F6b, Vivado).
