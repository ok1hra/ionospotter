/* FT8/FT4 to the RBN: WSJT-X's UDP messages to the RBN Aggregator's FT# source.
 *
 * The RBN takes FT8 and FT4 only through the Aggregator's FT# tab, which
 * listens for WSJT-X's UDP messages (NetworkMessage.hpp, schema 2) on up to
 * 33 sources, a port each. This sends it what WSJT-X would, one WSJT-X a
 * dial: a dial its own port (the first dial's port + its index — the dials
 * added in frequency order), a Heartbeat every 15 s, and for each cycle's
 * decodes a Status (the dial, the mode) followed by a Decode a message.
 * One source for every dial would do on a quiet band — the Aggregator spots
 * a Decode at the dial of the Status before it — but it takes a Status at
 * once and the Decodes from a queue: under load a dial's decodes went out at
 * the next Status' dial (Aggregator 6.7 under Wine, 2026-12-20, 13 of 128
 * spots of a replayed 20 m FT8+FT4 hour; RBN.md "FT8 and FT4").
 *
 * Only what it spots goes (skim_wsjtx_aggregator_spots: 864 of a replayed
 * hour's 2088 messages), a batch (the Status and its decodes) whole, from a
 * thread of its own, SKIM_WSJTX_GAP_US between datagrams: a cycle's end
 * brings every dial's decodes at once, and the Aggregator's receive buffers
 * are small ("Sources 40 through 43 … receive buffers four times larger").
 * Replayed at 2 ms it lost 26 of 109 CQ callers, at 30 ms none (the same
 * day). GLib only; any thread. */
#ifndef SKIM_HD_WSJTX_UDP_H
#define SKIM_HD_WSJTX_UDP_H

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_WSJTX_MAGIC        0xadbccbdau
#define SKIM_WSJTX_SCHEMA       2u
#define SKIM_WSJTX_HEARTBEAT_S  15            /* WSJT-X's own interval         */
#define SKIM_WSJTX_PORT         2237          /* WSJT-X's default, the FT# tab's source 11 */
#define SKIM_WSJTX_GAP_US       30000         /* between two datagrams (measured) */

/* ---- the messages (big-endian, Qt's QDataStream) -------------------------------- */

/* Heartbeat (type 0): max schema 3, version, revision. */
GBytes *skim_wsjtx_heartbeat(const char *id);
/* Status (type 1): the dial (Hz), its mode ("FT8"/"FT4"), the receiver's own
 * call and grid, the T/R period (s: 15 / 7); not transmitting, decoding. */
GBytes *skim_wsjtx_status(const char *id, guint64 dial_hz, const char *mode, const char *de_call,
                          const char *de_grid, guint32 tr_s);
/* Decode (type 2): new, the cycle's time (ms since 00:00 UTC), SNR (dB in
 * 2500 Hz), DT (s), DF (Hz over the dial), "~" FT8 / "+" FT4, the message as
 * WSJT-X prints it; not low confidence, not off air. */
GBytes *skim_wsjtx_decode(const char *id, guint32 ms_of_day, gint32 snr, double dt, guint32 df,
                          gboolean ft4, const char *msg);

/* The messages the Aggregator makes a spot of ("Aggregator treats messages
 * that start with "CQ" or are in the format "call call report" as CQ
 * messages" — what it took: "CQ …" and "<call> <call> R-07"; a report
 * without the R, a grid, RR73 it drops). */
gboolean skim_wsjtx_aggregator_spots(const char *msg);

/* ---- the sender ------------------------------------------------------------------ */

typedef struct {
  gint64      t_ms;                     /* the cycle's start, unix ms             */
  int         snr;
  double      dt;
  int         df;                       /* Hz over the dial (≥ 0)                 */
  const char *msg;
} SkimHdWsjtxDecode;

typedef struct _SkimHdWsjtx SkimHdWsjtx;

/* de_call / de_grid: the Status' own call and grid ([feed] call, [station]
 * locator; NULL = ""). Sends nothing until it has a target. */
SkimHdWsjtx *skim_hd_wsjtx_new(const char *de_call, const char *de_grid);
/* Stops the thread; what still waits is dropped. NULL-safe. */
void         skim_hd_wsjtx_free(SkimHdWsjtx *w);
/* Where to: an address or a host name (NULL/"" = nowhere — batches are
 * dropped), the first dial's UDP port. An IPv4 address IPv6 wrote
 * ("::ffff:a.b.c.d", as a dual-stack listener reports a client) goes to
 * a.b.c.d. Cheap when unchanged — call it as often as the target may move. */
void         skim_hd_wsjtx_set_target(SkimHdWsjtx *w, const char *host, guint16 port);
/* A dial, its port the first one's + its index (the order they come — the
 * caller adds them by frequency, so the Aggregator's sources 11, 12 … take
 * them on their default ports 2237, 2238 …); the same dial again = its own.
 * Returns the index. */
guint        skim_hd_wsjtx_add_dial(SkimHdWsjtx *w, const char *band, gboolean ft4, double dial_hz);
/* [{"band":"20m","mode":"FT8","dial":14074000,"port":2237}, …] (port 0:
 * none yet / past 65535). Newly allocated. */
char        *skim_hd_wsjtx_dials_json(SkimHdWsjtx *w);
/* One dial's decodes of one cycle (band: "20m", for the id "IonoSpotter 20m
 * FT8"; a dial not added comes after the others): a Status, then a Decode
 * each the Aggregator spots, in order, to its port; nothing when none is.
 * Copies what it needs; any thread. */
void         skim_hd_wsjtx_batch(SkimHdWsjtx *w, const char *band, gboolean ft4, double dial_hz,
                                 const SkimHdWsjtxDecode *d, guint n);
/* Decodes sent; decodes or datagrams not delivered (nowhere to send, the
 * queue full, a send that failed) — since the start, any thread. */
guint64      skim_hd_wsjtx_sent(SkimHdWsjtx *w);
guint64      skim_hd_wsjtx_failed(SkimHdWsjtx *w);
/* The gate's: a heartbeat interval of its own (ms; 0 = SKIM_WSJTX_HEARTBEAT_S)
 * and no pause between datagrams. */
void         skim_hd_wsjtx_set_test(SkimHdWsjtx *w, guint heartbeat_ms);

G_END_DECLS

#endif /* SKIM_HD_WSJTX_UDP_H */
