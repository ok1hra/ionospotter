/* handoff_test.c — gate `telnet-handoff` (handoff.h): the telnet ports
 * through an exec of ourselves.
 *
 * Phase 1 makes two station feeds (A, C) and the server's telnet port (T);
 * a client process logs in on A, T and C and opens a second connection to A
 * that stays at the prompt; a spot goes out; then phase 1 arms, frees them
 * all and execs itself. Phase 2 starts a process that holds a copy of
 * everything that came over the exec (as the AppImage runtime does), makes
 * A and T again on the same ports but not C, and sends a second spot. The
 * client must see on A and T the second spot on the same connection with no
 * greeting between, log in on the connection left at the prompt, and see C
 * closed (and its port refuse); phase 2 must take a new connection on A;
 * when phase 2 frees A and T (not armed), every connection must close —
 * the holder's copies notwithstanding.
 *
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "handoff.h"
#include "rbn_feed.h"
#include "server/telnet.h"

#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; g_printerr("FAIL %s:%d: ", __FILE__, __LINE__); \
  g_printerr(__VA_ARGS__); g_printerr("\n"); } } while (0)

/* ---- the client (its own process, plain sockets) --------------------------------- */

typedef struct {
  int  fd;
  char buf[16384];
  size_t len;
} Conn;

static int cdial(guint16 port) {
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
    close(fd);
    return -1;
  }
  struct timeval tv = { .tv_sec = 15 };
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  return fd;
}

/* Read until want came after from; 1 = there, 0 = closed, -1 = timeout. */
static int cwait(Conn *c, size_t from, const char *want) {
  for (;;) {
    if (c->len > from && strstr(c->buf + from, want)) { return 1; }
    if (c->len + 1 >= sizeof(c->buf)) { return -1; }
    const ssize_t n = recv(c->fd, c->buf + c->len, sizeof(c->buf) - 1 - c->len, 0);
    if (n == 0) { return 0; }
    if (n < 0) { return -1; }
    c->len += (size_t)n;
    c->buf[c->len] = '\0';
  }
}

/* The rest is a FIN, nothing else: 1 = closed. */
static int ceof(Conn *c) {
  char b[256];
  for (;;) {
    const ssize_t n = recv(c->fd, b, sizeof(b), 0);
    if (n == 0) { return 1; }
    if (n < 0) { return 0; }
  }
}

static void csend(Conn *c, const char *s) { (void)!send(c->fd, s, strlen(s), MSG_NOSIGNAL); }

#define STEP(n, cond) do { if (!(cond)) { fprintf(stderr, "client: step %d failed\n", n); _exit(n); } } while (0)

static void client(int ports_r, int ready_w) {
  guint16 p[3];
  STEP(1, read(ports_r, p, sizeof(p)) == (ssize_t)sizeof(p));
  static Conn a1, a2, c1, t1;
  a1.fd = cdial(p[0]);
  a2.fd = cdial(p[0]);
  c1.fd = cdial(p[1]);
  t1.fd = cdial(p[2]);
  STEP(2, a1.fd >= 0 && a2.fd >= 0 && c1.fd >= 0 && t1.fd >= 0);
  STEP(3, cwait(&a1, 0, "call: ") == 1);
  csend(&a1, "OK1AAA\r\n");
  STEP(4, cwait(&a1, 0, "Hello OK1AAA") == 1);
  STEP(5, cwait(&a2, 0, "call: ") == 1);                /* a2 stays at the prompt */
  STEP(6, cwait(&c1, 0, "call: ") == 1);
  csend(&c1, "OK1CCC\r\n");
  STEP(7, cwait(&c1, 0, "Hello OK1CCC") == 1);
  STEP(8, cwait(&t1, 0, "call: ") == 1);
  csend(&t1, "OK1TTT\r\n");
  STEP(9, cwait(&t1, 0, "hello OK1TTT") == 1);
  STEP(10, write(ready_w, "R", 1) == 1);
  STEP(11, cwait(&a1, 0, "OK1ONE") == 1);
  STEP(12, cwait(&t1, 0, "OK1ONE") == 1);
  const size_t ma = a1.len, mt = t1.len;
  STEP(23, write(ready_w, "O", 1) == 1);                 /* read: phase 1 may exec now —
                                                          * else OK2TWO could come in the
                                                          * same read (debian:12's CI) */
  /* phase 1 execs; phase 2 takes them back and sends the second spot */
  STEP(13, cwait(&a1, ma, "OK2TWO") == 1);
  STEP(14, strstr(a1.buf + ma, "call:") == NULL);        /* no greeting again  */
  STEP(15, cwait(&t1, mt, "OK2TWO") == 1);
  STEP(16, strstr(t1.buf + mt, "call:") == NULL);
  STEP(17, ceof(&c1) == 1);                              /* C is no more       */
  csend(&a2, "OK1BBB\r\n");                              /* the prompt came over */
  STEP(18, cwait(&a2, 0, "Hello OK1BBB") == 1);
  STEP(19, write(ready_w, "S", 1) == 1);
  STEP(20, ceof(&a1) == 1);                              /* phase 2 frees A, T */
  STEP(21, ceof(&a2) == 1);
  STEP(22, ceof(&t1) == 1);
  _exit(0);
}

