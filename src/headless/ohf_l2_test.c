/* ohf_l2_test.c — gate 'ohf-l2': open-hf-2800's L2 frames as a monitor reads them.
 *
 * Upstream's own golden vectors (open-hf-2800 5ae4fb7 tests, as WIFILT's
 * tools/fixtures/ohf/golden_l1_l2_v2.json carries them): every address and
 * frame unpacked; then the monitor — a DGRAM's text, a frame heard twice, a
 * file of someone else's link put together from zlib chunks that came out
 * of order (whole, its SHA-256 right), one with a chunk missing (given up
 * on after the idle time), a DATA_BURST with a broken subframe; v0.5.2's QSY
 * frames, a #TALKGROUP relay's author, a bulletin's header, the 16 KiB cap;
 * v0.5.3's file abort (either side) and the next transfer on the other epoch.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "headless/ohf_l2.h"

#include <stdio.h>
#include <string.h>
#include <zlib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static GByteArray *hex(const char *h) {
  GByteArray *b = g_byte_array_new();
  for (; h[0] && h[1]; h += 2) {
    const guint8 v = (guint8)((g_ascii_xdigit_value(h[0]) << 4) | g_ascii_xdigit_value(h[1]));
    g_byte_array_append(b, &v, 1);
  }
  return b;
}

static const struct { const char *hex, *text; } CALLS[] = {
  { "8a43a3a6e254e000", "NT7S" }, { "8a43a3a6e254e004", "NT7S-1" }, { "8a43a3a6e254e03c", "NT7S-15" },
  { "77c597751714a900", "KH6/W1ABC" }, { "77c597751714a91c", "KH6/W1ABC-7" },
  { "b64418844a439400", "VP2E/W1AB/P" }, { "b64418844a43943c", "VP2E/W1AB/P-15" }, { "4c73c71942858001", "CQ" },
};

static const struct { const char *name; int ftype; const char *hex; } FRAMES[] = {
  { "conn_ack", 2, "320200000001123477c597751714a9088a43a3a6e254e004a364636170738264636861746466696c6564636f6d70647a6c6962687265635f67656172624734" },
  { "conn_busy", 9, "320900000009123477c597751714a908b93bc33631cb2000a266726561736f6e64627573796470656572664e5437532d31" },
  { "connect", 1, "32010000000112348a43a3a6e254e00477c597751714a908a364636170738364636861746466696c656777696e6c696e6b64636f6d7082647a737464647a6c6962686d61785f67656172624737" },
  { "data_burst_2sub", 10, "320a0002000312348a43a3a6e254e00477c597751714a90802004000200f4802000000000048454144484541444845414448454144484541444845414448454144484541444845414448454144484541444845414448454144484541444845414448454144adc4a5730284000000405441494c5441494c5441494c5441494c5441494c5441494c5441494c5441494cd7ba9e54" },
  { "data_urgent_chat", 3, "32039001000212348a43a3a6e254e00477c597751714a908000000003733206465204e54375320f09f93bb" },
  { "dgram_cq_ackreq", 6, "3206640b00378a43a3a6e254e0046c7cc913a48df0013a534f544120202020203a4b37504f54412031342e313135205553422d447b3031" },
  { "id_frame", 7, "32070800006312348a43a3a6e254e00440a6b27a4c098001a26863616c6c7369676e664e5437532d316474657874764445204e5437532d31204f50454e2d48462d32383030" },
  { "sack_narrow_ok", 4, "32048000012dbeef77c597751714a9088a43a3a6e254e00404d30001d90112d4" },
};

/* open-hf-2800 v0.6.1-beta.3 (50a75f4) spec/vectors/l2_v2_vectors.json, the Open Spec OHF-001's L2:
 * name, ftype, flags, session, seq, stream, src, dst, the frame on the wire */
