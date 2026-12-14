/* skrf-check — reads what rp/spike/skrf recorded from IonoSpotter's own
 * bitstream (docs/BOARDS.md "Live checks", tools/rp-slot-check.sh).
 *
 *   skrf-check xmap RATE STEP FILE...
 *       slot s (the s-th FILE, a .cf32 as skrf writes it: raw, RF-inverted)
 *       was tuned STEP·(s+1) Hz under one steady carrier, so the carrier
 *       must show at STEP·(s+1) and nowhere else. Prints, a slot a line,
 *       where within 10 dB of the slot's strongest the offsets ±STEP·(k+1)
 *       stand ("-3" = at −3·STEP…, "." = nothing); a slot right has its own
 *       k alone. Last line: "slots right: R of N"; exit 0 when R = N.
 *       A slip of the time-shared chain (BOARDS.md "3b", fixed in 0.9) shows
 *       as a slot holding a neighbour's carrier.
 *   skrf-check phase A B RATE OFFSET
 *       two slots on one frequency, IN1 and IN2: the complex amplitude at
 *       OFFSET Hz (signed, in the raw file) each 0.1 s — the levels and the
 *       phase B − A; last line its mean and standard deviation. One signal
 *       split to both inputs should hold a phase within a degree or two.
 *   skrf-check same A B SKIP
 *       two slots on one frequency, rate and input must be bit-identical
 *       (FPGA.md "Measured") — after the first SKIP samples: the filters'
 *       data memory is not cleared at a sync, so the start still carries
 *       the last run's samples where those slots were tuned elsewhere.
 *       Prints how many samples differ; exit 0 when none.
 *
 * Build: cc -O2 -o skrf-check tools/skrf-check.c -lfftw3f -lm
 */
#include <complex.h>
#include <fftw3.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NFFT = 16384 };

static int cmpd(const void *a, const void *b) {
  const double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}

static int xmap(double rate, double step, int nf, char **files) {
  fftwf_complex *x = fftwf_malloc(sizeof(fftwf_complex) * NFFT), *X = fftwf_malloc(sizeof(fftwf_complex) * NFFT);
  fftwf_plan p = fftwf_plan_dft_1d(NFFT, x, X, FFTW_FORWARD, FFTW_ESTIMATE);
  float *buf = malloc(8 * NFFT);
  double *ps = malloc(sizeof(double) * NFFT), *w = malloc(sizeof(double) * NFFT);
  double *pk = malloc(sizeof(double) * 2 * nf), *srt = malloc(sizeof(double) * NFFT);
  for (int i = 0; i < NFFT; i++) { w[i] = 0.5 - 0.5 * cos(2 * M_PI * i / NFFT); }
  int right = 0;
  for (int f = 0; f < nf; f++) {
    FILE *fp = fopen(files[f], "rb");
    if (!fp) { fprintf(stderr, "skrf-check: %s: cannot open\n", files[f]); return 2; }
    fseek(fp, (long)(0.3 * rate) * 8, SEEK_SET);           /* past the filters' start */
    memset(ps, 0, sizeof(double) * NFFT);
    int blocks = 0;
    while (fread(buf, 8, NFFT, fp) == NFFT) {
      for (int i = 0; i < NFFT; i++) { x[i] = (buf[2 * i] + I * buf[2 * i + 1]) * w[i]; }
      fftwf_execute(p);
      for (int i = 0; i < NFFT; i++) { ps[i] += cabsf(X[i]) * cabsf(X[i]); }
      blocks++;
    }
    fclose(fp);
    const char *nm = strrchr(files[f], '/') ? strrchr(files[f], '/') + 1 : files[f];
    if (!blocks) { printf("%-24s too short\n", nm); continue; }
    double mx = 0;
    for (int j = 0; j < 2 * nf; j++) {                       /* j < nf: +, else − */
      double off = (j < nf ? 1 : -1) * step * ((j % nf) + 1);
      int b0 = (int)lround(off / rate * NFFT);
      double m = 0;
      for (int b = b0 - 4; b <= b0 + 4; b++) { if (ps[(b + NFFT) % NFFT] > m) { m = ps[(b + NFFT) % NFFT]; } }
      pk[j] = m;
      if (m > mx) { mx = m; }
    }
    memcpy(srt, ps, sizeof(double) * NFFT);
    qsort(srt, NFFT, sizeof(double), cmpd);
    const double snr = 10 * log10(mx / srt[NFFT / 2]);        /* the carrier over the median bin */
    printf("%-24s", nm);
    int own = 0, other = 0;
    for (int k = 0; k < nf; k++) {
      const int a = 10 * log10(pk[k] / mx) > -10, b = 10 * log10(pk[k + nf] / mx) > -10;
      if (a && b) { printf(" ±%-2d", k); } else if (a) { printf(" +%-2d", k); } else if (b) { printf(" -%-2d", k); }
      else { printf("  . "); }
      if (a || b) { if (k == f) { own = 1; } else { other = 1; } }
    }
    if (snr < 15) {
      printf("  weak (%.0f dB over the noise: a stronger carrier, or a generator)\n", snr);
      continue;
    }
    printf("  %s (%.0f dB)\n", own && !other ? "ok" : "WRONG", snr);
    right += own && !other;
  }
  printf("slots right: %d of %d\n", right, nf);
  return right == nf ? 0 : 1;
}

