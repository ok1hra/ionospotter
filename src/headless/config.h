/* config.h — ionospotter's settings (headless.ini), parsed and checked.
 *
 * One parser for every consumer: the start reads the file with it, and a
 * settings page validates a new ini with the same call before it is written,
 * so the file a restart reads has already been through the start's checks.
 *
 *   [radio]  type    hpsdr-p1 (default) | mock (synthetic CW, for the gates) |
 *                    hub (a worker: IQ, bands and decoding policy from a hub —
 *                    host=the hub[:port] or auto; [bands] not needed)
 *            host    one radio or a list (comma separated, tried in order),
 *                    each optionally host@ppm: that radio's own clock error;
 *                    auto (or none) = the radios a broadcast discovery finds
 *            rate    48000 / 96000 / 192000 / 384000 (4 receivers an IP at
 *                    384 kHz) — IP A's receivers; IP B's is [rp] b_rate
 *            clock_ppm  for the radios without @ppm
 *   [bands]  <name>=<centre Hz> [modes], in receiver order (RX1 first);
 *            modes a comma list of cw, cw:v3, cw:v4, cw:v2, cw:deepcw, rtty,
 *            rtty:classic, rtty:deep — none = cw
 *            with [decode] engine; off = the band is kept, not received;
 *            @name = received here, decoded by the worker "name" (hub.h);
 *            @auto = offered: decoded by any helper that joins (hub.h),
 *            not here;
 *            ip=b = from the board's second IP (mvl0, DDC 8–15; default
 *            ip=a, [radio] host); in=2 = from the ADC input IN2 (the
 *            skimmer's agent on the board only, docs/REDPITAYA.md) — 8
 *            bands an IP, 16 in all; ip=ab = from both inputs, phased
 *            (docs/PHASING.md): a receiver on IP A (IN1) and one on IP B
 *            (IN2) at the centre, combined per channel before decoding —
 *            counts on both IPs, needs the agent (0.4: paired streams), one
 *            rate on both IPs, no in=, no @worker; in=12 = phased on ONE IP:
 *            two of its receivers at the centre, IN1 and IN2 (the same
 *            stream: aligned by itself, the other IP left free; [rp] mode
 *            p1 only); phase=mvdr|mrc|fixed|a|b overrides [phase] mode for
 *            the band
 *   [rp]     mode — p1 (default: one set of 16 DDCs, each band its input,
 *            in=) or extended (two antennas: every ip=a band on IN1, every
 *            ip=b band on IN2 — in= is then implied), b_host — the second IP
 *            (default: the agent on [radio] host names it), b_rate — its
 *            rate (default [radio] rate)
 *   [phase]  the phased bands' defaults (docs/PHASING.md): mode
 *            (auto | mvdr | mrc | fixed | a | b, default auto — Dan,
 *            2026-12-05; Settings → Bands & modes), tc_s (1: the
 *            estimates' time constant), gate_db (6: a station sample stands
 *            this far over the noise), fixed_gain_db / fixed_phase_deg (B
 *            against A in mode fixed), layer2 (true: the decoders' marks
 *            steer their own channels — layer 2)
 *   [phase.<band>]  a phased band's own: fixed_gain_db, fixed_phase_deg, and
 *            the phasing panel's memories m1..m3 = "gain_db,phase_deg" (the
 *            panel's Save writes them; the mode is [phase] mode's — a band's
 *            old phase= is read and dropped since 2026-12-05)
 *   [decode] engine=v3|v4|v2|deepcw (the bands that name none), log=true|false,
 *            v4_workers (0 = half the CPUs): CW v4's inference threads,
 *            engine_threads (0 = auto: by the band's width, more while it
 *            falls behind): the threads a band's channels are spread over
 *            (SkimPipelineConfig.threads),
 *            v4_guard (default true): the governor's v4 load guard,
 *            extractor = fast|balanced|strict|v2|gated|learned (default v2): who
 *            decides a CW v4 band's spots — the evidence extractor with that
 *            preset (callev.h); current (the text extractor, callsign.c) gets
 *            the default — SKIM_EXTRACT=current is the benches' way to it,
 *            suppress_cw_on_rtty (default false: rtty_pairs.h),
 *            rtty_adaptive (default false), rtty_adaptive_spots (100),
 *            rtty_adaptive_minutes (2): the RTTY decoders on at each full
 *            hour and at start, off again until the next full hour when all
 *            bands spot no more than that in the first minutes (governor.h)
 *   [feed]   call, port (0 = off), min_score, min_hearings, settle_s,
 *            settle_nodict_s, fresh_s, fold_s, learn,
 *            rtty (RTTY spots on the feed too; default true); gate and
 *            gate_mode (the learned feed gate, gone 2026-12-24) are ignored
 *   [rbn]    enabled (default false), port (default 7550), delay_s (0–99,
 *            default 0): a second telnet port for the RBN Aggregator, which
 *            relays to the Reverse Beacon Network — the feed's spots, each
 *            held delay_s seconds (the feed's call; needs [feed] call)
 *   [station] locator — the station's Maidenhead locator (4 or 6 characters):
 *            the centre of the page's map, the distances and bearings
 *   [hub]    name — this instance on the LAN (discovery, and the name a worker
 *            asks its hub for bands under; default the host name);
 *            port (7380, 0 = no hub), allow — who may connect as a worker
 *            (networks, default the private ranges and loopback);
 *            join (default true): the Red Pitaya busy and a hub on the LAN
 *            offering @auto bands → this instance becomes its helper by
 *            itself; join_bands (0 = by the CPUs) — at most so many
 *   [peers]  hosts — other skimmers' telnet feeds (host or host:port, comma
 *            separated) whose CQ spots this one sends on as its own,
 *            deduplicated (headless/peers.h)
 *   [status] console_s (0 = quiet), http_port (0 = no web page), https_port
 *            (the page over TLS; 0 = off, default 8443), https_cert, https_key
 *   [web]    settings_from — the addresses / networks that may change the
 *            settings from the web page (a.b.c.d, a.b.c.d/n, ::1), default
 *            127.0.0.1,::1; editable here only, never from the page
 *   [record] enabled (default: on while bands names any), bands, minutes (the
 *            whole recording), dir, start_utc (HH:MM); a file an hour,
 *            <dir>/YYYYMMDD-<band>-HHMMZ.cf32 (headless/record.h)
 *   [archive] dir — every spot the feed sends, a gzip file a UTC day
 *            (<dir>/YYYYMMDD-spots.gz, headless/archive.h); empty = off;
 *            ~/ is the home, a relative path lies next to this file
 *   [db] enabled (default true), dir (empty = <state dir>/db), keep_days (0 =
 *            for good): every spot in <dir>/spots.db, SQLite, searchable;
 *            analysis (default true), keep_analysis_days (365): the
 *            decoder's context, the config's history, the events in
 *            <dir>/analysis.db; pack_after_days (90, 0 = never): older
 *            days packed into blocks; candidates (false): what the decoders
 *            read but did not spot, and why (headless/spotdb.h, docs/SPOTDB.md)
 *   [visitors] login (default true): the web page's visitors from outside
 *            free_from (default the private networks, loopback, link-local)
 *            or through a proxy sign in with their callsign; the visits and
 *            the refused sign-ins are logged (visitors.h)
 *   [access] per_ip (1), users (20), max_min (0 = no limit), busy_min (5):
 *            windows of the page from outside free_from (a manager and the
 *            LAN are not counted) — from one address, in all, minutes each,
 *            minutes each while it is full and someone waits (web.h)
 *   [fastrx] enabled (default true), access (manager | lan | visitors;
 *            default lan): the fast bitstream's low-latency receivers on the
 *            page rx.html — who may tune one (fastrx.h, docs/FASTRX.md)
 *   [share]  enabled (default false), bands (blank = every band received
 *            on every input it has; "20m, 40m:1, 80m:2, 10m:12" — 1 IN1, 2
 *            IN2, 12 both, a bare name its inputs; "none"), default_input
 *            (1 | 2: for a program that cannot choose, a band shared on
 *            both), clients (1–8; 4), mbps (200): this PC as a Red Pitaya
 *            on the LAN, HPSDR P1 on UDP 1024 (p1share.h, docs/SHARE.md)
 *   [ntp]    enabled (default false), port (123), path_us (blank = worked
 *            out; −5000–50000): an NTP server for the LAN on the averaged
 *            clock of the time signals (ntpd.h, docs/NTP.md); the receive
 *            path counts for that clock with the server off too
 *   [thermal] enabled (default false), limit_c (40–110 °C; empty = the CPU
 *            sensor's critical temperature − 15 °C, else 80), average_min
 *            (5), restore_margin_c (3), probe_every_min (30; 0 = never),
 *            probe_min (5): the thermal guard (governor.h) — the band with
 *            the fewest spots paused while the CPU runs hot, a paused one
 *            tested in place of the weakest now and then; fpga_limit_c
 *            (82; 0 = off): the same on the Red Pitaya's FPGA temperature,
 *            on whether enabled or not; fpga_restore_margin_c (1): its
 *            margin (a pause counts there as 1 °C at least, not 5)
 *   [idle]    enabled (false), after_min (60), probe_every_min (30),
 *            probe_min (5): a band without a spot for after_min minutes is
 *            parked (off; on the skimmer's own bitstream its slots off),
 *            tested every probe_every_min for probe_min (governor.h)
 *   [filter] call — only the calls that match go anywhere (empty = all):
 *            part of a call, any case; regex=true: a regular expression
 *            (PCRE, any case). Dropped where they are decoded — no station,
 *            spot, feed line, RBN line, map dot or count; peers' and
 *            workers' spots are held to it too
 *            mycall=true also drops this station's own call ([feed] call)
 *            and every call with up to mycall_diff changes against it
 *            (default 2), compared place by place: a letter other, or one
 *            missing at the end (a cut call), counts one — the letters keep
 *            their places, so a call read backwards differs in all; the
 *            busts the skimmer makes of its own transmissions; a call
 *            MASTER.SCP knows passes all the same (but the own call itself)
 *            bad — the bad calls, comma-separated, dropped the same way:
 *            a prefix (UA9, a call that starts with it), a whole call
 *            (OK1ABC, also with a /part), or a country's name or part of it
 *            (four letters or more, any case: the DXCC's name as the map
 *            has it, dxcc.h — Russia drops European and Asiatic Russia,
 *            Kaliningrad, Franz Josef Land and Belarus as Belorussia)
 *   [rtty_palette] the web page's RTTY palette over the waterfall (browser
 *            only — the engine never reads it): open_on_spot (true: a click
 *            on an RTTY spot opens it), bandwidth (400 Hz, 250–500: the
 *            audio's passband while it decodes), autotune (true: a steady
 *            pair is centred once by itself), afc (true), afc_max_hz (60,
 *            10–180), afc_rate (60 Hz a character, 5–85), reverse (false),
 *            usos (true), squelch_db (0 = off, 1–10), second_decoder (true),
 *            clean (true: running text; false: the time-aligned tape), sound (true: heard too)
 *   [wspr]   enabled (default false): WSPR-2 decoded on every WSPR frequency
 *            inside a band received (wspr.h); upload (false): the spots to
 *            WSPRnet under call (empty = [feed] call) and locator (empty =
 *            [station] locator) — both needed then; upload_url (the gate's
 *            stand-in; not on the page)
 *   [ft8]    enabled (default false): FT8/FT4 decoded on every FT8 / FT4
 *            dial inside a band received (ft8.h, WSJT-X's decoders); ft8,
 *            ft4 (true): which dials; feed (true): each station that sends
 *            to the telnet feed (false: the web page only); depth (2: 1–3,
 *            WSJT-X's Fast/Normal/Deep); lo_hz, hi_hz (200, 3500): the audio
 *            window above the dial (lo 200–1000, hi 2000–4000); threads (2,
 *            1–8): decoders side by side; bands (empty = every band): the
 *            [bands] names whose FT8/FT4 dials are decoded, e.g. "40m, 20m";
 *            upload (false): the stations heard
 *            to PSK Reporter (pskreporter.h) under call (empty = [feed]
 *            call) and locator (empty = [station] locator) — both needed
 *            then; pskreporter (host:port, the gate's stand-in; not on the
 *            page). Not on a worker: its hub decodes.
 *   [js8]    enabled (default false): JS8 decoded on every JS8 dial inside a
 *            band received, in every submode (js8.h, JS8Call-improved's
 *            decoder); submodes ("normal,fast,turbo,slow"); feed (true):
 *            each station that sends to the telnet feed — a deep frame's
 *            call only once confirmed (false: the web page only); lo_hz,
 *            hi_hz (200, 3500, as [ft8]); threads (2, 1–8); bands (empty =
 *            every band); serve (true: one decoder process a dial kept
 *            running, its soft combining across periods; false: one run a
 *            period); clean (0.80, 0.50–1.00): the decoder's quality from
 *            which a frame is clean, under it deep; upload (false): the
 *            stations heard to PSK Reporter under [ft8] call/locator
 *   [update] mode auto (default) | notify | off: the daily look at the
 *            GitHub releases and what a newer one gets (update.h);
 *            hour_utc (0-23, default 3): when auto swaps it in
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

#include "engine/callev.h"
#include "engine/pipeline.h"
#include "headless/rotation.h"
#include "headless/schedule.h"

G_BEGIN_DECLS

#define SKIM_HD_MAX_BANDS 16          /* both IPs of a Red Pitaya, 8 each     */
#define SKIM_HD_IP_RX     8           /* sdr_receiver_hpsdr's receivers an IP */
#define SKIM_HD_IP_RX_384 4           /* … of them at 384 kHz (the board's ARM) */
#define SKIM_HD_SLOTS     24          /* the skimmer's own bitstream's DDCs (SKRS) */
#define SKIM_HD_SLOTS_FAST 16         /* … its fast variant: 16 + 4 fast receivers (FASTRX.md); a Zynq-7010's 0 + 4 (boards.h fast_slots) */
/* (SKIM_HD_SLOTS is the most a board's bitstream has — the 122-16's and the
 * 125-14 Z7020's; with [rp] board set the config counts the board's own:
 * 8 on a 125-14 or a TRX-duo, docs/BOARDS.md) */
