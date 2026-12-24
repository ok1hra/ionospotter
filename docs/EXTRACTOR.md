# The evidence extractor (CW v4, DeepRTTY)

`src/engine/callev.c` decides a CW v4 band's spots from v4's words — each with when it was keyed, its own
frequency and level and the network's log-posterior rows under it — instead of from the text the decoder prints.
`[decode] extractor = fast | balanced | strict | v2 | gated | learned` (default `v2` since 2026-12-23, `strict`
from 2026-12-13, `balanced` before; v2 below and EXTRACTOR-V2.md, gated EXTRACTOR-GATED.md, learned "The learned
decision layer").
`current`, the text extractor (`callsign.c`) of before, left the choices on 2026-12-04 (Dan; "Off a contest"
below: it spots callers and busts): a config that still names it gets the default, `SKIM_EXTRACT=current` keeps it
for the benches. The other CW engines (v1, v2, v3, DeepCW v1) always use the text extractor.

## Why

CQWW 2026 (46.4 h, the live skimmer L on v4 against CW Skimmer Server W, `skimmer-compare`): L found more real
stations than W (recall 91.8 % vs 68.4 %) and busted fewer (1.3 % vs 3.0 %), but **34.9 % of its spot episodes
were "held"** — a pileup's caller spotted as if he called CQ on the runner's frequency — against W's 2.3 %.

Text rules did not get there: dropping a call followed by a name or a report (TRAILNAMED) 30.9 %, a frequency
owner rule 28.9 %, both 24.1 % at the cost of a real station for every 3.6 callers removed. The text has lost what
tells a runner from a caller:

- **time** — the gaps between words and turns; a trailing CQ "blessed" a call 30 s old;
- **voice** — a caller is a few Hz to 40 Hz off the runner and/or 5–25 dB apart; v4's words carry that (their
  own offset to < 1 Hz, their level), the 6-s window's SNR and offset do not; a glued word ("TESTF4LXP") holds
  two voices, its characters' own level and offset split it;
- **certainty** — the network's posteriors; one character between two calls is a coin toss the text hides.

## How it decides

1. **Tracks and voices.** A band's words gather into tracks (±60 Hz). In a track a word joins the voice nearest in
   offset (2.5 Hz scale) and level (8 dB scale), or starts one; a word whose characters change voice (8 Hz, or 15
   dB over ≥ 3 characters) is cut there. A voice's run of words is a turn; a turn ends on another voice or 1.5 s
   of silence. (The CW presets since 2026-12-04: voices 5 Hz / 15 dB, a turn 3 s — "Off a contest"; RTTY's own:
   "RTTY".)
2. **The call.** Every call-like token joins its voice's group (a call within two edits, 10 min). Each reading is
   scored by free-ends CTC (`skim_dcw4_kws_score`: the call anywhere in the rows, a filler around it — so K5GN
   scores inside TESTK5GN) against its own reading, the call reader's FIX, MASTER.SCP within two edits and the
   group's other candidates; the scores sum over the readings. A call outside MASTER.SCP needs its group's
   posterior ≥ 0.95; a MASTER.SCP call read once on the track needs the group to read it so with a calibrated
   P ≥ 0.85 / 0.90 / 0.95 (the preset) — the logistic over MASTER.SCP, ln(reads) and the margin, fitted on the
   dev band-hours against RBN (1 read of an SCP call 82 % right, 2 reads 94 %, 4+ 99.6 %).
3. **The role.** Owner evidence: the call in a turn with CQ/TEST/QRZ (only the turn's first call — a zero-beat
   caller glued on gets none), after TU, or a compatible voice's bare calls next to its marker turn. Caller
   evidence: "<call> 5NN", "R/RR <call>", a bare call answering another voice. A call spots when its owner
   evidence (10 min) is at least twice its caller evidence and, where the track is a pileup (a caller addressed
   in the last 3 min) or another MASTER.SCP call runs it (read ≥ 2–3 times and 2–3× as often lately), when the
   owner evidence came in two cycles ≥ 8 s apart. A look-alike read more on the track wins; the call's voice must
   be the track's runner; the same call again after 10 min.
4. **Corrections.** A group that read call A, spotted, and now reads B better sends a new spot B (the same
   frequency); A is not spotted there again.

The words go in as v4 hands them over (a pipeline block at a time, ordered by when they were keyed); a turn no
word can join any more (≥ 12 s + the turn gap after its end) is closed by the clock too, so a quiet band does
not wait for the next word.

## Into the pipeline

- **A spot** (`ev_spot` in pipeline.c, on the engine thread) passes the operator's `[filter]` (`call_pass`),
  then goes to the station table, the TCI sinks and the feed — **no RBN gate, no hold, no fold**: the extractor
  has weighed the call and its role already. (The learned feed gate still scores the feed's lines, in shadow —
  LIVE-AIR.md, "The learned feed gate".)
- **Its SNR** is the word's window SNR in 500 Hz (`wsnr`, the scale of the text path's spots and of CW Skimmer)
  since 2026-12-03; a word record without one falls back to its level over its floor (`lvl − flo`), which read
  7–9 dB above CW Skimmer on the same stations.
- **Callers** (`skim_callev_set_callers`, on while the pipeline has a `heard_cb`; 2026-12-02, Dan): the stations
  it sees calling — "<call> 5NN", "R <call>", a bare call answering another voice (`SkimCallevSpot.caller`) —
  once a call a respot window, a MASTER.SCP call or one read twice, for the page's spot log and the archive only,
  **never the feed**. The owners' spots are byte for byte the same with it on or off.
- **Names**: the band's engine is `cw-v4.1` while the extractor runs (`cw-v4` on the text path); its spots carry
  the preset's tag (`skim_callev_preset_tag`, "A call cut in two" below; learned's `skim_callev_learned_tag` —
  `learned-0.2o` while the model with its own dictionary decided the last spot).

## Measured

Every number: compare's per-episode analysis (`skimmer-compare/skimcmp`), RBN as the referee, L = the variant,
W = CW Skimmer Server live at the same time. held = held episodes as a share of L's spot episodes; recall = of
the real stations (RBN-confirmed or both skimmers); bust = mangled calls.

**The whole contest** (`ionospotter-callev-replay` over the word dumps of every CQWW band-hour with IQ: 254
pieces, 159.6 band-hours, 15–160 m):

| extractor | recall L / W | held L / W | bust L / W | first L / first W |
|---|---|---|---|---|
| current (text) | 91.6 / 62.8 | 28.1 / 0.8 | 0.9 / 3.0 | 7085 / 5533 |
| fast | 87.1 / 80.6 | 1.6 / 1.1 | 0.2 / 3.0 | 6880 / 3902 |
| **balanced** | **86.8 / 81.1** | **1.2 / 1.1** | **0.2 / 3.0** | **6388 / 4301** |
| strict | 86.7 / 81.1 | 1.2 / 1.1 | 0.2 / 3.0 | 6106 / 4524 |

