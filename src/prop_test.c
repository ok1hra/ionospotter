/*
 * ionospotter-prop-test — each band's conditions by its own history (headless/prop.h).
 *
 * Simulated weeks at JO60: a night band (40m) closes an hour after sunrise, a
 * day band (20m) an hour after sunset, 30m is a night band. Good and poor
 * days alternate on CW (many calls, strong / few, weak) while FT8 stays the
 * same: once 5 openings are known the good ones rank high, the poor ones low,
 * FT8 lands in the middle on its own — normalised apart, its hundreds of
 * calls do not drown CW. JS8 heard by one to three stations, good when CW
 * is poor, weighs next to nothing in the band (a mode's weight by the
 * stations it usually hears). A contest (CW calls ×10) is flagged and ranked by
 * SNR and distance alone; an opening decoded for half its time is partial
 * and stays out of the history. The index shown is that score ranked once
 * more among every band's (the fifths): it spreads over 0–100, none before
 * 10 to rank among. The opening running is kept over a restart, and every
 * index comes back the same. The NCDXF beacons on their own (30 m, no mode
 * there hears anything): good and poor days of theirs move the band, one that
 * breaks down does not, and they come back from the file whole.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "headless/prop.h"
#include "test_tmp.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

static const char *PRE[] = { "DL", "OK", "G", "F", "I", "EA", "W1", "K2", "JA", "VK", "PY", "ZS", "UA9", "SP", "OH" };

/* a field of a flat object after key (the first one) */
static double num(const char *j, const char *key) {
  char *k = g_strdup_printf("\"%s\":", key);
  const char *p = strstr(j, k);
  g_free(k);
  if (!p || strncmp(strchr(p, ':') + 1, "null", 4) == 0) { return NAN; }
  return g_ascii_strtod(strchr(p, ':') + 1, NULL);
}

/* one day of spots on band b, mode m: n calls, each heard twice, snr s */
static void day_spots(SkimHdProp *p, gint64 t0, guint b, const char *m, guint n, double s, guint spread, guint npre) {
  for (guint i = 0; i < n; i++) {
    char call[16];
    g_snprintf(call, sizeof(call), "%s%u%c%c", PRE[i % npre], 1 + i % 9, 'A' + i % 26, 'A' + (i / 26) % 26);
    const gint64 t = t0 + (gint64)((i * 7919) % spread) * 60;
    skim_hd_prop_spot(p, t, b, m, call, s + (double)(i % 5) - 2);
    skim_hd_prop_spot(p, t + 120, b, m, call, s + (double)(i % 5) - 2);
  }
}

/* the beacons of 30 m: ten are usually heard, each by its own strength; on a poor
 * day all 8 dB weaker and in half the turns; `dead` is off the air */
typedef struct { gint64 t0; int dead; double last; guint asked; } Air;
static gboolean beacons(guint band, gint64 t0, gint64 t1, SkimHdNcdxfOpening *o, gpointer user) {
  Air *a = user;
  memset(o, 0, sizeof *o);
  if (band != 2) { return FALSE; }
  a->asked++;
  o->cycles = (guint)((t1 - t0) / 180);
  const int d = (int)((t1 - a->t0) / 86400);
  const gboolean poor = d % 2 == 1;
  for (guint i = 0; i < SKIM_NCDXF_N; i++) {
    const gboolean on = i < 10 && (int)i != a->dead;
    o->b[i].n = o->cycles;
    o->b[i].heard = on ? o->cycles * (i + 2) / 12 / (poor ? 2 : 1) : 0;
    o->b[i].snr = on ? 2.0 * i - 6 - (poor ? 8 : 0) + 0.5 * ((d * 7 + i * 3) % 5) : NAN;
    o->b[i].strength = on ? MAX(1.0, o->b[i].snr + 25) * o->b[i].heard / o->b[i].n : 0;
    o->b[i].km = 1000.0 * (i + 1);
  }
  return TRUE;
}

/* the last opening's NCDXF of 30 m, and the band's raw score */
static double bcn_raw(SkimHdProp *p, double *band, double *w, double *calls) {
  char *h = skim_hd_prop_hist_json(p, "30m", 400);
  const char *last = g_strrstr(h, "{\"t\":"), *b = last ? strstr(last, "\"NCDXF\":") : NULL;
  const double r = b ? num(b, "raw") : NAN;
  if (band) { *band = last ? num(last, "raw") : NAN; }
  if (w) { *w = b ? num(b, "w") : NAN; }
  if (calls) { *calls = b ? num(b, "calls") : NAN; }
  g_free(h);
  return r;
}

