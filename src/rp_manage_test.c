/* rp_manage_test.c — the rp-manage gate: rp_manage.c against a fake board.
 *
 * A fake `ssh` (SKIM_RP_SSH) runs each command on this machine with every
 * board path under SKIM_RP_ROOT, checks the key or asks the askpass (this
 * very binary) for the password; shims for mount, ip, pidof, killall and
 * uname stand in for the board's. "Switching" to the agent starts the real
 * agent (ionospotter-rp-host --sim) on 127.0.0.4/.5, so `ctl status`, `sel` and
 * Protocol 1's busy byte are real.
 *
 *   ionospotter-rp-manage-test PATH/TO/ionospotter-rp-host
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <math.h>
#include <arpa/inet.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "headless/rp_log.h"
#include "headless/rp_manage.h"
#include "test_tmp.h"

static int failed;

static void check(const char *what, gboolean ok) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) { failed++; }
}

static char *T, *R;

static char *rpath(const char *rel) { return g_build_filename(R, rel, NULL); }

static void put(const char *rel, const char *text, int mode) {
  char *p = rpath(rel);
  char *d = g_path_get_dirname(p);
  g_mkdir_with_parents(d, 0755);
  g_file_set_contents(p, text, -1, NULL);
  if (mode) { g_chmod(p, mode); }
  g_free(d);
  g_free(p);
}

static char *get(const char *rel) {
  char *p = rpath(rel), *s = NULL;
  g_file_get_contents(p, &s, NULL, NULL);
  g_free(p);
  return s;
}

/* The board's EEPROM: the U-Boot environment at 0x1800, hw_rev in it (NULL: none). */
static void eeprom(const char *hw) {
  GString *ee = g_string_sized_new(8192);
  for (int i = 0; i < 6144; i++) { g_string_append_c(ee, '\xff'); }
  g_string_append(ee, "dummy=1");
  g_string_append_c(ee, '\0');
  if (hw) {
    g_string_append_printf(ee, "hw_rev=%s", hw);
    g_string_append_c(ee, '\0');
  }
  char *p = rpath("sys/bus/i2c/devices/0-0050/eeprom");
  char *d = g_path_get_dirname(p);
  g_mkdir_with_parents(d, 0755);
  g_file_set_contents(p, ee->str, (gssize)ee->len, NULL);
  g_free(d);
  g_free(p);
  g_string_free(ee, TRUE);
}

static gboolean exists(const char *rel) {
  char *p = rpath(rel);
  gboolean e = g_file_test(p, G_FILE_TEST_EXISTS);
  g_free(p);
  return e;
}

static void shim(const char *name, const char *body) {
  char *p = g_build_filename(T, "bin", name, NULL);
  char *s = g_strdup_printf("#!/bin/sh\nR=\"$SKIM_RP_ROOT\"\n%s", body);
  g_file_set_contents(p, s, -1, NULL);
  g_chmod(p, 0755);
  g_free(s);
  g_free(p);
}

static const char fake_ssh[] =
    "key= pwmode=0 host=\n"
    "while [ $# -gt 0 ]; do\n"
    "  case \"$1\" in\n"
    "    -o) [ \"$2\" = PubkeyAuthentication=no ] && pwmode=1; shift 2;;\n"
    "    -i) key=$2; shift 2;;\n"
    "    -l|-F) shift 2;;\n"
    "    -T) shift;;\n"
    "    --) shift; host=$1; shift; break;;\n"
    "    *) host=$1; shift; break;;\n"
    "  esac\n"
    "done\n"
    "echo \"$host $pwmode $*\" >> \"$R/ssh.log\"\n"
    "[ \"$host\" = \"$FAKE_HOST\" ] || { echo \"ssh: connect to host $host port 22: No route to host\" >&2; exit 255; }\n"
    "if [ -f \"$R/hostkey_changed\" ] && [ $pwmode = 0 ]; then\n"
    "  echo '@@@ WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED! @@@' >&2; echo 'Host key verification failed.' >&2; exit 255\n"
    "fi\n"
    "if [ $pwmode = 1 ]; then\n"
    "  rm -f \"$R/hostkey_changed\"\n"
    "  pw=$(\"$SSH_ASKPASS\" \"root@$host's password: \") || { echo 'Permission denied' >&2; exit 255; }\n"
    "  [ \"$pw\" = \"$FAKE_PW\" ] || { echo 'Permission denied, please try again.' >&2; exit 255; }\n"
    "else\n"
    "  body=$(cut -d' ' -f2 \"$key.pub\")\n"
    "  grep -qF \"$body\" \"$R/root/.ssh/authorized_keys\" 2>/dev/null || "
    "{ echo \"root@$host: Permission denied (publickey,password).\" >&2; exit 255; }\n"
    "fi\n"
    "if [ \"$*\" = 'sh -s' ]; then\n"
    "  script=$(cat)\n"
    "  case \"$script\" in\n"
    "    *setsid*start.sh*)\n"
    "      echo 'start.sh run' >> \"$R/ip.log\"\n"
    "      for f in agent stock; do [ -f \"$R/$f.pid\" ] && kill $(cat \"$R/$f.pid\") 2>/dev/null; rm -f \"$R/$f.pid\"; done\n"
    "      rm -f \"$R/stock\"\n"
    "      sleep 0.3\n"
    "      if grep -q ionospotter \"$R/media/mmcblk0p1/start.sh\"; then\n"
    "        sel=$(sed -n 's/^sel=//p' \"$R/media/mmcblk0p1/start.sh\")\n"
    "        sim=--sim\n"
    "        b=$(sed -n 's/^bit=//p' \"$R/media/mmcblk0p1/start.sh\" | head -n 1); b=${b##*/}\n"
    "        own=0; case \"$b\" in ionospotter_rp_*.bit) [ -f \"$R/media/mmcblk0p1/apps/ionospotter_rp/$b\" ] && own=1;; esac\n"
    "        case \"$b\" in *_fast.bit) ;; *) [ $own = 1 ] && sim=--sim-skrf;; esac\n"
    /* a 125-MHz board's own receiver: its app's start.sh starts its server */
    "        [ $own = 0 ] && grep -q '^  sh $apps_dir/' \"$R/media/mmcblk0p1/start.sh\" && touch \"$R/stock\"\n"
    "        [ -f \"$R/simboard\" ] && sim=\"$sim --sim-board $(cat \"$R/simboard\")\"\n"
    "        \"$R/media/mmcblk0p1/apps/ionospotter_rp/ionospotter-rp\" serve $sim --sel \"$sel\" "
    "--bind 127.0.0.4:$SKIM_RP_P1_PORT,127.0.0.5:$SKIM_RP_P1_PORT --ctl \"$R/run/ionospotter-rp.sock\" "
    "--orphan-s 2 </dev/null >\"$R/agent.log\" 2>&1 &\n"
    "        echo $! > \"$R/agent.pid\"\n"
    "      else\n"
    "        touch \"$R/stock\"\n"
    "      fi\n"
    "      exit 0;;\n"
    "  esac\n"
    "  printf '%s\\n' \"$script\" | sh\n"
    "  exit $?\n"
    "fi\n"
    "exec sh -c \"$*\"\n";

static gboolean job_ok;
static gboolean job_over;

static void on_done(SkimHdRp *rp, SkimHdRpJob job, gboolean ok, gpointer user) {
  (void)rp; (void)job; (void)user;
  job_ok = ok;
  job_over = TRUE;
}

