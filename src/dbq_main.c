/*
 * ionospotter-dbq — the spot database's query helper (docs/SPOTDB.md,
 * docs/WEB-SECURITY.md "The database").
 *
 *   ionospotter-dbq --dir DIR --role public|manager [--self-test WHAT]
 *
 * The web page never opens the database in the web server's process:
 * ionospotter runs this helper (two of them: public and manager) and hands
 * it one request a line on stdin; each answer is one line of JSON on
 * stdout. It opens the files read-only, then shuts itself in (sandbox.h:
 * Landlock to those files, seccomp, limits) before it reads a request.
 *
 * A request is a verb from a fixed list and typed parameters — never SQL:
 *
 *   VERB key=value key=value …     (≤ 1024 bytes; a value: A-Z a-z 0-9 / * . _ -, ≤ 40)
 *
 *   COUNTS  [band mode from to]
 *   SEARCH  [call band mode cont from to snr_min snr_max phased nocq unique before_t before_id limit]
 *   CALL    call
 *   STATS   from to [group=day|hour band mode]
 *   SUMMARY [call band mode cont from to snr_min snr_max phased nocq]   (SEARCH's filters, summed up)
 *   INFO
 *   PING    (an answer, nothing read)
 *   and for the manager only: SPOT id · CONFIG id|at · CONFIGS · EVENTS [band kind from to limit]
 *   · CANDIDATES [call band why from to limit]
 *
 * Every statement is prepared from a constant; a query runs at most
 * QUERY_MS (SQLite's progress handler interrupts it); an answer is at most
 * ANSWER_MAX bytes. The public role never sees analysis.db (it is not
 * attached, and Landlock leaves its files out).
 *
 * --self-test WHAT (the gate's): enter the sandbox and try what it must
 * refuse — "files" prints what opening other files gives, "socket" and
 * "exec" call those (seccomp must kill the process).
 *
 * Plain C, SQLite and zlib — no GLib.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <sqlite3.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#include "headless/sandbox.h"
#include "headless/spotpack.h"

#define LINE_MAX_B   1024
#define VAL_MAX      40
#define NPARAM_MAX   16
#define QUERY_MS     2500
#define ANSWER_MAX   (2 << 20)
#define MIN(a, b)    ((a) < (b) ? (a) : (b))
#define MEM_MB       512

static sqlite3 *db;
static int manager, has_analysis;
static int64_t deadline_ms;

/* ---- output -------------------------------------------------------------------- */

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
/* a JSON string: quotes, escapes, control characters and bad UTF-8 as \u */
static void b_jstr(Buf *b, const char *s) {
  b_put(b, "\"", 1);
  for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
    if (*p == '"' || *p == '\\') { char e[2] = { '\\', (char)*p }; b_put(b, e, 2); }
    else if (*p == '\n') { b_put(b, "\\n", 2); }
    else if (*p < 0x20 || *p == 0x7f || *p >= 0x80) {
      /* the database holds what the decoders and the feed made (ASCII); a
       * byte above it is shown as itself in \u form, never raw */
      b_fmt(b, "\\u%04x", *p);
    } else { b_put(b, (const char *)p, 1); }
  }
  b_put(b, "\"", 1);
}
static void b_col(Buf *b, sqlite3_stmt *st, int i) {   /* a column as JSON */
  switch (sqlite3_column_type(st, i)) {
    case SQLITE_INTEGER: b_fmt(b, "%lld", (long long)sqlite3_column_int64(st, i)); break;
    case SQLITE_FLOAT: {
      const double v = sqlite3_column_double(st, i);
      if (isfinite(v)) { b_fmt(b, "%.4g", v); } else { b_str(b, "null"); }
      break;
    }
    case SQLITE_TEXT: b_jstr(b, (const char *)sqlite3_column_text(st, i)); break;
    default: b_str(b, "null");
  }
}

static void answer(Buf *b) {
  if (b->over) {
    fputs("{\"ok\":false,\"error\":\"the answer is too long — narrow the search\"}\n", stdout);
  } else {
    fputs(b->s ? b->s : "{}", stdout);
    fputc('\n', stdout);
  }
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

/* ---- the request --------------------------------------------------------------- */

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
    if (!eq || r->n >= NPARAM_MAX || eq - tok == 0 || (size_t)(eq - tok) >= sizeof(r->p[0].key) ||
        strlen(eq + 1) > VAL_MAX) {
      return 0;
    }
    for (const char *c = tok; c < eq; c++) { if ((*c < 'a' || *c > 'z') && *c != '_') { return 0; } }
    for (const char *c = eq + 1; *c; c++) {
      if (!isalnum((unsigned char)*c) && !strchr("/*._-", *c)) { return 0; }
    }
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

/* an integer parameter: absent = dflt; bad or outside [lo, hi] = error */
static int get_int(const Req *r, const char *k, int64_t dflt, int64_t lo, int64_t hi, int64_t *out) {
  const char *v = get(r, k);
  if (!v || !v[0]) { *out = dflt; return 1; }
  char *end;
  errno = 0;
  const long long x = strtoll(v, &end, 10);
  if (errno || *end || x < lo || x > hi) { return 0; }
  *out = x;
  return 1;
}

/* A call pattern: "OK1HRA" (exact) or "OK1*" (prefix: [lo, hi)). Letters
 * upper-cased; only A-Z 0-9 / and one trailing *. min_prefix: letters a
 * prefix needs. 0 = bad. */
static int call_pattern(const char *v, char *lo, char *hi, int *exact, int min_prefix) {
  const size_t n = strlen(v);
  if (!n || n > 15) { return 0; }
  size_t k = 0;
  for (size_t i = 0; i < n; i++) {
    const char c = (char)toupper((unsigned char)v[i]);
    if (c == '*') {
      if (i != n - 1) { return 0; }
      break;
    }
    if (!isalnum((unsigned char)c) && c != '/') { return 0; }
    lo[k++] = c;
  }
  lo[k] = '\0';
  *exact = v[n - 1] != '*';
  if (!*exact && (int)k < min_prefix) { return 0; }
  if (!k) { return 0; }
  strcpy(hi, lo);
  hi[k - 1]++;                                  /* the next string after the prefix */
  return 1;
}

/* ---- SQL --------------------------------------------------------------------------- */

static int64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int progress(void *u) {
  (void)u;
  return now_ms() > deadline_ms;              /* non-zero interrupts */
}

static sqlite3_stmt *prep(const char *sql) {
  sqlite3_stmt *st = NULL;
  if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) { return NULL; }
  return st;
}

static const char *step_err(int rc) {
  return rc == SQLITE_INTERRUPT ? "the search took too long — narrow it (a band, a time, a longer call)"
                                : "the database could not answer";
}

/* a name in the dictionary → its id (0 = none, -1 = not there) */
static int64_t dict_id(int kind, const char *name) {
  if (!name || !name[0]) { return 0; }
  sqlite3_stmt *st = prep("SELECT id FROM dict WHERE kind=? AND name=?");
  int64_t id = -1;
  if (st) {
    sqlite3_bind_int(st, 1, kind);
    sqlite3_bind_text(st, 2, name, -1, SQLITE_STATIC);
    if (sqlite3_step(st) == SQLITE_ROW) { id = sqlite3_column_int64(st, 0); }
  }
  sqlite3_finalize(st);
  return id;
}

static int64_t meta_int(const char *k) {
  sqlite3_stmt *st = prep("SELECT CAST(v AS INTEGER) FROM meta WHERE k=?");
  int64_t v = 0;
  if (st) {
    sqlite3_bind_text(st, 1, k, -1, SQLITE_STATIC);
    if (sqlite3_step(st) == SQLITE_ROW) { v = sqlite3_column_int64(st, 0); }
  }
  sqlite3_finalize(st);
  return v;
}

/* ---- the verbs ----------------------------------------------------------------------- */

#define SPOT_COLS "\"id\",\"t\",\"call\",\"hz\",\"band\",\"mode\",\"snr\",\"speed\",\"src\",\"flags\"," \
                  "\"phase_db\",\"phase_a_db\",\"ab_db\",\"share_a\",\"msg\""
#define SPOT_SEL "SELECT s.id, s.t, c.call, s.freq, coalesce(b.name,''), m.name, s.snr, s.speed," \
                 " coalesce(r.name,''), s.flags, s.phase_db, s.phase_a_db, s.ab_db, s.share_a, s.msg" \
                 " FROM spots s JOIN calls c ON c.id=s.call_id JOIN dict m ON m.id=s.mode_id" \
                 " LEFT JOIN dict b ON b.id=s.band_id LEFT JOIN dict r ON r.id=s.src_id"

static void rows(Buf *b, sqlite3_stmt *st, int ncol, int *rc_out, int64_t *n_out) {
  int rc;
  int64_t n = 0;
  b_str(b, "[");
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    b_str(b, n++ ? ",[" : "[");
    for (int i = 0; i < ncol; i++) {
      if (i) { b_str(b, ","); }
      b_col(b, st, i);
    }
    b_str(b, "]");
  }
  b_str(b, "]");
  *rc_out = rc;
  if (n_out) { *n_out = n; }
}

/* the filters band, mode, from, to shared by COUNTS and SEARCH */
typedef struct { int64_t band, mode, from, to; } Filt;

static int filt(const Req *r, Filt *f, const char **why) {
  f->band = dict_id(1, get(r, "band"));
  f->mode = dict_id(2, get(r, "mode"));
  if (f->band < 0 || f->mode < 0) { *why = "no such band or mode"; return -1; }
  if (!get_int(r, "from", 0, 0, INT64_C(4102444800), &f->from) ||
      !get_int(r, "to", INT64_C(4102444800), 0, INT64_C(4102444800), &f->to) || f->to < f->from) {
    *why = "from/to: unix seconds, from ≤ to";
    return 0;
  }
  return 1;
}

/* ---- rows: the live table's and the packed days' (spotpack.h) ------------------- */

typedef struct { SkimPackRow r; int64_t band, mode; } Row;
typedef struct { Row *v; size_t n, cap; } Rows;

static void rows_add(Rows *a, const Row *x) {
  if (a->n == a->cap) {
    const size_t c = a->cap ? a->cap * 2 : 256;
    Row *y = realloc(a->v, c * sizeof(Row));
    if (!y) { return; }
    a->v = y;
    a->cap = c;
  }
  a->v[a->n++] = *x;
}

static int row_newer(const void *a, const void *b) {        /* t, id descending */
  const Row *x = a, *y = b;
  if (x->r.t != y->r.t) { return x->r.t < y->r.t ? 1 : -1; }
  return x->r.id < y->r.id ? 1 : x->r.id > y->r.id ? -1 : 0;
}

static int32_t cnull(sqlite3_stmt *st, int i) {
  return sqlite3_column_type(st, i) == SQLITE_NULL ? SKIM_PACK_NULL : (int32_t)sqlite3_column_int64(st, i);
}

/* a live row from "SELECT id,t,call_id,freq,band_id,mode_id,src_id,flags,snr,speed,
 * phase_db,phase_a_db,ab_db,share_a,msg" */
#define ROW_SEL "SELECT s.id,s.t,s.call_id,s.freq,s.band_id,s.mode_id,s.src_id,s.flags,s.snr,s.speed," \
                "s.phase_db,s.phase_a_db,s.ab_db,s.share_a,s.msg FROM spots s"
