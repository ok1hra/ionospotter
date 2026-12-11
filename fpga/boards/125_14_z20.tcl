# STEMlab 125-14 Z7020 (v1.0, LN, Pro, Ind): Zynq-7020, 14 bit at 125 MHz
set BOARD_ID 3
set PART xc7z020clg400-1
set ADC_MHZ 125
set ADC_W 14
set CHAIN 125
set N_DEFAULT 24
# the NCO in 2 DSPs (hdl/skr_dds.v), bit for bit Pavel Demin's dds
set DDS skr_dds
