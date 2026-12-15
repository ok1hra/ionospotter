/* server_merge_test.c — gate `server-merge` (docs/SERVER.md "One station,
 * many spotters"): the same call from two stations within 300 Hz and
 * 10 min is one entry, two spotters; farther in frequency or later is
 * another; a digital mode's 50 Hz; a station spotting it again is still
 * one spotter at its newest; the counts; 2 h old entries go.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "server/merge.h"

#include <math.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; g_printerr("FAIL %s:%d: ", __FILE__, __LINE__); \
  g_printerr(__VA_ARGS__); g_printerr("\n"); } } while (0)

static SkimUpSpot sp(const char *call, const char *mode, double hz, gint64 t, double snr) {
  SkimUpSpot s = { .ts = t, .hz = hz, .snr = snr, .wpm = 25, .ph = NAN };
  g_strlcpy(s.call, call, sizeof(s.call));
  g_strlcpy(s.mode, mode, sizeof(s.mode));
  return s;
}

static guint count(const char *json, const char *needle) {
  guint n = 0;
  for (const char *p = json; (p = strstr(p, needle)); p++) { n++; }
  return n;
}

int main(void) {
  const gint64 T = 1800000000;
  SkimSrvMerge *m = skim_srv_merge_new();
  SkimUpSpot s = sp("DL1ABC", "CW", 14025000, T, 10);
  CHECK(skim_srv_merge_add(m, "OK1HRA", &s, "20m"), "a new entry");
  s = sp("DL1ABC", "CW", 14025200, T + 60, 18);
  CHECK(!skim_srv_merge_add(m, "OK1BR", &s, "20m"), "200 Hz, a minute later: the same entry");
  s = sp("DL1ABC", "CW", 14025100, T + 120, 12);
  CHECK(!skim_srv_merge_add(m, "OK1HRA", &s, "20m"), "the first station again: the same entry");
  char *j = skim_srv_merge_json(m, T + 130, 30);
  CHECK(count(j, "\"call\":\"DL1ABC\"") == 1 && strstr(j, "\"n\":2") && strstr(j, "\"src\":\"OK1HRA\",\"n\"") &&
        strstr(j, "\"khz\":14025.00") && count(j, "\"src\":\"OK1HRA\"") == 2,
        "one row, two spotters, the first one's numbers: %s", j);
  CHECK(strstr(j, "\"t\":1800000120") != NULL, "the row's time is its newest spot");
  g_free(j);

  s = sp("DL1ABC", "CW", 14025500, T + 130, 10);
  CHECK(skim_srv_merge_add(m, "OK1BR", &s, "20m"), "500 Hz off: another entry");
  s = sp("DL1ABC", "CW", 14025000, T + 120 + 601, 10);
  CHECK(skim_srv_merge_add(m, "OK1BR", &s, "20m"), "over 10 min after the newest: another entry");
  s = sp("DL1ABC", "RTTY", 14025000, T + 130, 10);
  CHECK(skim_srv_merge_add(m, "OK1BR", &s, "20m"), "another mode: another entry");
  s = sp("DL1ABC", "CW", 7025000, T + 130, 10);
  CHECK(skim_srv_merge_add(m, "OK1BR", &s, "40m"), "another band: another entry");

  s = sp("JA1XYZ", "FT8", 14075600, T, -12);
  g_strlcpy(s.alone, "a", sizeof(s.alone));          /* merged decoding: only its antenna A */
  CHECK(skim_srv_merge_add(m, "OK1HRA", &s, "20m"), "FT8: new");
  s = sp("JA1XYZ", "FT8", 14075640, T + 15, -8);
  CHECK(!skim_srv_merge_add(m, "OK1BR", &s, "20m"), "FT8 40 Hz off: the same");
  s = sp("JA1XYZ", "FT8", 14075700, T + 30, -8);
  CHECK(skim_srv_merge_add(m, "OK1BR", &s, "20m"), "FT8 100 Hz off: another");
  {
    char *ja = skim_srv_merge_json(m, T + 60, 30);
    const char *row = strstr(ja, "\"call\":\"JA1XYZ\"");
    CHECK(row && strstr(row, "\"alone\":\"a\",\"reporters\"") && count(ja, "\"alone\":\"a\"") == 2 &&
          count(ja, "\"alone\"") == 2, "FT8: the first spotter's antenna A alone, on the row and its reporter: %s", ja);
    g_free(ja);
  }

  GHashTable *c = skim_srv_merge_counts(m, T - 1);
  CHECK(GPOINTER_TO_UINT(g_hash_table_lookup(c, "OK1HRA")) == 2 && GPOINTER_TO_UINT(g_hash_table_lookup(c, "OK1BR")) == 7,
        "the entries each station spotted: OK1HRA %u, OK1BR %u", GPOINTER_TO_UINT(g_hash_table_lookup(c, "OK1HRA")),
        GPOINTER_TO_UINT(g_hash_table_lookup(c, "OK1BR")));
  g_hash_table_destroy(c);

  j = skim_srv_merge_json(m, T + 130, 1);
  CHECK(!strstr(j, "JA1XYZ") && strstr(j, "DL1ABC"), "a minute's window: only what came in it");
  g_free(j);
  skim_srv_merge_expire(m, T + 3 * 3600);
  j = skim_srv_merge_json(m, T + 3 * 3600, 120);
  CHECK(strstr(j, "\"spots\":[]") != NULL, "2 h old: gone: %s", j);
  g_free(j);
  skim_srv_merge_free(m);
  if (fails) {
    g_printerr("server-merge: %d failed\n", fails);
    return 1;
  }
  g_print("server-merge: all passed\n");
  return 0;
}
