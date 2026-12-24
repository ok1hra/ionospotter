# The Gated Rule (WX7V/WF8Z) as an extractor

The extractor `gated` (`[decode] extractor=gated`, or a shadow:
`extractor_shadow=gated`, `extractor_shadow2=gated`) is **the Gated Rule** —
**Chris White WX7V**'s, with later additions by **Fred Krause WF8Z** (both work
on SparkGap; Fred's word, 2026-12-13) — the spot rule of their skimmer
[SparkGap](https://github.com/hotairfred/SparkGap) (`spot_rule2.py`, its
`docs/SPOT_RULES.md`; GPL-3.0) — ported to C in `src/engine/gated.c` and run
on CW v4's words beside the evidence extractor. Added 2026-12-13 at Dan's
request, after Fred's mail "DeepCW in SparkGap: results, and data for your
extractor", which compared our extractors with his rule on four recordings
(CQ WW 15 m and 20 m, CWT 20 m, ARRL 160; build 39172b5, CW v4.1):

| Extractor | Real calls | Unconfirmed |
|---|---|---|
| balanced | 906 | 37 (1.20 %) |
| v2 | 909 | 42 (1.35 %) |
| Gated Rule | 842 | 14 (0.52 %) |

— fewer wrong spots, fewer real ones, and 29–53 s later; of the errors he
looked at, callers spotted as runners were the largest group.

## Credits and the name

Chris White WX7V (the rule's author), Fred Krause WF8Z (his additions) and
SparkGap are credited wherever the rule is: the page's About, README's
Credits, `extractors.html`, the manual, the sources (`gated.c`, `gated.h`,
`patt3ch.h`). Its name is "Gated rule (WX7V/WF8Z)" everywhere (Fred's mail,
2026-12-13) — never without the two calls; the config's key is `gated`, its
spots' tag `gated`.

## What it does

The preset `SKIM_CALLEV_GATED` makes callev.c hand its words to gated.c
(`skim_callev_new`), so the pipeline feeds it, ticks it and takes its spots
as any other preset's. CW only: the RTTY keys refuse it (below).

A slot's words (one pipeline channel = SparkGap's "bin") are put together in
30-s windows by their arrival, as Fred's converter
(`tools/eval/ionospotter_to_raw.py`) did; all slots' windows close together:
one pass, then `end_pass`. Each window's text goes through the rule's gates
in its order — S (a 256-character buffer a bin), 1 shape, 2 banned, 3 reads
(by RBN's `patt3ch.lst`: a "+" pattern 2 reads, an unflagged one 3, none 5),
4 Morse neighbours, busted and clipped copies, a fuzzy rival, 5–8 keyword
ties (who sends before DE, TU call TEST, not an exchange, level ties, QSO
sign-offs), 9 the strongest copy, 10 a re-spot (615 s, 1 kHz), 12 beacons,
13 the frequency's owner. The C keeps the Python's constants and its
function names in comments, so a change upstream can be followed.

What goes beyond Fred's converter: each word carries its own level (its
`lvl − flo` less 8 dB — our level over the floor reads 7–9 dB over CW
Skimmer's SNR on the same stations), so gate 7's level ties work as on
SparkGap's own decoder. The node's options are SparkGap's defaults:
validation normal, no known-call list, no SCP filter, no Bad Calls or
Notched files, no RBN beacon list, no clip strengths.

**patt3ch.lst** is the RBN's (CW Skimmer's pattern list, kept for RBN) and is
not shipped: where an extractor runs the Gated Rule, IonoSpotter fetches
`https://data.reversebeacon.net/downloads/patt3ch/patt3ch.lst` into its
state dir and again when it is a week old (`src/headless/patt3ch.c`; a
download that does not look like the list leaves the old one; a hub's
helper also gets the hub's, `SKFL`; `SKIM_PATT3CH_URL` = the gates'
stand-in). Without it the rule takes MASTER.SCP's calls as the "+" shapes
and any other as unflagged.

