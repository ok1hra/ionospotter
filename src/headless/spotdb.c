/* spotdb.c — see spotdb.h. Part of IonoSpotter. GPL-3.0-or-later. */
#include "spotdb.h"

#include <errno.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <math.h>
#include <sqlite3.h>
#include <string.h>
#include <unistd.h>

#define BATCH_MAX   2000                  /* spots a transaction, at most      */
#define BATCH_WAIT  (2 * G_TIME_SPAN_SECOND)
#define RECOUNT_S   600                   /* the totals counted again          */
#define RETAIN_S    3600                  /* old spots let go, this often      */
#define DB_VERSION  "1"

static const char SCHEMA[] =
  "CREATE TABLE IF NOT EXISTS meta(k TEXT PRIMARY KEY, v TEXT NOT NULL) STRICT;"
  "CREATE TABLE IF NOT EXISTS calls(id INTEGER PRIMARY KEY, call TEXT NOT NULL UNIQUE) STRICT;"
  "CREATE TABLE IF NOT EXISTS dict(id INTEGER PRIMARY KEY, kind INTEGER NOT NULL,"
  " name TEXT NOT NULL, UNIQUE(kind, name)) STRICT;"
  "CREATE TABLE IF NOT EXISTS spots(id INTEGER PRIMARY KEY, t INTEGER NOT NULL,"
  " call_id INTEGER NOT NULL, freq INTEGER NOT NULL, band_id INTEGER NOT NULL,"
  " mode_id INTEGER NOT NULL, snr INTEGER, speed INTEGER, src_id INTEGER NOT NULL,"
  " flags INTEGER NOT NULL, phase_db INTEGER, phase_a_db INTEGER, ab_db INTEGER,"
  " share_a INTEGER, msg TEXT) STRICT;"
  "CREATE INDEX IF NOT EXISTS spots_t ON spots(t);"
  "CREATE INDEX IF NOT EXISTS spots_call ON spots(call_id, t);"
  "CREATE INDEX IF NOT EXISTS spots_bm ON spots(band_id, mode_id, t);"
  "CREATE TABLE IF NOT EXISTS hourly(hour INTEGER NOT NULL, band_id INTEGER NOT NULL,"
  " mode_id INTEGER NOT NULL, n_spots INTEGER NOT NULL, snr_sum INTEGER NOT NULL,"
  " snr_n INTEGER NOT NULL, phase_sum INTEGER NOT NULL, phase_n INTEGER NOT NULL,"
  " PRIMARY KEY(hour, band_id, mode_id)) STRICT, WITHOUT ROWID;";

static const char SCHEMA_A[] =
  "CREATE TABLE IF NOT EXISTS a.spot_ctx(spot_id INTEGER PRIMARY KEY, t INTEGER NOT NULL,"
  " engine_id INTEGER NOT NULL, extractor_id INTEGER NOT NULL, score REAL, gate_p REAL,"
  " hearings INTEGER, reports INTEGER, cq INTEGER, addressed INTEGER, snr2_db REAL,"
  " snr2_a_db REAL, snr2_b_db REAL, ab_deg REAL, ab_meter_db REAL, phase_meter_db REAL) STRICT;"
  "CREATE INDEX IF NOT EXISTS a.spot_ctx_t ON spot_ctx(t);"
  "CREATE TABLE IF NOT EXISTS a.sessions(id INTEGER PRIMARY KEY, t_start INTEGER NOT NULL,"
  " t_end INTEGER, version TEXT NOT NULL, host TEXT NOT NULL) STRICT;"
  "CREATE TABLE IF NOT EXISTS a.config(id INTEGER PRIMARY KEY, t INTEGER NOT NULL,"
  " session_id INTEGER NOT NULL, origin TEXT NOT NULL, sha256 TEXT NOT NULL, z BLOB NOT NULL,"
  " n INTEGER NOT NULL, diff TEXT) STRICT;"
  "CREATE TABLE IF NOT EXISTS a.events(id INTEGER PRIMARY KEY, t INTEGER NOT NULL,"
  " session_id INTEGER NOT NULL, band TEXT, kind TEXT NOT NULL, json TEXT NOT NULL) STRICT;"
  "CREATE INDEX IF NOT EXISTS a.events_t ON events(t);"
  "CREATE INDEX IF NOT EXISTS a.events_kind ON events(kind, t);"
  "CREATE TABLE IF NOT EXISTS a.phase_state(band TEXT NOT NULL, t INTEGER NOT NULL,"
  " z BLOB NOT NULL, n INTEGER NOT NULL, PRIMARY KEY(band, t)) STRICT, WITHOUT ROWID;"
  "CREATE INDEX IF NOT EXISTS a.phase_state_t ON phase_state(t);";

typedef struct {
  SkimHdSpot    s;
  char          band[16];
  gboolean      has_ctx;
  SkimHdSpotCtx ctx;
} Item;

/* analysis.db's other records */
enum { REC_EVENT, REC_STATE, REC_CONFIG };
typedef struct {
  int    kind;
  gint64 t_ms;
  char  *band, *name, *text;     /* name: the event's kind, the config's origin */
} Rec;

static void rec_free(gpointer p) {
  Rec *r = p;
  g_free(r->band);
  g_free(r->name);
  g_free(r->text);
  g_free(r);
}

/* One connection and what it keeps: the statements, the dictionaries. */
typedef struct {
  sqlite3      *db;
  sqlite3_stmt *ins_spot, *ins_call, *get_call, *ins_dict, *get_dict, *hourly, *dup;
  sqlite3_stmt *ins_ctx, *ins_event, *ins_state;   /* analysis.db's (NULL without) */
  GHashTable   *calls;                /* call → id                            */
  GHashTable   *dict;                 /* "kind\x1fname" → id                  */
} Conn;

struct _SkimHdSpotDb {
  char      *dir, *path;
  guint      keep_days, keep_analysis_days;
  gboolean   analysis;
  char      *version;
  gint64     session_id;
  GPtrArray *recs;                    /* Rec*, under lock                      */
  GHashTable *state_at;               /* band → unix minute of its last state  */
  guint64    ctx_rows, events, configs, analysis_bytes;
  Conn       c;                       /* the writer's (its thread; flush)      */
  GMutex     wlock;                   /* around c: the thread vs a flush       */
  GMutex     lock;                    /* the queue and the status              */
  GCond      cond;
  GArray    *wait;                    /* Item, oldest first                    */
  gboolean   stop;
  GThread   *thread;
  guint64    written, n_spots, n_calls;
  gint64     oldest_t;
  char      *error;
  gint64     counted_at, retained_at; /* monotonic s                           */
};

/* ---- the connection ------------------------------------------------------------ */

static gboolean sql_err(sqlite3 *db, const char *what, GError **error) {
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s: %s", what, sqlite3_errmsg(db));
  return FALSE;
}

