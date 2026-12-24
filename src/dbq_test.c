/*
 * ionospotter-dbq-test — the spot database's query helper (src/dbq_main.c)
 * and ionospotter's side of it (src/headless/dbq.h).
 *
 * A database written by spotdb.c while the helper reads it: counts, a
 * search by call (exact, prefix), its pages, a call's history, the daily
 * statistics, the sizes; what it refuses — a pattern without its prefix, a
 * limit out of range, a stray character, an unknown or the manager's
 * question from the public helper, an over-long line; the manager's helper
 * answers a spot's context, the config of its time and the events;
 * unique=1 page after page = the first row of each call in the plain
 * search's order (live rows, packed days, old live rows under packed ones).
 * Then
 * the sandbox itself (--self-test): another file, the config's directory
 * and writing are refused (Landlock), a socket and an exec kill the
 * helper (seccomp).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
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
#include "test_tmp.h"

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

/* an answer whose callback holds the helper's thread until the test lets it go */
typedef struct { GMutex m; GCond c; gboolean in, go; } Hold;
static void hold_done(char *json, guint status, gpointer user) {
  Hold *h = user;
  (void)status;
  g_free(json);
  g_mutex_lock(&h->m);
  h->in = TRUE;
  g_cond_broadcast(&h->c);
  while (!h->go) { g_cond_wait(&h->c, &h->m); }
  g_mutex_unlock(&h->m);
}

static gboolean has(const char *s, const char *what) { return s && strstr(s, what) != NULL; }

/* a stand-in for dxcc.h's continent: OK… Europe, DL… "North America", SP… Asia */
static const char *cont_of(const char *call) {
  return call[0] == 'O' ? "EU" : call[0] == 'D' ? "NA" : call[0] == 'S' ? "AS" : "";
}

/* a SEARCH answer's rows (none holds a nested array) */
static int rows_of(const char *s) {
  const char *r = s ? strstr(s, "\"rows\":[") : NULL;
  if (!r) { return -1; }
  r += 8;
  if (*r == ']') { return 0; }
  int n = 1;
  for (const char *p = r; (p = strstr(p, "],[")) && p < strstr(r, "]]"); p += 3) { n++; }
  return n;
}

/* a SEARCH answer's rows: id, t, call (a msg holds no bracket here) */
typedef struct { gint64 id, t; char call[24]; } TRow;
static int parse_rows(const char *s, GArray *out) {
  const char *r = s ? strstr(s, "\"rows\":[") : NULL;
  if (!r) { return -1; }
  r += 8;
  int n = 0;
  while (*r == '[') {
    TRow x;
    memset(&x, 0, sizeof(x));
    char *e;
    x.id = g_ascii_strtoll(r + 1, &e, 10);
    if (*e != ',') { return -1; }
    x.t = g_ascii_strtoll(e + 1, &e, 10);
    if (e[0] != ',' || e[1] != '"') { return -1; }
    const char *c = e + 2, *q = strchr(c, '"');
    if (!q || q - c >= (long)sizeof(x.call)) { return -1; }
    memcpy(x.call, c, (size_t)(q - c));
    g_array_append_val(out, x);
    n++;
    const char *next = strstr(q, "],["), *fin = strstr(q, "]]");
    if (!next || (fin && fin < next)) { break; }
    r = next + 2;
  }
  return n;
}

/* every row of a question, page after page of `limit`, in order */
static gboolean collect(SkimHdDbq *q, const char *base, int limit, GArray *out) {
  gint64 bt = 0, bid = 0;
  for (int page = 0; page < 1000; page++) {
    char *line = page ? g_strdup_printf("%s limit=%d before_t=%" G_GINT64_FORMAT " before_id=%" G_GINT64_FORMAT,
                                        base, limit, bt, bid)
                      : g_strdup_printf("%s limit=%d", base, limit);
    char *a = ask(q, line);
    g_free(line);
    const guint n0 = out->len;
    const int n = parse_rows(a, out);
    const gboolean more = has(a, "\"more\":true");
    g_free(a);
    if (n < 0) { return FALSE; }
    if (!more) { return TRUE; }
    if (out->len == n0) { return FALSE; }
    const TRow *last = &g_array_index(out, TRow, out->len - 1);
    bt = last->t;
    bid = last->id;
  }
  return FALSE;
}

/* unique=1, 7 calls a page, against the plain search's first row of each
 * call: the same rows in the same order, and more than one page */