#define SKIM_HD_MAX_LISTED 32         /* [bands] lines, the ones off included */
#define SKIM_HD_CENTRE_MIN_HZ 50000.0 /* a band's lowest centre: the long-wave time signals at 48 kHz too */
#define SKIM_HD_HOST_AUTO "auto"      /* [radio] host: what a broadcast finds */

/* The band × mode matrix (Dan, 2026-11-27): the modes a band decodes and
 * each one's schedule. SKIM_HD_SCHED_BAND = the band as a whole. */
enum {
  SKIM_HD_SCHED_BAND = 0,
  SKIM_HD_M_CW, SKIM_HD_M_RTTY, SKIM_HD_M_FT8, SKIM_HD_M_FT4, SKIM_HD_M_JS8, SKIM_HD_M_WSPR,
  SKIM_HD_SCHED_N
};
/* "", "cw", "rtty", "ft8", "ft4", "js8", "wspr" — the [schedule] keys' suffixes */
extern const char *const SKIM_HD_MODE_KEY[SKIM_HD_SCHED_N];

/* The IonoSpotter Panorama a station shares with unless its [server] url says
 * another (docs/SERVER.md): a preset, never a yes — [server] enabled is. An
 * empty url stays empty in the file, so a later release may move the preset.
 * An address the project's Panorama had before (skim_hd_server_url_was) is
 * read as it; _WAS is the one it answered at until its name moved to it: the
 * uplink's second try while the preset does not answer (uplink.h url_was). */
