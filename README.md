# IonoSpotter — listens to the HF bands and reports who it hears

IonoSpotter listens to the HF bands and reports who it hears, the way
VE3NEA's legendary CW Skimmer Server does (TNX!) — but on Linux and in more
modes than CW. A **Red Pitaya** SDR and an ordinary Linux PC listen to up to
sixteen bands at once, around the clock; IonoSpotter decodes **CW, RTTY and
the digital modes** (FT8, JS8, WSPR and more) and sends the spots to its own
**telnet DX cluster feed**, the **Reverse Beacon Network** and **PSK
Reporter**. Everything is seen and set from its own **web page**: a map, a
DX cluster, a live waterfall you can listen to, statistics and the settings.
With two antennas it can **phase** them, and it measures on each band
whether that pays. No Windows, no GPU, no cloud.

> ### [The project's page →](https://ok1hra.github.io/ionospotter) · [Web interface manual →](docs/MANUAL.md)
>
> The page shows the key features at a glance, each with a screenshot from
> live air; the manual explains every tab — Status, Waterfall, Statistics,
> Settings — with screenshots from a live station.

*IonoSpotter was called Skimmer for Linux (`skimmer-headless`) until v0.9.3;
it was renamed in v0.10.0, December 2026 — see the release notes.*

## Contents

