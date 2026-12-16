/*
 * ionospotter-spotdb-test — the spot database (src/headless/spotdb.h).
 *
 * Four threads add 20 000 spots each while the writer runs: every one lands
 * once, the totals and the hourly aggregate agree with the rows, a call is
 * stored once, phasing's columns only for a phased spot, NAN is NULL; old
 * spots leave by keep_days but the hourly aggregate stays; an [archive] day
 * file and a spots.tsv import, and a second import adds nothing; a writer
 * killed in the middle of its transactions leaves a file that passes
 * integrity_check and holds whole batches only.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <math.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "headless/spotdb.h"
#include "headless/spotpack.h"
#include "test_tmp.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

static gint64 q1(const char *path, const char *sql) {
  sqlite3 *db = NULL;
  sqlite3_stmt *st = NULL;
  gint64 v = -1;
  if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK &&
      sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
    v = sqlite3_column_type(st, 0) == SQLITE_NULL ? -2 : sqlite3_column_int64(st, 0);
  }
  sqlite3_finalize(st);
  sqlite3_close(db);
  return v;
}

/* q1 with analysis.db attached as "a". */
static gint64 q2(const char *path, const char *apath, const char *sql) {
  sqlite3 *db = NULL;
  sqlite3_stmt *st = NULL;
  gint64 v = -1;
  char *att = g_strdup_printf("ATTACH 'file:%s?mode=ro' AS a", apath);
  if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI, NULL) == SQLITE_OK &&
      sqlite3_exec(db, att, NULL, NULL, NULL) == SQLITE_OK &&
      sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
    v = sqlite3_column_int64(st, 0);
  }
  g_free(att);
  sqlite3_finalize(st);
  sqlite3_close(db);
  return v;
}

static char *qs(const char *path, const char *sql) {
  sqlite3 *db = NULL;
  sqlite3_stmt *st = NULL;
  char *v = NULL;
  if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK &&
      sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
    v = g_strdup((const char *)sqlite3_column_text(st, 0));
  }
  sqlite3_finalize(st);
  sqlite3_close(db);
  return v;
}

typedef struct { SkimHdSpotDb *db; guint k; gint64 t0; } Feeder;

/* stand-ins for dxcc.h's continent: by the call's 2nd character, or one for all */
static const char *cont_a(const char *call) { return (call[1] - '0') % 2 ? "AS" : "EU"; }
static const char *cont_b(const char *call) { (void)call; return "OC"; }

#define PER_THREAD 20000   /* 4 × under SKIM_HD_SPOTDB_WAIT_MAX: none dropped */

static gpointer feeder(gpointer user) {
  Feeder *f = user;
  static const char *const bands[] = { "20m", "40m", "80m", "160m" };
  for (guint i = 0; i < PER_THREAD; i++) {
    SkimHdSpot s;
    memset(&s, 0, sizeof(s));
    s.t = f->t0 + i / 10;
    g_snprintf(s.call, sizeof(s.call), "T%uAA%u", f->k, i % 500);
    g_strlcpy(s.mode, i % 3 ? "CW" : "FT8", sizeof(s.mode));
    s.freq_hz = 14000000.0 + f->k * 1000 + i % 1000;
    s.snr_db = (i % 7 == 0) ? NAN : 10.0 + (i % 20);
    s.speed = i % 3 ? 28.0 : 0;
    if (i % 5 == 0) {
      s.phased = TRUE;
      s.phase_db = 1.5;
      s.phase_a_db = 2.0;
      s.ab_db = -0.7;
      s.share_a = 0.25;
      s.held = TRUE;
    }
    if (i % 3 == 0) { g_strlcpy(s.msg, "CQ TEST", sizeof(s.msg)); }
    SkimHdSpotCtx cx = { .score = 0.95, .gate_p = NAN, .hearings = 2, .reports = 3, .cq = TRUE,
                         .snr2_db = 12.345, .snr2_a_db = NAN, .snr2_b_db = NAN, .ab_deg = NAN,
                         .ab_meter_db = NAN, .phase_meter_db = NAN,
                         .call_p = i % 2 ? 0.87654 : NAN, .call_pcal = i % 2 ? 0.99123 : NAN,
                         .call_reads = i % 2 ? 4 : 0 };
    g_strlcpy(cx.engine, "cw-v4.1", sizeof(cx.engine));
    g_strlcpy(cx.extractor, "balanced", sizeof(cx.extractor));
    skim_hd_spotdb_add(f->db, &s, bands[f->k], i % 3 ? &cx : NULL);   /* CW has a context */
  }
  return NULL;
}

