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
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "headless/spotdb.h"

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
    skim_hd_spotdb_add(f->db, &s, bands[f->k]);
  }
  return NULL;
}

int main(void) {
  char *dir = g_dir_make_tmp("spotdb-test-XXXXXX", NULL);
  char *path = g_build_filename(dir, "spots.db", NULL);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;

  printf("four threads, 80 000 spots\n");
  {
    GError *e = NULL;
    SkimHdSpotDb *db = skim_hd_spotdb_open(dir, 0, &e);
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

  printf("status and retention\n");
  {
    GError *e = NULL;
    SkimHdSpotDb *db = skim_hd_spotdb_open(dir, 1, &e);
    SkimHdSpot s;
    memset(&s, 0, sizeof(s));
    s.t = now - 3 * 86400;                     /* older than keep_days = 1 */
    g_strlcpy(s.call, "OLD1AB", sizeof(s.call));
    g_strlcpy(s.mode, "CW", sizeof(s.mode));
    s.freq_hz = 7010000;
    s.snr_db = 5;
    skim_hd_spotdb_add(db, &s, "40m");
    check("flush", skim_hd_spotdb_flush(db, &e));
    SkimHdSpotDbStatus stt;
    skim_hd_spotdb_status(db, &stt);
    check("status counts", stt.spots == 4 * PER_THREAD + 1 && stt.calls == 2001 && stt.bytes > 0 &&
                           stt.waiting == 0 && !stt.error);
    skim_hd_spotdb_status_clear(&stt);
    skim_hd_spotdb_free(db);
    db = skim_hd_spotdb_open(dir, 1, &e);       /* retention runs at open */
    skim_hd_spotdb_free(db);
    check("the old spot left", q1(path, "SELECT count(*) FROM spots WHERE t < strftime('%s','now') - 86400") == 0);
    check("its hour stays in the aggregate", q1(path, "SELECT sum(n_spots) FROM hourly") == 4 * PER_THREAD + 1);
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

  printf("a writer killed mid-way\n");
  {
    char *kdir = g_build_filename(dir, "kill", NULL);
    char *kpath = g_build_filename(kdir, "spots.db", NULL);
    const pid_t pid = fork();
    if (pid == 0) {
      SkimHdSpotDb *db = skim_hd_spotdb_open(kdir, 0, NULL);
      Feeder f = { db, 0, now };
      for (;;) { feeder(&f); }                 /* until killed */
    }
    g_usleep(1500 * 1000);
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    char *ok = qs(kpath, "PRAGMA integrity_check");
    check("integrity_check ok", ok && strcmp(ok, "ok") == 0);
    const gint64 n = q1(kpath, "SELECT count(*) FROM spots");
    check("whole batches, aggregate agrees",
          n >= 0 && q1(kpath, "SELECT coalesce(sum(n_spots),0) FROM hourly") == n);
    printf("    (%" G_GINT64_FORMAT " spots written before the kill)\n", n);
    g_free(ok); g_free(kpath); g_free(kdir);
  }

  char *rm = g_strdup_printf("rm -rf %s", dir);
  g_spawn_command_line_sync(rm, NULL, NULL, NULL, NULL);
  g_free(rm);
  g_free(path);
  g_free(dir);
  printf("%d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