static gboolean exec(sqlite3 *db, const char *sql, GError **error) {
  char *msg = NULL;
  if (sqlite3_exec(db, sql, NULL, NULL, &msg) != SQLITE_OK) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", msg ? msg : sqlite3_errmsg(db));
    sqlite3_free(msg);
    return FALSE;
  }
  return TRUE;
}

static void conn_close(Conn *c) {
  sqlite3_stmt *st[] = { c->ins_spot, c->ins_call, c->get_call, c->ins_dict, c->get_dict,
                         c->hourly, c->dup, c->ins_ctx, c->ins_event, c->ins_state };
  for (guint i = 0; i < G_N_ELEMENTS(st); i++) { sqlite3_finalize(st[i]); }
  if (c->db) { sqlite3_close(c->db); }
  g_clear_pointer(&c->calls, g_hash_table_unref);
  g_clear_pointer(&c->dict, g_hash_table_unref);
  memset(c, 0, sizeof(*c));
}

static gboolean conn_open(Conn *c, const char *path, GError **error) {
  memset(c, 0, sizeof(*c));
  if (sqlite3_open_v2(path, &c->db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                      SQLITE_OPEN_NOMUTEX, NULL) != SQLITE_OK) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s: %s", path,
                c->db ? sqlite3_errmsg(c->db) : "out of memory");
    conn_close(c);
    return FALSE;
  }
  sqlite3_db_config(c->db, SQLITE_DBCONFIG_DEFENSIVE, 1, NULL);
  sqlite3_db_config(c->db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, NULL);
  sqlite3_db_config(c->db, SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0, NULL);
  sqlite3_busy_timeout(c->db, 10000);
  GError *e = NULL;
  if (!exec(c->db, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;", &e) ||
      !exec(c->db, SCHEMA, &e) ||
      !exec(c->db, "INSERT OR IGNORE INTO meta VALUES('version','" DB_VERSION "');", &e)) {
    g_propagate_prefixed_error(error, e, "%s: ", path);
    conn_close(c);
    return FALSE;
  }
  struct { sqlite3_stmt **st; const char *sql; } P[] = {
    { &c->ins_spot, "INSERT INTO spots(t,call_id,freq,band_id,mode_id,snr,speed,src_id,flags,"
                    "phase_db,phase_a_db,ab_db,share_a,msg) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)" },
    { &c->ins_call, "INSERT OR IGNORE INTO calls(call) VALUES(?)" },
    { &c->get_call, "SELECT id FROM calls WHERE call=?" },
    { &c->ins_dict, "INSERT OR IGNORE INTO dict(kind,name) VALUES(?,?)" },
    { &c->get_dict, "SELECT id FROM dict WHERE kind=? AND name=?" },
    { &c->hourly,   "INSERT INTO hourly VALUES(?,?,?,1,?,?,?,?) ON CONFLICT DO UPDATE SET "
                    "n_spots=n_spots+1, snr_sum=snr_sum+excluded.snr_sum, snr_n=snr_n+excluded.snr_n,"
                    " phase_sum=phase_sum+excluded.phase_sum, phase_n=phase_n+excluded.phase_n" },
    { &c->dup,      "SELECT 1 FROM spots WHERE call_id=? AND t=? AND freq=? AND mode_id=? LIMIT 1" },
  };
  for (guint i = 0; i < G_N_ELEMENTS(P); i++) {
    if (sqlite3_prepare_v3(c->db, P[i].sql, -1, SQLITE_PREPARE_PERSISTENT, P[i].st, NULL) != SQLITE_OK) {
      sql_err(c->db, path, error);
      conn_close(c);
      return FALSE;
    }
  }
  c->calls = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  c->dict = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  return TRUE;
}

/* analysis.db beside, attached as "a", and its statements. */
static gboolean conn_attach(Conn *c, const char *apath, GError **error) {
  sqlite3_stmt *st = NULL;
  gboolean ok = sqlite3_prepare_v2(c->db, "ATTACH DATABASE ? AS a", -1, &st, NULL) == SQLITE_OK;
  if (ok) {
    sqlite3_bind_text(st, 1, apath, -1, SQLITE_STATIC);
    ok = sqlite3_step(st) == SQLITE_DONE;
  }
  sqlite3_finalize(st);
  GError *e = NULL;
  if (!ok) { return sql_err(c->db, apath, error); }
  if (!exec(c->db, "PRAGMA a.journal_mode=WAL; PRAGMA a.synchronous=NORMAL;", &e) ||
      !exec(c->db, SCHEMA_A, &e)) {
    g_propagate_prefixed_error(error, e, "%s: ", apath);
    return FALSE;
  }
  struct { sqlite3_stmt **st; const char *sql; } P[] = {
    { &c->ins_ctx,   "INSERT OR REPLACE INTO a.spot_ctx VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)" },
    { &c->ins_event, "INSERT INTO a.events(t,session_id,band,kind,json) VALUES(?,?,?,?,?)" },
    { &c->ins_state, "INSERT OR REPLACE INTO a.phase_state VALUES(?,?,?,?)" },
  };
  for (guint i = 0; i < G_N_ELEMENTS(P); i++) {
    if (sqlite3_prepare_v3(c->db, P[i].sql, -1, SQLITE_PREPARE_PERSISTENT, P[i].st, NULL) != SQLITE_OK) {
      return sql_err(c->db, apath, error);
    }
  }
  return TRUE;
}

/* zlib, for the big texts of analysis.db (Python: zlib.decompress). */
static GBytes *zpack(const char *text) {
  GZlibCompressor *z = g_zlib_compressor_new(G_ZLIB_COMPRESSOR_FORMAT_ZLIB, 9);
  GOutputStream *mem = g_memory_output_stream_new_resizable();
  GOutputStream *out = g_converter_output_stream_new(mem, G_CONVERTER(z));
  g_output_stream_write_all(out, text, strlen(text), NULL, NULL, NULL);
  g_output_stream_close(out, NULL, NULL);
  GBytes *b = g_memory_output_stream_steal_as_bytes(G_MEMORY_OUTPUT_STREAM(mem));
  g_object_unref(out);
  g_object_unref(mem);
  g_object_unref(z);
  return b;
}

static char *zunpack(const void *data, gsize len) {
  GZlibDecompressor *z = g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_ZLIB);
  GInputStream *mem = g_memory_input_stream_new_from_data(data, (gssize)len, NULL);
  GInputStream *in = g_converter_input_stream_new(mem, G_CONVERTER(z));
  GString *o = g_string_new(NULL);
  char buf[8192];
  gssize n;
  while ((n = g_input_stream_read(in, buf, sizeof(buf), NULL, NULL)) > 0) { g_string_append_len(o, buf, n); }
  g_object_unref(in);
  g_object_unref(mem);
  g_object_unref(z);
  return g_string_free(o, FALSE);
}

