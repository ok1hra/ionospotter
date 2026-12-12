# The evidence extractor (CW v4, DeepRTTY)

`src/engine/callev.c` decides a CW v4 band's spots from v4's words — each with when it was keyed, its own
frequency and level and the network's log-posterior rows under it — instead of from the text the decoder
prints. `[decode] extractor = fast | balanced | strict` (default `balanced`). `current`, the text extractor
(`callsign.c`) of before, left the choices on 2026-12-04 (Dan; "Off a contest" below: it spots callers and busts):
a config that still names it gets `balanced`, `SKIM_EXTRACT=current` keeps it for the benches. v2, v3 and DeepCW
v1 always use the text extractor.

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

1. **Tracks and voices.** A band's words gather into tracks (±60 Hz). In a track a word joins the voice nearest
   in offset (2.5 Hz scale) and level (8 dB scale), or starts one; a word whose characters change voice (8 Hz,
   or 15 dB over ≥ 3 characters) is cut there. A voice's run of words is a turn; a turn ends on another voice or
   1.5 s of silence.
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

## How sure (p, pcal; 2026-12-09)

Dan asked whether a decoder knows, as a number 0–100 %, how sure it is that a call is right. Here it does,
twice: **p**, the call's share of its voice group's posterior (the candidates' summed free-ends CTC over every
reading, against "each read its own string"), and **pcal**, the logistic of "How it decides" step 2 (MASTER.SCP,
the margin over the runner-up, ln reads) fitted against RBN on the CQWW dev band-hours. Every spot carries both
since 2026-12-09 (`SkimCallevSpot` p, pcal, reads — of the spotted call itself, with its own margin where it is
not its group's best; NAN where no group holds it): the pipeline's trace (`SKIM_CALLEV_TRACE`, [datalog]'s
callev file), analysis.db's `spot_ctx` (`p_call`, `pcal`, `reads`), `ionospotter-callev-replay --p`.
`SKIM_CALLEV_GROUPS=1` prints every group update (`grp <t1> <Hz> <id> <token> <best> <p> <pcal> <reads>
<margin> <scp>`) — the bench's input. Nothing it decides changed (gate `callev` and golden byte for byte).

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

## Extractor v2 on synthetic truth (2026-12-10, in progress)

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
`prior_nonscp` (existing), `prior_nonscp_q` (a quiet band's), `part_track` (a call inside a longer one read on its track), `glue_rules`, `torn_tail`, `scp_pmin`, `scp_rival`, `cal_lr`/`cw0…cw9`/`cal_gate`/`cal_veto` (P(call)), `qsy_s`/`qsy_df`/`qsy_mode` (the QSY handoff), `morse_scp`/`morse_n`/`morse_near` (Morse distance).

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

## The learned decision layer (preset `learned`, 2026-12-11, Dan)

Dan: "the output may come later, but it should catch the most at an error under 1 %". The rules' tree
(own/busy/dom/once/unknown/near/runner/part/torn/glue/veto) is replaced by a GBDT; everything before the
decision stays algorithmic (tracks, voices, turns, candidate groups, CTC scores).
- **Rows**: at every decision (a call read in a closing turn) `hyp_row` writes one line for the read call and
  one for its group's best — 67 numbers the rules look at and more (`SKIM_CALLEV_HYP=FILE` dumps them; the
  columns are `HYP_COLS`). The spot-state columns (`kspot_age`, `cspot_age`, `ot_spot`, `csuper`) are not
  features: in the product they would be the model's own spots, in training the rules'.
- **Decision** (`nn_decide`, `g0.py decide`): the better of the two rows (the read call's unless the best's P is
  strictly higher) is spotted at P ≥ θ (0.97), once a call within 150 Hz and `respot` s. The v2g rules run
  inside as before — their state is what the model was trained on — but their spots never leave
  (`spot_out` keeps its bookkeeping, no callback). RTTY takes balanced (a CW model).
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

**In the product** (path (b)): `src/headless/rbn_calls.c` reads the RBN's telnet feed under `[feed] call` while
IonoSpotter runs (with `extractor = learned` and `[decode] rbn_calls`, default on) and counts each call's CW spots a
UTC day, its own skimmer's spots left out, into `<state>/rbn-calls/YYYYMMDD.tsv` ("# seconds" listened, then
"CALL<TAB>N"; today's every 10 minutes, 31 days kept). The telnet feed is the archive: 2026-12-11 15:02–24:00Z,
187084 telnet spots vs 186202 in the day's zip; of 4533 calls, 43 differ by more than 0.5 in log1p, the mean difference 0.004. `src/engine/known_calls.c`
computes kn … kedge from those files as `known.py` does (a scan of the window's calls behind a character-set filter,
~1.3 ms a new candidate, memoised for the day; gate `known-calls`: 17717 real candidates identical, 2952 kept as its
fixture). The hypothesis rows carry them as four more columns (`nan` without a dictionary); with 7 days or more
listened in the 30 before, the model trained with them decides (`callev_gbdk_tables.h`, model-both2k), else the one
without (`callev_gbdt_tables.h`, model-both2: CQWW + both datalogs, `--min-reads 2`); θ 0.97 for both.
A young collector: the 30-day model asked with only 7 days of history (`real_train.py --known-days-eval 7`, out of
fold) still beats the model without — CQWW at 0.5 % 39465 (30 days 39598, without 39224), datalog 1 at 1.3 % 4053
(4249, 3828); at θ 0.97 day+bust 0.7 % on all open sets (30 days 0.7, without 0.9), busts 10 (8, 30). A model trained
on 7 days (both2k7) does a little better at 7 days (39510, 4187) than the 30-day one asked with 7; one model (30 days)
switched on at 7 days gives up that little for the first three weeks only.

The C trees (`callev_gbdt_tables.h`, generated by `tools/pileup-sim/nn/export_c.py MODEL HYP OUT`) read each
row's text back (strtod → float → double, as numpy float32 into LightGBM) and sum the trees in LightGBM's
order: the same P to the last bit, the same spots as Python on 30 random real band-hours (6303 of 6303) and
the 2.5-h recording (305 of 305). A new model = `real_train.py` (`--root`, `--rbn`, `--sets`; its
model-<tag>.txt), `export_c.py MODEL HYP OUT PREFIX` (GBDT without the dictionary, GBDK with it), new rows in
`callev_test.c`'s `GBDT_ROWS` (both models' P) and new `spots-learned.ref` / `spots-learned-known.ref` in the fixtures
(`nn/fixture_ref.py`: Python's spots must equal the replay's; with the fixture's `known/`, its 30 days of RBN calls,
for the second). Gate `callev` checks them all.

## Reproduce

- `SKIM_DCW4_WTAP=words.wtap ionospotter-replay …` (with `SKIM_DCW4_SYNC=1`) writes a band-hour's words and their
  map (`words.wtap.map`); the dump is byte-identical run to run and with any replay speed.
- `ionospotter-callev-replay [--preset P] [--scp FILE] DIR` = what the live pipeline decides on those words
  (`SKIM_CALLEV_TRACE=1` prints the pipeline's own decisions: identical, 163 of 163 on a full IQ replay);
  `--proto-dedup` drops a word two slots took as the prototype did.
- `SKIM_EXTRACT=current|fast|balanced|strict` overrides the config (replays, the bench).
- Gate `callev`: synthetic scenes, and with `/var/tmp/skimmer-iq/callev/<hour>/` real band-hours byte for byte
  (CQWW 20 m 2026-11-28 19Z; 40 m off a contest 2026-12-03 18:23Z, 2.5 h).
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
