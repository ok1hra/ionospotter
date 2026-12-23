# fpga/boards — what differs between the boards (docs/BOARDS.md)

One file a board, sourced by `projects/ionospotter_rp_122_88/block_design.tcl`
(the design all of IonoSpotter's bitstreams share) through a project's
`BOARD`. The ADC and clock pins are the same on every board here, so
`cfg/` serves them all; a board file names only what differs:

| variable | meaning |
|---|---|
| `BOARD_ID` | the code in the status word `sts[8]` (`"BD"`, board, ADC bits) — the agent checks it against the board it runs on |
| `PART` | the Zynq; must be the part the Makefile passes (`PART_<project>`) |
| `ADC_MHZ` | the ADC clock = the fabric clock |
| `ADC_W` | the converter's bits (`axis_red_pitaya_adc`, `skr_align`, `skr_pack`) |
| `CHAIN` | `122` = CIC ÷8 ÷20 to 768 kHz; `125` = CIC ÷5 (a slot's own) ÷25 (shared by 4), FIR 24/25, 4/5 (`filters/chain125.py`, `frac125.tcl`'s `cic125`) |
| `DDS` | the NCO: `dds` (Pavel Demin's, 3 DSPs, the default) or `skr_dds` (the same numbers on 2 — the 7z010 has 80 DSPs) |
| `N_DEFAULT` | the slots when neither the project nor `SKR_N` sets them (a multiple of 4) |

| id | file | board | part | project(s) |
|---|---|---|---|---|
| 1 | `122_16.tcl` | STEMlab 122.88-16 SDR | xc7z020 | `ionospotter_rp_122_88`, `_fast` |
| 2 | `125_14.tcl` | STEMlab 125-14 (Zynq-7010) | xc7z010 | `ionospotter_rp_125_14`, `_fast` |
| 3 | `125_14_z20.tcl` | STEMlab 125-14 Z7020 | xc7z020 | `ionospotter_rp_125_14_z20`, `_fast` |
| 4 | `trx_duo.tcl` | TRX-duo (Red Pitaya-compatible) | xc7z010 | `ionospotter_rp_trx_duo`, `_fast` |

The ids are also what the agent's discovery reply and `ctl status` carry
(`rp/agent`) — never renumber one.
