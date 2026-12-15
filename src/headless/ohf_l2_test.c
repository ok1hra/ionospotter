/* ohf_l2_test.c — gate 'ohf-l2': open-hf-2800's L2 frames as a monitor reads them.
 *
 * Upstream's own golden vectors (open-hf-2800 5ae4fb7 tests, as WIFILT's
 * tools/fixtures/ohf/golden_l1_l2_v2.json carries them): every address and
 * frame unpacked; then the monitor — a DGRAM's text, a frame heard twice, a
 * file of someone else's link put together from zlib chunks that came out
 * of order (whole, its SHA-256 right), one with a chunk missing (given up
 * on after the idle time), a DATA_BURST with a broken subframe.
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
/* a DATA frame: NT7S-1 → KH6/W1ABC-2, session 0x1234, the chunk zlib'd */
static GByteArray *data_frame(int stream, guint seq, guint32 off, const guint8 *p, gsize n, gboolean fin) {
  uLongf zn = compressBound((uLong)n);
  guint8 *z = g_malloc(zn);
  compress2(z, &zn, p, (uLong)n, 6);
  GByteArray *f = g_byte_array_new();
  const guint8 head[4] = { OHF_L2_MAGIC, OHF_FT_DATA, (guint8)(OHF_COMP_ZLIB | (fin ? OHF_FLAG_FIN : 0)), (guint8)stream };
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
  if (fails) { fprintf(stderr, "ohf-l2: %d failed\n", fails); return 1; }
  printf("ohf-l2: ok\n");
  return 0;
}