static void row_of(sqlite3_stmt *st, Row *x) {
  memset(x, 0, sizeof(*x));
  x->r.id = sqlite3_column_int64(st, 0);
  x->r.t = sqlite3_column_int64(st, 1);
  x->r.call_id = sqlite3_column_int64(st, 2);
  x->r.freq = sqlite3_column_int64(st, 3);
  x->band = sqlite3_column_int64(st, 4);
  x->mode = sqlite3_column_int64(st, 5);
  x->r.src_id = sqlite3_column_int64(st, 6);
  x->r.flags = (int32_t)sqlite3_column_int64(st, 7);
  x->r.snr = cnull(st, 8);
  x->r.speed = cnull(st, 9);
  x->r.phase_db = cnull(st, 10);
  x->r.phase_a_db = cnull(st, 11);
  x->r.ab_db = cnull(st, 12);
  x->r.share_a = cnull(st, 13);
  const unsigned char *m = sqlite3_column_text(st, 14);
  if (m) { snprintf(x->r.msg, sizeof(x->r.msg), "%s", (const char *)m); }
}

/* names by id, asked once a question (small caches) */
typedef struct { int64_t id; char s[24]; } Name;
static Name ncache[2][512];
static void names_reset(void) { memset(ncache, 0, sizeof(ncache)); }
static const char *name_of(int calls, int64_t id) {
  if (!id) { return ""; }
  Name *c = &ncache[calls][(uint64_t)id % 512];
  if (c->id == id) { return c->s; }
  sqlite3_stmt *st = prep(calls ? "SELECT call FROM calls WHERE id=?" : "SELECT name FROM dict WHERE id=?");
  c->id = id;
  c->s[0] = '\0';
  if (st) {
    sqlite3_bind_int64(st, 1, id);
    if (sqlite3_step(st) == SQLITE_ROW) { snprintf(c->s, sizeof(c->s), "%s", (const char *)sqlite3_column_text(st, 0)); }
  }
  sqlite3_finalize(st);
  return c->s;
}

static void b_null(Buf *b, int32_t v) { if (v == SKIM_PACK_NULL) { b_str(b, "null"); } else { b_fmt(b, "%d", v); } }

/* a row as SPOT_COLS */
static void b_row(Buf *b, const Row *x) {
  b_fmt(b, "[%lld,%lld,", (long long)x->r.id, (long long)x->r.t);
  b_jstr(b, name_of(1, x->r.call_id));
  b_fmt(b, ",%lld,", (long long)x->r.freq);
  b_jstr(b, name_of(0, x->band));
  b_str(b, ",");
  b_jstr(b, name_of(0, x->mode));
  b_str(b, ",");
  b_null(b, x->r.snr);
  b_str(b, ",");
  b_null(b, x->r.speed);
  b_str(b, ",");
  b_jstr(b, name_of(0, x->r.src_id));
  b_fmt(b, ",%d,", x->r.flags);
  b_null(b, x->r.phase_db);
  b_str(b, ",");
  b_null(b, x->r.phase_a_db);
  b_str(b, ",");
  b_null(b, x->r.ab_db);
  b_str(b, ",");
  b_null(b, x->r.share_a);
  b_str(b, ",");
  if (x->r.msg[0]) { b_jstr(b, x->r.msg); } else { b_str(b, "null"); }
  b_str(b, "]");
}

/* the calls of a pattern: their ids, sorted (bsearch) */
typedef struct { int64_t *v; size_t n; } Ids;
static int cmp_id(const void *a, const void *b) {
  const int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
  return x < y ? -1 : x > y;
}
static int ids_of(const char *lo, const char *hi, int exact, Ids *out) {
  memset(out, 0, sizeof(*out));
  sqlite3_stmt *st = prep(exact ? "SELECT id FROM calls WHERE call=?1" : "SELECT id FROM calls WHERE call >= ?1 AND call < ?2 LIMIT 200001");
  if (!st) { return 0; }
  sqlite3_bind_text(st, 1, lo, -1, SQLITE_STATIC);
  if (!exact) { sqlite3_bind_text(st, 2, hi, -1, SQLITE_STATIC); }
  size_t cap = 0;
  int rc;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    if (out->n == cap) {
      cap = cap ? cap * 2 : 64;
      int64_t *y = realloc(out->v, cap * sizeof(int64_t));
      if (!y) { break; }
      out->v = y;
    }
    out->v[out->n++] = sqlite3_column_int64(st, 0);
  }
  sqlite3_finalize(st);
  if (out->n > 200000) { return 0; }
  qsort(out->v, out->n, sizeof(int64_t), cmp_id);
  return rc == SQLITE_DONE || rc == SQLITE_ROW;
}
static int ids_has(const Ids *ids, int64_t id) {
  return bsearch(&id, ids->v, ids->n, sizeof(int64_t), cmp_id) != NULL;
}

/* the calls of a continent (calls.cont, filled by ionospotter's writer) */
static int ids_cont(const char *cont, Ids *out) {
  memset(out, 0, sizeof(*out));
  sqlite3_stmt *st = prep("SELECT id FROM calls WHERE cont=?1 ORDER BY id");
  if (!st) { return 0; }
  sqlite3_bind_text(st, 1, cont, -1, SQLITE_STATIC);
  size_t cap = 0;
  int rc;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    if (out->n == cap) {
      cap = cap ? cap * 2 : 1024;
      int64_t *y = realloc(out->v, cap * sizeof(int64_t));
      if (!y) { sqlite3_finalize(st); return 0; }
      out->v = y;
    }
    out->v[out->n++] = sqlite3_column_int64(st, 0);
  }
  sqlite3_finalize(st);
  return rc == SQLITE_DONE;
}

/* the search's row filter, beyond what picked the rows */
typedef struct {
  const Ids *ids;                           /* NULL: any call               */
  const Ids *cont;                          /* NULL: any continent          */
  int64_t from, to, snr_min, snr_max, phased, nocq, before_t, before_id;   /* snr_*: whole dB, ±999 = none */
} RowF;
static int row_pass(const RowF *f, const SkimPackRow *r) {
  if (f->ids && !ids_has(f->ids, r->call_id)) { return 0; }
  if (f->cont && !ids_has(f->cont, r->call_id)) { return 0; }
  if (r->t < f->from || r->t > f->to) { return 0; }
  if (f->snr_min > -999 && (r->snr == SKIM_PACK_NULL || r->snr < f->snr_min * 10)) { return 0; }
  if (f->snr_max < 999 && (r->snr == SKIM_PACK_NULL || r->snr > f->snr_max * 10)) { return 0; }
  if (f->phased && !(r->flags & 2)) { return 0; }
  if (f->nocq == 1 && !(r->flags & 1)) { return 0; }
  if (f->nocq == 0 && (r->flags & 1)) { return 0; }
  if (r->t > f->before_t || (r->t == f->before_t && r->id >= f->before_id)) { return 0; }
  return 1;
}

/* the packed blocks a question may need, newest first: of these calls (or
 * any), band, mode, the time — each: id, band, mode, t0, t1, z */
static sqlite3_stmt *blocks_for(int by_call, int exact, const char *lo, const char *hi, int64_t band, int64_t mode,
                                int64_t from, int64_t to) {
  char sql[768];
  snprintf(sql, sizeof(sql),
           "SELECT b.id, b.band_id, b.mode_id, b.t0, b.t1, b.z FROM blocks b WHERE %s"
           " (?3=0 OR b.band_id=?3) AND (?4=0 OR b.mode_id=?4) AND b.t1 >= ?5 AND b.t0 <= ?6 ORDER BY b.t1 DESC",
           !by_call ? "" : exact ? "b.id IN (SELECT block_id FROM block_calls WHERE call_id=(SELECT id FROM calls WHERE call=?1)) AND"
                                 : "b.id IN (SELECT block_id FROM block_calls WHERE call_id IN (SELECT id FROM calls WHERE call >= ?1 AND call < ?2)) AND");
  sqlite3_stmt *st = prep(sql);
  if (!st) { return NULL; }
  if (by_call) { sqlite3_bind_text(st, 1, lo, -1, SQLITE_STATIC); }
  if (by_call && !exact) { sqlite3_bind_text(st, 2, hi, -1, SQLITE_STATIC); }
  sqlite3_bind_int64(st, 3, band);
  sqlite3_bind_int64(st, 4, mode);
  sqlite3_bind_int64(st, 5, from);
  sqlite3_bind_int64(st, 6, to);
  return st;
}

/* SEARCH unique=1 (2026-12-15, Dan: "zaškrtávátko unique callsign"): each
 * call once, its newest spot the filters pass. A call's place is that
 * spot's (t, id): a page holds the calls whose newest is older than the
 * cursor, so a call shown on one page never comes back on the next. The
 * map: call_id → its row in a Rows (open addressing; a call id is ≥ 1). */
typedef struct { int64_t *k; size_t *ix; size_t cap, n; } CallMap;
static size_t call_hash(int64_t k) { return (size_t)((uint64_t)k * UINT64_C(0x9E3779B97F4A7C15) >> 17); }
static size_t *cmap_slot(CallMap *m, int64_t k) {
  if ((m->n + 1) * 2 > m->cap) {
    const size_t c = m->cap ? m->cap * 2 : 1024;
    int64_t *nk = calloc(c, sizeof(int64_t));
    size_t *ni = malloc(c * sizeof(size_t));
    if (!nk || !ni) { free(nk); free(ni); return NULL; }
    for (size_t i = 0; i < m->cap; i++) {
      if (!m->k[i]) { continue; }
      size_t h = call_hash(m->k[i]) & (c - 1);
      while (nk[h]) { h = (h + 1) & (c - 1); }
      nk[h] = m->k[i];
      ni[h] = m->ix[i];
    }
    free(m->k);
    free(m->ix);
    m->k = nk;
    m->ix = ni;
    m->cap = c;
  }
  size_t h = call_hash(k) & (m->cap - 1);
  while (m->k[h] && m->k[h] != k) { h = (h + 1) & (m->cap - 1); }
  if (!m->k[h]) {
    m->k[h] = k;
    m->ix[h] = SIZE_MAX;                      /* new: the caller fills it */
    m->n++;
  }
  return &m->ix[h];
}
/* x as its call's newest row: 1 a new call, 2 a newer row of one, 0 an
 * older one (dropped), -1 out of memory */
static int uniq_take(Rows *a, CallMap *m, const Row *x) {
  size_t *s = cmap_slot(m, x->r.call_id);
  if (!s) { return -1; }
  if (*s == SIZE_MAX) {
    const size_t n = a->n;
    rows_add(a, x);
    if (a->n == n) { return -1; }
    *s = n;
    return 1;
  }
  if (row_newer(x, &a->v[*s]) < 0) { a->v[*s] = *x; return 2; }
  return 0;
}
static int before_cur(const Row *x, int64_t bt, int64_t bid) { return x->r.t < bt || (x->r.t == bt && x->r.id < bid); }
static int cmp_t_desc(const void *a, const void *b) {
  const int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
  return x < y ? 1 : x > y ? -1 : 0;
}
/* the time of the (limit+1)-th call before the cursor, newest first
 * (INT64_MIN while there are not that many): an older block holds no call
 * of the page */
