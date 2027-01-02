/* ncdxf_det.c — see ncdxf_det.h. What is measured, docs/NCDXF.md "Is it
 * there":
 *
 *   x(s)  the samples of a segment s (a mark, a space) summed at a frequency
 *   P     a power fitted to |x|² = P·T² + N·T over the marks; over the spaces
 *         the same: a carrier has as much there, a beacon nothing
 *   score (P marks − P spaces) in what noise alone scatters that difference by
 *
 * The 1- and 0.1-W dashes count as spaces: a second long each, 20 and 30 dB
 * down, they are the surest place to tell a beacon from a carrier.
 *
 * The noise is taken at other frequencies beside the beacon's, in short pieces
 * under a window (a strong beacon's own keying stays out of it): what most of
 * them have is the slot's, and a segment where they all have much more — a
 * pulse of a thunderstorm or a switching supply lifts every frequency at once —
 * weighs the less instead of passing for a mark.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "ncdxf_det.h"

#include <math.h>
#include <string.h>

#define BIN      8u                     /* samples of a bin (8 ms); inside one the sum is a line */
#define NREF     32u                    /* frequencies the noise is read at, half to each side   */
#define REF_GAP  12.0                   /* … the first so far beyond the search, Hz              */
#define REF_TOP  310.0                  /* … the last: the front end is flat to there            */
#define PIECE_S  0.064                  /* the noise's pieces, every half of one    */
#define PULSE_X  1.6                    /* a segment's noise counts as its own from so many times the slot's */
#define CARRIER  0.3                    /* the spaces hold more of the marks' power than this: no beacon */
#define PART     0.1                    /* the call and its dash: neither less than this of the other's power */
#define TRIM_S   0.02                   /* a dash's ends left out                                 */
#define MAX_SEG  (2 * SKIM_NCDXF_MARKS)

const SkimNcdxfBeacon SKIM_NCDXF_BEACON[SKIM_NCDXF_N] = {
  { "4U1UN", "New York, United Nations", "NA", 40.77, -73.96 },   /* FN30as */
  { "VE8AT", "Inuvik, Canada", "NA", 68.31, -133.46 },            /* CP38gh */
  { "W6WX", "Mt. Umunhum, California", "NA", 37.15, -121.88 },    /* CM97bd */
  { "KH6RS", "Maui, Hawaii", "OC", 20.77, -156.38 },              /* BL10ts */
  { "ZL6B", "Masterton, New Zealand", "OC", -41.06, 175.62 },     /* RE78tw */
  { "VK6RBP", "Rolystone, Australia", "OC", -32.10, 116.04 },     /* OF87av */
  { "JA2IGY", "Mt. Asama, Japan", "AS", 34.44, 136.79 },          /* PM84jk */
  { "RR9O", "Novosibirsk, Russia", "AS", 54.98, 82.88 },          /* NO14kx */
  { "VR2B", "Hong Kong", "AS", 22.27, 114.12 },                   /* OL72bg */
  { "4S7B", "Colombo, Sri Lanka", "AS", 6.90, 79.88 },            /* MJ96wv */
  { "ZS6DN", "Pretoria, South Africa", "AF", -26.65, 27.96 },     /* KG33xi */
  { "5Z4B", "Kimathi, Kenya", "AF", -1.10, 36.88 },               /* KI88kv */
  { "4X6TU", "Tel Aviv, Israel", "AS", 32.06, 34.79 },            /* KM72jb */
  { "OH2B", "Lohja, Finland", "EU", 60.31, 24.38 },               /* KP20eh */
  { "CS3B", "Madeira, Portugal", "AF", 32.81, -17.21 },           /* IM12jt */
  { "LU4AA", "Buenos Aires, Argentina", "SA", -34.60, -58.38 },   /* GF05tj */
  { "OA4B", "Lima, Peru", "SA", -12.06, -76.96 },                 /* FH17mw */
  { "YV5B", "Caracas, Venezuela", "SA", 10.15, -66.88 },          /* FK60nd */
};
const double SKIM_NCDXF_HZ[SKIM_NCDXF_BANDS] = { 14100000, 18110000, 21150000, 24930000, 28200000 };
const char *const SKIM_NCDXF_BAND[SKIM_NCDXF_BANDS] = { "20m", "17m", "15m", "12m", "10m" };

