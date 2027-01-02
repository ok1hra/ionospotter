/* config.c — see config.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "config.h"
#include "ohf.h"

#include "engine/combiner.h"
#include "headless/datalog.h"
#include "headless/dxcc.h"
#include "headless/igate.h"
#include "headless/mqtt.h"
#include "headless/inbox.h"
#include "../../rp/agent/boards.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* A board's slots for the bands: its bitstream's (the fast variant's
 * beside its 4 fast receivers: 16 on a Zynq-7020, 4 on a Zynq-7010; none
 * where it has no fast variant); no board named = the most any board's has. */
static guint board_slots(const SkimHdConfig *h, const SkBoard *b) {
  if (!b) { return h->rp_fast ? SKIM_HD_SLOTS_FAST : SKIM_HD_SLOTS; }
  if (h->rp_fast) { return b->bit_fast ? (guint)b->fast_slots : 0; }
  return (guint)b->slots;
}

/* A second IP (macvlan) on the board: Pavel Demin's 122.88 receiver's,
 * or the agent's on a bitstream of 16 slots or more; the 125-MHz stock
 * receiver and the 8-slot bitstreams have one (docs/BOARDS.md). */
static gboolean board_two_ips(const SkBoard *b) {
  return b->stock == SK_STOCK_P1_122 || b->slots >= 16;
}

char *skim_hd_config_board_misfit(const SkimHdConfig *h, const char *key) {
  const SkBoard *b = sk_board_by_key(key);
  if (!b || h->source != SKIM_HD_SOURCE_HPSDR_P1) { return NULL; }
  if (h->rp_skrs) {
    if (h->rp_fast && !b->bit_fast) {
      return g_strdup_printf("[rp] stream=skrs-fast: IonoSpotter's bitstream has no fast variant for "
                             "the %s", b->name);
    }
    const guint slots = board_slots(h, b);
    if (h->nslots > slots) {
      return g_strdup_printf("the bands take %u slots (a phased band two), the bitstream on the %s "
                             "has %u — turn bands off", h->nslots, b->name, slots);
    }
    return NULL;
  }
  if (b->stock == SK_STOCK_NONE) {
    return g_strdup_printf("the %s has no HPSDR receiver of its own — [rp] stream=skrs "
                           "(IonoSpotter's bitstream)", b->name);
  }
  if (!board_two_ips(b)) {
    if (h->rp_split) {
      return g_strdup_printf("[rp] mode=extended takes the board's second IP — the %s's receiver "
                             "has one", b->name);
    }
    for (guint i = 0; i < h->nb; i++) {
      const SkimHdBand *d = &h->band[i];
      if (d->ip || (d->phased && !d->same_ip)) {
        return g_strdup_printf("band %s: %s takes the board's second IP — the %s's receiver has one "
                               "(in=12 phases on one IP)", d->name, d->ip ? "ip=b" : "ip=ab",
                               b->name);
      }
    }
  }
  if (b->stock == SK_STOCK_P1_125 && h->rate > b->stock_rate_max) {
    return g_strdup_printf("[radio] rate %u: the %s's own receiver gives %u kHz at most — 384 kHz "
                           "is IonoSpotter's bitstream's ([rp] stream=skrs)", h->rate, b->name,
                           b->stock_rate_max / 1000);
  }
  return NULL;
}

/* The default config. Its %s is the radios a broadcast discovery found when
 * it was written (comment lines, or "" — skim_hd_config_write_default). */
static const char DEFAULT_CONFIG[] =
  "# ionospotter — a Red Pitaya (sdr_receiver_hpsdr): one receiver per band,\n"
  "# every band decoded in CW and RTTY, the spots on a telnet feed.\n"
  "# Status and these settings on the web page: http://<this machine>:8074/\n"
  "# 8 bands x 96 kHz is ~40 Mb/s of UDP from the radio: use a wired link.\n"
  "\n[radio]\n# hpsdr-p1: a Red Pitaya running sdr_receiver_hpsdr\ntype=hpsdr-p1\n"
  "# host=auto takes the first idle Red Pitaya on this LAN. To pin one, give its\n"
  "# address — `ionospotter --find-radios` lists the radios on the LAN.\n"
  "# A list is tried in order, auto may end it: host=192.168.1.21,auto\n"
  "%s"
  "host=auto\nrate=96000\n"
  "# Clock correction. A Red Pitaya's clock is off by a few ppm, and every spot\n"
  "# then lands f x ppm low (3.8 ppm = 53 Hz on 14 MHz; the RBN wants < 100 Hz).\n"
  "# Measure it with 0 here: compare your spots with the Reverse Beacon\n"
  "# Network's spots of the same stations (www.reversebeacon.net). Yours D Hz\n"
  "# low at F kHz on average: clock_ppm = D / F * 1000 (53 Hz at 14045 kHz =\n"
  "# 3.77). Or a known carrier: (true - shown) / true * 1e6. clock_ppm is for\n"
  "# every radio; host=ADDRESS@ppm gives one radio its own.\n"
  "clock_ppm=0\n"
  "\n[rp]\n"
  "# which board: auto (found when IonoSpotter connects to it), 122-16 (STEMlab\n"
  "# 122.88-16 SDR), 125-14 (STEMlab 125-14), 125-14-z20 (its Z7020) or trx-duo\n"
  "#board=auto\n"
  "# the input's full scale in dBm (the S-meter's 0 dBFS); empty = the board's\n"
  "#fs_dbm=\n"
  "# after an update of IonoSpotter the board's older agent is updated too\n"
  "#auto_update=true\n"
  "\n[bands]\n"
  "# name=centre Hz [modes], in receiver order (RX1 first). At 96 kHz a band\n"
  "# spans its centre +-48 kHz. modes (the band x mode matrix of Settings ->\n"
  "# Bands): cw, rtty, ft8, ft4, js8, wspr, jtty, ohf (cw:v2 = the v0.7 decoder, cw:v4 =\n"
  "# DeepCW v2 narrow, cw:deepcw = DeepCW v1); time = the long-wave time signals\n"
  "# (LF=138000 time at 192 kHz: RTZ, MSF or — if nearer — WWVB, RBU, DCF77,\n"
  "# ALS162, PCSK225; no spots, the page Time signals; on both antennas, in=12, each is decoded by\n"
  "# itself and the better one taken); none = received, nothing\n"
  "# decoded; off keeps the band here without receiving it. At most 8 on — the\n"
  "# board's own receiver has 8 an IP (IonoSpotter's bitstream, [rp] stream=skrs:\n"
  "# as many as the board has slots, 24 on a 122-16, 8 on a 125-14 or a TRX-duo):\n"
  "# to have 12 m, take off from it and put it on another band.\n"
  "160m=1845500 cw,rtty,ft8,ft4,js8,wspr,jtty,ohf\n80m=3545500 cw,rtty,ft8,ft4,js8,wspr,jtty,ohf\n"
  "40m=7045500 cw,rtty,ft8,ft4,js8,wspr,jtty,ohf\n30m=10125000 cw,rtty,ft8,ft4,js8,wspr,jtty,ohf\n"
  "20m=14045500 cw,rtty,ft8,ft4,js8,wspr,jtty,ohf\n17m=18113500 cw,rtty,ft8,ft4,js8,wspr,jtty,ohf\n"
  "15m=21045500 cw,rtty,ft8,ft4,js8,wspr,jtty,ohf\n10m=28045500 cw,rtty,ft8,ft4,js8,wspr,jtty,ohf\n"
  "12m=24915500 cw,rtty,ft8,ft4,js8,wspr,jtty,ohf,off\n"
  "\n[schedule]\n# when a band (40m=…) or one of its modes (40m.rtty=…) decodes: UTC\n"
  "# windows (2000-0600) and the sun at [station] locator (sunset-60..sunrise+60,\n"
  "# night, day, grayline), \",\" between them; none = always\n"
  "\n[rotation]\n# more bands than the board has receivers: sets that take turns. A set =\n"
  "# name=start bands, on from its start to the next set's; the start is UTC\n"
  "# (0600) or the sun at [station] locator (sunrise-30, sunset+1h). A band no\n"
  "# set names is on all the time. Each set by itself must fit the board.\n"
  "# weekend after the start: a set for Saturday and Sunday (UTC), when the\n"
  "# sets without it rest. At most 8 sets; a change costs about a second of IQ\n"
  "#enabled=true\n#day=sunrise-30 40m,30m,20m,17m,15m,12m,10m\n#night=sunset+30 160m,80m,60m,40m,30m\n"
  "\n[decode]\n# v4 (v4.1 DeepCW: DeepCW v2 narrow, neural, on the CPU, with the\n"
  "# evidence extractor — 3-5 dB more sensitive than v3, far more under fading,\n"
  "# ~3x v3's CPU on a keyed channel; the default), v3 (v3.1, classical,\n"
  "# weak-signal front end: for a small or hot PC), v2 (classical, as in v0.7)\n"
  "# or deepcw (DeepCW v1: needs ONNX Runtime + the model: ionospotter\n"
  "# --fetch-deepcw-model; without them a band runs v3)\n"
  "engine=v4\n"
  "# v4's inference threads (0 = half the CPUs); v4_guard: when they cannot keep\n"
  "# up, the v4 band with the fewest spots is paused (one always stays)\n"
  "#v4_workers=0\n#v4_guard=true\n"
  "# the threads one band's channels share (CW and RTTY; 0 = automatic: by\n"
  "# the band's width — 1 up to 192 kHz, 2 at 384 kHz, 4 at 384 kHz phased —\n"
  "# and more while the band falls behind, up to a quarter of the CPUs; a\n"
  "# number is fixed)\n"
  "#engine_threads=0\n"
  "# who decides a v4 band's spots: the evidence extractor (fast, balanced or\n"
  "# strict: how long a call waits for its proof; v2: extractor v2, fewer\n"
  "# callers and busts — docs/EXTRACTOR-V2.md; learned: v2.1's rules, a\n"
  "# learned model decides — docs/EXTRACTOR.md)\n"
  "#extractor=v2\n"
  "# or gated: WX7V/WF8Z's Gated Rule (SparkGap's spot rule on the same words)\n"
  "# a second extractor on the same words, for comparison only (fast, balanced,\n"
  "# strict, v2, gated or learned; none = none, empty = strict — v2 while the\n"
  "# extractor is strict): its spots are never sent: they go to the datalog's\n"
  "# callev trace, the analysis database, the status and the page comparing\n"
  "# the extractors against the RBN (/extractors.html)\n"
  "#extractor_shadow=strict\n"
  "# … and a second one beside it, the same way (empty = gated)\n"
  "#extractor_shadow2=gated\n"
  "# per-band raw decode logs in ~/.local/share/ionospotter/headless\n"
  "log=false\n"
  "# on a band that decodes RTTY too, keep its CW decoders off the RTTY stations\n"
  "# it copies (an FSK tone reads as junk CW); off until measured live\n"
  "#suppress_cw_on_rtty=false\n"
  "# rtty_adaptive=true: the RTTY decoders run only while there is a contest —\n"
  "# on at each full hour (and at start); if all bands together spot no more\n"
  "# than rtty_adaptive_spots RTTY spots in the first rtty_adaptive_minutes,\n"
  "# they stay off until the next full hour\n"
  "#rtty_adaptive=false\n#rtty_adaptive_spots=100\n#rtty_adaptive_minutes=2\n"
  "# the RTTY engine of a band that says plain rtty (a band's rtty:deep or\n"
  "# rtty:classic is its own): classic or deep (DeepRTTY, e04's network on the\n"
  "# CPU: ~4 dB more sensitive, ~1/75 of a core per station heard)\n"
  "#rtty_engine=classic\n"
  "# DeepRTTY: seconds between a station's windows (4 to 10.5): less CPU, a\n"
  "# later spot (about this + 1 s)\n"
  "#rtty_deep_hop=8\n"
  "# who decides DeepRTTY's spots: the evidence extractor (fast, balanced,\n"
  "# strict) or current (the text extractor: more callers spotted, on the\n"
  "# runner's frequency)\n"
  "#rtty_extractor=balanced\n"
  "# a second DeepRTTY extractor on the same words, for comparison only (fast,\n"
  "# balanced or strict; empty = none), as extractor_shadow\n"
  "#rtty_extractor_shadow=\n"
  "\n[feed]\n# telnet spot feed (validated CQ spots only); port 0 = off.\n"
  "# call = YOUR callsign: the feed stays OFF until it is set.\n"
  "call=\nport=7300\n"
  "# address = how the world reaches the feed (host:port or a telnet:// URL),\n"
  "# shown in the web page's header; empty = not shown\n"
  "address=\n"
  "# a call is spotted once it scored min_score, was read min_hearings times\n"
  "# (or MASTER.SCP knows it) and stayed settle_s seconds in the station table;\n"
  "# min_hearings=1 and settle_s=0 switch those two off\n"
  "#min_score=0.90\n#min_hearings=2\n#settle_s=8\n"
  "# a call MASTER.SCP does not know waits settle_nodict_s instead (a misread\n"
  "# of a nearby call is held back once the right one is read); 0 = settle_s\n"
  "#settle_nodict_s=60\n"
  "# fresh_s=N also wants the call READ within the last N s: a stale candidate\n"
  "# on a quiet channel is not a station (off unless set; 120 = the station TTL)\n"
  "#fresh_s=120\n"
  "# fold_s=N holds back a call alike to one spotted within N s and 300 Hz that\n"
  "# MASTER.SCP knows better or that was read more (a glued or cut twin: F6FXXK,\n"
  "# RK3D next to F6FXX, RK3DJW); off unless set\n"
  "#fold_s=600\n"
  "# learn=true records what the feed gate saw, for learning a better one: per\n"
  "# band a decode tap in ~/.local/share/ionospotter/headless/learn —\n"
  "# ionospotter-tap-replay turns it into the gate's rows (~80 MB/day/band raw)\n"
  "#learn=false\n"
  "# where each mode goes (Settings → Feed): the telnet feed above, the RBN\n"
  "# Aggregator ([rbn]: CW, RTTY on its port, FT8, FT4 to its FT# tab), PSK\n"
  "# Reporter (FT8, FT4, JS8, JTTY, OHF), WSPRnet (WSPR), the spot archive\n"
  "# ([archive]); mode names\n"
  "# comma-separated, none = nothing. The web page shows every spot. An upload\n"
  "# goes under call above and [station] locator (its first 4 characters) —\n"
  "# without both, none\n"
  "telnet=CW,RTTY,FT8,FT4,JS8,WSPR,JTTY,OHF\nrbn=CW,RTTY\npskreporter=FT8,FT4,JS8,JTTY,OHF\nwsprnet=WSPR\n"
  "archive=CW,RTTY,FT8,FT4,JS8,WSPR,JTTY,OHF\n"
  "\n[rbn]\n# the Reverse Beacon Network: the RBN Aggregator (www.reversebeacon.net)\n"
  "# connects to this port and relays the spots to the network. They are the\n"
  "# feed's spots under its call, each held delay_s seconds (0-99) first.\n"
  "# The Aggregator registers the node from what this port tells it: the call,\n"
  "# name, qth and [station] locator (6 characters, as the Aggregator asks).\n"
  "# FT8 and FT4 (add them to [feed] rbn) go to the Aggregator's FT# tab as\n"
  "# WSJT-X's UDP messages, a dial a port from ft_port up (0 = none): tick\n"
  "# those sources there. ft_host = where the Aggregator listens, blank = the\n"
  "# address it connected from\n"
  "enabled=false\nport=7550\ndelay_s=0\n#name=\n#qth=\n#ft_port=2237\n#ft_host=\n"
  "\n[station]\n# your Maidenhead locator: the centre of the web page's map, the\n"
  "# distances and bearings of the spots\nlocator=\n"
  "\n[hub]\n# this spotter on the LAN (default: the host name). Other PCs can decode\n"
  "# bands of this radio: [radio] type=hub on them, and @THEIRNAME after a band\n"
  "# here (20m=14045500 cw,rtty @pc2) — this one receives it and passes the IQ on\n"
  "# (~4.6 Mb/s a band at 96 kHz). allow = who may connect as a worker\n"
  "#name=\nport=7380\n#allow=10.0.0.0/8,172.16.0.0/12,192.168.0.0/16,127.0.0.0/8,::1\n"
  "\n[peers]\n# other spotters' telnet feeds (host or host:port, comma separated):\n"
  "# their CQ spots go out on this feed under this call, duplicates dropped\n"
  "hosts=\n"
  "\n[status]\n# console table every N s (0 = off); web page port (0 = off)\n"
  "console_s=10\nhttp_port=8074\nhttps_port=8443\n"
  "\n[web]\n# who may change the settings from the web page (addresses or\n"
  "# networks, comma separated); everyone else sees them read-only\n"
  "settings_from=127.0.0.1,::1\n"
  "\n[visitors]\n# the web page's visitors from outside free_from (and everyone through a\n"
  "# proxy) sign in with their callsign before they see anything; a log of\n"
  "# the visits (call, address, how long, the frequencies watched on the\n"
  "# waterfall) in ~/.local/state/ionospotter/visitors.tsv, the refused\n"
  "# sign-ins in visitors-failed.tsv. free_from empty = the private networks\n"
  "login=true\nfree_from=\n"
  "\n[access]\n# how many windows of the page visitors from outside free_from may\n"
  "# hold (a manager and the LAN are not counted): per_ip from one address,\n"
  "# users in all, each for max_min minutes (0 = no limit) — busy_min while\n"
  "# all are taken and someone waits (the oldest goes first). 0 = no limit\n"
  "per_ip=1\nusers=20\nmax_min=0\nbusy_min=5\n"
  "\n[fastrx]\n# the fast receivers of IonoSpotter's bitstream with them (16 slots + 4\n"
  "# fast receivers): two antennas phased on the board, heard in rx.html with\n"
  "# little delay. access = who may tune one: manager, lan (the home network\n"
  "# and the manager) or visitors (anyone who may watch the waterfall)\n"
  "enabled=true\naccess=lan\n"
  "\n[share]\n# this PC as a Red Pitaya on the LAN (HPSDR Protocol 1, UDP 1024): other\n"
  "# programs — CW Skimmer Server, Thetis, SDR Console, another IonoSpotter —\n"
  "# find it as a board and get the IQ of the bands received here, each\n"
  "# client its own receivers; never a change to the radio (docs/SHARE.md).\n"
  "# bands = what is shared: empty = every band on every input it has; e.g.\n"
  "# \"20m, 40m:1, 80m:2, 10m:12\" (1 IN1, 2 IN2, 12 both); none = nothing.\n"
  "# default_input = the input (1 or 2) a program that cannot choose one gets\n"
  "# on a band shared on both. clients = streams at once (1-8), mbps = all of\n"
  "# them on the wire at most\n"
  "enabled=false\nbands=\ndefault_input=1\nclients=4\nmbps=200\n"
  "\n[ntp]\n# an NTP server for the home network, its time the long-wave transmitters'\n"
  "# (a band with time, docs/NTP.md): the averaged clock of the page Time\n"
  "# signals, never this computer's own. port 123 needs a right (the page says\n"
  "# how). path_us = what the way from the antenna's socket to this program\n"
  "# takes, in microseconds; empty = worked out from the receiver's filters\n"
  "enabled=false\nport=123\npath_us=\n"
  "\n[link]\n# the page in a browser and another web application in the same browser\n"
  "# exchange messages (window.postMessage, docs/LINK.md): the spots and the\n"
  "# spot clicked go out, a frequency to show comes in. origins = the\n"
  "# applications that may (each as the browser's address bar has it,\n"
  "# https://log.example.org or http://192.168.1.20:8080, separated by spaces;\n"
  "# * = any page — the spots then go to whatever page asks). app = an\n"
  "# application's address the page's header opens in its own window. Nothing\n"
  "# set: off.\n"
  "#origins=\n#app=\n"
  "\n[mqtt]\n# values from an MQTT broker in the web page's top bar, before \"telnet\"\n"
  "# (a temperature, a voltage …): broker = its address, host or host:port\n"
  "# (1883 when none); topic = what is subscribed to (+ and # allowed: the\n"
  "# newest message of any topic it matches); prefix = the words before the\n"
  "# value, suffix = after it (\"Shack 21.5 °C\"); topic2, prefix2, suffix2 = a\n"
  "# second value beside it (\"Shack 21.5 °C | Attic 4.2 °C\"). The payload is\n"
  "# shown as text, 32 characters at most, to everyone who sees the page.\n"
  "# MQTT 3.1.1, plain TCP, no user name or password; it only listens, it never\n"
  "# publishes\n"
  "enabled=false\n#broker=192.168.1.10\n#topic=shack/temperature\n#prefix=Shack\n#suffix=°C\n"
  "#topic2=attic/temperature\n#prefix2=Attic\n#suffix2=°C\n"
  "\n[aprsis]\n# an igate (off by default): what carries a position goes to APRS-IS —\n"
  "# OHF's OHFD beacons, balloons, weather and telemetry by their schema, OHF's\n"
  "# APRS stream (a TNC2 frame sent over OHF), JS8's @APRSIS GRID and CMD;\n"
  "# [feed] aprsis says which modes. Receive only: the path qAO,<call>. call =\n"
  "# the login (blank = [feed] call's base + -10, the custom for an igate);\n"
  "# server = host or host:port (rotate.aprs2.net:14580). The passcode is not\n"
  "# kept here: Settings → Spots out, or <state>/ionospotter/aprsis.pass\n"
  "enabled=false\n#call=\n#server=rotate.aprs2.net:14580\n"
  "\n[sondehub]\n# OHFD's balloons (schema 1, a live GPS fix) to SondeHub Amateur\n"
  "# (amateur.sondehub.org), under [feed] call; the station's place sent is the\n"
  "# centre of [station] locator's 4-character square. url = the API's (blank =\n"
  "# https://api.v2.sondehub.org/amateur/telemetry)\n"
  "enabled=false\n#url=\n"
  "\n[ohfd_org]\n# the OHFD Skimmer Directory (ohfd.org, NT7S): while OHFD's beacons are\n"
  "# scanned on a canonical dial, a heartbeat every 10 minutes lists this\n"
  "# station there as online, and every OHFD frame heard goes there as a spot\n"
  "# ([feed] ohfd_org=none: the heartbeat alone). Under [feed] call, the place\n"
  "# [station] locator's 4 characters. url = the directory (blank =\n"
  "# https://ohfd.org); web_url = this station's public https:// page, shown\n"
  "# there; rig, antenna = words shown there. The ownership token is not kept\n"
  "# here: Settings → Spots out, or <state>/ionospotter/ohfd_org.token\n"
  "enabled=false\n#url=\n#web_url=\n#rig=\n#antenna=\n"
  "\n[inbox]\n# messages to the station: what JS8 and OHF carry for a call watched here\n"
  "# — a JS8 message directed to it (or relayed, or left with another station\n"
  "# for it: > and MSG TO:), an OHF datagram, a link's chat or a file sent to\n"
  "# it — is kept in <state>/ionospotter/inbox.tsv, and the web page's header\n"
  "# says so to the local network and the manager (never to a visitor from\n"
  "# outside). calls = the calls watched, separated by spaces or commas: a\n"
  "# call in any form (OK1ABC is OK1ABC/P and OHF's OK1ABC-7 too); blank =\n"
  "# [feed] call (its base). groups = JS8 groups (@EMCOMM) and OHF names\n"
  "# (#NET) watched beside the calls, separated by spaces; 16 in all\n"
  "enabled=true\ncalls=\ngroups=\n"
  "\n[ncdxf]\n# the NCDXF / IARU beacons: eighteen transmitters around the world that take\n"
  "# turns on 14100, 18110, 21150, 24930 and 28200 kHz, each ten seconds every\n"
  "# three minutes. A band that holds one of these frequencies is watched there,\n"
  "# and Statistics shows how strong each beacon was. Nothing is spotted, and\n"
  "# nothing of it needs the internet (docs/NCDXF.md). list = true: NCDXF's\n"
  "# list of the beacons off the air is fetched from ncdxf.org once a day, only\n"
  "# to write \"off\" beside them\n"
  "enabled=true\nlist=false\n"
  "\n[server]\n# an IonoSpotter Panorama (docs/SERVER.md): this station's spots go to it\n"
  "# over one connection made from here (no public address needed) and show\n"
  "# there with every other station's. url = wss://host/up; without one the\n"
  "# project's Panorama, below. [feed] call is the station's name there.\n"
  "# waterfall = the Panorama's visitors may watch and\n"
  "# hear this waterfall through it — it passes them on, no address\n"
  "# of this PC is ever shown; how many at once is [access] users (the\n"
  "# Panorama takes it too); kbps = their bytes a second to it (0 = no cap;\n"
  "# Visitors → Access → Measure the connection fills it: 3/4 of the upload).\n"
  "# name = a word or two shown there.\n"
  "enabled=false\n#url=" SKIM_HD_SERVER_URL "\n#waterfall=false\n#kbps=0\n#name=\n"
  "\n[cpu]\n# the CPU's turbo (on / off) and its top frequency (max_mhz; 0 = the CPU's\n"
  "# own) — set at each start, left so; empty = left as they are. A hot PC\n"
  "# decodes as well a little slower. The switches are root's: once, as root,\n"
  "# Settings → System → CPU (or --install-service) gives this user the right\n"
  "#turbo=off\n#max_mhz=\n"
  "\n[voacap]\n# the VOACAP propagation prediction beside what is heard: a layer of the\n"
  "# web page's map and a day's wheel for each DXCC (needs the system's voacapl:\n"
  "# sudo apt install voacapl, and [station] locator). From every DXCC to this\n"
  "# station: their power (W) and antenna gain plus ours (dBi), our site's noise\n"
  "# (residential, rural, quiet, noisy, or -dBW at 3 MHz), the lowest take-off\n"
  "# angle, the SNR a CW signal needs (dB in 1 Hz); ssn empty = NOAA SWPC's\n"
  "# predicted sunspot number for the month (fetched once a month)\n"
  "enabled=true\n#power_w=100\n#gain_dbi=0\n#noise=residential\n#min_angle=3\n#req_snr=24\n#ssn=\n"
  "\n[thermal]\n# the thermal guard: while the hottest CPU sensor, averaged over\n"
  "# average_min minutes, is over limit_c now and for 3 of the last 5 minutes\n"
  "# (a dip under it does not start the count again), the band with the\n"
  "# fewest spots in the last 30 minutes is paused (CW and RTTY); 10 minutes\n"
  "# later the next, if it is still hot (one band always stays). A band comes\n"
  "# back once the mean has stayed under limit_c by what pausing it saved (5 C\n"
  "# at least) plus restore_margin_c for 20 minutes. limit_c empty = the\n"
  "# sensor's critical temperature - 15 C (85 C on most Intel CPUs), else 80.\n"
  "# A band paused probe_every_min minutes is tested: on for probe_min minutes\n"
  "# in place of the band with the fewest spots; with more spots a minute the\n"
  "# two change places, else each goes back (probe_every_min=0: never)\n"
  "enabled=false\nlimit_c=\n#average_min=5\n#restore_margin_c=3\n#probe_every_min=30\n#probe_min=5\n"
  "# the same for the Red Pitaya's FPGA (the agent's XADC reading, the board\n"
  "# managed): over fpga_limit_c the band with the fewest spots is paused and,\n"
  "# on IonoSpotter's own bitstream, its slots are off — whether enabled or\n"
  "# not (the Zynq is specified to 85 C). Empty = 82, 0 = off. A band comes\n"
  "# back once the mean has stayed under fpga_limit_c by what pausing it saved\n"
  "# (1 C at least: a band's slots are worth 1-1.5 C) plus\n"
  "# fpga_restore_margin_c for 20 minutes\n"
  "#fpga_limit_c=82\n#fpga_restore_margin_c=1\n"
  "\n[idle]\n# park the bands that spot nothing (not all are ever open at once): a band\n"
  "# that decodes without a single CW/RTTY spot for after_min minutes is off —\n"
  "# on IonoSpotter's own bitstream its slots too, so it costs neither this PC\n"
  "# nor the Red Pitaya; every probe_every_min minutes it is on for probe_min,\n"
  "# and stays on if it spotted. One band always stays on\n"
  "enabled=false\n#after_min=60\n#probe_every_min=30\n#probe_min=5\n"
  "\n[archive]\n# every spot ([feed] archive: its modes), kept in this directory: a gzip file a UTC\n"
  "# day, YYYYMMDD-spots.gz (zcat reads it), a tab-separated line a spot;\n"
  "# empty = off\ndir=\n"
  "\n[db]\n# every spot kept for good in a database (SQLite: spots.db), searchable on the\n"
  "# page; dir empty = the state directory's db/; keep_days 0 = for good. analysis:\n"
  "# beside it what the decoders knew of each spot, the config's history and what\n"
  "# changed while it ran (analysis.db), kept keep_analysis_days\n"
  "enabled=true\ndir=\n#keep_days=0\nanalysis=true\n#keep_analysis_days=365\n"
  "# the days older than pack_after_days are packed into blocks (~7× smaller,\n"
  "# still searched); 0 = never\n#pack_after_days=90\n"
  "# candidates: also what the decoders read but did not spot, and why (the\n"
  "# decoders' analysis; ~10× the spots, once a call, band and reason in 10 min)\n"
  "candidates=false\n"
  "\n[filter]\n# only the calls that match go anywhere — the feed, the RBN, the web page,\n"
  "# the statistics (empty = all pass): part of a call (any case), or with\n"
  "# regex=true a regular expression (any case), e.g. ^(OK|OL)|/P$\n"
  "call=\nregex=false\n"
  "# mycall=true drops this station's own call ([feed] call) and the calls\n"
  "# with up to mycall_diff changes against it, place by place (a letter\n"
  "# other, or missing from a cut call) — the busts of its own transmissions;\n"
  "# a call MASTER.SCP knows passes all the same\n"
  "mycall=false\nmycall_diff=2\n"
  "# bad calls, comma-separated, dropped the same way: a prefix (UA9 — every\n"
  "# call that starts with it) or a whole call (OK1ABC, also OK1ABC/P)\n"
  "bad=\n"
  "\n[rtty_palette]\n# the web page's RTTY palette over the waterfall (the browser only):\n"
  "# open_on_spot = a click on an RTTY spot opens it; bandwidth = the audio's\n"
  "# passband while it decodes (250-500 Hz); autotune centres a steady\n"
  "# mark/space pair once; afc follows it within afc_max_hz (10-180) at\n"
  "# afc_rate Hz a character (5-85); squelch_db 0 = off (1-10 dB over the\n"
  "# noise); usos = unshift on space; second_decoder is no longer read (the\n"
  "# palette\'s own settings switch DeepRTTY and the classic decoder);\n"
  "# clean = plain text instead of the time tape; sound = heard while decoding\n"
  "#open_on_spot=true\n#bandwidth=400\n#autotune=true\n#afc=true\n#afc_max_hz=60\n"
  "#afc_rate=60\n#reverse=false\n#usos=true\n#squelch_db=0\n"
  "#clean=true\n#sound=true\n"
  "\n[wspr]\n# WSPR decoded beside CW/RTTY: every WSPR-2 frequency (dial + 1400-1600 Hz)\n"
  "# inside a band received, each even minute (WSJT-X's wsprd, built in);\n"
  "# the stations heard in the last 24 h are on the web page (Statistics).\n"
  "# The spots go to WSPRnet (wsprnet.org) as [feed] wsprnet says.\n"
  "# deep=true: a deeper candidate search (wsprd -d: slower, a few more\n"
  "# decodes); subtract=false: one pass, decoded signals not subtracted (-s)\n"
  "enabled=false\ndeep=false\nsubtract=true\n"
  "\n[ft8]\n# FT8 and FT4 decoded beside CW/RTTY: every FT8/FT4 dial frequency inside a\n"
  "# band received, each cycle (15 s / 7.5 s), by WSJT-X's own decoders (built\n"
  "# in). Each station that sends (a CQ, a report, an RR73 …) is a spot on the\n"
  "# telnet feed at its own frequency, once a band and mode in 10 min ([feed]\n"
  "# telnet, pskreporter); hashed calls <...> never. depth 1-3 = WSJT-X's\n"
  "# Fast/Normal/Deep (3 costs much more CPU); lo_hz/hi_hz = the audio window\n"
  "# above the dial (lo 200-1000, hi 2000-4000); threads = decoders side by side\n"
  "# (0 = as many as the CPUs)\n"

  "# bands = the [bands] names whose dials are decoded (empty = every band), e.g. 40m, 20m\n"
  "enabled=false\nft8=true\nft4=true\ndepth=2\nlo_hz=200\nhi_hz=3500\nthreads=0\nbands=\n"
  "\n[js8]\n# JS8 decoded beside CW/RTTY: every JS8 dial frequency inside a band received,\n"
  "# in every submode at once (normal 15 s, fast 10 s, turbo 6 s, slow 30 s), by\n"
  "# JS8Call-improved's own decoder (built in). Each station that sends (a\n"
  "# heartbeat, a CQ, a directed frame) is a spot at its own frequency, once a\n"
  "# band in 10 min. JS8 has only a 12-bit CRC: a frame read with many errors\n"
  "# (quality under clean) is deep — its call reaches the telnet feed only once\n"
  "# confirmed (a second decode within 30 min, MASTER.SCP, or confirmed on JS8\n"
  "# in the last 90 days); the web page shows it at once ([feed] telnet,\n"
  "# pskreporter). serve=true keeps one decoder a dial running, so it combines\n"
  "# repeated frames across periods. bands = the [bands] names whose dials are\n"
  "# decoded (empty = all)\n"
  "enabled=false\nsubmodes=normal,fast,turbo,slow\nlo_hz=200\nhi_hz=3500\n"
  "threads=0\nbands=\nserve=true\nclean=0.80\n"
  "\n[ohf]\n# OHF (open-hf-2800, NT7S) decoded on its frequencies where a band's line\n"
  "# names ohf: bursts at the dial + 200-2800 Hz (2.8 kHz wide gears) and in\n"
  "# four 500 Hz slots. dials = USB-D dial frequencies (MHz, a trailing n = 500 Hz\n"
  "# only, d = the Deep-SNR beacons too; none = none); empty = every calling\n"
  "# frequency of open-hf-2800's band plans (US, UK, IARU R1-R3), 160 to 6 m -\n"
  "# 31 dials, each where a band's receiver takes it (Settings: a tick each).\n"
  "# deep = the Deep-SNR beacons (OHFD30/60/120, down to -28 dB, 2500-2700 Hz)\n"
  "# on the dials the band plans call them on (each narrow one, US 60 m 2 and 4)\n"
  "# Each station heard is a spot (what it sent and how big, never what);\n"
  "# save=true keeps what was sent - texts and the files of links heard - in the\n"
  "# state dir (ohf/), for the manager, keep_days and max_mb at most\n"
  "dials=\nnarrow=true\ndeep=true\nsave=true\nkeep_days=90\nmax_mb=1000\n"
  "\n[update]\n# once a day a look at the releases on GitHub (ok1hra/ionospotter):\n"
  "# auto = a newer version is downloaded, checked (sha256, a trial run on\n"
  "# this config) and swapped in for the running AppImage at hour_utc, the old\n"
  "# one kept as <file>.prev; notify = only shown on the web page; off = never\n"
  "# asked. Only a release AppImage updates itself; a development build reports.\n"
  "mode=auto\nhour_utc=3\n"
  "\n[record]\n# raw IQ of these bands (cf32 + .meta for ionospotter-replay) while\n"
  "# decoding; ~0.8 MB/s per band at 96 kHz; start_utc=HH:MM or empty = at once\n"
  "bands=\nminutes=10\ndir=/var/tmp/ionospotter-iq\nstart_utc=\n"
  "\n[datalog]\n# for analysis and development, beside the IQ or without it: a directory\n"
  "# a start under dir with what the decoders saw and decided — what: meta\n"
  "# (the config, the status a minute), words (CW v4 / DeepRTTY words), trace\n"
  "# (the evidence extractor's decisions), tap (the text extractors' input),\n"
  "# decodes, spots, rbn (the RBN's telnet feed under [feed] call; rbn= its\n"
  "# host:port list), phase (a band on both antennas: its combiner every 10 s\n"
  "# and each event); empty = all. when_full: the disk under dir 80 %% full —\n"
  "# stop = keep nothing more until it is under 78 %%; delete = delete the\n"
  "# oldest start directories (never the running one), then stop when none is left\n"
  "enabled=false\ndir=/var/tmp/ionospotter-data\nwhat=\nrbn=\nwhen_full=stop\n";