static int64_t uniq_cut(const Rows *a, int64_t bt, int64_t bid, int64_t limit) {
  size_t below = 0;
  for (size_t i = 0; i < a->n; i++) { below += (size_t)before_cur(&a->v[i], bt, bid); }
  if (below <= (size_t)limit) { return INT64_MIN; }
  int64_t *t = malloc(below * sizeof(int64_t));
  if (!t) { return INT64_MIN; }
  size_t k = 0;
  for (size_t i = 0; i < a->n; i++) { if (before_cur(&a->v[i], bt, bid)) { t[k++] = a->v[i].r.t; } }
  qsort(t, k, sizeof(int64_t), cmp_t_desc);
  const int64_t cut = t[limit];
  free(t);
  return cut;
}

/* every live row newer than every packed one? The usual (a pack takes the
 * oldest days), not after an import of older days into a packed database:
 * then a call counted by its live rows may have a newer row in a block,
 * which puts it on an earlier page — the live rows must be read whole */
static int live_after_blocks(void) {
  sqlite3_stmt *st = prep("SELECT NOT EXISTS (SELECT 1 FROM blocks) OR NOT EXISTS (SELECT 1 FROM spots)"
                          " OR (SELECT max(t1) FROM blocks) < (SELECT min(t) FROM spots)");
  int v = 0;
  if (st && sqlite3_step(st) == SQLITE_ROW) { v = sqlite3_column_int(st, 0); }
  sqlite3_finalize(st);
  return v;
}

/* a block's rows into a, through the filter (m: each call once, *grew set
 * when a call came or got a newer row); 0 = damaged, too late or no memory */
static int block_rows(sqlite3_stmt *bs, const RowF *f, Rows *a, CallMap *m, int *grew) {
  size_t n = 0;
  SkimPackRow *v = skim_unpack(sqlite3_column_blob(bs, 5), (size_t)sqlite3_column_bytes(bs, 5), 5000000, &n);
  if (!v) { return 0; }
  for (size_t i = 0; i < n; i++) {
    if (!row_pass(f, &v[i])) { continue; }
    Row x = { .r = v[i], .band = sqlite3_column_int64(bs, 1), .mode = sqlite3_column_int64(bs, 2) };
    if (!m) { rows_add(a, &x); continue; }
    const int k = uniq_take(a, m, &x);
    if (k < 0) { free(v); return 0; }
    if (k) { *grew = 1; }
  }
  free(v);
  return now_ms() <= deadline_ms;
}

/* ---- the verbs (live rows and packed days) ------------------------------------------ */

static void v_counts(const Req *r) {
  Filt f;
  const char *why = NULL;
  const int fr = filt(r, &f, &why);
  if (fr <= 0) {
    if (fr < 0) {                               /* an unknown band/mode: nothing */
      fputs("{\"ok\":true,\"spots\":0,\"calls\":0}\n", stdout);
      fflush(stdout);
    } else { fail(why); }
    return;
  }
  Buf b = { 0 };
  if (!f.band && !f.mode && !f.from && f.to == INT64_C(4102444800)) {
    b_fmt(&b, "{\"ok\":true,\"spots\":%lld,\"calls\":%lld,\"oldest_t\":%lld,\"updated_t\":%lld}",
          (long long)meta_int("n_spots"), (long long)meta_int("n_calls"),
          (long long)meta_int("oldest_t"), (long long)meta_int("updated_t"));
    answer(&b);
    return;
  }
  sqlite3_stmt *st = prep("SELECT coalesce(sum(n_spots),0) FROM hourly WHERE (?1=0 OR band_id=?1)"
                          " AND (?2=0 OR mode_id=?2) AND hour BETWEEN ?3/3600 AND ?4/3600");
  /* the calls: the live rows' and the packed days' (a packed day counts whole) */
  sqlite3_stmt *sc = prep("SELECT count(*) FROM (SELECT call_id FROM spots WHERE (?1=0 OR band_id=?1)"
                          " AND (?2=0 OR mode_id=?2) AND t BETWEEN ?3 AND ?4"
                          " UNION SELECT bc.call_id FROM block_calls bc JOIN blocks b ON b.id=bc.block_id"
                          " WHERE (?1=0 OR b.band_id=?1) AND (?2=0 OR b.mode_id=?2) AND b.t1 >= ?3 AND b.t0 <= ?4)");
  if (!st || !sc) { fail("the database could not answer"); sqlite3_finalize(st); sqlite3_finalize(sc); return; }
  sqlite3_stmt *both[2] = { st, sc };
  int64_t v[2] = { 0, -1 };
  for (int k = 0; k < 2; k++) {
    sqlite3_bind_int64(both[k], 1, f.band);
    sqlite3_bind_int64(both[k], 2, f.mode);
    sqlite3_bind_int64(both[k], 3, f.from);
    sqlite3_bind_int64(both[k], 4, f.to);
    if (sqlite3_step(both[k]) == SQLITE_ROW) { v[k] = sqlite3_column_int64(both[k], 0); }
    sqlite3_finalize(both[k]);
  }
  b_fmt(&b, "{\"ok\":true,\"spots\":%lld,\"calls\":", (long long)v[0]);
  if (v[1] >= 0) { b_fmt(&b, "%lld}", (long long)v[1]); } else { b_str(&b, "null}"); }   /* too long: not counted */
  answer(&b);
}

static void v_search(const Req *r) {
  Filt f;
  const char *why = NULL;
  const int fr = filt(r, &f, &why);
  if (fr == 0) { fail(why); return; }
  int64_t snr_min, snr_max, phased, nocq, uniq, before_t, before_id, limit;
  if (!get_int(r, "snr_min", -999, -999, 999, &snr_min) || !get_int(r, "snr_max", 999, -999, 999, &snr_max) ||
      snr_max < snr_min || !get_int(r, "phased", 0, 0, 1, &phased) ||
      !get_int(r, "nocq", 2, 0, 2, &nocq) || !get_int(r, "unique", 0, 0, 1, &uniq) ||
      !get_int(r, "before_t", INT64_MAX, 0, INT64_MAX, &before_t) ||
      !get_int(r, "before_id", INT64_MAX, 0, INT64_MAX, &before_id) ||
      !get_int(r, "limit", 50, 1, manager ? 1000 : 200, &limit)) {
    fail("a parameter is out of its range");
    return;
  }
  /* a continent: as the page's cont.js names them */
  static const char *const CONTS[] = { "AF", "AS", "EU", "NA", "OC", "SA" };
  const char *cont = get(r, "cont");
  if (cont && !cont[0]) { cont = NULL; }
  if (cont) {
    int known = 0;
    for (size_t k = 0; k < sizeof(CONTS) / sizeof(CONTS[0]); k++) { known |= strcmp(cont, CONTS[k]) == 0; }
    if (!known) { fail("a continent: AF, AS, EU, NA, OC or SA"); return; }
  }
  char lo[24] = "", hi[24] = "";
  int exact = 0;
  const char *call = get(r, "call");
  const int by_call = call && call[0];
  if (by_call && !call_pattern(call, lo, hi, &exact, manager ? 1 : 2)) {
    fail(manager ? "a call: letters, digits, / and one * at its end"
                 : "a call: letters, digits, / and one * at its end, after two characters at least");
    return;
  }
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"cols\":[" SPOT_COLS "],\"rows\":");
  if (fr < 0) {                                 /* an unknown band or mode: no spot */
    b_str(&b, "[],\"more\":false}");
    answer(&b);
    return;
  }
  Ids ids = { 0 };
  if (by_call && !ids_of(lo, hi, exact, &ids)) { free(b.s); free(ids.v); fail("too many calls start so — a longer start"); return; }
  if (by_call && !ids.n) {
    free(ids.v);
    b_str(&b, "[],\"more\":false}");
    answer(&b);
    return;
  }
  Ids cids = { 0 };
  if (cont && !ids_cont(cont, &cids)) { free(b.s); free(ids.v); free(cids.v); fail("the database could not answer"); return; }
  if (cont && !cids.n) {
    free(ids.v);
    free(cids.v);
    b_str(&b, "[],\"more\":false}");
    answer(&b);
    return;
  }
  /* unique: every row the filters pass, whatever the cursor — a call whose
   * newest is past the cursor was on an earlier page */
  const RowF rf = { by_call ? &ids : NULL, cont ? &cids : NULL, f.from, f.to, snr_min, snr_max, phased, nocq,
                    uniq ? INT64_MAX : before_t, uniq ? INT64_MAX : before_id };
  Rows a = { 0 };
  CallMap cm = { 0 };
  int rc = SQLITE_DONE;
  /* the live rows: SQL does the work, through its index */
  static const char *const WHERE =
    " AND (?1=0 OR s.band_id=?1) AND (?2=0 OR s.mode_id=?2) AND s.t BETWEEN ?3 AND ?4"
    " AND (?5<=-999 OR s.snr >= ?5*10) AND (?13>=999 OR s.snr <= ?13*10) AND (?6=0 OR s.flags & 2)"
    " AND (?14 IS NULL OR s.call_id IN (SELECT id FROM calls WHERE cont=?14))"
    " AND (?7=2 OR (?7=1 AND s.flags & 1) OR (?7=0 AND NOT s.flags & 1))"
    " AND (s.t < ?8 OR (s.t = ?8 AND s.id < ?9))"
    " ORDER BY s.t DESC, s.id DESC LIMIT ?10";
  char sql[2048];
  if (!by_call) {
    snprintf(sql, sizeof(sql), "%s WHERE 1%s", ROW_SEL, WHERE);
  } else if (exact) {
    snprintf(sql, sizeof(sql), "%s WHERE s.call_id=(SELECT id FROM calls WHERE call=?11)%s", ROW_SEL, WHERE);
  } else {
    snprintf(sql, sizeof(sql), "%s WHERE s.call_id IN (SELECT id FROM calls WHERE call >= ?11 AND call < ?12)%s",
             ROW_SEL, WHERE);
  }
  sqlite3_stmt *st = prep(sql);
  if (!st) { free(b.s); free(ids.v); free(cids.v); fail("the database could not answer"); return; }
  sqlite3_bind_int64(st, 1, f.band);
  sqlite3_bind_int64(st, 2, f.mode);
  sqlite3_bind_int64(st, 3, f.from);
  sqlite3_bind_int64(st, 4, f.to);
  sqlite3_bind_int64(st, 5, snr_min);
  sqlite3_bind_int64(st, 6, phased);
  sqlite3_bind_int64(st, 7, nocq);
  sqlite3_bind_int64(st, 8, uniq ? INT64_MAX : before_t);
  sqlite3_bind_int64(st, 9, uniq ? INT64_MAX : before_id);
  sqlite3_bind_int64(st, 10, uniq ? -1 : limit + 1);       /* unique: until the page's calls are found */
  sqlite3_bind_int64(st, 13, snr_max);
  if (cont) { sqlite3_bind_text(st, 14, cont, -1, SQLITE_STATIC); } else { sqlite3_bind_null(st, 14); }
  if (by_call) { sqlite3_bind_text(st, 11, lo, -1, SQLITE_STATIC); }
  if (by_call && !exact) { sqlite3_bind_text(st, 12, hi, -1, SQLITE_STATIC); }
  size_t below = 0;                           /* unique: the calls found before the cursor */
  const int early = uniq && live_after_blocks();   /* unique: may stop at the page's calls */
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    Row x;
    row_of(st, &x);
    if (!uniq) { rows_add(&a, &x); continue; }
    /* newest first: a call's first row is its newest (live) */
    const int k = uniq_take(&a, &cm, &x);
    if (k < 0) { rc = SQLITE_NOMEM; break; }
    if (k == 1 && early && before_cur(&x, before_t, before_id) && ++below > (size_t)limit) { rc = SQLITE_DONE; break; }
  }
  sqlite3_finalize(st);
  /* the packed days, newest first, until the page is full and no older
   * block can hold a newer row (unique: a call of the page) */
  if (rc == SQLITE_DONE) {
    sqlite3_stmt *bs = blocks_for(by_call, exact, lo, hi, f.band, f.mode, f.from, uniq ? f.to : MIN(f.to, before_t));
    if (!bs) { rc = SQLITE_ERROR; }
    int64_t cut = INT64_MIN;
    int grew = 1;
    while (bs && (rc = sqlite3_step(bs)) == SQLITE_ROW) {
      const int64_t t1 = sqlite3_column_int64(bs, 4);
      if (uniq) {
        /* the cut only rises: recounted once the calls changed */
        if (t1 >= cut && grew) { cut = uniq_cut(&a, before_t, before_id, limit); grew = 0; }
        if (t1 < cut) { rc = SQLITE_DONE; break; }
      } else if (a.n > (size_t)limit) {
        qsort(a.v, a.n, sizeof(Row), row_newer);
        a.n = (size_t)limit + 1;
        if (t1 < a.v[limit].r.t) { rc = SQLITE_DONE; break; }
      }
      if (!block_rows(bs, &rf, &a, uniq ? &cm : NULL, &grew)) { rc = SQLITE_INTERRUPT; break; }
    }
    sqlite3_finalize(bs);
  }
  free(ids.v);
  free(cids.v);
  free(cm.k);
  free(cm.ix);
  if (rc != SQLITE_DONE) { free(a.v); free(b.s); fail(step_err(rc)); return; }
  if (uniq) {                                   /* the calls whose newest is before the cursor */
    size_t w = 0;
    for (size_t i = 0; i < a.n; i++) { if (before_cur(&a.v[i], before_t, before_id)) { a.v[w++] = a.v[i]; } }
    a.n = w;
  }
  qsort(a.v, a.n, sizeof(Row), row_newer);
  names_reset();
  const size_t shown = MIN(a.n, (size_t)limit);
  b_str(&b, "[");
  for (size_t i = 0; i < shown; i++) {
    if (i) { b_str(&b, ","); }
    b_row(&b, &a.v[i]);
  }
  b_fmt(&b, "],\"more\":%s}", a.n > (size_t)limit ? "true" : "false");
  free(a.v);
  answer(&b);
}

