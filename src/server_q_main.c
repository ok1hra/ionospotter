/*
 * ionospotter-server-q — the IonoSpotter Server's query helper
 * (docs/SERVER.md "The comparison"), as ionospotter-dbq is the station's:
 *
 *   ionospotter-server-q --dir DIR --role public [--self-test WHAT]
 *
 * The server never answers a question from its database in its own
 * process: it runs this helper and hands it one request a line on stdin;
 * each answer is one line of JSON on stdout. The helper opens spots.db
 * read-only, then shuts itself in (sandbox.h: Landlock to that file,
 * seccomp, limits) before it reads a request.
 *
 *   VERB key=value …     (≤ 1024 bytes; a value: A-Z a-z 0-9 / * . _ -, ≤ 127:
 *                         eight calls)
 *
 *   INFO                                   the stations kept, since when
 *   COMPARE st=A.B[.C…] hours=N [to band mode]
 *
 * COMPARE (2–8 stations, at most 31 days): the spots of those stations
 * (calling CQ) as events — a call on a band and mode, its frequency within
 * 300 Hz (CW, RTTY) or 50 Hz (digital) of the event's first, no gap of
 * over 2 min — and an event counts for a station only when that station
 * was decoding that band and mode at its first or last minute (the
 * active table); an event two of them could hear at least. Per station:
 * events it could hear, heard, heard alone; per pair: both, each alone,
 * the SNR difference on the events both heard; by band; by UTC hour; the
 * calls (who heard each how often) for the page's map by DXCC; each pair's
 * SNR difference of each call on a band, for the page's map by direction;
 * and each station's uniques: a call on a band in a mode it heard in an event that
 * counts and none of the others heard there in the whole range — not even
 * as a station not calling CQ, nor while the event did not count.
 *
 * Plain C and SQLite — no GLib.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <sqlite3.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "headless/sandbox.h"

#define LINE_MAX_B   1024
#define VAL_MAX      127
#define NPARAM_MAX   16
#define QUERY_MS     4000
#define ANSWER_MAX   (2 << 20)
#define MEM_MB       768
#define ST_MAX       8
#define ROWS_MAX     2000000
#define CALLS_MAX    3000
#define UNIQ_MAX     500          /* a station's uniques listed, those heard most */
#define DIR_MAX      6000         /* a call on a band with a pair's SNR difference, those both heard most … */
#define DIR_BYTES    (900 << 10)  /* … and no more of the answer than this (eight stations: 28 pairs) */
#define GAP_S        120

static sqlite3 *db;
static int64_t deadline_ms;

/* ---- the answer ----------------------------------------------------------------- */

typedef struct { char *s; size_t n, cap; int over; } Buf;

static void b_put(Buf *b, const char *s, size_t n) {
  if (b->over) { return; }
  if (b->n + n + 1 > ANSWER_MAX) { b->over = 1; return; }
  if (b->n + n + 1 > b->cap) {
    size_t c = b->cap ? b->cap * 2 : 4096;
    while (c < b->n + n + 1) { c *= 2; }
    char *x = realloc(b->s, c);
    if (!x) { b->over = 1; return; }
    b->s = x;
    b->cap = c;
  }
  memcpy(b->s + b->n, s, n);
  b->n += n;
  b->s[b->n] = '\0';
}
static void b_str(Buf *b, const char *s) { b_put(b, s, strlen(s)); }
static void b_fmt(Buf *b, const char *fmt, ...) {
  char tmp[256];
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
  va_end(ap);
  if (n > 0) { b_put(b, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1); }
}
static void b_jstr(Buf *b, const char *s) {
  b_put(b, "\"", 1);
  for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
    if (*p == '"' || *p == '\\') { char e[2] = { '\\', (char)*p }; b_put(b, e, 2); }
    else if (*p < 0x20 || *p >= 0x7f) { b_fmt(b, "\\u%04x", *p); }
    else { b_put(b, (const char *)p, 1); }
  }
  b_put(b, "\"", 1);
}
static void answer(Buf *b) {
  if (b->over) { fputs("{\"ok\":false,\"error\":\"the answer is too long — a shorter range\"}\n", stdout); }
  else { fputs(b->s ? b->s : "{}", stdout); fputc('\n', stdout); }
  fflush(stdout);
  free(b->s);
  memset(b, 0, sizeof(*b));
}
static void fail(const char *why) {
  Buf b = { 0 };
  b_str(&b, "{\"ok\":false,\"error\":");
  b_jstr(&b, why);
  b_str(&b, "}");
  answer(&b);
}

/* ---- the request ---------------------------------------------------------------- */

typedef struct { char key[16], val[VAL_MAX + 1]; } Param;
typedef struct { char verb[16]; Param p[NPARAM_MAX]; int n; } Req;

