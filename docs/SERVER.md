# IonoSpotter Server

`ionospotter-server` gathers the spots of many IonoSpotters into one stream:
one DX cluster and map, a filter by station, a comparison of two or more
stations, one telnet port with every station's spots, and each station's
waterfall passed through it — so a station needs no public address and no
visitor's traffic reaches it. It is a separate program (its own AppImage,
`ionospotter-server-X.Y.Z-x86_64.AppImage`, same release, same signing key)
that runs on a machine with apache2 and its TLS certificate; apache passes
it the page, the WebSocket of the uplink and the viewers' sockets.

Decided 2026-12-08 (Dan):

- a visitor of the server signs in with nothing — their address and what
  they did are logged;
- an IonoSpotter must have `[feed] call` to upload — it is the station's
  identity;
- only release builds take part ("signed binaries"); a development build is
  refused unless the server allows it (`[clients] allow_dev`, tests);
- the telnet port carries every spot of every station (as the RBN), the
  page shows a station once with the others behind a "+N".

## What "only signed binaries" can and cannot mean

A program cannot prove from afar that it is the unmodified signed file:
anything built into the AppImage can be read out of it, and a modified build
can say any version it likes. The minisign signature guards the install and
the update, not a running process. What the server does instead:

1. **Release versions only.** The client says its version and build suffix
   in its hello. The server accepts a version only when that release's
   `.minisig` on GitHub carries a trusted comment signed with a key of
   `release_keys.h` (`skim_minisign_verify_comment`: the global signature
   alone — the AppImage itself is never downloaded). A build with a suffix
   (`-g<commit>`, a development build) is refused.
2. **A key per installation, bound to the call (TOFU).** The client makes an
   Ed25519 key pair once (`<state>/uplink.key`, 0600, OpenSSL). The first
   hello of a call binds that call to the public key on the server; every
   later one must sign the server's challenge with the same key. Another
   installation cannot speak as a call already known; the server's manager
   may release a binding (a reinstall) or block a call.
3. **Plausibility.** A valid call (`skim_callsign_is_valid`), a frequency on
   an amateur band (2200 m … 6 m), a mode of the list (CW RTTY FT8 FT4 JS8
   JTTY WSPR OHF), a time from 2 h 5 min back to 2 min ahead, SNR, WPM and
   Φ in their ranges, a message without control characters, at most
   `[clients] spots_per_min` a minute a station — anything else is dropped
   and counted on its station; over 5 × that dropped in a minute closes
   the connection (`rate`).

## The uplink protocol (version 1)

One WebSocket per station, opened by the station (outbound — NAT is fine):
`wss://<server>/up`, subprotocol `ionospotter-up.1`. Text messages are one
JSON object each with a type `t`; binary messages are the waterfall relay
(`u32 channel` LE, a kind, then its bytes — "The waterfall through the
server"). A text message is at
most 4096 bytes; a longer one closes the socket.

```
S → C  {"t":"challenge","proto":1,"nonce":"<base64 32 B>","server":"<name>"}
C → S  {"t":"hello","proto":1,"call":"OK1HRA","version":"0.12.4","build":"",
        "loc":"JO60","sess":"<base64 12 B>","pk":"<base64 32 B>",
        "sig":"<base64 64 B>","wf":false,"name":"<free text ≤ 40>",
        "users":N,"per_ip":N}
S → C  {"t":"welcome","ack":N}   |   {"t":"refused","why":"…","text":"…"}
C → S  {"t":"spot","s":N,"ts":unix,"call":…,"mode":…,"hz":…,"snr":…,
        "wpm":…,"nocq":true?,"msg":"…"?,"ph":dB?,"how":"mrc"?,"alone":"a"?}
C → S  {"t":"state","on":["20m:CW","20m:FT8",…]}
S → C  {"t":"ack","s":N}
```

- The signed text (Ed25519 over these bytes, `\n` between):
  `ionospotter-up/1`, the nonce as sent, the call, the version, the build,
  the session, and the host of the URL the client connected to (lower case,
  no port) — never the challenge's `server`, which only names the server for
  the status: a server that passed another server's challenge on would get a
  signature for its own name, which the other refuses. The server takes the
  names of `[server] host` (the public names apache serves it under). The
  nonce is fresh for each socket and lives 30 s, so a recorded hello is worth
  nothing.
- `sess` is random a client start; `s` counts that session's spots from 1.
  The welcome's `ack` is the last `s` the server holds of that session (0 for
  a new one): the client sends again what came after it (it keeps 2 h or
  20 000 spots).