/* a call's history: every spot of it, live and packed, summed up here */
/* CALL's series: one bucket's bands as [t, band, spots, mean SNR], at most
 * DAY_MAX entries in all (a call heard every day for years on 10 bands
 * stays under the 2-MB answer); a bucket is an hour while the call's spots
 * span a week at most, else a UTC day */
#define DAY_BANDS 32
#define DAY_MAX   20000
typedef struct { int64_t band, n, snr_n; double snr; } DayAgg;
static void day_flush(Buf *b, int64_t day, int64_t step, const DayAgg *dg, size_t nd, size_t *out) {
  for (size_t k = 0; k < nd && *out < DAY_MAX; k++, (*out)++) {
    b_str(b, *out ? ",[" : "[");
    b_fmt(b, "%lld,", (long long)(day * step));
    b_jstr(b, name_of(0, dg[k].band));
    b_fmt(b, ",%lld,", (long long)dg[k].n);
    if (dg[k].snr_n) { b_fmt(b, "%.3g", dg[k].snr / dg[k].snr_n); } else { b_str(b, "null"); }
    b_str(b, "]");
  }
}

static void v_call(const Req *r) {
  const char *call = get(r, "call");
  char lo[24], hi[24];
  int exact = 0;
  if (!call || !call_pattern(call, lo, hi, &exact, 99) || !exact) { fail("a call, whole"); return; }
  Ids ids = { 0 };
  if (!ids_of(lo, hi, 1, &ids)) { free(ids.v); fail("the database could not answer"); return; }
  Rows a = { 0 };
  int rc = SQLITE_DONE;
  if (ids.n) {
    sqlite3_stmt *st = prep(ROW_SEL " WHERE s.call_id=?1 LIMIT 500000");
    if (st) {
      sqlite3_bind_int64(st, 1, ids.v[0]);
      while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        Row x;
        row_of(st, &x);
        rows_add(&a, &x);
      }
      sqlite3_finalize(st);
    } else { rc = SQLITE_ERROR; }
    const RowF rf = { &ids, NULL, 0, INT64_MAX, -999, 999, 0, 2, INT64_MAX, INT64_MAX };
    sqlite3_stmt *bs = rc == SQLITE_DONE ? blocks_for(1, 1, lo, hi, 0, 0, 0, INT64_MAX) : NULL;
    while (bs && (rc = sqlite3_step(bs)) == SQLITE_ROW) {
      if (!block_rows(bs, &rf, &a, NULL, NULL)) { rc = SQLITE_INTERRUPT; break; }
      if (a.n > 500000) { rc = SQLITE_DONE; break; }
    }
    sqlite3_finalize(bs);
  }
  free(ids.v);
  if (rc != SQLITE_DONE) { free(a.v); fail(step_err(rc)); return; }
  qsort(a.v, a.n, sizeof(Row), row_newer);
  names_reset();
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"call\":");
  b_jstr(&b, lo);
  b_fmt(&b, ",\"n\":%zu", a.n);
  if (a.n) { b_fmt(&b, ",\"first_t\":%lld,\"last_t\":%lld", (long long)a.v[a.n - 1].r.t, (long long)a.v[0].r.t); }
  else { b_str(&b, ",\"first_t\":null,\"last_t\":null"); }
  /* band × mode: spots, mean SNR, mean Φ, the last — by count */
  typedef struct { int64_t band, mode, n, snr_n, ph_n, last; double snr, ph; } Agg;
  Agg g[128];
  size_t ng = 0;
  int64_t hours[24] = { 0 };
  for (size_t i = 0; i < a.n; i++) {
    const Row *x = &a.v[i];
    hours[(x->r.t / 3600) % 24]++;
    size_t k = 0;
    while (k < ng && (g[k].band != x->band || g[k].mode != x->mode)) { k++; }
    if (k == ng) {
      if (ng == 128) { continue; }
      memset(&g[ng], 0, sizeof(g[ng]));
      g[ng].band = x->band;
      g[ng].mode = x->mode;
      ng++;
    }
    g[k].n++;
    if (x->r.snr != SKIM_PACK_NULL) { g[k].snr += x->r.snr / 10.0; g[k].snr_n++; }
    if (x->r.phase_db != SKIM_PACK_NULL) { g[k].ph += x->r.phase_db / 10.0; g[k].ph_n++; }
    if (x->r.t > g[k].last) { g[k].last = x->r.t; }
  }
  for (size_t i = 0; i < ng; i++) {                    /* by count, descending */
    for (size_t j = i + 1; j < ng; j++) { if (g[j].n > g[i].n) { Agg t = g[i]; g[i] = g[j]; g[j] = t; } }
  }
  b_str(&b, ",\"by\":[");
  for (size_t i = 0; i < ng; i++) {
    b_str(&b, i ? ",[" : "[");
    b_jstr(&b, name_of(0, g[i].band));
    b_str(&b, ",");
    b_jstr(&b, name_of(0, g[i].mode));
    b_fmt(&b, ",%lld,", (long long)g[i].n);
    if (g[i].snr_n) { b_fmt(&b, "%.4g", g[i].snr / g[i].snr_n); } else { b_str(&b, "null"); }
    b_str(&b, ",");
    if (g[i].ph_n) { b_fmt(&b, "%.4g", g[i].ph / g[i].ph_n); } else { b_str(&b, "null"); }
    b_fmt(&b, ",%lld]", (long long)g[i].last);
  }
  b_str(&b, "],\"hours\":[");
  for (int h = 0, first = 1; h < 24; h++) {
    if (!hours[h]) { continue; }
    b_fmt(&b, "%s[%d,%lld]", first ? "" : ",", h, (long long)hours[h]);
    first = 0;
  }
  /* a bucket × band, oldest first: spots and their mean SNR — the page's
   * charts of a call over time (Dan, 2026-12-06); a.v is newest first. An
   * hour a bucket over a week at most (a young database, a call heard
   * once), else a UTC day */
  const int64_t step = a.n && a.v[0].r.t - a.v[a.n - 1].r.t <= 7 * 86400 ? 3600 : 86400;
  b_fmt(&b, "],\"series_s\":%lld,\"series\":[", (long long)step);
  {
    DayAgg dg[DAY_BANDS];
    size_t nd = 0, out = 0;
    int64_t day = INT64_MIN;
    for (size_t i = a.n; i-- > 0;) {
      const Row *x = &a.v[i];
      const int64_t d = x->r.t / step;
      if (d != day) {
        day_flush(&b, day, step, dg, nd, &out);
        day = d;
        nd = 0;
      }
      size_t k = 0;
      while (k < nd && dg[k].band != x->band) { k++; }
      if (k == nd) {
        if (nd == DAY_BANDS) { continue; }
        memset(&dg[nd], 0, sizeof(dg[nd]));
        dg[nd++].band = x->band;
      }
      dg[k].n++;
      if (x->r.snr != SKIM_PACK_NULL) { dg[k].snr += x->r.snr / 10.0; dg[k].snr_n++; }
    }
    day_flush(&b, day, step, dg, nd, &out);
  }
  b_str(&b, "],\"cols\":[" SPOT_COLS "],\"recent\":[");
  for (size_t i = 0; i < a.n && i < 20; i++) {
    if (i) { b_str(&b, ","); }
    b_row(&b, &a.v[i]);
  }
  b_str(&b, "]}");
  free(a.v);
  answer(&b);
}

/* SUMMARY: what a search finds, summed up as a call's history is (2026-12-17,
 * Dan: "i generické dotazy typu #search?mode=OHF mají mít grafy rozložení
 * během dne (celou historii), nebo statistiky rozložení po pásmech") — the
 * same filters as SEARCH (a call's start, band, mode, continent, time, SNR,
 * phased, not-CQ), the answer CALL's: by band × mode, the hours of the day,
 * the series by bucket × band, the first and the last. A band, mode and time
 * alone are the hourly aggregate's (every spot ever, kept past keep_days:
 * "src":"hourly"); anything more reads the rows, newest first (the live
 * ones, then the packed days): what the time limit leaves unread is said —
 * "partial", "covered_from" the oldest spot read. */
