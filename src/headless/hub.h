/* hub.h — a hub passes bands of its radio to workers on other PCs.
 *
 * A Red Pitaya streams to ONE client, so when several PCs share its
 * decoding, one of them — the hub — receives every band and passes the IQ
 * of the bands it does not decode itself ("@worker" in its [bands]) to the
 * worker named. The worker decodes them and sends its spots back; the hub
 * sends them on its own feed (and the RBN port) as its own, so the station
 * has one point to connect to. docs/HUB.md has the whole story.
 *
 * Offered bands ("@auto", 2026-12-07, Dan): a band no worker is named for
 * but any helper on the LAN may decode. A HELLO with auto=1 (an instance
 * that found the Red Pitaya busy and joined by itself — headless_main.c)
 * gets, beside any band named for it, up to want= of the offered bands no
 * other link holds (0 = every one), those it names in prefer= first — at
 * their own rates to a worker that says rates=1, else at its first band's.
 * A link holds them until it drops; then they are free for the
 * next helper. Who holds what: skim_hd_hub_band_holder; what is free (the
 * discovery answer's "offer"): skim_hd_hub_offer_free.
 *
 * Protocol (TCP, SKIM_HD_HUB_PORT): the worker says
 *   "SKIMHUB 1 HELLO name=<name> version=<v>[ files=1][ ab=1][ ctl=1][ rates=1][ ver=1]
 *        [ auto=1 want=<n> prefer=<b,b>]\n"
 * (ver=1: the hub's CONFIG / NONE end with " version=<its>" — [update]
 * follow_hub)
 * and the hub answers
 *   "SKIMHUB 1 CONFIG <bytes>\n" + an ini fragment (the bands assigned to
 *       that name, the rate, [decode], the feed policy —
 *       skim_hd_config_worker_fragment), then IQ frames, or
 *   "SKIMHUB 1 NONE\n" (nothing assigned: the link stays, idle — the hub
 *       lists the worker as available), or
 *   "SKIMHUB 1 REFUSED <why>\n" and closes.
 * An IQ frame: a 32-byte header (little endian: u32 magic "SKIQ", u8 band —
 * the index in the fragment's [bands], u8 flags — bit 0 SKIM_HD_HUB_F_TX:
 * the hub's station was transmitting as the block came in (its PTT, POST
 * /api/ptt; the worker holds its CW and RTTY decoding as the hub does —
 * S53ZO's PR #1, 2026-12-15; an older worker ignores it), bit 1
 * SKIM_HD_HUB_F_AB: both antennas of a phased band —, u16 0, u32 frames, u32
 * rate, u64 seq — the band's frame count before this block, dropped ones
 * included, f64 centre Hz), then frames × (I, Q) as 24-bit little-endian
 * integers: the Red Pitaya's own samples, lossless (a float block that came
 * off the wire is n / 2^23 exactly). With SKIM_HD_HUB_F_AB a frame is
 * (I_A, Q_A, I_B, Q_B), 12 bytes: a phased band (ip=ab, in=12) is phased on
 * the worker, channel by channel, as it would be here (Dan, 2026-12-17: the
 * hub sent the worker antenna A alone, the band's phasing was lost — and no
 * one combined signal can be sent instead: the combiner weighs every
 * channel on its own, inside the pipeline, by the station it holds). Only
 * to a worker whose HELLO says ab=1 (an older one would read 6 bytes a
 * frame): its fragment has the band phased (" ip=ab"), the blocks A and B
 * as the hub's source paired them; a block whose B is missing goes as A
 * alone (no flag) and the worker's combiner decodes A, as the hub's would.
 * An older worker gets the band unphased and A alone, as before (logged).
 * A file frame (the cluster, 2026-12-16 — only to a worker whose HELLO said
 * files=1: an older one would take it for a broken link): the same 32-byte
 * header with the magic "SKFL" and the u32 at 8 the payload's bytes (≤
 * SKIM_HD_HUB_FILE_MAX), the rest 0; the payload is the file's name, a NUL,
 * its bytes — the hub's MASTER.SCP, good calls, patt3ch.lst and its own
 * dictionary's days, so the worker decodes with the same files
 * (headless_main.c cluster_files).
 * A control frame (2026-12-17 — only to a worker whose HELLO said ctl=1):
 * the magic "SKCT", the u32 at 8 the payload's bytes (≤ SKIM_HD_HUB_CTL_MAX),
 * the rest 0; the payload one line of text, no newline — what the hub's page
 * asks of a band the worker decodes: "PHW <band> <Hz|-> <what>" (its
 * phasing watched in the hub's waterfall, the panel tuned there — what bit 0
 * the panel's state, answered with PHJ lines, bit 1 the coefficients, PHC
 * lines, while it comes), "PHP <band> <form>" (the phasing panel's POST
 * /api/phase, urlencoded, applied there).
 * The worker sends lines: "SPOTX {…}" (a spot whole: its kind — cq, nocq —,
 * its message, the extractor's context; an older worker's "SPOT <call>
 * <mode> <Hz> <snr dB> <speed>" is read too),
 * "STAT <band> <cw|rtty> <decoders> <active> <stations> <spots>" and
 * "STATUS <its /status.json>"; any other line goes to the line callback.
 *
 * A worker that cannot keep up loses blocks, never the radio: each link has
 * a queue of WORKER_QUEUE_S seconds; what does not fit is dropped and
 * counted (the seq tells the worker). Only addresses in allow may connect.
 *
 * Threading: a thread per worker plus the accept thread; push() from the
 * source's thread, json() and the rest from the main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_HD_HUB_PROTO    "SKIMHUB 1"
#define SKIM_HD_HUB_MAGIC    0x51494B53u      /* "SKIQ" little endian        */
#define SKIM_HD_HUB_HDR      32
#define SKIM_HD_HUB_FULLSCALE 8388608.0f      /* 2^23: int24 ↔ float          */
#define SKIM_HD_HUB_F_TX     0x01u            /* flags: the station transmits */
#define SKIM_HD_HUB_F_AB     0x02u            /* flags: A and B, 12 bytes a frame */
#define SKIM_HD_HUB_FRAG_MAX (16u << 20)      /* a CONFIG's bytes at most (the good calls) */
#define SKIM_HD_HUB_FILE_MAGIC 0x4C464B53u    /* "SKFL" little endian: a file */
#define SKIM_HD_HUB_FILE_MAX (32u << 20)      /* a file frame's bytes at most */
#define SKIM_HD_HUB_CTL_MAGIC 0x54434B53u     /* "SKCT" little endian: a control line */
#define SKIM_HD_HUB_CTL_MAX  4096u            /* its bytes at most              */

