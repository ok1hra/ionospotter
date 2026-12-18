/* ohf_l2.c — open-hf-2800's layer 2 read by a monitor (ohf_l2.h).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#include "ohf_l2.h"

#include <string.h>
#include <zlib.h>
#ifdef HAVE_ZSTD
#include <zstd.h>
#endif

static const char *const FT_NAME[] = { NULL, "CONNECT", "CONN_ACK", "DATA", "SACK", "STREAM_RESUME", "DGRAM",
                                       "ID_FRAME", "DISCONNECT", "CONN_BUSY", "DATA_BURST", "QSY_REQ", "QSY_ACK" };

const char *ohf_l2_frame_name(int ftype) {
  return ftype > 0 && ftype < (int)G_N_ELEMENTS(FT_NAME) ? FT_NAME[ftype] : NULL;
}

const char *ohf_l2_stream_name(int stream) {
  static const char *const N[] = { "RAW_CQ", "CHAT", "FILE", "BBS", "IMAGE", "WINLINK", "VOICE", "TELEMETRY",
                                   "IP_GATEWAY", "DTN", "QSO", "APRS", "KISS", "BULLETIN", "RELAY" };
  static char other[8][8];
  static guint k;
  if (stream >= 0 && stream < (int)G_N_ELEMENTS(N)) { return N[stream]; }
  if (stream == OHF_ST_EXTENDED) { return "EXTENDED"; }
  char *o = other[g_atomic_int_add(&k, 1) & 7];
  g_snprintf(o, 8, "S%d", stream & 255);
  return o;
}

/* ---- addresses (callsign.py) --------------------------------------------------- */

