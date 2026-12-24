# Extractor v2 — how it was made

*December 2026 · IonoSpotter's CW v4 · the [manual](MANUAL.md#extractors) compares the extractors;
every number and every rejected try is in [EXTRACTOR.md](EXTRACTOR.md).*

CW v4 decodes the words. The **extractor** decides which call in those words is a station worth
spotting: the one that owns its frequency (it calls CQ, TEST, sends TU), read well enough to be sure
of it. **Extractor v2** is a new preset of IonoSpotter's evidence extractor (`[decode] extractor =
v2`, Settings → Decoders → *CW v4 extractor*; the default since 2026-12-23). Compared with *balanced*
(the default when v2 came; strict from 2026-12-13), it spots fewer callers of a pileup as if they were the runner and fewer
wrong calls, on contest air and off a contest alike, and it finds as many stations. It waits longer
for its proof, so its spots come later. Since 2026-12-14 its spots carry the tag `v2.1` (a call cut in
two joined, a portable call's piece held: [EXTRACTOR.md](EXTRACTOR.md), "A call cut in two").

## Credits

| | |
|---|---|
| **The idea** | **Rudy N2WQ** — two proposals that started it: *CW/RTTY Skimmer from First Principles: A Proposal* (2026-12-04) and *Getting callsigns and roles right: from skimmer to cluster* (2026-12-09). An open set of hypotheses instead of the dictionary as a gate, a capped prior, the role of a station as a probability, copies weighted by how clean they are, the QSY of a runner, the Morse distance between calls, and above all: measure on a truth that is known, not on another skimmer's spots. |
| **The method** | **Vojtěch Bubník OK1IAK** — the synthetic truth: stations whose every keyed character and role is known, sent through an ionospheric simulator ([pathsim](https://github.com/bubnikv/pathsim), his C++ port of AE4JY's PathSim) and through CW v4 itself, so that the extractor's every spot can be judged right or wrong. Without it no change below could have been measured: the RBN, the usual referee, is mostly CW Skimmer agreeing with itself, and the extractor's wrong calls were already fewer than the RBN can see. |
| **The direction and the air** | **Dan OK1HRA** — started extractor v2 and set its goals (more stations off a contest; fewer callers spotted as runners and fewer wrong calls than balanced, both under 1 %); recorded CQ World Wide CW 2026 and the off-contest evenings at OK1HRA that every change had to pass; chose what was kept; wrote the first evidence extractor it builds on. |
| **Built on** | e04's DeepCW network (CW v4's words, [deepcw-engine](https://github.com/e04/deepcw-engine)); the stations of the synthetic scenes behave as Morse Runner's do (VE3NEA's Morse Runner and its Community Edition by W7SST — their behaviour, not their code); MASTER.SCP. The code was written with the help of Claude Code. |

A rule: wherever v2 is described — this file, the manual's "Extractors",
README's Credits, the page's About, the source (callev.c `V2_KNOBS`) — Rudy
N2WQ, Vojta OK1IAK and Dan are credited together.

## Why a new truth first

The evidence extractor of December 2026 already spotted 0.3 % wrong calls on CQ WW (CW Skimmer
Server 3.0 %) — under what the RBN can tell apart, and the RBN was the only referee. So a change could
not be judged by the RBN alone. Vojta's method gave a referee that knows the answer:

1. **Scenes** (`tools/pileup-sim/scene.py`): ten minutes of a band — contest runs with pileups and
   tail-enders, CWT runners, ragchews ("X DE Y"), a DX nobody hears with only its callers, stations
   that move (QSY), fading and flutter — each station with its own speed, weight, hand and level, its
   every character and role written down.
2. **Air**: each station through pathsim on its own (its own fading), the mix at a chosen SNR into IQ
   as a recording of IonoSpotter's own.
3. **CW v4** decodes it as live; the extractor's decisions are scored against what was sent: right,
   a caller spotted as the runner (**held**), a wrong call (**bust**), a runner missed (**recall**).
4. **Real air stays the gate**: the whole CQ WW CW 2026 (254 pieces, 159.6 band-hours) and an
   off-contest 80/40 m evening, both against the RBN and CW Skimmer Server recorded beside them. A
   change that helped the scenes and hurt the air was dropped.
5. **Locked tests**: a set of scenes never looked at, generated once, its pass marks committed before
   it ran, run once for each candidate.

Every change was a knob that is off by default, so balanced stayed byte for byte what it was, and was
measured on its own before it was kept.

## What v2 does differently

In plain words, each with what it did on the measurements:

- **Who owns the frequency is a probability.** A logistic model over what the extractor already counts
  (markers in the turn, a TU before, the caller's answers, the pileup, how the turns follow) holds a
  call whose voice behaves like a caller's, instead of fixed rules alone. Fitted on the synthetic
  labels.
- **The runner's over.** A call sent right after the runner's CQ/TU in the same over counts as the
  runner's own; more words count as markers.
- **A runner that moves** (QSY up to 500 Hz within 3 min) keeps what it had proved on its old
  frequency. The QSY scenes: moves found 60 → 69 of 96, their latency 95 → 40 s.
- **The Morse distance.** A call MASTER.SCP does not know, read fewer than three times, one Morse step
  (a lost, added or turned element) from a known call heard on the band in the last 15 min, is held.
- **Glued words.** A call read together with the next word is not a new call: "<call>TEST",
  "<call>K" ("YT3T K" read as YT3TK), a call read into itself ("KA3KA3E"), the event's word
  ("EW8K CWT" read as EW8CWT; also when CW's C ran into the call's last letter: DF3XRWT for DF3XP).
- **Pieces.** A call inside a longer one read on the same frequency is its piece — but "<call>K" is the
  call and its K — and a piece MASTER.SCP does not know of a call it knows, read there in the last
  15 min, is held (W3I of W3IK, B0DX of HB0DX).

Measured and **not** kept: dedup of copies by time, an open set with a capped prior, a temperature by
the number of copies, the calibrated P(call) as a gate, a copy's weight by how clean it is, and a
quiet band's easier non-SCP calls (it spotted A7KW for YU7KW off a contest). Each with its numbers:
[EXTRACTOR.md](EXTRACTOR.md).

## What it gives

**Real air** (the RBN the referee; W = CW Skimmer Server recorded beside it):

| | CQ WW CW 2026 recall | held | bust | off a contest recall | held | bust |
|---|---|---|---|---|---|---|
| balanced | 87.4 | 1.6 % | 0.3 % | 79.9 | 5.1 % | 1.3 % |
| **v2** | **87.4** | **1.3 %** | **0.2 %** | **79.4** | **2.0 %** | **0.7 %** |
| CW Skimmer Server | 80.5–81.1 | 1.1 % | 3.0 % | 74.1–75.9 | 0 | 1.5 % |

**The locked tests** (synthetic scenes never seen before, the pass marks committed first — every result
is reported, the failed ones too):

| | candidate | its held | its bust | balanced held / bust | recall vs balanced | verdict |
|---|---|---|---|---|---|---|
| 1st (33 scenes) | v2i | 1.6 % | 1.6 % | 3.4 / 2.8 % | +6.1 | failed: the 2 % bound could not be met at that size |
| 2nd (110 scenes) | v2j | 0.9 % | 1.5 % | 1.2 / 5.4 % | +4.8 | failed: bust over 1 % |
| 3rd | v2k | — | — | — | — | void: the simulator refused some seeds |
| 4th (110 scenes) | **v2k = v2** | **1.06 %** | **0.7 %** | 2.8 / 3.2 % | +2.6 | held over 1 % by one unit (6 of 568); every other mark passed |

Each round's errors pointed to the next rule (a call glued to "CWT", a piece of a known call); a set
whose errors were looked at was never used to judge again. v2 is the 4th test's candidate, accepted by
Dan on 2026-12-11 with its one missed mark written down.

**Later.** v2 waits longer for its proof: on the 4th locked test the median time from a runner's
first CQ to its spot was 78 s, against 64.5 s for balanced. Its time against CW Skimmer's on real air has
not been measured yet. Dan's word: the latency is not critical.

## Trying it beside the one you use

Settings → Decoders → **Shadow extractor 1** (and **2** beside it since 2026-12-13; by default strict
— v2 where strict is the one in use — and the Gated rule; v2 and the Gated rule from 2026-12-13 to
12-23): a second extractor on the same CW v4 words. It sends nothing; what it would have
spotted is kept for comparison:

- the analysis database (`analysis.db`, `[db] analysis`): every spot of the extractor in use carries
  `shadow` = 1 if the shadow had already spotted the same call on that band in the 15 minutes before,
  0 if not (shadow 2's in `shadow2`; NULL = none ran); every spot of a shadow is an event of kind
  `shadow` (call, frequency, SNR, `slot` 1 or 2, `seen` = whether the extractor in use had spotted it
  in the 15 minutes before). v2 waits longer than balanced, so with balanced in use most shared calls
  are a 0 on the balanced spot and a `seen` on the shadow's;
- the datalog's extractor trace (`[datalog]`): the shadow's lines beside the extractor's,
  `"ev":"shadow"`;
- the status (`status.json`, each CW band): both extractors' spots and how many of each the other had
  within 15 minutes, before or after (`shadow`, `shadow2`);
- the comparison page (`extractors.html`, linked from Statistics over "Spots per hour, by band"):
  every extractor's spots judged against the RBN hour by hour —
  [EXTRACTOR-GATED.md](EXTRACTOR-GATED.md), "Comparing it live".

The keys (`config.c`): `[decode] extractor_shadow` (`SKIM_EXTRACT_SHADOW`) blank = strict, or v2 while
strict is the one in use; `extractor_shadow2` (`SKIM_EXTRACT_SHADOW2`) blank = gated; `none` = none; a
shadow naming the extractor in use, or shadow 2 naming shadow 1's, runs nothing. A shadow (`ev2[2]` in
pipeline.c) gets copies of the same words, the operator's `[filter]` applies, a caller is never its spot,
and nothing of it is ever sent. Its records, field by field:

- the trace line `{"ev":"shadow","x":<its tag>,"slot":1|2,…,"main":true|false}` — `main`: the extractor
  in use had spotted the call on the band in the 15 min before;
- status.json, each band: `extractor` (the tag in use) and `shadow` / `shadow2` = `{x, spots, also_main,
  main_spots, main_also}` — each side's spots and how many of them the other had within 15 min, before or
  after.

With v2 as shadow 1 (beside strict in use), after a few days (`sqlite3 spots.db`, then `ATTACH 'analysis.db' AS
a;` — both in the state dir's `ionospotter/db/`):

```sql
-- the extractor in use: calls the shadow did not spot within 15 min, before or after
SELECT c.call, s.t FROM spots s JOIN a.spot_ctx x ON x.spot_id = s.id JOIN calls c ON c.id = s.call_id
 WHERE x.shadow = 0 AND NOT EXISTS (SELECT 1 FROM a.events e WHERE e.kind = 'shadow'
   AND json_extract(e.json, '$.call') = c.call AND e.t / 1000 BETWEEN s.t AND s.t + 900);
-- the shadow: calls the extractor in use had not spotted (and did not spot after: the first query's twin)
SELECT t, band, json FROM a.events WHERE kind = 'shadow' AND json_extract(json, '$.seen') = 0;
```

## Limits

- CW v4 only. DeepRTTY keeps its own presets (`rtty_extractor`); v2 was not measured on RTTY.
- Who owns the frequency was learnt from synthetic scenes; a refit on weeks of real air (the analysis
  database with a shadow running) is the next step.
- Synthetic is not the air: a scene's v4 copies were checked against real CQ WW at each SNR, but the
  real benches decided.

To reproduce: `tools/pileup-sim/` (scenes, the run, the scores), `tools/callev-bench/` (the real
recordings), `ionospotter-callev-replay --preset v2 DIR` on any word dump.