#define SKIM_HD_SERVER_URL      "wss://ionospotter.remoteqth.com/up"
#define SKIM_HD_SERVER_URL_WAS  "wss://remoteqth.com:8443/up"
gboolean skim_hd_server_url_was(const char *url);

typedef enum {
  SKIM_HD_SOURCE_HPSDR_P1 = 0,
  SKIM_HD_SOURCE_MOCK,
  SKIM_HD_SOURCE_HUB,                 /* a worker: IQ from a hub             */
} SkimHdSourceType;

#define SKIM_HD_HUB_PORT 7380

typedef struct {
  char         name[16];
  double       centre_hz;
  gboolean     cw;                    /* decode CW on this band              */
  SkimCwEngine cw_engine;             /* … with this engine                  */
  gboolean     rtty;                  /* decode RTTY beside it               */
  gboolean     rtty_named;            /* "rtty:<engine>": … with its own …   */
  SkimRttyEngine rtty_engine;         /* … engine, else [decode] rtty_engine */
  gboolean     off;                   /* listed, not received ("off")        */
  char         worker[32];            /* "@name": decoded there; "" = here   */
  guint8       ip;                    /* 0 = IP A ([radio] host: eth0, DDC
                                       * 0–7), 1 = IP B (mvl0, DDC 8–15)     */
  guint8       input;                 /* 0 = IN1, 1 = IN2 (the agent only)   */
  guint        rate;                  /* its IQ rate: its IP's ([radio] rate,
                                       * [rp] b_rate); with [rp] stream=skrs
                                       * its own (rate=), else [radio] rate  */
  guint        own_rate;              /* rate=… (0 = none; stream=skrs only)  */
  gboolean     phased;                /* ip=ab: IP A (IN1) + IP B (IN2), ip
                                       * stays 0 (A is the band's own); or
                                       * in=12: two receivers of its own IP,
                                       * IN1 and IN2 (same_ip)               */
  gboolean     same_ip;
  gint         phase_mode;            /* phase=: a SkimPhaseMode, -1 = [phase] */
  gboolean     ft8, ft4, js8, wspr;   /* the digital modes on its dials      */
  gboolean     jtty;                  /* JTTY on its dials (WSJT-X 3.3)       */
  gboolean     ohf;                   /* OHF (open-hf-2800) on its dials       */
  gboolean     time;                  /* the long-wave time signals inside it
                                       * (timesig.h): no spots, on this PC only;
                                       * phased = each antenna decoded alone    */
  gboolean     digi_named;            /* the line names one (or "none")      */
  SkimSchedule sched[SKIM_HD_SCHED_N];/* [schedule] <band>[.<mode>] (utc= is
                                       * the band's): none = always          */
  double       fixed_gain_db;         /* [phase.<band>]: mode fixed's weight  */
  double       fixed_phase_deg;       /* (NAN = [phase]'s)                     */
  double       mem[3][2];             /* m1..m3: gain dB, phase ° (NAN none)   */
} SkimHdBand;

/* The modes a spot has, as bits, and where they go (Settings → Feed, the
 * matrix; [feed] telnet=, rbn=, pskreporter=, wsprnet=, archive=: mode names,
 * comma-separated, "none" = nothing; a key left out takes the keys of before
 * — [feed] rtty, [ft8]/[js8] feed and upload, [wspr] upload — else every mode
 * the destination can take). */
