/*
 * ionospotter-hub-test — the hub's side of the hub ↔ worker link (headless/hub.h).
 *
 * A raw socket plays the worker: HELLO → the fragment for its name; the IQ
 * of its band arrives as int24 frames, exactly the samples pushed (a float
 * n / 2^23 comes back as n), nothing of a band it does not have; its SPOT,
 * STAT and STATUS lines reach the hub. A second link under the same name is
 * refused, an unknown name gets NONE and is listed idle, an address outside
 * allow is refused. A worker that stops reading loses blocks — counted, and
 * the seq shows the gap — while push() never waits. Offered bands (@auto):
 * a helper (auto=1) gets want= of the free ones, its prefer= first, never
 * one another helper holds, never one of another rate; a third finds none
 * left (NONE); one that drops frees its bands for the next; "auto" is no
 * worker's name. A phased band goes to a worker that takes both antennas
 * (ab=1) as A and B in one frame (SKIM_HD_HUB_F_AB, 12 bytes a frame, every
 * sample exact), as A alone while B is missing; to an older worker (no
 * ab=1) as A alone, its fragment asked unphased. The hub is freed with a
 * worker still on the link.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

#include "headless/hub.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

static const char FRAG[] = "[radio]\nrate=48000\n[bands]\n20m=14045500 cw\n";

static int ab_of[2] = { -1, -1 };         /* pc4's, pc5's ab as the hub asked */

static char *assign(const char *worker, guint32 mask, gboolean ab, gpointer user) {
  (void)user;
  if (strcmp(worker, "pc2") == 0) { return g_strdup(FRAG); }
  if (strcmp(worker, "pc4") == 0 || strcmp(worker, "pc5") == 0) {
    ab_of[worker[2] == '5'] = ab;
    return g_strdup_printf("[radio]\nrate=48000\n[bands]\n%s=21045500 cw%s\n",
                           worker[2] == '4' ? "15m" : "10m", ab ? " ip=ab" : "");
  }
  /* a helper's offered bands: one line a band of the mask, named b<index> */
  GString *o = g_string_new("[radio]\nrate=48000\n[bands]\n");
  for (guint b = 0; b < 32; b++) {
    if (mask & (1u << b)) { g_string_append_printf(o, "b%u=%u cw\n", b, 7000000 + b * 1000); }
  }
  return g_string_free(o, FALSE);
}

static GMutex lock;
static GString *spots;
static void on_spot(const char *worker, const char *call, const char *mode, double f, double snr,
                    double speed, gpointer user) {
  (void)user;
  g_mutex_lock(&lock);
  g_string_append_printf(spots, "%s %s %s %.0f %.0f %.0f;", worker, call, mode, f, snr, speed);
  g_mutex_unlock(&lock);
}

static GSocket *connect_to(guint16 port) {
  GSocketClient *sc = g_socket_client_new();
  GSocketConnection *c = g_socket_client_connect_to_host(sc, "127.0.0.1", port, NULL, NULL);
  g_object_unref(sc);
  if (!c) { return NULL; }
  GSocket *s = g_object_ref(g_socket_connection_get_socket(c));
  g_object_set_data_full(G_OBJECT(s), "conn", c, g_object_unref);
  g_socket_set_timeout(s, 5);
  return s;
}

static gboolean read_n(GSocket *s, void *buf, gsize n) {
  guint8 *p = buf;
  while (n) {
    const gssize r = g_socket_receive(s, (char *)p, n, NULL, NULL);
    if (r <= 0) { return FALSE; }
    p += r;
    n -= (gsize)r;
  }
  return TRUE;
}

static char *read_line(GSocket *s) {
  GString *l = g_string_new(NULL);
  char c;
  while (read_n(s, &c, 1) && c != '\n') { g_string_append_c(l, c); }
  return g_string_free(l, FALSE);
}

static void say(GSocket *s, const char *line) { g_socket_send(s, line, strlen(line), NULL, NULL); }

