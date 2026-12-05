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
 *   SEARCH  [call band mode from to snr_min phased nocq before_t before_id limit]
 *   CALL    call
 *   STATS   from to [group=day|hour band mode]
 *   INFO
 *   and for the manager only: SPOT id · CONFIG id|at · CONFIGS · EVENTS [band kind from to limit]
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

#define LINE_MAX_B   1024
#define VAL_MAX      40
#define NPARAM_MAX   16
#define QUERY_MS     2500
#define ANSWER_MAX   (2 << 20)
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
  sqlite3_stmt *sc = prep("SELECT count(DISTINCT call_id) FROM spots WHERE (?1=0 OR band_id=?1)"
                          " AND (?2=0 OR mode_id=?2) AND t BETWEEN ?3 AND ?4");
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
  int64_t snr_min, phased, nocq, before_t, before_id, limit;
  if (!get_int(r, "snr_min", -999, -999, 999, &snr_min) || !get_int(r, "phased", 0, 0, 1, &phased) ||
      !get_int(r, "nocq", 2, 0, 2, &nocq) ||
      !get_int(r, "before_t", INT64_MAX, 0, INT64_MAX, &before_t) ||
      !get_int(r, "before_id", INT64_MAX, 0, INT64_MAX, &before_id) ||
      !get_int(r, "limit", 50, 1, manager ? 1000 : 200, &limit)) {
    fail("a parameter is out of its range");
    return;
  }
  char lo[24] = "", hi[24] = "";
  int exact = 0;
  const char *call = get(r, "call");
  if (call && call[0] && !call_pattern(call, lo, hi, &exact, manager ? 1 : 2)) {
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
  /* one statement from constants; the call's part picks the index */
  static const char *const WHERE =
    " AND (?1=0 OR s.band_id=?1) AND (?2=0 OR s.mode_id=?2) AND s.t BETWEEN ?3 AND ?4"
    " AND (?5<=-999 OR s.snr >= ?5*10) AND (?6=0 OR s.flags & 2)"
    " AND (?7=2 OR (?7=1 AND s.flags & 1) OR (?7=0 AND NOT s.flags & 1))"
    " AND (s.t < ?8 OR (s.t = ?8 AND s.id < ?9))"
    " ORDER BY s.t DESC, s.id DESC LIMIT ?10";
  char sql[1024];
  if (!call || !call[0]) {
    snprintf(sql, sizeof(sql), "%s WHERE 1%s", SPOT_SEL, WHERE);
  } else if (exact) {
    snprintf(sql, sizeof(sql), "%s WHERE s.call_id=(SELECT id FROM calls WHERE call=?11)%s", SPOT_SEL, WHERE);
  } else {
    snprintf(sql, sizeof(sql), "%s WHERE s.call_id IN (SELECT id FROM calls WHERE call >= ?11 AND call < ?12)%s",
             SPOT_SEL, WHERE);
  }
  sqlite3_stmt *st = prep(sql);
  if (!st) { free(b.s); fail("the database could not answer"); return; }
  sqlite3_bind_int64(st, 1, f.band);
  sqlite3_bind_int64(st, 2, f.mode);
  sqlite3_bind_int64(st, 3, f.from);
  sqlite3_bind_int64(st, 4, f.to);
  sqlite3_bind_int64(st, 5, snr_min);
  sqlite3_bind_int64(st, 6, phased);
  sqlite3_bind_int64(st, 7, nocq);
  sqlite3_bind_int64(st, 8, before_t);
  sqlite3_bind_int64(st, 9, before_id);
  sqlite3_bind_int64(st, 10, limit + 1);       /* one more: is there a next page */
  if (call && call[0]) { sqlite3_bind_text(st, 11, lo, -1, SQLITE_STATIC); }
  if (call && call[0] && !exact) { sqlite3_bind_text(st, 12, hi, -1, SQLITE_STATIC); }
  /* rows, at most limit of them */
  int rc;
  int64_t n = 0;
  b_str(&b, "[");
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    if (n == limit) { n++; break; }
    b_str(&b, n++ ? ",[" : "[");
    for (int i = 0; i < 15; i++) {
      if (i) { b_str(&b, ","); }
      b_col(&b, st, i);
    }
    b_str(&b, "]");
  }
  sqlite3_finalize(st);
  if (rc != SQLITE_ROW && rc != SQLITE_DONE) { free(b.s); fail(step_err(rc)); return; }
  b_fmt(&b, "],\"more\":%s}", n > limit ? "true" : "false");
  answer(&b);
}

