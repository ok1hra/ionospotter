/* jtty_test.c — the jtty gate: WSJT-X's own modulator (ionospotter-sjtty) makes a
 * JTTY transmission, it goes up into a band's IQ (96 kHz, the dial 20 kHz
 * above the centre, as USB), through digi_rx's stream and ionospotter-jttyd, and
 * the sender comes back as a spot at the dial + its audio frequency. Also the
 * helper's line and the sender's patterns.
 *
 *   ionospotter-jtty-test <ionospotter-jttyd> <ionospotter-sjtty>
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "headless/jtty.h"
#include "test_tmp.h"

static int fails;
static void check(const char *what, gboolean ok) {
  g_print("  %s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) { fails++; }
}

static char got_call[20];
static double got_hz;
static gboolean got_cq;
static int got_n;
static void on_spot(const char *call, double freq_hz, int snr_db, gboolean cq, const char *band, gint64 t,
                    const char *msg, gpointer user) {
  (void)snr_db; (void)band; (void)t; (void)user; (void)msg;
  g_strlcpy(got_call, call, sizeof got_call);
  got_hz = freq_hz;
  got_cq = cq;
  got_n++;
}

/* The spots of a fake helper's lines: a script that prints them and reads its
 * stdin to the end, as ionospotter-jttyd does — what becomes a spot, without
 * the modulator and the decoder. */
static char spots_seen[256];
static void on_spot_list(const char *call, double freq_hz, int snr_db, gboolean cq, const char *band, gint64 t,
                         const char *msg, gpointer user) {
  (void)freq_hz; (void)snr_db; (void)cq; (void)band; (void)t; (void)msg; (void)user;
  g_strlcat(spots_seen, call, sizeof spots_seen);
  g_strlcat(spots_seen, " ", sizeof spots_seen);
}
static char *fake_msgs;                               /* merged: the page's messages */
static void fake_run_m(const char *dir, const char *lines, const char *known_dir, gboolean merged) {
  char *sh = g_build_filename(dir, "fake-jttyd", NULL);
  char *body = g_strdup_printf("#!/bin/sh\nprintf '%s'\ncat >/dev/null\n", lines);
  g_file_set_contents(sh, body, -1, NULL);
  g_chmod(sh, 0755);
  const double rate = 96000, centre = 14070000;
  const char *names[] = { "20m" };
  const double centres[] = { centre }, rates[] = { rate };
  const gboolean on[] = { TRUE };
  const gboolean mg[] = { merged };
  SkimHdJttyConfig cfg = { .band_on = on, .decoder = sh, .dir = known_dir, .band_merged = mg, .spot = on_spot_list };
  spots_seen[0] = 0;
  SkimHdJtty *j = skim_hd_jtty_new(&cfg, 1, names, centres, rates);
  float *iq = g_new0(float, 2 * 960);
  gint64 t_us = g_get_real_time();
  for (guint i = 0; i < 200; i++) {                   /* 2 s of silence: the helpers start */
    t_us += 10000;
    skim_hd_jtty_push_at(j, 0, iq, 960, t_us);
    if (merged) {
      skim_hd_jtty_push_div(j, 0, SKIM_JTTY_SRC_A, iq, 960, t_us);
      skim_hd_jtty_push_div(j, 0, SKIM_JTTY_SRC_B, iq, 960, t_us);
    }
  }
  if (merged) {                                       /* the three helpers' lines read */
    g_free(fake_msgs);
    fake_msgs = NULL;
    for (guint w = 0; w < 100; w++) {
      g_free(fake_msgs);
      fake_msgs = skim_hd_jtty_messages_json(j, 0, 0);
      guint n = 0;
      for (const char *p = fake_msgs; (p = strstr(p, "\"src\":\"SAB\"")); p++) { n++; }
      if (n >= 4) { break; }
      g_usleep(50000);
    }
  }
  skim_hd_jtty_free(j);
  g_free(iq);
  g_unlink(sh);
  g_free(sh);
  g_free(body);
}
static void fake_run(const char *dir, const char *lines, const char *known_dir) {
  fake_run_m(dir, lines, known_dir, FALSE);
}
/* The cluster: a worker's helper lines up its link into a hub's remote dial
 * — the same spots as the worker's own would be. */
