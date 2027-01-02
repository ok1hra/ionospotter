# IonoSpotter Panorama (`ionospotter-server`)

**The name** (Dan, 2026-12-27): IonoSpotter Panorama, the IonoSpotter Server
up to 0.20.2 — "Server" sounded like a cloud service, and the program is one
anybody runs on a PC of their own. For now only the texts a user reads
have it: both pages, the setup guide, the telnet greeting, the messages,
the manual. The program and its asset (`ionospotter-server`), its paths, unit
and user, the keys (`[server]`, `[feed] server`) and `web-server/` stay: a
running one updates itself by the asset's exact name, and a station's
configuration holds the keys. A `[server] name = IonoSpotter Server` that the
first start of an older version wrote counts as the default and shows as
IonoSpotter Panorama. In a new text of the interface "server" is only the PC
it runs on or a key; below, "the server" is this program.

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
  they did are logged (**changed 2026-12-29**: with a callsign, as on a
  station's own page — "Visitors" below);
- an IonoSpotter must have `[feed] call` to upload — it is the station's
  identity;
- only release builds take part ("signed binaries"); a development build is
  refused unless the server allows it (`[clients] allow_dev`, tests);
- the telnet port carries every spot of every station (as the RBN), the
  page shows a station once with how many heard it.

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
   (a development build) is refused. The bare version is only what
   `packaging/appimage/build.sh` makes of a clean tree on a tag
   (`-Drelease_build=true`); any other build says `-g<commit>[-dirty]` or, by
   plain meson, `-dev` (2026-12-27: until 0.20.2 a build by plain meson had no
   suffix and passed for the release of its version; sources of before still
   do).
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
        "users":N,"per_ip":N,"stats":true,"time":true?}
S → C  {"t":"welcome","ack":N}   |   {"t":"refused","why":"…","text":"…"}
C → S  {"t":"spot","s":N,"ts":unix,"call":…,"mode":…,"hz":…,"snr":…,
        "wpm":…,"nocq":true?,"msg":"…"?,"ph":dB?,"how":"mrc"?,"alone":"a"?}
C → S  {"t":"state","on":["20m:CW","20m:FT8",…]}
C → S  {"t":"band","i":K,"of":N,"b":"20m","lo":Hz,"hi":Hz,"in":1|2|3,
        "m":"CW=cw-v4.1 RTTY=rtty-deep FT8=14074000,14090000 …",
        "x":"CW=v2.1 RTTY=balanced"}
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
- `band` (2026-12-27, `SkimUpBand`): how each band is set — its range, its
  input (1 = IN1, 2 = IN2, 3 = both, phased), each mode with its decoder (CW,
  RTTY) or its dials in Hz. A message a band, `i` from 0, after the welcome
  and when it changed; N of them make the list (`GET /api/station?call=`).
  Not what decodes now: that is `state`. A server of before passes over it, a
  station of before sends none (`"bands":null`).
  `x` (2026-12-28): the evidence extractor that decides the spots of CW and
  RTTY there, by its version's name (`skim_callev_preset_tag`: `v2.1`,
  `strict-0.1`, `learned-0.2o`, `gated`; RTTY's by the config's name); empty =
  none, an engine without one. A station of before says no `x` at all, and
  `/api/station` then gives the band without `ext`. A band a worker decodes:
  what the config, which the worker shares, gives it.
