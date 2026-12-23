/* igate_test.c — the gate `igate` (igate.h).
 *
 *   1. open-hf-2800 v0.6.1-beta.3's own unit tests of ohf-igate (aprs.rs,
 *      model.rs, sondehub.rs: every schema, the edge cases, the TNC2 relay's
 *      refusals, Mic-E, calls APRS-IS would drop), their events and asserts
 *      as upstream writes them, plus whole lines worked out by hand;
 *   2. WIFILT's js8-aprs-gate-smoke.js frames (its qAR is our qAO: we never
 *      transmit), the CMD's refusals;
 *   3. the client against stand-ins on 127.0.0.1: an APRS-IS server (the
 *      login, # logresp verified, the lines, a frame once in 120 s, its own
 *      call's TNC2 left out, the server gone and the next line on a new
 *      login; an unverified login sends nothing), a SondeHub (a PUT whose
 *      body is the array, 500 tried again, 400 dropped).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "headless/igate.h"

#include <gio/gio.h>
#include <libsoup/soup.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static int fails, checks;

#define CHECK(cond, ...)                                                                              \
  do {                                                                                                \
    checks++;                                                                                         \
    if (!(cond)) {                                                                                    \
      fails++;                                                                                        \
      printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                     \
      printf(__VA_ARGS__);                                                                            \
      putchar('\n');                                                                                  \
    }                                                                                                 \
  } while (0)

static gboolean has(const char *s, const char *sub) { return s && strstr(s, sub) != NULL; }

/* upstream's sample_event */
static SkimIgateOhfd sample(guint schema, const char *payload) {
  SkimIgateOhfd e = { .mode = "OHFD60", .rf_hz = 14074000.0, .snr_db = -23.5, .drift = 0.4, .call = "NT7S-11",
                      .grid = "CN85kb", .has_pwr = TRUE, .pwr_dbm = 10, .seq = 5, .schema = schema,
                      .payload = payload };
  return e;
}