static const struct { const char *name; int ftype, flags; guint session, seq; int stream; const char *src, *dst, *hex; } SPEC[] = {
  { "connect_wide", 1, 0x1c, 18977, 1, 0, "NT7S-7", "W1AW",
    "32011c0000014a218a43a3a6e254e01cb85a5e27a7722000a464676561726247326570726f746f6f6f6866323830302d6c322d76332e3264636f6d7082647a737464647a6c696264636170738264636861746466696c65" },
  { "conn_ack_wide", 2, 0x1c, 18977, 1, 0, "W1AW", "NT7S-7",
    "32021c0000014a21b85a5e27a77220008a43a3a6e254e01ca66761636b5f7365710163736e72086365766d32687265635f6765617262473464636f6d7081647a7374646463617073816463686174" },
  { "conn_busy", 9, 0x08, 18977, 2, 0, "W1AW", "NT7S-7",
    "3209080000024a21b85a5e27a77220008a43a3a6e254e01ca36761636b5f7365710166726561736f6e64627573796470656572654b3758595a" },
  { "data_chat_urgent", 3, 0x10, 18977, 2, 1, "NT7S-7", "W1AW",
    "3203100100024a218a43a3a6e254e01cb85a5e27a7722000000000003733204445204e543753" },
  { "data_burst_2_subframes", 10, 0x00, 18977, 3, 2, "NT7S-7", "W1AW",
    "320a000200034a218a43a3a6e254e01cb85a5e27a7722000020012000d9dc50200000000004348554e4b5f5a45524f5f5041594c4f414485ceee1d0204000000124348554e4b5f4f4e455f46494e0d1f291f" },
  { "sack_compact_wide", 4, 0x00, 18977, 4, 0, "W1AW", "NT7S-7",
    "3204000000044a21b85a5e27a77220008a43a3a6e254e01c00030003e90217d3" },
  { "sack_compact_narrow_partial", 4, 0x80, 18977, 5, 0, "W1AW", "NT7S-7",
    "3204800000054a21b85a5e27a77220008a43a3a6e254e01c00030001d202fde8" },
  { "stream_resume_offset", 5, 0x00, 18977, 6, 2, "W1AW", "NT7S-7",
    "3205000200064a21b85a5e27a77220008a43a3a6e254e01ca16972785f6f6666736574191000" },
  { "stream_resume_abort", 5, 0x00, 18977, 7, 2, "W1AW", "NT7S-7",
    "3205000200074a21b85a5e27a77220008a43a3a6e254e01ca46972785f6f6666736574006561626f7274f564736964656272786565706f636801" },
  { "dgram_raw_cq", 6, 0x00, 0, 10, 0, "NT7S-7", "CQ",
    "32060000000a8a43a3a6e254e01c4c73c719428580014351204445204e54375320434e38356b63" },
  { "dgram_qso_exch_ack_req", 6, 0x04, 0, 11, 10, "NT7S-7", "W1AW",
    "3206040a000b8a43a3a6e254e01cb85a5e27a7722000a5616d02617866353939204f5261726755532d333138366173046167624e31" },
  { "dgram_aprs_tnc2", 6, 0x00, 0, 12, 11, "NT7S-7", "APRS",
    "3206000b000c8a43a3a6e254e01c4143a56f0f1ee00121343530362e39324e2f31323331322e3330572d504f54412055532d33313836" },
  { "dgram_bulletin_hdr", 6, 0x00, 0, 13, 13, "NT7S-7", "#POTA",
    "3206000d000d8a43a3a6e254e01c94c417424b682001a9626f70636864726362696419a570646f726967644e543753657469746c6568575820414c4552546473697a65190200646e626c6b026362737a19010064636f6d700064736861384850135bee14e5f551" },
  { "dgram_relay_1hop", 6, 0x00, 0, 14, 14, "NT7S-7", "#POTA",
    "3206000e000e8a43a3a6e254e01c94c417424b682001a6617601646f726967654b3741424363736571186363686f7001637369640164646174615448454c4c4f2046524f4d20534b4950205a4f4e45" },
  { "id_frame", 7, 0x08, 18977, 15, 0, "NT7S-7", "W1AW",
    "32070800000f4a218a43a3a6e254e01cb85a5e27a7722000a16269646c4445204e5437532d37203733" },
  { "disconnect", 8, 0x08, 18977, 16, 0, "NT7S-7", "W1AW",
    "3208080000104a218a43a3a6e254e01cb85a5e27a7722000a16269646c4445204e5437532d3720534b" },
  { "qsy_req", 11, 0x00, 18977, 17, 0, "NT7S-7", "W1AW",
    "320b000000114a218a43a3a6e254e01cb85a5e27a7722000a5637169640167667265715f687a1a00d7e9706c66616c6c6261636b5f736563181e666e6172726f77f466726561736f6e6d636c656172206368616e6e656c" },
  { "qsy_ack_accept", 12, 0x00, 18977, 18, 0, "W1AW", "NT7S-7",
    "320c000000124a21b85a5e27a77220008a43a3a6e254e01ca46371696401626f6bf56573746167656661636365707467667265715f687a1a00d7e970" },
};
static const char *SPEC_TEXT = "CQ CQ CQ DE NT7S NT7S CN85kc OPEN-HF-2800 OPEN-HF-2800 OPEN-HF-2800";
static const char *SPEC_ZLIB = "789c75c7310a00200840d1ab78014182c8dd8c262bea068ddd7f0f6a163e1f9e0c905756b095e69f18c7b3a17535ac050313f9b832f41036", *SPEC_ZSTD = "28b52ffd2043450100e84351204445204e543753434e38356b63204f50454e2d48462d32383030030061da8082b7831b02";
static const char *SPEC_FILE = "00000060a3646e616d656968656c6c6f2e7478746473697a651825667368613235367840313539616462346261333261626434313330663263353338323362383830393130343765353236333538633835323332376639363234653637346538306137394f50454e2d48462d323830302046494c452053545245414d205350454320564543544f520a";
static const char *SPEC_FILE_NAME = "hello.txt", *SPEC_FILE_SHA = "159adb4ba32abd4130f2c53823b88091047e526358c852327f9624e674e80a79";
static const char *SPEC_FILE_RAW = "4f50454e2d48462d323830302046494c452053545245414d205350454320564543544f520a";

