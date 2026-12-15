# TRX-duo (Red Pitaya-compatible): Zynq-7010, 2 × LTC2208 16 bit at 125 MHz
# (the pins as the Red Pitaya's — fventuri's TRX-duo branch keeps cfg/)
set BOARD_ID 4
set PART xc7z010clg400-1
set ADC_MHZ 125
set ADC_W 16
set CHAIN 125
set N_DEFAULT 8
# the NCO in 2 DSPs (hdl/skr_dds.v), bit for bit Pavel Demin's dds
set DDS skr_dds