static void upstream_aprs(void) {
  SkimIgateOhfd e = sample(0, "{\"kind\":\"beacon\",\"caps\":1,\"tag\":\"POTA\"}");
  char *p0 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(p0 && g_str_has_prefix(p0, "NT7S-11>APOHF1,qAO,K7RX:!45"), "p0 %s", p0);
  CHECK(!has(p0, "TCPIP*"), "p0 TCPIP* %s", p0);
  CHECK(has(p0, "POTA OHFD60 -23.5dB +10dBm"), "p0 comment %s", p0);
  /* by hand: CN85kb's centre 45.0625 N 123.125 W */
  CHECK(p0 && !strcmp(p0, "NT7S-11>APOHF1,qAO,K7RX:!4503.75N/12307.50W-POTA OHFD60 -23.5dB +10dBm +0.4Hz/m 14.0740MHz"),
        "p0 whole %s", p0);
  printf("  schema 0: %s\n", p0);
  g_free(p0);

  e = sample(1, "{\"kind\":\"balloon\",\"grid8_suffix\":42,\"altitude_m\":10000,\"temp_c\":-35,\"voltage_mv\":3900,"
                "\"speed_kt\":22}");
  char *p1 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(p1, "/A=032808"), "p1 alt %s", p1);
  CHECK(has(p1, "-35C 3.90V 22kt"), "p1 extras %s", p1);
  CHECK(has(p1, ":!") && has(p1, "O/A="), "p1 symbol %s", p1);
  printf("  schema 1: %s\n", p1);
  g_free(p1);

  e = sample(2, "{\"kind\":\"weather\",\"temp_c\":20,\"humidity_pct\":65,\"pressure_hpa\":1013,\"wind_kt\":10,"
                "\"voltage_v\":12.6}");
  char *p2 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(p2, "t068h65b10130"), "p2 %s", p2);
  CHECK(has(p2, "_.../012g...t068h65b10130 12.6V OHFD60"), "p2 whole %s", p2);
  printf("  schema 2: %s\n", p2);
  g_free(p2);

  e = sample(3, "{\"kind\":\"aprs_telemetry\",\"ch\":[1,2,3,4],\"digital_bits\":42}");
  char *p3 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(p3 && g_str_has_suffix(p3, ":T#005,001,002,003,004,000,10101000"), "p3 %s", p3);
  printf("  schema 3: %s\n", p3);
  g_free(p3);

  e = sample(4, "{\"kind\":\"short_text\",\"category\":1,\"text\":\"HI\\r\\nTEST\"}");
  char *p4 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(p4 && !strchr(p4, '\r') && !strchr(p4, '\n'), "p4 CRLF");
  CHECK(has(p4, "HITEST"), "p4 %s", p4);
  CHECK(has(p4, ":>OHFD60 -23.5dB +10dBm +0.4Hz/m 14.0740MHz [c1] HITEST"), "p4 whole %s", p4);
  printf("  schema 4: %s\n", p4);
  g_free(p4);

  e = sample(5, "{\"kind\":\"extended_call\",\"call_suffix\":\"ABC\",\"caps\":0,\"aux14\":0}");
  e.call = "NT7SABC-1";
  char *p5 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(p5 && g_str_has_prefix(p5, "NT7SABC-1>APOHF1,qAO,K7RX:>NT7SABC-1 OHFD60"), "p5 %s", p5);
  g_free(p5);

  e = sample(6, "{\"kind\":\"precision_pos\",\"lat_sub7\":64,\"lon_sub7\":64,\"course_deg6\":15,\"speed_kt\":12}");
  char *p6 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(p6, ">090/012"), "p6 %s", p6);
  /* sub 64/128 = the subsquare's middle: CN85kb's centre again */
  CHECK(has(p6, ":!4503.75N/12307.50W>090/012 OHFD60"), "p6 whole %s", p6);
  printf("  schema 6: %s\n", p6);
  g_free(p6);

  e = sample(7, "{\"kind\":\"raw\",\"bits38_hex\":\"0x1\"}");
  CHECK(!skim_igate_ohfd_aprs(&e, "K7RX"), "schema 7 is not for APRS-IS");

  /* our own JSON as ohfd_payload_json writes it (nulls, the status bits) */
  e = sample(1, "{\"kind\":\"balloon\",\"grid8_suffix\":null,\"altitude_m\":9990,\"temp_c\":null,\"voltage_mv\":null,"
                "\"speed_kt\":null,\"gps_live\":true,\"status_bits\":0}");
  char *q1 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(q1 && g_str_has_suffix(q1, ":!4503.75N/12307.50WO/A=032776 OHFD60 -23.5dB +10dBm +0.4Hz/m 14.0740MHz"),
        "balloon with nulls %s", q1);
  g_free(q1);
  e = sample(0, "{\"kind\":\"beacon\",\"caps\":0,\"tag\":\"\"}");
  e.grid = "";
  e.has_pwr = FALSE;
  e.drift = 0.01;
  e.rf_hz = 0;
  char *q0 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(q0 && !strcmp(q0, "NT7S-11>APOHF1,qAO,K7RX:>OHFD60 -23.5dB"), "a beacon without a fix %s", q0);
  g_free(q0);
}

