/* uplink_proto.c — see uplink_proto.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "uplink_proto.h"

#include "json.h"

#include <math.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <string.h>

#define ERR g_quark_from_static_string("skim-uplink")

/* ---- the key -------------------------------------------------------------------- */

struct _SkimUpKey {
  EVP_PKEY *k;
  guint8    pk[32];
};

static gboolean key_raw(SkimUpKey *u) {
  size_t n = 32;
  return EVP_PKEY_get_raw_public_key(u->k, u->pk, &n) == 1 && n == 32;
}

SkimUpKey *skim_up_key_load(const char *path, GError **error) {
  SkimUpKey *u = g_new0(SkimUpKey, 1);
  char *pem = NULL;
  gsize len = 0;
  if (g_file_get_contents(path, &pem, &len, NULL)) {
    BIO *b = BIO_new_mem_buf(pem, (int)len);
    u->k = b ? PEM_read_bio_PrivateKey(b, NULL, NULL, NULL) : NULL;
    BIO_free(b);
    g_free(pem);
    if (!u->k || EVP_PKEY_get_id(u->k) != EVP_PKEY_ED25519 || !key_raw(u)) {
      g_set_error(error, ERR, 1, "%s is not an Ed25519 key", path);
      skim_up_key_free(u);
      return NULL;
    }
    return u;
  }
  u->k = EVP_PKEY_Q_keygen(NULL, NULL, "ED25519");
  BIO *b = BIO_new(BIO_s_mem());
  char *data = NULL;
  long n = 0;
  if (!u->k || !b || !key_raw(u) || PEM_write_bio_PrivateKey(b, u->k, NULL, NULL, 0, NULL, NULL) != 1 ||
      (n = BIO_get_mem_data(b, &data)) <= 0) {
    BIO_free(b);
    g_set_error(error, ERR, 2, "could not make a key");
    skim_up_key_free(u);
    return NULL;
  }
  char *dir = g_path_get_dirname(path);
  g_mkdir_with_parents(dir, 0700);
  g_free(dir);
  const gboolean ok = g_file_set_contents_full(path, data, n, G_FILE_SET_CONTENTS_CONSISTENT, 0600, error);
  BIO_free(b);
  if (!ok) {
    skim_up_key_free(u);
    return NULL;
  }
  return u;
}

void skim_up_key_free(SkimUpKey *k) {
  if (!k) { return; }
  EVP_PKEY_free(k->k);
  g_free(k);
}

const guint8 *skim_up_key_pk(const SkimUpKey *k) { return k->pk; }

char *skim_up_key_pk_b64(const SkimUpKey *k) { return g_base64_encode(k->pk, 32); }

char *skim_up_key_fingerprint(const guint8 pk[32]) {
  char *h = g_compute_checksum_for_data(G_CHECKSUM_SHA256, pk, 32);
  h[16] = '\0';
  return h;
}

gboolean skim_up_key_sign(const SkimUpKey *k, const void *msg, gsize len, guint8 sig[64]) {
  EVP_MD_CTX *c = EVP_MD_CTX_new();
  size_t n = 64;
  const gboolean ok = c && EVP_DigestSignInit(c, NULL, NULL, NULL, k->k) == 1 &&
                      EVP_DigestSign(c, sig, &n, msg, len) == 1 && n == 64;
  EVP_MD_CTX_free(c);
  return ok;
}

gboolean skim_up_verify(const guint8 pk[32], const guint8 sig[64], const void *msg, gsize len) {
  EVP_PKEY *k = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, pk, 32);
  EVP_MD_CTX *c = EVP_MD_CTX_new();
  const gboolean ok = k && c && EVP_DigestVerifyInit(c, NULL, NULL, NULL, k) == 1 &&
                      EVP_DigestVerify(c, sig, 64, msg, len) == 1;
  EVP_MD_CTX_free(c);
  EVP_PKEY_free(k);
  return ok;
}

char *skim_up_signed_text(const char *nonce, const char *call, const char *version,
                          const char *build, const char *sess, const char *server) {
  return g_strdup_printf("ionospotter-up/1\n%s\n%s\n%s\n%s\n%s\n%s", nonce ? nonce : "",
                         call ? call : "", version ? version : "", build ? build : "",
                         sess ? sess : "", server ? server : "");
}

gboolean skim_up_b64_exact(const char *text, guint8 *out, gsize n) {
  if (!text || !text[0] || strlen(text) > 4 * ((n + 2) / 3)) { return FALSE; }
  gsize len = 0;
  guchar *b = g_base64_decode(text, &len);
  const gboolean ok = b && len == n;
  if (ok) { memcpy(out, b, n); }
  g_free(b);
  return ok;
}

