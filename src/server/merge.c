/* merge.c — see merge.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "merge.h"

#include "../headless/json.h"

#include <math.h>
#include <string.h>

typedef struct {
  char   station[16];
  gint64 t;
  double hz, snr, wpm, ph;
  gboolean nocq;
  char   msg[64];
  char   how[8];
  char   alone[4];
} Rep;

typedef struct {
  char   call[16], band[8], mode[8];
  double hz;                       /* the first spotter's                     */
  gint64 first, last;
  GArray *reps;                    /* Rep, by first appearance                */
} Entry;

/* 500 stations in a contest stay far below both: what a flood may take */
#define ENTRIES_MAX 200000
#define JSON_MAX    20000          /* rows of the page's answer, the newest   */

struct _SkimSrvMerge {
  guint n;                         /* entries                                 */
  GHashTable *by_key;              /* "CALL|band|MODE" → GPtrArray of Entry*  */
};

static void entry_free(gpointer p) {
  Entry *e = p;
  g_array_unref(e->reps);
  g_free(e);
}

SkimSrvMerge *skim_srv_merge_new(void) {
  SkimSrvMerge *m = g_new0(SkimSrvMerge, 1);
  m->by_key = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
  return m;
}

void skim_srv_merge_free(SkimSrvMerge *m) {
  if (!m) { return; }
  g_hash_table_destroy(m->by_key);
  g_free(m);
}

static double tol_hz(const char *mode) {
  return strcmp(mode, "CW") == 0 || strcmp(mode, "RTTY") == 0 ? 300.0 : 50.0;
}

static void rep_set(Rep *r, const char *station, const SkimUpSpot *s) {
  g_strlcpy(r->station, station, sizeof(r->station));
  r->t = s->ts;
  r->hz = s->hz;
  r->snr = s->snr;
  r->wpm = s->wpm;
  r->ph = s->ph;
  r->nocq = s->nocq;
  g_strlcpy(r->msg, s->msg, sizeof(r->msg));
  g_strlcpy(r->how, s->how, sizeof(r->how));
  g_strlcpy(r->alone, s->alone, sizeof(r->alone));
}

static void drop_key(SkimSrvMerge *m, const SkimUpSpot *s, const char *band) {
  char *key = g_strdup_printf("%s|%s|%s", s->call, band, s->mode);
  g_hash_table_remove(m->by_key, key);
  g_free(key);
}

gboolean skim_srv_merge_add(SkimSrvMerge *m, const char *station, const SkimUpSpot *s, const char *band) {
  char *key = g_strdup_printf("%s|%s|%s", s->call, band, s->mode);
  GPtrArray *list = g_hash_table_lookup(m->by_key, key);
  if (!list) {
    list = g_ptr_array_new_with_free_func(entry_free);
    g_hash_table_replace(m->by_key, key, list);
  } else {
    g_free(key);
  }
  Entry *e = NULL;
  for (guint i = 0; i < list->len && !e; i++) {
    Entry *x = list->pdata[i];
    if (fabs(x->hz - s->hz) <= tol_hz(s->mode) && s->ts - x->last <= SKIM_SRV_MERGE_S &&
        x->first - s->ts <= SKIM_SRV_MERGE_S) {
      e = x;
    }
  }
  const gboolean fresh = !e;
  if (!e) {
    if (m->n >= ENTRIES_MAX) {
      if (!list->len) { drop_key(m, s, band); }
      return FALSE;
    }
    m->n++;
    e = g_new0(Entry, 1);
    g_strlcpy(e->call, s->call, sizeof(e->call));
    g_strlcpy(e->band, band, sizeof(e->band));
    g_strlcpy(e->mode, s->mode, sizeof(e->mode));
    e->hz = s->hz;
    e->first = e->last = s->ts;
    e->reps = g_array_new(FALSE, TRUE, sizeof(Rep));
    g_ptr_array_add(list, e);
  }
  Rep *r = NULL;
  for (guint i = 0; i < e->reps->len && !r; i++) {
    Rep *x = &g_array_index(e->reps, Rep, i);
    if (strcmp(x->station, station) == 0) { r = x; }
  }
  if (!r) {
    g_array_set_size(e->reps, e->reps->len + 1);
    r = &g_array_index(e->reps, Rep, e->reps->len - 1);
  }
  if (!r->station[0] || s->ts >= r->t) { rep_set(r, station, s); }
  if (s->ts > e->last) { e->last = s->ts; }
  if (s->ts < e->first) { e->first = s->ts; }
  return fresh;
}

static void num(GString *o, const char *k, double v, const char *fmt) {
  if (!isfinite(v)) { return; }
  char b[32];
  g_string_append_printf(o, ",\"%s\":%s", k, g_ascii_formatd(b, sizeof(b), fmt, v));
}

