/* extcmp_test.c — gate "extcmp": the extractors' referee (headless/extcmp.c).
 *
 * Three extractors' spots and an RBN of our own making, on the wall clock's
 * current hour: a confirmed call, a bust (the RBN heard a call one letter
 * off), a held one (another call on the frequency, two skimmers), an
 * unconfirmed one, the station's own RBN spot left out, a spot made while
 * the link was not up yet let go, two spots 20 min apart one episode; then
 * the hour closes, its rows reach the JSON and the file, and a new handle
 * reads them back.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

#include "headless/extcmp.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { g_printerr("FAIL %s:%d: ", __FILE__, __LINE__); g_printerr(__VA_ARGS__); \
                                       g_printerr("\n"); fails++; } } while (0)

static gboolean has(const char *json, const char *want) { return strstr(json, want) != NULL; }

int main(void) {
  char *dir = g_dir_make_tmp("extcmp-XXXXXX", NULL);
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

  char *f = g_build_filename(dir, "extcmp.tsv", NULL);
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
