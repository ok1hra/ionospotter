/* ohf_deep.c — see ohf_deep.h. A port of open-hf-2800's
 * native/crates/ohf-phy/src/deep_snr.rs (v0.7.1-beta.2) and the scan loop of
 * native/crates/ohf-modemd/src/ohfd.rs, function for function, in double
 * precision as upstream (its f32 spectrogram in float). FFTs by FFTW
 * (forward, unnormalised: rustfft's). Where upstream picks the k-th smallest
 * value (select_nth_unstable) a quickselect does: the same value. Its stable
 * sorts are sorts by (key, index).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#include "ohf_deep.h"
#include "ohf_fftw.h"

#include <ctype.h>
#include <dlfcn.h>
#include <fftw3.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ohf_core.h"   /* ohf_crc24q */

#define TAU (2.0 * M_PI)

typedef struct { double re, im; } cx;
static inline cx cx_mk(double r, double i) { cx z = { r, i }; return z; }
static inline cx cmul(cx a, cx b) { return cx_mk(a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re); }
static inline cx cmulr(cx a, double s) { return cx_mk(a.re * s, a.im * s); }
static inline cx cadd(cx a, cx b) { return cx_mk(a.re + b.re, a.im + b.im); }
static inline cx csub(cx a, cx b) { return cx_mk(a.re - b.re, a.im - b.im); }
static inline cx cconj(cx a) { return cx_mk(a.re, -a.im); }
static inline double cnorm2(cx a) { return a.re * a.re + a.im * a.im; }
static inline double cabs_(cx a) { return hypot(a.re, a.im); }
static inline cx cexpi(double ph) { return cx_mk(cos(ph), sin(ph)); }
static inline cx cdivr(cx a, double d) { return cx_mk(a.re / d, a.im / d); }

typedef double v4d __attribute__((vector_size(32)));   /* four lanes, each its own IEEE operations */
static void *xmalloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) abort(); return p; }
static void *xcalloc(size_t n, size_t s) { void *p = calloc(n ? n : 1, s ? s : 1); if (!p) abort(); return p; }
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }

/* ── tables ────────────────────────────────────────────────────────────── */

