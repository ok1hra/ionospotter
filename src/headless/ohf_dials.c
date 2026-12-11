/* ohf_dials.c — OHF's dial frequencies (ohf.h): the default list, [ohf] dials
 * read, the band a dial lies in. Apart from ohf.c so the config's parser
 * (and every test that links it) needs nothing else of OHF.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "ohf.h"

#include <math.h>
#include <string.h>

const SkimOhfDial SKIM_OHF_DIALS[] = {
  { "40m", 7088000, FALSE }, { "30m", 10133000, TRUE }, { "20m", 14115000, FALSE }, { "10m", 28110000, FALSE },
  { NULL, 0, FALSE },
};

static const struct { double lo, hi; const char *name; } BANDS[] = {
  { 1.80e6, 2.00e6, "160m" }, { 3.50e6, 4.00e6, "80m" }, { 5.25e6, 5.45e6, "60m" }, { 7.00e6, 7.30e6, "40m" },
  { 10.10e6, 10.15e6, "30m" }, { 14.00e6, 14.35e6, "20m" }, { 18.068e6, 18.168e6, "17m" },
  { 21.00e6, 21.45e6, "15m" }, { 24.89e6, 24.99e6, "12m" }, { 28.00e6, 29.70e6, "10m" },
  { 50.00e6, 54.00e6, "6m" },
};

static const char *band_of(double hz) {
  for (guint i = 0; i < G_N_ELEMENTS(BANDS); i++) { if (hz >= BANDS[i].lo && hz <= BANDS[i].hi) { return BANDS[i].name; } }
  return "";
}

guint skim_ohf_parse_dials(const char *text, SkimOhfDial *out, char (*bands)[8], guint max, char **bad) {
  if (bad) { *bad = NULL; }
  guint n = 0;
  char *trim = g_strstrip(g_strdup(text ? text : ""));
  const gboolean blank = !*trim;
  g_free(trim);
  if (blank) {
    for (const SkimOhfDial *d = SKIM_OHF_DIALS; d->band && n < max; d++) {
      out[n] = *d;
      g_strlcpy(bands[n], d->band, sizeof bands[n]);
      out[n].band = bands[n];
      n++;
    }
    return n;
  }
  char **w = g_strsplit_set(text, " ,;\t\n", -1);
  for (char **x = w; *x; x++) {
    if (!**x) { continue; }
    char *t = g_strdup(*x);
    gboolean narrow = FALSE;
    const gsize l = strlen(t);
    if (l && (t[l - 1] == 'n' || t[l - 1] == 'N')) { narrow = TRUE; t[l - 1] = 0; }
    char *end = NULL;
    double v = g_ascii_strtod(t, &end);
    if (!end || *end || !(v > 0)) {
      if (bad && !*bad) { *bad = g_strdup(*x); }
      g_free(t);
      continue;
    }
    g_free(t);
    const double hz = v < 1000 ? v * 1e6 : v < 1e6 ? v * 1e3 : v;
    if (n >= max) { break; }
    out[n].dial_hz = round(hz);
    out[n].narrow = narrow;
    g_strlcpy(bands[n], band_of(hz), sizeof bands[n]);
    out[n].band = bands[n];
    n++;
  }
  g_strfreev(w);
  return n;
}

char *skim_ohf_default_dials(void) {
  GString *s = g_string_new(NULL);
  for (const SkimOhfDial *d = SKIM_OHF_DIALS; d->band; d++) {
    g_string_append_printf(s, "%s%.3f%s", s->len ? " " : "", d->dial_hz / 1e6, d->narrow ? "n" : "");
  }
  return g_string_free(s, FALSE);
}

gboolean skim_ohf_covers(double centre, double rate, double dial_hz) {
  const double edge = 0.45 * rate;
  return dial_hz + SKIM_OHF_LO_HZ >= centre - edge && dial_hz + SKIM_OHF_HI_HZ <= centre + edge;
}

