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
  with here (`strict-0.1`, `v2.1`, `learned-0.1o` …; `text` without the
  evidence extractor), else (none here — a hub whose workers decode its CW,
  the start before the decoders) the one the config gives a CW v4 band, and
  `Normal` with no CW at all; looked at again every minute (learned's tag
  moves). How the RBN takes a word that is not CW Skimmer's is NOT known:
  it may show it, drop it, or refuse the node — `[rbn] level=Normal` puts
  it back. The Aggregator asks once, after its login, and a connection
  handed over a restart (handoff.h) keeps what it was told: a new level
  reaches the RBN once the Aggregator connects again (restart it).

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
archives of 2026-10 to 12). A spot of ours must never confirm itself: the
comparison (`extcmp.c`) and the clock (`ppm_rbn.c`) leave out the
spotter `[feed] call` up to its `-` (OK1ABC-1 is `DX de OK1ABC-1-#:`),
skimmer-compare its `[rbn] exclude`, and the benches that read the
archives leave out `--skip` (default OK1HRA).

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