guint skim_ncdxf_who(guint k, gint64 utc) {
  const gint64 s = ((utc % SKIM_NCDXF_CYCLE_S) + SKIM_NCDXF_CYCLE_S) % SKIM_NCDXF_CYCLE_S / SKIM_NCDXF_SLOT_S;
  return (guint)((s + SKIM_NCDXF_N - k) % SKIM_NCDXF_N);
}

guint skim_ncdxf_slot_s(guint k, guint b) { return (b + k) % SKIM_NCDXF_N * SKIM_NCDXF_SLOT_S; }

int skim_ncdxf_find(const char *call) {
  for (guint i = 0; call && i < SKIM_NCDXF_N; i++) {
    if (g_ascii_strcasecmp(call, SKIM_NCDXF_BEACON[i].call) == 0) { return (int)i; }
  }
  return -1;
}

double skim_ncdxf_km(double lat1, double lon1, double lat2, double lon2) {
  const double r = G_PI / 180, a = sin((lat2 - lat1) * r / 2), b = sin((lon2 - lon1) * r / 2);
  return 2 * 6371 * asin(sqrt(MIN(1.0, a * a + cos(lat1 * r) * cos(lat2 * r) * b * b)));
}

double skim_ncdxf_az(double lat1, double lon1, double lat2, double lon2) {
  const double r = G_PI / 180, dl = (lon2 - lon1) * r;
  const double a = atan2(sin(dl) * cos(lat2 * r), cos(lat1 * r) * sin(lat2 * r) - sin(lat1 * r) * cos(lat2 * r) * cos(dl)) / r;
  return a < 0 ? a + 360 : a;
}

static const char *const MORSE_AZ[26] = {
  ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--",
  "-.", "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--..",
};
static const char *const MORSE_09[10] = {
  "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----.",
};

guint skim_ncdxf_marks(const char *call, double t[][2]) {
  const double dot = SKIM_NCDXF_DOT_S;
  double at = 0;
  guint n = 0;
  for (const char *c = call; *c && n < SKIM_NCDXF_MARKS - SKIM_NCDXF_DASHES; c++) {
    const char *m = g_ascii_isdigit(*c) ? MORSE_09[*c - '0'] : g_ascii_isupper(*c) ? MORSE_AZ[*c - 'A'] : "";
    for (; *m && n < SKIM_NCDXF_MARKS - SKIM_NCDXF_DASHES; m++) {
      const double len = dot * (*m == '-' ? 3 : 1);
      t[n][0] = at;
      t[n++][1] = at + len;
      at += len + dot;
    }
    at += 2 * dot;
  }
  at += 4 * dot;                                 /* a word's space in all */
  for (guint k = 0; k < SKIM_NCDXF_DASHES; k++) {
    t[n][0] = at;
    t[n++][1] = at + 1.0;
    at += 1.0 + 3 * dot;
  }
  return n;
}

/* ---- the segments of a call ---------------------------------------------------- */

typedef struct {
  guint  n, marks;                      /* [0, marks) the marks, the rest the spaces */
  double t[MAX_SEG][2];
  double dash[SKIM_NCDXF_DASHES][2];
  guint64 on[2];                        /* dot by dot, a bit each: a mark            */
  guint  word;                          /* dots to the first dash                    */
} Tmpl;