static GMutex tap_lock;
static void on_tap(const SkimHdJttyTap *t, gpointer user) {
  g_mutex_lock(&tap_lock);
  g_ptr_array_add(user, skim_hd_jtty_tap_line(t));
  g_mutex_unlock(&tap_lock);
}
static void cluster(const char *dir) {
  char *sh = g_build_filename(dir, "fake-jttyd", NULL);
  g_file_set_contents(sh, "#!/bin/sh\nprintf '"
                          "U 1 1 1500.0 -17 0.500 0.500 TU KA1ABC CQ\\n"
                          "U 2 0 1400.0 -10 10.000 11.888 EI5DS DE OK7P\\n"
                          "U 2 1 1400.0 -10 10.000 13.776 EI5DS DE OK7PM\\n"
                          "U 3 1 1500.0 -17 20.000 20.000 TU KA1ABC CQ\\n"
                          "U 4 1 1600.0 -17 30.000 30.000 CQ ZZ9ZZW CQ\\n'\ncat >/dev/null\n", -1, NULL);
  g_chmod(sh, 0755);
  const char *names[] = { "20m" };
  const double centres[] = { 14070000 }, rates[] = { 96000 };
  const gboolean on[] = { TRUE }, remote[] = { TRUE };
  GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
  /* the worker: its own spots not wanted (it sends them as lines) */
  SkimHdJttyConfig wc = { .band_on = on, .decoder = sh, .tap = on_tap, .user = lines };
  SkimHdJtty *w = skim_hd_jtty_new(&wc, 1, names, centres, rates);
  SkimHdJttyConfig hc = { .band_on = on, .decoder = sh, .spot = on_spot_list, .band_remote = remote };
  SkimHdJtty *hub = skim_hd_jtty_new(&hc, 1, names, centres, rates);
  check("cluster: the hub keeps the worker's dial", skim_hd_jtty_band_used(hub, 0));
  float *iq = g_new0(float, 2 * 960);
  gint64 t_us = g_get_real_time();
  for (guint i = 0; i < 200; i++) {
    t_us += 10000;
    skim_hd_jtty_push_at(w, 0, iq, 960, t_us);
    skim_hd_jtty_push_at(hub, 0, iq, 960, t_us);      /* a remote dial: no helper, nothing */
  }
  skim_hd_jtty_free(w);                                /* its helper's lines all read */
  spots_seen[0] = 0;
  guint took = 0;
  for (guint i = 0; i < lines->len; i++) {
    const char *l = lines->pdata[i];
    took += g_str_has_prefix(l, "JTTYX ") && skim_hd_jtty_inject_line(hub, l + 6);
  }
  g_print("  cluster: %u lines, e.g. %s  hub spots \"%s\"\n", lines->len, lines->len ? (char *)lines->pdata[0] : "-\n",
          spots_seen);
  check("cluster: every line of the worker's helper taken by the hub", lines->len == 5 && took == 5);
  check("cluster: the hub spots as the worker would (KA1ABC confirmed by its second message, OK7PM whole)",
        strcmp(spots_seen, "OK7PM KA1ABC ") == 0);
  char *m = skim_hd_jtty_messages_json(hub, 0, 0);
  guint nmsg = 0;
  for (const char *p = m; (p = strstr(p, "\"id\":")); p++) { nmsg++; }
  check("cluster: the hub's palette has the four messages", nmsg == 4);
  g_free(m);
  /* the worker started again: its run 1 once more, a new origin — no old id met */
  check("cluster: a worker's new start is a new run on the hub",
        skim_hd_jtty_inject_line(hub, "14090000.0 0 1 1000\tU 1 1 1500.0 -17 0.500 0.500 TU KB1XYZ CQ"));
  m = skim_hd_jtty_messages_json(hub, 0, 0);
  nmsg = 0;
  for (const char *p = m; (p = strstr(p, "\"id\":")); p++) { nmsg++; }
  check("… its message beside the old ones, not over the first", nmsg == 5 && strstr(m, "KA1ABC") && strstr(m, "KB1XYZ"));
  g_free(m);
  check("cluster: a line of no dial or no helper line is refused",
        !skim_hd_jtty_inject_line(hub, "7078000.0 0 1 1000\tU 1 1 1500.0 -17 0.500 0.500 X") &&
        !skim_hd_jtty_inject_line(hub, "14090000.0 0 1 1000\tjunk"));
  skim_hd_jtty_free(hub);
  g_free(iq);
  g_ptr_array_unref(lines);
  g_unlink(sh);
  g_free(sh);
}