/* ---- what the monitor told ----------------------------------------------------- */
typedef struct {
  int frames, dups, texts, files;
  GString *text;
  GByteArray *file;
  char name[128];
  gboolean sha_ok, complete;
  guint64 size;
} Got;

static void on_ev(const OhfEvent *ev, gpointer user) {
  Got *g = user;
  if (ev->kind == OHF_EV_FRAME) { g->frames++; g->dups += ev->dup; }
  else if (ev->kind == OHF_EV_TEXT) { g->texts++; g_string_append_len(g->text, (const char *)ev->data, (gssize)ev->len); }
  else {
    g->files++;
    g_byte_array_set_size(g->file, 0);
    g_byte_array_append(g->file, ev->data, (guint)ev->len);
    g_strlcpy(g->name, ev->name, sizeof g->name);
    g->sha_ok = ev->sha_ok;
    g->complete = ev->complete;
    g->size = ev->size;
  }
}
static void got_init(Got *g) { memset(g, 0, sizeof *g); g->text = g_string_new(NULL); g->file = g_byte_array_new(); }
static void got_clear(Got *g) { g_string_free(g->text, TRUE); g_byte_array_unref(g->file); }

/* ---- a link's file, as a sender packs it (file_transfer.py) -------------------- */
static void put16(GByteArray *b, guint v) { guint8 x[2] = { (guint8)(v >> 8), (guint8)v }; g_byte_array_append(b, x, 2); }
static void put32(GByteArray *b, guint32 v) { guint8 x[4] = { (guint8)(v >> 24), (guint8)(v >> 16), (guint8)(v >> 8), (guint8)v }; g_byte_array_append(b, x, 4); }
static void cbor_text(GByteArray *b, const char *s) {
  const gsize n = strlen(s);
  guint8 h = (guint8)(0x60 | n);
  if (n < 24) { g_byte_array_append(b, &h, 1); }
  else { h = 0x78; g_byte_array_append(b, &h, 1); guint8 l = (guint8)n; g_byte_array_append(b, &l, 1); }
  g_byte_array_append(b, (const guint8 *)s, (guint)n);
}
static GByteArray *file_stream(const char *name, const guint8 *data, gsize n) {
  GByteArray *meta = g_byte_array_new();
  guint8 m = 0xa3;
  g_byte_array_append(meta, &m, 1);
  cbor_text(meta, "name"); cbor_text(meta, name);
  cbor_text(meta, "size");
  guint8 u = 0x19; g_byte_array_append(meta, &u, 1); put16(meta, (guint)n);   /* uint16 */
  cbor_text(meta, "sha256");
  char *sha = g_compute_checksum_for_data(G_CHECKSUM_SHA256, data, n);
  cbor_text(meta, sha);
  g_free(sha);
  GByteArray *s = g_byte_array_new();
  put32(s, meta->len);
  g_byte_array_append(s, meta->data, meta->len);
  g_byte_array_append(s, data, (guint)n);
  g_byte_array_unref(meta);
  return s;
}
/* a DATA frame: NT7S-1 → KH6/W1ABC-2, session 0x1234, the chunk zlib'd, on
 * transfer epoch 0 or 1 */
static GByteArray *data_frame_ep(int stream, guint seq, guint32 off, const guint8 *p, gsize n, gboolean fin, int epoch);
static GByteArray *data_frame(int stream, guint seq, guint32 off, const guint8 *p, gsize n, gboolean fin) {
  return data_frame_ep(stream, seq, off, p, n, fin, 0);
}
static GByteArray *data_frame_ep(int stream, guint seq, guint32 off, const guint8 *p, gsize n, gboolean fin, int epoch) {
  uLongf zn = compressBound((uLong)n);
  guint8 *z = g_malloc(zn);
  compress2(z, &zn, p, (uLong)n, 6);
  GByteArray *f = g_byte_array_new();
  const guint8 head[4] = { OHF_L2_MAGIC, OHF_FT_DATA,
                           (guint8)(OHF_COMP_ZLIB | (fin ? OHF_FLAG_FIN : 0) | (epoch ? OHF_FLAG_EPOCH : 0)), (guint8)stream };
  g_byte_array_append(f, head, 4);
  put16(f, seq); put16(f, 0x1234);
  GByteArray *a = hex("8a43a3a6e254e004"), *b = hex("77c597751714a908");
  g_byte_array_append(f, a->data, 8); g_byte_array_append(f, b->data, 8);
  g_byte_array_unref(a); g_byte_array_unref(b);
  put32(f, off);
  g_byte_array_append(f, z, (guint)zn);
  g_free(z);
  return f;
}