/* ---- the program ---------------------------------------------------------------- */

static SkimUpSpot spot(const char *call) {
  SkimUpSpot s = { .ts = 1800000000, .hz = 7046500, .snr = 21, .wpm = 25, .ph = NAN };
  g_strlcpy(s.call, call, sizeof(s.call));
  g_strlcpy(s.mode, "CW", sizeof(s.mode));
  return s;
}

/* One byte from fd; the main loop (T's) runs meanwhile. */
static char wait_byte(int fd, int secs) {
  const gint64 end = g_get_monotonic_time() + (gint64)secs * G_USEC_PER_SEC;
  while (g_get_monotonic_time() < end) {
    while (g_main_context_iteration(NULL, FALSE)) {}
    struct pollfd pf = { .fd = fd, .events = POLLIN };
    if (poll(&pf, 1, 10) == 1) {
      char b = 0;
      return read(fd, &b, 1) == 1 ? b : 0;
    }
  }
  return 0;
}

static int phase2(char **argv) {
  const guint16 pa = (guint16)atoi(argv[2]), pc = (guint16)atoi(argv[3]), pt = (guint16)atoi(argv[4]);
  const int ready_r = atoi(argv[5]);
  const pid_t kid = (pid_t)atoi(argv[6]);
  const pid_t holder = fork();                  /* a copy of all that came over */
  if (holder == 0) {
    sleep(60);
    _exit(0);
  }
  GError *e = NULL;
  SkimRbnFeed *fa = skim_rbn_feed_new("OK1TST", pa, &e);
  CHECK(fa, "A again on %u: %s", pa, e ? e->message : "?");
  g_clear_error(&e);
  SkimSrvTelnet *t = skim_srv_telnet_new(NULL, pt, "Test Server", &e);
  CHECK(t, "T again on %u: %s", pt, e ? e->message : "?");
  g_clear_error(&e);
  CHECK(skim_handoff_taken() == 5, "taken back %u, not 5 (2 listeners, 3 clients)", skim_handoff_taken());
  CHECK(fa && skim_rbn_feed_clients(fa) == 1, "A's logged-in clients %u", fa ? skim_rbn_feed_clients(fa) : 0);
  CHECK(t && skim_srv_telnet_clients(t) == 1, "T's clients %u", t ? skim_srv_telnet_clients(t) : 0);
  skim_handoff_close_rest();                    /* C's listener and client */
  {                                             /* C's port: refused, the holder's copy too */
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(pc) };
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0, "C's port %u still takes connections", pc);
    close(fd);
  }
  if (fa) { skim_rbn_feed_spot(fa, "OK2TWO", "CW", 7046500, 21, 25); }
  const SkimUpSpot s2 = spot("OK2TWO");
  if (t) { skim_srv_telnet_spot(t, "OK1STN", &s2); }
  {                                             /* a new connection on A's listener */
    GSocketClient *gc = g_socket_client_new();
    GSocketConnection *nc = g_socket_client_connect_to_host(gc, "127.0.0.1", pa, NULL, &e);
    CHECK(nc, "a new connection to A: %s", e ? e->message : "?");
    g_clear_error(&e);
    if (nc) {
      GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(nc));
      char b[128] = "";
      gsize got = 0;
      g_input_stream_read_all(in, b, 40, &got, NULL, NULL);
      CHECK(strstr(b, "telnet feed") != NULL, "a new connection got \"%.40s\"", b);
      g_object_unref(nc);
    }
    g_object_unref(gc);
  }
  CHECK(wait_byte(ready_r, 30) == 'S', "the client did not get through phase 2");
  skim_rbn_feed_free(fa);                       /* not armed: every one closed */
  skim_srv_telnet_free(t);
  int st = 0;
  const gint64 end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
  pid_t w = 0;
  while ((w = waitpid(kid, &st, WNOHANG)) == 0 && g_get_monotonic_time() < end) {
    while (g_main_context_iteration(NULL, FALSE)) {}
    g_usleep(10000);
  }
  CHECK(w == kid && WIFEXITED(st) && WEXITSTATUS(st) == 0, "the client: %s %d",
        w != kid ? "still running" : WIFEXITED(st) ? "exit" : "signal",
        w != kid ? 0 : WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st));
  if (w != kid) { kill(kid, SIGKILL); }
  kill(holder, SIGKILL);
  waitpid(holder, NULL, 0);
  g_print("%s\n", fails ? "telnet-handoff: FAILED" : "telnet-handoff: ok");
  return fails ? 1 : 0;
}