typedef struct { int64_t hour, band, n, snr_n, snr; } HbAgg;              /* snr: tenths of a dB, summed */
typedef struct { int64_t band, mode, n, snr_n, ph_n, last, snr, ph; } SumG;
typedef struct {
  int64_t hours[24], n, first, last;
  SumG   g[128];
  size_t ng;
  HbAgg *hb;                                /* an hour × band, open addressing */
  size_t hb_cap, hb_n;
} Sum;
static size_t hb_hash(int64_t hour, int64_t band) {
  return (size_t)(((uint64_t)hour * UINT64_C(0x9E3779B97F4A7C15)) ^ ((uint64_t)band * UINT64_C(0xC2B2AE3D27D4EB4F))) >> 17;
}
static HbAgg *hb_slot(Sum *s, int64_t hour, int64_t band) {
  if ((s->hb_n + 1) * 2 > s->hb_cap) {
    const size_t c = s->hb_cap ? s->hb_cap * 2 : 4096;
    HbAgg *nv = calloc(c, sizeof(HbAgg));
    if (!nv) { return NULL; }
    for (size_t i = 0; i < s->hb_cap; i++) {
      if (!s->hb[i].n && !s->hb[i].hour) { continue; }
      size_t h = hb_hash(s->hb[i].hour, s->hb[i].band) & (c - 1);
      while (nv[h].n || nv[h].hour) { h = (h + 1) & (c - 1); }
      nv[h] = s->hb[i];
    }
    free(s->hb);
    s->hb = nv;
    s->hb_cap = c;
  }
  size_t h = hb_hash(hour, band) & (s->hb_cap - 1);
  while ((s->hb[h].n || s->hb[h].hour) && (s->hb[h].hour != hour || s->hb[h].band != band)) {
    h = (h + 1) & (s->hb_cap - 1);
  }
  if (!s->hb[h].n && !s->hb[h].hour) {
    s->hb[h].hour = hour;
    s->hb[h].band = band;
    s->hb_n++;
  }
  return &s->hb[h];
}
/* n spots at t (an hour's start for the aggregate), their SNR and Φ sums in tenths of a dB (exact: the
 * same answer whatever order the rows come in) */
static void sum_add(Sum *s, int64_t t, int64_t last, int64_t band, int64_t mode, int64_t n, int64_t snr, int64_t snr_n,
                    int64_t ph, int64_t ph_n) {
  if (n <= 0) { return; }
  s->hours[(t / 3600) % 24] += n;
  if (!s->n || t < s->first) { s->first = t; }
  if (!s->n || last > s->last) { s->last = last; }
  s->n += n;
  size_t k = 0;
  while (k < s->ng && (s->g[k].band != band || s->g[k].mode != mode)) { k++; }
  if (k == s->ng && s->ng < 128) {
    memset(&s->g[k], 0, sizeof(s->g[k]));
    s->g[k].band = band;
    s->g[k].mode = mode;
    s->ng++;
  }
  if (k < s->ng) {
    s->g[k].n += n;
    s->g[k].snr += snr;
    s->g[k].snr_n += snr_n;
    s->g[k].ph += ph;
    s->g[k].ph_n += ph_n;
    if (last > s->g[k].last) { s->g[k].last = last; }
  }
  HbAgg *a = hb_slot(s, t / 3600, band);
  if (a) {
    a->n += n;
    a->snr += snr;
    a->snr_n += snr_n;
  }
}
static void sum_row(Sum *s, const Row *x) {
  const int hs = x->r.snr != SKIM_PACK_NULL, hp = x->r.phase_db != SKIM_PACK_NULL;
  sum_add(s, x->r.t, x->r.t, x->band, x->mode, 1, hs ? x->r.snr : 0, hs, hp ? x->r.phase_db : 0, hp);
}
static int sumg_cmp(const void *a, const void *b) {   /* more spots first; ties by band, mode: one order */
  const SumG *x = a, *y = b;
  if (x->n != y->n) { return x->n > y->n ? -1 : 1; }
  if (x->band != y->band) { return x->band < y->band ? -1 : 1; }
  return x->mode < y->mode ? -1 : x->mode > y->mode;
}
static int hb_cmp(const void *a, const void *b) {
  const HbAgg *x = a, *y = b;
  if (x->hour != y->hour) { return x->hour < y->hour ? -1 : 1; }
  return x->band < y->band ? -1 : x->band > y->band;
}

static void v_summary(const Req *r) {
  Filt f;
  const char *why = NULL;
  const int fr = filt(r, &f, &why);
  if (fr == 0) { fail(why); return; }
  int64_t snr_min, snr_max, phased, nocq;
  if (!get_int(r, "snr_min", -999, -999, 999, &snr_min) || !get_int(r, "snr_max", 999, -999, 999, &snr_max) ||
      snr_max < snr_min || !get_int(r, "phased", 0, 0, 1, &phased) || !get_int(r, "nocq", 2, 0, 2, &nocq)) {
    fail("a parameter is out of its range");
    return;
  }
  static const char *const CONTS[] = { "AF", "AS", "EU", "NA", "OC", "SA" };
  const char *cont = get(r, "cont");
  if (cont && !cont[0]) { cont = NULL; }
  if (cont) {
    int known = 0;
    for (size_t k = 0; k < sizeof(CONTS) / sizeof(CONTS[0]); k++) { known |= strcmp(cont, CONTS[k]) == 0; }
    if (!known) { fail("a continent: AF, AS, EU, NA, OC or SA"); return; }
  }
  char lo[24] = "", hi[24] = "";
  int exact = 0;
  const char *call = get(r, "call");
  const int by_call = call && call[0];
  if (by_call && !call_pattern(call, lo, hi, &exact, manager ? 1 : 2)) {
    fail(manager ? "a call: letters, digits, / and one * at its end"
                 : "a call: letters, digits, / and one * at its end, after two characters at least");
    return;
  }
  const int rows_needed = by_call || cont || snr_min > -999 || snr_max < 999 || phased || nocq != 2;
  Sum s = { 0 };
  int rc = SQLITE_DONE, partial = 0;
  int64_t calls = -1, covered = 0;
  if (fr < 0) {
    /* an unknown band or mode: nothing */
  } else if (!rows_needed) {
    sqlite3_stmt *st = prep("SELECT hour, band_id, mode_id, n_spots, snr_sum, snr_n, phase_sum, phase_n FROM hourly"
                            " WHERE (?1=0 OR band_id=?1) AND (?2=0 OR mode_id=?2) AND hour BETWEEN ?3/3600 AND ?4/3600");
    if (!st) { fail("the database could not answer"); return; }
    sqlite3_bind_int64(st, 1, f.band);
    sqlite3_bind_int64(st, 2, f.mode);
    sqlite3_bind_int64(st, 3, f.from);
    sqlite3_bind_int64(st, 4, f.to);
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
      const int64_t t = sqlite3_column_int64(st, 0) * 3600;
      sum_add(&s, t, t, sqlite3_column_int64(st, 1), sqlite3_column_int64(st, 2), sqlite3_column_int64(st, 3),
              sqlite3_column_int64(st, 4), sqlite3_column_int64(st, 5), sqlite3_column_int64(st, 6),
              sqlite3_column_int64(st, 7));
    }
    sqlite3_finalize(st);
    /* the calls, as COUNTS has them: what time is left, else not counted */
    sqlite3_stmt *sc = rc == SQLITE_DONE
      ? prep("SELECT count(*) FROM (SELECT call_id FROM spots WHERE (?1=0 OR band_id=?1)"
             " AND (?2=0 OR mode_id=?2) AND t BETWEEN ?3 AND ?4"
             " UNION SELECT bc.call_id FROM block_calls bc JOIN blocks b ON b.id=bc.block_id"
             " WHERE (?1=0 OR b.band_id=?1) AND (?2=0 OR b.mode_id=?2) AND b.t1 >= ?3 AND b.t0 <= ?4)")
      : NULL;
    if (sc) {
      sqlite3_bind_int64(sc, 1, f.band);
      sqlite3_bind_int64(sc, 2, f.mode);
      sqlite3_bind_int64(sc, 3, f.from);
      sqlite3_bind_int64(sc, 4, f.to);
      if (sqlite3_step(sc) == SQLITE_ROW) { calls = sqlite3_column_int64(sc, 0); }
      sqlite3_finalize(sc);
    }
  } else {
    Ids ids = { 0 }, cids = { 0 };
    if (by_call && !ids_of(lo, hi, exact, &ids)) { free(ids.v); fail("too many calls start so — a longer start"); return; }
    if (cont && !ids_cont(cont, &cids)) { free(ids.v); free(cids.v); fail("the database could not answer"); return; }
    CallMap cm = { 0 };
    const int64_t soft = deadline_ms - 700;   /* stop reading, answer with what was read */
    if ((!by_call || ids.n) && (!cont || cids.n)) {
      static const char *const WHERE =
        " AND (?1=0 OR s.band_id=?1) AND (?2=0 OR s.mode_id=?2) AND s.t BETWEEN ?3 AND ?4"
        " AND (?5<=-999 OR s.snr >= ?5*10) AND (?13>=999 OR s.snr <= ?13*10) AND (?6=0 OR s.flags & 2)"
        " AND (?14 IS NULL OR s.call_id IN (SELECT id FROM calls WHERE cont=?14))"
        " AND (?7=2 OR (?7=1 AND s.flags & 1) OR (?7=0 AND NOT s.flags & 1))"
        " ORDER BY s.t DESC, s.id DESC";
      /* only what is summed: t, call, band, mode, SNR, Φ */
      static const char *const SEL = "SELECT s.t, s.call_id, s.band_id, s.mode_id, s.snr, s.phase_db FROM spots s";
      char sql[2048];
      if (!by_call) {
        snprintf(sql, sizeof(sql), "%s WHERE 1%s", SEL, WHERE);
      } else if (exact) {
        snprintf(sql, sizeof(sql), "%s WHERE s.call_id=(SELECT id FROM calls WHERE call=?11)%s", SEL, WHERE);
      } else {
        snprintf(sql, sizeof(sql), "%s WHERE s.call_id IN (SELECT id FROM calls WHERE call >= ?11 AND call < ?12)%s",
                 SEL, WHERE);
      }
      sqlite3_stmt *st = prep(sql);
      if (!st) { rc = SQLITE_ERROR; }
      if (st) {
        sqlite3_bind_int64(st, 1, f.band);
        sqlite3_bind_int64(st, 2, f.mode);
        sqlite3_bind_int64(st, 3, f.from);
        sqlite3_bind_int64(st, 4, f.to);
        sqlite3_bind_int64(st, 5, snr_min);
        sqlite3_bind_int64(st, 6, phased);
        sqlite3_bind_int64(st, 7, nocq);
        sqlite3_bind_int64(st, 13, snr_max);
        if (cont) { sqlite3_bind_text(st, 14, cont, -1, SQLITE_STATIC); } else { sqlite3_bind_null(st, 14); }
        if (by_call) { sqlite3_bind_text(st, 11, lo, -1, SQLITE_STATIC); }
        if (by_call && !exact) { sqlite3_bind_text(st, 12, hi, -1, SQLITE_STATIC); }
        size_t k = 0;
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
          Row x;
          memset(&x, 0, sizeof(x));
          x.r.t = sqlite3_column_int64(st, 0);
          x.r.call_id = sqlite3_column_int64(st, 1);
          x.band = sqlite3_column_int64(st, 2);
          x.mode = sqlite3_column_int64(st, 3);
          x.r.snr = cnull(st, 4);
          x.r.phase_db = cnull(st, 5);
          sum_row(&s, &x);
          if (!cmap_slot(&cm, x.r.call_id)) { rc = SQLITE_NOMEM; break; }
          covered = x.r.t;
          if ((++k & 2047) == 0 && now_ms() > soft) { partial = 1; rc = SQLITE_DONE; break; }
        }
        /* the time limit inside a step (a rare filter, rows skipped): what was read */
        if (rc == SQLITE_INTERRUPT && s.n) { partial = 1; rc = SQLITE_DONE; }
        sqlite3_finalize(st);
      }
      /* the packed days, newest first */
      if (rc == SQLITE_DONE && !partial) {
        const RowF rf = { by_call ? &ids : NULL, cont ? &cids : NULL, f.from, f.to, snr_min, snr_max, phased, nocq,
                          INT64_MAX, INT64_MAX };
        sqlite3_stmt *bs = blocks_for(by_call, exact, lo, hi, f.band, f.mode, f.from, f.to);
        if (!bs) { rc = SQLITE_ERROR; }
        Rows a = { 0 };
        while (bs && (rc = sqlite3_step(bs)) == SQLITE_ROW) {
          if (now_ms() > soft) { partial = 1; rc = SQLITE_DONE; break; }
          if (!block_rows(bs, &rf, &a, NULL, NULL)) { rc = SQLITE_INTERRUPT; break; }
          for (size_t i = 0; i < a.n; i++) {
            sum_row(&s, &a.v[i]);
            if (!cmap_slot(&cm, a.v[i].r.call_id)) { rc = SQLITE_NOMEM; break; }
            if (!covered || a.v[i].r.t < covered) { covered = a.v[i].r.t; }
          }
          a.n = 0;
          if (rc == SQLITE_NOMEM) { break; }
        }
        sqlite3_finalize(bs);
        free(a.v);
      }
    }
    calls = (int64_t)cm.n;
    free(cm.k);
    free(cm.ix);
    free(ids.v);
    free(cids.v);
  }
  if (rc != SQLITE_DONE) { free(s.hb); fail(step_err(rc)); return; }
  deadline_ms = now_ms() + 1000;               /* the names, past a scan the limit stopped */
  names_reset();
  Buf b = { 0 };
  b_fmt(&b, "{\"ok\":true,\"src\":\"%s\",\"partial\":%s,\"n\":%lld,\"calls\":", rows_needed ? "rows" : "hourly",
        partial ? "true" : "false", (long long)s.n);
  if (calls >= 0) { b_fmt(&b, "%lld", (long long)calls); } else { b_str(&b, "null"); }
  if (partial) { b_fmt(&b, ",\"covered_from\":%lld", (long long)covered); }
  if (s.n) { b_fmt(&b, ",\"first_t\":%lld,\"last_t\":%lld", (long long)s.first, (long long)s.last); }
  else { b_str(&b, ",\"first_t\":null,\"last_t\":null"); }
  qsort(s.g, s.ng, sizeof(SumG), sumg_cmp);            /* by count, descending */
  b_str(&b, ",\"by\":[");
  for (size_t i = 0; i < s.ng; i++) {
    b_str(&b, i ? ",[" : "[");
    b_jstr(&b, name_of(0, s.g[i].band));
    b_str(&b, ",");
    b_jstr(&b, name_of(0, s.g[i].mode));
    b_fmt(&b, ",%lld,", (long long)s.g[i].n);
    if (s.g[i].snr_n) { b_fmt(&b, "%.1f", (double)s.g[i].snr / s.g[i].snr_n / 10.0); } else { b_str(&b, "null"); }
    b_str(&b, ",");
    if (s.g[i].ph_n) { b_fmt(&b, "%.1f", (double)s.g[i].ph / s.g[i].ph_n / 10.0); } else { b_str(&b, "null"); }
    b_fmt(&b, ",%lld]", (long long)s.g[i].last);
  }
  b_str(&b, "],\"hours\":[");
  for (int h = 0, first = 1; h < 24; h++) {
    if (!s.hours[h]) { continue; }
    b_fmt(&b, "%s[%d,%lld]", first ? "" : ",", h, (long long)s.hours[h]);
    first = 0;
  }
  /* the series as CALL's: an hour a bucket over a week at most, else a UTC day */
  const int64_t step = s.n && s.last - s.first <= 7 * 86400 ? 3600 : 86400;
  b_fmt(&b, "],\"series_s\":%lld,\"series\":[", (long long)step);
  size_t m = 0;
  for (size_t i = 0; i < s.hb_cap; i++) {             /* packed to the front, as (bucket, band) */
    if (!s.hb[i].n) { continue; }
    s.hb[m] = s.hb[i];
    s.hb[m].hour = s.hb[i].hour * 3600 / step;
    m++;
  }
  qsort(s.hb, m, sizeof(HbAgg), hb_cmp);
  size_t out = 0;
  for (size_t i = 0; i < m && out < DAY_MAX;) {
    HbAgg a = s.hb[i++];
    while (i < m && s.hb[i].hour == a.hour && s.hb[i].band == a.band) {
      a.n += s.hb[i].n;
      a.snr += s.hb[i].snr;
      a.snr_n += s.hb[i].snr_n;
      i++;
    }
    b_str(&b, out++ ? ",[" : "[");
    b_fmt(&b, "%lld,", (long long)(a.hour * step));
    b_jstr(&b, name_of(0, a.band));
    b_fmt(&b, ",%lld,", (long long)a.n);
    if (a.snr_n) { b_fmt(&b, "%.1f", (double)a.snr / a.snr_n / 10.0); } else { b_str(&b, "null"); }
    b_str(&b, "]");
  }
  b_str(&b, "]}");
  free(s.hb);
  answer(&b);
}