/* small CBOR writers for v0.5's envelopes */
static void cbor_head(GByteArray *b, int major, guint v) {
  guint8 h;
  if (v < 24) { h = (guint8)((major << 5) | v); g_byte_array_append(b, &h, 1); }
  else if (v < 256) { h = (guint8)((major << 5) | 24); g_byte_array_append(b, &h, 1); guint8 x = (guint8)v; g_byte_array_append(b, &x, 1); }
  else { h = (guint8)((major << 5) | 25); g_byte_array_append(b, &h, 1); put16(b, v); }
}
static void cbor_uint(GByteArray *b, const char *key, guint v) { cbor_text(b, key); cbor_head(b, 0, v); }
static void cbor_str(GByteArray *b, const char *key, const char *v) { cbor_text(b, key); cbor_text(b, v); }
static void cbor_bytes(GByteArray *b, const char *key, const void *p, gsize n) {
  cbor_text(b, key); cbor_head(b, 2, (guint)n); g_byte_array_append(b, p, (guint)n);
}
/* a DGRAM on a stream: NT7S-1 → CQ, uncompressed */
static GByteArray *dgram(int stream, const GByteArray *payload) {
  GByteArray *f = g_byte_array_new();
  const guint8 head[4] = { OHF_L2_MAGIC, OHF_FT_DGRAM, OHF_COMP_NONE, (guint8)stream };
  g_byte_array_append(f, head, 4);
  put16(f, 7);
  GByteArray *a = hex("8a43a3a6e254e004"), *b = hex("4c73c71942858001");
  g_byte_array_append(f, a->data, 8); g_byte_array_append(f, b->data, 8);
  g_byte_array_unref(a); g_byte_array_unref(b);
  g_byte_array_append(f, payload->data, payload->len);
  return f;
}
static void feed_one(const GByteArray *frame, Got *g) {
  got_init(g);
  OhfMon *m = ohf_mon_new(on_ev, g);
  ohf_mon_feed(m, "NT7S-1", frame->data, frame->len, 1.0);
  ohf_mon_free(m);
}