static int parse(char *line, Req *r) {
  memset(r, 0, sizeof(*r));
  char *save = NULL;
  char *tok = strtok_r(line, " ", &save);
  if (!tok || strlen(tok) >= sizeof(r->verb)) { return 0; }
  for (const char *c = tok; *c; c++) { if (*c < 'A' || *c > 'Z') { return 0; } }
  strcpy(r->verb, tok);
  while ((tok = strtok_r(NULL, " ", &save))) {
    char *eq = strchr(tok, '=');
    if (!eq || r->n >= NPARAM_MAX || eq == tok || (size_t)(eq - tok) >= sizeof(r->p[0].key) ||
        strlen(eq + 1) > VAL_MAX) {
      return 0;
    }
    for (const char *c = tok; c < eq; c++) { if ((*c < 'a' || *c > 'z') && *c != '_') { return 0; } }
    for (const char *c = eq + 1; *c; c++) { if (!isalnum((unsigned char)*c) && !strchr("/*._-", *c)) { return 0; } }
    memcpy(r->p[r->n].key, tok, (size_t)(eq - tok));
    strcpy(r->p[r->n].val, eq + 1);
    r->n++;
  }
  return 1;
}
static const char *get(const Req *r, const char *k) {
  for (int i = 0; i < r->n; i++) { if (strcmp(r->p[i].key, k) == 0) { return r->p[i].val; } }
  return NULL;
}
static int get_int(const Req *r, const char *k, int64_t dflt, int64_t lo, int64_t hi, int64_t *out) {
  const char *v = get(r, k);
  if (!v) { *out = dflt; return 1; }
  char *e = NULL;
  const long long x = strtoll(v, &e, 10);
  if (!e || *e || x < lo || x > hi) { return 0; }
  *out = x;
  return 1;
}

static int64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static int progress(void *u) { (void)u; return now_ms() > deadline_ms; }

/* ---- INFO ----------------------------------------------------------------------- */

static void v_info(void) {
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"stations\":[");
  sqlite3_stmt *st = NULL;
  sqlite3_prepare_v2(db, "SELECT call, (SELECT MIN(a) FROM active WHERE st=id), (SELECT MAX(b) FROM active WHERE st=id)"
                         " FROM stations ORDER BY call", -1, &st, NULL);
  int n = 0;
  while (st && sqlite3_step(st) == SQLITE_ROW && n < 2000) {
    b_str(&b, n++ ? ",{\"call\":" : "{\"call\":");
    b_jstr(&b, (const char *)sqlite3_column_text(st, 0));
    b_fmt(&b, ",\"first\":%lld,\"last\":%lld}", (long long)sqlite3_column_int64(st, 1) * 60,
          (long long)sqlite3_column_int64(st, 2) * 60);
  }
  sqlite3_finalize(st);
  b_str(&b, "]}");
  answer(&b);
}

/* ---- COMPARE -------------------------------------------------------------------- */

static const char *const BANDS[] = { "2200m", "630m", "160m", "80m", "60m", "40m", "30m", "20m", "17m",
                                     "15m", "12m", "10m", "6m" };
static const char *const MODES[] = { "CW", "RTTY", "FT8", "FT4", "JS8", "JTTY", "WSPR", "OHF" };
#define NB ((int)(sizeof(BANDS) / sizeof(BANDS[0])))
#define NM ((int)(sizeof(MODES) / sizeof(MODES[0])))

static int idx(const char *const *list, int n, const char *v) {
  for (int i = 0; v && i < n; i++) { if (strcmp(list[i], v) == 0) { return i; } }
  return -1;
}

typedef struct { int64_t a, b; } Iv;
typedef struct { Iv *v; int n, cap; } Ivs;
static Ivs act[ST_MAX][NB][NM];

static int active_at(int s, int b, int m, int64_t minute) {
  const Ivs *x = &act[s][b][m];
  int lo = 0, hi = x->n - 1;                    /* sorted by a, not overlapping */
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (x->v[mid].b < minute) { lo = mid + 1; }
    else if (x->v[mid].a > minute) { hi = mid - 1; }
    else { return 1; }
  }
  return 0;
}

typedef struct {
  int ns;
  int64_t elig[ST_MAX], heard[ST_MAX], alone[ST_MAX];
  int64_t pboth[ST_MAX][ST_MAX], ponly[ST_MAX][ST_MAX];   /* [i][j]: i heard, j not */
  int64_t dsnr[ST_MAX][ST_MAX][31];
  int64_t band_e[NB][ST_MAX], band_h[NB][ST_MAX];
  int64_t hour_e[24][ST_MAX], hour_h[24][ST_MAX];
  int64_t events;
} Agg;

typedef struct { char call[16]; int32_t ev; int32_t h[ST_MAX]; } CallRow;

typedef struct {
  char call[16];
  int b, m;
  double hz;
  int64_t t0, t1;
  int got[ST_MAX];
  double snr[ST_MAX];
  int on;
} Ev;

static Agg agg;
static CallRow *calls;
static int ncalls, capcalls;
static CallRow cur_call;

static void call_flush(void) {
  if (!cur_call.call[0] || !cur_call.ev) { cur_call.call[0] = '\0'; return; }
  if (ncalls == capcalls) {
    capcalls = capcalls ? capcalls * 2 : 1024;
    CallRow *x = realloc(calls, (size_t)capcalls * sizeof(CallRow));
    if (!x) { return; }
    calls = x;
  }
  calls[ncalls++] = cur_call;
  memset(&cur_call, 0, sizeof(cur_call));
}

/* The uniques. A group = a call on a band in a mode; the rows come sorted by
 * it, so a call's groups are all here before any is judged. */