- The server acknowledges at most once a second. A spot whose `s` is not
  above the last one of its session is a repeat and is dropped silently.
- `state` comes after the welcome, at once when it changes (the station
  looks every 30 s) and else every minute: which band × mode decodes now
  (a paused, scheduled-off or guarded one is not listed; the server keeps
  only its own bands and modes). The comparison counts a station only in
  the minutes it was decoding that band and mode.
- `users`, `per_ip`: how many may watch the station's waterfall through
  the server ("How many watch at once"); `alone`: merged decoding, the
  antennas that alone decoded the spot (`a`, `b`, `ab`).
- `why` of a refusal: `proto`, `version` (not a release), `dev` (a build
  with a suffix), `call` (no or an invalid call), `key` (the call is bound
  to another key), `sig` (the signature does not hold), `blocked`, `full`,
  `later` (the release check could not answer now), `replaced` (a newer
  connection of the same call: the old one goes), `rate` (far over the spots
  a minute). The client waits a minute after `full` and `later`, an hour
  after any other (its status says why), 5 s → 60 s after a dropped socket.

## Install

The release carries `ionospotter-server-X.Y.Z-x86_64.AppImage` (built in
the same debian:12 container as the station's, `packaging/appimage/
inside.sh`; GLib, libsoup, curl, OpenSSL and SQLite are the system's —
`packaging/install.sh --deps-only`; its own AppRun names what is missing).
As root:

1. `useradd --system … ionospotter-server`, the AppImage into
   `/opt/ionospotter-server/ionospotter-server-x86_64.AppImage` owned by
   that user (the updater swaps it there).
2. `… --config /etc/ionospotter-server/server.ini` once: the config with its
   defaults (0644; nothing secret in it), exit 2 — set `[server] host`.
3. `… --install-service` prints the systemd unit (its own user,
   `ProtectSystem=strict`, its state in `StateDirectory`, `/opt/
   ionospotter-server` writable for the updater, `RestartPreventExitStatus=2`)
   and these steps; `systemctl enable --now ionospotter-server`.
4. `… --apache-config HOST` prints the vhost: `ProxyPreserveHost On`,
   `ProxyPass / http://127.0.0.1:8090/ upgrade=websocket` (apache ≥ 2.4.47:
   the stations' `/up` and the waterfalls' sockets on the same line), TLS
   from certbot. `a2enmod ssl proxy proxy_http proxy_wstunnel headers`.
5. The telnet port (7300) open in the firewall if it is wanted.

`[update]` (`mode` off | notify | auto, default auto; `hour_utc` 3) is the
station's updater (`update.c`, `program = "ionospotter-server"`): the same
release's `ionospotter-server-X.Y.Z-x86_64.AppImage`, its digest and its
minisign signature checked, `--version` and `--check-config` run before the
swap, back to `.prev` after three crashes; the manager's page has its
buttons (below). It restarts with the command line it was started with
(`as_started` in server_main.c, copied before GOption parses argv; gate
`server-argv`). **0.20.0 and earlier lose it**: the version they install
starts without `--config`, and under the unit above it writes a default
config in the state directory, ends with 2 and stays down. The version that
does the update is what counts, so such a server needs, before its next
update, `systemctl edit ionospotter-server` with `[Service]` and
`Environment=CONFIGURATION_DIRECTORY=/etc/ionospotter-server` (where a start
without `--config` looks), then a restart; or, once it is down, a
`systemctl start`. `tools/sign-release.sh` signs
both AppImages of a release with one key and one password. CI
(`build.yml`) smoke-tests it in clean debian:12 and debian:13
(`packaging/appimage/smoke-server.sh`).