/* ---- reading: one flat JSON object ----------------------------------------------- */

/* The field's value: 1 = read, 0 = not wanted (skipped), -1 = wrong. */
typedef int (*Field)(const char *key, SkimJsonR *j, gpointer user);

static gboolean walk(const char *msg, gsize len, Field fn, gpointer user) {
  if (!msg || len > SKIM_UP_MAX_TEXT) { return FALSE; }
  SkimJsonR j = { msg, msg + len };
  skim_json_ws(&j);
  if (j.p >= j.end || *j.p != '{') { return FALSE; }
  j.p++;
  skim_json_ws(&j);
  if (j.p < j.end && *j.p == '}') { return TRUE; }
  for (;;) {
    char key[24];
    skim_json_ws(&j);
    if (!skim_json_string(&j, key, sizeof(key))) { return FALSE; }
    skim_json_ws(&j);
    if (j.p >= j.end || *j.p++ != ':') { return FALSE; }
    skim_json_ws(&j);
    if (j.p >= j.end) { return FALSE; }
    const int r = fn ? fn(key, &j, user) : 0;
    if (r < 0) { return FALSE; }
    if (r == 0 && !skim_json_skip(&j, 1)) { return FALSE; }
    skim_json_ws(&j);
    if (j.p >= j.end) { return FALSE; }
    if (*j.p == ',') { j.p++; continue; }
    if (*j.p == '}') { return TRUE; }
    return FALSE;
  }
}

static int rd_str(SkimJsonR *j, char *out, gsize sz) {
  return skim_json_string(j, out, sz) ? 1 : -1;
}

static int rd_num(SkimJsonR *j, double *v) {
  char buf[40];
  gsize n = 0;
  if (j->end - j->p >= 4 && strncmp(j->p, "null", 4) == 0) {
    j->p += 4;
    *v = NAN;
    return 1;
  }
  while (j->p < j->end && n + 1 < sizeof(buf) &&
         (g_ascii_isdigit(*j->p) || *j->p == '-' || *j->p == '+' || *j->p == '.' || *j->p == 'e' ||
          *j->p == 'E')) {
    buf[n++] = *j->p++;
  }
  buf[n] = '\0';
  char *e = NULL;
  const double d = n ? g_ascii_strtod(buf, &e) : NAN;
  if (!n || !e || *e || !isfinite(d)) { return -1; }
  *v = d;
  return 1;
}

static int rd_bool(SkimJsonR *j, gboolean *v) {
  if (j->end - j->p >= 4 && strncmp(j->p, "true", 4) == 0) { j->p += 4; *v = TRUE; return 1; }
  if (j->end - j->p >= 5 && strncmp(j->p, "false", 5) == 0) { j->p += 5; *v = FALSE; return 1; }
  return -1;
}

static int rd_u64(SkimJsonR *j, guint64 *v) {
  double d = 0;
  if (rd_num(j, &d) < 0 || d < 0 || d > 9.0e15 || d != floor(d)) { return -1; }
  *v = (guint64)d;
  return 1;
}

typedef struct { const char *key; char t[24]; char *out; gsize sz; guint64 *u; gboolean got; } One;

static int f_one(const char *key, SkimJsonR *j, gpointer user) {
  One *o = user;
  if (strcmp(key, o->key) == 0) {              /* the field asked for (even "t") */
    o->got = TRUE;
    return o->out ? rd_str(j, o->out, o->sz) : rd_u64(j, o->u);
  }
  if (strcmp(key, "t") == 0 && *j->p == '"') { return rd_str(j, o->t, sizeof(o->t)); }
  return 0;
}

gboolean skim_up_type(const char *msg, gsize len, char *t, gsize tsz) {
  One o = { .key = "\001" };
  if (!walk(msg, len, f_one, &o) || !o.t[0]) { return FALSE; }
  g_strlcpy(t, o.t, tsz);
  return TRUE;
}

gboolean skim_up_u64_field(const char *msg, gsize len, const char *key, guint64 *v) {
  One o = { .key = key, .u = v };
  return walk(msg, len, f_one, &o) && o.got;
}

gboolean skim_up_str_field(const char *msg, gsize len, const char *key, char *out, gsize outsz) {
  One o = { .key = key, .out = out, .sz = outsz };
  if (outsz) { out[0] = '\0'; }
  return walk(msg, len, f_one, &o) && o.got;
}