gboolean skim_hd_config_write_default(const char *path, const char *radios, GError **error) {
  char *dir = g_path_get_dirname(path);
  g_mkdir_with_parents(dir, 0755);
  g_free(dir);
  char *text = g_strdup_printf(DEFAULT_CONFIG, radios ? radios : "");
  const gboolean ok = g_file_set_contents(path, text, -1, error);
  g_free(text);
  return ok;
}

void skim_hd_config_clear(SkimHdConfig *cfg) {
  g_free(cfg->path);
  g_strfreev(cfg->hosts);
  g_free(cfg->host_ppm);
  g_free(cfg->hosts_text);
  g_free(cfg->rp_b_host);
  g_free(cfg->rp_in_name[0]);
  g_free(cfg->rp_in_name[1]);
  g_free(cfg->rp_board);
  g_free(cfg->feed_call);
  g_free(cfg->feed_address);
  g_free(cfg->page_banner_text);
  g_free(cfg->page_offline_text);
  g_free(cfg->mqtt_broker);
  g_free(cfg->aprsis_call);
  g_free(cfg->aprsis_server);
  g_free(cfg->sondehub_url);
  g_free(cfg->ohfd_url);
  g_free(cfg->ohfd_web_url);
  g_free(cfg->ohfd_rig);
  g_free(cfg->ohfd_antenna);
  g_strfreev(cfg->inbox_calls);
  g_strfreev(cfg->inbox_groups);
  for (guint i = 0; i < G_N_ELEMENTS(cfg->mqtt_topic); i++) {
    g_free(cfg->mqtt_topic[i]);
    g_free(cfg->mqtt_prefix[i]);
    g_free(cfg->mqtt_suffix[i]);
  }
  g_strfreev(cfg->link_origins);
  g_free(cfg->link_app);
  g_free(cfg->server_url);
  g_free(cfg->server_name);
  g_free(cfg->rbn_name);
  g_free(cfg->rbn_qth);
  g_free(cfg->rbn_level);
  g_free(cfg->rbn_ft_host);
  g_strfreev(cfg->settings_from);
  g_strfreev(cfg->visitors_free);
  g_strfreev(cfg->peers);
  g_free(cfg->hub_name);
  g_strfreev(cfg->hub_allow);
  g_strfreev(cfg->rec_bands);
  g_free(cfg->rec_dir);
  g_free(cfg->https_cert);
  g_free(cfg->https_key);
  g_free(cfg->datalog_dir);
  g_strfreev(cfg->datalog_rbn);
  g_free(cfg->archive_dir);
  g_free(cfg->archive_where);
  g_free(cfg->db_dir);
  g_free(cfg->filter_call);
  g_free(cfg->filter_up);
  g_free(cfg->filter_bad);
  g_strfreev(cfg->filter_bad_pfx);
  g_strfreev(cfg->filter_bad_name);
  g_strfreev(cfg->good_calls);
  g_free(cfg->wspr_call);
  g_free(cfg->wspr_upload_url);
  g_free(cfg->ft8_call);
  g_strfreev(cfg->ft8_bands);
  g_free(cfg->ft8_pskr_host);
  g_strfreev(cfg->js8_bands);
  g_free(cfg->ohf_dials);
  if (cfg->filter_re) { g_regex_unref(cfg->filter_re); }
  memset(cfg, 0, sizeof(*cfg));
}

/* Position by position: each place where the two differ counts one, and so
 * does each letter one of them lacks at the end (a cut call) — the letters
 * keep their places, so a call read backwards differs in all of them. */
guint skim_hd_call_distance(const char *a, const char *b) {
  const gsize n = strlen(a), m = strlen(b);
  guint d = 0;
  for (gsize i = 0; i < MAX(n, m); i++) {
    d += i >= n || i >= m || g_ascii_toupper(a[i]) != g_ascii_toupper(b[i]);
  }
  return d;
}

/* The own call's filter: the call, or any of its /-parts (OK1HRA/P, F/OK1HRA),
 * within mycall_diff changes of the own call's base (its longest part). */
static gboolean (*call_known)(const char *call);

void skim_hd_config_set_known(gboolean (*known)(const char *call)) { call_known = known; }

/* Is the call one of the own call's busts? The own call itself (or with a
 * /part: OK1HRA/P) always; a call a few changes off it only while the known
 * calls (MASTER.SCP) do not have it — a real neighbour passes. */
static gboolean near_mycall(const SkimHdConfig *cfg, const char *call) {
  char **mine = g_strsplit(cfg->feed_call, "/", -1);
  const char *base = mine[0];
  for (char **p = mine; *p; p++) {
    if (strlen(*p) > strlen(base)) { base = *p; }
  }
  guint d = skim_hd_call_distance(call, base);
  const char *closest = call;
  char **parts = g_strsplit(call, "/", -1);
  for (char **p = parts; *p; p++) {
    const guint dp = strlen(*p) >= 3 ? skim_hd_call_distance(*p, base) : G_MAXUINT;
    if (dp < d) { d = dp; closest = *p; }
  }
  gboolean bust = d <= cfg->filter_mycall_diff;
  if (bust && d > 0 && call_known && (call_known(call) || call_known(closest))) { bust = FALSE; }
  g_strfreev(parts);
  g_strfreev(mine);
  return bust;
}

gboolean skim_hd_config_filter_on(const SkimHdConfig *cfg) {
  return cfg->filter_call || cfg->filter_bad || (cfg->filter_mycall && cfg->feed_call && cfg->feed_call[0]);
}

/* A bad call: it starts with one of the prefixes, one of its /-parts is one
 * of them (a whole call: OK1ABC drops DL/OK1ABC too), or its DXCC's name
 * holds one of the names. */
static gboolean bad_call(const SkimHdConfig *cfg, const char *call) {
  char *up = g_ascii_strup(call, -1);
  gboolean bad = FALSE;
  if (cfg->filter_bad_pfx) {
    char **parts = g_strsplit(up, "/", -1);
    for (char **b = cfg->filter_bad_pfx; *b && !bad; b++) {
      bad = g_str_has_prefix(up, *b);
      for (char **p = parts; *p && !bad; p++) { bad = strcmp(*p, *b) == 0; }
    }
    g_strfreev(parts);
  }
  for (char **n = cfg->filter_bad_name; n && *n && !bad; n++) { bad = skim_hd_dxcc_name_has(up, *n); }
  g_free(up);
  return bad;
}

char *skim_hd_config_aprsis_call(const SkimHdConfig *cfg) {
  if (cfg->aprsis_call && *cfg->aprsis_call) { return g_strdup(cfg->aprsis_call); }
  if (!cfg->feed_call || !*cfg->feed_call) { return NULL; }
  /* the base: up to its -SSID or a /part (OK1ABC-1, OK1ABC/P → OK1ABC) */
  char *b = g_ascii_strup(cfg->feed_call, -1);
  b[strcspn(b, "-/")] = 0;
  char *c = g_strdup_printf("%s-10", b), ok[16];
  g_free(b);
  if (!skim_igate_aprs_call(c, ok, sizeof ok)) {
    g_free(c);
    return NULL;
  }
  g_free(c);
  return g_strdup(ok);
}

char *skim_hd_config_aprsis_pass_path(void) {
  return g_build_filename(g_get_user_state_dir(), "ionospotter", "aprsis.pass", NULL);
}

char *skim_hd_config_ohfd_token_path(void) {
  return g_build_filename(g_get_user_state_dir(), "ionospotter", "ohfd_org.token", NULL);
}

gboolean skim_hd_config_call_pass(const SkimHdConfig *cfg, const char *call) {
  if (cfg->filter_mycall && cfg->feed_call && cfg->feed_call[0] && near_mycall(cfg, call)) {
    return FALSE;
  }
  if (cfg->filter_bad && bad_call(cfg, call)) { return FALSE; }
  if (cfg->filter_re) { return g_regex_match(cfg->filter_re, call, 0, NULL); }
  if (!cfg->filter_up) { return TRUE; }
  char *up = g_ascii_strup(call, -1);
  const gboolean ok = strstr(up, cfg->filter_up) != NULL;
  g_free(up);
  return ok;
}

/* callev.h's preset names, here too: the config is built without the engine
 * (its gates link config.c alone) */
static gboolean ev_preset_of(const char *s, SkimCallevPreset *out) {
  static const struct { const char *name; SkimCallevPreset p; } T[] = {
    { "fast", SKIM_CALLEV_FAST }, { "balanced", SKIM_CALLEV_BALANCED }, { "strict", SKIM_CALLEV_STRICT },
    { "v2", SKIM_CALLEV_V2 }, { "gated", SKIM_CALLEV_GATED },
    { "learned", SKIM_CALLEV_LEARNED },
  };
  for (guint i = 0; i < G_N_ELEMENTS(T); i++) {
    if (g_ascii_strcasecmp(s, T[i].name) == 0) { *out = T[i].p; return TRUE; }
  }
  return FALSE;
}

static gboolean bad(GError **error, const char *path, const char *fmt, ...) G_GNUC_PRINTF(3, 4);
static gboolean bad(GError **error, const char *path, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char *msg = g_strdup_vprintf(fmt, ap);
  va_end(ap);
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "%s: %s", path, msg);
  g_free(msg);
  return FALSE;
}

/* [inbox] calls or groups: entries separated by spaces, commas or
 * semicolons, each as skim_hd_inbox_call_ok takes it (upper-cased, once);
 * groups only "@GROUP" / "#NAME". Blank = *out NULL. */
static gboolean inbox_list(GKeyFile *kf, const char *key, gboolean groups, char ***out, const char *path,
                           GError **error) {
  char *v = g_key_file_get_string(kf, "inbox", key, NULL);
  if (!v || !*g_strstrip(v)) {
    g_free(v);
    return TRUE;
  }
  char **parts = g_strsplit_set(v, ", \t;", -1);
  GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
  const char *wrong = NULL;
  for (char **p = parts; *p && !wrong; p++) {
    char ok[32];
    if (!**p) { continue; }
    if (!skim_hd_inbox_call_ok(*p, ok, sizeof ok) || (groups && ok[0] != '@' && ok[0] != '#')) {
      wrong = *p;
      break;
    }
    gboolean dup = FALSE;
    for (guint i = 0; i < a->len && !dup; i++) { dup = !strcmp(a->pdata[i], ok); }
    if (!dup) { g_ptr_array_add(a, g_strdup(ok)); }
  }
  gboolean r = TRUE;
  if (wrong) {
    r = groups ? bad(error, path, "[inbox] groups: \"%s\" is not a JS8 group (@EMCOMM) or an OHF name (#NET)", wrong)
               : bad(error, path, "[inbox] calls: \"%s\" is not a call (OK1ABC, OK1ABC/P), a JS8 group (@EMCOMM) "
                     "or an OHF name (#NET)", wrong);
  } else if (a->len > SKIM_HD_INBOX_CALLS) {
    r = bad(error, path, "[inbox] %s: %u at most", key, SKIM_HD_INBOX_CALLS);
  } else if (a->len) {
    g_ptr_array_set_free_func(a, NULL);
    g_ptr_array_add(a, NULL);
    *out = (char **)g_ptr_array_free(a, FALSE);
    a = NULL;
  }
  if (a) { g_ptr_array_unref(a); }
  g_strfreev(parts);
  g_free(v);
  return r;
}

const char *const SKIM_HD_TO_KEY[SKIM_HD_TO_N] = { "telnet", "rbn", "pskreporter", "wsprnet", "archive",
                                                   "server", "aprsis", "sondehub", "ohfd_org" };
/* the telnet feed and the archive take every mode; the RBN's port CW and
 * RTTY (FT8/FT4 too since 2026-12-20, below); PSK Reporter FT8, FT4
 * and JS8 (as WSJT-X and JS8Call report); WSPRnet WSPR */
/* PSK Reporter takes any ADIF mode from an automatic receiver (pskdev.html:
 * "One of the ADIF values for MODE or SUBMODE"; it asks for panoramic RTTY
 * decoders by name) — CW, RTTY and WSPR too since 2026-11-30 (Dan), its
 * default stays FT8/FT4/JS8 */
/* The RBN takes FT8 and FT4 only through the Aggregator's FT# tab, as WSJT-X's
 * UDP messages (wsjtx_udp.h; Dan, 2026-12-20: "ano, udělej FT8/FT4 do RBN") —
 * off by default: they go to WSJT-X's own port 2237 and up on the
 * Aggregator's PC, where JTAlert or GridTracker may listen while its FT#
 * sources are not ticked; one ticks them there and here */
/* OHF goes as open-hf-2800's own reporter sends it since v0.5.3 (modes
 * OHF2800 / OHF500) — on by default (Dan, 2026-12-18). JTTY is no ADIF mode
 * yet, but PSK Reporter takes and shows it (its map had 16 JTTY reports in
 * a day from other receivers, 2026-12-20) — mode "JTTY", on by default
 * (Dan, 2026-12-20: "přidej JTTY do pskreporteru") */
/* APRS-IS takes what carries a position or an APRS frame of its own — OHF's
 * OHFD frames and APRS stream, JS8's @APRSIS GRID / CMD; SondeHub OHFD's
 * balloons (igate.h; Dan, 2026-12-23) */
const guint SKIM_HD_TO_CAN[SKIM_HD_TO_N] = {
  SKIM_HD_R_ALL, SKIM_HD_R_CW | SKIM_HD_R_RTTY | SKIM_HD_R_FT8 | SKIM_HD_R_FT4, SKIM_HD_R_ALL,
  SKIM_HD_R_WSPR, SKIM_HD_R_ALL, SKIM_HD_R_ALL, SKIM_HD_R_OHF | SKIM_HD_R_JS8, SKIM_HD_R_OHF, SKIM_HD_R_OHF,
};
const char *const SKIM_HD_R_NAME[8] = { "CW", "RTTY", "FT8", "FT4", "JS8", "WSPR", "JTTY", "OHF" };

guint skim_hd_mode_bit(const char *mode) {
  for (guint k = 0; mode && k < G_N_ELEMENTS(SKIM_HD_R_NAME); k++) {
    if (g_ascii_strcasecmp(mode, SKIM_HD_R_NAME[k]) == 0) { return 1u << k; }
  }
  return 0;
}

char *skim_hd_route_modes(guint bits) {
  GString *s = g_string_new(NULL);
  for (guint k = 0; k < G_N_ELEMENTS(SKIM_HD_R_NAME); k++) {
    if (bits & (1u << k)) { g_string_append_printf(s, "%s%s", s->len ? "," : "", SKIM_HD_R_NAME[k]); }
  }
  return g_string_free(s, FALSE);
}

/* The project's Panorama at an address of before: remoteqth.com:8443, typed in
 * by the stations that shared first, and the preset of 0.21.0, the name of
 * now with that port. Whatever its path. */
gboolean skim_hd_server_url_was(const char *url) {
  static const char *const HOST[] = { "remoteqth.com", "www.remoteqth.com", "ionospotter.remoteqth.com" };
  GUri *u = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
  gboolean was = FALSE;
  for (guint i = 0; u && g_uri_get_host(u) && g_uri_get_port(u) == 8443 && i < G_N_ELEMENTS(HOST); i++) {
    was = was || g_ascii_strcasecmp(g_uri_get_host(u), HOST[i]) == 0;
  }
  if (u) { g_uri_unref(u); }
  return was;
}

/* A key with a value: present and not blank. A blank value ("port=", what the
 * web form sends for an empty field) is the default, as if the key were absent. */
static gboolean given(GKeyFile *kf, const char *group, const char *key, GError **unused) {
  (void)unused;
  char *v = g_key_file_get_value(kf, group, key, NULL);
  const gboolean ok = v && *g_strstrip(v);
  g_free(v);
  return ok;
}

/* A boolean key: dflt when absent or blank, an error when it is no boolean. */
static gboolean opt_bool(GKeyFile *kf, const char *group, const char *key, gboolean dflt,
                         gboolean *out, const char *path, GError **error) {
  *out = dflt;
  if (!given(kf, group, key, NULL)) { return TRUE; }
  GError *e = NULL;
  *out = g_key_file_get_boolean(kf, group, key, &e);
  if (e) {
    g_clear_error(&e);
    return bad(error, path, "[%s] %s: true or false", group, key);
  }
  return TRUE;
}

/* A number key: dflt when absent or blank, an error outside lo–hi or when it
 * is no number (whole: no fraction allowed). */
static gboolean opt_num(GKeyFile *kf, const char *group, const char *key, double dflt, double lo,
                        double hi, gboolean whole, double *out, const char *path, GError **error) {
  *out = dflt;
  char *v = g_key_file_get_value(kf, group, key, NULL);
  if (!v || !g_strstrip(v)[0]) {
    g_free(v);
    return TRUE;
  }
  char *end = NULL;
  const double x = g_ascii_strtod(v, &end);
  const gboolean ok = end != v && !*end && x >= lo && x <= hi && (!whole || x == (double)(gint64)x);
  g_free(v);
  if (!ok) {
    return bad(error, path, whole ? "[%s] %s: a whole number, %g to %g" : "[%s] %s: %g to %g",
               group, key, lo, hi);
  }
  *out = x;
  return TRUE;
}

static gboolean engine_of(const char *s, SkimCwEngine *out) {
  if (g_strcmp0(s, "v3") == 0 || g_strcmp0(s, "v3.1") == 0) { *out = SKIM_CW_ENGINE_V3; return TRUE; }
  if (g_strcmp0(s, "v2") == 0) { *out = SKIM_CW_ENGINE_V2; return TRUE; }
  if (g_strcmp0(s, "deepcw") == 0) { *out = SKIM_CW_ENGINE_DEEPCW; return TRUE; }
  if (g_strcmp0(s, "v1") == 0) { *out = SKIM_CW_ENGINE_V1; return TRUE; }
  if (g_strcmp0(s, "v4") == 0) { *out = SKIM_CW_ENGINE_V4; return TRUE; }
  return FALSE;
}

/* The phased bands' modes (combiner.h's SkimPhaseMode, its names) — here,
 * so that config.c needs only the header: several gates build it alone. */
static const char *const PHASE_MODES[] = { "mvdr", "mrc", "fixed", "a", "b", "auto" };
G_STATIC_ASSERT(SKIM_PHASE_MVDR == 0 && SKIM_PHASE_MRC == 1 && SKIM_PHASE_FIXED == 2 &&
                SKIM_PHASE_A == 3 && SKIM_PHASE_B == 4 && SKIM_PHASE_AUTO == 5);

static gboolean phase_mode_parse(const char *t, SkimPhaseMode *out) {
  for (guint i = 0; t && i < G_N_ELEMENTS(PHASE_MODES); i++) {
    if (g_ascii_strcasecmp(t, PHASE_MODES[i]) == 0) {
      *out = (SkimPhaseMode)i;
      return TRUE;
    }
  }
  return FALSE;
}

