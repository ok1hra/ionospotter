# Spots: which band decodes what, where each spot goes, what is kept

What happens around a spot once a decoder made it: which bands decode which
modes and when (the band × mode matrix, `[schedule]`), where each mode may
go (`[feed]` routes), which calls pass at all (the callsign filter, bad
calls, good calls), how a call's country is found, the stations heard not
calling CQ and the digital DE spots, the spot archive, and the data kept
for development (`[datalog]`). The user's view of the same is README
("What it does", "Reference") and the manual (Settings → Bands & modes,
Spots out); the spot database is `docs/SPOTDB.md`, the Reverse Beacon
Network `docs/RBN.md`, the band's conditions `docs/CONDITIONS.md`.

## One path for every spot

`spot_log_add` (`src/headless_main.c`) is where every spot this station
shows passes, whatever its mode or route: the page's spot log
(`spotlog.c`, `/api/spots`, `<state>/ionospotter/spots.tsv`), the archive
(its modes only), the spot database (every spot), the datalog, the
IonoSpotter Panorama (its modes; never a peer's spot), the band's conditions
(`prop.c`), the station's own dictionary (never a peer's), a running clock
measurement (`ppm_rbn.c`: our own CW/RTTY CQ spots only). It sends nothing
to the telnet feed, the RBN port or PSK Reporter — those are decided
before it. CW and RTTY reach it through the telnet feed's tap
(`feed_tap`), the digital modes through `skim_rbn_feed_spot_digital` (the
tap again), or straight when there is no feed.

