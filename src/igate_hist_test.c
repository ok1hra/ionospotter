/*
 * ionospotter-igate-hist-test — what the igate sent, kept by the UTC day
 * (src/headless/igate_hist.h).
 *
 * A new file (since = its first start); counts into their UTC day either side
 * of midnight; a reopen with everything there and the file a line a day again;
 * a torn last line (one frame lost, no more) and an append after it; two
 * threads at once; a file not ours set aside; one that cannot be read left
 * alone; the JSON: the newest day first, its cap, the totals of every day.
 * The messages: a frame's services under one, the newest hundred to each
 * service, over a restart, a torn line, a file of before the ids; an APRS
 * message's text only at home.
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
  skim_igate_hist_json(h, o, FALSE);
  return g_string_free(o, FALSE);
}

/* the "messages" alone, as home or a visitor from outside gets them */
static char *messages(SkimIgateHist *h, gboolean pub) {
  GString *o = g_string_new(NULL);
  skim_igate_hist_json(h, o, pub);
  const char *p = strstr(o->str, "\"messages\":");
  char *r = p ? g_strndup(p + 11, strlen(p + 11) - 1) : g_strdup("none");
  g_string_free(o, TRUE);
  return r;
}

static void is_messages(const char *what, SkimIgateHist *h, gboolean pub, const char *want) {
  char *j = messages(h, pub);
  check(what, !strcmp(j, want), j);
  g_free(j);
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
          ",\"igate\":{\"since\":1798243100,\"total\":[0,0,0,0,0],\"last\":[null,null,null,null,null],\"days\":[],\"messages\":[]}");
  skim_igate_hist_add(h, SKIM_IGATE_SENT_APRS_OHF, D26 - 1);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_APRS_OHF, D26);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_APRS_JS8, D26 + 5);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_APRS_JS8, D26 + 9);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_OHFD, D26 + 10);
  skim_igate_hist_add(h, SKIM_IGATE_SENT_OHFD_HAD, D26 + 11);
  static const char *const WANT =
    ",\"igate\":{\"since\":1798243100,\"total\":[2,2,0,1,1],\"last\":[1798243200,1798243209,null,1798243210,1798243211],"
    "\"days\":[[\"2026-12-26\",1,2,0,1,1],[\"2026-12-25\",1,0,0,0,0]],\"messages\":[]}";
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

  /* the messages, in a file of their own beside the counts' */
#define ID1 G_GINT64_CONSTANT(1798243201000001)
#define ID2 G_GINT64_CONSTANT(1798243203000002)
  char *pp = g_build_filename(dir, "igate-packets.tsv", NULL);
  h = skim_igate_hist_open(path, D26);
  check("no message yet: no file for them", !g_file_test(pp, G_FILE_TEST_EXISTS), NULL);
  skim_igate_hist_message(h, SKIM_IGATE_SENT_APRS_OHF, ID1, D26 + 1, "NT7S-11>APOHF1,qAO,OK1HRA-10:!4503.75N/12307.50W-\"a\\b\"");
  skim_igate_hist_message(h, SKIM_IGATE_SENT_APRS_JS8, 0, D26 + 2, "OK2ABC>APJ8CL,qAO,OK1HRA-10::SMSGTE   :@5551234 hi: there");
  skim_igate_hist_message(h, SKIM_IGATE_SENT_OHFD, ID2, D26 + 3, "{\"tx_call\":\"VK3ABC\"}");
  skim_igate_hist_message(h, SKIM_IGATE_SENT_OHFD_HAD, ID1, D26 + 16, "{\"tx_call\":\"NT7S\",\"tx_ssid\":11}");   /* the first try failed */
  skim_igate_hist_message(h, SKIM_IGATE_SENT_SONDEHUB, ID2, D26 + 4, "[{\"payload_callsign\":\"VK3ABC\"}]");
  skim_igate_hist_message(h, SKIM_IGATE_SENT_APRS_OHF, 0, D26 + 5, NULL);
  skim_igate_hist_message(h, SKIM_IGATE_SENT_N, 0, D26 + 5, "no kind");
