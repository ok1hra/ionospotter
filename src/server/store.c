/* store.c — see store.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "store.h"

#include <glib/gstdio.h>
#include <math.h>
#include <sqlite3.h>
#include <string.h>

#define FLUSH_MS   2000
#define GAP_MIN    3

typedef struct {
  int kind;                       /* 0 a spot, 1 a state                     */
  char station[16];
  SkimUpSpot sp;
  char band[8];
  char **items;
  gint64 t;
} Op;

typedef struct {                  /* an open interval: the writer's own      */
  gint64 rowid, a, b;
} Open;

struct _SkimSrvStore {
  sqlite3 *db;
  guint keep_days;
  GMutex lock;
  GCond cond;
  GQueue q;                       /* Op*                                     */
  gboolean stop, flush_now;
  guint64 req, done;              /* flush asked / written up to            */
  GThread *th;
  guint64 n_spots, n_intervals;
  GHashTable *ids;                /* call → station id (writer's)            */
  GHashTable *open;               /* "st|band|mode" → Open*                  */
  gint64 swept_day;
};

static void op_free(gpointer p) {
  Op *o = p;
  g_strfreev(o->items);
  g_free(o);
}

static const char SCHEMA[] =
  "PRAGMA journal_mode=WAL;"
  "PRAGMA synchronous=NORMAL;"
  "CREATE TABLE IF NOT EXISTS stations(id INTEGER PRIMARY KEY, call TEXT UNIQUE NOT NULL);"
  "CREATE TABLE IF NOT EXISTS spots(t INTEGER NOT NULL, st INTEGER NOT NULL, call TEXT NOT NULL,"
  " band TEXT NOT NULL, mode TEXT NOT NULL, hz REAL, snr REAL, wpm REAL, nocq INTEGER);"
  "CREATE INDEX IF NOT EXISTS spots_t ON spots(t);"
  "CREATE INDEX IF NOT EXISTS spots_st_t ON spots(st, t);"
  "CREATE TABLE IF NOT EXISTS active(st INTEGER NOT NULL, band TEXT NOT NULL, mode TEXT NOT NULL,"
  " a INTEGER NOT NULL, b INTEGER NOT NULL);"
  "CREATE INDEX IF NOT EXISTS active_st ON active(st, b);";

static gint64 station_id(SkimSrvStore *s, const char *call) {
  gpointer v = g_hash_table_lookup(s->ids, call);
  if (v) { return GPOINTER_TO_SIZE(v); }
  sqlite3_stmt *st = NULL;
  gint64 id = 0;
  sqlite3_prepare_v2(s->db, "INSERT OR IGNORE INTO stations(call) VALUES(?1)", -1, &st, NULL);
  sqlite3_bind_text(st, 1, call, -1, SQLITE_STATIC);
  sqlite3_step(st);
  sqlite3_finalize(st);
  sqlite3_prepare_v2(s->db, "SELECT id FROM stations WHERE call=?1", -1, &st, NULL);
  sqlite3_bind_text(st, 1, call, -1, SQLITE_STATIC);
  if (sqlite3_step(st) == SQLITE_ROW) { id = sqlite3_column_int64(st, 0); }
  sqlite3_finalize(st);
  if (id) { g_hash_table_replace(s->ids, g_strdup(call), GSIZE_TO_POINTER((gsize)id)); }
  return id;
}

static void bind_num(sqlite3_stmt *st, int i, double v) {
  if (isfinite(v)) { sqlite3_bind_double(st, i, v); } else { sqlite3_bind_null(st, i); }
}

