# The spot database (`[db]`)

Every spot IonoSpotter shows — CW and RTTY from its pipelines, "not CQ"
stations, FT8/FT4, JS8, JTTY, OHF, WSPR, its workers' and peers' — kept for
good in SQLite, to search, to count and to analyse the decoders by. Dan,
2026-12-05: "dlouhodobě ukládat (ideálně komprimovaně) přijaté spoty včetně
dat o SNR a fázování pro možnost vyhledávání, statistiky a případně analýzy
fungování dekodérů" — and "ideálně vše využitelné, včetně toho, jak se v
čase měnilo nastavení a setup antén", split so that everyday use stays fast.

The whole plan (phases 1–5) lives in
`~/.claude/plans/navrhni-implementaci-databaze-*.md`; this file keeps what
is built and binding.

## Why SQLite

- A Debian package (`libsqlite3-0`), the system's like GLib, libsoup and
  OpenSSL — its security fixes come with apt; `packaging/install.sh`
  installs it, `AppRun` names it when missing. No server to run.
- One file, readable at any time by `sqlite3` or Python while the service
  writes (WAL).
- Rejected: PostgreSQL + TimescaleDB (a server to install and keep —
  too much for a spotter at home), DuckDB (not a Debian package).

## Files

`<state>/ionospotter/db/` (or `[db] dir`), 0700, the files 0600:

- **`spots.db`** — the everyday part: search, counts, the page.
- **`analysis.db`** — the decoder's context of each spot, the config as it
  was at any time, what changed while it ran (phasing, pauses, the receiver
  offline), phasing's state once a minute. Kept `keep_analysis_days` (365);
  the configs and sessions for good.

## spots.db

```
spots(id INTEGER PRIMARY KEY, t unix s, call_id, freq Hz, band_id, mode_id,
      snr 0.1 dB | NULL, speed 0.1 WPM/Bd | NULL, src_id (0 = this spotter),
      flags (1 not CQ, 2 phased, 4 held, 8 measured, 16 a digital DE spot),
      phase_db, phase_a_db, ab_db 0.1 dB | NULL, share_a ‰ | NULL, msg | NULL)
calls(id, call UNIQUE, cont)           dict(id, kind 1 band | 2 mode | 3 source, name)
hourly(hour = t/3600, band_id, mode_id, n_spots, snr_sum, snr_n, phase_sum, phase_n)
meta(k, v)  — version, n_spots, n_calls, oldest_t, updated_t (each write), cont_sig
indexes: spots(t), spots(call_id, t), spots(band_id, mode_id, t)
```

`calls.cont` (2026-12-15, Dan: the search's continent filter) is the
call's continent as the page's `web/cont.js` has it — "EU", "AS", "AF",
"NA", "SA", "OC", "" unknown — from `skim_hd_dxcc_cont` (dxcc.c: the map's
DXCC + cont.js's LIST read from the web resource; equal to `Cont.of` on
39 315 calls of every prefix). The sandboxed helper cannot work it out
(no web resource, no GLib), so ionospotter keeps it with the call: a new
call gets it as it is made (the writer and `--db-import`), an older file
gets the column (ALTER TABLE) and its calls filled by the writer at its
start; `meta.cont_sig` (`skim_hd_dxcc_sig`: a SHA-256 of map50.js, the
aliases, dxcc_more.js and cont.js) names the data it stands on — a new map or cont.js
= every call's continent again at the next start (218 calls in
< 0.1 s). dxcc.c's own logic is in that signature too (`LOCATE_REV`): a
change of how it finds a call's DXCC gets a new one (`docs/SPOTS.md` "A
call's DXCC").

- Small integers — and still, measured (2026-12-05, 60 000 spots in time
  order, `dbstat`): the table 36 B a spot, its three indexes 49 B
  (spots_bm 18, spots_call 17, spots_t 14), hourly 6 B — **~92 B a spot**,
  where the gzip archive takes 13 B and its text line 54 B. Rows do not
  compress in stock SQLite: hence the packed days (below) — Statistics →
  The spot database shows the numbers live.