enum {
  SKIM_HD_R_CW = 1 << 0, SKIM_HD_R_RTTY = 1 << 1, SKIM_HD_R_FT8 = 1 << 2,
  SKIM_HD_R_FT4 = 1 << 3, SKIM_HD_R_JS8 = 1 << 4, SKIM_HD_R_WSPR = 1 << 5,
  SKIM_HD_R_JTTY = 1 << 6, SKIM_HD_R_OHF = 1 << 7,
};
#define SKIM_HD_R_ALL 0xffu
enum { SKIM_HD_TO_TELNET, SKIM_HD_TO_RBN, SKIM_HD_TO_PSKR, SKIM_HD_TO_WSPRNET, SKIM_HD_TO_ARCHIVE,
       SKIM_HD_TO_SERVER, SKIM_HD_TO_APRSIS, SKIM_HD_TO_SONDEHUB, SKIM_HD_TO_OHFD, SKIM_HD_TO_N };
extern const char *const SKIM_HD_TO_KEY[SKIM_HD_TO_N];   /* "telnet" … "ohfd_org" */
extern const guint       SKIM_HD_TO_CAN[SKIM_HD_TO_N];   /* the modes each can take */
extern const char *const SKIM_HD_R_NAME[8];              /* "CW" … "JTTY", "OHF", bit order */
/* A spot's mode → its bit (0: none of the six) */
guint skim_hd_mode_bit(const char *mode);
/* The bits as mode names, "CW,RTTY" ("" = none) */
char *skim_hd_route_modes(guint bits);