/* The id of a text in a dictionary table, made when new; 0 on an error. */
static gint64 lookup(sqlite3 *db, GHashTable *cache, const char *key, sqlite3_stmt *ins,
                     sqlite3_stmt *get, int kind, const char *name) {
  gpointer v;
  if (g_hash_table_lookup_extended(cache, key, NULL, &v)) { return (gint64)GPOINTER_TO_SIZE(v); }
  gint64 id = 0;
  for (guint pass = 0; pass < 2 && !id; pass++) {
    sqlite3_stmt *st = pass ? ins : get;
    int k = 1;
    if (kind) { sqlite3_bind_int(st, k++, kind); }
    sqlite3_bind_text(st, k, name, -1, SQLITE_STATIC);
    if (pass) {
      if (sqlite3_step(st) != SQLITE_DONE) { sqlite3_reset(st); return 0; }
      sqlite3_reset(st);
      /* read back: INSERT OR IGNORE does not tell an old row's id */
      if (kind) {
        sqlite3_bind_int(get, 1, kind);
        sqlite3_bind_text(get, 2, name, -1, SQLITE_STATIC);
      } else {
        sqlite3_bind_text(get, 1, name, -1, SQLITE_STATIC);
      }
      if (sqlite3_step(get) == SQLITE_ROW) { id = sqlite3_column_int64(get, 0); }
      sqlite3_reset(get);
    } else {
      if (sqlite3_step(st) == SQLITE_ROW) { id = sqlite3_column_int64(st, 0); }
      sqlite3_reset(st);
    }
  }
  (void)db;
  if (id) { g_hash_table_insert(cache, g_strdup(key), GSIZE_TO_POINTER((gsize)id)); }
  return id;
}

static gint64 call_id(Conn *c, const char *call) {
  return lookup(c->db, c->calls, call, c->ins_call, c->get_call, 0, call);
}

static gint64 dict_id(Conn *c, int kind, const char *name) {
  if (!name || !name[0]) { return 0; }
  char key[96];
  g_snprintf(key, sizeof(key), "%d\x1f%s", kind, name);
  return lookup(c->db, c->dict, key, c->ins_dict, c->get_dict, kind, name);
}

static void bind_tenth(sqlite3_stmt *st, int k, double v) {
  if (isfinite(v)) { sqlite3_bind_int64(st, k, (sqlite3_int64)llround(v * 10.0)); }
  else { sqlite3_bind_null(st, k); }
}

/* One spot in the open transaction. check_dup: skip one already there
 * (import). Returns 1 written, 0 skipped, -1 an error. */
static int put(Conn *c, const SkimHdSpot *s, const char *band, const SkimHdSpotCtx *ctx,
               gboolean check_dup) {
  if (!s->call[0] || !s->mode[0] || !(s->freq_hz > 0)) { return 0; }
  const gint64 cid = call_id(c, s->call);
  const gint64 mid = dict_id(c, SKIM_HD_SPOTDB_MODE, s->mode);
  if (!cid || !mid) { return -1; }
  const gint64 bid = dict_id(c, SKIM_HD_SPOTDB_BAND, band);
  const gint64 sid = dict_id(c, SKIM_HD_SPOTDB_SRC, s->nocq ? "" : s->src);
  const gint64 freq = llround(s->freq_hz);
  if (check_dup) {
    sqlite3_stmt *d = c->dup;
    sqlite3_bind_int64(d, 1, cid);
    sqlite3_bind_int64(d, 2, s->t);
    sqlite3_bind_int64(d, 3, freq);
    sqlite3_bind_int64(d, 4, mid);
    const int rc = sqlite3_step(d);
    sqlite3_reset(d);
    if (rc == SQLITE_ROW) { return 0; }
    if (rc != SQLITE_DONE) { return -1; }
  }
  guint flags = 0;
  if (s->nocq) { flags |= SKIM_HD_SPOTDB_NOCQ; }
  if (s->phased) { flags |= SKIM_HD_SPOTDB_PHASED; }
  if (s->held) { flags |= SKIM_HD_SPOTDB_HELD; }
  if (s->meas) { flags |= SKIM_HD_SPOTDB_MEAS; }
  sqlite3_stmt *st = c->ins_spot;
  sqlite3_bind_int64(st, 1, s->t);
  sqlite3_bind_int64(st, 2, cid);
  sqlite3_bind_int64(st, 3, freq);
  sqlite3_bind_int64(st, 4, bid);
  sqlite3_bind_int64(st, 5, mid);
  bind_tenth(st, 6, s->snr_db);
  bind_tenth(st, 7, s->speed > 0 ? s->speed : NAN);
  sqlite3_bind_int64(st, 8, sid);
  sqlite3_bind_int(st, 9, (int)flags);
  bind_tenth(st, 10, s->phased ? s->phase_db : NAN);
  bind_tenth(st, 11, s->phased ? s->phase_a_db : NAN);
  bind_tenth(st, 12, s->phased ? s->ab_db : NAN);
  if (s->phased && isfinite(s->share_a)) { sqlite3_bind_int(st, 13, (int)lround(s->share_a * 1000.0)); }
  else { sqlite3_bind_null(st, 13); }
  if (s->msg[0]) { sqlite3_bind_text(st, 14, s->msg, -1, SQLITE_STATIC); }
  else { sqlite3_bind_null(st, 14); }
  int rc = sqlite3_step(st);
  sqlite3_reset(st);
  sqlite3_clear_bindings(st);
  if (rc != SQLITE_DONE) { return -1; }
  const gint64 spot_id = sqlite3_last_insert_rowid(c->db);   /* before any dictionary insert */
  /* the hour's aggregate */
  sqlite3_stmt *h = c->hourly;
  sqlite3_bind_int64(h, 1, s->t / 3600);
  sqlite3_bind_int64(h, 2, bid);
  sqlite3_bind_int64(h, 3, mid);
  const gboolean has_snr = isfinite(s->snr_db), has_ph = s->phased && isfinite(s->phase_db);
  sqlite3_bind_int64(h, 4, has_snr ? llround(s->snr_db * 10.0) : 0);
  sqlite3_bind_int(h, 5, has_snr);
  sqlite3_bind_int64(h, 6, has_ph ? llround(s->phase_db * 10.0) : 0);
  sqlite3_bind_int(h, 7, has_ph);
  rc = sqlite3_step(h);
  sqlite3_reset(h);
  if (rc != SQLITE_DONE) { return -1; }
  if (ctx && c->ins_ctx) {                     /* analysis.db: what the decoder knew */
    sqlite3_stmt *x = c->ins_ctx;
    const gint64 eid = dict_id(c, SKIM_HD_SPOTDB_ENGINE, ctx->engine[0] ? ctx->engine : "?");
    const gint64 xid = dict_id(c, SKIM_HD_SPOTDB_EXTRACTOR, ctx->extractor[0] ? ctx->extractor : "?");
    sqlite3_bind_int64(x, 1, spot_id);
    sqlite3_bind_int64(x, 2, s->t);
    sqlite3_bind_int64(x, 3, eid);
    sqlite3_bind_int64(x, 4, xid);
    const double r[] = { ctx->score, ctx->gate_p };
    for (guint k = 0; k < 2; k++) {
      if (isfinite(r[k])) { sqlite3_bind_double(x, 5 + k, r[k]); } else { sqlite3_bind_null(x, 5 + k); }
    }
    sqlite3_bind_int(x, 7, (int)ctx->hearings);
    sqlite3_bind_int(x, 8, (int)ctx->reports);
    sqlite3_bind_int(x, 9, ctx->cq ? 1 : 0);
    sqlite3_bind_int(x, 10, ctx->addressed ? 1 : 0);
    const double m[] = { ctx->snr2_db, ctx->snr2_a_db, ctx->snr2_b_db, ctx->ab_deg, ctx->ab_meter_db,
                         ctx->phase_meter_db };
    for (guint k = 0; k < G_N_ELEMENTS(m); k++) {
      if (isfinite(m[k])) { sqlite3_bind_double(x, 11 + k, round(m[k] * 100.0) / 100.0); }
      else { sqlite3_bind_null(x, 11 + k); }
    }
    rc = sqlite3_step(x);
    sqlite3_reset(x);
    if (rc != SQLITE_DONE) { return -1; }
  }
  return 1;
}