static void upstream_edges(void) {
  char *login = skim_igate_login("K7RX\r\nFAKE>APRS:hi", "12345", "app 1.0");
  int nl = 0;
  for (const char *p = login; *p; p++) { nl += *p == '\n'; }
  CHECK(nl == 1 && g_str_has_suffix(login, "\r\n"), "login %s", login);
  CHECK(!strcmp(login, "user K7RXFAKE>APRS:H pass 12345 vers app 1.0\r\n"), "login whole %s", login);
  g_free(login);

  char la[10], lo[11];
  skim_igate_latlon(45.99999, -122.99999, la, lo);
  CHECK(!strcmp(la, "4600.00N") && !strcmp(lo, "12300.00W"), "carry %s %s", la, lo);
  skim_igate_latlon(-90.0, 180.0, la, lo);
  CHECK(!strcmp(la, "9000.00S") && !strcmp(lo, "18000.00E"), "poles %s %s", la, lo);

  SkimIgateOhfd e = sample(2, "{\"kind\":\"weather\",\"humidity_pct\":0}");
  char *wx0 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(wx0, "h.."), "humidity 0 %s", wx0);
  g_free(wx0);
  e = sample(2, "{\"kind\":\"weather\",\"temp_c\":-45,\"humidity_pct\":100}");
  char *wx1 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(wx1, "t-49h00b....."), "cold and wet %s", wx1);
  g_free(wx1);

  e = sample(1, "{\"kind\":\"balloon\",\"altitude_m\":5000,\"gps_live\":false}");
  CHECK(!skim_igate_ohfd_aprs(&e, "K7RX"), "a stale balloon is skipped");

  CHECK(!skim_igate_tnc2("W7AW", (const guint8 *)"}FORGED>APRS:boom", 17, "K7RX"), "third party");
  CHECK(!skim_igate_tnc2("W7AW", (const guint8 *)"plain text", 10, "K7RX"), "no DTI");
  CHECK(!skim_igate_tnc2("--", (const guint8 *)">status", 7, "K7RX"), "call --");
  CHECK(!skim_igate_tnc2("AA", (const guint8 *)">status", 7, "K7RX"), "call AA");
  char *ok = skim_igate_tnc2("W7AW-9", (const guint8 *)">hello", 6, "K7RX");
  CHECK(ok && !strcmp(ok, "W7AW-9>APOHF1,qAO,K7RX:>hello"), "tnc2 %s", ok);
  g_free(ok);
  /* the Open Spec's stream-11 vector, from a DGRAM */
  const char *spec = "!4506.92N/12312.30W-POTA US-3186";
  char *sp = skim_igate_tnc2("NT7S", (const guint8 *)spec, strlen(spec), "OK1HRA-10");
  CHECK(sp && !strcmp(sp, "NT7S>APOHF1,qAO,OK1HRA-10:!4506.92N/12312.30W-POTA US-3186"), "spec %s", sp);
  g_free(sp);
  CHECK(!skim_igate_tnc2("NT7S", (const guint8 *)"\xff>x", 3, "K7RX"), "not UTF-8");
  char *tr = skim_igate_tnc2("NT7S", (const guint8 *)"  >a\x01" "b  ", 8, "K7RX");
  CHECK(tr && g_str_has_suffix(tr, ":>ab"), "trimmed, control out %s", tr);
  g_free(tr);

  /* Mic-E */
  CHECK(!skim_igate_tnc2("W7AW-9", (const guint8 *)"`c]Sl!.>/]\"4(}=", 15, "K7RX"), "Mic-E `");
  CHECK(!skim_igate_tnc2("W7AW-9", (const guint8 *)"'c]Sl!.>/]", 10, "K7RX"), "Mic-E '");
  char *pos = skim_igate_tnc2("W7AW-9", (const guint8 *)"!4530.00N/12240.00W>x", 21, "K7RX");
  CHECK(pos != NULL, "a plain position");
  g_free(pos);

  /* sources APRS-IS would drop */
  const char *bad[] = { "NT7S/P-11", "W1AB/P", "VP2E/W1AB", "VK2FABCDE-1" };
  for (guint i = 0; i < G_N_ELEMENTS(bad); i++) {
    e = sample(0, "{\"kind\":\"beacon\",\"caps\":0,\"tag\":\"\"}");
    e.call = bad[i];
    CHECK(!skim_igate_ohfd_aprs(&e, "K7RX"), "OHFD source %s", bad[i]);
    CHECK(!skim_igate_tnc2(bad[i], (const guint8 *)">status", 7, "K7RX"), "TNC2 source %s", bad[i]);
  }
  e = sample(5, "{\"kind\":\"extended_call\",\"call_suffix\":\"/P\"}");
  e.call = "NT7S/P-11";
  CHECK(!skim_igate_ohfd_aprs(&e, "K7RX"), "extended /P");
  e = sample(0, "{\"kind\":\"beacon\",\"caps\":0,\"tag\":\"\"}");
  CHECK(!skim_igate_ohfd_aprs(&e, "K7RX/P"), "a portable igate");
  e.call = "VK2FAB-11";
  char *v9 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(v9 != NULL, "9 characters");
  g_free(v9);
  e.call = "NT7S-0";
  char *s0 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(s0 && g_str_has_prefix(s0, "NT7S>APOHF1"), "SSID 0 dropped %s", s0);
  g_free(s0);
  e.call = "NT7S-16";
  CHECK(!skim_igate_ohfd_aprs(&e, "K7RX"), "SSID 16");
  CHECK(!skim_igate_ohfd_aprs(&e, "N0CALL"), "N0CALL igate");
}

