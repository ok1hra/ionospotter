# Spots to the Reverse Beacon Network

## How it works today

The RBN takes spots only from its own program, the **RBN Aggregator**
(Windows, .NET; it runs under wine). The Aggregator is a telnet *client*:
it connects to a skimmer's telnet port, logs in with the skimmer's call,
reads the `DX de CALL-#:` lines and uploads them to reversebeacon.net.
`[rbn] enabled=true` makes ionospotter offer its feed's spots on a
second telnet port for it (`src/engine/rbn_feed.c`, `[rbn] port`,
optionally held `delay_s` seconds). Nothing else leaves for the RBN — with
no Aggregator connected (`status.json` `rbn.clients` = 0, "RBN now" on the
status page) no spot reaches it.

Facts from hra2 (2026-11-19, Aggregator v6.4):

- One Aggregator has **one** skimmer connection (`Aggregator.ini`,
  `[Connections - Skimmer]`: `Skimmer IP`, `Skimmer Port`, `Skimmer Call`).
  CW Skimmer Server and ionospotter side by side need two Aggregators,
  each with its own working directory (it keeps `Aggregator.ini` there).
- The Aggregator listens itself on `[Connections - Local User] Port
  Number` (default **7550**) for loggers. On the same machine the
  skimmer's `[rbn] port` must be another one — hra2 runs 7551.
- After its login the Aggregator sends `SKIMMER/SETT`; CW Skimmer Server
  answers `SETT: vlNormal 1800.0-1870.0,3500.0-3570.0,…` (the validation
  level, then the segments it skims in kHz) and the Aggregator hands the
  ranges to the RBN as the node's bands. The feed answers it the same way
  (`skim_rbn_feed_set_bands`): every received CW/RTTY band as CW Skimmer
  reports a segment, 91/96 of its rate around its centre, ascending,
  overlaps merged. Before 2026-11-27 it ignored the command, so a node
  behind our port showed the RBN no bands.
- **The level** (2026-12-19, Dan: the RBN's node list showed "normal" — "je
  možné normal vyměnit za aktuálně používaný typ extraktoru?"): until then
  always `Normal`, CW Skimmer's validation level (Minimal, Normal,
  Aggressive, Paranoid). The Aggregator sends the word after `vl` to the
  RBN as the node's `skimValLevel` and passes any one word on as it is —
  tried offline under Wine, no network: `vlAggressive` → "Aggressive",
  `vlStrict` → "Strict", `vlstrict-0.1` → "strict-0.1". Now both ports
  answer `[rbn] level` as it is, else the extractor most CW bands decode
  with here (`v2.1` by default, `strict-0.1`, `learned-0.2o` …; `text`
  without the evidence extractor), else (none here — a hub whose workers decode its CW,
  the start before the decoders) the one the config gives a CW v4 band, and
  `Normal` with no CW at all; looked at again every minute (learned's tag
  moves). How the RBN takes a word that is not CW Skimmer's is NOT known:
  it may show it, drop it, or refuse the node — `[rbn] level=Normal` puts
  it back. The Aggregator asks once, after its login, and a connection
  handed over a restart (handoff.h) keeps what it was told: a new level
  reaches the RBN once the Aggregator connects again (restart it).
  The level is worked out by `rbn_level` / `sett_refresh` in
  `headless_main.c`.

## The login (2026-12-19)

The Aggregator 6.7, run under Wine against the `[rbn]` port, stalled at
our own greeting: it never sent `SKIMMER/SETT` nor signed in. It registers
the node from CW Skimmer Server's banner and waits for its prompt after the
login and after `SETT`, so the `[rbn]` port speaks it
(`skim_rbn_feed_set_banner`; the telnet feed for loggers keeps its own
words and its own line):

```
Welcome to the Skimmer Server Telnet cluster port!
Skimmer Server IonoSpotter-X.Y.Z is operated by NAME, CALL
in QTH (GRID)
Please enter your callsign:
CALL de SKIMMER YYYY-MM-DD HH:MMZ CwSkimmer >     after the login and SETT
```