static gint64 one_int(sqlite3 *db, const char *sql) {
  sqlite3_stmt *st = NULL;
  gint64 v = 0;
  if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
    v = sqlite3_column_int64(st, 0);
  }
  sqlite3_finalize(st);
  return v;
}

static void meta_put(sqlite3 *db, const char *k, gint64 v) {
  sqlite3_stmt *st = NULL;
  if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO meta VALUES(?,?)", -1, &st, NULL) == SQLITE_OK) {
    char buf[24];
    g_snprintf(buf, sizeof(buf), "%" G_GINT64_FORMAT, v);
    sqlite3_bind_text(st, 1, k, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 2, buf, -1, SQLITE_TRANSIENT);
    sqlite3_step(st);
  }
  sqlite3_finalize(st);
}

/* ---- the writer ----------------------------------------------------------------- */

static void count(SkimHdSpotDb *db) {      /* under wlock */
  const gint64 n = one_int(db->c.db, "SELECT count(*) FROM spots");
  const gint64 k = one_int(db->c.db, "SELECT count(*) FROM calls");
  const gint64 o = one_int(db->c.db, "SELECT min(t) FROM spots");
  gint64 x = 0, ev = 0, cf = 0;
  if (db->analysis) {
    x = one_int(db->c.db, "SELECT count(*) FROM a.spot_ctx");
    ev = one_int(db->c.db, "SELECT count(*) FROM a.events");
    cf = one_int(db->c.db, "SELECT count(*) FROM a.config");
  }
  g_mutex_lock(&db->lock);
  db->n_spots = (guint64)n;
  db->n_calls = (guint64)k;
  db->oldest_t = o;
  db->ctx_rows = (guint64)x;
  db->events = (guint64)ev;
  db->configs = (guint64)cf;
  g_mutex_unlock(&db->lock);
  db->counted_at = g_get_monotonic_time() / G_USEC_PER_SEC;
}

static void del_before(sqlite3 *db, const char *sql, gint64 before) {
  sqlite3_stmt *st = NULL;
  if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
    sqlite3_bind_int64(st, 1, before);
    if (sqlite3_step(st) != SQLITE_DONE) { g_warning("spotdb: %s", sqlite3_errmsg(db)); }
  }
  sqlite3_finalize(st);
}

/* Let old rows go (keep_days, keep_analysis_days), under wlock. The calls
 * nobody spots any more stay in their dictionary; the hourly aggregate, the
 * sessions and the configs stay for good (small). */
static void retain(SkimHdSpotDb *db) {
  db->retained_at = g_get_monotonic_time() / G_USEC_PER_SEC;
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  if (db->keep_days) {
    del_before(db->c.db, "DELETE FROM spots WHERE t < ?", now - (gint64)db->keep_days * 86400);
  }
  if (db->analysis && db->keep_analysis_days) {
    const gint64 b = now - (gint64)db->keep_analysis_days * 86400;
    del_before(db->c.db, "DELETE FROM a.spot_ctx WHERE t < ?", b);
    del_before(db->c.db, "DELETE FROM a.events WHERE t < ?", b * 1000);
    del_before(db->c.db, "DELETE FROM a.phase_state WHERE t < ?", b);
  }
  count(db);
}

/* ---- the config's history --------------------------------------------------------- */

/* "group.key" → value of a headless.ini text, comments and blank lines left
 * out (by lines: a [bands] line without "=" is a key of its own). */
static GHashTable *ini_map(const char *text) {
  GHashTable *m = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  char **ln = g_strsplit(text ? text : "", "\n", -1);
  char *group = g_strdup("");
  for (char **l = ln; *l; l++) {
    char *x = g_strstrip(*l);
    if (!x[0] || x[0] == '#' || x[0] == ';') { continue; }
    if (x[0] == '[') {
      char *e = strchr(x, ']');
      g_free(group);
      group = g_strndup(x + 1, e ? (gsize)(e - x - 1) : strlen(x + 1));
      continue;
    }
    char *eq = strchr(x, '=');
    char *k = eq ? g_strstrip(g_strndup(x, (gsize)(eq - x))) : g_strdup(x);
    char *v = eq ? g_strstrip(g_strdup(eq + 1)) : g_strdup("");
    g_hash_table_replace(m, g_strdup_printf("%s.%s", group, k), v);
    g_free(k);
  }
  g_free(group);
  g_strfreev(ln);
  return m;
}

static int cmp_str(gconstpointer a, gconstpointer b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

/* What changed from one config to the next: "group.key: before → now" a
 * line, sorted ("–" = not there); NULL when nothing did. */
char *skim_hd_spotdb_config_diff(const char *before, const char *now) {
  GHashTable *a = ini_map(before), *b = ini_map(now);
  GPtrArray *keys = g_ptr_array_new();
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, a);
  while (g_hash_table_iter_next(&it, &k, NULL)) { g_ptr_array_add(keys, k); }
  g_hash_table_iter_init(&it, b);
  while (g_hash_table_iter_next(&it, &k, NULL)) {
    if (!g_hash_table_contains(a, k)) { g_ptr_array_add(keys, k); }
  }
  g_ptr_array_sort(keys, cmp_str);
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < keys->len; i++) {
    const char *key = keys->pdata[i];
    const char *va = g_hash_table_lookup(a, key), *vb = g_hash_table_lookup(b, key);
    if (va && vb && strcmp(va, vb) == 0) { continue; }
    g_string_append_printf(o, "%s: %s → %s\n", key, va ? va : "–", vb ? vb : "–");
  }
  g_ptr_array_free(keys, TRUE);
  g_hash_table_unref(a);
  g_hash_table_unref(b);
  if (!o->len) { g_string_free(o, TRUE); return NULL; }
  return g_string_free(o, FALSE);
}

