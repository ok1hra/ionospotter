# IonoSpotter — project context

Instructions and context for Claude Code working in this repo. (Richard's global
`~/.claude/CLAUDE.md` rules also apply — consent before major/irreversible
changes, work in Czech with Richard, etc.)

## What this is

**This is Dan OK1HRA's fork** (ok1hra/ionospotter) of Richard OK1BR's
GTK4 skimmer. The fork has **dropped the GUI** (2026-10-22): it is
`ionospotter`, a multi-band skimmer without a GUI — a Red Pitaya (HPSDR
Protocol 1) streams up to 8 receivers, one pipeline per band decodes CW (v2,
or DeepCW) and feeds one telnet cluster feed; status on the console and a web
page. The plan for turning it into the product (web settings and statistics,
RTTY beside CW, AppImage, systemd service) is
`~/.claude/plans/headless-product.md` on hra2. The engine is still Richard's
and still has its TCI client.

**The name is IonoSpotter since v0.10.0** (2026-12, Dan; was "Skimmer for
Linux" / `skimmer-headless`, repo ok1hra/skimmer-for-linux): "Skimmer" left
the product's name out of respect for CW Skimmer (VE3NEA). Every binary,
path, unit, file on the Red Pitaya (agent `ionospotter-rp`, bitstream file
`ionospotter_rp_122_88.bit` — the same bytes) and UI text was renamed; no
compatibility with 0.9.x (a 0.9.x does not update itself to it — reinstall).
The word stays where it is not ours or not this program: RBN's
`SKIMMER/SETT`, CW Skimmer / SkimSrv / `[Skimmer]`, the Aggregator's "Skimmer
IP/Port/Call", the tap files' `# skimmer tap` header, Richard's upstream
(OK1BR/skimmer-for-linux, `src/engine/` headers), released release notes,
`skimmer-compare/`, C macros (`SKIMMER_VERSION`), `/var/tmp/skimmer-iq`
fixtures, and comments/docs about RBN skimmers in general. A new UI text says
IonoSpotter (the program) or spotter (a kind of program), never skimmer.

## Ground rules

- **Language: C** (GLib only — no GUI since 2026-10-22), built with **meson**. All of OK1BR's Linux apps are C so DSP/render code is shared
  across projects. Do not introduce Rust/Go/Python as a primary language.
- **Don't reimplement DSP — reuse WDSP** (in-tree `vendor/wdsp`, same policy as
  `sdr-for-linux`: a copy, not a submodule; `VENDOR.md` records upstream +
  pinned commit). Use its FFT + `create_resample`.
- **Engine is headless and GLib-only** (`src/engine/`), so every milestone has an
  offline gate binary. The product layer is `src/headless/` +
  `src/headless_main.c`.
- **The golden gate** (`meson test golden`, `tests/golden/`) replays recorded
  real air (CW, and RTTY from the JARTS contest) through the whole engine with
  no `SKIM_*` switches (but each job's engine and the encoders' generic
  path, `tests/golden/README.md`). A refactor must
  leave it byte-identical; a deliberate behaviour change regenerates the
  reference (`--update`) in its own commit and says why.
- **The channelizer is complex/phase-preserving and mode-agnostic** from the
  start (RTTY/PSK need phase). Decode backends implement the `decode.h` interface.
