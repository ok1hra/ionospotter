/*
 * ionospotter-diskuse-test — how much disk IonoSpotter's data takes
 * (src/headless/diskuse.h).
 *
 * A state dir with the db dir inside it, a history file and other files; an
 * archive beside; [record] and [datalog] on ONE directory (counted once); a
 * symlink out (not followed). Each category's bytes; the history file
 * written, read back by a new instance and thinned (every sample for 14
 * days, then one an hour, none past 2 years); the buckets' last sample, null
 * where a bucket has none; no paths in the JSON.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "headless/diskuse.h"
#include "test_tmp.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

static void put(const char *dir, const char *name, gsize n) {
  char *p = g_build_filename(dir, name, NULL);
  char *b = g_malloc(n);
  memset(b, 'x', n);                   /* not sparse: st_blocks = its length */
  g_file_set_contents(p, b, (gssize)n, NULL);
  g_free(b);
  g_free(p);
}

/* "name":N in the "now" object */
static guint64 now_of(const char *js, const char *name) {
  const char *n = strstr(js, "\"now\":");
  if (!n) { return G_MAXUINT64; }
  char *k = g_strdup_printf("\"%s\":", name);
  const char *v = strstr(n, k);
  g_free(k);
  return v ? g_ascii_strtoull(strchr(v, ':') + 1, NULL, 10) : G_MAXUINT64;
}

/* about n: what the file system rounds a file to, and the directories' own
 * blocks beside */
static gboolean about(guint64 v, guint64 n) { return v >= n && v <= n + 64 * 1024; }