typedef struct {
  int b, m;
  unsigned seen;                                 /* who spotted it there at all (CQ or not) */
  int n[ST_MAX];                                 /* the counted events each heard it in     */
  double hz[ST_MAX], snr[ST_MAX];                /* the newest one's; the strongest         */
  int64_t t[ST_MAX];
} Grp;
typedef struct { char call[16]; int8_t b, m, other; int32_t n; double hz, snr; int64_t t; } Uniq;
static Grp grp[NB * NM];
static int ngrp;
static char grp_call[16];
static struct { Uniq *v; int n, cap; int64_t calls; int64_t band[NB]; } uq[ST_MAX];

/* The SNR difference by direction (Dan, 2026-12-27): of a call on a band the
 * mean over the events both stations of a pair heard; the page knows where
 * the call is. The rows come sorted by the call and the band. */
#define PAIRS (ST_MAX * (ST_MAX - 1) / 2)
typedef struct { float mean; int32_t n; uint8_t p; } DirP;
typedef struct { char call[16]; int32_t n; int at; uint8_t b, k; } DirRow;   /* k of dirp from at */
static struct { char call[16]; int b, any; int32_t n[PAIRS]; double sum[PAIRS]; } dir_now;
static DirRow *dirs;
static DirP *dirp;
static int ndir, capdir, ndirp, capdirp;

static void dir_flush(void) {
  if (!dir_now.any) { return; }
  if (ndir == capdir) {
    const int c = capdir ? capdir * 2 : 1024;
    DirRow *x = realloc(dirs, (size_t)c * sizeof(DirRow));
    if (!x) { dir_now.any = 0; return; }
    dirs = x;
    capdir = c;
  }
  if (ndirp + PAIRS > capdirp) {
    const int c = capdirp ? capdirp * 2 : 4096;
    DirP *x = realloc(dirp, (size_t)c * sizeof(DirP));
    if (!x) { dir_now.any = 0; return; }
    dirp = x;
    capdirp = c;
  }
  DirRow *r = &dirs[ndir++];
  *r = (DirRow){ .at = ndirp, .b = (uint8_t)dir_now.b };
  memcpy(r->call, dir_now.call, sizeof(r->call));
  for (int p = 0; p < PAIRS; p++) {
    if (!dir_now.n[p]) { continue; }
    dirp[ndirp++] = (DirP){ .p = (uint8_t)p, .n = dir_now.n[p], .mean = (float)(dir_now.sum[p] / dir_now.n[p]) };
    r->n += dir_now.n[p];
    r->k++;
  }
  memset(&dir_now, 0, sizeof(dir_now));
}
static void dir_add(const char *call, int b, int p, double d) {
  if (dir_now.any && (dir_now.b != b || strcmp(dir_now.call, call) != 0)) { dir_flush(); }
  if (!dir_now.any) {
    memset(&dir_now, 0, sizeof(dir_now));
    snprintf(dir_now.call, sizeof(dir_now.call), "%s", call);
    dir_now.b = b;
    dir_now.any = 1;
  }
  dir_now.n[p]++;
  dir_now.sum[p] += d;
}
static int dir_most(const void *a, const void *b) {
  const DirRow *x = a, *y = b;
  if (x->n != y->n) { return (y->n > x->n) - (y->n < x->n); }
  const int c = strcmp(x->call, y->call);
  return c ? c : (x->b > y->b) - (x->b < y->b);
}
/* the pair a < b, as the answer's "pairs" are numbered */
static int pair_no(int a, int b, int ns) { return a * ns - a * (a + 1) / 2 + b - a - 1; }

static void uniq_flush(void) {
  unsigned all = 0, own = 0;
  for (int i = 0; i < ngrp; i++) { all |= grp[i].seen; }
  for (int i = 0; i < ngrp; i++) {
    const Grp *g = &grp[i];
    if (!g->seen || (g->seen & (g->seen - 1))) { continue; }        /* two of them at least */
    const int s = __builtin_ctz(g->seen);
    if (!g->n[s]) { continue; }                  /* no other one was decoding there then */
    if (uq[s].n == uq[s].cap) {
      const int c = uq[s].cap ? uq[s].cap * 2 : 256;
      Uniq *x = realloc(uq[s].v, (size_t)c * sizeof(Uniq));
      if (!x) { continue; }
      uq[s].v = x;
      uq[s].cap = c;
    }
    Uniq *u = &uq[s].v[uq[s].n++];
    *u = (Uniq){ .b = (int8_t)g->b, .m = (int8_t)g->m, .other = (all & ~(1u << s)) != 0, .n = g->n[s],
                 .hz = g->hz[s], .snr = g->snr[s], .t = g->t[s] };
    memcpy(u->call, grp_call, sizeof(u->call));
    uq[s].band[g->b]++;
    if (!u->other) { own |= 1u << s; }
  }
  if (own) { uq[__builtin_ctz(own)].calls++; }   /* none of the others heard it anywhere */
  ngrp = 0;
}

static void grp_new(const char *call, int b, int m) {
  if (ngrp && strcmp(grp_call, call) != 0) { uniq_flush(); }
  if (ngrp == NB * NM) { return; }               /* cannot be: sorted */
  memcpy(grp_call, call, sizeof(grp_call));
  grp[ngrp++] = (Grp){ .b = b, .m = m };
}

/* those heard most first: one heard again and again is no misread call */
static int by_n(const void *a, const void *b) {
  const Uniq *x = a, *y = b;
  if (x->n != y->n) { return (y->n > x->n) - (y->n < x->n); }
  const double p = isfinite(x->snr) ? x->snr : -99, q = isfinite(y->snr) ? y->snr : -99;
  if (p != q) { return (q > p) - (q < p); }
  return strcmp(x->call, y->call);
}