static void upstream_model(void) {
  double la, lo;
  CHECK(skim_igate_grid_ll("CN85", &la, &lo) && fabs(la - 45.5) < 1e-6 && fabs(lo + 123.0) < 1e-6, "CN85 %f %f", la, lo);
  CHECK(skim_igate_grid_ll("CN85kb", &la, &lo) && fabs(la - 45.0625) < 1e-4 && fabs(lo + 123.125) < 1e-4, "CN85kb");
  double l8, o8;
  CHECK(skim_igate_grid_ll("CN85kb42", &l8, &o8) && fabs(l8 - la) < 0.05 && fabs(o8 - lo) < 0.05, "CN85kb42");
  CHECK(!skim_igate_grid_ll("ZZ99", &la, &lo), "ZZ99");
  CHECK(!skim_igate_grid_ll("CN8", &la, &lo), "CN8");
  CHECK(skim_igate_grid_ll("JO60", &la, &lo) && fabs(la - 50.5) < 1e-9 && fabs(lo - 13.0) < 1e-9, "JO60 %f %f", la, lo);
  CHECK(skim_igate_passcode("N0CALL") == 13023, "N0CALL %u", skim_igate_passcode("N0CALL"));
  CHECK(skim_igate_passcode("n0call-7") == 13023, "n0call-7");
  CHECK(skim_igate_passcode("NT7S") == skim_igate_passcode("NT7S-10"), "SSID out");
  CHECK(skim_igate_passcode("NT7S") <= 0x7fff, "15 bits");
  CHECK(skim_igate_same_base("ok1hra-10", "OK1HRA"), "same base");
  CHECK(!skim_igate_same_base("OK1HRA", "OK1HR"), "another base");
}

static void upstream_sondehub(void) {
  SkimIgateOhfd e = sample(1, "{\"kind\":\"balloon\",\"grid8_suffix\":42,\"altitude_m\":12000,\"temp_c\":-40,"
                              "\"voltage_mv\":4100,\"speed_kt\":30}");
  e.snr_db = -24.0;
  e.seq = 2;
  const gint64 t = 1797624000;                       /* 2026-12-18T20:00:00Z */
  char *a = skim_igate_sondehub(&e, "K7RX", "CN85", "IonoSpotter 0.18.3", t, 0);
  CHECK(has(a, "\"payload_callsign\":\"NT7S-11\""), "payload call %s", a);
  CHECK(has(a, "\"uploader_callsign\":\"K7RX\""), "uploader");
  CHECK(has(a, "\"alt\":12000.0"), "alt");
  CHECK(has(a, "\"temp\":-40"), "temp");
  CHECK(has(a, "\"batt\":4.100"), "batt");
  CHECK(has(a, "\"modulation\":\"OHFD60\""), "modulation");
  CHECK(has(a, "\"frequency\":14.074000"), "frequency");
  CHECK(has(a, "\"datetime\":\"2026-12-18T20:00:00Z\""), "falls back to the decode time %s", a);
  CHECK(has(a, "\"uploader_position\":[45.5000,-123.0000,0.0]"), "the square's centre");
  CHECK(has(a, "\"vel_h\":15.433"), "vel_h");
  CHECK(a && a[0] == '[' && g_str_has_suffix(a, "}]"), "an array of one");
  printf("  SondeHub: %s\n", a);
  g_free(a);
  a = skim_igate_sondehub(&e, "K7RX", "CN85", "x", t, t - 73);
  CHECK(has(a, "\"datetime\":\"2026-12-18T19:58:47Z\"") && has(a, "\"time_received\":\"2026-12-18T20:00:00Z\""),
        "the frame's time %s", a);
  g_free(a);
  /* the uploader's place: 4 characters of the locator, never more */
  a = skim_igate_sondehub(&e, "OK1HRA", "JO60WA", "x", t, 0);
  CHECK(has(a, "\"uploader_position\":[50.5000,13.0000,0.0]"), "JO60WA → JO60's centre %s", a);
  g_free(a);
  a = skim_igate_sondehub(&e, "OK1HRA", "", "x", t, 0);
  CHECK(a && !has(a, "uploader_position"), "no locator, no position");
  g_free(a);
  e.schema = 0;
  CHECK(!skim_igate_sondehub(&e, "K7RX", "CN85", "x", t, 0), "schema 0");
  e.schema = 1;
  e.payload = "{\"kind\":\"balloon\"}";
  CHECK(!skim_igate_sondehub(&e, "K7RX", "CN85", "x", t, 0), "no altitude");
  e.payload = "{\"kind\":\"balloon\",\"altitude_m\":5000,\"gps_live\":false}";
  CHECK(!skim_igate_sondehub(&e, "K7RX", "CN85", "x", t, 0), "a stale balloon");
}