static const char ALPHABET[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";
static const char *const ANYCAST[] = { "CQ", "APRS", "IGATE", "BEACON", "ALL", "QST", NULL };

void ohf_l2_addr_unpack(const guint8 *b, OhfAddr *a) {
  guint64 w = 0;
  for (int i = 0; i < 8; i++) { w = (w << 8) | b[i]; }
  a->broadcast = (w & 1) != 0;
  a->ssid = (int)((w >> 2) & 15);
  guint64 v = w >> 6;
  char chars[12];
  for (int i = 10; i >= 0; i--) {
    chars[i] = ALPHABET[v % 38];
    v /= 38;
  }
  chars[11] = 0;
  g_strstrip(chars);
  g_strlcpy(a->callsign, chars[0] ? chars : "CQ", sizeof a->callsign);
}

void ohf_l2_addr_format(const OhfAddr *a, char *out, gsize size) {
  gboolean any = FALSE;
  for (const char *const *x = ANYCAST; *x; x++) { if (strcmp(*x, a->callsign) == 0) { any = TRUE; } }
  if (a->broadcast && any && !a->ssid) { g_strlcpy(out, a->callsign, size); }
  else if (a->broadcast && !a->ssid) { g_snprintf(out, size, "#%s", a->callsign); }
  else if (a->ssid) { g_snprintf(out, size, "%s-%d", a->callsign, a->ssid); }
  else { g_strlcpy(out, a->callsign, size); }
}

/* ---- frames (frames.py) -------------------------------------------------------- */

static guint u16(const guint8 *b) { return ((guint)b[0] << 8) | b[1]; }
static guint32 u32(const guint8 *b) { return ((guint32)b[0] << 24) | ((guint32)b[1] << 16) | ((guint32)b[2] << 8) | b[3]; }

static guint crc16(const guint8 *p, gsize n) {
  guint crc = 0xFFFF;
  for (gsize i = 0; i < n; i++) {
    crc ^= (guint)p[i] << 8;
    for (int k = 0; k < 8; k++) { crc = crc & 0x8000 ? ((crc << 1) ^ 0x1021) & 0xFFFF : (crc << 1) & 0xFFFF; }
  }
  return crc;
}

gboolean ohf_l2_unpack(const guint8 *raw, gsize n, OhfFrame *f) {
  memset(f, 0, sizeof *f);
  f->raw_len = n;
  if (n < 2 || raw[0] != OHF_L2_MAGIC) { return FALSE; }
  if (raw[1] == OHF_FT_DGRAM) {
    if (n < OHF_L2_DGRAM_BYTES) { return FALSE; }
    f->ftype = OHF_FT_DGRAM;
    f->flags = raw[2];
    f->stream_id = raw[3];
    f->seq = u16(raw + 4);
    ohf_l2_addr_unpack(raw + 6, &f->src);
    ohf_l2_addr_unpack(raw + 14, &f->dst);
    f->payload = raw + OHF_L2_DGRAM_BYTES;
    f->len = n - OHF_L2_DGRAM_BYTES;
    return TRUE;
  }
  if (n < OHF_L2_HDR_BYTES || !ohf_l2_frame_name(raw[1])) { return FALSE; }
  f->ftype = raw[1];
  f->flags = raw[2];
  f->stream_id = raw[3];
  f->seq = u16(raw + 4);
  f->session = u16(raw + 6);
  ohf_l2_addr_unpack(raw + 8, &f->src);
  ohf_l2_addr_unpack(raw + 16, &f->dst);
  const guint8 *rest = raw + OHF_L2_HDR_BYTES;
  const gsize rn = n - OHF_L2_HDR_BYTES;
  if (f->ftype == OHF_FT_DATA) {
    if (rn < 4) { return FALSE; }
    f->offset = u32(rest);
    f->payload = rest + 4;
    f->len = rn - 4;
    return TRUE;
  }
  if (f->ftype == OHF_FT_DATA_BURST) {
    /* unpackPartialBurst: the directory's CRC-16, then each subframe with its
     * own CRC-32 — the ones that passed are kept */
    if (rn < 3) { return FALSE; }
    const guint sc = rest[0];
    if (sc < 1 || sc > OHF_L2_MAX_SUBS) { return FALSE; }
    const gsize dir_end = OHF_L2_HDR_BYTES + 1 + 2 * (gsize)sc;
    if (n < dir_end + 2 || u16(raw + dir_end) != crc16(raw, dir_end)) { return FALSE; }
    f->sub_count = sc;
    gsize pos = dir_end + 2;
    for (guint i = 0; i < sc; i++) {
      const gsize len = u16(raw + OHF_L2_HDR_BYTES + 1 + 2 * i), body = 6 + len, end = pos + body + 4;
      if (end > n) { break; }
      if (u32(raw + pos + body) == (guint32)crc32(0L, raw + pos, (uInt)body)) {
        OhfSub *s = &f->sub[f->nsub++];
        s->stream_id = raw[pos];
        s->flags = raw[pos + 1];
        s->offset = u32(raw + pos + 2);
        s->payload = raw + pos + 6;
        s->len = len;
      }
      pos = end;
    }
    return TRUE;
  }
  f->payload = rest;                              /* SACK body / CBOR meta */
  f->len = rn;
  return TRUE;
}

GBytes *ohf_l2_decompress(const guint8 *p, gsize n, int comp, gsize max) {
  if (comp == OHF_COMP_NONE) { return n <= max ? g_bytes_new(p, n) : NULL; }
  if (comp == OHF_COMP_ZLIB) {
    z_stream z;
    memset(&z, 0, sizeof z);
    if (inflateInit(&z) != Z_OK) { return NULL; }
    GByteArray *out = g_byte_array_new();
    guint8 buf[16384];
    z.next_in = (Bytef *)p;
    z.avail_in = (uInt)n;
    int r;
    do {
      z.next_out = buf;
      z.avail_out = sizeof buf;
      r = inflate(&z, Z_NO_FLUSH);
      if (r != Z_OK && r != Z_STREAM_END) { break; }
      g_byte_array_append(out, buf, sizeof buf - z.avail_out);
      if (out->len > max) { r = Z_MEM_ERROR; break; }
    } while (r != Z_STREAM_END && (z.avail_in || !z.avail_out));
    inflateEnd(&z);
    if (r != Z_STREAM_END) {
      g_byte_array_unref(out);
      return NULL;
    }
    return g_byte_array_free_to_bytes(out);
  }
#ifdef HAVE_ZSTD
  if (comp == OHF_COMP_ZSTD) {
    ZSTD_DStream *d = ZSTD_createDStream();
    if (!d) { return NULL; }
    ZSTD_initDStream(d);
    GByteArray *out = g_byte_array_new();
    guint8 buf[16384];
    ZSTD_inBuffer in = { p, n, 0 };
    size_t r = 1;
    while (in.pos < in.size || r != 0) {
      ZSTD_outBuffer o = { buf, sizeof buf, 0 };
      r = ZSTD_decompressStream(d, &o, &in);
      if (ZSTD_isError(r)) { break; }
      g_byte_array_append(out, buf, o.pos);
      if (out->len > max) { r = (size_t)-1; break; }
      if (in.pos >= in.size && o.pos < o.size && r != 0) { r = (size_t)-1; break; }   /* truncated */
    }
    ZSTD_freeDStream(d);
    if (r != 0) {
      g_byte_array_unref(out);
      return NULL;
    }
    return g_byte_array_free_to_bytes(out);
  }
#endif
  return NULL;
}

/* ---- CBOR (cbor_codec.py), read only ------------------------------------------- */

typedef struct {
  const guint8 *b;
  gsize n, pos;
} Cbor;

static gboolean cb_arg(Cbor *c, int ai, guint64 *v) {
  if (ai < 24) { *v = (guint64)ai; return TRUE; }
  const int k = ai == 24 ? 1 : ai == 25 ? 2 : ai == 26 ? 4 : ai == 27 ? 8 : 0;
  if (!k || c->pos + (gsize)k > c->n) { return FALSE; }
  guint64 x = 0;
  for (int i = 0; i < k; i++) { x = (x << 8) | c->b[c->pos + i]; }
  c->pos += k;
  *v = x;
  return TRUE;
}

/* one item, skipped (depth-limited) */
static gboolean cb_skip(Cbor *c, int depth) {
  if (depth > 16 || c->pos >= c->n) { return FALSE; }
  const int ib = c->b[c->pos++], major = ib >> 5, ai = ib & 31;
  guint64 v = 0;
  if (major == 7) {
    if (ai < 24) { return TRUE; }
    const int k = ai == 25 ? 2 : ai == 26 ? 4 : ai == 27 ? 8 : -1;
    if (k < 0 || c->pos + (gsize)k > c->n) { return FALSE; }
    c->pos += k;
    return TRUE;
  }
  if (!cb_arg(c, ai, &v)) { return FALSE; }
  switch (major) {
  case 0: case 1: return TRUE;
  case 2: case 3:
    if (v > c->n - c->pos) { return FALSE; }
    c->pos += (gsize)v;
    return TRUE;
  case 4:
    for (guint64 i = 0; i < v; i++) { if (!cb_skip(c, depth + 1)) { return FALSE; } }
    return TRUE;
  case 5:
    for (guint64 i = 0; i < 2 * v; i++) { if (!cb_skip(c, depth + 1)) { return FALSE; } }
    return TRUE;
  case 6:
    return cb_skip(c, depth + 1);
  default:
    return FALSE;
  }
}

gboolean ohf_cbor_map_get(const guint8 *buf, gsize n, const char *key, char *text, gsize text_size, gint64 *num) {
  Cbor c = { buf, n, 0 };
  if (!n || (buf[0] >> 5) != 5) { return FALSE; }
  c.pos = 1;
  guint64 cnt = 0;
  if (!cb_arg(&c, buf[0] & 31, &cnt)) { return FALSE; }
  const gsize kl = strlen(key);
  for (guint64 i = 0; i < cnt; i++) {
    if (c.pos >= c.n) { return FALSE; }
    gboolean match = FALSE;
    if ((c.b[c.pos] >> 5) == 3) {                 /* a text key */
      Cbor k = c;
      guint64 len = 0;
      k.pos++;
      if (!cb_arg(&k, c.b[c.pos] & 31, &len) || len > k.n - k.pos) { return FALSE; }
      match = len == kl && memcmp(k.b + k.pos, key, kl) == 0;
      k.pos += (gsize)len;
      c = k;
    } else if (!cb_skip(&c, 0)) {
      return FALSE;
    }
    if (!match) {
      if (!cb_skip(&c, 0)) { return FALSE; }
      continue;
    }
    if (c.pos >= c.n) { return FALSE; }
    const int ib = c.b[c.pos], major = ib >> 5;
    Cbor v = c;
    v.pos++;
    guint64 x = 0;
    if ((major == 0 || major == 1) && cb_arg(&v, ib & 31, &x)) {
      if (num) { *num = major == 0 ? (gint64)x : -1 - (gint64)x; }
      if (text) { g_snprintf(text, text_size, "%" G_GINT64_FORMAT, major == 0 ? (gint64)x : -1 - (gint64)x); }
      return TRUE;
    }
    if ((major == 3 || major == 2) && cb_arg(&v, ib & 31, &x) && x <= v.n - v.pos) {
      if (text) {
        if (major == 3) {
          const gsize k = MIN((gsize)x, text_size - 1);
          memcpy(text, v.b + v.pos, k);
          text[k] = 0;
        } else {                                  /* bytes: as hex */
          GString *h = g_string_new(NULL);
          for (guint64 j = 0; j < x && h->len + 3 < text_size; j++) { g_string_append_printf(h, "%02x", v.b[v.pos + j]); }
          g_strlcpy(text, h->str, text_size);
          g_string_free(h, TRUE);
        }
      }
      if (num) { *num = 0; }
      return TRUE;
    }
    if (major == 7 && ((ib & 31) == 20 || (ib & 31) == 21)) {   /* false, true: 0, 1 */
      if (num) { *num = (ib & 31) == 21; }
      if (text) { g_strlcpy(text, (ib & 31) == 21 ? "true" : "false", text_size); }
      return TRUE;
    }
    return FALSE;
  }
  return FALSE;
}

gboolean ohf_cbor_map_bytes(const guint8 *buf, gsize n, const char *key, const guint8 **p, gsize *len) {
  Cbor c = { buf, n, 0 };
  if (!n || (buf[0] >> 5) != 5) { return FALSE; }
  c.pos = 1;
  guint64 cnt = 0;
  if (!cb_arg(&c, buf[0] & 31, &cnt)) { return FALSE; }
  const gsize kl = strlen(key);
  for (guint64 i = 0; i < cnt; i++) {
    if (c.pos >= c.n) { return FALSE; }
    gboolean match = FALSE;
    if ((c.b[c.pos] >> 5) == 3) {
      Cbor k = c;
      guint64 len = 0;
      k.pos++;
      if (!cb_arg(&k, c.b[c.pos] & 31, &len) || len > k.n - k.pos) { return FALSE; }
      match = len == kl && memcmp(k.b + k.pos, key, kl) == 0;
      k.pos += (gsize)len;
      c = k;
    } else if (!cb_skip(&c, 0)) {
      return FALSE;
    }
    if (match && c.pos < c.n && (c.b[c.pos] >> 5) == 2) {
      Cbor v = c;
      guint64 x = 0;
      v.pos++;
      if (!cb_arg(&v, c.b[c.pos] & 31, &x) || x > v.n - v.pos) { return FALSE; }
      *p = v.b + v.pos;
      *len = (gsize)x;
      return TRUE;
    }
    if (!cb_skip(&c, 0)) { return FALSE; }
  }
  return FALSE;
}

/* mac.rs RelayEnvelope {v 1, orig, seq, hop 1, sid, data}; bulletin.rs's ops
 * {op "hdr"|"blk"|"req", bid, orig, title, size, nblk, …} */
GBytes *ohf_l2_dgram_text(int stream_id, GBytes *payload) {
  gsize n = 0;
  const guint8 *b = g_bytes_get_data(payload, &n);
  if (stream_id == OHF_ST_RELAY) {
    char orig[24] = "";
    gint64 v = 0;
    const guint8 *d = NULL;
    gsize dn = 0;
    GBytes *out = NULL;
    if (ohf_cbor_map_get(b, n, "v", NULL, 0, &v) && v == 1 && ohf_cbor_map_get(b, n, "orig", orig, sizeof orig, NULL) &&
        orig[0] && ohf_cbor_map_bytes(b, n, "data", &d, &dn)) {
      GString *t = g_string_new(NULL);
      g_string_append_printf(t, "from %s: ", orig);
      g_string_append_len(t, (const char *)d, (gssize)dn);
      out = g_string_free_to_bytes(t);
    }
    g_bytes_unref(payload);
    return out;
  }
  if (stream_id == OHF_ST_BULLETIN) {
    char op[8] = "", title[80] = "", orig[24] = "";
    gint64 size = -1, nblk = -1;
    GBytes *out = NULL;
    if (ohf_cbor_map_get(b, n, "op", op, sizeof op, NULL) && !strcmp(op, "hdr")) {
      ohf_cbor_map_get(b, n, "title", title, sizeof title, NULL);
      ohf_cbor_map_get(b, n, "orig", orig, sizeof orig, NULL);
      ohf_cbor_map_get(b, n, "size", NULL, 0, &size);
      ohf_cbor_map_get(b, n, "nblk", NULL, 0, &nblk);
      GString *t = g_string_new("BULLETIN");
      if (title[0]) { g_string_append_printf(t, " %s", title); }
      if (size >= 0) { g_string_append_printf(t, " — %" G_GINT64_FORMAT " B", size); }
      if (nblk > 0) { g_string_append_printf(t, " in %" G_GINT64_FORMAT " blocks", nblk); }
      if (orig[0]) { g_string_append_printf(t, ", by %s", orig); }
      out = g_string_free_to_bytes(t);
    }
    g_bytes_unref(payload);
    return out;
  }
  return payload;
}

gboolean ohf_l2_file_header(const guint8 *buf, gsize n, char *name, gsize name_size, guint64 *size, char *sha256,
                            gsize sha_size, gsize *head_bytes) {
  if (n < 4) { return FALSE; }
  const guint32 ml = u32(buf);
  if (ml == 0 || ml > 16384 || n < 4 + (gsize)ml) { return FALSE; }
  gint64 sz = -1;
  char nm[256] = "", sh[80] = "";
  if (!ohf_cbor_map_get(buf + 4, ml, "name", nm, sizeof nm, NULL) ||
      !ohf_cbor_map_get(buf + 4, ml, "size", NULL, 0, &sz) || sz < 0 ||
      !ohf_cbor_map_get(buf + 4, ml, "sha256", sh, sizeof sh, NULL)) {
    return FALSE;
  }
  /* the base name only, nothing a path could make of it */
  const char *b = nm;
  for (const char *p = nm; *p; p++) { if (*p == '/' || *p == '\\') { b = p + 1; } }
  g_strlcpy(name, *b ? b : "file", name_size);
  *size = (guint64)sz;
  g_strlcpy(sha256, sh, sha_size);
  *head_bytes = 4 + ml;
  return TRUE;
}

/* ---- the monitor ---------------------------------------------------------------- */

typedef struct {
  guint32 off;
  GBytes *b;
} Piece;

typedef struct {
  char     key[64];                       /* src dst session stream               */
  char     src[16], dst[16];
  int      stream_id, epoch;
  guint    session;
  GByteArray *buf;                        /* bytes in order from offset 0         */
  GArray  *ahead;                         /* Piece: beyond buf, waiting           */
  gsize    ahead_bytes;
  gint64   fin_at;                        /* the stream's end (−1 = not yet)      */
  double   last_t;
  gsize    text_sent;                     /* CHAT etc.: bytes already given out   */
  gboolean done;                          /* FILE: given out                      */
} Stream;

struct _OhfMon {
  OhfMonCb    cb;
  gpointer    user;
  GHashTable *streams;                    /* key → Stream *                       */
  GHashTable *seen;                       /* frame digest → t (double in pointer) */
};

static void stream_free(gpointer p) {
  Stream *s = p;
  if (s->buf) { g_byte_array_unref(s->buf); }
  if (s->ahead) {
    for (guint i = 0; i < s->ahead->len; i++) { g_bytes_unref(g_array_index(s->ahead, Piece, i).b); }
    g_array_unref(s->ahead);
  }
  g_free(s);
}

OhfMon *ohf_mon_new(OhfMonCb cb, gpointer user) {
  OhfMon *m = g_new0(OhfMon, 1);
  m->cb = cb;
  m->user = user;
  m->streams = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, stream_free);
  m->seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  return m;
}

