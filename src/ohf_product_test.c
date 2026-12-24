/* ohf_product_test.c — gate 'ohf-product': OHF the way the product runs it.
 *
 * open-hf-2800's own transmitter (src/ohf/ohf_tx.c, the C port) makes a
 * beacon, a datagram to CQ and a link's file in four DATA bursts; they go up
 * into a band's IQ (96 kHz, the dial 20 kHz above the centre, as USB),
 * through digi_rx's stream (ohf.c) and ionospotter-ohfd, and come back as
 * spots — the beacon and the CQ as CQ, the file's sender as DE — whose
 * messages carry only a kind and a size, and as what was kept on the disk:
 * the day's log with the datagram's text, the file put together whole
 * (SHA-256 right), its name the sender's, never a path of its own.
 *
 * Then merged decoding ([phase] merged_ohf): the combination and antennas A
 * and B as three streams into one helper — a beacon only A heard, a
 * datagram all three heard, a file whose first two chunks only A and last
 * two only B heard: one spot each, "alone" where the combination did not
 * have it, the file put together from both antennas, the counts right.
 *
 * Both halves carry an OHFD30 beacon too (open-hf-2800 v0.6.0's Deep-SNR
 * frame, src/ohf/ohf_deep.c) at 2590 Hz on a dial written "14.115d": a spot
 * "OHFD30 BEACON", PSK Reporter as OHFD30 with its locator, /api/ohf's
 * deep item (its payload for the manager only), the hub's the same; merged,
 * one only A and B heard — alone A and B.
 *
 * The igate (cfg.deep_frame, cfg.aprs; igate.h): the first half also sends a
 * datagram on the APRS stream (11) from OK2DGR-7 — its TNC2 field and the
 * OHFD frame whole come out of the callbacks, nothing else; the hub gets the
 * same from the worker's lines.
 *
 *   ionospotter-ohf-product-test <ionospotter-ohfd> [web/app.js]
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>

#include "headless/ohf.h"
#include "headless/ohf_l2.h"
#include "ohf_deep.h"
#include "ohf_tx.h"
#include "test_tmp.h"

static int fails;
static void check(const char *what, gboolean ok) {
  g_print("  %s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) { fails++; }
}

/* ---- what came out --------------------------------------------------------------- */
static GMutex lock;
static GString *spots;                       /* "CALL|cq|msg|hz\n" … */
static GString *spots_m;                     /* merged: "CALL|cq|msg|alone\n" … */
static void on_spot(const char *call, double freq_hz, int snr_db, gboolean cq, const char *band, gint64 t,
                    const char *msg, guint alone, gpointer user) {
  (void)snr_db; (void)band; (void)t;
  g_mutex_lock(&lock);
  if (user) { g_string_append_printf(spots_m, "%s|%s|%s|%u\n", call, cq ? "CQ" : "DE", msg ? msg : "", alone); }
  else { g_string_append_printf(spots, "%s|%s|%s|%.0f\n", call, cq ? "CQ" : "DE", msg ? msg : "", freq_hz); }
  g_mutex_unlock(&lock);
}

/* the cluster: the worker's helper lines (its tap), the hub's spots */
static GPtrArray *tapped;
static GString *spots_h;
static void on_tap(const SkimHdOhfTap *t, gpointer user) {
  (void)user;
  g_mutex_lock(&lock);
  g_ptr_array_add(tapped, skim_hd_ohf_tap_line(t));
  if (g_getenv("OHF_GATE_LINES")) { g_print("    line: %s\n", t->line); }   /* a failure's look */
  g_mutex_unlock(&lock);
}
static void on_spot_h(const char *call, double freq_hz, int snr_db, gboolean cq, const char *band, gint64 t,
                      const char *msg, guint alone, gpointer user) {
  (void)snr_db; (void)band; (void)t;
  g_mutex_lock(&lock);
  if (user) { g_string_append_printf(spots_h, "%s|%s|%s|%u\n", call, cq ? "CQ" : "DE", msg ? msg : "", alone); }
  else { g_string_append_printf(spots_h, "%s|%s|%s|%.0f\n", call, cq ? "CQ" : "DE", msg ? msg : "", freq_hz); }
  g_mutex_unlock(&lock);
}

/* the inbox's (cfg.text): "src|dst|kind|text|file|link|whole|band\n" — what was
 * sent to whom; the worker's run first, then (texts emptied) the hub's */
static GString *texts;
static void on_text(const SkimHdOhfText *m, gpointer user) {
  (void)user;
  g_mutex_lock(&lock);
  g_string_append_printf(texts, "%s|%s|%s|%s|%s|%d|%d|%s\n", m->src, m->dst, m->kind, m->text, m->file ? m->file : "-",
                         m->link, m->whole, m->band);
  g_mutex_unlock(&lock);
}

/* the igate's (cfg.deep_frame, cfg.aprs): "D|call|tier|grid|seq|schema|band|Hz\n",
 * "A|src|info|band\n" — the worker's in igates, the hub's in igates_h */
static GString *igates, *igates_h;
static void on_deep(const SkimHdOhfDeep *d, gpointer user) {
  g_mutex_lock(&lock);
  g_string_append_printf(user ? igates_h : igates, "D|%s|%s|%s|%u|%u|%s|%.0f|%s\n", d->call, d->tier, d->grid, d->seq,
                         d->schema, d->band, d->rf, d->payload ? "json" : "-");
  g_mutex_unlock(&lock);
}
static void on_aprs(const char *src, const guint8 *info, gsize n, const char *band, gpointer user) {
  g_mutex_lock(&lock);
  g_string_append_printf(user ? igates_h : igates, "A|%s|%.*s|%s\n", src, (int)n, (const char *)info, band);
  g_mutex_unlock(&lock);
}

/* PSK Reporter's stations (cfg.report): "CALL|N or W or the OHFD mode|grid|Hz\n" … */
static GString *reports, *reports_h;
static void on_report(const char *call, double freq_hz, double snr_db, const char *mode, const char *grid,
                      const char *band, gint64 t, gpointer user) {
  (void)snr_db; (void)band; (void)t;
  g_mutex_lock(&lock);
  g_string_append_printf(user ? reports_h : reports, "%s|%s|%s|%.0f\n", call,
                         !strcmp(mode, "OHF500") ? "N" : !strcmp(mode, "OHF2800") ? "W" : mode, grid, freq_hz);
  g_mutex_unlock(&lock);
}
/* a tapped B line (the worker's helper) with its fields changed: "OHFX …\tB\t…" */
static char *b_line_with(const char *tapped_line, int narrow, int pay, int beacon, const char *call, const char *cfo) {
  char **f = g_strsplit(tapped_line, "\t", -1);
  if (g_strv_length(f) < 19) { g_strfreev(f); return NULL; }
  /* f[0] "OHFX dial run origin", f[1] "B", then t hz narrow hdr pay gear call seq rv len beacon grid pwr caps snr evm cfo */
  g_free(f[4]); f[4] = g_strdup_printf("%d", narrow);
  g_free(f[6]); f[6] = g_strdup_printf("%d", pay);
  g_free(f[8]); f[8] = g_strdup(call);
  g_free(f[12]); f[12] = g_strdup_printf("%d", beacon);
  g_free(f[18]); f[18] = g_strdup(cfo);
  char *l = g_strjoinv("\t", f);
  g_strfreev(f);
  return l;
}

