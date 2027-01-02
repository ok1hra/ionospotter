# Statistics: the history behind the page

What IonoSpotter keeps of its own past and how the Statistics tab gets it:
the history file (`src/headless/stats.c`) with its rings and every version
of it, the losses and what they are out of, the helper programs' CPU, the
Disk card (`diskuse.c`) and the Memory card (`memuse.c`). What the tab
shows a user is MANUAL.md "Statistics"; what of it a visitor from outside
gets is WEB-SECURITY.md "Who must sign in"; the *Passed on* card (what
went to APRS-IS, SondeHub and ohfd.org, by the day) is IGATE.md's "The
counts kept"; the NCDXF beacons, with a file of their own, are NCDXF.md's; the workers' lines in these
charts (whist.c, one chart a quantity) are HUB.md's "The cluster" (*Its
minute*); the Phasing card's own history is PHASING.md's.

## The rings

`stats.c` keeps three round-robin rings, as RRD does: a minute × 7 days
(10 080 slots), 15 minutes × 90 days (8 640), an hour × 2 years (17 520).
Every minute put lands in all three — its own slot in the first, merged
into the quarter-hour and the hour that hold it: counts summed, levels
averaged over the minutes that had a value, the losses' worst minute
(`lost`, `digi_drop`, `v4_late`; their `_mean` twins the mean of the
minutes), the hottest CPU and FPGA temperature and the ADC's highest
peak, the overflows and clipped windows summed, the last radio, the
cgroup's highest and the memory limit's last. NaN = no record (a mode not
decoded, a guard off), `null` in the JSON.

- **The file**: `$XDG_STATE_HOME/ionospotter/stats.bin`
  (`~/.local/state/…` by default) — a header, then the three rings,
  native byte order (it never leaves the machine), held in memory whole.
  Saving writes only the slots changed since the last save, in place
  (pwrite on the file kept open: a few kB every few minutes and at exit),
  so a restart — every settings change is one — keeps the graphs. The whole
  file is written, atomically, only when there is none, when it is of an
  older version, or when the config's bands differ from its columns. Bands
  are matched by name and re-ordered; a band added starts empty, a band
  dropped loses its history at the next save. A slot torn by a power cut
  costs that slot.
- **Its size** follows from the slot: 16 bands × 7 modes × 8 metrics + 36
  global series as floats, a merge count a value, the start — 4 672 B ×
  36 240 slots ≈ 169 MB (v15); v14 ≈ 168 MB, v13 ≈ 145 MB.