void ohf_mon_free(OhfMon *m) {
  if (!m) { return; }
  g_hash_table_unref(m->streams);
  g_hash_table_unref(m->seen);
  g_free(m);
}

static void emit_file(OhfMon *m, Stream *s, gboolean whole) {
  OhfEvent ev = { .kind = OHF_EV_FILE, .ftype = OHF_FT_DATA, .stream_id = s->stream_id, .session = s->session };
  g_strlcpy(ev.src, s->src, sizeof ev.src);
  g_strlcpy(ev.dst, s->dst, sizeof ev.dst);
  gsize head = 0;
  if (!ohf_l2_file_header(s->buf->data, s->buf->len, ev.name, sizeof ev.name, &ev.size, ev.sha256, sizeof ev.sha256,
                          &head)) {
    /* no header came: the bytes as they are, under no name */
    g_strlcpy(ev.name, "file.bin", sizeof ev.name);
    ev.data = s->buf->data;
    ev.len = s->buf->len;
    ev.size = 0;
  } else {
    ev.data = s->buf->data + head;
    ev.len = MIN((guint64)(s->buf->len - head), ev.size);
    ev.complete = ev.len == ev.size && whole;
    char *h = g_compute_checksum_for_data(G_CHECKSUM_SHA256, ev.data, ev.len);
    ev.sha_ok = h && g_ascii_strcasecmp(h, ev.sha256) == 0;
    g_free(h);
  }
  s->done = TRUE;
  m->cb(&ev, m->user);
}

