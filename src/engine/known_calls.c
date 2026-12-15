/* known_calls.c — see known_calls.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "known_calls.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <glib/gstdio.h>

#define MEMO_MAX 200000                /* candidates remembered for one day   */

typedef struct {
  gint        day;
  double      seconds;
  GHashTable *h;                       /* id + 1 → spots                     */
} Day;

typedef struct {
  const char *s;
  guint64     m;                       /* the characters it has (one bit each) */
  guint       len;
  guint32     n;                       /* spots in the window                */
} Ent;

typedef struct {
  gint        day;
  double      hist;                    /* days listened to in the window     */
  GArray     *ent;                     /* Ent: the calls with spots in it    */
  GHashTable *memo;                    /* cand → float[SKIM_KNOWN_NF]        */
} Snap;

struct _SkimKnown {
  GMutex        lock;
  guint         days;
  GStringChunk *chunk;
  GHashTable   *ids;                   /* call → id + 1                      */
  GPtrArray    *names;                 /* id → call (in chunk)               */
  GHashTable   *dayt;                  /* day → Day*                         */
  Snap         *snap;                  /* the last day asked about           */
};

static SkimKnown *global;

gint skim_known_day(double t) { return (gint)floor(t / 86400.0); }

static void day_free(gpointer p) {
  Day *d = p;
  g_hash_table_unref(d->h);
  g_free(d);
}

static void snap_free(Snap *s) {
  if (!s) { return; }
  g_array_unref(s->ent);
  g_hash_table_unref(s->memo);
  g_free(s);
}

SkimKnown *skim_known_new(guint days) {
  SkimKnown *k = g_new0(SkimKnown, 1);
  g_mutex_init(&k->lock);
  k->days = days ? days : 30;
  k->chunk = g_string_chunk_new(1 << 16);
  k->ids = g_hash_table_new(g_str_hash, g_str_equal);
  k->names = g_ptr_array_new();
  k->dayt = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, day_free);
  return k;
}

void skim_known_free(SkimKnown *k) {
  if (!k) { return; }
  if (global == k) { global = NULL; }
  snap_free(k->snap);
  g_hash_table_unref(k->dayt);
  g_ptr_array_unref(k->names);
  g_hash_table_unref(k->ids);
  g_string_chunk_free(k->chunk);
  g_mutex_clear(&k->lock);
  g_free(k);
}

static guint intern(SkimKnown *k, const char *call) {
  gpointer v = g_hash_table_lookup(k->ids, call);
  if (v) { return GPOINTER_TO_UINT(v) - 1; }
  char *s = g_string_chunk_insert(k->chunk, call);
  const guint id = k->names->len;
  g_ptr_array_add(k->names, s);
  g_hash_table_insert(k->ids, s, GUINT_TO_POINTER(id + 1));
  return id;
}

static Day *day_get(SkimKnown *k, gint day) {
  Day *d = g_hash_table_lookup(k->dayt, GINT_TO_POINTER(day));
  if (!d) {
    d = g_new0(Day, 1);
    d->day = day;
    d->h = g_hash_table_new(g_direct_hash, g_direct_equal);
    g_hash_table_insert(k->dayt, GINT_TO_POINTER(day), d);
  }
  return d;
}

/* a day inside the window of the snapshot's day changed: build it again */
static void touched(SkimKnown *k, gint day) {
  if (k->snap && day < k->snap->day && day >= k->snap->day - (gint)k->days) {
    snap_free(k->snap);
    k->snap = NULL;
  }
}

void skim_known_add(SkimKnown *k, gint day, const char *call, guint n) {
  if (!call || !*call || !n) { return; }
  g_mutex_lock(&k->lock);
  Day *d = day_get(k, day);
  const guint id = intern(k, call);
  gpointer key = GUINT_TO_POINTER(id + 1);
  const guint have = GPOINTER_TO_UINT(g_hash_table_lookup(d->h, key));
  g_hash_table_insert(d->h, key, GUINT_TO_POINTER(have + n));
  touched(k, day);
  g_mutex_unlock(&k->lock);
}

void skim_known_cover(SkimKnown *k, gint day, double seconds) {
  g_mutex_lock(&k->lock);
  day_get(k, day)->seconds += seconds;
  touched(k, day);
  g_mutex_unlock(&k->lock);
}