typedef struct {
  char            *path;              /* the file read (relative paths in it
                                       * resolve next to it)                 */
  /* [radio] */
  SkimHdSourceType source;
  char           **hosts;             /* in search order, NULL-terminated    */
  double          *host_ppm;          /* each radio's clock_ppm              */
  char            *hosts_text;        /* "a, b" for messages                 */
  guint            rate;
  double           ppm;               /* clock_ppm for the radios w/o @ppm   */
  /* [rp] — the board's second IP (bands with ip=b) */
  gboolean         rp_split;          /* mode=extended: IN1 → IP A, IN2 → IP B */
  char            *rp_b_host;         /* NULL = the agent's discovery names it */
  char            *rp_in_name[2];     /* in1_name, in2_name: the antennas on IN1
                                       * and IN2, as the user names them (NULL =
                                       * none) — the page's labels only        */
  gboolean         rp_fast;           /* stream=skrs-fast: its fast variant (FASTRX.md) */
  char            *rp_board;          /* [rp] board: a key of rp/agent/boards.h
                                       * (122-16, 125-14, 125-14-z20, trx-duo) —
                                       * the manager's word; NULL = auto (the
                                       * probe's or the agent's, docs/BOARDS.md) */
  gboolean         rp_auto_update;    /* [rp] auto_update: after IonoSpotter's own
                                       * upgrade the board's older agent is brought
                                       * to the one it carries (rp_manage.h)       */
  double           rp_fs_dbm;         /* [rp] fs_dbm: the input's full scale in
                                       * dBm, the S-meter's 0 dBFS (NAN = the
                                       * board's, boards.h)                  */
  gboolean         rp_skrs;           /* stream=skrs: the skimmer's bitstream —
                                       * every band its own slot(s) and rate,
                                       * SKRS from [radio] host (docs/FPGA.md) */
  guint            nslots;            /* … the slots the bands take         */
  guint            rp_b_rate;         /* its rate (default [radio] rate)      */
  guint            nb_ip[2];          /* receivers on each IP (a phased band
                                       * counts on both)                     */
  /* [phase] — the phased bands' combiner (docs/PHASING.md) */
  gint             phase_mode;        /* SkimPhaseMode (default auto)         */
  gint             phase_digital;     /* FT8/FT4 on a phased band (ft8.h's
                                       * SKIM_FT8_DIV_*): 0 combined (the
                                       * default), 1 window, 2 merged        */
  gboolean         phase_merged_wspr; /* WSPR on a phased band: A and B decoded
                                       * beside the combination, merged      */
  gboolean         phase_merged_jtty; /* … JTTY the same                     */
  gboolean         phase_merged_ohf;  /* … OHF: one helper a dial takes all three
                                       * streams, a burst once (Dan, 2026-12-11) */
  double           phase_tc_s;
  double           phase_gate_db;
  double           phase_fixed_gain_db;
  double           phase_fixed_phase_deg;
  gboolean         phase_layer2;      /* the decoders' marks steer (layer 2) */
  guint            nb_phased;
  /* [bands] — band[]: the ones received, in receiver order; listed[]:
   * every line in file order, the ones off included (the settings page) */
  SkimHdBand       band[SKIM_HD_MAX_BANDS];
  guint            nb;
  SkimHdBand       listed[SKIM_HD_MAX_LISTED];
  guint            nlisted;
  /* [decode] */
  SkimCwEngine     engine;            /* default for bands that name none    */
  SkimRttyEngine   rtty_engine;       /* the RTTY engine of a plain "rtty"   */
  double           rtty_deep_hop;     /* DeepRTTY: s between a pair's windows */
  gboolean         decode_log;
  gboolean         suppress_cw_on_rtty; /* CW off the RTTY pairs copied     */
  gboolean         rtty_adaptive;     /* RTTY only while a contest runs      */
  guint            rtty_adaptive_spots;   /* … more spots than this …        */
  guint            rtty_adaptive_minutes; /* … in this many minutes an hour  */
  guint            v4_workers;        /* CW v4's inference threads (0 auto)  */
  guint            engine_threads;    /* a band's channels' threads (0 auto) */
  gboolean         v4_guard;          /* pause v4 bands when it is late      */
  gboolean         ev;                /* [decode] extractor: v4's evidence   */
  SkimCallevPreset ev_preset;         /* extractor and its preset (callev.h) */
  gboolean         rtty_ev;           /* [decode] rtty_extractor: DeepRTTY's  */
  SkimCallevPreset rtty_ev_preset;    /* … words to the evidence extractor    */
  gboolean         ev_shadow;         /* [decode] extractor_shadow: a second  */
  SkimCallevPreset ev_shadow_preset;  /* … extractor for comparison only      */
  gboolean         ev_shadow2;        /* [decode] extractor_shadow2: a second */
  SkimCallevPreset ev_shadow2_preset; /* … shadow beside it (2026-12-13)      */
  gboolean         rtty_ev_shadow;    /* [decode] rtty_extractor_shadow: the  */
  SkimCallevPreset rtty_ev_shadow_preset;   /* … same for DeepRTTY's words   */
  /* [feed] — 0 = the pipeline's default, < 0 = off, as SkimPipelineConfig */
  char            *feed_call;
  int              feed_port;
  double           feed_min_score;
  guint            feed_min_hearings;
  double           feed_settle_s;
  double           feed_settle_nodict_s;
  double           feed_fresh_s;
  double           feed_fold_s;
  gboolean         feed_learn;
  gboolean         feed_rtty;         /* RTTY spots go to the feed too       */
  char            *feed_address;      /* the telnet address the page header
                                       * shows (host:port or a telnet/http(s)
                                       * URL); NULL = none                   */
  char            *page_banner_text;  /* [page] banner_text: over the page's
                                       * picture, for everyone; NULL = none   */
  char            *page_offline_text; /* [page] offline_text: on the receiver-
                                       * offline card (why it is down); NULL  */
  /* [ntp] (ntpd.h): an NTP server on the averaged long-wave time */
  gboolean         ntp_on;
  guint16          ntp_port;          /* 123                                      */
  double           ntp_path_us;       /* the receive path; NAN = worked out       */
  /* [mqtt] (mqtt.h): values from an MQTT broker in the page's top bar —
   * [0] topic/prefix/suffix, [1] topic2/prefix2/suffix2 (SKIM_HD_MQTT_TOPICS) */
  gboolean         mqtt_on;
  char            *mqtt_broker;       /* host[:port] (1883); NULL = none      */
  char            *mqtt_topic[2];     /* the filter subscribed to; NULL none  */
  char            *mqtt_prefix[2];    /* the words before the value; NULL     */
  char            *mqtt_suffix[2];    /* … after it ("°C"); NULL = none       */
  /* [aprsis], [sondehub] (igate.h; Dan, 2026-12-23): an opt-in igate — OHF's
   * OHFD frames and APRS stream, JS8's @APRSIS to APRS-IS, OHFD balloons to
   * SondeHub; [feed] aprsis= / sondehub= say which modes. The passcode is not
   * here: <state>/ionospotter/aprsis.pass (POST /api/aprsis) */
  gboolean         aprsis_on;
  char            *aprsis_call;       /* the login call; NULL = [feed] call's
                                       * base + "-10" (skim_hd_config_aprsis_call) */
  char            *aprsis_server;     /* host[:port]; NULL = rotate.aprs2.net */
  gboolean         sondehub_on;
  char            *sondehub_url;      /* NULL = SondeHub Amateur's API        */
  /* [ohfd_org] (igate.h; Dan, 2026-12-24): the OHFD Skimmer Directory —
   * a heartbeat while OHFD is scanned on a canonical dial, and [feed]
   * ohfd_org= OHF: every OHFD frame as a spot (none = heartbeats only).
   * Under [feed] call and [station] locator's 4 characters; the ownership
   * token is not here: <state>/ionospotter/ohfd_org.token (POST /api/ohfd_org) */
  gboolean         ohfd_on;
  char            *ohfd_url;          /* NULL = https://ohfd.org              */
  char            *ohfd_web_url;      /* the station's public https page; NULL */
  char            *ohfd_rig;          /* NULL = none (≤ 64 characters)        */
  char            *ohfd_antenna;      /* NULL = none (≤ 64 characters)        */
  /* [inbox] (inbox.h; Dan, 2026-12-24): what JS8 and OHF carry for the
   * station's own call kept, the page's header says so to the LAN and the
   * manager — on by default; calls NULL = [feed] call's base; groups NULL =
   * none (2026-12-24) */
  gboolean         ncdxf_on;            /* [ncdxf] enabled: the beacons (ncdxf.h)    */
  gboolean         ncdxf_list;          /* [ncdxf] list: NCDXF's list of the silent ones fetched (off) */
  gboolean         inbox_on;
  char           **inbox_calls;       /* calls, @GROUPs, #NAMEs (inbox.h)     */
  char           **inbox_groups;      /* @GROUPs, #NAMEs beside the calls     */
  /* [link] (docs/LINK.md): the page in a browser and another web
   * application there exchange messages (window.postMessage) — spots out,
   * a frequency in. origins: the applications' origins, each
   * "scheme://host[:port]" as a browser writes it, or "*" (any); app: an
   * application's address the page offers to open (its origin counts as
   * listed). Both NULL: the link is off. */
  char           **link_origins;
  char            *link_app;
  /* [server] (docs/SERVER.md): an IonoSpotter Server this station's spots
   * go to (route[SKIM_HD_TO_SERVER] says which modes) */
  gboolean         server_on;
  char            *server_url;        /* wss://host/up; SKIM_HD_SERVER_URL without one in the file */
  gboolean         server_url_given;  /* the file names one: an answer to the question (pano_ask.h) */
  gboolean         server_url_was;    /* … the project's Panorama at an address of before: read as the preset */
  gboolean         server_waterfall;  /* visitors there may watch this one  */
  char            *server_name;       /* shown there; NULL = none            */
  guint            server_kbps;       /* their bytes a second; 0 = no cap    */
  /* where each mode goes ([feed] telnet, rbn, pskreporter, wsprnet,
   * archive — Settings → Feed, the matrix): SKIM_HD_R_* bits a destination,
   * as wanted (an upload without [feed] call and [station] locator stays
   * off: upload_no_station) */
  guint            route[SKIM_HD_TO_N]; /* SKIM_HD_TO_*                       */
  gboolean         upload_no_station; /* an upload wanted, no call/locator   */
  /* [rbn] */
  gboolean         rbn_on;
  int              rbn_port;
  guint            rbn_delay_s;
  char            *rbn_name;          /* the operator's name in the banner, NULL = the call */
  char            *rbn_qth;           /* the QTH there, NULL = none           */
  char            *rbn_level;         /* SKIMMER/SETT's validation level, NULL =
                                       * the CW extractor in use (2026-12-19)  */
  int              rbn_ft_port;       /* FT8/FT4 to the Aggregator's FT# tab: its
                                       * source's UDP port (0 = none; 2237)    */
  char            *rbn_ft_host;       /* … where it listens, NULL = the address
                                       * the Aggregator logged in from         */
  /* [station] */
  char             locator[8];        /* "JN18EU", "" = not set              */
  gboolean         sun_known;         /* … a locator: the sun's place        */
  double           sun_lat, sun_lon;  /* its square's centre (4 characters)  */
  /* [schedule] / the matrix */
  gboolean         digi_matrix;       /* a band line names a digital mode:
                                       * the lines decide, not [ft8] enabled,
                                       * [ft8]/[js8] bands, [wspr] enabled  */
  gboolean         any_sched;         /* some band or mode has a schedule    */
  /* [rotation] (rotation.h): sets of bands that take turns — the slots and
   * the receivers an IP (nslots, nb_ip) are the fullest set's then        */
  gboolean         rot_on;            /* enabled, and there is a set         */
  guint            nrot;
  SkimRotSet       rot[SKIM_ROT_MAX];
  /* [hub] */
  char            *hub_name;          /* never NULL                          */
  int              hub_port;          /* 0 = no hub server                   */
  gboolean         hub_join;          /* [hub] join: become a hub's helper by
                                       * itself (the Red Pitaya busy, a hub
                                       * offering @auto bands); default on   */
  guint            hub_join_bands;    /* [hub] join_bands: at most so many of
                                       * them (0 = by the CPUs)              */
  char           **hub_allow;         /* NULL-terminated, never empty        */
  /* [peers] */
  char           **peers;             /* NULL-terminated, maybe empty        */
  /* [status] — -1 = not in the file */
  int              console_s;
  int              http_port;
  int              https_port;        /* the same page over TLS (-1 = 8443, 0 = off) */
  char            *https_cert;        /* PEM files of one's own; NULL = self-signed,  */
  char            *https_key;         /* made in <state>/ionospotter/tls at the start */
  /* [web] */
  char           **settings_from;     /* NULL-terminated, never empty list  */
  /* [record] */
  char           **rec_bands;         /* NULL = no recording                 */
  double           rec_minutes;
  char            *rec_dir;           /* never NULL, recording or not (the disk chart) */
  /* [datalog] (datalog.h): what the decoders saw and decided */
  gboolean         datalog_on;
  char            *datalog_dir;       /* never NULL after parsing            */
  guint            datalog_what;      /* SKIM_DL_* bits                      */
  char           **datalog_rbn;       /* host:port …, NULL-terminated (may be empty) */
  int              datalog_full;      /* SkimDlFull: the disk 80 % full → stop | delete */
  gint64           rec_at_us;         /* real time to start, 0 = at once     */
  /* [archive] */
  char            *archive_dir;       /* absolute; NULL = off                */
  char            *archive_where;     /* its directory even while off (the disk chart) */
  /* [db] (spotdb.h) */
  char            *db_dir;            /* absolute; NULL = off                */
  guint            db_keep_days;      /* 0 = for good                        */
  gboolean         db_analysis;       /* analysis.db beside (default on)     */
  guint            db_keep_analysis_days;   /* 0 = for good (default 365)    */
  guint            db_pack_after_days;      /* older days packed (90); 0 = never */
  gboolean         db_candidates;           /* the candidates not spotted, why (off) */
  /* [visitors] (visitors.h) */
  gboolean         visitors_login;    /* outside free_from: sign in first    */
  char           **visitors_free;     /* NULL-terminated, never empty        */
  /* [access] (web.h SkimHdWebAccess): windows of the page from outside */
  guint            access_per_ip;     /* from one address (1; 0 = no limit)  */
  guint            access_users;      /* in all (20; 0 = no limit)           */
  guint            access_max_min;    /* minutes a window lasts (0 = always) */
  guint            access_busy_min;   /* … while full and someone waits (5)  */
  /* [fastrx] (fastrx.h): the fast bitstream's receivers, who may tune one */
  gboolean         fastrx;
  int              fastrx_access;     /* 0 manager, 1 lan (+ manager), 2 visitors too */
  /* [share] (p1share.h, docs/SHARE.md): this PC as a Red Pitaya — the IQ
   * of the bands received here to other programs on the LAN */
  gboolean         share;             /* enabled (default off)                */
  guint8           share_in[SKIM_HD_MAX_BANDS];  /* band[i]'s inputs shared: bit 0 IN1, bit 1 IN2 */
  guint            share_default_input;  /* 0 IN1, 1 IN2: a program that cannot choose */
  guint            share_clients;     /* streams at once (1–8; 4)             */
  double           share_mbps;        /* all of them on the wire (200)        */
  /* [cpu] (cpu_ctl.h): set at the start, nothing put back */
  int              cpu_turbo;         /* -1 leave as it is, 0 off, 1 on       */
  int              cpu_max_mhz;       /* -1 leave, 0 the CPU's own top, MHz   */
  /* [voacap] (voacap.h): the propagation prediction beside what is heard */
  gboolean         voacap;
  double           voacap_power_w;    /* the stations heard: their power, W  */
  double           voacap_gain_dbi;   /* their antenna's gain plus ours, dBi */
  double           voacap_noise;      /* our man-made noise at 3 MHz, −dBW   */
  double           voacap_min_angle;  /* degrees                             */
  double           voacap_req_snr;    /* dB in 1 Hz                          */
  double           voacap_ssn;        /* < 0 = NOAA's for the month          */
  /* [thermal] (governor.h) */
  gboolean         thermal;
  double           thermal_limit_c;   /* 0 = the sensor's critical − 15 °C   */
  guint            thermal_average_min;
  double           thermal_margin_c;
  guint            thermal_probe_every_min;   /* 0 = no rotation              */
  guint            thermal_probe_min;
  double           thermal_fpga_limit_c;   /* the RP's FPGA guard; 0 = off      */
  double           thermal_fpga_margin_c;  /* … its restore_margin_c (1)        */
  /* [idle] (governor.h): park the bands that spot nothing */
  gboolean         idle;
  guint            idle_after_min, idle_probe_every_min, idle_probe_min;
  /* [filter] */
  char            *filter_call;       /* as written; NULL = no filter        */
  gboolean         filter_regex;
  GRegex          *filter_re;         /* compiled (regex=true); else NULL    */
  char            *filter_up;         /* the text upper-cased (regex=false)  */
  gboolean         filter_mycall;     /* drop [feed] call and its near calls */
  guint            filter_mycall_diff;/* … within this many edits (0–3)      */
  char            *filter_bad;        /* bad calls as written; NULL = none   */
  char           **filter_bad_pfx;    /* … the prefixes and calls, upper     */
  char           **filter_bad_name;   /* … the country names, upper          */
  gboolean         good_on;           /* [filter] good_enabled: the list and the file */
  char           **good_calls;        /* [filter] good: calls expected right,
                                       * added to MASTER.SCP (upper); NULL    */
  /* [rtty_palette] (the web page only) */
  struct {
    gboolean open_on_spot, autotune, afc, reverse, usos, second_decoder, clean, sound;
    guint    bandwidth, afc_max_hz, afc_rate, squelch_db;
  } rtty_palette;
  /* [wspr] (wspr.h) */
  gboolean         wspr;              /* decode WSPR beside                   */
  gboolean         wspr_upload;       /* … and post the spots to WSPRnet      */
  gboolean         wspr_deep;         /* wsprd -d: deeper candidate search    */
  gboolean         wspr_subtract;     /* wsprd without -s: subtract decoded
                                       * signals and decode again            */
  char            *wspr_call;         /* NULL = [feed] call                   */
  char             wspr_locator[8];   /* "" = [station] locator               */
  char            *wspr_upload_url;   /* NULL = wsprnet.org (the gate's own)  */
  /* [ft8] (ft8.h) */
  gboolean         ft8;               /* decode FT8/FT4 beside                */
  gboolean         ft8_ft8, ft8_ft4;  /* … on which dials                     */
  gboolean         ft8_feed;          /* the senders to the telnet feed       */
  guint            ft8_depth;         /* 1–3                                  */
  guint            ft8_lo_hz, ft8_hi_hz; /* the audio window above the dial   */
  guint            ft8_threads;       /* decoder threads                      */
  char           **ft8_bands;         /* the [bands] names decoded; NULL = all */
  gboolean         ft8_upload;        /* the stations heard to PSK Reporter   */
  char            *ft8_call;          /* NULL = [feed] call                   */
  char             ft8_locator[8];    /* "" = [station] locator               */
  char            *ft8_pskr_host;     /* NULL = report.pskreporter.info       */
  guint            ft8_pskr_port;     /* 0 = 4739                             */
  /* [js8] (js8.h) */
  gboolean         js8;               /* decode JS8 beside                    */
  gboolean         jtty;              /* decode JTTY beside (a band's jtty)    */
  gboolean         time;              /* a band decodes the time signals (its `time`) */
  /* [ohf] (ohf.h): a band's ohf decodes it on its dials */
  gboolean         ohf;               /* decode OHF beside (a band's ohf)      */
  char            *ohf_dials;         /* NULL = open-hf-2800's band plans' calling frequencies */
  gboolean         ohf_narrow;        /* the four 500 Hz slots listened to too */
  gboolean         ohf_deep;          /* OHFD (Deep-SNR beacons) where called  */
  gboolean         ohf_save;          /* what was sent kept on disk            */
  guint            ohf_keep_days, ohf_max_mb;
  guint            js8_submodes;      /* SKIM_JS8_M_* bits                    */
  gboolean         js8_feed;          /* the senders to the telnet feed       */
  guint            js8_lo_hz, js8_hi_hz; /* the audio window above the dial   */
  guint            js8_threads;       /* decoder threads                      */
  char           **js8_bands;         /* the [bands] names decoded; NULL = all */
  gboolean         js8_serve;         /* a decoder process kept a dial        */
  double           js8_clean;         /* quality from which a frame is clean  */
  gboolean         js8_upload;        /* the stations heard to PSK Reporter   */
  guint            pskr_more;         /* CW/RTTY/WSPR/OHF/JTTY bits to PSK Reporter ('route' with a station) */
  /* [update] (update.h) */
  guint            update_mode;       /* SkimHdUpdateMode: 0 off, 1 notify, 2 auto */
  guint            update_hour;       /* UTC hour auto installs at            */
  gboolean         update_follow;     /* [update] follow_hub: a worker installs
                                       * its hub's version at once (default on) */
} SkimHdConfig;

