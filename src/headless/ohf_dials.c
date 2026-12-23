/* ohf_dials.c — OHF's dial frequencies (ohf.h): the default list, [ohf] dials
 * read, the band a dial lies in. Apart from ohf.c so the config's parser
 * (and every test that links it) needs nothing else of OHF.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "ohf.h"

#include <math.h>
#include <string.h>

/* Every calling frequency of open-hf-2800's band plan profiles — a spotter
 * hears every region's stations, not one licence's. n (narrow, TRUE) where
 * every profile naming the dial calls it narrow (the four 500 Hz slots); a
 * dial any profile calls wide is decoded whole. deep (the 4th field) where the
 * Deep-SNR beacons are called: every narrow one ("500 Hz + OHFD") and US 60 m
 * channels 2 and 4 ("quiet shared Narrow/OHFD"). 4 m and up left out. Made by
 * tools/ohf-dials.py from open-hf-2800 d9922de (v0.6.0-beta.3; 50a75f4, v0.6.1-beta.3, left them), profiles/:
 * every one 2026-12-19.2 (Wide and Narrow + OHFD calling frequencies apart). */
const SkimOhfDial SKIM_OHF_DIALS[] = {
  { "160m", 1845000, FALSE, FALSE },  /* every profile */
  { "160m", 1850000, TRUE, TRUE },    /* every profile */
  { "80m", 3581000, FALSE, FALSE },   /* iaru-r2, unrestricted, us-fcc */
  { "80m", 3585000, TRUE, TRUE },     /* every profile */
  { "80m", 3635000, FALSE, FALSE },   /* iaru-r1, iaru-r3, uk-rsgb, unrestricted */
  { "60m", 5330500, FALSE, FALSE },   /* us-fcc */
  { "60m", 5346500, FALSE, TRUE },    /* us-fcc */
  { "60m", 5354000, TRUE, TRUE },     /* iaru-r1, iaru-r2, iaru-r3, uk-rsgb, unrestricted */
  { "60m", 5357000, FALSE, FALSE },   /* iaru-r1, iaru-r2, iaru-r3, unrestricted, us-fcc */
  { "60m", 5367000, FALSE, FALSE },   /* uk-rsgb */
  { "60m", 5371500, FALSE, TRUE },    /* us-fcc */
  { "60m", 5403500, FALSE, FALSE },   /* uk-rsgb, us-fcc */
  { "40m", 7044000, TRUE, TRUE },     /* every profile */
  { "40m", 7058000, FALSE, FALSE },   /* iaru-r1, iaru-r3, uk-rsgb, unrestricted */
  { "40m", 7088000, FALSE, FALSE },   /* iaru-r2, unrestricted, us-fcc */
  { "30m", 10145000, TRUE, TRUE },    /* every profile */
  { "20m", 14085000, TRUE, TRUE },    /* every profile */
  { "20m", 14145000, FALSE, FALSE },  /* every profile */
  { "17m", 18095000, FALSE, FALSE },  /* iaru-r2, unrestricted, us-fcc */
  { "17m", 18106200, TRUE, TRUE },    /* every profile */
  { "17m", 18122000, FALSE, FALSE },  /* iaru-r1, iaru-r3, uk-rsgb */
  { "15m", 21085000, TRUE, TRUE },    /* every profile */
  { "15m", 21165000, FALSE, FALSE },  /* every profile */
  { "12m", 24908000, FALSE, FALSE },  /* unrestricted, us-fcc */
  { "12m", 24926000, TRUE, TRUE },    /* every profile */
  { "12m", 24942000, FALSE, FALSE },  /* iaru-r1, iaru-r2, iaru-r3, uk-rsgb */
  { "10m", 28105000, TRUE, TRUE },    /* every profile */
  { "10m", 28110000, FALSE, FALSE },  /* iaru-r2, unrestricted, us-fcc */
  { "10m", 28322000, FALSE, FALSE },  /* iaru-r1, iaru-r3, uk-rsgb */
  { "6m", 50330000, FALSE, FALSE },   /* every profile */
  { "6m", 50335000, TRUE, TRUE },     /* every profile */
  { NULL, 0, FALSE, FALSE },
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
  const gboolean blank = !*trim, none = !g_ascii_strcasecmp(trim, "none");
  g_free(trim);
  if (none) { return 0; }                           /* every dial off (Settings' table) */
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
    gboolean narrow = FALSE, deep = FALSE;
    for (gsize l = strlen(t); l > 1; l--) {        /* "nd", "dn", "n", "d" */
      const char c = g_ascii_tolower(t[l - 1]);
      if (c == 'n' && !narrow) { narrow = TRUE; }
      else if (c == 'd' && !deep) { deep = TRUE; }
      else { break; }
      t[l - 1] = 0;
    }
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
    out[n].deep = narrow || deep;                  /* OHFD: narrow, d, or the band plans' */
    for (const SkimOhfDial *d = SKIM_OHF_DIALS; d->band; d++) {
      if (fabs(d->dial_hz - out[n].dial_hz) < 1 && d->deep) { out[n].deep = TRUE; }
    }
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
    char mhz[24];
    g_snprintf(mhz, sizeof mhz, "%.4f", d->dial_hz / 1e6);      /* 5.3305: 60 m's channels lie on 500 Hz */
    for (gsize l = strlen(mhz); l > 0 && mhz[l - 1] == '0' && strchr(mhz, '.') + 4 < mhz + l; l--) { mhz[l - 1] = 0; }
    g_string_append_printf(s, "%s%s%s", s->len ? " " : "", mhz, d->narrow ? "n" : "");
  }
  return g_string_free(s, FALSE);
}

gboolean skim_ohf_covers(double centre, double rate, double dial_hz) {
  const double edge = 0.45 * rate;
  return dial_hz + SKIM_OHF_LO_HZ >= centre - edge && dial_hz + SKIM_OHF_HI_HZ <= centre + edge;
}

