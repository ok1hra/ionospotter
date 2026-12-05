# The spot database (`[db]`)

Every spot IonoSpotter shows — CW and RTTY from its pipelines, "not CQ"
stations, FT8/FT4, JS8, JTTY, WSPR, its workers' and peers' — kept for good
in SQLite, to search, to count and to analyse the decoders by. Dan,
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
- **`analysis.db`** — (phase 2) the decoder's context of each spot, the
  config as it was at any time, the antennas' setup and phasing's state over
  time, rejected candidates. Kept `keep_analysis_days`.

## spots.db

```
spots(id INTEGER PRIMARY KEY, t unix s, call_id, freq Hz, band_id, mode_id,
      snr 0.1 dB | NULL, speed 0.1 WPM/Bd | NULL, src_id (0 = this spotter),
      flags (1 not CQ, 2 phased, 4 held, 8 measured),
      phase_db, phase_a_db, ab_db 0.1 dB | NULL, share_a ‰ | NULL, msg | NULL)
calls(id, call UNIQUE)                 dict(id, kind 1 band | 2 mode | 3 source, name)
hourly(hour = t/3600, band_id, mode_id, n_spots, snr_sum, snr_n, phase_sum, phase_n)
meta(k, v)  — version, n_spots, n_calls, oldest_t, updated_t (each write)
indexes: spots(t), spots(call_id, t), spots(band_id, mode_id, t)
```

- Small integers, so a row is ~20 B and ~35 B with its indexes: 50–100
  thousand spots a day ≈ 0.6–1.3 GB a year. Compression of closed months
  (phase 5) waits for a month of real numbers.
- `hourly` stays when `keep_days` lets old spots go: the long statistics
  never need the rows. Distinct calls a period are counted from the rows
  (the `spots_call` index), not kept per hour — that table would be as big
  as the spots.
- The totals the page shows come from `meta`, never a `count(*)` on demand.
- Every spot goes in, whatever `[feed] archive` routes — the archive is a
  file for people, the database is the record.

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

Nothing in the web server's process opens the database: phase 4 adds the
sandboxed query helper `ionospotter-dbq` (read-only, Landlock, seccomp, a
fixed list of queries with typed parameters) — see `docs/WEB-SECURITY.md`
once it is there. For analysis by hand, open the file read-only:

```
sqlite3 'file:spots.db?mode=ro' "
  SELECT d.name AS band, count(*), avg(snr)/10.0 AS snr_db, avg(phase_db)/10.0 AS phi_db
  FROM spots s JOIN dict d ON d.id = s.band_id
  WHERE t > strftime('%s','now','-7 days') GROUP BY band"
```

## Import

`ionospotter --db-import FILE …` reads `[archive]` day files
(`YYYYMMDD-spots.gz`, or unpacked) and the page's `spots.tsv` into
`[db] dir`; a spot already there (call, second, frequency, mode) is skipped,
so a file may be read twice. The service may run meanwhile (SQLite waits
for the other writer; its totals catch up within 10 min).

## Config

`[db] enabled` (default true), `dir` (empty = the state dir's `db/`),
`keep_days` (0 = for good).
