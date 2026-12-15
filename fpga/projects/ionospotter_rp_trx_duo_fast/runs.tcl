# the 122.88-16 build's settings, then for room: the Zynq-7010 is full with
# the 4 fast receivers (2026-12-14: the placer missed 20 of its 4400 slices
# with the default strategies, and 6 with synthesis and placement for area
# alone) — and without power_opt_design (its clock enables cost the slices;
# Vivado's estimate 2.03 W against the 8-slot bitstream's 2.04)
source projects/ionospotter_rp_122_88/runs.tcl
set_property STEPS.POWER_OPT_DESIGN.IS_ENABLED false [get_runs impl_1]
set_property STEPS.SYNTH_DESIGN.ARGS.DIRECTIVE AreaOptimized_high [get_runs synth_1]
set_property STEPS.OPT_DESIGN.ARGS.DIRECTIVE ExploreArea [get_runs impl_1]
set_property STEPS.PLACE_DESIGN.ARGS.DIRECTIVE Explore [get_runs impl_1]
