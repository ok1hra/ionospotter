/* pano_ask_test.c — gate 'pano-ask': the question about the IonoSpotter
 * Panorama (pano_ask.h). Asked once; "later" once more after 30 days, the
 * last time; a second "later" and "no" for good; a "no" never softened; the
 * file kept over a restart, a broken one read as never answered.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <stdio.h>

#include "headless/pano_ask.h"
#include "test_tmp.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

int main(void) {
  char *dir = skim_test_tmpdir("pano-ask-XXXXXX", NULL);
  char *path = g_build_filename(dir, "state", "panorama.ini", NULL);
  const gint64 t0 = 1798400000, month = SKIM_PANO_AGAIN_S;
  gboolean last = TRUE;
  SkimPanoAsk a, b;

  skim_pano_ask_load(&a, path);
  check("no file: never answered, asked, not the last time",
        !skim_pano_ask_word(&a) && skim_pano_ask_due(&a, t0, &last) && !last);
  check("a word it does not know changes nothing",
        !skim_pano_ask_answer(&a, "yes", t0) && !skim_pano_ask_answer(&a, NULL, t0) && !skim_pano_ask_word(&a));

  check("later: taken, saved", skim_pano_ask_answer(&a, "later", t0) && skim_pano_ask_save(&a, path, NULL));
  skim_pano_ask_load(&b, path);
  check("… read back the same", b.answer == SKIM_PANO_LATER && b.at == t0 && b.asked == 1 &&
                                g_strcmp0(skim_pano_ask_word(&b), "later") == 0);
  check("… not asked at once, nor a second short of 30 days, nor with the clock set back",
        !skim_pano_ask_due(&b, t0, NULL) && !skim_pano_ask_due(&b, t0 + month - 1, NULL) &&
        !skim_pano_ask_due(&b, t0 - 5 * month, NULL));
  check("… asked after 30 days, for the last time", skim_pano_ask_due(&b, t0 + month, &last) && last);

  SkimPanoAsk c = b;
  check("a second later is a no: never asked again",
        skim_pano_ask_answer(&c, "later", t0 + month) && c.answer == SKIM_PANO_NO && c.asked == 2 &&
        !skim_pano_ask_due(&c, t0 + 100 * month, NULL));
  c = b;
  check("no: for good, over a restart too",
        skim_pano_ask_answer(&c, "no", t0 + 9) && skim_pano_ask_save(&c, path, NULL));
  skim_pano_ask_load(&b, path);
  check("… read back", b.answer == SKIM_PANO_NO && b.at == t0 + 9 && !skim_pano_ask_due(&b, t0 + 100 * month, NULL));
  check("… a later after it leaves it a no",
        skim_pano_ask_answer(&b, "later", t0 + 99) && b.answer == SKIM_PANO_NO && b.at == t0 + 9);

  SkimPanoAsk y = { 0 };
  check("a start with the sharing on: news once", skim_pano_ask_shared(&y, t0) && !skim_pano_ask_shared(&y, t0 + 5) && y.at == t0);
  check("… kept over a restart, and turned off later it is not asked again",
        skim_pano_ask_save(&y, path, NULL) && (skim_pano_ask_load(&b, path), b.answer == SKIM_PANO_YES) &&
        g_strcmp0(skim_pano_ask_word(&b), "yes") == 0 && !skim_pano_ask_due(&b, t0 + 100 * month, NULL));

  g_file_set_contents(path, "[ask\nanswer=no", -1, NULL);
  skim_pano_ask_load(&b, path);
  check("a broken file: never answered", b.answer == SKIM_PANO_NONE && skim_pano_ask_due(&b, t0, NULL));
  g_file_set_contents(path, "[ask]\nanswer=later\nat=1798400000\nasked=-7\n", -1, NULL);
  skim_pano_ask_load(&b, path);
  check("a count out of its range: held to it", b.asked == 1);

  printf("pano-ask: %d checks, %d failed\n", checks, fails);
  g_free(path);
  g_free(dir);
  return fails != 0;
}
