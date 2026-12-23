---
name: ionospotter-board-check
description: First run of IonoSpotter on a Red Pitaya STEMlab 125-14 (Zynq-7010 or Z7020) — or another Red Pitaya-compatible board it has not been run on — step by step, safely, and the report to send back to the IonoSpotter developers. Use when the user has such a board to test, mentions the 125-14 check, or asks what to send back from a board test.
---

# IonoSpotter on a board it has not met: the check and the report

IonoSpotter supports the STEMlab 125-14 (Zynq-7010) and the 125-14 Z7020, but
nobody on the project has one: the FPGA design was simulated, the bitstreams
built with timing met, everything else tested against a simulated board. The
TRX-duo — also a Zynq-7010 with a 125-MHz ADC clock and the same FPGA chain —
passed the steps below on 2026-12-13/14 (`docs/BOARDS.md` "Live checks"), all
but the level, IN1 against IN2 on one signal and the heat (no generator or
splitter there, and its XADC reads nothing).
Your job: run the same steps on the user's board, record what happens, and put
together a report the developers can turn into code. **You test; you do not
fix.** No change to the repository's code: what fails goes into the report,
with the exact output.

Talk to the user in their language. Before each step say in one line what it
does and whether it writes anything to the board.

## Ground rules (do not bend them)

1. **Ask before every step that writes to the board** (install, uninstall,
   loading a bitstream, starting or stopping its servers). Steps 1–3 only read.
2. **The first time a bitstream of IonoSpotter is loaded on this board, the
   user must be next to it** with its power within reach.
3. **Never reboot the board from here** — no `reboot`, no `poweroff`, no
   watchdog tricks, nothing that restarts it. If it hangs or asks to be
   restarted, the user switches it off and on by hand.
4. **The root password** is typed by the user into the prompt that asks for
   it (ssh's or IonoSpotter's). Never put it on a command line, in a file, an
   environment variable or the report. (Pavel Demin's images ship `changeme`;
   if the user changed it, it is theirs.)
5. **Another program streaming from the board** (SDR Console, CW Skimmer
   Server, another IonoSpotter…): stop and ask. Never cut it off.
6. **An IonoSpotter already running on this PC** (a service): leave it alone.
   This check runs in its own state directories and ports (below). Never stop
   or restart the user's service. If it (or another IonoSpotter on the LAN)
   runs with `[radio] host=auto` (the default), tell the user before the board
   goes on the LAN: at its next start (an update restarts it) it may take the
   first idle board it finds — this one; naming its own board's address there
   is the user's change to make.
7. **The report is the user's to send.** Show it to them; nothing goes to
   GitHub, mail or anywhere else without their word. Keep out of it what is
   not needed: passwords, the user's locator beyond 4 characters, public IPs.
   The board's LAN address and MAC may stay (they help) — ask.

## What is needed

- The board on the PC's LAN with its SD card as it came (Pavel Demin's
  red-pitaya-notes image; on the Zynq-7010 board his `sdr_receiver_hpsdr`
  app is there, the Z7020 has no HPSDR receiver of its own — that is fine).
  **Both inputs' jumpers on LV.**
- A signal: best **a signal generator** (a steady carrier, a known level in
  dBm) with **a 2-way splitter** to IN1 and IN2 and **50 Ω** at each input
  (the 125-14's inputs are 1 MΩ: a 50 Ω through-termination or T-piece).
  Without one: an antenna and a steady carrier the user can name (a time
  signal — RWM 4996/9996/14996 kHz, WWV 5/10/15 MHz, a broadcast carrier).
  The slot check needs the carrier ≥ 15 dB over the noise at 48 kHz.
- IonoSpotter: the release AppImage of 0.16.0 or newer (it
  has the agent and the bitstreams inside) — `ISP=./ionospotter-X.Y.Z-x86_64.AppImage`.
  And this repository at that release's tag, built natively (README "Build",
  `meson setup builddir && ninja -C builddir`) for `builddir/ionospotter-hpsdr-probe`
  and the tools; `tools/rp-slot-check.sh` also needs `podman` (it builds the
  board-side `skrf` with `rp/build-arm.sh`), `cc` and `libfftw3f`.
  Without an AppImage, `ISP=builddir/ionospotter` works too (the bitstreams
  are copied beside it), but the agent for the board must then be there: meson
  builds `builddir/ionospotter-rp-armhf` when it finds `arm-linux-gnueabihf-gcc`
  (`-Drp_agent`); else `rp/build-arm.sh rp/agent/ionospotter-rp.c
  builddir/ionospotter-rp-armhf` and `export SKIM_RP_AGENT=$PWD/builddir/ionospotter-rp-armhf`.
