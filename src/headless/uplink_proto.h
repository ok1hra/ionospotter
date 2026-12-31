/* uplink_proto.h — the IonoSpotter ↔ IonoSpotter Server uplink, both sides
 * (docs/SERVER.md "The uplink protocol"): the installation's key, the text
 * the hello signs, the messages built and read.
 *
 * Every reader is bounded and returns FALSE on anything it cannot follow —
 * the server reads what a stranger sent.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_UP_PROTO      1
#define SKIM_UP_SUBPROTO   "ionospotter-up.1"
#define SKIM_UP_MAX_TEXT   4096          /* a text message, either way        */

/* ---- the installation's key (Ed25519, OpenSSL) ---------------------------------- */

typedef struct _SkimUpKey SkimUpKey;

/* Read the key at path (PEM, PKCS#8); none there = make one and write it
 * 0600. NULL with error when the file is there but not a key, or cannot be
 * written. */
SkimUpKey *skim_up_key_load(const char *path, GError **error);
void       skim_up_key_free(SkimUpKey *k);
/* The public key, raw (32 B) and base64. */
const guint8 *skim_up_key_pk(const SkimUpKey *k);
char         *skim_up_key_pk_b64(const SkimUpKey *k);
/* 16 hex digits of SHA-256(public key): what a manager compares. */
char         *skim_up_key_fingerprint(const guint8 pk[32]);
gboolean      skim_up_key_sign(const SkimUpKey *k, const void *msg, gsize len, guint8 sig[64]);
gboolean      skim_up_verify(const guint8 pk[32], const guint8 sig[64], const void *msg, gsize len);

/* The bytes the hello signs (owned, NUL-terminated). */
char *skim_up_signed_text(const char *nonce, const char *call, const char *version,
                          const char *build, const char *sess, const char *server);

/* base64 → exactly n bytes */
gboolean skim_up_b64_exact(const char *text, guint8 *out, gsize n);

/* ---- messages ------------------------------------------------------------------- */

/* The message's type ("hello", "spot", …) into t; FALSE when it is no JSON
 * object or has no string "t". */
gboolean skim_up_type(const char *msg, gsize len, char *t, gsize tsz);

typedef struct {
  char nonce[48];
  char server[64];
  int  proto;
} SkimUpChallenge;

typedef struct {
  int      proto;
  char     call[16];
  char     version[24];
  char     build[40];
  char     loc[8];                       /* 4 characters at most travel       */
  char     sess[24];
  char     pk[48];
  char     sig[96];
  gboolean wf;                           /* shares its waterfall              */
  char     name[48];
  /* how many of the station's visitors may watch at once and from one
   * address — its [access] users / per_ip, which its connection's measured
   * upload fills in (Dan, 2026-12-09: no cap fixed in the code; everyone on
   * the way uses the station's number); 0 = no limit. caps FALSE = a station
   * of before that sends none (it caps its relay itself). */
  gboolean caps;
  guint    users, per_ip;
  /* its relay passes the page's Statistics too and packs an answer when asked
   * to (2026-12-27); FALSE = a station of before: Status and Waterfall alone */
  gboolean stats;
  /* a band of it decodes the long-wave time signals and its relay passes
   * their page (2026-12-31); FALSE = none, or a station of before */
  gboolean time;
} SkimUpHello;

typedef struct {
  guint64 s;
  gint64  ts;
  char    call[16];
  char    mode[8];
  double  hz, snr, wpm;
  gboolean nocq;
  char    msg[64];
  double  ph;                            /* NAN = not phased                  */
  char    how[8];
  char    alone[4];                      /* merged decoding: the antennas that
                                          * alone decoded it, "a", "b", "ab";
                                          * "" = none (SkimHdSpot.alone)      */
} SkimUpSpot;

char    *skim_up_challenge_json(const SkimUpChallenge *c);
gboolean skim_up_challenge_parse(const char *msg, gsize len, SkimUpChallenge *c);
char    *skim_up_hello_json(const SkimUpHello *h);
gboolean skim_up_hello_parse(const char *msg, gsize len, SkimUpHello *h);
char    *skim_up_spot_json(const SkimUpSpot *s);
gboolean skim_up_spot_parse(const char *msg, gsize len, SkimUpSpot *s);