- `hourly` stays when `keep_days` lets old spots go: the long statistics
  never need the rows. Distinct calls a period are counted from the rows
  (the `spots_call` index), not kept per hour — that table would be as big
  as the spots.
- The totals the page shows come from `meta`, never a `count(*)` on demand.
- Every spot goes in, whatever `[feed] archive` routes — the archive is a
  file for people, the database is the record.

## Packed days

A day older than `[db] pack_after_days` (90; 0 = never) leaves the
`spots` table for **blocks**: one a UTC day × band × mode
(`src/headless/spotpack.c`, plain C + zlib, shared by the writer, the
helper and `--db-export`).

```
blocks(id, day, band_id, mode_id, n, t0, t1, id0, id1, raw, z)   index blocks(day)
block_calls(call_id, block_id)      PRIMARY KEY(call_id, block_id), WITHOUT ROWID
```

- A block: "SKP1", n, then zlib (level 9) of the columns one after the
  other — id and t as deltas (rows sorted by t, id), call, frequency
  (delta), source, flags, then SNR, speed, Φ, Φ_A, B−A, A's share as
  nullable zig-zag varints, the messages length-prefixed. Band and mode
  are the block's. A spot keeps its id, so analysis.db's spot_ctx still
  points at it.
- `block_calls` finds a call's blocks — the pair only. Measured on 600 000
  spots over 16 days (20 000 calls, Zipf, CW/RTTY/FT8/FT4/JS8, 9 bands):
  live 53.6 MB (89 B a spot) → packed 10.5 MB (**17.6 B a spot**: blocks
  8.1 B, block_calls 6.8 B, hourly and the calls' dictionary the rest);
  the gzip text archive of the same spots 13.4 B. An earlier block_calls
  with n, t1 and an index by block took 28 B a spot — they went.
- The writer packs on its own thread: a look every 10 min, a backlog in
  rounds of 1.5 s, one transaction a day (blocks in, rows out), then
  `PRAGMA incremental_vacuum` (a new file is `auto_vacuum=INCREMENTAL`) —
  the file shrinks. `--db-pack` does it at once.
- The helper reads both: SEARCH takes the live rows by SQL, then the
  blocks newest first (by call through block_calls, by band/mode/time
  from `blocks`), filters the rows in C and stops once the page is full
  and no older block can hold a newer row; CALL sums a call's rows from
  both; SPOT finds a packed spot by its block's id span; COUNTS' calls
  count a packed day whole (a day's edge, not a second's). Gate `dbq`:
  every answer the same before and after packing. 600 000 packed spots:
  a call's search 6 ms, OK1* 25 ms, a call's whole history 79 ms (with
  the helper's start).
- An import of spots already packed adds nothing (the day's blocks of
  that call are unpacked and compared); `keep_days` lets old blocks go.
- **For analysis by hand** the packed days are not rows SQL sees:
  `ionospotter --db-export 2026-11-01..2026-11-30 > spots.tsv` writes
  every spot of the days, live and packed, in time order (id, time, kHz,
  call, mode, band, SNR, speed, source, flags, Φ, Φ_A, B−A, A's share ‰,
  message) — the gate checks it reproduces the rows.

## analysis.db

Attached to the writer's connection as `a` (one writer, one thread); the
two files commit separately (WAL), so a crash may part a spot from its
context, never tear a row.

```
spot_ctx(spot_id = spots.id, t, engine_id, extractor_id (dict kinds 4, 5),
         score, gate_p, hearings, reports, cq, addressed,
         snr2_db, snr2_a_db, snr2_b_db, ab_deg, ab_meter_db, phase_meter_db,
         p_call, pcal, reads, shadow, shadow2)
sessions(id, t_start, t_end, version, host)
config(id, t, session_id, origin start|live, sha256, z (zlib), n, diff)
events(id, t ms, session_id, band, kind, json)
phase_state(band, t, z (zlib JSON), n)      n: the text's length unpacked (config's too)
candidates(id, t ms, session_id, call, band, mode, freq, why, a, b)
```

- **spot_ctx**: a pipeline's spot (CW/RTTY) and a "not CQ" station only —
  the digital modes have no station record. The pipeline hands its record,
  its engine and extractor to the feed's tap through
  `skim_pipeline_spot_ctx()` (a thread-local, set around the feed call in
  `rbn_sink_fwd`: no line changes — golden byte-identical); heard_cb passes
  its own. The SNR, angle and meter columns rounded to 0.01 (score and
  gate_p as they are). `p_call`, `pcal`, `reads` (2026-12-09)
  = the evidence extractor's certainty of the call (callev.h; EXTRACTOR.md "How
  sure"), to 1e-4, NULL for the text extractor's spots; an analysis.db of
  before gets the three columns at open (ALTER TABLE). `shadow`, `shadow2`
  (2026-12-11, 12-13): the first / second shadow extractor had spotted the
  call on the band in the 15 min before, 1/0, NULL = no such shadow (one it
  spots later is its event's `seen`); added at open the same way.
- **config**: the whole headless.ini at each start and each live save
  (`[phase.<band>]` from the waterfall), kept only when its sha256 differs
  from the last one kept; `diff` = "group.key: before → now" a line (by
  lines: comments and blank lines are no change). The antennas' setup —
  `[rp]` inputs and names, `[bands]` ip/in/phase, `[phase]` — is in it.
- **events**: `mode`, `watchdog`, `b_missing`, `manual`, `ref`, `corr`,
  `guard` (phasing, as the datalog's), `digi` (an FT8/FT4 or JS8 cycle of a
  phased band: who decoded it), `pause` (a band's CW or RTTY paused or back,
  `why` = schedule, thermal, fpga-hot, idle, v4-load, rtty-adaptive),
  `offline` (the receiver, `why`), `shadow` (a shadow extractor's spot,
  never sent: call, `x` its preset, `slot` 1/2, `main` the extractor in use,
  `seen` = that one had the call in the 15 min before, freq, snr, wpm, p,
  pcal, reads). Written whether `[datalog]` runs or not. A worker's events,
  candidates and spot contexts come up its link into the hub's files (its
  events with `worker`); a worker keeps no database of its own.
- **candidates** (`[db] candidates`, off by default — about ten times the
  spots): what the decoders read but did not spot, and why. The pipeline's
  `skim_pipeline_set_reject_cb` (only reported: the lines, the station
  table and the gates are byte for byte the same — golden): the evidence
  extractor's reasons (`skim_callev_set_reject`, the SKIM_CALLEV_WHY ones:
  glued, own, busy, dom, once, unknown, best-nodict, near, runner,
  superseded, rival, part, torn, morse, slash, scp-p, pcall, open … —
  callev.c `why_at`: all but qtau, qsy, morse-fix and join; the gated
  rule's `gate<N>`; a, b their numbers), `filter` ([filter] turned it
  down), `gate` (the learned gate held the line back, a = p × 100 — until
  2026-12-24; `gate_p` in spot_ctx likewise, NULL since), `rbn-gate`
  (held, then its record failed the RBN gate), `held` (still held when its
  record left; a = hearings, b = score × 100). Once a call, band and
  reason in 10 min (the rest counted, status.json `db.cand_folded`). The
  call is text: it never enters the calls' dictionary, which counts the
  spotted calls. The manager sees them in a spot's detail (the same call
  ±30 min) and under a call's history ("what was read of it but not
  spotted"), `GET /api/db/candidates?call=&band=&why=&from=&to=` (the rows
  and the reasons counted). Gates `callev` (the pileup's caller refused as
  `own`, the spots unchanged), `spotdb`, `dbq`.
