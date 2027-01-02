/* ncdxf_replay_main.c — a recording of a band through the beacons' detector:
 * every slot it measured, then how often each beacon was heard (docs/NCDXF.md).
 *
 *   ionospotter-ncdxf-replay [--dir DIR] [--ppm P] [--locator LOC] [--path-us U]
 *                            NAME A.cf32 [B.cf32] [NAME A.cf32 [B.cf32]] …
 *
 * Each FILE.cf32 has its FILE.cf32.meta beside it ([record]'s: rate_hz,
 * center_hz, start_unix). --dir: the history is written there as IonoSpotter writes it, so
 * a station started on that state dir shows it. Bands go one after another,
 * each from its own start.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "headless/ncdxf.h"

#define BLOCK 4096u

static guint hits[SKIM_NCDXF_BANDS][SKIM_NCDXF_N][4];
static gboolean quiet;

static void on_hit(guint k, guint b, gint64 utc, int state, const SkimNcdxfHit *o, gpointer user) {
  (void)user;
  hits[k][b][state]++;
  if (quiet) { return; }
  const gint64 s = utc % 86400;
  printf("%02d:%02d:%02d %s %-6s %-6s score %6.1f match %.2f rival %.2f  %+7.2f Hz %5.0f ms  snr %+5.1f (%+5.1f %+5.1f)  noise %6.1f  dashes %u [%+.0f %+.0f %+.0f %+.0f]\n",
         (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60), SKIM_NCDXF_BAND[k], SKIM_NCDXF_BEACON[b].call,
         state == SKIM_NCDXF_HEARD ? "HEARD" : state == SKIM_NCDXF_MAYBE ? "maybe" : "-", o->score, o->match, o->rival, o->f, 1000 * o->t,
         o->snr, o->snr_ant[0], o->snr_ant[1], o->noise, o->dashes, o->dash[0], o->dash[1], o->dash[2], o->dash[3]);
}

static gboolean meta(const char *path, double *rate, double *centre, gint64 *start_us) {
  char *m = g_strconcat(path, ".meta", NULL), *t = NULL;
  *rate = *centre = 0;
  *start_us = 0;
  if (g_file_get_contents(m, &t, NULL, NULL)) {
    char **l = g_strsplit(t, "\n", -1);
    for (guint i = 0; l[i]; i++) {
      char **f = g_strsplit_set(l[i], "=:", 2);
      if (f[0] && f[1]) {
        const char *k = g_strstrip(f[0]), *v = g_strstrip(f[1]);
        if (strstr(k, "rate")) { *rate = g_ascii_strtod(v, NULL); }
        else if (strstr(k, "center") || strstr(k, "centre")) { *centre = g_ascii_strtod(v, NULL); }
        else if (!strcmp(k, "start_unix")) { *start_us = (gint64)(g_ascii_strtod(v, NULL) * 1e6); }
      }
      g_strfreev(f);
    }
    g_strfreev(l);
  }
  g_free(t);
  g_free(m);
  return *rate > 0 && *centre > 0 && *start_us > 0;
}

int main(int argc, char **argv) {
  const char *dir = NULL, *loc = NULL;
  double ppm = 0, path = 0;
  int i = 1;
  for (; i < argc && argv[i][0] == '-'; i++) {
    if (!strcmp(argv[i], "--quiet")) { quiet = TRUE; continue; }
    if (i + 1 >= argc) { break; }
    if (!strcmp(argv[i], "--dir")) { dir = argv[++i]; }
    else if (!strcmp(argv[i], "--ppm")) { ppm = atof(argv[++i]); }
    else if (!strcmp(argv[i], "--locator")) { loc = argv[++i]; }
    else if (!strcmp(argv[i], "--path-us")) { path = atof(argv[++i]); }
  }
  if (i + 1 >= argc) {
    fprintf(stderr, "usage: %s [--dir DIR] [--ppm P] [--locator LOC] [--path-us U] NAME A.cf32 [B.cf32] …\n", argv[0]);
    return 2;
  }
  SkimHdNcdxfConfig c = { .dir = dir, .clock_ppm = ppm, .path_us = &path };
  if (loc && strlen(loc) >= 4) {
    c.have_pos = TRUE;
    c.lon = (g_ascii_toupper(loc[0]) - 'A') * 20 - 180 + (loc[2] - '0') * 2 + 1;
    c.lat = (g_ascii_toupper(loc[1]) - 'A') * 10 - 90 + (loc[3] - '0') + 0.5;
  }
  const gint64 t0 = g_get_monotonic_time();
  double air = 0;
  while (i < argc) {
    const char *name = argv[i++];
    FILE *f[2] = { NULL, NULL };
    double rate = 0, centre = 0;
    gint64 start = 0;
    for (guint a = 0; a < 2 && i < argc && g_str_has_suffix(argv[i], ".cf32"); a++, i++) {
      double r, ce;
      gint64 st;
      if (!meta(argv[i], &r, &ce, &st) || !(f[a] = fopen(argv[i], "rb"))) { fprintf(stderr, "%s: no such recording, or no .meta\n", argv[i]); return 2; }
      if (!a) { rate = r; centre = ce; start = st; } else if (r != rate || ce != centre) { fprintf(stderr, "%s: not the same receiver\n", argv[i]); return 2; }
    }
    if (!f[0]) { fprintf(stderr, "%s: no file\n", name); return 2; }
    SkimHdNcdxf *h = skim_hd_ncdxf_new(&c, 1, &name, &centre, &rate);
    if (!h) { fprintf(stderr, "%s: no beacon frequency in it\n", name); return 2; }
    skim_hd_ncdxf_set_hit_cb(h, on_hit, NULL);
    float *x[2] = { g_new(float, 2 * BLOCK), g_new(float, 2 * BLOCK) };
    guint64 n = 0;
    for (;;) {
      const size_t g = fread(x[0], 8, BLOCK, f[0]);
      if (f[1] && fread(x[1], 8, BLOCK, f[1]) != g) { break; }
      if (!g) { break; }
      n += g;
      skim_hd_ncdxf_push(h, 0, x[0], f[1] ? x[1] : NULL, (guint)g, start + (gint64)((double)(n - 1) * 1e6 / rate));
    }
    air += (double)n / rate;
    skim_hd_ncdxf_free(h);
    for (guint a = 0; a < 2; a++) { if (f[a]) { fclose(f[a]); } g_free(x[a]); }
  }
  for (guint k = 0; k < SKIM_NCDXF_BANDS; k++) {
    for (guint b = 0; b < SKIM_NCDXF_N; b++) {
      const guint *v = hits[k][b], s = v[1] + v[2] + v[3];
      if (s && (v[2] || v[3])) { printf("%s %-6s heard %u maybe %u of %u\n", SKIM_NCDXF_BAND[k], SKIM_NCDXF_BEACON[b].call, v[3], v[2], s); }
    }
  }
  const double el = (double)(g_get_monotonic_time() - t0) / 1e6;
  printf("%.0f s of air in %.1f s (%.2f %% of a core)\n", air, el, 100 * el / air);
  return 0;
}