static void emit_text(OhfMon *m, Stream *s) {
  if (s->buf->len <= s->text_sent) { return; }
  OhfEvent ev = { .kind = OHF_EV_TEXT, .ftype = OHF_FT_DATA, .stream_id = s->stream_id, .session = s->session };
  g_strlcpy(ev.src, s->src, sizeof ev.src);
  g_strlcpy(ev.dst, s->dst, sizeof ev.dst);
  ev.data = s->buf->data + s->text_sent;
  ev.len = s->buf->len - s->text_sent;
  s->text_sent = s->buf->len;
  m->cb(&ev, m->user);
}

static gint by_off(gconstpointer a, gconstpointer b) {
  const Piece *x = a, *y = b;
  return x->off < y->off ? -1 : x->off > y->off;
}

/* a stream ended before its FIN (replaced, aborted): a file's bytes so far go
 * out, not whole (the page keeps it .incomplete); the stream is forgotten */
static void stream_close(OhfMon *m, Stream *s) {
  if ((s->stream_id == OHF_ST_FILE || s->stream_id == OHF_ST_IMAGE) && !s->done && s->buf->len) {
    emit_file(m, s, FALSE);
  }
  g_hash_table_remove(m->streams, s->key);
}

/* STREAM_RESUME {rx_offset: 0, abort: true, side, epoch} (v0.5.3): a file
 * transfer aborted without the link — side "tx" from its sender, "rx" from
 * its receiver (the stream then runs dst → src); epoch = the one the NEXT
 * transfer will use, so a stream already on it is that next one (a repeated
 * abort) and stays. */
