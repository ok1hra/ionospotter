/* p1share.h — the shared IQ: this PC as a Red Pitaya (docs/SHARE.md).
 *
 * Other programs on the LAN — CW Skimmer Server through HermesIntf, Thetis,
 * SDR Console, another IonoSpotter — find this PC by the HPSDR Protocol 1
 * discovery as Pavel Demin's sdr_receiver_hpsdr answers it, and get the IQ
 * of the bands this IonoSpotter receives (Dan, 2026-12-19: "ideálně by se
 * ionospoter měl chovat stejně jako samotné SDR"). Each client has receivers
 * of its own, kept apart by its address and port: what it sends reaches only
 * them — never the radio, never another client. A receiver whose centre and
 * rate are a band's gets that band's IQ as the board sent it, byte for byte;
 * any other gets zeros for now (its reason in the status).
 *
 * The data stays the decoders' (invariants in docs/SHARE.md): the source's
 * thread copies a block into a band's ring and goes on — no lock, no wait;
 * a thread of its own paces every client as a board does (a clock of its
 * own behind a buffer, the source's rate followed), fills what is missing
 * with zeros so that its samples stay its time, and keeps a band's
 * receivers of one client on one index (IN1 and IN2 sample for sample).
 *
 * Threading: skim_hd_share_push on the source's threads (one band's pushes
 * never overlap — the source's own order); everything else on the main
 * loop. Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_HD_SHARE_PORT       1024
#define SKIM_HD_SHARE_MAX_BANDS  32
#define SKIM_HD_SHARE_PER_ADDR   2      /* streams from one address           */

typedef struct _SkimHdShare SkimHdShare;

/* A band received here, and what of it is shared. */
typedef struct {
  const char *name;           /* "20m"                                       */
  double      centre_hz;      /* its true centre                             */
  guint       rate;           /* 48000 … 384000                              */
  gboolean    phased;         /* both inputs in one push: A = IN1, B = IN2   */
  guint       input;          /* not phased: 0 = IN1, 1 = IN2 (the IQ pushed) */
  guint8      shared;         /* bit 0 IN1, bit 1 IN2 — ticked in [share] bands */
} SkimHdShareBand;

typedef struct {
  guint        clients;        /* streams at most (1–8)                       */
  double       mbps;           /* all of them on the wire at most (loopback not counted) */
  guint        default_input;  /* 0 = IN1, 1 = IN2: for a program that sends no ADC word */
  const char  *bind;           /* NULL = 0.0.0.0:1024; "addr:port" (SKIM_SHARE_BIND) */
  guint        orphan_s;       /* port-unreachable for so long = gone (10)    */
  const char  *state_dir;      /* <state>/ionospotter: share-clients.tsv      */
  guint8       version[3];     /* IonoSpotter's, for the discovery reply      */
  double       ddc_ns;         /* ns a unit of the DDC's work until measured (0: the
                                * prior, 1 ns; a gate's way to a CPU with no room) */
} SkimHdShareLimits;

/* Binds the port and starts serving; NULL + error when the port is taken. */
SkimHdShare *skim_hd_share_new(const SkimHdShareBand *bands, guint nb, const SkimHdShareLimits *lim,
                               GError **error);
/* Stops; the clients streaming are written down for the next process (a
 * restart or an update execs in place: Protocol 1 has no connection, and a
 * program that sends its start once would else be cut off for good). */
void skim_hd_share_free(SkimHdShare *sh);

/* Source thread: n frames of band b (iq = A or the band's only input; iq_b =
 * a phased band's B, NULL = missing). Nothing but a pointer read while no
 * client takes the band. */
void skim_hd_share_push(SkimHdShare *sh, guint b, const float *iq, const float *iq_b, guint n);

/* A client's receiver takes band b now: the source keeps it on (SKRS: its
 * slot) whatever its schedule says. */
gboolean skim_hd_share_band_used(SkimHdShare *sh, guint b);

/* Once a second: why the source gives no IQ (NULL = it streams), and each
 * band's reason it gives none (NULL = none known) — for the status only;
 * ddc_no: a guard holds a decoder off ("thermal": the CPU's heat, "cpu":
 * its load) — no new DDC receiver then (NULL = welcome; the running ones
 * stay, a pass-through is always taken). */
void skim_hd_share_tick(SkimHdShare *sh, const char *offline, const char *const *band_why, const char *ddc_no);

/* The manager's Stop: key = "addr:port". TRUE = it was streaming. */
gboolean skim_hd_share_stop(SkimHdShare *sh, const char *key);

/* status.json's "share" object (with_addr: the clients' addresses). */
void skim_hd_share_json(SkimHdShare *sh, GString *out, gboolean with_addr);

/* What it did since the last call — a minute of its history
 * (share_hist.h) — and the sums start again. */
typedef struct {
  guint  clients, rx;      /* programs streaming and their receivers, the most at once */
  double mbps;             /* sent, every client (UDP with its headers)              */
  double zeros;            /* % of the receiver-samples sent with no IQ (NAN: none sent) */
  double late;             /* % of the packets due that its thread skipped (NAN: none due) */
  double cpu, ddc;         /* % of one core: its thread, the DDC's part (NAN: not measured) */
} SkimHdShareMinute;
void skim_hd_share_minute(SkimHdShare *sh, SkimHdShareMinute *m);

/* Not serving from now on (the source is itself a share — no chain of them
 * —, or a worker): every client stopped, no discovery answered. */
void skim_hd_share_disable(SkimHdShare *sh, const char *why);

/* The port bound (the gates bind port 0). */
guint16 skim_hd_share_port(SkimHdShare *sh);

/* The private networks the share answers (127/8, 10/8, 172.16/12,
 * 192.168/16, 169.254/16). */
gboolean skim_hd_share_lan(guint32 addr_be);

G_END_DECLS