## The station's side

`[server]` in headless.ini (Settings → Spots out → IonoSpotter Server):
`enabled`, `url` (`wss://host/up`), `name` (≤ 40 characters, shown
there), `waterfall` and `kbps` ("The waterfall through the server").
`[feed] server` = the modes that go (Where the spots go; every mode by
default). What goes: every spot `spot_log_add` sees — this spotter's, its
workers', the stations heard not calling CQ (marked `nocq`) — never a
peer's (another station: it uploads its own). A worker never connects
(`SKIM_HD_CLUSTER_OFF`): its spots go up through its hub. Every 30 s the
band × mode list that decodes (`prop_on`: a guard, a schedule, the
receiver offline take a band out). status.json `uplink`; its `url` and
`fingerprint` go to the manager only.

The setup guide has a step of its own (`WZ_SERVER` in app.js): a station
never set up (no `[server] url`) gets it on,
`wss://ionospotter.remoteqth.com/up`, its name the locator's square until
one is typed, the waterfall shared; the step's Measure the connection
fills the viewers and `kbps`. A station set up keeps its own values there.

## The server

`ionospotter-server [--config FILE] [--state DIR]`; the config defaults to
`$CONFIGURATION_DIRECTORY/server.ini` (systemd) or
`~/.config/ionospotter-server/server.ini`, written with its defaults on the
first start (then exit 2: `[server] host` must be set). The state:
`$STATE_DIRECTORY` or `~/.local/state/ionospotter-server` — `clients.tsv`
(each call's key, blocked), `sessions.tsv` (each session's last spot, kept
3 h, so a restart does not take a station's 2 h again), `releases.txt`
(the versions found signed), `note.ini` (the manager's note).

```
[server]
listen = 127.0.0.1:8090      ; apache passes it here — never a public address
host = spots.example.org     ; the public names (comma-separated): a station signs it
name = IonoSpotter Server
[clients]
allow_dev = false            ; builds with a suffix too (tests only)
max = 500                    ; stations online at once
spots_per_min = 600          ; a station's spots a minute
release_url = …{v}…          ; where a version's .minisig is (default GitHub)
release_keys =               ; minisign public keys beside the built-in ones
```

It serves `/up`, the page (`/`, web-server/ built in), `/api/stations`
(the server's name and version, `now`, the stations online — call,
locator, name, version, `wf`, since, spots, dropped, what decodes,
`spots30` = the entries it spotted in 30 min —, `ops` = the page's windows
open now (25 s), `telnet` = the telnet port's clients, `note` while the
manager's note is on) and `/api/spots` (`?minutes=` 1–120, default 30:
the merged entries, below).

```
[page]
locator = JO60               ; where the server is: about the Pacific the map opens turned to it
[telnet]
port = 7300                  ; every spot of every station; 0 = off
listen =                     ; empty = every address
[db]
keep_days = 365              ; spots.db: the comparison's history
[update]
mode = auto                  ; off | notify | auto
hour_utc = 3
[admin]
from = 127.0.0.1/32;::1/128  ; direct connections that may manage (with the password)
[log]
keep_days = 30               ; the visitors' log
```

## Telnet

`telnet.c`, `[telnet] port` (7300; 0 = off), `listen` (empty = every
address) — straight, not through apache (a logger speaks plain telnet).
Every spot of every station as the RBN gives them (Dan, 2026-12-08: not
merged), each under its station, in the station feed's dialect:
`DX de OK1HRA-#:   7046.5  OK1MCK       CW    31 dB  25 WPM  CQ      1154Z`,
the digital modes `FT8  -12 dB  CQ` (`DE` when the message does not start
with CQ). A station heard not calling CQ never goes out. Limits: 256
clients, 8 an address, a call within 60 s, a line at most 512 bytes, a
client that cannot take a line dropped; `bye` / `quit`, the rest ignored.
An update keeps the port and its clients (`src/engine/handoff.h`, as the
station's feed): the listener and every client's socket go through the
exec, logged in, no greeting again; gate `telnet-handoff`.

## One station, many spotters

`merge.c`: a spot joins the entry of the same call, band and mode while its
frequency is within 300 Hz (CW, RTTY) or 50 Hz (the digital modes: dial +
audio) of the entry's and it came within 10 min of the entry's newest; an
entry keeps each spotter once, at its newest spot, and goes 2 h after its
newest. `/api/spots` gives an entry as the station's spot (its first
spotter's numbers and `alone`, `src` = that spotter, `t` = the newest,
`msg` the newest one's, `nocq` only when every spotter's spot is) with `n`
and `reporters` [{src, t, khz, snr, speed, phase, how, alone, nocq}].

## The page

`web-server/` (index.html, server-app.js, worldmap.js, server.css,
admin.html, admin.js) beside the station's own `app.css`, `ladder.js`,
`map.js`, `cont.js`, `dxc.js`, `hardreload.js`, the map's data, the fonts
and the logo — one copy of each in the tree, built into the server
(`server.gresource.xml`). The top bar's strip says the stations online, the
stations spotted in 30 min, telnet N, OPs N and the version, a `|` between
them as on the station's page (`drawHead`).

Under it, in the order Dan gave (2026-12-27): the map over the page's whole
width, the modes' table, the QTHs, the DX cluster last. One filter holds for
all four, the cluster's (`Dxc`, docs/WEB.md "One filter for the page"); what
is filtered now stands as chips over the map (`#sv-chips`), beside the age
(5 / 10 / 15 / 30 min).

- **The world** (`worldmap.js`, `WorldMap`). The station's map is azimuthal:
  distance and bearing true from one QTH. With spots from many QTHs that says
  nothing about the others, so the server draws the whole Earth, longitude
  and latitude at one scale (plate carrée: 2 : 1, the locator's own grid,
  every place on it, Antarctica too). `map.js` stays the station's; the world
  takes only its geography and colours (`SkMap.locate`, `locToLL`, `geo`,
  `subsolar`, `sunAlt`, `bandColor`, `heatColor`).
  - A **spotter's QTH** is a green diamond with its call on a plate, at its
    locator (none: its DXCC); left out it is hollow, alone it has a frame. A
    **station spotted** is a dot in its band's colour (a ring: not calling
    CQ), those of one place fanned out round it.
  - **No lines** between them until the page is filtered to one QTH
    (`Dxc.srcOnly()`): then each of its spots gets its great circle. The
    button is off till then and its tip says why.
  - A drag moves it, Ctrl + wheel, a double click, two fingers and the
    buttons zoom (1–24×). A plain wheel and, on the whole world, a finger
    going up or down scroll the page: the map is as wide as the page and
    there would be no way past it. The view is not kept: the page opens with
    the whole world, its edge in the Bering Strait (a server about the
    Pacific: in the Atlantic). In a low window the world stands in the middle
    and goes on, dimmed, at its sides.
  - The layers are kept in localStorage `skworld`.
- **Modes by band and continent** (`#ladder`, `drawModes`): the station's
  table — a row a band, the bar of its modes, the continents' heat map — with
  a column a mode and "decoded by" (the QTHs that decode the band now) in
  place of one machine's decoders. The eyes and their OFF / ONLY / ALL menu
  are the station's (`ladder.js`). A call on a band in a mode counts once,
  whoever heard it. In a mode's column 0 = decoded there, none heard; blank =
  no QTH decodes it there now. Under 1056 px the modes' eyes and numbers
  stand in a line over the table instead.
- **QTHs** (`#qth`, `drawQth`): a row a station — its eye, call, square,
  name, what it heard in the age chosen (the page's filters kept), what it
  decodes now, its waterfall, how long it is online. A click on the row or on
  the diamond (`pickStation`) shows only its spots, again everyone's.
- **The DX cluster** in its server mode (`Dxc.setServer`): From = the
  station, on at a first look; its filter lists the stations. An entry
  several stations heard carries "+N" — a click opens the palette of each
  one's time, frequency, SNR, WPM and Φ, the loudest first ("A alone" where
  an antenna alone decoded it). With stations left out a row shows what the
  first of those left heard (until 2026-12-27 "only this station" kept only
  the entries it had heard first of all). The km and the bearing are from the
  station in From. The speaker: "The waterfall through the server".

A new version of the server reloads the page by itself, Ctrl-F5's way
(`hardreload.js`; not while a text field has the focus, a dialog or that
palette is open).

The shared files are the station's own: a change in `web/app.css`,
`ladder.js`, `map.js`, `cont.js`, `dxc.js` or `hardreload.js` reaches this page by
itself, and a change to what both headers show is made in both
(`renderStatus` in app.js; here `drawHead`, which `renderStations` calls
on each `/api/stations`). The server's page never calls `SkMap.compact`
(the station's low, wide window, docs/WEB.md).

Visitors sign in with nothing: each is logged in
`<state>/access-YYYYMMDD.tsv` (UTC: time, address, method, path, status,
browser cut to 120) — a page and a socket each time, an `/api/…` answer
once an address and path in 10 min; 0600, kept `keep_days`. The page
shows no address. Every answer: `Content-Security-Policy` (self only,
`frame-ancestors 'none'`), `X-Frame-Options: DENY`, `nosniff`,
`Referrer-Policy: no-referrer`.

## The database

`store.c`: every station's every spot in `<state>/spots.db` (SQLite, WAL;
`stations`, `spots` t/st/call/band/mode/hz/snr/wpm/nocq, `active` st/band/
mode/a/b in UTC minutes) — a station's state (every 30 s, the band × mode
it decodes, checked against the server's bands and modes) extends its open
interval while it comes within 3 min, else opens another. A thread of its
own writes a transaction every 2 s; spots and intervals older than
`[db] keep_days` (365) go once a day.

The server's process writes it and never answers from it: the page's
questions go to `ionospotter-server-q` (`src/server_q_main.c`), the
station's dbq pattern — read-only, shut in by `sandbox.c` (Landlock to
spots.db and its -wal/-shm, seccomp: a socket or an exec kills it, limits),
a fixed list of verbs, typed values, every statement prepared from a
constant, 4 s a question; `dbq.c` runs it (one at a time, a queue of 16,
restarted after a death or a hang). `/api/compare/stations` = INFO (kept 60
s), `/api/compare` = COMPARE (kept 5 min; the range ends on the next 5-min
boundary, so everyone in those 5 min shares one answer).