static void with_beacons(const char *const *names, const double *centre, gint64 t0) {
  char *dir = skim_test_tmpdir("prop-test-XXXXXX", NULL);
  SkimHdProp *p = skim_hd_prop_new(names, centre, 3, TRUE, 50.5, 15.0, dir, t0);
  Air a = { .t0 = t0, .dead = -1 };
  skim_hd_prop_set_beacons(p, beacons, &a);
  double good = NAN, poor = NAN, band = NAN, w = NAN, calls = NAN, dead_good = NAN;
  for (int d = 0; d < 17; d++) {
    a.dead = d == 16 ? 9 : -1;                   /* a good day, the strongest one broke down */
    for (gint64 t = t0 + d * 86400; t < t0 + (d + 1) * 86400; t += 60) { skim_hd_prop_minute(p, t, NULL); }
    const double r = bcn_raw(p, &band, &w, &calls);
    if (d == 14) { good = r; } else if (d == 15) { poor = r; } else if (d == 16) { dead_good = r; }
    if (d == 2) { check("the beacons learn first: no score in the first openings", !isfinite(r)); }
    if (d == 14 || d == 15) { check("the band's score is the beacons' where nothing else decodes", fabs(band - r) < 0.06); }
  }
  printf("       the beacons: a good day %.1f, a poor one %.1f, a good one with the strongest beacon off %.1f; weight %.2f, %g heard\n", good, poor, dead_good, w, calls);
  check("good and poor days of the beacons stand apart (≥ 65, ≤ 35)", good >= 65 && poor <= 35);
  check("a beacon that broke down does not make a good day poor (≥ 60)", dead_good >= 60);
  check("ten beacons usually heard weigh as a hundred stations (0.83)", fabs(w - 100.0 / 120.0) < 0.01 && calls == 9);
  char *x = skim_hd_prop_hist_json(p, "30m", 400);
  check("the opening running: the beacons so far", strstr(strstr(x, "\"now\":"), "\"NCDXF\":{\"calls\":") != NULL);
  skim_hd_prop_set_beacons(p, NULL, NULL);
  skim_hd_prop_free(p);
  p = skim_hd_prop_new(names, centre, 3, TRUE, 50.5, 15.0, dir, t0 + 17 * 86400);
  char *y = skim_hd_prop_hist_json(p, "30m", 400);
  const char *nx = strstr(x, "\"typical\":"), *ny = strstr(y, "\"typical\":");
  check("… after a restart every score of theirs the same", nx && ny && nx - x == ny - y && strncmp(x, y, (size_t)(nx - x)) == 0);
  g_free(x);
  g_free(y);
  /* and judged on by what the file kept of each beacon */
  a.dead = -1;
  skim_hd_prop_set_beacons(p, beacons, &a);
  for (gint64 t = t0 + 17 * 86400; t < t0 + 18 * 86400; t += 60) { skim_hd_prop_minute(p, t, NULL); }
  const double after = bcn_raw(p, NULL, NULL, NULL);
  check("… and a poor day after it is poor (≤ 35)", after <= 35);
  skim_hd_prop_spot(p, t0 + 18 * 86400, 2, "NCDXF", "OH2B", 3);
  skim_hd_prop_set_beacons(p, NULL, NULL);
  x = skim_hd_prop_hist_json(p, "30m", 400);
  check("a spot is never a beacon", !strstr(strstr(x, "\"now\":"), "NCDXF"));
  g_free(x);
  skim_hd_prop_free(p);
  g_free(dir);
}