static void check_unique(SkimHdDbq *q, const char *base, const char *what) {
  GArray *all = g_array_new(FALSE, FALSE, sizeof(TRow)), *uq = g_array_new(FALSE, FALSE, sizeof(TRow));
  GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
  GArray *ref = g_array_new(FALSE, FALSE, sizeof(TRow));
  const gboolean ok_all = collect(q, base, 200, all);
  for (guint i = 0; i < all->len; i++) {
    TRow *x = &g_array_index(all, TRow, i);
    if (g_hash_table_contains(seen, x->call)) { continue; }
    g_hash_table_add(seen, x->call);
    g_array_append_val(ref, *x);
  }
  char *ub = g_strdup_printf("%s unique=1", base);
  const gboolean ok_uq = collect(q, ub, 7, uq);
  gboolean same = ok_all && ok_uq && ref->len == uq->len && ref->len > 7;
  for (guint i = 0; same && i < ref->len; i++) {
    same = g_array_index(ref, TRow, i).id == g_array_index(uq, TRow, i).id;
    if (!same) {
      printf("    row %u: plain %s id %" G_GINT64_FORMAT ", unique %s id %" G_GINT64_FORMAT "\n", i,
             g_array_index(ref, TRow, i).call, g_array_index(ref, TRow, i).id,
             g_array_index(uq, TRow, i).call, g_array_index(uq, TRow, i).id);
    }
  }
  if (!same) { printf("    %s: %u rows, %u calls; unique %u\n", base, all->len, ref->len, uq->len); }
  char *w = g_strdup_printf("unique, page after page: %s (%u calls)", what, ref->len);
  check(w, same);
  g_free(w);
  g_free(ub);
  g_hash_table_destroy(seen);
  g_array_free(all, TRUE);
  g_array_free(uq, TRUE);
  g_array_free(ref, TRUE);
}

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
  char *dir = skim_test_tmpdir("dbq-test-XXXXXX", NULL);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;

  /* the database: 300 spots of 30 calls, CW (a context each) and FT8 */
  skim_hd_spotdb_set_cont(cont_of, "test");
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
  skim_hd_spotdb_candidate(db, "OK1A1", "CW", "40m", 7012100, "own", 2, 3);
  skim_hd_spotdb_candidate(db, "OK1ZZZ", "CW", "40m", 7013000, "unknown", 1, 45);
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
    /* an SNR range (the page's * sends no call): 10 + i % 20 dB, 12…13 = 30 of the 300 */
    a = ask(pub, "SEARCH snr_min=12 snr_max=13 limit=200");
    check("SEARCH an SNR range, no call: 30 spots, each 12 or 13 dB",
          rows_of(a) == 30 && has(a, "\"more\":false") && !has(a, ",110,") && !has(a, ",140,"));
    g_free(a);
    a = ask(pub, "SEARCH band=40m mode=CW snr_max=10 limit=200");
    check("SEARCH SNR at most 10 dB, band and mode: 10 CW spots", rows_of(a) == 10 && !has(a, "\"FT8\""));
    g_free(a);
    a = ask(pub, "SEARCH snr_min=20 snr_max=10");
    check("refused: an SNR range upside down", has(a, "\"ok\":false"));
    g_free(a);
    /* a continent (calls.cont): DL2B… are "NA" here, 150 of the 300 */
    a = ask(pub, "SEARCH cont=NA limit=200");
    check("SEARCH a continent, no call: DL2B's 150 spots", rows_of(a) == 150 && !has(a, "OK1A") && has(a, "\"more\":false"));
    g_free(a);
    a = ask(pub, "SEARCH cont=EU mode=FT8 snr_min=25 limit=200");
    check("SEARCH a continent + mode + SNR: OK1A's FT8 over 25 dB", rows_of(a) > 0 && !has(a, "DL2B") && !has(a, "\"CW\""));
    g_free(a);
    a = ask(pub, "SEARCH cont=EU call=DL2B* limit=200");
    check("SEARCH a continent and a call of another: nothing", rows_of(a) == 0);
    g_free(a);
    a = ask(pub, "SEARCH cont=OC");
    check("SEARCH a continent of no call: nothing", rows_of(a) == 0 && has(a, "\"ok\":true"));
    g_free(a);
    a = ask(pub, "SEARCH cont=XX");
    check("refused: a continent not of the six", has(a, "\"ok\":false"));
    g_free(a);
    a = ask(pub, "SEARCH call=O*");
    check("refused: a prefix of one character (public)", has(a, "\"ok\":false"));
    g_free(a);
    a = ask(pub, "SEARCH call=OK1A* unique=1 limit=200");
    check("SEARCH unique: OK1A*'s 15 calls, each once", rows_of(a) == 15 && has(a, "\"more\":false") && !has(a, "DL2B"));
    g_free(a);
    a = ask(pub, "SEARCH call=OK1A3 unique=1");
    check("SEARCH unique, a whole call: its newest spot", rows_of(a) == 1 && has(a, "\"OK1A3\""));
    g_free(a);
    a = ask(pub, "SEARCH band=40m unique=2");
    check("refused: unique not 0 or 1", has(a, "\"ok\":false"));
    g_free(a);
    check_unique(pub, "SEARCH band=40m", "a band, live rows");
    check_unique(pub, "SEARCH call=OK1A*", "a prefix, live rows");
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
    check("CALL: count, first and last, by band and mode, hours, series, recent",
          has(a, "\"n\":10") && has(a, "\"by\":[[\"40m\"") && has(a, "\"hours\":") && has(a, "\"recent\":") &&
          has(a, "\"series_s\":") && has(a, "\"series\":[["));
    g_free(a);
    /* SUMMARY: a search summed up (the hours of the day, band × mode, the series) */
    a = ask(pub, "SUMMARY mode=FT8");
    check("SUMMARY a mode alone: the hourly aggregate, 100 spots of 10 calls",
          has(a, "\"src\":\"hourly\"") && has(a, "\"n\":100,") && has(a, "\"calls\":10,") &&
          has(a, "\"by\":[[\"40m\",\"FT8\",100,") && has(a, "\"hours\":[[") && has(a, "\"series_s\":3600"));
    g_free(a);
    a = ask(pub, "SUMMARY cont=NA");
    check("SUMMARY a continent: the rows, DL2B's 150 spots of 15 calls",
          has(a, "\"src\":\"rows\"") && has(a, "\"n\":150,") && has(a, "\"calls\":15,") && has(a, "\"partial\":false"));
    g_free(a);
    a = ask(pub, "SUMMARY snr_min=12 snr_max=13");
    check("SUMMARY an SNR range: 30 spots, a mean between", has(a, "\"n\":30,") && has(a, "\"src\":\"rows\""));
    g_free(a);
    a = ask(pub, "SUMMARY call=OK1A3");
    check("SUMMARY a whole call: its 10 spots, 1 call", has(a, "\"n\":10,") && has(a, "\"calls\":1,"));
    g_free(a);
    a = ask(pub, "SUMMARY mode=XX");
    check("SUMMARY an unknown mode: nothing", has(a, "\"ok\":true") && has(a, "\"n\":0,") && has(a, "\"by\":[]"));
    g_free(a);
    a = ask(pub, "SUMMARY cont=XX");
    check("SUMMARY refused: an unknown continent", has(a, "\"ok\":false"));
    g_free(a);
    a = ask(pub, "SUMMARY call=O*");
    check("SUMMARY refused: a one-character start from outside", has(a, "\"ok\":false"));
    g_free(a);
    {
      /* the aggregate and the rows say the same: every spot has an SNR, so
       * snr_min=-99 reads the rows and passes them all */
      char *h = ask(pub, "SUMMARY band=40m"), *w = ask(pub, "SUMMARY band=40m snr_min=-99");
      const char *hh = strstr(h, "\"by\":"), *wh = strstr(w, "\"by\":");
      check("SUMMARY the aggregate = the rows (band × mode, hours, series)",
            has(h, "\"src\":\"hourly\"") && has(w, "\"src\":\"rows\"") && hh && wh &&
            has(h, "\"n\":300,") && has(w, "\"n\":300,") &&
            strcmp(strstr(h, "\"hours\":"), strstr(w, "\"hours\":")) == 0);
      g_free(h);
      g_free(w);
    }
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
    check("… and what was read of the call but not spotted, ±30 min", has(a, "\"candidates\":[[") && has(a, "\"own\""));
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
    a = ask(mgr, "CANDIDATES call=OK1* limit=10");
    check("CANDIDATES: the rows by call prefix, the reasons counted",
          has(a, "\"OK1ZZZ\"") && has(a, "\"unknown\"") && has(a, "\"by_why\":[[") && has(a, "\"own\",1"));
    g_free(a);
    a = ask(pub, "CANDIDATES");
    check("refused: CANDIDATES from the public helper", has(a, "no such request"));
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
    /* a full queue says no at once — the helper's thread held in the first
     * answer's callback, so nothing drains while the queue fills (200 PINGs
     * in a row raced the thread, which answered them as they came: the tag's
     * CI run 2026-12-24 refused none) */
    static Hold h;                       /* static: the thread still unlocks it after go */
    check("a held question taken", skim_hd_dbq_ask(pub, "PING", hold_done, &h));
    g_mutex_lock(&h.m);
    while (!h.in) { g_cond_wait(&h.c, &h.m); }
    g_mutex_unlock(&h.m);
    guint took = 0, refused = 0;
    for (guint i = 0; i < SKIM_HD_DBQ_QUEUE + 4; i++) {
      if (skim_hd_dbq_ask(pub, "PING", drop, NULL)) { took++; } else { refused++; }
    }
    g_mutex_lock(&h.m);
    h.go = TRUE;
    g_cond_broadcast(&h.c);
    g_mutex_unlock(&h.m);
    check("a full queue refuses at once", took == SKIM_HD_DBQ_QUEUE && refused == 4);
  }
  skim_hd_dbq_free(pub);
  skim_hd_dbq_free(mgr);

  printf("packed days: the same answers\n");
  {
    char *pdir = g_build_filename(dir, "pack", NULL);
    const SkimHdSpotDbOpts po = { .analysis = TRUE, .version = "test" };
    SkimHdSpotDb *pdb = skim_hd_spotdb_open(pdir, &po, &e);
    const gint64 d0 = now / 86400 - 6;
    for (guint d = 0; d < 6; d++) {
      for (guint i = 0; i < 400; i++) {
        SkimHdSpot s;
        memset(&s, 0, sizeof(s));
        s.t = (d0 + d) * 86400 + 3600 + (gint64)((i * 7919) % 80000);   /* not in time order */
        g_snprintf(s.call, sizeof(s.call), "%s%u", i % 3 ? "OK1B" : "SP9C", (i * 13 + d) % 40);
        g_strlcpy(s.mode, i % 4 ? "CW" : "FT8", sizeof(s.mode));
        s.freq_hz = (i % 2 ? 7010000 : 14010000) + i * 3;
        s.snr_db = (i % 9 == 0) ? NAN : (int)(i % 30) - 5;
        s.speed = i % 4 ? 22 : 0;
        if (i % 6 == 0) { s.phased = TRUE; s.phase_db = 1.5; s.phase_a_db = 2; s.ab_db = -1; s.share_a = 0.3; }
        s.nocq = i % 23 == 0;
        if (!(i % 4)) { g_strlcpy(s.msg, "CQ PACK", sizeof(s.msg)); }
        skim_hd_spotdb_add(pdb, &s, i % 2 ? "40m" : "20m", NULL);
      }
    }
    skim_hd_spotdb_flush(pdb, &e);
    SkimHdDbq *pq = skim_hd_dbq_new(exe, pdir, FALSE), *mq = skim_hd_dbq_new(exe, pdir, TRUE);
    const char *qs[] = {
      "SEARCH call=OK1B* limit=200", "SEARCH call=OK1B7", "SEARCH call=SP9C1 mode=FT8",
      "SEARCH band=40m mode=CW limit=200", "SEARCH call=OK1B* snr_min=10 limit=200", "SEARCH call=OK1* phased=1 limit=200",
      "SEARCH call=OK1B* nocq=1 limit=200", "SEARCH limit=37", "SEARCH band=40m snr_min=0 snr_max=5 limit=200",
      "SEARCH cont=AS limit=200", "SEARCH cont=EU mode=FT8 limit=200", "CALL call=OK1B3", "CALL call=SP9C0",
      "SEARCH call=OK1B* unique=1 limit=200", "SEARCH unique=1 limit=25", "SEARCH band=40m unique=1 snr_min=5 limit=30",
      "COUNTS", "COUNTS band=40m mode=CW", "COUNTS mode=FT8",
      "SUMMARY call=OK1B*", "SUMMARY cont=AS", "SUMMARY band=40m mode=CW", "SUMMARY mode=FT8 snr_min=0", NULL };
    char *before[24] = { 0 };
    for (guint k = 0; qs[k]; k++) { before[k] = ask(pq, qs[k]); }
    /* a page boundary deep in the old days */
    char *pg1 = ask(pq, "SEARCH call=OK1B* limit=150");
    const char *last = g_strrstr(pg1, "],[");
    gint64 lt = 0, lid = 0;
    if (last) { lid = g_ascii_strtoll(last + 3, NULL, 10); const char *c = strchr(last + 3, ','); if (c) lt = g_ascii_strtoll(c + 1, NULL, 10); }
    char *pl = g_strdup_printf("SEARCH call=OK1B* limit=100 before_t=%" G_GINT64_FORMAT " before_id=%" G_GINT64_FORMAT, lt, lid);
    char *page_before = ask(pq, pl);
    char *sid = g_strdup_printf("SPOT id=%u", 5);
    char *spot_before = ask(mq, sid);
    guint days = 0;
    check("pack 4 of the 6 days while the helpers run", skim_hd_spotdb_pack(pdb, (now / 86400 - 2) * 86400, &days, &e) && days == 4);
    char *info = ask(pq, "INFO");
    check("INFO: the packed part (blocks, spots, bytes, bytes a spot)",
          has(info, "\"packed\":{\"blocks\":") && has(info, "\"spots\":1600") && has(info, "\"live_spots\":800"));
    g_free(info);
    guint same = 0, n = 0;
    for (guint k = 0; qs[k]; k++, n++) {
      char *after = ask(pq, qs[k]);
      if (strcmp(before[k], after) == 0) { same++; }
      else { printf("    differs: %s\n      before %.300s\n      after  %.300s\n", qs[k], before[k], after); }
      g_free(after);
      g_free(before[k]);
    }
    check("every search, call history and count answers the same after packing", same == n);
    char *page_after = ask(pq, pl);
    if (strcmp(page_before, page_after)) { printf("    %s\n    before %.200s\n    after  %.200s\n", pl, page_before, page_after); }
    check("a page across the packed days the same", strcmp(page_before, page_after) == 0 && has(page_after, "\"OK1B"));
    char *spot_after = ask(mq, sid);
    check("SPOT of a packed spot: the same row", strcmp(spot_before, spot_after) == 0 && has(spot_after, "\"spot\":[[5,"));
    g_free(pg1); g_free(pl); g_free(page_before); g_free(page_after); g_free(sid); g_free(spot_before); g_free(spot_after);
    check_unique(pq, "SEARCH call=OK1B*", "a prefix across packed days");
    check_unique(pq, "SEARCH band=40m mode=CW", "band + mode across packed days");
    check_unique(pq, "SEARCH snr_min=20", "SNR, no call, across packed days");
    /* live rows older than the packed days (an import after a pack): a
     * call's newest is in a block, its live rows older */
    for (guint i = 0; i < 60; i++) {
      SkimHdSpot s;
      memset(&s, 0, sizeof(s));
      s.t = d0 * 86400 - 5000 + i;
      g_snprintf(s.call, sizeof(s.call), "%s%u", i % 2 ? "OK1B" : "SP9C", i % 40);
      g_strlcpy(s.mode, "CW", sizeof(s.mode));
      s.freq_hz = 7020000 + i;
      s.snr_db = 30;
      s.speed = 20;
      skim_hd_spotdb_add(pdb, &s, "40m", NULL);
    }
    /* and calls with old live rows only, older still: on the last pages,
     * after every call of the blocks */
    for (guint i = 0; i < 10; i++) {
      SkimHdSpot s;
      memset(&s, 0, sizeof(s));
      s.t = d0 * 86400 - 9000 + i;
      g_snprintf(s.call, sizeof(s.call), "OK1Z%u", i);
      g_strlcpy(s.mode, "CW", sizeof(s.mode));
      s.freq_hz = 7021000 + i;
      s.snr_db = 30;
      s.speed = 20;
      skim_hd_spotdb_add(pdb, &s, "40m", NULL);
    }
    skim_hd_spotdb_flush(pdb, &e);
    check_unique(pq, "SEARCH band=40m mode=CW", "old live rows under packed days");
    check_unique(pq, "SEARCH snr_min=29", "old live rows first by SNR");
    /* to the end of the packed days: each call's live rows are the old ones,
     * its newest is in a block (taken over the live row found first) */
    char *tq = g_strdup_printf("SEARCH band=40m mode=CW to=%" G_GINT64_FORMAT, (d0 + 4) * 86400 - 1);
    check_unique(pq, tq, "a call's newest in a block, older live rows");
    g_free(tq);
    skim_hd_dbq_free(pq);
    skim_hd_dbq_free(mq);
    skim_hd_spotdb_free(pdb);
    g_free(pdir);
  }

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
