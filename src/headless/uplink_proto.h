/* uplink_proto.h — the IonoSpotter ↔ IonoSpotter Server uplink, both sides
 * (docs/SERVER.md "The uplink protocol"): the installation's key, the text
 * the hello signs, the messages built and read.
 *
 * Every reader is bounded and returns FALSE on anything it cannot follow —
 * the server reads what a stranger sent.
 *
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

G_END_DECLS
