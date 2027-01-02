/* diskuse.c — how much disk IonoSpotter's own data takes (diskuse.h).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "diskuse.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define KEEP_ALL_S  (14 * 86400)       /* every sample for 14 days           */
#define KEEP_S      (730 * 86400)      /* then one an hour, 2 years          */

static const char *const CAT[SKIM_DISK_NCAT] = {
  "db", "analysis", "archive", "record", "datalog", "stats", "other", "ohf",
};

typedef struct {
  gint64  t;
  guint64 b[SKIM_DISK_NCAT];
  guint64 free, total;
} Sample;

/* the file systems of the newest sample (no paths: the LAN's viewers get
 * this too — WEB-SECURITY.md) */
typedef struct {
  dev_t   dev;
  guint   cats;                        /* bits of CAT                        */
  guint64 free, total;
} Fs;

struct _SkimHdDisk {
  char    *dir[SKIM_DISK_NCAT];        /* each category's root (NULL: none)  */
  char    *hist;
  guint    every_s, first_s;
  GMutex   lock;
  GCond    cond;
  gboolean stop;
  GThread *thread;
  GArray  *s;                          /* Sample, by t                       */
  Fs       fs[SKIM_DISK_NCAT];
  guint    nfs;
  gint64   thinned;                    /* when the file was last rewritten   */
};

/* ---- the walk ------------------------------------------------------------------ */

typedef struct {
  dev_t dev;
  ino_t ino;
  gboolean ok;
} Root;

static gboolean is_root(const Root *r, guint nr, const struct stat *st) {
  for (guint i = 0; i < nr; i++) {
    if (r[i].ok && r[i].dev == st->st_dev && r[i].ino == st->st_ino) { return TRUE; }
  }
  return FALSE;
}