Since 2026-12-04 (the off-contest fix and a quiet band's rules, below; the same pieces):

| extractor | recall L / W | held L / W | bust L / W | first L / first W |
|---|---|---|---|---|
| fast | 87.7 / 79.8 | 2.3 / 1.1 | 0.3 / 3.0 | 6730 / 4315 |
| **balanced** | **87.5 / 80.4** | **1.7 / 1.1** | **0.3 / 3.0** | **6291 / 4790** |
| strict | 87.4 / 80.5 | 1.7 / 1.1 | 0.3 / 3.0 | 6032 / 5069 |

Without the 18 band-hours it was tuned and chosen on: balanced 87.1 / 81.1, held 1.2 / 1.1 — no overfit. By
band (balanced, recall L / W): 15 m 84.6 / 73.3, 20 m 84.6 / 77.6, 40 m 86.2 / 76.7, 80 m 89.5 / **92.1**,
160 m 92.3 / 91.6 — W still reads more of 80 m. (W's recall moves with the variant: the real stations are
those RBN confirms or both skimmers found.)

**How it got there** (dev / 6 Saturday band-hours, the first variants dev only; the last ones dev / holdout /
holdout 2, 6 band-hours each, never tuned on):

| variant | held | recall | bust | |
|---|---|---|---|---|
| text extractor on the same replay | 34.9 | 88.4 | 1.5 | |
| voices + turns + owner/caller, text calls | 17.0 | 89.6 | 43 | garbage inflated the denominator |
| + CTC call groups deciding (l2) | 10–12.5 | 77–81 | 0.3–3.7 | groups absorb junk: real SCP calls lost |
| CTC groups as a filter, SCP calls pass (p13) | 29.2 | 87.3 | 2.5 | |
| + fold (a voice's group reads another SCP call) | 26.0 | 86.8 | 0.9 | |
| + near (a look-alike read ≥ 2× as often) | 15.6 | 85.7 | 0.5 | |
| + pileup persistence 8 s, 180 s (p25) | 7.1 / 7.9 / 7.3 | 84.7 / 86.9 / 85.4 | 0.6 / 0.1 / 0.6 | |
| + R/RR, the marker turn's first call, dominance 3/3× (q8) | 5.0 / 5.8 / 5.3 | 84.6 / 86.8 / 85.4 | 0.5 / 0.1 / 0.6 | |
| + an SCP call read once needs P ≥ 0.9, dominance 2/2× (q12) | 2.0 / 1.9 / 2.5 | 83.9 / 86.4 / 84.3 | 0.5 / 0.1 / 0.5 | old referee |

The last row in compare's old referee; the referee fix below brings q12 to 0.9 / 1.2 / 1.0 (W 1.1 / 1.1 /
0.6). Taking the words in the order they reach the extractor, as live (the prototype took them by keying time):
recall −0.8, held unchanged, earlier than W more often.

## Off a contest (2026-12-04)

Live 0.10.0 (balanced) against CW Skimmer Server, 80/40/20/160 m, Russia left out of both sides (the live
`[filter] bad=Russia`): of W's CQ stations it caught 72 % over 12-02/03 where the text extractor had caught
84–86 % (11-24/25, 11-30); an A/B on 12-03, the same hours of the day: current 84 %, balanced 55 %. CQWW never
showed it. A 2.5-h recording of 80 and 40 m that evening (`[record]`, 18:23Z) replayed through v4 and both
extractors, RBN the referee:

| 80 + 40 m, 2.5 h | recall L / W | held L / W | bust L / W |
|---|---|---|---|
| live (current) | 85.9 / 68.6 | 8.5 / 0.0 | 8.2 / 1.6 |
| current, replayed | 86.8 / 67.9 | 9.2 / 0.0 | 7.1 / 1.5 |
| balanced before | 59.4 / 83.2 | 3.1 / 0.0 | 0.0 / 1.5 |
| **balanced since 2026-12-04** | **70.7 / 78.7** | **4.7 / 0.0** | **0.0 / 1.5** |
| … and a non-SCP call at P ≥ 0.70 (`tau`) | 77.6 / 75.9 | 3.4 / 0.0 | 3.5 / 1.5 |
| **+ a quiet band's rules (`qso`, below)** | **79.9 / 74.1** | **5.1 / 0.0** | **1.3 / 1.5** |

Why the calls were lost (`SKIM_CALLEV_WHY=1`: each call not spotted and the rule, each turn's tokens): a
station calling CQ was never its frequency's owner. v4 glues a quick "CQ CQ CQ DE" into one word —
"CQCQCQDE", "CQDEEA1EYL" — which was no marker; a weak station's QSB (offset 3–5 Hz, level 10–15 dB from word
to word) split it into two voices, and a voice change ends a turn; its own 2-s pauses ended turns too. The CQ
and the call fell into different turns. The fix (CW presets; RTTY unchanged): a glued CQ run is a marker and
one or "DE" glued before a call is taken off it (`cq_glue`), voices 5 Hz / 15 dB apart (`vf`, `vl`, were
2.5 / 8), a turn spans 3 s (`turn_gap`, was 1.5). CQWW, the whole contest (as above): recall 86.9 → 87.5 (W
81.0 → 80.4), held 1.2 → 1.7, bust 0.2 → 0.3, the median spot 2 s → 1 s before W's.

What was still lost after that (45 stations, `SKIM_CALLEV_WHY`): 21 read but under `tau` — calls MASTER.SCP
does not know (it is made of contest logs; a ragchewer is seldom in it); 18 never the frequency's owner —
stations in a QSO ("DE ON7DQ GE DR MATS UR", "SQ6JAN SQ6JAN SQ6 AN K" after "CQ CQ CQ DE"); 6 never read by v4.
A non-SCP call simply at P ≥ 0.70 caught 6 points and busted 3.5 % (CQWW: bust 0.3 → 0.7, held 1.7 → 2.2).

### A quiet band (2026-12-04, Dan)

"The lower proof tied to the band's spots of the last five minutes; who calls whom in a QSO; a delay is
better than a call thrown away." The band's activity is the extractor's own spots in the last `q_win` (300 s):
the recording's two bands had 2–5 (at most 13), CQWW 70 (10 % under 26). At `q_lo` (10) or fewer the band is
quiet, at `q_hi` (25) or more it is a contest's and every rule is as it was; in between the proof slides; the
first 300 s after a start count as busy (no count yet). On a quiet band (CW presets, `qso` bits; RTTY off):

- `QSO_CQX`: a word starting with CQ is a marker — "CQSKCC", "CQDX", "CQCQPOTA" (v4 glues them).
- `QSO_ONLY`: a turn of calls and the words that say nothing about who sends (K, KN, BK, AR, SK, PSE, DE, a
  fragment of ≤ 3 characters — "SQ6 AN") counts as calls only, so it links to its voice's CQ before it.
- `QSO_DE`, `QSO_PDE`: "<whom> DE <who>" (or "<whom> DE" closing the turn before) — who sends, whom it works.
  Who runs this frequency of late: its own. Whom runs it: who called it — a caller, as "<call> 5NN". Neither
  has: the one heard on the frequency 30 s earlier holds it ("ON5UK DE OZ7AEI" after ON5UK's CQs). No whom
  named ("DE YO8DOH", "… ON5UK ON5UK" | "DE OZ7AEI K": the turn before names it) and another call ran the
  track in the last 90 s: not its own. Undecided: the rules of before. Whom is "named by its partner".
- `QSO_TAU`: a non-SCP call needs P ≥ `tau` − quiet × (`tau` − `tau_q` 0.60) — and was read in `q_turns` (2)
  turns of its own or named by its partner. A clean non-SCP call has P 0.18 / 0.50 / 0.82 / 0.95 after 1 / 2 /
  3 / 4 reads (its prior −3 against "each read its own string"): three reads instead of four. A call starting
  with DE is not taken on it (rare on the air — Germany gives DE numbers to listeners; "DE03T" was "DE 03T").

The recording: recall 70.7 → 79.9 (W 74.1 on the same stations), held 4.7 → 5.1, bust 0.0 → 1.3 — one station
(H3GU for HA3GU: v4 lost the A, three turns alike) and EA3I, which RBN has and the referee does not pair. Of
the 67 calls the lower proof let out, 65 are in RBN or W's CQ spots. CQWW, the whole contest: recall 87.5,
held 1.7 (331 spots of 19949, was 330), bust 0.3, the median spot 1 s before W's — the contest bands stay
busy. The `callev` gate's fixtures were regenerated (20 m CQWW: two calls a turn earlier, 177 → 181 spots;
40 m: 70 → 89).

Still missed there (40): v4 never read the call (EC1EE, HA3GU, T5ZZ…), calls read once or twice only, and a
QSO's stations that never called CQ while we listened.

## A call cut in two, a portable call's piece (2026-12-14, Dan)

Two spots off a contest Dan saw on the page — E6BB (Niue) on 18 MHz at midnight, D6MM (Comoros) — were busts
every extractor made: v4 read EA6BB as "E6BB" in three of four turns, and SV1/4L6MM as the two words "SV1/"
and "D6MM". "Find an algorithm for the second — offline, as the Windows skimmers do; exotic one-character
prefixes less likely, but with a statistical footing, and never throw the real ones away."

The datalog of 12-08 … 12-14 (27 sessions, every band, contests and quiet hours) replayed through
`ionospotter-extcmp-retro spots --p` and judged an episode (a call × band, spots < 20 min apart) at a time
against the sessions' RBN telnet: **conf** = an RBN spotter has the call within 1 kHz, 30 min — unless
the RBN's majority reads another call one or two edits away (≥ 3× its spotters, ≥ 3), then **bust**, as
where only such a call is there; **held**, **unconf** as extcmp. (RBN alone is no referee for this:
E6BB had 8 RBN spots — other skimmers bust alike — EA6BB 3280.)

What strict's 533 busts were: a call less its head or tail 246 (171 tail, 75 head), a letter for a letter
55, mixed 48 — and of the 246 cut ones 172 had the missing piece as the word **next to it** in the same
turn (SP1AE "N", DL4L "AP", "U" Y7RM, "D" K5LN, "E" W3DI, HB9 "DCL", OK "0EN"): v4 put a word space into the
call. The class a bust falls in (MASTER.SCP; patt3ch's shape: 2 "+", 1 listed, 0 none):

| strict, before | SCP "+" | non-SCP "+" | non-SCP listed | non-SCP none |
|---|---|---|---|---|
| busts of the episodes | 1.9 % | 6.1 % | 30.8 % | 7.9 % |

A prior against rare shapes does not pay on its own: held where non-SCP and listed or none, a one-character
prefix — 49 busts for 55 confirmed calls lost; held where a longer call heard here before is more
frequent — 51 for 21; CW Skimmer's 2 / 3 / 4 reads by shape on top of ours — 35 for 120. The word gap
does not tell a cut call from a word space (the distributions overlap). E6BB itself (an inner letter lost,
8 nats against EA6BB after four reads) needs knowing that EA6BB exists — nothing here does that.

**What was done** (callev.c, CW presets; RTTY off — not measured):

- `slash_hold`: a call read next to a portable prefix ("SV1/", "F/" — 1–4 characters, a digit or two
  letters, a lone letter only where the ITU gives one) or suffix ("/P", "/QRP", "/3") in half its reads
  or more within `caller_window` is not spotted alone. Half, because a runner a portable caller calls
  ("UY7LA IK3/…") is read without the slash far more often — "any read" lost UY7LA's six episodes.
- `join_pieces` (9): two neighbouring tokens, each a piece of its own, whose concatenation is a valid
  call are read as that call where its shape is no rarer than the piece's, its suffix after the last
  digit ≤ 3 letters ("HA8LCA" "K" is not HA8LCAK) and it is not the call's own repetition ("YT7FT" "Y"). A
  call MASTER.SCP does not know joins only once it was read whole or joined alike before (within
  `caller_window`) — the first version joined at once and, in CQWW's 20 m pileups, made calls of noise:
  F6BP took F6KOP's group, another call held TM9R's frequency; both are back. Two non-calls ("HB9"
  "DCL", bit 4) and a join refused where the whole is one edit from another call of the turn (BV4CT "D"
  "V4CT" → DV4CT) were measured and left off: more busts than calls.

| | datalog strict | datalog v2 | CQWW strict | CQWW v2 |
|---|---|---|---|---|
| confirmed episodes | 11542 → **11861** | 11529 → **11831** | 43706 → **43762** | 43665 → **43723** |
| busts | 533 → **408** | 297 → **239** | 676 → **625** | 513 → **489** |
| bust rate | 4.32 → **3.26 %** | 2.46 → **1.94 %** | 1.51 → **1.39 %** | 1.15 → **1.10 %** |
| held | 178 → 177 | 182 → 183 | 451 → 446 | 317 → 317 |

(CQWW = the 254 band-hours of `extract-full` replayed by `ionospotter-callev-replay` with the pinned
MASTER.SCP, judged the same way against the contest's RBN telnet log.) A call × band confirmed in the
datalog: strict 4827 → 4927, v2 4842 → 4924; lost there strict 5, v2 9 — N3TWX (IN3TWX), N3NJB (IN3NJB),
LA9NE (LA9NEA), G0U, F4I, SP2H, W2R: pieces RBN "confirmed" because others bust alike; KY6AA was
LZ/KY6AA; BV4CT on 17 m (one turn "BV4CT D V4CT": DV4CT took a read) the one real call. D6MM is not
spotted; E6BB still is. The `callev` gate's 40 m fixture was regenerated (UA4ANV 7 min earlier); 20 m
CQWW and golden byte for byte.

The CW presets' spots are reported since as **fast-0.1, balanced-0.1, strict-0.1, v2.1** (Dan: "otherwise we will
not know later what we compare with what") — status.json's `extractor` / `shadow`, analysis.db, extcmp.tsv and its
page, the trace (`skim_callev_preset_tag`); the config keeps the bare names (`extractor=strict`), RTTY's presets
theirs (unchanged), the Gated rule is `gated`. A next change of what a preset spots takes the next number there.
The learned preset's are `learned-0.2` / `learned-0.2o` (since 2026-12-21; "The learned decision layer").

### The weakest character's cp — rejected (2026-12-15, Fred WF8Z)

Fred's mail of 2026-12-14, from the Gated rule's eight worst hours of hra3's datalog: v4's confidence of each
character (the word record's `cp`) tells a bust — hold a call MASTER.SCP does not know where the median over
its reads of its weakest character's cp is low (0.35–0.45), or swap that character for the one letter that
makes a MASTER.SCP call. On his hours ten busts went for each real call.

Measured on the bench above (main 22524cc's strict and v2, `join_pieces` 9), judged the same way. A spot's
reads: the words on its band within 150 Hz and the 900 s before it that hold the call (a word decoded in two
neighbouring slots counted once), each read's lowest cp over the call's characters, the median over the reads.
Held where that is under the threshold, the call is not in MASTER.SCP and not a beacon (/B); **fix** = the
weakest position (the commonest over the reads) swapped where exactly one MASTER.SCP call comes out, else
held. 335 of the datalog's 49 972 spots had no read found (kept).

| datalog | strict confirmed | strict busts | v2 confirmed | v2 busts |
|---|---|---|---|---|
| as now | 11895 | 408 | 11865 | 239 |
| held under 0.35 | −10 | −15 | −11 | −14 |
| held under 0.40 | −14 | −19 | −15 | −17 |
| held under 0.45 | −25 | −29 | −26 | −26 |

(The confirmed counts are this judge run's: the sessions' RBN log has grown since the table above.)

- **About one real call for each bust.** The busts held are a few stations — at 0.35 seven of the fifteen
  are DJ1TI (DJ2TI), the rest B9DT, F8NY, HJ3GU, OK1ZTP, SM6JR; the real calls lost are ordinary ones:
  DF4BV, DL5TT, EA3CC, EA4BL, G0DJA, G0NXA, M0SHM, M1EDF, SV1SXA, VU2GSM, at 0.45 also IT9JLX, PA3BYW, S55S,
  GM0GOV, JI2XLN and HA3GU — HJ3GU's own station.
- **Nothing in a contest.** CQWW's 254 band-hours: not one bust held at any threshold, 1–4 confirmed lost.
  98 % of its spots are MASTER.SCP calls (off a contest 67 %), which the rule does not touch; its busts are
  mostly another real call, and the others read a median cp of 0.75.
- **The fix corrected nothing** and made busts: 9 episodes at 0.35, 14 at 0.45 — DJ1TI → DJ4TI (the pinned
  MASTER.SCP has no DJ2TI), real DF4BV → DF0BV, EA3CC → EG3CC, S59AW → SQ9AW, E3CC → E7CC (EA3CC: a
  letter missing, none wrong), F5PJA → F5PJG (F5POJ, the same). The weakest character is often not the wrong
  one.
- Why his hours said ten to one: the thresholds were chosen on the same eight hours, the Gated rule's worst,
  and part of those busts (N3TWX for IN3TWX) `join_pieces` now takes away first.

## How sure (p, pcal; 2026-12-09)

Dan asked whether a decoder knows, as a number 0–100 %, how sure it is that a call is right. Here it does, twice:
**p**, the call's share of its voice group's posterior (the candidates' summed free-ends CTC over every reading,
against "each read its own string"), and **pcal**, the logistic of "How it decides" step 2 (MASTER.SCP, the margin
over the runner-up, ln reads) fitted against RBN on the CQWW dev band-hours. Every spot carries both since
2026-12-09 (`SkimCallevSpot` p, pcal, reads — of the spotted call itself, with its own margin where it is not its
group's best; NAN where no group holds it): the pipeline's trace (`SKIM_CALLEV_TRACE`, [datalog]'s callev file),
analysis.db's `spot_ctx` (`p_call`, `pcal`, `reads`), `ionospotter-callev-replay --p`. `SKIM_CALLEV_GROUPS=1`
prints every group update (`grp <t1> <Hz> <id> <token> <best> <p> <pcal> <reads> <margin> <scp>`) — the bench's
input. Nothing it decides changed (gate `callev` and golden byte for byte). A learned spot's `pcal` is the model's
P (`nn_decide`), not this logistic.

Checked with `tools/callev-cal.py` against RBN's raw archive of the day, on the gate's two band-hours. The
truth: **day** = RBN spotted the exact call that UTC day (any band), **bust** = not that, but a call within
two edits on the band within 0.5 kHz and 10 min, **unknown** = neither (a caller RBN never hears — RBN only
spots CQs — or junk; the truth cannot tell). A busted call that is another real call counts as right: so
does the referee.

| | 40 m off a contest (12-03, 150 min) | 20 m CQWW (11-28 19Z) |
|---|---|---|
| spots, RBN-confirmed that day | 87 of 89 | 181 of 181 |
| … their pcal | 0.12–1.0 (21 in 0.6–0.7, all right) | 0.09–1.0 (ECE 0.07) |
| group updates, MASTER.SCP calls (decided ones) | ECE 0.016: 0.99+ → 95 % day, 0 busts | ECE 0.08: 0.65 → 83 %, 0.75 → 94 %, 0.85+ → 98 % |
| group updates, other calls | ECE 0.34: 0.5–0.6 → 22 % day (69 % unknown), 0.6–0.8 → 77–89 % | — |

What it says:

- **pcal is calibrated where it decides** — a MASTER.SCP call's group, the only place it is a gate (a call
  read once). There it reads true off a contest too.
- **Not for a call MASTER.SCP does not know.** The contest's fit caps it at ~0.8 however often it was read
  (CQWW: a non-SCP call ≤ 51 % right even repeated) and gives a call read once with one candidate 0.53 (the
  margin of a lone candidate is 30 by convention). Off a contest a repeated non-SCP call was right 77–89 %
  of the time (a rare DXCC, a new call), a one-read lone one 22 %.
- **Not as a spot's certainty.** A spot has passed the role rules and the turns (owner evidence, the runner,
  the look-alikes) — what pcal does not see: of 270 spots, 268 were real calls (99 %), whatever pcal said.
  Showing pcal on a spot as "70 % sure" would mislead. A spot-level number needs its own fit (P(right | pcal,
  MASTER.SCP, reads, the band's quietness, the rule that let it out)) on many off-contest band-hours with a
  better truth than "RBN heard it that day" — now that analysis.db keeps p, pcal and reads with every spot,
  weeks of [db] analysis give the data.

## Rejected
- A quiet band's "DE <call>" as the sender's own, whoever it worked (2026-12-04): a station answering a CQ
  says "ON5UK DE OZ7AEI" — held 3.5 → 11.4 % on the recording. Who calls whom (above) decides it.

- **Text rules** (TRAILNAMED, a frequency owner from the text): 24 % held at best, a real station lost for
  every 3.6 callers.
- **The CTC groups deciding every call** (l2): a group absorbs junk and the posterior is shared among near SCP
  calls — recall 77–81. As a filter (non-SCP calls only, fold, near) they keep recall.
- **A calibrated gate on every SCP call** (p20, P ≥ 0.9): held 5.0, recall −3.2. Only a call read once needs it.
- **Hopping** (a call read on another track ≥ 400 Hz away lately is hunting, not running; also only when it was
  addressed as a caller there): held −10 to −50 %, recall −5 to −13 points — S&P stations that run later
  lose.
- **The weakest character's cp** (Fred WF8Z, 2026-12-15): about a real call for every bust off a contest,
  nothing in CQWW, the SCP fix only busts — "A call cut in two" above.

- **A word closes only its own track's turn** (`turn_own`, others by the clock after `turn_lag`; 2026-12-04):
  words reach the extractor by emission time, up to 8 s late, so another track's later word closed a turn too
  early. Off a contest +9 stations of 143 on the recording, but on CQWW a quarter of the spots ≥ 9 s later
  (p90 +24 s) whatever the lag (2–12 s). Kept as a knob, off.

## The referee fix (skimmer-compare)

An episode joins one call's spots by time only. A call spotted at two places (a QSY, or a run and its own S&P
calls) had its median frequency between them: the referee looked where neither spot was, missed RBN's spots at
both, and the held rule found whoever RBN heard in between — 32 of one variant's 71 held episodes, W's held
halved the same way. Since 2026-12-01 the verdict and the held rule look at every place the episode spotted
(`arbiter.places`).

## RTTY (DeepRTTY)

`[decode] rtty_extractor = fast | balanced | strict | current` (default `balanced`) decides an `rtty:deep` band's
spots the same way (`skim_callev_new_rtty`); the classic RTTY engine always uses the text extractor. DeepRTTY's
words carry 33 classes in ITA2 code space at 66.7 frames/s (`nc`, `fps`): a call is scored by free-ends CTC over
its code sequence with the shifts (`skim_drtty_kws_score`, a lost shift 3 nats), and a call's other-shift reading
(JAQABC for JA1ABC) is one more hypothesis. Each character carries its own level and pair centre (`cl`, `co`:
the IQ under it, a DFT ±60 Hz around the pair) — without them a 12-s window's runner and caller had one level and
one offset and were one voice.

RTTY's own knobs (against CW's): a 100 Hz track; voices 20 Hz / 8 dB apart (a character's pair centre scatters
more than a CW tone's); a word cut at a 20 Hz jump (8 Hz cut callers' calls into fragments that went out as
busts: L2KF, F5I, OK2H). RTTY's turns: "TU DE <call> QRZ?" and "CQ TEST DE <call>" — the call after DE owns
the frequency (and is the turn's first call: the one before TU is the caller just worked); "DE <call>" opening a
turn, "<call> DE <call2>" and "599 52 52 DE <call2>" — a caller. A DE-turn as the owner's whatever came before
it raised held 8.9 → 12.5 % (dev) — S&P callers open with "DE <call> <call>". The calibration (`PCAL_W_RTTY`)
is CW's: the presets differ by under a point, the read-once gate decides a handful of spots.

**JARTS 2026, 40 m, 13 band-hours (21Z–09Z) against RBN** (`rtty_referee.py`: recall of RBN's RTTY stations in
7002–7089 kHz, |Δf| ≤ 1 kHz; strong = ≥ 3 RBN spotters; held = our spot where RBN has another call within
0.25 kHz ±2 min by ≥ 2 spotters and not ours within 0.5 kHz ±10 min; bust = no RBN spot ±1 h, not in
MASTER.SCP). Dev hours 0 2 4 6 8 10, holdouts 1 5 9 12 and 3 7 11; the knobs chosen on dev only.

| | recall | strong | held | busts |
|---|---|---|---|---|
| classic engine, text extractor | 31.3 % | 46.9 % | 25.9 % | 1 |
| DeepRTTY, text extractor | 35.9 % | 52.9 % | 28.6 % | 4 |
| DeepRTTY, evidence fast | 30.8 % | 48.6 % | 4.7 % | 1 |
| **DeepRTTY, evidence balanced** | 30.6 % | 48.3 % | **4.0 %** | 1 |
| DeepRTTY, evidence strict | 30.5 % | 48.2 % | 4.5 % | 1 |

Holdouts (balanced): strong 44.7 / 42.7 %, held 5.7 / 2.4 % (text extractor 47.8 / 46.2, held 30.0 / 26.7). The
one bust (E2BKC) was corrected to IZ2BKC 8 s later. What the text extractor spots and the evidence one does not
are mostly S&P callers ("DE K0JJR K0JJR", "K0JJR 599 72 72") that RBN spots from one or two of its skimmers — on
the runner's frequency: the held rule's own kind, refused on purpose. The steps on dev (balanced, strong /
held): CW's knobs on window-wide levels 53.5 / 8.9; per-character levels 49.0 / 2.2; voices 20 Hz 51.2 / 4.6;
the 20 Hz cut 53.5 / 3.8. A 60 or 150 Hz track, own_ratio 1 or 3, link_gap 5 s, vl 12 dB: within a spot.

**20 m, the same 13 hours** (14002–14089 kHz — the recording's edge: JARTS ran mostly 14079–14120, so 321
strong RBN stations, few of them each hour): strong recall classic 23.4 %, DeepRTTY text 30.2, evidence
balanced 25.9 %; held 22.5 / 27.9 / 2.4 %; busts 1 / 2 / 0 — the same picture as on 40 m (text − evidence
4.3 points of strong recall there, 4.6 here).

**Tools and the shadow (2026-12-12, Dan).** The bench above is `tools/callev-bench/rttyrun.sh` +
`rttysum.py`; synthetic RTTY with known truth is `tools/pileup-sim` `--mode rtty` (its README). `[decode]
rtty_extractor_shadow = fast | balanced | strict` (`SKIM_EXTRACT_RTTY_SHADOW`) runs a second extractor on
DeepRTTY's words as `extractor_shadow` does on CW v4's: never sent, the trace's `"ev":"shadow"`, analysis.db's
events `shadow` (`mode` RTTY), the status; blank or `none` = none (the default). v2 is refused for RTTY (it
would run as balanced): an RTTY v2 is tuned on recorded RTTY contests' datalog — one contest (JARTS) is too
little. The config refuses v2, gated and learned for `rtty_extractor` and `rtty_extractor_shadow` alike
(config.c); `tools/pileup-sim` `scene.py --mode rtty` writes ITA2 FSK scenes, `realism.py` checks them against
real DeepRTTY dumps. A first look on 18 synthetic
scenes (not a choice): CW v2's knobs without the Morse distance found 83 % of the runners against balanced's
73 %, busts 0.7 against 1.7 %, held 8.5 against 5.0 %; P(role) alone, fitted on CW, held 2.6 %.

## Extractor v2 on synthetic truth (2026-12-10 … 12-11)

**The method is Vojta OK1IAK's**: traffic whose every transmission is known (who sent what, as runner or
caller, when, where), through his ionospheric simulator [pathsim](https://github.com/bubnikv/pathsim) (a
Watterson channel a station, its own preset and seed), mixed into IQ and decoded by CW v4 — then the extractor's
spots are judged against the truth, not against RBN (whose busts and held calls are CW Skimmer agreeing with
itself, below what our bust rate can be resolved against). `tools/pileup-sim/` (README there): `scene.py` the
traffic (stations behaving as Morse Runner's — written from that behaviour, not its code), `run.sh` a scene's
chain, `set.sh` a set, `sum.py` the variants side by side with McNemar's test against today's balanced
(every synthetic number is a comparison), `tools/callev-truth.py` the verdicts. v4's clean-word rate against
SNR on the scenes is the real CQWW's (20 m: 26/44/49/61 % at 0/10/20/30 dB; midlat-quiet 27/35/39/48,
ccir-good 49/54/55/58).

The knobs (all off = balanced byte for byte): `over_link`/`over_any` (one voice's turns within link_gap are one
over: "CQ CQ DE" | "VE3NB" | "VE3NB K" as v4's 3-s windows cut it), `more_markers` (CWT/SST/MST as TEST,
"<call> NAME NR" an exchange), `role_lr` + `rw0…rw14` + `role_thr`/`role_veto` (P(role), a logistic model over
the role's evidence — `role_feats`, `SKIM_CALLEV_FEAT=1`, fitted by `tools/pileup-sim/role-fit.py`),
`dedup_ov` (one copy by time overlap, whatever the text), `open_tau`/`open_part`/`open_n` (the open set),
`prior_nonscp` (existing), `prior_nonscp_q` (a quiet band's), `part_track` (a call inside a longer one read on its track), `glue_rules`, `torn_tail`, `scp_pmin`, `scp_rival`, `cal_lr`/`cw0…cw9`/`cal_gate`/`cal_veto` (P(call)), `qsy_s`/`qsy_df`/`qsy_mode` (the QSY handoff), `morse_scp`/`morse_n`/`morse_near` (Morse distance), `occ_inc`/`occ_zero` (a copy's weight).

Dev set, 33 scenes, 262 runner segments; P(role) two-fold (weights fitted on one half, run on the other):

| variant | recall | held | bust | median latency |
|---|---|---|---|---|
| balanced | 59.5 | 1.9 % | 2.5 % | 68.7 s |
| v2b = over_link 20, over_any, more_markers, busy_s 60 | 67.2 | 5.8 % | 2.6 % | 68.7 s |
| P(role) alone, P ≥ 0.85 | 65.3 | 3.9 % | 1.7 % | 80.3 s |
| v2b, P(role) veto under 0.5 | 66.4 | 2.8 % | 2.2 % | 68.7 s |
| **v2c** = that + prior_nonscp −1.5 | 67.2 | 2.7 % | 2.7 % | 67.6 s |

On the two real fixtures (CQWW 20 m an hour, 40 m off a contest) against RBN: 20 m 81 → 80 calls RBN heard,
no bust either; 40 m 48 → 54, bust 2 → 3, unknown to RBN 0 → 2. Transfer to real air is not shown by two
band-hours: the full CQWW and the 2.5-h recording decide.

A synthetic "contest" scene had ~4 spots in 5 min — a quiet band to the extractor (q_hi 25; CQWW ~70), so
its quiet rules ran in every scene. With them off (`qso=0`, what a busy band does) v2c holds 0 of 100
contest units against v2b's 3.8 %, recall the same. **A dense set** (8 scenes × 15 min, 90 runners in 40 kHz,
3538 stations a scene; 12–57 spots in 5 min, mostly over 25; P(role) fitted on the dev set only):

| variant (728 runner segments) | recall | held | bust | median latency |
|---|---|---|---|---|
| balanced | 76.8 | 1.9 % | 2.6 % | 97.2 s |
| v2b | 81.3 | 6.4 % | 2.9 % | 98.3 s |
| v2b, P(role) veto under 0.5 | 81.0 | 2.6 % | 3.0 % | 102.2 s |
| v2c (prior_nonscp −1.5 everywhere) | 81.5 | 3.1 % | 4.2 % | 98.6 s |
| v2d (−1.5 by the band's quietness, `prior_nonscp_q`) | 81.2 | 2.8 % | 3.6 % | 102.2 s |
| **v2d + `part_track` 2** | 81.2 | 2.9 % | 3.0 % | 102.2 s |

On a busy band a lower non-SCP prior lets fragments out (KA3KA3E, N9TA for N9TAE), off a contest it finds
calls RBN heard — so it follows the band's quietness (`prior_nonscp_q`, as tau_q): v2d is v2c on the dev set
(67.2 / 2.7 / 2.7) and on real 40 m (53 calls RBN heard, against balanced's 48), fewer busts than v2c on the
dense set. Its extra busts over balanced were mostly calls cut short whose whole call was read on the same
track (OK5D for OK5DF, V2WD for PV2WD, G0W for SG0W): `part_track` 2 holds a call inside a longer valid one
read there lately as often as it — dense 3.6 → 3.0 % (balanced 2.6), dev 2.7 → 2.2 (balanced 2.5), real 40 m
bust 3 → 2 (balanced 2) with its 53 calls RBN heard; no segment lost. Mode 1 (any longer read) cut busts to
1.8 % but lost 17–20 runners whose call sits inside some longer reading. **Still not a win**: against
balanced, dense +4.4 recall for +1.0 held and +0.4 bust.

**Under 1 % (v2e, 2026-12-10; Dan: held and bust under balanced, under 1 %).** The busts left were all SCP
calls or glued strings, each a mechanism of its own: `glue_rules` 1 a non-SCP "<call>EST/TEST" (WR0UEST),
2 a non-SCP call with a letter-digit pair twice (KA3KA3E, IS0RS0A); `torn_tail` a call followed in its turn
by a 2–3-character piece that makes another SCP call with it ("EA5T XH" of EA5GXH, "GI5I DX") — not a
piece of TEST/5NN/QRZ, of the call itself or a QSO word (as first written it took TEST's pieces and lost 8
runners); `part_track` 5 an SCP call inside a longer SCP call read twice on the track (OK5D of OK5DF). The
held left were CWT runners' "N2WLY DAN" with the number lost or misread: `more_markers` 2 takes
"<call> <name>" at a turn's end or before a token with a digit as an exchange. Tried and dropped: a floor
on the group's p for SCP calls (`scp_pmin`) — 27 % of right SCP spots have p < 0.001 (the null "each read
its own string" wins on noisy reads; the posterior needs its temperature, F2.3), 0.1 cost 77 runners;
`scp_rival` (the group's best another SCP call) changed nothing.

| v2e: over_link 20, over_any, more_markers 2, busy_s 60, P(role) veto 0.75, prior_nonscp_q −1.5, part_track 5, torn_tail, glue_rules 3 | recall | held | bust | median latency |
|---|---|---|---|---|
| dense, balanced | 76.8 | 1.9 % | 2.6 % | 97.2 s |
| dense, v2e | 79.5 | 0.7 % | 0.3 % | 116.8 s |
| dev (P(role) two-fold), balanced | 59.5 | 1.9 % | 2.5 % | 68.7 s |
| dev, v2e | 63.7 | 1.2 % | 1.2 % | 81.4 s |

Both sets: held 6 of 754 units (0.8 %), bust 4 (0.5 %); balanced 14 (1.9 %) and 19 (2.5 %). Real: 40 m
48 → 50 calls RBN heard, RBN-elsewhere 4 → 0, bust 2 → 2, unknown 0 → 1; CQWW 20 m 81 → 79 (W3GH, ZL4TT
read once or twice, vetoed by P(role); LZ9V not spotted — LZ9W runs that track). **The price is time**: the
veto waits — paired on the same segments 91 of 553 come over 10 s later, 81 earlier, p90 +33 s. Paired with balanced on the same segments the latency's median is unchanged; 11 of 559 come over
10 s later, 89 over 10 s earlier.

**P(call), the posterior calibrated (F2.3, 2026-12-10).** The group's p is no probability: 27 % of right SCP
spots have p < 0.001 (the null "each read its own string" wins on noisy reads, ρ = 1 whatever the copies).
`call_feats` takes what the posterior is made of — the call's CTC sum over "each read its own string" and
over its strongest rival, each per read (a temperature: the weights are 1/τ) and in all, ln reads,
MASTER.SCP, the call's length, the band's quietness — and `tools/pileup-sim/cal-fit.py` fits P(call right)
on synthetic truth (any role; `SKIM_CALLEV_CFEAT=1`); `cal_lr` + `cw0…cw9` put it on the spot in place of
pcal (`tools/pileup-sim/variants.txt` v2ec, fitted on dev + dense). What weighs: MASTER.SCP, the call's
length (a short one is a fragment), the margin over the rival, the reads.
- Between synthetic sets (fitted on one, judged on the other's candidates): ECE 0.02–0.03, AUC 0.96.
- Real air (CQWW 20 m, 40 m off a contest; right = RBN heard the call within 1 kHz and 30 min, wrong = a bust
  of an RBN call, the rest left out): AUC 0.97 / 0.90, the upper half calibrated (0.84 → 0.96, 0.97 → 1.00),
  the lower half too low (0.00–0.07 → 12–33 % right); ECE 0.14 / 0.21. It ranks on real air; its numbers need
  a rescale fitted there (two parameters on the full CQWW) before a page shows them.
- **Not a spot's certainty** either (as pcal): a spot passed the rules and 99–99.7 % of spots are right; with
  2–4 wrong spots a set nothing at the spot level can be fitted.
- **Not a gate**: P(call) ≥ θ alone in place of the rules (`cal_gate`) loses 46–154 dense segments at the
  rules' bust rate (an SCP call read twice is right far more often than its evidence alone says); as a veto
  over v2e (`cal_veto` 0.02–0.2) it changes nothing — v2e's last busts are SCP calls read many times, P(call)
  high.

**The QSY handoff (F2.5, 2026-12-10).** A runner that moves more than a track's 60 Hz starts from nothing
on the new track: too few markers of its own (`own`), a pileup around it (`busy`), its call unproven again
(`unknown`) — 11 of the 96 moves of the QSY set (`tools/pileup-sim/README.md`) lost after the runner was
spotted before, the others late. `qsy_s` / `qsy_df` / `qsy_mode`: a call established as a runner on
another track (spotted, or `own_need` markers) whose reads there ended at most `qsy_s` before its first
read here, `qsy_df` Hz away or less, brings its markers along; mode bit 2: a call spotted there is proven
(the call rules skipped), bit 1: only once it has a marker of its own here.

| QSY set (12 scenes, 96 moves) | recall | held | bust | median latency | moves found | their median latency |
|---|---|---|---|---|---|---|
| balanced | 52.6 | 5.1 % | 5.1 % | 68.0 s | 53 | 64 s |
| v2e | 60.4 | 0.9 % | 2.8 % | 93.8 s | 60 | 95 s |
| v2f = v2e + qsy_s 180, qsy_df 500, mode 2 | 65.1 | 0.9 % | 2.7 % | 57.5 s | 69 | 40 s |

Window 30 / 60 / 120 / 180 / 300 s: moves found 62 / 64 / 66 / 67 / 68 (mode 3); qsy_df 1000 = 500; mode 2
the earliest. On dev and dense v2f is v2e (dev +2 segments, dense +1, no held or bust more); real 20 m and
40 m the same spots — 9 handoffs, each a track split by drift (62–115 Hz) or a move (270–309 Hz); three
carried a misread variant (OU5R, XM5R of OM5R; EO35UARL) that spotted nothing. The QSY set's busts are
non-SCP calls one Morse element off (OF3DCH for JF3DCH, M8JLM for M8JLZ) and one cut short (EA3FU of
EA3FUJ) — F2.6's question.

**Morse distance (F2.6, 2026-12-10).** `morse_gen`: every string one Morse step from a call — a dot or a
dash turned, lost or added in a character, a character split in two or two merged, an E or a T added or
lost, up to two elements added to the last or the first character (the end or the head cut off);
`morse_dist`: the edit distance over the elements with '|' between characters. The QSY set's busts were
OF3DCH (JF3DCH: J's first dot lost) and M8JLM (M8JLZ: Z's two dots), both MASTER.SCP calls — the network's
rows say O and M (the group's margin over the SCP call 9 nats): more candidates cannot fix it, a rule can.
- `morse_scp` 1: a non-SCP call one Morse step from an SCP call is held. Synthetic sets: the two busts
  gone, but dense −12 runners; real 40 m off a contest −8 calls RBN heard (F4VUK of F4VWK, …): real
  non-SCP calls lie next to SCP calls often. With `morse_n` 3 (read fewer than three times): −1 real
  (F4VUK, read twice). 2 (spot as that call when the only one): as 1.
- **3**: … only for an SCP call read on the band within 15 min (a runner that moved, a station read
  better elsewhere), `morse_n` 3: the QSY set's bust 2.7 → 0.9 %, nothing lost anywhere — real 20 m and
  40 m the same spots. 4 (spot as it): no unit more.
- `morse_near` (the look-alike rule also by Morse distance ≤ 1, 2): no spot changes anywhere.
- Real 40 m's busts are not one step: H3GU (HA3GU, not in MASTER.SCP, its A lost: three steps), DE03T
  (nothing near), YT3TK — "YT3T K" glued, both in MASTER.SCP: `glue_rules` bit 4 holds a call + K whose
  stem is read on its track as often (bust 2 → 1, nothing lost).

v2g = v2f + `morse_scp` 3, `morse_n` 3, `glue_rules` 7 — the QSY, dev and dense sets together (868 units):
held 7 (0.81 %), bust 5 (0.58 %); balanced 19 (2.25 %) and 24 (2.84 %) of 845.

**A copy's weight (F2.7, 2026-12-10).** A copy whose characters' offset and level lie apart (`inc` =
`cut_cost` per character, in cut_df / cut_dl units; `SKIM_CALLEV_OCC=1` prints it) is read wrong far more
often — 88 % of copies under 0.1 read the call exactly, 33 % at 0.3–0.5 — and not by its SNR (in every 5-dB
band the same fall). Weighted in its group (`occ_inc`: w = 1 / (1 + (inc/occ_inc)²)) it costs recall on
every synthetic set (dense −2…−5 segments, dev −1…−3) and changes no held or bust: a wrong copy's rows
still hold the call, the CTC sum uses them. Zero weight from inc ≥ 0.5 (`occ_zero`, two voices in one
copy) is neutral everywhere — synthetic, the whole CQWW, off a contest. Left off.

**Real air (F0, 2026-12-10).** The whole CQWW (159.6 band-hours) and the 2026-12-03 off-contest 80/40 m
on hra3 (`tools/callev-bench/`): today's balanced 87.4 / 1.6 / 0.3 and 79.9 / 5.1 / 1.3 (recall / held /
bust, RBN the referee) — EXTRACTOR.md's numbers.

| | CQWW recall | held | bust | off a contest recall | held | bust |
|---|---|---|---|---|---|---|
| balanced | 87.4 | 1.6 % | 0.3 % | 79.9 | 5.1 % | 1.3 % |
| v2g | 87.3 | 1.3 % | 0.2 % | 80.5 | 1.9 % | **3.1 %** |
| v2g without prior_nonscp_q | | | | 76.8 | 2.1 % | 0.7 % |
| v2h = … and without part_track | 87.4 | 1.3 % | 0.3 % | 79.4 | 2.7 % | 0.7 % |
| **v2i** = … with part_track 6 | **87.4** | **1.3 %** | **0.2 %** | **79.4** | **2.0 %** | **0.7 %** |
| v2j = v2i + glue_rules 8 | 87.4 | 1.3 % | 0.2 % | 79.4 | 2.0 % | 0.7 % |
| v2k = v2j + part_track 7, glue_rules 16 | 87.4 | 1.3 % | 0.2 % | 79.4 | 2.0 % | 0.7 % |
| CW Skimmer Server (W) | 80.5–81.1 | 1.1 % | 3.0 % | 74.1–76.3 | 0 | 1.5 % |

Off a contest v2g traded busts for recall: `prior_nonscp_q` (a quiet band's non-SCP calls on less proof)
spotted A7KW (YU7KW), S51MS (S51WS) — the synthetic set's quiet scenes did not show it. It acts only on a
quiet band, so the CQWW does not see it go. Its other losses there were real calls held by `part_track`
(HB9EPE, IU1BFI, G0GYY: "HB9EPEK" — the call and its K — read as a longer call) and by single noisy longer
reads (F5VHNZ, DL8RJP): `part_track` 6 = 5, but "<call>K"/"<call>KN" is the call and its K, and the
longer one must be read twice. Synthetic, v2i: QSY set bust 1.8 %, dev 1.2, dense 0.5 (held 0.9 / 1.2 /
0.7) — 7 busts of 872 units together (0.8 %). The P(role) veto (fitted on synthetic) still holds a few
real quiet-band calls (ES7GN, HB9DOS, YU7RQ); v2g without prior_nonscp_q and without the veto: off a contest
77.1 / 4.0 / 1.4 — kept.

Rejected (measured):
- **P(role) alone in place of the rules**: some runners spotted 30–60 s later (the model learns that a runner
  is the one heard longest), and on real 20 m 8 calls RBN heard elsewhere against 4.
- **Rescoring a glued word against its parts** ("SN7KEST" as SN7D + TEST, free-ends CTC over the word's rows):
  v4 is 17–25 nats surer of its own reading than of the call; nothing to take.
- **One posterior threshold for every call, SCP or not** (the open set): as soon as the null ("each read its
  own string", `cons`) is weak enough to keep recall, busts go 2.5 → 7–10 % — calls cut short (CT1H for
  CT1HIX): free-ends CTC scores a call's part wherever the call scores, and the whole call is rarely a
  candidate of the group. Off a contest on real air it found 5–11 more calls RBN heard: sim and air disagree,
  so not without the real benches. `prior_nonscp` −1.5 alone: +2 segments, busts the same; −1 raises them to
  3.6 %.
- **Time-overlap dedup** (`dedup_ov` 0.5): ~0.2 % of real words, no spot changed anywhere. Kept, off.

### The locked test of v2i — written before it ran (2026-12-11)

The candidate is v2i exactly as `tools/pileup-sim/variants.txt` line `v2i` stands in commit 8124597; the
reference is balanced. The set: `N=3 tools/pileup-sim/set.sh test test` — 33 scenes (12 contest with
hoppers and QSY, 6 CWT, 6 ragchew, 3 split, 3 skip, 3 flutter), seeds from 100001, the test half of
MASTER.SCP's calls (scene.py's hash), generated for the first time for this run. Files as they stand
(sha256): scene.py e9efcb69…, set.sh e301252d…, run.sh 539c70ed…, callev-truth.py 60aec69b…, sum.py
eb84f817…. Run once; nothing in callev.c, the knobs or the scorer changes after it has.

v2i passes when all hold, pooled over the set (sum.py's ALL line):
1. held ≤ 1.0 % and bust ≤ 1.0 %, each with its Clopper–Pearson 95 % upper bound ≤ 2.0 %;
2. held and bust each no higher than balanced's on the same set;
3. recall ≥ balanced's − 1 point, and McNemar's test against balanced not significantly worse (p < 0.05
   with more units lost than won);
4. in no kind more held + bust units than balanced by more than 2.

Reported, not judged: the latency (Dan: not critical), recall and errors per kind. A failure is written
here as it stands; a fix after it is a new candidate, judged on a new locked set.

**Result (run once, 2026-12-11): v2i fails criterion 1, passes 2–4.**

| test set, 264 runner segments | units | held | bust | recall | lat s (median) |
|---|---|---|---|---|---|
| balanced | 179 | 3.4 % (6; ≤ 6.5) | 2.8 % (5; ≤ 5.8) | 64.0 | 94.6 |
| v2i | 188 | 1.6 % (3; ≤ 4.1) | 1.6 % (3; ≤ 4.1) | 70.1 | 111.3 |

1. held 1.6 %, bust 1.6 % — over 1.0 %, the upper bounds 4.1 % over 2.0 %: **failed**. The criterion
   could not be met with an error at all: 188 units give an upper bound of 1.6 % with none and 2.9 % with
   one — the set is too small for a 2 % bound; that was not worked out before (it should have been).
2. held 3 vs 6, bust 3 vs 5: passed.
3. recall 70.1 vs 64.0, McNemar +21 −5, p < 0.01 in v2i's favour: passed.
4. per kind held + bust: contest 5 vs 9, CWT 1 vs 2, the rest 0 vs 0: passed.

v2i's six errors: three busts balanced makes too — T6A for EU6A (SCP, 2 reads), PA3NQ for PA3C (non-SCP,
4 reads), EW8CWT for EW8K (the CWT's name glued to the call, non-SCP, 4 reads) — and three callers
spotted as runners (DL1ALX, R9AE, VE4MA: SCP, 2 reads each; R9AE balanced spots too). Per kind
contest recall 75.8 vs 72.7, CWT 75.0 vs 50.0, ragchew, skip, flutter the same; split 0 units on both (no
caller spotted where the DX is not heard).

### The second locked test, v2j and v2i — written before it ran (2026-12-11)

After the first: **v2j** = v2i + `glue_rules` 8 (a non-SCP call ending in the event's word CWT/SST/MST/TEST
while a call that starts with the rest is read on the track as often — the spent set's EW8CWT for EW8K);
on dev, dense, QSY, the whole CQWW and off a contest it is v2i's result (the CQWW byte for byte). The
candidates are v2j and v2i as `tools/pileup-sim/variants.txt` stands in commit dc2b57b, the reference
balanced. The set: `SEED=200001 N=10 tools/pileup-sim/set.sh test2 test` — 110 scenes (40 contest, 20 CWT,
20 ragchew, 10 split, 10 skip, 10 flutter), new seeds, the test half of MASTER.SCP's calls, generated
for the first time for this run; ~630 units expected. Files (sha256): scene.py e9efcb69…, set.sh
9853bbd5…, run.sh 539c70ed…, callev-truth.py 60aec69b…, sum.py eb84f817…. Run once.

The bound is now within reach (worked out first, this time): at 600 units, up to 6 errors keep the
Clopper–Pearson 95 % upper bound under 2.0 % (6 → 1.96 %, 7 → 2.18 %) and the rate at 1.0 %. A
candidate passes when all hold, pooled over the set (sum.py's ALL line):
1. held ≤ 1.0 % and bust ≤ 1.0 %, each with its upper bound ≤ 2.0 %;
2. held and bust each no higher than balanced's;
3. recall ≥ balanced's − 1 point, McNemar's test against balanced not significantly worse;
4. in no kind more held + bust units than balanced by more than 3 (ten times the scenes of a kind).

v2j is the candidate to go on with if both pass; v2i only if v2j fails and it passes. Reported, not
judged: the latency, recall and errors per kind.

**Result (run once, 2026-12-11; 873 runner segments): neither passes — bust over 1 %.** (The run was
paused for two hours: one scene beside the live service's sunrise load dropped its 10 m blocks; the
scenes are deterministic and nothing was scored before all 110 were done.)

| | units | held | bust | recall | lat s (median) |
|---|---|---|---|---|---|
| balanced | 569 | 1.2 % (7; ≤ 2.3) | 5.4 % (31; ≤ 7.3) | 61.4 | 66.1 |
| v2i | 591 | 0.8 % (5; ≤ 1.8) | 2.2 % (13; ≤ 3.5) | 66.2 | 83.9 |
| v2j | 587 | 0.9 % (5; ≤ 1.8) | 1.5 % (9; ≤ 2.7) | 66.2 | 83.9 |

v2j: 1. held passes, bust 1.5 % (bound 2.7 %) **fails**; 2. passes (5 vs 7, 9 vs 31); 3. passes (recall
+4.8, McNemar +55 −13, p < 0.01); 4. passes (contest 6 vs 20, CWT 5 vs 13, flutter 2 vs 2, ragchew 1 vs 1,
skip 0 vs 2). v2i fails 1 the same way (2.2 %). Bust per kind, v2j vs balanced: contest 0.3 vs 4.9 %,
CWT 4.0 vs 10.8, flutter 10.0 vs 9.5, ragchew 1.6 vs 0, skip 0 vs 3.6.

v2j's nine busts: three more glued CWTs whose C ran into the call's last character — DF3XRWT (DF3XP),
RN1ORWT (RN1ON), IP4NWT (IP4C): glue_rules 8 wants the whole word; a torn head or tail of a non-SCP
call (C8WC for AC8WC, W3I for W3IK, 5–6 reads); one Morse step between SCP calls (NE7D for GE7D, VK5T
for VK6T on flutter, EU4E for EU4EK); OK2W for OK2PEM on a ragchew. Its five held: callers spotted as
runners, SCP, 1–3 reads (UA4WAU, KQ4COV, N5YJZ, DV9IHK, OZ7P).

### The third locked test, v2k — written before it ran (2026-12-11)

**v2k** = v2j + `part_track` 7 (a non-SCP call inside an SCP call read on its track within 900 s is its
piece: W3I of W3IK, C8WC of AC8WC) + `glue_rules` 16 ("WT" after the call or after the call less one
character, while a call starting with that is read here as often: DF3XRWT, RN1ORWT, IP4NWT — CWT's C run
into the call's last character). Found on the second set's errors, which made that set dev: there v2k's
bust is 0.9 % (v2j 1.5), dense 0.3 (0.5), dev and QSY unchanged. Not yet on real air (the CQWW
recording left hra3 the same day) — that check stays a gate of its own, before any preset.

The candidates: v2k, and v2j beside it, as variants.txt stands in commit df51ce3; the reference
balanced. The set: `SEED=300001 N=10 tools/pileup-sim/set.sh test3 test` — 110 scenes as the second's,
new seeds, generated for the first time for this run, run only while the live service is calm. Files
(sha256): scene.py e9efcb69…, set.sh 9853bbd5…, run.sh 539c70ed…, callev-truth.py 60aec69b…, sum.py
eb84f817…. The criteria are the second test's 1–4, unchanged (at ~600 units up to 6 errors each).
v2k is the candidate to go on with if it passes; v2j's line is reported only.

v2k on real air (the recording from hra2's disk over NFS, 2026-12-11): off a contest v2j's spots; on the
CQWW 12 spots fewer in 20 of 254 band-hours, each a non-SCP piece of an SCP call — SP1AE (SP1AEN, 4×),
L4TT (ZL4TT), B0DX (HB0DX), B2GV (YB2GV), M2WQ (OM2WQ), EC7W, DM5R, F5Y, VA1E — RBN's count one call
fewer (23 248 → 23 247), held 251 of 19 747.

**The third set is void (2026-12-11).** 70 of its 110 scenes (every non-contest kind) never rendered:
their station seeds (seed × 10⁵ + n, from 30100100001) passed 2³² and pathsim's option parser refused
them, while it took smaller overflows wrapped mod 2³² — the earlier sets (dev, both locked sets, QSY,
dense) all rendered, so all wrapped, and run.sh now passes the seed mod 2³² (their scenes the same,
byte for byte). The runner's summary printed the 40 contest scenes before this was seen (v2j = v2k
there: held 1.0 %, bust 0.6 %; balanced 2.2 / 2.6); nothing was changed after it. A run.sh changed
after the plan and a set partly seen: the set is not finished — a fourth one replaces it.

### The fourth locked test, v2k — written before it ran (2026-12-11)

As the third: the candidates v2k and v2j (variants.txt in df51ce3), balanced the reference, criteria
1–4 of the second, v2k the one to go on with. The set: `SEED=400001 N=10 tools/pileup-sim/set.sh test4
test`, 110 new scenes, run only while the live service is calm. Files (sha256): scene.py e9efcb69…,
set.sh 9853bbd5…, run.sh 450e061e…, callev-truth.py 60aec69b…, sum.py eb84f817…. Every scene must
render; a failed one voids the set again.

**Result (run once, 2026-12-11; all 110 rendered, 888 runner segments): v2k fails criterion 1 by one
held unit, passes 2–4.**

| | units | held | bust | recall | lat s (median) |
|---|---|---|---|---|---|
| balanced | 570 | 2.8 % (16; ≤ 4.2) | 3.2 % (18; ≤ 4.6) | 61.6 | 64.5 |
| v2j | 570 | 1.1 % (6; ≤ 2.1) | 1.1 % (6; ≤ 2.1) | 64.2 | 78.0 |
| v2k | 568 | 1.1 % (6; ≤ 2.07) | 0.7 % (4; ≤ 1.6) | 64.2 | 78.0 |

v2k: 1. bust passes; held 6 of 568 = 1.06 %, bound 2.07 % — **fails** (five would have passed); 2. passes
(6 vs 16, 4 vs 18); 3. passes (recall +2.6, McNemar +51 −28, p = 0.01); 4. passes (contest 5 vs 13, CWT 3
vs 15, flutter 0 vs 2, ragchew 2 vs 2, skip 0 vs 2). glue_rules 16 / part_track 7 took CWT's bust 3.6 →
1.8 % (v2j → v2k), nothing else moved.

Its six held: callers spotted as runners, all SCP — R8PD, SP2EOA, OK1AMF (2 reads, 21–24 s into the
scene), DL1RCD (3), DK4KH (1 read, ragchew), DL4PT (5, ragchew). Its four busts: one Morse step or a torn
read between SCP calls — EA4DW (EA4LW), 9A5D (9A5BWW), LY4A (LY4RLS), K9J (K9JK, non-SCP, 5 reads, where
K9JK was not read on the track within 900 s).

### Accepted as preset v2 (2026-12-11, Dan)

Dan accepted v2k with its missed mark (held 6 of 568, one over the bound) as the preset **v2** (`[decode]
extractor = v2`; `V2_KNOBS` in callev.c = variants.txt's v2k line; `--preset v2` gave v2k's spots on both real
fixtures and on test4 scenes). Balanced stayed the engine's default, byte for byte (the config's was strict from
2026-12-13 — EXTRACTOR-GATED.md — and is v2 since 2026-12-23). Its story for a user, with the credits (Rudy N2WQ's proposals, Vojta OK1IAK's method):
[EXTRACTOR-V2.md](EXTRACTOR-V2.md). `[decode] extractor_shadow` (`SKIM_EXTRACT_SHADOW`) runs a second preset on
the same words, recorded only — the callev trace's `"ev":"shadow"` lines, analysis.db `spot_ctx.shadow` and events
kind `shadow`, status.json bands `shadow` — to refit P(role) on real air and to see v2 live beside balanced before
any default changes. Since 2026-12-13 `extractor_shadow2` (`SKIM_EXTRACT_SHADOW2`) runs a third (`shadow2`,
`spot_ctx.shadow2`, the events' `slot`); blank = strict for shadow 1 (v2 while strict is the one in use; v2 from
2026-12-13 to 12-23), gated for shadow 2, `none` = none; never the one in use nor the same one twice.

## The learned decision layer (preset `learned`, 2026-12-11, Dan)

Dan: "the output may come later, but it should catch the most at an error under 1 %". The rules' tree
(own/busy/dom/once/unknown/near/runner/part/torn/glue/veto) is replaced by a GBDT; everything before the
decision stays algorithmic (tracks, voices, turns, candidate groups, CTC scores).
- **Rows**: at every decision (a call read in a closing turn) `hyp_row` writes one line for the read call and
  one for its group's best — 67 numbers the rules look at and more (`SKIM_CALLEV_HYP=FILE` dumps them; the
  columns are `HYP_COLS`). The spot-state columns (`kspot_age`, `cspot_age`, `ot_spot`, `csuper`) are not
  features: in the product they would be the model's own spots, in training the rules'.
- **Decision** (`nn_decide`, `g0.py decide`): the better of the two rows (the read call's unless the best's P is
  strictly higher) is spotted at P ≥ θ (0.97), once a call within 150 Hz and `respot` s. The v2g rules run inside
  as before (v2.1's since 2026-12-15, "On v2.1" below) — their state is what the model was trained on — but their
  spots never leave (`spot_out` keeps its bookkeeping, no callback). RTTY takes balanced (a CW model; the config
  refuses `learned` for RTTY).
- **Labels**: real air judged by RBN (`tools/pileup-sim/nn/real.py`): pos = RBN spotted the call within
  ±0.5 kHz and 15 min; held = RBN knew the call those days but not within 2 kHz and 30 min; bust = never
  spotted, another call within Levenshtein 2 spotted nearby; OK1HRA's own spotters left out. Data: CQWW 2026
  (262 band-hours, `extract-full`) and hra3's `[datalog]` sessions of 2026-12-09/11 (400 band-hours off a
  contest); folds by band-hour, a locked set of whole UTC hours each (sets2.txt hold2, sets-dl.txt).
  LightGBM, 400 trees of 31 leaves.
- **Synthetic truth** (pileup-sim) does not train it: the default scene mix was far harsher than air at the
  hypothesis level (adversarial AUC 0.995 → 0.965 after the F1 knobs) and adding 16 randomized scenes (159 k rows) to the real training moved the curve by little: weight 1 +81 CQWW calls RBN heard at θ 0.97, the same error; weight 3 +249 at θ 0.98 (0.8 % both), off a contest about the same curve. Their adversarial AUC is still 0.94: the scenes have too many calls a track (17 vs 9) and no station heard on two tracks at once (`ot_own`, `ot_df`) — S&P callers and QSY are what the generator lacks. Generation 2 (2026-12-12: ex-runners S&P before and after their run, roamers, wide off-frequency callers,
callers drawn to a loud run, a runner's life 1–60 min, `randset.py` gen 2 + `scene.py --runner-sp-span`; 24 scenes,
316 k rows, 2 reads) brought the call's age and the rows a candidate to the air's, but its AUC stayed 0.95–0.98 and
it adds nothing: RBN-confirmed calls at the same day+bust, interpolated over θ, real only / + sim weight 1 / weight 3
— CQWW at 0.5 % 39259 / 39070 / 38982, at 0.8 % 39991 / 40047 / 39899; datalog at 1.3 % 3755 / 3705 / 3740. The
scenes still misread twice as often next to a call read more (variant rows 0.17 vs 0.085). Synthetic truth stays a
test of the structure, not training data.

Measured (θ 0.97 unless said; L = IonoSpotter, judged as scorefull/callev-rbn-quick):

| | v2g rules | learned |
|---|---|---|
| CQWW, 243 open band-hours, scorefull recall / bust / held | 87.6 / 0.2 / 1.3 | 88.6 / 0.1 / 1.2 (θ 0.98: 87.9 / 0.0 / 0.7) |
| CQWW hold2 (read once, θ 0.98, the CQWW-only model) | 85.4 / 0.3 / 0.9 | 85.4 / 0.1 / 1.1 |
| hold2, the shipped model (CQWW + datalog), read once: CQWW 6 band-hours, RBN-confirmed calls / day+bust | 1332 / 1.3 % | 1357 / 1.8 % (θ 0.98: 1338 / 1.3 %) |
| hold2, the shipped model, read once: hra3 datalog 56 band-hours off a contest | 664 / 2.5 % | 694 / 1.0 % (θ 0.98: 643 / 0.9 %) |
| hra3 datalog, 341 open band-hours, RBN-confirmed calls / day+bust | 3870 / 3.1 % | 4023 / 1.8 % (out of fold) |
| synthetic, 16 randomized scenes (F1 knobs, 2618 runner segments), recall / bust+held | 91.8 / 0.5 % | 93.8 / 0.4 % (θ 0.98: 93.0 / 0.3 %) |
| 2026-12-03 off a contest, 40 + 80 m, RBN-confirmed calls | 165 | 166 |

**The second read** (`learned_reads` 2, after audit 1 below; `real_train.py --min-reads 2` over the same
out-of-fold P, hold2 not read): a row whose call was read once on its track (creads 1) waits. RBN-confirmed calls
/ day+bust, all open band-hours:

| | v2g rules | learned θ 0.97 | learned θ 0.97, 2 reads | learned θ 0.98, 2 reads |
|---|---|---|---|---|
| CQWW, 243 band-hours | 39537 / 1.2 % | 40628 / 1.2 % | 39979 / 0.8 % | 39375 / 0.5 % |
| hra3 datalog, 341 band-hours | 3870 / 3.1 % | 4023 / 1.8 % | 3925 / 1.6 % | 3683 / 1.2 % |

On CQWW it moves the curve (θ 0.98 without it: 39797 / 0.8 %); off a contest it slides along it. The spot comes
one read later — in a run the next QSO, 10–30 s.

**Audit 1** (2026-12-11; blind, 80 spots of 2026-12-03 40 + 80 m where the two differ or agree, each taken apart
from the IQ with `listen.py` and the day's RBN file; `/mnt/sda/skimmer-sim/audit-1/verdicts-claude.tsv`, Dan's
14 verdicts agree but for a014 (he heard E74R once, then E74A, and left it open), and a008 (he: unknown; ON7DQ's
"CQ SKSE DE ON7DQ" is plain on the air)):

| spotted by | spots | right | bust | held (a caller) | named only |
|---|---|---|---|---|---|
| the model only | 25 | 23 | 2 (E74R → E74A, NX6T → RX6MY: an SCP call read once, its true form read within seconds) | 0 | 0 |
| the rules only | 30 | 21 | 6 (H3GU, S51MS, DE03T, DK2N, A7KW, PI3NTC: glued or one element off) | 3 | 0 |
| both | 25 | 24 | 0 | 0 | 1 (F5IYJ, in a QSL bulletin's list) |

The differences favour the model 23 : 21 right with 2 : 9 errors. Its errors are one kind — the rule
"an SCP neighbour one element away is being read here too: wait for the second read" (docs/CW-OPERATING.md)
would have held both. A station in a ragchew without a CQ heard was counted right when RBN had it calling CQ on
that frequency the same hour (a040, a043).

**More air** (2026-12-12): hra3's other [datalog] sessions (12-08 … 12-11, v4 unchanged since 0.13.0) gave 123
band-hours more (`hra3-dl2`, 1315 calls the rules spot). The shipped model on them, never seen: rules 1263 RBN-confirmed
/ 2.8 %, model θ 0.97 + 2 reads 1291 / 1.4 % — as out of fold. Trained with them (+33 % off-contest rows), the first
datalog's curve moved: at 1.3 % day+bust 3755 → 3828 calls, CQWW unchanged.

**Audit 2** (2026-12-12; the model's spots off a contest that RBN does not confirm — 109 of 5325 spots, θ 0.97 + 2
reads, datalog out of fold and hra3-dl2 fresh, hold2 left out — and 15 confirmed ones blind; judged from v4's words
± 250 Hz and RBN's spots, no IQ there; `nn/audit2.py`, `/mnt/sda/skimmer-sim/audit-2/`):

| RBN's class | items | right | bust | caller | named | unclear |
|---|---|---|---|---|---|---|
| confirmed (control) | 15 | 14 | 1 (EA1E for EA1EYL — RBN's skimmers split it too) | 0 | 0 | 0 |
| day | 56 | 21 | 15 | 13 | 5 | 2 |
| bust | 26 | 0 | 25 | 0 | 0 | 1 |
| other | 27 | 10 | 7 | 6 | 3 | 1 |

So 31 of RBN's 109 "errors" are right (a short CQ, a QSY, a ragchew without CQ) and the model's real error off a
contest is ~75 / 5325 = 1.4 % (+ busts RBN shares). The 47 busts: a call split or glued at its edge ~20 (EA1E YL,
I N3TWX, P A2BM, R2S CO, ON5SE+CQ, EA5EX+EA), one element or regrouped letters ~13 (DJ1TI, HJ3GU, G4CV for G4XRV,
IZ8S8K for IZ8SYI, EA2HE), one sloppy operator read OK1DR/OK0DR for OK1DWF on four days (9), and a beacon's locator
JN36EQ (3). Almost all are non-SCP, read 3–16 times on the track (creads), and their true call is an RBN regular not
in MASTER.SCP — repeats do not catch them, a dictionary of the air's calls would. The 28 role errors: a caller right
after the runner's K/TU (19), a call the owner sent (9).

**The air's dictionary** (2026-12-12, Dan: path (b) — IonoSpotter keeps the calls RBN's telnet feed spots): four
features from RBN's CW spots of the 30 UTC days before the row's day (never its own day — no echo of the label;
`nn/known.py`, `real_train.py --known`): log1p of the candidate's own spots (kn), of the best other call one edit away
(ke1), two edits (ke2, calls ≥ 5), and one or two characters longer or shorter at the edges (kedge). Out of fold,
RBN-confirmed calls at the same day+bust, without → with: CQWW at 0.5 % 39224 → 39598; datalog 1 at 1.3 % 3828 → 4249;
datalog 2 at 1.0 % 1244 → 1374; busts at θ 0.97 30 → 8. RBN judges a model that leans on RBN, so **audit 3** read
the spots only one of the two makes (697 off a contest; all 72 unconfirmed and 40 confirmed, blind):

| only the model … | spots | sample | right | bust | caller | named |
|---|---|---|---|---|---|---|
| without the dictionary, RBN-confirmed | 126 | 20 | 19 | 1 (OK1ZTP — RBN's own split) | 0 | 0 |
| without, unconfirmed | 49 | 49 | 10 (PA4F, PA0RLM, DL2DT, R3ZCE… — RBN never had them) | 25 | 8 | 6 |
| with the dictionary, RBN-confirmed | 499 | 20 | 20 | 0 | 0 | 0 |
| with, unconfirmed | 23 | 23 | 16 | 2 | 4 | 1 |

Net ≈ +385 right spots and −38 errors on ~5300: the error off a contest ~1.4 % → ~0.7 %; the price is ~10 real
stations RBN never spotted.

**Not in the product** (2026-12-15, Dan: "všechny funkcionality ionospotteru mají být dostupné i offline … na RBN
ho můžeme trénovat, ale nemůžeme používat trvale"): the dictionary was in the product for three days — a collector
of RBN's telnet feed (`rbn_calls.c`, `[decode] rbn_calls`), its day files (`known_calls.c`, gate `known-calls`) and
the model trained with them (`callev_gbdk_tables.h`, spots `learned-0.1k`) — and left it again: a station without
the internet would have run a different extractor than one with it. The learned preset reads only what the machine
has (the words, MASTER.SCP, the good calls); the RBN labels its training and judges it, never decides a spot. The
code is in git (a2b8e07), `nn/known.py` and `real_train.py --known` stay for research.

**IonoSpotter's own spots as the dictionary?** (2026-12-15, Dan: "interní databáze se stále plní … četnost může
něco napovědět"): hra3's spots.db (2026-12-05 … 12-15, 1.0 M spots, 48 k calls, 41 k of them from the digital
modes) against learned's spots of the fresh test below, a call's history = the UTC days BEFORE the spot's:

| learned's spots, RBN says … | calls | own spot any day | own CW ≥ 3 days | own digital | own CW on ≥ 2 bands | ≥ 3 bands |
|---|---|---|---|---|---|---|
| confirmed | 9665 | 75 % | 42 % | 22 % | 53 % | 30 % |
| the call not there that day | 105 | 72 % | 34 % | 26 % | 48 % | 28 % |
| bust | 58 | 52 % | 29 % | 3 % | 9 % | 0 % |

Its own busts repeat — on the same band (a call misread again and again: half of them are in our own history, a
third on three days) — but not across bands, and the digital modes (CRC'd) hold none. So the bands a call was
spotted on and its digital spots tell a bust from a real call; how often alone does not. Built the same day (next paragraph).

**Its own dictionary** (2026-12-15, Dan: "udělej slovník z vlastních spotů a přeuč model"). A call's record of a
UTC day = the CW bands it was spotted on (a mask) and whether a digital mode had it; nine features of a candidate
from the 30 days before its day (`nn/own.py`, `src/engine/own_calls.c`, bit for bit — gate `own-calls`, 20000 real
candidates): ob (CW bands), od (days), og (digital days), and the best call one edit away, two edits away (≥ 5
characters) and at the edges, each its ob and og. History for every training row: hra2's own telnet feed as the
compare recorded it (2026-11-19 … 12-04, `skimmer-compare/logs/local-*.log`: CW, FT8, FT4, JS8, WSPR) and hra3's
spots.db (12-05 …) — CQWW had 9 days before it, the datalogs 20–25. `real_train.py v21 --own own.pkl` (the same
roots, sets, `--min-reads 2`), out of fold at θ 0.97, RBN-confirmed calls / day+bust, without → with:

| | without | with its own dictionary |
|---|---|---|
| all open band-hours | 45280 / 0.8 % (bust 31) | 45315 / 0.8 % (bust 21) |
| CQWW | 40013 / 0.8 % | 39955 / 0.7 % |
| datalog 1 | 3967 / 1.5 % | 4026 / 1.4 % |
| datalog 2 | 1300 / 1.4 % | 1334 / 1.1 % |

The fresh week (hra3-dl3, never trained on; its dictionary hra2's and hra3's spots of the days before each row),
calls / RBN-confirmed / day / bust / day+bust, both through the C replay:

| | θ 0.97 | θ 0.98 |
|---|---|---|
| without | 9863 / 9665 / 105 / 58 / 1.7 % | 9320 / 9198 / 73 / 31 / 1.1 % |
| with its own dictionary | 10032 / 9841 / 123 / 33 / 1.6 % | 9588 / 9461 / 93 / 17 / 1.1 % |

+176 confirmed and 25 busts fewer at θ 0.97; +263 at the same 1.1 % at θ 0.98. Less than the RBN's dictionary gave
(10174 / 1.2 %), all of it offline. θ stays 0.97.

**In the product**: every spot of this station (`spot_log_add`, not a peer's) goes into the dictionary, whatever
the extractor; `<state>/ionospotter/own-calls/YYYYMMDD.tsv` ("CALL<TAB>cwmask<TAB>digital"), today's every 10
minutes and at the end, 31 days kept. A first start without it fills it from [db] — a child (`ionospotter
--own-calls-seed DIR`, the web server's process never opens the database; its spots with no source, the 31 days
before today; the export's kHz to 0.1 puts a spot on a band's very edge on the band). With 7 days of spots in the
30 before (`own_days`), the model trained with it decides (`callev_gbdo_tables.h`, model-v21o; v21o3 since
2026-12-21), else the one without; its spots are then `learned-0.1o` (`learned-0.2o` since 2026-12-21;
`skim_callev_learned_tag`; extractors.js joins it to learned's line). The hypothesis rows carry ob … eeg as nine
more columns (`nan` without). The feedback — learned's own spot making its call known — is what the features
resist: a bust repeated on its band adds no band, and the digital modes are not learned's. Fixtures: `own/` (the
days before) and `spots-learned-own.ref` in both callev fixtures (`nn/fixture_ref.py --own`).

The C trees (`callev_gbdt_tables.h`, generated by `tools/pileup-sim/nn/export_c.py MODEL HYP OUT`) read each
row's text back (strtod → float → double, as numpy float32 into LightGBM) and sum the trees in LightGBM's
order: the same P to the last bit, the same spots as Python on 30 random real band-hours (6303 of 6303) and
the 2.5-h recording (305 of 305). A new model = `real_train.py` (`--root`, `--rbn`, `--sets`; its
model-<tag>.txt), `export_c.py MODEL HYP OUT PREFIX` (GBDT), new rows in `callev_test.c`'s `GBDT_ROWS` and new
`spots-learned.ref` in the fixtures (`nn/fixture_ref.py`: Python's spots must equal the replay's). Gate `callev`
checks them.

**On v2.1** (2026-12-15, Dan: "slouč main a přeuč na v2.1"): the learned preset now runs v2.1's rules inside
(balanced-0.1 + `V2_KNOBS`: a call cut in two joined, a portable call's piece held; reported as `learned-0.1`),
its rows dumped by `--preset v2` (variants.txt `v21`) and both models retrained as before (`real_train.py v21`,
the same roots and sets, `--min-reads 2`; the dictionary's with `--known-days 30 --known-days-eval 7`). Out of
fold, all open band-hours, RBN-confirmed calls / day+bust: v2.1's rules 44640 / 1.3 %, the model without the
dictionary at θ 0.97 45280 / 0.8 %, with it 45172 / 0.6 % (CQWW 39593 / 1.1 → 40013 / 0.8 and 39777 / 0.6 %;
datalog 1 3797 / 2.2 → 3967 / 1.5 and 4064 / 1.1 %). θ stays 0.97.

A fresh test, never trained on: hra3's [datalog] of 2026-12-11 15Z … 12-15 10Z (646 band-hours, off a contest;
`/mnt/sda/skimmer-sim/hra3-dl3`, the dictionary from RBN's archive of the 30 days before each row), every preset
on the same words, judged against RBN's telnet feed (real.py's classes):

| | calls | RBN-confirmed | day | bust | day+bust |
|---|---|---|---|---|---|
| balanced-0.1 | 9763 | 9436 | 188 | 86 | 2.8 % |
| v2.1 | 9556 | 9302 | 143 | 55 | 2.1 % |
| learned on v2g, with the dictionary | 10198 | 10054 | 119 | 4 | 1.2 % |
| learned on v2.1, without | 9863 | 9665 | 105 | 58 | 1.7 % |
| learned on v2.1, with the dictionary | 10314 | 10174 | 112 | 10 | 1.2 % |

Every day the same order (with the dictionary 0.8–1.7 %, v2.1 1.7–2.4 %); 10 m had no spots there.

**In Settings and on the extractors' page** (2026-12-15, Dan): `learned` is a choice of the extractor in use and
of both shadows (CW; RTTY refuses it — a CW model). Its spots are reported as `learned-0.1` (the model without a
dictionary, `callev_gbdt_tables.h` = model-v21p) and `learned-0.1o` (with its own, `callev_gbdo_tables.h` =
model-v21o); `/extractors.html` joins both — and the RBN dictionary's `learned-0.1k` of a few hours — on learned's
line. Since 2026-12-21 they are `learned-0.2` / `learned-0.2o` (model-v21p3 / model-v21o3, "Retrained on more air"
below), on the same line.

### Retrained on more air (`learned-0.2`, 2026-12-21, Dan)

Dan, 2026-12-21: "kdy bude vhodna chvile na preuceni … nebo je lepsi pockat az se zaplni cely disk metadaty?" —
not to wait: at 80 % the datalog stops or deletes its oldest sessions (`[datalog] when_full`), the training's own,
and each added week gives less. Both models retrained by the recipe above (`real_train.py v21`, `--min-reads 2`,
the same sets, 5 folds by band-hour, 400 trees of 31 leaves) on the 12-15 roots (CQWW 243 band-hours, hra3's first
two datalogs 341 + 123), the week that was the 12-15 test (hra3-dl3, 641), hra3's [datalog] of 2026-12-15 08:43Z …
12-18 (597) and the hra2 worker's (61) — 2068 band-hours with the held-out sets, 7.61 M rows (model-v21p2,
model-v21o2). The dictionary: the 12-15 one (11-19 … 12-15) completed by hra3's datalog spots (33 days); a row
reads the 30 days before its day, never that day.

A fresh test, never trained on ("s testem na 12-19 až 12-21"): 2026-12-19 00Z … 12-21 16Z, 520 band-hours — hra3's
weekend (284, a contest: the RBN carried 4× a weekday's spots), its Monday (101) and the worker's 160/30 m (135);
the C replay (`--preset learned`, `--own` the product's day files), judged against the RBN's telnet feed of the
same datalog (OK1HRA left out), a call once a band-hour, θ 0.97:

| | calls | RBN-confirmed | day | bust | day+bust |
|---|---|---|---|---|---|
| v2.1 | 15957 | 15666 | 216 | 38 | 1.59 % |
| learned-0.1 (model-v21p) | 16136 | 15924 | 165 | 26 | 1.18 % |
| retrained, without the dictionary | 16059 | 15866 | 155 | 19 | 1.08 % |
| learned-0.1o (model-v21o) | 16306 | 16073 | 186 | 27 | 1.31 % |
| retrained, with the dictionary | 16143 | 15950 | 156 | 18 | 1.08 % |

At the same error (θ swept 0.90–0.995 by 0.005, the confirmed calls interpolated), with the dictionary: 0.8 %
15490 → 15661, 1.0 % 15728 → 15875, 1.2 % 15943 → 16093; without: 15461 → 15531, 15738 → 15763, 15940 → 15962
(at 1.5 % 16228 → 16161). By part, with the dictionary at 1.0 %: the weekend 12000 → 12078, Monday 996 → 1074,
the worker 2661 → 2733 — the gain where the training had least: off a contest and 160/30 m. The model with the
dictionary is the one that decides on a station with a week of its own spots (every band of hra3 that week); the
one without only before that. θ stays 0.97.

**The models shipped** (Dan, same day: "proč jsi netrénoval na všech datech včetně dnešních?"): the test judged the
recipe, so the product takes it on everything — 2588 band-hours, 9.43 M rows, the test's included (model-v21p3,
model-v21o3 → `callev_gbdt_tables.h`, `callev_gbdo_tables.h`; spots `learned-0.2`, `learned-0.2o`). Out of fold,
θ 0.97, calls / confirmed / day+bust: the 2006 open band-hours of before, with the dictionary 63630 / 63019 / 541
(0.85 %) → 63588 / 62979 / 538 (0.85 %), without 63167 / 62482 / 599 (0.95 %) → 63124 / 62450 / 592 (0.94 %);
the test's 520, now out of fold (a little in its favour: other band-hours of the same days were in its training),
with 16143 / 15950 / 174 (1.08 %) → 16162 / 15990 / 155 (0.96 %), without 16059 / 15866 / 174 → 16040 / 15852 / 168
(1.05 %). Python = C on the test (every part, all six models) and on both fixtures (20 m 177 / 178 spots, 40 m
84 / 88). The models, the scripts and every result: hra3 `~/research/nn-r1221/`; the older models stay on hra2's
`/mnt/sda/skimmer-sim/` (`v21/plain`, `own/m30`).

## Reproduce

- `SKIM_DCW4_WTAP=words.wtap ionospotter-replay …` (with `SKIM_DCW4_SYNC=1`) writes a band-hour's words and their
  map (`words.wtap.map`); the dump is byte-identical run to run and with any replay speed.
- `ionospotter-callev-replay [--preset P] [--scp FILE] DIR` = what the live pipeline decides on those words
  (`SKIM_CALLEV_TRACE=1` prints the pipeline's own decisions: identical, 163 of 163 on a full IQ replay);
  `--proto-dedup` drops a word two slots took as the prototype did. Its `--preset` is v2 unless given, as the
  product's (balanced until 2026-12-23; `--rtty` balanced); `--own DIR` = learned's day files, `--patterns FILE` =
  the Gated rule's patt3ch.lst.
- `SKIM_EXTRACT=current|fast|balanced|strict|v2|gated|learned` overrides the config (replays, the bench;
  `ionospotter-replay` takes v2 without it since 2026-12-23, the text extractor before);
  `SKIM_EXTRACT_SHADOW=PRESET` and `SKIM_EXTRACT_SHADOW2` run the shadows beside it (`none` = off);
  `SKIM_EXTRACT_RTTY`, `SKIM_EXTRACT_RTTY_SHADOW` the same for DeepRTTY.
- What pins what: the golden gate, `engine-threads` and `tools/phase-calls-bench.sh` run v4 on the text path
  (`SKIM_EXTRACT=current`; the bench's `EXTRACT=` picks another), so a change of a preset never moves them; the
  `callev` gate pins the presets themselves; `own-calls` the own dictionary's day files bit for bit against
  `nn/own.py`.
- Gate `callev`: synthetic scenes, and with `/var/tmp/skimmer-iq/callev/<hour>/` real band-hours byte for byte
  (CQWW 20 m 2026-11-28 19Z; 40 m off a contest 2026-12-03 18:23Z, 2.5 h): the balanced preset's spots as
  recorded, learned's as Python's (`spots-learned.ref`, `spots-learned-own.ref` with `own/`).
- `ionospotter-callev-replay --p` adds each spot's `p`, `pcal`, `reads`; `SKIM_CALLEV_GROUPS=1` prints every
  group update, `tools/callev-cal.py RBN.zip BAND SPOTS.p GRP.txt` judges both against RBN ("How sure").
- `SKIM_CALLEV_WHY=1` (stderr): every turn (`turn <t> <Hz> v<voice> <kinds> | <tokens>`) and every call heard
  but not spotted with its rule (`why <t> <call> own|busy|dom|once|unknown|best-nodict|near|runner|glued …`;
  `unknown <reads> <P×100>`); `qtau <turns> <named×1000 + P×100>` = let out on a quiet band's lower proof.
- The off-contest recording and its scripts: `/mnt/sda/skimmer-noncontest-20261203` (IQ),
  `/var/tmp/extract/nc` on hra2 (`run.sh` replay + extractors, `score_nc.py` against RBN, `proxy.py`),
  `qv.sh NAME --knob …` (both bands, with WHY), `bad.py NAME` (its held and busts);
  `/var/tmp/extract/evalknobs.sh NAME --knob …` (or `BIN=… PRESET=… evalbin.sh NAME`) + `scorefull.py
  full/NAME` for CQWW.
- RTTY: `SKIM_DRTTY_WTAP=words.wtap` (replays: `SKIM_DRTTY_SYNC=1` is set) dumps DeepRTTY's words;
  `ionospotter-callev-replay --rtty` (or any dump of `"nc":33` words) runs the extractor on them, `--knob
  NAME=V` sets any of its knobs (`pcal0`…`pcal5` the calibration). The JARTS dumps, RBN's raw archive of
  2026-10-17/18 and the scripts (dumps, referee, scoring, the synthetic CER sweep) are in
  `/var/tmp/skimmer-iq/f8c` (`tools/`) and `/var/tmp/skimmer-iq/rbn` on hra2.
- The prototype (Python: `ev.py`, `l2.py`, `words.py`), the bench, the calibration and the full-contest scripts
  lived in `/var/tmp/extract` on hra2 (2026-11-30 … 12-01); the C port matched the prototype on 13 863 of 13 863
  spots of the 18 bench band-hours.
