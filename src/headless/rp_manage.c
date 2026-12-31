/* rp_manage.c — the skimmer's Red Pitaya over SSH (rp_manage.h).
 *
 * Test hooks (the rp-manage gate; never set in production):
 *   SKIM_RP_SSH      the ssh binary (a fake that runs the command here)
 *   SKIM_RP_ROOT     a prefix for every path on the board
 *   SKIM_RP_P1_PORT  the boards' Protocol 1 port (default 1024)
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "rp_manage.h"
#include "helper_run.h"

#include <errno.h>
#include <math.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "../engine/hpsdr_p1.h"
#include "json.h"
#include "rp_boards.h"
#include "rp_log.h"

#define RP_CARD   "/media/mmcblk0p1"
#define RP_DIR    RP_CARD "/apps/ionospotter_rp"
#define RP_CTL    "/run/ionospotter-rp.sock"
#define RP_TAG    "ionospotter"
/* start.sh's last line: the SHA-256 of all the others, so that any PC tells
 * the file IonoSpotter wrote from one changed since or somebody else's */
#define RP_SUM    "# " RP_TAG "-sum: "
/* what a start.sh found is told to the agent in this file (ionospotter-rp.c) */
#define RP_NOTES  "/tmp/ionospotter-rp.start"
/* start.sh ran to its end (switch_and_wait) */
#define RP_RAN    "/tmp/ionospotter-rp.ran"

struct _SkimHdRp {
  GMutex  mu;
  char   *dir;        /* <state>/rp: key, known_hosts                     */
  char   *rundir;     /* <runtime>/ionospotter-rp: the master, askpass sockets */
  char   *agent;      /* the ARM agent to install, NULL = none here        */
  /* each board's bitstream in this build ([id][0] its own, [1] the fast
   * variant — docs/FASTRX.md; NULL = none here) and their SHA-256 (lazily;
   * "" = none) */
  char   *bits[SK_BOARD_N][2];
  char   *bsha[SK_BOARD_N][2];
  char   *sha_agent;  /* the agent's (lazily)                              */
  char   *ssh, *keygen;
  char   *root;       /* SKIM_RP_ROOT ("" on a real board)                 */
  guint16 p1_port;
  GCancellable *cancel;

  /* under mu */
  char   *host;
  gboolean running;
  SkimHdRpJob job;
  char   *step, *error;
  gboolean need_password, connected;
  gboolean host_changed;  /* the board showed another host key than known  */
  GHashTable *board;  /* the probe's key=value, and the board it found     */
  char   *board_cfg;  /* [rp] board: the manager's word (NULL = detect)    */
  struct { char host[16]; int state; gboolean agent; } ip[2]; /* see IP_* */
  char   *status;     /* the agent's last `ctl status`                     */
  gint64  status_t;   /* g_get_monotonic_time() of it                      */
  SkimHdRpReadings rd;
  double  tx_prev[2]; /* the status before: each IP's tx bytes, when       */
  gint64  tx_prev_t;
  /* the counters' totals in the status before (NaN: none), and what the
   * statuses since the last skim_hd_rp_take_minute added up to */
  double  ovf_prev, clip_prev[2];
  double  pkt_prev[2];   /* each instance's packets (its own count: a new stream starts it at 0) */
  double  uptime_prev;   /* the board's uptime in the status before (NaN)   */
  /* the agent's update by itself: its last word, for the page (NULL = none) */
  const char *upd_state;     /* "running", "done", "waiting", "failed"      */
  char    upd_from[16];      /* the agent before it                         */
  char   *upd_why;           /* waiting for, failed at                      */
  SkimHdRpMinute acc;
  GThread *thread;
  SkimHdRpLog *log;   /* the board's log here (rp_log.h); NULL = not asked for: a job's thread only */
};

enum { IP_UNKNOWN = -1, IP_SILENT, IP_IDLE, IP_BUSY, IP_OURS };

static const char *job_name(SkimHdRpJob j) {
  switch (j) {
  case SKIM_HD_RP_CONNECT: return "connect";
  case SKIM_HD_RP_PROBE: return "probe";
  case SKIM_HD_RP_INSTALL: return "install";
  case SKIM_HD_RP_UNINSTALL: return "uninstall";
  case SKIM_HD_RP_SEL: return "sel";
  case SKIM_HD_RP_STATUS: return "status";
  }
  return "?";
}

/* --- small helpers ------------------------------------------------------------- */

static void set_step(SkimHdRp *rp, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void set_step(SkimHdRp *rp, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char *s = g_strdup_vprintf(fmt, ap);
  va_end(ap);
  g_mutex_lock(&rp->mu);
  g_free(rp->step);
  rp->step = s;
  g_mutex_unlock(&rp->mu);
}

static char *self_exe(void) { return g_file_read_link("/proc/self/exe", NULL); }

char *skim_hd_rp_agent_path(void) {
  const char *env = g_getenv("SKIM_RP_AGENT");
  if (env && *env) { return g_file_test(env, G_FILE_TEST_IS_REGULAR) ? g_strdup(env) : NULL; }
  char *self = self_exe();
  if (!self) { return NULL; }
  char *dir = g_path_get_dirname(self);
  g_free(self);
  char *cand[] = {
    g_build_filename(dir, "ionospotter-rp-armhf", NULL),
    g_build_filename(dir, "..", "share", "ionospotter", "ionospotter-rp-armhf", NULL),
  };
  g_free(dir);
  char *found = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(cand); i++) {
    if (!found && g_file_test(cand[i], G_FILE_TEST_IS_REGULAR)) { found = cand[i]; }
    else { g_free(cand[i]); }
  }
  return found;
}

static char *bit_path(const char *envname, const char *file) {
  const char *env = g_getenv(envname);
  if (env && *env) { return g_file_test(env, G_FILE_TEST_IS_REGULAR) ? g_strdup(env) : NULL; }
  char *self = self_exe();
  if (!self) { return NULL; }
  char *dir = g_path_get_dirname(self);
  g_free(self);
  char *cand[] = {
    g_build_filename(dir, file, NULL),
    g_build_filename(dir, "..", "share", "ionospotter", file, NULL),
  };
  g_free(dir);
  char *found = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(cand); i++) {
    if (!found && g_file_test(cand[i], G_FILE_TEST_IS_REGULAR)) { found = cand[i]; }
    else { g_free(cand[i]); }
  }
  return found;
}

char *skim_hd_rp_board_bit_path(const char *key, gboolean fast) {
  const SkBoard *b = sk_board_by_key(key);
  const char *file = b ? (fast ? b->bit_fast : b->bit) : NULL;
  if (!file) { return NULL; }
  char *env = skim_hd_rp_board_bit_env(b, fast);
  char *p = bit_path(env, file);
  g_free(env);
  return p;
}
char *skim_hd_rp_bit_path(void) { return skim_hd_rp_board_bit_path("122-16", FALSE); }
char *skim_hd_rp_bit_fast_path(void) { return skim_hd_rp_board_bit_path("122-16", TRUE); }

/* A shell single-quoted word. */
static char *sq(const char *s) {
  GString *o = g_string_new("'");
  for (const char *p = s; *p; p++) {
    if (*p == '\'') { g_string_append(o, "'\\''"); }
    else { g_string_append_c(o, *p); }
  }
  g_string_append_c(o, '\'');
  return g_string_free(o, FALSE);
}

/* --- running ssh and friends ------------------------------------------------------ */

/* argv with input on its stdin (NULL = none), killed after timeout_s or on
 * the cancel. *code = its exit status (−1 = killed or did not exit). Started
 * by clone(CLONE_VFORK) (helper_run.c), never GSubprocess's fork: the
 * status every 10 s forked the whole 2.6 GB process, every thread stood
 * ~100 ms — Fast RX's packets came in a burst every 10 s (hra3 2026-12-08). */
static gboolean run(SkimHdRp *rp, const char *const *argv, char **envp, GBytes *input,
                    guint timeout_s, char **out, char **err, int *code, GError **error) {
  return skim_hd_spawn_run(argv, envp, input, timeout_s, rp->cancel, out, err, code, error);
}

/* ssh's argv: key only (BatchMode, through the kept master) or with a
 * password through the askpass. */
static GPtrArray *ssh_argv(SkimHdRp *rp, const char *host, gboolean password) {
  GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
  char *key = g_build_filename(rp->dir, "id_ed25519", NULL);
  char *kh = g_build_filename(rp->dir, "known_hosts", NULL);
  g_ptr_array_add(a, g_strdup(rp->ssh));
  const char *fixed[] = { "-F", "/dev/null", "-T", "-o", "IdentitiesOnly=yes", "-o", "IdentityAgent=none",
                          "-o", "GlobalKnownHostsFile=/dev/null",
                          "-o", "StrictHostKeyChecking=accept-new", "-o", "ConnectTimeout=8",
                          "-o", "ServerAliveInterval=5", "-o", "ServerAliveCountMax=3",
                          "-o", "LogLevel=ERROR" };
  for (guint i = 0; i < G_N_ELEMENTS(fixed); i++) { g_ptr_array_add(a, g_strdup(fixed[i])); }
  g_ptr_array_add(a, g_strdup("-i"));
  g_ptr_array_add(a, key);
  g_ptr_array_add(a, g_strdup("-o"));
  g_ptr_array_add(a, g_strdup_printf("UserKnownHostsFile=%s", kh));
  g_free(kh);
  if (password) {
    const char *pw[] = { "-o", "BatchMode=no", "-o", "PubkeyAuthentication=no",
                         "-o", "PreferredAuthentications=password,keyboard-interactive",
                         "-o", "NumberOfPasswordPrompts=1", "-o", "ControlMaster=no",
                         "-o", "ControlPath=none" };
    for (guint i = 0; i < G_N_ELEMENTS(pw); i++) { g_ptr_array_add(a, g_strdup(pw[i])); }
  } else {
    const char *k[] = { "-o", "BatchMode=yes", "-o", "PreferredAuthentications=publickey" };
    for (guint i = 0; i < G_N_ELEMENTS(k); i++) { g_ptr_array_add(a, g_strdup(k[i])); }
    if (rp->rundir) {
      const char *m[] = { "-o", "ControlMaster=auto", "-o", "ControlPersist=600" };
      for (guint i = 0; i < G_N_ELEMENTS(m); i++) { g_ptr_array_add(a, g_strdup(m[i])); }
      g_ptr_array_add(a, g_strdup("-o"));
      /* %C is local host, board, port and user — not the key: two states of
       * one user (a test beside a service) would share a master, and the
       * second would get in on the first one's key (2026-12-14) */
      g_ptr_array_add(a, g_strdup_printf("ControlPath=%s/cm-%08x-%%C", rp->rundir, g_str_hash(rp->dir)));
    } else {
      g_ptr_array_add(a, g_strdup("-o"));
      g_ptr_array_add(a, g_strdup("ControlPath=none"));
    }
  }
  g_ptr_array_add(a, g_strdup("-l"));
  g_ptr_array_add(a, g_strdup("root"));
  g_ptr_array_add(a, g_strdup("--"));            /* the host never read as an option */
  g_ptr_array_add(a, g_strdup(host));
  return a;
}

/* A script on the board (sh -s, the script on stdin) or a command; key only. */
static gboolean ssh_run(SkimHdRp *rp, const char *host, const char *cmd, GBytes *input,
                        guint timeout_s, char **out, GError **error) {
  GPtrArray *a = ssh_argv(rp, host, FALSE);
  g_ptr_array_add(a, g_strdup(cmd));
  g_ptr_array_add(a, NULL);
  char *o = NULL, *e = NULL;
  int code = -1;
  gboolean ok = run(rp, (const char *const *)a->pdata, NULL, input, timeout_s, &o, &e, &code, error);
  g_ptr_array_unref(a);
  if (ok && code == -1) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "ssh to %s timed out", host);
    ok = FALSE;
  } else if (ok && code != 0) {
    const char *why = e && *e ? e : (o && *o ? o : "");
    if (code == 255) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "ssh to %s failed%s%s", host,
                  *why ? ": " : "", why);
    } else {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "on the board: %s (exit %d)",
                  *why ? why : "failed", code);
    }
    ok = FALSE;
  }
  if (ok && out) { *out = o; o = NULL; }
  g_free(o);
  g_free(e);
  return ok;
}

static gboolean ssh_script(SkimHdRp *rp, const char *host, const char *script, guint timeout_s,
                           char **out, GError **error) {
  char *rq = sq(rp->root);
  char *full = g_strdup_printf("R=%s\nC=$R" RP_CARD "\nD=$R" RP_DIR "\nCTL=$R" RP_CTL "\n%s",
                               rq, script);
  g_free(rq);
  GBytes *in = g_bytes_new_take(full, strlen(full));
  gboolean ok = ssh_run(rp, host, "sh -s", in, timeout_s, out, error);
  g_bytes_unref(in);
  return ok;
}

/* --- the askpass ------------------------------------------------------------------ */

typedef struct {
  int fd;
  const char *pw;
  gint stop;
  gint served;
} Askpass;

static gpointer askpass_thread(gpointer data) {
  Askpass *a = data;
  while (!g_atomic_int_get(&a->stop)) {
    struct pollfd p = { .fd = a->fd, .events = POLLIN };
    if (poll(&p, 1, 100) <= 0) { continue; }
    int c = accept(a->fd, NULL, NULL);
    if (c < 0) { continue; }
    struct ucred cr;
    socklen_t n = sizeof(cr);
    if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &n) == 0 && cr.uid == getuid()) {
      const char *p0 = a->pw;
      size_t left = strlen(p0);
      while (left) {
        ssize_t w = write(c, p0, left);
        if (w <= 0) { break; }
        p0 += w;
        left -= (size_t)w;
      }
      g_atomic_int_inc(&a->served);
    }
    close(c);
  }
  return NULL;
}

void skim_hd_rp_askpass_main(int argc, char **argv) {
  const char *path = getenv("SKIM_ASKPASS_SOCK");
  if (!path || argc != 2) { return; }
  /* only a password prompt gets it — never a yes/no question */
  if (!strstr(argv[1], "assword")) { _exit(1); }
  struct sockaddr_un sa = { .sun_family = AF_UNIX };
  if (strlen(path) >= sizeof(sa.sun_path)) { _exit(1); }
  strcpy(sa.sun_path, path);
  int s = socket(AF_UNIX, SOCK_STREAM, 0);
  if (s < 0 || connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) { _exit(1); }
  char buf[512];
  size_t n = 0;
  for (;;) {
    ssize_t r = read(s, buf + n, sizeof(buf) - 1 - n);
    if (r <= 0) { break; }
    n += (size_t)r;
    if (n >= sizeof(buf) - 1) { break; }
  }
  close(s);
  if (n == 0) { _exit(1); }
  buf[n++] = '\n';
  if (write(1, buf, n) != (ssize_t)n) { _exit(1); }
  memset(buf, 0, sizeof(buf));
  _exit(0);
}

