/* server_compare_test.c — gate `server-compare` (docs/SERVER.md "The
 * comparison"): spots and states written by the store, the comparison asked
 * of the sandboxed helper — the counts of a known case (heard by both, by
 * one alone, a band one of them did not decode, a station not calling CQ,
 * a gap over 2 min, the frequency's tolerance), the SNR difference's bin;
 * the helper's walls (other files refused, a socket kills it).
 *
 *   ionospotter-server-compare-test PATH-TO-ionospotter-server-q
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "headless/dbq.h"
#include "server/store.h"

#include <math.h>
#include <string.h>
#include <sys/wait.h>
#include "test_tmp.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; g_printerr("FAIL %s:%d: ", __FILE__, __LINE__); \
  g_printerr(__VA_ARGS__); g_printerr("\n"); } } while (0)

static void spot(SkimSrvStore *s, const char *st, const char *call, const char *band, double hz, gint64 t,
                 double snr, gboolean nocq) {
  SkimUpSpot u = { .ts = t, .hz = hz, .snr = snr, .wpm = 25, .ph = NAN, .nocq = nocq };
  g_strlcpy(u.call, call, sizeof(u.call));
  g_strlcpy(u.mode, "CW", sizeof(u.mode));
  skim_srv_store_spot(s, st, &u, band);
}

int main(int argc, char **argv) {
  if (argc < 2) { g_printerr("usage: %s ionospotter-server-q\n", argv[0]); return 2; }
  char *dir = skim_test_tmpdir("skim-cmp-XXXXXX", NULL);
  SkimSrvStore *s = skim_srv_store_open(dir, 30, NULL);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  const gint64 t0 = (now - 3 * 3600) / 60 * 60;
  /* the states: both on 20m CW an hour; 40m CW: A the hour, B only its first 30 min */
  for (gint64 t = t0; t <= t0 + 3600; t += 30) {
    const char *a[] = { "20m:CW", "40m:CW", NULL };
    const char *b1[] = { "20m:CW", "40m:CW", NULL }, *b2[] = { "20m:CW", NULL };
    skim_srv_store_state(s, "OK1AAA", a, t);
    skim_srv_store_state(s, "OK1BBB", t < t0 + 1800 ? b1 : b2, t);
  }
  spot(s, "OK1AAA", "DL1XA", "20m", 14020000, t0 + 60, 10, FALSE);     /* X1 both, A +4 dB */
  spot(s, "OK1BBB", "DL1XA", "20m", 14020100, t0 + 70, 6, FALSE);
  spot(s, "OK1AAA", "DL2XB", "20m", 14030000, t0 + 600, 5, FALSE);     /* X2 A alone */
  spot(s, "OK1BBB", "DL3XC", "20m", 14040000, t0 + 900, 5, FALSE);     /* X3 B alone */
  spot(s, "OK1AAA", "DL4XD", "40m", 7020000, t0 + 2700, 5, FALSE);     /* X4 B off 40m: no event */
  spot(s, "OK1AAA", "DL5XE", "20m", 14050000, t0 + 1000, 5, TRUE);     /* X5 not CQ: left out */
  spot(s, "OK1AAA", "DL6XF", "20m", 14060000, t0 + 1200, 8, FALSE);    /* X6 both (a chain) */
  spot(s, "OK1AAA", "DL6XF", "20m", 14060050, t0 + 1230, 9, FALSE);
  spot(s, "OK1BBB", "DL6XF", "20m", 14060200, t0 + 1320, 9, FALSE);
  spot(s, "OK1AAA", "DL7XG", "20m", 14070000, t0 + 100, 5, FALSE);     /* X7 A, then again after 6 min: two */
  spot(s, "OK1AAA", "DL7XG", "20m", 14070000, t0 + 500, 5, FALSE);
  spot(s, "OK1BBB", "DL8XH", "20m", 14080000, t0 + 1500, 5, FALSE);    /* X8: 400 Hz apart: two events */
  spot(s, "OK1AAA", "DL8XH", "20m", 14080400, t0 + 1510, 5, FALSE);
  skim_srv_store_flush(s);
  guint64 ns = 0, ni = 0;
  skim_srv_store_counts(s, &ns, &ni);
  CHECK(ns == 13 && ni == 4, "written: %" G_GUINT64_FORMAT " spots, %" G_GUINT64_FORMAT " intervals", ns, ni);

  SkimHdDbq *q = skim_hd_dbq_new(argv[1], dir, FALSE);
  guint status = 0;
  char *j = skim_hd_dbq_ask_sync(q, "INFO", &status);
  CHECK(j && strstr(j, "\"call\":\"OK1AAA\"") && strstr(j, "\"call\":\"OK1BBB\""), "INFO: %s", j ? j : "(none)");
  g_free(j);
  char line[160];
  g_snprintf(line, sizeof(line), "COMPARE st=OK1AAA.OK1BBB hours=24 to=%" G_GINT64_FORMAT, now);
  j = skim_hd_dbq_ask_sync(q, line, &status);
  g_print("%s\n", j ? j : "(none)");
  CHECK(j && strstr(j, "\"events\":8"), "8 events (X1 X2 X3 X6 X7×2 X8×2): %s", j ? j : "");
  CHECK(j && strstr(j, "{\"call\":\"OK1AAA\",\"could\":8,\"heard\":6,\"alone\":4}"), "A: could 8, heard 6, alone 4");
  CHECK(j && strstr(j, "{\"call\":\"OK1BBB\",\"could\":8,\"heard\":4,\"alone\":2}"), "B: could 8, heard 4, alone 2");
  CHECK(j && strstr(j, "\"both\":2,\"a_only\":4,\"b_only\":2"), "the pair: both 2, A alone 4, B alone 2");
  /* the SNR bins: X1 +4 dB → bin 17, X6 9 vs 9 → bin 15 */
  CHECK(j && strstr(j, "\"dsnr\":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,1,0"), "ΔSNR bins 15 and 17");
  CHECK(j && !strstr(j, "DL4XD") && !strstr(j, "DL5XE"), "B off 40m and not-CQ: not counted");
  g_free(j);
  j = skim_hd_dbq_ask_sync(q, "COMPARE st=OK1AAA.NOBODY hours=24", &status);
  CHECK(j && strstr(j, "NOBODY: no spots"), "an unknown station: %s", j ? j : "");
  g_free(j);
  j = skim_hd_dbq_ask_sync(q, "COMPARE st=OK1AAA.OK1BBB hours=24 band=21m", &status);
  CHECK(j && strstr(j, "no such band"), "a band not ours");
  g_free(j);
  j = skim_hd_dbq_ask_sync(q, "DROP st=1", &status);
  CHECK(j && strstr(j, "no such request"), "any other verb");
  g_free(j);
  skim_hd_dbq_free(q);

  /* the walls */
  char *out = NULL;
  int st = 0;
  const char *files[] = { argv[1], "--dir", dir, "--role", "public", "--self-test", "files", NULL };
  g_spawn_sync(NULL, (char **)files, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL);
  CHECK(out && strstr(out, "clients.tsv refused") && strstr(out, "/etc/passwd refused"), "other files refused: %s", out ? out : "");
  g_free(out);
  const char *sock[] = { argv[1], "--dir", dir, "--role", "public", "--self-test", "socket", NULL };
  g_spawn_sync(NULL, (char **)sock, NULL, G_SPAWN_STDERR_TO_DEV_NULL | G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, NULL,
               &st, NULL);
  CHECK(WIFSIGNALED(st), "a socket kills the helper (status %d)", st);

  skim_srv_store_free(s);
  char *rm = g_strdup_printf("rm -rf '%s'", dir);
  if (system(rm) != 0) { g_printerr("could not remove %s\n", dir); }
  g_free(rm);
  g_free(dir);
  if (fails) { g_printerr("server-compare: %d failed\n", fails); return 1; }
  g_print("server-compare: all passed\n");
  return 0;
}
