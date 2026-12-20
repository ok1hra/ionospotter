/* whist.c — the cluster's workers' machines in their hub's history (whist.h).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "whist.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

#include "json.h"

#define NTIER   3
#define MAGIC   0x54534857u              /* "WHST" */
#define VERSION 3                        /* 2026-12-20: + the losses (1, 2: carried over) */

static const struct { guint res, len; } TIER[NTIER] = {
  { 1, 7 * 24 * 60 },                          /* 1 min × 7 days  (stats.h's rings) */
  { 15, 90 * 24 * 4 },                         /* 15 min × 90 days               */
  { 60, 2 * 365 * 24 },                        /* 1 h × 2 years                  */
};

typedef enum { AGG_MEAN, AGG_MAX, AGG_LAST, AGG_SUM } Agg;
const char *const SKIM_WH_KEY[SKIM_WH_N] = { "cpu", "cpu_helpers", "cpu_temp", "lost", "cpus",
                                             "mem_anon", "mem_swap", "mem_helpers",
                                             "pipe_drop", "pipe_blocks", "ft8_skip", "ft8_cycles", "js8_skip", "js8_periods",
                                             "digi_drop", "v4_late", "lost_mean", "digi_drop_mean", "v4_late_mean" };
static const Agg AGG[SKIM_WH_N] = { AGG_MEAN, AGG_MEAN, AGG_MAX, AGG_MAX, AGG_LAST, AGG_MEAN, AGG_MEAN, AGG_MEAN,
                                    AGG_SUM, AGG_SUM, AGG_SUM, AGG_SUM, AGG_SUM, AGG_SUM,
                                    AGG_MAX, AGG_MAX, AGG_MEAN, AGG_MEAN, AGG_MEAN };

typedef struct {
  gint64  start;                               /* unix minute, 0 = empty      */
  float   v[SKIM_WH_N];                        /* MEAN: the sum; else the value */
  guint16 n[SKIM_WH_N];                        /* minutes in it                */
} Slot;

/* Version 1 (2026-12-16 … 12-19): the first five values, no memory;
 * version 2 (… 12-20): the first eight, no losses. */
#define V1_N 5
#define V2_N 8
typedef struct {
  gint64  start;
  float   v[V1_N];
  guint16 n[V1_N];
} SlotV1;
typedef struct {
  gint64  start;
  float   v[V2_N];
  guint16 n[V2_N];
} SlotV2;

typedef struct {
  char    *name;
  Slot    *ring[NTIER];
  gboolean dirty;
} Worker;

struct _SkimHdWhist {
  char       *dir;
  GMutex      lock;
  GHashTable *w;                               /* name → Worker*              */
};

static gboolean name_ok(const char *n) {
  const gsize len = n ? strlen(n) : 0;
  if (!len || len > 39 || n[0] == '.') { return FALSE; }
  for (const char *c = n; *c; c++) {
    if (!g_ascii_isalnum(*c) && *c != '.' && *c != '_' && *c != '-') { return FALSE; }
  }
  return TRUE;
}

static Worker *worker_new(const char *name) {
  Worker *k = g_new0(Worker, 1);
  k->name = g_strdup(name);
  for (guint t = 0; t < NTIER; t++) { k->ring[t] = g_new0(Slot, TIER[t].len); }
  return k;
}

static void worker_free(gpointer p) {
  Worker *k = p;
  for (guint t = 0; t < NTIER; t++) { g_free(k->ring[t]); }
  g_free(k->name);
  g_free(k);
}

/* an older layout's slots into ours: its nv first values, the rest empty */
#define CARRY(T, NV)                                                         \
  for (guint s = 0; s < TIER[t].len; s++, p += sizeof(T)) {                  \
    T o;                                                                     \
    memcpy(&o, p, sizeof o);                                                 \
    Slot *sl = &k->ring[t][s];                                               \
    sl->start = o.start;                                                     \
    memcpy(sl->v, o.v, sizeof(float) * (NV));                                \
    memcpy(sl->n, o.n, sizeof(guint16) * (NV));                              \
  }

