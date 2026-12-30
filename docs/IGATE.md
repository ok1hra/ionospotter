# The igate — APRS-IS, SondeHub, JS8's @APRSIS and ohfd.org

What IonoSpotter hears on OHF and JS8 can go on, opt-in, to three places:
the APRS Internet System, SondeHub Amateur and the OHFD Skimmer Directory
(ohfd.org). This file keeps the rules each one follows, where they come
from, and the code. What a user sets and sees: MANUAL.md "APRS-IS and
SondeHub: an igate", "OHFD Skimmer Directory (ohfd.org)", README "What it
does"; how often each sends: MANUAL.md "How often a spot goes out"; what
the page may read: WEB-SECURITY.md. The frames themselves: [OHF.md](OHF.md)
("OHFD"), [JS8.md](JS8.md).

Dan, 2026-12-23, after NT7S's offer of off-air IQ and test frames and of
"opt-in APRS-IS or SondeHub forwarding for OHFD schemas (ohf-igate
style)": "udělej port přijímače 0.6.1 a pak igate, lokátor 4 znaky". Then
2026-12-24: "Implementuj odesilani OHF spotu na OHFD podle Jasona".

## Rules

- **Receive only, off by default.** `[aprsis] enabled`, `[sondehub]
  enabled`, `[ohfd_org] enabled` are all false; the routes `[feed]
  aprsis=` (OHF, JS8), `sondehub=` (OHF), `ohfd_org=` (OHF; `none` =
  heartbeats only) default to what each can take — the switch decides.
  On APRS-IS it is an RF → IS igate that never transmits: path
  `qAO,<call>`.
- **No secret in headless.ini.** The config's text goes into analysis.db
  and the datalog, so the APRS-IS passcode lives in
  `<state>/ionospotter/aprsis.pass` and ohfd.org's token in
  `<state>/ionospotter/ohfd_org.token` (both 0600), set by the manager
  (`POST /api/aprsis pass=|remove=1`, `POST /api/ohfd_org
  token=|remove=1`), never sent back: /api/config says only `set`,
  `wrong` (the passcode does not match the call) or `none`.
- **The station's place is the 4-character square, never more** (Dan's
  word): SondeHub's uploader position is the centre of `[station]
  locator`'s first 4 characters, ohfd.org's `rx_grid` those 4 characters.
- **Our own base call is never forwarded**; the same frame goes once a
  sink in 120 s (call, schema, seq, band — `SKIM_IGATE_DEDUP_S`).
- **Only the hub sends.** `SKIM_HD_CLUSTER_OFF` turns every one off on a
  worker and `aprsis`, `sondehub`, `ohfd_org` are in
  `SKIM_HD_CLUSTER_KEEP`; a worker's frames come up as `OHFX` / `JS8X`
  lines and the hub gates them.
- **ohfd.org lists the station online publicly**: no live heartbeat from
  Dan's station without his word.

## Where the code lives

`src/headless/igate.c` / `igate.h` — the pure parts (checked against
upstream's own tests in gate `igate`) and the clients, each on its own
thread; `src/headless/js8_aprs.c` (JS8's @APRSIS); ohf.c hands OHFD frames
(`SkimHdOhfDeepCb`) and stream-11 datagrams (`SkimHdOhfAprsCb`); the
reference is open-hf-2800 v0.7.1-beta.2's `native/crates/ohf-igate` (MIT:
aprs.rs, sondehub.rs, model.rs, fanout.rs, directory.rs). Gates `igate`,
`js8-aprs`, `js8`, `ohf-product`, `config`, `headless-mock`.

`h->igate` is behind `igate_rw` (a GRWLock in headless_main.c): the OHF and
JS8 reader threads hold it for reading, `igate_start` (a POST of the
passcode or the token restarts the igate) for writing — before it, a POST
replaced the igate while those threads were inside it.

## APRS-IS

- `[aprsis] call` (blank = `[feed] call`'s base + `-10`; at most 9
  characters, -SSID 0–15, no /P), `server` (rotate.aprs2.net:14580). The
  passcode is checked with aprsc's hash against the call
  (`skim_igate_passcode`).
- One TCP connection kept open: the login, `# logresp … verified`, the
  server's keepalives read; 90 s silent = gone, tried again after 30 s, an
  unverified login after 120 s. Up to 256 lines wait, none older than
  300 s.
- Tocall `APOHF1` (OHF), `APJ8CL` (JS8). A source APRS-IS would drop
  (more than 9 characters, anything but A–Z, 0–9, '-': a /P call) is
  skipped.