/* A config row, when it differs from the last one kept; under wlock. */
static gboolean put_config(SkimHdSpotDb *db, const Rec *r) {
  sqlite3 *s = db->c.db;
  char *sha = g_compute_checksum_for_string(G_CHECKSUM_SHA256, r->text, -1);
  char *last_sha = NULL, *last_text = NULL;
  sqlite3_stmt *st = NULL;
  if (sqlite3_prepare_v2(s, "SELECT sha256, z FROM a.config ORDER BY id DESC LIMIT 1", -1, &st, NULL) == SQLITE_OK &&
      sqlite3_step(st) == SQLITE_ROW) {
    last_sha = g_strdup((const char *)sqlite3_column_text(st, 0));
    last_text = zunpack(sqlite3_column_blob(st, 1), (gsize)sqlite3_column_bytes(st, 1));
  }
  sqlite3_finalize(st);
  gboolean ok = TRUE;
  if (g_strcmp0(sha, last_sha) != 0) {
    char *diff = last_text ? skim_hd_spotdb_config_diff(last_text, r->text) : NULL;
    GBytes *z = zpack(r->text);
    ok = sqlite3_prepare_v2(s, "INSERT INTO a.config(t,session_id,origin,sha256,z,n,diff) VALUES(?,?,?,?,?,?,?)",
                            -1, &st, NULL) == SQLITE_OK;
    if (ok) {
      gsize zl;
      const void *zd = g_bytes_get_data(z, &zl);
      sqlite3_bind_int64(st, 1, r->t_ms / 1000);
      sqlite3_bind_int64(st, 2, db->session_id);
      sqlite3_bind_text(st, 3, r->name, -1, SQLITE_STATIC);
      sqlite3_bind_text(st, 4, sha, -1, SQLITE_STATIC);
      sqlite3_bind_blob(st, 5, zd, (int)zl, SQLITE_STATIC);
      sqlite3_bind_int64(st, 6, (gint64)strlen(r->text));
      if (diff) { sqlite3_bind_text(st, 7, diff, -1, SQLITE_STATIC); } else { sqlite3_bind_null(st, 7); }
      ok = sqlite3_step(st) == SQLITE_DONE;
    }
    sqlite3_finalize(st);
    g_bytes_unref(z);
    g_free(diff);
  }
  g_free(sha);
  g_free(last_sha);
  g_free(last_text);
  return ok;
}

/* analysis.db's other records in one transaction; under wlock. */
static gboolean write_recs(SkimHdSpotDb *db, GPtrArray *recs, GError **error) {
  Conn *c = &db->c;
  if (!recs->len) { return TRUE; }
  if (!exec(c->db, "BEGIN IMMEDIATE", error)) { return FALSE; }
  gboolean ok = TRUE;
  for (guint i = 0; ok && i < recs->len; i++) {
    const Rec *r = recs->pdata[i];
    if (r->kind == REC_CONFIG) {
      ok = put_config(db, r);
    } else if (r->kind == REC_EVENT) {
      sqlite3_stmt *st = c->ins_event;
      sqlite3_bind_int64(st, 1, r->t_ms);
      sqlite3_bind_int64(st, 2, db->session_id);
      if (r->band) { sqlite3_bind_text(st, 3, r->band, -1, SQLITE_STATIC); } else { sqlite3_bind_null(st, 3); }
      sqlite3_bind_text(st, 4, r->name, -1, SQLITE_STATIC);
      sqlite3_bind_text(st, 5, r->text, -1, SQLITE_STATIC);
      ok = sqlite3_step(st) == SQLITE_DONE;
      sqlite3_reset(st);
    } else {
      GBytes *z = zpack(r->text);
      gsize zl;
      const void *zd = g_bytes_get_data(z, &zl);
      sqlite3_stmt *st = c->ins_state;
      sqlite3_bind_text(st, 1, r->band ? r->band : "", -1, SQLITE_STATIC);
      sqlite3_bind_int64(st, 2, r->t_ms / 1000);
      sqlite3_bind_blob(st, 3, zd, (int)zl, SQLITE_STATIC);
      sqlite3_bind_int64(st, 4, (gint64)strlen(r->text));
      ok = sqlite3_step(st) == SQLITE_DONE;
      sqlite3_reset(st);
      g_bytes_unref(z);
    }
  }
  if (!ok) {
    sql_err(c->db, "analysis", error);
    exec(c->db, "ROLLBACK", NULL);
    return FALSE;
  }
  if (!exec(c->db, "COMMIT", error)) {
    exec(c->db, "ROLLBACK", NULL);
    return FALSE;
  }
  guint nev = 0;
  for (guint i = 0; i < recs->len; i++) { nev += ((const Rec *)recs->pdata[i])->kind == REC_EVENT; }
  g_mutex_lock(&db->lock);
  db->events += nev;
  g_mutex_unlock(&db->lock);
  return TRUE;
}

/* Write items [0, n) in one transaction; under wlock. */
static gboolean write_items(SkimHdSpotDb *db, const Item *it, guint n, GError **error) {
  Conn *c = &db->c;
  if (!exec(c->db, "BEGIN IMMEDIATE", error)) { return FALSE; }
  guint added = 0, ctx = 0;
  gint64 oldest = 0;
  for (guint i = 0; i < n; i++) {
    const int r = put(c, &it[i].s, it[i].band, it[i].has_ctx ? &it[i].ctx : NULL, FALSE);
    if (r < 0) {
      sql_err(c->db, "spot", error);
      exec(c->db, "ROLLBACK", NULL);
      g_hash_table_remove_all(c->calls);   /* ids made in the transaction are gone */
      g_hash_table_remove_all(c->dict);
      return FALSE;
    }
    added += r;
    if (r && it[i].has_ctx && c->ins_ctx) { ctx++; }
    if (r && (!oldest || it[i].s.t < oldest)) { oldest = it[i].s.t; }
  }
  const gint64 ncalls = one_int(c->db, "SELECT count(*) FROM calls");
  g_mutex_lock(&db->lock);
  const gint64 ns = (gint64)db->n_spots + added;
  const gint64 ot = oldest && (!db->oldest_t || oldest < db->oldest_t) ? oldest : db->oldest_t;
  g_mutex_unlock(&db->lock);
  meta_put(c->db, "n_spots", ns);
  meta_put(c->db, "n_calls", ncalls);
  meta_put(c->db, "oldest_t", ot);
  meta_put(c->db, "updated_t", g_get_real_time() / G_USEC_PER_SEC);
  if (!exec(c->db, "COMMIT", error)) {
    exec(c->db, "ROLLBACK", NULL);
    g_hash_table_remove_all(c->calls);
    g_hash_table_remove_all(c->dict);
    return FALSE;
  }
  g_mutex_lock(&db->lock);
  db->n_spots = (guint64)ns;
  db->n_calls = (guint64)ncalls;
  db->oldest_t = ot;
  db->written += added;
  db->ctx_rows += ctx;
  g_mutex_unlock(&db->lock);
  return TRUE;
}