/* A command with the password: ssh asks this binary, which asks the socket. */
static gboolean ssh_password(SkimHdRp *rp, const char *host, const char *pw, const char *script,
                             GError **error) {
  if (!rp->rundir) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "no private directory for the askpass socket");
    return FALSE;
  }
  char *path = g_strdup_printf("%s/ask-%d-%08x.sock", rp->rundir, (int)getpid(), g_random_int());
  struct sockaddr_un sa = { .sun_family = AF_UNIX };
  if (strlen(path) >= sizeof(sa.sun_path)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "socket path too long: %s", path);
    g_free(path);
    return FALSE;
  }
  strcpy(sa.sun_path, path);
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  const mode_t old = umask(077);
  const gboolean bound = fd >= 0 && bind(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0;
  umask(old);
  if (!bound || listen(fd, 2) < 0) {
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "askpass socket: %s",
                g_strerror(errno));
    if (fd >= 0) { close(fd); }
    g_free(path);
    return FALSE;
  }
  Askpass ask = { .fd = fd, .pw = pw };
  GThread *t = g_thread_new("rp-askpass", askpass_thread, &ask);

  char *self = self_exe();
  char **envp = g_get_environ();
  envp = g_environ_setenv(envp, "SSH_ASKPASS", self ? self : "/nonexistent", TRUE);
  envp = g_environ_setenv(envp, "SSH_ASKPASS_REQUIRE", "force", TRUE);
  envp = g_environ_setenv(envp, "SKIM_ASKPASS_SOCK", path, TRUE);
  if (!g_environ_getenv(envp, "DISPLAY")) { envp = g_environ_setenv(envp, "DISPLAY", ":0", TRUE); }
  envp = g_environ_unsetenv(envp, "SSH_AUTH_SOCK");
  g_free(self);

  GPtrArray *a = ssh_argv(rp, host, TRUE);
  g_ptr_array_add(a, g_strdup("sh -s"));
  g_ptr_array_add(a, NULL);
  char *rq = sq(rp->root);
  char *full = g_strdup_printf("R=%s\n%s", rq, script);
  g_free(rq);
  GBytes *in = g_bytes_new_take(full, strlen(full));
  char *o = NULL, *e = NULL;
  int code = -1;
  gboolean ok = run(rp, (const char *const *)a->pdata, envp, in, 30, &o, &e, &code, error);
  g_bytes_unref(in);
  g_ptr_array_unref(a);
  g_strfreev(envp);
  g_atomic_int_set(&ask.stop, 1);
  g_thread_join(t);
  close(fd);
  unlink(path);
  g_free(path);
  if (ok && code != 0) {
    const gboolean denied = e && (strstr(e, "denied") || strstr(e, "Permission"));
    g_set_error(error, G_IO_ERROR, denied ? G_IO_ERROR_PERMISSION_DENIED : G_IO_ERROR_FAILED,
                "%s%s%s", denied ? "the board refused the password (or it takes keys only: key_only=1 in its "
                                 "card's start.sh)" : "ssh failed",
                e && *e && !denied ? ": " : "", e && !denied ? e : "");
    ok = FALSE;
  }
  g_free(o);
  g_free(e);
  return ok;
}

/* --- the key ---------------------------------------------------------------------- */

static char *read_pub(SkimHdRp *rp) {
  char *pubp = g_build_filename(rp->dir, "id_ed25519.pub", NULL);
  char *pub = NULL;
  g_file_get_contents(pubp, &pub, NULL, NULL);
  g_free(pubp);
  if (pub) { g_strstrip(pub); }
  return pub;
}

static gboolean ensure_key(SkimHdRp *rp, GError **error) {
  char *key = g_build_filename(rp->dir, "id_ed25519", NULL);
  gboolean ok = TRUE;
  if (!g_file_test(key, G_FILE_TEST_EXISTS)) {
    if (!rp->keygen) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "ssh-keygen not found (install openssh-client)");
      g_free(key);
      return FALSE;
    }
    char host[64] = "";
    gethostname(host, sizeof(host) - 1);
    for (char *p = host; *p; p++) {
      if (!g_ascii_isalnum(*p) && *p != '.' && *p != '-') { *p = '-'; }
    }
    char *comment = g_strdup_printf(RP_TAG "@%s", host[0] ? host : "ionospotter");
    const char *argv[] = { rp->keygen, "-q", "-t", "ed25519", "-N", "", "-C", comment, "-f", key, NULL };
    char *e = NULL;
    int code = -1;
    ok = run(rp, argv, NULL, NULL, 20, NULL, &e, &code, error);
    if (ok && code != 0) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "ssh-keygen failed: %s", e ? e : "");
      ok = FALSE;
    }
    g_free(e);
    g_free(comment);
  }
  g_free(key);
  return ok;
}

/* --- the jobs ---------------------------------------------------------------------- */

typedef struct {
  SkimHdRp *rp;
  SkimHdRpJob job;
  char *host;
  char *pw;
  gboolean take_over, persist, sel_given, replace, update;
  gboolean wrote;     /* an install: the card was changed                     */
  guint8 sel_a, sel_b;
  gint fpga, second_ip, key_only;
  char *board_key;    /* the board, the job's word (--board), else rp->board_cfg */
  char **ours;
  void (*done)(SkimHdRp *, SkimHdRpJob, gboolean, gpointer);
  gpointer user;
  gboolean ok;
} Job;

static void wipe(char *s) {
  if (s) {
    volatile char *p = s;
    while (*p) { *p++ = 0; }
    g_free(s);
  }
}

static gboolean key_works(SkimHdRp *rp, const char *host, GError **error) {
  return ssh_run(rp, host, "true", NULL, 20, NULL, error);
}

static const char *board(SkimHdRp *rp, const char *k) {
  return rp->board ? g_hash_table_lookup(rp->board, k) : NULL;
}

/* The board the probe's answers say (docs/BOARDS.md "Telling the boards
 * apart"), into the same table: key, name, why (hw_rev | zynq | image |
 * guess | conflict | unsupported | config), zynq, stock_app, the card's files of
 * this board (sha_bit, sha_bit_fast), the bitstream its start.sh loads
 * (fpga = ionospotter | ionospotter-fast; fpga_board = whose). key "" =
 * not known. */
static void resolve_board(GHashTable *b, const char *cfg_key) {
  const char *idc = g_hash_table_lookup(b, "idcode");
  unsigned idcode = idc && *idc ? (unsigned)g_ascii_strtoull(idc, NULL, 0) : 0;
  const char *sid = g_hash_table_lookup(b, "socid");
  if (!sk_zynq_of_idcode(idcode) && sid && *sid) {
    idcode = ((unsigned)g_ascii_strtoull(sid, NULL, 16) & 0x1fu) << 12;
    if (sk_zynq_of_idcode(idcode)) { g_hash_table_replace(b, g_strdup("idcode"), g_strdup_printf("0x%08x", idcode)); }
  }
  const int zynq = sk_zynq_of_idcode(idcode);
  const char *hw = g_hash_table_lookup(b, "hw");
  const char *host = g_hash_table_lookup(b, "hostname");
  char **apps = g_strsplit(g_hash_table_lookup(b, "apps") ? g_hash_table_lookup(b, "apps") : "", " ", -1);
  /* 2 = the TRX-duo-only image's app (outweighs a 125-14 hw_rev: a
   * TRX-duo's EEPROM may be a 125-14's copy), 1 = a name only */
  int trx = (host && strcmp(host, "trx-duo") == 0) || g_hash_table_contains(b, "apkovl_trx") ? 1 : 0;
  for (char **a = apps; *a; a++) { if (strcmp(*a, "sdr_receiver_hpsdr_trx_duo") == 0) { trx = 2; } }
  const char *why = NULL;
  int id = sk_board_detect(zynq, hw && *hw ? hw : NULL, trx, &why);
  const SkBoard *cfg = skim_hd_rp_board_by_key(cfg_key);
  if (cfg) {
    /* the manager's word, unless the silicon says another part: a
     * bitstream for the other Zynq leaves the PL empty (BOARDS.md) */
    if (zynq && cfg->zynq != zynq) { g_hash_table_replace(b, g_strdup("zynq_conflict"), g_strdup(cfg->key)); }
    id = cfg->id;
    why = "config";
  }
  const SkBoard *bd = sk_board(id);
  g_hash_table_replace(b, g_strdup("key"), g_strdup(bd->key));
  g_hash_table_replace(b, g_strdup("name"), g_strdup(bd->name));
  g_hash_table_replace(b, g_strdup("why"), g_strdup(why ? why : "guess"));
  if (zynq) { g_hash_table_replace(b, g_strdup("zynq"), g_strdup_printf("%d", zynq)); }
  const char *sa = skim_hd_rp_board_stock_app(bd, (const char *const *)apps);
  if (sa) { g_hash_table_replace(b, g_strdup("stock_app"), g_strdup(sa)); }
  g_strfreev(apps);
  for (int f = 0; f < 2; f++) {
    const char *file = f ? bd->bit_fast : bd->bit;
    char *k = file ? g_strdup_printf("sha:%s", file) : NULL;
    const char *v = k ? g_hash_table_lookup(b, k) : NULL;
    if (v) { g_hash_table_replace(b, g_strdup(f ? "sha_bit_fast" : "sha_bit"), g_strdup(v)); }
    g_free(k);
  }
  const char *fb = g_hash_table_lookup(b, "fpga_bit");
  if (g_hash_table_contains(b, "installed") && fb && g_str_has_prefix(fb, "ionospotter_rp_")) {
    g_hash_table_replace(b, g_strdup("fpga"),
                         g_strdup(g_str_has_suffix(fb, "_fast.bit") ? "ionospotter-fast" : "ionospotter"));
    for (int i = 1; i < SK_BOARD_N; i++) {
      if (!strcmp(fb, sk_boards[i].bit) || (sk_boards[i].bit_fast && !strcmp(fb, sk_boards[i].bit_fast))) {
        g_hash_table_replace(b, g_strdup("fpga_board"), g_strdup(sk_boards[i].key));
      }
    }
  }
}

/* The board found (under rp->mu), the unknown one before a probe. */
static const SkBoard *found_board(SkimHdRp *rp) {
  const char *k = board(rp, "key");
  const SkBoard *b = k ? sk_board_by_key(k) : NULL;
  return b ? b : sk_board(SK_BOARD_UNKNOWN);
}

/* Whose is the card's start.sh (a shell function): ours = as IonoSpotter
 * wrote it, changed = that, edited since, old = written before 0.22 (no sum
 * in it), other = somebody else's that starts our agent (Pavel OK2PMU's own),
 * nothing = the card's own. Which of them goes when a new one is written is
 * decided on the board, by the file as it is then. */
static const char sh_whose[] =
    "whose() {\n"
    "  w=$(sed -n 's/^" RP_SUM "//p' $C/start.sh 2>/dev/null | tail -n 1)\n"
    "  if [ -n \"$w\" ]; then\n"
    "    if [ \"$(sed '/^" RP_SUM "/d' $C/start.sh | sha256sum | cut -c1-64)\" = \"$w\" ]; then echo ours; else echo changed; fi\n"
    "  elif grep -q \"^# " RP_TAG ": IonoSpotter's agent\" $C/start.sh 2>/dev/null; then\n"
    /* ours never had a SHA-256 in it before it had the sum */
    "    if grep -q sha256 $C/start.sh; then echo changed; else echo old; fi\n"
    "  elif grep -q " RP_TAG " $C/start.sh 2>/dev/null; then echo other\n"
    "  fi\n"
    "}\n"
    /* one that is not provably ours is kept beside before it goes: once
     * each, never over another */
    "keep_start() {\n"
    "  case \"$(whose)\" in ours|'') return 0;; esac\n"
    "  n=1\n"
    "  while [ -f $C/start.sh.kept$n ]; do\n"
    "    cmp -s $C/start.sh $C/start.sh.kept$n && return 0\n"
    "    n=$((n + 1))\n"
    "  done\n"
    "  cp $C/start.sh $C/start.sh.kept$n\n"
    "}\n"
    /* a boot script of the card's image that lets start.sh run only with the
     * SHA-256 it knows: a new start.sh would leave the board without a
     * receiver at its next boot */
    "boot_guard() { grep -ls sha256 $R/etc/local.d/*.start 2>/dev/null | head -n 1; }\n";

/* The manager's word before somebody else's start.sh goes, or one that the
 * card's boot script checks. */
static gboolean start_sh_goes(Job *j, GError **error) {
  if (j->replace) { return TRUE; }
  SkimHdRp *rp = j->rp;
  g_mutex_lock(&rp->mu);
  const char *whose = board(rp, "start_sh"), *guard = board(rp, "boot_guard");
  char *why = NULL;
  if (guard && *guard) {
    why = g_strdup_printf("%s on the board checks start.sh by its SHA-256: with another start.sh the board "
                          "would receive nothing after its next start, until that file is changed too", guard);
  } else if (whose && (!strcmp(whose, "changed") || !strcmp(whose, "other"))) {
    why = g_strdup_printf("the card's start.sh is %s — it would be replaced (and kept beside as start.sh.keptN)",
                          whose[0] == 'c' ? "IonoSpotter's, changed by hand since" : "not IonoSpotter's own");
  }
  g_mutex_unlock(&rp->mu);
  if (!why) { return TRUE; }
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s. Confirm to replace it (Settings → Receiver asks at Install; --board-options replace-start)", why);
  g_free(why);
  return FALSE;
}