/* v0.5.2: QSY frames, the Rust-only streams, the 16 KiB cap */
static void v05(void) {
  /* QSY_REQ: a control frame (24-byte header + CBOR meta) */
  {
    GByteArray *f = g_byte_array_new();
    const guint8 head[4] = { OHF_L2_MAGIC, OHF_FT_QSY_REQ, 0, 0 };
    g_byte_array_append(f, head, 4);
    put16(f, 3); put16(f, 0x1234);
    GByteArray *a = hex("8a43a3a6e254e004"), *b = hex("77c597751714a908");
    g_byte_array_append(f, a->data, 8); g_byte_array_append(f, b->data, 8);
    g_byte_array_unref(a); g_byte_array_unref(b);
    cbor_head(f, 5, 3);
    cbor_uint(f, "qid", 9); cbor_text(f, "freq_hz"); guint8 u = 0x1a; g_byte_array_append(f, &u, 1); put32(f, 14105000);
    cbor_text(f, "narrow"); u = 0xf4; g_byte_array_append(f, &u, 1);
    OhfFrame fr;
    CHECK(ohf_l2_unpack(f->data, f->len, &fr) && fr.ftype == OHF_FT_QSY_REQ && fr.session == 0x1234 &&
          g_strcmp0(ohf_l2_frame_name(fr.ftype), "QSY_REQ") == 0 && g_strcmp0(ohf_l2_frame_name(OHF_FT_QSY_ACK), "QSY_ACK") == 0,
          "QSY_REQ: type %d", fr.ftype);
    Got g;
    feed_one(f, &g);
    CHECK(g.frames == 1 && g.texts == 0, "QSY_REQ in the monitor: %d frames, %d texts", g.frames, g.texts);
    got_clear(&g);
    g_byte_array_unref(f);
  }
  CHECK(g_strcmp0(ohf_l2_stream_name(OHF_ST_BULLETIN), "BULLETIN") == 0 && g_strcmp0(ohf_l2_stream_name(OHF_ST_RELAY), "RELAY") == 0 &&
        g_strcmp0(ohf_l2_stream_name(15), "S15") == 0, "stream names");
  /* a #TALKGROUP relay: the relaying station's frame, the author inside */
  {
    GByteArray *env = g_byte_array_new();
    cbor_head(env, 5, 6);
    cbor_uint(env, "v", 1); cbor_str(env, "orig", "W1AW"); cbor_uint(env, "seq", 5); cbor_uint(env, "hop", 1);
    cbor_uint(env, "sid", OHF_ST_CHAT); cbor_bytes(env, "data", "net check-in 73", 15);
    GByteArray *f = dgram(OHF_ST_RELAY, env);
    Got g;
    feed_one(f, &g);
    CHECK(g.texts == 1 && strcmp(g.text->str, "from W1AW: net check-in 73") == 0, "relay: %d texts '%s'", g.texts, g.text->str);
    got_clear(&g);
    g_byte_array_unref(f);
    g_byte_array_unref(env);
  }
  /* a bulletin: its header shown, its blocks not */
  {
    GByteArray *h = g_byte_array_new();
    cbor_head(h, 5, 9);
    cbor_str(h, "op", "hdr"); cbor_uint(h, "bid", 7); cbor_str(h, "orig", "NT7S"); cbor_str(h, "title", "Net news");
    cbor_uint(h, "size", 1234); cbor_uint(h, "nblk", 4); cbor_uint(h, "bsz", 384); cbor_uint(h, "comp", 0);
    cbor_bytes(h, "sha8", "01234567", 8);
    GByteArray *f = dgram(OHF_ST_BULLETIN, h);
    Got g;
    feed_one(f, &g);
    CHECK(g.texts == 1 && strcmp(g.text->str, "BULLETIN Net news — 1234 B in 4 blocks, by NT7S") == 0,
          "bulletin header: %d texts '%s'", g.texts, g.text->str);
    got_clear(&g);
    g_byte_array_unref(f);
    GByteArray *k = g_byte_array_new();
    cbor_head(k, 5, 6);
    cbor_str(k, "op", "blk"); cbor_uint(k, "bid", 7); cbor_str(k, "orig", "NT7S"); cbor_uint(k, "idx", 1);
    cbor_uint(k, "nblk", 4); cbor_bytes(k, "data", "block one", 9);
    f = dgram(OHF_ST_BULLETIN, k);
    feed_one(f, &g);
    CHECK(g.frames == 1 && g.texts == 0, "bulletin block: %d frames, %d texts", g.frames, g.texts);
    got_clear(&g);
    g_byte_array_unref(f);
    g_byte_array_unref(k);
    g_byte_array_unref(h);
  }
  /* the cap: 16384 bytes unpack, one more does not */
  {
    static guint8 big[OHF_L2_MAX_DECOMP + 1];
    memset(big, 'A', sizeof big);
    for (int k = 0; k < 2; k++) {
      const gsize n = OHF_L2_MAX_DECOMP + (gsize)k;
      uLongf zn = compressBound((uLong)n);
      guint8 *z = g_malloc(zn);
      compress2(z, &zn, big, (uLong)n, 9);
      GBytes *b = ohf_l2_decompress(z, zn, OHF_COMP_ZLIB, OHF_L2_MAX_DECOMP);
      CHECK(k ? b == NULL : (b && g_bytes_get_size(b) == n), "zlib %zu bytes from %lu: %s", n, (unsigned long)zn,
            b ? "unpacked" : "refused");
      if (b) { g_bytes_unref(b); }
      g_free(z);
    }
    CHECK(ohf_l2_decompress(big, sizeof big, OHF_COMP_NONE, OHF_L2_MAX_DECOMP) == NULL, "uncompressed over the cap");
  }
}

/* v0.5.3: a file transfer aborted without the link (STREAM_RESUME {abort,
 * side, epoch}), and the next transfer on the other epoch */