static void ev_close(Ev *e) {
  if (!e->on) { return; }
  e->on = 0;
  int el[ST_MAX], ne = 0;
  const int64_t m0 = e->t0 / 60, m1 = e->t1 / 60;
  for (int s = 0; s < agg.ns; s++) {
    el[s] = active_at(s, e->b, e->m, m0) || active_at(s, e->b, e->m, m1);
    ne += el[s];
  }
  if (ne < 2) { return; }
  agg.events++;
  if (strcmp(cur_call.call, e->call) != 0) {
    call_flush();
    memcpy(cur_call.call, e->call, sizeof(cur_call.call));
  }
  cur_call.ev++;
  int nh = 0, who = -1;
  for (int s = 0; s < agg.ns; s++) {
    if (el[s] && e->got[s]) { nh++; who = s; }
  }
  const int hour = (int)((e->t0 % 86400) / 3600);
  for (int s = 0; s < agg.ns; s++) {
    if (!el[s]) { continue; }
    agg.elig[s]++;
    agg.band_e[e->b][s]++;
    agg.hour_e[hour][s]++;
    if (e->got[s]) {
      agg.heard[s]++;
      agg.band_h[e->b][s]++;
      agg.hour_h[hour][s]++;
      cur_call.h[s]++;
      if (nh == 1 && who == s) { agg.alone[s]++; }
      if (ngrp) {                                /* the event is of the group open now */
        Grp *g = &grp[ngrp - 1];
        g->n[s]++;
        g->hz[s] = e->hz;
        g->t[s] = e->t1;
        if (isfinite(e->snr[s]) && (g->n[s] == 1 || !isfinite(g->snr[s]) || e->snr[s] > g->snr[s])) { g->snr[s] = e->snr[s]; }
        else if (g->n[s] == 1) { g->snr[s] = NAN; }
      }
    }
    for (int t = 0; t < agg.ns; t++) {
      if (t == s || !el[t]) { continue; }
      if (e->got[s] && e->got[t]) {
        agg.pboth[s][t]++;
        if (isfinite(e->snr[s]) && isfinite(e->snr[t])) {
          int k = (int)lround((e->snr[s] - e->snr[t]) / 2.0) + 15;
          k = k < 0 ? 0 : k > 30 ? 30 : k;
          agg.dsnr[s][t][k]++;
          if (s < t) { dir_add(e->call, e->b, pair_no(s, t, agg.ns), e->snr[s] - e->snr[t]); }
        }
      } else if (e->got[s]) {
        agg.ponly[s][t]++;
      }
    }
  }
}

static int by_ev(const void *a, const void *b) {
  const CallRow *x = a, *y = b;
  if (x->ev != y->ev) { return (y->ev > x->ev) - (y->ev < x->ev); }
  return strcmp(x->call, y->call);
}

/* The range's spots, sorted here and not by SQLite: twice as fast (its sorter
 * compares the texts), so those not calling CQ — only the uniques ask for
 * them — cost no time. The key: the call's number, the band, the mode, the
 * second in the range. */
typedef struct { uint64_t key; double hz, snr; uint8_t s, nocq; } Row;
#define T_BITS  22                               /* 744 h = 2.7 M s */
#define M_BITS  3
#define B_BITS  4
#define C_BITS  22
_Static_assert(NM <= 1 << M_BITS && NB <= 1 << B_BITS && 744 * 3600 < 1 << T_BITS, "a row's key");
_Static_assert(2 * ROWS_MAX < 1 << C_BITS, "a call's number");
static Row *row_v, *row_w;
static int nrow, caprow;
static char (*name_v)[16];                       /* a call's number → the call */
static int nname, capname;
static int32_t *name_h;                          /* hash → number + 1, open addressing */
static uint32_t caphash;