static void v_stats(const Req *r) {
  Filt f;
  const char *why = NULL;
  const int fr = filt(r, &f, &why);
  if (fr == 0) { fail(why); return; }
  const char *g = get(r, "group");
  const int day = !g || strcmp(g, "day") == 0;
  if (g && !day && strcmp(g, "hour") != 0) { fail("group: day or hour"); return; }
  if (!day && f.to - f.from > 31 * 86400) { fail("by the hour: 31 days at most"); return; }
  sqlite3_stmt *st = prep(day
    ? "SELECT h.hour/24*86400, coalesce(b.name,''), m.name, sum(h.n_spots),"
      " CASE WHEN sum(h.snr_n) THEN sum(h.snr_sum)/10.0/sum(h.snr_n) END,"
      " CASE WHEN sum(h.phase_n) THEN sum(h.phase_sum)/10.0/sum(h.phase_n) END"
      " FROM hourly h JOIN dict m ON m.id=h.mode_id LEFT JOIN dict b ON b.id=h.band_id"
      " WHERE (?1=0 OR h.band_id=?1) AND (?2=0 OR h.mode_id=?2) AND h.hour BETWEEN ?3/3600 AND ?4/3600"
      " GROUP BY h.hour/24, h.band_id, h.mode_id ORDER BY 1 LIMIT 20000"
    : "SELECT h.hour*3600, coalesce(b.name,''), m.name, h.n_spots,"
      " CASE WHEN h.snr_n THEN h.snr_sum/10.0/h.snr_n END,"
      " CASE WHEN h.phase_n THEN h.phase_sum/10.0/h.phase_n END"
      " FROM hourly h JOIN dict m ON m.id=h.mode_id LEFT JOIN dict b ON b.id=h.band_id"
      " WHERE (?1=0 OR h.band_id=?1) AND (?2=0 OR h.mode_id=?2) AND h.hour BETWEEN ?3/3600 AND ?4/3600"
      " ORDER BY 1 LIMIT 20000");
  if (!st) { fail("the database could not answer"); return; }
  sqlite3_bind_int64(st, 1, fr < 0 ? -1 : f.band);
  sqlite3_bind_int64(st, 2, fr < 0 ? -1 : f.mode);
  sqlite3_bind_int64(st, 3, f.from);
  sqlite3_bind_int64(st, 4, f.to);
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"cols\":[\"t\",\"band\",\"mode\",\"spots\",\"snr_db\",\"phase_db\"],\"rows\":");
  int rc;
  rows(&b, st, 6, &rc, NULL);
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) { free(b.s); fail(step_err(rc)); return; }
  b_str(&b, "}");
  answer(&b);
}

static int64_t file_size(const char *path) {
  struct stat sb;
  return stat(path, &sb) == 0 ? (int64_t)sb.st_size : 0;
}

static const char *g_dir;

static void v_info(void) {
  Buf b = { 0 };
  char p[PATH_MAX];
  snprintf(p, sizeof(p), "%s/spots.db", g_dir);
  const int64_t sb = file_size(p);
  snprintf(p, sizeof(p), "%s/spots.db-wal", g_dir);
  const int64_t sw = file_size(p);
  const int64_t ns = meta_int("n_spots");
  b_fmt(&b, "{\"ok\":true,\"spots\":%lld,\"calls\":%lld,\"oldest_t\":%lld,\"updated_t\":%lld,"
            "\"bytes\":%lld,\"wal_bytes\":%lld,\"bytes_per_spot\":",
        (long long)ns, (long long)meta_int("n_calls"), (long long)meta_int("oldest_t"),
        (long long)meta_int("updated_t"), (long long)sb, (long long)sw);
  if (ns > 0) { b_fmt(&b, "%.1f", (double)sb / (double)ns); } else { b_str(&b, "null"); }
  /* the same spots as the text archive's lines would take (a fair line:
   * its fields as [archive] writes them) — the database's own "ratio" */
  sqlite3_stmt *st = prep("SELECT avg(19 + length(printf('%.1f', s.freq/1000.0)) + length(c.call) + length(m.name)"
                          " + length(coalesce(s.snr/10,0)) + length(coalesce(s.speed/10,0)) + 4 + 6 + 7)"
                          " FROM (SELECT * FROM spots ORDER BY id DESC LIMIT 2000) s"
                          " JOIN calls c ON c.id=s.call_id JOIN dict m ON m.id=s.mode_id");
  double txt = 0;
  if (st && sqlite3_step(st) == SQLITE_ROW) { txt = sqlite3_column_double(st, 0); }
  sqlite3_finalize(st);
  b_str(&b, ",\"text_bytes_per_spot\":");
  if (txt > 0) { b_fmt(&b, "%.1f", txt); } else { b_str(&b, "null"); }
  /* the packed days: their spots, blocks, bytes — and the columns before zlib */
  st = prep("SELECT count(*), coalesce(sum(n),0), coalesce(sum(length(z)),0), coalesce(sum(raw),0) FROM blocks");
  if (st && sqlite3_step(st) == SQLITE_ROW) {
    const int64_t nb = sqlite3_column_int64(st, 0), pn = sqlite3_column_int64(st, 1),
                  zb = sqlite3_column_int64(st, 2), rb = sqlite3_column_int64(st, 3);
    b_fmt(&b, ",\"packed\":{\"blocks\":%lld,\"spots\":%lld,\"bytes\":%lld,\"raw_bytes\":%lld",
          (long long)nb, (long long)pn, (long long)zb, (long long)rb);
    sqlite3_finalize(st);
    st = prep("SELECT count(*) FROM block_calls");
    b_str(&b, ",\"call_rows\":");
    if (st && sqlite3_step(st) == SQLITE_ROW) { b_col(&b, st, 0); } else { b_str(&b, "null"); }
    b_str(&b, ",\"bytes_per_spot\":");
    if (pn) { b_fmt(&b, "%.1f", (double)zb / (double)pn); } else { b_str(&b, "null"); }
    b_str(&b, "}");
  }
  sqlite3_finalize(st);
  st = prep("SELECT count(*) FROM spots");
  b_str(&b, ",\"live_spots\":");
  if (st && sqlite3_step(st) == SQLITE_ROW) { b_col(&b, st, 0); } else { b_str(&b, "null"); }
  sqlite3_finalize(st);
  b_str(&b, ",\"hourly_rows\":");
  st = prep("SELECT count(*) FROM hourly");
  if (st && sqlite3_step(st) == SQLITE_ROW) { b_col(&b, st, 0); } else { b_str(&b, "null"); }
  sqlite3_finalize(st);
  if (manager && has_analysis) {
    snprintf(p, sizeof(p), "%s/analysis.db", g_dir);
    const int64_t ab = file_size(p);
    snprintf(p, sizeof(p), "%s/analysis.db-wal", g_dir);
    b_fmt(&b, ",\"analysis\":{\"bytes\":%lld,\"wal_bytes\":%lld", (long long)ab, (long long)file_size(p));
    static const char *const Q[][2] = {
      { "spot_ctx", "SELECT count(*) FROM a.spot_ctx" },
      { "events", "SELECT count(*) FROM a.events" },
      { "configs", "SELECT count(*) FROM a.config" },
      { "sessions", "SELECT count(*) FROM a.sessions" },
      { "phase_states", "SELECT count(*) FROM a.phase_state" },
      { "z_bytes", "SELECT (SELECT coalesce(sum(length(z)),0) FROM a.phase_state) + (SELECT coalesce(sum(length(z)),0) FROM a.config)" },
      { "raw_bytes", "SELECT (SELECT coalesce(sum(n),0) FROM a.phase_state) + (SELECT coalesce(sum(n),0) FROM a.config)" },
    };
    for (size_t i = 0; i < sizeof(Q) / sizeof(Q[0]); i++) {
      b_fmt(&b, ",\"%s\":", Q[i][0]);
      st = prep(Q[i][1]);
      if (st && sqlite3_step(st) == SQLITE_ROW) { b_col(&b, st, 0); } else { b_str(&b, "null"); }
      sqlite3_finalize(st);
    }
    b_str(&b, "}");
  }
  b_str(&b, "}");
  answer(&b);
}

