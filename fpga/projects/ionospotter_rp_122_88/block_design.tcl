# IonoSpotter's own bitstream (docs/FPGA.md), for every board of
# fpga/boards/ (docs/BOARDS.md): a project sets BOARD (default 122_16, the
# STEMlab 122.88-16), the board file the part, the ADC's clock and bits and
# the chain to 768 kHz.
#
# N slots (a multiple of 4), each: input select → NCO × mixer → the first
# CIC (per I and Q); then second CICs each shared by 8 of those channels
# (4 on CHAIN 125) — 768 kHz exactly:
#   CHAIN 122 (122.88 MHz): CIC ÷8 (3 stages), CIC ÷20 (6 stages)
#   CHAIN 125 (125 MHz): CIC ÷5 (3 stages), CIC ÷25 (6 stages) → 1 MS/s,
#     then FIR 24/25 → 960 kS/s and FIR 4/5 → 768 kS/s, all slots
#     time-shared (filters/chain125.py)
# then all slots through one time-shared FIR ÷2 (384 kHz) and three
# half-bands ÷2 (192, 96, 48 kHz), unity gain; the packer takes each slot
# at its own rate into tagged 64-bit words, the DMA writer puts them into a
# ring in DDR (ACP). A 14-bit converter's samples are aligned to the 16-bit
# scale first (skr_align), so every board's numbers are the same.
#
# cfg (32-bit words, at 0x40000000):
#   0 control: bit 0 run (0 = every slot held: the sync), bit 1 apply (a
#     rising edge loads the new phase increments), bit 2 DMA on, bit 3
#     the ring is mapped cached (CMA) — else its writes bypass the caches
#   1 input: bit s = slot s on IN2      2 enable: bit s = slot s on
#   3..6 rate masks: bit s = slot s at 384 / 192 / 96 / 48 kHz
#   7 shifts: bits 4:0, 12:8, 20:16, 28:24 = the output shift a rate
#   8 the ring's base address (8 MB)     9, 10 unused (0.3's OUT1 tone:
#     gone in 0.4 — the DAC clocked for it heated the board)
#   11 + s: slot s's phase increment
# The fast variant (NFAST > 0, docs/FASTRX.md — projects/ionospotter_rp_122_88_fast):
#   9 bit r = fast receiver r on, 10 a write of bit r = its new weights at
#   its next vector, 11 + N + 8r … + 4: its phase increment, ca I, ca Q,
#   cb I, cb Q (Q4.20). Its two inputs ride the shared chain as slots
#   N + 2r (IN1) and N + 2r + 1 (IN2) on one DDS; skr_fast takes them
#   from the last half-band to 12 kHz, combines them and hands its words
#   to the packer.
# sts (at 0x41000000): 0 "SKRF", 1 version (7:0 minor, 15:8 major,
#   23:16 MIX_W, 31:24 N), 2 the writer's position (128-byte bursts),
#   3 flags, 4 peaks (15:0 IN1, 31:16 IN2), 5–6 ticks since the sync,
#   7 "FA" << 16 | NFAST (0 without fast receivers), 8 (0.8) "BD" << 16 |
#   the board's id << 8 | the ADC's bits (fpga/boards/), 9 (0.8) the ADC
#   clock in kHz (122880, 125000).