/* {"t":"welcome","ack":N} / {"t":"ack","s":N} / {"t":"refused",…} — the
 * number or the reason. */
gboolean skim_up_u64_field(const char *msg, gsize len, const char *key, guint64 *v);
gboolean skim_up_str_field(const char *msg, gsize len, const char *key, char *out, gsize outsz);

/* A state message's band × mode list ("20m:CW") — each item into cb. */
gboolean skim_up_state_parse(const char *msg, gsize len, gint64 *ts,
                             void (*cb)(const char *item, gpointer user), gpointer user);

/* A band as the station is set to receive it (2026-12-27: the page's table of
 * what a QTH decodes), a message each: {"t":"band","i":K,"of":N,"b":"20m",
 * "lo":Hz,"hi":Hz,"in":1|2|3,"m":"CW=cw-v4.1 FT8=14074000,14090000 …"} — in:
 * IN1, IN2 or both phased; m: a mode and its engine, or its dials in Hz. A
 * server of before passes over it.
 * "x" (2026-12-28): the evidence extractor that decides CW's and RTTY's spots,
 * by its version's name: "CW=v2.1 RTTY=balanced"; "" = none (an engine whose
 * text it does not read). A station of before says no "x": ext_said FALSE. */
#define SKIM_UP_BANDS_MAX 32
typedef struct {
  guint   i, of;
  char    band[16];                      /* "20m", its second segment "20m-2" */
  guint64 lo, hi;
  guint   in;
  char    modes[400];
  gboolean ext_said;
  char    ext[64];
} SkimUpBand;
char    *skim_up_band_json(const SkimUpBand *b);
/* FALSE = not one, or a value out of its range (modes, ext: letters, digits
 * and "=.,- " alone). */
gboolean skim_up_band_parse(const char *msg, gsize len, SkimUpBand *b);

/* ---- the waterfall relay: binary messages ------------------------------------- *
 * u32 channel (LE), u8 kind, then the kind's bytes (docs/SERVER.md "The
 * waterfall through the server"). A channel is the server's: one viewer's
 * request or socket. */
enum {
  SKIM_UP_R_HTTP = 1,        /* S→C {"m":"GET","p":"/path?q","ip":…,"seat":…,"gz":true}
                              * gz: the viewer takes gzip (left out: it does not)    */
  SKIM_UP_R_WS_OPEN = 2,     /* S→C {"p":"/ws/waterfall?…","ip":…}                  */
  SKIM_UP_R_WS_TEXT = 3,     /* S→C the viewer's text                               */
  SKIM_UP_R_CLOSE = 5,       /* either way: the channel ends                        */
  SKIM_UP_R_HEAD = 10,       /* C→S {"s":200,"t":"text/html"}, a packed body with
                              * "e":"gzip","u":its length unpacked                   */
  SKIM_UP_R_BODY = 11,       /* C→S a piece of the body (≤ SKIM_UP_R_PIECE)          */
  SKIM_UP_R_END = 12,        /* C→S the body is whole                               */
  SKIM_UP_R_WS_UP = 13,      /* C→S the station's socket is open                    */
  SKIM_UP_R_WS_TXT = 14,     /* C→S the station's text                              */
  SKIM_UP_R_WS_BIN = 15,     /* C→S the station's bytes                             */
};
#define SKIM_UP_R_PIECE   (60 * 1024)
#define SKIM_UP_R_MAX     (256 * 1024)    /* a relay message, either way      */
#define SKIM_UP_R_BODY_MAX (8 << 20)      /* a whole answer                   */

GBytes  *skim_up_frame(guint32 chan, guint8 kind, const void *data, gsize len);
/* the header read: FALSE when too short; *data points into msg */
gboolean skim_up_frame_parse(GBytes *msg, guint32 *chan, guint8 *kind, const guint8 **data, gsize *len);

/* A relay request's fields ({"m","p","ip","seat","gz"}), bounded. */
typedef struct { char m[8], p[256], ip[64], seat[48]; gboolean gz; } SkimUpRelayReq;
gboolean skim_up_relay_req_parse(const char *json, gsize len, SkimUpRelayReq *r);

G_END_DECLS