## Checked against the original

`tools/gated-diff.py SPARKGAP_DIR SCP DUMP [PATT3CH]` feeds the windows the
port judged (`SKIM_GATED_DUMP=FILE` on a replay,
`ionospotter-callev-replay --preset gated [--patterns patt3ch.lst]`) to
SparkGap's own `GateSpotRule` and compares the spots. 2026-12-13: CQ WW 20 m
(the callev gate's band-hour) 137 = 137, 40 m off a contest 72 = 72 (76 = 76
with patt3ch.lst) — the same calls, frequencies and passes. The gate `gated`
keeps it so: 40 passes of that 20 m hour (`tests/gated/`, made by
`tools/gated-fixture.py`) against the Python's spots.

## Comparing it live

With a shadow extractor on, every extractor's spots are judged against the
RBN's telnet feed, hour by hour (`src/headless/extcmp.c`; the referee of
"Extractor v2 beside balanced, live": an episode = a call on a band by an
extractor with spots under 20 min apart; confirmed = the RBN had the call
within 1 kHz and 30 min; bust = a call 1–2 edits away within 1 kHz and
15 min; held = another call within 0.3 kHz and 3 min from 2 skimmers;
recall = of the stations any extractor confirmed). A hub's helper runs no
comparison: its extractors' spots and roles go up to the hub's (`XSPOT`,
`XROLES`). The page `extractors.html` (Statistics → over "Spots per hour, by
band") draws recall, held and bust in time, totals and bands; CW / RTTY
while the RTTY shadow runs too. The rows are kept 90 days in
`<state>/ionospotter/extcmp.tsv`.

The wiring: every extractor's spot, the one in use and each shadow's, comes
from the pipeline's `skim_pipeline_set_xspot_cb`. The comparison logs in to
telnet.reversebeacon.net:7000 under `[feed] call` (no call, no comparison;
`SKIM_EXTCMP_RBN=host:port` the gates' stand-in) and leaves out the
station's own spotter (the call up to its '-': the RBN Aggregator spots
under it). A spot is judged 30 min after it (`JUDGE_S`) and only where the
link was up from 10 min before it (`LINK_PRE_S`). `GET
/api/extcmp?mode=&hours=&end=` follows status.json's rules (a visitor from
outside signs in and takes a seat); status.json `extcmp` = `{modes: [...]}`
while any mode is compared (null else) — the page's link over Statistics'
chart shows only then.

