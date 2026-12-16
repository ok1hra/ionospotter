/* Gate own-calls: IonoSpotter's own dictionary (own_calls.c) — hand-made
 * spots whose features are known, a day file written and read back, the
 * history that switches it on; with /var/tmp/skimmer-iq/own (days/,
 * cands.tsv, feats.ref — tools/pileup-sim/nn/own.py export / feats on
 * hra2's and hra3's own spots) the features of real candidates as own.py's,
 * bit for bit.
 *
 *   ionospotter-own-test                 the gate
 *   ionospotter-own-test DIR CANDS DAYS  "cand t ob … eeg" a line
 *                                        (CANDS: "cand<TAB>t" lines)
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/own_calls.h"
#include "test_tmp.h"

static int fails;

static void check(gboolean ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) { fails++; }
}

static void print_feats(SkimOwn *k, const char *cands, guint min_days) {
  FILE *f = fopen(cands, "r");
  if (!f) { g_printerr("%s: cannot read\n", cands); exit(2); }
  char line[256];
  while (fgets(line, sizeof line, f)) {
    char c[64], ts[64];
    if (sscanf(line, "%63s %63s", c, ts) != 2) { continue; }
    double v[SKIM_OWN_NF];
    printf("%s\t%s", c, ts);
    const gboolean ok = skim_own_feats(k, c, g_ascii_strtod(ts, NULL), min_days, v);
    for (int i = 0; i < SKIM_OWN_NF; i++) {
      if (ok) { printf("\t%.9g", (double)(float)v[i]); } else { printf("\tnan"); }
    }
    printf("\n");
  }
  fclose(f);
}

static gboolean feats_are(const double *v, const int *want) {
  for (int i = 0; i < SKIM_OWN_NF; i++) {
    if (v[i] != want[i]) { return FALSE; }
  }
  return TRUE;
}

static void synthetic(void) {
  SkimOwn *k = skim_own_new(30);
  const gint D = 20434;                          /* 2025-12-12 */
  const double T = D * 86400.0;
  check(skim_own_spot(k, T - 86400 + 60, "ok1hra", 7025.0, "CW"), "a CW spot taken (lower case too)");
  skim_own_spot(k, T - 86400 + 90, "OK1HRA", 7026.0, "CW");          /* the same band, the same day */
  skim_own_spot(k, T - 2 * 86400, "OK1HRA", 14025.0, "CW");         /* another band, another day   */
  skim_own_spot(k, T - 3 * 86400, "OK1HRA", 14074.0, "FT8");        /* a digital day               */
  skim_own_spot(k, T - 4 * 86400, "OK1HRA", 14085.0, "RTTY");       /* a day, neither              */
  skim_own_spot(k, T - 3 * 86400, "OK1BRA", 3525.0, "CW");          /* one changed                 */
  skim_own_spot(k, T - 4 * 86400, "OK1BRA", 3540.0, "JS8");
  skim_own_spot(k, T - 5 * 86400, "OK1HXY", 1830.0, "CW");          /* two changed                 */
  skim_own_spot(k, T - 5 * 86400, "OK1HXY", 7030.0, "CW");
  skim_own_spot(k, T - 5 * 86400, "OK1HXY", 10120.0, "CW");
  skim_own_spot(k, T - 6 * 86400, "OK1HRAX", 21030.0, "WSPR");      /* at the edge                 */
  skim_own_spot(k, T - 40 * 86400, "OK1HRB", 7025.0, "CW");         /* before the window           */
  skim_own_spot(k, T + 600, "OK1HRC", 7025.0, "CW");                /* the day itself: never       */
  check(!skim_own_spot(k, T, "CQCQ", 7025.0, "CW"), "a word with no digit is no call");
  check(!skim_own_spot(k, T, "OK1-RA", 7025.0, "CW"), "… nor one with a dash");
  for (gint d = D - 30; d < D - 6; d++) { skim_own_put(k, d, "DL1ABC", 0, FALSE); }
  double v[SKIM_OWN_NF];
  const double t = T + 3600;
  check(skim_own_feats(k, "OK1HRA", t, 7, v), "a dictionary of 30 days answers");
  const int want[SKIM_OWN_NF] = { 2, 4, 1, 1, 1, 3, 0, 0, 1 };
  check(feats_are(v, want), "OK1HRA: 2 CW bands, 4 days, 1 digital; OK1BRA 1/1, OK1HXY 3/0, OK1HRAX 0/1");
  const int zero[SKIM_OWN_NF] = { 0 };
  check(skim_own_feats(k, "ZZ9ZZZ", t, 7, v) && feats_are(v, zero), "a call nobody heard: all 0");
  check(skim_own_history(k, D) == 30, "history: 30 days with spots");
  check(!skim_own_feats(k, "OK1HRA", t, 31, v), "under the history asked for: no answer");
  /* a day to its file and back */
  char *dir = skim_test_tmpdir("own-XXXXXX", NULL);
  GError *e = NULL;
  check(skim_own_save_day(k, dir, D - 3, &e), "a day saved");
  char *p = g_build_filename(dir, "20251209.tsv", NULL);
  gchar *txt = NULL;
  check(g_file_get_contents(p, &txt, NULL, NULL) && strcmp(txt, "OK1BRA\t2\t0\nOK1HRA\t0\t1\n") == 0,
        "the file: the calls in order, CW mask, digital");
  g_free(txt);
  SkimOwn *k2 = skim_own_new(30);
  check(skim_own_load_dir(k2, dir) == 1, "… and read back");
  check(skim_own_history(k2, D) == 1, "… one day of history");
  const int back[SKIM_OWN_NF] = { 0, 1, 1, 1, 0, 0, 0, 0, 0 };
  check(skim_own_feats(k2, "OK1HRA", t, 1, v) && feats_are(v, back), "… its calls: OK1HRA digital, OK1BRA 80 m");
  g_unlink(p);
  g_free(p);
  g_rmdir(dir);
  g_free(dir);
  /* a day of the window grew: asked again, it counts */
  skim_own_spot(k, T - 86400 + 120, "OK1HRA", 18080.0, "CW");
  check(skim_own_feats(k, "OK1HRA", t, 7, v) && v[0] == 3, "a day of the window grew: asked again, 3 bands");
  skim_own_prune(k, D, 30);
  check(skim_own_feats(k, "OK1HRA", t, 7, v) && v[0] == 3 && v[5] == 3, "pruned: the window unchanged");
  skim_own_free(k2);
  skim_own_free(k);
}