- **phase_state**: the datalog's `state` line (combiner, noise groups, held
  channels) at most once a minute a band, zlib — `zlib.decompress(z)` in
  Python.

```
python3 -c "import sqlite3,zlib; c=sqlite3.connect('file:analysis.db?mode=ro',uri=True)
for t,b,z in c.execute('SELECT t,band,z FROM phase_state ORDER BY t DESC LIMIT 1'): print(t,b,zlib.decompress(z).decode())"
```

## Writing

`src/headless/spotdb.c`: `skim_hd_spotdb_add` from any thread only queues
(at most `SKIM_HD_SPOTDB_WAIT_MAX` = 100 000, the oldest dropped beyond);
the writer's thread `skim-db` writes the queue in one transaction every 2 s
or at 2000 spots, `synchronous=NORMAL`. A refused disk: the spots wait, a
try every 30 s, the error in status.json `db`. A writer killed mid-way
leaves whole transactions only (gate `spotdb`). Only this writer writes.

Hooked in `spot_log_add` (`src/headless_main.c`), beside the archive and
the datalog.

## Reading

Nothing in the web server's process opens the database: the page asks the
sandboxed query helper `ionospotter-dbq` (`src/dbq_main.c`: read-only,
Landlock, seccomp, a fixed list of queries with typed parameters —
`docs/WEB-SECURITY.md` "The database"). For analysis by hand, open the
file read-only (the live days; `--db-export` for the packed ones):