/* ---- the challenge ---------------------------------------------------------------- */

char *skim_up_challenge_json(const SkimUpChallenge *c) {
  GString *o = g_string_new("{\"t\":\"challenge\",\"proto\":");
  g_string_append_printf(o, "%d,\"nonce\":\"", c->proto);
  skim_json_append(o, c->nonce);
  g_string_append(o, "\",\"server\":\"");
  skim_json_append(o, c->server);
  g_string_append(o, "\"}");
  return g_string_free(o, FALSE);
}

static int f_chal(const char *key, SkimJsonR *j, gpointer user) {
  SkimUpChallenge *c = user;
  double d = 0;
  if (strcmp(key, "nonce") == 0) { return rd_str(j, c->nonce, sizeof(c->nonce)); }
  if (strcmp(key, "server") == 0) { return rd_str(j, c->server, sizeof(c->server)); }
  if (strcmp(key, "proto") == 0) {
    const int r = rd_num(j, &d);
    c->proto = r > 0 && d >= 0 && d < 1000 ? (int)d : 0;
    return r;
  }
  return 0;
}

gboolean skim_up_challenge_parse(const char *msg, gsize len, SkimUpChallenge *c) {
  memset(c, 0, sizeof(*c));
  return walk(msg, len, f_chal, c) && c->nonce[0] && c->proto > 0;
}

/* ---- the hello -------------------------------------------------------------------- */

static void kv(GString *o, const char *k, const char *v, gboolean comma) {
  g_string_append_printf(o, "%s\"%s\":\"", comma ? "," : "", k);
  skim_json_append(o, v);
  g_string_append_c(o, '"');
}

char *skim_up_hello_json(const SkimUpHello *h) {
  GString *o = g_string_new("{\"t\":\"hello\"");
  g_string_append_printf(o, ",\"proto\":%d", h->proto);
  kv(o, "call", h->call, TRUE);
  kv(o, "version", h->version, TRUE);
  kv(o, "build", h->build, TRUE);
  kv(o, "loc", h->loc, TRUE);
  kv(o, "sess", h->sess, TRUE);
  kv(o, "pk", h->pk, TRUE);
  kv(o, "sig", h->sig, TRUE);
  g_string_append_printf(o, ",\"wf\":%s", h->wf ? "true" : "false");
  kv(o, "name", h->name, TRUE);
  g_string_append_printf(o, ",\"users\":%u,\"per_ip\":%u", h->users, h->per_ip);
  if (h->stats) { g_string_append(o, ",\"stats\":true"); }
  if (h->time) { g_string_append(o, ",\"time\":true"); }
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}

static int f_hello(const char *key, SkimJsonR *j, gpointer user) {
  SkimUpHello *h = user;
  double d = 0;
  if (strcmp(key, "proto") == 0) {
    const int r = rd_num(j, &d);
    h->proto = r > 0 && d >= 0 && d < 1000 ? (int)d : 0;
    return r;
  }
  if (strcmp(key, "call") == 0) { return rd_str(j, h->call, sizeof(h->call)); }
  if (strcmp(key, "version") == 0) { return rd_str(j, h->version, sizeof(h->version)); }
  if (strcmp(key, "build") == 0) { return rd_str(j, h->build, sizeof(h->build)); }
  if (strcmp(key, "loc") == 0) { return rd_str(j, h->loc, 5); }
  if (strcmp(key, "sess") == 0) { return rd_str(j, h->sess, sizeof(h->sess)); }
  if (strcmp(key, "pk") == 0) { return rd_str(j, h->pk, sizeof(h->pk)); }
  if (strcmp(key, "sig") == 0) { return rd_str(j, h->sig, sizeof(h->sig)); }
  if (strcmp(key, "wf") == 0) { return rd_bool(j, &h->wf); }
  if (strcmp(key, "stats") == 0) { return rd_bool(j, &h->stats); }
  if (strcmp(key, "time") == 0) { return rd_bool(j, &h->time); }
  if (strcmp(key, "name") == 0) { return rd_str(j, h->name, 41); }
  if (strcmp(key, "users") == 0 || strcmp(key, "per_ip") == 0) {
    double d = 0;
    const int r = rd_num(j, &d);
    const guint v = r > 0 && d >= 0 && d <= 100000 ? (guint)d : 0;
    if (key[0] == 'u') { h->users = v; h->caps = TRUE; } else { h->per_ip = v; }
    return r;
  }
  return 0;
}

gboolean skim_up_hello_parse(const char *msg, gsize len, SkimUpHello *h) {
  memset(h, 0, sizeof(*h));
  return walk(msg, len, f_hello, h) && h->proto > 0;
}