static const char *phase_mode_name(SkimPhaseMode m) {
  return (guint)m < G_N_ELEMENTS(PHASE_MODES) ? PHASE_MODES[m] : "?";
}

static gboolean rtty_engine_of(const char *s, SkimRttyEngine *out) {
  if (g_strcmp0(s, "classic") == 0) { *out = SKIM_RTTY_ENGINE_CLASSIC; return TRUE; }
  if (g_strcmp0(s, "deep") == 0) { *out = SKIM_RTTY_ENGINE_DEEP; return TRUE; }
  return FALSE;
}

SkimRttyEngine skim_hd_band_rtty_engine(const SkimHdConfig *h, const SkimHdBand *b) {
  return b->rtty_named ? b->rtty_engine : h->rtty_engine;
}

static const char *engine_name(SkimCwEngine e) {
  return e == SKIM_CW_ENGINE_DEEPCW ? "deepcw" : e == SKIM_CW_ENGINE_V1 ? "v1"
         : e == SKIM_CW_ENGINE_V3 ? "v3" : e == SKIM_CW_ENGINE_V4 ? "v4" : "v2";
}

char *skim_hd_band_modes(const SkimHdBand *b, SkimCwEngine dflt) {
  GString *s = g_string_new(NULL);
  if (b->cw) {
    g_string_append(s, "cw");
    if (b->cw_engine != dflt) { g_string_append_printf(s, ":%s", engine_name(b->cw_engine)); }
  }
  if (b->rtty) {
    g_string_append_printf(s, "%srtty", s->len ? "," : "");
    if (b->rtty_named) {
      g_string_append(s, b->rtty_engine == SKIM_RTTY_ENGINE_DEEP ? ":deep" : ":classic");
    }
  }
  if (b->ft8) { g_string_append_printf(s, "%sft8", s->len ? "," : ""); }
  if (b->ft4) { g_string_append_printf(s, "%sft4", s->len ? "," : ""); }
  if (b->js8) { g_string_append_printf(s, "%sjs8", s->len ? "," : ""); }
  if (b->wspr) { g_string_append_printf(s, "%swspr", s->len ? "," : ""); }
  if (b->jtty) { g_string_append_printf(s, "%sjtty", s->len ? "," : ""); }
  if (b->ohf) { g_string_append_printf(s, "%sohf", s->len ? "," : ""); }
  if (b->time) { g_string_append_printf(s, "%stime", s->len ? "," : ""); }
  if (!s->len) { g_string_append(s, "none"); }
  if (b->off) { g_string_append(s, ",off"); }
  if (b->worker[0]) { g_string_append_printf(s, " @%s", b->worker); }
  if (b->phased && b->same_ip) {
    if (b->ip) { g_string_append(s, " ip=b"); }
    g_string_append(s, " in=12");
  } else if (b->phased) {
    g_string_append(s, " ip=ab");
  } else {
    if (b->ip) { g_string_append(s, " ip=b"); }
    if (b->input) { g_string_append(s, " in=2"); }
  }
  if (b->own_rate) { g_string_append_printf(s, " rate=%u", b->own_rate / 1000); }
  if (b->phase_mode >= 0) {
    g_string_append_printf(s, " phase=%s", phase_mode_name((SkimPhaseMode)b->phase_mode));
  }
  return g_string_free(s, FALSE);
}

const char *const SKIM_HD_MODE_KEY[SKIM_HD_SCHED_N] = { "", "cw", "rtty", "ft8", "ft4", "js8", "wspr" };

gboolean skim_hd_band_time_only(const SkimHdBand *b) {
  return b->time && !b->cw && !b->rtty && !b->ft8 && !b->ft4 && !b->js8 && !b->wspr && !b->jtty && !b->ohf;
}

guint skim_hd_band_mode_bits(const SkimHdBand *b) {
  return (b->cw ? 1u << SKIM_HD_M_CW : 0) | (b->rtty ? 1u << SKIM_HD_M_RTTY : 0) |
         (b->ft8 ? 1u << SKIM_HD_M_FT8 : 0) | (b->ft4 ? 1u << SKIM_HD_M_FT4 : 0) |
         (b->js8 ? 1u << SKIM_HD_M_JS8 : 0) | (b->wspr ? 1u << SKIM_HD_M_WSPR : 0);
}

gboolean skim_hd_config_sun(const SkimHdConfig *c, gint64 t, int *rise, int *set) {
  if (!c->sun_known) {
    *rise = 360;
    *set = 1080;
    return FALSE;
  }
  skim_sun_times(t, c->sun_lat, c->sun_lon, rise, set);
  return TRUE;
}

int skim_hd_config_rot_at(const SkimHdConfig *c, gint64 t) {
  return c->rot_on ? skim_rot_at(c->rot, c->nrot, t, c->sun_lat, c->sun_lon) : -1;
}

gint64 skim_hd_config_rot_next(const SkimHdConfig *c, gint64 t, int *next) {
  return c->rot_on ? skim_rot_next(c->rot, c->nrot, t, c->sun_lat, c->sun_lon, next) : 0;
}

guint skim_hd_band_sched_off(const SkimHdBand *b, int m, int rise, int set) {
  const guint modes = skim_hd_band_mode_bits(b);
  guint off = 0;
  if (!skim_sched_on(&b->sched[SKIM_HD_SCHED_BAND], m, rise, set)) { off = (1u << SKIM_HD_SCHED_N) - 1; }
  for (guint k = SKIM_HD_M_CW; k < SKIM_HD_SCHED_N; k++) {
    if ((modes & (1u << k)) && !skim_sched_on(&b->sched[k], m, rise, set)) { off |= 1u << k; }
  }
  off &= modes | 1u;
  if (modes && (off & modes) == modes) { off |= 1u; }   /* nothing left on: the band off */
  return off;
}

char *skim_hd_config_set_phase(const char *text, gsize len, const char *band, gint mode,
                               double gain_db, double phase_deg, const double mem[3][2],
                               GError **error) {
  GKeyFile *kf = g_key_file_new();
  if (!g_key_file_load_from_data(kf, text, len, G_KEY_FILE_KEEP_COMMENTS, error)) {
    g_key_file_free(kf);
    return NULL;
  }
  char *line = g_key_file_get_value(kf, "bands", band, NULL);
  if (!line) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "no [bands] line %s", band);
    g_key_file_free(kf);
    return NULL;
  }
  /* the line again without a phase= of before (the mode is [phase] mode's) */
  GString *nl = g_string_new(NULL);
  char **tok = g_strsplit_set(line, " \t", -1);
  for (char **t = tok; *t; t++) {
    if (!**t) { continue; }
    char **sub = g_strsplit(*t, ",", -1);   /* "cw,ip=ab,phase=x" too */
    GString *keep = g_string_new(NULL);
    for (char **u = sub; *u; u++) {
      if (!g_str_has_prefix(*u, "phase=") && **u) {
        g_string_append_printf(keep, "%s%s", keep->len ? "," : "", *u);
      }
    }
    if (keep->len) { g_string_append_printf(nl, "%s%s", nl->len ? " " : "", keep->str); }
    g_string_free(keep, TRUE);
    g_strfreev(sub);
  }
  g_strfreev(tok);
  (void)mode;          /* the mode is [phase] mode's (2026-12-05): an old phase= goes */
  g_key_file_set_value(kf, "bands", band, nl->str);
  g_string_free(nl, TRUE);
  g_free(line);
  char *grp = g_strdup_printf("phase.%s", band);
  char num[G_ASCII_DTOSTR_BUF_SIZE];
  g_key_file_set_value(kf, grp, "fixed_gain_db", g_ascii_formatd(num, sizeof(num), "%.2f", gain_db));
  g_key_file_set_value(kf, grp, "fixed_phase_deg", g_ascii_formatd(num, sizeof(num), "%.1f", phase_deg));
  for (guint k = 0; k < 3; k++) {
    char key[4] = { 'm', (char)('1' + k), 0 };
    if (mem && !isnan(mem[k][0]) && !isnan(mem[k][1])) {
      char a[G_ASCII_DTOSTR_BUF_SIZE], b[G_ASCII_DTOSTR_BUF_SIZE];
      char *v = g_strdup_printf("%s,%s", g_ascii_formatd(a, sizeof(a), "%.2f", mem[k][0]),
                                g_ascii_formatd(b, sizeof(b), "%.1f", mem[k][1]));
      g_key_file_set_value(kf, grp, key, v);
      g_free(v);
    } else {
      g_key_file_remove_key(kf, grp, key, NULL);
    }
  }
  g_free(grp);
  char *out = g_key_file_to_data(kf, NULL, NULL);
  g_key_file_free(kf);
  return out;
}

/* Is name in list (NULL = every name)? */
static gboolean name_listed(char **list, const char *name) {
  if (!list) { return TRUE; }
  for (char **x = list; *x; x++) {
    if (strcmp(*x, name) == 0) { return TRUE; }
  }
  return FALSE;
}

/* "<centre Hz> [mode,mode…]" */
static gboolean band_parse(SkimHdBand *b, const char *name, const char *value,
                           SkimCwEngine dflt, const char *path, GError **error) {
  g_strlcpy(b->name, name, sizeof(b->name));
  b->phase_mode = -1;
  b->fixed_gain_db = b->fixed_phase_deg = NAN;
  for (guint k = 0; k < 3; k++) { b->mem[k][0] = b->mem[k][1] = NAN; }
  char *v = g_strstrip(g_strdup(value));
  char *end = NULL;
  b->centre_hz = g_ascii_strtod(v, &end);
  if (end == v || b->centre_hz < SKIM_HD_CENTRE_MIN_HZ || b->centre_hz > 62000000 ||
      (*end && !g_ascii_isspace(*end))) {
    g_free(v);
    return bad(error, path, "band %s=%s: not a centre in Hz", name, value);
  }
  char *modes = g_strstrip(end);
  gboolean ok = TRUE;
  if (!*modes) {
    b->cw = TRUE;
    b->cw_engine = dflt;
  } else {
    char **m = g_strsplit_set(modes, ", \t", -1);
    for (char **q = m; *q && ok; q++) {
      char *t = g_strstrip(*q);
      if (!*t) { continue; }
      if (t[0] == '@') {
        gboolean name_ok = t[1] && strlen(t + 1) < sizeof(b->worker);
        for (const char *x = t + 1; *x && name_ok; x++) {
          name_ok = g_ascii_isalnum(*x) || *x == '-' || *x == '_' || *x == '.';
        }
        if (!name_ok) {
          ok = bad(error, path, "band %s: worker \"%s\" (@name: letters, digits, - _ .)",
                   name, t);
        } else {
          g_strlcpy(b->worker, t + 1, sizeof(b->worker));
        }
      } else if (g_strcmp0(t, "cw") == 0) {
        b->cw = TRUE;
        b->cw_engine = dflt;
      } else if (g_str_has_prefix(t, "cw:") && engine_of(t + 3, &b->cw_engine)) {
        b->cw = TRUE;
      } else if (g_strcmp0(t, "rtty") == 0) {
        b->rtty = TRUE;
        b->rtty_named = FALSE;
      } else if (g_str_has_prefix(t, "rtty:") && rtty_engine_of(t + 5, &b->rtty_engine)) {
        b->rtty = b->rtty_named = TRUE;
      } else if (g_strcmp0(t, "ft8") == 0) {
        b->ft8 = b->digi_named = TRUE;
      } else if (g_strcmp0(t, "ft4") == 0) {
        b->ft4 = b->digi_named = TRUE;
      } else if (g_strcmp0(t, "js8") == 0) {
        b->js8 = b->digi_named = TRUE;
      } else if (g_strcmp0(t, "wspr") == 0) {
        b->wspr = b->digi_named = TRUE;
      } else if (g_strcmp0(t, "jtty") == 0) {
        b->jtty = b->digi_named = TRUE;
      } else if (g_strcmp0(t, "ohf") == 0) {
        b->ohf = b->digi_named = TRUE;
      } else if (g_strcmp0(t, "time") == 0) {
        b->time = b->digi_named = TRUE;
      } else if (g_strcmp0(t, "none") == 0) {
        b->digi_named = TRUE;                   /* nothing decoded: the matrix's empty row */
      } else if (g_strcmp0(t, "off") == 0) {
        b->off = TRUE;
      } else if (g_strcmp0(t, "ip=a") == 0 || g_strcmp0(t, "ip=b") == 0) {
        b->ip = t[3] == 'b';
        if (!b->same_ip) { b->phased = FALSE; }
      } else if (g_strcmp0(t, "ip=ab") == 0) {
        if (b->same_ip) {
          ok = bad(error, path, "band %s: ip=ab or in=12, not both", name);
        }
        b->ip = 0;
        b->phased = TRUE;
      } else if (g_strcmp0(t, "in=12") == 0) {
        if (b->phased && !b->same_ip) {
          ok = bad(error, path, "band %s: ip=ab or in=12, not both", name);
        }
        b->phased = TRUE;
        b->same_ip = TRUE;
        b->input = 0;
      } else if (g_strcmp0(t, "in=1") == 0 || g_strcmp0(t, "in=2") == 0) {
        b->input = t[3] == '2';
      } else if (g_str_has_prefix(t, "rate=")) {
        /* its own rate ([rp] stream=skrs): 48 | 96 | 192 | 384 (kHz) or in Hz */
        char *end = NULL;
        guint64 r = g_ascii_strtoull(t + 5, &end, 10);
        if (end && (*end == 'k' || *end == 'K')) { end++; }
        if (r && r < 1000) { r *= 1000; }
        if (!end || *end || (r != 48000 && r != 96000 && r != 192000 && r != 384000)) {
          ok = bad(error, path, "band %s: %s (rate=48, 96, 192 or 384)", name, t);
        } else {
          b->own_rate = (guint)r;
        }
      } else if (g_str_has_prefix(t, "utc=")) {
        /* received only in this UTC window (HHMM-HHMM or HH-HH; across
         * midnight too) — the band's schedule, as [schedule] <band>= (Dan,
         * 2026-11-27); outside it the band is paused and on the skimmer's
         * bitstream its slots are off */
        const char *v = t + 4;
        const gsize l = strlen(v);
        const gboolean shape = (l == 9 && v[4] == '-') || (l == 5 && v[2] == '-');
        if (!shape || !skim_sched_parse(v, &b->sched[SKIM_HD_SCHED_BAND], NULL) ||
            b->sched[SKIM_HD_SCHED_BAND].w[0].from.min == b->sched[SKIM_HD_SCHED_BAND].w[0].to.min) {
          memset(&b->sched[SKIM_HD_SCHED_BAND], 0, sizeof b->sched[0]);
          ok = bad(error, path, "band %s: %s (utc=HHMM-HHMM or HH-HH, two different times)", name, t);
        }
      } else if (g_str_has_prefix(t, "phase=")) {
        /* the band's own mode is gone (Dan, 2026-12-05: 80 m stayed MVDR
         * from a Save in the phasing panel while [phase] mode said MRC): every
         * phased band runs [phase] mode; an old phase= is read and dropped —
         * the page writes the line again without it */
        SkimPhaseMode pm;
        if (!phase_mode_parse(t + 6, &pm)) {
          ok = bad(error, path, "band %s: %s (phase=auto, mvdr, mrc, fixed, a or b)", name, t);
        }
      } else {
        ok = bad(error, path, "band %s: mode \"%s\" (cw, cw:v3, cw:v4, cw:v2, cw:deepcw, rtty, ft8, "
                 "ft4, js8, wspr, jtty, ohf, time, none, off, "
                 "@worker, ip=a|b|ab, in=1|2, rate=…, phase=…, utc=…)", name, t);
      }
    }
    g_strfreev(m);
    /* the time signals are measured against each other and this PC's clock,
     * where the radio is; on both antennas (in=12, ip=ab) each antenna is
     * decoded alone, never their sum (docs/TIMESIGNALS.md) */
    if (ok && b->time && b->worker[0]) {
      ok = bad(error, path, "band %s: time (the time signals) is decoded on the PC with the radio — no @%s", name, b->worker);
    }
    if (ok && !b->cw && !b->rtty && !b->digi_named) {   /* "off" / "@x" / ip= alone: CW */
      b->cw = TRUE;
      b->cw_engine = dflt;
    }
  }
  g_free(v);
  return ok;
}

/* A positive value, or the file's 0 meaning "off" (-1); absent = 0 (the
 * pipeline's default). */
static double opt_secs(GKeyFile *kf, const char *key) {
  if (!given(kf, "feed", key, NULL)) { return 0; }
  const double v = g_key_file_get_double(kf, "feed", key, NULL);
  return v > 0 ? v : -1;
}

/* [share] (p1share.h): after [bands] — each name a band received, each
 * input one it is received on. A worker shares nothing (its IQ is its
 * hub's), so its own [share] is not held to the hub's bands. */
static gboolean parse_share(SkimHdConfig *h, GKeyFile *kf, const char *path, GError **error) {
  if (!opt_bool(kf, "share", "enabled", FALSE, &h->share, path, error)) { return FALSE; }
  double di = 1, cl = 4, mb = 200;
  if (!opt_num(kf, "share", "default_input", 1, 1, 2, TRUE, &di, path, error) ||
      !opt_num(kf, "share", "clients", 4, 1, 8, TRUE, &cl, path, error) ||
      !opt_num(kf, "share", "mbps", 200, 1, 10000, FALSE, &mb, path, error)) {
    return FALSE;
  }
  h->share_default_input = (guint)di - 1;
  h->share_clients = (guint)cl;
  h->share_mbps = mb;
  /* the inputs each band is received on: bit 0 IN1, bit 1 IN2 */
  guint8 has[SKIM_HD_MAX_BANDS];
  for (guint i = 0; i < h->nb; i++) {
    has[i] = h->band[i].phased ? 3 : (guint8)(1u << (h->band[i].input ? 1 : 0));
  }
  char *v = g_key_file_get_value(kf, "share", "bands", NULL);
  if (v) { g_strstrip(v); }
  if (!v || !v[0]) {                             /* every band, every input it has   */
    for (guint i = 0; i < h->nb; i++) { h->share_in[i] = has[i]; }
    g_free(v);
    return TRUE;
  }
  if (!g_ascii_strcasecmp(v, "none")) {
    g_free(v);
    return TRUE;
  }
  if (h->source == SKIM_HD_SOURCE_HUB) {         /* a worker: its hub's bands         */
    g_free(v);
    return TRUE;
  }
  gboolean ok = TRUE;
  char **tok = g_strsplit_set(v, ", \t", -1);
  for (char **x = tok; ok && *x; x++) {
    if (!**x) { continue; }
    char *name = *x, *colon = strrchr(name, ':');
    guint8 want = 0;
    if (colon) {
      *colon = '\0';
      const char *in = colon + 1;
      if (!strcmp(in, "1")) { want = 1; }
      else if (!strcmp(in, "2")) { want = 2; }
      else if (!strcmp(in, "12") || !strcmp(in, "21")) { want = 3; }
      else {
        ok = bad(error, path, "[share] bands: %s:%s — the inputs are 1, 2 or 12", name, in);
        break;
      }
    }
    gint found = -1;
    for (guint i = 0; i < h->nb && found < 0; i++) {
      if (!strcmp(h->band[i].name, name)) { found = (gint)i; }
    }
    if (found < 0) {
      gboolean listed = FALSE;                   /* a band switched off: not now     */
      for (guint i = 0; i < h->nlisted && !listed; i++) { listed = !strcmp(h->listed[i].name, name); }
      if (!listed) { ok = bad(error, path, "[share] bands: \"%s\" is no band received ([bands])", name); }
      continue;
    }
    if (!want) { want = has[found]; }
    if (want & ~has[found]) {
      ok = bad(error, path, "[share] bands: %s has no IN%u here (received on %s)", name,
               (want & ~has[found]) & 1 ? 1u : 2u, has[found] == 1 ? "IN1" : "IN2");
      break;
    }
    h->share_in[found] |= want;
  }
  g_strfreev(tok);
  g_free(v);
  return ok;
}

/* [rotation]: enabled (on once there are sets) and its sets, in file order;
 * the bands they name in `bands` (each to g_strfreev), resolved with [bands].
 * Off, its sets are only kept: what they ask of the station is not checked. */
static gboolean parse_rotation(SkimHdConfig *h, GKeyFile *kf, char **bands[SKIM_ROT_MAX], const char *path,
                               GError **error) {
  gboolean on = TRUE;
  if (!opt_bool(kf, "rotation", "enabled", TRUE, &on, path, error)) { return FALSE; }
  gsize n = 0;
  char **keys = g_key_file_get_keys(kf, "rotation", &n, NULL);
  gboolean ok = TRUE;
  guint weekend = 0;
  for (gsize i = 0; keys && i < n && ok; i++) {
    if (strcmp(keys[i], "enabled") == 0) { continue; }
    if (h->nrot == SKIM_ROT_MAX) {
      ok = bad(error, path, "[rotation] %s: %d sets at most", keys[i], SKIM_ROT_MAX);
      break;
    }
    SkimRotSet *s = &h->rot[h->nrot];
    char *v = g_key_file_get_value(kf, "rotation", keys[i], NULL), *why = NULL;
    if (!skim_rot_parse(keys[i], v, s, &bands[h->nrot], &why)) {
      ok = bad(error, path, "[rotation] %s: %s", keys[i], why);
    } else {
      h->nrot++;                                   /* its bands are freed with the others */
      if (on && s->start.ref != SKIM_SCHED_UTC && !h->sun_known) {
        ok = bad(error, path, "[rotation] %s: sunrise and sunset need the station's place — [station] locator", keys[i]);
      }
      weekend += s->weekend;
      for (guint k = 0; on && ok && k + 1 < h->nrot; k++) {
        const SkimRotSet *o = &h->rot[k];
        if (o->weekend == s->weekend && o->start.ref == s->start.ref && o->start.min == s->start.min) {
          ok = bad(error, path, "[rotation] %s and %s start at the same time", o->name, s->name);
        }
      }
    }
    g_free(why);
    g_free(v);
  }
  g_strfreev(keys);
  if (ok && on && weekend && weekend == h->nrot) {
    ok = bad(error, path, "[rotation]: every set is a weekend one — none for Monday to Friday");
  }
  h->rot_on = ok && on && h->nrot > 0;
  return ok;
}

