# The web page on a public address

Can the skimmer's page (`[status] http_port`, default 8074) be reachable
from the internet? Yes — for watching. Managing it stays on the machine,
behind the manager's password. This file is the rule set and why; it
comes from the audits of 2026-11-19 and 2026-12-03. What the system around
it should do (its own user, a sandbox, a firewall, a proxy) is in README.md,
"Running it on a public address" — the system's job, not the program's.

**A new endpoint keeps these rules**: who may ask it (a viewer, the LAN,
the manager — "What a viewer gets" below), its body's limit judged before
it is read, the Origin and `Sec-Fetch-Site` checks of every POST, no
machine reading or address to `PUBLIC`, no gzip for a manager's answer —
and its row in the table below.

## Who is a manager

A request may manage the skimmer only when all four hold:

1. its address is in `[web] settings_from` (default `127.0.0.1,::1`);
2. no proxy forwarded it — it carries none of `X-Forwarded-For`,
   `Forwarded`, `X-Real-IP`, `Via`;
3. its `Host` is this machine: an IP address, `localhost`, the host name,
   or the host name with `.local`, `.lan`, `.home`, `.localdomain`,
   `.home.arpa` (`src/headless/web.c`, `host_ok`);
4. it carries the manager's session cookie (`skm`, HttpOnly,
   SameSite=Strict, 14 days, HMAC-SHA256 with `<state>/manager.key`) — it
   signed in with the manager's password (`src/headless/manager.c`; Dan,
   2026-12-03).

Everyone else is a viewer. A manager's request another site's page made
(`Sec-Fetch-Site` other than `same-origin`/`none`) is refused — every POST
and the managers' GETs (the LAN search held the main loop 0.8 s for an
`<img>` on any page opened on this machine).

**Why the password** (2026-12-03): rules 1–3 judge the connection, and a
TCP tunnel (`ssh -R`, frp, ngrok's TCP, socat, Docker's userland proxy)
brings every visitor from 127.0.0.1 without a header to tell — the whole
internet was a manager. The password is kept as scrypt (N=2^15, r=8, p=1)
in `<state>/manager.pw` (0600), never in the config. Until one is set, a
setup code (10 characters, in the log and in `manager-setup.code`, 0600)
must come with the first: whoever reads the machine's log or state may set
it, a stranger who found the page first may not. `--set-password` sets it
on the console; a new password makes a new session key (everyone signs in
again), and a running process takes a changed file at once. Wrong
passwords and codes: 5 a minute from one address, 30 in all, then 429.
`POST /api/manager` (login, logout, set) needs rules 1–3 and this page's
Origin; `GET /api/manager` says whether this client may sign in, whether a
password is set and whether it is signed in (the setup code's file only to
one that may).

## The station's PTT

`POST /api/ptt` (S53ZO's pull request #1; Dan, 2026-12-15: "jen v lokální
síti bez loginu") is the one POST that needs no sign-in: the station's
controller — a logger, a sequencer, a script — has no session cookie. It
holds every CW and RTTY decoder while the station transmits, 30 s at most
an over, so the worst a stranger could do with it is hold the decoding.
Instead of the manager's rules it takes, all four (`ptt_refused` in
`src/headless/web.c`, already in the early handler, before the body):

1. an address of the local network — 127.0.0.0/8, ::1, 10.0.0.0/8,
   172.16.0.0/12, 192.168.0.0/16, 169.254.0.0/16, fc00::/7, fe80::/10 —
   fixed in the code (`PTT_LAN`), never `settings_from` or `free_from`,
   whatever they say (a `free_from` opened wide for visitors must not open
   it);
2. no proxy forwarded it (rule 2 above: through one, the address is the
   proxy's);
3. its `Host` is this machine (rule 3 above: DNS rebinding);
4. no other site's page sent it: `Sec-Fetch-Site` same-origin or none, an
   `Origin` only this page's. A browser's cross-site POST with
   `application/json` needs a preflight, which this server never answers;
   one as a form is refused anyway (415).

What these rules cannot tell, as with `free_from`: a TCP tunnel (`ssh -R`,
frp, ngrok's TCP, socat) brings its visitors from 127.0.0.1 without a
header — behind one, anyone can hold the decoding, 30 s an over, and
nothing more: no setting, no data, nothing sent.

The body is 64 bytes at most (413 before it is read) and exactly
`{"tx":true}` or `{"tx":false}`, spaces allowed (400 otherwise). Gate
`headless-mock`: no cookie, another site's Origin and `Sec-Fetch-Site`, a
proxy's header, a foreign Host, a long body, then a whole over held and
released; `hub-mock`: the hub's PTT holds its worker's decoders too. How
the decoders are held (at a block's ingress, the hub's frame flag):
[OPERATIONS.md](OPERATIONS.md), "The station's PTT".

## The board's log

A managed Red Pitaya's agent sends its log here (UDP, agent 0.13;
`src/headless/rp_log.c`, REDPITAYA.md "The board's log on the PC"). The port
is the kernel's choice, bound to this PC's address towards the board only;
nothing is ever answered. A datagram counts only with this run's token (128
random bits, given to the agent over ssh), at most 2 kB is read of one, and
control bytes never reach the file or the log. The lines hold LAN addresses:
they are shown in the manager's Settings → Log alone.

## The shared IQ