static void wifilt_js8(void) {
  char *g1 = skim_igate_js8_grid("OK2ABC", "JN79NX", 14079200, -7, "OK1HRA-10");
  CHECK(g1 && !strcmp(g1, "OK2ABC>APJ8CL,qAO,OK1HRA-10:=4958.75N/01507.50EG#JS8 14.079200MHz -07dB"), "grid %s", g1);
  g_free(g1);
  char *g2 = skim_igate_js8_grid("OK2ABC/P", "JN79NX", 14079200, 3, "OK1HRA-10");
  CHECK(g2 && !strcmp(g2, "OK2ABC>APJ8CL,qAO,OK1HRA-10:=4958.75N/01507.50EG#JS8 OK2ABC/P 14.079200MHz +03dB"),
        "portable %s", g2);
  g_free(g2);
  char *g3 = skim_igate_js8_grid("OK2ABC/7", "jn79", 0, 12, "OK1HRA-10");
  CHECK(g3 && !strcmp(g3, "OK2ABC-7>APJ8CL,qAO,OK1HRA-10:=4930.00N/01500.00EG#JS8 OK2ABC/7 +12dB"), "/7 → -7 %s", g3);
  g_free(g3);
  CHECK(!skim_igate_js8_grid("OK2ABC", "XX", 0, 0, "OK1HRA-10"), "grid XX");
  const char *why = NULL;
  char *c1 = skim_igate_js8_cmd("OK2ABC", ":SMSGTE   :@+420123456789 AHOJ", "OK1HRA-10", &why);
  CHECK(c1 && !strcmp(c1, "OK2ABC>APJ8CL,qAO,OK1HRA-10::SMSGTE   :@+420123456789 AHOJ"), "cmd %s (%s)", c1, why);
  g_free(c1);
  char *c2 = skim_igate_js8_cmd("OK2ABC", ":smsgte:hi there", "OK1HRA-10", &why);
  CHECK(c2 && !strcmp(c2, "OK2ABC>APJ8CL,qAO,OK1HRA-10::SMSGTE   :hi there"), "addressee padded %s", c2);
  g_free(c2);
  CHECK(!skim_igate_js8_cmd("OK2ABC", ":SMSGTE:HI\nOK2ABC>APRS:FORGED", "OK1HRA-10", &why) && why &&
        has(why, "control"), "a second packet (%s)", why);
  CHECK(!skim_igate_js8_cmd("OK2ABC", "SMSGTE HI", "OK1HRA-10", &why) && has(why, "not an APRS"), "no colons");
  CHECK(!skim_igate_js8_cmd("OK2ABC", ":TOOLONGADDR:HI", "OK1HRA-10", &why), "addressee > 9");
  CHECK(!skim_igate_js8_cmd("OK2ABC", ":SMSGTE:   ", "OK1HRA-10", &why), "empty text");
  char t68[80];
  memset(t68, 'A', 68);
  t68[68] = 0;
  char *long_ = g_strdup_printf(":SMSGTE:%s", t68);
  CHECK(!skim_igate_js8_cmd("OK2ABC", long_, "OK1HRA-10", &why) && has(why, "67"), "68 characters (%s)", why);
  g_free(long_);
  CHECK(!skim_igate_js8_cmd("@ALLCALL", ":SMSGTE:HI", "OK1HRA-10", &why) && has(why, "sender"), "a group sends");
}

/* ---- the stand-ins ------------------------------------------------------------------- */