- Its own state, so nothing touches a running IonoSpotter:
  ```sh
  W=~/board-check; mkdir -p $W/{config,state,data,cache,report}
  export XDG_CONFIG_HOME=$W/config XDG_STATE_HOME=$W/state XDG_DATA_HOME=$W/data XDG_CACHE_HOME=$W/cache
  export IONO_STATE=$W/state/ionospotter      # tools/rp-slot-check.sh finds the key there
  ```
  Every command below runs in a shell with these set, in the repository
  (`tools/`, `builddir/`); what is kept goes to `$W/report`. `HOST` = the
  board's address (`$ISP --find-radios` lists the boards on the LAN).
- `$ISP --redpitaya CMD HOST` prints a JSON result at the end; keep each one
  in `$W/report/` (`… | tee $W/report/NN-name.json`). It asks for the root
  password only when the board does not know IonoSpotter's key yet — the
  user types it.
  The board's own state is in the JSON's `board` (what the probe read) and
  `status` (the agent's `ctl status`, after the `status` command).

Write down as you go, in `$W/report/notes.md`: the time (UTC), the command, what
came out (PASS/FAIL, numbers), anything odd. The report is made from it.

## The steps

**0. Versions.** `$ISP --version`, `git describe --tags`, the board's name
and variant as the user knows it (sticker, invoice: 125-14 Gen 1 / Gen 2 /
Z7020, …), the image's version if known, the generator and splitter used.

**1. What the board is — reads only.**
`tools/board-facts.sh HOST $W/report/facts` (ssh asks the password). Keep
`facts.txt` and `eeprom-*.bin`. From its summary note: the Zynq (7z010 /
7z020), the `hw_rev` (expected `STEM_125-14_v1.x` or `STEM_125-14_Z7020_…`),
the apps under `/media/mmcblk0p1/apps`, what `start.sh` starts, whether the
XADC reads a temperature.

**2. The board's own receiver (Zynq-7010 only; skip on the Z7020).** If its
`sdr_receiver_hpsdr` does not run after boot, ask the user to start it the
image's way (its web page, or ask before running `…/apps/sdr_receiver_hpsdr/start.sh`).
With the carrier at `F` Hz:
- `builddir/ionospotter-hpsdr-probe HOST 48000 $((F-5000)) 20`, then 96000,
  192000: frames lost (must be 0), effective rate, and **the carrier in
  "spectrum peaks" at its true frequency F** (± a few Hz; not at F − 10 000:
  that would be a mirrored spectrum).
- Once more with the centre `$((F+5000))`: the carrier must still stand at F.
- 384000: what happens (the 125-MHz stock receiver is expected to stay at
  192 kHz).

**3. IonoSpotter finds the board — reads only.** `$ISP --redpitaya probe HOST`
(the password once). In the JSON's `board`: `key` (expected `125-14` or
`125-14-z20`), `why` (how it decided: `hw_rev`, `zynq`, `image`; `guess`,
`conflict` or `unsupported` is a finding), `zynq`, `idcode`, `hw` (the
EEPROM's hw_rev), `stock_app`; beside `board`, `bit_file` and `bit_fast_file`
(both true: this build has the board's bitstreams).
A wrong `key` is the most important finding of all — stop and report it.

**4. The agent beside the board's own receiver (Zynq-7010 only; writes —
ask).** `$ISP --redpitaya install HOST` keeps the board's receiver; the
agent only watches. `$ISP --redpitaya status HOST`, its `status`: `mode`
monitor, the temperature (`fpga_c` — a number? the TRX-duo's XADC reads
nothing), the watchdog (`watchdog`, `watchdog_reset`: does a hung board
restart). Step 2's probe at 96 kHz once more: still streaming, no loss.

**5. IonoSpotter's own bitstream (writes, reloads the FPGA — ask; the user
at the board the first time).** `$ISP --redpitaya install-fpga HOST`, then
`status`, its `status.fpga`: `bitstream` skrf, `version` 0.9 or later,
`board` the right key, `slots` 8 (Zynq-7010) or 24 (Z7020), `overruns` 0,
`unknown` 0, the ADC peaks (`peak_in1`, `peak_in2`), `clips`. Then the probe
as in step 2 at 48000, 96000, 192000 and 384000: no frame lost, the carrier
at F for both centres. Restart the agent three times (`ssh` into the
board: `/media/mmcblk0p1/apps/ionospotter_rp/stop.sh`,
then `setsid /media/mmcblk0p1/start.sh </dev/null >/dev/null 2>&1 &` — ask
first) and probe after each: the same peaks every time.