`[share]` (2026-12-19, Dan; `docs/SHARE.md`) is not the web server, but it
is a port open to the network: UDP 1024 answers as a Red Pitaya and streams
the received IQ to whoever sends a start — HPSDR Protocol 1 has no sign-in,
and the programs that speak it could not give one. Off by default. What
keeps it to the home network (`src/headless/p1share.c`):

1. **The LAN only, fixed in the code**: a packet from outside 127.0.0.0/8,
   10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16 or 169.254.0.0/16 is not read
   (no discovery answer, no start), whatever `free_from` or `settings_from`
   say; nothing is ever sent to a broadcast, multicast, 0.0.0.0 or our own
   port, and a stream goes back only to the address and port that started
   it, from the address it was sent to.
2. **Amplification is bounded**: a 64-byte start can set off up to
   ~160 Mb/s (8 × 384 kHz), so `[share] clients` (4) programs at once, 2 an
   address, and `mbps` (200 Mb/s, a program on this PC not counted) for all
   of them — a start over any of them is ignored and counted.
3. **A stream stops by itself** when the program is gone: an ICMP
   unreachable or a send error for 10 s, or 5 s without the control words
   of a program that keeps sending them.
4. **Only the program itself stops or changes its stream**: EP2, start and
   stop are matched by address and port; another program's packets change
   nothing of it, and nothing a program sends reaches the radio — its
   receivers are virtual.
5. **The decoders' CPU is not a program's to take**: a receiver off a
   band's centre or rate costs this PC's CPU (the virtual DDC); a new one is
   taken only while the share's thread with all the DDC work stays under
   0.8 of a core and no guard holds a decoder off — else it gets zeros. A
   retune designs nothing (a program sending EP2 381 times a second moves
   two numbers), and the filters and FFT plans are made once at the start.

What these rules cannot tell: a forged start naming a host on the LAN that
drops UDP silently (no ICMP) streams to it until the manager's **Stop**
(Settings → Receiver → Share the IQ, `POST /api/share` `stop=addr:port` —
the manager's, by every rule above) or a new start from that host. On a LAN
you do not trust, allow UDP 1024 only from the programs' PCs in this PC's
firewall. status.json `share` goes to the LAN (the programs' addresses to
the manager only) and is null from outside. Gates `p1-share` (the LAN
table, the limits, ICMP and silence, a foreign stop), `p1-share-e2e`.

## The NTP server

`[ntp]` (2026-12-31, Dan; `docs/NTP.md`) is a second UDP port open to the
network, off by default (`src/headless/ntpd.c`):

1. **Private addresses only, fixed in the code**, IPv4 and IPv6; the rest is
   dropped unread.
2. **It amplifies nothing**: 48 bytes for 48 or more, client questions (mode
   3) alone, no control or monitoring modes.
3. **Limits**: 24 at once and 2 a second an address, 400 a second in all, at
   most 512 addresses remembered; over them silence.
4. **It sets no clock** and reads nothing of a question but its version, its
   poll interval and the stamp it gives back.

status.json `ntp` (without addresses) and `/api/time`'s go to the LAN, the
clients' addresses and the command that gives the right to port 123
(`ntp_grant`: it names the unit) to the manager alone; from outside both are
null or left out. status.json `lf_clock`, the averaged clock for the top bar, is everyone's:
the time of day, from outside to a whole millisecond as in `/api/time`.
status.json `time_near` is everyone's too: the time stations this place has, that
is whether MSF or WWVB is the nearer — a continent, no more.
Gate `ntp`.

## Who must sign in

With `[visitors] login=true` (the default), a viewer that is not **free**
signs in with a callsign before it gets any data. Free is a manager, or a
client whose address is in `[visitors] free_from` (default: the private
networks, loopback, link-local) and that no proxy forwarded — through a
proxy every visitor signs in, the same reason a proxy never makes a
manager. A visitor that has not signed in gets the page itself (HTML, JS,
CSS, fonts, the map's data, so the sign-in form can show) and nothing else:
`status.json`, `stats.json`, `/api/spots`, `/api/wspr`, `/api/ft8`,
`/api/js8`, `/api/jtty`, `/api/ohf`, `/api/time`, `/api/ncdxf`, `/api/voacap`, `/api/prop`,
`/api/extcmp`, `/api/phase`, `/api/phase_hist`, `/api/visitors` and the
database's `/api/db/…` answer 401 `{"error":"login"}`, the waterfall's
socket is closed with "login".

A client from outside — not free in the sense above, signed in or not, and
whether sign-in is on or off — gets no machine readings either: in
`status.json` packets/s, the waterfall's listeners' CPU, CW v4's load
(`v4`), the process's memory (`memory`), the Red Pitaya's load and memory,
its reader's lag and overruns (`lag_ms`, `lag_max_ms`, `ring_ms`, `overruns`)
and the receive buffer's sizes (`rmem_max`, `rmem_want`) are `null` (the
workers' status the hub passes on too), and the shared IQ (`share`, its
programs are the LAN's own) is `null`. In `stats.json` the Red Pitaya's
load (`rp_load`) and the memory's series (`mem_*`, this PC's and the
workers') are `null`, and its `disk` (what IonoSpotter's data takes on the
disk, diskuse.c — added after the public cut, in `web_stats`, only for the
LAN and the manager; Dan, 2026-12-09) and the shared IQ's history
(`share`) are not there at all; the page leaves them out (Dan, 2026-11-20:
how hard the box runs is nobody else's business). `disk` names categories,
never paths (the LAN's viewers get it too). The cut is made by who asks:
every GET hook gets `SkimHdWebWho` — `PUBLIC` (from outside), `LOCAL` (free,
the LAN), `MANAGER` — from web.c, and `status_public` / `stats_public` in
`headless_main.c` cut what a viewer, and further what `PUBLIC`, must not
see; a new machine reading goes behind them. status.json's `viewer`
(`manager` / `lan` / `public`) tells the page which of the three it is —
only for its defaults that cost the station's upload (the CW palette's
CWformer, 50 MB, is on only for the LAN and the manager); it decides
nothing a server answer depends on.

What goes out to everyone signed in all the same, each by Dan's word: the
history's CPU load (`cpu`, `cpu_cw`, `cpu_rtty`, `cpu_helpers`; 2026-12-07:
the public Statistics shows the CPU chart); the history's losses (`lost`,
`rp_ovf`, `digi_drop`, `pipe_drop`, `ft8_skip`, `js8_skip`, `v4_late` and
their totals `pipe_blocks`, `ft8_cycles`, `js8_periods`, `rp_pkts`;
2026-12-09: the Losses table); the status' CPU load (`cpu_pct`,
`cpu_helpers_pct`, `cpu_cw_pct`, `cpu_rtty_pct`, `cpus`) and IQ lost
(`lost_pct`), the workers' as well (2026-12-17: the Workers table showed
"–" from outside); the workers' machines in `stats.json` (`whist.c`: their
load, temperature and losses as this PC's, their memory nulled as this
PC's; 2026-12-21: "nevidim grafy workeru, jsou skryte z verejne ip?"); the
CPU temperature and the thermal guard's temperatures (2026-11-21: the
visitor sees why the guard took bands OFF).