- **Read-only to the radio — except an explicit user tune.** The skimmer
  consumes IQ and sends spots; it never keys and never changes radio state on
  its own. The single deliberate write is `vfo:0,0,<hz>` when the USER
  activates a station row (added 2026-07-15 at Richard's request).
  The HPSDR P1 source (Red Pitaya, `docs/HPSDR-P1.md`) is not the operator's
  radio but the skimmer's own receiver: it sets that receiver's DDC centre,
  rate and RX count, never keys, and never touches a receiver another
  client is streaming from unless the user presses "Take over". The one
  stream it stops by itself is its own orphan — still coming to the port of
  a run of ours that died, or of a stream this run lost (a stall), which
  nothing on this machine holds any more (`docs/HPSDR-P1.md`).
  Since 2026-11-25 (Dan) the skimmer may also run that board's software: a
  manager's explicit action in Settings (or `--redpitaya`) connects with the
  root password typed once and never stored, installs the skimmer's agent in
  place of Pavel Demin's servers, sets each receiver's input, and uninstalls
  it again (Pavel's start.sh back) — never on its own, and never while
  another client streams from the board unless the manager confirms it
  (`docs/REDPITAYA.md`).
  Since 2026-12-19 (Dan) the skimmer may also serve the IQ it receives to
  other programs on the LAN as a Red Pitaya (`[share]`, `docs/SHARE.md`):
  **a client of the shared IQ never reaches the radio** — its receivers
  are virtual; nothing it sends changes the board, the bands or what the
  decoders get.
- **RBN feed must never emit unvalidated callsigns** — M4 (validation) gates M6
  (RBN).
- **Every commit and tag is GPG-signed** (`commit.gpgsign=true`, key
  35AE58A8…B33931; gpg signs without a prompt). Never override with
  `-c commit.gpgsign=false` / `--no-gpg-sign`; verify `git log --format=%G? -1`
  = `G` after each commit. Richard, 2026-09-13, after one unsigned commit
  (60fe31f) slipped in — that one stays as is, on his word.

## Work queue — GitHub Issues (since 2026-09-18)

Bugs, ideas, debt and anything still waiting for a live check are **GitHub
Issues** (`gh issue list -R OK1BR/skimmer-for-linux`), not a file in `docs/`.
The fork's own: `gh issue list -R ok1hra/ionospotter` — issues and pull
requests open there since 2026-12-23 (Dan: "přijímáme PR i issues, chyby do
issues"; CONTRIBUTING.md).
`docs/BACKLOG.md` (SKM-1…SKM-20) left the tree on 2026-09-18: eight items were
done, the rest became #3–#16 — every "BACKLOG" / "SKM-N" mention below refers
to its last version, commit 96606bf. SKM-3's measured record (DeepCW) moved to
`docs/DEEPCW.md`. Richard's reason: finished and long-verified items kept
sitting there as "open", and nobody could see what was really left.

- Labels: type `bug` / `enhancement` / `debt`; `severity: high` = wrong data
  or something that leaves the machine wrong, `medium` = gets in the
  operator's way, `low` = cosmetic or log noise; `needs-live-check` = done in
  code, gates green, but the issue **stays open until the behaviour was seen
  live**; `at-the-radio` = the check needs the rig; `deferred` = parked on
  purpose.
- A commit closes its issue with `Fixes #N` only when nothing is left to
  verify live — otherwise `Refs #N`, and the issue is closed by hand once the
  check passed. Before filing a "needs live check", look for evidence that
  real operation already proved it (logs, contest data).
- Issue text is public and goes out under Richard's name: English, never
  hard-wrapped, shown to him (with a Czech translation) before it is posted.
- `docs/` keeps only what can have value in the future (Richard, 2026-09-18):
  binding rules, decisions with their rationale, hard-won protocol/DSP facts,
  measured numbers that justify a choice, rejected approaches, plans for work
  still ahead. Build diaries, gate counts, "state at the end of the day"
  blocks and old contest notes do not belong there — git keeps them. Notes
  from live operation may start in `docs/CONTEST-NOTES-<date>.md`, are triaged
  into issues, and then the file leaves the tree.

## TCI facts that matter (from sdr-for-linux `docs/TCI-SCOPE.md`)

- Server: `ws://<host>:40001`, `PROTOCOL:ExpertSDR3,1.9`.
- IQ: `iq_samplerate:{48,96,192,384};` + `iq_start:0;`. Binary Stream header
  `type=0`, float32, 2 ch, `length = frames×2`.
- **The wire carries TRUE spectrum orientation — do NOT conjugate on ingest.**
  The server conjugates its RF-inverted raw HPSDR DDC feed on send (that is the
  ExpertSDR convention SDC/CW Skimmer consume as-is). The TCI-SCOPE line
  "a +12 kHz DDC tone lands at −12 kHz on the wire" is relative to the raw DDC
  feed, *not* to RF. A client-side conjugate mirrors every frequency around the
  DDC centre — live-caught 2026-07-15 (spots landed out of band).
- `iq_samplerate` is device-global radio state, announced in the init block.
- Spots back: `SPOT:call,mode,freq,ARGB,text;` / `SPOT_DELETE:call` /
  `SPOT_CLEAR`. A click on the radio issues `rx_clicked_on_spot:0,0,call,hz`.

## Current state

What the tree does today. Anything still to DO is a GitHub Issue, not a line
here; what was done and why is in git.

- **Milestones M0–M7 are in the engine:** TCI ingest, channelizer, CW (v1
  classical, v2 semi-Markov Viterbi), callsign extraction/validation, the spot
  pipeline, the local telnet feed, RTTY (45.45 Bd). M8 (the waterfall) went
  with the GUI, and so did the engine's spectrum tap.
- **CW backend: v4.1 DeepCW is the default since 2026-12-11** (Dan: "po
  instalaci"; `[decode] engine` blank or missing = v4, the written ini
  says `engine=v4`; v3.1 was the default from v0.8.1). v3 = v2 verbatim for stations
  above 8 dB SNR500 plus a weak view (carrier detector, matched filter,
  calibrated LLR) and an audio-confirmed call reader (FIX tokens to the
  extractor); v3.1 = v3 with the precision rules on (`SKIM_V3_KR_RIVAL`,
  `SKIM_V3_KR_TWO`, `SKIM_GATE_HEAD` for CW v3 only; `=0` = v0.8.0's v3),
  reported as `cw-v3.1`; `docs/CW-V3.md`. `cw:v2` / `[decode] engine=v2` keep v2, and
  the golden gate runs v2 and v3 jobs side by side. `SKIM_CW_V1=1` selects
  the classical v1. DeepCW (neural, ONNX Runtime via `dlopen`, model outside
  git), is chosen per band (`cw:deepcw`) or with `[decode] engine=deepcw`;
  without the runtime or the model the pipeline falls back to v3 and the
  status says why. The model (AGPL) is never shipped: `--fetch-deepcw-model`
  / the web page fetch e04/deepcw-engine at a pinned commit, sha256-checked
  (`src/headless/deepcw_model.c` — a new model = a new pin there).
- **CW v4 ("v4.1 DeepCW" since v0.10.1 = v4 + the evidence extractor, reported
  `cw-v4.1`; with the text extractor, `SKIM_EXTRACT=current`, it is `cw-v4`;
  `[decode] engine=v4` / `cw:v4`, 2026-11-22 at
  Dan's request; the default since 2026-12-11)**: e04's DeepCW v2 narrow network
  (MIT) as a C forward pass on the CPU — a bit-exact port of SDRIAK's
  fused kernel, AVX2/SSE2/generic picked at run time, the weights built in
  (`weights/deepcw-v4-narrow.bin`, `dcw4_kernel.c`); e04's posterior
  stitcher at L1/G2/S3 (`dcw4_stitch.c`); words go out whole with a CTC
  call reader against MASTER.SCP as FIX tokens (`dcw4_callread.c`), the
  over break, frequency and SNR per keyed window (`decode_cw_v4.c`). A
  compute check (Settings, `/api/v4bench`, cached in the state dir) warns,
  `[decode] v4_guard` pauses the quietest v4 band when the worker pool
  (`v4_workers`, 0 = half the CPUs) falls behind. The old DeepCW backend is
  shown as "DeepCW v1" (key `deepcw`). `docs/DEEPCW-V4.md`; needs a live
  check on air.
- **A CW spot's speed** under the evidence extractor is the word's `dit`
  (decode_cw_v4.c `word_dit_text`, 2026-12-05): the call's own text over its
  length — from the first character's CTC spike to the last one's the
  station sent every further character and the 3 dits before it — pooled
  with the channel's last words of the same speed (±20 %, 20 s). Never back
  to runs of the line over a threshold: they fall apart on a weak or fading
  station and read 46–75 WPM for 30–37 (one call's ten readings 35–75, now
  37–37). Gate `dcw4-stream` [C]: 18/28/38 WPM ± 6 %, also fading to 30 %.
- **The evidence extractor** (`[decode] extractor`, default `balanced`; CW v4 only;
  `src/engine/callev.c`, `docs/EXTRACTOR.md`, 2026-12-01 at Dan's request): v4's
  words as events — keyed time, their own offset and level, the network's rows
  (`skim_decode_cw_v4_words` / `_take_word`, parsed from the SKIM_DCW4_WTAP
  record) — into tracks, voices and turns; calls by free-ends CTC summed over
  repeats (`skim_dcw4_kws_score`), the frequency's owner from CQ/TEST/TU vs
  "<call> 5NN"/"R <call>"; its spots go to the station table, the TCI sinks and
  the feed without the RBN gate. Presets fast / balanced / strict (how long a
  call read once waits); `current` (the text extractor) left the choices
  2026-12-04 (Dan) — a config naming it gets the default (v2 since
  2026-12-23, strict from 2026-12-13; balanced before), `SKIM_EXTRACT=current`
  is the benches' way to it. CQWW 2026, 160 band-hours: held 1.2 % (W 1.1, text 28.1), recall
  86.8 (W 81.1), bust 0.2 (W 3.0). `ionospotter-callev-replay DIR` = the pipeline's
  decisions on a word dump (`SKIM_CALLEV_TRACE`); gate `callev`. Off a contest
  it lost a station calling "CQ CQ DE <call>" (live 0.10.0 vs CW Skimmer
  12-03, the same hours: balanced 55 %, the text extractor 84 %): v4 glues
  "CQCQCQDE", QSB split a weak station into two voices — since 2026-12-04
  (CW presets) a glued CQ run is a marker, voices 5 Hz / 15 dB, a turn
  spans 3 s: a 2.5-h 80/40 m recording, recall 59.4 → 70.7 (text 86.8, held
  4.7 vs 9.2, bust 0 vs 7.1); CQWW recall 87.5, held 1.7, bust 0.3. A quiet
  band (2026-12-04, Dan; `qso` bits, CW only): under 25 of its spots in
  5 min (CQWW ~70, off a contest 2–5) "CQSKCC" is a CQ, "<whom> DE <who>"
  says who calls whom (who runs the frequency, else the one heard first),
  and a non-SCP call needs P down to 0.60 (three clean reads, not four) in
  two turns or named by its partner — the recording 70.7 → 79.9 (W 74.1),
  held 5.1, bust 1.3; CQWW unchanged (EXTRACTOR.md "A quiet band");
  `SKIM_CALLEV_WHY=1` says why a call was not spotted. A call cut in two and a
  portable call's piece (2026-12-14, Dan: E6BB, D6MM; CW presets, Knobs
  `join_pieces` 9, `slash_hold`): two neighbouring tokens whose
  concatenation is a valid call no rarer by patt3ch's shape are read as it
  (a non-SCP whole only once read or joined alike before — CQWW's noise
  joined otherwise), a call read beside "SV1/" or "/P" in half its reads is
  not spotted alone; datalog strict busts 4.32 → 3.26 %, v2 2.46 → 1.94 %,
  CQWW 1.51 → 1.39 / 1.15 → 1.10 %, more confirmed (EXTRACTOR.md "A call
  cut in two"). Reported since as fast-0.1 / balanced-0.1 / strict-0.1 /
  v2.1 (`skim_callev_preset_tag`; the config keeps the bare names, RTTY
  its own) — a next change of what a preset spots = the next number. The
  learned preset (`extractor = learned`, 2026-12-15):
  v2.1's rules inside, a GBDT decides (`nn_decide`, `callev_gbdt_tables.h`);
  its spots are `learned-0.2` (both models retrained on the datalog to
  2026-12-21, EXTRACTOR.md "Retrained on more air"; `learned-0.1` before). CW only. **Offline only** (Dan, 2026-12-15:
  every function works without the internet): the RBN labels its training,
  never a run — the RBN dictionary (`rbn_calls.c`, `known_calls.c`,
  `learned-0.1k`) left the product the same day (in git, a2b8e07). **Its own
  dictionary** instead (same day, Dan): every spot of this station
  (`spot_log_add`, not a peer's) into `own_calls.c` — a call's CW bands and
  digital days a UTC day, `<state>/ionospotter/own-calls/`, 31 days, filled
  once from [db] by a child (`--own-calls-seed`); from 7 days on the model
  with it decides (`callev_gbdo_tables.h`, spots `learned-0.2o`); gate
  `own-calls`; EXTRACTOR.md "Its own dictionary". EXTRACTOR.md "The learned decision layer". hra2 runs
  `extractor=current` since 2026-12-03 until a build with this (which reads
  it as balanced). Its spot
  SNR is the word window's SNR in 500 Hz (`wsnr`, as the text path) since
  2026-12-03; a bin's level over the floor (`lvl − flo`) read 7–9 dB over CW
  Skimmer on the same stations. `skim_callev_set_callers` adds the callers it
  sees ("<call> 5NN", "R <call>", a bare call answering another voice;
  SkimCallevSpot.caller) for the pipeline's `heard_cb` only.
- **Extractor v2** (2026-12-11, Dan: "přijmi v2k"; `[decode] extractor=v2`,
  `SKIM_CALLEV_V2`, `V2_KNOBS` in callev.c = balanced + the v2 knobs, all
  off in the other presets; CW only — rtty_extractor refuses v2): P(role)
  logistic veto, the runner's over, QSY handoff, Morse-step and glued /
  torn-piece rules. CQWW 87.4 / held 1.3 / bust 0.2 (balanced 87.4 / 1.6 /
  0.3), off a contest 79.4 / 2.0 / 0.7 (79.9 / 5.1 / 1.3); 4th locked
  synthetic test held 1.06 % (one unit over its bound), bust 0.7 %.
  Validated on synthetic truth by Vojta OK1IAK's method (`tools/pileup-sim/`
  → pathsim → v4; `tools/callev-bench/` for the real recordings, now on
  hra2's NFS /mnt/hra2); the idea Rudy N2WQ's two proposals — credit both
  and Dan wherever v2 is described (`docs/EXTRACTOR-V2.md`, MANUAL.md
  "Extractors", README Credits, About). **The shadow extractor**
  (`[decode] extractor_shadow`, `SKIM_EXTRACT_SHADOW`; empty / same as the
  extractor = none): a second callev on copies of the same words, never
  sent — trace `"ev":"shadow"` ("main" = the one in use had spotted the
  call on the band in the 15 min before), analysis.db `spot_ctx.shadow`
  (1/0 the shadow had it before, NULL = none) and events kind `shadow`
  (`seen` = main had it before), status.json bands `extractor` + `shadow`
  {x, spots, also_main, main_spots, main_also — the other had it within
  15 min, before or after}. **RTTY's shadow** (2026-12-12, Dan): `[decode]
  rtty_extractor_shadow` fast/balanced/strict (`SKIM_EXTRACT_RTTY_SHADOW`; v2
  refused — not tuned for RTTY, it would run as balanced), the same outputs,
  analysis.db's shadow events carry `mode`. Tools for an RTTY v2:
  `tools/pileup-sim --mode rtty` (ITA2 FSK, `realism.py`),
  `tools/callev-bench/rttyrun.sh` (JARTS 40 m vs RBN); tuned only on the
  recorded RTTY contests' datalog (Dan: after 12-12/13 and the next weekend). The default is **v2** since
  2026-12-23 (Dan: "Výchozí v2 všude"), shadow 1 **strict** (v2 while
  strict is the one in use) and shadow 2 **gated** by default (blank = the
  default, `none` = none); from 2026-12-13 strict, v2, gated (Dan: "hlavni
  extraktor byl strict, prvni shadow v2 a druhy shadow ten novy od Freda").
  The replay tools the same: `ionospotter-replay` with v4 (it decodes v3
  unless said) and `ionospotter-callev-replay` (`--rtty` balanced) take v2
  unless said; the golden, `engine-threads` and `tools/phase-calls-bench.sh`
  pin v4's text path (`SKIM_EXTRACT=current`), the callev gate its presets.
  Tests that start the product point `SKIM_EXTCMP_RBN` / `SKIM_PATT3CH_URL`
  at 127.0.0.1:9.
- **The Gated Rule (WX7V/WF8Z)** (2026-12-13, Dan, after Fred Krause WF8Z's
  mail comparing our extractors with his rule: balanced 906 real / 1.20 %
  unconfirmed, v2 909 / 1.35 %, his 842 / 0.52 %, 29–53 s later):
  `[decode] extractor=gated` = SparkGap's `spot_rule2.py` (GPL-3.0) ported
  to C, `src/engine/gated.c` (preset `SKIM_CALLEV_GATED` in callev.c
  dispatches to it; CW only — RTTY refuses it). A slot's v4 words in 30-s
  windows by arrival (Fred's converter), all slots one pass; each word its
  own level (lvl − flo − 8 dB) for gate 7. Calls' shapes from the RBN's
  `patt3ch.lst`, fetched weekly into the state dir while gated runs
  (`src/headless/patt3ch.c`, `SKIM_PATT3CH_URL`), else SCP = "+". Identical
  to the Python spot for spot (`SKIM_GATED_DUMP` + `tools/gated-diff.py`:
  CQWW 20 m 137 = 137, 40 m 72 = 72; gate `gated` on `tests/gated/` made by
  `tools/gated-fixture.py`). **Two shadows**: `[decode] extractor_shadow`
  and `extractor_shadow2` (`SKIM_EXTRACT_SHADOW2`; never the one in use nor
  shadow 1's) — pipeline.c `ev2[2]`, status bands `shadow2`, analysis.db
  `spot_ctx.shadow2`, events `shadow` carry `slot`. **The comparison**
  (`src/headless/extcmp.c`, gate `extcmp`): while a shadow runs, every
  extractor's spot (`skim_pipeline_set_xspot_cb`) is judged 30 min later
  against the RBN telnet (logged in under [feed] call, own spots out, the
  link up from 10 min before) — episodes, confirmed / bust / held /
  unconfirmed, recall — hourly rows in `<state>/extcmp.tsv` (90 d), public
  `GET /api/extcmp?mode=&hours=` (what waits for its judgment kept across
  a restart in `<state>/extcmp-state.tsv`, 2026-12-14 — a restart lost the
  hour before), the page `web/extractors.html` (three
  charts in time, totals, bands; CW / RTTY while the RTTY shadow runs),
  linked over Statistics' CW chart while status.json `extcmp` names a mode;
  an extractor's versions one line, its colour by name not role, a dashed
  mark where the version changed (`byFamily`, 2026-12-15, Dan); learned's
  line drawn last and stronger, never hidden (`LEAD`, 2026-12-16, Dan).
  Totals and bands count equal conditions only (2026-12-17, Dan): /api/extcmp
  `same` — the set that ran together at the range's end, from the next
  whole hour after its last change (`<state>/extcmp-roles.tsv`, by family;
  before the log, from the rows' roles), each band-hour's stations for every
  one of them; the hours before veiled in the charts (EXTRACTOR-GATED.md
  "Equal conditions").
  Credits (Chris White WX7V — the rule's author —, Fred Krause WF8Z — his
  additions; SparkGap) in About, README, the page and the sources; its name
  everywhere "Gated rule (WX7V/WF8Z)" (Fred's mail, 2026-12-13).
  The page has Statistics' time bar (`end=` on /api/extcmp). **After the
  fact**: `tools/extcmp-retro.sh` → `ionospotter-extcmp-retro spots|judge`
  (src/extcmp_retro_main.c) makes extcmp.tsv from [datalog] sessions (words
  + rbn=; hra3's from 2026-12-08 19:25Z — the datalog before lived in the
  service's PrivateTmp and is gone); EXTRACTOR-GATED.md "After the fact".
  `docs/EXTRACTOR-GATED.md`. Same day: the third spots chart has JTTY down
  from the zero and OHF up from the bottom on one scale (`bottom: true` in
  Charts.mirror), every half's mode name at both edges.
- **How sure of a call** (2026-12-09, Dan): the evidence extractor's spots
  carry `p` (the call's group posterior) and `pcal` (the calibrated P) +
  `reads` (`SkimCallevSpot`) — into the callev trace / [datalog], analysis.db
  `spot_ctx` (`p_call`, `pcal`, `reads`, ALTER TABLE on an old file),
  `ionospotter-callev-replay --p`; `SKIM_CALLEV_GROUPS=1` every group update;
  `tools/callev-cal.py` against RBN. Measured (EXTRACTOR.md "How sure"):
  pcal is calibrated for MASTER.SCP calls (where it gates), not for others
  (contest-fitted, caps ~0.8), and NOT a spot's certainty — 268 of 270
  spots of the gate's band-hours were real whatever pcal said; not on the
  page until a spot-level fit on weeks of analysis.db.
- **Disk** (2026-12-09, Dan; `src/headless/diskuse.c`, gate `diskuse`):
  every 10 min a walk of the state dir, db dir, [archive], [record],
  [datalog] (each once; st_blocks) → `<state>/disk-hist.tsv` (14 d whole,
  then hourly, 2 y); stats.json `disk` for the LAN and the manager only
  (appended in `web_stats` after the public cut; categories, no paths) →
  Statistics' Disk card under CPU. Since 2026-12-10 (Dan: "proč graf
  obsazení disku vypadá jako by bylo zaplněno 90 %" — 91 GB of a 975-GB
  disk drawn to its own highest, free on its own) **whole disk** is the
  default: one scale, % of the disk (`Charts.area` opts.yMax), ours + the
  rest used (grey) + free (faint); **data alone** = the old two scales;
  `skdisk`; one disk only. [record] and [archive] are walked switched off
  too (`rec_dir` never NULL, `archive_where`; 2026-12-17, Dan: hra3's
  100 GB of recordings stood in the grey while [record] was off). The grey
  still holds ext4's root reserve (free = f_bavail).
- **Memory** (2026-12-19, Dan: "připrav mallinfo2 do status.json";
  `src/headless/memuse.c`, gate `memuse`): a reading a minute on its own
  thread (`skim-mem`) — mallinfo2, every arena summed (`in_use` = uordblks
  + hblkhd, `free` = fordblks: what malloc keeps for nobody, `arena`,
  `free_chunks`, `top_free`, `mmap`/`mmap_n`), /proc/self/status
  (`rss_anon`, `rss_file`, `swap`), smaps_rollup (`anon_huge`) and what each
  read took (`malloc_ms`, `smaps_ms`) → status.json `memory`, the LAN and
  the manager only (status_public's `v4` rule cuts it whole: keep it one
  level). Never on the main loop or a request: mallinfo2 walks every
  arena's free lists under its lock. Why: hra3's process 0.9 GB (12-03) →
  5.4 GB (12-17), in steps with the load (the sunrise interferer +0.8 GB in
  a minute) that never came back, THP `always` there (5.25 of 7 GB anon in
  huge pages, 12-19) — nobody could tell the decoders' data from what malloc
  keeps after a peak. Also its helper programs (`helpers`, `helpers_n`:
  RssAnon + VmSwap of its children and theirs) and its cgroup v2
  (`cgroup` = memory.current, `limit` = memory.high else memory.max;
  `SKIM_MEMUSE_CGROUP` = the gate's stand-in dir). **Statistics → Memory**
  (same day, Dan: "karta Paměť"): stats.bin v15's `mem_anon`, `mem_swap`,
  `mem_used`, `mem_free`, `mem_huge`, `mem_helpers` (MiB, a bucket's mean),
  `mem_cgroup` (highest), `mem_limit` (last) — `null` from outside
  (`stats_public`); the card stacks in use / malloc's free / the rest /
  helpers, malloc's parts cut to the process's resident + swap (it counts
  pages never written), swap a dashed line on the same scale (on the right
  until 2026-12-22), the limit dashed across (`Charts.area` `opts.mark`,
  `opts.tipRows`, `opts.more`); each worker's total a line beside it.
- **Stations heard not calling** (2026-12-02, Dan; CW): the pipeline's
  `skim_pipeline_set_heard_cb` — the text path's records with cq FALSE that
  pass the RBN gate but for the CQ, the evidence extractor's callers — go to
  the page's spot log (`nocq`, spots.tsv a 9th field) and the archive
  (source "(not CQ)"), once a call and band in 10 min, NEVER the telnet feed,
  the RBN port or PSK Reporter. The DX cluster marks them ·DE (italic call)
  with a "not calling CQ" switch, the map draws a ring; gates `callev`,
  `spotlog`. **A digital DE spot** (2026-12-09, Dan) — FT8/FT4, JS8, JTTY
  with cq FALSE (`spot_de` around ft8_spot/js8_spot/jtty_spot; WSPR never):
  `SkimHdSpot.de`, /api/spots `de`, spots.tsv's 9th field `de`, spotdb flag
  `SKIM_HD_SPOTDB_DE` (16), link `cq: false` — marked ·DE and a ring like
  nocq, but it IS on the feed (`… DE`); on the page it follows the same
  "not calling CQ" switch as CW's nocq (Dan, 2026-12-10 — its own "digital
  DE" switch, default shown, until then); ·DE on a digital mode's coloured
  Mode cell is dark grey.
- **IQ sources: TCI, or HPSDR Protocol 1 direct** (Red Pitaya
  `sdr_receiver_hpsdr`, 48/96/192/384 kHz, clock ppm correction; the wire is
  RF-inverted and ingest conjugates — `docs/HPSDR-P1.md`). `ionospotter`
  runs up to 16 receivers: 8 an IP of the board, `ip=b` bands from its
  second IP, `in=2` from IN2 (one pipeline per band and mode — CW, and RTTY
  beside it on the same IQ where `[bands]` says `rtty`; one telnet feed,
  console + web status). `[radio] host=auto` (the default) takes the
  first idle Red Pitaya a broadcast discovery finds — sent on every IPv4
  interface's broadcast and 255.255.255.255 (2026-12-04, Dan: a board on a
  second LAN was never heard); `--find-radios` lists them. RTTY spots skip the learned gate (a CW model).
  The RTTY pipeline publishes the pairs it copies (`rtty_pairs.c`); with
  `[decode] suppress_cw_on_rtty` (default off) the band's CW drops decodes
  on them — without it the CW pipeline is byte-for-byte unchanged. The FFTW planner is not thread-safe:
  plan create/destroy goes through `skim_fftw_lock()`. The FT8/FT4,
  JS8 and WSPR front ends run off the source's thread (2026-11-28, Dan):
  `rx_iq2_cb` copies a band's block into its queue, its own thread
  (`skim-digi-<band>`, `digi_thread`) pushes it with its arrival time; more
  than 2 s behind drops the block, counted (`digi_dropped`). The UDP
  receive buffer asks 16 MB (SO_RCVBUFFORCE, else ≤ rmem_max), P1 and SKRS.
- **A band's threads** (2026-12-05, Dan: "nepotřebovali by také více
  vláken?"; `[decode] engine_threads`, Settings → Decoders, advanced;
  `SkimPipelineConfig.threads`, `SKIM_ENGINE_THREADS` overrides): one
  `skim-engine` thread a band × mode was the ceiling — hra3 12-05 06:56Z,
  10 m opening at sunrise (384 kHz, phased, 3072 channels) dropped 21 k
  blocks, 15 m 3 k, the machine ¾ idle. Now a block's work runs on the
  engine thread + helpers (`skim-engine-h`, `pf_for` in pipeline.c): A's and
  B's channelizer side by side, then the channels in chunks of 32
  (`chan_pass`), each chunk's decodes in its own array, joined in channel
  order — byte for byte the single thread's (gate `engine-threads`: a
  phased 20 m pair, v4/v3/DeepRTTY on 1, 3, 4 threads; the whole golden
  ran identical on 4). 0 = auto (`skim_pipeline_auto_threads`): one a 1536
  channels, phased counts twice — 1 up to 192 kHz, 2 at 384 kHz, 4 at
  384 kHz phased, ≤ ¼ of the CPUs. DeepCW v1 (its `g_band_floor`) and the
  tone splitter stay on one. Every helper acknowledges every round
  (`pf_acked`) — a helper waking late once read one round's task count
  against the next's counter (a hang under load). Phased 20 m replay, v4
  async: 6.8 s on 1 thread, 3.6 on 4. The helpers' CPU is in
  `cpu_cw`/`cpu_rtty`; status.json bands `threads`, ×N in the Status table.
  **Auto follows the load** (2026-12-06, Dan; `pf_adapt_tick`): a broadband
  interferer that comes on at sunrise and goes at sunset (hra3 12-05 and
  12-06, coherent on both antennas, every band — almost surely a PV
  inverter; 10 m: 750 → 2570 of 3072 channels with energy) doubled 10 m's
  and 15 m's work for 3 min and the base 4 / 2 threads dropped 11–24 k
  blocks, then +300 % CPU all day. Auto (0, no SKIM_ENGINE_THREADS) starts
  at the base and, live, takes one helper a second while ≥ 0.5 s of IQ
  waits (never on busy alone: a serial-bound band would hoard helpers that
  do not help), up to ¼ of the CPUs; gives one
  back once busy × n/(n−1) < 0.6 for 60 s. All bands' extras together ≤ ¼
  of the CPUs (`pf_extra_*`, so a contest cannot bury the IQ threads). A
  number is fixed. A round takes only the helpers in use and no more than
  its tasks − 1 (the A/B channelizer round wakes one); the others sleep on
  `pf_park`. Fixed 8 for every band was measured and rejected: no faster
  than 4 on a 96 kHz phased pair, +10–25 % CPU, and every round waits for
  all its helpers. Gates `engine-threads` (+ `SKIM_ENGINE_THREADS_WALK`:
  1…4 changing every 7 blocks, byte for byte) and `engine-adapt` (live:
  grows to the cap under 60× load, back to the base, a fixed count stays,
  the budget comes back).
- **The managed Red Pitaya** (`docs/REDPITAYA.md`, branch redpitaya
  2026-11-25): the skimmer's agent `rp/agent/ionospotter-rp.c` (static armhf,
  `-Drp_agent`, shipped in the AppImage) replaces Pavel Demin's two
  servers on the same bitstream — Protocol 1 as his on both IPs, each
  receiver's input live (the Hermes ADC word from the skimmer's own
  client only), its orphan stop, `ctl status`, NEON FIFO reads and UDP
  GSO. `src/headless/rp_manage.c` runs the board over the system's ssh:
  the root password once (askpass = this binary over a unix socket, never
  stored), the skimmer's key, the board's host keys kept on the card,
  install / uninstall (Pavel's start.sh kept as start.sh.pavel),
  `/api/redpitaya` (managers), `--redpitaya CMD [HOST]`. `[rp] mode`
  p1 | extended (IN1 → IP A, IN2 → IP B), `b_host`, `b_rate`; 384 kHz
  takes 4 receivers an IP and ~7× the PC's CPU a band. Settings → Receiver →
  Red Pitaya (diagram, buttons), Statistics → Red Pitaya. Agent 0.9 feeds the
  board's hardware watchdog (armed after 120 s, only where a clean stop can
  disarm it; REDPITAYA.md "The hardware watchdog" — 2026-12-08 the board hung
  after a kernel oops and a remote reboot, nobody at the station). Agent 0.12
  (2026-12-17) sets RSTEN in the SWDT's mode register itself: Pavel's device
  tree has no `reset-on-timeout`, so until then the watchdog only interrupted
  and never reset (`watchdog_reset` in ctl status / status.json; why a board
  restarted: SLCR REBOOT_STATUS, REDPITAYA.md). After any change on
  the board, re-run the new-user install check (REDPITAYA.md). Two-antenna
  phasing (`docs/PHASING.md`): the engine's combiner (`combiner.c`: per
  channel Auto/MVDR/MRC/Fixed/A/B) and its meters (`phase_meter.c`: gain over
  the better antenna, floor drop, coherence, estimates) are built with
  gate `phase`, P0's tool `ionospotter-phase-bench A.cf32 B.cf32` with gate
  `phase-bench`; the pipeline phases a band with `cfg.phased` and
  `skim_pipeline_feed2/push2` (B NULL = decode A; `SKIM_REPLAY_B` replays a
  pair) — unphased it is byte for byte as before; agent 0.4 pairs two
  streams (one FIFO reset for both, epoch + sample index in a marked
  stream's C&C — REDPITAYA.md; not on the board yet); a `[bands]` line
  with `ip=ab` (`[phase]`, `phase=`) takes a receiver on each IP, paired;
  the client's indexed blocks go to a pairer per band
  (`source_hpsdr_p1.c`) that hands A+B to `iq2_cb` → `push2`, A alone
  while B is missing; status.json bands carry `phase` (null when not
  phased). The band's own IQ (waterfall, FT8/JS8/WSPR) is the band-level
  combination (`band_combine.c`, the combiner's group canceller, w_A = 1);
  the waterfall's Φ shows what phasing gives, measured ("Φ +1.3 dB",
  2026-12-05) and opens the phasing
  panel — it no longer turns phasing off (2026-12-04, Dan; A/B alone only
  in Settings) (`in=12` phases on ONE IP — two of its
  receivers, IN1 and IN2, the other IP left free), its line shows gain / interference /
  coherence per channel (`GET /api/phase`). The antennas' names (`[rp]
  in1_name`, `in2_name`, ≤ 24 characters; status.json `antennas`, for
  everyone; `antIn`/`antAB` in app.js) label IN1/IN2 and A/B wherever
  phasing is switched or shown. Statistics → Phasing: a coarse
  waterfall of what it gave (`phase_hist.c`, `<state>/phase-<band>.bin`,
  a minute × 7 d + a quarter hour × 90 d, `GET /api/phase_hist`; since
  2026-12-22 (Dan) every band side by side by default, `band=all&cols=`,
  at least 48 h, and its interference plane — the meter's `drop` — only on
  the channels no station holds: a held station's MRC weight read −3 dB
  "interference" and painted 80 m's nights red; held = dark teal, row flag
  `quiet`; PHASING.md "The drop only where no station is held"). Settings
  → Bands & modes: antenna "both — combined Φ" (IP "A + B · 1 on each"). The waterfall's Φ opens the phasing
  panel (a try of Auto/MRC/MVDR; folded: Fixed gain/phase, "Find the null",
  M1–M3, Save →
  `[phase.<band>]` in the config, no restart — since 2026-12-05 (Dan) never
  the mode: every phased band runs `[phase] mode`, an old band `phase=` is
  read and dropped; `[phase] mode` default **auto** since 2026-12-05 (MRC
  from 2026-12-04; an explicit `mode=mrc` in a config stays MRC),
  Settings → Bands & modes (under the bands' table); a waterfall change
  lasts while the band is watched there, 15 s after it goes back — status
  `phase.preset`/`live`, "ΦAuto +1.3 dB" in the Status table; the panel's
  phasor of the tuned channel, a click (with "edit by a click" ticked) =
  that channel's own weight, `chan=set`, never
  saved — PHASING.md). `[record]` of a phased band
  writes the pair (`YYYYMMDD-<band>-HHMMZ-b.cf32`, each .meta names the other;
  since 2026-12-02 a file a UTC hour, `[record] enabled`).
  Layer 2: CW v2/v3/v4 give `mark_prob` (decode.h), the combiner steers a
  locked station's channel from its marks/spaces (`skim_combiner_mark`,
  `[phase] layer2`, default on).
  rp-f08908 runs agent 0.5 since 2026-11-26 (both FIFO resets released
  together); IN2 has a wideband RX antenna since then — P0 on the air:
  +1.5 dB over IN1 on most bands, +3 dB on 160 m (PHASING.md).
- **Phasing that pays** (2026-12-05, Dan: "aby byla efektivní, nebyla
  kontraproduktivní"; PHASING.md "The better antenna, Auto and the measured
  gain"; P6, Dan's verdict, closed 2026-12-23: hra3's 7 days over the better
  antenna +0.19…+1.65 dB on all 8 bands). The combiner: a **reference antenna** per noise group — the one
  the band's stations are better on, learnt from the held stations (median
  B/A, 30 s, 1 dB hysteresis; a group with 3 stations of its own goes by
  them), A until learnt — for every channel nobody holds and for the
  band's own IQ; the gate and the quiet channels each antenna against its
  OWN noise; mode **Auto** (`SKIM_PHASE_AUTO` = 5, `[phase] mode=auto`):
  MRC, a null only where a group's coherence held 0.4 for 2 s, until under
  0.3; never below the better antenna — by the estimates, and by the
  contest (next bullet; until 2026-12-09 a guard: 1 dB under for 5 s → that
  antenna for 60 s). **Measured
  gain** (`skim_combiner_mark`, chan_info `meas_*`; status `phase.meas_db`,
  `meas_a_db`, `meas_b_db`, `meas_n`): the power of A, B and the output on
  the samples the channel's CW decoder called key-down and key-up — the
  number every page leads with; CW only (gate `phase`: +2.99 read for
  +3.02 since 2026-12-09; before, +2.2 for +3.0). The band's own IQ has two sets of coefficients
  (`skim_combiner_band_coef` the waterfall's, `skim_combiner_digi_coef`
  FT8/JS8/WSPR/JTTY's: never a station's weight — per-station weights
  decoded 2–5 % fewer FT8 messages than one antenna). The **watchdog**
  (`phase_watch_tick`): 10 measured minutes at −0.5 dB or worse → the
  better antenna alone for 30 min (`phase.watchdog`, "Φ → IN2 alone" on
  Status). The waterfall: Φ is the measured number, **Σ | A | B** beside it
  is this viewer's monitor (`src=` on the socket, `skim_hd_waterfall_push3`
  — picture and sound only, never the decoding; the A or B key held = a
  quick listen), the panel floats in three layers (bars A/B/Σ of the tuned
  station; a manager's try; the expert's fold). Statistics → Phasing leads
  with the **verdict** (`GET /api/phase_hist?verdict=1`, phase history v2
  with the measured series, v1 carried over): 7 days, does it pay, and a
  button that sets the band to its better antenna in Settings (unsaved).
  **Any change to the combiner goes through `tools/phase-calls-bench.sh
  BUILDDIR PAIRDIR`** (recorded pairs as A / B / each mode: CW calls, FT8
  messages) — eight pairs 2026-12-05: A 36 calls / 1254 messages, B 32 /
  1224, Auto 36 / 1276, MVDR 37 / 1275, MRC 35 / 1264 — **and through
  `tools/phase-truth-bench.sh BUILDDIR PAIRDIR [OUTDIR]`** (next bullet): the
  calls bench cannot tell 35 calls from 36. **FT8/FT4 on both
  antennas** (`[phase] digital`, Dan 2026-12-05; Settings → Bands & modes;
  default `combined` = as before): `window` — each dial takes A's and B's
  IQ beside the combination (`skim_hd_ft8_push_div`), every cycle the
  window is measured on B against A (`src/headless/win_snr.c`: 23-Hz bins
  while the stations send, each over its LOCAL floor — the slot's gap and
  a whole-window floor both read 40 m wrong), averaged in the pipeline
  (`skim_pipeline_phase_ref_hint`: 3 cycles, ±2 dB) into the digital
  modes' reference antenna of the window's channels
  (`skim_combiner_set_digi_ref`); `merged` — … and A and B are decoded
  beside the combination, a message once (`SkimFt8Decode.src`), counted by
  who decoded it (status `ft8.rx[].div` — since the start; Statistics →
  Phasing reads the kept counts, `<state>/digi-<band>.bin` a minute × 7 d +
  a quarter hour × 90 d, `digi_hist.c`, `GET /api/phase_hist?digi=1` over
  Statistics' range, 2026-12-08, Dan: a restart emptied the table; datalog
  `digi`). Five pairs: combined 1285 messages, window 1294 (30 m 31 → 39),
  merged 1418 (+10 %) for 3× the FT8 decoders' CPU.
  `ionospotter-ft8-replay A.cf32 --b B.cf32 --digital …` runs a pair the
  product's way. **JS8 is merged too** (v0.11.1, Dan 2026-12-05: "finish
  merged decoding for JS8"; `window` leaves it on the combination): a dial
  takes A's and B's IQ beside the band's own (`skim_hd_js8_push_div`), each
  with a front end and a kept-running helper of its own (the decoder's
  soft combining is a stream's own); a frame once — dial, period, submode,
  raw + type, frequency within 4 tones — with `SkimJs8Decode.src`, the
  best SNR and quality; deep in one stream + clean in another = clean
  (`merge_frame`), the same deep frame on several streams of ONE period
  confirms nothing (the combination is made of the two antennas);
  status `js8.rx[].div`, Statistics → Phasing's JS8 table, datalog `digi`
  `"mode":"JS8"` for a period that held a frame. NOT measured on air: the
  pairs hold one JS8 frame (40 m, only A decoded it: combined 0, merged 1;
  `ionospotter-js8-replay A.cf32 --b B.cf32 --digital merged`); js8d CPU
  4.7 → 14.1 s on 180 s. **WSPR and JTTY merged** (2026-12-09, Dan: a tick
  each, `[phase] merged_wspr`, `merged_jtty`, default off, independent of
  `[phase] digital`; Settings → Bands & modes, ×3 in the matrix): WSPR —
  three captures a dial, one job a cycle (`pend_flush`), a call once at its
  best SNR, `wspr.rx[].div`; JTTY — three slots a dial (own front end and
  helper each, `SKIM_JTTY_MAX_SLOTS` 48), messages grouped across streams
  (overlapping frames, tones ≤ 20 Hz: `Group`, `gid`), `/api/jtty` a group
  once (+ `src`), a one-frame call never confirmed by the same frame on
  another stream, `jtty.rx[].div` (cycles = minutes); Statistics → Phasing
  shows both from status.json (since the start, not kept). Gates `wspr`,
  `jtty`, `config`. Not measured on air. **A spot an antenna alone gave**
  (2026-12-11, Dan): merged FT8/FT4, JS8 and WSPR hand the spot callback
  `alone` (bit 0 A, bit 1 B: the combination did not decode it) — ft8.c and
  js8.c hold such a spot (`held`, `held_due`) until the cycle's streams that
  came have ended (or 1 / 2 min), so the bits are whole; a spot the
  combination gave goes out at once, as before. `SkimHdSpot.alone`,
  /api/spots `alone` ("a"/"b"/"ab"), spots.tsv's 9th field `…,a`, status
  bands[] `alone` {FT8,FT4,JS8,WSPR} since the start; the DX cluster draws a
  mast + the letter at the message's right end (`aloneIcon`), Statistics →
  Phasing's head (`phaseSummary`: CW's mean gain, merging's extra messages,
  these spots). JTTY not (a message grows on each stream on its own; no
  moment says the combination will not have it). The server gets it too:
  SkimUpSpot `alone` ("a"/"b"/"ab", anything else dropped on parse),
  merge.c's row (its first spotter's, as its numbers) and each reporter,
  server-app.js's +N palette "A alone"; gates `server-uplink`,
  `server-merge`. How often a spot goes out: MANUAL.md "How often a spot
  goes out" (keep it in step with RBN_RESPOT_S, the FOLD_S and PSK
  Reporter's timer). The js8 gate's merged part uses a fake decoder
  that answers by the stream's work dir for the deep-then-clean case — a
  frame on the edge of decoding (deep at −19 dB, clean at −17, nothing at
  −20) is no gate. WSPR not merged. The page was looked
  at in headless Chromium (`chromium-headless-shell` on hra2, driven over
  its DevTools port) against the simulated board, as `tests/rp-two-ip.sh`
  starts it — Status, the waterfall's bar, panel and monitor, Statistics →
  Phasing, the seven Settings panes; the simulated board plays noise only,
  so the measured numbers there were put into the JSON the page fetched.
  Not tried: the sound, dragging the panel, a phone's width.
- **Phasing's numbers are measured over the station's keying, its weights
  judged on what follows** (2026-12-09, Dan: "v DX clusteru 95|5, ale na
  S-metru ve Fast RX je druhá anténa slabší o 3 S … zda hodnota neukazuje
  okamžitý stav namísto průměru … aby ukazoval pravdu a efektivně
  fázoval"; PHASING.md "Numbers that are true, weights that are judged").
  `skim_combiner_mark`: a space counts only 20 ms clear of a key edge
  (`SPACE_GUARD_S`); an update's sums are a tick (2×2 covariances of A/B
  in the marks and in those spaces, the output's power, the coefficients'
  means and second moments, how), 32 kept. **The contest**: five weights a
  channel — A alone, B alone, layer 1's, the keyed window's against the
  channel's OWN noise without (MRC2) and with its correlation (MVDR2: mode
  MVDR, Auto from 0.4 coherence) — each frozen at an update and scored on
  the marks and spaces that come AFTER it (4 s decay, from 0.4 s of each);
  the channel changes only where another measured 0.3 dB better; chan_info
  `guard` = one antenna alone by it, `layer2` = MRC2/MVDR2. A new weight
  is reached in 0.25 s where it points elsewhere, the same weight
  retouched over the whole second (`RAMP_S`, `RAMP_SAME` 0.9: 0.25 s for
  every update let its jitter through — hra3's live 10/15 m pairs, 28 770
  transmissions, median +0.24 vs +0.28, main +0.27, the best one fixed
  weight +0.30). **A spot**
  reads Φ dB, A↔B, A|B %, how and the phase from ONE measurement
  (`skim_combiner_keyed`, `phase_fill`): the marks of its own word (the
  evidence extractor's `SkimCallevSpot.t0`/`t1`; the text path: the last
  8 s) plus the channel's other marks within 24 s of the same signature
  (the station's transmission, not the one it answers), the noise from the
  channel's clear spaces around (1.5 s of them), the output's noise through
  the coefficients in effect under each mark. **A|B % is the station's
  signal in voltage parts** (A's |ca|²S_aa + Re(ca·cb*·S_ab); under MRC =
  SNR_A : SNR_B — 80|20 at 6 dB, 95|5 at 12.8 dB), no longer a power share
  ("MRC squares it" below is history). `meas` false = the estimate, drawn
  fainter and slanted (`.est`). Fast RX's S-meter rows stand on one noise
  floor (`pa − py − (na − ny)`): they part by how much better an antenna
  hears, the input's level in the tip. **The truth bench**
  (`SKIM_DUMP_PHASE=DIR` on a replay → `ionospotter-phase-truth DIR`;
  `tools/phase-truth-sum.py OUTDIR…` compares runs on the same
  transmissions): the keying found on the antennas alone, A, B and the
  output measured on the same samples. Ten pairs, 648 CW transmissions,
  Auto, main 9ccfdbe → now: median over the better antenna +0.48 → +0.67 dB
  (a fixed MRC weight known in advance: +0.72), mean +0.29 → +0.69, 0.5 dB
  or more under it 17.6 → 9.6 %, 3 dB under 5.2 → 3.4 %; hra3's live 10/15 m
  pairs (28 770): median +0.27 → +0.28 (+0.30 to have), mean +0.15 →
  +0.29, 1 dB under 5.9 → 3.5 %, 3 dB under 2.5 → 1.1 %; a spot's A|B %
  off by 13 → 6 points (median), a spot contradicting itself 7.8 → 0.9 %
  (live before: 8.9 % of 23 381); a spot's B − A not nearer (1.15 → 1.34 dB
  median: no longer squeezed, a little more scatter). Not done: layer 1
  against a channel's own floor (the pairs hold six undecoded narrow CW
  transmissions — more recorded pairs first); the manual's Fast RX
  screenshot is from before (DX cluster and Statistics → Phasing retaken
  2026-12-13 from hra3 with headless Chromium + the puppeteer-core inside
  ~/Xilinx/2025.2/Vitis/ide/browser-app/lnx64/node_modules).
- **Combining vs cancelling** (2026-12-13, Dan: "+15,7 dB … podle
  vážených odborníků to není možné"; PHASING.md "Combining and
  cancelling"): two antennas with independent noise give at most
  (SNR_A + SNR_B) / max — +3 dB; more is noise both hear alike nulled.
  `skim_combiner_split` takes every measured gain apart — `div_db` (≤
  `bound_db`), `canc_db`, `ncoh` (the spaces' |γ|²), `best_db` (λ_max of
  R_n⁻¹R_s, R_s made PSD): a channel's `meas` and a spot's keyed reading
  over `best_db` + 1 dB (`P2_MEAS_OVER_DB`, phase2x2.h) are no measurement (a 160 m spot
  read +16.6 dB for a −9.0 transmission: both antennas' SNRs at
  `MEAS_EPS`). The panel stripes Σ's cancelled part and writes it out,
  status.json `meas_div_db`/`meas_canc_db`/`meas_canc_n`, /api/phase
  `chan.meas` `div_db`…`ncoh`, the DX cluster's Φ dB tip (from Φ dB and
  A↔B alone; the cell "+2.9 ⊘+1.9" since 2026-12-14, Dan). A spot's output noise stays wᴴR_nw —
  measured was tried, a little worse on the truth bench. Gate `phase`.
  **A pulse teaches the noise nothing** (2026-12-14, Dan: "spoty na
  160 m pořád hlásí kolem 0 dB tam, kde truth bench vidí −7 až −9 dB"):
  the truth was right — a broadband pulse (0.5 s, 18 dB, every 8–20 s
  on 160/80 m) lifted the group's coherence, Auto nulled it and the null
  took K4PN 9 dB down; the text extractor's 8 s averaged that with MRC's
  seconds. A tick whose quiet channels stand 6 dB over the group's noise
  (`PULSE_REL`) no longer teaches the noise or its coherence, up to 3 s
  (`PULSE_MAX_S`): short pairs mean +0.69 → +0.71, under −1 dB 5.7 →
  4.9 %, 160 m under −0.5 dB 15 → 8 %; sunrise pairs unchanged. Holding a
  keyed channel's new layer-1 weight until judged was tried: worse. The
  truth bench's `wchg` (how far the weight moved over a transmission and
  the 2 s before) splits the summary steady / moved / turned.
  **Fast RX too** (2026-12-15, Dan: "je ve fast rx také opraven výpočet
  fázování?" — it was not: the board's agent has its own estimator): the
  split and its check moved to phase2x2.h (`p2_split`, `p2_split_ok`,
  `P2_MEAS_EPS`/`_MIN_SNR`/`_OVER_DB`; `skim_combiner_split` calls it,
  golden byte for byte); agent 0.11's fast receivers measure the gain
  only with a station in the passband (−6 dB), take it apart, refuse it
  over the best one weight (SKRM `div`, `canc`, `bound`, `best`, `off`),
  and a tick whose quiet bins stand 6 dB over the noise teaches NONE of
  their estimates (passband included — there the noise alone frozen made
  the pulse the "station"), the weight held ≤ 3 s (`FX_PULSE_REL`, SKRM
  `pulse`, ctl status `pulses`); rx.js: Φ "+2.9 ⊘+1.9", – with no
  measurement, green marks only on one, "· pulse" by the coherence. Gate
  `fastrx`: simulated 80 m local noise (+8.8 = 2.7 + 6.1 cancelled), 160 m
  1.5-s pulses (without the rule: Auto's null, −0.35 dB). Needs the agent
  reinstalled on the board.
- **The page for a newcomer** (2026-12-05, Dan: "očima uživatele, který o
  věci nic neví"). Status: the header says "receiving N bands" and the CPU
  as a share of the machine (status.json `cpus`); a visitor's one-sentence
  what-is line (`#whatis`, localStorage `skwhat`); the first-visit dialog
  is two coach marks on the page — the eye, the speaker — shown once calm
  (`coachSync`, `skhints`); the filters on now are chips with their own ×
  beside "clear all" (`Dxc.chips`; clear = every mode on) — since v0.11.2 a
  mode left out says so under itself in the bands' legend, "hidden ×" in its
  own column (`.lg-col`, `.lg-tag`; Dan chose it of three drawn designs,
  2026-12-05), and the chips beside are the other filters ("also:"), a mode
  only where the legend has none for it (a peer's; `chips(modes, true)`); the engine's
  counters live under Details; the DX cluster shows one phasing column by
  default (Φ dB; A|B % and the A/B bar under "columns"). Settings: seven
  tabs (below). The waterfall's bar is four named groups — View (the
  picture's own settings under ⚙), Listen, Decode here, Antennas — and a
  first look gets one line on what the mouse does (`#wf-hint`,
  `skwfhint`). A new control goes into the group whose question it
  answers; a new setting into one of the seven panes, its note's first
  sentence standing alone.
- **A new version reloads the page** (2026-12-07, Dan: "uživatelé až na
  výjimku ve stránce nic needitují"; `newVersion` in app.js): status.json
  `build` = version + commit; the page keeps the first it saw and on another
  one reloads itself — not while Settings are unsaved, a dialog, the tour or
  the restart overlay is open, the audio plays or a text field has the focus:
  then the bar `#newver` offers Reload and the page takes it once that is
  over (unsaved Settings only by the button). The page's files go out
  `Cache-Control: no-cache` (`serve_static`), and the reload is Ctrl-F5's
  (2026-12-11, Dan: a plain one did not get the new files): `web/hardreload.js`
  (`skHardReload`) fetches every file of the page — resource timing, the tags,
  app.js's `HARD_EXTRA` workers, worklets and weights (a new one of those goes
  into that list) — with `cache: 'reload'`, then reloads. The server's page
  does the same on a new `/api/stations` version (`newVersion` in
  server-app.js, not while a field has the focus or a palette is open), its
  manager page once an update answers with the new version (admin.js).
- **The shared IQ** (2026-12-19, Dan: "sdílet vstupní IQ data ze SDR
  dalším uživatelům v síti … chovat stejně jako samotné SDR … dej pozor na
  konzistenci dat"; branch `share`; `src/headless/p1share.c`, the wire
  `rp/agent/p1_wire.h`, `docs/SHARE.md`): `[share]` (off by default) makes
  this PC a Red Pitaya on UDP 1024 — HPSDR P1 exactly as Pavel's server
  (discovery bytes, EP2 incl. odd C0/RX8/ADC word 0x1C, EP6 with his C&C
  cycle; RF-inverted: I, −Q negated then clamped). Dan's picks: P1 only,
  a receiver anywhere in a band (a band's centre at its rate = the
  board's bytes, `pass`; else the virtual DDC, next bullet), IN1 and IN2
  (both on a phased band, never Φ), several programs (LAN only, fixed
  127/10/172.16/192.168/169.254), `default_input` for a program that sends
  no ADC word (HermesIntf, Thetis, SDR Console), fpga-hot wins. F0 (the
  client): an IonoSpotter's discovery (SKRP) gets busy + `SKSH` (state,
  the instance's nonce, version) — never its own share, `host=auto` never
  takes one (said once), rp_manage refuses one, the ADC word sent to it,
  `--find-radios`/probe `host[:port]`. The tap is right after
  `skim_rec_push2` (the [record] samples): a lock-free ring a band (both
  inputs, a seqlock), nobody taking = one pointer read. Each program its
  own clock (D 250 / 400 ms phased, pulled ±500 ppm), one cursor a
  (program, band); holes zeros, late frames skipped, each frame once
  (`data_hi`), lost ones re-anchored, a stalled thread skips packets;
  `IP_PKTINFO` (from the address sent to), GSO. Programs by (address,
  port): 4 / 2 an address / 200 Mb/s; a sign of life = ICMP 10 s, or 5 s
  silent for an IonoSpotter (SKSH keep-alive) or an EP2-all-along program;
  **resume over a restart** from `<state>/ionospotter/share-clients.tsv`
  (≤ 5 min, the seq on by the time away; a UDP handoff was rejected — the
  AppImage keeps fd copies); a band taken stays on past schedule, idle and
  the CPU guard, not fpga-hot. Settings → Receiver → Share the IQ (band ×
  IN1/IN2 → the hidden `share.bands`, kept in step with the bands' table;
  the programs now, Stop = `POST /api/share stop=`), status.json `share`
  (LAN; addresses for the manager; null outside), Details "shared IQ".
  Gates `p1-share` (module, raw sockets; `--client` = a raw program),
  `p1-share-e2e` (the probe through the share = [record] byte for byte, a
  second IonoSpotter, host=auto, a raw program over the page's restart,
  Stop), `config`. Its live check (SkimSrv on hra3, all 8 × 96 kHz;
  another IonoSpotter phasing over it) left undone — closed 2026-12-23
  (Dan: the gates are enough; SHARE.md "The live check").
- **The shared IQ's virtual DDC** (F2, 2026-12-19, Dan: "pokračuj F2 –
  virtuální DDC"; `src/headless/p1ddc.c`, SHARE.md "The virtual DDC"): a
  receiver off its band's centre or rate, overlap-save in the frequency
  domain — a frame of nf band samples on the band's absolute index, one
  FFT a (program, band, input) × the band's edge (WDSP fir_bandpass BH4,
  381 taps: flat to 0.45, −102 dB from 0.47 of the band's rate — the
  board's slope never reaches a program); a receiver the bins moved by
  round((F − Cb)·nf/rb), NEVER around the circle (the band's other edge
  would come in), × its own filter (301 taps at its rate: flat to 0.474,
  −102 dB at 0.5), cut to m = nf·rc/rb bins (nothing folds), an IFFT of m,
  the phase from the absolute index (whole numbers mod rc and m, then a
  phasor) — zero-phase kernels: no delay beside a pass-through, IN1/IN2 and
  two receivers in step over retunes; its filter on the band's bins (≤ rb/2nf
  off). A DDC group's cursor in the client's samples, its reach the ring's
  whole frames; a group of pass-throughs alone unchanged (equal rates: the
  same numbers — a receiver leaving the centre moves no cursor); frames
  computed when a packet needs them and kept (a resend = the same bytes).
  Plans made once a pair of rates before the thread (never in it). A new
  DDC receiver only while the thread (measured) + all DDC work (p1ddc's
  units × ns learnt, 1 ns prior; hra3 0.35) ≤ 0.8 core and no guard holds
  a decoder off: `thermal` (the CPU's), `cpu` (v4's load) — zeros, tried
  every 2 s, running ones stay, a pass-through always. Measured: a stream
  ≤ 0.41 %, a receiver ≤ 0.42 % of a core (SkimSrv's 8 × 96 k from 192 k
  bands ≈ 1.2 %); exact to −145 dB on float input, −133 dB through the
  wire (int24). Gates `p1-ddc` (16 rate pairs: tones vs the filters'
  response, wrap/edge/alias, delay 0, A/B over retunes, frame 2^26, cost),
  `p1-share` (the DDC through the wire, thermal/cpu refusals).
- **Phasing over a share, its history** (F3, 2026-12-19, Dan: "pokračuj
  F3"; SHARE.md "Phasing over a share", "The history"): an IonoSpotter with
  a phased band sets `P1W_START_F_STAMP` (0x02) in its SKSH start; the
  share writes the agent's marked-stream C&C into that client's packets
  (`p1w_ep6_stamp`: 0x78 epoch idx[47:32] flags 0 / 0x80 idx[31:0]) — idx
  = the client's sample count (64-bit, + a packet's samples, + k of them
  for a stall's k skipped packets), the epoch a byte up at each start and
  new layout (idx from 0), kept over a restart in share-clients.tsv
  (fields 17, 18; next process epoch + 1, idx 0). Any other program keeps
  Pavel's cycle. A share is one address: `source_hpsdr_p1.c` `layout()`
  puts IP B's receivers (ip=ab, ip=b) on IP A when the host started on is
  a share (whole bands, 8 at most, one rate; the rest stays on IP B with
  no IQ, logged — never IP B from elsewhere beside a share, `[rp] b_host`
  included: a second stream counts another clock's epochs and indexes, and
  the pairer paired them, samples not simultaneous — caught by the gate)
  — the board's layout byte for byte otherwise; status
  "(the share sends no stamps)" for one that does not. status.json share
  client `stamped`, the table "· phasing". **The history**
  (`src/headless/share_hist.c`, whist.c's rings, one file
  `<state>/ionospotter/share-hist.bin` ~2 MB, every 10 min + at the end):
  `skim_hd_share_minute()` — clients, rx (the most at once), mbps, zeros
  %, late % (the worst minute), cpu, ddc (% of a core) — stats.json
  `share` (the LAN and the manager), Statistics → Shared IQ (programs and
  receivers; CPU stacked DDC/rest + Mb/s; zeros and late while any). Gates
  `p1-share` (stamps, the minute, the rings), `p1-share-e2e` (B's 40m
  `in=12` and `ip=ab` over A's share: paired, stamped, |γ|² 0.99; IP A
  full + b_host naming the share: one client, 40m on IN1 alone).
- **Fast RX** (2026-12-07, Dan; branch fastrx; `docs/FASTRX.md`): four
  low-latency receivers on an alternative bitstream
  (`ionospotter_rp_122_88_fast` = 16 slots + 4 fast receivers — NOT built
  yet, its registers fixed in FASTRX.md): one DDS on IN1 and IN2, 12 kHz,
  y = ca·A + cb·B in the FPGA; agent 0.8 sets the weights 20×/s from
  256-point spectra (gain: MRC/MVDR by the noise outside the passband,
  guard 1 dB; null: the passband's minor eigenvector; fixed; A; B —
  `src/engine/phase2x2.h`, shared with combiner.c), sends y as SKRX (1 ms a
  datagram) + SKRM meters; SKRC 5/6; `--sim-skrf-fast`. `rp_stream` hands
  them on from its receive thread (no BLOCK 2048), `src/headless/fastrx.c` →
  `/ws/fastrx` (packets v6, G_PRIORITY_HIGH, no Nagle), one socket one
  receiver, off on the board once given back; `[fastrx] enabled`, `access =
  manager | lan | visitors` (Dan: default lan; not enough = refused, never a
  band cut). `web/rx.html` (menu Fast RX ↗, DX cluster ⚡ on CW/RTTY):
  `rx-dsp.js` in an AudioWorklet — jitter buffer from the arrivals' spread,
  sinc resampler, Butterworth 4 (CW) / Chebyshev 8 (SSB, AM), CW 250 Hz
  3.8 ms, SSB 0.8 ms. Delay ~22–35 ms + sound card vs the waterfall's
  110–260 (FASTRX.md's table: the waterfall's time is BLOCK 2048, the STFT,
  the FIR, NetEq — not the FPGA). Gates `fastrx`, `rx-dsp` (node). The FPGA
  block (`hdl/skr_fast.v`, `skr_fast_coef.v` from `filters/fast_hb.py`,
  `skr_pack` FAST, project `ionospotter_rp_122_88_fast`) built 2026-12-08 on
  hra3 (Vivado 2025.2 in ~/Xilinx, no root: libtinfo5, libpixman and an
  en_US.UTF-8 locale beside it, build.sh/run.sh find them): WNS +0.041 ns,
  slices 95 %; `fpga/sim/run.sh skr_fast_tb`. `[rp] stream=skrs-fast` (16
  slots) = Settings → Stream's third choice, Install puts the fast .bit
  (`--redpitaya install-fpga-fast`, gate rp-manage). Not done: a live check.
  Live on hra3 since 0.13.x; Dan's round 2026-12-08 (FASTRX.md "The page's
  shape", "The delay seen on the page"): a popup of its own (`openFastRx`
  in app.js — the https port from an http page), compact, the waterfall's
  S-meter with a row an antenna (on one noise floor since 2026-12-09) and phasing's gain as a green mark, a short
  waterfall, the CW/RTTY/JTTY palettes docked (rx.js's `Wf` stand-in, an
  8 kHz feed at a 600 Hz tone). The 100-ms stall every 10 s was
  `rp_manage`'s ssh forked by GSubprocess: it runs by clone(CLONE_VFORK)
  now (`skim_hd_spawn_run`, helper_run.c) — never start a program from
  the big process with GSubprocess's fork on a timer. **Off is off** (Dan,
  2026-12-08): the fast variant ran 4–7 °C hotter than the 24-slot one on
  the same bands — its half-bands computed all 16 streams with nobody
  listening; since bitstream 0.7 (`skr_fast.v` `smask`/`rmask`/`rlast`,
  testbench: none on = no write, read or word) a receiver that is off is
  never written or read and none on = the block stands; a fast 0.6 on the
  board shows "old — reinstall" (`bit_version`). On the air the FPGA came
  back to the 24-slot one's temperature (a day's median 77.8–79.1 °C vs
  77.3; FASTRX.md, closed 2026-12-23).
- **The extractor's calls in the palettes** (0.14.0, 2026-12-08, Dan):
  `web/spotcalls.js` (`SkCalls`) — /api/spots of 30 min by mode, every
  10 s only while a CW/RTTY/JTTY palette is open; a word that is a spotted
  call of that mode gets `.sk-call` (the call colour, bold): CW in
  cw-palette.js (`wordEnd`/`remark`), RTTY on the merged line's call box
  (`rt-call sk-call`, rtty-tape.js), JTTY as a class on WIFILT's
  `.jtty-tok` spans (the vendored files untouched). CW: a CQ not in a CQ
  run opens its own line; RTTY's tape is time-aligned — no forced line.
- **The RTTY palette's merge** (2026-12-11, Dan: "automatický merge pod
  RTTY dekodéry … zvýraznění a oddělení značek … za každý řádek %"):
  four decoders on the palette's audio — D DeepRTTY, C WIFILT's classic,
  A and B = IonoTTY's (Jan OK2ZAW, GPL-3.0-or-later, c5d6a1c; a JS port
  of core/rtty_dec.c + front.c, itself a port of our decode_rtty.c —
  `web/ionotty/rtty-dec.js`, byte-identical characters and confidence
  with the C build, VENDOR.md) — each a switch in ⚙ (one stays on);
  `web/rtty-merge.js` (`RttyMerge`) puts their characters into slots on
  one clock (the audio sample; DeepRTTY's −756, the classic's −100 —
  `DEEP_T`/`CLASSIC_T`, measured), votes each slot by calibrated
  log-likelihoods (per decoder: accuracy by certainty, by its neighbours'
  certainty, its silence — counted only where it has delivered), the
  classical three as one witness (max + BETA 0.45 × the rest, × GAMMA
  0.35), a known call (SkCalls, or the merged text twice) taken whole
  from one decoder, final once the slowest decoder passed (each one's
  measured lag, 60 s window; DeepRTTY's floor from its compute time,
  `setLag`); `web/rtty-tape.js` (`RttyTape`) — since 2026-12-12 (Dan:
  "4 dekodéry jako 4 sloupce a pod nimi sum jako okénko přes všechny
  čtyři") a column a decoder (rows time-aligned across the columns:
  `layout()` at one column's width; a row's share in its tip, the
  column's head its share since tuning + "· only"), amber where not
  taken, and under them the window Σ as wide as all (provisional grey,
  calls boxed); the palette opens 640 × 420 with DEC; DEC off = Σ alone,
  CLEAN = Σ as running text. WIFILT's rtty-rxlog.js
  left. Measured on synthetic RTTY (42 runs, AWGN, flat and selective
  fading; `tests/rtty-synth.js`, `tests/rtty-merge-run.js`): merged
  CER 18.2 % = DeepRTTY 18.2 % (classic 46.5, A 48.6, B 48.8; without
  Deep merged 44.0 %) — DeepRTTY reads all the others do, the merge gains
  speed and a reading while Deep is off; on air not measured yet. The
  shares (2026-12-13, Dan: DeepRTTY stood at 100 % for good with visibly
  less text) are against the OTHER decoders' vote without the decoder
  (`s.lo`, `voteAll` in rtty-merge.js), never against the merge, which
  follows DeepRTTY. A line feed is a character ('\n'; A/B print a space
  for it, `same()` = one reading, the LF wins the tie): a new row in the
  columns and Σ, a new line in CLEAN — on by default since then
  (`[rtty_palette] clean` TRUE). Gate
  `rtty-merge` (node): A/B vs the C build (tests/rtty-merge/ionotty-c.txt),
  the vote on made-up characters, audio (merged ≤ best + 2 characters).
- **JTTY in the browser** (0.14.0, 2026-12-08, Dan): the JTTY palette's
  pill HERE (default, localStorage `skjtty` src) | STATION (/api/jtty as
  before). HERE = WIFILT's JS port of the same WSJT-X receiver
  (`web/jtty/jtty-modem.js`, `jtty-codec.js`, `jtty-rx.js` — copied
  unchanged, VENDOR.md) in a Web Worker on 8 kHz USB audio: the waterfall
  (`Wf.jttyListen` — the audio on the dial, usb 2700, the passband list
  locked; `jp()` after `apal()`: CW/RTTY close it and it closes them; every
  packet with its ts, a jump = `gap`) or Fast RX (`RxDsp.feed(1650, 1400,
  1650)` in rx-dsp.js: IQ → USB audio; the palette's dial = Fast RX's own
  frequency, `openHere`, follows the tuning 0.4 s after it rests). Gate
  `jtty-browser` (node): sjtty → the waterfall's µ-law 8 kHz and Fast RX's
  IQ through RxDsp.feed → the message back whole.
- **The offline card's words** (0.14.0, Dan): `[page] offline_text` (as
  banner_text: ≤ 600 characters, lines kept; Settings → Station → The
  page), status.json `offline_text` for everyone, the page keeps it in
  localStorage `skofftxt` for when the whole spotter is down
  (`offlineNote` in app.js).
- **Settings → Receiver → Red Pitaya, four steps and Install** (0.14.0,
  2026-12-08, Dan: "nemá tápat, má se to stát samo"): Stream moved into
  the board's tile (`#rp-card`, `.rp-steps`: 1 connect, 2 stream, 3
  install, 4 save); `rpGo` in app.js runs them — connect (no key yet: once
  more with the typed password or `changeme`), install when not
  `rpUpToDate` (fpga + SHA-256 of agent and bitstream: rp_manage's probe
  reads the card's `sha_agent`/`sha_bit`/`sha_bit_fast`, /api/redpitaya
  `agent_sha`/`bit_sha`/`bit_fast_sha` of this build — gate rp-manage),
  then the form's own Save (summary, restart). Each step's state in its
  row (`rpStep`), each its own button. The guide's install
  (`wzInstallFpga`) is unchanged.
- **The header** (0.14.0, Dan): no lost %, no CW engine (in
  Statistics, Details, About); **OPs** = the page's windows open now —
  web.c `online_note` (status.json `ops`: distinct X-Sk-Seat + address
  that asked status.json in 15 s), the server's `/api/stations` `ops` (an
  id a window, 25 s) + `telnet`; after OPs the version, `v0.15.1`
  (`.hdr-ver`, 2026-12-11, Dan — on the server's page it left the title's
  side). **The server's page shares the station's
  UI** (web-server/server.gresource.xml: app.css, map.js, cont.js,
  dxc.js are web/'s own files) — a change there reaches it by itself; a
  change to what both headers show is made in both (server-app.js
  renderStations, app.js renderStatus).
- **The server's manager updates it** (2026-12-10, Dan): admin.html's
  Check now / Install now / Back to … over `POST /api/admin/update`
  (admin.c `post_update` → server_main `admin_update` →
  `skim_hd_updater_action`), waits for the restart with the new version;
  gate `server-mock`. Its **note** (2026-12-11, Dan): admin.html's Note →
  `POST /api/admin/note` → `<state>/note.ini`; while on, `/api/stations`
  `note` → the public page's `#srv-note` strip under the top bar (the
  `.unsaved` amber), × remembers that text (localStorage `sknote`); gates
  `server-mock`, `server-page`.
- **HTTPS** (0.14.0, 2026-12-08, Dan): `[status] https_port` (default
  8443, 0 = off) = the same page over TLS on a second port, the same
  limits and rules (`skim_hd_web_listen_tls`, `incoming()` in web.c: the
  handshake async, then libsoup's accept); `https_cert`/`https_key` a PEM
  pair of one's own, else a self-signed one made once by openssl into
  `<state>/ionospotter/tls/` (`tls_cert.c`; the SHA-256 in the log). Why: a
  secure context for the LAN's browsers (AudioWorklet). Needs
  glib-networking (install.sh); without it the log says so and http alone
  serves. Gate `https`; WEB-SECURITY.md "HTTPS".
- **The skimmer's own FPGA** (`docs/FPGA.md`, branch fpga 2026-11-27):
  `fpga/` (red-pitaya-notes' build, pinned; `fpga/build.sh`, Vivado 2025.2
  on hra3 in ~/Xilinx since 2026-12-07, niced beside the live service —
  hra2 with the service stopped before; FPGA.md's end) builds
  `ionospotter_rp_122_88`: 24 slots,
  each its own input, frequency and rate, two CICs + time-shared FIR and
  half-bands at unity gain, a DMA ring, a hardware index in every word,
  ADC peaks/clips (0.5: no DAC, a 16-bit mixer into a 3-stage CIC, an
  unused slot's DDS held — it ran the Zynq past 85 °C: FPGA.md "Heat").
  Agent 0.6 (`--fpga auto|stock|skrf`, `--sim-skrf`) serves P1 on its
  slots and SKRS (`src/engine/rp_stream.c`: recvmmsg + 4 work threads;
  `[rp] stream=skrs`, a band's `rate=`). A band the skimmer does not use
  costs the board nothing (Dan, 2026-11-27): `bands_in_use()` (a decoder
  running, an FT8/JS8/WSPR dial, a waterfall viewer, a worker, a
  recording) → the source → SKRC 4, the slot off. A band's schedule
  (`[schedule]`, `utc=` of before) pauses it outside the window ("schedule"); `[thermal] fpga_limit_c` (82)
  is the thermal guard once more on the board's FPGA reading (a second
  governor, "fpga-hot"; the guards skip a band the other has off; a
  band back at limit − max(drop, 1 °C) − `fpga_restore_margin_c` (1) —
  `min_drop_c`, 2026-12-09: with the CPU's 5 + 3 two bands stayed off a
  whole night at 77–79 °C);
  `[idle]` (Settings → System → Closed bands, off by default) parks a band without
  a spot for after_min (60), tested every 30 min for 5 ("idle").
  Statistics → Red Pitaya shows each band's slots on/off (`rp_bands`) and
  the board's restarts as ↻ on its temperature chart (stats `rp_boot`: its
  uptime fell, or both IPs silent ≥ 90 s and back — 2026-12-02, four in four
  days, nothing in its temperature, load or traffic before them).
  The PC needs `net.core.rmem_max` ≥ 8 MB (16 MB in
  /etc/sysctl.d; `--install-service` offers it, the page warns locally). Settings → Receiver → Red Pitaya installs it
  (the .bit in `fpga/bin/`, shipped like the agent; `--redpitaya
  install-fpga|install-stock`); Statistics shows the ADC peaks and clips.
- **The boards** (2026-12-11, Dan; released in v0.16.0; `docs/BOARDS.md`):
  besides the STEMlab 122.88-16, the **STEMlab 125-14** (Zynq-7010, and the
  Z7020) and the **TRX-duo** (Red Pitaya-compatible: Zynq-7010, 16-bit ADC,
  125 MHz). One table, `rp/agent/boards.h` (`sk_boards[]`, header-only,
  shared by the agent and the PC; `src/headless/rp_boards.c` its JSON): key,
  name, Zynq, ADC clock and bits, the stock receiver (122-16 Pavel's two-IP
  P1 ≤ 384 k; 125-14 and TRX-duo a 125-MHz P1, one IP, 8 receivers,
  ≤ 192 k — Franco Venturi K4VZ's port on the TRX-duo; the Z7020 none), the
  bitstream's slots (24 / 8 / 24 / 8), the fast variant (`fast_slots`:
  16 + 4 on the 122-16 and the Z7020, the 4 Fast RX ALONE on the Zynq-7010s —
  4 + 4 did not fit; IonoSpotter then runs with no band: empty [bands] OK with
  `stream=skrs-fast`, an SKRS session of n = 0), 
  `fs_dbm` (the S-meter's full scale: +10, the TRX-duo −2 — none measured).
  The board is found from the Zynq's IDCODE + the EEPROM's `hw_rev`
  (TRX-duo = 7z010 without one, or with a 125-14's — Dan's holds
  `STEM_125-14_v1.1` — and fventuri's `*_trx_duo` apps on the card, why
  `image`; its hostname is no proof), the agent (0.10)
  says it in the discovery (SKRP 0x24–0x29) and checks the bitstream's
  board word (sts[8], bit_version 0.8); `[rp] board` (auto | key) names
  it — named, config.c refuses what the board cannot do
  (`skim_hd_config_board_misfit`), auto warns; status.json `rp_board`
  (from agent > config > probe > last, `<state>/rp/board`) + top-level
  `fs_dbm`. On a 125-MHz board's own receiver the agent only watches
  (monitor mode, start.sh.stock); fventuri's `/tmp/needs-reboot` blocks an
  install, never a remote reboot. The 125-MHz chain makes exact 768 kHz
  in the FPGA (CIC ÷5, ÷25, FIR 24/25, 4/5; `filters/chain125.py`, gate
  `fpga-chain125`); the 14-bit ADC is shifted to the 16-bit scale
  (`skr_align`). The page: Settings → Receiver → Board, slots/IPs/Stream/
  rate by the board (`boardNow`, `slotsMax`, `twoIps`, `stockName` in
  app.js), the S-meter = dBFS + `status.fs_dbm`; the setup guide's step
  "Which board is it?" (2026-12-14: a card a board from /api/config boards,
  found by the agent / probe / Detect it over SSH, the boards compared; the
  pick saved as [rp] board). **Bitstream 0.9** (2026-12-14): `skr_ctrl` stops
  the first CICs' input and resets 131 µs later — the Compilers' SRLs survive
  aresetn, and a reset mid-flow slipped the 125-MHz chain's slots at a sync.
  **Run on Dan's TRX-duo** (192.168.1.96, 2026-12-13/14): stock P1 and our
  bitstream (rates, orientation, slots, twins, PL switches), uninstall, the
  new-user install and a power cycle, Fast RX alone — BOARDS.md "Live
  checks". Not done: its level (`fs_dbm`) and IN1/IN2 coherence (need a
  generator and a splitter); its XADC never converts (DRP alive, every reading
  0, no FPGA temperature — hardware, 2026-12-14). `tools/rp-slot-check.sh` +
  `tools/skrf-check.c` check a bitstream's slots on a board; the skill
  `.claude/skills/ionospotter-board-check/` walks a 125-14 owner through the
  same (the report as an issue on ok1hra/ionospotter — issues and PRs are
  open there since 2026-12-23, Dan). Credits:
  Pavel Demin, Franco Venturi K4VZ (his email never published), Red Pitaya
  d.d. (trademarks nominative only); the TRX-duo's maker is not known —
  always "TRX-duo (Red Pitaya-compatible)", never "Red Pitaya TRX-duo".
- **The band × mode matrix** (2026-11-27 at Dan's request; Settings →
  Bands & modes → Modes and schedules, `drawMatrix` in app.js; since v0.11.2
  under a digital mode's tick stands how deep it decodes — FT8/FT4 Fast /
  Normal / Deep, JS8's submodes and "restarted" while its decoder is not
  kept running, WSPR Normal / Deep, with "×3" or "A·B" on a band on both
  antennas (`digDepth`; the button opens `#mx-pop-dig`, which writes the
  Decoders tab's own fields), and Phasing's method and "on both antennas"
  get an amber edge and "back to …" off their recommended setting,
  `recShow`; a setting that costs CPU as it stands carries a "CPU" mark and
  what it costs, and stays in sight without "advanced settings" — index.html
  `data-cost="VALUE=what;;…"` on the rate, the CW and RTTY engine, FT8's
  depth 3, JS8 not kept running, the digital modes merged; `costShow`, the
  matrix's engine and depth names in amber with it — Dan, 2026-12-05:
  "nastaveni, ktera maji negativni dopad na vykon maji byt zvyraznene"): a `[bands]` line
  names its modes — cw[:engine], rtty, ft8, ft4, js8, wspr, `none` (only
  received); `[schedule]` `<band>=` / `<band>.<mode>=` windows
  (`src/headless/schedule.c`: HHMM-HHMM, A..B with sunrise/sunset ±N[h],
  night/day/grayline; the sun from `[station] locator`'s 4 characters,
  NOAA's formulae; gate `schedule`); `utc=` is the band's schedule. Every
  mode a band decodes off = the band off (`sched_off`, slot off); a mode
  off = `mode_off` (paused_why "schedule", `skim_hd_ft8_pause`, JS8/WSPR
  not pushed). No digital token in any line = the old way (`[ft8]`/`[js8]`
  enabled + bands, `[wspr]` enabled → per band in config.c); the page keeps
  those keys in step when it saves. FT8/FT4/JS8/WSPR report under `[feed]
  call` and `[station] locator`[0..3] (the decoders' own call/locator keys
  are read and left). status.json `sun` {rise_min, set_min}, `sched_off`
  {band: ["band"|mode…]}; /api/config bands carry ft8/ft4/js8/wspr and
  `sched`. The default ini: every mode on every band. A new viewer's map:
  calls on (2026-12-06, Dan; skmap v4 turns them on once for a kept map). A portable call's DXCC is its shorter part (9A/OK1XYZ
  = Croatia; map.js `locate`, dxcc.c the same) — less what only says how it
  is operated or where in its own country: /P, /MM, /AM, /QRP, /digits
  anywhere (/4, /250), and after the first part any single character, /LH,
  three letters or more (2026-12-22, Dan: SM5U/K was the USA; K/SM5U is,
  SM5U/K is Sweden; /A, /B, /R had no country, /LH, /LGT Norway; M/ before
  a call is England now) and a digit with two letters or more that is no
  label (2026-12-24, Dan: America 250's W1AW/8MI was Japan by 8M, /4FL the
  Philippines, /1NH none; a prefix is a digit + ONE letter or ends in a
  digit; 3DA, eSwatini's label, stays). A label the call itself
  begins with outranks the alias's when it is not shorter, and the US
  territories go by their own prefix (AH/KH/NH/WH, KP/NP/WP; KH7 Hawaii,
  KH7K Kure, KG4 Guantanamo only with a 2-letter suffix) — 2026-12-15, Dan
  ("oprav KH6 a KP4"): IP-rotator's aliases ("K", "F", "VK", "PY", "YU"'s
  "4O") had made 62 of the 342 DXCCs unreachable (KH6 → USA, FG → France,
  VK9N → Australia, 4O → Serbia…); the vendored alias file is unchanged,
  dxcc.c's `LOCATE_REV` is in its signature (the spot database's continents
  made again).
- **Where each mode goes** (2026-11-28 at Dan's request; Settings → Spots out →
  Where the spots go, `drawRoutes` in app.js): `[feed] telnet=`, `rbn=`,
  `pskreporter=`, `wsprnet=`, `archive=` — mode names (CW, RTTY, FT8, FT4,
  JS8, WSPR), `none` = nothing, blank = the default; what each can take is
  `SKIM_HD_TO_CAN` (RBN port CW/RTTY, WSPRnet WSPR, telnet, archive and
  PSK Reporter every mode — its default FT8/FT4/JS8, OHF since 2026-12-18,
  JTTY since 2026-12-20 (the default ini names them all); its CW/RTTY
  are the feed tap's spots of our own pipelines and workers, never a peer's
  (`spot_peer`), WSPR from `wspr_spot`, OHF from ohf.c's `report`, JTTY from
  `jtty_spot`, `cfg.pskr_more`; 2026-11-30, Dan). A key left out takes the switches of
  before (`[feed] rtty`, `[ft8]`/`[js8]` `feed`/`upload`, `[wspr]
  upload`; an upload never asked about = on), the page writes both in step
  and the new keys win; cfg.route[] as wanted, the old booleans derived. The
  telnet feed and the RBN port are `SkimRbnFeed`s with a mode mask
  (`skim_rbn_feed_set_modes`): it stops the line only — the tap (page,
  archive, hub) and the relay see every spot, so RTTY now always reaches
  the feed object; the archive filters in `spot_log_add`, PSK Reporter in
  ft8_spot/js8_spot. An upload without [feed] call and [station] locator
  is no longer a config error: nothing is sent, `upload_no_station`, the
  log and the page say so. Gates `config`, `rbn-feed`.
- **The RBN Aggregator's port speaks CW Skimmer Server's login** (2026-12-19,
  Dan; branch `rbn-banner`): the Aggregator 6.7, run under Wine against the
  `[rbn]` port, stalled at our own greeting — it never sent SETT nor signed
  in. It registers the node from SkimSrv's banner ("Welcome to the Skimmer
  Server Telnet cluster port!" / "Skimmer Server IonoSpotter-X.Y.Z is
  operated by NAME, CALL" / "in QTH (GRID)" / "Please enter your
  callsign:") and waits for "CALL de SKIMMER YYYY-MM-DD HH:MMZ CwSkimmer >"
  after the login and after SETT (`skim_rbn_feed_set_banner`, the `[rbn]`
  port only — the telnet feed keeps its own words); its id.php then carries
  skimVersion "IonoSpotter-X.Y.Z" (never posing as SkimSrv), skimName,
  skimQth, skimGrid. `[rbn] name` (blank = the call, no comma), `qth` (blank
  = none, sent as "in  (GRID)" — the Aggregator refuses "in (GRID)" and
  "in GRID"), ASCII ≤ 40; `[station] locator` 6 characters (Dan: whole, to
  the RBN's node list) — a 4-character one only warns (the Aggregator sent
  it). SETT's level (the RBN's skimValLevel, "normal" on its node list) is
  the extractor most CW bands decode with — `v2.1` by default, "text"
  without the evidence extractor — or `[rbn] level` as it is (2026-12-19,
  Dan; `rbn_level`/`sett_refresh` in headless_main.c, a minute's look);
  the Aggregator passes any one word on, how the RBN takes it is not known
  (`level=Normal` = as before; RBN.md "The level"). Its password line is
  ignored. Tried live against the real Aggregator
  in rootless podman on hra3 (debian:13 + wine32 + Wine
  Mono 9.4.0, RBN's hosts pointed at a local stand-in): login, SETT,
  id.php, spots parsed and passed its filters; s.php needs RBN's real
  id.php reply (an empty one: no upload; a made-up one: a NullReference),
  not seen offline. Gates `rbn-feed`, `config`. **Its spot lines are
  SkimSrv's layout** (2026-12-19, Dan; branch `rbn-line`): live, the
  Aggregator expects the SNR, dB, the speed and its unit right after the
  call (SkimSrv's line has no mode word; by column or by word, not known):
  from the telnet feed's line (`… HB9CVQ       CW    38 dB  30 WPM  CQ
  2222Z`) it sent the RBN "CW" for the SNR, "dB" for the speed, mode code
  18 — 214 spots shown as OTHER, 0 dB, no speed (21:15–21:24Z). The
  `[rbn]` port (banner on) writes `DX de %-9s %s  %-13s%4.0f dB  %2.0f
  WPM|BPS  %-14sHHMMZ` with CQ — no mode word, the SNR ending in column 42,
  the speed in 49, its unit at 51 (the Aggregator takes the mode from it:
  code 1 CW, 11 RTTY), CQ at 56, the time at 70, byte for byte
  skimmer-compare's recorded SkimSrv line (gate `rbn-feed`); the telnet
  feed keeps the cluster line with the mode; `[peers]` reads a line
  without a mode word by its unit (BPS = RTTY; gate `peers`). Until a
  build with it runs on hra3, a relay script beside the Aggregator
  rewrites the lines between the port and the Aggregator (a line already
  in SkimSrv's layout passes unchanged). docs/RBN.md "The spot line".
  **Our own spots come back from the RBN** under OK1HRA (as CW Skimmer
  Server's did, on the same antennas, in the archives of 2026-10…12): every
  reader of RBN spots leaves out OK1HRA* — extcmp and ppm_rbn (`[feed]
  call` up to its '-': OK1ABC-1 is "DX de OK1ABC-1-#:"; ppm_rbn compared
  the whole call until 2026-12-19), skimmer-compare (`[rbn] exclude`),
  rbn_index.py, known.py, and since 2026-12-19 `--skip` (default OK1HRA)
  in rtty_referee.py, callev-cal.py, callev-rbn-quick.py; a new one does
  the same. **The link to the RBN** (2026-12-20, Dan): status.json `rbn.call`
  = the call a client logged in with on the `[rbn]` port — the one that
  asked SKIMMER/SETT (the Aggregator does), else the first; only a login
  that looks like a call (it goes public); null with nobody on or `[feed]
  rbn` sending no mode (`skim_rbn_feed_login_call`) — and Status links
  `beta.reversebeacon.net/main.php?max_age=10,hours&rows=100&spotter_call=
  <call>&hide=distance_mi,grid,type,speed,time` beside the WSPR and PSK
  Reporter links (`#rbn-link`); the Aggregator's call is its node on the
  RBN (id.php `skimCall`), not `[feed] call`. Gates `rbn-feed`,
  `headless-mock`. What the RBN takes (looked up the same day): CW, RTTY
  (port 7000, from SkimSrv-style lines; PSK31/PSK63 there too, one node,
  the Aggregator maps "31/63/125 BPSK"), FT8 and FT4 (port 7001/7002, only
  through the Aggregator's FT# tab = WSJT-X's UDP messages, up to 33
  sources, CQ and "call call report" as CQ) — nothing else. **FT8/FT4 to
  the RBN** (2026-12-20, Dan: "ano, udělej FT8/FT4 do RBN";
  `src/headless/wsjtx_udp.c`, RBN.md "FT8 and FT4", gate `wsjtx-udp`):
  `[feed] rbn` takes FT8/FT4 (off by default: 2237+ are WSJT-X's ports,
  JTAlert/GridTracker may hold them on the Aggregator's PC; the port's own lines stay
  CW/RTTY — `skim_rbn_feed_set_modes` gets those two only), ft8.c's `msgs`
  (every clean message with a whole sender, before the fold, a message once
  when merged, the hub's injected too) → `ft8_rbn` ([filter]) → WSJT-X's
  Heartbeat/Status/Decode (schema 2, byte for byte what Aggregator 6.7
  took): **a dial a port** — `[rbn] ft_port` (2237) + its index, the dials
  by frequency (status.json `rbn.ft.dials`, the RBN tile lists them; the
  FT# tab's sources 11–21 default to 2237–2247) — to the Aggregator's
  login address (`skim_rbn_feed_login_ip`, ::ffff: unmapped) or `[rbn]
  ft_host`; only what it spots (`skim_wsjtx_aggregator_spots`: "CQ …",
  "<call> <call> R-07" — tried: a bare report, grid, RR73 dropped), 30 ms
  apart (`SKIM_WSJTX_GAP_US`). Why a port a dial: the Aggregator takes a
  Status at once and its Decodes from a queue — one source, dials taking
  turns, the 20 m golden hour replayed 2 ms apart put 13 of 128 spots at
  the other dial and lost 26 of 109 CQ callers; 30 ms: none. Its spot =
  the Status' dial (DF apart), once a call, source and 10 min, any band
  (SETT's ranges do not filter it). Tried under Wine in a copy beside the
  live one (`~/aggtest`, `--network none`, an id.php stand-in);
  `ionospotter-ft8-replay --wsjtx HOST:PORT` is the bench. Not seen on
  the RBN yet: hra3's live Aggregator needs those UDP ports published and
  its FT# sources ticked.
- **Settings → Receiver (the Red Pitaya), the guide, the clock** (2026-11-27, Dan's test
  rounds): Stream = Original from Pavel Demin (P1) | IonoSpotter's own
  bitstream (SKRS; "Decoder bitstream" until 2026-12-04); Inputs = Custom | Split (`rp.mode` p1 | extended); *Install the
  agent* takes the bitstream Stream asks for (fpga=ionospotter|stock) and the tab
  warns when the board runs another. The board's diagram (`boardSvg` in
  app.js, in Receiver and Bands & modes): antennas in their input's colour, a cell
  a receiver/slot in its band's colour with the input's stripe, Φ joining a
  phased band's cells, the IPs and who takes them (another program holding
  IP B = phasing on IN1 alone, also "⚠ Φ off" in Bands and on Status); an
  IP this decoder leaves to another program (or free) is fed by a dashed
  line from the input its receivers take (`otherInputs`: Split → IN2 on B,
  else the agent's `sel=`, else Pavel's start.sh = IN1 on both IPs). The
  setup guide (`wzOpen`/`wzPlan`/`wzApply`/`wzFinish`): call/locator first (2026-12-05), source, antennas + phasing,
  board shared or not, the receiver (Pavel Demin's P1 or the decoder's
  bitstream SKRS — asked since 2026-11-30, Dan; SKRS only with the board
  not shared; a bitstream other than the board's is installed by the guide
  itself at its end — connect with the root password if needed, then
  install, `wzFpga`/`wzInstallFpga`, 2026-12-04), bands + width
  (SKRS: each band as wide as its CW + digital part, `WZ_FIT` from
  FPGA.md, the centre from the band's low edge — or one width), modes +
  CW engine (a new spotter: v4.1 DeepCW), the IonoSpotter Server (2026-12-09,
  Dan: a step of its own, `WZ_SERVER` — never set up (no [server] url) = on,
  `wss://ionospotter.remoteqth.com/up`, name = the locator's square until
  typed, waterfall shared; viewers and kbps from Measure the connection in
  the step (`wzSrvCap`); set up = the config's values;
  a worker (`hub`) skips it; on 2026-12-09 that host still answered as a
  station — /up 404 — Dan: preset it anyway, the server goes there) → a plan (P1 shared: in=12 on IP A, max 4
  phased; P1 alone: ip=ab, max 8) → "Save and start" (the form filled, the
  bitstream install awaited, then the form's own submit: checks, the summary
  of what changes, the restart) or "review first" (the form, unsaved); "recommended" marks (`.rec`). The clock against the RBN
  (`src/headless/ppm_rbn.c`, /api/ppm, gate `ppm-rbn`): RBN telnet under
  [feed] call, pairs = same call ≤ 2 min and 1 kHz, trimmed mean → ppm to
  use (into host@ppm or clock_ppm); `SKIM_PPM_RBN_HOST=host:port` a
  stand-in. The FPGA thermal guard runs on SKRS only (on Pavel's bitstream
  a pause did not cool the board: 82.6 → 82.8 °C). The waterfall's RTTY,
  FT8, JS8 and WSPR buttons are always there (2026-11-30, Dan): a dial the
  skimmer does not decode opens with the view on its window and "not
  decoded" (`Wf.idleDials` from app.js's dial lists); JS8 and WSPR put the
  dial's window in the waterfall's left half and the palette in its right
  (`ft8Focus(d, true)`, `Wf.rightHalf`) — FT8 and JS8 as narrow as their
  longest message on one line (`Wf.palNeed`; JS8 up to 44 characters, a
  longer one wraps), only wider while open, not once resized by hand
  (2026-12-05, Dan); the WSPR palette
  (`web/wspr-palette.js`) lists `/api/wspr?dial=&since=` (3 h) as WSJT-X.
- **Each tile its switch** (2026-12-04, Dan: "není zřejmé, jak se zapíná"):
  `[access] enabled` (default on; off = no seats), `[archive] enabled` (on
  without a dir = `~/ionospotter-spots`), `[filter] call_enabled` (the DX
  filter and my call's busts), `bad_enabled`, `good_enabled` (the list and
  the file), `[hub] enabled`, `[peers] enabled`, `[status] console` (the
  terminal's line; the tile is "Web port and console"). Off keeps the values;
  without the key each reads as before (on while its value says so —
  config.c and the page's `DERIVED` in fillSettings, as `[record] enabled`);
  a tile off is dimmed (`data-tile`, `tileSwitches`). Gate `config`.
- **The MQTT value** (2026-12-22, Dan: "přidej do ionospoteru MQTT klienta
  - v settings se nastaví IP brokeru, topic a hodnota před (název) a za
  proměnnou, typicky °C - hodnota se zobrazí v horní liště před telnet";
  `[mqtt]` enabled (without it: on while a broker is named), broker
  (host[:port], 1883; mqtt:// dropped), topic (+/# checked by
  `skim_hd_mqtt_topic_bad`, inline in mqtt.h: config.c is in many gates),
  prefix, suffix (≤ 24 characters); a second value the same day (Dan:
  "pridej dalsi topic (at jsou dva) hodnoty v liste oddel svislitkem |"):
  topic2, prefix2, suffix2 (`SKIM_HD_MQTT_TOPICS` 2, config `mqtt_topic[2]`
  …; either topic alone is fine), both filters in one SUBSCRIBE (a filter
  once), a PUBLISH routed by `skim_hd_mqtt_topic_match` (3.1.1 4.7: +, #,
  a/# ↔ a, $ names), one filter refused = the other stays on (its value
  `refused`); Settings → Station → MQTT value;
  `src/headless/mqtt.c`): our own MQTT 3.1.1 subscriber over GIO, no
  library — its thread `skim-mqtt`, CONNECT clean session, SUBSCRIBE QoS 0
  (a broker's QoS 1/2 still acknowledged), PINGREQ after 30 s quiet
  (keep-alive 60), a broker silent 90 s, refused or gone tried again after
  2 … 60 s, a packet over 64 KiB skipped; the payload as text, ≤ 32
  characters (`skim_hd_mqtt_value_text`). No user name or password on
  purpose: the config text goes into analysis.db and the datalog. status.json
  `mqtt` {up, values: [{prefix, suffix, value, age_s}]} for everyone (after
  the address rule, as `feed_address`), + broker, state, error, since, msgs
  and each value's topic, from, msgs, refused for the manager; the header's
  `.hdr-mqtt` a value before telnet (label in the strip's capitals, value
  and unit as written, dimmed while not `up`, left out until one came),
  `renderMqtt` the tile's state. **The header's items** stand apart with a
  `|` (Dan, the same day: "CPU 19% 64°C | telnet 2 | OPs 5 | v0.18.1"):
  `HDR_SEP` in app.js (`.hdr-sep`, var(--faint)), the server's strip the
  same (server-app.js drawHead, its · gone; gate `server-page`). In `SKIM_HD_CLUSTER_KEEP` (a worker keeps
  its own). Gates `mqtt` (packets, filters, payloads; a stand-in broker:
  refusals, QoS 1, a too-big packet, keep-alive, silence, DISCONNECT),
  `config`, `headless-mock` (a Python stand-in broker).
- **The connection's speed** (2026-12-04, Dan; Settings → Visitors → Access
  → Measure the connection; `src/headless/speedtest.c`): M-Lab's ndt7 —
  locate API, a WebSocket download and upload (~10 s each, libsoup, its own
  thread; the upload's speed = the server's TCPInfo count), never Ookla
  (its terms forbid other clients); `/api/speedtest` GET/POST managers, the
  last result `<state>/speedtest.json`; the page fills Visitors in all =
  ¾ of the upload / 0.4 Mbit/s a window (and From one address 1 under 10),
  unsaved. M-Lab publishes each test with the PC's IP — the tile says so.
  `SKIM_NDT7_LOCATE` = the gate's stand-in; gate `speedtest`. **One number
  for everyone on the way** (2026-12-09, Dan: no cap fixed in the code):
  the same measurement fills `[server] kbps` (¾ of the upload); `[access]
  users`/`per_ip` go to the IonoSpotter Server in the uplink's hello and the
  server refuses a viewer over them itself; the station's relay counts no
  sockets (its viewers take the page's seats); `[server] viewers` read and
  dropped; the waterfall's 8 viewers, the server's 8 a station / 2 an address
  gone (SERVER.md "How many watch at once"). The guide's server step shows
  the numbers and has the button too (`wzSrvCap`, `.speed-run`).
- **The top bar** (2026-12-04, Dan): the logo or the call opens the logo's
  card (`#brand-card`, the sign-in's look, the tip's words); a click
  anywhere else on the bar but a link, button or the menu folds/unfolds the
  page's picture as the arrow (which sits right after the locator).
- **A low, wide window** (2026-12-22, Dan: "v extrémně nízkém a širokém
  okně (horní polovina full HD) … menu nad mapou pod mapu nebo do
  rozbalovacího menu v rohu mapy … zbytek vpravo na dva sloupce"; `stLayout`
  in app.js, `SkMap.compact` in map.js, MANUAL.md "A low, wide window"):
  where the normal map — its title and bar over a canvas 36 px narrower than
  its column — does not fit under the top bar and the lines over it (#whatis,
  the warnings), and the window holds a map of ≥ 260 px + the bands' column
  (600 px, wider to the ladder's measured min-content + 28 — hra3's was 676
  with the active decoders)
  + 828 px for the DX cluster (hra3's first look with phasing: 800),
  `.st-top.low`: the map as tall as that room (the page does not scroll); the
  age (#map-age) in its top left corner (`.map-tl`), the layers a menu top
  right (`.map-menu`, the VOACAP bar moved inside; closed it names HEAT /
  VOACAP), the count bottom right (`.mc-n`), the hover readout at the
  bottom; the DX cluster and the search in `#st-dx`; the map's split line
  gone (a dragged width comes back with the normal page). Then the same day
  (Dan: "pravý posuvník … každý se roluje zvlášť … vyhodit sloupec active
  decoders"): `.st-top.low` is the room's height (`--st-room`) and the page
  does not scroll — the bands' and the DX cluster's columns each scroll on
  their own (`overscroll-behavior: contain`), Details and the footer
  (`stDetails`; the footer only while Status shows) at the end of the bands'
  column, the ladder without the active decoders (`.act`, also while it is
  measured: `.no-act`), the to-top arrow on their line once either is
  scrolled, both back up; `#st-split2` between the bands and the DX cluster
  sets the bands' column (localStorage `ionospotter-ladw`, apart from
  `ionospotter-mapw`: a low window's width would have moved the normal
  map's and its decision; the ladder's narrowest ≤ it ≤ the DX cluster
  left 360 px; double click = the default); `#st-split` (left of the bands)
  sets the map there too (2026-12-22, Dan: "má smysl umožnit posouvat i
  levé vertikální rozhraní — teď jsem ve full-hd … mapa nejde zvětšit": the
  normal map dragged to 1100 px in a 1920×955 window turned it low, and the
  reservations left the map 468 px of a 931-px room) — `stLowMap`: 260 ≤ it
  ≤ the room's height and the width less the ladder's narrowest and the DX
  cluster's 360, the DX cluster giving way first (`stLadCol` of the map),
  `stLow.fit` still the window's decision, `stLow.map` the one drawn,
  localStorage `ionospotter-lowmapw` (never `ionospotter-mapw`, which
  decides low or not); the heat canvas in a scrolled
  column adds its scrollTop. Third round (Dan: "horní lišta zasouvací … jen
  v tomto úzkém setupu", "odkaz, který ji otevře znovu v novém okně bez
  menu"): on Status in a low window `body.hdr-fold` — the header fixed,
  translated up to an 8-px strip (`ST_LOW_STRIP`), unfolded over the page
  by :hover / :has(:focus-visible) (not a click's focus) / Unsaved / the
  tour, folding 0.4 s after; the footer's `#own-win` (`openOwnWindow`)
  opens the page as a popup named `ionospotter-page` — the first time the
  top half of the screen, then that window's own last place and size
  (localStorage `skownwin`, written by the popup; no link in it). Decided
  by the window alone (its size, the WHOLE top bar — whether the normal map
  fits; the room is the folded bar's —, the lines over the map, the
  ladder's narrowest without the active decoders; ResizeObserver on those)
  — never by the layout it makes or the line dragged, so it cannot flap.
  Fourth round (Dan: "v prostředním sloupci se lámou při zúžení módy …
  jako v mapě"): the ladder's legend in a low window is one button,
  `.lad-mm` (swatches in the bars' order, a left-out mode grey, "N
  hidden"; `.lad-legend` hidden — both under `.no-act` too, so the width
  measured is the same), its menu `.ladmm` in the body (as the eye menu:
  the ladder redraws every poll) a mode a line — the eye ON/OFF, only, ALL
  (`ladMmOpen`/`ladMmFill`: refilled only when it changes, the focus kept);
  closed by a click beside it, Esc, the bands' column scrolled, a resize,
  the low window's end, leaving Status.
  The server's page shares map.js and never calls compact.
- **Settings for a newcomer** (v0.9.1, 2026-11-27, Dan's picks A B C E G H
  I of a novice review): class `adv` marks the expert settings, hidden
  until "advanced settings" (`advApply`, localStorage `skadv`; hidden ones
  keep their values; a tab left empty hides); the guide opens by itself
  while `feed.call` is empty (and a manager's new page goes straight to
  Settings, once a browser tab; the offline card never covers Settings —
  2026-12-02); GET `/api/radios` (managers, a broadcast, 1 s
  on the main loop) behind Settings → Receiver → Find Red Pitayas and the
  guide's receiver step; a band ticked on with IP A full goes on IP B when the
  board has one (agent or b_host) and nothing else holds it (`b8Room`);
  `inlineWarn` puts a warning beside an upload/RBN without call or
  locator, a sun schedule without a locator, SKRS on Pavel's bitstream;
  the RTTY palette's ⚙ keeps its settings per browser over the
  [rtty_palette] defaults (Settings keeps open_on_spot only); CW v2 and
  DeepCW v1 are advanced choices (DeepCW v1 left every engine list on
  2026-12-02, Dan — never tested; the backend and `cw:deepcw` in a config
  still work). Since 2026-12-02 (Dan) each column of the band × mode matrix
  has its own switch (all bands on / off, half-checked when mixed); Spots
  out starts with Where the spots go; since 2026-12-05 (Dan) a band's
  antenna is one column — IN1, IN2, both — and for both the IP column picks
  one way (A · 2 receivers, B · 2 receivers, A + B · 1 on each), so the two
  ways of phasing cannot be mixed.
- **`meson test` = 120 gates** (DeepCW skips without the model, golden skips
  without its inputs in `/var/tmp/skimmer-iq/golden`; `ft8d` and `ft8` exist
  only with gfortran, `cw-palette-net`, `rtty-merge`, `neteq-js`, `link-js`, `fastrx`, `rx-dsp`, `wf-listen`, `server-page`, `jtty-browser`, `ohf-js`, `ohfd-js` and `ohf-browser` only with node, `js8` only with C++20 + Boost headers, `fpga-chain125` only with numpy). `headless-mock` runs
  the whole ionospotter on `[radio] type=mock` (no radio).
  **A gate leaves nothing in /tmp** (2026-12-16, Dan: "oprav úklid
  dočasných adresářů v gatech" — hra3's /tmp is a 15-GB tmpfs, the gates
  had left 126 MB): a C gate's directory comes from `skim_test_tmpdir`
  (`src/test_tmp.h`, removed whole at exit, passed or failed; gate
  `test-tmp`), a node gate's from `tests/test-tmp.js` (on "exit" — never a
  `finally` around `process.exit()`), a shell gate's has `trap … EXIT`;
  `SKIM_TEST_KEEP=1` keeps them to look at a failure. A full run with its
  own `TMPDIR` must leave it empty.
  **A gate's ports come from `gate_ports`** (2026-12-23, Dan: "napiš funkci
  pro volné porty a převeď gaty"; `tests/ports.sh` + `tests/gate_ports.py`,
  a C gate `src/test_ports.h` `skim_test_ports`; gate `gate-ports`): N
  consecutive ports nothing has bound (TCP/UDP, v4/v6), from 20000 below the
  kernel's ephemeral range, each held by an abstract unix socket
  `\0ionospotter-gate-port-P` until the gate's shell (its holder watches the
  PID) or the C process ends — so two gates in parallel never get the same
  port, nothing on the disk. One call a gate, the rest offsets; never a
  RANDOM base nor a port bound to 0 and let go (v0.18.4's CI lost hub-join to
  a web port another gate held; 11 gates had RANDOM bases in overlapping
  ranges up to 50000, half in the ephemeral range).
- **Helpers join by themselves** (2026-12-07, Dan: "druhý ionospotter
  bral tento zdroj jako primární … jedna vrstva pod řídicím, ne další
  sériové řazení"; docs/HUB.md "Helpers that join by themselves", the
  manual's "Several PCs on one Red Pitaya"): a band `@auto` is offered —
  received at the hub, not decoded there (`band_passed`: SKRS slot off while
  nobody holds it); discovery's `offer`. `[hub] join` (default on) +
  `join_bands`: P1 source offline busy/silent/search 20 s → a look every
  30 s (`join_tick`, own thread) → `<state>/hub-join` + restart → `join_apply`
  (type=hub, its [bands]/[schedule] dropped in memory only, prefer = them;
  `skim_hub_link_set_helper`) → HELLO auto=1 want prefer; hub.c `pick_bands`
  holds them (`held[]`), freed when the link drops. No IQ 2 min → note
  deleted, restart on its own config. A helper runs no hub server: one
  layer. Gates `hub` (offered part), `hub-join`.
- **The station's PTT** (2026-12-15, S53ZO's pull request #1, merged with
  Dan's changes: "jen v lokální síti bez loginu"; README "The station's
  PTT", WEB-SECURITY.md "The station's PTT"): `POST /api/ptt`
  `{"tx":true|false}` holds every CW and RTTY pipeline while the station
  transmits — the engine's TX hold of the TCI days (`skim_pipeline_set_tx_hold`:
  blocks swallowed, decoders frozen, resync ~300 ms after, a 30-s cap). No
  sign-in; only the private networks (fixed `PTT_LAN` in web.c, never
  settings_from/free_from), no proxy, `host_ok`, no other site's page,
  64-B body (`ptt_refused`, also in `early()`). `rx_iq2_cb` sets each
  pipeline's hold before every push (a block takes it at ingress —
  `IqBlock.tx`, the PR's: the engine thread may lag seconds), so a decoder
  started mid-over holds too; a hub sets `SKIM_HD_HUB_F_TX` (frame flags
  bit 0) and the worker's `source_hub` calls `tx_cb` before the block.
  The pipeline's hold/release lines are g_debug (thousands an hour in a
  contest); the first over is logged once; status.json `ptt` {tx, n, last,
  via http|hub, holding, of}, Status → Details "station PTT". Digital modes
  and the waterfall are not held. Gates `headless-mock`, `hub`, `hub-mock`.
- **Hub, workers, peers** (`docs/HUB.md`): the PC with the radio passes the
  IQ of `@name` bands as int24 over TCP :7380 (`src/headless/hub.c`) to
  workers (`[radio] type=hub`, `source_hub.c`) whose bands and policy come
  from the hub's config — a phased band (`ip=ab`, `in=12`) with both
  antennas in one frame (`SKIM_HD_HUB_F_AB`, HELLO `ab=1`; 2026-12-17, Dan:
  "ignoruje fázování" — no combined signal can stand in: the combiner
  weighs each channel inside the pipeline), phased on the worker, its spots
  up with their phase (`SPOTX` `ph`); the hub's page on it — /api/phase
  relayed (control frames `SKCT`, HELLO `ctl=1`: `PHW`/`PHP` down,
  `PHJ`/`PHC`/`PHS` up), the waterfall's Σ from the worker's
  coefficients, Save into the hub's config; its digital modes merged
  (`[phase] digital=merged`, `merged_*`) decoded there stream by stream
  and merged at the hub (FT8X/JS8X `<src> <seen>` + FT8's window, WSPRX
  `three` + each call's `by`, JTTYX's stream into three remote slots,
  OHFX's masks; the hub's remote dials keep band_div/merged; the worker
  sends no `digi` up — 2026-12-17, Dan: "zapomeli jsme prenest …?");
  gate `hub-phase` (the mock's second antenna, FT8 merged), the modes'
  gates' cluster parts; `[peers]` reads other feeds (`peers.c`; their table in Statistics → Peers
  since 2026-12-17); all of it
  leaves on the hub's feed under its call, deduplicated
  (`skim_rbn_feed_spot_external`); UDP 8075 discovery (`discovery.c`).
  One worker takes bands of several rates (HELLO `rates=1`, each band's
  `rate=` in its fragment, `hub_rates` in config.c — 2026-12-17, Dan; an
  older worker the first band's rate only).
  Settings → Bands & modes → *decoded by* is a pick, never a name typed
  (2026-12-17, Dan): this PC, any helper, `status.hub.workers` and the
  LAN's workers (`/api/spotters` as the tab opens) — `wkRefresh` in app.js,
  each PC a colour (`WK_COL`, by name order), its rows and matrix line
  tinted, a legend `#wk-note`; the column out of *advanced* once a PC is
  known or named.
  **The cluster** (2026-12-16, Dan: "konfiguraci a diagnostiku na jednom
  místě a workery používat jako cluster … jediná výjimka je IQ stream";
  branch `cluster`, HUB.md "The cluster"): the fragment is the hub's whole
  config but `SKIM_HD_CLUSTER_KEEP` (its machine: radio, rp, hub, peers,
  page, visitors, server, rbn, archive, record…) and
  `SKIM_HD_CLUSTER_KEEP_KEYS`; the worker sets `SKIM_HD_CLUSTER_OFF` (no
  ports, uploads, archive, db, server, recording of its own). Down: file
  frames `SKFL` to a `files=1` worker — master.scp, good-calls, patt3ch.lst,
  own-calls days, at join then every minute what changed (its own SCP
  updater stops). Up: `SPOTX` (a spot whole + its context), digital modes
  decoded on the worker and injected on the hub (`FT8X`/`WSPRX`/`JS8X`/
  `JTTYX`/`OHFX`; the hub's dials `remote`), `MIN`/`MING` (its minute into
  the hub's history; MING also its machine → `whist.c`: **one chart a
  quantity** (2026-12-22, Dan: "sjednotit více křivek stejných hodnot do
  jednoho grafu s popiskami vpravo, protože tam grafy začínají") — a line
  a worker beside this PC's in the CPU chart (its process + helpers in %
  of one core, as this PC's "all"; the tip adds % of its CPUs), the
  temperature chart and the Memory card's, every line named at the right
  where it ends with its last value (`endLabels` in charts.js:
  `Charts.line` `ends`, `Charts.area` `more` + `ends`; the right margin's
  repeated ticks give way, so this PC's IQ lost left the CPU chart for
  "What the decoders let go", dotted beside the helpers'; a worker's colour
  `WORKER_HUES`: cyan, magenta first, the hues no layer has);
  Statistics → Workers is the table alone (load/memory charts of their own
  until then); whist v2 (2026-12-19, Dan), mem_anon/swap/helpers, a v1
  file carried over; its losses, 2026-12-20,
  Dan: "zobrazují se někde losses na workerech, asi stačí v grafu jiná
  barva a vysvětlivky" — whist v3 keeps MING's loss keys a worker by
  their own names (`pipe_drop` … `js8_periods` summed, `digi_drop`,
  `v4_late` worst, `lost_mean` …`v4_late_mean`), never sent twice
  (`SKIM_WH_MACHINE_N`); the hub's series still hold them summed, so
  "What the decoders let go" stacks this PC's rest in the modes' colours
  and each helper's part hatched in its Workers colour, its IQ lost dashed
  at the right (Charts.area `hatch`, `right.more`), and Losses has rows
  "of it on <name>" / "<name>'s own" / "<name>: IQ lost from this PC";
  stats.json writes an integer sum whole (`%.7g`: 12345, not 1.234e+04)
  so the page can take a part from it; history before v3 counts as this
  PC's; to everyone since 2026-12-21, Dan: "nevidim grafy workeru, jsou
  skryte z verejne ip?" — `web_stats` adds whist for a visitor from outside
  too and stats_public nulls its `mem_*` as this PC's; the disk and the
  shared IQ's history stay the LAN's), `DLF` (its [datalog] shipped by `dlship.c` into `<dir>/workers/
  <name>/<session>/`), `EVT`/`CAND` (analysis.db), `XSPOT`/`XROLES` (the
  hub's extcmp; a worker runs none), `LOG` (`/api/log?worker=`, the Log
  tab's picker, warnings into the hub's log), `STATUS` → the Workers table
  (version, °C, uptime, lost, datalog; Statistics → Workers since
  2026-12-17, Dan: "na titulni stranku nepatri"). A worker still runs its page (not
  needed). Gates `hub-mock` (end to end), `whist`, `datalog`, `ft8`, `wspr`,
  `js8`, `jtty`, `ohf-product`. **The same version** (2026-12-19, Dan:
  "muze update ionospoteru, aktualizovat i pripojene workery?"; HUB.md):
  HELLO `ver=1` → the hub's CONFIG/NONE end with ` version=<its>` (not to
  a worker that does not say it: an old one reads NONE whole); `[update]
  follow_hub` (default on, the hub's): a newer hub's version is fetched as
  `releases/tags/v<v>` (`skim_hd_update_check_version`: never a prerelease
  or draft, the daily check's record untouched), checked as every update
  and installed at once whatever the mode (`skim_hd_updater_follow`,
  retries 10/20/40/60 min, a rolled-back version not followed); while the
  hub's version is known the install hour leaves a newer release staged
  (`skim_hd_updater_waits_for_hub`: never ahead of the hub; Install now
  still installs); a hub gone back is not followed down. Worker status.json
  `hub_version`, `follow` {to, note}; the Workers cell "0.17.6 → 0.17.7".
  Gates `update`, `hub`, `hub-mock`, `config`.
- **The web page** (libsoup 3, `src/headless/web.c`, static files in `web/`
  built in as a GResource, plain JS/SVG — no libraries, it must work
  offline; the look of IP-rotator/wifilt, Roboto Condensed built in):
  status = an azimuthal map of the last 30 min of spots, a call once at its
  newest spot (`web/map.js`, data
  `web/map/` from IP-rotator) + the DX cluster with column filters
  (`web/dxc.js`), both from `/api/spots`, + the bands table (10 m on top:
  two stacked bars a band, spots of the map's age and active decoders, each
  mode — CW, RTTY, FT8, FT4, JS8, WSPR — its part in its colour; FT8/FT4 (and JS8) active =
  the senders of the last minute, WSPR = its newest cycle's stations) with
  a heat map of the continents each band is open to (the modes counted,
  the map's age; how open, not how busy — two loud stations are an open
  band; `web/cont.js`: a call's continent from the map's DXCC labels). One
  mode filter and one age (5/10/15/30 min) for the page: the legend's eyes
  and the age buttons over the map set the DX cluster's Mode and UTC
  filters (`Dxc.setMode`/`setAge`, kept in `skdxc`); a mode left out stays
  grey in the bars and leaves the numbers, the heat map, the map and the
  cluster; the ladder's "clear filters" (on the modes'
  line) clears every filter of the page, the DX cluster's "clear column
  filters" only its own columns (2026-12-02); the ladder's band eye IS the
  DX cluster's band filter
  (`Dxc.setBand`, one filter for the map, the cluster, the counts and the
  heat map), the eyes over the heat map's continents are one more
  (`Dxc.setCont`, in the Country column's menu too; a call of no known
  continent stays), and the counts and the heat map pass the cluster's other
  filters too (`Dxc.passes`); a click on any of these eyes opens a small
  menu by it (`openEyeMenu`, 2026-11-28, Dan): OFF (ON while it is out),
  ONLY (the rest of its group out — `Dxc.setOnly`), ALL (`Dxc.setAll`);
  since 2026-12-05 (Dan; skdxc v5, applied once) the modes stand CW RTTY
  JTTY JS8 WSPR FT8 FT4 (ladder, legend, filter), a first look has only
  CW, RTTY, JTTY, JS8 on and the columns From, WPM, Band off; the Mode cell
  is in its mode's colour (not CW); a digital spot's message (`msg` —
  FT8/FT4, JS8, JTTY, WSPR; `spot_msg` around the feed call, /api/spots
  `msg`, spots.tsv a 10th field; a JS8 frame's without its "CALL: " —
  `skim_js8_body`, the call stands in its own column) spans the phasing
  columns where they stay empty; A↔B carries the band's phasing mode as an icon (MRC / MVDR, from
  status.json) in place of the phase's arrow; the DX cluster's columns are wifilt's, in its
  alignment (UTC, kHz, DX, km with the bearing's arrow, From, SNR (was dB), WPM,
  then Band, Mode, Country — Mode after Band since 2026-11-27, Dan; Φ dB after SNR while a phased band's
  spot is listed: G of the spot's station, G_A in its tip — the pipeline
  hands them to the feed's tap only, `skim_rbn_feed_spot_phased`, the line
  unchanged; /api/spots `phase`, `phase_a`, spots.tsv an 8th field; then A|B % — each antenna's part of the station in the output, |ca|²·P_A vs |cb|²·P_B, `share_a`, 2026-12-04, Dan, also in [datalog] spots; since 2026-12-05 A↔B is the combiner's own B − A where it held the station (`held`, the one A|B % follows — MRC squares it), the meters' longer view in the tip (`ab_meter`); not held = "A" (MRC sends A alone) or –; since v0.11.2 (2026-12-05, Dan: "muze byt v sloupci A↔B namisto auto skutecne pouzita metoda?") A↔B's icon is what the combiner applied to this spot's station, Auto resolved — `how`: mrc, mvdr, a, b (one antenna alone: mode A/B, the guard, "never below the better antenna"), fixed (`SkimPhaseHow`, `skim_combiner_chan_info` → `SkimStation.phase_how` → `SkimRbnPhase.how`; /api/spots `how`, the spot log's 9th phased field, spots.tsv's last column) — the band's mode only for a spot without it on a band that is not Auto; and Φ dB, A|B %, A↔B are all on at a first look (dxc.js `F.v` 7 turns them on once for a stored state)); the map's wheel zooms only inside
  its circle; a newly opened page starts on Status (the tab is kept in
  sessionStorage, for a reload); scrolled, an arrow up (`#to-top`) on the
  line between the map and the bands at the window's bottom edge (one
  column: at the right) takes the page back to its top; About (a `<dialog>`, everyone) names the
  authors and decoders, README's Credits every licence;
  the table's status column says what a worker or a guard does
  with the band; statistics (`stats.c`, three
  rings: 1 min × 7 d, 15 min × 90 d, 1 h × 2 y, saved in place; file
  version 15 (2026-12-19, Dan) = the memory (8 global series, above), a v14
  file carried over as `stats.bin.v14`, ≈ 169 MB; version 14 (2026-12-11, Dan: "přidej k nějaké řídké statistice, třeba
  jtty") = OHF as mode 6 (`ohf_heard` = a burst's header read, `ohf_spot`
  the spots; the third chart's lower half JTTY + OHF summed a band, each
  its row in the summary), a v13 file carried over as `stats.bin.v13`,
  ≈ 168 MB (v13 ≈ 145, counted from the slot size — the 115 below was
  short); version 13 (2026-12-09, Dan) = WSPR and JTTY as modes 4 and 5 (spots,
  calls decoded, median SNR; `digi_min_add` from wspr_spot/jtty_spot) —
  Statistics' third double chart, WSPR up / JTTY down; ≈ 115 MB, a v12
  file carried over and kept as `stats.bin.v12`; version 12 (2026-12-05, Dan: "samotne cislo nevypovida o tom zda jde o
  polovinu nebo promile") = what the losses are out of — `pipe_blocks`,
  `ft8_cycles`, `js8_periods`, `rp_pkts` (sums; to everyone since
  2026-12-09, Dan — as all the losses: `stats_public` nulls only
  `rp_load`): the Losses
  table writes a count as "12 / 346k" (`lossCell`: only where every bucket
  of the column has its total — history before 12 has none; the Red
  Pitaya's overflows stand beside the packets its agent sent); version 11 (2026-12-02, Dan) = the CW v4 guard's pauses a band
  (`load_shed`, the share of the minute its CW was off — amber over the
  CW strip in "active decoders"; the thermal guard's stay red); the Losses
  table's % is of its column's whole time (the `lost_mean`,
  `digi_drop_mean`, `v4_late_mean` twins in stats.json), the worst minute
  and the busiest bucket in each value's tip; version
  10 (2026-11-28, Dan) = what the decoders let go a minute:
  `digi_drop` (% of the FT8/JS8/WSPR front ends' IQ dropped, worst),
  `pipe_drop` (CW/RTTY pipeline blocks), `ft8_skip`, `js8_skip` (cycles,
  periods), `v4_late` (% of CW v4 windows late, worst) — public as `lost`
  since 2026-12-09; Statistics' head is a summary — a row a mode (now, spots,
  calls), Station, Losses (`renderStatsSummary`) — and "What the decoders
  let go" a chart while the range has any (`renderLoss`); version 9 = 16
  bands and the Red Pitaya's series (FPGA °C, its load,
  Mb/s each IP; since 9 its FIFO overflows, each input's ADC peak and
  clipped 5.3-ms windows — the agent's `clip_n1/2`; version 7 = 8 bands) and four modes, CW, RTTY, FT8 (FT8 + FT4) and JS8 (every
  submode; for both: spots, senders that appeared, as "active" the senders
  heard a minute, SNR), and the helper programs' CPU (`cpu_helpers`:
  ionospotter-ft8d, ionospotter-js8d — a kept-running one read from /proc —,
  ionospotter-wsprd — outside the process's own; since v0.11.2 every helper,
  the running ones too — `helper_ticks`: the children waited for + each
  running child from /proc/self/task/*/children, so ionospotter-jttyd, which
  never ends, counts; status.json `cpu_helpers_pct` is the same over the last
  half minute (the LAN only) and the header's CPU is the process + its
  helpers, of the machine, the tip says them apart (`cpuLoad`, a worker's
  row too) — Dan, 2026-12-05: "CPU 16 %, 87 °C" was the process alone, the
  helpers were another 8 cores); version 5 added the thermal
  guard's pauses per band (`thermal`, the share of the bucket off — red in
  "active decoders by band"), 6 FT8; a version 3–6 file is carried over and
  kept as `stats.bin.v3` … `.v10` for an older build; ≈ 97 MB), settings (one parser:
  `skim_hd_config_apply_form` → `skim_hd_config_parse` → save with a
  backup → restart: exit 75 under `SKIM_SUPERVISED=1`, else exec) in
  seven tabs by the manager's questions (2026-12-05, Dan; pane ids
  station = call, locator, telnet address, the antennas' names, the page;
  receiver = source + hosts, stream, rate, ppm, inputs, IP B + the board;
  bands = the table with ONE antenna column (IN1 / IN2 / both — combined Φ;
  P1 keeps an IP column that says where the receivers are taken, SKRS has
  none — the file's `ip=`/`in=` as before, `antPicked`), `phase.mode` under
  it while a band is on both, + the matrix (the engine's name under a CW or
  RTTY tick opens that band's engine); decoders = CW, RTTY, FT8 · JS8 ·
  WSPR; spots = routes, telnet port, RBN, archive, the filters; visitors =
  sign-in, seats, the manager's password; system = CPU, thermal guard,
  closed bands, propagation, updates, recording, datalog, hub/peers, web
  port; a tab name of before maps over, `PANE_WAS`; one form, Save
  takes every tab; a dot marks a tab edited, a red one a tab with a wrong
  field; a note shows its first sentence, the rest under "(i) more" (the i drawn by the stylesheet) —
  `noteFold`, `data-nofold` keeps one whole; Save first lists what changed,
  "tab › tile › label: before → now" — `saveSnap` at fillSettings,
  `saveChanges`, `<dialog id="save-sum">`; the "?" tour covers Settings,
  a step's `pane` opens its tab — `showPane` in app.js), log.
  Managers only (settings_from, no proxy headers, a Host that is this
  machine — DNS rebinding): Settings and Log (cut out of index.html for the
  others), /api/config, /api/log, /api/spotters, every POST; viewers get a
  status.json without addresses, paths and switches; the locator leaves
  the skimmer as its square only (4 characters, everyone but a manager);
  the map's centre goes apart as numbers (`/api/spots` `centre`,
  `map_centre()`, 2026-11-28, Dan): the locator whole for a manager and
  the LAN, from outside its cell of 3 × 3 subsquares (~18 × 14 km) — else
  the call's DXCC. A blank config value is the default (the
  form sends empty fields; `given()` in config.c). Settings → Bands & modes lists
  the Rate's segments as CW Skimmer has them (45.5/91/182 kHz from each
  band's low edge, `segments()` in app.js; a second one is `80m-2`; 60 m
  too from 5330 kHz — not CW Skimmer's, 2026-12-04, Dan), up to
  8 on, plus bands of the user's own; off segments with nothing set are no
  [bands] line. *From CW Skimmer* takes SkimSrv's rate and ticked segments
  (`/api/skimsrv`, `skimsrv.c`: its SkimSrv.ini under wine on this PC, the
  band keys of [Skimmer] only; else a file chosen in the browser). Rules and the audit:
  `docs/WEB-SECURITY.md` — keep them when adding an endpoint. Frequencies show
  with a space after the MHz (`fmtKhz` in app.js); the charts share one plot
  frame and one crosshair. The "?" in the menu (Status, Statistics,
  Waterfall; `web/tour.js`, 2026-11-24 at Dan's request) runs a guided tour:
  the page dimmed and blurred around one part at a time, a card with what
  it is — "Got it" next, Back, "End the tour"/Esc; parts not shown now are
  skipped.
- **The page's picture** (2026-11-30, Dan): unfolded over the top of the
  page (`#banner`, at most 2/3 of the window, "fold" — localStorage
  `skbanner`) and behind the sign-in: the picture a manager uploads in
  Settings → Station → The page (`POST /api/banner`, PNG/JPEG/WebP/GIF by
  magic, ≤ 4 MB, `<state>/banner.img`, at once — not part of Save; unfolded it
  is never cropped since 2026-12-02: as tall as its aspect allows, the sides a
  blurred copy, the fold a round ⌃ in the middle of its lower edge), else
  the block diagram (`docs/block-diagram.svg` built in as
  `banner-default.svg` — offline, nothing from GitHub); its words
  `[page] banner_text` (≤ 600 characters, lines kept as \n; the first line a
  title, the rest smaller — `bannerWords`, 2026-12-04). `GET
  /api/banner`, `/banner.img` are public (web.c; WEB-SECURITY.md).
  Unfolded (a page's first look or the arrow) it rolls itself up after 5 s,
  slowly (`bannerAuto`, not while hovered, not remembered — 2026-12-04, Dan).
- **The waterfall** (`src/headless/waterfall.c`, `web/waterfall.js`, WS
  `/ws/waterfall`): `rx_iq_cb` pushes every band's IQ, which returns at once
  while nobody watches it; a watched band runs FFTs of 8192 (16384 at
  192 kHz), half overlapping, into a 32-frame ring; each viewer asks for
  band/lo/hi/w/rate and gets bytes (0.5 dB from -160 dBFS), acks each row
  (no ack → fewer rows); `p=N` every 2 s is answered `{"type":"pong"}` at
  once — the bar shows kB/s · the round trip (smoothed) · while listening
  the sound's delay (half of it + NetEq's buffer; 2026-12-02, Dan). The fast top (Quisk's waterfall_scroll_mode, 2026-11-28 at
  Dan's request; `opt.fast`, "fast top" in the bar, off by default since
  2026-11-30, localStorage v3): the ramp as deep as the spectrum (`SPEC_H`,
  K = 14 px a row at the top down to 1); while it is on the page asks
  M = min(4, 20 / speed) rows for each row of the picture (`fineM`,
  `askRate` — the link carries M × more), draws the ramp from those fine
  rows (`fine.cv`, ~3.5 px each) and builds the picture's row from their
  mean power (`coarseRow`); only the view (`compose()`), the picture `cv`
  stays a row a pixel at the speed. Gate `waterfall`: a tone's pixel and level. **The listeners**
  (2026-12-09, Dan: no cap fixed in the code; 4 until then): each one's
  demodulator runs on its band × source's audio thread (`SkimWfAudioThread`,
  `skim-wf-au<N>`, while it has listeners) — the source's thread only copies
  the block (a push ~30 µs); a block older than 2 s is dropped; the thread
  measures its load (busy / IQ time, ~2 s); a new listener comes while that
  band's thread stays ≤ 0.5 core and all ≤ ¼ of the CPUs
  (`skim_wf_audio_room`; a listener's cost = the band's measured / n, else
  `cost_hz` learnt across bands, a 2 %-at-96-kHz prior); a retune or another
  source never refused; status.json `waterfall_audio_cpu` (not public),
  `waterfall_audio_dropped`; the 8 waterfall viewers went too (the seats);
  `SKIM_WF_AUDIO_SLOW_US` = the gate's costly listener; gates `waterfall`,
  `wf-listen` (node: 8 at once; costly: 2 come, the 3rd refused). While WSPR decodes, each
  WSPR passband of the band shown is dark red with "WSPR RX" (status.json
  `wspr.dials[].lo_hz/hi_hz`); a digital window (FT8/FT4/JS8/WSPR/JTTY) whose calls do
  not fit its width is a strip with their count (`callGroups`, 2026-12-07,
  Dan: side by side they ran over half the band), its tip the decoder's
  last run — /api/ft8 or /api/wspr's newest cycle, JS8/JTTY the strip's own
  calls (`stripTip`); the calls near the cursor show in a tip at
  the mouse. The audio's modes (2026-12-02, Dan; the passband list): CW
  50–500 Hz at a pitch (300–1200, `#wf-pitch`, default 500 since
  2026-12-22 — 600 before, skwf v4 drops a kept 600 once; a palette
  always 600), SSB 2.4/2.7 kHz (auto: LSB under 10 MHz) / USB / LSB — the
  tuned frequency is the dial, the passband from 300 Hz off it — and stereo
  I/Q 3/6 kHz (version-5 packets, int16 I+Q, 32 kB/s) played by
  `web/neteq/iqplayer.js` (one jitter buffer for both channels, the drift a
  ratio ≤ 1 % off — NetEq would break the phase); gate `waterfall`. The audio packet ends with an f32: the passband's loudest
  10 ms in dBFS before the AGC — the ICOM-style S-meter (dBm = dBFS + 10,
  the Red Pitaya's full scale; S9 = −73 dBm). Listening from another tab,
  a palette over it (2026-12-05, Dan; dragged by its head, pulled wider,
  `localStorage skaway`: x and the bottom edge's distance, so it grows
  upward) names the spot heard (the band's spots of 15 min within the
  passband, the nearest call), carries a live cut-out (±1 kHz, the
  passband's edges) and under it the open decoder's last lines (each
  palette's `tail()`: CW's and RTTY's text, FT8's and JS8's newest
  messages): meanwhile the socket asks for that window only, and back on the
  tab `hist` redraws the full picture. The audio (2026-12-02, Dan; `docs/NETEQ.md`): packet v4 (byte 3 is
  the history) every 20 ms with a u32 timestamp — one count a viewer across
  retunings, over 2 s waiting drops the oldest and the count jumps — played
  through WebRTC's NetEq translated to JavaScript (`web/neteq/neteq.js`,
  bit-exact with the C++: `tools/neteq-ref/compare.sh`, VENDOR.md; its clock
  NetEq's TickTimer = 10 ms pulled); `puller.js` pulls it at the card's rate,
  `player.js` runs it in an AudioWorklet (`player-worklet.js`) where the
  page is a secure context, else a ScriptProcessor on the page's thread;
  the AudioContext at 8 kHz where allowed. The RTTY/CW palettes get the
  samples unstretched. The speaker's tip shows NetEq's buffer, target and
  shares. Gate `neteq-js` (node). Needs a live check.
- **The RTTY palette** (`web/rtty-palette.js`, `[rtty_palette]`): decodes
  the waterfall's audio (8 kHz µ-law, the tuned frequency at the 600 Hz BFO,
  so mark = +85 Hz) in the browser with WIFILT's RTTY-ICOM modules, copied
  unchanged into `web/rtty/` (`VENDOR.md`: a fix goes to ok1hra/wifilt
  first). A click on an RTTY spot (the DX cluster's speaker, a call over the
  waterfall) or RTTY in the bar opens it; while open the audio takes its
  passband, AUTOTUNE centres a steady pair once after each tuning, AFC
  follows. **An RTTY frequency is its MARK** (2026-12-06, Dan: a TS-480
  in FSK, logs, RBN, CW Skimmer): the pipeline's station record — table,
  spots, heard, rejects — is the pair's centre + 85 Hz (`out_hz` in
  pipeline.c, both RTTY engines); the decoders, the frequency lock, callev's
  words, the pairs and Φ's channel stay on the centre. While the palette is
  open the waterfall's frequency field (LISTEN) shows and takes the mark
  (`markOff`/`shownF` in waterfall.js), an RTTY spot tunes mark − 85
  (without "open on spot" its mark, and a palette opened by hand on it moves
  the tuning to mark − 85: `spotMark`); `/api/spots` gives kHz to 10 Hz
  (2026-12-07) so the click lands on the mark itself. Its
  decoder is DeepRTTY by default (e04's network in a Web
  Worker, `web/drtty/`; classic the choice — 2026-12-04, Dan; since
  2026-12-11 one of the four merged decoders, "The RTTY palette's merge"
  below). Its settings reach the page in status.json (`rtty_palette`);
  the engine never reads them.
- **The CW palette** (`web/cw-palette.js`, 2026-12-02 at Dan's request —
  "ideally the original DeepCW for the web"): CW in the waterfall's bar or a
  click on a CW spot decodes the frequency heard in the browser with e04's
  DeepCW v2 narrow network — CW v4's weights (`cw/deepcw-v4-narrow.bin`, an
  alias in web.gresource.xml), the C kernel ported to plain JavaScript
  (`web/cw/deepcw-net.js`, no ONNX Runtime/wasm/library; a Web Worker
  `web/cw/deepcw-worker.js`), e04 web-deep-cw-decoder's front end at 8 kHz
  (640/120: 80 ms Hann, 15 ms hop, 12.5 Hz bins, the tone's bin ± 1). The
  last 8 s every second (or 2× the last run's time), what lies 2 s before
  the window's end written, the rest grey; the tone = the loudest keyed bin
  within 100 Hz of 600, AUTOTUNE once after a tuning; a new line after 2.5 s
  key-up, a space after 0.75 s. Settings per browser (localStorage `skcw`).
  It and the RTTY palette close each other (`apal`/`openAudioPal` in
  waterfall.js). Gate `cw-palette-net` (needs node): JS vs the C kernel's
  plain-array encoder, |Δp| ≤ 1e-4, the same text (`ionospotter-dcw4-ref`).
  The strip's noise (the picture's floor and AUTOTUNE's SNR) is the median
  of the bins inside the audio's passband (`passBins`/`passMedian`,
  2026-12-05): over the whole 200–1000 Hz strip it was the filter's
  stopband once the passband became 250 Hz, and a band without a station
  was drawn white, 44 dB of "SNR" on noise.
- **The link** (`[link] origins`, `app`; Settings → Spots out → Link; off by
  default; `docs/LINK.md`, Dan 2026-12-05 — "two web applications, not their
  servers"): the page and another web application in the same browser
  exchange `window.postMessage` messages `{ionospotter: 1, type, …}` —
  `ready`/`hello`, `spots` (every spot the page shows, new ones within ~10 s,
  up to 60 min back on hello), `click` (the DX cluster's row marked or its
  speaker: `sk-spot` in dxc.js), `tune` in (→ `linkTune`: the waterfall
  there), `tuned`, `error`. `web/link.js` (`IonoLink`) serves both shapes:
  the page (`role: page` — one window opened by the other, the header's
  `#link-app`) and the bridge `web/link.html` (`role: bridge`, spots only —
  framed by the application; it polls with a seat id of its own). Only the
  origins of `GET /api/link` are answered, each answer addressed to its
  origin; an origin is normalised as a browser writes it
  (`skim_hd_config_origin`). **Only link.html is framable**, by those
  origins (`harden(msg, ancestors)` in web.c) — the page keeps
  `frame-ancestors 'none'`: never loosen it for the page, Settings lives
  there. Gates `link-js` (node), `config`, `headless-mock`.
- **VOACAP** (2026-12-04, Dan; `[voacap]`, default on; `src/headless/voacap.c`,
  `docs/VOACAP.md`): the system's voacapl (Debian `voacapl`, install.sh
  installs it — not built in) from every DXCC point of the map to
  `[station] locator`, 24 h × 160–10 m, method 30, isotropic, 100 W, CW 24 dB
  in 1 Hz, the short and the long path (CIRCUIT `L 1`) × a small / medium /
  big station (−10 / 0 / +10 dB; SP/LP and SMALL/MEDIUM/BIG on the wheel and
  the map's bar, `skvoa`, default SP medium; `&path=&size=`; 2026-12-04, Dan); NOAA SWPC's predicted SSN of the month (`ssn.json`; NOAA out of
  reach: the kept one, else `data/swpc-predicted-solar-cycle.json` built in —
  works offline from the first start; or `[voacap] ssn`); once a day, 5 s, kept in `<state>/voacap/pred.bin`. The page: the
  map's VOACAP layer (band, UTC hour now or a slider; one at a time with HEAT),
  an icon after a DX cluster call → its DXCC's wheel (`web/voacap.js`), Settings →
  System → Propagation. `/api/voacap`, status.json `voacap`; gate `voacap`
  (runs skipped without voacapl). Needs a live check.
- **Conditions by the band's own history** (2026-12-07, Dan: "porovnávat
  počet spotů a jejich snr … z historie predikovat podmínky … po uzavření
  pásma"; then: all modes, each normalised on its own, 30 m a night band,
  the state + a small chart with a clear trend; `src/headless/prop.c`, gate
  `prop`): every spot of `spot_log_add` counted on its band × mode through
  an opening — a day band (centre ≥ 13 MHz) closes sunset + 1 h, a night
  band sunrise + 1 h ([station] locator; none: 18/06 UTC + 1 h). At the
  close, a mode's calls, median SNR (a call's mean, heard twice), median
  DXCC distance, DXCCs, active share of its decoding minutes, each ranked
  (percentile) against the same band × mode's last 30 full openings, mean =
  the mode's index; contest (calls > 3× usual) = SNR + km only; band index =
  mean of the modes (the full ones). `prop_on` says which modes decoded a
  minute — a pause is no bad conditions; < 60 % decoded = partial, out of
  the history. `<state>/prop-hist.tsv` (400 days), `prop-acc.tsv` (the
  running opening, a restart loses nothing). status.json bands `prop`,
  GET `/api/prop?band=&days=` (public, as the spots). The page: the ladder's
  "cond." column (`propCell`, five segments), a click → `#prop-pal` (dots,
  7-opening mean, the slope a month in words, the last opening by mode vs
  its median). Learning until 5 openings — needs weeks on the air to say
  anything. The palette's scale fits its openings (2026-12-22, Dan: "graf
  zabírá sotva 40 % rozsahu"; `propChart`): an average of 3–5 ranks a mode
  over up to 8 modes stays near 50 — hra3's first two weeks 26–63 — so Y
  is whole tens around them (40–60 always in), the zones cut and named,
  X from the first opening judged (≥ 7 days), "judged against its first
  N" said. **The categories are fifths** (the same day, Dan: "ano, předělej
  kategorie na pětiny"; `pool_fill` in prop.c): the score above (`raw`,
  kept in prop-hist.tsv) is ranked once more — a band's line among every
  band's lines, a mode among the same mode on every band, of the 30 days
  before it (`POOL_S`), ≥ 10 of them (`POOL_MIN`, else learning), scores a
  point apart the same (`POOL_TIE`: an unchanged mode drifted 48.9 → 49.3
  and stood a fifth apart) — worked out at load and at each close, never
  kept, so status.json/`/api/prop` `idx` = that rank (`raw` beside it) and
  20/40/60/80 are quintiles; the active-minutes share is compared in 0.5 %
  steps (`act_share`: 601 of 1440 vs 601 of 1441 minutes ranked 100 vs 0).
  hra3's history (12-22): 20 m poor (its lowest score, 26), 40 m and 15 m
  below usual, 17 m's 12-17…19 dip poor. Gate `prop` (fifths, the first
  score learning, the same after a restart). **A mode weighs by its
  stations** (the same day, Dan: "uprav váhu módů podle počtu stanic";
  `mode_weight`, `band_score`): the band's score is its modes' scores
  weighted n / (n + 20), n = the stations the mode usually hears there (the
  median of its last full openings — never this opening's count, a poor
  opening must not weigh less): one or two stations hardly count (17 m's
  JS8, one station, ranked 72), from ~100 alike — linear would have let
  FT8's thousands drown CW. Worked out again as the history is read
  (`weights_fill`: each band line's score from its modes, so the 30 days
  the fifths look back over never mix plain and weighted means); /api/prop
  modes carry `w`, the palette's table a *weight* column (its part of the
  band's score). Gate `prop`: JS8 of 1–3 stations against CW weighs 0.05.
  hra3's 12-22 openings weighted: 20 m 8 and 15 m 4 poor, 80/40/30 m 37
  and 17 m 21 below usual.
- **The spot archive** (`[archive] dir=`, `src/headless/archive.c`): every
  spot the feed tap sees, a gzip file a UTC day (`YYYYMMDD-spots.gz`, TSV),
  one more gzip member a minute from the main loop; a refused disk keeps
  the lines for the next try.
- **The spot database** (`[db]`, 2026-12-05, Dan; default on; branch
  `spotdb`, not on main yet; `src/headless/spotdb.c`, `docs/SPOTDB.md`):
  every spot `spot_log_add` sees, whatever its route, into
  `<state>/ionospotter/db/spots.db` — SQLite (the system's libsqlite3,
  install.sh/AppRun/CI name it), small integer columns, calls/bands/modes/
  sources in dictionaries, an `hourly` aggregate kept past `keep_days`, the
  totals in `meta`; a queue from any thread, the `skim-db` thread writes a
  transaction every 2 s. `--db-import FILE` reads [archive] day files and
  spots.tsv, a spot once. status.json `db` (its `path` stripped for
  viewers: `status_public` now drops any `*path` key). Nothing in the web
  server's process may open it: the page's search goes through the
  sandboxed `ionospotter-dbq` (`src/dbq_main.c`, Landlock + seccomp,
  fixed questions; `/api/db/*`, the search field on Status, Statistics →
  The spot database; WEB-SECURITY.md "The database"). Beside it `analysis.db`
  (`[db] analysis`, keep_analysis_days 365): spot_ctx (a pipeline's record,
  gate p, engine, extractor — `skim_pipeline_spot_ctx()`, a thread-local
  around the feed call, no line changes), sessions, the config at each
  start/live save with its diff, events (phasing's as the datalog's, `digi`
  of phased bands, `pause` + why, `offline`), phase_state once a minute
  (zlib), with `[db] candidates` (off) what was read but not spotted and
  why (`skim_pipeline_set_reject_cb` + `skim_callev_set_reject`: callev's
  reasons, filter, gate, rbn-gate, held — only reported, golden
  unchanged). Days older than `[db] pack_after_days` (90) are packed into
  blocks a UTC day × band × mode (`spotpack.c`: columnar, deltas,
  varints, zlib; `block_calls` finds a call's blocks): 600 k spots 89 →
  17.6 B a spot (gzip text 13.4); the helper merges live rows and blocks
  (gate `dbq`: the same answers before and after packing); `--db-pack`,
  `--db-export DAYS` (TSV, packed days too — they are not rows SQL sees).
  Gates `spotdb`, `dbq`, `headless-mock`.
- **Data for development** (`[datalog]`, 2026-12-04, Dan; default off;
  `src/headless/datalog.c`, Settings → System, advanced): a session dir a start under
  `dir` — meta.jsonl (start: config text, bands; status.json a minute),
  the v4/DeepRTTY word dumps (`skim_decode_cw_v4_set_wtap` /
  `_rtty_deep_set_wtap`, the env vars win) + a map per band
  (`SkimPipelineConfig.wmap_path` — the env's single "<wtap>.map" was
  clobbered by several bands), callev decisions (`ev_trace_path`), the
  tap, decodes, every spot (spot_log_add) and the RBN telnet feed raw
  (`rbn=` host:port list, a thread each, [feed] call); every file line
  buffered. status.json `datalog` for the manager. Item `phase`
  (2026-12-05): `phase-<band>.jsonl` of a phased band — a `state` line
  every 10 s (phase_json, the noise groups, the held channels:
  `phase_dlog_tick`), a line per event (mode, watchdog, b_missing, ref,
  corr, guard, manual) and `digi` per FT8/FT4 cycle (`ft8_cycle`). **The disk 80 % full**
  (2026-12-14, Dan: "v settings bude jen volba … přestat ukládat, nebo
  mazat staré, žádná jiná možnost"): `[datalog] when_full` stop (default) |
  delete — nothing else, the 80 % fixed (`SKIM_DL_FULL_PCT`, back under
  78 %). A thread reads the disk every 10 s (statvfs, df's Use%); stop =
  the hold (`src/engine/devlog.h`, a global flag): every writer handed a
  path in the session (CW v4/DeepRTTY wtap via set_wtap, the pipeline's
  map/trace/tap/decodes via `SkimPipelineConfig.devlog_dir`, datalog.c's
  own) drops its lines; env-switch files are never held, so the golden is
  untouched; delete = the oldest `YYYYMMDD-HHMMSSZ` dir under dir (never the
  running one, no symlink followed) a tick, then the hold when none is left.
  meta.jsonl `disk` lines, status.json `datalog.disk`, Settings' `#dl-state`;
  gates `datalog`, `config`.
- **Good calls** (2026-12-02, Dan; Settings → Spots out → Good calls): `[filter] good=`
  (calls, spaces or commas) and `<config>/ionospotter/good-calls.txt`
  (uploaded on the page — `POST /api/goodcalls` text= / remove=1, managers,
  taken at once; MASTER.SCP's format) are added to MASTER.SCP at every
  load (`skim_callsign_dict_set_extra`, gate `callsign`): known calls to the
  extractor and the decoders' re-reads. They pass no filter of their own.
- **Watch calls** (2026-12-02, Dan; Status, the DX cluster's second line,
  `dxc.js` W, localStorage `skwatch`): calls typed there (a /part matches
  too) are gold in the cluster and on the map (`watch`, map.js `WATCH`), a
  spot not met before beeps (WebAudio, 🔔/🔕) and fires `sk-watch`;
  "only these" is one more filter (the counts and heat map too; clear
  filters puts it off).
- **The callsign filter** (`[filter] call=`, `regex=`; IP-rotator's DX
  filter, `data/dxc.html` of ok1hra/IP-rotator: substring any case, or a
  caseless GRegex — its RU/BY preset left the page in 2026-11 at Dan's
  word, it missed calls; `bad=` = **Bad calls**, comma-separated prefixes
  or whole calls, and a word of ≥ 4 letters matched against the call's
  DXCC name — `src/headless/dxcc.c` parses the page's own map data
  (map50.js labels + IP-rotator's aliases, from the web GResource) and is
  SkMap.locate in C, equal on all of MASTER.SCP; extra names: Belarus =
  Belorussia, Kaliningrad and Franz Josef Land = Russia; the tile's text
  names only prefixes and calls, on purpose; gate `dxcc`): a call that
  does not match is dropped in `take_text` right after the extractor names
  it (`SkimPipelineConfig.call_pass`, NULL = byte-identical), so it never
  reaches the station table, the stats, the map or any feed; `peer_spot` and
  `hub_spot` hold peers' and workers' spots to it.
- **Exit codes are the service contract:** 0 stopped, 2 bad config, 3 no
  radio ever (a source's gave_up — none sets it now), 75 restart for a
  `SKIM_SUPERVISED=1` supervisor. `--install-service` (`src/headless/service.c`)
  writes the systemd user unit on them (RestartSec=60 for 3 and crashes, 2
  stays down); a web restart execs in place even under systemd, so it never
  waits out RestartSec.
- **Telnet connections survive an update** (2026-12-11, Dan: "upgradovat
  aplikaci tak, aby se nerozpadla telnet připojení? týká se i serveru";
  `src/engine/handoff.c`): an update and a restart from the page exec in
  place; with the process armed (`skim_handoff_arm`: EXIT_RESTART without
  SKIM_SUPERVISED, the server's `exec_new`) every `SkimRbnFeed` (the telnet
  feed, the RBN Aggregator port) and the server's telnet port give a dup of
  their listener and of each client's socket (key `telnet:<port>`,
  `srvtelnet:<addr>:<port>`, the login), `skim_handoff_export` (in
  `skim_hd_update_exec` and before the /proc/self/exe exec) clears their
  close-on-exec and names them in `IONOSPOTTER_HANDOFF`; the new process
  (`skim_handoff_init` first in main) takes them back on the same port —
  logged in, no greeting, one at the prompt stays at it — and
  `skim_handoff_close_rest` shuts down what nobody took (a port changed or
  off). The AppImage runtime keeps a copy of every inherited fd (FUSE: its
  server; extract-and-run: the process that waits for the program — both
  seen in /proc, 2026-12-11), so a client's socket is `shutdown()` before
  it is closed (`skim_handoff_shutdown`), else no FIN. Spots of the restart's
  seconds (and a delay's held lines) are lost; a crash, systemd's restart
  and a reboot still drop the connections. Gates `telnet-handoff` (two
  phases across an exec, a holder process with copies), `headless-mock` (a
  client through the page's restart).
- **The receiver offline** (2026-12-01, Dan): a busy or silent Red Pitaya,
  or a lost stream, no longer exits 3 — the source searches again every
  minute (`RADIO_RETRY_S`), the process and its page stay up; status.json
  `offline` {why: busy|silent|lost|search|hub, since} (null while it
  streams). The page (`offlineShow` in app.js) puts a card over the page's
  picture (the banner's, else the block diagram): the logo, "The receiver
  is offline", the reason by `why` (or "down" after 6 s without an answer),
  an apology, since when; "show the page anyway" hides it until the
  receiver is back; a start's first search (< 20 s) shows nothing.
- **Security for a public address** (2026-12-03, Dan's audit; `docs/WEB-SECURITY.md`,
  README "Running it on a public address"): a manager = an address in
  `settings_from` (no proxy, Host this machine) AND the manager's password
  (`src/headless/manager.c`: scrypt in `<state>/manager.pw`, a setup code in
  the log until one is set, `--set-password`, cookie `skm`, 5 wrong a minute
  an address) — mandatory, a TCP tunnel made everyone a manager. `web.c`
  accepts its own connections (24 an address, 1024 in all, a request whole
  in 15 s, answered in 120 s, WS excepted, 3 WS a seat (× per_ip) an address outside), judges
  bodies by their length in libsoup's early handler, refuses a manager's
  request another site made (`Sec-Fetch-Site`); the telnet feed 64 clients,
  8 an address, 512-B lines, a call in 60 s; discovery answers the private
  networks only. The updater installs only a release signed with minisign
  (`src/headless/minisign.c`, keys in `release_keys.h` + `packaging/install.sh`,
  checked before the file is ever run). The AppImage no longer bundles GLib,
  libsoup, curl, OpenSSL (+ their deps): the system's, `packaging/install.sh`
  installs them, `packaging/appimage/AppRun` names what is missing (exit 127);
  libwebsockets stays bundled (soname 17 vs 19). The sandbox, own user,
  nftables and Caddy are README only — the system's, not the program's.
- **GLib 2.74 is the floor** (Debian 12, the AppImage's base):
  `GLIB_VERSION_MAX_ALLOWED` makes newer API a compile error. It does NOT relink
  every binary — `ninja -C builddir` first.
- **GIO's classes are made before any thread** (2026-12-23, Dan: "najdi
  příčinu zaseknutí"; `src/headless/gio_types.h`, gate `gio-types`):
  `skim_gio_types_ready()` is the first call of ionospotter's and the
  server's main. GLib's type system deadlocked a start after a page restart
  (CI's appimage job, then hra3 1 start of ~30 in the headless-mock gate
  under load): the main thread in g_socket_service_new's class init
  (GSocketListener names G_TYPE_SOCKET), the extractors' comparison's thread
  in g_socket_client_connect_to_host → the proxy resolver's GNOME module →
  dconf → g_socket_get_type → g_type_add_interface_static (the class-init
  lock). Such a process hangs for good — no page, no signal handler, systemd
  waits. A new GIO object type made on the main thread while threads run
  goes into its list; a new program that starts threads calls it first.
- **The learned feed gate** is built in (`weights/feed-gate.ini`, GResource)
  and runs in shadow; `--feed-gate FILE` / `--feed-gate-mode off|shadow|on`
  override it per start.
- Dan's live instance on hra2 is the systemd **user service**
  `ionospotter` (since 2026-11-22, as `skimmer-headless` until the rename;
  `--install-service`, linger on, so it
  starts at boot; a drop-in `ionospotter.service.d/limits.conf` sets
  LimitNOFILE=65536). It runs the released AppImage under a stable name,
  `~/ionospotter/ionospotter-x86_64.AppImage`, with `[update]
  mode=auto` (03 UTC): a new release swaps itself in, the old file stays as
  `.prev`. Log: `journalctl --user -u ionospotter -f` (tmux main:1 shows
  it); `systemctl --user restart|stop ionospotter` (from a Claude shell
  export `XDG_RUNTIME_DIR=/run/user/1000` first). A build by hand: stop the
  service, copy it to the stable name, start it — never a second instance
  beside it (`start.sh` refuses while the service runs). Dan's how-to:
  `~/ionospotter-navod.txt`. Work on the product goes in a worktree,
  never in the main clone's `builddir`. Recorded IQ fixtures live in
  `/var/tmp/skimmer-iq/` (a fresh one takes minutes:
  `ionospotter-tci-probe <host> <port> <rate> <secs> <dump.cf32>`).
- **Decoder and feed defaults (v0.6.0) come from live air** against CW
  Skimmer Server: 45 Hz carrier envelope, word re-read against MASTER.SCP,
  fused/torn run reading, TU blesses the next call only, min_score 0.90,
  unknown calls held 60 s, fresh 120 s, fold 600 s; edge model / Rayleigh
  fade off. Numbers, bench and rejected tries: `docs/LIVE-AIR.md`.
- **Visitors sign in** (`[visitors] login`, default on; `src/headless/visitors.c`,
  the gate in `web.c`): a client that is neither a manager nor from
  `free_from` (default the private nets) without a proxy gets the page but
  401 on status/stats/spots and a closed waterfall until it signs in with a
  call (3–15 of A–Z0–9/, a digit and a letter) — an HMAC-signed HttpOnly
  cookie, 30 days, key in the state dir. Visits (call, address, time, the
  waterfall windows/audio watched ≥ 10 s) go to `visitors.tsv`, refusals to
  `visitors-failed.tsv` (≤ 30/min); the Log tab shows both, and Statistics
  lists the visitors under its table: whole at home (LAN, manager), from
  outside the last 24 h's calls and how long they stayed only (narrow
  tables side by side, `#stats-vis-cols`). At home both start with the ten
  calls that stayed longest in all (/api/visitors `top`: every visit the log
  keeps summed a call, 25 sent; `visTopRows` drops the station's own call,
  its /P forms too — 2026-12-07, Dan). The visitor's
  call is in the header and, from another DXCC, a star on the map that AUTO
  zooms to. From outside (signed in or not) the status and history come
  without the machine readings — packets/s, the listeners' CPU, CW v4's
  load, the Red Pitaya's load and the disk; the CPU load and IQ lost go
  out (stats.json's CPU series since 2026-12-07, its losses since 12-09,
  status.json's `cpu_*`, `cpus`, `lost_pct` — the workers' too — since
  2026-12-17, Dan: the Workers table showed "–" from outside); the CPU temperature
  and the thermal guard go to everyone since 2026-11-21 (`SkimHdWebWho`
  PUBLIC / LOCAL / MANAGER in the GET hooks). `[feed] address` (host:port or
  a telnet/http(s) URL) is the feed's address in the header, for everyone.
  Rules: `docs/WEB-SECURITY.md`.
- **Seats** (`[access]`, 2026-12-04, Dan; `web.c` seat_*, Settings → Visitors
  → Access): a window of the page from outside free_from (never a manager
  or the LAN) holds a seat — its id sent by app.js's wrapped `fetch`
  (`X-Sk-Seat`, sessionStorage `skseat`) and `?seat=` on the waterfall's
  socket; `per_ip` 1, `users` 20, `max_min` 0 (= no limit), `busy_min` 5
  while full and someone was refused (the oldest first); idle 30 s = free,
  `POST /api/seat leave=` (pagehide beacon). Refused: 429 `seat` + why
  (ip/full/time) → the `#access` card (why, the GitHub link, retry every
  15 s; "time" comes back as a new window on a click); status.json
  `access`. Gate `visitors` (its seats part, the clock moved by
  `skim_hd_web_access_skew`).
- **Adaptive RTTY** (`[decode] rtty_adaptive`, default off;
  `src/headless/governor.c`): the RTTY decoders are on at each full UTC
  hour and at start for `rtty_adaptive_minutes` (2); more than
  `rtty_adaptive_spots` (100) RTTY spots on all bands keeps them on, else
  off till the next hour. A paused mode gets no IQ (`Dec.paused` in
  `rx_iq_cb`; its engine thread idles) and is NaN in the stats.
- **The CPU's turbo and top frequency** (2026-11-28 at Dan's request;
  `[cpu] turbo=on|off`, `max_mhz=` (0 = the CPU's own top), empty = left
  as it is; `src/headless/cpu_ctl.c`, Settings → System → CPU, gate
  `cpu-ctl`): set at the start (`skim_hd_cpu_apply`), nothing put back —
  intel_pstate's no_turbo, else cpufreq/boost; every policy's
  scaling_max_freq, clamped to cpuinfo after the turbo. Root's files: a
  one-time `/etc/tmpfiles.d/ionospotter-cpu.conf` (`z … 0664 root <group>`,
  `skim_hd_cpu_grant_command`) lets the user's group write them at every
  boot; /api/config `cpu` shows the state and the command, the log warns,
  `--install-service` offers it. `SKIM_CPU_SYSFS` = the gate's stand-in.
  hra2 (i5-1135G7, intel_pstate) had no_turbo=1 set by hand on 2026-11-28.
- **The thermal guard** (`[thermal] enabled`, default off; `governor.c`):
  the 5-min mean of the hottest CPU sensor over `limit_c` (empty = the
  sensor's crit − 15 °C, 85 on coretemp; else 80) now and for 3 of the
  last 5 min (counted in a window — a dip under the limit does not restart
  it; counted on end, 2026-11-20 it held one band off for 70 min at minute
  peaks of 85–100 °C and never paused the next) pauses the
  local band with the fewest spots a minute (CW + RTTY, over the minutes
  of the last 30 it decoded), 10 min later the
  next; one always stays. The drop each pause brought (10 min after) is
  its hysteresis: it comes back (LIFO) once the mean holds ≤ limit −
  max(drop, 5) − `restore_margin_c` (3) for 20 min. hra2 (2026-11-20):
  mean ~78 °C, minute peaks up to 100 — so the mean, never the peak.
  The rotation (2026-11-22 at Dan's request; `probe_every_min` 30, 0 =
  off, `probe_min` 5): a paused band has no spots, so on a machine hot
  all day it never came back; one paused that long is on for 5 min in
  place of the weakest band decoding (same CPU) and stays if it spotted
  more a minute (≥ 2 spots), else each goes back. 5 min, because an open
  band spots in its first minute (hra2 11-22 after a restart). The
  Status table marks it TEST; pause/restore wait during a test.
- **WSPR** (`[wspr] enabled`, default off — since v0.9.0 the matrix decides its bands, and it reports under [feed] call / [station] locator, see the matrix bullet; `src/headless/wspr.c`,
  2026-11-21 at Dan's request): every WSPR-2 dial (WSJT-X's list) whose
  dial + 1500 ± 150 Hz lies inside 45 % of the rate around a received
  band's centre (the first receiver once) — at 96 kHz from the low edge
  that leaves out 20/15/10 m. `rx_iq_cb` → shift, WDSP to 12 kHz, then 375 Hz;
  a 114 s capture from each even UTC minute (the wall clock, the arrival
  smoothed) → a `.c2` file → `ionospotter-wsprd` (WSJT-X 3.0.2's wsprd,
  `vendor/wsprd/`, C only: the Fortran OSD is a stub, never called; `-C 500
  -w`, `deep=true` adds -d, `subtract=false` adds -s; nice 10) on one thread, band after band. Spots 24 h in memory +
  `<state>/wspr.tsv`; `/api/wspr` = the stations (Statistics, under the
  bands' table, and the ladder's WSPR part); each decode also goes to the
  page's spot log (`wspr_spot`: [filter], once a call and band in 10 min,
  through the telnet feed as `WSPR -21 dB DE` when [feed] telnet has WSPR,
  never the RBN port) — the map and the DX cluster
  show WSPR as FT8 (2026-11-28, Dan); the heat map keeps counting the
  stations, not those spots; [feed] wsprnet (the matrix) posts each spot to WSPRnet
  (`function=wspr`, as WSJT-X) under `[wspr] call`/`locator` (empty = the
  feed's call, the station's locator — needed then); a failed post waits
  for the next cycle. The `.c2` stores Q negated (wsprd's convention) —
  the `wspr` gate decodes two synthetic signals at 48 and 192 kHz, so a
  mirrored spectrum fails it. Needs a live check on air.
- **FT8/FT4** (`[ft8] enabled`, default off — since v0.9.0 the matrix decides its bands, and it reports under [feed] call / [station] locator, see the matrix bullet; `src/headless/ft8.c`,
  2026-11-22 at Dan's request; the decoders — also JS8's and JTTY's — are
  built `-O3 -funroll-loops` since v0.11.2: the same messages for 59 % of the
  CPU, the LDPC code's OSD search is 70–80 % of a cycle; -march, -flto gave
  nothing, measured on recorded 40, 80, 160 m 2026-12-05. What else was
  measured that day, the eight phase-p0 pairs, 3 min each, FT8, messages
  and the decoder's CPU: the combination at depth 1 / 2 / 3 = 884 / 1110 /
  1169 for 12 / 32 / 94 s; merged at depth 1 / 2 / 3 = 1022 / 1251 / 1314
  for 32 / 94 / 277 s — merged at depth 2 costs what the combination does
  at depth 3 and decodes 7 % more; depth 3 on a band with nothing costs
  0.5 s a cycle and stream (syncmin 1.3: noise candidates through the OSD)
  against 0.05 at depth 2. Tried and NOT worth it: the antennas at depth 1
  beside the combination at 2 (1172 for 53 s: −6 % for −43 %, the crowded
  80 m pays), one decode of the whole cycle in place of jt9's three stages
  (55 % of the CPU, but −6…−10 % on a crowded 80 m — depth 2 in three
  stages decodes more than depth 3 in one for the same CPU), one process
  kept over the cycles (−5…−10 % CPU and the hashed calls resolved, the
  same messages otherwise), and for merged "the combination first, its
  messages subtracted from each antenna's audio before that is decoded"
  (ft8d_main with `subtractft8`, 40/30/80 m: 95 % of the CPU and 95 % of
  the messages — the time is not in the signals that decode, it is the OSD
  on the candidates that do not). What did pay: the OSD itself in C —
  `vendor/wsjtx-ft/osd174_91_c.c`, upstream's `osd174_91.f90` step for step
  on bit-packed words, linked in its place (the Fortran file stays,
  unpatched, for the gates `osd-c`, `osd-c-k77`, which run both on the same
  inputs): the decoder's output byte for byte the same, its CPU 76 % at
  depth 2 and 57 % at depth 3 on top of -O3 — Dan, 2026-12-05: "navrhy na
  zmeny v workflow dekodovani, pripadne prekladu do C". Not the whole
  decoder: gfortran's code is gcc's, only that routine was the time; what
  leads the profile now is `gen_ft8wave` (the waveform for subtraction).
  Never -ffast-math on that file: its sums are upstream's, in order): every FT8/FT4 dial (WSJT-X's list) whose
  dial + `lo_hz`…`hi_hz` (200–3500) lies inside 45 % of the rate around a
  received band's centre (`bands=`: only the [bands] names listed —
  2026-11-22, Dan: one band first, hra2 runs hot). `rx_iq_cb` → shift, WDSP to 12 kHz (240 taps),
  a sharp 12 k → 12 k filter (800 taps: nothing below the dial, or USB's
  mirror hears it; WDSP's taps, run since 2026-12-06 as a partitioned FFT
  convolution — 120-sample partitions, FFT 240, no added delay, ~1e-15 off
  the direct sum, gate `digi-rx`: a front end 1.3 → 0.4 % of a core at
  96 kHz, 1.5 → 0.6 at 384; what is left is the shift and the 240-tap
  decimator), back up and the real part = USB audio, the dial at 0 Hz;
  each UTC cycle (15 s / 7.5 s) → a WAV → `ionospotter-ft8d` (WSJT-X 3.0.2's
  classic ft8_decode / ft4_decode in Fortran, `vendor/wsjtx-ft/`, driven as
  jt9 does from disk; not ft8_lib — half the decodes on a busy band) on a
  pool of `threads` (2), nice 10; a cycle still waiting when its dial's next
  one is done is skipped (counted). Every station that sends (CQ caller, the
  2nd call of a standard message; no hash `<…>`, no AP decode) is a spot
  once a call+band+mode in 10 min, at dial + its audio frequency, on the
  telnet feed as `FT8  -12 dB  CQ` / `DE` (`skim_rbn_feed_spot_digital`, the
  CW line byte-identical) — never on the RBN Aggregator's port (RBN takes
  FT8 its own way); [feed] telnet without FT8/FT4 = the page only. Off on a worker (the hub
  decodes its IQ), off with the thermal guard's band. Decodes of 15 min for
  the page (`skim_hd_ft8_decodes_json`); status.json `ft8`. Real air
  (golden, depth 2): busy 20m ≈ 41 FT8 decodes a cycle, the decoder ≈ 16 %
  of a core for 20m FT8+FT4, the DSP ≈ 3 % a band. `ionospotter-ft8-replay
  FILE.cf32 [--keep DIR]` is the bench. The page: Settings → Decoders → FT8 / FT4
  (the dials the bands take, live), FT8 and FT4 parts in the
  bands' ladder, FT8/FT4 in the heat map (weighed as WSPR) and the DX
  cluster's mode filter (its dB floor −30 since FT8), the windows violet on
  the waterfall ("FT8 RX"); the FT8 palette (`web/ft8-palette.js`; FT8 in
  the bar, a click on an FT8/FT4 spot) is WSJT-X's Band Activity from
  `/api/ft8?dial=&since=` — it narrows the waterfall to the dial's window,
  draws each cycle's start and stamps each sender upright on its trace into
  the picture, and gives the view back on close. [feed] pskreporter
  (`src/headless/pskreporter.c`) reports the stations heard to PSK Reporter
  as WSJT-X does: IPFIX over UDP to report.pskreporter.info:4739 (the page's
  templates: receiver R1, sender with sNR/iMD/locator), one source port, a
  datagram every 5 min (not on the clock's minute) or when full (1400 B),
  the templates in the first three and hourly, each call once an hour a
  band and mode, its locator from any message it sent; under `[ft8]
  call`/`locator` (empty = [feed] call, [station] locator — needed then);
  `pskreporter=host:port` is the gates' stand-in (a datagram a second).
  While it uploads, Status links the spotter's own PSK Reporter map beside
  the WSPR link (status.json `pskreporter` call + square: callsign, azcenter,
  mapCenter 27° S / 20° E of the square as Dan's JO60 link; links in the
  links' colour, not red — 2026-12-02).
  Needs a live check on air.
- **JS8** (`[js8] enabled`, default off — since v0.9.0 the matrix decides its bands, and it reports under [feed] call / [station] locator, see the matrix bullet; `src/headless/js8.c`, 2026-11-24
  at Dan's request — "deep detection below the noise, no compromise"; plan
  `~/.claude/plans/vytvor-navrh-implementace-dala-noble-cascade-of-00096061-18cd-49d6-99b5-04c8ff11949c.md`,
  decisions and numbers `docs/JS8.md`): every JS8 dial (JS8Call's list,
  `SKIM_JS8_DIALS`) a received band holds (`bands=` as [ft8]), in all four
  submodes at once — normal 15 s, fast 10 s, turbo 6 s, slow 30 s — from
  one front end a dial (`src/headless/digi_rx.c`: ft8.c's DSP lifted out,
  several UTC periods from one dial; FT8 stays byte-identical). Each period
  → a WAV (a subdir per submode: periods start together) →
  `ionospotter-js8d` = JS8Call-improved's decoder core (`vendor/js8call/`:
  WIFILT's pinned upstream subset + its Qt-free decoder_shim, JS8.cpp
  sha256-pinned and cut by `extract_core.py`; C++20, Boost headers,
  Eigen's Dense part), one process a dial kept running (`--serve`,
  `SkimHdHelperServer` in helper_run.c: jobs on stdin, every answer ends
  with `<DecodeFinished>`) — its soft combining sees earlier periods, and
  it costs a tenth of one run a period (golden 20 m: 14 s vs 144 s CPU for
  600 s, all four submodes). The helper prints raw frames (12 alphabet72
  characters + 3 transmission bits + quality = 1 − hard errors/60);
  `js8_unpack.c` reads the sender (heartbeat/CQ, compound, directed from,
  compound-directed via the compound before it), checked against WIFILT's
  js8-protocol.js. A frame under `clean` (0.80) is deep: its call goes to
  the page at once, to the telnet feed (`JS8  -18 dB  CQ|DE`, never the
  RBN port) and PSK Reporter (`upload`, under [ft8] call/locator) only once
  confirmed — a second decode in another period within 30 min, MASTER.SCP,
  or `<state>/js8-known.tsv` (confirmed on JS8 in 90 days). Once a call and
  band in 10 min. status.json `js8`, `/api/js8?dial=&since=` (raw frames),
  stats v7 mode 3. The page: JS8 (gold) in the ladder, heat map, DX
  cluster, Statistics (the digital chart FT8 up / JS8 down), the waterfall
  ("JS8 RX" windows, a JS8 button) and Settings → Decoders → JS8; the JS8 palette
  (`web/js8-palette.js`) puts the frames back into messages with WIFILT's
  `web/js8/js8-protocol.js` + JSC dictionary (copied unchanged —
  `web/js8/VENDOR.md`). Off on a worker and with the thermal guard's band.
  `ionospotter-js8-replay FILE.cf32` is the bench (`--b B.cf32 [--digital
  merged]`: a recorded pair the product's way). Needs a live check on air.
- **JTTY** (2026-11-30 at Dan's request; a band's `jtty` in [bands], the
  matrix's JTTY column; `src/headless/jtty.c`): WSJT-X 3.3's asynchronous
  keyboard mode (4-GFSK, 31.25 Bd, 1.888 s frames). Every JTTY dial
  (WSJT-X's FrequencyList, `SKIM_JTTY_DIALS`) a band holds (dial + 200…2800
  Hz inside 45 % of the rate) is decoded all the time: digi_rx's stream
  mode (`skim_digi_rx_set_stream`: 100 ms blocks, a slow AGC) → a queue →
  a writer thread → `ionospotter-jttyd`'s stdin (one process a dial, kept
  running; an IQ gap becomes silence, over a minute a new helper) → a
  reader thread. `ionospotter-jttyd` = WSJT-X's own receiver
  (`vendor/wsjtx-jtty`, v3.3.0-beta5 d89fe30ca — WIFILT's port's pin — 25
  files byte-identical) driven by our `jttyd_main.c` over the receive
  context's C entry points as WSJT-X's stream session does; it searches
  1500 ± 300 Hz (the calling window) and the fixed 1350/1650 Hz channels;
  lines `U id state freq snr start latest text` (growing → complete /
  expired / ended). A message naming its sender ("… DE CALL", "CQ …
  CALL", "CALL CQ"; a valid call) is a spot once a call+band in 10 min, at
  dial + freq + 47 Hz — since 2026-12-09 (Dan: "zda se mit ech znacek
  malo"; hra3's last 200 JTTY spots: 124 one-frame "TU/CQ X CQ", 96 of them
  at −16/−17 dB with calls like P50EKO, ZZ9ZZW; OK7P, I4K, F8CP cut off a
  growing message) only from a closed word (`skim_jtty_sender` whole), and
  a message of one frame (latest − start < a frame: a call atom under a
  12-bit CRC) only once confirmed — the call in another message within
  30 min, MASTER.SCP, or `<state>/jtty-known.tsv` (90 days); status.json
  `jtty.held` counts the ones not confirmed; to the telnet feed as `JTTY -12 dB CQ|DE` (route
  bit `SKIM_HD_R_JTTY`; never the RBN port), PSK Reporter as mode `JTTY`
  (2026-12-20, Dan: "přidej JTTY do pskreporteru" — no ADIF mode yet, but
  PSK Reporter's map had 16 JTTY reports of other receivers in a day; on by
  default, a config that names its modes keeps them; the spot's frequency,
  the locator the one kept for the call; gates `config`, `pskreporter`),
  the map, the DX cluster, the archive. status.json `jtty`,
  `/api/jtty?dial=&since=` (messages, 15 min). The JTTY palette
  (`web/jtty-palette.js`) shows them with WIFILT's receive log
  (`web/jtty/jtty-rxlog.js`, unchanged — `web/jtty/VENDOR.md`), the window
  left, the palette right. Per-mode schedules (`20m.jtty=`) are not there
  yet (Statistics: v13). Gate `jtty` (upstream's sjtty → IQ → spot).
  ~8 % of a core a dial on noise. Needs a live check on air.
- **OHF** (2026-12-11, Dan: "přidat nový dekodér OHF z WIFILT — originální
  verzi do core, wifilt portovanou do js do prohlížeče … v DX clusteru jen
  velikost … zprávy ukládat na disk (ne do tmp)"; then "po prvním přihlášení
  defaultně aktivovaný/viditelný mód"): NT7S's open-hf-2800 (MIT, pin
  50a75f4 v0.6.1-beta.3 since 2026-12-23 — d9922de v0.6.0-beta.3 from
  2026-12-20, whose bursts were c1f4a3d v0.5.4-beta.1's = WIFILT 8a3dc1b's;
  915d574 / 1b34d67 until
  2026-12-18, 5ae4fb7 / dee586d until 2026-12-15) receive path ported to C in `src/ohf/`
  (ohf_core/ohf_demod/ohf_rx, ohf_tx only for the gates; `-O3
  -ffp-contract=off`; gate `ohf`: upstream's vectors, its RX fixtures
  (`tests/ohf/rx/`, v0.5's Rust golden_parity) and WIFILT's captures,
  `ohf-js`: the browser's `web/ohf/` on the same stream, burst for burst).
  Upstream v0.5 is Rust (its Python is the reference no more); the wire
  is unchanged; its receiver fixes are in the C (2026-12-15, Dan: "co je v
  novem vydani OHF … aktualizovany seznam kmitoctu"): a header whose
  block count does not add up refused (`header_is_consistent` — the C read
  past its LLRs before), a CW carrier in the wide channel notched
  (`suppress_narrowband_qrm`, ≤ 2 notches, the raw burst tried too:
  `OhfDecodeResult.notches`), the coherence over the active taps debiased,
  each HARQ candidate on its own entry copy (`ohf_harq_entry_clone`).
  v0.5.4-beta.1 (2026-12-18, Dan: "zkontroluj zda se zmeny netykaji
  implementace … jak jadra tak webove paletky", then "udělej 1 až 3,
  včetně WIFILT"): a narrow burst's UW channel estimate debiased (57656a8;
  `estimate_uw_cirs` nData ≤ 32: each tap's prior from the UW power-delay
  profile less its LS noise gain, a per-tap regularisation, the SNR from
  the debiased power — it read ~2 dB high on G0; `ohf_uw_cir_probe`, gate
  `ohf` runs upstream's own test), the same in WIFILT's JS (`ohf-js`
  burst for burst), the new band plans, v0.5.3's file abort (below).
  `ionospotter-ohfd` (src/ohfd_main.c + `src/headless/ohf_l2.c`: L2 Wire v2,
  CBOR, zlib/zstd, files put together from overheard DATA bursts, SHA-256
  checked; v0.5's QSY_REQ/QSY_ACK, streams BULLETIN 13 / RELAY 14 — a
  relay's text "from ORIG: …", a bulletin's header "BULLETIN title — N B
  in K blocks, by ORIG" (`ohf_l2_dgram_text`), its blocks not put
  together —, 16 KiB unpacked a subframe at most (`OHF_L2_MAX_DECOMP`);
  v0.5.3's file abort: a STREAM_RESUME {abort, side, epoch} closes the
  stream the side names (`stream_abort`), its half file `.incomplete`, a
  new epoch or offset 0 after it starts the next one whole;
  gate `ohf-l2`) — one kept-running helper a dial on digi_rx's
  12 kHz stream, lines B/F/T/X/S (ohfd_main.c's head), as JTTY
  (`src/headless/ohf.c`). Dials `[ohf] dials` (blank = every calling
  frequency of upstream's band plan profiles — us-fcc, uk-rsgb, iaru-r1/r2/
  r3, unrestricted —, 31 dials 1.838–50.330 MHz, 9 narrow, `n` where every profile
  naming it says narrow; `tools/ohf-dials.py UPSTREAM` prints the table for
  ohf_dials.c and app.js's `OHF_DIALS`, which must stay equal;
  `SKIM_OHF_MAX_SLOTS` 48; until 2026-12-15 the four trial dials 7.088,
  10.133n, 14.115, 28.110; `n` = narrow slots only; `none` = none). Settings
  → Decoders → OHF shows them as a table, a tick each (Dan, 2026-12-15:
  "seznam kmitoctu a zaskrtavatko pro enable"; `ohfDialsFill`/`Compose` in
  app.js, the hidden `ohf.dials` field): every tick on and no own dial =
  blank (a new band plan dial comes by itself), else the ticked + "Other
  frequencies" written out; Save's summary says which go on / off. `narrow`; a band's `ohf`
  token, matrix column, route bit `SKIM_HD_R_OHF` (telnet, archive, PSK
  Reporter — since 2026-12-18, Dan: "aktivuj posilani spotu do
  pskreporteru", on by default: as upstream's reporter, mode OHF2800 or
  OHF500, a narrow burst's SNR −7.8 dB, the frequency dial + carrier +
  CFO, a beacon's grid, a header alone or a non-beacon without payload not
  reported — `SkimHdOhfConfig.report` → `ohf_report` in headless_main.c,
  the hub's OHFX too; never RBN); in the default ini on every band, the DX cluster's
  OHF on at a first look (skdxc v8 once). A spot: a beacon (CQ, msg
  `BEACON`), a DGRAM to CQ (CQ), a file/chat/data's sender (DE) — the msg is
  the kind + size only (`DGRAM 21 B`, `FILE 8768 B`), once a call+band in
  10 min, a file once more (fold key " file"); SSID stripped. `[ohf] save`
  (on), `keep_days` 90, `max_mb` 1000: `<state>/ionospotter/ohf/YYYYMMDD.tsv`
  (texts b64) + `files/YYYYMMDD/HHMMSS-<src>-<name>[.incomplete]`;
  `/api/ohf` everyone (no text/name; the manager's has them, not gzipped),
  `/api/ohf/saved`, `/api/ohf/file` managers only (attachment, CSP
  sandbox; WEB-SECURITY.md); Statistics' Disk card category `ohf`
  (disk-hist.tsv a column more, the old 7 still read). The palette
  (`web/ohf-palette.js`): HERE = WIFILT's port in a worker on the
  waterfall's audio tuned 200 Hz under the dial, USB 3 kHz (`OhfPal.OFF`),
  or Fast RX (`RxDsp.feed(1500, 1450, 1700)`); STATION = /api/ohf; texts
  only for the manager. Gates `ohf-product` (synthetic beacon, DGRAM, a
  4-burst zlib file through 96 kHz IQ → spots, disk, download, `../`
  refused), `ohf-browser`. C ~1 % of a core a stream on noise (JS ~18 %):
  the burst search on FFTW (plans ESTIMATE, MEASURE from the 64th use), the
  CFO bank's coarse step 2, the narrow bank at 1280 points, one spectrum a
  scan for every narrow slot (decimation by folding), the resampler four
  outputs at once, AVX2 maxima, the bank's product and IFFT in float —
  2026-12-16, Dan: "vetsinu casu nic nectou"; 8.7 → 0.95 %, a merged
  helper 71 → 11 s CPU on 330 s; every step the same bursts to 6
  decimals (`ionospotter-ohf-sens --bursts`, 2484 synthetic bursts;
  `--noise` = the search's cost). **libohf only as a reference**
  (2026-12-18, Dan: "libohf jen jako referenci"): upstream's C SDK (the
  Rust modem, MIT) is never linked or shipped — `ionospotter-ohf-ref`
  (`src/ohf/ohf_ref.c`, dlopen, its ABI 1 declared there) +
  `tools/fetch-libohf.sh` (the SDK pinned by sha256 into
  /var/tmp/skimmer-iq/libohf/0.6.1-beta.3/; the asset's name changed with
  0.6), gate `ohf-ref` (skips
  without it): every gear and beacon libohf → ours (48 → 12 kHz,
  streaming) and ours → libohf, byte for byte (60/60 each way), the same
  noisy bursts to both (73 = 73 decoded, the SNRs within 0.1–0.7 dB; the
  debias off = G0 1.2 dB apart, the gate fails). **Merged**
  (`[phase] merged_ohf`, Dan "doplň slučování"): one helper a dial,
  `--streams 3`, framed chunks, a burst grouped across the streams and fed
  to one L2 reader (a file from both antennas' chunks), B line + det/hdr/pay
  masks → `alone`, `ohf.rx[].div` (PHASING.md "OHF merged"; gate
  `ohf-product`'s second half). **OHFD** (2026-12-20, Dan: "vysla nova
  verze OHF … implementuj je"; v0.6.0's Deep-SNR beacons, `src/ohf/ohf_deep.c`
  from `ohf-phy/src/deep_snr.rs` + `ohf-modemd/src/ohfd.rs`'s scan; the
  bursts and L2 unchanged in 0.6 — libohf 0.6 decodes as ours): 120 bits
  (Base-38 call + SSID, grid, power, seq 3 b, schema 0–7 + 38 b) + CRC-24Q,
  QC-LDPC(432,144) BP + OSD ≤ 3, 8-FSK 172 symbols, OHFD30/60/120 (27.5 /
  55 / 110 s), 2500–2700 Hz over the dial, no clock; gate `ohfd`
  (upstream's 8 vectors, its tests: async 48 k round trip, drifting CW
  excision, hum sideband, two at once, AWGN, noise, the scanner). In
  `ionospotter-ohfd --deep --digi-agc` on its own thread (a GAsyncQueue, 60 s
  behind = dropped, `E` dropped_s; a file on stdin waits): the last 130 s
  every 15 s of audio or 2.5 × the last scan (≤ 60 s; `SKIM_OHFD_SCAN_S`
  fixed), a frame once (call, seq, tier, ±3 Hz, start ±3 s) → `D` lines
  (`t hz tier snr drift stage call grid pwr seq schema raw brief json
  [det]`), `E` a minute; merged: the three streams' scanners on stream 0's
  turn, the det mask → `alone`. `--digi-agc` undoes digi_rx's stream AGC
  exactly (`SKIM_DIGI_STREAM_RMS`/`_TAU_S` in digi_rx.h; u = y²(1−α)m /
  (P² − αy²)): its 0.87 dB/s recovery after a loud burst ramped a frame —
  OSD only, found in the last scan. FFTW's planner: one lock for src/ohf
  (`ohf_fftw.h`, ohf_demod.c's — ASan caught the deep thread's plan
  racing the bursts' double free), plan lookups lock-free. Dials: deep =
  narrow, a `d` suffix, or the table's `deep` (every narrow dial + US 60 m
  5.3465 / 5.3715, upstream's "quiet shared Narrow/OHFD"; `tools/ohf-dials.py`
  4th C / 6th JS field), `[ohf] deep` (on; Settings → Decoders → OHF, the
  table's D column). A frame: a spot (cq, msg "OHFD60 TEXT", fold 10 min),
  `/api/ohf` kind `deep` (tier, call, grid, pwr, seq, schema, what, stage,
  drift; brief/raw/payload for the manager), status `ohf.deep`
  {dials, frames, scans, scan_ms, dropped_s}, PSK Reporter mode
  OHFD30/60/120 with its SNR as read (2500 Hz; OHF500's −7.8 dB is for
  narrow bursts), rf = dial + tone 0. Cost (2026-12-20, Dan: "jestli je
  to kvuli OHF, tak ho optimalizuj" — live 0.17.8, 7 deep dials merged on
  both antennas, ~21 % of a core each, ≈ 1.5 cores in the cluster): a
  stream's scans, the reference air's 280 s 23.2 → 6.8 s CPU, recorded
  80 m 48 → 14 s / 600 s, 20 m 16.6 → 5.7 s (~1 % of a core on a quiet
  band, 2–2.5 % on a busy one; merged × 3); every frame, the `--sweep` and
  the recorded bands' lines the same — a symbol's 8 bins as the first
  radix-8 stage (not an FFT of n), the chirp searches several chains side
  by side, BP's tanh/atanh by libmvec (dlopen, AVX2), OSD's elimination
  word by word and its distances from byte tables, the candidate search a
  row of bins at once, the refinement's 4 repeated points skipped. Its
  kernels twice, AVX2 and plain (a CPU without it: 2581 → 1812 ms a gate
  scan, AVX2 781), the same numbers; `SKIM_OHFD_GENERIC=1` = the plain
  ones and libm (gate `ohfd-generic`).
  `ionospotter-ohfd-test --gen FILE [RATE [CENTER]]` = the reference air
  (four frames, a birdie). The browser: WIFILT's `ohf-deep.js` (5303489; its port of
  ohf_deep.c, `OhfDeep.Scanner`; a pruned 8-bin DFT for the symbols' FFT,
  1.45 × the C's CPU, ~12–14 % of a core) behind `ohf-modem.js`'s `deep` /
  `bursts: false` / `deepFixedSec` → `"ohfd"` events; the palette's HERE runs
  it in a second worker on a D dial (`deepDial`), lines `oh-deep`; gates
  `ohfd-js` (vectors + the reference air at 12 / 8 kHz vs the helper, SNR
  ≤ 0.05 dB) and `ohf-browser`'s OHFD part (µ-law and Fast RX, the
  helper's four frames). A helper's stdin a pipe lets go of audio it falls
  60 s behind on — a gate gives it the file. Stats v14 mode 6 (above). Not done:
  per-mode schedule, HARQ rv2 in the streaming receiver ungated; an
  existing config gets OHF only once ticked. **0.6.1** (2026-12-23, Dan:
  "udělej port přijímače 0.6.1"; upstream 50a75f4 v0.6.1-beta.3 = the Open
  Spec `spec/OHF-001` with its golden vectors — gates `ohf`, `ohf-l2`):
  the narrow split-geometry gears 11–15 (N0, N1H, N2H, N4, N5: a payload
  block longer than the header's), the 12-byte Short-SACK (1.5 / 1.9 s;
  status `ohf.sacks`), a wide burst's 25-tap preamble equalizer (PRE25),
  the coherence on Re(), the TV threshold 0.996, the narrow debias up to
  nData 48, HDR_COMBINE_TTL 45 s; the same in WIFILT's JS (`ohf-js` burst
  for burst) and libohf 0.6.1 (`ohf-ref`).
- **The igate** (2026-12-23, Dan, after NT7S's offer of off-air IQ and test
  frames: "udělej port přijímače 0.6.1 a pak igate, lokátor 4 znaky";
  `src/headless/igate.c`, gates `igate`, `js8-aprs`, `ohf-product`, `js8`,
  `config`): receive only, off by default — `[aprsis] enabled`, `call`
  (blank = [feed] call's base + `-10`; ≤ 9, -SSID 0–15, no /P),
  `server` (rotate.aprs2.net:14580); `[sondehub] enabled`, `url`; routes
  `[feed] aprsis=` (OHF, JS8) and `sondehub=` (OHF), the default what each
  can take — the switch decides. **The passcode never in headless.ini**
  (its text goes into analysis.db and the datalog): `<state>/ionospotter/
  aprsis.pass` (0600), `POST /api/aprsis pass=|remove=1` (managers),
  checked with aprsc's hash against the call (/api/config `aprsis.pass`
  set | wrong | none). APRS-IS: TCP login with the passcode, path
  `qAO,<call>`, tocall APOHF1 / APJ8CL; OHFD frames by schema as upstream's
  `ohf-igate` (`aprs.rs`, `model.rs`: beacon/position = the locator's centre,
  balloon = its GPS fix + altitude/temperature/speed, weather, telemetry);
  OHF's APRS stream 11 DGRAM = a TNC2 frame re-pathed under its sender
  (`skim_igate_tnc2`, ohf.c's `.aprs`); the same frame once in 120 s, our
  own base call never, 256 queued for 300 s. JS8's @APRSIS GRID / CMD
  (WIFILT's js8-aprs-gate.js → `src/headless/js8_aprs.c`: a directed or
  compound-directed frame to @APRSIS, then its data frames on the same dial,
  submode and ±5 Hz, every period up to the last — a gap drops it; the data
  text Huffman or JSC with `web/js8/js8-jsc.bin` from the GResource, loaded
  only while JS8 may go to APRS-IS; a CMD's checksum16 right; the sender's
  frame clean or confirmed; GRID = the first locator of the text; no
  control characters; 600 s a message, 30 an hour — `tests/js8/
  aprs-vectors.txt` from WIFILT's modules by `make-aprs-vectors.js`).
  SondeHub Amateur: an OHFD balloon (schema 1) PUT as upstream's
  `sondehub.rs`, uploader [feed] call, its position **the centre of
  [station] locator's 4-character square** (Dan's word; never more), tried
  again 15/30/60/120 s, a 4xx dropped. Only the hub sends
  (`SKIM_HD_CLUSTER_OFF` turns both off on a worker, `aprsis`/`sondehub`
  in CLUSTER_KEEP; a worker's frames come up as OHFX/JS8X lines and the
  hub gates them). status.json `aprsis`/`sondehub` (public without the
  server, peer or error), Settings → Spots out → APRS-IS and SondeHub,
  Status links aprs.fi (`/info/a/<call>`) and SondeHub. Not done: a live
  check (NT7S's recordings).
- **The OHFD Skimmer Directory** (2026-12-24, Dan: "Implementuj odesilani
  OHF spotu na OHFD podle Jasona" — NT7S's ohfd.org, API v1 in
  NT7S/ohfd-org dfb7a27, MIT; open-hf-2800 v0.6.1-beta.6's
  `ohf-igate/src/directory.rs` the reference client; igate.c, gates `igate`,
  `config`, `ohf-product`, `headless-mock`): `[ohfd_org]` enabled (off),
  url (blank = https://ohfd.org; http only to this machine), web_url (a
  public https page), rig, antenna (≤ 64); route `[feed] ohfd_org=` (OHF;
  none = heartbeats only). Thread `skim-ohfd`: `POST /api/v1/heartbeat`
  every 10 min (`SKIM_IGATE_OHFD_HB_S`; new dials after ≥ 245 s, a failure
  again in 60 s, a 4xx at the next interval) while OHFD is scanned on a
  directory dial — `skim_hd_ohf_deep_live` (a slot's E or D line within
  150 s, a worker's lines too), every 30 s from headless_main.c
  (`ohfd_tick`) → `skim_hd_igate_ohfd_dials`; to ohfd.org itself only the
  canonical Narrow dials (`SKIM_IGATE_OHFD_DIALS`, ±200 Hz; a frame ±400 Hz
  of dial + 2600), another directory every dial. `POST /api/v1/spot` a
  frame (`skim_igate_ohfd_spot`: tx_call + tx_ssid, grid, pwr −30…60,
  tier, schema, telemetry by schema as upstream, rx_call = [feed] call,
  rx_grid = the locator's 4 characters — Dan's word, never more —, freq,
  SNR 0.1, ts_utc = the frame's start); a call the directory's
  CALLSIGN_RE or placeholders refuse is skipped (`skim_igate_ohfd_call`),
  our own base call never, the same frame once in 120 s; a 4xx but 429
  dropped, else 3 tries (15, 30 s; 429 a minute), 30 min at most.
  **The token never in headless.ini**: `<state>/ionospotter/ohfd_org.token`
  (0600, `POST /api/ohfd_org token=|remove=1`, managers; /api/config
  `ohfd_org.token` set | none); optional — the first heartbeat with one
  claims the call, after that the directory answers 403 without it (no
  auto-made token: a lost state dir would lock the call). status.json
  `ohfd_org` {call, state idle|starting|online|failed|refused, dials,
  heartbeats, claimed, spots_24h, sent, deduped, dropped, skipped…; url,
  error for the manager} or {state off, why} (no locator, no call, a
  call it refuses). Only the hub sends (CLUSTER_KEEP, CLUSTER_OFF). Status
  links ohfd.org while online; Settings → Spots out → OHFD Skimmer
  Directory (New makes a random token in the field). Since then
  `h->igate` is behind `igate_rw` (GRWLock): the OHF/JS8 threads read it
  while igate_start (a POST of the passcode or the token) replaced it.
  Our bodies pass ohfd-org's validate.js. Not done: a live heartbeat (needs
  Dan's word: it lists OK1HRA online publicly).
- **The inbox** (2026-12-24, Dan: "na js8 a ohf sledovat adresáty zpráv …
  uloží se do inboxu a lokálně nebo po zalogování managerem se zobrazí v
  hlavičce výrazné upozornění"; `src/headless/inbox.c`, `js8_inbox.c`,
  gates `inbox`, `ohf-product`, `headless-mock`): `[inbox] enabled` (on),
  `calls` (blank = [feed] call's base; calls, @GROUPs, #NAMEs, ≤ 16,
  `skim_hd_inbox_call_ok` inline in inbox.h); a call matches by its base
  (-SSID, the longest /-part: OK1ABC = OK1ABC/P = OL/OK1ABC = OK1ABC-7), a
  group itself only. JS8 (js8.c `inbox_frame` beside `aprs_frame`, after
  WIFILT's js8-inbox.js/js8-relay.js): a directed or compound-directed
  message put together from its frames (a channel = dial + submode + df
  ±5 Hz, 4 periods quiet = out; a frame missing "…" + partial, a wrong
  checksum16 marked, a deep unconfirmed sender marked; a header decoded
  again — merged — opens nothing, `Done` 2 periods); for the call, `>`
  relayed for it (its hop in the text), `MSG TO:` left with another station
  for it (via = that one); HEARTBEAT SNR not kept; vectors
  `tests/js8/make-inbox-vectors.js` from WIFILT's js8-protocol.js. OHF:
  ohf.c's `text` callback, every T and X line (src, dst, kind, text, the
  saved file's path, `link` = a chat's pieces merged within 300 s, `whole`),
  the hub's injected lines too. Kept in `<state>/ionospotter/inbox.tsv`
  (0600, the newest 1000, the same text from the same sender once in
  30 min, the last id in its header — ids never given twice); status.json
  `inbox` {calls, n, last, last_t, last_from, last_mode} for the LAN and the
  manager, null from outside; `GET /api/inbox?after=&limit=` the LAN
  (client_local) and the manager only, `host_ok`, never for another site's
  page, not gzipped, a file's path for the manager alone; `POST /api/inbox`
  delete=/clear=1 the manager's. Read = per browser (localStorage
  `skinbox`, the highest id shown — no POST from a viewer): the header's
  `#inbox-note` (in `.title`, so a phone sees it) amber and pulsing "✉ N new
  messages from X" while unread, the title "✉ N · …", the folded bar's
  strip amber, else a quiet "✉ N"; its dialog `#inbox` (the manager: × and
  Delete all, the file's download). Settings → Station → Inbox: the field
  shows the station's call while blank and saves blank while it is that
  (`inboxPrefill`, formBody). Off on a worker (CLUSTER_OFF): the hub's
  decoders get its frames.
- **Updates** (`[update]`, default `mode=auto`, `hour_utc=3`;
  `src/headless/update.c`, 2026-11-22 at Dan's request): once a day the
  GitHub API's latest release of ok1hra/ionospotter; a newer one is
  downloaded beside `$APPIMAGE`, checked against the asset's `digest`
  (none = refused) and run once (`--version`, `--check-config`), then at
  the hour renamed over the running file (old one `.prev`) and exec'd
  (`skim_hd_update_exec`: every fd close-on-exec, so the old FUSE mount
  goes). Three crashes before 15 min of running roll back and skip that
  version. Only a release AppImage updates — `-Dbuild_suffix` (build.sh
  sets `-g<commit>`) marks a dev build, which only reports. Managers only:
  GET/POST `/api/update`. Gate `update` (file:// mirror, fake AppImage).
- Opt-in and without a live verdict: the tone splitter (`SKIM_TONE_SPLIT=1`)
  and the narrow focus slot (`SKIM_TONE_FOCUS=1`, implies the splitter).

## Releasing

One artifact: the AppImage (`packaging/appimage/`; deb, rpm and the AUR
package went with the GUI, 2026-10-22). Running skimmers update themselves
from it (`[update]`): the asset must be named exactly
`ionospotter-X.Y.Z-x86_64.AppImage` and the release must be neither
a draft nor a prerelease (a prerelease = testing by hand). Tag first; `gh release create
--verify-tag --notes-file` right after the tag push, so CI (build.yml) builds
the AppImage in debian:12, smoke-tests it in a clean debian:12 and attaches
it to the curated release instead of an empty one. Release titles carry no
epithet: "IonoSpotter 0.7.0", tag message "release: v0.7.0". A new
pinned download (linuxdeploy, ONNX Runtime) = new URL + sha256 in
`packaging/appimage/build.sh`. Before tagging, `tools/update-ssn.sh` renews
the built-in NOAA sunspot prediction (`data/`, VOACAP offline) — commit it
with the release. After CI attached the AppImage, Dan signs the
attached file with the release key (minisign, its own password on it; never
on GitHub or CI, never readable by a user that runs IonoSpotter) and
uploads the `.minisig` (README "Making a release"); without it every
IonoSpotter refuses the release.

A version tagged anywhere — a worktree on hra2 included — goes into main
and to GitHub (main + the tag) the same day, even when it is only built and
run by hand: v0.9.0 and v0.9.1 were tagged, built and running on hra2
(branch release-0.9.0, worktree skimmer-rel-wt) while main moved on
without them and GitHub stayed at 0.8.15 — merged and pushed 2026-11-28.
Before a release, `git log origin/main..` and `git branch --no-merged main`
in every clone and worktree (hra2 too) show what is still only local.

## User documentation

- **`docs/MANUAL.md`** (2026-12-06, Dan: "kompletní strukturovaný manuál
  … výřezy screenshotů … z běžící aplikace"): the web interface for a user,
  English, tab by tab — Introduction (who sees what), The top bar, Status,
  Waterfall (palettes, phasing), Statistics, Settings (manager: saving, the
  guide, the seven tabs), Log / About / the link, Troubleshooting. 35
  screenshots in `docs/manual/` (PNG; the waterfall-heavy ones JPEG q 0.86),
  taken from the live hra3 instance (0.11.2, 160/80/40 m at night) with
  headless Chromium driven over its DevTools port; Settings signed in as the
  manager, nothing saved, the guide closed unsaved; no Log screenshot (it
  holds visitors' addresses). It is also a Claude doc on claude.ai (Dan's,
  private) — the two are not synced, the repo's file is the one that ships.
  A UI change that a manual section or screenshot shows: update that
  section, retake the screenshot from a running instance.
- **README structure** (2026-12-06, Dan: content, duplicates, structure;
  the manual linked prominently, the intro photo deleted —
  `docs/cw-skimmer.jpg` is gone): title, one paragraph, the **manual
  callout** right under it, Contents, then user-first — Highlights, What you
  need, Quick start (through the setup guide), Limits, The web page (a table
  of the tabs + Visitors/Access, Link, Settings, the manager's password), What
  it does (+ When IonoSpotter turns a mode off), How it works (block diagram,
  the signal's path in the code), Install / Updates, Run / First start / As a
  service / DeepCW, Running it on a public address, Reference (spot archive,
  callsign filter, data for development, feed gate, tools, compare, files,
  environment variables), Build / Making a release, Credits (the fork note
  is here), Licence. Each topic in ONE place: a new feature gets its bullet
  in What it does (a user-facing one also in Highlights if it is a headline),
  its keys in Reference or its own section, its page in the manual — never
  the same description twice. README prose says IonoSpotter (or spotter),
  not skimmer, except where it means CW Skimmer or RBN skimmers in general.

- **The presentation page** (2026-12-06, Dan): GitHub Pages from `main`
  `/docs` — https://ok1hra.github.io/ionospotter/ (`docs/index.html`, its
  pictures in `docs/site/`, `docs/.nojekyll`: no Jekyll, the other .md
  files are not rendered there; the manual is linked on GitHub). Six key
  features each with a screenshot (own receiver not a cloud, two antenna
  inputs, Auto phasing, neural decoders vs CW Skimmer, the web receiver, the
  own bitstream — "up to 24 slots", a bitstream for each board), then release / manual / live station
  (https://ionospotter.remoteqth.com); credits, NEVER the author (Dan's
  word). Dark, the app's green, Roboto Condensed. Screenshots for it come
  from Dan's `~/ionospotter/` (hra3) — crop the browser's bar and any
  header with the full locator (JO60WA: 4 characters only, everywhere
  public — 2026-12-06 a manual screenshot with it was purged from git
  history).
- **The app's links out** (2026-12-06, Dan): every link of the page that led to
  GitHub — the menu's "Web ↗", the logo's card, About, the sign-in, the
  offline and the access cards — goes to the project's page
  https://ok1hra.github.io/ionospotter (its text too); NEVER to the live
  station https://ionospotter.remoteqth.com — that IS an IonoSpotter, the
  link would point the page at itself (0.11.4, signed and released, did; 0.11.5 fixed it). The first-visit tips are three (`COACH` in app.js: eye,
  speaker, the 5-min age button); localStorage `skhints` = the keys read,
  comma-separated ("1" = eye + spk, from before). A tip outside what the screen
  shows (a phone, pinch-zoomed) scrolls itself into view as it appears
  (`coachReveal`, the visual viewport). Statistics shows a loading bar — a
  palette floating under the top bar since 2026-12-07, so the page does not
  jump (`stLoad`/`stGet`: the bytes of stats.json read, a sweep when the
  length is unknown; X-Sk-Length = the length unpacked). **gzip**
  (2026-12-06, Dan; `gzip_body`/`serve_gzip` in web.c, WEB-SECURITY.md
  "Compression"): the public data, the public db answers and the page's
  files when the client asks — stats.json ~3 %, app.js ~⅓; never a
  manager's endpoint (BREACH); no brotli (browsers ask for it over HTTPS
  only). **A phone** (2026-12-06): the page no wider than the screen — the
  tabs scroll in their row, the title wraps beside the icon, the ladder
  narrows under 560 px (then scrolls in .st-side), tables in their boxes;
  the manual's dbs-call.png was taken from a test build fed the live
  station's spots through its own /api/db/search (2026-12-06; retaken
  2026-12-15 with the SNR and continent fields: UR4QFP + the newest
  6000 spots imported as spots.tsv, the banner folded, 1600 × 1250);
  checked at 390 px on Status, Statistics, Waterfall (Settings not).
  **The search** (2026-12-06): one low line over the DX cluster on a
  lighter ground (`#dbs`), × clears the field; the results open in
  `#tab-search` (no nav button; a history step, Back closes it; the form
  moves there — `place()` in dbsearch.js — so one field, one state; the
  last question in sessionStorage `skdbs`, re-checked on a reload; since
  2026-12-15 (Dan) an SNR range `snr_min`/`snr_max`, a continent `cont`
  (`calls.cont` = cont.js's via dxcc.c `skim_hd_dxcc_cont`, kept by the
  writer — the helper cannot work it out; `meta.cont_sig` changed = all
  again; SPOTDB.md) and a `*` alone = no call, the newest 200 spots of the
  other filters — none picked, nothing): a whole
  call's charts (spots × band over time — Charts.columns up to 90
  buckets, else Charts.area — and Charts.line the mean SNR, from CALL's new
  `series` [[t, band, n, snr]] + `series_s`: an hour a bucket while the
  call's spots span ≤ 7 days, a young database, else a UTC day, a week a
  bucket over 400 days; the hours of the day; band × mode), a prefix's calls (a click
  searches one), the spots. Since 2026-12-15 (Dan: "SNR … nejde vynulovat
  … na celý formulář", "zaškrtávátko unique callsign", "šipky pro
  řazení"): **clear all** (`#dbs-reset`, while a field is filled) empties
  the whole form; **unique calls** (`#dbs-uniq`, SEARCH `unique=1`, never
  for a whole call): each call once, its newest spot, a page of calls by
  the cursor (a call never twice — dbq_main.c `uniq_take`/`uniq_cut`, gate
  `dbq` checks it against the plain search page by page, packed blocks
  and old live rows under them included); every column head sorts the rows
  loaded, ▴/▾ (`COLDEF`, `sorted()` in dbsearch.js; `skdbsv` keeps sort +
  box). The SNR fields lost `inputmode="numeric"` (a phone's keypad had no
  minus). **share** (2026-12-16, Dan: "ma mit tlacitko na sdileni
  vyhledavani"; `#dbs-share` beside CSV): the search shown — the question
  as asked (`S.asked`, keep()'s, not the fields edited since), unique
  calls, the sort — as `<page>#search?call=&band=&mode=&cont=&days=&snr_min=&snr_max=&unique=1&sort=&order=`
  (empty ones left out), copied (clipboard API on a secure context, else
  execCommand) and shown under the line (`#dbs-link`; a LAN host says the
  link opens there only — `lanHost`); a coarse pointer with
  navigator.share gets the share sheet. Opened, `linkParse` → `linkApply`
  in tick() once the db answers (a visitor from outside: after the sign-in;
  `hashchange` too): `fill()` (restore's checks, shared), the panel, one
  search, the hash dropped like `#listen=`. The counts beside the field
  wait while a search runs (from outside one question at a time: a 429 was
  kept a minute, the line empty) and retry a refusal in 5 s. Tried in
  headless Chromium against a mock station (4.7 k spots imported): link,
  fresh browser, Back, a bad link, a visitor through a proxy, 390 px.
  **A search summed up** (2026-12-17, Dan: "i generické dotazy typu
  #search?mode=OHF mají mít grafy …"): a call's start or a `*` gets a whole
  call's charts (`histBox` in dbsearch.js, shared with CALL's `callBox`) +
  a bar per band and a share column, from `/api/db/summary` (dbq_main.c
  `v_summary`: SEARCH's filters; band/mode/time alone = the hourly
  aggregate, every spot ever; more = the rows, live then blocks, stopped
  0.7 s before the limit → `partial`, `covered_from`; sums in integer
  tenths, so packing changes nothing — gate `dbq`), asked after the search
  (await: one question at a time from outside). A band's colour =
  `bandColors` (Statistics' place, the rest by wavelength) for the chart and
  the bars. 1.46 M spots: ≤ 0.8 s (SPOTDB.md).
- **`docs/cqww2026-extractors.html`**: the CQWW 2026 comparison (CW v4 +
  evidence extractor presets vs CW Skimmer Server, RBN referee; recall
  86.8 vs 81.0, bust 0.22 vs 3.01, 154.9 band-hours) — served by Pages,
  linked from README's CW bullet and the presentation page. Saved from a
  browser it held its rendered DOM AND its script (charts twice): the
  containers are kept empty, the script draws them.

## Layout

```
src/engine/   headless, GLib-only:
  tci_client   WS client, IQ ingest (true orientation), outgoing SPOT
  hpsdr_p1     HPSDR Protocol 1 UDP client (Red Pitaya) — the non-TCI IQ source
  fftw_lock    the one lock around FFTW plan creation/destruction
  channelizer  polyphase filter bank → complex baseband per channel
  decode.h     backend interface: channel → { text, confidence, freq, wpm/baud }
  decode_cw    CW backend (phase 1: v1 classical + v2 Viterbi)
  decode_rtty  RTTY backend (M7: Baudot FSK 45.45 Bd); later decode_psk
  decode_deepcw  DeepCW neural CW backend (Conformer + CTC via ort_shim/dlopen)
  station      per-frequency station tracker
  callsign     extraction + validation (RBN-grade)
  spot_out     TCI SPOT feed + RBN telnet feed
src/headless/ the product layer: config (headless.ini, one parser), source
              (IQ source interface) + source_hpsdr_p1 / source_mock /
              source_hub (a worker), hub (bands to workers), peers (other
              feeds), discovery (UDP 8075), record ([record] IQ to disk),
              switches (SKIM_* visibility), stats (7-day history), web
              (libsoup server), logring, scp_update (MASTER.SCP updater),
              wspr ([wspr]: WSPR beside, WSPRnet), ft8 ([ft8]: FT8/FT4
              beside, to the feed), digi_rx (a dial's 12 kHz USB audio in
              UTC periods), js8 + js8_unpack ([js8]: JS8 beside, deep
              frames confirmed), update ([update]: a
              newer release swapped in), rp_manage (the Red Pitaya
              over ssh: key, install, inputs, status)
rp/agent/     ionospotter-rp: the agent on the Red Pitaya (C, POSIX, static armhf)
rp/spike/     rp-spike: measurements on the board (F0), its PC-side scripts
web/          the web page (HTML, CSS, JS — built in as a GResource);
              web/neteq/ = WebRTC's NetEq in JS (the waterfall's audio)
tools/neteq-ref/  upstream NetEq built from the pin with stubs: compare.sh
              checks web/neteq/neteq.js against it bit for bit
logo/         the IonoSpotter logo (SVG); the GResource serves the icon (top
              left, a card on hover) and -logo-dark (the sign-in) as logo/…
src/headless_main.c  ionospotter: multi-band, no GUI (HPSDR P1 → N pipelines)
weights/      learned weights built into ionospotter (feed-gate.ini)
tests/golden/ the golden gate: real-air replay, byte for byte
vendor/wdsp/  in-tree WDSP copy (FFT + resampler)
vendor/wsprd/ WSJT-X's wsprd (the WSPR decoder → ionospotter-wsprd, a helper)
vendor/wsjtx-ft/ WSJT-X's FT8/FT4 decoders (Fortran → ionospotter-ft8d, a helper)
vendor/js8call/  JS8Call-improved's JS8 decoder via WIFILT's shim (C++20 → ionospotter-js8d)
vendor/onnxruntime/  ONNX Runtime C API header only (MIT) — dlopen at run time
```
