# The web page: how it is built

The station's web page is IonoSpotter's whole user interface. This file is
its inside: the rules every change keeps, where each part lives (files,
functions, element ids), what the browser keeps (localStorage), the
`status.json` fields the page reads, how the Status layout decides, and how
Settings is put together. What the page shows and how it is used is
[MANUAL.md](MANUAL.md); who may see and do what is
[WEB-SECURITY.md](WEB-SECURITY.md); the history behind Statistics is
[STATISTICS.md](STATISTICS.md); the link to another web application is
[LINK.md](LINK.md); the IonoSpotter Panorama's page is
[SERVER.md](SERVER.md). The waterfall and the decoder palettes are not
described here.

**How it looks — the design system, its tokens, the components and the
check every change of the look goes through — is [DESIGN.md](DESIGN.md):
read it before touching a stylesheet or the page's HTML** (the skill
`ionospotter-design` walks through it).

## Rules

- **Plain JS, SVG and CSS — no libraries, no build step, and it works
  offline.** One exception (2026-12-24, Dan's choice): ONNX Runtime Web
  in `web/cwformer/vendor/`, copied unchanged for the CW palette's
  CWformer (WATERFALL.md "CWformer") — its files a GResource of their own
  (`web/cwformer.gresource.xml`), in `ionospotter` alone. Every file of
  `web/` is built into the binary as a GResource
  (`web/web.gresource.xml`, meson's `ionospotter-web`): the map's data
  (`web/map/`, from IP-rotator), the fonts (IBM Plex Sans Condensed and
  Mono), the icons (`web/icons.svg`), the logo and the default banner (`docs/block-diagram.svg` as
  `banner-default.svg`). Nothing is fetched from the internet: no CDN, no
  GitHub, no web font. The look is Carbon's (DESIGN.md).
- **Links out go to the project's page,
  https://ok1hra.github.io/ionospotter** (its text too): the menu's
  "Web ↗", the logo's card, About, the sign-in, the offline and the access
  cards (Dan, 2026-12-06). **Never to
  https://ionospotter.remoteqth.com** — the project's Panorama (until it moved
  there, OK1HRA's own station: 0.11.4, signed and released, pointed the page at
  itself; 0.11.5 fixed it). **One exception: the menu's
  "Panorama"** (`#nav-pano`, Dan, 2026-12-29). The host
  is also the preset of the Panorama's uplink (`[server] url`,
  `SKIM_HD_SERVER_URL`): a server the station connects to.
- **A new control goes into the group whose question it answers**: the
  waterfall's bar is four named groups — View (the picture's own settings
  under the gear), Listen, Decode here, Antennas. **A new setting goes into one
  of the seven panes** (below), and its note's first sentence stands
  alone: `noteFold` shows only that sentence, the rest under "(i) more"
  (Dan, 2026-12-05: "očima uživatele, který o věci nic neví").
- **The server's page shares the station's files**:
  `web-server/server.gresource.xml` takes `tokens.css`, `app.css`,
  `icons.svg`, `theme.js`, `ladder.js`, `map.js`, `cont.js`,
  `dxc.js`, `hardreload.js`, the map's data, the fonts and the logo from
  `web/` — one copy of each. A change there reaches the server by itself;
  a change to what both headers show is made in both (`renderStatus` in
  app.js, `drawHead` in server-app.js). The server's page never calls
  `SkMap.compact` (the low window is the station's only) and draws no
  `SkMap`: its map is the whole world, `web-server/worldmap.js`
  ([SERVER.md](SERVER.md), "The page").
- **Every endpoint keeps WEB-SECURITY.md's rules.** HTML for the manager
  only stands in `index.html` between `<!--admin-->` and `<!--/admin-->`:
  `serve_static` (web.c) cuts those parts out for everyone else, so a
  viewer never gets Settings or its Log, not even hidden. A manager's endpoint
  is never gzipped (BREACH — "Compression" there).
- **About** (`#about`, for everyone) names the authors and the decoders;
  README's Credits names every licence. A new decoder or vendored file
  goes into both.
- Frequencies are written with a space after the MHz (`fmtKhz` in app.js).
  The charts share one plot frame and one crosshair (`charts.js`).
- A blank config value is the default: the form sends every field, the
  empty ones too, and `config.c` reads an empty value as not given
  (`given()`).

## Files

| file | what it holds |
|---|---|
| `web/index.html` | the page: header, Status, Statistics, Waterfall, Settings (seven panes and the Log), the dialogs (`#about`, `#brand-card`, `#save-sum`, `#mgr`, `#wizard`, `#inbox`, `#prop-pal` …) |
| `web/app.js` | everything not below: polling, the header, the ladder (`renderStatus`), the low window, Statistics, Settings, the guide, the coach marks |
| `web/ladder.js` | the bands' table's parts the server's page has too: the modes' order, the eyes and their menu, the filters' chips, the continents' heat map. It runs before `app.js`, in one scope with it |
| `web/aprs.js` | `SkAprs`: a message the igate passed on read for Statistics → Passed on, and its links to aprs.fi, SondeHub and ohfd.org ([IGATE.md](IGATE.md), gate `aprs-js`) |
| `web/tokens.css` | the design tokens: every colour, size, space, radius and shadow ([DESIGN.md](DESIGN.md)) |
| `web/app.css` | the look, on the tokens alone; shared with the server's page |
| `web/icons.svg` | the page's symbols (Carbon icons), used as `<use href="icons.svg#i-…">` |
| `web/theme.js` | `SkTheme`: the tokens for what is drawn (canvases, SVG charts), and the icons' HTML |
| `web/map.js` | `SkMap`: the azimuthal map, `SkMap.locate` (a call's DXCC from the map's labels), `SkMap.compact` |
| `web/dxc.js` | `Dxc`: the DX cluster, and the page's one filter (below) |
| `web/cont.js` | `Cont`: a call's continent — its DXCC by `SkMap.locate`, the continent from a list made from the labels' places (343 DXCC). A new DXCC in `map/map50.js` needs its line there, else its calls have none |
| `web/charts.js` | `Charts`: `area`, `line`, `lines`, `columns`, `mirror`, `heat`, `beacons` in plain SVG |
| `web/tour.js` | the "?" tour |
| `web/hardreload.js` | `skHardReload`, shared with the server's page and its manager page |
| `web/link.js`, `web/link.html` | the link ([LINK.md](LINK.md)) |
| `web/linkmap.js`, `web/linkmap.html` | the map in another application's frame ([LINK.md](LINK.md), "The map in a frame") |
| `web/dbsearch.js`, `web/voacap.js` | the spot search, the VOACAP layer and wheel |
| `web/timesig.js`, `web/time-dial.js` (its clock, tape and spread: drawing alone) | Time signals (`#tab-time`, `/api/time`): the clocks, how far apart they are, the codes; over them the averaged clock (`#time-clock`, the studio clock `#time-dial`), the minute as it is read (`#time-tape`), where each station puts the second (`#time-spread`) and the NTP server's state; its button `#nav-time` only while status.json's `timesig` is on ([TIMESIGNALS.md](TIMESIGNALS.md), [NTP.md](NTP.md)) |
| `web/ncdxf.js` | `Ncdxf`: the beacons' schedule; Statistics → NCDXF beacons (`#card-ncdxf`, `/api/ncdxf` with stats.json's own buckets, drawn by `renderStats`); the map's feed (`mapFeed`); only while status.json's `ncdxf` is on; its choices in localStorage `skncdxf` ([NCDXF.md](NCDXF.md)) |
| `web/ncdxf-palette.js` | `NcdxfPal`: the detector at work over the waterfall, `/api/ncdxf?scope=`; localStorage `skncdxfpal` ([NCDXF.md](NCDXF.md) "The palette") |
| `web/time-palette.js` | the waterfall's palette TIME (WATERFALL.md, TIMESIGNALS.md "The palette TIME") |
| `web/cw-palette.js`, `web/cw/`, `web/cwformer/` | the CW palette: DeepCW and CWformer, their workers, CWformer's files and ONNX Runtime Web (WATERFALL.md) |
| `src/headless/web.c` | the server: its own connections, seats, sign-in, the manager's gate, static files, gzip, `ops`, the hooks into the program |
| `src/headless_main.c` | the bodies: `web_status` + `status_public`, `web_stats` + `stats_public`, `spot_json` (/api/spots), `map_centre`, the POSTs |
| `src/headless/spotlog.c` | the spots behind `/api/spots`, saved as `spots.tsv` |
| `src/headless/config.c` | every key, its default, the form's fields (`skim_hd_config_apply_form`) |

