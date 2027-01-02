/*
 * ionospotter — multi-band skimmer without a GUI.
 *
 *   ionospotter [--config FILE] [--take-over] [--status-every S]
 *                    [--http-port N] [--check-config]
 *                    [--list-switches] [--fetch-deepcw-model]
 *                    [--install-service] [--uninstall-service] [--find-radios]
 *                    [--find-spotters]
 *                    [--redpitaya connect|probe|status|install|install-fpga|install-fpga-fast|install-stock|uninstall [--board KEY] [HOST]]
 *
 * An IQ source (headless/source.h — a Red Pitaya running sdr_receiver_hpsdr,
 * up to 8 receivers at once) feeds one engine pipeline per band and mode
 * (SOURCE_EXTERNAL): CW, and RTTY beside it on the same IQ where the band
 * asks for it ([bands] 20m=14045500 cw,rtty). Every pipeline's validated CQ
 * spots go to ONE shared telnet feed (cluster dialect — the CW Skimmer
 * Server model); [feed] rtty=false keeps RTTY off it. Status: a
 * table on stdout every few seconds and a small web page (+ /status.json).
 *
 * Config: ~/.config/ionospotter/headless.ini by default, written with
 * defaults when missing — headless/config.h has the keys. A config that
 * does not parse stops the start (exit 2).
 *
 * The SKIM_* environment switches the start runs with are logged and listed
 * in /status.json ("switches"); --list-switches prints the known ones.
 *
 * The radio is never taken from another client unless --take-over is given
 * (headless/source_hpsdr_p1.c). Every radio busy, or none free within its
 * search time, also after a lost stream: the source searches again every
 * minute and the skimmer keeps running — its page tells every visitor why
 * the receiver is offline (status.json "offline"; Dan, 2026-12-01: it used
 * to exit with code 3 and no page was served until the restart).
 *
 * Exit codes: 0 stopped (SIGTERM / Ctrl+C), 2 the config is wrong, 3 no
 * radio ever (a source's gave_up — none sets it now), 75 a restart for a
 * supervisor
 * (SKIM_SUPERVISED=1). --install-service writes a systemd user unit built
 * on them (headless/service.h): 3 and crashes start again after a minute,
 * 2 stays down. A restart the web page asks for re-executes the program in
 * place (same PID — systemd sees nothing) unless SKIM_SUPERVISED=1 asks
 * for exit 75. Under systemd the console table is off (the journal is no
 * place for it; the web page and /status.json have it).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <gio/gio.h>
#include <glib-unix.h>
#include <glib.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <glib/gstdio.h>
#include <termios.h>
#include <unistd.h>

#include "headless/archive.h"
#include "headless/gio_types.h"
#include "headless/spotdb.h"
#include "headless/dxcc.h"
#include "headless/dbq.h"
#include "headless/datalog.h"
#include "headless/dlship.h"
#include "headless/whist.h"
#include "headless/diskuse.h"
#include "headless/memuse.h"
#include "headless/cachedrop.h"
#include "headless/spotlog.h"
#include "headless/config.h"
#include "headless/deepcw_model.h"
#include "headless/hub.h"
#include "headless/discovery.h"
#include "headless/prop.h"
#include "headless/extcmp.h"
#include "headless/patt3ch.h"
#include "headless/governor.h"
#include "headless/json.h"
#include "headless/logring.h"
#include "headless/peers.h"
#include "headless/record.h"
#include "headless/scp_update.h"
#include "headless/update.h"
#include "headless/service.h"
#include "headless/cpu_ctl.h"
#include "headless/source.h"
#include "engine/own_calls.h"
#include "engine/gated.h"
#include "headless/helper_run.h"
#include "engine/hpsdr_p1.h"
#include "headless/stats.h"
#include "headless/switches.h"
#include "headless/waterfall.h"
#include "headless/fastrx.h"
#include "headless/p1share.h"
#include "headless/share_hist.h"
#include "headless/tls_cert.h"
#include "headless/wspr.h"
#include "headless/ft8.h"
#include "headless/js8.h"
#include "headless/jtty.h"
#include "headless/ohf.h"
#include "headless/ntpd.h"
#include "headless/ncdxf.h"
#include "headless/timesig.h"
#include "headless/voacap.h"
#include "headless/pskreporter.h"
#include "headless/wsjtx_udp.h"
#include "headless/uplink.h"
#include "headless/pano_ask.h"
#include <openssl/rand.h>
#include "headless/skimsrv.h"
#include "headless/rp_manage.h"
#include "headless/rp_boards.h"
#include "headless/ppm_rbn.h"
#include "headless/speedtest.h"
#include "headless/igate.h"
#include "headless/mqtt.h"
#include "headless/inbox.h"
#include "headless/visitors.h"
#include "headless/manager.h"
#include "headless/web.h"
#include "engine/callsign.h"
#include "engine/decode_deepcw.h"
#include "engine/decode_cw_v4.h"
#include "engine/decode_rtty_deep.h"
#include "engine/dcw4_kernel.h"
#include "engine/pipeline.h"
#include "engine/band_combine.h"
#include "headless/phase_hist.h"
#include "headless/digi_hist.h"
#include "engine/handoff.h"
#include "engine/rbn_feed.h"

/* "Active decoder": a channel decoding running text, not noise. The decoders
 * emit a one-character fragment on noise now and then ("·", "E", "I" —
 * 160 m at night: ~0.1–0.2 per second per channel); keyed CW gives 2–3
 * characters a second. A per-channel character score decaying with
 * ACTIVE_TAU_S, active at ACTIVE_SCORE, tells the two apart. */
#define ACTIVE_TAU_S     10.0
#define ACTIVE_SCORE     8.0

typedef struct {
  gint64 last_us;
  double score;              /* characters, decayed to last_us              */
} Act;

static double act_now(const Act *a, gint64 now) {
  return a->score * exp(-(double)(now - a->last_us) / (ACTIVE_TAU_S * G_USEC_PER_SEC));
}
#define RECENT_STATIONS  10                      /* per band on the web page */

#define EXIT_CONFIG      2
#define EXIT_NO_RADIO    3
#define EXIT_RESTART     75            /* the settings page asked for one     */

/* The modes a band decodes, each its own pipeline on the band's IQ; the
 * index is the stats mode (stats.h). */
enum { M_CW = 0, M_RTTY = 1, M_N = 2 };     /* the pipelines; FT8 is SKIM_STATS_FT8 */
static const char *const MODE_KEY[M_N] = { "cw", "rtty" };

typedef struct {
  const char   *band;          /* the band's name                             */
  guint         mode;          /* M_CW / M_RTTY                               */
  double        bin_hz;        /* channel spacing: the active-decoder key     */
  SkimPipeline *p;             /* NULL = the band does not decode this mode   */
  GMutex        lock;          /* engine-thread callbacks ↔ main loop         */
  GHashTable   *active;        /* channel key → Act                           */
  GHashTable   *stations;      /* call → SkimStation copy                     */
  /* the minute's history (stats.h): under lock, from the engine thread */
  guint         appeared;      /* stations new in the table this minute       */
  GArray       *snr;           /* SNR of the minute's feed lines (float)      */
  /* main loop: the cumulative counters at the last minute's end */
  guint64       spots_prev, folded_prev;
  volatile gint paused;        /* governor.h: no IQ pushed while set          */
  gpointer      hd;            /* the Hd (the heard stations go to its page)  */
} Dec;

/* One band-level combination of a phased band (band_combine.h). */
typedef struct {
  SkimBandCombine *bc;
  float    *y;                 /* the combination of the block in hand        */
  guint     cap;
  float    *ca, *cb;           /* the pipeline's coefficients, last copied    */
  guint     nc;
  gboolean  on;                /* not A alone: there is a combination          */
  gboolean  ran;               /* it made the last block (else: afresh)        */
} BandComb;

typedef struct {
  char          name[16];
  double        centre_hz;
  char          label[96];
  Dec           dec[M_N];
  SkimRttyPairs *pairs;        /* CW and RTTY: the pairs RTTY copies (or NULL) */
  volatile guint64 frames;     /* source thread: frames received             */
  guint64       frames_prev;   /* main loop: for kS/s                         */
  double        ksps;
  Rec          *rec;           /* [record]: this band's IQ tap, or NULL       */
  const char   *worker;        /* "@name": decoded by that worker, or NULL    */
  volatile gint remote_spots[M_N]; /* … the spots it sent, CW / RTTY (link thread) */
  volatile gint alone_spots[5];   /* merged decoding: the spots an antenna alone gave,
                                   * FT8, FT4, JS8, WSPR, OHF, since the start (spot_log_add) */
  gint          remote_prev[M_N];   /* main loop: at the last minute's end    */
  /* the cluster: the worker's own minute rows of this band, CW and RTTY
   * (MIN lines; the link thread writes, the main loop reads — h->rlock) */
  float         rrow[M_N][SKIM_SM_N];
  gint64        rrow_min[M_N];
  guint         shed_s;        /* main loop: the minute's s the thermal guard had it off */
  guint         load_shed_s;   /* … the CW v4 guard had its CW off (the CPU behind) */
  volatile gint ft8_paused;    /* the thermal guard has the band off: no FT8 (nor JS8) either */
  /* WSPR's and JTTY's minute for the statistics (digi_min_lock): their spots,
   * the calls decoded (a set), the SNR of each decode */
  struct { guint spots; GHashTable *heard; GArray *snr; } dm[3];
  /* the FT8/FT4, JS8 and WSPR front ends' own thread (digi_*): its queue of
   * IQ blocks, the frames in it, the frames dropped because it fell behind */
  GAsyncQueue  *digi_q;
  GThread      *digi_t;
  volatile gint digi_queued;
  volatile gint digi_dropped;  /* frames, since the start (wraps: deltas as guint) */
  gboolean      ncdxf_gap;     /* the beacons got no samples since their last (the source's thread) */
  guint         digi_drop_prev;     /* main loop: at the last minute's end    */
  guint64       digi_frames_prev;   /* … the band's frames then               */
  volatile gint sched_off;     /* its schedule has it off (or every mode it
                                * decodes): nothing decodes it               */
  volatile gint rot_off;       /* [rotation]: in no set that is on now — it
                                * takes no receiver (sched_off is set too)   */
  gboolean      sched_band;    /* main loop: its own schedule has it off      */
  volatile gint mode_off;      /* the modes its schedules have off now
                                * (1 << SKIM_HD_M_*)                          */
  /* a phased band's own IQ from both antennas (band_combine.h; source
   * thread): the digital modes' (never a station's weight) and the
   * waterfall's (the band as its decoders hear it) — each made only while
   * something takes it, and once where the two are the same */
  BandComb      bcd, bcw;
  gint64        bc_next_us;
  gboolean      bc_same;
  guint         ft8_div;       /* FT8/FT4 here take each antenna beside the
                                * combination (ft8.h's SKIM_FT8_DIV_*)        */
  gboolean      js8_div;       /* … and JS8, decoded on all three (merged)    */
  gboolean      wspr_div;      /* … WSPR ([phase] merged_wspr)                */
  gboolean      jtty_div;      /* … JTTY ([phase] merged_jtty)                */
  gboolean      ohf_div;       /* … OHF ([phase] merged_ohf)                  */
  SkimPhaseHist *phist;        /* main loop: what phasing gave, kept (phase_hist.h) */
  SkimDigiHist  *dhist;        /* merged FT8/FT4 and JS8 cycles, kept (digi_hist.h;
                                * the decoders' threads add)                     */
  /* the phasing panel's state, live (main loop): what Save writes */
  gint          ph_mode;
  double        ph_gain, ph_phase;
  double        ph_mem[3][2];
  /* what the config says (Settings, [phase] mode / the band's phase=, or the
   * panel's Save): a change from the waterfall is live only while someone
   * watches the band there, then the band goes back to it (Dan, 2026-12-04) */
  gint          ph_conf_mode;
  double        ph_conf_gain, ph_conf_phase;
  gboolean      ph_live;       /* the waterfall changed it, not saved          */
  /* the watchdog (main loop, phase_watch_tick): the measured gain summed
   * over a window of measured seconds; a band that stays under the better
   * antenna runs on that antenna alone for a while */
  double        wd_sum, wd_ab;
  guint         wd_n;
  gint64        wd_from_us;    /* the window's first second                    */
  gint          wd_ant;        /* held on SKIM_PHASE_A / _B (-1: not held)     */
  gint64        wd_until_us;   /* … until then (monotonic)                     */
  gint64        wd_until_unix;
  double        wd_gain_db;    /* what the window that tripped it measured     */
  guint         ph_nman;       /* channels with a hand-set weight              */
  gint64        ph_idle_us;    /* since when nobody watches it (0 = watched)   */
  /* [datalog] phase (main loop, phase_dlog_tick): what the last second
   * saw — a change is an event's line */
  gboolean      dl_init, dl_bmiss;
  gint          dl_mode, dl_wd;
  guint         dl_nman, dl_ngrp;
  guint8       *dl_grp;        /* per noise group: bit 0 reference B, bit 1 its null on */
  GArray       *dl_guard;      /* double: the guarded channels' Hz             */
  /* [db] analysis: why each decoder was paused at the last look (main loop) */
  const char   *db_why[M_N];
  gboolean      db_why_init;
  volatile gint ptt_hub;       /* a worker: the hub's station transmits (its
                                * frames' flag — source_hub.c, rx_tx_cb)     */
  /* a phased band a worker decodes, at the hub (docs/HUB.md "A phased band
   * on a worker"): what the worker sends of its phasing while this hub's
   * page looks at it — the panel's JSON (PHJ) and the band coefficients
   * (PHC, for this hub's waterfall Σ) — under h->rlock; when this hub asked
   * last (the main loop, PHW) */
  char         *r_phj;
  gint64        r_phj_us;
  float        *r_ca, *r_cb;   /* 2·r_nc each                                  */
  guint         r_nc;
  double        r_first, r_spacing;
  gint64        r_coef_us;
  gint64        r_phw_us;
  gint          r_sum;         /* the source thread: this waterfall's Σ is the worker's (1), A (0) */
  /* … and at the worker (the main loop): the hub watches it (PHW, PHP),
   * the tuned channel its panel asked about, the PHJ and PHS sent */
  gint64        hub_watch_us;
  char          hub_hz[24];
  gint64        phj_sent_us;
  gint64        phs_min;
} Band;

typedef struct {
  SkimHdConfig cfg;
  char    *cfg_path;
  /* start switches: the command line wins over the config */
  int      console_s;          /* -1 = the config's (10)                      */
  int      http_port;          /* -1 = the config's (8074)                    */
  int      https_port;         /* the page over TLS, 0 = none (tls_cert.h)    */
  gboolean take_over;          /* --take-over: the first start only           */
  char    *switches_json;      /* the SKIM_* switches set at start            */
  char   **argv;               /* as started, for a restart without a supervisor */
  gint64   started_us;         /* real time of this start: tells starts apart */
  gint64   offline_since;      /* unix s the radio stopped streaming (0 = it streams) */
  gboolean joined;             /* a helper that joined its hub by itself ([hub] join) */
  char     joined_hub[96];     /* … its address:port                           */
  gint64   join_lost_us;       /* … since when no IQ comes (0 = it streams; not
                                * joined: since when the radio is offline)     */
  gint64   join_next_us;       /* not joined: the next look for a hub offering bands */
  gint     join_busy;          /* … a look running on its thread                */
  char    *join_found;         /* … its answer, for the main loop (join_lock)   */
  GMutex   join_lock;
  char    *cfg_text;           /* the config this start runs (what a worker's
                                * fragment is cut from)                      */

  Band     band[SKIM_HD_MAX_BANDS];
  guint    nb;

  SkimIqSource      *src;
  SkimIqSourceStatus src_st;   /* main loop: refreshed every tick             */
  guint64   packets_prev;
  double    pps;
  int       exit_code;         /* != 0: stop the main loop with it            */
  SkimRbnFeed    *feed;
  SkimRbnFeed    *rbn;         /* [rbn]: the Aggregator's port (delayed)      */
  SkimHdWsjtx    *wsjtx;       /* … FT8/FT4 to its FT# tab (WSJT-X's UDP); NULL */
  /* [rotation] (rotation.h), main loop: the set on now (-1: none yet), the
   * next change and its set, the minute they were looked at                 */
  int             rot_set, rot_next_set;
  gint64          rot_next, rot_min;
  char           *sett;        /* SKIMMER/SETT's bands ("lo-hi,…"), from the start */
  char           *sett_level;  /* … and its validation level as answered now    */
  SkimHdPeers    *peers;       /* [peers]: other skimmers' feeds, aggregated  */
  SkimHdDiscovery *disco;      /* answers the LAN's "who is there"            */
  SkimHdHub      *hub;         /* [hub]: bands passed to workers              */
  SkimHdSpotLog  *spot_log;    /* the spots the feed sent (the page's map, DXC) */
  char           *spot_path;   /* … kept there across a restart               */
  SkimOwn        *own;         /* the station's own dictionary (own_calls.h): its
                                * spots of the days before, the learned extractor's */
  char           *own_dir;     /* … its day files                             */
  gint            own_saved;   /* … the last UTC day written                  */
  SkimScpUpdater *scp;
  SkimHdUpdater  *upd;         /* [update]: newer releases (update.h)         */
  SkimHdUpdateEnv upd_env;     /* … this process, as the updater sees it      */
  char           *upd_state;   /* … its state file                            */
  char           *exec_path;   /* a restart execs this (the updated AppImage)
                                * instead of /proc/self/exe                   */
  GMainLoop      *loop;
  gint64          t_start;
  guint64         cpu_prev;    /* clock ticks, utime + stime                  */
  gint64          cpu_prev_us;
  double          cpu_pct;
  /* the helper programs' load, % of one core over the last half minute
   * (their work comes in bursts — an FT8 cycle every 15 s; -1: no reading
   * yet): the ring of their ticks, a second a slot */
  double          cpu_helpers_pct;
  struct { gint64 us; guint64 ticks; } help_ring[32];
  guint           help_n;
  guint64         cpu_mode_prev[M_N];   /* ns, the pipelines' engine threads */
  double          cpu_mode_pct[M_N];    /* CW, RTTY: % of one core           */
  GPtrArray      *temp_paths;  /* the CPU's temperature sensors (°C × 1000)  */
  double          temp_c;      /* the hottest of them now; NAN = none        */
  float           temp_peak;   /* … the minute's hottest (the history)       */
  guint           guard_s;     /* the minute's s the thermal guard watched   */
  guint           load_s;      /* … the CW v4 guard watched                  */
  guint           good_list_n, good_file_n;  /* the good calls: [filter] good, the file */
  /* the Red Pitaya's restarts (stats rp_boot): no radio answering since
   * (0 = it answers), restarts counted for this minute, and when one was
   * counted from the silence (its uptime's fall then is the same one) */
  gint64          silent_since;
  guint           boots_min;
  gint64          boot_silent_at;
  guint           ticks;

  SkimStats *stats;            /* the 7-day history (stats.h)                 */
  SkimHdDisk *disk;            /* its data's disk use over time (diskuse.h)   */
  SkimHdMem  *mem;             /* its memory and malloc's, a minute (memuse.h) */
  volatile gint mem_calm;      /* … and whether malloc's free may be given back now */
  SkimHdCacheDrop *cdrop;      /* [datalog], [record]: out of the page cache once written */
  SkimHdGovernor *gov;         /* adaptive RTTY: what pauses on its own       */
  guint32         bands_used;  /* bands_in_use() as last handed to the source  */
  SkimHdGovernor *gov_fpga;    /* [thermal] fpga_limit_c: the same guard on the
                                * Red Pitaya's FPGA °C (its own instance)     */
  SkimHdVisitors *vis;         /* [visitors]: sign-in and the visitors' log   */
  SkimHdWeb      *web;         /* the page (its seats: [access])               */
  SkimHdManager  *mgr;         /* the manager's password (manager.h)          */
  SkimHdArchive *archive;      /* [archive]: every spot, a file a day; NULL   */
  SkimHdSpotDb  *spotdb;       /* [db]: every spot in SQLite; NULL            */
  SkimHdDbq     *dbq_pub, *dbq_mgr;   /* its query helpers (the page's search); NULL */
  int            db_offline;   /* [db] events: the receiver's state seen (-1 = not yet) */
  SkimHdDatalog *dlog;         /* [datalog]: the decoders' data, for development; NULL */
  SkimHdDlShip  *dlship;       /* a worker's: its session up the link (dlship.h)  */
  GHashTable    *cf_sent;      /* a hub's: file name → "mtime size" last sent to all (main loop) */
  gboolean       cf_scp;       /* a worker's: MASTER.SCP is its hub's, its own updates off */
  gboolean       cf_patt;      /* a worker's: patt3ch.lst is its hub's, its own fetch off */
  gboolean       patt_started; /* skim_hd_patt3ch_start was given its dir           */
  GHashTable    *dl_in;        /* a hub's: worker → guint64[2] bytes, lines refused (rlock) */
  GHashTable    *wlog;         /* a hub's: worker → GQueue of its log lines' JSON (rlock) */
  SkimHdWhist   *whist;        /* a hub's: its workers' machines by the minute (whist.h) */
  guint64        log_seq;      /* a worker's: its log lines sent up (LOG)          */
  SkimHdWaterfall *wf;         /* the page's waterfall (idle while unwatched) */
  SkimHdFastRx    *fastrx;     /* Fast RX: the fast bitstream's receivers (fastrx.h) */
  SkimHdShare     *share;      /* [share]: this PC as a Red Pitaya (p1share.h)  */
  SkimHdShareHist *shist;      /* … what it did by the minute (share_hist.h)     */
  char            *share_why;  /* [share] on, not serving: why (the port taken, a worker) */
  SkimHdWspr *wspr;            /* [wspr]: WSPR decoded beside; NULL = off     */
  GHashTable *wspr_fold;       /* "CALL band" → the unix s it went to the page
                                * (wspr_spot, its decoder thread only)       */
  SkimHdFt8  *ft8;             /* [ft8]: FT8/FT4 decoded beside; NULL = off   */
  SkimHdJs8  *js8;             /* [js8]: JS8 decoded beside; NULL = off       */
  SkimHdJtty *jtty;            /* JTTY decoded beside (a band's jtty); NULL = off */
  SkimHdOhf  *ohf;             /* OHF decoded beside (a band's ohf); NULL = off */
  SkimHdTimesig *timesig;      /* the time signals (a band's time); NULL = off */
  SkimHdNcdxf   *ncdxf;        /* the NCDXF beacons ([ncdxf]); NULL = off, or no band holds one */
  SkimHdNtpd    *ntpd;         /* [ntp]: their averaged clock for the LAN; NULL = off */
  SkimHdVoacap *voacap;        /* [voacap]: the propagation prediction; NULL = off */
  SkimHdProp   *prop;          /* each band's conditions by its own history (prop.h) */
  SkimHdExtcmp *extcmp;        /* the extractors against the RBN while a shadow runs (extcmp.h) */
  gboolean      gated_used;    /* an extractor runs the Gated Rule: patt3ch.lst kept (patt3ch.h) */
  gint64        prop_min;      /* the minute last handed to it                  */
  SkimPskr   *pskr;            /* [ft8]/[js8] upload: to PSK Reporter; NULL = off */
  SkimUplink *uplink;          /* [server]: the spots to an IonoSpotter Server; NULL = off */
  char       *relay_key;       /* [server] waterfall: this start's key (web.c relayed) */
  gint64      uplink_state_s;  /* when its state was last handed in (unix s) */
  SkimPanoAsk pano;            /* the manager's answer about sharing (pano_ask.h) */
  char      *archive_err;      /* the last flush error logged (no repeats)    */
  gint64    minute;            /* the unix minute being collected             */
  guint64   min_frames_prev, min_lost_prev;
  guint64   min_pipe_drop_prev, min_ft8_skip_prev, min_js8_skip_prev;   /* the losses' counters */
  guint64   min_pipe_off_prev, min_ft8_off_prev, min_js8_off_prev;      /* … and what they are a part of */
  /* the cluster: the workers' minute (MIN/MING lines) — rlock */
  gboolean  hub_workers;               /* a band of this hub's is a worker's */
  GMutex    rlock;
  gint64    rg_min;                    /* the minute rg[] is of            */
  float     rg[SKIM_SG_N];             /* the workers' losses summed (NaN: none) */
  guint     rg_n;                      /* … how many workers sent it       */
  guint64   min_cpu_prev, min_mode_prev[M_N];  /* CPU at the last minute's end  */
  guint64   min_child_prev;                     /* … the helper programs'        */
  gint64    min_cpu_us;                         /* … and when (0 = not yet)      */
  guint     minutes;           /* minutes recorded since start                */

  GMutex   snap_lock;          /* the web page's copy of the status           */
  char    *snap_json;

  /* DeepCW: the model on disk, why a band that asks for it runs v3, and a
   * fetch the web page started (on its own thread, under dcw_lock) */
  gboolean      dcw_wanted;    /* a band names deepcw                         */
  gboolean      v4_wanted;     /* a band decodes with CW v4                   */
  /* CW v4's compute check (v4_bench_*): the measurement, cached per CPU,
   * encoder, threads and version in <state>/v4-bench.ini */
  GMutex        v4b_lock;
  const char   *v4b_state;     /* "none", "running", "done", "failed"         */
  double        v4b_wps;       /* windows a second on v4b_threads             */
  guint         v4b_threads;
  char          v4b_isa[16];
  gint64        v4b_at;        /* unix s                                      */
  GThread      *v4b_thread;
  float         v4_peak;       /* the week's most CW decoders active at once  */
  guint64       v4_ticks_prev, v4_skipped_prev;   /* the minute's late share    */
  gint64        v4_peak_minute;
  char         *dcw_model;     /* where the engine looks for it               */
  char         *dcw_base_url;  /* $SKIM_DEEPCW_URL, NULL = upstream           */
  char         *dcw_ca;        /* TLS trust store (AppImage)                  */
  char         *dcw_fallback;  /* why the bands asking for it run v3          */
  GMutex        dcw_lock;
  gboolean      dcw_model_ok;
  char         *dcw_model_err;
  const char   *dcw_state;     /* idle | running | done | failed              */
  guint64       dcw_got, dcw_total;
  char         *dcw_err;
  GThread      *dcw_thread;
  GCancellable *dcw_cancel;
  SkimHdRp     *rp;            /* the Red Pitaya over SSH (rp_manage.h)       */
  char         *rp_last_board; /* the board a probe found: the source's limits
                                * (rp_boards.h key; NULL = not known)        */
  SkimPpmRbn   *ppm;           /* the clock's ppm against the RBN (ppm_rbn.h) */
  SkimHdSpeedtest *speedtest;  /* this PC's connection, M-Lab ndt7 (speedtest.h) */
  SkimHdMqtt   *mqtt;          /* [mqtt]: a value for the top bar (mqtt.h); NULL = off */
  SkimHdInbox  *inbox;         /* [inbox]: JS8 / OHF messages to the station (inbox.h); NULL = off */
  char         *inbox_why;     /* … why it is off while [inbox] enabled (no call); NULL */
  SkimHdIgate  *igate;         /* [aprsis], [sondehub] (igate.h); NULL = neither    */
  char         *aprs_why;      /* APRS-IS wanted but not running: why (NULL = runs)  */
  char         *sh_why;        /* … SondeHub                                         */
  char         *od_why;        /* … ohfd.org                                         */
  SkimIgateHist *ighist;       /* what it sent, by the day (igate_hist.h); NULL = never on; the main loop's */
  GRWLock       igate_rw;      /* h->igate: written by igate_start (the main loop), read
                                * by the decoders' threads that hand it frames        */
  guint         od_tick;       /* its dials' look (30 s), 0 = none                   */
  guint         rp_tick;       /* seconds since its last status read          */
  gboolean      rp_probed;
  gint64        rp_up_us;      /* its first tick (monotonic)                  */
  gint64        rp_upd_us;     /* the agent's last update by itself began (0 = none) */
  /* the station's PTT (S53ZO's PR #1, 2026-12-15): POST /api/ptt, or on a
   * worker the hub's flag; every block takes it as it comes in (rx_iq2_cb) */
  volatile gint ptt_tx;        /* transmitting now (POST /api/ptt)            */
  volatile gint ptt_n;         /* overs since the start                       */
  volatile gint ptt_last_s;    /* unix s the last one began (0 = none yet)    */
  volatile gint ptt_via;       /* 1 POST /api/ptt, 2 the hub                  */
  volatile gint ptt_said;      /* the first over said in the log              */
} Hd;

/* the igate's (defined by the OHF callbacks) */
static const char *aprs_pass_state(const char *call);
static char *igate_status_json(Hd *h, int which, gboolean manager);
static gboolean aprs_pass_ok(const char *call, const char *pass);
static void igate_start(Hd *h);
static char *ohfd_token_read(void);

static void board_json(Hd *h, GString *json);   /* "rp_board" in status.json */

/* ---- pipeline callbacks (engine threads) ----------------------------------------- */

/* [filter] for the pipelines (engine threads): the config never changes
 * while they run. */
static gboolean call_pass(const char *call, gpointer user) {
  return skim_hd_config_call_pass(&((Hd *)user)->cfg, call);
}

static void text_cb(double freq_hz, const char *text, gpointer user) {
  Dec *b = user;
  guint chars = 0;
  for (const char *c = text; *c; c++) {
    if (g_ascii_isalnum(*c) || *c == '/' || *c == '?') { chars++; }
  }
  if (!chars) { return; }
  const gint64 now = g_get_monotonic_time();
  const gpointer key = GINT_TO_POINTER((gint)(freq_hz / b->bin_hz + 0.5));
  g_mutex_lock(&b->lock);
  Act *a = g_hash_table_lookup(b->active, key);
  if (!a) {
    a = g_new0(Act, 1);
    a->last_us = now;
    g_hash_table_insert(b->active, key, a);
  }
  a->score = act_now(a, now) + chars;
  a->last_us = now;
  g_mutex_unlock(&b->lock);
}

static void station_cb(const SkimStation *st, gpointer user) {
  Dec *b = user;
  g_mutex_lock(&b->lock);
  SkimStation *copy = g_hash_table_lookup(b->stations, st->call);
  if (!copy) {
    copy = g_new0(SkimStation, 1);
    g_hash_table_insert(b->stations, g_strdup(st->call), copy);
    b->appeared++;
  }
  *copy = *st;
  g_mutex_unlock(&b->lock);
}

/* Every line the feed puts out (engine thread): its SNR for the minute. */
static void feed_cb(const SkimStation *st, gpointer user) {
  Dec *b = user;
  const float v = (float)st->snr_db;
  g_mutex_lock(&b->lock);
  g_array_append_val(b->snr, v);
  g_mutex_unlock(&b->lock);
}

static void gone_cb(const SkimStation *st, gpointer user) {
  Dec *b = user;
  g_mutex_lock(&b->lock);
  g_hash_table_remove(b->stations, st->call);
  g_mutex_unlock(&b->lock);
}

static void state_cb(gboolean connected, const char *detail, gpointer user) {
  Dec *b = user;
  if (connected && detail && strstr(detail, "channels")) {
    g_message("%s %s: %s", b->band, MODE_KEY[b->mode], detail);  /* bank sized */
  }
}

/* A phased band's own IQ (docs/PHASING.md, "Band-level output"): the
 * band-level combination of A and B with the coefficients the band's
 * pipeline published (once a second) — the digital modes' (FT8/FT4, JS8,
 * WSPR, JTTY: the reference antenna and a steady interferer's null, never
 * a station's weight) and the waterfall's (the band as its decoders hear
 * it: the stations' weights too, in MRC and Auto). A itself while the
 * coefficients are A alone (mode A, B missing), so switching phasing off
 * shows A again at once. */
static void band_comb_alloc(BandComb *c) {
  if (!c->ca) {
    c->ca = g_new(float, 2 * 16384);
    c->cb = g_new(float, 2 * 16384);
  }
}

/* c's coefficients (c->nc of them) taken: on unless A alone. */
static void band_comb_set(BandComb *c, double first, double spacing, double rate) {
  gboolean only_a = TRUE;
  for (guint k = 0; k < c->nc && only_a; k++) {
    only_a = c->ca[2 * k] == 1.0f && c->ca[2 * k + 1] == 0.0f &&
             c->cb[2 * k] == 0.0f && c->cb[2 * k + 1] == 0.0f;
  }
  c->on = c->nc > 0 && !only_a;
  if (c->on) {
    if (!c->bc) { c->bc = skim_band_combine_new(rate, 0); }
    skim_band_combine_set_weights(c->bc, c->ca, c->cb, c->nc, first, spacing);
  }
}

static void band_comb_coef(Band *b, SkimPipeline *p, double rate) {
  BandComb *const both[2] = { &b->bcd, &b->bcw };
  for (guint w = 0; w < 2; w++) {
    BandComb *c = both[w];
    band_comb_alloc(c);
    double first = 0, spacing = 0;
    c->nc = w == 0 ? skim_pipeline_phase_digi_coef(p, c->ca, c->cb, 16384, &first, &spacing)
                   : skim_pipeline_phase_band_coef(p, c->ca, c->cb, 16384, &first, &spacing);
    band_comb_set(c, first, spacing, rate);
  }
  b->bc_same = b->bcd.nc == b->bcw.nc && b->bcd.on == b->bcw.on &&
               (!b->bcd.nc || (memcmp(b->bcd.ca, b->bcw.ca, 2 * b->bcd.nc * sizeof(float)) == 0 &&
                               memcmp(b->bcd.cb, b->bcw.cb, 2 * b->bcd.nc * sizeof(float)) == 0));
}

static const float *band_comb_run(BandComb *c, const float *a, const float *bb, guint n) {
  if (!c->on || !bb || !c->bc) {
    c->ran = FALSE;
    return a;
  }
  if (!c->ran) { skim_band_combine_reset(c->bc); }    /* after a pause: afresh */
  c->ran = TRUE;
  if (c->cap < n) {
    g_free(c->y);
    c->y = g_new(float, 2 * (gsize)n);
    c->cap = n;
  }
  skim_band_combine_process(c->bc, a, bb, c->y, n);
  return c->y;
}

/* A band a worker decodes and phases, at the hub: the waterfall's
 * coefficients the worker sent (PHC, while this hub's waterfall shows the
 * band's Σ) — A alone when none came for REMOTE_COEF_S. Nothing here
 * decodes the band's digital modes: no digital combination. */
#define REMOTE_COEF_S 5
static void band_comb_remote(Hd *h, Band *b, double rate, gboolean wanted) {
  BandComb *c = &b->bcw;
  band_comb_alloc(c);
  double first = 0, spacing = 0;
  const gint64 now = g_get_monotonic_time();
  g_mutex_lock(&h->rlock);
  c->nc = b->r_nc && now - b->r_coef_us < REMOTE_COEF_S * G_USEC_PER_SEC ? MIN(b->r_nc, 16384u) : 0;
  if (c->nc) {
    memcpy(c->ca, b->r_ca, 2 * (gsize)c->nc * sizeof(float));
    memcpy(c->cb, b->r_cb, 2 * (gsize)c->nc * sizeof(float));
    first = b->r_first;
    spacing = b->r_spacing;
  }
  g_mutex_unlock(&h->rlock);
  band_comb_set(c, first, spacing, rate);
  /* the log, while a viewer takes Σ: when it becomes the worker's, and when
   * it falls back to A (the worker stopped sending) */
  if (!wanted) {
    b->r_sum = 0;
  } else if (c->on != (b->r_sum > 0)) {
    g_message("phase: %s — this waterfall's Σ %s", b->name,
              c->on ? "is the worker's combination (its coefficients)"
                    : "is antenna A alone (no coefficients come from the worker)");
    b->r_sum = c->on ? 1 : 0;
  }
  b->bcd.nc = 0;
  b->bcd.on = FALSE;
  b->bc_same = FALSE;
}

/* The block's two band-level IQs, each only if wanted (NULL out = not). */
static void phase_band_iq(Hd *h, Band *b, const float *a, const float *bb, guint n, double rate,
                          const float **digi, const float **wf) {
  SkimPipeline *p = b->dec[M_CW].p ? b->dec[M_CW].p : b->dec[M_RTTY].p;
  if (!p && !b->worker) {
    if (digi) { *digi = a; }
    if (wf) { *wf = a; }
    return;
  }
  const gint64 now = g_get_monotonic_time();
  if (now >= b->bc_next_us) {
    b->bc_next_us = now + G_USEC_PER_SEC;
    if (p) { band_comb_coef(b, p, rate); } else { band_comb_remote(h, b, rate, wf != NULL); }
  }
  if (b->bc_same) {                             /* one for both */
    const float *y = digi || wf ? band_comb_run(&b->bcd, a, bb, n) : NULL;
    if (!digi && !wf) { b->bcd.ran = FALSE; }
    b->bcw.ran = FALSE;
    if (digi) { *digi = y; }
    if (wf) { *wf = y; }
    return;
  }
  if (digi) { *digi = band_comb_run(&b->bcd, a, bb, n); } else { b->bcd.ran = FALSE; }
  if (wf) { *wf = band_comb_run(&b->bcw, a, bb, n); } else { b->bcw.ran = FALSE; }
}

/* ---- the digital modes' front ends, off the source's thread ---------------------- */
/* FT8/FT4, JS8 and WSPR shift, filter and resample each band's IQ before
 * their decoders (digi_rx.c, wspr.c) — a few % of a core a band, which on
 * HPSDR P1 ran in skim-hpsdr itself, between its packets (Dan, 2026-11-28).
 * Now the source thread copies the block into the band's queue, and the
 * band's own thread runs them in order with the block's arrival time (each
 * band's blocks one thread: the front ends keep their order; the bands side
 * by side, as SKRS's work threads already deliver them). A queue more than
 * DIGI_BEHIND_S behind drops the block and counts it — the decoders see a
 * gap there, as for IQ lost on the wire. */
#define DIGI_BEHIND_S 2.0
enum { DIGI_WSPR = 1, DIGI_FT8 = 2, DIGI_JS8 = 4, DIGI_JTTY = 8, DIGI_OHF = 16, DIGI_TIME = 32, DIGI_NCDXF = 64 };
typedef struct {
  guint   n, what;          /* frames; DIGI_* the band's modes want it       */
  gboolean div;             /* … then antenna A's and B's own (FT8/FT4 and
                             * JS8 on both antennas: ft8.h, js8.h)           */
  gboolean after_gap;       /* DIGI_NCDXF: samples were left out before it   */
  gint64  t_us;             /* its arrival, real time                        */
  gint64  raw_us;           /* … and by the clock nobody sets nor slews (timesig.h) */
  float   iq[];             /* 2n; div: 6n                                   */
} DigiBlock;
static DigiBlock DIGI_STOP;
typedef struct { Hd *h; guint i; } DigiArg;

static gpointer digi_thread(gpointer data) {
  DigiArg *a = data;
  Hd *h = a->h;
  Band *b = &h->band[a->i];
  for (;;) {
    DigiBlock *d = g_async_queue_pop(b->digi_q);
    if (d == &DIGI_STOP) { break; }
    if (d->what & DIGI_WSPR) {
      skim_hd_wspr_push_at(h->wspr, a->i, d->iq, d->n, d->t_us);
      if (d->div && b->wspr_div) {
        skim_hd_wspr_push_div(h->wspr, a->i, SKIM_WSPR_SRC_A, d->iq + 2 * (gsize)d->n, d->n, d->t_us);
        skim_hd_wspr_push_div(h->wspr, a->i, SKIM_WSPR_SRC_B, d->iq + 4 * (gsize)d->n, d->n, d->t_us);
      }
    }
    if (d->what & DIGI_FT8) {
      skim_hd_ft8_push_at(h->ft8, a->i, d->iq, d->n, d->t_us);
      if (d->div) {
        skim_hd_ft8_push_div(h->ft8, a->i, SKIM_FT8_SRC_A, d->iq + 2 * (gsize)d->n, d->n, d->t_us);
        skim_hd_ft8_push_div(h->ft8, a->i, SKIM_FT8_SRC_B, d->iq + 4 * (gsize)d->n, d->n, d->t_us);
      }
    }
    if (d->what & DIGI_JS8) {
      skim_hd_js8_push_at(h->js8, a->i, d->iq, d->n, d->t_us);
      if (d->div && b->js8_div) {
        skim_hd_js8_push_div(h->js8, a->i, SKIM_JS8_SRC_A, d->iq + 2 * (gsize)d->n, d->n, d->t_us);
        skim_hd_js8_push_div(h->js8, a->i, SKIM_JS8_SRC_B, d->iq + 4 * (gsize)d->n, d->n, d->t_us);
      }
    }
    if (d->what & DIGI_JTTY) {
      skim_hd_jtty_push_at(h->jtty, a->i, d->iq, d->n, d->t_us);
      if (d->div && b->jtty_div) {
        skim_hd_jtty_push_div(h->jtty, a->i, SKIM_JTTY_SRC_A, d->iq + 2 * (gsize)d->n, d->n, d->t_us);
        skim_hd_jtty_push_div(h->jtty, a->i, SKIM_JTTY_SRC_B, d->iq + 4 * (gsize)d->n, d->n, d->t_us);
      }
    }
    if (d->what & DIGI_OHF) {
      skim_hd_ohf_push_at(h->ohf, a->i, d->iq, d->n, d->t_us);
      if (d->div && b->ohf_div) {
        skim_hd_ohf_push_div(h->ohf, a->i, SKIM_OHF_SRC_A, d->iq + 2 * (gsize)d->n, d->n, d->t_us);
        skim_hd_ohf_push_div(h->ohf, a->i, SKIM_OHF_SRC_B, d->iq + 4 * (gsize)d->n, d->n, d->t_us);
      }
    }
    if (d->what & DIGI_TIME) {                  /* both antennas: each its own, never the combination
                                                 * (B missing: d->iq is A) */
      const float *ia = d->div ? d->iq + 2 * (gsize)d->n : d->iq, *ib = d->div ? d->iq + 4 * (gsize)d->n : NULL;
      skim_hd_timesig_push2_mono(h->timesig, a->i, ia, ib, d->n, d->t_us, d->raw_us);
    }
    if (d->what & DIGI_NCDXF) {                 /* both antennas: it puts them together by itself */
      const float *ia = d->div ? d->iq + 2 * (gsize)d->n : d->iq, *ib = d->div ? d->iq + 4 * (gsize)d->n : NULL;
      if (d->after_gap) { skim_hd_ncdxf_break(h->ncdxf, a->i); }
      skim_hd_ncdxf_push(h->ncdxf, a->i, ia, ib, d->n, d->t_us);
    }
    g_atomic_int_add(&b->digi_queued, -(gint)d->n);
    g_free(d);
  }
  g_free(a);
  return NULL;
}

/* Source thread: a block for the band's front ends (what: DIGI_*); ant_a
 * and ant_b: the two antennas' own beside it (NULL: not wanted). */
static void digi_push(Hd *h, guint i, const float *iq, guint n, double rate, guint what,
                      const float *ant_a, const float *ant_b) {
  Band *b = &h->band[i];
  if (!b->digi_q) {                            /* the band's first: its thread */
    DigiArg *a = g_new(DigiArg, 1);
    a->h = h;
    a->i = i;
    b->digi_q = g_async_queue_new();
    char *name = g_strdup_printf("skim-digi-%s", b->name);
    b->digi_t = g_thread_new(name, digi_thread, a);
    g_free(name);
  }
  if ((double)g_atomic_int_get(&b->digi_queued) + n > DIGI_BEHIND_S * rate) {
    g_atomic_int_add(&b->digi_dropped, (gint)n);   /* behind: dropped, counted */
    b->ncdxf_gap = TRUE;
    return;
  }
  const gboolean div = ant_a && ant_b;
  DigiBlock *d = g_malloc(sizeof(DigiBlock) + (div ? 6 : 2) * (gsize)n * sizeof(float));
  d->n = n;
  d->what = what;
  d->div = div;
  d->after_gap = b->ncdxf_gap;
  if (what & DIGI_NCDXF) { b->ncdxf_gap = FALSE; }
  d->t_us = g_get_real_time();
  d->raw_us = what & DIGI_TIME ? skim_timesig_raw_us() : 0;
  memcpy(d->iq, iq, 2 * (gsize)n * sizeof(float));
  if (div) {
    memcpy(d->iq + 2 * (gsize)n, ant_a, 2 * (gsize)n * sizeof(float));
    memcpy(d->iq + 4 * (gsize)n, ant_b, 2 * (gsize)n * sizeof(float));
  }
  g_atomic_int_add(&b->digi_queued, (gint)n);
  g_async_queue_push(b->digi_q, d);
}

/* At the end, the source stopped: each band's thread works its queue empty. */
static void digi_stop(Hd *h) {
  for (guint i = 0; i < h->nb; i++) {
    Band *b = &h->band[i];
    if (!b->digi_q) { continue; }
    g_async_queue_push(b->digi_q, &DIGI_STOP);
    g_thread_join(b->digi_t);
    DigiBlock *d;
    while ((d = g_async_queue_try_pop(b->digi_q))) { g_free(d); }
    g_async_queue_unref(b->digi_q);
    b->digi_q = NULL;
    b->digi_t = NULL;
  }
}

/* Source thread: one block of band i to its pipeline (and its recording);
 * iq_b: a phased band's antenna B (docs/PHASING.md; NULL = none or missing)
 * — only the pipelines take it, the rest of the band runs on A for now. */
static void rx_iq2_cb(guint i, const float *iq, const float *iq_b, guint n, double rate,
                      double centre, gpointer user) {
  Hd *h = user;
  Band *b = &h->band[i];
  b->frames += n;
  if (b->rec) { skim_rec_push2(b->rec, iq, iq_b, n, rate, centre); }
  /* the shared IQ (p1share.h): the same samples, copied — a pointer read
   * while no client takes the band */
  if (h->share) { skim_hd_share_push(h->share, i, iq, iq_b, n); }
  const gboolean off = g_atomic_int_get(&b->sched_off);   /* outside its schedule: watched only */
  const guint mo = (guint)g_atomic_int_get(&b->mode_off);
  const gboolean shed = g_atomic_int_get(&b->ft8_paused);   /* the thermal guard's band */
  guint what = 0;                              /* the front ends, on their own thread */
  if (!off && !b->worker) {                    /* a worker's band: it decodes those too */
    if (!(mo & (1u << SKIM_HD_M_WSPR)) && skim_hd_wspr_band_used(h->wspr, i)) { what |= DIGI_WSPR; }
    if (h->ft8 && !shed && skim_hd_ft8_band_used(h->ft8, i)) { what |= DIGI_FT8; }   /* FT8 / FT4
                                                  * by their schedules inside */
    if (h->js8 && !shed && !(mo & (1u << SKIM_HD_M_JS8)) && skim_hd_js8_band_used(h->js8, i)) { what |= DIGI_JS8; }
    if (h->jtty && !shed && skim_hd_jtty_band_used(h->jtty, i)) { what |= DIGI_JTTY; }
    if (h->ohf && !shed && skim_hd_ohf_band_used(h->ohf, i)) { what |= DIGI_OHF; }
    if (h->timesig && !shed && skim_hd_timesig_band_used(h->timesig, i)) { what |= DIGI_TIME; }
  }
  /* the station's PTT: the block takes it as it came in — the pipeline's
   * engine thread may be seconds behind, a worker's link more */
  const gboolean tx = g_atomic_int_get(&h->ptt_tx) || g_atomic_int_get(&b->ptt_hub);
  /* the NCDXF beacons: a worker's band too (its IQ is here as well), and not
   * while the station transmits */
  const gboolean ncdxf = h->ncdxf && skim_hd_ncdxf_band_used(h->ncdxf, i);
  const gboolean beacons = ncdxf && !off && !shed && !tx;
  if (ncdxf && !beacons) { b->ncdxf_gap = TRUE; }
  /* what the band's own IQ is: a phased band's two combinations, each made
   * only while something takes it — the digital modes' decoders, a viewer
   * of the waterfall (who may ask for one antenna alone instead: the
   * monitor switch) */
  const float *digi_iq = iq, *wf_iq = iq;
  if (h->cfg.band[i].phased) {
    const guint want = skim_hd_waterfall_wants(h->wf, i);
    const gboolean wsum = (want & (1u << SKIM_WF_SRC_SUM)) != 0;
    phase_band_iq(h, b, iq, iq_b, n, rate, what ? &digi_iq : NULL, wsum ? &wf_iq : NULL);
    if (want) {
      skim_hd_waterfall_push3(h->wf, i, wsum ? wf_iq : NULL, iq, iq_b ? iq_b : iq, n, rate, centre);
    }
  } else {
    skim_hd_waterfall_push(h->wf, i, iq, n, rate, centre);   /* nothing unless watched */
  }
  if (off) { return; }
  if (what || beacons) {
    /* FT8/FT4 and JS8 on both antennas ([phase] digital), WSPR and JTTY
     * ([phase] merged_wspr, merged_jtty, merged_ohf): each antenna's own beside the
     * combination — not while B is missing (the combination is A then); the
     * time signals and the NCDXF beacons always, they take nothing else */
    const gboolean div = iq_b && (beacons || ((what & DIGI_FT8) && b->ft8_div) || ((what & DIGI_JS8) && b->js8_div) ||
                                  ((what & DIGI_WSPR) && b->wspr_div) || ((what & DIGI_JTTY) && b->jtty_div) ||
                                  ((what & DIGI_OHF) && b->ohf_div) || (what & DIGI_TIME));
    digi_push(h, i, digi_iq, n, rate, what | (beacons ? DIGI_NCDXF : 0), div ? iq : NULL, div ? iq_b : NULL);
  }
  if (b->worker) {                             /* decoded on another PC — a */
    if (h->hub) { skim_hd_hub_push(h->hub, i, iq, iq_b, n, rate, centre, tx); }   /* phased band's
                                                  * A and B: phased there */
    if (iq_b && !off) {                        /* … its merged JTTY and OHF: the minutes */
      if (b->jtty_div) { skim_hd_jtty_remote_took(h->jtty, i, n); }
      if (b->ohf_div) { skim_hd_ohf_remote_took(h->ohf, i, n, rate); }
    }
    return;
  }
  const gboolean phased = h->cfg.band[i].phased;
  for (guint k = 0; k < M_N; k++) {
    if (b->dec[k].p && !g_atomic_int_get(&b->dec[k].paused)) {
      skim_pipeline_set_tx_hold(b->dec[k].p, tx);
      if (phased) {
        skim_pipeline_push2(b->dec[k].p, iq, iq_b, n, rate, centre);
      } else {
        skim_pipeline_push(b->dec[k].p, iq, n, rate, centre);
      }
    }
  }
}

static void rx_iq_cb(guint i, const float *iq, guint n, double rate, double centre,
                     gpointer user) {
  rx_iq2_cb(i, iq, NULL, n, rate, centre, user);
}

/* A phased band's state for status.json: "phase":{…} or null. */
static void phase_json(GString *json, Band *b) {
  SkimPipeline *p = b->dec[M_CW].p ? b->dec[M_CW].p : b->dec[M_RTTY].p;
  SkimPipelinePhase ph;
  if (!p || !skim_pipeline_phase_snapshot(p, &ph, NULL, NULL, NULL, 0)) {
    g_string_append(json, "null");
    return;
  }
  const SkimPhaseSummary *u = &ph.sum;
  /* meas_*: measured on the decoders' marks and spaces (combiner.h) — the
   * numbers the page leads with; the rest: the meters' and the estimates */
  const double v[] = { u->gain_db, u->gain_a_db, u->drop_db, u->drop_p90_db, u->drop_share,
                       u->coherence, u->dmax_db, u->share_b, u->same_dir, u->gain_est_db,
                       u->drop_est_db, u->meas_db, u->meas_a_db, u->meas_b_db, u->meas_ab_db,
                       u->meas_lost, u->ref_b, u->ref_ba_db, u->corr, u->meas_div_db,
                       u->meas_canc_db };
  static const char *const k[] = { "gain_db", "gain_a_db", "drop_db", "drop_p90_db", "drop_share",
                                   "coherence", "dmax_db", "share_b", "same_dir", "gain_est_db",
                                   "drop_est_db", "meas_db", "meas_a_db", "meas_b_db", "meas_ab_db",
                                   "meas_lost", "ref_b", "ref_ba_db", "corr", "meas_div_db",
                                   "meas_canc_db" };
  g_string_append_printf(json, "{\"mode\":\"%s\",\"preset\":\"%s\",\"live\":%s,\"manual\":%u,"
                         "\"b_missing\":%s,\"est\":%s,"
                         "\"updates\":%" G_GUINT64_FORMAT ",\"stations\":%u,\"layer2\":%u,"
                         "\"meas_n\":%u,\"meas_canc_n\":%u,\"guarded\":%u",
                         skim_phase_mode_name(ph.mode),
                         skim_phase_mode_name((SkimPhaseMode)b->ph_conf_mode),
                         b->ph_live ? "true" : "false", b->ph_nman, ph.b_missing ? "true" : "false",
                         ph.est ? "true" : "false", ph.updates, u->stations, u->layer2,
                         u->meas_n, u->meas_canc_n, u->guarded);
  if (b->wd_ant >= 0) {                        /* the watchdog holds the band on one antenna */
    g_string_append_printf(json, ",\"watchdog\":{\"ant\":\"%s\",\"until\":%" G_GINT64_FORMAT
                           ",\"gain_db\":%.2f}", b->wd_ant == SKIM_PHASE_B ? "b" : "a",
                           b->wd_until_unix, b->wd_gain_db);
  } else {
    g_string_append(json, ",\"watchdog\":null");
  }
  for (guint i = 0; i < G_N_ELEMENTS(v); i++) {
    if (isnan(v[i])) {
      g_string_append_printf(json, ",\"%s\":null", k[i]);
    } else {
      g_string_append_printf(json, ",\"%s\":%.2f", k[i], v[i]);
    }
  }
  /* the digital modes ([phase] digital): the windows measured by themselves,
   * B against A, and the reference antenna each decided (null: its group's) */
  static const char *const DIGI[] = { "combined", "window", "merged" };
  g_string_append_printf(json, ",\"digital\":\"%s\",\"win\":[", DIGI[b->js8_div ? 2u : MIN(b->ft8_div, 2u)]);
  SkimPipelinePhaseWin win[SKIM_PIPELINE_WIN_MAX];
  const guint nw = skim_pipeline_phase_wins(p, win, G_N_ELEMENTS(win));
  for (guint i = 0; i < nw; i++) {
    char n[3][G_ASCII_DTOSTR_BUF_SIZE];
    g_string_append_printf(json, "%s{\"lo_khz\":%s,\"hi_khz\":%s,\"ba_db\":%s,\"n\":%u,\"ref\":%s}",
                           i ? "," : "", g_ascii_formatd(n[0], sizeof n[0], "%.3f", win[i].lo_hz / 1e3),
                           g_ascii_formatd(n[1], sizeof n[1], "%.3f", win[i].hi_hz / 1e3),
                           isfinite(win[i].ba_db) ? g_ascii_formatd(n[2], sizeof n[2], "%.1f", win[i].ba_db) : "null",
                           win[i].n, win[i].ref < 0 ? "null" : win[i].ref ? "\"b\"" : "\"a\"");
  }
  g_string_append(json, "]}");
}

/* The thermal guards (the CPU's, the FPGA's) have band i off now. */
static gboolean band_shed(const Hd *h, guint i) {
  return (h->gov && (skim_hd_governor_band_shed(h->gov, i) || skim_hd_governor_band_idle(h->gov, i))) ||
         (h->gov_fpga && skim_hd_governor_band_shed(h->gov_fpga, i));
}

/* Why the governor pauses mode k of band i now (NULL: it runs). */
static const char *paused_why(const Hd *h, guint i, guint k) {
  if (g_atomic_int_get(&h->band[i].rot_off)) { return "rotation"; }
  if (g_atomic_int_get(&h->band[i].sched_off)) { return "schedule"; }
  if ((guint)g_atomic_int_get(&h->band[i].mode_off) & (1u << (k == M_CW ? SKIM_HD_M_CW : SKIM_HD_M_RTTY))) {
    return "schedule";
  }
  if (h->gov && skim_hd_governor_band_shed(h->gov, i)) { return "thermal"; }
  if (h->gov_fpga && skim_hd_governor_band_shed(h->gov_fpga, i)) { return "fpga-hot"; }
  if (h->gov && skim_hd_governor_band_idle(h->gov, i)) { return "idle"; }
  if (k == M_CW && h->gov && skim_hd_governor_band_load_shed(h->gov, i)) { return "v4-load"; }
  if (k == M_RTTY && h->gov && !skim_hd_governor_rtty_on(h->gov)) { return "rtty-adaptive"; }
  return NULL;
}

/* A band passed on to a worker now: named for one (always: the hub waits for
 * it), or offered (@auto) and held by a helper — an offered band nobody
 * holds costs the radio nothing (SKRS: its slot off). */
static gboolean band_passed(Hd *h, guint i) {
  const Band *b = &h->band[i];
  if (!b->worker) { return FALSE; }
  if (strcmp(b->worker, SKIM_HD_HUB_AUTO) != 0) { return TRUE; }
  return h->hub && (skim_hd_hub_offer_free(h->hub) & (1u << i)) == 0;
}

/* The bands whose IQ something here uses now: a decoder that runs, an
 * FT8/JS8/WSPR dial (unless the thermal guard has the band off), a
 * waterfall viewer, a worker, a recording. The source spares the radio the
 * rest (SKRS: their slots off — Dan, 2026-11-27: "pokud skimmer použije 4
 * pásma z 11, ty ostatní nemusí zatěžovat RP"). */
static guint32 bands_in_use(Hd *h) {
  guint32 m = 0;
  for (guint i = 0; i < h->nb && i < 32; i++) {
    const Band *b = &h->band[i];
    if (g_atomic_int_get(&b->rot_off)) { continue; }   /* no receiver for it now, whoever asks */
    gboolean use = band_passed(h, i) || b->rec || skim_hd_waterfall_watched(h->wf, i);
    /* a client of the shared IQ takes it: on through the schedule, the
     * CPU's guard and Closed bands, never through the board's thermal guard
     * (Dan, 2026-12-19: "hlídač má přednost") */
    use = use || (skim_hd_share_band_used(h->share, i) &&
                  !(h->gov_fpga && skim_hd_governor_band_shed(h->gov_fpga, i)));
    const gboolean shed = band_shed(h, i) || g_atomic_int_get(&b->sched_off);
    for (guint k = 0; k < M_N && !use; k++) { use = b->dec[k].p && !paused_why(h, i, k); }
    if (!use && !shed && !b->worker) {         /* a worker's digital modes: there */
      const guint mo = (guint)g_atomic_int_get(&b->mode_off);
      use = skim_hd_ft8_band_used(h->ft8, i) ||
            (skim_hd_js8_band_used(h->js8, i) && !(mo & (1u << SKIM_HD_M_JS8))) ||
            skim_hd_jtty_band_used(h->jtty, i) || skim_hd_ohf_band_used(h->ohf, i) || skim_hd_timesig_band_used(h->timesig, i) ||
            (skim_hd_wspr_band_used(h->wspr, i) && !(mo & (1u << SKIM_HD_M_WSPR)));
    }
    if (use) { m |= 1u << i; }
  }
  return m;
}

/* Each guard learns what is off for other reasons: the other guard's
 * pauses, the utc= windows (so the FPGA's guard does not pick the band the
 * CPU's just paused — 2026-11-27 both took 6 m, and the board stayed hot). */
static void guards_cross(Hd *h) {
  guint32 sched = 0, cpu = 0, fpga = 0;
  for (guint i = 0; i < h->nb && i < 32; i++) {
    if (g_atomic_int_get(&h->band[i].sched_off)) { sched |= 1u << i; }
    if (h->gov && (skim_hd_governor_band_shed(h->gov, i) || skim_hd_governor_band_load_shed(h->gov, i) ||
                   skim_hd_governor_band_idle(h->gov, i))) {
      cpu |= 1u << i;
    }
    if (h->gov_fpga && skim_hd_governor_band_shed(h->gov_fpga, i)) { fpga |= 1u << i; }
  }
  if (h->gov) { skim_hd_governor_set_off_elsewhere(h->gov, sched | fpga); }
  if (h->gov_fpga) { skim_hd_governor_set_off_elsewhere(h->gov_fpga, sched | cpu); }
}

static void bands_apply(Hd *h) {
  h->bands_used = bands_in_use(h);
  if (h->src) { skim_iq_source_set_bands_active(h->src, h->bands_used); }
}

/* The pipelines' paused flags as the governor has them now. */
static void pause_apply(Hd *h) {
  for (guint i = 0; i < h->nb; i++) {
    for (guint k = 0; k < M_N; k++) {
      if (h->band[i].dec[k].p) { g_atomic_int_set(&h->band[i].dec[k].paused, paused_why(h, i, k) != NULL); }
    }
    g_atomic_int_set(&h->band[i].ft8_paused, band_shed(h, i) || g_atomic_int_get(&h->band[i].sched_off));
    const guint mo = (guint)g_atomic_int_get(&h->band[i].mode_off);
    skim_hd_ft8_pause(h->ft8, i, (mo & (1u << SKIM_HD_M_FT8) ? 1u : 0) | (mo & (1u << SKIM_HD_M_FT4) ? 2u : 0));
  }
  guards_cross(h);
  bands_apply(h);
}

/* [rotation]: the set on now (looked at once a minute); TRUE = another one
 * than before — its bands' rot_off set, the source not told yet. */
static gboolean rotation_tick(Hd *h, gint64 now) {
  const SkimHdConfig *c = &h->cfg;
  if (!c->rot_on || now / 60 == h->rot_min) { return FALSE; }
  h->rot_min = now / 60;
  h->rot_next = skim_hd_config_rot_next(c, now, &h->rot_next_set);
  const int set = skim_hd_config_rot_at(c, now);
  if (set == h->rot_set || set < 0) { return FALSE; }
  h->rot_set = set;
  GString *on = g_string_new(NULL), *off = g_string_new(NULL);
  for (guint i = 0; i < h->nb; i++) {
    const gboolean in = (c->rot[set].bands >> i & 1) != 0;
    g_atomic_int_set(&h->band[i].rot_off, !in);
    g_string_append_printf(in ? on : off, " %s", h->band[i].name);
  }
  char *next = NULL;
  if (h->rot_next) {
    GDateTime *t = g_date_time_new_from_unix_utc(h->rot_next);
    char *hm = g_date_time_format(t, "%a %H:%M");
    next = g_strdup_printf("; %s from %s UTC", c->rot[h->rot_next_set].name, hm);
    g_free(hm);
    g_date_time_unref(t);
  }
  g_message("rotation: the set %s is on —%s; resting:%s%s", c->rot[set].name, on->len ? on->str : " no band here",
            off->len ? off->str : " none", next ? next : "");
  g_free(next);
  g_string_free(on, TRUE);
  g_string_free(off, TRUE);
  return TRUE;
}

/* [schedule] (the matrix's windows, utc= too) and [rotation]: a band or a
 * mode that left or entered its window now, another set of bands (once a
 * second; the sun at the station). */
static void schedule_tick(Hd *h) {
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  const gboolean rot = rotation_tick(h, now);
  if (!h->cfg.any_sched && !rot) { return; }
  const int m = (int)((now / 60) % 1440);
  int rise, set;
  skim_hd_config_sun(&h->cfg, now, &rise, &set);
  gboolean changed = rot;
  for (guint i = 0; i < h->nb; i++) {
    const guint off = h->cfg.any_sched ? skim_hd_band_sched_off(&h->cfg.band[i], m, rise, set) : 0;
    const gint band_off = (off & 1u) != 0;
    const guint was = (guint)g_atomic_int_get(&h->band[i].mode_off);
    const gint was_band = h->band[i].sched_band;
    g_atomic_int_set(&h->band[i].sched_off, band_off || g_atomic_int_get(&h->band[i].rot_off));
    if (band_off == was_band && (off & ~1u) == was) { continue; }
    for (guint k = SKIM_HD_SCHED_BAND; k < SKIM_HD_SCHED_N; k++) {
      const gboolean now_off = k ? (off & (1u << k)) != 0 : band_off;
      const gboolean then_off = k ? (was & (1u << k)) != 0 : was_band;
      if (now_off == then_off) { continue; }
      char *w = skim_sched_text(&h->cfg.band[i].sched[k]);
      g_message("schedule: %s%s%s %s (%s)", h->band[i].name, k ? " " : "", SKIM_HD_MODE_KEY[k],
                now_off ? "outside its window — paused" : "in its window — on", *w ? w : "every mode off");
      g_free(w);
    }
    g_atomic_int_set(&h->band[i].mode_off, (gint)(off & ~1u));
    h->band[i].sched_band = band_off;
    changed = TRUE;
  }
  if (changed) { pause_apply(h); }
  if (rot && h->src) { skim_iq_source_set_bands_on(h->src, h->cfg.rot[h->rot_set].bands); }
}

/* ---- status ---------------------------------------------------------------------- */

/* Clock ticks of this process (utime + stime), or with children = TRUE of
 * the children it waited for (cutime + cstime: the helper programs). */
static guint64 cpu_ticks_of(gboolean children) {
  char buf[1024];
  FILE *f = fopen("/proc/self/stat", "r");
  if (!f) { return 0; }
  const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[n] = '\0';
  const char *p = strrchr(buf, ')');           /* comm may contain spaces      */
  unsigned long ut = 0, st = 0;
  long cut = 0, cst = 0;
  if (!p || sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu %ld %ld",
                   &ut, &st, &cut, &cst) != 4) {
    return 0;
  }
  return children ? (guint64)MAX(cut, 0) + (guint64)MAX(cst, 0) : (guint64)ut + st;
}
static guint64 cpu_ticks(void) { return cpu_ticks_of(FALSE); }

/* Clock ticks of the helper programs that RUN now — ionospotter-jttyd (it
 * never ends), a kept-running ionospotter-js8d, an FT8 or WSPR decoder in
 * the middle of its cycle: each child's utime + stime and what it waited
 * for itself, from /proc. The children this process has waited for are in
 * cpu_ticks_of(TRUE); the two together are every helper's CPU (Dan,
 * 2026-12-05: "CPU 16 %, 87 °C" — the page counted this process alone, and
 * the helpers were another 9 cores). FALSE: a kernel that does not list a
 * task's children (no /proc/<pid>/task/<tid>/children) — *out is 0. */
static gboolean live_helper_ticks(guint64 *out) {
  *out = 0;
  GDir *d = g_dir_open("/proc/self/task", 0, NULL);
  if (!d) { return FALSE; }
  gboolean listed = FALSE;
  const char *tid;
  while ((tid = g_dir_read_name(d))) {
    char path[96], *kids = NULL;
    g_snprintf(path, sizeof(path), "/proc/self/task/%s/children", tid);
    if (!g_file_get_contents(path, &kids, NULL, NULL)) { continue; }
    listed = TRUE;
    for (char *p = kids; *p;) {
      char *end = NULL;
      const long pid = strtol(p, &end, 10);
      if (end == p) { break; }
      p = end;
      char buf[1024];
      g_snprintf(path, sizeof(path), "/proc/%ld/stat", pid);
      FILE *f = fopen(path, "r");
      if (!f) { continue; }                      /* gone meanwhile             */
      const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
      fclose(f);
      buf[n] = '\0';
      const char *q = strrchr(buf, ')');
      unsigned long ut = 0, st = 0;
      long cut = 0, cst = 0;
      if (q && sscanf(q + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu %ld %ld",
                      &ut, &st, &cut, &cst) == 4) {
        *out += (guint64)ut + st + (guint64)MAX(cut, 0) + (guint64)MAX(cst, 0);
      }
    }
    g_free(kids);
  }
  g_dir_close(d);
  return listed;
}

/* Every helper program's CPU so far, clock ticks: the ones waited for and
 * the ones running. A helper that ends between the two readings would be
 * counted twice or not at all: read again until none did. js8: a kernel
 * without the children's list still has the kept-running JS8 decoders'. */
static guint64 helper_ticks(SkimHdJs8 *js8) {
  guint64 done = cpu_ticks_of(TRUE), live = 0;
  gboolean listed = FALSE;
  for (int i = 0; i < 4; i++) {
    listed = live_helper_ticks(&live);
    const guint64 again = cpu_ticks_of(TRUE);
    if (again == done) { break; }
    done = again;
  }
  return done + (listed ? live : js8 ? skim_hd_js8_helper_ticks(js8) : 0);
}

/* The CPU's temperature sensors, found once at start: the inputs of a CPU's
 * hwmon chip (coretemp, k10temp, zenpower, cpu_thermal …), else a CPU's
 * thermal zone (x86_pkg_temp, cpu…, soc…). Empty when the machine has none
 * — no temperature, not a wrong one (acpitz and the disks are not the CPU). */
static GPtrArray *temp_sensors(void) {
  static const char *const CHIPS[] = { "coretemp", "k10temp", "zenpower", "cpu_thermal",
                                       "cpu-thermal", "soc_thermal", "cpu", NULL };
  GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
  GDir *d = g_dir_open("/sys/class/hwmon", 0, NULL);
  for (const char *e; d && (e = g_dir_read_name(d));) {
    char *np = g_build_filename("/sys/class/hwmon", e, "name", NULL), *name = NULL;
    if (g_file_get_contents(np, &name, NULL, NULL) && g_strv_contains(CHIPS, g_strstrip(name))) {
      char *dir = g_build_filename("/sys/class/hwmon", e, NULL);
      GDir *hd = g_dir_open(dir, 0, NULL);
      for (const char *f; hd && (f = g_dir_read_name(hd));) {
        if (g_str_has_prefix(f, "temp") && g_str_has_suffix(f, "_input")) {
          g_ptr_array_add(out, g_build_filename(dir, f, NULL));
        }
      }
      if (hd) { g_dir_close(hd); }
      g_free(dir);
    }
    g_free(name);
    g_free(np);
  }
  if (d) { g_dir_close(d); }
  if (out->len) { return out; }
  d = g_dir_open("/sys/class/thermal", 0, NULL);
  for (const char *e; d && (e = g_dir_read_name(d));) {
    if (!g_str_has_prefix(e, "thermal_zone")) { continue; }
    char *tp = g_build_filename("/sys/class/thermal", e, "type", NULL), *type = NULL;
    if (g_file_get_contents(tp, &type, NULL, NULL)) {
      g_strstrip(type);
      if (strcmp(type, "x86_pkg_temp") == 0 || g_str_has_prefix(type, "cpu") ||
          g_str_has_prefix(type, "soc")) {
        g_ptr_array_add(out, g_build_filename("/sys/class/thermal", e, "temp", NULL));
      }
    }
    g_free(type);
    g_free(tp);
  }
  if (d) { g_dir_close(d); }
  return out;
}

static double read_milli_c(const char *path) {
  char *t = NULL;
  double v = NAN;
  if (g_file_get_contents(path, &t, NULL, NULL)) {
    char *end = NULL;
    const double x = g_ascii_strtod(t, &end) / 1000.0;
    if (end != t && x > 0 && x < 200) { v = x; }
  }
  g_free(t);
  return v;
}

/* The lowest critical temperature of those sensors, °C (NAN: none says):
 * a hwmon input's tempN_crit, a thermal zone's "critical" trip point. */
static double cpu_crit_c(const GPtrArray *paths) {
  double crit = NAN;
  for (guint i = 0; paths && i < paths->len; i++) {
    const char *p = paths->pdata[i];
    if (g_str_has_suffix(p, "_input")) {
      char *c = g_strndup(p, strlen(p) - 6);
      char *cp = g_strconcat(c, "_crit", NULL);
      const double v = read_milli_c(cp);
      if (!isnan(v) && !(v >= crit)) { crit = v; }
      g_free(cp);
      g_free(c);
      continue;
    }
    char *dir = g_path_get_dirname(p);                 /* a thermal zone       */
    for (int k = 0; k < 16; k++) {
      char *tp = g_strdup_printf("%s/trip_point_%d_type", dir, k), *type = NULL;
      const gboolean got = g_file_get_contents(tp, &type, NULL, NULL);
      if (got && strcmp(g_strstrip(type), "critical") == 0) {
        char *vp = g_strdup_printf("%s/trip_point_%d_temp", dir, k);
        const double v = read_milli_c(vp);
        if (!isnan(v) && !(v >= crit)) { crit = v; }
        g_free(vp);
      }
      g_free(type);
      g_free(tp);
      if (!got) { break; }
    }
    g_free(dir);
  }
  return crit;
}

/* The hottest of them now, °C (NAN: none, or none readable). */
static double cpu_temp_c(const GPtrArray *paths) {
  double hot = NAN;
  for (guint i = 0; paths && i < paths->len; i++) {
    char buf[32];
    FILE *f = fopen(paths->pdata[i], "r");
    if (!f) { continue; }
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    char *end = NULL;
    const double v = g_ascii_strtod(buf, &end) / 1000.0;
    if (end != buf && v > -50 && v < 200 && !(v <= hot)) { hot = v; }
  }
  return hot;
}

typedef struct {
  guint   channels, active, stations;
  guint64 spots, drops;
} BandStat;

static void band_stat(Dec *b, BandStat *s) {
  memset(s, 0, sizeof(*s));
  if (!b->p) { return; }
  const gint64 now = g_get_monotonic_time();
  s->channels = skim_pipeline_channels(b->p);
  s->spots = skim_pipeline_rbn_spots(b->p);
  s->drops = skim_pipeline_dropped_blocks(b->p);
  s->active = 0;
  g_mutex_lock(&b->lock);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, b->active);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const double sc = act_now(v, now);
    if (sc < 0.1) {
      g_hash_table_iter_remove(&it);
    } else if (sc >= ACTIVE_SCORE) {
      s->active++;
    }
  }
  s->stations = g_hash_table_size(b->stations);
  g_mutex_unlock(&b->lock);
}

static gint station_newest_first(gconstpointer a, gconstpointer b) {
  const SkimStation *x = *(SkimStation *const *)a, *y = *(SkimStation *const *)b;
  return x->last_heard < y->last_heard ? 1 : x->last_heard > y->last_heard ? -1 : 0;
}

/* The band's stations newest first (copies; caller frees the array). */
static GPtrArray *band_recent(Dec *b, guint max) {
  GPtrArray *all = g_ptr_array_new_with_free_func(g_free);
  g_mutex_lock(&b->lock);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, b->stations);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    g_ptr_array_add(all, g_memdup2(v, sizeof(SkimStation)));
  }
  g_mutex_unlock(&b->lock);
  g_ptr_array_sort(all, station_newest_first);
  if (all->len > max) { g_ptr_array_set_size(all, max); }
  return all;
}

/* The pipeline the feed policy is read from: any that feeds (one policy
 * for all). */
static SkimPipeline *feed_pipeline(const Hd *h) {
  if (!h->feed && !h->rbn) { return NULL; }
  for (guint i = 0; i < h->nb; i++) {
    if (h->band[i].dec[M_CW].p) { return h->band[i].dec[M_CW].p; }
  }
  return h->nb ? h->band[0].dec[M_RTTY].p : NULL;
}

static void json_opt_str(GString *o, const char *v);
static gboolean map_centre(const char *loc, gboolean exact, double *lat, double *lon);

/* One mode of a band as JSON fields (no braces): what decodes it, its
 * counters and its newest stations. A mode not decoded gives zeros. */
static void dec_json(GString *json, Dec *d, const char *paused, gint64 now) {
  BandStat s;
  band_stat(d, &s);
  g_string_append(json, "\"paused\":");
  json_opt_str(json, paused);
  g_string_append_printf(json,
      ",\"engine\":\"%s\",\"decoders\":%u,\"active\":%u,\"stations\":%u,"
      "\"spots\":%" G_GUINT64_FORMAT ",\"drops\":%" G_GUINT64_FORMAT ",\"threads\":%u,"
      "\"recent\":[",
      d->p ? skim_pipeline_cw_engine_name(d->p) : "", s.channels, s.active, s.stations,
      s.spots, s.drops, d->p ? skim_pipeline_threads(d->p) : 0);
  /* the shadow extractor beside the one in use (2026-12-11, Dan): who spotted
   * what, and how much of it the other had too (call and band, 15 min) */
  /* … and the second shadow (2026-12-13): "shadow2" the same way */
  for (int k = 0; k < 2; k++) {
    const char *sx = d->p ? skim_pipeline_shadow_name(d->p, k) : NULL;
    if (!sx) { continue; }
    guint mn, mb, sn, sb;
    skim_pipeline_shadow_counts(d->p, k, &mn, &mb, &sn, &sb);
    g_string_truncate(json, json->len - strlen("\"recent\":["));
    if (!k || !skim_pipeline_shadow_name(d->p, 0)) {
      g_string_append_printf(json, "\"extractor\":\"%s\",", skim_pipeline_extractor_name(d->p));
    }
    g_string_append_printf(json, "\"%s\":{\"x\":\"%s\",\"spots\":%u,\"also_main\":%u,"
                           "\"main_spots\":%u,\"main_also\":%u},\"recent\":[",
                           k ? "shadow2" : "shadow", sx, sn, sb, mn, mb);
  }
  GPtrArray *rec = d->p ? band_recent(d, RECENT_STATIONS) : g_ptr_array_new();
  for (guint k = 0; k < rec->len; k++) {
    const SkimStation *st = rec->pdata[k];
    char *jcall = skim_json_str(st->call);
    /* wpm: the CW speed, or the RTTY baud rate */
    g_string_append_printf(json,
        "%s{\"call\":\"%s\",\"freq_hz\":%.0f,\"wpm\":%.0f,\"snr_db\":%.0f,"
        "\"cq\":%s,\"age_s\":%" G_GINT64_FORMAT "}",
        k ? "," : "", jcall, st->freq_hz, st->speed, st->snr_db,
        st->cq ? "true" : "false", (now - st->last_heard) / G_USEC_PER_SEC);
    g_free(jcall);
  }
  g_string_append_c(json, ']');
  g_ptr_array_unref(rec);
}

static const char *engine_key(SkimCwEngine e) {
  return e == SKIM_CW_ENGINE_DEEPCW ? "deepcw" : e == SKIM_CW_ENGINE_V1 ? "v1"
         : e == SKIM_CW_ENGINE_V3 ? "v3" : e == SKIM_CW_ENGINE_V4 ? "v4" : "v2";
}

static void json_opt_str(GString *o, const char *v) {
  if (!v) {
    g_string_append(o, "null");
    return;
  }
  g_string_append_c(o, '"');
  skim_json_append(o, v);
  g_string_append_c(o, '"');
}

/* "deepcw": the model, the runtime, why a band asking for it runs v3, and
 * the fetch the web page can start. */
static void dcw_json(Hd *h, GString *o) {
  g_mutex_lock(&h->dcw_lock);
  g_string_append_printf(o, "{\"wanted\":%s,\"model\":", h->dcw_wanted ? "true" : "false");
  json_opt_str(o, h->dcw_model);
  g_string_append_printf(o, ",\"model_ok\":%s,\"model_error\":",
                         h->dcw_model_ok ? "true" : "false");
  json_opt_str(o, h->dcw_model_ok ? NULL : h->dcw_model_err);
  g_string_append(o, ",\"runtime\":");
  json_opt_str(o, skim_decode_deepcw_runtime_info());
  g_string_append(o, ",\"fallback\":");
  json_opt_str(o, h->dcw_fallback);
  g_string_append_printf(o, ",\"commit\":\"%s\",\"fetch\":{\"state\":\"%s\",\"got\":%"
                         G_GUINT64_FORMAT ",\"total\":%" G_GUINT64_FORMAT ",\"error\":",
                         SKIM_DEEPCW_COMMIT, h->dcw_state, h->dcw_got, h->dcw_total);
  json_opt_str(o, h->dcw_err);
  g_string_append(o, "}}");
  g_mutex_unlock(&h->dcw_lock);
}

/* ---- CW v4's compute check --------------------------------------------------- */

static char *v4_bench_path(void) {
  return g_build_filename(g_get_user_state_dir(), "ionospotter", "v4-bench.ini", NULL);
}

/* what a measurement holds for: this CPU, encoder, thread count, build */
static char *v4_bench_key(guint threads) {
  char *cpu = NULL, *model = g_strdup("?");
  if (g_file_get_contents("/proc/cpuinfo", &cpu, NULL, NULL)) {
    char *m = strstr(cpu, "model name");
    char *colon = m ? strchr(m, ':') : NULL;
    char *e = colon ? strchr(colon, '\n') : NULL;
    if (colon && e) {
      g_free(model);
      model = g_strstrip(g_strndup(colon + 1, (gsize)(e - colon - 1)));
    }
    g_free(cpu);
  }
  const SkimDcw4Net *net = skim_dcw4_net_shared(NULL);
  char *key = g_strdup_printf("%s|%s|%u|%s%s", model,
                              net ? skim_dcw4_net_encoder(net) : "none", threads,
                              SKIMMER_VERSION, SKIMMER_BUILD);
  g_free(model);
  return key;
}

/* the cached measurement, if it is this machine's; TRUE when it was */
static gboolean v4_bench_load(Hd *h) {
  char *path = v4_bench_path();
  GKeyFile *kf = g_key_file_new();
  gboolean ok = g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL);
  const guint threads = skim_decode_cw_v4_workers();
  char *key = v4_bench_key(threads);
  char *have = ok ? g_key_file_get_string(kf, "bench", "key", NULL) : NULL;
  ok = ok && g_strcmp0(have, key) == 0;
  if (ok) {
    g_mutex_lock(&h->v4b_lock);
    h->v4b_wps = g_key_file_get_double(kf, "bench", "windows_per_s", NULL);
    h->v4b_threads = threads;
    char *isa = g_key_file_get_string(kf, "bench", "isa", NULL);
    g_strlcpy(h->v4b_isa, isa ? isa : "", sizeof h->v4b_isa);
    g_free(isa);
    h->v4b_at = g_key_file_get_int64(kf, "bench", "at", NULL);
    h->v4b_state = h->v4b_wps > 0 ? "done" : "none";
    ok = h->v4b_wps > 0;
    g_mutex_unlock(&h->v4b_lock);
  }
  g_free(have);
  g_free(key);
  g_key_file_free(kf);
  g_free(path);
  return ok;
}

static gpointer v4_bench_thread(gpointer user) {
  Hd *h = user;
  const guint threads = skim_decode_cw_v4_workers();
  const double wps = skim_decode_cw_v4_bench(threads, 2.0);
  const SkimDcw4Net *net = skim_dcw4_net_shared(NULL);
  const char *isa = net ? skim_dcw4_net_encoder(net) : "none";
  const gint64 at = g_get_real_time() / G_USEC_PER_SEC;
  g_mutex_lock(&h->v4b_lock);
  h->v4b_wps = wps;
  h->v4b_threads = threads;
  g_strlcpy(h->v4b_isa, isa, sizeof h->v4b_isa);
  h->v4b_at = at;
  h->v4b_state = wps > 0 ? "done" : "failed";
  g_mutex_unlock(&h->v4b_lock);
  if (wps > 0) {
    GKeyFile *kf = g_key_file_new();
    char *key = v4_bench_key(threads);
    g_key_file_set_string(kf, "bench", "key", key);
    g_key_file_set_double(kf, "bench", "windows_per_s", wps);
    g_key_file_set_string(kf, "bench", "isa", isa);
    g_key_file_set_int64(kf, "bench", "at", at);
    char *path = v4_bench_path();
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    GError *err = NULL;
    if (!g_key_file_save_to_file(kf, path, &err)) {
      g_warning("cw-v4: the compute check not saved: %s", err->message);
      g_clear_error(&err);
    }
    g_free(dir);
    g_free(path);
    g_free(key);
    g_key_file_free(kf);
  }
  g_message("cw-v4: compute check — %.0f windows/s on %u thread%s (%s): %.0f keyed channels "
            "in real time", wps, threads, threads == 1 ? "" : "s", isa,
            wps * skim_decode_cw_v4_step_s());
  return NULL;
}

/* a measurement now, unless one runs; FALSE when one already did */
static gboolean v4_bench_start(Hd *h) {
  g_mutex_lock(&h->v4b_lock);
  const gboolean go = g_strcmp0(h->v4b_state, "running") != 0;
  if (go) { h->v4b_state = "running"; }
  g_mutex_unlock(&h->v4b_lock);
  if (!go) { return FALSE; }
  if (h->v4b_thread) { g_thread_join(h->v4b_thread); }
  h->v4b_thread = g_thread_new("cw-v4-check", v4_bench_thread, h);
  return TRUE;
}

/* "v4": CW v4's network, its load and the compute check, flat (the public
 * filter drops the object whole): what runs, the windows, the ticks a
 * channel skipped because its last window was still waiting (the load
 * signal), the workers' CPU; the measurement, the capacity it gives (keyed
 * channels in real time), the need (the week's most CW decoders active at
 * once × 1.5 — the gate opens on lines that never make text, too; with no
 * history 150 a CW band) and the verdict: ok under half the capacity,
 * tight up to it, short over it. */
static void v4_json(Hd *h, GString *o) {
  gboolean any = FALSE;
  guint cw_bands = 0;
  for (guint i = 0; i < h->nb; i++) {
    const Band *b = &h->band[i];
    any |= b->dec[M_CW].p && g_str_has_prefix(skim_pipeline_cw_engine_name(b->dec[M_CW].p), "cw-v4");
    cw_bands += b->dec[M_CW].p != NULL;
  }
  GError *e = NULL;
  const gboolean ok = skim_decode_cw_v4_available(&e);
  char *rt = ok ? skim_decode_cw_v4_runtime_info() : NULL;
  SkimCwV4Stats s;
  skim_decode_cw_v4_stats(&s, FALSE);
  if (h->stats && h->v4_peak_minute != h->minute) {
    h->v4_peak = skim_stats_peak_sum(h->stats, h->minute, SKIM_STATS_MINUTES, 0, SKIM_SM_ACTIVE);
    h->v4_peak_minute = h->minute;
  }
  g_mutex_lock(&h->v4b_lock);
  const double cap = h->v4b_wps * skim_decode_cw_v4_step_s();
  const double need = isnan(h->v4_peak) ? 150.0 * cw_bands : ceil(h->v4_peak * 1.5);
  const char *verdict = !ok || h->v4b_wps <= 0 ? "unknown"
                        : need <= 0.5 * cap   ? "ok"
                        : need <= cap         ? "tight"
                                              : "short";
  g_string_append_printf(o, "{\"running\":%s,\"runtime\":", any ? "true" : "false");
  json_opt_str(o, rt);
  g_string_append(o, ",\"error\":");
  json_opt_str(o, ok ? NULL : e->message);
  g_string_append_printf(o, ",\"workers\":%u,\"windows\":%" G_GUINT64_FORMAT ",\"ticks\":%"
                         G_GUINT64_FORMAT ",\"skipped\":%" G_GUINT64_FORMAT ",\"queued\":%u,"
                         "\"cpu_s\":%.1f,\"bench_state\":\"%s\",\"bench_wps\":%.0f,"
                         "\"bench_threads\":%u,\"bench_isa\":\"%s\",\"bench_at\":%" G_GINT64_FORMAT
                         ",\"capacity\":%.0f,\"need\":%.0f,\"peak_active\":",
                         s.workers, s.windows, s.ticks, s.skipped, s.queued, s.cpu_ns / 1e9,
                         h->v4b_state, h->v4b_wps, h->v4b_threads, h->v4b_isa, h->v4b_at, cap,
                         need);
  if (isnan(h->v4_peak)) {
    g_string_append(o, "null");
  } else {
    g_string_append_printf(o, "%.0f", h->v4_peak);
  }
  g_string_append_printf(o, ",\"verdict\":\"%s\"}", verdict);
  g_mutex_unlock(&h->v4b_lock);
  g_clear_error(&e);
  g_free(rt);
}

static char *json_error(guint *st, guint code, const char *msg);

/* GET /api/phase?band=: a phased band's line for the waterfall's spectrum —
 * the snapshot's rows (pipeline.h: gain, drop, dmax; one value a channel in
 * frequency order, 0.25 dB steps, -128 = none) and where they lie. No
 * addresses or machine readings: the same for everyone who sees the data. */
/* A phased band a worker decodes, at the hub (docs/HUB.md "A phased band
 * on a worker"): the worker's own answer to this question, as it last sent
 * it (PHJ; the page asks every 2 s, so it is one question behind — and the
 * first look after a while gets the last one, up to REMOTE_PHJ_S old) — and
 * the question passed on to it (PHW: the tuned channel; it answers within a
 * round trip). */
#define REMOTE_PHJ_S 60
static char *phase_remote_get(Hd *h, guint i, GHashTable *q) {
  Band *b = &h->band[i];
  const gint64 now = g_get_monotonic_time();
  if (h->hub && now - b->r_phw_us >= G_USEC_PER_SEC / 4) {
    const char *hzs = q ? g_hash_table_lookup(q, "hz") : NULL;
    const double hz = hzs && *hzs ? g_ascii_strtod(hzs, NULL) : NAN;
    char *l = isfinite(hz) && hz > 0 ? g_strdup_printf("PHW %s %.0f 1", b->name, hz)
                                     : g_strdup_printf("PHW %s - 1", b->name);
    skim_hd_hub_send_ctl(h->hub, i, l);
    g_free(l);
    b->r_phw_us = now;
  }
  char *out = NULL;
  g_mutex_lock(&h->rlock);
  if (b->r_phj && now - b->r_phj_us < REMOTE_PHJ_S * G_USEC_PER_SEC) { out = g_strdup(b->r_phj); }
  g_mutex_unlock(&h->rlock);
  return out ? out : g_strdup("{\"phased\":false}");
}

static char *web_phase_get(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                           gpointer user) {
  (void)who; (void)type;
  Hd *h = user;
  const char *band = q ? g_hash_table_lookup(q, "band") : NULL;
  for (guint i = 0; band && i < h->nb; i++) {
    if (strcmp(h->band[i].name, band) != 0)
      continue;
    Band *b = &h->band[i];
    if (b->worker && h->cfg.band[i].phased) { return phase_remote_get(h, i, q); }
    SkimPipeline *p = b->dec[M_CW].p ? b->dec[M_CW].p : b->dec[M_RTTY].p;
    SkimPipelinePhase ph;
    gint8 *rows = g_new(gint8, 4 * 16384);
    if (!p || !skim_pipeline_phase_snapshot(p, &ph, rows, rows + 16384, rows + 32768, 16384)) {
      g_free(rows);
      return g_strdup("{\"phased\":false}");
    }
    const guint nmeas = skim_pipeline_phase_meas_row(p, rows + 3 * 16384, 16384);
    GString *o = g_string_new(NULL);
    g_string_append_printf(o, "{\"phased\":true,\"band\":\"%s\",\"mode\":\"%s\",\"est\":%s,"
                           "\"b_missing\":%s,\"centre_hz\":%.0f,\"first_hz\":%.1f,"
                           "\"spacing_hz\":%.1f,\"enbw_hz\":%.1f", b->name, skim_phase_mode_name(ph.mode),
                           ph.est ? "true" : "false", ph.b_missing ? "true" : "false",
                           ph.centre_hz, ph.first_hz, ph.spacing_hz, ph.enbw_hz);
    /* the panel: the Fixed weight now; the one weight that takes the most
     * out of the band's noise now, in any mode ("Find the null": combiner.h
     * skim_combiner_null_weight — y = a + g·e^{jφ}·b, and the coherence it
     * rests on); the memories */
    {
      g_string_append_printf(o, ",\"fixed_gain_db\":%.2f,\"fixed_phase_deg\":%.1f", b->ph_gain,
                             b->ph_phase);
      if (ph.null_coh >= 0 && isfinite(ph.null_gain_db) && isfinite(ph.null_phase_deg)) {
        g_string_append_printf(o, ",\"adapt_gain_db\":%.2f,\"adapt_phase_deg\":%.1f,\"adapt_coh\":%.3f",
                               ph.null_gain_db, ph.null_phase_deg, ph.null_coh);
      } else {
        g_string_append(o, ",\"adapt_gain_db\":null,\"adapt_phase_deg\":null,\"adapt_coh\":null");
      }
      {
        char num[10][G_ASCII_DTOSTR_BUF_SIZE];
        const SkimPhaseSummary *u = &ph.sum;
        const double v[10] = { u->meas_db, u->meas_a_db, u->meas_b_db, u->meas_ab_db, u->meas_lost,
                               u->ref_b, u->corr, u->coherence, u->meas_div_db, u->meas_canc_db };
        for (guint k = 0; k < 10; k++) {
          if (isfinite(v[k])) { g_ascii_formatd(num[k], sizeof num[k], "%.3f", v[k]); }
          else { g_strlcpy(num[k], "null", sizeof num[k]); }
        }
        g_string_append_printf(o, ",\"sum\":{\"meas_db\":%s,\"meas_a_db\":%s,\"meas_b_db\":%s,"
                               "\"meas_ab_db\":%s,\"meas_lost\":%s,\"ref_b\":%s,\"corr\":%s,"
                               "\"coherence\":%s,\"meas_div_db\":%s,\"meas_canc_db\":%s,"
                               "\"meas_n\":%u,\"meas_canc_n\":%u,\"guarded\":%u}",
                               num[0], num[1], num[2], num[3], num[4], num[5], num[6], num[7],
                               num[8], num[9], u->meas_n, u->meas_canc_n, u->guarded);
      }
      g_string_append_printf(o, ",\"preset\":\"%s\",\"live\":%s,\"watchdog\":%s",
                             skim_phase_mode_name((SkimPhaseMode)b->ph_conf_mode),
                             b->ph_live ? "true" : "false",
                             b->wd_ant < 0 ? "null" : b->wd_ant == SKIM_PHASE_B ? "\"b\"" : "\"a\"");
      g_string_append(o, ",\"mem\":[");
      for (guint k = 0; k < 3; k++) {
        if (isnan(b->ph_mem[k][0])) {
          g_string_append_printf(o, "%snull", k ? "," : "");
        } else {
          g_string_append_printf(o, "%s[%.2f,%.1f]", k ? "," : "", b->ph_mem[k][0], b->ph_mem[k][1]);
        }
      }
      g_string_append_c(o, ']');
    }
    /* hz=: the channel there, for the panel's phasor (the station on A and
     * on B, the weight applied, what it gives; a hand-set weight) */
    const char *hzs = q ? g_hash_table_lookup(q, "hz") : NULL;
    SkimCombinerChanInfo ci;
    double chz = 0;
    if (hzs && *hzs && skim_pipeline_phase_chan(p, g_ascii_strtod(hzs, NULL), &chz, &ci)) {
      char nb[8][G_ASCII_DTOSTR_BUF_SIZE];
      const double v[8] = { ci.sig_a, ci.sig_b, ci.noise_a, ci.noise_b, ci.sig_phase_deg,
                            ci.gain_db, ci.gain_est_db, ci.drop_db };
      for (guint k = 0; k < 8; k++) {
        if (isfinite(v[k])) { g_ascii_formatd(nb[k], sizeof nb[k], "%.6g", v[k]); }
        else { g_strlcpy(nb[k], "null", sizeof nb[k]); }
      }
      g_string_append_printf(o, ",\"chan\":{\"hz\":%.1f,\"steered\":%s,\"layer2\":%s,"
                             "\"sig_a\":%s,\"sig_b\":%s,\"noise_a\":%s,\"noise_b\":%s,"
                             "\"sig_deg\":%s,\"gain_db\":%s,\"gain_est_db\":%s,\"drop_db\":%s,"
                             "\"ca\":[%.6g,%.6g],\"cb\":[%.6g,%.6g],"
                             "\"ref_b\":%s,\"corr\":%s,\"guard\":%s",
                             chz, ci.steered ? "true" : "false", ci.layer2 ? "true" : "false",
                             nb[0], nb[1], nb[2], nb[3], nb[4], nb[5], nb[6], nb[7],
                             ci.ca[0], ci.ca[1], ci.cb[0], ci.cb[1],
                             ci.ref_b ? "true" : "false", ci.corr ? "true" : "false",
                             ci.guard ? "true" : "false");
      /* measured on the decoder's marks and spaces: the SNR of A, of B and
       * of the output in 500 Hz (as the spots' dB), the output over the
       * better antenna, and B over A */
      if (ci.meas) {
        const double to500 = ph.enbw_hz > 0 ? 10.0 * log10(ph.enbw_hz / 500.0) : 0.0;
        g_string_append_printf(o, ",\"meas\":{\"a\":%.2f,\"b\":%.2f,\"y\":%.2f,\"gain_db\":%.2f,"
                               "\"gain_a_db\":%.2f,\"ab_db\":%.2f",
                               ci.meas_snr_db[0] + to500, ci.meas_snr_db[1] + to500,
                               ci.meas_snr_db[2] + to500, ci.meas_gain_db, ci.meas_gain_a_db,
                               ci.meas_ab_db);
        /* … taken apart: combining (at most bound_db, what independent
         * noise allows), the noise both antennas hear alike that a null
         * cancelled, the best one weight on these samples, the noise's
         * |γ|² (combiner.h SkimCombinerSplit) */
        const SkimCombinerSplit *sp = &ci.meas_split;
        const double sv[5] = { sp->div_db, sp->canc_db, sp->bound_db, sp->best_db, sp->ncoh };
        static const char *const sk[5] = { "div_db", "canc_db", "bound_db", "best_db", "ncoh" };
        for (guint q = 0; q < 5; q++) {
          if (isfinite(sv[q])) { g_string_append_printf(o, ",\"%s\":%.3f", sk[q], sv[q]); }
          else { g_string_append_printf(o, ",\"%s\":null", sk[q]); }
        }
        g_string_append_c(o, '}');
      } else {
        g_string_append(o, ",\"meas\":null");
      }
      if (ci.manual) {
        g_string_append_printf(o, ",\"manual\":[%.2f,%.1f]}", ci.manual_gain_db, ci.manual_phase_deg);
      } else {
        g_string_append(o, ",\"manual\":null}");
      }
    }
    /* meas: the gain row's measured part alone (−128 where the gain is
     * the combiner's estimate, or none) */
    static const char *const key[4] = { "gain", "drop", "dmax", "meas" };
    const guint n = MIN(ph.nchan, 16384u);
    for (guint r = 0; r < 4; r++) {
      g_string_append_printf(o, ",\"%s\":[", key[r]);
      for (guint k = 0; k < (r == 3 ? MIN(n, nmeas) : n); k++) {
        g_string_append_printf(o, "%s%d", k ? "," : "", rows[r * 16384 + k]);
      }
      g_string_append_c(o, ']');
    }
    g_string_append_c(o, '}');
    g_free(rows);
    return g_string_free(o, FALSE);
  }
  *st = 404;
  return g_strdup("{\"error\":\"no such band\"}");
}

/* GET /api/phase_hist?band=&hours=&end=[&cols=]: a phased band's coarse
 * waterfall of what phasing gave (phase_hist.h) for the Statistics page;
 * band=all: every phased band's, side by side. */
static char *web_phase_hist(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                            gpointer user) {
  (void)who; (void)type;
  Hd *h = user;
  const char *band = q ? g_hash_table_lookup(q, "band") : NULL;
  const char *hs = q ? g_hash_table_lookup(q, "hours") : NULL;
  const char *es = q ? g_hash_table_lookup(q, "end") : NULL;
  const guint hours = hs ? (guint)CLAMP(g_ascii_strtoull(hs, NULL, 10), 1, 2160) : 24;
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  const gint64 end = es && *es ? MIN((gint64)g_ascii_strtoll(es, NULL, 10), now) : now;
  if (q && g_hash_table_lookup(q, "digi")) {
    /* digi=1: merged decoding's FT8/FT4 and JS8 counts a band over the window
     * (digi_hist.h) — the cycles all three streams decoded, their messages
     * by who decoded them, as status.json's ft8/js8 rx[].div names them */
    static const char *const MODE[SKIM_DIGI_HIST_NMODE] = { "ft8", "js8" };
    GString *o = g_string_new("{\"hours\":");
    g_string_append_printf(o, "%u,\"end\":%" G_GINT64_FORMAT ",\"bands\":[", hours, end);
    gboolean first = TRUE;
    for (guint i = 0; i < h->nb; i++) {
      if (!h->band[i].dhist) { continue; }
      SkimDigiHistSum sm[SKIM_DIGI_HIST_NMODE];
      skim_digi_hist_window(h->band[i].dhist, end, hours, sm);
      g_string_append_printf(o, "%s{\"band\":\"", first ? "" : ",");
      skim_json_append(o, h->band[i].name);
      g_string_append_c(o, '"');
      for (guint m = 0; m < SKIM_DIGI_HIST_NMODE; m++) {
        guint64 all = 0, by[3] = { 0 };
        for (guint x = 1; x < 8; x++) {
          all += sm[m].n[x];
          for (guint y = 0; y < 3; y++) { if (x & (1u << y)) { by[y] += sm[m].n[x]; } }
        }
        g_string_append_printf(o, ",\"%s\":{\"cycles\":%" G_GUINT64_FORMAT ",\"all\":%" G_GUINT64_FORMAT
                               ",\"sum\":%" G_GUINT64_FORMAT ",\"a\":%" G_GUINT64_FORMAT
                               ",\"b\":%" G_GUINT64_FORMAT ",\"only_sum\":%" G_GUINT64_FORMAT
                               ",\"only_a\":%" G_GUINT64_FORMAT ",\"only_b\":%" G_GUINT64_FORMAT
                               ",\"since\":%" G_GINT64_FORMAT,
                               MODE[m], sm[m].cycles, all, by[0], by[1], by[2], sm[m].n[1], sm[m].n[2],
                               sm[m].n[4], sm[m].first_s);
        if (sm[m].snr_n) {
          g_string_append_printf(o, ",\"snr_ba_db\":%.2f}", sm[m].snr_ba_db);
        } else {
          g_string_append(o, ",\"snr_ba_db\":null}");
        }
      }
      g_string_append_c(o, '}');
      first = FALSE;
    }
    g_string_append(o, "]}");
    return g_string_free(o, FALSE);
  }
  if (q && g_hash_table_lookup(q, "verdict")) {
    /* verdict=1: every phased band's window as one number a series (the
     * measured gain over the better antenna, over A, over B …: Statistics
     * → Phasing's "does it pay") — minutes: with a row; n: with the series */
    GString *o = g_string_new("{\"hours\":");
    g_string_append_printf(o, "%u,\"bands\":[", hours);
    gboolean first = TRUE;
    for (guint i = 0; i < h->nb; i++) {
      if (!h->cfg.band[i].phased || skim_hd_band_time_only(&h->cfg.band[i])) { continue; }
      double mean[SKIM_PHASE_HIST_NSUM];
      guint cnt[SKIM_PHASE_HIST_NSUM], held = 0;
      const guint mins = skim_phase_hist_window(h->band[i].phist, end, hours, mean, cnt, &held);
      g_string_append_printf(o, "%s{\"band\":\"", first ? "" : ",");
      skim_json_append(o, h->band[i].name);
      g_string_append_printf(o, "\",\"minutes\":%u,\"held\":%u", mins, held);
      for (guint k = 0; k < SKIM_PHASE_HIST_NSUM; k++) {
        if (cnt[k]) {
          g_string_append_printf(o, ",\"%s\":%.3f", skim_phase_hist_key(k), mean[k]);
        } else {
          g_string_append_printf(o, ",\"%s\":null", skim_phase_hist_key(k));
        }
        if (strcmp(skim_phase_hist_key(k), "meas_db") == 0) {
          g_string_append_printf(o, ",\"meas_minutes\":%u", cnt[k]);
        }
      }
      g_string_append_c(o, '}');
      first = FALSE;
    }
    g_string_append(o, "]}");
    return g_string_free(o, FALSE);
  }
  /* cols=: neighbouring channels averaged to at most that many columns a
   * band (the page asks its canvas's width) */
  const char *cs = q ? g_hash_table_lookup(q, "cols") : NULL;
  const guint cols = cs ? (guint)CLAMP(g_ascii_strtoull(cs, NULL, 10), 16, 16384) : 0;
  if (band && strcmp(band, "all") == 0) {
    /* band=all (2026-12-22, Dan: "všechna pásma naskládaná vedle sebe"):
     * every phased band's history, low to high, the same rows each (the
     * same window: the same t0, step and count) */
    guint *ord = g_new(guint, h->nb), n = 0;
    for (guint i = 0; i < h->nb; i++) {
      if (!h->band[i].phist) { continue; }
      guint at = n++;
      while (at > 0 && h->cfg.band[ord[at - 1]].centre_hz > h->cfg.band[i].centre_hz) {
        ord[at] = ord[at - 1];
        at--;
      }
      ord[at] = i;
    }
    GString *o = g_string_new("{\"bands\":[");
    for (guint j = 0; j < n; j++) {
      const guint i = ord[j];
      char *one = skim_phase_hist_json(h->band[i].phist, end, hours, 720, cols ? cols : 256);
      g_string_append_printf(o, "%s{\"band\":\"", j ? "," : "");
      skim_json_append(o, h->band[i].name);
      g_string_append_printf(o, "\",\"centre_hz\":%.0f,\"h\":%s}", h->cfg.band[i].centre_hz, one);
      g_free(one);
    }
    g_free(ord);
    g_string_append(o, "]}");
    return g_string_free(o, FALSE);
  }
  for (guint i = 0; band && i < h->nb; i++) {
    if (strcmp(h->band[i].name, band) == 0) {
      if (!h->band[i].phist) { return g_strdup("{\"rows\":0}"); }
      return skim_phase_hist_json(h->band[i].phist, end, hours, 720, cols);
    }
  }
  *st = 404;
  return g_strdup("{\"error\":\"no such band\"}");
}

/* POST /api/phase chan=set|clear|clear_all (managers): the channel at hz
 * its own weight, y = a + g·e^{jφ}·b (gain_db, phase_deg), for the band's
 * CW and RTTY pipelines — live only, never saved: gone with the band's
 * other waterfall changes 15 s after nobody watches it (phase_revert_tick). */
/* The watchdog's window and hold of a band, gone (its mode was changed by
 * hand, or the band is set up again). */
static void phase_watch_clear(Band *b) {
  b->wd_sum = b->wd_ab = 0;
  b->wd_n = 0;
  b->wd_from_us = 0;
  b->wd_ant = -1;
  b->wd_until_us = b->wd_until_unix = 0;
}

static char *phase_chan_post(Hd *h, GHashTable *form, const char *band, const char *chan,
                             guint *st) {
  const gboolean set = strcmp(chan, "set") == 0, all = strcmp(chan, "clear_all") == 0;
  if (!set && !all && strcmp(chan, "clear") != 0) {
    *st = 400;
    return g_strdup("{\"error\":\"chan: set, clear or clear_all\"}");
  }
  for (guint i = 0; band && i < h->nb; i++) {
    if (strcmp(h->band[i].name, band) != 0)
      continue;
    if (!h->cfg.band[i].phased) {
      *st = 400;
      return g_strdup("{\"error\":\"the band is not phased\"}");
    }
    Band *b = &h->band[i];
    const char *hzs = g_hash_table_lookup(form, "hz");
    const char *g = g_hash_table_lookup(form, "gain_db"), *ph = g_hash_table_lookup(form, "phase_deg");
    const double hz = hzs ? g_ascii_strtod(hzs, NULL) : NAN;
    const double gain = g ? g_ascii_strtod(g, NULL) : 0.0;
    double phase = ph ? g_ascii_strtod(ph, NULL) : 0.0;
    if (!all && (!isfinite(hz) || hz <= 0)) {
      *st = 400;
      return g_strdup("{\"error\":\"hz: the channel's frequency\"}");
    }
    if (set && (!isfinite(gain) || fabs(gain) > 40 || !isfinite(phase) || fabs(phase) > 360)) {
      *st = 400;
      return g_strdup("{\"error\":\"gain_db -40…40, phase_deg -360…360\"}");
    }
    phase = remainder(phase, 360.0);
    for (guint k = 0; k < M_N; k++) {
      if (b->dec[k].p) { skim_pipeline_phase_manual(b->dec[k].p, all ? -1 : hz, set, gain, phase); }
    }
    SkimPipeline *p0 = b->dec[M_CW].p ? b->dec[M_CW].p : b->dec[M_RTTY].p;
    b->ph_nman = p0 ? skim_pipeline_phase_manual_count(p0) : 0;
    b->ph_live = b->ph_nman > 0 || b->ph_mode != b->ph_conf_mode ||
                 (b->ph_mode == SKIM_PHASE_FIXED && (b->ph_gain != b->ph_conf_gain ||
                                                     b->ph_phase != b->ph_conf_phase));
    b->ph_idle_us = 0;
    phase_watch_clear(b);
    if (set) {
      g_message("phase: %s %.1f kHz its own weight %+.1f dB %.0f° (from the web page)", band,
                hz / 1000.0, gain, phase);
    } else {
      g_message("phase: %s %s (from the web page)", band, all ? "every channel back to the mode's weight"
                                                              : "a channel back to the mode's weight");
    }
    return g_strdup_printf("{\"ok\":true,\"band\":\"%s\"}", b->name);
  }
  *st = 404;
  return g_strdup("{\"error\":\"no such band\"}");
}

/* POST /api/phase (managers): a phased band's combiner, live — the mode and
 * the Fixed weight, for the band's CW and RTTY pipelines; not written to
 * the config (docs/PHASING.md: the panel's Save does that), and only while
 * someone watches the band in the waterfall (phase_revert_tick). */
/* The panel's fixed weight and memories now the band's configured ones (the
 * mode stays [phase] mode's): after Save — at the hub in its config file, at
 * a worker in memory (its hub saved it). */
static void phase_conf_take(Hd *h, guint i) {
  Band *b = &h->band[i];
  SkimHdBand *cb = &h->cfg.band[i];
  cb->phase_mode = -1;
  cb->fixed_gain_db = b->ph_gain;
  cb->fixed_phase_deg = b->ph_phase;
  memcpy(cb->mem, b->ph_mem, sizeof(cb->mem));
  b->ph_conf_gain = b->ph_gain;
  b->ph_conf_phase = b->ph_phase;
  b->ph_live = b->ph_nman > 0 || b->ph_mode != b->ph_conf_mode ||
               (b->ph_mode == SKIM_PHASE_FIXED && (b->ph_gain != b->ph_conf_gain ||
                                                   b->ph_phase != b->ph_conf_phase));
}

static char *phase_post(Hd *h, GHashTable *form, guint *st) {
  const char *band = g_hash_table_lookup(form, "band");
  const char *mode = g_hash_table_lookup(form, "mode");
  const char *chan = g_hash_table_lookup(form, "chan");
  if (chan) {                    /* one channel's hand-set weight (the phasor) */
    return phase_chan_post(h, form, band, chan, st);
  }
  SkimPhaseMode m;
  if (!mode || !skim_phase_mode_parse(mode, &m)) {
    *st = 400;
    return g_strdup("{\"error\":\"mode: auto, mvdr, mrc, fixed, a or b\"}");
  }
  for (guint i = 0; band && i < h->nb; i++) {
    if (strcmp(h->band[i].name, band) != 0)
      continue;
    if (!h->cfg.band[i].phased) {
      *st = 400;
      return g_strdup("{\"error\":\"the band is not phased (ip=ab)\"}");
    }
    Band *b = &h->band[i];
    const char *g = g_hash_table_lookup(form, "gain_db"), *ph = g_hash_table_lookup(form, "phase_deg");
    const double gain = g ? g_ascii_strtod(g, NULL) : b->ph_gain;
    const double phase = ph ? g_ascii_strtod(ph, NULL) : b->ph_phase;
    if (!isfinite(gain) || fabs(gain) > 40 || !isfinite(phase) || fabs(phase) > 360) {
      *st = 400;
      return g_strdup("{\"error\":\"gain_db -40…40, phase_deg -360…360\"}");
    }
    for (guint k = 0; k < 3; k++) {             /* m1..m3 = "gain,phase" | "" (none) */
      char key[4] = { 'm', (char)('1' + k), 0 };
      const char *mv = g_hash_table_lookup(form, key);
      if (!mv) { continue; }
      char *e = NULL;
      const double mg = g_ascii_strtod(mv, &e);
      const double mp = e && *e == ',' ? g_ascii_strtod(e + 1, NULL) : NAN;
      b->ph_mem[k][0] = *mv && !isnan(mp) && fabs(mg) <= 40 && fabs(mp) <= 360 ? mg : NAN;
      b->ph_mem[k][1] = isnan(b->ph_mem[k][0]) ? NAN : mp;
    }
    /* the manager's choice ends the watchdog's hold, whatever it asks for */
    const gboolean held = b->wd_ant >= 0;
    phase_watch_clear(b);
    if (held || m != (SkimPhaseMode)b->ph_mode || gain != b->ph_gain || phase != b->ph_phase) {
      for (guint k = 0; k < M_N; k++) {
        if (b->dec[k].p) { skim_pipeline_phase_set(b->dec[k].p, m, gain, phase); }
      }
      g_message("phase: %s → %s%s (from the web page)", band, skim_phase_mode_name(m),
                m == SKIM_PHASE_FIXED ? " (a fixed weight)" : "");
    }
    b->ph_mode = (gint)m;
    b->ph_gain = gain;
    b->ph_phase = phase;
    /* live until nobody watches the band in the waterfall (phase_revert_tick) */
    b->ph_live = b->ph_nman > 0 || m != (SkimPhaseMode)b->ph_conf_mode ||
                 (m == SKIM_PHASE_FIXED && (gain != b->ph_conf_gain || phase != b->ph_conf_phase));
    b->ph_idle_us = 0;
    const char *action = g_hash_table_lookup(form, "action");
    if (action && strcmp(action, "save") == 0) {
      /* into the config, no restart: the band already runs so */
      char *text = NULL, *out = NULL, *bak = NULL;
      gsize len = 0;
      GError *err = NULL;
      SkimHdConfig chk;
      char *body = NULL;
      if (!g_file_get_contents(h->cfg_path, &text, &len, &err) ||
          !(out = skim_hd_config_set_phase(text, len, band, (gint)m, gain, phase,
                                           (const double (*)[2])b->ph_mem, &err))) {
        body = json_error(st, 400, err->message);
      } else if (!skim_hd_config_parse(&chk, out, strlen(out), h->cfg_path, &err)) {
        body = json_error(st, 400, err->message);
      } else {
        skim_hd_config_clear(&chk);
        if (strcmp(out, text) != 0 && !skim_hd_config_save(h->cfg_path, out, &bak, &err)) {
          body = json_error(st, 500, err->message);
        } else {
          skim_hd_spotdb_config(h->spotdb, "live", out);   /* [db] analysis: the config's history */
          /* the fixed weight and the memories only: the mode stays [phase]
           * mode's, the panel's choice lasts while the band is watched
           * (Dan, 2026-12-05: a saved mode outlived the global one) */
          phase_conf_take(h, i);
          /* what a worker's fragment is cut from: one that connects later
           * gets the band's [phase.<band>] as saved */
          g_free(h->cfg_text);
          h->cfg_text = g_strdup(out);
          g_message("phase: %s saved to %s — fixed %.2f dB %.1f°, the mode stays [phase] mode's (previous: %s)",
                    band, h->cfg_path, gain, phase, bak ? bak : "unchanged");
          body = g_strdup_printf("{\"ok\":true,\"saved\":true,\"band\":\"%s\",\"mode\":\"%s\"}",
                                 b->name, skim_phase_mode_name(m));
        }
      }
      g_clear_error(&err);
      g_free(bak);
      g_free(out);
      g_free(text);
      return body;
    }
    return g_strdup_printf("{\"ok\":true,\"band\":\"%s\",\"mode\":\"%s\"}", b->name,
                           skim_phase_mode_name(m));
  }
  *st = 404;
  return g_strdup("{\"error\":\"no such band\"}");
}

/* POST /api/phase. A phased band a worker decodes (docs/HUB.md "A phased
 * band on a worker"): the same here — the hub keeps the panel's state, Save
 * goes into this config — and the form to the worker (PHP), which applies
 * it to its pipelines (a Save there in memory only: its config is this
 * one's fragment). A hand-set channel is the worker's alone. */
static char *web_phase_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  const char *band = g_hash_table_lookup(form, "band");
  gint wi = -1;
  for (guint i = 0; band && i < h->nb; i++) {
    if (strcmp(h->band[i].name, band) == 0 && h->band[i].worker && h->cfg.band[i].phased) { wi = (gint)i; }
  }
  if (wi < 0) { return phase_post(h, form, st); }
  const gboolean chan = g_hash_table_lookup(form, "chan") != NULL;
  char *body = chan ? NULL : phase_post(h, form, st);
  if (body && *st != 200) { return body; }
  GString *enc = g_string_new(NULL);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, form);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    char *ek = g_uri_escape_string(k, NULL, FALSE), *ev = g_uri_escape_string(v ? v : "", NULL, FALSE);
    g_string_append_printf(enc, "%s%s=%s", enc->len ? "&" : "", ek, ev);
    g_free(ek);
    g_free(ev);
  }
  char *l = g_strdup_printf("PHP %s %s", h->band[wi].name, enc->str);
  g_string_free(enc, TRUE);
  const gboolean sent = h->hub && skim_hd_hub_send_ctl(h->hub, (guint)wi, l);
  g_free(l);
  h->band[wi].r_phw_us = 0;                     /* the next look asks at once */
  if (!sent) {
    const gboolean saved = body && strstr(body, "\"saved\":true");
    g_free(body);
    *st = 503;
    return g_strdup_printf("{\"error\":\"%s is decoded by a worker that cannot take it now (not "
                           "connected, or an older version)%s\"}", h->band[wi].name,
                           saved ? " — saved here: it gets it when it connects" : "");
  }
  return body ? body : g_strdup_printf("{\"ok\":true,\"band\":\"%s\"}", h->band[wi].name);
}

static char *web_v4bench(GHashTable *form, guint *st, gpointer user) {
  (void)form; (void)st;
  Hd *h = user;
  const gboolean started = v4_bench_start(h);
  if (started) { g_message("cw-v4: compute check asked for on the web page"); }
  return g_strdup_printf("{\"ok\":true,\"state\":\"running\",\"started\":%s}",
                         started ? "true" : "false");
}

/* Who restarts this process: "systemd" (the user unit), "supervisor"
 * (SKIM_SUPERVISED=1: exit 75 for a restart) or null (nobody). */
static const char *supervisor_json(void) {
  return g_strcmp0(g_getenv("SKIM_SUPERVISED"), "1") == 0 ? "\"supervisor\""
         : skim_hd_service_under_systemd()                ? "\"systemd\""
                                                          : "null";
}

/* The synthetic source's stations are not on the air: nothing it gives goes
 * to another's service, whatever the config says (Dan, 2026-12-27) — a
 * Panorama, the RBN (its Aggregator's port and UDP), PSK Reporter, WSPRnet,
 * APRS-IS, SondeHub, ohfd.org. The telnet feed, the archive and the database
 * work: they are what a test without a radio is for. A new way out asks here
 * too. The gates send to stand-ins (SKIM_MOCK_OUT). */
static gboolean synthetic_mute(const SkimHdConfig *c) {
  return c->source == SKIM_HD_SOURCE_MOCK && !g_getenv("SKIM_MOCK_OUT");
}
#define SYNTHETIC_WHY "the test signal (no radio) is never sent out"

/* [archive] asked for (whether it could be opened or not). */
static gboolean c_archive_wanted(const Hd *h) { return h->cfg.archive_dir != NULL; }

static void status_build(Hd *h, gboolean print) {
  const gint64 now = g_get_monotonic_time();
  const SkimIqSourceStatus *src = &h->src_st;
  const guint64 lost = src->lost_frames;
  guint64 frames0 = src->frames ? src->frames : h->nb ? h->band[0].frames : 0;
  const double lost_pct = frames0 ? 100.0 * (double)lost / (double)frames0 : 0;
  const guint fclients = h->feed ? skim_rbn_feed_clients(h->feed) : 0;
  const guint64 flines = h->feed ? skim_rbn_feed_lines(h->feed) : 0;
  const gint64 up_s = (now - h->t_start) / G_USEC_PER_SEC;

  GString *con = g_string_new(NULL);
  GString *json = g_string_new(NULL);
  GDateTime *dt = g_date_time_new_now_local();
  char *clock = g_date_time_format(dt, "%H:%M:%S");
  g_date_time_unref(dt);

  g_string_append_printf(con,
      "── %s · %s · lost %.2f %% · %.0f pkt/s · CPU %.0f %% + helpers %.0f %% · feed :%d %u client%s, "
      "%" G_GUINT64_FORMAT " lines · dict %u · up %" G_GINT64_FORMAT ":%02d\n"
      "   band  mode  centre kHz   span kHz        decoders  active  stations  spots  drops  kS/s\n",
      clock, src->state, lost_pct, h->pps, h->cpu_pct, MAX(h->cpu_helpers_pct, 0.0), h->feed ? h->cfg.feed_port : 0,
      fclients, fclients == 1 ? "" : "s", flines, (guint)skim_callsign_dict_size(),
      up_s / 3600, (int)(up_s / 60 % 60));


  char temp[G_ASCII_DTOSTR_BUF_SIZE] = "null";       /* the CPU temperature now */
  char helpers[G_ASCII_DTOSTR_BUF_SIZE] = "null";    /* the helper programs' load, the last half minute */
  if (h->cpu_helpers_pct >= 0) { g_ascii_formatd(helpers, sizeof(helpers), "%.1f", h->cpu_helpers_pct); }
  if (!isnan(h->temp_c)) { g_ascii_formatd(temp, sizeof(temp), "%.1f", h->temp_c); }
  char *jstate = skim_json_str(src->state);
  char *jcall = skim_json_str(h->cfg.feed_call ? h->cfg.feed_call : "");
  char *jhost = skim_json_str(src->host);
  /* the decoder that actually runs (deepcw falls back to cw-v3.1 without its
   * runtime or model) — a feed comparison needs to know which one spotted */
  const char *engine = "";
  for (guint i = 0; i < h->nb && !engine[0]; i++) {
    if (h->band[i].dec[M_CW].p) { engine = skim_pipeline_cw_engine_name(h->band[i].dec[M_CW].p); }
  }
  /* the feed policy that let the spots out — a comparison before and after
   * a policy change must be able to tell the two apart */
  double pol_score = 0, pol_settle = 0, pol_fresh = 0, pol_fold = 0, pol_nd = 0;
  guint pol_hear = 0;
  guint64 folded = 0;
  SkimPipeline *fp = feed_pipeline(h);
  if (fp) {
    skim_pipeline_rbn_policy(fp, &pol_score, &pol_hear, &pol_settle, &pol_fresh);
    skim_pipeline_rbn_fold(fp, &pol_fold, NULL);
    for (guint i = 0; i < h->nb; i++) {
      for (guint k = 0; k < M_N; k++) {
        guint64 n = 0;
        if (h->band[i].dec[k].p) { skim_pipeline_rbn_fold(h->band[i].dec[k].p, NULL, &n); }
        folded += n;
      }
    }
    pol_nd = skim_pipeline_rbn_settle_nodict(fp);
  }
  /* [peers]: who is connected, what came in, what the dedup dropped */
  char *jpeers = h->peers ? skim_hd_peers_json(h->peers) : g_strdup("[]");
  const guint64 dups = h->feed ? skim_rbn_feed_dup_dropped(h->feed)
                     : h->rbn  ? skim_rbn_feed_dup_dropped(h->rbn) : 0;
  /* [rbn]: the Aggregator's port — who is on it, what went out, what waits;
   * `call` the one the RBN shows these spots under (the Aggregator's login),
   * null while none is on or [feed] rbn sends no mode — Status links the
   * RBN's page of it (app.js, 2026-12-20, Dan) */
  char *rcall = h->rbn && (h->cfg.route[SKIM_HD_TO_RBN] & SKIM_HD_TO_CAN[SKIM_HD_TO_RBN])
                    ? skim_rbn_feed_login_call(h->rbn) : NULL;
  char *jrcall = rcall ? skim_json_str(rcall) : NULL;
  char *jrcallq = jrcall ? g_strdup_printf("\"%s\"", jrcall) : g_strdup("null");
  /* … FT8/FT4 to its FT# tab: the first port, each dial's, decodes sent, not delivered */
  char *jfd = h->wsjtx ? skim_hd_wsjtx_dials_json(h->wsjtx) : NULL;
  char *jft = h->wsjtx
      ? g_strdup_printf("{\"port\":%d,\"sent\":%" G_GUINT64_FORMAT ",\"failed\":%" G_GUINT64_FORMAT
                        ",\"dials\":%s}",
                        h->cfg.rbn_ft_port, skim_hd_wsjtx_sent(h->wsjtx), skim_hd_wsjtx_failed(h->wsjtx), jfd)
      : g_strdup("null");
  g_free(jfd);
  char *jrbn = h->rbn
      ? g_strdup_printf("{\"port\":%d,\"delay_s\":%u,\"clients\":%u,\"lines\":%"
                        G_GUINT64_FORMAT ",\"waiting\":%u,\"call\":%s,\"ft\":%s}",
                        h->cfg.rbn_port, skim_rbn_feed_delay(h->rbn),
                        skim_rbn_feed_clients(h->rbn), skim_rbn_feed_lines(h->rbn),
                        skim_rbn_feed_waiting(h->rbn), jrcallq, jft)
      : g_strdup("null");
  g_free(jft);
  g_free(rcall);
  g_free(jrcall);
  g_free(jrcallq);
  /* the radio not streaming: why, and since when — the page's offline
   * window (app.js offlineShow) */
  if (src->streaming) {
    h->offline_since = 0;
  } else if (!h->offline_since) {
    h->offline_since = g_get_real_time() / G_USEC_PER_SEC;
  }
  char *joffline = src->streaming ? g_strdup("null")
      : g_strdup_printf("{\"why\":\"%s\",\"since\":%" G_GINT64_FORMAT "}",
                        src->why ? src->why : "search", h->offline_since);
  g_string_append_printf(json,
      "{\"version\":\"%s\",\"build\":\"" SKIMMER_VERSION SKIMMER_BUILD "\",\"started_us\":%" G_GINT64_FORMAT ",\"time\":\"%s\",\"radio\":\"%s\",\"streaming\":%s,\"host\":\"%s\","
      "\"call\":\"%s\",\"locator\":\"%s\",\"clock_ppm\":%.2f,\"rate\":%u,\"lost_pct\":%.3f,\"packets_per_s\":%.0f,\"cpu_pct\":%.1f,\"cpu_helpers_pct\":%s,\"cpus\":%u,"
      "\"cpu_cw_pct\":%.1f,\"cpu_rtty_pct\":%.1f,\"cpu_temp_c\":%s,"
      "\"engine\":\"%s\","
      "\"feed_policy\":{\"min_score\":%.2f,\"min_hearings\":%u,\"settle_s\":%.1f,"
      "\"settle_nodict_s\":%.1f,"
      "\"fresh_s\":%.1f,\"fold_s\":%.1f,\"folded\":%" G_GUINT64_FORMAT "},"
      "\"switches\":%s,\"supervisor\":%s,"
      "\"rbn\":%s,\"peers\":%s,\"external_dups\":%" G_GUINT64_FORMAT ","
      "\"suppress_cw_on_rtty\":%s,\"feed_port\":%d,\"feed_rtty\":%s,\"feed_clients\":%u,\"feed_lines\":%" G_GUINT64_FORMAT ","
      "\"dict_calls\":%u,\"uptime_s\":%" G_GINT64_FORMAT ",\"offline\":%s,\"hub_joined\":%s",
      SKIMMER_VERSION, h->started_us, clock, jstate, src->streaming ? "true" : "false", jhost, jcall, h->cfg.locator, src->ppm, h->cfg.rate, lost_pct,
      h->pps, h->cpu_pct, helpers, g_get_num_processors(), h->cpu_mode_pct[M_CW], h->cpu_mode_pct[M_RTTY], temp, engine, pol_score,
      pol_hear, pol_settle, pol_nd, pol_fresh,
      pol_fold, folded, h->switches_json, supervisor_json(), jrbn, jpeers, dups,
      h->cfg.suppress_cw_on_rtty ? "true" : "false",
      h->feed ? h->cfg.feed_port : 0, h->cfg.feed_rtty ? "true" : "false", fclients, flines,
      (guint)skim_callsign_dict_size(), up_s, joffline, h->joined ? "true" : "false");
  g_free(joffline);
  {                                            /* the station's PTT (POST /api/ptt) */
    guint held = 0, of = 0;
    for (guint i = 0; i < h->nb; i++) {
      for (guint k = 0; k < M_N; k++) {
        SkimPipeline *p = h->band[i].dec[k].p;
        if (!p || g_atomic_int_get(&h->band[i].dec[k].paused)) { continue; }
        of++;
        if (skim_pipeline_tx_holding(p)) { held++; }
      }
    }
    gboolean tx = g_atomic_int_get(&h->ptt_tx) != 0;
    for (guint i = 0; i < h->nb && !tx; i++) { tx = g_atomic_int_get(&h->band[i].ptt_hub) != 0; }
    const gint last = g_atomic_int_get(&h->ptt_last_s), via = g_atomic_int_get(&h->ptt_via);
    g_string_append_printf(json, ",\"ptt\":{\"tx\":%s,\"n\":%d,\"last\":", tx ? "true" : "false",
                           g_atomic_int_get(&h->ptt_n));
    if (last) { g_string_append_printf(json, "%d", last); } else { g_string_append(json, "null"); }
    g_string_append_printf(json, ",\"via\":%s,\"holding\":%u,\"of\":%u}",
                           via == 1 ? "\"http\"" : via == 2 ? "\"hub\"" : "null", held, of);
  }
  if (h->cfg.source == SKIM_HD_SOURCE_HUB) {   /* a worker: its hub's version, following it */
    char *fj = h->upd ? skim_hd_updater_follow_json(h->upd) : NULL;
    g_string_append(json, ",\"hub_version\":");
    if (src->hub_version[0]) { g_string_append_printf(json, "\"%s\"", src->hub_version); }
    else { g_string_append(json, "null"); }
    g_string_append_printf(json, ",\"follow\":%s", fj ? fj : "null");
    g_free(fj);
  }
  if (h->extcmp) {                             /* the extractors' comparison page: its modes */
    char *xj = skim_hd_extcmp_status_json(h->extcmp);
    g_string_append_printf(json, ",\"extcmp\":%s", xj);
    g_free(xj);
  }
  if (h->cfg.source == SKIM_HD_SOURCE_HPSDR_P1) {     /* the UDP buffer the board's streams want */
    g_string_append_printf(json, ",\"rmem_max\":%ld,\"rmem_want\":%d,\"rmem_min\":%d,\"rmem_command\":\"",
                           skim_hd_rmem_max(), SKIM_HD_RMEM_WANT, SKIM_HD_RMEM_MIN);
    skim_json_append(json, skim_hd_rmem_command());
    g_string_append_c(json, '"');
  }
  if (h->cfg.rp_skrs) {                        /* the board's slots, band by band */
    g_string_append(json, ",\"rp_bands\":[");
    for (guint i = 0; i < h->nb; i++) {
      const gboolean on = (h->bands_used >> i) & 1;
      const char *why = on ? NULL : paused_why(h, i, M_CW);
      if (!on && !why) { why = paused_why(h, i, M_RTTY); }
      g_string_append_printf(json, "%s{\"band\":\"%s\",\"slots\":%u,\"on\":%s,\"why\":", i ? "," : "",
                             h->band[i].name, h->cfg.band[i].phased ? 2u : 1u, on ? "true" : "false");
      if (why) { g_string_append_printf(json, "\"%s\"}", why); } else { g_string_append(json, on ? "null}" : "\"unused\"}"); }
    }
    g_string_append_c(json, ']');
  }
  if (h->gov) { skim_hd_governor_json(h->gov, json); }   /* "rtty_adaptive" */
  if (h->gov_fpga) {                           /* its "thermal" as "fpga_thermal" */
    GString *g = g_string_new(NULL);
    skim_hd_governor_json(h->gov_fpga, g);
    if (g_str_has_prefix(g->str, ",\"thermal\":")) {
      g_string_append(json, ",\"fpga_thermal\":");
      g_string_append(json, g->str + strlen(",\"thermal\":"));
    }
    g_string_free(g, TRUE);
  }
  {                                            /* the managed Red Pitaya (rp_manage.h) */
    char *rpj = h->rp ? skim_hd_rp_status_block(h->rp) : NULL;
    g_string_append_printf(json, ",\"redpitaya\":%s", rpj ? rpj : "null");
    g_free(rpj);
  }
  board_json(h, json);                         /* "rp_board": which board, its limits */
  g_string_append(json, ",\"bands\":[");
  g_free(jstate);
  g_free(jcall);
  g_free(jrbn);
  g_free(jpeers);
  g_free(jhost);

  for (guint i = 0; i < h->nb; i++) {
    Band *b = &h->band[i];
    const double lo = (b->centre_hz - h->cfg.band[i].rate / 2.0) / 1000.0;
    const double hi = (b->centre_hz + h->cfg.band[i].rate / 2.0) / 1000.0;
    for (guint k = 0; k < M_N; k++) {
      Dec *d = &b->dec[k];
      if (!d->p) { continue; }
      BandStat s;
      band_stat(d, &s);
      g_string_append_printf(con,
          "   %-5s %-4s %11.1f   %8.0f–%-8.0f %6u  %6u  %8u  %5" G_GUINT64_FORMAT
          "  %5" G_GUINT64_FORMAT "  %4.0f\n",
          b->name, MODE_KEY[k], b->centre_hz / 1000.0, lo, hi, s.channels, s.active,
          s.stations, s.spots, s.drops, b->ksps);
    }
    /* The band's CW at the top level (what skimmer-compare and older pages
     * read; zeros when the band decodes RTTY only), its RTTY in "rtty". */
    char *jname = skim_json_str(b->name);
    /* rtty_suppressed: CW decodes dropped on an RTTY pair (0 while off) */
    /* engine_wanted: what the config asks for — "deepcw" beside an
     * engine "cw-v3.1" is a band that fell back (the reason: "deepcw") */
    /* an offered band (@auto): the helper that holds it, else "auto" */
    const gboolean offered = b->worker && strcmp(b->worker, SKIM_HD_HUB_AUTO) == 0;
    char holder[40] = "";
    if (offered) { skim_hd_hub_band_holder(h->hub, i, holder, sizeof(holder)); }
    const char *wname = offered && holder[0] ? holder : b->worker;
    if (b->worker) {
      g_string_append_printf(con, "   %-5s %-9s %6.1f   → %s%s, %d spots\n",
                             b->name, h->cfg.band[i].cw && h->cfg.band[i].rtty ? "cw,rtty"
                             : h->cfg.band[i].rtty ? "rtty" : "cw",
                             b->centre_hz / 1000.0,
                             offered && !holder[0] ? "offered, waiting for a helper" : "decoded by ",
                             offered && !holder[0] ? "" : wname,
                             g_atomic_int_get(&b->remote_spots[M_CW]) +
                                 g_atomic_int_get(&b->remote_spots[M_RTTY]));
    }
    /* a band a worker decodes: who, which modes, the spots it sent — the
     * page takes the rest from that worker's own status (hub.workers) */
    char *jw = b->worker ? skim_json_str(wname) : NULL;
    if (jw) {
      g_string_append_printf(json, "%s{\"worker\":\"%s\",\"offered\":%s,\"worker_cw\":%s,\"worker_rtty\":%s,"
                             "\"remote_spots\":%d,\"remote_spots_rtty\":%d,", i ? "," : "", jw,
                             offered ? "true" : "false",
                             h->cfg.band[i].cw ? "true" : "false",
                             h->cfg.band[i].rtty ? "true" : "false",
                             g_atomic_int_get(&b->remote_spots[M_CW]),
                             g_atomic_int_get(&b->remote_spots[M_RTTY]));
    }
    g_free(jw);
    g_string_append_printf(json, "%s\"band\":\"%s\",\"centre_hz\":%.0f,\"ksps\":%.1f,"
                           "\"cw\":%s,\"engine_wanted\":\"%s\","
                           "\"rtty_suppressed\":%" G_GUINT64_FORMAT ",\"phase\":",
                           b->worker ? "" : i ? ",{" : "{", jname, b->centre_hz, b->ksps,
                           b->dec[M_CW].p ? "true" : "false",
                           b->dec[M_CW].p ? engine_key(h->cfg.band[i].cw_engine) : "",
                           b->dec[M_CW].p ? skim_pipeline_rtty_suppressed(b->dec[M_CW].p) : 0);
    phase_json(json, b);
    {                                            /* only the time signals: no spots of its own */
      if (skim_hd_band_time_only(&h->cfg.band[i])) { g_string_append(json, ",\"time_only\":true"); }
    }
    {                                            /* its last opening's conditions */
      char *pj = skim_hd_prop_band_json(h->prop, i);
      g_string_append_printf(json, ",\"prop\":%s,", pj);
      g_free(pj);
    }
    /* merged decoding: the spots an antenna alone gave, since the start */
    g_string_append_printf(json, "\"alone\":{\"FT8\":%d,\"FT4\":%d,\"JS8\":%d,\"WSPR\":%d,\"OHF\":%d},",
                           g_atomic_int_get(&b->alone_spots[0]), g_atomic_int_get(&b->alone_spots[1]),
                           g_atomic_int_get(&b->alone_spots[2]), g_atomic_int_get(&b->alone_spots[3]),
                           g_atomic_int_get(&b->alone_spots[4]));
    g_free(jname);
    dec_json(json, &b->dec[M_CW], b->dec[M_CW].p ? paused_why(h, i, M_CW) : NULL, now);
    g_string_append(json, ",\"rtty\":");
    if (b->dec[M_RTTY].p) {
      g_string_append_c(json, '{');
      dec_json(json, &b->dec[M_RTTY], paused_why(h, i, M_RTTY), now);
      /* the pairs it copies now (published for the band's CW) */
      g_string_append_printf(json, ",\"pairs\":%u}",
                             b->pairs ? skim_rtty_pairs_count(b->pairs, now) : 0);
    } else {
      g_string_append(json, "null");
    }
    g_string_append_c(json, '}');
  }
  g_string_append(json, "],\"hub\":");
  if (h->hub) {
    char *hj = skim_hd_hub_json(h->hub);
    g_string_append(json, hj);
    g_free(hj);
  } else {
    g_string_append(json, "null");
  }
  g_string_append(json, ",\"wspr\":");
  if (h->wspr) {
    char *wj = skim_hd_wspr_status_json(h->wspr);
    g_string_append(json, wj);
    g_free(wj);
  } else {
    g_string_append(json, "{\"on\":false}");
  }
  g_string_append(json, ",\"ft8\":");
  if (h->ft8) {
    char *fj = skim_hd_ft8_status_json(h->ft8);
    g_string_append(json, fj);
    g_free(fj);
  } else {
    g_string_append(json, "{\"on\":false}");
  }
  g_string_append(json, ",\"js8\":");
  if (h->js8) {
    char *jj = skim_hd_js8_status_json(h->js8);
    g_string_append(json, jj);
    g_free(jj);
  } else {
    g_string_append(json, "{\"on\":false}");
  }
  g_string_append(json, ",\"jtty\":");
  if (h->jtty) {
    char *tj = skim_hd_jtty_status_json(h->jtty);
    g_string_append(json, tj);
    g_free(tj);
  } else {
    g_string_append(json, "{\"on\":false}");
  }
  g_string_append(json, ",\"ohf\":");
  if (h->ohf) {
    char *oj = skim_hd_ohf_status_json(h->ohf);
    g_string_append(json, oj);
    g_free(oj);
  } else {
    g_string_append(json, "{\"on\":false}");
  }
  char *tsj = skim_hd_timesig_status_json(h->timesig);     /* the time signals: /api/time has them whole */
  char *ntj = skim_hd_ntpd_json(h->ntpd, FALSE);
  double nla = 0, nlo = 0;                    /* the time stations had here, decoded or not: MSF or WWVB */
  const gboolean npos = map_centre(h->cfg.locator, TRUE, &nla, &nlo);
  char *near = skim_timesig_near_json(npos, nla, nlo);
  char *ncj = skim_hd_ncdxf_status_json(h->ncdxf);
  g_string_append_printf(json, ",\"timesig\":%s,\"time_near\":%s,\"ntp\":%s,\"ncdxf\":%s", tsj, near, ntj, ncj);
  g_free(ncj);
  g_free(near);
  g_free(tsj);
  g_free(ntj);
  g_string_append(json, ",\"voacap\":");
  if (h->voacap) {
    char *vj = skim_hd_voacap_status_json(h->voacap);
    g_string_append(json, vj);
    g_free(vj);
  } else {
    g_string_append(json, "{\"on\":false,\"why\":null}");
  }
  /* why nothing goes to another's service, or null */
  g_string_append(json, synthetic_mute(&h->cfg) ? ",\"muted\":\"" SYNTHETIC_WHY "\"" : ",\"muted\":null");
  g_string_append(json, ",\"uplink\":");
  if (h->uplink) {
    char *uj = skim_uplink_status_json(h->uplink);
    g_string_append(json, uj);
    g_free(uj);
  } else if (h->cfg.server_on && synthetic_mute(&h->cfg)) {
    g_string_append(json, "{\"on\":false,\"why\":\"" SYNTHETIC_WHY "\"}");
  } else {
    g_string_append(json, "{\"on\":false}");
  }
  g_string_append(json, ",\"pskreporter\":");
  if (h->pskr) {
    char *pj = skim_pskr_status_json(h->pskr);
    g_string_append(json, pj);
    g_free(pj);
  } else {
    g_string_append(json, "{\"on\":false}");
  }
  g_string_append_printf(json, ",\"waterfall_viewers\":%u,\"waterfall_listeners\":%u",
                         skim_hd_waterfall_viewers(h->wf), skim_hd_waterfall_listeners(h->wf));
  {                                     /* the listeners' audio threads: cores, blocks dropped late */
    char al[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(al, sizeof(al), "%.3f", skim_hd_waterfall_audio_load(h->wf));
    g_string_append_printf(json, ",\"waterfall_audio_cpu\":%s,\"waterfall_audio_dropped\":%" G_GUINT64_FORMAT,
                           al, skim_hd_waterfall_audio_dropped(h->wf));
  }
  g_string_append(json, ",\"archive\":");
  if (h->archive) {                            /* [archive]: where, today's file */
    char *adir = NULL, *today = NULL, *aerr = NULL;
    guint64 written = 0;
    guint waiting = 0;
    skim_hd_archive_status(h->archive, &adir, &today, &written, &waiting, &aerr);
    g_string_append(json, "{\"dir\":");
    json_opt_str(json, adir);
    g_string_append(json, ",\"file\":");
    json_opt_str(json, today);
    g_string_append_printf(json, ",\"written\":%" G_GUINT64_FORMAT ",\"waiting\":%u,\"error\":",
                           written, waiting);
    json_opt_str(json, aerr);
    g_string_append_c(json, '}');
    g_free(adir); g_free(today); g_free(aerr);
  } else {
    g_string_append(json, c_archive_wanted(h) ? "{\"error\":\"the directory could not be used — see the log\"}" : "null");
  }
  g_string_append(json, ",\"db\":");
  if (h->spotdb) {                             /* [db]: the totals (path: a manager's only) */
    SkimHdSpotDbStatus st;
    skim_hd_spotdb_status(h->spotdb, &st);
    g_string_append(json, "{\"path\":");
    json_opt_str(json, st.path);
    g_string_append_printf(json, ",\"spots\":%" G_GUINT64_FORMAT ",\"calls\":%" G_GUINT64_FORMAT
                           ",\"oldest_t\":%" G_GINT64_FORMAT ",\"bytes\":%" G_GUINT64_FORMAT
                           ",\"written\":%" G_GUINT64_FORMAT ",\"waiting\":%u,\"error\":",
                           st.spots, st.calls, st.oldest_t, st.bytes, st.written, st.waiting);
    json_opt_str(json, st.error);
    guint qs = 0, qr = 0, qf = 0;
    if (h->dbq_pub) { skim_hd_dbq_counts(h->dbq_pub, &qs, &qr, &qf); }
    g_string_append_printf(json, ",\"candidates\":%" G_GUINT64_FORMAT ",\"cand_folded\":%" G_GUINT64_FORMAT,
                           st.candidates, st.cand_folded);
    g_string_append_printf(json, ",\"analysis_bytes\":%" G_GUINT64_FORMAT ",\"search\":%s,"
                           "\"helper_restarts\":%u,\"helper_refused\":%u}",
                           st.analysis_bytes, h->dbq_pub ? "true" : "false", qr, qf);
    skim_hd_spotdb_status_clear(&st);
  } else {
    g_string_append(json, h->cfg.db_dir ? "{\"error\":\"the database could not be opened — see the log\"}" : "null");
  }
  g_string_append(json, ",\"deepcw\":");
  dcw_json(h, json);
  g_string_append(json, ",\"v4\":");
  v4_json(h, json);
  {                                            /* the memory: malloc's and the kernel's */
    SkimHdMemUse mu;
    skim_hd_mem_get(h->mem, &mu);
    mu.cache_dropped = skim_hd_cache_drop_bytes(h->cdrop);
    g_string_append(json, ",\"memory\":");
    skim_hd_memuse_json(&mu, json);
  }
  g_string_append_c(json, '}');
  g_free(clock);

  g_mutex_lock(&h->snap_lock);
  g_free(h->snap_json);
  h->snap_json = g_string_free(json, FALSE);
  g_mutex_unlock(&h->snap_lock);

  if (print) {
    fputs(con->str, stdout);
    fflush(stdout);
  }
  g_string_free(con, TRUE);
}

/* ---- history (headless/stats.h) ------------------------------------------------- */

static gint float_cmp(gconstpointer a, gconstpointer b) {
  const float x = *(const float *)a, y = *(const float *)b;
  return x < y ? -1 : x > y;
}

static void spot_log_save(Hd *h);

/* WSPR's, JTTY's and OHF's minute (Band.dm: 0 = WSPR, 1 = JTTY, 2 = OHF):
 * every decode (heard, its SNR) and every spot, from their decoder threads. */
enum { DM_WSPR = 0, DM_JTTY = 1, DM_OHF = 2 };
static GMutex digi_min_lock;
static void digi_min_add(Hd *h, const char *band, guint k, const char *call, double snr, gboolean spot) {
  for (guint i = 0; i < h->nb; i++) {
    if (strcmp(h->band[i].name, band) != 0) { continue; }
    g_mutex_lock(&digi_min_lock);
    Band *b = &h->band[i];
    if (!b->dm[k].heard) {
      b->dm[k].heard = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      b->dm[k].snr = g_array_new(FALSE, FALSE, sizeof(float));
    }
    g_hash_table_add(b->dm[k].heard, g_strdup(call));
    const float f = (float)snr;
    g_array_append_val(b->dm[k].snr, f);
    if (spot) { b->dm[k].spots++; }
    g_mutex_unlock(&digi_min_lock);
    return;
  }
}
/* … the minute closed into v (SKIM_SM_*) */
static void digi_min_take(Band *b, guint k, float *v) {
  g_mutex_lock(&digi_min_lock);
  v[SKIM_SM_SPOTS] = (float)b->dm[k].spots;
  v[SKIM_SM_STATIONS] = (float)b->dm[k].spots;   /* a spot = a call new in 10 min */
  v[SKIM_SM_ACTIVE] = b->dm[k].heard ? (float)g_hash_table_size(b->dm[k].heard) : 0;
  GArray *a = b->dm[k].snr;
  if (a && a->len) {
    g_array_sort(a, float_cmp);
    v[SKIM_SM_SNR] = g_array_index(a, float, a->len / 2);
    g_array_set_size(a, 0);
  }
  if (b->dm[k].heard) { g_hash_table_remove_all(b->dm[k].heard); }
  b->dm[k].spots = 0;
  g_mutex_unlock(&digi_min_lock);
}

/* Close the minute h->minute: what each band did in it, and the machine. */
/* The cluster: a worker's minute for its hub — each band's CW and RTTY row
 * (MIN) and what its decoders let go (MING); the hub puts them into its
 * own history (hub_min). */
static const char *const RG_KEY[] = { "pipe_drop", "pipe_blocks", "ft8_skip", "ft8_cycles",
                                      "js8_skip",  "js8_periods", "digi_drop", "v4_late" };
static const guint RG_IDX[] = { SKIM_SG_PIPE_DROP, SKIM_SG_PIPE_BLOCKS, SKIM_SG_FT8_SKIP, SKIM_SG_FT8_CYCLES,
                                SKIM_SG_JS8_SKIP,  SKIM_SG_JS8_PERIODS, SKIM_SG_DIGI_DROP,  SKIM_SG_V4_LATE };

static void min_num(GString *o, float v) {
  if (isnan(v)) {
    g_string_append(o, " nan");
  } else {
    char n[G_ASCII_DTOSTR_BUF_SIZE];
    g_string_append_c(o, ' ');
    g_string_append(o, g_ascii_formatd(n, sizeof n, "%.6g", v));
  }
}

static void worker_minute_up(Hd *h, const SkimStatsMinute *m) {
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < h->nb && i < SKIM_STATS_BANDS; i++) {
    for (guint k = 0; k < M_N; k++) {
      if (!h->band[i].dec[k].p) { continue; }
      g_string_append_printf(o, "MIN %" G_GINT64_FORMAT " %s %s", h->minute, h->band[i].name, k == M_CW ? "CW" : "RTTY");
      for (guint j = 0; j < SKIM_SM_N; j++) { min_num(o, m->band[i][k][j]); }
      g_string_append_c(o, '\n');
    }
  }
  g_string_append_printf(o, "MING %" G_GINT64_FORMAT, h->minute);
  for (guint x = 0; x < G_N_ELEMENTS(RG_IDX); x++) {
    g_string_append_printf(o, " %s", RG_KEY[x]);
    min_num(o, m->glob[RG_IDX[x]]);
  }
  /* … and its machine, for the hub's history of it (whist.h) */
  const float wh[SKIM_WH_MACHINE_N] = { [SKIM_WH_CPU] = m->glob[SKIM_SG_CPU], [SKIM_WH_CPU_HELPERS] = m->glob[SKIM_SG_CPU_HELPERS],
                                [SKIM_WH_CPU_TEMP] = m->glob[SKIM_SG_CPU_TEMP], [SKIM_WH_LOST] = m->glob[SKIM_SG_LOST],
                                [SKIM_WH_CPUS] = (float)g_get_num_processors(),
                                [SKIM_WH_MEM_ANON] = m->glob[SKIM_SG_MEM_ANON], [SKIM_WH_MEM_SWAP] = m->glob[SKIM_SG_MEM_SWAP],
                                [SKIM_WH_MEM_HELPERS] = m->glob[SKIM_SG_MEM_HELPERS] };
  for (guint j = 0; j < SKIM_WH_MACHINE_N; j++) {          /* its losses went above, once */
    g_string_append_printf(o, " %s", SKIM_WH_KEY[j]);
    min_num(o, wh[j]);
  }
  g_string_append_c(o, '\n');
  skim_iq_source_hub_send(h->src, o->str);
  g_string_free(o, TRUE);
}

static float min_val(const char *t) {
  if (!t || g_ascii_strcasecmp(t, "nan") == 0) { return NAN; }
  char *end = NULL;
  const double v = g_ascii_strtod(t, &end);
  return end && end != t && !*end && isfinite(v) ? (float)v : NAN;
}

/* A worker's MIN / MING line (the link's thread): kept for the minute's end. */
static void hub_min(Hd *h, const char *worker, const char *line) {
  char **f = g_strsplit(line, " ", -1);
  const guint nf = g_strv_length(f);
  const gint64 minute = nf > 1 ? g_ascii_strtoll(f[1], NULL, 10) : 0;
  if (minute > 0 && strcmp(f[0], "MIN") == 0 && nf == 4 + SKIM_SM_N) {
    const guint k = strcmp(f[3], "CW") == 0 ? M_CW : strcmp(f[3], "RTTY") == 0 ? M_RTTY : M_N;
    for (guint i = 0; i < h->nb && k < M_N; i++) {
      Band *rb = &h->band[i];
      if (!rb->worker || strcmp(rb->name, f[2]) != 0) { continue; }
      /* the band's worker: by name, or an offered band its helper holds */
      if (strcmp(rb->worker, SKIM_HD_HUB_AUTO) != 0 && strcmp(rb->worker, worker) != 0) { continue; }
      g_mutex_lock(&h->rlock);
      for (guint j = 0; j < SKIM_SM_N; j++) { rb->rrow[k][j] = min_val(f[4 + j]); }
      rb->rrow_min[k] = minute;
      g_mutex_unlock(&h->rlock);
    }
  } else if (minute > 0 && strcmp(f[0], "MING") == 0) {
    g_mutex_lock(&h->rlock);
    if (minute != h->rg_min) {
      h->rg_min = minute;
      h->rg_n = 0;
      for (guint x = 0; x < SKIM_SG_N; x++) { h->rg[x] = NAN; }
    }
    h->rg_n++;
    float wh[SKIM_WH_N];
    for (guint j = 0; j < SKIM_WH_N; j++) { wh[j] = NAN; }
    for (guint p = 2; p + 1 < nf; p += 2) {
      for (guint j = 0; j < SKIM_WH_N; j++) {
        if (strcmp(f[p], SKIM_WH_KEY[j]) == 0) { wh[j] = min_val(f[p + 1]); }
      }
      for (guint x = 0; x < G_N_ELEMENTS(RG_IDX); x++) {
        if (strcmp(f[p], RG_KEY[x]) != 0) { continue; }
        const float v = min_val(f[p + 1]);
        float *r = &h->rg[RG_IDX[x]];
        if (isnan(v)) { break; }
        const gboolean worst = RG_IDX[x] == SKIM_SG_DIGI_DROP || RG_IDX[x] == SKIM_SG_V4_LATE;
        *r = isnan(*r) ? v : worst ? MAX(*r, v) : *r + v;
      }
    }
    g_mutex_unlock(&h->rlock);
    /* its losses under their own names (the RG keys above), and their means */
    wh[SKIM_WH_LOST_MEAN] = wh[SKIM_WH_LOST];
    wh[SKIM_WH_DIGI_DROP_MEAN] = wh[SKIM_WH_DIGI_DROP];
    wh[SKIM_WH_V4_LATE_MEAN] = wh[SKIM_WH_V4_LATE];
    skim_hd_whist_put(h->whist, worker, minute, wh);   /* its machine and losses (an older worker: NAN) */
  }
  g_strfreev(f);
}

static void stats_minute(Hd *h) {
  SkimStatsMinute m;
  memset(&m, 0, sizeof(m));
  guint rtty_spots = 0;                        /* the minute's, every band here */
  guint band_spots[SKIM_HD_MAX_BANDS] = { 0 };  /* … each band's, CW + RTTY      */
  for (guint b = 0; b < SKIM_STATS_BANDS; b++) {
    for (guint k = 0; k < SKIM_STATS_MODES; k++) {
      for (guint j = 0; j < SKIM_SM_N; j++) { m.band[b][k][j] = NAN; }
    }
  }
  for (guint i = 0; i < h->nb && i < SKIM_STATS_BANDS; i++) {
    Band *rb = &h->band[i];
    for (guint k = 0; rb->worker && k < M_N; k++) {   /* decoded by a worker */
      if (k == M_CW ? !h->cfg.band[i].cw : !h->cfg.band[i].rtty) { continue; }
      const gint sp = g_atomic_int_get(&rb->remote_spots[k]);
      const int act = h->hub ? skim_hd_hub_band_active(h->hub, i, k) : -1;
      float *v = m.band[i][k];
      v[SKIM_SM_SPOTS] = (float)(sp - rb->remote_prev[k]);
      rb->remote_prev[k] = sp;
      if (act >= 0) { v[SKIM_SM_ACTIVE] = (float)act; }
      /* the worker's own row of this minute (the cluster): its spots,
       * stations, SNR, guards — as if decoded here */
      g_mutex_lock(&h->rlock);
      if (rb->rrow_min[k] == h->minute) { memcpy(v, rb->rrow[k], sizeof rb->rrow[k]); }
      g_mutex_unlock(&h->rlock);
    }
    for (guint k = 0; k < M_N; k++) {
      Dec *b = &h->band[i].dec[k];
      if (!b->p) { continue; }                 /* stays NaN: not decoded      */
      BandStat bs;
      band_stat(b, &bs);
      guint64 folded = 0;
      skim_pipeline_rbn_fold(b->p, NULL, &folded);
      float *v = m.band[i][k];
      v[SKIM_SM_SPOTS] = (float)(bs.spots - b->spots_prev);
      if (k == M_RTTY) { rtty_spots += (guint)v[SKIM_SM_SPOTS]; }
      band_spots[i] += (guint)v[SKIM_SM_SPOTS];
      v[SKIM_SM_FOLDED] = (float)(folded - b->folded_prev);
      v[SKIM_SM_ACTIVE] = (float)bs.active;
      b->spots_prev = bs.spots;
      b->folded_prev = folded;
      g_mutex_lock(&b->lock);
      v[SKIM_SM_STATIONS] = (float)b->appeared;
      b->appeared = 0;
      if (b->snr->len) {
        g_array_sort(b->snr, float_cmp);
        v[SKIM_SM_SNR] = g_array_index(b->snr, float, b->snr->len / 2);
        g_array_set_size(b->snr, 0);
      }
      g_mutex_unlock(&b->lock);
      /* paused at the minute's end (adaptive RTTY changes only on a
       * minute's edge, the thermal guard any second): not decoded — a gap
       * in the history, not a quiet minute */
      if (g_atomic_int_get(&b->paused)) {
        for (guint j = 0; j < SKIM_SM_N; j++) { v[j] = NAN; }
      }
      /* … and how much of it the thermal guard had the band off (red in the
       * Statistics; NaN while the guard is off) */
      if (h->guard_s) { v[SKIM_SM_THERMAL] = (float)rb->shed_s / (float)h->guard_s; }
      /* … and the CW v4 guard (the CPU behind; Dan, 2026-12-02: its pauses
       * were nowhere in the Statistics) */
      if (h->load_s && k == M_CW) { v[SKIM_SM_LOAD] = (float)rb->load_shed_s / (float)h->load_s; }
    }
    /* FT8 + FT4 ([ft8]): the spots, the senders that appeared, as "active"
     * the senders heard, the median SNR of the decodes; a band the thermal
     * guard had off at the minute's end decodes none — a gap */
    SkimHdFt8Minute fm;
    if (h->ft8 && skim_hd_ft8_minute(h->ft8, i, &fm) && !g_atomic_int_get(&rb->ft8_paused)) {
      float *v = m.band[i][SKIM_STATS_FT8];
      v[SKIM_SM_SPOTS] = (float)fm.spots;
      v[SKIM_SM_STATIONS] = (float)fm.appeared;
      v[SKIM_SM_ACTIVE] = (float)fm.heard;
      v[SKIM_SM_SNR] = fm.snr;
      if (h->guard_s) { v[SKIM_SM_THERMAL] = (float)rb->shed_s / (float)h->guard_s; }
    }
    /* JS8 ([js8], every submode): the same as FT8's — its spots (the
     * page's: confirmed or not), the senders that appeared, the senders
     * heard, the median SNR */
    SkimHdJs8Minute jm;
    if (h->js8 && skim_hd_js8_minute(h->js8, i, &jm) && !g_atomic_int_get(&rb->ft8_paused)) {
      float *v = m.band[i][SKIM_STATS_JS8];
      v[SKIM_SM_SPOTS] = (float)jm.spots;
      v[SKIM_SM_STATIONS] = (float)jm.appeared;
      v[SKIM_SM_ACTIVE] = (float)jm.heard;
      v[SKIM_SM_SNR] = jm.snr;
      if (h->guard_s) { v[SKIM_SM_THERMAL] = (float)rb->shed_s / (float)h->guard_s; }
    }
    /* WSPR and JTTY (2026-12-09, Dan): the spots, the calls decoded, the
     * median SNR — while the band has their dial */
    if (h->wspr && skim_hd_wspr_band_used(h->wspr, i) && !g_atomic_int_get(&rb->ft8_paused)) {
      float *v = m.band[i][SKIM_STATS_WSPR];
      digi_min_take(rb, DM_WSPR, v);
      if (h->guard_s) { v[SKIM_SM_THERMAL] = (float)rb->shed_s / (float)h->guard_s; }
    }
    if (h->jtty && skim_hd_jtty_band_used(h->jtty, i) && !g_atomic_int_get(&rb->ft8_paused)) {
      float *v = m.band[i][SKIM_STATS_JTTY];
      digi_min_take(rb, DM_JTTY, v);
      if (h->guard_s) { v[SKIM_SM_THERMAL] = (float)rb->shed_s / (float)h->guard_s; }
    }
    if (h->ohf && skim_hd_ohf_band_used(h->ohf, i) && !g_atomic_int_get(&rb->ft8_paused)) {   /* OHF (v14) */
      float *v = m.band[i][SKIM_STATS_OHF];
      digi_min_take(rb, DM_OHF, v);
      if (h->guard_s) { v[SKIM_SM_THERMAL] = (float)rb->shed_s / (float)h->guard_s; }
    }
    rb->shed_s = 0;
    rb->load_shed_s = 0;
  }
  h->guard_s = 0;
  h->load_s = 0;
  if (h->gov && skim_hd_governor_minute(h->gov, h->minute, rtty_spots, band_spots)) { pause_apply(h); }
  if (h->gov_fpga && skim_hd_governor_minute(h->gov_fpga, h->minute, 0, band_spots)) { pause_apply(h); }
  {                                            /* CW v4: the minute's late share */
    SkimCwV4Stats vs;
    skim_decode_cw_v4_stats(&vs, TRUE);
    const guint64 dt = vs.ticks - h->v4_ticks_prev, ds = vs.skipped - h->v4_skipped_prev;
    h->v4_ticks_prev = vs.ticks;
    h->v4_skipped_prev = vs.skipped;
    m.glob[SKIM_SG_V4_LATE] = dt ? (float)(100.0 * (double)ds / (double)dt) : NAN;
    if (h->gov && skim_hd_governor_load(h->gov, h->minute, dt ? (double)ds / dt : NAN)) {
      pause_apply(h);
    }
  }
  const SkimIqSourceStatus *src = &h->src_st;
  /* received: every stream's (SKRS keeps them), else band 0's */
  const guint64 frames = src->frames ? src->frames - src->lost_frames : h->nb ? h->band[0].frames : 0;
  const guint64 df = frames >= h->min_frames_prev ? frames - h->min_frames_prev : frames;   /* a new stream: from 0 */
  const guint64 dl = src->lost_frames >= h->min_lost_prev ? src->lost_frames - h->min_lost_prev : src->lost_frames;
  /* CPU: the minute's mean — the whole process, and the CW and RTTY
   * pipelines' engine threads in it (the rest is IQ in, feed, web) */
  const gint64 now_us = g_get_monotonic_time();
  const guint64 cpu = cpu_ticks();
  guint64 mode_ns[M_N] = { 0 };
  gboolean has[M_N] = { FALSE };
  for (guint i = 0; i < h->nb; i++) {
    for (guint k = 0; k < M_N; k++) {
      if (!h->band[i].dec[k].p) { continue; }
      has[k] = TRUE;
      mode_ns[k] += skim_pipeline_cpu_ns(h->band[i].dec[k].p);
    }
  }
  const double wall = h->min_cpu_us ? (now_us - h->min_cpu_us) / 1e6 : 0;
  m.glob[SKIM_SG_CPU] = wall > 0 ? (float)(100.0 * (double)(cpu - h->min_cpu_prev) /
                                           (double)sysconf(_SC_CLK_TCK) / wall)
                                 : (float)h->cpu_pct;
  m.glob[SKIM_SG_CPU_CW] = m.glob[SKIM_SG_CPU_RTTY] = NAN;
  for (guint k = 0; k < M_N && wall > 0; k++) {
    if (has[k] && mode_ns[k] >= h->min_mode_prev[k]) {
      m.glob[k == M_CW ? SKIM_SG_CPU_CW : SKIM_SG_CPU_RTTY] =
          (float)(100.0 * (double)(mode_ns[k] - h->min_mode_prev[k]) / 1e9 / wall);
    }
  }
  /* the helper programs (ionospotter-ft8d, ionospotter-js8d, ionospotter-wsprd,
   * ionospotter-jttyd): their CPU is not in this process's; NaN until one
   * ran. The ones that still run (JTTY's, a kept-running JS8 decoder) reach
   * the children's times only once they end: their CPU so far is read from
   * /proc (helper_ticks) */
  const guint64 child = helper_ticks(h->js8);
  m.glob[SKIM_SG_CPU_HELPERS] = wall > 0 && h->min_cpu_us && (h->ft8 || h->js8 || h->wspr || h->jtty) &&
                                        child >= h->min_child_prev
                                    ? (float)(100.0 * (double)(child - h->min_child_prev) /
                                              (double)sysconf(_SC_CLK_TCK) / wall)
                                    : NAN;
  h->min_child_prev = child;
  h->min_cpu_prev = cpu;
  memcpy(h->min_mode_prev, mode_ns, sizeof(mode_ns));
  h->min_cpu_us = now_us;
  m.glob[SKIM_SG_LOST] = df + dl && src->lost_frames >= h->min_lost_prev
                             ? (float)(100.0 * (double)dl / (double)(df + dl)) : 0;
  m.glob[SKIM_SG_CLIENTS] = h->feed ? (float)skim_rbn_feed_clients(h->feed) : 0;
  m.glob[SKIM_SG_STREAMING] = src->streaming ? 1 : 0;
  m.glob[SKIM_SG_CPU_TEMP] = h->temp_peak;            /* NAN: no sensor        */
  {                                            /* the Red Pitaya's (NaN: no agent) */
    SkimHdRpReadings rd = { NAN, NAN, { NAN, NAN } };
    if (h->rp) { skim_hd_rp_readings(h->rp, &rd); }
    m.glob[SKIM_SG_RP_TEMP] = (float)rd.fpga_c;
    m.glob[SKIM_SG_RP_LOAD] = (float)rd.load1;
    m.glob[SKIM_SG_RP_MBPS_A] = (float)rd.mbps[0];
    m.glob[SKIM_SG_RP_MBPS_B] = (float)rd.mbps[1];
    SkimHdRpMinute rm = { NAN, { NAN, NAN }, { NAN, NAN }, NAN, NAN };
    if (h->rp) { skim_hd_rp_take_minute(h->rp, &rm); }
    /* its restarts: the uptime's fall (once the status is read again) — the
     * same restart already counted from the silence within 30 min is not
     * counted twice */
    const gint64 nows = g_get_real_time() / G_USEC_PER_SEC;
    double boots = h->boots_min;
    if (!isnan(rm.boots) && rm.boots > 0) {
      if (h->boot_silent_at && nows - h->boot_silent_at < 1800) {
        rm.boots -= 1;
        h->boot_silent_at = 0;
      }
      boots += rm.boots;
    }
    m.glob[SKIM_SG_RP_BOOT] = h->cfg.source == SKIM_HD_SOURCE_HPSDR_P1 ? (float)boots : NAN;
    h->boots_min = 0;
    m.glob[SKIM_SG_RP_OVF] = (float)rm.overflows;
    m.glob[SKIM_SG_RP_PKTS] = (float)rm.packets;
    m.glob[SKIM_SG_RP_PEAK1] = (float)rm.peak_db[0];
    m.glob[SKIM_SG_RP_PEAK2] = (float)rm.peak_db[1];
    m.glob[SKIM_SG_RP_CLIP1] = (float)rm.clips[0];
    m.glob[SKIM_SG_RP_CLIP2] = (float)rm.clips[1];
  }
  h->temp_peak = NAN;
  {                                            /* what the decoders let go (NaN: none runs) */
    guint64 fr = 0, dr = 0, pipe = 0, pipe_off = 0;
    gboolean digi = FALSE, pipes = FALSE;
    for (guint i = 0; i < h->nb; i++) {
      Band *b = &h->band[i];
      for (guint k = 0; k < M_N; k++) {
        if (b->dec[k].p) {
          pipes = TRUE;
          pipe += skim_pipeline_dropped_blocks(b->dec[k].p);
          pipe_off += skim_pipeline_offered_blocks(b->dec[k].p);
        }
      }
      if (!b->digi_q) { continue; }
      digi = TRUE;
      const guint d = (guint)g_atomic_int_get(&b->digi_dropped);
      const guint64 f = b->frames;
      dr += d - b->digi_drop_prev;               /* unsigned: a wrap is fine */
      fr += f >= b->digi_frames_prev ? f - b->digi_frames_prev : 0;
      b->digi_drop_prev = d;
      b->digi_frames_prev = f;
    }
    m.glob[SKIM_SG_DIGI_DROP] = digi && fr ? (float)(100.0 * (double)dr / (double)fr) : digi ? 0 : NAN;
    m.glob[SKIM_SG_PIPE_DROP] = pipes && pipe >= h->min_pipe_drop_prev ? (float)(pipe - h->min_pipe_drop_prev) : NAN;
    h->min_pipe_drop_prev = pipe;
    const guint64 f8 = skim_hd_ft8_skipped(h->ft8), j8 = skim_hd_js8_skipped(h->js8);
    m.glob[SKIM_SG_FT8_SKIP] = h->ft8 && f8 >= h->min_ft8_skip_prev ? (float)(f8 - h->min_ft8_skip_prev) : NAN;
    m.glob[SKIM_SG_JS8_SKIP] = h->js8 && j8 >= h->min_js8_skip_prev ? (float)(j8 - h->min_js8_skip_prev) : NAN;
    h->min_ft8_skip_prev = f8;
    h->min_js8_skip_prev = j8;
    /* what those counts are a part of: the blocks, cycles and periods that came */
    const guint64 f8o = skim_hd_ft8_offered(h->ft8), j8o = skim_hd_js8_offered(h->js8);
    m.glob[SKIM_SG_PIPE_BLOCKS] = pipes && pipe_off >= h->min_pipe_off_prev ? (float)(pipe_off - h->min_pipe_off_prev) : NAN;
    m.glob[SKIM_SG_FT8_CYCLES] = h->ft8 && f8o >= h->min_ft8_off_prev ? (float)(f8o - h->min_ft8_off_prev) : NAN;
    m.glob[SKIM_SG_JS8_PERIODS] = h->js8 && j8o >= h->min_js8_off_prev ? (float)(j8o - h->min_js8_off_prev) : NAN;
    h->min_pipe_off_prev = pipe_off;
    h->min_ft8_off_prev = f8o;
    h->min_js8_off_prev = j8o;
  }
  {                                            /* the cluster: the workers' losses too */
    static const guint ADD[] = { SKIM_SG_PIPE_DROP, SKIM_SG_PIPE_BLOCKS, SKIM_SG_FT8_SKIP, SKIM_SG_FT8_CYCLES,
                                 SKIM_SG_JS8_SKIP, SKIM_SG_JS8_PERIODS };
    static const guint WORST[] = { SKIM_SG_DIGI_DROP, SKIM_SG_V4_LATE };
    g_mutex_lock(&h->rlock);
    if (h->rg_n && h->rg_min == h->minute) {
      for (guint x = 0; x < G_N_ELEMENTS(ADD); x++) {
        const float r = h->rg[ADD[x]];
        if (!isnan(r)) { m.glob[ADD[x]] = isnan(m.glob[ADD[x]]) ? r : m.glob[ADD[x]] + r; }
      }
      for (guint x = 0; x < G_N_ELEMENTS(WORST); x++) {
        const float r = h->rg[WORST[x]];
        if (!isnan(r) && (isnan(m.glob[WORST[x]]) || r > m.glob[WORST[x]])) { m.glob[WORST[x]] = r; }
      }
    }
    g_mutex_unlock(&h->rlock);
  }
  {                                            /* the memory (memuse.h), MiB: the last reading */
    SkimHdMemUse mu;
    skim_hd_mem_get(h->mem, &mu);
    const gboolean fresh = mu.t && g_get_real_time() / G_USEC_PER_SEC - mu.t <= 150;
    const float MI = 1024.0f * 1024.0f;
#define MEM_MIB(v) (fresh && (v) >= 0 ? (float)(v) / MI : NAN)
    m.glob[SKIM_SG_MEM_ANON] = MEM_MIB(mu.rss_anon);
    m.glob[SKIM_SG_MEM_SWAP] = MEM_MIB(mu.swap);
    m.glob[SKIM_SG_MEM_USED] = mu.have_malloc ? MEM_MIB((gint64)mu.in_use) : NAN;
    m.glob[SKIM_SG_MEM_FREE] = mu.have_malloc ? MEM_MIB((gint64)mu.free) : NAN;
    m.glob[SKIM_SG_MEM_HUGE] = MEM_MIB(mu.anon_huge);
    m.glob[SKIM_SG_MEM_HELPERS] = MEM_MIB(mu.helpers);
    m.glob[SKIM_SG_MEM_CGROUP] = MEM_MIB(mu.cgroup);
    m.glob[SKIM_SG_MEM_LIMIT] = MEM_MIB(mu.limit);
#undef MEM_MIB
  }
  /* a worker's minute for its hub — its memory in it, so after the block above */
  if (h->cfg.source == SKIM_HD_SOURCE_HUB && h->src) { worker_minute_up(h, &m); }
  m.glob[SKIM_SG_RADIO] = 0;
  for (guint i = 0; src->streaming && h->cfg.hosts[i]; i++) {
    if (strcmp(h->cfg.hosts[i], src->host) == 0) { m.glob[SKIM_SG_RADIO] = (float)(i + 1); }
  }
  h->min_frames_prev = frames;
  h->min_lost_prev = src->lost_frames;
  /* the first minute after a start is partial and its deltas start from
   * zero — not a record */
  if (h->minutes++) { skim_stats_put(h->stats, h->minute, &m); }
  spot_log_save(h);                            /* a crash loses a minute at most */
  if (h->minutes % 5 == 0) {
    GError *err = NULL;
    if (!skim_stats_save(h->stats, &err)) {
      g_warning("stats: %s", err->message);
      g_clear_error(&err);
    }
  }
}

static void worker_report(Hd *h);
static void cluster_files_tick(Hd *h);
static void restart_soon(Hd *h, const char *why);
static void sett_refresh(Hd *h);

/* 1 Hz: link supervision, rates, status. */
static void rp_tick(Hd *h);

static gboolean worker_up(const Hd *h);

/* A worker: each minute's row of a phased band's history up to its hub
 * (PHS — docs/HUB.md "A phased band on a worker"), once written. */
static void phase_up_hist(Hd *h, guint i, const SkimPipelinePhase *ph) {
  Band *b = &h->band[i];
  const gint64 m = g_get_real_time() / G_USEC_PER_SEC / 60 - 1;
  if (!b->phist || m <= b->phs_min) { return; }
  b->phs_min = m;
  gsize len = 0;
  const void *row = skim_phase_hist_row(b->phist, m, &len);
  if (!row) { return; }
  char *b64 = g_base64_encode(row, len);
  char f[2][G_ASCII_DTOSTR_BUF_SIZE];
  char *l = g_strdup_printf("PHS %s %u %s %s %s\n", b->name, skim_phase_hist_nchan(b->phist),
                            g_ascii_formatd(f[0], sizeof f[0], "%.3f", ph->first_hz),
                            g_ascii_formatd(f[1], sizeof f[1], "%.6f", ph->spacing_hz), b64);
  skim_iq_source_hub_send(h->src, l);
  g_free(l);
  g_free(b64);
}

/* Once a second: each phased band's snapshot into its history (opened at
 * the first snapshot, when the channels are known). */
static void phase_hist_tick(Hd *h) {
  static gint8 rows[2 * 16384];
  for (guint i = 0; i < h->nb; i++) {
    if (!h->cfg.band[i].phased)
      continue;
    Band *b = &h->band[i];
    SkimPipeline *p = b->dec[M_CW].p ? b->dec[M_CW].p : b->dec[M_RTTY].p;
    SkimPipelinePhase ph;
    if (!p || !skim_pipeline_phase_snapshot(p, &ph, rows, rows + 16384, NULL, 16384) || !ph.updates)
      continue;
    if (!b->phist) {
      char *dir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
      b->phist = skim_phase_hist_open(dir, b->name, ph.nchan, ph.first_hz, ph.spacing_hz);
      g_free(dir);
      if (!b->phist)
        continue;
    }
    skim_phase_hist_add(b->phist, g_get_real_time() / G_USEC_PER_SEC, &ph, rows, rows + 16384,
                        b->wd_ant >= 0);
    if (worker_up(h)) { phase_up_hist(h, i, &ph); }
  }
}

/* The watchdog (docs/PHASING.md, "The watchdog"): a band whose phasing is
 * measured under its better antenna — WATCH_S seconds that each measured
 * WATCH_MIN_N stations or more, their mean under WATCH_BAD_DB — runs on
 * that antenna alone for WATCH_HOLD_S, then phased again and measured
 * afresh. Status and the log say so. Only the adaptive modes the config
 * asks for: not a mode a manager tries in the waterfall, not Fixed, A or B
 * (the operator's own choice), not while B is missing. A window that does
 * not fill in WATCH_STALE_S starts again (a band with few stations has no
 * verdict, and loses nothing much either way). */
#define WATCH_S        600
#define WATCH_MIN_N    3
#define WATCH_BAD_DB   (-0.5)
#define WATCH_HOLD_S   1800
#define WATCH_STALE_S  3600
static void phase_watch_tick(Hd *h) {
  const gint64 now = g_get_monotonic_time();
  for (guint i = 0; i < h->nb; i++) {
    if (!h->cfg.band[i].phased) { continue; }
    Band *b = &h->band[i];
    if (b->wd_ant >= 0) {                       /* held: back when its time is up */
      if (now < b->wd_until_us) { continue; }
      const SkimPhaseMode m = (SkimPhaseMode)b->ph_mode;
      for (guint k = 0; k < M_N; k++) {
        if (b->dec[k].p) { skim_pipeline_phase_set(b->dec[k].p, m, b->ph_gain, b->ph_phase); }
      }
      g_message("phase: %s phased again (%s) — the watchdog's %d min on %s alone are over",
                b->name, skim_phase_mode_name(m), WATCH_HOLD_S / 60,
                b->wd_ant == SKIM_PHASE_B ? "antenna B" : "antenna A");
      phase_watch_clear(b);
      continue;
    }
    SkimPipeline *p = b->dec[M_CW].p ? b->dec[M_CW].p : b->dec[M_RTTY].p;
    SkimPipelinePhase ph;
    if (b->ph_live || !SKIM_PHASE_ADAPTIVE((SkimPhaseMode)b->ph_mode) || !p ||
        !skim_pipeline_phase_snapshot(p, &ph, NULL, NULL, NULL, 0) || ph.b_missing) {
      b->wd_n = 0;
      b->wd_sum = b->wd_ab = 0;
      b->wd_from_us = 0;
      continue;
    }
    if (b->wd_n && now - b->wd_from_us > (gint64)WATCH_STALE_S * G_USEC_PER_SEC) {
      b->wd_n = 0;
      b->wd_sum = b->wd_ab = 0;
    }
    if (ph.sum.meas_n < WATCH_MIN_N || isnan(ph.sum.meas_db)) { continue; }
    if (!b->wd_n) { b->wd_from_us = now; }
    b->wd_sum += ph.sum.meas_db;
    b->wd_ab += isnan(ph.sum.meas_ab_db) ? 0.0 : ph.sum.meas_ab_db;
    if (++b->wd_n < WATCH_S) { continue; }
    const double gain = b->wd_sum / b->wd_n, ab = b->wd_ab / b->wd_n;
    b->wd_n = 0;
    b->wd_sum = b->wd_ab = 0;
    if (gain > WATCH_BAD_DB) { continue; }
    b->wd_ant = ab > 0 ? SKIM_PHASE_B : SKIM_PHASE_A;
    b->wd_gain_db = gain;
    b->wd_until_us = now + (gint64)WATCH_HOLD_S * G_USEC_PER_SEC;
    b->wd_until_unix = g_get_real_time() / G_USEC_PER_SEC + WATCH_HOLD_S;
    for (guint k = 0; k < M_N; k++) {
      if (b->dec[k].p) {
        skim_pipeline_phase_set(b->dec[k].p, (SkimPhaseMode)b->wd_ant, b->ph_gain, b->ph_phase);
      }
    }
    g_message("phase: %s measured %+.1f dB against its better antenna over %d min of stations (%s) — "
              "on %s alone for %d min (B over A %+.1f dB), then phased again",
              b->name, gain, WATCH_S / 60, skim_phase_mode_name((SkimPhaseMode)b->ph_mode),
              b->wd_ant == SKIM_PHASE_B ? "antenna B" : "antenna A", WATCH_HOLD_S / 60, ab);
  }
}

/* A phasing mode the waterfall set (not saved) holds while the band is
 * watched there; PHASE_REVERT_S after its last viewer left, the band goes
 * back to the config's (Dan, 2026-12-04: "po opuštění waterfall se hodnota
 * zase vrátí na přednastavenou"). The grace keeps it across a reload or a
 * look at another band. */
#define PHASE_REVERT_S 15
#define HUB_WATCH_S 3       /* a worker: the hub's PHW keeps a band watched so long */
static void phase_revert_tick(Hd *h) {
  const gint64 now = g_get_monotonic_time();
  for (guint i = 0; i < h->nb; i++) {
    Band *b = &h->band[i];
    if (!b->ph_live) { continue; }
    /* a worker's band: watched in its hub's waterfall (docs/HUB.md) */
    if (skim_hd_waterfall_watched(h->wf, i) || now - b->hub_watch_us < HUB_WATCH_S * G_USEC_PER_SEC) {
      b->ph_idle_us = 0;
      continue;
    }
    if (!b->ph_idle_us) { b->ph_idle_us = now; }
    if (now - b->ph_idle_us < PHASE_REVERT_S * G_USEC_PER_SEC) { continue; }
    const SkimPhaseMode m = (SkimPhaseMode)b->ph_conf_mode;
    for (guint k = 0; k < M_N; k++) {
      if (b->dec[k].p) {
        skim_pipeline_phase_set(b->dec[k].p, m, b->ph_conf_gain, b->ph_conf_phase);
        skim_pipeline_phase_manual(b->dec[k].p, -1, FALSE, 0, 0);   /* hand-set channels go */
      }
    }
    g_message("phase: %s back to %s (nobody watches it in the waterfall; was %s%s)", b->name,
              skim_phase_mode_name(m), skim_phase_mode_name((SkimPhaseMode)b->ph_mode),
              b->ph_nman ? ", with hand-set channels" : "");
    b->ph_nman = 0;
    b->ph_mode = (gint)m;
    b->ph_gain = b->ph_conf_gain;
    b->ph_phase = b->ph_conf_phase;
    b->ph_live = FALSE;
    b->ph_idle_us = 0;
    phase_watch_clear(b);
  }
}

/* ---- [datalog] phase: a phased band's combiner, kept (datalog.h) ----------------- */
/* phase-<band>.jsonl: a "state" line every DL_PHASE_S seconds — the band's
 * sums as status.json has them, every noise group, every channel that holds
 * something — and a line at once for each change of the mode, the
 * watchdog, B's presence, a group's reference antenna or null, a channel's
 * guard, the hand-set channels. In a state's groups and channels a member
 * left out is false, or a number not known. */
#define DL_PHASE_S   10
#define DL_PHASE_MAX 512

static void dl_num(GString *o, const char *key, double v, const char *fmt) {
  if (!isfinite(v)) { return; }
  char n[G_ASCII_DTOSTR_BUF_SIZE];
  g_string_append_printf(o, ",\"%s\":%s", key, g_ascii_formatd(n, sizeof n, fmt, v));
}

static void dl_khz(GString *o, const char *key, double hz) {
  char n[G_ASCII_DTOSTR_BUF_SIZE];
  g_string_append_printf(o, "\"%s\":%s", key, g_ascii_formatd(n, sizeof n, "%.3f", hz / 1000.0));
}

static double dl_db(double num, double den) {
  return num > 0 && den > 0 ? 10.0 * log10(num / den) : NAN;
}

/* a guarded channel's antenna: the one its weight leaves */
static const char *dl_ant(const SkimCombinerChanInfo *c) {
  const gboolean a = c->ca[0] != 0.0f || c->ca[1] != 0.0f, b = c->cb[0] != 0.0f || c->cb[1] != 0.0f;
  return a && b ? "ab" : b ? "b" : "a";
}

static void dl_group(GString *o, const SkimPipelinePhaseGroup *g) {
  dl_khz(o, "lo", g->lo_hz);
  g_string_append_c(o, ',');
  dl_khz(o, "hi", g->hi_hz);
  g_string_append_printf(o, ",\"ref\":\"%s\"", g->g.ref_b ? "b" : "a");
  if (g->g.corr) { g_string_append(o, ",\"corr\":true"); }
  dl_num(o, "coh", g->g.coherence, "%.3f");
  dl_num(o, "ba_db", g->g.ba_db, "%.1f");
  dl_num(o, "noise_ab_db", g->g.noise_ab_db, "%.1f");
}

/* A worker with its link's source: what it would keep in [db] goes to its
 * hub (the cluster, docs/HUB.md) */
static gboolean worker_up(const Hd *h) { return h->cfg.source == SKIM_HD_SOURCE_HUB && h->src; }

/* dlship.h's link: a line up while the source is there */
static gboolean dlship_send(const char *line, gpointer user) {
  Hd *h = user;
  SkimIqSource *src = g_atomic_pointer_get(&h->src);
  return src && skim_iq_source_hub_send(src, line);
}

/* [db] analysis's event — a worker's up its link (EVT), into the hub's. */
static void db_ev(Hd *h, const char *band, const char *kind, const char *json) {
  if (h->spotdb) {
    skim_hd_spotdb_event(h->spotdb, band, kind, json);
  } else if (worker_up(h)) {
    char *l = g_strdup_printf("EVT %s %s %s\n", band && *band ? band : "-", kind, json);
    for (char *c = l; c[1]; c++) {               /* one line */
      if (*c == '\n' || *c == '\r') { *c = ' '; }
    }
    skim_iq_source_hub_send(h->src, l);
    g_free(l);
  }
}

/* A phasing or digital event ([datalog] phase, [db] analysis): the state
 * line ("state") goes to the database once a minute, compressed — a
 * worker's (a phased band the hub handed it with both antennas) up its
 * link, into the hub's (EVT). */
static void phase_event(Hd *h, const char *band, const char *kind, const char *json) {
  if (h->dlog && (skim_hd_datalog_what(h->dlog) & SKIM_DL_PHASE)) {
    skim_hd_datalog_phase(h->dlog, band, kind, json);
  }
  if (!h->spotdb && !worker_up(h)) { return; }
  if (strcmp(kind, "digi") == 0) {             /* a cycle's: of a phased band only (15 s × dials) */
    gboolean phased = FALSE;
    for (guint i = 0; i < h->nb && !phased; i++) {
      phased = h->cfg.band[i].phased && strcmp(h->band[i].name, band) == 0;
    }
    if (!phased) { return; }
  }
  if (!h->spotdb) {                            /* a worker: to its hub — the state */
    /* a digital mode's cycle: the hub makes its own from the cycles' lines
     * (FT8X, JS8X) — sent, it would be there twice */
    if (strcmp(kind, "digi") == 0) { return; }
    if (strcmp(kind, "state") == 0) {          /* once a minute, all it keeps (the main loop's) */
      static GHashTable *sent;
      const gsize minute = (gsize)(g_get_real_time() / G_USEC_PER_SEC / 60);
      if (!sent) { sent = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); }
      if (GPOINTER_TO_SIZE(g_hash_table_lookup(sent, band)) == minute) { return; }
      g_hash_table_replace(sent, g_strdup(band), GSIZE_TO_POINTER(minute));
    }
    db_ev(h, band, kind, json);
  } else if (strcmp(kind, "state") == 0) {
    skim_hd_spotdb_phase_state(h->spotdb, band, json);
  } else {
    skim_hd_spotdb_event(h->spotdb, band, kind, json);
  }
}

static void dl_chan(GString *o, double hz, const SkimCombinerChanInfo *c) {
  char n[4][G_ASCII_DTOSTR_BUF_SIZE];
  dl_khz(o, "khz", hz);
  g_string_append_printf(o, ",\"ref\":\"%s\"", c->ref_b ? "b" : "a");
  if (c->steered) { g_string_append(o, ",\"steered\":true"); }
  if (c->layer2) { g_string_append(o, ",\"l2\":true"); }
  if (c->corr) { g_string_append(o, ",\"corr\":true"); }
  if (c->guard) { g_string_append(o, ",\"guard\":true"); }
  if (c->manual) { g_string_append(o, ",\"manual\":true"); }
  g_string_append_printf(o, ",\"ca\":[%s,%s],\"cb\":[%s,%s]",
                         g_ascii_formatd(n[0], sizeof n[0], "%.4g", c->ca[0]),
                         g_ascii_formatd(n[1], sizeof n[1], "%.4g", c->ca[1]),
                         g_ascii_formatd(n[2], sizeof n[2], "%.4g", c->cb[0]),
                         g_ascii_formatd(n[3], sizeof n[3], "%.4g", c->cb[1]));
  dl_num(o, "share_b", c->share_b, "%.3f");
  dl_num(o, "sig_ab_db", dl_db(c->sig_b, c->sig_a), "%.1f");
  dl_num(o, "sig_phase_deg", c->sig_phase_deg, "%.0f");
  dl_num(o, "snr_a_db", dl_db(c->sig_a, c->noise_a), "%.1f");
  dl_num(o, "snr_b_db", dl_db(c->sig_b, c->noise_b), "%.1f");
  dl_num(o, "align", c->align, "%.2f");
  dl_num(o, "gain_db", c->gain_db, "%.1f");
  dl_num(o, "gain_est_db", c->gain_est_db, "%.1f");
  dl_num(o, "drop_db", c->drop_db, "%.1f");
  if (c->meas) {
    g_string_append_printf(o, ",\"meas\":[%s,%s,%s]",
                           g_ascii_formatd(n[0], sizeof n[0], "%.1f", c->meas_snr_db[0]),
                           g_ascii_formatd(n[1], sizeof n[1], "%.1f", c->meas_snr_db[1]),
                           g_ascii_formatd(n[2], sizeof n[2], "%.1f", c->meas_snr_db[2]));
    dl_num(o, "meas_gain_db", c->meas_gain_db, "%.1f");
    dl_num(o, "meas_gain_a_db", c->meas_gain_a_db, "%.1f");
    dl_num(o, "meas_ab_db", c->meas_ab_db, "%.1f");
    dl_num(o, "meas_canc_db", c->meas_split.canc_db, "%.1f");
    dl_num(o, "meas_best_db", c->meas_split.best_db, "%.1f");
    dl_num(o, "meas_ncoh", c->meas_split.ncoh, "%.3f");
  }
}

/* [db] analysis: what changed in the decoders' running this second — a
 * decoder paused or back (and why), the receiver offline or back. */
static void db_watch_tick(Hd *h) {
  if (!h->spotdb && !worker_up(h)) { return; }
  for (guint i = 0; i < h->nb; i++) {
    Band *b = &h->band[i];
    for (guint k = 0; k < M_N; k++) {
      if (!b->dec[k].p) { continue; }
      const char *why = paused_why(h, i, k);
      if (b->db_why_init && g_strcmp0(why, b->db_why[k]) == 0) { continue; }
      if (b->db_why_init || why) {
        char *j = g_strdup_printf("\"mode\":\"%s\",\"why\":%s%s%s,\"was\":%s%s%s", k == M_CW ? "CW" : "RTTY",
                                  why ? "\"" : "", why ? why : "null", why ? "\"" : "",
                                  b->db_why[k] ? "\"" : "", b->db_why[k] ? b->db_why[k] : "null",
                                  b->db_why[k] ? "\"" : "");
        db_ev(h, b->name, "pause", j);
        g_free(j);
      }
      b->db_why[k] = why;
    }
    b->db_why_init = TRUE;
  }
  const int off = h->src_st.streaming ? 0 : 1;
  if (off != h->db_offline) {
    if (h->db_offline >= 0 || off) {
      char *j = off ? g_strdup_printf("\"on\":true,\"why\":\"%s\"", h->src_st.why ? h->src_st.why : "search")
                    : g_strdup("\"on\":false");
      db_ev(h, NULL, "offline", j);
      g_free(j);
    }
    h->db_offline = off;
  }
}

static void phase_dlog_tick(Hd *h) {
  if (!(h->dlog && (skim_hd_datalog_what(h->dlog) & SKIM_DL_PHASE)) && !h->spotdb && !worker_up(h)) { return; }
  static SkimPipelinePhaseGroup grp[DL_PHASE_MAX];
  static double hz[DL_PHASE_MAX];
  static SkimCombinerChanInfo ci[DL_PHASE_MAX];
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < h->nb; i++) {
    if (!h->cfg.band[i].phased) { continue; }
    Band *b = &h->band[i];
    SkimPipeline *p = b->dec[M_CW].p ? b->dec[M_CW].p : b->dec[M_RTTY].p;
    SkimPipelinePhase ph;
    if (!p || !skim_pipeline_phase_snapshot(p, &ph, NULL, NULL, NULL, 0) || !ph.updates) { continue; }
    const guint ng = skim_pipeline_phase_groups(p, grp, DL_PHASE_MAX);
    const guint nh = skim_pipeline_phase_held(p, hz, ci, DL_PHASE_MAX);
    if (!b->dl_guard) { b->dl_guard = g_array_new(FALSE, FALSE, sizeof(double)); }
    if (b->dl_init) {                           /* what changed since the last second */
      if ((gint)ph.mode != b->dl_mode) {
        g_string_printf(o, "\"mode\":\"%s\",\"was\":\"%s\",\"conf\":\"%s\",\"live\":%s",
                        skim_phase_mode_name(ph.mode), skim_phase_mode_name((SkimPhaseMode)b->dl_mode),
                        skim_phase_mode_name((SkimPhaseMode)b->ph_conf_mode), b->ph_live ? "true" : "false");
        phase_event(h, b->name, "mode", o->str);
      }
      if (b->wd_ant != b->dl_wd) {
        if (b->wd_ant >= 0) {
          g_string_printf(o, "\"on\":true,\"ant\":\"%s\",\"until\":%" G_GINT64_FORMAT,
                          b->wd_ant == SKIM_PHASE_B ? "b" : "a", b->wd_until_unix);
          dl_num(o, "gain_db", b->wd_gain_db, "%.2f");
        } else {
          g_string_printf(o, "\"on\":false,\"ant\":\"%s\"", b->dl_wd == SKIM_PHASE_B ? "b" : "a");
        }
        phase_event(h, b->name, "watchdog", o->str);
      }
      if (ph.b_missing != b->dl_bmiss) {
        phase_event(h, b->name, "b_missing", ph.b_missing ? "\"on\":true" : "\"on\":false");
      }
      if (b->ph_nman != b->dl_nman) {
        g_string_printf(o, "\"n\":%u,\"was\":%u", b->ph_nman, b->dl_nman);
        phase_event(h, b->name, "manual", o->str);
      }
      for (guint g = 0; g < ng && ng == b->dl_ngrp; g++) {
        const guint8 now = (grp[g].g.ref_b ? 1 : 0) | (grp[g].g.corr ? 2 : 0), was = b->dl_grp[g];
        if ((now ^ was) & 1) {
          g_string_truncate(o, 0);
          dl_group(o, &grp[g]);
          phase_event(h, b->name, "ref", o->str);
        }
        if ((now ^ was) & 2) {
          g_string_printf(o, "\"on\":%s,", now & 2 ? "true" : "false");
          dl_group(o, &grp[g]);
          phase_event(h, b->name, "corr", o->str);
        }
      }
      /* a channel's guard: on where it is now and was not, off where it was */
      for (guint k = 0; k < nh; k++) {
        if (!ci[k].guard) { continue; }
        gboolean was = FALSE;
        for (guint j = 0; j < b->dl_guard->len && !was; j++) {
          was = g_array_index(b->dl_guard, double, j) == hz[k];
        }
        if (was) { continue; }
        g_string_printf(o, "\"on\":true,\"ant\":\"%s\",", dl_ant(&ci[k]));
        dl_chan(o, hz[k], &ci[k]);
        phase_event(h, b->name, "guard", o->str);
      }
      for (guint j = 0; j < b->dl_guard->len; j++) {
        const double f = g_array_index(b->dl_guard, double, j);
        gboolean still = FALSE;
        for (guint k = 0; k < nh && !still; k++) { still = ci[k].guard && hz[k] == f; }
        if (still) { continue; }
        g_string_assign(o, "\"on\":false,");
        dl_khz(o, "khz", f);
        phase_event(h, b->name, "guard", o->str);
      }
    }
    if (!b->dl_init || h->ticks % DL_PHASE_S == 0) {
      g_string_assign(o, "\"phase\":");
      phase_json(o, b);
      g_string_append(o, ",\"groups\":[");
      for (guint g = 0; g < ng; g++) {
        g_string_append(o, g ? ",{" : "{");
        dl_group(o, &grp[g]);
        g_string_append_c(o, '}');
      }
      g_string_append(o, "],\"chans\":[");
      for (guint k = 0; k < nh; k++) {
        g_string_append(o, k ? ",{" : "{");
        dl_chan(o, hz[k], &ci[k]);
        g_string_append_c(o, '}');
      }
      g_string_append_c(o, ']');
      phase_event(h, b->name, "state", o->str);
    }
    b->dl_init = TRUE;
    b->dl_mode = (gint)ph.mode;
    b->dl_wd = b->wd_ant;
    b->dl_bmiss = ph.b_missing;
    b->dl_nman = b->ph_nman;
    if (ng) {                                   /* none while B is missing: the last stays */
      if (ng != b->dl_ngrp) {
        g_free(b->dl_grp);
        b->dl_grp = g_new0(guint8, ng);
        b->dl_ngrp = ng;
      }
      for (guint g = 0; g < ng; g++) { b->dl_grp[g] = (grp[g].g.ref_b ? 1 : 0) | (grp[g].g.corr ? 2 : 0); }
      g_array_set_size(b->dl_guard, 0);
      for (guint k = 0; k < nh; k++) {
        if (ci[k].guard) { g_array_append_val(b->dl_guard, hz[k]); }
      }
    }
  }
  g_string_free(o, TRUE);
}

static char *disco_field(const char *obj, const char *key);

/* ---- joining a hub by itself ([hub] join, 2026-12-07, Dan) ------------------------ *
 * A spotter whose Red Pitaya is busy — another IonoSpotter streams from it —
 * looks on the LAN for a hub that offers bands (@auto in its [bands]): the
 * board's owner passes their IQ on, so there is no point searching the board
 * any longer. It notes the hub in <state>/hub-join and restarts as its
 * helper: [radio] type=hub at that address, its own [bands] only as the
 * bands it would like (prefer=), the rest of its file as it is — the file
 * itself is never changed. Its spots go up the link and out on the hub's
 * feed. One layer only: a helper runs no hub server, so nobody joins it.
 * When no IQ comes for JOIN_LOST_S (the hub gone, or nothing left for it),
 * it forgets the hub and restarts on its own config — the board may be
 * free again. */
#define JOIN_FIRST_S  20             /* the radio offline that long before a look */
#define JOIN_EVERY_S  30
#define JOIN_LOST_S   120

/* SKIM_HUB_JOIN_S="first,every,lost" — the gate's shorter clock */
static gint64 join_s(guint which) {
  static const gint64 DFLT[3] = { JOIN_FIRST_S, JOIN_EVERY_S, JOIN_LOST_S };
  const char *e = g_getenv("SKIM_HUB_JOIN_S");
  if (e) {
    char **v = g_strsplit(e, ",", 3);
    const gint64 x = g_strv_length(v) == 3 ? g_ascii_strtoll(v[which], NULL, 10) : 0;
    g_strfreev(v);
    if (x > 0) { return x; }
  }
  return DFLT[which];
}

static char *join_path(void) {
  return g_build_filename(g_get_user_state_dir(), "ionospotter", "hub-join", NULL);
}

static void join_forget(void) {
  char *jp = join_path();
  g_unlink(jp);
  g_free(jp);
}

/* The start of a helper: the config as a worker of hub (address:port). */
static gboolean join_apply(Hd *h, const char *hub, GError **error) {
  SkimHdConfig *c = &h->cfg;
  GString *prefer = g_string_new(NULL);
  for (guint i = 0; i < c->nb; i++) { g_string_append_printf(prefer, "%s%s", i ? "," : "", c->band[i].name); }
  GKeyFile *kf = g_key_file_new();
  gboolean ok = g_key_file_load_from_data(kf, h->cfg_text, strlen(h->cfg_text), G_KEY_FILE_KEEP_COMMENTS, error);
  char *text = NULL;
  if (ok) {
    g_key_file_set_string(kf, "radio", "type", "hub");
    g_key_file_set_string(kf, "radio", "host", hub);
    g_key_file_remove_group(kf, "bands", NULL);
    g_key_file_remove_group(kf, "schedule", NULL);   /* the hub's bands, the hub's schedule */
    g_key_file_remove_group(kf, "rotation", NULL);
    text = g_key_file_to_data(kf, NULL, NULL);
  }
  g_key_file_free(kf);
  SkimHdConfig nc;
  ok = ok && skim_hd_config_parse(&nc, text, strlen(text), h->cfg_path, error);
  if (ok) {
    guint want = c->hub_join_bands ? c->hub_join_bands : MAX(1u, g_get_num_processors() / 4);
    skim_hd_config_clear(c);
    *c = nc;
    g_free(h->cfg_text);
    h->cfg_text = text;
    text = NULL;
    skim_hub_link_set_helper(want, prefer->str);
    h->joined = TRUE;
    g_strlcpy(h->joined_hub, hub, sizeof(h->joined_hub));
    g_message("hub join: a helper of the hub at %s (up to %u band%s, preferring %s) — "
              "[hub] join=false keeps this spotter on its own", hub, want, want == 1 ? "" : "s",
              prefer->len ? prefer->str : "none");
  }
  g_free(text);
  g_string_free(prefer, TRUE);
  return ok;
}

static gpointer join_look(gpointer data) {
  Hd *h = data;
  char *found = skim_hd_discovery_find(1000);
  g_mutex_lock(&h->join_lock);
  g_free(h->join_found);
  h->join_found = found;
  g_mutex_unlock(&h->join_lock);
  g_atomic_int_set(&h->join_busy, 0);
  return NULL;
}

/* A hub in the answers that offers a band and holds our board (host=auto:
 * any board): "address:port" (newly allocated) or NULL. */
static char *join_pick(Hd *h, const char *found) {
  const char *spec = h->cfg.hosts && h->cfg.hosts[0] ? h->cfg.hosts[0] : SKIM_HD_HOST_AUTO;
  char *mine = g_ascii_strcasecmp(spec, SKIM_HD_HOST_AUTO) == 0 ? NULL : g_strdup(spec);
  if (mine) { mine[strcspn(mine, "@:")] = '\0'; }     /* host@ppm, host:port → host */
  char **objs = g_strsplit(found, "{\"addr\":", -1);
  char *pick = NULL;
  for (int i = 1; objs[i] && !pick; i++) {
    char *obj = g_strconcat("{\"addr\":", objs[i], NULL);
    char *role = disco_field(obj, "role"), *hp = disco_field(obj, "hub_port");
    char *radio = disco_field(obj, "radio"), *addr = disco_field(obj, "addr");
    if (strcmp(role, "worker") != 0 && atoi(hp) > 0 && strstr(obj, "\"offer\":[\"") &&
        (!mine || strstr(radio, mine))) {
      pick = g_strdup_printf("%s:%s", addr, hp);
    }
    g_free(role); g_free(hp); g_free(radio); g_free(addr); g_free(obj);
  }
  g_strfreev(objs);
  g_free(mine);
  return pick;
}

#define RP_UPD_AWAY_S 240               /* the board away for our own update of it */
static void join_tick(Hd *h) {
  const SkimHdConfig *c = &h->cfg;
  const gint64 now = g_get_monotonic_time();
  if (h->joined) {                                   /* a helper: the hub still there? */
    if (h->src_st.streaming) { h->join_lost_us = 0; return; }
    if (!h->join_lost_us) { h->join_lost_us = now; return; }
    if (now - h->join_lost_us > join_s(2) * G_USEC_PER_SEC && h->exit_code != EXIT_RESTART) {
      join_forget();
      restart_soon(h, "hub join: no IQ from the hub — back to this spotter's own config");
    }
    return;
  }
  if (!c->hub_join || c->source != SKIM_HD_SOURCE_HPSDR_P1 || h->src_st.streaming) {
    h->join_lost_us = 0;
    return;
  }
  for (guint i = 0; i < h->nb; i++) {
    if (h->band[i].worker) { return; }               /* a hub itself: never a helper */
  }
  /* the board is away because its agent is being updated: it comes back */
  if (h->rp_upd_us && now - h->rp_upd_us < RP_UPD_AWAY_S * G_USEC_PER_SEC) { return; }
  const char *why = h->src_st.why ? h->src_st.why : "search";
  /* busy (another client streams from it), silent / search (none found);
   * "lost" — our own stream broke — searches the board again first */
  if (strcmp(why, "busy") != 0 && strcmp(why, "silent") != 0 && strcmp(why, "search") != 0) { return; }
  if (!h->join_lost_us) { h->join_lost_us = now; }  /* not joined: since when offline */
  if (now - h->join_lost_us < join_s(0) * G_USEC_PER_SEC) { return; }
  g_mutex_lock(&h->join_lock);
  char *found = h->join_found;
  h->join_found = NULL;
  g_mutex_unlock(&h->join_lock);
  if (found) {
    char *hub = join_pick(h, found);
    g_free(found);
    if (hub && h->exit_code != EXIT_RESTART) {
      char *jp = join_path(), *dir = g_path_get_dirname(jp);
      g_mkdir_with_parents(dir, 0700);
      GError *e = NULL;
      if (g_file_set_contents(jp, hub, -1, &e)) {
        char *why_s = g_strdup_printf("hub join: the Red Pitaya is %s and the hub at %s offers bands — "
                                      "restarting as its helper", strcmp(why, "busy") == 0 ? "busy" : "not found", hub);
        restart_soon(h, why_s);
        g_free(why_s);
      } else {
        g_warning("hub join: %s", e->message);
        g_clear_error(&e);
      }
      g_free(dir);
      g_free(jp);
    }
    g_free(hub);
  }
  if (now >= h->join_next_us && !g_atomic_int_get(&h->join_busy)) {
    h->join_next_us = now + join_s(1) * G_USEC_PER_SEC;
    g_atomic_int_set(&h->join_busy, 1);
    g_thread_unref(g_thread_new("skim-hub-join", join_look, h));
  }
}

/* The modes band i decoded this minute, as SKIM_PROP_MODE bits: a band off
 * (a guard, a schedule, the receiver offline) is no bad conditions. */
static guint prop_on(Hd *h, guint i) {
  if (!h->src_st.streaming) { return 0; }
  const Band *b = &h->band[i];
  const SkimHdBand *cb = &h->cfg.band[i];
  if (g_atomic_int_get(&b->sched_off) || band_shed(h, i)) { return 0; }
  const guint mo = (guint)g_atomic_int_get(&b->mode_off);
  guint m = 0;
  if (b->worker) {                               /* decoded by a worker */
    if (cb->cw) { m |= 1u << 0; }
    if (cb->rtty) { m |= 1u << 1; }
  } else {
    if (b->dec[M_CW].p && !paused_why(h, i, M_CW)) { m |= 1u << 0; }
    if (b->dec[M_RTTY].p && !paused_why(h, i, M_RTTY)) { m |= 1u << 1; }
  }
  if (skim_hd_ft8_band_used(h->ft8, i)) {
    if (cb->ft8 && !(mo & (1u << SKIM_HD_M_FT8))) { m |= 1u << 2; }
    if (cb->ft4 && !(mo & (1u << SKIM_HD_M_FT4))) { m |= 1u << 3; }
  }
  if (skim_hd_js8_band_used(h->js8, i) && !(mo & (1u << SKIM_HD_M_JS8))) { m |= 1u << 4; }
  if (skim_hd_wspr_band_used(h->wspr, i) && !(mo & (1u << SKIM_HD_M_WSPR))) { m |= 1u << 5; }
  if (skim_hd_jtty_band_used(h->jtty, i)) { m |= 1u << 6; }
  if (skim_hd_ohf_band_used(h->ohf, i)) { m |= 1u << 7; }
  return m;
}

static void prop_tick(Hd *h) {
  const gint64 t = g_get_real_time() / G_USEC_PER_SEC;
  if (!h->prop || t / 60 == h->prop_min) { return; }
  h->prop_min = t / 60;
  guint on[SKIM_HD_MAX_BANDS] = { 0 };
  for (guint i = 0; i < h->nb; i++) { on[i] = prop_on(h, i); }
  skim_hd_prop_minute(h->prop, t, on);
}

/* The evidence extractor of band i's CW or RTTY by its version's name, NULL =
 * none (the text path). A band a worker decodes has no pipeline here: what
 * the config, the worker's too, gives it. */
static const char *band_extractor(const Hd *h, guint i, gboolean rtty) {
  const SkimHdConfig *c = &h->cfg;
  const SkimHdBand *cb = &c->band[i];
  const SkimPipeline *p = h->band[i].dec[rtty ? M_RTTY : M_CW].p;
  if (p) {
    const char *x = skim_pipeline_extractor_name(p);
    return strcmp(x, "text") == 0 ? NULL : x;
  }
  if (rtty) {
    return c->rtty_ev && skim_hd_band_rtty_engine(c, cb) == SKIM_RTTY_ENGINE_DEEP ? skim_callev_preset_name(c->rtty_ev_preset) : NULL;
  }
  return c->ev && cb->cw_engine == SKIM_CW_ENGINE_V4 ? skim_callev_preset_tag(c->ev_preset) : NULL;
}

/* [server]: how the bands are set — range, input, a mode's engine or dials,
 * the extractor behind CW and RTTY (uplink_proto.h SkimUpBand); the server's
 * page shows them by the station. */
static GPtrArray *uplink_band_msgs(Hd *h) {      /* NULL-terminated */
  GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
  const guint n = MIN(h->nb, SKIM_UP_BANDS_MAX);
  for (guint i = 0; i < n; i++) {
    const Band *b = &h->band[i];
    const SkimHdBand *cb = &h->cfg.band[i];
    SkimUpBand u = { .i = i, .of = n, .in = cb->phased ? 3 : cb->ip || cb->input ? 2 : 1 };
    g_strlcpy(u.band, b->name, sizeof(u.band));
    u.lo = (guint64)MAX(0.0, b->centre_hz - cb->rate / 2.0);
    u.hi = (guint64)(b->centre_hz + cb->rate / 2.0);
    GString *m = g_string_new(NULL);
    /* a band a worker decodes has no pipeline here: the engine the config gives it */
    if (cb->cw) {
      static const char *const E[] = { [SKIM_CW_ENGINE_V1] = "cw-v1", [SKIM_CW_ENGINE_V2] = "cw-v2", [SKIM_CW_ENGINE_V3] = "cw-v3.1",
                                       [SKIM_CW_ENGINE_V4] = "cw-v4.1", [SKIM_CW_ENGINE_DEEPCW] = "deepcw" };
      g_string_append_printf(m, "CW=%s ", b->dec[M_CW].p ? skim_pipeline_cw_engine_name(b->dec[M_CW].p) : E[cb->cw_engine]);
    }
    if (cb->rtty) {
      g_string_append_printf(m, "RTTY=%s ", b->dec[M_RTTY].p ? skim_pipeline_cw_engine_name(b->dec[M_RTTY].p)
                             : skim_hd_band_rtty_engine(&h->cfg, cb) == SKIM_RTTY_ENGINE_DEEP ? "rtty-deep" : "rtty");
    }
    static const char *const D[] = { "FT8", "FT4", "JS8", "WSPR", "JTTY", "OHF" };
    for (guint k = 0; k < G_N_ELEMENTS(D); k++) {
      double hz[16];
      const guint nd = k == 0 ? skim_hd_ft8_band_dials(h->ft8, i, SKIM_FT8_MODE_FT8, hz, 16)
                     : k == 1 ? skim_hd_ft8_band_dials(h->ft8, i, SKIM_FT8_MODE_FT4, hz, 16)
                     : k == 2 ? skim_hd_js8_band_dials(h->js8, i, hz, 16)
                     : k == 3 ? skim_hd_wspr_band_dials(h->wspr, i, hz, 16)
                     : k == 4 ? skim_hd_jtty_band_dials(h->jtty, i, hz, 16)
                              : skim_hd_ohf_band_dials(h->ohf, i, hz, 16);
      for (guint d = 0; d < nd; d++) { g_string_append_printf(m, "%s%s%.0f", d ? "" : D[k], d ? "," : "=", hz[d]); }
      if (nd) { g_string_append_c(m, ' '); }
    }
    if (cb->time) {                              /* the time signals inside the band: their carriers */
      gboolean any = FALSE;
      double la = 0, lo = 0;
      const gboolean pos = map_centre(h->cfg.locator, TRUE, &la, &lo);
      for (guint k = 0; k < SKIM_TS_N; k++) {
        if (k == SKIM_TS_DCF77P || !skim_timesig_near((SkimTsId)k, pos, la, lo) || !skim_timesig_covers(b->centre_hz, cb->rate, SKIM_TS_STATION[k].hz)) { continue; }
        g_string_append_printf(m, "%s%.0f", any ? "," : "TIME=", SKIM_TS_STATION[k].hz);
        any = TRUE;
      }
      if (any) { g_string_append_c(m, ' '); }
    }
    g_strlcpy(u.modes, m->str, sizeof(u.modes));
    g_string_free(m, TRUE);
    const char *xc = cb->cw ? band_extractor(h, i, FALSE) : NULL, *xr = cb->rtty ? band_extractor(h, i, TRUE) : NULL;
    u.ext_said = TRUE;
    g_snprintf(u.ext, sizeof(u.ext), "%s%s%s%s%s", xc ? "CW=" : "", xc ? xc : "", xc && xr ? " " : "", xr ? "RTTY=" : "", xr ? xr : "");
    g_ptr_array_add(out, skim_up_band_json(&u));
  }
  g_ptr_array_add(out, NULL);
  return out;
}

/* [server]: what decodes now, "band:MODE" (a band's second segment counted
 * as the band), NULL-terminated. */
static GPtrArray *uplink_on(Hd *h) {
  static const char *const M[8] = { "CW", "RTTY", "FT8", "FT4", "JS8", "WSPR", "JTTY", "OHF" };
  GPtrArray *on = g_ptr_array_new_with_free_func(g_free);
  for (guint i = 0; i < h->nb; i++) {
    const guint m = prop_on(h, i);
    char *band = g_strdup(h->band[i].name);
    char *dash = strchr(band, '-');
    if (dash) { *dash = '\0'; }
    for (guint k = 0; k < 8; k++) {
      if (!(m & (1u << k))) { continue; }
      char *item = g_strdup_printf("%s:%s", band, M[k]);
      gboolean dup = FALSE;
      for (guint j = 0; j < on->len && !dup; j++) { dup = strcmp(on->pdata[j], item) == 0; }
      if (dup) { g_free(item); } else { g_ptr_array_add(on, item); }
    }
    g_free(band);
  }
  g_ptr_array_add(on, NULL);
  return on;
}

/* … both handed to the uplink every 30 s — the server's comparison counts a
 * station only where it was decoding. */
static void uplink_tick(Hd *h) {
  const gint64 t = g_get_real_time() / G_USEC_PER_SEC;
  if (!h->uplink || t - h->uplink_state_s < 30) { return; }
  h->uplink_state_s = t;
  GPtrArray *on = uplink_on(h);
  skim_uplink_state(h->uplink, (const char *const *)on->pdata);
  g_ptr_array_free(on, TRUE);
  GPtrArray *bands = uplink_band_msgs(h);
  skim_uplink_bands(h->uplink, (const char *const *)bands->pdata);
  g_ptr_array_free(bands, TRUE);
}

/* [server]: a spot as it goes to the Panorama */
static void uplink_spot_of(const SkimHdSpot *s, SkimUpSpot *u) {
  *u = (SkimUpSpot){ .ts = s->t, .hz = s->freq_hz, .snr = s->snr_db, .wpm = s->speed, .nocq = s->nocq, .ph = NAN };
  g_strlcpy(u->call, s->call, sizeof(u->call));
  g_strlcpy(u->mode, s->mode, sizeof(u->mode));
  g_strlcpy(u->msg, s->msg, sizeof(u->msg));
  if (s->phased) {
    u->ph = s->phase_db;
    if (s->how) { g_strlcpy(u->how, skim_phase_how_name((SkimPhaseHow)s->how), sizeof(u->how)); }
  }
  if (s->alone) {                              /* merged decoding: an antenna alone decoded it */
    g_snprintf(u->alone, sizeof(u->alone), "%s%s", s->alone & 1 ? "a" : "", s->alone & 2 ? "b" : "");
  }
}

static void phase_remote_tick(Hd *h);

/* [share] (p1share.h): why a client's band gives no IQ now — the board's
 * thermal guard has its slot off (it alone wins over a client); the
 * source's offline word; a source that is itself a share ends sharing. */
static void share_tick(Hd *h) {
  if (!h->share) { return; }
  if (h->src_st.from_share) {
    skim_hd_share_disable(h->share, "the receiver is itself an IonoSpotter's shared IQ — not passed on");
  }
  const char *why[SKIM_HD_MAX_BANDS] = { NULL };
  const char *ddc_no = NULL;                     /* the decoders first: no new DDC receiver */
  for (guint i = 0; i < h->nb; i++) {
    if (h->gov_fpga && skim_hd_governor_band_shed(h->gov_fpga, i)) { why[i] = "fpga-hot"; }
    if (g_atomic_int_get(&h->band[i].rot_off)) { why[i] = "rotation"; }
    if (h->gov && skim_hd_governor_band_shed(h->gov, i)) {
      ddc_no = "thermal";
    } else if (!ddc_no && h->gov && skim_hd_governor_band_load_shed(h->gov, i)) {
      ddc_no = "cpu";
    }
  }
  skim_hd_share_tick(h->share, h->src_st.streaming ? NULL : h->src_st.why ? h->src_st.why : "search", why,
                     ddc_no);
}

/* status.json's "share": the manager's with the clients' addresses, the
 * LAN's without, null from outside and while [share] is off */
static char *share_json(Hd *h, SkimHdWebWho who) {
  if (who == SKIM_HD_WEB_PUBLIC || !h->cfg.share) { return g_strdup("null"); }
  GString *o = g_string_new(NULL);
  if (h->share) {
    skim_hd_share_json(h->share, o, who == SKIM_HD_WEB_MANAGER);
  } else {
    char *w = skim_json_str(h->share_why ? h->share_why : "off");
    g_string_append_printf(o, "{\"port\":null,\"disabled\":\"%s\",\"bands\":[],\"clients\":[]}", w);
    g_free(w);
  }
  return g_string_free(o, FALSE);
}

/* POST /api/share stop=<addr:port>: the manager stops a client's stream
 * (a program that gives no sign of life, HermesIntf behind a firewall) */
static char *web_share_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  const char *key = g_hash_table_lookup(form, "stop");
  if (!h->share || !key || !key[0]) {
    *st = SOUP_STATUS_BAD_REQUEST;
    return g_strdup(h->share ? "{\"error\":\"stop=<address:port>\"}" : "{\"error\":\"the share is off\"}");
  }
  const gboolean ok = skim_hd_share_stop(h->share, key);
  if (!ok) { *st = SOUP_STATUS_NOT_FOUND; }
  return g_strdup(ok ? "{\"ok\":true}" : "{\"error\":\"no such client\"}");
}

/* Giving malloc's free back holds an arena while its pages go (memuse.h):
 * not while a decoder has IQ waiting, nor while somebody listens on Fast
 * RX. Main loop; the memory's thread only reads the flag. */
#define MEM_CALM_QUEUE_S 0.25
static void mem_calm_tick(Hd *h) {
  gboolean calm = !(h->fastrx && skim_hd_fastrx_busy(h->fastrx));
  for (guint i = 0; calm && i < h->nb; i++) {
    for (guint k = 0; k < M_N; k++) {
      const SkimPipeline *p = h->band[i].dec[k].p;
      if (p && skim_pipeline_queued_s(p) > MEM_CALM_QUEUE_S) { calm = FALSE; }
    }
  }
  g_atomic_int_set(&h->mem_calm, calm ? 1 : 0);
}

static gboolean tick(gpointer data) {
  Hd *h = data;
  skim_iq_source_tick(h->src);
  schedule_tick(h);                                /* utc= windows          */
  bands_apply(h);                                  /* a viewer came or went */
  skim_iq_source_status(h->src, &h->src_st);
  if (h->timesig) {                                /* what the receivers are tuned with; the minutes to the disk */
    skim_hd_timesig_set_ppm(h->timesig, h->src_st.ppm);
    skim_hd_timesig_tick(h->timesig, g_get_real_time());
  }
  if (h->ncdxf) {
    skim_hd_ncdxf_set_ppm(h->ncdxf, h->src_st.ppm);
    skim_hd_ncdxf_tick(h->ncdxf, g_get_real_time());
  }
  share_tick(h);
  join_tick(h);
  prop_tick(h);
  if (h->extcmp) { skim_hd_extcmp_tick(h->extcmp, g_get_real_time() / G_USEC_PER_SEC); }
  /* a week old: fetched again — on a worker only while its hub sent none
   * (an older hub sends no files: it waits 2 min for the hub's first) */
  if (h->gated_used && !h->cf_patt &&
      (h->cfg.source != SKIM_HD_SOURCE_HUB || g_get_real_time() - h->started_us > 120 * G_USEC_PER_SEC)) {
    if (h->patt_started) {
      skim_hd_patt3ch_start(NULL);
    } else {
      char *gdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
      skim_hd_patt3ch_start(gdir);
      g_free(gdir);
      h->patt_started = TRUE;
    }
  }
  uplink_tick(h);
  rp_tick(h);
  phase_hist_tick(h);
  phase_watch_tick(h);
  phase_revert_tick(h);
  phase_remote_tick(h);
  phase_dlog_tick(h);
  db_watch_tick(h);
  if (h->src_st.gave_up) {
    h->exit_code = EXIT_NO_RADIO;
    g_main_loop_quit(h->loop);
    return G_SOURCE_REMOVE;
  }

  const guint64 pk = h->src_st.packets;
  h->pps = h->src_st.streaming && h->packets_prev && pk >= h->packets_prev
               ? (double)(pk - h->packets_prev) : 0;
  h->packets_prev = pk;
  for (guint i = 0; i < h->nb; i++) {
    const guint64 fr = h->band[i].frames;
    h->band[i].ksps = h->band[i].frames_prev ? (fr - h->band[i].frames_prev) / 1000.0 : 0;
    h->band[i].frames_prev = fr;
  }
  const gint64 now = g_get_monotonic_time();
  const guint64 cpu = cpu_ticks();
  guint64 mode_ns[M_N] = { 0 };               /* the CW / RTTY pipelines' share */
  for (guint i = 0; i < h->nb; i++) {
    for (guint k = 0; k < M_N; k++) {
      if (h->band[i].dec[k].p) { mode_ns[k] += skim_pipeline_cpu_ns(h->band[i].dec[k].p); }
    }
  }
  {                                            /* the helpers, over the ring's ~30 s */
    const guint N = G_N_ELEMENTS(h->help_ring);
    const guint64 ht = helper_ticks(h->js8);
    const guint at = h->help_n % N, old = h->help_n >= N - 1 ? (h->help_n + 1) % N : 0;
    h->help_ring[at].us = now;
    h->help_ring[at].ticks = ht;
    const double wall = h->help_n ? (now - h->help_ring[old].us) / 1e6 : 0;
    h->cpu_helpers_pct = wall >= 5 && ht >= h->help_ring[old].ticks
        ? 100.0 * (double)(ht - h->help_ring[old].ticks) / (double)sysconf(_SC_CLK_TCK) / wall
        : h->help_n ? h->cpu_helpers_pct : -1;
    h->help_n++;
  }
  if (h->cpu_prev_us) {
    const double wall = (now - h->cpu_prev_us) / 1e6;
    h->cpu_pct = wall > 0 ? 100.0 * (double)(cpu - h->cpu_prev) /
                                (double)sysconf(_SC_CLK_TCK) / wall : 0;
    for (guint k = 0; k < M_N; k++) {
      h->cpu_mode_pct[k] = wall > 0 && mode_ns[k] >= h->cpu_mode_prev[k]
          ? 100.0 * (double)(mode_ns[k] - h->cpu_mode_prev[k]) / 1e9 / wall : 0;
    }
  }
  memcpy(h->cpu_mode_prev, mode_ns, sizeof(mode_ns));
  h->cpu_prev = cpu;
  h->cpu_prev_us = now;
  h->temp_c = cpu_temp_c(h->temp_paths);              /* and the minute's peak */
  if (!isnan(h->temp_c) && !(h->temp_c <= h->temp_peak)) { h->temp_peak = (float)h->temp_c; }
  if (h->gov && skim_hd_governor_temp(h->gov, g_get_real_time() / G_USEC_PER_SEC, h->temp_c)) {
    pause_apply(h);                                    /* the thermal guard     */
  }
  if (h->gov_fpga) {                                   /* … and the FPGA's      */
    SkimHdRpReadings rd = { NAN, NAN, { NAN, NAN } };
    const double fc = h->rp && skim_hd_rp_readings(h->rp, &rd) ? rd.fpga_c : NAN;
    if (skim_hd_governor_temp(h->gov_fpga, g_get_real_time() / G_USEC_PER_SEC, fc)) { pause_apply(h); }
  }
  /* the Red Pitaya silent (no IP answers) ≥ 90 s and back: a restart, as
   * its ~3 min boot (2026-12-02: four of them in 4 days) — counted when it
   * answers again */
  const SkimIqSourceStatus *src = &h->src_st;
  if (!src->streaming && src->why && strcmp(src->why, "silent") == 0) {
    if (!h->silent_since) { h->silent_since = g_get_real_time() / G_USEC_PER_SEC; }
  } else if (h->silent_since) {
    const gint64 t = g_get_real_time() / G_USEC_PER_SEC, gone = t - h->silent_since;
    if (src->streaming && gone >= 90) {
      h->boots_min++;
      h->boot_silent_at = t;
      g_message("radio: the Red Pitaya answered again after %" G_GINT64_FORMAT " s of silence — counted as a restart", gone);
    }
    h->silent_since = 0;
  }
  if ((h->gov && h->cfg.thermal) || h->gov_fpga) {     /* its share, a minute   */
    h->guard_s++;
    for (guint i = 0; i < h->nb; i++) { h->band[i].shed_s += band_shed(h, i); }
  }
  if (h->gov && h->cfg.v4_guard) {                     /* the CW v4 guard's     */
    h->load_s++;
    for (guint i = 0; i < h->nb; i++) {
      h->band[i].load_shed_s += skim_hd_governor_band_load_shed(h->gov, i);
    }
  }

  /* a hub with workers closes its minute 5 s late: their own rows of it
   * (MIN, sent at their minute's end) come first */
  const gint64 minute = (g_get_real_time() - (h->hub && h->hub_workers ? 5 * G_USEC_PER_SEC : 0)) /
                        (60 * G_USEC_PER_SEC);
  if (minute != h->minute) {
    if (h->minute) { stats_minute(h); }
    if (h->minute && h->shist) {                 /* the shared IQ's minute (share_hist.h) */
      SkimHdShareMinute m;
      skim_hd_share_minute(h->share, &m);
      const float v[SKIM_SHH_N] = { (float)m.clients, (float)m.rx, (float)m.mbps, (float)m.zeros, (float)m.late,
                                    (float)m.cpu, (float)m.ddc };
      skim_hd_share_hist_put(h->shist, h->minute, v);
    }
    h->minute = minute;
  }

  h->ticks++;
  mem_calm_tick(h);
  if (h->vis && h->ticks % 10 == 0) { skim_hd_visitors_tick(h->vis, g_get_real_time() / G_USEC_PER_SEC); }
  if (h->hub && h->ticks % 60 == 30) { cluster_files_tick(h); }   /* the cluster's files that changed */
  if (h->whist && h->ticks % 600 == 45) {        /* the workers' history, every 10 min */
    GError *we = NULL;
    if (!skim_hd_whist_save(h->whist, &we)) {
      g_warning("workers' history: %s", we->message);
      g_error_free(we);
    }
  }
  if (h->shist && h->ticks % 600 == 50) {        /* the shared IQ's, every 10 min */
    GError *se = NULL;
    if (!skim_hd_share_hist_save(h->shist, &se)) {
      g_warning("share: its history: %s", se->message);
      g_error_free(se);
    }
  }
  if (h->ticks % 60 == 0) { sett_refresh(h); }  /* SETT's level: learned's tag moves */
  if (h->wsjtx) {                               /* FT8/FT4's way: the Aggregator's address */
    char *ip = h->cfg.rbn_ft_host ? NULL : skim_rbn_feed_login_ip(h->rbn);
    skim_hd_wsjtx_set_target(h->wsjtx, h->cfg.rbn_ft_host ? h->cfg.rbn_ft_host : ip, (guint16)h->cfg.rbn_ft_port);
    g_free(ip);
  }
  if (h->archive && h->ticks % 60 == 0) {      /* [archive]: a gzip member a minute */
    GError *err = NULL;
    if (!skim_hd_archive_flush(h->archive, &err)) {
      if (g_strcmp0(err->message, h->archive_err) != 0) {
        g_warning("archive: %s — the spots wait and are tried again each minute", err->message);
      }
      g_free(h->archive_err);
      h->archive_err = g_strdup(err->message);
      g_clear_error(&err);
    } else if (h->archive_err) {
      g_message("archive: writing again");
      g_clear_pointer(&h->archive_err, g_free);
    }
  }
  if (h->dlog && h->ticks % 60 == 0 && (skim_hd_datalog_what(h->dlog) & SKIM_DL_META)) {
    g_mutex_lock(&h->snap_lock);                /* [datalog]: the status a minute */
    char *snap = g_strdup(h->snap_json);
    g_mutex_unlock(&h->snap_lock);
    skim_hd_datalog_meta(h->dlog, "status", snap);
    g_free(snap);
  }
  const gboolean print = h->console_s > 0 && h->ticks % (guint)h->console_s == 0;
  status_build(h, print);
  if (h->cfg.source == SKIM_HD_SOURCE_HUB) {
    if (h->nb && h->ticks % 10 == 0) { worker_report(h); }
    /* its hub's version, followed ([update] follow_hub, 2026-12-19): the
     * updater spaces its own tries */
    if (h->cfg.update_follow && h->upd && h->src_st.hub_version[0]) {
      skim_hd_updater_follow(h->upd, h->src_st.hub_version);
    }
    if (h->src_st.restart && !h->exit_code) { restart_soon(h, "the hub assigns other bands"); }
  }
  return G_SOURCE_CONTINUE;
}

/* ---- web page (headless/web.h) --------------------------------------------------- */

/* The status for everyone else (the page published on a public address):
 * the same, less what tells about the machine and the LAN — addresses
 * (the radio's, the peers', the workers'), file paths (with the user's
 * name), the SKIM_* switches' values. */
static char *status_public(const char *full, gboolean outside) {
  static const struct { const char *re, *to; } RULES[] = {
    /* from outside the LAN, no machine readings either — here and in the
     * workers' status the hub passes on. The temperature (the thermal
     * guard's too) goes to everyone: Dan, 2026-11-21 — the visitors see
     * why bands go OFF; the CPU load (total, its helpers, per mode, the
     * CPUs) and IQ lost too since 2026-12-17 (Dan: the workers' table
     * showed "–" from outside, while Statistics' history of both was
     * public since 12-07 / 12-09) */
    { "\"(waterfall_audio_cpu|packets_per_s|rp_load|rp_mem_mb|lag_ms|lag_max_ms|ring_ms|overruns|rmem_max|rmem_want)\":-?[0-9.eE+-]+",
      "\"\\1\":null" },
    /* CW v4's load and the compute check, the memory: machine readings too;
     * [ntp] is the home network's own service */
    { "\"(v4|memory|ntp)\":\\{[^{}]*\\}", "\"\\1\":null" },
    /* any key that names a host, an address or a directory (b_host, peer
     * addr, archive_dir …), not only the ones there were when written */
    { "\"([a-z0-9_]*(?:host|addr|dir|path)|model|rmem_command)\":\"(?:[^\"\\\\]|\\\\.)*\"", "\"\\1\":\"\"" },
    { "\"switches\":\\{[^{}]*\\}", "\"switches\":{}" },
    /* [server]: the server's address and this installation's key (uplink) */
    { "\"(url|fingerprint)\":\"(?:[^\"\\\\]|\\\\.)*\"", "\"\\1\":\"\"" },
    /* the locator as its square only: six characters are nearly an address */
    { "\"locator\":\"([A-Z]{2}[0-9]{2})[A-Z]*\"", "\"locator\":\"\\1\"" },
    { "\\b(?:\\d{1,3}\\.){3}\\d{1,3}(?::\\d+)?\\b", "(address)" },
    /* IPv6: "::" in it, or four groups at least (a time has two colons) */
    { "(?<![\\w:.])(?=[0-9A-Fa-f:]*::|(?:[0-9A-Fa-f]{1,4}:){3})(?:[0-9A-Fa-f]{0,4}:){2,7}[0-9A-Fa-f]{0,4}(?:%[\\w.]+)?(?![\\w:])",
      "(address)" },
    /* a LAN name (rp-f08908.local, nas.lan) */
    { "\\b[A-Za-z0-9-]+(?:\\.[A-Za-z0-9-]+)*\\.(?:local|lan|home|internal|localdomain|home\\.arpa)\\b", "(host)" },
    { "(?<![\\w.])/(?:home|root|var|tmp|etc|usr|srv|mnt|opt|run|media)/[^\"\\s,;)]*", "(path)" },
  };
  char *out = g_strdup(full);
  for (guint i = outside ? 0 : 2; i < G_N_ELEMENTS(RULES); i++) {
    GRegex *re = g_regex_new(RULES[i].re, G_REGEX_OPTIMIZE, 0, NULL);
    char *next = re ? g_regex_replace(re, out, -1, 0, RULES[i].to, 0, NULL) : NULL;
    if (re) { g_regex_unref(re); }
    if (next) { g_free(out); out = next; }
  }
  return out;
}

static gboolean fastrx_may(const Hd *h, SkimHdWebWho who);

/* An over begins: counted, and the first one said in the log (any thread). */
static void ptt_over(Hd *h, gint via, const char *how) {
  g_atomic_int_inc(&h->ptt_n);
  g_atomic_int_set(&h->ptt_last_s, (gint)(g_get_real_time() / G_USEC_PER_SEC));
  g_atomic_int_set(&h->ptt_via, via);
  if (g_atomic_int_compare_and_exchange(&h->ptt_said, 0, 1)) {
    g_message("ptt: the station transmits (%s) — its CW and RTTY decoding held while it does "
              "(said once a start; status.json ptt counts the overs)", how);
  }
}

/* POST /api/ptt (web.c: the local network only). The pipelines are not set
 * here: each block takes the state as it comes in (rx_iq2_cb) — a band
 * whose decoder starts mid-over too, and a worker's from the hub's flag. */
static void web_ptt(gboolean tx, const char *from, gpointer user) {
  Hd *h = user;
  const gboolean was = g_atomic_int_get(&h->ptt_tx) != 0;
  g_atomic_int_set(&h->ptt_tx, tx ? 1 : 0);
  if (tx && !was) {
    char *how = g_strdup_printf("POST /api/ptt from %s", from ? from : "?");
    ptt_over(h, 1, how);
    g_free(how);
  }
}

/* status.json's "rotation": the set on now, the next one and when, the bands
 * that rest — null without one ([rotation]). */
static void rotation_json(const Hd *h, GString *o) {
  const SkimHdConfig *c = &h->cfg;
  if (!c->rot_on || h->rot_set < 0) {
    g_string_append(o, "null");
    return;
  }
  g_string_append_printf(o, "{\"set\":\"%s\",\"sets\":%u,\"next\":", c->rot[h->rot_set].name, c->nrot);
  if (h->rot_next) {
    g_string_append_printf(o, "{\"set\":\"%s\",\"at\":%" G_GINT64_FORMAT "}", c->rot[h->rot_next_set].name, h->rot_next);
  } else {
    g_string_append(o, "null");
  }
  g_string_append(o, ",\"off\":[");
  gboolean first = TRUE;
  for (guint i = 0; i < h->nb; i++) {
    if (!g_atomic_int_get(&h->band[i].rot_off)) { continue; }
    g_string_append_printf(o, "%s\"", first ? "" : ",");
    skim_json_append(o, h->band[i].name);
    g_string_append_c(o, '"');
    first = FALSE;
  }
  g_string_append(o, "]}");
}

/* A worker: the hub's station began or stopped transmitting on band i (the
 * source's thread, just before the block it changed on). */
static void rx_tx_cb(guint i, gboolean tx, gpointer user) {
  Hd *h = user;
  if (i >= h->nb) { return; }
  const gboolean was = g_atomic_int_get(&h->band[i].ptt_hub) != 0;
  g_atomic_int_set(&h->band[i].ptt_hub, tx ? 1 : 0);
  if (tx && !was && i == 0) { ptt_over(h, 2, "the hub's PTT"); }   /* every band flips: once */
}

static char *web_status(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                        gpointer user) {
  (void)q; (void)st; (void)type;
  Hd *h = user;
  g_mutex_lock(&h->snap_lock);
  char *body = g_strdup(h->snap_json ? h->snap_json : "{}");
  g_mutex_unlock(&h->snap_lock);
  if (who != SKIM_HD_WEB_MANAGER) {
    char *pub = status_public(body, who == SKIM_HD_WEB_PUBLIC);
    g_free(body);
    body = pub;
  }
  /* Fast RX: the receivers, to whoever may tune one (null: none, or not you) */
  if (body[0] == '{') {
    char *fj = fastrx_may(h, who) && skim_hd_fastrx_receivers(h->fastrx) ? skim_hd_fastrx_json(h->fastrx)
                                                                         : g_strdup("null");
    char *with = g_strdup_printf("{\"fastrx\":%s%s%s", fj, body[1] == '}' ? "" : ",", body + 1);
    g_free(fj);
    g_free(body);
    body = with;
  }
  /* the shared IQ (p1share.h): its clients, never from outside */
  if (body[0] == '{') {
    char *sj = share_json(h, who);
    char *with = g_strdup_printf("{\"share\":%s%s%s", sj, body[1] == '}' ? "" : ",", body + 1);
    g_free(sj);
    g_free(body);
    body = with;
  }
  /* [inbox] (inbox.h): the station's messages — what is watched, how many,
   * the newest — for the LAN and the manager, null from outside */
  if (body[0] == '{') {
    char *ij = who == SKIM_HD_WEB_PUBLIC ? g_strdup("null")
             : h->inbox ? skim_hd_inbox_status_json(h->inbox)
             : h->inbox_why ? g_strdup_printf("{\"off\":true,\"why\":\"%s\"}", h->inbox_why) : g_strdup("null");
    char *with = g_strdup_printf("{\"inbox\":%s%s%s", ij, body[1] == '}' ? "" : ",", body + 1);
    g_free(ij);
    g_free(body);
    body = with;
  }
  /* the averaged long-wave clock (timesig.h) at this very moment, for the top
   * bar; from outside to a whole millisecond, null while it does not run */
  if (body[0] == '{') {
    char *cj = skim_hd_timesig_clock_json(h->timesig, who == SKIM_HD_WEB_PUBLIC, g_get_real_time());
    char *with = g_strdup_printf("{\"lf_clock\":%s%s%s", cj, body[1] == '}' ? "" : ",", body + 1);
    g_free(cj);
    g_free(body);
    body = with;
  }
  /* [ntp] on a port the service has no right to: the command that gives it,
   * for the manager (a unit's name) */
  if (who == SKIM_HD_WEB_MANAGER && body[0] == '{') {
    char *cmd = skim_hd_ntpd_grant(h->ntpd);
    if (cmd) {
      char *jc = skim_json_str(cmd);
      char *with = g_strdup_printf("{\"ntp_grant\":\"%s\"%s%s", jc, body[1] == '}' ? "" : ",", body + 1);
      g_free(jc);
      g_free(cmd);
      g_free(body);
      body = with;
    }
  }
  /* who is asking, as web.c judged it: the page's defaults that cost the
   * station's upload go by it (the CW palette's CWformer, 50 MB, is on only
   * for the LAN and the manager) */
  if (body[0] == '{') {
    const char *vw = who == SKIM_HD_WEB_MANAGER ? "manager" : who == SKIM_HD_WEB_LOCAL ? "lan" : "public";
    char *with = g_strdup_printf("{\"viewer\":\"%s\"%s%s", vw, body[1] == '}' ? "" : ",", body + 1);
    g_free(body);
    body = with;
  }
  /* [feed] address: published on purpose — after the address rule */
  if (h->cfg.feed_address && body[0] == '{') {
    char *ja = skim_json_str(h->cfg.feed_address);
    char *with = g_strdup_printf("{\"feed_address\":\"%s\",%s", ja, body + 1);
    g_free(ja);
    g_free(body);
    body = with;
  }
  /* [mqtt]: the value for the top bar, for everyone (the manager chose to
   * show it); its broker, topic and errors for the manager only — after the
   * address rule, as the value is published on purpose */
  if (h->mqtt && body[0] == '{') {
    char *mj = skim_hd_mqtt_json(h->mqtt, who == SKIM_HD_WEB_MANAGER);
    char *with = g_strdup_printf("{\"mqtt\":%s%s%s", mj, body[1] == '}' ? "" : ",", body + 1);
    g_free(mj);
    g_free(body);
    body = with;
  }
  /* the igate (igate.h): its call, state and counts for everyone (the call is
   * on aprs.fi anyway), the server and errors for the manager */
  if ((h->igate || h->aprs_why || h->sh_why || h->od_why) && body[0] == '{') {
    char *aj = igate_status_json(h, 0, who == SKIM_HD_WEB_MANAGER);
    char *sj = igate_status_json(h, 1, who == SKIM_HD_WEB_MANAGER);
    char *oj = igate_status_json(h, 2, who == SKIM_HD_WEB_MANAGER);
    char *with = g_strdup_printf("{\"aprsis\":%s,\"sondehub\":%s,\"ohfd_org\":%s%s%s", aj, sj, oj,
                                 body[1] == '}' ? "" : ",", body + 1);
    g_free(aj);
    g_free(sj);
    g_free(oj);
    g_free(body);
    body = with;
  }
  /* [page] offline_text: the manager's words for the offline card (why the
   * station is down), for everyone — the page keeps the last it saw, for
   * when the whole spotter is down */
  if (body[0] == '{') {
    char *jt = skim_json_str(h->cfg.page_offline_text ? h->cfg.page_offline_text : "");
    char *with = g_strdup_printf("{\"offline_text\":\"%s\"%s%s", jt, body[1] == '}' ? "" : ",", body + 1);
    g_free(jt);
    g_free(body);
    body = with;
  }
  /* [status] https_port: the page's https address, for everyone (Fast RX
   * opens there from an http page: a secure context for its sound) */
  if (h->https_port > 0 && body[0] == '{') {
    char *with = g_strdup_printf("{\"https_port\":%d%s%s", h->https_port, body[1] == '}' ? "" : ",", body + 1);
    g_free(body);
    body = with;
  }
  /* [datalog]: where and what, for the manager (a path of this machine) */
  if (h->dlog && who == SKIM_HD_WEB_MANAGER && body[0] == '{') {
    char *dj = skim_hd_datalog_json(h->dlog);
    GString *wj = NULL;                        /* the cluster: what each side shipped */
    g_mutex_lock(&h->rlock);
    if (h->dl_in && g_hash_table_size(h->dl_in)) {
      wj = g_string_new(",\"workers\":{");
      GHashTableIter it;
      gpointer k, v;
      g_hash_table_iter_init(&it, h->dl_in);
      for (guint i = 0; g_hash_table_iter_next(&it, &k, &v); i++) {
        char *jn = skim_json_str(k);
        g_string_append_printf(wj, "%s\"%s\":{\"bytes\":%" G_GUINT64_FORMAT ",\"refused\":%" G_GUINT64_FORMAT "}",
                               i ? "," : "", jn, ((guint64 *)v)[0], ((guint64 *)v)[1]);
        g_free(jn);
      }
      g_string_append_c(wj, '}');
    }
    g_mutex_unlock(&h->rlock);
    if (h->dlship) {
      guint64 sb = 0, sr = 0;
      skim_hd_dlship_counts(h->dlship, &sb, &sr);
      wj = g_string_new(NULL);
      g_string_printf(wj, ",\"shipped\":{\"bytes\":%" G_GUINT64_FORMAT ",\"refused\":%" G_GUINT64_FORMAT "}", sb, sr);
    }
    if (wj && dj[0] == '{' && dj[strlen(dj) - 1] == '}') {
      dj[strlen(dj) - 1] = '\0';
      char *dd = g_strdup_printf("%s%s}", dj, wj->str);
      g_free(dj);
      dj = dd;
    }
    if (wj) { g_string_free(wj, TRUE); }
    char *with = g_strdup_printf("{\"datalog\":%s%s%s", dj, body[1] == '}' ? "" : ",", body + 1);
    g_free(dj);
    g_free(body);
    body = with;
  }
  /* [access]: the seats taken and the limits, for everyone (the page says
   * how full it is, and why a window was refused) */
  if (h->web && body[0] == '{') {
    char *aj = skim_hd_web_access_json(h->web);
    char *with = g_strdup_printf("{\"access\":%s%s%s", aj, body[1] == '}' ? "" : ",", body + 1);
    g_free(aj);
    g_free(body);
    body = with;
  }
  /* [rtty_palette]: the page's palette settings, for everyone who may see
   * the waterfall (nothing in them names the machine) */
  if (body[0] == '{') {
    char *rp = skim_hd_config_rtty_palette_json(&h->cfg);
    char *with = g_strdup_printf("{\"rtty_palette\":%s%s%s", rp, body[1] == '}' ? "" : ",", body + 1);
    g_free(rp);
    g_free(body);
    body = with;
  }
  /* [rp] in1_name, in2_name: the antennas' names, for everyone who may see
   * the phasing (the waterfall, Statistics) */
  if (body[0] == '{') {
    GString *a = g_string_new("{\"antennas\":[");
    for (int k = 0; k < 2; k++) {
      if (k) { g_string_append_c(a, ','); }
      if (h->cfg.rp_in_name[k]) {
        g_string_append_c(a, '"');
        skim_json_append(a, h->cfg.rp_in_name[k]);
        g_string_append_c(a, '"');
      } else {
        g_string_append(a, "null");
      }
    }
    g_string_append_printf(a, "]%s%s", body[1] == '}' ? "" : ",", body + 1);
    g_free(body);
    body = g_string_free(a, FALSE);
  }
  /* the matrix's schedules: today's sun at the station (its 4-character
   * square, as public as the locator already is) and what each band's
   * schedules have off now — "sched_off":{"40m":["band"|"rtty",…]} */
  if (body[0] == '{') {
    GString *a = g_string_new("{\"sun\":");
    int rise, set;
    if (skim_hd_config_sun(&h->cfg, g_get_real_time() / G_USEC_PER_SEC, &rise, &set)) {
      g_string_append_printf(a, "{\"rise_min\":%d,\"set_min\":%d}", rise, set);
    } else {
      g_string_append(a, "null");
    }
    g_string_append(a, ",\"sched_off\":{");
    gboolean fb = TRUE;
    for (guint i = 0; i < h->nb; i++) {
      const guint mo = (guint)g_atomic_int_get(&h->band[i].mode_off);
      const gboolean bo = h->band[i].sched_band;       /* the rotation's: its own block below */
      if (!mo && !bo) { continue; }
      g_string_append_printf(a, "%s\"", fb ? "" : ",");
      skim_json_append(a, h->band[i].name);
      g_string_append(a, "\":[");
      gboolean fm = TRUE;
      for (guint k = 0; k < SKIM_HD_SCHED_N; k++) {
        if (k ? !(mo & (1u << k)) : !bo) { continue; }
        g_string_append_printf(a, "%s\"%s\"", fm ? "" : ",", k ? SKIM_HD_MODE_KEY[k] : "band");
        fm = FALSE;
      }
      g_string_append_c(a, ']');
      fb = FALSE;
    }
    g_string_append(a, "},\"rotation\":");
    rotation_json(h, a);
    g_string_append_printf(a, "%s%s", body[1] == '}' ? "" : ",", body + 1);
    g_free(body);
    body = g_string_free(a, FALSE);
  }
  return body;
}

/* The history without the Red Pitaya's load and the memory (mem_*, v15) for
 * a client from outside: those series as null. The CPU temperature stays, since 2026-12-07 the CPU load
 * too (Dan: the public statistics show the CPU chart), and since 2026-12-09
 * the losses — IQ lost, the board's FIFO overflows, what the decoders let
 * go and what each is out of (Dan: "Statistics Losses se má zobrazovat i
 * veřejným návštěvníkům"). The workers' machines (whist.h) the same way: a
 * worker's mem_* null, its load, temperature and losses kept. */
static char *stats_public(const char *full) {
  static GRegex *re;
  if (!re) {
    re = g_regex_new("\"(rp_load|mem_[a-z]+)\":\\[[^\\]]*\\]", G_REGEX_OPTIMIZE, 0, NULL);
  }
  char *out = re ? g_regex_replace(re, full, -1, 0, "\"\\1\":null", 0, NULL) : NULL;
  return out ? out : g_strdup(full);
}

static char *web_stats(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                       gpointer user) {
  (void)st; (void)type;
  Hd *h = user;
  const char *hv = q ? g_hash_table_lookup(q, "hours") : NULL;
  const char *sv = q ? g_hash_table_lookup(q, "step") : NULL;
  const char *ev = q ? g_hash_table_lookup(q, "end") : NULL;    /* unix s: a past window */
  gint64 end = g_get_real_time() / (60 * G_USEC_PER_SEC);
  if (ev) { end = MIN(end, (gint64)g_ascii_strtoll(ev, NULL, 10) / 60); }
  const guint hours = hv ? (guint)g_ascii_strtoull(hv, NULL, 10) : 24;
  const guint step = sv ? (guint)g_ascii_strtoull(sv, NULL, 10) : 0;
  /* the same question within 20 s gets the same answer: many viewers (or
   * someone hammering a public page) cost one computation */
  static char *c_body;
  static gint64 c_end, c_at;
  static guint c_hours, c_step;
  const gint64 now = g_get_monotonic_time();
  if (!(c_body && c_end == end && c_hours == hours && c_step == step &&
        now - c_at < 20 * G_USEC_PER_SEC)) {
    g_free(c_body);
    c_body = skim_stats_json(h->stats, end, hours, step);
    c_end = end; c_hours = hours; c_step = step; c_at = now;
  }
  const gboolean pub = who == SKIM_HD_WEB_PUBLIC;
  /* on the same buckets: the disk IonoSpotter's data takes (diskuse.h) and
   * the shared IQ (share_hist.h: the LAN's own programs) to the LAN and the
   * manager only (never to a visitor from outside — Dan, 2026-12-09); the
   * cluster's workers' machines (whist.h) to everyone since 2026-12-21 (Dan:
   * "nevidim grafy workeru, jsou skryte z verejne ip?") — their load,
   * temperature and losses as this PC's, their memory cut by stats_public as
   * this PC's */
  gint64 now_s = 0, t0 = 0;
  guint step_min = 0, n = 0, res_min = 1;
  const gsize len = strlen(c_body);
  if ((h->whist || h->ighist || (!pub && (h->disk || h->shist))) && len > 1 && c_body[len - 1] == '}' &&
      sscanf(c_body, "{\"now\":%" G_GINT64_FORMAT ",\"t0\":%" G_GINT64_FORMAT ",\"step_min\":%u,\"n\":%u,\"res_min\":%u",
             &now_s, &t0, &step_min, &n, &res_min) == 5) {
    GString *o = g_string_new_len(c_body, (gssize)len - 1);
    if (h->disk && !pub) { skim_hd_disk_json(h->disk, o, t0, step_min * 60, n); }
    if (h->whist) { skim_hd_whist_json(h->whist, o, t0, step_min, res_min, n); }
    if (h->shist && !pub) { skim_hd_share_hist_json(h->shist, o, t0, step_min, res_min, n); }
    skim_igate_hist_json(h->ighist, o, pub);   /* what the igate sent, by the day, its last messages: everyone (an APRS message's text at home) */
    g_string_append_c(o, '}');
    if (!pub) { return g_string_free(o, FALSE); }
    char *out = stats_public(o->str);
    g_string_free(o, TRUE);
    return out;
  }
  return pub ? stats_public(c_body) : g_strdup(c_body);
}

/* ---- settings (POST from settings_from only — web.c checks) ---------------------- */

static gboolean quit_soon(gpointer user) {
  g_main_loop_quit(((Hd *)user)->loop);
  return G_SOURCE_REMOVE;
}

/* Restart once the answer is out: under a supervisor that asks for it
 * (SKIM_SUPERVISED=1) exit EXIT_RESTART and let it start us again;
 * otherwise — alone, or as the systemd unit, whose RestartSec would keep
 * the page waiting a minute — main execs itself after the teardown. */
static void restart_soon(Hd *h, const char *why) {
  g_message("restart: %s", why);
  h->exit_code = EXIT_RESTART;
  g_timeout_add(400, quit_soon, h);
}

/* The updater swapped the AppImage's file: the restart runs the file, not
 * this process's image (which stays the old one inside its mount). */
static void upd_restart(const char *why, gpointer user) {
  Hd *h = user;
  g_free(h->exec_path);
  h->exec_path = g_strdup(h->upd_env.appimage);
  restart_soon(h, why);
}

static char *json_error(guint *st, guint code, const char *msg) {
  *st = code;
  char *e = skim_json_str(msg);
  char *body = g_strdup_printf("{\"error\":\"%s\"}", e);
  g_free(e);
  return body;
}

static char *web_update(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                        gpointer user) {
  (void)q;
  (void)who;
  (void)st;
  (void)type;
  return skim_hd_updater_json(((Hd *)user)->upd);
}

static char *web_update_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  char *why = skim_hd_updater_action(h->upd, g_hash_table_lookup(form, "action"));
  if (why) {
    char *body = json_error(st, SOUP_STATUS_CONFLICT, why);
    g_free(why);
    return body;
  }
  return g_strdup("{\"ok\":true}");
}

static void json_kv(GString *o, const char *k, const char *v, gboolean comma) {
  g_string_append_printf(o, "%s\"", comma ? "," : "");
  skim_json_append(o, k);
  g_string_append(o, "\":\"");
  skim_json_append(o, v);
  g_string_append_c(o, '"');
}

/* GET /api/config: the file on disk (what a restart would run) — its
 * editable values, its bands, the rest read-only, the backups. */
static char *web_config(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                        gpointer user) {
  (void)q; (void)type;
  Hd *h = user;
  const gboolean may = who == SKIM_HD_WEB_MANAGER;
  char *text = NULL;
  gsize len = 0;
  GError *err = NULL;
  if (!g_file_get_contents(h->cfg_path, &text, &len, &err)) {
    char *b = json_error(st, 500, err->message);
    g_error_free(err);
    return b;
  }
  GString *o = g_string_new("{");
  json_kv(o, "path", h->cfg_path, FALSE);
  g_string_append_printf(o, ",\"may_change\":%s,\"settings_from\":[", may ? "true" : "false");
  for (guint i = 0; h->cfg.settings_from[i]; i++) {
    g_string_append_printf(o, "%s\"", i ? "," : "");
    skim_json_append(o, h->cfg.settings_from[i]);
    g_string_append_c(o, '"');
  }
  {                                                   /* the boards IonoSpotter knows (docs/BOARDS.md) */
    char *bj = skim_hd_rp_boards_json();
    g_string_append_printf(o, "],\"boards\":%s", bj);
    g_free(bj);
  }
  g_string_append(o, ",\"values\":{");
  GKeyFile *kf = g_key_file_new();
  g_key_file_load_from_data(kf, text, len, G_KEY_FILE_NONE, NULL);
  gboolean first = TRUE;
  for (const char *const *k = SKIM_HD_EDITABLE; *k; k++) {
    if (!strchr(*k, '.')) { continue; }                /* bands, schedule: whole groups */
    char *group = g_strndup(*k, (gsize)(strchr(*k, '.') - *k));
    char *v = g_key_file_get_value(kf, group, strchr(*k, '.') + 1, NULL);
    json_kv(o, *k, v ? g_strstrip(v) : "", !first);
    first = FALSE;
    g_free(v);
    g_free(group);
  }
  g_string_append(o, "},\"readonly\":{");
  first = TRUE;
  static const char *const RO_GROUPS[] = { "feed", "decode", "web", "radio", "status", NULL };
  for (const char *const *g = RO_GROUPS; *g; g++) {
    gsize n = 0;
    char **keys = g_key_file_get_keys(kf, *g, &n, NULL);
    for (gsize i = 0; keys && i < n; i++) {
      char *full = g_strconcat(*g, ".", keys[i], NULL);
      gboolean ed = FALSE;
      for (const char *const *k = SKIM_HD_EDITABLE; *k && !ed; k++) { ed = strcmp(*k, full) == 0; }
      if (!ed) {
        char *v = g_key_file_get_value(kf, *g, keys[i], NULL);
        json_kv(o, full, v ? g_strstrip(v) : "", !first);
        first = FALSE;
        g_free(v);
      }
      g_free(full);
    }
    g_strfreev(keys);
  }
  g_string_append_c(o, '}');
  g_key_file_free(kf);
  SkimHdConfig c;
  if (skim_hd_config_parse(&c, text, len, h->cfg_path, &err)) {
    g_string_append(o, ",\"file_error\":null,\"bands\":[");
    for (guint i = 0; i < c.nlisted; i++) {           /* the ones off too */
      const SkimHdBand *b = &c.listed[i];
      g_string_append_printf(o, "%s{", i ? "," : "");
      json_kv(o, "name", b->name, FALSE);
      g_string_append_printf(o, ",\"centre_hz\":%.0f,\"cw\":%s,\"engine\":\"%s\",\"rtty\":%s,"
                             "\"on\":%s,",
                             b->centre_hz, b->cw ? "true" : "false", engine_key(b->cw_engine),
                             b->rtty ? "true" : "false", b->off ? "false" : "true");
      json_kv(o, "worker", b->worker, FALSE);
      g_string_append_printf(o, ",\"ip\":\"%s\",\"input\":%u,\"rate\":%u,\"phase\":\"%s\"",
                             b->phased && !b->same_ip ? "ab" : b->ip ? "b" : "a",
                             b->phased && b->same_ip ? 12u : b->input + 1u, b->own_rate,
                             b->phase_mode >= 0 ? skim_phase_mode_name((SkimPhaseMode)b->phase_mode) : "");
      /* "" = [decode] rtty_engine's; else the band's own (rtty:deep, rtty:classic) */
      g_string_append_printf(o, ",\"rtty_engine\":\"%s\"",
                             !b->rtty_named ? "" : b->rtty_engine == SKIM_RTTY_ENGINE_DEEP ? "deep"
                                                                                       : "classic");
      g_string_append_printf(o, ",\"ft8\":%s,\"ft4\":%s,\"js8\":%s,\"wspr\":%s,\"jtty\":%s,\"ohf\":%s,\"time\":%s,\"sched\":{",
                             b->ft8 ? "true" : "false", b->ft4 ? "true" : "false",
                             b->js8 ? "true" : "false", b->wspr ? "true" : "false", b->jtty ? "true" : "false",
                             b->ohf ? "true" : "false", b->time ? "true" : "false");
      gboolean sf = TRUE;
      for (guint k = 0; k < SKIM_HD_SCHED_N; k++) {
        if (!b->sched[k].n) { continue; }
        char *w = skim_sched_text(&b->sched[k]);
        json_kv(o, k ? SKIM_HD_MODE_KEY[k] : "band", w, !sf);
        sf = FALSE;
        g_free(w);
      }
      g_string_append(o, "}}");
    }
    g_string_append(o, "],\"rotation\":[");       /* [rotation]'s sets, on or not (its switch: a key) */
    for (guint s = 0; s < c.nrot; s++) {
      char *st = skim_rot_start_text(&c.rot[s]);
      g_string_append_printf(o, "%s{", s ? "," : "");
      json_kv(o, "name", c.rot[s].name, FALSE);
      json_kv(o, "start", st, TRUE);
      g_string_append_printf(o, ",\"weekend\":%s,\"bands\":[", c.rot[s].weekend ? "true" : "false");
      for (guint i = 0, k = 0; i < c.nlisted; i++) {
        if (!(c.rot[s].listed >> i & 1)) { continue; }
        g_string_append(o, k++ ? ",\"" : "\"");
        skim_json_append(o, c.listed[i].name);
        g_string_append_c(o, '"');
      }
      g_string_append(o, "]}");
      g_free(st);
    }
    g_string_append_c(o, ']');
    /* the matrix of Settings → Feed: where each mode goes (the keys of
     * before taken over), what each destination can take */
    g_string_append(o, ",\"routes\":{");
    for (guint t = 0; t < SKIM_HD_TO_N; t++) {
      char *m = skim_hd_route_modes(c.route[t]), *can = skim_hd_route_modes(SKIM_HD_TO_CAN[t]);
      g_string_append_printf(o, "%s\"%s\":{", t ? "," : "", SKIM_HD_TO_KEY[t]);
      json_kv(o, "modes", m, FALSE);
      json_kv(o, "can", can, TRUE);
      g_string_append_c(o, '}');
      g_free(m);
      g_free(can);
    }
    g_string_append_c(o, '}');
    json_kv(o, "panorama", SKIM_HD_SERVER_URL, TRUE);   /* [server] url's preset, its field's text while the file names none */
    g_string_append_printf(o, ",\"panorama_was\":%s", c.server_url_was ? "true" : "false");   /* … or an address of before */
    {                                            /* the igate's login call and its passcode's state */
      char *ac = skim_hd_config_aprsis_call(&c);
      const char *ps = aprs_pass_state(ac);
      g_string_append(o, ",\"aprsis\":{");
      json_kv(o, "call", ac ? ac : "", FALSE);
      json_kv(o, "pass", ps, TRUE);
      g_string_append_c(o, '}');
      g_free(ac);
      char *ot = ohfd_token_read();              /* ohfd.org's token: whether there is one, never what */
      g_string_append_printf(o, ",\"ohfd_org\":{\"token\":\"%s\"}", ot ? "set" : "none");
      if (ot) { memset(ot, 0, strlen(ot)); }
      g_free(ot);
    }
    skim_hd_config_clear(&c);
  } else {
    g_string_append(o, ",\"bands\":[],\"file_error\":\"");
    skim_json_append(o, err->message);
    g_string_append_c(o, '"');
    g_clear_error(&err);
  }
  g_string_append(o, ",\"backups\":[");
  char **baks = skim_hd_config_backups(h->cfg_path);
  char *dir = g_path_get_dirname(h->cfg_path);
  for (guint i = 0; baks[i]; i++) {
    char *p = g_build_filename(dir, baks[i], NULL);
    GStatBuf sb;
    const gint64 mt = g_stat(p, &sb) == 0 ? (gint64)sb.st_mtime : 0;
    g_string_append_printf(o, "%s{", i ? "," : "");
    json_kv(o, "name", baks[i], FALSE);
    g_string_append_printf(o, ",\"time\":%" G_GINT64_FORMAT "}", mt);
    g_free(p);
  }
  g_free(dir);
  g_strfreev(baks);
  g_string_append(o, "],");
  char *cj = skim_hd_cpu_json();                       /* Settings → System → CPU */
  g_string_append_printf(o, "\"cpu\":%s,", cj);
  g_free(cj);
  json_kv(o, "ini", text, FALSE);
  g_string_append_printf(o, ",\"started\":%" G_GINT64_FORMAT "}",
                         (g_get_real_time() - (g_get_monotonic_time() - h->t_start)) /
                             G_USEC_PER_SEC);
  g_free(text);
  return g_string_free(o, FALSE);
}

/* A new config text: checked by the start's own parser, saved (the old
 * file backed up) and a restart — or the answer why not. text: the file
 * now; what: for the log ("from the web page", "imported …"). */
static char *config_replace(Hd *h, const char *text, const char *out, const char *what,
                            guint *st) {
  GError *err = NULL;
  char *bak = NULL, *body;
  SkimHdConfig c;
  if (!skim_hd_config_parse(&c, out, strlen(out), h->cfg_path, &err)) {
    body = json_error(st, 400, err->message);         /* nothing written     */
  } else {
    skim_hd_config_clear(&c);
    if (strcmp(out, text) == 0) {
      body = g_strdup("{\"ok\":true,\"changed\":false}");
    } else if (!skim_hd_config_save(h->cfg_path, out, &bak, &err)) {
      body = json_error(st, 500, err->message);
    } else {
      g_message("config: %s saved %s (previous: %s)", h->cfg_path, what, bak);
      GString *o = g_string_new("{\"ok\":true,\"changed\":true");
      json_kv(o, "backup", bak, TRUE);
      g_string_append(o, ",\"restart\":true}");
      body = g_string_free(o, FALSE);
      restart_soon(h, "the config changed");
    }
  }
  g_clear_error(&err);
  g_free(bak);
  return body;
}

/* POST /api/config: the form applied to the file, then config_replace. */
static char *web_config_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  char *text = NULL, *out = NULL, *body;
  gsize len = 0;
  GError *err = NULL;
  if (!g_file_get_contents(h->cfg_path, &text, &len, &err) ||
      !(out = skim_hd_config_apply_form(text, len, form, &err))) {
    body = json_error(st, 400, err->message);
  } else {
    body = config_replace(h, text, out, "from the web page", st);
  }
  g_clear_error(&err);
  g_free(out);
  g_free(text);
  return body;
}

/* POST /api/config/import ini=<an exported file>: the whole file as the
 * config, this machine's [web] kept (skim_hd_config_import). */
static char *web_config_import(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  const char *ini = g_hash_table_lookup(form, "ini");
  char *text = NULL, *out = NULL, *body;
  gsize len = 0;
  GError *err = NULL;
  if (!ini || !ini[0]) {
    body = json_error(st, 400, "no file (ini=)");
  } else if (!g_file_get_contents(h->cfg_path, &text, &len, &err) ||
             !(out = skim_hd_config_import(text, len, ini, strlen(ini), &err))) {
    body = json_error(st, 400, err->message);
  } else {
    body = config_replace(h, text, out, "imported on the web page", st);
  }
  g_clear_error(&err);
  g_free(out);
  g_free(text);
  return body;
}

static char *web_restart(GHashTable *form, guint *st, gpointer user) {
  (void)form; (void)st;
  restart_soon(user, "asked for on the web page");
  return g_strdup("{\"ok\":true,\"restart\":true}");
}

/* POST /api/rollback name=<backup>: that backup back as the config. */
static char *web_rollback(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  const char *name = g_hash_table_lookup(form, "name");
  GError *err = NULL;
  if (!name) { return json_error(st, 400, "which backup? (name=)"); }
  char *dir = g_path_get_dirname(h->cfg_path);
  char *p = g_build_filename(dir, name, NULL);
  g_free(dir);
  char *text = NULL;
  gsize len = 0;
  SkimHdConfig c;
  char *body;
  /* a backup that would not start is not restored */
  if (strchr(name, '/') || !g_file_get_contents(p, &text, &len, &err) ||
      !skim_hd_config_parse(&c, text, len, h->cfg_path, &err)) {
    body = json_error(st, 400, err ? err->message : "no such backup");
  } else {
    skim_hd_config_clear(&c);
    if (!skim_hd_config_restore(h->cfg_path, name, &err)) {
      body = json_error(st, 400, err->message);
    } else {
      g_message("config: %s restored from %s on the web page", h->cfg_path, name);
      body = g_strdup("{\"ok\":true,\"restart\":true}");
      restart_soon(h, "a backup of the config was restored");
    }
  }
  g_clear_error(&err);
  g_free(text);
  g_free(p);
  return body;
}

/* ---- the DeepCW model, fetched on request ------------------------------------- */

static void dcw_progress(guint64 got, guint64 total, gpointer user) {
  Hd *h = user;
  g_mutex_lock(&h->dcw_lock);
  h->dcw_got = got;
  h->dcw_total = total;
  g_mutex_unlock(&h->dcw_lock);
}

static gpointer dcw_fetch_thread(gpointer user) {
  Hd *h = user;
  const SkimDeepcwFetch f = {
    .model_path = h->dcw_model, .base_url = h->dcw_base_url, .ca_path = h->dcw_ca,
    .cancel = h->dcw_cancel, .progress = dcw_progress, .user = h,
  };
  GError *err = NULL;
  gboolean ok = skim_deepcw_model_fetch(&f, &err);
  GError *cerr = NULL;
  const gboolean model_ok = ok && skim_deepcw_model_check(h->dcw_model, &cerr);
  g_mutex_lock(&h->dcw_lock);
  h->dcw_state = model_ok ? "done" : "failed";
  h->dcw_model_ok = model_ok;
  g_clear_pointer(&h->dcw_err, g_free);
  if (!model_ok) { h->dcw_err = g_strdup(err ? err->message : cerr->message); }
  g_mutex_unlock(&h->dcw_lock);
  if (model_ok) {
    g_message("deepcw: model %s installed (commit %.7s)%s", h->dcw_model, SKIM_DEEPCW_COMMIT,
              h->dcw_wanted ? " — a restart puts it to work" : "");
  } else {
    g_warning("deepcw: model fetch failed: %s", err ? err->message : cerr->message);
  }
  g_clear_error(&err);
  g_clear_error(&cerr);
  return NULL;
}

/* ---- the good calls ([filter] good + good-calls.txt) ---------------------------- */

/* Calls expected right (Dan, 2026-12-02: "očekávané správné značky jako
 * seznam, nebo nahraný soubor rozšiřující interní databázi"): [filter] good
 * and <config>/ionospotter/good-calls.txt (uploaded on the page, a call a
 * line, MASTER.SCP's format), added to MASTER.SCP at every load — the
 * extractor and the decoders treat them as known calls. */
static char *good_file(void) {
  return g_build_filename(g_get_user_config_dir(), "ionospotter", "good-calls.txt", NULL);
}

/* the file's calls: a token a call, '#' starts a comment */
static GPtrArray *good_file_calls(const char *text) {
  GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
  char **lines = g_strsplit(text ? text : "", "\n", -1);
  for (char **l = lines; *l; l++) {
    char *hash = strchr(*l, '#');
    if (hash) { *hash = '\0'; }
    char **tok = g_strsplit_set(*l, " \t\r,;", -1);
    for (char **t = tok; *t; t++) {
      char *x = g_ascii_strup(g_strstrip(*t), -1);
      if (*x && skim_callsign_is_valid(x)) { g_ptr_array_add(a, x); } else { g_free(x); }
    }
    g_strfreev(tok);
  }
  g_strfreev(lines);
  return a;
}

static void good_apply(Hd *h) {
  char *p = good_file(), *text = NULL;
  /* a worker: its hub's file came in [filter] good — never its own */
  if (h->cfg.source != SKIM_HD_SOURCE_HUB) { g_file_get_contents(p, &text, NULL, NULL); }
  GPtrArray *all = good_file_calls(text);
  h->good_file_n = all->len;
  if (!h->cfg.good_on) { g_ptr_array_set_size(all, 0); }   /* off: the file kept, not taken */
  h->good_list_n = h->cfg.good_calls ? g_strv_length(h->cfg.good_calls) : 0;
  for (char **c = h->cfg.good_calls; c && *c; c++) { g_ptr_array_add(all, g_strdup(*c)); }
  g_ptr_array_add(all, NULL);
  const guint n = skim_callsign_dict_set_extra((const char *const *)all->pdata);
  if (n) {
    g_message("good calls: %u added to MASTER.SCP (%u in [filter] good, %u in %s)", n,
              h->good_list_n, h->good_file_n, p);
  }
  g_ptr_array_unref(all);
  g_free(text);
  g_free(p);
}

/* ---- the cluster's files (hub.h "SKFL") ---------------------------------------- */
/* A worker decodes with its hub's files: MASTER.SCP, the good calls,
 * patt3ch.lst (the Gated Rule's shapes) and the own dictionary's days — all
 * of them to a worker as it connects, then every minute what changed. The
 * worker writes each where its own would be and takes it at once; MASTER.SCP
 * from its hub turns its own updater off (one dictionary in the cluster). */

/* the good calls as the hub takes them (good_apply): [filter] good and,
 * while on, the page's file — a call a line */
static char *good_union(Hd *h) {
  char *p = good_file(), *text = NULL;
  g_file_get_contents(p, &text, NULL, NULL);
  GPtrArray *all = good_file_calls(text);
  if (!h->cfg.good_on) { g_ptr_array_set_size(all, 0); }
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < all->len; i++) { g_string_append_printf(o, "%s\n", (char *)all->pdata[i]); }
  for (char **c = h->cfg.good_calls; c && *c; c++) { g_string_append_printf(o, "%s\n", *c); }
  g_ptr_array_unref(all);
  g_free(text);
  g_free(p);
  return g_string_free(o, FALSE);
}

typedef struct { char *name, *path; } CFile;   /* path NULL: name's text made here */

static GArray *cluster_files(Hd *h) {
  GArray *a = g_array_new(FALSE, TRUE, sizeof(CFile));
  CFile f = { g_strdup("master.scp"), g_build_filename(g_get_user_config_dir(), "ionospotter", "master.scp", NULL) };
  g_array_append_val(a, f);
  f = (CFile){ g_strdup("good-calls"), NULL };
  g_array_append_val(a, f);
  f = (CFile){ g_strdup("patt3ch.lst"), g_build_filename(g_get_user_state_dir(), "ionospotter", "patt3ch.lst", NULL) };
  g_array_append_val(a, f);
  GDir *d = h->own_dir ? g_dir_open(h->own_dir, 0, NULL) : NULL;
  for (const char *n; d && (n = g_dir_read_name(d));) {
    if (!skim_own_day_name_ok(n)) { continue; }
    f = (CFile){ g_strconcat("own-calls/", n, NULL), g_build_filename(h->own_dir, n, NULL) };
    g_array_append_val(a, f);
  }
  if (d) { g_dir_close(d); }
  return a;
}

static void cfiles_free(GArray *a) {
  for (guint i = 0; i < a->len; i++) {
    g_free(g_array_index(a, CFile, i).name);
    g_free(g_array_index(a, CFile, i).path);
  }
  g_array_unref(a);
}

/* one file to worker (NULL: every one); stamp: what it was ("mtime size",
 * or the text's checksum) for the minute's look. FALSE: none, or nobody. */
static gboolean cluster_file_send(Hd *h, const char *worker, const CFile *f, char **stamp) {
  char *data = NULL;
  gsize n = 0;
  if (f->path) {
    GStatBuf st;
    if (g_stat(f->path, &st) != 0 || !g_file_get_contents(f->path, &data, &n, NULL)) { return FALSE; }
    if (stamp) { *stamp = g_strdup_printf("%" G_GINT64_FORMAT " %" G_GINT64_FORMAT, (gint64)st.st_mtime, (gint64)st.st_size); }
  } else {
    data = good_union(h);
    n = strlen(data);
    if (stamp) { *stamp = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)data, n); }
  }
  const gboolean ok = skim_hd_hub_send_file(h->hub, worker, f->name, data, n);
  g_free(data);
  return ok;
}

/* a worker that takes files connected (its link's thread): all of them */
static void cluster_joined(const char *worker, gpointer user) {
  Hd *h = user;
  GArray *a = cluster_files(h);
  guint sent = 0;
  for (guint i = 0; i < a->len; i++) { sent += cluster_file_send(h, worker, &g_array_index(a, CFile, i), NULL); }
  cfiles_free(a);
  g_message("hub: %u files to %s (MASTER.SCP, good calls, patt3ch.lst, the own dictionary's days)", sent, worker);
}

/* every minute (main loop): what changed, to every worker */
static void cluster_files_tick(Hd *h) {
  if (!h->hub) { return; }
  const gboolean first = !h->cf_sent;           /* the hub's start: what there is, no link yet */
  if (first) { h->cf_sent = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free); }
  GArray *a = cluster_files(h);
  for (guint i = 0; i < a->len; i++) {
    const CFile *f = &g_array_index(a, CFile, i);
    char *now = NULL;
    if (f->path) {
      GStatBuf st;
      if (g_stat(f->path, &st) != 0) { continue; }
      now = g_strdup_printf("%" G_GINT64_FORMAT " %" G_GINT64_FORMAT, (gint64)st.st_mtime, (gint64)st.st_size);
    } else {
      char *t = good_union(h);
      now = g_compute_checksum_for_string(G_CHECKSUM_SHA256, t, -1);
      g_free(t);
    }
    const char *was = g_hash_table_lookup(h->cf_sent, f->name);
    if (first) {
      g_hash_table_insert(h->cf_sent, g_strdup(f->name), now);
      continue;
    }
    if (!was || strcmp(was, now) != 0) {         /* new (a day's file) or changed */
      char *stamp = NULL;
      if (cluster_file_send(h, NULL, f, &stamp)) { g_message("hub: %s changed — sent to the workers", f->name); }
      g_hash_table_insert(h->cf_sent, g_strdup(f->name), stamp ? stamp : g_strdup(now));
    }
    g_free(now);
  }
  cfiles_free(a);
}

/* a worker: a file of its hub's, taken on the main loop */
typedef struct { Hd *h; char *name; GBytes *data; } CFileIn;

static void cfile_in_free(gpointer p) {
  CFileIn *c = p;
  g_free(c->name);
  g_bytes_unref(c->data);
  g_free(c);
}

static gboolean put_file(const char *path, const void *data, gsize n) {
  char *dir = g_path_get_dirname(path);
  g_mkdir_with_parents(dir, 0755);
  g_free(dir);
  GError *e = NULL;
  if (!g_file_set_contents(path, data, (gssize)n, &e)) {
    g_warning("hub's file: %s", e->message);
    g_error_free(e);
    return FALSE;
  }
  return TRUE;
}

static gboolean cluster_file_apply(gpointer p) {
  CFileIn *c = p;
  Hd *h = c->h;
  gsize n = 0;
  const char *data = g_bytes_get_data(c->data, &n);
  GError *e = NULL;
  if (strcmp(c->name, "master.scp") == 0) {
    char *path = g_build_filename(g_get_user_config_dir(), "ionospotter", "master.scp", NULL);
    if (n >= 1000 && put_file(path, data, n)) {
      if (!h->cf_scp && h->scp) { skim_scp_updater_stop(h->scp); }   /* the hub's is the cluster's */
      if (skim_callsign_dict_load(path, &e)) {
        g_message("MASTER.SCP: the hub's (%u calls loaded)%s", (guint)skim_callsign_dict_size(),
                  h->cf_scp ? "" : " — its own updates off, the hub sends a new one");
      } else {
        g_warning("MASTER.SCP: the hub's not loaded: %s", e->message);
        g_clear_error(&e);
      }
      h->cf_scp = TRUE;
    }
    g_free(path);
  } else if (strcmp(c->name, "good-calls") == 0) {
    char *text = g_strndup(data, n);
    GPtrArray *all = good_file_calls(text);
    h->good_list_n = all->len;
    h->good_file_n = 0;
    g_ptr_array_add(all, NULL);
    const guint k = skim_callsign_dict_set_extra((const char *const *)all->pdata);
    g_message("good calls: the hub's, %u (%u added to MASTER.SCP)", all->len - 1, k);
    g_ptr_array_unref(all);
    g_free(text);
  } else if (strcmp(c->name, "patt3ch.lst") == 0) {
    char *path = g_build_filename(g_get_user_state_dir(), "ionospotter", "patt3ch.lst", NULL);
    if (skim_hd_patt3ch_looks_right(data, n) && put_file(path, data, n)) {
      if (skim_gated_load_patterns(path, &e)) {
        g_message("patt3ch.lst: the hub's, %u call patterns%s", skim_gated_patterns(),
                  h->cf_patt ? "" : " — its own fetch off, the hub sends a new one");
        h->cf_patt = TRUE;
      } else {
        g_message("patt3ch.lst: %s", e->message);
        g_clear_error(&e);
      }
    }
    g_free(path);
  } else if (g_str_has_prefix(c->name, "own-calls/") && skim_own_day_name_ok(c->name + 10) && h->own && h->own_dir) {
    char *path = g_build_filename(h->own_dir, c->name + 10, NULL);
    if (put_file(path, data, n)) { skim_own_load_file(h->own, path); }   /* added to its own */
    g_free(path);
  } else {
    g_message("hub's file %s: not known here — left", c->name);
  }
  return G_SOURCE_REMOVE;
}

/* the source's thread: on to the main loop */
static void cluster_file_in(const char *name, const guint8 *data, gsize len, gpointer user) {
  CFileIn *c = g_new0(CFileIn, 1);
  c->h = user;
  c->name = g_strdup(name);
  c->data = g_bytes_new(data, len);
  g_idle_add_full(G_PRIORITY_DEFAULT, cluster_file_apply, c, cfile_in_free);
}

static char *good_json(Hd *h) {
  return g_strdup_printf("{\"list\":%u,\"file\":%u,\"dict\":%u,\"on\":%s}", h->good_list_n, h->good_file_n,
                         skim_callsign_dict_size(), h->cfg.good_on ? "true" : "false");
}

/* GET /api/goodcalls (managers): how many from the list, the file, and the
 * dictionary's size with them; ?text=1 the file itself (the setup's export:
 * {"text": "…"}, "" when there is none) */
static char *web_goodcalls(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                           gpointer user) {
  (void)who; (void)st; (void)type;
  if (q && g_hash_table_lookup(q, "text")) {
    char *p = good_file(), *text = NULL;
    g_file_get_contents(p, &text, NULL, NULL);
    char *j = skim_json_str(text && g_utf8_validate(text, -1, NULL) ? text : "");
    char *b = g_strdup_printf("{\"text\":\"%s\"}", j);
    g_free(j);
    g_free(text);
    g_free(p);
    return b;
  }
  return good_json(user);
}

/* POST /api/goodcalls: text=… the file's new contents (at once, no
 * restart), or remove=1 */
static char *web_goodcalls_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  const char *text = g_hash_table_lookup(form, "text");
  char *p = good_file();
  char *err = NULL;
  if (g_hash_table_lookup(form, "remove")) {
    g_unlink(p);
    g_message("good calls: %s removed on the web page", p);
  } else if (!text) {
    err = g_strdup("no text");
  } else if (strlen(text) > 1024 * 1024) {  /* web.c's BODY_MAX: the form never brings more */
    err = g_strdup("larger than 1 MB");
  } else {
    GPtrArray *c = good_file_calls(text);
    const guint n = c->len;
    g_ptr_array_unref(c);
    GError *e = NULL;
    char *dir = g_path_get_dirname(p);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);
    if (!n) {
      err = g_strdup("no callsign in it (a call a line, as MASTER.SCP)");
    } else if (!g_file_set_contents(p, text, -1, &e)) {
      err = g_strdup(e->message);
      g_error_free(e);
    } else {
      g_message("good calls: %s written on the web page (%u calls)", p, n);
    }
  }
  g_free(p);
  if (err) {
    *st = SOUP_STATUS_BAD_REQUEST;
    char *j = skim_json_str(err), *b = g_strdup_printf("{\"error\":\"%s\"}", j);
    g_free(j);
    g_free(err);
    return b;
  }
  good_apply(h);
  cluster_files_tick(h);                         /* a hub: its workers take them at once */
  return good_json(h);
}

/* POST /api/aprsis (managers): pass=NNNNN — the APRS-IS passcode, checked
 * against the running config's login call ([aprsis] call, else [feed] call
 * + -10), kept in <state>/ionospotter/aprsis.pass (0600), never in the
 * config (its text goes into analysis.db and the datalog); remove=1 forgets
 * it. The igate starts again at once. Answers {"call", "pass"} or {"error"}. */
static char *web_aprsis_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  char *call = skim_hd_config_aprsis_call(&h->cfg), *p = skim_hd_config_aprsis_pass_path(), *err = NULL;
  const char *pass = g_hash_table_lookup(form, "pass");
  char *pw = pass ? g_strstrip(g_strdup(pass)) : NULL;
  if (g_hash_table_lookup(form, "remove")) {
    g_unlink(p);
    g_message("aprs-is: the passcode forgotten on the web page");
  } else if (!call) {
    err = g_strdup("no call to check it against: set [feed] call (or APRS-IS's own call) and Save first");
  } else if (!pw || !*pw) {
    err = g_strdup("no passcode");
  } else if (!aprs_pass_ok(call, pw)) {
    char base[16];
    g_strlcpy(base, call, sizeof base);
    base[strcspn(base, "-")] = 0;
    err = g_strdup_printf("this passcode is not %s's — it is a checksum of the call without its SSID", base);
  } else {
    char *dir = g_path_get_dirname(p);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    char *line = g_strdup_printf("%s\n", pw);
    GError *e = NULL;
    if (!g_file_set_contents_full(p, line, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, &e)) {
      err = g_strdup(e->message);
      g_error_free(e);
    } else {
      g_message("aprs-is: the passcode for %s set on the web page", call);
    }
    g_free(line);
  }
  g_free(pw);
  g_free(p);
  if (err) {
    g_free(call);
    *st = SOUP_STATUS_BAD_REQUEST;
    char *j = skim_json_str(err), *b = g_strdup_printf("{\"error\":\"%s\"}", j);
    g_free(j);
    g_free(err);
    return b;
  }
  igate_start(h);
  char *jc = skim_json_str(call ? call : "");
  char *b = g_strdup_printf("{\"call\":\"%s\",\"pass\":\"%s\"}", jc, aprs_pass_state(call));
  g_free(jc);
  g_free(call);
  return b;
}

/* POST /api/ohfd_org (managers): ohfd.org's ownership token — token= (8–128
 * printable characters, no space) kept in <state>/ionospotter/ohfd_org.token
 * (0600), never in the config, never sent back; remove=1 forgets it. The
 * igate starts again with it. */
static char *web_ohfd_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  char *p = skim_hd_config_ohfd_token_path(), *err = NULL;
  const char *tok = g_hash_table_lookup(form, "token");
  char *t = tok ? g_strstrip(g_strdup(tok)) : NULL;
  gboolean plain = t && strlen(t) >= 8 && strlen(t) <= 128;
  for (const char *x = t; plain && *x; x++) { plain = *x > 0x20 && *x < 0x7f; }
  if (g_hash_table_lookup(form, "remove")) {
    g_unlink(p);
    g_message("ohfd.org: the token forgotten on the web page");
  } else if (!plain) {
    err = g_strdup("a token is 8 to 128 characters — letters, digits, punctuation, no spaces");
  } else {
    char *dir = g_path_get_dirname(p);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    char *line = g_strdup_printf("%s\n", t);
    GError *e = NULL;
    if (!g_file_set_contents_full(p, line, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, &e)) {
      err = g_strdup(e->message);
      g_error_free(e);
    } else {
      g_message("ohfd.org: the token set on the web page");
    }
    memset(line, 0, strlen(line));
    g_free(line);
  }
  if (t) { memset(t, 0, strlen(t)); }
  g_free(t);
  g_free(p);
  if (err) {
    *st = SOUP_STATUS_BAD_REQUEST;
    char *j = skim_json_str(err), *b = g_strdup_printf("{\"error\":\"%s\"}", j);
    g_free(j);
    g_free(err);
    return b;
  }
  igate_start(h);
  char *ot = ohfd_token_read();
  char *b = g_strdup_printf("{\"token\":\"%s\"}", ot ? "set" : "none");
  if (ot) { memset(ot, 0, strlen(ot)); }
  g_free(ot);
  return b;
}

/* GET /api/inbox?after=ID&limit=N (inbox.h): the messages to the station,
 * newest first — web.c lets only the LAN and the manager ask; a saved OHF
 * file's path for the manager alone */
static char *web_inbox(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)type;
  Hd *h = user;
  if (who == SKIM_HD_WEB_PUBLIC) {                 /* web.c refuses it before; never from outside */
    *st = SOUP_STATUS_FORBIDDEN;
    return g_strdup("{\"error\":\"the station's messages are for the local network and the manager only\"}");
  }
  if (!h->inbox) {
    char *w = skim_json_str(h->inbox_why ? h->inbox_why : "[inbox] enabled is off");
    char *b = g_strdup_printf("{\"off\":true,\"why\":\"%s\",\"calls\":[],\"n\":0,\"last\":0,\"msgs\":[]}", w);
    g_free(w);
    return b;
  }
  const char *a = q ? g_hash_table_lookup(q, "after") : NULL;
  const char *l = q ? g_hash_table_lookup(q, "limit") : NULL;
  guint64 limit = l ? g_ascii_strtoull(l, NULL, 10) : 200;
  if (!limit || limit > SKIM_HD_INBOX_MAX) { limit = SKIM_HD_INBOX_MAX; }
  return skim_hd_inbox_json(h->inbox, a ? g_ascii_strtoull(a, NULL, 10) : 0, (guint)limit, who == SKIM_HD_WEB_MANAGER);
}

/* POST /api/inbox (the manager's): delete=<id> one message, clear=1 all */
static char *web_inbox_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  const char *d = g_hash_table_lookup(form, "delete");
  const gboolean all = g_hash_table_lookup(form, "clear") != NULL;
  const guint64 id = d ? g_ascii_strtoull(d, NULL, 10) : 0;
  if (!h->inbox || (!all && !id)) {
    *st = SOUP_STATUS_BAD_REQUEST;
    return g_strdup(!h->inbox ? "{\"error\":\"the inbox is off\"}" : "{\"error\":\"delete=<id> or clear=1\"}");
  }
  const gboolean any = skim_hd_inbox_delete(h->inbox, all ? 0 : id);
  if (any) { g_message("inbox: %s on the web page", all ? "every message deleted" : "a message deleted"); }
  char *sj = skim_hd_inbox_status_json(h->inbox);
  char *b = g_strdup_printf("{\"deleted\":%s,\"inbox\":%s}", any ? "true" : "false", sj);
  g_free(sj);
  return b;
}

/* ---- sharing on an IonoSpotter Panorama: the question (pano_ask.h) ---------------- */

static char *pano_path(void) {
  return g_build_filename(g_get_user_state_dir(), "ionospotter", "panorama.ini", NULL);
}

typedef struct { Hd *h; SkimUpSpot s[3]; guint n; } PanoSample;
static gboolean pano_sample_spot(const SkimHdSpot *s, gpointer user) {
  PanoSample *p = user;
  const guint mb = skim_hd_mode_bit(s->mode);
  if (s->src[0] || (mb && !(p->h->cfg.route[SKIM_HD_TO_SERVER] & mb))) { return TRUE; }   /* this receiver's, a mode that would go */
  uplink_spot_of(s, &p->s[p->n]);
  return ++p->n < G_N_ELEMENTS(p->s);
}

/* GET /api/panorama (the manager's): is this station shared, was the manager
 * asked, may the page ask now — and what would go out, message by message,
 * built by the uplink's own code from what this station is and heard. Asks
 * nobody: nothing leaves this PC before the manager says so. */
static char *web_panorama(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)q; (void)who; (void)st; (void)type;
  Hd *h = user;
  const SkimHdConfig *c = &h->cfg;
  /* not asked: a worker (its hub's to say), no call yet (the guide asks), an
   * address there already (shared once, turned off since: an answer), a
   * development build (the Panorama takes releases) and the synthetic source
   * — but for the gates */
  const gboolean real = !synthetic_mute(c) && (!SKIMMER_BUILD[0] || g_getenv("SKIM_MOCK_OUT"));
  gboolean last = FALSE;
  const gboolean due = skim_pano_ask_due(&h->pano, g_get_real_time() / G_USEC_PER_SEC, &last);
  const gboolean ask = due && real && !c->server_on && !c->server_url_given && c->feed_call && c->feed_call[0] &&
                       c->source != SKIM_HD_SOURCE_HUB;
  const char *w = skim_pano_ask_word(&h->pano);
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"on\":%s,\"answer\":%s%s%s,\"ask\":%s,\"last\":%s,\"again_days\":%d,\"users\":%u,\"sample\":[",
                         c->server_on ? "true" : "false", w ? "\"" : "", w ? w : "null", w ? "\"" : "",
                         ask ? "true" : "false", ask && last ? "true" : "false", SKIM_PANO_AGAIN_S / 86400, c->access_users);
  if (c->feed_call && c->feed_call[0] && c->source != SKIM_HD_SOURCE_HUB && !synthetic_mute(c)) {
    GPtrArray *m = g_ptr_array_new_with_free_func(g_free);
    SkimUpHello hi = { .proto = SKIM_UP_PROTO, .wf = c->server_on ? c->server_waterfall : TRUE,
                       .users = c->access_users, .per_ip = c->access_per_ip, .stats = TRUE, .time = c->time };
    g_strlcpy(hi.call, c->feed_call, sizeof(hi.call));
    g_strlcpy(hi.version, SKIMMER_VERSION, sizeof(hi.version));
    g_strlcpy(hi.build, SKIMMER_BUILD, sizeof(hi.build));
    g_strlcpy(hi.loc, c->locator, 5);
    g_strlcpy(hi.name, c->server_name ? c->server_name : hi.loc, 41);
    g_strlcpy(hi.sess, "(random)", sizeof(hi.sess));                /* made for the connection */
    g_strlcpy(hi.pk, "(public key)", sizeof(hi.pk));
    g_strlcpy(hi.sig, "(signature)", sizeof(hi.sig));
    g_ptr_array_add(m, skim_up_hello_json(&hi));
    GPtrArray *on = uplink_on(h), *bands = uplink_band_msgs(h);
    g_ptr_array_add(m, skim_uplink_state_json((const char *const *)on->pdata));
    for (guint i = 0; i + 1 < bands->len; i++) { g_ptr_array_add(m, g_strdup(bands->pdata[i])); }
    g_ptr_array_free(on, TRUE);
    g_ptr_array_free(bands, TRUE);
    PanoSample p = { .h = h };
    skim_hd_spotlog_foreach_newest(h->spot_log, pano_sample_spot, &p);
    for (guint i = 0; i < p.n; i++) {                 /* the oldest first, as they go */
      SkimUpSpot *u = &p.s[p.n - 1 - i];
      u->s = i + 1;
      g_ptr_array_add(m, skim_up_spot_json(u));
    }
    for (guint i = 0; i < m->len; i++) {
      char *e = skim_json_str(m->pdata[i]);
      g_string_append_printf(o, "%s\"%s\"", i ? "," : "", e);
      g_free(e);
    }
    g_ptr_array_free(m, TRUE);
  }
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

/* POST /api/panorama answer=later|no (the manager's). "Share" is no answer
 * here: it is [server] in the config, saved as any other setting. */
static char *web_panorama_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  SkimPanoAsk a = h->pano;
  if (!skim_pano_ask_answer(&a, g_hash_table_lookup(form, "answer"), g_get_real_time() / G_USEC_PER_SEC)) {
    return json_error(st, 400, "answer: later or no");
  }
  char *path = pano_path();
  GError *e = NULL;
  const gboolean ok = skim_pano_ask_save(&a, path, &e);
  g_free(path);
  if (!ok) {
    char *b = json_error(st, 500, e->message);
    g_error_free(e);
    return b;
  }
  h->pano = a;
  return g_strdup_printf("{\"answer\":\"%s\"}", skim_pano_ask_word(&a));
}

/* POST /api/deepcw: fetch the model (once at a time; a model already in
 * place is not fetched again). The answer says what is going on. */
static char *web_deepcw(GHashTable *form, guint *st, gpointer user) {
  (void)form; (void)st;
  Hd *h = user;
  g_mutex_lock(&h->dcw_lock);
  const gboolean start = !h->dcw_model_ok && g_strcmp0(h->dcw_state, "running") != 0;
  if (start) {
    h->dcw_state = "running";
    h->dcw_got = h->dcw_total = 0;
    g_clear_pointer(&h->dcw_err, g_free);
  }
  char *body = g_strdup_printf("{\"ok\":true,\"state\":\"%s\"}",
                               h->dcw_model_ok ? "done" : h->dcw_state);
  g_mutex_unlock(&h->dcw_lock);
  if (start) {
    g_message("deepcw: fetching the model (commit %.7s) into %s, asked for on the web page",
              SKIM_DEEPCW_COMMIT, h->dcw_model);
    if (h->dcw_thread) { g_thread_join(h->dcw_thread); }
    h->dcw_thread = g_thread_new("deepcw-fetch", dcw_fetch_thread, h);
  }
  return body;
}

/* ---- the radios on the LAN ------------------------------------------------------ */

/* One line per radio a broadcast finds, each starting with prefix; "" when
 * none answered. */
static char *radios_lines(const char *prefix) {
  GArray *found = skim_iq_source_hpsdr_discover();
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < found->len; i++) {
    const SkimHpsdrFound *f = &g_array_index(found, SkimHpsdrFound, i);
    const guint8 *m = f->info.mac;
    if (f->info.share) {                         /* docs/SHARE.md */
      const guint8 *v = f->info.share_version;
      g_string_append_printf(o, "%s%-15s  IonoSpotter %u.%u.%u sharing its IQ (HPSDR P1), %u band%s, "
                             "%u of %u clients%s%s\n", prefix, f->host, v[0], v[1], v[2],
                             f->info.share_bands, f->info.share_bands == 1 ? "" : "s",
                             f->info.share_clients, f->info.share_max,
                             f->info.busy ? ", no room" : "",
                             f->info.share_own ? " — this IonoSpotter's own" : "");
      continue;
    }
    g_string_append_printf(o, "%s%-15s  %s, %u RX, %s, mac %02x:%02x:%02x:%02x:%02x:%02x\n",
                           prefix, f->host, f->info.name[0] ? f->info.name : "HPSDR",
                           f->info.nrx, f->info.busy ? "busy (another client streams from it)" : "idle",
                           m[0], m[1], m[2], m[3], m[4], m[5]);
  }
  g_array_unref(found);
  return g_string_free(o, FALSE);
}

/* GET /api/radios (managers): the Red Pitayas a broadcast finds on the LAN
 * (1 s on the main loop, as the LAN search) — Settings → Radio → Find. */
static char *web_radios(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)q; (void)who; (void)st; (void)type; (void)user;
  GArray *found = skim_iq_source_hpsdr_discover();
  GString *o = g_string_new("{\"radios\":[");
  for (guint i = 0; i < found->len; i++) {
    const SkimHpsdrFound *f = &g_array_index(found, SkimHpsdrFound, i);
    const guint8 *m = f->info.mac;
    g_string_append_printf(o, "%s{\"host\":\"%s\",\"name\":\"", i ? "," : "", f->host);
    skim_json_append(o, f->info.name[0] ? f->info.name : "HPSDR");
    g_string_append_printf(o, "\",\"nrx\":%u,\"busy\":%s,\"mac\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"agent\":%s",
                           f->info.nrx, f->info.busy ? "true" : "false", m[0], m[1], m[2], m[3], m[4], m[5],
                           f->info.agent ? "true" : "false");
    if (f->info.share) {                         /* an IonoSpotter sharing its IQ */
      const guint8 *v = f->info.share_version;
      g_string_append_printf(o, ",\"share\":true,\"share_version\":\"%u.%u.%u\",\"clients\":%u,"
                             "\"clients_max\":%u,\"bands\":%u,\"own\":%s", v[0], v[1], v[2],
                             f->info.share_clients, f->info.share_max, f->info.share_bands,
                             f->info.share_own ? "true" : "false");
    }
    if (f->info.agent) {
      g_string_append_printf(o, ",\"agent_version\":\"%u.%u\",\"inst\":%u,\"peer\":\"%s\",\"slots\":%u",
                             f->info.agent_major, f->info.agent_minor, f->info.agent_inst, f->info.agent_peer,
                             f->info.agent_slots);
      /* the agent's board (0.10: the Zynq's id + EEPROM + image) — the setup
       * guide takes it as found; a stock receiver's reply cannot tell */
      if (f->info.agent_board > 0 && f->info.agent_board < SK_BOARD_N) {
        g_string_append_printf(o, ",\"board\":\"%s\"", sk_boards[f->info.agent_board].key);
      }
    }
    g_string_append_c(o, '}');
  }
  g_array_unref(found);
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

/* --find-radios */
/* --- the Red Pitaya over SSH (rp_manage.h) ------------------------------------- */

/* The board rp_manage talks to: the first [radio] host that is an address
 * (not auto) — eth0's IP of the managed board. */
static const char *rp_default_host(const SkimHdConfig *c) {
  for (char **p = c->hosts; p && *p; p++) {
    if (strcmp(*p, SKIM_HD_HOST_AUTO) != 0) { return *p; }
  }
  return NULL;
}

/* The board's addresses this spotter streams from: NULL-terminated. */
static void rp_ours(Hd *h, const char *out[3]) {
  guint n = 0;
  if (h->src_st.streaming && h->src_st.host[0]) { out[n++] = h->src_st.host; }
  if (h->src_st.host_b[0]) { out[n++] = h->src_st.host_b; }
  out[n] = NULL;
}

/* [rp] auto_update: the board runs an agent older than the one this build
 * carries — IonoSpotter was upgraded since — so it is brought up by the same
 * Install the page has, which refuses by itself what needs a person
 * (rp_manage.c may_update). The board's streams stop for about a minute, so
 * only when a gap is there anyway or expected: in the first RP_UPD_FRESH_S
 * after a start (the upgrade's own restart) or in the hour updates install
 * at; not while somebody listens on Fast RX; tried again after
 * RP_UPD_AGAIN_S when it was refused. */
#define RP_UPD_WAIT_S   20              /* let the stream begin: it is ours then */
#define RP_UPD_FRESH_S  900
#define RP_UPD_AGAIN_S  300
static void rp_update_tick(Hd *h) {
  if (!h->cfg.rp_auto_update || h->exit_code == EXIT_RESTART) { return; }
  const gint64 now = g_get_monotonic_time(), up = now - h->rp_up_us;
  const char *ws = g_getenv("SKIM_RP_UPD_WAIT_S");                             /* a gate's */
  if (up < (ws ? atoi(ws) : RP_UPD_WAIT_S) * G_USEC_PER_SEC) { return; }
  if (h->rp_upd_us && now - h->rp_upd_us < RP_UPD_AGAIN_S * G_USEC_PER_SEC) { return; }
  if (up > RP_UPD_FRESH_S * G_USEC_PER_SEC &&
      (guint)(g_get_real_time() / G_USEC_PER_SEC / 3600 % 24) != h->cfg.update_hour) { return; }
  if (h->fastrx && skim_hd_fastrx_busy(h->fastrx)) { return; }
  if (!skim_hd_rp_update_due(h->rp)) { return; }
  const char *ours[3];
  rp_ours(h, ours);
  const SkimHdRpArgs a = { .update = TRUE, .ours = ours };
  if (skim_hd_rp_start(h->rp, SKIM_HD_RP_INSTALL, &a, NULL, NULL, NULL)) {   /* busy: the next second */
    h->rp_upd_us = now;
    g_message("redpitaya: the board's agent is older than this version's %d.%d — updating it, the stream "
              "stops for about a minute ([rp] auto_update)", SK_AGENT_MAJOR, SK_AGENT_MINOR);
  }
}

/* The board's state once at start (key only — never a prompt), then the
 * agent's status every 10 s while it runs the board. */
static void rp_tick(Hd *h) {
  if (!h->rp) { return; }
  if (!h->rp_probed) {
    h->rp_probed = TRUE;
    h->rp_up_us = g_get_monotonic_time();
    char *key = g_build_filename(g_get_user_state_dir(), "ionospotter", "rp", "id_ed25519", NULL);
    if (g_file_test(key, G_FILE_TEST_EXISTS)) {
      skim_hd_rp_start(h->rp, SKIM_HD_RP_PROBE, NULL, NULL, NULL, NULL);
    }
    g_free(key);
    return;
  }
  ++h->rp_tick;
  {
    /* a probe found the board (another one than before): the source's
     * limits follow at its next start */
    char *k = skim_hd_rp_board_key(h->rp);
    if (k && g_strcmp0(k, h->rp_last_board) != 0) {
      g_free(h->rp_last_board);
      h->rp_last_board = k;
      if (!h->cfg.rp_board) { skim_iq_source_set_board(k); }   /* [rp] board stays the word */
      g_message("redpitaya: the board is a %s", sk_board_by_key(k)->name);
      char *m = skim_hd_config_board_misfit(&h->cfg, k);
      if (m) { g_warning("redpitaya: the config does not fit the %s: %s", sk_board_by_key(k)->name, m); }
      g_free(m);
    } else {
      g_free(k);
    }
  }
  rp_update_tick(h);
  if (h->rp_tick % 10 == 0 && skim_hd_rp_managed(h->rp)) {
    skim_hd_rp_start(h->rp, SKIM_HD_RP_STATUS, NULL, NULL, NULL, NULL);   /* busy: next time */
  } else if (h->rp_tick % 60 == 0 && !skim_hd_rp_managed(h->rp)) {
    /* not (yet) the agent's: a probe a minute while the key is there (an
     * install from elsewhere, a board that was rebooting) */
    char *key = g_build_filename(g_get_user_state_dir(), "ionospotter", "rp", "id_ed25519", NULL);
    if (g_file_test(key, G_FILE_TEST_EXISTS)) {
      skim_hd_rp_start(h->rp, SKIM_HD_RP_PROBE, NULL, NULL, NULL, NULL);
    }
    g_free(key);
  }
}

/* GET /api/redpitaya (managers): rp_manage's state. */
static char *web_redpitaya(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                           gpointer user) {
  (void)q; (void)who; (void)st; (void)type;
  Hd *h = user;
  return h->rp ? skim_hd_rp_json(h->rp) : g_strdup("{\"ssh\":false}");
}

static gboolean form_true(GHashTable *form, const char *k) {
  const char *v = g_hash_table_lookup(form, k);
  return v && (strcmp(v, "1") == 0 || strcmp(v, "true") == 0 || strcmp(v, "on") == 0);
}

static guint8 form_mask(GHashTable *form, const char *k) {
  const char *v = g_hash_table_lookup(form, k);
  return v ? (guint8)g_ascii_strtoull(v, NULL, 0) : 0;
}

/* POST /api/redpitaya (managers): action=connect (host, password — only
 * the first time) | probe | status | install (take_over, sel_a, sel_b, fpga,
 * second_ip, key_only, replace) | uninstall (take_over, replace) | sel (sel_a, sel_b, persist); any of them board=KEY
 * (in place of the probe's and [rp] board, docs/BOARDS.md). The job runs on;
 * GET /api/redpitaya follows it. */
/* GET /api/speedtest: this PC's connection (speedtest.h), managers only. */
static char *web_speedtest(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)q; (void)who; (void)st; (void)type;
  Hd *h = user;
  return skim_hd_speedtest_json(h->speedtest);
}
/* POST /api/speedtest: a test (M-Lab ndt7, ~25 s), one at a time */
static char *web_speedtest_post(GHashTable *form, guint *st, gpointer user) {
  (void)form;
  Hd *h = user;
  if (!skim_hd_speedtest_start(h->speedtest, 0)) { return json_error(st, 409, "a test is running"); }
  g_message("speedtest: measuring the connection with M-Lab's ndt7");
  return skim_hd_speedtest_json(h->speedtest);
}

/* GET /api/ppm: the clock against the RBN (ppm_rbn.h), managers only. */
static char *web_ppm(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)q; (void)who; (void)st; (void)type;
  Hd *h = user;
  return skim_ppm_rbn_json(h->ppm);
}
/* POST /api/ppm: action=start (minutes=2–30) | stop. The ppm in force: the
 * first radio's (host@ppm, else clock_ppm); the RBN login: [feed] call. */
static char *web_ppm_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  const char *a = g_hash_table_lookup(form, "action");
  if (g_strcmp0(a, "stop") == 0) {
    skim_ppm_rbn_stop(h->ppm);
    return skim_ppm_rbn_json(h->ppm);
  }
  if (g_strcmp0(a, "start") != 0) { return json_error(st, 400, "action: start or stop"); }
  const char *mn = g_hash_table_lookup(form, "minutes");
  const guint minutes = mn ? (guint)g_ascii_strtoull(mn, NULL, 10) : 10;
  const double now = h->cfg.host_ppm ? h->cfg.host_ppm[0] : h->cfg.ppm;
  GError *err = NULL;
  /* SKIM_PPM_RBN_HOST=host[:port]: a stand-in RBN (the gates) */
  char *rh = g_strdup(g_getenv("SKIM_PPM_RBN_HOST"));
  char *rc = rh ? strrchr(rh, ':') : NULL;
  guint16 rp_port = 0;
  if (rc) { *rc = '\0'; rp_port = (guint16)g_ascii_strtoull(rc + 1, NULL, 10); }
  const gboolean ok = skim_ppm_rbn_start(h->ppm, rh, rp_port, h->cfg.feed_call, minutes, now, &err);
  g_free(rh);
  if (!ok) {
    char *b = json_error(st, 409, err->message);
    g_error_free(err);
    return b;
  }
  g_message("ppm: measuring the clock against the RBN for %u min (now %.2f ppm)", CLAMP(minutes, 2u, 30u), now);
  return skim_ppm_rbn_json(h->ppm);
}

static char *web_redpitaya_post(GHashTable *form, guint *st, gpointer user) {
  Hd *h = user;
  if (!h->rp) { return json_error(st, SOUP_STATUS_NOT_FOUND, "no Red Pitaya management here"); }
  const char *action = g_hash_table_lookup(form, "action");
  static const struct { const char *name; SkimHdRpJob job; } acts[] = {
    { "connect", SKIM_HD_RP_CONNECT }, { "probe", SKIM_HD_RP_PROBE },
    { "status", SKIM_HD_RP_STATUS },   { "install", SKIM_HD_RP_INSTALL },
    { "uninstall", SKIM_HD_RP_UNINSTALL }, { "sel", SKIM_HD_RP_SEL },
  };
  int job = -1;
  for (guint i = 0; action && i < G_N_ELEMENTS(acts); i++) {
    if (strcmp(action, acts[i].name) == 0) { job = (int)acts[i].job; }
  }
  if (job < 0) { return json_error(st, SOUP_STATUS_BAD_REQUEST, "unknown action"); }
  /* this skimmer's own stream is no reason to refuse an install */
  const char *ours[3];
  rp_ours(h, ours);
  char *pw = g_hash_table_lookup(form, "password");
  SkimHdRpArgs a = {
    .host = g_hash_table_lookup(form, "host"),
    .password = pw && *pw ? pw : NULL,
    .take_over = form_true(form, "take_over"),
    .persist = form_true(form, "persist"),
    .sel_a = form_mask(form, "sel_a"),
    .sel_b = form_mask(form, "sel_b"),
    .sel_given = g_hash_table_contains(form, "sel_a") || g_hash_table_contains(form, "sel_b"),
    /* fpga=ionospotter | ionospotter-fast | stock: the bitstream to install; none = the card's */
    .fpga = !g_strcmp0(g_hash_table_lookup(form, "fpga"), "ionospotter") ? 1
            : !g_strcmp0(g_hash_table_lookup(form, "fpga"), "ionospotter-fast") ? 3
            : !g_strcmp0(g_hash_table_lookup(form, "fpga"), "stock") ? 2 : 0,
    /* second_ip=1|0, key_only=1|0: none = as the card has them; replace: rp_manage.h */
    .second_ip = !g_hash_table_contains(form, "second_ip") ? 0 : form_true(form, "second_ip") ? 1 : 2,
    .key_only = !g_hash_table_contains(form, "key_only") ? 0 : form_true(form, "key_only") ? 1 : 2,
    .replace = form_true(form, "replace"),
    .ours = ours,
    .board = g_hash_table_lookup(form, "board"),
  };
  GError *e = NULL;
  const gboolean ok = skim_hd_rp_start(h->rp, (SkimHdRpJob)job, &a, NULL, NULL, &e);
  if (pw) { memset(pw, 0, strlen(pw)); }      /* the job has its own copy */
  if (!ok) {
    char *body = json_error(st, SOUP_STATUS_CONFLICT, e->message);
    g_error_free(e);
    return body;
  }
  g_message("redpitaya: %s started from the web page", action);
  return g_strdup("{\"ok\":true}");
}

/* The board this spotter's Red Pitaya is (docs/BOARDS.md), as
 * status.json "rp_board" {key, name, from, adc_bits, adc_hz, f_max,
 * fs_dbm, fs_dbm_board, slots, fast, stock_rate_max, misfit} (null: not
 * known): its agent's word (the discovery), else [rp] board, else the
 * last probe (rp_manage), else what a probe found in an earlier run.
 * fs_dbm is the S-meter's scale in effect ([rp] fs_dbm over the
 * board's); misfit = why the config does not fit that board (null: it
 * does). Also "fs_dbm" for the page beside it, the board known or not. */
static void board_json(Hd *h, GString *json) {
  const SkBoard *b = NULL;
  const char *from = NULL;
  guint adc_bits = 0, adc_hz = 0;
  if (h->src_st.board_id) {
    b = sk_board((int)h->src_st.board_id);
    from = "agent";
    adc_bits = h->src_st.adc_bits;
    adc_hz = h->src_st.adc_hz;
  }
  if ((!b || b->id == SK_BOARD_UNKNOWN) && h->cfg.rp_board) {
    b = sk_board_by_key(h->cfg.rp_board);
    from = "config";
  }
  char *k = !b || b->id == SK_BOARD_UNKNOWN ? (h->rp ? skim_hd_rp_board_key(h->rp) : NULL) : NULL;
  if (k) {
    b = sk_board_by_key(k);
    from = "probe";
  } else if ((!b || b->id == SK_BOARD_UNKNOWN) && h->rp_last_board) {
    b = sk_board_by_key(h->rp_last_board);
    from = "last";
  }
  g_free(k);
  const gboolean known = b && b->id != SK_BOARD_UNKNOWN;
  const double fs_use = !isnan(h->cfg.rp_fs_dbm) ? h->cfg.rp_fs_dbm : known ? b->fs_dbm
                        : sk_boards[SK_BOARD_122_16].fs_dbm;
  char fs[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(fs, sizeof(fs), "%.1f", fs_use);
  g_string_append_printf(json, ",\"fs_dbm\":%s", fs);
  if (!known) {
    g_string_append(json, ",\"rp_board\":null");
    return;
  }
  char fsb[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(fsb, sizeof(fsb), "%.1f", b->fs_dbm);
  if (!adc_hz) { adc_hz = b->adc_hz; }
  if (!adc_bits) { adc_bits = (guint)b->adc_bits; }
  g_string_append_printf(json,
                         ",\"rp_board\":{\"key\":\"%s\",\"name\":\"%s\",\"from\":\"%s\",\"adc_bits\":%u,"
                         "\"adc_hz\":%u,\"f_max\":%u,\"fs_dbm\":%s,\"fs_dbm_board\":%s,\"slots\":%d,"
                         "\"fast\":%d,\"stock_rate_max\":%u,\"misfit\":",
                         b->key, b->name, from, adc_bits, adc_hz, adc_hz / 2, fs, fsb, b->slots, b->fast,
                         b->stock_rate_max);
  char *m = skim_hd_config_board_misfit(&h->cfg, b->key);
  if (m) {
    skim_json_append(json, m);
  } else {
    g_string_append(json, "null");
  }
  g_free(m);
  g_string_append_c(json, '}');
}

static gboolean cli_job_over, cli_job_ok;

static void cli_job_done(SkimHdRp *rp, SkimHdRpJob job, gboolean ok, gpointer loop) {
  (void)rp; (void)job;
  cli_job_over = TRUE;
  cli_job_ok = ok;
  g_main_loop_quit(loop);
}

static gboolean cli_job(SkimHdRp *rp, SkimHdRpJob job, const SkimHdRpArgs *a) {
  GMainLoop *loop = g_main_loop_new(NULL, FALSE);
  GError *e = NULL;
  cli_job_over = FALSE;
  if (!skim_hd_rp_start(rp, job, a, cli_job_done, loop, &e)) {
    g_printerr("redpitaya: %s\n", e->message);
    g_error_free(e);
    g_main_loop_unref(loop);
    return FALSE;
  }
  g_main_loop_run(loop);
  g_main_loop_unref(loop);
  return cli_job_ok;
}

/* A password from the terminal, not echoed (NULL: no terminal). */
static char *read_password(const char *prompt) {
  FILE *tty = fopen("/dev/tty", "r+");
  if (!tty) { return NULL; }
  struct termios old, quiet;
  const int fd = fileno(tty);
  const gboolean term = tcgetattr(fd, &old) == 0;
  if (term) {
    quiet = old;
    quiet.c_lflag &= ~(tcflag_t)ECHO;
    tcsetattr(fd, TCSAFLUSH, &quiet);
  }
  fputs(prompt, tty);
  fflush(tty);
  char buf[256];
  char *got = fgets(buf, sizeof(buf), tty) ? g_strdup(g_strchomp(buf)) : NULL;
  memset(buf, 0, sizeof(buf));
  if (term) { tcsetattr(fd, TCSAFLUSH, &old); }
  fputs("\n", tty);
  fclose(tty);
  return got;
}

/* --redpitaya CMD [HOST]: the same jobs as the web page, in the foreground. */
static int redpitaya_cli(const char *cmd, const char *host, const SkimHdConfig *c,
                         gboolean take_over, const char *board, const char *opts) {
  static const struct { const char *name; SkimHdRpJob job; } acts[] = {
    { "connect", SKIM_HD_RP_CONNECT }, { "probe", SKIM_HD_RP_PROBE },
    { "status", SKIM_HD_RP_STATUS },   { "install", SKIM_HD_RP_INSTALL },
    { "uninstall", SKIM_HD_RP_UNINSTALL }, { "install-fpga", SKIM_HD_RP_INSTALL },
    { "install-fpga-fast", SKIM_HD_RP_INSTALL }, { "install-stock", SKIM_HD_RP_INSTALL },
  };
  int job = -1;
  for (guint i = 0; i < G_N_ELEMENTS(acts); i++) {
    if (strcmp(cmd, acts[i].name) == 0) { job = (int)acts[i].job; }
  }
  /* install keeps the card's bitstream; install-fpga the skimmer's own for
   * the board, install-stock the board's own receiver (Pavel's on the
   * 122-16; docs/FPGA.md, BOARDS.md) */
  const gint fpga = !strcmp(cmd, "install-fpga") ? 1 : !strcmp(cmd, "install-fpga-fast") ? 3
                  : !strcmp(cmd, "install-stock") ? 2 : 0;
  if (job < 0) {
    g_printerr("--redpitaya: connect, probe, status, install, install-fpga, install-fpga-fast, install-stock or uninstall\n");
    return EXIT_CONFIG;
  }
  /* --board-options: what the page's boxes at Install say */
  SkimHdRpArgs o = { 0 };
  char **ol = g_strsplit(opts ? opts : "", ",", -1);
  for (char **w = ol; *w; w++) {
    const char *k = g_strstrip(*w);
    if (!*k) { continue; }
    if (!strcmp(k, "one-ip")) { o.second_ip = 2; }
    else if (!strcmp(k, "two-ips")) { o.second_ip = 1; }
    else if (!strcmp(k, "key-only")) { o.key_only = 1; }
    else if (!strcmp(k, "password")) { o.key_only = 2; }
    else if (!strcmp(k, "replace-start")) { o.replace = TRUE; }
    else {
      g_printerr("--board-options: one-ip, two-ips, key-only, password, replace-start — not \"%s\"\n", k);
      g_strfreev(ol);
      return EXIT_CONFIG;
    }
  }
  g_strfreev(ol);
  if (!host) { host = rp_default_host(c); }
  if (!host) {
    g_printerr("--redpitaya: which board? (HOST after the options, or [radio] host)\n");
    return EXIT_CONFIG;
  }
  char *state = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
  SkimHdRp *rp = skim_hd_rp_new(state, NULL, host);
  g_free(state);
  if (c && c->rp_board) { skim_hd_rp_set_board(rp, c->rp_board); }   /* --board still wins */
  SkimHdRpArgs a = { .host = host, .take_over = take_over, .board = board };
  /* every job needs the key working: connect (with its probe) first */
  gboolean ok = cli_job(rp, SKIM_HD_RP_CONNECT, &a);
  char *st = skim_hd_rp_json(rp);
  const gboolean need = !ok && strstr(st, "\"need_password\":true") != NULL;
  g_free(st);
  if (need) {
    char *prompt = g_strdup_printf("root password of %s (typed once, never stored): ", host);
    char *pw = read_password(prompt);
    g_free(prompt);
    if (pw) {
      a.password = pw;
      ok = cli_job(rp, SKIM_HD_RP_CONNECT, &a);
      memset(pw, 0, strlen(pw));
      g_free(pw);
      a.password = NULL;
    }
  }
  if (ok && job != SKIM_HD_RP_CONNECT && job != SKIM_HD_RP_PROBE) {
    /* install: the card's inputs kept; the bitstream the board's (install-fpga) */
    const SkimHdRpArgs b = { .take_over = take_over, .fpga = fpga, .board = board, .second_ip = o.second_ip,
                             .key_only = o.key_only, .replace = o.replace };
    ok = cli_job(rp, (SkimHdRpJob)job, &b);
  }
  char *j = skim_hd_rp_json(rp);
  printf("%s\n", j);
  g_free(j);
  skim_hd_rp_free(rp);
  return ok ? 0 : 1;
}

static int find_radios_cli(void) {
  char *l = radios_lines("  ");
  if (l[0]) {
    printf("Red Pitayas (HPSDR P1) on this LAN:\n%s"
           "[radio] host=auto takes the first idle board (an IonoSpotter sharing its IQ\n"
           "only by its address); to pin one, put its address there (host=ADDRESS, or\n"
           "ADDRESS@ppm with its clock correction).\n", l);
  } else {
    printf("No Red Pitaya answered a discovery broadcast (UDP port %u) within 1 s.\n"
           "Is it on, on this LAN, and running sdr_receiver_hpsdr? A radio on another\n"
           "subnet is not reached by a broadcast: name it in [radio] host=ADDRESS.\n",
           SKIM_HPSDR_DEFAULT_PORT);
  }
  g_free(l);
  return 0;
}

/* --fetch-deepcw-model: the same, in the foreground. */
static void cli_progress(guint64 got, guint64 total, gpointer user) {
  guint *last = user;
  const guint pct = total ? (guint)(100 * got / total) : 0;
  if (pct / 10 != *last / 10) {
    g_printerr("  %3u %%  (%.1f of %.1f MB)\n", pct, got / 1e6, total / 1e6);
    *last = pct;
  }
}

static int fetch_model_cli(void) {
  char *model = skim_decode_deepcw_model_path();
  GError *err = NULL;
  int rc = 0;
  if (skim_deepcw_model_check(model, NULL)) {
    printf("%s is the pinned DeepCW model (commit %.7s) — nothing to fetch\n", model,
           SKIM_DEEPCW_COMMIT);
  } else {
    char *base = skim_deepcw_env_base_url();
    char *ca = skim_scp_env_ca_path();
    guint last = 0;
    const SkimDeepcwFetch f = {
      .model_path = model, .base_url = base, .ca_path = ca, .progress = cli_progress,
      .user = &last,
    };
    g_printerr("DeepCW model by e04 (AGPL-3.0-only), commit %.7s of %s\n  into %s\n",
               SKIM_DEEPCW_COMMIT, base ? base : SKIM_DEEPCW_UPSTREAM, model);
    if (skim_deepcw_model_fetch(&f, &err)) {
      printf("%s installed (sha256 %.8s…, LICENSE and NOTICE beside it)\n", model,
             SKIM_DEEPCW_MODEL_SHA);
    } else {
      g_printerr("fetch failed: %s\n", err->message);
      g_clear_error(&err);
      rc = 1;
    }
    g_free(base);
    g_free(ca);
  }
  g_free(model);
  return rc;
}

/* ---- the instances on the LAN (headless/discovery.h) ---------------------------- */

/* A hub in the full sense: it passes a band on, or a worker is connected. */
static gboolean disco_has_workers(Hd *h) {
  if (!h->hub) { return FALSE; }
  for (guint i = 0; i < h->nb; i++) {
    if (h->band[i].worker) { return TRUE; }
  }
  char **idle = skim_hd_hub_idle_workers(h->hub);
  const gboolean any = idle[0] != NULL;
  g_strfreev(idle);
  return any;
}

/* What this instance tells a discovery request: who, which role, where its
 * feed and page are, its bands. */
static char *disco_info(gpointer user) {
  Hd *h = user;
  const SkimHdConfig *c = &h->cfg;
  GString *o = g_string_new("{\"name\":\"");
  skim_json_append(o, c->hub_name);
  g_string_append_printf(o, "\",\"version\":\"%s\",\"call\":\"", SKIMMER_VERSION);
  skim_json_append(o, c->feed_call ? c->feed_call : "");
  g_string_append_printf(o, "\",\"role\":\"%s\",\"http_port\":%d,\"feed_port\":%d,"
                         "\"hub_port\":%u,\"radio\":\"",
                         c->source == SKIM_HD_SOURCE_HUB ? "worker" : disco_has_workers(h) ? "hub" : "solo",
                         h->http_port, h->feed ? c->feed_port : 0,
                         h->hub ? skim_hd_hub_port(h->hub) : 0);
  skim_json_append(o, h->src_st.host);
  /* the offered bands no helper holds yet: a busy board's other spotters
   * join for them ([hub] join) */
  g_string_append(o, "\",\"offer\":[");
  const guint32 free_m = h->hub && c->source != SKIM_HD_SOURCE_HUB ? skim_hd_hub_offer_free(h->hub) : 0;
  for (guint i = 0, n = 0; i < c->nb && i < 32; i++) {
    if (!(free_m & (1u << i))) { continue; }
    g_string_append_printf(o, "%s\"", n++ ? "," : "");
    skim_json_append(o, c->band[i].name);
    g_string_append_c(o, '"');
  }
  g_string_append(o, "],\"bands\":[");
  for (guint i = 0; i < c->nb; i++) {
    char *m = skim_hd_band_modes(&c->band[i], c->engine);
    g_string_append_printf(o, "%s{\"name\":\"", i ? "," : "");
    skim_json_append(o, c->band[i].name);
    g_string_append_printf(o, "\",\"centre_hz\":%.0f,\"modes\":\"%s\"}", c->band[i].centre_hz,
                           m);
    g_free(m);
  }
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

/* GET /api/skimsrv: CW Skimmer Server's bands from its SkimSrv.ini on this PC
 * (wine), the band keys only — for Settings → Bands, "from CW Skimmer" */
static char *web_skimsrv(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                         gpointer user) {
  (void)q; (void)who; (void)st; (void)type; (void)user;
  return skim_hd_skimsrv_json(g_get_home_dir(), g_getenv("WINEPREFIX"));
}

/* GET /api/spotters: a search (0.8 s — the main loop waits it out) */
static char *web_spotters(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                          gpointer user) {
  (void)q; (void)who; (void)st; (void)type;
  Hd *h = user;
  char *found = skim_hd_discovery_find(800);
  GString *o = g_string_new("{\"self\":");
  char *me = disco_info(h);
  g_string_append(o, me);
  g_free(me);
  g_string_append_printf(o, ",\"found\":%s}", found);
  g_free(found);
  return g_string_free(o, FALSE);
}

/* A string or number field of one flat discovery answer ("" when absent). */
static char *disco_field(const char *obj, const char *key) {
  char *pat = g_strdup_printf("\"%s\":(\"((?:[^\"\\\\]|\\\\.)*)\"|(-?[0-9.]+))", key);
  GRegex *re = g_regex_new(pat, 0, 0, NULL);
  GMatchInfo *m = NULL;
  char *v = NULL;
  if (g_regex_match(re, obj, 0, &m)) {
    v = g_match_info_fetch(m, 2);
    if (!v || !v[0]) { g_free(v); v = g_match_info_fetch(m, 3); }
  }
  g_match_info_free(m);
  g_regex_unref(re);
  g_free(pat);
  return v ? v : g_strdup("");
}

/* --find-spotters */
static int find_spotters_cli(void) {
  char *found = skim_hd_discovery_find(1000);
  /* the answers are flat objects but for "bands": split at each "addr" */
  char **objs = g_strsplit(found, "{\"addr\":", -1);
  guint n = 0;
  for (char **o = objs + 1; *o; o++) {
    char *obj = g_strconcat("{\"addr\":", *o, NULL);
    char *addr = disco_field(obj, "addr"), *name = disco_field(obj, "name");
    char *role = disco_field(obj, "role"), *call = disco_field(obj, "call");
    char *ver = disco_field(obj, "version"), *http = disco_field(obj, "http_port");
    char *feed = disco_field(obj, "feed_port");
    printf("  %-15s %-14s %-7s %-10s v%-7s web :%s  feed %s\n", addr, name, role,
           call[0] ? call : "(no call)", ver, http, strcmp(feed, "0") ? feed : "off");
    n++;
    g_free(addr); g_free(name); g_free(role); g_free(call); g_free(ver); g_free(http);
    g_free(feed); g_free(obj);
  }
  if (!n) {
    printf("No spotter answered a discovery broadcast (UDP port %u) within 1 s.\n",
           skim_hd_discovery_port());
  }
  g_strfreev(objs);
  g_free(found);
  return 0;
}

static void web_waterfall(SoupWebsocketConnection *conn, const char *peer, const char *visitor,
                          gpointer user) {
  skim_hd_waterfall_add(((Hd *)user)->wf, conn, peer, visitor);
}

/* [fastrx] access: may who tune a fast receiver? */
static gboolean fastrx_may(const Hd *h, SkimHdWebWho who) {
  if (!h->fastrx || !h->cfg.fastrx) { return FALSE; }
  switch (h->cfg.fastrx_access) {
  case 0: return who == SKIM_HD_WEB_MANAGER;
  case 1: return who != SKIM_HD_WEB_PUBLIC;
  default: return TRUE;
  }
}

static void web_fastrx(SoupWebsocketConnection *conn, const char *peer, SkimHdWebWho who,
                       gpointer user) {
  Hd *h = user;
  if (!fastrx_may(h, who)) {
    soup_websocket_connection_close(conn, SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION,
                                    h->fastrx && h->cfg.fastrx ? "access" : "off");
    return;
  }
  skim_hd_fastrx_add(h->fastrx, conn, peer);
}

/* What a signed-in visitor watches on the waterfall: to its visit. */
static void wf_view(const char *visitor, gconstpointer conn, const char *band, double lo,
                    double hi, gboolean audio, double af, gpointer user) {
  Hd *h = user;
  if (h->vis) {
    skim_hd_visitors_view(h->vis, visitor, conn, band, lo, hi, audio, af,
                          g_get_real_time() / G_USEC_PER_SEC);
  }
}

static char *web_log(GHashTable *q, SkimHdWebWho who, guint *st, const char **type,
                     gpointer user) {
  (void)who; (void)st; (void)type;
  Hd *h = user;
  const char *wk = q ? g_hash_table_lookup(q, "worker") : NULL;
  if (!wk || !*wk) { return skim_log_ring_json(); }
  /* a worker's: what it sent up (LOG), its last SKIM_LOG_RING_LINES */
  GString *o = g_string_new("[");
  g_mutex_lock(&h->rlock);
  GQueue *wq = h->wlog ? g_hash_table_lookup(h->wlog, wk) : NULL;
  for (GList *l = wq ? wq->head : NULL; l; l = l->next) {
    if (o->len > 1) { g_string_append_c(o, ','); }
    g_string_append(o, l->data);
  }
  g_mutex_unlock(&h->rlock);
  g_string_append_c(o, ']');
  return g_string_free(o, FALSE);
}

/* ---- main ------------------------------------------------------------------------ */

static void on_scp(const SkimScpOutcome *out, gpointer user) {
  g_message("MASTER.SCP: %s (%u calls loaded)", out->detail,
            (guint)skim_callsign_dict_size());
  cluster_files_tick(user);                      /* a hub: a new one to its workers */
}

/* Who made the spot the feed is sending on this thread now: hub_spot and
 * peer_spot set it around their call, the tap reads it. */
static _Thread_local const char *spot_origin;
/* … and whether it is a peer's (another skimmer's spot: never ours to report) */
static _Thread_local gboolean spot_peer;
/* … and whether it is a station heard NOT calling (heard_cb: the page and the
 * archive only) */
static _Thread_local gboolean spot_nocq;
/* … and whether it is a digital mode's DE spot (ft8_spot, js8_spot,
 * jtty_spot: the sender not calling CQ — on the feed as "… DE", the page
 * marks it ·DE) */
static _Thread_local gboolean spot_de;
/* … and a digital mode's message (ft8_spot, js8_spot, jtty_spot, wspr_spot
 * around their call): the DX cluster shows it where phasing's columns stay
 * empty (Dan, 2026-12-05) */
static _Thread_local const char *spot_msg;
/* … and, merged decoding, the antennas that alone decoded it (bit 0 A, bit 1
 * B; ft8_spot, js8_spot, wspr_spot): the DX cluster marks it (Dan, 2026-12-11) */
static _Thread_local guint spot_alone;
/* heard_cb's station and engine, for the spot database's context (the
 * pipeline's own spots carry theirs: skim_pipeline_spot_ctx) */
static _Thread_local const SkimStation *spot_station;
static _Thread_local const char *spot_engine, *spot_extractor;
/* … a worker's spot (the hub's link thread): what its decoder knew, as the
 * worker sent it (SPOTX) — in place of the pipeline's and the station's */
static _Thread_local const SkimHdSpotCtx *spot_rctx;

/* ---- the hub (headless/hub.h) --------------------------------------------------- */

/* What the worker `worker` is to decode — the bands in mask: those named for
 * it and the offered ones it got — cut from this start's config; ab: it
 * takes a phased band's two antennas (its fragment has the band phased). */
static char *hub_assign(const char *worker, guint32 mask, gboolean ab, gpointer user) {
  Hd *h = user;
  /* the good calls go whole: [filter] good and the file this page took */
  GPtrArray *good = NULL;
  if (h->cfg.good_on) {
    char *p = good_file(), *text = NULL;
    g_file_get_contents(p, &text, NULL, NULL);
    good = good_file_calls(text);
    for (char **c = h->cfg.good_calls; c && *c; c++) { g_ptr_array_add(good, g_strdup(*c)); }
    g_ptr_array_add(good, NULL);
    g_free(text);
    g_free(p);
  }
  char *f = skim_hd_config_worker_fragment_mask(h->cfg_text, strlen(h->cfg_text), worker, mask, ab,
                                                good ? (const char *const *)good->pdata : NULL);
  if (good) { g_ptr_array_unref(good); }
  return f;
}

/* A worker's spot (its link's thread): counted on its band, out on the feed. */
static void hub_spot(const char *worker, const char *call, const char *mode, double freq_hz,
                     double snr_db, double speed, gpointer user) {
  Hd *h = user;
  if (!skim_hd_config_call_pass(&h->cfg, call)) { return; }   /* [filter] */
  const guint k = g_strcmp0(mode, "CW") == 0 ? M_CW : M_RTTY;
  for (guint i = 0; i < h->nb; i++) {
    Band *b = &h->band[i];
    if (b->worker && fabs(freq_hz - b->centre_hz) <= h->cfg.band[i].rate / 2.0) {
      g_atomic_int_inc(&b->remote_spots[k]);
      break;
    }
  }
  SkimRbnFeed *f = h->feed ? h->feed : h->rbn;     /* its modes decide the line ([feed] telnet) */
  spot_origin = worker;
  if (f) { skim_rbn_feed_spot_external(f, call, mode, freq_hz, snr_db, speed); }
  spot_origin = NULL;
}

/* ---- the spots the feed sent (/api/spots) ---------------------------------------- */

#define SPOT_KEEP_S  (2 * 3600)
#define SPOT_MAX     20000

/* What the decoder knew of the spot being logged (analysis.db spot_ctx): a
 * worker's as it sent it, else the pipeline's (its thread-local around the
 * feed call) and the station's. FALSE: nothing known. */
static gboolean spot_ctx_of(SkimHdSpotCtx *cx) {
  if (spot_rctx) {
    *cx = *spot_rctx;
    return TRUE;
  }
  const SkimPipelineSpotCtx *pc = skim_pipeline_spot_ctx();
  const SkimStation *st = pc ? pc->st : spot_station;
  *cx = (SkimHdSpotCtx){ .score = NAN, .gate_p = NAN, .snr2_db = NAN,
                         .call_p = pc ? pc->call_p : NAN, .call_pcal = pc ? pc->call_pcal : NAN,
                         .call_reads = pc ? pc->call_reads : 0,
                         .shadow = pc && pc->shadow ? (pc->shadow_seen ? 1 : 0) : -1,
                         .shadow2 = pc && pc->shadow2 ? (pc->shadow2_seen ? 1 : 0) : -1,
                         .snr2_a_db = NAN, .snr2_b_db = NAN, .ab_deg = NAN, .ab_meter_db = NAN,
                         .phase_meter_db = NAN };
  const gboolean known = pc || spot_station;
  if (known) {
    g_strlcpy(cx->engine, pc ? pc->engine : spot_engine ? spot_engine : "", sizeof(cx->engine));
    g_strlcpy(cx->extractor, pc ? pc->extractor : spot_extractor ? spot_extractor : "", sizeof(cx->extractor));
  }
  if (st) {
    cx->score = st->score;
    cx->hearings = st->hearings;
    cx->reports = st->reports;
    cx->cq = st->cq;
    cx->addressed = st->addressed;
    cx->snr2_db = st->snr2_db;
    if (st->phased) {
      cx->snr2_a_db = st->snr2_a_db;
      cx->snr2_b_db = st->snr2_b_db;
      cx->ab_deg = st->phase_deg;
      cx->ab_meter_db = st->snr2_b_db - st->snr2_a_db;
      cx->phase_meter_db = st->phase_meter_db;
    }
  }
  return known;
}

static void jnum(GString *o, const char *k, double v, const char *fmt) {
  char n[G_ASCII_DTOSTR_BUF_SIZE];
  g_string_append_printf(o, ",\"%s\":%s", k, isfinite(v) ? g_ascii_formatd(n, sizeof n, fmt, v) : "null");
}

/* A worker's spot up its link (docs/HUB.md "The cluster"): "SPOTX {…}" —
 * k cq (through its feed) or nocq (heard, not calling), the spot, what
 * phasing gave a phased band's (ph 1: pg, pga … as SkimRbnPhase — the hub
 * hands its two antennas to the worker, the worker phases), and what its
 * decoder knew (ctx 1: eng, ext, sc … as SkimHdSpotCtx). */
static void worker_spot_up(Hd *h, const SkimHdSpot *s, const char *band, const SkimHdSpotCtx *cx) {
  GString *o = g_string_new("SPOTX {\"k\":\"");
  g_string_append(o, s->nocq ? "nocq" : "cq");
  g_string_append(o, "\",\"call\":\"");
  skim_json_append(o, s->call);
  g_string_append(o, "\",\"mode\":\"");
  skim_json_append(o, s->mode);
  g_string_append(o, "\",\"band\":\"");
  skim_json_append(o, band);
  g_string_append(o, "\",\"msg\":\"");
  skim_json_append(o, s->msg);
  g_string_append_printf(o, "\",\"t\":%" G_GINT64_FORMAT ",\"de\":%s,\"alone\":%u", s->t,
                         s->de ? "true" : "false", s->alone);
  jnum(o, "hz", s->freq_hz, "%.1f");
  jnum(o, "snr", s->snr_db, "%.1f");
  jnum(o, "wpm", s->speed, "%.1f");
  if (s->phased) {
    g_string_append_printf(o, ",\"ph\":1,\"pheld\":%s,\"pmeas\":%s,\"phow\":%u", s->held ? "true" : "false",
                           s->meas ? "true" : "false", s->how);
    jnum(o, "pg", s->phase_db, "%.2f");
    jnum(o, "pga", s->phase_a_db, "%.2f");
    jnum(o, "pab", s->ab_db, "%.2f");
    jnum(o, "pdeg", s->ab_deg, "%.1f");
    jnum(o, "psa", s->share_a, "%.4f");
    jnum(o, "pabm", s->ab_meter_db, "%.2f");
    jnum(o, "pm", s->phase_meter_db, "%.2f");
  }
  if (cx) {
    g_string_append(o, ",\"ctx\":1,\"eng\":\"");
    skim_json_append(o, cx->engine);
    g_string_append(o, "\",\"ext\":\"");
    skim_json_append(o, cx->extractor);
    g_string_append_printf(o, "\",\"rd\":%u,\"sh\":%d,\"sh2\":%d,\"he\":%u,\"rp\":%u,\"cq\":%s,\"ad\":%s",
                           cx->call_reads, cx->shadow, cx->shadow2, cx->hearings, cx->reports,
                           cx->cq ? "true" : "false", cx->addressed ? "true" : "false");
    jnum(o, "sc", cx->score, "%.4f");
    jnum(o, "gp", cx->gate_p, "%.4f");
    jnum(o, "s2", cx->snr2_db, "%.2f");
    jnum(o, "cp", cx->call_p, "%.4f");
    jnum(o, "pc", cx->call_pcal, "%.4f");
    jnum(o, "s2a", cx->snr2_a_db, "%.2f");     /* a phased band's meters */
    jnum(o, "s2b", cx->snr2_b_db, "%.2f");
    jnum(o, "cdeg", cx->ab_deg, "%.1f");
    jnum(o, "cabm", cx->ab_meter_db, "%.2f");
    jnum(o, "cpm", cx->phase_meter_db, "%.2f");
  }
  g_string_append(o, "}\n");
  skim_iq_source_hub_send(h->src, o->str);
  g_string_free(o, TRUE);
}

static void spot_log_add(Hd *h, const char *call, const char *mode, double freq_hz,
                         double snr_db, double speed, const SkimRbnPhase *phase) {
  SkimHdSpot sp = { 0 }, *s = &sp;
  if (phase) {                                 /* a phased band's: what phasing gave */
    s->phased = TRUE;
    s->phase_db = phase->gain_db;
    s->phase_a_db = phase->gain_a_db;
    s->ab_db = phase->ab_db;
    s->ab_deg = phase->ab_deg;
    s->share_a = phase->share_a;
    s->held = phase->held;
    s->meas = phase->meas;
    s->ab_meter_db = phase->ab_meter_db;
    s->phase_meter_db = phase->meter_db;
    s->how = phase->how;
  }
  s->t = g_get_real_time() / G_USEC_PER_SEC;
  g_strlcpy(s->call, call, sizeof(s->call));
  g_strlcpy(s->mode, mode, sizeof(s->mode));
  /* the mode may come from another skimmer's feed: letters and digits only
   * before it reaches a page */
  for (char *x = s->mode; *x; x++) {
    if (!g_ascii_isalnum(*x)) { *x = '?'; }
  }
  s->freq_hz = freq_hz;
  s->snr_db = snr_db;
  s->speed = speed;
  if (spot_origin) { g_strlcpy(s->src, spot_origin, sizeof(s->src)); }
  s->nocq = spot_nocq;
  s->de = spot_de && !spot_nocq;
  if (spot_msg) { g_strlcpy(s->msg, spot_msg, sizeof(s->msg)); }
  s->alone = (guint8)(spot_alone & 3u);
  const guint mb = skim_hd_mode_bit(mode);
  const char *band = "";
  for (guint i = 0; i < h->nb; i++) {
    if (fabs(freq_hz - h->band[i].centre_hz) <= h->cfg.band[i].rate / 2.0) {
      band = h->band[i].name;
      if (s->alone) {                          /* counted: what merging gave (Statistics → Phasing) */
        static const char *const AM[5] = { "FT8", "FT4", "JS8", "WSPR", "OHF" };
        for (guint k = 0; k < 5; k++) {
          if (strcmp(mode, AM[k]) == 0) { g_atomic_int_inc(&h->band[i].alone_spots[k]); }
        }
      }
      skim_hd_prop_spot(h->prop, s->t, i, mode, call, snr_db);   /* its opening's conditions */
      break;
    }
  }
  if (h->own && !spot_peer) {                  /* this station's own: its dictionary */
    skim_own_spot(h->own, (double)s->t, call, freq_hz / 1000.0, mode);
  }
  if (h->archive && (!mb || (h->cfg.route[SKIM_HD_TO_ARCHIVE] & mb))) {   /* [archive], its modes: on disk, by its day */
    skim_hd_archive_add(h->archive, s->t, call, mode, freq_hz, snr_db, speed, band,
                        s->nocq ? "(not CQ)" : s->src);
  }
  const gboolean worker = h->cfg.source == SKIM_HD_SOURCE_HUB && h->src;
  SkimHdSpotCtx cx;
  const gboolean known = (h->spotdb || worker) && spot_ctx_of(&cx);
  if (h->spotdb) {                             /* [db]: every spot, whatever its route */
    skim_hd_spotdb_add(h->spotdb, s, band, known ? &cx : NULL);
  }
  /* a worker: its CW and RTTY spots up the link whole — the hub sends them
   * on, keeps them and counts them (its digital modes go as their decodes) */
  if (worker && (mb & (SKIM_HD_R_CW | SKIM_HD_R_RTTY)) && !spot_peer) {
    worker_spot_up(h, s, band, known ? &cx : NULL);
  }
  if (h->dlog) {                               /* [datalog]: every spot, whatever its route */
    skim_hd_datalog_spot(h->dlog, g_get_real_time() / 1000, call, mode, freq_hz, snr_db, speed, band,
                         s->src, s->nocq, phase);
  }
  /* [server]: our own spots and our workers', never a peer's (another
   * station's — it uploads its own) */
  if (h->uplink && !spot_peer && (!mb || (h->cfg.route[SKIM_HD_TO_SERVER] & mb))) {
    SkimUpSpot u;
    uplink_spot_of(s, &u);
    skim_uplink_spot(h->uplink, &u);
  }
  skim_hd_spotlog_add(h->spot_log, s);
  if (!spot_origin && !s->nocq && (strcmp(mode, "CW") == 0 || strcmp(mode, "RTTY") == 0)) {
    skim_ppm_rbn_own_spot(h->ppm, call, freq_hz);   /* a ppm measurement, if one runs */
  }
}

/* A CW station heard NOT calling (the pipeline's heard_cb, engine thread —
 * Dan, 2026-12-02: "zobrazování stanic, které nevolají výzvu … nikdy nesmí
 * jít do telnetu"): the page's spot log and the archive, marked, once a call
 * and band in 10 min — never the telnet feed, the RBN port or PSK Reporter
 * (spot_log_add sends nothing out). */
static void heard_cb(const SkimStation *st, gpointer user) {
  Dec *d = user;
  Hd *h = d->hd;
  static GMutex lock;
  static GHashTable *seen;                     /* "CALL|band" → unix s */
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  char *key = g_strdup_printf("%s|%s", st->call, d->band);
  g_mutex_lock(&lock);
  if (!seen) { seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); }
  const gint64 last = GPOINTER_TO_SIZE(g_hash_table_lookup(seen, key));
  const gboolean fresh = !last || now - last >= 600;
  if (fresh) {
    g_hash_table_replace(seen, key, GSIZE_TO_POINTER((gsize)now));
    key = NULL;
    if (g_hash_table_size(seen) > 20000) { g_hash_table_remove_all(seen); }
  }
  g_mutex_unlock(&lock);
  g_free(key);
  if (!fresh || !h) { return; }
  SkimRbnPhase ph;                             /* a phased band's: Φ dB, A|B % too */
  const gboolean phased = skim_pipeline_station_phase(st, &ph);
  spot_nocq = TRUE;
  spot_station = st;
  spot_engine = d->p ? skim_pipeline_cw_engine_name(d->p) : NULL;
  spot_extractor = d->p ? skim_pipeline_extractor_name(d->p) : NULL;
  spot_log_add(h, st->call, st->mode, st->freq_hz, st->snr_db, st->speed, phased ? &ph : NULL);
  spot_station = NULL;
  spot_engine = spot_extractor = NULL;
  spot_nocq = FALSE;
}

/* A worker's spot whole (its link's thread; "SPOTX {…}", worker_spot_up):
 * [filter], counted on its band, then as one of this hub's own — a CQ spot
 * through the feed (the duplicates, the telnet line, the RBN port, the tap:
 * the log, the archive, the database with the worker's context, the
 * server), a station heard not calling to the log alone. */
static void hub_spotx(Hd *h, const char *worker, const char *json) {
  GHashTable *t = skim_json_flat(json, strlen(json));
  if (!t) { return; }
  const char *call = g_hash_table_lookup(t, "call"), *mode = g_hash_table_lookup(t, "mode");
  const char *k = g_hash_table_lookup(t, "k");
  const double hz = skim_json_num(t, "hz"), snr = skim_json_num(t, "snr"), wpm = skim_json_num(t, "wpm");
  if (!call || !*call || !mode || !k || !isfinite(hz) || strlen(call) >= 16 ||
      !skim_hd_config_call_pass(&h->cfg, call)) {   /* [filter] */
    g_hash_table_unref(t);
    return;
  }
  SkimHdSpotCtx cx = { .score = skim_json_num(t, "sc"), .gate_p = skim_json_num(t, "gp"),
                       .snr2_db = skim_json_num(t, "s2"), .snr2_a_db = skim_json_num(t, "s2a"),
                       .snr2_b_db = skim_json_num(t, "s2b"), .ab_deg = skim_json_num(t, "cdeg"),
                       .ab_meter_db = skim_json_num(t, "cabm"), .phase_meter_db = skim_json_num(t, "cpm"),
                       .call_p = skim_json_num(t, "cp"), .call_pcal = skim_json_num(t, "pc"),
                       .shadow = -1, .shadow2 = -1 };
  /* a phased band's: what phasing gave it on the worker (the DX cluster's
   * Φ dB, A|B %, A↔B; the database, the server) */
  const gboolean phased = skim_json_num(t, "ph") == 1;
  const double how = skim_json_num(t, "phow");
  const SkimRbnPhase ph = { .gain_db = skim_json_num(t, "pg"), .gain_a_db = skim_json_num(t, "pga"),
                            .ab_db = skim_json_num(t, "pab"), .ab_deg = skim_json_num(t, "pdeg"),
                            .share_a = skim_json_num(t, "psa"), .held = skim_json_bool(t, "pheld"),
                            .ab_meter_db = skim_json_num(t, "pabm"), .meter_db = skim_json_num(t, "pm"),
                            .meas = skim_json_bool(t, "pmeas"),
                            .how = isfinite(how) && how >= 0 && how < 256 ? (guint8)how : 0 };
  const gboolean has_ctx = skim_json_bool(t, "ctx") || g_strcmp0(g_hash_table_lookup(t, "ctx"), "1") == 0;
  if (has_ctx) {
    g_strlcpy(cx.engine, g_hash_table_lookup(t, "eng") ? g_hash_table_lookup(t, "eng") : "", sizeof cx.engine);
    g_strlcpy(cx.extractor, g_hash_table_lookup(t, "ext") ? g_hash_table_lookup(t, "ext") : "", sizeof cx.extractor);
    const double rd = skim_json_num(t, "rd"), sh = skim_json_num(t, "sh"), sh2 = skim_json_num(t, "sh2"),
                 he = skim_json_num(t, "he"), rp = skim_json_num(t, "rp");
    cx.call_reads = isfinite(rd) && rd > 0 ? (guint)rd : 0;
    cx.shadow = isfinite(sh) ? (int)sh : -1;
    cx.shadow2 = isfinite(sh2) ? (int)sh2 : -1;
    cx.hearings = isfinite(he) && he > 0 ? (guint)he : 0;
    cx.reports = isfinite(rp) && rp > 0 ? (guint)rp : 0;
    cx.cq = skim_json_bool(t, "cq");
    cx.addressed = skim_json_bool(t, "ad");
  }
  const gboolean nocq = strcmp(k, "nocq") == 0;
  if (!nocq) {                                   /* counted on its band */
    const guint m = g_strcmp0(mode, "RTTY") == 0 ? M_RTTY : M_CW;
    for (guint i = 0; i < h->nb; i++) {
      if (h->band[i].worker && fabs(hz - h->band[i].centre_hz) <= h->cfg.band[i].rate / 2.0) {
        g_atomic_int_inc(&h->band[i].remote_spots[m]);
        break;
      }
    }
  }
  spot_origin = worker;
  spot_rctx = has_ctx ? &cx : NULL;
  if (nocq) {
    spot_nocq = TRUE;
    spot_log_add(h, call, mode, hz, isfinite(snr) ? snr : 0, isfinite(wpm) ? wpm : 0, phased ? &ph : NULL);
    spot_nocq = FALSE;
  } else {
    SkimRbnFeed *f = h->feed ? h->feed : h->rbn;  /* its modes decide the line ([feed] telnet) */
    if (f) {
      skim_rbn_feed_spot_external_phased(f, call, mode, hz, isfinite(snr) ? snr : 0, isfinite(wpm) ? wpm : 0,
                                         phased ? &ph : NULL);
    } else {
      spot_log_add(h, call, mode, hz, isfinite(snr) ? snr : 0, isfinite(wpm) ? wpm : 0, phased ? &ph : NULL);
    }
  }
  spot_rctx = NULL;
  spot_origin = NULL;
  g_hash_table_unref(t);
}

/* ---- a phased band a worker decodes: its phasing on the hub's page -------------- */
/* docs/HUB.md "A phased band on a worker". The hub asks with control frames
 * (hub.h "SKCT"): PHW <band> <Hz|-> <what> — its page looks at the band
 * (what bit 0: the panel's JSON for that channel, bit 1: the waterfall's Σ
 * coefficients; any PHW keeps the band watched HUB_WATCH_S), PHP <band>
 * <form> — the panel's POST. The worker answers up the link: PHJ <band>
 * <json> (its own GET /api/phase), PHC <band> <first Hz> <spacing Hz> <n>
 * <base64: n complex ca, then n complex cb, float32 as the PC has them —
 * little endian>. Unasked it sends PHS (phase_up_hist). Its digital modes'
 * merged cycles come in their own lines (FT8X, JS8X, WSPRX, JTTYX, OHFX —
 * each stream's), merged and counted by this hub as if decoded here. */
static gint band_named(const Hd *h, const char *name) {
  for (guint i = 0; name && i < h->nb; i++) {
    if (strcmp(h->band[i].name, name) == 0) { return (gint)i; }
  }
  return -1;
}

/* A worker: its GET /api/phase of band i (the channel the hub's panel is
 * tuned to) up to the hub — at most 5 a second. */
static void phase_up_json(Hd *h, guint i) {
  Band *b = &h->band[i];
  const gint64 now = g_get_monotonic_time();
  if (now - b->phj_sent_us < G_USEC_PER_SEC / 5) { return; }
  b->phj_sent_us = now;
  GHashTable *q = g_hash_table_new(g_str_hash, g_str_equal);
  g_hash_table_insert(q, (gpointer) "band", b->name);
  if (b->hub_hz[0]) { g_hash_table_insert(q, (gpointer) "hz", b->hub_hz); }
  guint st = 200;
  const char *type = NULL;
  char *j = web_phase_get(q, SKIM_HD_WEB_MANAGER, &st, &type, h);
  g_hash_table_unref(q);
  char *l = g_strdup_printf("PHJ %s %s\n", b->name, j);
  skim_iq_source_hub_send(h->src, l);
  g_free(l);
  g_free(j);
}

/* A worker: band i's waterfall coefficients (the band as its decoders hear
 * it: band_comb_coef's second) up to the hub, for its waterfall's Σ. */
static void phase_up_coef(Hd *h, guint i) {
  Band *b = &h->band[i];
  SkimPipeline *p = b->dec[M_CW].p ? b->dec[M_CW].p : b->dec[M_RTTY].p;
  if (!p) { return; }
  static float ca[2 * 16384], cb[2 * 16384];   /* the main loop's */
  double first = 0, spacing = 0;
  const guint nc = skim_pipeline_phase_band_coef(p, ca, cb, 16384, &first, &spacing);
  if (!nc) { return; }
  guint8 *raw = g_malloc(16 * (gsize)nc);
  memcpy(raw, ca, 8 * (gsize)nc);
  memcpy(raw + 8 * (gsize)nc, cb, 8 * (gsize)nc);
  char *b64 = g_base64_encode(raw, 16 * (gsize)nc);
  char f[2][G_ASCII_DTOSTR_BUF_SIZE];
  char *l = g_strdup_printf("PHC %s %s %s %u %s\n", b->name, g_ascii_formatd(f[0], sizeof f[0], "%.3f", first),
                            g_ascii_formatd(f[1], sizeof f[1], "%.6f", spacing), nc, b64);
  skim_iq_source_hub_send(h->src, l);
  g_free(l);
  g_free(b64);
  g_free(raw);
}

/* A worker: the hub's panel changed band i (PHP) — applied here as the
 * hub's page would here; a Save is the hub's (its config file), here the
 * weight becomes the configured one in memory. */
static void phase_up_post(Hd *h, guint i, const char *text) {
  GHashTable *form = g_uri_parse_params(text, -1, "&", G_URI_PARAMS_NONE, NULL);
  if (!form) { return; }
  const char *band = g_hash_table_lookup(form, "band");
  if (band && strcmp(band, h->band[i].name) == 0) {
    const char *action = g_hash_table_lookup(form, "action");
    const gboolean save = action && strcmp(action, "save") == 0;
    g_hash_table_remove(form, "action");
    guint st = 200;
    char *r = phase_post(h, form, &st);
    if (st != 200) {
      g_warning("phase: %s: the hub's change refused here: %s", h->band[i].name, r);
    } else if (save) {
      phase_conf_take(h, i);
      g_message("phase: %s — the hub saved the fixed weight %.2f dB %.1f°: configured here too",
                h->band[i].name, h->band[i].ph_gain, h->band[i].ph_phase);
    }
    g_free(r);
  }
  g_hash_table_unref(form);
}

typedef struct { Hd *h; char *line; } CtlIn;
static gboolean hub_ctl_main(gpointer data) {
  CtlIn *c = data;
  Hd *h = c->h;
  char **f = g_strsplit(c->line, " ", 4);
  const guint nf = g_strv_length(f);
  const gint i = nf >= 3 ? band_named(h, f[1]) : -1;
  if (i >= 0 && h->cfg.band[i].phased && !h->band[i].worker) {
    Band *b = &h->band[i];
    b->hub_watch_us = g_get_monotonic_time();
    if (strcmp(f[0], "PHW") == 0 && nf == 4) {
      const guint what = (guint)g_ascii_strtoull(f[3], NULL, 10);
      if (what & 1) {
        g_strlcpy(b->hub_hz, strcmp(f[2], "-") != 0 ? f[2] : "", sizeof b->hub_hz);
        phase_up_json(h, (guint)i);
      }
      if (what & 2) { phase_up_coef(h, (guint)i); }
    } else if (strcmp(f[0], "PHP") == 0 && nf == 3) {
      phase_up_post(h, (guint)i, f[2]);
      b->phj_sent_us = 0;                       /* its state now, at once */
      phase_up_json(h, (guint)i);
    }
  }
  g_strfreev(f);
  g_free(c->line);
  g_free(c);
  return G_SOURCE_REMOVE;
}

/* A worker: a control line of its hub (source_hub.c's thread) → the main loop. */
static void hub_ctl_in(const char *line, gpointer user) {
  CtlIn *c = g_new(CtlIn, 1);
  c->h = user;
  c->line = g_strdup(line);
  g_idle_add(hub_ctl_main, c);
}

/* The hub: while its waterfall shows a phased band a worker decodes, the
 * worker hears so once a second (PHW — a change made there lasts while it
 * is watched; the Σ's coefficients come while a viewer takes Σ). */
static void phase_remote_tick(Hd *h) {
  if (!h->hub) { return; }
  for (guint i = 0; i < h->nb; i++) {
    Band *b = &h->band[i];
    if (!b->worker || !h->cfg.band[i].phased || !skim_hd_waterfall_watched(h->wf, i)) { continue; }
    const gboolean sum = (skim_hd_waterfall_wants(h->wf, i) & (1u << SKIM_WF_SRC_SUM)) != 0;
    char *l = g_strdup_printf("PHW %s - %u", b->name, sum ? 2u : 0u);
    skim_hd_hub_send_ctl(h->hub, i, l);
    g_free(l);
  }
}

typedef struct { Hd *h; guint i, nchan; double first, spacing; guchar *row; gsize len; } PhsIn;
static gboolean phs_main(gpointer data) {
  PhsIn *p = data;
  Band *b = &p->h->band[p->i];
  if (b->phist && skim_phase_hist_nchan(b->phist) != p->nchan) {
    g_clear_pointer(&b->phist, skim_phase_hist_free);
  }
  if (!b->phist) {
    char *dir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    b->phist = skim_phase_hist_open(dir, b->name, p->nchan, p->first, p->spacing);
    g_free(dir);
  }
  if (b->phist && !skim_phase_hist_put(b->phist, p->row, p->len)) {
    g_debug("phase history: %s: a worker's row of %zu bytes not taken", b->name, p->len);
  }
  g_free(p->row);
  g_free(p);
  return G_SOURCE_REMOVE;
}

/* The hub: a worker's PHJ, PHC or PHS line (its link's thread). */
static void phase_remote_line(Hd *h, const char *line) {
  const char *sp = strchr(line + 4, ' ');
  char name[24];
  const gsize bl = sp ? (gsize)(sp - (line + 4)) : 0;
  if (!bl || bl >= sizeof name) { return; }
  memcpy(name, line + 4, bl);
  name[bl] = '\0';
  const gint i = band_named(h, name);
  if (i < 0 || !h->band[i].worker || !h->cfg.band[i].phased) { return; }
  Band *b = &h->band[i];
  const char *rest = sp + 1;
  const gint64 now = g_get_monotonic_time();
  if (line[2] == 'J') {
    if (*rest != '{') { return; }
    char *j = g_strdup(rest);
    g_mutex_lock(&h->rlock);
    g_free(b->r_phj);
    b->r_phj = j;
    b->r_phj_us = now;
    g_mutex_unlock(&h->rlock);
    return;
  }
  char **f = g_strsplit(rest, " ", 0);
  const guint nf = g_strv_length(f);
  if (line[2] == 'C' && nf == 4) {
    const double first = g_ascii_strtod(f[0], NULL), spacing = g_ascii_strtod(f[1], NULL);
    const guint64 nc = g_ascii_strtoull(f[2], NULL, 10);
    gsize len = 0;
    guchar *raw = nc && nc <= 16384 && isfinite(first) && isfinite(spacing) ? g_base64_decode(f[3], &len) : NULL;
    if (raw && len == 16 * nc) {
      g_mutex_lock(&h->rlock);
      if (!b->r_ca) {
        b->r_ca = g_new(float, 2 * 16384);
        b->r_cb = g_new(float, 2 * 16384);
      }
      memcpy(b->r_ca, raw, 8 * nc);
      memcpy(b->r_cb, raw + 8 * nc, 8 * nc);
      b->r_nc = (guint)nc;
      b->r_first = first;
      b->r_spacing = spacing;
      b->r_coef_us = now;
      g_mutex_unlock(&h->rlock);
    }
    g_free(raw);
  } else if (line[2] == 'S' && nf == 4) {
    const guint64 nchan = g_ascii_strtoull(f[0], NULL, 10);
    PhsIn *p = g_new0(PhsIn, 1);
    p->row = nchan && nchan <= 16384 ? g_base64_decode(f[3], &p->len) : NULL;
    if (!p->row) {
      g_free(p);
    } else {
      p->h = h;
      p->i = (guint)i;
      p->nchan = (guint)nchan;
      p->first = g_ascii_strtod(f[1], NULL);
      p->spacing = g_ascii_strtod(f[2], NULL);
      g_idle_add(phs_main, p);
    }
  }
  g_strfreev(f);
}

/* Every line of a worker the hub does not read itself (its link's thread):
 * its spots whole, its digital modes' cycles into this hub's modules — as
 * if decoded here (the palettes, the statistics, the spots, the uploads). */
static void wlog_free(gpointer q) { g_queue_free_full(q, g_free); }

static void hub_line(const char *worker, const char *line, gpointer user) {
  Hd *h = user;
  if (g_str_has_prefix(line, "SPOTX ")) {
    hub_spotx(h, worker, line + 6);
  } else if (g_str_has_prefix(line, "FT8X ")) {
    spot_origin = worker;
    skim_hd_ft8_inject_line(h->ft8, line + 5);
    spot_origin = NULL;
  } else if (g_str_has_prefix(line, "WSPRX ")) {
    spot_origin = worker;
    skim_hd_wspr_inject_line(h->wspr, line + 6);
    spot_origin = NULL;
  } else if (g_str_has_prefix(line, "JS8X ")) {
    spot_origin = worker;
    skim_hd_js8_inject_line(h->js8, line + 5);
    spot_origin = NULL;
  } else if (g_str_has_prefix(line, "JTTYX ")) {
    spot_origin = worker;
    skim_hd_jtty_inject_line(h->jtty, line + 6);
    spot_origin = NULL;
  } else if (g_str_has_prefix(line, "OHFX ")) {
    spot_origin = worker;
    skim_hd_ohf_inject_line(h->ohf, line + 5);
    spot_origin = NULL;
  } else if (g_str_has_prefix(line, "MIN ") || g_str_has_prefix(line, "MING ")) {
    hub_min(h, worker, line);
  } else if (g_str_has_prefix(line, "PHJ ") || g_str_has_prefix(line, "PHC ") || g_str_has_prefix(line, "PHS ")) {
    phase_remote_line(h, line);                 /* a phased band's, for this page */
  } else if (g_str_has_prefix(line, "EVT ")) {   /* [db] analysis: an event of the worker's */
    char **f = g_strsplit(line + 4, " ", 3);
    if (h->spotdb && g_strv_length(f) == 3) {
      char *j = g_strdup_printf("\"worker\":\"%s\"%s%s", worker, *f[2] ? "," : "", f[2]);
      if (strcmp(f[1], "state") == 0) {          /* a phased band's state: once a minute */
        skim_hd_spotdb_phase_state(h->spotdb, strcmp(f[0], "-") ? f[0] : NULL, j);
      } else {
        skim_hd_spotdb_event(h->spotdb, strcmp(f[0], "-") ? f[0] : NULL, f[1], j);
      }
      g_free(j);
    }
    g_strfreev(f);
  } else if (g_str_has_prefix(line, "CAND ")) {  /* [db] candidates */
    char **f = g_strsplit(line + 5, " ", 7);
    if (h->spotdb && h->cfg.db_candidates && g_strv_length(f) >= 6) {
      skim_hd_spotdb_candidate(h->spotdb, f[5], strcmp(f[1], "-") ? f[1] : "", f[0], g_ascii_strtod(f[2], NULL),
                               f[6] ? f[6] : "", g_ascii_strtod(f[3], NULL), g_ascii_strtod(f[4], NULL));
    }
    g_strfreev(f);
  } else if (g_str_has_prefix(line, "XSPOT ")) { /* the extractors' comparison */
    char **f = g_strsplit(line + 6, " ", 7);
    if (h->extcmp && g_strv_length(f) == 7) {
      skim_hd_extcmp_spot(h->extcmp, atoi(f[0]), f[1], f[2], f[3], f[6], g_ascii_strtod(f[4], NULL),
                          g_ascii_strtoll(f[5], NULL, 10));
    }
    g_strfreev(f);
  } else if (g_str_has_prefix(line, "LOG ")) {   /* its log: the Log tab's (/api/log?worker=) */
    const char *j = line + 4;
    if (*j != '{') { return; }
    g_mutex_lock(&h->rlock);
    if (!h->wlog) { h->wlog = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, wlog_free); }
    GQueue *q = g_hash_table_lookup(h->wlog, worker);
    if (!q) {
      q = g_queue_new();
      g_hash_table_insert(h->wlog, g_strdup(worker), q);
    }
    g_queue_push_tail(q, g_strdup(j));
    while (q->length > SKIM_LOG_RING_LINES) { g_free(g_queue_pop_head(q)); }
    g_mutex_unlock(&h->rlock);
    /* its warnings in this log too, under its name: one place to look */
    if (strstr(j, "\"level\":\"warn\"") || strstr(j, "\"level\":\"crit\"") || strstr(j, "\"level\":\"error\"")) {
      GHashTable *t = skim_json_flat(j, strlen(j));
      const char *text = t ? g_hash_table_lookup(t, "text") : NULL;
      if (text) { g_warning("worker %s: %s", worker, text); }
      if (t) { g_hash_table_unref(t); }
    }
  } else if (g_str_has_prefix(line, "DLF ")) {   /* [datalog]: the worker's session (dlship.h) */
    if (!h->dlog || !h->cfg.datalog_dir) { return; }
    GError *e = NULL;
    const gboolean ok = skim_hd_dlship_take(h->cfg.datalog_dir, worker, line + 4, &e);
    g_mutex_lock(&h->rlock);
    if (!h->dl_in) { h->dl_in = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free); }
    guint64 *n = g_hash_table_lookup(h->dl_in, worker);
    if (!n) {
      n = g_new0(guint64, 2);
      g_hash_table_insert(h->dl_in, g_strdup(worker), n);
    }
    const gsize b64 = strlen(line + 4);
    if (ok) { n[0] += b64 / 4 * 3; } else { n[1]++; }
    const guint64 bad = n[1];
    g_mutex_unlock(&h->rlock);
    if (!ok && (bad & (bad - 1)) == 0) {       /* the 1st, 2nd, 4th, 8th … */
      g_warning("datalog: %s's line refused (%" G_GUINT64_FORMAT " so far): %s", worker, bad, e->message);
    }
    g_clear_error(&e);
  } else if (g_str_has_prefix(line, "XROLES ")) {
    char **f = g_strsplit(line + 7, " ", 4);
    if (h->extcmp && g_strv_length(f) == 4) {
      const char *const roles[3] = { strcmp(f[1], "-") ? f[1] : NULL, strcmp(f[2], "-") ? f[2] : NULL,
                                     strcmp(f[3], "-") ? f[3] : NULL };
      skim_hd_extcmp_set_roles(h->extcmp, f[0], roles);
    }
    g_strfreev(f);
  }
}

/* A worker: each line of its OHF helpers, up the link (a reader thread) —
 * the files it puts together are kept on the hub. */
static void ohf_tap(const SkimHdOhfTap *t, gpointer user) {
  Hd *h = user;
  char *l = skim_hd_ohf_tap_line(t);
  if (h->src) { skim_iq_source_hub_send(h->src, l); }
  g_free(l);
}

/* A worker: each line of its JTTY helpers, up the link (a reader thread). */
static void jtty_tap(const SkimHdJttyTap *t, gpointer user) {
  Hd *h = user;
  char *l = skim_hd_jtty_tap_line(t);
  if (h->src) { skim_iq_source_hub_send(h->src, l); }
  g_free(l);
}

/* A worker: each JS8 period a dial decoded, up the link (a decoder thread). */
static void js8_tap(const SkimHdJs8Tap *t, gpointer user) {
  Hd *h = user;
  char *l = skim_hd_js8_tap_line(t);
  if (h->src) { skim_iq_source_hub_send(h->src, l); }
  g_free(l);
}

/* A worker: each WSPR cycle a dial decoded, up the link (the decoder thread). */
static void wspr_tap(const SkimHdWsprTap *t, gpointer user) {
  Hd *h = user;
  char *l = skim_hd_wspr_tap_line(t);
  if (h->src) { skim_iq_source_hub_send(h->src, l); }
  g_free(l);
}

/* A worker: each FT8/FT4 cycle a dial decoded, up the link (a decoder thread). */
static void ft8_tap(const SkimHdFt8Tap *t, gpointer user) {
  Hd *h = user;
  char *l = skim_hd_ft8_tap_line(t);
  if (h->src) { skim_iq_source_hub_send(h->src, l); }
  g_free(l);
}

/* A candidate the pipeline did not spot (engine thread): [db] candidates. */
static void reject_cb(const char *call, const char *mode, double freq_hz, const char *why, double a, double b,
                      gpointer user) {
  Dec *d = user;
  Hd *h = d->hd;
  if (h && h->spotdb) {
    skim_hd_spotdb_candidate(h->spotdb, call, mode, d->band, freq_hz, why, a, b);
  } else if (h && worker_up(h)) {                /* a worker: into its hub's (CAND) */
    char n[3][G_ASCII_DTOSTR_BUF_SIZE];
    char *l = g_strdup_printf("CAND %s %s %s %s %s %s %s\n", d->band, mode && *mode ? mode : "-",
                              g_ascii_formatd(n[0], sizeof n[0], "%.1f", freq_hz),
                              g_ascii_formatd(n[1], sizeof n[1], "%.6g", a), g_ascii_formatd(n[2], sizeof n[2], "%.6g", b),
                              call, why ? why : "");
    for (char *c = l; c[1]; c++) {
      if (*c == '\n' || *c == '\r') { *c = ' '; }
    }
    skim_iq_source_hub_send(h->src, l);
    g_free(l);
  }
}

/* The shadow extractor's spot (engine thread): never sent — analysis.db's
 * events (kind "shadow"), to be compared with what the extractor in use
 * spotted (spot_ctx.shadow). */
static void shadow_cb(const SkimPipelineShadowSpot *s, gpointer user) {
  Dec *d = user;
  Hd *h = d->hd;
  if (!h || (!h->spotdb && !worker_up(h))) { return; }
  char f[G_ASCII_DTOSTR_BUF_SIZE], snr[G_ASCII_DTOSTR_BUF_SIZE], pp[G_ASCII_DTOSTR_BUF_SIZE],
       pc[G_ASCII_DTOSTR_BUF_SIZE];
  /* "mode": CW or RTTY — a band's two pipelines each have their shadow */
  char *json = g_strdup_printf("\"mode\":\"%s\",\"call\":\"%s\",\"x\":\"%s\",\"slot\":%d,\"main\":\"%s\",\"seen\":%s,"
                               "\"freq\":%s,\"snr\":%s,\"wpm\":%.0f,\"p\":%s,\"pcal\":%s,\"reads\":%u",
                               d->mode == M_RTTY ? "RTTY" : "CW", s->call, s->preset, s->slot, s->main ? s->main : "", s->main_seen ? "true" : "false",
                               g_ascii_formatd(f, sizeof f, "%.0f", s->freq_hz),
                               isfinite(s->snr_db) ? g_ascii_formatd(snr, sizeof snr, "%.1f", s->snr_db) : "null",
                               isfinite(s->wpm) ? s->wpm : 0.0,
                               isfinite(s->p) ? g_ascii_formatd(pp, sizeof pp, "%.4f", s->p) : "null",
                               isfinite(s->pcal) ? g_ascii_formatd(pc, sizeof pc, "%.4f", s->pcal) : "null", s->reads);
  db_ev(h, d->band, "shadow", json);
  g_free(json);
}

/* Save the spot log (each minute and at the end): a restart keeps the page. */
static void spot_log_save(Hd *h) {
  GError *err = NULL;
  if (h->spot_log && h->spot_path && !skim_hd_spotlog_save(h->spot_log, h->spot_path, &err)) {
    g_warning("spots: %s", err->message);
    g_clear_error(&err);
  }
}

typedef struct { Hd *h; GString *o; gint64 now, minutes; guint n; } SpotsJson;

static gboolean spot_json(const SkimHdSpot *s, gpointer user) {
  SpotsJson *j = user;
  Hd *h = j->h;
  GString *o = j->o;
  if (j->now - s->t > j->minutes * 60) { return FALSE; }
  const char *band = "";
  for (guint i = 0; i < h->nb; i++) {
    if (fabs(s->freq_hz - h->band[i].centre_hz) <= h->cfg.band[i].rate / 2.0) { band = h->band[i].name; break; }
  }
  char khz[G_ASCII_DTOSTR_BUF_SIZE];
  /* 10 Hz: a click on a spot tunes it (an RTTY spot its mark exactly —
   * the telnet line and the DX cluster's cell keep 0.1 kHz; Dan, 2026-12-07) */
  g_ascii_formatd(khz, sizeof(khz), "%.2f", s->freq_hz / 1000.0);
  g_string_append_printf(o, "%s{\"t\":%" G_GINT64_FORMAT ",\"call\":\"", j->n++ ? "," : "", s->t);
  skim_json_append(o, s->call);
  g_string_append_printf(o, "\",\"mode\":\"%s\",\"khz\":%s,\"snr\":%.0f,\"speed\":%.0f,\"band\":\"",
                         s->mode, khz, s->snr_db, s->speed);
  skim_json_append(o, band);
  g_string_append(o, "\",\"src\":\"");
  skim_json_append(o, s->src);
  g_string_append_c(o, '"');
  if (s->nocq) { g_string_append(o, ",\"nocq\":true"); }   /* heard, not calling */
  if (s->de) { g_string_append(o, ",\"de\":true"); }       /* a digital DE spot  */
  if (s->msg[0]) {                             /* a digital mode's message */
    g_string_append(o, ",\"msg\":\"");
    skim_json_append(o, s->msg);
    g_string_append_c(o, '"');
  }
  /* merged decoding: an antenna alone decoded it, the combination did not */
  if (s->alone) { g_string_append_printf(o, ",\"alone\":\"%s%s\"", s->alone & 1 ? "a" : "", s->alone & 2 ? "b" : ""); }
  if (s->phased) {                             /* a phased band's: phasing's gain */
    const double v[7] = { s->phase_db, s->phase_a_db, s->ab_db, s->ab_deg, s->share_a, s->ab_meter_db,
                          s->phase_meter_db };
    static const char *const K[7] = { "phase", "phase_a", "ab_db", "ab_deg", "share_a", "ab_meter", "phase_meter" };
    g_string_append_printf(o, ",\"held\":%s", s->held ? "true" : "false");
    if (s->meas) { g_string_append(o, ",\"meas\":true"); }   /* measured, not estimated */
    /* what combined it — Auto's own choice for the station: mrc, mvdr, a, b, fixed */
    if (s->how) { g_string_append_printf(o, ",\"how\":\"%s\"", skim_phase_how_name((SkimPhaseHow)s->how)); }
    for (int k = 0; k < 7; k++) {
      char n[G_ASCII_DTOSTR_BUF_SIZE];
      g_ascii_formatd(n, sizeof(n), k == 3 ? "%.0f" : k == 4 ? "%.2f" : "%.1f", v[k]);
      g_string_append_printf(o, ",\"%s\":%s", K[k], isnan(v[k]) ? "null" : n);
    }
  }
  g_string_append_c(o, '}');
  return TRUE;
}

/* The map's centre for a viewer (Dan, 2026-11-28): the locator's text stays
 * its square from outside, but a map on the square's centre sat up to ~70 km
 * off the station. So the centre goes as numbers of its own: the locator's
 * whole (its subsquare's centre) to the LAN and a manager; from outside the
 * centre of a cell of 3 × 3 subsquares (15' × 7.5', ~18 × 14 km at 50° N)
 * — the map is right to a few pixels, and the subsquare cannot be read from
 * it. A 4-character locator: the square's centre for everyone. FALSE: no
 * locator. */
static gboolean map_centre(const char *loc, gboolean exact, double *lat, double *lon) {
  if (!loc || strlen(loc) < 4) { return FALSE; }
  const int a = g_ascii_toupper(loc[0]) - 'A', b = g_ascii_toupper(loc[1]) - 'A';
  if (a < 0 || a > 17 || b < 0 || b > 17 || !g_ascii_isdigit(loc[2]) || !g_ascii_isdigit(loc[3])) { return FALSE; }
  *lon = a * 20.0 - 180.0 + (loc[2] - '0') * 2.0 + 1.0;
  *lat = b * 10.0 - 90.0 + (loc[3] - '0') + 0.5;
  if (strlen(loc) < 6) { return TRUE; }
  int x = g_ascii_toupper(loc[4]) - 'A', y = g_ascii_toupper(loc[5]) - 'A';
  if (x < 0 || x > 23 || y < 0 || y > 23) { return TRUE; }
  if (!exact) { x = x / 3 * 3 + 1; y = y / 3 * 3 + 1; }    /* the middle subsquare of its cell */
  *lon += (x + 0.5) / 12.0 - 1.0;
  *lat += (y + 0.5) / 24.0 - 0.5;
  return TRUE;
}

/* GET /api/spots?minutes=N: newest first, each with its band. */
/* GET /api/db/<what> (web.c checked who may ask; docs/SPOTDB.md): the
 * parameters each question takes, as the helper's line — anything else in
 * the query is left out, a value it cannot carry is a 400 here already. */
typedef struct { SkimHdWebDefer *d; } DbAsk;

static void web_db_done(char *json, guint status, gpointer user) {   /* the helper's thread */
  SkimHdWebDefer *d = user;
  if (!json) {
    skim_hd_web_defer_done(d, status, g_strdup("{\"error\":\"the database is not answering — try again\"}"));
    return;
  }
  /* {"ok":false,"error":…} → 400 with the helper's words */
  skim_hd_web_defer_done(d, g_str_has_prefix(json, "{\"ok\":false") ? 400 : 200, json);
}

static void web_db(const char *what, GHashTable *q, SkimHdWebWho who, SkimHdWebDefer *d, gpointer user) {
  Hd *h = user;
  enum { KEYS = 14 };
  static const struct { const char *what, *verb, *keys[KEYS]; } Q[] = {
    { "counts", "COUNTS", { "band", "mode", "from", "to" } },
    { "search", "SEARCH", { "call", "band", "mode", "cont", "from", "to", "snr_min", "snr_max", "phased",
                            "nocq", "unique", "before_t", "before_id", "limit" } },
    { "call", "CALL", { "call" } },
    { "summary", "SUMMARY", { "call", "band", "mode", "cont", "from", "to", "snr_min", "snr_max", "phased", "nocq" } },
    { "stats", "STATS", { "from", "to", "group", "band", "mode" } },
    { "info", "INFO", { NULL } },
    { "spot", "SPOT", { "id" } },
    { "config", "CONFIG", { "id", "at" } },
    { "configs", "CONFIGS", { NULL } },
    { "events", "EVENTS", { "band", "kind", "from", "to", "limit" } },
    { "candidates", "CANDIDATES", { "call", "band", "why", "from", "to", "limit" } },
  };
  SkimHdDbq *dq = who == SKIM_HD_WEB_MANAGER ? h->dbq_mgr : h->dbq_pub;
  if (!dq) {
    skim_hd_web_defer_done(d, 404, g_strdup(h->spotdb ? "{\"error\":\"the search helper is missing\"}"
                                                      : "{\"error\":\"no spot database ([db] off)\"}"));
    return;
  }
  for (guint i = 0; i < G_N_ELEMENTS(Q); i++) {
    if (strcmp(what, Q[i].what) != 0) { continue; }
    const char *kv[2 * KEYS + 1];
    guint n = 0;
    for (guint k = 0; k < KEYS && Q[i].keys[k]; k++) {
      const char *v = q ? g_hash_table_lookup(q, Q[i].keys[k]) : NULL;
      if (v && v[0]) {
        kv[n++] = Q[i].keys[k];
        kv[n++] = v;
      }
    }
    kv[n] = NULL;
    char *line = skim_hd_dbq_line(Q[i].verb, kv);
    if (!line) {
      skim_hd_web_defer_done(d, 400, g_strdup("{\"error\":\"a value has a character a search does not take\"}"));
    } else if (!skim_hd_dbq_ask(dq, line, web_db_done, d)) {
      skim_hd_web_defer_done(d, 503, g_strdup("{\"error\":\"the database is busy — try again\"}"));
    }
    g_free(line);
    return;
  }
  skim_hd_web_defer_done(d, 404, g_strdup("{\"error\":\"not found\"}"));
}

static char *web_spots(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  const gboolean may = who == SKIM_HD_WEB_MANAGER;
  (void)st; (void)type;
  Hd *h = user;
  const char *mv = q ? g_hash_table_lookup(q, "minutes") : NULL;
  const gint64 minutes = CLAMP(mv ? g_ascii_strtoll(mv, NULL, 10) : 30, 1, SPOT_KEEP_S / 60);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"now\":%" G_GINT64_FORMAT ",\"minutes\":%" G_GINT64_FORMAT
                         ",\"call\":\"", now, minutes);
  skim_json_append(o, h->cfg.feed_call ? h->cfg.feed_call : "");
  /* the locator whole for a manager, its square for everyone else */
  g_string_append_printf(o, "\",\"locator\":\"%.*s\"", may ? 6 : 4, h->cfg.locator);
  double clat, clon;
  if (map_centre(h->cfg.locator, who != SKIM_HD_WEB_PUBLIC, &clat, &clon)) {
    char la[G_ASCII_DTOSTR_BUF_SIZE], lo[G_ASCII_DTOSTR_BUF_SIZE];
    g_string_append_printf(o, ",\"centre\":{\"lat\":%s,\"lon\":%s}",
                           g_ascii_formatd(la, sizeof la, "%.4f", clat), g_ascii_formatd(lo, sizeof lo, "%.4f", clon));
  }
  g_string_append(o, ",\"spots\":[");
  SpotsJson j = { h, o, now, minutes, 0 };
  skim_hd_spotlog_foreach_newest(h->spot_log, spot_json, &j);
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

/* GET /api/wspr: the WSPR stations heard in the last 24 h (wspr.h); with
 * ?dial=Hz (&since=<unix ms>) that dial's decodes of the last 3 h instead —
 * the WSPR palette polls them. */
static char *web_wspr(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)who; (void)st; (void)type;
  Hd *h = user;
  if (!h->wspr) { return g_strdup("{\"off\":true}"); }
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  const char *d = q ? g_hash_table_lookup(q, "dial") : NULL, *s = q ? g_hash_table_lookup(q, "since") : NULL;
  if (d) {
    const double dial = g_ascii_strtod(d, NULL);
    const gint64 since = s ? g_ascii_strtoll(s, NULL, 10) : 0;
    return skim_hd_wspr_decodes_json(h->wspr, dial > 0 ? dial : 0, since > 0 ? since : 0, now);
  }
  return skim_hd_wspr_stations_json(h->wspr, 24, now);
}

/* GET /api/ft8: the FT8/FT4 decodes of the last 15 min (ft8.h) — ?dial=Hz one
 * dial, &since=<unix ms> the newer ones only (the palette polls). */
static char *web_ft8(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)who; (void)st; (void)type;
  Hd *h = user;
  if (!h->ft8) { return g_strdup("{\"off\":true}"); }
  const char *d = q ? g_hash_table_lookup(q, "dial") : NULL, *s = q ? g_hash_table_lookup(q, "since") : NULL;
  const double dial = d ? g_ascii_strtod(d, NULL) : 0;
  const gint64 since = s ? g_ascii_strtoll(s, NULL, 10) : 0;
  return skim_hd_ft8_decodes_json(h->ft8, dial > 0 ? dial : 0, since > 0 ? since : 0);
}

/* GET /api/js8: the JS8 frames of the last 15 min (js8.h) — ?dial=Hz one
 * dial, &since=<unix ms> the newer ones only (the palette polls). */
static char *web_js8(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)who; (void)st; (void)type;
  Hd *h = user;
  if (!h->js8) { return g_strdup("{\"off\":true}"); }
  const char *d = q ? g_hash_table_lookup(q, "dial") : NULL, *s = q ? g_hash_table_lookup(q, "since") : NULL;
  const double dial = d ? g_ascii_strtod(d, NULL) : 0;
  const gint64 since = s ? g_ascii_strtoll(s, NULL, 10) : 0;
  return skim_hd_js8_frames_json(h->js8, dial > 0 ? dial : 0, since > 0 ? since : 0);
}

/* GET /api/jtty: the JTTY messages of the last 15 min (jtty.h) — ?dial=Hz one
 * dial, &since=<unix ms> the ones updated after it (the palette polls). */
static char *web_jtty(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)who; (void)st; (void)type;
  Hd *h = user;
  if (!h->jtty) { return g_strdup("{\"off\":true}"); }
  const char *d = q ? g_hash_table_lookup(q, "dial") : NULL, *s = q ? g_hash_table_lookup(q, "since") : NULL;
  const double dial = d ? g_ascii_strtod(d, NULL) : 0;
  const gint64 since = s ? g_ascii_strtoll(s, NULL, 10) : 0;
  return skim_hd_jtty_messages_json(h->jtty, dial > 0 ? dial : 0, since > 0 ? since : 0);
}

/* GET /api/ohf: what OHF heard in the last 2 h (ohf.h) — ?dial=Hz one dial,
 * &since=<unix ms> newer only. Sizes only; what was sent (texts, the files'
 * names) for the manager alone (Dan, 2026-12-11). */
static char *web_ohf(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)st; (void)type;
  Hd *h = user;
  if (!h->ohf) { return g_strdup("{\"off\":true}"); }
  const char *d = q ? g_hash_table_lookup(q, "dial") : NULL, *s = q ? g_hash_table_lookup(q, "since") : NULL;
  const double dial = d ? g_ascii_strtod(d, NULL) : 0;
  const gint64 since = s ? g_ascii_strtoll(s, NULL, 10) : 0;
  return skim_hd_ohf_items_json(h->ohf, dial > 0 ? dial : 0, since > 0 ? since : 0, who == SKIM_HD_WEB_MANAGER);
}

/* GET /api/time: the long-wave time signals (timesig.h) — each station's state,
 * time and how far its seconds are from the reference's; ?hours=1…48 their
 * minutes too, ?ref=<station> compared with that one; with the NTP server's
 * state, its clients' addresses for the manager alone. From outside every
 * time is a whole millisecond. ?scope=<station>&since=<n>: what that station's
 * decoder sees, for the waterfall's palette TIME. ?minute=1: the minute's
 * symbols as they come, for the page's tape. */
static char *web_time(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)st; (void)type;
  Hd *h = user;
  if (!h->timesig) { return g_strdup("{\"on\":false}"); }
  const char *hs = q ? g_hash_table_lookup(q, "hours") : NULL, *ref = q ? g_hash_table_lookup(q, "ref") : NULL;
  const char *scope = q ? g_hash_table_lookup(q, "scope") : NULL, *since = q ? g_hash_table_lookup(q, "since") : NULL;
  if (q && g_hash_table_lookup(q, "minute")) { return skim_hd_timesig_minute_json(h->timesig); }
  if (scope) {
    return skim_hd_timesig_scope_json(h->timesig, scope, since ? g_ascii_strtoll(since, NULL, 10) : G_MININT64, who == SKIM_HD_WEB_PUBLIC,
                                      g_get_real_time());
  }
  const guint64 hours = hs ? g_ascii_strtoull(hs, NULL, 10) : 0;
  char *full = skim_hd_timesig_json(h->timesig, (guint)MIN(hours, 48u), ref, who == SKIM_HD_WEB_PUBLIC, g_get_real_time());
  if (who == SKIM_HD_WEB_PUBLIC) { return full; }            /* the home network's own service */
  char *ntp = skim_hd_ntpd_json(h->ntpd, who == SKIM_HD_WEB_MANAGER);
  char *with = g_strdup_printf("{\"ntp\":%s,%s", ntp, full + 1);
  g_free(ntp);
  g_free(full);
  return with;
}

/* The NTP server's time: the averaged clock of the time signals (its thread). */
static void ntp_clock(gint64 raw_us, SkimNtpTime *o, gpointer user) {
  /* RFC 5905's names where it has one; the clocks it does not know by their own */
  static const char REF[SKIM_TS_N][5] = { "RTZ", "MSF", "WWVB", "RBU", "DCF", "DCF", "TDF", "PCSK" };
  SkimTimesigNow t;
  memset(o, 0, sizeof *o);
  if (!skim_hd_timesig_now(user, raw_us, &t)) { return; }
  o->on = TRUE;
  o->leap = t.leap;
  o->utc_us = t.utc_us;
  o->disp_us = 3 * t.sigma_us;
  o->ref_us = t.utc_us - 1e6 * t.age_s;
  memcpy(o->refid, REF[t.best], sizeof o->refid);
}

/* GET /api/ohf/saved[?day=YYYYMMDD] (the manager's, web.c checks): the days
 * kept, or one day's frames, texts and files */
static char *web_ohf_saved(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)who; (void)type;
  Hd *h = user;
  if (!h->ohf) { return g_strdup("{\"off\":true,\"days\":[]}"); }
  char *j = skim_hd_ohf_saved_json(h->ohf, q ? g_hash_table_lookup(q, "day") : NULL);
  if (!j) {
    *st = 400;
    return g_strdup("{\"error\":\"day=YYYYMMDD\"}");
  }
  return j;
}

static GBytes *web_ohf_file(const char *path, char **name, gpointer user) {
  Hd *h = user;
  return h->ohf ? skim_hd_ohf_file(h->ohf, path, name) : NULL;
}

/* GET /api/extcmp?mode=CW&hours=48[&end=T] (extcmp.h): the extractors against the
 * RBN, hour by hour — spots counted, nothing of the machine */
static char *web_extcmp(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)who; (void)type;
  Hd *h = user;
  if (!h->extcmp) {
    *st = 404;
    return g_strdup("{\"error\":\"no shadow extractor runs\"}");
  }
  const char *m = q ? g_hash_table_lookup(q, "mode") : NULL, *hr = q ? g_hash_table_lookup(q, "hours") : NULL;
  const guint hours = hr ? (guint)CLAMP(g_ascii_strtoll(hr, NULL, 10), 1, 90 * 24) : 48;
  /* end=T: the range ends there (the page's time bar), never after now */
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  const char *en = q ? g_hash_table_lookup(q, "end") : NULL;
  const gint64 end = en ? CLAMP(g_ascii_strtoll(en, NULL, 10), now - 90 * 86400, now) : now;
  return skim_hd_extcmp_json(h->extcmp, m, hours, end);
}

/* GET /api/prop?band=20m[&days=90] (prop.h): the band's openings and their
 * conditions — spots counted, nothing of the machine */
static char *web_prop(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)who; (void)type;
  Hd *h = user;
  const char *band = q ? g_hash_table_lookup(q, "band") : NULL, *d = q ? g_hash_table_lookup(q, "days") : NULL;
  const guint days = d ? (guint)CLAMP(g_ascii_strtoll(d, NULL, 10), 1, 400) : 90;
  char *j = skim_hd_prop_hist_json(h->prop, band, days);
  if (!j) {
    *st = 404;
    return g_strdup("{\"error\":\"no such band\"}");
  }
  return j;
}

/* The beacons over an opening of a band, for its conditions (prop.h). */
static gboolean prop_beacons(guint band, gint64 t0, gint64 t1, SkimHdNcdxfOpening *out, gpointer user) {
  return skim_hd_ncdxf_opening(((Hd *)user)->ncdxf, band, t0, t1, out);
}

/* GET /api/ncdxf?t0=<unix s>&step=<s>&n=<buckets>[&band=20m|all][&call=OH2B]
 * (ncdxf.h): the beacons of a band over those buckets — stats.json's, so the
 * charts stand over one another —, and one beacon on every band; ?now=1 the
 * beacons as they are (the map), ?scope=20m[&since=<seq>] what the detector sees. What was
 * heard on the air; of the station's place the distances in hundreds of km. */
static char *web_ncdxf(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)who; (void)st; (void)type;
  Hd *h = user;
  if (!h->ncdxf) { return skim_hd_ncdxf_json(NULL, NULL, NULL, 0, 0, 0); }
  const char *scope = q ? g_hash_table_lookup(q, "scope") : NULL, *since = q ? g_hash_table_lookup(q, "since") : NULL;
  if (scope || (q && g_hash_table_lookup(q, "now"))) {
    return skim_hd_ncdxf_now_json(h->ncdxf, scope, since ? g_ascii_strtoll(since, NULL, 10) : -1, g_get_real_time());
  }
  const char *t = q ? g_hash_table_lookup(q, "t0") : NULL, *s = q ? g_hash_table_lookup(q, "step") : NULL;
  const char *n = q ? g_hash_table_lookup(q, "n") : NULL, *band = q ? g_hash_table_lookup(q, "band") : NULL;
  const char *call = q ? g_hash_table_lookup(q, "call") : NULL;
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC, old = now - G_GINT64_CONSTANT(800) * 86400;
  const gint64 t0 = t ? CLAMP(g_ascii_strtoll(t, NULL, 10), old, now) : now - 86400;
  const guint step = s ? (guint)CLAMP(g_ascii_strtoll(s, NULL, 10), 60, 31 * 86400) : 720;
  const guint nb = n ? (guint)CLAMP(g_ascii_strtoll(n, NULL, 10), 1, SKIM_NCDXF_MAX_BUCKETS) : 120;
  /* the same question within 20 s gets the same answer (as stats.json's) */
  static struct { char *key, *body; gint64 at; } keep[8];
  static guint next;
  const gint64 mono = g_get_monotonic_time();
  const int b = skim_ncdxf_find(call);
  char *key = g_strdup_printf("%.8s|%d|%" G_GINT64_FORMAT "|%u|%u", band ? band : "", b, t0, step, nb);
  for (guint i = 0; i < G_N_ELEMENTS(keep); i++) {
    if (keep[i].key && !strcmp(keep[i].key, key) && mono - keep[i].at < 20 * G_USEC_PER_SEC) {
      g_free(key);
      return g_strdup(keep[i].body);
    }
  }
  const guint i = next++ % G_N_ELEMENTS(keep);
  g_free(keep[i].key);
  g_free(keep[i].body);
  keep[i].key = key;
  keep[i].at = mono;
  keep[i].body = skim_hd_ncdxf_json(h->ncdxf, band, call, t0, step, nb);
  return g_strdup(keep[i].body);
}

/* GET /api/voacap (voacap.h): ?band=20m&hour=19 the map's layer, ?p=ZD7 a
 * DXCC's day (either with &path=sp|lp&size=s|m|b); else the status. Nothing of this station's place in it but
 * what the prediction itself is. */
static char *web_voacap(GHashTable *q, SkimHdWebWho who, guint *st, const char **type, gpointer user) {
  (void)who; (void)st; (void)type;
  Hd *h = user;
  if (!h->voacap) { return g_strdup("{\"on\":false,\"why\":\"off ([voacap] enabled)\"}"); }
  const char *band = q ? g_hash_table_lookup(q, "band") : NULL, *hr = q ? g_hash_table_lookup(q, "hour") : NULL;
  const char *p = q ? g_hash_table_lookup(q, "p") : NULL;
  const int hour = hr && g_ascii_isdigit(*hr) ? (int)g_ascii_strtoll(hr, NULL, 10) : -1;
  /* ?path=sp|lp&size=s|m|b — the short path and a medium station unless asked */
  const int var = skim_hd_voacap_variant(q ? g_hash_table_lookup(q, "path") : NULL,
                                         q ? g_hash_table_lookup(q, "size") : NULL);
  return skim_hd_voacap_json(h->voacap, band, hour, p && *p ? p : NULL, var);
}

/* A JTTY sender (a reader thread of jtty.c, confirmed and folded there):
 * [filter], then PSK Reporter ([feed] pskreporter has JTTY: mode "JTTY" —
 * no ADIF mode yet, but its map takes it from other receivers; once an hour
 * a band, pskreporter.h; its locator the one kept for the call; 2026-12-20,
 * Dan) and the telnet feed ([feed] telnet decides: "JTTY -12 dB CQ"; never
 * the RBN's port), or the page alone. */
static void jtty_spot(const char *call, double freq_hz, int snr_db, gboolean cq, const char *band, gint64 t,
                      const char *msg, gpointer user) {
  Hd *h = user;
  if (!skim_hd_config_call_pass(&h->cfg, call)) { return; }   /* [filter] */
  if (h->pskr && (h->cfg.pskr_more & SKIM_HD_R_JTTY)) {
    skim_pskr_add(h->pskr, call, NULL, freq_hz, snr_db, "JTTY", band, t);
  }
  digi_min_add(h, band, DM_JTTY, call, snr_db, TRUE);   /* the statistics (folded in jtty.c) */
  spot_msg = msg;
  spot_de = !cq;
  if (h->feed) {
    skim_rbn_feed_spot_digital(h->feed, call, "JTTY", freq_hz, snr_db, cq);   /* tap → the log */
  } else {
    spot_log_add(h, call, "JTTY", freq_hz, snr_db, 0, NULL);
  }
  spot_de = FALSE;
  spot_msg = NULL;
}

/* An OHF sender (a reader thread of ohf.c, folded there): [filter], then
 * the telnet feed ([feed] telnet decides: "OHF  12 dB  CQ"; never the RBN's
 * port; PSK Reporter has its own way, ohf_report), or the page alone. Its message is
 * what was sent and how big, never what (Dan, 2026-12-11). */
/* ---- the inbox (inbox.h): messages to the station's own call ------------------ */

static void inbox_log(const char *mode, const char *from, const char *to, const char *via, const char *band,
                      const char *text) {
  char *t = g_utf8_make_valid(text ? text : "", -1);
  if (g_utf8_strlen(t, -1) > 80) {
    char *cut = g_utf8_offset_to_pointer(t, 79);
    *cut = 0;
    char *u = g_strconcat(t, "…", NULL);
    g_free(t);
    t = u;
  }
  for (char *p = t; *p; p++) {
    if ((guchar)*p < 0x20) { *p = ' '; }
  }
  g_message("inbox: %s on %s, %s → %s%s%s: %s", mode, band ? band : "?", from, to, via && via[0] ? " via " : "",
            via && via[0] ? via : "", t);
  g_free(t);
}

/* js8.c's: is this addressee watched? (under its lock: the list is fixed) */
static gboolean js8_inbox_match(const char *call, gpointer user) {
  Hd *h = user;
  return skim_hd_inbox_match(h->inbox, call);
}

/* … a message to the station put together (js8_inbox.h): into the inbox */
static void js8_inbox_msg(const SkimJs8InboxMsg *m, double freq_hz, const char *band, gpointer user) {
  Hd *h = user;
  const guint fl = ((m->flags & SKIM_JS8_INBOX_PARTIAL) ? SKIM_HD_INBOX_F_PARTIAL : 0u) |
                   ((m->flags & SKIM_JS8_INBOX_CHECKSUM) ? SKIM_HD_INBOX_F_CHECKSUM : 0u) |
                   ((m->flags & SKIM_JS8_INBOX_UNCONFIRMED) ? SKIM_HD_INBOX_F_UNCONFIRMED : 0u);
  const SkimHdInboxIn in = { .t = m->t_ms / 1000, .mode = "JS8", .band = band, .freq_hz = freq_hz, .snr = m->snr,
                             .from = m->from, .to = m->to, .via = m->via, .kind = m->cmd,
                             .text = m->text[0] ? m->text : m->cmd, .flags = fl };
  if (skim_hd_inbox_add(h->inbox, &in)) { inbox_log("JS8", m->from, m->to, m->via, band, in.text); }
}

/* ohf.c's: a text or a file a station sent — into the inbox when to the station */
static void ohf_text(const SkimHdOhfText *m, gpointer user) {
  Hd *h = user;
  if (!h->inbox || !skim_hd_inbox_match(h->inbox, m->dst)) { return; }
  const SkimHdInboxIn in = { .t = m->t, .mode = "OHF", .band = m->band, .freq_hz = m->rf, .snr = (int)lround(m->snr),
                             .from = m->src, .to = m->dst, .kind = m->kind, .text = m->text, .file = m->file,
                             .flags = m->whole ? 0u : SKIM_HD_INBOX_F_INCOMPLETE, .merge = m->link };
  if (skim_hd_inbox_add(h->inbox, &in)) { inbox_log("OHF", m->src, m->dst, NULL, m->band, m->text); }
}

static void ohf_spot(const char *call, double freq_hz, int snr_db, gboolean cq, const char *band, gint64 t,
                     const char *msg, guint alone, gpointer user) {
  (void)t;
  Hd *h = user;
  if (!skim_hd_config_call_pass(&h->cfg, call)) { return; }   /* [filter] */
  spot_msg = msg;
  spot_de = !cq;
  spot_alone = alone;
  for (guint i = 0; i < h->nb; i++) {            /* the statistics: a spot (the decode: ohf_heard) */
    if (strcmp(h->band[i].name, band) == 0) {
      g_mutex_lock(&digi_min_lock);
      h->band[i].dm[DM_OHF].spots++;
      g_mutex_unlock(&digi_min_lock);
    }
  }
  if (h->feed) {
    skim_rbn_feed_spot_digital(h->feed, call, "OHF", freq_hz, snr_db, cq);   /* tap → the log */
  } else {
    spot_log_add(h, call, "OHF", freq_hz, snr_db, 0, NULL);
  }
  spot_alone = 0;
  spot_de = FALSE;
  spot_msg = NULL;
}

/* An OHF station for PSK Reporter (ohf.c's reader: a beacon or a decoded
 * payload, never a header alone; every OHFD frame): [filter], never our own
 * call, then as open-hf-2800's reporter sends it (v0.6.0 pskreporter.rs) —
 * mode OHF2800, OHF500 or OHFD30/60/120, a narrow burst's SNR moved from its
 * 500 Hz to the wide one's (NARROW_SNR_OFFSET_DB 7.8), OHFD's as measured
 * (in 2500 Hz), the dB an int8. [feed] pskreporter decides. */
#define OHF_NARROW_SNR_OFFSET_DB 7.8
static void ohf_report(const char *call, double freq_hz, double snr_db, const char *mode, const char *grid,
                       const char *band, gint64 t, gpointer user) {
  Hd *h = user;
  if (!h->pskr || !(h->cfg.pskr_more & SKIM_HD_R_OHF)) { return; }
  if (!skim_hd_config_call_pass(&h->cfg, call)) { return; }   /* [filter] */
  if (h->cfg.feed_call) {
    char me[16];
    g_strlcpy(me, h->cfg.feed_call, sizeof me);
    char *sl = strchr(me, '-');
    if (sl) { *sl = 0; }
    if (g_ascii_strcasecmp(me, call) == 0) { return; }
  }
  const double db = !strcmp(mode, "OHF500") ? snr_db - OHF_NARROW_SNR_OFFSET_DB : snr_db;
  const int snr = isfinite(db) ? (int)CLAMP(lround(db), -128, 127) : 0;
  skim_pskr_add(h->pskr, call, grid, freq_hz, snr, mode, band, t);
}

/* ---- the igate ([aprsis], [sondehub]; igate.h) ---------------------------------------- */

/* the passcode kept for the call: "set" (it matches), "wrong" (another
 * call's), "none" (no file) — the passcode itself never leaves the file */
static char *aprs_pass_read(void) {
  char *p = skim_hd_config_aprsis_pass_path(), *t = NULL;
  g_file_get_contents(p, &t, NULL, NULL);
  g_free(p);
  if (t) { g_strstrip(t); }
  if (t && !*t) { g_clear_pointer(&t, g_free); }
  return t;
}

static gboolean aprs_pass_ok(const char *call, const char *pass) {
  if (!call || !pass || !*pass) { return FALSE; }
  for (const char *x = pass; *x; x++) {
    if (!g_ascii_isdigit(*x)) { return FALSE; }
  }
  return strlen(pass) <= 5 && (guint)g_ascii_strtoull(pass, NULL, 10) == skim_igate_passcode(call);
}

static const char *aprs_pass_state(const char *call) {
  char *p = aprs_pass_read();
  const char *st = !p ? "none" : aprs_pass_ok(call, p) ? "set" : "wrong";
  g_free(p);
  return st;
}

/* ohfd.org's ownership token (<state>/ionospotter/ohfd_org.token): NULL = none */
static char *ohfd_token_read(void) {
  char *path = skim_hd_config_ohfd_token_path(), *t = NULL;
  if (g_file_get_contents(path, &t, NULL, NULL)) { g_strstrip(t); }
  g_free(path);
  if (t && (strlen(t) < 8 || strlen(t) > 128)) { g_clear_pointer(&t, g_free); }
  return t;
}

/* every 30 s (and at igate_start): the Deep-SNR dials scanned now → the heartbeat's */
static gboolean ohfd_tick(gpointer user) {
  Hd *h = user;
  double d[16];
  const guint n = h->ohf ? skim_hd_ohf_deep_live(h->ohf, d, G_N_ELEMENTS(d)) : 0;
  skim_hd_igate_ohfd_dials(h->igate, d, n);
  return G_SOURCE_CONTINUE;
}

/* what the igate sent, kept by the day (igate_hist.h): opened when there is a
 * history — shown with every one of them off too — and made (make) once one runs */
static void igate_hist_open(Hd *h, gboolean make) {
  if (h->ighist) { return; }
  char *p = g_build_filename(g_get_user_state_dir(), "ionospotter", "igate-hist.tsv", NULL);
  if (make || g_file_test(p, G_FILE_TEST_EXISTS)) {
    h->ighist = skim_igate_hist_open(p, g_get_real_time() / G_USEC_PER_SEC);
  }
  g_free(p);
}

static void igate_sent(SkimIgateSent kind, gint64 id, gint64 t, const char *text, gpointer user) {
  skim_igate_hist_add(user, kind, t);
  skim_igate_hist_message(user, kind, id, t, text);
}

/* (Re)start the igate from h->cfg (at the start, and when the page sets the
 * passcode or the token): APRS-IS only with a call and its passcode, SondeHub
 * and ohfd.org only with [feed] call and a locator — else why, for the page */
static void igate_start(Hd *h) {
  const SkimHdConfig *c = &h->cfg;
  g_rw_lock_writer_lock(&h->igate_rw);          /* no thread is inside it while it goes */
  g_clear_pointer(&h->igate, skim_hd_igate_free);
  g_rw_lock_writer_unlock(&h->igate_rw);
  g_clear_pointer(&h->aprs_why, g_free);
  g_clear_pointer(&h->sh_why, g_free);
  g_clear_pointer(&h->od_why, g_free);
  if (h->od_tick) {
    g_source_remove(h->od_tick);
    h->od_tick = 0;
  }
  const gboolean want_a = c->aprsis_on && c->route[SKIM_HD_TO_APRSIS] != 0;
  const gboolean want_s = c->sondehub_on && (c->route[SKIM_HD_TO_SONDEHUB] & SKIM_HD_R_OHF) != 0;
  const gboolean want_o = c->ohfd_on;           /* the route only says whether frames go too */
  const char *mute = synthetic_mute(c) ? SYNTHETIC_WHY : NULL;
  igate_hist_open(h, FALSE);
  if (!want_a && !want_s && !want_o) { return; }
  char *call = skim_hd_config_aprsis_call(c), *pass = want_a ? aprs_pass_read() : NULL;
  if (want_a) {
    char base[16] = "";
    if (call) {
      g_strlcpy(base, call, sizeof base);
      base[strcspn(base, "-")] = 0;
    }
    h->aprs_why = mute ? g_strdup(mute)
                : !call ? g_strdup("no call: [aprsis] call or [feed] call")
                : !pass ? g_strdup("no passcode: Settings → Spots out → APRS-IS")
                : !aprs_pass_ok(call, pass) ? g_strdup_printf("the passcode is not %s's", base)
                : NULL;
    if (h->aprs_why) { g_warning("aprs-is: off — %s", h->aprs_why); }
  }
  char sq[5] = "";
  if (strlen(c->locator) >= 4) { memcpy(sq, c->locator, 4); }
  if (want_s && mute) {
    h->sh_why = g_strdup(mute);
    g_warning("sondehub: off — %s", h->sh_why);
  } else if (want_s && (!c->feed_call || !*c->feed_call || !sq[0])) {
    h->sh_why = g_strdup_printf("needs %s", !c->feed_call || !*c->feed_call ? (sq[0] ? "Call" : "Call and Locator")
                                                                             : "Locator");
    g_warning("sondehub: off — %s", h->sh_why);
  }
  char *ocall = want_o && c->feed_call ? g_ascii_strup(c->feed_call, -1) : NULL;
  if (ocall) { g_strstrip(ocall); }
  if (want_o) {
    h->od_why = mute ? g_strdup(mute)
              : !ocall || !*ocall || !sq[0] ? g_strdup_printf("needs %s", !ocall || !*ocall ? (sq[0] ? "Call" : "Call and Locator")
                                                                                           : "Locator")
              : !skim_igate_ohfd_call(ocall) ? g_strdup_printf("ohfd.org does not take %s as a call", ocall)
              : NULL;
    if (h->od_why) { g_warning("ohfd.org: off — %s", h->od_why); }
  }
  char *otok = want_o && !h->od_why ? ohfd_token_read() : NULL;
  igate_hist_open(h, (want_a && !h->aprs_why) || (want_s && !h->sh_why) || (want_o && !h->od_why));
  const SkimHdIgateConfig ic = {
    .aprs = want_a && !h->aprs_why, .call = call, .passcode = pass, .server = c->aprsis_server,
    .sondehub = want_s && !h->sh_why, .sondehub_url = c->sondehub_url, .uploader = c->feed_call, .grid4 = sq,
    .ohfd = want_o && !h->od_why, .ohfd_url = c->ohfd_url, .ohfd_call = ocall, .ohfd_web_url = c->ohfd_web_url,
    .ohfd_rig = c->ohfd_rig, .ohfd_antenna = c->ohfd_antenna, .ohfd_token = otok,
    .ohfd_spots = (c->route[SKIM_HD_TO_OHFD] & SKIM_HD_R_OHF) != 0,
    .version = "IonoSpotter " SKIMMER_VERSION, .sent = igate_sent, .sent_user = h->ighist,
  };
  if (ic.aprs || ic.sondehub || ic.ohfd) {
    SkimHdIgate *ig = skim_hd_igate_new(&ic);
    g_rw_lock_writer_lock(&h->igate_rw);
    h->igate = ig;
    g_rw_lock_writer_unlock(&h->igate_rw);
    if (ic.aprs) {
      char *m = skim_hd_route_modes(c->route[SKIM_HD_TO_APRSIS]);
      g_message("aprs-is: %s → APRS-IS as %s (%s)", m, call, c->aprsis_server ? c->aprsis_server : SKIM_IGATE_APRS_HOST);
      g_free(m);
    }
    if (ic.sondehub) { g_message("sondehub: OHFD balloons → SondeHub as %s from %s", c->feed_call, sq); }
    if (ic.ohfd) {
      g_message("ohfd.org: %s from %s → %s while OHFD is scanned%s%s", ocall, sq, c->ohfd_url ? c->ohfd_url : SKIM_IGATE_OHFD_URL,
                ic.ohfd_spots ? ", its frames as spots" : " (heartbeats only)", otok ? ", with the token" : "");
      ohfd_tick(h);
      h->od_tick = g_timeout_add_seconds(30, ohfd_tick, h);
    }
  }
  if (otok) { memset(otok, 0, strlen(otok)); }
  g_free(otok);
  g_free(ocall);
  g_free(call);
  g_free(pass);
}

/* status.json "aprsis" / "sondehub" / "ohfd_org" (0 / 1 / 2): the igate's, or
 * {"state":"off","why"} when wanted but not running, or null */
static char *igate_status_json(Hd *h, int which, gboolean manager) {
  const char *why = which == 0 ? h->aprs_why : which == 1 ? h->sh_why : h->od_why;
  if (why) {
    char *j = skim_json_str(why), *o = g_strdup_printf("{\"state\":\"off\",\"why\":\"%s\"}", j);
    g_free(j);
    return o;
  }
  return which == 0 ? skim_hd_igate_aprs_json(h->igate, manager)
       : which == 1 ? skim_hd_igate_sondehub_json(h->igate, manager) : skim_hd_igate_ohfd_json(h->igate, manager);
}

/* the sender's call as [filter] and our own call see it: the SSID left out */
static gboolean igate_pass(Hd *h, const char *call) {
  char b[24];
  g_strlcpy(b, call ? call : "", sizeof b);
  b[strcspn(b, "-")] = 0;
  return b[0] && skim_hd_config_call_pass(&h->cfg, b);
}

/* an OHFD frame (ohf.c's reader): by its schema to APRS-IS, a balloon to SondeHub, each to ohfd.org */
static void ohf_deep_frame(const SkimHdOhfDeep *d, gpointer user) {
  Hd *h = user;
  const guint sinks = ((h->cfg.route[SKIM_HD_TO_APRSIS] & SKIM_HD_R_OHF) ? SKIM_IGATE_TO_APRS : 0) |
                      ((h->cfg.route[SKIM_HD_TO_SONDEHUB] & SKIM_HD_R_OHF) ? SKIM_IGATE_TO_SONDEHUB : 0) |
                      ((h->cfg.route[SKIM_HD_TO_OHFD] & SKIM_HD_R_OHF) ? SKIM_IGATE_TO_OHFD : 0);
  if (!sinks || !igate_pass(h, d->call)) { return; }
  const SkimIgateOhfd e = { .mode = d->tier, .rf_hz = d->rf, .snr_db = d->snr, .drift = d->drift, .call = d->call,
                            .grid = d->grid, .has_pwr = d->has_pwr, .pwr_dbm = d->pwr, .seq = d->seq,
                            .schema = d->schema, .payload = d->payload };
  g_rw_lock_reader_lock(&h->igate_rw);
  if (h->igate) { skim_hd_igate_ohfd(h->igate, &e, d->band, d->start, sinks); }
  g_rw_lock_reader_unlock(&h->igate_rw);
}

/* a DGRAM on OHF's APRS stream: its TNC2 frame re-pathed under our call */
static void ohf_aprs(const char *src, const guint8 *info, gsize n, const char *band, gpointer user) {
  (void)band;
  Hd *h = user;
  if (!(h->cfg.route[SKIM_HD_TO_APRSIS] & SKIM_HD_R_OHF) || !igate_pass(h, src)) { return; }
  g_rw_lock_reader_lock(&h->igate_rw);
  if (h->igate) { skim_hd_igate_tnc2(h->igate, src, info, n); }
  g_rw_lock_reader_unlock(&h->igate_rw);
}

/* JS8's @APRSIS message whole (js8.c → js8_aprs.c): a GRID's position or a CMD's APRS message */
static void js8_aprs(const char *from, const char *cmd, const char *payload, double freq_hz, int snr_db,
                     const char *band, gpointer user) {
  (void)band;
  Hd *h = user;
  if (!(h->cfg.route[SKIM_HD_TO_APRSIS] & SKIM_HD_R_JS8) || !igate_pass(h, from)) { return; }
  g_rw_lock_reader_lock(&h->igate_rw);
  if (h->igate && !strcmp(cmd, "GRID")) {
    skim_hd_igate_js8_grid(h->igate, from, payload, freq_hz, snr_db);
  } else if (h->igate && !strcmp(cmd, "CMD")) {
    skim_hd_igate_js8_cmd(h->igate, from, payload);
  }
  g_rw_lock_reader_unlock(&h->igate_rw);
}

/* An OHF burst whose header was read (ohf.c's reader): the statistics' calls decoded, its SNR */
static void ohf_heard(const char *call, const char *band, double snr_db, gpointer user) {
  Hd *h = user;
  if (!skim_hd_config_call_pass(&h->cfg, call)) { return; }
  digi_min_add(h, band, DM_OHF, call, snr_db, FALSE);
}

/* A station JS8 heard sending (a decoder thread of js8.c, folded there):
 * [filter], then — confirmed only — PSK Reporter ([js8] upload) and the
 * telnet feed (never the RBN's port); a deep call not confirmed yet, or
 * [js8] feed=false, or no feed: the page alone. */
static void js8_spot(const char *call, double freq_hz, int snr_db, gboolean cq, const char *band,
                     const char *grid, gint64 t, gboolean confirmed, const char *msg, guint alone,
                     gpointer user) {
  Hd *h = user;
  if (!skim_hd_config_call_pass(&h->cfg, call)) { return; }   /* [filter] */
  if (confirmed && h->pskr && h->cfg.js8_upload) {        /* [feed] pskreporter has JS8 */
    skim_pskr_add(h->pskr, call, grid, freq_hz, snr_db, "JS8", band, t);
  }
  spot_msg = msg;
  spot_de = !cq;
  spot_alone = alone;
  if (confirmed && h->feed) {                              /* [feed] telnet decides the line */
    skim_rbn_feed_spot_digital(h->feed, call, "JS8", freq_hz, snr_db, cq);   /* tap → the log */
  } else {
    spot_log_add(h, call, "JS8", freq_hz, snr_db, 0, NULL);
  }
  spot_de = FALSE;
  spot_msg = NULL;
  spot_alone = 0;
}

/* A WSPR decode (wspr.c's decoder thread): [filter], then the page alone —
 * the spot log, so the map and the DX cluster show it as they show FT8
 * (Dan, 2026-11-28: WSPR was in the bands table only); never the telnet
 * feed nor the RBN's port, WSPRnet takes WSPR its own way. Once a call and
 * band in 10 min, as FT8: a station sends every few cycles. */
#define WSPR_FOLD_S 600
static gboolean wspr_fold_old(gpointer k, gpointer v, gpointer now) {
  (void)k;
  return GPOINTER_TO_UINT(now) - GPOINTER_TO_UINT(v) >= WSPR_FOLD_S;
}
static void wspr_spot(const SkimWsprSpot *s, gpointer user) {
  Hd *h = user;
  if (!skim_hd_config_call_pass(&h->cfg, s->call)) { return; }   /* [filter] */
  const guint now = (guint)(g_get_real_time() / G_USEC_PER_SEC);
  digi_min_add(h, s->band, DM_WSPR, s->call, s->snr, FALSE);   /* the statistics: heard */
  if (g_hash_table_size(h->wspr_fold) > 4096) {
    g_hash_table_foreach_remove(h->wspr_fold, wspr_fold_old, GUINT_TO_POINTER(now));
  }
  char *key = g_strdup_printf("%s %s", s->call, s->band);
  gpointer last;
  if (g_hash_table_lookup_extended(h->wspr_fold, key, NULL, &last) && now - GPOINTER_TO_UINT(last) < WSPR_FOLD_S) {
    g_free(key);
    return;
  }
  g_hash_table_replace(h->wspr_fold, key, GUINT_TO_POINTER(now));
  g_mutex_lock(&digi_min_lock);                /* … and spotted               */
  for (guint i = 0; i < h->nb; i++) {
    if (strcmp(h->band[i].name, s->band) == 0) { h->band[i].dm[DM_WSPR].spots++; }
  }
  g_mutex_unlock(&digi_min_lock);
  if (h->pskr && (h->cfg.pskr_more & SKIM_HD_R_WSPR)) {   /* [feed] pskreporter has WSPR */
    /* the slot's start (s->t), as WSJT-X reports it — not the decode's time,
     * 2 min later, which put the spot in the next slot on PSK Reporter */
    skim_pskr_add(h->pskr, s->call, s->grid, s->freq_hz, s->snr, "WSPR", s->band, s->t);
  }
  char msg[48];                                /* as WSJT-X prints it: call grid dBm */
  g_snprintf(msg, sizeof msg, "%s%s%s %d", s->call, s->grid[0] ? " " : "", s->grid, s->dbm);
  spot_msg = msg;
  spot_alone = s->alone;
  if (h->feed) {
    skim_rbn_feed_spot_digital(h->feed, s->call, "WSPR", s->freq_hz, s->snr, FALSE);   /* tap → the log */
  } else {
    spot_log_add(h, s->call, "WSPR", s->freq_hz, s->snr, 0, NULL);
  }
  spot_msg = NULL;
  spot_alone = 0;
}

/* A cycle of an FT8/FT4 dial that takes both antennas ([phase] digital;
 * a thread of ft8.c): the window's own measure of B against A to the
 * band's combiner — it picks the digital modes' reference antenna there
 * (pipeline.h) — and the cycle to the data log (datalog.h, "digi"). */
static void ft8_cycle(const SkimHdFt8Cycle *c, gpointer user) {
  Hd *h = user;
  if (c->band >= h->nb) { return; }
  Band *b = &h->band[c->band];
  SkimPipeline *p = b->dec[M_CW].p ? b->dec[M_CW].p : b->dec[M_RTTY].p;
  gint ref = -1;
  if (p) {
    if (!c->merged) { skim_pipeline_phase_ref_hint(p, c->lo_hz, c->hi_hz, c->win_ba_db); }
    SkimPipelinePhaseWin win[SKIM_PIPELINE_WIN_MAX];
    const guint nw = skim_pipeline_phase_wins(p, win, G_N_ELEMENTS(win));
    for (guint i = 0; i < nw; i++) {
      if (win[i].lo_hz == c->lo_hz && win[i].hi_hz == c->hi_hz) { ref = win[i].ref; }
    }
  }
  /* merged: the cycle the three decoded, kept for Statistics → Phasing (a
   * worker's band at its hub: merged there from the worker's lines) */
  if (c->merged) { skim_digi_hist_add(b->dhist, SKIM_DIGI_HIST_FT8, c->start_ms, c->n, c->snr_ba_db, c->snr_n); }
  /* a line a cycle: merged decoding's when the three have decoded it */
  if ((!h->dlog && !h->spotdb && !worker_up(h)) || c->merged != (b->ft8_div == SKIM_FT8_DIV_MERGED)) { return; }
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "\"mode\":\"%s\",", c->mode);
  dl_khz(o, "dial", c->dial_hz);
  g_string_append_printf(o, ",\"cycle\":%" G_GINT64_FORMAT, c->start_ms);
  dl_num(o, "win_ba_db", c->win_ba_db, "%.1f");
  g_string_append_printf(o, ",\"win_bins\":%u", c->win_bins);
  if (ref >= 0) { g_string_append_printf(o, ",\"ref\":\"%s\"", ref ? "b" : "a"); }
  if (c->merged) {
    /* who decoded the cycle's messages: s the combination, a, b */
    static const char *const WHO[8] = { "", "s", "a", "sa", "b", "sb", "ab", "sab" };
    guint all = 0;
    g_string_append(o, ",\"by\":{");
    for (guint k = 1, first = 1; k < 8; k++) {
      all += c->n[k];
      if (!c->n[k]) { continue; }
      g_string_append_printf(o, "%s\"%s\":%u", first ? "" : ",", WHO[k], c->n[k]);
      first = 0;
    }
    g_string_append_printf(o, "},\"all\":%u", all);
    dl_num(o, "snr_ba_db", c->snr_ba_db, "%.1f");
    g_string_append_printf(o, ",\"snr_n\":%u", c->snr_n);
  }
  phase_event(h, b->name, "digi", o->str);
  g_string_free(o, TRUE);
}

/* A period of a JS8 dial decoded on both antennas beside the combination
 * ([phase] digital = merged; a thread of js8.c) that holds a frame: who
 * decoded what, to the data log (datalog.h, "digi") — most periods of a JS8
 * window hold nothing, and those are not written. */
static void js8_cycle(const SkimHdJs8Cycle *c, gpointer user) {
  Hd *h = user;
  if (c->band >= h->nb) { return; }
  /* every period the three decoded, empty ones too: kept for Statistics → Phasing */
  skim_digi_hist_add(h->band[c->band].dhist, SKIM_DIGI_HIST_JS8, c->start_ms, c->n, c->snr_ba_db, c->snr_n);
  if (!h->dlog && !h->spotdb && !worker_up(h)) { return; }
  static const char *const WHO[8] = { "", "s", "a", "sa", "b", "sb", "ab", "sab" };
  guint all = 0;
  for (guint k = 1; k < 8; k++) { all += c->n[k]; }
  if (!all) { return; }
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "\"mode\":\"JS8\",\"sub\":\"%s\",", c->sub);
  dl_khz(o, "dial", c->dial_hz);
  g_string_append_printf(o, ",\"cycle\":%" G_GINT64_FORMAT ",\"by\":{", c->start_ms);
  for (guint k = 1, first = 1; k < 8; k++) {
    if (!c->n[k]) { continue; }
    g_string_append_printf(o, "%s\"%s\":%u", first ? "" : ",", WHO[k], c->n[k]);
    first = 0;
  }
  g_string_append_printf(o, "},\"all\":%u", all);
  dl_num(o, "snr_ba_db", c->snr_ba_db, "%.1f");
  g_string_append_printf(o, ",\"snr_n\":%u", c->snr_n);
  phase_event(h, h->band[c->band].name, "digi", o->str);
  g_string_free(o, TRUE);
}

/* A station FT8/FT4 heard sending (a decoder thread of ft8.c, already folded
 * there): [filter], then PSK Reporter ([ft8] upload: once an hour a band and
 * mode, pskreporter.h) and the telnet feed — never the RBN's port — or, with
 * [ft8] feed=false or no feed, the page alone. */
static void ft8_spot(const char *call, const char *mode, double freq_hz, int snr_db, gboolean cq,
                     const char *band, const char *grid, gint64 t, const char *msg, guint alone,
                     gpointer user) {
  Hd *h = user;
  if (!skim_hd_config_call_pass(&h->cfg, call)) { return; }   /* [filter] */
  if (h->pskr && h->cfg.ft8_upload && (h->cfg.route[SKIM_HD_TO_PSKR] & skim_hd_mode_bit(mode))) {
    skim_pskr_add(h->pskr, call, grid, freq_hz, snr_db, mode, band, t);
  }
  spot_msg = msg;
  spot_de = !cq;
  spot_alone = alone;
  if (h->feed) {                                           /* [feed] telnet decides the line */
    skim_rbn_feed_spot_digital(h->feed, call, mode, freq_hz, snr_db, cq);   /* tap → the log */
  } else {
    spot_log_add(h, call, mode, freq_hz, snr_db, 0, NULL);
  }
  spot_de = FALSE;
  spot_msg = NULL;
  spot_alone = 0;
}

/* FT8/FT4 to the RBN (a decoder thread of ft8.c, a dial's clean messages of
 * a cycle, unfolded): [feed] rbn, [filter], then WSJT-X's Status and Decodes
 * to the Aggregator's FT# tab — it spots CQ and "call call R-report" itself,
 * once a call and band in 10 min (RBN.md "FT8 and FT4"). A message's sender
 * is a whole call there (skim_ft8_sender), never a hashed one. */
static int ft8_dial_cmp(const void *a, const void *b) {
  const SkimFt8Dial *x = a, *y = b;
  return x->dial_hz < y->dial_hz ? -1 : x->dial_hz > y->dial_hz ? 1 : (int)x->mode - (int)y->mode;
}

static void ft8_rbn(const char *band, SkimFt8Mode mode, double dial_hz, const SkimFt8Decode *d, guint n,
                    gpointer user) {
  Hd *h = user;
  if (!h->wsjtx || !(h->cfg.route[SKIM_HD_TO_RBN] & skim_hd_mode_bit(skim_ft8_mode_name(mode)))) { return; }
  SkimHdWsjtxDecode *o = g_new(SkimHdWsjtxDecode, n);
  guint k = 0;
  for (guint i = 0; i < n; i++) {
    if (!skim_hd_config_call_pass(&h->cfg, d[i].call)) { continue; }   /* [filter] */
    o[k++] = (SkimHdWsjtxDecode){ .t_ms = d[i].t_ms, .snr = d[i].snr, .dt = d[i].dt, .df = d[i].df,
                                  .msg = d[i].msg };
  }
  if (k) { skim_hd_wsjtx_batch(h->wsjtx, band, mode == SKIM_FT8_MODE_FT4, dial_hz, o, k); }
  g_free(o);
}

/* Every spot the feed sends (the spotting thread): into the log (a
 * worker's goes up the link to its hub from there). */
static void feed_tap(const char *call, const char *mode, double freq_hz, double snr_db,
                     double speed, const SkimRbnPhase *phase, gpointer user) {
  Hd *h = user;
  spot_log_add(h, call, mode, freq_hz, snr_db, speed, phase);
  /* [feed] pskreporter with CW/RTTY: a spot this receiver made (its
   * pipelines', its workers' — not a peer's), once an hour a band and mode
   * (pskreporter.h) */
  const guint mb = skim_hd_mode_bit(mode);
  if (h->pskr && !spot_peer && (mb & (SKIM_HD_R_CW | SKIM_HD_R_RTTY) & h->cfg.pskr_more)) {
    for (guint i = 0; i < h->nb; i++) {
      if (fabs(freq_hz - h->band[i].centre_hz) <= h->cfg.band[i].rate / 2.0) {
        skim_pskr_add(h->pskr, call, NULL, freq_hz, (int)lround(snr_db), mode, h->band[i].name,
                      g_get_real_time() / G_USEC_PER_SEC);
        break;
      }
    }
  }
}

/* Every 10 s a worker tells its hub how its bands do (STAT) and its whole
 * status (STATUS) — the hub's page and history show them. */
static void worker_report(Hd *h) {
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < h->nb; i++) {
    for (guint k = 0; k < M_N; k++) {
      Dec *d = &h->band[i].dec[k];
      if (!d->p) { continue; }
      BandStat bs;
      band_stat(d, &bs);
      g_string_append_printf(o, "STAT %s %s %u %u %u %" G_GUINT64_FORMAT "\n", h->band[i].name,
                             MODE_KEY[k], bs.channels, bs.active, bs.stations, bs.spots);
      if (skim_pipeline_shadow_name(d->p, 0) || skim_pipeline_shadow_name(d->p, 1)) {
        const char *x0 = skim_pipeline_extractor_name(d->p), *x1 = skim_pipeline_shadow_name(d->p, 0),
                   *x2 = skim_pipeline_shadow_name(d->p, 1);
        g_string_append_printf(o, "XROLES %s %s %s %s\n", k == M_CW ? "CW" : "RTTY", x0 ? x0 : "-", x1 ? x1 : "-",
                               x2 ? x2 : "-");
      }
    }
  }
  g_mutex_lock(&h->snap_lock);
  if (h->snap_json) { g_string_append_printf(o, "STATUS %s\n", h->snap_json); }
  g_mutex_unlock(&h->snap_lock);
  char *log = skim_log_ring_since(&h->log_seq);  /* its log, at the hub (LOG) */
  if (log) {
    for (char *l = log, *nl; *l; l = nl + 1) {
      nl = strchr(l, '\n');
      g_string_append(o, "LOG ");
      g_string_append_len(o, l, nl - l + 1);
    }
    g_free(log);
  }
  skim_iq_source_hub_send(h->src, o->str);
  g_string_free(o, TRUE);
}

/* A peer's CQ spot (peers thread): out on our feed, unless it is a duplicate
 * of what went out already (ours or another peer's). */
static void peer_spot(const char *peer, const char *call, const char *mode, double freq_hz,
                      double snr_db, double speed, gpointer user) {
  Hd *h = user;
  /* a peer's FT8/FT4/JS8 CQ: a digital line on the telnet feed, never on the
   * RBN Aggregator's port (as our own) — not a "0 BPS CQ" CW-style line */
  const gboolean digi = g_strcmp0(mode, "FT8") == 0 || g_strcmp0(mode, "FT4") == 0 ||
                        g_strcmp0(mode, "JS8") == 0 || g_strcmp0(mode, "JTTY") == 0 ||
                        g_strcmp0(mode, "OHF") == 0;
  if (!skim_hd_config_call_pass(&h->cfg, call)) { return; }           /* [filter] */
  if (digi && !h->feed) { return; }                  /* the RBN port takes none */
  spot_origin = peer;
  spot_peer = TRUE;
  if (digi) {
    skim_rbn_feed_spot_digital(h->feed, call, mode, freq_hz, snr_db, TRUE);
  } else {
    skim_rbn_feed_spot_external(h->feed ? h->feed : h->rbn, call, mode, freq_hz, snr_db, speed);
  }
  spot_origin = NULL;
  spot_peer = FALSE;
}

static gboolean on_signal(gpointer user) {
  g_message("signal — stopping");
  g_main_loop_quit(((Hd *)user)->loop);
  return G_SOURCE_REMOVE;
}

/* Every extractor's spot, the one in use and its shadows (engine thread):
 * to the comparison against the RBN, at the wall clock's second */
static void xspot_cb(int slot, const char *extractor, const char *mode, const char *band, const char *call,
                     double freq_hz, double t, gpointer user) {
  (void)t;
  Dec *d = user;
  Hd *h = d->hd;
  if (h && h->extcmp) {
    skim_hd_extcmp_spot(h->extcmp, slot, extractor, mode, band, call, freq_hz,
                        g_get_real_time() / G_USEC_PER_SEC);
  } else if (h && worker_up(h)) {                /* a worker: its hub judges them (XSPOT) */
    char n[G_ASCII_DTOSTR_BUF_SIZE];
    char *l = g_strdup_printf("XSPOT %d %s %s %s %s %" G_GINT64_FORMAT " %s\n", slot, extractor, mode, band,
                              g_ascii_formatd(n, sizeof n, "%.1f", freq_hz), g_get_real_time() / G_USEC_PER_SEC, call);
    skim_iq_source_hub_send(h->src, l);
    g_free(l);
  }
}

/* Start one mode of a band: its pipeline on the band's IQ, its logs (the
 * CW ones keep their old names, RTTY's carry "-rtty"). learndir NULL = no
 * tap. RTTY spots the feed only with [feed] rtty. */
static gboolean dec_start(Hd *h, Band *b, guint k, const SkimHdBand *cb, const char *logdir,
                          const char *day, const char *learndir, const char *start,
                          GError **error) {
  const SkimHdConfig *c = &h->cfg;
  Dec *d = &b->dec[k];
  const gboolean rtty = k == M_RTTY;
  const char *sfx = rtty ? "-rtty" : "";
  d->band = b->name;
  d->mode = k;
  d->bin_hz = rtty ? 250.0 : 125.0;
  g_mutex_init(&d->lock);
  d->active = g_hash_table_new_full(NULL, NULL, NULL, g_free);
  d->stations = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  d->snr = g_array_new(FALSE, FALSE, sizeof(float));
  char *dlog = c->decode_log ? g_strdup_printf("%s/decodes-%s%s-%s.log", logdir, b->name,
                                               sfx, day)
                             : NULL;
  char *tap = learndir ? g_strdup_printf("%s/tap-%s%s-%s.log", learndir, b->name, sfx, start)
                       : NULL;
  /* [datalog]: this band's taps into its session (datalog.h) */
  char *dl_name = g_strdup_printf("tap-%s%s.log", b->name, sfx);
  char *dl_tap = skim_hd_datalog_path(h->dlog, SKIM_DL_TAP, dl_name);
  g_free(dl_name);
  if (dl_tap) { g_free(tap); tap = dl_tap; }
  dl_name = g_strdup_printf("decodes-%s%s.log", b->name, sfx);
  char *dl_dec = skim_hd_datalog_path(h->dlog, SKIM_DL_DECODES, dl_name);
  g_free(dl_name);
  if (dl_dec) { g_free(dlog); dlog = dl_dec; }
  dl_name = g_strdup_printf("words-%s%s.map", b->name, sfx);
  char *dl_map = skim_hd_datalog_path(h->dlog, SKIM_DL_WORDS, dl_name);
  g_free(dl_name);
  dl_name = g_strdup_printf("callev-%s%s.jsonl", b->name, sfx);
  char *dl_trace = skim_hd_datalog_path(h->dlog, SKIM_DL_TRACE, dl_name);
  g_free(dl_name);
  SkimPipelineConfig pc = {
    .source = SKIM_PIPELINE_SOURCE_EXTERNAL,
    .host = b->label,
    .iq_rate = cb->rate,
    .center_hz = b->centre_hz,
    .mode = rtty ? SKIM_PIPELINE_MODE_RTTY : SKIM_PIPELINE_MODE_CW,
    .cw_engine = cb->cw_engine,
    .rtty_engine = rtty ? skim_hd_band_rtty_engine(c, cb) : SKIM_RTTY_ENGINE_CLASSIC,
    .ev = c->ev,
    .ev_preset = c->ev_preset,
    .rtty_ev = c->rtty_ev,
    .rtty_ev_preset = c->rtty_ev_preset,
    .ev_shadow = c->ev_shadow,
    .ev_shadow_preset = c->ev_shadow_preset,
    .ev_shadow2 = c->ev_shadow2,
    .ev_shadow2_preset = c->ev_shadow2_preset,
    .rtty_ev_shadow = c->rtty_ev_shadow,
    .rtty_ev_shadow_preset = c->rtty_ev_shadow_preset,
    .threads = c->engine_threads,
    .decode_log_path = dlog,
    /* the local feed relays to the RBN's port; without it the RBN's alone —
     * RTTY too: each one's modes ([feed] telnet, rbn) write the line or not,
     * the page and the archive see it either way */
    .rbn = h->feed ? h->feed : h->rbn,
    .rbn_min_score = c->feed_min_score,
    .rbn_min_hearings = c->feed_min_hearings,
    .rbn_settle_s = c->feed_settle_s,
    .rbn_settle_nodict_s = c->feed_settle_nodict_s,
    .rbn_fresh_s = c->feed_fresh_s,
    .rbn_fold_s = c->feed_fold_s,
    .tap_path = tap,
    .wmap_path = dl_map,
    .ev_trace_path = dl_trace,
    .devlog_dir = h->dlog ? skim_hd_datalog_dir(h->dlog) : NULL,
    .band = b->name,
    /* RTTY publishes what it copies; CW stays off it only when told to */
    .rtty_pairs = rtty || c->suppress_cw_on_rtty ? b->pairs : NULL,
    .call_pass = skim_hd_config_filter_on(c) ? call_pass : NULL,
    .call_pass_user = h,
  };
  /* a phased band (ip=ab): the combiner's settings, [phase] and the band's phase= */
  SkimCombinerConfig phase;
  skim_combiner_config_default(&phase);
  phase.mode = (SkimPhaseMode)(cb->phase_mode >= 0 ? cb->phase_mode : c->phase_mode);
  phase.tc_s = c->phase_tc_s;
  phase.layer2 = c->phase_layer2;
  phase.gate_db = c->phase_gate_db;
  phase.fixed_gain_db = isnan(cb->fixed_gain_db) ? c->phase_fixed_gain_db : cb->fixed_gain_db;
  phase.fixed_phase_deg = isnan(cb->fixed_phase_deg) ? c->phase_fixed_phase_deg : cb->fixed_phase_deg;
  b->ph_mode = b->ph_conf_mode = (gint)phase.mode;
  b->ph_gain = b->ph_conf_gain = phase.fixed_gain_db;
  b->ph_phase = b->ph_conf_phase = phase.fixed_phase_deg;
  b->ph_live = FALSE;
  b->wd_ant = -1;
  memcpy(b->ph_mem, cb->mem, sizeof(b->ph_mem));
  pc.phased = cb->phased;
  pc.phase = cb->phased ? &phase : NULL;
  d->p = skim_pipeline_new(&pc);
  g_free(dlog);
  g_free(tap);
  g_free(dl_map);
  g_free(dl_trace);
  skim_pipeline_set_text_cb(d->p, text_cb, d);
  skim_pipeline_set_station_cb(d->p, station_cb, d);
  skim_pipeline_set_station_gone_cb(d->p, gone_cb, d);
  skim_pipeline_set_feed_cb(d->p, feed_cb, d);
  skim_pipeline_set_state_cb(d->p, state_cb, d);
  d->hd = h;
  if (k == M_CW) { skim_pipeline_set_heard_cb(d->p, heard_cb, d); }   /* the page's not-CQ stations */
  /* [db] candidates and the shadows' events — a worker's into its hub's [db] */
  const gboolean worker = c->source == SKIM_HD_SOURCE_HUB;
  if ((h->spotdb || worker) && h->cfg.db_candidates) { skim_pipeline_set_reject_cb(d->p, reject_cb, d); }
  if (h->spotdb || worker) { skim_pipeline_set_shadow_cb(d->p, shadow_cb, d); }   /* [decode] (rtty_)extractor_shadow */
  {                                              /* the Gated Rule: the RBN's call patterns */
    const char *xn[3] = { skim_pipeline_extractor_name(d->p), skim_pipeline_shadow_name(d->p, 0),
                          skim_pipeline_shadow_name(d->p, 1) };
    for (int q = 0; q < 3; q++) {
      if (xn[q] && strcmp(xn[q], "gated") == 0 && !h->gated_used) {
        if (!worker) {                           /* a worker's waits for its hub's (tick) */
          char *gdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
          skim_hd_patt3ch_start(gdir);
          g_free(gdir);
          h->patt_started = TRUE;
        }
        h->gated_used = TRUE;
      }
    }
  }
  if ((h->extcmp || worker) && (skim_pipeline_shadow_name(d->p, 0) || skim_pipeline_shadow_name(d->p, 1))) {
    /* every extractor's spots, judged against the RBN (extcmp.h) — a
     * worker's by its hub (XSPOT; the roles in worker_report's XROLES) */
    const char *const roles[3] = { skim_pipeline_extractor_name(d->p), skim_pipeline_shadow_name(d->p, 0),
                                   skim_pipeline_shadow_name(d->p, 1) };
    if (h->extcmp) { skim_hd_extcmp_set_roles(h->extcmp, rtty ? "RTTY" : "CW", roles); }
    skim_pipeline_set_xspot_cb(d->p, xspot_cb, d);
  }
  return skim_pipeline_start(d->p, error);
}

/* The bands the feed's spots come from, for its answer to the RBN
 * Aggregator's SKIMMER/SETT: each received CW/RTTY band (a worker's too —
 * its spots go out here) as CW Skimmer reports a segment, 91/96 of its
 * rate around its centre, in kHz, ascending, overlaps merged. NULL = none. */
static int sett_cmp(gconstpointer a, gconstpointer b) {
  const double x = ((const double *)a)[0], y = ((const double *)b)[0];
  return (x > y) - (x < y);
}

/* SKIMMER/SETT's validation level (2026-12-19, Dan: "je možné normal vyměnit
 * za aktuálně používaný typ extraktoru?" — the RBN's node list showed CW
 * Skimmer's "normal", the Aggregator's skimValLevel from our "vlNormal"):
 * [rbn] level as it is; else the extractor most CW bands decode with here
 * (learned's tag turns learned-0.2o once its own dictionary decides; "text"
 * without the evidence extractor); none here — the start before the
 * decoders, a hub whose workers decode its CW (they take its [decode]) — the
 * one the config gives a CW v4 band; no CW at all: CW Skimmer's Normal. */
static char *rbn_level(const Hd *h) {
  const SkimHdConfig *c = &h->cfg;
  if (c->rbn_level) { return g_strdup(c->rbn_level); }
  const char *best = NULL;
  guint best_n = 0;
  for (guint i = 0; i < h->nb; i++) {
    const SkimPipeline *p = h->band[i].dec[M_CW].p;
    if (!p) { continue; }
    const char *x = skim_pipeline_extractor_name(p);
    guint n = 0;
    for (guint j = 0; j < h->nb; j++) {
      const SkimPipeline *q = h->band[j].dec[M_CW].p;
      if (q && g_strcmp0(skim_pipeline_extractor_name(q), x) == 0) { n++; }
    }
    if (n > best_n) {                          /* the most bands; a tie: the first */
      best = x;
      best_n = n;
    }
  }
  if (best) { return g_strdup(best); }
  gboolean cw = FALSE, v4 = FALSE;
  for (guint i = 0; i < c->nb; i++) {
    if (c->band[i].off || !c->band[i].cw) { continue; }
    cw = TRUE;
    v4 = v4 || c->band[i].cw_engine == SKIM_CW_ENGINE_V4;
  }
  return g_strdup(!cw ? "Normal" : v4 && c->ev ? skim_callev_preset_tag(c->ev_preset) : "text");
}

/* What SKIMMER/SETT answers on both ports: the bands of the start with the
 * level now — set again only when the level moved (the Aggregator asks once,
 * after its login; a link handed over a restart keeps what it was told). */
static void sett_refresh(Hd *h) {
  if (!h->sett || !(h->feed || h->rbn)) { return; }
  char *lvl = rbn_level(h);
  if (g_strcmp0(lvl, h->sett_level) == 0) {
    g_free(lvl);
    return;
  }
  if (h->feed) { skim_rbn_feed_set_bands(h->feed, lvl, h->sett); }
  if (h->rbn) { skim_rbn_feed_set_bands(h->rbn, lvl, h->sett); }
  if (h->rbn && h->sett[0]) { g_message("rbn: SKIMMER/SETT answers vl%s %s", lvl, h->sett); }
  g_free(h->sett_level);
  h->sett_level = lvl;
}

/* Every band received, those of all the rotation's sets too: the Aggregator
 * asks once, after its login, and would keep the first set's. */
static char *sett_ranges(const SkimHdConfig *c) {
  double r[SKIM_HD_MAX_BANDS][2];
  guint n = 0;
  for (guint i = 0; i < c->nb && n < SKIM_HD_MAX_BANDS; i++) {
    const SkimHdBand *b = &c->band[i];
    if (b->off || (!b->cw && !b->rtty) || !b->rate) { continue; }
    const double half = b->rate * 91.0 / 96.0 / 2.0;
    r[n][0] = (b->centre_hz - half) / 1000.0;
    r[n][1] = (b->centre_hz + half) / 1000.0;
    n++;
  }
  if (!n) { return NULL; }
  qsort(r, n, sizeof(r[0]), sett_cmp);
  GString *o = g_string_new(NULL);
  double lo = r[0][0], hi = r[0][1];
  for (guint i = 1; i <= n; i++) {
    if (i < n && r[i][0] <= hi) {               /* overlapping: one range */
      if (r[i][1] > hi) { hi = r[i][1]; }
      continue;
    }
    char a[G_ASCII_DTOSTR_BUF_SIZE], z[G_ASCII_DTOSTR_BUF_SIZE];
    g_string_append_printf(o, "%s%s-%s", o->len ? "," : "",
                           g_ascii_formatd(a, sizeof(a), "%.1f", lo),
                           g_ascii_formatd(z, sizeof(z), "%.1f", hi));
    if (i < n) { lo = r[i][0]; hi = r[i][1]; }
  }
  return g_string_free(o, FALSE);
}

/* --db-export DAY[..DAY]: TSV on stdout, packed days unpacked. */
static gint64 utc_day(const char *s) {
  char *iso = g_strdup_printf("%sT00:00:00Z", s);
  GDateTime *d = g_date_time_new_from_iso8601(iso, NULL);
  g_free(iso);
  const gint64 t = d ? g_date_time_to_unix(d) : -1;
  if (d) { g_date_time_unref(d); }
  return t;
}

static int db_export_cli(const SkimHdConfig *c, const char *days) {
  if (!c->db_dir) { g_printerr("db: [db] is off in this config\n"); return EXIT_CONFIG; }
  char **p = g_strsplit(days, "..", 2);
  const gint64 a = utc_day(p[0]), b = p[1] ? utc_day(p[1]) : a;
  g_strfreev(p);
  if (a < 0 || b < a) { g_printerr("db: --db-export YYYY-MM-DD or YYYY-MM-DD..YYYY-MM-DD\n"); return EXIT_CONFIG; }
  guint64 n = 0;
  GError *e = NULL;
  if (!skim_hd_spotdb_export(c->db_dir, a, b + 86399, stdout, &n, &e)) {
    g_printerr("db: %s\n", e->message);
    return 1;
  }
  g_printerr("db: %" G_GUINT64_FORMAT " spots\n", n);
  return 0;
}

/* --own-calls-seed DIR: the station's own dictionary filled from [db] — its
 * own spots (no source: not a peer's, not a worker's) of the 31 UTC days
 * before today, a day file each. A child of the service runs it once, on a
 * first start with no dictionary: the web server's process never opens the
 * database (SPOTDB.md "Reading"). */
static int own_seed_cli(const SkimHdConfig *c, const char *dir) {
  if (!c->db_dir) { g_printerr("own calls: [db] is off in this config\n"); return EXIT_CONFIG; }
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC, today = now / 86400;
  FILE *f = tmpfile();
  if (!f) { g_printerr("own calls: no temporary file: %s\n", g_strerror(errno)); return 1; }
  guint64 n = 0;
  GError *e = NULL;
  if (!skim_hd_spotdb_export(c->db_dir, (today - 31) * 86400, today * 86400 - 1, f, &n, &e)) {
    g_printerr("own calls: %s\n", e->message);
    fclose(f);
    return 1;
  }
  rewind(f);
  SkimOwn *k = skim_own_new(31);
  char line[2048];
  guint64 taken = 0;
  while (fgets(line, sizeof line, f)) {
    if (line[0] == '#') { continue; }
    char **v = g_strsplit(line, "\t", 10);
    int Y, M, D, hh, mm, ss;
    if (g_strv_length(v) >= 9 && !v[8][0] && sscanf(v[1], "%d-%d-%d %d:%d:%d", &Y, &M, &D, &hh, &mm, &ss) == 6) {
      GDateTime *dt = g_date_time_new_utc(Y, M, D, hh, mm, ss);
      if (dt && skim_own_spot(k, (double)g_date_time_to_unix(dt), v[3], g_ascii_strtod(v[2], NULL), v[4])) { taken++; }
      if (dt) { g_date_time_unref(dt); }
    }
    g_strfreev(v);
  }
  fclose(f);
  guint days = 0;
  for (gint64 d = today - 31; d < today; d++) {
    if (!skim_own_history(k, (gint)d + 1) && !days) { continue; }
    if (!skim_own_save_day(k, dir, (gint)d, &e)) {
      g_printerr("own calls: %s\n", e->message);
      skim_own_free(k);
      return 1;
    }
    days++;
  }
  printf("own calls: %" G_GUINT64_FORMAT " of %" G_GUINT64_FORMAT " spots, %u days into %s\n", taken, n, days, dir);
  skim_own_free(k);
  return 0;
}

/* --db-pack: the days older than pack_after_days packed now. */
static int db_pack_cli(const SkimHdConfig *c) {
  if (!c->db_dir || !c->db_pack_after_days) {
    g_printerr("db: [db] is off, or pack_after_days is 0 — nothing to pack\n");
    return EXIT_CONFIG;
  }
  const SkimHdSpotDbOpts o = { c->db_keep_days, FALSE, 0, SKIMMER_VERSION SKIMMER_BUILD, 0 };
  GError *e = NULL;
  SkimHdSpotDb *db = skim_hd_spotdb_open(c->db_dir, &o, &e);
  if (!db) { g_printerr("db: %s\n", e->message); return 1; }
  SkimHdSpotDbStatus a, b;
  skim_hd_spotdb_status(db, &a);
  guint days = 0;
  const gint64 cut = (g_get_real_time() / G_USEC_PER_SEC / 86400 - c->db_pack_after_days) * 86400;
  const gboolean ok = skim_hd_spotdb_pack(db, cut, &days, &e);
  skim_hd_spotdb_status(db, &b);
  if (ok) {
    printf("%u days packed: %" G_GUINT64_FORMAT " spots in %" G_GUINT64_FORMAT " blocks, %.1f B a spot;"
           " spots.db %.1f → %.1f MB\n", days, b.packed_spots, b.blocks,
           b.packed_spots ? (double)b.packed_bytes / (double)b.packed_spots : 0.0, a.bytes / 1e6, b.bytes / 1e6);
  } else {
    g_printerr("db: %s\n", e->message);
  }
  skim_hd_spotdb_status_clear(&a);
  skim_hd_spotdb_status_clear(&b);
  skim_hd_spotdb_free(db);
  return ok ? 0 : 1;
}

/* --db-import FILE…: spots of before into [db] (the service may run beside:
 * SQLite takes one writer at a time and waits for the other). */
static int db_import_cli(const SkimHdConfig *c, char **files) {
  if (!c->db_dir) {
    g_printerr("db: [db] is off in this config — nothing to import into\n");
    return EXIT_CONFIG;
  }
  int rc = 0;
  for (char **f = files; *f; f++) {
    guint64 added = 0, skipped = 0;
    GError *e = NULL;
    if (skim_hd_spotdb_import(c->db_dir, *f, &added, &skipped, &e)) {
      printf("%s: %" G_GUINT64_FORMAT " spots added, %" G_GUINT64_FORMAT " already there\n", *f,
             added, skipped);
    } else {
      g_printerr("db: %s\n", e->message);
      g_clear_error(&e);
      rc = 1;
    }
  }
  return rc;
}

/* the station's own dictionary: today's file every 10 minutes, yesterday's
 * once more at midnight, the days past 31 dropped (memory and files) */
static void own_save(Hd *h) {
  if (!h->own) { return; }
  const gint today = skim_own_day((double)(g_get_real_time() / G_USEC_PER_SEC));
  GError *e = NULL;
  for (gint d = MIN(h->own_saved, today); d <= today; d++) {
    if (!skim_own_save_day(h->own, h->own_dir, d, &e)) {
      g_warning("own calls: %s", e->message);
      g_clear_error(&e);
    }
  }
  if (today != h->own_saved) {
    skim_own_prune(h->own, today, 31);
    GDir *gd = g_dir_open(h->own_dir, 0, NULL);
    const char *name;
    char *cut = NULL;
    GDateTime *ct = g_date_time_new_from_unix_utc((gint64)(today - 31) * 86400);
    cut = g_date_time_format(ct, "%Y%m%d.tsv");
    g_date_time_unref(ct);
    while (gd && (name = g_dir_read_name(gd))) {
      if (strlen(name) == 12 && g_str_has_suffix(name, ".tsv") && strcmp(name, cut) < 0) {
        char *p = g_build_filename(h->own_dir, name, NULL);
        g_unlink(p);
        g_free(p);
      }
    }
    if (gd) { g_dir_close(gd); }
    g_free(cut);
  }
  h->own_saved = today;
}

static gboolean own_tick(gpointer data) {
  own_save(data);
  return G_SOURCE_CONTINUE;
}

typedef struct { char *cfg, *dir; SkimOwn *own; } OwnSeed;

/* a first start: a child fills the day files from [db], then they are read */
static gpointer own_seed_thread(gpointer data) {
  OwnSeed *o = data;
  const char *argv[] = { "/proc/self/exe", "--config", o->cfg, "--own-calls-seed", o->dir, NULL };
  char *out = NULL, *err = NULL;
  int code = -1;
  GError *e = NULL;
  if (skim_hd_spawn_run(argv, NULL, NULL, 900, NULL, &out, &err, &code, &e) && code == 0) {
    const guint nd = skim_own_load_dir(o->own, o->dir);
    g_message("%s(%u days read)", out ? out : "own calls: filled ", nd);
  } else {
    g_message("own calls: not filled from [db]: %s", e ? e->message : err && *err ? err : "?");
  }
  g_clear_error(&e);
  g_free(out);
  g_free(err);
  g_free(o->cfg);
  g_free(o->dir);
  g_free(o);
  return NULL;
}

static void own_start(Hd *h, const SkimHdConfig *c) {
  h->own_dir = g_build_filename(g_get_user_state_dir(), "ionospotter", "own-calls", NULL);
  h->own = skim_own_new(30);
  const guint nd = skim_own_load_dir(h->own, h->own_dir);
  skim_own_set_global(h->own);
  h->own_saved = skim_own_day((double)(g_get_real_time() / G_USEC_PER_SEC));
  g_timeout_add_seconds(600, own_tick, h);
  if (nd) {
    g_message("own calls: %u days of the station's own spots", nd);
  } else if (c->db_dir && h->cfg_path) {
    OwnSeed *o = g_new0(OwnSeed, 1);
    o->cfg = g_strdup(h->cfg_path);
    o->dir = g_strdup(h->own_dir);
    o->own = h->own;
    g_thread_unref(g_thread_new("skim-own-seed", own_seed_thread, o));
  }
}

int main(int argc, char **argv) {
  skim_hd_rp_askpass_main(argc, argv);        /* ssh's askpass: prints, exits */
  skim_gio_types_ready();                     /* before any thread: GLib's type deadlock (gio_types.h) */
  skim_handoff_init();                        /* the telnet sockets of before an exec */
  skim_log_ring_install();
  Hd *h = g_new0(Hd, 1);
  h->rot_set = -1;
  g_mutex_init(&h->rlock);
  h->console_s = -1;
  h->http_port = -1;
  char *cfg = NULL;
  gboolean list_switches = FALSE, check_config = FALSE, fetch_model = FALSE;
  char **db_import = NULL;
  gboolean db_pack = FALSE;
  char *db_export = NULL;
  char *own_seed = NULL;
  gboolean install_service = FALSE, uninstall_service = FALSE, find_radios = FALSE;
  gboolean find_spotters = FALSE, version = FALSE, set_password = FALSE;
  char *rp_cmd = NULL, *rp_board = NULL, *rp_opts = NULL;
  GOptionEntry opts[] = {
    { "config", 'c', 0, G_OPTION_ARG_FILENAME, &cfg,
      "Config file (default ~/.config/ionospotter/headless.ini)", "FILE" },
    { "take-over", 0, 0, G_OPTION_ARG_NONE, &h->take_over,
      "Start even if another client streams from the radio — the first busy one "
      "of [radio] host, when none is idle (first start only)", NULL },
    { "status-every", 's', 0, G_OPTION_ARG_INT, &h->console_s,
      "Console status every N s (0 = off; overrides the config)", "N" },
    { "http-port", 'p', 0, G_OPTION_ARG_INT, &h->http_port,
      "Web status port (0 = off; overrides the config)", "PORT" },
    { "db-pack", 0, 0, G_OPTION_ARG_NONE, &db_pack,
      "Pack the [db] days older than pack_after_days now (the service does it by itself) and exit", NULL },
    { "own-calls-seed", 0, G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_FILENAME, &own_seed,
      "Fill the station's own dictionary DIR from [db] and exit (the service runs it once)", "DIR" },
    { "db-export", 0, 0, G_OPTION_ARG_STRING, &db_export,
      "Write the [db] spots of FROM..TO (YYYY-MM-DD or YYYY-MM-DD..YYYY-MM-DD, UTC; packed days too) to stdout as TSV and exit",
      "DAYS" },
    { "db-import", 0, 0, G_OPTION_ARG_FILENAME_ARRAY, &db_import,
      "Read spots from FILE (an [archive] day file or spots.tsv) into [db] and exit; repeat it for more",
      "FILE" },
    { "check-config", 0, 0, G_OPTION_ARG_NONE, &check_config,
      "Read and check the config and the feed gate, print what would run, and "
      "exit (0 = fine, 2 = not) — no radio is touched", NULL },
    { "fetch-deepcw-model", 0, 0, G_OPTION_ARG_NONE, &fetch_model,
      "Fetch the DeepCW model (e04/deepcw-engine, AGPL-3.0-only, ~15 MB) at the "
      "commit this version pins, check its sha256, install it where the "
      "engine looks, and exit (0 = in place)", NULL },
    { "find-radios", 0, 0, G_OPTION_ARG_NONE, &find_radios,
      "List the Red Pitayas on this LAN (address, receivers, idle or busy) and exit",
      NULL },
    { "find-spotters", 0, 0, G_OPTION_ARG_NONE, &find_spotters,
      "List the ionospotter instances on this LAN (address, name, role, call, "
      "ports) and exit", NULL },
    { "redpitaya", 0, 0, G_OPTION_ARG_STRING, &rp_cmd,
      "The decoder's own Red Pitaya over SSH, then exit: connect (the root password "
      "once, never stored; the decoder's key goes on the board), probe, status, "
      "install (the decoder agent in place of Pavel Demin's two servers; --take-over "
      "even while another client streams), uninstall (Pavel Demin's start.sh back). The "
      "board: HOST after the options, else the first [radio] host", "CMD" },
    { "board", 0, 0, G_OPTION_ARG_STRING, &rp_board,
      "With --redpitaya: which board it is (122-16, 125-14, 125-14-z20, trx-duo) in place of "
      "what the board says and of [rp] board (docs/BOARDS.md)", "KEY" },
    { "board-options", 0, 0, G_OPTION_ARG_STRING, &rp_opts,
      "With --redpitaya install…: one-ip (no second address: IonoSpotter's own bitstream needs "
      "eth0 alone) or two-ips, key-only (SSH takes keys alone) or password, replace-start (even a "
      "start.sh changed by hand, or one the card's boot script checks; it is kept beside); what "
      "is not named stays as the card has it", "LIST" },
    { "install-service", 0, 0, G_OPTION_ARG_NONE, &install_service,
      "Write a systemd user service that runs this program (with --config, "
      "that config) and exit — it starts nothing; the next steps are printed", NULL },
    { "set-password", 0, 0, G_OPTION_ARG_NONE, &set_password,
      "Set the web page's manager password (Settings, Log, every change) from stdin — twice "
      "without echo on a terminal — and exit; a running IonoSpotter takes it at once",
      NULL },
    { "uninstall-service", 0, 0, G_OPTION_ARG_NONE, &uninstall_service,
      "Stop and remove that service and exit (the config stays)", NULL },
    { "list-switches", 0, 0, G_OPTION_ARG_NONE, &list_switches,
      "Print the SKIM_* environment switches the engine reads, and exit", NULL },
    { "version", 'V', 0, G_OPTION_ARG_NONE, &version,
      "Print \"ionospotter <version>\" (a development build: with its commit) and exit",
      NULL },
    { NULL, 0, 0, 0, NULL, NULL, NULL },
  };
  /* for a restart without a supervisor: the command line as given, less
   * --take-over (one-shot: the first start only) */
  GPtrArray *av = g_ptr_array_new();
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "--take-over") != 0) { g_ptr_array_add(av, g_strdup(argv[i])); }
  }
  g_ptr_array_add(av, NULL);
  h->argv = (char **)g_ptr_array_free(av, FALSE);
  GOptionContext *oc = g_option_context_new("— multi-band CW and RTTY spotter on a Red Pitaya, no GUI");
  g_option_context_add_main_entries(oc, opts, NULL);
  GError *err = NULL;
  if (!g_option_context_parse(oc, &argc, &argv, &err)) {
    g_printerr("%s\n", err->message);
    return EXIT_CONFIG;
  }
  g_option_context_free(oc);
  if (version) {
    printf("ionospotter %s%s\n", SKIMMER_VERSION, SKIMMER_BUILD);
    return 0;
  }
  if (list_switches) {
    skim_switches_print_known();
    return 0;
  }
  if (set_password) {
    char *sdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    const int rc = skim_hd_manager_set_password_cli(sdir);
    g_free(sdir);
    return rc;
  }
  if (fetch_model) { return fetch_model_cli(); }
  if (find_radios) { return find_radios_cli(); }
  if (find_spotters) { return find_spotters_cli(); }
  if (install_service || uninstall_service) {
    gboolean ok;
    if (install_service) {
      char *exe = skim_hd_service_exe();
      char *conf = cfg ? g_canonicalize_filename(cfg, NULL) : NULL;
      ok = skim_hd_service_install(exe, conf, &err);
      g_free(conf);
      g_free(exe);
    } else {
      ok = skim_hd_service_uninstall(&err);
    }
    if (!ok) { g_printerr("service: %s\n", err->message); }
    return ok ? 0 : 1;
  }
  h->cfg_path = cfg ? cfg : g_build_filename(g_get_user_config_dir(), "ionospotter",
                                             "headless.ini", NULL);
  if (!g_file_test(h->cfg_path, G_FILE_TEST_EXISTS) && !check_config) {
    /* the radios on the LAN go into it as a comment: where the addresses are */
    char *l = radios_lines("#   ");
    char *note = l[0] ? g_strdup_printf("# On this LAN when this file was written:\n%s", l)
                      : g_strdup("# (no Red Pitaya answered on this LAN when this file was written)\n");
    g_free(l);
    const gboolean wrote = skim_hd_config_write_default(h->cfg_path, note, &err);
    g_free(note);
    if (!wrote) {
      g_printerr("config: %s\n", err->message);
      return EXIT_CONFIG;
    }
    g_message("config: %s did not exist — written with defaults", h->cfg_path);
  }
  SkimHdConfig *c = &h->cfg;
  if (!g_file_get_contents(h->cfg_path, &h->cfg_text, NULL, &err) ||
      !skim_hd_config_parse(c, h->cfg_text, strlen(h->cfg_text), h->cfg_path, &err)) {
    g_printerr("config: %s\n", err->message);
    return EXIT_CONFIG;
  }
  if (rp_cmd) { return redpitaya_cli(rp_cmd, argc > 1 ? argv[1] : NULL, c, h->take_over, rp_board, rp_opts); }
  /* the calls' continents in the spot database (the search's filter) */
  skim_hd_spotdb_set_cont(skim_hd_dxcc_cont, skim_hd_dxcc_sig());
  if (db_import) { return db_import_cli(c, db_import); }
  if (db_pack) { return db_pack_cli(c); }
  if (db_export) { return db_export_cli(c, db_export); }
  if (own_seed) { return own_seed_cli(c, own_seed); }
  if (h->console_s < 0) {
    h->console_s = skim_hd_service_under_systemd() ? 0 : c->console_s >= 0 ? c->console_s : 10;
  }
  if (h->http_port < 0) { h->http_port = c->http_port >= 0 ? c->http_port : 8074; }
  /* [hub] join: an earlier start found the board busy and a hub offering
   * bands — this one starts as that hub's helper */
  g_mutex_init(&h->join_lock);
  if (c->hub_join && c->source == SKIM_HD_SOURCE_HPSDR_P1 && !check_config) {
    char *jp = join_path(), *jt = NULL;
    if (g_file_get_contents(jp, &jt, NULL, NULL)) {
      g_strstrip(jt);
      if (!*jt || !join_apply(h, jt, &err)) {
        g_warning("hub join: %s — this spotter's own config", err ? err->message : "an empty note");
        g_clear_error(&err);
        join_forget();
      }
    }
    g_free(jt);
    g_free(jp);
  } else if (!c->hub_join) {
    join_forget();
  }
  /* A worker: its bands and decoding policy come from its hub — the link
   * first, the hub's fragment merged into this config, then the rest. */
  SkimHubLink *hub_link = NULL;
  char *hub_frag = NULL;
  if (c->source == SKIM_HD_SOURCE_HUB && !check_config) {
    g_message("hub link: looking for the hub (%s) as the worker %s", c->hosts_text, c->hub_name);
    hub_link = skim_hub_link_open(c, 10, &hub_frag, &err);
    if (!hub_link) {
      g_warning("hub link: %s — starting without bands, still looking", err->message);
      g_clear_error(&err);
    } else if (!hub_frag) {
      g_message("hub link: %s has no band for %s — waiting for one",
                skim_hub_link_desc(hub_link), c->hub_name);
    } else {
      char *merged = skim_hd_config_worker_merge(h->cfg_text, strlen(h->cfg_text), hub_frag,
                                                 strlen(hub_frag), &err);
      SkimHdConfig nc;
      if (merged && skim_hd_config_parse(&nc, merged, strlen(merged), h->cfg_path, &err)) {
        skim_hd_config_clear(c);
        *c = nc;
        g_free(h->cfg_text);
        h->cfg_text = merged;
        g_message("hub link: %s assigns %u band%s to %s", skim_hub_link_desc(hub_link), c->nb,
                  c->nb == 1 ? "" : "s", c->hub_name);
      } else {
        g_warning("hub link: the hub's bands do not parse here (%s) — none decoded",
                  err ? err->message : "?");
        g_clear_error(&err);
        g_free(merged);
      }
    }
  }
  if (check_config) {
    printf("%s: fine\n  radio  %s, %u kHz\n", h->cfg_path,
           c->source == SKIM_HD_SOURCE_MOCK ? "mock (no radio)" : c->hosts_text,
           c->rate / 1000);
    for (guint i = 0, rx = 0; i < c->nlisted; i++) {
      const SkimHdBand *b = &c->listed[i];
      char *m = skim_hd_band_modes(b, c->engine);
      char *slot = b->off ? g_strdup("off") : g_strdup_printf("RX%u", ++rx);
      printf("  %-6s %-5s %.1f kHz  %s\n", slot, b->name, b->centre_hz / 1000.0, m);
      g_free(slot);
      g_free(m);
    }
    for (guint s = 0; c->rot_on && s < c->nrot; s++) {      /* [rotation]: what takes turns */
      char *st = skim_rot_start_text(&c->rot[s]);
      printf("  set    %s from %s%s:", c->rot[s].name, st, c->rot[s].weekend ? " (Saturday and Sunday)" : "");
      for (guint i = 0; i < c->nb; i++) {
        if (c->rot[s].bands >> i & 1) { printf(" %s", c->band[i].name); }
      }
      printf("\n");
      g_free(st);
    }
    char *tm = skim_hd_route_modes(c->route[SKIM_HD_TO_TELNET]);
    printf("  feed   %s port %d, telnet %s\n", c->feed_call && c->feed_call[0] ? c->feed_call : "(no call)",
           c->feed_port, *tm ? tm : "none");
    g_free(tm);
    if (synthetic_mute(c)) { printf("  out    nothing: %s\n", SYNTHETIC_WHY); }
    if (c->rbn_on && !synthetic_mute(c)) { printf("  rbn    port %d, spots held %u s\n", c->rbn_port, c->rbn_delay_s); }
    if (c->filter_call) {
      printf("  filter only calls %s %s\n", c->filter_regex ? "matching" : "containing", c->filter_call);
    }
    if (c->filter_bad) { printf("  filter not the bad calls %s\n", c->filter_bad); }
    if (c->filter_mycall && c->feed_call && c->feed_call[0]) {
      printf("  filter not %s nor calls within %u characters of it\n", c->feed_call,
             c->filter_mycall_diff);
    }
    gboolean dcw = FALSE, v4 = FALSE;
    for (guint i = 0; i < c->nb; i++) {
      dcw |= c->band[i].cw && c->band[i].cw_engine == SKIM_CW_ENGINE_DEEPCW;
      v4 |= c->band[i].cw && !c->band[i].off && c->band[i].cw_engine == SKIM_CW_ENGINE_V4;
    }
    if (v4) {
      skim_decode_cw_v4_set_workers(c->v4_workers);
      if (!skim_decode_cw_v4_available(&err)) {
        printf("  v4 NOT AVAILABLE, those bands run v3: %s\n", err->message);
        g_clear_error(&err);
      } else {
        char *rt = skim_decode_cw_v4_runtime_info();
        printf("  v4 DeepCW v2 narrow, built in, on %s\n", rt);
        g_free(rt);
      }
    }
    if (dcw) {
      /* the bands asking for DeepCW start anyway — on v3 when it is not here */
      char *model = skim_decode_deepcw_model_path();
      if (!skim_deepcw_model_check(model, &err)) {
        printf("  deepcw NOT AVAILABLE, those bands run v3: %s\n", err->message);
      } else if (!skim_decode_deepcw_available(&err)) {
        printf("  deepcw NOT AVAILABLE, those bands run v3: %s\n", err->message);
      } else {
        printf("  deepcw %s, ONNX Runtime %s\n", model, skim_decode_deepcw_runtime_info());
      }
      g_clear_error(&err);
      g_free(model);
    }
    return 0;
  }
  /* [update]: a version installed a moment ago that keeps crashing goes
   * back to the one before it — before the radio is touched */
  {
    const char *ai = g_getenv("APPIMAGE");
    h->upd_state = skim_hd_update_state_path();
    h->upd_env = (SkimHdUpdateEnv){
      .appimage = ai && g_path_is_absolute(ai) && g_file_test(ai, G_FILE_TEST_IS_REGULAR)
                      ? g_strdup(ai) : NULL,
      .version = SKIMMER_VERSION,
      .build = SKIMMER_BUILD,
      .config_path = g_canonicalize_filename(h->cfg_path, NULL),
      .state_path = h->upd_state,
      .base_url = skim_hd_update_env_base_url(),
      .ca_path = skim_scp_env_ca_path(),
    };
    if (skim_hd_update_boot(&h->upd_env)) {
      g_warning("update: starting the earlier version again");
      skim_hd_update_exec(h->upd_env.appimage, h->argv);
      g_warning("update: exec %s failed: %s — this version goes on", h->upd_env.appimage,
                g_strerror(errno));
    }
  }
  g_mutex_init(&h->snap_lock);
  g_rw_lock_init(&h->igate_rw);
  g_mutex_init(&h->dcw_lock);
  g_mutex_init(&h->v4b_lock);
  h->v4b_state = "none";
  h->v4_peak = NAN;
  h->dcw_state = "idle";
  h->dcw_model = skim_decode_deepcw_model_path();
  h->dcw_base_url = skim_deepcw_env_base_url();
  h->dcw_ca = skim_scp_env_ca_path();
  h->dcw_cancel = g_cancellable_new();
  {
    GError *e = NULL;
    h->dcw_model_ok = skim_deepcw_model_check(h->dcw_model, &e);
    if (e) { h->dcw_model_err = g_strdup(e->message); }
    g_clear_error(&e);
  }
  h->t_start = g_get_monotonic_time();
  h->started_us = g_get_real_time();
  h->temp_paths = temp_sensors();
  h->temp_c = NAN;
  h->temp_peak = NAN;
  g_message("ionospotter %s — %s %s, %u band%s × %u kHz, config %s", SKIMMER_VERSION,
            c->source == SKIM_HD_SOURCE_MOCK ? "mock source" : c->source == SKIM_HD_SOURCE_HUB ? "a worker of" : "HPSDR P1",
            c->source == SKIM_HD_SOURCE_MOCK ? "(no radio)" : c->hosts_text, c->nb,
            c->nb == 1 ? "" : "s", c->rate / 1000, h->cfg_path);
  h->switches_json = skim_switches_scan();
  if (skim_hd_service_under_systemd()) {
    g_message("service: running under systemd — a crash restarts after a minute, a "
              "restart re-executes in place%s", h->console_s ? "" : "; console table off");
    if (skim_hd_service_unit_stale()) {
      g_warning("service: the unit predates KillMode=process — every stop of the AppImage "
                "ends in SIGBUS (status=7/BUS); run --install-service again");
    }
  }

  /* Callsign dictionary: loaded once for every pipeline, kept current; the
   * own call's filter lets the calls it knows through */
  skim_hd_config_set_known(skim_callsign_dict_has);
  good_apply(h);                               /* before MASTER.SCP: its loads add them */
  char *scp = g_build_filename(g_get_user_config_dir(), "ionospotter", "master.scp", NULL);
  if (g_file_test(scp, G_FILE_TEST_EXISTS) && !skim_callsign_dict_load(scp, &err)) {
    g_warning("MASTER.SCP %s not loaded: %s", scp, err->message);
    g_clear_error(&err);
  }
  h->scp = skim_scp_updater_new(scp, on_scp, h);
  skim_scp_updater_start(h->scp, 15);
  g_free(scp);

  /* [update]: the releases looked at once a day, the first time 10 min in */
  h->upd = skim_hd_updater_new(&h->upd_env, (SkimHdUpdateMode)c->update_mode, c->update_hour,
                               upd_restart, h);
  skim_hd_updater_start(h->upd, 600);
  {
    char *why = skim_hd_update_why_not(&h->upd_env);
    if (c->update_mode == SKIM_HD_UPDATE_OFF) {
      g_message("update: off — the releases are not looked at");
    } else if (why) {
      g_message("update: %s, a newer release only reported — %s",
                skim_hd_update_mode_name((SkimHdUpdateMode)c->update_mode), why);
    } else if (c->update_mode == SKIM_HD_UPDATE_AUTO) {
      g_message("update: auto — a newer release goes in at %02u UTC, into %s", c->update_hour,
                h->upd_env.appimage);
    } else {
      g_message("update: notify — a newer release is shown on the web page");
    }
    g_free(why);
  }

  /* [archive] first: the feed's tap writes into it from the first spot */
  if (c->archive_dir) {
    GError *aerr = NULL;
    h->archive = skim_hd_archive_new(c->archive_dir, &aerr);
    if (h->archive) {
      g_message("archive: every spot into %s, a gzip file a UTC day (YYYYMMDD-spots.gz)",
                c->archive_dir);
    } else {
      g_warning("archive: %s — no spot archive", aerr->message);
      g_clear_error(&aerr);
    }
  }
  /* the extractors' comparison (extcmp.h): while a shadow extractor is
   * asked for — the pipelines say which run (dec_start) */
  {
    const char *e1 = g_getenv("SKIM_EXTRACT_SHADOW"), *e2 = g_getenv("SKIM_EXTRACT_SHADOW2"),
               *e3 = g_getenv("SKIM_EXTRACT_RTTY_SHADOW");
    /* a worker's extractors are judged by its hub: one RBN login, one table */
    if (c->source != SKIM_HD_SOURCE_HUB &&
        (c->ev_shadow || c->ev_shadow2 || c->rtty_ev_shadow || (e1 && *e1) || (e2 && *e2) || (e3 && *e3))) {
      char *xdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
      h->extcmp = skim_hd_extcmp_new(xdir, c->feed_call, NULL);
      g_free(xdir);
    }
  }
  /* [db] too: every spot from the first one */
  if (c->db_dir) {
    GError *derr = NULL;
    const SkimHdSpotDbOpts dbo = { c->db_keep_days, c->db_analysis, c->db_keep_analysis_days,
                                   SKIMMER_VERSION SKIMMER_BUILD, c->db_pack_after_days };
    h->db_offline = -1;
    h->spotdb = skim_hd_spotdb_open(c->db_dir, &dbo, &derr);
    if (h->spotdb) {
      skim_hd_spotdb_config(h->spotdb, "start", h->cfg_text);   /* analysis: when it changed */
      /* the page asks through the helper, never in this process (docs/SPOTDB.md) */
      char *dbq = skim_hd_dbq_find();
      if (dbq) {
        skim_hd_spotdb_flush(h->spotdb, NULL);  /* the files there before a reader */
        h->dbq_pub = skim_hd_dbq_new(dbq, c->db_dir, FALSE);
        h->dbq_mgr = skim_hd_dbq_new(dbq, c->db_dir, TRUE);
        g_free(dbq);
      } else {
        g_warning("db: ionospotter-dbq not found — the page cannot search the spots");
      }
      SkimHdSpotDbStatus st;
      skim_hd_spotdb_status(h->spotdb, &st);
      g_message("db: every spot into %s (%" G_GUINT64_FORMAT " spots, %" G_GUINT64_FORMAT " calls in it)",
                st.path, st.spots, st.calls);
      skim_hd_spotdb_status_clear(&st);
    } else {
      g_warning("db: %s — no spot database", derr->message);
      g_clear_error(&derr);
    }
  }
  /* the station's own dictionary (own_calls.h; 2026-12-15, Dan): its own
   * spots a UTC day, 31 days kept — the learned extractor decides with it
   * from 7 days on. A first start without one fills it from [db]. */
  own_start(h, c);
  /* [datalog]: before the pipelines — they write into its session */
  if (c->datalog_on) {
    GError *derr = NULL;
    h->dlog = skim_hd_datalog_new(c->datalog_dir, c->datalog_what, &derr);
    if (!h->dlog) {
      g_warning("datalog: %s — nothing kept", derr->message);
      g_clear_error(&derr);
    } else {
      char *what = skim_hd_datalog_what_text(c->datalog_what);
      g_message("datalog: %s into %s", what, skim_hd_datalog_dir(h->dlog));
      g_free(what);
      char *wc = skim_hd_datalog_path(h->dlog, SKIM_DL_WORDS, "words-cw.wtap");
      char *wr = skim_hd_datalog_path(h->dlog, SKIM_DL_WORDS, "words-rtty.wtap");
      if (wc) { skim_decode_cw_v4_set_wtap(wc); }
      if (wr) { skim_decode_rtty_deep_set_wtap(wr); }
      g_free(wc);
      g_free(wr);
      skim_hd_datalog_guard_start(h->dlog, (SkimDlFull)c->datalog_full);   /* the disk 80 % full */
      if (!skim_hd_datalog_rbn_start(h->dlog, (const char *const *)c->datalog_rbn, c->feed_call, &derr)) {
        g_warning("datalog: %s — no RBN data", derr->message);
        g_clear_error(&derr);
      }
      /* the start: what ran, on what config, with which bands */
      char *text = NULL;
      g_file_get_contents(h->cfg_path, &text, NULL, NULL);
      char *jt = skim_json_str(text ? text : ""), *jp = skim_json_str(h->cfg_path ? h->cfg_path : "");
      GString *bj = g_string_new("[");
      for (guint i = 0; i < c->nb; i++) {
        char *jn = skim_json_str(c->band[i].name);
        g_string_append_printf(bj, "%s{\"name\":\"%s\",\"centre_hz\":%.0f,\"rate\":%.0f,\"cw\":%s,\"rtty\":%s}",
                               i ? "," : "", jn, c->band[i].centre_hz, (double)c->band[i].rate,
                               c->band[i].cw ? "true" : "false", c->band[i].rtty ? "true" : "false");
        g_free(jn);
      }
      g_string_append_c(bj, ']');
      char *start = g_strdup_printf("{\"version\":\"%s%s\",\"config_path\":\"%s\",\"config\":\"%s\",\"bands\":%s}",
                                    SKIMMER_VERSION, SKIMMER_BUILD, jp, jt, bj->str);
      skim_hd_datalog_meta(h->dlog, "start", start);
      g_free(start);
      if (c->source == SKIM_HD_SOURCE_HUB) {     /* a worker: the session up to its hub, as written */
        h->dlship = skim_hd_dlship_new(skim_hd_datalog_dir(h->dlog), dlship_send, h, TRUE);
        g_message("datalog: the session goes to the hub as written (a copy stays here)");
      }
      g_string_free(bj, TRUE);
      g_free(jt);
      g_free(jp);
      g_free(text);
    }
  }
  if (c->cpu_turbo >= 0 || c->cpu_max_mhz >= 0) {   /* [cpu]: the CPU's turbo and top, now */
    GError *ce = NULL;
    if (skim_hd_cpu_apply(c->cpu_turbo, c->cpu_max_mhz, &ce)) {
      SkimHdCpu cs;
      skim_hd_cpu_read(&cs);
      g_message("cpu: turbo %s, top %u MHz (%s)", cs.turbo < 0 ? "(no switch)" : cs.turbo ? "on" : "off",
                cs.max_khz / 1000, cs.driver[0] ? cs.driver : "no cpufreq");
    } else {
      char *cmd = skim_hd_cpu_grant_command();
      g_warning("cpu: %s — IonoSpotter may not set the CPU yet; once, as root: %s", ce->message,
                cmd ? cmd : "(no switch)");
      g_free(cmd);
      g_clear_error(&ce);
    }
  }
  if (c->feed_port > 0) {
    if (!c->feed_call || !c->feed_call[0]) {
      g_warning("feed: [feed] call is empty — telnet feed off");
    } else {
      h->feed = skim_rbn_feed_new(c->feed_call, (guint16)c->feed_port, &err);
      if (!h->feed) {
        g_warning("feed: port %d: %s — telnet feed off", c->feed_port, err->message);
        g_clear_error(&err);
      } else {
        char *tm = skim_hd_route_modes(c->route[SKIM_HD_TO_TELNET]);
        skim_rbn_feed_set_modes(h->feed, tm);          /* [feed] telnet: the lines it writes */
        g_message("feed: telnet spots on port %d as %s, modes %s", c->feed_port, c->feed_call, *tm ? tm : "none");
        g_free(tm);
      }
    }
  }

  /* a worker's spots go up its hub link: through its own feed when it has
   * one, else through a feed that listens nowhere */
  if (c->source == SKIM_HD_SOURCE_HUB && c->feed_call && c->feed_call[0] && !h->feed) {
    h->feed = skim_rbn_feed_new_sink(c->feed_call);
  }

  if (c->rbn_on) {
    if (synthetic_mute(c)) {
      g_warning("rbn: %s — no port for the RBN Aggregator", SYNTHETIC_WHY);
    } else if (!c->feed_call || !c->feed_call[0]) {
      g_warning("rbn: [feed] call is empty — no spots to the RBN");
    } else {
      h->rbn = skim_rbn_feed_new(c->feed_call, (guint16)c->rbn_port, &err);
      if (!h->rbn) {
        g_warning("rbn: port %d: %s — no spots to the RBN", c->rbn_port, err->message);
        g_clear_error(&err);
      } else {
        skim_rbn_feed_set_delay(h->rbn, c->rbn_delay_s);
        /* CW Skimmer Server's login: the Aggregator registers the node from it */
        char *ver = g_strdup_printf("IonoSpotter-%s", SKIMMER_VERSION);
        skim_rbn_feed_set_banner(h->rbn, ver, c->rbn_name, c->rbn_qth, c->locator);
        g_free(ver);
        if (strlen(c->locator) != 6) {
          g_warning("rbn: the RBN Aggregator asks for a 6-character [station] locator (now %s) — the RBN's "
                    "node list shows it", c->locator[0] ? c->locator : "none");
        }
        /* [feed] rbn: CW and RTTY are the port's lines; FT8 and FT4 go to the
         * Aggregator's FT# tab as WSJT-X's UDP (ft8_rbn), never a line here */
        const guint rr = c->route[SKIM_HD_TO_RBN];
        char *rl = skim_hd_route_modes(rr & (SKIM_HD_R_CW | SKIM_HD_R_RTTY));
        skim_rbn_feed_set_modes(h->rbn, rl);
        char *rm = skim_hd_route_modes(rr);
        g_message("rbn: modes %s", *rm ? rm : "none");
        g_free(rm);
        g_free(rl);
        if ((rr & (SKIM_HD_R_FT8 | SKIM_HD_R_FT4)) && c->rbn_ft_port > 0) {
          h->wsjtx = skim_hd_wsjtx_new(c->feed_call, c->locator);
          g_message("rbn: FT8/FT4 to the Aggregator's FT# tab, UDP %s:%d (WSJT-X's messages)",
                    c->rbn_ft_host ? c->rbn_ft_host : "<the Aggregator's address>", c->rbn_ft_port);
        }
        if (h->feed) { skim_rbn_feed_set_relay(h->feed, h->rbn); }
        g_message("rbn: the RBN Aggregator's port %d as %s, spots held %u s", c->rbn_port,
                  c->feed_call, c->rbn_delay_s);
      }
    }
  }

  skim_handoff_close_rest();                    /* a telnet port no longer here: its clients told */

  /* every spot that goes out, whatever made it: the page's map and DXC */
  h->spot_log = skim_hd_spotlog_new(SPOT_KEEP_S, SPOT_MAX);
  h->ppm = skim_ppm_rbn_new();                  /* the clock against the RBN, on request */
  {                                             /* the connection's speed, on request */
    char *sd = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    h->speedtest = skim_hd_speedtest_new(sd, SKIMMER_VERSION, g_getenv("SKIM_NDT7_LOCATE"));
    g_free(sd);
  }
  h->spot_path = g_build_filename(g_get_user_state_dir(), "ionospotter", "spots.tsv", NULL);
  {
    const guint n = skim_hd_spotlog_load(h->spot_log, h->spot_path,
                                         g_get_real_time() / G_USEC_PER_SEC);
    if (n) { g_message("spots: %u of the last %d h back from %s", n, SPOT_KEEP_S / 3600, h->spot_path); }
  }
  if (h->feed || h->rbn) { skim_rbn_feed_set_tap(h->feed ? h->feed : h->rbn, feed_tap, h); }
  h->sett = sett_ranges(c);                    /* SKIMMER/SETT: the bands, the level */
  sett_refresh(h);                             /* … again once the decoders run */

  if (c->peers && c->peers[0]) {
    if (!h->feed && !h->rbn) {
      g_warning("peers: no feed to send their spots on ([feed] call and port, or [rbn]) — "
                "not connected");
    } else {
      h->peers = skim_hd_peers_new((const char *const *)c->peers, c->feed_call, peer_spot, h);
      char *l = g_strjoinv(", ", c->peers);
      g_message("peers: their CQ spots go out as %s, duplicates dropped: %s", c->feed_call, l);
      g_free(l);
    }
  }

  {
    char *pp = pano_path();                     /* asked about it already? */
    skim_pano_ask_load(&h->pano, pp);
    /* shared: that is an answer — turned off later, the page does not ask again */
    if (c->server_on && !synthetic_mute(c) && skim_pano_ask_shared(&h->pano, g_get_real_time() / G_USEC_PER_SEC)) {
      GError *pe = NULL;
      if (!skim_pano_ask_save(&h->pano, pp, &pe)) { g_warning("panorama: %s", pe->message); g_error_free(pe); }
    }
    g_free(pp);
  }
  if (c->server_on) {                           /* [server]: docs/SERVER.md */
    if (synthetic_mute(c)) {
      g_warning("server: %s — not connected", SYNTHETIC_WHY);
    } else if (!c->feed_call || !c->feed_call[0]) {
      g_warning("server: no [feed] call — it is the station's name on the Panorama; not connected");
    } else {
      char *key = g_build_filename(g_get_user_state_dir(), "ionospotter", "uplink.key", NULL);
      char loc4[5] = "";
      g_strlcpy(loc4, c->locator, sizeof(loc4));
      if (c->server_waterfall && h->http_port > 0) {       /* a key this start, never written down */
        guint8 rnd[32];
        if (RAND_bytes(rnd, sizeof(rnd)) == 1) {
          h->relay_key = g_compute_checksum_for_data(G_CHECKSUM_SHA256, rnd, sizeof(rnd));
        }
      }
      const SkimUplinkConfig uc = {
        .url = c->server_url, .url_was = strcmp(c->server_url, SKIM_HD_SERVER_URL) == 0 ? SKIM_HD_SERVER_URL_WAS : NULL,
        .call = c->feed_call, .locator = loc4, .version = SKIMMER_VERSION,
        .build = SKIMMER_BUILD, .key_path = key, .name = c->server_name,
        .waterfall = c->server_waterfall && h->relay_key, .time = c->time, .web_port = h->http_port > 0 ? (guint16)h->http_port : 0,
        .relay_key = h->relay_key, .kbps = c->server_kbps,
        .users = c->access_users, .per_ip = c->access_per_ip,   /* the server caps by them too */
      };
      GError *ue = NULL;
      h->uplink = skim_uplink_new(&uc, &ue);
      if (h->uplink) {
        char *modes = skim_hd_route_modes(c->route[SKIM_HD_TO_SERVER]);
        g_message("server: the %s spots to %s as %s", modes, c->server_url, c->feed_call);
        g_free(modes);
      } else {
        g_warning("server: %s — not connected", ue->message);
        g_clear_error(&ue);
      }
      g_free(key);
    }
  }

  char *logdir = g_build_filename(g_get_user_data_dir(), "ionospotter", "headless", NULL);
  GDateTime *now = g_date_time_new_now_local();
  char *day = g_date_time_format(now, "%Y-%m-%d");
  g_date_time_unref(now);
  if (c->decode_log) { g_mkdir_with_parents(logdir, 0755); }
  /* Learning log: a decode tap per band and START (UTC) — a restart begins
   * a fresh tap, as the extractors and the station table begin fresh. Only
   * the tap: the gate rows are four times its size live (2026-10-03, 20 m:
   * 16 MB in 32 min), and ionospotter-tap-replay writes them byte for byte from
   * the tap — under any policy, with any features added since. */
  char *learndir = g_build_filename(logdir, "learn", NULL);
  GDateTime *utc = g_date_time_new_now_utc();
  char *start = g_date_time_format(utc, "%Y%m%d-%H%M%S");
  g_date_time_unref(utc);
  if (c->feed_learn) { g_mkdir_with_parents(learndir, 0755); }
  h->nb = c->nb;
  skim_decode_cw_v4_set_workers(c->v4_workers);   /* before the first v4 channel */
  skim_decode_rtty_deep_set_hop(c->rtty_deep_hop); /* … and the first DeepRTTY one */
  for (guint i = 0; i < h->nb; i++) {
    Band *b = &h->band[i];
    const SkimHdBand *cb = &c->band[i];
    g_strlcpy(b->name, cb->name, sizeof(b->name));
    b->centre_hz = cb->centre_hz;
    g_snprintf(b->label, sizeof(b->label), "RX%u %s", i + 1, b->name);
    b->wd_ant = -1;                            /* the watchdog holds nothing */
    if (cb->worker[0]) {                       /* received here, decoded there */
      b->worker = cb->worker;
      /* phased there: the panel's state kept here as a decoder's would be
       * (Save writes this config; the worker gets each change — PHP) */
      b->ph_mode = b->ph_conf_mode = cb->phase_mode >= 0 ? cb->phase_mode : c->phase_mode;
      b->ph_gain = b->ph_conf_gain = isnan(cb->fixed_gain_db) ? c->phase_fixed_gain_db : cb->fixed_gain_db;
      b->ph_phase = b->ph_conf_phase = isnan(cb->fixed_phase_deg) ? c->phase_fixed_phase_deg : cb->fixed_phase_deg;
      memcpy(b->ph_mem, cb->mem, sizeof(b->ph_mem));
      continue;
    }
    if (cb->cw && cb->rtty) { b->pairs = skim_rtty_pairs_new(); }
    for (guint k = 0; k < M_N; k++) {
      if (k == M_CW ? !cb->cw : !cb->rtty) { continue; }
      if (!dec_start(h, b, k, cb, logdir, day, c->feed_learn ? learndir : NULL, start,
                     &err)) {
        g_printerr("pipeline %s %s: %s\n", b->name, MODE_KEY[k], err->message);
        skim_hd_update_stopped(&h->upd_env);
        return 1;
      }
    }
  }
  sett_refresh(h);                             /* SETT's level: the decoders' extractor */
  if (c->feed_learn) { g_message("learn: decode tap in %s", learndir); }
  g_free(learndir);
  g_free(start);
  g_free(logdir);
  g_free(day);
  for (char **x = c->rec_bands; x && *x; x++) {
    Band *b = NULL;
    for (guint i = 0; i < h->nb; i++) {
      if (strcmp(h->band[i].name, *x) == 0) { b = &h->band[i]; }
    }
    if (!b) {
      g_warning("record: no band %s in [bands] — not recorded", *x);
      continue;
    }
    g_mkdir_with_parents(c->rec_dir, 0755);
    b->rec = skim_rec_new(c->rec_dir, b->name, b->label, c->ppm, c->rec_at_us,
                          c->rec_minutes);
    if (c->band[b - h->band].phased) { skim_rec_set_paired(b->rec); }   /* A + B */
    if (c->rec_at_us) {
      GDateTime *t = g_date_time_new_from_unix_utc(c->rec_at_us / G_USEC_PER_SEC);
      char *ts = g_date_time_format(t, "%Y-%m-%d %H:%M UTC");
      g_message("record: %s for %.0f min from %s into %s", b->name, c->rec_minutes,
                ts, c->rec_dir);
      g_free(ts);
      g_date_time_unref(t);
    }
  }
  if (h->cfg.filter_call) {
    g_message("filter: only calls %s \"%s\" go anywhere — the rest are dropped where they "
              "are decoded", h->cfg.filter_regex ? "matching" : "containing", h->cfg.filter_call);
  }
  if (h->cfg.filter_bad) {
    g_message("filter: the bad calls (%s) are dropped where they are decoded", h->cfg.filter_bad);
  }
  if (h->cfg.filter_mycall) {
    if (h->cfg.feed_call && h->cfg.feed_call[0]) {
      g_message("filter: %s and the calls within %u characters of it are dropped where they "
                "are decoded", h->cfg.feed_call, h->cfg.filter_mycall_diff);
    } else {
      g_warning("filter: mycall=true, but [feed] call is empty — nothing to compare with");
    }
  }
  for (guint i = 0; i < h->nb; i++) {
    const Band *b = &h->band[i];
    if (b->worker) { continue; }               /* logged with the hub         */
    g_message("decode: %s%s%s%s%s", b->name, b->dec[M_CW].p ? " CW, engine " : "",
              b->dec[M_CW].p ? skim_pipeline_cw_engine_name(b->dec[M_CW].p) : "",
              b->dec[M_RTTY].p ? " + RTTY" : "",
              b->dec[M_RTTY].p && h->feed && !c->feed_rtty ? " (not on the telnet feed)" : "");
    if (b->pairs && c->suppress_cw_on_rtty) {
      g_message("decode: %s CW stays off the RTTY stations RTTY copies", b->name);
    }
  }
  /* CW v4: what runs, once, and a band that asked for it and runs v3 */
  for (guint i = 0; i < h->nb; i++) {
    const Band *b = &h->band[i];
    if (!b->dec[M_CW].p || c->band[i].cw_engine != SKIM_CW_ENGINE_V4) { continue; }
    if (!h->v4_wanted) {
      char *rt = skim_decode_cw_v4_runtime_info();
      g_message("decode: CW v4 (DeepCW v2 narrow) on %s", rt);
      g_free(rt);
    }
    h->v4_wanted = TRUE;
    if (!g_str_has_prefix(skim_pipeline_cw_engine_name(b->dec[M_CW].p), "cw-v4")) {
      g_warning("decode: %s asks for CW v4, runs %s", b->name,
                skim_pipeline_cw_engine_name(b->dec[M_CW].p));
    }
  }
  /* the compute check for the Settings page: cached per CPU, encoder,
   * threads and build — measured (2 s) only when that changed */
  if (!v4_bench_load(h)) { v4_bench_start(h); }
  /* A band that asks for DeepCW and runs v3: why, for the log and the page
   * (the pipeline has tried and cached the answer). */
  for (guint i = 0; i < h->nb; i++) {
    const Band *b = &h->band[i];
    if (!b->dec[M_CW].p || c->band[i].cw_engine != SKIM_CW_ENGINE_DEEPCW) { continue; }
    h->dcw_wanted = TRUE;
    if (strcmp(skim_pipeline_cw_engine_name(b->dec[M_CW].p), "deepcw") != 0 && !h->dcw_fallback) {
      GError *e = NULL;
      if (!h->dcw_model_ok) {
        h->dcw_fallback = g_strdup(h->dcw_model_err);
      } else if (!skim_decode_deepcw_available(&e)) {
        h->dcw_fallback = g_strdup(e->message);
      } else {
        h->dcw_fallback = g_strdup("the engine chose another decoder (SKIM_CW_ENGINE?)");
      }
      g_clear_error(&e);
      g_warning("decode: DeepCW asked for, not available (%s) — those bands run cw-v3.1",
                h->dcw_fallback);
    }
  }
  SkimPipeline *fp = feed_pipeline(h);
  if (fp) {
    double fs, fset, ffr, ffo;
    guint fh;
    skim_pipeline_rbn_policy(fp, &fs, &fh, &fset, &ffr);
    skim_pipeline_rbn_fold(fp, &ffo, NULL);
    g_message("feed: spots a call at score >= %.2f, read %u times (or in "
              "MASTER.SCP), after %.0f s settled, last read <= %.0f s ago "
              "(0 = any), twins of a call sent <= %.0f s ago held back "
              "(0 = off)", fs, fh, fset, ffr, ffo);
  }

  const char *names[SKIM_HD_MAX_BANDS];
  for (guint i = 0; i < h->nb; i++) { names[i] = h->band[i].name; }
  char *stats_path = g_build_filename(g_get_user_state_dir(), "ionospotter",
                                      "stats.bin", NULL);
  h->stats = skim_stats_open(stats_path, names, h->nb);
  g_message("stats: %s (a record a minute for 7 days, per 15 min for 90 days, per hour for "
            "2 years)", stats_path);
  g_free(stats_path);
  {                                              /* the disk its data takes (diskuse.h) */
    char *sdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    char *ddir = c->db_dir ? g_strdup(c->db_dir) : g_build_filename(sdir, "db", NULL);
    char *odir_disk = g_build_filename(sdir, "ohf", NULL);   /* ohf.c's save_dir (a missing one counts nothing) */
    const char *dfs = g_getenv("SKIM_DISK_FIRST_S");   /* the gates': sooner than a minute */
    const SkimHdDiskConfig dc = {
      .state_dir = sdir, .db_dir = ddir, .archive_dir = c->archive_where, .record_dir = c->rec_dir,
      .datalog_dir = c->datalog_dir, .first_s = dfs ? (guint)g_ascii_strtoull(dfs, NULL, 10) : 60,
      .ohf_dir = odir_disk,
    };
    h->disk = skim_hd_disk_new(&dc);
    g_free(ddir);
    g_free(odir_disk);
    g_free(sdir);
  }
  h->mem = skim_hd_mem_new(60);                  /* its memory, a minute (memuse.h) */
  skim_hd_mem_trim(h->mem, (const gint *)&h->mem_calm);
  h->cdrop = skim_hd_cache_drop_new();           /* what is only written (cachedrop.h) */
  if (h->dlog) {
    skim_hd_cache_drop_add(h->cdrop, skim_hd_datalog_dir(h->dlog));
    char *wdir = g_build_filename(c->datalog_dir, "workers", NULL);   /* the workers' sessions (dlship.h) */
    skim_hd_cache_drop_add(h->cdrop, wdir);
    g_free(wdir);
  }
  for (guint i = 0; i < h->nb; i++) {
    if (h->band[i].rec) { skim_hd_cache_drop_add(h->cdrop, c->rec_dir); break; }
  }
  skim_hd_cache_drop_start(h->cdrop, 10);
  {                                              /* each band's conditions (prop.h) */
    double centres[SKIM_HD_MAX_BANDS];
    for (guint i = 0; i < h->nb; i++) { centres[i] = h->band[i].centre_hz; }
    char *pdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    h->prop = skim_hd_prop_new(names, centres, h->nb, c->sun_known, c->sun_lat, c->sun_lon, pdir,
                               g_get_real_time() / G_USEC_PER_SEC);
    g_free(pdir);
  }

  {
    gboolean any_rtty = FALSE;
    for (guint i = 0; i < h->nb; i++) { any_rtty |= h->band[i].dec[M_RTTY].p != NULL; }
    if (c->rtty_adaptive && !any_rtty) {
      g_message("rtty: adaptive — no band decodes RTTY here, nothing to switch");
    }
    /* the thermal guard's limit: as set, else the sensor's critical − 15 °C */
    double lim = c->thermal_limit_c;
    if (c->thermal && lim <= 0) {
      const double crit = cpu_crit_c(h->temp_paths);
      lim = isnan(crit) ? 80.0 : crit - 15.0;
      g_message("thermal: limit %.0f °C (%s)", lim,
                isnan(crit) ? "no critical temperature from the sensor: 80 °C"
                            : "the sensor's critical temperature − 15 °C");
    }
    if (c->thermal && !h->temp_paths->len) {
      g_warning("thermal: no CPU temperature sensor found — the guard has nothing to go by");
    }
    const SkimHdGovernorConfig gc = {
      .rtty_adaptive = c->rtty_adaptive && any_rtty,
      .rtty_spots = c->rtty_adaptive_spots,
      .rtty_minutes = c->rtty_adaptive_minutes,
      .thermal = c->thermal,
      .limit_c = lim,
      .average_min = c->thermal_average_min,
      .restore_margin_c = c->thermal_margin_c,
      .probe_every_min = c->thermal_probe_every_min,
      .probe_min = c->thermal_probe_min,
      .v4_guard = c->v4_guard,
      .idle = c->idle,
      .idle_after_min = c->idle_after_min,
      .idle_probe_every_min = c->idle_probe_every_min,
      .idle_probe_min = c->idle_probe_min,
    };
    h->gov = skim_hd_governor_new(&gc, g_get_real_time() / (60 * G_USEC_PER_SEC));
    gboolean can[SKIM_HD_MAX_BANDS];
    for (guint i = 0; i < h->nb; i++) {          /* a worker's band costs no decoding here */
      can[i] = !h->band[i].worker && (h->band[i].dec[M_CW].p || h->band[i].dec[M_RTTY].p);
    }
    skim_hd_governor_set_bands(h->gov, h->nb, names, can);
    gboolean v4[SKIM_HD_MAX_BANDS];
    for (guint i = 0; i < h->nb; i++) {
      v4[i] = h->band[i].dec[M_CW].p &&
              g_str_has_prefix(skim_pipeline_cw_engine_name(h->band[i].dec[M_CW].p), "cw-v4");
    }
    skim_hd_governor_set_v4(h->gov, v4);
    /* the FPGA's guard only where a pause cools the board: on the decoder
     * bitstream a paused band's slots go off; Pavel Demin's receivers run
     * on whatever the skimmer decodes (2026-11-27 on rp-f08908: 20m paused
     * 10 min, 82.6 → 82.8 °C — no drop, a band lost for nothing; his
     * bitstream has run at 80–84 °C for years) */
    if (c->thermal_fpga_limit_c > 0 && c->source == SKIM_HD_SOURCE_HPSDR_P1 && !c->rp_skrs) {
      g_message("thermal: the Red Pitaya's FPGA guard is off on Pavel Demin's bitstream — pausing a band "
                "does not cool it there (on IonoSpotter's own bitstream it switches the band's slots off)");
    }
    if (c->thermal_fpga_limit_c > 0 && c->source == SKIM_HD_SOURCE_HPSDR_P1 && c->rp_skrs) {
      /* the FPGA's guard: the thermal guard alone, on the board's reading
       * (Dan, 2026-11-27: the own bitstream ran the Zynq to 86 °C) */
      const SkimHdGovernorConfig gf = {
        .tag = "fpga-thermal",
        .sensor = "the Red Pitaya's FPGA",
        .thermal = TRUE,
        .limit_c = c->thermal_fpga_limit_c,
        .average_min = c->thermal_average_min,
        .restore_margin_c = c->thermal_fpga_margin_c,
        /* a band's slots are worth 1–1.5 °C on the board: the CPU's 5 °C
         * floor + 3 °C margin wanted 74 °C, and two bands stayed off all
         * night at 77–79 °C (hra3, 2026-12-08/09) */
        .min_drop_c = SKIM_GOV_FPGA_MIN_DROP_C,
        .probe_every_min = c->thermal_probe_every_min,
        .probe_min = c->thermal_probe_min,
      };
      h->gov_fpga = skim_hd_governor_new(&gf, g_get_real_time() / (60 * G_USEC_PER_SEC));
      skim_hd_governor_set_bands(h->gov_fpga, h->nb, names, can);
      g_message("thermal: the Red Pitaya's FPGA guard at %.0f °C (its agent's reading)",
                c->thermal_fpga_limit_c);
    }
    pause_apply(h);
  }

  /* the decoders report under the station's call and its locator's 4
   * characters (Dan, 2026-11-27: "dekodéry si mají vzít call a locator (4
   * znaky) z globálního nastavení"), on the bands the matrix gives them */
  char loc4[5] = "";
  g_strlcpy(loc4, c->locator, sizeof loc4);
  gboolean wspr_on[SKIM_HD_MAX_BANDS], js8_on[SKIM_HD_MAX_BANDS], jtty_on[SKIM_HD_MAX_BANDS], ohf_on[SKIM_HD_MAX_BANDS];
  guint8 ft8_modes[SKIM_HD_MAX_BANDS];
  for (guint i = 0; i < h->nb; i++) {
    wspr_on[i] = c->band[i].wspr;
    js8_on[i] = c->band[i].js8;
    jtty_on[i] = c->band[i].jtty;
    ohf_on[i] = c->band[i].ohf;
    ft8_modes[i] = (guint8)((c->band[i].ft8 ? 1u : 0) | (c->band[i].ft4 ? 2u : 0));
  }
  /* the cluster (docs/HUB.md): a band a worker decodes — its digital modes
   * too; their decoders' output comes up the link into these modules */
  gboolean remote[SKIM_HD_MAX_BANDS] = { FALSE };
  for (guint i = 0; i < h->nb; i++) { remote[i] = h->band[i].worker != NULL; }
  const gboolean mute = synthetic_mute(c);     /* nothing to PSK Reporter and WSPRnet */
  if (c->wspr) {                               /* [wspr]: before the web page reads it */
    double centres[SKIM_HD_MAX_BANDS], rates[SKIM_HD_MAX_BANDS];
    for (guint i = 0; i < h->nb; i++) {
      centres[i] = h->band[i].centre_hz;
      rates[i] = c->band[i].rate;
    }
    char *wdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    gboolean wmerged[SKIM_HD_MAX_BANDS] = { FALSE };   /* [phase] merged_wspr */
    for (guint i = 0; i < h->nb; i++) { wmerged[i] = c->band[i].phased && c->phase_merged_wspr; }
    const SkimHdWsprConfig wc = {
      .call = c->feed_call,
      .locator = loc4,
      .band_on = wspr_on,
      .band_merged = wmerged,
      .upload = c->wspr_upload && !mute,
      .upload_url = c->wspr_upload_url,
      .dir = wdir,
      .flags = (c->wspr_deep ? SKIM_WSPR_DEEP : 0) | (c->wspr_subtract ? 0 : SKIM_WSPR_NO_SUBTRACT),
      .spot = wspr_spot,
      .spot_user = h,
      .band_remote = remote,
      .tap = c->source == SKIM_HD_SOURCE_HUB ? wspr_tap : NULL,
    };
    h->wspr_fold = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    h->wspr = skim_hd_wspr_new(&wc, h->nb, names, centres, rates);
    g_free(wdir);
    guint nwm = 0;
    for (guint i = 0; i < h->nb; i++) {
      h->band[i].wspr_div = skim_hd_wspr_band_merged(h->wspr, i);
      nwm += h->band[i].wspr_div;
    }
    if (nwm) {
      g_message("wspr: %u band%s on both antennas — each antenna decoded beside the combination, "
                "a call once a cycle ([phase] merged_wspr)", nwm, nwm == 1 ? "" : "s");
    }
    char *dials = skim_hd_wspr_dials_text(h->wspr);
    char *wj = skim_hd_wspr_status_json(h->wspr);
    if (!*dials) {
      g_message("wspr: no WSPR frequency inside the bands received (dial + 1500 Hz within 45 %% "
                "of the rate around a centre) — nothing to decode");
    } else {
      g_message("wspr: decoding %s every even minute%s", dials,
                !strstr(wj, "\"decoder\":true") ? " — but no decoder (ionospotter-wsprd) found"
                : c->wspr_upload && !mute ? "; spots to WSPRnet" : "");
    }
    g_free(wj);
    g_free(dials);
  }

  /* PSK Reporter ([ft8] / [js8] upload, one receiver under [ft8] call and
   * locator): before the spots come; a worker's hub reports its IQ */
  gboolean up8 = c->ft8 && c->ft8_upload, upj = c->js8 && c->js8_upload;
  guint upm = c->pskr_more & ~(c->wspr ? 0u : SKIM_HD_R_WSPR) & ~(c->ohf ? 0u : SKIM_HD_R_OHF) &
                    ~(c->jtty ? 0u : SKIM_HD_R_JTTY);   /* CW, RTTY, WSPR, OHF, JTTY */
  if (mute) {
    if (up8 || upj || upm || (c->wspr && c->wspr_upload)) {
      g_warning("uploads: %s — nothing to PSK Reporter and WSPRnet", SYNTHETIC_WHY);
    }
    up8 = upj = FALSE;
    upm = 0;
  } else if (c->upload_no_station) {
    g_warning("uploads: PSK Reporter / WSPRnet are ticked in Settings → Feed, but [feed] call and "
              "[station] locator are not both set — nothing is uploaded");
  }
  if ((up8 || upj || upm) && c->source != SKIM_HD_SOURCE_HUB) {
    GPtrArray *what = g_ptr_array_new();
    if (upm & (SKIM_HD_R_CW | SKIM_HD_R_RTTY)) { g_ptr_array_add(what, (gpointer) "CW/RTTY spotter"); }
    if (up8) { g_ptr_array_add(what, (gpointer) "WSJT-X 3.0.2 FT8/FT4"); }
    if (upj) { g_ptr_array_add(what, (gpointer) "JS8Call-improved JS8"); }
    if (upm & SKIM_HD_R_WSPR) { g_ptr_array_add(what, (gpointer) "WSJT-X wsprd"); }
    if (upm & SKIM_HD_R_OHF) { g_ptr_array_add(what, (gpointer) "open-hf-2800 OHF"); }
    if (upm & SKIM_HD_R_JTTY) { g_ptr_array_add(what, (gpointer) "WSJT-X 3.3 JTTY"); }
    g_ptr_array_add(what, NULL);
    char *list = g_strjoinv(", ", (char **)what->pdata);
    g_ptr_array_free(what, TRUE);
    char *sw = g_strdup_printf("ionospotter %s%s (%s)", SKIMMER_VERSION, SKIMMER_BUILD, list);
    char *modes = skim_hd_route_modes(c->route[SKIM_HD_TO_PSKR] & ((up8 ? SKIM_HD_R_FT8 | SKIM_HD_R_FT4 : 0) |
                                                                 (upj ? SKIM_HD_R_JS8 : 0) | upm));
    g_free(list);
    const SkimPskrConfig pc = {
      .call = c->feed_call,
      .locator = loc4,
      .software = sw, .host = c->ft8_pskr_host, .port = (guint16)c->ft8_pskr_port,
      .interval_s = c->ft8_pskr_host ? 1 : 0,  /* the gate's stand-in: at once */
    };
    h->pskr = skim_pskr_new(&pc);
    g_message("pskreporter: the %s stations heard to PSK Reporter (%s:%u) as %s %s, a datagram every %s",
              modes,
              c->ft8_pskr_host ? c->ft8_pskr_host : SKIM_PSKR_HOST,
              c->ft8_pskr_port ? c->ft8_pskr_port : SKIM_PSKR_PORT, pc.call, pc.locator,
              c->ft8_pskr_host ? "1 s (a stand-in)" : "5 min");
    g_free(modes);
    g_free(sw);
  }

  /* merged decoding's counts a band, kept across restarts (digi_hist.h): open
   * before the decoders that add to them */
  if (c->phase_digital == SKIM_FT8_DIV_MERGED && c->source != SKIM_HD_SOURCE_HUB && (c->ft8 || c->js8)) {
    char *ddir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    for (guint i = 0; i < h->nb; i++) {
      if (c->band[i].phased && !skim_hd_band_time_only(&c->band[i])) { h->band[i].dhist = skim_digi_hist_open(ddir, h->band[i].name); }
    }
    g_free(ddir);
  }

  if (c->ft8) {                                      /* [ft8]: before the web page reads it */
    double centres[SKIM_HD_MAX_BANDS], rates[SKIM_HD_MAX_BANDS];
    for (guint i = 0; i < h->nb; i++) {
      centres[i] = h->band[i].centre_hz;
      rates[i] = c->band[i].rate;
    }
    char *fdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    /* a band on both antennas ([phase] digital): each antenna beside the
     * combination — its window measured, or all three decoded and merged */
    guint8 div[SKIM_HD_MAX_BANDS] = { 0 };
    for (guint i = 0; i < h->nb; i++) {
      div[i] = c->band[i].phased ? (guint8)c->phase_digital : SKIM_FT8_DIV_OFF;
    }
    const SkimHdFt8Config fc = {
      .ft8 = c->ft8_ft8, .ft4 = c->ft8_ft4, .depth = c->ft8_depth,
      .lo_hz = c->ft8_lo_hz, .hi_hz = c->ft8_hi_hz, .threads = c->ft8_threads,
      .band_modes = ft8_modes,
      .dir = fdir, .spot = ft8_spot, .msgs = h->wsjtx ? ft8_rbn : NULL, .band_div = div, .cycle = ft8_cycle,
      .user = h,
      .band_remote = remote, .tap = c->source == SKIM_HD_SOURCE_HUB ? ft8_tap : NULL,
    };
    h->ft8 = skim_hd_ft8_new(&fc, h->nb, names, centres, rates);
    if (h->wsjtx) {                             /* the RBN's FT# sources: a dial a port, by frequency */
      guint nd = 0;
      SkimFt8Dial *ds = skim_hd_ft8_dials(h->ft8, &nd);
      qsort(ds, nd, sizeof *ds, ft8_dial_cmp);
      for (guint i = 0; i < nd; i++) {
        skim_hd_wsjtx_add_dial(h->wsjtx, ds[i].band, ds[i].mode == SKIM_FT8_MODE_FT4, ds[i].dial_hz);
      }
      if (nd) {
        g_message("rbn: FT8/FT4 dials to the Aggregator's FT# sources: UDP %d (%s %s %.1f) … %d (%s %s %.1f)",
                  c->rbn_ft_port, ds[0].band, skim_ft8_mode_name(ds[0].mode), ds[0].dial_hz / 1e3,
                  c->rbn_ft_port + (int)nd - 1, ds[nd - 1].band, skim_ft8_mode_name(ds[nd - 1].mode),
                  ds[nd - 1].dial_hz / 1e3);
      }
      g_free(ds);
    }
    g_free(fdir);
    guint ndiv = 0;
    for (guint i = 0; i < h->nb; i++) {
      h->band[i].ft8_div = skim_hd_ft8_band_div(h->ft8, i);
      ndiv += h->band[i].ft8_div != SKIM_FT8_DIV_OFF;
    }
    if (ndiv) {
      g_message("ft8: %u band%s on both antennas — %s ([phase] digital)", ndiv, ndiv == 1 ? "" : "s",
                c->phase_digital == SKIM_FT8_DIV_MERGED
                    ? "each antenna decoded beside the combination, the messages merged"
                    : "the window measured on each antenna: the combination's reference antenna");
    }
    char *dials = skim_hd_ft8_dials_text(h->ft8);
    char *fj = skim_hd_ft8_status_json(h->ft8);
    if (!*dials) {
      g_message("ft8: no FT8/FT4 frequency inside the bands received (dial + %u-%u Hz within "
                "45 %% of the rate around a centre) — nothing to decode", c->ft8_lo_hz, c->ft8_hi_hz);
    } else {
      g_message("ft8: decoding %s (depth %u, %u thread%s)%s", dials, c->ft8_depth, c->ft8_threads,
                c->ft8_threads == 1 ? "" : "s",
                !strstr(fj, "\"decoder\":true") ? " — but no decoder (ionospotter-ft8d) found"
                : !c->ft8_feed ? "; the web page only, not the feed"
                : !h->feed ? "; no telnet feed — the web page only" : "; senders to the feed");
    }
    g_free(fj);
    g_free(dials);
  }

  if (c->inbox_on) {                                 /* [inbox]: before JS8 and OHF hand it messages */
    char base[24] = "";
    if (!c->inbox_calls && c->feed_call) {           /* blank = [feed] call's base (OK1ABC-1 → OK1ABC) */
      g_strlcpy(base, c->feed_call, sizeof base);
      char *d = strchr(base, '-');
      if (d) { *d = 0; }
      g_strstrip(base);
    }
    /* what is watched: the calls (blank = that base), then [inbox] groups,
     * each once */
    GPtrArray *w = g_ptr_array_new();
    char ok[32];
    if (c->inbox_calls) {
      for (char **p = c->inbox_calls; *p; p++) { g_ptr_array_add(w, *p); }
    } else if (base[0] && skim_hd_inbox_call_ok(base, ok, sizeof ok)) {
      g_ptr_array_add(w, base);
    }
    for (char **p = c->inbox_groups; p && *p; p++) {
      gboolean dup = FALSE;
      for (guint i = 0; i < w->len && !dup; i++) { dup = !g_ascii_strcasecmp(w->pdata[i], *p); }
      if (!dup) { g_ptr_array_add(w, *p); }
    }
    g_ptr_array_add(w, NULL);
    const char *const *calls = (const char *const *)w->pdata;
    if (calls[0]) {
      char *path = g_build_filename(g_get_user_state_dir(), "ionospotter", "inbox.tsv", NULL);
      h->inbox = skim_hd_inbox_new(path, calls);
      char *list = g_strjoinv(", ", (char **)calls);
      g_message("inbox: messages to %s on JS8 and OHF kept in %s%s", list, path,
                !c->js8 && !c->ohf ? " — but neither JS8 nor OHF is decoded" : "");
      g_free(list);
      g_free(path);
    } else {
      h->inbox_why = g_strdup("nothing to watch: [inbox] calls, groups or [feed] call");
      g_message("inbox: off — %s", h->inbox_why);
    }
    g_ptr_array_free(w, TRUE);
  }

  if (c->js8) {                                      /* [js8]: before the web page reads it */
    double centres[SKIM_HD_MAX_BANDS], rates[SKIM_HD_MAX_BANDS];
    for (guint i = 0; i < h->nb; i++) {
      centres[i] = h->band[i].centre_hz;
      rates[i] = c->band[i].rate;
    }
    char *jdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    /* a band on both antennas, [phase] digital = merged: each antenna
     * decoded beside the combination, a frame once (js8.h) */
    gboolean jmerged[SKIM_HD_MAX_BANDS] = { FALSE };
    for (guint i = 0; i < h->nb; i++) {
      jmerged[i] = c->band[i].phased && c->phase_digital == SKIM_FT8_DIV_MERGED;
    }
    const SkimHdJs8Config jc = {
      .submodes = c->js8_submodes, .lo_hz = c->js8_lo_hz, .hi_hz = c->js8_hi_hz,
      .threads = c->js8_threads, .serve = c->js8_serve, .clean_quality = c->js8_clean,
      .band_on = js8_on, .dir = jdir, .band_merged = jmerged, .spot = js8_spot,
      .cycle = js8_cycle, .user = h,
      .band_remote = remote, .tap = c->source == SKIM_HD_SOURCE_HUB ? js8_tap : NULL,
      /* the igate: only while JS8 may go to APRS-IS (the JSC dictionary is loaded for it) */
      .aprs = c->aprsis_on && (c->route[SKIM_HD_TO_APRSIS] & SKIM_HD_R_JS8) ? js8_aprs : NULL,
      /* the inbox: messages to the station put together */
      .inbox_match = h->inbox ? js8_inbox_match : NULL, .inbox = h->inbox ? js8_inbox_msg : NULL,
    };
    h->js8 = skim_hd_js8_new(&jc, h->nb, names, centres, rates);
    g_free(jdir);
    guint jdiv = 0;
    for (guint i = 0; i < h->nb; i++) {
      h->band[i].js8_div = skim_hd_js8_band_merged(h->js8, i);
      jdiv += h->band[i].js8_div;
    }
    if (jdiv) {
      g_message("js8: %u band%s on both antennas — each antenna decoded beside the combination, the "
                "frames merged ([phase] digital)", jdiv, jdiv == 1 ? "" : "s");
    }
    char *dials = skim_hd_js8_dials_text(h->js8);
    char *jj = skim_hd_js8_status_json(h->js8);
    if (!*dials) {
      g_message("js8: no JS8 frequency inside the bands received (dial + %u-%u Hz within "
                "45 %% of the rate around a centre) — nothing to decode", c->js8_lo_hz, c->js8_hi_hz);
    } else {
      GString *subs = g_string_new(NULL);
      static const char *const SUBS[] = { "normal", "fast", "turbo", "slow" };
      for (guint k = 0; k < 4; k++) {
        if (c->js8_submodes & (1u << k)) { g_string_append_printf(subs, "%s%s", subs->len ? "/" : "", SUBS[k]); }
      }
      g_message("js8: decoding %s (%s, %s, %u thread%s, clean from quality %.2f)%s", dials, subs->str,
                c->js8_serve ? "one decoder a dial kept running" : "a decoder run a period",
                c->js8_threads, c->js8_threads == 1 ? "" : "s", c->js8_clean,
                !strstr(jj, "\"decoder\":true") ? " — but no decoder (ionospotter-js8d) found"
                : !c->js8_feed ? "; the web page only, not the feed"
                : !h->feed ? "; no telnet feed — the web page only" : "; confirmed senders to the feed");
      g_string_free(subs, TRUE);
    }
    g_free(jj);
    g_free(dials);
  }

  if (c->jtty) {                               /* a band's jtty: before the web page reads it */
    double centres[SKIM_HD_MAX_BANDS], rates[SKIM_HD_MAX_BANDS];
    for (guint i = 0; i < h->nb; i++) {
      centres[i] = h->band[i].centre_hz;
      rates[i] = c->band[i].rate;
    }
    char *tdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    gboolean tmerged[SKIM_HD_MAX_BANDS] = { FALSE };   /* [phase] merged_jtty */
    for (guint i = 0; i < h->nb; i++) { tmerged[i] = c->band[i].phased && c->phase_merged_jtty; }
    const SkimHdJttyConfig tc = { .band_on = jtty_on, .dir = tdir, .band_merged = tmerged, .spot = jtty_spot, .user = h,
                                  .band_remote = remote,
                                  .tap = c->source == SKIM_HD_SOURCE_HUB ? jtty_tap : NULL };
    h->jtty = skim_hd_jtty_new(&tc, h->nb, names, centres, rates);
    g_free(tdir);
    guint ntm = 0;
    for (guint i = 0; i < h->nb; i++) {
      h->band[i].jtty_div = skim_hd_jtty_band_merged(h->jtty, i);
      ntm += h->band[i].jtty_div;
    }
    if (ntm) {
      g_message("jtty: %u band%s on both antennas — each antenna decoded beside the combination, "
                "a transmission once ([phase] merged_jtty)", ntm, ntm == 1 ? "" : "s");
    }
    char *tj = skim_hd_jtty_status_json(h->jtty);
    guint nd = 0;
    for (guint i = 0; i < h->nb; i++) { nd += skim_hd_jtty_band_used(h->jtty, i); }
    g_message("jtty: %s", !nd ? "no JTTY frequency inside the bands received (dial + 200-2800 Hz within 45 % of "
                                "the rate around a centre) — nothing to decode"
                     : !strstr(tj, "\"decoder\":true") ? "its frequencies are received, but no decoder (ionospotter-jttyd) found"
                     : "WSJT-X's receiver on each JTTY frequency the bands hold (200-2800 Hz above the dial)");
    g_free(tj);
  }
  if (c->ohf) {                                /* a band's ohf: before the web page reads it */
    double centres[SKIM_HD_MAX_BANDS], rates[SKIM_HD_MAX_BANDS];
    for (guint i = 0; i < h->nb; i++) {
      centres[i] = h->band[i].centre_hz;
      rates[i] = c->band[i].rate;
    }
    /* what was sent, kept in the state dir — never /tmp, it outlives a reboot */
    char *odir = c->ohf_save ? g_build_filename(g_get_user_state_dir(), "ionospotter", "ohf", NULL) : NULL;
    gboolean omerged[SKIM_HD_MAX_BANDS] = { FALSE };   /* [phase] merged_ohf */
    for (guint i = 0; i < h->nb; i++) { omerged[i] = c->band[i].phased && c->phase_merged_ohf; }
    const SkimHdOhfConfig oc = { .band_on = ohf_on, .dials = c->ohf_dials, .narrow = c->ohf_narrow, .deep = c->ohf_deep,
                                 .save_dir = odir, .keep_days = c->ohf_keep_days, .max_mb = c->ohf_max_mb,
                                 .band_merged = omerged, .spot = ohf_spot, .heard = ohf_heard, .report = ohf_report,
                                 .deep_frame = ohf_deep_frame, .aprs = ohf_aprs,
                                 .text = h->inbox ? ohf_text : NULL, .user = h,
                                 .band_remote = remote,
                                 .tap = c->source == SKIM_HD_SOURCE_HUB ? ohf_tap : NULL };
    h->ohf = skim_hd_ohf_new(&oc, h->nb, names, centres, rates);
    guint nom = 0;
    for (guint i = 0; i < h->nb; i++) {
      h->band[i].ohf_div = skim_hd_ohf_band_merged(h->ohf, i);
      nom += h->band[i].ohf_div;
    }
    if (nom) {
      g_message("ohf: %u band%s on both antennas — each antenna decoded beside the combination by the same "
                "helper, a burst once, a file put together from what each heard ([phase] merged_ohf)",
                nom, nom == 1 ? "" : "s");
    }
    char *oj = skim_hd_ohf_status_json(h->ohf);
    guint nd = 0;
    for (guint i = 0; i < h->nb; i++) { nd += skim_hd_ohf_band_used(h->ohf, i); }
    g_message("ohf: %s%s%s", !nd ? "no OHF frequency inside the bands received (dial + 200-2800 Hz within 45 % of "
                                  "the rate around a centre) — nothing to decode"
                       : !strstr(oj, "\"decoder\":true") ? "its frequencies are received, but no decoder (ionospotter-ohfd) found"
                       : "open-hf-2800's receiver on each OHF frequency the bands hold",
              nd && odir ? "; what was sent kept in " : "", nd && odir ? odir : "");
    g_free(oj);
    g_free(odir);
  }
  if (c->time) {                               /* a band's time: before the web page reads it */
    double centres[SKIM_HD_MAX_BANDS], rates[SKIM_HD_MAX_BANDS];
    gboolean time_on[SKIM_HD_MAX_BANDS], time_ab[SKIM_HD_MAX_BANDS], two = FALSE;
    for (guint i = 0; i < h->nb; i++) {
      centres[i] = h->band[i].centre_hz;
      rates[i] = c->band[i].rate;
      time_on[i] = c->band[i].time;
      time_ab[i] = c->band[i].time && c->band[i].phased;
      two |= time_ab[i];
    }
    char *tdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    double path[SKIM_HD_MAX_BANDS], path_sd[SKIM_HD_MAX_BANDS];
    const SkimTsPath kind = c->source == SKIM_HD_SOURCE_MOCK ? SKIM_TS_PATH_NONE : c->rp_skrs ? SKIM_TS_PATH_SKRS : SKIM_TS_PATH_P1;
    for (guint i = 0; i < h->nb; i++) {
      path[i] = skim_timesig_path_us(kind, rates[i], &path_sd[i]);
      if (isfinite(c->ntp_path_us)) { path[i] = c->ntp_path_us; }   /* the manager's word */
    }
    SkimHdTimesigConfig tc = { .band_on = time_on, .band_ab = time_ab, .dir = tdir, .clock_ppm = c->host_ppm[0],
                               .path_us = path, .path_sd_us = path_sd, .ideal = kind == SKIM_TS_PATH_NONE };
    tc.have_pos = map_centre(c->locator, TRUE, &tc.lat, &tc.lon) && map_centre(c->locator, FALSE, &tc.lat_out, &tc.lon_out);
    h->timesig = skim_hd_timesig_new(&tc, h->nb, names, centres, rates);
    g_free(tdir);
    GString *in = g_string_new(NULL), *out = g_string_new(NULL);
    for (guint k = 0; k < SKIM_TS_N; k++) {
      if (k == SKIM_TS_DCF77P || !skim_timesig_near((SkimTsId)k, tc.have_pos, tc.lat, tc.lon)) { continue; }
      gboolean got = FALSE;
      for (guint i = 0; i < h->nb; i++) { got |= time_on[i] && skim_timesig_covers(centres[i], rates[i], SKIM_TS_STATION[k].hz); }
      g_string_append_printf(got ? in : out, "%s%s", (got ? in : out)->len ? ", " : "", SKIM_TS_STATION[k].name);
    }
    g_message("time: %s%s%s%s%s", in->len ? in->str : "no time signal inside the band at its rate — nothing to decode",
              in->len && out->len ? " (outside the band at its rate: " : "", in->len ? out->str : "", in->len && out->len ? ")" : "",
              in->len && two ? " — on both antennas: each decoded by itself, a station taken from the better one" : "");
    g_string_free(in, TRUE);
    g_string_free(out, TRUE);
  }
  if (c->ncdxf_on && c->source != SKIM_HD_SOURCE_HUB) {     /* a worker's bands: measured at its hub */
    double centres[SKIM_HD_MAX_BANDS], rates[SKIM_HD_MAX_BANDS], path[SKIM_HD_MAX_BANDS];
    const SkimTsPath kind = c->source == SKIM_HD_SOURCE_MOCK ? SKIM_TS_PATH_NONE : c->rp_skrs ? SKIM_TS_PATH_SKRS : SKIM_TS_PATH_P1;
    for (guint i = 0; i < h->nb; i++) {
      centres[i] = h->band[i].centre_hz;
      rates[i] = c->band[i].rate;
      path[i] = skim_timesig_path_us(kind, rates[i], NULL);
    }
    char *ndir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    const char *url = g_getenv("SKIM_NCDXF_URL");      /* a gate's stand-in; the test signal asks nobody else */
    if (!c->ncdxf_list) { url = NULL; } else if (!url && c->source != SKIM_HD_SOURCE_MOCK) { url = SKIM_NCDXF_STATUS_URL; }
    SkimHdNcdxfConfig nc = { .dir = ndir, .clock_ppm = c->host_ppm[0], .path_us = path, .status_url = url };
    nc.have_pos = map_centre(c->locator, FALSE, &nc.lat, &nc.lon);
    h->ncdxf = skim_hd_ncdxf_new(&nc, h->nb, names, centres, rates);
    skim_hd_prop_set_beacons(h->prop, h->ncdxf ? prop_beacons : NULL, h);   /* one value more of the bands' conditions */
    g_free(ndir);
    GString *on = g_string_new(NULL);
    for (guint i = 0; i < h->nb; i++) {
      if (skim_hd_ncdxf_band_used(h->ncdxf, i)) { g_string_append_printf(on, "%s%s", on->len ? ", " : "", h->band[i].name); }
    }
    g_message(on->len ? "ncdxf: the beacons are measured on %s (Statistics \342\206\222 NCDXF beacons)"
                      : "ncdxf: no band holds a beacon frequency (14100, 18110, 21150, 24930, 28200 kHz) at its rate%s", on->str);
    g_string_free(on, TRUE);
  }
  if (c->ntp_on && h->timesig && c->source != SKIM_HD_SOURCE_HUB) {   /* the test signal's time: to this computer alone */
    const SkimHdNtpdConfig nc = { .port = c->ntp_port, .this_pc = c->source == SKIM_HD_SOURCE_MOCK, .clock = ntp_clock, .user = h->timesig };
    h->ntpd = skim_hd_ntpd_new(&nc);
  } else if (c->ntp_on) {
    g_message("ntp: off — no band decodes the time signals (a band's mode time, docs/NTP.md)");
  }
  if (c->voacap) {                             /* the prediction: its own thread, a minute after the start */
    SkimHdVoacapConfig vc = {
      .power_w = c->voacap_power_w, .gain_dbi = c->voacap_gain_dbi, .noise_dbw = c->voacap_noise,
      .min_angle = c->voacap_min_angle, .req_snr = c->voacap_req_snr, .ssn = c->voacap_ssn,
      .delay_s = 60,
    };
    g_strlcpy(vc.locator, c->locator, sizeof(vc.locator));
    char *sdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    vc.state_dir = sdir;
    const char *env_delay = g_getenv("SKIM_VOACAP_DELAY_S");   /* the gates' */
    if (env_delay) { vc.delay_s = (guint)g_ascii_strtoull(env_delay, NULL, 10); }
    vc.voacapl = g_getenv("SKIM_VOACAPL");
    vc.ssn_url = g_getenv("SKIM_VOACAP_SSN_URL");
    h->voacap = skim_hd_voacap_new(&vc);
    g_free(sdir);
  }
  if (c->mqtt_on) {                            /* the top bar's values: its own thread */
    const SkimHdMqttConfig mc = {
      .broker = c->mqtt_broker,
      .v = { { c->mqtt_topic[0], c->mqtt_prefix[0], c->mqtt_suffix[0] },
             { c->mqtt_topic[1], c->mqtt_prefix[1], c->mqtt_suffix[1] } },
    };
    h->mqtt = skim_hd_mqtt_new(&mc);
    g_message("mqtt: %s%s%s at %s → the page's top bar", c->mqtt_topic[0] ? c->mqtt_topic[0] : "",
              c->mqtt_topic[0] && c->mqtt_topic[1] ? ", " : "", c->mqtt_topic[1] ? c->mqtt_topic[1] : "",
              c->mqtt_broker);
  }
  igate_start(h);                              /* [aprsis], [sondehub]: their own threads */

  if (c->source != SKIM_HD_SOURCE_HUB && c->source != SKIM_HD_SOURCE_MOCK) {
    char *sdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    h->rp = skim_hd_rp_new(sdir, NULL, rp_default_host(c));
    skim_hd_rp_keep_log(h->rp, sdir);
    /* the board a probe found before: the source's limits until the next
     * probe or the agent says it (docs/BOARDS.md); [rp] board, the
     * manager's word, before both — the probe takes it too */
    h->rp_last_board = skim_hd_rp_last_board(sdir);
    if (c->rp_board) { skim_hd_rp_set_board(h->rp, c->rp_board); }
    skim_iq_source_set_board(c->rp_board ? c->rp_board : h->rp_last_board);
    if (!c->rp_board && h->rp_last_board) {
      char *m = skim_hd_config_board_misfit(c, h->rp_last_board);
      if (m) { g_warning("redpitaya: the config does not fit the %s found before: %s", sk_board_by_key(h->rp_last_board)->name, m); }
      g_free(m);
    }
    g_free(sdir);
  }
  SkimHdWeb *web = NULL;
  if (h->http_port > 0) {
    double centres[SKIM_HD_MAX_BANDS], rates[SKIM_HD_MAX_BANDS];
    for (guint i = 0; i < h->nb; i++) {
      centres[i] = h->band[i].centre_hz;
      rates[i] = c->band[i].rate;
    }
    h->wf = skim_hd_waterfall_new(h->nb, names, centres, rates);
    if (c->fastrx) {
      h->fastrx = skim_hd_fastrx_new();
      skim_iq_source_set_fastrx(h->fastrx);
    }
    const SkimHdWebHooks hooks = {
      .status = web_status, .stats = web_stats, .log = web_log, .config = web_config,
      .spotters = web_spotters, .spots = web_spots, .skimsrv = web_skimsrv, .wspr = web_wspr,
      .ft8 = web_ft8, .js8 = web_js8, .jtty = web_jtty, .voacap = web_voacap, .prop = web_prop, .extcmp = web_extcmp,
      .time = web_time, .ncdxf = web_ncdxf, .ohf = web_ohf, .ohf_saved = web_ohf_saved, .ohf_file = web_ohf_file,
      .config_post = web_config_post, .config_import = web_config_import,
      .restart = web_restart, .rollback = web_rollback,
      .deepcw = web_deepcw, .ptt = web_ptt,
      .goodcalls = web_goodcalls, .goodcalls_post = web_goodcalls_post, .aprsis_post = web_aprsis_post,
      .ohfd_post = web_ohfd_post, .inbox = web_inbox, .inbox_post = web_inbox_post,
      .panorama = web_panorama, .panorama_post = web_panorama_post,
      .speedtest = web_speedtest, .speedtest_post = web_speedtest_post, .share_post = web_share_post,
      .v4bench = web_v4bench,
      .update = web_update, .update_post = web_update_post,
      .redpitaya = web_redpitaya, .redpitaya_post = web_redpitaya_post,
      .ppm = web_ppm, .ppm_post = web_ppm_post, .radios = web_radios,
      .phase = web_phase_get, .phase_post = web_phase_post, .phase_hist = web_phase_hist,
      .waterfall = web_waterfall, .fastrx = web_fastrx, .db = web_db,
      .user = h,
    };
    web = skim_hd_web_new((guint16)h->http_port, (const char *const *)c->settings_from,
                          &hooks, &err);
    if (!web) {
      g_warning("web: port %d: %s — web page off", h->http_port, err->message);
      g_clear_error(&err);
    } else {
      char *from = g_strjoinv(", ", c->settings_from);
      g_message("web: http://<this machine>:%d/ (JSON: /status.json); settings "
                "from %s", h->http_port, from);
      g_free(from);
      /* [status] https_port: the same page over TLS — a secure context for
       * the LAN's browsers (Fast RX's AudioWorklet) without a proxy */
      h->https_port = c->https_port < 0 ? 8443 : c->https_port;
      if (h->https_port > 0 && h->https_port != h->http_port) {
        char *sdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL), *what = NULL;
        GTlsCertificate *cert = skim_hd_tls_cert(c->https_cert, c->https_key, sdir, &what, &err);
        g_free(sdir);
        if (!cert || !skim_hd_web_listen_tls(web, (guint16)h->https_port, cert, &err)) {
          g_warning("web: https port %d: %s — the page over http only", h->https_port, err ? err->message : "?");
          g_clear_error(&err);
          h->https_port = 0;
        } else {
          g_message("web: https://<this machine>:%d/ — %s", h->https_port, what);
        }
        g_free(what);
        g_clear_object(&cert);
      } else {
        h->https_port = 0;
      }
      if (c->visitors_login) {
        char *vdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
        h->vis = skim_hd_visitors_new(vdir, &err);
        g_free(vdir);
        if (!h->vis) {
          g_warning("visitors: %s — no sign-in, the page is open to all", err->message);
          g_clear_error(&err);
        } else {
          char *fr = g_strjoinv(", ", c->visitors_free);
          g_message("visitors: from outside %s they sign in with a call; the log: %s", fr,
                    skim_hd_visitors_path(h->vis));
          g_free(fr);
          skim_hd_waterfall_set_view_cb(h->wf, wf_view, h);
        }
      }
      /* free_from also says who is at home (sees CPU, temperature, lost) */
      skim_hd_web_set_visitors(web, h->vis, (const char *const *)c->visitors_free);
      /* [access]: windows of the page from outside */
      const SkimHdWebAccess acc = { c->access_per_ip, c->access_users, c->access_max_min,
                                    c->access_busy_min };
      skim_hd_web_set_access(web, &acc);
      skim_hd_web_set_relay_key(web, h->relay_key);      /* [server] waterfall: the uplink's viewers */
      h->web = web;
      g_message("access: from outside %u window(s) an address, %u in all, %u min each%s (%u min while full)",
                acc.per_ip, acc.users, acc.max_min, acc.max_min ? "" : " = no limit", acc.busy_min);
      /* the manager: an address in settings_from AND the password */
      char *mdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
      h->mgr = skim_hd_manager_new(mdir, &err);
      g_free(mdir);
      if (!h->mgr) {
        g_warning("manager: %s — nobody may change the settings from the page", err->message);
        g_clear_error(&err);
      } else {
        skim_hd_web_set_manager(web, h->mgr);
        if (skim_hd_manager_setup_code(h->mgr)) {
          g_message("manager: no password yet — open the page from %s, Manager, and set one with "
                    "the setup code %s (also in %s), or run: ionospotter --set-password",
                    c->settings_from[0] ? c->settings_from[0] : "this machine",
                    skim_hd_manager_setup_code(h->mgr), skim_hd_manager_setup_path(h->mgr));
        }
      }
      /* the page's picture (uploaded from Settings) and its text */
      char *bdir = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
      g_mkdir_with_parents(bdir, 0700);
      skim_hd_web_set_banner(web, bdir, c->page_banner_text);
      g_free(bdir);
      /* the link ([link], docs/LINK.md): the origins it answers — the
       * application the page opens is one of them */
      if (c->link_origins || c->link_app) {
        GPtrArray *lo = g_ptr_array_new_with_free_func(g_free);
        for (char **o = c->link_origins; o && *o; o++) { g_ptr_array_add(lo, g_strdup(*o)); }
        char *ao = c->link_app ? skim_hd_config_origin(c->link_app, TRUE) : NULL;
        gboolean have = ao == NULL;
        for (guint i = 0; i < lo->len && !have; i++) { have = strcmp(g_ptr_array_index(lo, i), ao) == 0; }
        if (!have) { g_ptr_array_add(lo, ao); } else { g_free(ao); }
        g_message("link: the page answers %u web application%s in the browser%s%s", lo->len,
                  lo->len == 1 ? "" : "s", c->link_app ? ", opens " : "", c->link_app ? c->link_app : "");
        g_ptr_array_add(lo, NULL);
        skim_hd_web_set_link(web, (const char *const *)lo->pdata, c->link_app);
        g_ptr_array_unref(lo);
      }
    }
  }

  /* the hub server: workers on other PCs connect for the bands named after
   * them (and to be listed as available, with nothing assigned yet) */
  if (c->hub_port > 0 && c->source != SKIM_HD_SOURCE_HUB) {
    SkimHdHubBand hb[SKIM_HD_MAX_BANDS];
    for (guint i = 0; i < h->nb; i++) {
      hb[i] = (SkimHdHubBand){ c->band[i].name, c->band[i].worker, c->band[i].rate, c->band[i].phased };
    }
    h->hub = skim_hd_hub_new((guint16)c->hub_port, (const char *const *)c->hub_allow, hb, h->nb,
                             hub_assign, hub_spot, h, &err);
    if (h->hub) {                                /* its workers' machines in its history */
      char *wd = g_build_filename(g_get_user_state_dir(), "ionospotter", "workers", NULL);
      h->whist = skim_hd_whist_new(wd);
      g_free(wd);
    }
    if (h->hub) {
      skim_hd_hub_set_line_cb(h->hub, hub_line, h);
      skim_hd_hub_set_joined_cb(h->hub, cluster_joined, h);   /* the cluster's files */
      cluster_files_tick(h);                     /* … as they are now */
    }
    if (!h->hub) {
      g_warning("hub: port %d: %s — no workers", c->hub_port, err->message);
      g_clear_error(&err);
    } else {
      g_message("hub: workers may connect on port %u (from %s)", skim_hd_hub_port(h->hub),
                c->hub_allow[0]);
    }
  }
  for (guint i = 0; i < h->nb; i++) {
    h->hub_workers |= h->band[i].worker != NULL;
    if (h->band[i].worker && strcmp(h->band[i].worker, SKIM_HD_HUB_AUTO) == 0) {
      g_message("decode: %s offered to a helper on the LAN%s", h->band[i].name,
                h->hub ? " — not decoded here" : " — but there is no hub server: not decoded at all");
    } else if (h->band[i].worker) {
      g_message("decode: %s on the worker %s%s", h->band[i].name, h->band[i].worker,
                h->hub ? "" : " — but there is no hub server: not decoded at all");
    }
  }

  h->disco = skim_hd_discovery_new(disco_info, h, NULL, &err);
  if (!h->disco) {
    g_warning("discovery: %s — this spotter will not be found on the LAN", err->message);
    g_clear_error(&err);
  }

  /* [share]: this PC as a Red Pitaya (p1share.h, docs/SHARE.md) — before the
   * source, so that its own share is known the moment it first looks */
  if (c->share && c->source == SKIM_HD_SOURCE_HUB) {
    h->share_why = g_strdup("a worker: its IQ is its hub's — share it there");
    g_message("share: %s", h->share_why);
  } else if (c->share) {
    SkimHdShareBand sb[SKIM_HD_MAX_BANDS];
    guint nshared = 0;
    for (guint i = 0; i < h->nb; i++) {
      sb[i] = (SkimHdShareBand){ c->band[i].name, c->band[i].centre_hz, c->band[i].rate, c->band[i].phased,
                                 c->band[i].input, c->share_in[i] };
      nshared += c->share_in[i] != 0;
    }
    char *sd = g_build_filename(g_get_user_state_dir(), "ionospotter", NULL);
    g_mkdir_with_parents(sd, 0700);
    SkimHdShareLimits lim = { .clients = c->share_clients, .mbps = c->share_mbps,
                              .default_input = c->share_default_input, .bind = g_getenv("SKIM_SHARE_BIND"),
                              .state_dir = sd };
    const char *os = g_getenv("SKIM_SHARE_ORPHAN_S");
    if (os && os[0]) { lim.orphan_s = (guint)CLAMP(g_ascii_strtoull(os, NULL, 10), 1, 600); }
    guint vv[3] = { 0, 0, 0 };
    sscanf(SKIMMER_VERSION, "%u.%u.%u", &vv[0], &vv[1], &vv[2]);
    for (guint k = 0; k < 3; k++) { lim.version[k] = (guint8)MIN(vv[k], 255u); }
    h->share = skim_hd_share_new(sb, h->nb, &lim, &err);
    g_free(sd);
    if (!h->share) {
      h->share_why = g_strdup(err->message);     /* the page says "Not serving: " before it */
      g_warning("share: %s — other programs cannot take the IQ from this PC", err->message);
      g_clear_error(&err);
    } else {
      g_message("share: this PC answers as a Red Pitaya on UDP %u — %u band%s shared, %u client%s at most",
                skim_hd_share_port(h->share), nshared, nshared == 1 ? "" : "s", c->share_clients,
                c->share_clients == 1 ? "" : "s");
      char *hp = g_build_filename(g_get_user_state_dir(), "ionospotter", "share-hist.bin", NULL);
      h->shist = skim_hd_share_hist_new(hp);      /* what it does, by the minute */
      g_free(hp);
    }
  }

  h->loop = g_main_loop_new(NULL, FALSE);
  g_unix_signal_add(SIGINT, on_signal, h);
  g_unix_signal_add(SIGTERM, on_signal, h);
  if (c->source == SKIM_HD_SOURCE_HUB) {
    h->src = skim_iq_source_hub_new(c, hub_link, hub_frag);   /* takes the link */
    skim_iq_source_hub_set_file_cb(h->src, cluster_file_in, h);   /* the hub's files */
    skim_iq_source_hub_set_ctl_cb(h->src, hub_ctl_in, h);         /* its page's phasing */
    h->src->cfg = c;
    h->src->iq_cb = rx_iq_cb;
    h->src->iq_user = h;
  } else {
    h->src = skim_iq_source_new(c, h->take_over, rx_iq_cb, h);
  }
  h->src->iq2_cb = rx_iq2_cb;                  /* phased bands (ip=ab)        */
  h->src->tx_cb = rx_tx_cb;                    /* a worker: the hub's PTT     */
  g_free(hub_frag);
  if (c->source == SKIM_HD_SOURCE_HPSDR_P1) {
    const glong rm = skim_hd_rmem_max();
    if (rm >= 0 && rm < SKIM_HD_RMEM_MIN) {
      g_warning("udp: the kernel lets a socket buffer only %ld kB (net.core.rmem_max) — a Red Pitaya's "
                "streams want %d MB, or a short hiccup loses IQ; as root: %s", rm / 1024,
                SKIM_HD_RMEM_WANT >> 20, skim_hd_rmem_command());
    }
  }
  schedule_tick(h);                            /* utc= windows before any IQ  */
  skim_iq_source_start(h->src);                /* first start attempt now     */
  tick(h);
  if (!h->exit_code) {                         /* a quit before run is lost   */
    g_timeout_add_seconds(1, tick, h);
    g_main_loop_run(h->loop);
  }

  /* main execs itself at the end (an update, a restart from the page): the
   * telnet feeds give their listeners and clients to the next process */
  if (h->exit_code == EXIT_RESTART && g_strcmp0(g_getenv("SKIM_SUPERVISED"), "1") != 0) {
    skim_handoff_arm();
  }

  /* Teardown: the radio first (stop — only if the stream is still ours),
   * then the engines, then the feed they spot into. */
  h->web = NULL;
  g_clear_pointer(&web, skim_hd_web_free);
  g_clear_pointer(&h->rp, skim_hd_rp_free);     /* a job in flight is cancelled */
  g_clear_pointer(&h->rp_last_board, g_free);
  g_clear_pointer(&h->ppm, skim_ppm_rbn_free);
  g_clear_pointer(&h->speedtest, skim_hd_speedtest_free);
  g_clear_pointer(&h->disco, skim_hd_discovery_free);
  g_cancellable_cancel(h->dcw_cancel);         /* a fetch in flight stops      */
  if (h->dcw_thread) { g_thread_join(h->dcw_thread); }
  if (h->v4b_thread) { g_thread_join(h->v4b_thread); }
  g_clear_pointer(&h->dlship, skim_hd_dlship_free);   /* it sends through src  */
  g_clear_pointer(&h->src, skim_iq_source_free);
  g_clear_pointer(&h->share, skim_hd_share_free);     /* nothing pushes into it; its clients written down */
  g_clear_pointer(&h->shist, skim_hd_share_hist_free);  /* saves                                    */
  g_clear_pointer(&h->share_why, g_free);
  digi_stop(h);                                       /* the front ends' last blocks */
  g_clear_pointer(&h->wspr, skim_hd_wspr_free);      /* nothing pushes into it */
  g_clear_pointer(&h->wspr_fold, g_hash_table_unref); /* its thread has ended */
  g_clear_pointer(&h->ft8, skim_hd_ft8_free);        /* … before the feed it spots to */
  g_clear_pointer(&h->js8, skim_hd_js8_free);
  g_clear_pointer(&h->jtty, skim_hd_jtty_free);
  if (h->od_tick) {                                   /* it reads h->ohf */
    g_source_remove(h->od_tick);
    h->od_tick = 0;
  }
  g_clear_pointer(&h->ohf, skim_hd_ohf_free);
  g_clear_pointer(&h->ntpd, skim_hd_ntpd_free);        /* it reads their clock */
  g_clear_pointer(&h->timesig, skim_hd_timesig_free);  /* writes its last minutes */
  skim_hd_prop_set_beacons(h->prop, NULL, NULL);
  g_clear_pointer(&h->ncdxf, skim_hd_ncdxf_free);      /* … and its last cycle */
  g_clear_pointer(&h->inbox, skim_hd_inbox_free);     /* after JS8 and OHF: they hand it messages */
  g_clear_pointer(&h->inbox_why, g_free);
  g_clear_pointer(&h->voacap, skim_hd_voacap_free);
  g_clear_pointer(&h->mqtt, skim_hd_mqtt_free);
  g_clear_pointer(&h->igate, skim_hd_igate_free);
  g_clear_pointer(&h->ighist, skim_igate_hist_free);   /* its senders are gone */
  g_clear_pointer(&h->aprs_why, g_free);
  g_clear_pointer(&h->sh_why, g_free);
  g_clear_pointer(&h->od_why, g_free);
  g_clear_pointer(&h->uplink, skim_uplink_free);       /* what waits stays unsent: the server never had it */
  g_clear_pointer(&h->relay_key, g_free);
  g_clear_pointer(&h->pskr, skim_pskr_free);         /* … and what waits, sent once */
  g_clear_pointer(&h->wf, skim_hd_waterfall_free);   /* nothing pushes into it */
  skim_iq_source_set_fastrx(NULL);
  g_clear_pointer(&h->fastrx, skim_hd_fastrx_free);
  g_clear_pointer(&h->vis, skim_hd_visitors_free);   /* the open visits logged */
  g_clear_pointer(&h->mgr, skim_hd_manager_free);
  g_clear_pointer(&h->hub, skim_hd_hub_free);     /* nothing pushes any more   */
  g_clear_pointer(&h->whist, skim_hd_whist_free);   /* saves                     */
  for (guint i = 0; i < h->nb; i++) {
    for (guint k = 0; k < M_N; k++) { skim_pipeline_free(h->band[i].dec[k].p); }
    g_clear_pointer(&h->band[i].pairs, skim_rtty_pairs_unref);
    skim_rec_free(h->band[i].rec);
    g_clear_pointer(&h->band[i].phist, skim_phase_hist_free);   /* the minute in hand */
    g_clear_pointer(&h->band[i].dhist, skim_digi_hist_free);    /* after FT8 and JS8 */
    g_free(h->band[i].dl_grp);
    g_free(h->band[i].r_phj);
    g_free(h->band[i].r_ca);
    g_free(h->band[i].r_cb);
    if (h->band[i].dl_guard) { g_array_unref(h->band[i].dl_guard); }
    BandComb *const bcs[2] = { &h->band[i].bcd, &h->band[i].bcw };
    for (guint w = 0; w < 2; w++) {
      g_clear_pointer(&bcs[w]->bc, skim_band_combine_free);
      g_clear_pointer(&bcs[w]->y, g_free);
      g_clear_pointer(&bcs[w]->ca, g_free);
      g_clear_pointer(&bcs[w]->cb, g_free);
    }
  }
  g_clear_pointer(&h->disk, skim_hd_disk_free);
  g_clear_pointer(&h->mem, skim_hd_mem_free);
  g_clear_pointer(&h->cdrop, skim_hd_cache_drop_free);
  g_clear_pointer(&h->stats, skim_stats_free);  /* saves                       */
  g_clear_pointer(&h->gov, skim_hd_governor_free);
  g_clear_pointer(&h->gov_fpga, skim_hd_governor_free);
  g_clear_pointer(&h->archive, skim_hd_archive_free);   /* flushes             */
  g_clear_pointer(&h->dbq_pub, skim_hd_dbq_free);       /* before the writer   */
  g_clear_pointer(&h->dbq_mgr, skim_hd_dbq_free);
  g_clear_pointer(&h->spotdb, skim_hd_spotdb_free);     /* writes what waits   */
  g_clear_pointer(&h->dlog, skim_hd_datalog_free);
  g_clear_pointer(&h->dl_in, g_hash_table_unref);
  g_clear_pointer(&h->wlog, g_hash_table_unref);
  g_clear_pointer(&h->cf_sent, g_hash_table_unref);
  g_clear_pointer(&h->archive_err, g_free);
  g_clear_pointer(&h->temp_paths, g_ptr_array_unref);
  g_clear_pointer(&h->peers, skim_hd_peers_free);  /* they spot into the feed */
  g_clear_pointer(&h->feed, skim_rbn_feed_free);   /* it relays to rbn: first */
  g_clear_pointer(&h->wsjtx, skim_hd_wsjtx_free);
  g_clear_pointer(&h->rbn, skim_rbn_feed_free);
  g_clear_pointer(&h->sett, g_free);
  g_clear_pointer(&h->sett_level, g_free);
  spot_log_save(h);                  /* nothing spots any more: the page's spots kept */
  own_save(h);                       /* … and the station's own dictionary of today */
  g_clear_pointer(&h->spot_log, skim_hd_spotlog_free);
  g_clear_pointer(&h->prop, skim_hd_prop_free);      /* the opening running now kept */
  g_clear_pointer(&h->extcmp, skim_hd_extcmp_free);
  g_clear_pointer(&h->spot_path, g_free);
  g_clear_pointer(&h->scp, skim_scp_updater_free);
  g_clear_pointer(&h->upd, skim_hd_updater_free);
  skim_hd_update_stopped(&h->upd_env);         /* an orderly end, whatever code */
  if (h->exit_code == EXIT_RESTART && g_strcmp0(g_getenv("SKIM_SUPERVISED"), "1") != 0) {
    g_message("restart: starting again%s%s", h->exec_path ? " from " : "",
              h->exec_path ? h->exec_path : "");
    fflush(stdout);
    if (h->exec_path) { skim_hd_update_exec(h->exec_path, h->argv); }
    skim_handoff_export();
    execv("/proc/self/exe", h->argv);
    g_printerr("restart: exec failed: %s — exiting %d\n", g_strerror(errno), EXIT_RESTART);
  }
  g_message("stopped");
  return h->exit_code;
}