static gboolean probe(Job *j, GError **error) {
  SkimHdRp *rp = j->rp;
  set_step(rp, "reading the board");
  char **stock = skim_hd_rp_board_all_stock_apps();
  char *stock_list = g_strjoinv(" ", stock);
  g_strfreev(stock);
  char *script = g_strdup_printf(
      "%s"
      "hw=$(dd if=$R/sys/bus/i2c/devices/0-0050/eeprom bs=2048 skip=3 count=1 2>/dev/null"
      " | tr '\\000' '\\n' | sed -n 's/^hw_rev=//p' | head -n 1)\n"
      "echo \"hw=$hw\"\n"
      /* the Zynq (BOARDS.md): SLCR PSS_IDCODE; busybox's devmem */
      "echo \"idcode=$(devmem 0xF8000530 32 2>/dev/null)\"\n"
      /* the kernel's copy of its bits 16:12, where busybox has no devmem
       * (fventuri's TRX-duo image, 2026-12-13) */
      "echo \"socid=$(cat $R/sys/devices/soc0/soc_id 2>/dev/null)\"\n"
      "echo \"hostname=$(cat $R/etc/hostname 2>/dev/null)\"\n"
      "[ -f $C/trx-duo.apkovl.tar.gz ] && echo apkovl_trx=1\n"
      "apps=; for a in %s; do [ -d $C/apps/$a ] && apps=\"$apps $a\"; done; echo \"apps=${apps# }\"\n"
      "echo \"arch=$(uname -m)\"\n"
      "echo \"alpine=$(cat $R/etc/alpine-release 2>/dev/null)\"\n"
      "[ -e $R/dev/xdevcfg ] && echo xdevcfg=1\n"
      "[ -e $R/tmp/needs-reboot ] && echo needs_reboot=1\n"
      "[ -f $C/apps/sdr_receiver_hpsdr_122_88/sdr_receiver_hpsdr_122_88.bit ] && echo pavel=1\n"
      "[ -f $C/start.sh.pavel ] && echo backup=start.sh.pavel\n"
      "[ -f $C/start.sh.stock ] && echo backup=start.sh.stock\n"
      "grep -q " RP_TAG " $C/start.sh 2>/dev/null && echo installed=1\n"
      "b=$(sed -n 's/^bit=//p' $C/start.sh 2>/dev/null | head -n 1); echo \"fpga_bit=${b##*/}\"\n"
      "[ -x $D/ionospotter-rp ] && echo \"agent=$($D/ionospotter-rp ctl --ctl $CTL version 2>/dev/null)\"\n"
      "pidof sdr-receiver-hpsdr >/dev/null && echo stock=1\n"
      /* what is on the card, to compare with this build's (Settings: the board up to date or not) */
      "[ -f $D/ionospotter-rp ] && echo \"sha_agent=$(sha256sum $D/ionospotter-rp | cut -c1-64)\"\n"
      "for f in $D/ionospotter_rp_*.bit; do [ -f \"$f\" ] && echo \"sha:${f##*/}=$(sha256sum \"$f\" | cut -c1-64)\"; done\n"
      "sel=$(sed -n 's/^sel=//p' $C/start.sh 2>/dev/null | head -n 1); echo \"sel=$sel\"\n"
      "echo \"start_sh=$(whose)\"\n"
      "echo \"boot_guard=$(boot_guard)\"\n"
      "for k in second_ip key_only; do echo \"$k=$(sed -n \"s/^$k=//p\" $C/start.sh 2>/dev/null | head -n 1)\"; done\n"
      "for i in eth0 mvl0; do echo \"$i=$(ip -4 -o addr show $i 2>/dev/null | awk '{print $4}' | cut -d/ -f1 | head -n 1)\"; done\n"
      "exit 0\n",
      sh_whose, stock_list);
  g_free(stock_list);
  char *out = NULL;
  const gboolean ran = ssh_script(rp, j->host, script, 30, &out, error);
  g_free(script);
  if (!ran) { return FALSE; }
  GHashTable *b = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  char **lines = g_strsplit(out, "\n", -1);
  for (char **l = lines; *l; l++) {
    char *eq = strchr(*l, '=');
    if (eq && eq > *l) { g_hash_table_replace(b, g_strndup(*l, (gsize)(eq - *l)), g_strdup(g_strstrip(eq + 1))); }
  }
  g_strfreev(lines);
  g_free(out);
  g_mutex_lock(&rp->mu);
  char *cfg = g_strdup(j->board_key ? j->board_key : rp->board_cfg);
  g_mutex_unlock(&rp->mu);
  resolve_board(b, cfg);
  g_free(cfg);
  {
    /* what the board said, kept for the next start (before any probe: the
     * source's limits, the page) — not the manager's word, which is the
     * config's */
    const char *k = g_hash_table_lookup(b, "key"), *w = g_hash_table_lookup(b, "why");
    if (k && *k && w && strcmp(w, "config") != 0 && strcmp(w, "guess") != 0) {
      char *f = g_build_filename(rp->dir, "board", NULL);
      char *txt = g_strdup_printf("%s\n", k);
      g_file_set_contents(f, txt, -1, NULL);
      g_free(txt);
      g_free(f);
    }
  }

  /* who streams from each IP (Protocol 1's busy byte) */
  const char *ips[2] = { g_hash_table_lookup(b, "eth0"), g_hash_table_lookup(b, "mvl0") };
  g_mutex_lock(&rp->mu);
  if (rp->board) { g_hash_table_unref(rp->board); }
  rp->board = b;
  rp->connected = TRUE;                        /* the key works: it just ran */
  g_mutex_unlock(&rp->mu);
  for (int k = 0; k < 2; k++) {
    int state = IP_UNKNOWN;
    gboolean agent = FALSE;
    char host[16] = "";
    if (ips[k] && *ips[k]) {
      g_strlcpy(host, ips[k], sizeof(host));
      SkimHpsdrInfo info;
      GError *e = NULL;
      if (skim_hpsdr_discover(host, rp->p1_port, 400, &info, &e)) {
        state = info.busy ? IP_BUSY : IP_IDLE;
        agent = info.agent;
        for (char **o = j->ours; state == IP_BUSY && o && *o; o++) {
          if (strcmp(*o, host) == 0) { state = IP_OURS; }
        }
      } else {
        state = IP_SILENT;
        g_clear_error(&e);
      }
    }
    g_mutex_lock(&rp->mu);
    g_strlcpy(rp->ip[k].host, host, sizeof(rp->ip[k].host));
    rp->ip[k].state = state;
    rp->ip[k].agent = agent;
    g_mutex_unlock(&rp->mu);
  }
  return TRUE;
}

static gboolean job_connect(Job *j, GError **error) {
  SkimHdRp *rp = j->rp;
  set_step(rp, "the decoder's key");
  if (!ensure_key(rp, error)) { return FALSE; }
  set_step(rp, "connecting with the key");
  GError *e = NULL;
  if (!key_works(rp, j->host, &e)) {
    /* Pavel's image makes new host keys at every boot (it runs from RAM)
     * until the install keeps them on the card: a changed key is then no
     * attack but a reboot — still, only the password (the manager's word
     * that this is the board) makes the skimmer trust the new one */
    const gboolean changed = e && (strstr(e->message, "IDENTIFICATION HAS CHANGED") ||
                                   strstr(e->message, "Host key verification failed"));
    const gboolean refused = e && strstr(e->message, "ermission denied");
    if (!refused && !changed) {
      g_propagate_error(error, e);
      return FALSE;
    }
    g_clear_error(&e);
    if (!j->pw || !*j->pw) {
      g_mutex_lock(&rp->mu);
      rp->need_password = TRUE;
      rp->host_changed = changed;
      rp->connected = FALSE;
      g_mutex_unlock(&rp->mu);
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "%s",
                  changed ? "the board shows another SSH host key than before (Pavel Demin's image makes "
                            "new ones at every boot until the decoder agent is installed; or the "
                            "card was re-imaged) — type its root password to trust it"
                          : "the board does not know the decoder's key yet — type its root password once");
      return FALSE;
    }
    if (changed) {                              /* the password vouches for the new key */
      set_step(rp, "forgetting the board's old host key");
      char *kh = g_build_filename(rp->dir, "known_hosts", NULL);
      const char *argv[] = { rp->keygen ? rp->keygen : "ssh-keygen", "-q", "-R", j->host, "-f", kh, NULL };
      int code = -1;
      run(rp, argv, NULL, NULL, 20, NULL, NULL, &code, NULL);
      g_free(kh);
    }
    set_step(rp, "putting the decoder's key on the board");
    char *pub = read_pub(rp);
    if (!pub || !g_str_has_prefix(pub, "ssh-ed25519 ") || strchr(pub, '\'')) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the decoder's public key is unreadable");
      g_free(pub);
      return FALSE;
    }
    char **parts = g_strsplit(pub, " ", 3);
    /* in RAM, and — when the agent is installed — on the card too, or the
     * board forgets it at its next boot (2026-12-02: a key made before the
     * rename was never written to the card, and after a reboot the decoder
     * could no longer reach the board) */
    char *script = g_strdup_printf(
        "umask 077\n"
        "mkdir -p $R/root/.ssh\n"
        "touch $R/root/.ssh/authorized_keys\n"
        "grep -qF '%s' $R/root/.ssh/authorized_keys || echo '%s' >> $R/root/.ssh/authorized_keys\n"
        "D=$R" RP_DIR "\n"
        "if [ -d $D ] && ! grep -qF '%s' $D/authorized_keys 2>/dev/null; then\n"
        "  mount -o remount,rw $R" RP_CARD " 2>/dev/null || true\n"
        "  echo '%s' >> $D/authorized_keys || true\n"
        "  sync\n"
        "  mount -o remount,ro $R" RP_CARD " 2>/dev/null || true\n"
        "fi\n"
        "true\n",
        parts[1] ? parts[1] : pub, pub, parts[1] ? parts[1] : pub, pub);
    g_strfreev(parts);
    g_free(pub);
    gboolean ok = ssh_password(rp, j->host, j->pw, script, error);
    g_free(script);
    if (!ok) { return FALSE; }
    set_step(rp, "connecting with the key");
    if (!key_works(rp, j->host, error)) { return FALSE; }
  }
  g_mutex_lock(&rp->mu);
  rp->need_password = FALSE;
  rp->host_changed = FALSE;
  rp->connected = TRUE;
  g_mutex_unlock(&rp->mu);
  return probe(j, error);
}

/* What the install of `which` (0 the board's own receiver, 1 IonoSpotter's
 * bitstream, 2 its fast variant) needs from the board, or why not. */
static gboolean supported(SkimHdRp *rp, int which, GError **error) {
  g_mutex_lock(&rp->mu);
  const char *hw = board(rp, "hw"), *arch = board(rp, "arch"), *why_found = board(rp, "why");
  const SkBoard *b = found_board(rp);
  const char *bit = which ? rp->bits[b->id][which == 2] : NULL;
  char *why = NULL;
  if (why_found && !strcmp(why_found, "unsupported")) {
    why = g_strdup("a Red Pitaya model IonoSpotter does not run (EEPROM hw_rev; docs/BOARDS.md)");
  } else if (b->id == SK_BOARD_UNKNOWN) {
    why = g_strdup("the board is not known — name it in Settings ([rp] board)");
  } else if (board(rp, "zynq_conflict")) {
    why = g_strdup_printf("[rp] board says %s, but the board's Zynq is a 7z0%s — its bitstream would "
                          "not load", b->name, board(rp, "zynq"));
  } else if (!arch || !g_str_has_prefix(arch, "armv7")) {
    why = g_strdup("not an ARMv7 board");
  } else if (!board(rp, "xdevcfg")) {
    why = g_strdup("no /dev/xdevcfg — not a Red Pitaya Alpine image?");
  } else if (board(rp, "needs_reboot")) {
    /* fventuri's guard (BOARDS.md): a reload after a design that streamed
     * through the ACP may hang the board; never a remote reboot */
    why = g_strdup("the board asks to be switched off and on first (/tmp/needs-reboot: its image ran a "
                   "Protocol 2 design) — IonoSpotter never reboots it remotely");
  } else if (which == 0 && b->stock == SK_STOCK_NONE) {
    why = g_strdup_printf("the %s has no stock HPSDR receiver — only IonoSpotter's bitstream", b->name);
  } else if (which == 0 && !board(rp, "stock_app")) {
    why = g_strdup_printf("the board's own receiver (%s) is not on the card", b->stock_apps);
  } else if (which == 2 && !b->bit_fast) {
    why = g_strdup_printf("the %s has no fast variant of IonoSpotter's bitstream", b->name);
  } else if (which && !bit) {
    why = g_strdup_printf("this build carries no IonoSpotter bitstream for the %s (%s)", b->name,
                          which == 2 ? b->bit_fast : b->bit);
  } else if (b->id == SK_BOARD_122_16 && !board(rp, "stock_app")) {
    /* its start.sh falls back to Pavel's bitstream */
    why = g_strdup("Pavel Demin's sdr_receiver_hpsdr_122_88 is not on the card");
  }
  char *hwc = g_strdup(hw && *hw ? hw : "no hw_rev");
  char *name = g_strdup(b->name);
  g_mutex_unlock(&rp->mu);
  if (why) { g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "%s (board: %s, %s)", why, name, hwc); }
  g_free(hwc);
  g_free(name);
  const gboolean ok = why == NULL;
  g_free(why);
  return ok;
}

/* Another client streams from one of the IPs: no install or uninstall
 * without take_over (CLAUDE.md: never cut another client's stream on our
 * own). */
static gboolean others_stream(Job *j, GError **error) {
  SkimHdRp *rp = j->rp;
  if (j->take_over) { return FALSE; }
  GString *who = g_string_new(NULL);
  g_mutex_lock(&rp->mu);
  for (int k = 0; k < 2; k++) {
    if (rp->ip[k].state == IP_BUSY) {
      g_string_append_printf(who, "%s%s", who->len ? ", " : "", rp->ip[k].host);
    }
  }
  g_mutex_unlock(&rp->mu);
  const gboolean busy = who->len > 0;
  if (busy) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_BUSY,
                "another client streams from %s — confirm to cut it (it may reconnect on its own)",
                who->str);
  }
  g_string_free(who, TRUE);
  return busy;
}

/* start.sh run, then wait for what it starts: the agent, the board's own
 * receiver (stock_name; NULL = a board without one: nothing to wait for). */
/* The card's own start.sh run while mvl0 is there (the agent's, the same MAC).
 * Pavel Demin's 122.88 one first deletes it (his app's stop.sh) and adds it
 * anew, and deleting the macvlan can oops the board's kernel — every `ip`
 * after it in state D, his servers never started, until the board is switched
 * off (rp-f08908, 2026-12-02 and 2026-12-31). His files stay as they are: for
 * this one run an `ip` before the board's in PATH leaves mvl0 alone. At the
 * next boot there is no mvl0 and his start.sh makes it as ever. */
#define RP_IP "/tmp/ionospotter-rp.ip"
static const char sh_keep_mvl0[] =
    "i=$R" RP_IP "\n"
    "rm -rf $i\n"
    "if ip link show mvl0 >/dev/null 2>&1; then\n"
    "  real=$(command -v ip)\n"
    "  mkdir $i\n"
    "  cat > $i/ip <<EOF\n"
    "#! /bin/sh\n"
    "case \"\\$1 \\$2 \\$* \" in\n"
    "  'link del '*' mvl0 '*|'link delete '*' mvl0 '*|'link add '*' mvl0 '*) exit 0;;\n"
    "esac\n"
    "exec $real \"\\$@\"\n"
    "EOF\n"
    "  chmod 755 $i/ip\n"
    "  PATH=$i:$PATH\n"
    "fi\n";