typedef struct {
  GSocketListener *l;
  guint16 port;
  gboolean verified;                 /* the logresp it gives */
  int conns;                         /* connections to take */
  GMutex mu;
  GPtrArray *lines;                  /* every line after the login, "<conn>|<line>" */
  char *login;
  int seen;                          /* connections seen */
} Srv;

static gpointer srv_run(gpointer u) {
  Srv *s = u;
  for (int c = 0; c < s->conns; c++) {
    GSocketConnection *k = g_socket_listener_accept(s->l, NULL, NULL, NULL);
    if (!k) { break; }
    g_mutex_lock(&s->mu);
    s->seen++;
    g_mutex_unlock(&s->mu);
    GDataInputStream *in = g_data_input_stream_new(g_io_stream_get_input_stream(G_IO_STREAM(k)));
    GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(k));
    g_output_stream_write_all(out, "# aprsc 2.1.19 stand-in\r\n", 25, NULL, NULL, NULL);
    char *l = g_data_input_stream_read_line(in, NULL, NULL, NULL);
    if (l) { g_strchomp(l); }
    g_mutex_lock(&s->mu);
    g_free(s->login);
    s->login = l;
    g_mutex_unlock(&s->mu);
    const char *r = s->verified ? "# logresp OK1HRA-10 verified, server T2TEST\r\n"
                                : "# logresp OK1HRA-10 unverified, server T2TEST\r\n";
    g_output_stream_write_all(out, r, strlen(r), NULL, NULL, NULL);
    /* the first connection: one line, then it closes (a server's restart) */
    for (int n = 0; ; n++) {
      if (c == 0 && s->conns > 1 && n == 1) { break; }
      char *x = g_data_input_stream_read_line(in, NULL, NULL, NULL);
      if (!x) { break; }
      g_strchomp(x);
      g_mutex_lock(&s->mu);
      g_ptr_array_add(s->lines, g_strdup_printf("%d|%s", c, x));
      g_mutex_unlock(&s->mu);
      g_free(x);
      g_output_stream_write_all(out, "# keepalive\r\n", 13, NULL, NULL, NULL);
    }
    g_object_unref(in);
    g_io_stream_close(G_IO_STREAM(k), NULL, NULL);
    g_object_unref(k);
  }
  return NULL;
}

static void srv_start(Srv *s) {
  g_mutex_init(&s->mu);
  s->lines = g_ptr_array_new_with_free_func(g_free);
  s->l = g_socket_listener_new();
  GInetAddress *lo = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
  GSocketAddress *sa = g_inet_socket_address_new(lo, 0);
  GSocketAddress *eff = NULL;
  g_socket_listener_add_address(s->l, sa, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL, &eff, NULL);
  s->port = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(eff));
  g_object_unref(eff);
  g_object_unref(sa);
  g_object_unref(lo);
}

static int srv_count(Srv *s) {
  g_mutex_lock(&s->mu);
  const int n = (int)s->lines->len;
  g_mutex_unlock(&s->mu);
  return n;
}

static void spin(int ms) {
  const gint64 end = g_get_monotonic_time() + ms * 1000;
  while (g_get_monotonic_time() < end) {
    g_main_context_iteration(NULL, FALSE);
    g_usleep(5000);
  }
}

static gboolean wait_for(Srv *s, int n, int ms) {
  const gint64 end = g_get_monotonic_time() + ms * 1000;
  while (srv_count(s) < n && g_get_monotonic_time() < end) { spin(20); }
  return srv_count(s) >= n;
}

static const char *line_at(Srv *s, guint i) { return i < s->lines->len ? g_ptr_array_index(s->lines, i) : ""; }