static int phase(const char *fa, const char *fb, double rate, double f) {
  FILE *a = fopen(fa, "rb"), *b = fopen(fb, "rb");
  if (!a || !b) { fprintf(stderr, "skrf-check: cannot open %s or %s\n", fa, fb); return 2; }
  const int n = (int)(rate / 10);
  float *x = malloc(8 * (size_t)n), *y = malloc(8 * (size_t)n);
  long k0 = 0;
  int seg = 0;
  double s = 0, s2 = 0;
  while (fread(x, 8, (size_t)n, a) == (size_t)n && fread(y, 8, (size_t)n, b) == (size_t)n) {
    double complex A = 0, B = 0;
    for (int i = 0; i < n; i++) {
      const double complex e = cexp(-I * 2 * M_PI * f * (double)(k0 + i) / rate);
      A += (x[2 * i] + I * x[2 * i + 1]) * e;
      B += (y[2 * i] + I * y[2 * i + 1]) * e;
    }
    k0 += n;
    const double ph = carg(B * conj(A)) * 180 / M_PI;
    if (seg >= 3) { s += ph; s2 += ph * ph; }                /* past the filters' start */
    if (seg % 10 == 0) {
      printf("t %5.1f s  A %7.1f dB  B %7.1f dB  phase B-A %8.2f deg\n", seg / 10.0, 20 * log10(cabs(A) / n),
             20 * log10(cabs(B) / n), ph);
    }
    seg++;
  }
  if (seg <= 3) { printf("too short\n"); return 2; }
  const double m = s / (seg - 3);
  printf("phase mean %.2f deg, sd %.2f deg over %d segments of 0.1 s\n", m, sqrt(fmax(0, s2 / (seg - 3) - m * m)),
         seg - 3);
  return 0;
}

static int same(const char *fa, const char *fb, long skip) {
  FILE *a = fopen(fa, "rb"), *b = fopen(fb, "rb");
  if (!a || !b) { fprintf(stderr, "skrf-check: cannot open %s or %s\n", fa, fb); return 2; }
  float x[2], y[2];
  long i = 0, diff = 0, first = -1, n = 0;
  while (fread(x, 4, 2, a) == 2 && fread(y, 4, 2, b) == 2) {
    if (i++ < skip) { continue; }
    n++;
    if (memcmp(x, y, sizeof(x)) != 0) { if (first < 0) { first = i - 1; } diff++; }
  }
  if (n == 0) { printf("too short\n"); return 2; }
  if (diff) { printf("twins: %ld of %ld samples differ, the first at sample %ld\n", diff, n, first); }
  else { printf("twins: identical (%ld samples after the first %ld)\n", n, skip); }
  return diff ? 1 : 0;
}

int main(int argc, char **argv) {
  if (argc >= 5 && !strcmp(argv[1], "xmap")) { return xmap(atof(argv[2]), atof(argv[3]), argc - 4, argv + 4); }
  if (argc == 6 && !strcmp(argv[1], "phase")) { return phase(argv[2], argv[3], atof(argv[4]), atof(argv[5])); }
  if (argc == 5 && !strcmp(argv[1], "same")) { return same(argv[2], argv[3], atol(argv[4])); }
  fprintf(stderr, "usage: skrf-check xmap RATE STEP FILE...\n       skrf-check phase A B RATE OFFSET\n"
                  "       skrf-check same A B SKIP\n");
  return 2;
}
