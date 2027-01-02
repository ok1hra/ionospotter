# IonoSpotter — web interface manual

As of 2026-12-06 · IonoSpotter 0.11.2

## Introduction

IonoSpotter listens to the bands and reports who it hears, the way VE3NEA's CW Skimmer Server does — but on Linux and in more modes than CW: CW, RTTY, JTTY, FT8, FT4, JS8, WSPR and OHF. A Red Pitaya SDR receives up to 16 bands at once, from one antenna or two phased, and the spots go to its own telnet DX cluster feed, the RBN and PSK Reporter. Everything you see and set is in the web page the program serves itself — there is no desktop program. This manual walks through that page tab by tab. The screenshots were taken from a live station (OK1HRA, JO60, version 0.11.2) decoding real air on 160, 80 and 40 m at night.

> [!WARNING]
> **IonoSpotter is built and run on the Red Pitaya STEMlab 122.88-16 SDR (16-bit ADC, 122.88 MHz).** It also supports the **STEMlab 125-14** (14-bit ADC, 125 MHz; the Zynq-7010 board and the Z7020) and the **TRX-duo** (a Red Pitaya-compatible board, 16-bit ADC, 125 MHz) — each with its own bitstream, found when IonoSpotter connects ([The board](#the-board)) — a user runs a 125-14 on the air (IZ8JAI, January 2027), while our own work on it is simulated and timed only; the TRX-duo's agent and bitstreams were checked on a real board (2026-12), but it has not decoded a band on the air with IonoSpotter yet. The fast receivers (Fast RX) have a bitstream of their own on every board: 16 band slots + 4 fast receivers on the 122.88-16 and the 125-14 Z7020, the 4 fast receivers alone (no band decoded) on the Zynq-7010 boards. The 125-14 LL, TI and 4-Input, the 125-10, the 250-12 and the 65-16 are not supported.

### Opening the page

Open `http://<computer>:8074/` in any current browser. The page needs no internet connection: the map, fonts and scripts are built into the program. A new browser window always starts on **Status**; a reload keeps the tab you were on.

When IonoSpotter comes back as a new version (an update, a restart with another build), an open page reloads itself, so it never runs old scripts against a new program. It waits while something is in progress — unsaved changes in Settings, an open dialog or the tour, the sound playing, the cursor in a text field — and a bar at the top says a new version runs and offers **Reload**; once that is over it reloads by itself (unsaved Settings only by the button, as reloading drops them). The reload is a hard one, as Ctrl-F5: every file of the page is fetched anew, past the browser's cache. An update and a restart from the page also keep the telnet connections — the spot feed's clients and the RBN Aggregator stay connected and logged in and only miss the spots of the restart's seconds (a crash, systemd's restart or a reboot still drop them).

### On Windows: WSL2

IonoSpotter is a Linux program, but it also runs on a Windows PC inside WSL2, the Linux that Windows itself can install: IZ8JAI runs it that way with a STEMlab 125-14 and sends its spots to the RBN (January 2027). We have not tried it ourselves. Install it in the WSL2 distribution (Ubuntu or Debian) as on any Linux PC ([Install](../README.md#install)). What differs:

- **The UDP buffer** is the distribution's, not Windows'. Set `net.core.rmem_max` to 16 MB inside WSL2 with the command from [Install](../README.md#install), run `wsl --shutdown` in Windows, start the distribution again and check it with `sysctl net.core.rmem_max`. With the small default (about 208 kB), a few tenths of a percent of the IQ can get lost.
- **The Red Pitaya's address.** By default WSL2 sits behind a network of its own, where the search for boards (`auto`, *Find Red Pitayas*) does not reach your LAN. Type the board's address as the host in Settings → Receiver.
- **The page** opens in Windows at `http://localhost:8074/`. For other computers on the LAN, and for the telnet feed on port 7300, Windows 11 (22H2 or newer) can give WSL2 the PC's own network: `networkingMode=mirrored` under `[wsl2]` in `.wslconfig`, and the ports allowed in the Hyper-V firewall ([Microsoft's guide](https://learn.microsoft.com/en-us/windows/wsl/networking)). A port forwarded with `netsh interface portproxy` works too, but never forward one from the internet that way: every visitor then seems to come from your own PC, counts as *at home* and is not asked to sign in.
- **Keeping it running.** Windows stops a distribution with no window open, even while the IonoSpotter service runs in it. Keep its window open, or set `instanceIdleTimeout=-1` under `[general]` in `.wslconfig` ([Microsoft's list of settings](https://learn.microsoft.com/en-us/windows/wsl/wsl-config)), and do not let the PC sleep. The service needs systemd: `systemd=true` under `[boot]` in `/etc/wsl.conf` where it is not on already.

### Who sees what

The page shows itself differently to three kinds of visitors.

| Visitor | Who it is | What they get |
| --- | --- | --- |
| At home | An address from `free_from` (by default the private networks: your LAN) | Status, Statistics and the Waterfall in full, every machine reading included |
| From outside | Any other address | The page, but status, spots and the waterfall only after signing in with a callsign; of the machine readings only the CPU load and lost IQ; may have to wait for a free seat |
| Manager | An address from `settings_from`, signed in with the manager's password | Everything above plus **Settings**, the log in it |

### Signing in as a visitor

A visitor from outside sees a sign-in card over the page's picture. They type their callsign (3–15 characters of A–Z, 0–9 and `/`, at least one digit and one letter) and get a cookie valid for 30 days. Their call then shows in the header, and if they are in another DXCC entity a star marks them on the map. The station's manager sees every visit in Settings → Log and in Statistics.

When the station limits its visitors (Settings → Visitors → Access), each browser window holds a *seat*. A full station shows an "access" card that says why (one window per address, all seats taken, or the time limit reached) and retries every 15 seconds by itself.

### Signing in as the manager

The **MANAGER** link in the menu is shown only to an address that may manage. It asks for the manager's password. Until a password exists, the program writes a one-time setup code into its log; `ionospotter --set-password` sets one from the command line. Five wrong tries a minute lock the address out for that minute.

## The top bar

The bar along the top is the same on every tab: who this station is, whether the receiver streams, how loaded the machine is, and how many are here. After the receiver's state, its items stand apart with a line between them: `CPU 19 % 64 °C | telnet 2 | OPs 5 | v0.18.1`. The pages themselves are down the left edge ([The menu](#the-menu)); on a phone the bar has two lines (three with the long-wave time), the last one scrolling sideways.

![The top bar: call, locator, feed address, receiver state and CPU](manual/header.png)

| Element | What it shows or does |
| --- | --- |
| Logo, callsign | A click opens the logo's card: what IonoSpotter is and a link to its sources |
| Locator (`JO60`) | The station's grid square; visitors from outside see only its four characters |
| Arrow after the locator | Unfolds the page's picture (see below); a click anywhere on the bar that is not a link or button does the same |
| `telnet host:port` | The spot feed's address; a click opens it in a telnet client |
| an envelope and `2 new messages from OK2ABC` | Messages JS8 or OHF carried for the station's call — amber and pulsing while some are new to this browser, a quiet envelope and `N` once read; a click lists them ([Messages to the station](#messages-to-the-station)). Only on the home network and for the signed-in manager, never for a visitor from outside |
| `20:27:00 UTC Thu 31 Dec 2026` | Only while the station takes its time from the long-wave signals: that time and date, right whatever this device's own clock says ([Time signals](#time-signals)). Grey while no station is heard and the clock goes on by itself |
| Green dot, "receiving N bands" | The receiver streams (*7 bands of 10*: the other three rest in the [band rotation](#band-rotation)); the tip names the source, the bitstream, the streams and the clock correction. Red or grey = the receiver is offline |
| CPU %, °C | IonoSpotter's load as a share of the whole machine, its helper decoders included; the hottest CPU sensor (under 70 °C fine, 70–85 °C warm, above hot). The tip splits the spotter's own threads from its helpers |
| `SHACK 21.5 °C \| ATTIC 4.2 °C` | One or two values from the station's MQTT broker — a temperature, a voltage, whatever the manager chose (Settings → Station → MQTT value), each with the words before and after it. The tip says how long ago it came; dimmed while the broker is not reachable (the last values). Not there until set up |
| telnet N | Clients connected to the feed now |
| OPs N | The operators and visitors online: the windows of this page open now, yours too |
| vX.Y.Z | The version of IonoSpotter running; the tip gives the whole build |

The CPU load is shown to everyone, visitors from outside included; the other machine readings (packets/s under Details) only at home and to the manager. The IQ lost is in Statistics (Losses) and under Details, the CW decoder under Details.

### Messages to the station

IonoSpotter watches JS8 and OHF for who a message is for. One for the station's call — or for another call, or a group the manager added (Settings → Station → Inbox: *Calls*, *Groups*) — is kept, and the top bar's **envelope** says how many are new: **amber, pulsing** while there are some this browser has not shown yet (the tab's title then starts with `✉ N`; in a low, wide window the folded bar's strip turns amber), a quiet envelope once they are read. A click opens the list, newest first: the time (UTC), who sent it → to whom (*via* the station that relayed it, or that it was left with), the mode, band, frequency and SNR, what it was (JS8's command — `MSG`, `SNR?`, `>` —, OHF's `DGRAM`, `CHAT`, `FILE`) and the text. Shown there, they count as read in this browser; another browser, another operator's, still shows them new. The manager may delete one (×) or all of them (*Delete all* — for everyone) and downloads a file OHF brought (it is never opened on the page).

What counts as a message for the call:

- **JS8** — a message directed to it (`OK2ABC: OK1ABC HELLO …`, `MSG`, `SNR?` and the like, a group `@EMCOMM` the inbox watches), one relayed for it (`OK2ABC: OK1XYZ>OK1ABC …`) and one left with another station for it (`MSG TO:OK1ABC …`), put together from all its frames. A message with a frame not heard is kept with `…` where it is missing and marked *part*; one whose JS8 checksum does not match is marked *checksum wrong*; a sender decoded deep under the noise and not confirmed yet is marked *unconfirmed*. JS8Call's automatic answer to a heartbeat is not kept.
- **OHF** — a datagram, a link's chat (its pieces in one message while they come) or a file sent to it — the file kept by OHF (Settings → Decoders → OHF, *keep on the disk*); one not whole is marked *part*.

A call in any form is the same station: OK1ABC is also OK1ABC/P, OL/OK1ABC and OHF's OK1ABC-7. A visitor from outside never sees that there are messages, nor the messages.

### The menu

The pages stand down the left edge, an icon over its name; the one open is lit and marked in blue. On a phone they are along the bottom — Status, Statistics, Waterfall, Settings, and **More** for the rest.

- **Status** — what the station hears now: the map, the bands and the DX cluster.
- **Statistics** — history: spots, decoders, CPU, losses, the Red Pitaya, phasing, the spot database, visitors.
- **Waterfall** — one band live, with sound and decoders in the browser.
- **Time signals** — the long-wave time stations, their clocks and how far apart they are ([its chapter](#time-signals)). Shown only while a band decodes them.
- **Fast RX** — one of the board's fast receivers in a window of its own, heard with little delay (see *Fast RX: a receiver of its own* under Waterfall). Shown only where the board runs the bitstream with them and this address may use them.
- **Panorama** — the IonoSpotter Panorama, the spots of many stations on one page ([its chapter](#the-ionospotter-panorama)), at ionospotter.remoteqth.com.
- **Tour** — a guided tour of the tab you are on. The page dims around one part at a time and a card says what it is; *Got it — next*, *Back*, *End the tour* or Esc.
- **Manager** — the manager's sign-in (only for addresses that may manage); once signed in, **Settings** joins the menu (the program's log is in it, its last tab).
- **About** — who made IonoSpotter and on whose decoders it runs, with every licence.
- **Web** — the project's page ([ok1hra.github.io/ionospotter](https://ok1hra.github.io/ionospotter)): what it is, the download, this manual and the sources.

![The guided tour's first card: the top bar, at a glance](manual/tour.png)

### The page's picture

The picture the manager uploads (Settings → Station → The page), or the block diagram of the program when there is none, folds over the top of the page. It unfolds on a first visit and rolls itself up after 5 seconds; the arrow after the locator unfolds it again and the round ⌃ at its lower edge folds it. Its words (the first line a title, the rest smaller) are the manager's `[page] banner_text`.

![The page's picture unfolded, with the manager's words over it](manual/banner.jpg)

The card visitors see while the receiver is offline carries the manager's own words too (Settings → Station → The page → *When the receiver is offline* — typically why the station is down and until when). Save them before switching off: a page already open keeps the last words it saw, also while the whole computer is down.

A first visit also shows three tips, one at a time, at the things themselves once the page is calm: the eye filters, the speaker listens, and 5 minutes shows who is on the air now. *Got it* goes to the next, × ends them; each comes once a browser.

Under the bar, a first-time visitor gets one line on what this page is, with a *what is IonoSpotter?* link; × hides it for good in that browser.

## Status

Status is what the station hears now: an azimuthal map on the left, the bands and the DX cluster on the right, the spot search and the engine's details below. Everything on it refreshes by itself every few seconds.

### A low, wide window

In a window that is wide but low — the top half of a Full HD screen, say — the map with its title and buttons over it would not fit the height. Where the window has room for three columns, Status rearranges itself: the map is as tall as the room under the top bar. Its age buttons (5 / 10 / 15 / 30 MIN) sit in its top left corner, its layers in a menu in its top right corner (**layers** — the VOACAP bar is inside it too; while the HEAT or VOACAP layer is on, the closed menu names it), and the number of stations in its bottom right corner. Right of the map, the bands and the DX cluster stand side by side, the spot search over the cluster. The top bar folds away to a thin strip along the window's top edge: move the mouse onto it and it unfolds over the page, move away and it folds again (it stays out while Settings have unsaved changes or the tour runs; on the other tabs it is as always). The page itself does not scroll there: the bands and the DX cluster each scroll on their own while the map stays, Details and the page's footer are at the end of the bands' column, and the arrow on the line between the two columns takes both back up. The bands leave out their active decoders' columns there, and their legend of the modes is one button as the map's layers: **modes**, a swatch a mode in its colour (grey for a mode left out) and how many are hidden. It opens a menu with a line a mode — its eye turns it off or on, **only** keeps it alone, **ALL** at the end brings every mode back; the menu stays open while you switch, a click beside it or Esc closes it. The line between the bands and the DX cluster can be dragged — the bands wider, the DX cluster narrower, or the other way. The line between the map and the bands sets the map: as tall as the room at most, as small as 260 px; as the map grows the DX cluster narrows first, then the bands, down to the least each needs, and they get their width back as it shrinks. The browser keeps both lines, a double click puts one back. The map's size there is its own: the width the map was dragged to on the normal page comes back once the window is taller.

A taller window changes to the three columns too when you drag the map wider than its height can hold. Drag the same line back, or double click it, and the two columns are back.

**this page in a window of its own ↗** at the end of the page (in the footer, by `status.json` and `stats.json`) opens the page once more in a window without the browser's menus and bars, as Fast RX opens. The first time it covers the top half of the screen — the low, wide window above; the browser then remembers where you left that window and how large, and opens it there next time.

### One set of filters for the whole page

The map, the bands' counts, the continents' heat map and the DX cluster always show the same spots. A filter set in one place applies everywhere:

- **Age** — the 5 / 10 / 15 / 30 min buttons over the map (the DX cluster's UTC filter).
- **Modes** — the eyes in the bands' legend: CW, RTTY, JTTY, JS8, OHF, WSPR, FT8, FT4. A first visit has CW, RTTY, JTTY, JS8 and OHF on; a mode left out says *hidden ×* under its name, and the × brings it back.
- **Bands** — the eye in front of each band's row.
- **Continents** — the eyes over the heat map (EU, NA, SA, AS, AF, OC).
- **Watched calls only** — *only these* by the DX cluster's watch field.

A click on any eye opens a small menu by it: **OFF** (or ON), **ONLY** (this one, the rest of its group out) and **ALL** (the whole group back). Filters that are on show as chips under the legend, each with its own ×; **clear all** clears every filter of the page and sets the age back to 30 minutes. The page remembers the filters in the browser.

![The menu of the CW eye: OFF, ONLY, ALL](manual/eyemenu.png)

### The map

The map is azimuthal around the station: distance and bearing from the centre are true. Each call is drawn once, at its newest spot, in its mode's colour. A spot stands in the middle of its call's DXCC entity — except a JS8, FT8, FT4 or WSPR station whose message names its own locator (JS8 `@HB EM24`, `CQ CQ EM24`, `GRID EM24AB`; FT8 `CQ F4HDR JO10`, `K8Y K1INE EL88`; WSPR `EA5UV IM99 23`): it stands on that locator, and the DX cluster counts its distance and bearing to it (the locator shows beside its country).

**In a contest** there are more stations than the map has room for. A country then gets as many dots as fit into it, its strongest stations first, and a number beside it says how many stations it has in all: **DL 70**. Where there is no room for the number near its country, point at one of its dots: the tip says it. Zoom in and more of them appear. Every country heard has at least one dot, the calls you watch and the station you marked always have theirs, and the bands' counts and the DX cluster always have every station.

![The map on a winter evening: 160, 80 and 40 m spots of the last 30 minutes, with their calls and SNR, zoomed by itself to the farthest](manual/map.png)

| Button | What it does |
| --- | --- |
| auto | Zoom by itself: about 2,000 km, wider as far as the farthest spot shown. The wheel over the circle zooms by hand |
| grayline | The day–night terminator |
| borders, DXCC | Country borders; DXCC prefixes as labels (a map under 800 px across gets smaller, fewer and fainter ones, so they do not crowd it) |
| lines, dots | A line from the centre to each spot; a dot at each spot (dots off = lines alone, useful in a contest crowd) |
| calls, SNR | The call by its dot; the spot's SNR in dB behind the call, or alone |
| heat | A heat map of the DXCC entities: how many stations and how strong (weighted by SNR, log scale). The spot layers and the grayline go off while it is on |
| NCDXF | The world's beacons (see below); there while a band you receive holds one of their frequencies |
| VOACAP | The propagation prediction (see below) |

**The NCDXF beacons** stand on the map where they are. A full triangle was heard in its last turn, an empty one within the last hour but not in its last turn, a small grey one was not heard. The colour is the band that carries it best. A ring in a band's colour means it is sending there right now; every ten seconds the rings move on, as the [beacons' schedule](#ncdxf-beacons) says. The list beside the buttons picks **all beacons**, **heard only**, or how they are on one band. Point at a beacon for its distance, its bearing and, band by band, which of its four powers came through and how strong. A click opens its history in Statistics.

![The beacons on the map: who is heard, and who sends now on which band (example data)](manual/map-ncdxf.png)

Under the map: how many stations there are ("246 of 567 stations" = so many of them have a dot here), how many could not be placed (a call of no known DXCC) and the centre. A visitor signed in from another DXCC entity is a star on the map.

![The heat layer: 30 minutes, FT8 and FT4 shown too, as a heat map of DXCC entities](manual/heatmap.png)

### VOACAP: what the bands should do

The **VOACAP** layer colours every DXCC entity by how reliably a CW signal from there reaches this station on one band at one UTC hour, for a median day of the month. Over the map you pick the band, the hour (*now* or the slider), the short or long path (SP / LP) and the size of the station at the other end (small / medium / big = −10 / 0 / +10 dB around 100 W). The layer and *heat* are exclusive.

![The VOACAP layer: 40 m at 18 UTC, the band, hour, path and station size over the map](manual/voamap.png)

The small wheel icon after a call in the DX cluster opens that call's DXCC entity as a 24-hour wheel: the UTC hours around, the bands as rings (160 m inside, 10 m outside), each cell coloured by reliability. The hour now and the spot's band are marked; a click on a cell reads its reliability, SNR and MUF under the wheel. The prediction runs on the station's own computer (the system's `voacapl`) once a day, with NOAA's predicted sunspot number for the month; it is a forecast of the median day, not today's ionosphere.

![The VOACAP wheel of a spot from Ukraine: 24 UTC hours around, the bands as rings](manual/voawheel.png)

### The bands

One row per band, 10 m on top.

![The bands: legend with hidden modes, spots and active decoders per band, the continents' heat map and each band's phasing status](manual/bands.png)

- **Spots 30 min** — spots of the page's age, with the number of all spots in brackets when a filter hides some. The bar is split into each mode's colour.
- **Active decoders** — how many channel decoders are copying text now (for FT8, FT4 and JS8: the senders of the last minute; WSPR: the stations of its newest cycle).
- **Where from** — a heat map of the continents the band is open to. It counts stations, not spots: two loud stations make an open band.
- **Cond.** — the band's conditions in its last opening, as five segments: red *poor*, orange *below usual*, yellow *usual*, green *good*, blue *excellent*. A day band (20 m and up) has an opening from one evening to the next and it closes an hour after sunset; a night band (160–30 m) closes an hour after sunrise, at the station's locator. On a band that holds a beacon frequency the [NCDXF beacons](#ncdxf-beacons) count as one more mode: they are on the air with the same power whether anybody calls or not. The band is judged against **its own** last 30 openings: for each mode it decodes — the stations heard, their median SNR, the median distance, the countries, the share of minutes with a spot — then the modes are averaged, each normalised on its own and weighted by the stations it usually hears on the band: a mode heard by one or two stations hardly counts, 20 stations count half, from about a hundred the modes count alike, so FT8's hundreds of stations do not drown CW. That score is then placed among the scores of all bands in the 30 days before it, so the five categories are **fifths**: *poor* is the worst fifth of the openings, each against its own band's usual, *excellent* the best fifth. Faded segments: a *partial* opening (decoded for less than 60 % of it — paused by a guard or a schedule, or the receiver was offline). A contest (CW calls over three times the usual) is ranked by SNR and distance only. *…* = still learning (fewer than 5 openings of the band known, or fewer than 10 of all bands to place it among).
- **Status** — what a guard or a worker is doing with the band (for example *CW off (CPU hot)* or *RTTY off (schedule)* when the thermal guard or a schedule has paused a mode, *rests (rotation)* when another set of the [band rotation](#band-rotation) is on, *thermal test till 14:20 · 3 spots* while the thermal guard tries a paused band again), and on a phased band its phasing method and the measured gain (`ΦAuto +0.6 dB`).

A click on the *cond.* segments opens the band's palette: the openings of up to the last 60 days as dots over the five coloured zones, each zone named at the right, the trend as the mean of 7 openings, and in words — *improving*, *steady* or *getting worse* by how much a month, and the last 7 openings' mean — with how many full openings the band is judged against so far and when it will have all 30. The **index** on the chart's left is the band's score placed among all bands' scores of the 30 days before it: 0 worse than all of them, 100 better than all, the zones the fifths (a dot's tip also gives the score itself). The chart's scale fits the openings shown (in whole tens, 40–60 always in it), and its time runs from the first opening judged, a week at least. In the table each mode's index is placed the same way among that mode's openings on all bands, and *weight* says how much the mode counted in the band's score. Under it, the last opening mode by mode with its usual in grey (the median of its last full openings), and what the opening running now has counted so far.

![A band's conditions: the openings judged so far, the trend, the last opening mode by mode (17 m in its first two weeks)](manual/prop.png)

Under the table: links to the station's WSPR and PSK Reporter maps while it reports there, to its page on the Reverse Beacon Network (the last 10 hours, under the call its RBN Aggregator signs in with) while an Aggregator takes its spots, to its igate on aprs.fi while it is logged in to APRS-IS, to SondeHub Amateur once it sent a balloon there, and to ohfd.org while the OHFD Skimmer Directory lists it — then the totals: spots, stations and countries in the page's age.

### The DX cluster

The DX cluster lists this station's own spots, newest first. The arrow in a column's header filters it (a range for km, SNR or WPM, words for the country or the call); **clear column filters** clears only these, **columns** shows or hides columns. The count at the top right says how many of all the spots pass the filters.

![The DX cluster, 160 m hidden: CW and RTTY spots with the phasing columns, JS8 spots with their messages](manual/dxc.png)

| Column | Meaning |
| --- | --- |
| UTC, kHz | When and where the station was heard |
| speaker, flash | Listen: the speaker opens the Waterfall tuned to the spot (on a digital spot, that mode's palette); the flash beside a CW or RTTY spot opens it in Fast RX (only where the fast receivers are offered) |
| DX | The call. Italic with ·DE = heard *not* calling CQ (see below; for FT8, FT4, JS8 and JTTY a sender answering or in a QSO). The wheel icon after it = its VOACAP wheel |
| km | Distance, with an arrow for the bearing |
| From | Which spotter heard it (the station itself, or a worker or peer) |
| SNR | dB, with a small bar. For CW the SNR in 500 Hz |
| Φ dB, A\|B %, A↔B | Phasing only, each measured over the station's own keying — its marks against the gaps between them, averaged over its transmission, not a reading of the moment the spot went out. **Φ dB**: what the two antennas together gave over the better one alone; where it is more than combining can give, the cell takes it apart — **+2.9 ⊘+1.9**: the combining part (at most +3 dB), then in amber after ⊘ the noise both antennas hear alike, cancelled (see *Combining and cancelling* under the waterfall's phasing); the tip says the same in short lines. **A\|B %**: where the station's signal in the output came from; the two parts add in voltage, so antennas that hear it alike give 50\|50, 6 dB apart 80\|20, 13 dB apart 95\|5. **A↔B**: a bar towards the antenna that hears the station better — its signal over that antenna's own noise, not the level an S-meter shows — and an icon for the method the combiner actually applied (MRC, MVDR, A or B alone, fixed). A fainter, slanted number is the combiner's estimate: nothing keyed was measured (RTTY, or a station no CW decoder held) |
| WPM | CW speed |
| Band, Mode, Country | Mode in its colour; a digital spot's message spans the empty phasing columns. A small mast with **A** or **B** (in the input's colour) at the message's right end = merged decoding: only that antenna decoded the message, the combination did not — without merging the spot would not be there (FT8, FT4, JS8, WSPR). A portable call's country is its shorter part — 9A/OK1XYZ and OK1XYZ/9A are Croatia, K/SM5U the USA —, leaving out what only says how it is operated or where in its own country: /P, /QRP or digits anywhere, and after the call /MM, /AM (MM/OZ2I is Scotland), a single character, /LH, three letters or more, or a digit with two letters or more (SM5U/K is Sweden, OK1XYZ/QRPP the Czech Republic, America 250's W1AW/8MI the USA) |

**Country** is the call's DXCC entity, by its prefix. A portable call counts by its shorter part (9A/OK1XYZ is Croatia), leaving out what only says how it is operated or where in its own country it is: `/P`, `/MM`, `/QRP`, digits (`/4`, `/250`) and an area such as America 250's `/8MI` — W1AW/8MI is the USA. Two letters after a call are a country only where they are one's own prefix on the map (`/OE`, `/PA`): EA6AOY/NP stays in the Balearic Islands. The map places a call the same way.

**Watch calls** — type the calls you are waiting for, separated by spaces (a call also matches with a /P or a prefix). Their spots turn gold in the cluster and on the map; a spot of one not seen before sounds (🔔 / 🔕 switches the sound) and **only these** shows nothing else.

**not calling CQ** — also lists the stations heard *not* calling CQ, marked ·DE and drawn as a ring on the map: CW callers in a pileup and stations in a QSO, and FT8, FT4, JS8 and JTTY senders that answer or send in a QSO ("EI5DS DE OK7PM"). Off by default. The CW ones are shown here and kept in the archive, but never sent to the telnet feed, the RBN or PSK Reporter; the digital ones *are* on the telnet feed (as `JTTY -12 dB DE`).

### Searching the spots

The **Search the spots** line above the cluster searches the station's spot database: a whole call, or its first characters and `*` (`OK1*`, two characters at least), narrowed by band, mode, continent (the spotted station's, by its call — as the DX cluster's Country column has it), time (24 h, 7 days, 30 days, a year, or everything kept) and SNR (*from* … *to*, in dB; either end may stay empty). A `*` alone lists the newest 200 spots of whatever else is picked — all 40 m FT8 spots of Oceania over 20 dB, say; with nothing else picked it lists nothing. The line shows how many spots and calls the database holds for the band, mode and time picked; × clears the call, **clear all** (there while anything is filled in) empties the whole line — call, band, mode, continent, time and SNR.

The results open in a panel of their own, with the same search line at its top; **back** (or the browser's Back) returns to the page. A whole call gets its charts first — its spots by band over time (an hour a column while its history is a week or less, else a day), their mean SNR, the hours of the day it is heard — and a row per band and mode (spots, mean SNR, Φ dB, last heard), then the spots themselves, newest first, with **older spots** to page back and **CSV** to download them. A prefix (or a `*` alone) gets the same charts for everything the search finds — every spot its filters pass over the time picked (with no time picked: all the database keeps), not only the 200 listed: spots by band over time, their mean SNR, the hours of the day they are heard, a bar per band (every mode together) and a row per band and mode with its share of the spots. Its line names the search and counts the spots, the calls and the days, so `*` with mode OHF shows when and on which bands OHF has been heard here since the database began. A band, mode and time alone are counted from the database's hourly totals, kept for good; a continent, an SNR range or a call's start read the spots themselves — where that takes too long (several million spots), the line says how far back it read and a band, a mode or a shorter time reads it whole. Under the charts the calls found (a click searches that call), then the spots. **unique calls** over the list shows each call once — its newest spot the search finds — 200 calls at a time, **more calls** for the next ones (a call never comes twice); a whole call ignores it. Each column's head sorts the list: ▴ ascending, ▾ descending, a click on the head turns it round; the arrow lit green is the sort in use. It sorts the spots loaded — with more to load, the line over the list says so (*the 200 loaded*); **CSV** keeps that order.

**share** (beside CSV) gives a link to the search shown — the call, band, mode, continent, time and SNR as they were searched, *unique calls* and the sort. It is copied for you and shown under the line (a phone opens its share sheet). Whoever opens the link sees the same search on this page, searched again then: *the last 24 h* or *7 days* count back from that moment; a visitor from outside signs in first. The link is this page's address as your browser has it — opened on your LAN (`http://192.168.…`) it works on that network only, and the line under it says so: to share with others, search on the station's public address.

![A search for one call: its charts, its bands and modes, its spots](manual/dbs-call.png)

![A search with no call — `*` and mode OHF: every OHF spot the database holds, by band over time, the hours of the day, the bands](manual/dbs-sum.png)

### Details

**Details — every band and mode** (folded at the bottom) is the engine's own table: per band and mode the centre frequency, the decoder engine, the number of channel decoders (×2 on a phased band), how many are active, stations tracked, spots and drops since the start (the time of the start under the column's name — a restart counts from 0; Statistics keeps spots over time). Under it: the receiver's state, the decoders running and links to the raw `status.json` and `stats.json`.

![Details: every band and mode, its engine and its decoders](manual/details.png)

## Waterfall

The Waterfall is one band live: a spectrum and a waterfall of the receiver's IQ, sound in the browser and decoders you can open on any frequency. The program computes it only while somebody watches, and sends it at the speed you choose, so it works over a slow link too.

![80 m in the evening, the whole 192-kHz band: CW on the left, the WSPR, FT8, JS8 and OHF windows around 3.570–3.590 MHz, SSB above, the time down both edges](manual/wf-full.jpg)

### The bar

The bar above the picture is four named groups.

| Group | Controls |
| --- | --- |
| View | **Band** (each band with its centre and width), **Span** (the whole band down to a few kHz; also the mouse wheel), the gear for the picture: speed in rows per second, range, floor, AUTO, the spectrum on or off, the calls over the spectrum, the fast top |
| Listen | The speaker (on/off), the **frequency** field (type kHz and Enter; works for any band shown), the **passband** (CW 50–500 Hz, SSB 2.4/2.7 kHz, USB, LSB, stereo I/Q 3/6 kHz), the CW **pitch** (300–1200 Hz, default 500), the **S-meter** and **REC** |
| Decode here | The palettes: **CW**, **RTTY**, **FT8**, **JS8**, **WSPR**, **JTTY**, **OHF** |
| Antennas | On a phased band only: **Φ** with the measured gain (opens the phasing panel) and **Σ \| A \| B** |

![The picture's settings under the gear: speed, range, floor, spectrum, calls, fast top](manual/wf-gear.jpg)

At the right edge of the bar: the link's kB/s, the round trip in ms and, while listening, the sound's delay.

### The mouse

- **Click** a signal — listen there (CW in the passband chosen; with the RTTY palette open the palette decodes it).
- **Wheel** over the waterfall — zoom around the cursor. **Wheel over the spectrum** — tune (with Shift in 10 Hz steps).
- **Drag** — move along the band. **Double click** — centre.
- Hovering a trace shows the calls spotted near the cursor.

Calls spotted on the band are written over the spectrum at their frequency. Coloured windows mark where a digital decoder listens: violet for FT8/FT4, gold for JS8, dark red for WSPR, teal for JTTY (its calling window — it listens 200–2800 Hz above the dial), yellow-green for OHF (each labelled *… RX*; OHF's narrow-only dial shows its four slots). When a window's calls do not fit its width, a strip as wide as the window stands in their place with their count on it; the mouse over it lists the calls of the decoder's last run, the strongest first. On a phased band, a gold line over the spectrum shows the gain of the combination over the better antenna, measured where stations key (thick) and estimated elsewhere (thin). Down both edges of the waterfall stands the UTC time every 15 seconds, the full minute brighter; when the rows come slower than one a second (a slow link) the marks keep further apart, 30 seconds or more.

### Listening

The sound comes in 20-ms packets through a jitter buffer (WebRTC's NetEq, translated to JavaScript), so it rides out a link that stutters. The speaker's tip shows the buffer and its target. The **S-meter** reads the passband's loudest 10 ms before the AGC, ICOM-style (S9 = −73 dBm): dBm = the passband's dBFS + the board's full scale (+10 dBm on the STEMlab boards, −2 dBm on the TRX-duo, none of them measured yet; Settings → Receiver → *S-meter full scale* sets a station's own — [The board](#the-board)). **REC** saves what you hear as a WAV file (8 kHz).

In SSB the tuned frequency is the dial, as on a radio; LSB is picked by itself below 10 MHz. Stereo I/Q plays both channels unmixed, for your own decoder.

How many may listen at once is not a fixed number: each band's sound is made on a thread of its own, which measures what it costs, and one more listener comes in only while that band's thread stays under half a CPU core and all of them under a quarter of the machine's CPUs. A listener turned away hears nothing and the bar says *too many listeners for this spotter's CPU*; one already listening can retune or switch the antenna at any time. Visitors from outside also need a seat (Visitors → Access).

When you switch to another tab while listening, a small palette floats over that tab. It names the spot you are hearing, carries a live cut-out of the waterfall around it and, under it, the last lines of the decoder you had open. Drag it by its head; pull its edge to widen it.

### Fast RX: a receiver of its own

Where the Red Pitaya runs the fast variant of IonoSpotter's bitstream (on the 125-14 and the TRX-duo it has no room for a band beside them: IonoSpotter then serves Fast RX alone), **Fast RX** in the menu (and a flash beside a CW or RTTY spot's speaker in the DX cluster) opens a small window of its own with one of the board's four fast receivers. It hears both antennas at once, phased on the board, and its sound reaches you in a few tens of milliseconds — the waterfall's takes several times longer, built for a stuttering link and for showing the whole band. The sound starts by itself; where the browser holds it back until you click in the window, ▶ pulses and the first click or key anywhere in the window starts it.

![Fast RX on 160 m: HG5D in CW, the two antennas phased (Gain, Φ +0.7 dB and 0.9 dB of common noise taken away), an S-meter row for each antenna with phasing's green mark, DeepCW and CWformer decoding below](manual/fastrx.png)

- **Tuning**: the wheel over the frequency, the spectrum or the waterfall under it (Shift ×10), the arrow keys, a click on a signal, or click the frequency and type it in kHz. CW, USB, LSB, AM; the width from 50 Hz to 2.85 kHz (SSB from 150 Hz off the dial). The gear holds the CW pitch and the tuning step.
- **Antennas**: *Gain* phases them for the most signal over the noise around it (and keeps the better antenna alone where that would not pay); *Null* takes the strongest steady source in the passband away — a carrier or a noise over the station; *Fixed* is a gain and a phase of your own (*Take the null* starts from the one the board found); the two antennas alone. Holding A or B is a quick listen.
- **The meters**: the waterfall's S-meter with a row for each antenna, each with a green mark where phasing puts that antenna's signal (its SNR gain over it). The two rows stand on one noise floor: they differ by how much better one antenna *hears* the station, as the DX cluster's A↔B and A\|B % do — a small receive antenna that delivers 12 dB less of everything, noise included, is not "two S-units weaker". The level at each input is in the meter's tip; Φ — what phasing gives over the better antenna, green when it pays, amber when it does not (with the null: how much it took away); each antenna's SNR and the combination's, the noise's coherence and the weight, also as an arrow. Where Φ is more than combining can give, it is taken apart as in the DX cluster — **+2.9 ⊘+1.9**: the combining part (at most +3 dB), then in amber the noise both antennas hear alike, cancelled (see *Combining and cancelling* under [Phasing](#phasing-two-antennas-as-one)); its tip says the same in words. Φ shows – and the green marks go when there is no station in the passband to measure on, or when the reading is more than any one weight could give there (no measurement, said in the tip). *pulse* beside the coherence: a broadband pulse (a spark, a click of the mains) — the board learns nothing from it and keeps the weight it had, for up to 3 s.
- **Decode**: the CW (DeepCW), RTTY (DeepRTTY, WIFILT's and IonoTTY's decoders and their merge) and JTTY (WSJT-X's receiver, WIFILT's port) palettes under the meters decode this receiver's own sound in your browser; JTTY takes the tuned frequency as its dial and switches Fast RX to USB. One runs at a time: CW, RTTY and JTTY are a switch — a click on another one moves to it, a click on the lit one turns it off. The CW palette has no strip of its own here: its tone (dashed yellow) and the bin it decodes (green) are marked on Fast RX's own waterfall under the spectrum, which is finer. ▴ beside the switch folds the palette's bar and text out of sight and makes the window smaller, while it keeps decoding; ▾ shows it again. A palette runs only while open. An RTTY spot's flash tunes the pair's centre and opens the RTTY palette.
- **Delay** adds up the parts from the antenna to your sound card: the board, the network, the buffer (as short as your link allows) and the filter; *+ card* is what your browser says its sound output adds (the waterfall's delay leaves that out too). The gear lists the parts.

There are four; a fifth window is told they are all taken. Who may use them is set in Settings → Receiver → Fast receivers. A receiver nobody listens to is off on the board. A browser allows the low-delay audio thread only on a secure page, and http:// on a LAN address is not one. So Fast RX opened from a page on http:// goes to the spotter's own https port (8443, Settings → System → Web port and console) by itself. Its certificate is self-signed: the first time the browser warns — *Advanced → Proceed* — and then remembers it (the certificate's SHA-256 is in the Log, to compare). Where there is no https port, the sound runs on the page's own thread and the page says so.

**How it works.** Four places do the work, each what it does best:

![Fast RX: what runs in the FPGA, on the board's ARM, in IonoSpotter and in the web application](manual/fastrx-chain.svg)

- **The FPGA** (the board's logic, every sample): one oscillator tunes both antenna inputs at once, so their signals stay in step; the filters bring them down to 12 kHz, and the two antennas are combined there, sample by sample — y = ca·A + cb·B. A receiver nobody listens to does nothing at all; one listener switches on one receiver.
- **The agent on the board's ARM** (`ionospotter-rp`, 20 times a second): looks at both antennas' spectra in and around the passband and works out the weights ca, cb for the chosen mode — *Gain*, *Null*, *Fixed*, one antenna — and writes them to the FPGA. It sends the combined sound to the PC a millisecond at a time, and the meters ten times a second.
- **IonoSpotter on the PC** passes it on and decodes nothing: each millisecond goes to the page that holds the receiver the moment it arrives, over the page's own WebSocket; it lends a receiver to a page and gives it back (off on the board) when the page closes.
- **The web application** (this window) does the rest: the jitter buffer (as short as your link allows), the resampler, the channel filter, the demodulator (CW, USB, LSB, AM) and the AGC in the browser's audio thread; the spectrum, the waterfall, the meters and the decoder palettes on the page.

Why it is quick: the waterfall's sound waits for blocks of 2048 samples, a band-wide transform and NetEq's buffer — built for a stuttering link and for showing the whole band. Fast RX has none of that: the FPGA phases each sample, a datagram is a millisecond, and the filters are short (IIR) ones.

**Switching them on** (the manager): Settings → Receiver → Red Pitaya, step 2, Stream → *IonoSpotter's own bitstream with the fast receivers — 16 slots + 4 Fast RX*, then **Install**: it connects, puts the agent and the bitstream on the board and saves. The board then has 16 band slots instead of 24 (a phased band takes two of them); Save refuses bands that would need more, and a fast receiver never takes a band's slot. On the 125-14 and the TRX-duo (Zynq-7010) the choice reads *… with the fast receivers alone — 4 Fast RX, no band decoded*: their chip has no room for a band beside the four, so Save asks for every band off and the spotter serves Fast RX only — a choice for listening, not for spotting. During the install the board restarts its stream, so the page shows *receiver offline* for about a minute. *IonoSpotter's own bitstream* (24 slots) puts the plain variant back the same way. While Stream is anything else, the tile **Fast receivers** under it is dimmed, takes no change and says what it needs; what was set there is kept for when the bitstream is back.

### The decoder palettes

Each button under *Decode here* opens a palette over the waterfall. CW, RTTY and JTTY decode in your browser, on the sound you hear (JTTY can also show the station's own decoder); FT8, JS8 and WSPR show what the station's own decoders copy on that band's dial. A click on a spot in the DX cluster opens the matching palette by itself.

In the CW, RTTY and JTTY palettes a callsign the station's own extractor accepted — one it spotted in that mode in the last 30 minutes — is drawn in the DX cluster's call colour, bold, so the station heard stands out of the text. In the CW palette a CQ starts a new line (a run of *CQ CQ CQ* stays on one); RTTY's tape follows the air's time line by line, so its CQ stays where it falls; there a call is boxed on the merged line.

**CW** — two neural CW decoders run in your browser on the frequency heard, a column each, and a strip of the audio around the CW pitch (the *pitch* list of the bar, 500 Hz unless you change it) above them. **D** DeepCW (e04's network, CW v4's own) re-reads the last 8 s every second, so its text comes about 2 s late and the end of its line is grey until it settles. **F** CWformer (Harris Butler's, run by ONNX Runtime Web) reads the sound as it comes and writes each character about 0.2 s after it was sent; it hears the whole passband, so a station a little off the tone still reads. A row is one transmission — a new one after 2.5 s of silence, or when you tune — so the two columns show the same stretch of the air side by side. Over each column: the decoder's letter, its name and how fast your browser runs it (DeepCW: seconds a window; CWformer: seconds of work a second of sound — near 1 or over and it cannot keep up, and it stops itself and says so). A character a decoder was unsure of is dimmer; a call the station spotted is in the call colour. CWformer loads about 50 MB the first time (*loading N of 50 MB* in its head), later from the browser's cache; it is on by default on the station's own network, and from outside off until you tick it under the gear — through the IonoSpotter Panorama it does not load at all. AUTOTUNE centres the loudest keyed tone once after each tuning; CLEAR empties the text; the gear switches each decoder on or off (one stays on) and keeps the palette's settings in the browser.

![The CW palette with both decoders, DeepCW (D) and CWformer (F), side by side on OL1A in a contest on 160 m: a row a transmission, the calls the station spotted in the DX cluster's colour](manual/wf-cw.jpg)

**RTTY** — four RTTY decoders read the sound at once and a merge picks from them for you. The pair's centre is tuned, the mark sits 85 Hz above it; while the palette is open the frequency field shows and takes the **mark**, as a radio's FSK display, a log and the RTTY spots (IonoSpotter's own and RBN's) give it. The decoders: **D** DeepRTTY (e04's neural network, reads 12 s at once, about 4 dB deeper, seconds late), **C** WIFILT's classic decoder (*classic reads* under the gear: at the bit's centre, or averaging over its middle and keeping the character rhythm), **A** and **B** — IonoTTY's two decoders by Jan OK2ZAW (A weighs each tone by its own level and noise, B averages each bit over the character's likely timings). The decoders stand side by side, a column each, and under them, as wide as all of them, the window **Σ** with the merged text, bright. A row of the columns is the same stretch of the air in every column, so a character every decoder read stands at the same height in each; one the merge did not take is on amber in its decoder's column. Over each column stands the decoder's letter and name, its share since you tuned — of the characters the *other* decoders read without it, how many it read the same (against the merge itself the deepest decoder would always stand at 100 %, the merge follows it) — and, after the dot, how many characters of the merge that decoder alone gave; a row's own share is in its tip. A decoder silent where the others read text loses there; one reading alone under the noise neither wins nor loses. The merge weighs each decoder's character by how sure that decoder was (calibrated per decoder), takes a decoder's silence as evidence only when it was writing around, counts the three classical decoders as one witness (one noise makes them err alike), and takes a call the station has spotted whole from the decoder that read it. What a slower decoder may still change is grey; a call stands in a box of its own (bold in the call colour when the station spotted it), in Σ and in each decoder's column, so it never runs into the words beside it and you see at once which decoder read it. The palette opens as high as the waterfall. A line feed the station sends (CR LF) starts a new line, in the columns and in Σ. **DEC** hides the decoders' columns (Σ alone); **CLEAN** (on until you switch it off; the browser keeps your choice) shows Σ as running text, a line feed a new line, calls set apart. The gear switches each decoder off on its own (one always stays on) and holds bandwidth, reverse, USOS and squelch; AUTOTUNE centres a steady mark/space pair once, AFC follows it. Measured on synthetic RTTY (AWGN, flat and selective fading), DeepRTTY read everything the others did and more, so with it on the merged line follows it and takes from the others where it wrote nothing or was unsure — what they add there is speed (their text at once) and a reading while DeepRTTY is off or still loading; on the air the shares say what each one gave on the station heard.

![The RTTY palette on F6AGM in the JARTS contest (a recording of 40 m, played back): DeepRTTY, A, B and the classic decoder side by side, the merge Σ under them, G1RSC worked](manual/wf-rtty.jpg)

**FT8** — WSJT-X's Band Activity for the band's FT8 or FT4 dial (the selector in its head): UTC, dB, DT, audio Hz and the message, CQs highlighted. The waterfall narrows to the dial's window, marks every cycle's start and writes each sender's call upright on its trace.

![The FT8 palette on 80 m: the senders stamped on their traces, the cycle's messages on the right](manual/wf-ft8.jpg)

**JS8** — the dial's frames in all four submodes (N normal, F fast, T turbo, S slow), put back into messages with the JS8Call protocol: heartbeats, CQs, directed messages. The window goes to the left half of the waterfall, the palette to the right.

![The JS8 palette on 80 m: heartbeats, and SM0RWO telling OE3WYC what the station is](manual/wf-js8.jpg)

**WSPR** — the WSPR dial's decodes as WSJT-X lists them, a block per 2-minute cycle: UTC, dB, DT, MHz, drift, call, grid and power. The header says how many in 3 hours and from how many stations.

![The WSPR palette on 80 m: two cycles of decodes](manual/wf-wspr.jpg)

**JTTY** — WSJT-X 3.3's keyboard mode: messages grow frame by frame (1.9 s a frame) as they arrive. The pill in its head says where they come from:

- **HERE** (the default) — your browser decodes the sound itself, with WIFILT's JavaScript port of WSJT-X's own receiver (the same version as the station's), in a background worker. The waterfall tunes its sound to the dial in USB 2.7 kHz (300–3000 Hz above the dial, so stations up to 2800 Hz are found, not only those in the calling window, 1200–1800 Hz) while it decodes, and the passband list is locked to it; any dial works, also one the station does not decode. The CW and RTTY palettes need the sound in their own way, so opening one of them closes JTTY.
- **STATION** — what the station's own JTTY decoder copies on that dial, all the time, also while nobody listens; a dial it does not decode says so (HERE decodes it). It searches 200–2800 Hz above the dial. The sender is the call in `CALL: …`, `… DE CALL`, `CQ … CALL` or `CALL CQ`, and the second one when a message starts with two (`CALL1 CALL2 …`). The station spots a JTTY call only from a complete word — never the first letters of a message still growing — and a call from a message of a single frame (often a false decode) only once it is confirmed: heard in another message within 30 minutes, in MASTER.SCP, or confirmed on JTTY in the last 90 days.

A click on the pill switches; the choice is kept in your browser. In Fast RX the JTTY palette always decodes HERE, on the frequency Fast RX is tuned to (switched to USB), and follows the tuning.

**OHF** — [open-hf-2800](https://github.com/NT7S/open-hf-2800), NT7S's open HF data modem: bursts of a few seconds, 2.8 kHz wide (gears G1–G7, and since open-hf-2800 0.7 also G1H) or in one of four 500-Hz slots (G0 and N1–N3, and since open-hf-2800 0.6.1 also N0, N1H, N2H, N4 and N5), with no time slots. A line a burst: the time, SNR, the audio frequency, the sender, and what it carried — *BEACON* (with its locator and power), *DGRAM*, *DATA*, *CHAT* or *FILE* and its size. A faint *Short-SACK* line is an acknowledgement two other stations exchanged in a narrow slot (12 bytes, since 0.6.1): it carries no call. Since open-hf-2800 0.6 a station may also send **Deep-SNR beacons** (OHFD): 15 bytes — its call, locator, power and a short payload (a beacon, a short text, telemetry, a balloon's or a weather station's readings, a precise position, the frequency the station is active on, a page's answer or a situation report) — sent slowly as 8-FSK in 27, 55 or 110 s (*OHFD30*, *OHFD60*, *OHFD120*) 2500–2700 Hz over the dial, heard down to about −22, −25 and −28 dB in 2500 Hz, at any time. Such a frame is a line too: its tier, what it carries (*BEACON*, *TEXT*, *TELEMETRY* …), the locator and the power; the manager also sees its contents. The pill works as JTTY's:

- **HERE** (the default) — your browser decodes the sound itself with WIFILT's JavaScript port of open-hf-2800's receiver (the same version as the station's C one). The waterfall tunes its sound 200 Hz under the dial, USB 3 kHz, so the whole 2.8-kHz channel, the four narrow slots and the Deep-SNR sub-band are heard; any dial works. On a dial the band plans call the Deep-SNR beacons on, a second decoder in the browser looks for them too (the last 130 s every 15 s — less than a tenth of a core of your computer while the palette is open); their lines come once a frame has been sent whole, up to two minutes after it began. Opening CW, RTTY or JTTY closes it, and the other way round.
- **STATION** — what the station's own OHF decoder hears on that dial, all the time. Its dials are the calling frequencies of open-hf-2800's band plans for every region (several on a band: 60 m has seven), so a band at a wide enough rate is heard on all of them at once. Its Deep-SNR beacons are heard on the dials open-hf-2800's band plans call them on (every narrow-only dial, and two of the US 60 m channels; *D* in Settings → Decoders → OHF). The stations it hears also go to PSK Reporter as upstream reports them (mode OHF2800, or OHF500 for a narrow burst, OHFD30, OHFD60 or OHFD120 for a Deep-SNR beacon) while *Where the spots go* ticks OHF for PSK Reporter — the default.

What a burst carried — a datagram's or a chat's text, a file — is shown only to the manager (a visitor sees its kind and size, as in the DX cluster); a file the station put together has a ⤓ to download it. A file that was cut off, or that one of the two stations stopped (open-hf-2800's abort), is kept too, its name ending in *.incomplete*; the next file from that station is put together whole. In Fast RX the OHF palette decodes HERE, on the frequency Fast RX is tuned to.

On a band on both antennas, **OHF merged too** (Settings → Bands & modes, under the bands' table) decodes each antenna beside the combination: a burst counts once, at its best SNR, and a file is put together from the chunks either antenna heard. A spot that only an antenna alone gave carries the mast and the letter in the DX cluster; Statistics → Phasing counts what each antenna adds.

### The NCDXF palette

**NCDXF** in the waterfall's bar (there while a band holds 14100, 18110, 21150, 24930 or 28200 kHz), or *watch the detector* in Statistics, shows how the [beacons](#ncdxf-beacons) are found. The list in its head switches between the frequencies; the waterfall goes with it.

![The NCDXF palette on 17 m: the beacon sending now, the turn before it with its verdict, and which of its four powers got through (example data)](manual/wf-ncdxf.png)

- **Who sends now** — the beacon whose turn it is, where it stands, how far and which way, how many seconds are left and who comes next.
- **Its ten seconds as they come** — the power at its frequency. The shaded parts are what it sends: its call in Morse, then a second each with 100, 10, 1 and 0.1 W. When the line follows them, it is there.
- **The turn before**, decided: *heard*, *maybe* or *not heard*.
- **Which power got through** — the four powers and how strong each was. The thin line is the least a one-second dash needs, about −25 dB.
- **Where it was found** and **Whose call it is** — how well each frequency around fits, and how much the keying looks like each of the eighteen calls. Both must agree before a beacon counts.
- **The numbers** — how far it is off its frequency, when it arrived, each antenna alone on a band with two, the noise.
- **Every beacon's last turn on every band** — the SNR and the weakest power heard. Pale = heard within the hour, but not in its last turn. The frame shows who sends now.

On the waterfall each beacon's call stands beside its ten seconds, with its dB when it was heard. The speaker in the head plays the frequency: CW, one beacon after another.

### Phasing: two antennas as one

A band received from both antennas (IN1 and IN2, here *TX ANT* and *RX Loop*) is decoded from their combination. **Φ +0.4 dB** in the bar is what that combination measurably gives over the better antenna alone, on the stations' own keying.

- **Σ | A | B** switches *your* picture and sound to the combination, antenna A or antenna B. The decoding always stays on Σ. Holding the A or B key on the keyboard is a quick listen.
- **Φ** opens the phasing panel: bars of A, B and Σ for the tuned station (its SNR in 500 Hz on its own keying), the band's gain now over each antenna, how many stations it was measured on and which antenna listens where no station is held. Under the bars the gain is taken apart (next paragraph); the striped end of the Σ bar is the cancelled noise. *Φ line over the spectrum* picks what the gold line shows. Under *Expert*: a fixed weight, memories and the tuned channel's phasor. The manager also gets a try of the methods (Auto, MRC, MVDR) and **Save**.

![The phasing panel for the tuned station: A, B and the combination, and the band's gain now](manual/wf-phase.jpg)

**Combining and cancelling.** Two antennas whose noise is independent give at most the sum of their SNRs: +3 dB over the better one where both hear the station alike, +1 dB where one is 6 dB worse. That is *combining*, and the panel never counts more than that limit as combining. A gain beyond it is possible only when both antennas hear the **same noise** — a local source such as an inverter, a power supply or the feedline's common mode — and a null subtracts it: the panel shows that part as **cancelled**, with the noise's coherence |γ|² (0 = independent, 1 = one source). Such a gain is real for that station, but it is a local noise taken out, not the antennas' gain: an antenna without that noise would not need it. And no weight can give more than the best one weight on the same samples; a reading over that is no measurement and is not shown (the panel falls back to the combiner's estimate).

What phasing gave over days is in Statistics → Phasing; how a band is phased is set in Settings → Bands & modes.

## Time signals

Six long-wave transmitters send the exact time: RTZ (50 kHz, Irkutsk), MSF (60 kHz, Anthorn), RBU (66.667 kHz, Taldom), DCF77 (77.5 kHz, Mainflingen), ALS162 (162 kHz, Allouis) and PCSK225 (225 kHz, Solec Kujawski, under the Polish radio's programme). In North America **WWVB** (60 kHz, Fort Collins, Colorado) takes MSF's place: both are on 60 kHz, and IonoSpotter reads the one that is nearer to its locator. One band 192 kHz wide holds them all; IonoSpotter reads their time codes and measures how far their seconds are from each other. DCF77 is read twice, by its amplitude and by its phase code, which is the more exact.

![Time signals on an evening with two antennas: the averaged UTC and what it is made of, the clocks of five stations of the six, how late each was over 6 hours, the antenna each is taken from, and the codes](manual/time.png)

**The large clock** at the top, a studio clock with a lamp a second round it, is UTC averaged from all the stations that are read; the date stands beside it. Each signal's way from its transmitter and the delay of the receiver itself are taken off, so it is right to about a fifth of a millisecond, whatever the computer's own clock says. The figure by the date, *±202 µs against true UTC*, says how sure it is: two times of three the clock is nearer than that. Most of it is the receiver's own delay, which is not known better, so more stations do not make it smaller. Under the two pictures beside it stands what the clock is made of and how far the computer's clock is off. It starts after three measured minutes; until then it shows the best station's time as it is read. The clock is green while stations are measured. With none heard it turns yellow and goes on for four hours by what it has learned, less and less sure. While it runs, the top bar shows it on every tab. It needs Settings → Station → Locator.

**This minute** is what the stations are sending now, second by second: a narrow bar is a 0, a wide one a 1, a full one a marker. The newest is white, pale grey is the minute before, until this one is read. The line with the second on it is the clock; a bar appears three or four seconds behind it, as a symbol must be heard whole first. Over the rows stands what the first station's code is made of, and each part turns into its value once it is read: *minute 54*, *hour 01*, *day 2*. That is the minute that begins next, by the clock of the station's own country (WWVB: UTC of the minute it is sent in), so it differs from the large clock. PCSK225 sends frames of three seconds instead: a wide bar is one the time was read from.

**Where each station puts the second** compares them with the averaged clock, 1 ms to either side: left is early, right is late. The point is where the station says the second begins, with its way here and what its signal is known to come late by already taken off; the bar is how surely that is known. The coloured band is how sure the averaged clock itself is: most of that is the receiver's own delay, the same for them all, so the points lie closer together than the band is wide. A hollow point is too far from the others and is left out of the average. The square is the clock of the station's computer; where it does not fit, an arrow at the edge says how far off it is. The mouse over a row gives the numbers. A visitor from outside does not see this picture: microseconds from several transmitters would say where the station stands.

**Turning it on** (manager): Settings → Bands & modes, tick **LF**, the lowest row, under 160m; it takes one receiver of the board and one antenna. *Time signals* in the modes' table below names the stations its rate holds: all six need 192 kHz, 48 and 96 kHz hold the lower four. In North America 48 kHz is enough: WWVB is the only one that reaches there. It is on MSF's frequency, so *Settings → Station → Locator* decides which of the two is read; without a locator it is MSF. On IonoSpotter's own bitstream the band has a rate of its own, so the others may stay narrower. The antenna and the board's input must reach down to long wave.

**Two antennas** — set the antenna of the LF row to *both — the better*. It takes two receivers (two slots on IonoSpotter's own bitstream). The antennas are not combined as on the other bands, since that would move the seconds: each is decoded by itself, and every station is taken from the antenna whose second scatters less. The choice follows the last 15 minutes and changes only for a clearly better antenna; a minute the chosen one misses comes from the other. If the second antenna stops coming, the page says so and goes on with the first.

**The clocks** — a row a station, the strongest first, those not heard last. The row marked **best** is the strongest signal that is read; it is marked in the other tables too. A click on a station's name or the waterfall icon before it opens the waterfall on its carrier, for the European ones and WWVB with the [TIME palette](#the-time-palette).

- **state** — *no carrier*, *carrier* (its seconds are not found yet), *seconds*, *read once* (a whole code), *locked* (a second code said the same time). From the start to *locked* takes some three minutes.
- **late by** — its second against the reference's, both signals' ways to the station taken off; + is late. The reference is the best received, or the one picked in *Compared with*.
- **± µs** — the measurement's own scatter over the minute.
- **late here** — its second against the clock of the station's computer (the PC IonoSpotter runs on): the delay of the network and the board is in it.
- **carrier ppb** — its carrier against the others', in parts in 10⁹.
- **antenna** (a band on both) — IN1 or IN2, whichever it is taken from.

**Over time** draws the same a station a line, each on a scale of its own, over 1 to 48 hours. By night the signal also comes by the ionosphere, a longer way: a deviation that comes and goes with the dark is the path's, not the transmitter's.

With both antennas on, *signal* draws a line for each. **The antennas**, the card under it, puts them side by side for every station: its state, SNR and scatter on IN1 and on IN2, and how much later its second comes from IN2 (*IN2 after IN1*). A few µs there are the antennas' own; they stay in *late by* when a station and its reference come from different antennas.

A station with nothing in the range chosen has no chart, only its name under them. Where one station alone is read — WWVB in North America — there is nothing to compare it with, so the page opens on *late here* instead of *late by*.

**The codes** — what the last whole code said (the date, the time, the offset from UTC, a change of summer time or a leap second to come, DUT1) and the minute being sent now, second by second.

### The TIME palette

**TIME** in the waterfall's bar (there while a band holds one of the stations) or a station's name on Time signals shows how a signal becomes a time: MSF, DCF77 by its amplitude or by its phase, ALS162, PCSK225, in North America WWVB. The station's carrier stands in the left half of the waterfall, the palette in the right.

- **The transmitter** — beside the list of stations stands where the chosen one is and how far from the receiver, by the locator in Settings, to 10 km.
- **The speaker** in its head plays the station; it is off whenever the palette opens, and what it started stops when the palette closes. MSF, WWVB and DCF77 are a tone at the CW pitch that falls silent or faint at each second, ALS162 a tone with a slight warble, DCF77 by its phase a hiss on the tone from 0.2 s of each second on. On PCSK225 you hear the Polish radio's programme, its time bits are too slow for the ear. Another station picked while it plays is heard at once.
- **The newest second** — the carrier's level, its phase, or how well it follows DCF77's phase code. The dashed line is what the symbol read should look like; the shaded part is where a 0 and a 1 differ.
- **The minute** — a column a second, the symbol read under it (filled = 1), and under them the parts of the code: minute, hour, day … Pale is the minute before, until this one gets there.
- **The fields** — what each part says, and whether its parity is right (WWVB sends none). The mouse over one tells how it is written. The code tells the minute that begins next; WWVB's tells the minute it is sent in.
- **PCSK225** sends frames of 96 bits instead: the newest bit by bit, the last ten, and the five bytes of time turned back into a date.

**MSF** takes its carrier off at each second: for 100 ms, for 100 more when the bit A is 1, for the next 100 when B is. Here at −3 dB, too weak to see in the waterfall, and still read:

![The TIME palette on MSF, 60 kHz: the newest second with A 1 and B 0, the minute with DUT1, year, month, day, hour and minute, every parity right](manual/time-msf.jpg)

**WWVB** lowers its carrier by 17 dB at each second: for 200 ms for a 0, 500 ms for a 1, 800 ms for a marker, one every ten seconds. It gives UTC, the day of the year instead of the date, DUT1, and whether the summer time of the USA begins or ends today.

**DCF77 by its amplitude**: the carrier falls to 15 % at each second, for 100 ms for a 0, for 200 ms for a 1:

![The TIME palette on DCF77's amplitude, 77.5 kHz: a second that says 0, the minute's bits and what each part says](manual/time-dcf77-am.jpg)

**DCF77 by its phase**: from 200 ms on the phase follows a code of 512 chips, turned round for a 1. The sum of the whole code is what makes it the more exact of the two:

![The TIME palette on DCF77's phase: the sum over 512 chips going down for a 1, the minute blue for 0 and orange for 1](manual/time-dcf77-phase.jpg)

**ALS162** swings its phase by one radian to each side, once for a 0 and twice for a 1. It also says whether today or tomorrow is a holiday, here New Year's Day:

![The TIME palette on ALS162, 162 kHz: the phase over the newest second, the minute, and the parts of the code with the holiday tomorrow](manual/time-als162.jpg)

**PCSK225** sends its frames under the radio's programme:

![The TIME palette on PCSK225, 225 kHz: the newest frame bit by bit, the last frames, the time's bytes turned into a date, the correction and the check](manual/time-pcsk225.jpg)

In the waterfall itself each part's value stands beside the carrier where it was sent. On any band that reaches down there the six stations are marked with their calls.

### The NTP server

Settings → System → **NTP server** (off by default; its port and delay with *advanced settings* ticked) gives the large clock to the home network: computers, cameras, phones can set themselves by it as by any NTP server, without the internet. Put the address of IonoSpotter's computer into the device's *time server* field. Only private addresses are answered. It never sets the clock of its own computer.

NTP's port is 123, and a program needs a right to open a port that low. If the tile says *not running: UDP port 123 needs a right this service does not have*, the command that gives it stands right under that: press **copy**, paste it into a terminal on IonoSpotter's computer and enter your password. Once is enough, updates keep it.

- For IonoSpotter as your user's service (`--install-service`) the command lets every program on that computer open the ports from 123 up; nothing is restarted and the server answers within a minute.
- For IonoSpotter as a system service it gives the right to that service alone, and restarts it: about a minute without reception.

Allow UDP 123 from the home network in the computer's firewall. The manager sees who asks under the large clock.

To see that it answers, ask it from a terminal on Linux with `ntpdig ADDRESS` (Debian's package `ntpsec-ntpdig`); it changes no clock. On IonoSpotter's own computer that is `ntpdig 127.0.0.1`:

![ntpdig's answer: the time, +0.004606 +/- 0.000051, s1, no-leap](manual/time-ntp.png)

The answer is the time, then how far the clock of the computer that asks is behind (here 4.6 ms), how sure that is (±0.05 ms; over Wi-Fi it may be ±20 ms) and *s1*: a server that has its time from the radio itself. In Windows: `w32tm /stripchart /computer:ADDRESS /samples:3 /dataonly`.

A visitor from outside sees the times in whole milliseconds, but how sure the large clock is as you do, on the [Panorama](#the-panoramas-page) too, where a station that shares its waterfall shows this page.

## Statistics

Statistics is the station's history: what it spotted, how busy its decoders were, what it lost, how its receiver and its antennas did. The program keeps it on its own disk in three rings — a minute for 7 days, a quarter hour for 90 days, an hour for 2 years — so the page shows up to two years back.

### The range and the summary

The buttons at the top pick the range: **6 h**, **24 h**, **3 days**, **7 days**, **30 days**, **90 days**, **1 year**, **2 years**; **grayline** shades night and day in the charts. Every chart shares one time axis and one crosshair: hover one and all of them read the same moment. All times are UTC.

The summary under it has three parts:

- **Mode** — one row per mode: how many decoders are active now (FT8 and JS8: senders in the last minute; WSPR: stations in its newest cycle; JTTY and OHF: calls in the last 30 minutes), spots and calls decoded in the range (OHF: the stations whose burst header was read).
- **Station** — telnet clients now and their mean and peak, and the share of time the radio streamed.
- **Losses** — what got lost, for the last hour and the range: IQ lost on the wire, IQ the FT8/JS8/WSPR front ends dropped, CW/RTTY decoder blocks dropped, CW v4 windows decoded late, FT8/FT4 cycles and JS8 periods skipped, the Red Pitaya's FIFO overflows. A count stands as "lost / out of how many"; the worst minute is in each value's tip. Green zero is what you want. With [helper PCs](#several-pcs-on-one-red-pitaya-helpers), a row the helpers had a part in is followed by that part ("of it on hra2", for a share "hra2's own", each with its colour's square), and a helper that lost IQ on its way from this PC has its own row.

![The range buttons and the summary: modes, station and losses](manual/st-top.png)

### The charts

- **Spots per hour, by band** — CW above the zero line and RTTY below it; then FT8/FT4 above and JS8 below; then WSPR above, JTTY hanging down from the zero line and OHF growing up from the bottom edge, the two facing each other on one scale (an older history has none); every other half on its own scale, a colour per band, each mode's name at both ends of the chart. *linear / log* and *smooth* switch the scale and the smoothing. While a shadow extractor runs, a link over the CW chart opens **the extractors compared against the RBN** (see [Extractors](#extractors)).
- **The time bar** under them — the whole history in miniature; drag the green window to move through time, **now** returns to the present.
- **Active decoders, by band** — a strip per band and mode, darker = busier. Amber over the CW strip = the CW v4 guard paused the band to keep up; red = the thermal guard paused it. Under it, all bands as one line per mode on a log scale.
- **CPU and temperature** — IonoSpotter's load in % of one core, stacked by what takes it (the CW and RTTY decoders, the rest of the program, its helper decoders), and the hottest CPU sensor in each bucket's hottest minute. On a hub with workers each chart has a line for each worker too, in its colour: its load (its program and its helper decoders, in % of one core like this PC's; the tip says it in % of all its CPUs too) and its temperature. One chart a quantity: every line is named at the right where it ends, with its last value under the name (fainter: a worker that was not connected by the range's end); there the repeated ticks of the left scale give way to the names. The IQ lost on the wire is in *What the decoders let go*.
- **Memory** — the memory IonoSpotter takes on this PC, stacked: what the program holds (malloc's *in use*), what malloc keeps for nobody after a peak (*free* — freed, but not given back to the system: a sunrise interferer's minutes can leave a gigabyte of it behind), the rest of the process (outside malloc) and its helper decoders (FT8, JS8, JTTY, OHF, WSPR …); the process's swap as a dashed red line on the same scale when there is any; on a hub with workers a line for each worker (what its IonoSpotter takes: the program in memory and in swap, and its helper decoders), every line named at the right as in the CPU card; the service's memory limit dashed (a systemd unit's `MemoryHigh`, else `MemoryMax`). The tip adds how much of the process is in huge pages and the service's whole cgroup with the page cache. When *in use* keeps growing the program holds more data; when *free* does, malloc only keeps it — IonoSpotter gives it back to the system by itself in a calm minute, 256 MB and more at a time. The whole service standing at its limit is no reason to restart: what fills it up is the page cache, which the system takes back first. A reading a minute, kept for two years (a bucket's mean); shown only at home (the LAN and the manager).
- **Disk** — **whole disk** (the default): the disk that holds IonoSpotter's state on one scale, in % of its size — IonoSpotter's own data coloured (IQ recordings, data for development, the spot database, the analysis database, the spot archive, statistics and histories, the rest of its state — recordings and the archive also once switched off), what other programs and the system use and the space the file system keeps for root in grey, the free space faint above; the line is all that is used, the legend says how much of the disk that is. **data alone**: IonoSpotter's data on its own scale (how it grows) and the free space as a line on the right — each axis to its own highest, so a full-looking chart there says nothing about how full the disk is. Where the data lie on several disks only the second view is there. Measured every 10 minutes and kept for two years; shown only at home (the LAN and the manager), never to a visitor from outside.
- **What the decoders let go** — the losses over time, shown only when the range has any: on the right, in % of the worst minute, the IQ the FT8/JS8/WSPR front ends dropped and this PC's IQ lost on the wire (dotted). A helper PC's part is hatched in its colour (its line's in the CPU card), stacked on this PC's; the IQ it lost on its way from this PC is a dashed line in the same colour at the right. A helper's losses are recorded from version 0.17.9 on — before that they counted as this PC's.
- **Workers** — on a hub with workers (see [Several PCs on one Red Pitaya](#several-pcs-on-one-red-pitaya-helpers)): a table of each worker now — its bands and decoders, Mb/s and blocks dropped on the link, spots in, CPU, version (amber when it is not the hub's; *0.17.6 → 0.17.7* while it installs the hub's), CPU temperature, how long it runs, the IQ it missed, for the manager how much of its data for development came, and a link to its log. Over time a worker is a line in the chart of each quantity, beside this PC's: its load and its temperature in the CPU card, its memory in the Memory card, what its decoders let go hatched in *What the decoders let go* — a line a worker however many bands it decodes, in the same colour everywhere. They are what a worker tells the hub every minute, kept as long as the hub's own history; the table, the load and the temperature are for everyone, the memory only at home (as this PC's Memory card).
- **Peers** — while Settings → System → Other spotters reads other spotters' feeds (`[peers]`): a table of each feed — connected or not, the CQ spots that came from it and the lines read — and how many of their spots were dropped as duplicates of what this feed sent already.
- **Passed on** — once [the igate](#aprs-is-and-sondehub-an-igate) or [ohfd.org](#ohfd-skimmer-directory-ohfdorg) has been on: how many of the frames heard on OHF and JS8 went on to APRS-IS, SondeHub and ohfd.org — today, in the last 7 and 30 days (UTC days) and in all, how many of APRS-IS's came from OHF and from JS8, when the last one went, and a link to see them: this igate's page on [aprs.fi](https://aprs.fi), [SondeHub Amateur](https://amateur.sondehub.org), [ohfd.org](https://ohfd.org). **What was sent** opens the messages one by one, the last 100 to each service: when, whose, what it was (a beacon, a balloon, a weather station, a position, telemetry, a message), where (its locator), what it says, and where it was sent — each name there opens that station's data: *APRS-IS* on the map of aprs.fi (a position from the last 7 days; anything else on that station's page there), *SondeHub* the balloon on its map (it opens with the last 12 hours, a longer time is picked there), *ohfd.org* the transmitter's page with who heard it in the last 30 days. A row's tip is the message as it was sent. From outside an APRS message is listed without its text. *Day by day* lists every day something went. A frame counts once it was sent (SondeHub and ohfd.org: once they took it); the counts are kept through restarts and updates since the day the card names, and the range at the top does not change them.
- **Shared IQ** — while this PC shares its IQ ([Sharing the IQ](#sharing-the-iq-with-other-programs)): the programs that took it and their receivers (the most at once); what it cost — the share's work in % of one core, the DDC's part of it stacked under the rest, and the Mb/s it sent them on the right; and, while the range has any, what they got that was no IQ — the samples sent as zeros (a band paused, the board offline, a receiver off the bands, and every stream's first quarter second while its buffer fills) and the packets the share was too late for. Kept as long as the station's own history, shown only at home.

![Spots per hour over 24 h: CW and RTTY, then FT8/FT4 and JS8, with the time bar](manual/st-spots.jpg)

![Active decoders by band and mode over 24 h](manual/st-active.png)

### NCDXF beacons

Eighteen beacons around the world take turns on 14100, 18110, 21150, 24930 and 28200 kHz, ten seconds each, every three minutes, always with the same 100 W into a vertical. So they are a fair measure of what your antenna hears from each part of the world. This card is there as soon as a band you receive holds one of the five frequencies (20 m needs the rate 192 kHz from the band's low edge, or a centre of its own).

- **A row a beacon**, the nearest on top, at the right its distance and its bearing (the arrow points there, north is up). The brighter, the stronger: the SNR in 2500 Hz, from −25 to +15 dB. A thin line = listened and not heard. Empty = not measured (the band was paused, or the program did not run). Over longer ranges a bar is as high as the share of its turns the beacon was heard in.
- **The buttons at the top right** pick the band. **all** puts every band together: each beacon on the band that carried it best at the time, in that band's colour, the brighter the stronger. Point at it for the other bands it was heard on. Hover for the beacon's place, the SNR, how many of its turns were heard and the weakest power that still came through: each beacon ends its turn with dashes of 100, 10, 1 and 0.1 W.
- **Click a beacon**, or choose it under the chart, and its lines on every band appear: which band carries to that part of the world, and when. **SNR** is over your noise; **level** is the signal alone in dBm, so a noisy evening does not look like a closed band. Under them the same beacon **by its power**: when 100 W came through, when 10, when 1, and when even a tenth of a watt did, and how strong each was.
- **watch the detector** opens the waterfall with the [NCDXF palette](#the-ncdxf-palette), which shows how the beacons are found.
- **off** and a dim call: NCDXF's own list says that beacon is not on the air now. You see it only when you let IonoSpotter fetch that list: Settings → Decoders → *NCDXF beacons*. It is off by default, and everything here works without the internet.

![Twenty-four hours of the beacons on 20 m, and one beacon on four bands (example data)](manual/ncdxf.png)

A beacon is measured far below what can be copied by ear, about −17 dB. It is believed only when its power follows its own call and its frequency is the one it always has, so in the first hour some are missing until they have been heard twice. A lone mark in an otherwise empty row can be a mistake: up to one cell in a thousand is. The beacons are never spotted or sent anywhere. The switch is in Settings → Decoders → *NCDXF beacons*.

### Red Pitaya

The Red Pitaya card leads with tiles: the board (its name, the ADC's bits and clock, and whether its agent said so, Settings names it or IonoSpotter found it), FPGA temperature (none on a TRX-duo: its XADC reads 0, so its chart below stays empty but for the board's restarts, and the FPGA thermal guard has nothing to go by), uptime, load, the hardware watchdog (*armed*: a board that hangs restarts by itself within about 40 s; an amber *armed?* or *no reset* means it would not — install the agent again, Settings → Receiver → Red Pitaya), each input's ADC peak in dBFS (red *clipped N min ago* when it hit full scale), the bitstream, slots on, Mb/s on each of its two IPs and FIFO overflows. The tile *reader* (agent 0.14, IonoSpotter's own bitstream) says how late the board got to the received samples in the last minutes, and how long its memory holds them — about 250 ms with every slot on. Amber: it once came past half of that. *Ran over* in red: samples were lost that many times since the agent started, and each time every band started anew; on a board with every slot in use try fewer or narrower bands. A row of chips shows which bands hold slots now. Below:

- the FPGA's hottest minute (the Zynq — 7010 or 7020 — is rated to 85 °C, the dashed line); board restarts show as ↻;
- Mb/s sent on IP A and IP B by every client, not only this one;
- each input's loudest peak (on IonoSpotter's own bitstream);
- what went wrong on the board: 5.3-ms windows clipped on each input and FIFO overflows.

![The Red Pitaya card: tiles, FPGA temperature, Mb/s per IP, ADC peaks, clips and overflows](manual/st-rp.png)

#### Cooling the board

The Red Pitaya's small heatsink is not made for a board that receives on every slot day and night. With all bands on, the FPGA runs near the Zynq's 85 °C limit; at 82 °C (Settings → System → Thermal guard) IonoSpotter starts pausing bands to cool it down. A paused band comes back by itself once the FPGA has stayed for 20 minutes under the limit minus what pausing it gained (at least 1 °C) and a margin (*FPGA margin °C*, 1) — a band's slots are worth only 1–1.5 °C on the board. If the FPGA chart above often reaches 80 °C, give the board a fan.

A ready-made 3D-printable fan holder with a DIN-rail mount is the [RedPitaya fan and DIN rail mount](https://www.printables.com/model/1946586-redpitaya-fan-and-din-rail-mount) on Printables. The model's page lists the fan, the screws and how to wire it. After fitting it, check the FPGA chart over a whole day: it should stay clearly under the dashed 85 °C line, and bands should no longer show *(FPGA hot)*.

### Phasing

The Phasing card answers one question per band: **does phasing pay?** It opens with the summary alone; the rest waits in three chapters under it, and a chapter you open stays open in your browser. The summary is three numbers: the **average gain** of CW over the better antenna (7 days, the bands weighed by how long each was measured), how many messages **merging decoded more** than the combination alone (FT8/FT4 and JS8 over the range, WSPR, JTTY and OHF since the start), and the **spots one antenna alone gave** — spots that exist only thanks to merged decoding, counted since the program started and marked in the DX cluster. **Does it pay, band by band** covers 7 days: the measured gain of the combination over the better antenna and over each antenna alone, and a verdict in words — for example *pays: +0.7 dB over the better antenna*, or *nothing either way: IN2 alone gives the same and frees a receiver of the board*. A button by a band that does not pay sets it to its better antenna in Settings (unsaved, for you to review).

**The digital modes on both antennas** shows what decoding both antennas gives (WSPR, JTTY and OHF too, when they are merged — counted since the program started): messages from the combination, from each antenna alone, merged, and which antenna each band's FT8 window prefers. The counts cover the range chosen at the top of Statistics (24 h, 7 days …) and are kept on disk, so a restart or an update does not empty them; where the kept counts begin later than the range, the note under the tables says since when. The window column is the measure of now.

**Interference and gain, channel by channel in time** is a coarse waterfall over at least the last 48 hours (the range at the top of Statistics when it is longer; the newest row on top). *Band* = **all bands** at first: every band on both antennas side by side, lowest on the left, a line between two bands and each band's name under its middle — where and when interference comes, band against band. Pick one band to see its channels whole (a pixel a channel, kHz below). *Show*:

- **interference off the floor** — how far the combination took the noise floor down on the channels where no station is held, against the antenna the band's stations are better on. Grey around 0 dB: nothing to take off (the channel listens on that antenna alone); yellow to green up to +30 dB: a null took off a noise both antennas hear alike; red: an empty channel's floor came out higher than on that antenna alone. A channel where a station is held is dark teal: its weight serves the station — it adds the other antenna's own noise too, which the station's gain repays — and its number is in *gain*.
- **gain over the better antenna** — a held station's SNR over the better antenna alone, grey around 0, yellow to green up to +15 dB, red where it lost.

On the right the medians of the same rows (with all bands: the bands' median), on the left a strip with day (yellow) and night (dark blue) at the station; dimmed rows = one antenna alone (an estimate), black = nothing read. Rows written before 2026-12-22 counted a held station's channel as interference too: there a held station's channel under −1 dB is drawn dark teal as well.

![The Phasing card with its three chapters open: the summary, the 7-day verdict per band, FT8/FT4, JS8, WSPR, JTTY and OHF on both antennas, and the waterfall of interference](manual/st-phase.png)

### The folded tables

- **Table: the bands over the last 24 h** — per band and mode: spots, spots per hour, calls decoded, busy decoders and mean SNR, each with a bar.
- **WSPR** — every station heard in the last 24 h, with the number of decodes.
- **The spot database** — how many spots and calls it holds, its size, bytes per spot, growth per day, packed days, the hourly aggregate, the writer and the search helper's state.
- **Visitors from outside** — who signed in, when, for how long and what they watched. At home and to the manager every visit the log keeps (the newest 300 first, then *show older* / *all*); from outside only the last 24 hours' calls and how long they stayed, in narrow columns side by side. At home and to the manager it starts with **the ten who stayed longest** — every visit the log keeps summed a call, the station's own call left out.

![The spot database's table](manual/st-db.png)

## Settings (manager)

Settings is one form in seven tabs, ordered by the questions a manager asks: who am I, what do I receive, which bands and modes, how do I decode, where do the spots go, who may watch, and how does the machine behave. **Save and restart** takes every tab at once.

### How saving works

- A dot on a tab = something in it was changed; a red dot = a field in it is wrong (the field says why).
- **Save and restart** first lists every change as *tab › tile › label: before → now*. Confirm, and the program checks the whole configuration, writes it with a backup of the previous file and restarts itself in a few seconds. A configuration it would refuse is never written.
- A blank field means the default.
- Uploads (the page's picture, the good-calls file) and a password change take effect at once, outside Save.

The buttons under every tab but the Log: **Save and restart** (the summary above, then the restart), **Discard changes** (back to what is saved), **Restart** (the program, without changing anything), **Export config** (the configuration file as it is saved) and **Import config…** (a file loaded into the form, for you to review and save).

### Advanced settings

Expert settings are hidden until **advanced settings** is ticked; hidden ones keep their values. A setting that costs CPU as it stands carries a **CPU** mark with what it costs, and stays visible even without advanced settings. A setting off its recommended value gets an amber edge and a *back to …* link. Each note shows its first sentence; the rest is under *(i) more*.

### The setup guide

A new station (no callsign yet) opens the guide by itself; later it is the guide button at the top of Settings. It asks, step by step: callsign and locator; the source; **which board it is**; the antennas and phasing; whether the Red Pitaya is shared with another program (only where the board has a second IP to leave it: the 122.88-16 with Pavel Demin's receiver); the receiver on the board — IonoSpotter's own bitstream (SKRS, the board's slots; **recommended**, and chosen in advance for a new station), the same with the fast receivers (16 slots + 4 Fast RX; on the 125-14 and the TRX-duo the 4 alone — then the bands and modes steps are skipped: nothing is decoded) or the board's own receiver (P1 — named, sized and limited by the board: Pavel Demin's on the 122.88-16 and the 125-14, Franco Venturi's port on the TRX-duo, none on the 125-14 Z7020), the only one for a board shared with another program; the bands and their width; the modes and the CW engine; whether to share the station on an IonoSpotter Panorama — **Share spots and RX** or **Not now**, nothing chosen for you, with what you get and what goes out listed under it ([below](#being-asked-about-the-panorama); with *Share* the project's own address `wss://ionospotter.remoteqth.com/up` and the locator's square as the name there are filled in, and how many may watch at once and the upload cap come from **Measure the connection** in the same step (Visitors → Access); a worker skips the step, its hub sends). It ends with a plan and its diagram, then either **Save and start** (it installs a bitstream if needed and saves) or **review first** (the form filled in, unsaved).

**Which board is it?** A card a board — the STEMlab 122.88-16 SDR, the STEMlab 125-14 (Zynq-7010), the STEMlab 125-14 Z7020 and the TRX-duo (Red Pitaya-compatible) — each with its converters, its inputs, its own receiver, IonoSpotter's bitstreams for it (with and without the fast receivers), whether its FPGA temperature can be read, and whether IonoSpotter has run on a real one yet; **Compare the boards** puts them side by side. Above the cards, what was found and how: a board with IonoSpotter's agent says what it is by itself; with the board's own receiver it answers the network as every Red Pitaya does, and **Detect it over SSH** looks at the board itself (its Zynq chip, its EEPROM, the image on its card) — it logs in as root once (the password is not kept, `changeme` is tried first) and leaves IonoSpotter's key there, as Install does. The board picked is saved as Settings → Receiver → Board (no longer *auto*). A 125-14's card and the antenna step say what its inputs need: the LV jumper and a 50-Ω termination.

![The guide's board step: a card a board, what was found and how, Detect it over SSH, and the boards compared](manual/wz-board.png)

![The guide's antenna step: one or two antennas, their names, phasing yes or no](manual/wz-ant.png)

![The guide's step 6, the receiver on the board: IonoSpotter's own bitstream first and recommended, with the fast receivers, Pavel Demin's original last](manual/wz-stream.png)

![The guide's last step: the plan, the board's diagram, and the two ways to finish](manual/wz-plan.png)

### The seven tabs

| Tab | Tiles | What you set there |
| --- | --- | --- |
| Station | Station · Antennas · The page · MQTT value · Inbox | Call, locator, the telnet address shown in the header; the names of IN1 and IN2 (≤ 24 characters, shown wherever phasing is); the page's picture (upload, at once) and its words; one or two values from an MQTT broker in the header (broker, a topic each, the words before and after it); the inbox — whether JS8 and OHF messages to the station are kept, for which calls and which groups |
| Receiver | Source · Rate, clock and inputs · The board · Fast receivers · Share the IQ | Red Pitaya (HPSDR P1), or a hub (this PC a worker: it decodes the bands another spotter passes on), its host (`auto` = the first idle board found), **Find Red Pitayas**; the board (found, or named: STEMlab 122.88-16, 125-14, 125-14 Z7020, TRX-duo); stream (the board's own receiver, IonoSpotter's own bitstream with the board's slots, or with the fast receivers: 16 slots + 4 fast receivers, on the Zynq-7010 boards the 4 alone), rate, clock ppm (with a measurement against the RBN), the S-meter's full scale, inputs, IP B; the board's diagram, installing or removing IonoSpotter's agent and bitstream (asks for the board's root password once, never stored); whether the fast receivers are on the page and who may tune one (the home network and the manager, the manager only, or every visitor who may watch the waterfall); whether other programs on the LAN get the IQ of the bands as from a Red Pitaya ([Sharing the IQ](#sharing-the-iq-with-other-programs)) |
| Bands & modes | Bands · Band rotation · Modes and schedules | The bands' table: each band's segment, its antenna (IN1, IN2 or both — combined Φ) and how phasing is done; the band × mode matrix (CW, RTTY, JTTY, FT8, FT4, JS8, WSPR, OHF, a column switch each), the depth of each digital mode, and schedules (UTC windows, sunrise/sunset, night/day/grayline) per band or per mode. *From CW Skimmer* imports SkimSrv's segments. [Band rotation](#band-rotation) lets sets of bands take turns when the board has fewer receivers than bands, and imports the RBN Aggregator's |
| Decoders | CW · RTTY · RTTY palette · FT8/FT4 · JS8 · WSPR · OHF · NCDXF beacons | CW engine (v4.1 DeepCW — the default, v3.1 for a small or hot PC), its extractor (fast / balanced / strict / v2 — the default / Gated rule / learned — [compared](#extractors)) and two shadow extractors for comparison (Strict and the Gated rule by default), threads; RTTY engine (DeepRTTY or classic); the palette's defaults; FT8 depth and decoder threads; JS8 submodes and the clean threshold; WSPR deep search and subtraction; OHF's frequencies — a table of every calling frequency of open-hf-2800's band plans (US, UK, IARU regions 1–3; 31 dials from 160 to 6 m), a tick each (all on by default; ● decoded now, ○ a band takes it once saved, – no band ticked for OHF receives it at its rate, the mouse over the – says why: the band not received, OHF not ticked on it, or its rate too narrow — 160 m at 48 kHz from its low edge ends at 1 844.3 kHz, under both its dials; *D* where the band plans call the Deep-SNR beacons; the band plans' own words when the mouse is over a row), and **Other frequencies** of your own (an `n` after one = its narrow slots only, a `d` = the Deep-SNR beacons too), **Deep-SNR beacons (OHFD)** (on: decoded on the dials marked *D* — about 1 % of a core a dial on a quiet band, 2–3 % on a busy one, three times that on a band whose digital modes are merged from both antennas; a slow scan of the last 130 s every 15 s), whether its messages and files are kept on the disk, for how many days and up to how many MB, and **Saved messages** — a day's texts and files to read and download; whether the [NCDXF beacons](#ncdxf-beacons) are measured, and on which bands, and whether NCDXF's list of those off the air is fetched once a day (off by default, nothing depends on it) |
| Spots out | Where the spots go · Telnet feed · Link · RBN · APRS-IS and SondeHub · OHFD Skimmer Directory · Spot archive · Filters | A matrix of mode × destination (telnet, RBN Aggregator port, PSK Reporter, WSPRnet, archive, APRS-IS, SondeHub, ohfd.org); the telnet port; the link to another web application; the RBN Aggregator port, the name, QTH and validation level the RBN's node list shows, the delay, and the FT8/FT4 ports of its FT# tab; the igate ([APRS-IS and SondeHub](#aprs-is-and-sondehub-an-igate)): its switches, the APRS-IS call and passcode; the [OHFD Skimmer Directory](#ohfd-skimmer-directory-ohfdorg): the switch, the station's page, receiver, antenna and token; the archive directory; the callsign filter, **Bad calls** (prefixes, calls or country names) and **Good calls** (added to MASTER.SCP, file upload). With the test signal as the source (Receiver → Source: mock; *No radio* in the setup guide) nothing goes to any service, whatever is ticked: its stations are not on the air. The telnet feed and the archive work. |
| Visitors | Visitors · Access · Manager | Whether visitors sign in and which addresses are free; seats (per address, in all, the length of a visit, while full) and **Measure the connection** (M-Lab's ndt7 fills in sensible numbers — also the IonoSpotter Panorama's upload cap; the Panorama takes the same seats); the manager's password |
| System | CPU · Thermal guard · Closed bands · Propagation · NTP server · Updates · Recording · Spot database · Data for development · Workers and peers · Web port | Turbo and top frequency; the thermal guard (CPU and the board's FPGA limits); parking bands with no spots; VOACAP's assumptions; the NTP server on the long-wave time; automatic updates and their hour; raw IQ recording; how long spots are kept and packed; logging for development (and, once the disk is 80 % full, stop keeping or delete the oldest); hub, workers and peers; the web port, the https port (and a certificate of your own) and the console line |

Each tile has its own on/off switch where it can be off; a tile that is off is dimmed and keeps its values. A tile that needs something else first (*Fast receivers*: the bitstream with them) is dimmed with its switch, and a line in it says what.

**Find a setting** over the list of tabs takes you to one by a piece of its name: type *addr* and it lists every address there is, with its tab and tile. It looks into the notes too, and knows the names of the keys in `headless.ini`. The arrows and Enter, or a click, open the right tab, show the advanced settings if it is one of them, and light the field up. The key **/** jumps into it.

![Find a setting: "addr" typed, every address listed with its tab and tile](manual/set-find.png)

### Log

**Log**, apart under the seven tabs, is the one place in Settings where nothing is set, so it has no Save under it. It shows the program's own log as it runs, newest at the bottom (on a hub with workers, the buttons over it pick **this PC** or a worker: its last 200 lines, its start included — a worker's warnings also appear in the hub's own log as *worker pc2: …*), and three tables: **The ten who stayed longest** (every visit the log keeps, summed a call, without the station's own call), **Visitors signed in from outside the LAN** (`visitors.tsv` in the state directory: call, address, time and the waterfall windows and sound they watched for 10 s or more) and **Refused sign-ins** (`visitors-failed.tsv`). The one-time setup code for the manager's password appears in the log until a password is set.

A Red Pitaya that IonoSpotter manages (agent 0.13) sends its own log here too: *redpitaya: its agent, 17:37:31Z: …* is a line of the board's program, *its kernel* an error of the board's system, with the time it was written there. The board forgets its log at every restart, so this is where to look when it restarted by itself — everything it sent, the system's ordinary messages included, is in `rp-log.txt` in the state directory.

### The tabs as they look

**Station** — the call, locator and feed address, the antennas' names, the page's picture with its words, the **MQTT value** and the **Inbox**.

**Inbox** keeps the messages JS8 and OHF carry for the station ([Messages to the station](#messages-to-the-station)); on by default. **Calls** shows the station's call until another is written — saved as it is, it stays the station's call, and follows it when that changes; more calls are separated by spaces. **Groups** are the JS8 groups (`@EMCOMM`) and OHF names (`#NET`) watched beside the calls, separated by spaces, each with its `@` or `#` (`@EMCOMM @AMRRON #NET`) — the station's call stays watched with them. 16 calls and groups in all. The line under it says what is watched and how many messages are kept (the newest 1000, in the state folder's `inbox.tsv`).

**MQTT value** puts one or two values from an MQTT broker into the top bar, before *telnet* — the shack's temperature, a power supply's voltage, a rotator's heading. **Broker** is its address (an IP address or a name; *:port* when it is not 1883), **Topic** what is subscribed to, **Before it** and **After it** the words around the value (*Shack*, *°C* → `SHACK 21.5 °C`; the label in the bar's capitals, the value and the unit as written). **Second topic** with its own **Before it** and **After it** adds a second value from the same broker after the first, a `|` between them (`SHACK 21.5 °C | ATTIC 4.2 °C`); empty, there is one. A value is its topic's newest message as text, 32 characters at most; with `+` or `#` in the topic, the newest message of any topic it matches. A value that has not come yet is left out of the bar. Everyone who sees the page sees the values — the broker's address and the topics stay in Settings, where the tile also says whether it is subscribed, each topic's last value and the last error (a refused subscription — the other topic stays on —, a broker that wants a password). MQTT 3.1.1 over plain TCP without a user name or password; IonoSpotter only listens, it never publishes, and it tries a broker that went away again every minute at most.

![Settings → Station](manual/set-station.png)

**Receiver** — the source and host, the rate, the clock with *Measure against the RBN* (this station's spots against the other RBN skimmers' spots of the same calls — its own, which come back from the RBN under its call, left out), the inputs, the S-meter's full scale (advanced); then **The board (Red Pitaya or compatible) — what it runs** in four numbered steps: **1** connect to the board (over SSH with IonoSpotter's own key; the first time it tries Pavel Demin's default root password, *changeme*, and asks for the board's own only when that is refused — never stored), **2** choose what it runs (**Board**, then Stream: the board's own receiver, IonoSpotter's own bitstream, or with the fast receivers — see [The board](#the-board)), **3** put it on the board (the agent and the bitstream made for this board; skipped when the board already runs exactly this build's files, compared by their SHA-256), **4** save (the summary of what changes, then the restart). In step 3, *update the agent by itself when IonoSpotter is updated* (on) keeps the board's program in step with this one: after an update of IonoSpotter an older agent is replaced within the first minutes — about a minute without the streams, never while another client streams or somebody listens on Fast RX — and when the new one does not run, the one before it comes back; a line under the ticks says what happened or what it waits for. Two advanced ticks there belong to the card and change with Install: *one IP address only* (the board makes no second address for other programs; for IonoSpotter's own bitstream the first is enough) and *SSH by key alone* (the root password lets nobody in any more; should IonoSpotter's key be lost, put the card into a PC and write `key_only=0` in its `start.sh`). A `start.sh` you changed yourself is replaced only after you confirm it, and a copy stays on the card. **Install** runs them in order and says at each step how it went — green done, amber running, red where it stopped and why; each step's own button (Connect, Install the agent, Uninstall, Save and restart) runs it alone. Under the steps the board's diagram (antennas, the slots coloured by band — 24, 16 with the fast receivers, 8 on a 125-14 or a TRX-duo — Φ joining a phased band's pair, the IPs and who takes them) and the inputs for another program (CW Skimmer Server …) on an IP IonoSpotter leaves free — on IonoSpotter's own bitstream that is counted from the slots: 24 slots leave IP B free up to 16 slots used (IP A too up to 8), the fast variant's 16 leave IP B free up to 8; and the fast receivers (on or off, who may tune one).

![Settings → Receiver on a STEMlab 122.88-16: Board auto (found), IonoSpotter's own bitstream with 24 slots, eight bands on both antennas](manual/set-receiver.png)

#### The board

IonoSpotter finds the board when it connects — the Zynq's own id (Zynq-7010 or 7020) and the model in the board's EEPROM; a TRX-duo has a Zynq-7010 and either no Red Pitaya model in its EEPROM or a STEMlab 125-14's (as the one IonoSpotter was checked on), and then only the TRX-duo apps on its card tell it apart — and **Board** says what it found: *auto — found: TRX-duo (Red Pitaya-compatible)*. Under it stands what that board has: the ADC and its clock, the top frequency (61.44 MHz on the 122.88-16, 62.5 MHz on the others), its own receiver and that receiver's top rate, and how many slots IonoSpotter's bitstream has on it. Leave it on *auto*; name the board only when it is found wrong or before the first connection. Named, Save counts the bands against that board and refuses what it cannot do, and Install takes its bitstream — never one for another Zynq.

| | STEMlab 122.88-16 | STEMlab 125-14 | STEMlab 125-14 Z7020 | TRX-duo |
| --- | --- | --- | --- | --- |
| ADC | 16 bit, 122.88 MHz | 14 bit, 125 MHz | 14 bit, 125 MHz | 16 bit, 125 MHz |
| its own receiver (Stream: original) | Pavel Demin's: 8 receivers on each of two IPs, up to 384 kHz | Pavel Demin's: 8 receivers on one IP, up to 192 kHz | none | Franco Venturi's port: 8 receivers on one IP, up to 192 kHz |
| IonoSpotter's own bitstream | 24 slots, or 16 + 4 fast receivers | 8 slots, or the 4 fast receivers alone | 24 slots, or 16 + 4 fast receivers | 8 slots, or the 4 fast receivers alone |
| S-meter full scale (empty field) | +10 dBm | +10 dBm (1 V at LV, terminated in 50 Ω) | +10 dBm (as the 125-14) | −2 dBm |

What changes with the board:

- **Stream** names the board's own receiver and its limits; on the 125-14 Z7020 only IonoSpotter's bitstream can be chosen. The fast variant on a Zynq-7010 board (the 125-14, the TRX-duo) has no band slot: Save takes it with no band at all, and the page serves Fast RX alone. On a 125-MHz board's own receiver 384 kHz cannot be chosen, IP B has no receivers (*B* and *A + B* are off in the bands' IP column; both antennas of a phased band come on IP A, *A · 2 receivers*), and the diagram shows IP A alone.
- **Slots** — the bands' count and the diagram go by the board: *3 of 8 slots* on a TRX-duo. Save refuses bands that need more (*the bands take 11 slots (a phased band two), the bitstream on the TRX-duo has 8 — turn bands off*).
- **Install** on a 125-MHz board puts the agent beside the board's own receiver (its start.sh kept as `start.sh.stock`): with that receiver the agent only watches the board — temperature, hardware watchdog — and the receiver streams as before; with IonoSpotter's bitstream the agent serves the stream. A TRX-duo that asks to be switched off and on first (its image's `/tmp/needs-reboot`) is never restarted from the page: switch it off and on by hand.
- **The S-meter's full scale** (Rate, clock and inputs, advanced: *S-meter full scale, dBm*) — the level in dBm into 50 Ω that fills the ADC; the waterfall's and Fast RX's S-meters read dBFS + this. Empty = the board's (the placeholder names it). None of the table's numbers is measured yet — the 122.88-16's is the page's value of before, the others the boards' specifications (the 122.88-16's own profile even suggests −2 dBm); measure your own with a generator.
- **The 125-14's inputs** are 1 MΩ with an LV/HV jumper each: set both to LV and terminate them in 50 Ω for an antenna. The Antennas tile (Station) warns while a 125-14 is the board.
- **Warnings** under Board: the form asks for something the board cannot do (a band on IP B of a one-IP receiver, 384 kHz on a 125-MHz board's own receiver, the fast receivers off the 122.88-16, the original receiver on a 125-14 Z7020), or IonoSpotter found another board than Board names (*IonoSpotter found a TRX-duo there — Board says STEMlab 125-14 Z7020*).

![The board's card on a TRX-duo: Board auto — found: TRX-duo, IonoSpotter's own bitstream with 8 slots, the diagram with one row and IP A](manual/set-board-trx.png)

**Bands & modes** — the board's diagram again, the bands' table (on, name, centre, range, antenna, rate), how the two antennas are combined, whether FT8/FT4/JS8 are decoded on both antennas and whether WSPR, JTTY and OHF are merged too (a tick each), **Add band**, **From CW Skimmer**, then the [band rotation](#band-rotation) and the band × mode matrix. Under each tick of the matrix stands its engine or depth (*v4.1 DeepCW*, *DeepRTTY*, *Deep ×3*, *4 submodes ×3*); a click opens it. Note the amber edge, *not the default setting — back to …* and the **CPU** mark on a costly choice.

![Settings → Bands & modes](manual/set-bands.png)

#### Band rotation

A STEMlab 125-14 or a TRX-duo receives 8 bands at a time at most. **Band rotation** lets more of them take turns: a *set* of bands is received from its start until the next set starts, like the .ini rotation the RBN Aggregator does for CW Skimmer Server.

![Band rotation: three sets on a board of 8 slots, day from sunrise, night from sunset, contest for the weekend](manual/set-rotation.png)

1. Tick **sets of bands take turns on the board's receivers**. Two sets appear, *day* from sunrise and *night* from sunset (06:00 and 18:00 UTC while the station has no locator). Name them as you like; **Add set** adds another, up to 8.
2. Tick all the bands you want in the **Bands** table above, 16 at most. While the rotation is on, it does not stop you at 8.
3. In each set's column tick its bands. A band may be in more sets; a band in none is *always on* and takes a receiver in every set. The last line counts each set: none may take more than the board has.
4. Set the **starts**: a time in UTC, or sunrise or sunset with the minutes after it (*30*) or before it (*-30*). The line under it says when that is today. A set has no end of its own: the next one ends it.
5. **Weekend only** sets take over from Saturday 00:00 to Monday 00:00 UTC, for contests; the other sets then rest until Monday.
6. **Save**.

**From RBN Aggregator** takes the rotation you already have there. Choose `Aggregator.ini` (in the Aggregator's folder) and the SkimSrv .ini files it names: `Aggregator.ini` holds only the starts, the bands of each set are in its SkimSrv .ini. In one go or in several, `Aggregator.ini` first; the page says which are still missing, and with a reason which it did not take: no other file is. It fills in the sets, their starts, their bands and the Rate; its contest files become *weekend only* sets when the Aggregator switches rotations at weekends. Check it, then Save. The files are read in your browser and sent nowhere. With the rotation here, switch the one in the Aggregator off: it has no SkimSrv to start any more.

What to expect while it runs: the change costs about a second of reception on every band. A resting band says *rests (rotation)* in Status, with the set that is on and the time of the next one in its tip; its waterfall stands still and says the same; its spots so far stay. A band's own schedule still applies while its set is on. On the RBN your node shows the bands of all its sets.

**Decoders** — CW and RTTY engines with what they cost (v4.1 DeepCW's network runs in 8-bit integers where the processor has VNNI — Intel since the 11th generation and the 10th's Ice Lake, AMD since Zen 4 — for about a fifth less CPU in CW and the same spots; the compute check then says *int8*), the extractor presets and the shadow extractor ([Extractors](#extractors)), the RTTY palette; FT8/FT4, JS8 and WSPR each say on which dials they decode (on 6 m FT8 has two: 50.313 and 50.323 MHz, the intercontinental one) and how they are doing (cycles decoded, spots, PSK Reporter or WSPRnet uploads — counted since the start, whose time the line names).

![Settings → Decoders: CW and RTTY, then FT8/FT4, JS8 and WSPR (OHF with its frequencies stands under them)](manual/set-decoders.png)

**Spots out** — the routes matrix (a click on a destination's name ticks or clears its column; – = cannot go there), the telnet port, the link, the RBN Aggregator, and the filters. The RBN Aggregator connects to its port and registers your node from what the port tells it, as it does with CW Skimmer Server: Station → Call, the **Name** and **QTH** of the RBN tile (blank: the call, no QTH) and Station → Locator — give it 6 characters (JN18EU), as the Aggregator asks; the RBN's node list shows all of them, the locator whole. Where CW Skimmer Server tells its validation level (Normal), IonoSpotter tells the extractor its CW bands decode with — *v2.1* by default; the tile's **Validation level** (under *advanced settings*) sends a word of your own instead, *Normal* as CW Skimmer does. The Aggregator learns it as it connects: after a change, restart the Aggregator. In the Aggregator: Skimmer IP = the PC IonoSpotter runs on, Skimmer Port = the RBN tile's port, Skimmer Call = your call. The spots go to it in CW Skimmer Server's own line, so the RBN lists each with its mode (CW or RTTY), SNR and speed; the telnet feed keeps the cluster's line, with the mode in it. Saving (and an update) restarts the spotter, but the telnet clients and the RBN Aggregator stay connected: they only get no spots for the seconds of the restart.

**FT8 and FT4 to the RBN.** The RBN takes FT8 and FT4 only through the Aggregator's **FT#** tab, which listens for WSJT-X's UDP messages — one source a WSJT-X. IonoSpotter sends them as if every FT8/FT4 dial it decodes were a WSJT-X of its own: each dial its own UDP port, from the RBN tile's **FT8 / FT4 port** (2237) up in frequency order, to the address the Aggregator logged in from (**FT8 / FT4 to**, under *advanced settings*, names another). The tile lists the dials and their ports while it runs. In the Aggregator open FT#, tick **Use?** of the sources with those **Port Numbers** and press **Apply Changes**: sources 11 to 21 are set to 2237 to 2247 out of the box, so up to 11 dials is only ticking; a 12th dial and on needs sources 22 and on given the next ports. Only the messages the Aggregator spots go — a CQ, and "call call R-report" — and it spots each call once a dial in 10 minutes at the dial frequency, as it does from WSJT-X. Tick FT8 and FT4 for the RBN Aggregator in *Where the spots go* — they are not ticked out of the box, as those ports are WSJT-X's own, where JTAlert or GridTracker may listen on the Aggregator's PC; nothing goes until an Aggregator is logged in. An Aggregator in a container (podman, docker) needs those UDP ports published to it. Status → Details → *RBN now* counts what went.

![Settings → Spots out](manual/set-spots.png)

#### APRS-IS and SondeHub: an igate

Stations on OHF and JS8 send their position and short messages meant for APRS. With **APRS-IS** on, IonoSpotter passes what it hears on to the APRS Internet System, where [aprs.fi](https://aprs.fi) shows it on its map; with **SondeHub** on, the balloons go to [SondeHub Amateur](https://amateur.sondehub.org). Both are off until you turn them on, and IonoSpotter only listens — it never transmits, so on APRS-IS it is a receive-only igate (path `qAO`, your call).

- **What goes to APRS-IS** — from OHF: a Deep-SNR beacon (OHFD) as its schema says — a beacon's locator, a balloon's GPS position with its altitude, temperature and speed (only while the balloon says its fix is live), a position, weather, telemetry, the frequency and mode a station says it is active on; never a page's answer or a situation report; a packet a station sent on OHF's APRS stream, under its own call. From JS8: `@APRSIS GRID` (the station's locator as a position) and `@APRSIS CMD` (an APRS message to a station), the way JS8Call's own gateway takes them — only once every frame of the message was heard and a command's checksum is right, only from a sender heard clean or already confirmed, and never a message that holds control characters.
- **What goes to SondeHub** — an OHFD balloon (schema 1) with a live GPS fix, under **Call** of the Station tab; your station's place is the centre of the locator's first four characters (about 100 × 50 km) — the whole locator never leaves the station.
- **Call** — the call IonoSpotter logs in to APRS-IS with; empty = your call with `-10` (`OK1HRA-10`), the SSID igates usually take. At most 9 characters, no `/P`.
- **Passcode** — APRS-IS lets a call send only with its passcode, a number every APRS program can work out from the call. Type it and press **Set**: it is checked against the call (a wrong one is refused) and kept in a file of its own, never in the settings file; **Forget** removes it. The line beside says whether one is set and whether it matches the call.
- **Server** (advanced) — `rotate.aprs2.net:14580` by default; **SondeHub's address** (advanced) only for a test server.
- The tile's last line says what the igate is doing: logged in (verified), how many frames went out since the start, the last one and when, why a frame was refused; Statistics → *Passed on* keeps the counts by the day, over restarts. The routes matrix says which modes go (OHF and JS8 to APRS-IS, OHF to SondeHub); a band's helper never sends — its frames reach the hub, which does.

#### OHFD Skimmer Directory (ohfd.org)

[ohfd.org](https://ohfd.org), run by Jason NT7S, lists the stations that listen for OHF's Deep-SNR beacons (OHFD) and shows what they hear. With **list this station on ohfd.org** ticked, IonoSpotter tells it every 10 minutes that it is listening — on which frequencies — and passes on every OHFD frame it hears there as a spot. It is off until you turn it on.

- **When it is listed** — only while OHFD is scanned on one of the directory's frequencies: the Narrow calling dials of the band plan (Settings → Decoders → OHF, the D column, 160 m to 6 m). A band off by its schedule, the thermal guard or a pause leaves the dial out; with none left nothing is sent, and the directory shows the station stale after 15 minutes. Frames from other frequencies never go there.
- **Who and where** — your **Call** of the Station tab (the directory refuses placeholders such as TEST or N0CALL) and the first four characters of your **Locator** — never the whole locator.
- **This station's page**, **Receiver**, **Antenna** — shown in the directory beside your call; the page must be a public `https://` address, this page as seen from outside for example.
- **Token** — optional. The first heartbeat with a token claims your call in the directory; after that it takes heartbeats for your call only with the same token, so nobody else can show your call online. **New** makes a random one in the field — copy it somewhere safe before **Set**; Set keeps it in a file of its own (never in the settings file, never shown again), **Forget** removes it. A lost token can be cleared only by the directory's operator.
- **Directory** (advanced) — `https://ohfd.org` by default; another address only for a test server.
- **OHF** in the routes matrix's ohfd.org column sends the frames; cleared, only the heartbeat goes.
- The tile's last line says the state — waiting (OHFD not scanned on a directory frequency now), online, refused (with the directory's reason) — the dials, the last heartbeat, the spots sent, those the directory already had, and any refused. While it is listed, Status links [ohfd.org](https://ohfd.org).

#### How often a spot goes out

The routes matrix says *where* a mode goes; how often the same station is sent again is fixed in the program:

| Destination | How often |
| --- | --- |
| Telnet feed and RBN Aggregator port — CW, RTTY | A call again after 10 minutes, or sooner when it moved by more than 100 Hz (a QSY); at most 5 spots a second in all. A call MASTER.SCP does not know waits 60 s first (`[feed] settle_nodict_s`); `fresh_s` (120 s: the call must have been read lately) and `fold_s` (600 s: a call alike to one just sent, near its frequency, is held back) are set in `[feed]` too. The RBN port can hold each line `[rbn] delay_s` (0–99 s) first |
| RBN Aggregator — FT8, FT4 | Every CQ and "call call R-report" message as it is decoded, a dial on its own port of the Aggregator's FT# tab; the Aggregator spots a call once a dial in 10 minutes |
| Telnet feed — FT8, FT4, JS8, JTTY, WSPR, OHF | A call once a band and mode in 10 minutes (OHF: a station's file once more beside its beacon); JS8 and a one-frame JTTY message only once confirmed (the page shows them before; the same holds for PSK Reporter) |
| Not calling CQ (CW, ·DE) | The page and the archive only, a call once a band in 10 minutes — never the telnet feed, the RBN or PSK Reporter |
| A worker's or a peer's spot | Dropped when this feed sent the call within 10 minutes and 300 Hz, whoever spotted it |
| PSK Reporter | A datagram at most every 5 minutes (sooner only when full); each call once an hour a band and mode (OHF: a beacon or a station that sent something — a header alone is spotted, not reported; every Deep-SNR beacon; JTTY under the mode name `JTTY`, which is not an ADIF mode yet but PSK Reporter shows it) |
| WSPRnet | Each spot after its 2-minute cycle; a failed post is tried again with the next cycle |
| APRS-IS — OHF, JS8 | OHF: the same frame of a station once in 2 minutes (an OHFD frame heard again, on another dial or by both antennas; a packet on OHF's APRS stream repeated); JS8: the same @APRSIS message of a station once in 10 minutes, 30 messages an hour in all. Our own call never; up to 256 frames wait 5 minutes while the server is away |
| SondeHub — OHF | Each OHFD balloon frame as it is decoded, the same frame once in 2 minutes; when SondeHub cannot be reached it is tried again after 15, 30, 60 and 120 s, a frame SondeHub refuses (an HTTP 4xx answer) is not sent again |
| ohfd.org — OHF | The heartbeat every 10 minutes while OHFD is scanned on a directory frequency (sooner, at least 4 minutes after the last, when those frequencies change; a failed one again after a minute); each OHFD frame from those frequencies as it is decoded, the same frame once in 2 minutes; tried 3 times when the directory cannot be reached (15, 30 s; a minute when it says it is busy), never again once it refused the frame |
| IonoSpotter Panorama | Each spot as it goes out, in order; after a lost connection the spots of the last 2 hours not yet confirmed are sent again |

**Visitors** — sign-in and free networks, seats with the connection test, and the manager's password with **Change the password** and **Sign out**.

![Settings → Visitors](manual/set-visitors.png)

**System** (here without advanced settings) — the CPU's turbo and top frequency (with the one-time command that lets IonoSpotter set them), VOACAP, updates (running and latest release, **Check now**, **Install now**, **Back to** the previous version) and the spot database.

![Settings → System](manual/set-system.png)

### Extractors

With CW v4 (*v4.1 DeepCW*) the **extractor** decides which of the decoded calls is spotted: the station that owns its frequency, read well enough. Settings → Decoders → **CW v4 extractor** chooses it for every CW v4 band.

| Extractor | CQ WW CW 2026: found / held / wrong | Off a contest: found / held / wrong | Synthetic locked test: held / wrong | What it is |
|---|---|---|---|---|
| Fast | 87.7 % / 2.3 % / 0.3 % | — | — | spots a call read once sooner |
| Balanced | 87.4 % / 1.6 % / 0.3 % | 79.9 % / 5.1 % / 1.3 % | 2.8 % / 3.2 % | the evidence extractor as released |
| **Strict** | 87.4 % / 1.7 % / 0.3 % | — | — | waits for a second read; the default from 2026-12-13 to 12-23 |
| **v2** (default) | 87.4 % / 1.3 % / 0.2 % | 79.4 % / 2.0 % / 0.7 % | 1.1 % / 0.7 % | the default since 2026-12-23, with Strict and the Gated rule beside it as shadows; fewer callers spotted as runners and fewer wrong calls; it spots later (synthetic: a median of 78 s from the first CQ, against 64.5 s for balanced) — [how it was made](EXTRACTOR-V2.md) |
| **Gated rule (WX7V/WF8Z)** | — | — | — | the SparkGap skimmer's spot rule — Chris White WX7V's, with Fred Krause WF8Z's additions — ported to C: the words in 30-s windows through 13 gates (reads by the RBN's call patterns, keyword ties, the frequency's owner). On Fred's four recordings it spotted fewer real calls than balanced (842 / 906) with fewer unconfirmed (0.52 % / 1.20 %), 30–50 s later — [what it is](EXTRACTOR-GATED.md) |
| **Learned** | — | — | — | v2.1 inside, but a model trained on real air decides which call goes out, and when: LightGBM on the CQ WW 2026 recordings and two weeks of off-contest sessions, the RBN as the teacher. A call goes out once the model is 97 % sure of it and has read it twice, so a little later than balanced. It needs no internet: it reads the decoded words, MASTER.SCP, your good calls and **its own dictionary** — every call your IonoSpotter spotted in the 30 days before, on which bands and whether in a digital mode (a bust repeats on its band, seldom on another, never in FT8). The RBN taught it, it never asks the RBN. Fewest wrong calls of all on the week below. CW only |
| Text (benches only, `SKIM_EXTRACT=current`) | 91.6 % / 28.1 % / 0.9 % | 86.8 % / 9.2 % / 7.1 % | — | the text extractor of before; left the choices in December 2026 |
| *CW Skimmer Server, for comparison* | 80.5–81.1 % / 1.1 % / 3.0 % | 74.1 % / 0 / 1.5 % | — | recorded live beside it on the same receiver |

*Found* = of the real stations (those the RBN confirms or both spotters heard), *held* = a pileup's caller spotted on the runner's frequency as if it were the runner, *wrong* = a busted call; the RBN is the referee. CQ WW: the whole contest, 254 pieces, 159.6 band-hours, 160–15 m; off a contest: 80 and 40 m on an evening of 2026-12-03, 2.5 hours. The synthetic locked test: 110 scenes nobody had looked at, every sent character known (Vojta OK1IAK's method), run once — see [Extractor v2](EXTRACTOR-V2.md). — = not measured. The text extractor's numbers are from 2026-12-01, before the later changes of the pipeline.

**A week of one station, and the RBN skimmers around it.** The table above has a column per test, each measured once, some before later versions. This one runs every extractor of today on the same words: IonoSpotter hra3's own sessions (JO60, Settings → System → *Data for development*) from 2026-12-11 15:00 to 12-15 10:00 UTC, no contest, 646 band-hours on 160–15 m (10 m had no spots). Each extractor's spots were judged against the RBN's spots of the other skimmers (OK1HRA's own left out), a call once a band-hour:

| Extractor | Calls spotted | Confirmed by the RBN | Not there that day | A bust | Wrong |
|---|---|---|---|---|---|
| Fast (fast-0.1) | 9851 | 9476 | 216 | 94 | 3.1 % |
| Balanced (balanced-0.1) | 9763 | 9436 | 188 | 86 | 2.8 % |
| **Strict** (strict-0.1) | 9716 | 9397 | 192 | 81 | 2.8 % |
| **v2** (v2.1, default) | 9556 | 9302 | 143 | 55 | 2.1 % |
| **Gated rule (WX7V/WF8Z)** | 10168 | 9771 | 177 | 158 | 3.3 % |
| **Learned** (learned-0.1o, with its own dictionary) | 10032 | 9841 | 123 | 33 | 1.6 % |
| *16 RBN skimmers nearby (DL, OE, OK)* | 4615–12053 each | | | | 1.1–3.6 %, half of them 1.5 % or under; all together 2.0 % |

*Not there that day* = the RBN never heard the call that UTC day (a call misread into another real one, or a station the RBN did not hear); *a bust* = the RBN heard a call one or two characters off near that frequency; *wrong* = both, of the calls spotted (the rest: neither confirmed nor explained). The RBN's skimmers were judged the same way: each one's CW spots inside the same band segments (hra3's receivers) and band-hours, against the RBN without that skimmer. Compare the *wrong* column, not the counts: they hear with other antennas from other places. The judge is the RBN, which those skimmers are part of — a call they all misread alike counts as confirmed, which favours them. Learned's dictionary here was the station's own spots of the days before each hour (hra2's and hra3's); without it learned spotted 9863 calls, 1.7 % wrong. One more skimmer nearby was left out: about a quarter of its spots stood 5.0 kHz off the others' spots of the same calls, which the judge would count as wrong.

**Learned's own dictionary.** IonoSpotter keeps every call it spotted, a day at a time, for 31 days (`own-calls/` in the state directory), whichever extractor is in use; a first start fills it from the spot database. Learned uses it once 7 days are there — its spots are then reported as *learned-0.2o* (one line on the extractors' page with *learned-0.2*), until then the model without it decides. Nothing of it comes from the internet. Both models were retrained on 2026-12-21 on ten more days of hra3's air (before: *learned-0.1o*, *learned-0.1*); on the days after, never trained on (12-19 … 12-21, 520 band-hours), the model with the dictionary was wrong on 1.08 % of its calls, the one before on 1.31 %, v2.1 on 1.59 % ([how it was measured](EXTRACTOR.md#retrained-on-more-air-learned-02-2026-12-21-dan)).

**A call cut in two, a portable call's piece.** The decoder sometimes puts a word space into a call (SP1AE "N", "D" K5LN): two neighbouring pieces that together make a valid call are read as that call, where its shape is no rarer than the piece's — a call MASTER.SCP does not know only once it was read whole, or joined alike, before. A call read beside a portable prefix or suffix ("SV1/", "/P") in half its reads or more is not spotted on its own (SV1/4L6MM read as "SV1/" and "D6MM" spotted D6MM). On a week of hra3's own sessions strict's busts fell from 4.32 to 3.26 % and it confirmed 2.8 % more calls; v2 2.46 → 1.94 % ([how it was measured](EXTRACTOR.md#a-call-cut-in-two-a-portable-calls-piece-2026-12-14-dan)). Every CW extractor does it since 0.16.2; their spots are reported as **fast-0.1, balanced-0.1, strict-0.1, v2.1** from then on, so a comparison knows which version spotted what — the setting keeps the bare name.

**Shadow extractor 1** and **2** (Settings → Decoders, under the extractor): one or two more extractors run on the same CW v4 words and send nothing. What it would have spotted goes to the analysis database — each spot of the extractor in use says whether the shadow had already spotted the call (`shadow`), each spot of the shadow is an event of kind `shadow` with whether the extractor in use had (`seen`) — to the datalog's extractor trace and to the status of each CW band (both extractors' spots, how many of each the other had within 15 minutes, before or after). It is how to try v2 or the Gated rule on your own station before choosing it. By default shadow 1 is **Strict** (v2 where Strict is the extractor in use) and shadow 2 the **Gated rule**, so the comparison runs from the first start; *none*, or the same one as the extractor in use (or, for shadow 2, as shadow 1), runs no shadow.

**The extractors against the RBN.** While a shadow runs, IonoSpotter logs in to the Reverse Beacon Network's telnet feed under your call and judges every spot of every extractor against it; Statistics then shows a link over *Spots per hour, by band* — **The extractors compared against the RBN** — to a page of its own, open to everyone who may see the Statistics. It draws three charts in time, one line per extractor and one crosshair through them: **recall** (of the stations any extractor had and the RBN confirmed, the share this one found), **held** (episodes on a frequency another station holds — a caller or a misread) and **bust** (the RBN heard another call 1–2 letters off); under them the totals and the same by band. **The totals and the bands count equal conditions only**: the extractors that ran together at the end of the window, from the hour they did on — after a change of the extractor or a shadow, from the next whole hour (the line above the totals says from when and why, and which extractor in the window is left out because it ran under other settings); in the charts the hours before are dimmed, a line where counting starts. Each band-hour's confirmed stations count for every one of them, also where one spotted nothing there (its recall falls; before, that band-hour was missing from it). An extractor keeps its line and colour whatever its role, and across its versions — a change of what it spots gets the next number (strict → strict-0.1, v2 → v2.1) and a dashed mark at the hour it came, the versions named in *Who is who*, the totals and the tip. **Learned**'s line is drawn stronger and over the others, so no other line hides it. The range buttons (24 h … 90 days) and the **time bar** under them work as in Statistics: the bar is the whole history in miniature, the green frame the window the charts, the totals and the bands show — drag it, or click where it should be; **now** returns to the present. *CW / RTTY* switches the mode while the DeepRTTY shadow runs too. An hour shows about 1 h 50 min after it ends (its spots are judged 30 minutes after them); a restart or a lost RBN link costs the spots of those minutes, every extractor alike. The history is kept 90 days. **DeepRTTY shadow extractor** (advanced, under the DeepRTTY extractor) does the same on DeepRTTY's words (fast, balanced or strict; the events carry the mode RTTY).

### Several PCs on one Red Pitaya: helpers

A Red Pitaya streams to one program at a time. When a station has more bands than one PC can decode, the PC that owns the board — the **hub** — can hand some bands to other IonoSpotters on the same LAN, and they join it **by themselves**.

![Helpers join the hub by themselves — one layer under it](manual/hub-helpers.svg)

**On the hub** (Settings → Bands & modes): in the column *decoded by*, pick **any helper on the LAN (offered)** for each band the hub should offer instead of decoding it. The column is a list to pick from, never a name to type: *this PC*, *any helper*, every PC connected to this hub now (with what it does — *decoding 2 bands*, *connected, idle*) and the workers found on the LAN as the tab opens. It is in sight once another PC is known or a band names one (else under *advanced settings*). A row another PC decodes is tinted in that PC's colour — the same colour in the band × mode matrix, where its line says *→ pc2* — and a legend under the table lists each PC, how many bands it has and whether it is connected. The hub keeps receiving those bands, but decodes none of them itself; a helper that joins gets them. The hub server must be on (Settings → System → Other spotters: *a hub*). The Status table shows such a band as *offered · waiting for a helper*, and *on pc3* once a helper holds it; the Workers table (Statistics → Workers) marks the helper as *helper*.

**On the helper** nothing has to be set: it is an ordinary IonoSpotter whose receiver is *auto* (the default). When it finds the Red Pitaya busy (or finds none) for 20 seconds, it asks the LAN whether a hub offers bands. If one does, it restarts as that hub's helper:

- it takes up to *At most* bands (Settings → System → Other spotters; empty = a quarter of its CPUs), and asks for its **own** bands first — so a helper set up for 20 m gets 20 m when the hub offers it;
- the hub's decoding settings apply to them, and its spots go up to the hub, which sends them out on **its** telnet feed, RBN port, PSK Reporter and archive, under **its** call — the station stays one point to connect to;
- it takes the hub's whole configuration but the hub's own machine (the receiver, the board, the page, the feed's ports, the uploads, the archive, the recording and the database stay the hub's), and the files the hub's decoders read — the call list (MASTER.SCP), the good calls, the Gated rule's patterns and the hub's own dictionary — so it decodes as the hub would; a change on the hub's page reaches it within a minute (the good calls at once);
- it sends everything up: its spots, its FT8/FT4, JS8, WSPR, JTTY and OHF decodes (the hub's palettes show them, the hub uploads them), its minute of statistics (in the hub's Statistics as the hub's own bands), its machine (a line in the hub's CPU, temperature and Memory charts), its data for development (under the hub's *Data for development* folder, `workers/<name>/`), the shadow extractors' spots (the hub's comparison against the RBN), its status and its log (the hub's Settings → Log). The only thing it does not send is the IQ: the hub records what it receives itself;
- the hub's Statistics shows it in the **Workers** table: its bands and decoders, its version (amber when it is not the hub's), its CPU and the CPU's temperature, how long it runs, the IQ it missed, for the manager how much of its data for development came, and a link to its log. Its own page keeps running, but nothing on it is needed;
- it runs the hub's version: as soon as it sees the hub running a newer one (the hub updated at its hour, or by hand), it downloads that release, checks it as every update and restarts into it — the version cell says *0.17.6 → 0.17.7* meanwhile, its tip what is happening (waiting for the release's signature, say). Its own install hour never puts it ahead of the hub. Settings → System → Updates on the hub, under *advanced settings*: *workers follow this PC's version* (on by default) — off, each helper updates at its own hour;
- its header says *helping a hub: N bands*;
- a band on **both antennas** (phased) stays phased: the hub sends the helper both antennas — twice the network traffic of a band on one, about 9 Mb/s at 96 kHz — and the helper phases the band just as the hub would; its spots come with their Φ dB, A|B % and A↔B, and the hub's page shows the band's phasing as its own: the Status table, the waterfall's Φ and the phasing panel (a try or Save there runs on the helper; Save writes the hub's settings), Σ in the waterfall, Statistics → Phasing. Digital modes decoded on both antennas (FT8/FT4 and JS8 *merged*, WSPR, JTTY, OHF) run on the helper and are merged at the hub as if decoded there: a message once, the spot only one antenna gave marked, the counts in Statistics → Phasing. A helper of an older version gets antenna A alone (the hub's log says so);
- one helper may take bands of different widths — 160 m at 48 kHz and 10 m at 384 kHz, say: each band comes at the rate the hub receives it (IonoSpotter's own bitstream: the band's own *Rate*); a helper of 0.17.2 or older gets only the bands at its first band's rate, and the hub's log names the others;
- its configuration file is not changed. When no IQ comes from the hub for 2 minutes (the hub stopped, or it has nothing left for it), it goes back to its own settings and looks for the board again.

Two helpers never take the same band: the hub hands out each offered band once, and a band frees up again when its helper leaves. A helper that finds nothing free stays on its own and asks again every 30 seconds. **It is one layer only:** a helper never runs a hub of its own, so nobody can join a helper — there is no chain of PCs, every helper talks to the hub directly.

To keep a PC from joining anyone, untick *help a hub by itself* on it. **One particular PC for a band:** on that PC, Settings → Receiver → Source *a hub* (Hosts *auto*), and save — it connects to the hub by itself and waits there, idle; on the hub it then appears in *decoded by*'s list (*pc3 — connected, idle*), and only that PC takes the bands that name it.

### Sharing the IQ with other programs

IonoSpotter can be a Red Pitaya for the other programs of your home network: CW Skimmer Server, Thetis, SDR Console, Quisk or another IonoSpotter find this PC as a board and get the IQ of the bands IonoSpotter receives. The board stays IonoSpotter's alone, and each program has receivers of its own — what it sets (frequencies, rate, how many receivers, transmit) changes nothing on the board, the bands or what IonoSpotter decodes.

![Settings → Receiver → Share the IQ: eight bands shared, each from both antennas; an IonoSpotter on 20 m's centre at its rate gets the band's IQ byte for byte, a program with CW Skimmer Server's eight 96-kHz segments gets 40 and 30 m byte for byte and the other six through the DDC](manual/set-share.png)

**Settings → Receiver → Share the IQ** (off by default):

- **the switch** — *other programs on the home network take the IQ of the bands ticked here*;
- **the table** — a row a band received, 10 m on top: *set the program to* (the band's centre and rate: a receiver of the program set exactly there gets the band's IQ as the board sent it, byte for byte), a tick for **IN1** and for **IN2** where the band is received on that input (a band on both antennas has both; – where it is not), and the Mb/s one receiver of a program takes. A tick in a column's head ticks or clears the whole column. A band added to the bands' table comes ticked by itself while every tick is on; a band switched off there leaves the table and comes back as it was;
- **A program that cannot choose the input gets** — shown while a band is ticked on both inputs: CW Skimmer Server (HermesIntf), Thetis and SDR Console take the board for a one-ADC Hermes and never say which input they want, so they get this one there; another IonoSpotter chooses for itself;
- *advanced*: **Programs at once** (4; two from one address at most — a third start from there takes its oldest stream, as on the board the last start wins) and **All of them together at most, Mb/s** (200; a program on this PC is not counted);
- **the programs streaming now** — the address, since when, its receivers × rate, Mb/s, how much of it went as zeros, and how it shows it is alive (*phasing*: an IonoSpotter that phases a band over the share); under it each receiver: its frequency, the band and input it takes and what it gets (*the band's IQ, byte for byte*, *DDC 192 → 96 kHz*, or *zeros* and why), and under the table what the DDC costs. **Stop** ends a program's stream — for one that is gone but never said so (HermesIntf behind a Windows firewall gives no sign at all); it may start again.

Save shows *Receiver › Share the IQ › The bands shared: every band on every input → off 17m IN2* and restarts IonoSpotter. **A program streaming stays connected over the restart** (and over the night's update): its packets stop for a fraction of a second and go on, the sequence numbers jumping on by the time away as on a board that lost them.

In the program: this PC's **wired** address (a Wi-Fi interface does not answer a broadcast), the frequency calibration at **1.0** (IonoSpotter corrected the board's clock already), and each receiver anywhere in a band ticked here, at 48, 96, 192 or 384 kHz. On a band's centre at the band's rate it gets the band's IQ as the board sent it; anywhere else IonoSpotter's own DDC moves the band's IQ there — only the band's own part (±0.45 of its rate; a receiver reaching past it gets zeros there, never the board's edge), at the level and phase it came (two receivers on one frequency, IN1 and IN2, stay in step). A new DDC receiver is taken while the CPU has room and no thermal or load guard holds a decoder off — the decoders come first; the table says *zeros — no CPU …* until it is taken (tried every 2 s). This PC's firewall must let UDP 1024 in; on a network you do not trust, only from the programs' PCs. A program that takes "the first free board" may find the board's own IP B free and take it: give it this PC's address. A band a program takes is received also outside its schedule and while Closed bands or the CPU's thermal guard would stop it — never past the board's own thermal guard (the program then gets zeros, and the table says why). Another IonoSpotter takes a share only by its address (Settings → Receiver → Hosts), never with *auto*. It phases a band the share has on both inputs as it would on the board — antenna *both* in its bands' table, either way of taking the receivers: the share is one address, so what would go to the board's IP B comes from the share too, while 8 receivers are enough.

Status → Details says *shared IQ: UDP 1024 as a Red Pitaya · 3 bands · 1 of 4 programs (3.3 Mb/s)*; Statistics → **Shared IQ** shows it over time.

## About and the link

### About

**About** names the authors — developed by Dan OK1HRA (a link to hra.remoteqth.com) with the generous support of Vojta OK1IAK and Pavel OK2PMU, a derivative of the original by Richard OK1BR (at its foot) — and the decoders the station runs on: Richard OK1BR's engine, e04's DeepCW and DeepRTTY, Vojta OK1IAK's SDRIAK (CW v4 follows its DeepCW analysis, and his recipe for running the network in int8), WSJT-X, JS8Call-improved, wsprd, Jason Milldrum NT7S's open-hf-2800 (OHF), Jan OK2ZAW's IonoTTY (the RTTY palette's decoders A and B), Rudy N2WQ's proposals behind extractor v2, VOACAP, WDSP, WIFILT and the others — with a link to each project and its licence. It is open to everyone.

![About](manual/about.png)

### The link to another web application

When the manager enables it (Settings → Spots out → Link), the page can exchange spots with another web application open in the same browser, for example a logger or a rotator page. A link in the header opens that application in its own window; it then receives every spot the page shows, the spot you pick in the DX cluster, and it can tune the waterfall. Only the origins listed in Settings are answered.

Such an application can also show the map in a frame of its own, as [WIFILT](https://github.com/ok1hra/wifilt) does with its IonoMap palette. The frame's map has this page's layers and filters: this browser's when both pages are on the same host, otherwise the ones the signed-in manager's page had last (without the watched calls). The age and the zoom can be set in the frame. The mouse over a station shows its frequency, mode and SNR, a click passes it to the application, and stations the application says it has logged are grey. A visitor from outside signs in with a call there too.

### Your station's PTT

While you transmit, the receiving antenna hears your own signal and its splatter, and the decoders would read calls in it. Your logger, sequencer or a script can tell IonoSpotter when the transmitter is on: it sends `{"tx":true}` to `http://<IonoSpotter's address>:8074/api/ptt` just before it keys, and `{"tx":false}` when it unkeys. Meanwhile every CW and RTTY decoder is held — it decodes nothing and forgets nothing — and resumes about 300 ms after, so the station answering you is read from its first characters. An over longer than 30 s, or a controller that never says `{"tx":false}`, gets the decoders back after 30 s. FT8, FT4, JS8, WSPR, JTTY, OHF and the waterfall carry on. With several PCs on one Red Pitaya, send it to the hub: it passes it to its helpers.

It needs no sign-in, but it is taken only from your local network (not through a proxy, and not from a page of another site) — README "The station's PTT" has the details. Once a PTT has come, Status → **Details** shows **station PTT**: transmitting now and how many decoders are held, the overs since the start and the last one's time.

<a id="the-ionospotter-server"></a>

## The IonoSpotter Panorama

An IonoSpotter Panorama shows the spots of many IonoSpotters as one stream. It is a separate program run by whoever offers it (docs/SERVER.md); up to version 0.20.2 it was called the IonoSpotter Server, and its files are still named `ionospotter-server`. This chapter is about joining one and about its page.

<a id="sending-your-spots-to-a-server-manager"></a>

### Sending your spots to a Panorama (manager)

The setup guide asks it as its own step (above). Or Settings → Spots out → **IonoSpotter Panorama**: tick **send the spots to an IonoSpotter Panorama**. **Panorama address** is preset to the project's own (`wss://ionospotter.remoteqth.com/up`); for another one put in the address its manager gives you (`wss://host/up`) — emptied, the preset comes back. The project's Panorama was at `remoteqth.com:8443` before: a station that has that address set takes the new one by itself, and while the new one does not answer it stays connected at the old one (the line under the tile says so). Optionally fill in a **Name there** — a word or two shown beside your call. Station → Call must be filled in: it is your station's name there. In **Where the spots go** the IonoSpotter Panorama column says which modes go; every mode by default.

Your spotter connects out to the Panorama — no port is opened at home and no public address is needed, it works behind any router or firewall that lets the web through. The line under the tile shows the connection: *connected to …*, how many spots were sent and taken, what waits, and this installation's key. The first connection binds your call to that key; another installation cannot send under your call. After a reinstall (a new key) ask the Panorama's manager to release the binding. Only released versions take part — a development build, one you compiled yourself included, is refused.

**share this waterfall through the Panorama** lets the Panorama's visitors watch and hear your waterfall: it passes them your page as a visitor from outside sees it (no Settings, no Log, of the machine readings only the CPU load and lost IQ), they need no sign-in here, and your address is never shown to them. How many may watch at once is Visitors → Access — the Panorama's visitors take the same seats as your page's, and it refuses one over that number itself; **Upload cap** (advanced) is the kbit/s it may send. **Measure the connection** (Visitors → Access, or the guide's Panorama step) fills both from your upload.

#### Being asked about the Panorama

Nothing is shared until you say so. A station that was never asked shows its signed-in manager a card in the corner of Status, once:

- **Share spots and RX** fills in Settings → Spots out → IonoSpotter Panorama and shows the list of what changes; *Save and restart* turns it on, *Back* leaves everything as it was.
- **Later** (and *Not now* in the setup guide): the page asks once more in 30 days, then never again.
- **No, don't ask again** is for good. You can still turn it on in Settings.

*What you get, and what exactly goes out* on the card lists both, and **The messages, as this station would send them** shows the messages themselves, with the last spots your station heard; Settings → Spots out has them too. The spots stay on the Panorama for a year unless its manager set another time, and your call stays as long in its list of stations, as offline, with the date it was last connected. Turning the sharing off stops it at once, but does not delete what was sent.

<a id="the-servers-page"></a>

### The Panorama's page

**Who is watching?** — the page asks for your callsign before it shows anything, as a station's own page does for a visitor from outside. Type it and press **Enter**; the browser remembers it for 30 days, and the stations' own pages opened in the Panorama do not ask again. Your call then stands in the header, and **change** beside it signs you out, or in with another call. The Panorama keeps a log of its visitors — the callsign, the address, the time, the pages opened and whose waterfall was watched — that only its manager sees. While you are here, the others see your callsign in the list of who is connected.

The first time you open it, a card then says what the Panorama is: a go-between that joins the IonoSpotters of many radio amateurs and receives nothing itself. **Take the tour** goes through the page part by part, **Show the spots** closes the card; it does not come again in that browser.

**The menu** at the left (at the bottom on a phone) is the Panorama's own and stays, whatever is open: **Home** — the spots of all stations —, **Compare**, and lower down **Tour**, **About** (whose work the decoders, receivers and maps are) and the web; on a phone these three are under **More**. A click on the logo shows the boards IonoSpotter runs on. When the page is filtered to one station (a click on its name beside the map), a group with its call appears under them: that station's own **Status**, **Statistics** and **Waterfall**, opened inside this page, and its [**Time signals**](#time-signals) (on a phone **Time**) while it receives them on long wave. **Home** brings you back to the spots, as you left them. They are there for a station that shares its waterfall through the Panorama; where one cannot be shown — the station is offline, does not share, or runs a version whose Statistics do not come through — the page says why. The address bar holds a link to what is open, and the browser's Back works.

The bar at the top gives the address of the Panorama's telnet port, how many stations are online, how many stations they spotted in 30 minutes, the clients on the Panorama's telnet port, the OPs — the windows of this page open now — and the Panorama's version.

**Who is connected now** — a click on **telnet** or **OPs** in that bar lists the callsigns on the page and on the telnet port, the last to come first, each with the time it came (UTC); your own is marked *you*. On a tablet or a phone slide the bar sideways to get to them. A callsign open in several windows is there once, so the list can be shorter than the number of OPs. It shows only who is here now: whoever closes the page leaves the list in a minute or two, whoever signs out at once. Who was here before, and from which address, only the manager sees. A telnet client that logged in with something that is no callsign is counted, not named.

**The map** is the whole world, or the world seen from one place: the two tabs standing at its right edge, **World map** and **Azimuthal**, change it. The azimuthal map — true distance and bearing from its centre — asks first for the **locator** of that centre, four characters at least (JN79); **centre JN79** under the tabs changes it. The locator stays in your browser and is sent nowhere. In a wide window the azimuthal map stands at the left and the tables beside it.

At the map's left stands the list of **QTHs**, the page's filter by station: a tick counts a QTH or leaves it out, a click on its name shows only its spots (again: everyone's), **all** brings all of them back. The number is what it heard in the time chosen. On a tablet or a phone the list is a row over the map that you move sideways. A green diamond with a call is a **spotter's QTH**; a dot is a **station spotted**, in its band's colour (a ring: heard, but not calling CQ). Point at either and the box in the corner says what it is and who heard it. Drag the map to move it; Ctrl with the wheel, a double click, two fingers or the **−** and **+** buttons zoom, **world** shows all of it again. The buttons over it switch its layers. In a contest a country shows as many dots as it has room for and a number, **DL 70**, for all of its stations; zoom in for more ([The map](#the-map)). There are no lines between the QTHs and the stations until one QTH is filtered: click its diamond and the page shows only its spots, each with its path; click it again for everyone's.

Over the map stand the age of the spots (5, 10, 15 or 30 minutes) and what is filtered now, a chip each — its × takes it off, **clear all** takes them all. The filter holds for the whole page: the map, both tables and the DX cluster. With one station picked, the tables and their filters offer only the bands and modes that station supplies.

**Modes by band and continent** has a row for each band somebody decodes: its spots, by mode, the continents the stations are on (the redder, the more and the stronger) and which QTHs decode the band now. The eyes at the bands, the modes and the continents work as on a station's own page: a click offers OFF, ONLY and ALL. In a mode's column 0 means it is decoded there and nothing was heard, an empty place that nobody decodes it there now.

**QTHs** lists the stations, those online first: the version of IonoSpotter each runs, what it heard in the time chosen, how many bands and modes it decodes now, its Status, Statistics and Waterfall when it shares them (Time signals too, when it receives them), and how long it has been online. Under them stand the stations that are **offline** now, each with the date and time (UTC) it was last connected and the version it ran then; one stays there until it connects again, for a year at most unless the Panorama's manager set another time. A mode that is left out stays in the bar in grey, and the number in brackets counts it too. The table filters nothing: a station is left out or shown alone in the list beside the map, or by its diamond, and stays in the table either way. A click on **8 bands · 5 modes** opens the station's table: each band's range, width and antenna input, the decoder of CW and RTTY there with its [extractor](#extractors) and the extractor's version under it (*extractor v2.1*: what decides which of the calls read are spotted), and the dial frequencies of the other modes. *paused* is a mode that is set but does not decode now (its schedule, a guard). A station on an older version does not send its extractor, one older still only its bands and modes.

**The DX cluster** works as on a station's own page, with one difference: a station heard by several spotters is one row. **Heard by** says how many QTHs heard it; a click on the number opens a palette of them — the time, frequency, SNR, speed — the loudest first. The distance and bearing are from the QTH that heard it first. The merged-decoding mark (the mast with A or B at the end of a digital message) is the first spotter's, as its other numbers; in the palette each station that heard it only on one antenna says *A alone* or *B alone*. The Heard by column's filter lists the stations. The speaker appears where a station that heard the spot shares its waterfall: a click lists those stations, the loudest first, and a click on one opens its waterfall in this page, tuned to the spot; **Home** brings you back.

### Comparing stations

**Compare** in the menu: tick two to eight stations, pick 24 h, 7 days or 30 days, a band and a mode if you like, and **compare**. Each station is counted only while it was decoding that band and mode — a station that was off, paused or elsewhere is not blamed for what it missed. You get a table (could hear, heard, heard alone, unique), a card for each pair (alone / both / alone and the SNR difference on what both heard), the share heard by band and by UTC hour, each station's uniques, and the world: a dot for each country, coloured by the station that heard most of its stations, and the continents. The address bar then holds a link to this very comparison.

**The SNR of the same spots, by direction** shows where each station hears better. The world is drawn as seen from one of the two (the buttons change which), cut into twelve directions and five distances. A cell has the colour of the station that had the same spots stronger, the darker the colour the more, and the median difference in dB; grey is a difference under 1 dB, a dashed outline alone fewer than three stations. Beside it is the same difference band by band — a click on a band draws the map from that band alone — and the places where each station is ahead most. With more than two stations compared, pick the pair above the map. Each station measures the SNR against its own noise, so the difference is of the whole place: antenna, noise and receiver together.

**Unique to …** lists, for each station compared, what it heard and none of the others did: a call on a band in a mode, though at least one of the others was decoding that band and mode then. A call in bold the others did not hear on any band. Those heard most often stand first — a call that one station heard only once may also be a misread one. A click on the number in the table's **unique** column goes to the list.

<a id="the-servers-manager"></a>

### The Panorama's manager

Whoever runs the Panorama manages it on `admin.html` — never through its public address, only through an SSH tunnel (`ssh -L 8090:127.0.0.1:8090 its-pc`, then `http://127.0.0.1:8090/admin.html`) and with the manager's password (the first one is set with the setup code from the Panorama's log, or `ionospotter-server --set-password`). Stations' own pages do not open at that address (they are other people's code beside your sign-in): look at them on the public one. There: the stations kept with their keys — **release key** after a station's reinstall, **block**, **unblock**, **drop** — the visitors, the log of requests by day, the Panorama's state, and the password. **Visitors** lists who signed in: since when, the call, how long they stayed, the address and whose waterfall they watched (10 seconds at least), those here now first; **sign-ins refused** under it opens what was typed instead of a callsign. **Requests** is every page and socket opened, with the call and the address. To let everybody in without a callsign, as up to 0.21.0, set `login = false` under `[visitors]` in `server.ini` and restart the Panorama. The Panorama updates itself as a spotter does (`[update]`, auto at 03:00 UTC, a signed release only); under its state **Check now** looks for a newer release, **Install now** puts it in at once and restarts the Panorama (the stations reconnect by themselves and send what they kept), **Back to …** puts the earlier version back. **Note** puts a text on the public page as an amber strip under its top bar — a planned outage, say: tick **show it to everyone on the public page**, type it (lines are kept, 1000 characters at most) and **save**; the page shows it within 10 s. A visitor closes it with ×; a changed text shows again.

An update changes the program, not the systemd unit and the apache vhost it printed when you installed it. To get what a newer version adds to them, as 0.21.0 did, print them again (`--install-service`, `--apache-config YOUR.HOST`) and compare them with yours.

**One on 0.20.0 or older needs one step before it updates.** Its updater starts the new version without the `--config` of its systemd unit; the program then finds no configuration and stays down. On its PC run `sudo systemctl edit ionospotter-server`, add these two lines and save:

```
[Service]
Environment=CONFIGURATION_DIRECTORY=/etc/ionospotter-server
```

Then `sudo systemctl restart ionospotter-server`, and update. If it is down already, `sudo systemctl start ionospotter-server` brings it up on the new version. From 0.20.1 on the program keeps its command line over an update and the lines are not needed.

### The telnet port

The Panorama's telnet port carries every spot of every station in one stream, each under its own call, in the usual cluster format. The project's is `ionospotter.remoteqth.com`, port `7300`; any Panorama's address stands in the page's header and under the DX cluster's heading; log in with your call (after ten wrong ones it hangs up); while you are connected, it stands in the page's list of who is connected. A station heard by three QTHs comes three times, as from the RBN; stations heard not calling CQ do not come. An update of the Panorama keeps the connection: a logger stays connected and only gets no spots for the seconds of the restart.

## Troubleshooting

| What you see | What it means | What to do |
| --- | --- | --- |
| The header says *helping a hub* and the page shows other bands than the ones you set | The Red Pitaya was busy and a hub on the LAN offered bands: this PC joined it as a helper (see *Several PCs on one Red Pitaya* under Settings) | Nothing, if that is what you want. Otherwise untick *help a hub by itself* (Settings → System → Other spotters) |
| No *Fast RX* in the menu and no flash in the DX cluster | The board does not run the bitstream with the fast receivers, they are switched off, or this address may not use them | The manager: Settings → Receiver → Stream and Fast receivers (see *Fast RX* under Waterfall) |
| Fast RX says *every fast receiver is taken* | All four are in use in other windows | It tries again by itself every few seconds; close a Fast RX window you no longer need |
| Fast RX says *http:// on a LAN address is not a secure context* | The page was opened as http:// on a LAN address and the spotter has no https port, so its sound runs on the page's own thread | The manager: Settings → System → Web port and console → HTTPS port (8443 unless set otherwise); or open the page as https:// or on localhost |
| The browser warns *Your connection is not private* on port 8443 | The https port's certificate is self-signed | *Advanced → Proceed*; the browser remembers it. Compare its SHA-256 with the one in Settings → Log, or give IonoSpotter a certificate of your own (Settings → System) |
| A bar *IonoSpotter now runs v…* at the top | A new version runs and the page waits for you to finish | **Reload**, or just carry on: it reloads by itself once you are done |
| A card *The receiver is offline* over the page | The Red Pitaya is busy (another program streams from it), silent, the stream was lost, or the program is still searching; the card says which and since when | Nothing: the program retries every minute and the card goes by itself. *show the page anyway* hides it meanwhile. A manager who takes the station down on purpose writes why in Settings → Station → The page → *When the receiver is offline*: the card shows it first, in amber |
| The map and the cluster are empty | A filter hides everything | **clear all** under the bands' legend; check the chips |
| No sound on the Waterfall | Browsers start sound only after a click | Click the speaker or a signal once |
| The bar says *too many listeners for this spotter's CPU* | The listeners' sound already takes all the CPU the spotter gives it (half a core a band, a quarter of the machine in all) | Try again later, or listen on another band |
| IQ lost above 0 in Statistics → Losses | IQ packets lost on the network | Check the cable to the board; the PC needs `net.core.rmem_max` of 8 MB or more (a warning at the top of Status says so); on a Windows PC set it inside WSL2 ([On Windows: WSL2](#on-windows-wsl2)) |
| *UDP port 123 needs a right this service does not have* | The NTP server is on, but the system lets only a program with that right open a port under 1024 | Settings → System → NTP server has the command that gives it, with a **copy** button ([The NTP server](#the-ntp-server)); everything else runs meanwhile |
| No time in the top bar though the LF band is on | The averaged time needs a station *locked* for three minutes and the station's locator | Time signals says what it waits for; Settings → Station → Locator |
| Time signals lists MSF though the station is in North America (or WWVB in Europe) | Both are on 60 kHz and the locator decides; without one it is MSF | Settings → Station → Locator |
| CPU temperature amber or red | The machine runs warm (70–85 °C) or hot | Settings → System: the thermal guard, turbo off, fewer bands or a lighter decoder |
| Save says *the bands take N slots … the bitstream on the TRX-duo has 8* (or another board) | IonoSpotter's bitstream on this board has fewer slots than the bands need (a band on both antennas takes two) | Turn bands off, or a band from *both* back to one antenna ([The board](#the-board)), or let them take turns ([Band rotation](#band-rotation)) |
| A warning under Settings → Receiver → Board: *IonoSpotter found a … there — Board says …* | Board names another board than the one IonoSpotter connected to | Board back to *auto*, unless the board was found wrong |
| A band shows *(FPGA hot)*, or the Red Pitaya's FPGA above 80 °C | The board itself runs hot | A fan on the board (see *Cooling the board* under Statistics → Red Pitaya), or fewer bands |
| A band's status says *rests (rotation)* | The band rotation has another set on now | Its tip says until when; Settings → Bands & modes → [Band rotation](#band-rotation) |
| A band's status says *paused* | The thermal guard, the CW v4 guard, its schedule or *Closed bands* parked it | Its tip says which; it comes back by itself |
| An *access* card instead of the page | The station limits its visitors and all seats are taken, or your address already holds one | It retries every 15 s; close the station's page in your other windows |
| *sign in as the manager first* | Settings, and the log in it, need the manager's password | **Manager** in the menu |

The page needs no internet connection; only the links out (GitHub, WSPR and PSK Reporter maps, the RBN, aprs.fi, SondeHub, ohfd.org, VOACAP Online) do.
