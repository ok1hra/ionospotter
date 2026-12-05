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

typedef struct {
  SkimHdSpot s;
  char       band[16];
} Item;

/* One connection and what it keeps: the statements, the dictionaries. */
typedef struct {
  sqlite3      *db;
  sqlite3_stmt *ins_spot, *ins_call, *get_call, *ins_dict, *get_dict, *hourly, *dup;
  GHashTable   *calls;                /* call → id                            */
  GHashTable   *dict;                 /* "kind\x1fname" → id                  */
} Conn;

struct _SkimHdSpotDb {
  char      *dir, *path;
  guint      keep_days;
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
                         c->hourly, c->dup };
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
static int put(Conn *c, const SkimHdSpot *s, const char *band, gboolean check_dup) {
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
  return rc == SQLITE_DONE ? 1 : -1;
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
  g_mutex_lock(&db->lock);
  db->n_spots = (guint64)n;
  db->n_calls = (guint64)k;
  db->oldest_t = o;
  g_mutex_unlock(&db->lock);
  db->counted_at = g_get_monotonic_time() / G_USEC_PER_SEC;
}

/* Let old spots go (keep_days), under wlock. The calls nobody spots any
 * more stay: a search for them still names when they were last heard in
 * the hourly aggregate's time. */
static void retain(SkimHdSpotDb *db) {
  db->retained_at = g_get_monotonic_time() / G_USEC_PER_SEC;
  if (!db->keep_days) { return; }
  sqlite3_stmt *st = NULL;
  const gint64 before = g_get_real_time() / G_USEC_PER_SEC - (gint64)db->keep_days * 86400;
  if (sqlite3_prepare_v2(db->c.db, "DELETE FROM spots WHERE t < ?", -1, &st, NULL) == SQLITE_OK) {
    sqlite3_bind_int64(st, 1, before);
    if (sqlite3_step(st) != SQLITE_DONE) { g_warning("spotdb: %s", sqlite3_errmsg(db->c.db)); }
  }
  sqlite3_finalize(st);
  count(db);
}

/* Write items [0, n) in one transaction; under wlock. */
static gboolean write_items(SkimHdSpotDb *db, const Item *it, guint n, GError **error) {
  Conn *c = &db->c;
  if (!exec(c->db, "BEGIN IMMEDIATE", error)) { return FALSE; }
  guint added = 0;
  gint64 oldest = 0;
  for (guint i = 0; i < n; i++) {
    const int r = put(c, &it[i].s, it[i].band, FALSE);
    if (r < 0) {
      sql_err(c->db, "spot", error);
      exec(c->db, "ROLLBACK", NULL);
      g_hash_table_remove_all(c->calls);   /* ids made in the transaction are gone */
      g_hash_table_remove_all(c->dict);
      return FALSE;
    }
    added += r;
    if (r && (!oldest || it[i].s.t < oldest)) { oldest = it[i].s.t; }
  }
  const gint64 ncalls = one_int(c->db, "SELECT count(*) FROM calls");
  g_mutex_lock(&db->lock);
  db->n_spots += added;
  db->n_calls = (guint64)ncalls;
  if (oldest && (!db->oldest_t || oldest < db->oldest_t)) { db->oldest_t = oldest; }
  const gint64 ns = db->n_spots, nc = db->n_calls, ot = db->oldest_t;
  g_mutex_unlock(&db->lock);
  meta_put(c->db, "n_spots", ns);
  meta_put(c->db, "n_calls", nc);
  meta_put(c->db, "oldest_t", ot);
  meta_put(c->db, "updated_t", g_get_real_time() / G_USEC_PER_SEC);
  if (!exec(c->db, "COMMIT", error)) {
    exec(c->db, "ROLLBACK", NULL);
    g_hash_table_remove_all(c->calls);
    g_hash_table_remove_all(c->dict);
    return FALSE;
  }
  g_mutex_lock(&db->lock);
  db->written += added;
  g_mutex_unlock(&db->lock);
  return TRUE;
}

/* Take the queue and write it; on an error it waits again, ahead. */
static gboolean drain(SkimHdSpotDb *db, GError **error) {
  g_mutex_lock(&db->lock);
  GArray *batch = db->wait;
  db->wait = g_array_new(FALSE, FALSE, sizeof(Item));
  g_mutex_unlock(&db->lock);
  gboolean ok = TRUE;
  guint done = 0;
  GError *e = NULL;
  g_mutex_lock(&db->wlock);
  while (ok && done < batch->len) {
    const guint n = MIN(BATCH_MAX, batch->len - done);
    ok = write_items(db, &g_array_index(batch, Item, done), n, &e);
    if (ok) { done += n; }
  }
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
  }
  g_mutex_unlock(&db->lock);
  if (batch) { g_array_unref(batch); }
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
    const gboolean stop = db->stop, any = db->wait->len > 0;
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

SkimHdSpotDb *skim_hd_spotdb_open(const char *dir, guint keep_days, GError **error) {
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
  db->keep_days = keep_days;
  if (!conn_open(&db->c, db->path, error)) {
    g_free(db->path);
    g_free(db->dir);
    g_free(db);
    return NULL;
  }
  g_chmod(db->path, 0600);
  g_mutex_init(&db->wlock);
  g_mutex_init(&db->lock);
  g_cond_init(&db->cond);
  db->wait = g_array_new(FALSE, FALSE, sizeof(Item));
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
  exec(db->c.db, "PRAGMA optimize;", NULL);
  conn_close(&db->c);
  g_array_unref(db->wait);
  g_cond_clear(&db->cond);
  g_mutex_clear(&db->lock);
  g_mutex_clear(&db->wlock);
  g_free(db->error);
  g_free(db->path);
  g_free(db->dir);
  g_free(db);
}

void skim_hd_spotdb_add(SkimHdSpotDb *db, const SkimHdSpot *s, const char *band) {
  if (!db || !s) { return; }
  Item it;
  memset(&it, 0, sizeof(it));
  it.s = *s;
  g_strlcpy(it.band, band ? band : "", sizeof(it.band));
  g_mutex_lock(&db->lock);
  g_array_append_val(db->wait, it);
  if (db->wait->len > SKIM_HD_SPOTDB_WAIT_MAX) {
    g_array_remove_range(db->wait, 0, db->wait->len - SKIM_HD_SPOTDB_WAIT_MAX);
  }
  if (db->wait->len >= BATCH_MAX) { g_cond_signal(&db->cond); }
  g_mutex_unlock(&db->lock);
}

gboolean skim_hd_spotdb_flush(SkimHdSpotDb *db, GError **error) {
  return !db || drain(db, error);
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
  st->waiting = db->wait->len;
  st->error = g_strdup(db->error);
  g_mutex_unlock(&db->lock);
  const char *sfx[] = { "", "-wal" };
  for (guint i = 0; i < G_N_ELEMENTS(sfx); i++) {
    char *p = g_strconcat(st->path, sfx[i], NULL);
    GStatBuf sb;
    if (g_stat(p, &sb) == 0) { st->bytes += (guint64)sb.st_size; }
    g_free(p);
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
  const int r = put(im->c, s, band && band[0] && strcmp(band, "-") != 0 ? band : band_of(s->freq_hz), TRUE);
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
