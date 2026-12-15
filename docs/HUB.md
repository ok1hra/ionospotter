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

A Red Pitaya running `sdr_receiver_hpsdr` (HPSDR Protocol 1) streams to
**one** client at a time; a second client gets "busy" (`docs/HPSDR-P1.md`).
So two PCs cannot each take their own bands from one radio. The PC that has
the radio — the hub — receives all of its receivers and passes the IQ of the
bands it does not decode itself to the worker that does.

## Setting it up

On the hub (the PC with the radio), name the worker after a band:

```ini
[bands]
40m=7045500 cw,rtty            ; decoded here
20m=14045500 cw,rtty @pc2      ; received here, decoded by the worker pc2
[hub]
name=central
port=7380                      ; 0 = no hub server
#allow=10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,127.0.0.0/8,::1   (the default)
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

On the web page (advanced settings): Settings → Bands & modes → *decoded by* on the
hub; on the worker, Settings → System → Spotters on the LAN → *Use as hub*. A worker connected with
nothing assigned is listed on the hub's Status page.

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
`skim_hd_config_worker_merge`). The fragment is the hub's whole file but
its own machine: the bands assigned (no `@`, no IP or input, not phased)
with their `[schedule]` keys, `[radio] rate`, a `[cluster]` group naming
the hub and the worker, the good calls whole (`[filter] good` with the
hub's `good-calls.txt`), and every other group — a group added later goes
too, so nothing is forgotten — except `SKIM_HD_CLUSTER_KEEP`: `[radio]`,
`[rp]`, `[hub]`, `[peers]`, `[status]`, `[web]`, `[visitors]`, `[access]`,
`[fastrx]`, `[link]`, `[page]`, `[server]`, `[voacap]`, `[rtty_palette]`,
`[rbn]`, `[archive]`, `[record]` and `[phase.<band>]`, and the keys
`SKIM_HD_CLUSTER_KEEP_KEYS` (`[feed] port`, `address`, `[datalog] dir`,
`rbn`, `[db] dir`). The worker drops every group of its own file that the
hub shares (the hub's defaults where the hub's file has none), keeps the
kept ones, and sets `SKIM_HD_CLUSTER_OFF` over all: no telnet port, no RBN
port, no PSK Reporter, WSPRnet, archive, database, server, peers or
recording of its own — the hub does all of that with the spots the worker
sends up. A fragment without `[cluster]` (an older hub) is merged as
before: its bands, `[decode]`, the feed policy and the rate.

Still to come, in this order: every spot up the link whole (its message,
DE / not calling, the extractor's context for analysis.db); the digital
modes decoded on the worker; the worker's minute of statistics into the
hub's history; its data for development, candidates and shadow
extractors at the hub; its status, statistics and log on the hub's page.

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
(`"offer":["20m",…]`).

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
bands — `prefer` first, then in band order — all at one rate, and marks them
held at once, so two helpers never get one band; a helper that drops frees
its bands for the next. A helper with nothing free gets `NONE`.

A helper whose IQ stops for 2 min (the hub gone, or `NONE`) deletes the note
and restarts on its own config: the board may be free again. A helper runs
no hub server, so nobody joins a helper: **one layer under the hub, never a
chain.** status.json: `hub_joined` on the helper; on the hub
`hub.workers[].auto` and `hub.offer` [{band, worker}], and a band's
`worker` = its helper, or `auto` while it waits (`offered` true).
`SKIM_HUB_JOIN_S=first,every,lost` shortens the clock for the gate
`hub-join`.

## Bandwidth

The IQ goes as 24-bit integers — the Red Pitaya's own samples, so the
worker decodes exactly what the hub would have (a float block from the
radio is n / 2²³). At 96 kHz that is **~4.6 Mb/s per band** (measured
4.64 Mb/s on the gate). The hub's link carries the radio's ~40 Mb/s in and
the workers' bands out — full duplex, so even all 8 bands out (~37 Mb/s)
fit a 100 Mb/s link. Use wired Ethernet.

A worker that cannot keep up loses blocks, never the radio: each link holds
at most 2 s of IQ, the rest is dropped and counted (Status → Workers →
dropped), and the frame sequence numbers tell the worker how much it lost.

## Peers

`[peers] hosts=` lists other skimmers' telnet feeds (host or host:port,
7300 by default) — ours, or CW Skimmer Server. The hub logs in with its
own call, reads their CQ spots and sends them on. **They go out under the
hub's call** (Dan's choice, 2026-11-17): right for skimmers on this
station's antennas, not for someone else's — the RBN counts a spotter as
one station.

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
`SKIMHUB 1 HELLO name=<name> version=<v>` (a helper adds
`auto=1 want=<n> prefer=<b,b>`); the hub answers
`SKIMHUB 1 CONFIG <bytes>` + the ini fragment, `SKIMHUB 1 NONE` (nothing
assigned — the link stays, idle) or `SKIMHUB 1 REFUSED <why>` (an address
outside `allow`, a second link under one name). Then IQ frames: a 32-byte
little-endian header — `u32` magic `SKIQ`, `u8` band (index in the
fragment's `[bands]`), `u8` flags (bit 0: the hub's station was
transmitting as the block came in — its PTT, `POST /api/ptt`; the worker
holds its CW and RTTY on that block as the hub does; an older worker
ignores it), `u16` 0, `u32` frames, `u32` rate, `u64`
seq (the band's frames before this block, dropped ones included), `f64`
centre Hz — then frames × (I, Q) as 24-bit little-endian integers. The
worker sends lines: `SPOT <call> <mode> <Hz> <snr> <speed>`,
`STAT <band> <cw|rtty> <decoders> <active> <stations> <spots>` and
`STATUS <its /status.json>` (every 10 s). There is no authentication;
`[hub] allow` limits who may connect.

The gates: `hub` (the hub's side against a raw socket, the offered bands
too), `hub-join` (a helper joins and leaves by itself), `peers`,
`rbn-feed` (the dedup), `config` (fragment and merge) and `hub-mock` (a hub
and a worker on one machine, end to end).
