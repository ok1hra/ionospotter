# fpga/ — from Pavel Demin's red-pitaya-notes

- Upstream: https://github.com/pavel-demin/red-pitaya-notes
- Pinned commit: 71c3402a ("fix model in iir_test"), taken 2026-11-27
- Licence: MIT (`LICENSE.red-pitaya-notes`)

Copied unchanged: `cores/` (all of it — `scripts/project.tcl` adds
`cores/*.v`, an unused module costs nothing), `modules/`, `cfg/`,
`scripts/bitstream.tcl`, and
`projects/sdr_receiver_hpsdr_122_88/` without its `server/` and `app/`
(the skimmer's agent replaces the server: `rp/agent/`). That project is
the stock bitstream the managed board runs, kept to build it from this
tree and compare.

Changed: `scripts/project.tcl` sources `projects/NAME/runs.tcl` when it
exists, after the run strategies (2026-11-27: power_opt_design for ours;
his projects have none, so they build as before).

Ours: `Makefile` (the bitstream targets of his, and the part by project),
`build.sh`, `scripts/report.tcl`, `projects/ionospotter_rp_*` (the 125-14,
125-14 Z7020 and TRX-duo projects and every `_fast` variant only set
`BOARD` — the fast ones `N` and `NFAST` too — and source the 122_88
design), `boards/` (docs/BOARDS.md), the blocks named in `docs/FPGA.md`,
`sim/` (their testbenches, `sim/run.sh TB`), `bin/` (the built bitstreams
with their sha256, shipped).

The 125-MHz boards use the same `cfg/` (ports, clocks, PS preset): the ADC
and clock pins of the 125-14, the 125-14 Z7020 and the TRX-duo are the
122.88-16's (docs/BOARDS.md "Sources read"; Franco Venturi's TRX-duo
branch of this repository leaves `cfg/` as upstream). Nothing of that
branch is copied here: its 24/25 and 4/5 fractions, which are Pavel's own
in `sdr_receiver_hpsdr` for the 125-14, gave the idea of the 125-MHz chain,
whose filters are designed by `projects/ionospotter_rp_122_88/filters/chain125.py`.
Should one of its 7z010 cores (`dds_phase.v`, `mixer_ts_bank.v`,
`cic_ts_bank125.v`) be needed to fit the Zynq-7010, it comes with its own
pin and credit here.

A newer upstream: copy the same paths again, note the commit here, and
rebuild `sdr_receiver_hpsdr_122_88` first — it must still build with
timing met before anything of ours is rebuilt on it.
