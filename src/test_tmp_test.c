/* test-tmp gate: test_tmp.h removes a gate's temporary directory whole when
 * the gate ends — passed or failed — follows no symlink out of it, gets
 * through a directory left read-only, leaves it alone at a forked child's
 * exit, and keeps it under SKIM_TEST_KEEP=1.
 *
 *   ionospotter-test-tmp-test            the gate (runs itself as the child)
 *   ionospotter-test-tmp-test child CODE OUTSIDE
 */
#include "test_tmp.h"

#include <sys/wait.h>

static int fails;

static void check(const char *what, gboolean ok) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) { fails++; }
}

/* The child: a directory like a gate's, then exit with CODE. Prints the
 * directory's path, and "fork-ok" once a forked grandchild's exit() has left
 * it in place. */
static int child(int code, const char *outside) {
  char *dir = skim_test_tmpdir("test-tmp-XXXXXX", NULL);
  if (!dir) { return 3; }
  char *f = g_build_filename(dir, "a.txt", NULL);
  char *sub = g_build_filename(dir, "sub", "deeper", NULL);
  char *g = g_build_filename(sub, "b.txt", NULL);
  char *ro = g_build_filename(dir, "sub", NULL);
  char *ln = g_build_filename(dir, "out", NULL);
  g_file_set_contents(f, "a", -1, NULL);
  g_mkdir_with_parents(sub, 0755);
  g_file_set_contents(g, "b", -1, NULL);
  g_chmod(sub, 0555);
  g_chmod(ro, 0555); /* a gate that made it read-only and stopped before it put it back */
  if (symlink(outside, ln) != 0) { return 3; }
  printf("%s\n", dir);
  fflush(stdout);
  const pid_t kid = fork();
  if (kid == 0) { exit(0); } /* exit(), not _exit(): the handler runs in the grandchild too */
  int st = 0;
  waitpid(kid, &st, 0);
  if (g_file_test(f, G_FILE_TEST_EXISTS)) { printf("fork-ok\n"); }
  g_free(f); g_free(sub); g_free(g); g_free(ro); g_free(ln);
  g_free(dir);
  if (code) { exit(code); } /* a failed gate's way out */
  return 0;
}

/* Runs the child; its directory's path back in *dir, its stdout in *out. */
static int run_child(const char *self, int code, const char *outside, gboolean keep, char **dir, char **out) {
  char cs[8];
  g_snprintf(cs, sizeof cs, "%d", code);
  const char *argv[] = { self, "child", cs, outside, NULL };
  char **env = g_get_environ();
  env = keep ? g_environ_setenv(env, "SKIM_TEST_KEEP", "1", TRUE) : g_environ_unsetenv(env, "SKIM_TEST_KEEP");
  int status = -1;
  char *err = NULL;
  *out = NULL;
  g_spawn_sync(NULL, (char **)argv, env, G_SPAWN_DEFAULT, NULL, NULL, out, &err, &status, NULL);
  g_strfreev(env);
  if (err && *err) { fputs(err, stdout); }
  g_free(err);
  *dir = *out ? g_strndup(*out, strcspn(*out, "\n")) : g_strdup("");
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int main(int argc, char **argv) {
  if (argc == 4 && strcmp(argv[1], "child") == 0) { return child(atoi(argv[2]), argv[3]); }

  char *outside = skim_test_tmpdir("test-tmp-out-XXXXXX", NULL);
  char *keepme = g_build_filename(outside, "keep.txt", NULL);
  g_file_set_contents(keepme, "mine", -1, NULL);

  char *dir, *out;
  int rc = run_child(argv[0], 0, outside, FALSE, &dir, &out);
  check("a gate that passed: exit 0", rc == 0);
  check("… its directory was made", g_str_has_prefix(g_path_get_basename(dir), "test-tmp-"));
  check("… a forked child's exit() left it alone", out && strstr(out, "fork-ok"));
  check("… removed whole at its end (the read-only part too)", *dir && !g_file_test(dir, G_FILE_TEST_EXISTS));
  check("… the symlink's target untouched", g_file_test(keepme, G_FILE_TEST_EXISTS));
  g_free(dir); g_free(out);

  rc = run_child(argv[0], 1, outside, FALSE, &dir, &out);
  check("a gate that failed: exit 1", rc == 1);
  check("… its directory removed all the same", *dir && !g_file_test(dir, G_FILE_TEST_EXISTS));
  check("… the symlink's target untouched", g_file_test(keepme, G_FILE_TEST_EXISTS));
  g_free(dir); g_free(out);

  rc = run_child(argv[0], 1, outside, TRUE, &dir, &out);
  check("SKIM_TEST_KEEP=1: kept", rc == 1 && *dir && g_file_test(dir, G_FILE_TEST_IS_DIR));
  skim_test_rmtree(dir, 0);
  check("… and skim_test_rmtree removes it", !g_file_test(dir, G_FILE_TEST_EXISTS));
  check("… the symlink's target untouched", g_file_test(keepme, G_FILE_TEST_EXISTS));
  g_free(dir); g_free(out);

  g_free(keepme);
  g_free(outside); /* removed by test_tmp.h as this process ends */
  printf("%s\n", fails ? "test-tmp: FAILED" : "test-tmp: all passed");
  return fails ? 1 : 0;
}