/* ---- a spot ----------------------------------------------------------------------- */

static void num(GString *o, const char *k, double v) {
  if (isfinite(v)) { g_string_append_printf(o, ",\"%s\":%.6g", k, v); }
}

char *skim_up_spot_json(const SkimUpSpot *s) {
  GString *o = g_string_new("{\"t\":\"spot\"");
  g_string_append_printf(o, ",\"s\":%" G_GUINT64_FORMAT ",\"ts\":%" G_GINT64_FORMAT, s->s, s->ts);
  kv(o, "call", s->call, TRUE);
  kv(o, "mode", s->mode, TRUE);
  g_string_append_printf(o, ",\"hz\":%.1f", s->hz);
  num(o, "snr", s->snr);
  num(o, "wpm", s->wpm);
  if (s->nocq) { g_string_append(o, ",\"nocq\":true"); }
  if (s->msg[0]) { kv(o, "msg", s->msg, TRUE); }
  num(o, "ph", s->ph);
  if (s->how[0]) { kv(o, "how", s->how, TRUE); }
  if (s->alone[0]) { kv(o, "alone", s->alone, TRUE); }
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}

static int f_spot(const char *key, SkimJsonR *j, gpointer user) {
  SkimUpSpot *s = user;
  double d = 0;
  int r;
  if (strcmp(key, "s") == 0) { return rd_u64(j, &s->s); }
  if (strcmp(key, "ts") == 0) {
    guint64 u = 0;
    r = rd_u64(j, &u);
    s->ts = (gint64)u;
    return r;
  }
  if (strcmp(key, "call") == 0) { return rd_str(j, s->call, sizeof(s->call)); }
  if (strcmp(key, "mode") == 0) { return rd_str(j, s->mode, sizeof(s->mode)); }
  if (strcmp(key, "hz") == 0) { return rd_num(j, &s->hz); }
  if (strcmp(key, "snr") == 0) { return rd_num(j, &s->snr); }
  if (strcmp(key, "wpm") == 0) { return rd_num(j, &s->wpm); }
  if (strcmp(key, "nocq") == 0) { return rd_bool(j, &s->nocq); }
  if (strcmp(key, "msg") == 0) { return rd_str(j, s->msg, sizeof(s->msg)); }
  if (strcmp(key, "ph") == 0) { r = rd_num(j, &d); s->ph = d; return r; }
  if (strcmp(key, "how") == 0) { return rd_str(j, s->how, sizeof(s->how)); }
  if (strcmp(key, "alone") == 0) {               /* "a", "b" or "ab" — nothing else */
    r = rd_str(j, s->alone, sizeof(s->alone));
    if (strcmp(s->alone, "a") != 0 && strcmp(s->alone, "b") != 0 && strcmp(s->alone, "ab") != 0) { s->alone[0] = '\0'; }
    return r;
  }
  return 0;
}

gboolean skim_up_spot_parse(const char *msg, gsize len, SkimUpSpot *s) {
  memset(s, 0, sizeof(*s));
  s->snr = s->wpm = s->ph = NAN;
  s->hz = NAN;
  return walk(msg, len, f_spot, s) && s->s > 0 && s->call[0] && s->mode[0] && isfinite(s->hz);
}

/* ---- the state -------------------------------------------------------------------- */

typedef struct { gint64 *ts; void (*cb)(const char *, gpointer); gpointer user; } St;

static int f_state(const char *key, SkimJsonR *j, gpointer user) {
  St *st = user;
  if (strcmp(key, "ts") == 0) {
    guint64 u = 0;
    const int r = rd_u64(j, &u);
    *st->ts = (gint64)u;
    return r;
  }
  if (strcmp(key, "on") != 0) { return 0; }
  if (j->p >= j->end || *j->p != '[') { return -1; }
  j->p++;
  skim_json_ws(j);
  if (j->p < j->end && *j->p == ']') { j->p++; return 1; }
  for (guint n = 0; n < 512; n++) {
    char item[24];
    skim_json_ws(j);
    if (!skim_json_string(j, item, sizeof(item))) { return -1; }
    if (st->cb) { st->cb(item, st->user); }
    skim_json_ws(j);
    if (j->p >= j->end) { return -1; }
    if (*j->p == ',') { j->p++; continue; }
    if (*j->p == ']') { j->p++; return 1; }
    return -1;
  }
  return -1;
}