What a spot is beyond its line travels in thread-locals set around the
call, so no line changes: `spot_origin` / `spot_peer` (a worker's or a
peer's), `spot_nocq` (heard not calling), `spot_de` (a digital DE spot),
`spot_msg` (a digital message), `spot_alone` (merged decoding: an antenna
alone decoded it), `spot_station` / `spot_engine` / `spot_extractor` and
`spot_rctx` (the database's context — `docs/SPOTDB.md` "analysis.db").

## The band × mode matrix (2026-11-27, Dan)

A `[bands]` line is `<centre Hz> [modes] [@worker] [ip=…] [in=…] [rate=…]`
(`band_parse` in `config.c`). The modes: `cw` or `cw:<engine>`, `rtty` or
`rtty:deep|classic`, `ft8`, `ft4`, `js8`, `wspr`, `jtty`, `ohf`; `none` =
received, nothing decoded (the matrix's empty row); `off` = kept in the
file, not received. A line with no mode decodes CW with `[decode] engine`.
The default ini names every mode on every band (12 m `off`).

**The old way.** Until some line names a digital mode or `none`
(`digi_matrix`), `[ft8] enabled` / `bands`, `[js8] enabled` / `bands` and
`[wspr] enabled` decide which bands decode them — a file from before v0.9.0
keeps doing what it did. The page writes those keys in step when it saves
(`SAVE_DERIVED` in `app.js`). FT8/FT4, JS8 and WSPR report under `[feed]
call` and the first 4 characters of `[station] locator` (Dan, 2026-11-27):
`[ft8]` and `[wspr]` `call` / `locator` of before are read (checked) and
left, the page saves them blank.

**The page** (Settings → Bands & modes → Modes and schedules,
`drawMatrix` in `app.js`; a switch for each column):
under a digital mode's tick how deep it decodes (`digDepth`: FT8/FT4 Fast /
Normal / Deep, JS8's submodes and "restarted" while its decoder is not kept
running, WSPR Normal / Deep, "×3" or "A·B" on a band on both antennas); its
button opens `#mx-pop-dig`, which writes the Decoders tab's own fields.
Phasing's method and "on both antennas" off their recommended setting get
an amber edge and "back to …" (`recShow`).

**A setting that costs CPU is marked** (Dan, 2026-12-05: "nastaveni, ktera
maji negativni dopad na vykon maji byt zvyraznene"): as it stands it
carries a "CPU" mark and what it costs, and stays in sight without
"advanced settings" — `data-cost="VALUE=what;;…"` on its field in
`index.html` (the rate, the CW and RTTY engine, FT8's depth 3, JS8 not kept
running, the digital modes merged …), shown by `costShow`; the matrix's
engine and depth names turn amber with it. A new setting that costs CPU
gets its `data-cost`.

## Schedules (`[schedule]`)

`<band>=` (the whole band) and `<band>.<mode>=` (mode `cw`, `rtty`, `ft8`,
`ft4`, `js8`, `wspr` — `SKIM_HD_MODE_KEY`; JTTY and OHF follow the band's
own window only). The syntax is `src/headless/schedule.h`'s: UTC windows
`HHMM-HHMM`, `A..B` with `sunrise` / `sunset` ±N minutes or ±Nh,
`night`, `day`, `grayline`, six windows at most. The sun is the station's:
`[station] locator`'s first 4 characters (the square's centre), NOAA's
formulae (README Credits — the formulae, no code taken). A window by the
sun without a locator is a config error. A `[bands]` line's `utc=` token
is that band's schedule.

- Every mode a band decodes out of its window = the band off
  (`skim_hd_band_sched_off` → `sched_off`; on IonoSpotter's own bitstream
  its slots go off too, `bands_in_use`); one mode out = `mode_off`
  (`paused_why` "schedule"; FT8/FT4 through `skim_hd_ft8_pause`, JS8 and
  WSPR not pushed). `schedule_tick` looks once a second and logs each
  window that opens or closes. The guards learn what the schedule has off
  (`guards_cross`), so they never pick such a band. A band a client of the
  shared IQ takes stays received through its schedule (`docs/SHARE.md`).
- A schedule does not free the band's place on the board: bands that take
  turns on it are `[rotation]`'s (`docs/ROTATION.md`).
- status.json `sun` {`rise_min`, `set_min`}, `sched_off` {band:
  ["band" | mode …]}; `/api/config` bands carry `ft8` … `ohf` and `sched`.
- Gate `schedule`.

## Where each mode goes (`[feed]` routes, 2026-11-28, Dan)

One matrix in Settings → Spots out → Where the spots go (`drawRoutes` in
`app.js`). A key a destination: mode names comma-separated, `none` =
nothing, blank or left out = the default; a mode the destination cannot
take is a config error.

| key | can take (`SKIM_HD_TO_CAN`) | default |
|---|---|---|
| `telnet` | every mode | every mode |
| `rbn` | CW, RTTY (the port's lines), FT8, FT4 (the Aggregator's FT# tab — `docs/RBN.md`) | CW, RTTY |
| `pskreporter` | every mode | FT8, FT4, JS8, JTTY, OHF |
| `wsprnet` | WSPR | WSPR |
| `archive` | every mode | every mode |
| `server` | every mode | every mode (`docs/SERVER.md`) |
| `aprsis` | OHF, JS8 | both, while `[aprsis]` is on |
| `sondehub` | OHF | OHF, while `[sondehub]` is on |
| `ohfd_org` | OHF | OHF, while `[ohfd_org]` is on |

- In the code: `SKIM_HD_TO_KEY`, `SKIM_HD_TO_CAN`, the mode bits
  `SKIM_HD_R_*` (`config.h`), `cfg.route[]` as wanted. A key left out
  takes the switches of before — `[feed] rtty`, `[ft8]` / `[js8]` `feed`
  and `upload`, `[wspr] upload`; an upload never asked about is on — and
  the old booleans (`feed_rtty`, `ft8_feed`, `js8_feed`, `ft8_upload`,
  `js8_upload`, `wspr_upload`, `pskr_more`) are derived from `route[]`.
  The page writes both in step; the new keys win.
- **The telnet feed and the RBN port are `SkimRbnFeed`s with a mode mask**
  (`skim_rbn_feed_set_modes`): it stops the lines only — the tap (the
  page, the archive, the database, the hub) and the relay to the RBN port
  see every spot, so RTTY always reaches the feed object. The archive
  filters in `spot_log_add`; the RBN port's mask is CW/RTTY at most.
- **PSK Reporter's CW and RTTY** are the feed tap's spots of this
  station's own pipelines and its workers, never a peer's (`spot_peer`,
  `feed_tap`); WSPR comes from `wspr_spot`, OHF from `ohf.c`'s report,
  JTTY from `jtty_spot` — all through `cfg.pskr_more` (2026-11-30, Dan);
  FT8/FT4 and JS8 in `ft8_spot` / `js8_spot`.
- **An upload needs `[feed] call` and `[station] locator`.** Without them
  it is no config error: nothing is sent, `upload_no_station`, the log and
  the page say so.
- How often the same station goes out again: the manual's "How often a
  spot goes out" — keep it in step with `RBN_RESPOT_S` (`pipeline.c`), the
  modes' `*_FOLD_S` and PSK Reporter's timer.
- Gates `config`, `rbn-feed`.

## The test signal goes nowhere (2026-12-27, Dan)

`[radio] type = mock` makes up its stations (OK1MCK, OK1RTY), and its noise
can give a digital decoder a false call. None of it was on the air, so none
of it goes to another's service, whatever the config says: PSK Reporter,
WSPRnet, the RBN (the Aggregator's port is not opened, nothing goes to its
FT# tab), an IonoSpotter Panorama, APRS-IS, SondeHub, ohfd.org (no
heartbeat either).

- One question, `synthetic_mute()` in `headless_main.c`; every way out asks
  it where it starts. **A new destination asks it too**, and gets its line in
  the gate's config.
- The config is left as it is: with a real receiver the same file sends
  again. status.json `muted` says why (null otherwise), and so do `uplink`,
  `aprsis`, `sondehub`, `ohfd_org`, the log (one line a destination that is
  on), `--check-config` and Settings → Spots out.
- What stays at home works: the page, the telnet feed, the archive, the
  database, the shared IQ, the hub. A test without a radio is for them. So
  whoever takes the telnet feed of such a station as a peer, or points the
  Aggregator at it, does get its spots.
- `SKIM_MOCK_OUT=1` lifts it for the gates, whose destinations are
  stand-ins.
- Gates `headless-mock` (every destination on, one stand-in that writes down
  whoever comes: nobody), `server-mock`.

## The callsign filter, bad calls and good calls

**The callsign filter** (`[filter] call=` a part of a call, any case;
`regex=` a caseless GRegex) is IP-rotator's DX filter (`data/dxc.html` of
ok1hra/IP-rotator). Its RU/BY preset left the page in 2026-11 at Dan's
word: it missed calls. **Bad calls** (`bad=`): prefixes or whole calls
(commas or semicolons; a whole call also with a /part), and a word of four
letters or more matched against the call's DXCC name (below) — dxcc.c's
`ALSO` adds Belarus as Belorussia / Byelorussia, Kaliningrad (UA2) and
Franz Josef Land (R1FJ) as Russia. The tile's text names only prefixes and
calls, on purpose. `mycall` / `mycall_diff`, `call_enabled`, `bad_enabled`,
`good_enabled`: README "The callsign filter".

**Where it bites** — `skim_hd_config_call_pass` (`config.c`):

- The CW and RTTY pipelines get it as `SkimPipelineConfig.call_pass`,
  set only while a filter is on (`skim_hd_config_filter_on`) — **NULL =
  the pipeline byte for byte as without it**. It drops a call in
  `take_text` right after the extractor names it (the evidence
  extractor's spots and the shadows' the same), so the call never reaches
  the station table, the statistics, the map or any feed; the refusal is
  a `filter` candidate (`[db] candidates`, `docs/SPOTDB.md`).
- The digital modes (`ft8_spot`, `js8_spot`, `jtty_spot`, `ohf_spot`,
  `wspr_spot`, `ft8_rbn`), the workers' spots (`hub_spot`, `hub_spotx`)
  and the peers' (`peer_spot`) are held to it in `headless_main.c`.
- Gates `dxcc`, `config`.

**Good calls** (2026-12-02, Dan: "očekávané správné značky jako seznam,
nebo nahraný soubor rozšiřující interní databázi"): `[filter] good=`
(calls, spaces or commas) and `<config>/ionospotter/good-calls.txt`
(uploaded on the page: `POST /api/goodcalls` `text=` / `remove=1`,
managers only, taken at once, at most 1 MB and at least one call;
`GET /api/goodcalls?text=1` gives the file back; MASTER.SCP's format,
`#` comments) are added to MASTER.SCP at every load
(`skim_callsign_dict_set_extra`, gate `callsign`): known calls to the
extractor and to the decoders' re-reads. They pass no filter of their own.
A worker takes its hub's (the cluster sends `[filter] good` with the
file's calls in its fragment), never a file of its own.

## A call's DXCC

`src/headless/dxcc.c` is `SkMap.locate` (`web/map.js`) in C — equal on
all of MASTER.SCP — over the page's own map data from the web GResource
(`map50.js`'s `DXCC_PREFIX_LABELS`, IP-rotator's
`dxcc_prefix_aliases.js` and our own `dxcc_more.js`). The bad-calls filter, the spot database's
continents (`calls.cont`) and the band's conditions (the distance) take a
call's DXCC from it, the map and the DX cluster from map.js: **the two are
changed together.**

- **A portable call's DXCC is its shorter part** (9A/OK1XYZ = Croatia),
  less what only says how it is operated or where in its own country:
  `/P`, `/QRP`, digits anywhere (`/4`, `/250`); after the first part
  `/MM`, `/AM` (before it MM is Scotland, AM Spain — 2026-12-26, Dan:
  MM/OZ2I was Denmark), any single character, `/LH`, three letters or more
  (2026-12-22, Dan: SM5U/K was the USA — K/SM5U is, SM5U/K is Sweden; `/A`,
  `/B`, `/R` had no country, `/LH`, `/LGT` Norway; M/ before a call is
  England); and a digit with two letters or more that is no label
  (2026-12-24, Dan: America 250's W1AW/8MI was Japan by 8M, /4FL the
  Philippines, /1NH none). A prefix is a digit and ONE letter, or ends in a
  digit; 3DA, eSwatini's label, stays.
- **Two letters after the call are a country only when they are a DXCC's own
  label** (/OE, /PA, /DL), not when calls merely begin so (2027-01-01, Dan:
  EA6AOY/NP was the USA). Of the 676 pairs 550 had given another country
  or none at all: /PK (a park), /NC and /MI (US states), /AE (a US licence's upgrade)
  gave the USA, Northern Ireland or nothing. With a digit it is a prefix as before (/NP4 Puerto
  Rico, /W6, /HB9). Before the call nothing changed (NP/EA6AOY).
- **A part after the call that gives no country leaves the call its own**:
  JR2JWI/2K had none, and no dot on the map. One before the call does not:
  the prefix says another country, only the labels do not know it.
- **A label the call itself begins with outranks the alias's** when it is
  not shorter, and the US territories go by their own prefix (AH/KH/NH/WH,
  KP/NP/WP; KH7 Hawaii, KH7K Kure, KG4 Guantanamo only with a 2-letter
  suffix) — 2026-12-15, Dan ("oprav KH6 a KP4"): IP-rotator's aliases
  ("K", "F", "VK", "PY", "YU"'s "4O") had made 62 of the 342 DXCCs
  unreachable (KH6 → USA, FG → France, VK9N → Australia, 4O → Serbia …).
  The vendored alias file stays unchanged; a new special case in it needs
  its line in dxcc.c too.
- **Prefixes those two files give to another country are in
  `web/map/dxcc_more.js`, `DXCC_FIRST`** (2027-01-01, Dan: "oprav i špatně
  zařazené prefixy"): EC8 was Spain and not the Canaries, CQ3 Portugal and
  not Madeira, CR2 not the Azores, R2F not Kaliningrad, BU2 China and not
  Taiwan, AL7 the USA and not Alaska; R8/R9 with F, G or X (Perm, Komi) is
  European Russia. A row = a label and a regular expression of its calls'
  beginnings, asked before everything else, the first that fits wins. Against
  AD1C's cty.dat of 2026-12-31: of MASTER.SCP's 50 004 calls it knows, 49 915
  agree (49 673 before). What is left is single calls it lists one by one (a
  KH6 living in Ohio, TO4A), not prefixes, and KG4 with three letters, the USA
  here by our own rule.
- **Prefixes those two files lack are in the same file, `DXCC_MORE`**
  (2027-01-01, Dan: 9W, BX, ZM, 4K — then all of them: C4, UN–UQ, 9Z, ZR,
  3W, SW, China's 3H–3U …; 138 of MASTER.SCP's 50 024 calls had no country).
  It is asked last, only for what the two give nothing, so a line there
  never changes a plain call that has a country (a portable one goes by its
  part: OK1HRA/4K is Azerbaijan now). Checked against AD1C's cty.dat
  of 2026-12-31, which is not shipped. Tuvalu (T2) has its label there.
- `LOCATE_REV` (dxcc.c) is part of the data's signature
  (`skim_hd_dxcc_sig`): a change of locate's own logic gets a new one, and
  the spot database makes every call's continent again
  (`docs/SPOTDB.md`).
- A new viewer's map shows the calls (2026-12-06, Dan; `skmap` v4 turned
  them on once for a map kept from before).

## Stations heard not calling, and digital DE spots

**Heard not calling** (2026-12-02, Dan: "zobrazování stanic, které nevolají
výzvu … nikdy nesmí jít do telnetu"; CW only — `skim_pipeline_set_heard_cb`
is set for the CW pipelines): the text path's records with cq FALSE that
would pass the RBN gate but for the CQ (the score, read twice or
MASTER.SCP, no near conflict), and the evidence extractor's callers
("<call> 5NN", "R <call>", a bare call answering another voice;
`skim_callev_set_callers`, on while heard_cb is set). The operator's filter
applies. `heard_cb` (`headless_main.c`) takes a call once a band in
10 min into `spot_log_add` with `spot_nocq`: the page's spot log
(`/api/spots` `nocq`, spots.tsv's 9th field `nocq`), the archive (source
`(not CQ)`), the database (flag 1), the datalog, the IonoSpotter Panorama
(marked `nocq`, `docs/SERVER.md`); a worker's go up as `SPOTX` and the hub
puts them in its log alone. **Never the telnet feed, the RBN port or PSK
Reporter** — spot_log_add sends nothing out.

**A digital DE spot** (2026-12-09, Dan): FT8/FT4, JS8, JTTY and OHF with cq
FALSE — the sender answers or sends in a QSO (`spot_de` around
`ft8_spot`, `js8_spot`, `jtty_spot`, `ohf_spot`; WSPR never):
`SkimHdSpot.de`, `/api/spots` `de`, spots.tsv's 9th field `de`, the
database's `SKIM_HD_SPOTDB_DE` (16), the link's `cq: false`. Unlike nocq it
**is** on the telnet feed (`… DE`) and goes wherever its route says.

On the page both are ·DE (the call italic) and a ring on the map, behind
one "not calling CQ" switch in the DX cluster (`F.nocq` in `dxc.js`, off by
default; the digital ones followed it from 2026-12-10, Dan); ·DE on a
digital mode's coloured Mode cell is dark grey. Gates `callev`, `spotlog`.

## The spot archive (`[archive]`)

`src/headless/archive.c`: every spot `spot_log_add` sees whose mode
`[feed] archive` routes (default all), a gzip file a UTC day — the line in
`archive.h`, the user's view in README "The spot archive". The lines wait
in memory and go once a minute from the main loop (and at exit) as one
more gzip member, so a crash loses at most the last minute; a refused disk
keeps them (a day's at most) for the next try. `enabled=true` without a
`dir` = `~/ionospotter-spots`. `--db-import` reads its day files
(`docs/SPOTDB.md` "Import"). Gate `archive`.

## Data for development (`[datalog]`, 2026-12-04, Dan)

Off by default, Settings → System (advanced); what each file holds:
README "Data for development" and the head of `src/headless/datalog.h`.
How it is fed:

- the words: `skim_decode_cw_v4_set_wtap` / `skim_decode_rtty_deep_set_wtap`
  (the env vars `SKIM_DCW4_WTAP` / `SKIM_DRTTY_WTAP` win); a word map per
  band through `SkimPipelineConfig.wmap_path` — the env's single
  `<wtap>.map` was clobbered by several bands; the evidence extractor's
  decisions through `ev_trace_path`; the tap and the decodes the same way;
- every spot from `spot_log_add`; the RBN's telnet (`rbn=` host:port list,
  a thread each, logged in under `[feed] call`, again every minute);
- `phase` (2026-12-05): `phase_dlog_tick` every 10 s, a line at each event,
  `digi` from `ft8_cycle` (and merged JS8's periods);
- every file appended a line at a time and flushed; status.json `datalog`
  for the manager only (a path of this machine); a worker ships its
  session to the hub (`docs/HUB.md`).

**The disk 80 % full** (2026-12-14, Dan: "v settings bude jen volba …
přestat ukládat, nebo mazat staré, žádná jiná možnost"): `[datalog]
when_full` is `stop` (default) or `delete` — nothing else, and the 80 % is
fixed (`SKIM_DL_FULL_PCT`; held until under 78 %, `SKIM_DL_RESUME_GAP`). A
thread reads the disk under `dir` every 10 s (statvfs, df's Use%).

- `stop` = **the hold** (`src/engine/devlog.h`, one global flag): every
  writer handed a path inside the session — the wtap via `set_wtap`, a
  pipeline's map, trace, tap and decodes via
  `SkimPipelineConfig.devlog_dir`, datalog.c's own files — drops its
  lines. A file opened by an environment switch or outside the session is
  never held, and nothing but datalog.c sets the hold, so the golden gate
  never holds.
- `delete` = the oldest `YYYYMMDD-HHMMSSZ` directory under `dir`, one a
  tick (never the running one, no symlink followed; one that cannot be
  deleted whole is left alone from then), then the hold once none is left.
  Nothing else is ever deleted.
- meta.jsonl `disk` lines, status.json `datalog.disk`, Settings'
  `#dl-state`; `SKIM_DL_DISK_PCT` is the gates' stand-in. Gates `datalog`,
  `config`.