static gboolean run_job(SkimHdRp *rp, SkimHdRpJob job, const SkimHdRpArgs *a) {
  job_over = FALSE;
  GError *e = NULL;
  if (!skim_hd_rp_start(rp, job, a, on_done, NULL, &e)) {
    printf("     start refused: %s\n", e->message);
    g_error_free(e);
    return FALSE;
  }
  const gint64 end = g_get_monotonic_time() + 40 * G_USEC_PER_SEC;
  while (!job_over && g_get_monotonic_time() < end) { g_main_context_iteration(NULL, FALSE); g_usleep(10000); }
  if (!job_over) { printf("     job did not end\n"); return FALSE; }
  if (!job_ok) {
    char *j = skim_hd_rp_json(rp);
    printf("     job failed: %s\n", j);
    g_free(j);
  }
  return job_ok;
}

static gboolean has(const char *hay, const char *needle) { return hay && strstr(hay, needle) != NULL; }

/* The generated start.sh's stop and mvl0 parts run in a sandbox: a stand-in
 * apps dir (Pavel Demin's stop.sh deletes mvl0) and an `ip` that logs; mvl0
 * there or not. Returns the ip log. */
static char *run_start_parts(const char *ss, gboolean mvl0_there) {
  char *d = g_build_filename(T, "shrun", NULL);
  char *script = g_strdup_printf(
      "d=%s; rm -rf $d; mkdir -p $d/apps/sdr_receiver_hpsdr_122_88 $d/apps/ionospotter_rp $d/bin\n"
      "printf '#! /bin/sh\\nkillall -q sdr-receiver-hpsdr\\nip link del mvl0\\n' > $d/apps/sdr_receiver_hpsdr_122_88/stop.sh\n"
      "printf '#! /bin/sh\\nexit 0\\n' > $d/apps/ionospotter_rp/stop.sh\n"
      "chmod 755 $d/apps/*/stop.sh\n"
      "printf '#!/bin/sh\\necho \"ip $*\" >> %s/ip.log\\n"
      "[ \"$1 $2\" = \"link show\" ] && { [ -f %s/mvl0 ] && exit 0 || exit 1; }\\nexit 0\\n' > $d/bin/ip\n"
      "printf '#!/bin/sh\\nexit 0\\n' > $d/bin/killall\n"
      "chmod 755 $d/bin/*\n"
      "%s"
      "cat > $d/start.sh\n"
      "sed -n '/^for s in \\$apps_dir/,/^wait$/p' $d/start.sh > $d/stop-part\n"
      "sed -n '/^if ! ip link show mvl0/,/^fi$/p' $d/start.sh > $d/mvl-part\n"
      "[ -s $d/stop-part ] && [ -s $d/mvl-part ] || { echo 'parts missing' >> $d/ip.log; exit 0; }\n"
      "PATH=$d/bin:$PATH apps_dir=$d/apps sh $d/stop-part\n"
      "PATH=$d/bin:$PATH apps_dir=$d/apps sh $d/mvl-part 2>/dev/null\n",
      d, d, d, mvl0_there ? "touch $d/mvl0\n" : "");
  char *argv[] = { "sh", "-c", script, NULL };
  GSubprocess *sp = g_subprocess_newv((const char *const *)argv, G_SUBPROCESS_FLAGS_STDIN_PIPE, NULL);
  if (sp) {
    g_subprocess_communicate_utf8(sp, ss, NULL, NULL, NULL, NULL);
    g_object_unref(sp);
  }
  char *lp = g_build_filename(d, "ip.log", NULL), *log = NULL;
  if (!g_file_get_contents(lp, &log, NULL, NULL)) { log = g_strdup(""); }
  g_free(lp);
  g_free(script);
  g_free(d);
  return log;
}

/* ---- the board's log here (rp_log.c) ---- */

static char *log_file(const char *dir, const char *name) {
  char *p = g_build_filename(dir, name, NULL), *s = NULL;
  g_file_get_contents(p, &s, NULL, NULL);
  g_free(p);
  return s ? s : g_strdup("");
}

static gboolean log_file_is_empty(const char *dir) {
  char *s = log_file(dir, "rp-log.txt");
  const gboolean e = !*s;
  g_free(s);
  return e;
}

/* The kept file once it has that text (the thread writes it), ≤ 3 s. */
static char *log_until(const char *dir, const char *text) {
  char *s = log_file(dir, "rp-log.txt");
  for (int i = 0; i < 150 && !strstr(s, text); i++) {
    g_usleep(20000);
    g_free(s);
    s = log_file(dir, "rp-log.txt");
  }
  return s;
}

static guint count(const char *hay, const char *needle) {
  guint n = 0;
  for (const char *p = hay; (p = strstr(p, needle)); p += strlen(needle)) { n++; }
  return n;
}

/* A datagram as the agent's: lines "seq ms src text", its uptime 100 s. */
static gboolean feed(SkimHdRpLog *l, const char *token, const char *run, guint oldest, const char *lines) {
  char *d = g_strdup_printf("SKRL1 %s %s 100000 %u\n%s", token, run, oldest, lines);
  const gboolean ok = skim_hd_rp_log_take(l, d, strlen(d));
  g_free(d);
  return ok;
}

static void log_checks(void) {
  char *dir = g_build_filename(T, "log", NULL);
  g_mkdir_with_parents(dir, 0755);
  SkimHdRpLog *l = skim_hd_rp_log_new(dir);
  char *ask = skim_hd_rp_log_ask(l, "127.0.0.4");
  char ip[16] = "", token[33] = "", run[9] = "";
  unsigned port = 0;
  unsigned long long upto = 9;
  check("log: what the agent is told — this PC's address, a port, a token, nothing here yet",
        ask && sscanf(ask, "log %15s %u %32s %8s %llu", ip, &port, token, run, &upto) == 5 &&
            strcmp(ip, "127.0.0.1") == 0 && port > 0 && strlen(token) == 32 && strcmp(run, "00000000") == 0 && upto == 0);
  char *again = skim_hd_rp_log_ask(l, "127.0.0.4");
  check("… asked again: the same socket and token", g_strcmp0(ask, again) == 0);
  g_free(again);
  g_free(ask);
  check("… no way to a name: not asked", skim_hd_rp_log_ask(l, "board.example") == NULL);

  check("another's token: dropped", !feed(l, "00000000000000000000000000000000", "0000abcd", 1, "1 5 a forged\n") &&
        !feed(l, "", "0000abcd", 1, "1 5 a forged\n"));
  check("ours: taken", feed(l, token, "0000abcd", 1, "1 90000 a one\n2 90500 k3 two \x1b[31m; %s\n"));
  feed(l, token, "0000abcd", 1, "5 99000 a five\n");           /* 3 and 4 lost on the way */
  ask = skim_hd_rp_log_ask(l, "127.0.0.4");
  check("a datagram lost: the next one is kept, asked again from the last whole one",
        has(ask, " 0000abcd 2"));
  g_free(ask);
  feed(l, token, "0000abcd", 1, "3 98000 a three\n4 98500 k6 four\n5 99000 a five\n");
  char *f = log_file(dir, "rp-log.txt");
  check("… what was sent again is written once", count(f, " five\n") == 1 && count(f, " three\n") == 1 && count(f, "\n") == 5);
  check("… the line: the run, its number, who, the text without control bytes",
        has(f, "Z 0000abcd 1 agent one\n") && has(f, "Z 0000abcd 2 kernel.3 two  [31m; %s\n") && has(f, "Z 0000abcd 4 kernel.6 four\n"));
  {
    /* line 1 is 10 s older than the datagram: its time says so */
    char *first = g_strndup(f, 24);
    GDateTime *t = g_date_time_new_from_iso8601(first, NULL);
    const double age = t ? g_get_real_time() / 1e6 - (double)g_date_time_to_unix(t) : 0;
    check("… the time it was written on the board, by its uptime", age > 9 && age < 15);
    if (t) { g_date_time_unref(t); }
    g_free(first);
  }
  g_free(f);
  feed(l, token, "0000abcd", 20, "20 99500 a twenty\n");       /* 6…19 no longer kept there */
  ask = skim_hd_rp_log_ask(l, "127.0.0.4");
  check("lines gone at the board are not waited for", has(ask, " 0000abcd 20"));
  g_free(ask);
  skim_hd_rp_log_free(l);

  l = skim_hd_rp_log_new(dir);
  ask = skim_hd_rp_log_ask(l, "127.0.0.4");
  check("after a restart here: from the file's last line, with a new token", has(ask, " 0000abcd 20") && !has(ask, token));
  sscanf(ask, "log %*s %*u %32s", token);
  g_free(ask);
  feed(l, token, "0000beef", 1, "1 5 a one\n");
  ask = skim_hd_rp_log_ask(l, "127.0.0.4");
  check("the agent started again: its lines from 1", has(ask, " 0000beef 1"));
  g_free(ask);
  GString *big = g_string_new(NULL);
  char *x = g_strnfill(200, 'x');
  for (guint i = 2; i < 6000; i++) {
    g_string_printf(big, "%u 5 k6 %s\n", i, x);
    feed(l, token, "0000beef", 1, big->str);
  }
  g_string_free(big, TRUE);
  g_free(x);
  f = log_file(dir, "rp-log.txt");
  char *f1 = log_file(dir, "rp-log.1.txt");
  check("the file: 1 MB at most, the one before it kept, no more",
        strlen(f) && strlen(f) <= SKIM_HD_RP_LOG_MAX && strlen(f1) && strlen(f1) <= SKIM_HD_RP_LOG_MAX && has(f, " 5999 kernel.6 "));
  g_free(f);
  g_free(f1);
  skim_hd_rp_log_free(l);
  g_free(dir);
}