/* real candidates against own.py: feats.ref is its output for cands.tsv */
static void fixture(const char *self) {
  const char *root = g_getenv("SKIM_OWN_FIXTURE");
  if (!root) { root = "/var/tmp/skimmer-iq/own"; }
  char *days = g_build_filename(root, "days", NULL);
  char *cands = g_build_filename(root, "cands.tsv", NULL);
  char *ref_p = g_build_filename(root, "feats.ref", NULL);
  char *ref = NULL;
  if (!g_file_get_contents(ref_p, &ref, NULL, NULL)) {
    printf("=== fixture: %s missing — skipped\n", root);
  } else {
    char *argv[] = { (char *)self, days, cands, "0", NULL };
    char *out = NULL;
    gint st = -1;
    g_spawn_sync(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, &out, NULL, &st, NULL);
    guint n = 0;
    for (const char *q = out; q && *q; q++) { n += *q == '\n'; }
    char *msg = g_strdup_printf("%s: the features of %u candidates as own.py's", root, n);
    check(st == 0 && out && strcmp(out, ref) == 0, msg);
    g_free(msg);
    g_free(out);
    g_free(ref);
  }
  g_free(ref_p);
  g_free(cands);
  g_free(days);
}

int main(int argc, char **argv) {
  if (argc == 4) {
    SkimOwn *k = skim_own_new(30);
    if (!skim_own_load_dir(k, argv[1])) { g_printerr("%s: no day files\n", argv[1]); return 2; }
    print_feats(k, argv[2], (guint)atoi(argv[3]));
    skim_own_free(k);
    return 0;
  }
  synthetic();
  fixture(argv[0]);
  printf("%s\n", fails ? "FAILED" : "PASSED");
  return fails ? 1 : 0;
}