static void client_aprs(void) {
  Srv s = { .verified = TRUE, .conns = 2 };
  srv_start(&s);
  GThread *th = g_thread_new("aprs-is", srv_run, &s);
  char server[32];
  g_snprintf(server, sizeof server, "127.0.0.1:%u", s.port);
  SkimHdIgateConfig c = { .aprs = TRUE, .call = "OK1HRA-10", .passcode = "12345", .server = server,
                          .version = "IonoSpotter 0.18.3", .retry_s = 1 };
  SkimHdIgate *g = skim_hd_igate_new(&c);
  SkimIgateOhfd e = sample(0, "{\"kind\":\"beacon\",\"caps\":1,\"tag\":\"POTA\"}");
  skim_hd_igate_ohfd(g, &e, "20m", 0, 3);
  skim_hd_igate_ohfd(g, &e, "20m", 0, 3);            /* the same frame: once in 120 s */
  CHECK(wait_for(&s, 1, 5000), "the first line arrives");
  CHECK(!strcmp(s.login ? s.login : "", "user OK1HRA-10 pass 12345 vers IonoSpotter 0.18.3"), "login %s", s.login);
  CHECK(has(line_at(&s, 0), "0|NT7S-11>APOHF1,qAO,OK1HRA-10:!4503.75N/12307.50W-POTA"), "line %s", line_at(&s, 0));
  spin(400);                                       /* the server closes after one line */
  skim_hd_igate_tnc2(g, "OK1HRA", (const guint8 *)">own", 4);   /* our own call back: not relayed */
  skim_hd_igate_tnc2(g, "W7AW-9", (const guint8 *)">hello", 6);
  skim_hd_igate_tnc2(g, "W7AW-9", (const guint8 *)">hello", 6);
  e.seq = 6;
  skim_hd_igate_ohfd(g, &e, "20m", 0, 3);            /* another seq: a new frame */
  CHECK(wait_for(&s, 3, 8000), "after the server went: a new login, both lines (%d)", srv_count(&s));
  CHECK(!strcmp(line_at(&s, 1), "1|W7AW-9>APOHF1,qAO,OK1HRA-10:>hello"), "tnc2 %s", line_at(&s, 1));
  CHECK(g_str_has_prefix(line_at(&s, 2), "1|NT7S-11>APOHF1"), "seq 6 %s", line_at(&s, 2));
  spin(300);
  CHECK(srv_count(&s) == 3, "nothing more (%d)", srv_count(&s));
  char *j = skim_hd_igate_aprs_json(g, TRUE);
  CHECK(has(j, "\"state\":\"verified\"") && has(j, "\"sent\":3") && has(j, "\"last\":\"NT7S-11\""), "status %s", j);
  printf("  APRS-IS status: %s\n", j);
  g_free(j);
  j = skim_hd_igate_aprs_json(g, FALSE);
  CHECK(!has(j, "\"server\"") && !has(j, "\"error\"") && !has(j, "peer"), "the public status %s", j);
  g_free(j);
  skim_hd_igate_free(g);
  g_thread_join(th);
  g_socket_listener_close(s.l);
  g_object_unref(s.l);

  /* an unverified login sends nothing */
  Srv u = { .verified = FALSE, .conns = 1 };
  srv_start(&u);
  th = g_thread_new("aprs-is", srv_run, &u);
  g_snprintf(server, sizeof server, "127.0.0.1:%u", u.port);
  c.server = server;
  g = skim_hd_igate_new(&c);
  e.seq = 7;
  skim_hd_igate_ohfd(g, &e, "20m", 0, 3);
  spin(1500);
  j = skim_hd_igate_aprs_json(g, TRUE);
  CHECK(has(j, "\"state\":\"unverified\"") && has(j, "\"sent\":0") && has(j, "passcode"), "unverified %s", j);
  g_free(j);
  CHECK(srv_count(&u) == 0, "nothing sent unverified");
  skim_hd_igate_free(g);
  g_socket_listener_close(u.l);             /* the stand-in waits on its line: closing ends it */
  g_thread_join(th);
  g_object_unref(u.l);
  g_ptr_array_unref(s.lines);
  g_ptr_array_unref(u.lines);
  g_free(s.login);
  g_free(u.login);
}

/* SondeHub: answers from a list (200 when it runs out) */
typedef struct {
  GPtrArray *bodies;
  guint codes[4];
  guint ncodes, at;
} Sh;

static void sh_cb(SoupServer *srv, SoupServerMessage *m, const char *path, GHashTable *q, gpointer u) {
  (void)srv;
  (void)path;
  (void)q;
  Sh *h = u;
  SoupMessageBody *b = soup_server_message_get_request_body(m);
  GBytes *by = soup_message_body_flatten(b);
  g_ptr_array_add(h->bodies, g_strndup(g_bytes_get_data(by, NULL), g_bytes_get_size(by)));
  g_bytes_unref(by);
  const char *meth = soup_server_message_get_method(m);
  const guint code = !strcmp(meth, "PUT") ? (h->at < h->ncodes ? h->codes[h->at++] : 200) : 405;
  soup_server_message_set_status(m, code, NULL);
  soup_server_message_set_response(m, "text/plain", SOUP_MEMORY_STATIC, "ok", 2);
}

