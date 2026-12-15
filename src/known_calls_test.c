/* Gate known-calls: the air's dictionary (known_calls.c) — hand-made calls
 * whose features are known, a day file written and read back, the history
 * that switches it on; with /var/tmp/skimmer-iq/known (days/, cands.tsv,
 * feats.ref — tools/pileup-sim/nn/known.py export / feats on the RBN's
 * archives) the features of real candidates as known.py's, bit for bit.
 *
 *   ionospotter-known-test                 the gate
 *   ionospotter-known-test DIR CANDS DAYS  "cand t kn ke1 ke2 kedge" a line
 *                                          (CANDS: "cand<TAB>t" lines)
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

#include "engine/known_calls.h"

static int fails;

static void check(gboolean ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) { fails++; }
}

static void print_feats(SkimKnown *k, const char *cands, double min_days) {
  FILE *f = fopen(cands, "r");
  if (!f) { g_printerr("%s: cannot read\n", cands); exit(2); }
  char line[256];
  while (fgets(line, sizeof line, f)) {
    char c[64], ts[64];
    if (sscanf(line, "%63s %63s", c, ts) != 2) { continue; }
    double v[SKIM_KNOWN_NF];
    if (!skim_known_feats(k, c, g_ascii_strtod(ts, NULL), min_days, v)) {
      printf("%s\t%s\tnan\tnan\tnan\tnan\n", c, ts);
      continue;
    }
    printf("%s\t%s", c, ts);
    for (int i = 0; i < SKIM_KNOWN_NF; i++) { printf("\t%.9g", (double)(float)v[i]); }
    printf("\n");
  }
  fclose(f);
}

static gboolean feq(double a, double n) { return (float)a == (float)log1p(n); }

static void synthetic(void) {
  SkimKnown *k = skim_known_new(30);
  const gint D = 20434;                          /* 2025-12-12 */
  skim_known_add(k, D - 1, "OK1HRA", 9);
  skim_known_add(k, D - 2, "OK1HRA", 1);
  skim_known_add(k, D - 3, "OK1HR", 4);          /* one deleted; at the edge          */
  skim_known_add(k, D - 3, "OK1BRA", 20);        /* one changed                       */
  skim_known_add(k, D - 4, "OK1HRAX", 7);        /* one inserted; at the edge        */
  skim_known_add(k, D - 5, "OK1HXY", 30);        /* two changed                       */
  skim_known_add(k, D - 5, "1HRA", 50);          /* two shorter: at the edge; 2 edits — under 5 chars */
  skim_known_add(k, D - 40, "OK1HRB", 999);      /* before the window                 */
  skim_known_add(k, D, "OK1HRC", 999);           /* the day itself: never             */
  for (gint d = D - 30; d < D; d++) { skim_known_cover(k, d, 86400); }
  double v[SKIM_KNOWN_NF];
  const double t = D * 86400.0 + 3600;
  check(skim_known_feats(k, "OK1HRA", t, 7, v), "a dictionary of 30 days answers");
  check(feq(v[0], 10), "kn: the call's own spots of the days before (10)");
  check(feq(v[1], 20), "ke1: the best call one edit away (OK1BRA 20; OK1HRC is the day's own)");
  check(feq(v[2], 30), "ke2: the best call two edits away, both of 5+ (OK1HXY 30, not 1HRA)");
  check(feq(v[3], 50), "kedge: the best call at its edges (1HRA 50)");
  check(skim_known_feats(k, "ZZ9ZZZ", t, 7, v) && v[0] == 0 && v[1] == 0 && v[2] == 0 && v[3] == 0,
        "a call nobody heard: all 0");
  check(fabs(skim_known_history(k, D) - 30) < 1e-9, "history: 30 days");
  check(!skim_known_feats(k, "OK1HRA", t, 31, v), "under the history asked for: no answer");
  /* a day to its file and back */
  char *dir = g_dir_make_tmp("known-XXXXXX", NULL);
  GError *e = NULL;
  check(skim_known_save_day(k, dir, D - 3, &e), "a day saved");
  SkimKnown *k2 = skim_known_new(30);
  check(skim_known_load_dir(k2, dir) == 1, "… and read back");
  check(fabs(skim_known_history(k2, D) - 1) < 1e-9, "… its seconds too");
  check(skim_known_feats(k2, "OK1HRA", t, 0.5, v) && feq(v[0], 0) && feq(v[1], 20) && feq(v[3], 4),
        "… its calls: OK1BRA 20, OK1HR 4");
  char *p = g_build_filename(dir, "20251209.tsv", NULL);
  gchar *txt = NULL;
  check(g_file_get_contents(p, &txt, NULL, NULL) && strcmp(txt, "# seconds 86400\nOK1BRA\t20\nOK1HR\t4\n") == 0,
        "the file: seconds, then the calls in order");
  g_free(txt);
  g_unlink(p);
  g_free(p);
  g_rmdir(dir);
  g_free(dir);
  /* a day added inside the window: asked again, it counts */
  skim_known_add(k, D - 1, "OK1HRA", 5);
  check(skim_known_feats(k, "OK1HRA", t, 7, v) && feq(v[0], 15), "a day of the window grew: asked again, 15");
  skim_known_prune(k, D, 30);
  check(skim_known_feats(k, "OK1HRA", t, 7, v) && feq(v[0], 15) && feq(v[3], 50), "pruned: the window unchanged");
  skim_known_free(k2);
  skim_known_free(k);
}

/* real candidates against known.py: feats.ref is its output for cands.tsv */
static void fixture(const char *self) {
  const char *root = g_getenv("SKIM_KNOWN_FIXTURE");
  if (!root) { root = "/var/tmp/skimmer-iq/known"; }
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
    char *msg = g_strdup_printf("%s: the features of %u candidates as known.py's", root, n);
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
    SkimKnown *k = skim_known_new(30);
    if (!skim_known_load_dir(k, argv[1])) { g_printerr("%s: no day files\n", argv[1]); return 2; }
    print_feats(k, argv[2], g_ascii_strtod(argv[3], NULL));
    skim_known_free(k);
    return 0;
  }
  synthetic();
  fixture(argv[0]);
  printf("%s\n", fails ? "FAILED" : "PASSED");
  return fails ? 1 : 0;
}