static gboolean parse(SkimHdConfig *h, GKeyFile *kf, GError **error) {
  const char *path = h->path;
  char *type = g_key_file_get_string(kf, "radio", "type", NULL);
  if (type) { g_strstrip(type); }
  if (!type || !type[0] || g_strcmp0(type, "hpsdr-p1") == 0) {
    h->source = SKIM_HD_SOURCE_HPSDR_P1;
  } else if (g_strcmp0(type, "mock") == 0) {
    h->source = SKIM_HD_SOURCE_MOCK;
  } else if (g_strcmp0(type, "hub") == 0) {
    h->source = SKIM_HD_SOURCE_HUB;
  } else {
    bad(error, path, "[radio] type \"%s\" (hpsdr-p1, mock or hub)", type);
    g_free(type);
    return FALSE;
  }
  g_free(type);
  h->ppm = given(kf, "radio", "clock_ppm", NULL)
               ? g_key_file_get_double(kf, "radio", "clock_ppm", NULL) : 0;
  /* host[@ppm], …: each radio has its own sampling clock; "auto" = every
   * radio a broadcast discovery finds (none given = auto) */
  char *hv = g_key_file_get_string(kf, "radio", "host", NULL);
  GPtrArray *hl = g_ptr_array_new_with_free_func(g_free);
  GArray *pl = g_array_new(FALSE, FALSE, sizeof(double));
  char **parts = g_strsplit_set(hv ? hv : "", ",; \t", -1);
  gboolean ok = TRUE;
  for (char **q = parts; *q && ok; q++) {
    if (!**q) { continue; }
    char *at = strchr(*q, '@');
    double ppm = h->ppm;
    if (at) {
      char *end = NULL;
      ppm = g_ascii_strtod(at + 1, &end);
      if (end == at + 1 || *end || at == *q) {
        ok = bad(error, path, "[radio] host \"%s\" (host or host@ppm)", *q);
        break;
      }
      *at = '\0';
    }
    if (g_ascii_strcasecmp(*q, SKIM_HD_HOST_AUTO) == 0) {
      if (at) {
        ok = bad(error, path, "[radio] host \"auto@…\": auto takes clock_ppm; "
                 "give a radio its own as ADDRESS@ppm");
        break;
      }
      g_ptr_array_add(hl, g_strdup(SKIM_HD_HOST_AUTO));
    } else {
      g_ptr_array_add(hl, g_strdup(*q));
    }
    g_array_append_val(pl, ppm);
  }
  g_strfreev(parts);
  g_free(hv);
  if (ok && hl->len == 0) {
    g_ptr_array_add(hl, g_strdup(SKIM_HD_HOST_AUTO));
    g_array_append_val(pl, h->ppm);
  }
  g_ptr_array_add(hl, NULL);
  g_ptr_array_set_free_func(hl, NULL);
  h->hosts = (char **)g_ptr_array_free(hl, FALSE);
  h->host_ppm = (double *)g_array_free(pl, FALSE);
  if (!ok) { return FALSE; }
  h->hosts_text = g_strjoinv(", ", h->hosts);
  h->rate = 96000;
  if (given(kf, "radio", "rate", NULL)) {
    h->rate = (guint)g_key_file_get_integer(kf, "radio", "rate", NULL);
  }
  if (h->rate != 48000 && h->rate != 96000 && h->rate != 192000 && h->rate != 384000) {
    return bad(error, path, "rate %u (48000, 96000, 192000 or 384000)", h->rate);
  }
  char *rpm = g_key_file_get_string(kf, "rp", "mode", NULL);
  if (rpm) { g_strstrip(rpm); }
  if (rpm && rpm[0] && strcmp(rpm, "p1") != 0 && strcmp(rpm, "extended") != 0) {
    bad(error, path, "[rp] mode \"%s\" (p1 or extended)", rpm);
    g_free(rpm);
    return FALSE;
  }
  h->rp_split = rpm && strcmp(rpm, "extended") == 0;
  g_free(rpm);
  char *rps = g_key_file_get_string(kf, "rp", "stream", NULL);
  if (rps) { g_strstrip(rps); }
  if (rps && rps[0] && strcmp(rps, "p1") != 0 && strcmp(rps, "skrs") != 0 && strcmp(rps, "skrs-fast") != 0) {
    bad(error, path, "[rp] stream \"%s\" (p1, skrs or skrs-fast)", rps);
    g_free(rps);
    return FALSE;
  }
  /* skrs-fast: SKRS from the bitstream's fast variant (16 slots + 4 fast
   * receivers, docs/FASTRX.md) — a stream as skrs; Install puts that .bit */
  h->rp_skrs = rps && (strcmp(rps, "skrs") == 0 || strcmp(rps, "skrs-fast") == 0);
  h->rp_fast = rps && strcmp(rps, "skrs-fast") == 0;
  g_free(rps);
  /* a worker's bands, and a fragment the hub reads back ([cluster]): each
   * at its own rate= when the hub receives it at another (several bands of
   * several rates — the hub's own bitstream, its second IP) */
  const gboolean hub_rates = h->source == SKIM_HD_SOURCE_HUB || g_key_file_has_group(kf, "cluster");
  if (h->rp_skrs && h->rp_split) {
    return bad(error, path, "[rp] stream=skrs takes each band's input from its in=1|2 — "
               "mode=extended is the stock bitstream's two IPs");
  }
  if (h->rp_skrs && h->source != SKIM_HD_SOURCE_HPSDR_P1) {
    return bad(error, path, "[rp] stream=skrs is a Red Pitaya's (type=hpsdr-p1)");
  }
  /* [rp] board: which board it is (docs/BOARDS.md) — blank or auto = what
   * the probe or the agent finds; a key = the manager's word, and the
   * bands are counted against that board's slots and IPs */
  {
    char *bd = g_key_file_get_string(kf, "rp", "board", NULL);
    if (bd) { g_strstrip(bd); }
    if (bd && bd[0] && g_ascii_strcasecmp(bd, "auto") != 0) {
      const SkBoard *sb = sk_board_by_key(bd);
      if (!sb) {
        bad(error, path, "[rp] board \"%s\" (auto, 122-16, 125-14, 125-14-z20 or trx-duo)", bd);
        g_free(bd);
        return FALSE;
      }
      h->rp_board = bd;
      if (h->rp_fast && !sb->bit_fast) {
        return bad(error, path, "[rp] stream=skrs-fast: IonoSpotter's bitstream has no fast variant "
                   "for the %s — stream=skrs", sb->name);
      }
    } else {
      g_free(bd);
    }
  }
  /* [rp] auto_update (2026-12-30, Dan): the board's agent follows this program */
  if (!opt_bool(kf, "rp", "auto_update", TRUE, &h->rp_auto_update, path, error)) { return FALSE; }
  /* [rp] fs_dbm: the input's full scale (the S-meter's 0 dBFS), blank = the board's */
  h->rp_fs_dbm = NAN;
  if (given(kf, "rp", "fs_dbm", NULL)) {
    if (!opt_num(kf, "rp", "fs_dbm", 10.0, -30, 30, FALSE, &h->rp_fs_dbm, path, error)) {
      return FALSE;
    }
  }
  char *bh = g_key_file_get_string(kf, "rp", "b_host", NULL);
  if (bh) { g_strstrip(bh); }
  if (bh && bh[0]) {
    if (bh[0] == '-' || strpbrk(bh, " \t,@")) {
      bad(error, path, "[rp] b_host \"%s\": one address", bh);
      g_free(bh);
      return FALSE;
    }
    h->rp_b_host = bh;
  } else {
    g_free(bh);
  }
  /* [rp] in1_name, in2_name: what the user calls the antenna on each input */
  for (int k = 0; k < 2; k++) {
    char key[16];
    g_snprintf(key, sizeof(key), "in%d_name", k + 1);
    char *nm = g_key_file_get_string(kf, "rp", key, NULL);
    if (nm) { g_strstrip(nm); }
    if (nm && nm[0]) {
      gboolean clean = g_utf8_validate(nm, -1, NULL) && g_utf8_strlen(nm, -1) <= 24;
      for (const char *c = nm; clean && *c; c++) { clean = (guchar)*c >= 0x20 && *c != 0x7f; }
      if (!clean) {
        bad(error, path, "[rp] %s: at most 24 characters, one line", key);
        g_free(nm);
        return FALSE;
      }
      h->rp_in_name[k] = nm;
    } else {
      g_free(nm);
    }
  }
  /* [phase] */
  {
    char *pm = g_key_file_get_string(kf, "phase", "mode", NULL);
    g_strstrip(pm ? pm : (pm = g_strdup("")));
    /* Auto by default (Dan, 2026-12-05, after MRC the day before —
     * "priorita MVDR, MRC (default)"): MRC, and a null only where a group's
     * noise is one source for a while (combiner.h); a file that names a
     * mode keeps it */
    SkimPhaseMode m = SKIM_PHASE_AUTO;
    if (*pm && !phase_mode_parse(pm, &m)) {
      bad(error, path, "[phase] mode \"%s\": auto, mvdr, mrc, fixed, a or b", pm);
      g_free(pm);
      return FALSE;
    }
    g_free(pm);
    h->phase_mode = (gint)m;
    h->phase_layer2 = given(kf, "phase", "layer2", NULL)
                          ? g_key_file_get_boolean(kf, "phase", "layer2", NULL) : TRUE;
    /* FT8/FT4 on a band on both antennas (ft8.h): the combination alone, as
     * every other mode; … its reference antenna from the window measured by
     * itself; … and each antenna decoded beside it, the messages merged */
    char *pd = g_key_file_get_string(kf, "phase", "digital", NULL);
    g_strstrip(pd ? pd : (pd = g_strdup("")));
    static const char *const PD[] = { "combined", "window", "merged" };
    h->phase_digital = 0;
    gboolean pd_ok = !*pd;
    for (guint k = 0; k < G_N_ELEMENTS(PD) && !pd_ok; k++) {
      if (g_ascii_strcasecmp(pd, PD[k]) == 0) {
        h->phase_digital = (gint)k;
        pd_ok = TRUE;
      }
    }
    if (!pd_ok) {
      bad(error, path, "[phase] digital \"%s\": combined, window or merged", pd);
      g_free(pd);
      return FALSE;
    }
    g_free(pd);
    /* WSPR and JTTY merged too (Dan, 2026-12-09): each antenna decoded
     * beside the combination on a band on both antennas, the decodes once —
     * three times those decoders' CPU there; [phase] digital leaves them on
     * the combination */
    if (!opt_bool(kf, "phase", "merged_wspr", FALSE, &h->phase_merged_wspr, path, error) ||
        !opt_bool(kf, "phase", "merged_jtty", FALSE, &h->phase_merged_jtty, path, error) ||
        !opt_bool(kf, "phase", "merged_ohf", FALSE, &h->phase_merged_ohf, path, error)) {
      return FALSE;
    }
    if (!opt_num(kf, "phase", "tc_s", 1.0, 0.1, 30, FALSE, &h->phase_tc_s, path, error) ||
        !opt_num(kf, "phase", "gate_db", 6.0, 1, 30, FALSE, &h->phase_gate_db, path, error) ||
        !opt_num(kf, "phase", "fixed_gain_db", 0.0, -40, 40, FALSE, &h->phase_fixed_gain_db, path,
                 error) ||
        !opt_num(kf, "phase", "fixed_phase_deg", 0.0, -360, 360, FALSE, &h->phase_fixed_phase_deg,
                 path, error)) {
      return FALSE;
    }
  }
  h->rp_b_rate = h->rate;
  if (given(kf, "rp", "b_rate", NULL)) {
    h->rp_b_rate = (guint)g_key_file_get_integer(kf, "rp", "b_rate", NULL);
  }
  if (h->rp_b_rate != 48000 && h->rp_b_rate != 96000 && h->rp_b_rate != 192000 &&
      h->rp_b_rate != 384000) {
    return bad(error, path, "[rp] b_rate %u (48000, 96000, 192000 or 384000)", h->rp_b_rate);
  }

  char *eng = g_key_file_get_string(kf, "decode", "engine", NULL);
  if (eng) { g_strstrip(eng); }
  h->engine = SKIM_CW_ENGINE_V4;             /* v4.1 DeepCW since 2026-12-11 (Dan): v3.1 before */
  if (eng && eng[0] && !engine_of(eng, &h->engine)) {
    bad(error, path, "[decode] engine \"%s\" (v3, v4, v2 or deepcw)", eng);
    g_free(eng);
    return FALSE;
  }
  g_free(eng);
  {
    char *re = g_key_file_get_string(kf, "decode", "rtty_engine", NULL);
    if (re) { g_strstrip(re); }
    h->rtty_engine = SKIM_RTTY_ENGINE_CLASSIC;
    if (re && re[0] && !rtty_engine_of(re, &h->rtty_engine)) {
      bad(error, path, "[decode] rtty_engine \"%s\" (classic or deep)", re);
      g_free(re);
      return FALSE;
    }
    g_free(re);
    if (!opt_num(kf, "decode", "rtty_deep_hop", 8, 4, 10.5, FALSE, &h->rtty_deep_hop, path, error)) {
      return FALSE;
    }
  }
  h->decode_log = given(kf, "decode", "log", NULL) &&
                  g_key_file_get_boolean(kf, "decode", "log", NULL);
  if (!opt_bool(kf, "decode", "suppress_cw_on_rtty", FALSE, &h->suppress_cw_on_rtty, path,
                error)) {
    return FALSE;
  }
  {
    double sp, mi;
    if (!opt_bool(kf, "decode", "rtty_adaptive", FALSE, &h->rtty_adaptive, path, error) ||
        !opt_num(kf, "decode", "rtty_adaptive_spots", 100, 0, 100000, TRUE, &sp, path, error) ||
        !opt_num(kf, "decode", "rtty_adaptive_minutes", 2, 1, 30, TRUE, &mi, path, error)) {
      return FALSE;
    }
    h->rtty_adaptive_spots = (guint)sp;
    h->rtty_adaptive_minutes = (guint)mi;
  }
  {
    double w;
    if (!opt_num(kf, "decode", "v4_workers", 0, 0, 64, TRUE, &w, path, error) ||
        !opt_bool(kf, "decode", "v4_guard", TRUE, &h->v4_guard, path, error)) {
      return FALSE;
    }
    h->v4_workers = (guint)w;
    if (!opt_num(kf, "decode", "engine_threads", 0, 0, 64, TRUE, &w, path, error)) {
      return FALSE;
    }
    h->engine_threads = (guint)w;
  }
  {
    char *ex = g_key_file_get_string(kf, "decode", "extractor", NULL);
    h->ev = TRUE;
    /* v2 unless said (2026-12-23, Dan: "Výchozí v2 všude"; strict from
     * 2026-12-13, with v2 and the Gated Rule its shadows) */
    h->ev_preset = SKIM_CALLEV_V2;
    if (ex) { g_strstrip(ex); }
    /* "current" (the text extractor) left the choices on 2026-12-04 (Dan):
     * off a contest it spots callers (held 9 %) and busts (7 %); a config
     * that still names it gets the default (v2). SKIM_EXTRACT=current
     * keeps it for the benches. */
    if (ex && ex[0] && g_ascii_strcasecmp(ex, "current") != 0) {
      if (!ev_preset_of(ex, &h->ev_preset)) {
        bad(error, path, "[decode] extractor \"%s\" (fast, balanced, strict, v2, gated or learned)", ex);
        g_free(ex);
        return FALSE;
      }
    }
    g_free(ex);
  }
  {
    /* the shadow extractor (2026-12-11, Dan): its spots only compared */
    char *ex = g_key_file_get_string(kf, "decode", "extractor_shadow", NULL);
    /* strict unless said — v2 while strict is the one in use — "none" = none
     * (2026-12-23, Dan; v2 from 2026-12-13, while strict was the default) */
    h->ev_shadow = FALSE;
    h->ev_shadow_preset = h->ev_preset == SKIM_CALLEV_STRICT ? SKIM_CALLEV_V2 : SKIM_CALLEV_STRICT;
    if (ex) { g_strstrip(ex); }
    if (!ex || g_ascii_strcasecmp(ex, "none") != 0) {
      if (ex && ex[0] && !ev_preset_of(ex, &h->ev_shadow_preset)) {
        bad(error, path, "[decode] extractor_shadow \"%s\" (fast, balanced, strict, v2, gated, learned or empty)", ex);
        g_free(ex);
        return FALSE;
      }
      h->ev_shadow = h->ev_shadow_preset != h->ev_preset;   /* the same one twice compares nothing */
    }
    g_free(ex);
  }
  {
    /* … and a second shadow beside it (2026-12-13, Dan: "budou dva 1 a 2"):
     * none where it names the one in use or the first shadow's */
    char *ex = g_key_file_get_string(kf, "decode", "extractor_shadow2", NULL);
    /* the Gated Rule unless said, "none" = none (2026-12-13, Dan) */
    h->ev_shadow2 = FALSE;
    h->ev_shadow2_preset = SKIM_CALLEV_GATED;
    if (ex) { g_strstrip(ex); }
    if (!ex || g_ascii_strcasecmp(ex, "none") != 0) {
      if (ex && ex[0] && !ev_preset_of(ex, &h->ev_shadow2_preset)) {
        bad(error, path, "[decode] extractor_shadow2 \"%s\" (fast, balanced, strict, v2, gated, learned or empty)", ex);
        g_free(ex);
        return FALSE;
      }
      h->ev_shadow2 = h->ev_shadow2_preset != h->ev_preset &&
                      !(h->ev_shadow && h->ev_shadow2_preset == h->ev_shadow_preset);
    }
    g_free(ex);
  }
  {
    /* DeepRTTY's spots: the evidence extractor, balanced unless said (JARTS
     * 40 m against RBN: held 4.0 % against the text extractor's 28.6 —
     * docs/EXTRACTOR.md, RTTY), or the text one ("current") */
    char *ex = g_key_file_get_string(kf, "decode", "rtty_extractor", NULL);
    h->rtty_ev = TRUE;
    h->rtty_ev_preset = SKIM_CALLEV_BALANCED;
    if (ex) { g_strstrip(ex); }
    if (ex && g_ascii_strcasecmp(ex, "current") == 0) {
      h->rtty_ev = FALSE;
    } else if (ex && ex[0]) {
      if (!ev_preset_of(ex, &h->rtty_ev_preset) || h->rtty_ev_preset == SKIM_CALLEV_V2 ||
          h->rtty_ev_preset == SKIM_CALLEV_GATED || h->rtty_ev_preset == SKIM_CALLEV_LEARNED) {
        bad(error, path, "[decode] rtty_extractor \"%s\" (fast, balanced, strict or current)", ex);
        g_free(ex);
        return FALSE;
      }
      h->rtty_ev = TRUE;
    }
    g_free(ex);
  }
  {
    /* DeepRTTY's shadow extractor (2026-12-12, Dan): as extractor_shadow,
     * on the RTTY words; nothing to compare with the text extractor. v2 is
     * refused as in rtty_extractor: skim_callev_new_rtty runs it as balanced
     * until an RTTY v2 is tuned (on the recorded RTTY contests) */
    char *ex = g_key_file_get_string(kf, "decode", "rtty_extractor_shadow", NULL);
    h->rtty_ev_shadow = FALSE;
    h->rtty_ev_shadow_preset = SKIM_CALLEV_BALANCED;
    if (ex) { g_strstrip(ex); }
    if (ex && ex[0] && g_ascii_strcasecmp(ex, "none") != 0) {
      if (!ev_preset_of(ex, &h->rtty_ev_shadow_preset) || h->rtty_ev_shadow_preset == SKIM_CALLEV_V2 ||
          h->rtty_ev_shadow_preset == SKIM_CALLEV_GATED || h->rtty_ev_shadow_preset == SKIM_CALLEV_LEARNED) {
        bad(error, path, "[decode] rtty_extractor_shadow \"%s\" (fast, balanced, strict or empty)", ex);
        g_free(ex);
        return FALSE;
      }
      h->rtty_ev_shadow = h->rtty_ev && h->rtty_ev_shadow_preset != h->rtty_ev_preset;
    }
    g_free(ex);
  }

  h->feed_call = g_key_file_get_string(kf, "feed", "call", NULL);
  if (h->feed_call) {                          /* a call is in capitals: DX de OK1ABC-# */
    g_strstrip(h->feed_call);
    for (char *x = h->feed_call; *x; x++) { *x = g_ascii_toupper(*x); }
  }
  h->feed_port = given(kf, "feed", "port", NULL)
                     ? g_key_file_get_integer(kf, "feed", "port", NULL) : 7300;
  h->feed_min_score = given(kf, "feed", "min_score", NULL)
                          ? g_key_file_get_double(kf, "feed", "min_score", NULL) : 0;
  h->feed_min_hearings = given(kf, "feed", "min_hearings", NULL)
      ? (guint)MAX(1, g_key_file_get_integer(kf, "feed", "min_hearings", NULL)) : 0;
  h->feed_settle_s = opt_secs(kf, "settle_s");               /* 0 = off      */
  h->feed_settle_nodict_s = opt_secs(kf, "settle_nodict_s"); /* 0 = settle_s */
  h->feed_fresh_s = opt_secs(kf, "fresh_s");                 /* 0 = off      */
  h->feed_fold_s = opt_secs(kf, "fold_s");                   /* 0 = off      */
  h->feed_learn = given(kf, "feed", "learn", NULL) &&
                  g_key_file_get_boolean(kf, "feed", "learn", NULL);
  if (!opt_bool(kf, "feed", "rtty", TRUE, &h->feed_rtty, path, error)) { return FALSE; }
  /* gate=, gate_mode= (the learned feed gate, gone 2026-12-24) are left
   * alone in a file that has them: read by nobody, no error */
  /* address: what the page header offers as the telnet feed — host:port,
   * or a telnet://, http:// or https:// URL; printable, no spaces/quotes */
  char *addr = g_key_file_get_string(kf, "feed", "address", NULL);
  if (addr && g_strstrip(addr)[0]) {
    gboolean ok = strlen(addr) <= 120;
    for (const char *x = addr; ok && *x; x++) {
      ok = g_ascii_isgraph(*x) && !strchr("\"'<>\\`", *x);
    }
    const char *sch = strstr(addr, "://");
    if (ok && sch) {
      ok = g_ascii_strncasecmp(addr, "telnet://", 9) == 0 ||
           g_ascii_strncasecmp(addr, "http://", 7) == 0 ||
           g_ascii_strncasecmp(addr, "https://", 8) == 0;
    }
    if (!ok) {
      g_free(addr);
      return bad(error, path, "[feed] address: host:port, or a telnet://, http:// or https:// "
                 "URL (no spaces or quotes, 120 characters at most)");
    }
    h->feed_address = addr;
  } else {
    g_free(addr);
  }
  /* [link] (docs/LINK.md): the origins the page's link answers, the
   * application it offers to open */
  char *lapp = g_key_file_get_string(kf, "link", "app", NULL);
  if (lapp && g_strstrip(lapp)[0]) {
    char *o = strlen(lapp) <= 200 ? skim_hd_config_origin(lapp, TRUE) : NULL;
    gboolean ok = o != NULL;
    for (const char *x = lapp; ok && *x; x++) { ok = g_ascii_isgraph(*x) && !strchr("\"'<>\\`", *x); }
    g_free(o);
    if (!ok) {
      g_free(lapp);
      return bad(error, path, "[link] app: an http:// or https:// address (no spaces or quotes, 200 "
                 "characters at most)");
    }
    h->link_app = lapp;
  } else {
    g_free(lapp);
  }
  char *lor = g_key_file_get_string(kf, "link", "origins", NULL);
  if (lor && g_strstrip(lor)[0]) {
    char **each = g_strsplit_set(lor, " ,;\t", -1);
    GPtrArray *list = g_ptr_array_new_with_free_func(g_free);
    for (char **e = each; *e; e++) {
      if (!**e) { continue; }
      char *o = strcmp(*e, "*") == 0 ? g_strdup("*") : skim_hd_config_origin(*e, FALSE);
      if (!o || list->len >= 32) {
        if (o) {
          bad(error, path, "[link] origins: 32 at most");
        } else {
          bad(error, path, "[link] origins \"%s\": an application's origin as the browser's address bar has "
              "it — http://host or https://host:port, nothing after it — or *", *e);
        }
        g_free(o);
        g_ptr_array_unref(list);
        g_strfreev(each);
        g_free(lor);
        return FALSE;
      }
      gboolean dup = FALSE;
      for (guint i = 0; i < list->len && !dup; i++) { dup = strcmp(g_ptr_array_index(list, i), o) == 0; }
      if (dup) { g_free(o); } else { g_ptr_array_add(list, o); }
    }
    g_strfreev(each);
    if (list->len) {
      g_ptr_array_add(list, NULL);
      h->link_origins = (char **)g_ptr_array_free(list, FALSE);
    } else {
      g_ptr_array_unref(list);
    }
  }
  g_free(lor);
  /* [server] (docs/SERVER.md): the IonoSpotter Server this station's
   * spots go to: url, or the preset SKIM_HD_SERVER_URL. Without [feed] call
   * it stays off and the log and the page say why. */
  if (!opt_bool(kf, "server", "enabled", FALSE, &h->server_on, path, error) ||
      !opt_bool(kf, "server", "waterfall", FALSE, &h->server_waterfall, path, error)) {
    return FALSE;
  }
  if (given(kf, "server", "url", NULL)) {
    char *u = g_strstrip(g_key_file_get_string(kf, "server", "url", NULL));
    GUri *uri = g_uri_parse(u, G_URI_FLAGS_NONE, NULL);
    const char *sch = uri ? g_uri_get_scheme(uri) : NULL;
    const gboolean ok_u = uri && sch && (g_ascii_strcasecmp(sch, "wss") == 0 || g_ascii_strcasecmp(sch, "ws") == 0) &&
                          g_uri_get_host(uri) && g_uri_get_host(uri)[0] && strlen(u) <= 200 &&
                          !strpbrk(u, " \"'<>");
    if (uri) { g_uri_unref(uri); }
    if (!ok_u) {
      g_free(u);
      return bad(error, path, "[server] url: wss://host/up (the Panorama's address as its manager gives it)");
    }
    h->server_url_given = TRUE;
    h->server_url_was = skim_hd_server_url_was(u);
    if (h->server_url_was) { g_free(u); } else { h->server_url = u; }
  }
  if (!h->server_url) { h->server_url = g_strdup(SKIM_HD_SERVER_URL); }
  {
    /* viewers (1-8 until 2026-12-09) is read and dropped: how many watch at
     * once is [access] users, from the connection's measured upload, and the
     * server takes that number too (docs/SERVER.md) */
    double kb = 0;
    if (!opt_num(kf, "server", "kbps", 0, 0, 100000, TRUE, &kb, path, error)) {
      return FALSE;
    }
    h->server_kbps = (guint)kb;
  }
  if (given(kf, "server", "name", NULL)) {
    char *n = g_strstrip(g_key_file_get_string(kf, "server", "name", NULL));
    if (g_utf8_strlen(n, -1) > 40 || !g_utf8_validate(n, -1, NULL)) {
      g_free(n);
      return bad(error, path, "[server] name: 40 characters at most");
    }
    h->server_name = n;
  }
  /* [page] banner_text: the words over the page's picture (Dan, 2026-11-30)
   * — for everyone, the sign-in too; text, 600 characters at most, lines
   * kept, no other control characters (the page shows it as text) */
  /* [page] offline_text (Dan, 2026-12-08): the manager's words on the
   * receiver-offline card — typically why the station is down; the same rules */
  static const char *const page_texts[] = { "banner_text", "offline_text" };
  for (guint i = 0; i < G_N_ELEMENTS(page_texts); i++) {
    char *bt = g_key_file_get_string(kf, "page", page_texts[i], NULL);
    if (bt && g_strstrip(bt)[0]) {
      gboolean ok = g_utf8_validate(bt, -1, NULL) && g_utf8_strlen(bt, -1) <= 600;
      for (const char *x = bt; ok && *x; x++) { ok = (guchar)*x >= 0x20 || *x == '\n'; }
      if (!ok) {
        g_free(bt);
        return bad(error, path, "[page] %s: text of 600 characters at most", page_texts[i]);
      }
      if (i == 0) { h->page_banner_text = bt; } else { h->page_offline_text = bt; }
    } else {
      g_free(bt);
    }
  }

  /* [ntp] (ntpd.h; Dan, 2026-12-31): the averaged long-wave time for the LAN */
  {
    double port = 123, us = NAN;
    if (!opt_bool(kf, "ntp", "enabled", FALSE, &h->ntp_on, path, error) ||
        !opt_num(kf, "ntp", "port", 123, 1, 65535, TRUE, &port, path, error) ||
        !opt_num(kf, "ntp", "path_us", NAN, -5000, 50000, FALSE, &us, path, error)) {
      return FALSE;
    }
    h->ntp_port = (guint16)port;
    h->ntp_path_us = us;
  }
  /* [mqtt] (mqtt.h; Dan, 2026-12-22): values from an MQTT broker in the
   * page's top bar — the broker's address, a topic and the words around its
   * value, twice (topic, prefix, suffix; topic2, prefix2, suffix2: "pridej
   * dalsi topic (at jsou dva)"). Without enabled= on while a broker is named
   * (as the tiles of before). */
  G_STATIC_ASSERT(G_N_ELEMENTS(h->mqtt_topic) == SKIM_HD_MQTT_TOPICS);
  {
    char *br = g_key_file_get_string(kf, "mqtt", "broker", NULL);
    if (br && g_strstrip(br)[0]) {
      if (g_ascii_strncasecmp(br, "mqtt://", 7) == 0) { memmove(br, br + 7, strlen(br + 7) + 1); }
      gsize n = strlen(br);
      if (n && br[n - 1] == '/') { br[n - 1] = '\0'; }
      gboolean ok = br[0] && strlen(br) <= 120;
      for (const char *x = br; ok && *x; x++) { ok = g_ascii_isgraph(*x) && !strchr("\"'<>\\`/@", *x); }
      GSocketConnectable *na = ok ? g_network_address_parse(br, 1883, NULL) : NULL;
      if (!na) {
        g_free(br);
        return bad(error, path, "[mqtt] broker: the broker's address — host, host:port or [IPv6]:port "
                   "(1883 when none), 120 characters at most");
      }
      g_object_unref(na);
      h->mqtt_broker = br;
    } else {
      g_free(br);
    }
    if (!opt_bool(kf, "mqtt", "enabled", h->mqtt_broker != NULL, &h->mqtt_on, path, error)) { return FALSE; }
    for (guint k = 0; k < SKIM_HD_MQTT_TOPICS; k++) {   /* topic prefix suffix, topic2 … */
      const char *nth = k ? "2" : "";
      char key[16];
      g_snprintf(key, sizeof(key), "topic%s", nth);
      char *tp = g_key_file_get_string(kf, "mqtt", key, NULL);
      if (tp && g_strstrip(tp)[0]) {
        const char *why = skim_hd_mqtt_topic_bad(tp);
        if (why) {
          gboolean r = bad(error, path, "[mqtt] %s \"%s\": %s", key, tp, why);
          g_free(tp);
          return r;
        }
        h->mqtt_topic[k] = tp;
      } else {
        g_free(tp);
      }
      for (guint i = 0; i < 2; i++) {
        g_snprintf(key, sizeof(key), "%s%s", i ? "suffix" : "prefix", nth);
        char *w = g_key_file_get_string(kf, "mqtt", key, NULL);
        if (w && g_strstrip(w)[0]) {
          gboolean ok = g_utf8_validate(w, -1, NULL) && g_utf8_strlen(w, -1) <= 24;
          for (const char *x = w; ok && *x; x++) { ok = (guchar)*x >= 0x20 && *x != 0x7f; }
          if (!ok) {
            g_free(w);
            return bad(error, path, "[mqtt] %s: text of 24 characters at most, one line", key);
          }
          if (i == 0) { h->mqtt_prefix[k] = w; } else { h->mqtt_suffix[k] = w; }
        } else {
          g_free(w);
        }
      }
    }
    const gboolean any_topic = h->mqtt_topic[0] || h->mqtt_topic[1];
    if (h->mqtt_on && (!h->mqtt_broker || !any_topic)) {
      return bad(error, path, "[mqtt] enabled needs %s", !h->mqtt_broker && !any_topic ? "broker and topic"
                 : !h->mqtt_broker ? "broker (the broker's address)" : "topic or topic2 (what is subscribed to)");
    }
  }

  /* [aprsis], [sondehub] (igate.h; Dan, 2026-12-23): off by default */
  if (!opt_bool(kf, "aprsis", "enabled", FALSE, &h->aprsis_on, path, error)) { return FALSE; }
  {
    char *c = g_key_file_get_string(kf, "aprsis", "call", NULL);
    if (c && *g_strstrip(c)) {
      char ok[16];
      if (!skim_igate_aprs_call(c, ok, sizeof ok)) {
        gboolean r = bad(error, path, "[aprsis] call \"%s\": a call APRS-IS takes — 9 characters at most, "
                         "letters, digits and an -SSID (0–15), no /P", c);
        g_free(c);
        return r;
      }
      h->aprsis_call = g_strdup(ok);
    }
    g_free(c);
    char *sv = g_key_file_get_string(kf, "aprsis", "server", NULL);
    if (sv && *g_strstrip(sv)) {
      GSocketConnectable *na = g_network_address_parse(sv, SKIM_IGATE_APRS_PORT, NULL);
      if (!na || strchr(sv, '/')) {
        g_clear_object(&na);
        gboolean r = bad(error, path, "[aprsis] server \"%s\": host or host:port", sv);
        g_free(sv);
        return r;
      }
      g_object_unref(na);
      h->aprsis_server = g_strdup(sv);
    }
    g_free(sv);
  }
  if (!opt_bool(kf, "sondehub", "enabled", FALSE, &h->sondehub_on, path, error)) { return FALSE; }
  {
    char *u = g_key_file_get_string(kf, "sondehub", "url", NULL);
    if (u && *g_strstrip(u)) {
      if (!(g_str_has_prefix(u, "https://") || g_str_has_prefix(u, "http://")) || strpbrk(u, " \t")) {
        gboolean r = bad(error, path, "[sondehub] url: an https:// or http:// address");
        g_free(u);
        return r;
      }
      h->sondehub_url = g_strdup(u);
    }
    g_free(u);
  }
  /* [ohfd_org] (igate.h; Dan, 2026-12-24): off by default */
  if (!opt_bool(kf, "ohfd_org", "enabled", FALSE, &h->ohfd_on, path, error)) { return FALSE; }
  {
    char *u = g_key_file_get_string(kf, "ohfd_org", "url", NULL);
    if (u && *g_strstrip(u)) {
      char ok[512];
      if (!skim_igate_ohfd_url(u, ok, sizeof ok)) {
        gboolean r = bad(error, path, "[ohfd_org] url \"%s\": https://host (http:// only to this machine), "
                         "no query, no user name", u);
        g_free(u);
        return r;
      }
      h->ohfd_url = g_strdup(ok);
    }
    g_free(u);
    char *w = g_key_file_get_string(kf, "ohfd_org", "web_url", NULL);
    if (w && *g_strstrip(w)) {
      if (!skim_igate_ohfd_web_url(w)) {
        gboolean r = bad(error, path, "[ohfd_org] web_url \"%s\": a public https:// address, 200 characters at most", w);
        g_free(w);
        return r;
      }
      h->ohfd_web_url = g_strdup(w);
    }
    g_free(w);
    static const char *const words[] = { "rig", "antenna" };
    char **to[] = { &h->ohfd_rig, &h->ohfd_antenna };
    for (guint i = 0; i < G_N_ELEMENTS(words); i++) {
      char *v = g_key_file_get_string(kf, "ohfd_org", words[i], NULL);
      if (v && *g_strstrip(v)) {
        gboolean plain = g_utf8_validate(v, -1, NULL) && g_utf8_strlen(v, -1) <= 64;
        for (const char *x = v; plain && *x; x++) { plain = (guchar)*x >= 0x20 && *x != 0x7f && *x != '<' && *x != '>'; }
        if (!plain) {
          gboolean r = bad(error, path, "[ohfd_org] %s: 64 characters at most, no < or >", words[i]);
          g_free(v);
          return r;
        }
        *to[i] = g_strdup(v);
      }
      g_free(v);
    }
  }

  /* [inbox] (inbox.h; Dan, 2026-12-24): on by default — it keeps only what
   * is sent to the calls watched; calls blank = [feed] call's base */
  if (!opt_bool(kf, "inbox", "enabled", TRUE, &h->inbox_on, path, error)) { return FALSE; }
  if (!opt_bool(kf, "ncdxf", "enabled", TRUE, &h->ncdxf_on, path, error)) { return FALSE; }
  if (!opt_bool(kf, "ncdxf", "list", FALSE, &h->ncdxf_list, path, error)) { return FALSE; }   /* (Dan, 2027-01-02: an offline tool) */
  /* calls: calls, and @GROUPs / #NAMEs as before; groups (2026-12-24, Dan:
   * "hlídání skupin, oddělených mezerou"): @GROUPs and #NAMEs only, watched
   * beside the calls — the station's call stays watched with a group */
  if (!inbox_list(kf, "calls", FALSE, &h->inbox_calls, path, error)) { return FALSE; }
  if (!inbox_list(kf, "groups", TRUE, &h->inbox_groups, path, error)) { return FALSE; }
  {
    const guint nc = h->inbox_calls ? g_strv_length(h->inbox_calls) : 1;   /* blank = [feed] call */
    const guint ng = h->inbox_groups ? g_strv_length(h->inbox_groups) : 0;
    if (nc + ng > SKIM_HD_INBOX_CALLS) {
      return bad(error, path, "[inbox]: %u calls and groups at most (calls %u, groups %u)", SKIM_HD_INBOX_CALLS,
                 nc, ng);
    }
  }

  if (!opt_bool(kf, "rbn", "enabled", FALSE, &h->rbn_on, path, error)) { return FALSE; }
  h->rbn_port = 7550;
  if (given(kf, "rbn", "port", NULL)) {
    GError *e = NULL;
    h->rbn_port = g_key_file_get_integer(kf, "rbn", "port", &e);
    if (e || h->rbn_port < 1 || h->rbn_port > 65535) {
      g_clear_error(&e);
      return bad(error, path, "[rbn] port: 1 to 65535");
    }
  }
  if (h->rbn_on && h->feed_port > 0 && h->rbn_port == h->feed_port) {
    return bad(error, path, "[rbn] port %d is the [feed] port too", h->rbn_port);
  }
  if (given(kf, "rbn", "delay_s", NULL)) {
    GError *e = NULL;
    const int d = g_key_file_get_integer(kf, "rbn", "delay_s", &e);
    if (e || d < 0 || d > 99) {
      g_clear_error(&e);
      return bad(error, path, "[rbn] delay_s: whole seconds, 0 to 99");
    }
    h->rbn_delay_s = (guint)d;
  }
  /* [rbn] name, qth (2026-12-19, Dan): CW Skimmer Server's banner on the
   * Aggregator's port — "operated by <name>, <CALL>" / "in <qth> (<grid>)";
   * the Aggregator reads them by those commas and brackets and RBN's node
   * list shows them: printable ASCII, 40 characters, no comma in the name,
   * no bracket in the QTH */
  static const struct { const char *key; const char *bad; } rbn_texts[] = {
    { "name", "," }, { "qth", "()" },
  };
  for (guint i = 0; i < G_N_ELEMENTS(rbn_texts); i++) {
    char *t = given(kf, "rbn", rbn_texts[i].key, NULL) ? g_key_file_get_string(kf, "rbn", rbn_texts[i].key, NULL) : NULL;
    if (!t) { continue; }
    g_strstrip(t);
    gboolean ok = strlen(t) <= 40;
    for (const char *x = t; ok && *x; x++) {
      ok = (guchar)*x >= 0x20 && (guchar)*x < 0x7f && !strchr(rbn_texts[i].bad, *x);
    }
    if (!ok) {
      g_free(t);
      return bad(error, path, "[rbn] %s: 40 characters at most — English letters, digits, spaces%s",
                 rbn_texts[i].key, i == 0 ? ", no comma" : ", no brackets");
    }
    if (!t[0]) {
      g_free(t);
      continue;
    }
    if (i == 0) { h->rbn_name = t; } else { h->rbn_qth = t; }
  }
  /* [rbn] level (2026-12-19, Dan: the RBN's node list showed "normal" — CW
   * Skimmer's validation level, which SKIMMER/SETT answered as "vlNormal" —
   * "je možné normal vyměnit za aktuálně používaný typ extraktoru?"): blank =
   * the extractor the CW bands decode with (strict-0.1, v2.1, learned-0.2o …;
   * "text" without the evidence extractor); a word of one's own, e.g. Normal,
   * goes as it is. The Aggregator passes one word on (tried: vlstrict-0.1 →
   * "strict-0.1"), so one word it is */
  {
    char *t = given(kf, "rbn", "level", NULL) ? g_key_file_get_string(kf, "rbn", "level", NULL) : NULL;
    if (t) {
      g_strstrip(t);
      gboolean ok = strlen(t) <= 24;
      for (const char *x = t; ok && *x; x++) { ok = g_ascii_isalnum(*x) || strchr("._-", *x); }
      if (!ok) {
        g_free(t);
        return bad(error, path, "[rbn] level: one word of 24 characters at most — English letters, digits, . _ -");
      }
      if (t[0]) { h->rbn_level = t; } else { g_free(t); }
    }
  }
  /* [rbn] ft_port, ft_host (2026-12-20, Dan): FT8/FT4 as WSJT-X's UDP to the
   * Aggregator's FT# tab — a source's port (2237 = WSJT-X's default, its
   * source 11; 0 = none), the host blank = the address the Aggregator
   * connected to [rbn] port from (wsjtx_udp.h) */
  h->rbn_ft_port = 2237;
  if (given(kf, "rbn", "ft_port", NULL)) {
    GError *e = NULL;
    h->rbn_ft_port = g_key_file_get_integer(kf, "rbn", "ft_port", &e);
    if (e || h->rbn_ft_port < 0 || h->rbn_ft_port > 65535) {
      g_clear_error(&e);
      return bad(error, path, "[rbn] ft_port: 0 (none) to 65535");
    }
  }
  {
    char *t = given(kf, "rbn", "ft_host", NULL) ? g_key_file_get_string(kf, "rbn", "ft_host", NULL) : NULL;
    if (t) {
      g_strstrip(t);
      gboolean ok = strlen(t) <= 253;
      for (const char *x = t; ok && *x; x++) { ok = g_ascii_isalnum(*x) || strchr(".-:_", *x); }
      if (!ok) {
        g_free(t);
        return bad(error, path, "[rbn] ft_host: an address or a host name");
      }
      if (t[0]) { h->rbn_ft_host = t; } else { g_free(t); }
    }
  }

  {
    char *loc = g_key_file_get_string(kf, "station", "locator", NULL);
    if (loc) {
      g_strstrip(loc);
      for (char *x = loc; *x; x++) { *x = g_ascii_toupper(*x); }
      const gsize n = strlen(loc);
      const gboolean ok_loc = n == 0 ||
          ((n == 4 || n == 6) && loc[0] >= 'A' && loc[0] <= 'R' && loc[1] >= 'A' && loc[1] <= 'R' &&
           g_ascii_isdigit(loc[2]) && g_ascii_isdigit(loc[3]) &&
           (n == 4 || (loc[4] >= 'A' && loc[4] <= 'X' && loc[5] >= 'A' && loc[5] <= 'X')));
      if (!ok_loc) {
        bad(error, path, "[station] locator \"%s\" (a Maidenhead locator: JN18 or JN18EU)", loc);
        g_free(loc);
        return FALSE;
      }
      g_strlcpy(h->locator, loc, sizeof(h->locator));
      h->sun_known = skim_locator_latlon(h->locator, &h->sun_lat, &h->sun_lon);
      g_free(loc);
    }
  }
  h->hub_name = g_key_file_get_string(kf, "hub", "name", NULL);
  if (h->hub_name) { g_strstrip(h->hub_name); }
  if (!h->hub_name || !h->hub_name[0]) {
    g_free(h->hub_name);
    h->hub_name = g_strdup(g_get_host_name());
  }
  for (const char *x = h->hub_name; *x; x++) {
    if (!g_ascii_isalnum(*x) && *x != '-' && *x != '_' && *x != '.') {
      return bad(error, path, "[hub] name \"%s\": letters, digits, - _ . only", h->hub_name);
    }
  }
  if (strcmp(h->hub_name, "auto") == 0) {
    return bad(error, path, "[hub] name \"auto\": that word names the offered bands (@auto)");
  }
  /* joining a hub by itself (2026-12-07, Dan): the Red Pitaya busy and a hub
   * on the LAN offering bands (@auto) — this instance becomes its helper */
  h->hub_join = TRUE;
  if (!opt_bool(kf, "hub", "join", TRUE, &h->hub_join, path, error)) { return FALSE; }
  h->hub_join_bands = 0;
  if (given(kf, "hub", "join_bands", NULL)) {
    GError *e = NULL;
    const int v = g_key_file_get_integer(kf, "hub", "join_bands", &e);
    if (e || v < 0 || v > SKIM_HD_MAX_BANDS) {
      g_clear_error(&e);
      return bad(error, path, "[hub] join_bands: 0 (as many as the CPUs allow) to %d", SKIM_HD_MAX_BANDS);
    }
    h->hub_join_bands = (guint)v;
  }
  h->hub_port = SKIM_HD_HUB_PORT;
  if (given(kf, "hub", "port", NULL)) {
    GError *e = NULL;
    h->hub_port = g_key_file_get_integer(kf, "hub", "port", &e);
    if (e || h->hub_port < 0 || h->hub_port > 65535) {
      g_clear_error(&e);
      return bad(error, path, "[hub] port: 0 (off) to 65535");
    }
  }
  /* each tile its switch (Dan, 2026-12-04: "není zřejmé, jak se zapíná"):
   * off keeps the values below it; without the key, as before */
  {
    gboolean on = h->hub_port != 0;
    if (!opt_bool(kf, "hub", "enabled", on, &on, path, error)) { return FALSE; }
    if (!on) { h->hub_port = 0; }
    else if (!h->hub_port) { h->hub_port = SKIM_HD_HUB_PORT; }
  }
  {
    char *av = g_key_file_get_string(kf, "hub", "allow", NULL);
    GPtrArray *al = g_ptr_array_new();
    char **ap = g_strsplit_set(av ? av : "", ", \t", -1);
    gboolean aok = TRUE;
    for (char **q = ap; *q && aok; q++) {
      if (!**q) { continue; }
      GInetAddressMask *m = g_inet_address_mask_new_from_string(*q, NULL);
      if (!m) {
        aok = bad(error, path, "[hub] allow \"%s\" (an address or address/bits)", *q);
      } else {
        g_object_unref(m);
        g_ptr_array_add(al, g_strdup(*q));
      }
    }
    g_strfreev(ap);
    g_free(av);
    if (!al->len) {
      static const char *const PRIVATE[] = { "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16",
                                             "127.0.0.0/8", "::1", "fe80::/10", "fc00::/7" };
      for (guint i = 0; i < G_N_ELEMENTS(PRIVATE); i++) { g_ptr_array_add(al, g_strdup(PRIVATE[i])); }
    }
    g_ptr_array_add(al, NULL);
    h->hub_allow = (char **)g_ptr_array_free(al, FALSE);
    if (!aok) { return FALSE; }
  }
  {
    char *pv = g_key_file_get_string(kf, "peers", "hosts", NULL);
    GPtrArray *pl = g_ptr_array_new();
    char **pp = g_strsplit_set(pv ? pv : "", ", \t", -1);
    for (char **q = pp; *q; q++) {
      if (**q) { g_ptr_array_add(pl, g_strdup(*q)); }
    }
    g_strfreev(pp);
    g_free(pv);
    gboolean on = pl->len > 0;
    if (!opt_bool(kf, "peers", "enabled", on, &on, path, error)) {
      g_ptr_array_free(pl, TRUE);
      return FALSE;
    }
    if (!on) { g_ptr_array_set_size(pl, 0); }
    g_ptr_array_add(pl, NULL);
    h->peers = (char **)g_ptr_array_free(pl, FALSE);
  }

  {
    /* [archive] dir: ~/ = the home, relative = next to this file */
    char *ad = g_key_file_get_string(kf, "archive", "dir", NULL);
    gboolean on = ad && g_strstrip(ad)[0];
    if (!opt_bool(kf, "archive", "enabled", on, &on, path, error)) {
      g_free(ad);
      return FALSE;
    }
    if (!(ad && ad[0])) {                              /* without a directory: the default one */
      g_free(ad);
      ad = g_strdup("~/ionospotter-spots");
    }
    if (g_str_has_prefix(ad, "~/") || strcmp(ad, "~") == 0) {
      h->archive_where = g_build_filename(g_get_home_dir(), ad + 1, NULL);
    } else if (g_path_is_absolute(ad)) {
      h->archive_where = g_canonicalize_filename(ad, NULL);
    } else {
      char *base = g_path_get_dirname(path);
      h->archive_where = g_canonicalize_filename(ad, base);
      g_free(base);
    }
    if (on) { h->archive_dir = g_strdup(h->archive_where); }
    g_free(ad);
  }
  {
    /* [db] dir: empty = <state>/db, ~/ = the home, relative = next to this file */
    gboolean on;
    double keep, akeep, pack;
    if (!opt_bool(kf, "db", "enabled", TRUE, &on, path, error) ||
        !opt_num(kf, "db", "keep_days", 0, 0, 36500, TRUE, &keep, path, error) ||
        !opt_bool(kf, "db", "analysis", TRUE, &h->db_analysis, path, error) ||
        !opt_num(kf, "db", "keep_analysis_days", 365, 0, 36500, TRUE, &akeep, path, error) ||
        !opt_num(kf, "db", "pack_after_days", 90, 0, 36500, TRUE, &pack, path, error) ||
        !opt_bool(kf, "db", "candidates", FALSE, &h->db_candidates, path, error)) {
      return FALSE;
    }
    h->db_keep_days = (guint)keep;
    h->db_keep_analysis_days = (guint)akeep;
    h->db_pack_after_days = (guint)pack;
    char *dd = g_key_file_get_string(kf, "db", "dir", NULL);
    if (dd) { g_strstrip(dd); }
    if (on && !(dd && dd[0])) {
      h->db_dir = g_build_filename(g_get_user_state_dir(), "ionospotter", "db", NULL);
    } else if (on && (g_str_has_prefix(dd, "~/") || strcmp(dd, "~") == 0)) {
      h->db_dir = g_build_filename(g_get_home_dir(), dd + 1, NULL);
    } else if (on && g_path_is_absolute(dd)) {
      h->db_dir = g_canonicalize_filename(dd, NULL);
    } else if (on) {
      char *base = g_path_get_dirname(path);
      h->db_dir = g_canonicalize_filename(dd, base);
      g_free(base);
    }
    g_free(dd);
  }
  {
    /* [filter]: the raw value — a regular expression keeps its backslashes */
    char *fc = g_key_file_get_value(kf, "filter", "call", NULL);
    if (fc) { g_strstrip(fc); }
    if (!opt_bool(kf, "filter", "regex", FALSE, &h->filter_regex, path, error)) {
      g_free(fc);
      return FALSE;
    }
    if (fc && fc[0]) {
      h->filter_call = fc;
      fc = NULL;
      if (h->filter_regex) {
        GError *e = NULL;
        h->filter_re = g_regex_new(h->filter_call, G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, &e);
        if (!h->filter_re) {
          bad(error, path, "[filter] call \"%s\" is not a regular expression: %s", h->filter_call,
              e->message);
          g_clear_error(&e);
          return FALSE;
        }
      } else {
        h->filter_up = g_ascii_strup(h->filter_call, -1);
      }
    }
    g_free(fc);
    if (!opt_bool(kf, "filter", "mycall", FALSE, &h->filter_mycall, path, error)) { return FALSE; }
    h->filter_mycall_diff = 2;
    char *dv = g_key_file_get_value(kf, "filter", "mycall_diff", NULL);
    if (dv && g_strstrip(dv)[0]) {                     /* empty = the default */
      char *end = NULL;
      const gint64 d = g_ascii_strtoll(dv, &end, 10);
      if (*end || d < 0 || d > 3) {
        g_free(dv);
        return bad(error, path, "[filter] mycall_diff: 0 to 3 characters");
      }
      h->filter_mycall_diff = (guint)d;
    }
    g_free(dv);
    /* bad: a token of letters alone, four or more (spaces, dots, dashes in
     * it: "Asiatic Russia", "St. Helena"), is a country's name; any other
     * a prefix or a call (A-Z, 0-9, /) */
    /* [filter] good: the calls expected right (Dan, 2026-12-02), added to
     * MASTER.SCP — commas, spaces or semicolons between them */
    char *gv = g_key_file_get_value(kf, "filter", "good", NULL);
    if (gv && g_strstrip(gv)[0]) {
      GPtrArray *gc = g_ptr_array_new();
      char **tok = g_strsplit_set(gv, ",; \t", -1);
      for (char **t = tok; *t; t++) {
        char *x = g_ascii_strup(g_strstrip(*t), -1);
        if (!*x) { g_free(x); continue; }
        gboolean ok = strlen(x) >= 3 && strlen(x) <= 15, dig = FALSE, let = FALSE;
        for (const char *c = x; *c && ok; c++) {
          dig |= g_ascii_isdigit(*c);
          let |= g_ascii_isupper(*c);
          ok = g_ascii_isupper(*c) || g_ascii_isdigit(*c) || *c == '/';
        }
        if (!ok || !dig || !let) {
          bad(error, path, "[filter] good: \"%s\" is not a callsign", x);
          g_free(x);
          g_strfreev(tok);
          g_ptr_array_free(gc, TRUE);
          g_free(gv);
          return FALSE;
        }
        g_ptr_array_add(gc, x);
      }
      g_strfreev(tok);
      g_ptr_array_add(gc, NULL);
      h->good_calls = (char **)g_ptr_array_free(gc, FALSE);
    }
    g_free(gv);
    char *bv = g_key_file_get_value(kf, "filter", "bad", NULL);
    if (bv && g_strstrip(bv)[0]) {
      GPtrArray *pf = g_ptr_array_new(), *nm = g_ptr_array_new();
      char **tok = g_strsplit_set(bv, ",;", -1);
      gboolean ok = TRUE;
      for (char **t = tok; *t && ok; t++) {
        char *x = g_ascii_strup(g_strstrip(*t), -1);
        if (!*x) { g_free(x); continue; }
        gboolean letters = TRUE, callish = TRUE;
        guint nl = 0;
        for (const char *c = x; *c; c++) {
          if (g_ascii_isupper(*c)) { nl++; }
          else if (*c != ' ' && *c != '.' && *c != '-' && *c != '\'') { letters = FALSE; }
          if (!g_ascii_isupper(*c) && !g_ascii_isdigit(*c) && *c != '/') { callish = FALSE; }
        }
        if (letters && nl >= 4) {
          g_ptr_array_add(nm, x);
        } else if (callish) {
          g_ptr_array_add(pf, x);
        } else {
          ok = FALSE;
          bad(error, path, "[filter] bad: \"%s\" is neither a prefix, a call nor a country", x);
          g_free(x);
        }
      }
      g_strfreev(tok);
      if (!ok) {
        g_ptr_array_free(pf, TRUE);
        g_ptr_array_free(nm, TRUE);
        g_free(bv);
        return FALSE;
      }
      h->filter_bad = g_strdup(bv);
      if (pf->len) { g_ptr_array_add(pf, NULL); h->filter_bad_pfx = (char **)g_ptr_array_free(pf, FALSE); }
      else { g_ptr_array_free(pf, TRUE); }
      if (nm->len) { g_ptr_array_add(nm, NULL); h->filter_bad_name = (char **)g_ptr_array_free(nm, FALSE); }
      else { g_ptr_array_free(nm, TRUE); }
      if (!h->filter_bad_pfx && !h->filter_bad_name) { g_clear_pointer(&h->filter_bad, g_free); }
    }
    g_free(bv);
    /* the three filters' switches: off = as if empty (the values kept) */
    gboolean con = h->filter_call || h->filter_mycall, bon = h->filter_bad != NULL;
    h->good_on = TRUE;                                 /* empty = nothing added anyway */
    if (!opt_bool(kf, "filter", "call_enabled", con, &con, path, error) ||
        !opt_bool(kf, "filter", "bad_enabled", bon, &bon, path, error) ||
        !opt_bool(kf, "filter", "good_enabled", TRUE, &h->good_on, path, error)) {
      return FALSE;
    }
    if (!con) {
      g_clear_pointer(&h->filter_call, g_free);
      g_clear_pointer(&h->filter_up, g_free);
      g_clear_pointer(&h->filter_re, g_regex_unref);
      h->filter_mycall = FALSE;
    }
    if (!bon) {
      g_clear_pointer(&h->filter_bad, g_free);
      g_clear_pointer(&h->filter_bad_pfx, g_strfreev);
      g_clear_pointer(&h->filter_bad_name, g_strfreev);
    }
    if (!h->good_on) { g_clear_pointer(&h->good_calls, g_strfreev); }
  }

  {
    /* [thermal]: limit_c blank = 0, the start takes the sensor's critical
     * temperature − 15 °C (80 °C without one) */
    double lim, avg, pev, pmin;
    if (!opt_bool(kf, "thermal", "enabled", FALSE, &h->thermal, path, error) ||
        !opt_num(kf, "thermal", "limit_c", 0, 40, 110, FALSE, &lim, path, error) ||
        !opt_num(kf, "thermal", "average_min", 5, 1, 30, TRUE, &avg, path, error) ||
        !opt_num(kf, "thermal", "restore_margin_c", 3, 0, 20, FALSE, &h->thermal_margin_c, path,
                 error) ||
        /* 0 = no rotation; else 10 min at least — a pause's drop is measured
         * 10 min after it */
        !opt_num(kf, "thermal", "probe_every_min", 30, 0, 1440, TRUE, &pev, path, error) ||
        !opt_num(kf, "thermal", "probe_min", 5, 1, 30, TRUE, &pmin, path, error) ||
        !opt_num(kf, "thermal", "fpga_limit_c", 82, 0, 100, FALSE, &h->thermal_fpga_limit_c, path,
                 error) ||
        !opt_num(kf, "thermal", "fpga_restore_margin_c", 1, 0, 20, FALSE, &h->thermal_fpga_margin_c,
                 path, error)) {
      return FALSE;
    }
    if (h->thermal_fpga_limit_c > 0 && h->thermal_fpga_limit_c < 50) {
      return bad(error, path, "[thermal] fpga_limit_c: 0 (off), or 50 to 100");
    }
    if (pev > 0 && pev < 10) {
      return bad(error, path, "[thermal] probe_every_min: 0, or 10 to 1440");
    }
    h->thermal_limit_c = lim;
    h->thermal_average_min = (guint)avg;
    h->thermal_probe_every_min = (guint)pev;
    h->thermal_probe_min = (guint)pmin;
  }

  {
    /* [cpu] (cpu_ctl.h): empty = left as it is; the start sets them */
    h->cpu_turbo = -1;
    h->cpu_max_mhz = -1;
    if (given(kf, "cpu", "turbo", NULL)) {
      char *t = g_key_file_get_string(kf, "cpu", "turbo", NULL);
      g_strstrip(t);
      if (!g_ascii_strcasecmp(t, "on") || !g_ascii_strcasecmp(t, "true")) { h->cpu_turbo = 1; }
      else if (!g_ascii_strcasecmp(t, "off") || !g_ascii_strcasecmp(t, "false")) { h->cpu_turbo = 0; }
      const gboolean ok_t = h->cpu_turbo >= 0;
      if (!ok_t) { bad(error, path, "[cpu] turbo \"%s\": on, off, or empty (left as it is)", t); }
      g_free(t);
      if (!ok_t) { return FALSE; }
    }
    double mhz;
    if (given(kf, "cpu", "max_mhz", NULL)) {
      if (!opt_num(kf, "cpu", "max_mhz", 0, 0, 10000, TRUE, &mhz, path, error)) { return FALSE; }
      if (mhz > 0 && mhz < 200) { return bad(error, path, "[cpu] max_mhz: 0 (the CPU's own top), or 200 to 10000"); }
      h->cpu_max_mhz = (int)mhz;
    }
  }

  {
    /* [voacap] (voacap.h) */
    if (!opt_bool(kf, "voacap", "enabled", TRUE, &h->voacap, path, error) ||
        !opt_num(kf, "voacap", "power_w", 100, 1, 1500000, FALSE, &h->voacap_power_w, path, error) ||
        !opt_num(kf, "voacap", "gain_dbi", 0, -20, 30, FALSE, &h->voacap_gain_dbi, path, error) ||
        !opt_num(kf, "voacap", "min_angle", 3, 0.1, 40, FALSE, &h->voacap_min_angle, path, error) ||
        !opt_num(kf, "voacap", "req_snr", 24, -30, 99, FALSE, &h->voacap_req_snr, path, error) ||
        !opt_num(kf, "voacap", "ssn", -1, 0, 300, FALSE, &h->voacap_ssn, path, error)) {
      return FALSE;
    }
    /* the site's noise: VOACAP's names (its -dBW at 3 MHz), or the number */
    static const struct { const char *name; double dbw; } NOISE[] = {
      { "noisy", 140 }, { "residential", 145 }, { "rural", 150 }, { "quiet", 153 },
    };
    h->voacap_noise = 145;
    if (given(kf, "voacap", "noise", NULL)) {
      char *t = g_key_file_get_string(kf, "voacap", "noise", NULL);
      g_strstrip(t);
      gboolean ok_n = FALSE;
      for (guint i = 0; i < G_N_ELEMENTS(NOISE); i++) {
        if (!g_ascii_strcasecmp(t, NOISE[i].name)) { h->voacap_noise = NOISE[i].dbw; ok_n = TRUE; }
      }
      if (!ok_n) {
        char *end = NULL;
        const double x = fabs(g_ascii_strtod(t, &end));
        ok_n = end != t && !*end && x >= 100 && x <= 200;
        if (ok_n) { h->voacap_noise = x; }
      }
      if (!ok_n) { bad(error, path, "[voacap] noise \"%s\": noisy, residential, rural, quiet, or -dBW at 3 MHz (100 to 200)", t); }
      g_free(t);
      if (!ok_n) { return FALSE; }
    }
  }

  {
    /* [idle] (governor.h) */
    double after, every, len;
    if (!opt_bool(kf, "idle", "enabled", FALSE, &h->idle, path, error) ||
        !opt_num(kf, "idle", "after_min", 60, 10, 1440, TRUE, &after, path, error) ||
        !opt_num(kf, "idle", "probe_every_min", 30, 10, 1440, TRUE, &every, path, error) ||
        !opt_num(kf, "idle", "probe_min", 5, 1, 30, TRUE, &len, path, error)) {
      return FALSE;
    }
    h->idle_after_min = (guint)after;
    h->idle_probe_every_min = (guint)every;
    h->idle_probe_min = (guint)len;
  }

  {
    /* [rtty_palette]: the page's only, checked here so a bad value is a
     * bad config like any other */
    double bw, mx, rate, sq;
    if (!opt_bool(kf, "rtty_palette", "open_on_spot", TRUE, &h->rtty_palette.open_on_spot, path, error) ||
        !opt_bool(kf, "rtty_palette", "autotune", TRUE, &h->rtty_palette.autotune, path, error) ||
        !opt_bool(kf, "rtty_palette", "afc", TRUE, &h->rtty_palette.afc, path, error) ||
        !opt_bool(kf, "rtty_palette", "reverse", FALSE, &h->rtty_palette.reverse, path, error) ||
        !opt_bool(kf, "rtty_palette", "usos", TRUE, &h->rtty_palette.usos, path, error) ||
        !opt_bool(kf, "rtty_palette", "second_decoder", TRUE, &h->rtty_palette.second_decoder, path,
                  error) ||
        !opt_bool(kf, "rtty_palette", "clean", TRUE, &h->rtty_palette.clean, path, error) ||
        !opt_bool(kf, "rtty_palette", "sound", TRUE, &h->rtty_palette.sound, path, error) ||
        !opt_num(kf, "rtty_palette", "bandwidth", 400, 250, 500, TRUE, &bw, path, error) ||
        !opt_num(kf, "rtty_palette", "afc_max_hz", 60, 10, 180, TRUE, &mx, path, error) ||
        !opt_num(kf, "rtty_palette", "afc_rate", 60, 5, 85, TRUE, &rate, path, error) ||
        !opt_num(kf, "rtty_palette", "squelch_db", 0, 0, 10, TRUE, &sq, path, error)) {
      return FALSE;
    }
    h->rtty_palette.bandwidth = (guint)bw;
    h->rtty_palette.afc_max_hz = (guint)mx;
    h->rtty_palette.afc_rate = (guint)rate;
    h->rtty_palette.squelch_db = (guint)sq;
  }

  {
    /* [wspr]: call and locator empty = [feed] call, [station] locator;
     * an upload needs both (WSPRnet files the spots under them) */
    if (!opt_bool(kf, "wspr", "enabled", FALSE, &h->wspr, path, error) ||
        !opt_bool(kf, "wspr", "upload", FALSE, &h->wspr_upload, path, error) ||
        !opt_bool(kf, "wspr", "deep", FALSE, &h->wspr_deep, path, error) ||
        !opt_bool(kf, "wspr", "subtract", TRUE, &h->wspr_subtract, path, error)) {
      return FALSE;
    }
    char *wc = g_key_file_get_string(kf, "wspr", "call", NULL);
    char *wl = g_key_file_get_string(kf, "wspr", "locator", NULL);
    char *wu = g_key_file_get_string(kf, "wspr", "upload_url", NULL);
    if (wc) { g_strstrip(wc); for (char *x = wc; *x; x++) { *x = g_ascii_toupper(*x); } }
    if (wl) { g_strstrip(wl); for (char *x = wl; *x; x++) { *x = g_ascii_toupper(*x); } }
    if (wu) { g_strstrip(wu); }
    gboolean ok_call = !wc || !*wc || (strlen(wc) >= 3 && strlen(wc) <= 15);
    for (const char *x = wc; ok_call && x && *x; x++) { ok_call = g_ascii_isalnum(*x) || *x == '/'; }
    const gsize nl = wl ? strlen(wl) : 0;
    const gboolean ok_loc = nl == 0 ||
        ((nl == 4 || nl == 6) && wl[0] >= 'A' && wl[0] <= 'R' && wl[1] >= 'A' && wl[1] <= 'R' &&
         g_ascii_isdigit(wl[2]) && g_ascii_isdigit(wl[3]) &&
         (nl == 4 || (wl[4] >= 'A' && wl[4] <= 'X' && wl[5] >= 'A' && wl[5] <= 'X')));
    if (!ok_call || !ok_loc) {
      bad(error, path, !ok_call ? "[wspr] call \"%s\" (3-15 of A-Z, 0-9, /)"
                                : "[wspr] locator \"%s\" (a Maidenhead locator: JN18 or JN18EU)",
          !ok_call ? wc : wl);
      g_free(wc); g_free(wl); g_free(wu);
      return FALSE;
    }
    /* [wspr] call / locator of before are read and left: every decoder
     * reports under [feed] call and [station] locator's 4 characters
     * (Dan, 2026-11-27) */
    h->wspr_upload_url = wu && *wu ? g_strdup(wu) : NULL;
    g_free(wc); g_free(wl); g_free(wu);
  }

  {
    /* [ohf] (ohf.h): the dials, the 500 Hz slots, OHFD, what is kept and how long */
    double kd = 90, mm = 1000;
    if (!opt_bool(kf, "ohf", "narrow", TRUE, &h->ohf_narrow, path, error) ||
        !opt_bool(kf, "ohf", "deep", TRUE, &h->ohf_deep, path, error) ||
        !opt_bool(kf, "ohf", "save", TRUE, &h->ohf_save, path, error) ||
        !opt_num(kf, "ohf", "keep_days", 90, 1, 3650, TRUE, &kd, path, error) ||
        !opt_num(kf, "ohf", "max_mb", 1000, 10, 1000000, TRUE, &mm, path, error)) {
      return FALSE;
    }
    h->ohf_keep_days = (guint)kd;
    h->ohf_max_mb = (guint)mm;
    char *od = g_key_file_get_string(kf, "ohf", "dials", NULL);
    if (od && *g_strstrip(od)) {
      SkimOhfDial d[SKIM_OHF_MAX_SLOTS];
      char bands[SKIM_OHF_MAX_SLOTS][8], *badw = NULL;
      const guint n = skim_ohf_parse_dials(od, d, bands, SKIM_OHF_MAX_SLOTS, &badw);
      if (badw || (!n && g_ascii_strcasecmp(od, "none"))) {
        bad(error, path, "[ohf] dials: \"%s\" (dial frequencies in MHz, e.g. 14.115, a trailing n = 500 Hz only, d = OHFD too; "
            "none = none)",
            badw ? badw : od);
        g_free(badw);
        g_free(od);
        return FALSE;
      }
      h->ohf_dials = od;
    } else {
      g_free(od);
    }
  }

  {
    /* [ft8]: the window must leave the sharp filter room before the dial
     * (lo ≥ 200); lo ≤ 1000 and hi ≥ 2000 keep it 1 kHz wide at least */
    double dep, lo, hi, thr;
    if (!opt_bool(kf, "ft8", "enabled", FALSE, &h->ft8, path, error) ||
        !opt_bool(kf, "ft8", "ft8", TRUE, &h->ft8_ft8, path, error) ||
        !opt_bool(kf, "ft8", "ft4", TRUE, &h->ft8_ft4, path, error) ||
        !opt_bool(kf, "ft8", "feed", TRUE, &h->ft8_feed, path, error) ||
        !opt_num(kf, "ft8", "depth", 2, 1, 3, TRUE, &dep, path, error) ||
        !opt_num(kf, "ft8", "lo_hz", 200, 200, 1000, TRUE, &lo, path, error) ||
        !opt_num(kf, "ft8", "hi_hz", 3500, 2000, 4000, TRUE, &hi, path, error) ||
        !opt_num(kf, "ft8", "threads", 0, 0, 64, TRUE, &thr, path, error)) {
      return FALSE;
    }
    h->ft8_depth = (guint)dep;
    h->ft8_lo_hz = (guint)lo;
    h->ft8_hi_hz = (guint)hi;
    h->ft8_threads = thr > 0 ? (guint)thr : (guint)MAX(1, g_get_num_processors());   /* 0 = a CPU each (Dan, 2026-12-04) */
    /* PSK Reporter: call and locator as [wspr]'s (empty = [feed] call,
     * [station] locator); an upload needs both */
    /* the bands whose dials are decoded (names checked once [bands] is read) */
    char *fb = g_key_file_get_string(kf, "ft8", "bands", NULL);
    if (fb && g_strstrip(fb)[0]) {
      char **v = g_strsplit_set(fb, ", ", -1);
      GPtrArray *a = g_ptr_array_new();
      for (char **x = v; *x; x++) {
        if (**x) { g_ptr_array_add(a, g_strdup(*x)); }
      }
      g_ptr_array_add(a, NULL);
      h->ft8_bands = (char **)g_ptr_array_free(a, FALSE);
      g_strfreev(v);
    }
    g_free(fb);
    if (!opt_bool(kf, "ft8", "upload", FALSE, &h->ft8_upload, path, error)) { return FALSE; }
    char *fc = g_key_file_get_string(kf, "ft8", "call", NULL);
    char *fl = g_key_file_get_string(kf, "ft8", "locator", NULL);
    char *fh = g_key_file_get_string(kf, "ft8", "pskreporter", NULL);
    if (fc) { g_strstrip(fc); for (char *x = fc; *x; x++) { *x = g_ascii_toupper(*x); } }
    if (fl) { g_strstrip(fl); for (char *x = fl; *x; x++) { *x = g_ascii_toupper(*x); } }
    if (fh) { g_strstrip(fh); }
    gboolean ok_call = !fc || !*fc || (strlen(fc) >= 3 && strlen(fc) <= 15);
    for (const char *x = fc; ok_call && x && *x; x++) { ok_call = g_ascii_isalnum(*x) || *x == '/'; }
    const gsize nl = fl ? strlen(fl) : 0;
    const gboolean ok_loc = nl == 0 ||
        ((nl == 4 || nl == 6) && fl[0] >= 'A' && fl[0] <= 'R' && fl[1] >= 'A' && fl[1] <= 'R' &&
         g_ascii_isdigit(fl[2]) && g_ascii_isdigit(fl[3]) &&
         (nl == 4 || (fl[4] >= 'A' && fl[4] <= 'X' && fl[5] >= 'A' && fl[5] <= 'X')));
    /* the gate's stand-in: host:port */
    guint64 port = 0;
    char *colon = fh && *fh ? strrchr(fh, ':') : NULL;
    const gboolean ok_host = !fh || !*fh ||
        (colon && colon != fh && g_ascii_string_to_unsigned(colon + 1, 10, 1, 65535, &port, NULL));
    if (!ok_call || !ok_loc || !ok_host) {
      bad(error, path, !ok_call ? "[ft8] call \"%s\" (3-15 of A-Z, 0-9, /)"
                     : !ok_loc ? "[ft8] locator \"%s\" (a Maidenhead locator: JN18 or JN18EU)"
                               : "[ft8] pskreporter \"%s\" (host:port)",
          !ok_call ? fc : !ok_loc ? fl : fh);
      g_free(fc); g_free(fl); g_free(fh);
      return FALSE;
    }
    /* [ft8] call / locator of before: left, as [wspr]'s */
    if (colon) {
      h->ft8_pskr_host = g_strndup(fh, (gsize)(colon - fh));
      h->ft8_pskr_port = (guint)port;
    }
    g_free(fc); g_free(fl); g_free(fh);
  }

  {
    /* [js8]: the window as [ft8]'s; the submodes by name */
    double lo, hi, thr, clean;
    if (!opt_bool(kf, "js8", "enabled", FALSE, &h->js8, path, error) ||
        !opt_bool(kf, "js8", "feed", TRUE, &h->js8_feed, path, error) ||
        !opt_bool(kf, "js8", "serve", TRUE, &h->js8_serve, path, error) ||
        !opt_bool(kf, "js8", "upload", FALSE, &h->js8_upload, path, error) ||
        !opt_num(kf, "js8", "lo_hz", 200, 200, 1000, TRUE, &lo, path, error) ||
        !opt_num(kf, "js8", "hi_hz", 3500, 2000, 4000, TRUE, &hi, path, error) ||
        !opt_num(kf, "js8", "threads", 0, 0, 64, TRUE, &thr, path, error) ||
        !opt_num(kf, "js8", "clean", 0.80, 0.50, 1.00, FALSE, &clean, path, error)) {
      return FALSE;
    }
    h->js8_lo_hz = (guint)lo;
    h->js8_hi_hz = (guint)hi;
    h->js8_threads = thr > 0 ? (guint)thr : (guint)MAX(1, g_get_num_processors());   /* 0 = a CPU each (Dan, 2026-12-04) */
    h->js8_clean = clean;
    static const char *const SUBS[] = { "normal", "fast", "turbo", "slow" };
    h->js8_submodes = 0xf;
    if (given(kf, "js8", "submodes", NULL)) {
      char *sv = g_key_file_get_string(kf, "js8", "submodes", NULL);
      char **w = g_strsplit_set(sv ? sv : "", ", ", -1);
      guint bits = 0;
      const char *unknown = NULL;
      for (char **x = w; *x; x++) {
        if (!**x) { continue; }
        gboolean hit = FALSE;
        for (guint i = 0; i < G_N_ELEMENTS(SUBS); i++) {
          if (g_ascii_strcasecmp(*x, SUBS[i]) == 0) { bits |= 1u << i; hit = TRUE; }
        }
        if (!hit && !unknown) { unknown = *x; }
      }
      if (unknown || !bits) {
        bad(error, path, "[js8] submodes \"%s\": some of normal, fast, turbo, slow",
            unknown ? unknown : (sv ? sv : ""));
        g_strfreev(w);
        g_free(sv);
        return FALSE;
      }
      h->js8_submodes = bits;
      g_strfreev(w);
      g_free(sv);
    }
    char *jb = g_key_file_get_string(kf, "js8", "bands", NULL);
    if (jb && g_strstrip(jb)[0]) {
      char **v = g_strsplit_set(jb, ", ", -1);
      GPtrArray *a = g_ptr_array_new();
      for (char **x = v; *x; x++) {
        if (**x) { g_ptr_array_add(a, g_strdup(*x)); }
      }
      g_ptr_array_add(a, NULL);
      h->js8_bands = (char **)g_ptr_array_free(a, FALSE);
      g_strfreev(v);
    }
    g_free(jb);
  }

  {
    /* [update]: what the daily look at the releases may do, and when */
    h->update_mode = 2;
    char *m = given(kf, "update", "mode", NULL) ? g_key_file_get_string(kf, "update", "mode", NULL)
                                                : NULL;
    if (m) {
      g_strstrip(m);
      h->update_mode = strcmp(m, "off") == 0 ? 0 : strcmp(m, "notify") == 0 ? 1
                       : strcmp(m, "auto") == 0 ? 2 : 99;
    }
    if (h->update_mode == 99) {
      bad(error, path, "[update] mode \"%s\": auto, notify or off", m);
      g_free(m);
      return FALSE;
    }
    g_free(m);
    double hr;
    if (!opt_num(kf, "update", "hour_utc", 3, 0, 23, TRUE, &hr, path, error)) { return FALSE; }
    h->update_hour = (guint)hr;
    /* [update] follow_hub (2026-12-19, Dan: "muze update ionospoteru,
     * aktualizovat i pripojene workery?"): a worker — which takes its hub's
     * [update] — installs the hub's version as soon as the hub says it */
    if (!opt_bool(kf, "update", "follow_hub", TRUE, &h->update_follow, path, error)) { return FALSE; }
  }

  h->console_s = given(kf, "status", "console_s", NULL)
                     ? g_key_file_get_integer(kf, "status", "console_s", NULL) : -1;
  {
    /* [status] console: the line on the terminal on or off (console_s kept) */
    gboolean on = h->console_s != 0;
    if (!opt_bool(kf, "status", "console", on, &on, path, error)) { return FALSE; }
    if (!on) { h->console_s = 0; }
    else if (h->console_s == 0) { h->console_s = -1; }
  }
  h->http_port = given(kf, "status", "http_port", NULL)
                     ? g_key_file_get_integer(kf, "status", "http_port", NULL) : -1;
  h->https_port = given(kf, "status", "https_port", NULL)
                     ? g_key_file_get_integer(kf, "status", "https_port", NULL) : -1;
  if (h->https_port > 65535 || h->https_port < -1) {
    return bad(error, path, "[status] https_port: 0 (off) to 65535");
  }
  if (given(kf, "status", "https_cert", NULL) && given(kf, "status", "https_key", NULL)) {
    h->https_cert = g_strstrip(g_key_file_get_string(kf, "status", "https_cert", NULL));
    h->https_key = g_strstrip(g_key_file_get_string(kf, "status", "https_key", NULL));
  }

  char *sf = g_key_file_get_string(kf, "web", "settings_from", NULL);
  GPtrArray *nets = g_ptr_array_new();
  char **sp = g_strsplit_set(sf ? sf : "", ", \t", -1);
  for (char **q = sp; *q && ok; q++) {
    if (!**q) { continue; }
    GInetAddressMask *m = g_inet_address_mask_new_from_string(*q, NULL);
    if (!m) {
      ok = bad(error, path, "[web] settings_from \"%s\" (an address or address/bits)", *q);
    } else {
      g_object_unref(m);
      g_ptr_array_add(nets, g_strdup(*q));
    }
  }
  g_strfreev(sp);
  g_free(sf);
  if (!nets->len) {
    g_ptr_array_add(nets, g_strdup("127.0.0.1"));
    g_ptr_array_add(nets, g_strdup("::1"));
  }
  g_ptr_array_add(nets, NULL);
  h->settings_from = (char **)g_ptr_array_free(nets, FALSE);
  if (!ok) { return FALSE; }

  {
    /* [visitors]: sign-in for the page's visitors from outside the LAN */
    if (!opt_bool(kf, "visitors", "login", TRUE, &h->visitors_login, path, error)) { return FALSE; }
    char *fv = g_key_file_get_string(kf, "visitors", "free_from", NULL);
    GPtrArray *fl = g_ptr_array_new();
    char **fp = g_strsplit_set(fv ? fv : "", ", \t", -1);
    gboolean fok = TRUE;
    for (char **q = fp; *q && fok; q++) {
      if (!**q) { continue; }
      GInetAddressMask *m = g_inet_address_mask_new_from_string(*q, NULL);
      if (!m) {
        fok = bad(error, path, "[visitors] free_from \"%s\" (an address or address/bits)", *q);
      } else {
        g_object_unref(m);
        g_ptr_array_add(fl, g_strdup(*q));
      }
    }
    g_strfreev(fp);
    g_free(fv);
    if (!fl->len) {
      static const char *const LAN[] = { "127.0.0.0/8", "::1", "10.0.0.0/8", "172.16.0.0/12",
                                         "192.168.0.0/16", "169.254.0.0/16", "fc00::/7", "fe80::/10" };
      for (guint i = 0; i < G_N_ELEMENTS(LAN); i++) { g_ptr_array_add(fl, g_strdup(LAN[i])); }
    }
    g_ptr_array_add(fl, NULL);
    h->visitors_free = (char **)g_ptr_array_free(fl, FALSE);
    if (!fok) { return FALSE; }
  }
  {
    /* [access]: windows of the page from outside (web.h) */
    double pi = 1, us = 20, mm = 0, bm = 5;
    if (!opt_num(kf, "access", "per_ip", 1, 0, 100, TRUE, &pi, path, error) ||
        !opt_num(kf, "access", "users", 20, 0, 1000, TRUE, &us, path, error) ||
        !opt_num(kf, "access", "max_min", 0, 0, 10080, TRUE, &mm, path, error) ||
        !opt_num(kf, "access", "busy_min", 5, 0, 10080, TRUE, &bm, path, error)) {
      return FALSE;
    }
    /* enabled=false: no seats at all (the numbers kept) */
    gboolean on = TRUE;
    if (!opt_bool(kf, "access", "enabled", TRUE, &on, path, error)) { return FALSE; }
    if (!on) { pi = us = mm = bm = 0; }
    h->access_per_ip = (guint)pi;
    h->access_users = (guint)us;
    h->access_max_min = (guint)mm;
    h->access_busy_min = (guint)bm;
  }

  {
    /* [fastrx] (fastrx.h): who may tune a fast receiver */
    if (!opt_bool(kf, "fastrx", "enabled", TRUE, &h->fastrx, path, error)) { return FALSE; }
    char *a = g_key_file_get_string(kf, "fastrx", "access", NULL);
    if (a) { g_strstrip(a); }
    h->fastrx_access = 1;
    if (a && a[0]) {
      if (!g_ascii_strcasecmp(a, "manager")) { h->fastrx_access = 0; }
      else if (!g_ascii_strcasecmp(a, "lan")) { h->fastrx_access = 1; }
      else if (!g_ascii_strcasecmp(a, "visitors")) { h->fastrx_access = 2; }
      else {
        bad(error, path, "[fastrx] access=%s (manager, lan or visitors)", a);
        g_free(a);
        return FALSE;
      }
    }
    g_free(a);
  }

  /* [record]: on with enabled=true (2026-12-02, Dan: "jak se zapíná? není
   * to zřejmé"); a config without the key records while bands names any */
  char *rb = g_key_file_get_string(kf, "record", "bands", NULL);
  gboolean rec_on = rb && g_strstrip(rb)[0];
  if (!opt_bool(kf, "record", "enabled", rec_on, &rec_on, path, error)) {
    g_free(rb);
    return FALSE;
  }
  /* the directory whether or not it records (2026-12-17, Dan: 100 GB of
   * recordings stood in the disk chart as other programs' while [record]
   * was off); rec_bands alone starts a recording */
  h->rec_dir = g_key_file_get_string(kf, "record", "dir", NULL);
  if (!h->rec_dir || !g_strstrip(h->rec_dir)[0]) {
    g_free(h->rec_dir);
    h->rec_dir = g_strdup("/var/tmp/ionospotter-iq");
  }
  if (rec_on && !(rb && rb[0])) {
    g_free(rb);
    return bad(error, path, "[record] enabled needs bands= (the bands to record)");
  }
  if (rec_on) {
    h->rec_bands = g_strsplit(rb, ",", -1);
    for (char **x = h->rec_bands; *x; x++) { g_strstrip(*x); }
    h->rec_minutes = given(kf, "record", "minutes", NULL)
                         ? g_key_file_get_double(kf, "record", "minutes", NULL) : 10;
    if (h->rec_minutes <= 0) { h->rec_minutes = 10; }
    char *at = g_key_file_get_string(kf, "record", "start_utc", NULL);
    guint hh, mm;
    if (at && sscanf(g_strstrip(at), "%u:%u", &hh, &mm) == 2 && hh < 24 && mm < 60) {
      GDateTime *now = g_date_time_new_now_utc();
      GDateTime *t = g_date_time_new_utc(g_date_time_get_year(now),
                                         g_date_time_get_month(now),
                                         g_date_time_get_day_of_month(now), hh, mm, 0);
      if (g_date_time_compare(t, now) <= 0) {   /* today's is gone: tomorrow */
        GDateTime *t2 = g_date_time_add_days(t, 1);
        g_date_time_unref(t);
        t = t2;
      }
      h->rec_at_us = g_date_time_to_unix(t) * G_USEC_PER_SEC;
      g_date_time_unref(t);
      g_date_time_unref(now);
    }
    g_free(at);
  }
  g_free(rb);

  /* [datalog]: what the decoders saw and decided, for development (datalog.h) */
  if (!opt_bool(kf, "datalog", "enabled", FALSE, &h->datalog_on, path, error)) { return FALSE; }
  {
    char *dd = g_key_file_get_string(kf, "datalog", "dir", NULL);
    h->datalog_dir = dd && g_strstrip(dd)[0] ? g_strdup(dd) : g_strdup("/var/tmp/ionospotter-data");
    g_free(dd);
    char *dw = g_key_file_get_string(kf, "datalog", "what", NULL), *badw = NULL;
    const gboolean wok = skim_hd_datalog_parse_what(dw, &h->datalog_what, &badw);
    g_free(dw);
    if (!wok) {
      gboolean r = bad(error, path, "[datalog] what \"%s\": meta, words, trace, tap, decodes, spots, rbn, phase", badw);
      g_free(badw);
      return r;
    }
    char *dr = g_key_file_get_string(kf, "datalog", "rbn", NULL);
    GPtrArray *hl = g_ptr_array_new();
    char **hp = g_strsplit_set(dr ? dr : "", ", \t", -1);
    for (char **q = hp; *q; q++) {
      if (**q) { g_ptr_array_add(hl, g_strdup(*q)); }
    }
    g_strfreev(hp);
    g_free(dr);
    g_ptr_array_add(hl, NULL);
    h->datalog_rbn = (char **)g_ptr_array_free(hl, FALSE);
    /* the disk 80 % full: stop keeping, or delete the oldest sessions — no other choice */
    char *wf = given(kf, "datalog", "when_full", NULL) ? g_key_file_get_string(kf, "datalog", "when_full", NULL) : NULL;
    if (wf) { g_strstrip(wf); }
    h->datalog_full = !wf || strcmp(wf, "stop") == 0 ? SKIM_DL_FULL_STOP
                      : strcmp(wf, "delete") == 0 ? SKIM_DL_FULL_DELETE : -1;
    if (h->datalog_full < 0) {
      gboolean r = bad(error, path, "[datalog] when_full \"%s\": stop or delete", wf);
      g_free(wf);
      return r;
    }
    g_free(wf);
  }

  gsize n = 0;
  char **keys = g_key_file_get_keys(kf, "bands", &n, NULL);   /* file order */
  /* the matrix: once a band line names a digital mode (or none), the lines
   * decide what each band decodes; before that [ft8] enabled / bands,
   * [js8] enabled / bands and [wspr] enabled did (a file of v0.9.0's
   * predecessors keeps doing what it did) */
  for (gsize i = 0; keys && i < n && !h->digi_matrix; i++) {
    char *v = g_key_file_get_value(kf, "bands", keys[i], NULL);
    char **tk = g_strsplit_set(v ? v : "", ", \t", -1);
    for (char **t = tk; *t && !h->digi_matrix; t++) {
      h->digi_matrix = !strcmp(*t, "ft8") || !strcmp(*t, "ft4") || !strcmp(*t, "js8") ||
                       !strcmp(*t, "wspr") || !strcmp(*t, "jtty") || !strcmp(*t, "ohf") ||
                       !strcmp(*t, "none");
    }
    g_strfreev(tk);
    g_free(v);
  }
  char **rbands[SKIM_ROT_MAX] = { NULL };       /* [rotation]: each set's bands, by name */
  if (!parse_rotation(h, kf, rbands, path, error)) { ok = FALSE; }
  const guint nsets = h->rot_on ? h->nrot : 1;  /* counted set by set; no rotation = one */
  guint s_slots[SKIM_ROT_MAX] = { 0 }, s_ip[SKIM_ROT_MAX][2] = { { 0 } };
  for (gsize i = 0; keys && i < n && ok; i++) {
    if (h->nlisted == SKIM_HD_MAX_LISTED) {
      ok = bad(error, path, "band %s: %d [bands] lines at most", keys[i], SKIM_HD_MAX_LISTED);
      break;
    }
    SkimHdBand *b = &h->listed[h->nlisted];
    char *v = g_key_file_get_value(kf, "bands", keys[i], NULL);
    ok = band_parse(b, keys[i], v, h->engine, path, error);
    g_free(v);
    if (ok && !h->digi_matrix) {               /* the old way: [ft8], [js8], [wspr] */
      b->ft8 = h->ft8 && h->ft8_ft8 && name_listed(h->ft8_bands, b->name);
      b->ft4 = h->ft8 && h->ft8_ft4 && name_listed(h->ft8_bands, b->name);
      b->js8 = h->js8 && name_listed(h->js8_bands, b->name);
      b->wspr = h->wspr;
    }
    for (guint k = 0; ok && k < SKIM_HD_SCHED_N; k++) {   /* [schedule] <band>[.<mode>] */
      char *key = k ? g_strdup_printf("%s.%s", b->name, SKIM_HD_MODE_KEY[k]) : g_strdup(b->name);
      if (given(kf, "schedule", key, NULL)) {
        char *sv = g_key_file_get_string(kf, "schedule", key, NULL), *why = NULL;
        if (!skim_sched_parse(sv, &b->sched[k], &why)) {
          ok = bad(error, path, "[schedule] %s: %s", key, why);
        } else if (skim_sched_uses_sun(&b->sched[k]) && !h->sun_known) {
          ok = bad(error, path, "[schedule] %s = %s: sunrise and sunset need the station's place — "
                   "[station] locator", key, sv);
        }
        g_free(why);
        g_free(sv);
      }
      g_free(key);
    }
    for (guint k = 0; ok && k < h->nlisted; k++) {
      if (strcmp(h->listed[k].name, keys[i]) == 0) {
        ok = bad(error, path, "band %s twice", keys[i]);
      }
    }
    if (!ok) { break; }
    /* a worker's bands ([radio] type=hub) and its fragment's at the hub
     * ([cluster]): each at the rate the hub receives it — the hub's own
     * bitstream's or its second IP's (several, 2026-12-17) */
    const gboolean own = h->rp_skrs || hub_rates || (b->time && h->source == SKIM_HD_SOURCE_MOCK && b->own_rate % h->rate == 0);
    if (b->own_rate && !own) {
      ok = bad(error, path, "band %s: rate= is IonoSpotter's own bitstream's — [rp] stream=skrs "
               "(else a band takes its IP's rate)", keys[i]);
      break;
    }
    b->rate = own ? (b->own_rate ? b->own_rate : h->rate) : b->ip ? h->rp_b_rate : h->rate;
    if (h->rp_skrs) { b->ip = 0; }             /* SKRS has no IPs: every slot from host */
    if (h->rp_split) { b->input = b->ip; }     /* two antennas: the IP names the input */
    {                                          /* [phase.<band>]: its own weight, memories */
      char *grp = g_strdup_printf("phase.%s", keys[i]);
      double v;
      if (given(kf, grp, "fixed_gain_db", NULL)) {
        if (!opt_num(kf, grp, "fixed_gain_db", 0, -40, 40, FALSE, &v, path, error)) { ok = FALSE; }
        b->fixed_gain_db = v;
      }
      if (ok && given(kf, grp, "fixed_phase_deg", NULL)) {
        if (!opt_num(kf, grp, "fixed_phase_deg", 0, -360, 360, FALSE, &v, path, error)) { ok = FALSE; }
        b->fixed_phase_deg = v;
      }
      for (guint k = 0; ok && k < 3; k++) {
        char key[4] = { 'm', (char)('1' + k), 0 };
        char *m = g_key_file_get_string(kf, grp, key, NULL);
        if (m && *g_strstrip(m)) {
          char *e1 = NULL, *e2 = NULL;
          const double g = g_ascii_strtod(m, &e1);
          const double ph = e1 && *e1 == ',' ? g_ascii_strtod(e1 + 1, &e2) : NAN;
          if (isnan(ph) || !e2 || *g_strstrip(e2) || fabs(g) > 40 || fabs(ph) > 360) {
            ok = bad(error, path, "[%s] %s = \"%s\": gain_db,phase_deg", grp, key, m);
          } else {
            b->mem[k][0] = g;
            b->mem[k][1] = ph;
          }
        }
        g_free(m);
      }
      g_free(grp);
      if (!ok) { break; }
    }
    if (b->phased && b->same_ip && h->rp_split) {
      ok = bad(error, path, "band %s: in=12 takes both inputs on one IP — [rp] mode=extended "
               "gives each IP one input (ip=ab phases there)", keys[i]);
      break;
    }
    if (b->phased && b->same_ip) { b->input = 0; }
    if (b->phased) {
      /* a worker's band (@name) is received here, both antennas, and
       * phased on the worker (hub.h SKIM_HD_HUB_F_AB); a worker's own
       * (type=hub) comes from its hub's two antennas, paired */
      if (b->input) {
        ok = bad(error, path, "band %s: ip=ab takes IN1 on IP A and IN2 on IP B — no in=", keys[i]);
      } else if (h->source != SKIM_HD_SOURCE_HPSDR_P1) {
        /* a worker's: its hub's board, nothing to check here; the mock's:
         * a second synthetic antenna (source_mock.c) */
      } else if (!b->same_ip && !h->rp_skrs && h->rate != h->rp_b_rate) {
        ok = bad(error, path, "band %s: ip=ab needs one rate on both IPs — [radio] rate %u, "
                 "[rp] b_rate %u", keys[i], h->rate, h->rp_b_rate);
      }
      if (!ok) { break; }
    }
    for (guint s = 0; s < h->nrot; s++) {
      if (g_strv_contains((const char *const *)rbands[s], b->name)) { h->rot[s].listed |= 1u << h->nlisted; }
    }
    h->nlisted++;
    if (b->off) { continue; }
    guint32 in = 0;                            /* the sets it is received in (none names it: all) */
    for (guint s = 0; s < h->nrot; s++) {
      if (h->rot_on && (h->rot[s].listed & (1u << (h->nlisted - 1)))) { in |= 1u << s; }
    }
    if (!in) { in = (1u << nsets) - 1u; }
#define SETS(s) for (guint s = 0; s < nsets && ok; s++) if (in & (1u << s))
#define SET_IN(s) h->rot_on ? " in the rotation's set " : "", h->rot_on ? h->rot[s].name : ""
    if (h->rp_skrs) {                          /* slots, not IPs: 1 a band, 2 phased */
      const guint need = b->phased ? 2 : 1;
      const SkBoard *sb = sk_board_by_key(h->rp_board);
      const guint slots = board_slots(h, sb);
      SETS(s) {
        if (s_slots[s] + need > slots) {
          ok = bad(error, path, "band %s: the bitstream%s%s%s has %u slots and %u are taken%s%s (a phased "
                   "band takes two)", keys[i], h->rp_fast ? "'s fast variant" : "", sb ? " on the " : "",
                   sb ? sb->name : "", slots, s_slots[s], SET_IN(s));
        }
      }
      if (!ok) { break; }
      if (h->nb == SKIM_HD_MAX_BANDS) {
        ok = bad(error, path, "band %s: %d bands at most", keys[i], SKIM_HD_MAX_BANDS);
        break;
      }
      SETS(s) {
        s_slots[s] += need;
        h->nslots = MAX(h->nslots, s_slots[s]);
        h->rot[s].bands |= 1u << h->nb;
      }
      if (b->phased) { h->nb_phased++; }
      h->band[h->nb++] = *b;
      continue;
    }
    SETS(s) {
      if (b->phased && b->same_ip && s_ip[s][b->ip] + 2 > SKIM_HD_IP_RX) {
        ok = bad(error, path, "band %s: in=12 takes two receivers of IP %c, and %u of its %d are "
                 "taken%s%s", keys[i], b->ip ? 'B' : 'A', s_ip[s][b->ip], SKIM_HD_IP_RX, SET_IN(s));
      } else if (b->phased && !b->same_ip && s_ip[s][1] == SKIM_HD_IP_RX) {
        ok = bad(error, path, "band %s: ip=ab takes a receiver on IP B too, and its %d are taken%s%s",
                 keys[i], SKIM_HD_IP_RX, SET_IN(s));
      } else if (s_ip[s][b->ip] == SKIM_HD_IP_RX) {
        ok = bad(error, path, "band %s: %d receivers an IP at most (IP %c)%s%s — put off on another "
                 "band%s", keys[i], SKIM_HD_IP_RX, b->ip ? 'B' : 'A', SET_IN(s),
                 b->ip ? "" : ", or ip=b to take it from the board's second IP");
      }
    }
    if (!ok) { break; }
    if (b->ip && h->source != SKIM_HD_SOURCE_HPSDR_P1) {
      ok = bad(error, path, "band %s: ip=b is a Red Pitaya's second IP (type=hpsdr-p1 only)",
               keys[i]);
      break;
    }
    if (h->nb == SKIM_HD_MAX_BANDS) {            /* more bands than both IPs' receivers: a rotation's */
      ok = bad(error, path, "band %s: %d bands at most", keys[i], SKIM_HD_MAX_BANDS);
      break;
    }
    SETS(s) {
      s_ip[s][b->ip]++;
      if (b->phased) { s_ip[s][b->same_ip ? b->ip : 1]++; }   /* the IN2 receiver */
      for (guint k = 0; k < 2; k++) { h->nb_ip[k] = MAX(h->nb_ip[k], s_ip[s][k]); }
      h->rot[s].bands |= 1u << h->nb;
    }
    if (b->phased) { h->nb_phased++; }
    h->band[h->nb++] = *b;
  }
#undef SETS
#undef SET_IN
  g_strfreev(keys);
  for (guint s = 0; s < h->nrot; s++) {        /* each set: bands listed, one of them received */
    for (char **x = rbands[s]; h->rot_on && ok && *x; x++) {
      gboolean found = FALSE;
      for (guint k = 0; k < h->nlisted && !found; k++) { found = strcmp(h->listed[k].name, *x) == 0; }
      if (!found) { ok = bad(error, path, "[rotation] %s: \"%s\" is no band in [bands]", h->rot[s].name, *x); }
    }
    g_strfreev(rbands[s]);
    /* a worker's sets may hold none of its bands (the hub's others) — in its
     * config and in the fragment the hub reads back (hub_rates: both) */
    if (ok && h->rot_on && !hub_rates && !h->rot[s].bands) {
      ok = bad(error, path, "[rotation] %s: no band is received in it", h->rot[s].name);
    }
    if (ok && h->rot_on && s_ip[s][1] && !s_ip[s][0]) {
      ok = bad(error, path, "[rotation] %s: every band is ip=b — IP A needs one in each set", h->rot[s].name);
    }
  }
  if (ok && h->rp_board) {                     /* the board the manager named: its IPs, its rate */
    char *why = skim_hd_config_board_misfit(h, h->rp_board);
    if (why) { ok = bad(error, path, "%s", why); }
    g_free(why);
  }
  {                                            /* [schedule]: each key a band (and mode) listed */
    gsize ns = 0;
    char **sk = g_key_file_get_keys(kf, "schedule", &ns, NULL);
    for (gsize i = 0; ok && sk && i < ns; i++) {
      char *dot = strrchr(sk[i], '.');
      char *bn = dot ? g_strndup(sk[i], (gsize)(dot - sk[i])) : g_strdup(sk[i]);
      gboolean found = FALSE, mode_ok = !dot;
      for (guint k = 1; dot && k < SKIM_HD_SCHED_N; k++) { mode_ok |= strcmp(dot + 1, SKIM_HD_MODE_KEY[k]) == 0; }
      for (guint k = 0; k < h->nlisted && !found; k++) { found = strcmp(h->listed[k].name, bn) == 0; }
      if (!found || !mode_ok) {
        ok = bad(error, path, "[schedule] %s: %s", sk[i],
                 !found ? "no such band in [bands]" : "a mode is cw, rtty, ft8, ft4, js8 or wspr");
      }
      g_free(bn);
    }
    g_strfreev(sk);
  }
  if (ok) {                                    /* what runs, from the bands received */
    gboolean a8 = FALSE, a4 = FALSE, aj = FALSE, aw = FALSE;
    h->jtty = h->ohf = h->time = FALSE;
    for (guint i = 0; i < h->nb; i++) {
      h->jtty |= h->band[i].jtty;
      h->ohf |= h->band[i].ohf;
      h->time |= h->band[i].time;
      a8 |= h->band[i].ft8;
      a4 |= h->band[i].ft4;
      aj |= h->band[i].js8;
      aw |= h->band[i].wspr;
    }
    for (guint i = 0; i < h->nlisted; i++) {
      for (guint k = 0; k < SKIM_HD_SCHED_N; k++) { h->any_sched |= h->listed[i].sched[k].n > 0; }
    }
    if (h->digi_matrix) {
      h->ft8 = a8 || a4;
      h->ft8_ft8 = a8;
      h->ft8_ft4 = a4;
      h->js8 = aj;
      h->wspr = aw;
    }
    /* where each mode goes (Dan, 2026-11-28: one matrix in Settings → Feed):
     * [feed] telnet/rbn/pskreporter/wsprnet/archive; a key left out takes
     * the keys of before (their own defaults: the feed takes RTTY, FT8/FT4
     * and JS8), an upload never asked about is on — every mode where it can
     * go. WSPR had no way to the telnet feed before: on. */
    const gboolean up8 = given(kf, "ft8", "upload", NULL) ? h->ft8_upload : TRUE;
    const gboolean upj = given(kf, "js8", "upload", NULL) ? h->js8_upload : TRUE;
    const gboolean upw = given(kf, "wspr", "upload", NULL) ? h->wspr_upload : TRUE;
    const guint was[SKIM_HD_TO_N] = {
      SKIM_HD_R_CW | (h->feed_rtty ? SKIM_HD_R_RTTY : 0) | (h->ft8_feed ? SKIM_HD_R_FT8 | SKIM_HD_R_FT4 : 0) |
          (h->js8_feed ? SKIM_HD_R_JS8 : 0) | SKIM_HD_R_WSPR | SKIM_HD_R_JTTY | SKIM_HD_R_OHF,
      SKIM_HD_R_CW | (h->feed_rtty ? SKIM_HD_R_RTTY : 0),
      (up8 ? SKIM_HD_R_FT8 | SKIM_HD_R_FT4 : 0) | (upj ? SKIM_HD_R_JS8 : 0) | SKIM_HD_R_OHF | SKIM_HD_R_JTTY,
      upw ? SKIM_HD_R_WSPR : 0,
      SKIM_HD_R_ALL,
      SKIM_HD_R_ALL,                           /* the IonoSpotter Server: every mode */
      SKIM_HD_R_OHF | SKIM_HD_R_JS8,           /* APRS-IS: while [aprsis] is on    */
      SKIM_HD_R_OHF,                           /* SondeHub: while [sondehub] is on */
      SKIM_HD_R_OHF,                           /* ohfd.org: while [ohfd_org] is on  */
    };
    for (guint t = 0; ok && t < SKIM_HD_TO_N; t++) {
      h->route[t] = was[t] & SKIM_HD_TO_CAN[t];
      if (!given(kf, "feed", SKIM_HD_TO_KEY[t], NULL)) { continue; }
      char *v = g_key_file_get_string(kf, "feed", SKIM_HD_TO_KEY[t], NULL);
      char **m = g_strsplit_set(v ? v : "", ", ", -1);
      guint bits = 0;
      for (char **x = m; ok && *x; x++) {
        if (!**x || g_ascii_strcasecmp(*x, "none") == 0) { continue; }
        const guint b = skim_hd_mode_bit(*x);
        if (!b) {
          ok = bad(error, path, "[feed] %s: \"%s\" is no mode (CW, RTTY, FT8, FT4, JS8, WSPR, JTTY, OHF, or none)",
                   SKIM_HD_TO_KEY[t], *x);
        } else if (!(b & SKIM_HD_TO_CAN[t])) {
          char *can = skim_hd_route_modes(SKIM_HD_TO_CAN[t]);
          ok = bad(error, path, "[feed] %s: %s cannot go there (%s)", SKIM_HD_TO_KEY[t], *x, can);
          g_free(can);
        }
        bits |= b;
      }
      g_strfreev(m);
      g_free(v);
      h->route[t] = bits;
    }
    /* the switches of before, as the code reads them; an upload needs the
     * station's call and locator — without them it stays off, and the page
     * and the log say why */
    const gboolean nocall = !h->feed_call || !*h->feed_call || !h->locator[0];
    const guint *r = h->route;
    h->feed_rtty = (r[SKIM_HD_TO_TELNET] & SKIM_HD_R_RTTY) != 0;
    h->ft8_feed = (r[SKIM_HD_TO_TELNET] & (SKIM_HD_R_FT8 | SKIM_HD_R_FT4)) != 0;
    h->js8_feed = (r[SKIM_HD_TO_TELNET] & SKIM_HD_R_JS8) != 0;
    h->upload_no_station = nocall && ((h->ft8 && (r[SKIM_HD_TO_PSKR] & (SKIM_HD_R_FT8 | SKIM_HD_R_FT4))) ||
                                      (h->js8 && (r[SKIM_HD_TO_PSKR] & SKIM_HD_R_JS8)) ||
                                      (r[SKIM_HD_TO_PSKR] & (SKIM_HD_R_CW | SKIM_HD_R_RTTY)) ||
                                      (h->wspr && (r[SKIM_HD_TO_PSKR] & SKIM_HD_R_WSPR)) ||
                                      (h->ohf && (r[SKIM_HD_TO_PSKR] & SKIM_HD_R_OHF)) ||
                                      (h->jtty && (r[SKIM_HD_TO_PSKR] & SKIM_HD_R_JTTY)) ||
                                      (h->wspr && (r[SKIM_HD_TO_WSPRNET] & SKIM_HD_R_WSPR)));
    h->ft8_upload = !nocall && (r[SKIM_HD_TO_PSKR] & (SKIM_HD_R_FT8 | SKIM_HD_R_FT4));
    h->js8_upload = !nocall && (r[SKIM_HD_TO_PSKR] & SKIM_HD_R_JS8);
    /* CW, RTTY (the spots the feed sends, ours and our workers'), WSPR, OHF
     * and JTTY to PSK Reporter: the modes, 0 = none */
    h->pskr_more = nocall ? 0
                          : r[SKIM_HD_TO_PSKR] & (SKIM_HD_R_CW | SKIM_HD_R_RTTY | SKIM_HD_R_WSPR | SKIM_HD_R_OHF |
                                                  SKIM_HD_R_JTTY);
    h->wspr_upload = !nocall && (r[SKIM_HD_TO_WSPRNET] & SKIM_HD_R_WSPR);
  }
  /* a worker learns its bands from its hub: none of its own is fine; and
   * the fast variant can run its fast receivers alone (on a Zynq-7010 it
   * has no band slot beside them — docs/BOARDS.md "Fast RX alone") */
  const gboolean fast_alone = h->source == SKIM_HD_SOURCE_HPSDR_P1 && h->rp_skrs && h->rp_fast;
  if (ok && h->nlisted == 0 && h->source != SKIM_HD_SOURCE_HUB && !fast_alone) {
    ok = bad(error, path, "no [bands] entries");
  }
  if (ok && h->nlisted && h->nb == 0 && !fast_alone) { ok = bad(error, path, "every band is off"); }
  /* (a worker took bands of one rate until 2026-12-17 — Dan: "160m and 10m:
   * one worker (@hra2) takes one rate"; each band goes at its own rate, the
   * worker's config takes them: hub.c pick_bands, HELLO rates=1) */
  /* 384 kHz: the board's ARM reads and sends 4 receivers an IP with room
   * to spare (docs/REDPITAYA.md, F0 and agent 0.3) — more is not measured */
  for (guint ip = 0; ok && ip < 2 && h->source == SKIM_HD_SOURCE_HPSDR_P1 && !h->rp_skrs; ip++) {
    const guint r = ip ? h->rp_b_rate : h->rate;
    if (r == 384000 && h->nb_ip[ip] > SKIM_HD_IP_RX_384) {
      ok = bad(error, path, "IP %c at 384 kHz: %u receivers at most (%u asked) — the Red Pitaya's "
               "ARM; 192 kHz takes %u", ip ? 'B' : 'A', SKIM_HD_IP_RX_384, h->nb_ip[ip], SKIM_HD_IP_RX);
    }
  }
  if (ok && h->nb_ip[1] && !h->nb_ip[0]) {
    ok = bad(error, path, "every band is ip=b — then IP B is the only one: put its address in "
             "[radio] host and drop ip=b");
  }
  /* [js8] bands: each a band received (the old way only) */
  for (char **x = h->digi_matrix ? NULL : h->js8_bands; ok && x && *x; x++) {
    gboolean found = FALSE;
    for (guint i = 0; i < h->nb && !found; i++) { found = strcmp(h->band[i].name, *x) == 0; }
    if (!found && h->source != SKIM_HD_SOURCE_HUB) {
      ok = bad(error, path, "[js8] bands: \"%s\" is no band received ([bands])", *x);
    }
  }
  /* [ft8] bands: each a band received (the old way only) */
  for (char **x = h->digi_matrix ? NULL : h->ft8_bands; ok && x && *x; x++) {
    gboolean found = FALSE;
    for (guint i = 0; i < h->nb && !found; i++) { found = strcmp(h->band[i].name, *x) == 0; }
    if (!found && h->source != SKIM_HD_SOURCE_HUB) {
      ok = bad(error, path, "[ft8] bands: \"%s\" is no band received ([bands])", *x);
    }
  }
  for (guint i = 0; ok && i < h->nb; i++) {
    if (h->band[i].worker[0] && h->source == SKIM_HD_SOURCE_HUB) {
      ok = bad(error, path, "band %s: a worker cannot pass a band on (@%s)", h->band[i].name,
               h->band[i].worker);
    } else if (h->band[i].worker[0] && h->hub_port <= 0) {
      ok = bad(error, path, "band %s: @%s needs the hub server ([hub] port is 0)",
               h->band[i].name, h->band[i].worker);
    }
  }
  if (ok) { ok = parse_share(h, kf, path, error); }
  return ok;
}