## The comparison

`COMPARE st=A.B[.C…] hours=24|168|720 [band mode]` (2–8 stations): their
CQ spots (a station heard not calling CQ is left out) as events — a call
on a band and mode, within 300 Hz (CW, RTTY) / 50 Hz (digital) of the
event's first, no gap over 2 min. An event counts for a station only if it
was decoding that band and mode at the event's first or last minute, and
only an event two of them could hear at least counts at all — a station
that was off, paused or on another band is not blamed for what it missed
(the skimmer-compare lesson). Per station: could hear, heard, heard alone;
per pair: both, each alone, and the SNR difference (2 dB bins, −30…+30) on
what both heard; by band; by UTC hour; and the calls (who heard each how
often, the 3000 heard most) — the page puts those on the DXCC map with
map.js's own locate (no DXCC table in C).

The page's Compare tab: the stations kept (online first), 24 h / 7 days /
30 days, a band, a mode; the table; a card a pair (the split alone / both
/ alone, the ΔSNR histogram with its median); the share heard of what it
could hear by band and by UTC hour; the world — a dot a DXCC on Natural
Earth's land (map50.js), its colour the station that heard most of its
stations, grey a tie, its size how many; by continent. A comparison has a
link: `#compare?st=A,B&hours=168&band=20m&mode=CW`.