/* Write the commented default ini to path (its directory is created).
 * radios: comment lines naming the radios found on the LAN, or NULL. */
gboolean skim_hd_config_write_default(const char *path, const char *radios, GError **error);

/* Parse an ini held in memory; path names it in messages and anchors its
 * relative paths. FALSE + error (and cfg cleared) on a bad host, a band that
 * is no centre in Hz or names an unknown mode, more than SKIM_HD_MAX_BANDS
 * bands on (SKIM_HD_MAX_LISTED in all), no band on at all, a rate other than 48/96/192 kHz or an unknown
 * radio type. */
gboolean skim_hd_config_parse(SkimHdConfig *cfg, const char *text, gsize len,
                              const char *path, GError **error);

/* The same from the file. */
gboolean skim_hd_config_load(SkimHdConfig *cfg, const char *path, GError **error);

void skim_hd_config_clear(SkimHdConfig *cfg);

/* Why the config does not fit the board KEY (a key of rp/agent/boards.h),
 * newly allocated — the slots its bands take, a second IP the board has
 * not, a rate above its own receiver's — or NULL: it fits (or KEY is no
 * board, or the source is no Red Pitaya). The parse refuses a config that
 * does not fit [rp] board; with board=auto the board found is checked by
 * this (docs/BOARDS.md). */