static void write_spot(SkimSrvStore *s, const Op *o) {
  const gint64 id = station_id(s, o->station);
  if (!id) { return; }
  sqlite3_stmt *st = NULL;
  if (sqlite3_prepare_v2(s->db, "INSERT INTO spots(t,st,call,band,mode,hz,snr,wpm,nocq) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9)",
                         -1, &st, NULL) != SQLITE_OK) {
    return;
  }
  sqlite3_bind_int64(st, 1, o->sp.ts);
  sqlite3_bind_int64(st, 2, id);
  sqlite3_bind_text(st, 3, o->sp.call, -1, SQLITE_STATIC);
  sqlite3_bind_text(st, 4, o->band, -1, SQLITE_STATIC);
  sqlite3_bind_text(st, 5, o->sp.mode, -1, SQLITE_STATIC);
  sqlite3_bind_double(st, 6, o->sp.hz);
  bind_num(st, 7, o->sp.snr);
  bind_num(st, 8, o->sp.wpm);
  sqlite3_bind_int(st, 9, o->sp.nocq ? 1 : 0);
  if (sqlite3_step(st) == SQLITE_DONE) { s->n_spots++; }
  sqlite3_finalize(st);
}

static void write_state(SkimSrvStore *s, const Op *o) {
  const gint64 id = station_id(s, o->station);
  const gint64 m = o->t / 60;
  for (char **it = o->items; id && it && *it; it++) {
    const char *colon = strchr(*it, ':');
    if (!colon || colon == *it || !colon[1] || strlen(*it) > 20) { continue; }
    char *band = g_strndup(*it, colon - *it);
    const char *mode = colon + 1;
    char *key = g_strdup_printf("%" G_GINT64_FORMAT "|%s|%s", id, band, mode);
    Open *op = g_hash_table_lookup(s->open, key);
    sqlite3_stmt *st = NULL;
    if (op && m >= op->b && m - op->b <= GAP_MIN) {          /* still on: longer */
      if (m > op->b) {
        sqlite3_prepare_v2(s->db, "UPDATE active SET b=?1 WHERE rowid=?2", -1, &st, NULL);
        sqlite3_bind_int64(st, 1, m);
        sqlite3_bind_int64(st, 2, op->rowid);
        sqlite3_step(st);
        sqlite3_finalize(st);
        op->b = m;
      }
      g_free(key);
    } else if (!op || m > op->b) {                           /* a new interval */
      sqlite3_prepare_v2(s->db, "INSERT INTO active(st,band,mode,a,b) VALUES(?1,?2,?3,?4,?4)", -1, &st, NULL);
      sqlite3_bind_int64(st, 1, id);
      sqlite3_bind_text(st, 2, band, -1, SQLITE_STATIC);
      sqlite3_bind_text(st, 3, mode, -1, SQLITE_STATIC);
      sqlite3_bind_int64(st, 4, m);
      if (sqlite3_step(st) == SQLITE_DONE) {
        Open *n = g_new0(Open, 1);
        n->rowid = sqlite3_last_insert_rowid(s->db);
        n->a = n->b = m;
        g_hash_table_replace(s->open, key, n);
        s->n_intervals++;
      } else {
        g_free(key);
      }
      sqlite3_finalize(st);
    } else {
      g_free(key);                                           /* older than kept: past */
    }
    g_free(band);
  }
}

static void sweep(SkimSrvStore *s) {
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  if (now / 86400 == s->swept_day) { return; }
  s->swept_day = now / 86400;
  const gint64 cut = now - (gint64)s->keep_days * 86400;
  sqlite3_stmt *st = NULL;
  sqlite3_prepare_v2(s->db, "DELETE FROM spots WHERE t < ?1", -1, &st, NULL);
  sqlite3_bind_int64(st, 1, cut);
  sqlite3_step(st);
  sqlite3_finalize(st);
  sqlite3_prepare_v2(s->db, "DELETE FROM active WHERE b < ?1", -1, &st, NULL);
  sqlite3_bind_int64(st, 1, cut / 60);
  sqlite3_step(st);
  sqlite3_finalize(st);
}