static gint by_str(gconstpointer a, gconstpointer b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* The cluster, a band merged: the worker's three helpers' lines (the same
 * transmissions on each) up the link into the hub's three remote slots of the
 * dial — a transmission once there too, from all three; the minutes counted
 * from what went to the worker. */
static void cluster_merged(const char *dir) {
  char *sh = g_build_filename(dir, "fake-jttyd-m", NULL);
  g_file_set_contents(sh, "#!/bin/sh\nprintf '"
                          "U 1 1 1500.0 -17 0.500 0.500 TU KA1ABC CQ\\n"
                          "U 2 1 1400.0 -10 10.000 13.776 EI5DS DE OK7PM\\n"
                          "U 3 1 1500.0 -17 20.000 20.000 TU KA1ABC CQ\\n"
                          "U 4 1 1600.0 -17 30.000 30.000 CQ ZZ9ZZW CQ\\n'\ncat >/dev/null\n", -1, NULL);
  g_chmod(sh, 0755);
  const char *names[] = { "20m" };
  const double centres[] = { 14070000 }, rates[] = { 96000 };
  const gboolean on[] = { TRUE }, remote[] = { TRUE }, mg[] = { TRUE };
  GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
  SkimHdJttyConfig wc = { .band_on = on, .decoder = sh, .band_merged = mg, .tap = on_tap, .user = lines };
  SkimHdJtty *w = skim_hd_jtty_new(&wc, 1, names, centres, rates);
  SkimHdJttyConfig hc = { .band_on = on, .decoder = sh, .band_merged = mg, .spot = on_spot_list,
                          .band_remote = remote };
  SkimHdJtty *hub = skim_hd_jtty_new(&hc, 1, names, centres, rates);
  check("cluster merged: the hub's remote dial merges", skim_hd_jtty_band_merged(hub, 0));
  float *iq = g_new0(float, 2 * 960);
  gint64 t_us = g_get_real_time();
  for (guint i = 0; i < 200; i++) {
    t_us += 10000;
    skim_hd_jtty_push_at(w, 0, iq, 960, t_us);
    skim_hd_jtty_push_div(w, 0, SKIM_JTTY_SRC_A, iq, 960, t_us);
    skim_hd_jtty_push_div(w, 0, SKIM_JTTY_SRC_B, iq, 960, t_us);
  }
  for (guint k = 0; k < 100; k++) {                    /* the three helpers' lines read */
    g_mutex_lock(&tap_lock);
    const guint n = lines->len;
    g_mutex_unlock(&tap_lock);
    if (n >= 12) { break; }
    g_usleep(50000);
  }
  skim_hd_jtty_free(w);
  spots_seen[0] = 0;
  guint took = 0, srcs = 0;
  for (guint i = 0; i < lines->len; i++) {
    const char *l = lines->pdata[i];
    guint src = 9;
    if (sscanf(l, "JTTYX %*s %u", &src) == 1 && src < 3) { srcs |= 1u << src; }
    took += g_str_has_prefix(l, "JTTYX ") && skim_hd_jtty_inject_line(hub, l + 6);
  }
  skim_hd_jtty_remote_took(hub, 0, 96000 * 60);        /* a minute of both antennas went to it */
  char **sv = g_strsplit(g_strstrip(spots_seen), " ", -1);
  qsort(sv, g_strv_length(sv), sizeof *sv, (int (*)(const void *, const void *))by_str);
  char *sorted = g_strjoinv(" ", sv);
  g_strfreev(sv);
  char *m = skim_hd_jtty_messages_json(hub, 0, 0), *st = skim_hd_jtty_status_json(hub);
  guint nmsg = 0, nsab = 0;
  for (const char *p = m; (p = strstr(p, "\"id\":")); p++) { nmsg++; }
  for (const char *p = m; (p = strstr(p, "\"src\":\"SAB\"")); p++) { nsab++; }
  g_print("  cluster merged: %u lines, spots \"%s\", %u messages, %u from all three\n  hub: %s\n", lines->len, sorted,
          nmsg, nsab, st);
  check("cluster merged: the three streams' lines all taken", lines->len == 12 && took == 12 && srcs == 7);
  check("cluster merged: on the hub each transmission once (all three), each call spotted once, ZZ9ZZW not",
        strcmp(sorted, "KA1ABC OK7PM") == 0 && nmsg == 4 && nsab == 4);
  check("cluster merged: the hub's status — merged, the minute the worker decoded both antennas",
        strstr(st, "\"div\":{\"mode\":\"merged\",\"cycles\":1,") != NULL);
  g_free(m);
  g_free(st);
  g_free(sorted);
  skim_hd_jtty_free(hub);
  g_free(iq);
  g_ptr_array_unref(lines);
  g_unlink(sh);
  g_free(sh);
}
static void fake_decoder(const char *argv0) {
  (void)argv0;
  char *dir = skim_test_tmpdir("jtty-fake-XXXXXX", NULL);
  /* 1: one frame, a call nobody knows — held; 2: growing "… DE OK7P", then
   * complete OK7PM over three frames; 3: the same one-frame call in another
   * message — confirmed; 4: one more unknown one-frame call — held; 5: an
   * expired message ending inside a word */
  fake_run(dir,
           "U 1 1 1500.0 -17 0.500 0.500 TU KA1ABC CQ\\n"
           "U 2 0 1400.0 -10 10.000 11.888 EI5DS DE OK7P\\n"
           "U 2 1 1400.0 -10 10.000 13.776 EI5DS DE OK7PM\\n"
           "U 3 1 1500.0 -17 20.000 20.000 TU KA1ABC CQ\\n"
           "U 4 1 1600.0 -17 30.000 30.000 CQ ZZ9ZZW CQ\\n"
           "U 5 2 1700.0 -12 40.000 43.776 CQ CQ DE G4BT\\n", dir);
  g_print("  fake helper: spots \"%s\"\n", spots_seen);
  check("one frame: held until its call comes again; growing: the whole call; expired: not its last word",
        strcmp(spots_seen, "OK7PM KA1ABC ") == 0);
  char *kp = g_build_filename(dir, "jtty-known.tsv", NULL), *kt = NULL;
  g_file_get_contents(kp, &kt, NULL, NULL);
  check("the calls confirmed kept in jtty-known.tsv", kt && strstr(kt, "OK7PM\t") && strstr(kt, "KA1ABC\t") &&
                                                       !strstr(kt, "ZZ9ZZW") && !strstr(kt, "G4BT"));
  /* a later run: a one-frame message of a call confirmed before is a spot at once */
  fake_run(dir, "U 1 1 1500.0 -17 0.500 0.500 TU KA1ABC CQ\\nU 2 1 1500.0 -17 5.000 5.000 TU ZZ9ZZW CQ\\n", dir);
  check("a call confirmed before (jtty-known.tsv): its one frame spotted; an unknown one not",
        strcmp(spots_seen, "KA1ABC ") == 0);
  /* merged: the same lines on the combination's, A's and B's helper — a
   * transmission once on the page, a call spotted once, and the same frame
   * on three streams confirms nothing (ZZ9ZZW) */
  g_unlink(kp);
  fake_run_m(dir,
             "U 1 1 1500.0 -17 0.500 0.500 TU KA1ABC CQ\\n"
             "U 2 1 1400.0 -10 10.000 13.776 EI5DS DE OK7PM\\n"
             "U 3 1 1500.0 -17 20.000 20.000 TU KA1ABC CQ\\n"
             "U 4 1 1600.0 -17 30.000 30.000 CQ ZZ9ZZW CQ\\n", dir, TRUE);
  char **sv = g_strsplit(g_strstrip(spots_seen), " ", -1);
  qsort(sv, g_strv_length(sv), sizeof *sv, (int (*)(const void *, const void *))by_str);
  char *sorted = g_strjoinv(" ", sv);
  g_strfreev(sv);
  guint nmsg = 0, nsab = 0;
  for (const char *p = fake_msgs; p && (p = strstr(p, "\"id\":")); p++) { nmsg++; }
  for (const char *p = fake_msgs; p && (p = strstr(p, "\"src\":\"SAB\"")); p++) { nsab++; }
  g_print("  merged: spots \"%s\", %u messages, %u from all three\n", sorted, nmsg, nsab);
  check("merged: each transmission once (all three streams), each call spotted once, one frame thrice confirms nothing",
        strcmp(sorted, "KA1ABC OK7PM") == 0 && nmsg == 4 && nsab == 4);
  g_free(sorted);
  g_clear_pointer(&fake_msgs, g_free);
  g_unlink(kp);
  cluster(dir);
  cluster_merged(dir);
  g_rmdir(dir);
  g_free(kt);
  g_free(kp);
  g_free(dir);
}

/* a transmission — WSJT-X's sjtty, at f0 Hz, -10 dB in 2500 Hz — as a 20 m
 * band's IQ through the dial's DSP and the decoder; its spots in got_* */
static gboolean on_air(const char *jttyd, const char *sjtty, const char *msg, int f0) {
  got_n = 0;
  got_call[0] = 0;
  char *dir = skim_test_tmpdir("jtty-gate-XXXXXX", NULL);
  char *sj = g_canonicalize_filename(sjtty, NULL), *jd = g_canonicalize_filename(jttyd, NULL);
  char *cmd = g_strdup_printf("cd '%s' && '%s' '%s' %d 0.5 0.0 1 384 1 -10 >/dev/null 2>&1", dir, sj, msg, f0);
  const int rc = system(cmd);
  g_free(cmd);
  char *wav = g_build_filename(dir, "000000_000001.wav", NULL), *data = NULL;
  gsize len = 0;
  const gboolean made = rc == 0 && g_file_get_contents(wav, &data, &len, NULL) && len > 44;
  if (!made) {
    g_print("  sjtty made no WAV\n");
  } else {
    const gint16 *a = (const gint16 *)(data + 44);
    const guint na = (guint)((len - 44) / 2);

    /* up into the IQ: 12 → 96 kHz (linear), then 20 kHz above the centre */
    const double rate = 96000, centre = 14070000, dial = 14090000, off = dial - centre;
    const char *names[] = { "20m" };
    const double centres[] = { centre }, rates[] = { rate };
    const gboolean on[] = { TRUE };
    SkimHdJttyConfig cfg = { .band_on = on, .decoder = jd, .spot = on_spot };
    SkimHdJtty *j = skim_hd_jtty_new(&cfg, 1, names, centres, rates);
    check("the band holds its dial", skim_hd_jtty_band_used(j, 0));
    const guint blk = 960;                              /* 10 ms */
    float *iq = g_new(float, 2 * blk);
    const guint total = na * 8 + (guint)(10 * rate);     /* 10 s of silence after it */
    gint64 t_us = g_get_real_time();
    double ph = 0;
    const double dph = 2 * G_PI * off / rate;
    for (guint i0 = 0; i0 < total; i0 += blk) {
      for (guint k = 0; k < blk; k++) {
        const guint i = i0 + k;
        double s = 0;
        if (i / 8 + 1 < na) {
          const double f = (i % 8) / 8.0;
          s = ((1 - f) * a[i / 8] + f * a[i / 8 + 1]) / 32768.0;
        }
        iq[2 * k] = (float)(s * cos(ph));
        iq[2 * k + 1] = (float)(s * sin(ph));
        ph += dph;
        if (ph > G_PI) { ph -= 2 * G_PI; }
      }
      t_us += (gint64)(blk * 1e6 / rate);
      skim_hd_jtty_push_at(j, 0, iq, blk, t_us);
    }
    skim_hd_jtty_free(j);                               /* the helper's last window, its lines */
    g_print("  spot: %s %.1f Hz %s (%d)\n", got_call, got_hz, got_cq ? "CQ" : "DE", got_n);
    g_free(iq);
  }
  g_free(data);
  g_unlink(wav);
  g_rmdir(dir);
  g_free(wav);
  g_free(dir);
  g_free(sj);
  g_free(jd);
  return made;
}

int main(int argc, char **argv) {
  if (argc < 3) { g_printerr("usage: %s <ionospotter-jttyd> <ionospotter-sjtty>\n", argv[0]); return 2; }
  SkimJttyUpdate u;
  check("the helper's line read: id, state, freq, snr, start, latest, text",
        skim_jtty_parse_line("U 7 1 1498.500 -11 0.500667 8.053333 CQ CQ DE OK1HRA OK1HRA K", &u) &&
        u.id == 7 && u.state == 1 && fabs(u.freq - 1498.5) < 1e-6 && u.snr == -11 &&
        strcmp(u.text, "CQ CQ DE OK1HRA OK1HRA K") == 0 && !skim_jtty_parse_line("junk", &u));
  char c[20];
  gboolean cq;
  check("senders: DE CALL (after CQ: a CQ), CQ KA1ABC CQ, CQ TEST CALL, CALL CQ; none in an exchange",
        skim_jtty_sender("CQ CQ DE OK1HRA OK1HRA K", TRUE, c, sizeof c, &cq) && !strcmp(c, "OK1HRA") && cq &&
        skim_jtty_sender("WB9XYZ DE KA1ABC", TRUE, c, sizeof c, &cq) && !strcmp(c, "KA1ABC") && !cq &&
        skim_jtty_sender("CQ KA1ABC CQ", TRUE, c, sizeof c, &cq) && !strcmp(c, "KA1ABC") && cq &&
        skim_jtty_sender("CQ TEST OK1ABC OK1ABC", TRUE, c, sizeof c, &cq) && !strcmp(c, "OK1ABC") &&
        skim_jtty_sender("TU KA1ABC CQ", TRUE, c, sizeof c, &cq) && !strcmp(c, "KA1ABC") &&
        !skim_jtty_sender("599 057", TRUE, c, sizeof c, &cq) && !skim_jtty_sender("CQ CQ", TRUE, c, sizeof c, &cq));
  check("a message still growing: its last word is no call yet (OK7P of OK7PM), a closed one is",
        !skim_jtty_sender("EI5DS DE OK7P", FALSE, c, sizeof c, &cq) &&
        skim_jtty_sender("EI5DS DE OK7P", TRUE, c, sizeof c, &cq) && !strcmp(c, "OK7P") &&
        skim_jtty_sender("EI5DS DE OK7PM ", FALSE, c, sizeof c, &cq) && !strcmp(c, "OK7PM") &&
        skim_jtty_sender("EI5DS DE OK7PM 73", FALSE, c, sizeof c, &cq) && !strcmp(c, "OK7PM") &&
        !skim_jtty_sender("CQ CQ I4K", FALSE, c, sizeof c, &cq) &&
        skim_jtty_sender("TU KA1ABC CQ", FALSE, c, sizeof c, &cq) && !strcmp(c, "KA1ABC"));
  /* the forms of WSJT-X 3.3.0-beta11 and later (widgets/WaterfallCalls.hpp) */
  check("CALL: text is the caller's, whatever it names; CALL: CQ a CQ; a word: no call, nothing",
        skim_jtty_sender("OK1HRA: GOOD EVENING ALL", TRUE, c, sizeof c, &cq) && !strcmp(c, "OK1HRA") && !cq &&
        skim_jtty_sender("OK1HRA: TU KA1ABC CQ", TRUE, c, sizeof c, &cq) && !strcmp(c, "OK1HRA") && !cq &&
        skim_jtty_sender("OK1HRA: HEARD DL1ABC DE G4XYZ", TRUE, c, sizeof c, &cq) && !strcmp(c, "OK1HRA") &&
        skim_jtty_sender("OK1HRA: CQ CQ", FALSE, c, sizeof c, &cq) && !strcmp(c, "OK1HRA") && cq &&
        !skim_jtty_sender("OK1HRA: C", FALSE, c, sizeof c, &cq) &&
        !skim_jtty_sender("QTH: PRAGUE", TRUE, c, sizeof c, &cq) &&
        !skim_jtty_sender("NAME: OK1HRA", TRUE, c, sizeof c, &cq));
  check("CALL1 CALL2 …: from CALL2; a call said twice its own; no band, power, report or locator",
        skim_jtty_sender("OK2PDH PD1ADA +12 OPR GEERT", TRUE, c, sizeof c, &cq) && !strcmp(c, "PD1ADA") && !cq &&
        skim_jtty_sender("W8KMX WA8ZKR TOO BROKEN UP", FALSE, c, sizeof c, &cq) && !strcmp(c, "WA8ZKR") &&
        skim_jtty_sender("OK1HRA OK1HRA OK2ABC", TRUE, c, sizeof c, &cq) && !strcmp(c, "OK2ABC") &&
        skim_jtty_sender("K1ABC K1ABC", TRUE, c, sizeof c, &cq) && !strcmp(c, "K1ABC") &&
        skim_jtty_sender("OK2PDH PD1ADA 73 DE JOE", TRUE, c, sizeof c, &cq) && !strcmp(c, "PD1ADA") &&
        skim_jtty_sender("OK2PDH PD1ADA DE EA5XYZ", TRUE, c, sizeof c, &cq) && !strcmp(c, "EA5XYZ") &&
        !skim_jtty_sender("OK2PDH 100W 40M", TRUE, c, sizeof c, &cq) &&
        !skim_jtty_sender("OK2PDH 5NN JN79", TRUE, c, sizeof c, &cq) &&
        !skim_jtty_sender("OK2PDH 599 001", TRUE, c, sizeof c, &cq) &&
        !skim_jtty_sender("TNX OK2PDH PD1ADA", TRUE, c, sizeof c, &cq));
  check("CALL1 CALL2 growing: not the called station before its \"DE …\" comes",
        !skim_jtty_sender("OK1HRA OK1HRA", FALSE, c, sizeof c, &cq) &&
        !skim_jtty_sender("OK1HRA OK1HRA D", FALSE, c, sizeof c, &cq) &&
        !skim_jtty_sender("OK1HRA OK1HRA DE OK2A", FALSE, c, sizeof c, &cq) &&
        !skim_jtty_sender("OK1HRA OK3XYZ DE OK2A", FALSE, c, sizeof c, &cq) &&
        skim_jtty_sender("OK1HRA OK1HRA DE OK2ABC K", FALSE, c, sizeof c, &cq) && !strcmp(c, "OK2ABC") &&
        !skim_jtty_sender("OK2PDH PD1A", FALSE, c, sizeof c, &cq) &&
        !skim_jtty_sender("OK2PDH PD1ADA ", FALSE, c, sizeof c, &cq) &&
        skim_jtty_sender("OK2PDH PD1ADA R", FALSE, c, sizeof c, &cq) && !strcmp(c, "PD1ADA"));
  fake_decoder(argv[0]);
  check("dials: 20 m's inside 96 kHz from 14 070 kHz, not inside 48 kHz",
        skim_jtty_covers(14070000, 96000, 14090000) && !skim_jtty_covers(14070000, 48000, 14090000));

  check("the calling window: OK1HRA spotted once, CQ, at the dial + ~1500 Hz",
        on_air(argv[1], argv[2], "CQ CQ DE OK1HRA OK1HRA K", 1500) && got_n == 1 && !strcmp(got_call, "OK1HRA") &&
        got_cq && fabs(got_hz - (14090000 + 1547)) < 60);
  /* outside 1200–1800 Hz: the channels over the whole 200–2800 Hz (WSJT-X since
   * 3.3.0-beta8), and the sender of "CALL1 CALL2 …" */
  check("620 Hz: PD1ADA of \"OK2PDH PD1ADA …\" spotted once, no CQ, where it is",
        on_air(argv[1], argv[2], "OK2PDH PD1ADA +12 OPR GEERT", 620) && got_n == 1 && !strcmp(got_call, "PD1ADA") &&
        !got_cq && fabs(got_hz - (14090000 + 667)) < 10);
  check("2650 Hz: OK1HRA of \"OK1HRA: …\" spotted once, where it is",
        on_air(argv[1], argv[2], "OK1HRA: GOOD EVENING ALL", 2650) && got_n == 1 && !strcmp(got_call, "OK1HRA") &&
        !got_cq && fabs(got_hz - (14090000 + 2697)) < 10);
  g_print(fails ? "FAIL (%d)\n" : "PASS\n", fails);
  return fails ? 1 : 0;
}
