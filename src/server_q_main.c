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
 *   VERB key=value …     (≤ 1024 bytes; a value: A-Z a-z 0-9 / * . _ -, ≤ 40)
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
 * the SNR difference on the events both heard; by band; by UTC hour; and
 * the calls (who heard each how often) for the page's map by DXCC.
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
#define VAL_MAX      40
#define NPARAM_MAX   16
#define QUERY_MS     4000
#define ANSWER_MAX   (2 << 20)
#define MEM_MB       768
#define ST_MAX       8
#define ROWS_MAX     2000000
#define CALLS_MAX    3000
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
    }
    for (int t = 0; t < agg.ns; t++) {
      if (t == s || !el[t]) { continue; }
      if (e->got[s] && e->got[t]) {
        agg.pboth[s][t]++;
        if (isfinite(e->snr[s]) && isfinite(e->snr[t])) {
          int k = (int)lround((e->snr[s] - e->snr[t]) / 2.0) + 15;
          k = k < 0 ? 0 : k > 30 ? 30 : k;
          agg.dsnr[s][t][k]++;
        }
      } else if (e->got[s]) {
        agg.ponly[s][t]++;
      }
    }
  }
}

static int by_ev(const void *a, const void *b) {
  const CallRow *x = a, *y = b;
  return (y->ev > x->ev) - (y->ev < x->ev);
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
           "SELECT t, st, call, band, mode, hz, snr FROM spots WHERE t BETWEEN ?1 AND ?2 AND nocq=0"
           " AND st IN (?3,?4,?5,?6,?7,?8,?9,?10)%s%s ORDER BY call, band, mode, t",
           band ? " AND band=?11" : "", mode ? " AND mode=?12" : "");
  if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) { fail(sqlite3_errmsg(db)); return; }
  sqlite3_bind_int64(st, 1, from);
  sqlite3_bind_int64(st, 2, to);
  for (int s = 0; s < ST_MAX; s++) { sqlite3_bind_int64(st, 3 + s, s < ns ? ids[s] : -1); }
  if (band) { sqlite3_bind_text(st, 11, band, -1, SQLITE_STATIC); }
  if (mode) { sqlite3_bind_text(st, 12, mode, -1, SQLITE_STATIC); }
  Ev e = { 0 };
  int64_t rows = 0;
  ncalls = 0;
  memset(&cur_call, 0, sizeof(cur_call));
  int rc;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    if (++rows > ROWS_MAX) { sqlite3_finalize(st); fail("too many spots — a shorter range, a band or a mode"); return; }
    const int64_t t = sqlite3_column_int64(st, 0), sid = sqlite3_column_int64(st, 1);
    const char *call = (const char *)sqlite3_column_text(st, 2);
    const int b = idx(BANDS, NB, (const char *)sqlite3_column_text(st, 3));
    const int m = idx(MODES, NM, (const char *)sqlite3_column_text(st, 4));
    const double hz = sqlite3_column_double(st, 5);
    const double snr = sqlite3_column_type(st, 6) == SQLITE_NULL ? NAN : sqlite3_column_double(st, 6);
    int s = -1;
    for (int k = 0; k < ns; k++) { if (ids[k] == sid) { s = k; } }
    if (s < 0 || b < 0 || m < 0 || !call || strlen(call) >= sizeof(e.call)) { continue; }
    const double tol = m <= 1 ? 300.0 : 50.0;
    if (!e.on || strcmp(e.call, call) != 0 || e.b != b || e.m != m || fabs(hz - e.hz) > tol || t - e.t1 > GAP_S) {
      /* (sorted by time: a gap or a frequency step starts another) */
      ev_close(&e);
      memset(&e, 0, sizeof(e));
      strcpy(e.call, call);
      e.b = b;
      e.m = m;
      e.hz = hz;
      e.t0 = e.t1 = t;
      for (int k = 0; k < ST_MAX; k++) { e.snr[k] = NAN; }
      e.on = 1;
    }
    if (t > e.t1) { e.t1 = t; }
    if (t < e.t0) { e.t0 = t; }
    e.got[s] = 1;
    if (isfinite(snr) && (!isfinite(e.snr[s]) || snr > e.snr[s])) { e.snr[s] = snr; }
  }
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) { fail(rc == SQLITE_INTERRUPT ? "it took too long — a shorter range" : sqlite3_errmsg(db)); return; }
  ev_close(&e);
  call_flush();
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
  b_fmt(&o, "],\"calls_total\":%d}", ncalls);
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