- **stats.json** (`skim_stats_json`, `web_stats` in headless_main.c):
  `hours` (1…17 520), `step` (minutes; 0 = at most ~720 buckets), `end`
  (unix s: a window in the past — the page's time bar) → the finest ring
  that covers the span, its step a whole number of that ring's slots. The
  same question within 20 s gets the same answer (one computation for many
  viewers). `web_stats` then appends, on the same buckets, the disk and
  the shared IQ's history (the LAN and the manager only) and the workers'
  machines (everyone); `stats_public` nulls `rp_load` and every `mem_*`
  series for a visitor from outside. The page's own reading: MANUAL.md.
- What a minute holds, a band × mode (CW 0, RTTY 1, FT8 + FT4 2, JS8 3,
  WSPR 4, JTTY 5, OHF 6): spots, stations (or senders, calls) that
  appeared, active decoders (FT8/JS8: senders heard in the minute; WSPR,
  JTTY: calls decoded; OHF: calls whose burst header was read, `ohf_heard`),
  calls the fold held, `gate_below` (the learned gate's count until
  2026-12-24, null since — the slot kept, the file stays v15), the median SNR, the thermal guard's share of the minute (`thermal`), the
  CW v4 guard's (`load_shed`). The digital modes reach it through
  `digi_min_add` (from wspr_spot, jtty_spot, ohf_heard …). The global
  series: stats.c's head lists them all.

## The file's versions

`VERSION` in stats.c. Each version reads every older one: versions 1 and 2
(the minutes only) are merged into the coarser rings; 3–14 are read slot by
slot with the new series empty, and the old file is kept beside it as
`stats.bin.vN` (`keep_old`, never overwritten), so an older build that
reads only that version finds its history instead of starting afresh. A
new series is a new version and a carry-over in `load()`.

| v | what it added |
|---|---|
| 1, 2 | a minute × 7 days; 2: the CPU split (CW, RTTY) |
| 3 | the 15-minute and hour rings |
| 4 | the CPU temperature (a bucket's hottest minute) |
| 5 | the thermal guard's pauses a band (`thermal`: the share of the bucket off — red in "active decoders") |
| 6 | FT8 (FT8 and FT4 one mode), the helper programs' CPU (`cpu_helpers`) |
| 7 | JS8 (every submode) |
| 8 | 16 bands (a Red Pitaya's two IPs; 8 before), the Red Pitaya's series: FPGA °C, its load, Mb/s on each IP (every client's) |
| 9 | its FIFO overflows, each input's ADC peak and its clipped 5.3-ms windows (the agent's `clip_n1/2`; on IonoSpotter's bitstream) |
| 10 | what the decoders let go (2026-11-28, Dan: "jak poznám, že některý dekodér zahazuje"): `digi_drop` (% of the FT8/JS8/WSPR front ends' IQ dropped, the worst minute), `pipe_drop` (CW/RTTY blocks), `ft8_skip`, `js8_skip` (cycles, periods), `v4_late` (% of CW v4's windows late, the worst) |
| 11 | the CW v4 guard's pauses a band (`load_shed`: amber over the CW strip — the thermal guard's stay red; 2026-12-02), the Red Pitaya's restarts (`rp_boot`: its uptime fell, or both IPs silent ≥ 90 s) |
| 12 | what the losses are out of (2026-12-05, Dan: "samotne cislo nevypovida o tom zda jde o polovinu nebo promile"): `pipe_blocks`, `ft8_cycles`, `js8_periods`, `rp_pkts` |
| 13 | WSPR and JTTY as modes 4 and 5 (2026-12-09): spots, calls decoded, median SNR |
| 14 | OHF as mode 6 (2026-12-11, Dan: "přidej k nějaké řídké statistice, třeba jtty"): its spots, the calls whose burst header was read |
| 15 | the memory (2026-12-19, Dan: "karta Paměť"): `mem_anon`, `mem_swap`, `mem_used`, `mem_free`, `mem_huge`, `mem_helpers` (MiB, a bucket's mean — they stack), `mem_cgroup` (the highest), `mem_limit` (the last) |

Gate `stats` (buckets, a reopen with the bands re-ordered, a foreign file,
older versions carried over).

## The spots charts

Three double charts (`Charts.mirror` in charts.js, two halves from one
zero): CW up and RTTY down; FT8 + FT4 up and JS8 down, on a scale of their
own (far more spots than CW); WSPR up and JTTY down, with OHF (v14) — the
sparse modes, a few spots an hour. Since 2026-12-13 (Dan: "jtty ma zustat
jak je, ale ohf a byt zespoda nahoru") OHF grows up from the bottom edge
(`bottom: true` on its half) and shares the lower half with JTTY hanging
from the zero, the two on one scale that never lets them meet; every
half's mode name stands at both the left and the right edge. A log scale
and the smoothing are the viewer's (localStorage `ionospotter-spots-y`,
`ionospotter-spots-smooth`); the smoothing is a Gaussian of σ = 1 bucket —
σ = 1/100 of the range flattened the peaks (Dan, 2026-11-30).

## The summary and the losses

- Statistics' head is a summary (`renderStatsSummary`): a row a mode (now,
  spots, calls), Station, Losses. "What the decoders let go" is a chart
  only while the range has any (`renderLoss`).
- **The Losses table** (`lossCell`): a percentage is of its column's whole
  time — the `_mean` twins (an older build's history: the worst minute);
  a count is written "12 / 346k" against its total (v12) only where every
  bucket of the column has that total — history before v12 has none, so
  it stays a bare count; the Red Pitaya's overflows stand beside the
  packets its agent sent. The worst minute and the busiest bucket are in
  each value's tip. A helper PC's part: HUB.md "The cluster" (*Its
  minute*).
- The losses, the CPU load and their totals go to everyone (Dan,
  2026-12-07 the CPU chart, 2026-12-09 the losses; WEB-SECURITY.md).

## The helpers' CPU

`cpu_helpers` (v6) and status.json `cpu_helpers_pct` (the last half
minute) are the helper programs' CPU, outside the process's own:
`helper_ticks` in headless_main.c = the children waited for + every child
still running, read from `/proc/self/task/*/children` (`live_helper_ticks`,
since v0.11.2) — so a helper that never ends (ionospotter-jttyd, a JS8 or
OHF helper kept running) counts. The header's CPU is the process + these,
a share of the machine (WEB.md "The top bar"). Why: Dan, 2026-12-05 —
"CPU 16 %, 87 °C" was the process alone, its helpers another 8 cores.

## The loading bar

Statistics shows a loading bar while stats.json comes (`stLoad`, `stGet`
in app.js): the bytes read of the length the server sent as `X-Sk-Length`
(the unpacked length, beside gzip), a sweep where it is not known. Since
2026-12-07 it is a palette floating under the top bar, so the page does not
jump.

What the time goes to (24 h of the live station, 2026-12-29): the answer 20 ms,
88 kB packed (1.4 MB unpacked), the browser 0.5 s for 42 000 elements, over
half of them the bands' heat map (a cell a bucket, band and mode). From 0.20.0
to 0.20.4 it took 3.2 s, and the page stood still so long at each refresh (30 s
apart): one style rule, `legend ~ *` (DESIGN.md, lint). A colour a chart needs
comes from `SkTheme.c`, which keeps it: `getComputedStyle` between two elements
put in styles all of them again.

## The Disk card

`src/headless/diskuse.c` (2026-12-09, Dan: "graf zaplnění disku daty z
ionospotteru (metadata, spoty, iq nahrávky...) který bude vidět jen
lokálně"; gate `diskuse`).

- Every 10 min, on its own thread, a walk of the directories (lstat,
  `st_blocks` — what the files take on the disk, not their length;
  symlinks not followed), into categories: `db` (the spot database's dir
  but analysis.db), `analysis`, `archive` ([archive]), `record`
  ([record]), `datalog` ([datalog]), `stats` (stats.bin*, phase-*.bin,
  digi-*.bin, prop-*.tsv, disk-hist.tsv, igate-hist.tsv,
  igate-packets.tsv), `ohf` (what OHF kept), `other`
  (the rest of the state dir). A directory inside another category's
  counts only in its own; two categories on one directory count once.
  Free and total are the state dir's file system (free = `f_bavail`, so
  the grey "rest used" holds ext4's root reserve).
- **[record] and [archive] are walked switched off too** (2026-12-17,
  Dan: hra3's 100 GB of recordings stood in the grey while [record] was
  off): config.c always fills `rec_dir` (default `/var/tmp/ionospotter-iq`)
  and `archive_where` (default `~/ionospotter-spots`), switched on or not.
- `<state>/ionospotter/disk-hist.tsv` keeps every sample 14 days, then one
  an hour, 2 years; `ohf` is the last column, so a file with 7 categories
  still reads.
- stats.json `disk` (`skim_hd_disk_json`: each category's bytes, free and
  total, a bucket's last sample; `now` the newest with each directory's
  file system once) — appended in `web_stats` after the public cut, for
  the LAN and the manager only; categories, never paths.
- **Whole disk is the default view** (2026-12-10, Dan: "proč graf
  obsazení disku vypadá jako by bylo zaplněno 90 %" — 91 GB of a 975-GB
  disk had been drawn to its own highest, the free space on its own
  scale): one scale, % of the disk (`Charts.area` `opts.yMax`), ours + the
  rest used (grey) + free (faint). **Data alone** is the old two scales.
  localStorage `skdisk`; the whole disk only where every directory lies
  on one disk.

## The Memory card

`src/headless/memuse.c` (2026-12-19, Dan: "připrav mallinfo2 do
status.json", then "karta Paměť"; gate `memuse`). Why: hra3's process grew
from 0.9 GB (12-03) to 5.4 GB (12-17), in steps with the load (the sunrise
interferer: +0.8 GB in a minute) that never came back, with THP `always`
there (5.25 of 7 GB anon in huge pages, 12-19) — and nobody could tell the
decoders' data from what malloc keeps after a peak.

- **A reading a minute on its own thread** (`skim-mem`,
  `skim_hd_mem_new(60)`): mallinfo2 with every arena summed (`in_use` =
  uordblks + hblkhd, `free` = fordblks — what malloc keeps for nobody,
  `arena`, `free_chunks`, `top_free`, `mmap`, `mmap_n`), /proc/self/status
  (`rss_anon`, `rss_file`, `swap`), smaps_rollup (`anon_huge`), what each
  read took (`malloc_ms`, `smaps_ms`), the helper programs (`helpers`,
  `helpers_n`: RssAnon + VmSwap of its children and theirs, depth ≤ 4) and
  its cgroup v2 (`cgroup` = memory.current, the page cache too; `limit` =
  memory.high, else memory.max; null for none). Field by field: memuse.h.
  **Never on the main loop or a request**: mallinfo2 walks every arena's
  free lists under its lock, smaps_rollup the page tables. Without glibc ≥
  2.33 the malloc numbers are null. `SKIM_MEMUSE_CGROUP` = the gate's
  stand-in directory.
- status.json `memory` for the LAN and the manager. **It stays one level,
  no object inside**: `status_public`'s rule `"(v4|memory)":{[^{}]*}` cuts
  it whole for a visitor from outside, and an object inside would break
  that cut.
- **Statistics → Memory** (stats v15; `renderMem` in app.js): the card
  stacks malloc's in use, malloc's free, the rest of the process (outside
  malloc) and the helpers. malloc's parts are cut to the process's
  resident + swap — malloc counts pages handed out but never written (a
  calloc'd ring not yet filled). Swap is a dashed line on the same scale
  (on the right until 2026-12-22); the limit dashed across (`Charts.area`
  `opts.mark`; `opts.tipRows` for huge pages, the cgroup, the limit;
  `opts.more` for the lines). hra3 2026-12-17: a 3-GB MemoryHigh under a
  6.5-GB process swapped and dropped 48 k blocks — why the limit is drawn.
  A worker's total is a line beside it (HUB.md "The cluster"). From
  outside the series
  are null and the card stays hidden.

### Memory given back

2026-12-25, Dan: "co dělat s nárůstem RAM? restartovat, když se přiblíží
limitu?" — then "připrav malloc_trim a zahazování cache". What hra3 showed
(19–25 December, 11 runs, the longest 30 h): malloc's in use went from 2.8
to 3.7–3.9 GB over the first day and stayed; malloc's free crept on, 0.3 to
1.0–1.7 GB; the process and its helpers took 6.3 GB at most. The cgroup
stood at its 10-GB limit all the same, 5.4 GB of it page cache — so a
restart "near the limit" would be set off by the cache. No leak seen, and a
slow one not excluded: no run was longer.

- **malloc's free** (`src/headless/memuse.c`, `skim_hd_mem_trim`):
  `malloc_trim(0)` on the memory's thread after a reading, when free is ≥ 256
  MiB (`SKIM_MEM_TRIM`, 0 = never), the process grew by half of that since
  the last one, 10 min passed and `mem_calm_tick` says calm: no decoder has
  over 0.25 s of IQ waiting and nobody listens on Fast RX. status.json
  `memory`: `trims`, `trim_t`, `trim_ms`, `trim_bytes`; a log line each.
  `free` does not fall by it (the chunks stay malloc's) — the process does,
  and the card cuts free to what is resident.
- **What it costs**: an arena is locked while its pages go. 1 GB of 16-kB
  blocks in one arena, 1 in 20 still held: 45–50 ms (11–20 ms in huge
  pages), 2 GB 102 ms (28), and a thread allocating from it waits as long —
  the receiver's thread, with 32 MB of UDP buffer (over a second at 11 200
  packets/s), loses nothing. A replay of the sunrise interferer
  (2026-12-18 07:14:40Z, 5 min of 10 m and 15 m, CW v4, both antennas) gave
  the same decodes with three trims as without.
- **In huge pages the cgroup does not fall at once**: the process's RSS
  does (1025 → 65 MiB), memory.current not (1028 → 997) — the kernel splits
  a partly emptied huge page only under pressure. There it counts: 600 MiB
  reclaimed from such a process put 619 MiB into swap without the trim, 64
  after it.
- **The page cache** (`src/headless/cachedrop.c`, thread `skim-cache`,
  every 10 s; `SKIM_CACHE_DROP=0` = off): what the running [datalog]
  session, the workers' sessions and [record] grew by is sent to the disk,
  and let out of the cache a pass later. No writer knows of it; a dirty page
  stays; older files and symlinks are left alone. `memory.cache_dropped`
  counts it. stats.bin, `phase-<band>.bin` and `digi-<band>.bin` (over 1 GB,
  read whole into memory at the start) leave the cache right after. The
  spot databases keep theirs: they are read.
- **On an overlay** (a container without a volume; measured 2026-12-26,
  kernel 6.12) `sync_file_range` returns 0 and sends nothing — it looks at
  the overlay's own, empty mapping — so the pages stayed dirty, and in the
  cache, while they were counted as let go. `POSIX_FADV_DONTNEED` reaches
  the file below and starts its write-out: a pass calls both. `podman run
  --rm` mounts the overlay `volatile`, where `syncfs` and `fsync` write
  nothing either, only `sync()`: the gate failed so in the AppImage's
  container (v0.19.2 has no AppImage by it).
- **Not the decoders' growth**: the same replay holds 207 MB on 10 m with 5
  MB free, through the interferer. Where the live process's free comes from
  is not known.
- Gates `memuse` (when a trim is due, the holes' pages gone, the live chunks
  as they were), `cachedrop` (skips on a tmpfs;
  on an overlay it waits by `sync()`).
