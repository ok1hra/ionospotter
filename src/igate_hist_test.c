/*
 * ionospotter-igate-hist-test — what the igate sent, kept by the UTC day
 * (src/headless/igate_hist.h).
 *
 * A new file (since = its first start); counts into their UTC day either side
 * of midnight; a reopen with everything there and the file a line a day again;
 * a torn last line (one frame lost, no more) and an append after it; two
 * threads at once; a file not ours set aside; one that cannot be read left
 * alone; the JSON: the newest day first, its cap, the totals of every day.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "headless/igate_hist.h"
#include "test_tmp.h"

static int fails, checks;
static void check(const char *what, int ok, const char *got) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok && got) { printf("       got %s\n", got); }
}

static char *json(SkimIgateHist *h) {
  GString *o = g_string_new(NULL);
  skim_igate_hist_json(h, o);
  return g_string_free(o, FALSE);
}

static void is_json(const char *what, SkimIgateHist *h, const char *want) {
  char *j = json(h);
  check(what, !strcmp(j, want), j);
  g_free(j);
}

static guint lines(const char *path) {
  char *t = NULL;
  guint n = 0;
  if (g_file_get_contents(path, &t, NULL, NULL)) {
    for (const char *p = t; *p; p++) { n += *p == '\n'; }
  }
  g_free(t);
  return n;
}

#define D26 1798243200                         /* 2026-12-26 00:00:00 UTC */

static gpointer adder(gpointer u) {
  for (guint i = 0; i < 500; i++) { skim_igate_hist_add(u, SKIM_IGATE_SENT_SONDEHUB, D26 + 86400 + i); }
  return NULL;
}

