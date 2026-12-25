/* digi_hist.c — see digi_hist.h.
 *
 * File: a 64-byte header (SKDIGIH1, version, the two rings' lengths), then
 * the minute ring and the quarter-hour ring of Rows. A row's minute is
 * unix minutes (-1 = never written); a quarter-hour row carries its first
 * minute. A row is reset when a cycle of another minute (quarter) lands in
 * its slot — a ring.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "digi_hist.h"

#include "cachedrop.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <unistd.h>

#include <glib/gstdio.h>

#define MAGIC   "SKDIGIH1"
#define VERSION 1
#define N1      (7 * 24 * 60)            /* a minute a row, 7 days        */
#define N2      (90 * 24 * 4)            /* a quarter hour a row, 90 days */
#define HDR     64

typedef struct {
  gint64  minute;
  guint32 cyc[SKIM_DIGI_HIST_NMODE];
  guint32 n[SKIM_DIGI_HIST_NMODE][8];
  float   snr_sum[SKIM_DIGI_HIST_NMODE];   /* Σ (B − A) over the messages both decoded */
  guint32 snr_n[SKIM_DIGI_HIST_NMODE];
} Row;

struct _SkimDigiHist {
  GMutex  lock;
  char   *path;
  int     fd;
  guint8 *mem;
};

static gsize ring_off(guint tier, guint slot) {
  return HDR + (tier == 1 ? 0 : (gsize)N1 * sizeof(Row)) + (gsize)slot * sizeof(Row);
}

static Row *row_at(SkimDigiHist *h, guint tier, guint slot) {
  return (Row *)(h->mem + ring_off(tier, slot));
}

SkimDigiHist *skim_digi_hist_open(const char *dir, const char *band) {
  if (!dir || !band || !*band)
    return NULL;
  g_mkdir_with_parents(dir, 0700);
  SkimDigiHist *h = g_new0(SkimDigiHist, 1);
  g_mutex_init(&h->lock);
  h->path = g_strdup_printf("%s/digi-%s.bin", dir, band);
  const gsize size = ring_off(2, N2);
  h->mem = g_malloc(size);
  char *old = NULL;
  gsize len = 0;
  gboolean ok = FALSE;
  if (g_file_get_contents(h->path, &old, &len, NULL)) {
    guint32 v = 0, n1 = 0, n2 = 0;
    if (len >= HDR) {
      memcpy(&v, old + 8, 4);
      memcpy(&n1, old + 12, 4);
      memcpy(&n2, old + 16, 4);
    }
    ok = len == size && memcmp(old, MAGIC, 8) == 0 && v == VERSION && n1 == N1 && n2 == N2;
    if (ok) {
      memcpy(h->mem, old, size);
    } else {
      char *keep = g_strdup_printf("%s.old", h->path);
      g_rename(h->path, keep);
      g_message("digital history: %s was of another layout — kept as %s, a new one begins",
                h->path, keep);
      g_free(keep);
    }
  }
  g_free(old);
  if (!ok) {
    memset(h->mem, 0, size);
    memcpy(h->mem, MAGIC, 8);
    const guint32 v = VERSION, n1 = N1, n2 = N2;
    memcpy(h->mem + 8, &v, 4);
    memcpy(h->mem + 12, &n1, 4);
    memcpy(h->mem + 16, &n2, 4);
    for (guint i = 0; i < N1; i++) { row_at(h, 1, i)->minute = -1; }
    for (guint i = 0; i < N2; i++) { row_at(h, 2, i)->minute = -1; }
    GError *e = NULL;
    if (!g_file_set_contents(h->path, (const char *)h->mem, (gssize)size, &e)) {
      g_warning("digital history: %s: %s — not kept", h->path, e->message);
      g_clear_error(&e);
    }
  }
  skim_hd_cache_drop_file(h->path);             /* all of it is in mem */
  h->fd = open(h->path, O_WRONLY | O_CLOEXEC);
  return h;
}

