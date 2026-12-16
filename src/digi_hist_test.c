/*
 * ionospotter-digi-hist-test — merged decoding's FT8/FT4 and JS8 counts
 * kept in time (headless/digi_hist.h): cycles into minute and quarter-hour
 * rows, a window's sums (who decoded what, B − A, the first row), kept
 * across a reopen (a restart), a ring slot reused, and a file of another
 * layout set aside for a new one.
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

#include "headless/digi_hist.h"
#include "test_tmp.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

#define T0 ((gint64)1796688000)   /* 2026-12-07 22:00 UTC, a quarter's start */

int main(void) {
  char *dir = skim_test_tmpdir("digi-hist-XXXXXX", NULL);
  SkimDigiHist *h = skim_digi_hist_open(dir, "40m");
  check("opened", h != NULL);

  /* an hour of FT8 cycles (4 a minute): each 3 by the combination alone,
   * 1 by A alone, 2 by B alone, 10 by all three; B − A = +1 dB over 10 */
  const guint ft8[8] = { 99, 3, 1, 0, 2, 0, 0, 10 };   /* n[0] ignored */
  for (gint64 c = 0; c < 240; c++) {
    skim_digi_hist_add(h, SKIM_DIGI_HIST_FT8, (T0 + c * 15) * 1000, ft8, 1.0, 10);
  }
  /* JS8: a period with a frame by A and the combination, then empty ones */
  const guint js1[8] = { 0, 0, 0, 1, 0, 0, 0, 0 }, js0[8] = { 0 };
  skim_digi_hist_add(h, SKIM_DIGI_HIST_JS8, (T0 + 600) * 1000, js1, NAN, 0);
  for (guint k = 0; k < 9; k++) { skim_digi_hist_add(h, SKIM_DIGI_HIST_JS8, (T0 + 615 + k * 15) * 1000, js0, NAN, 0); }

  SkimDigiHistSum s[SKIM_DIGI_HIST_NMODE];
  skim_digi_hist_window(h, T0 + 3600, 24, s);
  check("FT8: 240 cycles", s[0].cycles == 240);
  check("FT8: messages by who decoded them", s[0].n[1] == 720 && s[0].n[2] == 240 && s[0].n[4] == 480 &&
                                              s[0].n[7] == 2400 && s[0].n[3] == 0);
  check("FT8: B − A the mean, +1 dB over 2400", fabs(s[0].snr_ba_db - 1.0) < 1e-6 && s[0].snr_n == 2400);
  check("FT8: the first row is the hour's first minute", s[0].first_s == T0);
  check("JS8: 10 periods, 1 frame by the combination and A", s[1].cycles == 10 && s[1].n[3] == 1);
  check("JS8: no B − A", isnan(s[1].snr_ba_db) && s[1].snr_n == 0);

  skim_digi_hist_window(h, T0 + 1800 - 60, 24, s);   /* a window that ends half way */
  check("a past window: the first half hour only", s[0].cycles == 120);
  skim_digi_hist_window(h, T0 + 3600, 240, s);       /* > 7 days: quarter-hour rows */
  check("quarter-hour rows: the same sums", s[0].cycles == 240 && s[0].n[7] == 2400 && s[1].cycles == 10);
  skim_digi_hist_window(h, T0 - 60, 24, s);
  check("before it: nothing", s[0].cycles == 0 && s[0].first_s == 0 && isnan(s[0].snr_ba_db));

  /* a restart: the counts are there */
  skim_digi_hist_free(h);
  h = skim_digi_hist_open(dir, "40m");
  skim_digi_hist_window(h, T0 + 3600, 24, s);
  check("reopened: the counts kept", s[0].cycles == 240 && s[0].n[7] == 2400 && s[1].cycles == 10);

  /* the minute ring 7 days on: its slot is that minute's alone */
  skim_digi_hist_add(h, SKIM_DIGI_HIST_FT8, (T0 + 7 * 86400) * 1000, ft8, 1.0, 10);
  skim_digi_hist_window(h, T0 + 7 * 86400 + 59, 1, s);
  check("a ring slot reused: one cycle", s[0].cycles == 1);
  skim_digi_hist_free(h);

  /* a file of another layout: set aside, a new one */
  char *path = g_build_filename(dir, "digi-20m.bin", NULL);
  g_file_set_contents(path, "not a history", -1, NULL);
  h = skim_digi_hist_open(dir, "20m");
  char *old = g_strconcat(path, ".old", NULL);
  skim_digi_hist_window(h, T0 + 3600, 24, s);
  check("another layout: kept as .old, a new one empty", g_file_test(old, G_FILE_TEST_EXISTS) && s[0].cycles == 0);
  skim_digi_hist_free(h);

  char *rm = g_strdup_printf("rm -rf '%s'", dir);
  if (system(rm) != 0) { fails++; }
  g_free(rm);
  g_free(old);
  g_free(path);
  g_free(dir);
  printf("digi-hist: %d/%d\n", checks - fails, checks);
  return fails ? 1 : 0;
}