## The manager

`admin.c`, `web-server/admin.html` + `admin.js`. A manager = a **direct**
connection from an address of `[admin] from` (default this machine only)
**and** the manager's password — `manager.c`, the station's own: scrypt in
`<state>/manager.pw`, until one is set a setup code in the log and in
`<state>/manager-setup.code` (the first password must come with it),
`ionospotter-server --set-password` from the console, 5 wrong passwords a
minute an address, the cookie `skm` (HttpOnly, SameSite=Strict, Secure
behind https), a POST only from this server's own page (Origin = Host,
Sec-Fetch-Site same-origin).

**Never through apache**: a request with proxy headers is refused. The
public origin also serves the stations' own pages (`/rx/CALL/`) — code a
station wrote; in a manager's browser on that origin it could call
`/api/admin` with the manager's cookie. The manager's page lives on
another origin: an SSH tunnel,

```sh
ssh -L 8090:127.0.0.1:8090 the-server
# then http://127.0.0.1:8090/admin.html
```

What a manager does there: the server's state (version, stations online,
waterfalls watched, telnet clients, what spots.db holds, the updater — with
the station's **Check now**, **Install now** and **Back to …**: `POST
/api/admin/update action=check|install|rollback` — admin.c `post_update`
→ server_main.c `admin_update` → `skim_hd_updater_action`, 2026-12-10,
Dan; admin.js `updWait` then asks the state every 2 s, up to 6 min, and
once it answers with another version reloads its own page Ctrl-F5's way);
the **note** (2026-12-11, Dan: a planned outage and such)
— `POST /api/admin/note on=1|0 text=…` (≤ 1000 characters, CR LF → LF, other
control characters out; on with an empty text = off), kept in
`<state>/note.ini`; while it is on `/api/stations` carries `note` and the
public page shows it as a strip under its top bar in Settings' "unsaved
changes" amber, × hides that text in the visitor's browser (localStorage
`sknote`), a changed text shows again; the stations kept — call, key
fingerprint, first seen, online or not — with **release key** (the call's
next connection binds anew: a reinstall — a station refused `key` tries
again within the hour), **block** / **unblock** (a block drops it at once,
the station shows "refused: blocked") and **drop** (this connection ends,
refused `full`; it comes back by itself a minute later); the visitors' log
by day (its last 2000 lines, a filter); the password changed (every other
session ends). Each action is in the server's log with the manager's
address.

What stays shared on the public origin: a station's page there can read
and write that origin's localStorage (the DX cluster's filters of the
server's page) — nothing secret is kept there.

## Behind NAT and firewalls

A station needs no open port and no public address: it opens one outbound
connection, `wss://server/up` (port 443 through apache — passes networks
that allow only the web), pinged every 30 s so NAT and firewalls keep it,
made again by itself (5 s → 60 s). Everything travels on it, the waterfall
too: the server never reaches a station, it only asks over the connection
the station made. The server opens 443 (apache) and, if wanted, the telnet
port (7300); `ionospotter-server` itself listens on 127.0.0.1.