```
sqlite3 'file:spots.db?mode=ro' "
  SELECT d.name AS band, count(*), avg(snr)/10.0 AS snr_db, avg(phase_db)/10.0 AS phi_db
  FROM spots s JOIN dict d ON d.id = s.band_id
  WHERE t > strftime('%s','now','-7 days') GROUP BY band"
```

## Import

`ionospotter --db-import FILE [--db-import FILE …]` (the option once a
file) reads `[archive]` day files (`YYYYMMDD-spots.gz`, or unpacked) and
the page's `spots.tsv` into `[db] dir`; a spot already there (call,
second, frequency, mode) is skipped, so a file may be read twice. The
service may run meanwhile (SQLite waits for the other writer; its totals
catch up within 10 min).

## The page

- **Status**: the search field, one line over the DX cluster
  (`web/dbsearch.js`; the results in a panel of their own, `#tab-search`,
  the browser's Back closes it): a whole call or its start with `*`, a
  band, a mode, a continent (`cont`, the spotted call's, `calls.cont`), a
  time, an SNR range (`snr_min`, `snr_max`: whole dB, either end open);
  beside it the spots and calls the database holds (status.json `db`, or
  `/api/db/counts` for a band/mode/time picked). A `*` alone (or the
  field empty) sends no call: the newest 200 spots of the other filters,
  and only once one of them is picked (2026-12-15, Dan) — a rare SNR
  range scans every row: 500 k live rows 0.13 s, packed 0.05 s. The
  results newest first, "older spots" pages by (t, id), CSV made in the
  browser; a whole call gets its history (by band and mode, the hours of
  the day it is heard). "clear all" empties the form. **share**
  (2026-12-16, Dan): the search shown — as it was asked, unique calls, the
  sort — as a link to the page, `#search?call=&band=&mode=&cont=&days=`
  `&snr_min=&snr_max=&unique=1&sort=&order=` (empty ones left out),
  copied (a phone: its share sheet); opened, it fills the form through the
  same checks, searches once and leaves the address bar (a visitor who
  must sign in: after it). **A search summed up** (2026-12-17, Dan:
  "i generické dotazy typu #search?mode=OHF mají mít grafy rozložení během
  dne (celou historii), nebo statistiky rozložení po pásmech";
  `GET /api/db/summary`, the helper's SUMMARY, the filters of SEARCH but
  `unique`, the cursor and limit): a call's start or none gets a whole
  call's charts — `n`, `calls`, `first_t`/`last_t`, `by` [band, mode, n,
  SNR, Φ, last], `hours` [h, n], `series_s` + `series` [t, band, n, SNR] (an
  hour a bucket over a week at most, else a day) — of every spot the
  filters pass. A band, mode and time alone are the `hourly` aggregate's
  (`src` hourly; every spot ever, packed days and past keep_days included;
  the calls counted as COUNTS does); a continent, SNR range, call start,
  phased or not-CQ read the rows (`src` rows): the live ones newest first
  (t, call, band, mode, SNR, Φ only), then the packed blocks newest first,
  until 0.7 s before the time limit — then `partial` true, `covered_from` =
  the oldest spot read. SNR and Φ are summed in tenths of a dB, as integers:
  the same answer whatever order the rows come in (gate `dbq`: the
  aggregate = the rows, the same answers after packing). 1.46 M spots (the
  live station's 49 k, 30 times over 390 days): a mode 0.18 s, everything
  0.38 s, a continent 1.06 M rows 0.78 s, after packing 299 days 0.42 s.
  **unique calls** (2026-12-15, Dan; `unique=1`, not for a whole call):
  each call once, its newest spot the filters pass, newest first — a page
  holds the calls whose newest is older than the cursor, so a call never
  comes back on the next page. The helper (dbq_main.c `uniq_take`,
  `uniq_cut`) reads the live rows newest first
  and stops at limit + 1 calls under the
  cursor, then the packed blocks (t1 descending) until a block ends before
  the (limit + 1)-th call. After an import of older days into a packed
  database (a live row older than a block) a call's newest may be in a
  block: the live rows are then read whole, and a block's newer row takes
  the live one's place. 1.26 M synthetic spots (627 k
  packed, 30 k calls): a first page 4–36 ms, five pages on at most 0.75 s.
  The column heads sort the rows loaded (in the browser; ties newest
  first), sessionStorage `skdbsv` keeps the sort and the box.
  A manager's click on a row: what the decoder knew, the config then (its
  diff, the whole file), the events ±10 min.
