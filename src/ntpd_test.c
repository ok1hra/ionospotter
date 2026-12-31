/* ntpd_test.c — gate `ntp`: the NTP server's answers (src/headless/ntpd.c,
 * docs/NTP.md) — the packet field by field, then the server itself on a port of
 * this gate: asked over IPv4 and IPv6 on the loopback, what it must not answer,
 * its limit, a clock that does not run, a port that is taken.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <errno.h>
#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "headless/ntpd.h"
#include "headless/timesig.h"
#include "test_ports.h"

static guint bad = 0;
#define CHECK(ok, ...) do { if (!(ok)) { bad++; printf("FAIL     "); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define UTC0 1798748100000000.0          /* the raw clock is so far behind UTC, µs */

static gint runs = 1, leap = 0;
static void clock_cb(gint64 raw, SkimNtpTime *o, gpointer user) {
  (void)user;
  memset(o, 0, sizeof *o);
  if (!g_atomic_int_get(&runs)) { return; }
  *o = (SkimNtpTime){ .on = TRUE, .leap = g_atomic_int_get(&leap), .utc_us = (double)raw + UTC0, .disp_us = 750, .refid = "DCF" };
  o->ref_us = o->utc_us - 40e6;
}

static guint32 get32(const guint8 *p) { return (guint32)p[0] << 24 | (guint32)p[1] << 16 | (guint32)p[2] << 8 | p[3]; }
static double get_time(const guint8 *p) { return 1e6 * ((double)get32(p) - 2208988800.0 + (double)get32(p + 4) / 4294967296.0); }

static void packet(void) {
  guint8 q[SKIM_NTP_LEN] = { 0 }, a[SKIM_NTP_LEN];
  q[0] = 4 << 3 | 3;
  q[2] = 6;
  for (guint i = 0; i < 8; i++) { q[40 + i] = (guint8)(0xA0 + i); }
  SkimNtpTime t = { .on = TRUE, .utc_us = 1798748123456789.0, .disp_us = 1000, .ref_us = 1798748100000000.0, .refid = "TDF" };
  CHECK(skim_ntp_answer(q, sizeof q, &t, t.utc_us + 25, a), "a question is answered");
  CHECK(a[0] == (4 << 3 | 4) && a[1] == 1 && a[2] == 6 && (gint8)a[3] == -19, "leap, version, mode, stratum: %02x %u %u %d", a[0], a[1], a[2], (gint8)a[3]);
  CHECK(get32(a + 4) == 0 && get32(a + 8) == 65, "root delay 0, dispersion 1 ms: %u %u", get32(a + 4), get32(a + 8));
  CHECK(!memcmp(a + 12, "TDF\0", 4), "the reference's name");
  CHECK(fabs(get_time(a + 16) - t.ref_us) < 1, "the reference time");
  CHECK(!memcmp(a + 24, q + 40, 8), "the client's stamp back");
  CHECK(fabs(get_time(a + 32) - t.utc_us) < 1 && fabs(get_time(a + 40) - t.utc_us - 25) < 1, "in and out: %.1f %.1f", get_time(a + 32) - t.utc_us,
        get_time(a + 40) - t.utc_us);
  t.leap = TRUE;
  CHECK(skim_ntp_answer(q, sizeof q, &t, 0, a) && a[0] >> 6 == 1, "a leap second announced");
  t.on = FALSE;
  CHECK(skim_ntp_answer(q, sizeof q, &t, 0, a) && a[0] >> 6 == 3 && a[1] == 0 && !memcmp(a + 12, "INIT", 4), "no clock: said so");
  q[0] = 3 << 3 | 3;
  CHECK(skim_ntp_answer(q, sizeof q, &t, 0, a) && (a[0] >> 3 & 7) == 3, "version 3 answered as 3");
  static const guint8 NO[] = { 4 << 3 | 1, 4 << 3 | 2, 4 << 3 | 4, 4 << 3 | 5, 4 << 3 | 6, 2 << 3 | 7, 0 << 3 | 3, 5 << 3 | 3 };
  for (guint i = 0; i < sizeof NO; i++) {
    q[0] = NO[i];
    CHECK(!skim_ntp_answer(q, sizeof q, &t, 0, a), "first byte %02x is no question", NO[i]);
  }
  q[0] = 4 << 3 | 3;
  CHECK(!skim_ntp_answer(q, SKIM_NTP_LEN - 1, &t, 0, a), "too short");
}

/* One question from fd: 0 = no answer in ms, else its length; *off: the
 * server's clock less the one it is made from, µs. */
