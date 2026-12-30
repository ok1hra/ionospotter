/* server_telnet_test.c — gate `server-telnet` (docs/SERVER.md "Telnet"):
 * a client logs in and gets every spot under its station, in the station
 * feed's dialect; a station heard not calling CQ never; a bad login asked
 * again; the 9th connection from one address refused.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "server/telnet.h"

#include <gio/gio.h>
#include <math.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; g_printerr("FAIL %s:%d: ", __FILE__, __LINE__); \
  g_printerr(__VA_ARGS__); g_printerr("\n"); } } while (0)

/* Read from s until want is in what came (or 3 s); the loop runs meanwhile. */
static gboolean read_until(GSocket *s, GString *got, const char *want) {
  const gint64 end = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
  while (g_get_monotonic_time() < end) {
    while (g_main_context_iteration(NULL, FALSE)) {}
    char buf[512];
    const gssize n = g_socket_receive(s, buf, sizeof(buf), NULL, NULL);
    if (n > 0) { g_string_append_len(got, buf, n); }
    if (strstr(got->str, want)) { return TRUE; }
    g_usleep(5000);
  }
  return FALSE;
}

static GSocket *dial(guint16 port) {
  GSocket *s = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL);
  GInetAddress *lo = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
  GSocketAddress *sa = g_inet_socket_address_new(lo, port);
  g_socket_connect(s, sa, NULL, NULL);
  g_socket_set_blocking(s, FALSE);
  g_object_unref(sa);
  g_object_unref(lo);
  return s;
}

static void say(GSocket *s, const char *t) { g_socket_send(s, t, strlen(t), NULL, NULL); }

static void here(const char *login, gint64 since, gpointer user) {
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  g_string_append_printf(user, "[%s%s]", login, since > now - 60 && since <= now ? "" : " when?");
}