gboolean skim_up_state_parse(const char *msg, gsize len, gint64 *ts,
                             void (*cb)(const char *item, gpointer user), gpointer user) {
  gint64 t = 0;
  St st = { ts ? ts : &t, cb, user };
  return walk(msg, len, f_state, &st);
}

/* ---- a band as it is set ------------------------------------------------------------- */

char *skim_up_band_json(const SkimUpBand *b) {
  GString *o = g_string_new("{\"t\":\"band\"");
  g_string_append_printf(o, ",\"i\":%u,\"of\":%u", b->i, b->of);
  kv(o, "b", b->band, TRUE);
  g_string_append_printf(o, ",\"lo\":%" G_GUINT64_FORMAT ",\"hi\":%" G_GUINT64_FORMAT ",\"in\":%u", b->lo, b->hi, b->in);
  kv(o, "m", b->modes, TRUE);
  if (b->ext_said) { kv(o, "x", b->ext, TRUE); }
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}

gboolean skim_up_band_parse(const char *msg, gsize len, SkimUpBand *b) {
  memset(b, 0, sizeof(*b));
  guint64 i = 0, of = 0, in = 0;
  if (!skim_up_u64_field(msg, len, "i", &i) || !skim_up_u64_field(msg, len, "of", &of) ||
      !skim_up_u64_field(msg, len, "lo", &b->lo) || !skim_up_u64_field(msg, len, "hi", &b->hi) ||
      !skim_up_u64_field(msg, len, "in", &in) || !skim_up_str_field(msg, len, "b", b->band, sizeof(b->band)) ||
      !skim_up_str_field(msg, len, "m", b->modes, sizeof(b->modes))) {
    return FALSE;
  }
  b->ext_said = skim_up_str_field(msg, len, "x", b->ext, sizeof(b->ext));
  if (!b->ext_said) { memset(b->ext, 0, sizeof(b->ext)); }
  if (!of || of > SKIM_UP_BANDS_MAX || i >= of || in < 1 || in > 3 || b->lo >= b->hi || b->hi > 60000000 || !b->band[0]) { return FALSE; }
  for (const char *c = b->band; *c; c++) { if (!g_ascii_isalnum(*c) && *c != '-') { return FALSE; } }
  for (const char *c = b->modes; *c; c++) { if (!g_ascii_isalnum(*c) && !strchr("=.,- ", *c)) { return FALSE; } }
  for (const char *c = b->ext; *c; c++) { if (!g_ascii_isalnum(*c) && !strchr("=.,- ", *c)) { return FALSE; } }
  b->i = (guint)i;
  b->of = (guint)of;
  b->in = (guint)in;
  return TRUE;
}

/* ---- the relay's frames ------------------------------------------------------------ */

GBytes *skim_up_frame(guint32 chan, guint8 kind, const void *data, gsize len) {
  guint8 *b = g_malloc(5 + len);
  b[0] = (guint8)chan;
  b[1] = (guint8)(chan >> 8);
  b[2] = (guint8)(chan >> 16);
  b[3] = (guint8)(chan >> 24);
  b[4] = kind;
  if (len) { memcpy(b + 5, data, len); }
  return g_bytes_new_take(b, 5 + len);
}

gboolean skim_up_frame_parse(GBytes *msg, guint32 *chan, guint8 *kind, const guint8 **data, gsize *len) {
  gsize n = 0;
  const guint8 *b = g_bytes_get_data(msg, &n);
  if (!b || n < 5) { return FALSE; }
  *chan = (guint32)b[0] | (guint32)b[1] << 8 | (guint32)b[2] << 16 | (guint32)b[3] << 24;
  *kind = b[4];
  *data = b + 5;
  *len = n - 5;
  return TRUE;
}

static int f_req(const char *key, SkimJsonR *j, gpointer user) {
  SkimUpRelayReq *r = user;
  if (strcmp(key, "m") == 0) { return rd_str(j, r->m, sizeof(r->m)); }
  if (strcmp(key, "p") == 0) { return rd_str(j, r->p, sizeof(r->p)); }
  if (strcmp(key, "ip") == 0) { return rd_str(j, r->ip, sizeof(r->ip)); }
  if (strcmp(key, "seat") == 0) { return rd_str(j, r->seat, sizeof(r->seat)); }
  if (strcmp(key, "gz") == 0) { return rd_bool(j, &r->gz); }
  return 0;
}

gboolean skim_up_relay_req_parse(const char *json, gsize len, SkimUpRelayReq *r) {
  memset(r, 0, sizeof(*r));
  return walk(json, len, f_req, r) && r->p[0] == '/';
}