Added after the address rule, so what the manager wrote reaches the visitor
as written: `[feed] address` — the telnet address the header shows —,
published on purpose; `mqtt` — the values of `[mqtt]` topic and topic2 with
their words (Settings → Station → MQTT value, the header shows them): the
manager chose to publish those topics; its `broker`, `state`, `error` and
each value's `topic`, `from`, `msgs`, `refused` only to the manager (the
broker is an address of the LAN). The client only subscribes (MQTT 3.1.1,
QoS 0, no credentials — so no password in the config, which goes into
analysis.db and the datalog), never publishes; a payload is cut to 32
characters, control, bidi and zero-width characters out. `aprsis`,
`sondehub` — the igate's call, state and counts (the call is on aprs.fi
anyway); its server, peer and last error only to the manager. `ohfd_org` —
the call, its state, the dials heartbeats name and the counts (all of it is
on ohfd.org anyway); the directory's address and its last error only to the
manager, the ownership token to nobody (`/api/config` says only whether one
is set). `inbox` (2026-12-24) — the calls the inbox watches, how many
messages it keeps, the newest one's id, time, sender and mode — goes to the
LAN and the manager only, `null` from outside (and through the IonoSpotter
Server's relay, which is outside): a message to the station is the
station's, not the page's; the header's ✉ is drawn from it. `rtty_palette`
— the RTTY palette's settings (`[rtty_palette]`: numbers and switches,
nothing about the machine) —, `offline_text`, `https_port`, the antennas'
names and `access` (the seats taken and the limits) go to everyone the same
way.

The callsign is checked on the server (`src/headless/visitors.c`): 3 to 15
characters of A–Z, 0–9 and `/`, at least one digit and one letter. It comes
back as an HttpOnly, SameSite=Strict cookie `skv=CALL.ISSUED.HMAC` valid 30
days, signed (HMAC-SHA256) with a key made once in the state directory
(`visitor.key`, 0600). A forged, altered or expired cookie is refused; the
skimmer keeps no session table, so a restart signs no one out.

The map in another application's frame (`linkmap.html`) gets no Strict cookie,
so `POST /api/visitor` with `token=1` also returns the same value as `token`
and every data request takes it in the header `X-Sk-Visitor` when there is no
cookie. Another site's script cannot send that header here: it would need a
CORS answer, and none is given.

This is an introduction, not a password: anyone may type any callsign. It
keeps the page from being scraped anonymously and gives the station a log
of who watched.

`POST /api/visitor` is open to viewers (as `POST /api/seat` below, and the
PTT above from the LAN) — it must be, a visitor is not a manager. It still
refuses a page from another origin (the Origin check every POST has), takes
a body of at most 256 bytes (judged by its length before it is read), 10
sign-ins a minute from one address (through a proxy: one address and what
the proxy says it forwarded for), 300 in all, and changes nothing but the
caller's own cookie. At most 5000 visits are kept open at once, 200
frequencies each. A refused sign-in is logged at most 30 times a minute, the
rest only counted, so a script cannot fill the disk.

The logs (state directory, rolled to `.1` at 5 MB each): `visitors.tsv` — a
line a visit: start, end, seconds, call, the connection's address, what a
proxy said it forwarded for (its word, never used for a decision), the
waterfall windows and audio frequencies watched for 10 s or more;
`visitors-failed.tsv` — time, address, forwarded-for, what was typed
(control characters escaped, 32 characters at most), why. The sign-in form
tells the visitor what is logged. Managers read both in Settings → Log
(`/api/visitors`). Since 2026-11-21 (Dan) Statistics lists the visitors
under its table from the same endpoint, by who asks: at home (a manager, an
address in free_from without a proxy) the whole log — addresses, what was
watched, the refusals; from outside, signed in, only the calls of the last
24 h with their start and how long they stayed (no address, nothing
watched); not signed in, 401. The answer at home also carries `top`: every
visit the logs keep, summed a call, the 25 that stayed longest
(`top_json` in visitors.c); the page shows ten, without the station's own
call and its /P forms (`visTopRows` in app.js; Dan, 2026-12-07).