static void client_sondehub(void) {
  Sh h = { .bodies = g_ptr_array_new_with_free_func(g_free), .codes = { 500, 200 }, .ncodes = 2 };
  SoupServer *srv = soup_server_new(NULL, NULL);
  soup_server_add_handler(srv, "/amateur/telemetry", sh_cb, &h, NULL);
  GError *err = NULL;
  CHECK(soup_server_listen_local(srv, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &err), "listen");
  GSList *uris = soup_server_get_uris(srv);
  const guint port = uris ? (guint)g_uri_get_port(uris->data) : 0;
  g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
  char url[64];
  g_snprintf(url, sizeof url, "http://127.0.0.1:%u/amateur/telemetry", port);
  SkimHdIgateConfig c = { .sondehub = TRUE, .sondehub_url = url, .uploader = "OK1HRA", .grid4 = "JO60WA",
                          .version = "IonoSpotter 0.18.3", .retry_s = 1 };
  SkimHdIgate *g = skim_hd_igate_new(&c);
  SkimIgateOhfd e = sample(1, "{\"kind\":\"balloon\",\"grid8_suffix\":42,\"altitude_m\":12000,\"temp_c\":-40,"
                              "\"voltage_mv\":4100,\"speed_kt\":30,\"gps_live\":true,\"status_bits\":0}");
  skim_hd_igate_ohfd(g, &e, "20m", 0, 3);
  skim_hd_igate_ohfd(g, &e, "20m", 0, 3);            /* once in 120 s */
  e.schema = 0;
  skim_hd_igate_ohfd(g, &e, "20m", 0, 3);            /* a beacon: not for SondeHub */
  const gint64 end = g_get_monotonic_time() + 8 * G_USEC_PER_SEC;
  while (h.bodies->len < 2 && g_get_monotonic_time() < end) { spin(20); }
  CHECK(h.bodies->len == 2, "500, then the same body again (%u)", h.bodies->len);
  CHECK(h.bodies->len == 2 && !strcmp(g_ptr_array_index(h.bodies, 0), g_ptr_array_index(h.bodies, 1)),
        "the same body");
  CHECK(h.bodies->len && has(g_ptr_array_index(h.bodies, 0), "\"uploader_position\":[50.5000,13.0000,0.0]"),
        "JO60's centre");
  spin(300);
  char *j = skim_hd_igate_sondehub_json(g, TRUE);
  CHECK(has(j, "\"sent\":1") && has(j, "\"errors\":1") && has(j, "\"last\":\"NT7S-11\""), "status %s", j);
  printf("  SondeHub status: %s\n", j);
  g_free(j);
  /* a 400: dropped, never again */
  h.codes[0] = 400;
  h.ncodes = 1;
  h.at = 0;
  e.schema = 1;
  e.seq = 9;
  skim_hd_igate_ohfd(g, &e, "20m", 0, 3);
  const gint64 end2 = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while (h.bodies->len < 3 && g_get_monotonic_time() < end2) { spin(20); }
  spin(2500);
  CHECK(h.bodies->len == 3, "a 400 is not tried again (%u)", h.bodies->len);
  j = skim_hd_igate_sondehub_json(g, FALSE);
  CHECK(has(j, "\"dropped\":1") && !has(j, "url"), "dropped, the public status %s", j);
  g_free(j);
  skim_hd_igate_free(g);
  soup_server_disconnect(srv);
  g_object_unref(srv);
  g_ptr_array_unref(h.bodies);
}

int main(void) {
  printf("1. upstream ohf-igate's tests\n");
  upstream_aprs();
  upstream_edges();
  upstream_model();
  upstream_sondehub();
  printf("2. WIFILT's JS8 frames\n");
  wifilt_js8();
  printf("3. the client against stand-ins\n");
  client_aprs();
  client_sondehub();
  printf("igate: %d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