- `stats`: the station lets its Statistics through the server (since
  2026-12-27; "The waterfall through the server").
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
   Another program's page on that name's 443 already: `Listen 8443` and
   `<VirtualHost *:8443>` in place of 443, the stations' address then
   `wss://HOST:8443/up` (the signature holds the name without the port); a name
   of its own beside the other sites on 443 is better ("Moving to another
   name"). The vhost's Strict-Transport-Security is for the
   name, every port of it: leave it out while anything there is plain http.
5. The telnet port (7300) open in the firewall if it is wanted, 8443 too when
   it is used. It is announced as the first name of `[server] host`.
6. `tools/panorama-check.sh HOST` from another PC: the certificate, the page,
   `/up`, telnet, the manager's page shut.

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

### Moving to another name

The project's Panorama started at `https://remoteqth.com:8443` and moves to
`https://ionospotter.remoteqth.com`, a name that until then was OK1HRA's own
station's (Dan, 2026-12-29: the DNS last). Nothing of it has to happen at one
moment, as long as the order holds:

1. `[server] host = NEW, OLD, www.OLD` and a restart. A station signs the name
   it connected to, so every name in use must be there **before** a station
   comes by it: one that is missing is a refusal (`sig`), tried again only in
   an hour. The first name is the one the telnet port is announced under.
2. The certificate of the new name, before the DNS points there: copied from
   the PC that has the name now, or by certbot's DNS challenge.
3. A second vhost beside the old one: `--apache-config NEW`. On the same ports
   as the old one if stations may know the new name with that port too
   (`<VirtualHost *:443 *:8443>`: the preset of 0.21.0). Its file sorts after
   the other sites' (`zz-…conf`): the first vhost of a port answers for every
   name nobody serves.
4. `tools/panorama-check.sh NEW IP OLD:8443` — all of it is checked at that IP
   before the DNS says so.
5. The DNS. A station already online stays where it is until its connection
   drops, then comes by the new name; a restart of the Panorama brings all of
   them over.
6. Later the old vhost keeps the uplink alone, for the stations that have not
   updated, and sends browsers on:
   `ProxyPass /up http://127.0.0.1:8090/up upgrade=websocket timeout=120` and
   `RedirectMatch permanent "^/(?!up$)(.*)$" https://NEW/$1` in place of
   `ProxyPass /`. (A `Redirect` beside `ProxyPass /` never runs: the proxy
   takes the request first.) The old name goes for good once no station is
   older than the release with the new preset.

Rehearsed 2026-12-29 in a container without a network (apache 2.4, both names,
the hosts file as the DNS). It found that a station which kept trying never
saw the DNS change: libsoup keeps a host's address as long as it is asked for
within 5 min, and the uplink asks every 60 s. Since then each try has a session
of its own; a station of 0.21.0 or older in that state needs a restart.

## The station's side

`[server]` in headless.ini (Settings → Spots out → IonoSpotter Panorama):
`enabled`, `url` (`wss://host/up`; empty = the project's Panorama,
`SKIM_HD_SERVER_URL` in config.h — Dan, 2026-12-29: preset for good, and it
can be changed; an address of before, `skim_hd_server_url_was`:
remoteqth.com:8443 and 0.21.0's preset, reads as it and the file is not
touched, the next Save empties the key), `name` (≤ 40 characters, shown there), `waterfall` and `kbps` ("The waterfall through the server").
`[feed] server` = the modes that go (Where the spots go; every mode by
default). What goes: every spot `spot_log_add` sees — this spotter's, its
workers', the stations heard not calling CQ (marked `nocq`) — never a
peer's (another station: it uploads its own). A worker never connects
(`SKIM_HD_CLUSTER_OFF`): its spots go up through its hub. With the preset
the uplink tries the address of before too (`SKIM_HD_SERVER_URL_WAS`,
uplink.h `url_was`) when the new one does not answer, at every connection
anew, so the DNS may change before or after a station updates; status.json
`uplink.was` and Settings say when it is in use. An address that answers is
the one used, its refusal too. To be taken out once the old address is gone. Every 30 s the
band × mode list that decodes (`prop_on`: a guard, a schedule, the
receiver offline take a band out). status.json `uplink`; its `url` and
`fingerprint` go to the manager only.

### Asking

Dan, 2026-12-27: users should want to share, and nothing may happen behind
their back. Until then the guide had the spots and the waterfall ticked in
advance, took a refusal for "never set up" and ticked them again the next
time, and a station that only updated was never asked. Now:

- **Nothing is chosen for them.** The guide's step (`WZ_SERVER` in app.js)
  and the card on Status put the same question, "Share spots and RX" or not,
  the answers alike in weight, none of them recommended; the guide goes on
  only once one is picked. The spots and the waterfall are **one decision**
  (Dan); Settings keeps a tick for each. A station that shares its spots
  alone keeps it so through the guide (`wzSrvSpots`).
- **What goes out is shown before the answer**: in words (`panoTell`) and as
  the messages themselves — `GET /api/panorama` `sample`, built by the
  uplink's own functions from what this station is and last heard, the key
  and the signature left out (`uplink.key` is made at the first connection).
  Settings → Spots out shows them too. A message the uplink gains must be in
  the sample.
- **Asked once, reminded once** (`src/headless/pano_ask.c`,
  `<state>/ionospotter/panorama.ini`: the station's answer, not a
  browser's). "Later", and the guide's "Not now" = once more 30 days after,
  the last time; "No, don't ask again" and a second "later" = never. The
  card (`#pano-ask`, `panoSync`) is for a signed-in manager, on Status, once
  the page is calm. Never asked: a worker, a station without a call (the
  guide asks), one with an address of its own in `[server] url` (shared once and
  turned off: that is an answer; the preset is none, `server_url_given`), one
  that has shared (`panorama.ini` says "yes" from then on), a development build and the mock source
  (`SKIM_MOCK_OUT=1` lifts these two for the gates).
- **"Share" on the card is Settings' own Save** (`panoShare`): the fields
  filled in, the list of what changes, the restart; Back leaves everything
  as it was. The name is the locator's square until one is typed; the
  guide's Measure the connection fills the viewers and `kbps`.
- **An answer stays here.** Nobody is told who refused, no function depends
  on sharing, an update never turns it on, and a station that does not share
  asks the Panorama nothing, not even for a preview.

**The test signal is never sent** (Dan, 2026-12-27; here first, the same day
to every other service: `docs/SPOTS.md`, "The test signal goes nowhere").
With `[radio] type = mock` the station does not connect, whatever `[server]`
says: OK1MCK and OK1RTY would stand in the Panorama's database for a year.
The setup guide skips the step for it.

Not there yet: a station cannot delete its spots from a Panorama (they leave
with `[db] keep_days`).

## The server

`ionospotter-server [--config FILE] [--state DIR]`; the config defaults to
`$CONFIGURATION_DIRECTORY/server.ini` (systemd) or
`~/.config/ionospotter-server/server.ini`, written with its defaults on the
first start (then exit 2: `[server] host` must be set). The state:
`$STATE_DIRECTORY` or `~/.local/state/ionospotter-server` — `clients.tsv`
(each call's key, blocked, and as what and when it was last here — "Offline
stations" below), `sessions.tsv` (each session's last spot, kept
3 h, so a restart does not take a station's 2 h again), `releases.txt`
(the versions found signed), `note.ini` (the manager's note),
`visitors.tsv`, `visitors-failed.tsv`, `visitor.key` ("Visitors" below).

```
[server]
listen = 127.0.0.1:8090      ; apache passes it here — never a public address
host = spots.example.org     ; the public names (comma-separated): a station signs it
name = IonoSpotter Panorama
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
`spots30` = the entries it spotted in 30 min —, `offline` = those that were
here before — call, locator, name, version, `last` —, `ops` = the page's windows
open now (25 s), `telnet` = the telnet port's clients, `telnet_at` =
`host:port` of it (the first name of `[server] host`; left out when `[telnet]
listen` is a loopback address), `note` while the
manager's note is on), `/api/online` (who is connected now: "Visitors" below)
and `/api/spots` (`?minutes=` 1–120, default 30: the merged entries, below).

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
[visitors]
login = true                 ; a visitor signs in with a callsign; false = open to everybody
[log]
keep_days = 30               ; the log of requests
```

**Offline stations** (Dan, 2026-12-28: a station that disconnects stays in the
list of QTHs, offline, with the date it was last connected). `clients.tsv`
keeps, after the four fields it had, when each call was last here and its
locator, version and name then: set when it comes and goes, and each minute
while it is online, so a crash is a minute off at most. A server of before
reads the first four and writes them alone. For the calls bound before, the
start asks the helper once (INFO) for the last minute spots.db has of each:
a time without a name or a version until it connects again. A station leaves
the list after `[db] keep_days` without a connection, as its last spots do, and
at once when the manager blocks it; at most 200, the last ones gone. It is
in `/api/stations` under `offline`, apart from `stations`, so all that counts
who is online stays as it was.

## Telnet

`telnet.c`, `[telnet] port` (7300; 0 = off), `listen` (empty = every
address) — straight, not through apache (a logger speaks plain telnet).
The page says where it is in its header, beside the name (`#feed-address`, as
on a station's page; Dan, 2026-12-29), and under the DX cluster's heading
(`drawTelnet`), both from `telnet_at`. Every spot of every station as the RBN gives them (Dan, 2026-12-08: not
merged), each under its station, in the station feed's dialect:
`DX de OK1HRA-#:   7046.5  OK1MCK       CW    31 dB  25 WPM  CQ      1154Z`,
the digital modes `FT8  -12 dB  CQ` (`DE` when the message does not start
with CQ). A station heard not calling CQ never goes out. Limits: 256
clients, 8 an address (an IPv6 /64 is one), a call within 60 s and ten tries,
a line at most 512 bytes, 16 KB of input at once and 64 bytes a second after
it, TCP keepalive, a client that cannot take a line dropped; `bye` / `quit`,
the rest ignored.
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
embed.css, admin.html, admin.js) beside the station's own `app.css`, `ladder.js`,
`map.js`, `cont.js`, `dxc.js`, `hardreload.js`, the map's data, the fonts
and the logo — one copy of each in the tree, built into the server
(`server.gresource.xml`). The top bar's strip says the stations online, the
stations spotted in 30 min, telnet N, OPs N and the version, a `|` between
them as on the station's page (`drawHead`). Telnet N and OPs N are buttons: a
click lists who is connected now ("Visitors" below).

**The rail** (Dan, 2026-12-27: "přepínání mezi serverem a klienty je
neintuitivní … už nevím jak se dostat zpět"): **Home** (the spots; "Spots"
until then), **Compare** and, set apart under its call, a group with the
**Status, Statistics and Waterfall of one station** (`#nav-st`, `drawNav`) —
and its **Time signals** while a band of it decodes them ("The waterfall
through the server" below).
The group is there while the filter shows one QTH alone or a page of one is
open; the header and the rail stay the server's whatever is open, and Home
brings back the spots as they were, the filter and the place on the page too.

Under them, as on a station's page: **Tour** (`tour.js` over the page's own
steps, `web-server/tour-steps.js` → `window.SK_TOUR`; with a station's page
open it is that page's own tour), **About** and the web; on a phone the three
are under More. A click on the logo opens the card with the boards IonoSpotter
runs on (`#brand-card`). **The first look** at the page opens a card that
says what the Panorama is — a go-between, that receives nothing itself — with
the numbers of now (`#hello`, once a browser: localStorage `skphello`; not
over a link to a station's page or a comparison) (Dan, 2026-12-29).

- The station's page is its own (`/rx/CALL/`), in a frame that fills the
  window under the header and beside the rail (`drawStation`, `dress`).
  `embed.css`, put into it from outside, takes away its header, rail, picture
  and what does not come through the server (the database's search, the
  extractors' comparison) — so a station of any version looks right in it.
  Its tab is chosen by `sessionStorage` before it loads and by a click on its
  own hidden button after; a tab it changes itself (a spot's speaker) moves
  the rail's light. The frame is made on opening and removed on leaving: its
  sound ends and its seat is free. The page's own reload to a new version
  waits while a frame is open.
- The address says what is open, so Back, a reload and a link work:
  `#compare?…`, `#st/CALL/status|stats|waterfall|time`, and `?listen=HZ&mode=MODE`
  after a waterfall's (tuned once, then dropped from the address).
- What cannot be shown says why in the page's place (`whyNot`): the station is
  offline (it opens by itself once it is back), it does not share its pages,
  it is a version of before whose Statistics do not come, or it shows no
  time signals.
- The two pages' filters are two: the server's in localStorage
  `skdxc-server` (`<html data-dxc>`), the stations' in `skdxc` as on their
  own address.

On Home, in the order Dan gave (2026-12-27): the map over the page's whole
width with the QTHs in a column at its left, the modes' table, the QTHs' own
table, the DX cluster last. One filter holds for all four (the QTHs' table
takes all of it but the station), the cluster's (`Dxc`, docs/WEB.md "One
filter for the page"); what is filtered now stands as chips over the map
(`#sv-chips`), beside the age
(5 / 10 / 15 / 30 min). What can be filtered is what the QTHs counted supply
(`Dxc.supplied`: the bands and modes they decode now or have spots of): one
QTH alone leaves only its own in the table and in the columns' filters (Dan,
2026-12-27).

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
  - **A contest's crowd** (Dan, 2027-01-01): a country has as many dots as it
    has room for, the rest in its number ("DL 70") — on both maps, by the
    station's own `SkMap.crowd`. → WEB.md ("A crowd on the map").
- **The azimuthal map** (Dan, 2026-12-29): the two tabs standing at the map's
  right edge (`.wm-tabs`) turn the world into the station's own map (`map.js`,
  `#azmap`) and back. It needs a centre: the locator the visitor types
  (`#az-ask`, 4 or 6 characters; asked before the first one, changed by
  "centre JN79" under the tabs), kept in this browser alone (localStorage
  `skpmap` {az, loc}) and sent nowhere. The QTHs and their paths are drawn into it
  by `worldmap.js` through `map.js`'s `over` hook, so the diamonds, the
  tip and the click are the same on both. It is a circle: on a wide window it
  stands left, its QTHs beside it, and the tables go to its right, as on a
  station's Status (`mapLayout`); under 1056 px over them. Its layers are kept
  apart from a station's (`<html data-map="skmap-server">`).
- **The QTHs beside the map** (`#side`, `drawSide`; Dan, 2026-12-27: the
  list of QTHs as a filter in a column at the map's left): a tick counts a
  station or leaves it out, its name shows it alone — again: everyone; its locator is in the tip, the
  column is as narrow as a call and a number (Dan, 2026-12-29) —,
  **all** brings all back; the number is what it heard with the page's other
  filters on. The same filter as the diamonds and the cluster's
  (`Dxc.setSrc`, `setOnly`, `setAll`). A station that has just gone stays,
  "offline", while its spots are on the page. The column is as high as
  the map and scrolls on its own; under 1056 px it is one row over the map
  that moves sideways. The station shown alone is moved into sight.
- **Modes by band and continent** (`#ladder`, `drawModes`): the station's
  table — a row a band, the bar of its modes, the continents' heat map — with
  a column a mode and "decoded by" (the QTHs that decode the band now) in
  place of one machine's decoders. The eyes and their OFF / ONLY / ALL menu
  are the station's (`ladder.js`). A call on a band in a mode counts once,
  whoever heard it. In a mode's column 0 = decoded there, none heard; blank =
  no QTH decodes it there now. Under 1056 px the modes' eyes and numbers
  stand in a line over the table instead.
- **QTHs** (`#qth`, `drawQth`): a row a station — its call, square, name,
  the version of IonoSpotter it runs, what it heard in the age chosen (the
  page's filters by band, mode and continent kept; a mode left out stays grey
  in the bar and in brackets in the number, as in the modes' table — Dan,
  2026-12-27), how many bands and modes it decodes now, its pages, how
  long it is online. Under them the stations offline, the last one gone first:
  "offline last connected …" in place of what it decodes and its pages (Dan,
  2026-12-28; "Offline stations" above). They are in this table alone: the
  column beside the map and the map keep one that has just gone only while its
  spots are on the page. **An overview, no filter** (Dan, 2026-12-27; it had an
  eye and a row's click until then): the
  filter by station is the column beside the map, the diamonds and the
  cluster's Heard by; a station left out there stays in the table as it is.
- **A station's bands** (`stationInfo`, `#st-dlg`; Dan, 2026-12-27: it does
  not fit a line of the table): a click on "8 bands · 5 modes" opens a table —
  a row a band, its range, width and antenna input, then a column a mode: the
  decoder (CW, RTTY) with its extractor and that one's version under it (Dan,
  2026-12-28; the Gated Rule by its whole name) or the dials. "paused" = set, but not in the station's
  `state` now. On a phone a band is a card. From `/api/station`, asked for at
  the click; a station of before: its bands and modes of now, and a line why
  no more.
- **The DX cluster** in its server mode (`Dxc.setServer`): in place of From
  the column **Heard by** (Dan, 2026-12-27; "OK1HRA +3" until then) = how
  many stations heard it, those left out by the filter too; on at a first
  look, its filter lists the stations. A click on the number opens the
  palette of each
  one's time, frequency, SNR, WPM and Φ, the loudest first ("A alone" where
  an antenna alone decoded it). With stations left out a row shows what the
  first of those left heard (until 2026-12-27 "only this station" kept only
  the entries it had heard first of all). The km and the bearing are from the
  station that heard it first (of those not left out). The speaker: "The
  waterfall through the server".

A new version of the server reloads the page by itself, Ctrl-F5's way
(`hardreload.js`; not while a text field has the focus, a dialog or that
palette is open).

The shared files are the station's own: a change in `web/app.css`,
`ladder.js`, `map.js`, `cont.js`, `dxc.js` or `hardreload.js` reaches this page by
itself, and a change to what both headers show is made in both
(`renderStatus` in app.js; here `drawHead`, which `renderStations` calls
on each `/api/stations`). The server's page never calls `SkMap.compact`
(the station's low, wide window, docs/WEB.md).

Every request is logged in
`<state>/access-YYYYMMDD.tsv` (UTC: time, address, method, path, status,
browser cut to 120, the visitor's call or `-`) — a page and a socket each
time, an `/api/…` answer once an address, call and path in 10 min; 0600, kept
`keep_days`. The page shows no address. Every answer: `Content-Security-Policy` (self only,
`frame-ancestors 'none'`), `X-Frame-Options: DENY`, `nosniff`,
`Referrer-Policy: no-referrer`.

### Visitors

Dan, 2026-12-29 ("přidej do panoramy logování pomocí callsign jako má
ionospotter včetně logování IP adres"): a visitor enters a callsign before any
data, as on a station's own page. `src/server/visits.c` over the station's own
`src/headless/visitors.c` — the same check of a call, the same signed cookie,
the same files. It is no proof of who it is, only a word given: nothing beyond
what everybody may see hangs on it.

- **On by default**, also for a Panorama whose file is of before (no key =
  true). `[visitors] login = false` = open to everybody, as until 0.21.0;
  neither true nor false = a bad configuration (exit 2).
- **Before it** the page and its files go out, and the card "Who is watching?"
  over them. `/api/…` answers 401 `{"error":"login"}`, a station's data the
  same, its socket closes with `login`, and a station's page (`/rx/CALL/`)
  leads to `/#st/CALL/status`, where the card is.
- **Free of it**: only the manager's address (a direct connection, no proxy:
  the SSH tunnel). Behind apache there is nobody at home.
- `GET /api/visitor` `{login, free, need, call}`; `POST` `call=…` signs in,
  `logout=1` out: only from this server's own page (Origin), a body ≤ 256 B.
  The cookie `skpv` (HttpOnly, SameSite=Strict, Secure behind https, 30 days)
  is not a station's `skv`, so one on the same host does not sign the other's
  visitor out.
- **One sign-in for the stations' pages too**: `/rx/CALL/api/visitor` is
  answered by the Panorama itself, never by the station. A station does not
  learn who watches it, only the address (its seats count by it).
- **What is kept**: `visitors.tsv` — a visit's start, end, seconds, call,
  address, `-`, and whose waterfall was watched for 10 s or more
  (`wf:OK1HRA=35`: seconds); a visit ends 10 min after its last request.
  `visitors-failed.tsv` — the sign-ins refused: time, address, `-`, what was
  typed, why. Both 0600; at 5 MB one becomes `.1` and the `.1` of before is
  gone, whatever `keep_days` says. `visitor.key` signs the cookies: deleted,
  everybody signs in again.
- Only the manager sees them (`GET /api/admin/visitors`); the card itself says
  what is kept. The telnet port has its own login and is in neither log.

**Who is connected now** (Dan, 2026-12-30: "přidej do panoramy zobrazení
připojených uživatelů - jen aktuálně, ne historii, ta má být dostupná jen
lokálně/managerovi"). A click on **telnet N** or **OPs N** in the top bar opens
a dialog (`#who`, `drawWho`): the callsigns on the page and on the telnet port,
the last to come first, each with the time it came. It is on every page of the
Panorama, for the bar is; asked for only while it is open, then with the page's
own poll.

- `GET /api/online` `{now, login, page: {n, nameless, calls: [[call, since], …]},
  telnet: {…} | null}`, signed in as for the other data. The call and the time,
  nothing more: no address, not whose waterfall somebody watches, nobody who
  has left — that is the log, the manager's. `login` false = nobody signs in,
  no calls to show. At most 500 calls of each.
- A call stands there once, since the first of its browsers or connections came.
  On the page now = a request in the last 90 s (`SKIM_SRV_HERE_S`: a browser
  lets a window out of sight ask only once a minute) or a waterfall watched.
  OPs N counts windows, by 25 s, so the two numbers differ. Signed out = gone at
  once. An update of the Panorama starts the times anew.
- The telnet port takes any word of 3 to 15 letters and digits for a login, so
  one that is no callsign by the sign-in's own check is counted (`nameless`, as
  one still at the prompt is) and never shown: what stands on the public page is
  not a stranger's to write. `OK1HRA-2` stands there as OK1HRA. The port's hello
  and the sign-in's card say that the call is shown.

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
(the skimmer-compare lesson). Per station: could hear, heard, heard alone
and its **uniques** (below); per pair: both, each alone, and the SNR
difference (2 dB bins, −30…+30) on what both heard; by band; by UTC hour;
and the calls (who heard each how often, the 3000 heard most) — the page
puts those on the DXCC map with map.js's own locate (no DXCC table in C).

**Uniques** (Dan, 2026-12-27; `uniq` of the answer, one entry a station): a
call on a band in a mode that this station heard in an event that counts and
none of the others compared heard there in the whole range — not even as a
station not calling CQ, nor at a time that does not count. "Heard alone"
counts how often a station was on air and only one heard it; a unique is the
station the others missed altogether. Per station: how many (`n`), how many
calls the others heard on no band and in no mode at all (`calls`; within the
band and mode asked), by band, and the 500 heard most: call, band, mode, kHz,
the best SNR, how many events, the last one, 1 = another one heard the call
elsewhere. Those heard most stand first, as a call one station heard once may
be a misread one.

The helper reads the range unsorted and sorts it itself (a radix sort by call,
band, mode, second): 2.4 M spots in 1.9 s where SQLite's `ORDER BY` took 3.5 s
without the uniques and passed the 4 s with them (2026-12-27, hra3). A request
takes eight calls (`st=` up to 127 characters; until 2026-12-27 40, so six
stations were refused).

The page's Compare tab: the stations kept (online first), 24 h / 7 days /
30 days, a band, a mode; the table (its **unique** goes to the station's
card); a card a pair (the split alone / both
/ alone, the ΔSNR histogram with its median); the share heard of what it
could hear by band and by UTC hour; a card a station with its uniques (bold =
the others heard the call nowhere); the world — a dot a DXCC on Natural
Earth's land (map50.js), its colour the station that heard most of its
stations, grey a tie, its size how many; by continent. A comparison has a
link: `#compare?st=A,B&hours=168&band=20m&mode=CW`.

**The SNR of the same spots by direction** (Dan, 2026-12-27; `dir` of the
answer, `dirCard`): the world from one QTH of a pair, the other a click away,
in 12 sectors of 30° and rings to 500, 1500, 4000, 8000 km and the far side
(drawn by the square root of the distance: most of what is heard is near). A
cell's colour is the station that has it stronger, in steps of 1, 3 and 6 dB,
grey under 1 dB; its number the median in dB; an outline alone under 3
stations. Beside it the same **by band** (a click: the map of that band alone)
and the three places where each is ahead most (5 stations at least). It shows
what the one histogram a pair cannot: an antenna's lobes, a noisy direction,
the band one QTH is weaker on.

- `dir`: `[call, "20m", pair, n, mean, pair, n, mean …]`, a call on a band,
  the pairs (by their place in `pairs`) that heard it in the same event: how
  many events and the mean difference, dB, the first station of the pair less
  the second. The calls with the most events first, 6000 rows or 900 kB at
  most; `dir_total` says how many there were.
- The page takes a median over the stations, each once (its bands' mean by
  their events), so one heard all day outweighs nobody. A station stands at
  its DXCC's middle, so a big country is one place.
- The SNR is each station's own measure against its own noise: a difference is
  of the whole receiving place, not of the antenna alone.

## The manager

`admin.c`, `web-server/admin.html` + `admin.js`. A manager = a **direct**
connection from an address of `[admin] from` (default this machine only)
**whose Host is an address, `localhost` or the machine's own name** (another
name pointed at 127.0.0.1 is a stranger's page: DNS rebinding) **and** the
manager's password — `manager.c`, the station's own: scrypt in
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
another origin: an SSH tunnel. **There no station's page is served**
(`skim_srv_relay_managers`, 403 "not at the manager's address", 2026-12-29):
until then `http://127.0.0.1:8090/rx/CALL/` was the manager's own origin, and
opening a station's page through the tunnel ran that station's script with the
manager's cookie. So a station is looked at on the public address,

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
refused `full`; it comes back by itself a minute later); the **visitors** —
here now and the visits ended, each with its call, address, time and the
waterfalls watched, and the sign-ins refused ("Visitors" above); the log of
requests by day (its last 2000 lines, a filter); the password changed (every other
session ends). Each action is in the server's log with the manager's
address.

What stays shared on the public origin: a station's page there can read
and write that origin's localStorage (the DX cluster's filters of the
server's page, the azimuthal map's centre) — nothing secret is kept there.
Its script can also reach into the page around its frame. Only a host name of
its own for `/rx/`, or the manager's word before a station's page is shown,
would part them; neither is there.

## Limits

What one stranger may take (audit of 2026-12-29; `limit.h`). An address is an
IPv4 address or an IPv6 /64 (`skim_srv_group`) everywhere.

| Where | Limit | Over it |
| --- | --- | --- |
| `/up`, not signed in | 200 in all, 4 an address, 30 s; a message ≤ 4 KB | refused, closed |
| new calls bound | 5 a day from an address, 200 a day in all | `later` |
| a call that never sent a spot | kept 7 days, not among the offline ones | forgotten |
| versions looked up at GitHub | 4 an address in 10 min | `later` |
| a station's messages beside spots | 2 a second, 300 at once | dropped; 2000 over: closed |
| a station's spots | `spots_per_min`, kept over a reconnect | `rate` |
| a message whose end never comes | 64 KB before the welcome, 1 MB after | closed |
| a peer that does not read | 60 s a station, 30 s a viewer | closed; a viewer loses rows first |
| spots held | 200 000 entries, 20 000 in an answer (the newest) | a new one is not taken until old ones go |
| `/rx/` files kept | 16 MB a station, 64 MB and 5000 in all | a station's not kept; in all: every one dropped, asked again |
| `/rx/` requests waiting | 64 an address, 256 a station, 30 s | 429; after 30 s given up |
| a viewer's messages | 100 a second, 500 at once | closed |
| comparisons running | 2 an address | 429 |
| sign-ins | 10 a minute an address, 300 a minute in all; a body ≤ 256 B | 429; 413 before it is read |
| visits open at once | 5000 | the visitor comes in, the visit is not logged |
| refused sign-ins logged | 30 a minute | not written |
| the log of requests | 10 lines a second, 64 MB a day | not written |
| telnet | above ("Telnet") | dropped |

`/api/spots` and `/api/stations` are made once and shared for a moment (2 s,
0.5 s), so many windows cost as one. WebSocket compression is off (libsoup
unpacks a small packet into any size before a limit sees it): a watched
waterfall costs a station's upload about 14 kB/s instead of 9 (the mock's
20 rows a second, 1200 wide), sound hardly more. What a flood of HTTP costs is
for apache to limit; a telnet login is in no log.

Not there, and only on Dan's word: the manager's approval of a new call. The
first installation that comes with a call gets it, and after **release key**
the next one does.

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
sign-in at the station (they signed in at the server, which logs them:
"Visitors" above).

Two whitelists. The server: GET only, a socket's Origin its own, an address
64 requests waiting (a page is some 50 files, asked at once over HTTP/2), an
answer 20 s and 8 MB at most; a socket handler a
sharing station (`/rx/CALL/ws/waterfall`: one path with both kinds of handler
makes libsoup answer a GET 400, and it takes a path by its beginning — with
`/rx/CALL/ws` that was `/rx/CALL/wspr-palette.js` too, so the WSPR palette
never came until 2026-12-27). The station (`skim_uplink_relay_allowed`): the
page, its static files (.js .css .svg .woff2 .png .bin), status.json,
/api/spots, /api/ft8|js8|wspr|jtty|ohf, /api/visitor (since 2026-12-29 the
server answers it itself), /api/banner,
/banner.img, the Statistics' stats.json, /api/phase_hist, /api/phase,
/api/prop, /api/ncdxf and /api/voacap, the Time signals' /api/time, and the socket /ws/waterfall — never a POST, any
other /api/ or /ws/ (/api/config, /api/log, /api/db, /api/visitors,
/api/inbox), Fast RX (rx.html), link.html.

The **Time signals** (Dan, 2026-12-31: "připrav záložku Time signals v
Panoramě"; docs/TIMESIGNALS.md) are the station's own page, as the other
three. Its hello says `"time":true` when a band of it decodes them; the
server passes that in /api/stations, and only then the page stands in the
rail and among the station's links — most stations have no such band, so it
is left out, not dimmed. A visitor of the Panorama gets what any from outside
does (`coarse`): whole milliseconds, how sure the averaged clock is but no
station's scatter, the ways worked out from the place the station's map gives
outsiders. A station of before says no `time` and refuses /api/time: its page
is not offered. The LF band stands last in the
station's table with the carriers it holds (`TIME=50000,60000,…` among a
band's modes `m`; a Panorama of before leaves the word out). It is no mode
of the comparison: nothing is spotted there, so `state` does not name it.

The **Statistics** came with 2026-12-27 (Dan: "stránka statistik klienta se
vůbec nenačte"): until then the station refused stats.json, and its page
stayed empty without a word. A station of before says no `stats` in its hello
and the server's page says so in its place. They are what a visitor from
outside sees on the station's own page (`stats_public`), and heavy: 24 h =
1.35 MB. So:

- a request says whether its browser takes gzip (`"gz":true`), the station
  passes its page's packed answer as it is (HEAD `"e":"gzip"`, `"u"` = its
  length unpacked) — 87 kB;
- the files of a station's page are kept by the server (`files`, 64 MB in all,
  dropped when the station goes or comes back) and answered with an ETag, 304
  to a browser that has them: opening a station's page again costs its uplink
  its data only;
- of one station 12 requests are asked at once, the rest wait their turn (it
  refuses over 16).

The answers of `/rx/…` may stand in a frame of the server's own page
(`frame-ancestors 'self'`, `X-Frame-Options: SAMEORIGIN`,
`skim_srv_web_harden_rx`) and nowhere else; everything else of the server in
no frame, as before. The two were one origin before it too. `[server] kbps` (0 = none) caps the binary bytes it sends (a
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
a link `#st/CALL/waterfall?listen=HZ&mode=MODE` ("The page": its page opens in
this one, no new tab since 2026-12-27) — the station page gets `#listen=…` and
tunes itself from it (app.js `tuneFromHash`, also a plain link on a station). The station's
status.json `uplink.relay` {viewers, http, dropped}.

## Files

- `src/headless/uplink_proto.{c,h}` — both sides: the key, the signed text,
  the messages built and read.
- `src/headless/uplink.{c,h}` — the station: its own thread, the queue, the
  socket.
- `src/server/` — the server: `clients.c` (keys, sessions), `releases.c`
  (is a version signed), `up_srv.c` (/up), `merge.c` (one stream),
  `srv_web.c` (the page's files, the headers, the log of requests),
  `visits.c` (the visitors' callsigns),
  `telnet.c`, `store.c` (spots.db), `relay.c` (the waterfall through it),
  `admin.c` (the manager),
  `server_main.c`;
  `src/server_q_main.c` = ionospotter-server-q (the comparison).
- Gates: `server-uplink` (one process: spots, sent again after the server
  was away, every refusal, the spot checks, the readers on junk, the relay's
  whitelist, `clients.tsv` of before and who is listed offline), `server-mock` (both programs: ionospotter on the mock source →
  a running server — spots, telnet, the page through the server without
  Settings, /api/config and /api/log refused, a POST refused, the sign-in
  (nothing before it, who may ask, its limits, the logs, off by `login`), who is
  connected now (calls alone, no address, gone once signed out),
  its Statistics plain and packed, a kept file's 304, who may frame what, how
  its bands are set,
  the waterfall's socket through it, another origin refused; the manager —
  never through a proxy, the setup code, a block, the note, the updater's
  buttons; `ionospotter-server-relay-probe` is its browser; needs
  `minisign`, else skipped), `server-page` (node: the page's script over a
  stand-in DOM draws the header — stations, telnet, OPs, the list of who is connected —, the QTHs beside
  the map, their table with the version, those offline and without a filter, the telnet
  address, the pages' addresses and why one cannot be shown, a station's
  bands and extractors, the filter's bands and modes of one QTH, the comparison's uniques
  and SNR by direction), `server-merge`
  (entries: within / beyond the frequency and the time, the digital 50 Hz,
  the counts, expiry), `server-telnet` (the dialect, every station's line,
  not-CQ never, a bad call asked again, 8 an address), `server-compare` (the
  store and the helper on a known case: both, alone, a band one did not
  decode, not-CQ, a gap, the frequency; the ΔSNR bins and by call and band; the uniques; eight
  stations; the walls), `config`
  ([server]).
