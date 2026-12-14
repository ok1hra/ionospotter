# The bitstreams of the boards IonoSpotter runs (docs/BOARDS.md, boards/).
#   make            IonoSpotter's own for the STEMlab 122.88-16
#                   (projects/ionospotter_rp_122_88)
#   make NAME=ionospotter_rp_trx_duo      … for another board (boards/README.md)
#   make NAME=sdr_receiver_hpsdr_122_88   Pavel Demin's, for comparison
# Needs Vivado 2025.2 on PATH (build.sh sources its settings64.sh).
# The build system is red-pitaya-notes' (VENDOR.md): scripts/project.tcl
# builds the block design from projects/$(NAME)/block_design.tcl.

NAME = ionospotter_rp_122_88

# the Zynq a project is built for — the board file's PART (block_design.tcl
# checks the two agree); a project not named here is a Zynq-7020's
PART_ionospotter_rp_125_14 = xc7z010clg400-1
PART_ionospotter_rp_trx_duo = xc7z010clg400-1
PART_ionospotter_rp_125_14_fast = xc7z010clg400-1
PART_ionospotter_rp_trx_duo_fast = xc7z010clg400-1
PART = $(or $(PART_$(NAME)),xc7z020clg400-1)

VIVADO = vivado -nolog -nojournal -mode batch

.PRECIOUS: tmp/%.xpr tmp/%.bit

bit: tmp/$(NAME).bit

xpr: tmp/$(NAME).xpr

tmp/%.xpr: projects/%
	mkdir -p $(@D)
	$(VIVADO) -source scripts/project.tcl -tclargs $* $(PART)

tmp/%.bit: tmp/%.xpr
	mkdir -p $(@D)
	$(VIVADO) -source scripts/bitstream.tcl -tclargs $*

clean:
	rm -rf tmp .Xil

.PHONY: bit xpr clean