static GByteArray *stream_resume(gboolean from_receiver, const char *side, int epoch, gboolean abort) {
  GByteArray *f = g_byte_array_new();
  const guint8 head[4] = { OHF_L2_MAGIC, OHF_FT_STREAM_RESUME, 0, OHF_ST_FILE };
  g_byte_array_append(f, head, 4);
  put16(f, 40); put16(f, 0x1234);
  GByteArray *a = hex("8a43a3a6e254e004"), *b = hex("77c597751714a908");     /* NT7S-1, KH6/W1ABC-2 */
  g_byte_array_append(f, (from_receiver ? b : a)->data, 8); g_byte_array_append(f, (from_receiver ? a : b)->data, 8);
  g_byte_array_unref(a); g_byte_array_unref(b);
  if (abort) {
    cbor_head(f, 5, 4);
    cbor_uint(f, "rx_offset", 0);
    cbor_text(f, "abort"); guint8 t = 0xf5; g_byte_array_append(f, &t, 1);
    cbor_str(f, "side", side);
    cbor_uint(f, "epoch", (guint)epoch);
  } else {
    cbor_head(f, 5, 1);
    cbor_uint(f, "rx_offset", 1000);
  }
  return f;
}
static void feed_chunks(OhfMon *m, const GByteArray *st, gsize from, gsize to, int epoch, double *t) {
  const gsize CH = 500, nch = (st->len + CH - 1) / CH;
  for (gsize i = from; i < to && i < nch; i++) {
    GByteArray *f = data_frame_ep(OHF_ST_FILE, (guint)i, (guint32)(i * CH), st->data + i * CH, MIN(CH, st->len - i * CH),
                                  i == nch - 1, epoch);
    ohf_mon_feed(m, "NT7S-1", f->data, f->len, *t += 3);
    g_byte_array_unref(f);
  }
}
static void feed_frame(OhfMon *m, GByteArray *f, double *t) {
  ohf_mon_feed(m, "NT7S-1", f->data, f->len, *t += 3);
  g_byte_array_unref(f);
}
static void aborts(void) {
  guint8 da[2400], db[1800];
  for (gsize i = 0; i < sizeof da; i++) { da[i] = (guint8)((i * 7) ^ (i >> 5)); }
  for (gsize i = 0; i < sizeof db; i++) { db[i] = (guint8)((i * 11) ^ (i >> 3)); }
  GByteArray *A = file_stream("first.bin", da, sizeof da), *B = file_stream("second.txt", db, sizeof db);
  /* the sender aborts: what came of the first file is kept at once; a repeated
   * abort naming the epoch the next file already runs on leaves that one */
  {
    Got g;
    got_init(&g);
    OhfMon *m = ohf_mon_new(on_ev, &g);
    double t = 0;
    feed_chunks(m, A, 0, 3, 0, &t);
    feed_frame(m, stream_resume(FALSE, "tx", 1, FALSE), &t);
    CHECK(g.files == 0, "a plain STREAM_RESUME closed the transfer");
    feed_frame(m, stream_resume(FALSE, "tx", 1, TRUE), &t);
    CHECK(g.files == 1 && !g.complete && strcmp(g.name, "first.bin") == 0 && g.file->len > 0,
          "abort (tx): %d files, complete %d, '%s'", g.files, g.complete, g.name);
    feed_chunks(m, B, 0, 1, 1, &t);
    feed_frame(m, stream_resume(FALSE, "tx", 1, TRUE), &t);
    feed_chunks(m, B, 1, 99, 1, &t);
    CHECK(g.files == 2 && g.complete && g.sha_ok && strcmp(g.name, "second.txt") == 0 && g.file->len == sizeof db,
          "the next file after a repeated abort: %d files, complete %d, sha %d, '%s'", g.files, g.complete, g.sha_ok, g.name);
    ohf_mon_free(m);
    got_clear(&g);
  }
  /* the receiver aborts (its frame runs the other way) */
  {
    Got g;
    got_init(&g);
    OhfMon *m = ohf_mon_new(on_ev, &g);
    double t = 0;
    feed_chunks(m, A, 0, 2, 1, &t);
    feed_frame(m, stream_resume(TRUE, "rx", 0, TRUE), &t);
    CHECK(g.files == 1 && !g.complete && strcmp(g.name, "first.bin") == 0, "abort (rx): %d files", g.files);
    ohf_mon_free(m);
    got_clear(&g);
  }
  /* the abort unheard: the next file on the other epoch, its first chunk heard
   * after its second — the first file is closed, the second put together whole */
  {
    Got g;
    got_init(&g);
    OhfMon *m = ohf_mon_new(on_ev, &g);
    double t = 0;
    feed_chunks(m, A, 0, 3, 0, &t);
    feed_chunks(m, B, 1, 2, 1, &t);
    CHECK(g.files == 1 && !g.complete && strcmp(g.name, "first.bin") == 0, "another epoch mid-file: %d files", g.files);
    feed_chunks(m, B, 0, 1, 1, &t);
    feed_chunks(m, B, 2, 99, 1, &t);
    CHECK(g.files == 2 && g.complete && g.sha_ok && strcmp(g.name, "second.txt") == 0,
          "the second file from its second chunk on: %d files, complete %d, sha %d", g.files, g.complete, g.sha_ok);
    ohf_mon_free(m);
    got_clear(&g);
  }
  g_byte_array_unref(A);
  g_byte_array_unref(B);
}