static char *day_name(gint day) {
  GDateTime *t = g_date_time_new_from_unix_utc((gint64)day * 86400);
  char *s = g_date_time_format(t, "%Y%m%d.tsv");
  g_date_time_unref(t);
  return s;
}

static gboolean day_of_name(const char *name, gint *day) {
  int y, m, d;
  char tail[8];
  if (strlen(name) != 12 || sscanf(name, "%4d%2d%2d.%3s", &y, &m, &d, tail) != 4 || strcmp(tail, "tsv") != 0) {
    return FALSE;
  }
  if (!g_date_valid_dmy((GDateDay)d, (GDateMonth)m, (GDateYear)y)) { return FALSE; }
  GDateTime *t = g_date_time_new_utc(y, m, d, 0, 0, 0);
  if (!t) { return FALSE; }
  *day = (gint)(g_date_time_to_unix(t) / 86400);
  g_date_time_unref(t);
  return TRUE;
}

guint skim_known_load_dir(SkimKnown *k, const char *dir) {
  GDir *gd = g_dir_open(dir, 0, NULL);
  if (!gd) { return 0; }
  guint nd = 0;
  const char *name;
  while ((name = g_dir_read_name(gd))) {
    gint day;
    if (!day_of_name(name, &day)) { continue; }
    char *p = g_build_filename(dir, name, NULL);
    FILE *f = fopen(p, "r");
    g_free(p);
    if (!f) { continue; }
    char line[256];
    double secs = 0;
    while (fgets(line, sizeof line, f)) {
      if (line[0] == '#') {
        double s;
        if (sscanf(line, "# seconds %lf", &s) == 1) { secs = s; }
        continue;
      }
      char *tab = strchr(line, '\t');
      if (!tab) { continue; }
      *tab = '\0';
      const long n = strtol(tab + 1, NULL, 10);
      if (n > 0 && line[0]) { skim_known_add(k, day, line, (guint)n); }
    }
    fclose(f);
    skim_known_cover(k, day, secs);
    nd++;
  }
  g_dir_close(gd);
  return nd;
}

static gint cnt_cmp(gconstpointer a, gconstpointer b, gpointer names) {
  const char *x = g_ptr_array_index((GPtrArray *)names, GPOINTER_TO_UINT(*(gpointer const *)a) - 1);
  const char *y = g_ptr_array_index((GPtrArray *)names, GPOINTER_TO_UINT(*(gpointer const *)b) - 1);
  return strcmp(x, y);
}

gboolean skim_known_save_day(SkimKnown *k, const char *dir, gint day, GError **error) {
  if (g_mkdir_with_parents(dir, 0755) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s: %s", dir, g_strerror(errno));
    return FALSE;
  }
  GString *o = g_string_new(NULL);
  g_mutex_lock(&k->lock);
  Day *d = g_hash_table_lookup(k->dayt, GINT_TO_POINTER(day));
  g_string_append_printf(o, "# seconds %.0f\n", d ? d->seconds : 0.0);
  if (d) {
    GPtrArray *keys = g_ptr_array_new();
    GHashTableIter it;
    gpointer hk;
    g_hash_table_iter_init(&it, d->h);
    while (g_hash_table_iter_next(&it, &hk, NULL)) { g_ptr_array_add(keys, hk); }
    g_ptr_array_sort_with_data(keys, cnt_cmp, k->names);
    for (guint i = 0; i < keys->len; i++) {
      gpointer key = keys->pdata[i];
      g_string_append_printf(o, "%s\t%u\n", (const char *)g_ptr_array_index(k->names, GPOINTER_TO_UINT(key) - 1),
                             GPOINTER_TO_UINT(g_hash_table_lookup(d->h, key)));
    }
    g_ptr_array_unref(keys);
  }
  g_mutex_unlock(&k->lock);
  char *name = day_name(day);
  char *p = g_build_filename(dir, name, NULL);
  const gboolean ok = g_file_set_contents(p, o->str, (gssize)o->len, error);
  g_free(p);
  g_free(name);
  g_string_free(o, TRUE);
  return ok;
}