int main(void) {
  char *root = skim_test_tmpdir("diskuse-XXXXXX", NULL);
  char *state = g_build_filename(root, "state", NULL);
  char *db = g_build_filename(state, "db", NULL);
  char *arch = g_build_filename(root, "spots", NULL);
  char *iq = g_build_filename(root, "iq", NULL);
  char *out = g_build_filename(root, "elsewhere", NULL);
  g_mkdir_with_parents(db, 0700);
  g_mkdir_with_parents(arch, 0700);
  g_mkdir_with_parents(iq, 0700);
  g_mkdir_with_parents(out, 0700);
  put(db, "spots.db", 64 * 1024);
  put(db, "spots.db-wal", 16 * 1024);
  put(db, "analysis.db", 128 * 1024);
  put(state, "stats.bin", 256 * 1024);
  put(state, "phase-20m.bin", 32 * 1024);
  put(state, "spots.tsv", 8 * 1024);
  char *vo = g_build_filename(state, "voacap", NULL);
  g_mkdir_with_parents(vo, 0700);
  put(vo, "pred.bin", 40 * 1024);
  put(arch, "20261209-spots.gz", 24 * 1024);
  char *ohf = g_build_filename(state, "ohf", NULL);          /* inside the state dir, as headless_main sets it */
  char *ohff = g_build_filename(ohf, "files", "20261209", NULL);
  g_mkdir_with_parents(ohff, 0700);
  put(ohf, "20261209.tsv", 4 * 1024);
  put(ohff, "183114-OK1HRA_1-log.adi", 12 * 1024);
  put(iq, "20261209-20m-1800Z.cf32", 512 * 1024);
  put(out, "big", 1024 * 1024);
  char *ln = g_build_filename(state, "link", NULL);
  check("a symlink out made", symlink(out, ln) == 0);

  char *hist = g_build_filename(state, "disk-hist.tsv", NULL);
  SkimHdDiskConfig cfg = {
    .state_dir = state, .db_dir = db, .archive_dir = arch, .record_dir = iq, .datalog_dir = iq,
    .ohf_dir = ohf, .every_s = G_MAXUINT,             /* no thread: the gate samples itself */
  };
  SkimHdDisk *d = skim_hd_disk_new(&cfg);
  GString *o = g_string_new(NULL);
  skim_hd_disk_json(d, o, 0, 600, 1);
  check("no sample, no JSON", o->len == 0);

  const gint64 T = 1796860800;        /* 2026-12-09 00:00 UTC */
  skim_hd_disk_sample(d, T);
  g_string_truncate(o, 0);
  skim_hd_disk_json(d, o, T - 600, 600, 3);
  printf("%s\n", o->str);
  check("the spot database: spots.db + its WAL", about(now_of(o->str, "db"), 80 * 1024));
  check("analysis.db apart", about(now_of(o->str, "analysis"), 128 * 1024));
  check("the archive", about(now_of(o->str, "archive"), 24 * 1024));
  check("the IQ recordings", about(now_of(o->str, "record"), 512 * 1024));
  check("[datalog] on the record dir: counted once", now_of(o->str, "datalog") == 0);
  check("OHF's day logs and files, apart from the rest of the state dir", about(now_of(o->str, "ohf"), 16 * 1024));
  const guint64 st = now_of(o->str, "stats");
  check("the histories: stats.bin, phase-*.bin and the history file itself",
        st >= 288 * 1024 && st <= 288 * 1024 + 64 * 1024);
  const guint64 ot = now_of(o->str, "other");
  check("the rest of the state dir, the db dir and the link out not in it",
        ot >= 48 * 1024 && ot < 48 * 1024 + 64 * 1024);
  check("free and total", now_of(o->str, "total") > 0 && now_of(o->str, "free") <= now_of(o->str, "total"));
  check("a bucket before the first sample is null, one after it holds it",
        strstr(o->str, "\"db\":[null,") != NULL && strstr(o->str, "\"db\":[null,null") == NULL &&
        strstr(o->str, ",null]") == NULL);
  check("no paths in it", !strstr(o->str, root) && !strstr(o->str, "/"));
  check("the file systems by category", strstr(o->str, "\"fs\":[{\"cats\":[") != NULL);

  /* the history: written, read back, thinned */
  put(iq, "20261209-20m-1900Z.cf32", 512 * 1024);
  skim_hd_disk_sample(d, T + 600);
  skim_hd_disk_sample(d, T + 300);    /* older than the newest: dropped */
  skim_hd_disk_free(d);
  char *txt = NULL;
  g_file_get_contents(hist, &txt, NULL, NULL);
  check("the history file: a header and two lines",
        txt && g_str_has_prefix(txt, "# ionospotter disk v1") && g_strv_length(g_strsplit(txt, "\n", -1)) == 4);
  g_free(txt);

  /* old samples: 20 days back every 10 min for 2 days, 800 days back one */
  GString *h = g_string_new("# ionospotter disk v1\n");
  g_string_append_printf(h, "%" G_GINT64_FORMAT "\t1\t0\t0\t0\t0\t0\t0\t9\t10\n", T - 800 * 86400);
  for (gint64 t = T - 20 * 86400; t < T - 18 * 86400; t += 600) {
    g_string_append_printf(h, "%" G_GINT64_FORMAT "\t2\t0\t0\t0\t0\t0\t0\t9\t10\n", t);
  }
  for (gint64 t = T - 3600; t < T; t += 600) {
    g_string_append_printf(h, "%" G_GINT64_FORMAT "\t3\t0\t0\t0\t0\t0\t0\t9\t10\n", t);
  }
  g_file_set_contents(hist, h->str, (gssize)h->len, NULL);
  g_string_free(h, TRUE);
  d = skim_hd_disk_new(&cfg);
  skim_hd_disk_sample(d, T);          /* the first sample thins and rewrites */
  skim_hd_disk_free(d);
  g_file_get_contents(hist, &txt, NULL, NULL);
  char **lines = g_strsplit(txt, "\n", -1);
  guint old = 0, recent = 0, ancient = 0, n11 = 0, nl = 0;
  for (guint i = 0; lines[i]; i++) {
    if (!lines[i][0] || lines[i][0] == '#') { continue; }
    char **ff = g_strsplit(lines[i], "\t", -1);
    nl++;
    if (g_strv_length(ff) == SKIM_DISK_NCAT + 3) { n11++; }
    g_strfreev(ff);
    const gint64 t = g_ascii_strtoll(lines[i], NULL, 10);
    if (t < T - 700 * 86400) { ancient++; }
    else if (t < T - 14 * 86400) { old++; }
    else { recent++; }
  }
  g_strfreev(lines);
  g_free(txt);
  check("a history of before (7 categories, no ohf) read, rewritten with 8", nl && n11 == nl && SKIM_DISK_NCAT == 8);
  check("past 2 years: gone", ancient == 0);
  check("past 14 days: one an hour (48 of 288)", old == 48);
  check("the last 14 days: every sample (6 + the new one)", recent == 7);

  /* the buckets: the last sample in each */
  d = skim_hd_disk_new(&cfg);
  g_string_truncate(o, 0);
  skim_hd_disk_json(d, o, T - 3600, 1800, 3);
  printf("%s\n", o->str);
  check("each bucket's last sample: 3, 3, then the new one",
        strstr(o->str, "\"db\":[3,3,") != NULL);
  g_string_truncate(o, 0);
  skim_hd_disk_json(d, o, T - 19 * 86400, 600, 4);   /* hourly samples: held under 30 min, no more */
  printf("%s\n", o->str);
  check("a thinned stretch: a sample held 3 × 10 min, then null", strstr(o->str, "\"db\":[2,2,2,null]") != NULL);
  skim_hd_disk_free(d);

  g_string_free(o, TRUE);
  char *cmd = g_strdup_printf("rm -rf '%s'", root);
  if (system(cmd) != 0) { fprintf(stderr, "cleanup failed\n"); }
  g_free(cmd);
  printf("%d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