static void tmpl_make(Tmpl *p, const char *call) {
  double m[SKIM_NCDXF_MARKS][2];
  const guint n = skim_ncdxf_marks(call, m), cw = n - SKIM_NCDXF_DASHES;
  p->n = 0;
  for (guint i = 0; i <= cw; i++) {              /* the call and the 100-W dash */
    p->t[p->n][0] = m[i][0];
    p->t[p->n++][1] = m[i][1];
  }
  p->marks = p->n;
  p->on[0] = p->on[1] = 0;
  p->word = (guint)lrint(m[cw][0] / SKIM_NCDXF_DOT_S);
  for (guint i = 0; i < n; i++) {
    for (guint j = (guint)lrint(m[i][0] / SKIM_NCDXF_DOT_S); j < (guint)lrint(m[i][1] / SKIM_NCDXF_DOT_S) && j < 128; j++) { p->on[j / 64] |= G_GUINT64_CONSTANT(1) << (j % 64); }
  }
  p->t[p->n][0] = -0.18;                         /* before it begins: the one before has long ended */
  p->t[p->n++][1] = -0.03;
  for (guint i = 0; i <= cw; i++) {              /* between letters, words, dashes */
    if (m[i + 1][0] - m[i][1] > 2.5 * SKIM_NCDXF_DOT_S) {
      p->t[p->n][0] = m[i][1] + 0.01;
      p->t[p->n++][1] = m[i + 1][0] - 0.01;
    }
  }
  for (guint k = 2; k < SKIM_NCDXF_DASHES; k++) {   /* 1 W and 0.1 W */
    p->t[p->n][0] = m[cw + k][0];
    p->t[p->n++][1] = m[cw + k][1];
  }
  for (guint k = 0; k < SKIM_NCDXF_DASHES; k++) {
    p->dash[k][0] = m[cw + k][0] + TRIM_S;
    p->dash[k][1] = m[cw + k][1] - TRIM_S;
  }
}

/* ---- the detector ---------------------------------------------------------------- */

typedef double Cx[2];

struct _SkimNcdxfDet {
  double fs;
  guint  max_bins;
  Cx    *sum[2];                        /* a frequency's running sums, [max_bins + 1] */
  guint  len, hop, max_pc;              /* the noise's pieces, samples             */
  float *win, *tab;                     /* their window; [NREF][2][len]            */
  double wp;                            /* its power times fs                      */
  float *pc[2];                         /* [max_pc][NREF][2] each piece at each frequency */
  double *gp;                           /* [max_pc] its noise over the slot's      */
  Tmpl   tmpl[SKIM_NCDXF_N];
  /* of the slot at hand */
  guint  bins, ants, npc;
  double lead_s;
  double n0[2];                         /* the noise density of each antenna (FS²/Hz) */
  Cx     n01;                           /* … and what they have in common: E[a b*] */
  SkimNcdxfView view;                   /* what the last one went by               */
};

SkimNcdxfDet *skim_ncdxf_det_new(double fs, guint max_n) {
  SkimNcdxfDet *d = g_new0(SkimNcdxfDet, 1);
  d->fs = fs;
  d->max_bins = max_n / BIN;
  d->len = (guint)lrint(PIECE_S * fs / 8) * 8;
  d->hop = d->len / 2;
  d->max_pc = max_n / d->hop + 1;
  d->win = g_new(float, d->len);
  d->tab = g_new(float, 2 * (gsize)NREF * d->len);
  d->gp = g_new0(double, d->max_pc);
  for (guint i = 0; i < d->len; i++) {
    d->win[i] = (float)(0.5 - 0.5 * cos(2 * G_PI * (i + 0.5) / d->len));
    d->wp += fs * d->win[i] * d->win[i];
  }
  for (guint a = 0; a < 2; a++) {
    d->sum[a] = g_new0(Cx, d->max_bins + 1);
    d->pc[a] = g_new0(float, 2 * (gsize)NREF * d->max_pc);
  }
  for (guint i = 0; i < SKIM_NCDXF_N; i++) { tmpl_make(&d->tmpl[i], SKIM_NCDXF_BEACON[i].call); }
  return d;
}

void skim_ncdxf_det_free(SkimNcdxfDet *d) {
  if (!d) { return; }
  for (guint a = 0; a < 2; a++) {
    g_free(d->sum[a]);
    g_free(d->pc[a]);
  }
  g_free(d->win);
  g_free(d->tab);
  g_free(d->gp);
  g_free(d);
}

/* The samples turned down by f Hz, summed from the start on, in s: out[k] =
 * the integral of the first k bins. The phase is the slot's own: two antennas'
 * sums at one frequency compare. */