if {![info exists BOARD]} { set BOARD 122_16 }
source boards/$BOARD.tcl
if {[get_property PART [current_project]] ne $PART} {
  error "board $BOARD is a $PART, the project is a [get_property PART [current_project]] (Makefile PART_<project>)"
}
if {$CHAIN ne "122" && $CHAIN ne "125"} { error "CHAIN: 122 or 125" }
# the NCO: Pavel Demin's dds (3 DSPs) or skr_dds, the same numbers on 2
if {![info exists DDS]} { set DDS dds }
if {![info exists N]} {
  set N [expr {[info exists ::env(SKR_N)] ? $::env(SKR_N) : $N_DEFAULT}]
}
# the mixer's output, the first CIC's input: whole bytes (an AXIS tdata
# narrower than its bytes would leave the padding unconnected)
if {![info exists MIX_W]} {
  set MIX_W [expr {[info exists ::env(SKR_MIX_W)] ? $::env(SKR_MIX_W) : 16}]
}
if {![info exists NFAST]} {
  set NFAST [expr {[info exists ::env(SKR_FAST)] ? $::env(SKR_FAST) : 0}]
}
set VERSION_MAJOR 0
# 0.7 (the fast variant only, 2026-12-08): a fast receiver that is off costs
# nothing — skr_fast's half-bands skip it (FASTRX.md "Off is off"); the page
# asks for a reinstall while the board reports a fast 0.6
# 0.8 (every variant, 2026-12-11): the board's word (sts 8, 9) and the
# boards of fpga/boards/ — the agent refuses a bitstream of another board
# 0.9 (every variant, 2026-12-13): a stop drains before it resets — skr_ctrl's
# flow holds the first CICs' input, run_n follows 131 µs later: reset in the
# middle of the flow, the Compilers' SRLs let a sample of the last run out
# and the time-shared channels slipped (the TRX-duo, docs/BOARDS.md)
set VERSION_MINOR 9

if {$N % 4 != 0} { error "N must be a multiple of 4 (on CHAIN 122 a second CIC takes 8 channels, I and Q of 4 slots)" }
if {$NFAST % 2 != 0 || $NFAST > 4} { error "NFAST: 0, 2 or 4" }
# the slots of the shared chain: the bands' N, then each fast receiver's two
set NT [expr {$N + 2 * $NFAST}]
set CH [expr {2 * $NT}]
set CH_W [expr {int(ceil(log($CH) / log(2)))}]
set FX_CFG [expr {11 + $N}]
set CFG_W [expr {32 * ($FX_CFG + 8 * $NFAST)}]
set STS_W 320
# the second CICs: NG of them, GS channels each (CHAIN 122: 8 at 15.36 MS/s,
# CHAIN 125: 4 at 25 MS/s — what a 122.88/125-MHz clock serves) — CIC g
# takes the channels g, g + NG, …, g + (GS − 1)·NG, so their outputs side by
# side are channels NG·k … NG·k + NG − 1, in order
set GS [expr {$CHAIN eq "122" ? 8 : 4}]
set NG [expr {$CH / $GS}]

