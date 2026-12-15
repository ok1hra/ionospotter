# The fast variant for the STEMlab 125-14 Z7020 (fpga/boards/125_14_z20.tcl,
# docs/FASTRX.md): 16 band slots + 4 fast receivers (each one DDS on IN1 and
# IN2, phased in the FPGA, 12 kHz), as the 122.88-16's fast variant.
set BOARD 125_14_z20
set N 16
set NFAST 4
source projects/ionospotter_rp_122_88/block_design.tcl
