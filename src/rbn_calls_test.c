/* Gate rbn-calls: the air's dictionary from the RBN's telnet (rbn_calls.c) —
 * the line parser, then a fake RBN (the login prompt, CW spots, RTTY, this
 * station's own spots, nonsense): the CW spots of others counted, today's
 * file written, the dictionary global while it runs.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "headless/rbn_calls.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

static int fails;
static void check(const char *what, gboolean ok) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) { fails++; }
}

static gpointer fake_rbn(gpointer data) {
  GSocketListener *l = data;
  GSocketConnection *c = g_socket_listener_accept(l, NULL, NULL, NULL);
  if (!c) { return NULL; }
  GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(c));
  GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(c));
  g_output_stream_write_all(out, "Please enter your call: ", 24, NULL, NULL, NULL);
  char buf[64];
  g_input_stream_read(in, buf, sizeof buf, NULL, NULL);                 /* the login */
  static const char *const L[] = {
    "DX de DL1RBN-#:   7012.1  OK1ABC         CW    12 dB  25 WPM  CQ      1234Z\r\n",
    "DX de G4RBN-2-#:  7012.1  ok1abc         CW     9 dB  25 WPM  CQ      1234Z\r\n",
    "DX de K1RA-#:    14025.0  W1AW           CW    20 dB  20 WPM  CQ      1234Z\r\n",
    "DX de K1RA-#:    14085.0  W1AW           RTTY  20 dB  45 BPS  CQ      1234Z\r\n",
    "DX de OK1TST-#:   7012.1  OK1ABC         CW    30 dB  25 WPM  CQ      1234Z\r\n",
    "DX de OK1TST-1-#: 7012.1  OK1ABC         CW    30 dB  25 WPM  CQ      1234Z\r\n",
    "DX de X-#: nonsense\r\n",
    "Local users: 735\r\n",
  };
  for (guint i = 0; i < G_N_ELEMENTS(L); i++) { g_output_stream_write_all(out, L[i], strlen(L[i]), NULL, NULL, NULL); }
  g_usleep(3 * G_USEC_PER_SEC);
  g_io_stream_close(G_IO_STREAM(c), NULL, NULL);
  g_object_unref(c);
  return NULL;
}

int main(void) {
  char sp[32], call[32];
  check("a CW spot: the spotter without -#, the call",
        skim_hd_rbn_calls_line("DX de KC2DAC-#: 28217.70  K4PAR/B        CW     3 dB  13 WPM  BEACON  0000Z",
                               sp, sizeof sp, call, sizeof call) && strcmp(sp, "KC2DAC") == 0 &&
        strcmp(call, "K4PAR/B") == 0);
  check("a numbered skimmer: its call alone",
        skim_hd_rbn_calls_line("DX de K1RA-4-#:  3527.00  KE8UEX  CW 17 dB  24 WPM  CQ  0000Z", sp, sizeof sp, call,
                               sizeof call) && strcmp(sp, "K1RA") == 0 && strcmp(call, "KE8UEX") == 0);
  check("RTTY: not a CW spot",
        !skim_hd_rbn_calls_line("DX de K1RA-#: 14085.0  W1AW  RTTY 20 dB 45 BPS CQ 1234Z", sp, sizeof sp, call,
                                sizeof call));
  check("no spot", !skim_hd_rbn_calls_line("Spot rate: 7/s (25,269/h)", sp, sizeof sp, call, sizeof call));

  GSocketListener *l = g_socket_listener_new();
  GError *e = NULL;
  const guint16 port = g_socket_listener_add_any_inet_port(l, NULL, &e);
  check("a fake RBN listens", port != 0);
  GThread *srv = g_thread_new("fake-rbn", fake_rbn, l);
  char *dir = g_dir_make_tmp("rbn-calls-XXXXXX", NULL);
  check("no call: refused", skim_hd_rbn_calls_start(dir, "127.0.0.1:1", "", NULL) == NULL);
  char *hp = g_strdup_printf("127.0.0.1:%u", port);
  SkimHdRbnCalls *r = skim_hd_rbn_calls_start(dir, hp, "ok1tst", &e);
  check("started", r != NULL);
  check("the dictionary is the process's", skim_known_global() != NULL);
  char *j = NULL;
  for (int t = 0; t < 50; t++) {
    g_free(j);
    j = skim_hd_rbn_calls_json(r);
    if (strstr(j, "\"today\":3")) { break; }
    g_usleep(100000);
  }
  printf("     %s\n", j);
  check("3 CW spots of others counted (RTTY, own and nonsense left out)", strstr(j, "\"today\":3,") != NULL);
  check("2 calls today", strstr(j, "\"calls\":2,") != NULL);
  g_free(j);
  g_usleep(2500000);                                                    /* listened a while */
  skim_hd_rbn_calls_stop(r);
  check("stopped: no dictionary", skim_known_global() == NULL);
  GDateTime *now = g_date_time_new_now_utc();
  char *name = g_date_time_format(now, "%Y%m%d.tsv");
  g_date_time_unref(now);
  char *p = g_build_filename(dir, name, NULL);
  gchar *txt = NULL;
  check("today's file written", g_file_get_contents(p, &txt, NULL, NULL));
  printf("     %s", txt ? txt : "\n");
  check("… with its calls", txt && strstr(txt, "\nOK1ABC\t2\nW1AW\t1\n") != NULL);
  check("… and the seconds listened (2 or 3)", txt && (g_str_has_prefix(txt, "# seconds 2\n") ||
                                                         g_str_has_prefix(txt, "# seconds 3\n")));
  g_free(txt);
  g_unlink(p);
  g_free(p);
  g_free(name);
  g_rmdir(dir);
  g_free(dir);
  g_free(hp);
  g_thread_join(srv);
  g_object_unref(l);
  printf("%s\n", fails ? "FAILED" : "PASSED");
  return fails ? 1 : 0;
}