/* A raw Protocol 1 start from a socket of ours: the IP is then busy. */
static int busy_stream(const char *ip, guint16 port) {
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
  inet_pton(AF_INET, ip, &a.sin_addr);
  unsigned char start[64] = { 0xef, 0xfe, 0x04, 0x01 };
  sendto(s, start, sizeof(start), 0, (struct sockaddr *)&a, sizeof(a));
  return s;
}

int main(int argc, char **argv) {
  skim_hd_rp_askpass_main(argc, argv);
  if (argc != 2) {
    fprintf(stderr, "usage: %s PATH/TO/ionospotter-rp-host\n", argv[0]);
    return 2;
  }
  char *agent = g_canonicalize_filename(argv[1], NULL);
  T = skim_test_tmpdir("rp-manage-XXXXXX", NULL);
  R = g_build_filename(T, "root", NULL);
  char *state = g_build_filename(T, "state", NULL);
  char *runtime = g_build_filename(T, "run", NULL);
  g_mkdir_with_parents(runtime, 0700);
  char *bin = g_build_filename(T, "bin", NULL);
  g_mkdir_with_parents(bin, 0755);
  const guint16 port = (guint16)(21000 + getpid() % 20000);
  char portstr[8];
  g_snprintf(portstr, sizeof(portstr), "%u", port);

  /* the board: Pavel's card, the EEPROM, Alpine */
  static const char pavel_start[] =
      "#! /bin/sh\n\napps_dir=/media/mmcblk0p1/apps\n\nsource $apps_dir/stop.sh\n"
      "ip link add mvl0 link eth0 address 00:26:32:f0:FF:08 type macvlan mode passthru\n"
      "$apps_dir/sdr_receiver_hpsdr_122_88/sdr-receiver-hpsdr eth0 1 1 1 1 1 1 1 1 &\n";
  put("media/mmcblk0p1/start.sh", pavel_start, 0755);
  put("media/mmcblk0p1/apps/sdr_receiver_hpsdr_122_88/sdr_receiver_hpsdr_122_88.bit", "bit", 0);
  put("media/mmcblk0p1/apps/stop.sh", "#! /bin/sh\n", 0755);
  put("etc/alpine-release", "3.12.0\n", 0);
  put("dev/xdevcfg", "", 0);
  put("run/.keep", "", 0);
  put("tmp/.keep", "", 0);
  put("root/.keep", "", 0);
  put("etc/ssh/ssh_host_ed25519_key", "HOSTKEY-PRIVATE\n", 0600);
  put("etc/ssh/ssh_host_ed25519_key.pub", "ssh-ed25519 HOSTKEY board\n", 0);
  put("stock", "", 0);
  eeprom("STEM_122-16SDR_v1.1");
  shim("ssh-fake", fake_ssh);
  shim("mount", "echo \"mount $*\" >> \"$R/mount.log\"\n");
  shim("uname", "echo armv7l\n");
  shim("devmem", "[ \"$1\" = 0xF8000530 ] && [ -f \"$R/idcode\" ] && exec cat \"$R/idcode\"\nexit 1\n");
  shim("pidof", "[ \"$1\" = sdr-receiver-hpsdr ] && [ -f \"$R/stock\" ] && exit 0\n"
                "[ \"$1\" = ionospotter-rp ] && [ -f \"$R/agent.pid\" ] && exit 0\nexit 1\n");
  shim("killall", "[ \"$1\" = ionospotter-rp ] && [ -f \"$R/agent.pid\" ] && kill $(cat \"$R/agent.pid\") && rm -f \"$R/agent.pid\"\nexit 0\n");
  shim("ip", "[ \"$1\" = link ] && echo \"ip $*\" >> \"$R/ip.log\"\n"
             "case \"$5\" in eth0) echo '2: eth0    inet 127.0.0.4/8 scope host eth0';; "
             "mvl0) echo '4: mvl0    inet 127.0.0.5/8 scope host mvl0';; esac\n");

  char *ssh = g_build_filename(bin, "ssh-fake", NULL);
  char *path = g_strdup_printf("%s:%s", bin, g_getenv("PATH"));
  g_setenv("PATH", path, TRUE);
  g_setenv("SKIM_RP_SSH", ssh, TRUE);
  g_setenv("SKIM_RP_ROOT", R, TRUE);
  g_setenv("SKIM_RP_P1_PORT", portstr, TRUE);
  g_setenv("XDG_RUNTIME_DIR", runtime, TRUE);
  g_setenv("FAKE_HOST", "127.0.0.4", TRUE);
  /* the skimmer's bitstream to install: a stand-in file */
  char *bitf = g_build_filename(R, "..", "ionospotter_rp_122_88.bit", NULL);
  g_file_set_contents(bitf, "a bitstream stand-in\n", -1, NULL);
  g_setenv("SKIM_RP_BIT", bitf, TRUE);
  g_free(bitf);
  bitf = g_build_filename(R, "..", "ionospotter_rp_122_88_fast.bit", NULL);   /* … its fast variant */
  g_file_set_contents(bitf, "a fast bitstream stand-in\n", -1, NULL);
  g_setenv("SKIM_RP_BIT_FAST", bitf, TRUE);
  g_free(bitf);
  g_setenv("FAKE_PW", "s3cret pass", TRUE);
  g_unsetenv("SSH_AUTH_SOCK");

  SkimHdRp *rp = skim_hd_rp_new(state, agent, NULL);
  char *j = skim_hd_rp_json(rp);
  check("fresh: ssh found, agent file, no key, no host",
        has(j, "\"ssh\":true") && has(j, "\"agent_file\":true") && has(j, "\"key\":false") &&
            has(j, "\"host\":null"));
  g_free(j);

  GError *e = NULL;
  check("a job without a board address is refused",
        !skim_hd_rp_start(rp, SKIM_HD_RP_PROBE, NULL, NULL, NULL, &e));
  g_clear_error(&e);
  SkimHdRpArgs bad = { .host = "-oProxyCommand=x" };
  check("a host that would be an ssh option is refused",
        !skim_hd_rp_start(rp, SKIM_HD_RP_CONNECT, &bad, NULL, NULL, &e));
  g_clear_error(&e);

  SkimHdRpArgs a = { .host = "127.0.0.4" };
  check("connect without the key on the board and no password fails", !run_job(rp, SKIM_HD_RP_CONNECT, &a));
  j = skim_hd_rp_json(rp);
  check("… asks for the password, the key was made", has(j, "\"need_password\":true") && has(j, "\"key\":true"));
  g_free(j);
  char *kp = g_build_filename(state, "rp", "id_ed25519", NULL);
  struct stat st;
  check("the private key is 0600 in a 0700 dir",
        g_stat(kp, &st) == 0 && (st.st_mode & 0777) == 0600);
  char *kdir = g_path_get_dirname(kp);
  check("… the dir 0700", g_stat(kdir, &st) == 0 && (st.st_mode & 0777) == 0700);

  a.password = "wrong";
  check("a wrong password fails", !run_job(rp, SKIM_HD_RP_CONNECT, &a));
  j = skim_hd_rp_json(rp);
  check("… says the board refused it", has(j, "refused the password"));
  g_free(j);
  check("… and put no key on the board", !exists("root/.ssh/authorized_keys"));

  a.password = "s3cret pass";
  check("the right password connects", run_job(rp, SKIM_HD_RP_CONNECT, &a));
  char *ak = get("root/.ssh/authorized_keys");
  char *pubp = g_strconcat(kp, ".pub", NULL), *pub = NULL;
  g_file_get_contents(pubp, &pub, NULL, NULL);
  check("the skimmer's key is on the board", pub && ak && has(ak, g_strstrip(pub)));
  j = skim_hd_rp_json(rp);
  check("probe: the board, Pavel's image, stock servers, both IPs",
        has(j, "\"connected\":true") && has(j, "\"hw\":\"STEM_122-16SDR_v1.1\"") &&
            has(j, "\"arch\":\"armv7l\"") && has(j, "\"pavel\":true") && has(j, "\"stock\":true") &&
            has(j, "\"installed\":false") && has(j, "\"eth0\":\"127.0.0.4\"") &&
            has(j, "\"mvl0\":\"127.0.0.5\""));
  g_free(j);

  a.password = NULL;
  check("the next connect needs no password", run_job(rp, SKIM_HD_RP_CONNECT, &a));
  put("hostkey_changed", "", 0);                 /* the board rebooted: a new host key */
  check("a changed host key: the key alone is not enough", !run_job(rp, SKIM_HD_RP_CONNECT, &a));
  j = skim_hd_rp_json(rp);
  check("… asks for the password, and says why", has(j, "\"host_key_changed\":true") &&
        has(j, "\"need_password\":true") && has(j, "another SSH host key"));
  g_free(j);
  a.password = "s3cret pass";
  check("… the password trusts the new one", run_job(rp, SKIM_HD_RP_CONNECT, &a));
  j = skim_hd_rp_json(rp);
  check("… and the flags clear", has(j, "\"host_key_changed\":false") && has(j, "\"connected\":true"));
  g_free(j);
  a.password = NULL;
  char *log = get("ssh.log");
  check("the password never reached ssh's command line", log && !has(log, "s3cret"));
  g_free(log);
  {
    gchar *argvg[] = { "grep", "-rl", "s3cret", state, runtime, NULL };
    gint code = 0;
    g_spawn_sync(NULL, argvg, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL,
                 NULL, NULL, &code, NULL);
    check("… nor any file of the skimmer's", WIFEXITED(code) && WEXITSTATUS(code) == 1);
  }

  /* askpass: only a password prompt, and only with the socket */
  {
    char *self = g_file_read_link("/proc/self/exe", NULL);
    gchar *av[] = { self, "Are you sure you want to continue connecting (yes/no)?", NULL };
    gchar *envp[] = { "SKIM_ASKPASS_SOCK=/nonexistent", NULL };
    gchar *out = NULL;
    gint code = 0;
    g_spawn_sync(NULL, av, envp, 0, NULL, NULL, &out, NULL, &code, NULL);
    check("askpass answers no yes/no question", WIFEXITED(code) && WEXITSTATUS(code) == 1 && out && !*out);
    g_free(out);
    g_free(self);
  }

  /* another client streams from mvl0 (a stand-in stock server) */
  char *standin = g_strdup_printf("127.0.0.5:%u", port);
  gchar *sv[] = { agent, "serve", "--sim", "--bind", standin, "--ctl", NULL, NULL };
  char *sock2 = g_build_filename(T, "standin.sock", NULL);
  sv[6] = sock2;
  GPid spid = 0;
  g_spawn_async(NULL, sv, NULL, G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
                &spid, NULL);
  char *pidtxt = g_strdup_printf("%d\n", (int)spid);
  put("stock.pid", pidtxt, 0);
  g_free(pidtxt);
  g_usleep(300 * 1000);
  int client = busy_stream("127.0.0.5", port);
  g_usleep(300 * 1000);

  SkimHdRpArgs in = { .sel_a = 0x00, .sel_b = 0x02, .sel_given = TRUE };
  check("install refused while another client streams", !run_job(rp, SKIM_HD_RP_INSTALL, &in));
  j = skim_hd_rp_json(rp);
  check("… names its IP, and nothing was written",
        has(j, "127.0.0.5") && has(j, "another client") && !exists("media/mmcblk0p1/start.sh.pavel"));
  check("… the IP reads busy", has(j, "{\"host\":\"127.0.0.5\",\"state\":\"busy\""));
  g_free(j);

  const char *ours[] = { "127.0.0.5", NULL };
  in.ours = ours;
  check("… but not when that stream is this skimmer's own", run_job(rp, SKIM_HD_RP_INSTALL, &in));
  close(client);
  in.ours = NULL;
  {
    int status = 0;
    check("the stand-in stock server was stopped by the switch", waitpid(spid, &status, 0) == spid);
  }
  char *ss = get("media/mmcblk0p1/start.sh"), *bak = get("media/mmcblk0p1/start.sh.pavel");
  check("start.sh is the skimmer's, with the inputs",
        has(ss, "ionospotter") && has(ss, "sel=0x00,0x02") && has(ss, "ionospotter-rp serve --bind $bind $fpga --sel $sel $wd") && has(ss, "bind=eth0,mvl0") &&
            has(ss, "ip link add mvl0") && has(ss, "$apps_dir/ionospotter_rp/stop.sh"));
  check("Pavel's start.sh kept as start.sh.pavel", bak && strcmp(bak, pavel_start) == 0);
  check("start.sh no longer sources the card's apps/stop.sh", ss && !has(ss, "source $apps_dir/stop.sh"));
  {
    /* deleting mvl0 oopsed the board's kernel on a reinstall (2026-12-14):
     * the stop scripts run without their `ip link del mvl0`, mvl0 made once */
    char *il = run_start_parts(ss, TRUE);
    check("a reinstall: the apps' stop.sh run, mvl0 never deleted, the existing one kept",
          has(il, "ip link show mvl0") && !has(il, "link del") && !has(il, "link add") && !has(il, "parts missing"));
    g_free(il);
    il = run_start_parts(ss, FALSE);
    check("at boot: mvl0 made", has(il, "ip link add mvl0 link eth0") && !has(il, "link del"));
    g_free(il);
  }
  g_free(ss);
  char *ak2 = get("media/mmcblk0p1/apps/ionospotter_rp/authorized_keys");
  check("the key kept on the card", ak2 && pub && has(ak2, pub));
  g_free(ak2);
  check("the board's host keys kept on the card, and start.sh puts them back",
        exists("media/mmcblk0p1/apps/ionospotter_rp/hostkeys/ssh_host_ed25519_key") &&
            exists("media/mmcblk0p1/apps/ionospotter_rp/hostkeys/ssh_host_ed25519_key.pub"));
  ss = get("media/mmcblk0p1/start.sh");
  check("… start.sh restores them and restarts sshd only when they differ",
        has(ss, "cmp -s $apps_dir/ionospotter_rp/hostkeys/ssh_host_ed25519_key") && has(ss, "/etc/init.d/sshd restart"));
  g_free(ss);
  check("the agent and its stop.sh on the card",
        exists("media/mmcblk0p1/apps/ionospotter_rp/ionospotter-rp") && exists("media/mmcblk0p1/apps/ionospotter_rp/stop.sh"));
  check("the upload left nothing in /tmp", !exists("tmp/ionospotter-rp.new"));
  log = get("mount.log");
  check("the card remounted rw, then ro", has(log, "remount,rw") && has(log, "remount,ro"));
  g_free(log);
  check("managed", skim_hd_rp_managed(rp));
  j = skim_hd_rp_json(rp);
  check("both IPs answer as the agent, idle",
        has(j, "{\"host\":\"127.0.0.4\",\"state\":\"idle\",\"agent\":true}") &&
            has(j, "{\"host\":\"127.0.0.5\",\"state\":\"idle\",\"agent\":true}") &&
            has(j, "\"agent\":\"ionospotter-rp 0.13\"") && has(j, "\"stock\":false"));
  g_free(j);

  check("status read", run_job(rp, SKIM_HD_RP_STATUS, NULL));
  j = skim_hd_rp_json(rp);
  check("… the agent's JSON, inst B on IN2 for RX2",
        has(j, "\"status\":{\"agent\":\"0.13\"") && has(j, "\"status_age_s\":") && has(j, "\"sel\":2"));
  g_free(j);
  check("… and no log of the board's unless asked for", log_file_is_empty(state));
  SkimHdRpReadings rd;
  check("… its readings: the load (the sim has no FPGA sensor: NaN)",
        skim_hd_rp_readings(rp, &rd) && !isnan(rd.load1) && isnan(rd.fpga_c));
  SkimHdRpMinute rm;
  skim_hd_rp_take_minute(rp, &rm);
  check("… the minute's overflows: 0 (counted from this status on); no clips on Pavel's bitstream",
        rm.overflows == 0 && isnan(rm.clips[0]) && isnan(rm.peak_db[0]));
  skim_hd_rp_take_minute(rp, &rm);
  check("… taken: the next minute knows nothing until a status comes",
        isnan(rm.overflows) && isnan(rm.clips[0]) && isnan(rm.peak_db[0]));

  log_checks();
  skim_hd_rp_keep_log(rp, state);               /* the service: every status asks for the board's log */
  check("status, with the board's log", run_job(rp, SKIM_HD_RP_STATUS, NULL));
  char *lf = log_until(state, "orphan stop after");
  check("… the agent's start is in rp-log.txt", has(lf, " 1 agent ") && has(lf, "orphan stop after"));
  g_free(lf);
  j = skim_hd_rp_json(rp);
  check("… the status itself as before", has(j, "\"status\":{\"agent\":\"0.13\""));
  g_free(j);

  SkimHdRpArgs sel = { .sel_a = 0x05, .sel_b = 0x00, .persist = TRUE };
  check("inputs set live and kept", run_job(rp, SKIM_HD_RP_SEL, &sel));
  lf = log_until(state, "inputs 0x05");
  check("… a line of the agent's is here before the next status", has(lf, "inputs 0x05"));
  g_free(lf);
  run_job(rp, SKIM_HD_RP_STATUS, NULL);
  lf = log_file(state, "rp-log.txt");
  check("… and no line twice", count(lf, "inputs 0x05") == 1 && count(lf, "orphan stop after") == 1);
  g_free(lf);
  j = skim_hd_rp_json(rp);
  check("… the agent took them", has(j, "\"sel\":5") && !has(j, "\"sel\":2"));
  g_free(j);
  ss = get("media/mmcblk0p1/start.sh");
  check("… and start.sh says sel=0x05,0x00", has(ss, "sel=0x05,0x00") && has(ss, "ionospotter"));
  g_free(ss);

  /* a key made before the rename (its comment skimmer-for-linux@…, or
   * anything else) and a card a buggy install left without it: the next
   * install keeps it on the card by its body (2026-12-02) */
  {
    char **kp2 = g_strsplit(pub, " ", 3);
    char *old = g_strdup_printf("%s %s old-name@pc", kp2[0], kp2[1]);
    char *line = g_strconcat(old, "\n", NULL);
    g_file_set_contents(pubp, line, -1, NULL);
    put("root/.ssh/authorized_keys", line, 0600);
    put("media/mmcblk0p1/apps/ionospotter_rp/authorized_keys", "", 0600);
    g_free(line);
    g_free(old);
    g_strfreev(kp2);
  }
  SkimHdRpArgs again = { 0 };
  check("a second install", run_job(rp, SKIM_HD_RP_INSTALL, &again));
  {
    char **kp2 = g_strsplit(pub, " ", 3);
    char *card = get("media/mmcblk0p1/apps/ionospotter_rp/authorized_keys");
    check("… keeps a key of another comment on the card, by its body", card && has(card, kp2[1]));
    g_free(card);
    /* the board booted from that empty card: the key gone from RAM too —
     * the password once puts it back in RAM and on the card */
    put("media/mmcblk0p1/apps/ionospotter_rp/authorized_keys", "", 0600);
    put("root/.ssh/authorized_keys", "", 0600);
    SkimHdRpArgs nopw = { 0 };
    check("after a boot without the key: the key alone fails", !run_job(rp, SKIM_HD_RP_CONNECT, &nopw));
    SkimHdRpArgs pw = { .host = "127.0.0.4", .password = "s3cret pass" };
    check("… the password connects", run_job(rp, SKIM_HD_RP_CONNECT, &pw));
    card = get("media/mmcblk0p1/apps/ionospotter_rp/authorized_keys");
    check("… and puts the key on the card too", card && has(card, kp2[1]));
    g_free(card);
    g_strfreev(kp2);
  }
  ss = get("media/mmcblk0p1/start.sh");
  check("… keeps the card's inputs when given none", has(ss, "sel=0x05,0x00"));
  g_free(ss);
  char *bak2 = get("media/mmcblk0p1/start.sh.pavel");
  check("… keeps Pavel's start.sh, not ours, as the backup", bak2 && strcmp(bak2, pavel_start) == 0);
  g_free(bak2);
  ss = get("media/mmcblk0p1/start.sh");
  check("… and Pavel's bitstream (nothing asked otherwise)",
        has(ss, "bit=$apps_dir/sdr_receiver_hpsdr_122_88/sdr_receiver_hpsdr_122_88.bit") &&
            !exists("media/mmcblk0p1/apps/ionospotter_rp/ionospotter_rp_122_88.bit"));
  g_free(ss);

  /* the skimmer's own bitstream (docs/FPGA.md) */
  SkimHdRpArgs fp = { .fpga = 1 };
  check("install with the skimmer's bitstream", run_job(rp, SKIM_HD_RP_INSTALL, &fp));
  char *bitc = get("media/mmcblk0p1/apps/ionospotter_rp/ionospotter_rp_122_88.bit");
  ss = get("media/mmcblk0p1/start.sh");
  check("… the bitstream on the card, start.sh loads it (Pavel's if it went missing)",
        bitc && strcmp(bitc, "a bitstream stand-in\n") == 0 &&
            has(ss, "bit=$apps_dir/ionospotter_rp/ionospotter_rp_122_88.bit") && has(ss, "[ -f $bit ] ||") &&
            has(ss, "sel=0x05,0x00") && !exists("tmp/ionospotter_rp_122_88.bit.new"));
  g_free(bitc);
  g_free(ss);
  check("status read", run_job(rp, SKIM_HD_RP_STATUS, NULL));
  j = skim_hd_rp_json(rp);
  check("… the board says so, the agent runs on it (skrf)",
        has(j, "\"fpga\":\"ionospotter\"") && has(j, "\"bitstream\":\"skrf\""));
  if (!has(j, "\"bitstream\":\"skrf\"") || !has(j, "\"fpga\":\"ionospotter\"")) { printf("     %s\n", j); }
  g_free(j);
  j = skim_hd_rp_status_block(rp);
  check("… Statistics' block names it, its slots and the ADC's peaks",
        j && has(j, "\"bitstream\":\"skrf\"") && has(j, "\"slots\":24") && has(j, "\"peak_in1\":"));
  check("… and whether its watchdog resets the board (agent 0.12; the sim: not known)",
        j && has(j, "\"watchdog_reset\":null"));
  g_free(j);
  skim_hd_rp_take_minute(rp, &rm);
  check("… and the minute's clipped windows each input (the agent's counters)",
        rm.clips[0] == 0 && rm.clips[1] == 0);
  SkimHdRpArgs keep = { 0 };
  check("a reinstall without a choice", run_job(rp, SKIM_HD_RP_INSTALL, &keep));
  ss = get("media/mmcblk0p1/start.sh");
  check("… keeps the skimmer's bitstream", has(ss, "bit=$apps_dir/ionospotter_rp/ionospotter_rp_122_88.bit"));
  g_free(ss);
  /* its fast variant (docs/FASTRX.md): a file of its own on the card */
  SkimHdRpArgs fast = { .fpga = 3 };
  check("install with the bitstream's fast variant", run_job(rp, SKIM_HD_RP_INSTALL, &fast));
  bitc = get("media/mmcblk0p1/apps/ionospotter_rp/ionospotter_rp_122_88_fast.bit");
  ss = get("media/mmcblk0p1/start.sh");
  check("… on the card beside the 24-slot one, start.sh loads it",
        bitc && strcmp(bitc, "a fast bitstream stand-in\n") == 0 &&
            has(ss, "bit=$apps_dir/ionospotter_rp/ionospotter_rp_122_88_fast.bit") &&
            exists("media/mmcblk0p1/apps/ionospotter_rp/ionospotter_rp_122_88.bit") &&
            !exists("tmp/ionospotter_rp_122_88_fast.bit.new"));
  g_free(bitc);
  g_free(ss);
  check("status read", run_job(rp, SKIM_HD_RP_STATUS, NULL));
  j = skim_hd_rp_json(rp);
  check("… the board says it runs the fast variant", has(j, "\"fpga\":\"ionospotter-fast\"") && has(j, "\"bit_fast_file\":true"));
  {
    /* the card's files against this build's, by SHA-256 (Settings: the board up to date) */
    char *sh = g_compute_checksum_for_string(G_CHECKSUM_SHA256, "a fast bitstream stand-in\n", -1);
    char *want_b = g_strdup_printf("\"sha_bit_fast\":\"%s\"", sh), *want_p = g_strdup_printf("\"bit_fast_sha\":\"%s\"", sh);
    check("… its fast bitstream's SHA-256 on the card and this build's, the same", has(j, want_b) && has(j, want_p));
    char *ap = rpath("media/mmcblk0p1/apps/ionospotter_rp/ionospotter-rp"), *agent = NULL;
    gsize alen = 0;
    g_file_get_contents(ap, &agent, &alen, NULL);   /* a binary: by its length */
    g_free(ap);
    char *sa = agent ? g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)agent, alen) : NULL;
    char *want_a = sa ? g_strdup_printf("\"sha_agent\":\"%s\"", sa) : NULL, *want_ap = sa ? g_strdup_printf("\"agent_sha\":\"%s\"", sa) : NULL;
    check("… and the agent's", want_a && has(j, want_a) && has(j, want_ap));
    g_free(sh); g_free(want_b); g_free(want_p); g_free(agent); g_free(sa); g_free(want_a); g_free(want_ap);
  }
  g_free(j);
  check("a reinstall without a choice", run_job(rp, SKIM_HD_RP_INSTALL, &keep));
  ss = get("media/mmcblk0p1/start.sh");
  check("… keeps the fast variant", has(ss, "bit=$apps_dir/ionospotter_rp/ionospotter_rp_122_88_fast.bit"));
  g_free(ss);
  SkimHdRpArgs stock = { .fpga = 2 };
  check("install with Pavel's bitstream again", run_job(rp, SKIM_HD_RP_INSTALL, &stock));
  ss = get("media/mmcblk0p1/start.sh");
  check("… start.sh loads his", has(ss, "bit=$apps_dir/sdr_receiver_hpsdr_122_88/sdr_receiver_hpsdr_122_88.bit"));
  g_free(ss);

  check("uninstall", run_job(rp, SKIM_HD_RP_UNINSTALL, NULL));
  ss = get("media/mmcblk0p1/start.sh");
  check("Pavel's start.sh is back, the backup and the agent gone",
        ss && strcmp(ss, pavel_start) == 0 && !exists("media/mmcblk0p1/start.sh.pavel") &&
            !exists("media/mmcblk0p1/apps/ionospotter_rp"));
  g_free(ss);
  check("the agent stopped", !exists("agent.pid"));
  {
    /* the agent's mvl0 deleted before Pavel's start.sh adds it anew: on top
     * of the old one his `ip link add` hung the board (2026-12-02) */
    char *il = get("ip.log");
    const char *del = il ? g_strrstr(il, "ip link del mvl0") : NULL;
    const char *run = il ? g_strrstr(il, "start.sh run") : NULL;
    check("uninstall: mvl0 deleted before Pavel's start.sh runs (and makes it anew)",
          del && run && del < run);
    g_free(il);
  }
  j = skim_hd_rp_json(rp);
  check("the board reads stock again", has(j, "\"stock\":true") && has(j, "\"installed\":false"));
  g_free(j);
  check("not managed", !skim_hd_rp_managed(rp));
  check("a second uninstall has nothing to put back", !run_job(rp, SKIM_HD_RP_UNINSTALL, NULL));
  j = skim_hd_rp_json(rp);
  check("the 122-16 by its hw_rev (no devmem answer: the Zynq not known), Pavel's app its own",
        has(j, "\"key\":\"122-16\"") && has(j, "\"why\":\"hw_rev\"") &&
            has(j, "\"stock_app\":\"sdr_receiver_hpsdr_122_88\"") && has(j, "\"boards\":[{\"key\":\"122-16\""));
  g_free(j);

  /* ---- the TRX-duo (docs/BOARDS.md): a 7z010, no Red Pitaya hw_rev,
   * fventuri's image with his receiver; its server stays, or IonoSpotter's
   * bitstream for it */
  static const char trx_start[] =
      "#! /bin/sh\n\napps_dir=/media/mmcblk0p1/apps\n\n"
      "source $apps_dir/sdr_receiver_hpsdr_trx_duo/start.sh\n";
  if (exists("agent.pid")) {
    char *p = get("agent.pid");
    kill(atoi(p), SIGTERM);
    g_free(p);
    char *ap = rpath("agent.pid");
    g_unlink(ap);
    g_free(ap);
  }
  eeprom(NULL);
  put("idcode", "0x03722093\n", 0);
  put("etc/hostname", "trx-duo\n", 0);
  put("simboard", "trx-duo", 0);
  put("media/mmcblk0p1/start.sh", trx_start, 0755);
  put("media/mmcblk0p1/apps/sdr_receiver_hpsdr_trx_duo/start.sh", "#! /bin/sh\n", 0755);
  put("media/mmcblk0p1/apps/sdr_receiver_hpsdr_trx_duo/sdr_receiver_hpsdr_trx_duo.bit", "bit", 0);
  {
    char *d = rpath("media/mmcblk0p1/apps/sdr_receiver_hpsdr_122_88");
    gchar *rmv[] = { "rm", "-rf", d, NULL };
    g_spawn_sync(NULL, rmv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL);
    g_free(d);
  }
  char *trxbit = g_build_filename(R, "..", "ionospotter_rp_trx_duo.bit", NULL);
  g_file_set_contents(trxbit, "a TRX-duo bitstream stand-in\n", -1, NULL);
  g_setenv("SKIM_RP_BIT_TRX_DUO", trxbit, TRUE);
  g_free(trxbit);
  char *trxfast = g_build_filename(R, "..", "ionospotter_rp_trx_duo_fast.bit", NULL);
  g_file_set_contents(trxfast, "a TRX-duo fast bitstream stand-in\n", -1, NULL);
  g_setenv("SKIM_RP_BIT_TRX_DUO_FAST", trxfast, TRUE);
  g_free(trxfast);
  skim_hd_rp_free(rp);                      /* a new run: the build's files found anew */
  rp = skim_hd_rp_new(state, agent, "127.0.0.4");
  check("trx-duo: probe", run_job(rp, SKIM_HD_RP_PROBE, NULL));
  j = skim_hd_rp_json(rp);
  check("… the TRX-duo by its Zynq and image, fventuri's receiver its own, this build's file for it",
        has(j, "\"key\":\"trx-duo\"") && has(j, "\"why\":\"zynq\"") && has(j, "\"zynq\":\"10\"") &&
            has(j, "\"stock_app\":\"sdr_receiver_hpsdr_trx_duo\"") && has(j, "\"bit_file\":true") &&
            has(j, "\"bit_fast_file\":true"));
  if (!has(j, "\"key\":\"trx-duo\"")) { printf("     %s\n", j); }
  g_free(j);
  check("trx-duo: install keeps the board's own receiver", run_job(rp, SKIM_HD_RP_INSTALL, &keep));
  ss = get("media/mmcblk0p1/start.sh");
  bak = get("media/mmcblk0p1/start.sh.stock");
  check("… its own start.sh kept as start.sh.stock",
        bak && strcmp(bak, trx_start) == 0 && !exists("media/mmcblk0p1/start.sh.pavel"));
  check("… start.sh runs its receiver, the agent watching on eth0 alone, no mvl0",
        has(ss, "sh $apps_dir/sdr_receiver_hpsdr_trx_duo/start.sh") && has(ss, "--fpga none") &&
            has(ss, "bind=eth0\n") && !has(ss, "ip link add mvl0") && !has(ss, "\nbit="));
  g_free(bak);
  g_free(ss);
  check("status read", run_job(rp, SKIM_HD_RP_STATUS, NULL));
  j = skim_hd_rp_json(rp);
  check("… the agent watches the TRX-duo's receiver", has(j, "\"mode\":\"monitor\"") && has(j, "\"stock\":true"));
  if (!has(j, "\"mode\":\"monitor\"")) { printf("     %s\n", j); }
  g_free(j);
  j = skim_hd_rp_status_block(rp);
  check("… Statistics' block names the board", has(j, "\"model\":\"trx-duo\"") &&
        has(j, "\"board\":\"TRX-duo (Red Pitaya-compatible)\""));
  g_free(j);
  /* its fast variant (4 slots + 4 fast receivers on the Zynq-7010, BOARDS.md) */
  check("trx-duo: install the fast variant", run_job(rp, SKIM_HD_RP_INSTALL, &fast));
  bitc = get("media/mmcblk0p1/apps/ionospotter_rp/ionospotter_rp_trx_duo_fast.bit");
  ss = get("media/mmcblk0p1/start.sh");
  check("… the TRX-duo's fast file on the card, start.sh loads it, eth0 alone",
        bitc && strcmp(bitc, "a TRX-duo fast bitstream stand-in\n") == 0 &&
            has(ss, "bit=$apps_dir/ionospotter_rp/ionospotter_rp_trx_duo_fast.bit") && has(ss, "bind=eth0\n") &&
            !has(ss, "ip link add mvl0"));
  g_free(bitc);
  g_free(ss);
  check("trx-duo: install with IonoSpotter's bitstream", run_job(rp, SKIM_HD_RP_INSTALL, &fp));
  bitc = get("media/mmcblk0p1/apps/ionospotter_rp/ionospotter_rp_trx_duo.bit");
  ss = get("media/mmcblk0p1/start.sh");
  check("… the TRX-duo's file on the card, start.sh loads it (the board's receiver while it asks for a power cycle)",
        bitc && strcmp(bitc, "a TRX-duo bitstream stand-in\n") == 0 &&
            has(ss, "bit=$apps_dir/ionospotter_rp/ionospotter_rp_trx_duo.bit") && has(ss, "/tmp/needs-reboot") &&
            has(ss, "bind=eth0\n") && !has(ss, "ip link add mvl0") && !exists("tmp/ionospotter_rp_trx_duo.bit.new"));
  g_free(bitc);
  g_free(ss);
  check("status read", run_job(rp, SKIM_HD_RP_STATUS, NULL));
  j = skim_hd_rp_json(rp);
  {
    char *sh = g_compute_checksum_for_string(G_CHECKSUM_SHA256, "a TRX-duo bitstream stand-in\n", -1);
    char *want = g_strdup_printf("\"sha_bit\":\"%s\"", sh), *want2 = g_strdup_printf("\"bit_sha\":\"%s\"", sh);
    check("… the agent streams its 8 slots, the card's file and this build's alike",
          has(j, "\"bitstream\":\"skrf\"") && has(j, "\"fpga_board\":\"trx-duo\"") && has(j, want) && has(j, want2));
    if (!has(j, "\"bitstream\":\"skrf\"")) { printf("     %s\n", j); }
    g_free(sh);
    g_free(want);
    g_free(want2);
  }
  g_free(j);
  put("tmp/needs-reboot", "", 0);
  check("trx-duo: no install while it asks for a power cycle", !run_job(rp, SKIM_HD_RP_INSTALL, &keep));
  j = skim_hd_rp_json(rp);
  check("… says so", has(j, "switched off and on") && has(j, "\"needs_reboot\":true"));
  g_free(j);
  check("… nor an uninstall", !run_job(rp, SKIM_HD_RP_UNINSTALL, NULL));
  {
    char *nr = rpath("tmp/needs-reboot");
    g_unlink(nr);
    g_free(nr);
  }
  skim_hd_rp_set_board(rp, "122-16");
  check("trx-duo: [rp] board naming another Zynq's board refuses the install", !run_job(rp, SKIM_HD_RP_INSTALL, &fp));
  j = skim_hd_rp_json(rp);
  check("… the silicon wins", has(j, "\"zynq_conflict\":\"122-16\"") && has(j, "would not load"));
  g_free(j);
  skim_hd_rp_set_board(rp, NULL);
  {
    SkimHdRpArgs nb = { .board = "125-15" };
    check("a board nobody knows is refused", !skim_hd_rp_start(rp, SKIM_HD_RP_PROBE, &nb, NULL, NULL, &e));
    g_clear_error(&e);
  }
  check("trx-duo: uninstall", run_job(rp, SKIM_HD_RP_UNINSTALL, NULL));
  ss = get("media/mmcblk0p1/start.sh");
  check("… its own start.sh back, the backup and the agent gone",
        ss && strcmp(ss, trx_start) == 0 && !exists("media/mmcblk0p1/start.sh.stock") &&
            !exists("media/mmcblk0p1/apps/ionospotter_rp"));
  g_free(ss);

  /* ---- Dan's TRX-duo as it is (2026-12-13, docs/BOARDS.md): its EEPROM a
   * STEMlab 125-14's whole environment, a Red Pitaya hostname, no devmem in
   * busybox — the Zynq from the kernel's soc_id, the board from its apps */
  eeprom("STEM_125-14_v1.1");
  put("etc/hostname", "rp-f01aca\n", 0);
  {
    char *ip = rpath("idcode");
    g_unlink(ip);
    g_free(ip);
  }
  put("sys/devices/soc0/soc_id", "0x2\n", 0);
  skim_hd_rp_free(rp);
  rp = skim_hd_rp_new(state, agent, "127.0.0.4");
  check("trx-duo with a 125-14's EEPROM: probe", run_job(rp, SKIM_HD_RP_PROBE, NULL));
  j = skim_hd_rp_json(rp);
  check("… the TRX-duo by its apps over the copied hw_rev, the Zynq from soc_id",
        has(j, "\"key\":\"trx-duo\"") && has(j, "\"why\":\"image\"") && has(j, "\"zynq\":\"10\"") &&
            has(j, "\"idcode\":\"0x00002000\""));
  if (!has(j, "\"why\":\"image\"")) { printf("     %s\n", j); }
  g_free(j);
  /* its card's start.sh starts fventuri's FT8 transceiver, no HPSDR
   * receiver: the uninstall puts it back and waits for nothing of it
   * (live 2026-12-14: it waited 10 s and said "switch the board off") */
  {
    static const char ft8_start[] =
        "#! /bin/sh\n\napps_dir=/media/mmcblk0p1/apps\n\nsource $apps_dir/stop.sh\n"
        "# not sdr_receiver_hpsdr_trx_duo any more\n"
        "cat $apps_dir/sdr_transceiver_ft8_trx_duo/sdr_transceiver_ft8_trx_duo.bit > /dev/xdevcfg\n"
        "ln -sf $apps_dir/sdr_transceiver_ft8_trx_duo/ft8.cron /etc/cron.d/ft8\n";
    put("media/mmcblk0p1/start.sh", ft8_start, 0755);
    char *sp = rpath("stock");
    g_unlink(sp);
    g_free(sp);
    check("trx-duo with the FT8 image: install", run_job(rp, SKIM_HD_RP_INSTALL, &keep));
    const gint64 t0 = g_get_monotonic_time();
    check("trx-duo with the FT8 image: uninstall", run_job(rp, SKIM_HD_RP_UNINSTALL, NULL));
    check("… at once, no wait for a receiver its start.sh never starts",
          g_get_monotonic_time() - t0 < 8 * G_USEC_PER_SEC);
    ss = get("media/mmcblk0p1/start.sh");
    check("… its own start.sh back", ss && strcmp(ss, ft8_start) == 0 && !exists("media/mmcblk0p1/start.sh.stock"));
    g_free(ss);
  }
  {
    char *d = rpath("media/mmcblk0p1/apps/sdr_receiver_hpsdr_trx_duo");
    char *sd = rpath("sys/devices/soc0");
    gchar *rmv[] = { "rm", "-rf", d, sd, NULL };
    g_spawn_sync(NULL, rmv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL);
    g_free(d);
    g_free(sd);
  }
  put("idcode", "0x03722093\n", 0);

  /* ---- the 125-14 (Zynq-7010): Pavel's own 125-MHz receiver */
  eeprom("STEM_125-14_v1.1");
  put("etc/hostname", "rp-f0aa11\n", 0);
  put("simboard", "125-14", 0);
  put("media/mmcblk0p1/apps/sdr_receiver_hpsdr/start.sh", "#! /bin/sh\n", 0755);
  g_setenv("SKIM_RP_BIT_125_14", "/nonexistent/ionospotter_rp_125_14.bit", TRUE);   /* a build without it */
  skim_hd_rp_free(rp);
  rp = skim_hd_rp_new(state, agent, "127.0.0.4");
  check("125-14: probe", run_job(rp, SKIM_HD_RP_PROBE, NULL));
  j = skim_hd_rp_json(rp);
  check("… the 125-14 by its hw_rev, Pavel's sdr_receiver_hpsdr its own, no bitstream of it here",
        has(j, "\"key\":\"125-14\"") && has(j, "\"why\":\"hw_rev\"") &&
            has(j, "\"stock_app\":\"sdr_receiver_hpsdr\"") && has(j, "\"bit_file\":false"));
  g_free(j);
  check("125-14: no install of a bitstream this build lacks", !run_job(rp, SKIM_HD_RP_INSTALL, &fp));
  j = skim_hd_rp_json(rp);
  check("… names the file", has(j, "ionospotter_rp_125_14.bit"));
  g_free(j);

  /* ---- the 125-14 Z7020: no stock HPSDR receiver, IonoSpotter's 24 slots */
  eeprom("STEM_125-14_Z7020_v1.0");
  put("idcode", "0x03727093\n", 0);
  put("simboard", "125-14-z20", 0);
  char *z20bit = g_build_filename(R, "..", "ionospotter_rp_125_14_z20.bit", NULL);
  g_file_set_contents(z20bit, "a Z7020 125-14 bitstream stand-in\n", -1, NULL);
  g_setenv("SKIM_RP_BIT_125_14_Z20", z20bit, TRUE);
  g_free(z20bit);
  skim_hd_rp_free(rp);
  rp = skim_hd_rp_new(state, agent, "127.0.0.4");
  check("125-14-z20: probe", run_job(rp, SKIM_HD_RP_PROBE, NULL));
  j = skim_hd_rp_json(rp);
  check("… by its hw_rev and Zynq", has(j, "\"key\":\"125-14-z20\"") && has(j, "\"zynq\":\"20\""));
  g_free(j);
  check("125-14-z20: no stock receiver to install", !run_job(rp, SKIM_HD_RP_INSTALL, &stock));
  check("125-14-z20: install without a choice takes IonoSpotter's bitstream", run_job(rp, SKIM_HD_RP_INSTALL, &keep));
  ss = get("media/mmcblk0p1/start.sh");
  check("… its file, both IPs (24 slots: mvl0)",
        has(ss, "bit=$apps_dir/ionospotter_rp/ionospotter_rp_125_14_z20.bit") && has(ss, "bind=eth0,mvl0") &&
            has(ss, "ip link add mvl0") && exists("media/mmcblk0p1/start.sh.stock"));
  g_free(ss);
  check("125-14-z20: uninstall (nothing of its own to wait for)", run_job(rp, SKIM_HD_RP_UNINSTALL, NULL));

  /* ---- a Red Pitaya IonoSpotter does not run */
  eeprom("STEM_250-12_v1.0");
  check("250-12: probe", run_job(rp, SKIM_HD_RP_PROBE, NULL));
  check("250-12: no install", !run_job(rp, SKIM_HD_RP_INSTALL, &fp));
  j = skim_hd_rp_json(rp);
  check("… a model IonoSpotter does not run", has(j, "\"why\":\"unsupported\"") && has(j, "does not run"));
  g_free(j);

  skim_hd_rp_free(rp);
  if (exists("agent.pid")) {
    char *p = get("agent.pid");
    kill(atoi(p), SIGTERM);
    g_free(p);
  }
  if (failed) { printf("its files: run it with SKIM_TEST_KEEP=1 to keep %s\n", T); } /* else gone at exit (test_tmp.h) */
  printf("%s\n", failed ? "rp-manage: FAILED" : "rp-manage: all passed");
  return failed ? 1 : 0;
}