static gboolean switch_and_wait(Job *j, gboolean expect_agent, const char *stock_name, GError **error) {
  SkimHdRp *rp = j->rp;
  set_step(rp, "starting %s", expect_agent ? "the agent" : stock_name ? stock_name : "the board's start.sh");
  /* RP_RAN: start.sh got to its end (put_back() must not run beside it) */
  char *script = g_strdup_printf("%s"
                                 "rm -f $R" RP_RAN "\n"
                                 "setsid sh -c \"$C/start.sh; rm -rf $R" RP_IP "; : > $R" RP_RAN "\" </dev/null >/dev/null 2>&1 &\n",
                                 expect_agent ? "" : sh_keep_mvl0);
  const gboolean run = ssh_script(rp, j->host, script, 20, NULL, error);
  g_free(script);
  if (!run) { return FALSE; }
  if (!expect_agent && !stock_name) {
    g_usleep(2 * G_USEC_PER_SEC);
    return probe(j, error);
  }
  /* 10 s from start.sh's end (the agent is its last line; a slow one is
   * waited for up to 40 s: it stops the servers, loads the FPGA) */
  int ran = 0;
  for (int t = 0; t < 80 && ran < 20; t++) {
    g_usleep(500 * 1000);
    if (g_cancellable_is_cancelled(rp->cancel)) { break; }
    char *out = NULL;
    GError *e = NULL;
    const char *check = expect_agent ? "$D/ionospotter-rp ctl --ctl $CTL version; [ ! -f $R" RP_RAN " ] || echo ran"
                                     : "pidof sdr-receiver-hpsdr >/dev/null && echo stock; [ ! -f $R" RP_RAN " ] || echo ran";
    gboolean ok = ssh_script(rp, j->host, check, 10, &out, &e);
    g_clear_error(&e);
    if (ok && out && strstr(out, "ran\n")) { ran++; }
    const gboolean up = ok && out && (expect_agent ? g_str_has_prefix(out, "ionospotter-rp ")
                                                   : g_str_has_prefix(out, "stock"));
    g_free(out);
    if (up) { return probe(j, error); }
  }
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "%s did not come up in 10 s%s",
              expect_agent ? "the agent" : stock_name,
              expect_agent ? "" : " — switch the board off and on (its start.sh runs again at boot), then Status");
  return FALSE;
}

/* What every start.sh of ours begins with, after its settings: what it finds
 * goes to the agent (its log, so the PC), and the checks — none of them
 * leaves a board without a receiver for something it cannot tell for sure:
 *   - another board's card (its Zynq or its clock another than at the
 *     install): a bitstream is for one part and its pins, so nothing is
 *     loaded and the agent only watches;
 *   - a bitstream whose SHA-256 is not the installed one's: the FPGA would
 *     refuse a damaged one and stay empty — the board's own receiver then.
 * The checks are Pavel OK2PMU's, from the start.sh of OK2PMU's own station;
 * what stops the start there, only speaks here (docs/REDPITAYA.md "What start.sh
 * checks"). */
static const char start_sh_checks[] =
    "notes=" RP_NOTES "\n"
    ": > $notes\n"
    "note() { echo \"$*\" >> $notes; }\n"
    "# is $1 the file with the SHA-256 $2 (not known: yes)\n"
    "good() { s=$(sha256sum $1 2>/dev/null | cut -c1-64); [ -z \"$s\" ] || [ -z \"$2\" ] || [ \"$s\" = \"$2\" ]; }\n"
    "# the bitstream $1 into the FPGA; which load since the board started\n"
    "load() {\n"
    "  n=$(cat /tmp/ionospotter-rp.loads 2>/dev/null)\n"
    "  n=$((${n:-0} + 1))\n"
    "  echo $n > /tmp/ionospotter-rp.loads\n"
    "  cat $1 > /dev/xdevcfg || note \"loading ${1##*/} into the FPGA failed\"\n"
    "  [ $n = 1 ] || note \"the FPGA was loaded $n times since the board started (${1##*/} last)\"\n"
    "}\n"
    "\n"
    "# the card in another board than it was set up on? Its Zynq, and its clock (122 or\n"
    "# 125, the EEPROM's hw_rev); what cannot be read says nothing\n"
    "other=\n"
    "zynq=$(cat /sys/devices/soc0/soc_id 2>/dev/null)\n"
    "hw=$(dd if=/sys/bus/i2c/devices/0-0050/eeprom bs=2048 skip=3 count=1 2>/dev/null | tr '\\000' '\\n' "
    "| sed -n 's/^hw_rev=//p' | head -n 1)\n"
    "clock() { c=${1#STEM_}; [ \"$c\" = \"$1\" ] || echo ${c%%-*}; }\n"
    "if [ -n \"$zynq\" ] && [ -n \"$was_zynq\" ] && [ \"$zynq\" != \"$was_zynq\" ]; then\n"
    "  other=\"its Zynq says $zynq, not $was_zynq\"\n"
    "elif [ -n \"$(clock \"$hw\")\" ] && [ -n \"$(clock \"$was_hw\")\" ] && [ \"$(clock \"$hw\")\" != \"$(clock \"$was_hw\")\" ]; then\n"
    "  other=\"it is a $hw, not a $was_hw\"\n"
    "fi\n"
    "good $apps_dir/ionospotter_rp/ionospotter-rp $sum_agent || note \"the agent on the card is not the one "
    "that was installed (SHA-256) — it runs all the same\"\n"
    "\n";

/* What every start.sh of ours ends with: the board's host keys and
 * IonoSpotter's key back from the card, keys alone when asked, the watchdog. */
static const char start_sh_keys[] =
    "# the board's SSH host keys, kept on the card at the install: the image makes new\n"
    "# ones at every boot, and IonoSpotter would no longer know its board\n"
    "sshd=\n"
    "if ls $apps_dir/ionospotter_rp/hostkeys/ssh_host_*_key >/dev/null 2>&1; then\n"
    "  if ! cmp -s $apps_dir/ionospotter_rp/hostkeys/ssh_host_ed25519_key /etc/ssh/ssh_host_ed25519_key; then\n"
    "    cp $apps_dir/ionospotter_rp/hostkeys/ssh_host_* /etc/ssh/ && chmod 600 /etc/ssh/ssh_host_*_key\n"
    "    sshd=1\n"
    "  fi\n"
    "fi\n"
    "\n"
    "# IonoSpotter's key, kept on the card (the board runs from RAM)\n"
    "if [ -f $apps_dir/ionospotter_rp/authorized_keys ]; then\n"
    "  mkdir -p /root/.ssh && chmod 700 /root/.ssh\n"
    "  cat $apps_dir/ionospotter_rp/authorized_keys /root/.ssh/authorized_keys 2>/dev/null | sort -u > /root/.ssh/ak.new\n"
    "  mv /root/.ssh/ak.new /root/.ssh/authorized_keys && chmod 600 /root/.ssh/authorized_keys\n"
    "fi\n"
    "\n"
    "# key_only=1: SSH takes keys alone, the root password lets nobody in — only while the\n"
    "# card holds a key, and only with a configuration sshd itself takes. The key lost? Put\n"
    "# the card into a PC, write key_only=0 above and start the board again.\n"
    "c=/etc/ssh/sshd_config\n"
    "if [ -f $c ]; then\n"
    "  sed '/^# ionospotter: keys only$/,/^# ionospotter: end$/d' $c > $c.new\n"
    "  if [ \"$key_only\" = 1 ] && grep -q '^ssh-' $apps_dir/ionospotter_rp/authorized_keys 2>/dev/null; then\n"
    "    { printf '%s\\n' '# ionospotter: keys only' 'PasswordAuthentication no' 'ChallengeResponseAuthentication no' "
    "'# ionospotter: end'; cat $c.new; } > $c.key && mv $c.key $c.new\n"
    "  fi\n"
    "  if cmp -s $c.new $c; then rm -f $c.new\n"
    "  elif /usr/sbin/sshd -t -f $c.new 2>/dev/null; then mv $c.new $c; chmod 644 $c; sshd=1\n"
    "  else rm -f $c.new; note 'sshd does not take keys only: its configuration is as it was'; fi\n"
    "fi\n"
    "[ -z \"$sshd\" ] || /etc/init.d/sshd restart > /dev/null 2>&1\n"
    "\n"
    "# the board's hardware watchdog, where it has one: the agent feeds it and a clean\n"
    "# stop disarms it (ionospotter-rp.c, \"the hardware watchdog\")\n"
    "wd=\n"
    "[ -e /dev/watchdog ] && wd=\"--watchdog 30\"\n"
    "\n";

/* What start.sh is made of. */
typedef struct {
  guint8         sel_a, sel_b;
  int            which;            /* 0 the board's own receiver, 1 IonoSpotter's bitstream, 2 its fast variant */
  const SkBoard *bd;
  const char    *stock_app, *backup;
  gboolean       second_ip;        /* mvl0: Protocol 1 for another program      */
  gboolean       key_only;
  const char    *hw, *zynq;        /* the board as the install found it         */
  const char    *sum_agent, *sum_bit;
} StartSh;

/* A word that is safe unquoted in a shell script ("" when it is not one). */
static char *sh_word(const char *w) {
  const gboolean ok = w && strspn(w, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == strlen(w);
  return g_strdup(ok ? w : "");
}

/* Has the board a second address to give (a choice at the install)? Only on
 * IonoSpotter's bitstream: SKRS needs eth0 alone; Pavel Demin's 16 receivers
 * are 8 an address. */
static gboolean two_ips(const SkBoard *bd, int which) {
  return which ? bd->slots >= 16 : bd->stock == SK_STOCK_P1_122;
}

/* The card's start.sh for the board bd. which: 0 the board's own receiver
 * (stock_app; the 122-16: Pavel's bitstream, the agent in place of his
 * servers — a 125-MHz board: its own start.sh, the agent watching only),
 * 1 IonoSpotter's own bitstream, 2 its fast variant. */
static char *start_sh(const StartSh *p) {
  const SkBoard *bd = p->bd;
  const int which = p->which;
  const char *stock_app = p->stock_app, *own = which == 2 ? bd->bit_fast : bd->bit;
  if (!stock_app && bd->stock == SK_STOCK_P1_122) { stock_app = "sdr_receiver_hpsdr_122_88"; }
  char *stock_bit = stock_app ? g_strdup_printf("$apps_dir/%s/%s.bit", stock_app, stock_app) : NULL;
  char *what = which ? g_strdup_printf("IonoSpotter's own bitstream%s (%.*s)", which == 2 ? ", fast variant" : "",
                                       (int)(strlen(own) - 4), own)
                     : g_strdup_printf("%s%s%s", skim_hd_rp_board_stock_name(bd), stock_app ? ", " : "",
                                       stock_app ? stock_app : "");
  char *hw = sh_word(p->hw), *zynq = sh_word(p->zynq);
  const gboolean both = two_ips(bd, which) && (p->second_ip || !which);
  GString *o = g_string_new(NULL);
  g_string_append_printf(o,
                         "#! /bin/sh\n"
                         "# " RP_TAG ": IonoSpotter's agent on the %s, with\n"
                         "# %s. The card's own start.sh is %s\n"
                         "# beside this one; IonoSpotter's Uninstall puts it back.\n"
                         "\n"
                         "# the inputs of eth0's and mvl0's receivers (bit r set = receiver r on IN2)\n"
                         "sel=0x%02x,0x%02x\n",
                         bd->name, what, p->backup, p->sel_a, p->sel_b);
  if (two_ips(bd, which) && which) {
    g_string_append_printf(o,
                           "# mvl0, the board's second address, for another program's Protocol 1: 1 made, 0 not\n"
                           "second_ip=%d\n", both);
  }
  g_string_append_printf(o,
                         "# SSH: 1 = keys alone, 0 = the root password too\n"
                         "key_only=%d\n"
                         "# the board this card was set up on, and the SHA-256 of what was put on it\n"
                         "was_hw=%s\n"
                         "was_zynq=%s\n"
                         "sum_agent=%s\n"
                         "sum_bit=%s\n"
                         "\n"
                         "apps_dir=/media/mmcblk0p1/apps\n"
                         "\n",
                         p->key_only, hw, zynq, p->sum_agent ? p->sum_agent : "", which && p->sum_bit ? p->sum_bit : "");
  g_string_append(o,
                         /* every app's stop.sh as the card's own apps/stop.sh runs them,
                          * but never their `ip link del mvl0` (Pavel Demin's 122.88 one
                          * has it): deleting the macvlan oopsed the board's kernel
                          * (5.4.49-xilinx, NULL in neigh_sysctl_unregister, rtnl held —
                          * every `ip` after it in state D, the agent never started; a
                          * reinstall on rp-f08908, 2026-12-14). mvl0 is kept as it is. */
                         "# the other programs stopped: every app's stop.sh, but never its\n"
                         "# `ip link del mvl0` — deleting the macvlan can oops this kernel\n"
                         "for s in $apps_dir/*/stop.sh; do\n"
                         "  grep -v 'link del.*mvl0' $s | sh &\n"
                         "done\n"
                         "wait\n"
                         "# the agent gone (its DMA stopped) before the FPGA is loaded anew\n"
                         "[ -x $apps_dir/ionospotter_rp/stop.sh ] && $apps_dir/ionospotter_rp/stop.sh\n"
                         "\n");
  g_string_append(o, start_sh_checks);
  static const char other_board[] =
      "if [ -n \"$other\" ]; then\n"
      "  note \"this card was set up on another board ($other): nothing loaded, the agent only watches — "
      "install again from IonoSpotter\"\n"
      "  fpga=\"--fpga none\"\n";
  if (bd->stock == SK_STOCK_P1_122) {
    /* the 122.88: the agent serves Protocol 1, whatever is loaded */
    g_string_append_printf(o,
                           "# the bitstream (IonoSpotter's own: docs/FPGA.md — Pavel Demin's if it is missing or damaged)\n"
                           "bit=%s%s\n", which ? "$apps_dir/ionospotter_rp/" : "", which ? own : stock_bit);
    if (which) {
      g_string_append_printf(o,
                             "if [ -f $bit ] && ! good $bit $sum_bit; then\n"
                             "  note \"${bit##*/} on the card is damaged (SHA-256): Pavel Demin's bitstream in its place\"\n"
                             "  bit=%s\n"
                             "fi\n", stock_bit);
    }
    g_string_append_printf(o,
                           "[ -f $bit ] || bit=%s\n"
                           "[ -f $bit ] || bit=$(ls $apps_dir/%s/*.bit 2>/dev/null | head -n 1)\n"
                           "%s"
                           "elif [ -e /tmp/needs-reboot ]; then\n"
                           "  note '/tmp/needs-reboot: nothing loaded, the agent only watches — switch the board off and on'\n"
                           "  fpga=\"--fpga none\"\n"
                           "else\n"
                           "  load $bit\n"
                           "  fpga=\n"
                           "fi\n",
                           stock_bit, stock_app, other_board);
    g_string_append(o, both ? "bind=eth0,mvl0\n\n" : "bind=eth0\n\n");
  } else {
    /* a 125-MHz board: IonoSpotter's bitstream, or the board's own
     * receiver with its own server and the agent watching (--fpga none) */
    GString *stock = g_string_new(NULL);
    if (stock_app) { g_string_append_printf(stock, "  sh $apps_dir/%s/start.sh\n", stock_app); }
    else { g_string_append(stock, "  : # no receiver of its own: the agent watches only\n"); }
    if (which) {
      g_string_append_printf(o,
                             "# the bitstream (IonoSpotter's own: docs/FPGA.md — the board's own receiver if it is\n"
                             "# missing or damaged, or while the board asks for a power cycle: BOARDS.md \"fventuri's reboot guard\")\n"
                             "bit=$apps_dir/ionospotter_rp/%s\n"
                             "%s"
                             "elif [ ! -e /tmp/needs-reboot ] && [ -f $bit ] && good $bit $sum_bit; then\n"
                             "  load $bit\n"
                             "  fpga=\n"
                             "else\n"
                             "  note \"${bit##*/} not loaded (missing, damaged, or /tmp/needs-reboot): the board's own receiver\"\n"
                             "%s"
                             "  fpga=\"--fpga none\"\n"
                             "fi\n",
                             own, other_board, stock->str);
    } else {
      g_string_append_printf(o,
                             "# the board's own receiver streams with its own server; the agent watches\n"
                             "%s"
                             "else\n"
                             "%s"
                             "  fpga=\"--fpga none\"\n"
                             "fi\n",
                             other_board, stock->str);
    }
    g_string_free(stock, TRUE);
    /* 8 slots (the Zynq-7010): Protocol 1 on eth0 alone, no mvl0 */
    g_string_append(o, both ? "bind=eth0,mvl0\n\n" : "bind=eth0\n\n");
  }
  if (both) {
    g_string_append(o,
                    /* made once a boot: a second `ip link add` on top of the old one
                     * hung in state D (2026-12-02), deleting it first oopsed (12-14) */
                    "# mvl0, IP B: made once a boot, an existing one kept\n"
                    "if ! ip link show mvl0 >/dev/null 2>&1; then\n"
                    "  address=`awk -F : '$5=\"FF\"' OFS=: /sys/class/net/eth0/address`\n"
                    "  ip link add mvl0 link eth0 address $address type macvlan mode passthru\n"
                    "fi\n"
                    "echo 1 > /proc/sys/net/ipv4/conf/all/arp_filter\n"
                    "echo 2 > /proc/sys/net/ipv4/conf/all/rp_filter\n"
                    "\n");
  }
  g_string_append(o, start_sh_keys);
  g_string_append(o, "$apps_dir/ionospotter_rp/ionospotter-rp serve --bind $bind $fpga --sel $sel $wd "
                     "> /var/log/ionospotter-rp.log 2>&1 &\n");
  char *sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)o->str, o->len);
  g_string_append_printf(o, RP_SUM "%s\n", sum);
  g_free(sum);
  g_free(hw);
  g_free(zynq);
  g_free(stock_bit);
  g_free(what);
  return g_string_free(o, FALSE);
}