static void stream_abort(OhfMon *m, const OhfFrame *f) {
  gint64 abort = 0, epoch = -1;
  char side[8] = "tx";
  if (!ohf_cbor_map_get(f->payload, f->len, "abort", NULL, 0, &abort) || !abort) { return; }
  ohf_cbor_map_get(f->payload, f->len, "side", side, sizeof side, NULL);
  ohf_cbor_map_get(f->payload, f->len, "epoch", NULL, 0, &epoch);
  char src[16], dst[16], key[64];
  ohf_l2_addr_format(&f->src, src, sizeof src);
  ohf_l2_addr_format(&f->dst, dst, sizeof dst);
  const gboolean rx = g_ascii_strcasecmp(side, "rx") == 0;
  g_snprintf(key, sizeof key, "%s %s %04x %d", rx ? dst : src, rx ? src : dst, f->session, f->stream_id);
  Stream *s = g_hash_table_lookup(m->streams, key);
  if (s && (epoch < 0 || s->epoch != (int)(epoch & 1))) { stream_close(m, s); }
}

/* a chunk of a link's stream (the sender's bytes after its compression) */
static void stream_chunk(OhfMon *m, const OhfFrame *f, int stream_id, int flags, guint32 off, const guint8 *p,
                         gsize n, double t) {
  char src[16], dst[16];
  ohf_l2_addr_format(&f->src, src, sizeof src);
  ohf_l2_addr_format(&f->dst, dst, sizeof dst);
  GBytes *data = ohf_l2_decompress(p, n, flags & OHF_FLAG_COMP_MASK, OHF_L2_MAX_DECOMP);
  if (!data) { return; }
  char key[64];
  g_snprintf(key, sizeof key, "%s %s %04x %d", src, dst, f->session, stream_id);
  Stream *s = g_hash_table_lookup(m->streams, key);
  const int epoch = (flags & OHF_FLAG_EPOCH) ? 1 : 0;
  /* a new transfer: another epoch at any offset (the sender flips it for each
   * transfer, and after an abort — v0.5.3's file abort; its STREAM_RESUME
   * may have been missed, and the new transfer's offset 0 too), or offset 0
   * again after the last one ended. What the old one left goes out as it is. */
  if (s && (s->epoch != epoch || (off == 0 && s->done && s->buf->len))) {
    stream_close(m, s);
    s = NULL;
  }
  if (!s) {
    if (g_hash_table_size(m->streams) >= OHF_MON_MAX_STREAMS) {
      /* the quietest goes */
      GHashTableIter it;
      gpointer v;
      Stream *old = NULL;
      g_hash_table_iter_init(&it, m->streams);
      while (g_hash_table_iter_next(&it, NULL, &v)) { if (!old || ((Stream *)v)->last_t < old->last_t) { old = v; } }
      if (old) { g_hash_table_remove(m->streams, old->key); }
    }
    s = g_new0(Stream, 1);
    g_strlcpy(s->key, key, sizeof s->key);
    g_strlcpy(s->src, src, sizeof s->src);
    g_strlcpy(s->dst, dst, sizeof s->dst);
    s->stream_id = stream_id;
    s->session = f->session;
    s->epoch = epoch;
    s->buf = g_byte_array_new();
    s->ahead = g_array_new(FALSE, FALSE, sizeof(Piece));
    s->fin_at = -1;
    g_hash_table_insert(m->streams, s->key, s);
  }
  s->last_t = t;
  gsize dn = 0;
  const guint8 *d = g_bytes_get_data(data, &dn);
  if (flags & OHF_FLAG_FIN) { s->fin_at = (gint64)off + (gint64)dn; }
  if (s->done) {
    g_bytes_unref(data);
    return;
  }
  if (off > s->buf->len) {                        /* beyond: kept until the gap fills */
    if (s->ahead_bytes + dn <= OHF_MON_MAX_FILE) {
      Piece pc = { off, data };
      g_array_append_val(s->ahead, pc);
      g_array_sort(s->ahead, by_off);
      s->ahead_bytes += dn;
    } else {
      g_bytes_unref(data);
    }
  } else {
    if (off + dn > s->buf->len && s->buf->len + dn <= OHF_MON_MAX_FILE) {
      g_byte_array_append(s->buf, d + (s->buf->len - off), (guint)(off + dn - s->buf->len));
    }
    g_bytes_unref(data);
    /* what waited ahead and now joins */
    while (s->ahead->len) {
      Piece *pc = &g_array_index(s->ahead, Piece, 0);
      gsize pn = 0;
      const guint8 *pd = g_bytes_get_data(pc->b, &pn);
      if (pc->off > s->buf->len) { break; }
      if (pc->off + pn > s->buf->len && s->buf->len + pn <= OHF_MON_MAX_FILE) {
        g_byte_array_append(s->buf, pd + (s->buf->len - pc->off), (guint)(pc->off + pn - s->buf->len));
      }
      s->ahead_bytes -= pn;
      g_bytes_unref(pc->b);
      g_array_remove_index(s->ahead, 0);
    }
  }
  if (stream_id == OHF_ST_FILE || stream_id == OHF_ST_IMAGE) {
    if (s->fin_at >= 0 && (gint64)s->buf->len >= s->fin_at) { emit_file(m, s, TRUE); }
  } else {
    emit_text(m, s);
    if (s->fin_at >= 0 && (gint64)s->buf->len >= s->fin_at) { s->done = TRUE; }
  }
}