static void sums(const SkimNcdxfDet *d, const float *iq, double f, Cx *out) {
  const double w = -2 * G_PI * f / d->fs, cr = cos(w), ci = sin(w), dt = 1 / d->fs;
  double re = 0, im = 0;
  out[0][0] = out[0][1] = 0;
  for (guint k = 0; k < d->bins; k++) {
    const double a = w * (double)(k * BIN);      /* each bin from its own angle: no drift */
    double pr = cos(a), pi = sin(a);
    const float *x = iq + 2 * (gsize)k * BIN;
    for (guint i = 0; i < BIN; i++) {
      re += x[2 * i] * pr - x[2 * i + 1] * pi;
      im += x[2 * i] * pi + x[2 * i + 1] * pr;
      const double t = pr * cr - pi * ci;
      pi = pr * ci + pi * cr;
      pr = t;
    }
    out[k + 1][0] = re * dt;
    out[k + 1][1] = im * dt;
  }
}

/* The running sum at a time (s after the slot's start), a line inside a bin. */
static inline void at(const SkimNcdxfDet *d, const Cx *s, double t, Cx v) {
  const double u = CLAMP((t + d->lead_s) * d->fs / BIN, 0, (double)d->bins);
  const guint k = MIN((guint)u, d->bins - 1);
  const double f = u - k;
  v[0] = s[k][0] + f * (s[k + 1][0] - s[k][0]);
  v[1] = s[k][1] + f * (s[k + 1][1] - s[k][1]);
}

static inline void seg(const SkimNcdxfDet *d, const Cx *s, double t0, double t1, Cx x) {
  Cx a, b;
  at(d, s, t0, a);
  at(d, s, t1, b);
  x[0] = b[0] - a[0];
  x[1] = b[1] - a[1];
}

static int cmp_d(const void *a, const void *b) {
  const double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}