set dir projects/ionospotter_rp_122_88
# our modules: before the block design refers to them (project.tcl adds
# projects/NAME/*.v only after it, as top-level sources)
add_files -norecurse [glob $dir/hdl/*.v]
update_compile_order -fileset sources_1
if {$CHAIN eq "122"} {
  source $dir/filters/fir.tcl
} else {
  # fir_0 compensating this chain's CICs and fractional FIRs, and those
  source $dir/filters/fir125.tcl
  source $dir/filters/frac125.tcl
}
source $dir/filters/hb.tcl
puts "ionospotter_rp: board $BOARD ($PART, $ADC_MHZ MHz, $ADC_W bits, chain $CHAIN), $N slots, $NFAST fast"
# the chain's rates (MHz): the first CIC's output, the second's
if {$CHAIN eq "122"} {
  set R1 8;  set S1 3; set R2 20; set S2 6
  set W1 24
} else {
  # ÷5 × 3 a slot's own, ÷25 × 6 shared (filters/chain125.py: its alias
  # check holds these numbers; ÷25 × 4 then ÷5 × 6 did not fit the 7z010)
  lassign $cic125 R1 S1 R2 S2
  # its full precision (23 bits, sign-extended into the 24-bit lane); the
  # level is made up after frac_0 (frac0_shift) and in fir_0's DC gain
  set W1 $cic125_w1
}
set F1 [expr {double($ADC_MHZ) / $R1}]

# Create clk_wiz
cell xilinx.com:ip:clk_wiz pll_0 {
  PRIMITIVE PLL
  PRIM_IN_FREQ.VALUE_SRC USER
  PRIM_IN_FREQ $ADC_MHZ
  PRIM_SOURCE Differential_clock_capable_pin
  CLKOUT1_USED true
  CLKOUT1_REQUESTED_OUT_FREQ $ADC_MHZ
  USE_RESET false
} {
  clk_in1_p adc_clk_p_i
  clk_in1_n adc_clk_n_i
}

# Create processing_system7
cell xilinx.com:ip:processing_system7 ps_0 {
  PCW_IMPORT_BOARD_PRESET cfg/red_pitaya.xml
  PCW_USE_S_AXI_ACP 1
  PCW_USE_DEFAULT_ACP_USER_VAL 1
} {
  M_AXI_GP0_ACLK pll_0/clk_out1
  S_AXI_ACP_ACLK pll_0/clk_out1
}

# Create all required interconnections
apply_bd_automation -rule xilinx.com:bd_rule:processing_system7 -config {
  make_external {FIXED_IO, DDR}
  Master Disable
  Slave Disable
} [get_bd_cells ps_0]

# Create xlconstant
cell constant const_0

# Create proc_sys_reset
cell xilinx.com:ip:proc_sys_reset rst_0 {} {
  ext_reset_in const_0/dout
  dcm_locked pll_0/locked
  slowest_sync_clk pll_0/clk_out1
}

# ADC

# Create axis_red_pitaya_adc
cell axis_red_pitaya_adc adc_0 {
  ADC_DATA_WIDTH $ADC_W
} {
  aclk pll_0/clk_out1
  adc_dat_a adc_dat_a_i
  adc_dat_b adc_dat_b_i
  adc_csn adc_csn_o
}

# Create skr_align: both lanes on the 16-bit scale (wires only)
cell skr_align align_0 {
  ADC_W $ADC_W
} {
  din adc_0/m_axis_tdata
}

# HUB

# Create axi_hub
cell axi_hub hub_0 {
  CFG_DATA_WIDTH $CFG_W
  STS_DATA_WIDTH $STS_W
} {
  S_AXI ps_0/M_AXI_GP0
  aclk pll_0/clk_out1
  aresetn rst_0/peripheral_aresetn
}

# cfg word w, bits from..to
proc cfg_slice {name w from to} {
  upvar CFG_W CFG_W
  cell port_slicer $name {
    DIN_WIDTH $CFG_W DIN_FROM [expr {32 * $w + $from}] DIN_TO [expr {32 * $w + $to}]
  } {
    din hub_0/cfg_data
  }
}

cfg_slice slice_ctrl 0 31 0
# (no band slot — a Zynq-7010's fast variant, BOARDS.md: its fast receivers alone)
if {$N > 0} {
  cfg_slice slice_ins 1 [expr {$N - 1}] 0
  cfg_slice slice_ena 2 [expr {$N - 1}] 0
}
# the packer's masks span the chain's slots (a fast receiver's never set)
for {set r 0} {$r < 4} {incr r} {
  cfg_slice slice_mask_$r [expr {3 + $r}] [expr {$NT - 1}] 0
}
if {$NFAST > 0} {
  cfg_slice slice_fen 9 [expr {$NFAST - 1}] 0
  cfg_slice slice_fapply 10 [expr {$NFAST - 1}] 0
  cell port_slicer slice_fregs {
    DIN_WIDTH $CFG_W DIN_FROM [expr {$CFG_W - 1}] DIN_TO [expr {32 * $FX_CFG}]
  } {
    din hub_0/cfg_data
  }
  cell constant const_low {
    CONST_WIDTH 1
    CONST_VALUE 0
  }
}
cfg_slice slice_shifts 7 31 0
cfg_slice slice_base 8 31 0

# Create skr_ctrl
cell skr_ctrl ctrl_0 {} {
  aclk pll_0/clk_out1
  aresetn rst_0/peripheral_aresetn
  ctrl slice_ctrl/dout
}

# SLOTS

for {set s 0} {$s < $NT} {incr s} {

  if {$s < $N} {
    # a band's slot: its own input, enable and DDS
    # Create port_slicer
    cell port_slicer ins_$s {
      DIN_WIDTH $N DIN_FROM $s DIN_TO $s
    } {
      din slice_ins/dout
    }

    # Create port_slicer
    cell port_slicer ena_$s {
      DIN_WIDTH $N DIN_FROM $s DIN_TO $s
    } {
      din slice_ena/dout
    }
    set sel ins_$s/dout
    set ena ena_$s/dout
    set pinc_w [expr {11 + $s}]
    set own_dds 1
  } else {
    # a fast receiver's input: r's IN1 (even) or IN2 (odd), on r's enable,
    # both mixers on the IN1 slot's DDS (coherent by construction)
    set fr [expr {($s - $N) / 2}]
    set ant [expr {($s - $N) % 2}]
    if {$ant == 0} {
      cell port_slicer fen_$fr {
        DIN_WIDTH $NFAST DIN_FROM $fr DIN_TO $fr
      } {
        din slice_fen/dout
      }
    }
    set sel [expr {$ant ? "const_0/dout" : "const_low/dout"}]
    set ena fen_$fr/dout
    set pinc_w [expr {$FX_CFG + 8 * $fr}]
    set own_dds [expr {$ant == 0}]
  }

  # Create skr_insel
  cell skr_insel insel_$s {} {
    aclk pll_0/clk_out1
    run_n ctrl_0/run_n
    sel $sel
    en $ena
    din align_0/dout
  }

  if {$own_dds} {
    cfg_slice pinc_$s $pinc_w 31 0

    # Create skr_latch
    cell skr_latch latch_$s {} {
      aclk pll_0/clk_out1
      run_n ctrl_0/run_n
      apply ctrl_0/apply
      din pinc_$s/dout
    }

    # Create dds (NEGATIVE_SINE FALSE: the stream RF-inverted, as the stock
    # bitstream's — measured 2026-11-27 — so P1 clients see what they expect)
    cell $DDS dds_$s {
      NEGATIVE_SINE FALSE
    } {
      pinc latch_$s/dout
      aclk pll_0/clk_out1
      aresetn insel_$s/dds_rstn
    }
    set dds_of dds_$s
  } else {
    set dds_of dds_[expr {$s - 1}]
  }

  for {set q 0} {$q < 2} {incr q} {
    set c [expr {2 * $s + $q}]

    # Create port_slicer
    cell port_slicer dds_slice_$c {
      DIN_WIDTH 48 DIN_FROM [expr {24 * $q + 23}] DIN_TO [expr {24 * $q}]
    } {
      din $dds_of/dout
    }

    # Create dsp48
    cell dsp48 mult_$c {
      A_WIDTH 24
      B_WIDTH 16
      P_WIDTH $MIX_W
    } {
      A dds_slice_$c/dout
      B insel_$s/dout
      CLK pll_0/clk_out1
    }

    # Create cic_compiler: CHAIN 122 ÷8, 122.88 → 15.36 MS/s. 0.5: 3 stages
    # (alias rejection at the 384-k edge 113 dB, was 151) on a 16-bit mixer
    # (was 24: its quantization is 21 dB under the ADC's own noise in a CW
    # channel) — a slot cost 0.73 °C on rp-f08908, the CIC half of it.
    # CHAIN 125 ÷5, 125 → 25 MS/s, 3 stages (filters/chain125.py checks its
    # aliases; ÷25 × 4 here, then a shared ÷5, did not fit the 7z010's DSPs:
    # docs/BOARDS.md)
    cell xilinx.com:ip:cic_compiler cic_$c {
      INPUT_DATA_WIDTH.VALUE_SRC USER
      FILTER_TYPE Decimation
      NUMBER_OF_STAGES $S1
      SAMPLE_RATE_CHANGES Fixed
      FIXED_OR_INITIAL_RATE $R1
      INPUT_SAMPLE_FREQUENCY $ADC_MHZ
      CLOCK_FREQUENCY $ADC_MHZ
      INPUT_DATA_WIDTH $MIX_W
      QUANTIZATION Truncation
      OUTPUT_DATA_WIDTH $W1
      USE_XTREME_DSP_SLICE false
      HAS_ARESETN true
    } {
      s_axis_data_tdata mult_$c/P
      s_axis_data_tvalid ctrl_0/flow
      aclk pll_0/clk_out1
      aresetn ctrl_0/run_n
    }
  }
}

# The second CICs, GS channels each: CHAIN 122 ÷20, 15.36 MS/s → 768 kS/s;
# CHAIN 125 ÷25, 25 MS/s → 1 MS/s

for {set g 0} {$g < $NG} {incr g} {
  set ports {}
  for {set k 0} {$k < $GS} {incr k} {
    lappend ports [format S%02d_AXIS $k] cic_[expr {$g + $NG * $k}]/M_AXIS_DATA
  }
  lappend ports aclk pll_0/clk_out1 aresetn ctrl_0/run_n
  cell xilinx.com:ip:axis_combiner comb_$g {
    TDATA_NUM_BYTES.VALUE_SRC USER
    TDATA_NUM_BYTES 3
    NUM_SI $GS
  } $ports

  cell xilinx.com:ip:axis_dwidth_converter conv_$g {
    S_TDATA_NUM_BYTES.VALUE_SRC USER
    S_TDATA_NUM_BYTES [expr {3 * $GS}]
    M_TDATA_NUM_BYTES 3
  } {
    S_AXIS comb_$g/M_AXIS
    aclk pll_0/clk_out1
    aresetn ctrl_0/run_n
  }

  cell xilinx.com:ip:cic_compiler cic2_$g {
    INPUT_DATA_WIDTH.VALUE_SRC USER
    FILTER_TYPE Decimation
    NUMBER_OF_STAGES $S2
    SAMPLE_RATE_CHANGES Fixed
    FIXED_OR_INITIAL_RATE $R2
    NUMBER_OF_CHANNELS $GS
    INPUT_SAMPLE_FREQUENCY $F1
    CLOCK_FREQUENCY $ADC_MHZ
    INPUT_DATA_WIDTH 24
    QUANTIZATION Truncation
    OUTPUT_DATA_WIDTH 24
    USE_XTREME_DSP_SLICE false
    HAS_ARESETN true
  } {
    S_AXIS_DATA conv_$g/M_AXIS
    aclk pll_0/clk_out1
    aresetn ctrl_0/run_n
  }
}

set ports {}
for {set g 0} {$g < $NG} {incr g} {
  lappend ports [format S%02d_AXIS $g] cic2_$g/M_AXIS_DATA
}
lappend ports aclk pll_0/clk_out1 aresetn ctrl_0/run_n
cell xilinx.com:ip:axis_combiner comb_all {
  TDATA_NUM_BYTES.VALUE_SRC USER
  TDATA_NUM_BYTES 3
  NUM_SI $NG
} $ports

# Create axis_dwidth_converter
cell xilinx.com:ip:axis_dwidth_converter conv_all {
  S_TDATA_NUM_BYTES.VALUE_SRC USER
  S_TDATA_NUM_BYTES [expr {3 * $NG}]
  M_TDATA_NUM_BYTES 3
} {
  S_AXIS comb_all/M_AXIS
  aclk pll_0/clk_out1
  aresetn ctrl_0/run_n
}

# The FIR ÷2 (768 → 384 kHz) and the half-bands (→ 192, 96, 48 kHz):
# all slots time-shared, 24-bit data, 24-bit coefficients with 23
# fractional bits (18 bits left the stopband at -80 dB), the output at full
# precision: the sample at unity gain is bits 46:23 (the packer's window);
# the channel number in tuser for the packer.

proc fir_cell {name coef rate} {
  upvar CH CH
  upvar ADC_MHZ ADC_MHZ
  cell xilinx.com:ip:fir_compiler $name {
    DATA_WIDTH.VALUE_SRC USER
    DATA_WIDTH 24
    COEFFICIENTVECTOR {$coef}
    COEFFICIENT_WIDTH 24
    QUANTIZATION Quantize_Only
    BESTPRECISION false
    COEFFICIENT_FRACTIONAL_BITS 23
    FILTER_TYPE Decimation
    DECIMATION_RATE 2
    NUMBER_CHANNELS $CH
    NUMBER_PATHS 1
    SAMPLE_FREQUENCY $rate
    CLOCK_FREQUENCY $ADC_MHZ
    OUTPUT_ROUNDING_MODE Full_Precision
    M_DATA_HAS_TUSER Chan_ID_Field
    HAS_ARESETN true
  } {
    aclk pll_0/clk_out1
    aresetn ctrl_0/run_n
  }
}

fir_cell fir_0 $fir_coef 0.768
if {$CHAIN eq "122"} {
  connect_bd_intf_net [get_bd_intf_pins conv_all/M_AXIS] [get_bd_intf_pins fir_0/S_AXIS_DATA]
} else {
  # CHAIN 125: 1 MS/s → FIR 24/25 → 960 kS/s → FIR 4/5 → 768 kS/s, every
  # channel time-shared; each at unity gain a phase (sum(h) = L), its full
  # precision cut to the 24-bit window by skr_win (saturated); the
  # handshake carried back to conv_all, as fir_0's is in CHAIN 122.
  # 18-bit coefficients (frac_w, frac_frac from frac125.tcl): one DSP a
  # product, the rounding under -105 dB (chain125.py)
  set frac_in conv_all/M_AXIS
  foreach {name coef L M rate up} [list frac_0 $frac0_coef 24 25 1.0 $frac0_shift frac_1 $frac1_coef 4 5 0.96 0] {
    cell xilinx.com:ip:fir_compiler $name {
      DATA_WIDTH.VALUE_SRC USER
      DATA_WIDTH 24
      COEFFICIENTVECTOR {$coef}
      COEFFICIENT_WIDTH $frac_w
      QUANTIZATION Quantize_Only
      BESTPRECISION false
      COEFFICIENT_FRACTIONAL_BITS $frac_frac
      FILTER_TYPE Decimation
      RATE_CHANGE_TYPE Fixed_Fractional
      INTERPOLATION_RATE $L
      DECIMATION_RATE $M
      NUMBER_CHANNELS $CH
      NUMBER_PATHS 1
      SAMPLE_FREQUENCY $rate
      CLOCK_FREQUENCY $ADC_MHZ
      OUTPUT_ROUNDING_MODE Full_Precision
      M_DATA_HAS_TREADY true
      HAS_ARESETN true
    } {
      aclk pll_0/clk_out1
      aresetn ctrl_0/run_n
    }
    connect_bd_intf_net [get_bd_intf_pins $frac_in] [get_bd_intf_pins $name/S_AXIS_DATA]
    set w [get_property CONFIG.OUTPUT_WIDTH [get_bd_cells $name]]
    puts "ionospotter_rp: $name output $w bits"
    cell skr_win win_$name {
      D_W [expr {8 * (($w + 7) / 8)}]
      LSB [expr {$frac_frac - $up}]
    } {
      aclk pll_0/clk_out1
    }
    connect_bd_intf_net [get_bd_intf_pins $name/M_AXIS_DATA] [get_bd_intf_pins win_$name/S_AXIS]
    set frac_in win_$name/M_AXIS
  }
  connect_bd_intf_net [get_bd_intf_pins $frac_in] [get_bd_intf_pins fir_0/S_AXIS_DATA]
}
fir_cell hb_1 $hb_coef 0.384
fir_cell hb_2 $hb_coef 0.192
fir_cell hb_3 $hb_coef 0.096

# the filters' full-precision widths, as tdata (whole bytes)
foreach {k name} {0 fir_0 1 hb_1 2 hb_2 3 hb_3} {
  set w [get_property CONFIG.OUTPUT_WIDTH [get_bd_cells $name]]
  set DW($k) [expr {8 * (($w + 7) / 8)}]
  puts "ionospotter_rp: $name output $w bits"
}

# Create skr_pack
cell skr_pack pack_0 {
  N $NT
  CH_W $CH_W
  FAST [expr {$NFAST > 0}]
  D_W0 $DW(0)
  D_W1 $DW(1)
  D_W2 $DW(2)
  D_W3 $DW(3)
  LSB 23
  ADC_W $ADC_W
} {
  aclk pll_0/clk_out1
  aresetn ctrl_0/run_n
  mask_0 slice_mask_0/dout
  mask_1 slice_mask_1/dout
  mask_2 slice_mask_2/dout
  mask_3 slice_mask_3/dout
  shifts slice_shifts/dout
  adc_data align_0/dout
  S_AXIS_0 fir_0/M_AXIS_DATA
  S_AXIS_1 hb_1/M_AXIS_DATA
  S_AXIS_2 hb_2/M_AXIS_DATA
  S_AXIS_3 hb_3/M_AXIS_DATA
  M_AXIS_0 hb_1/S_AXIS_DATA
  M_AXIS_1 hb_2/S_AXIS_DATA
  M_AXIS_2 hb_3/S_AXIS_DATA
}

# Create skr_fast: the fast receivers from the last half-band (docs/FASTRX.md)
if {$NFAST > 0} {
  cell skr_fast fast_0 {
    NF $NFAST
    CH_W $CH_W
    CH_BASE [expr {2 * $N}]
    D_W $DW(3)
    LSB 23
  } {
    aclk pll_0/clk_out1
    aresetn ctrl_0/run_n
    t3_tdata pack_0/t3_tdata
    t3_tvalid pack_0/t3_tvalid
    t3_tuser pack_0/t3_tuser
    en slice_fen/dout
    apply slice_fapply/dout
    regs slice_fregs/dout
    fw_data pack_0/fw_data
    fw_valid pack_0/fw_valid
  }
} else {
  cell constant const_fw_valid {
    CONST_WIDTH 1
    CONST_VALUE 0
  } {
    dout pack_0/fw_valid
  }
}

# DMA

# Create xlconstant
cell constant const_ring {
  CONST_WIDTH 16
  CONST_VALUE 65535
}

# Create skr_ram_writer
cell skr_ram_writer writer_0 {
  ADDR_WIDTH 16
  AXI_ID_WIDTH 3
  AXIS_TDATA_WIDTH 64
  FIFO_WRITE_DEPTH 512
} {
  S_AXIS pack_0/M_AXIS
  M_AXI ps_0/S_AXI_ACP
  min_addr slice_base/dout
  cacheable ctrl_0/cacheable
  cfg_data const_ring/dout
  aclk pll_0/clk_out1
  aresetn ctrl_0/dma_n
}

# STATUS

cell constant const_magic {
  CONST_WIDTH 32
  CONST_VALUE 1179798355
}

cell constant const_version {
  CONST_WIDTH 32
  CONST_VALUE [expr {($N << 24) | ($MIX_W << 16) | ($VERSION_MAJOR << 8) | $VERSION_MINOR}]
}

cell constant const_pad {
  CONST_WIDTH 16
  CONST_VALUE 0
}

cell constant const_fast {
  CONST_WIDTH 32
  CONST_VALUE [expr {$NFAST > 0 ? ((0x4641 << 16) | $NFAST) : 0}]
}

cell constant const_board {
  CONST_WIDTH 32
  CONST_VALUE [expr {(0x4244 << 16) | ($BOARD_ID << 8) | $ADC_W}]
}

cell constant const_clock {
  CONST_WIDTH 32
  CONST_VALUE [expr {int(round($ADC_MHZ * 1000))}]
}

# Create xlconcat
cell xilinx.com:ip:xlconcat concat_sts {
  NUM_PORTS 10
  IN0_WIDTH 32
  IN1_WIDTH 32
  IN2_WIDTH 16
  IN3_WIDTH 16
  IN4_WIDTH 32
  IN5_WIDTH 32
  IN6_WIDTH 64
  IN7_WIDTH 32
  IN8_WIDTH 32
  IN9_WIDTH 32
} {
  In0 const_magic/dout
  In1 const_version/dout
  In2 writer_0/sts_data
  In3 const_pad/dout
  In4 pack_0/flags
  In5 pack_0/peaks
  In6 pack_0/ticks
  In7 const_fast/dout
  In8 const_board/dout
  In9 const_clock/dout
  dout hub_0/sts_data
}

# No DAC (0.4): the OUT1 test tone of 0.3 clocked the DAC at 245.76 MHz
# all the time — its pins, two PLL outputs and the DAC chip beside the FPGA
# heated the board for a tone nobody used (2026-11-27). Its ports stay
# undriven, as in Pavel's receiver: the DAC sits idle.