void ohf_mon_feed(OhfMon *m, const char *sender, const guint8 *payload, gsize n, double t) {
  OhfFrame f;
  if (!ohf_l2_unpack(payload, n, &f)) {
    /* not L2: a raw payload */
    OhfEvent ev = { .kind = OHF_EV_FRAME, .ftype = 0, .stream_id = -1, .len = n };
    g_strlcpy(ev.src, sender ? sender : "", sizeof ev.src);
    m->cb(&ev, m->user);
    return;
  }
  /* the same frame heard again (a repeat the sender sent, merged streams):
   * the event says so, the stream takes it once more (it is idempotent) */
  char *dig = g_compute_checksum_for_data(G_CHECKSUM_SHA1, payload, n);
  double *seen = g_hash_table_lookup(m->seen, dig);
  const gboolean dup = seen && t - *seen < 600;
  if (!seen) {
    if (g_hash_table_size(m->seen) > 4096) {
      GHashTableIter it;
      gpointer v;
      g_hash_table_iter_init(&it, m->seen);
      while (g_hash_table_iter_next(&it, NULL, &v)) { if (t - *(double *)v > 600) { g_hash_table_iter_remove(&it); } }
    }
    seen = g_new(double, 1);
    g_hash_table_insert(m->seen, dig, seen);
  } else {
    g_free(dig);
  }
  *seen = t;
  OhfEvent ev = { .kind = OHF_EV_FRAME, .frame = &f, .ftype = f.ftype, .stream_id = f.stream_id,
                  .session = f.session, .dup = dup };
  ohf_l2_addr_format(&f.src, ev.src, sizeof ev.src);
  ohf_l2_addr_format(&f.dst, ev.dst, sizeof ev.dst);
  gsize app = f.len;
  if (f.ftype == OHF_FT_DATA_BURST) {
    app = 0;
    for (guint i = 0; i < f.nsub; i++) { app += f.sub[i].len; }
  } else if (f.ftype != OHF_FT_DGRAM && f.ftype != OHF_FT_DATA) {
    app = 0;                                      /* control: no application bytes */
  }
  ev.len = app;
  m->cb(&ev, m->user);
  if (f.ftype == OHF_FT_DGRAM && !dup) {
    GBytes *b = ohf_l2_decompress(f.payload, f.len, f.flags & OHF_FLAG_COMP_MASK, OHF_L2_MAX_DECOMP);
    if (b) { b = ohf_l2_dgram_text(f.stream_id, b); }
    if (b) {
      OhfEvent te = { .kind = OHF_EV_TEXT, .ftype = OHF_FT_DGRAM, .stream_id = f.stream_id };
      g_strlcpy(te.src, ev.src, sizeof te.src);
      g_strlcpy(te.dst, ev.dst, sizeof te.dst);
      te.data = g_bytes_get_data(b, &te.len);
      if (te.len) { m->cb(&te, m->user); }
      g_bytes_unref(b);
    }
  } else if (f.ftype == OHF_FT_STREAM_RESUME && !dup) {
    stream_abort(m, &f);
  } else if (f.ftype == OHF_FT_DATA) {
    stream_chunk(m, &f, f.stream_id, f.flags, f.offset, f.payload, f.len, t);
  } else if (f.ftype == OHF_FT_DATA_BURST) {
    for (guint i = 0; i < f.nsub; i++) {
      stream_chunk(m, &f, f.sub[i].stream_id, f.sub[i].flags, f.sub[i].offset, f.sub[i].payload, f.sub[i].len, t);
    }
  }
}

void ohf_mon_tick(OhfMon *m, double t, double idle_s) {
  GHashTableIter it;
  gpointer v;
  g_hash_table_iter_init(&it, m->streams);
  while (g_hash_table_iter_next(&it, NULL, &v)) {
    Stream *s = v;
    if (t - s->last_t <= idle_s) { continue; }
    if ((s->stream_id == OHF_ST_FILE || s->stream_id == OHF_ST_IMAGE) && !s->done && s->buf->len) {
      emit_file(m, s, FALSE);
    }
    g_hash_table_iter_remove(&it);
  }
}
