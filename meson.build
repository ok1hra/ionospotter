project('ionospotter', 'c',
  version : '0.22.4',
  license : 'GPL-3.0-or-later',
  default_options : [
    'c_std=c11',
    'warning_level=2',
    'buildtype=debugoptimized',
  ],
)

add_project_arguments('-D_GNU_SOURCE', language : 'c')
# src/engine/simd.h's clones bring FMA with AVX-512: never contracted, so
# every CPU rounds alike
add_project_arguments('-ffp-contract=off', language : 'c')
# GLib 2.74 is the floor (Debian 12 — the AppImage's base): newer API is a
# compile error, not a crash on the target.
add_project_arguments('-DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_74',
                      '-DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_74',
                      '-Werror=deprecated-declarations', language : 'c')
# the bare version is a release's alone (meson_options.txt): a build by hand
# says "-dev", or a server would take it for the release
build_suffix = get_option('build_suffix')
if get_option('release_build')
  if build_suffix != ''
    error('release_build and build_suffix exclude each other')
  endif
elif build_suffix == ''
  build_suffix = '-dev'
endif
add_project_arguments('-DSKIMMER_VERSION="@0@"'.format(meson.project_version()),
                      '-DSKIMMER_BUILD="@0@"'.format(build_suffix),
                      language : 'c')

# --- Dependencies -----------------------------------------------------------
# GLib only — no GUI: the engine (src/engine/) and ionospotter
# (src/headless/ + src/headless_main.c). libwebsockets is the TCI client's
# transport, fftw3f the channelizer FFT (+ the vendored WDSP resampler).
cc        = meson.get_compiler('c')
gnome     = import('gnome')  # GResource: the built-in weights
glib_dep  = dependency('glib-2.0', version : '>=2.74')  # headless engine
gio_dep   = dependency('gio-2.0', version : '>=2.74')   # sockets, GResource
m_dep     = cc.find_library('m', required : false)
lws_dep   = dependency('libwebsockets')       # M1: TCI client transport
fftw3f_dep  = dependency('fftw3f')            # M2: channelizer FFT (float)
fftw3_dep   = dependency('fftw3')             # WDSP fir.c min-phase path (double)
threads_dep = dependency('threads')
curl_dep  = dependency('libcurl', version : '>=7.85')  # MASTER.SCP updater
soup_dep  = dependency('libsoup-3.0', version : '>=3.0') # the web page
sqlite_dep = dependency('sqlite3', version : '>=3.40')  # [db]: every spot kept, searchable (docs/SPOTDB.md)
zlib_dep   = dependency('zlib')                          # the db helper: analysis.db's packed texts
crypto_dep = dependency('libcrypto', version : '>=3.0')  # the manager's password (scrypt), release signatures (Ed25519, BLAKE2b)

# WDSP subset (FIR designer + resampler) — declares wdsp_dep. VENDOR.md there
# records provenance and the subset rationale.
subdir('vendor/wdsp')
# WSJT-X's wsprd (the WSPR decoder, a helper program) — VENDOR.md there.
subdir('vendor/wsprd')
# WSJT-X's FT8/FT4 decoders (Fortran, a helper program) — VENDOR.md there.
subdir('vendor/wsjtx-ft')
subdir('vendor/wsjtx-jtty')
# JS8Call-improved's JS8 decoder (C++20, a helper program) — VENDOR.md there.
subdir('vendor/js8call')
subdir('src/ohf')        # OHF: open-hf-2800's receiver (PHY) ported to C — ohf_lib, gate ohf

engine_inc = include_directories('src/engine', 'vendor/onnxruntime')
# ONNX Runtime is NEVER linked: decode_deepcw dlopen()s it at run time
# (vendor/onnxruntime/VENDOR.md) — only dlopen/dlsym are needed.
dl_dep = cc.find_library('dl', required : false)

# --- Engine (headless, GLib-only) -------------------------------------------
# Grows milestone by milestone. M0: skeleton modules that build
# and expose the architecture; no pipeline wired yet.
engine_sources = [
  'src/engine/tci_client.c',   # M1: WS client, IQ ingest, conjugate, outgoing SPOT
  'src/engine/hpsdr_p1.c',     # HPSDR Protocol 1 IQ source (Red Pitaya), no TCI
  'src/engine/rp_stream.c',    # SKRS: every slot of the skimmer's own bitstream
  'src/engine/channelizer.c',  # M2: polyphase filter bank → complex channels
  'src/engine/fftw_lock.c',    # FFTW planner is not thread-safe: one lock
  'src/engine/decode_cw.c',    # M3: CW backend (implements decode.h)
  'src/engine/decode_cw_v2.c', # CW v2: semi-Markov Viterbi (QSB-proof)
  'src/engine/decode_cw_v3.c', # CW v3: matched front end, calibrated LLR, kws reader
  'src/engine/decode_rtty.c',  # M7: RTTY backend (Baudot FSK)
  'src/engine/rtty_pairs.c',   # RTTY pairs held → the band's CW stays off them
  'src/engine/ort_shim.c',     # ONNX Runtime C API behind dlopen (optional)
  'src/engine/decode_deepcw.c',# DeepCW v1 neural CW backend (Conformer + CTC)
  'src/engine/decode_cw_v4.c', # CW v4: DeepCW v2 narrow on the CPU (dcw4_*)
  'src/engine/dcw4_stitch.c',  # CW v4: e04's posterior stitcher
  'src/engine/dcw4_callread.c',# CW v4: CTC call reader against MASTER.SCP
  'src/engine/nn_pool.c',     # the neural decoders' shared worker threads
  'src/engine/drtty_front.c',  # DeepRTTY: e04's spectrogram from a channel's IQ
  'src/engine/drtty_merge.c',  # DeepRTTY: e04's tokens, overlap merger, ITA2
  'src/engine/rtty_pairscan.c',# DeepRTTY: the pair finder (decode_rtty.c's, parameters)
  'src/engine/decode_rtty_deep.c', # the DeepRTTY engine (rtty:deep)
  'src/engine/drtty_kws.c',    # DeepRTTY: calls on the posteriors in ITA2 code space
  'src/engine/callev.c',       # CW v4: the evidence extractor (voices, roles)
  'src/engine/gated.c',        # … its preset gated: WX7V/WF8Z's Gated Rule (SparkGap)
  'src/engine/own_calls.c',    # … its preset learned: the station's own dictionary
  'src/engine/cw_reader.c',    # neural over re-reader (TCN+CTC, pane-only)
  'src/engine/tone_split.c',   # per-channel carrier splitter (multi-signal)
  'src/engine/snr_meter.c',    # shadow SNR against the band floor
  'src/engine/station.c',      # M5: per-frequency station tracker
  'src/engine/callsign.c',     # M4: extraction + validation
  'src/engine/spot_out.c',     # M5/M6: spot policy — dedup, rate, sinks
  'src/engine/rbn_feed.c',     # M6: RBN telnet server (CW Skimmer dialect)
  'src/engine/handoff.c',      # the telnet ports' sockets kept over an exec of ourselves
  'src/engine/pipeline.c',     # M5: the engine assembled end to end
  'src/engine/gatelog.c',      # feed-gate learning logs (decode tap + rows)
  'src/engine/devlog.c',       # [datalog] held: its writers drop lines (disk full)
  'src/engine/feed_fold.c',    # RBN feed: busted twins of a sent call
  'src/engine/oracle.c',       # measurement only: R's stations → v2 (SKIM_ORACLE)
  'src/engine/combiner.c',     # two antennas per channel (docs/PHASING.md)
  'src/engine/phase_meter.c',  # … and what the combination gives
  'src/engine/decim.c',        # WDSP's resampler for a whole ratio, on vectors
  'src/engine/band_combine.c', # … and a phased band's own IQ (waterfall, FT8)
]
engine_deps = [glib_dep, gio_dep, lws_dep, wdsp_dep, fftw3f_dep, m_dep, dl_dep]

# CW v4's network (src/engine/dcw4_kernel.h): e04's DeepCW v2 narrow model
# as a hand-written forward pass, its weights built in (weights/dcw4.*).
# The encoder (conformer.inc) is compiled once per instruction set and
# picked at run time: AVX-512 and AVX2 + FMA in libraries of their own (only
# those files may hold such code), SSE2 (x86-64's baseline) and plain arrays beside the
# loader. -ffp-contract=off: the front end must round as ONNX Runtime does.
dcw4_res = gnome.compile_resources('ionospotter-dcw4-weights',
  'weights/dcw4.gresource.xml',
  source_dir : 'weights',
  c_name : 'skim_dcw4_weights',
)
# The DeepRTTY engine's network (src/engine/drtty_kernel.h): e04's DeepRTTY
# model the same way — the same encoder source with its own shapes
# (drtty_cf.h), its weights built in (weights/drtty.*), in the same two
# libraries.
drtty_res = gnome.compile_resources('ionospotter-drtty-weights',
  'weights/drtty.gresource.xml',
  source_dir : 'weights',
  c_name : 'skim_drtty_weights',
)
dcw4_x86_64 = host_machine.cpu_family() == 'x86_64'
dcw4_avx2_lib = static_library('dcw4-avx2',
  ['src/engine/dcw4_enc_avx2.c', 'src/engine/drtty_enc_avx2.c'],
  c_args : dcw4_x86_64 ? ['-mavx2', '-mfma'] : [],
)
dcw4_avx512_args = ['-mavx512f', '-mavx512dq', '-mavx512vl', '-mavx2', '-mfma']
dcw4_avx512_lib = static_library('dcw4-avx512',
  ['src/engine/dcw4_enc_avx512.c', 'src/engine/drtty_enc_avx512.c'],
  c_args : ['-ffp-contract=off'] +
           (dcw4_x86_64 and cc.has_multi_arguments(dcw4_avx512_args) ? dcw4_avx512_args : []),
)
# CW v4's network in int8: vpdpbusd on zmm, and on ymm (by inline asm: no -mavxvnni needed)
dcw4_vnni_args = dcw4_avx512_args + ['-mavx512bw', '-mavx512vnni']
dcw4_q8_avx512_lib = static_library('dcw4-q8-avx512',
  ['src/engine/dcw4_enc_q8_avx512.c'],
  c_args : ['-ffp-contract=off'] +
           (dcw4_x86_64 and cc.has_multi_arguments(dcw4_vnni_args) ? dcw4_vnni_args : []),
)
dcw4_q8_avxvnni_lib = static_library('dcw4-q8-avxvnni',
  ['src/engine/dcw4_enc_q8_avxvnni.c'],
  c_args : dcw4_x86_64 ? ['-mavx2', '-mfma', '-ffp-contract=off'] : [],
)
dcw4_lib = static_library('dcw4',
  ['src/engine/dcw4_kernel.c', 'src/engine/dcw4_enc_sse.c',
   'src/engine/dcw4_enc_generic.c', 'src/engine/dcw4_enc_q8_generic.c', dcw4_res,
   'src/engine/drtty_kernel.c', 'src/engine/drtty_enc_sse.c',
   'src/engine/drtty_enc_generic.c', drtty_res],
  c_args : ['-ffp-contract=off'],
  dependencies : [glib_dep, gio_dep, m_dep],
  link_with : [dcw4_avx2_lib, dcw4_avx512_lib, dcw4_q8_avx512_lib, dcw4_q8_avxvnni_lib],
)