- Its `id.php` then carries `skimVersion` "IonoSpotter-X.Y.Z" — the
  program's own name, never posing as SkimSrv ("Skimmer Server" and
  "CwSkimmer" are the protocol's words) — and `skimName`, `skimQth`,
  `skimGrid`.
- `[rbn] name` (blank = the call; no comma — the Aggregator splits at it)
  and `qth` (blank = none, sent as `in  (GRID)` with two spaces: the
  Aggregator refuses `in (GRID)` and `in GRID`; no brackets): printable
  ASCII, 40 characters at most (`config.c`).
- `[station] locator` goes **whole, 6 characters** (Dan: to the RBN's node
  list, as the Aggregator asks; the page, the uploads and the server get
  its square); a 4-character one only warns (the Aggregator sent it).
- The password line the Aggregator sends is accepted and ignored.
- Tried live against the real Aggregator in rootless podman on hra3
  (debian:13 + wine32 + Wine Mono 9.4.0, RBN's hosts
  pointed at a local stand-in): login, SETT, `id.php`, spots parsed and
  passed its filters. `s.php` needs RBN's real `id.php` reply (an empty one:
  no upload; a made-up one: a NullReference), so it is not seen offline.
  Gates `rbn-feed`, `config`.

## The spot line (2026-12-19)

The Aggregator reads a spot line **as CW Skimmer Server writes it**: right
after the call it expects the SNR, `dB`, the speed and its unit, and takes
the mode from the unit. CW Skimmer Server writes no mode word
(skimmer-compare's recording of its telnet, hra2 2026-11-23):

```
DX de OK1HRA-#:   3528.0  HB9CVQ         36 dB  25 WPM  CQ            2221Z
0         1         2         3         4         5         6         7
0123456789012345678901234567890123456789012345678901234567890123456789012345
```

the kHz ending in column 23, the call from 26, the SNR ending in 42, the
speed in 49, its unit at 51–53, the type (CQ) at 56, the time at 70–74 —
the DX cluster's fixed fields (the call's 13 characters from 26, the
comment from 39, the time from 70). Whether the Aggregator cuts the line
at these columns or splits it into words, the observation below does not
tell.
The Aggregator posts each spot to `s.php` as
`[kHz, call, "1", SNR, speed, "0", mode, "", "D:"]`, the mode a code it
takes from the unit: 1 for WPM (CW), 11 for BPS (RTTY). The telnet feed's
cluster line has a mode word and other columns:

```
DX de OK1HRA-#:   3528.0  HB9CVQ       CW    38 dB  30 WPM  CQ      2222Z
```

From it, live on 2026-12-19 21:15–21:24Z (Aggregator 6.7 under Wine on
hra3), the Aggregator posted `["7002.0", "HG6N", "1", "CW", "dB", "0",
"18", "CQ", "D:"]` and the RBN showed all 214 spots as mode OTHER, 0 dB, no
speed. So the `[rbn]` port, which speaks SkimSrv's login
(`skim_rbn_feed_set_banner`), writes SkimSrv's layout too: no mode word,
WPM for CW and BPS for RTTY, CQ, its columns — byte for byte the recorded
line, its time aside (gate `rbn-feed`). Checked against the real
Aggregator with RBN's real `id.php` reply and `s.php` kept local: SNR and
speed right, codes 1 and 11; live, the RBN showed `CW 24 dB 39 WPM` and
`RTTY 31 dB 45 BPS`. The telnet feed (loggers) keeps its line with the
mode.

A call longer than 13 characters, a speed of 100 or more or a spotter
longer than 9 characters (`OK1HRA-1-#:`) moves the fields after it out of
these columns; how the Aggregator reads such a line was not tried.

`[peers]` reads such a line too: with no mode word after the call, BPS
says RTTY (WPM, CW, as before).

