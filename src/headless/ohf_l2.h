/* ohf_l2.h — open-hf-2800's layer 2 (L2 Wire v2, 0x32) read by a monitor.
 *
 * A C port of the receive side of open-hf-2800's frames.py / callsign.py /
 * cbor_codec.py / file_transfer.py (Jason Milldrum NT7S, MIT; upstream
 * commit 5ae4fb7, v0.5.2-beta.3's additions, v0.5.3's file abort) as WIFILT's data/ohf-l2.js and
 * ohf-files.js have it: the 8-byte base-38 addresses, DGRAM / DATA /
 * DATA_BURST (every subframe whose own CRC-32 passed) and the control frames
 * (v0.5's QSY_REQ / QSY_ACK too), the payload's zlib (16 KiB at most a
 * subframe, as upstream), the file stream's header ([u32 meta_len][CBOR
 * {name,size,sha256}][bytes]); of v0.5's Rust-only streams the #TALKGROUP
 * relay's envelope (who wrote it) and a bulletin's header (its title, size).
 *
 * The monitor (OhfMon) hears every station, not only one link's peer: it
 * keeps a stream a (src, dst, session, stream id) and puts the chunks back
 * in order by their stream offsets — a file of someone else's link is saved
 * when every byte up to its FIN came (its SHA-256 says whether it is whole),
 * the chat of a link as its pieces arrive in order.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define OHF_L2_MAGIC        0x32
#define OHF_L2_HDR_BYTES    24
#define OHF_L2_DGRAM_BYTES  22
#define OHF_L2_MAX_SUBS     16

enum {
  OHF_FT_CONNECT = 1, OHF_FT_CONN_ACK = 2, OHF_FT_DATA = 3, OHF_FT_SACK = 4, OHF_FT_STREAM_RESUME = 5,
  OHF_FT_DGRAM = 6, OHF_FT_ID_FRAME = 7, OHF_FT_DISCONNECT = 8, OHF_FT_CONN_BUSY = 9, OHF_FT_DATA_BURST = 10,
  OHF_FT_QSY_REQ = 11, OHF_FT_QSY_ACK = 12,       /* v0.5, Rust ohf-modemd: a coordinated CAT QSY */
};
enum {
  OHF_ST_RAW_CQ = 0, OHF_ST_CHAT = 1, OHF_ST_FILE = 2, OHF_ST_BBS = 3, OHF_ST_IMAGE = 4, OHF_ST_WINLINK = 5,
  OHF_ST_VOICE = 6, OHF_ST_TELEMETRY = 7, OHF_ST_IP_GATEWAY = 8, OHF_ST_DTN = 9, OHF_ST_QSO = 10,
  OHF_ST_APRS = 11, OHF_ST_KISS = 12,
  OHF_ST_BULLETIN = 13, OHF_ST_RELAY = 14,        /* v0.5, Rust ohf-modemd: multicast bulletins, 1-hop relay */
  OHF_ST_EXTENDED = 255,
};
/* upstream's MAX_DECOMPRESSED_PAYLOAD_BYTES: a subframe's payload unpacked, at
 * most (the largest legal G7 subframe is 1080 B; this stops decompression bombs) */
#define OHF_L2_MAX_DECOMP  16384
#define OHF_FLAG_COMP_MASK 0x03
#define OHF_FLAG_FIN       0x04
#define OHF_FLAG_EOT_ID    0x08
#define OHF_FLAG_URGENT    0x10
#define OHF_FLAG_EPOCH     0x80
/* on CONNECT / CONN_ACK the same bits are capabilities (0x01 = the wide gear
 * G1H, 0x20 = narrow v2, 0x40 = fast turnaround, v0.7.0), and bits 5–6 of a
 * DATA frame a hint about the SACK's gear: nothing a monitor acts on */
enum { OHF_COMP_NONE = 0, OHF_COMP_ZSTD = 1, OHF_COMP_ZLIB = 2 };

const char *ohf_l2_frame_name(int ftype);     /* "DGRAM", … ; NULL = unknown        */
const char *ohf_l2_stream_name(int stream);   /* "CHAT", … ; "S<n>" for the others  */

