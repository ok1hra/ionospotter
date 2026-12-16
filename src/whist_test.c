/*
 * ionospotter-whist-test — the cluster's workers' machines in the hub's
 * history (src/headless/whist.h).
 *
 * A worker's minutes in the minute ring, a bucket of two minutes: the CPU
 * the mean, the temperature and the IQ lost the worst, the CPUs the last; a
 * minute not known (NAN) leaves its bucket null; the quarter-hour ring holds
 * them too; a worker without a record in the window is left out; a name
 * that could be a path is refused; saved and loaded again, the same answer.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "headless/whist.h"
#include "test_tmp.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

static char *json(SkimHdWhist *w, gint64 t0, guint step, guint res, guint n) {
  GString *o = g_string_new(NULL);
  skim_hd_whist_json(w, o, t0, step, res, n);
  return g_string_free(o, FALSE);
}

int main(void) {
  char *dir = skim_test_tmpdir("skim-whist-XXXXXX", NULL);
  char *wd = g_build_filename(dir, "workers", NULL);
  SkimHdWhist *w = skim_hd_whist_new(wd);
  const gint64 m0 = 29600040;                  /* a unix minute, divisible by 15 and 60 */
  const float a[SKIM_WH_N] = { 100, 20, 60, 0.0f, 8 }, b[SKIM_WH_N] = { 300, 40, 75, 0.5f, 8 },
              c[SKIM_WH_N] = { NAN, NAN, NAN, NAN, NAN }, d[SKIM_WH_N] = { 50, 0, 58, 0, 4 };
  skim_hd_whist_put(w, "pc2", m0, a);
  skim_hd_whist_put(w, "pc2", m0 + 1, b);
  skim_hd_whist_put(w, "pc2", m0 + 2, c);
  skim_hd_whist_put(w, "pc2", m0 + 3, d);
  skim_hd_whist_put(w, "../x", m0, a);
  skim_hd_whist_put(w, "pc9", m0 - 600, a);    /* outside the window below */

  char *j = json(w, m0 * 60, 2, 1, 3);
  const char *want =
    ",\"workers\":{\"pc2\":{\"cpu\":[200,50,null],\"cpu_helpers\":[30,0,null],\"cpu_temp\":[75,58,null],"
    "\"lost\":[0.5,0,null],\"cpus\":[8,4,null]}}";
  check("two-minute buckets: CPU the mean, temperature and lost the worst, CPUs the last; NAN known as nothing",
        strcmp(j, want) == 0);
  if (strcmp(j, want) != 0) { printf("    got  %s\n    want %s\n", j, want); }
  check("… pc9 (no record in the window) and \"../x\" (refused) left out", !strstr(j, "pc9") && !strstr(j, "../x"));
  g_free(j);
  j = json(w, m0 * 60, 15, 15, 1);
  check("the quarter-hour ring: the four minutes in one bucket",
        strcmp(j, ",\"workers\":{\"pc2\":{\"cpu\":[150],\"cpu_helpers\":[20],\"cpu_temp\":[75],\"lost\":[0.5],\"cpus\":[4]}}") == 0);
  g_free(j);
  j = json(w, (m0 + 100) * 60, 1, 1, 5);
  check("a window without any record: nothing at all", j[0] == '\0');
  g_free(j);

  char *before = json(w, m0 * 60, 2, 1, 3);
  GError *e = NULL;
  check("saved", skim_hd_whist_save(w, &e));
  g_clear_error(&e);
  skim_hd_whist_free(w);
  char *f = g_build_filename(wd, "pc2.bin", NULL);
  check("a file a worker (pc2.bin)", g_file_test(f, G_FILE_TEST_IS_REGULAR));
  g_free(f);
  w = skim_hd_whist_new(wd);
  char *after = json(w, m0 * 60, 2, 1, 3);
  check("loaded again: the same answer", strcmp(before, after) == 0);
  g_free(before);
  g_free(after);
  skim_hd_whist_free(w);

  char *rm = g_strdup_printf("rm -rf '%s'", dir);
  if (system(rm) != 0) { /* left in /tmp */ }
  g_free(rm);
  g_free(wd);
  g_free(dir);
  printf("%d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