int main(void) {
  char *dir = skim_test_tmpdir("prop-test-XXXXXX", NULL);
  const char *names[] = { "40m", "20m", "30m" };
  const double centre[] = { 7045500, 14045500, 10120000 };
  const double lat = 50.5, lon = 15.0;           /* JO60 */
  const gint64 t0 = 1780272000;                  /* 2026-06-01 00:00 UTC */
  SkimHdProp *p = skim_hd_prop_new(names, centre, 3, TRUE, lat, lon, dir, t0);

  printf("== the closes\n");
  char *j40 = skim_hd_prop_band_json(p, 0), *j20 = skim_hd_prop_band_json(p, 1), *j30 = skim_hd_prop_band_json(p, 2);
  const double c40 = num(j40, "next") - t0, c20 = num(j20, "next") - t0;
  printf("       40m closes %02d:%02d UTC, 20m %02d:%02d UTC\n", (int)c40 / 3600, (int)c40 / 60 % 60,
         (int)c20 / 3600, (int)c20 / 60 % 60);
  check("40m (a night band) closes an hour after sunrise: 03:30–04:15 UTC", c40 > 3.5 * 3600 && c40 < 4.25 * 3600);
  check("20m (a day band) closes an hour after sunset: 19:45–20:30 UTC", c20 > 19.75 * 3600 && c20 < 20.5 * 3600);
  check("30m is a night band", strstr(j30, "\"night\":true") && strstr(j40, "\"night\":true") &&
        strstr(j20, "\"night\":false"));
  check("no opening yet: learning (idx null)", strstr(j40, "\"idx\":null") != NULL);
  g_free(j40); g_free(j20); g_free(j30);

  printf("== 16 days: good and poor CW days alternate, FT8 the same every day, JS8 (1–3 stations) the other way\n");
  guint on[3] = { 0x5, 0x15, 0x5 };              /* CW + FT8 decoding, on 20m JS8 too */
  double idx_good = NAN, idx_poor = NAN, cw_good = NAN, cw_poor = NAN, ft8_idx = NAN;
  for (int d = 0; d < 16; d++) {
    const gint64 day = t0 + (gint64)d * 86400;
    const gboolean good = d % 2 == 0;
    /* spots the hours after 20m's close of the day before and before 40m's next */
    day_spots(p, day + 300 * 60, 1, "CW", good ? 60 : 15, good ? 22 : 6, 600, good ? 15 : 5);
    day_spots(p, day + 300 * 60, 1, "FT8", 400, -8, 600, 15);
    day_spots(p, day + 300 * 60, 1, "JS8", good ? 1 : 3, good ? -22 : -12, 600, good ? 1 : 3);
    day_spots(p, day + 300 * 60, 0, "CW", good ? 50 : 12, good ? 20 : 5, 600, good ? 15 : 5);
    for (gint64 t = day; t < day + 86400; t += 60) { skim_hd_prop_minute(p, t, on); }
    char *j = skim_hd_prop_band_json(p, 1);
    if (d >= 13) {
      char *hh = skim_hd_prop_hist_json(p, "20m", 400);
      const char *ls = g_strrstr(hh, "{\"t\":"), *cw = ls ? strstr(ls, "\"CW\":") : NULL;
      if (good) { idx_good = num(j, "idx"); cw_good = cw ? num(cw, "idx") : NAN; }
      else { idx_poor = num(j, "idx"); cw_poor = cw ? num(cw, "idx") : NAN; }
      g_free(hh);
    }
    g_free(j);
  }
  char *h = skim_hd_prop_hist_json(p, "20m", 400);
  /* the last opening's FT8 index: after its "FT8": */
  const char *last = g_strrstr(h, "{\"t\":");
  const char *f8 = last ? strstr(last, "\"FT8\":") : NULL;
  if (f8) { ft8_idx = num(f8, "idx"); }
  printf("       20m: a good day %.1f (CW %.1f), a poor day %.1f (CW %.1f), FT8 alone %.1f\n", idx_good, cw_good,
         idx_poor, cw_poor, ft8_idx);
  check("CW: a good opening ranks high (≥ 65), a poor one low (≤ 35)", cw_good >= 65 && cw_poor <= 35);
  check("the band (CW and FT8 averaged): good over poor by 15 and more", idx_good - idx_poor >= 15);
  check("FT8, the same every day, ranks in the middle on its own (40–60)", ft8_idx >= 40 && ft8_idx <= 60);
  check("the history: sessions with modes, typical, the opening running",
        strstr(h, "\"sessions\":[{") && strstr(h, "\"typical\":{\"CW\":") && strstr(h, "\"now\":{"));
  /* the last opening: the band's score = its modes' scores weighted */
  const char *m_cw = last ? strstr(last, "\"CW\":") : NULL, *m_js = last ? strstr(last, "\"JS8\":") : NULL;
  const double w_cw = m_cw ? num(m_cw, "w") : NAN, w_f8 = f8 ? num(f8, "w") : NAN, w_js = m_js ? num(m_js, "w") : NAN;
  const double mix = (w_cw * num(m_cw, "raw") + w_f8 * num(f8, "raw") + w_js * num(m_js, "raw")) / (w_cw + w_f8 + w_js);
  printf("       weights: CW %.2f, FT8 %.2f, JS8 %.2f; the band's score %.1f, weighted %.2f\n", w_cw, w_f8, w_js,
         num(last, "raw"), mix);
  check("a mode's weight by the stations it usually hears: FT8 (400) ≥ 0.9, JS8 (1–3) ≤ 0.15",
        w_f8 >= 0.9 && w_js <= 0.15 && w_cw > w_js && w_cw < w_f8);
  check("the band's score is its modes' scores weighted (± 0.06)", fabs(num(last, "raw") - mix) <= 0.06);
  g_free(h);

  printf("== the fifths: the scores ranked once more among every band's\n");
  double qlo = 100, qhi = 0, rlo = 100, rhi = 0;
  gboolean first_held = FALSE, first_seen = FALSE;
  for (int bi = 0; bi < 2; bi++) {
    char *hb = skim_hd_prop_hist_json(p, bi ? "20m" : "40m", 400);
    for (const char *s = strstr(hb, "{\"t\":"); s; s = strstr(s + 1, "{\"t\":")) {
      const double q = num(s, "idx"), r = num(s, "raw");
      if (!isfinite(r)) { continue; }
      if (!first_seen) { first_seen = TRUE; first_held = !isfinite(q); }
      if (isfinite(q)) { qlo = MIN(qlo, q); qhi = MAX(qhi, q); rlo = MIN(rlo, r); rhi = MAX(rhi, r); }
    }
    g_free(hb);
  }
  printf("       40m and 20m: scores %.1f–%.1f, the index %.1f–%.1f\n", rlo, rhi, qlo, qhi);
  check("the first score has no index: under 10 openings to rank it among", first_seen && first_held);
  check("the index spreads over the fifths: lowest ≤ 20, highest ≥ 80", qlo <= 20 && qhi >= 80);
  check("… wider than the scores themselves", qhi - qlo > rhi - rlo);
  char *jb = skim_hd_prop_band_json(p, 1);
  check("status: idx, its category (1–5), the openings known", num(jb, "cat") >= 1 && num(jb, "n") >= 10);
  g_free(jb);

  printf("== a contest, a half-decoded opening\n");
  gint64 day = t0 + 16 * 86400;
  day_spots(p, day + 300 * 60, 1, "CW", 600, 15, 600, 15);
  for (gint64 t = day; t < day + 86400; t += 60) { skim_hd_prop_minute(p, t, on); }
  jb = skim_hd_prop_band_json(p, 1);
  check("CW calls ×10: flagged a contest", strstr(jb, "\"contest\":true") != NULL);
  g_free(jb);
  day += 86400;
  day_spots(p, day + 300 * 60, 1, "CW", 60, 22, 600, 15);
  for (gint64 t = day; t < day + 86400; t += 60) {
    guint half[3] = { 0x5, (t - day) < 6 * 3600 ? 0x5 : 0, 0x5 };   /* 20m: 4 h + 6 h of its opening */
    skim_hd_prop_minute(p, t, half);
  }
  jb = skim_hd_prop_band_json(p, 1);
  check("decoded half the time: partial", strstr(jb, "\"partial\":true") != NULL);
  const double n_before = num(jb, "n");
  g_free(jb);

  printf("== a restart\n");
  day += 86400;
  day_spots(p, day + 300 * 60, 1, "CW", 30, 10, 300, 15);
  for (gint64 t = day; t < day + 600 * 60; t += 60) { skim_hd_prop_minute(p, t, on); }
  char *a = skim_hd_prop_hist_json(p, "20m", 400);
  skim_hd_prop_free(p);
  p = skim_hd_prop_new(names, centre, 3, TRUE, lat, lon, dir, day + 600 * 60);
  char *b = skim_hd_prop_hist_json(p, "20m", 400);
  const char *na = strstr(a, "\"now\":"), *nb = strstr(b, "\"now\":");
  check("the opening running comes back whole after a restart", na && nb && strcmp(na, nb) == 0);
  const char *sa = strstr(a, "\"sessions\":"), *sb = strstr(b, "\"sessions\":");
  check("… every index the same, ranked again from the file",
        sa && sb && na - sa == nb - sb && strncmp(sa, sb, (size_t)(na - sa)) == 0);
  jb = skim_hd_prop_band_json(p, 1);
  check("… and the history with it (the partial one not counted)", num(jb, "n") == n_before);
  g_free(jb);
  g_free(a);
  g_free(b);
  check("an unknown band: no history", skim_hd_prop_hist_json(p, "6m", 30) == NULL);
  skim_hd_prop_free(p);

  printf("== the NCDXF beacons, on a band where nothing else decodes\n");
  with_beacons(names, centre, t0);

  char *cmd = g_strdup_printf("rm -rf '%s'", dir);
  if (system(cmd)) { /* a temp dir left */ }
  g_free(cmd);
  g_free(dir);
  printf("\n%s (%d of %d checks failed)\n", fails ? "FAIL" : "PASS", fails, checks);
  return fails ? 1 : 0;
}