/* A file to the board's /tmp, checked by its sha256 on arrival (*sum_out). */
static gboolean copy_checked(SkimHdRp *rp, const char *host, const char *path, const char *tmpname,
                             const char *what, char **sum_out, GError **error) {
  char *bin = NULL;
  gsize len = 0;
  if (!g_file_get_contents(path, &bin, &len, error)) { return FALSE; }
  char *sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)bin, len);
  GBytes *in = g_bytes_new_take(bin, len);
  char *out = NULL;
  char *tmp = g_strdup_printf("%s/tmp/%s", rp->root, tmpname);
  char *tq = sq(tmp);
  char *cmd = g_strdup_printf("cat > %s && sha256sum %s", tq, tq);
  gboolean ok = ssh_run(rp, host, cmd, in, 120, &out, error);
  g_free(cmd);
  g_free(tq);
  g_free(tmp);
  g_bytes_unref(in);
  if (ok && (!out || !g_str_has_prefix(out, sum))) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s arrived damaged (sha256)", what);
    ok = FALSE;
  }
  g_free(out);
  *sum_out = sum;
  return ok;
}

static void jraw(const char *p, const char *end, const char *key, char *out, gsize room);

/* "ionospotter-rp 0.13" → 13, a major a thousand; −1 = no such word. */
static int agent_no(const char *v) {
  unsigned a, b;
  if (!v || sscanf(v, "ionospotter-rp %u.%u", &a, &b) != 2) { return -1; }
  return (int)(a * 1000 + b);
}
#define AGENT_NO (SK_AGENT_MAJOR * 1000 + SK_AGENT_MINOR)

/* An update by itself, right after the probe: is it still due, and may it be
 * done with nobody there to ask? *skip: there is nothing to do. */
static gboolean may_update(Job *j, gboolean *skip, GError **error) {
  SkimHdRp *rp = j->rp;
  g_mutex_lock(&rp->mu);
  const int has = board(rp, "installed") ? agent_no(board(rp, "agent")) : -1;
  const char *whose = board(rp, "start_sh"), *guard = board(rp, "boot_guard");
  char *why = NULL;
  *skip = has < 0 || has >= AGENT_NO;
  if (guard && *guard) {
    why = g_strdup_printf("%s on the board checks start.sh by its SHA-256", guard);
  } else if (g_strcmp0(whose, "ours") != 0 && g_strcmp0(whose, "old") != 0) {
    why = g_strdup("the card's start.sh is not as IonoSpotter wrote it");
  }
  g_mutex_unlock(&rp->mu);
  if (*skip || !why) {
    g_free(why);
    return TRUE;
  }
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s — Install updates the agent, by your word", why);
  g_free(why);
  return FALSE;
}

/* What the install put on the board does not run: the files it replaced back
 * from the card's prev/, and that start.sh run. The error says how it ended. */
static void put_back(Job *j, GError **error) {
  SkimHdRp *rp = j->rp;
  set_step(rp, "it does not run — putting the agent before it back");
  char *out = NULL;
  GError *e = NULL;
  const gboolean ok = ssh_script(rp, j->host,
      "set -e\n"
      "[ -f $D/prev/ionospotter-rp ] && [ -f $D/prev/start.sh ] || { echo none; exit 0; }\n"
      "ro() { mount -o remount,ro $C 2>/dev/null || true; }\n"
      "mount -o remount,rw $C\n"
      "trap ro EXIT\n"
      "for f in $D/prev/*; do\n"
      "  n=${f##*/}; d=$D; if [ $n = start.sh ]; then d=$C; fi\n"
      "  cp $f $d/$n.new\n"
      "  chmod 755 $d/$n.new 2>/dev/null || true\n"
      "  mv $d/$n.new $d/$n\n"
      "done\n"
      "sync\n"
      /* never two start.sh at once: both would load the FPGA */
      "i=0; while [ ! -f $R" RP_RAN " ] && [ $i -lt 20 ]; do sleep 1; i=$((i + 1)); done\n"
      "if [ -f $R" RP_RAN " ]; then echo ended; else echo hangs; fi\n",
      60, &out, &e);
  const gboolean none = ok && out && strstr(out, "none"), ended = ok && out && strstr(out, "ended");
  char *how;
  if (none) {
    how = g_strdup("nothing of IonoSpotter's was there before it");
  } else if (!ok) {
    how = g_strdup_printf("the one before it could not be put back (%s)", e ? e->message : "?");
  } else if (!ended) {
    how = g_strdup("its start.sh still runs; the one before it is back on the card — switch the board off and on");
  } else {
    g_clear_error(&e);
    how = switch_and_wait(j, TRUE, NULL, &e)
              ? g_strdup("the one before it is back and runs")
              : g_strdup_printf("the one before it is back on the card, but: %s", e ? e->message : "?");
  }
  g_clear_error(&e);
  char *why = g_strdup(error && *error ? (*error)->message : "it does not run");
  g_clear_error(error);
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s (%s)", why, how);
  g_free(why);
  g_free(how);
  g_free(out);
}

/* The new agent answers: is it this build's, and on the bitstream asked for? */
static gboolean runs_right(Job *j, gboolean own_bit, GError **error) {
  SkimHdRp *rp = j->rp;
  g_mutex_lock(&rp->mu);
  char *v = g_strdup(board(rp, "agent"));
  g_mutex_unlock(&rp->mu);
  gboolean ok = agent_no(v) == AGENT_NO;
  if (!ok) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the board still runs %s, not %d.%d", v && *v ? v : "no agent",
                SK_AGENT_MAJOR, SK_AGENT_MINOR);
  } else if (own_bit) {
    char *st = NULL;
    if (ssh_script(rp, j->host, "$D/ionospotter-rp ctl --ctl $CTL status", 15, &st, NULL) && st && *st &&
        !strstr(st, "\"fpga\":{")) {
      char notes[400];
      jraw(st, st + strlen(st), "start_notes", notes, sizeof(notes));
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the agent runs, but not on IonoSpotter's bitstream%s%s",
                  notes[0] ? ": " : "", notes);
      ok = FALSE;
    }
    g_free(st);
  }
  g_free(v);
  return ok;
}

static gboolean job_install(Job *j, GError **error) {
  SkimHdRp *rp = j->rp;
  if (!rp->agent) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                "this build carries no Red Pitaya agent (ionospotter-rp-armhf)");
    return FALSE;
  }
  if (!probe(j, error)) { return FALSE; }
  if (j->update) {
    gboolean skip = FALSE;
    if (!may_update(j, &skip, error)) { return FALSE; }
    if (skip) { return TRUE; }
  }
  if (!j->sel_given) {
    /* a reinstall keeps the inputs the card's start.sh has */
    unsigned a = 0, b = 0;
    g_mutex_lock(&rp->mu);
    const char *sel = board(rp, "sel");
    if (sel && sscanf(sel, "%x,%x", &a, &b) == 2) {
      j->sel_a = (guint8)a;
      j->sel_b = (guint8)b;
    }
    g_mutex_unlock(&rp->mu);
  }

  /* which bitstream: asked, or what the card's start.sh loads now
   * (0 the board's own receiver's, 1 IonoSpotter's own, 2 its fast
   * variant); a board without a receiver of its own takes IonoSpotter's */
  g_mutex_lock(&rp->mu);
  const SkBoard *bd = found_board(rp);
  const char *had = board(rp, "fpga");
  const int had_which = !had ? (bd->stock == SK_STOCK_NONE ? 1 : 0) : !strcmp(had, "ionospotter-fast") ? 2 : 1;
  char *stock_app = g_strdup(board(rp, "stock_app"));
  const char *bk = board(rp, "backup");
  /* the backup of the card's own start.sh: start.sh.pavel on the 122-16
   * (as since 2026-11-25), start.sh.stock on the others */
  char *backup = g_strdup(bk ? bk : bd->id == SK_BOARD_122_16 ? "start.sh.pavel" : "start.sh.stock");
  g_mutex_unlock(&rp->mu);
  const int which = j->fpga == 1 ? 1 : j->fpga == 3 ? 2 : j->fpga == 2 ? 0 : had_which;
  /* the second address and SSH by key alone: asked, or as the card has them */
  g_mutex_lock(&rp->mu);
  const char *second = board(rp, "second_ip"), *keyed = board(rp, "key_only");
  const gboolean second_ip = j->second_ip ? j->second_ip == 1 : g_strcmp0(second, "0") != 0;
  const gboolean key_only = j->key_only ? j->key_only == 1 : g_strcmp0(keyed, "1") == 0;
  char *hw = g_strdup(board(rp, "hw")), *zynq = g_strdup(board(rp, "socid"));
  g_mutex_unlock(&rp->mu);
  char *sum_agent = NULL, *sum_bit = NULL;
  if (!supported(rp, which, error) || others_stream(j, error) || !start_sh_goes(j, error)) {
    g_free(stock_app);
    g_free(backup);
    g_free(hw);
    g_free(zynq);
    return FALSE;
  }
  const char *bit = which ? rp->bits[bd->id][which == 2] : NULL;
  const char *bit_name = which == 2 ? bd->bit_fast : bd->bit;
  set_step(rp, "copying the agent");
  gboolean ok = copy_checked(rp, j->host, rp->agent, "ionospotter-rp.new", "the agent", &sum_agent, error);
  if (ok && which) {
    set_step(rp, which == 2 ? "copying IonoSpotter's own bitstream (fast variant)"
                            : "copying IonoSpotter's own bitstream");
    char *tmpname = g_strdup_printf("%s.new", bit_name);
    ok = copy_checked(rp, j->host, bit, tmpname, "the bitstream", &sum_bit, error);
    g_free(tmpname);
  }
  if (!ok) {
    g_free(stock_app);
    g_free(backup);
    g_free(hw);
    g_free(zynq);
    g_free(sum_agent);
    g_free(sum_bit);
    return FALSE;
  }

  set_step(rp, "writing the card");
  const StartSh plan = { .sel_a = j->sel_a, .sel_b = j->sel_b, .which = which, .bd = bd, .stock_app = stock_app,
                         .backup = backup, .second_ip = second_ip, .key_only = key_only, .hw = hw, .zynq = zynq,
                         .sum_agent = sum_agent, .sum_bit = sum_bit };
  char *ss = start_sh(&plan);
  g_free(hw);
  g_free(zynq);
  g_free(sum_agent);
  g_free(sum_bit);
  char *pub = read_pub(rp);
  char **kp = pub && g_str_has_prefix(pub, "ssh-ed25519 ") && !strchr(pub, '\'')
                  ? g_strsplit(pub, " ", 3) : NULL;
  const char *body = kp && kp[1] ? kp[1] : NULL;
  char *script = g_strdup_printf(
      "%s"
      "set -e\n"
      "ro() { mount -o remount,ro $C 2>/dev/null || true; }\n"
      "mount -o remount,rw $C\n"
      "trap ro EXIT\n"
      "mkdir -p $D\n"
      /* what runs now, whole, for put_back(); a card without the room for it
       * installs as before, but not by itself */
      "rm -rf $D/prev\n"
      "if [ -f $D/ionospotter-rp ]; then\n"
      "  b=$(sed -n 's/^bit=.*\\(ionospotter_rp_[a-z0-9_]*\\.bit\\)$/\\1/p' $C/start.sh | head -n 1)\n"
      "  { mkdir $D/prev && cp $D/ionospotter-rp $C/start.sh $D/prev/ &&\n"
      "    { [ -z \"$b\" ] || [ ! -f $D/$b ] || cp $D/$b $D/prev/; }; } || { rm -rf $D/prev; [ %d = 0 ]; }\n"
      "fi\n"
      "for t in $R/tmp/ionospotter_rp_*.bit.new; do\n"
      "  [ -f \"$t\" ] || continue\n"
      "  b=${t##*/}; b=${b%%.new}\n"
      "  cp \"$t\" $D/$b.new\n"
      "  mv $D/$b.new $D/$b\n"
      "  rm -f \"$t\"\n"
      "done\n"
      "cp $R/tmp/ionospotter-rp.new $D/ionospotter-rp.new\n"
      "chmod 755 $D/ionospotter-rp.new 2>/dev/null || true\n"
      "mv $D/ionospotter-rp.new $D/ionospotter-rp\n"
      /* the agent gone before start.sh loads the FPGA anew: a SIGTERM makes it
       * stop the DMA (control word 0), a killall does not wait for that */
      "printf '#! /bin/sh\\nkillall ionospotter-rp 2>/dev/null\\n"
      "for i in 1 2 3 4 5; do pidof ionospotter-rp >/dev/null || break; sleep 1; done\\nexit 0\\n' > $D/stop.sh\n"
      "chmod 755 $D/stop.sh 2>/dev/null || true\n"
      /* the decoder's keys onto the card: this decoder's own by its body
       * (a key made before the rename says skimmer-for-linux@…), any other
       * IonoSpotter's by its tag, and what the card held — never emptied */
      "{ cat $D/authorized_keys 2>/dev/null; grep -F -e " RP_TAG " -e skimmer-for-linux%s%s%s "
      "$R/root/.ssh/authorized_keys 2>/dev/null; } | sort -u > $D/authorized_keys.new || true\n"
      "mv $D/authorized_keys.new $D/authorized_keys\n"
      "mkdir -p $D/hostkeys && cp $R/etc/ssh/ssh_host_*_key $R/etc/ssh/ssh_host_*_key.pub $D/hostkeys/ 2>/dev/null || true\n"
      "if [ ! -f $C/start.sh.pavel ] && [ ! -f $C/start.sh.stock ] && ! grep -q " RP_TAG " $C/start.sh; then\n"
      "  cp $C/start.sh $C/%s\n"
      "fi\n"
      "keep_start\n"
      "cat > $C/start.sh.new <<'SKIMMER_EOF'\n%sSKIMMER_EOF\n"
      "chmod 755 $C/start.sh.new 2>/dev/null || true\n"
      "mv $C/start.sh.new $C/start.sh\n"
      "sync\n"
      "rm -f $R/tmp/ionospotter-rp.new\n"
      "echo written\n",
      sh_whose, j->update ? 1 : 0, body ? " -e '" : "", body ? body : "", body ? "'" : "", backup, ss);
  g_free(ss);
  g_strfreev(kp);
  g_free(pub);
  g_free(stock_app);
  g_free(backup);
  ok = ssh_script(rp, j->host, script, 60, NULL, error);
  g_free(script);
  if (!ok) { return FALSE; }
  j->wrote = TRUE;
  if (switch_and_wait(j, TRUE, NULL, error) && runs_right(j, which != 0, error)) { return TRUE; }
  if (!g_cancellable_is_cancelled(rp->cancel)) { put_back(j, error); }
  return FALSE;
}