void skim_known_prune(SkimKnown *k, gint day, guint keep) {
  g_mutex_lock(&k->lock);
  GHashTableIter it;
  gpointer key, val;
  g_hash_table_iter_init(&it, k->dayt);
  while (g_hash_table_iter_next(&it, &key, &val)) {
    if (GPOINTER_TO_INT(key) < day - (gint)keep) { g_hash_table_iter_remove(&it); }
  }
  /* the calls no day holds any more: a fresh intern table once they are
   * as many as the rest */
  GHashTable *live = g_hash_table_new(g_direct_hash, g_direct_equal);
  g_hash_table_iter_init(&it, k->dayt);
  while (g_hash_table_iter_next(&it, &key, &val)) {
    GHashTableIter j;
    gpointer ck;
    g_hash_table_iter_init(&j, ((Day *)val)->h);
    while (g_hash_table_iter_next(&j, &ck, NULL)) { g_hash_table_add(live, ck); }
  }
  if (k->names->len > 2 * g_hash_table_size(live) + 1000) {
    GStringChunk *chunk = g_string_chunk_new(1 << 16);
    GHashTable *ids = g_hash_table_new(g_str_hash, g_str_equal);
    GPtrArray *names = g_ptr_array_new();
    g_hash_table_iter_init(&it, k->dayt);
    while (g_hash_table_iter_next(&it, &key, &val)) {
      Day *d = val;
      GHashTable *h = g_hash_table_new(g_direct_hash, g_direct_equal);
      GHashTableIter j;
      gpointer ck, cv;
      g_hash_table_iter_init(&j, d->h);
      while (g_hash_table_iter_next(&j, &ck, &cv)) {
        const char *s = g_ptr_array_index(k->names, GPOINTER_TO_UINT(ck) - 1);
        gpointer nid = g_hash_table_lookup(ids, s);
        if (!nid) {
          char *c = g_string_chunk_insert(chunk, s);
          g_ptr_array_add(names, c);
          nid = GUINT_TO_POINTER(names->len);
          g_hash_table_insert(ids, c, nid);
        }
        g_hash_table_insert(h, nid, cv);
      }
      g_hash_table_unref(d->h);
      d->h = h;
    }
    g_hash_table_unref(k->ids);
    g_ptr_array_unref(k->names);
    g_string_chunk_free(k->chunk);
    k->chunk = chunk;
    k->ids = ids;
    k->names = names;
    snap_free(k->snap);
    k->snap = NULL;
  }
  g_hash_table_unref(live);
  g_mutex_unlock(&k->lock);
}

static guint64 cmask(const char *s) {
  guint64 m = 0;
  for (; *s; s++) {
    const unsigned char c = (unsigned char)*s;
    const int b = c >= 'A' && c <= 'Z' ? c - 'A' : c >= '0' && c <= '9' ? 26 + c - '0' : c == '/' ? 36 : 37 + c % 27;
    m |= G_GUINT64_CONSTANT(1) << b;
  }
  return m;
}

static double hist_locked(SkimKnown *k, gint day) {
  double s = 0;
  for (gint d = day - (gint)k->days; d < day; d++) {
    const Day *x = g_hash_table_lookup(k->dayt, GINT_TO_POINTER(d));
    if (x) { s += MIN(x->seconds, 86400.0); }
  }
  return s / 86400.0;
}

double skim_known_history(SkimKnown *k, gint day) {
  g_mutex_lock(&k->lock);
  const double h = hist_locked(k, day);
  g_mutex_unlock(&k->lock);
  return h;
}

static Snap *snap_build(SkimKnown *k, gint day) {
  Snap *s = g_new0(Snap, 1);
  s->day = day;
  s->hist = hist_locked(k, day);
  s->ent = g_array_new(FALSE, FALSE, sizeof(Ent));
  s->memo = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  guint32 *sum = g_new0(guint32, k->names->len ? k->names->len : 1);
  for (gint d = day - (gint)k->days; d < day; d++) {
    const Day *x = g_hash_table_lookup(k->dayt, GINT_TO_POINTER(d));
    if (!x) { continue; }
    GHashTableIter it;
    gpointer ck, cv;
    g_hash_table_iter_init(&it, x->h);
    while (g_hash_table_iter_next(&it, &ck, &cv)) { sum[GPOINTER_TO_UINT(ck) - 1] += GPOINTER_TO_UINT(cv); }
  }
  for (guint i = 0; i < k->names->len; i++) {
    if (!sum[i]) { continue; }
    Ent e;
    e.s = g_ptr_array_index(k->names, i);
    e.m = cmask(e.s);
    e.len = (guint)strlen(e.s);
    e.n = sum[i];
    g_array_append_val(s->ent, e);
  }
  g_free(sum);
  return s;
}

