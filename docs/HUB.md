# One station, several PCs: hub, workers and peers

One ionospotter can be the station's single point of contact — one
telnet feed, one RBN port, one call — while the decoding runs on several
PCs, and while other skimmers' spots join in.

```
 Red Pitaya ──UDP ~40 Mb/s──► HUB ─── telnet :7300 / RBN :7550  (one point)
                               │ decodes its own bands
                               │ TCP :7380 ── IQ, int24 ──► WORKER "pc2"
                               │           ◄─ SPOT / STAT ─┘
                               └─ telnet client ◄── PEER (another skimmer,
                                                    CW Skimmer Server…)
```

## Why a hub has to pass the IQ on

A Red Pitaya streams each IP to **one** client at a time — Pavel Demin's
`sdr_receiver_hpsdr` (HPSDR Protocol 1) and IonoSpotter's agent alike; a
second client gets "busy" (`docs/HPSDR-P1.md`). The STEMlab 122.88-16 has
two IPs, the 125-MHz boards one (`docs/BOARDS.md`). So two PCs cannot each
take their own bands from one IP. The PC that has the radio — the hub —
receives all of its receivers and passes the IQ of the bands it does not
decode itself to the worker that does.

`[share]` (`docs/SHARE.md`) is the other way: the PC with the radio serves
its IQ as a Red Pitaya, and another program — another IonoSpotter too —
takes it as from the board and runs on its own: its own config, feed and
call, no part of this station. A worker is part of it, and does not share
(`[share]` is the hub's machine).

## Setting it up

On the hub (the PC with the radio), name the worker after a band:

```ini
[bands]
40m=7045500 cw,rtty            ; decoded here
20m=14045500 cw,rtty @pc2      ; received here, decoded by the worker pc2
[hub]
name=central
port=7380                      ; 0 = no hub server
#allow=10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,127.0.0.0/8,::1,fe80::/10,fc00::/7
#                              (the default: the private networks)
```

On the worker:

```ini
[radio]
type=hub
host=auto                      ; or the hub's address[:port]
[hub]
name=pc2                       ; default: the host name
```

The worker needs no `[bands]`: its whole config comes from the hub (see
"The cluster" below), so it is set in one place. The worker keeps its own
type, host, name and page.

One worker may take bands of several rates (2026-12-17, Dan: "160m and 10m:
one worker (@hra2) takes one rate — they come at 48000 and 384000 Hz" — the
config refused that until then): each band goes at the rate the hub
receives it (IonoSpotter's own bitstream: its `rate=`; Pavel Demin's: its
IP's). The fragment's `[radio] rate` is its first band's, a band at another
rate says its own `rate=`, which a worker's config takes whatever its own
`[rp]` (and the hub reads its fragment back the same way: `[cluster]`); a
worker that says `rates=1` in its HELLO gets them all, an older one the
first band's rate only (the hub's log names the bands it did not get). In
config.c a worker's config (`type=hub`) or a `[cluster]` fragment takes a
band's own `rate=` without `[rp] stream=skrs` (`hub_rates`).
Until then a band with its own `rate=` never reached a worker at all: the
hub's fragment and the worker's merge refused `rate=` without `[rp]
stream=skrs` of their own, so the worker got nothing to decode.

On the web page: on the worker, Settings → Receiver → Source *a hub* (Hosts
auto — the hub that names it, else the first hub that answers), or Settings →
System → Spotters on the LAN → *Use as hub*; it connects and waits, idle. On
the hub, Settings → Bands & modes → *decoded by* is a list to pick from
(2026-12-17, Dan: "proč musím zadávat název pc, když se workery mohou samy
propagovat do sítě"): this PC, any helper (`@auto`), the PCs connected now
(status.json `hub.workers`, with what each does) and the workers the LAN's
discovery finds (`/api/spotters`, as the tab opens, a minute apart) — each
its colour, its rows and matrix line tinted, a legend under the table; the
column leaves *advanced settings* once a PC is known or named. A pick, never
a name typed (`wkRefresh` in app.js; the colours `WK_COL` by name order,
the legend `#wk-note`). A worker
connected with nothing assigned is listed in the hub's Statistics → Workers
("none assigned — Settings → Bands & modes → decoded by").

Changing the assignment restarts the hub (every settings change does); the
link drops, the worker connects again, sees other bands than it was built
on and restarts itself. A worker without a hub runs idle and keeps looking
(every 5 s).

## The cluster: one config, one place to look

Dan, 2026-12-16: the hub hands a worker its bands *with every other
setting*, takes back *everything* the worker makes — not only the spots,
also the data for development and the shadow extractors — and shows the
worker's diagnostics (its CPU, its temperature) on its own page. The
workers are a cluster; their own pages are not needed. The one thing the
hub does not take from a worker is the IQ recording: it records the IQ it
receives itself.

**The config** (`skim_hd_config_worker_fragment_mask`,
`skim_hd_config_worker_merge`). The fragment is the hub's whole file but its
own machine: the bands assigned (no `@`, no IP or input; a phased band stays
phased — "A phased band on a worker" below) with their `[schedule]` keys,
`[radio] rate`, a `[cluster]` group naming the hub and the worker, the good
calls whole (`[filter] good` with the hub's `good-calls.txt`), and every
other group — a group added later goes too, so nothing is forgotten — except
`SKIM_HD_CLUSTER_KEEP`: `[radio]`, `[rp]`, `[hub]`, `[peers]`, `[status]`,
`[web]`, `[visitors]`, `[access]`, `[fastrx]`, `[share]`, `[link]`,
`[page]`, `[server]`, `[voacap]`, `[rtty_palette]`, `[rbn]`, `[archive]`,
`[record]`, `[mqtt]` (each PC its own values in its top bar), `[aprsis]`,
`[sondehub]`, `[ohfd_org]` and `[phase.<band>]` (but those of the bands it
hands the worker phased), and the keys `SKIM_HD_CLUSTER_KEEP_KEYS` (`[feed]
port`, `address`, `[datalog] dir`, `rbn`, `[db] dir`). The worker drops
every group of its own file that the hub shares (the hub's defaults where
the hub's file has none), keeps the kept ones, and sets
`SKIM_HD_CLUSTER_OFF` over all: no telnet port, no RBN port (nor its
FT8/FT4 ports), no PSK Reporter, WSPRnet, APRS-IS, SondeHub or OHFD Skimmer
Directory, no archive, database, server, peers, recording, VOACAP, inbox,
OHF's saved texts and files or the RBN's raw feed in its datalog of its own
— the hub does all of that with the spots and frames the worker sends up
(both lists in config.c). A fragment
without `[cluster]` (an older hub) is merged as before: its bands,
`[decode]`, the feed policy and the rate.

**What the worker sends up** (every line of it in "The link protocol"
below; an older hub ignores what it does not know):

- *Its spots, whole* (`SPOTX {…}`, `skim_json_flat`): a CQ spot through
  the hub's feed as before (duplicates, the telnet line, the RBN port, the
  tap), a station heard not calling to the page and the archive only, and
  what the decoder knew — engine, extractor, the station's score, hearings,
  the gate's and the evidence extractor's p, the shadows — into the hub's
  analysis.db (`spot_rctx` in place of the pipeline's thread-local).
- *The digital modes* are decoded on the worker, the hub takes the result
  as its own: the hub keeps a worker's band's dials *remote* (no front end,
  no helper, no IQ pushed, no Red Pitaya slot held for them), the worker's
  module taps each cycle or line (`FT8X`, `WSPRX`, `JS8X`, `JTTYX`, `OHFX`
  + the decoder's own lines; `skim_hd_<mode>_tap_line`) and the hub's
  module injects it where its own decoder's output would come
  (`skim_hd_<mode>_inject_line`): the palettes, the spots, PSK Reporter,
  WSPRnet and the RBN's FT8/FT4 ports under the hub's call, APRS-IS and
  SondeHub (the hub igates the worker's OHF and JS8 frames),
  js8-known/jtty-known, OHF's texts and files on the hub's disk.
- *Its minute* (`MIN`, `MING`): each band's CW and RTTY row and what its
  decoders let go go into the hub's history in place of the hub's guess for
  those bands (a hub with workers closes its minute 5 s late); the losses
  add up, the shares take the worst. MING also carries the worker's machine
  — cpu, cpu_helpers, cpu_temp, lost, cpus and, since 2026-12-19 (Dan: "k
  workers grafu i graf ram memory"), mem_anon, mem_swap, mem_helpers (MiB,
  memuse.h: its process resident and in swap, its helper programs) — which
  the hub keeps a worker by name in the same three rings as its own history
  (`whist.c`, `<state>/ionospotter/workers/<name>.bin`, ~4.5 MB, saved every
  10 min; a version-1 or 2 file of before carried over, what it lacked
  null); an older worker sends no memory (null), an older hub ignores the
  keys. Since 2026-12-20 (whist v3) the hub also keeps the losses MING
  brought a worker by their own names (pipe_drop … js8_periods summed,
  digi_drop and v4_late the worst minute, the three `_mean`s) — its own
  history still holds them summed, so the page takes each worker's part
  out of it. MING sends them once (after the machine keys,
  `SKIM_WH_MACHINE_N` in whist.h, never twice). stats.json writes an
  integer sum whole (`%.7g`: 12345, not 1.234e+04) so that the page can
  take a part from it; history from before v3 counts as the hub's own.
  stats.json `workers` {name: {cpu, cpu_helpers, cpu_temp, lost, cpus,
  mem_anon, mem_swap, mem_helpers, the losses}} on its own buckets — to
  everyone since 2026-12-21 (Dan: "nevidim grafy workeru, jsou skryte z
  verejne ip?"), the `mem_*` null from outside as the hub's own memory —
  → one chart a quantity (2026-12-22, Dan: "sjednotit více křivek
  stejných hodnot do jednoho grafu s popiskami vpravo"): a line a worker
  beside the hub's own in the CPU chart (its process + helpers, % of one
  core as the hub's "all"), the temperature chart and the Memory card's
  (the three summed), every line named at the right where it ends with its
  last value (`endLabels` in charts.js: `Charts.line` `ends`, `Charts.area`
  `more` + `ends`; the right margin's repeated ticks give way, so the hub's
  IQ lost left the CPU chart); a worker's colour from `WORKER_HUES`
  (app.js: magenta, cyan first — the hues no layer has; magenta first since
  2026-12-25, Dan: cyan ran into this PC's green temperature); "What the decoders
  let go" (the hub's rest in the modes' colours, each worker's part hatched
  in its colour — `Charts.area` `hatch` —, its IQ lost dashed at the right,
  beside the hub's own dotted) and Losses' sub-rows "of it on <name>",
  "<name>'s own", "<name>: IQ lost from this PC". Statistics → Workers is
  the table alone. Before: the Workers card drew the load and the memory in charts of
  their own, the hub's temperature twice until 2026-12-17, the hub's lines
  in them until 2026-12-20 ("k čemu jsou ve worker grafech čáry this PC,
  když mají svoje grafy?") — a worker's temperature sat in the hub's CPU
  card while its load and memory stood a card below.
- *Its data for development*: `[datalog]` is written on the worker (its
  own `dir`, its own disk guard) and shipped as it grows by a thread
  (`dlship.c`: `DLF <session> <file> <offset> <base64>`, 96 KiB a line,
  4 MB/s at most, a refused line sent again); the hub writes it at its
  offset into `<[datalog] dir>/workers/<worker>/<session>/`, its disk
  guard deletes a worker's old sessions with its own (oldest first) and
  its hold drops the worker's bytes. `[db] candidates` (`CAND`) and the
  analysis.db events — the shadow extractors, pauses, the receiver offline
  (`EVT`, `"worker"` added to the JSON) — go into the hub's analysis.db.
  A worker runs no extractor comparison (one RBN login, one table): its
  extractors' spots (`XSPOT`) and roles (`XROLES`) go up and the hub judges
  them.
- *Its status and log*: status.json every 10 s (`STATUS`, as before) feeds
  the hub's Workers table (Statistics → Workers since 2026-12-17) — bands,
  decoders, version (amber when not the hub's build; "0.17.6 → 0.17.7" while
  it follows the hub's, below), CPU and its temperature, uptime, IQ lost,
  the datalog shipped; the log lines since the last report (`LOG <json>`,
  its start included the first time) — the hub keeps a worker's last 200,
  serves them at `/api/log?worker=NAME` (managers) and puts its warnings
  into its own log as "worker NAME: …".

**What the hub sends down, besides the config and the IQ**: the files its
decoders read, as file frames (`SKFL`) to a worker whose HELLO says
`files=1` — MASTER.SCP, the good calls as the hub takes them, patt3ch.lst
(the Gated Rule's shapes) and every day of its own dictionary, all as the
worker connects, then what changed, every minute (at once after a
good-calls POST and after its MASTER.SCP updater). The worker writes each
where its own would be and reloads it; its own MASTER.SCP updater stops —
one MASTER.SCP in the cluster.

**Not sent**: the IQ (the hub records what it receives itself — a
worker's `[record]` is off by the merge).

**The same version** (2026-12-19, Dan: "muze update ionospoteru,
aktualizovat i pripojene workery? plus zobrazovat jejich verze v tabulce
workeru"). A worker takes the hub's `[update]`, but its daily check falls
at its own time of day: it updated up to a day after the hub, and in
between the two spoke different versions. Now the hub says its version to
a worker that asks (HELLO `ver=1`; the protocol below), and the worker
follows it (`[update] follow_hub`, default on — the hub's, as the rest of
`[update]`): a version newer than its own is fetched as the release of
that tag (`releases/tags/v<version>`, `skim_hd_update_check_version`;
never a prerelease or a draft, the daily check's own record — last try,
failures, the latest seen — untouched), checked as every update — sha256,
the minisign signature, the trial run — and installed at once, whatever
the mode; then the restart. The hub
updates at its hour (or by hand), its link drops, the worker connects
again, reads the new version and is on it a minute or two later. A try
that fails (the release not signed yet, the network) is tried again after
10, 20, 40, then every 60 min; a version this worker rolled back from once
is not followed; a development build only says it would. The other way
too: while the hub's version is known, the worker's install hour leaves a
newer release staged until the hub runs it
(`skim_hd_updater_waits_for_hub`) — a worker is never ahead of its hub
("Install now" on the worker's own page still installs). A hub gone back
to an older version is not followed down. The worker's
status.json says `hub_version` and `follow` {to, note} (null when nothing
is followed); the Workers table writes "0.17.6 → 0.17.7" with the note in
its tip. A hub of before says no version: its workers update at their
hour, as before. `skim_hd_updater_follow` (update.c), gates `update`,
`hub`, `hub-mock`, `config` (`[update] follow_hub`).

## A phased band on a worker

Dan, 2026-12-17: "v návrhu sdílení pásem na workery v síti je chyba,
ignoruje fázování" — until then the hub sent a worker antenna A alone, and
a band on both antennas (`ip=ab`, `in=12`) could not be named for a worker
at all (the config refused it). No *combined* signal can be sent instead:
the combiner weighs every channel on its own, by the station it holds, its
contest judged on that station's keying (docs/PHASING.md) — inside the
pipeline, after the channelizer. One band-wide combination (the waterfall's)
is not what the decoders get. So the hub sends **both antennas** and the
worker phases the band, exactly as the hub would have:

- The worker's HELLO says `ab=1`. Its fragment has the band phased
  (`… ip=ab` — the board's layout, `in=12` included, stays at the hub) with
  the hub's `[phase]` and the band's `[phase.<band>]` (its Fixed weight and
  memories; the worker's own of that name dropped).
- Each block goes as one frame of both antennas (flags bit 1,
  `SKIM_HD_HUB_F_AB` in hub.h: `I_A Q_A I_B Q_B`, 12 bytes a frame), A and
  B as the hub's source paired them; a block whose B is missing at the hub
  goes as A alone and the
  worker's combiner decodes A ("b_missing"), as the hub's would.
- The worker's spots carry what phasing gave them (`SPOTX` `ph`: Φ dB over
  the better antenna and over A, B − A, the phase, A|B %, held, measured,
  how — and the meters in its context): the hub's DX cluster, its
  database and the IonoSpotter Panorama see them as the hub's own phased
  spots. Its phasing events and its state once a minute (`EVT`) go into
  the hub's analysis.db; its `[datalog] phase` lines are shipped with the
  rest of its datalog. The Status table shows the band's phasing from the
  worker's status.
- The hub's page shows the band's phasing as its own (the cluster's "one
  place to look"): the Status table and the waterfall's Φ from the worker's
  status; the phasing panel's numbers are the worker's answer (`GET
  /api/phase` — the hub asks the worker with a control frame `PHW`, the
  worker answers `PHJ`, its own /api/phase for the tuned channel; the page
  asks every 2 s, so it is one question behind); a try, a hand-set
  channel and Save on the hub's panel are passed on (`PHP`) and applied to
  the worker's pipelines — Save writes the hub's config (the worker takes
  the weight as configured, in memory; one that connects later gets it in
  its fragment); a change lasts while the hub's waterfall shows the band
  (`PHW` once a second). The waterfall's Σ is the band as the worker
  combines it: the worker sends its waterfall coefficients (`PHC`) while a
  viewer takes Σ, and the hub combines its own A and B with them (the log:
  "this waterfall's Σ is the worker's combination"); A or B alone are the
  hub's own. Statistics → Phasing keeps the worker's minutes (`PHS`, each
  minute's row of its phase history).
- Its digital modes on both antennas (`[phase] digital = merged`,
  `merged_wspr`, `merged_jtty`, `merged_ohf`; 2026-12-17, Dan: "zapomeli
  jsme prenest jeste nejakou funkcionalitu?" — until then a worker's A and
  B cycles reached the hub as the combination's: a message counted up to
  three times, no "A alone" mark, no `rx[].div`): each decoder runs on the
  worker, three streams as on one PC, and each stream's result comes up
  saying which it is; the hub merges them itself, as it would have —
  a message once with who decoded it, the spot an antenna alone gave
  marked, `ft8/js8/wspr/jtty/ohf.rx[].div`, Statistics → Phasing's FT8/FT4
  and JS8 cycles (`digi_hist`), the data log's and analysis.db's `digi`
  (the worker sends none of those up). FT8X and JS8X carry the stream and
  the cycle's streams (`<src> <seen>`; the hub holds an antenna's spot
  until the cycle's other streams came, as here) and FT8X the window's B
  against A (`[phase] digital = window` too); WSPRX whether all three
  decoded the cycle and each call's streams; JTTYX its stream (the hub
  keeps three slots a dial); OHFX the helper's own masks. JTTY's and OHF's
  minutes are what the hub sent the worker of both antennas. The hub's
  remote dial keeps the band's merging setting (ft8.c `remote` beside
  `band_div`; the others alike): no front end of its own, but the merge of
  the worker's streams.
- A worker of an older version (no `ab=1`) gets the band unphased and A
  alone, as before; the hub's log says so once a connection. One without
  `ctl=1` phases the band, but the hub's panel and Σ have nothing from it.

It costs the link twice an unphased band: **~9.2 Mb/s per phased band at
96 kHz** (Bandwidth below). Gates: `hub` (the frame, an older worker),
`config` (fragment and merge), `hub-phase` (end to end: the mock's second
antenna, the worker's measured gain, the spots' A|B % and phase at the
hub, the hub's panel, a try and Save on it, the waterfall's Σ, the
history, FT8 merged), `ft8`, `js8`, `wspr`, `jtty`, `ohf-product` (each
merged on a worker and on its hub: the same messages, marks and counts).
A worker still runs its own page
(the merge keeps `[status]`, `[web]`): it is not needed, but it does no
harm; on one PC with a hub, its https port must differ.

## Helpers that join by themselves

```
                 ┌──────── HUB (the board's owner) ────────┐
  Red Pitaya ──► │ 40m here · 20m 15m 10m @auto (offered)  │ ──► feed, RBN, PSK Reporter
                 └──┬──────────────┬──────────────┬────────┘
            IQ ↓ ↑ spots     IQ ↓ ↑ spots     discovery: nothing free
              helper pc2       helper pc3       pc4 stays on its own
              (20m)            (15m, 10m)       (asks again every 30 s)
```

A band marked `@auto` (Settings: *decoded by* = auto) is received by the
hub and **offered**: the hub does not decode it; any IonoSpotter on the LAN
may. The discovery answer lists the offered bands nobody holds
(`"offer":["20m",…]`). An offered band nobody holds costs the radio
nothing: it is no band in use (`band_passed`, `bands_in_use` in
headless_main.c), so on IonoSpotter's own bitstream its slot is off until a
helper takes it.

An instance with `[hub] join` (default true), the Red Pitaya as its source
and no band of its own passed on, that finds the board busy or none at all
for 20 s asks the LAN every 30 s. A hub with a free offer (and, when this
instance names a board in `[radio] host`, streaming from that board) is
noted in `<state>/ionospotter/hub-join` and the instance restarts as its
helper: `[radio] type=hub` at that address, its own `[bands]` and
`[schedule]` dropped — read only as the bands it would like — the rest of
its file as it is. **The file is never written.** Its HELLO says
`auto=1 want=<join_bands, 0 = a quarter of its CPUs> prefer=<its bands>`;
after the first fragment `prefer` names the bands it runs, so a hub that
restarts gives the same ones back and the helper does not restart.

The hub gives a helper the bands named for it plus up to `want` free offered
bands — `prefer` first, then in band order — each at its own rate, and marks
them held at once, so two helpers never get one band; a helper that drops
frees its bands for the next. A helper with nothing free gets `NONE`.

A helper whose IQ stops for 2 min (the hub gone, or `NONE`) deletes the note
and restarts on its own config: the board may be free again. A helper runs
no hub server — no worker does (headless_main.c starts the hub server only
when the source is not a hub) — so nobody joins a helper: **one layer
under the hub, never a chain** (2026-12-07, Dan: "druhý ionospotter bral
tento zdroj jako primární … jedna vrstva pod řídicím, ne další sériové
řazení"). A hub itself (a band of its own passed on) never becomes a
helper.

Where it lives: `join_tick` (headless_main.c, the main loop: the board
offline as `busy`, `silent` or `search` for 20 s, then a discovery every
30 s on its own thread `skim-hub-join`), `join_pick` (a hub with a free
offer and, for a named board, streaming from it), the note
`<state>/ionospotter/hub-join`, `join_apply` at the next start (the config
in memory only; `want` = `[hub] join_bands`, 0 = a quarter of the CPUs;
`skim_hub_link_set_helper` in source_hub.c), and on the hub `pick_bands` +
`held[]` in hub.c (freed when the link drops).

status.json: `hub_joined` on the helper; on the hub
`hub.workers[].auto` and `hub.offer` [{band, worker}], and a band's
`worker` = its helper, or `auto` while it waits (`offered` true).
`SKIM_HUB_JOIN_S=first,every,lost` shortens the clock for the gate
`hub-join`.

## Bandwidth

The IQ goes as 24-bit integers — the Red Pitaya's own samples, on Pavel's
bitstream and IonoSpotter's alike, so the worker decodes exactly what the
hub would have (a float block from the radio is n / 2²³). At 96 kHz that
is **~4.6 Mb/s per band** (measured 4.64 Mb/s on the gate), twice that at
192 kHz, four times at 384 kHz, and twice for a phased band (both
antennas): **~9.2 Mb/s per phased band** at 96 kHz. The hub's link carries
the radio's IQ in (8 receivers of one IP at 96 kHz ≈ 40 Mb/s; both IPs or
IonoSpotter's 24 slots up to ≈ 175 Mb/s, `docs/FPGA.md`) and the workers'
bands out — full duplex: 8 bands at 96 kHz out (~37 Mb/s) fit a 100 Mb/s
link, more or wider ones want gigabit. Use wired Ethernet.

A worker that cannot keep up loses blocks, never the radio: each link holds
at most 2 s of IQ, the rest is dropped and counted (Statistics → Workers →
dropped), and the frame sequence numbers tell the worker how much it lost.

## Peers

`[peers] hosts=` lists other skimmers' telnet feeds (host or host:port,
7300 by default) — ours, or CW Skimmer Server. The hub logs in with its
own call, reads their CQ spots and sends them on. **They go out under the
hub's call** (Dan's choice, 2026-11-17): right for skimmers on this
station's antennas, not for someone else's — the RBN counts a spotter as
one station. Statistics → Peers shows each feed's state, its CQ spots and
the lines read, and how many were dropped as duplicates (below).

## Duplicates

Every spot the feed sends is noted (call, frequency, time). A spot from a
peer or a worker is dropped when the same call went out within 300 Hz in
the last 600 s — the pipeline's own re-spot interval (`RBN_RESPOT_S`) and a
little more than its QSY tolerance, since two skimmers read one carrier a
few Hz apart. A local spot is dropped only when another skimmer's spot of
the call went first; without peers or workers the feed sends exactly what
it did before (`skim_rbn_feed_spot_external`).

## Finding each other

Every instance answers a UDP broadcast on port 8075 with its name, role
(solo, hub, worker), call, ports and bands (`headless/discovery.h`).
`ionospotter --find-spotters` lists them, and so does Settings →
System → Spotters on the LAN. A worker with `host=auto` takes the hub that names it
in its bands, else the first instance that runs a hub server.

## The link protocol

TCP, `[hub] port` (7380). The worker says
`SKIMHUB 1 HELLO name=<name> version=<v>` (`files=1`: it takes file frames;
`ab=1`: a phased band's two antennas; `ctl=1`: it takes control frames;
`rates=1`: bands of several rates; `ver=1`: it follows the hub's version; a
helper adds
`auto=1 want=<n> prefer=<b,b>`); the hub answers
`SKIMHUB 1 CONFIG <bytes>` + the ini fragment, `SKIMHUB 1 NONE` (nothing
assigned — the link stays, idle) or `SKIMHUB 1 REFUSED <why>` (an address
outside `allow`, a second link under one name). To `ver=1` the CONFIG and
NONE lines end with ` version=<the hub's version>`; a worker that does not
say it gets the lines of before (an older one reads CONFIG by `sscanf`,
which stops at the length, but NONE whole). Then IQ frames: a 32-byte
little-endian header — `u32` magic `SKIQ`, `u8` band (index in the
fragment's `[bands]`), `u8` flags (bit 0: the hub's station was
transmitting as the block came in — its PTT, `POST /api/ptt`; the worker
holds its CW and RTTY on that block as the hub does; an older worker
ignores it; bit 1: both antennas of a phased band — only to a worker that
said `ab=1`), `u16` 0, `u32` frames, `u32` rate, `u64`
seq (the band's frames before this block, dropped ones included), `f64`
centre Hz — then frames × (I, Q) as 24-bit little-endian integers, with
bit 1 frames × (I_A, Q_A, I_B, Q_B).

A control frame (to a worker that said `ctl=1`): the magic `SKCT`, the
`u32` at 8 its payload's bytes (≤ 4096), the rest 0; the payload one line
of text — `PHW <band> <Hz|-> <what>` (the hub's page looks at the band;
what bit 0: send the panel's JSON for that channel, bit 1: the waterfall's
coefficients) or `PHP <band> <form>` (the phasing panel's POST,
urlencoded). A worker whose
HELLO says `files=1` may also get file frames between them: the same
32-byte header with the magic `SKFL` and the payload's length at byte 8,
then the file's name, a NUL and its bytes (at most 32 MB; names
`master.scp`, `good-calls`, `patt3ch.lst`, `own-calls/YYYYMMDD.tsv`). The
worker sends lines:

| Line | What |
|---|---|
| `SPOTX {json}` | a CW/RTTY spot whole, a phased band's with what phasing gave it (an older worker: `SPOT <call> <mode> <Hz> <snr> <speed>`) |
| `STAT <band> <cw\|rtty> <decoders> <active> <stations> <spots>` | the band now |
| `STATUS <its /status.json>` | every 10 s |
| `FT8X`, `WSPRX`, `JS8X`, `JTTYX`, `OHFX` `<dial> … TAB <line>` | a digital cycle or a helper's line — merged, each stream's (ft8.h, js8.h, wspr.h: the fields; a line without them, an older worker's, is the combination's) |
| `MIN <minute> <band> <CW\|RTTY> <values>`, `MING <minute> <key> <value>…` | its minute |
| `EVT <band\|-> <kind> <json>` | an analysis.db event (a phased band's `state` once a minute) |
| `PHJ <band> <json>`, `PHC <band> <first> <spacing> <n> <base64>` | a phased band, asked: its /api/phase; its waterfall coefficients (n complex ca, then n complex cb, float32 LE) |
| `PHS <band> <nchan> <first> <spacing> <base64>` | a phased band's minute of its phase history |
| `CAND <band> <mode\|-> <Hz> <a> <b> <call> <why>` | a candidate not spotted |
| `XSPOT <slot> <extractor> <mode> <band> <Hz> <t> <call>`, `XROLES <CW\|RTTY> <x0> <x1> <x2>` | the extractors' comparison |
| `DLF <session> <file> <offset> <base64>` | its datalog, as it grows |
| `LOG <json>` | a log line |

A line over 1 MB drops the link. There is no authentication; `[hub]
allow` limits who may connect.

The gates: `hub` (the hub's side against a raw socket, the offered bands
too), `hub-join` (a helper joins and leaves by itself), `peers`,
`rbn-feed` (the dedup), `config` (fragment and merge) and `hub-mock` (a hub
and a worker on one machine, end to end: the config, the spots, the
files down, the datalog, events, comparison and log up), `hub-phase` (a
phased band on a worker), `datalog`
(dlship), `whist`, and `ft8`, `wspr`, `js8`, `jtty`, `ohf-product` (a
worker's digital lines into a hub).