/* --- the update by itself ([rp] auto_update) --------------------------------- */

/* The agent an update ended badly with: it is not tried again by itself (the
 * next one is; Install always). */
static char *upd_failed_path(SkimHdRp *rp) { return g_build_filename(rp->dir, "update-failed", NULL); }

gboolean skim_hd_rp_update_due(SkimHdRp *rp) {
  g_mutex_lock(&rp->mu);
  const int has = board(rp, "installed") ? agent_no(board(rp, "agent")) : -1;
  g_mutex_unlock(&rp->mu);
  if (!rp->agent || has < 0 || has >= AGENT_NO) { return FALSE; }
  char *p = upd_failed_path(rp), *t = NULL;
  g_file_get_contents(p, &t, NULL, NULL);
  const gboolean due = !t || atoi(t) != AGENT_NO;
  g_free(t);
  g_free(p);
  return due;
}

/* How one ended (under rp->mu): the page's word, the log's, and one that
 * changed the card and failed is remembered. A refusal waits. */
static void upd_ended(Job *j, const GError *e) {
  SkimHdRp *rp = j->rp;
  const char *to = G_STRINGIFY(SK_AGENT_MAJOR) "." G_STRINGIFY(SK_AGENT_MINOR);
  char *p = upd_failed_path(rp);
  if (j->ok) {
    unlink(p);
  } else if (j->wrote) {
    char *t = g_strdup_printf("%d\n", AGENT_NO);
    g_file_set_contents(p, t, -1, NULL);
    g_free(t);
  }
  g_free(p);
  rp->upd_state = !j->ok ? j->wrote ? "failed" : "waiting" : j->wrote ? "done" : NULL;   /* NULL: not due any more */
  g_free(rp->upd_why);
  rp->upd_why = j->ok ? NULL : g_strdup(e ? e->message : "?");
  if (j->ok && j->wrote) {
    g_message("redpitaya: the agent updated by itself, %s → %s", rp->upd_from, to);
  } else if (j->wrote) {
    g_warning("redpitaya: the agent's update %s → %s failed and is not tried again by itself: %s", rp->upd_from, to,
              rp->upd_why);
  } else if (!j->ok) {
    g_message("redpitaya: the agent's update %s → %s waits: %s", rp->upd_from, to, rp->upd_why);
  }
}

static gboolean job_uninstall(Job *j, GError **error) {
  SkimHdRp *rp = j->rp;
  if (!probe(j, error)) { return FALSE; }
  g_mutex_lock(&rp->mu);
  char *backup = g_strdup(board(rp, "backup"));
  const SkBoard *bd = found_board(rp);
  const gboolean reboot = board(rp, "needs_reboot") != NULL;
  g_mutex_unlock(&rp->mu);
  if (!backup) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                "no start.sh.pavel or start.sh.stock on the card — nothing to put back");
    return FALSE;
  }
  if (reboot) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                "the board asks to be switched off and on first (/tmp/needs-reboot) — IonoSpotter "
                "never reboots it remotely");
    g_free(backup);
    return FALSE;
  }
  if (others_stream(j, error) || !start_sh_goes(j, error)) {
    g_free(backup);
    return FALSE;
  }
  set_step(rp, "putting the card's own start.sh back (%s)", backup);
  char *script = g_strdup_printf(
      "%s"
      "set -e\n"
      "ro() { mount -o remount,ro $C 2>/dev/null || true; }\n"
      "mount -o remount,rw $C\n"
      "trap ro EXIT\n"
      "keep_start\n"
      "cp $C/%s $C/start.sh.new\n"
      "mv $C/start.sh.new $C/start.sh\n"
      "rm -f $C/%s\n"
      "killall ionospotter-rp 2>/dev/null || true\n"
      /* gone before Pavel Demin's start.sh reloads the FPGA and makes mvl0
       * at once (a killall does not wait) */
      "for i in 1 2 3 4 5; do pidof ionospotter-rp >/dev/null || break; sleep 1; done\n"
      "if pidof ionospotter-rp >/dev/null; then killall -9 ionospotter-rp 2>/dev/null || true; sleep 1; fi\n"
      "rm -rf $D\n"
      "sync\n"
      /* SSH by keys alone was start.sh's doing: the password works again */
      "c=$R/etc/ssh/sshd_config\n"
      "if grep -q '^# " RP_TAG ": keys only$' $c 2>/dev/null; then\n"
      "  sed '/^# " RP_TAG ": keys only$/,/^# " RP_TAG ": end$/d' $c > $c.new && mv $c.new $c && chmod 644 $c\n"
      "  $R/etc/init.d/sshd restart >/dev/null 2>&1 || true\n"
      "fi\n"
      /* mvl0 stays: switch_and_wait() runs his start.sh around it */
      /* what the card's own start.sh starts: not always an HPSDR receiver —
       * Dan's TRX-duo image starts fventuri's FT8 transceiver (2026-12-14),
       * and waiting for a receiver that never comes said "switch it off" */
      "if grep -v '^[[:space:]]*#' $C/start.sh | grep -q sdr_receiver_hpsdr; then echo hpsdr; else echo other; fi\n",
      sh_whose, backup, backup);
  g_free(backup);
  char *out = NULL;
  const gboolean ok = ssh_script(rp, j->host, script, 60, &out, error);
  g_free(script);
  const gboolean hpsdr = out && strstr(out, "hpsdr") != NULL;
  g_free(out);
  return ok && switch_and_wait(j, FALSE,
                               bd->stock == SK_STOCK_NONE || !hpsdr ? NULL : skim_hd_rp_board_stock_name(bd),
                               error);
}

static gboolean job_sel(Job *j, GError **error) {
  SkimHdRp *rp = j->rp;
  set_step(rp, "setting the inputs");
  char *script = g_strdup_printf(
      "%s"
      "set -e\n"
      "$D/ionospotter-rp ctl --ctl $CTL sel a 0x%02x\n"
      /* one address: there is no B to set (its mask stays in start.sh) */
      "[ \"$(sed -n 's/^second_ip=//p' $C/start.sh | head -n 1)\" = 0 ] || $D/ionospotter-rp ctl --ctl $CTL sel b 0x%02x\n"
      "if [ %d = 1 ]; then\n"
      "  g=$(boot_guard)\n"
      "  if [ -n \"$g\" ]; then echo \"guard=$g\"; exit 0; fi\n"
      "  ro() { mount -o remount,ro $C 2>/dev/null || true; }\n"
      "  mount -o remount,rw $C\n"
      "  trap ro EXIT\n"
      "  w=$(whose)\n"
      "  sed 's/^sel=.*/sel=0x%02x,0x%02x/' $C/start.sh > $C/start.sh.new\n"
      /* ours stays ours: its sum anew (one changed by hand stays that) */
      "  if [ \"$w\" = ours ]; then\n"
      "    sed '/^" RP_SUM "/d' $C/start.sh.new > $C/start.sh.sum\n"
      "    echo \"" RP_SUM "$(sha256sum < $C/start.sh.sum | cut -c1-64)\" >> $C/start.sh.sum\n"
      "    mv $C/start.sh.sum $C/start.sh.new\n"
      "  fi\n"
      "  mv $C/start.sh.new $C/start.sh\n"
      "  sync\n"
      "fi\n",
      sh_whose, j->sel_a, j->sel_b, j->persist ? 1 : 0, j->sel_a, j->sel_b);
  char *out = NULL;
  gboolean ok = ssh_script(rp, j->host, script, 30, &out, error);
  g_free(script);
  const char *g = ok && out ? strstr(out, "guard=") : NULL;
  if (g) {
    char *file = g_strndup(g + 6, strcspn(g + 6, "\n"));
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                "the inputs are set until the board's next start, not kept: %s on the board checks start.sh "
                "by its SHA-256, so start.sh was not changed", file);
    g_free(file);
    probe(j, NULL);
    ok = FALSE;
  }
  g_free(out);
  return ok && probe(j, error);
}

/* A counter's growth since the status before into *acc (the first status:
 * 0, nothing known to have grown); a total smaller than the one before is
 * an agent started anew, which counts from zero. NaN cur: nothing. */
static void add_delta(double *acc, double cur, double *prev) {
  if (isnan(cur)) { return; }
  const double d = isnan(*prev) ? 0 : cur >= *prev ? cur - *prev : cur;
  *acc = (isnan(*acc) ? 0 : *acc) + d;
  *prev = cur;
}

/* "ionospotter-rp 0.13" and later sends its log (`ctl log`). */
static gboolean agent_logs(SkimHdRp *rp) {
  g_mutex_lock(&rp->mu);
  const char *ag = board(rp, "agent");
  int a = 0, b = 0;
  const gboolean ok = ag && sscanf(ag, "ionospotter-rp %d.%d", &a, &b) == 2 && (a > 0 || b >= 13);
  g_mutex_unlock(&rp->mu);
  return ok;
}

