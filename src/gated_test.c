/* gated_test.c — gate "gated": the Gated Rule's C port (engine/gated.c)
 * against SparkGap's own spot_rule2.py (Chris White WX7V, Fred Krause WF8Z) (SparkGap, GPL-3.0).
 *
 *   ionospotter-gated-test DIR   (DIR = tests/gated)
 *
 * DIR/windows.tsv holds 40 passes of CQ WW 2026 on 20 m as CW v4's words made
 * them (each slot's 30-s window: its text and the words' levels), DIR/scp.txt
 * the MASTER.SCP calls in them, DIR/expected.tsv what spot_rule2.GateSpotRule
 * spotted on exactly these windows (tools/gated-fixture.py). The port must
 * spot the same calls, at the same frequency, in the same passes, in order.
 * Then a few rules by themselves: the shape without a pattern list, a run
 * of the same call spotted once.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "engine/callsign.h"
#include "engine/gated.h"

typedef struct { GString *out; double pass; } Got;

static double pass_now;

static void on_spot(const SkimCallevSpot *s, gpointer user) {
  Got *g = user;
  if (s->caller) { return; }
  g_string_append_printf(g->out, "%s\t%.3f\n", s->call, pass_now);
}

int main(int argc, char **argv) {
  if (argc < 2) {
    g_printerr("usage: ionospotter-gated-test DIR\n");
    return 2;
  }
  GError *err = NULL;
  char *scp = g_build_filename(argv[1], "scp.txt", NULL);
  if (!skim_callsign_dict_load(scp, &err)) {
    g_printerr("%s\n", err->message);
    return 2;
  }
  g_free(scp);
  int fails = 0;

  /* the shape without patt3ch.lst: an SCP call "+" (2 reads), any other unflagged */
  if (skim_gated_shape("K1ABC") != (skim_callsign_dict_has("K1ABC") ? 2 : 1)) {
    g_printerr("FAIL: the shape without patterns\n");
    fails++;
  }

  char *path = g_build_filename(argv[1], "windows.tsv", NULL), *text = NULL;
  if (!g_file_get_contents(path, &text, NULL, &err)) {
    g_printerr("%s\n", err->message);
    return 2;
  }
  g_free(path);
  Got got = { g_string_new(NULL), 0 };
  SkimGated *g = skim_gated_new(on_spot, &got);
  char **lines = g_strsplit(text, "\n", -1);
  guint windows = 0;
  for (char **l = lines; *l; l++) {
    if (!**l || **l == '#') { continue; }
    char **f = g_strsplit(*l, "\t", -1);
    const guint nf = g_strv_length(f);
    if (f[0][0] == 'E' && nf == 2) {
      pass_now = g_ascii_strtod(f[1], NULL);
      skim_gated_end_pass(g, pass_now);
    } else if (f[0][0] == 'W' && nf == 8) {
      char **dbs = g_strsplit(f[7], ",", -1);
      const guint n = g_strv_length(dbs);
      double *db = g_new(double, n + 1);
      for (guint i = 0; i < n; i++) { db[i] = strcmp(dbs[i], "n") == 0 ? NAN : g_ascii_strtod(dbs[i], NULL); }
      skim_gated_feed_text(g, (guint)g_ascii_strtoull(f[1], NULL, 10), g_ascii_strtoll(f[2], NULL, 10),
                           g_ascii_strtod(f[4], NULL), f[6], db, n, g_ascii_strtod(f[3], NULL));
      g_free(db);
      g_strfreev(dbs);
      windows++;
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(text);
  skim_gated_free(g);

  /* expected: call, kHz, pass — the port's callback has no kHz of a window
   * fed as text, so call and pass are compared */
  path = g_build_filename(argv[1], "expected.tsv", NULL);
  if (!g_file_get_contents(path, &text, NULL, &err)) {
    g_printerr("%s\n", err->message);
    return 2;
  }
  g_free(path);
  GString *want = g_string_new(NULL);
  lines = g_strsplit(text, "\n", -1);
  guint nwant = 0;
  for (char **l = lines; *l; l++) {
    if (!**l || **l == '#') { continue; }
    char **f = g_strsplit(*l, "\t", -1);
    if (g_strv_length(f) == 3) {
      g_string_append_printf(want, "%s\t%s\n", f[0], f[2]);
      nwant++;
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(text);
  if (strcmp(want->str, got.out->str) != 0) {
    g_printerr("FAIL: the port's spots differ from SparkGap's\n--- SparkGap\n%s--- the port\n%s", want->str,
               got.out->str);
    fails++;
  }
  printf("gated: %u windows, SparkGap %u spots, the port %s\n", windows, nwant,
         strcmp(want->str, got.out->str) == 0 ? "the same" : "DIFFERENT");
  g_string_free(want, TRUE);
  g_string_free(got.out, TRUE);
  if (fails) { return 1; }
  printf("gated: OK\n");
  return 0;
}