/* ---- L2 frames, as a sender packs them (frames.py) ------------------------------- */
static const char ALPHA[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";
static void put_addr(GByteArray *b, const char *call, int ssid, gboolean broadcast) {
  guint64 v = 0;
  for (int i = 0; i < 11; i++) {
    const char ch = i < (int)strlen(call) ? call[i] : ' ';
    v = v * 38 + (guint64)(strchr(ALPHA, ch) - ALPHA);
  }
  const guint64 w = (v << 6) | ((guint64)(ssid & 15) << 2) | (broadcast ? 1 : 0);
  for (int i = 7; i >= 0; i--) { const guint8 x = (guint8)(w >> (8 * i)); g_byte_array_append(b, &x, 1); }
}
static void put16(GByteArray *b, guint v) { const guint8 x[2] = { (guint8)(v >> 8), (guint8)v }; g_byte_array_append(b, x, 2); }
static void put32(GByteArray *b, guint32 v) {
  const guint8 x[4] = { (guint8)(v >> 24), (guint8)(v >> 16), (guint8)(v >> 8), (guint8)v };
  g_byte_array_append(b, x, 4);
}
static void cbor_text(GByteArray *b, const char *s) {
  const gsize n = strlen(s);
  guint8 h = (guint8)(0x60 | n);
  if (n < 24) { g_byte_array_append(b, &h, 1); }
  else { h = 0x78; g_byte_array_append(b, &h, 1); const guint8 l = (guint8)n; g_byte_array_append(b, &l, 1); }
  g_byte_array_append(b, (const guint8 *)s, (guint)n);
}
static GByteArray *dgram(const char *text) {
  GByteArray *f = g_byte_array_new();
  const guint8 h[4] = { OHF_L2_MAGIC, OHF_FT_DGRAM, 0, OHF_ST_CHAT };
  g_byte_array_append(f, h, 4);
  put16(f, 7);
  put_addr(f, "OK2DGR", 0, FALSE);
  put_addr(f, "CQ", 0, TRUE);
  g_byte_array_append(f, (const guint8 *)text, (guint)strlen(text));
  return f;
}
/* a datagram on the APRS stream (11) to APRS: its payload a TNC2 information field (igate.h) */
static GByteArray *dgram_aprs(const char *text) {
  GByteArray *f = g_byte_array_new();
  const guint8 h[4] = { OHF_L2_MAGIC, OHF_FT_DGRAM, 0, OHF_ST_APRS };
  g_byte_array_append(f, h, 4);
  put16(f, 8);
  put_addr(f, "OK2DGR", 7, FALSE);
  put_addr(f, "APRS", 0, TRUE);
  g_byte_array_append(f, (const guint8 *)text, (guint)strlen(text));
  return f;
}
static GByteArray *data_frame(guint seq, guint32 off, const guint8 *p, gsize n, gboolean fin) {
  uLongf zn = compressBound((uLong)n);
  guint8 *z = g_malloc(zn);
  compress2(z, &zn, p, (uLong)n, 6);
  GByteArray *f = g_byte_array_new();
  const guint8 h[4] = { OHF_L2_MAGIC, OHF_FT_DATA, (guint8)(OHF_COMP_ZLIB | (fin ? OHF_FLAG_FIN : 0)), OHF_ST_FILE };
  g_byte_array_append(f, h, 4);
  put16(f, seq);
  put16(f, 0x4242);
  put_addr(f, "OK1HRA", 1, FALSE);
  put_addr(f, "OK2ABC", 0, FALSE);
  put32(f, off);
  g_byte_array_append(f, z, (guint)zn);
  g_free(z);
  return f;
}

/* ---- the air: bursts one after the other, 1.5 s apart, 96 kHz real USB ----------- */
static GArray *air;                          /* float, 96 kHz */
static GArray *air12;                        /* s16, 12 kHz: OHF_GATE_DUMP=file writes it (the helper's input) */
static void silence(double s) {
  const guint n = (guint)(s * 96000);
  const guint at = air->len;
  g_array_set_size(air, at + n);
  memset(&g_array_index(air, float, at), 0, n * sizeof(float));
  const guint a12 = air12->len, n12 = n / 8;
  g_array_set_size(air12, a12 + n12);
  memset(&g_array_index(air12, gint16, a12), 0, n12 * sizeof(gint16));
}
static void burst(const OhfTxBurst *b) {
  size_t n = 0;
  float *a = ohf_tx_audio(b, 96000, 1500, -6, &n);
  g_array_append_vals(air, a, (guint)n);
  free(a);
  float *a12 = ohf_tx_audio(b, 12000, 1500, -6, &n);
  for (size_t i = 0; i < n; i++) { const gint16 v = (gint16)lrintf(a12[i] * 16000); g_array_append_val(air12, v); }
  free(a12);
  silence(1.5);
}

/* an OHFD30 beacon (ohf_deep.c's transmitter), tone 0 at 2590 Hz, 96 kHz
 * real audio (amplitude 0.00013: some −11 dB under the floor below in 2500 Hz,
 * 11 dB over OHFD30's 50 % point) */
static float *deep_audio(const char *call, int seq, size_t *n) {
  OhfdFrame f;
  memset(&f, 0, sizeof f);
  g_strlcpy(f.call, call, sizeof f.call);
  g_strlcpy(f.grid, "JN79mm", sizeof f.grid);
  f.has_power = TRUE;
  f.power_dbm = 37;
  f.seq = (uint8_t)seq;
  ohfd_payload_beacon(&f, 0, "POTA");
  uint8_t syms[OHFD_SYMBOLS];
  ohfd_encode_symbols(&f, OHFD_T30, syms);
  double *re = NULL;
  *n = ohfd_modulate(syms, OHFD_T30, 96000, 2590.0, 0.0, &re, NULL);
  float *a = g_new(float, *n);
  for (size_t i = 0; i < *n; i++) { a[i] = (float)(0.00013 * re[i]); }
  free(re);
  return a;
}
static void deep_frame(const char *call, int seq) {
  size_t n = 0;
  float *a = deep_audio(call, seq, &n);
  g_array_append_vals(air, a, (guint)n);
  const guint a12 = air12->len, n12 = (guint)(n / 8);
  g_array_set_size(air12, a12 + n12);
  memset(&g_array_index(air12, gint16, a12), 0, n12 * sizeof(gint16));
  g_free(a);
}
/* a weak floor under all of it (OHFD normalises by medians: never silence) */
static guint32 rng = 12345;
static double gauss(void) {
  double u, v;
  do { rng = rng * 1664525u + 1013904223u; u = (rng >> 8) / 16777216.0; } while (u <= 0);
  rng = rng * 1664525u + 1013904223u;
  v = (rng >> 8) / 16777216.0;
  return sqrt(-2 * log(u)) * cos(2 * G_PI * v);
}
static void floor_noise(GArray *a, double sigma) {
  for (guint i = 0; i < a->len; i++) { g_array_index(a, float, i) += (float)(sigma * gauss()); }
}

/* merged: the three streams (0 the combination, 1 A, 2 B), each burst into
 * those of mask, silence in the others */
static GArray *mair[3];
static void msilence(double sec) {
  const guint n = (guint)(sec * 96000);
  for (guint k = 0; k < 3; k++) {
    const guint at = mair[k]->len;
    g_array_set_size(mair[k], at + n);
    memset(&g_array_index(mair[k], float, at), 0, n * sizeof(float));
  }
}
static void mburst(const OhfTxBurst *b, guint mask) {
  size_t n = 0;
  float *a = ohf_tx_audio(b, 96000, 1500, -6, &n);
  for (guint k = 0; k < 3; k++) {
    const guint at = mair[k]->len;
    if (mask & (1u << k)) { g_array_append_vals(mair[k], a, (guint)n); }
    else { g_array_set_size(mair[k], at + (guint)n); memset(&g_array_index(mair[k], float, at), 0, n * sizeof(float)); }
  }
  free(a);
  msilence(1.5);
}
static void mdeep(const char *call, int seq, guint mask) {
  size_t n = 0;
  float *a = deep_audio(call, seq, &n);
  for (guint k = 0; k < 3; k++) {
    const guint at = mair[k]->len;
    if (mask & (1u << k)) { g_array_append_vals(mair[k], a, (guint)n); }
    else { g_array_set_size(mair[k], at + (guint)n); memset(&g_array_index(mair[k], float, at), 0, n * sizeof(float)); }
  }
  g_free(a);
}
static void rm_tree(const char *p) {
  if (g_file_test(p, G_FILE_TEST_IS_DIR)) {
    GDir *d = g_dir_open(p, 0, NULL);
    const char *n;
    while (d && (n = g_dir_read_name(d))) { char *c = g_build_filename(p, n, NULL); rm_tree(c); g_free(c); }
    if (d) { g_dir_close(d); }
    g_rmdir(p);
  } else {
    g_unlink(p);
  }
}

int main(int argc, char **argv) {
  if (argc < 2) { g_printerr("usage: %s <ionospotter-ohfd>\n", argv[0]); return 2; }
  spots = g_string_new(NULL);
  reports = g_string_new(NULL);
  reports_h = g_string_new(NULL);

  /* the dials */
  SkimOhfDial d[SKIM_OHF_MAX_SLOTS];
  char bands[SKIM_OHF_MAX_SLOTS][8];
  char *bad = NULL;
  guint nd = skim_ohf_parse_dials("", d, bands, SKIM_OHF_MAX_SLOTS, &bad);
  gboolean bands_ok = nd > 0;
  for (guint i = 0; i < nd; i++) {
    SkimOhfDial r[1];
    char rb[1][8];
    char mhz[24];
    g_snprintf(mhz, sizeof mhz, "%.4f", d[i].dial_hz / 1e6);
    if (skim_ohf_parse_dials(mhz, r, rb, 1, NULL) != 1 || strcmp(rb[0], bands[i]) != 0 || r[0].dial_hz != d[i].dial_hz ||
        (i && d[i].dial_hz <= d[i - 1].dial_hz)) { bands_ok = FALSE; }
  }
  check("dials: blank = the band plans' 31 calling frequencies, 160 to 6 m, each in its band, rising",
        nd == 31 && d[0].dial_hz == 1845000 && strcmp(bands[0], "160m") == 0 && d[nd - 1].dial_hz == 50335000 &&
        strcmp(bands[nd - 1], "6m") == 0 && bands_ok);
  guint nn = 0, ndeep = 0;
  for (guint i = 0; i < nd; i++) {
    nn += d[i].narrow;
    ndeep += d[i].deep;
    if (d[i].dial_hz == 10145000 && !d[i].narrow) { nn = 99; }
    if ((d[i].dial_hz == 7088000 || d[i].dial_hz == 14145000 || d[i].dial_hz == 28110000) && d[i].narrow) { nn = 99; }
    if (d[i].narrow && !d[i].deep) { ndeep = 99; }
    if ((d[i].dial_hz == 5346500 || d[i].dial_hz == 5371500) && !d[i].deep) { ndeep = 99; }
  }
  check("dials: 30 m and the narrow callers 500 Hz only, 7.088 / 14.145 / 28.110 whole", nn == 11);
  check("dials: OHFD on every narrow one and US 60 m channels 2 and 4", ndeep == 13);
  /* the page's list (web/app.js OHF_DIALS: the waterfall's idle dials, the matrix) = this one */
  if (argc > 2) {
    gchar *js = NULL;
    GString *want = g_string_new(NULL), *got = g_string_new(NULL);
    for (guint i = 0; i < nd; i++) {
      g_string_append_printf(want, "%s %.0f%s%s;", bands[i], d[i].dial_hz, d[i].narrow ? "n" : "", d[i].deep ? "d" : "");
    }
    const char *at = g_file_get_contents(argv[2], &js, NULL, NULL) ? strstr(js, "const OHF_DIALS = [") : NULL;
    const char *end = at ? strstr(at, "\n];") : NULL;
    GRegex *re = g_regex_new("\\['([0-9]+m)', ([0-9]+), (true|false), '.*, (true|false)\\],$", G_REGEX_MULTILINE, 0, NULL);
    GMatchInfo *mi = NULL;
    if (at && end) {
      char *list = g_strndup(at, (gsize)(end - at + 2));
      g_regex_match(re, list, 0, &mi);
      while (g_match_info_matches(mi)) {
        char *b = g_match_info_fetch(mi, 1), *hz = g_match_info_fetch(mi, 2), *n = g_match_info_fetch(mi, 3),
             *dp = g_match_info_fetch(mi, 4);
        g_string_append_printf(got, "%s %s%s%s;", b, hz, n && !strcmp(n, "true") ? "n" : "", dp && !strcmp(dp, "true") ? "d" : "");
        g_free(b); g_free(hz); g_free(n); g_free(dp);
        g_match_info_next(mi, NULL);
      }
      g_match_info_free(mi);
      g_free(list);
    }
    check("dials: web/app.js's OHF_DIALS the same list", strcmp(want->str, got->str) == 0);
    if (strcmp(want->str, got->str)) { g_print("    C:  %s\n    JS: %s\n", want->str, got->str); }
    g_regex_unref(re);
    g_string_free(want, TRUE);
    g_string_free(got, TRUE);
    g_free(js);
  }
  char *def = skim_ohf_default_dials();
  check("dials: the default as [ohf] dials writes it — 60 m's half kHz kept",
        def && g_str_has_prefix(def, "1.845 1.850n 3.581") && strstr(def, " 5.3305 ") && strstr(def, " 10.145n ") &&
        strstr(def, " 18.1062n ") && g_str_has_suffix(def, " 50.335n"));
  g_free(def);
  nd = skim_ohf_parse_dials("14.115, 7088n 3580000", d, bands, SKIM_OHF_MAX_SLOTS, &bad);
  check("dials: MHz, kHz with n, Hz; their bands", nd == 3 && d[0].dial_hz == 14115000 && d[1].narrow &&
        d[1].dial_hz == 7088000 && d[2].dial_hz == 3580000 && strcmp(bands[2], "80m") == 0);
  check("dials: OHFD on a narrow dial, not on a wide one of one's own", d[1].deep && !d[0].deep && !d[2].deep);
  nd = skim_ohf_parse_dials("5.3465 7.044n", d, bands, SKIM_OHF_MAX_SLOTS, &bad);
  check("dials: a band plan's dial keeps its OHFD (US 60 m channel 2 wide)", nd == 2 && d[0].deep && d[1].deep);
  g_free(bad);
  bad = NULL;
  skim_ohf_parse_dials("14.115 x7", d, bands, SKIM_OHF_MAX_SLOTS, &bad);
  check("dials: a word that is no frequency named (the config refuses it)", bad && strcmp(bad, "x7") == 0);
  g_free(bad);
  bad = NULL;
  nd = skim_ohf_parse_dials(" None ", d, bands, SKIM_OHF_MAX_SLOTS, &bad);
  check("dials: none = none (Settings' table with every tick off)", nd == 0 && !bad);
  check("a dial inside 45 % of 96 kHz from the centre, not inside 48 kHz",
        skim_ohf_covers(14095000, 96000, 14115000) && !skim_ohf_covers(14095000, 48000, 14115000));

  /* what goes on the air */
  guint8 file[2600];
  for (gsize i = 0; i < sizeof file; i++) { file[i] = (guint8)((i * 13) ^ (i >> 4)); }
  char *sha = g_compute_checksum_for_data(G_CHECKSUM_SHA256, file, sizeof file);
  GByteArray *meta = g_byte_array_new();
  const guint8 m3 = 0xa3, u16t = 0x19;
  g_byte_array_append(meta, &m3, 1);
  cbor_text(meta, "name"); cbor_text(meta, "../../evil/log.adi");
  cbor_text(meta, "size"); g_byte_array_append(meta, &u16t, 1); put16(meta, sizeof file);
  cbor_text(meta, "sha256"); cbor_text(meta, sha);
  GByteArray *st = g_byte_array_new();
  put32(st, meta->len);
  g_byte_array_append(st, meta->data, meta->len);
  g_byte_array_append(st, file, sizeof file);

  air = g_array_new(FALSE, FALSE, sizeof(float));
  air12 = g_array_new(FALSE, FALSE, sizeof(gint16));
  silence(3);
  OhfTxBurst b;
  check("tx: a beacon", ohf_tx_beacon(FALSE, "OK1HRA", "JO70", 30, 0, 1, &b));
  burst(&b);
  ohf_tx_free(&b);
  const char *text = "CQ CQ de OK1HRA pse k";
  GByteArray *dg = dgram(text);
  check("tx: a datagram to CQ (G2)", ohf_tx_burst(dg->data, dg->len, "G2", "OK2DGR", 2, 0, &b));
  burst(&b);
  ohf_tx_free(&b);
  GByteArray *da = dgram_aprs("!4506.92N/12312.30W-POTA US-3186");
  check("tx: an APRS datagram (stream 11, G2)", ohf_tx_burst(da->data, da->len, "G2", "OK2DGR-7", 3, 0, &b));
  burst(&b);
  ohf_tx_free(&b);
  g_byte_array_unref(da);
  const gsize CH = 700, nch = (st->len + CH - 1) / CH;
  for (gsize i = 0; i < nch; i++) {
    const gsize n = MIN(CH, st->len - i * CH);
    GByteArray *f = data_frame((guint)i, (guint32)(i * CH), st->data + i * CH, n, i == nch - 1);
    check("tx: a file's chunk (G4)", ohf_tx_burst(f->data, f->len, "G4", "OK1HRA-1", 10 + (unsigned)i, 0, &b));
    burst(&b);
    ohf_tx_free(&b);
    g_byte_array_unref(f);
  }
  silence(2);
  deep_frame("OK2DSN", 5);
  silence(22);                                   /* a scan after it (15 s of audio) */
  floor_noise(air, 0.0015);
  if (g_getenv("OHF_GATE_DUMP")) { g_file_set_contents(g_getenv("OHF_GATE_DUMP"), air12->data, air12->len * 2, NULL); }

  /* through the product: IQ at 96 kHz, the dial 20 kHz above the centre */
  char *dir = skim_test_tmpdir("ohf-gate-XXXXXX", NULL);
  char *save = g_build_filename(dir, "ohf", NULL);
  char *od = g_canonicalize_filename(argv[1], NULL);
  const double rate = 96000, centre = 14095000, dial = 14115000, off = dial - centre;
  const char *names[] = { "20m" };
  const double centres[] = { centre }, rates[] = { rate };
  const gboolean on[] = { TRUE };
  /* it is a worker too: each line of its helper for a hub (below) */
  tapped = g_ptr_array_new_with_free_func(g_free);
  igates = g_string_new(NULL);
  igates_h = g_string_new(NULL);
  SkimHdOhfConfig cfg = { .band_on = on, .dials = "14.115d", .narrow = TRUE, .deep = TRUE, .decoder = od,
                          .save_dir = save, .spot = on_spot, .report = on_report, .tap = on_tap,
                          .deep_frame = on_deep, .aprs = on_aprs, .text = on_text };
  texts = g_string_new(NULL);
  SkimHdOhf *o = skim_hd_ohf_new(&cfg, 1, names, centres, rates);
  check("the band holds its dial", skim_hd_ohf_band_used(o, 0));
  const guint blk = 960;
  float *iq = g_new(float, 2 * blk);
  gint64 t_us = g_get_real_time();
  double ph = 0;
  const double dph = 2 * G_PI * off / rate;
  const float *a = (const float *)air->data;
  for (guint i0 = 0; i0 + blk <= air->len; i0 += blk) {
    for (guint k = 0; k < blk; k++) {
      const double s = a[i0 + k] * 0.5;
      iq[2 * k] = (float)(s * cos(ph));
      iq[2 * k + 1] = (float)(s * sin(ph));
      ph += dph;
      if (ph > G_PI) { ph -= 2 * G_PI; }
    }
    t_us += (gint64)(blk * 1e6 / rate);
    skim_hd_ohf_push_at(o, 0, iq, blk, t_us);
    if (i0 % (blk * 50) == 0) { g_usleep(15000); }    /* the helper keeps up (ohf.c's queue holds 30 s) */
  }
  for (guint w = 0; w < 1200; w++) {                  /* its last bursts decoded, the OHFD scans done */
    char *sj = skim_hd_ohf_status_json(o);
    const gboolean done = strstr(sj, "\"payloads\":7,") && strstr(sj, "\"files\":1,") &&
                          strstr(sj, "\"deep\":{\"dials\":1,\"frames\":1,");
    g_free(sj);
    if (done) { break; }
    g_usleep(50000);
  }
  char *items = skim_hd_ohf_items_json(o, dial, 0, FALSE), *items_m = skim_hd_ohf_items_json(o, dial, 0, TRUE);
  char *sj = skim_hd_ohf_status_json(o);
  double live[4];
  const guint nlive = skim_hd_ohf_deep_live(o, live, G_N_ELEMENTS(live));
  check("ohfd.org's heartbeat: the deep dial scanned now (skim_hd_ohf_deep_live)", nlive == 1 && live[0] == dial);
  skim_hd_ohf_free(o);                                /* the helper's end: a file still open written */
  g_print("  status: %s\n", sj);
  g_print("  spots:\n%s", spots->str);
  check("seven bursts, seven headers, seven payloads", strstr(sj, "\"bursts\":7,") && strstr(sj, "\"headers\":7,") &&
        strstr(sj, "\"payloads\":7,"));
  g_print("  igate:\n%s", igates->str);
  check("igate: the APRS datagram's TNC2 field, its sender with its SSID",
        strstr(igates->str, "A|OK2DGR-7|!4506.92N/12312.30W-POTA US-3186|20m\n") != NULL);
  check("igate: the OHFD frame whole — call, tier, grid, seq, schema 0, band, dial + tone 0, its payload",
        strstr(igates->str, "D|OK2DSN|OHFD30|JN79mm|5|0|20m|1411759") != NULL);
  check("igate: nothing else (the chat datagram, the file, the beacon not)",
        g_strv_length(g_strsplit(igates->str, "\n", -1)) == 3);
  g_print("  inbox:\n%s", texts->str);
  char *texts_w = g_strdup(texts->str);
  {
    char *fl = strstr(texts->str, "OK1HRA-1|OK2ABC|FILE|log.adi · 2600 B|files/");
    check("inbox: the datagram to CQ — its sender, CQ, DGRAM, the text, not a link's",
          strstr(texts->str, "OK2DGR|CQ|DGRAM|CQ CQ de OK1HRA pse k|-|0|1|20m\n") != NULL);
    check("inbox: the APRS datagram to APRS", strstr(texts->str, "OK2DGR-7|APRS|DGRAM|!4506.92N/12312.30W-POTA US-3186|-|0|1|20m\n") != NULL);
    check("inbox: the file — OK1HRA-1 → OK2ABC, its name and size, the path it was kept under, whole",
          fl && strstr(fl, "-OK1HRA_1-log.adi|0|1|20m\n") != NULL);
    check("inbox: those three only (the beacons are no message to anyone)", g_strv_length(g_strsplit(texts->str, "\n", -1)) == 4);
  }
  check("the beacon spotted: OK1HRA, CQ, BEACON", strstr(spots->str, "OK1HRA|CQ|BEACON") != NULL);
  check("the datagram: CQ, its kind and size only, never its text",
        strstr(spots->str, "OK2DGR|CQ|DGRAM 21 B") != NULL && !strstr(spots->str, "pse k"));
  check("the file: its sender as DE (beside its beacon's spot), FILE and its size",
        strstr(spots->str, "OK1HRA|DE|FILE 2600 B") != NULL);
  check("the file's DATA bursts folded into the beacon's spot: four spots in all (the OHFD beacon's too)",
        g_strv_length(g_strsplit(spots->str, "\n", -1)) == 5);
  check("OHFD: one frame, its spot CQ \"OHFD30 BEACON\" at the dial + 2590 Hz",
        strstr(sj, "\"deep\":{\"dials\":1,\"frames\":1,") &&
        (strstr(spots->str, "OK2DSN|CQ|OHFD30 BEACON|14117590\n") || strstr(spots->str, "OK2DSN|CQ|OHFD30 BEACON|14117591\n") ||
         strstr(spots->str, "OK2DSN|CQ|OHFD30 BEACON|14117589\n")));
  check("the spots at the dial + ~1500 Hz", strstr(spots->str, "|14116500\n") != NULL ||
        strstr(spots->str, "|14116499\n") != NULL || strstr(spots->str, "|14116501\n") != NULL);
  g_print("  PSK Reporter:\n%s", reports->str);
  {
    char **r = g_strsplit(reports->str, "\n", -1);
    guint n = 0, wide = 0, near = 0, hra = 0, dgr = 0, grid = 0, deep = 0;
    for (char **x = r; *x && **x; x++) {
      char **f = g_strsplit(*x, "|", -1);
      n++;
      wide += !strcmp(f[1], "W");
      near += fabs(g_ascii_strtod(f[3], NULL) - 14116500) < 5;
      hra += !strcmp(f[0], "OK1HRA");
      dgr += !strcmp(f[0], "OK2DGR");
      grid += !strcmp(f[0], "OK1HRA") && !strcmp(f[2], "JO70");
      deep += !strcmp(f[0], "OK2DSN") && !strcmp(f[1], "OHFD30") && !strcmp(f[2], "JN79mm") &&
              fabs(g_ascii_strtod(f[3], NULL) - 14117590) < 2;
      g_strfreev(f);
    }
    g_strfreev(r);
    check("PSK Reporter: every decoded burst, unfolded (the beacon, the two datagrams, the file's four), wide, at the "
          "dial + 1500 Hz + its CFO", n == 8 && wide == 7 && near == 7 && hra == 5 && dgr == 2);
    check("PSK Reporter: the OHFD frame as OHFD30, its locator, dial + tone 0", deep == 1);
    check("PSK Reporter: the beacon's locator with it", grid == 1);
  }
  check("/api/ohf for everyone: sizes, no text, no file name", !strstr(items, "pse k") && !strstr(items, "log.adi") &&
        strstr(items, "\"kind\":\"file\"") != NULL);
  check("/api/ohf for the manager: the text, the file's name", strstr(items_m, "pse k") && strstr(items_m, "log.adi"));
  check("/api/ohf: the OHFD frame (tier, call, grid, what), its payload for the manager only",
        strstr(items, "\"kind\":\"deep\"") && strstr(items, "\"tier\":\"OHFD30\",\"call\":\"OK2DSN\",\"grid\":\"JN79mm\"") &&
        strstr(items, "\"what\":\"BEACON\"") && !strstr(items, "POTA") && strstr(items_m, "\"tag\":\"POTA\""));

  /* the cluster: the same lines into a hub's remote dial (no helper there)
   * — its own bursts, spots, texts and the file on its own disk */
  {
    char *hsave = g_build_filename(dir, "hub-ohf", NULL);
    spots_h = g_string_new(NULL);
    const gboolean remote[] = { TRUE };
    SkimHdOhfConfig hc = { .band_on = on, .dials = "14.115d", .narrow = TRUE, .deep = TRUE, .decoder = od,
                           .save_dir = hsave, .spot = on_spot_h, .report = on_report, .user = GINT_TO_POINTER(0),
                           .band_remote = remote, .deep_frame = on_deep, .aprs = on_aprs, .text = on_text };
    g_string_truncate(texts, 0);
    SkimHdOhf *oh = skim_hd_ohf_new(&hc, 1, names, centres, rates);
    char *ig_worker = g_strdup(igates->str);          /* the hub's (user 0) go to the same string */
    check("cluster: the hub keeps the worker's dial", skim_hd_ohf_band_used(oh, 0));
    for (guint i0 = 0; i0 < 200 * blk; i0 += blk) { skim_hd_ohf_push_at(oh, 0, iq, blk, t_us + i0); }   /* nothing taken */
    guint took = 0;
    for (guint i = 0; i < tapped->len; i++) {
      const char *l = tapped->pdata[i];
      took += g_str_has_prefix(l, "OHFX ") && skim_hd_ohf_inject_line(oh, l + 5);
    }
    char *hj = skim_hd_ohf_status_json(oh), *hi = skim_hd_ohf_items_json(oh, dial, 0, TRUE);
    g_print("  cluster: %u lines, hub spots:\n%s", tapped->len, spots_h->str);
    check("cluster: every line of the worker's helper taken by the hub", tapped->len > 6 && took == tapped->len);
    check("cluster: the hub's spots are the worker's", strcmp(spots_h->str, spots->str) == 0);
    {
      /* the hub keeps its own file (its own path): the same lines but the path's directory */
      check("cluster: the hub's inbox gets what the worker's helper read — the datagrams and the file",
            strstr(texts->str, "OK2DGR|CQ|DGRAM|CQ CQ de OK1HRA pse k|-|0|1|20m\n") &&
            strstr(texts->str, "OK1HRA-1|OK2ABC|FILE|log.adi · 2600 B|files/") &&
            g_strv_length(g_strsplit(texts->str, "\n", -1)) == g_strv_length(g_strsplit(texts_w, "\n", -1)));
    }
    /* reports went to the same string as the worker's (user 0): twice each */
    check("cluster: the hub reports what the worker heard to PSK Reporter",
          g_strv_length(g_strsplit(reports->str, "\n", -1)) == 17);
    /* a header alone (a DE spot, no report) and a narrow beacon with a CFO */
    const char *bl = NULL;
    for (guint i = 0; i < tapped->len && !bl; i++) {
      if (strstr(tapped->pdata[i], "\tB\t")) { bl = tapped->pdata[i]; }
    }
    char *ho = bl ? b_line_with(bl, 0, 0, 0, "OK9HDR", "0.0") : NULL, *nb = bl ? b_line_with(bl, 1, 1, 1, "OK9NAR", "12.5") : NULL;
    g_string_truncate(reports, 0);
    const gboolean in = ho && nb && skim_hd_ohf_inject_line(oh, ho + 5) && skim_hd_ohf_inject_line(oh, nb + 5);
    g_print("  header alone + narrow beacon: spots\n%s  reports\n%s", spots_h->str, reports->str);
    check("PSK Reporter: a header alone spotted (DE) but never reported",
          in && strstr(spots_h->str, "OK9HDR|DE|") && !strstr(reports->str, "OK9HDR"));
    check("PSK Reporter: a narrow burst as narrow, its RF with the CFO",
          strstr(reports->str, "OK9NAR|N|JO70|14116513\n") || strstr(reports->str, "OK9NAR|N|JO70|14116512\n"));
    g_free(ho);
    g_free(nb);
    check("cluster: the hub's counts (seven bursts, seven payloads, the file)",
          strstr(hj, "\"bursts\":7,") && strstr(hj, "\"payloads\":7,") && strstr(hj, "\"files\":1,"));
    char *ig_twice = g_strconcat(ig_worker, ig_worker, NULL);
    check("cluster: the hub igates what the worker heard (the same lines)", strcmp(igates->str, ig_twice) == 0);
    g_free(ig_twice);
    g_free(ig_worker);
    check("cluster: the hub's palette: the text and the file's name", strstr(hi, "pse k") && strstr(hi, "log.adi"));
    check("cluster: the hub's OHFD frame", strstr(hj, "\"frames\":1,") && strstr(hi, "\"tier\":\"OHFD30\""));
    check("cluster: a line of no dial is refused", !skim_hd_ohf_inject_line(oh, "x") &&
          !skim_hd_ohf_inject_line(oh, "7000000.0 1 1000\tS 1 2 3 4 5"));
    skim_hd_ohf_free(oh);
    GDateTime *hn = g_date_time_new_now_utc();
    char *hday = g_date_time_format(hn, "%Y%m%d");
    g_date_time_unref(hn);
    char *hf = g_build_filename(hsave, "files", hday, NULL);
    GDir *hd = g_dir_open(hf, 0, NULL);
    const char *hn1 = hd ? g_dir_read_name(hd) : NULL;
    char *hp = hn1 ? g_build_filename(hf, hn1, NULL) : NULL, *hdata = NULL;
    gsize hlen = 0;
    check("cluster: the file kept on the hub's disk, whole",
          hp && g_file_get_contents(hp, &hdata, &hlen, NULL) && hlen == sizeof file && memcmp(hdata, file, hlen) == 0);
    if (hd) { g_dir_close(hd); }
    g_free(hdata); g_free(hp); g_free(hf); g_free(hday); g_free(hj); g_free(hi); g_free(hsave);
    g_string_free(spots_h, TRUE);
  }

  /* the disk */
  GDateTime *now = g_date_time_new_now_utc();
  char *day = g_date_time_format(now, "%Y%m%d");
  g_date_time_unref(now);
  char *log = g_strdup_printf("%s/%s.tsv", save, day), *lt = NULL;
  check("the day's log kept", g_file_get_contents(log, &lt, NULL, NULL));
  char *b64 = g_base64_encode((const guchar *)text, strlen(text));
  check("… the datagram's text in it", lt && strstr(lt, b64) != NULL);
  char *fdir = g_build_filename(save, "files", day, NULL);
  GDir *gd = g_dir_open(fdir, 0, NULL);
  const char *fn = gd ? g_dir_read_name(gd) : NULL;
  char *fpath = fn ? g_build_filename(fdir, fn, NULL) : NULL, *fdata = NULL;
  gsize flen = 0;
  g_print("  file: %s\n", fn ? fn : "(none)");
  check("the file kept under its own name (no path of the sender's), whole",
        fn && g_str_has_suffix(fn, "-OK1HRA_1-log.adi") && !strstr(fn, "..") &&
        g_file_get_contents(fpath, &fdata, &flen, NULL) && flen == sizeof file && memcmp(fdata, file, flen) == 0);
  char *rel = fn ? g_strdup_printf("files/%s/%s", day, fn) : NULL;
  SkimHdOhfConfig cfg2 = { .band_on = on, .dials = "14.115", .decoder = "/nonexistent", .save_dir = save };
  SkimHdOhf *o2 = skim_hd_ohf_new(&cfg2, 1, names, centres, rates);
  char *nm = NULL;
  GBytes *got = rel ? skim_hd_ohf_file(o2, rel, &nm) : NULL;
  check("the manager's download: the file's bytes and name", got && g_bytes_get_size(got) == sizeof file &&
        nm && strcmp(nm, "log.adi") == 0);
  char *nm2 = NULL;
  GBytes *esc = skim_hd_ohf_file(o2, "../../etc/passwd", &nm2);
  GBytes *esc2 = skim_hd_ohf_file(o2, "files/../20260101.tsv", &nm2);
  check("… nothing outside files/<day>/", !esc && !esc2);
  char *sv = skim_hd_ohf_saved_json(o2, day);
  check("the saved day lists the text and the file", sv && strstr(sv, "pse k") && strstr(sv, "\"kind\":\"file\""));
  check("… and the OHFD frame's 15 bytes", sv && strstr(sv, "\"kind\":\"deep\",\"ft\":\"OHFD30\",\"src\":\"OK2DSN\"") &&
        strstr(sv, "\"raw\":\""));
  g_free(sv);
  skim_hd_ohf_free(o2);
  if (got) { g_bytes_unref(got); }
  g_free(nm);
  g_free(nm2);

  /* ---- merged decoding: three streams, one helper ---- */
  spots_m = g_string_new(NULL);
  for (guint k = 0; k < 3; k++) { mair[k] = g_array_new(FALSE, FALSE, sizeof(float)); }
  msilence(3);
  check("tx: a beacon (A only)", ohf_tx_beacon(FALSE, "OK3BEA", "JN99", 20, 0, 4, &b));
  mburst(&b, 2);
  ohf_tx_free(&b);
  check("tx: a datagram (all three)", ohf_tx_burst(dg->data, dg->len, "G2", "OK2DGR", 3, 0, &b));
  mburst(&b, 7);
  ohf_tx_free(&b);
  for (gsize i = 0; i < nch; i++) {
    const gsize n = MIN(CH, st->len - i * CH);
    GByteArray *f = data_frame((guint)i, (guint32)(i * CH), st->data + i * CH, n, i == nch - 1);
    check("tx: a file's chunk (A the first two, B the rest)",
          ohf_tx_burst(f->data, f->len, "G4", "OK1HRA-1", 20 + (unsigned)i, 0, &b));
    mburst(&b, i < 2 ? 2 : 4);
    ohf_tx_free(&b);
    g_byte_array_unref(f);
  }
  msilence(2);
  mdeep("OK3DAB", 6, 6);                         /* A and B heard it, the combination not */
  msilence(22);
  for (guint k = 0; k < 3; k++) { floor_noise(mair[k], 0.0015); }
  char *mdir = skim_test_tmpdir("ohf-gate-m-XXXXXX", NULL);
  char *msave = g_build_filename(mdir, "ohf", NULL);
  const gboolean mg[] = { TRUE };
  g_ptr_array_set_size(tapped, 0);                     /* … a worker too: its lines for a hub (below) */
  SkimHdOhfConfig cm = { .band_on = on, .dials = "14.115d", .narrow = TRUE, .deep = TRUE, .decoder = od,
                         .save_dir = msave, .band_merged = mg, .spot = on_spot, .user = GINT_TO_POINTER(1), .tap = on_tap };
  SkimHdOhf *om = skim_hd_ohf_new(&cm, 1, names, centres, rates);
  check("merged: the band decodes merged", skim_hd_ohf_band_merged(om, 0));
  float *iq3 = g_new(float, 3 * 2 * blk);
  t_us = g_get_real_time();
  ph = 0;
  for (guint i0 = 0; i0 + blk <= mair[0]->len; i0 += blk) {
    for (guint k = 0; k < blk; k++) {
      const double c = cos(ph), sn = sin(ph);
      for (guint q = 0; q < 3; q++) {
        const double v = g_array_index(mair[q], float, i0 + k) * 0.5;
        iq3[q * 2 * blk + 2 * k] = (float)(v * c);
        iq3[q * 2 * blk + 2 * k + 1] = (float)(v * sn);
      }
      ph += dph;
      if (ph > G_PI) { ph -= 2 * G_PI; }
    }
    t_us += (gint64)(blk * 1e6 / rate);
    skim_hd_ohf_push_at(om, 0, iq3, blk, t_us);
    skim_hd_ohf_push_div(om, 0, SKIM_OHF_SRC_A, iq3 + 2 * blk, blk, t_us);
    skim_hd_ohf_push_div(om, 0, SKIM_OHF_SRC_B, iq3 + 4 * blk, blk, t_us);
    if (i0 % (blk * 50) == 0) { g_usleep(30000); }
  }
  for (guint w = 0; w < 1800; w++) {
    char *mj = skim_hd_ohf_status_json(om);
    const gboolean done = strstr(mj, "\"files\":1,") && strstr(mj, "\"headers\":6,") &&
                          strstr(mj, "\"deep\":{\"dials\":1,\"frames\":1,");
    g_free(mj);
    if (done) { break; }
    g_usleep(50000);
  }
  char *mj = skim_hd_ohf_status_json(om);
  skim_hd_ohf_free(om);
  g_print("  merged status: %s\n", mj);
  g_print("  merged spots:\n%s", spots_m->str);
  check("merged: six bursts once each (not 6 × the streams that heard them)",
        strstr(mj, "\"bursts\":6,") && strstr(mj, "\"headers\":6,") && strstr(mj, "\"payloads\":6,"));
  check("merged: the counts — all 6, the combination 1, A 4, B 3, A alone 3, B alone 2",
        strstr(mj, "\"all\":6,\"sum\":1,\"a\":4,\"b\":3,\"only_sum\":0,\"only_a\":3,\"only_b\":2") != NULL);
  check("merged: the beacon only A heard — spotted, alone A",
        strstr(spots_m->str, "OK3BEA|CQ|BEACON|1\n") != NULL);
  check("merged: the datagram all three heard — one spot, not alone",
        strstr(spots_m->str, "OK2DGR|CQ|DGRAM 21 B|0\n") != NULL && !strstr(spots_m->str, "OK2DGR|CQ|DGRAM 21 B|0\nOK2DGR"));
  check("merged: the file from both antennas' chunks — whole, its spot alone B (its last chunk)",
        strstr(spots_m->str, "OK1HRA|DE|FILE 2600 B|2\n") != NULL);
  check("merged: the OHFD frame A and B heard — one frame, its spot alone A and B",
        strstr(mj, "\"deep\":{\"dials\":1,\"frames\":1,") && strstr(spots_m->str, "OK3DAB|CQ|OHFD30 BEACON|3\n") &&
        !strstr(strstr(spots_m->str, "OK3DAB") + 1, "OK3DAB"));
  char *mfd = g_build_filename(msave, "files", day, NULL);
  GDir *mgd = g_dir_open(mfd, 0, NULL);
  const char *mfn = mgd ? g_dir_read_name(mgd) : NULL;
  char *mfp = mfn ? g_build_filename(mfd, mfn, NULL) : NULL, *mdata = NULL;
  gsize mlen = 0;
  check("merged: the file on the disk whole (no .incomplete)",
        mfn && !g_str_has_suffix(mfn, ".incomplete") && g_file_get_contents(mfp, &mdata, &mlen, NULL) &&
        mlen == sizeof file && memcmp(mdata, file, mlen) == 0);
  if (mgd) { g_dir_close(mgd); }
  /* the cluster, merged: the worker's lines (masks in them) into a hub's
   * remote merged dial — the same spots, alone marks and counts */
  {
    char *hsave = g_build_filename(mdir, "hub-ohf", NULL);
    spots_h = g_string_new(NULL);
    const gboolean remote[] = { TRUE };
    SkimHdOhfConfig hc = { .band_on = on, .dials = "14.115d", .narrow = TRUE, .deep = TRUE, .decoder = od,
                           .save_dir = hsave, .band_merged = mg, .spot = on_spot_h, .user = GINT_TO_POINTER(1),
                           .band_remote = remote };
    SkimHdOhf *oh = skim_hd_ohf_new(&hc, 1, names, centres, rates);
    check("cluster merged: the hub's remote dial merges", skim_hd_ohf_band_merged(oh, 0));
    guint took = 0;
    for (guint i = 0; i < tapped->len; i++) {
      const char *l = tapped->pdata[i];
      took += g_str_has_prefix(l, "OHFX ") && skim_hd_ohf_inject_line(oh, l + 5);
    }
    skim_hd_ohf_remote_took(oh, 0, (guint)(rate * 60), rate);   /* a minute of both antennas went to it */
    char *hj = skim_hd_ohf_status_json(oh);
    skim_hd_ohf_free(oh);
    g_print("  cluster merged: %u lines\n  hub status: %s\n  hub spots:\n%s", tapped->len, hj, spots_h->str);
    check("cluster merged: every line taken", tapped->len > 6 && took == tapped->len);
    check("cluster merged: the hub's spots are the worker's, alone marks too", strcmp(spots_h->str, spots_m->str) == 0);
    check("cluster merged: the hub's counts — all 6, the combination 1, A 4, B 3, A alone 3, B alone 2; a minute",
          strstr(hj, "\"div\":{\"mode\":\"merged\",\"cycles\":1,\"all\":6,\"sum\":1,\"a\":4,\"b\":3,"
                     "\"only_sum\":0,\"only_a\":3,\"only_b\":2") != NULL);
    g_free(hj);
    g_string_free(spots_h, TRUE);
    g_free(hsave);
  }
  g_free(mfp); g_free(mdata); g_free(mfd); g_free(mj); g_free(iq3);
  rm_tree(mdir);
  g_free(msave); g_free(mdir);
  for (guint k = 0; k < 3; k++) { g_array_unref(mair[k]); }

  /* clean up */
  if (gd) { g_dir_close(gd); }
  if (fpath) { g_unlink(fpath); }
  g_rmdir(fdir);
  char *fd2 = g_build_filename(save, "files", NULL);
  g_rmdir(fd2);
  g_unlink(log);
  g_rmdir(save);
  g_rmdir(dir);
  g_free(fd2); g_free(rel); g_free(fpath); g_free(fdata); g_free(fdir); g_free(b64); g_free(lt); g_free(log);
  g_free(day); g_free(sj); g_free(items); g_free(items_m); g_free(iq); g_free(od); g_free(save); g_free(dir);
  g_free(sha);
  g_byte_array_unref(meta);
  g_byte_array_unref(st);
  g_byte_array_unref(dg);
  g_array_unref(air);
  g_print(fails ? "FAIL (%d)\n" : "PASS\n", fails);
  return fails ? 1 : 0;
}