**An extractor across its versions** (2026-12-15, Dan: the extractor in use
switched to v2 with strict and gated as shadows "is still the same
extractors compared, only in another order"): the rows carry the preset's
tag (`skim_callev_preset_tag`: strict → strict-0.1, v2 → v2.1 since
2026-12-14) and the server keeps the tags apart; the page draws one line an
extractor across its versions (`byFamily` in `web/extractors.js`, the name
without its version: `-0.1`, `.1`, learned's `-0.2o`), its colour its own
whatever its role (a role swapped keeps it), a dashed mark at the hour its
version changed, the versions in Who is who, the totals and the hour's tip.
The upgrade's hour holds both versions: their episodes add, the stations
confirmed are the band-hour's (the same for both) — counted once in the
charts and totals, twice in the table by band (one hour of the range; since
2026-12-17 once there too: the table reads `same`, below). The role never
mattered: the rows are by name, and every extractor is judged alike (the
station's own RBN spots are left out, a shadow sends none).

**Equal conditions** (2026-12-17, Dan: "statistika má počítat jen
rovnocenné podmínky, tedy od poslední změny nastavení extraktorů a jejich
shadow — teď například ukazují 0 % chyb extraktory, co se nepoužívají"):
the page's totals summed every row of the range, so an extractor of other
settings (strict before v2 took over, its few last hours) stood beside the
ones of now with numbers from other air — 0 % on a band where it had five
hours. Now `/api/extcmp` gives `same`: the extractors that ran together at
the range's end and the hour from which they did (`same_since` in
extcmp.c). The settings are logged — `<state>/ionospotter/extcmp-roles.tsv`,
a line where a mode's set of extractors changed (by family: a new version of
one is the same extractor, a role swapped the same set), written at the
minute's tick so the bands' pipelines starting one by one give one line; a
change counts from the next whole hour (the hour it fell in ran both sets).
Before the log's first line (or with that line only, which says "since then
at least") the hourly rows tell it: back from the range's end while each
role's rows are of the same extractor; one of another ends it, so does a
role first seen after 3 hours with rows but none of it (a shadow added, its
first hour not whole). `same` sums each band-hour once: every extractor of
the set gets the band-hour's stations (basis) whether it had a row there or
not — before, a band-hour where one spotted nothing was missing from its
recall (hra3 12-15 22Z…12-17, 41 hours: v2 and learned 27 of 3384 stations,
gated 6, all three recall ~0.5 point too high) — `tot`, `bands` by family,
`basis` by the range's hours for the page's lines. The charts keep the
range: the hours before (to the end of the bucket that holds the change)
under a veil, a line where the totals start, no line drawn across it. Gate
`extcmp`: the basis filled, a change (and a swap that is none) read back,
the rows' two endings.

**Across a restart** (2026-12-14, Dan): an hour is judged 1 h 50 min after
it begins (the hour, 20 min for its last episodes, 30 min for their RBN), and
until then everything is in memory — before this, every restart in that
window (an update, a save of the settings) lost the hour for good: five of
hra3's 143 hours from 12-08 to 12-14. Now the comparison writes what it holds
— the spots waiting, the episodes not done with, the RBN's last hour, the
hour to close next, the link's start — to
`<state>/ionospotter/extcmp-state.tsv` at every end and every 5 min (a
crash), and a start within 10 min takes it back;
the RBN link counts as unbroken when it is back within 2 min of the save (the
seconds between have no RBN lines — a spot only they would have confirmed is
unconfirmed). Older than 10 min = a first start (the hours between were not
watched). Gate `extcmp`.

Since 2026-12-13 (Dan) the shadows run by default — the extractor in use
strict, shadow 1 v2, shadow 2 gated; since 2026-12-23 v2 in use, shadow 1
strict (v2 beside a strict one in use), shadow 2 gated — so every station
compares them from its first start. The page's range has Statistics' time bar under it (the whole
history, the window dragged; `GET /api/extcmp?…&end=T`).

## After the fact, from the datalog

`tools/extcmp-retro.sh BUILDDIR OUTDIR SCP PATT3CH X CALL SESSION…` makes the
same rows from [datalog] sessions (the words and `rbn=` on):
`ionospotter-extcmp-retro spots` feeds a session's `words-cw.wtap` to one
extractor of each preset a band, in the order and the blocks its live
extractor ate them (the band's `words-<band>.map`; the ids are a band's own,
the band is the map holding the id nearest the word's `fhz`), ticked on the
blocks' wall clock, the session's own [filter] applied (`--config`, from
meta.jsonl) — on 20261212-081926Z balanced and v2 gave the spots the live
callev trace holds (151 of 153, 156 of 158; the rest seconds apart at a
session's end or an idle tick). `… judge` puts every session's spots and its
RBN telnet log (`rbn-*.txt`) through one extcmp in replay
(`skim_hd_extcmp_new_replay`: no link of its own, the hours from the first
event, the link up from the first spot line after a connect, down after
5 min silent or at a session's end) and writes `extcmp.tsv`. Put into
`<state>/ionospotter/` only while no IonoSpotter with a shadow runs: a
running one rewrites the file from what it holds. hra3's datalog holds
words and RBN from 2026-12-08 19:25Z; before that it lived in the service's
PrivateTmp and is gone.

Not done: RTTY (nothing in the rule refuses RTTY's words, but it was written
for CW: `rtty_extractor` and `rtty_extractor_shadow` refuse gated, the RTTY
extractors stay fast/balanced/strict), SparkGap's other node options.