## Serving the page

- **No cache, a hard reload.** `serve_static` sends every file of the page
  `Cache-Control: no-cache`, so a page that reloads itself for a new
  version gets that version's files (see "A new version" below).
- **gzip** (2026-12-06, Dan; `gzip_body`, `serve_gzip`): a static file is
  packed once and kept (index.html twice — the manager's and the
  others'); data answers as they go. stats.json packs to ~3 %, app.js to
  ~⅓. `X-Sk-Length` carries the unpacked length (Statistics' loading bar
  reads it). Not `.bin`, `.onnx`, PNG, JPEG or woff2 (packed already, or
  int8 weights that pack by 12 %); the CW palette's wasm is (14.8 →
  4.5 MB, level 1 above 4 MB, so packing it once holds the main loop
  0.18 s, not 0.6). No brotli: browsers ask for it over HTTPS only (Dan
  asked again 2026-12-24: it would save 2 of CWformer's 50 MB). A static
  file goes out without a copy (`soup_message_body_append_bytes` on the
  resource's bytes).
- **Big files by their hash**: CWformer's model, start state and wasm are
  fetched as `…?v=<sha256's first 16>` with `cache: 'force-cache'`, so the
  browser keeps them across `no-cache` and reloads until the pin moves;
  they stay out of `HARD_EXTRA` (WATERFALL.md "CWformer").
- **OPs** (`online_note` in web.c, status.json `ops`): the page's windows
  that asked for status.json in the last 15 s — one an `X-Sk-Seat` id and
  address, or one an address without an id; the table at most 8192. Every
  open page asks every second or two, a manager's and the LAN's too. The
  server counts its own the same way, 25 s (SERVER.md).
- **Settings saved**: `POST /api/config` → `skim_hd_config_apply_form`
  (the form onto the file's text) → `skim_hd_config_parse` (the parser
  the start uses; refused = nothing written) → `skim_hd_config_save` (a
  backup) → a restart (exit 75 under `SKIM_SUPERVISED=1`, else an exec in
  place). `POST /api/config/import` the same through
  `skim_hd_config_import` (this machine's `[web]` kept).

## A command to copy

A command the page gives for a terminal is a `<code>` with a
`<button data-copy>` right after it in `#settings` (CPU, NTP server): one
handler in app.js. The browser has a clipboard on https and localhost alone;
over `http://` in the LAN it goes by the selection, and the button says
*copied* only when the whole command was. A box drawn at every status answer
must not be written anew while its text is the same (`renderNtp`), or the
selection goes.

## The top bar

From the left: the logo and `#call` (either opens `#brand-card`, the
sign-in's look with `#brand-tip`'s words), the locator (in `#version`),
the arrow `#banner-open`, the feed's address (`[feed] address`,
status.json `feed_address`, for everyone), `#link-app`, `#visitor` (a
visitor's call), `#inbox-note`, the long-wave time (`#hdr-clock`, below),
the receiver (`#radio`: the dot and
`radioShort` — "receiving N bands", else the reason from `offline.why`),
then `#hdr-stats`: CPU % and °C | the MQTT values | telnet N | OPs N |
vX.Y.Z. The items stand apart with `HDR_SEP` (a line, `.hdr-sep`; Dan, 2026-12-22: "CPU 19% 64°C | telnet 2 | OPs 5 |
v0.18.1"); the server's strip the same, but its telnet N and OPs N open the
list of who is connected now (SERVER.md, "Visitors"; a station has its
visitors in Statistics).

- The version is `.hdr-ver` after OPs, the whole build (status.json
  `build`) in its tip (Dan, 2026-12-11; on the server's page it left the
  title's side). No IQ lost %, no CW engine in the header since 0.14.0
  (2026-12-08): Statistics, Details and About have them.
- **The CPU is the process and its helpers, as a share of the machine**
  (`cpuLoad`: `cpu_pct` + `cpu_helpers_pct` over `cpus`; the tip splits
  them; a worker's row in the Workers table uses the same). Why: Dan,
  2026-12-05 — "CPU 16 %, 87 °C" was the process alone, the helper
  decoders were another 8 cores.
- **The long-wave time** (Dan, 2026-12-31: "pokud je aktivni casova
  synchronizace pomoci LF, ma se cas+datum zobrazit v horni liste pred
  receiving x bands"; `lfClock` in app.js): `20:27:00 UTC Thu 31 Dec 2026`,
  for everyone, only while the averaged clock runs (status.json `lf_clock`,
  made at the answer, not with the status of the last second; TIMESIGNALS.md).
  Ticked in the browser by the quickest of the last ten answers, never by the
  browser's own clock; grey while no station is measured, gone with the
  averaged clock or after a minute with no answer. The Panorama's header has
  none: it is a station's, not the Panorama's. With it the strip may take two
  lines in the same 48 px (`hdrLines`), on a phone one line more. Scene
  `bar-clock`.
- A click anywhere on the bar but a link, button, input, select, label,
  the menu, the brand, `#call` or `#visitor` does what the arrow after the
  locator does (`#banner-open`: unfold or fold the page's picture; Dan,
  2026-12-04).
- In a low, wide window the bar folds away (below).

## The MQTT value

`[mqtt]` (`src/headless/mqtt.c`, `mqtt.h`; Settings → Station → MQTT
value): one or two values from an MQTT broker in the top bar, before
telnet (Dan, 2026-12-22: "přidej do ionospoteru MQTT klienta - v settings
se nastaví IP brokeru, topic a hodnota před (název) a za proměnnou,
typicky °C - hodnota se zobrazí v horní liště před telnet"; the second
the same day: "pridej dalsi topic (at jsou dva) hodnoty v liste oddel
svislitkem |").

- Keys: `enabled` (without it: on while a broker is named), `broker`
  (host, host:port or [v6]:port; 1883; a leading `mqtt://` dropped),
  `topic`, `prefix`, `suffix`, `topic2`, `prefix2`, `suffix2`
  (`SKIM_HD_MQTT_TOPICS` = 2; either topic alone is fine; prefix and
  suffix ≤ 24 characters, one line). A topic filter is checked by
  `skim_hd_mqtt_topic_bad` — inline in mqtt.h, because config.c goes into
  many gates that have no MQTT.
- **Our own MQTT 3.1.1 subscriber over GIO, no library**, on its own
  thread (`skim-mqtt`): CONNECT with a clean session, both filters in one
  SUBSCRIBE (a filter once), QoS 0 asked (a broker's QoS 1/2 still
  acknowledged), no will. A PUBLISH goes to the values whose filter
  matches (`skim_hd_mqtt_topic_match`: MQTT 3.1.1 4.7 — `+` one level,
  `#` the rest, `a/#` matches `a`, a `$` name matched by no filter that
  starts with a wildcard). One filter refused: the other stays on, that
  value says `refused`. PINGREQ after 30 s of quiet (keep-alive 60); a
  broker silent 90 s, refused or gone is tried again after 2, 4 … 60 s; 10
  s for CONNACK and SUBACK; a packet over 64 KiB is skipped. It never
  publishes.
- The value is the payload as text (`skim_hd_mqtt_value_text`): UTF-8
  (bad bytes replaced), control characters and runs of white space one
  space, bidi and zero-width characters dropped, ≤ 32 characters (a
  longer one cut with "…"); an empty payload = no value.
- **No user name or password, on purpose**: the config's text goes into
  analysis.db and the datalog.
- status.json `mqtt` (`skim_hd_mqtt_json`): `{up, values: [{prefix,
  suffix, value, age_s}]}` for everyone — added after `status_public`'s
  address rule, as `feed_address`, because the manager chose to show it;
  the manager also gets `broker`, `state`, `error`, `since`, `msgs` and
  each value's `topic`, `from`, `msgs`, `refused`.
- The header (`mqttHeader` in app.js, `.hdr-mqtt`): the label in the
  strip's capitals, the value and unit as written, dimmed while not `up`,
  left out until one came. `renderMqtt` fills the tile's state.
- `[mqtt]` is in `SKIM_HD_CLUSTER_KEEP`: a worker keeps its own.
- Gates: `mqtt` (packets, filters, payloads; a stand-in broker: refusals,
  QoS 1, a too-big packet, keep-alive, silence, DISCONNECT), `config`,
  `headless-mock` (a Python stand-in broker).

## Status

### One filter for the page

The DX cluster's filter state `F` (dxc.js, localStorage `skdxc`) is the
page's: modes, bands, continents and the age. The ladder's legend eyes and
the age buttons over the map set the cluster's Mode and UTC filters
(`Dxc.setMode`, `setAge`), the ladder's band eye is its band filter
(`setBand`), the eyes over the heat map its continents (`setCont`, also in
the Country column's menu; a call of no known continent stays). The map,
the ladder's counts and the heat map pass the cluster's other filters too
(`Dxc.passes`). A change fires `sk-filter`; everything redraws from it.

- An eye's click opens `openEyeMenu` (2026-11-28, Dan): OFF (ON while it
  is out), ONLY (`Dxc.setOnly`), ALL (`Dxc.setAll`).
- On the server's page the stations are a filter too: `setSrc`, `srcOn`,
  `srcOnly()` (the one left, or ''), the ticks beside the map
  (`data-sq`). `srvShown(skip)` = the entries that pass, `perStation()` = the
  same by the station that heard them.
- **clear** means every mode on (`ALL_MODES`) — `DEF.modes` is only a
  page's first look. The ladder's "clear all" clears every filter of the
  page; the cluster's "clear column filters" only its own columns.
- The filters on now are chips (`Dxc.chips(modes, eachMode)`, `.lad-chips`)
  with their own ×. Since v0.11.2 a mode left out says so under itself in
  the legend — "hidden ×" in its own column (`.lg-col`, `.lg-tag`; Dan
  chose it of three drawn designs, 2026-12-05) — and the chips beside are
  the other filters ("also:"), a mode only where the legend has none for
  it, a peer's (`chips(modes, true)`).
- The modes stand CW RTTY JTTY JS8 OHF WSPR FT8 FT4 in the ladder, the
  legend and the filter (`LADDER_MODES`).
- `skdxc`'s versions, each applied once to a stored state (`F.v`, now 8):
  v2 the SNR floor −30 dB (FT8); v4 the not-calling-CQ spots hidden by
  default; v5 the first look — CW, RTTY, JTTY, JS8 on, the columns From,
  WPM, Band off; v6 one phasing column; v7 all three phasing columns on
  (Dan, 2026-12-05: "defaultně zapni všechny fázovací sloupce"); v8 OHF on
  (2026-12-11). A new default for kept states is a new version.

**Watch calls** (2026-12-02, Dan; dxc.js `W`, localStorage `skwatch`
{calls, only, sound}): a call typed there also matches with a /part;
its spots are gold in the cluster and on the map (`watch`, map.js
`WATCH`); a spot of one not met before beeps (WebAudio, 🔔/🔕) and fires
`sk-watch` (detail: the new ones); "only these" is one more filter (the
counts and the heat map too; clear puts it off).

### The map

`map.js` draws the last 30 min of `/api/spots`, a call once at its newest
spot; its centre is `/api/spots` `centre` (`map_centre`; how exact for
whom: WEB-SECURITY.md). The wheel zooms only inside the circle — outside it
the page scrolls. Its layers are kept in localStorage `skmap` (v4: the
calls on once for a kept map, 2026-12-06).

#### A crowd on the map

Dan, 2027-01-01: with four stations on the Panorama in a contest even five
minutes showed "mnoho evropských stanic, které se nevejdou do Evropy", on
both of its maps. Measured that day with one station and no contest: 69 of
71 stations of the last 5 min in Europe, 28 of them German; 75 dots of one
country, 8 px apart, made a circle of 2900 km on a 960-px azimuthal map. A
shorter time is no way out: a QTH spots the same call again only after 10
min, so stations still calling would go.

`SkMap.crowd` (map.js) lays the dots of every map — the station's, the
frame's (linkmap) and both of the Panorama's (worldmap.js calls it):

- **A country gets as many dots as it has room for**: a disc of its own area
  about its place (the labels' areas in `map50.js`); a small one with nobody
  heard near it more, up to 6 dots' spacing — an island in the sea. A station
  at its own locator (FT8 …) stays about its square.
- Where all of them fit, they stand as far apart as ever (8 px; the world:
  by its scale). Where not, closer and smaller, down to 0.72 of the scale's
  spacing and never under 2.6 px; what does not fit then has no dot.
- **Who gets one**: the marked and the watched calls always, then every
  country's strongest, then every one's second … — a crowd never takes the
  only station of the small country beside it.
- **The number** (`placeCounts`, "DL 70" = all of Germany's stations that
  pass the filters, not those left out): at most ten, the most left out
  first, none for under 3 % of all left out. The rest say it in the tip of
  their dots. Under the map "246 of 567 stations".
- **A number stays at its country**: on its side of the crowd, at most 26° of
  the map away (56 px on a small map, 130 on any), never nearer to the
  stations of another part of the world than to its own country; with no such
  place it is left to the tip. With a fixed 130 px "PA 66" stood over North
  America on the 540-px Status map (OK1HRA, 30 min, every mode, 1562
  stations).
- The calls of countries that fit whole are placed before a crowd's, and on a
  crowded map no leader is longer than 96 px (a crowded country's 58): the
  DX keep their calls, Europe's no longer stand about the Arctic. The marked
  and the watched go before the numbers.
- Only the drawing: the tables, the counts, the cluster, the heat map and
  the frame's `shown` have every station. Zooming in gives them back.

Gate `map-crowd`; the scenes `*-crowd*` with an invented contest (a page
opened with `?crowd`, tools/design/fakeserver.mjs).

### The DX cluster

- **Columns** (`COLS`): UTC, kHz, the speaker, DX, km (with the bearing's
  arrow), From, SNR, Φ dB, A|B %, A↔B, WPM, Band, Mode, Country — wifilt's
  DX cluster's in its alignment; SNR was "dB"; Mode after Band since
  2026-11-27 (Dan). The Mode cell is in its mode's colour, CW's not
  (`.mc-<mode>`); ·DE marks a spot not calling CQ. On the IonoSpotter
  Server's page From is **Heard by**, how many stations heard it (SERVER.md,
  "The page").
- **The phasing columns** are there only while a phased band's spot or a
  digital message is listed; a digital spot's message (`msg`) spans them
  on its row (`msgRow`). A↔B's icon is what combined this spot's station,
  Auto resolved (`how`: mrc, mvdr, a, b, fixed — v0.11.2, Dan: "muze byt v
  sloupci A↔B namisto auto skutecne pouzita metoda?"); a spot without it
  takes the band's mode now (status.json `bands[].phase.mode`), none where
  that is Auto. What the numbers mean: PHASING.md "What a spot says".
- The pipeline hands a spot's phasing to the feed's tap only
  (`skim_rbn_feed_spot_phased`): the telnet line is unchanged.
  `SkimStation.phase_how` → `SkimRbnPhase.how` → the spot.
- A digital spot's message: `spot_msg` around the feed call (FT8/FT4,
  JS8, JTTY, WSPR, OHF); a JS8 frame's without its "CALL: "
  (`skim_js8_body`), the call standing in its own column.
- `sk-spot` (the row marked or its speaker) is what the link sends.

**`/api/spots`** (`spot_json`): `t`, `call`, `mode`, `khz` (to 10 Hz: a
click lands on an RTTY mark itself), `snr`, `speed`, `band`, `src` ("" =
this station); `nocq`, `de`, `msg`, `alone` ("a", "b", "ab") when they
apply; a phased band's spot `held`, `meas`, `how` and `phase`, `phase_a`,
`ab_db`, `ab_deg`, `share_a`, `ab_meter`, `phase_meter` (null where none);
the top level `centre`.

**`spots.tsv`** (`<state>/ionospotter/spots.tsv`, spotlog.c: 2 h, at most
20 000 spots, saved once a minute, at exit and before an exec, read back at
the start, so a restart does not empty the page): a spot a
line, oldest first — t, Hz, call, mode, SNR, speed, source; an 8th field
on a phased band's spot `G/G_A/B−A/phase/share_a/ab_meter/held` (held 2 =
measured), `/phase_meter[/how]` after it; a 9th `nocq`, `de` or `-`, with
`,a` `,b` `,ab` for the antenna that alone decoded it; a 10th the message.
A field is added at the end, so an older build skips only what it does
not know.

### The bands, Details, the tabs

- `#ladder` (10 m on top); its heat map's cells by `drawLadderHeat`, on a
  canvas that reaches past the edge continents under the columns beside them
  (`HEAT_REACH`; the other cells lie over it). The
  status column says what a worker or a guard does with the band.
- A newly opened page starts on Status; a reload stays on its tab
  (sessionStorage `ionospotter-tab`). Scrolled, `#to-top` on the line
  between the map and the bands (one column: at the right) takes the page
  back up.

### The page for a newcomer

2026-12-05, Dan: "očima uživatele, který o věci nic neví".

- `#whatis`: a visitor's one sentence (who runs it, how many bands, which
  modes — `renderWhatIs`), never for a manager; its × hides it for good
  (localStorage `skwhat`).
- The coach marks (`COACH`, `coachSync`): three tips at the things
  themselves once the page is calm — the eye, the speaker, the 5-min age
  button. localStorage `skhints` = the keys read, comma-separated ("1",
  from the dialog before, = eye + speaker). A tip outside what the screen
  shows (a phone, pinch-zoomed) scrolls itself into view
  (`coachReveal`, the visual viewport).
- The waterfall's first look gets one line on what the mouse does
  (`#wf-hint`, localStorage `skwfhint`).
- The manager of a station never asked gets the question about the
  IonoSpotter Panorama in Status's corner (`#pano-ask`; SERVER.md "Asking");
  the coach marks wait until it is answered.

### A low, wide window

2026-12-22, Dan: "v extrémně nízkém a širokém okně (horní polovina full
HD) … menu nad mapou pod mapu nebo do rozbalovacího menu v rohu mapy …
zbytek vpravo na dva sloupce"; then the same day "pravý posuvník … každý se
roluje zvlášť … vyhodit sloupec active decoders", "horní lišta zasouvací …
jen v tomto úzkém setupu", "odkaz, který ji otevře znovu v novém okně bez
menu", "má smysl umožnit posouvat i levé vertikální rozhraní", "v
prostředním sloupci se lámou při zúžení módy … jako v mapě". `stLayout` in
app.js, `SkMap.compact` in map.js; what it looks like: MANUAL.md "A low,
wide window".

- **When**: the window is at least 1312 px wide (`--bp-xlg`), the normal map (its title
  and bar over a canvas 32 px narrower than its column, `stKept` or 700)
  does not fit under the whole top bar and the lines over the map
  (`#whatis`, the warnings), and the room under the folded bar holds a
  map of `ST_LOW_MAP` (260) + the bands' column (`ST_LOW_LADDER` 600, or
  the ladder's measured min-content without the active decoders + 28) +
  the DX cluster's `ST_LOW_DXC` (828: hra3's first look with phasing is
  800). **Decided by the window and the normal map's width** — its size,
  the whole top bar, the lines over the map, the ladder's narrowest
  (ResizeObserver on those), `stKept` — never by the layout it makes or a
  width dragged in it, so it cannot flap (`stLow.fit` is the window's
  decision, `stLow.map` the map drawn).
- **Low by the line** (`stLow.line`; 2026-12-28, Dan: "při návratu rozměru se
  nepřepne zpět na dva sloupce"): in a window whose default map fits
  (1920 × 962), the normal map dragged over `stLow.wide`, the widest column
  that fits, makes the page low. There `#st-split` goes on setting
  `ionospotter-mapw` (the map drawn = it less 21 px), and `ST_LOW_BACK` (16
  px) under the switch — or under the widest map the three columns can hold,
  if that is less — the two columns are back; a double click brings them
  back at the default. Until then the line set `ionospotter-lowmapw` there
  and nothing led back, not even a reload. The same in a window low by its
  size while the line made it so in it (`stKeptHere`, off at a resize).
- **The layout** (`.st-top.low`, its height `--st-room`): the page does
  not scroll; the bands' and the DX cluster's columns scroll each on their
  own (`overscroll-behavior: contain`); Details and the footer at the end
  of the bands' column (`stDetails`; the footer only while Status shows);
  the ladder without the active decoders (`.no-act` — also while the
  ladder is measured, so the width measured is the width drawn); the
  to-top arrow on their line once either is scrolled, both back up. The
  map's corners (`.map-tl` the age `#map-age`, `.map-menu` the layers with
  the VOACAP bar inside — closed it names HEAT / VOACAP, `.mc-n` the
  count, the hover readout at the bottom); the DX cluster and the search
  in `#st-dx`.
- **The lines**: `#st-split2` (between the bands and the DX cluster) sets
  the bands' column — localStorage `ionospotter-ladw`, the ladder's
  narrowest ≤ it ≤ what leaves the DX cluster `ST_LOW_DXC_MIN` (360);
  `#st-split` (left of the bands) sets the map — `stLowMap`: 260 ≤ it ≤
  the room's height and the width less the ladder's narrowest and 360, the
  DX cluster giving way first (`stLadCol`); localStorage
  `ionospotter-lowmapw` (but low by the line, above). Both apart from
  `ionospotter-mapw` (the normal page's map), which decides low or not: a
  low window's width must not move that decision. A double click puts a line back. The heat canvas in
  a scrolled column adds its scrollTop.
- **The folded bar** (`body.hdr-fold`, on Status in a low window only):
  the header fixed and translated up to an 8-px strip (`ST_LOW_STRIP`),
  unfolded over the page by `:hover`, `:has(:focus-visible)` (not a
  click's focus), the Unsaved bar or the tour, folding 0.4 s after.
- **Its own window**: the footer's `#own-win` (`openOwnWindow`) opens the
  page as a popup named `ionospotter-page` — the first time the top half
  of the screen, then that window's own last place and size (localStorage
  `skownwin`, written by the popup; the link hidden inside it).
- **The ladder's modes** in a low window are one button, `.lad-mm`
  (swatches in the bars' order, a left-out mode grey, "N hidden";
  `.lad-legend` hidden — both under `.no-act` too, so the measured width is
  the same); its menu `.ladmm` lives in the body (the ladder redraws every
  poll), a mode a line — the eye ON/OFF, only, ALL (`ladMmOpen`,
  `ladMmFill`: refilled only when it changes, the focus kept); closed by a
  click beside it, Esc, the bands' column scrolled, a resize, the low
  window's end, leaving Status.

### A phone

The page is never wider than the screen: under 672 px the pages' rail
(`#nav`) is a bar along the bottom edge — Status, Statistics, Waterfall,
Time signals (while a band decodes them), Settings, and More (`#nav-more`), which opens the rest as a sheet — the
header's readings scroll in a row of their own, the waterfall's groups each
in its row, wide tables in their boxes. Every page is checked at 390 px by
`tools/design/check.mjs` (DESIGN.md).

## The page's picture and the offline card

- **The picture** (2026-11-30, Dan; `#banner`, at most 2/3 of the window):
  unfolded over the top of the page and behind the sign-in, the manager's
  upload (`POST /api/banner`, `<state>/banner.img`, at once — not part of
  Save; the format rules in WEB-SECURITY.md) or else the block diagram
  built in. Unfolded it is never cropped (since 2026-12-02): as tall as its
  aspect allows, the sides a blurred copy, the fold a round ⌃ in the
  middle of its lower edge. Its words are `[page] banner_text` (≤ 600
  characters, lines kept as `\n`, no other control character): the first
  line a title, the rest smaller (`bannerWords`, 2026-12-04). Folded is
  kept in localStorage `skbanner`. Unfolded on a first look or by the
  arrow, it rolls itself up after 5 s, slowly, not while hovered, and that
  fold is not remembered (`bannerAuto`, 2026-12-04, Dan). `GET
  /api/banner` and `/banner.img` are public (the sign-in shows them).
- **The offline card's words** (0.14.0, Dan): `[page] offline_text`
  (Settings → Station → The page; the same rules as banner_text),
  status.json `offline_text` for everyone. The page keeps the last one in
  localStorage `skofftxt` (`offlineNote`), so the card still has the words
  when the whole spotter is down. The card itself: `offlineShow` (a
  start's first 20 s of search show nothing; it never covers Settings).

## A new version reloads the page

2026-12-07, Dan: "uživatelé až na výjimku ve stránce nic needitují".

- status.json `build` = the version and the commit. The page keeps the
  first it saw (`newVersion` in app.js); on another one it reloads itself
  — unless `newVersionBusy`: Settings unsaved, a dialog open, the tour,
  the restart overlay, the sound playing, a text field focused. Then the
  bar `#newver` offers Reload, and the page takes it once that is over
  (unsaved Settings only by the button: the changes would be lost).
- **The reload is Ctrl-F5's** (2026-12-11, Dan: a plain one kept the old
  files): `skHardReload` (hardreload.js) fetches every file of the page
  with `cache: 'reload'` — the resource timing's, the tags', and those the
  page fetches only later: app.js `HARD_EXTRA` (workers, worklets,
  weights, rx.html …) — then reloads. **A new worker, worklet or weights
  file goes into `HARD_EXTRA`.** Data is never fetched there.
- The server's page does the same on a new `/api/stations` version and
  its manager page once an update answers with the new version
  (SERVER.md "The page", "The manager").

## Settings

One form in seven panes by the manager's questions (2026-12-05, Dan): pane
ids `station`, `receiver`, `bands`, `decoders`, `spots`, `visitors`,
`system` (`.set-pane[data-pane]`; the tiles of each: MANUAL.md "The seven
tabs"). Save takes every pane. A pane name of before maps over
(`PANE_WAS`: radio, rp → receiver; decoding, digital → decoders; feed,
filters → spots; network → visitors); the pane open is kept in
sessionStorage `ionospotter-settab` (`showPane`); a pane with nothing but
advanced settings hides.

- **The Log** (`data-pane="log"`, `logRefresh`; 2027-01-02, Dan; a page of its
  own in the menu before): the last in the list, a space apart, because nothing
  is set there. So no Save under it (`#set-actions` hides), no field of it in
  Find a setting but the Log itself, and the bar over unsaved changes leads from
  it to the part with the change (`paneSettings`). Read every poll while it is
  open.

- **Find a setting** (`SetFind` in app.js, `#set-find`; Dan, 2026-12-29):
  pieces of a name in any order, without accents or case; the name counts
  first, then the ini's key, the tile and the tab, the choices of a list, the
  note. Enter or a click opens the pane, shows the advanced settings when it is
  one, opens its fold, and lights the field up. It reads the form as it stands,
  so a new setting is found by itself. "/" goes to it.
- **Dots**: a pane edited carries a dot, a pane with a wrong field a red
  one.
- **Notes**: `noteFold` shows a note's first sentence, the rest under
  "(i) more" (the i drawn by the stylesheet); `data-nofold` keeps a note
  whole. Write a note so its first sentence says what the setting does.
- **Save lists what changed first**: "tab › tile › label: before → now"
  (`saveSnap` at `fillSettings`, `saveChanges`, `<dialog id="save-sum">`);
  keys the page derives itself (`SAVE_DERIVED`) are not listed.
- **Advanced settings** (v0.9.1, 2026-11-27, Dan's picks of a novice
  review): class `adv` marks an expert setting, hidden until "advanced
  settings" (`advApply`, localStorage `skadv`); a hidden setting keeps its
  value.
- **Each tile its switch** (2026-12-04, Dan: "není zřejmé, jak se
  zapíná"): an `input[data-tile]` in the tile's legend; a tile off is
  dimmed (`tileSwitches`, `.tile-off`) and keeps its values. Without the
  key a switch reads as the file of before did — on while its value says
  so — in config.c and in the page's `DERIVED` (`fillSettings`), which must
  agree: `[archive] enabled` (on while `dir` is set; on without a dir =
  `~/ionospotter-spots`), `[filter] call_enabled` (the DX filter or my
  call's busts), `bad_enabled`, `good_enabled` (on), `[hub] enabled`
  (port ≠ 0), `[peers] enabled` (hosts), `[status] console` (console_s ≠
  0; the tile is "Web port and console"), `[mqtt] enabled` (a broker),
  `[inbox] enabled`, `[db] enabled`, `[db] analysis` (on), `[record]
  enabled` (bands); `[access] enabled` (on; off = no seats). Gate
  `config`. A tile the form as it stands cannot use is `.tile-na`: its switch
  and fields disabled, the values kept and saved as they are, a `.tile-live`
  line saying why — Fast receivers, while Stream is not `skrs-fast`
  (`fastShow`; 2027-01-01, Dan).
- **A new spotter** (no `[feed] call`): the setup guide opens by itself
  once a visit (`wzAuto` in `fillSettings`), and a manager's newly opened
  page goes straight to Settings once a browser tab (sessionStorage
  `ionospotter-newsetup`; 2026-12-02). The offline card never covers
  Settings.
- **`inlineWarn`** puts a warning beside the field that causes it
  (`warnAt`): an upload or the RBN without call or locator, a schedule
  that follows the sun without a locator, SKRS while the board runs
  Pavel's bitstream, CPU settings the files do not let us write, the
  shared IQ with no input ticked.
- **Engines**: CW v2 is an advanced choice; DeepCW v1 left every engine
  list (2026-12-02, Dan — never tested); the backend and `cw:deepcw` in a
  config still work.
- **The RTTY palette's** ⚙ keeps its settings per browser over the
  `[rtty_palette]` defaults; Settings keeps only `open_on_spot`.
- **Find Red Pitayas** (Receiver, and the guide's receiver step) is `GET
  /api/radios` (managers; a broadcast, 1 s on the main loop).

### Bands & modes

- **The segments** (`SEG_BANDS`, `segments(rate)`): the Rate's segments as
  CW Skimmer lists them — 91/96 of the rate each (45.5, 91, 182 kHz), the
  first from the band's low edge, the next right above it (`80m-2`); the
  384 kHz column (364 kHz a segment) and 60 m from 5330 kHz (Dan,
  2026-12-04: it holds WRC-15's 5351.5–5366.5 kHz, its FT8 and WSPR dials
  and the US channels) are not CW Skimmer's. Plus bands of the user's own;
  an off segment with nothing set is no `[bands]` line. At most
  `MAX_BANDS` (8) receivers an IP, 4 at 384 kHz (`maxOn`); 32 lines
  listed.
- **IP B by itself** (`b8Room`, 2026-11-27): a band ticked on with IP A
  full goes on IP B when the board has one (the agent or `b_host`) and
  nothing else holds it.
- **One antenna column** (2026-12-05, Dan): IN1 / IN2 / both — combined
  Φ; for both, the IP column picks one way (A · 2 receivers, B · 2
  receivers, A + B · 1 on each), so the two ways of phasing cannot be
  mixed (`antPicked`); P1 keeps the IP column, SKRS has none; the file's
  `ip=`/`in=` are as before. `[phase] mode` stands under the table while
  a band is on both. The time signals' row says *both — the better*
  (`timeOnly`): nothing is combined there, so no Φ in the board's diagram and
  no `[phase] mode` for it (TIMESIGNALS.md, "Both antennas").
- The band × mode matrix (`drawMatrix`): each column has its own switch —
  all bands on / off, half-checked when mixed (2026-12-02, Dan); the
  engine's name under a CW or RTTY tick opens that band's engine.
- **From CW Skimmer**: `GET /api/skimsrv` (skimsrv.c: SkimSrv.ini under
  wine on this PC, the band keys of `[Skimmer]` only — never `[User]`),
  else a file chosen in the browser; it takes the rate and the ticked
  segments.
- **Band rotation** (`#rot-card`, `drawRot`, `rotation.js`; docs/ROTATION.md):
  a column a set, a row a band that is on. A band carries its sets' ids with
  its modes (`b.rot`), so a renamed band keeps them. While its switch is on,
  receivers are counted set by set (`rotMost`) and a band ticked over them is
  not refused; what the config would refuse stands under the table
  (`rotWrong`) and stops Save. The board's diagram draws one set: the one on
  now.

### The tour

`tour.js` (2026-11-24, Dan): the "?" in the menu on Status, Statistics,
Waterfall and, for the manager, Settings. `STEPS` a tab, a step's `sel`
the part ringed; a step with `pane` opens that Settings pane (and the one
open comes back at the end); a part the page does not show now is skipped.
The Panorama's page gives its own steps (`window.SK_TOUR`,
`web-server/tour-steps.js`). The tour changes and clicks nothing; while it runs the page takes no
clicks (`body.touring`).

## Checking the page and its screenshots

**The look**: `node tools/design/check.mjs` renders every screen of the page
and of the server's from `web/` (no build needed), photographs it on a
desktop, a tablet and a phone and measures it (DESIGN.md, "The workflow").
The rest of this section is the manual's pictures.

They are taken in headless Chromium (`tools/design/cdp.mjs`), 1440 wide, and
come from three places (all retaken 2026-12-26 in the new design):

- **Status, Statistics, the search, the waterfall and Fast RX: the live
  station**, through a small proxy that lets only GET and the sockets by,
  cuts the locator to 4 characters and takes the inbox out of status.json.
  `server.mjs --station <the proxy>` serves `web/` over it. A band with a
  contest makes the best waterfall; Fast RX takes one of the four receivers.
- **Settings, the guide and the shared IQ: a simulated board**
  (`ionospotter-rp-host serve --sim-skrf`, `--sim-board trx-duo` for the
  other one) with an IonoSpotter on it, as in `tests/rp-skrs.sh`, all of it
  in a network of its own (`unshare -rnm`: addresses 192.168.1.x on `lo`, a
  tmpfs as the state directory) — it cannot reach a real board, and no
  picture shows a path or an address of this PC. The password is made for
  the run and nothing is saved.
- **RTTY when the bands have none: a recording** (`g40m-rtty`, the JARTS
  contest of the golden gate) played as a Red Pitaya; the caption says so.

Before a picture goes in, look at it: a locator of 4 characters at most, no
visitor's call or address, never Settings → Log.

The presentation page's pictures (`docs/site/`, `docs/index.html`) come from
the same places: Status, the phasing history and panel, the CW palette and
the board's monitor from the live station, the board's slots from the
simulated board, the RTTY palette from the JARTS recording and the first
picture, 20 m in a contest, from an hour of CQ WW CW 2026 played as a Red
Pitaya (`[record]`'s 96-kHz IQ). A picture's `width` and `height` in
index.html are its own; its caption and `alt` name the band, the call and the
time it shows, so they change with it. On the page a picture is about 600 px
wide: a window of 1440 at 10/9 device pixels keeps the palettes readable and
apart.

## What the browser keeps

localStorage (this browser, for good):

| key | what |
|---|---|
| `skdxc` | the page's filter and the DX cluster's columns (`F`, versioned `v`); on the server's page `skdxc-server` (`<html data-dxc>`), so a station's page in its frame keeps its own |
| `skwatch` | watch calls {calls, only, sound} |
| `skmap` | the map's layers (versioned) |
| `skworld` | the layers of the server's map |
| `skvoa` | VOACAP's path and station size |
| `skbanner` | the picture folded |
| `skofftxt` | the offline card's last words |
| `skwhat` | the what-is line closed |
| `skhints` | the coach marks read |
| `skadv` | advanced settings shown |
| `skdisk` | Statistics' Disk view (`disk` / data alone) |
| `skinbox` | the newest inbox message shown |
| `skownwin` | the own window's place and size |
| `ionospotter-mapw`, `ionospotter-ladw`, `ionospotter-lowmapw` | the lines dragged (the normal map; the low window's bands and map) |
| `ionospotter-spots-y`, `ionospotter-spots-smooth`, `ionospotter-stats-night` | Statistics' log scale, smoothing, grayline |
| `ionospotter-open` | Statistics' folded tables opened |
| `sknote` | the server's page: the note closed |
| `skphello` | the server's page: the first look's card closed |
| `skpmap` | the server's page: which map, and the azimuthal one's centre {az, loc} |
| `skmap-server` | … its layers (`<html data-map>`) |

sessionStorage (this browser tab): `ionospotter-tab` (the tab),
`ionospotter-settab` (the Settings pane), `ionospotter-newsetup` (a new
spotter sent to Settings once), `skseat` (the seat's id), `skdbs`,
`skdbsv` (the search).

## Gates

`headless-mock` (the whole program on the mock source: the page, its
JSON, the cuts for a viewer, a restart from the page), `config` (every
key, the tile switches, the form), `mqtt`, `link-js`, `server-page` (the
server's header), `design-lint` (colours, sizes, symbols: DESIGN.md), `spotlog`, `visitors` and the security gates of
WEB-SECURITY.md.