int main(void) {
  char *dir = skim_test_tmpdir("spotdb-test-XXXXXX", NULL);
  char *path = g_build_filename(dir, "spots.db", NULL);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;

  printf("four threads, 80 000 spots\n");
  {
    GError *e = NULL;
    const SkimHdSpotDbOpts o = { .analysis = TRUE, .version = "test" };
    SkimHdSpotDb *db = skim_hd_spotdb_open(dir, &o, &e);
    check("opened", db != NULL);
    Feeder f[4];
    GThread *th[4];
    for (guint k = 0; k < 4; k++) {
      f[k] = (Feeder){ db, k, now - 3600 };
      th[k] = g_thread_new("feed", feeder, &f[k]);
    }
    for (guint k = 0; k < 4; k++) { g_thread_join(th[k]); }
    skim_hd_spotdb_free(db);                    /* writes what waits */
    check("every spot once", q1(path, "SELECT count(*) FROM spots") == 4 * PER_THREAD);
    check("a call once: 4 × 500", q1(path, "SELECT count(*) FROM calls") == 2000);
    check("modes and bands in the dictionary",
          q1(path, "SELECT count(*) FROM dict WHERE kind=2") == 2 &&
          q1(path, "SELECT count(*) FROM dict WHERE kind=1") == 4);
    check("hourly sums to the rows", q1(path, "SELECT sum(n_spots) FROM hourly") == 4 * PER_THREAD);
    check("hourly SNR count = rows with SNR",
          q1(path, "SELECT sum(snr_n) FROM hourly") == q1(path, "SELECT count(snr) FROM spots"));
    check("NAN SNR is NULL", q1(path, "SELECT count(*) FROM spots WHERE snr IS NULL") > 0);
    check("phasing only on phased spots",
          q1(path, "SELECT count(*) FROM spots WHERE phase_db IS NOT NULL") == 4 * PER_THREAD / 5 &&
          q1(path, "SELECT count(*) FROM spots WHERE (flags & 2) = 0 AND ab_db IS NOT NULL") == 0);
    check("tenths and per mille", q1(path, "SELECT min(phase_db) FROM spots") == 15 &&
                                  q1(path, "SELECT min(ab_db) FROM spots") == -7 &&
                                  q1(path, "SELECT max(share_a) FROM spots") == 250);
    check("held flag", q1(path, "SELECT count(*) FROM spots WHERE flags & 4") == 4 * PER_THREAD / 5);
    check("totals in meta",
          q1(path, "SELECT CAST(v AS INTEGER) FROM meta WHERE k='n_spots'") == 4 * PER_THREAD &&
          q1(path, "SELECT CAST(v AS INTEGER) FROM meta WHERE k='n_calls'") == 2000);
    sqlite3 *x;
    sqlite3_open(path, &x);
    sqlite3_stmt *st;
    sqlite3_prepare_v2(x, "EXPLAIN QUERY PLAN SELECT * FROM spots WHERE call_id=5 AND t > 0", -1, &st, NULL);
    gboolean idx = FALSE;
    while (sqlite3_step(st) == SQLITE_ROW) {
      if (strstr((const char *)sqlite3_column_text(st, 3), "spots_call")) { idx = TRUE; }
    }
    sqlite3_finalize(st);
    sqlite3_close(x);
    check("a call's search takes its index", idx);
  }

  printf("the calls' continents (calls.cont)\n");
  {
    GError *e = NULL;
    const SkimHdSpotDbOpts o = { .version = "test" };
    char *cdir = skim_test_tmpdir("spotdb-cont-XXXXXX", NULL);
    char *path = g_build_filename(cdir, "spots.db", NULL), *dir = cdir;   /* a file of its own */
    SkimHdSpotDb *db0 = skim_hd_spotdb_open(dir, &o, &e);
    for (guint i = 0; i < 2000; i++) {
      SkimHdSpot s;
      memset(&s, 0, sizeof(s));
      s.t = now - 600 + i % 300;
      g_snprintf(s.call, sizeof(s.call), "T%uAA%u", i % 4, i / 4);
      g_strlcpy(s.mode, "CW", sizeof(s.mode));
      s.freq_hz = 14000000.0 + i;
      s.snr_db = 10;
      skim_hd_spotdb_add(db0, &s, "20m", NULL);
    }
    skim_hd_spotdb_free(db0);
    check("no continent without the function", q1(path, "SELECT count(*) FROM calls WHERE cont IS NULL") == 2000);
    skim_hd_spotdb_set_cont(cont_a, "sig-a");
    SkimHdSpotDb *db = skim_hd_spotdb_open(dir, &o, &e);
    skim_hd_spotdb_free(db);                    /* the writer filled them first */
    check("filled at the writer's start: 1000 EU, 1000 AS",
          q1(path, "SELECT count(*) FROM calls WHERE cont='EU'") == 1000 &&
          q1(path, "SELECT count(*) FROM calls WHERE cont='AS'") == 1000);
    char *sig = qs(path, "SELECT v FROM meta WHERE k='cont_sig'");
    check("… and the data it stands on kept", g_strcmp0(sig, "sig-a") == 0);
    g_free(sig);
    /* a new call by an import (no writer): its continent as it is made */
    char *imp = g_build_filename(dir, "imp.tsv", NULL);
    char *line = g_strdup_printf("2026-12-15 10:00:00\t14025.0\tX1NEW\tCW\t12\t25\t20m\tlocal\n");
    g_file_set_contents(imp, line, -1, NULL);
    guint64 added = 0, skipped = 0;
    check("an import's new call gets its continent at once",
          skim_hd_spotdb_import(dir, imp, &added, &skipped, &e) && added == 1 &&
          q1(path, "SELECT count(*) FROM calls WHERE call='X1NEW' AND cont='AS'") == 1);
    g_free(line);
    g_unlink(imp);
    g_free(imp);
    skim_hd_spotdb_set_cont(cont_b, "sig-b");   /* new data: every call again */
    db = skim_hd_spotdb_open(dir, &o, &e);
    skim_hd_spotdb_free(db);
    check("another signature: every call's continent again",
          q1(path, "SELECT count(*) FROM calls WHERE cont='OC'") == 2001);
    skim_hd_spotdb_set_cont(NULL, NULL);
    g_free(path);
    char *rm = g_strdup_printf("rm -rf %s", cdir);
    if (system(rm) != 0) { /* a tmp dir left */ }
    g_free(rm);
    g_free(cdir);
  }

  printf("status and retention\n");
  {
    GError *e = NULL;
    const SkimHdSpotDbOpts o1 = { .keep_days = 1, .analysis = TRUE, .keep_analysis_days = 1, .version = "test" };
    SkimHdSpotDb *db = skim_hd_spotdb_open(dir, &o1, &e);
    SkimHdSpot s;
    memset(&s, 0, sizeof(s));
    s.t = now - 3 * 86400;                     /* older than keep_days = 1 */
    g_strlcpy(s.call, "OLD1AB", sizeof(s.call));
    g_strlcpy(s.mode, "CW", sizeof(s.mode));
    s.freq_hz = 7010000;
    s.snr_db = 5;
    skim_hd_spotdb_add(db, &s, "40m", NULL);
    check("flush", skim_hd_spotdb_flush(db, &e));
    SkimHdSpotDbStatus stt;
    skim_hd_spotdb_status(db, &stt);
    check("status counts", stt.spots == 4 * PER_THREAD + 1 && stt.calls == 2001 && stt.bytes > 0 &&
                           stt.waiting == 0 && !stt.error);
    skim_hd_spotdb_status_clear(&stt);
    skim_hd_spotdb_free(db);
    db = skim_hd_spotdb_open(dir, &o1, &e);     /* retention runs at open */
    skim_hd_spotdb_free(db);
    check("the old spot left", q1(path, "SELECT count(*) FROM spots WHERE t < strftime('%s','now') - 86400") == 0);
    check("its hour stays in the aggregate", q1(path, "SELECT sum(n_spots) FROM hourly") == 4 * PER_THREAD + 1);
  }

  printf("analysis.db\n");
  {
    char *apath = g_build_filename(dir, "analysis.db", NULL);
    check("no context without its spot (ids tied right)",
          q1(apath, "SELECT count(*) FROM spot_ctx") > 0 &&
          q2(path, apath, "SELECT count(*) FROM a.spot_ctx x LEFT JOIN spots s ON s.id=x.spot_id "
                          "LEFT JOIN dict d ON d.id=s.mode_id WHERE d.name IS NOT 'CW'") == 0);
    check("a context a CW spot, tied to its row",
          q1(apath, "SELECT count(*) FROM spot_ctx") == q1(path, "SELECT count(*) FROM spots s "
             "JOIN dict d ON d.id=s.mode_id WHERE d.name='CW'"));
    check("its numbers: score, hearings, cq, SNR to 0.01 dB, NAN as NULL",
          q1(apath, "SELECT count(*) FROM spot_ctx WHERE score=0.95 AND hearings=2 AND reports=3 AND cq=1 "
                    "AND snr2_db=12.35 AND gate_p IS NULL AND ab_deg IS NULL") ==
          q1(apath, "SELECT count(*) FROM spot_ctx"));
    check("the extractor's p and pcal to 1e-4, reads; none = NULL",
          q1(apath, "SELECT count(*) FROM spot_ctx WHERE p_call=0.8765 AND pcal=0.9912 AND reads=4") > 0 &&
          q1(apath, "SELECT count(*) FROM spot_ctx WHERE p_call IS NULL AND pcal IS NULL AND reads IS NULL") > 0 &&
          q1(apath, "SELECT count(*) FROM spot_ctx WHERE (p_call IS NULL) != (reads IS NULL)") == 0);
    check("engine and extractor in the dictionary",
          q1(path, "SELECT count(*) FROM dict WHERE (kind=4 AND name='cw-v4.1') OR (kind=5 AND name='balanced')") == 2);
    check("three sessions, each ended", q1(apath, "SELECT count(*) FROM sessions") == 3 &&
                                        q1(apath, "SELECT count(*) FROM sessions WHERE t_end IS NULL") == 0);

    GError *e = NULL;
    const SkimHdSpotDbOpts o = { .analysis = TRUE, .version = "test" };
    SkimHdSpotDb *db = skim_hd_spotdb_open(dir, &o, &e);
    const char *c1 = "# comment\n[feed]\ncall=OK1HRA\n[bands]\n20m=14000000 cw\n";
    const char *c2 = "[feed]\ncall=OK1HRA\n# another comment\n[bands]\n20m=14000000 cw\n";
    const char *c3 = "[feed]\ncall=OK1HRB\n[bands]\n20m=14000000 cw\n40m=7000000 cw\n";
    skim_hd_spotdb_config(db, "start", c1);
    skim_hd_spotdb_config(db, "start", c1);      /* the same: not kept again */
    skim_hd_spotdb_config(db, "live", c2);       /* comments only: kept, no diff */
    skim_hd_spotdb_config(db, "start", c3);
    skim_hd_spotdb_event(db, "20m", "watchdog", "\"on\":true,\"ant\":\"b\"");
    skim_hd_spotdb_event(db, NULL, "offline", "\"why\":\"busy\"");
    for (guint i = 0; i < 3; i++) { skim_hd_spotdb_candidate(db, "OK1XYZ", "CW", "40m", 7012345, "own", 1, 2); }
    skim_hd_spotdb_candidate(db, "OK1XYZ", "CW", "40m", 7012345, "once", 1, 0);
    skim_hd_spotdb_candidate(db, "OK1XYZ", "CW", "20m", 14012345, "own", 1, 2);
    for (guint i = 0; i < 5; i++) { skim_hd_spotdb_phase_state(db, "20m", "\"phase\":{\"mode\":\"auto\"}"); }
    check("flush", skim_hd_spotdb_flush(db, &e));
    SkimHdSpotDbStatus stt;
    skim_hd_spotdb_status(db, &stt);
    check("status: analysis.db's size and events", stt.analysis_bytes > 0 && stt.events == 2);
    check("candidates: once a call, band and reason in 10 min (3 kept, 2 folded)",
          stt.candidates == 3 && stt.cand_folded == 2);
    skim_hd_spotdb_status_clear(&stt);
    skim_hd_spotdb_free(db);
    check("config: three kept (a repeat is not)", q1(apath, "SELECT count(*) FROM config") == 3);
    check("config: comments alone, no diff", q1(apath, "SELECT diff IS NULL FROM config WHERE origin='live'") == 1);
    char *diff = qs(apath, "SELECT diff FROM config ORDER BY id DESC LIMIT 1");
    check("config: the diff names what changed",
          diff && strcmp(diff, "bands.40m: – → 7000000 cw\nfeed.call: OK1HRA → OK1HRB\n") == 0);
    if (diff) { printf("    %s", diff); }
    g_free(diff);
    check("events: both, the band's and the receiver's",
          q1(apath, "SELECT count(*) FROM events WHERE kind='watchdog' AND band='20m' AND json='{\"on\":true,\"ant\":\"b\"}'") == 1 &&
          q1(apath, "SELECT count(*) FROM events WHERE kind='offline' AND band IS NULL") == 1);
    check("candidates kept: call, band, mode, freq, why, a, b",
          q1(apath, "SELECT count(*) FROM candidates") == 3 &&
          q1(apath, "SELECT count(*) FROM candidates WHERE call='OK1XYZ' AND band='40m' AND mode='CW' AND freq=7012345 AND why='own' AND a=1 AND b=2") == 1);
    check("a rejected call stays out of the spotted calls' dictionary", q1(path, "SELECT count(*) FROM calls WHERE call='OK1XYZ'") == 0);
    check("phase state: once a minute, compressed",
          q1(apath, "SELECT count(*) FROM phase_state") == 1 &&
          q1(apath, "SELECT length(z) > 0 FROM phase_state") == 1);
    char *d2 = skim_hd_spotdb_config_diff("[a]\nx=1\n", "[a]\nx=1\n");
    check("diff: nothing changed = NULL", d2 == NULL);
    g_free(apath);
  }

  printf("import\n");
  {
    char *arch = g_build_filename(dir, "20261118-spots.tsv", NULL);
    g_file_set_contents(arch,
      "# time_utc\tkhz\tcall\tmode\tsnr_db\tspeed\tband\tsource\n"
      "2026-11-18 19:50:12\t7046.5\tOK1MCK\tCW\t41\t25\t40m\tlocal\n"
      "2026-11-18 19:51:00\t14074.0\tDL1ABC\tFT8\t-12\t0\t20m\thra3\n"
      "2026-11-18 19:52:00\t3520.0\tG4XYZ\tCW\t12\t30\t80m\t(not CQ)\n"
      "broken line\n", -1, NULL);
    char *gz = g_build_filename(dir, "20261118-spots.gz", NULL);
    char *cmd = g_strdup_printf("sh -c 'gzip -c %s > %s'", arch, gz);
    g_spawn_command_line_sync(cmd, NULL, NULL, NULL, NULL);
    g_free(cmd);
    char *idir = g_build_filename(dir, "imp", NULL);
    char *ipath = g_build_filename(idir, "spots.db", NULL);
    guint64 a = 0, sk = 0;
    GError *e = NULL;
    check("archive .gz imports", skim_hd_spotdb_import(idir, gz, &a, &sk, &e) && a == 3 && sk == 0);
    check("again: nothing new", skim_hd_spotdb_import(idir, arch, &a, &sk, &e) && a == 0 && sk == 3);
    check("not CQ flagged, peer kept",
          q1(ipath, "SELECT count(*) FROM spots WHERE flags & 1") == 1 &&
          q1(ipath, "SELECT count(*) FROM dict WHERE kind=3 AND name='hra3'") == 1);
    char *tsv = g_build_filename(dir, "spots.tsv", NULL);
    char *body = g_strdup_printf("# ionospotter spots 1\n"
      "%" G_GINT64_FORMAT "\t14025000.0\tOK2ABC\tCW\t20\t30\t\t+1.5/+2.0\n"
      "%" G_GINT64_FORMAT "\t14074500.0\tF5XX\tFT8\t-5\t0\t\t-\t\tCQ F5XX JN18\n", now - 100, now - 50);
    g_file_set_contents(tsv, body, -1, NULL);
    g_free(body);
    check("spots.tsv imports", skim_hd_spotdb_import(idir, tsv, &a, &sk, &e) && a == 2);
    if (e) { printf("    %s\n", e->message); g_clear_error(&e); }
    check("its band from the frequency, phasing and message kept",
          q1(ipath, "SELECT count(*) FROM spots s JOIN dict d ON d.id=s.band_id WHERE d.name='20m'") == 3 &&
          q1(ipath, "SELECT phase_db FROM spots WHERE phase_db IS NOT NULL") == 15 &&
          q1(ipath, "SELECT count(*) FROM spots WHERE msg='CQ F5XX JN18'") == 1);
    g_free(tsv); g_free(ipath); g_free(idir); g_free(gz); g_free(arch);
  }

  printf("packed days\n");
  {
    char *pdir = g_build_filename(dir, "pack", NULL);
    char *pp = g_build_filename(pdir, "spots.db", NULL);
    GError *e = NULL;
    const SkimHdSpotDbOpts o = { .version = "test" };
    SkimHdSpotDb *db = skim_hd_spotdb_open(pdir, &o, &e);
    /* 10 days back, 3000 spots a day, two bands, three modes, phasing, messages */
    const gint64 day0 = now / 86400 - 10;
    static const char *const MODES[] = { "CW", "FT8", "RTTY" };
    for (guint d = 0; d < 10; d++) {
      for (guint i = 0; i < 3000; i++) {
        SkimHdSpot s;
        memset(&s, 0, sizeof(s));
        s.t = (day0 + d) * 86400 + i * 28;
        g_snprintf(s.call, sizeof(s.call), "%s%u", i % 2 ? "OK1P" : "W1P", (i * 7 + d) % 300);
        g_strlcpy(s.mode, MODES[i % 3], sizeof(s.mode));
        s.freq_hz = (i % 4 < 2 ? 7000000 : 14000000) + (i * 37) % 30000;
        s.snr_db = (i % 11 == 0) ? NAN : -20 + (int)(i % 50);
        s.speed = i % 3 == 0 ? 20 + i % 15 : 0;
        if (i % 5 == 0) { s.phased = TRUE; s.phase_db = 0.1 * (i % 40) - 2; s.phase_a_db = 1.2; s.ab_db = -3.3; s.share_a = 0.4; }
        s.nocq = i % 17 == 0;
        if (i % 3 == 1) { g_snprintf(s.msg, sizeof(s.msg), "CQ %s JO60", s.call); }
        skim_hd_spotdb_add(db, &s, i % 4 < 2 ? "40m" : "20m", NULL);
      }
    }
    skim_hd_spotdb_flush(db, &e);
    const gint64 live_bytes = q1(pp, "SELECT page_count * page_size FROM pragma_page_count(), pragma_page_size()");
    /* a fingerprint of every row's every column */
    static const char *const FP =
      "SELECT sum(id*3 + t*5 + call_id*7 + freq*11 + band_id*13 + mode_id*17 + src_id*19 + flags*23"
      " + coalesce(snr,-77)*29 + coalesce(speed,-77)*31 + coalesce(phase_db,-77)*37 + coalesce(phase_a_db,-77)*41"
      " + coalesce(ab_db,-77)*43 + coalesce(share_a,-77)*47 + coalesce(length(msg),-1)*53) FROM spots";
    const gint64 fp = q1(pp, FP);
    const gint64 hourly = q1(pp, "SELECT sum(n_spots) FROM hourly");
    guint days = 0;
    check("pack the days before 3 days ago", skim_hd_spotdb_pack(db, (now / 86400 - 3) * 86400, &days, &e) && days == 7);
    if (e) { printf("    %s\n", e->message); g_clear_error(&e); }
    SkimHdSpotDbStatus stt;
    skim_hd_spotdb_status(db, &stt);
    check("the totals keep every spot", stt.spots == 30000 && stt.packed_spots == 21000 && stt.blocks == 7 * 6);
    skim_hd_spotdb_status_clear(&stt);
    check("the packed days' rows left the table", q1(pp, "SELECT count(*) FROM spots") == 9000);
    check("a block a day × band × mode, its calls indexed",
          q1(pp, "SELECT count(*) FROM blocks") == 42 && q1(pp, "SELECT count(*) FROM block_calls") == q1(pp, "SELECT count(*) FROM (SELECT DISTINCT b.id FROM blocks b) x JOIN block_calls bc ON bc.block_id=x.id"));
    check("hourly untouched", q1(pp, "SELECT sum(n_spots) FROM hourly") == hourly);
    /* unpacked again: the same rows, column for column */
    sqlite3 *x;
    sqlite3_open(pp, &x);
    sqlite3_stmt *st;
    sqlite3_prepare_v2(x, "SELECT band_id, mode_id, z FROM blocks", -1, &st, NULL);
    gint64 fp2 = q1(pp, FP), zbytes = 0;
    gboolean sorted = TRUE;
    while (sqlite3_step(st) == SQLITE_ROW) {
      size_t n = 0;
      SkimPackRow *r = skim_unpack(sqlite3_column_blob(st, 2), (size_t)sqlite3_column_bytes(st, 2), 1000000, &n);
      zbytes += sqlite3_column_bytes(st, 2);
      if (!r) { printf("    a block did not unpack (%d B)\n", sqlite3_column_bytes(st, 2)); }
      const gint64 band = sqlite3_column_int64(st, 0), mode = sqlite3_column_int64(st, 1);
      for (size_t i = 0; r && i < n; i++) {
#define NUL(v) ((v) == SKIM_PACK_NULL ? -77 : (v))
        fp2 += r[i].id * 3 + r[i].t * 5 + r[i].call_id * 7 + r[i].freq * 11 + band * 13 + mode * 17 + r[i].src_id * 19 +
               r[i].flags * 23 + NUL(r[i].snr) * 29 + NUL(r[i].speed) * 31 + NUL(r[i].phase_db) * 37 +
               NUL(r[i].phase_a_db) * 41 + NUL(r[i].ab_db) * 43 + NUL(r[i].share_a) * 47 +
               (r[i].msg[0] ? (gint64)strlen(r[i].msg) : -1) * 53;
        if (i && (r[i].t < r[i - 1].t || (r[i].t == r[i - 1].t && r[i].id < r[i - 1].id))) { sorted = FALSE; }
      }
      free(r);
    }
    sqlite3_finalize(st);
    sqlite3_close(x);
    if (fp2 != fp) { printf("    fp %" G_GINT64_FORMAT " fp2 %" G_GINT64_FORMAT " diff %" G_GINT64_FORMAT "\n", fp, fp2, fp2 - fp); }
    check("unpacked: every column of every row as it was", fp2 == fp);
    check("a block's rows in time order", sorted);
    const double bps = (double)zbytes / 21000.0, live = (double)live_bytes / 30000.0;
    printf("    packed %.1f B a spot (blocks), live %.1f B a spot (table + indexes)\n", bps, live);
    check("packed: under 12 B a spot, at least 5× smaller than live", bps < 12 && live / bps >= 5);
    skim_hd_spotdb_free(db);
    /* the file gave the pages back (auto_vacuum incremental) */
    const gint64 after = q1(pp, "SELECT page_count * page_size FROM pragma_page_count(), pragma_page_size()");
    printf("    the file %" G_GINT64_FORMAT " → %" G_GINT64_FORMAT " B\n", live_bytes, after);
    check("the file shrank", after < live_bytes * 6 / 10);
    {
      char *buf = NULL;
      size_t blen = 0;
      FILE *mf = open_memstream(&buf, &blen);
      guint64 xn = 0;
      const gboolean xok = skim_hd_spotdb_export(pdir, 0, now + 86400, mf, &xn, &e);
      fclose(mf);
      guint lines = 0;
      for (const char *q = buf; q && *q; q++) { lines += *q == '\n'; }
      check("export: every spot, live and packed, a line each in time order",
            xok && xn == 30000 && lines == 30001 && strstr(buf, "\tCQ OK1P") != NULL);
      free(buf);
    }
    /* an import of spots already packed adds nothing */
    char *arch = g_build_filename(dir, "packed-day.tsv", NULL);
    GString *t = g_string_new("# time_utc\tkhz\tcall\tmode\tsnr_db\tspeed\tband\tsource\n");
    sqlite3_open(pp, &x);
    sqlite3_prepare_v2(x, "SELECT b.z, d.name, m.name FROM blocks b JOIN dict d ON d.id=b.band_id JOIN dict m ON m.id=b.mode_id"
                          " ORDER BY b.id LIMIT 1", -1, &st, NULL);
    guint want = 0;
    if (sqlite3_step(st) == SQLITE_ROW) {
      size_t n = 0;
      SkimPackRow *r = skim_unpack(sqlite3_column_blob(st, 0), (size_t)sqlite3_column_bytes(st, 0), 1000000, &n);
      for (size_t i = 0; r && i < n && i < 50; i++) {
        sqlite3_stmt *cs;
        sqlite3_prepare_v2(x, "SELECT call FROM calls WHERE id=?", -1, &cs, NULL);
        sqlite3_bind_int64(cs, 1, r[i].call_id);
        sqlite3_step(cs);
        GDateTime *dt = g_date_time_new_from_unix_utc(r[i].t);
        char *w = g_date_time_format(dt, "%Y-%m-%d %H:%M:%S");
        char khz[32];
        g_ascii_formatd(khz, sizeof(khz), "%.3f", r[i].freq / 1000.0);
        g_string_append_printf(t, "%s\t%s\t%s\t%s\t0\t0\t%s\tlocal\n", w, khz, sqlite3_column_text(cs, 0),
                               sqlite3_column_text(st, 2), sqlite3_column_text(st, 1));
        want++;
        g_free(w);
        g_date_time_unref(dt);
        sqlite3_finalize(cs);
      }
      free(r);
    }
    sqlite3_finalize(st);
    sqlite3_close(x);
    g_file_set_contents(arch, t->str, -1, NULL);
    g_string_free(t, TRUE);
    guint64 a = 0, sk = 0;
    check("an import of packed spots: none added again", skim_hd_spotdb_import(pdir, arch, &a, &sk, &e) && a == 0 && sk == want && want == 50);
    if (e) { printf("    %s\n", e->message); g_clear_error(&e); }
    printf("    (%" G_GUINT64_FORMAT " added, %" G_GUINT64_FORMAT " already there)\n", a, sk);
    /* keep_days lets the packed days go too */
    const SkimHdSpotDbOpts ok5 = { .keep_days = 5, .version = "test" };
    db = skim_hd_spotdb_open(pdir, &ok5, &e);
    skim_hd_spotdb_free(db);
    check("keep_days: the old blocks and their calls gone",
          q1(pp, "SELECT count(*) FROM blocks WHERE day < strftime('%s','now')/86400 - 5") == 0 &&
          q1(pp, "SELECT count(*) FROM block_calls WHERE block_id NOT IN (SELECT id FROM blocks)") == 0 &&
          q1(pp, "SELECT count(*) FROM blocks") > 0);
    /* damaged blocks are refused, never read past their end */
    unsigned char junk[64] = "SKP1\x05garbage";
    size_t n = 1;
    check("a damaged block is refused", skim_unpack(junk, sizeof(junk), 1000, &n) == NULL && n == 0);
    g_free(arch); g_free(pp); g_free(pdir);
  }

  printf("a writer killed mid-way\n");
  {
    char *kdir = g_build_filename(dir, "kill", NULL);
    char *kpath = g_build_filename(kdir, "spots.db", NULL);
    const pid_t pid = fork();
    if (pid == 0) {
      const SkimHdSpotDbOpts o = { .analysis = TRUE, .version = "test" };
      SkimHdSpotDb *db = skim_hd_spotdb_open(kdir, &o, NULL);
      Feeder f = { db, 0, now };
      for (;;) { feeder(&f); }                 /* until killed */
    }
    g_usleep(1500 * 1000);
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    char *ok = qs(kpath, "PRAGMA integrity_check");
    char *apath = g_build_filename(kdir, "analysis.db", NULL);
    char *aok = qs(apath, "PRAGMA integrity_check");
    check("integrity_check ok, both files", ok && strcmp(ok, "ok") == 0 && aok && strcmp(aok, "ok") == 0);
    g_free(aok);
    g_free(apath);
    const gint64 n = q1(kpath, "SELECT count(*) FROM spots");
    check("whole batches, aggregate agrees",
          n >= 0 && q1(kpath, "SELECT coalesce(sum(n_spots),0) FROM hourly") == n);
    printf("    (%" G_GINT64_FORMAT " spots written before the kill)\n", n);
    g_free(ok); g_free(kpath); g_free(kdir);
  }

  printf("an analysis.db of before 2026-12-09\n");
  {
    char *odir = g_build_filename(dir, "old", NULL);
    g_mkdir_with_parents(odir, 0700);
    char *oa = g_build_filename(odir, "analysis.db", NULL);
    sqlite3 *x = NULL;
    sqlite3_open(oa, &x);
    sqlite3_exec(x, "CREATE TABLE spot_ctx(spot_id INTEGER PRIMARY KEY, t INTEGER NOT NULL,"
                    " engine_id INTEGER NOT NULL, extractor_id INTEGER NOT NULL, score REAL, gate_p REAL,"
                    " hearings INTEGER, reports INTEGER, cq INTEGER, addressed INTEGER, snr2_db REAL,"
                    " snr2_a_db REAL, snr2_b_db REAL, ab_deg REAL, ab_meter_db REAL, phase_meter_db REAL) STRICT;"
                    "INSERT INTO spot_ctx VALUES(999,1,1,1,1.0,NULL,1,0,1,0,NULL,NULL,NULL,NULL,NULL,NULL);",
                 NULL, NULL, NULL);
    sqlite3_close(x);
    GError *e = NULL;
    const SkimHdSpotDbOpts o = { .analysis = TRUE, .version = "test" };
    SkimHdSpotDb *db = skim_hd_spotdb_open(odir, &o, &e);
    check("opened, the columns added", db != NULL && q1(oa, "SELECT count(*) FROM pragma_table_info('spot_ctx') "
                                                            "WHERE name IN ('p_call','pcal','reads')") == 3);
    SkimHdSpot sp;
    memset(&sp, 0, sizeof(sp));
    sp.t = now;
    g_strlcpy(sp.call, "OK1HRA", sizeof(sp.call));
    g_strlcpy(sp.mode, "CW", sizeof(sp.mode));
    sp.freq_hz = 7030000.0;
    SkimHdSpotCtx cx = { .score = 1.0, .gate_p = NAN, .snr2_db = NAN, .snr2_a_db = NAN, .snr2_b_db = NAN,
                         .ab_deg = NAN, .ab_meter_db = NAN, .phase_meter_db = NAN,
                         .call_p = 0.5, .call_pcal = 0.25, .call_reads = 2 };
    if (db) {
      skim_hd_spotdb_add(db, &sp, "40m", &cx);
      skim_hd_spotdb_free(db);
    }
    check("the old row kept (NULLs), the new one with p and pcal",
          q1(oa, "SELECT count(*) FROM spot_ctx WHERE spot_id=999 AND pcal IS NULL") == 1 &&
          q1(oa, "SELECT count(*) FROM spot_ctx WHERE p_call=0.5 AND pcal=0.25 AND reads=2") == 1);
    if (e) { g_error_free(e); }
    g_free(oa); g_free(odir);
  }

  char *rm = g_strdup_printf("rm -rf %s", dir);
  g_spawn_command_line_sync(rm, NULL, NULL, NULL, NULL);
  g_free(rm);
  g_free(path);
  g_free(dir);
  printf("%d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
