/* share_hist.c — the shared IQ's history (share_hist.h).
 *
 * The rings are whist.c's (the workers' machines), one set of them: the
 * same tiers, the same slot of sums, the same buckets in stats.json.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "share_hist.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

#define NTIER   3
#define MAGIC   0x48534853u              /* "SHSH" */
#define VERSION 1

static const struct { guint res, len; } TIER[NTIER] = {
  { 1, 7 * 24 * 60 },                          /* 1 min × 7 days  (stats.h's rings) */
  { 15, 90 * 24 * 4 },                         /* 15 min × 90 days               */
  { 60, 2 * 365 * 24 },                        /* 1 h × 2 years                  */
};

typedef enum { AGG_MEAN, AGG_MAX } Agg;
const char *const SKIM_SHH_KEY[SKIM_SHH_N] = { "clients", "rx", "mbps", "zeros", "late", "cpu", "ddc" };
static const Agg AGG[SKIM_SHH_N] = { AGG_MAX, AGG_MAX, AGG_MEAN, AGG_MEAN, AGG_MAX, AGG_MEAN, AGG_MEAN };

typedef struct {
  gint64  start;                               /* unix minute, 0 = empty      */
  float   v[SKIM_SHH_N];                       /* MEAN: the sum; MAX: the value */
  guint16 n[SKIM_SHH_N];                       /* minutes in it                */
} Slot;

struct _SkimHdShareHist {
  char    *path;
  GMutex   lock;
  Slot    *ring[NTIER];
  gboolean dirty;
};

SkimHdShareHist *skim_hd_share_hist_new(const char *path) {
  SkimHdShareHist *h = g_new0(SkimHdShareHist, 1);
  h->path = g_strdup(path);
  g_mutex_init(&h->lock);
  for (guint t = 0; t < NTIER; t++) { h->ring[t] = g_new0(Slot, TIER[t].len); }
  char *data = NULL;
  gsize len = 0;
  if (g_file_get_contents(path, &data, &len, NULL)) {
    guint32 head[4];
    gsize want = sizeof head;
    for (guint t = 0; t < NTIER; t++) { want += sizeof(Slot) * TIER[t].len; }
    if (len == want) { memcpy(head, data, sizeof head); }
    if (len != want || head[0] != MAGIC || head[1] != VERSION || head[2] != SKIM_SHH_N ||
        head[3] != sizeof(Slot)) {
      g_message("share: its history %s is of another layout — started again", path);
    } else {
      const char *p = data + sizeof head;
      for (guint t = 0; t < NTIER; t++) {
        memcpy(h->ring[t], p, sizeof(Slot) * TIER[t].len);
        p += sizeof(Slot) * TIER[t].len;
      }
    }
    g_free(data);
  }
  return h;
}

void skim_hd_share_hist_put(SkimHdShareHist *h, gint64 minute, const float v[SKIM_SHH_N]) {
  if (!h || minute <= 0) { return; }
  g_mutex_lock(&h->lock);
  for (guint t = 0; t < NTIER; t++) {
    const gint64 start = minute - minute % TIER[t].res;
    Slot *s = &h->ring[t][(guint64)(start / TIER[t].res) % TIER[t].len];
    if (s->start != start) {
      memset(s, 0, sizeof *s);
      s->start = start;
    }
    for (guint j = 0; j < SKIM_SHH_N; j++) {
      if (!isfinite(v[j])) { continue; }
      if (AGG[j] == AGG_MEAN) {
        s->v[j] += v[j];
      } else {
        s->v[j] = s->n[j] ? MAX(s->v[j], v[j]) : v[j];
      }
      if (s->n[j] < G_MAXUINT16) { s->n[j]++; }
    }
  }
  h->dirty = TRUE;
  g_mutex_unlock(&h->lock);
}

gboolean skim_hd_share_hist_save(SkimHdShareHist *h, GError **error) {
  if (!h) { return TRUE; }
  gboolean ok = TRUE;
  g_mutex_lock(&h->lock);
  if (h->dirty) {
    char *dir = g_path_get_dirname(h->path);
    if (g_mkdir_with_parents(dir, 0755) != 0) {
      g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s: %s", dir, g_strerror(errno));
      ok = FALSE;
    } else {
      const guint32 head[4] = { MAGIC, VERSION, SKIM_SHH_N, sizeof(Slot) };
      GByteArray *b = g_byte_array_new();
      g_byte_array_append(b, (const guint8 *)head, sizeof head);
      for (guint t = 0; t < NTIER; t++) {
        g_byte_array_append(b, (const guint8 *)h->ring[t], sizeof(Slot) * TIER[t].len);
      }
      ok = g_file_set_contents(h->path, (const char *)b->data, (gssize)b->len, error);
      if (ok) { h->dirty = FALSE; }
      g_byte_array_unref(b);
    }
    g_free(dir);
  }
  g_mutex_unlock(&h->lock);
  return ok;
}

void skim_hd_share_hist_free(SkimHdShareHist *h) {
  if (!h) { return; }
  GError *e = NULL;
  if (!skim_hd_share_hist_save(h, &e)) {
    g_warning("share: its history: %s", e->message);
    g_error_free(e);
  }
  for (guint t = 0; t < NTIER; t++) { g_free(h->ring[t]); }
  g_mutex_clear(&h->lock);
  g_free(h->path);
  g_free(h);
}

typedef struct { double acc; guint n; } Bucket;

void skim_hd_share_hist_json(SkimHdShareHist *h, GString *o, gint64 t0, guint step_min, guint res_min, guint n) {
  if (!h || !step_min || !n) { return; }
  guint t = 0;
  while (t + 1 < NTIER && TIER[t].res < res_min) { t++; }
  const gint64 first = t0 / 60, end = first + (gint64)step_min * n;
  Bucket *bk = g_new0(Bucket, (gsize)n * SKIM_SHH_N);
  gboolean has = FALSE;
  g_mutex_lock(&h->lock);
  for (guint s = 0; s < TIER[t].len; s++) {
    const Slot *sl = &h->ring[t][s];
    if (!sl->start || sl->start < first || sl->start >= end) { continue; }
    const guint b = (guint)((sl->start - first) / step_min);
    for (guint j = 0; j < SKIM_SHH_N; j++) {
      if (!sl->n[j]) { continue; }
      Bucket *x = &bk[(gsize)b * SKIM_SHH_N + j];
      if (AGG[j] == AGG_MEAN) {
        x->acc += sl->v[j];
      } else {
        x->acc = x->n ? MAX(x->acc, sl->v[j]) : sl->v[j];
      }
      x->n += sl->n[j];
      has = TRUE;
    }
  }
  g_mutex_unlock(&h->lock);
  if (has) {
    g_string_append(o, ",\"share\":{");
    for (guint j = 0; j < SKIM_SHH_N; j++) {
      g_string_append_printf(o, "%s\"%s\":[", j ? "," : "", SKIM_SHH_KEY[j]);
      for (guint b = 0; b < n; b++) {
        const Bucket *x = &bk[(gsize)b * SKIM_SHH_N + j];
        if (b) { g_string_append_c(o, ','); }
        if (!x->n) {
          g_string_append(o, "null");
          continue;
        }
        char num[G_ASCII_DTOSTR_BUF_SIZE];
        g_ascii_formatd(num, sizeof num, "%.4g", AGG[j] == AGG_MEAN ? x->acc / x->n : x->acc);
        g_string_append(o, num);
      }
      g_string_append_c(o, ']');
    }
    g_string_append_c(o, '}');
  }
  g_free(bk);
}