gboolean skim_hd_config_parse(SkimHdConfig *cfg, const char *text, gsize len,
                              const char *path, GError **error) {
  memset(cfg, 0, sizeof(*cfg));
  cfg->path = g_strdup(path);
  GKeyFile *kf = g_key_file_new();
  gboolean ok = g_key_file_load_from_data(kf, text, len, G_KEY_FILE_NONE, error);
  if (!ok) {
    g_prefix_error(error, "%s: ", path);
  } else {
    ok = parse(cfg, kf, error);
  }
  g_key_file_free(kf);
  if (!ok) { skim_hd_config_clear(cfg); }
  return ok;
}

gboolean skim_hd_config_load(SkimHdConfig *cfg, const char *path, GError **error) {
  char *text = NULL;
  gsize len = 0;
  if (!g_file_get_contents(path, &text, &len, error)) {
    memset(cfg, 0, sizeof(*cfg));
    return FALSE;
  }
  const gboolean ok = skim_hd_config_parse(cfg, text, len, path, error);
  g_free(text);
  return ok;
}

/* ---- editing ------------------------------------------------------------------- */

const char *const SKIM_HD_EDITABLE[] = {
  "radio.type", "radio.host", "radio.rate", "radio.clock_ppm", "rp.mode", "rp.stream", "rp.b_host", "rp.b_rate",
  "rp.in1_name", "rp.in2_name", "rp.board", "rp.fs_dbm", "rp.auto_update", "phase.mode", "phase.digital", "phase.merged_wspr", "phase.merged_jtty", "phase.merged_ohf",
  "ohf.dials", "ohf.narrow", "ohf.deep", "ohf.save", "ohf.keep_days", "ohf.max_mb",
  "bands", "schedule", "rotation", "rotation.enabled",
  "decode.engine", "decode.log", "decode.suppress_cw_on_rtty", "decode.rtty_adaptive",
  "decode.rtty_adaptive_spots", "decode.rtty_adaptive_minutes", "decode.v4_workers", "decode.v4_guard",
  "decode.engine_threads",
  "decode.rtty_engine", "decode.rtty_deep_hop", "decode.rtty_extractor",
  "decode.extractor", "decode.extractor_shadow", "decode.extractor_shadow2", "decode.rtty_extractor_shadow",
  "feed.call", "feed.port", "feed.rtty", "feed.address", "page.banner_text", "page.offline_text", "link.origins", "link.app",
  "mqtt.enabled", "mqtt.broker", "mqtt.topic", "mqtt.prefix", "mqtt.suffix",
  "mqtt.topic2", "mqtt.prefix2", "mqtt.suffix2",
  "feed.telnet", "feed.rbn", "feed.pskreporter", "feed.wsprnet", "feed.archive", "feed.server",
  "feed.aprsis", "feed.sondehub", "aprsis.enabled", "aprsis.call", "aprsis.server", "sondehub.enabled",
  "sondehub.url", "feed.ohfd_org", "ohfd_org.enabled", "ohfd_org.url", "ohfd_org.web_url", "ohfd_org.rig",
  "ohfd_org.antenna", "inbox.enabled", "inbox.calls", "inbox.groups", "ncdxf.enabled", "ncdxf.list",
  "server.enabled", "server.url", "server.waterfall", "server.name", "server.kbps",
  "rbn.enabled", "rbn.port", "rbn.delay_s", "rbn.name", "rbn.qth", "rbn.level", "rbn.ft_port", "rbn.ft_host",
  "peers.enabled", "peers.hosts", "hub.enabled", "hub.name", "hub.port", "hub.join", "hub.join_bands", "station.locator",
  "status.console", "status.console_s", "status.http_port", "status.https_port", "status.https_cert", "status.https_key",
  "record.enabled", "record.bands", "record.minutes", "record.dir", "record.start_utc",
  "datalog.enabled", "datalog.dir", "datalog.what", "datalog.rbn", "datalog.when_full",
  "archive.enabled", "archive.dir", "db.enabled", "db.dir", "db.keep_days", "db.analysis", "db.keep_analysis_days", "db.pack_after_days", "db.candidates", "visitors.login", "visitors.free_from",
  "access.enabled", "access.per_ip", "access.users", "access.max_min", "access.busy_min", "fastrx.enabled", "fastrx.access", "share.enabled", "share.bands", "share.default_input", "share.clients", "share.mbps", "ntp.enabled", "ntp.port", "ntp.path_us", "cpu.turbo", "cpu.max_mhz",
  "voacap.enabled", "voacap.power_w", "voacap.gain_dbi", "voacap.noise", "voacap.min_angle", "voacap.req_snr",
  "voacap.ssn",
  "thermal.enabled", "thermal.limit_c", "thermal.average_min",
  "thermal.restore_margin_c", "thermal.probe_every_min", "thermal.probe_min", "thermal.fpga_limit_c",
  "thermal.fpga_restore_margin_c",
  "idle.enabled", "idle.after_min", "idle.probe_every_min", "idle.probe_min",
  "filter.call_enabled", "filter.call", "filter.regex", "filter.mycall", "filter.mycall_diff",
  "filter.bad_enabled", "filter.bad", "filter.good_enabled", "filter.good",
  "rtty_palette.open_on_spot", "rtty_palette.bandwidth", "rtty_palette.autotune", "rtty_palette.afc",
  "rtty_palette.afc_max_hz", "rtty_palette.afc_rate", "rtty_palette.reverse", "rtty_palette.usos",
  "rtty_palette.squelch_db", "rtty_palette.second_decoder", "rtty_palette.clean", "rtty_palette.sound",
  "wspr.enabled", "wspr.upload", "wspr.call", "wspr.locator", "wspr.deep", "wspr.subtract",
  "ft8.enabled", "ft8.ft8", "ft8.ft4", "ft8.feed", "ft8.depth", "ft8.lo_hz", "ft8.hi_hz",
  "ft8.threads", "ft8.bands", "ft8.upload", "ft8.call", "ft8.locator",
  "js8.enabled", "js8.submodes", "js8.feed", "js8.lo_hz", "js8.hi_hz", "js8.threads",
  "js8.bands", "js8.serve", "js8.clean", "js8.upload",
  "update.mode", "update.hour_utc", "update.follow_hub",
  NULL,
};

