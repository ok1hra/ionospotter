/*
 * ionospotter-dbq-test — the spot database's query helper (src/dbq_main.c)
 * and ionospotter's side of it (src/headless/dbq.h).
 *
 * A database written by spotdb.c while the helper reads it: counts, a
 * search by call (exact, prefix), its pages, a call's history, the daily
 * statistics, the sizes; what it refuses — a pattern without its prefix, a
 * limit out of range, a stray character, an unknown or the manager's
 * question from the public helper, an over-long line; the manager's helper
 * answers a spot's context, the config of its time and the events. Then
 * the sandbox itself (--self-test): another file, the config's directory
 * and writing are refused (Landlock), a socket and an exec kill the
 * helper (seccomp).
 *
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>

#include "headless/dbq.h"
#include "headless/spotdb.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

static char *ask(SkimHdDbq *q, const char *line) {
  guint st = 0;
  char *a = skim_hd_dbq_ask_sync(q, line, &st);
  return a ? a : g_strdup("(none)");
}

static void drop(char *json, guint status, gpointer user) { (void)status; (void)user; g_free(json); }

static gboolean has(const char *s, const char *what) { return s && strstr(s, what) != NULL; }

/* run the helper with --self-test: its stdout, and how it ended */
static char *self_test(const char *exe, const char *dir, const char *role, const char *what, int *sig) {
  const char *argv[] = { exe, "--dir", dir, "--role", role, "--self-test", what, NULL };
  char *out = NULL;
  int st = 0;
  g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL);
  *sig = WIFSIGNALED(st) ? WTERMSIG(st) : 0;
  return out ? out : g_strdup("");
}

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: %s IONOSPOTTER-DBQ\n", argv[0]); return 2; }
  const char *exe = argv[1];
  char *dir = g_dir_make_tmp("dbq-test-XXXXXX", NULL);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;

  /* the database: 300 spots of 30 calls, CW (a context each) and FT8 */
  const SkimHdSpotDbOpts o = { .analysis = TRUE, .version = "test" };
  GError *e = NULL;
  SkimHdSpotDb *db = skim_hd_spotdb_open(dir, &o, &e);
  skim_hd_spotdb_config(db, "start", "[feed]\ncall=OK1TST\n");
  for (guint i = 0; i < 300; i++) {
    SkimHdSpot s;
    memset(&s, 0, sizeof(s));
    s.t = now - 3000 + i * 10;
    g_snprintf(s.call, sizeof(s.call), "%s%u", i % 2 ? "OK1A" : "DL2B", i % 15);
    g_strlcpy(s.mode, i % 3 ? "CW" : "FT8", sizeof(s.mode));
    s.freq_hz = i % 3 ? 7012000 + i : 7074000 + i;
    s.snr_db = 10 + i % 20;
    s.speed = i % 3 ? 25 : 0;
    if (!(i % 3)) { g_strlcpy(s.msg, "CQ DX", sizeof(s.msg)); }
    SkimHdSpotCtx cx = { .score = 0.9, .gate_p = NAN, .snr2_db = 5, .snr2_a_db = NAN, .snr2_b_db = NAN,
                         .ab_deg = NAN, .ab_meter_db = NAN, .phase_meter_db = NAN };
    g_strlcpy(cx.engine, "cw-v4.1", sizeof(cx.engine));
    g_strlcpy(cx.extractor, "balanced", sizeof(cx.extractor));
    skim_hd_spotdb_add(db, &s, "40m", i % 3 ? &cx : NULL);
  }
  skim_hd_spotdb_event(db, "40m", "watchdog", "\"on\":true");
  skim_hd_spotdb_flush(db, &e);

  printf("the public helper\n");
  SkimHdDbq *pub = skim_hd_dbq_new(exe, dir, FALSE);
  {
    char *a = ask(pub, "COUNTS");
    check("COUNTS: 300 spots, 30 calls", has(a, "\"spots\":300") && has(a, "\"calls\":30"));
    g_free(a);
    a = ask(pub, "COUNTS band=40m mode=FT8");
    check("COUNTS of 40m FT8: 100 spots, 10 calls", has(a, "\"spots\":100") && has(a, "\"calls\":10"));
    g_free(a);
    a = ask(pub, "COUNTS band=2m");
    check("COUNTS of a band never heard: 0", has(a, "\"spots\":0"));
    g_free(a);
    a = ask(pub, "SEARCH call=ok1a3");
    check("SEARCH exact (any case): OK1A3's spots, newest first", has(a, "\"ok\":true") && has(a, "\"OK1A3\"") &&
          !has(a, "\"OK1A13\"") && !has(a, "DL2B"));
    g_free(a);
    a = ask(pub, "SEARCH call=OK1A* limit=10");
    check("SEARCH prefix: ten rows, a next page", has(a, "\"more\":true") && !has(a, "DL2B") &&
          g_strstr_len(a, -1, "\"OK1A") != NULL);
    g_free(a);
    a = ask(pub, "SEARCH call=OK1A* mode=FT8 limit=200");
    check("SEARCH prefix + mode: the FT8 message there, no next page",
          has(a, "\"CQ DX\"") && has(a, "\"more\":false") && !has(a, "\"CW\""));
    g_free(a);
    char *line = g_strdup_printf("SEARCH call=OK1A* before_t=%" G_GINT64_FORMAT " before_id=999999 limit=200", now - 1500);
    a = ask(pub, line);
    check("SEARCH a page before a time", has(a, "\"ok\":true") && has(a, "\"more\":false"));
    g_free(a);
    g_free(line);
    a = ask(pub, "SEARCH call=*");
    check("refused: * alone", has(a, "\"ok\":false"));
    g_free(a);
    a = ask(pub, "SEARCH call=O*");
    check("refused: a prefix of one character (public)", has(a, "\"ok\":false"));
    g_free(a);
    a = ask(pub, "SEARCH call=OK*1");
    check("refused: * inside the call", has(a, "\"ok\":false"));
    g_free(a);
    a = ask(pub, "SEARCH limit=500");
    check("refused: a limit over 200 (public)", has(a, "\"ok\":false"));
    g_free(a);
    a = ask(pub, "SEARCH call=OK1'--");
    check("refused: a quote (not a request)", has(a, "not a request"));
    g_free(a);
    a = ask(pub, "SELECT * FROM spots");
    check("refused: SQL (not a request)", has(a, "not a request"));
    g_free(a);
    GString *big = g_string_new("COUNTS");
    for (guint i = 0; i < 300; i++) { g_string_append(big, " band=40m"); }
    a = ask(pub, big->str);
    check("refused: a line over 1024 bytes, and the next one answered", has(a, "too long"));
    g_free(a);
    g_string_free(big, TRUE);
    a = ask(pub, "PING");
    check("… PING after it", has(a, "\"ok\":true"));
    g_free(a);
    a = ask(pub, "SPOT id=1");
    check("refused: the manager's SPOT from the public helper", has(a, "no such request"));
    g_free(a);
    a = ask(pub, "EVENTS");
    check("refused: the manager's EVENTS from the public helper", has(a, "no such request"));
    g_free(a);
    a = ask(pub, "CALL call=OK1A3");
    check("CALL: count, first and last, by band and mode, hours, recent",
          has(a, "\"n\":10") && has(a, "\"by\":[[\"40m\"") && has(a, "\"hours\":") && has(a, "\"recent\":"));
    g_free(a);
    char *sl = g_strdup_printf("STATS from=%" G_GINT64_FORMAT " group=day", now - 86400 * 2);
    a = ask(pub, sl);
    check("STATS by the day: 40m CW and FT8 rows", has(a, "\"40m\",\"CW\"") && has(a, "\"40m\",\"FT8\""));
    g_free(a);
    g_free(sl);
    a = ask(pub, "INFO");
    check("INFO: the size, bytes a spot, the text archive's, no analysis part",
          has(a, "\"bytes\":") && has(a, "\"bytes_per_spot\":") && has(a, "\"text_bytes_per_spot\":") &&
          !has(a, "\"analysis\""));
    g_free(a);
    /* the writer goes on while the helper reads */
    SkimHdSpot s;
    memset(&s, 0, sizeof(s));
    s.t = now + 5;                             /* after the config kept at the start */
    g_strlcpy(s.call, "OK9NEW", sizeof(s.call));
    g_strlcpy(s.mode, "CW", sizeof(s.mode));
    s.freq_hz = 7020000;
    s.snr_db = 3;
    skim_hd_spotdb_add(db, &s, "40m", NULL);
    skim_hd_spotdb_flush(db, &e);
    a = ask(pub, "COUNTS");
    check("a spot written meanwhile is counted", has(a, "\"spots\":301"));
    g_free(a);
    a = ask(pub, "SEARCH call=OK9NEW");
    check("… and found", has(a, "\"OK9NEW\""));
    g_free(a);
  }
  {
    const char *kv[] = { "call", "OK1A*", "band", "40m", "mode", "", NULL };
    char *l = skim_hd_dbq_line("SEARCH", kv);
    check("a line: empty values left out", l && strcmp(l, "SEARCH call=OK1A* band=40m") == 0);
    g_free(l);
    const char *bad[] = { "call", "OK1 HRA", NULL };
    check("a line: a space in a value refused", skim_hd_dbq_line("SEARCH", bad) == NULL);
    const char *bad2[] = { "call", "OK1\nPING", NULL };
    check("a line: a newline refused", skim_hd_dbq_line("SEARCH", bad2) == NULL);
    const char *bad3[] = { "Call", "OK1", NULL };
    check("a line: a key not lower case refused", skim_hd_dbq_line("SEARCH", bad3) == NULL);
  }

  printf("the manager's helper\n");
  SkimHdDbq *mgr = skim_hd_dbq_new(exe, dir, TRUE);
  {
    char *a = ask(mgr, "SEARCH call=OK1A1 mode=CW limit=1");
    char *id = NULL;
    const char *p = strstr(a, "\"rows\":[[");
    if (p) { id = g_strndup(p + 9, strspn(p + 9, "0123456789")); }
    g_free(a);
    char *l = g_strdup_printf("SPOT id=%s", id ? id : "0");
    a = ask(mgr, l);
    check("SPOT: the spot and its context (engine, extractor, score)",
          has(a, "\"cw-v4.1\",\"balanced\",0.9") && has(a, "\"config\":[]"));   /* spotted before the config was kept */
    check("… and its band's events around it", has(a, "\"watchdog\""));
    g_free(a);
    g_free(l);
    g_free(id);
    a = ask(mgr, "SEARCH call=OK9NEW");
    p = strstr(a, "\"rows\":[[");
    char *nid = p ? g_strndup(p + 9, strspn(p + 9, "0123456789")) : g_strdup("0");
    g_free(a);
    l = g_strdup_printf("SPOT id=%s", nid);
    a = ask(mgr, l);
    check("SPOT after the config: the config that held then (its origin, the version)",
          has(a, "\"config\":[[") && has(a, "\"start\"") && has(a, "\"test\"") && has(a, "\"ctx\":[]"));
    g_free(a);
    g_free(l);
    g_free(nid);
    char *cl = g_strdup_printf("CONFIG at=%" G_GINT64_FORMAT, now + 10);
    a = ask(mgr, cl);
    check("CONFIG at a time: the text, unpacked", has(a, "\"text\":\"[feed]\\ncall=OK1TST\\n\""));
    g_free(a);
    g_free(cl);
    a = ask(mgr, "CONFIGS");
    check("CONFIGS: the list", has(a, "\"start\"") && has(a, "\"test\""));
    g_free(a);
    a = ask(mgr, "EVENTS kind=watchdog");
    check("EVENTS by kind", has(a, "\"watchdog\",\"{\\\"on\\\":true}\""));
    g_free(a);
    a = ask(mgr, "INFO");
    check("INFO: analysis.db's part (rows, packed and raw bytes)",
          has(a, "\"analysis\":{") && has(a, "\"spot_ctx\":200") && has(a, "\"raw_bytes\":"));
    g_free(a);
    a = ask(mgr, "SEARCH call=O* limit=1000");
    check("the manager: a one-letter prefix and 1000 rows allowed", has(a, "\"ok\":true"));
    g_free(a);
  }
  {
    /* a full queue says no at once */
    guint refused = 0;
    for (guint i = 0; i < 200; i++) {
      if (!skim_hd_dbq_ask(pub, "PING", drop, NULL)) { refused++; }
    }
    check("a full queue refuses at once", refused > 0);
  }
  skim_hd_dbq_free(pub);
  skim_hd_dbq_free(mgr);

  printf("the sandbox\n");
  {
    int sig = 0;
    char *out = self_test(exe, dir, "public", "files", &sig);
    if (has(out, "analysis.db: OPENED") && has(out, "/etc/passwd: OPENED")) {
      printf("    (no Landlock in this kernel — the file checks are skipped)\n%s", out);
    } else {
      check("public: analysis.db refused", has(out, "analysis.db: Permission denied"));
      check("public: the home's files refused", has(out, "../../.bashrc: Permission denied") ||
                                                 has(out, "../../.bashrc: No such file"));
      check("public: /etc/passwd refused", has(out, "/etc/passwd: Permission denied"));
      check("public: spots.db not for writing", has(out, "spots.db for writing: Permission denied"));
    }
    g_free(out);
    out = self_test(exe, dir, "public", "socket", &sig);
    check("a socket kills the helper (SIGSYS)", sig == SIGSYS && !has(out, "should never"));
    g_free(out);
    out = self_test(exe, dir, "manager", "exec", &sig);
    check("an exec kills the helper (SIGSYS)", sig == SIGSYS && !has(out, "should never"));
    g_free(out);
  }

  skim_hd_spotdb_free(db);
  char *rm = g_strdup_printf("rm -rf %s", dir);
  g_spawn_command_line_sync(rm, NULL, NULL, NULL, NULL);
  g_free(rm);
  g_free(dir);
  printf("%d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