static gssize ask(int fd, guint8 first, gsize len, int ms, guint8 a[256], double *off) {
  guint8 q[256] = { 0 };
  q[0] = first;
  q[47] = 7;
  const gint64 t1 = skim_timesig_raw_us();
  if (send(fd, q, len, 0) != (gssize)len) { return -1; }
  struct pollfd p = { .fd = fd, .events = POLLIN };
  if (poll(&p, 1, ms) <= 0) { return 0; }
  const gssize n = recv(fd, a, 256, 0);
  const gint64 t4 = skim_timesig_raw_us();
  if (off && n >= (gssize)SKIM_NTP_LEN) { *off = (get_time(a + 32) - (double)t1 - UTC0 + get_time(a + 40) - (double)t4 - UTC0) / 2; }
  return n;
}

static int sock_to(int fam, guint16 port, const char *from) {
  const int fd = socket(fam, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) { return -1; }
  if (fam == AF_INET) {
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) }, me = { .sin_family = AF_INET };
    inet_pton(AF_INET, from, &me.sin_addr);
    if (bind(fd, (struct sockaddr *)&me, sizeof me) || connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
  } else {
    struct sockaddr_in6 a = { .sin6_family = AF_INET6, .sin6_port = htons(port), .sin6_addr = in6addr_loopback };
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
  }
  return fd;
}

static gboolean says(SkimHdNtpd *n, gboolean list, const char *what) {
  char *j = skim_hd_ntpd_json(n, list);
  const gboolean yes = strstr(j, what) != NULL;
  if (!yes) { printf("         %s\n", j); }
  g_free(j);
  return yes;
}

static void server(void) {
  const guint16 port = skim_test_ports(1);
  CHECK(port, "a free port");
  const SkimHdNtpdConfig c = { .port = port, .this_pc = TRUE, .clock = clock_cb };
  SkimHdNtpd *n = skim_hd_ntpd_new(&c);
  const int fd = sock_to(AF_INET, port, "127.0.0.1");
  guint8 a[256];
  double off = NAN;
  gssize got = 0;
  for (guint k = 0; k < 50 && got <= 0; k++) {         /* until its thread has the port   */
    got = ask(fd, 4 << 3 | 3, SKIM_NTP_LEN, 100, a, &off);
    if (got <= 0) { g_usleep(20000); }
  }
  CHECK(got == (gssize)SKIM_NTP_LEN && a[1] == 1, "asked over IPv4: %zd bytes", got);
  CHECK(fabs(off) < 1000, "its clock is %.0f us off the one it has", off);
  printf("ntp      over the loopback %+.0f us\n", off);
  guint8 b[256];
  CHECK(ask(fd, 4 << 3 | 3, 68, 1000, b, NULL) == (gssize)SKIM_NTP_LEN, "a question with a signature: the plain answer");
  CHECK(ask(fd, 2 << 3 | 7, 48, 120, b, NULL) == 0 && ask(fd, 2 << 3 | 6, 12, 120, b, NULL) == 0 && ask(fd, 4 << 3 | 3, 20, 120, b, NULL) == 0,
        "no control, no monitoring, nothing cut short");
  g_atomic_int_set(&runs, 0);
  CHECK(ask(fd, 4 << 3 | 3, 48, 1000, b, NULL) == 48 && b[0] >> 6 == 3 && b[1] == 0 && get32(b + 32) == 2208988800u, "the clock does not run: no time given");
  CHECK(says(n, FALSE, "\"synced\":false"), "… and the page has it");
  g_atomic_int_set(&runs, 1);
  CHECK(says(n, FALSE, "\"up\":true,\"why\":null") && says(n, FALSE, "\"synced\":true,\"clients\":1,") && says(n, TRUE, "\"addr\":\"127.0.0.1\""), "its state");
  char *few = skim_hd_ntpd_json(n, FALSE);
  CHECK(!strstr(few, "\"addr\""), "the clients' addresses only when asked for");
  g_free(few);
  /* another address of this computer: the flood below is not its fault */
  const int f2 = sock_to(AF_INET, port, "127.0.0.2");
  guint yes = 0;
  for (guint k = 0; k < 60; k++) { yes += ask(f2, 4 << 3 | 3, 48, 15, b, NULL) == 48; }
  CHECK(yes >= 20 && yes <= 32, "of 60 at once %u were answered", yes);
  CHECK(ask(fd, 4 << 3 | 3, 48, 1000, b, NULL) == 48, "the first client still is");
  const int f6 = sock_to(AF_INET6, port, NULL);
  if (f6 >= 0) {
    off = NAN;
    got = ask(f6, 4 << 3 | 3, 48, 1000, b, &off);
    CHECK(got == 48 && fabs(off) < 1000, "asked over IPv6: %zd bytes, %.0f us", got, off);
    close(f6);
  } else {
    printf("ntp      no IPv6 here: not asked\n");
  }
  /* a second server on the same port says why it is not one */
  SkimHdNtpd *m = skim_hd_ntpd_new(&c);
  gboolean said = FALSE;
  for (guint k = 0; k < 50 && !said; k++) {
    g_usleep(20000);
    char *j = skim_hd_ntpd_json(m, FALSE);
    said = strstr(j, "\"up\":false") && strstr(j, "is taken");
    g_free(j);
  }
  CHECK(said, "a port that is taken is said");
  skim_hd_ntpd_free(m);
  /* more addresses than it remembers: the ones of long ago go, a new one is
   * never kept out (under 400 a second, what all together may ask) */
  yes = 0;
  for (guint k = 0; k < 600; k++) {
    char from[32];
    g_snprintf(from, sizeof from, "127.7.%u.%u", k / 250, k % 250 + 1);
    const int f = sock_to(AF_INET, port, from);
    if (f < 0) { continue; }
    yes += ask(f, 4 << 3 | 3, 48, 500, b, NULL) == 48;
    close(f);
    g_usleep(3500);
  }
  CHECK(yes == 600, "of 600 addresses %u were answered", yes);
  CHECK(says(n, FALSE, "\"clients\":512,"), "it remembers 512 of them");
  close(fd);
  close(f2);
  skim_hd_ntpd_free(n);
  char *j = skim_hd_ntpd_json(NULL, TRUE);
  CHECK(!strcmp(j, "{\"on\":false}"), "off: %s", j);
  g_free(j);
}