static uint32_t name_hash(const char *s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) { h = (h ^ (unsigned char)*s) * 16777619u; }
  return h;
}
static void name_put(int i) {
  uint32_t h = name_hash(name_v[i]) & (caphash - 1);
  while (name_h[h]) { h = (h + 1) & (caphash - 1); }
  name_h[h] = i + 1;
}
/* a call's number; −1: no memory */
static int name_no(const char *call) {
  if (2 * (uint32_t)(nname + 1) > caphash) {
    const uint32_t c = caphash ? caphash * 2 : 1 << 16;
    int32_t *x = calloc(c, sizeof(*x));
    if (!x) { return -1; }
    free(name_h);
    name_h = x;
    caphash = c;
    for (int i = 0; i < nname; i++) { name_put(i); }
  }
  for (uint32_t h = name_hash(call) & (caphash - 1); name_h[h]; h = (h + 1) & (caphash - 1)) {
    if (strcmp(name_v[name_h[h] - 1], call) == 0) { return name_h[h] - 1; }
  }
  if (nname == capname) {
    const int c = capname ? capname * 2 : 1 << 15;
    char (*x)[16] = realloc(name_v, (size_t)c * sizeof(*x));
    if (!x) { return -1; }
    name_v = x;
    capname = c;
  }
  snprintf(name_v[nname], sizeof(name_v[0]), "%s", call);
  name_put(nname);
  return nname++;
}
static int row_add(Row r) {
  if (nrow == caprow) {
    const int c = caprow ? caprow * 2 : 1 << 16;
    Row *x = realloc(row_v, (size_t)c * sizeof(Row));
    if (!x) { return 0; }
    row_v = x;
    caprow = c;
  }
  row_v[nrow++] = r;
  return 1;
}
/* by the key, 11 bits at a time from the lowest; rows of one key stay as they were read */
static int rows_sort(void) {
  if (!nrow) { return 1; }
  row_w = malloc((size_t)nrow * sizeof(Row));
  if (!row_w) { return 0; }
  for (int sh = 0; sh < T_BITS + M_BITS + B_BITS + C_BITS; sh += 11) {
    static uint32_t at[2048];
    memset(at, 0, sizeof(at));
    for (int i = 0; i < nrow; i++) { at[(row_v[i].key >> sh) & 2047]++; }
    if (at[(row_v[0].key >> sh) & 2047] == (uint32_t)nrow) { continue; }      /* all alike */
    for (uint32_t k = 0, n = 0; k < 2048; k++) { const uint32_t c = at[k]; at[k] = n; n += c; }
    for (int i = 0; i < nrow; i++) { row_w[at[(row_v[i].key >> sh) & 2047]++] = row_v[i]; }
    Row *x = row_v; row_v = row_w; row_w = x;
  }
  caprow = nrow;                                 /* either of the two may be the kept one */
  free(row_w);
  row_w = NULL;
  return 1;
}
/* the next question starts without this one's memory */
static void rows_free(void) {
  free(row_v); free(name_v); free(name_h);
  row_v = NULL; name_v = NULL; name_h = NULL;
  nrow = caprow = nname = capname = 0;
  caphash = 0;
}

