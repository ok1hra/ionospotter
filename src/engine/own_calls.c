/* own_calls.c — see own_calls.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "own_calls.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <glib/gstdio.h>

#define MEMO_MAX 200000                /* candidates remembered for one day   */

/* own.py BANDS, in its order: a CW spot's band bit, kHz inclusive */
static const struct { double lo, hi; } OWN_BANDS[] = {
  { 1800, 2000 }, { 3500, 4000 }, { 5250, 5450 }, { 7000, 7300 }, { 10100, 10150 }, { 14000, 14350 },
  { 18068, 18168 }, { 21000, 21450 }, { 24890, 24990 }, { 28000, 29700 }, { 50000, 54000 },
};
static const char *const DIG[] = { "FT8", "FT4", "JS8", "WSPR", "JTTY", "OHF" };

typedef struct {
  gint        day;
  GHashTable *h;                       /* id + 1 → (cwmask << 1 | dig) + 1   */
} Day;

typedef struct {
  const char *s;
  guint64     m;                       /* the characters it has (one bit each) */
  guint       len;
  guint       ob, od, og;
} Ent;

typedef struct {
  gint        day;
  guint       hist;                    /* days with spots in the window      */
  GArray     *ent;                     /* Ent: the calls with spots in it    */
  GHashTable *memo;                    /* cand → float[SKIM_OWN_NF]          */
} Snap;

struct _SkimOwn {
  GMutex        lock;
  guint         days;
  GStringChunk *chunk;
  GHashTable   *ids;                   /* call → id + 1                      */
  GPtrArray    *names;                 /* id → call (in chunk)               */
  GHashTable   *dayt;                  /* day → Day*                         */
  Snap         *snap;                  /* the last day asked about           */
};

static SkimOwn *global;

gint skim_own_day(double t) { return (gint)floor(t / 86400.0); }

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

SkimOwn *skim_own_new(guint days) {
  SkimOwn *k = g_new0(SkimOwn, 1);
  g_mutex_init(&k->lock);
  k->days = days ? days : 30;
  k->chunk = g_string_chunk_new(1 << 16);
  k->ids = g_hash_table_new(g_str_hash, g_str_equal);
  k->names = g_ptr_array_new();
  k->dayt = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, day_free);
  return k;
}