/* the command that gives the right to the port: for a system unit and for the rest */
static void grant(void) {
  static const char *const REST[] = { NULL, "", "0::/user.slice/user-1000.slice/user@1000.service/app.slice/ionospotter.service\n", "0::/\n",
                                      "0::/system.slice/a b.service\n", "0::/system.slice/x$(id).service\n", "0::/system.slice/x'y.service\n",
                                      "0::/system.slice/-x.service\n", "0::/system.slice/run.scope\n" };
  for (guint i = 0; i < G_N_ELEMENTS(REST); i++) {
    char *c = skim_ntp_grant_command(123, REST[i]);
    CHECK(!g_strcmp0(c, "echo net.ipv4.ip_unprivileged_port_start=123 | sudo tee /etc/sysctl.d/60-ionospotter-ntp.conf && "
                        "sudo sysctl -p /etc/sysctl.d/60-ionospotter-ntp.conf"), "the right, case %u: %s", i, c);
    g_free(c);
  }
  static const char *const UNIT[][2] = { { "0::/system.slice/ionospotter.service\n", "ionospotter.service" },
                                         { "12:cpu:/\n1:name=systemd:/system.slice/ionospotter.service\n", "ionospotter.service" },
                                         { "0::/system.slice/system-iono.slice/iono@shack-2.service\n", "iono@shack-2.service" } };
  for (guint i = 0; i < G_N_ELEMENTS(UNIT); i++) {
    char *c = skim_ntp_grant_command(123, UNIT[i][0]), *file = g_strdup_printf("sudo tee /etc/systemd/system/%s.d/ntp.conf >", UNIT[i][1]),
         *end = g_strdup_printf("sudo systemctl restart %s", UNIT[i][1]);
    CHECK(c && strstr(c, file) && g_str_has_suffix(c, end) && strstr(c, "'[Service]\\nCapabilityBoundingSet=CAP_NET_BIND_SERVICE\\nAmbientCapabilities=CAP_NET_BIND_SERVICE\\n'"),
          "the right of the unit %s: %s", UNIT[i][1], c);
    g_free(end);
    g_free(file);
    g_free(c);
  }
  CHECK(!skim_ntp_grant_command(1123, UNIT[0][0]) && !skim_hd_ntpd_grant(NULL), "a port over 1023 needs none");
  /* a port this process may not have (run as root it may: then nothing to see) */
  const int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  const struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(1), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
  const gboolean refused = bind(s, (const struct sockaddr *)&a, sizeof a) && errno == EACCES;
  close(s);
  if (!refused) { printf("ntp      this process may have port 1: its refusal not tried\n"); return; }
  const SkimHdNtpdConfig c = { .port = 1, .this_pc = TRUE, .clock = clock_cb };
  SkimHdNtpd *n = skim_hd_ntpd_new(&c);
  char *g = NULL;
  for (guint k = 0; k < 100 && !g; k++) {
    g_usleep(20000);
    g = skim_hd_ntpd_grant(n);
  }
  CHECK(g && says(n, FALSE, "\"up\":false,\"why\":\"UDP port 1 needs a right"), "a port refused: the command, %s", g);
  g_free(g);
  skim_hd_ntpd_free(n);
}

int main(void) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  packet();
  grant();
  server();
  printf(bad ? "ntp: %u FAILED\n" : "ntp: ok\n", bad);
  return bad ? 1 : 0;
}