static void load(SkimHdWhist *w, const char *path, const char *name) {
  char *data = NULL;
  gsize len = 0;
  if (!g_file_get_contents(path, &data, &len, NULL)) { return; }
  guint32 head[4] = { 0 };
  gsize want = sizeof head, want1 = sizeof head, want2 = sizeof head;
  for (guint t = 0; t < NTIER; t++) {
    want += sizeof(Slot) * TIER[t].len;
    want1 += sizeof(SlotV1) * TIER[t].len;
    want2 += sizeof(SlotV2) * TIER[t].len;
  }
  if (len >= sizeof head) { memcpy(head, data, sizeof head); }
  const gboolean now = len == want && head[0] == MAGIC && head[1] == VERSION && head[2] == SKIM_WH_N &&
                       head[3] == sizeof(Slot);
  const gboolean v1 = len == want1 && head[0] == MAGIC && head[1] == 1 && head[2] == V1_N && head[3] == sizeof(SlotV1);
  const gboolean v2 = len == want2 && head[0] == MAGIC && head[1] == 2 && head[2] == V2_N && head[3] == sizeof(SlotV2);
  if (!now && !v1 && !v2) {
    g_message("workers' history: %s is of another layout — started again", path);
    g_free(data);
    return;
  }
  Worker *k = worker_new(name);
  const char *p = data + sizeof head;
  for (guint t = 0; t < NTIER; t++) {
    if (now) {
      memcpy(k->ring[t], p, sizeof(Slot) * TIER[t].len);
      p += sizeof(Slot) * TIER[t].len;
    } else if (v2) {
      CARRY(SlotV2, V2_N)
    } else {
      CARRY(SlotV1, V1_N)
    }
  }
  if (!now) {
    k->dirty = TRUE;                           /* written again in this layout */
    g_message("workers' history: %s carried over from version %u (no %s before)", path, head[1],
              v1 ? "memory and losses" : "losses");
  }
  g_hash_table_replace(w->w, k->name, k);
  g_free(data);
}

SkimHdWhist *skim_hd_whist_new(const char *dir) {
  SkimHdWhist *w = g_new0(SkimHdWhist, 1);
  w->dir = g_strdup(dir);
  g_mutex_init(&w->lock);
  w->w = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, worker_free);
  GDir *d = g_dir_open(dir, 0, NULL);
  for (const char *n; d && (n = g_dir_read_name(d));) {
    if (!g_str_has_suffix(n, ".bin")) { continue; }
    char *name = g_strndup(n, strlen(n) - 4);
    if (name_ok(name)) {
      char *p = g_build_filename(dir, n, NULL);
      load(w, p, name);
      g_free(p);
    }
    g_free(name);
  }
  if (d) { g_dir_close(d); }
  return w;
}

void skim_hd_whist_put(SkimHdWhist *w, const char *worker, gint64 minute, const float v[SKIM_WH_N]) {
  if (!w || !name_ok(worker) || minute <= 0) { return; }
  g_mutex_lock(&w->lock);
  Worker *k = g_hash_table_lookup(w->w, worker);
  if (!k && g_hash_table_size(w->w) < 64) {
    k = worker_new(worker);
    g_hash_table_replace(w->w, k->name, k);
  }
  for (guint t = 0; k && t < NTIER; t++) {
    const gint64 start = minute - minute % TIER[t].res;
    Slot *s = &k->ring[t][(guint64)(start / TIER[t].res) % TIER[t].len];
    if (s->start != start) {
      memset(s, 0, sizeof *s);
      s->start = start;
    }
    for (guint j = 0; j < SKIM_WH_N; j++) {
      if (!isfinite(v[j])) { continue; }
      switch (AGG[j]) {
        case AGG_MEAN:
        case AGG_SUM:  s->v[j] += v[j]; break;
        case AGG_MAX:  s->v[j] = s->n[j] ? MAX(s->v[j], v[j]) : v[j]; break;
        case AGG_LAST: s->v[j] = v[j]; break;
      }
      if (s->n[j] < G_MAXUINT16) { s->n[j]++; }
    }
  }
  if (k) { k->dirty = TRUE; }
  g_mutex_unlock(&w->lock);
}

gboolean skim_hd_whist_save(SkimHdWhist *w, GError **error) {
  if (!w) { return TRUE; }
  gboolean ok = TRUE;
  g_mutex_lock(&w->lock);
  GHashTableIter it;
  gpointer kp, vp;
  g_hash_table_iter_init(&it, w->w);
  while (g_hash_table_iter_next(&it, &kp, &vp)) {
    Worker *k = vp;
    if (!k->dirty) { continue; }
    if (g_mkdir_with_parents(w->dir, 0755) != 0) {
      g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s: %s", w->dir, g_strerror(errno));
      ok = FALSE;
      break;
    }
    const guint32 head[4] = { MAGIC, VERSION, SKIM_WH_N, sizeof(Slot) };
    GByteArray *b = g_byte_array_new();
    g_byte_array_append(b, (const guint8 *)head, sizeof head);
    for (guint t = 0; t < NTIER; t++) { g_byte_array_append(b, (const guint8 *)k->ring[t], sizeof(Slot) * TIER[t].len); }
    char *fn = g_strconcat(k->name, ".bin", NULL), *p = g_build_filename(w->dir, fn, NULL);
    GError *e = NULL;
    if (g_file_set_contents(p, (const char *)b->data, (gssize)b->len, &e)) {
      k->dirty = FALSE;
    } else {
      if (ok) { g_propagate_error(error, e); } else { g_error_free(e); }
      ok = FALSE;
    }
    g_free(p);
    g_free(fn);
    g_byte_array_unref(b);
  }
  g_mutex_unlock(&w->lock);
  return ok;
}