void skim_own_free(SkimOwn *k) {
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

static guint intern(SkimOwn *k, const char *call) {
  gpointer v = g_hash_table_lookup(k->ids, call);
  if (v) { return GPOINTER_TO_UINT(v) - 1; }
  char *s = g_string_chunk_insert(k->chunk, call);
  const guint id = k->names->len;
  g_ptr_array_add(k->names, s);
  g_hash_table_insert(k->ids, s, GUINT_TO_POINTER(id + 1));
  return id;
}

static Day *day_get(SkimOwn *k, gint day) {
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
static void touched(SkimOwn *k, gint day) {
  if (k->snap && day < k->snap->day && day >= k->snap->day - (gint)k->days) {
    snap_free(k->snap);
    k->snap = NULL;
  }
}

static void put_locked(SkimOwn *k, gint day, const char *call, guint mask, gboolean dig) {
  Day *d = day_get(k, day);
  const guint id = intern(k, call);
  gpointer key = GUINT_TO_POINTER(id + 1);
  const guint have = GPOINTER_TO_UINT(g_hash_table_lookup(d->h, key));
  const guint v = have ? have - 1 : 0;
  const guint nv = v | (mask << 1) | (dig ? 1u : 0u);
  if (!have || nv != v) {
    g_hash_table_insert(d->h, key, GUINT_TO_POINTER(nv + 1));
    touched(k, day);
  }
}

void skim_own_put(SkimOwn *k, gint day, const char *call, guint cwmask, gboolean dig) {
  if (!call || !*call) { return; }
  g_mutex_lock(&k->lock);
  put_locked(k, day, call, cwmask, dig);
  g_mutex_unlock(&k->lock);
}

gboolean skim_own_spot(SkimOwn *k, double t, const char *call, double khz, const char *mode) {
  char c[16];
  const size_t n = call ? strlen(call) : 0;
  if (n < 3 || n > 15) { return FALSE; }
  gboolean digit = FALSE;
  for (size_t i = 0; i < n; i++) {
    const char x = g_ascii_toupper(call[i]);
    if (!(g_ascii_isupper(x) || g_ascii_isdigit(x) || x == '/')) { return FALSE; }
    digit |= g_ascii_isdigit(x);
    c[i] = x;
  }
  c[n] = '\0';
  if (!digit) { return FALSE; }
  guint mask = 0;
  gboolean dig = FALSE;
  if (mode && strcmp(mode, "CW") == 0) {
    for (guint i = 0; i < G_N_ELEMENTS(OWN_BANDS); i++) {
      if (OWN_BANDS[i].lo <= khz && khz <= OWN_BANDS[i].hi) { mask = 1u << i; break; }
    }
  } else if (mode) {
    for (guint i = 0; i < G_N_ELEMENTS(DIG); i++) {
      if (strcmp(mode, DIG[i]) == 0) { dig = TRUE; }
    }
  }
  g_mutex_lock(&k->lock);
  put_locked(k, skim_own_day(t), c, mask, dig);
  g_mutex_unlock(&k->lock);
  return TRUE;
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

gboolean skim_own_load_file(SkimOwn *k, const char *path) {
  char *name = g_path_get_basename(path);
  gint day;
  const gboolean named = day_of_name(name, &day);
  g_free(name);
  if (!named) { return FALSE; }
  FILE *f = fopen(path, "r");
  if (!f) { return FALSE; }
  char line[256];
  g_mutex_lock(&k->lock);
  while (fgets(line, sizeof line, f)) {
    if (line[0] == '#') { continue; }
    char call[64];
    unsigned mask, dig;
    if (sscanf(line, "%63[^\t]\t%u\t%u", call, &mask, &dig) == 3 && call[0]) {
      put_locked(k, day, call, mask, dig != 0);
    }
  }
  g_mutex_unlock(&k->lock);
  fclose(f);
  return TRUE;
}

gboolean skim_own_day_name_ok(const char *name) {
  gint day;
  return name && day_of_name(name, &day);
}

guint skim_own_load_dir(SkimOwn *k, const char *dir) {
  GDir *gd = g_dir_open(dir, 0, NULL);
  if (!gd) { return 0; }
  guint nd = 0;
  const char *name;
  while ((name = g_dir_read_name(gd))) {
    char *p = g_build_filename(dir, name, NULL);
    nd += skim_own_load_file(k, p);
    g_free(p);
  }
  g_dir_close(gd);
  return nd;
}

static gint name_cmp(gconstpointer a, gconstpointer b, gpointer names) {
  const char *x = g_ptr_array_index((GPtrArray *)names, GPOINTER_TO_UINT(*(gpointer const *)a) - 1);
  const char *y = g_ptr_array_index((GPtrArray *)names, GPOINTER_TO_UINT(*(gpointer const *)b) - 1);
  return strcmp(x, y);
}

gboolean skim_own_save_day(SkimOwn *k, const char *dir, gint day, GError **error) {
  if (g_mkdir_with_parents(dir, 0755) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s: %s", dir, g_strerror(errno));
    return FALSE;
  }
  GString *o = g_string_new(NULL);
  g_mutex_lock(&k->lock);
  Day *d = g_hash_table_lookup(k->dayt, GINT_TO_POINTER(day));
  if (d) {
    GPtrArray *keys = g_ptr_array_new();
    GHashTableIter it;
    gpointer hk;
    g_hash_table_iter_init(&it, d->h);
    while (g_hash_table_iter_next(&it, &hk, NULL)) { g_ptr_array_add(keys, hk); }
    g_ptr_array_sort_with_data(keys, name_cmp, k->names);
    for (guint i = 0; i < keys->len; i++) {
      gpointer key = keys->pdata[i];
      const guint v = GPOINTER_TO_UINT(g_hash_table_lookup(d->h, key)) - 1;
      g_string_append_printf(o, "%s\t%u\t%u\n", (const char *)g_ptr_array_index(k->names, GPOINTER_TO_UINT(key) - 1),
                             v >> 1, v & 1u);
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

void skim_own_prune(SkimOwn *k, gint day, guint keep) {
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

static guint hist_locked(SkimOwn *k, gint day) {
  guint n = 0;
  for (gint d = day - (gint)k->days; d < day; d++) {
    const Day *x = g_hash_table_lookup(k->dayt, GINT_TO_POINTER(d));
    if (x && g_hash_table_size(x->h)) { n++; }
  }
  return n;
}

guint skim_own_history(SkimOwn *k, gint day) {
  g_mutex_lock(&k->lock);
  const guint h = hist_locked(k, day);
  g_mutex_unlock(&k->lock);
  return h;
}

static Snap *snap_build(SkimOwn *k, gint day) {
  Snap *s = g_new0(Snap, 1);
  s->day = day;
  s->hist = hist_locked(k, day);
  s->ent = g_array_new(FALSE, FALSE, sizeof(Ent));
  s->memo = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  const guint nn = k->names->len ? k->names->len : 1;
  guint *mask = g_new0(guint, nn), *nd = g_new0(guint, nn), *ng = g_new0(guint, nn);
  for (gint d = day - (gint)k->days; d < day; d++) {
    const Day *x = g_hash_table_lookup(k->dayt, GINT_TO_POINTER(d));
    if (!x) { continue; }
    GHashTableIter it;
    gpointer ck, cv;
    g_hash_table_iter_init(&it, x->h);
    while (g_hash_table_iter_next(&it, &ck, &cv)) {
      const guint i = GPOINTER_TO_UINT(ck) - 1, v = GPOINTER_TO_UINT(cv) - 1;
      mask[i] |= v >> 1;
      nd[i]++;
      ng[i] += v & 1u;
    }
  }
  for (guint i = 0; i < k->names->len; i++) {
    if (!nd[i]) { continue; }
    Ent e;
    e.s = g_ptr_array_index(k->names, i);
    e.m = cmask(e.s);
    e.len = (guint)strlen(e.s);
    e.ob = (guint)__builtin_popcount(mask[i]);
    e.od = nd[i];
    e.og = ng[i];
    g_array_append_val(s->ent, e);
  }
  g_free(mask);
  g_free(nd);
  g_free(ng);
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

/* the shorter one inside the longer one, one or two characters trimmed at
 * its edges (own.py's edge sets) */
static gboolean at_edges(const char *l, guint ll, const char *s, guint ls) {
  for (guint a = 0; a + ls <= ll; a++) {
    if (memcmp(l + a, s, ls) == 0) { return TRUE; }
  }
  return FALSE;
}

gboolean skim_own_feats(SkimOwn *k, const char *cand, double t, guint min_days, double *out) {
  const gint day = skim_own_day(t);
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
    for (int i = 0; i < SKIM_OWN_NF; i++) { out[i] = m[i]; }
    g_mutex_unlock(&k->lock);
    return TRUE;
  }
  const guint L = (guint)strlen(cand);
  const guint64 mc = cmask(cand);
  guint f[SKIM_OWN_NF] = { 0 };
  for (guint i = 0; i < s->ent->len; i++) {
    const Ent *e = &g_array_index(s->ent, Ent, i);
    const guint lc = e->len;
    if (lc > L + 2 || L > lc + 2) { continue; }
    /* two edits change the set of characters by four at most, a trim by two */
    if (__builtin_popcountll(e->m ^ mc) > 4) { continue; }
    if (lc == L && memcmp(e->s, cand, L) == 0) {
      f[0] = e->ob;
      f[1] = e->od;
      f[2] = e->og;
      continue;
    }
    const int d = lev3(cand, L, e->s, lc);
    if (d == 1) { f[3] = MAX(f[3], e->ob); f[4] = MAX(f[4], e->og); }
    if (d == 2 && L >= 5 && lc >= 5) { f[5] = MAX(f[5], e->ob); f[6] = MAX(f[6], e->og); }
    if ((L >= 3 && lc > L && at_edges(e->s, lc, cand, L)) || (lc >= 3 && L > lc && at_edges(cand, L, e->s, lc))) {
      f[7] = MAX(f[7], e->ob);
      f[8] = MAX(f[8], e->og);
    }
  }
  float *r = g_new(float, SKIM_OWN_NF);
  for (int i = 0; i < SKIM_OWN_NF; i++) { r[i] = (float)f[i]; }
  if (g_hash_table_size(s->memo) >= MEMO_MAX) { g_hash_table_remove_all(s->memo); }
  g_hash_table_insert(s->memo, g_strdup(cand), r);
  for (int i = 0; i < SKIM_OWN_NF; i++) { out[i] = r[i]; }
  g_mutex_unlock(&k->lock);
  return TRUE;
}

void skim_own_set_global(SkimOwn *k) { global = k; }
SkimOwn *skim_own_global(void) { return global; }