Our own spots come back on the RBN's telnet and in its archives under our
call, as CW Skimmer Server's did on the same antennas (OK1HRA in the
archives of 2026-10 to 12). **A spot of ours must never confirm itself —
every reader of RBN spots leaves out our own call, and a new one does the
same:** the comparison (`extcmp.c`) and the clock (`ppm_rbn.c`) leave out
the spotter `[feed] call` up to its `-` (OK1ABC-1 is `DX de OK1ABC-1-#:`),
skimmer-compare its `[rbn] exclude`, and the tools that read the archives
leave out spotters starting with `--skip` (default OK1HRA):
`tools/pileup-sim/nn/rbn_index.py`, `known.py`,
`tools/callev-bench/rtty_referee.py`, `tools/callev-cal.py`,
`tools/callev-rbn-quick.py`.

## The link to the RBN (2026-12-20)

status.json `rbn.call` is the call a client logged in with on the `[rbn]`
port — the one that asked `SKIMMER/SETT` (the Aggregator does, after its
login), else the first one on — and only a login that looks like a call,
as it goes to a public page (`skim_rbn_feed_login_call`); null with nobody
on or `[feed] rbn` sending no mode. It is the Aggregator's "Skimmer Call",
its node on the RBN (`id.php` `skimCall`), not `[feed] call`. Status links
`https://beta.reversebeacon.net/main.php?max_age=10,hours&rows=100&spotter_call=<call>&hide=distance_mi,grid,type,speed,time`
beside the WSPR and PSK Reporter links (`#rbn-link` in `app.js`). Gates
`rbn-feed`, `headless-mock`.

## What the RBN takes (looked up 2026-12-20)