static void v_compare(const Req *r) {
  const char *stl = get(r, "st");
  int64_t hours = 0, to = 0;
  if (!stl || !get_int(r, "hours", 24, 1, 744, &hours) ||
      !get_int(r, "to", (int64_t)time(NULL), 0, INT64_C(4102444800), &to)) {
    fail("st=A.B hours=1..744 [to band mode]");
    return;
  }
  const char *band = get(r, "band"), *mode = get(r, "mode");
  const int fb = band ? idx(BANDS, NB, band) : -1, fm = mode ? idx(MODES, NM, mode) : -1;
  if ((band && fb < 0) || (mode && fm < 0)) { fail("no such band or mode"); return; }
  /* the stations */
  char names[ST_MAX][16];
  int64_t ids[ST_MAX];
  int ns = 0;
  char tmp[VAL_MAX + 1];
  strcpy(tmp, stl);
  char *save = NULL;
  for (char *t = strtok_r(tmp, ".", &save); t; t = strtok_r(NULL, ".", &save)) {
    if (ns == ST_MAX || strlen(t) >= sizeof(names[0])) { fail("2 to 8 stations"); return; }
    sqlite3_stmt *st = NULL;
    sqlite3_prepare_v2(db, "SELECT id FROM stations WHERE call=?1", -1, &st, NULL);
    sqlite3_bind_text(st, 1, t, -1, SQLITE_STATIC);
    if (sqlite3_step(st) != SQLITE_ROW) {
      sqlite3_finalize(st);
      Buf b = { 0 };
      b_str(&b, "{\"ok\":false,\"error\":");
      char w[80];
      snprintf(w, sizeof(w), "%s: no spots kept from this station", t);
      b_jstr(&b, w);
      b_str(&b, "}");
      answer(&b);
      return;
    }
    ids[ns] = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    for (int k = 0; k < ns; k++) { if (ids[k] == ids[ns]) { fail("a station twice"); return; } }
    strcpy(names[ns++], t);
  }
  if (ns < 2) { fail("2 to 8 stations"); return; }
  const int64_t from = to - hours * 3600;
  memset(&agg, 0, sizeof(agg));
  agg.ns = ns;
  for (int s = 0; s < ST_MAX; s++)
    for (int b = 0; b < NB; b++)
      for (int m = 0; m < NM; m++) { free(act[s][b][m].v); act[s][b][m] = (Ivs){ 0 }; }
  /* when each decoded what */
  sqlite3_stmt *st = NULL;
  sqlite3_prepare_v2(db, "SELECT band, mode, a, b FROM active WHERE st=?1 AND b>=?2 AND a<=?3 ORDER BY a", -1, &st, NULL);
  for (int s = 0; s < ns; s++) {
    sqlite3_reset(st);
    sqlite3_bind_int64(st, 1, ids[s]);
    sqlite3_bind_int64(st, 2, from / 60);
    sqlite3_bind_int64(st, 3, to / 60);
    while (sqlite3_step(st) == SQLITE_ROW) {
      const int b = idx(BANDS, NB, (const char *)sqlite3_column_text(st, 0));
      const int m = idx(MODES, NM, (const char *)sqlite3_column_text(st, 1));
      if (b < 0 || m < 0) { continue; }
      Ivs *x = &act[s][b][m];
      const int64_t a = sqlite3_column_int64(st, 2), e = sqlite3_column_int64(st, 3);
      if (x->n && a <= x->v[x->n - 1].b) {            /* touching: one interval */
        if (e > x->v[x->n - 1].b) { x->v[x->n - 1].b = e; }
        continue;
      }
      if (x->n == x->cap) {
        x->cap = x->cap ? x->cap * 2 : 64;
        Iv *v = realloc(x->v, (size_t)x->cap * sizeof(Iv));
        if (!v) { sqlite3_finalize(st); fail("out of memory"); return; }
        x->v = v;
      }
      x->v[x->n++] = (Iv){ a, e };
    }
  }
  sqlite3_finalize(st);
  /* the spots, as events */
  char sql[512];
  snprintf(sql, sizeof(sql),
           "SELECT t, st, call, band, mode, hz, snr, nocq FROM spots WHERE t BETWEEN ?1 AND ?2"
           " AND st IN (?3,?4,?5,?6,?7,?8,?9,?10)%s%s",
           band ? " AND band=?11" : "", mode ? " AND mode=?12" : "");
  if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) { fail(sqlite3_errmsg(db)); return; }
  sqlite3_bind_int64(st, 1, from);
  sqlite3_bind_int64(st, 2, to);
  for (int s = 0; s < ST_MAX; s++) { sqlite3_bind_int64(st, 3 + s, s < ns ? ids[s] : -1); }
  if (band) { sqlite3_bind_text(st, 11, band, -1, SQLITE_STATIC); }
  if (mode) { sqlite3_bind_text(st, 12, mode, -1, SQLITE_STATIC); }
  int64_t rows = 0;                              /* those calling CQ */
  int rc;
  rows_free();
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    const int64_t t = sqlite3_column_int64(st, 0), sid = sqlite3_column_int64(st, 1);
    const char *call = (const char *)sqlite3_column_text(st, 2);
    const int b = idx(BANDS, NB, (const char *)sqlite3_column_text(st, 3));
    const int m = idx(MODES, NM, (const char *)sqlite3_column_text(st, 4));
    const int nocq = sqlite3_column_int(st, 7) != 0;
    if (!nocq) { rows++; }
    if (rows > ROWS_MAX || nrow >= 2 * ROWS_MAX) {
      sqlite3_finalize(st);
      rows_free();
      fail("too many spots — a shorter range, a band or a mode");
      return;
    }
    int s = -1;
    for (int k = 0; k < ns; k++) { if (ids[k] == sid) { s = k; } }
    if (s < 0 || b < 0 || m < 0 || !call || strlen(call) >= sizeof(name_v[0])) { continue; }
    const int c = name_no(call);
    const Row r = { .key = ((((uint64_t)c << B_BITS | (uint64_t)b) << M_BITS | (uint64_t)m) << T_BITS) | (uint64_t)(t - from),
                    .hz = sqlite3_column_double(st, 5),
                    .snr = sqlite3_column_type(st, 6) == SQLITE_NULL ? NAN : sqlite3_column_double(st, 6),
                    .s = (uint8_t)s, .nocq = (uint8_t)nocq };
    if (c < 0 || !row_add(r)) { sqlite3_finalize(st); rows_free(); fail("out of memory"); return; }
  }
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) {
    rows_free();
    fail(rc == SQLITE_INTERRUPT ? "it took too long — a shorter range" : sqlite3_errmsg(db));
    return;
  }
  if (!rows_sort()) { rows_free(); fail("out of memory"); return; }
  Ev e = { 0 };
  ncalls = 0;
  memset(&cur_call, 0, sizeof(cur_call));
  ngrp = 0;
  ndir = ndirp = 0;
  memset(&dir_now, 0, sizeof(dir_now));
  for (int s = 0; s < ST_MAX; s++) { uq[s].n = 0; uq[s].calls = 0; memset(uq[s].band, 0, sizeof(uq[s].band)); }
  for (int i = 0; i < nrow; i++) {
    const Row *r = &row_v[i];
    const int64_t t = from + (int64_t)(r->key & ((1u << T_BITS) - 1));
    const int s = r->s, m = (int)(r->key >> T_BITS) & ((1 << M_BITS) - 1);
    const int b = (int)(r->key >> (T_BITS + M_BITS)) & ((1 << B_BITS) - 1);
    const char *call = name_v[r->key >> (T_BITS + M_BITS + B_BITS)];
    if (!i || r->key >> T_BITS != r[-1].key >> T_BITS) {     /* another call, band or mode */
      ev_close(&e);
      grp_new(call, b, m);
    }
    grp[ngrp - 1].seen |= 1u << s;
    if (r->nocq) { continue; }                   /* heard, but no event: only no other one's unique */
    const double tol = m <= 1 ? 300.0 : 50.0;
    if (!e.on || fabs(r->hz - e.hz) > tol || t - e.t1 > GAP_S) {
      /* (sorted by time: a gap or a frequency step starts another) */
      ev_close(&e);
      memset(&e, 0, sizeof(e));
      strcpy(e.call, call);
      e.b = b;
      e.m = m;
      e.hz = r->hz;
      e.t0 = e.t1 = t;
      for (int k = 0; k < ST_MAX; k++) { e.snr[k] = NAN; }
      e.on = 1;
    }
    e.t1 = t;
    e.got[s] = 1;
    if (isfinite(r->snr) && (!isfinite(e.snr[s]) || r->snr > e.snr[s])) { e.snr[s] = r->snr; }
  }
  ev_close(&e);
  call_flush();
  uniq_flush();
  dir_flush();
  rows_free();
  qsort(dirs, (size_t)ndir, sizeof(DirRow), dir_most);
  for (int s = 0; s < ns; s++) { if (uq[s].n) { qsort(uq[s].v, (size_t)uq[s].n, sizeof(Uniq), by_n); } }
  qsort(calls, (size_t)ncalls, sizeof(CallRow), by_ev);
  /* the answer */
  Buf o = { 0 };
  b_fmt(&o, "{\"ok\":true,\"from\":%lld,\"to\":%lld,\"rows\":%lld,\"events\":%lld,\"stations\":[",
        (long long)from, (long long)to, (long long)rows, (long long)agg.events);
  for (int s = 0; s < ns; s++) {
    b_str(&o, s ? "," : "");
    b_str(&o, "{\"call\":");
    b_jstr(&o, names[s]);
    b_fmt(&o, ",\"could\":%lld,\"heard\":%lld,\"alone\":%lld}", (long long)agg.elig[s], (long long)agg.heard[s],
          (long long)agg.alone[s]);
  }
  b_str(&o, "],\"pairs\":[");
  int np = 0;
  for (int i = 0; i < ns; i++) {
    for (int j = i + 1; j < ns; j++) {
      b_fmt(&o, "%s{\"a\":%d,\"b\":%d,\"both\":%lld,\"a_only\":%lld,\"b_only\":%lld,\"dsnr\":[", np++ ? "," : "", i, j,
            (long long)agg.pboth[i][j], (long long)agg.ponly[i][j], (long long)agg.ponly[j][i]);
      for (int k = 0; k < 31; k++) { b_fmt(&o, "%s%lld", k ? "," : "", (long long)agg.dsnr[i][j][k]); }
      b_str(&o, "]}");
    }
  }
  b_str(&o, "],\"bands\":[");
  int nb = 0;
  for (int b = 0; b < NB; b++) {
    int64_t any = 0;
    for (int s = 0; s < ns; s++) { any += agg.band_e[b][s]; }
    if (!any) { continue; }
    b_fmt(&o, "%s{\"band\":\"%s\",\"could\":[", nb++ ? "," : "", BANDS[b]);
    for (int s = 0; s < ns; s++) { b_fmt(&o, "%s%lld", s ? "," : "", (long long)agg.band_e[b][s]); }
    b_str(&o, "],\"heard\":[");
    for (int s = 0; s < ns; s++) { b_fmt(&o, "%s%lld", s ? "," : "", (long long)agg.band_h[b][s]); }
    b_str(&o, "]}");
  }
  b_str(&o, "],\"hours\":[");
  for (int h = 0; h < 24; h++) {
    b_str(&o, h ? ",{\"could\":[" : "{\"could\":[");
    for (int s = 0; s < ns; s++) { b_fmt(&o, "%s%lld", s ? "," : "", (long long)agg.hour_e[h][s]); }
    b_str(&o, "],\"heard\":[");
    for (int s = 0; s < ns; s++) { b_fmt(&o, "%s%lld", s ? "," : "", (long long)agg.hour_h[h][s]); }
    b_str(&o, "]}");
  }
  b_str(&o, "],\"calls\":[");
  for (int i = 0; i < ncalls && i < CALLS_MAX; i++) {
    b_str(&o, i ? ",[" : "[");
    b_jstr(&o, calls[i].call);
    b_fmt(&o, ",%d", calls[i].ev);
    for (int s = 0; s < ns; s++) { b_fmt(&o, ",%d", calls[i].h[s]); }
    b_str(&o, "]");
  }
  /* [call, band, then a pair's number, its events and the mean difference a − b, each pair that has any] */
  b_fmt(&o, "],\"calls_total\":%d,\"dir_total\":%d,\"dir\":[", ncalls, ndir);
  const size_t dir_from = o.n;
  for (int i = 0; i < ndir && i < DIR_MAX && o.n - dir_from < DIR_BYTES; i++) {
    b_str(&o, i ? ",[" : "[");
    b_jstr(&o, dirs[i].call);
    b_fmt(&o, ",\"%s\"", BANDS[dirs[i].b]);
    for (int k = 0; k < dirs[i].k; k++) {
      const DirP *p = &dirp[dirs[i].at + k];
      b_fmt(&o, ",%d,%d,%.1f", p->p, p->n, (double)p->mean);
    }
    b_str(&o, "]");
  }
  b_str(&o, "],\"uniq\":[");
  for (int s = 0; s < ns; s++) {
    b_fmt(&o, "%s{\"n\":%d,\"calls\":%lld,\"bands\":[", s ? "," : "", uq[s].n, (long long)uq[s].calls);
    int k = 0;
    for (int b = 0; b < NB; b++) {
      if (uq[s].band[b]) { b_fmt(&o, "%s[\"%s\",%lld]", k++ ? "," : "", BANDS[b], (long long)uq[s].band[b]); }
    }
    b_str(&o, "],\"rows\":[");
    for (int i = 0; i < uq[s].n && i < UNIQ_MAX; i++) {
      const Uniq *u = &uq[s].v[i];
      b_str(&o, i ? ",[" : "[");
      b_jstr(&o, u->call);
      b_fmt(&o, ",\"%s\",\"%s\",%.1f,", BANDS[u->b], MODES[u->m], u->hz / 1000.0);
      if (isfinite(u->snr)) { b_fmt(&o, "%.0f", u->snr); } else { b_str(&o, "null"); }
      b_fmt(&o, ",%d,%lld,%d]", u->n, (long long)u->t, u->other);
    }
    b_str(&o, "]}");
  }
  b_str(&o, "]}");
  answer(&o);
}