- **OHFD frames by their schema** (v0.7's fields, OHF.md "OHFD"), as
  upstream's ohf-igate writes them: 0 a beacon (a position from its grid,
  else a status), 1 a balloon (8-character grid, altitude, °C, V, kt; only
  a fix the balloon says is live and not stale), 2 weather, 3 APRS
  telemetry T#, 4 a short text, 5 a self-spot (`SPOT 14.0620MHz CW …` at
  its grid, else a status), 6 a precise position with course, speed, its
  check-in, °C and V, 7 only an extended call — a page's answer and a
  situation report never leave the station this way.
- **OHF's APRS stream (11)**: a DGRAM's payload is a TNC2 information
  field, re-pathed under its sender (`skim_igate_tnc2`) — only a
  recognised data type, never a third-party (`}`) frame nor Mic-E (its
  position lives in the AX.25 destination the relay replaces).

## JS8's @APRSIS

`src/headless/js8_aprs.c`, after WIFILT's js8-aprs-gate.js: `@APRSIS GRID
<locator>` and `@APRSIS CMD :<call>:<text>` as JS8Call's gateway takes
them.

- A message is a directed or compound-directed frame to @APRSIS and its
  data frames on the same dial, submode and ±5 Hz, every period up to the
  last; **a gap drops it** (a cut "JN89HK" reads as "JN89"). A channel no
  frame came to for 4 periods is dropped.
- The data text is Huffman or JSC, read with `web/js8/js8-jsc.bin` from
  the GResource — loaded only while JS8 may go to APRS-IS or the inbox
  watches JS8.
- A CMD's checksum16 must be right; the sender's frame clean or confirmed
  (JS8.md "Deep frames and the feed"); GRID = the first locator of the
  text; no control characters; once a message in 600 s, 30 an hour.
- Vectors: `tests/js8/aprs-vectors.txt`, made from WIFILT's modules by
  `tests/js8/make-aprs-vectors.js` — a new `web/js8/` pin makes them again.

## SondeHub Amateur

An OHFD balloon (schema 1) with a live fix and its GPS second
(`gps_even_sec`) PUT to api.v2.sondehub.org/amateur/telemetry as
upstream's sondehub.rs does, its datetime the minute's nearest such second
to the frame's start (`skim_igate_even_sec`: the same fix gets the same
time from every receiver), uploader `[feed] call`, its position the
square's centre (above). `[sondehub] url` only for a test server. Tried
again after 15, 30, 60, 120 s; an HTTP 4xx is dropped.

## The OHFD Skimmer Directory (ohfd.org)

NT7S's directory of stations that listen for OHFD (API v1 in
NT7S/ohfd-org dfb7a27, MIT; the reference client open-hf-2800
v0.7.1-beta.2's `ohf-igate/src/directory.rs`). Our bodies pass the
directory's own `src/validate.js`.

- `[ohfd_org]` `url` (blank = https://ohfd.org; http only to this
  machine), `web_url` (a public https page), `rig`, `antenna` (≤ 64).
- Thread `skim-ohfd`. **A heartbeat only while OHFD is scanned on a
  directory dial**: `skim_hd_ohf_deep_live` (a slot's E or D line within
  150 s, a worker's lines too), read every 30 s by `ohfd_tick` in
  headless_main.c → `skim_hd_igate_ohfd_dials`. To ohfd.org itself only
  the canonical Narrow dials (`SKIM_IGATE_OHFD_DIALS`, ±200 Hz a dial; a
  frame ±400 Hz of dial + 2600 Hz), as upstream gates it; another
  directory takes every dial.
- `POST /api/v1/heartbeat` every 10 min (`SKIM_IGATE_OHFD_HB_S`; new
  dials after 245 s at the soonest — the server takes one a call in 240 s;
  a failure again in 60 s, a 4xx at the next interval).
- `POST /api/v1/spot` a frame (`skim_igate_ohfd_spot`): tx_call + tx_ssid,
  grid, pwr −30…60, tier, schema, telemetry by schema as upstream, rx_call
  = `[feed] call`, rx_grid (4 characters), freq, SNR to 0.1, ts_utc = the
  frame's start. A call the directory's CALLSIGN_RE or its placeholders
  refuse is skipped (`skim_igate_ohfd_call`); a 4xx but 429 is dropped,
  else 3 tries (15, 30 s; a 429 after a minute), none older than 30 min.
- **The token is optional, and none is made for you**: the first
  heartbeat with one claims the call, after that the directory answers 403
  without it — an automatic token lost with a state directory would lock
  the call. The page's *New* only fills the field with a random one.
- status.json `ohfd_org` {call, state idle | starting | online | failed |
  refused, dials, heartbeats, claimed, spots_24h, sent, deduped, dropped,
  skipped …; url and error for the manager} or {state off, why} (no
  locator, no call, a call the directory refuses). Status links ohfd.org
  while online.

## The counts kept

status.json counts since the start, and a restart — every settings change,
every update — began at zero (2026-12-26, Dan asked how many messages had
gone to APRS-IS and SondeHub, then: "přidej trvalé počty do Statistics včetně
odkazů na jednotlivé weby"). `src/headless/igate_hist.c` keeps them:

- **A frame counts once it went**: written to a verified APRS-IS connection
  (which acknowledges nothing), answered 2xx by SondeHub or ohfd.org. The
  sender calls `SkimHdIgateConfig.sent` with its kind: APRS-IS from OHF,
  APRS-IS from JS8, SondeHub, ohfd.org, and what ohfd.org had from this
  station already (`deduped`: its key is the transmitter's call and SSID, the
  tier, **our call** and the 25 s the frame began in — another station's spot
  of the same frame is one more there, not a duplicate). A frame dropped,
  refused or waiting is not counted; a heartbeat never.
- **By the UTC day, for good**, in `<state>/ionospotter/igate-hist.tsv`: a
  line a day (its counts and each kind's last time) and `since`, the first
  start that had an igate. Only appended to — the day's line again, the
  highest of each column counting, so the order two senders wrote in does not
  matter and a torn last line costs its one frame; each start writes it anew,
  a line a day. A file of another layout goes to `.old`; one that cannot be
  read is left alone.
- Made only once an igate runs; an existing one is read with all of them off
  too. `h->ighist` outlives the igate (a POST of the passcode restarts that).
- stats.json `igate` {since, total, last, days (the newest 400)}, for
  everyone like status.json's counts, whatever range was asked. Statistics →
  *Passed on* (`renderPassedOn` in app.js). Only the hub sends, so only the
  hub counts.

- **What was sent, message by message** (2026-12-27, Dan: "není jasné co se
  odesílá do aprs-is, a pokud je to třeba poloha, kde tu stanici v aprs.fi
  najdu"; 2026-12-28, all three: "zobrazovat po rozbalení například 100
  zpráv, jejich obsah, kam se odeslaly, odkazy na data na cílových
  serverech"). What each service got, as it was sent — APRS-IS the packet's
  line, SondeHub and ohfd.org the JSON body (never the token: that is the
  heartbeat's) — in `<state>/ionospotter/igate-packets.tsv`: time, kind and
  id, the text. Appended to, written anew at each start and every 1000,
  made with the first one.
- **One frame is one message**, whichever services take it: `skim_hd_igate_ohfd`
  gives its jobs one id (the µs it was heard, so unique over restarts too),
  `SkimHdIgateConfig.sent` carries it, `igate_hist.c` puts them together. JS8's
  and the APRS stream's go to APRS-IS alone: id 0.
- **Kept: every message among the last 100 of any service**
  (`SKIM_IGATE_MESSAGES`) — a balloon a month is not pushed out by the
  beacons, and a message never loses a part of where it went. At most 300.
- The file is 0.20.3's own but for the id behind the kind ("0 1798…"): that
  version reads it (it passes over the kinds it does not know), this one
  reads its lines as messages that went to APRS-IS alone.
- stats.json `igate.messages` [[unix s, [kind, text], … one a service], …],
  the newest first. Everyone gets it — all of it is public where it went —
  but **from outside an APRS message goes without its text**
  (`::ADDRESSEE:` and no more): the page does not spread what one station
  wrote to another.
- The page reads them in `web/aprs.js` (`SkAprs`, pure): the kind (OHFD's
  schema where there is JSON: a beacon with a grid is a plain position on
  APRS-IS), the position (plain and compressed), the weather and the height
  in words, and a link for each service it went to:
  - APRS-IS: a position up to 7 days old on aprs.fi's map
    (`https://aprs.fi/?call=X&timerange=604800`), anything else on the
    station's page (`https://aprs.fi/info/X`) — the two forms aprs.fi
    documents (aprs.fi/page/linking). APRS-IS keeps the first copy of a
    packet, so aprs.fi may name another igate for it.
  - ohfd.org: `https://ohfd.org/s/CALL[-SSID]`, the transmitter's page (its
    own Atom feed names it so; spots are kept there 30 days). One spot has no
    page of its own.
  - SondeHub: `https://amateur.sondehub.org/CALL`, which sends on to the map
    with that balloon alone; it opens with the last 12 hours, a longer time
    is picked there.

Gates `igate-hist`, `igate` (what is counted), `headless-mock` (stats.json,
at home and from outside), `aprs-js` (the messages read, the links).

## The page

Settings → Spots out → *APRS-IS and SondeHub*, *OHFD Skimmer Directory*;
status.json `aprsis` / `sondehub` (public without the server, the peer or
the error — WEB-SECURITY.md); Status links aprs.fi (`/info/a/<call>`) and
SondeHub's map while balloons went there (`renderIgate` in app.js).
Statistics → *Passed on* holds the counts kept, a link to each service and,
under *What was sent*, the messages with where each went.

## Not done

A live check of any of them: APRS-IS and SondeHub wait for NT7S's
recordings; ohfd.org's heartbeat for Dan's word.