/* ---- the manager's ------------------------------------------------------------------- */

static char *unz(const void *z, int zn, int64_t n) {
  if (n <= 0 || n > (8 << 20) || zn <= 0) { return NULL; }
  uLongf out = (uLongf)n;
  char *s = malloc((size_t)n + 1);
  if (!s) { return NULL; }
  if (uncompress((Bytef *)s, &out, z, (uLong)zn) != Z_OK) { free(s); return NULL; }
  s[out] = '\0';
  return s;
}

static int has_cand(void);

static void v_spot(const Req *r) {
  int64_t id;
  if (!get_int(r, "id", -1, 1, INT64_MAX, &id) || id < 1) { fail("id: a spot's"); return; }
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"cols\":[" SPOT_COLS "],\"spot\":");
  /* the live row, else the packed block whose ids span it */
  Row x;
  int found = 0, rc = SQLITE_DONE;
  sqlite3_stmt *st = prep(ROW_SEL " WHERE s.id=?1");
  if (st) {
    sqlite3_bind_int64(st, 1, id);
    if (sqlite3_step(st) == SQLITE_ROW) { row_of(st, &x); found = 1; }
  }
  sqlite3_finalize(st);
  st = found ? NULL : prep("SELECT b.id, b.band_id, b.mode_id, b.t0, b.t1, b.z FROM blocks b WHERE b.id0 <= ?1 AND b.id1 >= ?1");
  if (st) {
    sqlite3_bind_int64(st, 1, id);
    const RowF rf = { NULL, NULL, 0, INT64_MAX, -999, 999, 0, 2, INT64_MAX, INT64_MAX };
    while (!found && sqlite3_step(st) == SQLITE_ROW) {
      Rows a = { 0 };
      block_rows(st, &rf, &a, NULL, NULL);
      for (size_t i = 0; i < a.n && !found; i++) { if (a.v[i].r.id == id) { x = a.v[i]; found = 1; } }
      free(a.v);
    }
  }
  sqlite3_finalize(st);
  if (!found) { free(b.s); fail("no such spot"); return; }
  names_reset();
  const int64_t t = x.r.t;
  char band[24];
  snprintf(band, sizeof(band), "%s", name_of(0, x.band));
  b_str(&b, "[");
  b_row(&b, &x);
  b_str(&b, "]");
  if (has_analysis) {
    st = prep("SELECT e.name, x.name, c.score, c.gate_p, c.hearings, c.reports, c.cq, c.addressed, c.snr2_db,"
              " c.snr2_a_db, c.snr2_b_db, c.ab_deg, c.ab_meter_db, c.phase_meter_db FROM a.spot_ctx c"
              " LEFT JOIN dict e ON e.id=c.engine_id LEFT JOIN dict x ON x.id=c.extractor_id WHERE c.spot_id=?1");
    b_str(&b, ",\"ctx_cols\":[\"engine\",\"extractor\",\"score\",\"gate_p\",\"hearings\",\"reports\",\"cq\","
              "\"addressed\",\"snr2_db\",\"snr2_a_db\",\"snr2_b_db\",\"ab_deg\",\"ab_meter_db\",\"phase_meter_db\"],\"ctx\":");
    if (st) {
      sqlite3_bind_int64(st, 1, id);
      rows(&b, st, 14, &rc, NULL);
    } else { b_str(&b, "[]"); }
    sqlite3_finalize(st);
    /* the config that held then, and the session */
    st = prep("SELECT c.id, c.t, c.origin, c.diff, s.version FROM a.config c LEFT JOIN a.sessions s ON s.id=c.session_id"
              " WHERE c.t <= ?1 ORDER BY c.t DESC, c.id DESC LIMIT 1");
    b_str(&b, ",\"config\":");
    if (st) {
      sqlite3_bind_int64(st, 1, t);
      rows(&b, st, 5, &rc, NULL);
    } else { b_str(&b, "[]"); }
    sqlite3_finalize(st);
    /* its band's events ±10 min, and the receiver's */
    st = prep("SELECT t, band, kind, json FROM a.events WHERE t BETWEEN ?1 AND ?2 AND (band=?3 OR band IS NULL)"
              " AND kind != 'digi' ORDER BY t LIMIT 100");
    b_str(&b, ",\"events\":");
    if (st) {
      sqlite3_bind_int64(st, 1, (t - 600) * 1000);
      sqlite3_bind_int64(st, 2, (t + 600) * 1000);
      sqlite3_bind_text(st, 3, band, -1, SQLITE_STATIC);
      rows(&b, st, 4, &rc, NULL);
    } else { b_str(&b, "[]"); }
    sqlite3_finalize(st);
    if (has_cand()) {             /* what was read of this call but not spotted, ±30 min */
      st = prep("SELECT t, band, mode, freq, why, a, b FROM a.candidates WHERE call=?1 AND t BETWEEN ?2 AND ?3"
                " ORDER BY t LIMIT 100");
      b_str(&b, ",\"candidates\":");
      if (st) {
        sqlite3_bind_text(st, 1, name_of(1, x.r.call_id), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(st, 2, (t - 1800) * 1000);
        sqlite3_bind_int64(st, 3, (t + 1800) * 1000);
        rows(&b, st, 7, &rc, NULL);
      } else { b_str(&b, "[]"); }
      sqlite3_finalize(st);
    }
  }
  if (rc != SQLITE_DONE) { free(b.s); fail(step_err(rc)); return; }
  b_str(&b, "}");
  answer(&b);
}

static void v_config(const Req *r) {
  if (!has_analysis) { fail("no analysis.db"); return; }
  int64_t id, at;
  if (!get_int(r, "id", 0, 0, INT64_MAX, &id) || !get_int(r, "at", 0, 0, INT64_C(4102444800), &at) ||
      (!id && !at)) {
    fail("id or at");
    return;
  }
  sqlite3_stmt *st = prep(id ? "SELECT id, t, origin, diff, z, n FROM a.config WHERE id=?1"
                             : "SELECT id, t, origin, diff, z, n FROM a.config WHERE t <= ?1 ORDER BY t DESC, id DESC LIMIT 1");
  if (!st) { fail("the database could not answer"); return; }
  sqlite3_bind_int64(st, 1, id ? id : at);
  const int rc = sqlite3_step(st);
  if (rc != SQLITE_ROW) { sqlite3_finalize(st); fail(rc == SQLITE_DONE ? "no config then" : step_err(rc)); return; }
  char *text = unz(sqlite3_column_blob(st, 4), sqlite3_column_bytes(st, 4), sqlite3_column_int64(st, 5));
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"id\":");
  b_col(&b, st, 0);
  b_str(&b, ",\"t\":");
  b_col(&b, st, 1);
  b_str(&b, ",\"origin\":");
  b_col(&b, st, 2);
  b_str(&b, ",\"diff\":");
  b_col(&b, st, 3);
  b_str(&b, ",\"text\":");
  if (text) { b_jstr(&b, text); } else { b_str(&b, "null"); }
  b_str(&b, "}");
  free(text);
  sqlite3_finalize(st);
  answer(&b);
}

static void v_configs(void) {
  if (!has_analysis) { fail("no analysis.db"); return; }
  sqlite3_stmt *st = prep("SELECT c.id, c.t, c.origin, s.version, c.diff FROM a.config c"
                          " LEFT JOIN a.sessions s ON s.id=c.session_id ORDER BY c.id DESC LIMIT 500");
  if (!st) { fail("the database could not answer"); return; }
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"cols\":[\"id\",\"t\",\"origin\",\"version\",\"diff\"],\"rows\":");
  int rc;
  rows(&b, st, 5, &rc, NULL);
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) { free(b.s); fail(step_err(rc)); return; }
  b_str(&b, "}");
  answer(&b);
}

/* what the decoders read but did not spot ([db] candidates) */
static int has_cand(void) {
  if (!has_analysis) { return 0; }
  sqlite3_stmt *st = prep("SELECT 1 FROM a.sqlite_master WHERE name='candidates'");
  const int ok = st && sqlite3_step(st) == SQLITE_ROW;
  sqlite3_finalize(st);
  return ok;
}

static void v_candidates(const Req *r) {
  if (!has_cand()) { fail("no candidates kept ([db] candidates)"); return; }
  int64_t from, to, limit;
  const char *band = get(r, "band"), *why = get(r, "why"), *call = get(r, "call");
  char lo[24] = "", hi[24] = "";
  int exact = 0;
  if (call && call[0] && !call_pattern(call, lo, hi, &exact, 1)) { fail("a call: letters, digits, / and one * at its end"); return; }
  if (!get_int(r, "from", 0, 0, INT64_C(4102444800), &from) ||
      !get_int(r, "to", INT64_C(4102444800), 0, INT64_C(4102444800), &to) ||
      !get_int(r, "limit", 200, 1, 2000, &limit)) {
    fail("a parameter is out of its range");
    return;
  }
  sqlite3_stmt *st = prep("SELECT t, call, band, mode, freq, why, a, b FROM a.candidates WHERE t BETWEEN ?1*1000 AND ?2*1000"
                          " AND (?3 IS NULL OR band=?3) AND (?4 IS NULL OR why=?4)"
                          " AND (?5 IS NULL OR (?7 AND call=?5) OR (NOT ?7 AND call >= ?5 AND call < ?6))"
                          " ORDER BY t DESC LIMIT ?8");
  if (!st) { fail("the database could not answer"); return; }
  sqlite3_bind_int64(st, 1, from);
  sqlite3_bind_int64(st, 2, to);
  if (band) { sqlite3_bind_text(st, 3, band, -1, SQLITE_STATIC); }
  if (why) { sqlite3_bind_text(st, 4, why, -1, SQLITE_STATIC); }
  if (lo[0]) { sqlite3_bind_text(st, 5, lo, -1, SQLITE_STATIC); sqlite3_bind_text(st, 6, hi, -1, SQLITE_STATIC); }
  sqlite3_bind_int(st, 7, exact);
  sqlite3_bind_int64(st, 8, limit);
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"cols\":[\"t_ms\",\"call\",\"band\",\"mode\",\"hz\",\"why\",\"a\",\"b\"],\"rows\":");
  int rc;
  rows(&b, st, 8, &rc, NULL);
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) { free(b.s); fail(step_err(rc)); return; }
  /* and the reasons over the range, counted */
  st = prep("SELECT why, count(*) FROM a.candidates WHERE t BETWEEN ?1*1000 AND ?2*1000 AND (?3 IS NULL OR band=?3)"
            " GROUP BY why ORDER BY 2 DESC LIMIT 50");
  b_str(&b, ",\"by_why\":");
  if (st) {
    sqlite3_bind_int64(st, 1, from);
    sqlite3_bind_int64(st, 2, to);
    if (band) { sqlite3_bind_text(st, 3, band, -1, SQLITE_STATIC); }
    rows(&b, st, 2, &rc, NULL);
  } else { b_str(&b, "[]"); rc = SQLITE_DONE; }
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) { free(b.s); fail(step_err(rc)); return; }
  b_str(&b, "}");
  answer(&b);
}