- **In the browser** (`web/dbsearch.js`; 2026-12-06, then 2026-12-15 and
  12-16, Dan): one form — it moves between the line over the DX cluster
  (`#dbs`) and the panel (`place()`), so one field and one state; the last
  question in sessionStorage `skdbs`, checked again on a reload. "clear
  all" is `#dbs-reset` (shown while a field is filled), unique calls
  `#dbs-uniq`, the column heads sort by `COLDEF` / `sorted()`. The SNR
  fields have no `inputmode="numeric"`: a phone's keypad had no minus.
  The counts beside the field wait while a search runs (from outside one
  question at a time — a 429 was kept a minute, the line empty) and retry a
  refusal in 5 s; the summary is asked after the search (await), for the
  same reason. A whole call's charts and a summed-up search share one box
  (`histBox`, CALL's `callBox`): spots × band over time (`Charts.columns`
  up to 90 buckets, else `Charts.area`; the helper's hour or day, the page
  sums a week a bucket over 400 days), the mean SNR (`Charts.line`), the
  hours of the day; a band's colour is `bandColors` (Statistics' where it
  has one, the rest by wavelength), in the chart and the bars.
  **share** (`#dbs-share` beside CSV) writes the question as asked
  (`S.asked`, not the fields edited since), copied by the clipboard API on
  a secure context, else `execCommand`, and shown under the line
  (`#dbs-link`; a LAN host says the link opens there only — `lanHost`); a
  coarse pointer with `navigator.share` gets the share sheet. Opened,
  `linkParse` → `linkApply` in `tick()` once the database answers (a
  visitor from outside after the sign-in; `hashchange` too): `fill()` —
  the same checks as the restore — the panel, one search, the hash dropped
  as `#listen=` is. Tried in headless Chromium against a mock station
  (4.7 k spots imported): the link, a fresh browser, Back, a bad link, a
  visitor through a proxy, 390 px.
- **Statistics → The spot database**: spots, calls, since when, the
  files' sizes, bytes a spot against the text line, growth a day/year,
  analysis.db's rows and its zlib ratio, the writer, the helper's restarts.
- **Settings → System → Spot database**: `[db]`'s keys, the writer's state.

## Config

`[db] enabled` (default true), `dir` (empty = the state dir's `db/`),
`keep_days` (0 = for good), `pack_after_days` (90, 0 = never),
`analysis` (default true), `keep_analysis_days` (365, 0 = for good),
`candidates` (default false).

Gates `spotdb` (the writer, a killed writer, packing), `dbq` (every
question, the same answers before and after packing, unique calls page by
page, the summary against the rows, the sandbox), `headless-mock` (the
whole product with its database).