/* ---- the walls ------------------------------------------------------------------ */

static int open_db(const char *dir) {
  char uri[PATH_MAX + 32];
  snprintf(uri, sizeof(uri), "file:%s/spots.db?mode=ro", dir);
  if (sqlite3_open_v2(uri, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX, NULL) != SQLITE_OK) {
    fprintf(stderr, "server-q: %s: %s\n", uri, db ? sqlite3_errmsg(db) : "out of memory");
    return 0;
  }
  sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, NULL);
  sqlite3_db_config(db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, NULL);
  sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0, NULL);
  sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_TRIGGER, 0, NULL);
  sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_VIEW, 0, NULL);
  sqlite3_busy_timeout(db, 1000);
  sqlite3_exec(db, "PRAGMA query_only=1; PRAGMA temp_store=MEMORY; PRAGMA cache_size=-32000;", NULL, NULL, NULL);
  sqlite3_limit(db, SQLITE_LIMIT_LENGTH, 4 << 20);
  sqlite3_limit(db, SQLITE_LIMIT_SQL_LENGTH, 4096);
  sqlite3_limit(db, SQLITE_LIMIT_ATTACHED, 0);
  sqlite3_limit(db, SQLITE_LIMIT_VARIABLE_NUMBER, 16);
  sqlite3_progress_handler(db, 1000, progress, NULL);
  return 1;
}