static gboolean job_status(Job *j, GError **error) {
  SkimHdRp *rp = j->rp;
  char *out = NULL;
  /* its log first, in the same ssh: where to send it, and what is here already */
  char *ask = NULL;
  if (rp->log && agent_logs(rp)) {
    char to[16];
    g_mutex_lock(&rp->mu);
    g_strlcpy(to, rp->ip[0].host, sizeof(to));
    g_mutex_unlock(&rp->mu);
    ask = skim_hd_rp_log_ask(rp->log, to[0] ? to : j->host);
  }
  char *script = g_strdup_printf("%s%s%s$D/ionospotter-rp ctl --ctl $CTL status",
                                 ask ? "$D/ionospotter-rp ctl --ctl $CTL " : "", ask ? ask : "",
                                 ask ? " >/dev/null 2>&1\n" : "");
  g_free(ask);
  const gboolean got = ssh_script(rp, j->host, script, 15, &out, error);
  g_free(script);
  if (!got) { return FALSE; }
  g_strstrip(out);
  if (out[0] != '{') {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "the agent's status is not JSON");
    g_free(out);
    return FALSE;
  }
  /* the readings: "fpga_c":X|null, "load":[1m,…], each inst's "tx_bytes" */
  SkimHdRpReadings rd = { NAN, NAN, { NAN, NAN } };
  const char *p = strstr(out, "\"fpga_c\":");
  if (p && p[9] != 'n') { rd.fpga_c = g_ascii_strtod(p + 9, NULL); }
  p = strstr(out, "\"load\":[");
  if (p) { rd.load1 = g_ascii_strtod(p + 8, NULL); }
  double tx[2] = { NAN, NAN };
  p = out;
  for (int k = 0; k < 2 && (p = strstr(p, "\"tx_bytes\":")); k++) {
    p += 11;
    if (*p != 'n' && *p != '-') { tx[k] = g_ascii_strtod(p, NULL); }
  }
  /* the counters: every instance's FIFO overflows and the bitstream's ring
   * overruns (one total), each input's clipped windows; the ADC's peaks */
  double ovf = NAN, clip[2] = { NAN, NAN }, peak[2] = { NAN, NAN };
  for (p = out; (p = strstr(p, "\"overflows\":")); ) {
    p += 12;
    if (g_ascii_isdigit(*p)) { ovf = (isnan(ovf) ? 0 : ovf) + g_ascii_strtod(p, NULL); }
  }
  if ((p = strstr(out, "\"overruns\":")) && g_ascii_isdigit(p[11])) {
    ovf = (isnan(ovf) ? 0 : ovf) + g_ascii_strtod(p + 11, NULL);
  }
  /* each instance's packets, in the status's order (IP A, IP B) */
  double pkt[2] = { NAN, NAN };
  p = out;
  for (int k = 0; k < 2 && (p = strstr(p, "\"packets\":")); k++) {
    p += 10;
    if (g_ascii_isdigit(*p)) { pkt[k] = g_ascii_strtod(p, NULL); }
  }
  for (int k = 0; k < 2; k++) {
    char key[16];
    g_snprintf(key, sizeof(key), "\"peak_in%d\":", k + 1);
    if ((p = strstr(out, key)) && g_ascii_isdigit(p[strlen(key)])) {
      const double v = g_ascii_strtod(p + strlen(key), NULL);   /* 0: no window read yet */
      if (v > 0) { peak[k] = 20 * log10(MIN(v, 32768) / 32768); }
    }
    g_snprintf(key, sizeof(key), "\"clip_n%d\":", k + 1);
    if ((p = strstr(out, key)) && g_ascii_isdigit(p[strlen(key)])) { clip[k] = g_ascii_strtod(p + strlen(key), NULL); }
  }
  /* the board's uptime: smaller than the status before = it restarted
   * (Dan, 2026-12-02: "proč se RP resetuje a jak to zobrazovat v grafu") */
  double up = NAN;
  if ((p = strstr(out, "\"uptime_s\":")) && g_ascii_isdigit(p[11])) { up = g_ascii_strtod(p + 11, NULL); }
  const gint64 now = g_get_monotonic_time();
  g_mutex_lock(&rp->mu);
  if (!isnan(up)) {
    if (isnan(rp->acc.boots)) { rp->acc.boots = 0; }
    if (!isnan(rp->uptime_prev) && up + 5 < rp->uptime_prev) {
      rp->acc.boots += 1;
      g_message("redpitaya: the board restarted (up %.0f s, was %.0f s)", up, rp->uptime_prev);
    }
    rp->uptime_prev = up;
  }
  add_delta(&rp->acc.overflows, ovf, &rp->ovf_prev);
  for (int k = 0; k < 2; k++) { add_delta(&rp->acc.packets, pkt[k], &rp->pkt_prev[k]); }
  for (int k = 0; k < 2; k++) {
    add_delta(&rp->acc.clips[k], clip[k], &rp->clip_prev[k]);
    if (!isnan(peak[k]) && !(rp->acc.peak_db[k] >= peak[k])) { rp->acc.peak_db[k] = peak[k]; }
  }
  const double dt = (now - rp->tx_prev_t) / 1e6;
  double d[2] = { NAN, NAN };
  for (int k = 0; k < 2; k++) {
    if (rp->tx_prev_t && dt > 1 && dt < 120 && !isnan(tx[k]) && !isnan(rp->tx_prev[k])) {
      double x = tx[k] - rp->tx_prev[k];
      /* eth0's counter is 32 bits on the 32-bit ARM (net_device_stats is an
       * unsigned long): it wraps every ~8 min at 68 Mb/s; mvl0's is 64 */
      if (x < 0 && rp->tx_prev[k] < 4294967296.0) { x += 4294967296.0; }
      if (x >= 0) { d[k] = x; }
    }
    rp->tx_prev[k] = tx[k];
  }
  /* mvl0 is a passthru macvlan on eth0: its datagrams go out through eth0
   * and count there too (rp-f08908, 2026-11-25: eth0 68.7 Mb/s = A 27.5 +
   * B 41.2) — IP A's own is the difference */
  if (!isnan(d[0]) && !isnan(d[1]) && d[0] >= d[1]) { d[0] -= d[1]; }
  for (int k = 0; k < 2; k++) {
    if (!isnan(d[k])) { rd.mbps[k] = d[k] * 8 / dt / 1e6; }
    if (rd.mbps[k] > 1000) { rd.mbps[k] = NAN; }   /* a counter made anew (mvl0) */
  }
  rp->tx_prev_t = now;
  rp->rd = rd;
  g_free(rp->status);
  rp->status = out;
  rp->status_t = now;
  g_mutex_unlock(&rp->mu);
  return TRUE;
}

static void kv_bool(GString *o, const char *k, gboolean v, gboolean comma);
static void kv_str(GString *o, const char *k, const char *v, gboolean comma);

/* The raw value of "key" inside [p, end): a string's contents, a number,
 * true/false/null — "" when absent. */
static void jraw(const char *p, const char *end, const char *key, char *out, gsize room) {
  out[0] = 0;
  char pat[48];
  g_snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char *k = g_strstr_len(p, end - p, pat);
  if (!k) { return; }
  const char *v = k + strlen(pat), *e = v;
  if (*v == '"') {
    v++;
    e = v;
    while (e < end && *e != '"') { e++; }
  } else {
    while (e < end && *e != ',' && *e != '}' && *e != ']') { e++; }
  }
  g_strlcpy(out, v, MIN(room, (gsize)(e - v) + 1));
}

static void out_num(GString *o, const char *k, const char *raw, gboolean comma) {
  g_string_append_printf(o, "%s\"%s\":%s", comma ? "," : "", k, raw[0] ? raw : "null");
}

static void out_dbl(GString *o, const char *k, double v) {
  if (isnan(v)) { g_string_append_printf(o, ",\"%s\":null", k); return; }
  char num[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(num, sizeof(num), "%.1f", v);
  g_string_append_printf(o, ",\"%s\":%s", k, num);
}

char *skim_hd_rp_status_block(SkimHdRp *rp) {
  g_mutex_lock(&rp->mu);
  if (!rp->board || !g_hash_table_size(rp->board)) {
    g_mutex_unlock(&rp->mu);
    return NULL;
  }
  GString *o = g_string_new("{");
  const SkBoard *bd = found_board(rp);
  const char *hw = board(rp, "hw");
  kv_str(o, "board", hw && *hw ? hw : bd->name, FALSE);       /* the EEPROM's model, else ours */
  kv_str(o, "model", bd->id != SK_BOARD_UNKNOWN ? bd->key : NULL, TRUE);
  kv_str(o, "model_name", bd->name, TRUE);
  const char *ag = board(rp, "agent");
  const gboolean agent = board(rp, "installed") && ag && g_str_has_prefix(ag, "ionospotter-rp ");
  kv_str(o, "firmware", agent ? ag : board(rp, "stock") ? skim_hd_rp_board_stock_name(bd) : "none running", TRUE);
  kv_bool(o, "managed", agent, TRUE);
  const gboolean fresh = rp->status && g_get_monotonic_time() - rp->status_t < 30 * G_USEC_PER_SEC;
  char v[64];
  if (fresh) {
    const char *st = rp->status, *end = st + strlen(st);
    const char *inst = strstr(st, "\"inst\":[");
    const char *top_end = inst ? inst : end;
    jraw(st, top_end, "mode", v, sizeof(v));
    kv_str(o, "mode", v, TRUE);
    out_dbl(o, "fpga_c", rp->rd.fpga_c);
    jraw(st, top_end, "uptime_s", v, sizeof(v));
    out_num(o, "uptime_s", v, TRUE);
    out_dbl(o, "rp_load", rp->rd.load1);
    jraw(st, top_end, "mem_avail_kb", v, sizeof(v));
    if (v[0]) { g_string_append_printf(o, ",\"rp_mem_mb\":%.0f", g_ascii_strtod(v, NULL) / 1024); }
    /* the skimmer's bitstream (docs/FPGA.md): its slots, the ADC's peaks
     * (of 32768, the last 5 ms) and clips (bit 0 IN1, bit 1 IN2) */
    jraw(st, top_end, "watchdog", v, sizeof(v));       /* agent 0.9: off | waiting | armed | refused */
    kv_str(o, "watchdog", v[0] ? v : NULL, TRUE);
    jraw(st, top_end, "watchdog_reset", v, sizeof(v));  /* agent 0.12: does a hung board restart */
    g_string_append_printf(o, ",\"watchdog_reset\":%s",
                           strcmp(v, "true") == 0 ? "true" : strcmp(v, "false") == 0 ? "false" : "null");
    jraw(st, top_end, "bitstream", v, sizeof(v));
    kv_str(o, "bitstream", v[0] ? v : NULL, TRUE);
    {                                                   /* its version: the "fpga" object's own */
      const char *fo = g_strstr_len(st, top_end - st, "\"fpga\":{");
      v[0] = 0;
      if (fo) { jraw(fo, top_end, "version", v, sizeof(v)); }
      kv_str(o, "bit_version", v[0] ? v : NULL, TRUE);
    }
    static const char *fk[] = { "slots", "peak_in1", "peak_in2", "clips",
                                /* agent 0.14: the ring's reader (docs/REDPITAYA.md "The reader") */
                                "overruns", "lag_ms", "lag_max_ms", "ring_ms" };
    for (guint i = 0; i < G_N_ELEMENTS(fk); i++) {
      jraw(st, top_end, fk[i], v, sizeof(v));
      if (v[0]) { out_num(o, fk[i], v, TRUE); }
    }
    g_string_append_printf(o, ",\"age_s\":%.0f", (g_get_monotonic_time() - rp->status_t) / 1e6);
    g_string_append(o, ",\"ips\":[");
    const char *q = inst ? inst + 8 : end;
    for (int k = 0; k < 2 && q < end; k++) {
      const char *ob = strchr(q, '{');
      if (!ob) { break; }
      int depth = 0;
      const char *oe = ob;
      for (; oe < end; oe++) {
        if (*oe == '{' || *oe == '[') { depth++; }
        else if ((*oe == '}' || *oe == ']') && --depth == 0) { break; }
      }
      g_string_append_printf(o, "%s{", k ? "," : "");
      kv_str(o, "host", rp->ip[k].host[0] ? rp->ip[k].host : NULL, FALSE);
      jraw(ob, oe, "streaming", v, sizeof(v));
      out_num(o, "streaming", v, TRUE);
      char cl[48], cp[16];
      jraw(ob, oe, "client", cl, sizeof(cl));
      jraw(ob, oe, "client_port", cp, sizeof(cp));
      if (cl[0]) {
        char *c = g_strdup_printf("%s:%s", cl, cp);
        kv_str(o, "client", c, TRUE);
        g_free(c);
      } else {
        kv_str(o, "client", NULL, TRUE);
      }
      static const char *nums[] = { "rate", "receivers", "sel", "overflows", "orphan_stops", "link_mbps" };
      for (guint i = 0; i < G_N_ELEMENTS(nums); i++) {
        jraw(ob, oe, nums[i], v, sizeof(v));
        out_num(o, nums[i], v, TRUE);
      }
      out_dbl(o, "mbps", rp->rd.mbps[k]);
      g_string_append_c(o, '}');
      q = oe + 1;
    }
    g_string_append_c(o, ']');
  }
  g_mutex_unlock(&rp->mu);
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}

void skim_hd_rp_take_minute(SkimHdRp *rp, SkimHdRpMinute *out) {
  g_mutex_lock(&rp->mu);
  *out = rp->acc;
  rp->acc = (SkimHdRpMinute){ NAN, { NAN, NAN }, { NAN, NAN }, NAN, NAN };
  g_mutex_unlock(&rp->mu);
}

gboolean skim_hd_rp_readings(SkimHdRp *rp, SkimHdRpReadings *out) {
  g_mutex_lock(&rp->mu);
  const gboolean fresh = rp->status && g_get_monotonic_time() - rp->status_t < 30 * G_USEC_PER_SEC;
  *out = rp->rd;
  g_mutex_unlock(&rp->mu);
  if (!fresh) { *out = (SkimHdRpReadings){ NAN, NAN, { NAN, NAN } }; }
  return fresh;
}

static gboolean job_done_idle(gpointer data) {
  Job *j = data;
  if (j->done) { j->done(j->rp, j->job, j->ok, j->user); }
  g_free(j->host);
  g_strfreev(j->ours);
  g_free(j->board_key);
  g_free(j);
  return G_SOURCE_REMOVE;
}

/* An IonoSpotter sharing its IQ answers the discovery as a Red Pitaya, but it
 * is a PC (docs/SHARE.md): nothing here logs into it, copies a board's agent
 * or bitstream to it or runs a board's script there. A host that does not
 * answer (a board between its servers) is left to the job. */
static gboolean not_a_share(SkimHdRp *rp, const char *host, GError **error) {
  SkimHpsdrInfo info;
  if (skim_hpsdr_discover(host, rp->p1_port, 400, &info, NULL) && info.share) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                "%s is an IonoSpotter sharing its IQ, not a Red Pitaya — there is no board to "
                "set up there (Receiver → Hosts takes it as a receiver)", host);
    return FALSE;
  }
  return TRUE;
}

static gpointer job_thread(gpointer data) {
  Job *j = data;
  SkimHdRp *rp = j->rp;
  GError *e = NULL;
  if (!not_a_share(rp, j->host, &e)) {
    j->ok = FALSE;
  } else switch (j->job) {
  case SKIM_HD_RP_CONNECT: j->ok = job_connect(j, &e); break;
  case SKIM_HD_RP_PROBE: j->ok = probe(j, &e); break;
  case SKIM_HD_RP_INSTALL: j->ok = job_install(j, &e); break;
  case SKIM_HD_RP_UNINSTALL: j->ok = job_uninstall(j, &e); break;
  case SKIM_HD_RP_SEL: j->ok = job_sel(j, &e); break;
  case SKIM_HD_RP_STATUS: j->ok = job_status(j, &e); break;
  }
  wipe(j->pw);
  j->pw = NULL;
  g_mutex_lock(&rp->mu);
  rp->running = FALSE;
  g_free(rp->step);
  rp->step = NULL;
  if (j->update) { upd_ended(j, e); }
  /* a status poll that failed keeps the last good one and says nothing
   * unless the agent is gone for good — the page shows its age */
  if (!j->ok || j->job != SKIM_HD_RP_STATUS) {
    g_free(rp->error);
    rp->error = j->ok ? NULL : g_strdup(e ? e->message : "failed");
  }
  if (!j->ok && e && j->job != SKIM_HD_RP_CONNECT && strstr(e->message, "ssh to ")) {
    rp->connected = FALSE;
  }
  g_mutex_unlock(&rp->mu);
  g_clear_error(&e);
  g_main_context_invoke(NULL, job_done_idle, j);
  return NULL;
}