char *skim_hd_config_rtty_palette_json(const SkimHdConfig *c) {
  const char *const T = "true", *const F = "false";
#define B(x) (c->rtty_palette.x ? T : F)
  return g_strdup_printf("{\"open_on_spot\":%s,\"bandwidth\":%u,\"autotune\":%s,\"afc\":%s,"
                         "\"afc_max_hz\":%u,\"afc_rate\":%u,\"reverse\":%s,\"usos\":%s,"
                         "\"squelch_db\":%u,\"second_decoder\":%s,\"clean\":%s,\"sound\":%s}",
                         B(open_on_spot), c->rtty_palette.bandwidth, B(autotune), B(afc),
                         c->rtty_palette.afc_max_hz, c->rtty_palette.afc_rate, B(reverse), B(usos),
                         c->rtty_palette.squelch_db, B(second_decoder), B(clean), B(sound));
#undef B
}

static gboolean editable(const char *key) {
  for (const char *const *k = SKIM_HD_EDITABLE; *k; k++) {
    if (strcmp(*k, key) == 0) { return TRUE; }
  }
  return FALSE;
}

char *skim_hd_config_origin(const char *text, gboolean with_path) {
  if (!text || !g_str_is_ascii(text)) { return NULL; }
  GUri *u = g_uri_parse(text, G_URI_FLAGS_NONE, NULL);
  if (!u) { return NULL; }
  const char *sch = g_uri_get_scheme(u), *host = g_uri_get_host(u), *p = g_uri_get_path(u);
  const gboolean http = sch && strcmp(sch, "http") == 0, https = sch && strcmp(sch, "https") == 0;
  gboolean ok = (http || https) && host && host[0] && !g_uri_get_userinfo(u);
  for (const char *x = host; ok && *x; x++) { ok = g_ascii_isalnum(*x) || strchr(".-:_", *x) != NULL; }
  if (ok && !with_path) {
    ok = (!p || !p[0] || strcmp(p, "/") == 0) && !g_uri_get_query(u) && !g_uri_get_fragment(u);
  }
  char *out = NULL;
  if (ok) {
    char *lh = g_ascii_strdown(host, -1);
    const gboolean v6 = strchr(lh, ':') != NULL;
    const int port = g_uri_get_port(u);
    GString *o = g_string_new(NULL);
    g_string_append_printf(o, "%s://%s%s%s", sch, v6 ? "[" : "", lh, v6 ? "]" : "");
    if (port > 0 && port != (http ? 80 : 443)) { g_string_append_printf(o, ":%d", port); }
    out = g_string_free(o, FALSE);
    g_free(lh);
  }
  g_uri_unref(u);
  return out;
}