CW and RTTY (its telnet port 7000, from lines in SkimSrv's layout; PSK31
and PSK63 there too, from one node — the Aggregator maps "31/63/125
BPSK"), FT8 and FT4 (ports 7001/7002, only through the Aggregator's FT#
tab: WSJT-X's UDP messages, up to 33 sources, CQ and "call call report"
as CQ) — nothing else. JS8, WSPR, JTTY and OHF have no way to it (PSK
Reporter, WSPRnet and the igates take them — `docs/SPOTS.md` "Where each
mode goes").

## FT8 and FT4 (2026-12-20)

Dan: "ano, udělej FT8/FT4 do RBN". The RBN takes FT8 and FT4 only through
the Aggregator's **FT#** tab: 33 sources (11–43), each a UDP port on which
it listens for WSJT-X's own messages (NetworkMessage.hpp, schema 2), as a
WSJT-X instance sends them to JTAlert or GridTracker. Its CW telnet port
carries none of it. So `[feed] rbn` takes FT8 and FT4 (`SKIM_HD_TO_CAN`;
not by default: 2237 and up are WSJT-X's own ports, where JTAlert or
GridTracker may listen on the Aggregator's PC while its FT# sources are not
ticked — one ticks both sides; with `[rbn]` on, nothing goes until an
Aggregator is logged in on its port, unless `[rbn] ft_host` names where
to) and `src/headless/wsjtx_udp.c` sends what WSJT-X would:

- **a dial a port** — every FT8/FT4 dial this spotter decodes is one WSJT-X:
  its own port, `[rbn] ft_port` (2237; 0 = none) + its index, the dials in
  frequency order (`status.json` `rbn.ft.dials`, the list in Settings →
  Spots out → Reverse Beacon Network). The Aggregator's sources 11–21
  default to 2237–2247, so up to 11 dials is only ticking "Use?" there; a
  12th dial and on needs sources 22 and on given the next ports.
- **to the Aggregator's address** — the one it logged in from on the
  `[rbn]` port (`skim_rbn_feed_login_ip`, an IPv4 address IPv6 wrote taken
  as IPv4), or `[rbn] ft_host`. An Aggregator in a container needs those
  UDP ports published to it.
- **a Heartbeat** (type 0) first and every 15 s an id ("IonoSpotter 20m
  FT8"; a band's second dial of a mode with its kHz, "IonoSpotter 6m FT8
  50323": one name for two would leave a port without Heartbeats), and for
  each cycle's decodes a **Status** (type 1: the dial, the
  mode, `[feed] call`, `[station] locator`) followed by a **Decode** (type 2)
  a message — the clean ones with a whole sender (no a-priori decode, none
  WSJT-X marks `?`, a hashed sender never: `skim_ft8_sender`), through
  `[filter]`, before the spots' own 10-minute fold; a message once where
  the antennas are merged (ft8.c `msgs`, the hub's decodes from its
  workers too).
- **only the messages it spots** (`skim_wsjtx_aggregator_spots`): "CQ …" and
  "<call> <call> R-07". Its tab says it treats "messages that start with CQ
  or are in the format call call report as CQ messages"; what it took was
  CQ and the R-report — a report without the R, a grid, RR73, 73 it drops.
- **30 ms between datagrams**, a batch (a Status and its Decodes) whole.

Tried offline against Aggregator 6.7 under Wine (a copy beside the live
one, no network, the RBN's hosts on a local stand-in whose `id.php`
answer lets it work), 2026-12-20:

| what | result |
|---|---|
| a spot | `DX de <its Skimmer Call>-#: 14074.0 DL1ABC -12 dB 6 FT8 CQ JO62 600 1022Z` — the **dial** of the Status as the frequency (the RBN shows FT8 at the dial), the Decode's SNR, its DF apart, the mode from the source's Status |
| its fold | once a call, a source and 10 minutes ("considered a dup"); another band or another source spots it again |
| the band | any dial, outside the SETT ranges too (12 m, 6 m) |
| one source, dials taking turns | a Decode spotted at the dial of the Status before it — but the Status at once and the Decodes from a queue: the 20 m golden's hour (FT8 + FT4, 2088 messages) replayed 2 ms apart gave 13 of 128 spots the other dial's frequency (FT8 calls at 14080.0) and lost 26 of 109 CQ callers; 30 ms apart none wrong, all 109 |
| a dial a port, the messages it spots, 30 ms apart (the product's way) | the same hour: 864 of the 2088 messages sent (986 datagrams, 2 ports) → 160 spots = every call once a dial in 10 minutes; all 160 at their own dial and mode, 109 of 109 CQ callers, 79 of 79 R-report senders; the hour taken in 33 s |

`ionospotter-ft8-replay FILE.cf32 --wsjtx HOST:PORT` sends a recording's
decodes the product's way (the bench above). The Aggregator writes its log
lazily: a run's spots are the lines whose last field (when it handled them)
is after the run's start, read a minute or two after it ended.

The RBN's beta web page shows no FT8/FT4 of any spotter, so the Status
page's link to the RBN shows CW and RTTY only.

Where it is: `src/headless/wsjtx_udp.c` (`skim_wsjtx_aggregator_spots`,
`SKIM_WSJTX_GAP_US`), `ft8_rbn` in `headless_main.c` (ft8.c's `msgs` →
`[filter]` → the dial's port); status.json `rbn.ft` {port, sent, failed,
dials}; gate `wsjtx-udp`.

## Uploading without the Aggregator — rejected (2026-11-27)

Seen through a logging proxy on hra2 (Aggregator v6.4, 2026-11-27): the
Aggregator posts JSON over plain HTTP to
`http://x.reversebeacon.net:88/rx/6/` — `id.php` at start and about every
5 min (the node's call, grid, name, QTH, bands, versions; the reply carries
the server's rules: upload interval 10 s, 1500 spots in 3 min, which
windows take CQ/DE/beacon spots, excluded frequencies, the URLs and hashes
of master.scp, patt3ch.lst and bcn.csv), and `s.php` every 10 s when it
has spots (CQ spots only, as read from the telnet line, held only until
the next tick). Three fields of those posts (`fingerPrint`/`fp`,
`shortHash`, `h`) come from a private algorithm. The RBN gives approved
feeders a closed library for them (`librbn2_auth.so`, `rbn2auth/1.2`,
from Chris WX7V; SparkGap's `rbn2_feeder.py`, cdub89/SparkGap#42,
hotairfred/SparkGap#49) after its own test criteria.

Dan, 2026-11-27: we do not ask for a binary blob for authentication — the
upload stays with the RBN Aggregator on the `[rbn]` port. Extracting or
imitating the Aggregator's hash is out as well: the RBN authorises a
feeder by name and version. Revisit only if the RBN publishes an open
upload protocol.