/* Take the queues and write them; on an error they wait again, ahead. */
static gboolean drain(SkimHdSpotDb *db, GError **error) {
  g_mutex_lock(&db->lock);
  GArray *batch = db->wait;
  db->wait = g_array_new(FALSE, FALSE, sizeof(Item));
  GPtrArray *recs = db->recs;
  db->recs = g_ptr_array_new_with_free_func(rec_free);
  g_mutex_unlock(&db->lock);
  gboolean ok = TRUE, rok = TRUE;
  guint done = 0;
  GError *e = NULL;
  g_mutex_lock(&db->wlock);
  while (ok && done < batch->len) {
    const guint n = MIN(BATCH_MAX, batch->len - done);
    ok = write_items(db, &g_array_index(batch, Item, done), n, &e);
    if (ok) { done += n; }
  }
  if (ok) { rok = ok = write_recs(db, recs, &e); }
  const gint64 now = g_get_monotonic_time() / G_USEC_PER_SEC;
  if (ok && now - db->retained_at >= RETAIN_S) { retain(db); }
  else if (ok && now - db->counted_at >= RECOUNT_S) { count(db); }   /* an import beside */
  g_mutex_unlock(&db->wlock);
  g_mutex_lock(&db->lock);
  g_clear_pointer(&db->error, g_free);
  if (!ok) {
    db->error = g_strdup(e->message);
    g_array_remove_range(batch, 0, done);
    g_array_append_vals(batch, db->wait->data, db->wait->len);
    g_array_unref(db->wait);
    db->wait = batch;
    if (db->wait->len > SKIM_HD_SPOTDB_WAIT_MAX) {
      g_array_remove_range(db->wait, 0, db->wait->len - SKIM_HD_SPOTDB_WAIT_MAX);
    }
    batch = NULL;
    (void)rok;
    g_ptr_array_extend_and_steal(recs, db->recs);    /* the records wait too, ahead */
    db->recs = recs;
    if (db->recs->len > SKIM_HD_SPOTDB_WAIT_MAX / 10) {
      g_ptr_array_remove_range(db->recs, 0, db->recs->len - SKIM_HD_SPOTDB_WAIT_MAX / 10);
    }
    recs = NULL;
  }
  g_mutex_unlock(&db->lock);
  if (batch) { g_array_unref(batch); }
  if (recs) { g_ptr_array_unref(recs); }
  if (e) { g_propagate_error(error, e); }
  return ok;
}

static gpointer writer(gpointer user) {
  SkimHdSpotDb *db = user;
  gint64 failed_at = 0;
  for (;;) {
    g_mutex_lock(&db->lock);
    const gint64 until = g_get_monotonic_time() + BATCH_WAIT;
    while (!db->stop && db->wait->len < BATCH_MAX) {
      if (!g_cond_wait_until(&db->cond, &db->lock, until)) { break; }
    }
    const gboolean stop = db->stop, any = db->wait->len > 0 || db->recs->len > 0;
    g_mutex_unlock(&db->lock);
    /* after an error, a try every 30 s (a full disk is no busy loop) */
    const gint64 now = g_get_monotonic_time();
    if (any && (stop || !failed_at || now - failed_at >= 30 * G_TIME_SPAN_SECOND)) {
      GError *e = NULL;
      if (drain(db, &e)) {
        failed_at = 0;
      } else {
        if (!failed_at) { g_warning("spotdb: %s — the spots wait", e->message); }
        failed_at = now;
        g_clear_error(&e);
      }
    }
    if (stop) { break; }
  }
  return NULL;
}

/* ---- the API -------------------------------------------------------------------- */

static void db_free_parts(SkimHdSpotDb *db) {
  conn_close(&db->c);
  g_free(db->version);
  g_free(db->path);
  g_free(db->dir);
  g_free(db);
}

SkimHdSpotDb *skim_hd_spotdb_open(const char *dir, const SkimHdSpotDbOpts *o, GError **error) {
  if (g_mkdir_with_parents(dir, 0700) != 0) {
    const int e = errno;
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(e), "%s: %s", dir, g_strerror(e));
    return NULL;
  }
  if (!sqlite3_threadsafe()) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "libsqlite3 built without threads");
    return NULL;
  }
  SkimHdSpotDb *db = g_new0(SkimHdSpotDb, 1);
  db->dir = g_strdup(dir);
  db->path = g_build_filename(dir, "spots.db", NULL);
  db->keep_days = o ? o->keep_days : 0;
  db->analysis = o && o->analysis;
  db->keep_analysis_days = o ? o->keep_analysis_days : 0;
  db->version = g_strdup(o && o->version ? o->version : "?");
  if (!conn_open(&db->c, db->path, error)) {
    db_free_parts(db);
    return NULL;
  }
  g_chmod(db->path, 0600);
  if (db->analysis) {
    char *apath = g_build_filename(dir, "analysis.db", NULL);
    const gboolean ok = conn_attach(&db->c, apath, error);
    g_chmod(apath, 0600);
    g_free(apath);
    if (!ok) {
      db_free_parts(db);
      return NULL;
    }
    sqlite3_stmt *st = NULL;   /* this start's session */
    if (sqlite3_prepare_v2(db->c.db, "INSERT INTO a.sessions(t_start,version,host) VALUES(?,?,?)",
                           -1, &st, NULL) == SQLITE_OK) {
      sqlite3_bind_int64(st, 1, g_get_real_time() / G_USEC_PER_SEC);
      sqlite3_bind_text(st, 2, db->version, -1, SQLITE_STATIC);
      sqlite3_bind_text(st, 3, g_get_host_name(), -1, SQLITE_TRANSIENT);
      if (sqlite3_step(st) == SQLITE_DONE) { db->session_id = sqlite3_last_insert_rowid(db->c.db); }
    }
    sqlite3_finalize(st);
  }
  g_mutex_init(&db->wlock);
  g_mutex_init(&db->lock);
  g_cond_init(&db->cond);
  db->wait = g_array_new(FALSE, FALSE, sizeof(Item));
  db->recs = g_ptr_array_new_with_free_func(rec_free);
  db->state_at = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  g_mutex_lock(&db->wlock);
  retain(db);                                  /* counts too */
  g_mutex_unlock(&db->wlock);
  db->thread = g_thread_new("skim-db", writer, db);
  return db;
}