static void v_call(const Req *r) {
  const char *call = get(r, "call");
  char lo[24], hi[24];
  int exact = 0;
  if (!call || !call_pattern(call, lo, hi, &exact, 99) || !exact) { fail("a call, whole"); return; }
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"call\":");
  b_jstr(&b, lo);
  int rc = SQLITE_DONE;
  sqlite3_stmt *st = prep("SELECT count(*), min(s.t), max(s.t) FROM spots s"
                          " WHERE s.call_id=(SELECT id FROM calls WHERE call=?1)");
  if (st) {
    sqlite3_bind_text(st, 1, lo, -1, SQLITE_STATIC);
    if ((rc = sqlite3_step(st)) == SQLITE_ROW) {
      b_str(&b, ",\"n\":");
      b_col(&b, st, 0);
      b_str(&b, ",\"first_t\":");
      b_col(&b, st, 1);
      b_str(&b, ",\"last_t\":");
      b_col(&b, st, 2);
      rc = SQLITE_DONE;
    }
    sqlite3_finalize(st);
  }
  /* band × mode: spots, mean SNR, mean phasing gain, the last */
  st = prep("SELECT coalesce(b.name,''), m.name, count(*), avg(s.snr)/10.0, avg(s.phase_db)/10.0, max(s.t)"
            " FROM spots s JOIN dict m ON m.id=s.mode_id LEFT JOIN dict b ON b.id=s.band_id"
            " WHERE s.call_id=(SELECT id FROM calls WHERE call=?1) GROUP BY s.band_id, s.mode_id"
            " ORDER BY 3 DESC LIMIT 100");
  if (st && rc == SQLITE_DONE) {
    sqlite3_bind_text(st, 1, lo, -1, SQLITE_STATIC);
    b_str(&b, ",\"by\":");
    rows(&b, st, 6, &rc, NULL);
  }
  sqlite3_finalize(st);
  /* the hours of the day (UTC) it was heard */
  st = prep("SELECT (s.t/3600)%24, count(*) FROM spots s"
            " WHERE s.call_id=(SELECT id FROM calls WHERE call=?1) GROUP BY 1 ORDER BY 1");
  if (st && rc == SQLITE_DONE) {
    sqlite3_bind_text(st, 1, lo, -1, SQLITE_STATIC);
    b_str(&b, ",\"hours\":");
    rows(&b, st, 2, &rc, NULL);
  }
  sqlite3_finalize(st);
  st = prep(SPOT_SEL " WHERE s.call_id=(SELECT id FROM calls WHERE call=?1) ORDER BY s.t DESC LIMIT 20");
  if (st && rc == SQLITE_DONE) {
    sqlite3_bind_text(st, 1, lo, -1, SQLITE_STATIC);
    b_str(&b, ",\"cols\":[" SPOT_COLS "],\"recent\":");
    rows(&b, st, 15, &rc, NULL);
  }
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) { free(b.s); fail(step_err(rc)); return; }
  b_str(&b, "}");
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

static void v_spot(const Req *r) {
  int64_t id;
  if (!get_int(r, "id", -1, 1, INT64_MAX, &id) || id < 1) { fail("id: a spot's"); return; }
  Buf b = { 0 };
  b_str(&b, "{\"ok\":true,\"cols\":[" SPOT_COLS "],\"spot\":");
  sqlite3_stmt *st = prep(SPOT_SEL " WHERE s.id=?1");
  int rc = SQLITE_ERROR;
  int64_t t = 0, n = 0;
  char band[24] = "";
  if (st) {
    sqlite3_bind_int64(st, 1, id);
    if (sqlite3_step(st) == SQLITE_ROW) {
      t = sqlite3_column_int64(st, 1);
      snprintf(band, sizeof(band), "%s", (const char *)sqlite3_column_text(st, 4));
      sqlite3_reset(st);
      rows(&b, st, 15, &rc, &n);
    }
  }
  sqlite3_finalize(st);
  if (!n) { free(b.s); fail("no such spot"); return; }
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
    else if (strcmp(r.verb, "INFO") == 0) { v_info(); }
    else if (strcmp(r.verb, "PING") == 0) { fputs("{\"ok\":true}\n", stdout); fflush(stdout); }
    else if (manager && strcmp(r.verb, "SPOT") == 0) { v_spot(&r); }
    else if (manager && strcmp(r.verb, "CONFIG") == 0) { v_config(&r); }
    else if (manager && strcmp(r.verb, "CONFIGS") == 0) { v_configs(); }
    else if (manager && strcmp(r.verb, "EVENTS") == 0) { v_events(&r); }
    else { fail("no such request"); }
  }
  sqlite3_close(db);
  return 0;
}