/* every file under the directory fd (taken), not entering the skip roots */
static guint64 du_fd(int fd, const Root *skip, guint ns, int depth) {
  DIR *dp = fdopendir(fd);
  if (!dp) { close(fd); return 0; }
  guint64 n = 0;
  struct dirent *e;
  while ((e = readdir(dp))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) { continue; }
    struct stat st;
    if (fstatat(dirfd(dp), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) { continue; }
    if (S_ISDIR(st.st_mode)) {
      if (depth > 32 || is_root(skip, ns, &st)) { continue; }
      const int cfd = openat(dirfd(dp), e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (cfd >= 0) { n += du_fd(cfd, skip, ns, depth + 1); }
      n += (guint64)st.st_blocks * 512;
    } else {
      n += (guint64)st.st_blocks * 512;
    }
  }
  closedir(dp);
  return n;
}

static gboolean stats_name(const char *n) {
  return g_str_has_prefix(n, "stats.bin") || g_str_has_prefix(n, "disk-hist.tsv") ||
         g_str_has_prefix(n, "share-hist.bin") || g_str_has_prefix(n, "igate-hist.tsv") ||
         g_str_has_prefix(n, "igate-packets.tsv") || g_str_has_prefix(n, "ncdxf") ||
         ((g_str_has_prefix(n, "phase-") || g_str_has_prefix(n, "digi-")) && strstr(n, ".bin")) ||
         (g_str_has_prefix(n, "prop-") && strstr(n, ".tsv"));
}

/* a root's top level: each entry to the category its name says (db:
 * analysis* → ANALYSIS; state: the histories → STATS), the rest to def */
static void du_root(const char *path, guint def, const Root *skip, guint ns, guint64 *b) {
  const int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) { return; }
  DIR *dp = fdopendir(fd);
  if (!dp) { close(fd); return; }
  struct dirent *e;
  while ((e = readdir(dp))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) { continue; }
    struct stat st;
    if (fstatat(dirfd(dp), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) { continue; }
    guint c = def;
    if (def == SKIM_DISK_DB && g_str_has_prefix(e->d_name, "analysis")) { c = SKIM_DISK_ANALYSIS; }
    if (def == SKIM_DISK_OTHER && S_ISREG(st.st_mode) && stats_name(e->d_name)) { c = SKIM_DISK_STATS; }
    guint64 n = (guint64)st.st_blocks * 512;
    if (S_ISDIR(st.st_mode)) {
      if (is_root(skip, ns, &st)) { continue; }
      const int cfd = openat(dirfd(dp), e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (cfd >= 0) { n += du_fd(cfd, skip, ns, 1); }
    }
    b[c] += n;
  }
  closedir(dp);
}

/* the roots, each walked once: db (→ db, analysis), archive, record,
 * datalog, state (→ stats, other) */
static const guint ROOT_CAT[] = { SKIM_DISK_DB, SKIM_DISK_ARCHIVE, SKIM_DISK_RECORD, SKIM_DISK_DATALOG,
                                  SKIM_DISK_OHF, SKIM_DISK_OTHER };
#define NROOT G_N_ELEMENTS(ROOT_CAT)

static void measure(SkimHdDisk *d, Sample *out, Fs *fs, guint *nfs) {
  Root r[NROOT];
  memset(r, 0, sizeof r);
  for (guint i = 0; i < NROOT; i++) {
    struct stat st;
    const char *p = d->dir[ROOT_CAT[i]];
    if (p && stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
      r[i].dev = st.st_dev;
      r[i].ino = st.st_ino;
      r[i].ok = TRUE;
      for (guint j = 0; j < i; j++) {                /* the same directory: once */
        if (r[j].ok && r[j].dev == st.st_dev && r[j].ino == st.st_ino) { r[i].ok = FALSE; }
      }
    }
  }
  *nfs = 0;
  for (guint i = 0; i < NROOT; i++) {
    if (!r[i].ok) { continue; }
    Root skip[NROOT];
    guint ns = 0;
    for (guint j = 0; j < NROOT; j++) {
      if (j != i && r[j].ok) { skip[ns++] = r[j]; }
    }
    du_root(d->dir[ROOT_CAT[i]], ROOT_CAT[i], skip, ns, out->b);
    guint fi = 0;
    while (fi < *nfs && fs[fi].dev != r[i].dev) { fi++; }
    if (fi == *nfs) {
      struct statvfs v;
      memset(&fs[fi], 0, sizeof fs[fi]);
      fs[fi].dev = r[i].dev;
      if (statvfs(d->dir[ROOT_CAT[i]], &v) == 0) {
        fs[fi].free = (guint64)v.f_bavail * v.f_frsize;
        fs[fi].total = (guint64)v.f_blocks * v.f_frsize;
      }
      (*nfs)++;
    }
    fs[fi].cats |= 1u << ROOT_CAT[i];
    if (ROOT_CAT[i] == SKIM_DISK_DB) { fs[fi].cats |= 1u << SKIM_DISK_ANALYSIS; }
    if (ROOT_CAT[i] == SKIM_DISK_OTHER) {
      fs[fi].cats |= 1u << SKIM_DISK_STATS;
      out->free = fs[fi].free;
      out->total = fs[fi].total;
    }
  }
}

/* ---- the history file ------------------------------------------------------------ */

static void line_of(GString *o, const Sample *x) {
  g_string_append_printf(o, "%" G_GINT64_FORMAT, x->t);
  for (guint c = 0; c < SKIM_DISK_NCAT; c++) { g_string_append_printf(o, "\t%" G_GUINT64_FORMAT, x->b[c]); }
  g_string_append_printf(o, "\t%" G_GUINT64_FORMAT "\t%" G_GUINT64_FORMAT "\n", x->free, x->total);
}

static void header(GString *o) {
  g_string_append(o, "# ionospotter disk v1\tt");
  for (guint c = 0; c < SKIM_DISK_NCAT; c++) { g_string_append_printf(o, "\t%s", CAT[c]); }
  g_string_append(o, "\tfree\ttotal\n");
}

/* every sample for KEEP_ALL_S, then the first of each hour, none past
 * KEEP_S; TRUE = something went */
static gboolean thin(GArray *s, gint64 now) {
  const guint was = s->len;
  GArray *k = g_array_sized_new(FALSE, FALSE, sizeof(Sample), s->len);
  gint64 hour = -1;
  for (guint i = 0; i < s->len; i++) {
    const Sample *x = &g_array_index(s, Sample, i);
    if (now - x->t > KEEP_S) { continue; }
    if (now - x->t > KEEP_ALL_S) {
      if (x->t / 3600 == hour) { continue; }
      hour = x->t / 3600;
    }
    g_array_append_val(k, *x);
  }
  g_array_set_size(s, 0);
  g_array_append_vals(s, k->data, k->len);
  g_array_unref(k);
  return s->len != was;
}

static void rewrite(SkimHdDisk *d) {
  GString *o = g_string_new(NULL);
  header(o);
  for (guint i = 0; i < d->s->len; i++) { line_of(o, &g_array_index(d->s, Sample, i)); }
  GError *e = NULL;
  if (!g_file_set_contents(d->hist, o->str, (gssize)o->len, &e)) {
    g_warning("disk: %s: %s", d->hist, e->message);
    g_error_free(e);
  }
  g_string_free(o, TRUE);
}

static void load(SkimHdDisk *d) {
  char *txt = NULL;
  if (!g_file_get_contents(d->hist, &txt, NULL, NULL)) { return; }
  char **ln = g_strsplit(txt, "\n", -1);
  for (guint i = 0; ln[i]; i++) {
    if (!ln[i][0] || ln[i][0] == '#') { continue; }
    char **f = g_strsplit(ln[i], "\t", -1);
    const guint nf = g_strv_length(f);
    if (nf == SKIM_DISK_NCAT + 3 || nf == SKIM_DISK_NCAT + 2) {   /* + 2: before "ohf" (2026-12-11) */
      const guint nc = nf - 3;
      Sample x;
      memset(&x, 0, sizeof x);
      x.t = g_ascii_strtoll(f[0], NULL, 10);
      for (guint c = 0; c < nc; c++) { x.b[c] = g_ascii_strtoull(f[c + 1], NULL, 10); }
      x.free = g_ascii_strtoull(f[nc + 1], NULL, 10);
      x.total = g_ascii_strtoull(f[nc + 2], NULL, 10);
      if (x.t > 0 && (!d->s->len || x.t > g_array_index(d->s, Sample, d->s->len - 1).t)) {
        g_array_append_val(d->s, x);
      }
    }
    g_strfreev(f);
  }
  g_strfreev(ln);
  g_free(txt);
}

/* ---- sampling ---------------------------------------------------------------------- */

void skim_hd_disk_sample(SkimHdDisk *d, gint64 now_s) {
  Sample x;
  memset(&x, 0, sizeof x);
  Fs fs[SKIM_DISK_NCAT];
  guint nfs = 0;
  measure(d, &x, fs, &nfs);                    /* the walk: outside the lock */
  x.t = now_s;
  g_mutex_lock(&d->lock);
  if (d->s->len && g_array_index(d->s, Sample, d->s->len - 1).t >= x.t) {
    g_mutex_unlock(&d->lock);
    return;
  }
  g_array_append_val(d->s, x);
  memcpy(d->fs, fs, sizeof fs);
  d->nfs = nfs;
  if (now_s - d->thinned >= 86400) {           /* once a day, and at the first sample */
    d->thinned = now_s;
    thin(d->s, now_s);
    rewrite(d);
  } else {
    GString *o = g_string_new(NULL);
    line_of(o, &x);
    FILE *f = fopen(d->hist, "a");
    if (f) {
      fputs(o->str, f);
      fclose(f);
    }
    g_string_free(o, TRUE);
  }
  g_mutex_unlock(&d->lock);
}

static gpointer run(gpointer user) {
  SkimHdDisk *d = user;
  gint64 next = g_get_monotonic_time() + (gint64)d->first_s * G_USEC_PER_SEC;
  g_mutex_lock(&d->lock);
  while (!d->stop) {
    if (g_get_monotonic_time() < next) {
      g_cond_wait_until(&d->cond, &d->lock, next);
      continue;
    }
    g_mutex_unlock(&d->lock);
    skim_hd_disk_sample(d, g_get_real_time() / G_USEC_PER_SEC);
    next = g_get_monotonic_time() + (gint64)d->every_s * G_USEC_PER_SEC;
    g_mutex_lock(&d->lock);
  }
  g_mutex_unlock(&d->lock);
  return NULL;
}

static char *canon(const char *p) {
  if (!p || !p[0]) { return NULL; }
  char *r = realpath(p, NULL);                 /* a link to elsewhere: where it points */
  if (r) {
    char *g = g_strdup(r);
    free(r);
    return g;
  }
  return g_canonicalize_filename(p, NULL);
}

static SkimHdDisk *disk_new(const SkimHdDiskConfig *cfg) {
  SkimHdDisk *d = g_new0(SkimHdDisk, 1);
  d->dir[SKIM_DISK_DB] = canon(cfg->db_dir);
  d->dir[SKIM_DISK_ARCHIVE] = canon(cfg->archive_dir);
  d->dir[SKIM_DISK_RECORD] = canon(cfg->record_dir);
  d->dir[SKIM_DISK_DATALOG] = canon(cfg->datalog_dir);
  d->dir[SKIM_DISK_OHF] = canon(cfg->ohf_dir);
  d->dir[SKIM_DISK_OTHER] = canon(cfg->state_dir);
  d->hist = cfg->hist_path ? g_strdup(cfg->hist_path)
                           : g_build_filename(cfg->state_dir, "disk-hist.tsv", NULL);
  d->every_s = cfg->every_s && cfg->every_s != G_MAXUINT ? cfg->every_s : 600;
  d->first_s = cfg->first_s;
  g_mutex_init(&d->lock);
  g_cond_init(&d->cond);
  d->s = g_array_new(FALSE, FALSE, sizeof(Sample));
  load(d);
  return d;
}

SkimHdDisk *skim_hd_disk_new(const SkimHdDiskConfig *cfg) {
  SkimHdDisk *d = disk_new(cfg);
  if (cfg->every_s != G_MAXUINT) { d->thread = g_thread_new("skim-disk", run, d); }
  return d;
}

void skim_hd_disk_free(SkimHdDisk *d) {
  if (!d) { return; }
  if (d->thread) {
    g_mutex_lock(&d->lock);
    d->stop = TRUE;
    g_cond_signal(&d->cond);
    g_mutex_unlock(&d->lock);
    g_thread_join(d->thread);
  }
  for (guint c = 0; c < SKIM_DISK_NCAT; c++) { g_free(d->dir[c]); }
  g_free(d->hist);
  g_array_unref(d->s);
  g_mutex_clear(&d->lock);
  g_cond_clear(&d->cond);
  g_free(d);
}

/* ---- JSON ---------------------------------------------------------------------------- */

static void u64s(GString *o, const char *name, const gint *ix, const GArray *s, guint n, gsize off) {
  g_string_append_printf(o, ",\"%s\":[", name);
  for (guint i = 0; i < n; i++) {
    if (i) { g_string_append_c(o, ','); }
    if (ix[i] < 0) { g_string_append(o, "null"); continue; }
    const Sample *x = &g_array_index(s, Sample, ix[i]);
    g_string_append_printf(o, "%" G_GUINT64_FORMAT, *(const guint64 *)((const char *)x + off));
  }
  g_string_append_c(o, ']');
}

void skim_hd_disk_json(SkimHdDisk *d, GString *o, gint64 t0, guint step, guint n) {
  if (!d || !step || !n) { return; }
  g_mutex_lock(&d->lock);
  if (!d->s->len) {
    g_mutex_unlock(&d->lock);
    return;
  }
  /* each bucket's last sample; a bucket between two samples (finer than
   * every_s) holds the one before it — a level, not a count — but never
   * over a gap (the program off): 3 × every_s at most */
  gint *ix = g_new(gint, n);
  const gint64 hold = 3 * (gint64)d->every_s;
  guint j = 0;
  for (guint i = 0; i < n; i++) {
    const gint64 a = t0 + (gint64)i * step, b = a + step;
    ix[i] = -1;
    while (j < d->s->len && g_array_index(d->s, Sample, j).t < a) { j++; }
    guint k = j;
    while (k < d->s->len && g_array_index(d->s, Sample, k).t < b) { ix[i] = (gint)k++; }
    if (ix[i] < 0 && j > 0 && a - g_array_index(d->s, Sample, j - 1).t < hold) { ix[i] = (gint)j - 1; }
  }
  g_string_append_printf(o, ",\"disk\":{\"cats\":[");
  for (guint c = 0; c < SKIM_DISK_NCAT; c++) { g_string_append_printf(o, "%s\"%s\"", c ? "," : "", CAT[c]); }
  g_string_append_c(o, ']');
  for (guint c = 0; c < SKIM_DISK_NCAT; c++) { u64s(o, CAT[c], ix, d->s, n, G_STRUCT_OFFSET(Sample, b) + c * sizeof(guint64)); }
  u64s(o, "free", ix, d->s, n, G_STRUCT_OFFSET(Sample, free));
  u64s(o, "total", ix, d->s, n, G_STRUCT_OFFSET(Sample, total));
  const Sample *z = &g_array_index(d->s, Sample, d->s->len - 1);
  g_string_append_printf(o, ",\"now\":{\"t\":%" G_GINT64_FORMAT, z->t);
  for (guint c = 0; c < SKIM_DISK_NCAT; c++) { g_string_append_printf(o, ",\"%s\":%" G_GUINT64_FORMAT, CAT[c], z->b[c]); }
  g_string_append_printf(o, ",\"free\":%" G_GUINT64_FORMAT ",\"total\":%" G_GUINT64_FORMAT ",\"fs\":[", z->free, z->total);
  for (guint f = 0; f < d->nfs; f++) {
    g_string_append_printf(o, "%s{\"cats\":[", f ? "," : "");
    gboolean first = TRUE;
    for (guint c = 0; c < SKIM_DISK_NCAT; c++) {
      if (!(d->fs[f].cats & (1u << c))) { continue; }
      g_string_append_printf(o, "%s\"%s\"", first ? "" : ",", CAT[c]);
      first = FALSE;
    }
    g_string_append_printf(o, "],\"free\":%" G_GUINT64_FORMAT ",\"total\":%" G_GUINT64_FORMAT "}",
                           d->fs[f].free, d->fs[f].total);
  }
  g_string_append(o, "]}}");
  g_mutex_unlock(&d->lock);
  g_free(ix);
}
