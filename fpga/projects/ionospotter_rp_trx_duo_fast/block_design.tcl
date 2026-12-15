# The fast variant for the board of fpga/boards/trx_duo.tcl (docs/FASTRX.md,
# docs/BOARDS.md): 4 fast receivers (each one DDS on IN1 and IN2, phased in
# the FPGA, 12 kHz) alone: with them the Zynq-7010 has no room for a band slot
# (4 + 4 needed 94 of its 80 DSPs — FASTRX.md) — a choice for Fast RX, not
# the board's main bitstream. SKR_N=4 builds the one that does not fit.
set BOARD trx_duo
set N [expr {[info exists ::env(SKR_N)] ? $::env(SKR_N) : 0}]
set NFAST 4
source projects/ionospotter_rp_122_88/block_design.tcl
