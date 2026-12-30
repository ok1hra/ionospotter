# OHF: open-hf-2800's receiver (and, for the gates, its transmitter) ported to
# C from WIFILT's JavaScript port — first at upstream 5ae4fb7, now at fe174cd
# (v0.7.1-beta.2; ohf_rx.h's head names each step). libm, pthreads, and FFTW
# (double, and float for the CFO bank) for the burst search (ohf_demod.c).
# -ffp-contract=off: no fused multiply-adds, so the sums stay the JS's (and
# upstream NumPy's) in order — the gate compares against their vectors.
ohf_lib = static_library('ohf',
  ['ohf_core.c', 'ohf_demod.c', 'ohf_rx.c', 'ohf_tx.c', 'ohf_deep.c'],
  c_args : ['-O3', '-ffp-contract=off'],   # -O3: 8.6 → 6.9 % of a core on noise
  dependencies : [cc.find_library('m', required : false), threads_dep, fftw3_dep, fftw3f_dep])
ohf_dep = declare_dependency(link_with : ohf_lib, include_directories : include_directories('.'),
  dependencies : [cc.find_library('m', required : false), threads_dep, fftw3_dep, fftw3f_dep])

# The gate: upstream's golden vectors and RX captures (tests/ohf/, converted
# from WIFILT's tools/fixtures/ohf by tests/ohf/convert.py), TX → RX loopback
# at 12 kHz for every gear, the streaming detector, IR-HARQ repair.
ionospotter_ohf_test = executable('ionospotter-ohf-test', 'ohf_test.c',
  c_args : ['-ffp-contract=off'],
  dependencies : [ohf_dep, glib_dep])
test('ohf', ionospotter_ohf_test,
  args : [meson.project_source_root() / 'tests' / 'ohf'],
  timeout : 300)

# ionospotter-ohf-sens: a bench, not a gate — how far down the receiver hears
# (every gear, SNR over the edge, CFO over the span, flat and Watterson) and
# what its search costs on noise; a change to the search must keep its counts.
ionospotter_ohf_sens = executable('ionospotter-ohf-sens', 'ohf_sens.c',
  c_args : ['-O2', '-ffp-contract=off'],
  dependencies : [ohf_dep])

# ionospotter-ohf-ref: the port against open-hf-2800's own Rust modem, libohf
# (upstream's C ABI SDK) — a reference only: opened with dlopen, never linked,
# never shipped. The gate skips (77) without the SDK (tools/fetch-libohf.sh,
# or SKIM_LIBOHF=…/libohf.so).
ionospotter_ohf_ref = executable('ionospotter-ohf-ref', 'ohf_ref.c',
  c_args : ['-O2', '-ffp-contract=off'],
  dependencies : [ohf_dep, cc.find_library('dl', required : false)])
# its three parts beside each other: libohf's bursts to ours, ours to libohf, noise to both
test('ohf-ref', ionospotter_ohf_ref, args : ['--part', '1'], timeout : 300)
test('ohf-ref-tx', ionospotter_ohf_ref, args : ['--part', '2'], timeout : 300)
test('ohf-ref-noisy', ionospotter_ohf_ref, args : ['--part', '3', '--reps', '3'], timeout : 300)

# The OHFD gate (ohf_deep.c, open-hf-2800 v0.7.1's Deep-SNR beacons):
# upstream's C99 reference encoder's vectors, its decode tests, every tier
# through AWGN, noise alone, SIC, the scanner on a 12 kHz stream.
# `ionospotter-ohfd-test --sweep` = decode rate against SNR (a bench).
ionospotter_ohfd_test = executable('ionospotter-ohfd-test', 'ohfd_test.c',
  c_args : ['-O2', '-ffp-contract=off'],
  dependencies : [ohf_dep])
test('ohfd', ionospotter_ohfd_test, timeout : 600)
# the same on the plain kernels (a CPU without AVX2: no libmvec, no AVX2 clones
# of the scanner's chains and symbol correlations — the same numbers)
test('ohfd-generic', ionospotter_ohfd_test, env : ['SKIM_OHFD_GENERIC=1'], timeout : 600)
