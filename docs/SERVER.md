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

- a visitor of the server signs in with nothing — his address and what he
  did are logged;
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
   an amateur band, a mode of the list, at most so many spots a minute and
   mode, a message of bounded length — anything else is dropped and counted
   on its station.

## The uplink protocol (version 1)

One WebSocket per station, opened by the station (outbound — NAT is fine):
`wss://<server>/up`, subprotocol `ionospotter-up.1`. Text messages are one
JSON object each with a type `t`; binary messages are the waterfall relay
(phase 5: `u32 channel` LE, then the channel's bytes). A text message is at
most 4096 bytes; a longer one closes the socket.

```
S → C  {"t":"challenge","proto":1,"nonce":"<base64 32 B>","server":"<name>"}
C → S  {"t":"hello","proto":1,"call":"OK1HRA","version":"0.12.4","build":"",
        "loc":"JO60","sess":"<base64 12 B>","pk":"<base64 32 B>",
        "sig":"<base64 64 B>","wf":false,"name":"<free text ≤ 40>"}
S → C  {"t":"welcome","ack":N}   |   {"t":"refused","why":"…","text":"…"}
C → S  {"t":"spot","s":N,"ts":unix,"call":…,"mode":…,"hz":…,"snr":…,
        "wpm":…,"nocq":true?,"msg":"…"?,"ph":dB?,"how":"mrc"?}
C → S  {"t":"state","ts":unix,"on":["20m:CW","20m:FT8",…],
        "bands":[{"b":"20m","lo":14000000,"hi":14096000},…]}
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
- `state` comes at the hello and every minute: which band × mode decodes now
  (a paused, scheduled-off or guarded one is not listed). The comparison
  counts a station only in the minutes it was decoding that band and mode.
- `why` of a refusal: `proto`, `version` (not a release), `dev` (a build
  with a suffix), `call` (no or an invalid call), `key` (the call is bound to
  another key), `sig` (the signature does not hold), `blocked`, `full`,
  `later` (the release check could not answer now).
  The client waits a minute after `full` and `later`, an hour after any other (its
  status says why), 5 s → 60 s after a dropped socket.

## The station's side

`[server]` in headless.ini (Settings → Spots out → IonoSpotter Server):
`enabled`, `url` (`wss://host/up`), `name` (≤ 40 characters, shown
there). `[feed] server` = the modes that go (Where the spots go; every mode
by default). What goes: every spot `spot_log_add` sees — this spotter's,
its workers', the stations heard not calling CQ (marked `nocq`) — never a
peer's (another station: it uploads its own). Every 30 s the band × mode
list that decodes (`prop_on`: a guard, a schedule, the receiver offline
take a band out). status.json `uplink`; its `url` and `fingerprint` go to
the manager only.

## The server

`ionospotter-server [--config FILE] [--state DIR]`; the config defaults to
`$CONFIGURATION_DIRECTORY/server.ini` (systemd) or
`~/.config/ionospotter-server/server.ini`, written with its defaults on the
first start (then exit 2: `[server] host` must be set). The state:
`$STATE_DIRECTORY` or `~/.local/state/ionospotter-server` — `clients.tsv`
(each call's key, blocked), `sessions.tsv` (each session's last spot, so a
restart does not take a station's 2 h again), `releases.txt` (the versions
found signed).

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
(the server's name and the stations online: call, locator, name, version,
since, spots, dropped, what decodes, `spots30` = the entries it spotted in
30 min) and `/api/spots` (`?minutes=` 1–120: the merged entries, below).

```
[page]
locator = JO60               ; the map's centre (4 or 6 characters)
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

## One station, many spotters

`merge.c`: a spot joins the entry of the same call, band and mode while its
frequency is within 300 Hz (CW, RTTY) or 50 Hz (the digital modes: dial +
audio) of the entry's and it came within 10 min of the entry's newest; an
entry keeps each spotter once, at its newest spot, and goes 2 h after its
newest. `/api/spots` gives an entry as the station's spot (its first
spotter's numbers, `src` = that spotter, `t` = the newest) with `n` and
`reporters` [{src, t, khz, snr, speed, phase, how, nocq}].

## The page

`web-server/` (index.html, server-app.js, server.css) beside the station's
own `app.css`, `map.js`, `cont.js`, `dxc.js` and the map's data — one copy
of each in the tree, built into the server (`server.gresource.xml`). The
header lists the stations online (a chip each: call, square, name; its tip
the version, since when, what it decodes) and a bar each: the stations it
spotted in 30 min. A click on a chip or a bar shows only its spots, again
every station's. The map and the DX cluster are the station page's, the DX
cluster in its server mode (`Dxc.setServer`): From = the station, on at a
first look; its filter lists the stations; an entry several stations heard
carries "+N" — a click opens the palette of each one's time, frequency,
SNR, WPM and Φ, the loudest first. No speaker yet (the waterfall through
the server is phase 5).

Visitors sign in with nothing: each is logged in
`<state>/access-YYYYMMDD.tsv` (UTC: time, address, method, path, status,
browser cut to 120) — a page and a socket each time, an `/api/…` answer
once an address and path in 10 min; 0600, kept `keep_days`. The page
shows no address. Every answer: `Content-Security-Policy` (self only,
`frame-ancestors 'none'`), `X-Frame-Options: DENY`, `nosniff`,
`Referrer-Policy: no-referrer`.

## Files

- `src/headless/uplink_proto.{c,h}` — both sides: the key, the signed text,
  the messages built and read.
- `src/headless/uplink.{c,h}` — the station: its own thread, the queue, the
  socket.
- `src/server/` — the server: `clients.c` (keys, sessions), `releases.c`
  (is a version signed), `up_srv.c` (/up), `merge.c` (one stream),
  `srv_web.c` (the page's files, the headers, the visitors' log),
  `server_main.c`.
- Gates: `server-uplink` (one process: spots, sent again after the server
  was away, every refusal, the spot checks, the readers on junk),
  `server-mock` (both programs: ionospotter on the mock source → a running
  server; needs `minisign`, else skipped), `server-merge` (entries:
  within / beyond the frequency and the time, the digital 50 Hz, the counts,
  expiry), `server-telnet` (the dialect, every station's line, not-CQ
  never, a bad call asked again, 8 an address), `config` ([server]).
