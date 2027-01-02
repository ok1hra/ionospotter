# IonoSpotter — project context

Instructions and context for Claude Code working in this repo. (Richard's global
`~/.claude/CLAUDE.md` rules also apply — consent before major/irreversible
changes, work in Czech with Richard, etc.)

## What this is

**This is Dan OK1HRA's fork** (ok1hra/ionospotter) of Richard OK1BR's
GTK4 skimmer. The fork has **dropped the GUI** (2026-10-22): it is
`ionospotter`, a multi-band skimmer without a GUI — a Red Pitaya (HPSDR
Protocol 1, or its own bitstream) streams up to 16 receivers, one pipeline
per band and mode decodes CW (v4.1 DeepCW by default) and RTTY, the digital
modes run beside them, and everything feeds one telnet cluster feed and the
uploads; status on the console and a web page. The plan for turning it into the product (web settings and statistics,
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

**`ionospotter-server` is called IonoSpotter Panorama** in every text a user
reads (Dan, 2026-12-27; "Server" sounded like a cloud service). Its binary,
asset, paths, unit and the `[server]` keys keep the old name for now —
running ones update themselves by it. → docs/SERVER.md.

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
  (`docs/REDPITAYA.md`). The one thing it does by itself (Dan, 2026-12-30):
  after IonoSpotter's own upgrade it brings an older agent of its own up to
  date (`[rp] auto_update`), never over a start.sh that is not ours.
  Since 2026-12-19 (Dan) the skimmer may also serve the IQ it receives to
  other programs on the LAN as a Red Pitaya (`[share]`, `docs/SHARE.md`):
  **a client of the shared IQ never reaches the radio** — its receivers
  are virtual; nothing it sends changes the board, the bands or what the
  decoders get.
- **RBN feed must never emit unvalidated callsigns** — M4 (validation) gates M6
  (RBN).
- **Commits are not GPG-signed in this fork** (Dan, 2026-12-04: "gpg
  pouzivat nebudeme", when development moved to hra3): commit without
  signing and do not check `%G?`. Upstream's rule (Richard, 2026-09-13:
  every commit and tag GPG-signed) stays upstream's. Releases are signed
  separately, with minisign, by Dan ("Releasing").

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

## Where things are written down

- **CLAUDE.md** holds the rules a session must know before it changes
  anything, and in "Current state" one entry a feature: what it is, where
  it lives, what must not break, the gates that guard it, and a pointer to
  its doc. No diary, dates, quotes or measurements there — unless the
  number is the rule (a limit, a default).
- **docs/** holds the rest: decisions with their reasons and who made them
  when, measurements, rejected tries, protocol and hardware facts (the rule
  in "Work queue" above).
- **A new feature**: its details go into the doc of its area (the entries
  below name them) or a new `docs/<FEATURE>.md`; its CLAUDE.md entry is 2–5
  lines (up to 8 with many binding rules), never more. **A change to a
  feature**: its doc first, the entry only if what the entry says changed.
  **Before changing a feature, read its doc.**
- "Current state" as it was before it moved to docs/ (2026-12-24, 180 k
  characters): `git show 7306b81:CLAUDE.md`.

## Current state

What the tree does today, one entry a feature: what it is, where it
lives, what must not break, and where its doc is. Anything still to DO
is a GitHub Issue; what was done and why is in git and in docs/.

### The engine and CW

- **The engine's milestones** — M0–M7 are in `src/engine/`: TCI ingest,
  the channelizer, CW (v1, v2), callsign extraction and validation (M4),
  the spot pipeline, the local telnet feed (M6), RTTY 45.45 Bd. M8 (the
  waterfall) and the engine's spectrum tap went with the GUI. "M4 gates
  M6" in the ground rules means these numbers. → "Layout" below.
- **CW engines** (`[decode] engine`, default and written ini `v4`; a
  band's `cw:<engine>`; `SKIM_CW_ENGINE`) — v1, v2, v3.1, v4.1 DeepCW,
  DeepCW v1: one backend a pipeline, picked once at `pipeline_new`; an
  engine that cannot run falls back to v3. DeepCW v1's model (AGPL) is
  never shipped, only fetched (`--fetch-deepcw-model`, sha256 at the pin in
  `src/headless/deepcw_model.c`). → docs/DEEPCW-V4.md ("The CW engines and
  the pick"), docs/CW-V3.md, docs/DEEPCW.md.
- **CW v4** (`src/engine/decode_cw_v4.c`, `dcw4_*.c`; `[decode]
  v4_workers`, `v4_guard`) — e04's DeepCW v2 narrow network as our own C
  forward pass, bit-exact to SDRIAK's port, encoder picked at run time,
  weights built in; words out whole; its call reader writes only
  MASTER.SCP calls. Int8 (Vojta OK1IAK's recipe) by default where the CPU
  has VNNI, AVX-512's bits = AVX-VNNI's; `SKIM_DCW4_INT8=0` = float. A
  CPU-independent reference runs `SKIM_DCW4_ISA=generic`, always float. A spot's speed is the word's own dit
  (`word_dit_text`), never the keying's level. Gates `dcw4-kernel`,
  `dcw4-stream`. → docs/DEEPCW-V4.md.
- **The text path's decoder and feed defaults** (`[feed] min_score`,
  `settle_nodict_s`, `fresh_s`, `fold_s`; pipeline.c `RBN_*_DEFAULT`) —
  chosen on live air against CW Skimmer Server (v0.6.0); they govern v2,
  v3 and v4 on the text path, not the evidence extractor's spots. The
  recordings decide a change, live air confirms it. → docs/LIVE-AIR.md.
- **The tone splitter** (`SKIM_TONE_SPLIT=1`, `SKIM_TONE_FOCUS`;
  `src/engine/tone_split.c`) — opt-in, no live verdict: two or three CW
  carriers in one channel get a slot and a decoder each; CW pipelines
  only, one engine thread while armed. Gate `tone-split`.
  → docs/WEAK-SIGNAL.md ("The tone splitter").
- **A band's threads** (`[decode] engine_threads`, 0 = auto;
  `src/engine/pipeline.c` `pf_for`, `pf_adapt_tick`) — a block's
  channelizers and channel chunks run on the engine thread + `skim-engine-h`
  helpers; auto starts by the band's width and grows with its queue. Byte
  for byte the single thread's (decodes joined in channel order); every
  helper acknowledges every round (`pf_acked`); auto's extras ≤ ¼ of the
  CPUs for all bands together; DeepCW v1 and the tone splitter stay on one;
  every FFTW plan create/destroy takes `skim_fftw_lock()`. Gates
  `engine-threads`, `engine-adapt`, `channelizer`. → docs/ENGINE.md.

### The extractors

- **The evidence extractor** (`[decode] extractor`, default `v2`;
  `rtty_extractor`, default `balanced`; `src/engine/callev.c`) — decides
  a CW v4 or DeepRTTY band's spots from the words: voices, turns, CTC call
  groups, the frequency's owner. Its spots skip the RBN gate, hold and
  fold; callers reach the page and archive, never the feed. `current` is
  no choice (`SKIM_EXTRACT=current` = benches only). A change of what a
  preset spots = its next tag (`skim_callev_preset_tag`); `pcal` is no
  spot's certainty. Gate `callev`. → docs/EXTRACTOR.md.
- **The learned preset, its own dictionary** (`extractor=learned`;
  `callev_gbdt_tables.h`, `callev_gbdo_tables.h`, `own_calls.c`) — v2.1's
  rules inside, a GBDT decides (`learned-0.2`; `-0.2o` once 7 days of the
  station's own spots are its dictionary, seeded from [db] by a child).
  **Offline only**: the RBN labels the training, never a run. CW only.
  Gates `callev`, `own-calls`. → docs/EXTRACTOR.md ("The learned decision
  layer", "Its own dictionary").
- **Extractor v2 and the shadows** (`[decode] extractor=v2`, `V2_KNOBS` in
  callev.c; `extractor_shadow` blank = strict, `extractor_shadow2` blank =
  gated, `rtty_extractor_shadow` blank = none) — v2 = balanced + its knobs;
  a shadow decides on copies of the same words and is never sent. RTTY
  refuses v2, gated and learned. Credit Rudy N2WQ, Vojta OK1IAK and Dan
  wherever v2 is described. → docs/EXTRACTOR-V2.md, docs/EXTRACTOR.md
  ("Accepted as preset v2", "RTTY").
- **Gated rule (WX7V/WF8Z)** (`extractor=gated`; `src/engine/gated.c`,
  `src/headless/patt3ch.c`) — SparkGap's `spot_rule2.py` (GPL-3.0) in C,
  spot for spot the Python's (gate `gated`, `tools/gated-diff.py`); RBN's
  `patt3ch.lst` fetched weekly, never shipped. Always this name, Chris
  White WX7V, Fred Krause WF8Z and SparkGap credited wherever it is. CW
  only. → docs/EXTRACTOR-GATED.md.
- **The extractors' comparison** (`src/headless/extcmp.c`,
  `web/extractors.html`, `/api/extcmp`) — while a shadow runs, every
  extractor's spot is judged against the RBN telnet 30 min later; hourly
  rows in `<state>/ionospotter/extcmp.tsv`, totals over equal conditions
  only. Gates never reach the RBN (`SKIM_EXTCMP_RBN`, `SKIM_PATT3CH_URL` at
  127.0.0.1:9). Gate `extcmp`. → docs/EXTRACTOR-GATED.md ("Comparing it
  live", "After the fact").

### The receiver: Red Pitaya, bitstream, boards

- **IQ sources** (`[radio] type=hpsdr-p1` default | `mock` | `hub`;
  `src/engine/hpsdr_p1.c`, `src/headless/source_hpsdr_p1.c`) — HPSDR
  Protocol 1 from a Red Pitaya, up to 16 receivers (8 an IP, `ip=b`,
  `in=2`), one pipeline per band and mode; the product takes no TCI radio.
  The wire is RF-inverted and ingest conjugates (`IQ_CONJ`, gate
  `hpsdr-client`); FFTW plans only under `skim_fftw_lock()`; the digital
  front ends never on the source's thread; without `suppress_cw_on_rtty`
  CW is byte for byte as before. → docs/HPSDR-P1.md ("Multi-band").
- **The managed Red Pitaya** (`rp/agent/ionospotter-rp.c`, `-Drp_agent`;
  `src/headless/rp_manage.c`, `/api/redpitaya`, `--redpitaya CMD`; `[rp]`)
  — the agent in place of Pavel Demin's servers, installed and watched
  over ssh, the board's watchdog fed. The root password typed once, never
  stored; ssh by `skim_hd_spawn_run`, never GSubprocess's fork; never a
  remote reboot without asking; after any change on the board re-run the
  new-user install check. Its log and its kernel's come over UDP into
  `<state>/ionospotter/rp-log.txt` (`src/headless/rp_log.c`, agent 0.13).
  A change of the agent, start.sh or a bitstream = a new `SK_AGENT_MINOR`
  (boards.h): `[rp] auto_update` goes by it alone. Gates `rp-agent`,
  `rp-stream`, `rp-batch`, `rp-manage`, `rp-manage-start`, `rp-auto-update`,
  `rp-watchdog`, `rp-log`.
  → docs/REDPITAYA.md ("Rules for work on the board", "Managing …").
- **Fast RX** (`[fastrx] enabled`, `access` default lan; `[rp]
  stream=skrs-fast`; `src/headless/fastrx.c`, `/ws/fastrx`, `web/rx.html`,
  `rx.js`, `rx-dsp.js`) — 4 low-latency receivers on the bitstream's fast
  variant, phased in the FPGA, weights from the agent. Not enough room =
  refused, never a band cut; a receiver that is off is never computed in
  the FPGA; nothing on the PC holds a datagram back. Gates `fastrx`,
  `rx-dsp`. → docs/FASTRX.md.
- **Settings → Receiver → Red Pitaya** (`#rp-card`; `rpGo`, `rpUpToDate`,
  `boardSvg`, `otherInputs` in `web/app.js`) — Stream, the board's diagram
  and four steps (connect, stream, install, save) that Install runs in
  order. The install is skipped only when the board runs this build's
  agent and bitstream by SHA-256 (gate `rp-manage`); step 4 is the form's
  own Save. → docs/REDPITAYA.md ("The page"); MANUAL.md "The tabs as
  they look".
- **IonoSpotter's own bitstream** (`fpga/`, `fpga/bin/*.bit`; `[rp]
  stream=skrs`, a band's `rate=`; `src/engine/rp_stream.c`) — 24 slots (8
  on a Zynq-7010), each its own input, frequency and rate, over SKRS. A
  band nothing uses has its slots off (`bands_in_use()`); the FPGA thermal
  guard (`[thermal] fpga_limit_c` 82) runs on this bitstream only.
  Bitstreams are built by hand and kept in git (gate `rp-bits`); Vivado
  niced beside the live service, never in a contest.
  → docs/FPGA.md ("The design", "Heat", "Shipping").
- **The boards** (`rp/agent/boards.h`, one table for agent and PC;
  `src/headless/rp_boards.c`; `[rp] board` auto | key, `[rp] fs_dbm`) —
  the STEMlab 122.88-16, 125-14 (Z7010 and Z7020) and TRX-duo. Never
  renumber a board id; another board's bitstream is never driven. Always
  "TRX-duo (Red Pitaya-compatible)"; credit Pavel Demin and Franco Venturi
  K4VZ (his email never published), Red Pitaya's marks nominative only.
  Gates `rp-boards`, `rp-skrs`, `fpga-chain125`. → docs/BOARDS.md.
- **The setup guide** (`wzOpen`, `wzPlan`, `wzApply`, `wzFinish`,
  `WZ_FIT`, `WZ_SERVER` in `web/app.js`) — station, board, antennas,
  stream, bands, modes and server, then it fills the Settings form; it
  saves only by the form's own submit, and only after a bitstream install
  it needs went through. → docs/REDPITAYA.md ("The setup guide"),
  docs/SERVER.md, MANUAL.md "The setup guide".
- **The clock against the RBN** (`src/headless/ppm_rbn.c`, `/api/ppm`;
  `[radio] clock_ppm`, `host@ppm`) — own spots paired with other RBN
  skimmers' give the ppm to use; our own call never counts as a reference.
  Gate `ppm-rbn` (stand-in `SKIM_PPM_RBN_HOST`).
  → docs/HPSDR-P1.md ("Measured against the RBN").

### Two-antenna phasing

- **Two-antenna phasing** (`[bands]` `ip=ab` / `in=12`, `[phase]`;
  `src/engine/combiner.c`, `phase_meter.c`, `band_combine.c`,
  `src/headless/phase_hist.c`): a band from IN1 and IN2, combined per
  channelizer channel before its decoders and per FFT bin for the band's
  own IQ. A band on one input is byte for byte as before (golden). With B
  missing the band decodes A and never fails. Gates `phase`,
  `phase-bench`, `phase-hist`, `rp-two-ip`. → docs/PHASING.md ("The rules
  that hold", "Settings and coexistence").
- **Phasing that pays** (`[phase] mode` auto, `layer2` on; the reference
  antenna, the contest of weights, the watchdog, the verdict): the gain is
  measured on the CW decoders' own keying, weights are judged on the marks
  that follow, and the result is never below the better antenna. The
  digital modes never get a station's weight. Any change to the combiner
  goes through `tools/phase-calls-bench.sh` AND
  `tools/phase-truth-bench.sh`. → docs/PHASING.md ("The better antenna,
  Auto and the measured gain", "Numbers that are true, weights that are
  judged").
- **Digital modes on both antennas** (`[phase] digital` combined | window
  | merged, `merged_wspr`/`_jtty`/`_ohf` off; `src/headless/ft8.c`,
  `js8.c`, `wspr.c`, `jtty.c`, `ohf.c`, `win_snr.c`, `digi_hist.c`):
  window = the window's better antenna as their reference; merged = each
  antenna decoded beside the combination, a message once. A spot only one
  antenna gave carries `alone` and is held until its cycle's streams have
  ended. Gates `ft8`, `js8`, `wspr`, `jtty`, `ohf-product`, `digi-hist`.
  → docs/PHASING.md ("FT8, FT4 and JS8 on both antennas", "A spot an
  antenna alone gave").
- **Combining vs cancelling** (`skim_combiner_split` → `p2_split` in
  `src/engine/phase2x2.h`): a measured gain is split into combining (at
  most the independent-noise bound, +3 dB) and common noise cancelled. A
  reading more than `P2_MEAS_OVER_DB` over the best single weight is no
  measurement, and a broadband pulse teaches the noise nothing.
  phase2x2.h is also the RP agent's (Fast RX): a change there means the
  agent is rebuilt and reinstalled. Gates `phase`, `fastrx`.
  → docs/PHASING.md ("Combining and cancelling"), docs/FASTRX.md ("The
  agent's weights").

### Several PCs: the shared IQ, the hub

- **The shared IQ** (`[share]`, off; `src/headless/p1share.c`, `p1ddc.c`,
  `share_hist.c`, wire `rp/agent/p1_wire.h`) — this PC answers on UDP 1024
  as a Red Pitaya (Pavel's P1 bytes) with the bands it receives: a band's
  centre at its rate passes the board's bytes, any other receiver goes
  through the virtual DDC; phasing over it by stamps. A client never
  reaches the radio (Ground rules); the tap never blocks the decoders;
  programs strictly by (address, port), LAN only; never its own share,
  `host=auto` never takes one; FFTW plans never in the share's thread; the
  FPGA thermal guard wins. Gates `p1-share`, `p1-share-e2e`, `p1-ddc`.
  → docs/SHARE.md.
- **Hub, workers, peers, the cluster** (`[hub]`, `[radio] type=hub`,
  `[peers]`; `src/headless/hub.c`, `source_hub.c`, `peers.c`, `whist.c`,
  `dlship.c`) — the radio's PC passes `@name` bands' IQ (int24, TCP 7380)
  to workers that get its whole config but `SKIM_HD_CLUSTER_KEEP`, run with
  `SKIM_HD_CLUSTER_OFF` and send everything up; spots leave under the hub's
  call, deduplicated. A phased band goes with both antennas (no combined
  signal can stand in); an older worker gets what it said it takes (HELLO
  flags); a worker never runs ahead of its hub's version (`[update]
  follow_hub`). Gates `hub`, `hub-mock`, `hub-phase`, `config`, `update`.
  → docs/HUB.md.
- **Helpers join by themselves** (`[hub] join`, on, `join_bands`; a band
  `@auto`; headless_main.c `join_tick`, hub.c `pick_bands`) — an instance
  whose Red Pitaya is busy or missing restarts as the helper of a hub that
  offers bands; its file is never written. One layer: no worker runs a hub
  server, a hub never becomes a helper. Gates `hub`, `hub-join`.
  → docs/HUB.md ("Helpers that join by themselves").

### The digital modes

- **WSPR** (`[wspr]`, the matrix's `wspr`; `src/headless/wspr.c`,
  `vendor/wsprd/` → `ionospotter-wsprd`) — WSJT-X's wsprd runs on a 114-s
  capture of every WSPR-2 dial a band holds, each even minute. Spots go to
  the page, the telnet feed and WSPRnet, never the RBN port. The `.c2`
  stores Q negated (wsprd's convention), and gate `wspr` fails a mirrored
  spectrum. → docs/DIGITAL.md ("WSPR", "Rules for every digital mode").
- **FT8/FT4** (`[ft8]`, matrix `ft8`/`ft4`; `src/headless/ft8.c`,
  `digi_rx.c`, `vendor/wsjtx-ft/` → `ionospotter-ft8d`) — WSJT-X's classic
  decoders on each dial's UTC cycle, fed by the shared front end. Every
  sender is a spot (no hashed call, no AP decode). The vendored files are
  never patched. Never use `-ffast-math` on `osd174_91_c.c`: its output is
  upstream's bit for bit (gates `osd-c`, `osd-c-k77`, `ft8d`, `ft8`,
  `digi-rx`). → docs/DIGITAL.md ("FT8 and FT4", "Where the decoder's time
  goes", "The front end: digi_rx"), vendor/wsjtx-ft/VENDOR.md.
- **PSK Reporter** (`[feed] pskreporter`; `src/headless/pskreporter.c`) —
  IPFIX over UDP the way WSJT-X sends it, by pskdev.html's rules: one
  source port, a datagram at most every 5 min (never on the minute), each
  call once an hour per band and mode. JS8 and a one-frame JTTY call go
  only once confirmed. MANUAL.md "How often a spot goes out" must change
  with `SKIM_PSKR_*`, the `*_FOLD_S` and `RBN_RESPOT_S`. Gate
  `pskreporter`. → docs/DIGITAL.md ("PSK Reporter").
- **JS8** (`[js8]`, matrix `js8`; `src/headless/js8.c`, `js8_unpack.c`,
  `vendor/js8call/` → `ionospotter-js8d --serve`, `web/js8/`) —
  JS8Call-improved's decoder on all four submodes, one helper per dial kept
  running. A deep frame (quality under `clean` 0.80) reaches the feed and
  uploads only once its call is confirmed. Upstream and WIFILT's shim are
  never edited (sha256 pin). Gates `js8`, `js8-aprs`. → docs/JS8.md.
- **JTTY** (matrix `jtty`; `src/headless/jtty.c`, `vendor/wsjtx-jtty/` →
  `ionospotter-jttyd`, `web/jtty/`) — WSJT-X 3.3's receiver, kept running
  on each dial's audio stream, at the same pin as WIFILT's browser port. A
  call is read only from a closed word; a one-frame message counts only
  once confirmed. Goes to PSK Reporter as `JTTY`. Gates `jtty`,
  `jtty-browser`. → docs/DIGITAL.md ("JTTY").
- **OHF** (`[ohf]`, matrix `ohf`; `src/ohf/`, `src/ohfd_main.c`,
  `src/headless/ohf.c`, `ohf_l2.c`, `ohf_dials.c`, `web/ohf/`) — NT7S's
  open-hf-2800 receiver (bursts, layer 2, OHFD beacons) in C, one helper
  per dial; WIFILT's JS port runs in the palette. The two ports change
  together (`ohf-js`, burst for burst). `SKIM_OHF_DIALS` and app.js's
  `OHF_DIALS` must stay equal (`tools/ohf-dials.py`). A spot says only kind
  and size; texts and files stay on the state disk, for the manager only.
  libohf is never linked or shipped (`ohf-ref` only). → docs/OHF.md.
- **The long-wave time signals** (a band's `time`, off; `LF=138000
  time,rate=192`; `src/headless/timesig_dec.c`, `timesig.c`, `timesig_synth.c`
  = the test signal only; `web/timesig.js`, `time-dial.js`, `/api/time`) — RTZ … PCSK225 in one
  192-kHz band, each decoded and its second timed; two stations are compared on
  the same samples, never by the PC's clock. On 60 kHz MSF or WWVB, the nearer by
  the locator (`skim_timesig_near`, status.json `time_near`): the other is nowhere. On both antennas (`in=12`) each is
  decoded alone, never combined, a station taken from the surer one
  (`pick_ants`). Never a worker; no spots (`time_only`); from outside whole
  milliseconds. Gates `timesig`, `timesig-band`, `timesig-ab`, `timesig-na`, `config`.
  → docs/TIMESIGNALS.md.
- **NCDXF beacons** (`[ncdxf] enabled`, on; `src/headless/ncdxf_det.c`, `ncdxf.c`,
  `web/ncdxf.js`, `ncdxf-palette.js`, `SkMap.beacons`, `/api/ncdxf`) — a band that holds one of the five beacon
  frequencies is measured there each 10-s slot for the beacon whose turn it is;
  Statistics shows the history (`<state>/ncdxf.bin`, the four powers in
  `ncdxf-power.bin`), the map and a palette what is heard now, and the conditions
  count them in. NCDXF's list (`[ncdxf] list`) is off and nothing may depend on
  it: IonoSpotter is an offline tool. Never a spot, never sent; a
  slot not received whole is "not measured", never "silent"; a change of the
  detector or its thresholds goes through `ionospotter-ncdxf-replay` on recorded
  air, the beacons off the air as the false ones. A worker measures nothing. Gates
  `ncdxf`, `ncdxf-module`. → docs/NCDXF.md.
- **The averaged clock and the NTP server** (`avg_minute` in timesig.c,
  `SIGNAL[]`, `skim_timesig_path_us`; `[ntp]`, off; `src/headless/ntpd.c`) —
  UTC from every locked station against `CLOCK_MONOTONIC_RAW`, the ways, the
  signals' own lateness and the receive path taken off; this PC's clock is
  never read for it nor set by it. NTP to private addresses only, client
  questions only, nothing amplified. What each station says against it
  (`avg.says`, µs) never goes outside. A change of the bitstream's filters or of
  the agent's transport = the path measured anew. Port 123 needs a right the
  unit must give. Gates `ntp`, `timesig-ab`. → docs/NTP.md, docs/TIMESIGNALS.md
  ("The averaged clock").
- **The palette TIME** (`web/time-palette.js`, `/api/time?scope=`) — how MSF, WWVB,
  DCF77 (amplitude, phase), ALS162 and PCSK225 are read; the six stations' calls
  on every waterfall that has them (`timeHere`). → docs/TIMESIGNALS.md ("The
  palette TIME"), docs/WATERFALL.md.
- **The igate** (`[aprsis]`, `[sondehub]`, off; `[feed] aprsis=`,
  `sondehub=`; `src/headless/igate.c`, `js8_aprs.c`) — OHF's OHFD frames
  and APRS stream and JS8's @APRSIS go to APRS-IS and SondeHub, receive
  only. The passcode is never in headless.ini (`aprsis.pass` in the state
  dir). The station's place is the 4-character square. Only the hub sends
  (`SKIM_HD_CLUSTER_OFF`); `h->igate` sits behind `igate_rw`. What went is
  kept by the UTC day, the last 100 messages to each service too, one frame
  one message by its id (`igate_hist.c`, `web/aprs.js`, Statistics → Passed
  on); from outside an APRS message goes without its text. Gates `igate`, `igate-hist`, `aprs-js`, `js8-aprs`.
  → docs/IGATE.md.
- **ohfd.org** (`[ohfd_org]`, off; `[feed] ohfd_org=`; `igate.c`) — the
  OHFD Skimmer Directory: a heartbeat every 10 min while OHFD is scanned
  on a directory dial, and each OHFD frame heard there as a spot. The
  token is never in headless.ini and never made automatically; `rx_grid`
  is 4 characters; only the hub sends. No live heartbeat from Dan's
  station without his word. → docs/IGATE.md ("The OHFD Skimmer
  Directory").
- **The inbox** (`[inbox]`, on; `src/headless/inbox.c`, `js8_inbox.c`) —
  JS8 and OHF messages for the watched calls are kept in
  `<state>/ionospotter/inbox.tsv` and shown as the header's ✉. Only the LAN
  and the manager see it, never a visitor from outside. Read or unread is
  per browser; a viewer never writes. Off on a worker. Gates `inbox`,
  `ohf-product`. → docs/DIGITAL.md ("The inbox"), WEB-SECURITY.md.

### Where spots go, and the data kept

- **Stations heard not calling, digital DE spots** (CW only:
  `skim_pipeline_set_heard_cb`; `spot_nocq` / `spot_de` in
  `headless_main.c`). CW callers and QSO partners go to the page, the
  archive, the database and the server marked nocq, and NEVER to the
  telnet feed, the RBN port or PSK Reporter. A digital sender not calling
  CQ (FT8/FT4, JS8, JTTY, OHF; never WSPR) IS on the feed as `… DE`. Gates
  `callev`, `spotlog`. → docs/SPOTS.md ("Stations heard not calling, and
  digital DE spots").
- **The band × mode matrix and schedules** (`[bands]` mode tokens,
  `[schedule]` `<band>=` / `<band>.<mode>=`; `config.c`,
  `src/headless/schedule.c`, `drawMatrix` in app.js). Says what each band
  decodes and when (UTC, or the sun at the locator's square). A file with
  no digital token keeps the old `[ft8]`/`[js8]`/`[wspr]` way. Every mode
  off = the band off. A setting that costs CPU gets `data-cost` in
  index.html. Gate `schedule`. → docs/SPOTS.md ("The band × mode
  matrix", "Schedules").
- **Band rotation** (`[rotation]`, Settings → Bands & modes → Band rotation;
  `src/headless/rotation.c`, `rotation_tick`, `set_bands_on` of the sources,
  `web/rotation.js`) — sets of bands take turns on the board: a set has a start
  and no end, the board is counted set by set, a band in no set is always on.
  A resting band is not in the stream at all. The import reads the RBN
  Aggregator's files in the browser only. Gates `rotation`, `rotation-js`,
  `schedule`, `config`. → docs/ROTATION.md.
- **A call's DXCC** (`src/headless/dxcc.c` = `SkMap.locate` in
  `web/map.js`). A portable call is its shorter part, leaving out the
  operating and area suffixes. The call's own label beats IP-rotator's
  alias. Change map.js and dxcc.c together; a change to the logic needs a
  new `LOCATE_REV`. The vendored alias file stays as it is; a prefix it lacks
  or has wrong goes into `web/map/dxcc_more.js`. Gate `dxcc`.
  → docs/SPOTS.md ("A call's DXCC").
- **Where each mode goes** (`[feed] telnet, rbn, pskreporter, wsprnet,
  archive, server, aprsis, sondehub, ohfd_org`; `SKIM_HD_TO_CAN` in
  config.c, `drawRoutes`). Mode names per destination; blank = the
  default; a mode a destination cannot take = config error. The feed's
  mode mask stops lines only: the tap sees every spot. PSK Reporter never
  gets a peer's CW/RTTY. Without call + locator no upload is sent. Gates
  `config`, `rbn-feed`. → docs/SPOTS.md ("Where each mode goes").
- **The test signal goes nowhere** (`synthetic_mute` in headless_main.c;
  status.json `muted`) — `[radio] type=mock` sends nothing to another's
  service, whatever the config says; the telnet feed, the archive and what
  stays on the LAN work. A new destination asks it too. `SKIM_MOCK_OUT=1` =
  the gates, to stand-ins. Gates `headless-mock`, `server-mock`.
  → docs/SPOTS.md ("The test signal goes nowhere").
- **The RBN Aggregator's port** (`[rbn]`, off; `src/engine/rbn_feed.c`,
  `src/headless/wsjtx_udp.c`). It speaks CW Skimmer Server's login and
  writes its spot line byte for byte (no mode word; WPM = CW, BPS = RTTY);
  the telnet feed keeps the cluster line. The version names IonoSpotter,
  never SkimSrv. FT8/FT4 go only as WSJT-X UDP, one dial per port.
  Every reader of RBN spots leaves out our own call, new ones too. Gates
  `rbn-feed`, `wsjtx-udp`, `peers`. → docs/RBN.md.
- **VOACAP** (`[voacap]`, on; `src/headless/voacap.c`, `web/voacap.js`).
  Uses the system's voacapl (never built in, its data read-only), run from
  every DXCC to the station once a day. NOAA's SSN, with a built-in file
  (`tools/update-ssn.sh` before a release). Gate `voacap` (skips without
  voacapl). → docs/VOACAP.md.
- **Conditions by the band's own history** (`src/headless/prop.c`,
  `propCell` / `propChart` in app.js, `/api/prop`). Each opening is
  ranked against the band × mode's last 30 full ones (the NCDXF beacons one
  mode more, each against its own past), the modes weighted n/(n+20), then ranked among all bands' openings of 30 days: the
  categories are fifths. Only the minutes a mode decoded count; partial
  openings never enter the history. Gate `prop`. → docs/CONDITIONS.md.
- **The spot archive** (`[archive] dir`, `src/headless/archive.c`). One
  gzip file per UTC day of the routed modes, a member a minute from the
  main loop; a refused disk keeps the lines. Gate `archive`. → README
  ("The spot archive"), docs/SPOTS.md ("The spot archive").
- **The spot database** (`[db]`, on; `src/headless/spotdb.c`,
  `spotpack.c`, `src/dbq_main.c`). Every spot goes into SQLite from the
  `skim-db` thread, the only writer; old days are packed, `analysis.db`
  sits beside it. Nothing in the web server's process opens it: only the
  sandboxed `ionospotter-dbq` does, with fixed questions. Answers are the
  same before and after packing. Gates `spotdb`, `dbq`, `headless-mock`.
  → docs/SPOTDB.md, docs/WEB-SECURITY.md ("The database").
- **Data for development** (`[datalog]`, off; `src/headless/datalog.c`,
  `src/engine/devlog.h`). A session dir per start. At 80 % disk (fixed)
  `when_full` is only `stop` (the hold: every writer in the session drops
  lines) or `delete` (oldest session dirs, never the running one). Files
  opened by env switches are never held, so golden is untouched. Gates
  `datalog`, `config`. → docs/SPOTS.md ("Data for development"), README.
- **The callsign filter, bad and good calls** (`[filter] call, regex,
  bad, good`; `skim_hd_config_call_pass`, `skim_callsign_dict_set_extra`).
  A call the filter turns down is dropped right after the extractor names
  it (`SkimPipelineConfig.call_pass`, NULL = byte-identical), before the
  station table. Digital, workers' and peers' spots are held to it too.
  Good calls join MASTER.SCP. Gates `dxcc`, `callsign`, `config`.
  → docs/SPOTS.md ("The callsign filter, bad calls and good calls").
- **The spot search** (`web/dbsearch.js`, `/api/db/*`). Status's search
  line and panel: a call, a prefix or `*`, filters, unique calls, sorting,
  the share link `#search?…`, charts for any search (SUMMARY: the hourly
  totals, or the rows under a time limit → `partial`). From outside, one
  question at a time. Gate `dbq`. → docs/SPOTDB.md ("The page").

### The web page

- **The web page** (libsoup 3, `src/headless/web.c`; `web/` as a GResource)
  — plain JS/SVG/CSS, no libraries (but ONNX Runtime Web for CWformer),
  works offline; manager-only HTML sits
  between `<!--admin-->` markers and is cut for others; every endpoint keeps
  docs/WEB-SECURITY.md, no gzip on a manager's endpoint; the server's page
  shares tokens.css, app.css, icons.svg, theme.js, ladder.js, map.js, cont.js,
  dxc.js, hardreload.js. Status's one
  filter is the DX cluster's (`Dxc`, `skdxc` versioned). → docs/WEB.md
- **The design** (`web/tokens.css`, `icons.svg`, `theme.js`; `tools/design/`;
  skill `ionospotter-design`) — Carbon, Gray 100, one dark theme. **Read
  docs/DESIGN.md before a change of anything seen in `web/` or
  `web-server/`, and after it lint, render on desktop, tablet and phone, look
  at the pictures, fix, again.** Colours, sizes and spaces only as tokens,
  symbols only from icons.svg, breakpoints 672/1056/1312/1584; a new screen
  gets its scene. One check at a time beside a live station. Gate
  `design-lint`. → docs/DESIGN.md
- **Links out** (web/*.html, app.js) — every link of the page goes to
  https://ok1hra.github.io/ionospotter, never to ionospotter.remoteqth.com
  (the project's Panorama, `[server] url`'s preset) — but the rail's Panorama
  (`#nav-pano`).
  → docs/WEB.md ("Rules")
- **The top bar** (`renderStatus` in app.js, `drawHead` in server-app.js) —
  the long-wave time while it runs (`lfClock`, the station's bar only) | the
  receiver | CPU (process + helpers, of the machine) | MQTT | telnet | OPs
  (`online_note`, 15 s) | version, apart by `HDR_SEP`; a click on the bar
  folds the picture. What both headers show is changed in both. →
  docs/WEB.md ("The top bar")
- **The MQTT value** (`[mqtt]` broker, topic/prefix/suffix ×2, enabled;
  `src/headless/mqtt.c`) — our own MQTT 3.1.1 subscriber over GIO on thread
  `skim-mqtt`, no library, never a user name or password (the config goes
  into analysis.db and the datalog); values in the top bar for everyone,
  broker details for the manager; `topic_bad` stays inline in mqtt.h; in
  CLUSTER_KEEP. Gates `mqtt`, `config`, `headless-mock`. → docs/WEB.md ("The
  MQTT value")
- **The page for a newcomer** (`renderWhatIs`, `COACH`, `#wf-hint` in web/)
  — a visitor's what-is line, three coach marks, the waterfall's mouse hint.
  A new control goes into the group whose question it answers; a new setting
  into one of the seven panes, its note's first sentence standing alone. →
  docs/WEB.md ("Rules", "The page for a newcomer")
- **Asking about the Panorama** (`src/headless/pano_ask.c`, `/api/panorama`,
  `#pano-ask`, the guide's `server` step) — sharing is never chosen in
  advance nor turned on by an update; "Share spots and RX" is one decision;
  a manager is asked once and reminded once (30 days), "no" is for good and
  stays on this PC; what goes out is shown first, built by the uplink's own
  code. Gates `pano-ask`, `headless-mock`, `server-mock`. → docs/SERVER.md ("Asking")
- **A low, wide window** (`stLayout` in app.js, `SkMap.compact`) — Status in
  three columns that scroll apart, the map's menus in its corners, a folding
  top bar, an own window. Decided by the window and the normal map's width
  (`ionospotter-mapw`), never by the layout it makes; its own widths are kept
  apart. Low by the map's line (`stLow.line`), the line leads back. →
  docs/WEB.md ("A low, wide window")
- **A new version reloads the page** (status.json `build`; `newVersion` in
  app.js, `web/hardreload.js`) — on another build the page reloads itself
  Ctrl-F5's way, but not while something is edited, played or open; a new
  worker, worklet or weights file goes into `HARD_EXTRA`; the page's files
  go out `Cache-Control: no-cache`. → docs/WEB.md ("A new version reloads
  the page")
- **A crowd on the map** (`SkMap.crowd`, `placeCounts` in map.js; the
  Panorama's world too) — a country gets as many dots as it has room for, the
  rest in its number ("DL 70" = all of its stations); every country heard, a
  marked and a watched call always have a dot. Drawing only: no count, table
  or filter ever reads it. Gate `map-crowd`. → docs/WEB.md ("A crowd on the
  map")
- **The page's picture, the offline card** (`[page] banner_text`,
  `offline_text` ≤ 600 characters; `POST /api/banner`, `<state>/banner.img`)
  — the manager's picture or the built-in block diagram, over the page and
  behind the sign-in, never cropped, rolls itself up after 5 s; the offline
  card's words kept in localStorage `skofftxt` for when the spotter is down.
  → docs/WEB.md ("The page's picture and the offline card")
- **Watch calls** (dxc.js `W`, localStorage `skwatch`) — calls typed over
  the DX cluster: gold, a beep on a new one, "only these" as a filter. →
  docs/WEB.md ("One filter for the page")
- **Settings** (`.set-pane`, `showPane`, `PANE_WAS`, `advApply`, `noteFold`,
  `saveChanges` in web/) — one form in seven panes (station, receiver,
  bands, decoders, spots, visitors, system) and, apart, the Log (nothing set,
  no Save under it); Save takes them all and first lists what changed; class
  `adv` hides an expert setting; Find a setting (`SetFind`) reads the form as
  it stands; the guide opens by itself while `[feed] call` is empty; `POST /api/config` → the start's
  parser → backup → restart. → docs/WEB.md ("Settings")
- **Each tile its switch** (`[access] enabled`, `[archive] enabled`,
  `[filter] call_enabled` / `bad_enabled` / `good_enabled`, `[hub]` /
  `[peers] enabled`, `[status] console`, …; `tileSwitches`, `DERIVED` in
  app.js) — off keeps the values; without the key each reads as before, and
  config.c and the page's `DERIVED` must agree. Gate `config`. → docs/WEB.md
  ("Settings")
- **The link** (`[link] origins`, `app`, off; `web/link.js`,
  `web/link.html`) — postMessage between the page and another web
  application; only link.html and linkmap.html are framable, by those
  origins; never loosen the page's `frame-ancestors 'none'`.
  `web/linkmap.js` is the map in a frame (wifilt): it draws with map.js,
  dxc.js and voacap.js, reads the page's settings through `window.SkView`
  (localStorage or `/api/link/view`, a manager's) and never writes them.
  Gates `link-js`, `config`,
  `headless-mock`. → docs/LINK.md
- **The server's page** (`web-server/index.html`, `server-app.js`,
  `worldmap.js`) — the whole world over the page's width (never azimuthal:
  spots come from many QTHs) with the QTHs as a filter at its left, then the
  modes by band and continent, the QTHs, the DX cluster (Heard by = how many
  QTHs, in place of From); one filter (`Dxc`). A QTH is a diamond, a spotted station a
  dot; no lines until one QTH is filtered. A tab at the map's right turns it
  azimuthal (`map.js`, `skpmap`) round a locator the visitor types, kept in
  that browser. One station's Status, Statistics
  and Waterfall open in a frame (`#st/CALL/…`, `embed.css` hides its header
  and rail): the server's header and rail always stay, Home leads back. Only
  `/rx/` may be framed, by this page. Gate `server-page`, scenes `server*`,
  `compare-dir`. → docs/SERVER.md ("The page", "The comparison")
- **The Panorama's visitors sign in with a callsign** (`[visitors] login`, on
  also without the key; `src/server/visits.c` over the station's `visitors.c`,
  cookie `skpv`) — no data, station's page or socket before it; only the
  manager's direct address is free; `/rx/CALL/api/visitor` is the Panorama's
  own. Who is connected now (`/api/online`, telnet N and OPs N in the header)
  everybody signed in sees: the calls and since when, never more; addresses
  and who was here before go to the manager alone. Gates `server-mock`,
  `server-page`, `visitors`, `server-telnet`. → docs/SERVER.md ("Visitors",
  "Who is connected now")
- **What a stranger may take of the server** (`src/server/limit.h` and the
  `*_MAX` of up_srv.c, relay.c, telnet.c) — an address is an IPv4 or an IPv6
  /64; every new message, socket or list a stranger can grow gets a limit and
  its row in the table. No station's page (`/rx/`) is ever served at the
  manager's address (its script would have the manager's cookie); no WebSocket
  compression. Gates `server-uplink`, `server-telnet`, `server-mock`. →
  docs/SERVER.md ("Limits", "The manager")
- **The server's manager updates it** (admin.html; `POST /api/admin/update`,
  `/api/admin/note`) — Check / Install / Back to over the station's updater;
  the note as a strip on the public page. Gates `server-mock`,
  `server-page`. → docs/SERVER.md ("The manager")

### Statistics

- **Statistics** (`src/headless/stats.c`, `stats.bin` v15, stats.json) — a
  minute × 7 d, 15 min × 90 d, an hour × 2 y, saved in place; a new series =
  a new version, and an older file is carried over and kept as
  `stats.bin.vN`; `stats_public` nulls `rp_load` and `mem_*` from outside.
  Gate `stats`. → docs/STATISTICS.md
- **Disk** (`src/headless/diskuse.c`; stats.json `disk`, LAN and manager
  only) — every 10 min a walk of the state dir, db, [archive], [record],
  [datalog] and OHF's files (st_blocks, each once; [record]/[archive] walked
  switched off too) into `<state>/disk-hist.tsv`; Statistics' Disk card,
  whole disk by default. Gate `diskuse`. → docs/STATISTICS.md ("The Disk
  card")
- **Memory** (`src/headless/memuse.c`; status.json `memory`, stats v15
  `mem_*`) — mallinfo2, /proc and the cgroup once a minute on its own thread
  `skim-mem`, never on the main loop or a request; `memory` stays one level
  (status_public cuts it whole for outside). Statistics → Memory. Gate
  `memuse`. → docs/STATISTICS.md ("The Memory card")
- **Memory given back** (`skim_hd_mem_trim` in memuse.c, `mem_calm_tick`;
  `src/headless/cachedrop.c`, thread `skim-cache`; `SKIM_MEM_TRIM`,
  `SKIM_CACHE_DROP`) — malloc_trim when malloc keeps ≥ 256 MiB, only while no
  decoder has IQ waiting and Fast RX is idle; [datalog] and [record] leave the
  page cache once on the disk, no writer knowing. A cgroup at its limit is
  mostly cache: no reason to restart. Gates `memuse`, `cachedrop`.
  → docs/STATISTICS.md ("Memory given back")

### The waterfall and its palettes

- **The extractor's calls in the palettes** (`web/spotcalls.js` `SkCalls`)
  — a word of the CW, RTTY, JTTY (and OHF) palette that the station spotted
  in that mode in the last 30 min is drawn as `.sk-call`. It polls
  `/api/spots` only while a palette is open; WIFILT's files stay untouched
  (a class on their spans). → docs/WATERFALL.md ("The extractor's calls in
  the palettes").
- **The RTTY palette's merge** (`web/rtty-merge.js`, `web/rtty-tape.js`,
  `web/ionotty/`) — DeepRTTY, WIFILT's classic and IonoTTY's A and B read
  the palette's audio, voted slot by slot into Σ under their columns. A
  decoder's share is against the OTHER decoders' vote, never the merge;
  `web/ionotty/` stays byte for byte with IonoTTY's C (a fix goes there
  first). Gate `rtty-merge`. → docs/WATERFALL.md ("Four decoders", "The
  merge", "The tape").
- **JTTY in the browser** (`web/jtty-palette.js`, `web/jtty/`, localStorage
  `skjtty`) — the JTTY palette's HERE (default) runs WIFILT's port of
  WSJT-X's receiver on the waterfall's USB audio or Fast RX's
  (`RxDsp.feed`); STATION shows `/api/jtty`. `web/jtty/` is copied
  unchanged. Gate `jtty-browser`. → docs/WATERFALL.md ("JTTY in the
  browser").
- **The waterfall** (`src/headless/waterfall.c`/`.h`, `web/waterfall.js`,
  WS `/ws/waterfall`) — a band's spectrum, picture and sound (CW, SSB,
  stereo I/Q, S-meter) to each viewer. Nothing is computed unwatched; a
  listener's demodulator runs on its band's audio thread, never the IQ
  source's; no fixed cap — one more only while `skim_wf_audio_room`'s
  measured load allows, a retune never refused; palettes get the samples
  unstretched, one audio palette at a time. Gates `waterfall`, `wf-listen`,
  `neteq-js`. → docs/WATERFALL.md, docs/NETEQ.md.
- **The RTTY palette** (`web/rtty-palette.js`, `web/rtty/`, `[rtty_palette]`
  → status.json, the page's only) — RTTY decoded in the browser on the
  waterfall's audio. An RTTY frequency is its MARK, centre + 85 Hz,
  wherever a station is reported (`out_hz` in pipeline.c, the page's
  field); the decoders, the lock and the pairs stay on the centre.
  `web/rtty/` is WIFILT's, unchanged (a fix goes there first).
  → docs/WATERFALL.md ("The RTTY palette").
- **The CW palette** (`web/cw-palette.js`, `web/cw/`, `web/cwformer/`,
  localStorage `skcw`) — two columns on the waterfall's audio, a row a
  transmission: D = e04's DeepCW v2 narrow network (CW v4's weights) in
  plain JavaScript, its JS kernel following the C one; F = Harris Butler's
  CWformer through ONNX Runtime Web, the page's one library — upstream's
  files unchanged, pinned in `web/cwformer/VENDOR.md` and the worker's
  `PIN` together, their own GResource in `ionospotter` alone, fetched by
  hash. CWformer is on by default only for status.json `viewer` lan /
  manager. Gates `cw-palette-net`, `cwformer-web`.
  → docs/WATERFALL.md ("The CW palette").

### Running it: operations and security

- **HTTPS** (`[status] https_port`, default 8443, 0 = off; `https_cert`,
  `https_key`; `src/headless/tls_cert.c`, `skim_hd_web_listen_tls` in
  web.c) — the same page over TLS on a second port, under every rule and
  limit of the http port; without a PEM pair, a self-signed one is made once
  in the state dir. Needs glib-networking, else http alone. Gate `https`.
  → docs/WEB-SECURITY.md ("HTTPS").
- **The connection's speed** (Settings → Visitors → Access → Measure the
  connection; `src/headless/speedtest.c`, `speedFill` in app.js) — M-Lab's
  ndt7, never Ookla, the manager's only, one at a time on its own thread.
  The measured upload fills `[access] users`/`per_ip` and `[server] kbps`:
  one number for everyone on the way, and no viewer cap fixed in the code.
  Gate `speedtest`. → docs/OPERATIONS.md ("The connection's speed test"),
  docs/SERVER.md ("How many watch at once").
- **The station's PTT** (`POST /api/ptt` `{"tx":…}`; web.c `ptt_refused`,
  `skim_pipeline_set_tx_hold`) — holds every CW and RTTY pipeline while the
  station transmits (a 30-s cap). No sign-in, but only from the private
  networks fixed in `PTT_LAN` (never settings_from/free_from), with no
  proxy, `host_ok`, no other site's page and a 64-B body. A block takes the
  state as it comes in (`IqBlock.tx`); a hub passes `SKIM_HD_HUB_F_TX`.
  Gates `headless-mock`, `hub`, `hub-mock`. → docs/WEB-SECURITY.md,
  docs/OPERATIONS.md, README (each "The station's PTT").
- **Exit codes are the service contract**: 0 stopped, 2 bad config (stays
  down), 3 no radio ever (nothing sets it now), 75 restart only for a
  `SKIM_SUPERVISED=1` supervisor. Otherwise a restart from the page or an
  update execs in place and never waits out RestartSec. `--install-service`
  (`src/headless/service.c`) writes the unit on these codes
  (`KillMode=process`, or the AppImage dies of SIGBUS).
  → docs/OPERATIONS.md ("Exit codes and the service contract").
- **Telnet connections survive an update** (`src/engine/handoff.c`) — an
  exec in place hands the listeners and logged-in clients of the telnet
  feed, the RBN port and the server's telnet to the new process.
  `skim_handoff_init` is first in main and `skim_handoff_export` runs right
  before execv. A socket that came over is `shutdown()` before close (the
  AppImage runtime holds copies). A crash, systemd or a reboot still drops
  them. Gates `telnet-handoff`, `headless-mock`.
  → docs/OPERATIONS.md ("Telnet connections over an exec").
- **The receiver offline** (`RADIO_RETRY_S` in source_hpsdr_p1.c,
  `offlineShow` in app.js) — a busy, silent or lost Red Pitaya never ends
  the process: it searches again every minute and the page stays up.
  status.json `offline` {why, since} drives the page's card, which never
  covers Settings. → docs/OPERATIONS.md ("The receiver offline").
- **Security for a public address** (`src/headless/web.c`, `manager.c`,
  `minisign.c`) — a manager = an address in `[web] settings_from`, no proxy
  headers, a Host that is this machine AND the manager's password (scrypt,
  never in the config). web.c accepts its own connections and judges a
  body by its length before reading it. The updater installs only a
  minisign-signed release. Every new endpoint keeps WEB-SECURITY.md's rules
  and gets its row in its table. → docs/WEB-SECURITY.md, README ("Running
  it on a public address").
- **GLib 2.74 is the floor** (Debian 12, the AppImage's base; `meson.build`
  `GLIB_VERSION_MAX_ALLOWED`): newer API is a compile error. `meson test`
  does not relink every binary — `ninja -C builddir` first.
  → docs/OPERATIONS.md ("Building").
- **GIO's classes are made before any thread** (`src/headless/gio_types.h`,
  gate `gio-types`) — `skim_gio_types_ready()` is the first call of every
  main that starts threads (ionospotter, the server). A new GIO object type
  made on the main thread while threads run goes into its list, or a start
  can deadlock in GLib's type system for good.
  → docs/OPERATIONS.md ("GIO's types before any thread").
- **Visitors sign in** (`[visitors] login`, default on; `free_from`
  defaults to the private nets; `src/headless/visitors.c`, the gate in
  web.c) — a client that is neither a manager nor free (nor behind a proxy)
  gets the page, but 401 on its data until it signs in with a call (an HMAC
  cookie, 30 days). Visits and refusals are logged, capped. From outside
  there are no machine readings (`SkimHdWebWho`, `status_public`). Gate
  `visitors`. → docs/WEB-SECURITY.md ("Who must sign in").
- **Seats** (`[access]` enabled, per_ip 1, users 20, max_min 0, busy_min 5;
  web.c `seat_*`) — each window of the page from outside free_from holds a
  seat (`X-Sk-Seat`, `?seat=`); a manager and the LAN never do. A refusal is
  429 `seat` + why. Gate `visitors`. → docs/WEB-SECURITY.md ("What one
  client may hold").
- **Adaptive RTTY** (`[decode] rtty_adaptive`, default off;
  `rtty_adaptive_minutes` 2, `rtty_adaptive_spots` 100;
  `src/headless/governor.c`) — RTTY decodes only while a contest runs,
  tested at each full UTC hour and at the start. A paused mode gets no IQ
  and is NaN in the stats. Gate `governor`.
  → docs/OPERATIONS.md ("Adaptive RTTY").
- **The CPU's turbo and top frequency** (`[cpu] turbo`, `max_mhz`; empty =
  left as it is; `src/headless/cpu_ctl.c`) — set at the start and never put
  back. A one-time tmpfiles rule (`skim_hd_cpu_grant_command`) makes root's
  files writable. `SKIM_CPU_SYSFS` = the stand-in; gate `cpu-ctl`.
  → docs/OPERATIONS.md ("The CPU's turbo and top frequency").
- **The thermal guard** (`[thermal] enabled`, default off; `limit_c` empty
  = the sensor's crit − 15, else 80; `src/headless/governor.c`,
  `governor.h`) — when the 5-min mean (never the peak) is over the limit
  for 3 of 5 min, it pauses the local band with the fewest spots, 10 min
  later the next; one band always stays. Bands come back LIFO, each with
  its own drop as hysteresis. A paused band is tried every 30 min. Gate
  `governor`. → docs/OPERATIONS.md ("The thermal guard").
- **Updates** (`[update]` mode auto, hour_utc 3, follow_hub;
  `src/headless/update.c`) — once a day, the latest release is installed
  only with GitHub's digest AND a minisign signature by a built-in key
  (checked before the file is ever run), then a preflight run, then the
  swap at the hour (`.prev` kept). 3 crashes within 15 min roll it back.
  Only a release AppImage updates; the download is close-on-exec. Gates
  `update`, `minisign`. → docs/OPERATIONS.md ("Updates"), docs/HUB.md
  ("The same version").
- **The gates** (`meson test`) — every feature has an offline gate; some
  exist only with gfortran, node, C++20 + Boost or numpy, and those whose
  inputs live outside git skip. A gate leaves nothing in /tmp
  (`skim_test_tmpdir`, `tests/test-tmp.js`, `trap … EXIT`), takes its
  ports from `gate_ports` (`tests/ports.sh`, `skim_test_ports` — never a
  RANDOM base or a port bound to 0 and let go) and never reaches the
  internet (stand-in variables). → docs/TESTING.md.

## The live stations

- **hra3** runs the live IonoSpotter (the hub, with the Red Pitaya) as a
  SYSTEM service `ionospotter` under its own user `ionospotter`
  (`/opt/ionospotter/ionospotter-x86_64.AppImage`, state under
  `/var/lib/ionospotter`, `[update] mode=auto`, 03 UTC). dan cannot read
  its files and has no sudo: look at it through
  `curl -s http://127.0.0.1:8074/status.json`; anything on its files or
  its unit is Dan's (root). The development clone is on hra3 too.
- **hra2** runs a helper of it (worker `hra2`) as dan's user service
  `ionospotter` (`~/ionospotter/ionospotter-x86_64.AppImage`, linger on);
  from a Claude shell `export XDG_RUNTIME_DIR=/run/user/1000` before
  `systemctl --user` / `journalctl --user -u ionospotter`. Dan's how-to:
  `~/ionospotter-navod.txt`.
- **Never a second instance** beside a running one, and never a start
  script run "to test" it. Work on the product goes in a worktree, never in
  the main clone's `builddir`. Builds and gates on hra3 compete with the
  service (docs/TESTING.md). Recorded IQ fixtures live in
  `/var/tmp/skimmer-iq/` (a fresh one: `ionospotter-tci-probe <host>
  <port> <rate> <secs> <dump.cf32>`).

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

- **`docs/MANUAL.md`** — the web interface for a user, English, tab by tab,
  with screenshots in `docs/manual/` taken from a running instance
  (headless Chromium over its DevTools port; Settings as the manager,
  nothing saved; never the Log — it holds visitors' addresses). A UI
  change that a manual section or screenshot shows: update that section and
  retake the screenshot from a running instance. The repo's file is the one
  that ships (a copy on claude.ai is not kept in step).
- **README** — title, one paragraph, the manual callout, Contents, then
  user-first: Highlights, What you need, Quick start, Limits, The web page,
  What it does, How it works, Install / Updates, Run, Running it on a
  public address, Reference, Build / Making a release, Credits (the fork
  note is there), Licence. Each topic in ONE place: a new feature gets its
  bullet in What it does (a headline one also in Highlights), its keys in
  Reference or its own section, its page in the manual — never the same
  description twice. README prose says IonoSpotter (or spotter), not
  skimmer, except for CW Skimmer or RBN skimmers in general.
- **The presentation page** — GitHub Pages from `main` `/docs`,
  https://ok1hra.github.io/ionospotter/ (`docs/index.html`, its pictures in
  `docs/site/`, `docs/.nojekyll`: the .md files are not rendered there).
  Credits, NEVER the author (Dan's word). Screenshots from a running
  instance with the browser's bar cropped. A locator anywhere public is 4
  characters, never the full 6 (a manual screenshot with it had to be
  purged from git history).
- **`docs/cqww2026-extractors.html`** — the CQWW 2026 comparison, served by
  Pages, linked from README and the presentation page: its chart
  containers stay empty in the file, the script draws them (a copy saved
  from a browser held both — every chart twice).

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
src/headless/ the product layer (each feature's files are named in its entry
              above): config (headless.ini, one parser), the sources
              (source_hpsdr_p1 / source_mock / source_hub), web (libsoup),
              stats, the digital modes, the uploads, rp_manage, update …
src/ohf/      the OHF receiver in C (docs/OHF.md)
src/*_main.c  the helpers and benches (ionospotter-ft8d, -js8d, -jttyd, -ohfd,
              -dbq, the replays); src/*_test.c the gates' programs
rp/agent/     ionospotter-rp: the agent on the Red Pitaya (C, POSIX, static armhf)
rp/spike/     rp-spike: measurements on the board (F0), its PC-side scripts
fpga/         IonoSpotter's own bitstreams (docs/FPGA.md), built by hand, .bit in git
web/          the web page (HTML, CSS, JS — built in as a GResource);
              web/neteq/ = WebRTC's NetEq in JS (the waterfall's audio)
tools/design/  the design's lint, renderer, scenes and audit (docs/DESIGN.md)
tools/neteq-ref/  upstream NetEq built from the pin with stubs: compare.sh
              checks web/neteq/neteq.js against it bit for bit
logo/         the IonoSpotter logo (SVG); the GResource serves the icon (top
              left, a card on hover) and -logo-dark (the sign-in) as logo/…
src/headless_main.c  ionospotter: multi-band, no GUI (the source → N pipelines)
weights/      learned weights built into ionospotter (CW v4's and DeepRTTY's networks)
tests/golden/ the golden gate: real-air replay, byte for byte
vendor/wdsp/  in-tree WDSP copy (FFT + resampler)
vendor/wsprd/ WSJT-X's wsprd (the WSPR decoder → ionospotter-wsprd, a helper)
vendor/wsjtx-ft/ WSJT-X's FT8/FT4 decoders (Fortran → ionospotter-ft8d, a helper)
vendor/js8call/  JS8Call-improved's JS8 decoder via WIFILT's shim (C++20 → ionospotter-js8d)
vendor/wsjtx-jtty/ WSJT-X 3.3's JTTY receiver (→ ionospotter-jttyd, a helper)
vendor/onnxruntime/  ONNX Runtime C API header only (MIT) — dlopen at run time
```