gboolean skim_hd_rp_start(SkimHdRp *rp, SkimHdRpJob job, const SkimHdRpArgs *args,
                          void (*done)(SkimHdRp *, SkimHdRpJob, gboolean, gpointer), gpointer user,
                          GError **error) {
  static const SkimHdRpArgs none = { 0 };
  if (!args) { args = &none; }
  if (!rp->ssh) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "ssh not found (install openssh-client)");
    return FALSE;
  }
  g_mutex_lock(&rp->mu);
  if (rp->running) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_BUSY, "busy: %s", job_name(rp->job));
    g_mutex_unlock(&rp->mu);
    return FALSE;
  }
  if (args->board && *args->board && !skim_hd_rp_board_by_key(args->board) && strcmp(args->board, "auto") != 0) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "not a board: %s", args->board);
    g_mutex_unlock(&rp->mu);
    return FALSE;
  }
  if (job == SKIM_HD_RP_CONNECT && args->host && *args->host) {
    if (args->host[0] == '-' ||
        (!g_hostname_is_ip_address(args->host) &&
         strspn(args->host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") !=
             strlen(args->host))) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "not a host: %s", args->host);
      g_mutex_unlock(&rp->mu);
      return FALSE;
    }
    if (!rp->host || strcmp(rp->host, args->host) != 0) {
      g_free(rp->host);
      rp->host = g_strdup(args->host);
      rp->connected = FALSE;
      if (rp->board) { g_hash_table_remove_all(rp->board); }
    }
  }
  if (!rp->host || !*rp->host || rp->host[0] == '-') {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "no board address yet");
    g_mutex_unlock(&rp->mu);
    return FALSE;
  }
  GThread *old = rp->thread;
  rp->thread = NULL;
  rp->running = TRUE;
  rp->job = job;
  g_free(rp->step);
  rp->step = g_strdup("starting");
  Job *j = g_new0(Job, 1);
  j->rp = rp;
  j->job = job;
  j->host = g_strdup(rp->host);
  j->pw = args->password ? g_strdup(args->password) : NULL;
  j->take_over = args->take_over;
  j->persist = args->persist;
  j->sel_a = args->sel_a;
  j->sel_b = args->sel_b;
  j->sel_given = args->sel_given || job == SKIM_HD_RP_SEL;
  j->fpga = args->fpga;
  j->second_ip = args->second_ip;
  j->key_only = args->key_only;
  j->replace = args->replace;
  j->update = args->update && job == SKIM_HD_RP_INSTALL;
  if (job == SKIM_HD_RP_INSTALL) {                 /* the manager's own ends what one by itself said */
    const char *v = board(rp, "agent");
    rp->upd_state = j->update ? "running" : NULL;
    g_clear_pointer(&rp->upd_why, g_free);
    g_strlcpy(rp->upd_from, v && g_str_has_prefix(v, "ionospotter-rp ") ? v + 15 : "?", sizeof(rp->upd_from));
  }
  j->board_key = args->board && *args->board ? g_strdup(args->board) : NULL;
  j->ours = args->ours ? g_strdupv((char **)args->ours) : NULL;
  j->done = done;
  j->user = user;
  g_mutex_unlock(&rp->mu);
  if (old) { g_thread_join(old); }
  GThread *t = g_thread_new("rp-job", job_thread, j);
  g_mutex_lock(&rp->mu);
  rp->thread = t;
  g_mutex_unlock(&rp->mu);
  return TRUE;
}

char *skim_hd_rp_last_board(const char *state_dir) {
  char *f = g_build_filename(state_dir, "rp", "board", NULL), *txt = NULL;
  g_file_get_contents(f, &txt, NULL, NULL);
  g_free(f);
  if (txt) { g_strstrip(txt); }
  if (txt && !sk_board_by_key(txt)) { g_clear_pointer(&txt, g_free); }
  return txt;
}

char *skim_hd_rp_board_key(SkimHdRp *rp) {
  g_mutex_lock(&rp->mu);
  const SkBoard *b = found_board(rp);
  char *k = b->id != SK_BOARD_UNKNOWN ? g_strdup(b->key) : NULL;
  g_mutex_unlock(&rp->mu);
  return k;
}

void skim_hd_rp_set_board(SkimHdRp *rp, const char *key) {
  g_mutex_lock(&rp->mu);
  g_free(rp->board_cfg);
  rp->board_cfg = skim_hd_rp_board_by_key(key) ? g_strdup(key) : NULL;
  g_mutex_unlock(&rp->mu);
}

gboolean skim_hd_rp_managed(SkimHdRp *rp) {
  g_mutex_lock(&rp->mu);
  const char *ag = board(rp, "agent");
  const gboolean m = board(rp, "installed") && ag && g_str_has_prefix(ag, "ionospotter-rp ");
  g_mutex_unlock(&rp->mu);
  return m;
}

static void kv_bool(GString *o, const char *k, gboolean v, gboolean comma) {
  g_string_append_printf(o, "%s\"%s\":%s", comma ? "," : "", k, v ? "true" : "false");
}

static void kv_str(GString *o, const char *k, const char *v, gboolean comma) {
  g_string_append_printf(o, "%s\"%s\":", comma ? "," : "", k);
  if (!v) {
    g_string_append(o, "null");
    return;
  }
  g_string_append_c(o, '"');
  skim_json_append(o, v);
  g_string_append_c(o, '"');
}

/* A file's SHA-256 (hex), "" when it cannot be read; computed once. */
static const char *file_sha(char **slot, const char *path) {
  if (!*slot) {
    char *data = NULL;
    gsize len = 0;
    *slot = path && g_file_get_contents(path, &data, &len, NULL)
                ? g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)data, len) : g_strdup("");
    g_free(data);
  }
  return *slot;
}

char *skim_hd_rp_json(SkimHdRp *rp) {
  static const char *ipstate[] = { "silent", "idle", "busy", "ours" };
  GString *o = g_string_new("{");
  /* this build's files, to compare with the card's (outside the lock: a few MB read once) */
  g_mutex_lock(&rp->mu);
  const SkBoard *bd = found_board(rp);
  g_mutex_unlock(&rp->mu);
  /* the board's files (before a probe found it: the 122-16's, as ever) */
  const int bid = bd->id != SK_BOARD_UNKNOWN ? bd->id : SK_BOARD_122_16;
  const char *sha_agent = file_sha(&rp->sha_agent, rp->agent),
             *sha_bit = file_sha(&rp->bsha[bid][0], rp->bits[bid][0]),
             *sha_bit_fast = file_sha(&rp->bsha[bid][1], rp->bits[bid][1]);
  char *boards = skim_hd_rp_boards_json();
  g_mutex_lock(&rp->mu);
  kv_bool(o, "ssh", rp->ssh != NULL, FALSE);
  kv_bool(o, "agent_file", rp->agent != NULL, TRUE);
  kv_bool(o, "bit_file", rp->bits[bid][0] != NULL, TRUE);
  kv_bool(o, "bit_fast_file", rp->bits[bid][1] != NULL, TRUE);
  kv_str(o, "agent_sha", sha_agent[0] ? sha_agent : NULL, TRUE);
  kv_str(o, "bit_sha", sha_bit[0] ? sha_bit : NULL, TRUE);
  kv_str(o, "bit_fast_sha", sha_bit_fast[0] ? sha_bit_fast : NULL, TRUE);
  kv_str(o, "host", rp->host, TRUE);
  char *key = g_build_filename(rp->dir, "id_ed25519", NULL);
  kv_bool(o, "key", g_file_test(key, G_FILE_TEST_EXISTS), TRUE);
  g_free(key);
  kv_bool(o, "connected", rp->connected, TRUE);
  kv_bool(o, "need_password", rp->need_password, TRUE);
  kv_bool(o, "host_key_changed", rp->host_changed, TRUE);
  kv_str(o, "job", rp->running ? job_name(rp->job) : NULL, TRUE);
  kv_str(o, "step", rp->step, TRUE);
  kv_str(o, "error", rp->error, TRUE);
  g_string_append(o, ",\"board\":{");
  static const char *keys[] = { "hw", "arch", "alpine", "agent", "sel", "eth0", "mvl0", "fpga",
                                "sha_agent", "sha_bit", "sha_bit_fast",
                                /* the board (docs/BOARDS.md): which, how sure, its own receiver */
                                "key", "name", "why", "zynq", "idcode", "hostname", "stock_app",
                                "backup", "fpga_bit", "fpga_board", "zynq_conflict",
                                /* whose start.sh, what checks it, its two choices */
                                "start_sh", "boot_guard", "second_ip", "key_only" };
  for (guint i = 0; i < G_N_ELEMENTS(keys); i++) { kv_str(o, keys[i], board(rp, keys[i]), i > 0); }
  static const char *flags[] = { "xdevcfg", "pavel", "installed", "stock", "needs_reboot" };
  for (guint i = 0; i < G_N_ELEMENTS(flags); i++) { kv_bool(o, flags[i], board(rp, flags[i]) != NULL, TRUE); }
  g_string_append(o, "},\"update\":");
  if (rp->upd_state) {
    g_string_append_c(o, '{');
    kv_str(o, "state", rp->upd_state, FALSE);
    kv_str(o, "from", rp->upd_from, TRUE);
    kv_str(o, "to", G_STRINGIFY(SK_AGENT_MAJOR) "." G_STRINGIFY(SK_AGENT_MINOR), TRUE);
    kv_str(o, "why", rp->upd_why, TRUE);
    g_string_append_c(o, '}');
  } else {
    g_string_append(o, "null");
  }
  g_string_append(o, ",\"board_cfg\":");
  if (rp->board_cfg) {
    g_string_append_c(o, '"');
    skim_json_append(o, rp->board_cfg);
    g_string_append_c(o, '"');
  } else {
    g_string_append(o, "null");
  }
  g_string_append_printf(o, ",\"boards\":%s", boards);
  g_string_append(o, ",\"ips\":[");
  for (int k = 0; k < 2; k++) {
    g_string_append_printf(o, "%s{", k ? "," : "");
    kv_str(o, "host", rp->ip[k].host[0] ? rp->ip[k].host : NULL, FALSE);
    kv_str(o, "state", rp->ip[k].state >= 0 ? ipstate[rp->ip[k].state] : NULL, TRUE);
    kv_bool(o, "agent", rp->ip[k].agent, TRUE);
    g_string_append_c(o, '}');
  }
  g_string_append(o, "]");
  if (rp->status) {
    g_string_append_printf(o, ",\"status\":%s,\"status_age_s\":%.0f", rp->status,
                           (g_get_monotonic_time() - rp->status_t) / 1e6);
  }
  g_mutex_unlock(&rp->mu);
  g_free(boards);
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}

/* A private dir for ssh's master socket ("cm-" + 8 hex + "-" + 40 hex) and the askpass's:
 * <runtime>/ionospotter-rp, or — a socket path has 108 bytes at most — a
 * /tmp/ionospotter-rp-<uid> of our own (0700, ours, no symlink); NULL: none
 * fits, ssh then runs without a kept master. */
static gboolean private_dir(const char *d) {
  g_mkdir_with_parents(d, 0700);
  struct stat st;
  if (lstat(d, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid()) { return FALSE; }
  return chmod(d, 0700) == 0;
}

static char *run_dir(void) {
  char *d = g_build_filename(g_get_user_runtime_dir(), "ionospotter-rp", NULL);
  if (strlen(d) + 54 < sizeof(((struct sockaddr_un *)0)->sun_path) && private_dir(d)) { return d; }
  g_free(d);
  d = g_strdup_printf("/tmp/ionospotter-rp-%u", (unsigned)getuid());
  if (private_dir(d)) { return d; }
  g_free(d);
  return NULL;
}

SkimHdRp *skim_hd_rp_new(const char *state_dir, const char *agent, const char *host) {
  SkimHdRp *rp = g_new0(SkimHdRp, 1);
  g_mutex_init(&rp->mu);
  rp->dir = g_build_filename(state_dir, "rp", NULL);
  g_mkdir_with_parents(rp->dir, 0700);
  g_chmod(rp->dir, 0700);
  rp->rundir = run_dir();
  rp->agent = agent ? g_strdup(agent) : skim_hd_rp_agent_path();
  for (int i = 1; i < SK_BOARD_N; i++) {
    for (int f = 0; f < 2; f++) { rp->bits[i][f] = skim_hd_rp_board_bit_path(sk_boards[i].key, f); }
  }
  const char *ssh = g_getenv("SKIM_RP_SSH");
  rp->ssh = ssh && *ssh ? g_strdup(ssh) : g_find_program_in_path("ssh");
  rp->keygen = g_find_program_in_path("ssh-keygen");
  const char *root = g_getenv("SKIM_RP_ROOT");
  rp->root = g_strdup(root ? root : "");
  rp->ovf_prev = rp->clip_prev[0] = rp->clip_prev[1] = rp->uptime_prev = NAN;
  rp->pkt_prev[0] = rp->pkt_prev[1] = NAN;
  rp->acc = (SkimHdRpMinute){ NAN, { NAN, NAN }, { NAN, NAN }, NAN, NAN };
  const char *port = g_getenv("SKIM_RP_P1_PORT");
  rp->p1_port = port && atoi(port) > 0 ? (guint16)atoi(port) : 1024;
  rp->host = host && *host && *host != '-' ? g_strdup(host) : NULL;
  rp->cancel = g_cancellable_new();
  rp->ip[0].state = rp->ip[1].state = IP_UNKNOWN;
  return rp;
}

void skim_hd_rp_keep_log(SkimHdRp *rp, const char *state_dir) {
  if (!rp->log) { rp->log = skim_hd_rp_log_new(state_dir); }
}

void skim_hd_rp_free(SkimHdRp *rp) {
  if (!rp) { return; }
  g_cancellable_cancel(rp->cancel);
  g_mutex_lock(&rp->mu);
  GThread *t = rp->thread;
  rp->thread = NULL;
  g_mutex_unlock(&rp->mu);
  if (t) { g_thread_join(t); }
  skim_hd_rp_log_free(rp->log);
  /* a job's done callback may still be queued on the main context: it
   * holds rp — so the owner frees rp only at exit, after the loop */
  g_object_unref(rp->cancel);
  if (rp->board) { g_hash_table_unref(rp->board); }
  g_free(rp->dir);
  g_free(rp->rundir);
  g_free(rp->agent);
  for (int i = 0; i < SK_BOARD_N; i++) {
    for (int f = 0; f < 2; f++) {
      g_free(rp->bits[i][f]);
      g_free(rp->bsha[i][f]);
    }
  }
  g_free(rp->sha_agent);
  g_free(rp->upd_why);
  g_free(rp->board_cfg);
  g_free(rp->ssh);
  g_free(rp->keygen);
  g_free(rp->root);
  g_free(rp->host);
  g_free(rp->step);
  g_free(rp->error);
  g_free(rp->status);
  g_mutex_clear(&rp->mu);
  g_free(rp);
}