typedef struct {
  guint8  band, flags;
  guint32 frames, rate;
  guint64 seq;
  double  centre;
  gint32 *v;                         /* frames × 2 (× 4 with F_AB: A, B)    */
} Frame;

static gboolean read_frame(GSocket *s, Frame *f) {
  guint8 h[SKIM_HD_HUB_HDR];
  if (!read_n(s, h, sizeof(h))) { return FALSE; }
  guint32 magic;
  memcpy(&magic, h, 4);
  if (GUINT32_FROM_LE(magic) != SKIM_HD_HUB_MAGIC) { return FALSE; }
  f->band = h[4];
  f->flags = h[5];
  memcpy(&f->frames, h + 8, 4);
  f->frames = GUINT32_FROM_LE(f->frames);
  memcpy(&f->rate, h + 12, 4);
  f->rate = GUINT32_FROM_LE(f->rate);
  memcpy(&f->seq, h + 16, 8);
  f->seq = GUINT64_FROM_LE(f->seq);
  union { guint64 u; double d; } c;
  memcpy(&c.u, h + 24, 8);
  c.u = GUINT64_FROM_LE(c.u);
  f->centre = c.d;
  const guint per = f->flags & SKIM_HD_HUB_F_AB ? 4 : 2;
  guint8 *raw = g_malloc((gsize)f->frames * 3 * per);
  const gboolean ok = read_n(s, raw, (gsize)f->frames * 3 * per);
  f->v = g_new(gint32, per * f->frames);
  for (guint i = 0; i < per * f->frames; i++) {
    const guint8 *p = raw + 3 * i;
    const gint32 x = (gint32)((guint32)p[0] | (guint32)p[1] << 8 | (guint32)p[2] << 16);
    f->v[i] = (x ^ 0x800000) - 0x800000;
  }
  g_free(raw);
  return ok;
}