**6. Every slot its own, start after start (writes, reloads the FPGA twice —
ask).** `tools/rp-slot-check.sh HOST F fpga/bin/ionospotter_rp_125_14.bit 6 $W/report/slot-check`
(the Z7020: `…_125_14_z20.bit`). It stops what runs on the board, loads the
bitstream from RAM, syncs six times at 384 and 48 kHz with every slot tuned
under the carrier at its own offset, compares two slots on one frequency
(IN1 and IN2), measures IN1 against IN2, and starts the card's `start.sh`
again at the end. Expected: `slots right: N of N` every time, `twins:
identical`, `RESULT: PASS`. A `WRONG` line or `weak` — keep the whole log.

**7. Level and clipping (needs the generator).** Generator alone (no
antenna), a carrier at F at a known level, e.g. −30 dBm, through the
splitter (note its loss, ~3.5 dB) to both inputs, jumpers LV. The slot
check's `peaks IN1 p1 IN2 p2 (of 32768)` (or `status.fpga`'s `peak_in1/2`) give
the input's full scale: `fs_dBm = P_input_dBm − 20·log10(p/32768)` for each
input. Then raise the level until `status` shows clips (`status.fpga`'s
`clip_n1`, `clip_n2`) and note at what dBm. Optionally the same with the
jumpers on HV. This is `[rp] fs_dbm` — the S-meter's calibration, today a
guess (+10 dBm).

**8. IN1 against IN2 (needs the splitter).** Step 6's last part (`phase.txt`)
with one generator split to both inputs: the phase B − A should hold within
a degree or two (`sd`), and its mean and the level difference say how the
two inputs differ. This decides whether phasing two antennas works on the
board. Without a splitter, write "not measured" — two antennas are not one
signal.

**9. The fast variant: 4 fast receivers (writes, reloads the FPGA — ask).**
On the Z7020 it is 16 band slots + 4 fast receivers; on the Zynq-7010 the 4
fast receivers **alone** — no band slot fits beside them, IonoSpotter then
decodes nothing and serves Fast RX only (`[bands]` empty). Install:
`$ISP --redpitaya install-fpga-fast HOST`, `status`: `status.fast.receivers`
4, `status.fpga.slots` 0 (Zynq-7010) or 16 (Z7020), `overruns` 0. On the
Z7020 also
`tools/rp-slot-check.sh HOST F fpga/bin/ionospotter_rp_125_14_z20_fast.bit 3 $W/report/slot-check-fast`.
Then the fast receivers themselves, in IonoSpotter's page. First, in
`$XDG_CONFIG_HOME/ionospotter/headless.ini` (the `--redpitaya` commands wrote
it with the defaults): `[radio] host=HOST` (never `auto` here: it takes the
first idle board on the LAN) and `[hub] enabled=false`, `join=false` (no hub
of its own, never a helper of another IonoSpotter); if another IonoSpotter
runs on this PC, its own ports too: `[status] http_port=8094`,
`https_port=8494`, `[feed] port=7394`. Start `$ISP`, go through the setup
guide on `http://localhost:8094/` (8074 with the default ports; the board,
Stream = *with the fast receivers*; on the Zynq-7010 with no band; the
IonoSpotter Server step comes ticked for a new station — untick it unless
the user wants this test on the public server), open **Fast RX ↗** (on
`localhost` it opens as it is; from another machine's browser it opens the
https port by itself: accept the self-signed certificate), tune
to F: is the carrier heard as a tone at the right pitch, does the S-meter
move with the generator's level, what delay does the window show, anything
in the log (the terminal). Note `status.fpga.overruns` after 10 minutes of
listening (`$ISP --redpitaya status HOST` from another shell).

