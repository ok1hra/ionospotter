/* timesig_replay_main.c — a recording of one long-wave time signal through
 * its decoder: what it reads and when its marks come (docs/TIMESIGNALS.md).
 *
 *   ionospotter-timesig-replay STATION FILE.cf32 RATE OFFSET_HZ [STAMPS]
 *
 * RATE: the samples a second as the receiver counts them; OFFSET_HZ: where
 * the carrier lies in the recording. STAMPS: "sample gps_second_of_week
 * nanosecond …" a line (a KiwiSDR's blocks): each mark is then said against
 * GPS time, so against UTC. RATE a whole multiple of about 2000.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decim.h"
#include "headless/timesig_dec.h"

#define GPS_UTC 18                      /* seconds, since 2017                    */
#define NCOEF   140

typedef struct { double n, t; } Stamp;  /* t: UTC seconds within the week         */
static Stamp *st;
static guint  nst;
static double M;
static double secs_week(gint64 utc) { return (double)((utc - 3 * 86400) % 604800); }   /* from Sunday */

/* A sample of the decoder's → UTC within the week, a straight line through
 * the stamps around it. */
static double at_utc(double n) {
  const double x = n * M - NCOEF / 2.0;
  double sx = 0, sy = 0, sxx = 0, sxy = 0, k = 0;
  for (guint i = 0; i < nst; i++) {
    if (fabs(st[i].n - x) > 40 * 12000) { continue; }
    const double a = st[i].n - x, b = st[i].t - st[0].t;
    sx += a; sy += b; sxx += a * a; sxy += a * b; k++;
  }
  if (k < 10) { return NAN; }
  const double slope = (k * sxy - sx * sy) / (k * sxx - sx * sx);
  return st[0].t + (sy - slope * sx) / k;
}

static void on_time(SkimTsDec *d, const SkimTsTime *t, double n, gpointer user) {
  (void)user;
  (void)d;
  if (getenv("TS_N")) { printf("n %.2f ", n * M - NCOEF / 2.0); }
  printf("time    %04d-%02d-%02d %02d:%02d:%02d wd %d UTC%+d%s%s%s%s", t->year, t->mon, t->day, t->hour, t->min, t->sec,
         t->wday, t->offset_min / 60, t->dst ? " summer" : "", t->dst_change ? " change announced" : "",
         t->leap ? " leap announced" : "", t->fixed ? " (RS fixed)" : "");
  if (t->have_dut1) { printf(" DUT1 %+d ms", t->dut1_ms); }
  if (nst) { printf("  arrived %+.3f ms", 1000 * remainder(at_utc(n) - secs_week(t->utc), 604800)); }
  printf("\n");
}

static void on_measure(SkimTsDec *d, const SkimTsMeasure *m, gpointer user) {
  (void)user;
  const SkimTsStation *s = &SKIM_TS_STATION[skim_ts_dec_id(d)];
  printf("window  %2u marks, match %.2f, C/N0 %.1f dB-Hz, se %.1f us, carrier %+.4f Hz (%+.3f ppm)", m->seconds, m->match,
         m->cn0, 1e6 * m->se / 2000, m->freq_hz, 1e6 * m->freq_hz / s->hz);
  if (nst) {
    const double u = at_utc(m->n);
    printf("  arrived %+.4f ms%s", 1000 * (m->utc ? remainder(u - secs_week(m->utc), 604800) : remainder(u, 1)),
           m->utc ? "" : " (of a second)");
  }
  printf("\n");
}

int main(int argc, char **argv) {
  if (argc < 5) {
    fprintf(stderr, "usage: %s STATION FILE.cf32 RATE OFFSET_HZ [STAMPS]\n", argv[0]);
    return 2;
  }
  int id = -1;
  for (int i = 0; i < SKIM_TS_N; i++) { if (!strcmp(argv[1], SKIM_TS_STATION[i].key)) { id = i; } }
  FILE *f = fopen(argv[2], "rb");
  if (id < 0 || !f) { fprintf(stderr, "%s: no such station or file\n", argv[0]); return 2; }
  const double rate = atof(argv[3]), off = atof(argv[4]);
  M = rint(rate / 2000);
  if (argc > 5) {
    FILE *g = fopen(argv[5], "r");
    double n, s, ns;
    char line[200];
    st = g_new(Stamp, 100000);
    while (g && nst < 100000 && fgets(line, sizeof line, g)) {
      if (sscanf(line, "%lf %lf %lf", &n, &s, &ns) == 3 && s > 0) { st[nst++] = (Stamp){ n, s + ns * 1e-9 - GPS_UTC }; }
    }
    if (g) { fclose(g); }
    if (nst > 2) { nst -= 2; memmove(st, st + 2, nst * sizeof(Stamp)); }
  }
  SkimTsCb cb = { on_time, on_measure, NULL };
  SkimTsDec *d = skim_ts_dec_new((SkimTsId)id, rate / M, 0, &cb);
  const guint nin = 40 * (guint)M;
  SkimDecim *dec = skim_decim_new((guint)M, 40, rate / M, 900, NCOEF);
  float *in = g_new(float, 2 * nin), o[80];
  double out[80], ph[2] = { 1, 0 };
  const double step[2] = { cos(-2 * G_PI * off / rate), sin(-2 * G_PI * off / rate) };
  SkimTsStatus was = { 0 };
  guint64 n = 0;
  while (fread(in, 2 * sizeof(float), nin, f) == nin) {
    skim_decim_shift(dec, in, nin, ph, step);
    skim_decim_run(dec, out);
    for (guint i = 0; i < 80; i++) { o[i] = (float)out[i]; }
    skim_ts_dec_push(d, o, 40);
    n += 40;
    SkimTsStatus s;
    skim_ts_dec_status(d, &s);
    if (s.state != was.state) { printf("%5.1f s  %s\n", n / (rate / M), skim_ts_state_name(s.state)); }
    if (getenv("TS_BITS") && s.n != was.n) { printf("  %2u %s match %.2f\n", s.minute_sec, s.bits, s.match); }
    was = s;
  }
  printf("end     %s, C/N0 %.1f, codes %u good %u bad, minute '%s'\n", skim_ts_state_name(was.state), was.cn0, was.ok, was.bad, was.bits);
  fclose(f);
  skim_ts_dec_free(d);
  skim_decim_free(dec);
  g_free(in);
  g_free(st);
  return 0;
}