## What a viewer gets

| | viewer | manager |
|---|---|---|
| Status (map, DX cluster, bands), Statistics, Waterfall with audio | yes | yes |
| Settings, the Log in it — in the menu and in the page's HTML | no (cut out on the server) | yes |
| `GET /api/config`, `/api/log`, `/api/spotters`, `/api/skimsrv` (CW Skimmer's band keys from its SkimSrv.ini on this PC — never its [User]), `/api/update` (the running AppImage's path, the update state), `/api/redpitaya` (the managed board: its addresses, what it runs, the agent's status), `/api/goodcalls` (how many good calls the list and the file add, the database's size; `?text=1` the file itself, for the setup's export), `/api/speedtest` (the last connection test: speeds, M-Lab's server town), `/api/ppm` (the clock against the RBN: the pairs and the ppm found), `/api/radios` (the Red Pitayas a broadcast finds on the LAN: their addresses — 1 s on the main loop) | 403 | yes |
| every `POST` (config, import, restart, rollback, DeepCW fetch, `/api/v4bench` (the CW v4 compute check), `/api/update`: check, install, back to the kept version; `/api/redpitaya`: connect, install, uninstall, inputs; `/api/phase`: a phased band's combiner mode, live — the waterfall's Φ, for decoding too; `/api/goodcalls`: the good-calls file's text — the body 1 MB at most, as every manager's POST, the page says so before it sends —, callsigns only taken, or remove=1; `/api/ppm`: the clock's measurement started or stopped — it logs in to the RBN's telnet under `[feed] call`; `/api/share`: `stop=addr:port`, a program's stream of the shared IQ ended; `/api/speedtest`: a connection test with M-Lab's ndt7, one at a time — it reaches the internet, so managers only; `/api/aprsis`: the APRS-IS passcode, `pass=` digits only, taken only when it is the login call's — kept in `<state>/aprsis.pass` (0600), never in the config, never sent back, `remove=1` forgets it; `/api/ohfd_org`: ohfd.org's ownership token, `token=` 8–128 printable characters without a space — kept in `<state>/ohfd_org.token` (0600), never in the config, never sent back, `remove=1` forgets it) | 403 | yes |
| `GET /api/ohf/saved?day=YYYYMMDD` (the OHF messages kept that day: their texts, the files' names and sizes), `/api/ohf/file?path=files/<day>/<name>` (a kept file's bytes) — what strangers sent over the air, kept on this disk (Dan, 2026-12-11: "jen manažer"). The file goes out as `application/octet-stream`, `Content-Disposition: attachment` with its name cut to letters, digits, `.-_`, `Content-Security-Policy: sandbox`, `no-store`; the path must be `files/` + a day of 8 digits + one name without `/` or a leading dot, read inside the OHF directory only (ohf.c `skim_hd_ohf_file`; gate `ohf-product`: `../` refused). The file's name the sender gave is never a path here: it is saved as `HHMMSS-<sender>-<name, cut as above>` | 403 | yes |
| `GET /api/panorama` (is this station shared on an IonoSpotter Panorama, may the page ask, and the messages that would go — SERVER.md "Asking"; no key or signature in them) | 403 | yes |
| `POST /api/panorama` (`answer=later` or `no`: kept in the state dir; sharing itself is `[server]` in the config) | 403 | yes |
| `GET /api/inbox?after=ID&limit=N` (the station's messages, `[inbox]`: what JS8 and OHF carried for the calls it watches — texts as they came over the air, the senders, frequencies; a kept OHF file's path only in the manager's answer, the LAN gets `"file":true`; not gzipped) — Dan, 2026-12-24: "lokálně nebo po zalogování managerem". Only from the LAN (an address in `free_from`, no proxy — `client_local`) or the manager, `host_ok` (DNS rebinding: another site's name pointed at this machine cannot read it), never for another site's page (`Sec-Fetch-Site`) | 403 — from outside, signed in or not; the LAN: yes | yes |
| `POST /api/inbox` (`delete=<id>` one message, `clear=1` all of them — for everyone; reading changes nothing on the server: what a browser has shown it remembers itself, localStorage `skinbox`) | 403 | yes |
| `POST /api/visitor` (sign in with a call, sign out) | yes (same origin) | yes |
| `GET /api/link/view` (the layers and filters a manager's map has, for the map in a frame; no watched calls) | yes (from outside: once signed in) | yes |
| `POST /api/link/view` (keeps them: a JSON object, 8 kB at most) | 403 | yes |
| `POST /api/seat` (`leave=<id>`: a window closed, its seat given back — the page's beacon; only a seat of the same address and id, never one holding a waterfall socket) | yes (same origin, 256 B) | yes |
| `GET /api/banner` (the page's words, `[page] banner_text`, and whether a picture is uploaded), `GET /banner.img` (that picture, else the built-in block diagram) | yes — before signing in too: the sign-in shows them | yes |
| `POST /api/banner` (upload the page's picture: PNG, JPEG, WebP or GIF by its first bytes, never SVG — it could carry a script on this origin —, 4 MB at most; `?remove=1`) | 403 | yes |
| `/api/visitors` (the visitors' log) | from outside: the last 24 h's calls, start and length only (signed in); from the LAN (free_from): whole | yes |
| `status.json` | without addresses, file paths and the `SKIM_*` values; from outside also without packets/s, the listeners' CPU, CW v4's load, the memory, the Red Pitaya's load and memory, the receive buffer's sizes and the shared IQ (the CPU load and IQ lost included since 2026-12-17) | whole |
| `stats.json` | yes (from outside: once signed in, without the Red Pitaya's load, the memory (this PC's and the workers'), the disk and the shared IQ's history; the CPU load's history included since 2026-12-07, the losses since 2026-12-09, the workers' load, temperature and losses since 2026-12-21; what the igate sent, by the day, for everyone as `status.json`'s counts, and the last messages to APRS-IS, SondeHub and ohfd.org as they were sent — an APRS message's text only at home) | yes |
| `/api/spots`, `/api/wspr` (the WSPR stations of 24 h: calls and locators heard on the air), `/api/ft8` (the FT8/FT4 messages of 15 min as heard on the air — calls, locators, reports; the page escapes them), `/api/js8` (the JS8 frames of 15 min, raw), `/api/jtty` (the JTTY messages of 15 min), `/api/phase` (a phased band's line: one number a channel, the mode — no address, no machine reading), `/api/phase_hist` (its history: the same numbers by the minute), `/api/ohf` (the OHF bursts kept, 2 h: who, the frequency, SNR, the kind and size of what was sent — never its text nor a file's name, which only a manager's answer carries, not gzipped), `/api/ncdxf` (how strong the NCDXF beacons were, `docs/NCDXF.md`; of the station's place only the distances in hundreds of km and the bearings from the middle of its 4-character square, the same for everyone; at most 2000 buckets; `?now=1` = every beacon's last turn, `?scope=` = what the detector saw of one slot: a beacon's arrival in whole milliseconds, 300 km each, no finer than the square), `/api/time` (the long-wave time signals, `docs/TIMESIGNALS.md`: each station's state, its clock and how late its second is; `{"on":false}` with none decoded. From outside every time is a whole millisecond, no standard error, nothing of how far apart a station's two antennas bring a second, and the distances are from the map's centre as outsiders have it: microseconds from several transmitters would say where the station stands; the averaged clock the same, with how sure it is to 10 µs (its scatter and the receiver's delay: no place in it), but never what each station says against it (`avg.says`: microseconds with the true way taken off); `?minute=1` = the symbols of the minute as they are read, no time in it, the same for everyone; the NTP server's state never. `?scope=` = what one decoder sees, a station's own signal from its own second on, and how far its transmitter is, from outside by that same centre of the map), `/api/prop` (a band's openings: counts, medians and indices of spots heard — nothing of the machine), `/api/extcmp` (the extractors against the RBN, hour by hour: each extractor's episode counts by band — confirmed, held, bust — and the RBN link's state; nothing of the machine; 404 while no shadow extractor runs), `/api/voacap` (the VOACAP prediction: REL/SNR/MUF numbers a DXCC, band and hour, the DXCCs' map points, the month and SSN — nothing of this station's place but what the prediction itself is; the page works out distance and bearing from the centre it already has), `/ws/waterfall`, `/ws/fastrx` (a fast receiver, `docs/FASTRX.md`: admitted as the waterfall — origin, sign-in, seat, sockets an address — then `[fastrx] access`, default the LAN and the manager; it tunes the board's own receiver, never the operator's radio) | yes (from outside free_from: once signed in) | yes |
| `extractors.html`, `extractors.js` (the extractors compared against the RBN, 2026-12-13: a page of the GResource with no data of its own — it asks `/api/extcmp` with the tab's seat, as the main page does; a 401 or 429 there sends the visitor to the main page). While a shadow extractor runs, the program itself logs in to the RBN's telnet feed (telnet.reversebeacon.net:7000) under `[feed] call` and only reads | yes (the page; its data as `/api/extcmp`) | yes |

The station's locator goes to a viewer as its square only — the first four
characters (JN18), in `status.json` and `/api/spots` (and `status.json`'s
`wspr` and `pskreporter` blocks, for a manager too: the Settings form has
the whole one): a six-character locator is a few kilometres, nearly an
address. A manager gets it whole there too. The map's centre goes apart, as
numbers (`/api/spots` `centre`, 2026-11-28 at Dan's request — a map on the
square's centre sat up to ~70 km off the station): the locator whole to a
manager and the LAN, from outside the centre of its cell of 3 × 3 subsquares
(15' × 7.5', ~18 × 14 km at 50° N; at most ~8 km off). The map is right to a
few pixels, and neither the page nor its data say the subsquare.

Each answer carries a Content-Security-Policy (the page's own scripts,
styles, fonts; sockets to the `Host` asked for only; no framing; and
`'wasm-unsafe-eval'` since 2026-12-24, for the CW palette's CWformer: it
lets the page compile WebAssembly — ONNX Runtime Web's, our own file under
`web/cwformer/vendor/`, pinned by sha256 — never eval a string, and every
script still comes from `'self'`; the server's page has none of it),
`X-Frame-Options: DENY`, `X-Content-Type-Options: nosniff` and
`Referrer-Policy: no-referrer`. (What a stranger may take of a Panorama, and why its manager's address
serves no station's page: [SERVER.md](SERVER.md), "Limits" and "The manager".
Seen through an IonoSpotter Panorama, a
station's page stands in a frame of the server's own page, under the server's
headers: `frame-ancestors 'self'` for `/rx/` alone — [SERVER.md](SERVER.md),
"The waterfall through the server", with the whitelist of what passes.) Two
answers may be framed, by the pages named and no other: `linkmap.html` (the map in an application's frame: no settings;
its visitor signs in there with a call, below) and `link.html`, the bridge of the link to another web application
(`[link] origins`, off by default — [LINK.md](LINK.md)); it goes out with
`frame-ancestors <those origins>` and without `X-Frame-Options`, which knows
no list. The bridge has no settings and no sign-in on it, and it hands a
listed page only what the spotter's own page would show that browser: its
requests are the spotter's ordinary `/api/spots` and `status.json`, with the
sign-in, the seats and the cuts of this page. `GET /api/link` (the listed
origins, the application to open) is for everyone — the bridge's header says
the same. With `origins = *` any page a visitor has open can frame the
bridge and read that browser's spots; the page itself stays unframable. The
waterfall's WebSocket refuses a page from another origin. How many watch
from outside is the seats ([access] users, per_ip — Measure the connection
fills them; 8 waterfall viewers in the code until 2026-12-09), 3 sockets a
seat (`WS_PER_WINDOW` × per_ip) from one address outside free_from.
Listeners: each one's demodulator runs on its band's audio thread (never the
IQ source's: a listener delays only its own sound, a block older than 2 s is
dropped), and one more comes only while the measured load leaves room — that
thread under half a core, all of them under a quarter of the CPUs
(waterfall.c `skim_wf_audio_room`; 4 at most until 2026-12-09); status.json
`waterfall_audio_cpu` (not public — a machine reading),
`waterfall_audio_dropped`. Gates `waterfall`, `wf-listen`.

## What one client may hold

(2026-12-03; `web.c`, `rbn_feed.c`, `discovery.c`)

- **Seats** (`[access]`, 2026-12-04, Dan): a window of the page from
  outside free_from (the manager and the LAN are never counted) holds a
  seat — its id from the page (`X-Sk-Seat`, `?seat=` on the waterfall's
  socket; letters, digits, `-`, `_`, 40 at most; none = one for the
  address), counted under the address and a proxy's word. `per_ip` (1)
  windows an address, `users` (20) in all, `max_min` (0 = no limit)
  minutes each, `busy_min` (5) while every seat is taken and someone was
  refused in the last 30 s — the oldest seat first, one at a time. A seat
  not asked for 30 s is free; a socket keeps it. A refused window gets
  429 `{"error":"seat","why":"ip"|"full"|"time",…}` (a socket closes with
  `seat:<why>`) and the page explains why, with the project's link; a
  seat whose time ran out is told so for an hour, the page comes back as
  a new window on a click. 4096 seats at most. An id is the page's word
  only: a client that makes up ids gets no more than per_ip from its
  address — a proxy's word splits that, as for the waterfall's sockets.
  `[access] enabled` (default on; the tile's switch) off = no seats at
  all, the numbers kept. The page's side: app.js's wrapped `fetch` sends
  the id (`X-Sk-Seat`, kept in sessionStorage `skseat`, so a window keeps
  it over a reload), a `pagehide` beacon gives it back (`POST /api/seat
  leave=`), and the `#access` card asks again every 15 s ("time": only on
  a click). status.json `access` = the seats taken and the limits. Gate
  `visitors` (its seats part; the clock moved by
  `skim_hd_web_access_skew`).

- **Bodies** are judged by their length before they are read (libsoup's
  early handler): `/api/visitor` and `/api/seat` 256 B, `/api/ptt` 64 B,
  `/api/manager` 1 kB, `/api/banner` 4 MB, a manager's other POSTs 1 MB,
  everything else none; a body without a length (chunked) is refused
  (411); a POST other than those four open ones (visitor, seat, manager,
  ptt — the PTT by its own rules above) from a client that is not the
  signed-in manager is refused before its body. The audit sent 1.5 GB to
  `/api/visitor` and the process grew by 2.5 GB.
- **Connections** are accepted by `web.c`, not libsoup's listener: 1024 at
  once, 24 from one address (loopback has no limit: a proxy on this
  machine limits its own); a request must be read whole within 15 s and
  answered within 120 s — the waterfall's socket excepted (half-open
  connections were kept for ever). The listen backlog is 128.
- **The telnet feed**: 64 clients, 8 from one address (loopback: no
  limit — the RBN Aggregator), a line of 512 B at most, a call within
  60 s (500 MB without a line break grew the process by 500 MB).
- **Discovery** (UDP 8075) answers the private networks only (10/8,
  172.16/12, 192.168/16, loopback, link-local, 100.64/10): 14 bytes asked,
  up to 8 kB answered — a reflector for anyone's flood, with the radio's
  address and the host's name.

The Red Pitaya's root password (`POST /api/redpitaya` action=connect) is
the one secret a form carries: it is typed once, used for one ssh run that
puts the skimmer's own key on the board, and never stored — the job keeps
a copy only until that run ends (then wiped), ssh gets it from its askpass
(this binary, over a 0600 unix socket checked for this user), never in
argv, the environment or a file. It crosses the LAN in plain HTTP like the
rest of a manager's form; type it at the machine or through the SSH tunnel
below when that matters. After that only the key (`<state>/rp/`, 0600)
reaches the board.

## The database

The spot database (`[db]`, docs/SPOTDB.md) is searched from the page —
by anyone who may see the spots — so it is the one place where a
visitor's words reach a query. What keeps it narrow, in layers:

- **Not in this process.** `web.c` never opens the database and never
  holds SQL. `GET /api/db/<what>` goes to `ionospotter-dbq`, a helper of
  its own (two: the public one and the manager's), over a pipe: one line
  out, one line of JSON back. A bug in SQLite or in a query reaches the
  helper's walls, not the web server, the config, the manager's password
  or the radio.
- **The helper's walls** (`src/headless/sandbox.c`, entered after it
  opened its files and before its first question): no new privileges, no
  core dump, 512 MB, no new process, 64 fds; **Landlock** — it may read
  `spots.db` and its WAL (the manager's also `analysis.db`) and write
  their `-shm` index, nothing else on the disk (the public helper cannot
  open analysis.db, the state dir or the home — gate `dbq`); **seccomp**
  — a short list of system calls, anything else EPERM, and execve,
  socket, connect, fork/clone, ptrace, kill … kill it (gate `dbq`: a
  socket and an exec end it with SIGSYS). A kernel without Landlock or an
  architecture without the list: it runs with what it has and its log
  line says so.
- **Read-only** twice: `mode=ro` and `query_only`; DEFENSIVE, no
  extension loading, no triggers or views, untrusted schema, tight
  `sqlite3_limit`s.
- **No SQL from outside.** A question is a verb from a fixed list and
  typed parameters (`VERB key=value …`, values of A-Z a-z 0-9 / * . _ -
  only, ≤ 40, a line ≤ 1024 B — checked in ionospotter's `web_db`, again
  in the helper); every statement is a constant, every value bound. A
  call pattern is a whole call or a prefix with one trailing `*` — from
  outside two characters at least before it (no scan of everything),
  turned into an index range. No call at all (the page's `*` alone) is
  the newest rows of a band, mode, continent, time or SNR range — newest first,
  ≤ 200, under the same time limit. `summary` (SUMMARY) takes the same
  filters and answers counts, not rows — by band × mode (≤ 128), the 24
  hours of the day, a series of ≤ 20 000 buckets: a band, mode and time
  from the hourly aggregate, anything more from the rows, which it stops
  reading 0.7 s before the limit and says how far back it read (`partial`)
  — so a scan of every spot ends in time and answers what it read.
- **Bounded work.** A query runs ≤ 2.5 s (SQLite's progress handler), an
  answer ≤ 2 MB, a page ≤ 200 rows (the manager 1000); a helper that
  hangs 5 s is killed and started again (≤ 5 a minute); 16 questions
  queue an instance, more are 503 at once. The main loop never waits:
  the request is paused (`SkimHdWebDefer`) and answered from the
  helper's thread.
- **Who and how often.** The same gate as the spots (sign-in, a seat);
  then a minute's questions an address — 20 from outside, 240 on the
  LAN — one at a time from outside (4 at home), and 240 a minute from
  outside in all; 429 with the reason. `spot`, `config`, `configs`,
  `events`, `candidates` (the decoder's context and refusals, the config's
  text and history) are
  the signed-in manager's only, never for another site's page.
- **What a visitor gets** is what the DX cluster already shows: time,
  frequency, call, mode, SNR, speed, band, source, the message, Φ dB.
  Paths, the decoder's internals and the config stay with the manager;
  status.json's `db.path` is stripped for viewers (`*path` keys).
- **The page's side** (2026-12-06): the field is checked as the helper
  checks it (`callOk` in dbsearch.js) before anything is asked; what was
  typed reaches only `URLSearchParams`, and every answer comes back
  through `esc()` or `textContent` — the charts' tips too. The last
  question kept for a reload (sessionStorage `skdbs`) passes the same
  check, and a band, mode or time only if it is one of the form's own
  options. **A shared search** (2026-12-16, Dan: the results' *share*):
  the page reads `#search?call=…&band=…` from its own address — anyone can
  make such a link and send it — through those same checks (`fill()` in
  dbsearch.js: ≤ 400 characters, each value ≤ 16, into the form fields'
  `.value` only, the sort only a column the table has); a link that fails
  them searches nothing. It asks nothing a typed search could not, under
  the same sign-in, seat and question limits, and the address bar is
  cleaned once it is read.

## HTTPS (2026-12-08, Dan)

`[status] https_port` (default 8443, 0 = off) serves the same page over
TLS on a second port: the same `SkimHdWeb`, the same handlers and every rule
above — a connection on it counts against the same limits (`incoming()` in
web.c), the handshake must end within CONN_HEAD_S like a request's head
(conn_sweep cuts it), then libsoup takes the TLS stream as it takes a plain
one. TLS changes nobody's role: a manager is still judged by address, proxy
headers, Host and the password; the cookies are the same (not `Secure`, so
the http port keeps working). The certificate is the manager's PEM pair
(`https_cert`, `https_key`) or a self-signed one made once with openssl into
`<state>/tls/` (EC P-256, the key 0600, this machine's addresses as
subjectAltName; `src/headless/tls_cert.c`); its SHA-256 goes to the log so a
browser's warning can be checked against it. Why at all: a browser gives
an AudioWorklet (Fast RX's sound) only to a secure context, and http:// on a
LAN address is not one; Fast RX opened from an http page goes to the https
port by itself. Forwarding it to the internet: the same as 8074 — a proxy
with a real certificate in front is still the better way.

It needs GIO's TLS backend, glib-networking (`packaging/install.sh`
installs it, with openssl for the self-signed pair); without it, or with a
certificate that does not load, the log says why and the page is served
over http alone. A port equal to `http_port` is off too. Gate `https`
(a self-signed certificate made once and kept, one's own PEM pair, off at
0).

## Compression

`web.c` packs answers with gzip (2026-12-06; `gzip_body`, `serve_gzip`)
when the client asks for it and the body is ≥ 1 kB: the data a viewer may
see (status.json, stats.json, /api/spots and the other public GETs), the
public database answers and the page's own files (packed once each, the
manager's index.html apart from the others'). **Never a manager's
endpoint** (/api/config, /api/log, /api/update, … and the database's
manager-only questions): a compressed answer holding a secret beside text
an attacker can put into it leaks the secret by its length (BREACH) — keep
a new manager endpoint out of it. Every answer that may be packed carries
`Vary: Accept-Encoding`. No brotli: browsers ask for it over HTTPS only,
and a proxy in front (Caddy's `encode`) can add it there.

## Publishing it

- **Forward the port directly** (router → this machine's 8074). The
  skimmer then sees each visitor's own address, and they are viewers.
- **A reverse proxy is fine as long as it sends `X-Forwarded-For`** — Caddy
  and Apache's `mod_proxy` do by default; **nginx does not**: add
  `proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;` and
  `proxy_set_header Host $host;` (the waterfall's socket compares the page's
  origin with the Host), and for the socket `proxy_http_version 1.1;` with
  the `Upgrade` and `Connection` headers. The skimmer then treats every
  request through it as a viewer, the manager's own included. Manage the
  skimmer on the machine itself, or through an SSH tunnel: `ssh -L
  8074:127.0.0.1:8074 <host>`, then `http://localhost:8074/`.
- **A proxy that strips those headers** would make every visitor
  127.0.0.1 — a manager. Do not run one.
- Never put a public network in `settings_from`.
- The skimmer's own TLS (`[status] https_port`, "HTTPS" above) has a
  self-signed certificate unless the manager gives one: for `https://` on
  the internet a proxy with a real certificate does it better (with the
  headers above), and the page's socket follows (`wss:`).
- **Never a TCP tunnel** (`ssh -R`, frp, ngrok's TCP, socat, Docker's
  userland proxy on 127.0.0.1): every visitor comes from 127.0.0.1, an
  address that may manage — only the password stands then.

## What the audit of 2026-12-03 found (all fixed)

Tested on a mock instance from an address outside free_from:

- **Bodies read whole before any check**: 1.5 GB to `/api/visitor` →
  +2.5 GB resident. Now refused from their length (above).
- **The telnet feed kept a line without end**: 500 MB → +510 MB, no client
  limit, no login timeout.
- **Discovery answered the internet** (amplification ~43×, the radio's
  address).
- **Half-open connections kept for ever** (1100 held over 70 s).
- **A manager by address only**: a TCP tunnel made everyone one; any page
  open on this machine could make the costly managers' GETs. Now the
  password and `Sec-Fetch-Site`.
- **Anyone who typed a call could take every waterfall seat**, sign in
  without limit and grow the visits table without bound.
- **`status.json`'s rules named the keys of their day**: a new key with an
  address, an IPv6 address or a LAN name (`.local`) would have gone out.
  Now any key ending in host/addr/dir, IPv6 and LAN names too.
- **The error answers were not JSON** with a non-ASCII reason
  (`g_strescape` → octal escapes).
- **The updater ran a downloaded AppImage (`--version`) on the strength of
  the digest GitHub publishes** — whoever could publish a release could run
  anything on every IonoSpotter. Now a minisign signature with a key built
  in, checked before the file is ever run.
- **The libraries facing the network were frozen in the AppImage** (GLib,
  libsoup, curl, OpenSSL from the build's Debian 12): now the system's
  (what stays bundled and why: OPERATIONS.md "Building").
- **The ssh host** could have been read as an option (`--` now; a
  leading `-` refused).
- **The service ran as the user** (with its SSH/GPG keys and GitHub
  token): README.md now describes its own user, a sandbox and a firewall.

Not changed, on purpose: the Red Pitaya's root key stays with the program
(Settings → Receiver → Red Pitaya needs it); the spots, the statistics and the
waterfall stay public by nature.

## What the audit of 2026-11-19 found (all fixed)

- **DNS rebinding.** A site whose name resolves to 127.0.0.1, open in a
  browser on the skimmer's machine, was "this page" to the Origin check
  (its Origin matched its own Host) from a local address — it could change
  and restart the config. Fixed by the Host rule (3).
- **A reverse proxy on the same machine** made every visitor 127.0.0.1, a
  manager. Fixed by rule (2).
- **The config, the log and the LAN search were open to all.** The config
  shows the network's layout, the log the machine's paths; the LAN search
  holds the main loop 0.8 s per call — repeated from outside, it stalls the
  skimmer. Now 403 for viewers.
- **`status.json` told about the LAN and the machine**: the radio's
  address (also inside the status text), the peers' and workers'
  addresses, file paths with the user's name, the environment switches.
  Viewers get it without them (`status_public` in `headless_main.c`).
- **A peer's feed could put markup on the page**: a spot's mode was taken
  as written and shown as HTML. The skimmer keeps letters and digits only;
  the page escapes calls, modes and countries everywhere they are shown.
- **`stats.json` was computed afresh for every request** — up to two years
  of rings each time. The same question within 20 s now gets the same
  answer.

Not changed, on purpose: the spots, the statistics and the waterfall are
public by nature; the waterfall and its audio cost CPU (about 0.3 % of a
core a band, ~1–2 % a listener) and are capped by the seats and the
listeners' measured load above.