void skim_hd_spotdb_free(SkimHdSpotDb *db) {
  if (!db) { return; }
  g_mutex_lock(&db->lock);
  db->stop = TRUE;
  g_cond_signal(&db->cond);
  g_mutex_unlock(&db->lock);
  g_thread_join(db->thread);
  if (db->analysis && db->session_id) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->c.db, "UPDATE a.sessions SET t_end=? WHERE id=?", -1, &st, NULL) == SQLITE_OK) {
      sqlite3_bind_int64(st, 1, g_get_real_time() / G_USEC_PER_SEC);
      sqlite3_bind_int64(st, 2, db->session_id);
      sqlite3_step(st);
    }
    sqlite3_finalize(st);
  }
  exec(db->c.db, "PRAGMA optimize;", NULL);
  g_array_unref(db->wait);
  g_ptr_array_unref(db->recs);
  g_hash_table_unref(db->state_at);
  g_cond_clear(&db->cond);
  g_mutex_clear(&db->lock);
  g_mutex_clear(&db->wlock);
  g_free(db->error);
  db_free_parts(db);
}

void skim_hd_spotdb_add(SkimHdSpotDb *db, const SkimHdSpot *s, const char *band,
                        const SkimHdSpotCtx *ctx) {
  if (!db || !s) { return; }
  Item it;
  memset(&it, 0, sizeof(it));
  it.s = *s;
  g_strlcpy(it.band, band ? band : "", sizeof(it.band));
  if (ctx && db->analysis) {
    it.has_ctx = TRUE;
    it.ctx = *ctx;
  }
  g_mutex_lock(&db->lock);
  g_array_append_val(db->wait, it);
  if (db->wait->len > SKIM_HD_SPOTDB_WAIT_MAX) {
    g_array_remove_range(db->wait, 0, db->wait->len - SKIM_HD_SPOTDB_WAIT_MAX);
  }
  if (db->wait->len >= BATCH_MAX) { g_cond_signal(&db->cond); }
  g_mutex_unlock(&db->lock);
}

static void rec_add(SkimHdSpotDb *db, int kind, const char *band, const char *name, char *text) {
  Rec *r = g_new0(Rec, 1);
  r->kind = kind;
  r->t_ms = g_get_real_time() / 1000;
  r->band = band && band[0] ? g_strdup(band) : NULL;
  r->name = g_strdup(name ? name : "");
  r->text = text;
  g_mutex_lock(&db->lock);
  g_ptr_array_add(db->recs, r);
  if (db->recs->len > SKIM_HD_SPOTDB_WAIT_MAX / 10) {
    g_ptr_array_remove_range(db->recs, 0, db->recs->len - SKIM_HD_SPOTDB_WAIT_MAX / 10);
  }
  g_mutex_unlock(&db->lock);
}

void skim_hd_spotdb_event(SkimHdSpotDb *db, const char *band, const char *kind, const char *json) {
  if (!db || !db->analysis || !kind) { return; }
  rec_add(db, REC_EVENT, band, kind, g_strdup_printf("{%s}", json ? json : ""));
}

void skim_hd_spotdb_phase_state(SkimHdSpotDb *db, const char *band, const char *json) {
  if (!db || !db->analysis || !json) { return; }
  const gint64 minute = g_get_real_time() / G_USEC_PER_SEC / 60;
  g_mutex_lock(&db->lock);
  const gboolean due = GPOINTER_TO_SIZE(g_hash_table_lookup(db->state_at, band ? band : "")) != (gsize)minute;
  if (due) { g_hash_table_replace(db->state_at, g_strdup(band ? band : ""), GSIZE_TO_POINTER((gsize)minute)); }
  g_mutex_unlock(&db->lock);
  if (due) { rec_add(db, REC_STATE, band, "state", g_strdup_printf("{%s}", json)); }
}

void skim_hd_spotdb_config(SkimHdSpotDb *db, const char *origin, const char *text) {
  if (!db || !db->analysis || !text) { return; }
  rec_add(db, REC_CONFIG, NULL, origin, g_strdup(text));
}

gboolean skim_hd_spotdb_flush(SkimHdSpotDb *db, GError **error) {
  return !db || drain(db, error);
}

static guint64 file_bytes(const char *path) {
  guint64 n = 0;
  const char *sfx[] = { "", "-wal" };
  for (guint i = 0; i < G_N_ELEMENTS(sfx); i++) {
    char *p = g_strconcat(path, sfx[i], NULL);
    GStatBuf sb;
    if (g_stat(p, &sb) == 0) { n += (guint64)sb.st_size; }
    g_free(p);
  }
  return n;
}

void skim_hd_spotdb_status(SkimHdSpotDb *db, SkimHdSpotDbStatus *st) {
  memset(st, 0, sizeof(*st));
  if (!db) { return; }
  g_mutex_lock(&db->lock);
  st->path = g_strdup(db->path);
  st->spots = db->n_spots;
  st->calls = db->n_calls;
  st->oldest_t = db->oldest_t;
  st->written = db->written;
  st->waiting = db->wait->len + db->recs->len;
  st->ctx_rows = db->ctx_rows;
  st->events = db->events;
  st->configs = db->configs;
  st->error = g_strdup(db->error);
  g_mutex_unlock(&db->lock);
  st->bytes = file_bytes(st->path);
  if (db->analysis) {
    char *a = g_build_filename(db->dir, "analysis.db", NULL);
    st->analysis_bytes = file_bytes(a);
    g_free(a);
  }
}

void skim_hd_spotdb_status_clear(SkimHdSpotDbStatus *st) {
  g_clear_pointer(&st->path, g_free);
  g_clear_pointer(&st->error, g_free);
}

/* ---- import ----------------------------------------------------------------------- */

/* The amateur band of a frequency (a spots.tsv line names none). */
static const char *band_of(double hz) {
  static const struct { double lo, hi; const char *name; } B[] = {
    { 1.80e6, 2.00e6, "160m" }, { 3.50e6, 4.00e6, "80m" }, { 5.25e6, 5.45e6, "60m" },
    { 7.00e6, 7.30e6, "40m" }, { 10.10e6, 10.15e6, "30m" }, { 14.00e6, 14.35e6, "20m" },
    { 18.068e6, 18.168e6, "17m" }, { 21.00e6, 21.45e6, "15m" }, { 24.89e6, 24.99e6, "12m" },
    { 28.00e6, 29.70e6, "10m" }, { 50.0e6, 54.0e6, "6m" },
  };
  for (guint i = 0; i < G_N_ELEMENTS(B); i++) {
    if (hz >= B[i].lo && hz <= B[i].hi) { return B[i].name; }
  }
  return "";
}