typedef struct {
  char callsign[12];
  int  ssid;
  gboolean broadcast;
} OhfAddr;
/* "CALL", "CALL-N", "CQ" (an anycast), "#NAME" (another broadcast) */
void ohf_l2_addr_format(const OhfAddr *a, char *out, gsize size);
void ohf_l2_addr_unpack(const guint8 *b, OhfAddr *a);

typedef struct {
  int      stream_id, flags;
  guint32  offset;
  const guint8 *payload;                  /* into the frame                       */
  gsize    len;
} OhfSub;

typedef struct {
  int      ftype, flags, stream_id;
  guint    seq, session;
  OhfAddr  src, dst;
  guint32  offset;                        /* DATA                                 */
  const guint8 *payload;                  /* DGRAM, DATA: into the frame          */
  gsize    len;
  OhfSub   sub[OHF_L2_MAX_SUBS];          /* DATA_BURST: the subframes that passed */
  guint    nsub, sub_count;               /* passed / carried                     */
  gsize    raw_len;                       /* the frame's bytes                    */
} OhfFrame;

/* FALSE: not an L2 v2 frame (or a corrupt one). The frame points into raw. */
gboolean ohf_l2_unpack(const guint8 *raw, gsize n, OhfFrame *f);

/* The payload as the sender meant it (comp NONE or ZLIB, at most max bytes);
 * NULL: zstd, corrupt or too big. */
GBytes *ohf_l2_decompress(const guint8 *p, gsize n, int comp, gsize max);

/* A file stream's head: TRUE once buf holds it all. */
gboolean ohf_l2_file_header(const guint8 *buf, gsize n, char *name, gsize name_size, guint64 *size,
                            char *sha256, gsize sha_size, gsize *head_bytes);

/* A CBOR map's text or integer value by its text key (FALSE: none / not a map). */
gboolean ohf_cbor_map_get(const guint8 *buf, gsize n, const char *key, char *text, gsize text_size,
                          gint64 *num);
/* A CBOR map's byte string by its text key, pointing into buf. */
gboolean ohf_cbor_map_bytes(const guint8 *buf, gsize n, const char *key, const guint8 **p, gsize *len);

/* What a station sent on a DGRAM, as text for the page: its bytes, but a
 * relay's envelope (stream RELAY) "from ORIG: <its text>" and a bulletin's
 * header "BULLETIN <title> — <size> B in <n> blocks, by ORIG"; NULL = nothing
 * to show (a bulletin's block or fill request, a broken envelope). */
GBytes *ohf_l2_dgram_text(int stream_id, GBytes *payload);

/* ---- the monitor --------------------------------------------------------------- */

typedef enum {
  OHF_EV_FRAME,                           /* a frame heard (any type)             */
  OHF_EV_TEXT,                            /* text a station sent (a DGRAM, link chat,
                                           * APRS …): its bytes in data           */
  OHF_EV_FILE,                            /* a file of a link, whole or given up on */
} OhfEvKind;

typedef struct {
  OhfEvKind kind;
  const OhfFrame *frame;                  /* OHF_EV_FRAME                         */
  char     src[16], dst[16];
  int      ftype, stream_id;
  guint    session;
  gboolean dup;                           /* FRAME: the same frame heard before   */
  const guint8 *data;                     /* TEXT, FILE: the bytes                */
  gsize    len;                           /* FRAME: the frame's application bytes;
                                           * TEXT/FILE: data's length             */
  /* FILE */
  char     name[128], sha256[72];
  guint64  size;                          /* as its header says                   */
  gboolean sha_ok, complete;              /* the SHA-256 matched; every byte came */
} OhfEvent;

typedef void (*OhfMonCb)(const OhfEvent *ev, gpointer user);

typedef struct _OhfMon OhfMon;
OhfMon *ohf_mon_new(OhfMonCb cb, gpointer user);
void    ohf_mon_free(OhfMon *m);
/* A payload decoded (its burst header's sender), at t seconds of the stream. */
void    ohf_mon_feed(OhfMon *m, const char *sender, const guint8 *payload, gsize n, double t);
/* Streams quiet for more than idle_s: a file given up on (FILE, complete FALSE,
 * what came in order), the rest dropped. */
void    ohf_mon_tick(OhfMon *m, double t, double idle_s);

#define OHF_MON_MAX_FILE   (16u << 20)    /* a file stream's bytes kept, at most  */
#define OHF_MON_MAX_STREAMS 64

G_END_DECLS