int main(void) {
  /* the addresses */
  for (gsize i = 0; i < G_N_ELEMENTS(CALLS); i++) {
    GByteArray *b = hex(CALLS[i].hex);
    OhfAddr a;
    ohf_l2_addr_unpack(b->data, &a);
    char t[24];
    ohf_l2_addr_format(&a, t, sizeof t);
    CHECK(strcmp(t, CALLS[i].text) == 0, "address %s: %s, not %s", CALLS[i].hex, t, CALLS[i].text);
    g_byte_array_unref(b);
  }
  /* the frames */
  for (gsize i = 0; i < G_N_ELEMENTS(FRAMES); i++) {
    GByteArray *b = hex(FRAMES[i].hex);
    OhfFrame f;
    const gboolean ok = ohf_l2_unpack(b->data, b->len, &f);
    CHECK(ok && f.ftype == FRAMES[i].ftype, "frame %s: ok %d type %d", FRAMES[i].name, ok, ok ? f.ftype : -1);
    if (ok && f.ftype == OHF_FT_DATA_BURST) {
      CHECK(f.nsub == 2 && f.sub_count == 2 && f.sub[0].len == 64 && f.sub[1].len == 32 &&
            memcmp(f.sub[0].payload, "HEADHEAD", 8) == 0 && memcmp(f.sub[1].payload, "TAILTAIL", 8) == 0 &&
            f.sub[1].offset == 64, "burst: %u of %u subframes", f.nsub, f.sub_count);
      b->data[b->len - 6] ^= 0x40;                     /* the second subframe broken */
      CHECK(ohf_l2_unpack(b->data, b->len, &f) && f.nsub == 1 && f.sub_count == 2,
            "a broken subframe: %u of %u kept", f.nsub, f.sub_count);
    }
    if (ok && f.ftype == OHF_FT_DATA) {
      CHECK(f.offset == 0 && f.len == 15 && memcmp(f.payload, "73 de NT7S ", 11) == 0, "chat: %zu bytes", f.len);
    }
    if (ok && f.ftype == OHF_FT_DGRAM) {
      char s[24], d[24];
      ohf_l2_addr_format(&f.src, s, sizeof s);
      ohf_l2_addr_format(&f.dst, d, sizeof d);
      CHECK(strcmp(s, "NT7S-1") == 0 && f.len == 33 && memcmp(f.payload, ":SOTA", 5) == 0, "dgram %s→%s %zu", s, d, f.len);
    }
    g_byte_array_unref(b);
  }
  /* the Open Spec's frames (v0.6.1): every header field as the spec writes it */
  for (gsize i = 0; i < G_N_ELEMENTS(SPEC); i++) {
    GByteArray *b = hex(SPEC[i].hex);
    OhfFrame f;
    const gboolean ok = ohf_l2_unpack(b->data, b->len, &f);
    char s[24] = "", d[24] = "";
    if (ok) { ohf_l2_addr_format(&f.src, s, sizeof s); ohf_l2_addr_format(&f.dst, d, sizeof d); }
    CHECK(ok && f.ftype == SPEC[i].ftype && f.flags == SPEC[i].flags && f.session == SPEC[i].session && f.seq == SPEC[i].seq &&
          f.stream_id == SPEC[i].stream && !strcmp(s, SPEC[i].src) && !strcmp(d, SPEC[i].dst) && f.raw_len == b->len,
          "spec frame %s: ok %d type %d flags %#x session %u seq %u stream %d %s→%s", SPEC[i].name, ok, f.ftype, f.flags,
          f.session, f.seq, f.stream_id, s, d);
    if (ok && f.ftype == OHF_FT_DGRAM && f.stream_id == 11) {
      /* APRS (the igate's stream): the TNC2 information field alone — its source is the frame's src */
      GBytes *t = ohf_l2_dgram_text(f.stream_id, g_bytes_new(f.payload, f.len));
      gsize tn = 0;
      const char *tx = t ? g_bytes_get_data(t, &tn) : NULL;
      static const char want[] = "!4506.92N/12312.30W-POTA US-3186";
      CHECK(tx && tn == strlen(want) && !memcmp(tx, want, tn), "spec %s: the TNC2 information field", SPEC[i].name);
      if (t) g_bytes_unref(t);
    }
    g_byte_array_unref(b);
  }
  /* its compression vector: zlib and zstd to the same text */
  for (int c = 0; c < 2; c++) {
    GByteArray *b = hex(c ? SPEC_ZSTD : SPEC_ZLIB);
    GBytes *o = ohf_l2_decompress(b->data, b->len, c ? OHF_COMP_ZSTD : OHF_COMP_ZLIB, 16384);
    gsize on = 0;
    const char *od = o ? g_bytes_get_data(o, &on) : NULL;
    CHECK(od && on == strlen(SPEC_TEXT) && !memcmp(od, SPEC_TEXT, on), "spec %s: %zu bytes", c ? "zstd" : "zlib", on);
    if (o) g_bytes_unref(o);
    g_byte_array_unref(b);
  }
  /* its file stream: the head, then the data whole */
  {
    GByteArray *b = hex(SPEC_FILE), *raw = hex(SPEC_FILE_RAW);
    char name[128] = "", sha[80] = "";
    guint64 size = 0;
    gsize head = 0;
    const gboolean ok = ohf_l2_file_header(b->data, b->len, name, sizeof name, &size, sha, sizeof sha, &head);
    CHECK(ok && !strcmp(name, SPEC_FILE_NAME) && size == raw->len && !g_ascii_strcasecmp(sha, SPEC_FILE_SHA) && head + raw->len == b->len &&
          !memcmp(b->data + head, raw->data, raw->len), "spec file stream: %d %s %" G_GUINT64_FORMAT " B head %zu", ok, name, size, head);
    g_byte_array_unref(b); g_byte_array_unref(raw);
  }
  GByteArray *junk = hex("33060000");
  OhfFrame jf;
  CHECK(!ohf_l2_unpack(junk->data, junk->len, &jf), "not L2 read as a frame");
  g_byte_array_unref(junk);

  /* the monitor: a DGRAM's text, then the same frame again */
  {
    Got g;
    got_init(&g);
    OhfMon *m = ohf_mon_new(on_ev, &g);
    GByteArray *b = hex(FRAMES[5].hex);
    ohf_mon_feed(m, "NT7S-1", b->data, b->len, 1.0);
    ohf_mon_feed(m, "NT7S-1", b->data, b->len, 9.0);
    CHECK(g.frames == 2 && g.dups == 1 && g.texts == 1 && strstr(g.text->str, "K7POTA 14.115"),
          "dgram: %d frames, %d dups, %d texts '%s'", g.frames, g.dups, g.texts, g.text->str);
    g_byte_array_unref(b);
    ohf_mon_free(m);
    got_clear(&g);
  }
  /* a file of someone else's link, zlib chunks out of order */
  guint8 data[3000];
  for (gsize i = 0; i < sizeof data; i++) { data[i] = (guint8)((i * 7) ^ (i >> 5)); }
  GByteArray *st = file_stream("../etc/qsl-card.png", data, sizeof data);
  const gsize CH = 500, nch = (st->len + CH - 1) / CH;
  {
    Got g;
    got_init(&g);
    OhfMon *m = ohf_mon_new(on_ev, &g);
    const guint order[] = { 0, 2, 1, 3, 5, 4, 6, 7 };
    double t = 10;
    for (gsize k = 0; k < G_N_ELEMENTS(order); k++) {
      const gsize i = order[k];
      if (i >= nch) { continue; }
      const gsize n = MIN(CH, st->len - i * CH);
      GByteArray *f = data_frame(OHF_ST_FILE, (guint)i, (guint32)(i * CH), st->data + i * CH, n, i == nch - 1);
      ohf_mon_feed(m, "NT7S-1", f->data, f->len, t += 3);
      g_byte_array_unref(f);
    }
    CHECK(g.files == 1 && g.complete && g.sha_ok && g.file->len == sizeof data &&
          memcmp(g.file->data, data, sizeof data) == 0 && strcmp(g.name, "qsl-card.png") == 0 && g.size == sizeof data,
          "file: %d events, complete %d, sha %d, %u bytes, name '%s'", g.files, g.complete, g.sha_ok, g.file->len, g.name);
    ohf_mon_free(m);
    got_clear(&g);
  }
  /* … one chunk missing: given up on after the idle time, what came in order */
  {
    Got g;
    got_init(&g);
    OhfMon *m = ohf_mon_new(on_ev, &g);
    double t = 10;
    for (gsize i = 0; i < nch; i++) {
      if (i == 3) { continue; }
      const gsize n = MIN(CH, st->len - i * CH);
      GByteArray *f = data_frame(OHF_ST_FILE, (guint)i, (guint32)(i * CH), st->data + i * CH, n, i == nch - 1);
      ohf_mon_feed(m, "NT7S-1", f->data, f->len, t += 3);
      g_byte_array_unref(f);
    }
    ohf_mon_tick(m, t + 60, 900);
    CHECK(g.files == 0, "a file with a hole given up on too early");
    ohf_mon_tick(m, t + 1000, 900);
    CHECK(g.files == 1 && !g.complete && !g.sha_ok && strcmp(g.name, "qsl-card.png") == 0,
          "a file with a hole: %d events, complete %d, %u bytes", g.files, g.complete, g.file->len);
    ohf_mon_free(m);
    got_clear(&g);
  }
  /* a link's chat in order */
  {
    Got g;
    got_init(&g);
    OhfMon *m = ohf_mon_new(on_ev, &g);
    const char *a = "CQ CQ de NT7S-1 ", *b = "pse k";
    GByteArray *f1 = data_frame(OHF_ST_CHAT, 1, (guint32)strlen(a), (const guint8 *)b, strlen(b), FALSE);
    GByteArray *f0 = data_frame(OHF_ST_CHAT, 0, 0, (const guint8 *)a, strlen(a), FALSE);
    ohf_mon_feed(m, "NT7S-1", f1->data, f1->len, 1);
    ohf_mon_feed(m, "NT7S-1", f0->data, f0->len, 2);
    CHECK(strcmp(g.text->str, "CQ CQ de NT7S-1 pse k") == 0, "chat in order: '%s'", g.text->str);
    g_byte_array_unref(f0);
    g_byte_array_unref(f1);
    ohf_mon_free(m);
    got_clear(&g);
  }
  g_byte_array_unref(st);
  v05();
  aborts();
  if (fails) { fprintf(stderr, "ohf-l2: %d failed\n", fails); return 1; }
  printf("ohf-l2: ok\n");
  return 0;
}