/* Levenshtein (insert, delete, substitute), 3 = three or more */
static int lev3(const char *a, guint la, const char *b, guint lb) {
  if ((la > lb ? la - lb : lb - la) >= 3) { return 3; }
  int p[64], c[64];
  if (lb >= G_N_ELEMENTS(p)) { return 3; }
  for (guint j = 0; j <= lb; j++) { p[j] = (int)j; }
  for (guint i = 1; i <= la; i++) {
    c[0] = (int)i;
    for (guint j = 1; j <= lb; j++) {
      const int del = p[j] + 1, ins = c[j - 1] + 1, sub = p[j - 1] + (a[i - 1] != b[j - 1]);
      c[j] = MIN(MIN(del, ins), sub);
    }
    memcpy(p, c, (lb + 1) * sizeof(int));
  }
  return MIN(p[lb], 3);
}

/* the shorter one at the longer one's edges: s == l[a : len(l) - b], a + b = len(l) - len(s) */
static gboolean at_edges(const char *l, guint ll, const char *s, guint ls) {
  for (guint a = 0; a + ls <= ll; a++) {
    if (memcmp(l + a, s, ls) == 0) { return TRUE; }
  }
  return FALSE;
}

gboolean skim_known_feats(SkimKnown *k, const char *cand, double t, double min_days, double *out) {
  const gint day = skim_known_day(t);
  g_mutex_lock(&k->lock);
  if (!k->snap || k->snap->day != day) {
    snap_free(k->snap);
    k->snap = snap_build(k, day);
  }
  Snap *s = k->snap;
  if (s->hist < min_days) {
    g_mutex_unlock(&k->lock);
    return FALSE;
  }
  const float *m = g_hash_table_lookup(s->memo, cand);
  if (m) {
    for (int i = 0; i < SKIM_KNOWN_NF; i++) { out[i] = m[i]; }
    g_mutex_unlock(&k->lock);
    return TRUE;
  }
  const guint L = (guint)strlen(cand);
  const guint64 mc = cmask(cand);
  guint32 kn = 0, e1 = 0, e2 = 0, ed = 0;
  for (guint i = 0; i < s->ent->len; i++) {
    const Ent *e = &g_array_index(s->ent, Ent, i);
    const guint lc = e->len;
    if (lc > L + 2 || L > lc + 2) { continue; }
    /* an edit changes the set of characters by two at most, a trim too */
    if (__builtin_popcountll(e->m ^ mc) > 4) { continue; }
    if (lc == L && memcmp(e->s, cand, L) == 0) {
      kn = e->n;
      continue;
    }
    const int d = lev3(cand, L, e->s, lc);
    if (d == 1) { e1 = MAX(e1, e->n); }
    if (d == 2 && L >= 5 && lc >= 5) { e2 = MAX(e2, e->n); }
    if (L >= 3 && lc > L && at_edges(e->s, lc, cand, L)) { ed = MAX(ed, e->n); }
    if (lc >= 3 && L > lc && at_edges(cand, L, e->s, lc)) { ed = MAX(ed, e->n); }
  }
  float *r = g_new(float, SKIM_KNOWN_NF);
  r[0] = (float)log1p((double)kn);
  r[1] = (float)log1p((double)e1);
  r[2] = (float)log1p((double)e2);
  r[3] = (float)log1p((double)ed);
  if (g_hash_table_size(s->memo) >= MEMO_MAX) { g_hash_table_remove_all(s->memo); }
  g_hash_table_insert(s->memo, g_strdup(cand), r);
  for (int i = 0; i < SKIM_KNOWN_NF; i++) { out[i] = r[i]; }
  g_mutex_unlock(&k->lock);
  return TRUE;
}

void skim_known_set_global(SkimKnown *k) { global = k; }
SkimKnown *skim_known_global(void) { return global; }
