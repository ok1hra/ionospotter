# The engine at run time — a band's threads

How a band's pipeline (`src/engine/pipeline.c`) runs in the live product:
the queue between the IQ source and the band, the engine thread, the helper
threads a wide band's channels are shared out to (`[decode]
engine_threads`), how automatic threads follow the load, and the one lock
every FFTW plan goes through. The rule over all of it: **the threads never
change a byte of the output** — a band decodes on 1, 4 or a changing number
of threads exactly as on one.

## The queue and the engine thread

Each band × mode (CW, and RTTY beside it on the same IQ) is one pipeline
with its own engine thread, `skim-engine`. The source's thread (`skim-tci`,
`skim-hpsdr`, SKRS's `rp-stream` threads — HPSDR-P1.md, REDPITAYA.md)
hands a block to `skim_pipeline_push` / `_push2` (from `rx_iq2_cb` in
headless_main.c), which copies it into the band's queue (`iq2_cb`) and
returns: the source never waits for a decoder. A block is dropped only
once the queue holds at least 64 blocks **and** 3 s of IQ (`QUEUE_MAX`,
`QUEUE_S` — 64 blocks of 2048 frames alone were 0.34 s at 384 kHz, and a
short stall of the engine thread dropped IQ on fast bands while it ran at
40 %: hra3, 2026-12-04, 10 m 116 k blocks). Overload drops, never stalls;
the drops are counted (`skim_pipeline_dropped_blocks` → Statistics'
`pipe_drop`). The station's PTT is taken as the block is queued
(`IqBlock.tx`), not when the engine thread gets to it.

The engine thread pops a block, runs it (`process_block`: the channelizer
of A, and of B on a phased band, then every channel — `chan_pass` — then
the decodes dispatched in channel order), and between blocks prunes the
station table and ticks the extractor. The neural decoders' inference (CW
v4, DeepRTTY) does not run on it: their windows go to one shared pool for
the process (`src/engine/nn_pool.c`, `[decode] v4_workers`, 0 = half the
CPUs; DEEPCW-V4.md, DEEPRTTY.md).

## A band's threads (`[decode] engine_threads`)

2026-12-05, Dan: "nepotřebovali by také více vláken?" One engine thread a
band × mode was the ceiling of a wide band: hra3, 2026-12-05 06:56Z, 10 m
opening at sunrise (384 kHz, phased, 3072 channels) dropped 21 k blocks,
15 m 3 k, while the machine stood three quarters idle.

Now a block's work runs on the engine thread and its helpers
(`skim-engine-h`; `pf_for` in pipeline.c, `SkimPipelineConfig.threads`):

- **A round** is a set of tasks taken from one counter by the engine thread
  and the helpers in use: first A's and B's channelizer side by side
  (`bank_push_task`, two tasks), then the channels in chunks of 32
  (`PF_CHUNK`, `chan_chunk_task` → `chan_pass`). Each chunk collects its
  decodes in its own array (`chits`); the arrays are joined in chunk order,
  which is the single thread's channel order — **byte for byte the single
  thread's output** (gate `engine-threads`). Which thread runs a chunk never
  matters, so the count may change between any two blocks.
- Each channel's combiner, meters and decoder are its own, and the
  channelizer's ring is read a channel at a time. What a backend shares
  between channels is the backend's to guard, as it already was between
  bands. **DeepCW v1** (its band floor, `g_band_floor`, a global in
  decode_deepcw.c) **and the tone splitter** (`SKIM_TONE_SPLIT`) always run
  on one thread (`pf_wanted`).
- **Every helper acknowledges every round** (`pf_acked`): the next round
  cannot start while a helper is still in this one. A helper that woke late
  once read one round's task count against the next round's counter, ran a
  task the next round did not have and left its count wrong — a replay on 3
  threads, three replays at once, hung (2026-12-05).
- A round takes only the helpers in use, and no more than its tasks − 1
  (the A/B channelizer round wakes one helper; a band of one task runs
  inline). The others sleep on `pf_park` and are never woken by a round.
- **CPU**: `skim_pipeline_cpu_ns` is the engine thread's and its helpers'
  time (live mode; the shared inference pool is not in it) → status.json
  `cpu_cw_pct` / `cpu_rtty_pct`, Statistics' `cpu_cw` / `cpu_rtty`. The
  threads in use now: status.json bands `threads` (`skim_pipeline_threads`;
  1 = the engine thread alone, 0 before the first block), "×N" beside the
  decoders in the Status table.
- Settings → Decoders → *Threads per band* (advanced). `SKIM_ENGINE_THREADS`
  overrides the config with a fixed count (0 = automatic).
- Measured: a phased 20 m replay, CW v4 async, 6.8 s on 1 thread, 3.6 s on
  4; the whole golden gate ran identical on 4.

### Automatic: by the band's width, then by its load

`engine_threads = 0` (the default) and no `SKIM_ENGINE_THREADS`:

- **The base** (`skim_pipeline_auto_threads`): one thread a 1536 channels,
  a phased band's counted twice — 1 up to 192 kHz, 2 at 384 kHz, 4 at
  384 kHz phased — at most a quarter of the CPUs.
- **It follows the load** (`pf_adapt_tick`, after every block on the engine
  thread; 2026-12-06, Dan): a broadband interferer that comes on at sunrise
  and goes at sunset (hra3 2026-12-05 and -06, coherent on both antennas,
  every band — almost surely a PV inverter; 10 m: 750 → 2570 of 3072
  channels with energy) doubled 10 m's and 15 m's work for three minutes;
  the base of 4 and 2 threads dropped 11–24 k blocks, then ran +300 % CPU
  all day. So while ≥ 0.5 s of IQ waits in the queue, the band takes one
  more helper, at most one a second (`PF_UP_QUEUE_S`, `PF_UP_EVERY_US`), up
  to the larger of its base and a quarter of the CPUs. **Never on the busy
  share alone**: a band held up by its serial part would take helpers that
  do not help, and keep them.
- **It gives one back** once the band, one helper fewer, would stay under
  60 % busy (busy × n/(n − 1) < 0.6, `PF_DOWN_BUSY`) with under 0.25 s
  queued, for 60 s (`PF_DOWN_HOLD_US`) — never below the base. The log says
  each step ("pipeline … CW: 4 → 5 threads (0.7 s of IQ waiting)").
- **All bands' extras together** (helpers beyond each band's base) stay
  within a quarter of the CPUs (`pf_extra_take` / `_give`, one counter for
  the process), so a contest with every band busy cannot pile the engines
  over the IQ's own threads.
- **A number is fixed**: `engine_threads = N` (or `SKIM_ENGINE_THREADS=N`)
  never moves.

### Rejected

- **A fixed 8 for every band**: no faster than 4 on a 96 kHz phased pair,
  +10–25 % CPU, and every round waits for all its helpers.
- **Growing on the thread's busy share** (above): a serial-bound band hoards
  helpers.

## What a block costs (2026-12-24)

Dan: the live configuration took hra3 to its limits, the function must not
suffer. Everything below gives **the same bits as before it**; what a change
must keep:

- **`simd.h`: a lane is a column.** The hot loops run over 8 or 16 channels,
  bins or outputs side by side, never along one sum: every value is summed
  in the order the plain loop had. `SKIM_CLONES` compiles a function for
  AVX-512, AVX2 and the baseline, the loader picks one. The whole project is
  built with `-ffp-contract=off` — the clones bring FMA, and a fused product
  rounds differently.
- **The channelizer** keeps its history newest first in one ring and folds
  it on vectors; its output is a ring of rows, a row a hop with all channels
  in it (`skim_channelizer_read_rows`). A reader that falls behind loses
  rows, counted a channel.
- **The meters** (`snr_meter`, `phase_meter`) take a chunk's channels eight
  at a time, `…_push_row`. The medians are selected, not sorted
  (`select.h`, `kth_power`): the same element.
- **CW v4's frames**: one table of the DFT for all channels, the bins side
  by side. **DeepRTTY's** 13 bins and the pair scan's periodogram likewise.
- **`decim.c`** is WDSP's `xresample` for a whole ratio, several outputs at
  once (gate `digi-rx`: 0 values off): the digital modes' and WSPR's front
  ends, the waterfall's listeners. `vendor/wdsp` stays as it is and still
  serves the other ratios.

Measured on hra3 beside the live service (±15 %), recorded 10 m, 384 kHz,
phased, one thread, a quiet band:

| | before | after |
|---|---|---|
| CW v4, of a core | 0.51 | 0.17 |
| DeepRTTY, of a core | 0.23–0.25 | 0.11 |
| a digital dial's front end | 0.83 % | 0.18 % |
| WSPR's front end | 0.63 % | 0.19 % |
| the band's own IQ combined | 0.78 % | 0.49 % |

Under the daytime interferer (10 m, 30 s of it) CW takes 49 s of CPU for 83,
DeepRTTY 44 for 73: there the networks are over half of it, and they run at
the CPU's peak (DEEPRTTY.md).

Tried and left: the queue's blocks of 8192 frames (10–20 % on the old code,
but the meters' and trackers' steps move, so not the same output); the FT8
and JTTY decoders built for x86-64-v3 and -v4 (the same messages, 3–7 % —
not worth a second build of each); OHF's receiver and OHFD (flat, nothing
over 14 % — OHF.md).

## The FFTW planner

FFTW's planner is not thread-safe: `fftw(f)_plan_*` and
`fftw(f)_destroy_plan` share global planner state; only `fftw(f)_execute`
on distinct plans may run at once. Six pipelines building their channel
banks on six engine threads at their first block crashed inside fftwf's
planner (2026-09-29, HPSDR-P1.md "Multi-band"). **Every plan create and
destroy in the process takes `skim_fftw_lock()`**
(`src/engine/fftw_lock.c`): the channelizer, the RTTY decoder and its pair
scan, the tone splitter, the band combiner, the waterfall, the digital
modes' front end (`digi_rx.c`) and the shared IQ's virtual DDC (`p1ddc.c`).
A new FFTW user takes it too. A thread that must not wait (the shared IQ's
sender) makes its plans before it runs, never in it (SHARE.md "The virtual
DDC"). `src/ohf` has its own lock (`ohf_fftw.h`): it runs in the
`ionospotter-ohfd` helper, its own process.

## Gates

- `engine-threads` (`tests/engine-threads.sh`; skips without the recorded
  phased 20 m pair in `/var/tmp/skimmer-iq/phase-p0`): CW v4 and v3 phased
  (A + B, the combiner per channel) and DeepRTTY on 1, 3 and 4 threads, and
  with the threads changing every 7 blocks, 1 … 4 and back
  (`SKIM_ENGINE_THREADS_WALK`) — the same bytes every time.
- `engine-adapt` (`src/pipeline_adapt_test.c`; skips without the pair): a
  live band pushed 60× faster than real time takes helpers up to the cap,
  gives them back to the base once light (`SKIM_ENGINE_ADAPT_HOLD_S`
  shortens the minute), an explicit count never moves, and the process's
  budget of extras comes back whole.
- `channelizer`: 200 banks built on 8 threads (without the FFTW lock it
  segfaults).
- `golden` (tests/golden/README.md) must stay byte-identical across any
  change here.