**10. Heat (an hour, IonoSpotter's bitstream).** The FPGA's temperature with
every slot streaming: back on the plain bitstream (`install-fpga`), then on
the board, two shells over ssh:
`/tmp/skrf run 3600 - <N slots: F:384:1 …>` (count only: every slot read by
the ARM for an hour; copy `skrf` there first — rp-slot-check builds it into
`builddir/skrf-armhf`) and `while :; do date -u +%T; /tmp/skrf temp; sleep 60; done`
(`skrf` needs the agent stopped: `…/ionospotter_rp/stop.sh` — ask). Keep
the temperature log; note the room's temperature and whether the board is in
a box. Start the card's `start.sh` again afterwards.

**11. Back to where it was (writes — ask).** `$ISP --redpitaya uninstall HOST`:
the card's own `start.sh` back, the agent gone. Then the user switches the
board off and on; `builddir/ionospotter-hpsdr-probe HOST 96000 $((F-5000)) 10`
(Zynq-7010: the board's own receiver again, if its image starts it).

## The report

`$W/report/REPORT.md`, English, in this shape — every step's verdict with its
numbers; "not done" with the reason where a step was skipped:

```
# STEMlab 125-14 <variant>: IonoSpotter <version> — board check <date UTC>
Board: <name/variant/revision as sold>, Zynq <7z010|7z020>, hw_rev <…>, image <…>, kernel <…>
Setup: <generator, level, splitter + loss, terminations, antenna, carrier F>
| step | result | numbers / notes |
| 1 facts | … | … |
| 2 own receiver | PASS/FAIL | lost …, rates …, carrier at … (orientation right/mirrored) |
| 3 detection | … | key …, why …, zynq …, idcode … |
| 4 monitor | … | fpga_c …, watchdog … |
| 5 bitstream | … | version …, slots …, overruns …, rates …, restarts … |
| 6 slot check | … | starts …, slots right …, twins … |
| 7 level | … | fs_dbm IN1 … IN2 … (LV), clips at … dBm |
| 8 IN1/IN2 | … | phase mean … sd …, level difference … dB |
| 9 fast | … | slots …, fast receivers …, slot check (Z7020) …, Fast RX heard …, delay …, overruns … |
| 10 heat | … | °C after 60 min, room …, box … |
| 11 uninstall | … | … |
What should change in IonoSpotter: <each finding as one line: what, where seen, the exact message>
```

Then pack it: `tar czf board-check-<board>-<date>.tar.gz -C ~/board-check report`
(the notes, every JSON, `facts/`, the slot-check logs, the temperature log;
no `.cf32`, no keys — `facts/known_hosts` may go). Show REPORT.md to the
user. They send it, with the tarball, as an issue on ok1hra/ionospotter
(https://github.com/ok1hra/ionospotter/issues — the tarball attached), or to
the IonoSpotter developers who asked for the check.

What the developers take from it into the code — make sure these are in it,
exactly as seen: the `hw_rev` string(s) and the Zynq id; the stock receiver's
app directory and process name; its spectrum orientation and top rate; what
`probe` decided and why; `fs_dbm` per input at LV (and HV); the XADC's
temperature (or that it reads nothing); the heat after an hour; every error
message word for word, with the command that gave it.