- [Highlights](#highlights)
- [What you need](#what-you-need)
- [Quick start](#quick-start)
- [Limits](#limits)
- [The web page](#the-web-page)
- [What it does](#what-it-does)
- [How it works](#how-it-works)
- [Install](#install) · [Updates](#updates)
- [Run](#run) · [First start](#first-start) · [As a service](#as-a-service) · [DeepCW](#deepcw)
- [Running it on a public address](#running-it-on-a-public-address)
- [The IonoSpotter Panorama](#the-ionospotter-panorama): many stations as one stream
- [Reference](#reference): spot archive, callsign filter, the station's PTT, the NTP server, the shared IQ, data for development, feed gate, tools, files, environment variables
- [Build](#build) · [Making a release](#making-a-release)
- [Credits](#credits) · [Licence](#licence)

## Highlights

- **Every signal on the band, in many modes.** The way a skimmer does,
  it decodes every station across each band it receives, not one
  frequency at a time: CW and RTTY with its own decoders, FT8, FT4, JS8,
  WSPR and JTTY with the WSJT-X and JS8Call decoders built in, OHF with
  open-hf-2800's receiver ported to C — all from
  the same receiver, no extra radio.
- **CW decoders tuned on live air.** **v3.1** (the default) is a classical
  decoder with a weak-signal path and a call reader that confirms
  MASTER.SCP calls in the audio, with precision rules against busts; low
  hardware needs. **v4.1 DeepCW** is e04's DeepCW v2 neural network on the
  CPU, built in, with an evidence extractor: 3–5 dB deeper than v3 and far
  better in fading, for about three times its CPU. The setup guide
  recommends it for a new spotter.
- **The Red Pitaya, managed.** A STEMlab 122.88-16 SDR, a STEMlab 125-14
  (Zynq-7010 or 7020) or a TRX-duo (Red Pitaya-compatible); the board's own
  HPSDR receiver (Pavel Demin's `sdr_receiver_hpsdr`) is enough to start.
  IonoSpotter can install its own agent and its own bitstream on the board
  from the web page: 24 slots on a 122.88-16 or a 125-14 Z7020, 8 on a
  125-14 or a TRX-duo, each band its own antenna input, frequency and rate
  (48–384 kHz), the ADC's peaks and clips in the statistics.
- **Two antennas, phased.** A band can be received from IN1 and IN2 at once
  and combined station by station; the page measures what it gives and
  says after a week whether it pays on each band.
- **More bands than receivers.** Sets of bands take turns by the clock or
  the sun, so a board of 8 receivers hears the high bands by day and the
  low ones at night; the RBN Aggregator's .ini rotation can be imported.
- **Conditions by the band's own history.** Every opening of a band (a day
  band's until an hour after sunset, a night band's until an hour after
  sunrise) is ranked against its last 30 — each mode on its own, weighted
  by the stations it usually hears — then
  placed among all bands' openings of 30 days, so poor and excellent are the
  worst and the best fifth; shown as a short bar in the bands' table, with
  its 60-day trend a click away.
- **The world's beacons, measured.** The eighteen NCDXF / IARU beacons are
  followed on every band that holds their frequency, far below what can be
  copied: how strong each part of the world arrived and with how little
  power, hour by hour for two years — on the map, in the band's conditions,
  and with a palette that shows how they are found.
- **A web receiver.** An azimuthal map with grayline, heat map and VOACAP
  prediction; the bands with a heat map of the continents heard; a DX
  cluster with one set of filters for the whole page; a live waterfall of
  any band with sound, an S-meter and decoder palettes (CW and RTTY decoded
  in the browser, JTTY too or as the station copies it, FT8, JS8 and WSPR as the station copies them); a
  searchable database of every spot; statistics for two years.
- **A feed you can trust.** RBN-grade call validation, an evidence
  extractor that decides from what a station sent, callsign filters (bad calls, good calls), an RBN Aggregator port and an
  archive of every spot.
- **Open to the world, safe to run.** Visitors sign in with their call and
  may be limited by seats; Settings need the manager's address and
  password. Releases are signed and update themselves.
- **Many stations, one stream.** The IonoSpotter Panorama (a second
  AppImage, behind apache2 with TLS) gathers every station's spots into one
  DX cluster and map, compares two or more stations fairly, gives one
  telnet port with them all and passes each station's waterfall to its
  visitors — the stations need no public address
  ([The IonoSpotter Panorama](#the-ionospotter-panorama)).
- **Several PCs, one radio, one place.** A hub passes bands to worker PCs —
  another IonoSpotter that finds the board busy joins as a helper by itself
  — with its whole configuration, takes back everything they make (spots,
  digital modes, statistics, data for development, their log) and shows
  their machines on its own page; it merges other spotters' feeds too.
- **Your other programs on the same board.** IonoSpotter answers on the
  home network as a Red Pitaya: CW Skimmer Server, Thetis, SDR Console or
  another IonoSpotter take the IQ of the bands it receives — byte for byte
  on a band's centre, anywhere else in a band through a DDC of its own —
  while the board stays IonoSpotter's alone and its decoders lose nothing
  ([The shared IQ](#the-shared-iq)).
- **One file to run.** An AppImage for x86_64 Linux, an installer and a
  systemd service in one command.

## What you need

<!-- the Red Pitaya's photo: docs/red-pitaya.jpg (Dan's board, to be added) -->

1. **A Red Pitaya** — the receiver. The **STEMlab 122.88-16 SDR** is the
   board IonoSpotter is built and run on. The **STEMlab 125-14** (Zynq-7010
   or Zynq-7020) and the **TRX-duo** (a Red Pitaya-compatible board) are
   supported too — the board is found when IonoSpotter connects and
   Settings counts the bands against it. A user runs a 125-14 on the air
   (IZ8JAI, January 2027); our own work on it is simulated and timed only
   ([`docs/BOARDS.md`](docs/BOARDS.md)). The TRX-duo has not decoded a band
   on the air with IonoSpotter yet. It was checked on a real
   board (2026-12, a piece of wire on each input): its own receiver,
   IonoSpotter's agent and bitstream on every slot and rate, the fast
   receivers, uninstall, the new-user install and a power cycle; its
   level and the two inputs' coherence are not measured yet. The board's
   own receiver on its card is enough to start: Pavel Demin's
   `sdr_receiver_hpsdr`
   ([red-pitaya-notes](https://github.com/pavel-demin/red-pitaya-notes)),
   on the TRX-duo Franco Venturi's port of it; IonoSpotter can install its
   own agent and bitstream on it later, from the web page. On a 125-14 set
   both inputs' jumpers to LV and terminate them in 50 Ω: they are 1 MΩ
   inputs. The 125-14 LL, TI and 4-Input, the 125-10, the 250-12 and the
   65-16 are not supported (other converters).
2. **An HF antenna** into its IN1 — a wideband receive antenna is fine — and,
   for two-antenna phasing, a second one into IN2. A low-pass filter
   (≤ 30 MHz) in front of the inputs keeps strong FM and TV signals out.
3. **An Ethernet cable** from the Red Pitaya to the PC, in the same subnet
   (gigabit for more than a few bands; not Wi-Fi — over Wi-Fi 192 kHz lost
   about 30 % of the packets). **Reserve its addresses on your DHCP
   server** (your router: "DHCP reservation" / "static lease", by the
   board's MAC address): the Red Pitaya takes its address by DHCP, and it has
   two — IP A (eth0) and IP B (a second MAC on the same port). An address that changes after a reboot or a lease leaves
   the configuration pointing at nothing. `--find-radios` (or Settings →
   Receiver → Find Red Pitayas) lists both with their MACs.
4. **A Linux PC** (x86_64, glibc 2.36 or newer: Debian 12/13 or Ubuntu;
   Debian 13 is the reference) — a mini-PC is enough for CW and RTTY on
   eight bands; CW v4.1, the digital modes and phasing on many bands want
   more cores and memory — every mode on eight bands on both antennas
   takes about 6.5 GB ([the service's memory limits](#1-its-own-user-and-a-sandbox)).
5. **A big enough UDP buffer** on that PC: the kernel's default
   (`net.core.rmem_max`, 208 kB on Debian) holds only ~30 ms of the Red
   Pitaya's streams. Set it once as root — `--install-service` (also run
   by the installer when you choose the service) offers to, and the web page reminds you while it is
   too small ([Install](#install)).
6. **Your call and locator** — the setup guide on the web page asks for
   them, then for the bands and modes.

## Quick start

1. **Install** with the [installer](#install) (Debian, Ubuntu): the
   system's libraries, the AppImage in `~/ionospotter/`, the manager's
   password, the service if you want it.
2. **Find the radio:** `~/ionospotter/ionospotter-x86_64.AppImage
   --find-radios` should list your Red Pitaya as idle.
3. **Start it** (or let the service start it). The first run writes
   `~/.config/ionospotter/headless.ini` and starts receiving eight bands
   (160–10 m) with every mode on.
4. **Open `http://localhost:8074/`** and sign in as the manager (the
   password from the installer, or the setup code from the program's log —
   [how](#settings-and-the-managers-password)). With no call set yet the
   **setup guide** opens by itself: call and locator, the receiver, the
   antennas and phasing, the bands and their width, the modes and the CW
   engine, and whether to share the spots and the RX on an IonoSpotter
   Panorama — your choice, nothing ticked in advance.
   *Save and start* applies it.
5. **Point a logger or cluster client** at `telnet localhost 7300`.
6. **Correct the Red Pitaya's clock** after a while — Settings → Receiver →
   *Measure against the RBN*, or by hand ([First start](#first-start)).
7. **Choose how it runs.** In a terminal it runs until Ctrl+C. As a systemd
   service it starts at boot, comes back after a crash and logs to the
   journal ([As a service](#as-a-service)).

The [manual](docs/MANUAL.md) walks through every part of the page.

## Limits

**Hardware (Red Pitaya)**

- **One Red Pitaya.** With Pavel Demin's stream (HPSDR Protocol 1): up to
  8 receivers an IP (4 at 384 kHz), one rate an IP (48, 96, 192 or 384 kHz —
  the width each band covers around its centre); the antenna input is fixed
  by Pavel's start.sh, and with IonoSpotter's agent each receiver picks its own.
  On a 125-14 or a TRX-duo the board's own receiver has 8 receivers on one
  IP and 192 kHz at most; the 125-14 Z7020 has none of its own.
  With IonoSpotter's own bitstream: 24 slots (8 on a 125-14 or a TRX-duo),
  each band its own input, frequency and rate up to 384 kHz; a phased band
  takes two. The fast receivers (Fast RX) are the 122.88-16's only.
- **One client at a time.** IonoSpotter takes only an idle Red Pitaya, and
  a busy one only with `--take-over`. If another program (Quisk, CW Skimmer
  Server) takes the radio over, IonoSpotter keeps running, tries again
  every minute, and its page tells every visitor that the receiver is
  offline and why.
- **The clock is off by a few ppm** and must be corrected: uncorrected,
  4 ppm puts 10 m spots ~110 Hz off, more than the RBN accepts.
- **Network:** 8 bands at 96 kHz are about 40 Mb/s of UDP, at 192 kHz about
  77 Mb/s.

**Software**

- **The AppImage is x86_64 only** (glibc ≥ 2.36, the system's GLib,
  libsoup 3, libcurl, OpenSSL and SQLite, FUSE or
  `APPIMAGE_EXTRACT_AND_RUN=1`). Other architectures, such as a Raspberry
  Pi, can only build from source, untested.
- **No GUI.** A web page and a console table. Settings can be changed only
  by the manager: from an address in `[web] settings_from` (default the
  machine itself; from elsewhere, an SSH tunnel) and with the manager's
  password.
- **Modes:** CW, RTTY (45.45 Bd, 170 Hz), FT8, FT4, JS8, WSPR-2, JTTY and
  OHF (receive only) — no PSK, no other RTTY speeds.
- **CPU:** six 96 kHz CW bands with v3.1 used 70–85 % of one core on an
  i5-10210U; RTTY adds about 7.5 % of a core a band. CW v4.1 costs about
  0.6 ms of CPU per keyed channel and second of audio on AVX2 (about three
  times v3 on a busy band), about 0.4 ms on a CPU with VNNI, where it runs in
  int8 (Intel since the 11th generation and the 10th's Ice Lake, AMD since
  Zen 4); Settings → Decoders measures what this machine
  carries, and every setting that costs CPU is marked there. A busy band's
  FT8 + FT4 take about a fifth of a core.

## The web page

`http://<host>:8074/` is the whole user interface. **The
[manual](docs/MANUAL.md) shows every tab with screenshots**; in short:

| Tab | What it shows |
| --- | --- |
| **Status** | An azimuthal map of the spots (grayline, heat map, VOACAP prediction), the bands with each mode's spots and a heat map of the continents heard, the DX cluster with watched calls, the spot search, the engine's details |
| **Waterfall** | One band live, with sound (CW, SSB, I/Q), an S-meter, the decoder palettes (CW, RTTY, FT8, JS8, WSPR, JTTY, OHF, TIME) and, on a phased band, each antenna alone and the phasing panel |
| **Time signals** | While a band decodes them: UTC averaged from them on a studio clock, the minute as each code is read, where each station puts the second; the long-wave time stations' clocks (MSF, DCF77, ALS162 …), how far their seconds are apart, now and over two days |
| **Statistics** | Two years of history: spots per hour by band and mode, active decoders, CPU and temperature, its data on the disk (at home only), losses, the NCDXF beacons' strength, the Red Pitaya, whether phasing pays, the spot database, visitors |
| **Settings** | Seven tabs for the manager — Station, Receiver, Bands & modes, Decoders, Spots out, Visitors, System —, apart under them the **Log** (the program's log and the visitors' sign-ins), and the setup guide |
| **About** | The authors and the decoders it runs on ([Credits](#credits)) |

A newly opened page starts on Status; the **?** in the menu runs a guided
tour of the tab. The page needs no internet. The JSON behind it is
`/status.json`, `/stats.json`, `/api/log` and `/api/config`.

**Visitors** from outside the LAN see Status, Statistics and the Waterfall
after signing in with their call, without the machine's readings.
**Access** (Settings → Visitors → Access, `[access]`) limits how many
windows of the page they may hold — one an address and twenty in all by
default, a visit as long as the visitor likes, but five minutes once every
place is taken and someone waits (the oldest visit goes first). The manager
and the LAN (`[visitors] free_from`) are never counted. A window turned away
says why, that anyone can run their own IonoSpotter, and tries again by
itself.

**Link to another web application** (Settings → Spots out → Link, `[link]`,
off by default): a logger, a rig control or any other web application open
in the same browser gets this page's spots and the spot picked in the DX
cluster, and may ask the page to show a frequency on the waterfall. The two
pages talk in the browser (`window.postMessage`), not their servers: name the
application's origin under `origins` (`https://log.example.org
http://192.168.1.20:8080`; `*` = any page) and, to have the page's header open
it, its address under `app`. One window opens the other — or the application
frames the spotter's `link.html`, which gives it the spots without the page
being open. The messages, the limits a browser sets (an https application
and an http spotter; a spotter with a sign-in) and a client of forty lines:
[`docs/LINK.md`](docs/LINK.md), to try with `docs/link-demo.html`.

**Settings** is one form: *Save and restart* first lists what changed (each
field, before → now), then checks the new config with the same parser the
start uses — a bad value is refused and nothing is written — keeps the
previous file as `headless.ini.bak-<UTC>` (the last 10; *Earlier configs*
restores any of them) and restarts the program. A start that does not get
the radio streaming within a minute of a change offers the previous config
back. *Export config* and *Import config…* move a configuration between
machines. The feed policy and `[web]` are not editable on
the page. A restart re-executes the program; under a supervisor that sets
`SKIM_SUPERVISED=1` it exits with code 75 instead.

### Settings and the manager's password

Settings, and the log in it, are for the manager only: until you sign in they
are not in the page at all — not hidden, left out by the server. Two things make
the manager: the address (`[web] settings_from`, default the machine
itself) and the password.

**The first time — no password yet:**

1. Open the page from the machine itself: `http://localhost:8074/`. From
   another computer, through an SSH tunnel to it:
   `ssh -L 8074:127.0.0.1:8074 user@spotter-pc`, then
   `http://localhost:8074/` in that computer's browser. (Or add your LAN
   to `[web] settings_from` — never a public network.)
2. The *Manager* dialog opens by itself (else: **Manager** in the menu).
3. Type the setup code. It is in the program's log —
   `journalctl --user -u ionospotter | grep "setup code"` for the service,
   the terminal for a run by hand — and in the file
   `~/.local/state/ionospotter/manager-setup.code`. A new start makes a new
   code until a password is set.
4. The new password twice (8 characters at least) → *Set the password*.
   The page reloads with **Settings** in the menu.

Or on the console, no code needed — as the user the service runs as:

```sh
~/ionospotter/ionospotter-x86_64.AppImage --set-password
```

A running IonoSpotter takes it at once; then **Manager** in the menu, the
password, *Sign in*.

**Afterwards:** **Manager** in the menu → the password → *Sign in*; the
browser stays signed in for 14 days. Settings → Visitors → Manager changes
the password or signs this browser out. Five wrong passwords in a clock
minute from one address (30 from all addresses) lock the sign-in until that
minute ends.

**Forgotten:** `--set-password` on the console sets a new one; every
browser signs in again.

**After an update from 0.10.0 or older:** the update itself needs nothing —
it is installed by itself as before and the spotter decodes on. Only
Settings (and its Log) stay closed until the password is set once, as above.

## What it does

- **CW**, decoded by the neural **v4.1 DeepCW** (the default, `cw:v4`,
  `[decode] engine=v4`: e04's DeepCW v2 narrow network as a C forward pass
  on the CPU, its weights built in, with a call reader that confirms
  MASTER.SCP calls on the network's posteriors —
  [`docs/DEEPCW-V4.md`](docs/DEEPCW-V4.md)), by decoder **v3.1** (`cw:v3`,
  for a small or hot PC: v2's soft-decision Viterbi decoder for stations it
  reads well, plus a weak-signal path with a matched filter on the carrier
  and a call reader that confirms MASTER.SCP calls in the audio, with the
  precision rules that keep its corrections from busting calls —
  [`docs/CW-V3.md`](docs/CW-V3.md)), by v2 itself (`cw:v2`,
  `[decode] engine=v2`), or by **DeepCW v1** when an ONNX Runtime and its
  model are installed. The waterfall's **CW palette** decodes in your
  browser with two networks side by side, DeepCW and Harris Butler's
  CWformer, a transmission a row
  ([manual](docs/MANUAL.md#the-decoder-palettes)).
  CQ World Wide CW 2026, the whole contest (155 band-hours) against CW
  Skimmer Server running live from the same board, the RBN as referee: CW v4
  with the evidence extractor found 86.8 % of the stations (CW Skimmer 81.0 %)
  with 0.22 % busted calls (3.01 %) —
  [the comparison, hour by hour](https://ok1hra.github.io/ionospotter/cqww2026-extractors.html)
  ([source](docs/cqww2026-extractors.html)).
  The extractor is chosen in Settings → Decoders (`[decode] extractor`:
  fast, balanced, strict, **v2** — the default since 2026-12-23 (strict
  from 2026-12-13): on CQ WW as many stations with 1.3 % callers spotted
  as runners and 0.2 % wrong calls, off a contest 0.7 % wrong calls
  against balanced's 1.3 % — the
  [manual's comparison](docs/MANUAL.md#extractors) and
  [how v2 was made](docs/EXTRACTOR-V2.md), from Rudy N2WQ's proposals on
  Vojta OK1IAK's synthetic truth), or **gated** — the Gated Rule
  (WX7V/WF8Z) of the SparkGap skimmer, Chris White WX7V's with Fred Krause
  WF8Z's additions, ported to C
  ([`docs/EXTRACTOR-GATED.md`](docs/EXTRACTOR-GATED.md)).
  `[decode] extractor_shadow` and `extractor_shadow2` (strict — v2 beside
  a strict one in use — and gated by default, `none` = none) run two more
  on the same words for comparison only: their spots are never sent, they
  go to the analysis database, the datalog, the status and a page that
  compares all of them against the RBN hour by hour (`extractors.html`,
  linked from Statistics);
  `tools/extcmp-retro.sh` makes the same comparison after the fact from
  [datalog] sessions.
  The decoder and the RBN feed are tuned on live air against CW Skimmer
  Server (v0.6.0): IQ recorded beside live decoding was replayed and scored on
  the same antenna, and the winners became the defaults. Method, numbers and
  what was rejected: [`docs/LIVE-AIR.md`](docs/LIVE-AIR.md).
- **RTTY** (45.45 Bd, 170 Hz shift) beside CW on the bands that ask for it
  (`20m=14045500 cw,rtty`): a second pipeline on the same IQ, 250 Hz
  channels, its spots on the same feed as `RTTY … 45 BPS` (unless the
  matrix below keeps them off it). It costs about 7.5 % of one core per band
  at 96 kHz. `[decode] suppress_cw_on_rtty=true` keeps the band's CW
  decoders off the RTTY stations it copies (an FSK tone reads as junk CW);
  off until measured live. **DeepRTTY** (`rtty:deep` on a band, or
  `[decode] rtty_engine=deep` for all) reads RTTY with e04's neural network
  ([e04/DeepRTTY](https://github.com/e04/DeepRTTY), MIT) as a C forward pass
  on the CPU, its weights built in: about 4 dB below what the classic
  decoder copies, at about 1/75 of a core for each station it reads (the
  last 12 s every `[decode] rtty_deep_hop` seconds, 8 by default; a busy
  contest band takes one to two cores) — [`docs/DEEPRTTY.md`](docs/DEEPRTTY.md).
  Its spots are decided by the evidence extractor, as CW v4's (`[decode]
  rtty_extractor`, default `balanced`; `current` = the text extractor): on
  JARTS 2026 40 m 4 % of its spots were a caller on the runner's frequency,
  29 % with the text extractor — [`docs/EXTRACTOR.md`](docs/EXTRACTOR.md).
- **Which band decodes what, and when:** Settings → Bands & modes → *Modes and
  schedules* is a band × mode matrix (CW, RTTY, FT8, FT4, JS8, WSPR, JTTY, OHF; a
  new band has every mode on). In the file each `[bands]` line names its modes
  (`40m=7045500 cw:v4,rtty,ft8,ft4,js8,wspr,jtty`; `none` = received, nothing
  decoded), and `[schedule]` gives a band (`40m=`) or one of its modes
  (`40m.rtty=`) windows: UTC (`2000-0600`) or the sun at the station's
  locator (`sunset-60..sunrise+60`, `night`, `day`, `grayline`). A band
  whose modes are all off — ticked off or out of their windows — is not
  received (on IonoSpotter's own bitstream its slot is off too). JTTY follows the
  band's own window only (no `40m.jtty=` yet). A band out of its window keeps
  its place on the board; for more bands than the board has receivers,
  `[rotation]` (Settings → Bands & modes → *Band rotation*) has sets of bands
  take turns: `day=sunrise-30 40m,20m,15m,10m`, `night=1700 160m,80m,40m`, each
  on until the next starts, `weekend` after the start for a contest's sets —
  [`docs/ROTATION.md`](docs/ROTATION.md). A file whose
  lines name no digital mode is read as before (`[ft8] enabled` / `bands=`,
  `[js8] enabled` / `bands=`, `[wspr] enabled`). FT8, FT4, JS8 and WSPR
  report to PSK Reporter and WSPRnet under `[feed] call` and the first 4
  characters of `[station] locator`.
- **Where each mode goes:** Settings → Spots out → *Where the spots go* is a
  mode × destination matrix — the telnet feed (every mode), the RBN
  Aggregator (CW, RTTY on its port; FT8, FT4 to its FT# tab when ticked), PSK Reporter (every mode; FT8, FT4, JS8, JTTY
  and OHF by default — JTTY has no ADIF mode yet, PSK Reporter shows it as
  "JTTY"; CW, RTTY and WSPR when ticked — the CW and RTTY spots of this spotter and its workers, never a
  peer's, each call once an hour a band and mode), WSPRnet (WSPR), the spot
  archive (every mode), APRS-IS (OHF, JS8), SondeHub (OHF) and ohfd.org (OHF) — the last three
  only while their own switch is on; a mode goes everywhere it can by default except
  CW/RTTY/WSPR to PSK Reporter. In the file:
  `[feed] telnet=`, `rbn=`, `pskreporter=`, `wsprnet=`, `archive=`, `aprsis=`, `sondehub=`, `ohfd_org=`, mode
  names comma-separated (`none` = nothing); a file without them is read from
  the switches of before (`[feed] rtty`, `[ft8]`/`[js8]` `feed` and `upload`,
  `[wspr] upload`). The web page shows every spot whatever is ticked. The
  uploads need `[feed] call` and `[station] locator` — without them nothing
  is sent, and the page and the log say so.
- **WSPR** beside it (Settings → Bands & modes → Modes): every WSPR-2
  frequency inside a band ticked for WSPR is decoded each even minute by WSJT-X's
  own decoder (built in as `ionospotter-wsprd`) from the same IQ — no extra
  receiver. The stations heard in the last 24 h are listed under
  Statistics, and they are on the map and in the DX cluster; the spots go
  to [WSPRnet](https://wsprnet.org) and the telnet feed (`WSPR -21 dB DE`)
  as the matrix says. At 96 kHz from each band's low edge
  this takes 160/80/40/30/17/12 m; 20, 15 and 10 m need 192 kHz or a centre
  of their own.
- **FT8 and FT4** beside it (Settings → Bands & modes → Modes; their settings in
  Settings → Decoders): every FT8/FT4 dial frequency inside a band
  ticked for them (on 6 m also 50.323 MHz, the intercontinental FT8) is
  decoded each cycle by WSJT-X's own decoders (built in
  as `ionospotter-ft8d`) from the same IQ. Each station that sends is a spot on
  the telnet feed once in 10 min a band and mode, at its own frequency
  (`FT8 -12 dB CQ`, `DE` for one not calling CQ) — never on the RBN
  Aggregator's port (the RBN gets FT8 and FT4 through its FT# tab, below);
  the stations heard go to
  [PSK Reporter](https://pskreporter.info) as WSJT-X reports them (the
  matrix decides both). The waterfall's
  **FT8 palette** shows every message of a dial as WSJT-X's Band Activity.
  A busy band (FT8 + FT4, depth 2) costs about a fifth of a core (decoder
  and DSP), measured on recorded 20 m.
- **JS8** beside it (Settings → Bands & modes → Modes): every JS8 dial
  frequency inside a band ticked for JS8 is decoded
  in all four submodes at once — normal 15 s, fast 10 s, turbo 6 s, slow 30 s
  (the deepest, down to −28 dB) — by JS8Call-improved's own decoder (built in
  as `ionospotter-js8d`, one process a dial kept running so it combines repeated
  frames across periods). A heartbeat, a CQ or a directed frame names its
  sender: a spot once in 10 min a band (`JS8 -18 dB CQ`, `DE` for a directed
  frame), never on the RBN Aggregator's port. JS8 has only a 12-bit check, so
  a frame read with many errors is *deep*: its call is on the web page at
  once, on the telnet feed only once confirmed (a second decode within 30 min,
  MASTER.SCP, or confirmed on JS8 in the last 90 days); the confirmed
  stations go to PSK Reporter (the matrix decides both). The waterfall's **JS8 palette**
  shows what the frames say, put back together into messages (the compressed
  text too) as JS8Call shows them. All four submodes cost about 2.5 % of a
  core a band (the decoder) plus the DSP, measured on recorded 20/40/30 m.
- **JTTY** beside it (Settings → Bands & modes → Modes): WSJT-X 3.3's asynchronous
  keyboard mode (4-GFSK, 31.25 Bd, 1.9 s frames, no UTC cycles). Every JTTY
  dial frequency of WSJT-X's list inside a band ticked for JTTY (1839, 3572,
  7078, 10140, 14090, 18104, 21090, 24920, 28090, 50160 kHz; dial + 200–2800
  Hz inside the band) is decoded all the time by WSJT-X's own receiver (built
  in as `ionospotter-jttyd`, one process a dial kept running, fed the dial's
  audio as it comes); it searches the whole 200–2800 Hz above the dial. A
  message that names its sender (`CALL: …`, `… DE CALL`, `CQ … CALL`, `CALL
  CQ`, or `CALL1 CALL2 …` from CALL2) is a spot once in 10 min a band (`JTTY -12 dB CQ`, `DE`) — the call
  read only once its word is whole, and a message of one frame (`CQ K1ABC
  CQ`, `TU K1ABC CQ`: noise passes its check now and then, with a random
  call) only once the call is confirmed: read again within 30 min, in
  MASTER.SCP, or confirmed on JTTY before (`jtty-known.tsv`, 90 days) — on the map,
  in the DX cluster, on the telnet feed and to PSK Reporter (as `JTTY`,
  once an hour a call and band) — never on the RBN Aggregator's port. The
  waterfall's **JTTY palette** shows the
  messages growing frame by frame, as WSJT-X does (WIFILT's receive log).
  About 8 % of a core a dial.
- **The long-wave time signals** (Settings → Bands & modes → LF; off by default,
  one receiver at 192 kHz): RTZ, MSF — in North America WWVB, by the locator —,
  RBU, DCF77 (its amplitude and its phase code), ALS162 and PCSK225 are read and their seconds compared to
  microseconds, each signal's way taken off — on a page of its own, no spots.
  With two antennas each can be decoded by itself and every station taken from
  the better one
  ([the manual](docs/MANUAL.md#time-signals), `docs/TIMESIGNALS.md`). Their
  average is a clock of its own, right to about 0.2 ms without the internet,
  and an **NTP server** gives it to the home network ([below](#the-ntp-server)).
  The waterfall's **TIME palette** shows how the European ones are read, bit
  by bit.
- **The NCDXF / IARU beacons** (`[ncdxf] enabled`, on by default; Settings →
  Decoders → *NCDXF beacons*): a band that holds 14100, 18110, 21150, 24930 or
  28200 kHz is measured there every ten seconds for the beacon whose turn it
  is. Statistics shows each beacon's SNR, level and which of its four powers
  (100, 10, 1, 0.1 W) came through, every three minutes for 90 days and by the
  hour for two years; the map shows who is heard and who sends now, the
  waterfall's **NCDXF palette** the detector at work, and the band's conditions
  count them in. It all works offline: NCDXF's list of the beacons off the
  air is fetched only with `list=true`, and nothing depends on it
  ([the manual](docs/MANUAL.md#ncdxf-beacons), `docs/NCDXF.md`). Nothing is
  spotted or sent; a band costs about 1 % of a core.
- **OHF** beside it (Settings → Bands & modes → Modes; on by default in a new
  config): [open-hf-2800](https://github.com/NT7S/open-hf-2800), NT7S's
  open HF data modem (single-carrier bursts, LDPC with incremental
  redundancy, gears G1–G7 and since 0.7 G1H 2.8 kHz wide, and G0, N1–N3 in
  four 500-Hz slots, since 0.6.1 also the narrow N0, N1H, N2H, N4 and N5, whose payload
  blocks are longer than their header's, and a 12-byte Short-SACK in 1.5 or
  1.9 s; no UTC cycles). Every dial of `[ohf] dials` inside a band ticked for OHF (blank =
  every calling frequency of upstream's band plan profiles — US, UK, IARU
  regions 1–3 —, 31 dials from 1845 to 50335 kHz, 11 of them narrow only,
  each with its own tick in Settings → Decoders → OHF;
  `tools/ohf-dials.py` makes the list from an upstream checkout) is decoded
  all the time by `ionospotter-ohfd`, a C port of its receiver (`src/ohf/`,
  upstream v0.7.1-beta.2 fe174cd, the same as WIFILT's JavaScript,
  checked burst for burst against it, against upstream's own RX fixtures,
  its golden and Open Spec vectors and its Rust modem (libohf); a CW
  carrier inside the channel is notched, a narrow burst's channel estimate
  and SNR are debiased as upstream's, and a wide burst a sharp SSB filter
  rings past the UW is equalized from its preamble's 25-tap response).
  **The Deep-SNR beacons** of upstream 0.6 (OHFD30/60/120: 15 bytes — call,
  locator, power, a beacon / text / telemetry / balloon / weather /
  position payload — in 27, 55 or 110 s of 8-FSK at 2500–2700 Hz over the
  dial, LDPC + CRC-24Q, down to about −22 / −25 / −28 dB) are its C port too
  (`src/ohf/ohf_deep.c`, upstream's vectors and tests in gate `ohfd`), in
  the same helper on a thread of their own: the last 130 s scanned every
  15 s, a frame once, on the dials the band plans call them on (every
  narrow one and US 60 m channels 2 and 4; a `d` after a dial of your own;
  `[ohf] deep`, on) — 2–5 % of a core a dial; digi_rx's stream AGC is
  taken out before (`--digi-agc`: its recovery after a loud burst ramped a
  frame and cost it the decode). A frame is a spot (`OHF -23 dB CQ`, text
  `OHFD60 TEXT`). A burst's header names its
  sender: a beacon is a spot (`OHF -8 dB CQ`, text `BEACON`), so is a
  datagram to CQ, and a station sending a file or a chat (`DE`); the DX
  cluster shows only the kind and size of what was sent (`DGRAM 21 B`,
  `FILE 8768 B`), never its text. Once a call and band in 10 minutes, on the
  map, the DX cluster, the telnet feed and the archive — never the RBN port.
  PSK Reporter gets them as upstream reports them (`[feed] pskreporter`, OHF
  on by default): mode OHF2800 or OHF500 (a narrow burst, its SNR 7.8 dB
  lower, to the 2.5-kHz bandwidth), OHFD30/60/120 (its SNR as read, in
  2500 Hz; the frequency of its tone 0), the frequency dial + carrier + CFO, a
  beacon's locator; a station whose header alone was read is spotted but
  not reported. With `[ohf] save` (on) the frames' texts are kept a UTC
  day a file and the files the stations sent each other (put together from
  the overheard link's DATA bursts, zlib or zstd, checked against their
  SHA-256) under `<state>/ionospotter/ohf/` — never `/tmp` — for
  `keep_days` (90) within `max_mb` (1000); only the manager reads them
  (Settings → Decoders → OHF → *Saved messages*). The waterfall's **OHF
  palette** decodes the sound in your browser (WIFILT's port, HERE — OHFD
  too, in a worker of its own on the dials that call it, gates `ohfd-js`,
  `ohf-browser`) or shows the station's decoder (STATION). About 1 % of a core a dial. On a band on
  both antennas `[phase] merged_ohf` (off) decodes each antenna beside the
  combination in the same helper — a burst once, a file from the chunks
  either antenna heard, a spot only an antenna gave marked "alone".
  Statistics counts its spots and stations (chart: JTTY + OHF under WSPR).
  Of upstream v0.5's newer layer 2 it reads the QSY frames, a #TALKGROUP
  relay's author ("from W1AW: …"), a bulletin's header (title, size) and
  v0.5.3's file abort (a transfer either side stopped is dropped, the next
  one put together whole).
- **An igate, opt-in** (`[aprsis]`, `[sondehub]`, off by default; Settings →
  Spots out → *APRS-IS and SondeHub*): receive only, what an OHF or JS8
  station sends with a position goes on — **to APRS-IS** (aprs.fi shows it)
  an OHFD frame by its schema as upstream's `ohf-igate` writes it (a
  beacon's or a position's locator, a balloon's GPS fix with altitude,
  temperature and speed, weather, telemetry, a self-spot), a TNC2 frame sent on OHF's
  APRS stream (11) under its sender's call with our path, and JS8's
  `@APRSIS GRID` / `@APRSIS CMD` as JS8Call's gateway takes them (WIFILT's
  rules: the message whole — every frame, a CMD's checksum right —, the
  sender's frame clean or confirmed, once in 10 minutes, 30 an hour); the
  path `qAO,<call>` (an igate that never transmits), tocall `APOHF1` /
  `APJ8CL`; **to SondeHub Amateur** an OHFD balloon (schema 1) under
  `[feed] call`, this station's place the centre of `[station] locator`'s
  4-character square (never the whole locator). The login call is
  `[aprsis] call` or `[feed] call` + `-10`; its passcode is set on the page
  (`POST /api/aprsis`), checked against the call and kept in
  `<state>/ionospotter/aprsis.pass`, never in the settings file. The same frame
  goes once in 2 minutes, our own call never, a queue of 256 for
  5 minutes while the server is away; `[feed] aprsis=` (OHF, JS8) and
  `sondehub=` (OHF) say which modes. Only the hub sends: a worker's frames
  come to it. Status links the igate on aprs.fi; Statistics → Passed on
  keeps how many went where, by the day, and the last messages with a link
  to each at aprs.fi, SondeHub and ohfd.org.
- **The OHFD Skimmer Directory, opt-in** (`[ohfd_org]`, off by default;
  Settings → Spots out → *OHFD Skimmer Directory*): [ohfd.org](https://ohfd.org)
  (Jason NT7S) lists the stations that listen for OHFD. While OHFD is scanned
  on one of its frequencies (the canonical Narrow dials, 160 m–6 m — the
  helper's minute line or a frame within 150 s), a heartbeat every
  10 minutes (sooner, after 4 minutes, when the dials change) lists this
  station there as online with those dials and its spots of the last
  24 hours; each OHFD frame heard on them goes there as a spot (`POST
  /api/v1/spot`: the sender with its SSID, locator, power, tier, schema and
  telemetry, this station, the frequency, SNR, the frame's start) — open-hf-2800's
  `ohf-igate` `directory.rs`, checked against the directory's own validator.
  Under `[feed] call` (a call the directory takes — no placeholder), the place
  `[station] locator`'s 4 characters; `web_url` (this station's public https
  page), `rig`, `antenna` are shown there; `url` is the directory (blank =
  `https://ohfd.org`, another takes every dial). `[feed] ohfd_org=none` sends
  the heartbeat alone. An optional ownership token (the first heartbeat with
  it claims the call; from then on only heartbeats with it are taken) is set
  on the page (`POST /api/ohfd_org`), kept in
  `<state>/ionospotter/ohfd_org.token`, never in the settings file. A frame
  the directory refuses is not sent again, one it could not take is tried
  three times (15, 30 s; a busy answer after a minute); this station's own
  call never. Only the hub sends. Status links ohfd.org while it is listed.
- **The RBN feed** sends only validated CQ calls that were read twice (or are
  in MASTER.SCP), settled in the station table, and were read lately.
- **One station, several PCs:** a Red Pitaya streams to one client, so the
  PC that has it can be a **hub**: it passes the IQ of the bands marked
  `@pc2` (`20m=14045500 cw,rtty @pc2`) to a **worker** (`[radio]
  type=hub`) that decodes them and sends its spots back, ~4.6 Mb/s a band.
  Other skimmers' feeds (`[peers] hosts=`, also CW Skimmer Server) join in;
  everything goes out on the hub's feed under its call, duplicates dropped.
  Instances find each other on the LAN (`--find-spotters`, Settings →
  System → Spotters on the LAN). A band marked `@auto` is **offered**: an
  IonoSpotter that finds the Red Pitaya busy joins the hub as its helper by
  itself (`[hub] join`, on by default), takes up to `join_bands` of them
  (its own bands first) and goes back to its own settings when the hub is
  gone — one layer under the hub, never a chain
  ([the manual](docs/MANUAL.md#several-pcs-on-one-red-pitaya-helpers)).
  **The cluster**: a worker gets the hub's whole config but the hub's own
  machine (radio, board, page, feed ports, uploads, archive, recording,
  database stay the hub's), and the files its decoders read (MASTER.SCP,
  the good calls, patt3ch.lst, the own dictionary); it decodes its bands'
  CW, RTTY and digital modes and sends up everything — spots whole, FT8/FT4,
  JS8, WSPR, JTTY and OHF cycles, its minute of statistics and its machine
  (Statistics → Workers), its `[datalog]` session as it grows (under the
  hub's `dir`, `workers/<name>/`), analysis.db's events and candidates,
  the shadow extractors' spots for the comparison, its status and log
  (Statistics → Workers, Settings → Log). The IQ is the one thing the hub does not
  take back: it records what it receives itself.
  [`docs/HUB.md`](docs/HUB.md).
- **The shared IQ**: with `[share]` (Settings → Receiver → Share the IQ)
  this PC answers on UDP 1024 as a Red Pitaya running Pavel Demin's
  server, and other programs on the LAN get the IQ of the bands ticked
  there, each from IN1 or IN2 — a receiver on a band's centre at its rate
  gets the board's bytes as they came, one anywhere else in a band at 48 to
  384 kHz the band's IQ moved there by a DDC in the frequency domain (the
  band's own part only, its phase the sample's: IN1 and IN2 stay in step;
  ~0.1–0.4 % of a core a receiver). Each program has receivers of its
  own: nothing it sets reaches the board, the bands or the decoders, and a
  program streaming while IonoSpotter restarts (a Save, the night's update)
  streams on. Another IonoSpotter phases a band shared on both inputs as on
  the board (the share stamps its packets with the sample's index, as the
  agent does). Statistics → Shared IQ keeps who took it and what it cost.
  [The shared IQ](#the-shared-iq), [`docs/SHARE.md`](docs/SHARE.md).
- **Fast RX**: four
  receivers of their own on the fast variant of IonoSpotter's bitstream (16
  band slots + 4 fast receivers; on the Zynq-7010 boards the 4 alone), each from both inputs at once, phased on
  the board — for the most signal, or a null on the interference — and heard
  in a window of its own (*Fast RX* in the menu, ⚡ by a CW or RTTY spot)
  with about a tenth of the waterfall's delay: ~25–35 ms from the antenna to
  the browser's sound against the waterfall's 110–260. 160–6 m, CW, USB,
  LSB, AM, 150 Hz – 3 kHz; a receiver nobody listens to is off on the board;
  `[fastrx] access` says who may tune one. Every board has it; on the
  STEMlab 125-14 and the TRX-duo (Zynq-7010) no band slot fits beside the
  four, so IonoSpotter serves Fast RX alone there. [`docs/FASTRX.md`](docs/FASTRX.md).
- **Two antennas, phased:** a band set to *both — combined Φ* (Settings →
  Bands & modes) is received from IN1 and IN2 at once and combined station
  by station. **Auto** (the default) adds the two for the most signal, puts
  a null only where a steady interferer sits, and puts a station back on
  its better antenna alone where combining measures worse. What it gives is measured on the
  stations' own keying: the waterfall's **Φ +1.3 dB** (green: it pays, red:
  it costs), **Σ | A | B** beside it to see and hear one antenna alone, and
  Statistics → Phasing says after a week whether a band's second receiver
  is worth it. The digital modes on such a band decode the combination;
  "FT8, FT4 and JS8 on both antennas" (`[phase] digital`) can put FT8 and
  FT4 on the antenna their own window hears better (`window`), or decode
  each antenna beside the combination and keep every message once
  (`merged`, FT8, FT4 and JS8: about 10 % more FT8 messages for three
  times those decoders' CPU — the page counts what each way decodes);
  "WSPR merged too" and "JTTY merged too" (`[phase] merged_wspr`,
  `merged_jtty`, off by default) do the same for WSPR (a station once a
  cycle, its best SNR) and JTTY (a transmission once, the copy with the
  most text), each for three times its decoder's CPU. A band that phasing costs for ten minutes runs on its better
  antenna alone for half an hour by itself. A phased band takes a second
  receiver of the board and about twice the band's CPU.
  [`docs/PHASING.md`](docs/PHASING.md).
- **To the Reverse Beacon Network:** the RBN takes spots from the RBN
  Aggregator, which connects to a skimmer's telnet port. `[rbn]
  enabled=true` opens a second port for it (`port=7550`) with the feed's
  spots under its call, each held `delay_s` seconds first (0–99, default 0)
  — the local feed on 7300 stays without delay. The port greets the
  Aggregator as CW Skimmer Server does (its welcome, "Skimmer Server
  IonoSpotter-X.Y.Z is operated by `name`, CALL", "in `qth` (LOCATOR)", its
  prompt after the login and after `SKIMMER/SETT`) — the RBN Aggregator 6.7
  registers the node from those lines and does not get past another
  greeting. `[rbn] name` (default the call) and `qth` (default none) go
  there, and `[station] locator` with 6 characters, as the Aggregator asks;
  the RBN's node list shows them. Its validation level (`SKIMMER/SETT`,
  CW Skimmer's "Normal") is the extractor the CW bands decode with —
  `v2.1` by default — or `[rbn] level`, a word of one's own
  (`Normal` as before). Its spot lines are CW Skimmer Server's
  too, column for column and without a mode word (WPM = CW, BPS = RTTY):
  the Aggregator expects the SNR and the speed right after the call, and
  from the telnet feed's line (its mode word there) it sent the RBN spots
  of mode OTHER, 0 dB, no speed. **FT8 and FT4**, once ticked for the RBN
  in *Where the spots go* (not out of the box: those ports are WSJT-X's own,
  where JTAlert or GridTracker may listen), go the only way the RBN takes
  them: to the Aggregator's FT# tab as WSJT-X's UDP messages, as from
  one WSJT-X a dial — each dial its own port from `[rbn] ft_port` (2237) up
  in frequency order, to the address the Aggregator logged in from (or
  `[rbn] ft_host`), only the CQ and "call call R-report" messages it spots;
  tick those ports' sources in its FT# tab ([`docs/RBN.md`](docs/RBN.md)
  "FT8 and FT4").
  Settings → Spots out → Reverse Beacon Network on the web page.
- **Learning and measuring:** a decode tap per band (`[feed] learn=true`), raw
  IQ recordings (`[record]`), and `skimmer-compare/`, which scores the feed
  against another spotter with the Reverse Beacon Network as the referee.
- **The Super Check Partial call list keeps itself current** in the background.
- **Its spots to an IonoSpotter Panorama** (`[server]`, Settings → Spots out
  → IonoSpotter Panorama; off until you choose it — the manager is asked
  once, and shown what would go out): one connection made from here
  (`wss://host/up`, no port opened, no public address), [feed] call is the
  station's name there, the Panorama's waterfall visitors optionally passed
  through to this page — [The IonoSpotter Panorama](#the-ionospotter-panorama).
- **Deaf while you transmit, not fooled:** your station's controller (a
  logger, a sequencer, a script) tells IonoSpotter when it keys the
  transmitter — `POST /api/ptt`, from the local network, no sign-in — and
  every CW and RTTY decoder is held until the over ends, so the splatter of
  your own signal never turns into calls; a hub passes it to its workers —
  [The station's PTT](#the-stations-ptt).
- **Values of your own in the header** (`[mqtt]`, Settings → Station →
  MQTT value; off by default): the newest message of one or two topics on
  your MQTT broker — the shack's temperature, a supply's voltage — before
  *telnet* in the page's top bar, each with the words you give it before
  and after (`SHACK 21.5 °C | ATTIC 4.2 °C`), for everyone who sees the
  page. `broker` (host or host:port, 1883 by default), `topic` (+ and #
  allowed), `prefix`, `suffix`, and `topic2`, `prefix2`, `suffix2` for the
  second; MQTT 3.1.1 over plain TCP, no user name or password, it only
  subscribes.
- **Messages to the station** (`[inbox]`, Settings → Station → *Inbox*; on
  by default): JS8 and OHF are watched for who a message is for — a JS8
  message directed to your call (or to a group you watch, `@EMCOMM`), one
  relayed for it (`>`) or left with another station for it (`MSG TO:`),
  put together from its frames; an OHF datagram, a link's chat or a file
  sent to it. Each is kept (`<state>/ionospotter/inbox.tsv`, the newest
  1000) and the top bar's **✉** says how many are new, in amber — on the
  local network and to the signed-in manager only, never to a visitor from
  outside; a click lists them. `calls` = the calls watched (blank = `[feed]
  call`; OK1ABC is OK1ABC/P and OHF's OK1ABC-7 too), `groups` = JS8 groups
  and OHF names beside them (`@EMCOMM #NET`), separated by spaces. A message cut (a frame
  not heard), a wrong JS8 checksum or a sender not confirmed yet is kept
  and marked. On a hub's helper it is off: the hub keeps them.
- **It turns modes off by itself when it must** — see
  [When IonoSpotter turns a mode off](#when-ionospotter-turns-a-mode-off).

### When IonoSpotter turns a mode off

Besides what Settings → Bands & modes ticks off, IonoSpotter pauses a band or one of
its modes on its own in the cases below. The Status page's bands table says
so in the band's status column — `OFF (…)`, the reason in brackets, a tooltip
with the whole story; Statistics shows the pauses in *Active decoders, by
band* (red: the thermal guard). Each comes back by itself.

| Status | What goes off | When | Back on | Setting |
|---|---|---|---|---|
| `rests (rotation)` | the band: it is not received, its receiver is another band's | another set of `[rotation]` is on | when a set with the band starts | Settings → Bands & modes → *Band rotation* |
| `(schedule)` | the band, or one of its modes | outside its window (`[schedule]`) | inside its window | Settings → Bands & modes → *Modes and schedules* (⏱) |
| `(CPU hot)` | the band — CW, RTTY, FT8/FT4, JS8, JTTY (WSPR goes on, except on IonoSpotter's own bitstream, where the band's slots go off) | the thermal guard: the hottest CPU sensor's 5-minute mean over the limit now and for 3 of the last 5 min; it pauses the band with the fewest spots a minute (over the last 30 min it decoded), 10 min later the next one; one band always stays | once the mean holds under the limit by the drop that pause brought (at least 5 °C) + 3 °C for 20 min, the last paused first; every 30 min a paused band is tried for 5 min in place of the weakest one and stays if it spots more (2 spots at least) | `[thermal] enabled` (off by default), `limit_c` (empty = the sensor's critical − 15 °C, 80 °C when it gives none), Settings → System |
| `(FPGA hot)` | the band, WSPR too: its slots on the board go off | IonoSpotter's own bitstream (`[rp] stream=skrs`) only: the Red Pitaya's FPGA over `[thermal] fpga_limit_c` (82 °C); the same steps as the CPU's guard | as the CPU's guard, but the drop counts as at least 1 °C (a band's slots are worth 1–1.5 °C on the board) + `fpga_restore_margin_c` (1 °C) | `[thermal] fpga_limit_c`, `fpga_restore_margin_c` |
| `(closed)` | the band (WSPR goes on, except on IonoSpotter's own bitstream, where the band's slots go off) | no CW or RTTY spot for `after_min` (60 min); one band always stays | on for 5 min every 30 min; it stays on if it spotted | `[idle] enabled` (off by default), Settings → System → *Closed bands* |
| `(v4 load)` | CW only, on a band that decodes CW with v4.1 DeepCW | over 5 % of a minute's v4 windows late (the worker pool behind) for 3 of the last 5 min: the v4 band with the fewest spots, 10 min later the next; one v4 band always stays | no window late for 20 min, the last paused first | `[decode] v4_guard` (on by default), `v4_workers` (0 = half the CPUs); Statistics → Losses shows the late windows |
| `(no contest)` | RTTY, on every band | adaptive RTTY: RTTY decodes for 2 min at every full UTC hour (and at the start); with 100 RTTY spots or fewer on all bands it is off till the next hour | the next full hour's test, if it spots enough | `[decode] rtty_adaptive` (off by default), `rtty_adaptive_minutes`, `rtty_adaptive_spots` |

On Pavel Demin's bitstream WSPR is paused by its schedule alone: it decodes
once every 2 minutes and costs next to nothing; on IonoSpotter's own
bitstream a band whose slots are off takes its WSPR with it. Not a pause, but counted in Statistics → *Losses*
(the last hour and 24 h): an FT8/FT4 cycle or a JS8 period skipped because
the next one was ready while it still waited for a decoder, IQ the decoders
could not take in time, CW v4 windows late. `[decode] suppress_cw_on_rtty`
(off by default) does not turn CW off either — it drops the CW decodes on
the frequencies where RTTY copies a station. Nor does
[the station's PTT](#the-stations-ptt): CW and RTTY are held for the
seconds of each over, not paused.

## How it works

`ionospotter` takes IQ from one **Red Pitaya** — Pavel Demin's
`sdr_receiver_hpsdr` (HPSDR Protocol 1, up to 8 receivers an IP) or
IonoSpotter's own bitstream (24 slots, 8 on a Zynq-7010, one stream) — one band a receiver,
two for a phased band. Every band runs its own pipeline: a channelizer splits
the band into 125 Hz channels, each channel runs a CW decoder (and, on the
bands that ask for it, a second pipeline decodes RTTY from the same IQ), and
validated callsigns go through a station table and a feed policy. Beside
them, the band's own IQ feeds the waterfall and the FT8/FT4, JS8, WSPR and
JTTY decoders, each a helper program of its own. The spots of all bands go
to **one** telnet feed in the cluster dialect, the CW Skimmer Server model.
Status comes as a table on the console and as a web page with `/status.json`.

<p align="center"><a href="docs/block-diagram.svg"><img src="docs/block-diagram.svg"
alt="Block diagram: two antennas into the Red Pitaya (IN1 → IP A, IN2 → IP B), one Ethernet cable into ionospotter: the clients and the pairer, phasing (channelizers, the combiner per channel, band combine), the decoders, callsigns, the station table, the spot policy and the feeds; the waterfall and the digital modes on the band's own IQ; the product layer" width="100%"></a></p>

The way of the signal, step by step, and where each step is in the code:

1. **IQ in** — UDP from the Red Pitaya, conjugated (the wire is RF-inverted),
   clock correction: [`src/engine/hpsdr_p1.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/hpsdr_p1.c),
   [`src/headless/source_hpsdr_p1.c`](https://github.com/ok1hra/ionospotter/blob/main/src/headless/source_hpsdr_p1.c).
2. **Bands out** — each receiver's IQ to its band's pipelines, and to the
   waterfall, a worker PC or a recording when asked:
   `rx_iq_cb` in [`src/headless_main.c`](https://github.com/ok1hra/ionospotter/blob/main/src/headless_main.c).
3. **Channelizer** — the band in narrow complex channels (CW 125 Hz, RTTY
   250 Hz), each channel's noise floor and SNR:
   [`src/engine/channelizer.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/channelizer.c),
   [`src/engine/snr_meter.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/snr_meter.c); the pipeline
   itself: [`src/engine/pipeline.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/pipeline.c).
4. **Decoders** — CW v3.1
   ([`decode_cw_v3.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/decode_cw_v3.c),
   [`cw_reader.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/cw_reader.c)), CW v2
   ([`decode_cw_v2.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/decode_cw_v2.c)), DeepCW
   ([`decode_deepcw.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/decode_deepcw.c)), RTTY
   ([`decode_rtty.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/decode_rtty.c)).
5. **Callsigns read and validated** (MASTER.SCP, torn and fused reads):
   [`src/engine/callsign.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/callsign.c).
6. **Callsign filter** (Settings): `skim_hd_config_call_pass` in
   [`src/headless/config.c`](https://github.com/ok1hra/ionospotter/blob/main/src/headless/config.c).
7. **Station table** (snap 100 Hz, hold 30 s):
   [`src/engine/station.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/station.c).
8. **Feed policy** (CQ only, hearings, settle, fold):
   [`src/engine/feed_fold.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/feed_fold.c).
9. **The feed** — all bands, peers and workers merged, duplicates dropped;
   the telnet cluster feed and the RBN Aggregator port:
   [`src/engine/rbn_feed.c`](https://github.com/ok1hra/ionospotter/blob/main/src/engine/rbn_feed.c),
   [`src/headless/peers.c`](https://github.com/ok1hra/ionospotter/blob/main/src/headless/peers.c). Every spot sent also
   goes to the web page ([`web.c`](https://github.com/ok1hra/ionospotter/blob/main/src/headless/web.c)), the statistics
   ([`stats.c`](https://github.com/ok1hra/ionospotter/blob/main/src/headless/stats.c)) and the archive
   ([`archive.c`](https://github.com/ok1hra/ionospotter/blob/main/src/headless/archive.c)).

IonoSpotter is **read-only towards the operator's radio**. The Red Pitaya is
IonoSpotter's own receiver: it sets that receiver's DDC centres, rate and
receiver count, never keys, and never takes a receiver another client is
streaming from unless told to (`--take-over`).

## Install

The release is an AppImage for x86_64 Linux with glibc 2.36 or newer —
tested on Debian 12 and 13 — attached to each
[GitHub release](https://github.com/ok1hra/ionospotter/releases) with its
minisign signature (`.minisig`). It brings the decoders' libraries and the
ONNX Runtime for DeepCW; the libraries that face the network — GLib/GIO,
libsoup 3, libcurl, OpenSSL, and SQLite for the spot database — it takes from
the system since 0.11, so their
security fixes come with the system's updates. The DeepCW model is fetched
on request ([DeepCW](#deepcw)).

**The installer** (Debian, Ubuntu; read it first — it is short):

```sh
curl -fsSLO https://raw.githubusercontent.com/ok1hra/ionospotter/main/packaging/install.sh
less install.sh
bash install.sh
```

It installs those libraries with apt (and `fuse3`, `curl`,
`ca-certificates`, and `minisign` and `voacapl` where apt has them),
downloads the latest AppImage to
`~/ionospotter/ionospotter-x86_64.AppImage`, checks its sha256 and — with
minisign present — its signature, asks for the manager's password and offers
the service (`--install-service`; a service already running is restarted on
the new file). Nothing else on the system changes; hardening it for
a public address is [yours](#running-it-on-a-public-address).
`--deps-only` installs only the libraries, `--dir DIR` puts the AppImage
elsewhere, `--yes` answers every question yes.

**By hand:**

```sh
sudo apt install libglib2.0-0t64 libsoup-3.0-0 libcurl4t64 libssl3t64 libsqlite3-0 fuse3   # Debian 12: libglib2.0-0 libcurl4 libssl3
chmod +x ionospotter-*-x86_64.AppImage
minisign -Vm ionospotter-*-x86_64.AppImage -P RWS8yfIV19p1zE5cWwa+Meoww5wy2LT9GzJqMwauyhByQYmUGysY7bE2   # its author (packaging/ionospotter.pub)
./ionospotter-*-x86_64.AppImage --find-radios      # the Red Pitayas on the LAN
./ionospotter-*-x86_64.AppImage --set-password     # the web page's manager password
./ionospotter-*-x86_64.AppImage                    # first run writes the config and starts
./ionospotter-*-x86_64.AppImage --install-service  # optional: run it as a service (see As a service)
```

A system without those libraries gets their names from the AppImage
(exit 127) instead of the loader's bare error.

**The manager's password.** Settings, the log and every change need the
manager: a client from an address in `[web] settings_from` (default the
machine itself) signed in with the manager's password. The installer asks
for it, `--set-password` sets or resets it on the console; it is kept as
scrypt in `manager.pw`, never in the config. Step by step:
[Settings and the manager's password](#settings-and-the-managers-password).

**The UDP receive buffer.** The Red Pitaya sends up to ~7.6 MB/s of IQ
(13 streams of its own bitstream) to one socket. Linux lets a program
buffer only `net.core.rmem_max` of it — 208 kB on Debian, ~30 ms — so a
moment of a busy CPU drops datagrams (lost IQ on the Status page). Set it
to 16 MB once, as root; the file keeps it at every boot:

```sh
printf 'net.core.rmem_max=16777216\n' | sudo tee /etc/sysctl.d/90-ionospotter.conf >/dev/null && sudo sysctl -q -w net.core.rmem_max=16777216
```

`--install-service` checks it and offers to run this (sudo asks for your
password; nothing happens without your yes). While it is under 8 MB the
IonoSpotter says so in its log at the start, and the Status page shows the
command to the users of this PC and its LAN (never to visitors from
outside). Restart IonoSpotter after setting it.

**The CPU's turbo and top frequency** (optional; Settings → System → CPU,
`[cpu] turbo=off`, `max_mhz=`): a PC that runs hot decodes as well a
little slower, and its thermal guard then pauses fewer bands. IonoSpotter
sets them at its start and leaves them so. The switches belong to root:
once, as root, this lets your user write them at every boot (Settings →
System shows the command for your machine, `--install-service` offers it):

```sh
printf '%s\n' 'z /sys/devices/system/cpu/intel_pstate/no_turbo 0664 root YOURGROUP -' 'z /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq 0664 root YOURGROUP -' | sudo tee /etc/tmpfiles.d/ionospotter-cpu.conf >/dev/null && sudo systemd-tmpfiles --create /etc/tmpfiles.d/ionospotter-cpu.conf
```

Then [First start](#first-start): your call, the clock correction. Without
FUSE (no `/dev/fuse` or `fusermount`), set `APPIMAGE_EXTRACT_AND_RUN=1`. Run
`--install-service` again after moving the file.

Name the file without its version, e.g. `ionospotter-x86_64.AppImage`:
it [updates itself](#updates) in place and keeps its name.

### Updates

Once a day IonoSpotter looks at its latest release on GitHub
(`[update]`, Settings → System → Updates). With `mode=auto` (the default) a newer
version is downloaded beside the running AppImage, checked against the
sha256 GitHub publishes for it and against its minisign signature (a key
built into the program — the release's author, not only its download),
and only then run once on this config (`--version`, `--check-config`) — a
release without the digest or the signature, a wrong file, a signature of
another key or a new version that refuses the config (or needs a system
library this machine lacks) is not installed. At `hour_utc` (default
03 UTC) the new file is renamed over the running one and IonoSpotter
restarts into it; the old file stays as `<file>.prev` (Settings → System → Updates →
*Back to*). A version that crashes three times right after an update goes
back to the one before it by itself — where something starts it again
after a crash: the service, or a supervisor. `mode=notify` only shows a
newer release (and *Install now*); `mode=off` never asks. Coming from 0.10.0 or older, the
first version with the manager's password updates by itself like any
other; only Settings (and its Log) wait until the password is set once
([how](#settings-and-the-managers-password)).

An update and a restart from the page keep the telnet connections: the
program execs itself in place and hands its telnet ports' sockets — the
feed's, the RBN Aggregator's, the IonoSpotter Panorama's — to the new
version, so a logger or the Aggregator stays connected and logged in and
only gets no spots for the seconds of the restart. A crash, a restart by
systemd and a reboot still drop them.

Only a release AppImage in a directory it may write updates itself. A
development build (an AppImage built from a commit without its tag) or a
program from a build tree only reports a newer release. The state is in
`~/.local/state/ionospotter/update.state`.

**The Red Pitaya follows too** (`[rp] auto_update`, default on; Settings →
Receiver, step 3): when IonoSpotter manages the board and the new version
carries a newer agent, it puts it there by itself within the first minutes
after the restart. The board's streams stop for about a minute; it waits
while another client streams or somebody listens on Fast RX, and the agent
before it comes back when the new one does not run.

**A hub's workers follow its version** (`[update] follow_hub`, default
on; set on the hub — a worker takes the hub's `[update]`): as soon as a
worker finds its hub running a newer version, it installs that release —
the same checks, then the restart — so the two run the same version a
minute or two after the hub updated, whichever way it did; and a worker's
own install hour never puts it ahead of its hub (a newer release waits,
staged, until the hub runs it). Statistics → Workers shows the version
each worker runs, "0.17.6 → 0.17.7" while it follows
([docs/HUB.md](docs/HUB.md), "The same version").

## Run

```sh
ionospotter [--config FILE] [--take-over] [--status-every S]
                 [--http-port N] [--check-config] [--find-radios] [--list-switches]
                 [--fetch-deepcw-model]
                 [--install-service] [--uninstall-service]
                 [--set-password] [--version] [--find-spotters]
                 [--redpitaya connect|probe|status|install|install-fpga|install-fpga-fast|install-stock|uninstall [--board KEY]
                    [--board-options one-ip|two-ips,key-only|password,replace-start] [HOST]]
                 [--db-import FILE] [--db-export DAYS] [--db-pack]
```

`-c`, `-s` and `-p` are short for `--config`, `--status-every` and
`--http-port`.

(`ionospotter` = the AppImage, or `./build/ionospotter` from a build.)

### First start

1. **Find the radio.** `ionospotter --find-radios` lists the Red
   Pitayas on the LAN (they answer an HPSDR discovery broadcast) with their
   addresses, and whether another client streams from them.
2. **Run it once.** The first start writes
   `~/.config/ionospotter/headless.ini`, commented line by line, with
   the radios found on the LAN noted in it, and starts:
   - `host=auto` takes the first idle Red Pitaya on the LAN. To pin one, put
     its address there; a list is tried in order (`host=192.168.1.21,auto`).
     The broadcast goes out on every network of the PC (each interface's
     own); a radio behind a router is not reached by it — name it.
   - eight bands (160, 80, 40, 30, 20, 17, 15, 10 m), every mode on each
     (CW with v3.1); 12 m is in the list too, `off`. A band with `off`
     among its modes stays in the file (and on the settings page) without a
     receiver: up to sixteen lines.
3. **Set your call** in `[feed] call=` — the telnet feed stays off until it
   is set — on the web page (`http://<host>:8074/`, Settings: the setup
   guide opens by itself while no call is set) or in the file.
4. **Correct the clock.** Settings → Receiver → *Measure against the RBN*
   compares your spots with the RBN's for a while and fills the ppm in. By
   hand: a Red Pitaya's clock is off by a few ppm and every
   spot lands `f × ppm` low (3.8 ppm = 53 Hz on 14 MHz; the Reverse Beacon
   Network wants less than 100 Hz). Run a while with `clock_ppm=0`, compare
   your spots with the RBN's spots of the same stations
   ([reversebeacon.net](https://www.reversebeacon.net)): yours `D` Hz low at
   `F` kHz on average gives `clock_ppm = D / F × 1000`. With a known carrier
   instead: `(true − shown) / true × 10⁶`. Several radios: `host=ADDRESS@ppm`
   gives each its own.

`--check-config` reads and checks the config and the feed gate, prints what
would run and exits — no radio is touched, nothing is written. A config that
does not parse stops the start with exit 2 and names the bad line.

Point a logger or a cluster client at `telnet <host> 7300`. Ctrl+C stops the
program cleanly and frees the radio.

When every listed radio is busy, or none answers within 30 s, IonoSpotter
says which and tries again every minute — also when the stream is lost later.
Meanwhile its web page stays up: over the page's picture a window with the
logo says that the receiver is offline, why, and that the page comes back by
itself. Eight
receivers at 96 kHz are about 40 Mb/s of UDP, so **use a wired link**. Over
Wi-Fi, 192 kHz lost about 30 % of the packets. `[radio] type=mock` replaces
the radio with synthetic CW on every band (the headless gate uses it);
nothing it makes up is sent to a service, whatever is ticked.

### As a service

There are two ways to run IonoSpotter:

- **In a terminal** (`./ionospotter-x86_64.AppImage`, in `tmux` or
  `screen` to leave it running). The console shows a table of the bands.
  Ctrl+C stops it. Nothing starts it after a reboot or a crash.
- **As a systemd user service.** It starts at boot, even before anyone logs
  in (with linger on). It starts again a minute after a crash; a lost
  stream it retries by itself. Its log is in the journal. An [update](#updates) that crashes
  goes back to the version before it, which needs exactly this restart.

To set it up:

```sh
ionospotter --install-service                # [--config FILE] to run another config
systemctl --user enable --now ionospotter    # start now and at every boot
loginctl enable-linger $USER                      # once: start at boot, keep running while logged out
```

`--install-service` writes `~/.config/systemd/user/ionospotter.service`
for this program (an AppImage puts its own path there) and a
`~/.config/ionospotter/headless.env` with the `SKIM_*` variables, all
commented out. It starts
nothing. Name the AppImage without its version before you run it
(`ionospotter-x86_64.AppImage`). Updates keep that name, so the unit
always runs the current version. After moving the file, run
`--install-service` again.

Stop an IonoSpotter running in a terminal before you start the service. Two of
them would fight over the radio and the web port.

To run it:

```sh
journalctl --user -u ionospotter -f          # the log, live
systemctl --user status ionospotter          # running? since when, which PID
systemctl --user restart ionospotter         # e.g. after editing headless.ini by hand
systemctl --user stop ionospotter            # stop; it starts again at the next boot
systemctl --user disable --now ionospotter   # stop, and no longer at boot
```

Settings of your own (e.g. `LimitNOFILE=`, `Nice=`) belong in a drop-in:
`systemctl --user edit ionospotter`. A new `--install-service`
rewrites the unit but keeps the drop-in. `--uninstall-service` stops the
service and removes the unit; the config and `headless.env` stay.

The exit codes drive the service:

| Exit | Meaning | The service |
| --- | --- | --- |
| 0 | stopped (SIGTERM, Ctrl+C) | stays stopped |
| 2 | the config is wrong | stays stopped — fix it, then `systemctl --user restart ionospotter` |
| 3 | no radio at all (no state causes it now: a busy, silent or lost radio is retried in the process) | starts again after a minute |
| 75 | restart, for a supervisor that sets `SKIM_SUPERVISED=1` | starts again |

A crash also starts it again after a minute. A restart the web page asks
for (after *Save*) re-executes the program in place without a minute's
wait, under the service as well. Under the service the console table is
off; the web page shows the same.

### DeepCW

A band can decode CW with the neural DeepCW v1 model instead of the default
v3.1:
`20m=14045500 cw:deepcw`, or `[decode] engine=deepcw` for every band that
names no engine. It needs two things this program does not contain:

- **The model** — by e04, AGPL-3.0-only, from
  [e04/deepcw-engine](https://github.com/e04/deepcw-engine). IonoSpotter pins
  one commit of it and checks the sha256 of every file it fetches.
  `--fetch-deepcw-model` (or *Download* under Settings → Decoders) puts it
  in `~/.local/share/ionospotter/models/deepcw/`, with its licence and
  a NOTICE beside it. A file that does not match is refused and nothing is
  written.
- **ONNX Runtime** 1.21 or newer. The AppImage brings it (CPU); a build
  from source needs it installed (Debian 13: `apt install libonnxruntime1.21`).
  For a GPU, point `SKIM_ORT_LIB` at a system ONNX Runtime with CUDA and set
  `SKIM_DEEPCW_DEVICE=cuda`.

Without either one, a DeepCW band still starts but runs v3. The log, the
web page (in red) and `--check-config` say why, and a restart picks DeepCW
up once both are in place. DeepCW uses far more CPU than v2 or v3: about 3 % of a
core for every channel it is decoding.

## Running it on a public address

The page is built to be watched from the internet; managing it stays on the
machine (or the addresses you add to `settings_from`) behind the manager's password. What
the program does by itself, and what is yours to set up, is below; the
rules and the audits behind them are in
[docs/WEB-SECURITY.md](docs/WEB-SECURITY.md).

**What IonoSpotter does by itself.** A request's body is judged by its
length before it is read (a visitor's sign-in or seat 256 B, the manager's
sign-in 1 kB, a manager's form 1 MB, the page's picture 4 MB, nothing else
takes one); 24 connections from one address (the machine itself — a local
proxy — is not counted), 1024 in all; a request must arrive whole within 15 s and its
answer go within 120 s (the waterfall's socket excepted); 3 waterfall
sockets an address from outside; 10 sign-ins a minute an address, 300 in all; 5 wrong
passwords a minute an address, 30 in all; the telnet feed takes 64
clients, 8 an address, lines of 512 B and a call within 60 s; the LAN
discovery (UDP 8075) answers the private networks only; a
request another site's page makes (`Sec-Fetch-Site`) never manages.

**Forward only what visitors need.** 8074/tcp (the page) — better 443
through a proxy, below; the page's own https port (`[status] https_port`,
8443/tcp, a self-signed certificate unless you give it yours with
`https_cert` / `https_key`) is for the LAN's browsers and need not be
forwarded — and the telnet feed's port (`[feed] port`, default 7300/tcp) if you
publish it.
Never 7380 (the hub's IQ), 8075/udp (discovery) or the Red Pitaya.

**Never put a TCP tunnel in front of it** (`ssh -R`, frp, ngrok's TCP,
socat, Docker's userland proxy on 127.0.0.1): they bring every visitor from
127.0.0.1, an address that may manage — only the password stands then. An
HTTP proxy that sends `X-Forwarded-For` is fine (below).

The rest belongs to the system, and so to you. Each step stands alone; the
first gains the most.

### 1. Its own user and a sandbox

The service the installer offers runs as you — with your SSH and GPG keys,
your browser's profile and your GitHub token in reach of the program. A
system service under a user of its own, in systemd's sandbox, reaches only
its own directory:

```sh
sudo useradd --system --home-dir /var/lib/ionospotter --create-home --shell /usr/sbin/nologin ionospotter
sudo install -d -o ionospotter -g ionospotter -m 0750 /opt/ionospotter
sudo install -o ionospotter -g ionospotter -m 0755 ~/ionospotter/ionospotter-x86_64.AppImage /opt/ionospotter/
# your config and state, if you ran it before (stop the user service first)
systemctl --user disable --now ionospotter
sudo cp -a ~/.config/ionospotter      /var/lib/ionospotter/.config/
sudo cp -a ~/.local/state/ionospotter /var/lib/ionospotter/.local/state/
sudo cp -a ~/.local/share/ionospotter /var/lib/ionospotter/.local/share/
sudo chown -R ionospotter:ionospotter /var/lib/ionospotter
```

`/etc/systemd/system/ionospotter.service`:

```ini
[Unit]
Description=IonoSpotter
Wants=network-online.target
After=network-online.target
StartLimitIntervalSec=0

[Service]
User=ionospotter
Group=ionospotter
ExecStart=/opt/ionospotter/ionospotter-x86_64.AppImage
# setuid fusermount does not work under NoNewPrivileges: unpacked instead
Environment=APPIMAGE_EXTRACT_AND_RUN=1
RuntimeDirectory=ionospotter
Environment=XDG_RUNTIME_DIR=/run/ionospotter
Restart=on-failure
RestartSec=60
RestartPreventExitStatus=2
RestartForceExitStatus=75
TimeoutStopSec=20

NoNewPrivileges=yes
ProtectSystem=strict
ProtectHome=yes
# its home, and the AppImage's directory (it updates itself there); add the
# [record] and [archive] directories when they are elsewhere
ReadWritePaths=/var/lib/ionospotter /opt/ionospotter
PrivateTmp=yes
PrivateDevices=yes
ProtectKernelTunables=yes
ProtectKernelModules=yes
ProtectKernelLogs=yes
ProtectControlGroups=yes
ProtectClock=yes
ProtectHostname=yes
ProtectProc=invisible
RestrictAddressFamilies=AF_UNIX AF_INET AF_INET6 AF_NETLINK
RestrictNamespaces=yes
RestrictRealtime=yes
RestrictSUIDSGID=yes
LockPersonality=yes
SystemCallArchitectures=native
SystemCallFilter=@system-service
SystemCallErrorNumber=EPERM
# with [ntp] on port 123: CAP_NET_BIND_SERVICE in both
CapabilityBoundingSet=
AmbientCapabilities=
UMask=0077
LimitNOFILE=65536
MemoryHigh=10G
MemoryMax=12G
TasksMax=512

[Install]
WantedBy=multi-user.target
```

```sh
sudo systemctl daemon-reload && sudo systemctl enable --now ionospotter
journalctl -u ionospotter -f
sudo -u ionospotter /opt/ionospotter/ionospotter-x86_64.AppImage --set-password   # if it has none yet
```

What it costs: Settings → System → CPU (`[cpu]`) cannot write the kernel's
switches from the sandbox — set them at boot as root instead, or leave
them; *From CW Skimmer* cannot read your Wine prefix. The memory limits
only stop a runaway process: a limit below what IonoSpotter needs does not
make it smaller — the kernel pushes it into swap, the decoders wait on the
disk and drop blocks (Statistics → What the decoders let go), and the swap
wears the SSD. 10 G / 12 G holds eight bands on both antennas with every
mode: on 2026-12-17 such a station took about 5.4 GB in the process and
1 GB more in its decoders, the page cache on top; under the 3 G / 4 G
this example had until then it swapped 177 MB/s and dropped 48 000
blocks in the ten minutes after sunrise. `systemctl status ionospotter` shows the
swap it holds; Statistics → Memory (the LAN and the manager, read once a
minute, kept two years; now in `status.json`'s `memory`) how much of the
process malloc has handed out and how much it only keeps after a peak, how
much is in swap and in huge pages, beside the service's limit. It gives back
by itself what malloc only keeps, and lets what it writes for development and
records out of the page cache; the service may still stand at its limit — that
is the cache, which the kernel takes back first, and no reason to restart. `sudo systemctl set-property ionospotter MemoryHigh=10G
MemoryMax=12G` raises the limits of a running service, without a restart.
`MemoryDenyWriteExecute=yes` is left out: the
FT8/JTTY decoders (Fortran) and ONNX Runtime are not tested under it.
`systemd-analyze security ionospotter` rates the unit.

### 2. A firewall for what it may reach

A program taken over could still reach your router, NAS and every service
on the machine. nftables, by the service's user — the Red Pitaya, the
internet, itself; nothing else on the LAN (your Red Pitaya's addresses):

```
table inet ionospotter {
  chain out {
    type filter hook output priority 0; policy accept;
    meta skuid "ionospotter" ct state established,related accept
    meta skuid "ionospotter" ip daddr { 192.168.1.21, 192.168.1.71 } accept
    meta skuid "ionospotter" ip daddr { 192.168.1.255, 255.255.255.255 } udp dport { 1024, 8075 } accept
    meta skuid "ionospotter" oifname "lo" tcp dport { 8074, 7300, 7380 } accept
    meta skuid "ionospotter" oifname "lo" drop
    meta skuid "ionospotter" ip daddr { 10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16, 169.254.0.0/16 } drop
    meta skuid "ionospotter" ip6 daddr { fc00::/7, fe80::/10 } drop
  }
}
```

(`/etc/nftables.conf` or a file it includes; add `[peers]` and workers on
the LAN when you use them.)

### 3. A proxy for HTTPS and limits of its own

IonoSpotter has no TLS. Caddy (`apt install caddy`) gives the page a
certificate, limits of its own and `X-Forwarded-For`, so every visitor
through it is a viewer — the manager's own requests too: manage on the
machine, from the LAN or through `ssh -L 8074:127.0.0.1:8074 <host>`.

```
spotter.example.org {
  request_body { max_size 4MB }
  reverse_proxy 127.0.0.1:8074
}
```

Then forward 443 (and 80, for the certificate) instead of 8074. nginx needs
`proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;`,
`proxy_set_header Host $host;` and, for the waterfall's socket,
`proxy_http_version 1.1;` with the `Upgrade` and `Connection` headers.

### What stays

- The Red Pitaya: IonoSpotter keeps an SSH key that is root on the board
  (Settings → Receiver → Red Pitaya). Whoever takes the program over has the board too.
- The release key: an update is installed only if signed with the key
  built into the program, so a stolen GitHub account cannot ship one — keep
  that key off this machine.
- The libraries' fixes: GLib, libsoup, curl, OpenSSL and SQLite come from the system
  — keep it updated (`unattended-upgrades`).

## The IonoSpotter Panorama

The IonoSpotter Panorama (`ionospotter-server`; the IonoSpotter Server up to
0.20.2) is a program of its own — its own AppImage,
`ionospotter-server-X.Y.Z-x86_64.AppImage`, in the same release and
signed with the same key — for a machine with apache2 and a TLS
certificate. Every IonoSpotter that sends it its spots
(`[server] enabled`; `url` is preset to the project's own,
`wss://ionospotter.remoteqth.com/up`, yours is `wss://YOUR.HOST/up`)
shows there:

- **one DX cluster and map** (the world, or azimuthal from a locator you
  choose) — a station heard by several of them once,
  with how many heard it (a click: each one's time, frequency, SNR); a filter by
  station beside the map; the stations online in the header with a bar each of what it
  spotted in 30 min;
- **a comparison** of two to eight stations (24 h, 7 days, 30 days; a band,
  a mode): who heard which station — each counted only while it was
  decoding that band and mode — by band, by UTC hour, the SNR difference,
  on a map by direction and distance and by band, each station's uniques
  (what none of the others heard), and the world by DXCC;
- **one telnet port** with every spot of every station, each under its own
  call (as the RBN);
- **each station's own Status, Statistics and Waterfall** (and Time signals,
  while it receives them) inside the Panorama's page, and its bands, decoders and dials in a table: a station with `[server] waterfall = true` lets the
  Panorama's visitors watch and hear it — the speaker by a spot lists the
  stations that heard it, the loudest first; the Panorama passes the
  station's own page over the connection the station made.

A station needs no public address and no open port: it connects out (port
443) and keeps the connection. Only released versions take part; the first
connection binds a call to that installation's key — the Panorama's manager
releases it after a reinstall, or blocks a call, on `admin.html` (through
an SSH tunnel only, with the manager's password). The Panorama's visitors
sign in with a callsign, as on a station's own page (`[visitors] login =
false` opens it to everybody); their call, address and what they opened are
logged, for the manager alone.

Install (as root, Debian 12 or 13): the libraries (`packaging/install.sh
--deps-only`), then

```sh
ionospotter-server-X.Y.Z-x86_64.AppImage --install-service   # the unit and the steps
ionospotter-server-X.Y.Z-x86_64.AppImage --apache-config spots.example.org   # the vhost
```

Everything else — the protocol, the configuration, the comparison, the
security: [`docs/SERVER.md`](docs/SERVER.md); the page: the manual's
[IonoSpotter Panorama](docs/MANUAL.md#the-ionospotter-panorama).

## Reference

### The spot archive

The **spot archive** (`[archive] dir=`, empty = off; `enabled=true` without a
dir = `~/ionospotter-spots`) keeps every spot of the modes `[feed] archive=`
routes (default all): a gzip file a UTC day, `YYYYMMDD-spots.gz`, one tab-separated
line a spot (time UTC, kHz, call, mode, dB, WPM or baud, band, source — local,
the worker or peer it came from, or `(not CQ)` for a station heard not
calling), appended once a minute; `zcat` reads a
day whole, and a crash loses at most the last minute.

### The callsign filter

The **callsign filter** (`[filter] call=`, `regex=`) is IP-rotator's DX
filter: part of a call (any case), or a regular expression (any case);
**Bad calls** (`[filter] bad=`) leaves calls out the other way:
prefixes or whole calls, comma-separated (`UA9, OK1ABC, 3B8` — a prefix
drops every call that starts with it, a whole call also drops it with a
/part), and a word of four letters or more is matched against the call's
DXCC name as the map has it (`Russia` drops European and Asiatic Russia,
Kaliningrad, Franz Josef Land and Belarus as Belorussia).
Only the calls that match go anywhere — the rest are dropped right where they
are decoded, so they make no spot on the telnet feed or to the RBN, no dot on
the map and no count in the statistics; peers' and workers' spots are held to
it too. Empty = every call passes. Bad calls may also be separated by
semicolons. `[filter] mycall` (with `mycall_diff`, 0–3, default 2) drops the
near-busts of the feed's own call; `call_enabled`, `bad_enabled` and
`good_enabled` switch each filter off and keep its values.

### The station's PTT

While your own transmitter is on, the receiving antenna hears its splatter
and the decoders would read it as signals. A station controller — a logger,
a sequencer, a script — can tell IonoSpotter: `{"tx":true}` just before it
keys the transmitter, `{"tx":false}` when it unkeys.

```sh
curl --json '{"tx":true}'  http://192.168.1.10:8074/api/ptt    # → {"tx":true}
curl --json '{"tx":false}' http://192.168.1.10:8074/api/ptt    # → {"tx":false}
```

The body is exactly that object (spaces allowed, `Content-Type:
application/json`, 64 bytes at most); anything else is 400 or 415. While it
transmits, every CW and RTTY pipeline of this IonoSpotter is held: the IQ
that comes in is not decoded, every decoder keeps its state, and decoding
resumes about 300 ms after `{"tx":false}` (the T/R relay's settling), so
the station answering you is read from its first characters. A block of IQ
takes the state as it comes in, so a decoder that runs seconds behind holds
exactly the over. A hold lasts 30 s at most: an over longer than that, or a
controller that never sent `{"tx":false}`, decodes the live band again
(and the log says so). Repeating `{"tx":true}` does not lengthen it. FT8,
FT4, JS8, WSPR, JTTY and OHF are not held (their own codes reject what the
splatter makes), nor is the waterfall. A hub passes the state to its
workers in the IQ it sends them, so the controller talks to the hub alone.

No sign-in: a controller has no cookie. Instead the request must come from
the local network — 127.0.0.0/8, ::1, 10.0.0.0/8, 172.16.0.0/12,
192.168.0.0/16, 169.254.0.0/16, fc00::/7, fe80::/10, whatever
`settings_from` and `free_from` say — not through a proxy, asking for this
machine by its address or name, and not from another site's page in a
browser ([docs/WEB-SECURITY.md](docs/WEB-SECURITY.md) "The station's
PTT"). The HTTPS port takes it too. `status.json` `ptt` says whether the
station transmits, how many overs since the start, the last one's time, how
it came (`http` or `hub`) and how many of the decoders are held now; Status
→ Details shows it once a PTT came. The first over is said once in the
log.

### The NTP server

`[ntp]` gives the home network UTC averaged from the long-wave time signals a
band receives (`LF=138000 time,rate=192`), each signal's way here and the
receiver's delay taken off. Off by default; Settings → System → **NTP server**.
It asks no other server and never sets this computer's clock.

```ini
[ntp]
enabled=true
port=123              ; under 1024: the service needs a right for it (docs/NTP.md, "Port 123")
path_us=              ; antenna → computer, µs; blank = worked out (about 1000 at 192 kHz)
```

Private addresses alone are answered; allow UDP 123 from the LAN in the
firewall. More: `docs/NTP.md`.

### The shared IQ

`[share]` makes this PC a Red Pitaya for the other programs of the home
network (HPSDR Protocol 1 as Pavel Demin's `sdr_receiver_hpsdr`, UDP 1024;
off by default). Settings → Receiver → **Share the IQ**: the switch, a
table of the bands received × IN1 | IN2 (a phased band has both), the
input a program that cannot choose one gets, and the programs streaming
now, each with **Stop**.

```ini
[share]
enabled=true
bands=                ; blank = every band on every input it has; "20m, 40m:1, 10m:12"; none
default_input=1       ; for CW Skimmer Server, Thetis, SDR Console (they send no input)
clients=4             ; programs at once (1–8), 2 from one address
mbps=200              ; all of them together (a program on this PC not counted)
```

In the program: this PC's **wired** address (a Wi-Fi interface does not
answer a broadcast discovery), and its frequency calibration at **1.0**
(IonoSpotter has corrected the board's clock already). Allow UDP 1024 in
this PC's firewall — from the programs' PCs only on a network you do not
trust: Protocol 1 has no sign-in. A receiver set to a band's centre at the
band's rate (the table says "set the program to …") gets the band's IQ as
the board sent it; a receiver anywhere else in a band, at any of the four
rates, gets it through IonoSpotter's DDC — the band's own part (±0.45 of
its rate, zeros past it), and a new one only while the CPU has room and no
thermal or load guard holds a decoder off. A program
that takes "the first free board" may find the board's own IP B free and
take that: give it this PC's address. A band a program takes stays received
outside its schedule and while Closed bands or the CPU's thermal guard would
stop it, never past the board's own thermal guard. Another IonoSpotter
takes a share only by its address (`[radio] host=`), never with `auto`,
and phases a band shared on both inputs (`in=12` or `ip=ab`: a share has
one address, IP B's receivers come from it too). Statistics → **Shared
IQ**: the programs and receivers, the CPU and Mb/s, the zeros — the LAN and
the manager only.
[`docs/SHARE.md`](docs/SHARE.md) has the wire, the rules that keep the data
whole, the DDC and what it costs.

### Data for development

**Data for development** (`[datalog]`, Settings → System, advanced; off by
default): beside the IQ recording or without it, each start opens
`<dir>/YYYYMMDD-HHMMSSZ/` (`dir` default `/var/tmp/ionospotter-data`) with
what the decoders saw and decided, every line written at once —
`meta.jsonl` (the version, the config's text and the bands at the start,
then status.json once a minute), `words-cw.wtap` / `words-rtty.wtap` (every
CW v4 and DeepRTTY word as the evidence extractor gets it) with
`words-<band>.map` (which words each band took), `callev-<band>.jsonl` (the
extractor's decisions, each spot with how sure it is of the call: `p`, the
calibrated `pcal` and `reads` — docs/EXTRACTOR.md "How sure"), `tap-<band>.log` (the text extractors' input,
`ionospotter-tap-replay`), `decodes-<band>.log`, `spots-YYYYMMDD.tsv` (every
spot, ms; on a phased band its last columns: antenna B over A in dB as the
combiner measured it on the station, `held` — 0 not held, 1 held, 2 held and
measured on its keying — and `how`, the method that combined it: mrc, mvdr,
a, b or fixed; an RTTY pipeline writes its own `-rtty` tap, decodes, map
and callev files), `rbn-<host>-<port>-YYYYMMDD.txt`
(the RBN's telnet feed under `[feed] call`, each line after its arrival in
unix ms) and, for a band on both antennas, `phase-<band>.jsonl`: a `state`
line every 10 s (the band's sums, every noise group, every channel that
holds something), a line at once for each event (the mode, the watchdog,
antenna B missing, a group's reference antenna or null, a channel's guard,
the hand-set channels) and a `digi` line for every FT8/FT4 cycle under
`[phase] digital` (merged JS8: for each period that held a frame) —
roughly 20–60 MB a day a band. `what=` picks some
(meta, words, trace, tap, decodes, spots, rbn, phase); `rbn=` other feeds
(`telnet.reversebeacon.net:7001` is the RBN's FT8). The words take a few GB
a day on busy bands (Statistics → *Disk* shows what it and the rest of
IonoSpotter's data take). Once the disk under `dir` is **80 % full**
(df's Use%, read every 10 s) `when_full=` decides, and nothing else can be
set: `stop` (the default) keeps nothing more — every file of the running
session drops its lines — until the disk is under 78 %; `delete` deletes
the oldest session directories, one at a time (only directories named
`YYYYMMDD-HHMMSSZ` under `dir`, never the running one), and stops as `stop`
does once none is left. Each change is a `disk` line in `meta.jsonl`, and
Settings → System → Data for development shows the state. To replay one band's
extractor: `words-cw.wtap` as `words.wtap` and `words-<band>.map` as
`words.wtap.map` in a directory for `ionospotter-callev-replay`.

### Tools

| Binary | What |
| --- | --- |
| `ionospotter-hpsdr-probe` | Live check of a receiver: discovery, packet loss, effective rate, the strongest peaks at absolute frequencies, optional IQ dump |
| `tools/board-facts.sh HOST DIR` | What a Red Pitaya (or a compatible board) is, read over ssh with nothing written: the Zynq's id, the EEPROM, the image and its apps, the watchdog, the XADC — [`docs/BOARDS.md`](docs/BOARDS.md) |
| `ionospotter-replay` | Decode a recorded `.cf32` offline through the whole pipeline, with the feed traced |
| `ionospotter-tap-replay` | Replay a decode tap through the feed policy |
| `ionospotter-cw-bench` | CW decoder bench on synthetic keying |
| `ionospotter-phase-bench` | What two antennas give on a recorded pair: the combiner's numbers in time, MVDR and MRC side by side |
| `tools/phase-calls-bench.sh` | Recorded pairs replayed as antenna A, antenna B and each phasing mode: the CW calls and FT8 messages each way decodes — and FT8/FT4 on the antenna their window hears better, and merged (`[phase] digital`) |
| `tools/phase-truth-bench.sh`, `ionospotter-phase-truth` | Recorded pairs replayed phased with the combiner's samples dumped (`SKIM_DUMP_PHASE`), then measured: each transmission's SNR on antenna A, on antenna B and in the combination on the same samples, what one weight could have given, and what the combiner's own numbers and the spots said beside it (`tools/phase-truth-sum.py` compares runs) |
| `ionospotter-tci-probe` | IQ ingest from a TCI server (the engine still has a TCI client) |
| `ionospotter-callev-replay` | The evidence extractor's decisions on a word dump (`SKIM_CALLEV_TRACE`, `[datalog]`) |
| `ionospotter-ohf-sens` | How far down the OHF receiver hears (every gear, flat and Watterson channels) and what its search costs on noise |
| `ionospotter-ohf-ref`, `tools/fetch-libohf.sh` | The OHF port against open-hf-2800's own Rust modem, libohf (upstream's C SDK, MIT; fetched by its sha256, opened at run time, never linked or shipped): every gear and beacon from libohf into the streaming receiver and from ours into libohf, byte for byte, and the same noisy bursts to both — what each decodes and how its SNR and CFO read (gates `ohf-ref`, `ohf-ref-tx`, `ohf-ref-noisy`, skipped without the SDK) |
| `ionospotter-ft8-replay`, `ionospotter-js8-replay` | FT8/FT4 and JS8 on a recorded `.cf32` (`--b` a second antenna's, `--digital merged`) the product's way |
| `ionospotter-dcw4-bench`, `ionospotter-drtty-bench` | CW v4 and DeepRTTY speed and output on recorded IQ |
| `ionospotter-dcw4-ref`, `ionospotter-drtty-ref` | The networks' plain reference forward pass, for the gates |
| `ionospotter-rp-host` | The Red Pitaya agent built for this PC, run with `--sim` as a simulated board (the gates, page tests) |
| `ionospotter-wsprd`, `-ft8d`, `-js8d`, `-jttyd`, `-ohfd`, `-dbq` | Helper programs the spotter runs itself: the WSPR, FT8/FT4, JS8, JTTY and OHF decoders, the sandboxed spot-database search |

### Compare two skimmers (`skimmer-compare/`)

```sh
cd skimmer-compare
./capture-spots.sh -c YOURCALL -r <cw-skimmer-host>:<port>   # records local, remote and RBN feeds into logs/
./compare-web.py                                             # live comparison at http://localhost:8075/
```

`compare.ini` sets the labels, the remote's receive windows and the matching
defaults. `test-capture.py` and `test-compare.py` are offline self-tests.
It needs bash, curl and Python 3, standard library only.

### Files

| Path | What |
| --- | --- |
| `~/.config/ionospotter/headless.ini` | Settings (`headless.ini.bak-<UTC>`: the last 10 saved from the web page) |
| `~/.config/ionospotter/headless.env` | `SKIM_*` variables for the service (`--install-service`) |
| `~/.config/ionospotter/master.scp` | Super Check Partial call list (`.state` records the update rate limits) |
| `~/.local/share/ionospotter/headless/` | Decode logs (`[decode] log=true`), decode taps (`learn/`) |
| `~/.local/share/ionospotter/models/deepcw/` | DeepCW model (`--fetch-deepcw-model`), its LICENSE and NOTICE |
| `~/.local/state/ionospotter/stats.bin` | The statistics for the web page (a minute for 7 days, 15 min for 90 days, an hour for 2 years; `.v5` etc.: an older version's file, kept for an older build) |
| `~/.local/state/ionospotter/update.state` | [Updates](#updates): the last look at the releases, what is downloaded, kept, skipped |
| `<the AppImage>.prev` | the version an update replaced (*Back to* puts it back) |
| `~/.local/state/ionospotter/wspr.tsv`, `wspr/` | The WSPR spots of the last 24 h; the decoder's work directory (its hash table) |
| `~/.local/state/ionospotter/ft8/` | The FT8/FT4 decoder's work directory (a cycle's WAV while it is decoded) |
| `~/.local/state/ionospotter/js8/`, `js8-known.tsv` | The JS8 decoder's work directory (a period's WAV while it is decoded); the calls confirmed on JS8 in the last 90 days (a deep frame of one goes to the feed at once) |
| `~/.config/ionospotter/good-calls.txt` | Good calls uploaded on the page (MASTER.SCP's format) |
| `~/.local/state/ionospotter/spots.tsv` | The page's spot log |
| `~/.local/state/ionospotter/db/spots.db`, `analysis.db` | The spot database and the decoders' context (`[db]`) |
| `~/.local/state/ionospotter/rp-log.txt`, `rp-log.1.txt` | The managed Red Pitaya's own log and its kernel's (1 MB each) |
| `~/.local/state/ionospotter/ncdxf.bin`, `ncdxf-power.bin`, `ncdxf-known.tsv`, `ncdxf-status.csv` | The NCDXF beacons' history (22 MB) and that of their four powers (29 MB); how far each transmitter is off its frequency; NCDXF's list of those off the air (only with `[ncdxf] list=true`) |
| `~/.local/state/ionospotter/manager.pw`, `visitors.tsv`, `visitors-failed.tsv` | The manager's password (scrypt); visitors' sign-ins and refusals |
| `~/.local/state/ionospotter/inbox.tsv` | The messages JS8 and OHF carried for the station (`[inbox]`, 0600; a saved OHF file stays in `ohf/files/`) |
| `~/.local/state/ionospotter/igate-packets.tsv` | The messages that went to APRS-IS, SondeHub and ohfd.org, the last 100 to each (Statistics → Passed on → What was sent) |
| `~/.local/state/ionospotter/igate-hist.tsv` | How many frames went to APRS-IS, SondeHub and ohfd.org, a line a UTC day (Statistics → Passed on) |
| `~/.local/state/ionospotter/aprsis.pass` | The igate's APRS-IS passcode (0600, set on the page; never in `headless.ini`) |
| `~/.local/state/ionospotter/ohfd_org.token` | ohfd.org's ownership token (0600, set on the page; never in `headless.ini`) |
| `~/.local/state/ionospotter/banner.img`, `speedtest.json`, `voacap/pred.bin`, `phase-<band>.bin` | The page's picture; the last connection test; the VOACAP prediction; a phased band's history |
| `~/.local/state/ionospotter/rp/` | The Red Pitaya's SSH key and host keys (managed board), the board last found (`board`) |

### Environment variables

`--list-switches` prints every `SKIM_*` switch the engine reads. The ones set
at start are logged and listed in `/status.json` (`switches`); a `SKIM_*`
name the engine does not read is warned about.

| Variable | Effect |
| --- | --- |
| `SKIM_CW_V1=1` | Use the classical CW decoder |
| `SKIM_CW_ENGINE=v1\|v2\|v3\|v3.1\|v4\|deepcw` | Pick the CW engine for this run |
| `SKIM_TONE_SPLIT=1` | Decode two stations in one channel separately — opt-in, awaiting its live validation |
| `SKIM_TONE_FOCUS=1` | Narrow the channel filter onto a lone carrier (implies the splitter) — same status |
| `SKIM_ORT_LIB=<path>` | ONNX Runtime library for DeepCW (e.g. a system one with CUDA) |
| `SKIM_DEEPCW_DEVICE=cuda` | Run DeepCW on the GPU, when that library has CUDA |
| `SKIM_DEEPCW_MODEL=<path>` | Take the DeepCW model from somewhere else |
| `SKIM_SCP_URL=<url>` | Take the call list from somewhere else |
| `SKIM_UPDATE_URL=<url>` | Look for releases at a mirror of the GitHub API instead (a `file://` one for the gate) |
| `SKIM_DEEPCW_URL=<url>` | Fetch the DeepCW v1 model from a mirror |
| `SKIM_VOACAPL=<path>` | Run this voacapl instead of the one on PATH |
| `SKIM_VOACAP_SSN_URL=<url>` | Take NOAA's predicted sunspot numbers from somewhere else |
| `SKIM_NCDXF_URL=<url>` | Take NCDXF's list of the beacons off the air from somewhere else |
| `SKIM_EXTRACT=fast\|balanced\|strict\|v2\|gated\|learned\|current` | CW v4's extractor for this run (`current` = the text extractor, benches only) |
| `SKIM_EXTRACT_SHADOW=<preset>\|none` | A shadow extractor for this run (overrides `[decode] extractor_shadow`) |
| `SKIM_EXTRACT_SHADOW2=<preset>\|none` | The second shadow extractor for this run (overrides `[decode] extractor_shadow2`) |
| `SKIM_EXTCMP_RBN=host:port` | The RBN telnet the extractors' comparison logs in to (the gates' stand-in) |
| `SKIM_PATT3CH_URL=URL` | Where the Gated Rule's `patt3ch.lst` is fetched from (the gates' stand-in) |
| `SKIM_ENGINE_THREADS=N` | Threads a band's engine uses, fixed (overrides `[decode] engine_threads`; 0 = automatic, as by default) |
| `SKIM_DL_DISK_PCT=N` | Take the disk as N % full for `[datalog]`'s guard (the gates' stand-in) |
| `SKIM_SHARE_BIND=addr:port` | Bind the shared IQ there instead of 0.0.0.0:1024 (the gates' stand-in) |
| `SKIM_SHARE_ORPHAN_S=N` | Seconds of ICMP unreachable before the shared IQ stops a program's stream (default 10) |
| `SKIM_SUPERVISED=1` | A restart exits with code 75 for the supervisor instead of re-executing |

The decoder and the feed have more `SKIM_*` switches for the live-air work;
[`docs/LIVE-AIR.md`](docs/LIVE-AIR.md) describes them.

## Build

Requirements: GLib/GIO ≥ 2.74, libsoup 3, libwebsockets, libcurl ≥ 7.85, OpenSSL ≥ 3 (libcrypto), SQLite ≥ 3.40, zlib,
FFTW (single and double precision), `meson` and `ninja`; `gfortran` for FT8/FT4
(WSJT-X's decoders are Fortran — without it the build leaves FT8 out,
`-Dft8=enabled` makes it required); a C++20 compiler and Boost's headers
(1.81: `libboost1.81-dev` on Debian 12, `libboost-dev` on 13) for JS8
(JS8Call-improved's decoder — without them JS8 is left out, `-Djs8=enabled`
makes it required). On Debian 12/13:

```sh
sudo apt install meson ninja-build gfortran g++ libboost1.81-dev libglib2.0-dev libsoup-3.0-dev \
                 libwebsockets-dev libfftw3-dev libcurl4-openssl-dev libssl-dev libsqlite3-dev zlib1g-dev
git clone https://github.com/ok1hra/ionospotter.git
cd ionospotter
meson setup build
meson compile -C build
meson test -C build            # offline gates, no radio needed
```

The build produces `build/ionospotter` and the tools below. It is a
development build — its version ends in `-dev` — and an IonoSpotter Panorama
does not take its spots: only the released AppImages upload there.
`packaging/appimage/build.sh` builds the AppImage in a Debian 12 container
(podman) and runs every gate there first; `packaging/appimage/smoke.sh`
checks the result, here or in a clean Debian 12 (`--container`). The `golden`
gate replays recorded real air through the whole engine and needs inputs
that are not in git; without them it reports SKIP
([`tests/golden/README.md`](tests/golden/README.md)).

### Making a release

1. Set the version in `meson.build` (`version : 'X.Y.Z'`), renew the
   built-in NOAA sunspot prediction (`tools/update-ssn.sh`, VOACAP without
   the internet) and commit.
2. `packaging/appimage/build.sh` — the AppImage in a Debian 12 container
   (podman), every gate run there first (the golden one where its inputs
   are); `packaging/appimage/smoke.sh dist/*.AppImage --container --fetch`.
3. Tag and push: `git tag -a vX.Y.Z -m "release: vX.Y.Z"`,
   `git push origin main vX.Y.Z`.
4. `gh release create vX.Y.Z --verify-tag --title "IonoSpotter X.Y.Z"
   --notes-file packaging/release-notes/vX.Y.Z.md dist/ionospotter-X.Y.Z-x86_64.AppImage`
   (CI creates the release from that file itself if nobody has yet, and
   smoke-tests the AppImage in clean debian:12 and debian:13).
   The running IonoSpotters update to it ([Updates](#updates)) only from this
   asset, named exactly `ionospotter-X.Y.Z-x86_64.AppImage`, of a
   release that is not a draft or a prerelease — a prerelease is for
   testing by hand.
   CI (`.github/workflows/build.yml`) builds and smoke-tests the AppImage on
   the tag as well and attaches its own build to the release.
   CI builds `ionospotter-server-X.Y.Z-x86_64.AppImage` beside it (the same
   container, `packaging/appimage/smoke-server.sh`) and attaches both.
5. Sign the files the release finally holds (after CI, which replaces the
   assets with its own build; both AppImages, one key) — with the release key: minisign's password on
   it, never on GitHub or CI, never readable by the user an IonoSpotter
   runs as. `tools/sign-release.sh` does all of it: it refuses while CI
   still runs, checks the download against the release's sha256, takes the
   secret key from the clipboard (else pasted into the terminal) and the
   password pasted into the terminal — not shown, answered with a star a
   character and the count, going on by itself when the paste ends, the
   clipboard cleared after each (`--ask` = minisign asks for the password),
   hands both to minisign through pipes, checks the signature
   and its trusted comment against `packaging/ionospotter.pub` and only then
   uploads the `.minisig` (`--dry-run`: nothing uploaded). A release built
   here without CI (the tag's run cancelled, the AppImages from
   `packaging/appimage/build.sh` attached by hand): `--local` takes a
   cancelled or failed run only when every asset is byte for byte the file
   of the same name in `dist/`. By hand:

   ```sh
   gh release download vX.Y.Z -p 'ionospotter-X.Y.Z-x86_64.AppImage' -D /tmp/rel
   minisign -Sm /tmp/rel/ionospotter-X.Y.Z-x86_64.AppImage -s ~/.minisign/ionospotter.key
   gh release upload vX.Y.Z /tmp/rel/ionospotter-X.Y.Z-x86_64.AppImage.minisig
   ```

   The secret key need not be on this machine's disk: minisign reads it
   from a pipe as well as from a file. From the clipboard (Wayland:
   `wl-paste`, wl-clipboard; X11: `xclip -o -selection clipboard`):

   ```sh
   minisign -Sm /tmp/rel/ionospotter-X.Y.Z-x86_64.AppImage -s <(wl-paste)
   ```

   or pasted into the terminal — `-s <(cat)`, paste both lines of the key,
   Enter, Ctrl+D; then minisign asks for its password. Never put the key
   into the command line itself (`printf '…' | …`): it would stay in the
   shell's history. Clear the clipboard afterwards (`wl-copy --clear`) — a
   clipboard manager keeps a history. The key file is encrypted with its
   password (scrypt), so the password is what guards it: a strong one,
   never written next to the key.

   minisign's own trusted comment names the file — the updater requires
   that. Until the `.minisig` is there the running IonoSpotters refuse the
   release and try again the next day. The public key (CC75DAD715F2C9BC) is
   in `src/headless/release_keys.h`, `packaging/install.sh` and
   `packaging/ionospotter.pub`; a new key goes into all three, beside the
   old one until every installation has it.

## Credits

> **This is a fork.** It is maintained by Dan, OK1HRA, from
> [OK1BR/skimmer-for-linux](https://github.com/OK1BR/skimmer-for-linux).
> Skimmer for Linux is the work of Richard Fakenberg, OK1BR; the fork has
> dropped its GTK application. Please report problems with the fork in
> [its issues](https://github.com/ok1hra/ionospotter/issues), not upstream;
> pull requests are welcome too ([CONTRIBUTING.md](CONTRIBUTING.md)).

IonoSpotter (this fork) is developed by **Dan, OK1HRA**, with the
generous support of **Vojtěch Bubník, OK1IAK**, and **Pavel, OK2PMU**. It is built on the original
[Skimmer for Linux](https://github.com/OK1BR/skimmer-for-linux) by
**Richard Fakenberg, OK1BR** ([rifak.cz](https://rifak.cz)) — the engine, the
channelizer, the CW and RTTY decoders, callsign validation and the spot
pipeline are his. It runs on the decoders and the work of many other
authors; many thanks to all of them. The code changes of the fork were
written with the help of Claude Code.

### Decoders and code built in

| What | Used for | Authors | Licence |
|---|---|---|---|
| How IonoSpotter's agent runs on a Red Pitaya since 0.14 (`rp/agent/`, `src/headless/rp_manage.c`): a CPU each for the ring's reader and the sender, the slots' positions shown once a batch (0.15), the checks of a card's `start.sh`, SSH by key alone, one IP address — and the report that led to losses nobody counted | the receiver on the board — [REDPITAYA.md](docs/REDPITAYA.md#the-reader-and-what-it-loses-agent-014) | Pavel OK2PMU (the ideas and the measurements; the code is IonoSpotter's) | GPL-3.0-or-later |
| Skimmer for Linux engine | channelizer, CW v1/v2/v3, RTTY, callsigns, spots | Richard Fakenberg OK1BR | GPL-3.0-or-later |
| The station's PTT over HTTP (`POST /api/ptt`, [pull request #1](https://github.com/ok1hra/ionospotter/pull/1)) | CW and RTTY held while the station transmits — [The station's PTT](#the-stations-ptt) | S53ZO | GPL-3.0-or-later |
| [WDSP](https://github.com/dl1ycf/pihpsdr) (subset, `vendor/wdsp/`) | FIR design, resampler | Warren Pratt NR0V; Linux port John Melton G0ORX/N6LYT; via piHPSDR (Christoph van Wüllen DL1YCF) | GPL |
| [WSJT-X](https://wsjt.sourceforge.io) 3.0.2 wsprd (`vendor/wsprd/`) | the WSPR decoder (`ionospotter-wsprd`) | Joe Taylor K1JT, Steven Franke K9AN; `fano.c` Phil Karn KA9Q; `nhash.c` Bob Jenkins | GPL-3.0 |
| [WSJT-X](https://wsjt.sourceforge.io) 3.0.2 FT8/FT4 (`vendor/wsjtx-ft/`) | the FT8 and FT4 decoders (`ionospotter-ft8d`) | Joe Taylor K1JT, Steven Franke K9AN, Bill Somerville G4WJS and the WSJT-X team | GPL-3.0 |
| [WSJT-X](https://github.com/WSJTX/wsjtx) 3.3 (v3.3.0-beta14) JTTY receiver (`vendor/wsjtx-jtty/`) | the JTTY decoder (`ionospotter-jttyd`, our C driver on its receive context) | Joe Taylor K1JT and the WSJT-X team | GPL-3.0 |
| [JS8Call-improved](https://github.com/JS8Call-improved/JS8Call-improved) decoder core (`vendor/js8call/`), built without Qt with [WIFILT](https://github.com/ok1hra/wifilt)'s decoder shim | the JS8 decoder (`ionospotter-js8d`) | JS8Call by Jordan Sherer KN4CRD; the C++ port by the JS8Call-improved team; the shim Dan OK1HRA | GPL-3.0 |
| [Eigen](https://eigen.tuxfamily.org) 3.4 (the part `<Eigen/Dense>` uses, in `vendor/js8call/`) | one small solve in the JS8 decoder | Benoît Jacob, Gaël Guennebaud and the Eigen contributors | MPL-2.0 |
| [WIFILT](https://github.com/ok1hra/wifilt) JS8 protocol module and JSC dictionary (`web/js8/`) | the JS8 palette: frames to messages, the compressed text | Dan OK1HRA; the dictionary from JS8Call | GPL-3.0 |
| [deepcw-engine](https://github.com/e04/deepcw-engine) narrow model (`weights/deepcw-v4-narrow.bin`) | the CW v4 network's weights, and the CW palette's | e04 | MIT |
| [web-deep-cw-decoder](https://github.com/e04/web-deep-cw-decoder) front end (`web/cw/deepcw-net.js`: the STFT and the narrow input, after its `spectrogramUtils.ts`) | the web page's CW palette | e04 | MIT |
| [CWformer](https://github.com/parsimo2010/CWformer) field v5 web receiver (`web/cwformer/`: the model `int8.onnx`, its start state, `receiver.mjs`; unchanged, pinned in `web/cwformer/VENDOR.md`) | the CW palette's second decoder (F) beside DeepCW | Harris Butler (parsimo2010) | MIT |
| [ONNX Runtime Web](https://onnxruntime.ai) 1.31.1 (`web/cwformer/vendor/`: `ort.wasm.min.mjs` and its WebAssembly, unchanged) | runs CWformer in the browser | Microsoft | MIT |
| deepcw-engine's posterior stitcher (`dcw4_stitch.c`, a port) | CW v4: the network's output to characters | e04 | MIT |
| [SDRIAK](https://github.com/bubnikv/sdriak) fused DeepCW kernel (`dcw4_kernel.c`, `dcw4_enc_*.c`, a C port; its encoder now `conformer.inc`, shared with DeepRTTY) and `tools/deepcw_narrow_extract.py`; the int8 recipe of his [subnoise](https://github.com/bubnikv/subnoise) (`conformer_q8.inc`, `dcw4_enc_q8_*.c`) | the CW v4 forward pass on the CPU, in int8 where the CPU has VNNI; CW v4 follows SDRIAK's DeepCW analysis ([DeepCW.md](https://github.com/bubnikv/sdriak/blob/master/decoder_modules/cw_engine/DeepCW.md)) | Vojtěch Bubník OK1IAK | GPL-3.0-or-later |
| CW v4's call reader (`dcw4_callread.c`) and the evidence extractor (`callev.c`) | calls read against MASTER.SCP; spots from the words as evidence | Dan OK1HRA | GPL-3.0-or-later |
| Extractor v2 (preset `v2` of `callev.c`) and its synthetic bench (`tools/pileup-sim/`, `tools/callev-bench/`) | fewer callers spotted as runners, fewer wrong calls — [`docs/EXTRACTOR-V2.md`](docs/EXTRACTOR-V2.md) | the idea: Rudy N2WQ's proposals *CW/RTTY Skimmer from First Principles* and *Getting callsigns and roles right: from skimmer to cluster*; the synthetic-truth method and [pathsim](https://github.com/bubnikv/pathsim) (a C++ port of AE4JY's PathSim, run as an external tool): Vojtěch Bubník OK1IAK; the direction, the recordings and the choices: Dan OK1HRA | GPL-3.0-or-later |
| [SparkGap](https://github.com/hotairfred/SparkGap)'s Gated Rule (`spot_rule2.py` and the `spot_rule.py` parts it uses, ported to C as `src/engine/gated.c`; checked spot for spot against the Python by `tools/gated-diff.py` and the gate `gated`) | the extractor `gated` — [`docs/EXTRACTOR-GATED.md`](docs/EXTRACTOR-GATED.md) | Chris White WX7V (the rule), with additions by Fred Krause WF8Z | GPL-3.0 |
| The Reverse Beacon Network's call patterns ([patt3ch.lst](https://data.reversebeacon.net/downloads/patt3ch/patt3ch.lst)), **not shipped**, fetched weekly when the Gated Rule runs | the Gated Rule's reads by a call's shape | the RBN (CW Skimmer's pattern list, kept for RBN) | — |
| [DeepRTTY](https://github.com/e04/DeepRTTY) model (`weights/deeprtty.bin`) and its stream read-out (`drtty_merge.c`, `web/drtty/deeprtty.js`: the tokens, the overlap merger, ITA2 — a port of `rtty_stream.py`) | the DeepRTTY engine (`rtty:deep`) and the RTTY palette's DeepRTTY | e04 | MIT |
| [deepcw-engine](https://github.com/e04/deepcw-engine) model — **not shipped**, fetched on request | DeepCW v1 (`cw:deepcw`) | e04 | AGPL-3.0-only |
| [WebRTC](https://webrtc.googlesource.com/src) NetEq (`modules/audio_coding/neteq/`) and the signal-processing routines it calls (`common_audio/signal_processing/`, `third_party/spl_sqrt_floor/`), translated to JavaScript (`web/neteq/neteq.js`; pinned in `web/neteq/VENDOR.md`, checked bit for bit against the C++ by `tools/neteq-ref/`) | the waterfall's audio: the adaptive jitter buffer, time stretching and concealment between the socket and the loudspeaker | the WebRTC project authors; WebRtcSpl_SqrtFloor Wilco Dijkstra | BSD-3-Clause + the WebRTC patent grant (`web/neteq/LICENSE`, `PATENTS`); SqrtFloor public domain |
| [WIFILT](https://github.com/ok1hra/wifilt) RTTY-ICOM modules (`web/rtty/`) | the web page's RTTY palette and its classic decoder, whose ATC (automatic threshold correction) follows Kok Chen W7AY's "optimal ATC", as fldigi has it (the method, not its code) | Dan OK1HRA; the ATC's method: Kok Chen W7AY | GPL-3.0 |
| [IonoTTY](https://github.com/ok2zaw/IonoTTY) decoders A (ML) and B (ATC + Bayes) (`web/ionotty/rtty-dec.js`, a JavaScript port of `core/rtty_dec.c` and `core/front.c`, itself a port of this project's `decode_rtty.c`) | the RTTY palette's decoders A and B beside DeepRTTY and the classic one, and so the merge | Jan OK2ZAW | GPL-3.0-or-later |
| [WIFILT](https://github.com/ok1hra/wifilt) JTTY receive log (`web/jtty/`) | the JTTY palette: messages growing as WSJT-X shows them | Dan OK1HRA (RemoteQTH.com) | GPL-3.0 |
| [open-hf-2800](https://github.com/NT7S/open-hf-2800) (v0.7.1-beta.2, commit fe174cd): its receiver and its Deep-SNR beacons (OHFD) ported to C (`src/ohf/`), its test vectors and RX fixtures (`tests/ohf/`), its band plan profiles' calling frequencies (`src/headless/ohf_dials.c`); its C SDK libohf as the reference of `ionospotter-ohf-ref` (fetched, never shipped) | the OHF decoder (`ionospotter-ohfd`) | Jason Milldrum NT7S | MIT (`src/ohf/LICENSE`) |
| [WIFILT](https://github.com/ok1hra/wifilt) OHF port (`web/ohf/`, its commit in `web/ohf/VENDOR.md` — the source the C port follows; its `ohf-deep.js` follows the C's OHFD) and its L2 Wire v2 reading (`src/headless/ohf_l2.c` after `ohf-l2.js`) | the OHF palette in the browser; the frames, files and chats the station reads | Dan OK1HRA (RemoteQTH.com), after NT7S's open-hf-2800 | GPL-3.0 |
| open-hf-2800's `ohf-igate` (v0.7.1-beta.2: `aprs.rs`, `model.rs`, `sondehub.rs`, `directory.rs`) ported to C (`src/headless/igate.c`) | the igate: OHFD frames to APRS-IS by their schema, OHF's APRS stream re-pathed, OHFD balloons to SondeHub, the heartbeat and the spots of the OHFD Skimmer Directory | Jason Milldrum NT7S | MIT |
| [WIFILT](https://github.com/ok1hra/wifilt) JS8 → APRS-IS gate (`js8-aprs-gate.js`, `js8-aprs.js`, `js8-protocol.js`'s data frames and message assembly) ported to C (`src/headless/js8_aprs.c`, `js8_unpack.c`, `igate.c`) | the igate's JS8 @APRSIS GRID and CMD | Dan OK1HRA (RemoteQTH.com), after JS8Call's APRS-IS gateway | GPL-3.0 |
| [WIFILT](https://github.com/ok1hra/wifilt) JS8 inbox and relay rules (`js8-inbox.js`, `js8-relay.js`: who a message is for, `>` and `MSG TO:`, the call's shape) followed in C (`src/headless/js8_inbox.c`); its `js8-protocol.js` makes the gate's vectors (`tests/js8/make-inbox-vectors.js`) | the inbox: JS8 messages to the station put together | Dan OK1HRA (RemoteQTH.com), after JS8Call | GPL-3.0 |
| [IP-rotator](https://github.com/ok1hra/IP-rotator) map data, DXCC prefix aliases, DX filter (`web/map/`) | the azimuthal map, a call's DXCC, the callsign filter | Dan OK1HRA | the author's own, here GPL-3.0-or-later |
| [red-pitaya-notes](https://github.com/pavel-demin/red-pitaya-notes) FPGA build (`fpga/`: cores, modules, cfg, scripts; pinned in `fpga/VENDOR.md`) | the base of IonoSpotter's own bitstream for every board; the stock `sdr_receiver_hpsdr_122_88`, built from this tree | Pavel Demin | MIT |
| [fventuri/red-pitaya-notes](https://github.com/fventuri/red-pitaya-notes), branches `TRX-duo` (pinned 85f9a294 = v0.6.5) and `TRX-duo-125M-122M88` (2bc16364 = v0.7.2) — read, nothing copied (`docs/BOARDS.md`, `fpga/VENDOR.md`) | the TRX-duo's stock receiver (the port of Pavel Demin's 125-MHz `sdr_receiver_hpsdr` to the TRX-duo at 16 bits), which IonoSpotter keeps on the board, talks to and watches; how the board and its image are told apart, its reboot guard; the 24/25 and 4/5 fractions of the 125-MHz chain as in Pavel's and his receivers | Franco Venturi K4VZ | MIT |
| IonoSpotter's own bitstream (`fpga/projects/ionospotter_rp_*`, its blocks, `fpga/boards/`; a `.bit` a board shipped in the AppImage) | our modification of Pavel Demin's receiver: 24 slots on a 122.88-16 or a 125-14 Z7020, 8 on a 125-14 or a TRX-duo, each its own input, frequency and rate, the 125-MHz boards' exact rates by fractional filters (`fpga/projects/ionospotter_rp_122_88/filters/chain125.py`), a DMA ring with a hardware index in every word, ADC peaks and clips (`docs/FPGA.md`) | Dan OK1HRA, on Pavel Demin's cores | GPL-3.0-or-later (his cores in it: MIT) |
| [Natural Earth](https://www.naturalearthdata.com) 1:50m countries and borders (in `web/map/map50.js`) | the map's land and borders | Natural Earth contributors | public domain |
| [IBM Plex](https://github.com/IBM/plex) Sans Condensed and Mono (`web/fonts/`) | the web page's fonts | IBM Corp. | OFL-1.1 (`web/fonts/IBMPlex-LICENSE.txt`) |
| [Carbon Design System](https://carbondesignsystem.com): its values (`web/tokens.css`) and icons (`web/icons.svg`) | the web page's design: colours, type, spacing, symbols (`docs/DESIGN.md`) | IBM Corp. | Apache-2.0 |
| [Roboto Condensed](https://fonts.google.com/specimen/Roboto+Condensed) (`docs/fonts/`) | the letters of the block diagram | Christian Robertson, Google | Apache-2.0 |
| [ONNX Runtime](https://onnxruntime.ai) C API header (`vendor/onnxruntime/`); the CPU runtime in the AppImage | DeepCW v1 (loaded with `dlopen`) | Microsoft | MIT |
| [RNNoise](https://github.com/xiph/rnnoise) header (`vendor/rnnoise/`) | needed to compile WDSP only, not built | Jean-Marc Valin, Xiph.Org | BSD-3-Clause |
| [libspecbleach](https://github.com/lucianodato/libspecbleach) header (`vendor/libspecbleach/`) | needed to compile WDSP only, not built | Luciano Dato | LGPL-2.1 |

### Libraries it links

[GLib/GIO](https://gitlab.gnome.org/GNOME/glib) (LGPL-2.1-or-later),
[libsoup 3](https://gitlab.gnome.org/GNOME/libsoup) (LGPL-2.1-or-later),
[FFTW 3](https://www.fftw.org) (GPL-2.0-or-later),
[libcurl](https://curl.se) (curl licence, MIT-like),
[OpenSSL's libcrypto](https://www.openssl.org) (Apache-2.0; the manager's
password, the releases' signatures),
[libwebsockets](https://libwebsockets.org) (MIT),
[SQLite](https://sqlite.org) (public domain), [zlib](https://zlib.net)
(zlib licence), libgfortran for
`ionospotter-ft8d` and `ionospotter-jttyd` and libstdc++ for `ionospotter-js8d` (GPL-3.0-or-later with the
GCC runtime library exception); Boost's headers at build time (BSL-1.0).
The AppImage is put together with
[linuxdeploy](https://github.com/linuxdeploy/linuxdeploy) (MIT). The decoder
bitstream is built with AMD Vivado (`fpga/build.sh`; a build tool, nothing of
it is shipped but the `.bit` it makes).

### Data and services

- **MASTER.SCP** — the Super Check Partial database,
  [supercheckpartial.com](https://www.supercheckpartial.com), fetched and
  kept up to date at run time.
- **Pavel Demin** wrote [red-pitaya-notes](https://github.com/pavel-demin/red-pitaya-notes)
  (MIT) and its `sdr_receiver_hpsdr`, the receiver IonoSpotter talks to on
  the STEMlab 122.88-16 and the STEMlab 125-14; **Franco Venturi, K4VZ**,
  ported it to the TRX-duo ([fventuri/red-pitaya-notes](https://github.com/fventuri/red-pitaya-notes/tree/TRX-duo)).
- **Red Pitaya d.d.** makes the STEMlab boards; the model list of its
  hardware profiles ([RedPitaya](https://github.com/RedPitaya/RedPitaya),
  `rp-api/api-hw-profiles`, read, not copied) tells their variants apart.
  Red Pitaya and STEMlab are its trademarks, named here only to say which
  board. The TRX-duo is a Red Pitaya-compatible board, not Red Pitaya's.
- **The [Reverse Beacon Network](https://www.reversebeacon.net)** takes the
  CW and RTTY spots through its RBN Aggregator (the `[rbn]` port), and its
  telnet feed (`telnet.reversebeacon.net`, under `[feed] call`) is what
  Settings → Receiver → *Measure against the RBN* measures the clock's ppm by;
  while its Aggregator takes the spots, the Status page links the RBN's page
  of that spotter.
- **[APRS-IS](https://www.aprs-is.net)** and its servers
  ([aprs2.net](https://www.aprs2.net), `rotate.aprs2.net`) take the igate's
  frames, **[aprs.fi](https://aprs.fi)** by **Heikki Hannikainen OH7LZB**
  shows them (linked from the Status page) and its **aprsc** is where the
  passcode's hash comes from; **[SondeHub Amateur](https://amateur.sondehub.org)**
  (Project Horus / SondeHub) takes the OHFD balloons. APRS is a registered
  trademark of the late **Bob Bruninga WB4APR**.
- **[ohfd.org](https://ohfd.org)**, the OHFD Skimmer Directory by **Jason
  Milldrum NT7S** ([NT7S/ohfd-org](https://github.com/NT7S/ohfd-org), MIT),
  lists the station and takes its OHFD spots.
- **[NCDXF](https://www.ncdxf.org/beacon/)** (the Northern California DX
  Foundation) with the **IARU** and the volunteers at the eighteen sites runs
  the International Beacon Project; its schedule and its daily list of the
  beacons off the air (`IBPStatus.csv`, fetched once a day) are what the
  Statistics' beacons are measured by. The detector is IonoSpotter's own.
- **Philip Gladstone, N1DQ** runs [PSK Reporter](https://pskreporter.info);
  [WSPRnet](https://www.wsprnet.org) takes the WSPR spots;
  [wspr.aprsinfo.com](https://wspr.aprsinfo.com) is linked from the Status
  page for WSPR on a map.
- **VOACAP** (Voice of America Coverage Analysis Program, NTIA/ITS — not
  subject to copyright in the U.S.) predicts the bands from every DXCC to the
  station (`[voacap]`, the map's VOACAP layer and a DXCC's day after a call
  in the DX cluster). It runs as the system's
  [voacapl](https://github.com/jawatson/voacapl), its Linux port by **James
  Watson HZ1JW** (his changes CC0; Debian package `voacapl`, installed by
  `packaging/install.sh`) — run, not built in. The sunspot number is **NOAA
  SWPC**'s predicted smoothed SSN
  ([predicted-solar-cycle.json](https://services.swpc.noaa.gov/json/solar-cycle/predicted-solar-cycle.json)),
  fetched once a month; the list as it was at the release is built in
  (`data/`, public domain), so it works without the internet too. The wheel
  of a DXCC's day follows the idea of
  [VOACAP Online](https://www.voacap.com) by **Jari Perkiömäki OH6BG**
  (no code or data of it is used).
- **NOAA**'s general solar position equations (the fractional-year series for
  the declination and the equation of time) give the sunrise and sunset of
  the schedules (`src/headless/schedule.c`; the formulae, no code taken).
- **Leif Åsbrink, SM5BSZ** — [Linrad](https://www.sm5bsz.com/linuxdsp/linrad.htm)'s
  phasing window is the model for the two-antenna phasing's Fixed mode, its
  way of setting it up and the phasing panel (the idea; no code taken —
  `docs/PHASING.md`).
- **James Ahlstrom, N2ADR** — [Quisk](https://james.ahlstrom.name/quisk/)'s
  `waterfall_scroll_mode` is the model for the waterfall's fast top: the
  newest rows drawn taller, slowing to the normal speed further down (the
  idea; no code taken).
- **VE3NEA** wrote CW Skimmer Server, the reference used for the
  comparisons.

## Licence

GPL-3.0-or-later. See [`LICENSE`](LICENSE).
