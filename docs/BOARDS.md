# The boards — STEMlab 122.88-16, STEMlab 125-14 and TRX-duo

IonoSpotter was built for the STEMlab 122.88-16 SDR (`docs/REDPITAYA.md`)
and since 2026-12 supports two more: the **STEMlab 125-14** (Zynq-7010 and
Zynq-7020) and the **TRX-duo**, a Red Pitaya-compatible board — a bitstream
for each (FPGA.md "The 125-MHz boards"), the agent and the install by
board (REDPITAYA.md "The boards"), Settings counting the bands against
the board found (MANUAL.md "The board"). Neither of the two has decoded a
band on the air with IonoSpotter yet: the 125-14 is simulation, synthesis
and timing only; the TRX-duo went through its live checks on Dan's board
on 2026-12-13/14 with a piece of wire on each input, no antenna ("Live
checks" below) — the board's own receiver, the agent beside it, bitstream
0.9 (every slot its own carrier, twins bit-identical, 48–384 kHz with no
frame lost), uninstall, the new-user install and a power cycle, Fast RX
alone. Still open there: the level (`fs_dbm`, a generator) and IN1/IN2's
coherence (a splitter); its XADC reads 0, so it has no FPGA temperature.
This file keeps what was
established from the sources: the facts that decide the design (clock,
ADC, pins, identity, the stock firmware on each), the decisions taken on
them and who is credited. The plan
for the work is `~/.claude/plans/vytvor-navrh-implementace-pro-abundant-kazoo-of-49e1f850-62b3-4c74-a7fb-3ae13496ac80.md`
(Dan, 2026-12-11).

Dan's decisions (2026-12-11): both 125-14 variants (Z7010 and Z7020); on the
TRX-duo the stock firmware is Franco Venturi's Protocol 1 receiver and the
main path IonoSpotter's own bitstream with SKRS — no Protocol 2 client; only
the TRX-duo is at hand for live checks (the 125-14 is simulation, synthesis
and timing, then a check on a real board by someone who has one).

## Sources read (2026-12-11)

| what | where | pinned at |
|---|---|---|
| Pavel Demin's red-pitaya-notes (MIT) | github.com/pavel-demin/red-pitaya-notes | `71c3402a` (2026-09-20) — the pin `fpga/VENDOR.md` already has |
| Franco Venturi's TRX-duo port, branch `TRX-duo` | github.com/fventuri/red-pitaya-notes | `85f9a294` = tag v0.6.5 (2026-08-07), merge base `cc13b6aa` |
| the same, combined 125M/122M88 image, branch `TRX-duo-125M-122M88` | ditto | `2bc16364` = tag v0.7.2 (2026-11-07), rebased on `71c3402a` |
| Red Pitaya OS, hardware profiles | github.com/RedPitaya/RedPitaya `rp-api/api-hw-profiles/` | `0e46d643` (2026-07-20) |
| Red Pitaya FPGA, board constraints | github.com/RedPitaya/RedPitaya-FPGA `sdc/` | `728a4f37` (2026-07-20) |
| TRX-duo's published specs | cq.sk/en/trx-duo-sdr-zynq7010; Hackaday 2022-10-09; sdrstore.eu | — |

Nothing of these is copied into the tree (the 125-MHz chain's filters are
designed here, `chain125.py`); a file taken later keeps its header and
gets its row in `fpga/VENDOR.md` and README's Credits.

## The boards

| | STEMlab 122.88-16 SDR | STEMlab 125-14 | STEMlab 125-14 Z7020 | TRX-duo |
|---|---|---|---|---|
| Zynq | xc7z020 (220 DSP, 140 BRAM36, 53 k LUT) | xc7z010 (80 DSP, 60 BRAM36, 17.6 k LUT) | xc7z020 | xc7z010 (`xc7z010clg400-1`) |
| Zynq id (`PSS_IDCODE` 16:12) | 7 | 2 | 7 | 2 |
| ADC | 2 × LTC2185, 16 bit | 2 × LTC2145-14, 14 bit | 14 bit | 2 × LTC2208, 16 bit (sellers; one reader's review disputes it) |
| clock | 122.88 MHz | 125 MHz | 125 MHz | 125 MHz |
| first Nyquist zone | 0–61.44 MHz | 0–62.5 MHz | 0–62.5 MHz | 0–62.5 MHz |
| input full scale (profile / spec) | 0.25 V (≈ 0.5 Vpp, −2 dBm in 50 Ω) | 1 V at LV, 20 V at HV (jumpers) | as 125-14 | 0.5 Vpp, −2 dBm (cq.sk) |
| input | 50 Ω, transformer | **1 MΩ**, LV/HV jumpers, 50 MHz anti-alias (profile `fast_adc_low_pass_filter`) | as 125-14 | RF transformer, AC coupled |
| RAM | 512 MB | 512 MB | 512 MB (1 GB: Pro, Ind) | 512 MB |
| EEPROM `hw_rev` | `STEM_122-16SDR_v1.0/v1.1` | `STEM_125-14_v1.0`, `_v1.1`, `_LN_v1.1`, `_LN_BO_v1.1`, `_LN_CE1/CE2_v1.1`, Gen 2 `_v2.0`, `_BO_v2.0`, `_Pro_v2.0`, `_Pro_BO_v2.0` | `STEM_125-14_Z7020_v1.0`, `_Z7020_LN_v1.1`, `_Z7020_Pro_v1.0/v2.0`, `_Z7020_Pro_BO_v2.0`, `_Z7020_Ind_v2.0` | none of its own (24c64 at 0x50 in its device tree); Dan's holds a 125-14's, `STEM_125-14_v1.1` (below) |

**The ADC pins are the same on all of them.** fventuri's branch leaves
`cfg/ports.xdc`, `cfg/ports.tcl`, `cfg/clocks.xdc` and `cfg/red_pitaya.xml`
as upstream's (diff `cc13b6a..85f9a29` and `71c3402a..v0.7.2`: none), and Red
Pitaya's own constraints put both ADCs' 16 data lines, the clock (U18/U19),
the encode outputs (N20/P20) and CS (V18) on the same pins for the 125-14
(`red_pitaya.xdc`), Gen 2 (`red_pitaya_G2.xdc`), the Z7020 125-14
(`red_pitaya_z20_14.xdc`) and the 122-16 (`red_pitaya_z20.xdc`). One
`cfg/` serves every board here; the boards differ in part, clock and ADC
width only.

**Not supported** (each needs its own design, none is asked for): the
125-14 **LL** and **TI** (16-bit serial LVDS ADCs on other pins —
`red_pitaya_z20_ll.xdc`: `adc_dclk_i`, `adc_fclk_i`, an SPI-programmed
ADC), the **4-Input** (four channels, `red_pitaya_4ADC.xdc`), the 125-10,
the 250-12 and the 65-16. The Gen 2 125-14 (v2.0, Pro, BO, Ind) has the
same ADC pins, clock and width as Gen 1: expected to work, not seen.

### 14 bits on 16 pins

`cores/axis_red_pitaya_adc.v` takes `adc_dat[15:PADDING_WIDTH]` — with
`ADC_DATA_WIDTH 14` the top 14 pins, the 125-14's converter sitting on
bits 15:2 — and sign-extends to a 16-bit lane, so a 14-bit board's full
scale reads ±8192 there. fventuri's combined image builds one `_125M` set
with `ADC_DATA_WIDTH 16` for every Zynq-7010 board: on a 125-14 its two
low bits then come from pins the converter does not drive.

**Decision (F1, 2026-12-11):** IonoSpotter's bitstream for the 125-14
takes the 14-bit core (`ADC_DATA_WIDTH 14`, pins 15:2) and `skr_align`
shifts both lanes left by 2 right after it, so the 16-bit full scale, the
gains, the clip test (`0x7ffc` / `0x8000`, `skr_pack` `ADC_W`) and every
dBFS downstream stay as on the 122-16 (`sim/skr_adc_tb`). The 125-14 and
the TRX-duo do **not** share a Zynq-7010 bitstream: a 16-bit core on the
125-14 would read two pins its converter does not drive, which nobody can
check without the board; two files cost 1.2 MB. Built and measured:
FPGA.md "The 125-MHz boards".

## Telling the boards apart

- **The Zynq id** — SLCR `PSS_IDCODE` at `0xF8000530` (`slcr[332]` of the
  page at `0xF8000000`), bits 16:12: **2 = xc7z010, 7 = xc7z020**. Pavel's
  own `alpine/apps/server/server.c` reads it so to choose
  `index_122_88.html`; fventuri's v0.7.2 adds `index_125M.html` for id 2.
  Independent of the EEPROM, and the one fact that keeps a bitstream for
  the other part off the board (a 7z020 bitstream into a 7z010 is
  refused by the configuration logic — the bitstream's own IDCODE check —
  and leaves the PL empty, where a read of the agent's registers may hang
  the bus instead of raising the SIGBUS `hw_map()` catches on Pavel's
  bitstream: the part is checked before anything is loaded).
- **`hw_rev`** — the U-Boot environment in the EEPROM at offset 0x1800
  (what `fw_printenv -n hw_rev` reads and what the agent's `board_rev()`
  reads today). Its second field, before the `-`, is the clock: `122` or
  `125` (Pavel's and fventuri's `apps.start`). The model string decides
  Z7010 vs Z7020 (as a check on the id) and the variants above.
- **The TRX-duo** = id 2 and no Red Pitaya `hw_rev` (fventuri's server
  defaults the clock to 125 then). Weak hints only: hostname `trx-duo` and
  `trx-duo.apkovl.tar.gz` on the card — **fventuri's combined image v0.7.x
  sets hostname `trx-duo` on a 122-16 too**, so neither proves the board.
- **A TRX-duo may say it is a STEMlab 125-14** (Dan's, 2026-12-13): its
  EEPROM holds a 125-14's whole U-Boot environment — `hw_rev=STEM_125-14_v1.1`,
  `ethaddr` 00:26:32:… (Red Pitaya's OUI), `prod_date`, `nav_code`, the
  calibration block — and the hostname is `rp-f01aca`. On the silicon (7z010)
  and in the EEPROM it is a 125-14; only the card tells it apart: apps named
  `*_trx_duo` (fventuri ≤ v0.6.5, the TRX-duo-only image). So
  `sk_board_detect` takes such an app on a Zynq-7010 over a 125-14 `hw_rev`
  (why `image`); a hostname alone does not. A real 125-14 carrying that
  image would be taken for a TRX-duo — the manager's `[rp] board` then.
- **No `devmem` in fventuri's busybox**, and `/dev/mem` refuses a `read()`
  of the SLCR ("Bad address"). The kernel publishes the same bits:
  `/sys/devices/soc0/soc_id` = PSS_IDCODE 16:12 (`arch/arm/mach-zynq`;
  `0x2` there), `revision` the silicon's (0x3). The probe, the agent (after
  its `mmap`) and `tools/board-facts.sh` fall back to it.
- Unsure → the manager confirms in Settings; kept as `[rp] board` (blank /
  auto = found; a key = the manager's word, the config counted against it).

## Stock firmware on each board

### What the boards ship with

| image | apps for | names |
|---|---|---|
| Pavel Demin's Alpine (one image for both boards; `helpers/build-all.sh` builds the plain projects for xc7z010 and `_122_88` for xc7z020) | 125-14 Z7010 and 122-16 | `sdr_receiver_hpsdr` (125 MHz, 14 bit), `sdr_receiver_hpsdr_122_88` |
| fventuri ≤ v0.6.5 (branch `TRX-duo`) | TRX-duo only | `sdr_receiver_hpsdr_trx_duo` (+ `hpsdr2_*` Protocol 2) |
| fventuri v0.7.x (branch `TRX-duo-125M-122M88`, combined) | TRX-duo / any Zynq-7010, and 122-16 | `sdr_receiver_hpsdr_125M` (= `_trx_duo` renamed), `sdr_receiver_hpsdr_122M88` (= Pavel's `_122_88`, its start.sh renamed) |

So the presence of `apps/sdr_receiver_hpsdr_122_88` (rp_manage's `pavel`
check today) says which image, not which board. The stock app is looked for
under every name its board can carry: 122-16 `sdr_receiver_hpsdr_122_88` |
`sdr_receiver_hpsdr_122M88`; 125-14 Z7010 `sdr_receiver_hpsdr` |
`sdr_receiver_hpsdr_125M`; TRX-duo `sdr_receiver_hpsdr_trx_duo` |
`sdr_receiver_hpsdr_125M` (| Pavel's `sdr_receiver_hpsdr`, 14 of its 16
bits). **The 125-14 Z7020 has no stock HPSDR receiver** (Pavel's 125 MHz
projects are built for xc7z010 only; the `_122_88` ones would run their
122.88-MHz design on a 125-MHz clock): on it only IonoSpotter's stream.

### Pavel's 125 MHz receiver = fventuri's TRX-duo receiver

`projects/sdr_receiver_hpsdr_trx_duo` (and `_125M`) is Pavel's
`sdr_receiver_hpsdr` with two lines changed — `ADC_DATA_WIDTH 16` in
`block_design.tcl`, the mixers' `B_WIDTH 16` in `rx.tcl` — and its start.sh
refusing to run after a Protocol 2 design was loaded (below). **The server
is byte for byte Pavel's.** One description covers both:

- **Chain**: DDS (`NEGATIVE_SINE TRUE`) × mixer → CIC programmable
  250…2000 (6 stages, 125 MHz) → FIR 24/25 (`SAMPLE_FREQUENCY 0.5`) →
  FIR 2/5 (0.48): rate register 1000 / 500 / 250 = **48 / 96 / 192 kHz
  exactly** (125e6/1000 · 24/25 · 2/5 = 48 000). Rate code 3 (384 kHz) is
  ignored — the register keeps its last value.
- **One IP, 8 receivers** (one `rx_0` module; no `mvl0`, no second server),
  `sdr-receiver-hpsdr 1|2 ×8` = each receiver's input. The 122.88 server
  takes an interface name first and runs twice (eth0 and mvl0).
- **Registers** (as the 122.88's instance 0): cfg at `0x40000000` — +0 reset,
  +1 input select (bit i = receiver i on IN2), +2 rate (u16), +4 phase
  increments (u32 × 8, `f / 125e6 · 2³²`); sts at `0x41000000` — +0 the
  FIFO's fill (u16, read at ≥ 1024, the 122.88's at ≥ 2048); data at
  `0x42000000` (16 pages; the 122.88 maps 32).
- **Discovery**: `{0xef,0xfe,2, MAC, 25, 1, "R_PITAYA", 8}` — **byte for
  byte the 122.88 server's**. A client cannot tell the 125-MHz server from
  the 122.88-MHz one on the wire; the board comes from the probe or the
  config, never from the discovery.
- **Orientation**: the sample path (`handler_ep6`) is the 122.88 server's
  with larger buffers only, and the DDS has the same `NEGATIVE_SINE TRUE`;
  so the stream should be RF-inverted exactly as stock 122.88 is, and
  `hpsdr_p1.c`'s conjugate right. Measured on the TRX-duo on 2026-12-13
  ("Live checks" 2'): RF-inverted, the conjugate right — to the probe's
  16 Hz with a wire on each input; not yet to ±0.25 Hz on RWM, and not on a
  125-14 (the 2026-07-15 mirror was an assumption of this kind). (fventuri's
  Protocol 2 receivers also have `NEGATIVE_SINE TRUE`, with their own
  server.)
- Frequencies: the client sends Hz, the server converts against its
  nominal clock (`freq / 125.0e6`), so `hpsdr_p1.c` needs no change; the
  ppm correction stays the client's.

### fventuri's reboot guard

Reloading the PL after a design that streams through the ACP port hangs the
board (fventuri's commit message). His Protocol 2 start.sh touches
`/tmp/needs-reboot`; every other TRX-duo start.sh refuses to load a
bitstream while it exists. IonoSpotter on the TRX-duo honours it: no
install, no switch of bitstream while it is there — the manager is told to
power-cycle the board, never a remote reboot (REDPITAYA.md "The hardware
watchdog", 2026-12-08). **IonoSpotter's own bitstream writes its ring
through the ACP too** (`skr_ram_writer` → `ps_0/S_AXI_ACP`, the ring at
`0x1E000000`) — the very case of fventuri's warning. On the 122-16 a reload
after it has never hung (installs switch bitstreams), but on the TRX-duo's
kernel it is not known: the agent stops the DMA (control word 0, `dma_n`
low, the writer drained) before any reload, and the first switch of
bitstreams on the TRX-duo is made with someone at the board.

## 125 MHz to exact rates

The PC keeps 48 / 96 / 192 / 384 kHz exact (the pipeline, the golden gate,
FT8 and the others count on them). From 125 MHz the 768 kHz of today's chain
is 125e6 / 768e3 = 15625/96 = 5⁶ / (2⁵·3): a rational stage cannot be
avoided. The chain as built (F1; FPGA.md "The 125-MHz boards" has its
numbers):

```
125 MHz → CIC ÷5, 3 stages (a slot's own) → 25 MS/s
        → CIC ÷25, 6 stages (shared by 4 channels) → 1 MS/s
        → FIR 24/25 → 960 kS/s → FIR 4/5 → 768 kS/s   (18-bit coefficients)
        → today's FIR ÷2 (384) and three half-bands (192, 96, 48)
```

125e6 · 1/5 · 1/25 · 24/25 · 4/5 = 768 000 exactly. The fractions are those
Pavel's and fventuri's 125-MHz receivers use (24/25, then 2/5 to 192 kHz;
fventuri's extrawide uses 4/5). The first plan (÷25 by 4 stages a slot,
then a shared ÷5) did not fit the Zynq-7010's 80 DSPs; split the other way
round, with 18-bit fractional coefficients and `skr_dds` (the DDS's
constant multiply in fabric), 8 slots fit. `fpga/projects/
ionospotter_rp_122_88/filters/chain125.py` designs both fractional FIRs
with the CICs' droop and checks the ratio, the passband, the level (that
of the 122.88 chain) and the aliases (gate `fpga-chain125`).

### fventuri's work for the Zynq-7010

His narrow receiver fits 16 DDCs on the xc7z010, with three cores of his
(MIT, `cores/` of the TRX-duo branch) that F1 may take if the 7z010 fit
needs them — credited if so:

- `dds_phase.v`: a phase-truncation NCO, no DSP (a quarter-wave 4096 × 18
  ROM, `cfg/dds_phase12.mem`, ~−84 dBc worst spur, LFSR dither on the
  truncated bits). Today's DDS costs 3 DSP a slot (72 of 201 at 24 slots).
- `mixer_ts_bank.v`: one DSP a DDC for I and Q at 250 MHz (2 × the sample
  clock), bit-identical to the parallel `dsp48` mixers.
- `cic_ts_bank125.v`: a multichannel CIC in the 125-MHz domain, unfolded
  integrators (timing on the −1 part).

At ~8.4 DSP a slot today and 80 DSP on the 7z010, the plain design fits
about 8 slots before the two fractional FIRs; with `dds_phase` it is
about 5 DSP a slot. The routed fit decides (WNS ≥ 0).

## Levels

| board | full scale | source |
|---|---|---|
| 122-16 | 0.25 V → 0.5 Vpp ≈ −2 dBm into 50 Ω | Red Pitaya profile `fast_adc_full_scale` 0.25 |
| 125-14 | 1 V (LV), 20 V (HV) — into 1 MΩ: dBm only with a 50 Ω termination | profile 1, gain {1, 20} |
| TRX-duo | 0.5 Vpp, −2 dBm | cq.sk spec |

**Found on the way**: the page's S-meter took the 122-16's full scale as
+10 dBm (the old `SM_CAL = 10`, "±1 V into 50 Ω"), the Red Pitaya profile
says 0.25 V. If the profile is right the S-meter reads 12 dB high on the
122-16. Not changed: to be checked with a generator at a known level. Since
F5 the S-meters (`web/waterfall.js`, `web/rx.js` `smCal()`) are dBFS +
status.json `fs_dbm` — `[rp] fs_dbm` over the board's `boards.h` value:
+10 the 122-16, the 125-14 and the Z7020 (1 V at LV into a 50-Ω
termination), −2 the TRX-duo (the seller's); +10 only where the page has
no status. None of them measured (REDPITAYA.md "The config").

## Credits — who is named, and where

| who | for | licence | where it goes |
|---|---|---|---|
| **Pavel, OK2PMU** (not Pavel Demin) | a STEMlab 122.88-16 run at 22 slots and 4.2 MS/s with the agent's reader and sender pinned to a CPU each, the start's checks (SHA-256, the board, `/tmp/needs-reboot`), SSH by key alone, one IP address — agent 0.14 and its installer (REDPITAYA.md "The reader, and what it loses", "What start.sh checks") | the ideas and measurements; no code taken | first in README Credits, About, the Panorama's About and the project page; "with the generous support of" beside Vojtěch Bubník OK1IAK (Dan, 2026-12-30) |
| **Pavel Demin** | red-pitaya-notes: the cores, `cfg/`, the build, the 125-14's `sdr_receiver_hpsdr` (stock on the 125-14), the basis of all IonoSpotter bitstreams | MIT, "Copyright (c) 2014-2025 Pavel Demin" (`fpga/LICENSE.red-pitaya-notes`) | README Credits (both tables), About "Receiver" and "IonoSpotter's own bitstream", the project page |
| **Franco Venturi, K4VZ** (fventuri) | the TRX-duo port of red-pitaya-notes (`TRX-duo`, `TRX-duo-125M-122M88`): the 7z010 build of the HPSDR receiver at 16 bits (stock on the TRX-duo), the TRX-duo device tree (two PHY addresses), the Zynq-id/clock selection of apps, the reboot guard; and, if taken, `dds_phase`, `mixer_ts_bank`, `cic_ts_bank125` | MIT, inherited — the repository's LICENSE names Pavel only, so Franco is named by us explicitly, with the link and the pin | README Credits (a row of its own with both pins, and in Data and services), About "Receiver", the project page; `fpga/VENDOR.md` says nothing of his is copied — a LICENSE beside anything copied later |
| Red Pitaya d.d. | the boards, the EEPROM `hw_rev` scheme and the model list used to tell the variants apart (`rp-api/api-hw-profiles`, read, not copied) | — | README Credits (Data and services), About "Boards"; "Red Pitaya" and "STEMlab" are their trademarks, named only to say which board |
| the TRX-duo's designer | the board | — | **not known**: no page names the designer or maker (Hackaday 2022-10-09, cq.sk, sdrstore.eu are resellers or press; a reader's comment calls it "the Chinese designer"). The page says "TRX-duo (Red Pitaya-compatible)", never "Red Pitaya TRX-duo" |

- The callsign K4VZ: swling.com tags Franco Venturi's posts "Franco
  Venturi (K4VZ)"; his GitHub commits carry the name and his email
  address, which we never publish (not in the docs, the page, README or
  release notes).
- Rick Koch (N1GP) wrote the Protocol 2 microphone thread of fventuri's
  branch (PR #1); IonoSpotter takes nothing of Protocol 2 — not credited
  as a source.
- fventuri's commits carry `Co-Authored-By: Claude Opus 4.8`; that changes
  nothing in who is credited.

## Live checks (F9) — the TRX-duo, with Dan's go

Done without a board (2026-12-12): every gate (`meson test`), the five
testbenches (`fpga/sim/run.sh skr_pack_tb | skr_fast_tb | skr_dds_tb |
skr_adc_tb`, `skr_fast_tb` with `VEC=2604`), `chain125.py --check`, the agent
0.10 and `skrf` built for ARM (`rp/build-arm.sh`: no warning). Not done: the
ARM agent run (no qemu on hra3) — its first run is on the board. What follows
needs the board, each step its own go; never a remote reboot; the first
switch of bitstreams with someone at the board.

**Before the board goes on the LAN**: hra3's live service must name its own
board's address in `[radio] host`, not `auto`. The TRX-duo's stock discovery
answer is byte for byte a 122.88-16's (above): a live service restarting on
`auto` (the 03 UTC update) could take the TRX-duo instead of its own board.

1. **What the board is** — reads only, nothing written:
   `tools/board-facts.sh <IP> ~/trx-duo-facts` (the root password typed into
   ssh, the host key kept in that directory). Expected: Zynq id 2 (xc7z010),
   no Red Pitaya `hw_rev` (the raw EEPROM in `eeprom-1.bin`), hostname
   `trx-duo`, an app `sdr_receiver_hpsdr_trx_duo` or `_125M`, no
   `/tmp/needs-reboot`, `cadence_wdt` (is it `nowayout`?), one XADC. A
   different answer → `sk_board_detect` (rp/agent/boards.h) and this file
   first.
   **Done 2026-12-13** (`~/trx-duo-facts`): 192.168.1.96 on the house LAN
   (DHCP), xc7z010 (soc_id 2), the EEPROM a 125-14's (above — detection
   fixed for it), hostname `rp-f01aca`, Alpine 3.20.2 on kernel
   6.9.9-xilinx (fventuri, 2024-07), the apps of the TRX-duo-only image
   (`sdr_receiver_hpsdr_trx_duo` … `vna_trx_duo`), a start.sh that loads a
   `sdr_transceiver_ft8_trx_duo` the card does not have (so nothing runs
   after boot and the stock discovery is silent), no `/tmp/needs-reboot`,
   `cdns-wdt` 10 s (`/dev/watchdog`), one XADC (`in_temp0_raw` 0 with the
   PL empty), 512 MB, PHY Intel XWAY PHY11G at address 1, gigabit. The USB
   cable to hra3 shows no device (no console).
   **The XADC reads 0 on every channel** — the temperature and the supplies
   (vccint …), with fventuri's receiver loaded too: no FPGA temperature on
   this board (the agent says `fpga_c: null`, never −273 °C; the FPGA
   thermal guard has nothing to act on — the CPU's stays).
   The agent 0.10 run by hand from `/tmp` (monitor, no watchdog): `trx-duo`
   (why `image`), PSS_IDCODE 0x13722093 by its `mmap` of the SLCR (a
   `read()` of `/dev/mem` is what fails), `fpga_c` null — after two fixes
   its first run showed: `--fpga none` was taken for `--sim-skrf` (the
   122.88-16, "sim"), and the zero XADC read −273 °C.
2'. **Its own receiver, first look** (2026-12-13, no antenna on the inputs):
   started by its own `start.sh` (RAM only), discovery `R_PITAYA` code 25
   board 1, idle; 48 / 96 / 192 kHz at 48 011 / 96 004 / 191 994 Hz over
   10–20 s, no frame lost; RMS −111.8 / −108.8 / −105.8 dBFS (white:
   −3 dB a halving — the inputs' own noise). Orientation and level wait for
   an antenna.
2. **Its own receiver, from the PC** (nothing on the board changes; the
   stock server streams to whoever asks — no other client then):
   - orientation: `ionospotter-hpsdr-probe <IP> 192 9996000 20` then
     `… 192 10001000 20` — RWM's carrier (4996 / 9996 / 14996 kHz) at the same
     absolute frequency both times = the ingest's conjugate is right for this
     firmware; moved by twice the step = mirrored (then `IQ_CONJ` by firmware,
     `hpsdr_p1.c`, before anything else). Its error after the ppm, ±0.25 Hz.
     (The probe's dump is in TRUE orientation: read it with the probe's own
     peaks, not `rp/spike/analyze.py`, which conjugates once more.)
   - rates: 48 / 96 / 192 — the probe's effective rate = nominal; 384 is
     never asked on this board (the stock server ignores rate code 3).
   - level: the probe's noise floor in dBFS on the same antenna as the
     122.88-16's (REDPITAYA.md), for the S-meter's −2 dBm.
3. **IonoSpotter on it** — a test instance on the PC, never the live one's
   files: its own config and `XDG_*` directories, other web/telnet ports,
   `[hub] enabled=false`, `[update] mode=off`, `host=<IP>` (Dan's OK: a
   second IonoSpotter beside the live service). Settings → Receiver:
   - Board says *auto — found: TRX-duo*; Statistics' board tile from the
     probe, then from the agent (status.json `rp_board.from`).
   - Stream = the board's own receiver, **Install**: the agent beside it
     (`start.sh.stock` kept), the receiver streams as before, the agent
     only watches — `ctl status` board `trx-duo`, the watchdog armed after
     120 s, the XADC in Statistics.
   - Stream = IonoSpotter's own bitstream, **Install**, someone at the board
     (the first PL reload after fventuri's ACP design, above): `rp_board`
     from the agent, `adc_khz` 125000, 8 slots at mixed rates, 48 000 ticks
     a second, no FIFO overflow in 10 min; orientation again on RWM.
   - With the agent stopped, on the board: `skrf info` (board 4, 16 bits,
     125000 kHz), `skrf run 10 /tmp/t 9996000:96:1 9996000:96:1` — the two
     slots' files byte for byte equal; `skrf run 30 /tmp/c 7030000:96:1
     7030000:96:2` with one signal split into both inputs →
     `rp/spike/analyze.py pair` constant phase (coherent: phasing works).
     `skrf` is built by `rp/build-arm.sh rp/spike/skrf.c skrf`.
   - the S-meter: a generator at a known level → `[rp] fs_dbm` measured
     (the table's −2 is the seller's).
   - an hour with all 8 slots: the FPGA's temperature (XADC) against the
     thermal guard's 82 °C.
   **3a done 2026-12-13** (the CLI, `ionospotter --redpitaya connect|install
   192.168.1.96` with its own `XDG_*` dirs — no second service): connect with
   the password once, the probe `trx-duo` (why `image`, Zynq 10 from
   `soc_id`, stock app `sdr_receiver_hpsdr_trx_duo`); install = the agent
   beside the board's receiver (`start.sh.stock` kept, the new start.sh runs
   the TRX-duo app's own start.sh, then `serve --bind eth0 --fpga none
   --watchdog 30`); `ctl status` board `trx-duo`, `fpga_c` null; the
   watchdog armed after 120 s, 30 s (`cadence_wdt` nowayout 0 —
   `/sys/class/watchdog/watchdog0/` has no attributes on this kernel, the
   module parameter answers); the receiver streams on as before (192 kHz,
   no frame lost).
   **2' with wires** (2026-12-13, a piece of wire on each input — no
   antenna; the board in its box, so no hand on its heatsink either): RMS
   −75 dBFS at 192 kHz; the strongest carriers (9 938.4, 9 968.9,
   9 999.4, 10 060.5 kHz) at the same absolute frequency with the centre at
   9 996 and 10 001 kHz (within the probe's 16 Hz) — the board's receiver
   is RF-inverted like the 122.88's, the ingest's conjugate is right. No
   RWM heard, so not to ±0.25 Hz.
   **3b, IonoSpotter's bitstream, 2026-12-13** (`--redpitaya install-fpga`,
   Dan at the board): loaded and served — `ctl status` bitstream `skrf`
   0.8, board `trx-duo`, `adc_khz` 125000, 8 slots; 47 998 ticks a second
   over 60 s (`/proc/uptime`, ±8); P1 through the agent at 48 / 96 / 192 /
   384 kHz with no frame lost, the same carriers at the same frequencies as
   the board's receiver (orientation right); `skrf run` with 8 slots at
   mixed rates (48…384 k): every slot at its rate, 0 index jumps, 0 unknown
   words, the reader 22.6 % of a core. `skrf temp` −273: the XADC reads 0
   whatever is loaded. A reload of our bitstream over itself (`install`
   keeps what is loaded) and the switch back to the board's receiver
   (`install-stock`, the DMA stopped by the agent before) both went
   through: fventuri's ACP warning did not bite on this image.
   **But the slots are mixed up — bitstream 0.8 of the 125-MHz chain is
   wrong.** Twin slots are not byte-equal (coherence 0.707, one 3 dB down
   with only two slots on). Eight slots tuned around one carrier at +5,
   +10 … +40 kHz: slot s holds its own carrier AND slot s+1's at the same
   level, each mirrored (±5 and ±10 kHz in slot 0) — every output is one
   real part of its own slot and one of a neighbour's, the time-shared
   channel order slipped by an odd count. Six starts in a row gave six
   different slips (1, 2–3 channels, none visible, …), drawn at the sync
   and kept for the run; the first sync after a bitstream load was right.
   (A lost word at the CICs' `tready`-less hops was the first guess; the
   chain in xsim lost none.) The 122.88 chain never showed it. **Fixed in 0.9** (FPGA.md "A stop drains before it
   resets"): the Compilers' SRLs survive a reset in the middle of the
   flow; `skr_ctrl` now stops the first CICs' input and resets 131 µs
   later. 0.9 on the TRX-duo: 12 syncs, every slot its own carrier alone;
   twin slots bit-identical (four pairs, three syncs). Coherence: a wire on
   each input is not one signal — a carrier both hear came and went by
   10–20 dB a second, its phase B − A scattered 16° (sd); it waits for a
   splitter (one ADC clock for both converters, the chain now
   deterministic: no reason to expect otherwise).
4. **Uninstall**: `start.sh.stock` back, the board's receiver streams as
   before; then the power cycled at the board, never from here.
   **Done 2026-12-14** (twice): the card's own start.sh back, the agent's
   directory gone. That start.sh starts no HPSDR receiver (the FT8
   transceiver the card lacks, above), and the first uninstall waited 10 s
   for `sdr-receiver-hpsdr` and told the manager to switch the board off —
   now the uninstall waits only for a receiver the restored start.sh names
   (gate `rp-manage`, "the FT8 image"). (The power cycle after it is step
   5's.)
5. **The new-user install** (REDPITAYA.md, memory "RP fresh-install check"):
   the board as new, the password once, install, power cycle, host key kept.
   **Done up to the power cycle, 2026-12-14**: a state with no key and no
   known_hosts asked the root password once (status alone waits at the
   prompt), `install-fpga` put agent 0.10 and bitstream 0.9 on the card with
   its host keys and the key, P1 at 96 kHz with no frame lost. The first try
   proved nothing: ssh's kept master is named by `%C` (this machine, the
   board, port, user — not the key), so the fresh state got in on the other
   state's open master; the socket's name now carries the state dir's hash.
   **The power cycle** (Dan at the board, 2026-12-14): the agent up by
   itself on bitstream 0.9 (`trx-duo`, one sync, no overrun), the same host
   key (known_hosts unchanged, strict checking), the key taken — no
   password asked; P1 at 48 / 192 / 384 kHz with no frame lost; the
   watchdog armed at 120 s of uptime.

6. **The fast variant, Fast RX alone** (2026-12-14): `install-fpga-fast`
   put `ionospotter_rp_trx_duo_fast.bit` on the card (`skrf-fast` 0.9,
   slots 0, fast receivers 4); IonoSpotter with `stream=skrs-fast`,
   `board=trx-duo` and no band started, the SKRS session of no band stream
   taken; `/ws/fastrx` (a node client): hello 4 receivers at 12 kHz, a
   receiver tuned 1 kHz under a carrier — 3000 packets in 3 s, 12 000
   samples a second, none lost, the carrier at +1000 Hz and its mirror
   25 dB under it (A), B and phasing the same; the meters live (gain
   +0.55 dB with a wire on each input). Then `install-fpga` back to the
   8-slot bitstream.

The 125-14 (both variants) has no board here: simulation, synthesis and
timing only, and a check written down for whoever has one; its report
comes back as an issue on ok1hra/ionospotter (issues and pull requests are
open there since 2026-12-23, Dan; on 2026-12-14 the repository still took
none). **A colleague's check**: the skill
`.claude/skills/ionospotter-board-check/SKILL.md` walks a 125-14's owner
(and their Claude) through every step above — the board's facts, its own
receiver, the install, `tools/rp-slot-check.sh` (every slot its own
carrier, twins bit-equal, over several starts; `tools/skrf-check.c` reads
the captures), the level, IN1/IN2, the fast variant, an hour's heat,
uninstall and a power cycle — and says what to send back (REPORT.md + the
captures).

## Fast RX alone

The fast variant (4 fast receivers, FASTRX.md) on a Zynq-7010 leaves no
band slot: 4 slots + 4 fast receivers needed 94 of its 80 DSPs, 20.4 k of
its 17.6 k LUTs and 133 of its 120 BRAM18. So `ionospotter_rp_125_14_fast`
and `ionospotter_rp_trx_duo_fast` are built with N = 0 (the wrappers'
`SKR_N`, the chain's slice of band slots left out), and fit only for area
(their `runs.tcl`: synthesis AreaOptimized_high, opt ExploreArea, place
Explore; the TRX-duo's also without power_opt_design — 6 slices short
with it). The software runs with no band then: `[bands]` empty is no
error with `[rp] stream=skrs-fast` (config.c), the source opens an SKRS
session of no stream when the agent has an SKRS port (`agent_slots` 0),
`skim_rp_stream_start` takes n = 0, and the agent 0.10 accepts it while it
has fast receivers. `boards.h` `fast_slots` 0; the page writes the choice
"… with the fast receivers alone — 4 Fast RX, no band decoded". The
125-14 Z7020's fast variant keeps 16 slots, as the 122.88-16's.