char *skim_hd_config_apply_form(const char *text, gsize len, GHashTable *form,
                                GError **error) {
  GKeyFile *kf = g_key_file_new();
  if (!g_key_file_load_from_data(kf, text, len,
                                 G_KEY_FILE_KEEP_COMMENTS, error)) {
    g_key_file_free(kf);
    return NULL;
  }
  GHashTableIter it;
  gpointer kp, vp;
  gboolean ok = TRUE;
  g_hash_table_iter_init(&it, form);
  while (ok && g_hash_table_iter_next(&it, &kp, &vp)) {
    const char *key = kp, *val = vp;
    if (!editable(key)) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                  "\"%s\" is not a setting the page may change", key);
      ok = FALSE;
    } else if (!strcmp(key, "bands") || !strcmp(key, "schedule") || !strcmp(key, "rotation")) {
      /* the whole group: [bands] in receiver order, [schedule] as the matrix has it,
       * [rotation] its sets (its switch is a key of its own) */
      const char *grp = key;
      gsize n = 0;
      char **old = g_key_file_get_keys(kf, grp, &n, NULL);
      for (gsize i = 0; old && i < n; i++) {
        if (grp[0] == 'r' && !strcmp(old[i], "enabled")) { continue; }
        g_key_file_remove_key(kf, grp, old[i], NULL);
      }
      g_strfreev(old);
      char **lines = g_strsplit_set(val, "\r\n", -1);
      for (char **l = lines; *l && ok; l++) {
        char *line = g_strstrip(*l);
        if (!*line) { continue; }
        char *eq = strchr(line, '=');
        if (!eq || eq == line) {
          g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                      grp[0] == 'b' ? "band \"%s\": name=centre Hz [modes]"
                      : grp[0] == 'r' ? "rotation \"%s\": set=start bands"
                                    : "schedule \"%s\": band[.mode]=windows", line);
          ok = FALSE;
          break;
        }
        *eq = '\0';
        if (grp[0] == 'r' && !strcmp(g_strstrip(line), "enabled")) {
          g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "rotation: a set cannot be named enabled");
          ok = FALSE;
          break;
        }
        g_key_file_set_value(kf, grp, g_strstrip(line), g_strstrip(eq + 1));
      }
      g_strfreev(lines);
    } else if (strcmp(key, "page.banner_text") == 0 || strcmp(key, "page.offline_text") == 0) {
      /* the page's words keep their lines: the file gets them escaped (\n) */
      char *v = g_strdup(val), *o = v;
      for (const char *x = val; *x; x++) { if (*x != '\r') { *o++ = *x; } }   /* CRLF → LF */
      *o = 0;
      g_key_file_set_string(kf, "page", key + 5, g_strstrip(v));
      g_free(v);
    } else if (strpbrk(val, "\r\n")) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                  "%s: one line only", key);
      ok = FALSE;
    } else {
      char *group = g_strndup(key, (gsize)(strchr(key, '.') - key));
      /* a call and a locator go into the file in capitals */
      char *v = strcmp(key, "feed.call") == 0 || strcmp(key, "station.locator") == 0 ||
                        strcmp(key, "wspr.call") == 0 || strcmp(key, "wspr.locator") == 0 ||
                        strcmp(key, "ft8.call") == 0 || strcmp(key, "ft8.locator") == 0
                    ? g_ascii_strup(val, -1) : g_strdup(val);
      g_key_file_set_value(kf, group, strchr(key, '.') + 1, v);
      g_free(v);
      g_free(group);
    }
  }
  char *out = ok ? g_key_file_to_data(kf, NULL, NULL) : NULL;
  g_key_file_free(kf);
  return out;
}