static gpointer writer(gpointer data) {
  SkimSrvStore *s = data;
  g_mutex_lock(&s->lock);
  for (;;) {
    const gint64 until = g_get_monotonic_time() + FLUSH_MS * 1000;
    while (!s->stop && !s->flush_now && g_cond_wait_until(&s->cond, &s->lock, until)) {}
    GQueue batch = s->q;
    g_queue_init(&s->q);
    const guint64 gen = s->req;
    const gboolean stop = s->stop;
    s->flush_now = FALSE;
    g_mutex_unlock(&s->lock);
    if (batch.length) {
      sqlite3_exec(s->db, "BEGIN", NULL, NULL, NULL);
      for (GList *l = batch.head; l; l = l->next) {
        const Op *o = l->data;
        if (o->kind == 0) { write_spot(s, o); } else { write_state(s, o); }
      }
      if (sqlite3_exec(s->db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) {
        g_warning("store: %s", sqlite3_errmsg(s->db));
        sqlite3_exec(s->db, "ROLLBACK", NULL, NULL, NULL);
      }
    }
    g_queue_clear_full(&batch, op_free);
    sweep(s);
    g_mutex_lock(&s->lock);
    s->done = gen;
    g_cond_broadcast(&s->cond);
    if (stop) { break; }
  }
  g_mutex_unlock(&s->lock);
  return NULL;
}

SkimSrvStore *skim_srv_store_open(const char *dir, guint keep_days, GError **error) {
  g_mkdir_with_parents(dir, 0700);
  char *path = g_build_filename(dir, "spots.db", NULL);
  SkimSrvStore *s = g_new0(SkimSrvStore, 1);
  if (sqlite3_open_v2(path, &s->db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, NULL) != SQLITE_OK ||
      sqlite3_exec(s->db, SCHEMA, NULL, NULL, NULL) != SQLITE_OK) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "%s: %s", path, s->db ? sqlite3_errmsg(s->db) : "?");
    sqlite3_close(s->db);
    g_free(s);
    g_free(path);
    return NULL;
  }
  g_chmod(path, 0600);
  g_free(path);
  sqlite3_busy_timeout(s->db, 5000);
  s->keep_days = keep_days ? keep_days : 365;
  g_mutex_init(&s->lock);
  g_cond_init(&s->cond);
  g_queue_init(&s->q);
  s->ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  s->open = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  s->th = g_thread_new("skim-store", writer, s);
  return s;
}

void skim_srv_store_free(SkimSrvStore *s) {
  if (!s) { return; }
  g_mutex_lock(&s->lock);
  s->stop = TRUE;
  g_cond_broadcast(&s->cond);
  g_mutex_unlock(&s->lock);
  g_thread_join(s->th);
  g_queue_clear_full(&s->q, op_free);
  g_hash_table_destroy(s->ids);
  g_hash_table_destroy(s->open);
  sqlite3_close(s->db);
  g_mutex_clear(&s->lock);
  g_cond_clear(&s->cond);
  g_free(s);
}

static void push(SkimSrvStore *s, Op *o) {
  g_mutex_lock(&s->lock);
  if (s->q.length < 200000) { g_queue_push_tail(&s->q, o); } else { op_free(o); }
  g_mutex_unlock(&s->lock);
}

void skim_srv_store_spot(SkimSrvStore *s, const char *station, const SkimUpSpot *sp, const char *band) {
  if (!s) { return; }
  Op *o = g_new0(Op, 1);
  g_strlcpy(o->station, station, sizeof(o->station));
  o->sp = *sp;
  g_strlcpy(o->band, band, sizeof(o->band));
  push(s, o);
}

void skim_srv_store_state(SkimSrvStore *s, const char *station, const char *const *items, gint64 t) {
  if (!s) { return; }
  Op *o = g_new0(Op, 1);
  o->kind = 1;
  g_strlcpy(o->station, station, sizeof(o->station));
  o->items = g_strdupv((char **)items);
  o->t = t;
  push(s, o);
}

void skim_srv_store_counts(SkimSrvStore *s, guint64 *spots, guint64 *intervals) {
  g_mutex_lock(&s->lock);
  if (spots) { *spots = s->n_spots; }
  if (intervals) { *intervals = s->n_intervals; }
  g_mutex_unlock(&s->lock);
}

void skim_srv_store_flush(SkimSrvStore *s) {
  g_mutex_lock(&s->lock);
  const guint64 want = ++s->req;
  s->flush_now = TRUE;
  g_cond_broadcast(&s->cond);
  while (s->done < want) { g_cond_wait(&s->cond, &s->lock); }
  g_mutex_unlock(&s->lock);
}