static void str(GString *o, const char *k, const char *v) {
  g_string_append_printf(o, ",\"%s\":\"", k);
  skim_json_append(o, v);
  g_string_append_c(o, '"');
}

static gint by_last(gconstpointer a, gconstpointer b) {
  const Entry *x = *(Entry *const *)a, *y = *(Entry *const *)b;
  return x->last < y->last ? 1 : x->last > y->last ? -1 : strcmp(x->call, y->call);
}

char *skim_srv_merge_json(SkimSrvMerge *m, gint64 now, gint64 minutes) {
  GPtrArray *all = g_ptr_array_new();
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, m->by_key);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    GPtrArray *list = v;
    for (guint i = 0; i < list->len; i++) {
      Entry *e = list->pdata[i];
      if (e->last >= now - minutes * 60) { g_ptr_array_add(all, e); }
    }
  }
  g_ptr_array_sort(all, by_last);
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"now\":%" G_GINT64_FORMAT ",\"minutes\":%" G_GINT64_FORMAT ",\"spots\":[", now, minutes);
  for (guint i = 0; i < MIN(all->len, JSON_MAX); i++) {
    const Entry *e = all->pdata[i];
    const Rep *r0 = &g_array_index(e->reps, Rep, 0);
    gboolean nocq = TRUE;
    const Rep *newest = r0;
    for (guint j = 0; j < e->reps->len; j++) {
      const Rep *r = &g_array_index(e->reps, Rep, j);
      nocq = nocq && r->nocq;
      if (r->t > newest->t) { newest = r; }
    }
    g_string_append_printf(o, "%s{\"t\":%" G_GINT64_FORMAT, i ? "," : "", e->last);
    str(o, "call", e->call);
    str(o, "mode", e->mode);
    num(o, "khz", e->hz / 1000.0, "%.2f");
    num(o, "snr", isfinite(r0->snr) ? round(r0->snr) : NAN, "%.0f");
    num(o, "speed", isfinite(r0->wpm) ? round(r0->wpm) : NAN, "%.0f");
    str(o, "band", e->band);
    str(o, "src", r0->station);
    g_string_append_printf(o, ",\"n\":%u", e->reps->len);
    if (nocq) { g_string_append(o, ",\"nocq\":true"); }
    if (newest->msg[0]) { str(o, "msg", newest->msg); }
    num(o, "phase", r0->ph, "%.1f");
    if (r0->how[0]) { str(o, "how", r0->how); }
    if (r0->alone[0]) { str(o, "alone", r0->alone); }   /* the first spotter's, as its numbers */
    g_string_append(o, ",\"reporters\":[");
    for (guint j = 0; j < e->reps->len; j++) {
      const Rep *r = &g_array_index(e->reps, Rep, j);
      g_string_append_printf(o, "%s{\"src\":\"", j ? "," : "");
      skim_json_append(o, r->station);
      g_string_append_printf(o, "\",\"t\":%" G_GINT64_FORMAT, r->t);
      num(o, "khz", r->hz / 1000.0, "%.2f");
      num(o, "snr", isfinite(r->snr) ? round(r->snr) : NAN, "%.0f");
      num(o, "speed", isfinite(r->wpm) ? round(r->wpm) : NAN, "%.0f");
      num(o, "phase", r->ph, "%.1f");
      if (r->how[0]) { str(o, "how", r->how); }
      if (r->alone[0]) { str(o, "alone", r->alone); }
      if (r->nocq) { g_string_append(o, ",\"nocq\":true"); }
      g_string_append_c(o, '}');
    }
    g_string_append(o, "]}");
  }
  g_string_append(o, "]}");
  g_ptr_array_free(all, TRUE);
  return g_string_free(o, FALSE);
}

GHashTable *skim_srv_merge_counts(SkimSrvMerge *m, gint64 since) {
  GHashTable *c = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, m->by_key);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    GPtrArray *list = v;
    for (guint i = 0; i < list->len; i++) {
      const Entry *e = list->pdata[i];
      for (guint j = 0; j < e->reps->len; j++) {
        const Rep *r = &g_array_index(e->reps, Rep, j);
        if (r->t < since) { continue; }
        const guint n = GPOINTER_TO_UINT(g_hash_table_lookup(c, r->station));
        g_hash_table_replace(c, g_strdup(r->station), GUINT_TO_POINTER(n + 1));
      }
    }
  }
  return c;
}

void skim_srv_merge_expire(SkimSrvMerge *m, gint64 now) {
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, m->by_key);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    GPtrArray *list = v;
    for (guint i = list->len; i-- > 0;) {
      if (((Entry *)list->pdata[i])->last < now - SKIM_SRV_MERGE_KEEP_S) {
        g_ptr_array_remove_index(list, i);
        m->n--;
      }
    }
    if (!list->len) { g_hash_table_iter_remove(&it); }
  }
}