## The waterfall through the server

A station with `[server] waterfall = true` lets the server's visitors watch
and hear it: `/rx/<CALL>/…` on the server is that station's own page as a
visitor from outside sees it, passed over the uplink (`relay.c` on the
server, the relay in `uplink.c` on the station), binary messages `u32
channel, u8 kind, bytes` (uplink_proto.h: HTTP, WS_OPEN, WS_TEXT, CLOSE;
HEAD, BODY, END, WS_UP, WS_TXT, WS_BIN). The station asks its own page on
127.0.0.1 with the viewer's address in `X-Forwarded-For` and a key in
`X-Sk-Relay` — random at each start, never written, never leaving the
process (`skim_hd_web_set_relay_key`): web.c takes such a request as a
visitor from outside (through a proxy: never at home, never a manager — no
Settings, no Log, of the machine readings only the CPU load and IQ lost, its
seats and limits) that needs no
sign-in (the server's visitors sign in with nothing; it logs them).

Two whitelists. The server: GET only, a socket's Origin its own, an address
16 requests waiting, an answer 20 s and 8 MB at most; a socket handler a
sharing station (`/rx/CALL/ws`: one path with both kinds of handler makes
libsoup answer a GET 400). The station (`skim_uplink_relay_allowed`): the
page, its static files (.js .css .svg .woff2 .png .bin), status.json,
/api/spots, /api/ft8|js8|wspr|jtty|ohf, /api/visitor, /api/banner,
/banner.img and the socket /ws/waterfall — never a POST, any other /api/ or
/ws/ (/api/config, /api/log, /api/db), stats.json, Fast RX (rx.html),
link.html. `[server] kbps` (0 = none) caps the binary bytes it sends (a
packet over the cap is dropped). The CW palette's CWformer (.mjs, .json,
.wasm, a 34-MB .onnx) does not come this way (2026-12-24, on purpose: 50 MB
a visitor through the server's link): a relayed visitor is from outside,
so it is off, and switched on in ⚙ its column says it failed; DeepCW reads
as before (WATERFALL.md "CWformer").

How many watch at once (2026-12-09, Dan: "strop nemá být v kódu pevný, ale
vycházet z měření, a všichni po cestě mají to číslo zvládnout použít"): ONE
number, the station's `[access] users` and `per_ip` — what Visitors → Access
→ Measure the connection makes of the measured upload (¾ of it, 0.4 Mbit/s a
window; `kbps` = ¾ of the upload too). The station's relay keeps no count of
its own: a viewer through the server takes a seat of the page like any
visitor from outside (by its own address, X-Forwarded-For). The hello carries
both numbers (`"users"`, `"per_ip"`, 0 = no limit; `SkimUpHello.caps`), and
the server refuses a socket over them itself ("busy": `users` a station,
2 × `per_ip` from one address — a reload's new socket beside the old), before
it costs the station's uplink anything. A station of before sends none: the
server leaves it to the station's own cap. `[server] viewers` (1–8 until
then) is read and dropped; the server's 8 a station and 2 an address and the
station page's 8 waterfall viewers are gone. Gate `server-mock` (users=1: a
second viewer meanwhile refused by the server, the seat free once the first
left), `server-uplink` (the hello's numbers, a hello of before).

The server page's speaker: a spot heard by a station that shares its
waterfall carries one; a click lists those stations, the loudest first, each
a link `rx/CALL/#listen=HZ&mode=MODE` — the station page tunes itself from it
(app.js `tuneFromHash`, also a plain link on a station). The station's
status.json `uplink.relay` {viewers, http, dropped}.

## Files

- `src/headless/uplink_proto.{c,h}` — both sides: the key, the signed text,
  the messages built and read.
- `src/headless/uplink.{c,h}` — the station: its own thread, the queue, the
  socket.
- `src/server/` — the server: `clients.c` (keys, sessions), `releases.c`
  (is a version signed), `up_srv.c` (/up), `merge.c` (one stream),
  `srv_web.c` (the page's files, the headers, the visitors' log),
  `telnet.c`, `store.c` (spots.db), `relay.c` (the waterfall through it),
  `admin.c` (the manager),
  `server_main.c`;
  `src/server_q_main.c` = ionospotter-server-q (the comparison).
- Gates: `server-uplink` (one process: spots, sent again after the server
  was away, every refusal, the spot checks, the readers on junk, the relay's
  whitelist), `server-mock` (both programs: ionospotter on the mock source →
  a running server — spots, telnet, the page through the server without
  Settings, /api/config and /api/log refused, a POST refused, no sign-in,
  the waterfall's socket through it, another origin refused; the manager —
  never through a proxy, the setup code, a block, the note, the updater's
  buttons; `ionospotter-server-relay-probe` is its browser; needs
  `minisign`, else skipped), `server-page` (node: the page's script over a
  stand-in DOM draws the header — stations, telnet, OPs), `server-merge`
  (entries: within / beyond the frequency and the time, the digital 50 Hz,
  the counts, expiry), `server-telnet` (the dialect, every station's line,
  not-CQ never, a bad call asked again, 8 an address), `server-compare` (the
  store and the helper on a known case: both, alone, a band one did not
  decode, not-CQ, a gap, the frequency; the ΔSNR bins; the walls), `config`
  ([server]).