#define M_BALLOON "[1798243203,[2,\"[{\\\"payload_callsign\\\":\\\"VK3ABC\\\"}]\"],[3,\"{\\\"tx_call\\\":\\\"VK3ABC\\\"}\"]]"
#define M_FIRST   "[1798243201,[0,\"NT7S-11>APOHF1,qAO,OK1HRA-10:!4503.75N/12307.50W-\\\"a\\\\b\\\"\"]," \
                  "[4,\"{\\\"tx_call\\\":\\\"NT7S\\\",\\\"tx_ssid\\\":11}\"]]"
  static const char *const HOME =
    "[" M_BALLOON ",[1798243202,[1,\"OK2ABC>APJ8CL,qAO,OK1HRA-10::SMSGTE   :@5551234 hi: there\"]]," M_FIRST "]";
  is_messages("the messages: the newest first, each with every service it went to", h, FALSE, HOME);
  is_messages("… from outside an APRS message without its text", h, TRUE,
              "[" M_BALLOON ",[1798243202,[1,\"OK2ABC>APJ8CL,qAO,OK1HRA-10::SMSGTE   :\"]]," M_FIRST "]");
  skim_igate_hist_free(h);
  h = skim_igate_hist_open(path, D26);
  is_messages("… there after a restart, the same ones one", h, FALSE, HOME);
  skim_igate_hist_message(h, SKIM_IGATE_SENT_APRS_OHF, 0, D26 + 4, "W7AW-9>APOHF1,qAO,OK1HRA-10:>hello");
  skim_igate_hist_free(h);
  t = NULL;
  g_file_get_contents(pp, &t, &n, NULL);
  g_file_set_contents(pp, t, (gssize)n - 3, NULL);
  g_free(t);
  h = skim_igate_hist_open(path, D26);
  is_messages("… a torn last line: only that message lost", h, FALSE, HOME);
  for (guint i = 0; i < 1250; i++) {
    char *l = g_strdup_printf("N0AAA>APOHF1,qAO,OK1HRA-10:>%u", i);
    skim_igate_hist_message(h, SKIM_IGATE_SENT_APRS_OHF, D26 * G_GINT64_CONSTANT(1000000) + i, D26 + 100 + i, l);
    g_free(l);
  }
  check("1250 more: the file written anew on the way", lines(pp) < 400, NULL);
  skim_igate_hist_free(h);
  h = skim_igate_hist_open(path, D26);
  check("… and at the start the newest hundred, and what went to the others", lines(pp) == 2 + SKIM_IGATE_MESSAGES + 4, NULL);
  j = messages(h, FALSE);
  guint np = 0;
  for (const char *p = j; (p = strstr(p, "N0AAA")); p++) { np++; }
  check("… the page gets those", np == SKIM_IGATE_MESSAGES &&
        g_str_has_prefix(j, "[[1798244549,[0,\"N0AAA>APOHF1,qAO,OK1HRA-10:>1249\"]]"), j);
  check("… a message that is among the last of one service: whole, the packets do not push it out",
        g_str_has_suffix(j, "," M_BALLOON "," M_FIRST "]"), j);
  g_free(j);
  skim_igate_hist_free(h);

  /* as a version before the ids wrote it (and a kind nobody knows) */
  g_file_set_contents(pp, "# ionospotter igate packets v1\n# unix s\tkind (0 from OHF, 1 from JS8)\tthe packet\n"
                      "1798243300\t0\tA1A>X:>one\n1798243300\t0\tB1B>X:>two\n1798243301\t9\twhat\n1798243302\t1\tC1C>X:>three\n", -1, NULL);
  h = skim_igate_hist_open(path, D26);
  is_messages("a file without the ids: each packet a message", h, FALSE,
              "[[1798243302,[1,\"C1C>X:>three\"]],[1798243300,[0,\"B1B>X:>two\"]],[1798243300,[0,\"A1A>X:>one\"]]]");
  skim_igate_hist_free(h);
  g_free(pp);

  skim_igate_hist_message(NULL, SKIM_IGATE_SENT_APRS_OHF, 0, D26, ">");
  skim_igate_hist_add(NULL, SKIM_IGATE_SENT_OHFD, D26);   /* no history: nothing */
  is_json("none: nothing in stats.json", NULL, "");
  g_free(old);
  g_free(path);
  g_free(dir);
  printf("igate-hist: %d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