int main(void) {
  char *dir = skim_test_tmpdir("igate-hist-XXXXXX", NULL);
  char *path = g_build_filename(dir, "igate-hist.tsv", NULL);

  SkimIgateHist *h = skim_igate_hist_open(path, D26 - 100);
  is_json("a new one: since its start, nothing sent", h,
          ",\"igate\":{\"since\":1798243100,\"total\":[0,0,0,0,0],\"last\":[null,null,null,null,null],\"days\":[]}");
  skim_igate_hist_add(h, SKIM_IGATE_SENT_APRS_OHF, D26 - 1);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_APRS_OHF, D26);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_APRS_JS8, D26 + 5);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_APRS_JS8, D26 + 9);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_OHFD, D26 + 10);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_OHFD_HAD, D26 + 11);
  static const char *const WANT =
    ",\"igate\":{\"since\":1798243100,\"total\":[2,2,0,1,1],\"last\":[1798243200,1798243209,null,1798243210,1798243211],"
    "\"days\":[[\"2026-12-26\",1,2,0,1,1],[\"2026-12-25\",1,0,0,0,0]]}";
  is_json("each into its UTC day, the newest first", h, WANT);
  check("the file: a line a frame since the start", lines(path) == 2 + 6, NULL);
  skim_igate_hist_free(h);

  h = skim_igate_hist_open(path, D26 + 3600);          /* the next start */
  is_json("after a restart: all of it, since the first start", h, WANT);
  check("the file: a line a day again", lines(path) == 2 + 2, NULL);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_APRS_OHF, D26 + 4000);
  skim_igate_hist_free(h);

  /* the last line torn (a power cut): that frame lost, the day's others there */
  char *t = NULL;
  gsize n = 0;
  g_file_get_contents(path, &t, &n, NULL);
  g_file_set_contents(path, t, (gssize)n - 4, NULL);
  g_free(t);
  h = skim_igate_hist_open(path, D26 + 5000);
  is_json("a torn last line: only its frame lost", h, WANT);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_APRS_OHF, D26 + 6000);
  skim_igate_hist_free(h);
  h = skim_igate_hist_open(path, D26 + 7000);
  char *j = json(h);
  check("… and what came after it kept", strstr(j, "\"total\":[3,2,0,1,1]") != NULL, j);
  g_free(j);

  /* two of the igate's threads at once */
  GThread *a = g_thread_new("a", adder, h), *b = g_thread_new("b", adder, h);
  g_thread_join(a);
  g_thread_join(b);
  skim_igate_hist_free(h);
  h = skim_igate_hist_open(path, D26 + 90000);
  j = json(h);
  check("two threads at once: every one of the 1000 kept", strstr(j, "\"total\":[3,2,1000,1,1]") != NULL &&
        strstr(j, "\"days\":[[\"2026-12-27\",0,0,1000,0,0],[\"2026-12-26\"") != NULL, j);
  g_free(j);
  skim_igate_hist_free(h);

  /* more days than the page gets: the newest of them, the totals of all */
  GString *f = g_string_new("# ionospotter igate v1\tsince\t1600000000\n");
  for (guint i = 0; i < 450; i++) {
    GDateTime *d = g_date_time_new_from_unix_utc(D26 - (gint64)i * 86400);
    char *s = g_date_time_format(d, "%Y-%m-%d");
    g_string_append_printf(f, "%s\t1\t0\t2\t0\t0\t%d\t0\t%d\t0\t0\n", s, 1600000001, 1600000002);
    g_free(s);
    g_date_time_unref(d);
  }
  g_string_append(f, "2026-13-40\t9\t9\t9\t9\t9\t0\t0\t0\t0\t0\n2026-12-26\t7\n");   /* no day, a short line */
  g_file_set_contents(path, f->str, -1, NULL);
  g_string_free(f, TRUE);
  h = skim_igate_hist_open(path, D26);
  j = json(h);
  guint days = 0;
  for (const char *p = j; (p = strstr(p, "[\"")); p += 2) { days++; }
  check("450 days: the newest 400 to the page, the totals of all 450",
        days == SKIM_IGATE_HIST_DAYS && strstr(j, "\"since\":1600000000,\"total\":[450,0,900,0,0]") != NULL &&
        strstr(j, "\"days\":[[\"2026-12-26\",1,0,2,0,0]") != NULL, j);
  g_free(j);
  skim_igate_hist_free(h);

  /* not ours: set aside, counting anew */
  g_file_set_contents(path, "hello\n", -1, NULL);
  g_test_expect_message(NULL, G_LOG_LEVEL_WARNING, "igate: * is not this version's: kept as *");
  h = skim_igate_hist_open(path, D26);
  g_test_assert_expected_messages();
  char *old = g_strconcat(path, ".old", NULL);
  t = NULL;
  check("a file not ours: set aside, not written over", g_file_get_contents(old, &t, NULL, NULL) && !strcmp(t, "hello\n"), t);
  g_free(t);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_OHFD, D26);
  skim_igate_hist_free(h);
  h = skim_igate_hist_open(path, D26);
  j = json(h);
  check("… and counting anew", strstr(j, "\"total\":[0,0,0,1,0]") != NULL, j);
  g_free(j);
  skim_igate_hist_free(h);

  /* there but not to be read (root reads everything: skipped): never written over */
  if (geteuid() != 0) {
    g_chmod(path, 0);
    g_test_expect_message(NULL, G_LOG_LEVEL_WARNING, "igate: *what is sent is not kept");
    h = skim_igate_hist_open(path, D26 + 50);
    g_test_assert_expected_messages();
    skim_igate_hist_add(h, SKIM_IGATE_SENT_OHFD, D26 + 60);
    j = json(h);
    check("a file it cannot read: counted while it runs", strstr(j, "\"total\":[0,0,0,1,0]") != NULL, j);
    g_free(j);
    skim_igate_hist_free(h);
    g_chmod(path, 0644);
    h = skim_igate_hist_open(path, D26);
    j = json(h);
    check("… and the file left as it was", strstr(j, "\"total\":[0,0,0,1,0],\"last\":[null,null,null,1798243200,null]") != NULL, j);
    g_free(j);
    skim_igate_hist_free(h);
  }
  skim_igate_hist_add(NULL, SKIM_IGATE_SENT_OHFD, D26);   /* no history: nothing */
  is_json("none: nothing in stats.json", NULL, "");
  g_free(old);
  g_free(path);
  g_free(dir);
  printf("igate-hist: %d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