static void v_events(const Req *r) {
  if (!has_analysis) { fail("no analysis.db"); return; }
  int64_t from, to, limit;
  const char *band = get(r, "band"), *kind = get(r, "kind");
  if (!get_int(r, "from", 0, 0, INT64_C(4102444800), &from) ||
      !get_int(r, "to", INT64_C(4102444800), 0, INT64_C(4102444800), &to) ||
      !get_int(r, "limit", 200, 1, 2000, &limit)) {
    fail("a parameter is out of its range");
    return;
  }
  sqlite3_stmt *st = prep("SELECT t, band, kind, json FROM a.events WHERE t BETWEEN ?1*1000 AND ?2*1000"
                          " AND (?3 IS NULL OR band=?3) AND (?4 IS NULL OR kind=?4) ORDER BY t DESC LIMIT ?5");
  if (!st) { fail("the database could not answer"); return; }
  sqlite3_bind_int64(st, 1, from);
  sqlite3_bind_int64(st, 2, to);
  if (band) { sqlite3_bind_text(st, 3, band, -1, SQLITE_STATIC); }
  if (kind) { sqlite3_bind_text(st, 4, kind, -1, SQLITE_STATIC); }
  sqlite3_bind_int64(st, 5, limit);
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"cols\":[\"t_ms\",\"band\",\"kind\",\"json\"],\"rows\":");
  int rc;
  rows(&b, st, 4, &rc, NULL);
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) { free(b.s); fail(step_err(rc)); return; }
  b_str(&b, "}");
  answer(&b);
}

/* ---- the start ------------------------------------------------------------------------- */

static int open_db(const char *dir) {
  char uri[PATH_MAX + 32];
  snprintf(uri, sizeof(uri), "file:%s/spots.db?mode=ro", dir);
  if (sqlite3_open_v2(uri, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX, NULL) != SQLITE_OK) {
    fprintf(stderr, "dbq: %s: %s\n", uri, db ? sqlite3_errmsg(db) : "out of memory");
    return 0;
  }
  sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, NULL);
  sqlite3_db_config(db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, NULL);
  sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0, NULL);
  sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_TRIGGER, 0, NULL);
  sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_VIEW, 0, NULL);
  sqlite3_busy_timeout(db, 1000);
  char p[PATH_MAX];
  snprintf(p, sizeof(p), "%s/analysis.db", dir);
  if (manager && access(p, R_OK) == 0) {
    char a[PATH_MAX + 64];
    snprintf(a, sizeof(a), "ATTACH 'file:%s?mode=ro' AS a", p);   /* dir: ours, no quote in it (checked) */
    has_analysis = sqlite3_exec(db, a, NULL, NULL, NULL) == SQLITE_OK;
  }
  sqlite3_exec(db, "PRAGMA query_only=1; PRAGMA temp_store=MEMORY; PRAGMA cache_size=-16000;", NULL, NULL, NULL);
  /* the limits: no statement of ours comes near them, anything else does */
  sqlite3_limit(db, SQLITE_LIMIT_LENGTH, 4 << 20);
  sqlite3_limit(db, SQLITE_LIMIT_SQL_LENGTH, 4096);
  sqlite3_limit(db, SQLITE_LIMIT_COLUMN, 64);
  sqlite3_limit(db, SQLITE_LIMIT_EXPR_DEPTH, 64);
  sqlite3_limit(db, SQLITE_LIMIT_COMPOUND_SELECT, 4);
  sqlite3_limit(db, SQLITE_LIMIT_FUNCTION_ARG, 8);
  sqlite3_limit(db, SQLITE_LIMIT_ATTACHED, has_analysis ? 1 : 0);
  sqlite3_limit(db, SQLITE_LIMIT_LIKE_PATTERN_LENGTH, 32);
  sqlite3_limit(db, SQLITE_LIMIT_VARIABLE_NUMBER, 16);
  sqlite3_limit(db, SQLITE_LIMIT_TRIGGER_DEPTH, 1);
  sqlite3_limit(db, SQLITE_LIMIT_WORKER_THREADS, 0);
  /* open the WAL and its index now, before the walls */
  if (sqlite3_exec(db, "SELECT count(*) FROM meta", NULL, NULL, NULL) != SQLITE_OK) {
    fprintf(stderr, "dbq: %s\n", sqlite3_errmsg(db));
    return 0;
  }
  if (has_analysis) { sqlite3_exec(db, "SELECT count(*) FROM a.sessions", NULL, NULL, NULL); }
  sqlite3_progress_handler(db, 1000, progress, NULL);
  return 1;
}

static int sandbox(const char *dir) {
  static char paths[8][PATH_MAX];
  const char *rd[8] = { 0 }, *wr[4] = { 0 };
  int nr = 0, nw = 0, k = 0;
  const char *names[] = { "spots.db", "spots.db-wal", "analysis.db", "analysis.db-wal" };
  for (int i = 0; i < 4; i++) {
    if (i >= 2 && !has_analysis) { break; }
    snprintf(paths[k], PATH_MAX, "%s/%s", dir, names[i]);
    if (access(paths[k], F_OK) == 0) { rd[nr++] = paths[k]; }
    k++;
  }
  const char *shm[] = { "spots.db-shm", "analysis.db-shm" };
  for (int i = 0; i < 2; i++) {
    if (i == 1 && !has_analysis) { break; }
    snprintf(paths[k], PATH_MAX, "%s/%s", dir, shm[i]);
    if (access(paths[k], F_OK) == 0) { wr[nw++] = paths[k]; }
    k++;
  }
  rd[nr++] = "/dev/urandom";
  SkimSandboxResult res;
  const int rc = skim_sandbox_enter(rd, wr, MEM_MB, &res);
  /* what came up goes to the parent's log (stderr) once */
  fprintf(stderr, "dbq: %s, sandbox: limits %s, Landlock %s (ABI %d), seccomp %s\n",
          manager ? "manager" : "public", res.limits > 0 ? "on" : "FAILED",
          res.landlock > 0 ? "on" : res.landlock == 0 ? "not in this kernel" : "FAILED", res.landlock_abi,
          res.seccomp > 0 ? "on" : res.seccomp == 0 ? "not on this architecture" : "FAILED");
  return rc == 0;
}

static int self_test(const char *what, const char *dir) {
  if (strcmp(what, "socket") == 0) {
    const int s = socket(AF_INET, SOCK_STREAM, 0);    /* seccomp kills us here */
    printf("socket: %d (should never print)\n", s);
    return 1;
  }
  if (strcmp(what, "exec") == 0) {
    execl("/bin/true", "true", (char *)NULL);
    printf("exec: returned (should never print)\n");
    return 1;
  }
  if (strcmp(what, "files") == 0) {
    char p[PATH_MAX];
    const char *probe[] = { "analysis.db", "../../.bashrc", NULL };
    for (int i = 0; probe[i]; i++) {
      snprintf(p, sizeof(p), "%s/%s", dir, probe[i]);
      const int fd = open(p, O_RDONLY);
      printf("%s: %s\n", probe[i], fd >= 0 ? "OPENED" : strerror(errno));
      if (fd >= 0) { close(fd); }
    }
    const int fd = open("/etc/passwd", O_RDONLY);
    printf("/etc/passwd: %s\n", fd >= 0 ? "OPENED" : strerror(errno));
    snprintf(p, sizeof(p), "%s/spots.db", dir);
    const int w = open(p, O_WRONLY);
    printf("spots.db for writing: %s\n", w >= 0 ? "OPENED" : strerror(errno));
    fflush(stdout);
    return 0;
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
  if (!dir || !role || (strcmp(role, "public") != 0 && strcmp(role, "manager") != 0) ||
      strchr(dir, '\'') || dir[0] != '/' || strlen(dir) > PATH_MAX - 64) {
    fprintf(stderr, "usage: ionospotter-dbq --dir /ABSOLUTE/DIR --role public|manager\n");
    return 2;
  }
  manager = strcmp(role, "manager") == 0;
  if (!open_db(dir)) { return 3; }
  g_dir = dir;
  if (!sandbox(dir)) { fprintf(stderr, "dbq: the sandbox failed — not answering\n"); return 4; }
  if (test) { return self_test(test, dir); }
  char line[LINE_MAX_B + 2];
  while (fgets(line, sizeof(line), stdin)) {
    const size_t n = strlen(line);
    if (n && line[n - 1] != '\n' && !feof(stdin)) {   /* too long: the rest of it goes */
      int c;
      while ((c = getchar()) != EOF && c != '\n') { }
      fail("the request is too long");
      continue;
    }
    line[strcspn(line, "\r\n")] = '\0';
    Req r;
    if (!parse(line, &r)) { fail("not a request"); continue; }
    deadline_ms = now_ms() + QUERY_MS;
    if (strcmp(r.verb, "COUNTS") == 0) { v_counts(&r); }
    else if (strcmp(r.verb, "SEARCH") == 0) { v_search(&r); }
    else if (strcmp(r.verb, "CALL") == 0) { v_call(&r); }
    else if (strcmp(r.verb, "STATS") == 0) { v_stats(&r); }
    else if (strcmp(r.verb, "SUMMARY") == 0) { v_summary(&r); }
    else if (strcmp(r.verb, "INFO") == 0) { v_info(); }
    else if (strcmp(r.verb, "PING") == 0) { fputs("{\"ok\":true}\n", stdout); fflush(stdout); }
    else if (manager && strcmp(r.verb, "SPOT") == 0) { v_spot(&r); }
    else if (manager && strcmp(r.verb, "CONFIG") == 0) { v_config(&r); }
    else if (manager && strcmp(r.verb, "CONFIGS") == 0) { v_configs(); }
    else if (manager && strcmp(r.verb, "EVENTS") == 0) { v_events(&r); }
    else if (manager && strcmp(r.verb, "CANDIDATES") == 0) { v_candidates(&r); }
    else { fail("no such request"); }
  }
  sqlite3_close(db);
  return 0;
}