int main(void) {
  GError *e = NULL;
  SkimSrvTelnet *t = skim_srv_telnet_new("127.0.0.1", 0, "gate", &e);
  CHECK(t, "listen: %s", e ? e->message : "?");
  const guint16 port = skim_srv_telnet_port(t);
  GSocket *a = dial(port);
  GString *got = g_string_new(NULL);
  CHECK(read_until(a, got, "your call: "), "the prompt: %s", got->str);
  say(a, "x\r\n");
  g_string_truncate(got, 0);
  CHECK(read_until(a, got, "your call: "), "a bad call: asked again");
  say(a, "ok1abc\r\n");
  g_string_truncate(got, 0);
  CHECK(read_until(a, got, "hello OK1ABC"), "logged in: %s", got->str);
  CHECK(strstr(got->str, "Your call is shown"), "told that its call is shown: %s", got->str);
  GSocket *b = dial(port);
  g_string_truncate(got, 0);
  CHECK(read_until(b, got, "your call: "), "another one at the prompt");
  g_string_truncate(got, 0);
  skim_srv_telnet_here(t, here, got);
  CHECK(strcmp(got->str, "[OK1ABC][]") == 0, "who is here: one by its call, one at the prompt: %s", got->str);
  g_object_unref(b);
  for (int i = 0; i < 50; i++) { g_main_context_iteration(NULL, FALSE); g_usleep(2000); }
  CHECK(skim_srv_telnet_clients(t) == 1, "the second one left");

  SkimUpSpot s = { .ts = 1800000000, .hz = 7046500, .snr = 31, .wpm = 25, .ph = NAN };
  g_strlcpy(s.call, "OK1MCK", sizeof(s.call));
  g_strlcpy(s.mode, "CW", sizeof(s.mode));
  SkimUpSpot n = s;
  g_strlcpy(n.call, "DL9NOT", sizeof(n.call));
  n.nocq = TRUE;
  skim_srv_telnet_spot(t, "OK1HRA", &n);       /* never out */
  skim_srv_telnet_spot(t, "OK1HRA", &s);
  skim_srv_telnet_spot(t, "OK1BR", &s);        /* every station's: twice */
  SkimUpSpot f = { .ts = 1800000000, .hz = 14075600, .snr = -12, .wpm = NAN, .ph = NAN };
  g_strlcpy(f.call, "JA1XYZ", sizeof(f.call));
  g_strlcpy(f.mode, "FT8", sizeof(f.mode));
  g_strlcpy(f.msg, "CQ JA1XYZ PM95", sizeof(f.msg));
  skim_srv_telnet_spot(t, "OK1BR", &f);
  g_string_truncate(got, 0);
  CHECK(read_until(a, got, "JA1XYZ"), "the lines came: %s", got->str);
  CHECK(strstr(got->str, "DX de OK1HRA-#:   7046.5  OK1MCK       CW    31 dB  25 WPM  CQ      0800Z\r\n") != NULL,
        "the station feed's dialect, under its station: [%s]", got->str);
  CHECK(strstr(got->str, "DX de OK1BR-#:    7046.5  OK1MCK") != NULL, "the second station's own line");
  CHECK(strstr(got->str, "JA1XYZ       FT8  -12 dB  CQ              0800Z") != NULL, "FT8 as the feed has it");
  CHECK(!strstr(got->str, "DL9NOT"), "not calling CQ: never");

  GSocket *more[9];
  for (int i = 0; i < 8; i++) { more[i] = dial(port); }
  GString *g2 = g_string_new(NULL);
  CHECK(read_until(more[7], g2, "too many connections"), "the 9th from one address refused: %s", g2->str);
  g_string_free(g2, TRUE);
  for (int i = 0; i < 8; i++) { g_object_unref(more[i]); }
  for (int i = 0; i < 50; i++) { g_main_context_iteration(NULL, FALSE); g_usleep(2000); }

  /* a stranger who never says a call, and one who pours text in: let go */
  GSocket *w = dial(port), *z = dial(port);
  g2 = g_string_new(NULL);
  for (int i = 0; i < 10; i++) { say(w, "?\r\n"); }
  gboolean gone = FALSE;
  for (int i = 0; i < 300 && !gone; i++) {
    char b[512];
    g_main_context_iteration(NULL, FALSE);
    gone = g_socket_receive(w, b, sizeof(b), NULL, NULL) == 0;
    g_usleep(2000);
  }
  CHECK(gone, "ten wrong calls: let go");
  say(z, "ok2abc\r\n");
  CHECK(read_until(z, g2, "hello OK2ABC"), "another one logged in: %s", g2->str);
  char junk[2048];
  memset(junk, 'x', sizeof(junk) - 2);
  junk[300] = junk[700] = junk[1100] = junk[1500] = junk[1900] = '\n';
  junk[sizeof(junk) - 2] = '\n';
  junk[sizeof(junk) - 1] = '\0';
  gone = FALSE;
  for (int i = 0; i < 300 && !gone; i++) {
    char b[512];
    if (i < 12) { say(z, junk); }
    g_main_context_iteration(NULL, FALSE);
    GError *re = NULL;
    const gssize got_n = g_socket_receive(z, b, sizeof(b), NULL, &re);
    gone = got_n == 0 || (got_n < 0 && !g_error_matches(re, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK));
    g_clear_error(&re);
    g_usleep(2000);
  }
  CHECK(gone, "one that pours text in: let go");
  g_string_free(g2, TRUE);
  g_object_unref(w);
  g_object_unref(z);
  say(a, "bye\r\n");
  for (int i = 0; i < 50; i++) { g_main_context_iteration(NULL, FALSE); g_usleep(2000); }
  CHECK(skim_srv_telnet_clients(t) <= 8, "bye: gone");
  g_object_unref(a);
  g_string_free(got, TRUE);
  skim_srv_telnet_free(t);
  if (fails) { g_printerr("server-telnet: %d failed\n", fails); return 1; }
  g_print("server-telnet: all passed\n");
  return 0;
}