typedef struct _SkimHdHub SkimHdHub;

/* The fragment for worker (newly allocated), NULL = nothing assigned: the
 * hub bands in mask (bit = band index; those named for it and the offered
 * ones it got), in hub order. ab: the worker takes both antennas of a
 * phased band (HELLO ab=1) — else its fragment has every band unphased. */
typedef char *(*SkimHdHubAssign)(const char *worker, guint32 mask, gboolean ab, gpointer user);
/* A worker's spot (its link's thread). */
typedef void (*SkimHdHubSpot)(const char *worker, const char *call, const char *mode,
                              double freq_hz, double snr_db, double speed, gpointer user);

/* A hub band: its name (a helper's prefer= names it), who decodes it — a
 * worker's name, SKIM_HD_HUB_AUTO (offered to any helper) or "" (here) —,
 * its IQ rate (a worker's bands share one) and whether it is phased (two
 * antennas: twice the bytes to a worker that takes both). */
#define SKIM_HD_HUB_AUTO "auto"
typedef struct {
  const char *name;
  const char *worker;
  guint       rate;
  gboolean    phased;
} SkimHdHubBand;

/* Listen on port (0 = an ephemeral one, for the gate); nb bands. */
SkimHdHub *skim_hd_hub_new(guint16 port, const char *const *allow, const SkimHdHubBand *bands,
                           guint nb, SkimHdHubAssign assign, SkimHdHubSpot spot, gpointer user,
                           GError **error);
void       skim_hd_hub_free(SkimHdHub *h);
guint16    skim_hd_hub_port(const SkimHdHub *h);

/* One IQ block of hub band `band` (the source's thread): to the worker that
 * decodes it, if one is connected. iq_b: a phased band's antenna B (NULL =
 * none, or missing now) — with iq to a worker that takes both
 * (SKIM_HD_HUB_F_AB), else iq alone. tx: the station transmits as it came
 * in (its PTT, POST /api/ptt) — the frame's SKIM_HD_HUB_F_TX. */
void skim_hd_hub_push(SkimHdHub *h, guint band, const float *iq, const float *iq_b, guint nframes,
                      double rate, double centre_hz, gboolean tx);

/* {"port":N,"workers":[{"name","addr","auto","assigned","bands":[…],"ab",
 *   "mbps","dropped","spots","status":<its status.json>|null}, …],
 *   "offer":[{"band":i,"worker":"name"|""}, …]} — call it once a second. */
char *skim_hd_hub_json(SkimHdHub *h);

/* The active decoders a worker last reported for hub band `band`, mode 0 =
 * CW, 1 = RTTY; -1 when none did. */
int skim_hd_hub_band_active(SkimHdHub *h, guint band, guint mode);

/* Every other line a worker sends (its link's thread): "SPOTX {…}" and
 * whatever a later worker adds — the owner reads what it knows. Set once,
 * before a worker connects. */
typedef void (*SkimHdHubLine)(const char *worker, const char *line, gpointer user);
void skim_hd_hub_set_line_cb(SkimHdHub *h, SkimHdHubLine cb, gpointer user);

/* A worker that takes files (HELLO files=1) has connected: its link's
 * thread, right after the CONFIG — send it what it needs. Set before a link. */
typedef void (*SkimHdHubJoined)(const char *worker, gpointer user);
void skim_hd_hub_set_joined_cb(SkimHdHub *h, SkimHdHubJoined cb, gpointer user);
/* A file to a worker (NULL: to every one that takes files), before its next
 * IQ frame and never dropped (any thread). FALSE: no such worker, or too
 * large. */
gboolean skim_hd_hub_send_file(SkimHdHub *h, const char *worker, const char *name, const void *data,
                               gsize len);

/* A control line to the worker that decodes hub band `band` (hub.h's "SKCT"),
 * before its next IQ frame, never dropped (any thread). FALSE: nobody holds
 * the band, its worker takes no control frames (an older one), or too long. */
gboolean skim_hd_hub_send_ctl(SkimHdHub *h, guint band, const char *line);

/* Workers connected with nothing assigned (newly allocated names). */
char **skim_hd_hub_idle_workers(SkimHdHub *h);

/* The worker that decodes hub band `band` now (named or a helper holding an
 * offered one) into out; FALSE (out "") when none is connected. Any thread. */
gboolean skim_hd_hub_band_holder(SkimHdHub *h, guint band, char *out, gsize size);

/* The offered bands no link holds (bit = band index). */
guint32 skim_hd_hub_offer_free(SkimHdHub *h);

G_END_DECLS
