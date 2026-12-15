# STEMlab 125-14 (Gen 1 and Gen 2, Zynq-7010): 2 × LTC2145-14 at 125 MHz
# (not the LL, TI or 4-Input variants — docs/BOARDS.md)
set BOARD_ID 2
set PART xc7z010clg400-1
set ADC_MHZ 125
set ADC_W 14
set CHAIN 125
set N_DEFAULT 8
# the NCO in 2 DSPs (hdl/skr_dds.v), bit for bit Pavel Demin's dds
set DDS skr_dds