char *skim_hd_config_board_misfit(const SkimHdConfig *cfg, const char *key);

/* ---- editing (the settings page) ---------------------------------------------- */

/* The keys a settings form may set, "group.key" (bands: one "name=centre
 * [modes]" per line, the whole [bands] group in receiver order). Everything
 * else in the file — comments, the feed policy, the gate, [web] — stays. */
extern const char *const SKIM_HD_EDITABLE[];

/* [rtty_palette] as a JSON object, for the page (status.json). */
char *skim_hd_config_rtty_palette_json(const SkimHdConfig *cfg);

/* The ini text with form's fields applied (a field not in the form keeps
 * its value). NULL + error on a key that is not editable or a value with a
 * line break. The result is NOT checked — skim_hd_config_parse() it. */
char *skim_hd_config_apply_form(const char *text, gsize len, GHashTable *form,
                                GError **error);

/* An ini imported from a file (the settings page): in_text with the
 * current file's [web] group in place of its own — who may change the
 * settings is set in the file on this machine only, never by an upload.
 * NULL + error when in_text is no key file. The result is NOT checked —
 * skim_hd_config_parse() it. */
char *skim_hd_config_import(const char *cur, gsize cur_len, const char *in_text, gsize in_len,
                            GError **error);

/* Write text as the config at path, the current file first copied to
 * <path>.bak-<UTC> (*backup: its name); at most SKIM_HD_BACKUPS kept. */
#define SKIM_HD_BACKUPS 10
gboolean skim_hd_config_save(const char *path, const char *text, char **backup,
                             GError **error);

/* The backups of path, newest first (basenames; free with g_strfreev). */
char **skim_hd_config_backups(const char *path);

/* Put backup (a basename from skim_hd_config_backups) back as the config;
 * the current file becomes a backup itself, so a restore can be undone. */
gboolean skim_hd_config_restore(const char *path, const char *backup, GError **error);

/* ---- hub and worker ------------------------------------------------------------ */