char *skim_hd_config_import(const char *cur, gsize cur_len, const char *in_text, gsize in_len,
                            GError **error) {
  GKeyFile *in = g_key_file_new(), *now = g_key_file_new();
  char *out = NULL;
  if (!g_key_file_load_from_data(in, in_text, in_len, G_KEY_FILE_KEEP_COMMENTS, error)) {
    g_prefix_error(error, "the imported file: ");
  } else {
    g_key_file_load_from_data(now, cur, cur_len, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_remove_group(in, "web", NULL);
    gsize n = 0;
    char **keys = g_key_file_get_keys(now, "web", &n, NULL);
    for (gsize i = 0; keys && i < n; i++) {
      char *v = g_key_file_get_value(now, "web", keys[i], NULL);
      g_key_file_set_value(in, "web", keys[i], v);
      g_free(v);
    }
    g_strfreev(keys);
    out = g_key_file_to_data(in, NULL, NULL);
  }
  g_key_file_free(in);
  g_key_file_free(now);
  return out;
}

/* ---- hub and worker ------------------------------------------------------------- */

/* A worker gets its hub's whole config (Dan, 2026-12-16: "předávat i
 * konfiguraci … všechna nastavení pečlivě projít a nic neopomenout"): every
 * group but these — so a group added later is shared by default. The hub's
 * radio, board and hub server; its peers (read once, at the hub); its page
 * and who may see it; its outward services (the RBN port, the archive, the
 * IonoSpotter Server, IQ recording — the hub records the IQ itself); the
 * page's own settings. */
const char *const SKIM_HD_CLUSTER_KEEP[] = {
  "radio", "rp", "hub", "peers", "status", "web", "visitors", "access", "fastrx", "share", "ntp", "link",
  "page", "server", "voacap", "rtty_palette", "rbn", "archive", "record", "mqtt", "aprsis", "sondehub", "ohfd_org", NULL,
};
/* … a shared group's keys each side keeps: the feed's port and address,
 * where its own logs and databases lie, the RBN's raw feed the hub records */
const char *const SKIM_HD_CLUSTER_KEEP_KEYS[] = {
  "feed.port", "feed.address", "datalog.dir", "datalog.rbn", "db.dir", NULL,
};
/* … and what a worker never does: the hub sends every spot on, uploads,
 * archives and keeps it in its database — the worker's go up the link */
const char *const SKIM_HD_CLUSTER_OFF[][2] = {
  { "feed.port", "0" },          { "feed.rbn", "none" },        { "feed.pskreporter", "none" },
  { "feed.wsprnet", "none" },    { "feed.archive", "none" },    { "feed.server", "none" },
  { "rbn.enabled", "false" },    { "archive.enabled", "false" }, { "db.enabled", "false" },
  { "server.enabled", "false" }, { "peers.enabled", "false" },  { "record.enabled", "false" },
  { "voacap.enabled", "false" }, { "ft8.upload", "false" },     { "js8.upload", "false" },
  { "wspr.upload", "false" },    { "datalog.rbn", "" },         { "ohf.save", "false" },   /* the hub keeps them */
  { "feed.aprsis", "none" },     { "feed.sondehub", "none" },   { "aprsis.enabled", "false" },  /* the hub igates */
  { "sondehub.enabled", "false" }, { "feed.ohfd_org", "none" }, { "ohfd_org.enabled", "false" },
  { "ncdxf.enabled", "false" },  { "ncdxf.list", "false" },  /* the hub has the IQ of every band: it measures the beacons */
  { "inbox.enabled", "false" },  /* the hub keeps the station's messages: its decoders get the worker's frames */
  { NULL, NULL },
};

static gboolean cluster_keep_group(const char *g) {
  return g_strv_contains(SKIM_HD_CLUSTER_KEEP, g) || g_str_has_prefix(g, "phase.");
}

static gboolean cluster_keep_key(const char *g, const char *k) {
  for (const char *const *p = SKIM_HD_CLUSTER_KEEP_KEYS; *p; p++) {
    const char *dot = strchr(*p, '.');
    if (strlen(g) == (gsize)(dot - *p) && strncmp(*p, g, (gsize)(dot - *p)) == 0 && strcmp(dot + 1, k) == 0) {
      return TRUE;
    }
  }
  return FALSE;
}

char *skim_hd_config_worker_fragment(const char *hub_text, gsize len, const char *worker) {
  return skim_hd_config_worker_fragment_mask(hub_text, len, worker, 0, TRUE, NULL);
}

char *skim_hd_config_worker_fragment_mask(const char *hub_text, gsize len, const char *worker,
                                          guint32 mask, gboolean ab, const char *const *good) {
  SkimHdConfig c;
  if (!skim_hd_config_parse(&c, hub_text, len, "hub", NULL)) { return NULL; }
  GKeyFile *in = g_key_file_new();
  g_key_file_load_from_data(in, hub_text, len, G_KEY_FILE_NONE, NULL);
  GString *o = g_string_new(NULL);
  guint n = 0;
  /* [radio] rate = its first band's; a band at another rate says its own
   * (rate=, which a worker takes, [cluster]) — one rate, none: an older
   * worker reads it as before */
  guint wrate = c.rate;
  /* mask = the bands the hub gave it (named and offered); 0 = by name */
#define FRAG_HAS(i) (mask ? ((i) < 32 && (mask & (1u << (i)))) : g_strcmp0(c.band[i].worker, worker) == 0)
  for (guint i = 0; i < c.nb; i++) {
    if (FRAG_HAS(i)) { wrate = c.band[i].rate; break; }
  }
  /* [cluster]: a hub of the whole config (the worker merges by it); the
   * names are [A-Za-z0-9._-] (parse and the HELLO check them) */
  g_string_append_printf(o, "# from the hub %s for the worker %s: its whole config but the hub's own "
                         "machine (docs/HUB.md \"The cluster\")\n[cluster]\nversion=1\nhub=%s\nworker=%s\n"
                         "[radio]\nrate=%u\n[bands]\n", c.hub_name, worker, c.hub_name, worker, wrate);
  GPtrArray *names = g_ptr_array_new(), *phased = g_ptr_array_new();
  for (guint i = 0; i < c.nb; i++) {
    SkimHdBand b = c.band[i];
    if (!FRAG_HAS(i)) { continue; }
    b.worker[0] = '\0';
    b.ip = b.input = 0;                       /* the board's layout stays at the hub, */
    b.phased = b.phased && ab;                /* the phasing goes: " ip=ab" — its A and B */
    b.same_ip = FALSE;                        /* come paired (hub.h SKIM_HD_HUB_F_AB) */
    b.own_rate = c.band[i].rate != wrate ? c.band[i].rate : 0;
    char *m = skim_hd_band_modes(&b, c.engine);
    g_string_append_printf(o, "%s=%.0f %s\n", b.name, b.centre_hz, m);
    g_free(m);
    g_ptr_array_add(names, c.band[i].name);
    if (b.phased) { g_ptr_array_add(phased, c.band[i].name); }
    n++;
  }
#undef FRAG_HAS
  g_ptr_array_add(names, NULL);
  /* [phase.<band>] of the bands it phases: the saved Fixed weight, the
   * memories (the rest of [phase.*] is the hub's: its other bands) */
  for (guint i = 0; i < phased->len; i++) {
    char *g = g_strdup_printf("phase.%s", (const char *)phased->pdata[i]);
    gsize nk = 0;
    char **keys = g_key_file_get_keys(in, g, &nk, NULL);
    if (keys && nk) {
      g_string_append_printf(o, "[%s]\n", g);
      for (gsize k = 0; k < nk; k++) {
        char *v = g_key_file_get_value(in, g, keys[k], NULL);
        g_string_append_printf(o, "%s=%s\n", keys[k], v ? v : "");
        g_free(v);
      }
    }
    g_strfreev(keys);
    g_free(g);
  }
  g_ptr_array_free(phased, TRUE);
  /* [schedule]: the keys of its bands ("40m", "40m.ft8") */
  gsize nk = 0;
  char **keys = g_key_file_get_keys(in, "schedule", &nk, NULL);
  gboolean sched = FALSE;
  for (gsize i = 0; keys && i < nk; i++) {
    char *bn = g_strndup(keys[i], strcspn(keys[i], "."));
    if (g_strv_contains((const char *const *)names->pdata, bn)) {
      char *v = g_key_file_get_value(in, "schedule", keys[i], NULL);
      if (!sched) { g_string_append(o, "[schedule]\n"); }
      sched = TRUE;
      g_string_append_printf(o, "%s=%s\n", keys[i], v ? v : "");
      g_free(v);
    }
    g_free(bn);
  }
  g_strfreev(keys);
  /* [rotation]: the hub's sets with its bands alone — an empty one stays (its
   * bands rest then), a band of its no set names is on all the time there too */
  if (c.rot_on) {
    g_string_append(o, "[rotation]\nenabled=true\n");
    for (guint s = 0; s < c.nrot; s++) {
      char *st = skim_rot_start_text(&c.rot[s]);
      g_string_append_printf(o, "%s=%s%s", c.rot[s].name, st, c.rot[s].weekend ? " weekend" : "");
      g_free(st);
      for (guint i = 0, k = 0; i < c.nlisted; i++) {
        if (!(c.rot[s].listed & (1u << i)) || c.listed[i].off ||
            !g_strv_contains((const char *const *)names->pdata, c.listed[i].name)) { continue; }
        g_string_append_printf(o, "%s%s", k++ ? "," : " ", c.listed[i].name);
      }
      g_string_append_c(o, '\n');
    }
  }
  g_ptr_array_free(names, TRUE);
  /* every other group as the hub has it, its own keys left out */
  char **groups = g_key_file_get_groups(in, NULL);
  gboolean filter = FALSE;
  for (char **g = groups; g && *g; g++) {
    if (!strcmp(*g, "bands") || !strcmp(*g, "schedule") || !strcmp(*g, "rotation") || !strcmp(*g, "cluster") ||
        cluster_keep_group(*g)) {
      continue;
    }
    g_string_append_printf(o, "[%s]\n", *g);
    filter |= strcmp(*g, "filter") == 0;
    keys = g_key_file_get_keys(in, *g, &nk, NULL);
    for (gsize i = 0; keys && i < nk; i++) {
      if (cluster_keep_key(*g, keys[i])) { continue; }
      if (good && !strcmp(*g, "filter") && (!strcmp(keys[i], "good") || !strcmp(keys[i], "good_enabled"))) {
        continue;                                  /* written whole below */
      }
      char *v = g_key_file_get_value(in, *g, keys[i], NULL);
      g_string_append_printf(o, "%s=%s\n", keys[i], v ? v : "");
      g_free(v);
    }
    g_strfreev(keys);
    /* the good calls: [filter] good and the file the hub's page uploaded */
    if (good && !strcmp(*g, "filter") && good[0]) {
      char *gl = g_strjoinv(" ", (char **)good);
      g_string_append_printf(o, "good_enabled=true\ngood=%s\n", gl);
      g_free(gl);
    }
  }
  if (!filter && good && good[0]) {
    char *gl = g_strjoinv(" ", (char **)good);
    g_string_append_printf(o, "[filter]\ngood_enabled=true\ngood=%s\n", gl);
    g_free(gl);
  }
  g_strfreev(groups);
  g_key_file_free(in);
  skim_hd_config_clear(&c);
  if (!n) {
    g_string_free(o, TRUE);
    return NULL;
  }
  return g_string_free(o, FALSE);
}

/* An older hub's fragment: its [bands] and [decode], its [feed] keys, the rate. */
static void merge_old(GKeyFile *kf, GKeyFile *fr) {
  g_key_file_remove_group(kf, "bands", NULL);
  g_key_file_remove_group(kf, "rotation", NULL);     /* its own bands' */
  g_key_file_remove_group(kf, "decode", NULL);
  static const char *const GROUPS[] = { "bands", "decode", "feed", "radio" };
  for (guint g = 0; g < G_N_ELEMENTS(GROUPS); g++) {
    gsize n = 0;
    char **keys = g_key_file_get_keys(fr, GROUPS[g], &n, NULL);
    for (gsize i = 0; keys && i < n; i++) {
      if (g == 3 && strcmp(keys[i], "rate") != 0) { continue; }   /* [radio]: rate only */
      char *v = g_key_file_get_value(fr, GROUPS[g], keys[i], NULL);
      g_key_file_set_value(kf, GROUPS[g], keys[i], v);
      g_free(v);
    }
    g_strfreev(keys);
  }
}

char *skim_hd_config_worker_merge(const char *own, gsize own_len, const char *frag,
                                  gsize frag_len, GError **error) {
  GKeyFile *kf = g_key_file_new(), *fr = g_key_file_new();
  char *out = NULL;
  if (!g_key_file_load_from_data(kf, own, own_len, G_KEY_FILE_KEEP_COMMENTS, error) ||
      !g_key_file_load_from_data(fr, frag, frag_len, G_KEY_FILE_NONE, error)) {
    g_prefix_error(error, "worker config: ");
  } else if (!g_key_file_has_group(fr, "cluster")) {
    merge_old(kf, fr);
    out = g_key_file_to_data(kf, NULL, NULL);
  } else {
    /* the keys this worker keeps of the shared groups, then every shared
     * group of its own out — the hub's defaults where the hub has none */
    GPtrArray *kept = g_ptr_array_new_with_free_func(g_free);   /* g, k, v, … */
    for (const char *const *p = SKIM_HD_CLUSTER_KEEP_KEYS; *p; p++) {
      char *g = g_strndup(*p, strcspn(*p, "."));
      char *v = g_key_file_get_value(kf, g, strchr(*p, '.') + 1, NULL);
      if (v) {
        g_ptr_array_add(kept, g);
        g_ptr_array_add(kept, g_strdup(strchr(*p, '.') + 1));
        g_ptr_array_add(kept, v);
      } else {
        g_free(g);
      }
    }
    char **groups = g_key_file_get_groups(kf, NULL);
    for (char **g = groups; g && *g; g++) {
      if (!cluster_keep_group(*g)) { g_key_file_remove_group(kf, *g, NULL); }
    }
    g_strfreev(groups);
    groups = g_key_file_get_groups(fr, NULL);
    for (char **g = groups; g && *g; g++) {
      gsize n = 0;
      char **keys = g_key_file_get_keys(fr, *g, &n, NULL);
      /* [phase.<band>]: a band the hub hands phased, its saved weights —
       * the hub's, not what this worker's own file kept of that name */
      const gboolean ph = g_str_has_prefix(*g, "phase.");
      if (ph) { g_key_file_remove_group(kf, *g, NULL); }
      for (gsize i = 0; keys && i < n; i++) {
        if (!strcmp(*g, "radio") && strcmp(keys[i], "rate") != 0) { continue; }   /* [radio]: rate only */
        if (cluster_keep_group(*g) && strcmp(*g, "radio") != 0 && !ph) { continue; }   /* never the hub's */
        char *v = g_key_file_get_value(fr, *g, keys[i], NULL);
        g_key_file_set_value(kf, *g, keys[i], v);
        g_free(v);
      }
      g_strfreev(keys);
    }
    g_strfreev(groups);
    for (guint i = 0; i + 2 < kept->len; i += 3) {
      g_key_file_set_value(kf, kept->pdata[i], kept->pdata[i + 1], kept->pdata[i + 2]);
    }
    g_ptr_array_free(kept, TRUE);
    for (guint i = 0; SKIM_HD_CLUSTER_OFF[i][0]; i++) {
      const char *gk = SKIM_HD_CLUSTER_OFF[i][0];
      char *g = g_strndup(gk, strcspn(gk, "."));
      g_key_file_set_value(kf, g, strchr(gk, '.') + 1, SKIM_HD_CLUSTER_OFF[i][1]);
      g_free(g);
    }
    out = g_key_file_to_data(kf, NULL, NULL);
  }
  g_key_file_free(kf);
  g_key_file_free(fr);
  return out;
}

static gint newest_first(gconstpointer a, gconstpointer b) {
  return strcmp(*(const char *const *)b, *(const char *const *)a);
}

char **skim_hd_config_backups(const char *path) {
  char *dir = g_path_get_dirname(path), *base = g_path_get_basename(path);
  char *prefix = g_strconcat(base, ".bak-", NULL);
  GPtrArray *list = g_ptr_array_new();
  GDir *d = g_dir_open(dir, 0, NULL);
  for (const char *e; d && (e = g_dir_read_name(d));) {
    if (g_str_has_prefix(e, prefix)) { g_ptr_array_add(list, g_strdup(e)); }
  }
  if (d) { g_dir_close(d); }
  g_ptr_array_sort(list, newest_first);      /* the UTC stamp sorts as text */
  g_ptr_array_add(list, NULL);
  g_free(prefix);
  g_free(base);
  g_free(dir);
  return (char **)g_ptr_array_free(list, FALSE);
}

/* Copy the current file to <path>.bak-<UTC>; drop the oldest past the cap. */
static char *backup_now(const char *path, GError **error) {
  char *cur = NULL;
  gsize len = 0;
  if (!g_file_get_contents(path, &cur, &len, error)) { return NULL; }
  GDateTime *t = g_date_time_new_now_utc();
  char *stamp = g_date_time_format(t, "%Y%m%d-%H%M%SZ");
  g_date_time_unref(t);
  char *bak = g_strdup_printf("%s.bak-%s", path, stamp);
  for (guint k = 2; g_file_test(bak, G_FILE_TEST_EXISTS); k++) {   /* same second */
    g_free(bak);
    bak = g_strdup_printf("%s.bak-%s-%u", path, stamp, k);
  }
  g_free(stamp);
  const gboolean ok = g_file_set_contents(bak, cur, (gssize)len, error);
  g_free(cur);
  if (!ok) {
    g_free(bak);
    return NULL;
  }
  char **all = skim_hd_config_backups(path);
  char *dir = g_path_get_dirname(path);
  const guint nall = g_strv_length(all);
  for (guint i = SKIM_HD_BACKUPS; i < nall; i++) {
    char *old = g_build_filename(dir, all[i], NULL);
    g_remove(old);
    g_free(old);
  }
  g_free(dir);
  g_strfreev(all);
  char *name = g_path_get_basename(bak);
  g_free(bak);
  return name;
}

gboolean skim_hd_config_save(const char *path, const char *text, char **backup,
                             GError **error) {
  char *bak = backup_now(path, error);
  if (!bak) { return FALSE; }
  if (!g_file_set_contents(path, text, -1, error)) {          /* atomic rename */
    g_free(bak);
    return FALSE;
  }
  if (backup) { *backup = bak; } else { g_free(bak); }
  return TRUE;
}

gboolean skim_hd_config_restore(const char *path, const char *backup, GError **error) {
  char *base = g_path_get_basename(path);
  char *prefix = g_strconcat(base, ".bak-", NULL);
  const gboolean named_ok = g_str_has_prefix(backup, prefix) && !strchr(backup, '/');
  g_free(prefix);
  g_free(base);
  if (!named_ok) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "\"%s\" is no backup of %s",
                backup, path);
    return FALSE;
  }
  char *dir = g_path_get_dirname(path);
  char *src = g_build_filename(dir, backup, NULL);
  g_free(dir);
  char *text = NULL;
  gboolean ok = g_file_get_contents(src, &text, NULL, error);
  g_free(src);
  if (ok) { ok = skim_hd_config_save(path, text, NULL, error); }
  g_free(text);
  return ok;
}
