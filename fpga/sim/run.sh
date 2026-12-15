#!/bin/bash
# fpga/sim/run.sh TB — compile and run one testbench with Vivado's xsim
# (the design's own Verilog from projects/ionospotter_rp_122_88, XPM included).
set -e
cd "$(dirname "$0")"
TB=${1:-skr_pack_tb}
: "${XILINX_DIR:=/opt/Xilinx/2025.2}"
# hra3 (2026-12-07): installed in the user's home, no root
[ -d "$XILINX_DIR" ] || XILINX_DIR=$HOME/Xilinx/2025.2
. "$XILINX_DIR/Vivado/settings64.sh"
# libtinfo5 / libncurses5 (gone from Debian 13), unpacked beside the install
for c in "$XILINX_DIR/../compat/root/lib/x86_64-linux-gnu" "$XILINX_DIR/../compat/root/usr/lib/x86_64-linux-gnu"; do
  if [ -d "$c" ]; then export LD_LIBRARY_PATH=$c${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}; fi
done
# Vivado sets LC_ALL=en_US.UTF-8 itself; a machine without it gets one built beside the install
# (localedef -i en_US -f UTF-8 $HOME/Xilinx/locale/en_US.UTF-8)
if [ -d "$XILINX_DIR/../locale/en_US.UTF-8" ]; then export LOCPATH=$(cd "$XILINX_DIR/../locale" && pwd); fi
# xsim links with its own ld, which does not search the multiarch directory
export LIBRARY_PATH=/usr/lib/x86_64-linux-gnu${LIBRARY_PATH:+:$LIBRARY_PATH}
W=../tmp/sim-$TB
rm -rf "$W"; mkdir -p "$W"; cd "$W"
xvlog -sv -L xpm ../../projects/ionospotter_rp_122_88/hdl/skr_*.v ../../cores/axis_red_pitaya_adc.v ../../cores/dds.v ../../sim/$TB.sv > xvlog.log
# the ROMs the cores read by name (cores/dds.v: dds.mem)
cp ../../cfg/*.mem .
xvlog -sv "$XILINX_VIVADO/data/verilog/src/glbl.v" >> xvlog.log
# SIM_GENERICS: e.g. "-generic_top VEC=2604" (a testbench's parameters)
xelab -L xpm -L unisims_ver -debug off $SIM_GENERICS $TB glbl -s $TB > xelab.log
xsim $TB -R | tee xsim.log | grep -E "PASS|FAIL|Error|ERROR"
grep -q "^PASS" xsim.log
