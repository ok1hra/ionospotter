# the 122.88-16 build's settings, then for room: the Zynq-7010 is full with
# the 4 fast receivers (the placer missed 20 of its 4400 slices with the
# default strategies, 2026-12-14) — synthesis and placement for area
source projects/ionospotter_rp_122_88/runs.tcl
set_property STEPS.SYNTH_DESIGN.ARGS.DIRECTIVE AreaOptimized_high [get_runs synth_1]
set_property STEPS.OPT_DESIGN.ARGS.DIRECTIVE ExploreArea [get_runs impl_1]
set_property STEPS.PLACE_DESIGN.ARGS.DIRECTIVE Explore [get_runs impl_1]