engine_lib = static_library('ionospotter-engine',
  engine_sources,
  include_directories : engine_inc,
  dependencies : engine_deps,
  link_with : dcw4_lib,
)

# --- Gates (offline tests + live probes, sdr-for-linux house style) ---------
# M1: offline gate — mock TCI server + skim_tci_client round-trip (handshake,
# Stream reassembly, conjugate orientation, spot plumbing).
ionospotter_tci_test = executable('ionospotter-tci-test',
  ['src/tci_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('tci-client', ionospotter_tci_test, timeout : 60)

# M1: live gate — IQ ingest + orientation eyeball check against a running
# sdr-for-linux (ws://host:40001).
executable('ionospotter-tci-probe',
  ['src/tci_probe_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)

# Offline gate — mock Red Pitaya sdr-receiver-hpsdr (UDP) + skim_hpsdr_client:
# discovery, EP2 bytes (rate, one RX, ppm-corrected word), RF-inverted wire
# conjugated on ingest, gap zero-fill, busy/take-over etiquette, stop, watchdog.
ionospotter_hpsdr_test = executable('ionospotter-hpsdr-test',
  ['src/hpsdr_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('hpsdr-client', ionospotter_hpsdr_test, timeout : 60)

# The shared IQ (src/headless/p1share.c, docs/SHARE.md): this PC as a Red
# Pitaya — the wire as Pavel Demin's server, pass-through byte for byte, IN1
# and IN2 sample for sample, the pace, holes and anchors, sign of life,
# limits, a restart, the stamps a phasing IonoSpotter asks for, the history
# (share_hist.h) — against raw Protocol 1 clients on 127.0.0.1.
ionospotter_p1share_test = executable('ionospotter-p1share-test',
  ['src/p1share_test.c', 'src/headless/p1share.c', 'src/headless/p1ddc.c', 'src/headless/share_hist.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('p1-share', ionospotter_p1share_test, timeout : 90)

# The shared IQ's virtual DDC (src/headless/p1ddc.c): tones through every
# pair of rates against what must come out — frequency, amplitude, the
# absolute sample's phase; nothing from the band's other edge or its edge
# zone, nothing folded; no delay beside a pass-through; IN1/IN2 in step over
# retunes; and its cost on this CPU.
ionospotter_p1ddc_test = executable('ionospotter-p1ddc-test',
  ['src/p1ddc_test.c', 'src/headless/p1ddc.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('p1-ddc', ionospotter_p1ddc_test, timeout : 60)

# Offline gate — the skimmer's Red Pitaya agent (rp/agent/ionospotter-rp.c: plain
# C + pthreads, the board's build is static armhf via rp/build-arm.sh) built
# for this machine and run in --sim on two loopback addresses, driven by
# skim_hpsdr_client: Pavel's discovery byte for byte, the SKRP marker, two
# streams (96 + 384 kHz), inputs switched live, ctl status, the orphan stop.
ionospotter_rp_host = executable('ionospotter-rp-host',
  ['rp/agent/ionospotter-rp.c'],
  dependencies : [threads_dep, m_dep],
)
ionospotter_rp_agent_test = executable('ionospotter-rp-agent-test',
  ['src/rp_agent_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('rp-agent', ionospotter_rp_agent_test, args : [ionospotter_rp_host], timeout : 60)
# the agent's hardware watchdog: armed late, fed, disarmed by a clean stop, never on nowayout
test('rp-watchdog', find_program('tests/rp-watchdog.sh'), args : [ionospotter_rp_host], timeout : 60)
# … its log and its kernel's sent to the PC: the lines kept, sent again from
# where the PC is, a stall with each thread's place
test('rp-log', find_program('tests/rp-log.sh'), args : [ionospotter_rp_host], timeout : 60)
# SKRS (src/engine/rp_stream.c) from the agent on the skimmer's own
# bitstream, simulated: 20 streams at every rate, a pair aligned by the
# hardware index, beside P1, the stop and the keep-alive timeout.
ionospotter_rp_stream_test = executable('ionospotter-rp-stream-test',
  ['src/rp_stream_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('rp-stream', ionospotter_rp_stream_test, args : [ionospotter_rp_host], timeout : 60)
# the agent's ring reader word by word, in memory: the slots' positions shown
# once a batch of bursts against at every sample — the same datagrams and the
# same state, far fewer positions
rp_batch_tests = []
foreach n : ['0', '16']
  rp_batch_tests += executable('ionospotter-rp-batch-' + n + '-test',
    ['src/rp_batch_test.c'],
    c_args : ['-DSK_BATCH_BURSTS=' + n],
    dependencies : [threads_dep, m_dep],
  )
endforeach
test('rp-batch', find_program('tests/rp-batch.sh'), args : rp_batch_tests, timeout : 120)
# … and the same on the skimmer's own bitstream (docs/FPGA.md), simulated:
# slots, the ring, hardware indices
test('rp-agent-skrf', ionospotter_rp_agent_test, args : [ionospotter_rp_host, '--sim-skrf'], timeout : 60)
# … and as each board (docs/BOARDS.md): the detection table, a TRX-duo's
# and a 125-14's bitstream, --board, another board's bitstream and a
# 125-MHz board's stock receiver (watching only)
test('rp-boards', ionospotter_rp_agent_test, args : [ionospotter_rp_host, '--boards'], timeout : 90)
# … and the bitstreams this build ships: each board's in fpga/bin, its
# sha256, the build's copy, the AppImage's glob (docs/BOARDS.md, F8)
test('rp-bits', find_program('tests/rp-bits.sh'),
  args : [meson.project_source_root(), meson.project_build_root()], timeout : 30)

# … and the same source for the board: static armhf (Pavel's Alpine is musl,
# so nothing shared), shipped in the AppImage for rp_manage to install.
# The skimmer's own bitstream (docs/FPGA.md): built with Vivado by hand
# (fpga/build.sh), kept in git with its sha256; copied beside the binaries
# for rp_manage (skim_hd_rp_bit_path) and into the AppImage.
ionospotter_rp_bit = configure_file(input : 'fpga/bin/ionospotter_rp_122_88.bit',
  output : 'ionospotter_rp_122_88.bit', copy : true)
# … and its fast variant: 16 slots + 4 fast receivers (docs/FASTRX.md)
ionospotter_rp_bit_fast = configure_file(input : 'fpga/bin/ionospotter_rp_122_88_fast.bit',
  output : 'ionospotter_rp_122_88_fast.bit', copy : true)
# … and the other boards' (rp/agent/boards.h, docs/BOARDS.md)
# (their fast variants: 16 slots + 4 fast receivers on the Z7020, the 4 fast
# receivers alone on the Zynq-7010s — docs/FASTRX.md)
foreach b : ['ionospotter_rp_125_14', 'ionospotter_rp_125_14_z20', 'ionospotter_rp_trx_duo',
             'ionospotter_rp_125_14_fast', 'ionospotter_rp_125_14_z20_fast', 'ionospotter_rp_trx_duo_fast']
  configure_file(input : 'fpga/bin/' + b + '.bit', output : b + '.bit', copy : true)
endforeach

arm_cc = find_program('arm-linux-gnueabihf-gcc', required : get_option('rp_agent'))
if arm_cc.found()
  ionospotter_rp_armhf = custom_target('ionospotter-rp-armhf',
    input : 'rp/agent/ionospotter-rp.c',
    output : 'ionospotter-rp-armhf',
    command : [arm_cc, '-O2', '-Wall', '-Wextra', '-static', '-march=armv7-a', '-mfpu=neon',
               '-mfloat-abi=hard', '-s', '-o', '@OUTPUT@', '@INPUT@', '-lm'],
    depend_files : files('rp/agent/boards.h', 'src/engine/phase2x2.h'),
    build_by_default : true,
  )
endif

# Live gate — discovery + IQ ingest straight from an HPSDR Protocol 1
# receiver (Red Pitaya sdr_receiver_hpsdr); records cf32 + .meta for replay.
ionospotter_hpsdr_probe = executable('ionospotter-hpsdr-probe',
  ['src/hpsdr_probe_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)

# M3 A/B harness: offline decode of a probe-recorded cf32 sample through the
# full pipeline — decoder versions diff on the same off-air corpus.
ionospotter_replay = executable('ionospotter-replay',
  ['src/replay_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)

# Replay a decode tap (headless [feed] learn / [datalog]) through the
# extractor → station table → RBN gate, offline, on the tap's own clock.
ionospotter_tap_replay = executable('ionospotter-tap-replay',
  ['src/tap_replay_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)

# The evidence extractor (callev.c) over a v4 word dump (SKIM_DCW4_WTAP):
# a spot line a decision, the prototype's format — the bench and the gate.
ionospotter_callev_replay = executable('ionospotter-callev-replay',
  ['src/callev_replay_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)

# Gate callev: the evidence extractor on synthetic words (runner, caller,
# glued word, a call read once) and, when /var/tmp/skimmer-iq/callev holds a
# real band-hour's word dump, its decisions byte for byte.
ionospotter_callev_test = executable('ionospotter-callev-test',
  ['src/callev_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('callev', ionospotter_callev_test, args : [ionospotter_callev_replay], timeout : 120)

# Gate own-calls: the station's own dictionary (own_calls.c) — hand-made
# spots, a day file and back, the history; with /var/tmp/skimmer-iq/own real
# candidates as tools/pileup-sim/nn/own.py's, bit for bit.
ionospotter_own_test = executable('ionospotter-own-test',
  ['src/own_calls_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('own-calls', ionospotter_own_test, timeout : 120)

# Gate gated: the Gated Rule's C port (Chris White WX7V's and Fred Krause WF8Z's, from SparkGap)
# against spot_rule2.py's own spots on 40 passes of CQ WW 20 m (tests/gated,
# tools/gated-fixture.py).
ionospotter_gated_test = executable('ionospotter-gated-test',
  ['src/gated_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('gated', ionospotter_gated_test, args : [meson.current_source_dir() / 'tests' / 'gated'], timeout : 60)

# Decoder benchmark: the CW backend alone on dumped channelizer channels
# (ionospotter-replay SKIM_DUMP_CHAN) — skimmer-compare/cqww/corpus.py.
executable('ionospotter-cw-bench',
  ['src/cw_bench_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)

# M2: WDSP subset smoke — headers compile against our c11, fir_bandpass +
# create_resample link and behave (the sdrfl-wdsp-smoke counterpart).
ionospotter_wdsp_smoke = executable('ionospotter-wdsp-smoke',
  ['src/wdsp_smoke.c'],
  dependencies : [wdsp_dep, m_dep],
  # includes WDSP's comm.h, which needs the GNU dialect (see vendor/wdsp/meson.build)
  override_options : ['c_std=gnu11'],
)
test('wdsp-smoke', ionospotter_wdsp_smoke, timeout : 30)

# M2: offline gate — polyphase channelizer on synthetic tones (isolation,
# alias rejection, phase preservation, CPU headroom).
ionospotter_chan_test = executable('ionospotter-chan-test',
  ['src/chan_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('channelizer', ionospotter_chan_test, timeout : 120)

# M3: offline gate — CW backend on synthetic keying (speeds, SNR, jitter,
# QSB, speed change, squelch-on-noise, channelizer integration).
ionospotter_cw_test = executable('ionospotter-cw-test',
  ['src/cw_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('cw-decode', ionospotter_cw_test, timeout : 120)

# M7: offline gate — RTTY backend on synthetic Baudot FSK (ITA2 bit-vector
# truth, offsets, figures/UOS, reversed polarity, AWGN/QSB/selective fade,
# squelch on noise/CW/two-carrier, wide-passband channelizer integration).
ionospotter_rtty_test = executable('ionospotter-rtty-test',
  ['src/rtty_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('rtty-decode', ionospotter_rtty_test, timeout : 120)

# DeepCW: offline gate — tile builder (bin seating, +30 Hz offset sign,
# level, gate on keyed vs noise), the pure commit rule on synthetic CTC
# matrices, and — only when SKIM_ORT_LIB / SKIM_DEEPCW_MODEL resolve — the
# real model on a synthetic keyed tone (exit 77 = SKIP otherwise).
ionospotter_deepcw_test = executable('ionospotter-deepcw-test',
  ['src/deepcw_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
# SKIM_DEEPCW_SYNC=1: the backend batches inference on worker threads, so in
# async mode it is the scheduler that decides whether a character was already
# committed when the TX hold cuts in -- the "flush" checks then compare two
# snapshots that both move, and the gate failed 17 runs in 20. Inference
# inline makes the gate a test of the decode logic, which is what it asserts.
test('deepcw-decode', ionospotter_deepcw_test, timeout : 300,
  env : ['SKIM_DEEPCW_SYNC=1'])

# CW v4's network: the built-in blob and its pin, every encoder this CPU
# runs against the plain-array one (|Δ p| ≤ 1e-4, the same greedy text),
# a keyed tile read back; with SKIM_DCW4_ONNX=<model_narrow.onnx> and an
# ONNX Runtime also against the model itself (said SKIP otherwise).
ionospotter_dcw4_kernel_test = executable('ionospotter-dcw4-kernel-test',
  ['src/dcw4_kernel_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('dcw4-kernel', ionospotter_dcw4_kernel_test, timeout : 120)

# The DeepRTTY network (drtty_kernel.h): the built-in blob, every encoder
# against the plain-array one, all of them against ONNX Runtime's log-probs
# of tests/drtty/ (tools/deeprtty_extract.py --fixture), the text read back.
ionospotter_drtty_kernel_test = executable('ionospotter-drtty-kernel-test',
  ['src/drtty_kernel_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('drtty-kernel', ionospotter_drtty_kernel_test,
  args : [meson.current_source_dir() / 'tests' / 'drtty'], timeout : 300)

# The web page's CW palette: the same network in JavaScript
# (web/cw/deepcw-net.js) against the C kernel's plain-array encoder on
# synthetic CW through the palette's own front end — the probabilities within
# 1e-4, the same text. Needs node; without it the gate is not defined.
ionospotter_dcw4_ref = executable('ionospotter-dcw4-ref',
  ['src/dcw4_ref_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
# The 125-MHz boards' chain to an exact 768 kHz (docs/BOARDS.md): exact,
# flat, aliasing no worse than the 122.88 chain — with numpy only (no
# Vivado needed; the coefficients it checks are the ones the bitstream takes)
py3_prog = find_program('python3', required : false)
if py3_prog.found() and run_command(py3_prog, '-c', 'import numpy', check : false).returncode() == 0
  test('fpga-chain125', py3_prog,
    args : [files('fpga/projects/ionospotter_rp_122_88/filters/chain125.py'), '--check'],
    timeout : 300)
endif
node_prog = find_program('node', required : false)
if node_prog.found()
  test('cw-palette-net', node_prog,
    args : [files('tests/cw-palette-net.js'), files('web/cw/deepcw-net.js'),
            files('weights/deepcw-v4-narrow.bin'), ionospotter_dcw4_ref],
    timeout : 120)
  # The CW palette's CWformer (web/cwformer/, upstream's files and ONNX
  # Runtime Web unchanged) through its worker (web/cw/cwformer-worker.js):
  # the pins of web/cwformer/VENDOR.md and the worker's PIN against the
  # files, and synthetic CW read to its text by the worker's own code.
  test('cwformer-web', node_prog,
    args : [files('tests/cwformer-web.mjs'), meson.current_source_dir() / 'web'],
    timeout : 300)
  # The RTTY palette's DeepRTTY in JavaScript (web/drtty/deeprtty.js): the
  # network against ONNX Runtime's log-probs of tests/drtty/, and the
  # palette's path on synthetic 8 kHz audio (IQ, windows, merger, ITA2).
  test('rtty-palette-net', node_prog,
    args : [files('tests/rtty-palette-net.js'), files('web/drtty/deeprtty.js'),
            files('weights/deeprtty.bin'), meson.current_source_dir() / 'tests' / 'drtty'],
    timeout : 600)
  # The RTTY palette's merge (web/rtty-merge.js) and IonoTTY's decoders A
  # and B in JavaScript (web/ionotty/rtty-dec.js): A and B against the C
  # build's characters (tests/rtty-merge/ionotty-c.txt), the vote on made-up
  # characters, and all four decoders + the merge on synthetic audio — the
  # merged text no worse than the best single decoder's (2 characters).
  test('rtty-merge', node_prog,
    args : [files('tests/rtty-merge.js'), meson.current_source_dir() / 'web',
            files('weights/deeprtty.bin'), meson.current_source_dir() / 'tests' / 'rtty-merge'],
    workdir : meson.current_source_dir() / 'tests',
    timeout : 600)
  # The waterfall's audio through WebRTC's NetEq in JavaScript (web/neteq/):
  # drift, stalls, gaps, the tone across stretches, and its DSP parts
  # bit-exact with upstream's C++ (tools/neteq-ref/compare.sh).
  test('neteq-js', node_prog,
    args : [files('tests/neteq-js.js'), files('web/neteq/neteq.js')],
    timeout : 120)
  # The link to another web application in the browser (web/link.js,
  # docs/LINK.md) between made-up windows: who is answered, what goes out.
  test('link-js', node_prog,
    args : [files('tests/link-js.js'), files('web/link.js')],
    timeout : 30)
  # The packets that went to APRS-IS as Statistics → Passed on reads them
  # (web/aprs.js): positions, objects, messages, weather, aprs.fi's links.
  test('aprs-js', node_prog,
    args : [files('tests/aprs-js.js'), files('web/aprs.js')],
    timeout : 30)
  # The band rotation in Settings (web/rotation.js): a set's start, what the
  # config would refuse, the RBN Aggregator's rotation from its own files.
  test('rotation-js', node_prog,
    args : [files('tests/rotation-js.js'), files('web/rotation.js')],
    timeout : 30)
endif

# CW v4 from the network's output on: the normalisation, the posterior
# stitcher on synthetic CTC streams, the CTC call reader against a test
# MASTER.SCP, the backend on synthetic keyed IQ (inference inline).
ionospotter_dcw4_stream_test = executable('ionospotter-dcw4-stream-test',
  ['src/dcw4_stream_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('dcw4-stream', ionospotter_dcw4_stream_test, timeout : 120)

# What CW v4's network costs here: windows/s per encoder on 1 and N threads,
# keyed channels carried, CPU per channel-second.
executable('ionospotter-dcw4-bench',
  ['src/dcw4_bench_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
executable('ionospotter-drtty-bench',
  ['src/drtty_bench_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)

# e04's rtty_stream.py on our code: a 3200 S/s recording through e04's front
# end, our kernel and merger (tools/deeprtty-ref/compare.sh holds it to the
# Python with ONNX Runtime).
ionospotter_drtty_front_test = executable('ionospotter-drtty-front-test',
  ['src/drtty_front_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('drtty-front', ionospotter_drtty_front_test, timeout : 300)

# The DeepRTTY engine's backend (decode_rtty_deep.c) on synthetic channels:
# acquisition, windows, polarity, an over's end, ownership, noise.
ionospotter_drtty_stream_test = executable('ionospotter-drtty-stream-test',
  ['src/drtty_stream_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('drtty-stream', ionospotter_drtty_stream_test, timeout : 300)

# Calls scored on DeepRTTY's posteriors in ITA2 code space (a lost shift
# included) and the call reader against MASTER.SCP.
ionospotter_drtty_callread_test = executable('ionospotter-drtty-callread-test',
  ['src/drtty_callread_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('drtty-callread', ionospotter_drtty_callread_test, timeout : 60)

executable('ionospotter-drtty-ref',
  ['src/drtty_ref_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)

# Tone splitter: offline gate — sideband immunity, Δf 50/30 Hz splits with
# both texts copied, Δf 15 Hz contested, slot TTL collapse/re-engage, and the
# WHOLE offline pipeline with SKIM_TONE_SPLIT=1 (both calls, no mutations).
ionospotter_split_test = executable('ionospotter-split-test',
  ['src/split_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('tone-split', ionospotter_split_test, timeout : 120)

# Shadow SNR meter: a keyed carrier of known SNR_2500 in white noise
# through the CW channelizer reads back — -10..+40 dB, off centre, busy band.
ionospotter_snr_test = executable('ionospotter-snr-test',
  ['src/snr_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('snr-meter', ionospotter_snr_test, timeout : 120)

# Two-antenna phasing (docs/PHASING.md): the combiner and its meters on a
# synthetic pair whose truth is known per channel — MRC gain, one and two
# interferers nulled, B a copy of A, an empty IN2, mode A bit for bit,
# Fixed; the per-channel gain, floor drop and D_max against the truth.
ionospotter_phase_test = executable('ionospotter-phase-test',
  ['src/phase_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('phase', ionospotter_phase_test, timeout : 300)

# What phasing gave, kept: minute rows, quarter-hour rows, a reopen, a new
# layout (headless/phase_hist.h).
ionospotter_phase_hist_test = executable('ionospotter-phase-hist-test',
  ['src/phase_hist_test.c', 'src/headless/phase_hist.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('phase-hist', ionospotter_phase_hist_test, timeout : 60)

# Merged decoding's FT8/FT4 and JS8 counts, kept: minute and quarter-hour
# rows, a window, a reopen, a file of another layout (headless/digi_hist.h).
ionospotter_digi_hist_test = executable('ionospotter-digi-hist-test',
  ['src/digi_hist_test.c', 'src/headless/digi_hist.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
)
test('digi-hist', ionospotter_digi_hist_test, timeout : 60)

# P0's tool: what phasing gives on a recorded pair (rp-spike pair or
# [record]), the same code as the skimmer; gated on a synthetic pair.
ionospotter_phase_bench = executable('ionospotter-phase-bench',
  ['src/phase_bench_main.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
# The truth bench's reader: what phasing really gave each transmission of a
# replay's SKIM_DUMP_PHASE dump, measured on the samples (docs/PHASING.md).
ionospotter_phase_truth = executable('ionospotter-phase-truth',
  ['src/phase_truth_main.c'],
  include_directories : include_directories('src'),
  dependencies : [glib_dep, m_dep],
)
# Synthetic CW traffic with known truth for the evidence extractor (Vojta
# OK1IAK's method: scenes → his pathsim → v4 → callev; tools/pileup-sim/).
ionospotter_pileup_sim = executable('ionospotter-pileup-sim',
  ['src/pileup_sim_main.c'],
  dependencies : [glib_dep, m_dep],
)
test('phase-bench', find_program('tests/phase-bench.sh'),
  args : [meson.current_build_dir()],
  depends : [ionospotter_phase_test, ionospotter_phase_bench], timeout : 300)

# M4: offline gate — callsign validity (ITU allocation), labelled-corpus
# precision/recall, fragment feeds, dictionary boost, noise fuzz.
ionospotter_call_test = executable('ionospotter-call-test',
  ['src/call_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('callsign', ionospotter_call_test, timeout : 60)

# RBN feed twin fold: a glued/cut twin of a call sent lately on the
# frequency is held back unless it is the better-attested call.
ionospotter_feed_fold_test = executable('ionospotter-feed-fold-test',
  ['src/feed_fold_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('feed-fold', ionospotter_feed_fold_test, timeout : 60)

# M5: offline gate — station tracker units, spot policy units, and the WHOLE
# pipeline over a real WebSocket against a mock TCI server (spots come back).
ionospotter_spot_test = executable('ionospotter-spot-test',
  ['src/spot_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('spot-pipeline', ionospotter_spot_test, timeout : 120)

# M6: offline gate — the RBN telnet feed: login handshake, cluster line
# format, multi-client broadcast; then the OFFLINE pipeline against a local
# telnet sink (CQ-only etiquette, dedup, exact kHz, no unvalidated calls).
ionospotter_rbn_test = executable('ionospotter-rbn-test',
  ['src/rbn_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('rbn-feed', ionospotter_rbn_test, timeout : 120)

# headless.ini parsing: defaults, band modes, host@ppm, refusals with reasons.
ionospotter_config_test = executable('ionospotter-config-test',
  ['src/config_test.c', 'src/headless/config.c', 'src/headless/ohf_dials.c', 'src/headless/schedule.c', 'src/headless/rotation.c', 'src/headless/dxcc.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('config', ionospotter_config_test, timeout : 30)

# [peers]: other skimmers' feeds read, their CQ spots handed on; the line parser.
ionospotter_peers_test = executable('ionospotter-peers-test',
  ['src/peers_test.c', 'src/headless/peers.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('peers', ionospotter_peers_test, timeout : 60)

# The hub's side of the hub ↔ worker link: handshake, int24 IQ, lines, lag.
ionospotter_hub_test = executable('ionospotter-hub-test',
  ['src/hub_test.c', 'src/headless/hub.c', 'src/headless/config.c', 'src/headless/ohf_dials.c', 'src/headless/schedule.c', 'src/headless/rotation.c', 'src/headless/dxcc.c', 'src/headless/web.c',
   'src/headless/visitors.c', 'src/headless/manager.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [soup_dep, crypto_dep, zlib_dep],
)
test('hub', ionospotter_hub_test, timeout : 60)

# PSK Reporter: the datagram byte for byte against pskreporter.info/pskdev.html,
# split under the limit; the uploader against a local UDP listener.
ionospotter_pskreporter_test = executable('ionospotter-pskreporter-test',
  ['src/pskreporter_test.c', 'src/headless/pskreporter.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('pskreporter', ionospotter_pskreporter_test, timeout : 60)

# FT8/FT4 to the RBN: WSJT-X's UDP messages byte for byte (the ones RBN
# Aggregator 6.7 took, RBN.md "FT8 and FT4"), the sender against a local
# listener — a dial's Status before its decodes, batches whole across threads.
test('wsjtx-udp', executable('ionospotter-wsjtx-udp-test',
  ['src/wsjtx_udp_test.c', 'src/headless/wsjtx_udp.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
), timeout : 60)

# The 7-day history: buckets, reopen with re-ordered bands, a foreign file.
ionospotter_stats_test = executable('ionospotter-stats-test',
  ['src/stats_test.c', 'src/headless/stats.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
# slow on CI's machines: 15-27 s, over 30 on 2026-12-27 (7 s on hra3)
test('stats', ionospotter_stats_test, timeout : 120)

# The spot archive: a gzip file a UTC day, one member a flush, a refused disk.
ionospotter_archive_test = executable('ionospotter-archive-test',
  ['src/archive_test.c', 'src/headless/archive.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('archive', ionospotter_archive_test, timeout : 30)

# The spot database: four threads, totals, hourly, retention, import, a kill mid-write.
ionospotter_spotdb_test = executable('ionospotter-spotdb-test',
  ['src/spotdb_test.c', 'src/headless/spotdb.c', 'src/headless/spotpack.c', 'src/headless/spotlog.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [sqlite_dep, zlib_dep],
)
test('spotdb', ionospotter_spotdb_test, timeout : 120)

# The spot database's query helper: read-only, shut in (Landlock, seccomp,
# limits), a fixed list of questions — the web page's only way into it.
ionospotter_dbq = executable('ionospotter-dbq',
  ['src/dbq_main.c', 'src/headless/sandbox.c', 'src/headless/spotpack.c'],
  include_directories : [include_directories('src')],
  dependencies : [sqlite_dep, zlib_dep],
  c_args : ['-D_GNU_SOURCE'],
)
ionospotter_dbq_test = executable('ionospotter-dbq-test',
  ['src/dbq_test.c', 'src/headless/dbq.c', 'src/headless/spotdb.c', 'src/headless/spotpack.c', 'src/headless/spotlog.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [sqlite_dep, zlib_dep],
)
test('dbq', ionospotter_dbq_test, args : [ionospotter_dbq.full_path()], depends : ionospotter_dbq,
     timeout : 120)

# The page's spots across a restart: saved, read back, old ones and bad lines left out.
ionospotter_spotlog_test = executable('ionospotter-spotlog-test',
  ['src/spotlog_test.c', 'src/headless/spotlog.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('spotlog', ionospotter_spotlog_test, timeout : 30)

# The waterfall's DSP: a tone lands in its pixel at its level, zoom, edges.
ionospotter_waterfall_test = executable('ionospotter-waterfall-test',
  ['src/waterfall_test.c', 'src/headless/waterfall.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [soup_dep],
  link_with : engine_lib,
)
test('waterfall', ionospotter_waterfall_test, timeout : 30)

# The decoder helpers' runner: side by side in four threads with one
# cancellable (GLib's own cancellable path corrupted the heap there), a failed
# exit, a cancel that kills.
ionospotter_helper_run_test = executable('ionospotter-helper-run-test',
  ['src/helper_run_test.c', 'src/headless/helper_run.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('helper-run', ionospotter_helper_run_test, timeout : 60)

# WSPR: the dials, wsprd's lines, the WSPRnet form; two synthetic WSPR
# signals at 48 and 192 kHz through the shift, the resamplers, the capture,
# the .c2 file and ionospotter-wsprd; the decoder thread, the stations of 24 h,
# the upload to a local stand-in for WSPRnet.
ionospotter_wspr_test = executable('ionospotter-wspr-test',
  ['src/wspr_test.c', 'src/headless/wspr.c', 'src/headless/helper_run.c'],
  include_directories : [include_directories('src'), engine_inc, wsprd_enc_inc],
  dependencies : engine_deps + [soup_dep],
  link_with : [wsprd_enc_lib, engine_lib],
)
test('wspr', ionospotter_wspr_test, args : [ionospotter_wsprd], timeout : 120)

# FT8/FT4: ionospotter-ft8d (WSJT-X's decoders, vendor/wsjtx-ft) on synthetic
# air — tones from upstream's ft8code/ft4code (so our CRC-14 stub is checked
# by the decoder's Fortran one), two messages a cycle with their SNR, DT and
# frequency, two cycles in one run, noise alone, a WAV at the wrong rate.
# digi-rx: the FT8/JS8/JTTY front end's sharp filter, a partitioned FFT
# convolution, against WDSP's direct one it replaced — sample for sample.
ionospotter_digi_rx_test = executable('ionospotter-digi-rx-test',
  ['src/digi_rx_test.c', 'src/headless/digi_rx.c'],
  c_args : ['-DSKIM_DIGI_RX_TEST'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('digi-rx', ionospotter_digi_rx_test, timeout : 60)

if ft8_enabled
  # The whole [ft8]: the dials, the lines and each message's sender; FT8 and
  # FT4 in IQ at 48 and 192 kHz through the DSP, the cycles, the WAV and
  # ionospotter-ft8d — decodes, no mirror from below the dial, the spots folded;
  # a decoder slower than the cycles skips the waiting ones.
  ionospotter_ft8_test = executable('ionospotter-ft8-test',
    ['src/ft8_test.c', 'src/headless/ft8.c', 'src/headless/win_snr.c', 'src/headless/digi_rx.c', 'src/headless/helper_run.c'],
    include_directories : [include_directories('src'), engine_inc],
    dependencies : engine_deps,
    link_with : engine_lib,
  )
  test('ft8', ionospotter_ft8_test,
       args : [ionospotter_ft8d, ionospotter_ft8code, ionospotter_ft4code], timeout : 240)
  # The bench on real air: a recorded cf32 through the whole [ft8] (and with
  # --keep the cycles' WAVs, for WSJT-X's own jt9).
  executable('ionospotter-ft8-replay', ['src/ft8_replay_main.c', 'src/headless/ft8.c', 'src/headless/win_snr.c', 'src/headless/digi_rx.c', 'src/headless/helper_run.c', 'src/headless/wsjtx_udp.c'],
    include_directories : [include_directories('src'), engine_inc],
    dependencies : engine_deps,
    link_with : engine_lib,
  )
  ionospotter_ft8d_test = executable('ionospotter-ft8d-test', 'src/ft8d_test.c',
    dependencies : [glib_dep, m_dep])
  test('ft8d', ionospotter_ft8d_test,
       args : [ionospotter_ft8d, ionospotter_ft8code, ionospotter_ft4code], timeout : 120)
  # the OSD in C (vendor/wsjtx-ft/osd174_91_c.c) against upstream's Fortran, bit for bit; one k a process
  test('osd-c', ionospotter_osd_test, args : ['91'], timeout : 120)
  test('osd-c-k77', ionospotter_osd_test, args : ['77'], timeout : 120)
  # JTTY: WSJT-X's modulator (sjtty) → a band's IQ → digi_rx's stream →
  # ionospotter-jttyd → the sender spotted; the helper's line, the senders
  ionospotter_jtty_test = executable('ionospotter-jtty-test',
    ['src/jtty_test.c', 'src/headless/jtty.c', 'src/headless/digi_rx.c'],
    include_directories : [include_directories('src'), engine_inc],
    dependencies : engine_deps,
    link_with : engine_lib,
  )
  test('jtty', ionospotter_jtty_test, args : [ionospotter_jttyd, ionospotter_sjtty], timeout : 120)
  # … and in the browser (jtty-palette.js HERE): WIFILT's JS port of the same
  # receiver on the waterfall's 8 kHz µ-law and on Fast RX's IQ made USB by
  # RxDsp.feed — the message back whole both ways
  if node_prog.found()
    test('jtty-browser', node_prog, args : [files('tests/jtty-browser.js'), ionospotter_sjtty,
                                            meson.current_source_dir() / 'web'], timeout : 120)
  endif
endif

# Long-wave time signals: every station as its transmitter sends it, late by
# a known way on a clock that is off, read and measured; all of them in one
# band through the product's module
ionospotter_timesig_test = executable('ionospotter-timesig-test',
  ['src/timesig_test.c', 'src/headless/timesig.c', 'src/headless/timesig_dec.c', 'src/headless/timesig_synth.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('timesig', ionospotter_timesig_test, args : ['decoders'], timeout : 120)
test('timesig-band', ionospotter_timesig_test, args : ['band'], timeout : 180)
test('timesig-ab', ionospotter_timesig_test, args : ['ab'], timeout : 180)
test('timesig-na', ionospotter_timesig_test, args : ['na'], timeout : 120)

# The NCDXF beacons: the detector against made ones (every beacon, weak, wide,
# on two antennas with a noise both have), what must not pass for one, the
# module over its file and back
ncdxf_sources = ['src/headless/ncdxf.c', 'src/headless/ncdxf_det.c']
ionospotter_ncdxf_test = executable('ionospotter-ncdxf-test',
  ['src/ncdxf_test.c', 'src/headless/ncdxf_synth.c', 'src/headless/scp_update.c'] + ncdxf_sources,
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [curl_dep],
  link_with : engine_lib,
)
test('ncdxf', ionospotter_ncdxf_test, args : ['detector'], timeout : 120)
test('ncdxf-module', ionospotter_ncdxf_test, args : ['module'], timeout : 180)
# … a band's recording through it
executable('ionospotter-ncdxf-replay', ['src/ncdxf_replay_main.c', 'src/headless/scp_update.c'] + ncdxf_sources,
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [curl_dep],
  link_with : engine_lib,
)

# [ntp]: the averaged clock as an NTP server — the packet, the loopback, what
# is not answered
test('ntp', executable('ionospotter-ntpd-test',
  ['src/ntpd_test.c', 'src/headless/ntpd.c', 'src/headless/timesig.c', 'src/headless/timesig_dec.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
  link_with : engine_lib,
), timeout : 60)

# Long-wave time signals: a recording through one station's decoder
executable('ionospotter-timesig-replay', ['src/timesig_replay_main.c', 'src/headless/timesig_dec.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
  link_with : engine_lib,
)

# JS8: ionospotter-js8d (JS8Call-improved's decoder, vendor/js8call) on synthetic
# air — frames of our packer, tones from upstream's own encoder; and the whole
# [js8] (dials, lines, unpacking against WIFILT's js8-protocol.js, senders,
# deep-frame confirmation, IQ at 48 and 192 kHz through the DSP and every
# submode's periods).
if js8_enabled
  js8_sources = ['src/headless/js8.c', 'src/headless/js8_unpack.c', 'src/headless/js8_aprs.c', 'src/headless/js8_inbox.c',
                 'src/headless/digi_rx.c',
                 'src/headless/helper_run.c']
  ionospotter_js8_test = executable('ionospotter-js8-test', ['src/js8_test.c'] + js8_sources,
    include_directories : [include_directories('src'), engine_inc],
    dependencies : engine_deps,
    link_with : engine_lib,
  )
  test('js8', ionospotter_js8_test, args : [ionospotter_js8d, ionospotter_js8code,
                                            files('tests/js8/aprs-vectors.txt'), files('web/js8/js8-jsc.bin')],
       timeout : 300)
  # The bench on real air: a recorded cf32 through the whole [js8] (and with
  # --keep the periods' WAVs, for JS8Call).
  executable('ionospotter-js8-replay', ['src/js8_replay_main.c'] + js8_sources,
    include_directories : [include_directories('src'), engine_inc],
    dependencies : engine_deps,
    link_with : engine_lib,
  )
endif

# [schedule]: windows parsed and written back, the sun against the almanac,
# midnight, polar day and night.
ionospotter_schedule_test = executable('ionospotter-schedule-test',
  ['src/schedule_test.c', 'src/headless/schedule.c', 'src/headless/rotation.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, m_dep],
)
test('schedule', ionospotter_schedule_test, timeout : 30)

# The clock's ppm against the RBN: the trimmed mean, a fake RBN telnet, the pairs.
ionospotter_ppm_rbn_test = executable('ionospotter-ppm-rbn-test',
  ['src/ppm_rbn_test.c', 'src/headless/ppm_rbn.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, gio_dep, m_dep],
)
test('ppm-rbn', ionospotter_ppm_rbn_test, timeout : 60)

# The connection's speed (M-Lab ndt7): the parts, and a whole test against a
# stand-in on 127.0.0.1 (no internet).
ionospotter_speedtest_test = executable('ionospotter-speedtest-test',
  ['src/speedtest_test.c', 'src/headless/speedtest.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, gio_dep, soup_dep, m_dep],
)
test('speedtest', ionospotter_speedtest_test, timeout : 60)

# [mqtt]: the packets, the topic filters, a payload as shown; the client
# against a stand-in broker on 127.0.0.1 (refusals, QoS 1, a packet too big,
# the keep-alive, a silent broker, DISCONNECT at the end).
ionospotter_mqtt_test = executable('ionospotter-mqtt-test',
  ['src/mqtt_test.c', 'src/headless/mqtt.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, gio_dep],
)
test('mqtt', ionospotter_mqtt_test, timeout : 60)

# GIO's classes made before any thread (gio_types.h): the classes are there,
# and fresh processes whose main thread makes a socket service while threads
# connect through a GSocketClient all end (GLib's type-system deadlock that
# hung a start after a page restart, 2026-12-23)
ionospotter_gio_types_test = executable('ionospotter-gio-types-test',
  ['src/gio_types_test.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, gio_dep],
)
test('gio-types', ionospotter_gio_types_test, timeout : 120)

# A gate's ports (tests/ports.sh's gate_ports, src/test_ports.h): below the
# ephemeral range, held, never the same for two gates at once, a busy port
# never handed out, given back when the gate ends, a C gate's and a shell
# gate's apart (2026-12-23: gates took RANDOM bases that clashed on CI)
ionospotter_test_ports_test = executable('ionospotter-test-ports-test',
  ['src/test_ports_test.c'],
  include_directories : include_directories('src'),
  dependencies : [glib_dep],
)
test('gate-ports', find_program('tests/gate-ports.sh'),
  args : [ionospotter_test_ports_test], timeout : 60)

# The igate ([aprsis], [sondehub]; igate.h): open-hf-2800 v0.7.1-beta.2's
# ohf-igate unit tests (every OHFD schema to APRS-IS, the TNC2 relay's
# refusals, Mic-E, calls APRS-IS drops, the SondeHub item), WIFILT's JS8
# @APRSIS frames, the client against a stand-in APRS-IS server and SondeHub.
ionospotter_igate_test = executable('ionospotter-igate-test',
  ['src/igate_test.c', 'src/headless/igate.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, gio_dep, soup_dep, m_dep],
)
test('igate', ionospotter_igate_test, timeout : 60)
# gate igate-hist: what the igate sent, kept by the UTC day (igate_hist.c) —
# over a restart, a torn line, two senders at once, a file not ours, one
# that cannot be read; the JSON the page reads.
test('igate-hist', executable('ionospotter-igate-hist-test',
    ['src/igate_hist_test.c', 'src/headless/igate_hist.c'],
    include_directories : [include_directories('src'), engine_inc],
    dependencies : [glib_dep],
  ), timeout : 30)
# gate js8-aprs: JS8's @APRSIS messages put together (js8_aprs.c) from the
# data frames' text (js8_unpack.c: Huffman, JSC with web/js8/js8-jsc.bin)
# against WIFILT's js8-protocol.js (tests/js8/aprs-vectors.txt, made by
# tests/js8/make-aprs-vectors.js), what it refuses, the igate's lines.
test('js8-aprs', executable('ionospotter-js8-aprs-test',
    ['src/js8_aprs_test.c', 'src/headless/js8_aprs.c', 'src/headless/js8_unpack.c', 'src/headless/igate.c'],
    include_directories : [include_directories('src'), engine_inc],
    dependencies : [glib_dep, gio_dep, soup_dep, m_dep],
  ),
  args : [files('tests/js8/aprs-vectors.txt'), files('web/js8/js8-jsc.bin')], timeout : 60)
# gate pano-ask: the question about the IonoSpotter Panorama (pano_ask.c) — asked
# once, "later" once more after 30 days, "no" for good, the file kept
test('pano-ask', executable('ionospotter-pano-ask-test',
    ['src/pano_ask_test.c', 'src/headless/pano_ask.c'],
    include_directories : [include_directories('src'), engine_inc],
    dependencies : [glib_dep],
  ), timeout : 30)
# gate inbox: the station's messages (inbox.c) — the calls watched, the store
# (once, a chat in one, kept across a restart, JSON, deleting) — and JS8's
# messages to it put together (js8_inbox.c) from WIFILT's own frames
# (tests/js8/inbox-vectors.txt, made by tests/js8/make-inbox-vectors.js).
test('inbox', executable('ionospotter-inbox-test',
    ['src/inbox_test.c', 'src/headless/inbox.c', 'src/headless/js8_inbox.c', 'src/headless/js8_unpack.c'],
    include_directories : [include_directories('src'), engine_inc],
    dependencies : [glib_dep, m_dep],
  ),
  args : [files('tests/js8/inbox-vectors.txt'), files('web/js8/js8-jsc.bin')], timeout : 60)

# The governor: adaptive RTTY's hourly test (and the thermal guard).
ionospotter_governor_test = executable('ionospotter-governor-test',
  ['src/governor_test.c', 'src/headless/governor.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('governor', ionospotter_governor_test, timeout : 30)

# [cpu]: the CPU's turbo and top frequency on a stand-in sysfs — read, set,
# clamped, refused without the right, the one-time root command.
ionospotter_cpu_ctl_test = executable('ionospotter-cpu-ctl-test',
  ['src/cpu_ctl_test.c', 'src/headless/cpu_ctl.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('cpu-ctl', ionospotter_cpu_ctl_test, timeout : 30)

# The visitors: the callsign check, the signed cookie, visits and what they
# watched, the refused sign-ins and their cap, the web's sign-in gate.
ionospotter_visitors_test = executable('ionospotter-visitors-test',
  ['src/visitors_test.c', 'src/headless/visitors.c', 'src/headless/web.c', 'src/headless/manager.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [soup_dep, crypto_dep, zlib_dep],
)
test('visitors', ionospotter_visitors_test, timeout : 60)

# [datalog]: what= parsed, the session, meta and spots files, the RBN reader
# against a fake feed on loopback.
ionospotter_datalog_test = executable('ionospotter-datalog-test',
  ['src/datalog_test.c', 'src/headless/datalog.c', 'src/headless/dlship.c', 'src/engine/devlog.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('datalog', ionospotter_datalog_test, timeout : 60)

# The cluster's workers' machines in the hub's history (whist.h): buckets,
# their aggregation, the quarter-hour ring, names refused, saved and loaded.
ionospotter_whist_test = executable('ionospotter-whist-test',
  ['src/whist_test.c', 'src/headless/whist.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('whist', ionospotter_whist_test, timeout : 30)

# A gate's temporary directory goes away with the gate, passed or failed
# (test_tmp.h — every C gate's g_dir_make_tmp goes through it).
ionospotter_test_tmp_test = executable('ionospotter-test-tmp-test',
  'src/test_tmp_test.c',
  dependencies : [glib_dep],
  install : false)
test('test-tmp', ionospotter_test_tmp_test, timeout : 30)

# How much disk IonoSpotter's data takes: each category once (a dir inside
# another's, two on one dir, a symlink out), the history kept and thinned,
# the buckets' last sample, no paths in the JSON.
ionospotter_diskuse_test = executable('ionospotter-diskuse-test',
  ['src/diskuse_test.c', 'src/headless/diskuse.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('diskuse', ionospotter_diskuse_test, timeout : 30)

# How much memory the process takes and what malloc does with it: chunks in
# use and resident, half freed = malloc's free (the holes a peak leaves), a
# thread's arena counted, a big chunk in mmap, the JSON one level, the
# thread's first reading at once.
ionospotter_memuse_test = executable('ionospotter-memuse-test',
  ['src/memuse_test.c', 'src/headless/memuse.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('memuse', ionospotter_memuse_test, timeout : 30)

# The page cache of what is only written ([datalog], [record]): sent out by
# one pass, let go by the next, the bytes as written; older files, a
# symlink's target left alone. Skips on a tmpfs.
ionospotter_cachedrop_test = executable('ionospotter-cachedrop-test',
  ['src/cachedrop_test.c', 'src/headless/cachedrop.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('cachedrop', ionospotter_cachedrop_test, timeout : 60)

# SkimSrv.ini under wine: found, the newest wins, only the band keys leave.
ionospotter_skimsrv_test = executable('ionospotter-skimsrv-test',
  ['src/skimsrv_test.c', 'src/headless/skimsrv.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('skimsrv', ionospotter_skimsrv_test, timeout : 30)

# The Red Pitaya over SSH against a fake board (a fake ssh, the real agent
# in --sim): the password once through the askpass and never in argv or a
# file, the key, the probe, install refused while another client streams,
# Pavel's start.sh kept and put back, the inputs live and kept, the status.
ionospotter_rp_manage_test = executable('ionospotter-rp-manage-test',
  ['src/rp_manage_test.c', 'src/headless/rp_manage.c', 'src/headless/rp_log.c', 'src/headless/rp_boards.c', 'src/headless/helper_run.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('rp-manage', ionospotter_rp_manage_test, args : [ionospotter_rp_host], timeout : 120)
# … what the start.sh it writes checks and does (run whole in a sandbox), whose
# start.sh is replaced, the agent brought up by itself after an upgrade
test('rp-manage-start', ionospotter_rp_manage_test, args : [ionospotter_rp_host, 'start'], timeout : 120)

# Golden gate: real-air IQ + decode-tap slices through the whole engine with
# no SKIM_* switches — every output byte-identical to tests/golden/
# expected.sha256. Inputs live outside git (tests/golden/README.md); without
# them the gate SKIPs.
test('golden', find_program('tests/golden/run.sh'),
  args : [ionospotter_replay, ionospotter_tap_replay],
  timeout : 1800,     # CW v4 on the generic encoder: ~10 min a slice
)

# A band's channels on several threads ([decode] engine_threads): a phased
# 384 kHz-wide band's work on 1 and on 4 threads gives the same bytes — CW
# v4, v3 and DeepRTTY over a recorded A+B pair (skips without it).
test('engine-threads', find_program('tests/engine-threads.sh'),
  args : [ionospotter_replay],
  timeout : 600,
)

# Auto threads follow the load (pipeline.c pf_adapt_tick): a live band
# pushed 60x faster than real time takes helpers, up to a quarter of the
# CPUs, and gives them back once light; an explicit count never moves; the
# process-wide budget of extras comes back whole (skips without the pair).
ionospotter_pipeline_adapt_test = executable('ionospotter-pipeline-adapt-test',
  ['src/pipeline_adapt_test.c'],
  include_directories : include_directories('src'),
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('engine-adapt', ionospotter_pipeline_adapt_test, timeout : 300)

# gh#15: offline gate — the MASTER.SCP updater against a mock HTTP server:
# the good path, every way a server or a download can be wrong (the old file
# and the loaded dictionary must survive each), the persisted rate limits,
# and the app handle (main loop never blocked, teardown never waits).
ionospotter_scp_test = executable('ionospotter-scp-test',
  ['src/scp_test.c', 'src/headless/scp_update.c'],      # MASTER.SCP updater
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [curl_dep],
  link_with : engine_lib,
)
test('scp-update', ionospotter_scp_test, timeout : 180)

# [update]: versions, the release JSON (a real API answer), a file:// mirror
# with a fake AppImage — the swap and .prev, every refusal (digest, none,
# size, the preflight's version and config), the install hour, a crash loop
# rolled back, the rollback asked for.
ionospotter_update_test = executable('ionospotter-update-test',
  ['src/update_test.c', 'src/headless/update.c', 'src/headless/minisign.c', 'src/minisign_testkit.c',
   'src/engine/handoff.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, gio_dep, curl_dep, crypto_dep],
)
test('update', ionospotter_update_test,
  args : [meson.current_source_dir() / 'tests' / 'update'], timeout : 120)

# A release's signature (minisign's format, Ed25519 + BLAKE2b): the right key
# takes it, another key, a changed file or comment, junk do not.
ionospotter_minisign_test = executable('ionospotter-minisign-test',
  ['src/minisign_test.c', 'src/headless/minisign.c', 'src/minisign_testkit.c'],
  include_directories : [include_directories('src')],
  dependencies : [glib_dep, crypto_dep],
)
test('minisign', ionospotter_minisign_test, timeout : 30)

# Multi-band skimmer without a GUI: one HPSDR P1 receiver (Red Pitaya) with
# up to 8 RX, one pipeline per band, one telnet feed, console + web status.
# The product layer (src/headless/): config, IQ sources, recording, switches.
headless_sources = files(
  'src/headless/config.c', 'src/headless/ohf_dials.c',          # headless.ini, parsed and checked
  'src/headless/schedule.c',        # [schedule]: UTC and sun windows
  'src/headless/rotation.c',        # [rotation]: sets of bands that take turns
  'src/headless/ppm_rbn.c',         # the clock's ppm measured against the RBN
  'src/headless/speedtest.c',       # the connection's speed: M-Lab ndt7
  'src/headless/mqtt.c',            # [mqtt]: a value from an MQTT broker in the page's top bar
  'src/headless/igate.c',           # [aprsis], [sondehub]: OHF / JS8 to APRS-IS and SondeHub
  'src/headless/igate_hist.c',      # … what it sent, by the day (Statistics)
  'src/headless/deepcw_model.c',    # the DeepCW model: check, fetch
  'src/headless/dxcc.c',            # a call's DXCC, from the map's data
  'src/headless/discovery.c',       # instances finding each other on the LAN
  'src/headless/governor.c',        # adaptive RTTY, the thermal guard
  'src/headless/hub.c',             # the hub: bands passed to workers on other PCs
  'src/headless/logring.c',         # the last log lines (/api/log)
  'src/headless/archive.c',         # [archive]: every spot, a gzip file a day
  'src/headless/spotdb.c',          # [db]: every spot kept in SQLite, searchable
  'src/headless/dbq.c',             # … asked through ionospotter-dbq (the page's search)
  'src/headless/spotpack.c',        # … its old days packed into blocks
  'src/headless/datalog.c',         # [datalog]: what the decoders saw and decided, for development
  'src/headless/dlship.c',          # … a worker's session to its hub (the cluster)
  'src/headless/whist.c',           # the cluster's workers' machines in the hub's history
  'src/headless/diskuse.c',         # how much disk its data takes (Statistics, LAN only)
  'src/headless/memuse.c',          # how much memory it takes, what malloc holds (status.json, LAN only)
  'src/headless/cachedrop.c',       # what it only writes, out of the page cache
  'src/headless/spotlog.c',         # the page's spots, kept across a restart
  'src/headless/peers.c',           # [peers]: other skimmers' feeds, aggregated
  'src/headless/record.c',          # [record]: a band's IQ to disk
  'src/headless/scp_update.c',      # MASTER.SCP updater
  'src/headless/service.c',         # --install-service: the systemd user unit
  'src/headless/cpu_ctl.c',         # [cpu]: the CPU's turbo and top frequency
  'src/headless/skimsrv.c',         # CW Skimmer Server's bands, from its SkimSrv.ini
  'src/headless/source.c',          # IQ sources: the interface
  'src/headless/source_hpsdr_p1.c', # … a Red Pitaya (HPSDR P1)
  'src/headless/source_hub.c',      # … a worker: the bands its hub passes on
  'src/headless/source_mock.c',     # … synthetic CW (the headless gate)
  'src/headless/ncdxf.c',           # the NCDXF beacons
  'src/headless/ncdxf_det.c',
  'src/headless/ncdxf_synth.c',     # … as the test signal has them
  'src/headless/timesig_synth.c',   # … and the time signals as they are sent
  'src/headless/stats.c',           # the 7-day per-minute history
  'src/headless/phase_hist.c',      # what phasing gave, kept (docs/PHASING.md)
  'src/headless/digi_hist.c',       # merged FT8/FT4 and JS8 counts, kept
  'src/headless/update.c',          # [update]: a newer release swapped in
  'src/headless/minisign.c',        # … only if signed with a key built in
  'src/headless/switches.c',        # the SKIM_* switches a start runs with
  'src/headless/visitors.c',        # the page's visitors: sign-in, their log
  'src/headless/manager.c',         # the manager's password, sessions
  'src/headless/waterfall.c',       # the page's waterfall (only while watched)
  'src/headless/fastrx.c',          # Fast RX: the board's low-latency receivers to the page
  'src/headless/p1share.c',         # [share]: this PC as a Red Pitaya, the IQ to other programs
  'src/headless/p1ddc.c',           # … its virtual DDC: a receiver anywhere in a band, any rate
  'src/headless/share_hist.c',      # … what it did by the minute (Statistics → Shared IQ)
  'src/headless/web.c',             # the web page (libsoup 3)
  'src/headless/tls_cert.c',        # … and its TLS certificate ([status] https_port)
  'src/headless/wspr.c',            # [wspr]: WSPR decoded beside, WSPRnet
  'src/headless/ft8.c',             # [ft8]: FT8/FT4 decoded beside, to the feed
  'src/headless/win_snr.c',         # a digital window on antenna B against A, without a decoder
  'src/headless/digi_rx.c',         # a dial's 12 kHz USB audio in UTC periods (FT8, JS8)
  'src/headless/js8.c',             # [js8]: JS8 decoded beside, to the feed
  'src/headless/jtty.c',            # JTTY (a band's `jtty`): WSJT-X's receiver beside, to the feed
  'src/headless/timesig.c',         # the long-wave time signals (a band's `time`): how far their seconds are apart
  'src/headless/timesig_dec.c',     # … one station's decoder
  'src/headless/ntpd.c',            # [ntp]: their averaged clock as an NTP server for the LAN
  'src/headless/ohf.c',             # OHF (a band's `ohf`): open-hf-2800's receiver beside, what was sent kept
  'src/headless/js8_unpack.c',      # what a JS8 frame says (callsigns, grid)
  'src/headless/js8_aprs.c',        # JS8's @APRSIS messages put together (the igate)
  'src/headless/js8_inbox.c',       # JS8's messages to the station put together (its inbox)
  'src/headless/inbox.c',           # [inbox]: JS8 / OHF messages to the station's own call
  'src/headless/helper_run.c',      # the decoder helpers run (ft8d, wsprd)
  'src/headless/voacap.c',          # [voacap]: the VOACAP prediction (the system's voacapl)
  'src/headless/prop.c',            # each band's conditions by its own history
  'src/headless/extcmp.c',          # the extractors against the RBN (a shadow runs)
  'src/headless/patt3ch.c',         # the RBN's call patterns for the Gated Rule
  'src/headless/pskreporter.c',     # [ft8] upload: to PSK Reporter (IPFIX/UDP)
  'src/headless/wsjtx_udp.c',       # FT8/FT4 to the RBN: WSJT-X's UDP to the Aggregator's FT# tab
  'src/headless/uplink.c',          # [server]: the spots to an IonoSpotter Server (docs/SERVER.md)
  'src/headless/uplink_proto.c',    # … the uplink's key and messages, both sides
  'src/headless/pano_ask.c',        # … may the page ask about it, and the manager's answer
  'src/headless/rp_manage.c',       # the Red Pitaya over SSH: key, install, inputs, status
  'src/headless/rp_log.c',          # … its agent's and its kernel's log, kept here
  'src/headless/rp_boards.c',       # the boards (rp/agent/boards.h) on the PC's side
)

# Data built in, not served (data/): NOAA's sunspot prediction for VOACAP.
data_res = gnome.compile_resources('ionospotter-data',
  'data/data.gresource.xml',
  source_dir : 'data',
  c_name : 'skim_data',
)

# The web page's static files (web/), built in.
web_res = gnome.compile_resources('ionospotter-web',
  'web/web.gresource.xml',
  source_dir : 'web',
  c_name : 'skim_web',
)
# The CW palette's CWformer (web/cwformer/, 50 MB): the page's prefix, a
# resource of its own — only the station's binary carries it, not every
# program that links the page's resource for the map's data.
cwformer_res = gnome.compile_resources('ionospotter-cwformer',
  'web/cwformer.gresource.xml',
  source_dir : 'web',
  c_name : 'skim_cwformer',
)

# A call's DXCC from the map's data (dxcc.c = SkMap.locate) and the bad
# calls of [filter] by prefix, call and country name.
ionospotter_dxcc_test = executable('ionospotter-dxcc-test',
  ['src/dxcc_test.c', 'src/headless/config.c', 'src/headless/ohf_dials.c', 'src/headless/schedule.c', 'src/headless/rotation.c', 'src/headless/dxcc.c', web_res],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('dxcc', ionospotter_dxcc_test, timeout : 30)

# [voacap]: the locator, the card, the parser on a real voacapl output, NOAA's
# SSN; with the system's voacapl the card's run and the whole thread (every
# DXCC, the kept prediction after a restart) — skipped, said so, without it.
ionospotter_voacap_test = executable('ionospotter-voacap-test',
  ['src/voacap_test.c', 'src/headless/voacap.c', 'src/headless/dxcc.c', 'src/headless/helper_run.c', web_res, data_res],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [curl_dep],
)
test('voacap', ionospotter_voacap_test, args : [files('tests/voacap/zd7-jo60wa-202612-ssn50.out')], timeout : 400)

# Each band's conditions (prop.h): the closes by the sun, good and poor days
# ranked, each mode normalised apart, a contest, a partial opening, a restart.
ionospotter_prop_test = executable('ionospotter-prop-test',
  ['src/prop_test.c', 'src/headless/prop.c', 'src/headless/schedule.c', 'src/headless/rotation.c', 'src/headless/dxcc.c', web_res],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('prop', ionospotter_prop_test, timeout : 60)

# The extractors against the RBN (extcmp.h): confirmed, bust, held,
# unconfirmed, an episode, the link's rule, the hour's rows, the file.
ionospotter_extcmp_test = executable('ionospotter-extcmp-test',
  ['src/extcmp_test.c', 'src/headless/extcmp.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
)
test('extcmp', ionospotter_extcmp_test, timeout : 60)

# The comparison after the fact, from [datalog] sessions (extcmp_retro_main.c):
# each session's words through the named extractors, then their spots and the
# session's RBN feed through one extcmp in replay.
ionospotter_extcmp_retro = executable('ionospotter-extcmp-retro',
  ['src/extcmp_retro_main.c', 'src/headless/extcmp.c', 'src/headless/config.c', 'src/headless/ohf_dials.c',
   'src/headless/schedule.c', 'src/headless/rotation.c', 'src/headless/dxcc.c', web_res],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
  link_with : engine_lib,
)

ionospotter = executable('ionospotter',
  ['src/headless_main.c', headless_sources, web_res, cwformer_res, data_res],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [curl_dep, soup_dep, crypto_dep, sqlite_dep, zlib_dep],
  link_with : engine_lib,
)

# OHF's helper (ohf.h): open-hf-2800's receiver (src/ohf, the C port) and its
# layer 2 on one dial's audio — one process a dial, kept running. zstd only
# where the system has it: upstream stations that both offer it use it on a
# link (a datagram never).
zstd_dep = dependency('libzstd', required : false)
ohfd_args = zstd_dep.found() ? ['-DHAVE_ZSTD'] : []
ionospotter_ohfd = executable('ionospotter-ohfd',
  ['src/ohfd_main.c', 'src/headless/ohf_l2.c'],
  include_directories : [include_directories('src')],
  c_args : ohfd_args,
  dependencies : [glib_dep, zlib_dep, zstd_dep, ohf_dep],
  install : true,
)
# gate ohf-l2: upstream's L2 vectors and the Open Spec's (spec/OHF-001), the monitor (a DGRAM's text, a file
# of someone else's link put together from zlib chunks out of order, a hole)
test('ohf-l2', executable('ionospotter-ohf-l2-test', ['src/headless/ohf_l2_test.c', 'src/headless/ohf_l2.c'],
  include_directories : [include_directories('src')], c_args : ohfd_args,
  dependencies : [glib_dep, zlib_dep, zstd_dep]))
# gate ohf-product: open-hf-2800's transmitter → a band's IQ → ohf.c → ionospotter-ohfd → spots
# (kind and size only) and the disk (the day's log, a link's file whole, the manager's download)
test('ohf-product', executable('ionospotter-ohf-product-test',
  ['src/ohf_product_test.c', 'src/headless/ohf.c', 'src/headless/ohf_dials.c', 'src/headless/digi_rx.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps + [ohf_dep, zlib_dep], link_with : engine_lib),
  args : [ionospotter_ohfd, meson.project_source_root() / 'web/app.js'], timeout : 180)
# gate ohf-js: the browser's receiver (WIFILT's JS, web/ohf/) on the C gate's stream — the same bursts
if node_prog.found()
  test('ohf-js', node_prog,
    args : [meson.project_source_root() / 'tests/ohf/ohf-js.js',
            ionospotter_ohf_test.full_path(),
            meson.project_source_root() / 'tests/ohf'],
    depends : ionospotter_ohf_test, timeout : 300)
  # gate ohfd-js: the browser's OHFD (web/ohf/ohf-deep.js, WIFILT's) against ionospotter-ohfd --deep
  # on the same audio — upstream's vectors, the reference air at 12 and 8 kHz, frame for frame
  test('ohfd-js', node_prog,
    args : [meson.project_source_root() / 'tests/ohf/ohfd-js.js',
            ionospotter_ohfd_test.full_path(), ionospotter_ohfd.full_path()],
    depends : [ionospotter_ohfd_test, ionospotter_ohfd], timeout : 600)
  # gate ohf-browser: the palette's HERE — the waterfall's 8 kHz µ-law (tuned 200 Hz under the dial)
  # and Fast RX's IQ through RxDsp.feed — read every burst the C receiver read, and OHFD's
  # worker every frame ionospotter-ohfd --deep read
  test('ohf-browser', node_prog,
    args : [meson.project_source_root() / 'tests/ohf-browser.js', ionospotter_ohf_test.full_path(),
            meson.project_source_root() / 'tests/ohf', meson.project_source_root() / 'web',
            ionospotter_ohfd_test.full_path(), ionospotter_ohfd.full_path()],
    depends : [ionospotter_ohf_test, ionospotter_ohfd_test, ionospotter_ohfd], timeout : 600)
endif

# The IonoSpotter Server (docs/SERVER.md): a program of its own, its own
# AppImage. It shares the uplink's messages, the release check's minisign
# and the call check with ionospotter.
server_sources = files(
  'src/server/clients.c',           # the stations: each call's key (TOFU), sessions
  'src/server/releases.c',          # is a version a signed release?
  'src/server/up_srv.c',            # /up: the stations' uplink
  'src/server/merge.c',             # the stations' spots as one stream
  'src/server/telnet.c',            # every station's spots on one telnet port
  'src/engine/handoff.c',           # … its sockets kept over an exec of ourselves
  'src/server/store.c',             # every spot kept (spots.db), when each decoded what
  'src/headless/dbq.c',             # … asked through ionospotter-server-q (the comparison)
  'src/headless/uplink_proto.c',
  'src/headless/minisign.c',
  'src/engine/callsign.c',
)
server_web_res = gnome.compile_resources('ionospotter-server-web',
  'web-server/server.gresource.xml',
  source_dir : 'web-server',
  c_name : 'skim_srv_web',
)
ionospotter_server = executable('ionospotter-server',
  ['src/server/server_main.c', server_sources, 'src/server/srv_web.c', 'src/server/relay.c',
   'src/server/admin.c', 'src/server/visits.c', 'src/headless/visitors.c', 'src/headless/manager.c',
   'src/headless/update.c', server_web_res],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, gio_dep, soup_dep, curl_dep, crypto_dep, m_dep, sqlite_dep],
)
# The comparison's helper: read-only, shut in, two verbs (INFO, COMPARE).
ionospotter_server_q = executable('ionospotter-server-q',
  ['src/server_q_main.c', 'src/headless/sandbox.c'],
  include_directories : [include_directories('src')],
  dependencies : [sqlite_dep, m_dep],
  c_args : ['-D_GNU_SOURCE'],
)

# server-mock's browser: the waterfall through the server, as a page opens it.
ionospotter_server_relay_probe = executable('ionospotter-server-relay-probe',
  ['src/server_relay_probe.c'],
  dependencies : [glib_dep, gio_dep, soup_dep],
)

# The uplink end to end in one process: a station's spots through the
# server, sent again after the server was away, every refusal (another
# key, a development build, no release, a signature for another name),
# the spot checks, the messages' reader on junk.
ionospotter_server_uplink_test = executable('ionospotter-server-uplink-test',
  ['src/server_uplink_test.c', server_sources, 'src/headless/uplink.c', 'src/minisign_testkit.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, gio_dep, soup_dep, curl_dep, crypto_dep, m_dep, sqlite_dep],
)
test('server-uplink', ionospotter_server_uplink_test, timeout : 120)

# The stations' spots as one stream: one row a station heard, its spotters.
ionospotter_server_merge_test = executable('ionospotter-server-merge-test',
  ['src/server_merge_test.c', 'src/server/merge.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, m_dep],
)
test('server-merge', ionospotter_server_merge_test, timeout : 30)

# The telnet port: every spot under its station, not-CQ never, the limits.
ionospotter_server_telnet_test = executable('ionospotter-server-telnet-test',
  ['src/server_telnet_test.c', 'src/server/telnet.c', 'src/engine/handoff.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, gio_dep, m_dep],
)
test('server-telnet', ionospotter_server_telnet_test, timeout : 60)

# The telnet ports through an exec of ourselves (handoff.h): the station's
# feed and the server's port keep their listeners and clients — logged in,
# no greeting, a client at the prompt still there — a port no longer made
# is closed, and a socket that came over still closes with a copy elsewhere.
ionospotter_handoff_test = executable('ionospotter-handoff-test',
  ['src/handoff_test.c', 'src/server/telnet.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : engine_deps,
  link_with : engine_lib,
)
test('telnet-handoff', ionospotter_handoff_test, timeout : 90)

# The comparison: the store writes, the sandboxed helper answers (a known
# case's counts), its walls hold.
ionospotter_server_compare_test = executable('ionospotter-server-compare-test',
  ['src/server_compare_test.c', 'src/server/store.c', 'src/headless/dbq.c'],
  include_directories : [include_directories('src'), engine_inc],
  dependencies : [glib_dep, gio_dep, m_dep, sqlite_dep],
)
test('server-compare', ionospotter_server_compare_test, args : [ionospotter_server_q], timeout : 60)

# Headless gate: the whole ionospotter on the mock source (no radio) —
# config, two bands, telnet spot, /status.json, SIGTERM, a refused config.
test('headless-mock', find_program('tests/headless-mock.sh'),
  args : [ionospotter], timeout : 300)   # FT8, JS8, v4 and the rest: over 120 s in the AppImage's container

# HTTPS gate: the page over TLS beside http ([status] https_port) — a
# self-signed certificate made once and kept, one's own PEM pair, off at 0.
test('https', find_program('tests/https.sh'), args : [ionospotter], timeout : 120)

# The uplink with both programs running: ionospotter on the mock source,
# its spots on a running ionospotter-server (minisign signs the version).
test('server-mock', find_program('tests/server-mock.sh'),
  args : [ionospotter, ionospotter_server, ionospotter_server_relay_probe], timeout : 200)
# The server restarts into another version (an update, a way back) with the
# command line it was started with: --config and --state are still there.
test('server-argv', find_program('tests/server-argv.sh'), args : [ionospotter_server], timeout : 60)

# Two-IP gate: ionospotter on both IPs of a board that runs the agent
# (ionospotter-rp-host --sim): B named by the agent, b_rate, in=2 through P1;
# a phased band (ip=ab): paired, aligned, Φ live, B lost and back.
test('rp-two-ip', find_program('tests/rp-two-ip.sh'),
  args : [ionospotter, ionospotter_rp_host, ionospotter_phase_bench], timeout : 180)
# The agent follows IonoSpotter's upgrade ([rp] auto_update): against rp-manage's
# fake board, its agent an older one — updated, the stream back by itself
test('rp-auto-update', find_program('tests/rp-auto-update.sh'),
  args : [ionospotter, ionospotter_rp_host, ionospotter_rp_manage_test], timeout : 150)
# The shared IQ end to end (docs/SHARE.md): the probe through A's share =
# A's recording byte for byte, IonoSpotter B on the share (host=auto never
# takes it), a raw program streams on over A's restart from the page.
test('p1-share-e2e', find_program('tests/p1-share.sh'),
  args : [ionospotter, ionospotter_rp_host, ionospotter_hpsdr_probe, ionospotter_p1share_test], timeout : 180)
# SKRS gate: [rp] stream=skrs on the skimmer's own bitstream (simulated):
# every band its own rate and input, a phased band from both inputs lined
# up by the hardware index, the slots' limit.
test('rp-skrs', find_program('tests/rp-skrs.sh'),
  args : [ionospotter, ionospotter_rp_host], timeout : 120)
# Rotation gate ([rotation], docs/ROTATION.md): more bands than receivers in
# sets that take turns — SKRS on 8 slots, Protocol 1 on both IPs, a hub and
# its worker, all over one full minute.
test('rotation', find_program('tests/rotation.sh'),
  args : [ionospotter, ionospotter_rp_host], timeout : 150)
# … with the agent on the skimmer's own bitstream (simulated: docs/FPGA.md)
test('rp-two-ip-skrf', find_program('tests/rp-two-ip.sh'),
  args : [ionospotter, ionospotter_rp_host, ionospotter_phase_bench], timeout : 180,
  env : ['RP_SIM=--sim-skrf'])
# Fast RX gate (docs/FASTRX.md): the fast variant of the bitstream (16 slots
# + 4 fast receivers, simulated) and a page on /ws/fastrx — a millisecond a
# packet, the carrier nulled, the station's gain, the fifth page refused,
# off on the board once given back, [fastrx] access. Needs node.
if node_prog.found()
  test('fastrx', find_program('tests/fastrx.sh'),
    args : [ionospotter, ionospotter_rp_host, node_prog], timeout : 120)
  # … and its sound in the browser (web/rx-dsp.js): the IIR channel filters
  # (CW 250 Hz ≤ 5 ms, SSB ≤ 2 ms, the other sideband 60 dB down), a
  # key-down heard within buffer + 6 ms, the jitter buffer under jitter
  test('rx-dsp', node_prog, args : [files('tests/rx-dsp.js'), files('web/rx-dsp.js')], timeout : 60)
  # The waterfall's listeners: eight at once (4 at most until 2026-12-09),
  # each its sound off the source's thread; with a costly listener the next
  # one only while the measured load leaves room, a retune never refused.
  test('wf-listen', find_program('tests/wf-listen.sh'), args : [ionospotter, node_prog], timeout : 90)
  # The IonoSpotter Server's page script over a stand-in DOM: the header (the
  # stations, telnet, OPs) drawn from its answers — 0.14.0–0.15.0 threw on
  # every refresh and the map and the cluster never came.
  test('server-page', node_prog, args : [files('tests/server-page.js'), files('web-server/server-app.js'), files('web/ladder.js'), files('web/dxc.js')], timeout : 30)
  # More stations than the maps have room for (web/map.js crowd, placeCounts;
  # the world of the Panorama lays its dots there too): a country's dots stay
  # in its room, each country heard has one, the rest are in its number.
  test('map-crowd', node_prog, args : [files('tests/map-crowd.js'), meson.current_source_dir() / 'web', files('tools/design/fakeserver.mjs')], timeout : 30)
  # The design's rules in the page's source (docs/DESIGN.md): every colour,
  # size, space, radius and shadow a token of web/tokens.css, every token and
  # icon asked for there, every character in the built-in font.
  test('design-lint', node_prog, args : [files('tools/design/lint.mjs')], timeout : 30)
endif

# Hub gate: a hub and a worker on this machine (mock source) — a band
# passed on, decoded there, spotted on the hub's feed; the peer duplicate;
# a reassignment the worker follows by itself.
test('hub-mock', find_program('tests/hub-mock.sh'),
  args : [ionospotter], timeout : 240)
# Hub phasing gate: a phased band (ip=ab, the mock's second antenna) passed
# to a worker — both antennas in one frame, phased there channel by channel,
# its spots at the hub with what phasing gave them (2026-12-17).
test('hub-phase', find_program('tests/hub-phase.sh'),
  args : [ionospotter], timeout : 240)

# Hub join gate: a spotter without a free board becomes the helper of a hub
# that offers bands (@auto) by itself, spots through it, and leaves it again
# when the hub goes.
test('hub-join', find_program('tests/hub-join.sh'),
  args : [ionospotter], timeout : 240)

# The known SKIM_* switches (src/headless/switches.c) = the ones the sources read.
test('switches', find_program('tests/switches.sh'),
  args : [ionospotter, meson.project_source_root()], timeout : 30)