/* What a hub tells the worker "worker" (docs/HUB.md "The cluster"): its
 * whole config but its own machine — the bands assigned to it ("@worker",
 * on) with their [schedule], the rate, and every group but SKIM_HD_CLUSTER_KEEP
 * (a group added later goes too: nothing is forgotten), its [filter] good
 * joined with `good` (the hub's good-calls file; NULL = none), a [cluster]
 * group naming the hub — an ini fragment; NULL when nothing is assigned. A
 * phased band (ip=ab, in=12) stays phased — " ip=ab", the board's layout
 * left at the hub — with its [phase.<band>]: the worker gets both antennas
 * (hub.h SKIM_HD_HUB_F_AB) and phases it. */
char *skim_hd_config_worker_fragment(const char *hub_text, gsize len, const char *worker);
/* … the hub bands in mask (bit = band index: named for it and the offered
 * @auto ones the hub gave it); mask 0 = by name as above. ab FALSE: the
 * worker takes one antenna only (an older version) — every band unphased. */
char *skim_hd_config_worker_fragment_mask(const char *hub_text, gsize len, const char *worker,
                                          guint32 mask, gboolean ab, const char *const *good);

/* The groups a hub keeps to itself — its radio and board, its hub server,
 * its page and its outward services: a worker keeps its own values of them
 * (its name, its address, its own page). NULL-terminated. */
extern const char *const SKIM_HD_CLUSTER_KEEP[];
/* … the keys of a shared group each side keeps ("group.key": its ports, its
 * logs' directories, its address). */
extern const char *const SKIM_HD_CLUSTER_KEEP_KEYS[];
/* What a worker never does, whatever its hub's config or its own file says
 * ("group.key", value pairs, NULL-terminated): every outward service runs at
 * the hub, on the spots the worker sends up. */
extern const char *const SKIM_HD_CLUSTER_OFF[][2];

/* The worker's own ini with a hub's fragment over it. A fragment with a
 * [cluster] group (a hub of 2026-12-16 on): every group the fragment may
 * carry is the hub's (the worker's own of them are dropped, even where the
 * fragment has none: the defaults then, as at the hub), the worker keeps
 * SKIM_HD_CLUSTER_KEEP and SKIM_HD_CLUSTER_KEEP_KEYS ([radio] rate from the
 * fragment), and SKIM_HD_CLUSTER_OFF is set over all. An older hub's
 * fragment: [bands] and [decode] from it, its [feed] keys and [radio] rate
 * set, the rest the worker's. NULL + error when either is no key file. */
char *skim_hd_config_worker_merge(const char *own, gsize own_len, const char *frag,
                                  gsize frag_len, GError **error);

/* The RTTY engine a band runs: its own ("rtty:deep"), else [decode]'s. */
SkimRttyEngine skim_hd_band_rtty_engine(const SkimHdConfig *h, const SkimHdBand *b);

/* "cw", "cw:deepcw,rtty,ft8", "none,off" … — the band's modes as the ini writes them
 * (its schedules are [schedule]'s, not on the line). */
char *skim_hd_band_modes(const SkimHdBand *b, SkimCwEngine dflt);

/* The phasing panel's Save (docs/PHASING.md): text (an ini) with band's
 * phase= set to mode (a SkimPhaseMode) in its [bands] line, and
 * [phase.<band>] fixed_gain_db, fixed_phase_deg and m1..m3 (mem[k][0] NAN
 * = none) — comments kept. NULL + error when the band has no line. */
char *skim_hd_config_set_phase(const char *text, gsize len, const char *band, gint mode,
                               double gain_db, double phase_deg, const double mem[3][2],
                               GError **error);

/* [filter] in force at all (a pattern, or the own call's filter on with a
 * call to compare with). */
gboolean skim_hd_config_filter_on(const SkimHdConfig *cfg);

/* Changes between two calls, any case, place by place (a letter other, or
 * missing at the end, counts one). */
guint skim_hd_call_distance(const char *a, const char *b);

/* The known calls (MASTER.SCP) for the own call's filter: a call a few
 * changes off it that they know is a real neighbour and passes. Set once,
 * before the pipelines run; NULL (the default) = none known. */
void skim_hd_config_set_known(gboolean (*known)(const char *call));

/* Does the call pass [filter]? (TRUE without one.) Thread-safe. */
gboolean skim_hd_config_call_pass(const SkimHdConfig *cfg, const char *call);

/* The APRS-IS login call: [aprsis] call, else [feed] call's base + "-10" (the
 * igate's custom); NULL when there is none. Newly allocated. */
char *skim_hd_config_aprsis_call(const SkimHdConfig *cfg);
/* <state>/ionospotter/aprsis.pass (the passcode, kept out of the config: its
 * text goes into analysis.db and the datalog). Newly allocated. */
char *skim_hd_config_aprsis_pass_path(void);
/* ohfd.org's ownership token: <state>/ionospotter/ohfd_org.token (0600) */
char *skim_hd_config_ohfd_token_path(void);

/* A web application's origin as a browser writes it (event.origin):
 * "http://host", "https://host:8443", "http://[::1]:8080" — lower case, the
 * scheme's own port left out. `text` may carry a path (an address pasted
 * from the browser's bar) only when with_path; NULL: not an http(s)
 * address, or a path where none may be. Yours to free. */
char *skim_hd_config_origin(const char *text, gboolean with_path);

/* Sunrise and sunset at the station on the UTC day of unix time t (minutes
 * of the UTC day, schedule.h); FALSE (and 360/1080) without a locator. */
gboolean skim_hd_config_sun(const SkimHdConfig *c, gint64 t, int *rise, int *set);
/* [rotation]: the set on at unix time t (-1: no rotation), and the next
 * change after it (rotation.h skim_rot_next; 0 = none). */
int    skim_hd_config_rot_at(const SkimHdConfig *c, gint64 t);
gint64 skim_hd_config_rot_next(const SkimHdConfig *c, gint64 t, int *next);
/* What band b's schedules have off at UTC minute m with that day's sun: bit
 * k = SKIM_HD_SCHED_BAND / SKIM_HD_M_* (a mode it does not decode is never
 * off; bit 0 also when every mode it decodes is off). */
guint skim_hd_band_sched_off(const SkimHdBand *b, int m, int rise, int set);
/* The modes band b decodes, as SKIM_HD_M_* bits. */
guint skim_hd_band_mode_bits(const SkimHdBand *b);
/* Nothing but the time signals: no spots, and with both antennas (phased)
 * nothing that combines them. */
gboolean skim_hd_band_time_only(const SkimHdBand *b);

G_END_DECLS