typedef struct { Conn *c; guint64 added, skipped; gboolean failed; } Imp;

static gboolean imp_one(Imp *im, const SkimHdSpot *s, const char *band) {
  const int r = put(im->c, s, band && band[0] && strcmp(band, "-") != 0 ? band : band_of(s->freq_hz),
                    NULL, TRUE);
  if (r < 0) { im->failed = TRUE; return FALSE; }
  if (r) { im->added++; } else { im->skipped++; }
  return TRUE;
}

static gboolean imp_spotlog(const SkimHdSpot *s, gpointer user) {
  return imp_one(user, s, NULL);
}

/* An [archive] line: "YYYY-MM-DD HH:MM:SS  khz  call  mode  snr  speed  band  source". */
static gboolean imp_archive_line(Imp *im, char *line) {
  char **f = g_strsplit(line, "\t", -1);
  gboolean ok = TRUE;
  if (g_strv_length(f) == 8) {
    SkimHdSpot s;
    memset(&s, 0, sizeof(s));
    char *iso = g_strdup_printf("%sZ", f[0]);
    iso[10] = 'T';
    GDateTime *d = strlen(f[0]) == 19 ? g_date_time_new_from_iso8601(iso, NULL) : NULL;
    g_free(iso);
    char *end;
    const double khz = g_ascii_strtod(f[1], &end);
    if (d && *end == '\0' && khz > 0 && f[2][0] && f[3][0]) {
      s.t = g_date_time_to_unix(d);
      s.freq_hz = khz * 1000.0;
      g_strlcpy(s.call, f[2], sizeof(s.call));
      g_strlcpy(s.mode, f[3], sizeof(s.mode));
      s.snr_db = g_ascii_strtod(f[4], NULL);
      s.speed = g_ascii_strtod(f[5], NULL);
      if (strcmp(f[7], "(not CQ)") == 0) { s.nocq = TRUE; }
      else if (strcmp(f[7], "local") != 0) { g_strlcpy(s.src, f[7], sizeof(s.src)); }
      ok = imp_one(im, &s, f[6]);
    }
    if (d) { g_date_time_unref(d); }
  }
  g_strfreev(f);
  return ok;
}

gboolean skim_hd_spotdb_import(const char *dir, const char *file, guint64 *added,
                               guint64 *skipped, GError **error) {
  char *path = g_build_filename(dir, "spots.db", NULL);
  g_mkdir_with_parents(dir, 0700);
  Conn c;
  if (!conn_open(&c, path, error)) { g_free(path); return FALSE; }
  g_free(path);
  /* the text, unpacked when gzip */
  GFile *gf = g_file_new_for_path(file);
  GInputStream *in = G_INPUT_STREAM(g_file_read(gf, NULL, error));
  g_object_unref(gf);
  if (!in) { conn_close(&c); return FALSE; }
  guint8 magic[2] = { 0 };
  GBufferedInputStream *buf = G_BUFFERED_INPUT_STREAM(g_buffered_input_stream_new(in));
  g_object_unref(in);
  g_buffered_input_stream_fill(buf, 2, NULL, NULL);
  gsize got = 0;
  const guint8 *peek = g_buffered_input_stream_peek_buffer(buf, &got);
  if (got >= 2) { memcpy(magic, peek, 2); }
  GInputStream *src = G_INPUT_STREAM(buf);
  if (magic[0] == 0x1f && magic[1] == 0x8b) {
    GZlibDecompressor *z = g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_GZIP);
    src = g_converter_input_stream_new(G_INPUT_STREAM(buf), G_CONVERTER(z));
    g_object_unref(z);
    g_object_unref(buf);
  }
  GDataInputStream *data = g_data_input_stream_new(src);
  g_object_unref(src);
  Imp im = { .c = &c };
  GError *e = NULL;
  gboolean ok = exec(c.db, "BEGIN IMMEDIATE", &e);
  gboolean spotlog = FALSE;
  GString *rest = NULL;                        /* a spots.tsv: read whole by spotlog.c */
  guint64 lines = 0;
  char *line;
  while (ok && (line = g_data_input_stream_read_line_utf8(data, NULL, NULL, &e))) {
    if (lines++ == 0) {
      spotlog = g_str_has_prefix(line, "# ionospotter spots") || g_str_has_prefix(line, "# skimmer spots");
      if (spotlog) { rest = g_string_new(NULL); }
    }
    if (spotlog) {
      g_string_append(rest, line);
      g_string_append_c(rest, '\n');
    } else if (line[0] != '#' && !imp_archive_line(&im, line)) {
      ok = sql_err(c.db, file, &e);
    }
    g_free(line);
    if (ok && !spotlog && lines % 20000 == 0) {   /* big files: commit as it goes */
      ok = exec(c.db, "COMMIT; BEGIN IMMEDIATE", &e);
    }
  }
  if (e) { ok = FALSE; }
  g_object_unref(data);
  if (ok && spotlog) {
    /* spotlog.c parses it: a log with no age limit, read back, every spot */
    char *tmp = NULL;
    const int fd = g_file_open_tmp("ionospotter-import-XXXXXX", &tmp, &e);
    ok = fd >= 0 && g_file_set_contents(tmp, rest->str, (gssize)rest->len, &e);
    if (fd >= 0) { close(fd); }
    if (ok) {
      const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
      SkimHdSpotLog *l = skim_hd_spotlog_new(now, G_MAXUINT);
      skim_hd_spotlog_load(l, tmp, now);
      skim_hd_spotlog_foreach_newest(l, imp_spotlog, &im);
      skim_hd_spotlog_free(l);
      if (im.failed) { ok = sql_err(c.db, file, &e); }
    }
    if (tmp) { g_unlink(tmp); g_free(tmp); }
  }
  if (rest) { g_string_free(rest, TRUE); }
  if (ok) { ok = exec(c.db, "COMMIT", &e); }
  if (!ok) { exec(c.db, "ROLLBACK", NULL); }
  if (ok) {
    meta_put(c.db, "n_spots", one_int(c.db, "SELECT count(*) FROM spots"));
    meta_put(c.db, "n_calls", one_int(c.db, "SELECT count(*) FROM calls"));
    meta_put(c.db, "oldest_t", one_int(c.db, "SELECT min(t) FROM spots"));
  }
  conn_close(&c);
  if (added) { *added = im.added; }
  if (skipped) { *skipped = im.skipped; }
  if (e) { g_propagate_prefixed_error(error, e, "%s: ", file); }
  return ok;
}