int main(int argc, char **argv) {
  skim_handoff_init();
  if (argc >= 7 && strcmp(argv[1], "--phase2") == 0) { return phase2(argv); }

  int ports[2], ready[2];
  if (pipe(ports) != 0 || pipe(ready) != 0) { return 1; }
  const pid_t kid = fork();
  if (kid == 0) {
    close(ports[1]);
    close(ready[0]);
    client(ports[0], ready[1]);
  }
  close(ports[0]);
  close(ready[1]);

  GError *e = NULL;
  SkimRbnFeed *fa = skim_rbn_feed_new("OK1TST", 0, &e);
  SkimRbnFeed *fc = skim_rbn_feed_new("OK1TST", 0, &e);
  SkimSrvTelnet *t = skim_srv_telnet_new(NULL, 0, "Test Server", &e);
  if (!fa || !fc || !t) {
    g_printerr("phase 1: %s\n", e ? e->message : "?");
    kill(kid, SIGKILL);
    return 1;
  }
  const guint16 p[3] = { skim_rbn_feed_port(fa), skim_rbn_feed_port(fc), skim_srv_telnet_port(t) };
  if (write(ports[1], p, sizeof(p)) != (ssize_t)sizeof(p)) { return 1; }
  if (wait_byte(ready[0], 30) != 'R') {
    g_printerr("FAIL: the client did not log in\n");
    kill(kid, SIGKILL);
    return 1;
  }
  skim_rbn_feed_spot(fa, "OK1ONE", "CW", 7046500, 21, 25);
  const SkimUpSpot s1 = spot("OK1ONE");
  skim_srv_telnet_spot(t, "OK1STN", &s1);
  if (wait_byte(ready[0], 30) != 'O') {           /* the client has read OK1ONE on A and T */
    g_printerr("FAIL: the client did not get the first spot\n");
    kill(kid, SIGKILL);
    return 1;
  }

  skim_handoff_arm();
  skim_rbn_feed_free(fa);
  skim_rbn_feed_free(fc);
  skim_srv_telnet_free(t);
  skim_handoff_export();
  char a[3][8], r[16], k[16];
  for (int i = 0; i < 3; i++) { g_snprintf(a[i], sizeof(a[i]), "%u", p[i]); }
  g_snprintf(r, sizeof(r), "%d", ready[0]);
  g_snprintf(k, sizeof(k), "%d", (int)kid);
  char *av[] = { argv[0], "--phase2", a[0], a[1], a[2], r, k, NULL };
  execv("/proc/self/exe", av);
  g_printerr("exec: %s\n", g_strerror(errno));
  kill(kid, SIGKILL);
  return 1;
}
