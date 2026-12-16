/* test_tmp.h — a gate's temporary directory, removed whole when the gate
 * ends, passed or failed.
 *
 * skim_test_tmpdir() is g_dir_make_tmp() whose directory goes away with the
 * process: at exit() or a return from main, whatever the gate left inside it.
 * Gates that cleaned up by hand, file by file, forgot one now and then, and
 * a gate that failed or returned early kept all of it. On hra3 /tmp is a
 * 15-GB tmpfs, RAM: 2026-12-16 it held 126 MB of gate leftovers
 * (Dan: "oprav úklid dočasných adresářů v gatech").
 *
 *   SKIM_TEST_KEEP=1   keep them, and say where (to look at a failure)
 *
 * Only the process that made a directory removes it: a forked child's exit()
 * leaves its parent's alone. A symlink inside is removed, never followed (the
 * datalog gate points one outside its directory on purpose). A directory a
 * gate made read-only is made writable again first. abort() — a failed
 * g_assert, a crash — runs no exit handler: that much stays.
 *
 * Header-only: a gate includes it and calls skim_test_tmpdir() where it called
 * g_dir_make_tmp(). A shell gate does the same with `trap 'rm -rf "$T"' EXIT`,
 * a node one with process.on("exit", () => fs.rmSync(dir, {recursive: true,
 * force: true})) — never a finally around process.exit(), which skips it.
 */
#pragma once

#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static GPtrArray *skim_test_tmp_dirs;
static pid_t skim_test_tmp_pid;

static void skim_test_rmtree(const char *path, int depth) {
  GStatBuf st;
  if (g_lstat(path, &st) != 0) { return; }
  if (!S_ISDIR(st.st_mode)) {
    g_unlink(path);
    return;
  }
  if (depth > 64) { return; }
  if ((st.st_mode & S_IRWXU) != S_IRWXU) { g_chmod(path, 0700); }
  GDir *d = g_dir_open(path, 0, NULL);
  if (d) {
    const char *n;
    while ((n = g_dir_read_name(d))) {
      char *p = g_build_filename(path, n, NULL);
      skim_test_rmtree(p, depth + 1);
      g_free(p);
    }
    g_dir_close(d);
  }
  g_rmdir(path);
}

static void skim_test_tmp_atexit(void) {
  if (!skim_test_tmp_dirs || getpid() != skim_test_tmp_pid) { return; }
  const char *k = g_getenv("SKIM_TEST_KEEP");
  const gboolean keep = k && *k && strcmp(k, "0") != 0;
  for (guint i = 0; i < skim_test_tmp_dirs->len; i++) {
    const char *dir = g_ptr_array_index(skim_test_tmp_dirs, i);
    if (keep) {
      if (g_file_test(dir, G_FILE_TEST_IS_DIR)) { fprintf(stderr, "SKIM_TEST_KEEP: kept %s\n", dir); }
      continue;
    }
    skim_test_rmtree(dir, 0);
    if (g_file_test(dir, G_FILE_TEST_EXISTS)) { /* a child still writing as it died */
      g_usleep(200 * 1000);
      skim_test_rmtree(dir, 0);
    }
  }
}

static G_GNUC_UNUSED char *skim_test_tmpdir(const char *tmpl, GError **error) {
  char *dir = g_dir_make_tmp(tmpl, error);
  if (!dir) { return NULL; }
  if (!skim_test_tmp_dirs) {
    skim_test_tmp_dirs = g_ptr_array_new_with_free_func(g_free);
    skim_test_tmp_pid = getpid();
    atexit(skim_test_tmp_atexit);
  }
  g_ptr_array_add(skim_test_tmp_dirs, g_strdup(dir));
  return dir;
}