static double median(double *v, guint n) {
  qsort(v, n, sizeof *v, cmp_d);
  return n & 1 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

/* One piece at every frequency: re, im of each. */
static void piece(const float *tab, const float *win, const float *iq, guint len, float *out) {
  float re[256], im[256];
  for (guint i = 0; i < len; i++) { re[i] = iq[2 * i] * win[i]; im[i] = iq[2 * i + 1] * win[i]; }
  for (guint r = 0; r < NREF; r++) {
    const float *c = tab + 2 * (gsize)r * len, *s = c + len;
    float a[8] = { 0 }, b[8] = { 0 };
    for (guint i = 0; i < len; i += 8) {
      for (guint j = 0; j < 8; j++) {
        a[j] += re[i + j] * c[i + j] - im[i + j] * s[i + j];
        b[j] += re[i + j] * s[i + j] + im[i + j] * c[i + j];
      }
    }
    for (guint j = 1; j < 8; j++) { a[0] += a[j]; b[0] += b[j]; }
    out[2 * r] = a[0];
    out[2 * r + 1] = b[0];
  }
}

/* The noise beside the search: each antenna's density over the slot, what the
 * two have in common, and how much more of it each piece has. FALSE: nothing
 * there (zeros). */
static gboolean noise(SkimNcdxfDet *d, const SkimNcdxfSlot *s, double f0, double df) {
  const double first = df + REF_GAP, top = MAX(first + 60, REF_TOP - fabs(f0)), step = (top - first) / (NREF / 2 - 1);
  const guint n = MIN(s->n, d->max_bins * BIN);
  if (n < 8 * d->len || d->len > 256) { return FALSE; }
  d->npc = MIN((n - d->len) / d->hop + 1, d->max_pc);
  for (guint r = 0; r < NREF; r++) {
    const double off = first + step * (r / 2), w = -2 * G_PI * (f0 + (r & 1 ? off : -off)) / d->fs;
    float *c = d->tab + 2 * (gsize)r * d->len;
    for (guint i = 0; i < d->len; i++) { c[i] = (float)cos(w * i); c[i + d->len] = (float)sin(w * i); }
  }
  double v[NREF], *m = g_new(double, d->npc);
  for (guint q = 0; q < d->npc; q++) { d->gp[q] = 1; }
  for (guint a = 0; a < d->ants; a++) {
    double *g = g_new(double, d->npc);
    for (guint q = 0; q < d->npc; q++) {
      float *o = d->pc[a] + 2 * (gsize)NREF * q;
      piece(d->tab, d->win, s->iq[a] + 2 * (gsize)q * d->hop, d->len, o);
      for (guint r = 0; r < NREF; r++) { v[r] = (double)o[2 * r] * o[2 * r] + (double)o[2 * r + 1] * o[2 * r + 1]; }
      g[q] = m[q] = median(v, NREF) / G_LN2 / d->wp;
    }
    d->n0[a] = median(m, d->npc);
    if (!(d->n0[a] > 0) || !isfinite(d->n0[a])) {
      g_free(g);
      g_free(m);
      return FALSE;
    }
    for (guint q = 0; q < d->npc; q++) { d->gp[q] = MAX(d->gp[q], g[q] / d->n0[a]); }
    g_free(g);
  }
  g_free(m);
  d->n01[0] = d->n01[1] = 0;
  if (d->ants == 2) {                            /* a station on one of the frequencies is not noise */
    const double l0 = 6 * d->n0[0] * d->wp, l1 = 6 * d->n0[1] * d->wp;
    double cr = 0, ci = 0, k = 0;
    for (guint q = 0; q < d->npc; q++) {
      const float *x = d->pc[0] + 2 * (gsize)NREF * q, *y = d->pc[1] + 2 * (gsize)NREF * q;
      for (guint r = 0; r < 2 * NREF && d->gp[q] < PULSE_X; r += 2) {
        if (x[r] * x[r] + x[r + 1] * x[r + 1] > l0 || y[r] * y[r] + y[r + 1] * y[r + 1] > l1) { continue; }
        cr += x[r] * y[r] + x[r + 1] * y[r + 1];
        ci += x[r + 1] * y[r] - x[r] * y[r + 1];
        k += d->wp;
      }
    }
    if (k > 0) {
      const double most = 0.98 * sqrt(d->n0[0] * d->n0[1]), g = hypot(cr, ci) / k, e = (g > most ? most / g : 1.0) / k;
      d->n01[0] = e * cr;
      d->n01[1] = e * ci;
    }
  }
  return TRUE;
}

/* How many times the slot's noise a segment has, 1 unless it is a pulse's. */
static double pulse(const SkimNcdxfDet *d, double t0, double t1) {
  const double a = ((t0 + d->lead_s) * d->fs - 0.5 * d->len) / d->hop, b = ((t1 + d->lead_s) * d->fs - 0.5 * d->len) / d->hop;
  const guint q0 = (guint)CLAMP(lrint(a), 0, (long)d->npc - 1), q1 = (guint)CLAMP(lrint(b), (long)q0, (long)d->npc - 1);
  double g = 0;
  for (guint q = q0; q <= q1; q++) { g += d->gp[q] / (q1 - q0 + 1); }
  return g > PULSE_X ? g : 1;
}

typedef struct { double score, pm; Cx w[2]; } Fit;   /* w: what each antenna is multiplied by (conjugated); the noise is then 1 */

/* The antennas' weight for the best marks over the noise both have. */
static void weigh(const SkimNcdxfDet *d, const Tmpl *p, Cx x[2][MAX_SEG], const double *g, Cx w[2]) {
  if (d->ants == 1) {
    w[0][0] = 1 / sqrt(d->n0[0]);
    w[0][1] = w[1][0] = w[1][1] = 0;
    return;
  }
  double sa = 0, sb = 0, cr = 0, ci = 0;         /* Σ x xᴴ over the marks */
  for (guint i = 0; i < p->marks; i++) {
    const double k = 1 / (g[i] * g[i]);
    const double *a = x[0][i], *b = x[1][i];
    sa += k * (a[0] * a[0] + a[1] * a[1]);
    sb += k * (b[0] * b[0] + b[1] * b[1]);
    cr += k * (a[0] * b[0] + a[1] * b[1]);       /* a b* */
    ci += k * (a[1] * b[0] - a[0] * b[1]);
  }
  /* R⁻¹ S's larger eigenvalue and its vector; R = [Na c; c* Nb] */
  const double na = d->n0[0], nb = d->n0[1], r = d->n01[0], q = d->n01[1], det = na * nb - r * r - q * q;
  /* M = R⁻¹ S, R⁻¹ = [Nb −c; −c* Na] / det */
  const double m11r = (nb * sa - (r * cr + q * ci)) / det, m11i = (-(q * cr - r * ci)) / det;
  const double m12r = (nb * cr - r * sb) / det, m12i = (nb * ci - q * sb) / det;
  const double m22r = (na * sb - (r * cr + q * ci)) / det, m22i = ((q * cr - r * ci)) / det;
  (void)m11i;
  (void)m22i;                                    /* their sum is 0: the trace is real */
  const double tr = m11r + m22r, dm = (sa * sb - cr * cr - ci * ci) / det;
  const double l = tr / 2 + sqrt(MAX(0.0, tr * tr / 4 - dm));
  /* (M − l) v = 0: v = [−m12, m11 − l], unless both are nothing */
  double v0r = -m12r, v0i = -m12i, v1r = m11r - l, v1i = m11i;
  if (hypot(v0r, v0i) + hypot(v1r, v1i) < 1e-9 * fabs(l)) { v0r = 1; v0i = v1r = v1i = 0; }
  /* vᴴ R v = 1 */
  const double k = na * (v0r * v0r + v0i * v0i) + nb * (v1r * v1r + v1i * v1i) +
                   2 * (r * (v0r * v1r + v0i * v1i) - q * (v0r * v1i - v0i * v1r));
  const double s = k > 0 ? 1 / sqrt(k) : 0;
  w[0][0] = s * v0r;
  w[0][1] = s * v0i;
  w[1][0] = s * v1r;
  w[1][1] = s * v1i;
}

static inline double through(const Cx w[2], const double *a, const double *b) {   /* |wᴴ x|² */
  const double re = w[0][0] * a[0] + w[0][1] * a[1] + w[1][0] * b[0] + w[1][1] * b[1];
  const double im = w[0][0] * a[1] - w[0][1] * a[0] + w[1][0] * b[1] - w[1][1] * b[0];
  return re * re + im * im;
}

/* The power over segments [i0, i1), in the noise's density; *q its weight (1/variance). */
static double power(const Tmpl *p, guint i0, guint i1, Cx x[2][MAX_SEG], const double *g, const Cx w[2], double *q) {
  double num = 0, den = 0;
  for (guint i = i0; i < i1; i++) {
    const double T = p->t[i][1] - p->t[i][0], k = 1 / (g[i] * g[i]);
    num += k * (through(w, x[0][i], x[1][i]) - g[i] * T);
    den += k * T * T;
  }
  *q = den;
  return num / den;
}

/* Beacon b at the frequency whose sums are in d->sum, t s after the slot's start. */
static void fit(const SkimNcdxfDet *d, const Tmpl *p, const double *g, double t, Fit *o) {
  Cx x[2][MAX_SEG];
  memset(x[1], 0, sizeof x[1]);
  for (guint a = 0; a < d->ants; a++) {
    for (guint i = 0; i < p->n; i++) { seg(d, d->sum[a], t + p->t[i][0], t + p->t[i][1], x[a][i]); }
  }
  weigh(d, p, x, g, o->w);
  double qm, qs;
  const double pm = power(p, 0, p->marks, x, g, (const Cx *)o->w, &qm);
  const double ps = power(p, p->marks, p->n, x, g, (const Cx *)o->w, &qs);
  /* a carrier a whole hertz away is nothing over a second and still something
   * over a dot: the call and the dash must both be there */
  double q;
  const double pc = power(p, 0, p->marks - 1, x, g, (const Cx *)o->w, &q), pd = power(p, p->marks - 1, p->marks, x, g, (const Cx *)o->w, &q);
  o->pm = pm;
  o->score = pm <= 0 || ps > CARRIER * pm || MIN(pc, pd) < PART * MAX(pc, pd) ? 0 : (pm - MAX(ps, 0)) / sqrt(1 / qm + 1 / qs);
}

static void pulses(const SkimNcdxfDet *d, const Tmpl *p, double t, double *g) {
  for (guint i = 0; i < p->n; i++) { g[i] = pulse(d, t + p->t[i][0], t + p->t[i][1]); }
}

static void tune(SkimNcdxfDet *d, const SkimNcdxfSlot *s, double f) {
  for (guint a = 0; a < d->ants; a++) { sums(d, s->iq[a], f, d->sum[a]); }
}

/* How the power goes with a call's keying, dot by dot over the first `cells` of
 * them: a correlation, 1 = exactly. The score above is mostly the long dashes',
 * and those of calls of one length lie at one place; the call itself is told here. */
static double keying(const SkimNcdxfDet *d, const Tmpl *p, guint cells, double t, const Cx w[2]) {
  double sp = 0, spp = 0, sk = 0, skp = 0;
  cells = MIN(cells, 128u);
  for (guint j = 0; j < cells; j++) {
    Cx x[2] = { { 0 } };
    const double a = t + j * SKIM_NCDXF_DOT_S;
    for (guint q = 0; q < d->ants; q++) { seg(d, d->sum[q], a, a + SKIM_NCDXF_DOT_S, x[q]); }
    const double e = through(w, x[0], x[1]), on = (double)(p->on[j / 64] >> (j % 64) & 1);
    sp += e;
    spp += e * e;
    sk += on;
    skp += on * e;
  }
  const double vp = spp - sp * sp / cells, vk = sk - sk * sk / cells;
  return vp > 0 && vk > 0 ? (skp - sk * sp / cells) / sqrt(vp * vk) : 0;
}

/* What the palette shows of a slot: the power at the place found, and each call's likeness. */
static void look(SkimNcdxfDet *d, const Tmpl *p, double t, const Cx w[2]) {
  SkimNcdxfView *v = &d->view;
  v->n = SKIM_NCDXF_TRACE;
  for (guint i = 0; i < v->n; i++) {
    Cx x[2] = { { 0 } };
    const double m = SKIM_NCDXF_TRACE_T0 + 0.5 * i * SKIM_NCDXF_DOT_S;
    for (guint q = 0; q < d->ants; q++) { seg(d, d->sum[q], m - 0.5 * SKIM_NCDXF_DOT_S, m + 0.5 * SKIM_NCDXF_DOT_S, x[q]); }
    const double e = through(w, x[0], x[1]) / SKIM_NCDXF_DOT_S;
    v->db[i] = e > 1e-3 ? (gint8)CLAMP(lrint(10 * log10(e)), -30, 90) : -30;
  }
  for (guint o = 0; o < SKIM_NCDXF_N; o++) { v->key[o] = keying(d, &d->tmpl[o], p->word, t, w); }
}

const SkimNcdxfView *skim_ncdxf_det_view(const SkimNcdxfDet *d) { return &d->view; }

static double db(double p) { return p > 0 ? 10 * log10(p / 2500) : NAN; }   /* p: over the noise in 1 Hz */

gboolean skim_ncdxf_detect(SkimNcdxfDet *d, const SkimNcdxfSlot *s, guint b, const SkimNcdxfWhere *w,
                           SkimNcdxfHit *out) {
  memset(out, 0, sizeof *out);
  out->f = w->f0;
  out->t = w->t0;
  out->snr = out->snr_ant[0] = out->snr_ant[1] = out->noise = NAN;
  for (guint k = 0; k < SKIM_NCDXF_DASHES; k++) { out->dash[k] = NAN; }
  d->bins = MIN(s->n / BIN, d->max_bins);
  d->ants = s->iq[1] ? 2 : 1;
  d->lead_s = s->lead / d->fs;
  memset(&d->view, 0, sizeof d->view);
  if (b >= SKIM_NCDXF_N || d->bins * BIN < s->lead + 9.0 * d->fs || !noise(d, s, w->f0, w->df)) { return FALSE; }
  out->noise = 10 * log10(d->ants == 2 ? MIN(d->n0[0], d->n0[1]) : d->n0[0]);

  /* a wide search in whole hertz and 20 ms, a narrow one in halves and 5 ms; then around the best */
  const gboolean wide = w->df > 15;
  double sf = wide ? 1.0 : 0.5, st = wide ? 0.020 : 0.005;
  const Tmpl *p = &d->tmpl[b];
  const double t0[2] = { w->t0, w->t1 };
  const int nf = (int)ceil(w->df / sf), ndt = (int)ceil(w->dt / st), nt = (2 * ndt + 1) * (w->t1 >= 0 ? 2 : 1);
  double (*g)[MAX_SEG] = g_malloc_n((gsize)nt, sizeof *g), *ts = g_new(double, nt);
  for (int j = 0; j < nt; j++) {
    ts[j] = t0[j / (2 * ndt + 1)] + (j % (2 * ndt + 1) - ndt) * st;
    pulses(d, p, ts[j], g[j]);
  }
  Fit best = { 0 };
  double bf = w->f0, bt = w->t0, bg[MAX_SEG];
  int bj = 0;
  d->view.nf = MIN((guint)(2 * nf + 1), SKIM_NCDXF_LOOK);
  d->view.f0 = w->f0 - nf * sf;
  d->view.df = sf;
  for (guint a = 0; a < d->ants; a++) { d->view.n0[a] = d->n0[a]; }
  for (int i = -nf; i <= nf; i++) {
    const double f = w->f0 + i * sf;
    double top = 0;
    tune(d, s, f);
    for (int j = 0; j < nt; j++) {
      Fit o;
      fit(d, p, g[j], ts[j], &o);
      top = MAX(top, o.score);
      if (o.score > best.score) { best = o; bf = f; bt = ts[j]; bj = j; }
    }
    if ((guint)(i + nf) < d->view.nf) { d->view.score[i + nf] = (float)top; }
  }
  memcpy(bg, g[bj], sizeof bg);
  g_free(g);
  g_free(ts);
  if (!(best.score > 0)) {                       /* nothing anywhere: what is at the place expected */
    tune(d, s, bf);
    fit(d, p, bg, bt, &best);
    look(d, p, bt, (const Cx *)best.w);
    return TRUE;
  }
  for (int pass = 0; pass < (wide ? 2 : 1); pass++) {
    sf /= 2;
    st /= 2;
    const double cf = bf, ct = bt;
    for (int i = -2; i <= 2; i++) {
      tune(d, s, cf + i * sf);
      for (int j = -2; j <= 2; j++) {
        Fit o;
        fit(d, p, bg, ct + j * st, &o);
        if (o.score > best.score) { best = o; bf = cf + i * sf; bt = ct + j * st; }
      }
    }
  }
  out->score = best.score;
  out->f = bf;
  out->t = bt;
  out->snr = db(best.pm);
  /* which call is it? */
  tune(d, s, bf);
  look(d, p, bt, (const Cx *)best.w);
  for (guint o = 0; o < SKIM_NCDXF_N; o++) {
    const double r = d->view.key[o];
    if (o == b) { out->match = r; } else { out->rival = MAX(out->rival, r); }
  }
  /* each antenna alone */
  for (guint a = 0; a < d->ants; a++) {
    double num = 0, den = 0;
    for (guint i = 0; i < p->marks; i++) {
      Cx x;
      const double T = p->t[i][1] - p->t[i][0], k = 1 / (bg[i] * bg[i]);
      seg(d, d->sum[a], bt + p->t[i][0], bt + p->t[i][1], x);
      num += k * ((x[0] * x[0] + x[1] * x[1]) / d->n0[a] - bg[i] * T);
      den += k * T * T;
    }
    out->snr_ant[a] = db(num / den);
  }
  /* the four dashes, until one is not heard */
  gboolean on = TRUE;
  for (guint k = 0; k < SKIM_NCDXF_DASHES; k++) {
    Cx x[2] = { { 0 } };
    const double T = p->dash[k][1] - p->dash[k][0];
    for (guint a = 0; a < d->ants; a++) { seg(d, d->sum[a], bt + p->dash[k][0], bt + p->dash[k][1], x[a]); }
    const double e = through((const Cx *)best.w, x[0], x[1]), gk = pulse(d, bt + p->dash[k][0], bt + p->dash[k][1]);
    if (e > SKIM_NCDXF_DASH_ON * gk * T) { out->dash[k] = db((e - gk * T) / (T * T)); } else { on = FALSE; }
    out->dashes += on;
  }
  return TRUE;
}
