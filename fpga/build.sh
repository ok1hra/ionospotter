#!/bin/bash
# fpga/build.sh [NAME] — build a bitstream with Vivado 2025.2 and print what
# it costs (utilisation, timing, power) into tmp/NAME.summary.
set -e
cd "$(dirname "$0")"
NAME=${1:-ionospotter_rp_122_88}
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
rm -rf "tmp/$NAME.xpr" "tmp/$NAME.runs" "tmp/$NAME.bit"
make NAME="$NAME" bit
vivado -nolog -nojournal -mode batch -source scripts/report.tcl -tclargs "$NAME"
sha256sum "tmp/$NAME.bit" | tee -a "tmp/$NAME.summary"