void skim_hd_whist_free(SkimHdWhist *w) {
  if (!w) { return; }
  GError *e = NULL;
  if (!skim_hd_whist_save(w, &e)) {
    g_warning("workers' history: %s", e->message);
    g_error_free(e);
  }
  g_hash_table_unref(w->w);
  g_mutex_clear(&w->lock);
  g_free(w->dir);
  g_free(w);
}

typedef struct { double acc; guint n; gint64 at; } Bucket;

static gint name_cmp(gconstpointer a, gconstpointer b) {
  return strcmp(*(const char *const *)a, *(const char *const *)b);
}

void skim_hd_whist_json(SkimHdWhist *w, GString *o, gint64 t0, guint step_min, guint res_min, guint n) {
  if (!w || !step_min || !n) { return; }
  guint t = 0;
  while (t + 1 < NTIER && TIER[t].res < res_min) { t++; }
  const gint64 first = t0 / 60, end = first + (gint64)step_min * n;
  g_mutex_lock(&w->lock);
  GPtrArray *names = g_ptr_array_new();       /* by name (GLib 2.74: no keys_as_ptr_array) */
  GList *keys = g_hash_table_get_keys(w->w);
  for (GList *l = keys; l; l = l->next) { g_ptr_array_add(names, l->data); }
  g_list_free(keys);
  g_ptr_array_sort(names, name_cmp);
  gboolean any = FALSE;
  Bucket *bk = g_new(Bucket, (gsize)n * SKIM_WH_N);
  for (guint i = 0; i < names->len; i++) {
    const Worker *k = g_hash_table_lookup(w->w, names->pdata[i]);
    memset(bk, 0, sizeof(Bucket) * n * SKIM_WH_N);
    gboolean has = FALSE;
    for (guint s = 0; s < TIER[t].len; s++) {
      const Slot *sl = &k->ring[t][s];
      if (!sl->start || sl->start < first || sl->start >= end) { continue; }
      const guint b = (guint)((sl->start - first) / step_min);
      for (guint j = 0; j < SKIM_WH_N; j++) {
        if (!sl->n[j]) { continue; }
        Bucket *x = &bk[(gsize)b * SKIM_WH_N + j];
        switch (AGG[j]) {
          case AGG_MEAN:
          case AGG_SUM:  x->acc += sl->v[j]; break;
          case AGG_MAX:  x->acc = x->n ? MAX(x->acc, sl->v[j]) : sl->v[j]; break;
          case AGG_LAST: if (!x->n || sl->start >= x->at) { x->acc = sl->v[j]; x->at = sl->start; } break;
        }
        x->n += sl->n[j];
        has = TRUE;
      }
    }
    if (!has) { continue; }
    g_string_append_printf(o, "%s\"", any ? "," : ",\"workers\":{");
    skim_json_append(o, k->name);
    g_string_append(o, "\":{");
    for (guint j = 0; j < SKIM_WH_N; j++) {
      g_string_append_printf(o, "%s\"%s\":[", j ? "," : "", SKIM_WH_KEY[j]);
      for (guint b = 0; b < n; b++) {
        const Bucket *x = &bk[(gsize)b * SKIM_WH_N + j];
        if (b) { g_string_append_c(o, ','); }
        if (!x->n) {
          g_string_append(o, "null");
          continue;
        }
        char num[G_ASCII_DTOSTR_BUF_SIZE];
        /* a count whole, as stats.json's own (the page takes it from the hub's) */
        g_ascii_formatd(num, sizeof num, AGG[j] == AGG_SUM ? "%.9g" : "%.4g", AGG[j] == AGG_MEAN ? x->acc / x->n : x->acc);
        g_string_append(o, num);
      }
      g_string_append_c(o, ']');
    }
    g_string_append_c(o, '}');
    any = TRUE;
  }
  if (any) { g_string_append_c(o, '}'); }
  g_free(bk);
  g_ptr_array_unref(names);
  g_mutex_unlock(&w->lock);
}