static const char CALL_ALPHABET[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";
#define CALL_BASE 38u
#define CALL_CHARS_BASE 8
#define GRID_NO_FIX 0x1FFFFFFu
#define GRID_MAX_VALID (18u * 18u * 10u * 10u * 24u * 24u)
#define PWR_NA_IDX 31
static const int8_t POWER_TABLE[28] = { -30, -27, -23, -20, -17, -13, -10, -7, -3, 0, 3, 7, 10, 13,
                                        17, 20, 23, 27, 30, 33, 37, 40, 43, 47, 50, 53, 57, 60 };
static const char TEXT6[65] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/-+.?!:#@*=_()[]<>,;^$%&'\"~";
static const uint8_t GRAY8_ENC[8] = { 0, 1, 3, 2, 6, 7, 5, 4 };
static const uint8_t GRAY8_DEC[8] = { 0, 1, 3, 2, 7, 6, 4, 5 };
static const uint8_t COSTAS[3][7] = { { 0, 1, 5, 3, 6, 2, 4 }, { 0, 1, 6, 4, 3, 5, 2 }, { 1, 3, 2, 5, 6, 0, 4 } };
static const int SYNC_POS[4] = { 0, 55, 110, 165 };

static const uint8_t H_BASE[36][5][2] = {
  { { 7, 3 }, { 18, 3 }, { 33, 7 }, { 45, 3 }, { 46, 3 } }, { { 9, 1 }, { 12, 7 }, { 17, 6 }, { 35, 3 }, { 49, 0 } },
  { { 5, 5 }, { 7, 5 }, { 19, 3 }, { 28, 2 }, { 42, 4 } },  { { 14, 1 }, { 18, 6 }, { 19, 4 }, { 20, 1 }, { 21, 4 } },
  { { 6, 5 }, { 8, 1 }, { 37, 0 }, { 45, 4 }, { 48, 4 } },  { { 3, 5 }, { 11, 1 }, { 26, 0 }, { 30, 4 }, { 37, 6 } },
  { { 3, 5 }, { 14, 4 }, { 23, 7 }, { 24, 3 }, { 41, 1 } }, { { 8, 6 }, { 11, 4 }, { 17, 2 }, { 21, 2 }, { 29, 6 } },
  { { 4, 0 }, { 9, 1 }, { 10, 6 }, { 41, 2 }, { 52, 4 } },  { { 13, 7 }, { 20, 5 }, { 48, 3 }, { 50, 7 }, { 53, 6 } },
  { { 2, 6 }, { 6, 2 }, { 19, 5 }, { 43, 3 }, { 47, 5 } },  { { 5, 4 }, { 11, 0 }, { 12, 1 }, { 32, 6 }, { 40, 5 } },
  { { 1, 4 }, { 2, 1 }, { 11, 2 }, { 39, 0 }, { 51, 5 } },  { { 17, 1 }, { 22, 6 }, { 42, 6 }, { 44, 4 }, { 50, 6 } },
  { { 7, 3 }, { 8, 5 }, { 35, 5 }, { 39, 3 }, { 43, 3 } },  { { 14, 6 }, { 15, 6 }, { 28, 6 }, { 45, 1 }, { 51, 5 } },
  { { 20, 6 }, { 25, 7 }, { 26, 7 }, { 29, 4 }, { 40, 1 } }, { { 15, 1 }, { 16, 2 }, { 17, 7 }, { 18, 0 }, { 41, 7 } },
  { { 12, 0 }, { 13, 4 }, { 23, 0 }, { 36, 2 }, { 47, 5 } }, { { 14, 2 }, { 27, 6 }, { 42, 0 }, { 43, 2 }, { 46, 2 } },
  { { 1, 3 }, { 5, 5 }, { 8, 7 }, { 25, 0 }, { 33, 7 } },   { { 5, 2 }, { 10, 4 }, { 13, 4 }, { 30, 6 }, { 39, 3 } },
  { { 0, 4 }, { 31, 6 }, { 33, 3 }, { 35, 2 }, { 36, 3 } }, { { 3, 1 }, { 4, 4 }, { 12, 3 }, { 25, 2 }, { 48, 0 } },
  { { 1, 4 }, { 6, 5 }, { 16, 6 }, { 22, 6 }, { 34, 1 } },  { { 0, 1 }, { 13, 0 }, { 21, 2 }, { 32, 4 }, { 34, 4 } },
  { { 0, 6 }, { 9, 4 }, { 26, 4 }, { 44, 4 }, { 51, 4 } },  { { 2, 2 }, { 9, 2 }, { 16, 3 }, { 38, 1 }, { 50, 0 } },
  { { 22, 1 }, { 37, 2 }, { 47, 5 }, { 52, 4 }, { 53, 5 } }, { { 4, 1 }, { 24, 7 }, { 31, 4 }, { 32, 5 }, { 53, 7 } },
  { { 4, 0 }, { 6, 7 }, { 27, 4 }, { 30, 1 }, { 38, 0 } },  { { 2, 1 }, { 7, 6 }, { 24, 0 }, { 34, 3 }, { 40, 3 } },
  { { 0, 0 }, { 15, 4 }, { 38, 2 }, { 49, 1 }, { 52, 1 } }, { { 10, 1 }, { 15, 6 }, { 23, 6 }, { 27, 1 }, { 31, 0 } },
  { { 3, 0 }, { 10, 2 }, { 16, 7 }, { 28, 1 }, { 49, 5 } }, { { 1, 4 }, { 29, 4 }, { 36, 1 }, { 44, 5 }, { 46, 6 } },
};

static const uint8_t G_CIRC[18][36] = {
  { 0xBC, 0x69, 0x6E, 0x56, 0xF5, 0x81, 0x46, 0x76, 0x34, 0x81, 0xA6, 0x65, 0x11, 0x63, 0x3B, 0xEC, 0xBE, 0x4D, 0x50, 0x94, 0x3A, 0x88, 0x76, 0x79, 0x1D, 0xBD, 0x72, 0x90, 0xE2, 0x06, 0xD9, 0x6A, 0x74, 0x44, 0x5E, 0xE4 },
  { 0xF8, 0xCD, 0x23, 0x4A, 0xD3, 0x14, 0x3D, 0x68, 0x0A, 0x73, 0x39, 0xA4, 0x60, 0xE3, 0xEC, 0xD8, 0x7E, 0x72, 0xFE, 0x30, 0xF7, 0x03, 0xD9, 0xF1, 0xA8, 0xCA, 0x52, 0xA2, 0xD7, 0x7F, 0xA1, 0x93, 0xEF, 0x58, 0x7C, 0x7A },
  { 0x5B, 0x3C, 0xC9, 0x68, 0x1B, 0x02, 0x8D, 0x62, 0x9D, 0x9C, 0x73, 0x86, 0x42, 0xB9, 0x79, 0xC4, 0x63, 0xE6, 0x7A, 0xE6, 0x4D, 0x12, 0xF2, 0xB6, 0xC2, 0x89, 0x05, 0xE7, 0xF0, 0x5F, 0x89, 0x37, 0x98, 0x98, 0xAD, 0xE4 },
  { 0x15, 0xFA, 0x4D, 0x07, 0x28, 0xCE, 0x64, 0xBD, 0x33, 0x65, 0xF9, 0x70, 0x6F, 0x79, 0xC4, 0x7B, 0x05, 0x73, 0x09, 0x57, 0x88, 0x7B, 0x89, 0x2A, 0x03, 0xB6, 0xE8, 0x82, 0x20, 0x57, 0xF7, 0x9B, 0x11, 0xDB, 0x8A, 0x7A },
  { 0x63, 0xF1, 0xD6, 0xA6, 0xD5, 0x55, 0xE4, 0xD2, 0x6C, 0x82, 0xC2, 0x6A, 0x31, 0x50, 0x13, 0xA5, 0xBA, 0x85, 0xE5, 0xFD, 0xCA, 0x89, 0x26, 0xC6, 0x48, 0x9F, 0x20, 0x9C, 0xA5, 0x16, 0x43, 0x2C, 0x95, 0x4C, 0xB9, 0x28 },
  { 0xAF, 0x5A, 0xEF, 0x19, 0x96, 0xA0, 0xDD, 0x86, 0xE6, 0x95, 0x1C, 0x91, 0x29, 0x03, 0x94, 0x2D, 0xD2, 0x38, 0x29, 0xD1, 0x0B, 0x09, 0x69, 0x5F, 0x2B, 0xE9, 0xAE, 0x07, 0x7A, 0x20, 0x1A, 0xC1, 0x16, 0x48, 0xD7, 0x98 },
  { 0x1F, 0xE7, 0x58, 0x90, 0x62, 0xBA, 0x24, 0x62, 0x6C, 0xE1, 0x9C, 0x09, 0xBE, 0x6D, 0x60, 0xC4, 0x44, 0x39, 0x33, 0x1E, 0x23, 0xF5, 0xC0, 0x3E, 0xD4, 0x11, 0xC3, 0x69, 0x3A, 0xB3, 0x89, 0xC9, 0x46, 0xAF, 0x8F, 0x91 },
  { 0x24, 0x8C, 0x2B, 0x79, 0x10, 0x7E, 0xF5, 0x5D, 0xD8, 0x35, 0x1A, 0x97, 0x45, 0xF5, 0x5C, 0xBA, 0x02, 0x34, 0x0F, 0x32, 0xD9, 0x2A, 0xB8, 0x48, 0xC1, 0x7A, 0x89, 0x56, 0x59, 0x12, 0x75, 0xA1, 0xB3, 0x51, 0x12, 0x5C },
  { 0x84, 0x84, 0xC2, 0xCE, 0x21, 0xA1, 0x58, 0x92, 0xC2, 0xDB, 0x57, 0x6C, 0x13, 0xDF, 0x97, 0xA5, 0x24, 0xAE, 0x0C, 0xCF, 0x9B, 0x98, 0x2F, 0x09, 0x97, 0x20, 0x06, 0xA6, 0x78, 0x8C, 0x4A, 0x75, 0x37, 0xC4, 0x42, 0x46 },
  { 0x85, 0xD8, 0x05, 0x6E, 0x9D, 0xDD, 0x1F, 0x37, 0x28, 0x56, 0xB6, 0xE6, 0xDC, 0xDB, 0x28, 0x6E, 0xB3, 0x4D, 0x16, 0x97, 0xDC, 0xE6, 0x50, 0x0B, 0xC1, 0xD3, 0x9F, 0xA5, 0xC6, 0x2C, 0xDC, 0x6B, 0xBB, 0x37, 0xD2, 0x6E },
  { 0x23, 0x75, 0x20, 0xFD, 0x22, 0x00, 0x91, 0x11, 0x23, 0xB3, 0x60, 0xDF, 0xFC, 0x66, 0x3B, 0x22, 0x44, 0xC2, 0x70, 0xB3, 0xC2, 0xE6, 0x76, 0x46, 0xA2, 0xED, 0x14, 0x7F, 0x7E, 0x0E, 0x44, 0x16, 0x85, 0x37, 0x93, 0x93 },
  { 0x41, 0xC7, 0xCA, 0x9B, 0xD5, 0x09, 0x30, 0x6F, 0xCB, 0xCB, 0x70, 0x99, 0xB7, 0xD5, 0x5C, 0xDE, 0xBA, 0xE0, 0x00, 0xC6, 0xD3, 0xBD, 0xBC, 0x82, 0xFF, 0x3E, 0x36, 0xD1, 0x7D, 0x48, 0xBD, 0x07, 0xA7, 0xFD, 0xA0, 0x9D },
  { 0x97, 0x2F, 0xAD, 0xC4, 0x69, 0x32, 0xE8, 0xF6, 0x69, 0x05, 0x2C, 0x4C, 0x6A, 0x86, 0x1C, 0xED, 0x2D, 0x50, 0xF1, 0x3F, 0x84, 0x53, 0x30, 0x2F, 0x9C, 0x12, 0xF3, 0x2C, 0x65, 0xAB, 0xDF, 0xC2, 0x09, 0x9A, 0xCB, 0x3F },
  { 0xA1, 0x5B, 0x29, 0xF8, 0x96, 0x80, 0xD8, 0x85, 0xC7, 0xD1, 0x3B, 0x8F, 0x56, 0x83, 0xE4, 0x0B, 0xD2, 0x76, 0x2C, 0x8A, 0xB1, 0xB3, 0xC9, 0x43, 0x63, 0x6A, 0x5A, 0xBE, 0xAF, 0xC1, 0x16, 0xB3, 0x63, 0x9D, 0xD0, 0x91 },
  { 0x58, 0xF9, 0x70, 0x86, 0xBB, 0xBF, 0xD6, 0xF7, 0x74, 0x5F, 0x96, 0x68, 0xAB, 0x51, 0xD6, 0xEF, 0x77, 0x2D, 0xF3, 0x3B, 0xA2, 0x5D, 0xAD, 0xB0, 0x59, 0xE9, 0x9E, 0x6C, 0xCA, 0x83, 0xDF, 0x69, 0x45, 0xEA, 0x2C, 0x49 },
  { 0x2B, 0x80, 0x5E, 0xE7, 0x85, 0x40, 0x11, 0x13, 0xB9, 0xCF, 0x91, 0x7E, 0x7C, 0xAF, 0x49, 0x26, 0xB0, 0x23, 0xCA, 0xF9, 0x04, 0xE3, 0x92, 0x54, 0x24, 0x6F, 0xA6, 0xD3, 0x9A, 0x5B, 0x4C, 0x19, 0x08, 0x1F, 0x15, 0xB6 },
  { 0xA1, 0xA6, 0x0C, 0xA1, 0xD7, 0xEA, 0x7F, 0x5F, 0x0E, 0xC1, 0xF7, 0x1A, 0x25, 0x39, 0x82, 0xBE, 0xEA, 0xAF, 0xA0, 0x71, 0x56, 0x29, 0x05, 0x47, 0xAE, 0x97, 0x47, 0x6A, 0x20, 0x43, 0x7D, 0x7D, 0xA8, 0x49, 0xD1, 0xF8 },
  { 0x69, 0xB8, 0xD5, 0xA7, 0x9E, 0x9A, 0x3D, 0x55, 0x20, 0x4D, 0xEA, 0x72, 0xE4, 0x3C, 0x3A, 0xAA, 0xD3, 0xD1, 0xA3, 0xB9, 0x1D, 0x27, 0x74, 0x52, 0xE6, 0x60, 0x19, 0xCE, 0x0D, 0xA0, 0x55, 0xAE, 0x3A, 0x39, 0x94, 0x34 },
};

/* ── tiers ─────────────────────────────────────────────────────────────── */

const char *ohfd_tier_name(OhfdTier t) { return t == OHFD_T30 ? "OHFD30" : t == OHFD_T60 ? "OHFD60" : "OHFD120"; }
int ohfd_tier_sps(OhfdTier t) { return t == OHFD_T30 ? 128 : t == OHFD_T60 ? 256 : 512; }
static double tier_sym_sec(OhfdTier t) { return (double)ohfd_tier_sps(t) / OHFD_FS_HZ; }
double ohfd_tier_df(OhfdTier t) { return 1.0 / tier_sym_sec(t); }
double ohfd_tier_frame_sec(OhfdTier t) { return (double)OHFD_SYMBOLS * tier_sym_sec(t); }
int ohfd_tier_frame_samples(OhfdTier t) { return OHFD_SYMBOLS * ohfd_tier_sps(t); }

const char *ohfd_stage_name(OhfdStage s) {
  static const char *const n[] = { "bp", "osd0", "osd1", "osd2", "osd3" };
  return s <= OHFD_STAGE_OSD3 ? n[s] : "?";
}

/* ── k-th smallest (select_nth_unstable's value) ──────────────────────── */

#define NTH_BODY(T)                                                         \
  size_t lo = 0, hi = n - 1;                                                \
  while (lo < hi) {                                                         \
    size_t mid = lo + (hi - lo) / 2;                                        \
    if (a[mid] < a[lo]) { T t = a[mid]; a[mid] = a[lo]; a[lo] = t; }        \
    if (a[hi] < a[lo]) { T t = a[hi]; a[hi] = a[lo]; a[lo] = t; }           \
    if (a[hi] < a[mid]) { T t = a[hi]; a[hi] = a[mid]; a[mid] = t; }        \
    T piv = a[mid];                                                         \
    size_t i = lo, j = hi;                                                  \
    while (i <= j) {                                                        \
      while (a[i] < piv) i++;                                               \
      while (piv < a[j]) j--;                                               \
      if (i <= j) { T t = a[i]; a[i] = a[j]; a[j] = t; i++; if (j == 0) break; j--; } \
    }                                                                       \
    if (k <= j) hi = j; else if (k >= i) lo = i; else break;                \
  }                                                                         \
  return a[k];
static float nth_f(float *a, size_t n, size_t k) { NTH_BODY(float) }
static double nth_d(double *a, size_t n, size_t k) { NTH_BODY(double) }

/* ── FFT (FFTW, in place, cached plans) ───────────────────────────────── */

typedef struct Plan { struct Plan *next; int n; fftw_plan p; } Plan;
static Plan *plans;
/* the planner under src/ohf's one lock (ohf_fftw.h): the bursts' receiver plans on another thread.
 * A plan once made is never freed and the list only grows at its head, so a
 * lookup reads it without the lock (a scan asks ~10^6 times a window). */
static fftw_plan plan_for(int n) {
  for (Plan *q = __atomic_load_n(&plans, __ATOMIC_ACQUIRE); q; q = q->next) if (q->n == n) return q->p;
  ohf_fftw_lock();
  for (Plan *q = plans; q; q = q->next) if (q->n == n) { ohf_fftw_unlock(); return q->p; }
  fftw_complex *b = fftw_alloc_complex((size_t)n);
  Plan *q = xcalloc(1, sizeof *q);
  q->n = n;
  q->p = fftw_plan_dft_1d(n, b, b, FFTW_FORWARD, FFTW_ESTIMATE);
  fftw_free(b);
  q->next = plans;
  __atomic_store_n(&plans, q, __ATOMIC_RELEASE);
  ohf_fftw_unlock();
  return q->p;
}
/* buf: fftw_malloc'd (alignment), n complex */
static void fft(cx *buf, int n) { fftw_execute_dft(plan_for(n), (fftw_complex *)buf, (fftw_complex *)buf); }
static cx *cx_alloc(size_t n) { cx *p = (cx *)fftw_alloc_complex(n ? n : 1); if (!p) abort(); memset(p, 0, sizeof(cx) * (n ? n : 1)); return p; }

/* ── the frame ─────────────────────────────────────────────────────────── */

static int call_idx(char ch) {
  const char *p = ch ? strchr(CALL_ALPHABET, ch) : NULL;
  return p ? (int)(p - CALL_ALPHABET) : -1;
}

/* upper-cased and trimmed copy */
static void clean_up(const char *s, char *out, size_t n) {
  while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
  size_t k = 0;
  for (; *s && k + 1 < n; s++) out[k++] = (char)toupper((unsigned char)*s);
  out[k] = 0;
  while (k && (out[k - 1] == ' ' || out[k - 1] == '\t' || out[k - 1] == '\n' || out[k - 1] == '\r')) out[--k] = 0;
}

static bool pack_base38(const char *s, int width, uint64_t *out) {
  char c[32];
  clean_up(s, c, sizeof c);
  if ((int)strlen(c) > width) return false;
  size_t len = strlen(c);
  uint64_t v = 0;
  for (int i = 0; i < width; i++) {
    char ch = (size_t)i < len ? c[i] : ' ';
    if ((size_t)i < len && ch == ' ') return false;
    int idx = call_idx(ch);
    if (idx < 0) return false;
    v = v * CALL_BASE + (uint64_t)idx;
  }
  *out = v;
  return true;
}

static bool unpack_base38(uint64_t v, int width, bool need, char *out, size_t n) {
  uint64_t max = 1;
  for (int i = 0; i < width; i++) max *= CALL_BASE;
  if (v >= max) return false;
  char ch[16];
  for (int i = width - 1; i >= 0; i--) { ch[i] = CALL_ALPHABET[v % CALL_BASE]; v /= CALL_BASE; }
  bool seen_space = false;
  int len = 0;
  for (int i = 0; i < width; i++) {
    if (ch[i] == ' ') seen_space = true;
    else { if (seen_space) return false; len++; }
  }
  if (need && !len) return false;
  if ((size_t)len >= n) return false;
  memcpy(out, ch, (size_t)len);
  out[len] = 0;
  return true;
}

static bool pack_text6(const char *s, int max_chars, uint64_t *out) {
  char up[32];
  size_t k = 0;
  for (; s[k] && k + 1 < sizeof up; k++) up[k] = (char)toupper((unsigned char)s[k]);
  up[k] = 0;
  while (k && (up[k - 1] == ' ' || up[k - 1] == '\t' || up[k - 1] == '\n' || up[k - 1] == '\r')) up[--k] = 0;
  if ((int)k > max_chars) return false;
  uint64_t v = 0;
  for (int i = 0; i < max_chars; i++) {
    char ch = (size_t)i < k ? up[i] : ' ';
    const char *p = ch ? strchr(TEXT6, ch) : NULL;
    if (!p) return false;
    v = (v << 6) | (uint64_t)(p - TEXT6);
  }
  *out = v;
  return true;
}

static void unpack_text6(uint64_t v, int max_chars, char *out) {
  for (int i = max_chars - 1; i >= 0; i--) { out[i] = TEXT6[v & 0x3F]; v >>= 6; }
  int n = max_chars;
  while (n && out[n - 1] == ' ') n--;
  out[n] = 0;
}

static bool pack_grid(const char *grid, uint32_t *code) {
  char g[16];
  clean_up(grid, g, sizeof g);
  size_t len = strlen(g);
  if (!len) { *code = GRID_NO_FIX; return true; }
  char g6[7];
  if (len == 4) { memcpy(g6, g, 4); g6[4] = 'M'; g6[5] = 'M'; }
  else if (len >= 6) memcpy(g6, g, 6);
  else return false;
  g6[6] = 0;
  if (g6[0] < 'A' || g6[0] > 'R' || g6[1] < 'A' || g6[1] > 'R' || !isdigit((unsigned char)g6[2]) ||
      !isdigit((unsigned char)g6[3]) || g6[4] < 'A' || g6[4] > 'X' || g6[5] < 'A' || g6[5] > 'X') {
    return false;
  }
  uint32_t f1 = (uint32_t)(g6[0] - 'A'), f2 = (uint32_t)(g6[1] - 'A'), s1 = (uint32_t)(g6[2] - '0'),
           s2 = (uint32_t)(g6[3] - '0'), u1 = (uint32_t)(g6[4] - 'A'), u2 = (uint32_t)(g6[5] - 'A');
  *code = ((((f1 * 18 + f2) * 10 + s1) * 10 + s2) * 24 + u1) * 24 + u2;
  return true;
}

static void unpack_grid(uint32_t v, char out[7]) {
  uint8_t u2 = (uint8_t)(v % 24); v /= 24;
  uint8_t u1 = (uint8_t)(v % 24); v /= 24;
  uint8_t s2 = (uint8_t)(v % 10); v /= 10;
  uint8_t s1 = (uint8_t)(v % 10); v /= 10;
  uint8_t f2 = (uint8_t)(v % 18);
  uint8_t f1 = (uint8_t)(v / 18);
  out[0] = (char)('A' + f1); out[1] = (char)('A' + f2); out[2] = (char)('0' + s1); out[3] = (char)('0' + s2);
  out[4] = (char)('a' + u1); out[5] = (char)('a' + u2); out[6] = 0;
}

static uint8_t pack_power(bool has, int8_t dbm) {
  if (!has) return PWR_NA_IDX;
  int best = 0, err = 1 << 30;
  for (int i = 0; i < 28; i++) {
    int e = abs((int)POWER_TABLE[i] - (int)dbm);
    if (e < err) { err = e; best = i; }
  }
  return (uint8_t)best;
}

/* The 15-bit channel of a self-spot (schema 5) and of a sitrep's net (7.1):
 * upstream's 21 segments, 32 322 channels, 0x7FFF = none; the rest reserved. */
#define FREQ_NA    0x7FFFu
#define FREQ_COUNT 32322u
static const struct { const char *band; uint32_t hz, step; uint16_t n; } FREQ_SEG[21] = {
  { "160m", 1800000, 100, 2001 },     { "80m", 3500000, 100, 5001 },     { "60m", 5250000, 100, 1601 },
  { "40m", 7000000, 100, 3001 },      { "30m", 10100000, 100, 501 },     { "20m", 14000000, 100, 3501 },
  { "17m", 18068000, 100, 1001 },     { "15m", 21000000, 100, 4501 },    { "12m", 24890000, 100, 1001 },
  { "10m", 28000000, 100, 2001 },     { "10m", 28300000, 100, 2001 },    { "10m", 29500000, 5000, 41 },
  { "6m", 50000000, 100, 1501 },      { "6m", 50250000, 100, 1001 },     { "6m", 52500000, 5000, 21 },
  { "2m", 144000000, 100, 3501 },     { "2m", 145200000, 12500, 33 },    { "2m", 146400000, 5000, 41 },
  { "2m", 147420000, 5000, 34 },      { "70cm", 433400000, 12500, 17 },  { "70cm", 446000000, 5000, 21 },
};
static bool freq_of(unsigned idx, const char **band, uint32_t *hz) {
  if (idx >= FREQ_COUNT) return false;
  for (int i = 0; i < 21; i++) {
    if (idx < FREQ_SEG[i].n) { *band = FREQ_SEG[i].band; *hz = FREQ_SEG[i].hz + idx * FREQ_SEG[i].step; return true; }
    idx -= FREQ_SEG[i].n;
  }
  return false;
}
static const char *const SPOT_MODE[16] = { "CW", "SSB", "FM", "AM", "OHF500", "OHF2800", "FT8", "FT4", "JS8", "JTTY",
                                           "RTTY", "PSK", "OLIVIA", "RESERVED", "OTHER", "QRT" };
static const char *const CHECKIN[16] = { "NONE", "OK", "CAMPED", "MOVING", "DELAYED", "LOW_BATT", "WX_HOLD", "ASSIST",
                                         "SOS", "RESERVED", "RESERVED", "RESERVED", "RESERVED", "RESERVED",
                                         "RESERVED", "RESERVED" };
static const char *const PAGE_REASON[8] = { "QSO_REQ", "MAIL_WAITING", "OHF500_NOW", "SKED_NOW", "SPOT_OK",
                                            "SPOT_REJECTED", "CHECKIN_OK", "EMCOMM_ACK" };
static const char *const NET_MODE[8] = { "FM", "SSB", "CW", "OHF500", "OHF2800", "JS8", "WINLINK", "OTHER" };

/* a self-spot's 19-bit activity (OhfdActivityRef::display_ref): a park, a
 * summit's index, CQ, a rendezvous; "" = none */
static void activity_ref(unsigned v, char *out, size_t n) {
  static const char *const TOP12[12] = { "CA", "GB", "DE", "AU", "JP", "FR", "IT", "ES", "PL", "NL", "SE", "NZ" };
  if (v < 0x10000) snprintf(out, n, "US-%04u", v);
  else if (v < 0x40000) snprintf(out, n, "%s-%04u", TOP12[(v - 0x10000) >> 14], v & 0x3FFF);
  else if (v < 0x50000) snprintf(out, n, "POTA-%04u", v & 0xFFFF);
  else if (v < 0x7C000) snprintf(out, n, "SOTA#%u", v - 0x50000);
  else if (v < 0x7F000) snprintf(out, n, "WWFF-%04u", v - 0x7C000);
  else if (v == 0x7F000) snprintf(out, n, "CQ");
  else if (v <= 0x7F004) snprintf(out, n, "OHF500-S%u", v - 0x7F000);
  else if (v == 0x7F005) snprintf(out, n, "OHF2800");
  else if (v == 0x7F006) snprintf(out, n, "SEE_TEXT");
  else if (v == 0x7FFFF) snprintf(out, n, "%s", "");
  else snprintf(out, n, "RSVD-0x%05X", v);
}

/* schema 1's altitude: 20 m steps to 15 980 m, 120 m above 16 000 m; < 0 = none */
static int balloon_alt(unsigned raw) {
  return raw == 1023 ? -1 : raw < 800 ? (int)raw * 20 : 16000 + ((int)raw - 800) * 120;
}

void ohfd_full_call(const OhfdFrame *f, char *out, size_t n) {
  if (f->ssid) snprintf(out, n, "%s%s-%u", f->call, f->suffix, f->ssid);
  else snprintf(out, n, "%s%s", f->call, f->suffix);
}

bool ohfd_payload_beacon(OhfdFrame *f, uint8_t caps, const char *tag) {
  uint64_t t;
  if (!pack_text6(tag ? tag : "", 5, &t)) return false;
  f->schema = 0;
  f->p38 = ((uint64_t)caps << 30) | t;
  f->suffix[0] = 0;
  return true;
}

bool ohfd_payload_text(OhfdFrame *f, uint8_t category, const char *text) {
  uint64_t t;
  if (!pack_text6(text ? text : "", 6, &t)) return false;
  f->schema = 4;
  f->p38 = ((uint64_t)(category & 3) << 36) | t;
  f->suffix[0] = 0;
  return true;
}

bool ohfd_pack(const OhfdFrame *f, uint8_t out[OHFD_INFO_BYTES]) {
  if (f->ssid > 15 || f->schema > 7) return false;
  char call[32];
  clean_up(f->call, call, sizeof call);
  size_t cl = strlen(call);
  if (cl < 2 || cl > CALL_CHARS_BASE) return false;
  uint64_t call42;
  if (!pack_base38(call, CALL_CHARS_BASE, &call42)) return false;
  uint32_t grid25;
  if (!pack_grid(f->grid, &grid25)) return false;
  uint64_t p38 = f->p38 & ((1ull << 38) - 1);
  if (f->schema == 7 && (p38 >> 35) == 2) {      /* an extended call: the suffix rides in the payload */
    uint64_t suf;
    if (!pack_base38(f->suffix, 3, &suf)) return false;
    p38 = (p38 & ~(0xFFFFull << 19)) | (suf << 19);
  }
  const uint64_t fields[7] = { call42, f->ssid, grid25, pack_power(f->has_power, f->power_dbm), f->seq & 7u,
                               f->schema, p38 };
  const int bits[7] = { 42, 4, 25, 5, 3, 3, 38 };
  memset(out, 0, OHFD_INFO_BYTES);
  int pos = 0;
  for (int k = 0; k < 7; k++) {
    for (int i = bits[k] - 1; i >= 0; i--) {
      if ((fields[k] >> i) & 1) out[pos / 8] |= (uint8_t)(1u << (7 - pos % 8));
      pos++;
    }
  }
  return true;
}

static uint64_t read_bits(const uint8_t *raw, int *pos, int n) {
  uint64_t v = 0;
  for (int i = 0; i < n; i++, (*pos)++) v = (v << 1) | ((raw[*pos / 8] >> (7 - *pos % 8)) & 1u);
  return v;
}

bool ohfd_unpack(const uint8_t raw[OHFD_INFO_BYTES], OhfdFrame *f) {
  memset(f, 0, sizeof *f);
  int pos = 0;
  uint64_t call42 = read_bits(raw, &pos, 42);
  uint8_t ssid = (uint8_t)read_bits(raw, &pos, 4);
  uint32_t grid25 = (uint32_t)read_bits(raw, &pos, 25);
  uint8_t pwr5 = (uint8_t)read_bits(raw, &pos, 5);
  uint8_t seq = (uint8_t)read_bits(raw, &pos, 3);
  uint8_t schema = (uint8_t)read_bits(raw, &pos, 3);
  uint64_t p38 = read_bits(raw, &pos, 38);
  if (!unpack_base38(call42, CALL_CHARS_BASE, true, f->call, sizeof f->call)) return false;
  if (strlen(f->call) < 2) return false;
  if (grid25 == GRID_NO_FIX) f->grid[0] = 0;
  else if (grid25 < GRID_MAX_VALID) unpack_grid(grid25, f->grid);
  else return false;
  if (pwr5 == PWR_NA_IDX) f->has_power = false;
  else if (pwr5 < 28) { f->has_power = true; f->power_dbm = POWER_TABLE[pwr5]; }
  else return false;
  switch (schema) {                                 /* the canonical checks of unpack_ohfd_frame */
  case 1: { const unsigned g8 = (p38 >> 26) & 0x7F; if (g8 != 127 && g8 > 99) return false; break; }
  case 2: { const unsigned h = (p38 >> 10) & 0x3F; if (h != 63 && h > 50) return false; break; }
  case 5: { const unsigned fi = (p38 >> 23) & 0x7FFF; if (fi != FREQ_NA && fi >= FREQ_COUNT) return false; break; }
  case 6: { const unsigned c = (p38 >> 19) & 0x1F; if (c == 30 || (p38 & 0x0F) > 8) return false; break; }
  case 7:
    switch ((unsigned)(p38 >> 35)) {
    case 0: { char t[8]; if (!unpack_base38((p38 >> 3) & 0xFFFFFFFF, 6, true, t, sizeof t)) return false; break; }
    case 1: { const unsigned fi = (p38 >> 3) & 0x7FFF; if (fi != FREQ_NA && fi >= FREQ_COUNT) return false; break; }
    case 2: if (!unpack_base38((p38 >> 19) & 0xFFFF, 3, false, f->suffix, sizeof f->suffix)) return false; break;
    default: break;
    }
    break;
  default: break;
  }
  f->ssid = ssid;
  f->seq = seq;
  f->schema = schema;
  f->p38 = p38;
  return true;
}

const char *ohfd_schema_name(uint8_t s) {
  static const char *const n[8] = { "beacon", "balloon", "weather", "aprs_telemetry", "short_text",
                                    "self_spot", "precision_pos", "control" };
  return s < 8 ? n[s] : "?";
}

/* JSON string of the 6-bit alphabet / a call (only '"' needs escaping) */
static void jstr(char *o, size_t n, size_t *k, const char *s) {
  if (*k < n) o[(*k)++] = '"';
  for (; *s; s++) {
    if (*s == '"' || *s == '\\') { if (*k < n) o[(*k)++] = '\\'; }
    if (*k < n) o[(*k)++] = *s;
  }
  if (*k < n) o[(*k)++] = '"';
}
#define JF(...) do { int w_ = snprintf(out + k, k < n ? n - k : 0, __VA_ARGS__); if (w_ > 0) k += (size_t)w_; } while (0)
#define JNUM_OR_NULL(cond, fmt, v) do { if (cond) JF(fmt, v); else JF("null"); } while (0)

/* "…idx":" is written: the index, its Hz and band (null: none) */
static void json_freq(char *out, size_t n, size_t *kp, unsigned idx, const char *hz_key, const char *band_key) {
  size_t k = *kp;
  const char *band;
  uint32_t hz;
  if (freq_of(idx, &band, &hz)) JF("%u,\"%s\":%u,\"%s\":\"%s\"", idx, hz_key, hz, band_key, band);
  else JF("null,\"%s\":null,\"%s\":null", hz_key, band_key);
  *kp = k;
}

void ohfd_payload_json(const OhfdFrame *f, char *out, size_t n) {
  size_t k = 0;
  const uint64_t p = f->p38;
  char t[16];
  switch (f->schema) {
  case 0:
    unpack_text6(p & ((1ull << 30) - 1), 5, t);
    JF("{\"kind\":\"beacon\",\"caps\":%u,\"tag\":", (unsigned)((p >> 30) & 0xFF));
    jstr(out, n, &k, t);
    JF("}");
    break;
  case 1: {
    const unsigned gt = (p >> 33) & 0x1F, g8 = (p >> 26) & 0x7F, tmp = (p >> 10) & 0x3F, v = (p >> 4) & 0x3F, sp = p & 0x0F;
    const int alt = balloon_alt((p >> 16) & 0x3FF);
    JF("{\"kind\":\"balloon\",\"gps_even_sec\":");
    JNUM_OR_NULL(gt < 30, "%u", gt * 2);
    JF(",\"gps_live\":%s,\"gps_stale\":%s,\"grid8_suffix\":", gt < 30 ? "true" : "false", gt == 30 ? "true" : "false");
    JNUM_OR_NULL(g8 != 127, "%u", g8);
    JF(",\"altitude_m\":");
    JNUM_OR_NULL(alt >= 0, "%d", alt);
    JF(",\"temp_c\":");
    JNUM_OR_NULL(tmp != 63, "%d", (int)tmp * 2 - 70);
    JF(",\"voltage_mv\":");
    JNUM_OR_NULL(v != 63, "%u", 1800 + v * 60);
    JF(",\"speed_kt\":");
    JNUM_OR_NULL(sp != 15, "%u", sp * 12);
    JF("}");
    break;
  }
  case 2: {
    const unsigned v = (p >> 31) & 0x7F, tmp = (p >> 23) & 0xFF, pr = (p >> 16) & 0x7F, h = (p >> 10) & 0x3F,
                   w = (p >> 5) & 0x1F;
    JF("{\"kind\":\"weather\",\"voltage_v\":");
    JNUM_OR_NULL(v != 127, "%.1f", v * 2 / 10.0);
    JF(",\"temp_c\":");
    JNUM_OR_NULL(tmp != 255, "%.1f", ((int)tmp * 5 - 450) / 10.0);
    JF(",\"pressure_hpa\":");
    JNUM_OR_NULL(pr != 127, "%u", 930 + pr);
    JF(",\"humidity_pct\":");
    JNUM_OR_NULL(h != 63, "%u", h * 2);
    JF(",\"wind_kt\":");
    JNUM_OR_NULL(w != 31, "%u", w * 2);
    JF(",\"alarm_flags\":%u}", (unsigned)(p & 0x1F));
    break;
  }
  case 3:
    JF("{\"kind\":\"aprs_telemetry\",\"ch\":[%u,%u,%u,%u],\"digital_bits\":%u}", (unsigned)((p >> 30) & 0xFF),
       (unsigned)((p >> 22) & 0xFF), (unsigned)((p >> 14) & 0xFF), (unsigned)((p >> 6) & 0xFF), (unsigned)(p & 0x3F));
    break;
  case 4:
    unpack_text6(p & ((1ull << 36) - 1), 6, t);
    JF("{\"kind\":\"short_text\",\"category\":%u,\"text\":", (unsigned)((p >> 36) & 3));
    jstr(out, n, &k, t);
    JF("}");
    break;
  case 5: {
    const unsigned fi = (p >> 23) & 0x7FFF, md = (p >> 19) & 0x0F, ac = p & 0x7FFFF;
    JF("{\"kind\":\"self_spot\",\"freq_idx\":");
    json_freq(out, n, &k, fi, "freq_hz", "band");
    activity_ref(ac, t, sizeof t);
    JF(",\"mode_id\":%u,\"mode\":\"%s\",\"activity_ref\":%u,\"activity\":\"%s\"}", md, SPOT_MODE[md], ac, t);
    break;
  }
  case 6: {
    const unsigned c = (p >> 19) & 0x1F, sp = (p >> 14) & 0x1F, v = (p >> 9) & 0x1F, tmp = (p >> 4) & 0x1F, st = p & 0x0F;
    JF("{\"kind\":\"precision_pos\",\"lat_sub7\":%u,\"lon_sub7\":%u,\"course_deg\":", (unsigned)((p >> 31) & 0x7F),
       (unsigned)((p >> 24) & 0x7F));
    JNUM_OR_NULL(c < 30, "%u", c * 12);
    JF(",\"speed_kt\":");
    JNUM_OR_NULL(sp != 31, "%u", sp * 2);
    JF(",\"voltage_v\":");
    JNUM_OR_NULL(v != 31, "%.1f", v * 5 / 10.0);
    JF(",\"temp_c\":");
    JNUM_OR_NULL(tmp != 31, "%d", (int)tmp * 4 - 40);
    JF(",\"check_in_status\":%u,\"check_in_status_label\":\"%s\"}", st, CHECKIN[st]);
    break;
  }
  default: {                                        /* 7: control, by its 3-bit sub-type */
    const unsigned sub = (unsigned)(p >> 35) & 7u;
    const uint64_t b = p & ((1ull << 35) - 1);
    switch (sub) {
    case 0:
      if (!unpack_base38((b >> 3) & 0xFFFFFFFF, 6, true, t, sizeof t)) t[0] = 0;
      JF("{\"kind\":\"page_ack\",\"sub_id\":0,\"target_call\":\"%s\",\"reason\":%u,\"reason_label\":\"%s\"}", t,
         (unsigned)(b & 7), PAGE_REASON[b & 7]);
      break;
    case 1: {
      const unsigned v = (b >> 18) & 0x1F;
      JF("{\"kind\":\"emcomm_sitrep\",\"sub_id\":1,\"severity\":%u,\"needs_mask\":%u,\"headcount_bucket\":%u,\"battery_v\":",
         (unsigned)((b >> 31) & 0x0F), (unsigned)((b >> 27) & 0x0F), (unsigned)((b >> 23) & 0x0F));
      JNUM_OR_NULL(v != 31, "%.1f", v * 5 / 10.0);
      JF(",\"net_freq_idx\":");
      json_freq(out, n, &k, (b >> 3) & 0x7FFF, "net_freq_hz", "net_band");
      JF(",\"net_mode\":%u,\"net_mode_label\":\"%s\"}", (unsigned)(b & 7), NET_MODE[b & 7]);
      break;
    }
    case 2:
      JF("{\"kind\":\"extended_call\",\"sub_id\":2,\"call_suffix\":\"%s\",\"caps\":%u,\"aux11\":%u}", f->suffix,
         (unsigned)((b >> 11) & 0xFF), (unsigned)(b & 0x7FF));
      break;
    default:
      JF("{\"kind\":\"%s\",\"sub_id\":%u,\"bits35_hex\":\"0x%09llX\"}", sub == 7 ? "raw" : "control_reserved", sub,
         (unsigned long long)b);
      break;
    }
    break;
  }
  }
  if (n) out[k < n ? k : n - 1] = 0;
}

/* " 14062.0" (kHz), "" = no frequency */
static void khz_of(unsigned idx, char *out, size_t n) {
  const char *band;
  uint32_t hz;
  if (freq_of(idx, &band, &hz)) snprintf(out, n, " %u.%u", hz / 1000, hz % 1000 / 100);
  else snprintf(out, n, "%s", "");
}

void ohfd_payload_brief(const OhfdFrame *f, char *out, size_t n) {
  const uint64_t p = f->p38;
  char t[16];
  switch (f->schema) {
  case 0:
    unpack_text6(p & ((1ull << 30) - 1), 5, t);
    snprintf(out, n, t[0] ? "BEACON %s" : "BEACON", t);
    break;
  case 1: {
    const int alt = balloon_alt((p >> 16) & 0x3FF);
    if (alt >= 0) snprintf(out, n, "BALLOON %d m", alt);
    else snprintf(out, n, "BALLOON");
    break;
  }
  case 2: snprintf(out, n, "WEATHER"); break;
  case 3: snprintf(out, n, "TELEMETRY"); break;
  case 4:
    unpack_text6(p & ((1ull << 36) - 1), 6, t);
    snprintf(out, n, t[0] ? "TEXT %s" : "TEXT", t);
    break;
  case 5: {                                         /* SPOT 14062.0 CW US-3186: the frequency in kHz */
    char fq[16];
    khz_of((p >> 23) & 0x7FFF, fq, sizeof fq);
    activity_ref(p & 0x7FFFF, t, sizeof t);
    snprintf(out, n, "SPOT%s %s%s%s", fq, SPOT_MODE[(p >> 19) & 0x0F], t[0] ? " " : "", t);
    break;
  }
  case 6: snprintf(out, n, (p & 0x0F) ? "POSITION %s" : "POSITION", CHECKIN[p & 0x0F]); break;
  default:
    switch ((unsigned)(p >> 35) & 7u) {
    case 0:
      if (!unpack_base38((p >> 3) & 0xFFFFFFFF, 6, true, t, sizeof t)) t[0] = 0;
      snprintf(out, n, "PAGE %s %s", t, PAGE_REASON[p & 7]);
      break;
    case 1: {
      char fq[16];
      khz_of((p >> 3) & 0x7FFF, fq, sizeof fq);
      snprintf(out, n, "SITREP severity %u, net%s %s", (unsigned)((p >> 31) & 0x0F), fq, NET_MODE[p & 7]);
      break;
    }
    case 2: snprintf(out, n, "BEACON"); break;      /* an extended call: the call says it */
    default: snprintf(out, n, "CONTROL"); break;
    }
    break;
  }
}

static bool frame_eq(const OhfdFrame *a, const OhfdFrame *b) {
  return !strcmp(a->call, b->call) && !strcmp(a->suffix, b->suffix) && a->ssid == b->ssid &&
         !strcmp(a->grid, b->grid) && a->has_power == b->has_power && (!a->has_power || a->power_dbm == b->power_dbm) &&
         a->seq == b->seq && a->schema == b->schema && a->p38 == b->p38;
}

/* ── CRC, LDPC encoder, whitening, interleaver, symbols ───────────────── */

static uint8_t circ8_mul(uint8_t u, uint8_t g) {
  uint8_t acc = 0;
  for (unsigned r = 0; r < 8; r++) {
    if ((u >> (7 - r)) & 1) acc ^= (uint8_t)(r ? (uint8_t)((g >> r) | (g << (8 - r))) : g);
  }
  return acc;
}

static void ldpc_encode(const uint8_t msg[OHFD_MSG_BYTES], uint8_t cw[OHFD_CODE_BYTES]) {
  memcpy(cw, msg, OHFD_MSG_BYTES);
  for (int bj = 0; bj < 36; bj++) {
    uint8_t acc = 0;
    for (int bi = 0; bi < OHFD_MSG_BYTES; bi++) acc ^= circ8_mul(msg[bi], G_CIRC[bi][bj]);
    cw[OHFD_MSG_BYTES + bj] = acc;
  }
}

/* the LFSR mask (x^16+x^14+x^13+x^11+1 from 0xACE1) — filled once */
static uint8_t whiten_mask[OHFD_CODE_BITS];
static pthread_once_t whiten_once = PTHREAD_ONCE_INIT;
static void whiten_init(void) {
  uint16_t lfsr = 0xACE1;
  for (int i = 0; i < OHFD_CODE_BITS; i++) {
    whiten_mask[i] = (uint8_t)(lfsr & 1);
    uint16_t fb = (uint16_t)((lfsr ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1);
    lfsr = (uint16_t)((lfsr >> 1) | (fb << 15));
  }
}
static const uint8_t *whiten_bits(void) { pthread_once(&whiten_once, whiten_init); return whiten_mask; }

static inline int interleave_idx(int i) { return (i * 137 + 19) % OHFD_CODE_BITS; }

bool ohfd_encode_symbols(const OhfdFrame *f, OhfdTier tier, uint8_t syms[OHFD_SYMBOLS]) {
  uint8_t info[OHFD_INFO_BYTES], msg[OHFD_MSG_BYTES], cw[OHFD_CODE_BYTES], inter[OHFD_CODE_BITS];
  if (!ohfd_pack(f, info)) return false;
  memcpy(msg, info, OHFD_INFO_BYTES);
  unsigned crc = ohf_crc24q(info, OHFD_INFO_BYTES);
  msg[15] = (uint8_t)(crc >> 16); msg[16] = (uint8_t)(crc >> 8); msg[17] = (uint8_t)crc;
  ldpc_encode(msg, cw);
  const uint8_t *w = whiten_bits();
  for (int i = 0; i < OHFD_CODE_BITS; i++) inter[interleave_idx(i)] = (uint8_t)(((cw[i / 8] >> (7 - i % 8)) & 1) ^ w[i]);
  uint8_t data[OHFD_DATA_SYMBOLS];
  for (int k = 0; k < OHFD_DATA_SYMBOLS; k++) data[k] = GRAY8_ENC[(inter[3 * k] << 2) | (inter[3 * k + 1] << 1) | inter[3 * k + 2]];
  int o = 0, d = 0;
  for (int b = 0; b < 4; b++) {
    memcpy(syms + o, COSTAS[tier], 7);
    o += 7;
    if (b < 3) { memcpy(syms + o, data + d, 48); d += 48; o += 48; }
  }
  return true;
}

size_t ohfd_modulate(const uint8_t syms[OHFD_SYMBOLS], OhfdTier tier, double fs, double carrier_hz,
                     double drift_hz_per_min, double **re, double **im) {
  const size_t sp = (size_t)llround(tier_sym_sec(tier) * fs), total = OHFD_SYMBOLS * sp;
  const double df = ohfd_tier_df(tier), drift_s = drift_hz_per_min / 60.0, inv_fs = 1.0 / fs;
  size_t ramp = (size_t)llround(10.0 * 1e-3 * fs);
  if (ramp > total / 4) ramp = total / 4;
  double *r = xmalloc(sizeof(double) * total), *q = im ? xmalloc(sizeof(double) * total) : NULL;
  double phase = 0;
  for (size_t n = 0; n < total; n++) {
    const double f = carrier_hz + (double)syms[n / sp] * df + drift_s * ((double)n * inv_fs);
    double amp = 1.0;
    if (ramp) {
      if (n < ramp) amp = 0.5 * (1.0 - cos(M_PI * (double)n / (double)ramp));
      else if (n >= total - ramp) amp = 0.5 * (1.0 - cos(M_PI * (double)(total - 1 - n) / (double)ramp));
    }
    r[n] = amp * cos(phase);
    if (q) q[n] = amp * sin(phase);
    phase = fmod(phase + TAU * f * inv_fs, TAU);
    if (phase < 0) phase += TAU;
  }
  *re = r;
  if (im) *im = q;
  return total;
}

/* ── the decimator: USB audio → 800 Hz complex baseband ────────────────── */

static double *bh_lpf(int half, double fc) {
  const int len = 2 * half + 1;
  double *h = xmalloc(sizeof(double) * (size_t)len), sum = 0;
  for (int i = 0; i < len; i++) {
    const double m = (double)i - (double)half;
    const double sinc = m == 0.0 ? 2.0 * fc : sin(TAU * fc * m) / (M_PI * m);
    const double u = TAU * (double)i / (double)(len - 1);
    const double win = 0.35875 - 0.48829 * cos(u) + 0.14128 * cos(2.0 * u) - 0.01168 * cos(3.0 * u);
    h[i] = sinc * win;
    sum += h[i];
  }
  for (int i = 0; i < len; i++) h[i] /= sum;
  return h;
}

typedef struct {
  int half, len, decim, phase;
  double *taps;
  cx *buf;
  size_t n, cap;
} Stage;

struct OhfdDecim {
  double fs, center;
  cx osc, step;
  unsigned renorm;
  Stage s1, s2;
  double *ore, *oim;
  size_t ocap;
};

static void stage_init(Stage *s, int half, double fc_norm, int decim) {
  s->half = half;
  s->len = 2 * half + 1;
  s->decim = decim;
  s->phase = 0;
  s->taps = bh_lpf(half, fc_norm);
  s->cap = (size_t)s->len + 4096;
  s->buf = xcalloc(s->cap, sizeof(cx));
  s->n = (size_t)half;                            /* upstream's half of zeros up front */
}

/* x (n) in, its outputs appended to out (*no) */
static void stage_run(Stage *s, const cx *x, size_t n, cx *out, size_t *no) {
  if (s->n + n > s->cap) {
    s->cap = s->n + n + 4096;
    s->buf = realloc(s->buf, sizeof(cx) * s->cap);
    if (!s->buf) abort();
  }
  memcpy(s->buf + s->n, x, sizeof(cx) * n);
  s->n += n;
  size_t p = 0;
  while (p + (size_t)s->len <= s->n) {
    if (s->phase == 0) {
      cx acc = cx_mk(0, 0);
      const cx *b = s->buf + p;
      for (int j = 0; j < s->len; j++) acc = cadd(acc, cmulr(b[j], s->taps[j]));
      out[(*no)++] = acc;
    }
    if (++s->phase >= s->decim) s->phase = 0;
    p++;
  }
  memmove(s->buf, s->buf + p, sizeof(cx) * (s->n - p));
  s->n -= p;
}

OhfdDecim *ohfd_decim_new(double fs_in, double center_hz) {
  const long total = lround(fs_in / OHFD_FS_HZ);
  if (total < 2 || fabs(total * OHFD_FS_HZ - fs_in) > 1e-6) return NULL;
  OhfdDecim *d = xcalloc(1, sizeof *d);
  d->fs = fs_in;
  d->center = center_hz;
  long d2 = total % 4 == 0 ? 4 : total % 3 == 0 ? 3 : total % 2 == 0 ? 2 : 1;
  long d1 = total / d2;
  if (d1 < 2) { d1 = total; d2 = 1; }
  const double fs_mid = fs_in / (double)d1;
  /* stage 1: 420 Hz, 2.5 ms of taps (upstream's 121 at 48 kHz), more where the
   * mid rate is low enough that its alias would reach ±150 Hz */
  int half1 = (int)lround(60.0 * fs_in / 48000.0);
  const int need1 = (int)ceil(2.0 * fs_in / (fs_mid - 570.0));
  if (need1 > half1) half1 = need1;
  stage_init(&d->s1, half1, 420.0 / fs_in, (int)d1);
  /* stage 2: 116 Hz, 0.16 s of taps (upstream's 513 at 3200 Hz) */
  stage_init(&d->s2, (int)lround(256.0 * fs_mid / 3200.0), 116.0 / fs_mid, (int)d2);
  const double w = -TAU * center_hz / fs_in;
  d->osc = cx_mk(1, 0);
  d->step = cexpi(w);
  return d;
}

void ohfd_decim_free(OhfdDecim *d) {
  if (!d) return;
  free(d->s1.taps); free(d->s1.buf); free(d->s2.taps); free(d->s2.buf);
  free(d->ore); free(d->oim);
  free(d);
}

size_t ohfd_decim_push(OhfdDecim *d, const double *x, size_t n, const double **re, const double **im) {
  cx *mixed = xmalloc(sizeof(cx) * (n ? n : 1)), *mid = xmalloc(sizeof(cx) * (n / (size_t)d->s1.decim + 2));
  for (size_t i = 0; i < n; i++) {
    mixed[i] = cmulr(d->osc, 2.0 * x[i]);
    d->osc = cmul(d->osc, d->step);
    if (++d->renorm >= 16384) {
      d->renorm = 0;
      const double a = cabs_(d->osc);
      if (a > 0.0 && isfinite(a)) d->osc = cdivr(d->osc, a);
      else d->osc = cx_mk(1, 0);
    }
  }
  size_t nm = 0, no = 0;
  stage_run(&d->s1, mixed, n, mid, &nm);
  cx *out = xmalloc(sizeof(cx) * (nm / (size_t)d->s2.decim + 2));
  stage_run(&d->s2, mid, nm, out, &no);
  if (no > d->ocap) {
    d->ocap = no + 1024;
    d->ore = realloc(d->ore, sizeof(double) * d->ocap);
    d->oim = realloc(d->oim, sizeof(double) * d->ocap);
    if (!d->ore || !d->oim) abort();
  }
  for (size_t i = 0; i < no; i++) { d->ore[i] = out[i].re; d->oim[i] = out[i].im; }
  free(mixed); free(mid); free(out);
  *re = d->ore;
  *im = d->oim;
  return no;
}

/* ── QRM / QRN preprocessing ──────────────────────────────────────────── */

static double excess_kurtosis(const cx *x, size_t n) {
  if (!n) return 0;
  double sp = 0, sp2 = 0;
  for (size_t i = 0; i < n; i++) { const double p = cnorm2(x[i]); sp += p; sp2 += p * p; }
  const double m2 = sp / (double)n;
  if (m2 <= 1e-18) return 0;
  return (sp2 / (double)n) / (m2 * m2) - 2.0;
}

/* robust_rms_estimate: the median magnitude / 0.8326 (m: scratch, n; what is not finite left out) */
static double robust_rms(const cx *x, size_t n, double *m) {
  size_t k = 0;
  for (size_t i = 0; i < n; i++) { const double a = cabs_(x[i]); if (isfinite(a)) m[k++] = a; }
  if (!k) return 1e-12;
  /* the median, as of the sorted array: the k/2-th by selection, which leaves
   * every element before it no larger (the lower middle: their largest) */
  const double hi = nth_d(m, k, k / 2);
  double lo = hi;
  if (k % 2 == 0) { lo = m[0]; for (size_t i = 1; i < k / 2; i++) if (m[i] > lo) lo = m[i]; }
  const double rms = (k % 2 ? hi : 0.5 * (lo + hi)) / 0.8325546111576977;
  return rms > 1e-12 ? rms : 1e-12;
}

/* blank_ohfd_qrn_local: impulses zeroed against the level of their own 2 s
 * (a threshold over the whole 130 s zeroed a strong frame itself: 27 s of a
 * steady envelope in a quiet ring is an outlier too). A block whose kurtosis
 * says no impulse is left alone, and so is a run over 300 ms — a signal's
 * start, not a crash — or one that only ends at a block's edge with the
 * signal going on behind it. */
#define QRN_WIN  1600                                 /* 2 s at 800 Hz */
#define QRN_MIN  128                                  /* a shorter last block: no kurtosis of it */
#define QRN_RUN  240                                  /* 300 ms */
#define QRN_CONT 160                                  /* 200 ms behind a block's edge */
static bool qrn_goes_on(const cx *x, size_t n, double th) {
  if (n < 32) return false;
  size_t above = 0;
  for (size_t i = 0; i < n; i++) above += cabs_(x[i]) > th;
  return above * 2 >= n;
}
static void blank_qrn_local(cx *x, size_t n, double sigma, double gate) {
  if (!n) return;
  uint8_t *flag = NULL;
  double *th = NULL, *m = NULL;
  const size_t nb = (n + QRN_WIN - 1) / QRN_WIN;
  for (size_t b = 0; b < nb; b++) {
    cx *c = x + b * QRN_WIN;
    const size_t cn = b + 1 < nb ? QRN_WIN : n - b * QRN_WIN;
    const double kurt = excess_kurtosis(c, cn);
    const bool bad = !isfinite(kurt);                 /* a sample is not finite */
    if (cn >= QRN_MIN && (bad || kurt >= gate)) {
      if (!flag) {                                    /* most scans have no such block */
        flag = xmalloc(n);
        memset(flag, 0, n);
        th = xmalloc(sizeof(double) * nb);
        for (size_t k = 0; k < nb; k++) th[k] = INFINITY;
        m = xmalloc(sizeof(double) * QRN_WIN);
      }
      th[b] = sigma * robust_rms(c, cn, m);
      for (size_t i = 0; i < cn; i++) { const double a = cabs_(c[i]); flag[b * QRN_WIN + i] = isfinite(a) && a > th[b]; }
    }
    if (bad) for (size_t i = 0; i < cn; i++) if (!isfinite(c[i].re) || !isfinite(c[i].im)) c[i] = cx_mk(0, 0);
  }
  if (!flag) return;
  for (size_t i = 0; i < n;) {
    if (!flag[i]) { i++; continue; }
    const size_t s0 = i;
    while (i < n && flag[i]) i++;
    if (i - s0 > QRN_RUN) continue;
    if (s0 && s0 % QRN_WIN == 0 && qrn_goes_on(x + s0 - QRN_CONT, QRN_CONT, th[s0 / QRN_WIN])) continue;
    if (i < n && i % QRN_WIN == 0 &&
        qrn_goes_on(x + i, n - i < QRN_CONT ? n - i : QRN_CONT, th[(i - 1) / QRN_WIN])) continue;
    memset(x + s0, 0, sizeof(cx) * (i - s0));
  }
  free(flag); free(th); free(m);
}

/* A strong wide signal longer than the blanker above touches — an OHF burst on
 * the same dial, another data burst, a voice's splatter: 100-ms blocks over 10 dB
 * above the ring's median whose spectrum is flat over the band's ±100 Hz are
 * zeroed, 300 ms of them or more. A frame, however strong, is a tone at a time in
 * a block: its median bin stays far under the mean. Not upstream's: its v0.7.1
 * leaves such a burst in, and a weak frame elsewhere in the 130 s is lost with it
 * (its blanker before that zeroed the burst, and a strong frame too). Costs a
 * sum a sample while nothing is that strong. */
#define WIDE_BLK  80                                  /* 100 ms at 800 Hz: bins of 10 Hz */
#define WIDE_BINS 21                                  /* −100 … +100 Hz */
#define WIDE_RUN  3
static bool block_wide(const cx *x, const cx tw[WIDE_BLK]) {
  double p[WIDE_BINS], sum = 0;
  for (int k = 0; k < WIDE_BINS; k++) {
    const int st = (k + WIDE_BLK - WIDE_BINS / 2) % WIDE_BLK;
    double re = 0, im = 0;
    for (int i = 0, at = 0; i < WIDE_BLK; i++) {
      re += x[i].re * tw[at].re - x[i].im * tw[at].im;
      im += x[i].re * tw[at].im + x[i].im * tw[at].re;
      if ((at += st) >= WIDE_BLK) at -= WIDE_BLK;
    }
    p[k] = re * re + im * im;
    sum += p[k];
  }
  return nth_d(p, WIDE_BINS, WIDE_BINS / 2) * WIDE_BINS > 0.2 * sum;
}
static void blank_wide(cx *x, size_t n) {
  const size_t nb = n / WIDE_BLK;
  if (nb < 8) return;
  double *p = xmalloc(sizeof(double) * nb * 2);
  for (size_t b = 0; b < nb; b++) {
    double s = 0;
    for (size_t i = b * WIDE_BLK; i < (b + 1) * WIDE_BLK; i++) s += cnorm2(x[i]);
    p[b] = p[nb + b] = isfinite(s) ? s : 0;
  }
  const double th = 10.0 * nth_d(p + nb, nb, nb / 2);
  cx tw[WIDE_BLK];
  bool have = false;
  for (size_t b = 0; th > 0 && b < nb;) {
    size_t e = b;
    while (e < nb && p[e] > th) e++;
    if (e - b < WIDE_RUN) { b = e + 1; continue; }
    if (!have) {
      for (int i = 0; i < WIDE_BLK; i++) tw[i] = cx_mk(cos(2 * M_PI * i / WIDE_BLK), -sin(2 * M_PI * i / WIDE_BLK));
      have = true;
    }
    for (size_t k = b; k < e;) {
      const size_t s0 = k;
      while (k < e && block_wide(x + k * WIDE_BLK, tw)) k++;
      if (k - s0 >= WIDE_RUN) memset(x + s0 * WIDE_BLK, 0, sizeof(cx) * (k - s0) * WIDE_BLK);
      k++;
    }
    b = e + 1;
  }
  free(p);
}

/* Chirp correlations, several at once: chain c is Σ w[i]·osc_c(i), osc_c
 * stepped by step_c, step_c by dstep_c — the very operations of one loop
 * alone, in its order (the same numbers, bit for bit), four chains a group so
 * none waits for its own last multiply. fixed: every dstep is e^{i·0} = 1, so
 * step stays (it is multiplied by exactly 1 in the loop alone). */
typedef struct { double ore, oim, sre, sim, dre, dim, are, aim; } Chain;
/* The hot kernels come twice: for AVX2 (four doubles a register, several
 * chains side by side) and plain for the CPUs without it (a Celeron's, an
 * Atom's: there four-wide vectors are register pairs and spill) — each value
 * the same operations in the same order in both, so they give the same
 * numbers. Chosen once (simd_init); SKIM_OHFD_GENERIC=1 = the plain ones
 * and libm everywhere (the gate's second run). */
typedef double v2d __attribute__((vector_size(16)));
#if defined(__x86_64__) && defined(__GNUC__) && !defined(__clang__)
#define OHFD_X86 1
#define OHFD_CLONES __attribute__((target_clones("avx2", "default")))
#define OHFD_AVX2 __attribute__((target("avx2")))
#else
#define OHFD_X86 0
#define OHFD_CLONES
#endif
static bool use_avx2;
/* BP's check nodes: 1440 exp and 1440 log an iteration, most of its time —
 * glibc's vector math (libmvec: _ZGVdN4v_exp / _log, four at once on AVX2,
 * ≤ 4 ulp from libm's) where the CPU and the C library have it, else libm
 * one by one */
static v4d (*mv_exp)(v4d), (*mv_log)(v4d);
static pthread_once_t simd_once = PTHREAD_ONCE_INIT;
static void simd_init(void) {
#if OHFD_X86
  const char *gen = getenv("SKIM_OHFD_GENERIC");
  if (gen && *gen && strcmp(gen, "0")) return;
  __builtin_cpu_init();
  if (!__builtin_cpu_supports("avx2")) return;
  use_avx2 = true;
  void *h = dlopen("libmvec.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!h) return;
  void *t = dlsym(h, "_ZGVdN4v_exp"), *a = dlsym(h, "_ZGVdN4v_log");
  if (!t || !a) return;
  memcpy(&mv_exp, &t, sizeof t);
  memcpy(&mv_log, &a, sizeof a);
#endif
}
static inline void simd_ready(void) { pthread_once(&simd_once, simd_init); }

/* chains in groups of W lanes, G_FIX (fixed) or G_DR groups through one pass
 * over w: a chain's oscillator waits for its last value (a complex product's
 * latency), so independent groups side by side fill the time — every chain
 * the same operations in the same order as one alone */
#define CH_LOOP(G, DRIFT)                                                                        \
  for (size_t i = 0; i < m; i++) {                                                               \
    VT xr, xi;                                                                                   \
    for (int l = 0; l < W; l++) { xr[l] = w[i].re; xi[l] = w[i].im; }                            \
    for (int q = 0; q < (G); q++) {                                                              \
      are[q] = are[q] + (xr * ore[q] - xi * oim[q]);                                             \
      aim[q] = aim[q] + (xr * oim[q] + xi * ore[q]);                                             \
      const VT nr = ore[q] * sre[q] - oim[q] * sim[q], ni = ore[q] * sim[q] + oim[q] * sre[q];   \
      ore[q] = nr; oim[q] = ni;                                                                  \
      if (DRIFT) {                                                                               \
        const VT tr = sre[q] * dre[q] - sim[q] * dim[q], ti = sre[q] * dim[q] + sim[q] * dre[q]; \
        sre[q] = tr; sim[q] = ti;                                                                \
      }                                                                                          \
    }                                                                                            \
  }
#define CHAINS_BODY(G_FIX, G_DR)                                                                 \
  const int per = (fixed ? (G_FIX) : (G_DR)) * W;                                                \
  for (int g = 0; g < nc; g += per) {                                                            \
    const int k = nc - g < per ? nc - g : per, ng = (k + W - 1) / W;                             \
    VT ore[G_FIX], oim[G_FIX], sre[G_FIX], sim[G_FIX], dre[G_FIX], dim[G_FIX], are[G_FIX], aim[G_FIX]; \
    for (int q = 0; q < (G_FIX); q++) {                                                          \
      for (int l = 0; l < W; l++) ore[q][l] = oim[q][l] = sre[q][l] = sim[q][l] = dre[q][l] = dim[q][l] = are[q][l] = aim[q][l] = 0; \
    }                                                                                            \
    for (int j = 0; j < k; j++) {                                                                \
      const Chain *c = &ch[g + j];                                                               \
      const int q = j / W, l = j % W;                                                            \
      ore[q][l] = c->ore; oim[q][l] = c->oim; sre[q][l] = c->sre; sim[q][l] = c->sim;           \
      dre[q][l] = c->dre; dim[q][l] = c->dim; are[q][l] = c->are; aim[q][l] = c->aim;           \
    }                                                                                            \
    if (fixed && ng > (G_DR)) { CH_LOOP(G_FIX, 0) }                                              \
    else if (fixed) { CH_LOOP(G_DR, 0) }                                                         \
    else { CH_LOOP(G_DR, 1) }                                                                    \
    for (int j = 0; j < k; j++) {                                                                \
      Chain *c = &ch[g + j];                                                                     \
      const int q = j / W, l = j % W;                                                            \
      c->ore = ore[q][l]; c->oim = oim[q][l]; c->sre = sre[q][l]; c->sim = sim[q][l];           \
      c->are = are[q][l]; c->aim = aim[q][l];                                                    \
    }                                                                                            \
  }

#if OHFD_X86
OHFD_AVX2 static void chains_run_avx2(const cx *w, size_t m, Chain *ch, int nc, bool fixed) {
  typedef v4d VT;
  enum { W = 4 };
  CHAINS_BODY(3, 2)
}
#endif
static void chains_run_c(const cx *w, size_t m, Chain *ch, int nc, bool fixed) {
  typedef v2d VT;
  enum { W = 2 };
  CHAINS_BODY(3, 2)
}
static void chains_run(const cx *w, size_t m, Chain *ch, int nc, bool fixed) {
  simd_ready();
#if OHFD_X86
  if (use_avx2) { chains_run_avx2(w, m, ch, nc, fixed); return; }
#endif
  chains_run_c(w, m, ch, nc, fixed);
}

/* <x · e^{-i(2π f0 t + π drift t²)}> over the whole buffer, for nf f0 at one drift */
static void chirp_corr_n(const cx *w, size_t n, const double *f0, int nf, double drift, cx *out) {
  const double inv_fs = 1.0 / OHFD_FS_HZ, k_quad = -0.5 * TAU * drift * inv_fs * inv_fs;
  const cx dstep = cexpi(2.0 * k_quad);
  Chain ch[16];
  for (int c = 0; c < nf; c++) {
    const cx step = cexpi(-TAU * f0[c] * inv_fs);
    ch[c] = (Chain){ 1, 0, step.re, step.im, dstep.re, dstep.im, 0, 0 };
  }
  chains_run(w, n, ch, nf, drift == 0.0);
  for (int c = 0; c < nf; c++) out[c] = cmulr(cx_mk(ch[c].are, ch[c].aim), 1.0 / (double)n);
}
static cx chirp_corr(const cx *w, size_t n, double f0, double drift) {
  cx a;
  chirp_corr_n(w, n, &f0, 1, drift, &a);
  return a;
}

/* the same over a centred window of win_sec, phase centred on the buffer's
 * middle: nc pairs (f_mid, drift) */
static void chirp_corr_win_n(const cx *w, size_t n, const double *f_mid, const double *drift, int nc, double win_sec, double *pow_out) {
  long wn = lround(win_sec * OHFD_FS_HZ);
  if (wn < 800) wn = 800;
  if ((size_t)wn > n) wn = (long)n;
  const size_t s0 = (n - (size_t)wn) / 2;
  const double inv_fs = 1.0 / OHFD_FS_HZ;
  const double n0 = (double)s0 - 0.5 * (double)n;
  Chain ch[128];
  for (int c = 0; c < nc; c++) {
    const double k_lin = -TAU * f_mid[c] * inv_fs, k_quad = -0.5 * TAU * drift[c] * inv_fs * inv_fs;
    const double ph0 = k_lin * n0 + k_quad * n0 * n0, dph0 = k_lin + k_quad * (2.0 * n0 + 1.0), ddph = 2.0 * k_quad;
    const cx osc = cexpi(ph0), step = cexpi(dph0), dstep = cexpi(ddph);
    ch[c] = (Chain){ osc.re, osc.im, step.re, step.im, dstep.re, dstep.im, 0, 0 };
  }
  chains_run(w + s0, (size_t)wn, ch, nc, false);
  for (int c = 0; c < nc; c++) pow_out[c] = cnorm2(cdivr(cx_mk(ch[c].are, ch[c].aim), (double)wn));
}

/* persistent / drifting CW carriers out, in the time domain (12 at most) */
static void excise_cw(cx *work, size_t len) {
  const size_t seg_len = 800, n_fft = 2048;
  if (len < seg_len * 8) return;
  double hann[800];
  for (size_t i = 0; i < seg_len; i++) hann[i] = 0.5 * (1.0 - cos(TAU * (double)i / (double)(seg_len - 1)));
  const size_t max_segs = 48, total_segs = len / seg_len;
  size_t stride = total_segs / max_segs;
  if (stride < 1) stride = 1;
  size_t starts[64], n_segs = 0;
  for (size_t s = 0; s < total_segs && n_segs < max_segs; s += stride) starts[n_segs++] = s * seg_len;
  if (n_segs < 6) return;
  cx *fb = cx_alloc(n_fft);
  float *pows = xmalloc(sizeof(float) * n_segs * n_fft), *col = xmalloc(sizeof(float) * n_segs),
        *pct = xmalloc(sizeof(float) * n_fft), *scr = xmalloc(sizeof(float) * n_fft);
  const double dur = (double)len / OHFD_FS_HZ, bin_hz = OHFD_FS_HZ / (double)n_fft;
  for (int iter = 0; iter < 12; iter++) {
    long peak_sb[64];
    float peak_v[64], meds[64];
    for (size_t si = 0; si < n_segs; si++) {
      const size_t s0 = starts[si];
      for (size_t u = 0; u < seg_len; u++) fb[u] = cmulr(work[s0 + u], hann[u]);
      for (size_t u = seg_len; u < n_fft; u++) fb[u] = cx_mk(0, 0);
      fft(fb, (int)n_fft);
      float *row = pows + si * n_fft;
      size_t pb = 0;
      float pv = 0.0f;
      for (size_t b = 0; b < n_fft; b++) {
        const float p = (float)cnorm2(fb[b]);
        row[b] = p;
        if (p > pv) { pv = p; pb = b; }
      }
      peak_sb[si] = pb <= n_fft / 2 ? (long)pb : (long)pb - (long)n_fft;
      peak_v[si] = pv;
      memcpy(scr, row, sizeof(float) * n_fft);
      float m = nth_f(scr, n_fft, n_fft / 2);
      meds[si] = m > 1e-18f ? m : 1e-18f;
    }
    const size_t p35 = (n_segs * 35) / 100;
    size_t peak_bin = 0;
    float peak_val = 0.0f;
    for (size_t b = 0; b < n_fft; b++) {
      for (size_t si = 0; si < n_segs; si++) col[si] = pows[si * n_fft + b];
      const float v = nth_f(col, n_segs, p35);
      pct[b] = v;
      if (v > peak_val) { peak_val = v; peak_bin = b; }
    }
    memcpy(scr, pct, sizeof(float) * n_fft);
    float nf = nth_f(scr, n_fft, n_fft / 2);
    const float floor_ = nf > 1e-18f ? nf : 1e-18f;

    double best_f0 = 0, best_drift = 0;
    bool detected = false;
    /* a drifting CW line: strong narrow peaks along one line in ≥ 60 % of the segments */
    double pt_t[64], pt_f[64];
    size_t np = 0;
    for (size_t si = 0; si < n_segs; si++) {
      if (peak_v[si] / meds[si] >= 32.0f) {
        pt_t[np] = ((double)starts[si] + 0.5 * (double)seg_len) / OHFD_FS_HZ;
        pt_f[np] = (double)peak_sb[si] * bin_hz;
        np++;
      }
    }
    size_t min_in = (n_segs * 60 + 99) / 100;
    if (min_in < 5) min_in = 5;
    if (np >= min_in) {
      size_t best_in = 0;
      double bl0 = 0, bl1 = 0;
      size_t sp = np / 12;
      if (sp < 1) sp = 1;
      for (size_t a = 0; a < np; a += sp) {
        for (size_t b = a + 1; b < np; b += sp) {
          const double dt = pt_t[b] - pt_t[a];
          if (dt < 3.0) continue;
          const double slope = (pt_f[b] - pt_f[a]) / dt;
          if (fabs(slope) > 0.25) continue;
          const double f0t = pt_f[a] - slope * pt_t[a];
          size_t in = 0;
          for (size_t q = 0; q < np; q++) if (fabs(pt_f[q] - (f0t + slope * pt_t[q])) <= 1.2) in++;
          if (in > best_in) { best_in = in; bl0 = f0t; bl1 = slope; }
        }
      }
      if (best_in >= min_in) {
        double st = 0, sf = 0, stt = 0, stf = 0, cnt = 0;
        for (size_t q = 0; q < np; q++) {
          if (fabs(pt_f[q] - (bl0 + bl1 * pt_t[q])) <= 1.2) {
            st += pt_t[q]; sf += pt_f[q]; stt += pt_t[q] * pt_t[q]; stf += pt_t[q] * pt_f[q]; cnt += 1.0;
          }
        }
        const double den = cnt * stt - st * st;
        double icpt = bl0, slope = bl1;
        if (fabs(den) > 1e-6) { slope = (cnt * stf - st * sf) / den; icpt = (sf - slope * st) / cnt; }
        if (fabs(slope * dur) >= 0.15) { best_f0 = icpt; best_drift = slope; detected = true; }
      }
    }
    /* branch A: a stationary carrier ≥ 10.5 dB over the floor in the 35th percentile */
    if (!detected && peak_val / floor_ >= 11.2f) {
      const long sb = peak_bin <= n_fft / 2 ? (long)peak_bin : (long)peak_bin - (long)n_fft;
      best_f0 = (double)sb * OHFD_FS_HZ / (double)n_fft;
      best_drift = 0;
      detected = true;
    }
    if (!detected) break;
    cx best_amp;
    double best_pow;
    if (fabs(best_drift) > 1e-9) {
      const double t_mid = 0.5 * dur;
      double cur_fm = best_f0 + best_drift * t_mid, cur_dr = best_drift;
      const double d1 = dur > 1.0 ? dur : 1.0;
      const double stages[5][5] = {
        { 4.0 < dur ? 4.0 : dur, 0.10, 0.008, 5, 4 },
        { 12.0 < dur ? 12.0 : dur, 0.03, 0.0025, 4, 3 },
        { 28.0 < dur ? 28.0 : dur, 0.012, 0.0008, 4, 3 },
        { dur, 0.004, 0.25 / d1, 4, 3 },
        { dur, 0.0008, 0.05 / d1, 4, 3 },
      };
      for (int s = 0; s < 5; s++) {
        const double bfm = cur_fm, bdr = cur_dr;
        const int nf_ = (int)stages[s][3], nd_ = (int)stages[s][4];
        double bp = -1.0, fms[128], drs[128], ps[128];
        int nc = 0;
        for (int kf = -nf_; kf <= nf_; kf++) {
          for (int kd = -nd_; kd <= nd_; kd++) {
            fms[nc] = bfm + (double)kf * stages[s][1];
            drs[nc] = bdr + (double)kd * stages[s][2];
            nc++;
          }
        }
        chirp_corr_win_n(work, len, fms, drs, nc, stages[s][0], ps);
        for (int c = 0; c < nc; c++) if (ps[c] > bp) { bp = ps[c]; cur_fm = fms[c]; cur_dr = drs[c]; }
      }
      best_drift = cur_dr;
      best_f0 = cur_fm - cur_dr * t_mid;
      best_amp = chirp_corr(work, len, best_f0, best_drift);
      best_pow = cnorm2(best_amp);
    } else {
      best_amp = chirp_corr(work, len, best_f0, 0.0);
      best_pow = cnorm2(best_amp);
      const double dfs[3] = { 0.08, 0.015, 0.002 };
      for (int s = 0; s < 3; s++) {
        const double base = best_f0;
        double fs_[8];
        cx as_[8];
        int nc = 0;
        for (int k = -4; k <= 4; k++) if (k) fs_[nc++] = base + (double)k * dfs[s];
        chirp_corr_n(work, len, fs_, nc, 0.0, as_);
        for (int c = 0; c < nc; c++) {
          const double p = cnorm2(as_[c]);
          if (p > best_pow) { best_pow = p; best_f0 = fs_[c]; best_amp = as_[c]; }
        }
      }
    }
    if (best_pow <= 1e-18) break;
    const double inv_fs = 1.0 / OHFD_FS_HZ, k_lin = TAU * best_f0 * inv_fs, k_quad = 0.5 * TAU * best_drift * inv_fs * inv_fs;
    cx osc = cx_mk(1, 0), step = cexpi(k_lin);
    const cx dstep = cexpi(2.0 * k_quad);
    for (size_t i = 0; i < len; i++) { work[i] = csub(work[i], cmul(best_amp, osc)); osc = cmul(osc, step); step = cmul(step, dstep); }
  }
  fftw_free(fb);
  free(pows); free(col); free(pct); free(scr);
}

void ohfd_excise_cw_test(double *re, double *im, size_t n) {
  cx *w = xmalloc(sizeof(cx) * (n ? n : 1));
  for (size_t i = 0; i < n; i++) w[i] = cx_mk(re[i], im[i]);
  excise_cw(w, n);
  for (size_t i = 0; i < n; i++) { re[i] = w[i].re; im[i] = w[i].im; }
  free(w);
}

void ohfd_blank_test(double *re, double *im, size_t n, double sigma, double gate) {
  cx *w = xmalloc(sizeof(cx) * (n ? n : 1));
  for (size_t i = 0; i < n; i++) w[i] = cx_mk(re[i], im[i]);
  blank_qrn_local(w, n, sigma, gate);
  for (size_t i = 0; i < n; i++) { re[i] = w[i].re; im[i] = w[i].im; }
  free(w);
}

static void preprocess(cx *w, size_t n) {
  blank_wide(w, n);
  blank_qrn_local(w, n, 3.5, 2.0);
  excise_cw(w, n);
  blank_qrn_local(w, n, 3.2, 2.5);
}

static double robust_noise_var(double *p, size_t n) {
  if (!n) return 1e-18;
  const double med = nth_d(p, n, n / 2) / M_LN2;
  return med > 1e-18 ? med : 1e-18;
}

/* SIC: the decoded frame rebuilt (fractional start, 4-segment LS gain) and
 * subtracted where that lowers the energy */
static void subtract_decoded(cx *w, size_t len, const OhfdFrame *fr, OhfdTier tier, double start, double f0, double drift) {
  uint8_t syms[OHFD_SYMBOLS];
  if (!ohfd_encode_symbols(fr, tier, syms)) return;
  const int n_sym = ohfd_tier_sps(tier);
  const size_t flen = (size_t)OHFD_SYMBOLS * (size_t)n_sym;
  const double sb = floor(start);
  if (sb < 0 || (size_t)sb + flen > len) return;
  const size_t s0 = (size_t)sb;
  const double frac = start - sb, df = ohfd_tier_df(tier), inv_fs = 1.0 / OHFD_FS_HZ;
  cx *ref = xmalloc(sizeof(cx) * flen);
  double phase = 0;
  for (size_t i = 0; i < flen; i++) {
    double t_rel = (double)i - frac;
    if (t_rel < 0) t_rel = 0;
    size_t si = (size_t)floor(t_rel / (double)n_sym);
    if (si > OHFD_SYMBOLS - 1) si = OHFD_SYMBOLS - 1;
    const double f = f0 + (double)syms[si] * df + drift * (t_rel * inv_fs);
    ref[i] = cexpi(phase);
    phase = fmod(phase + TAU * f * inv_fs, TAU);
    if (phase < 0) phase += TAU;
  }
  const size_t ns = 4, seg = flen / ns;
  double centers[4];
  cx gains[4];
  for (size_t g = 0; g < ns; g++) {
    const size_t lo = g * seg, hi = g + 1 == ns ? flen : (g + 1) * seg;
    cx num = cx_mk(0, 0);
    double den = 0;
    for (size_t i = lo; i < hi; i++) { num = cadd(num, cmul(w[s0 + i], cconj(ref[i]))); den += cnorm2(ref[i]); }
    centers[g] = 0.5 * ((double)lo + (double)hi);
    gains[g] = den > 1e-12 ? cdivr(num, den) : cx_mk(0, 0);
  }
  cx num_all = cx_mk(0, 0);
  double den_all = 0;
  for (size_t i = 0; i < flen; i++) { num_all = cadd(num_all, cmul(w[s0 + i], cconj(ref[i]))); den_all += cnorm2(ref[i]); }
  const cx gg = den_all > 1e-12 ? cdivr(num_all, den_all) : cx_mk(0, 0);
  double gn2 = cnorm2(gg);
  if (gn2 < 1e-18) gn2 = 1e-18;
  double maxdev = 0;
  for (size_t g = 0; g < ns; g++) { const double d = cnorm2(csub(gains[g], gg)) / gn2; if (d > maxdev) maxdev = d; }
  const bool use_global = maxdev < 0.08;
#define EVAL_GAIN(idx, out_)                                                                        \
  do {                                                                                             \
    const double x_ = (double)(idx);                                                               \
    if (use_global) { out_ = gg; break; }                                                          \
    if (x_ <= centers[0]) { out_ = gains[0]; break; }                                              \
    out_ = gains[ns - 1];                                                                          \
    for (size_t g_ = 0; g_ + 1 < ns; g_++) {                                                       \
      if (x_ <= centers[g_ + 1]) {                                                                 \
        const double u_ = (x_ - centers[g_]) / (centers[g_ + 1] - centers[g_]);                    \
        out_ = cadd(cmulr(gains[g_], 1.0 - u_), cmulr(gains[g_ + 1], u_));                         \
        break;                                                                                     \
      }                                                                                            \
    }                                                                                              \
  } while (0)
  double eb = 0, ea = 0;
  for (size_t i = 0; i < flen; i++) {
    cx g;
    EVAL_GAIN(i, g);
    const cx o = w[s0 + i], r = csub(o, cmul(g, ref[i]));
    eb += cnorm2(o);
    ea += cnorm2(r);
  }
  if (ea < eb) {
    for (size_t i = 0; i < flen; i++) { cx g; EVAL_GAIN(i, g); w[s0 + i] = csub(w[s0 + i], cmul(g, ref[i])); }
  }
#undef EVAL_GAIN
  free(ref);
}

/* ── LDPC: the graph, BP (sum-product), OSD-0..3 ──────────────────────── */

typedef struct {
  int check_vars[OHFD_PARITY_BITS][5];
} Graph;
static Graph graph;
static pthread_once_t graph_once = PTHREAD_ONCE_INIT;
static void graph_init(void) {
  for (int rb = 0; rb < 36; rb++) {
    for (int z = 0; z < 8; z++) {
      const int c = rb * 8 + z;
      for (int s = 0; s < 5; s++) {
        const int v = H_BASE[rb][s][0] * 8 + (z + H_BASE[rb][s][1]) % 8;
        graph.check_vars[c][s] = v;
      }
    }
  }
}
static const Graph *G(void) { pthread_once(&graph_once, graph_init); return &graph; }

static bool syndrome_ok(const uint8_t *bits) {
  const Graph *g = G();
  for (int c = 0; c < OHFD_PARITY_BITS; c++) {
    const int *v = g->check_vars[c];
    if (bits[v[0]] ^ bits[v[1]] ^ bits[v[2]] ^ bits[v[3]] ^ bits[v[4]]) return false;
  }
  return true;
}

static bool validate_cw(const uint8_t *bits, OhfdFrame *fr) {
  uint8_t msg[OHFD_MSG_BYTES] = { 0 };
  for (int i = 0; i < OHFD_MSG_BITS; i++) if (bits[i] & 1) msg[i / 8] |= (uint8_t)(1u << (7 - i % 8));
  const unsigned rx = ((unsigned)msg[15] << 16) | ((unsigned)msg[16] << 8) | msg[17];
  if (rx != ohf_crc24q(msg, OHFD_INFO_BYTES)) return false;
  return ohfd_unpack(msg, fr);
}

static inline double clampd(double x, double lo, double hi) { return x < lo ? lo : x > hi ? hi : x; }

/* the check nodes. Upstream: 2 atanh(prod tanh(x/2)) over the check's other
 * four edges. tanh(x/2) = (e^x - 1)/(e^x + 1), so with N and D the products of
 * the tops and of the bottoms it is log((D + N)/(D - N)): an exp and a log an
 * edge for a tanh and an atanh, the same value to rounding — BP is the
 * scanner's largest cost, and most of it was those two */
#define BP_EDGES (OHFD_PARITY_BITS * 5)
#define BP_PMAX  0.999999999
static inline __attribute__((always_inline)) void bp_ratios(const double *e, double *q) {
  for (int c = 0; c < OHFD_PARITY_BITS; c++, e += 5, q += 5) {
    const double n0 = e[0] - 1.0, n1 = e[1] - 1.0, n2 = e[2] - 1.0, n3 = e[3] - 1.0, n4 = e[4] - 1.0;
    const double d0 = e[0] + 1.0, d1 = e[1] + 1.0, d2 = e[2] + 1.0, d3 = e[3] + 1.0, d4 = e[4] + 1.0;
    const double n01 = n0 * n1, n34 = n3 * n4, d01 = d0 * d1, d34 = d3 * d4, n234 = n2 * n34, d234 = d2 * d34, n012 = n01 * n2, d012 = d01 * d2;
    const double nn[5] = { n1 * n234, n0 * n234, n01 * n34, n012 * n4, n012 * n3 };
    const double dd[5] = { d1 * d234, d0 * d234, d01 * d34, d012 * d4, d012 * d3 };
    for (int s = 0; s < 5; s++) {
      const double lim = BP_PMAX * dd[s], n = nn[s] < -lim ? -lim : nn[s] > lim ? lim : nn[s];
      q[s] = (dd[s] + n) / (dd[s] - n);
    }
  }
}
#if OHFD_X86
OHFD_AVX2 static void bp_checks_mvec(const double *v2c, double *c2v) {
  double t[BP_EDGES] __attribute__((aligned(32)));
  v4d v;
  for (int k = 0; k < BP_EDGES; k += 4) { memcpy(&v, v2c + k, sizeof v); v = mv_exp(v); memcpy(t + k, &v, sizeof v); }
  bp_ratios(t, t);
  for (int k = 0; k < BP_EDGES; k += 4) { memcpy(&v, t + k, sizeof v); v = mv_log(v); memcpy(c2v + k, &v, sizeof v); }
}
#endif
static void bp_checks(const double *v2c, double *c2v) {
#if OHFD_X86
  if (use_avx2 && mv_exp) { bp_checks_mvec(v2c, c2v); return; }
#endif
  double t[BP_EDGES];
  for (int k = 0; k < BP_EDGES; k++) t[k] = exp(v2c[k]);
  bp_ratios(t, t);
  for (int k = 0; k < BP_EDGES; k++) c2v[k] = log(t[k]);
}

/* returns true with *fr on a valid frame; post: the posterior LLRs */
static bool decode_bp(const double *ch, int max_iter, OhfdFrame *fr, double *post) {
  const Graph *g = G();
  static __thread double c2v[OHFD_PARITY_BITS][5], v2c[OHFD_PARITY_BITS][5];
  double chc[OHFD_CODE_BITS];                       /* a saturated wrong bit can still be turned */
  for (int v = 0; v < OHFD_CODE_BITS; v++) chc[v] = clampd(ch[v], -25.0, 25.0);
  for (int c = 0; c < OHFD_PARITY_BITS; c++) for (int s = 0; s < 5; s++) v2c[c][s] = chc[g->check_vars[c][s]];
  memcpy(post, ch, sizeof(double) * OHFD_CODE_BITS);
  uint8_t hard[OHFD_CODE_BITS];
  simd_ready();
  for (int it = 0; it < max_iter; it++) {
    bp_checks(&v2c[0][0], &c2v[0][0]);
    /* a variable's sum over its checks in their order, edge by edge as they lie */
    for (int v = 0; v < OHFD_CODE_BITS; v++) post[v] = chc[v];
    for (int c = 0; c < OHFD_PARITY_BITS; c++) for (int s = 0; s < 5; s++) post[g->check_vars[c][s]] += c2v[c][s];
    for (int v = 0; v < OHFD_CODE_BITS; v++) hard[v] = post[v] < 0.0 ? 1 : 0;
    for (int c = 0; c < OHFD_PARITY_BITS; c++) for (int s = 0; s < 5; s++) v2c[c][s] = clampd(post[g->check_vars[c][s]] - c2v[c][s], -25.0, 25.0);
    if (syndrome_ok(hard) && validate_cw(hard, fr)) return true;
  }
  return false;
}

typedef struct { uint64_t w[7]; } Bits7;
static inline void xor7(Bits7 *d, const Bits7 *s) { for (int k = 0; k < 7; k++) d->w[k] ^= s->w[k]; }
static inline bool get7(const Bits7 *b, int i) { return (b->w[i / 64] >> (i % 64)) & 1; }
static inline void set7(Bits7 *b, int i) { b->w[i / 64] |= 1ull << (i % 64); }

static const double *sort_key;
static int cmp_abs_idx(const void *a, const void *b) {
  const int x = *(const int *)a, y = *(const int *)b;
  const double kx = fabs(sort_key[x]), ky = fabs(sort_key[y]);
  if (kx < ky) return -1;
  if (kx > ky) return 1;
  return x < y ? -1 : x > y;                     /* stable: upstream's sort_by */
}
static pthread_mutex_t sort_mu = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
  const double *abs_ch;
  Bits7 y_hard, dep;
  double sum_dep, best_d;
  bool have;
  OhfdFrame best;
  int best_ord;
  double best_norm;
} Osd;

/* the weighted distance over the dependent positions where cw and the hard
 * decisions differ: a byte of the difference at a time, from a table of each
 * byte's 256 sums (|ch| of its dependent bits) made once a decode — all terms
 * ≥ 0, so a part over the cutoff says the whole is */
typedef struct { double t[OHFD_CODE_BYTES][256]; } ByteSums;
static __thread ByteSums bsum;
static void bsum_fill(const Osd *o) {
  for (int b = 0; b < OHFD_CODE_BYTES; b++) {
    double *t = bsum.t[b];
    t[0] = 0;
    for (int v = 1; v < 256; v++) {
      const int i = b * 8 + __builtin_ctz((unsigned)v);
      t[v] = t[v & (v - 1)] + (get7(&o->dep, i) ? o->abs_ch[i] : 0.0);
    }
  }
}
static bool osd_eval(const Osd *o, const Bits7 *cw, double cutoff, double *dout) {
  double d = 0;
  for (int w = 0; w < 7; w++) {
    const uint64_t x = cw->w[w] ^ o->y_hard.w[w];
    const int b0 = w * 8, nb = OHFD_CODE_BYTES - b0 < 8 ? OHFD_CODE_BYTES - b0 : 8;
    double s0 = 0, s1 = 0;
    for (int k = 0; k + 1 < nb; k += 2) {
      s0 += bsum.t[b0 + k][(x >> (8 * k)) & 0xff];
      s1 += bsum.t[b0 + k + 1][(x >> (8 * k + 8)) & 0xff];
    }
    d += s0 + s1;
    if (d > cutoff) return false;
  }
  *dout = d;
  return true;
}

/* returns the norm when this codeword became the best, else -1 */
static double osd_try(Osd *o, const Bits7 *cw, int ord) {
  double d;
  if (!osd_eval(o, cw, o->best_d, &d)) return -1;
  uint8_t bits[OHFD_CODE_BITS];
  for (int i = 0; i < OHFD_CODE_BITS; i++) bits[i] = get7(cw, i) ? 1 : 0;
  OhfdFrame fr;
  if (!validate_cw(bits, &fr)) return -1;
  o->best_d = d;
  o->best = fr;
  o->best_ord = ord;
  o->best_norm = d / o->sum_dep;
  o->have = true;
  return o->best_norm;
}

/* row cur (the pivot, bit sh of word cw) XORed into every other row with that bit */
OHFD_CLONES static void osd_elim(uint64_t W[7][OHFD_PARITY_BITS], int cur, int cw, int sh) {
  uint64_t m[OHFD_PARITY_BITS];
  for (int r = 0; r < OHFD_PARITY_BITS; r++) m[r] = 0 - ((W[cw][r] >> sh) & 1);
  m[cur] = 0;
  for (int w = cw; w < 7; w++) {
    const uint64_t pw = W[w][cur];
    if (!pw) continue;
    uint64_t *row = W[w];
    for (int r = 0; r < OHFD_PARITY_BITS; r++) row[r] ^= pw & m[r];
  }
}

static bool decode_osd(const double *ch, const double *rank, int order, double max_norm, OhfdFrame *fr, int *ord_out) {
  const Graph *g = G();
  int ordr[OHFD_CODE_BITS];
  for (int i = 0; i < OHFD_CODE_BITS; i++) ordr[i] = i;
  pthread_mutex_lock(&sort_mu);
  sort_key = rank;
  qsort(ordr, OHFD_CODE_BITS, sizeof(int), cmp_abs_idx);
  pthread_mutex_unlock(&sort_mu);
  int inv[OHFD_CODE_BITS];
  for (int nc = 0; nc < OHFD_CODE_BITS; nc++) inv[ordr[nc]] = nc;
  /* H in the reliability order, Gauss–Jordan over GF(2): word w of every row
   * side by side (W[w][r]), so a column's test and its elimination run down
   * the rows without a branch. A pivot row comes from the rows not yet used,
   * all zero left of col, so only its words from col's on are XORed in (the
   * words before are zero: the same rows as XORing all seven). */
  static __thread uint64_t W[7][OHFD_PARITY_BITS];
  memset(W, 0, sizeof W);
  for (int r = 0; r < OHFD_PARITY_BITS; r++) {
    for (int s = 0; s < 5; s++) { const int c = inv[g->check_vars[r][s]]; W[c >> 6][r] |= 1ull << (c & 63); }
  }
  int pivot_col[OHFD_PARITY_BITS];
  bool is_piv[OHFD_CODE_BITS] = { false };
  int cur = 0;
  for (int col = 0; col < OHFD_CODE_BITS && cur < OHFD_PARITY_BITS; col++) {
    const int cw = col >> 6, sh = col & 63;
    int p = -1;
    for (int r = cur; r < OHFD_PARITY_BITS; r++) if ((W[cw][r] >> sh) & 1) { p = r; break; }
    if (p < 0) continue;
    if (p != cur) for (int w = 0; w < 7; w++) { const uint64_t t = W[w][p]; W[w][p] = W[w][cur]; W[w][cur] = t; }
    osd_elim(W, cur, cw, sh);
    pivot_col[cur] = col;
    is_piv[col] = true;
    cur++;
  }
  if (cur != OHFD_PARITY_BITS) return false;
  int mrip[OHFD_MSG_BITS], m = 0;
  for (int col = 0; col < OHFD_CODE_BITS; col++) if (!is_piv[col]) mrip[m++] = col;
  if (m != OHFD_MSG_BITS) return false;
  static __thread Bits7 gen[OHFD_MSG_BITS];
  memset(gen, 0, sizeof gen);
  int kidx[OHFD_CODE_BITS];
  for (int k = 0; k < OHFD_MSG_BITS; k++) { kidx[mrip[k]] = k; set7(&gen[k], ordr[mrip[k]]); }
  /* generator row k: its column and the pivot of every row holding that column —
   * read row by row (each row's bits once) */
  for (int r = 0; r < OHFD_PARITY_BITS; r++) {
    const int pc = ordr[pivot_col[r]];
    for (int w = 0; w < 7; w++) {
      uint64_t b = W[w][r];
      while (b) {
        const int col = w * 64 + __builtin_ctzll(b);
        b &= b - 1;
        if (!is_piv[col]) set7(&gen[kidx[col]], pc);
      }
    }
  }
  Osd o;
  memset(&o, 0, sizeof o);
  double abs_ch[OHFD_CODE_BITS];
  for (int col = 0; col < OHFD_CODE_BITS; col++) {
    const int orig = ordr[col];
    if (ch[orig] < 0.0) set7(&o.y_hard, orig);
    abs_ch[orig] = fabs(ch[orig]);
    if (is_piv[col]) { set7(&o.dep, orig); o.sum_dep += abs_ch[orig]; }
  }
  o.abs_ch = abs_ch;
  if (!isfinite(o.sum_dep) || o.sum_dep <= 1e-9) return false;
  bsum_fill(&o);
  o.best_d = max_norm * o.sum_dep;
  Bits7 cw0;
  memset(&cw0, 0, sizeof cw0);
  for (int k = 0; k < OHFD_MSG_BITS; k++) if (rank[ordr[mrip[k]]] < 0.0) xor7(&cw0, &gen[k]);
  const double n0 = osd_try(&o, &cw0, 0);
  if (!(n0 >= 0 && n0 < 0.12)) {
    if (order >= 1) {
      for (int k = 0; k < OHFD_MSG_BITS; k++) { Bits7 c = cw0; xor7(&c, &gen[k]); osd_try(&o, &c, 1); }
    }
    if (order >= 2) {
      for (int i = 0; i < 64; i++) {
        Bits7 c1 = cw0;
        xor7(&c1, &gen[i]);
        for (int j = i + 1; j < 64; j++) { Bits7 c2 = c1; xor7(&c2, &gen[j]); osd_try(&o, &c2, 2); }
      }
    }
    if (order >= 3) {
      for (int i = 0; i < 22; i++) {
        Bits7 c1 = cw0;
        xor7(&c1, &gen[i]);
        for (int j = i + 1; j < 22; j++) {
          Bits7 c2 = c1;
          xor7(&c2, &gen[j]);
          for (int l = j + 1; l < 22; l++) { Bits7 c3 = c2; xor7(&c3, &gen[l]); osd_try(&o, &c3, 3); }
        }
      }
    }
  }
  if (!o.have) return false;
  *fr = o.best;
  *ord_out = o.best_ord;
  return true;
}

/* ── soft demodulation ─────────────────────────────────────────────────── */

static inline double ln_i0(double x) {
  const double ax = fabs(x);
  if (ax < 3.75) {
    const double t = (ax / 3.75) * (ax / 3.75);
    const double i0 = 1.0 + t * (3.5156229 + t * (3.0899424 + t * (1.2067492 + t * (0.2659732 + t * (0.0360768 + t * 0.0045813)))));
    return log(i0);
  }
  const double inv = 3.75 / ax;
  const double poly = 0.39894228 + inv * (0.01328592 + inv * (0.00225319 + inv * (-0.00157565 + inv * (0.00916281 +
                      inv * (-0.02057706 + inv * (0.02635537 + inv * (-0.01647633 + inv * 0.00392377)))))));
  return ax + log(poly / sqrt(ax));
}

static inline double lse4(const double v[4]) {
  double m = v[0];
  if (v[1] > m) m = v[1];
  if (v[2] > m) m = v[2];
  if (v[3] > m) m = v[3];
  return m + log(exp(v[0] - m) + exp(v[1] - m) + exp(v[2] - m) + exp(v[3] - m));
}

typedef cx Corr8[8];

/* W_n^{mq} (m = 0..7, q < n/8) for the tiers' symbols, n = 128, 256, 512:
 * real and imaginary parts apart, [m][q] */
static double *tw8_tab[3][2];
static pthread_once_t tw8_once = PTHREAD_ONCE_INIT;
static void tw8_init(void) {
  for (int t = 0; t < 3; t++) {
    const int n = 128 << t, L = n / 8;
    double *wr = xmalloc(sizeof(double) * 8 * (size_t)L), *wi = xmalloc(sizeof(double) * 8 * (size_t)L);
    for (int m = 0; m < 8; m++) {
      for (int q = 0; q < L; q++) {
        const cx w = cexpi(-TAU * (double)(m * q) / (double)n);
        wr[m * L + q] = w.re;
        wi[m * L + q] = w.im;
      }
    }
    tw8_tab[t][0] = wr;
    tw8_tab[t][1] = wi;
  }
}

/* a frame's de-rotation (tone 0 at f0, drift Hz/s): what every symbol's shares */
typedef struct { double k_lin, k_quad; cx dstep, e16, dd128; bool flat; } Derot;
static Derot derot_make(double f0, double drift) {
  const double inv_fs = 1.0 / OHFD_FS_HZ;
  Derot d;
  d.k_lin = -TAU * f0 * inv_fs;
  d.k_quad = -0.5 * TAU * drift * inv_fs * inv_fs;
  d.dstep = cexpi(2.0 * d.k_quad);
  d.e16 = cexpi(16.0 * d.k_quad);
  d.dd128 = cexpi(128.0 * d.k_quad);
  d.flat = drift == 0.0;          /* dd128 = e^{i·0}: the lane step stays (× exactly 1) */
  return d;
}

/* one symbol's 8 tone correlations, de-rotated by the frame's quadratic phase:
 * bins 0..7 of the n-point DFT (upstream: a whole FFT of n, its first 8 bins).
 * The de-rotation e^{i(ph0 + u·dph0 + k_quad·u(u−1))} runs on eight lanes
 * (lane j from u = j, 8 samples a step: e^{i(8·dph0 + k_quad(16u + 56))},
 * that step × e^{i·128·k_quad}), so no sample waits for the one before; the 8
 * bins are the first radix-8 stage of a decimation in frequency — n/8
 * eight-point DFTs of the stride-n/8 samples, each bin m their sum under
 * W_n^{mq} (17 flops a sample, the FFT's 35–45), four sums a bin (q mod 4)
 * added at the end. The same numbers to rounding (~1e-15). */
typedef struct { double ore[8], oim[8], sre[8], sim[8]; } SymLanes;
static bool sym_prep(size_t len, size_t start, int sym_idx, int n_sym, const Derot *dr, size_t *s0_out, SymLanes *ln, cx out[8]) {
  for (int m = 0; m < 8; m++) out[m] = cx_mk(0, 0);
  const size_t rel0 = (size_t)sym_idx * (size_t)n_sym, s0 = start + rel0;
  if (s0 + (size_t)n_sym > len) return false;
  pthread_once(&tw8_once, tw8_init);
  const double k_lin = dr->k_lin, k_quad = dr->k_quad, i0 = (double)rel0;
  const double ph0 = k_lin * i0 + k_quad * i0 * (i0 - 1.0), dph0 = k_lin + 2.0 * k_quad * i0;
  cx osc = cexpi(ph0), step = cexpi(dph0), lst = cexpi(8.0 * dph0 + 56.0 * k_quad);
  for (int j = 0; j < 8; j++) {
    ln->ore[j] = osc.re; ln->oim[j] = osc.im; osc = cmul(osc, step); step = cmul(step, dr->dstep);
    ln->sre[j] = lst.re; ln->sim[j] = lst.im; lst = cmul(lst, dr->e16);
  }
  *s0_out = s0;
  return true;
}
/* VT: W doubles; GP lane groups through one pass of the de-rotation */
#define SYM_BODY(GP)                                                                                   \
  SymLanes ln;                                                                                         \
  size_t s0;                                                                                           \
  if (!sym_prep(len, start, sym_idx, n_sym, dr, &s0, &ln, out)) return;                                \
  const int t = n_sym == 128 ? 0 : n_sym == 256 ? 1 : 2;                                               \
  const double *twr = tw8_tab[t][0], *twi = tw8_tab[t][1];                                             \
  const double inv_n = 1.0 / (double)n_sym;                                                            \
  VT ddr, ddi, r2;                                                                                     \
  for (int l = 0; l < W; l++) { ddr[l] = dr->dd128.re; ddi[l] = dr->dd128.im; r2[l] = M_SQRT1_2; }     \
  double yr[512] __attribute__((aligned(32))), yi[512] __attribute__((aligned(32)));                   \
  const cx *x = bb + s0;                                                                               \
  for (int p0 = 0; p0 < 8 / W; p0 += (GP)) {                                                           \
    VT ore[GP], oim[GP], sre[GP], sim[GP];                                                             \
    for (int h = 0; h < (GP); h++) {                                                                   \
      for (int l = 0; l < W; l++) {                                                                    \
        const int j = (p0 + h) * W + l;                                                                \
        ore[h][l] = ln.ore[j]; oim[h][l] = ln.oim[j]; sre[h][l] = ln.sre[j]; sim[h][l] = ln.sim[j];     \
      }                                                                                                \
    }                                                                                                  \
    for (int u = 0; u < n_sym; u += 8) {                                                               \
      for (int h = 0; h < (GP); h++) {                                                                 \
        const int j0 = (p0 + h) * W;                                                                   \
        const cx *xp = x + u + j0;                                                                     \
        VT xr, xi;                                                                                     \
        for (int l = 0; l < W; l++) { xr[l] = xp[l].re; xi[l] = xp[l].im; }                            \
        const VT r = xr * ore[h] - xi * oim[h], i = xr * oim[h] + xi * ore[h];                         \
        memcpy(yr + u + j0, &r, sizeof r);                                                             \
        memcpy(yi + u + j0, &i, sizeof i);                                                             \
        const VT nr = ore[h] * sre[h] - oim[h] * sim[h], ni = ore[h] * sim[h] + oim[h] * sre[h];       \
        ore[h] = nr; oim[h] = ni;                                                                      \
        if (!dr->flat) {                                                                               \
          const VT tr = sre[h] * ddr - sim[h] * ddi, ti = sre[h] * ddi + sim[h] * ddr;                 \
          sre[h] = tr; sim[h] = ti;                                                                    \
        }                                                                                              \
      }                                                                                                \
    }                                                                                                  \
  }                                                                                                    \
  const int L = n_sym / 8;                                                                             \
  VT accr[8][4 / W], acci[8][4 / W];                                                                   \
  memset(accr, 0, sizeof accr);                                                                        \
  memset(acci, 0, sizeof acci);                                                                        \
  for (int q4 = 0; q4 < L; q4 += 4) {                                                                  \
    for (int hq = 0; hq < 4 / W; hq++) {                                                               \
      const int q = q4 + hq * W;                                                                       \
      VT ar[8], ai[8];                                                                                 \
      for (int r = 0; r < 8; r++) { memcpy(&ar[r], yr + q + r * L, sizeof(VT)); memcpy(&ai[r], yi + q + r * L, sizeof(VT)); } \
      /* the 8-point DFTs of a[0], a[L], …, a[7L]: two of 4 points, W_8^k between */                  \
      const VT t0r = ar[0] + ar[4], t0i = ai[0] + ai[4], t1r = ar[0] - ar[4], t1i = ai[0] - ai[4];     \
      const VT t2r = ar[2] + ar[6], t2i = ai[2] + ai[6], t3r = ar[2] - ar[6], t3i = ai[2] - ai[6];     \
      const VT u0r = ar[1] + ar[5], u0i = ai[1] + ai[5], u1r = ar[1] - ar[5], u1i = ai[1] - ai[5];     \
      const VT u2r = ar[3] + ar[7], u2i = ai[3] + ai[7], u3r = ar[3] - ar[7], u3i = ai[3] - ai[7];     \
      const VT e0r = t0r + t2r, e0i = t0i + t2i, e2r = t0r - t2r, e2i = t0i - t2i;                     \
      const VT e1r = t1r + t3i, e1i = t1i - t3r, e3r = t1r - t3i, e3i = t1i + t3r;                     \
      const VT o0r = u0r + u2r, o0i = u0i + u2i, o2r = u0r - u2r, o2i = u0i - u2i;                     \
      const VT o1r = u1r + u3i, o1i = u1i - u3r, o3r = u1r - u3i, o3i = u1i + u3r;                     \
      const VT w1r = (o1r + o1i) * r2, w1i = (o1i - o1r) * r2;          /* W_8 · o1   */               \
      const VT w2r = o2i, w2i = -o2r;                                    /* W_8² = −i  */              \
      const VT w3r = (o3i - o3r) * r2, w3i = -(o3r + o3i) * r2;         /* W_8³ · o3  */               \
      const VT zr[8] = { e0r + o0r, e1r + w1r, e2r + w2r, e3r + w3r, e0r - o0r, e1r - w1r, e2r - w2r, e3r - w3r }; \
      const VT zi[8] = { e0i + o0i, e1i + w1i, e2i + w2i, e3i + w3i, e0i - o0i, e1i - w1i, e2i - w2i, e3i - w3i }; \
      for (int m = 0; m < 8; m++) {                                                                    \
        VT wr, wi;                                                                                     \
        memcpy(&wr, twr + m * L + q, sizeof wr);                                                       \
        memcpy(&wi, twi + m * L + q, sizeof wi);                                                       \
        accr[m][hq] = accr[m][hq] + (zr[m] * wr - zi[m] * wi);                                         \
        acci[m][hq] = acci[m][hq] + (zr[m] * wi + zi[m] * wr);                                         \
      }                                                                                                \
    }                                                                                                  \
  }                                                                                                    \
  for (int m = 0; m < 8; m++) {                                                                        \
    double ar_[4], ai_[4];                                                                             \
    memcpy(ar_, accr[m], sizeof ar_);                                                                  \
    memcpy(ai_, acci[m], sizeof ai_);                                                                  \
    out[m] = cx_mk(((ar_[0] + ar_[1]) + (ar_[2] + ar_[3])) * inv_n, ((ai_[0] + ai_[1]) + (ai_[2] + ai_[3])) * inv_n); \
  }

#if OHFD_X86
OHFD_AVX2 static void sym_corrs_avx2(const cx *bb, size_t len, size_t start, int sym_idx, int n_sym, const Derot *dr, cx out[8]) {
  typedef v4d VT;
  enum { W = 4 };
  SYM_BODY(2)
}
#endif
static void sym_corrs_c(const cx *bb, size_t len, size_t start, int sym_idx, int n_sym, const Derot *dr, cx out[8]) {
  typedef v2d VT;
  enum { W = 2 };
  SYM_BODY(2)
}
static void sym_corrs(const cx *bb, size_t len, size_t start, int sym_idx, int n_sym, const Derot *dr, cx out[8]) {
  simd_ready();
#if OHFD_X86
  if (use_avx2) { sym_corrs_avx2(bb, len, start, sym_idx, n_sym, dr, out); return; }
#endif
  sym_corrs_c(bb, len, start, sym_idx, n_sym, dr, out);
}

static void eval_sync(const cx *bb, size_t len, double start, double f0, double drift, OhfdTier tier, double *nc, double *coh) {
  *nc = *coh = -1e9;
  if (start < 0.0) return;
  const size_t sb = (size_t)llround(start);
  const int n_sym = ohfd_tier_sps(tier);
  if (sb + (size_t)OHFD_SYMBOLS * (size_t)n_sym > len) return;
  const uint8_t *cs = COSTAS[tier];
  const Derot dr = derot_make(f0, drift);
  double on = 0, off[28 * 7], cohs = 0;
  size_t oi = 0;
  for (int b = 0; b < 4; b++) {
    cx bv = cx_mk(0, 0);
    for (int j = 0; j < 7; j++) {
      cx c[8];
      sym_corrs(bb, len, sb, SYNC_POS[b] + j, n_sym, &dr, c);
      const cx z = c[cs[j]];
      bv = cadd(bv, z);
      on += cnorm2(z);
      for (int m = 0; m < 8; m++) if (m != cs[j]) off[oi++] = cnorm2(c[m]);
    }
    cohs += cnorm2(bv) / 7.0;
  }
  const double noise = robust_noise_var(off, oi);
  *nc = (on / 28.0) / noise - 1.0;
  *coh = (cohs / 4.0) / noise - 1.0;
}

static void finish_llrs(const double *inter, double *ch) {
  const uint8_t *w = whiten_bits();
  for (int i = 0; i < OHFD_CODE_BITS; i++) { const double l = inter[interleave_idx(i)]; ch[i] = w[i] ? -l : l; }
}

static void tone_lls_to_llrs(double tl[OHFD_DATA_SYMBOLS][8], double *ch) {
  double inter[OHFD_CODE_BITS];
  for (int k = 0; k < OHFD_DATA_SYMBOLS; k++) {
    for (int bp = 0; bp < 3; bp++) {
      const int sh = 2 - bp;
      double v0[4] = { 0 }, v1[4] = { 0 };
      int i0 = 0, i1 = 0;
      for (int t = 0; t < 8; t++) {
        if (((GRAY8_DEC[t] >> sh) & 1) == 0) v0[i0++] = tl[k][t];
        else v1[i1++] = tl[k][t];
      }
      inter[3 * k + bp] = lse4(v0) - lse4(v1);
    }
  }
  finish_llrs(inter, ch);
}

/* a pair's 64 likelihoods, each bit's two halves summed. One exp() a pair of
 * tones, over the best of the 64 (upstream: six, over each half's own best —
 * the same sums): only a half so far under it that they would vanish is
 * summed over its own */
#define PAIR_DEEP 600.0
static void pair_llrs(Corr8 *dc, double scale, double *ch) {
  double inter[OHFD_CODE_BITS], pl[64], e[64];
  for (int p = 0; p < OHFD_DATA_SYMBOLS / 2; p++) {
    const cx *z1 = dc[2 * p], *z2 = dc[2 * p + 1];
    double top = -INFINITY, low = INFINITY;
    for (int m1 = 0; m1 < 8; m1++) {
      for (int m2 = 0; m2 < 8; m2++) {
        const cx z = cadd(z1[m1], z2[m2]);
        const double v = ln_i0(scale * sqrt(cnorm2(z)));
        pl[m1 * 8 + m2] = v;
        if (v > top) top = v;
        if (v < low) low = v;
      }
    }
    const bool deep = top - low > PAIR_DEEP;
    if (!deep) for (int q = 0; q < 64; q++) e[q] = exp(pl[q] - top);
    for (int bip = 0; bip < 6; bip++) {
      const int sh = 2 - bip % 3, of = bip >= 3 ? 0 : 3;      /* the pair's second tone, or its first */
      double mx[2] = { top, top }, sum[2] = { 0, 0 };
      if (deep) {
        mx[0] = mx[1] = -INFINITY;
        for (int q = 0; q < 64; q++) { const int bit = (GRAY8_DEC[(q >> of) & 7] >> sh) & 1; if (pl[q] > mx[bit]) mx[bit] = pl[q]; }
        for (int q = 0; q < 64; q++) { const int bit = (GRAY8_DEC[(q >> of) & 7] >> sh) & 1; sum[bit] += exp(pl[q] - mx[bit]); }
      } else {
        for (int q = 0; q < 64; q++) sum[(GRAY8_DEC[(q >> of) & 7] >> sh) & 1] += e[q];
      }
      inter[6 * p + bip] = (mx[0] + log(sum[0])) - (mx[1] + log(sum[1]));
    }
  }
  finish_llrs(inter, ch);
}

/* the z-score over the 144 re-encoded data tones (false: below min_z) */
static bool verify_z(const OhfdFrame *fr, OhfdTier tier, Corr8 *all, double min_z, double *es_n0) {
  uint8_t syms[OHFD_SYMBOLS];
  if (!ohfd_encode_symbols(fr, tier, syms)) return false;
  double on = 0, off = 0;
  for (int b = 0; b < 3; b++) {
    const int base = SYNC_POS[b] + 7;
    for (int j = 0; j < 48; j++) {
      const int k = base + j;
      const double pon = cnorm2(all[k][syms[k]]);
      double tot = 0;
      for (int m = 0; m < 8; m++) tot += cnorm2(all[k][m]);
      on += pon;
      off += tot - pon;
    }
  }
  double noise = off / ((double)OHFD_DATA_SYMBOLS * 7.0);
  if (noise < 1e-18) noise = 1e-18;
  const double es = (on / (double)OHFD_DATA_SYMBOLS - noise) / noise;
  const double z = es * sqrt((double)OHFD_DATA_SYMBOLS);
  if (z < min_z) return false;
  *es_n0 = es > 1e-4 ? es : 1e-4;
  return true;
}

static bool try_osd_only(const double *ch, const double *post, OhfdTier tier, Corr8 *all, const OhfdRxConfig *cfg,
                         OhfdFrame *fr, OhfdStage *st, double *es) {
  double bl[OHFD_CODE_BITS];
  for (int i = 0; i < OHFD_CODE_BITS; i++) bl[i] = 0.5 * ch[i] + 0.5 * clampd(post[i], -20.0, 20.0);
  int ord;
  if (decode_osd(ch, bl, cfg->osd_order, cfg->osd_max_norm_disc, fr, &ord) &&
      verify_z(fr, tier, all, ord >= 2 ? 8.5 : 6.5, es)) {
    *st = (OhfdStage)(OHFD_STAGE_OSD0 + ord);
    return true;
  }
  if (decode_osd(ch, ch, cfg->osd_order, cfg->osd_max_norm_disc, fr, &ord) &&
      verify_z(fr, tier, all, ord >= 2 ? 8.5 : 6.5, es)) {
    *st = (OhfdStage)(OHFD_STAGE_OSD0 + ord);
    return true;
  }
  return false;
}

static bool try_decode(const double *ch, OhfdTier tier, Corr8 *all, bool run_osd, const OhfdRxConfig *cfg,
                       OhfdFrame *fr, OhfdStage *st, double *es, double *post) {
  if (decode_bp(ch, 60, fr, post) && verify_z(fr, tier, all, 6.0, es)) { *st = OHFD_STAGE_BP; return true; }
  if (!run_osd) return false;
  return try_osd_only(ch, post, tier, all, cfg, fr, st, es);
}

/* ── the search ────────────────────────────────────────────────────────── */

typedef struct { OhfdResult *v; size_t n, cap; } Results;
static void res_push(Results *r, const OhfdResult *x) {
  if (r->n == r->cap) { r->cap = r->cap ? 2 * r->cap : 8; r->v = realloc(r->v, sizeof *r->v * r->cap); if (!r->v) abort(); }
  r->v[r->n++] = *x;
}

static bool dup_burst(const OhfdResult *a, const OhfdFrame *fr, double f0, double start, double df) {
  return frame_eq(&a->frame, fr) && (fabs(a->carrier_hz - f0) < 2.0 * df || fabs(a->start_sec - start) < 2.0);
}

static void upsert(Results *list, const OhfdResult *c) {
  const double df = ohfd_tier_df(c->tier);
  for (size_t i = 0; i < list->n; i++) {
    if (dup_burst(&list->v[i], &c->frame, c->carrier_hz, c->start_sec, df)) {
      if (c->snr_db > list->v[i].snr_db) list->v[i] = *c;
      return;
    }
  }
  res_push(list, c);
}

typedef struct { size_t t; long f, d; double score; size_t ix; } Cand;
static int cmp_cand(const void *a, const void *b) {             /* descending, stable by insertion */
  const Cand *x = a, *y = b;
  if (x->score > y->score) return -1;
  if (x->score < y->score) return 1;
  return x->ix < y->ix ? -1 : x->ix > y->ix;
}

/* the sync score of base bins b0 .. b0 + nfb − 1 (spec's columns) at start row
 * t0: Σ over the 28 Costas taps of the tone's bin over the 8 tones' mean, the
 * taps in order (a bin's float sum as one bin alone) */
OHFD_CLONES static void tap_scores(const float *spec, const float *m8, size_t nsb, size_t nm8, size_t t0, const size_t *tap_step,
                                   const long *tap_tone, const long *doff, long b0, long nfb, float *out) {
  for (long f = 0; f < nfb; f++) out[f] = 0.0f;
  for (int i = 0; i < 28; i++) {
    const size_t row = t0 + tap_step[i];
    const float *sp = spec + row * nsb + (size_t)(b0 + doff[i] + tap_tone[i]);
    const float *mp = m8 + row * nm8 + (size_t)(b0 + doff[i]);
    for (long f = 0; f < nfb; f++) out[f] += sp[f] - mp[f];
  }
}

/* The SNR in 2500 Hz of a verified frame: its data tones' mean power against
 * the median of the quiet FFT bins beside the tones (−3..+10 of tone 0 left
 * out, inside ±96 Hz), Hann-windowed so that a strong signal's own sidelobes
 * and Doppler do not count as noise. es: the Es/N0 of the tones' off-bins, for
 * a frame at the passband's edge (< 4 quiet bins). */
static double snr_db(double es, double df) {
  return clampd(10.0 * log10(es > 1e-4 ? es : 1e-4) + 10.0 * log10(df) - 10.0 * log10(2500.0), -35.0, 45.0);
}
static double estimate_snr_2500(const cx *bb, size_t len, size_t start, double f0, double drift, const OhfdFrame *fr,
                                OhfdTier tier, const Corr8 *all, double es) {
  const double df = ohfd_tier_df(tier);
  const int n = ohfd_tier_sps(tier), half = n / 2;
  uint8_t syms[OHFD_SYMBOLS];
  if (!ohfd_encode_symbols(fr, tier, syms) || start + (size_t)OHFD_SYMBOLS * (size_t)n > len) return snr_db(es, df);
  int bin[512], nb = 0;
  for (int m = -half + 1; m < half; m++) {
    if (m >= -3 && m <= 10) continue;
    if (fabs(f0 + (double)m * df) <= 96.0) bin[nb++] = m >= 0 ? m : n + m;
  }
  if (nb < 4) return snr_db(es, df);
  const double inv = 1.0 / OHFD_FS_HZ, kl = -TAU * f0 * inv, kq = -0.5 * TAU * drift * inv * inv;
  double hann[512], wp = 0, acc[512] = { 0 }, on = 0;
  for (int u = 0; u < n; u++) { hann[u] = 0.5 - 0.5 * cos(TAU * (double)u / (double)n); wp += hann[u] * hann[u]; }
  const double norm = 1.0 / ((double)n * wp);
  cx *b = cx_alloc((size_t)n);
  for (int q = 0; q < 3; q++) {
    for (int j = 0; j < 48; j++) {
      const int k = SYNC_POS[q] + 7 + j;
      on += cnorm2(all[k][syms[k]]);
      const size_t rel = (size_t)k * (size_t)n;
      const double i0 = (double)rel;
      const cx *x = bb + start + rel;
      cx osc = cexpi(kl * i0 + kq * i0 * (i0 - 1.0)), st = cexpi(kl + 2.0 * kq * i0);
      const cx ds = cexpi(2.0 * kq);
      for (int u = 0; u < n; u++) {
        const cx z = cmul(x[u], osc);
        b[u] = cx_mk(z.re * hann[u], z.im * hann[u]);
        osc = cmul(osc, st);
        st = cmul(st, ds);
      }
      fft(b, n);
      for (int i = 0; i < nb; i++) acc[i] += cnorm2(b[bin[i]]) * norm;
    }
  }
  fftw_free(b);
  for (int i = 0; i < nb; i++) acc[i] /= (double)OHFD_DATA_SYMBOLS;
  const double n0 = nth_d(acc, (size_t)nb, (size_t)(nb / 2));
  if (!isfinite(n0) || n0 <= 1e-18) return 45.0;
  return snr_db((on / (double)OHFD_DATA_SYMBOLS - n0) / n0, df);
}

static void tier_pass(const cx *bb, size_t len, OhfdTier tier, const OhfdRxConfig *cfg, const Results *prev, Results *out) {
  const int n_sym = ohfd_tier_sps(tier);
  const size_t frame_len = (size_t)ohfd_tier_frame_samples(tier);
  if (len < frame_len) return;
  const int hop = n_sym / 4, n_fft = n_sym * 2;
  const double df = ohfd_tier_df(tier), hb = df * 0.5, fsec = ohfd_tier_frame_sec(tier);
  const size_t n_steps = (len - (size_t)n_sym) / (size_t)hop + 1, frame_steps = (OHFD_SYMBOLS - 1) * 4;
  if (n_steps <= frame_steps) return;
  const double drift_max_hz = (cfg->max_drift_hz_per_min / 60.0) * fsec;
  long mdh = (long)ceil(drift_max_hz / hb);
  if (mdh < 0) mdh = 0;
  if (mdh > 10) mdh = 10;
  long bin_min = (long)floor(-0.5 * cfg->search_bw_hz / hb), bin_max = (long)ceil((0.5 * cfg->search_bw_hz - 7.0 * df) / hb);
  const long max_valid = n_fft / 2 - 1 - 14 - mdh, min_valid = -(n_fft / 2) + 1 + mdh;
  if (bin_min < min_valid) bin_min = min_valid;
  if (bin_max > max_valid) bin_max = max_valid;
  if (bin_min > bin_max) return;
  long store_lo = bin_min - mdh, store_hi = bin_max + 14 + mdh;
  if (store_lo < -(n_fft / 2) + 1) store_lo = -(n_fft / 2) + 1;
  if (store_hi > n_fft / 2 - 1) store_hi = n_fft / 2 - 1;
  const size_t nsb = (size_t)(store_hi - store_lo + 1);

  float *spec = xmalloc(sizeof(float) * n_steps * nsb);
  cx *fb = cx_alloc((size_t)n_fft);
  for (size_t st = 0; st < n_steps; st++) {
    const size_t s0 = st * (size_t)hop;
    memcpy(fb, bb + s0, sizeof(cx) * (size_t)n_sym);
    memset(fb + n_sym, 0, sizeof(cx) * (size_t)(n_fft - n_sym));
    fft(fb, n_fft);
    float *row = spec + st * nsb;
    size_t idx = 0;
    for (long b = store_lo; b <= store_hi; b++, idx++) row[idx] = (float)cnorm2(fb[b >= 0 ? b : n_fft + b]);
  }
  fftw_free(fb);
  float *colv = xmalloc(sizeof(float) * n_steps);
  for (size_t i = 0; i < nsb; i++) {
    for (size_t st = 0; st < n_steps; st++) colv[st] = spec[st * nsb + i];
    float med = nth_f(colv, n_steps, n_steps / 2);
    const float fl = med > 1e-18f ? med : 1e-18f, inv = 1.0f / fl;
    for (size_t st = 0; st < n_steps; st++) { const float r = spec[st * nsb + i] * inv; spec[st * nsb + i] = logf(1.0f + r); }
  }
  free(colv);
  /* the 8 tone bins' mean at every row and base bin (upstream's mean8, the same sum) */
  const size_t nm8 = nsb - 14;
  float *m8 = xmalloc(sizeof(float) * n_steps * nm8);
  for (size_t st = 0; st < n_steps; st++) {
    const float *r = spec + st * nsb;
    for (size_t b = 0; b < nm8; b++)
      m8[st * nm8 + b] = (r[b] + r[b + 2] + r[b + 4] + r[b + 6] + r[b + 8] + r[b + 10] + r[b + 12] + r[b + 14]) * 0.125f;
  }
  const size_t max_t0 = n_steps - 1 - frame_steps, t_lo = 0, t_hi = max_t0;
  const uint8_t *cs = COSTAS[tier];
  size_t tap_step[28];
  long tap_tone[28];
  double tap_frac[28];
  int ti = 0;
  for (int b = 0; b < 4; b++) {
    for (int j = 0; j < 7; j++) {
      const int si = SYNC_POS[b] + j;
      tap_step[ti] = (size_t)si * 4;
      tap_tone[ti] = (long)cs[j] * 2;
      tap_frac[ti] = (double)si / (double)(OHFD_SYMBOLS - 1);
      ti++;
    }
  }
  size_t keep = (size_t)cfg->max_candidates * 8;
  if (keep < 128) keep = 128;
  Cand *raw = xmalloc(sizeof(Cand) * (2 * keep + 2));
  size_t nraw = 0, ix = 0;
  double min_kept = -INFINITY;
  /* a (drift, start)'s scores for every base bin at once: the same 28 taps in
   * the same order for each bin (its sum as before), the bins side by side */
  const long nfb = bin_max - bin_min + 1;
  float *srow = xmalloc(sizeof(float) * (size_t)nfb);
  for (long dh = -mdh; dh <= mdh; dh++) {
    long doff[28];
    for (int i = 0; i < 28; i++) doff[i] = (long)llround((double)dh * tap_frac[i]);
    for (size_t t0 = t_lo; t0 <= t_hi; t0++) {
      tap_scores(spec, m8, nsb, nm8, t0, tap_step, tap_tone, doff, bin_min - store_lo, nfb, srow);
      for (long f = bin_min; f <= bin_max; f++) {
        const double sc = (double)srow[f - bin_min];
        if (nraw < keep || sc > min_kept) {
          raw[nraw].t = t0; raw[nraw].f = f; raw[nraw].d = dh; raw[nraw].score = sc; raw[nraw].ix = ix++;
          nraw++;
          if (nraw > keep * 2) {
            qsort(raw, nraw, sizeof(Cand), cmp_cand);
            nraw = keep;
            min_kept = raw[nraw - 1].score;
            for (size_t q = 0; q < nraw; q++) raw[q].ix = q;   /* their order now */
            ix = nraw;
          }
        }
      }
    }
  }
  free(srow);
  free(spec);
  free(m8);
  qsort(raw, nraw, sizeof(Cand), cmp_cand);
  Cand *cands = xmalloc(sizeof(Cand) * (size_t)(cfg->max_candidates > 0 ? cfg->max_candidates : 1));
  size_t nc = 0;
  for (size_t q = 0; q < nraw && nc < (size_t)cfg->max_candidates; q++) {
    bool dup = false;
    for (size_t p = 0; p < nc && !dup; p++) {
      const size_t dt = cands[p].t > raw[q].t ? cands[p].t - raw[q].t : raw[q].t - cands[p].t;
      dup = dt <= 3 && labs(cands[p].f - raw[q].f) <= 2;
    }
    if (!dup) cands[nc++] = raw[q];
  }
  free(raw);

  Results local = { 0 };
  static __thread Corr8 all[OHFD_SYMBOLS], dcor[OHFD_DATA_SYMBOLS];
  static __thread double tl[OHFD_DATA_SYMBOLS][8];
  for (size_t ci = 0; ci < nc; ci++) {
    const Cand *c = &cands[ci];
    double bs0 = (double)(c->t * (size_t)hop), bf0 = (double)c->f * hb, bdr = (double)c->d * hb / fsec;
    double bnc, bcoh;
    eval_sync(bb, len, bs0, bf0, bdr, tier, &bnc, &bcoh);
    double bobj = bnc + 0.35 * bcoh;
    const double grid[2][3] = { { 0.125, 0.20, 0.25 }, { 0.05, 0.05, 0.06 } };
    for (int g = 0; g < 2; g++) {
      const double dt = grid[g][0] * (double)n_sym, dfs = grid[g][1] * df, dds = grid[g][2] * df / fsec;
      const double b_s0 = bs0, b_f0 = bf0, b_dr = bdr;
      for (int it = -2; it <= 2; it++) {
        const double s0 = b_s0 + (double)it * dt;
        for (int ifq = -2; ifq <= 2; ifq++) {
          if (!it && !ifq) continue;                 /* the base itself: its obj is bobj already */
          const double f0 = b_f0 + (double)ifq * dfs;
          double nc_, coh_;
          eval_sync(bb, len, s0, f0, b_dr, tier, &nc_, &coh_);
          const double obj = nc_ + 0.35 * coh_;
          if (obj > bobj) { bobj = obj; bnc = nc_; bcoh = coh_; bs0 = s0; bf0 = f0; }
        }
      }
      const double c_s0 = bs0, c_f0 = bf0;
      for (int idr = -2; idr <= 2; idr++) {
        if (!idr) continue;                          /* (c_s0, c_f0, b_dr): the grid's best, its obj is bobj */
        const double dr = b_dr + (double)idr * dds;
        double nc_, coh_;
        eval_sync(bb, len, c_s0, c_f0, dr, tier, &nc_, &coh_);
        const double obj = nc_ + 0.35 * coh_;
        if (obj > bobj) { bobj = obj; bnc = nc_; bcoh = coh_; bdr = dr; }
      }
    }
    if (bnc < 1.50 && bcoh < 7.0) continue;           /* noise: no BP, no OSD */
    if (!isfinite(bs0) || bs0 < 0.0) continue;
    const size_t sbase = (size_t)llround(bs0);
    if (sbase + frame_len > len) continue;
    const Derot dr = derot_make(bf0, bdr);
    for (int si = 0; si < OHFD_SYMBOLS; si++) sym_corrs(bb, len, sbase, si, n_sym, &dr, all[si]);
    double on = 0, off[28 * 7];
    size_t oi = 0;
    cx bph[4];
    for (int b = 0; b < 4; b++) {
      cx acc = cx_mk(0, 0);
      for (int j = 0; j < 7; j++) {
        const cx *co = all[SYNC_POS[b] + j];
        const cx z = co[cs[j]];
        acc = cadd(acc, z);
        on += cnorm2(z);
        for (int m = 0; m < 8; m++) if (m != cs[j]) off[oi++] = cnorm2(co[m]);
      }
      bph[b] = cdivr(acc, 7.0);
    }
    const double nv = robust_noise_var(off, oi);
    double sig = on / 28.0 - nv;
    if (sig < 0.05 * nv) sig = 0.05 * nv;
    /* a strong signal's own spread (Doppler, a second path) is noise to the
     * soft bits: no better than 10.8 dB in them (upstream #149) */
    const double nv_llr = nv > sig / 12.0 ? nv : sig / 12.0, scale = (2.0 * sqrt(sig)) / nv_llr;
    int d = 0;
    for (int b = 0; b < 3; b++) for (int j = 0; j < 48; j++) memcpy(dcor[d++], all[SYNC_POS[b] + 7 + j], sizeof(Corr8));
    for (int k = 0; k < OHFD_DATA_SYMBOLS; k++) for (int m = 0; m < 8; m++) tl[k][m] = ln_i0(scale * cabs_(dcor[k][m]));
    double nc_llr[OHFD_CODE_BITS], nc_post[OHFD_CODE_BITS], llr[OHFD_CODE_BITS], post[OHFD_CODE_BITS];
    tone_lls_to_llrs(tl, nc_llr);
    OhfdFrame fr;
    OhfdStage stage = OHFD_STAGE_BP;
    double es = 0;
    bool ok = try_decode(nc_llr, tier, all, false, cfg, &fr, &stage, &es, nc_post);        /* pass 1 */
    if (!ok) {                                                                            /* pass 2: pairs */
      pair_llrs(dcor, scale, llr);
      ok = try_decode(llr, tier, all, true, cfg, &fr, &stage, &es, post);
    }
    if (!ok && bcoh > 7.5 && bcoh > bnc * 1.5) {                                          /* pass 3: Costas-tracked */
      for (int b = 0; b < 3; b++) {
        const cx h0 = bph[b], h1 = bph[b + 1];
        double n0 = cabs_(h0), n1 = cabs_(h1);
        if (n0 < 1e-12) n0 = 1e-12;
        if (n1 < 1e-12) n1 = 1e-12;
        const cx u0 = cdivr(h0, n0), u1 = cdivr(h1, n1);
        const cx r = cmul(u1, cconj(u0));
        const double dth = atan2(r.im, r.re);
        for (int j = 0; j < 48; j++) {
          const double ph = dth * (((double)j + 4.0) / 55.0);
          const cx uk = cmul(u0, cexpi(ph));
          const int k = b * 48 + j;
          for (int m = 0; m < 8; m++) tl[k][m] = scale * cmul(dcor[k][m], cconj(uk)).re;
        }
      }
      tone_lls_to_llrs(tl, llr);
      ok = try_decode(llr, tier, all, true, cfg, &fr, &stage, &es, post);
    }
    if (!ok) ok = try_osd_only(nc_llr, nc_post, tier, all, cfg, &fr, &stage, &es);           /* pass 4 */
    if (!ok) continue;
    const double snr = estimate_snr_2500(bb, len, sbase, bf0, bdr, &fr, tier, all, es);
    const double start = bs0 / OHFD_FS_HZ;
    bool superseded = false;
    for (size_t p = 0; p < prev->n && !superseded; p++)
      superseded = dup_burst(&prev->v[p], &fr, bf0, start, df) && prev->v[p].snr_db >= snr;
    if (superseded) continue;
    OhfdResult res = { .frame = fr, .tier = tier, .carrier_hz = bf0, .drift_hz_per_min = bdr * 60.0, .start_sec = start,
                       .snr_db = snr, .sync_score = c->score, .stage = stage };
    upsert(&local, &res);
  }
  free(cands);
  for (size_t i = 0; i < local.n; i++) res_push(out, &local.v[i]);
  free(local.v);
}

void ohfd_rx_config_default(OhfdRxConfig *c) {
  memset(c, 0, sizeof *c);
  c->tiers[0] = c->tiers[1] = c->tiers[2] = true;
  c->search_bw_hz = 220.0;
  c->max_drift_hz_per_min = 4.0;
  c->osd_order = 3;
  c->max_candidates = 32;
  c->osd_max_norm_disc = 0.30;
  c->qrm = true;
  c->sic = true;
}

size_t ohfd_decode(const double *re, const double *im, size_t n, const OhfdRxConfig *cfg, OhfdResult **out) {
  *out = NULL;
  if (!n) return 0;
  cx *w = xmalloc(sizeof(cx) * n);
  for (size_t i = 0; i < n; i++) w[i] = cx_mk(re[i], im[i]);
  if (cfg->qrm) preprocess(w, n);
  const int passes = cfg->sic ? 3 : 1;
  Results all = { 0 };
  for (int pass = 0; pass < passes; pass++) {
    bool found = false;
    for (int t = 0; t < 3; t++) {
      if (!cfg->tiers[t]) continue;
      Results hits = { 0 };
      tier_pass(w, n, (OhfdTier)t, cfg, &all, &hits);
      if (!hits.n) continue;
      found = true;
      if (cfg->sic && pass + 1 < passes) {
        for (size_t i = 0; i < hits.n; i++) {
          const OhfdResult *r = &hits.v[i];
          subtract_decoded(w, n, &r->frame, r->tier, r->start_sec * OHFD_FS_HZ, r->carrier_hz, r->drift_hz_per_min / 60.0);
        }
      }
      for (size_t i = 0; i < hits.n; i++) upsert(&all, &hits.v[i]);
      free(hits.v);
    }
    if (!found) break;
  }
  free(w);
  *out = all.v;
  return all.n;
}

/* ── the rolling scan (ohfd.rs's worker loop, on the audio's clock) ───── */

#define RING_SECONDS  130
#define SCAN_INTERVAL 15.0
#define DEDUP_TTL     180.0
#define DEDUP_TOL_HZ  3.0
#define DEDUP_START_S 3.0

typedef struct { char call[24]; uint8_t seq; OhfdTier tier; double hz, t; /* t: the frame's start */ } Seen;

struct OhfdScan {
  double fs, center;
  OhfdDecim *dec;
  double *acc;                       /* audio waiting for a whole second */
  size_t nacc, chunk;
  double *rre, *rim;                 /* the ring, oldest first */
  size_t rn, rcap;
  double t_in;                       /* s of audio in (and skipped): the clock */
  double t_base;                     /* where the decimator's output starts */
  uint64_t nout;                     /* its samples since (sample k ↔ t_base + k/800: zero-phase) */
  double last_scan, last_ms, fixed, t_scanned;
  Seen *seen;
  size_t nseen, capseen;
  uint64_t scans, frames;
  double scan_ms_total;
};

OhfdScan *ohfd_scan_new(double fs_in, double center_hz) {
  OhfdDecim *d = ohfd_decim_new(fs_in, center_hz);
  if (!d) return NULL;
  OhfdScan *s = xcalloc(1, sizeof *s);
  s->fs = fs_in;
  s->center = center_hz;
  s->dec = d;
  s->chunk = (size_t)llround(fs_in);
  s->acc = xmalloc(sizeof(double) * s->chunk);
  s->rcap = (size_t)RING_SECONDS * (size_t)OHFD_FS_HZ;
  s->rre = xmalloc(sizeof(double) * s->rcap);
  s->rim = xmalloc(sizeof(double) * s->rcap);
  return s;
}

void ohfd_scan_free(OhfdScan *s) {
  if (!s) return;
  ohfd_decim_free(s->dec);
  free(s->acc); free(s->rre); free(s->rim); free(s->seen);
  free(s);
}

void ohfd_scan_set_fixed(OhfdScan *s, double interval_s) { s->fixed = interval_s; }
void ohfd_scan_set_load(OhfdScan *s, double scan_ms) { s->last_ms = scan_ms; }

void ohfd_scan_reset(OhfdScan *s, double skip_sec) {
  ohfd_decim_free(s->dec);
  s->dec = ohfd_decim_new(s->fs, s->center);
  s->nacc = 0;                       /* counted in t_in, never decimated: gone with the jump */
  s->t_in += skip_sec;
  s->t_base = s->t_in;
  s->nout = 0;
  s->rn = 0;
}

void ohfd_scan_stats(const OhfdScan *s, uint64_t *scans, double *scan_ms, uint64_t *frames) {
  if (scans) *scans = s->scans;
  if (scan_ms) *scan_ms = s->scan_ms_total;
  if (frames) *frames = s->frames;
}

/* each transmission once: ohfd.rs keys on (call, seq, tier, carrier ± 3 Hz)
 * within 180 s of the first report, so a second transmission with the same seq
 * suppressed by the first came out once that one's 180 s ran out while it was
 * still in the 130-s window. Here the frame's start on the audio's clock tells
 * a rescan (± 3 s) from another transmission; a record is kept while its frame
 * can still be in the window. */
static bool seen_new(OhfdScan *s, const char *call, uint8_t seq, OhfdTier tier, double hz, double start, double now) {
  size_t k = 0;
  for (size_t i = 0; i < s->nseen; i++) if (now - s->seen[i].t < DEDUP_TTL) s->seen[k++] = s->seen[i];
  s->nseen = k;
  for (size_t i = 0; i < s->nseen; i++) {
    const Seen *e = &s->seen[i];
    if (!strcmp(e->call, call) && e->seq == seq && e->tier == tier && fabs(e->hz - hz) <= DEDUP_TOL_HZ &&
        fabs(e->t - start) <= DEDUP_START_S) {
      return false;
    }
  }
  if (s->nseen == s->capseen) { s->capseen = s->capseen ? 2 * s->capseen : 16; s->seen = realloc(s->seen, sizeof(Seen) * s->capseen); if (!s->seen) abort(); }
  Seen *e = &s->seen[s->nseen++];
  snprintf(e->call, sizeof e->call, "%s", call);
  e->seq = seq; e->tier = tier; e->hz = hz; e->t = start;
  return true;
}

/* the audio waiting (n of it) through the decimator into the ring */
static void feed_acc(OhfdScan *s, size_t n) {
  const double *re, *im;
  const size_t nb = ohfd_decim_push(s->dec, s->acc, n, &re, &im);
  s->nacc = 0;
  s->nout += nb;
  if (s->rn + nb > s->rcap) {
    const size_t drop = s->rn + nb - s->rcap < s->rn ? s->rn + nb - s->rcap : s->rn;
    memmove(s->rre, s->rre + drop, sizeof(double) * (s->rn - drop));
    memmove(s->rim, s->rim + drop, sizeof(double) * (s->rn - drop));
    s->rn -= drop;
  }
  const size_t take = nb < s->rcap ? nb : s->rcap;
  memcpy(s->rre + s->rn, re + (nb - take), sizeof(double) * take);
  memcpy(s->rim + s->rn, im + (nb - take), sizeof(double) * take);
  s->rn += take;
}

void ohfd_scan_feed(OhfdScan *s, const float *x, size_t n) {
  for (size_t i = 0; i < n;) {
    size_t k = s->chunk - s->nacc;
    if (k > n - i) k = n - i;
    for (size_t j = 0; j < k; j++) s->acc[s->nacc + j] = (double)x[i + j];
    s->nacc += k;
    s->t_in += (double)k / s->fs;
    i += k;
    if (s->nacc == s->chunk) feed_acc(s, s->chunk);
  }
}

static bool ring_ready(const OhfdScan *s) { return s->rn >= (size_t)ohfd_tier_frame_samples(OHFD_T30) + 800; }

bool ohfd_scan_due(const OhfdScan *s) {
  double cool = SCAN_INTERVAL;
  if (s->fixed > 0) cool = s->fixed;
  else if (s->last_ms > 0 && s->last_ms / 1000.0 * 2.5 > cool) cool = s->last_ms / 1000.0 * 2.5;
  if (cool > 60.0) cool = 60.0;
  return ring_ready(s) && s->t_in - s->last_scan >= cool;
}

size_t ohfd_scan_run(OhfdScan *s, OhfdHeard **out) {
  *out = NULL;
  if (!ring_ready(s)) return 0;
  OhfdRxConfig cfg;
  ohfd_rx_config_default(&cfg);
  cfg.tiers[1] = s->rn >= (size_t)ohfd_tier_frame_samples(OHFD_T60) + 800;
  cfg.tiers[2] = s->rn >= (size_t)ohfd_tier_frame_samples(OHFD_T120) + 800;
  cfg.search_bw_hz = 200.0;
  const double t0 = now_ms();
  OhfdResult *r = NULL;
  const size_t nr = ohfd_decode(s->rre, s->rim, s->rn, &cfg, &r);
  const double ms = now_ms() - t0, now = s->t_in;
  s->last_scan = now;
  s->t_scanned = now;
  s->last_ms = ms;
  s->scans++;
  s->scan_ms_total += ms;
  const double window_start = s->t_base + (double)(s->nout - s->rn) / OHFD_FS_HZ;
  size_t nout = 0, cap = 0;
  for (size_t i = 0; i < nr; i++) {
    char full[24];
    ohfd_full_call(&r[i].frame, full, sizeof full);
    const double hz = s->center + r[i].carrier_hz;
    if (!seen_new(s, full, r[i].frame.seq, r[i].tier, hz, window_start + r[i].start_sec, now)) continue;
    if (nout == cap) { cap = cap ? 2 * cap : 4; *out = realloc(*out, sizeof(OhfdHeard) * cap); if (!*out) abort(); }
    OhfdHeard *h = &(*out)[nout++];
    h->r = r[i];
    h->r.start_sec = window_start + r[i].start_sec;
    h->carrier_hz = hz;
    h->scan_ms = ms;
    s->frames++;
  }
  free(r);
  return nout;
}

size_t ohfd_scan_flush(OhfdScan *s, OhfdHeard **out) {
  *out = NULL;
  if (s->nacc) feed_acc(s, s->nacc);
  if (s->t_in <= s->t_scanned) return 0;
  return ohfd_scan_run(s, out);
}

size_t ohfd_scan_push(OhfdScan *s, const float *x, size_t n, OhfdHeard **out) {
  *out = NULL;
  size_t nout = 0, cap = 0;
  for (size_t i = 0; i < n;) {
    size_t k = s->chunk - s->nacc;
    if (k > n - i) k = n - i;
    ohfd_scan_feed(s, x + i, k);
    i += k;
    if (!s->nacc && ohfd_scan_due(s)) {
      OhfdHeard *h;
      const size_t m = ohfd_scan_run(s, &h);
      if (m) {
        if (nout + m > cap) { cap = nout + m + 4; *out = realloc(*out, sizeof(OhfdHeard) * cap); if (!*out) abort(); }
        memcpy(*out + nout, h, sizeof(OhfdHeard) * m);
        nout += m;
      }
      free(h);
    }
  }
  return nout;
}
