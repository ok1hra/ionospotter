# The fast variant of the skimmer's bitstream (docs/FASTRX.md): 16 band
# slots + 4 fast receivers (each one DDS on IN1 and IN2, phased in the
# FPGA, 12 kHz). The design is ionospotter_rp_122_88's with these numbers.
set BOARD 122_16
set N 16
set NFAST 4
source projects/ionospotter_rp_122_88/block_design.tcl