static int sandbox(const char *dir) {
  static char paths[3][PATH_MAX];
  const char *rd[4] = { 0 }, *wr[2] = { 0 };
  int nr = 0;
  snprintf(paths[0], PATH_MAX, "%s/spots.db", dir);
  snprintf(paths[1], PATH_MAX, "%s/spots.db-wal", dir);
  snprintf(paths[2], PATH_MAX, "%s/spots.db-shm", dir);
  rd[nr++] = paths[0];
  if (access(paths[1], F_OK) == 0) { rd[nr++] = paths[1]; }
  if (access(paths[2], F_OK) == 0) { wr[0] = paths[2]; }
  rd[nr++] = "/dev/urandom";
  SkimSandboxResult res;
  const int rc = skim_sandbox_enter(rd, wr, MEM_MB, &res);
  fprintf(stderr, "server-q: sandbox: limits %s, Landlock %s (ABI %d), seccomp %s\n", res.limits > 0 ? "on" : "FAILED",
          res.landlock > 0 ? "on" : res.landlock == 0 ? "not in this kernel" : "FAILED", res.landlock_abi,
          res.seccomp > 0 ? "on" : res.seccomp == 0 ? "not on this architecture" : "FAILED");
  return rc == 0;
}

static int self_test(const char *what, const char *dir) {
  if (strcmp(what, "socket") == 0) { (void)socket(AF_INET, SOCK_STREAM, 0); return 0; }   /* seccomp kills */
  if (strcmp(what, "exec") == 0) { execl("/bin/true", "true", (char *)NULL); return 0; }
  if (strcmp(what, "files") == 0) {
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/clients.tsv", dir);
    FILE *a = fopen(p, "r"), *b = fopen("/etc/passwd", "r");
    printf("clients.tsv %s, /etc/passwd %s\n", a ? "OPEN" : "refused", b ? "OPEN" : "refused");
    return a || b ? 1 : 0;
  }
  return 2;
}

int main(int argc, char **argv) {
  const char *dir = NULL, *role = NULL, *test = NULL;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (strcmp(argv[i], "--dir") == 0) { dir = argv[i + 1]; }
    else if (strcmp(argv[i], "--role") == 0) { role = argv[i + 1]; }
    else if (strcmp(argv[i], "--self-test") == 0) { test = argv[i + 1]; }
  }
  if (!dir || !role || strcmp(role, "public") != 0 || strchr(dir, '\'') || dir[0] != '/' ||
      strlen(dir) > PATH_MAX - 64) {
    fprintf(stderr, "usage: ionospotter-server-q --dir /ABSOLUTE/DIR --role public\n");
    return 2;
  }
  if (!open_db(dir)) { return 3; }
  if (!sandbox(dir)) { fprintf(stderr, "server-q: the sandbox failed — not answering\n"); return 4; }
  if (test) { return self_test(test, dir); }
  char line[LINE_MAX_B + 2];
  while (fgets(line, sizeof(line), stdin)) {
    const size_t n = strlen(line);
    if (n && line[n - 1] != '\n' && !feof(stdin)) {
      int c;
      while ((c = getchar()) != EOF && c != '\n') { }
      fail("the request is too long");
      continue;
    }
    line[strcspn(line, "\r\n")] = '\0';
    Req r;
    if (!parse(line, &r)) { fail("not a request"); continue; }
    deadline_ms = now_ms() + QUERY_MS;
    if (strcmp(r.verb, "INFO") == 0) { v_info(); }
    else if (strcmp(r.verb, "COMPARE") == 0) { v_compare(&r); }
    else if (strcmp(r.verb, "PING") == 0) { fputs("{\"ok\":true}\n", stdout); fflush(stdout); }
    else { fail("no such request"); }
  }
  sqlite3_close(db);
  return 0;
}
