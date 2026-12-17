/* extcmp_test.c — gate "extcmp": the extractors' referee (headless/extcmp.c).
 *
 * Three extractors' spots and an RBN of our own making, on the wall clock's
 * current hour: a confirmed call, a bust (the RBN heard a call one letter
 * off), a held one (another call on the frequency, two skimmers), an
 * unconfirmed one, the station's own RBN spot left out, a spot made while
 * the link was not up yet let go, two spots 20 min apart one episode; then
 * the hour closes, its rows reach the JSON and the file, and a new handle
 * reads them back. Then the same hour once more with a restart in its
 * middle (extcmp-state.tsv): the spots waiting, the episode going on and the
 * RBN of before are taken back, the rows the same as without it. Then equal
 * conditions ("same"): the totals of the extractors that ran together, each
 * band-hour's stations for every one of them (gated: 0 of 1, not –), from the
 * next whole hour after a change of the set (extcmp-roles.tsv, read back by
 * a new handle), a role swapped no change; before the log, from the hourly
 * rows — another extractor in a role ends it, so does a shadow added.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

#include "headless/extcmp.h"
#include "test_tmp.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { g_printerr("FAIL %s:%d: ", __FILE__, __LINE__); g_printerr(__VA_ARGS__); \
                                       g_printerr("\n"); fails++; } } while (0)

static gboolean has(const char *json, const char *want) { return strstr(json, want) != NULL; }

int main(void) {
  char *dir = skim_test_tmpdir("extcmp-XXXXXX", NULL);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  const gint64 h = now - now % 3600;             /* the hour the handle starts in */
  /* logged in as OK1TST (its own RBN spots left out); the "RBN" a closed
   * port — the link's clock is the gate's own (skim_hd_extcmp_link) */
  SkimHdExtcmp *x = skim_hd_extcmp_new(dir, "OK1TST", "127.0.0.1:9");
  const char *const roles[3] = { "balanced", "v2", "gated" };
  skim_hd_extcmp_set_roles(x, "CW", roles);
  skim_hd_extcmp_link(x, h - 3600);

  /* the RBN: K1ABC on 14025.0, DL1XYZ heard as DL1XYX, two skimmers on OK2AA
   * at 14030.1, our own call's spot of ZZ1ZZ (left out) */
  skim_hd_extcmp_rbn(x, "W3LPL", "CW", "K1ABC", 14025.0, h + 100);
  skim_hd_extcmp_rbn(x, "DK8NE", "CW", "DL1XYX", 14040.0, h + 400);
  skim_hd_extcmp_rbn(x, "W3LPL", "CW", "OK2AA", 14030.1, h + 600);
  skim_hd_extcmp_rbn(x, "DK8NE", "CW", "OK2AA", 14030.2, h + 620);
  skim_hd_extcmp_rbn(x, "OK1TST", "CW", "ZZ1ZZ", 14050.0, h + 300);
  CHECK(1, "rbn");

  /* balanced: K1ABC (confirmed, twice — one episode), DL1XYZ (bust), W9XYZ
   * on OK2AA's frequency (held), ZZ1ZZ (unconfirmed: only our own spot) */
  skim_hd_extcmp_spot(x, 0, "balanced", "CW", "20m", "K1ABC", 14025200, h + 120);
  skim_hd_extcmp_spot(x, 0, "balanced", "CW", "20m", "K1ABC", 14025200, h + 120 + 1100);
  skim_hd_extcmp_spot(x, 0, "balanced", "CW", "20m", "DL1XYZ", 14040100, h + 410);
  skim_hd_extcmp_spot(x, 0, "balanced", "CW", "20m", "W9XYZ", 14030150, h + 610);
  skim_hd_extcmp_spot(x, 0, "balanced", "CW", "20m", "ZZ1ZZ", 14050000, h + 310);
  /* v2: K1ABC only; gated: nothing but a 40 m spot */
  skim_hd_extcmp_spot(x, 1, "v2", "CW", "20m", "K1ABC", 14025100, h + 900);
  skim_hd_extcmp_spot(x, 2, "gated", "CW", "40m", "K1ABC", 7025000, h + 900);

  skim_hd_extcmp_tick(x, h + 1800 + 1500);        /* judged, the hour still open */
  char *j = skim_hd_extcmp_json(x, "CW", 2, h + 1800 + 1500);
  CHECK(has(j, "\"hours\":[]"), "an open hour shows nothing: %s", j);
  g_free(j);

  const gint64 done = h + 3600 + 1200 + 1800;
  skim_hd_extcmp_tick(x, done);
  j = skim_hd_extcmp_json(x, "CW", 6, done);
  /* balanced: 4 episodes, 1 confirmed, 1 held, 1 bust, 1 unconfirmed; found 1 of 1 */
  CHECK(has(j, "\"balanced\":[[4,1,1,1,1,1,1]]"), "balanced: %s", j);
  CHECK(has(j, "\"v2\":[[1,1,0,0,0,1,1]]"), "v2: %s", j);
  /* gated on 40 m: confirmed nowhere (the RBN had K1ABC on 20 m only) */
  CHECK(has(j, "\"gated\":[[1,0,0,0,1,0,0]]"), "gated: %s", j);
  CHECK(has(j, "\"roles\":[\"balanced\",\"v2\",\"gated\"]"), "roles: %s", j);
  CHECK(has(j, "\"20m\":{"), "by band: %s", j);
  {
    char *w = g_strdup_printf("\"same\":{\"from\":%" G_GINT64_FORMAT ",\"why\":\"log\"", h);
    CHECK(has(j, w), "same: since the hour the log began with: %s", j);
    g_free(w);
  }
  /* gated had no row on 20 m: K1ABC there counts against it too */
  CHECK(has(j, "\"tot\":{\"balanced\":[4,1,1,1,1,1,1],\"v2\":[1,1,0,0,0,1,1],\"gated\":[1,0,0,0,1,0,1]}"),
        "same: every one each band-hour's stations: %s", j);
  CHECK(has(j, "\"basis\":[1]"), "same: the hour's stations: %s", j);
  CHECK(has(j, "\"gated\":[0,0,0,0,0,0,1]"), "same: gated on 20 m, 0 of 1: %s", j);
  g_free(j);
  char *sj = skim_hd_extcmp_status_json(x);
  CHECK(strcmp(sj, "{\"modes\":[\"CW\"]}") == 0, "status: %s", sj);
  g_free(sj);

  /* a spot while the link was down: let go, every extractor alike */
  skim_hd_extcmp_link(x, done + 100);
  skim_hd_extcmp_spot(x, 0, "balanced", "CW", "20m", "K1ABC", 14025000, done + 200);
  skim_hd_extcmp_rbn(x, "W3LPL", "CW", "K1ABC", 14025.0, done + 210);
  skim_hd_extcmp_tick(x, done + 2 * 3600 + 3600 * 2);
  j = skim_hd_extcmp_json(x, "CW", 12, done + 4 * 3600);
  CHECK(has(j, "\"balanced\":[[4,1,1,1,1,1,1]]"), "the spot of a link not up 10 min is not judged: %s", j);
  g_free(j);
  skim_hd_extcmp_free(x);

  /* the file: read back */
  SkimHdExtcmp *y = skim_hd_extcmp_new(dir, NULL, NULL);
  j = skim_hd_extcmp_json(y, "CW", 12, done + 4 * 3600);
  CHECK(has(j, "\"balanced\":[[4,1,1,1,1,1,1]]") && has(j, "\"modes\":[\"CW\"]"), "read back: %s", j);
  g_free(j);
  sj = skim_hd_extcmp_status_json(y);
  CHECK(strcmp(sj, "null") == 0, "no shadow running now: %s", sj);
  g_free(sj);
  skim_hd_extcmp_free(y);

  /* a restart in the hour's middle: nothing judged yet, the state on disk */
  char *dir2 = skim_test_tmpdir("extcmp-XXXXXX", NULL);
  SkimHdExtcmp *a = skim_hd_extcmp_new(dir2, "OK1TST", "127.0.0.1:9");
  skim_hd_extcmp_set_roles(a, "CW", roles);
  skim_hd_extcmp_link(a, h - 3600);
  skim_hd_extcmp_rbn(a, "W3LPL", "CW", "K1ABC", 14025.0, h + 100);
  skim_hd_extcmp_rbn(a, "DK8NE", "CW", "DL1XYX", 14040.0, h + 400);
  skim_hd_extcmp_rbn(a, "W3LPL", "CW", "OK2AA", 14030.1, h + 600);
  skim_hd_extcmp_spot(a, 0, "balanced", "CW", "20m", "K1ABC", 14025200, h + 120);
  skim_hd_extcmp_spot(a, 0, "balanced", "CW", "20m", "DL1XYZ", 14040100, h + 410);
  skim_hd_extcmp_spot(a, 0, "balanced", "CW", "20m", "W9XYZ", 14030150, h + 610);
  skim_hd_extcmp_spot(a, 0, "balanced", "CW", "20m", "ZZ1ZZ", 14050000, h + 310);
  skim_hd_extcmp_tick(a, h + 900);
  skim_hd_extcmp_free(a);                         /* the state saved */
  char *st = g_build_filename(dir2, "extcmp-state.tsv", NULL);
  CHECK(g_file_test(st, G_FILE_TEST_EXISTS), "no state written");
  char *stale = NULL;
  g_file_get_contents(st, &stale, NULL, NULL);
  /* the next run: a new extractor order, the episode going on, the RBN's
   * second skimmer on OK2AA after the restart */
  SkimHdExtcmp *b = skim_hd_extcmp_new(dir2, "OK1TST", "127.0.0.1:9");
  const char *const roles2[3] = { "gated", "v2", "balanced" };
  skim_hd_extcmp_set_roles(b, "CW", roles2);
  skim_hd_extcmp_link(b, h - 3600);
  skim_hd_extcmp_spot(b, 2, "gated", "CW", "40m", "K1ABC", 7025000, h + 900);
  skim_hd_extcmp_rbn(b, "DK8NE", "CW", "OK2AA", 14030.2, h + 620);
  skim_hd_extcmp_spot(b, 0, "balanced", "CW", "20m", "K1ABC", 14025200, h + 120 + 1100);
  skim_hd_extcmp_spot(b, 1, "v2", "CW", "20m", "K1ABC", 14025100, h + 900);
  skim_hd_extcmp_tick(b, done);
  j = skim_hd_extcmp_json(b, "CW", 6, done);
  CHECK(has(j, "\"balanced\":[[4,1,1,1,1,1,1]]"), "balanced over a restart: %s", j);
  CHECK(has(j, "\"v2\":[[1,1,0,0,0,1,1]]"), "v2 over a restart: %s", j);
  CHECK(has(j, "\"gated\":[[1,0,0,0,1,0,0]]"), "gated over a restart: %s", j);
  g_free(j);
  skim_hd_extcmp_free(b);
  /* a state too old (the hours between not watched): not taken — the run
   * before's spots, still waiting, give no row */
  char *dir3 = skim_test_tmpdir("extcmp-XXXXXX", NULL);
  char *st3 = g_build_filename(dir3, "extcmp-state.tsv", NULL);
  CHECK(stale != NULL, "no state to age");
  if (stale) {
    char *sl = strstr(stale, "\nS\t");
    CHECK(sl != NULL, "no S line: %s", stale);
    if (sl) {
      const gint64 old = g_ascii_strtoll(sl + 3, NULL, 10) - 3600;
      const char *tail = strchr(sl + 3, '\t');
      char *aged = g_strdup_printf("%.*s%" G_GINT64_FORMAT "%s", (int)(sl + 3 - stale), stale, old, tail);
      g_file_set_contents(st3, aged, -1, NULL);
      g_free(aged);
    }
  }
  char *f2;
  SkimHdExtcmp *c = skim_hd_extcmp_new(dir3, "OK1TST", "127.0.0.1:9");
  skim_hd_extcmp_set_roles(c, "CW", roles);
  skim_hd_extcmp_link(c, h - 3600);
  skim_hd_extcmp_tick(c, done);
  j = skim_hd_extcmp_json(c, "CW", 6, done);
  CHECK(has(j, "\"hours\":[]"), "an old state taken: %s", j);
  g_free(j);
  skim_hd_extcmp_free(c);
  g_unlink(st3);
  g_free(st3);
  f2 = g_build_filename(dir3, "extcmp.tsv", NULL);
  g_unlink(f2);
  g_free(f2);
  g_rmdir(dir3);
  g_free(dir3);
  g_free(stale);
  g_unlink(st);
  g_free(st);
  f2 = g_build_filename(dir2, "extcmp.tsv", NULL);
  g_unlink(f2);
  g_free(f2);
  g_rmdir(dir2);
  g_free(dir2);

  /* a change of the set: gated → strict an hour later; counted from the
   * next whole hour after it, gated left out of the totals (its line stays) */
  {
    char *d4 = skim_test_tmpdir("extcmp-XXXXXX", NULL);
    SkimHdExtcmp *e = skim_hd_extcmp_new(d4, "OK1TST", "127.0.0.1:9");
    skim_hd_extcmp_set_roles(e, "CW", roles);
    skim_hd_extcmp_link(e, h - 3600);
    skim_hd_extcmp_rbn(e, "W3LPL", "CW", "K1ABC", 14025.0, h + 100);
    skim_hd_extcmp_spot(e, 0, "balanced", "CW", "20m", "K1ABC", 14025200, h + 120);
    skim_hd_extcmp_spot(e, 1, "v2", "CW", "20m", "K1ABC", 14025200, h + 120);
    skim_hd_extcmp_spot(e, 2, "gated", "CW", "20m", "K1ABC", 14025200, h + 120);
    skim_hd_extcmp_tick(e, h + 600);
    const char *const swapped[3] = { "v2", "balanced", "gated" };   /* a swap: the same set */
    skim_hd_extcmp_set_roles(e, "CW", swapped);
    skim_hd_extcmp_tick(e, h + 900);
    const char *const roles3[3] = { "balanced", "v2", "strict-0.1" };
    skim_hd_extcmp_set_roles(e, "CW", roles3);
    skim_hd_extcmp_tick(e, h + 3600 + 600);          /* the change at h + 1 h 10 min */
    skim_hd_extcmp_spot(e, 0, "balanced", "CW", "20m", "DL1AA", 14021000, h + 3600 + 900);
    skim_hd_extcmp_rbn(e, "W3LPL", "CW", "K1ABC", 14025.0, h + 7200 + 100);
    skim_hd_extcmp_spot(e, 0, "balanced", "CW", "20m", "K1ABC", 14025200, h + 7200 + 120);
    skim_hd_extcmp_spot(e, 1, "v2", "CW", "20m", "K1ABC", 14025200, h + 7200 + 120);
    skim_hd_extcmp_spot(e, 2, "strict-0.1", "CW", "20m", "K1ABC", 14025200, h + 7200 + 120);
    const gint64 done2 = h + 7200 + 3600 + 1200 + 1800;
    skim_hd_extcmp_tick(e, done2);
    j = skim_hd_extcmp_json(e, "CW", 6, done2);
    char *w = g_strdup_printf("\"same\":{\"from\":%" G_GINT64_FORMAT ",\"why\":\"set\",\"set_at\":%" G_GINT64_FORMAT
                              ",\"roles\":[\"balanced\",\"v2\",\"strict\"]", h + 7200, h + 4200);
    CHECK(has(j, w), "a change: from the next whole hour, the new set: %s", j);
    CHECK(has(j, "\"tot\":{\"balanced\":[1,1,0,0,0,1,1],\"v2\":[1,1,0,0,0,1,1],\"strict\":[1,1,0,0,0,1,1]}"),
          "a change: the hours before it not counted: %s", j);
    CHECK(has(j, "\"basis\":[null,null,1]"), "a change: the hours before it no basis: %s", j);
    CHECK(has(j, "\"gated\":[[1,1,0,0,0,1,1],null,null]"), "a change: gated's line stays: %s", j);
    g_free(j);
    skim_hd_extcmp_free(e);
    SkimHdExtcmp *e2 = skim_hd_extcmp_new(d4, NULL, NULL);   /* the log read back */
    j = skim_hd_extcmp_json(e2, "CW", 6, done2);
    CHECK(has(j, w), "a change read back: %s", j);
    g_free(j);
    g_free(w);
    skim_hd_extcmp_free(e2);
    g_free(d4);
  }
  /* before the log: the hourly rows — strict and v2 (no shadow 2), then
   * gated added, then v2.1 → learned in shadow 1's role; versions one
   * extractor */
  {
    char *d5 = skim_test_tmpdir("extcmp-XXXXXX", NULL);
    GString *t = g_string_new("# extcmp v1\n");
    for (int k = 9; k >= 1; k--) {
      const gint64 hr = h - k * 3600;
      const char *r0 = k >= 7 ? "strict" : "strict-0.1", *r1 = k >= 7 ? "v2" : k >= 4 ? "v2.1" : "learned-0.1o";
      g_string_append_printf(t, "%" G_GINT64_FORMAT "\tCW\t20m\t%s\t0\t5\t4\t0\t1\t0\t4\t5\n", hr, r0);
      g_string_append_printf(t, "%" G_GINT64_FORMAT "\tCW\t20m\t%s\t1\t5\t5\t0\t0\t0\t5\t5\n", hr, r1);
      if (k <= 6) { g_string_append_printf(t, "%" G_GINT64_FORMAT "\tCW\t20m\tgated\t2\t4\t4\t0\t0\t0\t4\t5\n", hr); }
    }
    char *tf = g_build_filename(d5, "extcmp.tsv", NULL);
    g_file_set_contents(tf, t->str, -1, NULL);
    g_string_free(t, TRUE);
    g_free(tf);
    SkimHdExtcmp *r = skim_hd_extcmp_new(d5, NULL, NULL);
    j = skim_hd_extcmp_json(r, "CW", 24, h);
    char *w = g_strdup_printf("\"same\":{\"from\":%" G_GINT64_FORMAT ",\"why\":\"rows\",\"set_at\":0,"
                        "\"roles\":[\"strict\",\"learned\",\"gated\"]", h - 3 * 3600);
    CHECK(has(j, w), "rows: learned in shadow 1's role ends v2's time: %s", j);
    CHECK(has(j, "\"tot\":{\"strict\":[15,12,0,3,0,12,15],\"learned\":[15,15,0,0,0,15,15],\"gated\":[12,12,0,0,0,12,15]}"),
          "rows: three hours counted: %s", j);
    g_free(w);
    g_free(j);
    j = skim_hd_extcmp_json(r, "CW", 24, h - 4 * 3600 + 1800);
    w = g_strdup_printf("\"same\":{\"from\":%" G_GINT64_FORMAT ",\"why\":\"rows\",\"set_at\":0,"
                        "\"roles\":[\"strict\",\"v2\",\"gated\"]", h - 5 * 3600);
    CHECK(has(j, w), "rows: gated added — from the hour after its first (strict and strict-0.1 one): %s", j);
    g_free(w);
    g_free(j);
    skim_hd_extcmp_free(r);
    g_free(d5);
  }

  char *f = g_build_filename(dir, "extcmp.tsv", NULL);
  g_unlink(f);
  g_free(f);
  f = g_build_filename(dir, "extcmp-state.tsv", NULL);
  g_unlink(f);
  g_free(f);
  g_rmdir(dir);
  g_free(dir);
  if (fails) {
    g_printerr("extcmp: %d failed\n", fails);
    return 1;
  }
  printf("extcmp: OK\n");
  return 0;
}