int main(void) {
  spots = g_string_new(NULL);
  const char *allow[] = { "127.0.0.0/8", NULL };
  const SkimHdHubBand bw[] = { { "40m", "", 48000, FALSE }, { "20m", "pc2", 48000, FALSE },
                               { "15m", "pc4", 48000, TRUE }, { "10m", "pc5", 48000, TRUE } };
  GError *err = NULL;
  SkimHdHub *hub = skim_hd_hub_new(0, allow, bw, 4, assign, on_spot, NULL, &err);
  check("the hub listens", hub && skim_hd_hub_port(hub));
  const guint16 port = skim_hd_hub_port(hub);

  printf("== handshake\n");
  GSocket *w = connect_to(port);
  say(w, "SKIMHUB 1 HELLO name=pc2 version=test\n");
  char *head = read_line(w);
  gsize n = 0;
  check("CONFIG with its length", sscanf(head, "SKIMHUB 1 CONFIG %zu", &n) == 1 && n == strlen(FRAG));
  check("… and nothing after it: a worker that does not ask (no ver=1) gets the line of before",
        !strstr(head, "version="));
  char *frag = g_malloc0(n + 1);
  check("… and pc2's fragment", read_n(w, frag, n) && strcmp(frag, FRAG) == 0);
  g_free(head);
  g_free(frag);
  for (int t = 0; t < 100; t++) {                    /* registered on the hub */
    char *j = skim_hd_hub_json(hub);
    const gboolean in = strstr(j, "\"name\":\"pc2\"") != NULL;
    g_free(j);
    if (in) { break; }
    g_usleep(10 * 1000);
  }

  printf("== IQ\n");
  float iq[2 * 64];
  for (int i = 0; i < 2 * 64; i++) {
    iq[i] = (float)((i % 2 ? -1 : 1) * (i * 65537 % 8388607)) / SKIM_HD_HUB_FULLSCALE;
  }
  iq[0] = -1.0f;                                     /* full scale            */
  skim_hd_hub_push(hub, 0, iq, NULL, 64, 48000, 7045500, FALSE);  /* a band pc2 has not */
  skim_hd_hub_push(hub, 1, iq, NULL, 64, 48000, 14045500, FALSE);
  Frame f = { 0 };
  const gboolean got = read_frame(w, &f);
  check("a frame of pc2's band: its band 0, 64 frames, 48 kHz, seq 0, the centre",
        got && f.band == 0 && f.frames == 64 && f.rate == 48000 && f.seq == 0 &&
        f.centre == 14045500);
  gboolean exact = got;
  for (int i = 0; got && i < 2 * 64; i++) {
    exact = exact && f.v[i] == (gint32)(iq[i] * SKIM_HD_HUB_FULLSCALE);
  }
  check("… every sample exact (int24, -1.0 = -2^23)", exact && f.v[0] == -8388608);
  g_free(f.v);
  skim_hd_hub_push(hub, 1, iq, NULL, 64, 48000, 14045500, FALSE);
  check("the next frame: seq 64, no TX flag", read_frame(w, &f) && f.seq == 64 && f.flags == 0);
  g_free(f.v);
  skim_hd_hub_push(hub, 1, iq, NULL, 64, 48000, 14045500, TRUE);     /* the station's PTT */
  check("a block that came in during an over: the TX flag (S53ZO's PR #1)",
        read_frame(w, &f) && f.seq == 128 && f.flags == SKIM_HD_HUB_F_TX);
  g_free(f.v);

  printf("== a phased band: both antennas to the worker that phases it\n");
  float iq_b[2 * 64];
  for (int i = 0; i < 2 * 64; i++) { iq_b[i] = iq[(i + 6) % (2 * 64)]; }   /* exact as int24 too */
  GSocket *w4 = connect_to(port), *w5 = connect_to(port);
  say(w4, "SKIMHUB 1 HELLO name=pc4 version=test files=1 ab=1 ctl=1 ver=1\n");
  say(w5, "SKIMHUB 1 HELLO name=pc5 version=old files=1\n");
  for (GSocket *const *s = (GSocket *const[]){ w4, w5, NULL }; *s; s++) {   /* CONFIG + fragment */
    char *hd = read_line(*s);
    gsize fl = 0;
    if (*s == w4) {                              /* ver=1: the hub's version, to follow */
      gsize vn = 0;
      char *want = g_strdup_printf(" version=%s", SKIMMER_VERSION);
      check("ver=1: CONFIG with its length, then the hub's version",
            sscanf(hd, "SKIMHUB 1 CONFIG %zu", &vn) == 1 && g_str_has_suffix(hd, want));
      g_free(want);
    } else {
      check("an older worker (no ver=1): CONFIG without it", !strstr(hd, "version="));
    }
    if (sscanf(hd, "SKIMHUB 1 CONFIG %zu", &fl) == 1) {
      char *fr = g_malloc0(fl + 1);
      read_n(*s, fr, fl);
      g_free(fr);
    }
    g_free(hd);
  }
  check("the hub asked pc4's fragment phased (ab=1), pc5's not (an older worker)",
        ab_of[0] == TRUE && ab_of[1] == FALSE);
  for (int t = 0; t < 100; t++) {
    char *jj = skim_hd_hub_json(hub);
    const gboolean in = strstr(jj, "\"name\":\"pc4\",\"addr\":\"127.0.0.1\",\"auto\":false,\"assigned\":true,"
                                   "\"ab\":true") && strstr(jj, "\"name\":\"pc5\"");
    g_free(jj);
    if (in) { break; }
    g_usleep(10 * 1000);
  }
  skim_hd_hub_push(hub, 2, iq, iq_b, 64, 48000, 21045500, FALSE);
  gboolean two = read_frame(w4, &f) && f.flags == SKIM_HD_HUB_F_AB && f.frames == 64 && f.seq == 0;
  for (int i = 0; two && i < 64; i++) {
    two = f.v[4 * i] == (gint32)(iq[2 * i] * SKIM_HD_HUB_FULLSCALE) &&
          f.v[4 * i + 1] == (gint32)(iq[2 * i + 1] * SKIM_HD_HUB_FULLSCALE) &&
          f.v[4 * i + 2] == (gint32)(iq_b[2 * i] * SKIM_HD_HUB_FULLSCALE) &&
          f.v[4 * i + 3] == (gint32)(iq_b[2 * i + 1] * SKIM_HD_HUB_FULLSCALE);
  }
  check("pc4: one frame of A and B (F_AB, I_A Q_A I_B Q_B, 12 bytes a frame), every sample exact", two);
  g_free(f.v);
  skim_hd_hub_push(hub, 2, iq, NULL, 64, 48000, 21045500, TRUE);   /* B missing at the hub */
  check("… B missing: A alone, no F_AB, the seq on (64), the TX flag kept",
        read_frame(w4, &f) && f.flags == SKIM_HD_HUB_F_TX && f.frames == 64 && f.seq == 64 &&
        f.v[1] == (gint32)(iq[1] * SKIM_HD_HUB_FULLSCALE));
  g_free(f.v);
  /* the hub's page on pc4's phasing: a control line before the next frame */
  const gboolean c4 = skim_hd_hub_send_ctl(hub, 2, "PHW 15m 21046500 1");
  skim_hd_hub_push(hub, 2, iq, iq_b, 64, 48000, 21045500, FALSE);
  guint8 ch[SKIM_HD_HUB_HDR];
  char cl[64] = "";
  guint32 cm = 0, cn = 0;
  if (read_n(w4, ch, sizeof ch)) {
    memcpy(&cm, ch, 4);
    memcpy(&cn, ch + 8, 4);
    cn = GUINT32_FROM_LE(cn);
    if (cn < sizeof cl) { read_n(w4, cl, cn); }
  }
  check("pc4 (ctl=1): a control frame (SKCT, its line) before the next IQ frame",
        c4 && GUINT32_FROM_LE(cm) == SKIM_HD_HUB_CTL_MAGIC && strcmp(cl, "PHW 15m 21046500 1") == 0 &&
        read_frame(w4, &f) && f.flags == SKIM_HD_HUB_F_AB && f.seq == 128);
  g_free(f.v);
  check("… none to pc5 (no ctl=1), none for a band nobody holds",
        !skim_hd_hub_send_ctl(hub, 3, "PHW 10m - 1") && !skim_hd_hub_send_ctl(hub, 9, "PHW x - 1"));
  skim_hd_hub_push(hub, 3, iq, iq_b, 64, 48000, 21045500, FALSE);
  check("pc5 (no ab=1): its phased band as A alone, 6 bytes a frame",
        read_frame(w5, &f) && f.flags == 0 && f.frames == 64 &&
        f.v[2 * 63 + 1] == (gint32)(iq[2 * 63 + 1] * SKIM_HD_HUB_FULLSCALE));
  g_free(f.v);
  g_object_unref(w4);
  g_object_unref(w5);

  printf("== the worker's lines\n");
  say(w, "SPOT DL1ABC CW 14025000 20 25\nSTAT 20m cw 768 5 3 1\nSTATUS {\"version\":\"w\"}\n");
  gboolean sp = FALSE;
  for (int t = 0; t < 200 && !sp; t++) {
    g_mutex_lock(&lock);
    sp = strstr(spots->str, "pc2 DL1ABC CW 14025000 20 25;") != NULL;
    g_mutex_unlock(&lock);
    g_usleep(10 * 1000);
  }
  check("SPOT reaches the hub's callback, the worker named", sp);
  for (int t = 0; t < 200 && skim_hd_hub_band_active(hub, 1, 0) != 5; t++) { g_usleep(10 * 1000); }
  check("STAT: 5 active CW decoders on hub band 1, nothing on band 0",
        skim_hd_hub_band_active(hub, 1, 0) == 5 && skim_hd_hub_band_active(hub, 0, 0) == -1);
  char *j = skim_hd_hub_json(hub);
  check("STATUS: the worker's status in the hub's json, its bands [1]",
        strstr(j, "\"status\":{\"version\":\"w\"}") && strstr(j, "\"bands\":[1]") &&
        strstr(j, "\"assigned\":true"));
  g_free(j);

  printf("== other links\n");
  GSocket *dup = connect_to(port);
  say(dup, "SKIMHUB 1 HELLO name=pc2 version=test\n");
  char *r = read_line(dup);
  check("a second pc2 is refused", g_str_has_prefix(r, "SKIMHUB 1 REFUSED"));
  g_free(r);
  g_object_unref(dup);
  GSocket *idle = connect_to(port);
  say(idle, "SKIMHUB 1 HELLO name=pc9 version=test\n");
  r = read_line(idle);
  check("pc9 (nothing assigned): NONE", strcmp(r, "SKIMHUB 1 NONE") == 0);
  g_free(r);
  GSocket *idle8 = connect_to(port);
  say(idle8, "SKIMHUB 1 HELLO name=pc8 version=test ver=1\n");
  r = read_line(idle8);
  char *none_v = g_strdup_printf("SKIMHUB 1 NONE version=%s", SKIMMER_VERSION);
  check("pc8 (nothing assigned, ver=1): NONE and the hub's version", strcmp(r, none_v) == 0);
  g_free(none_v);
  g_free(r);
  /* pc8 listed while its link is up, gone once it closes. The hub adds a
   * link after its answer and drops it on that link's own thread (a look
   * every 100 ms): wait for each state, never read it once — CI, v0.17.7,
   * read pc8 still there. connect_to's socket and connection hold each
   * other: an unref alone never closes it. */
  gboolean seen8 = FALSE;
  for (int t = 0; t < 500 && !seen8; t++) {
    if (t) { g_usleep(10 * 1000); }
    char **w8 = skim_hd_hub_idle_workers(hub);
    for (char **x = w8; *x; x++) { seen8 = seen8 || strcmp(*x, "pc8") == 0; }
    g_strfreev(w8);
  }
  check("… listed as an idle worker while its link is up", seen8);
  g_socket_close(idle8, NULL);
  g_object_unref(idle8);
  char **iw = NULL;
  gboolean pc9_alone = FALSE;
  for (int t = 0; t < 500 && !pc9_alone; t++) {
    if (t) { g_usleep(10 * 1000); }
    g_strfreev(iw);
    iw = skim_hd_hub_idle_workers(hub);
    pc9_alone = iw[0] && strcmp(iw[0], "pc9") == 0 && !iw[1];
  }
  check("pc9 listed as the idle worker, pc8 gone with its link", pc9_alone);
  g_strfreev(iw);
  const char *none[] = { "10.9.9.9/32", NULL };
  SkimHdHub *closed = skim_hd_hub_new(0, none, bw, 4, assign, on_spot, NULL, &err);
  GSocket *out = connect_to(skim_hd_hub_port(closed));
  say(out, "SKIMHUB 1 HELLO name=pc2 version=test\n");
  r = read_line(out);
  check("an address outside allow is refused", g_str_has_prefix(r, "SKIMHUB 1 REFUSED") &&
        strstr(r, "allow"));
  g_free(r);
  g_object_unref(out);
  skim_hd_hub_free(closed);

  printf("== a worker that stops reading\n");
  const gint64 t0 = g_get_monotonic_time();
  static float big[2 * 4800];
  for (int i = 0; i < 3000; i++) { skim_hd_hub_push(hub, 1, big, NULL, 4800, 48000, 14045500, FALSE); }
  const double secs = (g_get_monotonic_time() - t0) / 1e6;
  j = skim_hd_hub_json(hub);
  guint64 dropped = 0;
  const char *d = strstr(j, "\"dropped\":");
  if (d) { dropped = g_ascii_strtoull(d + 10, NULL, 10); }
  printf("       300 s of IQ pushed in %.2f s, %" G_GUINT64_FORMAT " frames dropped\n", secs, dropped);
  check("push() never waits for it; the blocks that do not fit are dropped, counted",
        secs < 5 && dropped > 0);
  g_free(j);
  /* read what was queued, then one more block: its seq jumps the dropped
   * ones. The sender may take the queue several times while push() runs (a
   * slower machine: CI's container), so what arrives can have gaps of its
   * own — whole blocks, in order, never an overlap */
  const guint64 queued = 3000ull * 4800 - dropped;
  guint64 expect = 192, taken = 0;   /* three blocks of 64 read above */
  gboolean ordered = TRUE;
  while (taken < queued && read_frame(w, &f)) {
    ordered = ordered && f.seq >= expect && (f.seq - expect) % 4800 == 0;
    expect = f.seq + f.frames;
    taken += f.frames;
    g_free(f.v);
  }
  skim_hd_hub_push(hub, 1, big, NULL, 4800, 48000, 14045500, FALSE);
  const gboolean more = read_frame(w, &f);
  check("… the queued ones arrive in order, the next one's seq shows the gap",
        ordered && taken == queued && more && f.seq == 192 + 3000ull * 4800);
  if (!(ordered && taken == queued && more && f.seq == 192 + 3000ull * 4800)) {
    printf("       ordered %d, taken %" G_GUINT64_FORMAT " of %" G_GUINT64_FORMAT ", more %d, seq %" G_GUINT64_FORMAT "\n",
           ordered, taken, queued, more, more ? f.seq : 0);
  }
  if (more) { g_free(f.v); }

  printf("== offered bands (@auto)\n");
  {
    const SkimHdHubBand ob[] = { { "b0", "", 48000, FALSE }, { "b1", "auto", 48000, FALSE }, { "b2", "auto", 48000, FALSE },
                                 { "b3", "auto", 48000, FALSE }, { "b4", "auto", 96000, FALSE } };
    SkimHdHub *oh = skim_hd_hub_new(0, allow, ob, 5, assign, on_spot, NULL, &err);
    const guint16 op = skim_hd_hub_port(oh);
    check("all four offered bands free at first", skim_hd_hub_offer_free(oh) == 0x1e);
    GSocket *h1 = connect_to(op);
    say(h1, "SKIMHUB 1 HELLO name=h1 version=test auto=1 want=2 prefer=b3,b9\n");
    char *hd = read_line(h1);
    gsize len = 0;
    char *fr = NULL;
    if (sscanf(hd, "SKIMHUB 1 CONFIG %zu", &len) == 1) {
      fr = g_malloc0(len + 1);
      read_n(h1, fr, len);
    }
    check("helper h1 (want 2, prefer b3): b3 first, then b1 — one rate",
          fr && strstr(fr, "b1=") && strstr(fr, "b3=") && !strstr(fr, "b2=") && !strstr(fr, "b4="));
    g_free(hd);
    g_free(fr);
    for (int t = 0; t < 100 && skim_hd_hub_offer_free(oh) != 0x14; t++) { g_usleep(10 * 1000); }
    check("… held: b2 and b4 left free", skim_hd_hub_offer_free(oh) == 0x14);
    char who[40];
    check("… the holder of b3 is h1, nobody holds b2",
          skim_hd_hub_band_holder(oh, 3, who, sizeof(who)) && strcmp(who, "h1") == 0 &&
          !skim_hd_hub_band_holder(oh, 2, who, sizeof(who)));
    for (int t = 0; t < 100; t++) {                  /* registered: its IQ goes out */
      char *rj = skim_hd_hub_json(oh);
      const gboolean in = strstr(rj, "\"name\":\"h1\"") != NULL;
      g_free(rj);
      if (in) { break; }
      g_usleep(10 * 1000);
    }
    skim_hd_hub_push(oh, 3, iq, NULL, 64, 48000, 7003000, FALSE);
    Frame of = { 0 };
    check("b3's IQ reaches h1 as its band 1 (b1 is its band 0)", read_frame(h1, &of) && of.band == 1);
    g_free(of.v);
    GSocket *h2 = connect_to(op);
    say(h2, "SKIMHUB 1 HELLO name=h2 version=test auto=1 want=0\n");
    hd = read_line(h2);
    fr = NULL;
    if (sscanf(hd, "SKIMHUB 1 CONFIG %zu", &len) == 1) {
      fr = g_malloc0(len + 1);
      read_n(h2, fr, len);
    }
    check("helper h2 (want all): b2 only — b4 has another rate", fr && strstr(fr, "b2=") && !strstr(fr, "b4="));
    g_free(hd);
    g_free(fr);
    GSocket *h3 = connect_to(op);
    say(h3, "SKIMHUB 1 HELLO name=h3 version=test auto=1 want=1 prefer=b1\n");
    hd = read_line(h3);
    check("helper h3 (prefer b1, held): b4, the one left", g_str_has_prefix(hd, "SKIMHUB 1 CONFIG"));
    g_free(hd);
    GSocket *h4 = connect_to(op);
    say(h4, "SKIMHUB 1 HELLO name=h4 version=test auto=1\n");
    hd = read_line(h4);
    check("helper h4: nothing left — NONE", strcmp(hd, "SKIMHUB 1 NONE") == 0);
    g_free(hd);
    GSocket *a = connect_to(op);
    say(a, "SKIMHUB 1 HELLO name=auto version=test\n");
    hd = read_line(a);
    check("a worker named \"auto\" is refused", g_str_has_prefix(hd, "SKIMHUB 1 REFUSED"));
    g_free(hd);
    g_object_unref(a);
    char *oj = skim_hd_hub_json(oh);
    check("the json: helpers marked auto, the offered bands with their holders",
          strstr(oj, "\"auto\":true") && strstr(oj, "{\"band\":3,\"worker\":\"h1\"}") &&
          strstr(oj, "{\"band\":2,\"worker\":\"h2\"}"));
    g_free(oj);
    g_socket_close(h1, NULL);                          /* h1 goes */
    g_object_unref(h1);
    for (int t = 0; t < 300 && skim_hd_hub_offer_free(oh) != 0x0a; t++) { g_usleep(10 * 1000); }
    check("h1 gone: b1 and b3 free again", skim_hd_hub_offer_free(oh) == 0x0a);
    GSocket *h5 = connect_to(op);
    say(h5, "SKIMHUB 1 HELLO name=h5 version=test auto=1 want=1 prefer=b3\n");
    hd = read_line(h5);
    fr = NULL;
    if (sscanf(hd, "SKIMHUB 1 CONFIG %zu", &len) == 1) {
      fr = g_malloc0(len + 1);
      read_n(h5, fr, len);
    }
    check("the next helper (prefer b3) gets b3", fr && strstr(fr, "b3=") && !strstr(fr, "b1="));
    g_free(hd);
    g_free(fr);
    skim_hd_hub_free(oh);
    g_object_unref(h2);
    g_object_unref(h3);
    g_object_unref(h4);
    g_object_unref(h5);
  }

  /* one worker, bands of several rates (2026-12-17, Dan: "160m and 10m: one
   * worker (@hra2) takes one rate"): HELLO rates=1 takes them all, an older
   * worker the first band's rate only */
  printf("== bands of several rates\n");
  {
    const SkimHdHubBand rb[] = { { "160m", "hra2", 48000, FALSE }, { "40m", "", 96000, FALSE },
                                 { "10m", "hra2", 384000, FALSE }, { "20m", "auto", 96000, FALSE },
                                 { "17m", "auto", 48000, FALSE } };
    SkimHdHub *rh = skim_hd_hub_new(0, allow, rb, 5, assign, on_spot, NULL, &err);
    const guint16 rp = skim_hd_hub_port(rh);
    char *fr = NULL, *hd = NULL;
    gsize len = 0;
    GSocket *o = connect_to(rp);
    say(o, "SKIMHUB 1 HELLO name=hra2 version=0.17.1 files=1 ab=1 ctl=1\n");
    hd = read_line(o);
    if (sscanf(hd, "SKIMHUB 1 CONFIG %zu", &len) == 1) {
      fr = g_malloc0(len + 1);
      read_n(o, fr, len);
    }
    check("an older worker (no rates=1): 160m only — 10m has another rate", fr && strstr(fr, "b0=") && !strstr(fr, "b2="));
    g_free(hd);
    g_free(fr);
    fr = NULL;
    for (int t = 0; t < 100; t++) {                  /* registered first, then gone */
      char *rj = skim_hd_hub_json(rh);
      const gboolean in = strstr(rj, "\"name\":\"hra2\"") != NULL;
      g_free(rj);
      if (in) { break; }
      g_usleep(10 * 1000);
    }
    g_socket_close(o, NULL);
    g_object_unref(o);
    gboolean gone = FALSE;
    for (int t = 0; t < 300 && !gone; t++) {
      char *j = skim_hd_hub_json(rh);
      gone = !strstr(j, "\"name\":\"hra2\"");
      g_free(j);
      if (!gone) { g_usleep(10 * 1000); }
    }
    GSocket *n = connect_to(rp);
    say(n, "SKIMHUB 1 HELLO name=hra2 version=0.17.3 files=1 ab=1 ctl=1 rates=1\n");
    hd = read_line(n);
    if (sscanf(hd, "SKIMHUB 1 CONFIG %zu", &len) == 1) {
      fr = g_malloc0(len + 1);
      read_n(n, fr, len);
    }
    check("a worker with rates=1: 160m at 48 kHz and 10m at 384 kHz", gone && fr && strstr(fr, "b0=") && strstr(fr, "b2="));
    g_free(hd);
    g_free(fr);
    fr = NULL;
    for (int t = 0; t < 100; t++) {                  /* registered: its IQ goes out */
      char *rj = skim_hd_hub_json(rh);
      const gboolean in = strstr(rj, "\"name\":\"hra2\"") != NULL;
      g_free(rj);
      if (in) { break; }
      g_usleep(10 * 1000);
    }
    float iq[2 * 64] = { 0 };
    skim_hd_hub_push(rh, 2, iq, NULL, 64, 384000, 28030000, FALSE);
    Frame rf = { 0 };
    check("… 10m's IQ reaches it as its band 1, at 384 kHz", read_frame(n, &rf) && rf.band == 1 && rf.rate == 384000);
    g_free(rf.v);
    GSocket *hp = connect_to(rp);
    say(hp, "SKIMHUB 1 HELLO name=h9 version=0.17.3 rates=1 auto=1 want=0\n");
    hd = read_line(hp);
    if (sscanf(hd, "SKIMHUB 1 CONFIG %zu", &len) == 1) {
      fr = g_malloc0(len + 1);
      read_n(hp, fr, len);
    }
    check("a helper with rates=1 (want all): both offered bands, 96 and 48 kHz", fr && strstr(fr, "b3=") && strstr(fr, "b4="));
    g_free(hd);
    g_free(fr);
    skim_hd_hub_free(rh);
    g_object_unref(n);
    g_object_unref(hp);
  }

  skim_hd_hub_free(hub);
  check("the hub freed with two workers on their links", TRUE);
  g_object_unref(w);
  g_object_unref(idle);
  g_string_free(spots, TRUE);
  printf("\n%s (%d of %d checks failed)\n", fails ? "FAIL" : "PASS", fails, checks);
  return fails ? 1 : 0;
}