void skim_digi_hist_free(SkimDigiHist *h) {
  if (!h)
    return;
  if (h->fd >= 0) { close(h->fd); }
  g_mutex_clear(&h->lock);
  g_free(h->mem);
  g_free(h->path);
  g_free(h);
}

static void row_add(SkimDigiHist *h, guint tier, gint64 minute, SkimDigiHistMode mode,
                    const guint n[8], double snr_ba_db, guint snr_n) {
  const gint64 key = tier == 1 ? minute : minute / 15 * 15;
  const guint slot = tier == 1 ? (guint)(minute % N1) : (guint)((minute / 15) % N2);
  Row *r = row_at(h, tier, slot);
  if (r->minute != key) {
    memset(r, 0, sizeof(*r));
    r->minute = key;
  }
  r->cyc[mode]++;
  for (guint k = 1; k < 8; k++) { r->n[mode][k] += n[k]; }
  if (snr_n && !isnan(snr_ba_db)) {
    r->snr_sum[mode] += (float)(snr_ba_db * snr_n);
    r->snr_n[mode] += snr_n;
  }
  if (h->fd >= 0 && pwrite(h->fd, r, sizeof(*r), (off_t)ring_off(tier, slot)) != (ssize_t)sizeof(*r)) {
    g_warning("digital history: %s: %s", h->path, g_strerror(errno));
  }
}

void skim_digi_hist_add(SkimDigiHist *h, SkimDigiHistMode mode, gint64 start_ms,
                        const guint n[8], double snr_ba_db, guint snr_n) {
  if (!h || mode >= SKIM_DIGI_HIST_NMODE || start_ms < 0 || !n)
    return;
  const gint64 minute = start_ms / 60000;
  g_mutex_lock(&h->lock);
  row_add(h, 1, minute, mode, n, snr_ba_db, snr_n);
  row_add(h, 2, minute, mode, n, snr_ba_db, snr_n);
  g_mutex_unlock(&h->lock);
}

void skim_digi_hist_window(SkimDigiHist *h, gint64 end_s, guint hours,
                           SkimDigiHistSum out[SKIM_DIGI_HIST_NMODE]) {
  double snr[SKIM_DIGI_HIST_NMODE] = { 0 };
  memset(out, 0, sizeof(SkimDigiHistSum) * SKIM_DIGI_HIST_NMODE);
  for (guint m = 0; m < SKIM_DIGI_HIST_NMODE; m++) { out[m].snr_ba_db = NAN; }
  if (!h)
    return;
  if (hours == 0) { hours = 24; }
  const guint tier = hours <= 168 ? 1 : 2, step = tier == 1 ? 1 : 15;
  const gint64 end_min = end_s / 60 / step * step;
  const guint nrows = MIN(hours * 60 / step, tier == 1 ? N1 : N2);
  g_mutex_lock(&h->lock);
  for (guint j = 0; j < nrows; j++) {          /* the newest first */
    const gint64 m = end_min - (gint64)j * step;
    if (m < 0)
      break;
    const guint slot = tier == 1 ? (guint)(m % N1) : (guint)((m / 15) % N2);
    const Row *r = row_at(h, tier, slot);
    if (r->minute != m)
      continue;
    for (guint k = 0; k < SKIM_DIGI_HIST_NMODE; k++) {
      if (!r->cyc[k])
        continue;
      out[k].cycles += r->cyc[k];
      for (guint x = 1; x < 8; x++) { out[k].n[x] += r->n[k][x]; }
      snr[k] += r->snr_sum[k];
      out[k].snr_n += r->snr_n[k];
      out[k].first_s = m * 60;                  /* … the oldest so far */
    }
  }
  g_mutex_unlock(&h->lock);
  for (guint k = 0; k < SKIM_DIGI_HIST_NMODE; k++) {
    if (out[k].snr_n) { out[k].snr_ba_db = snr[k] / (double)out[k].snr_n; }
  }
}
