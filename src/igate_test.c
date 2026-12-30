/* igate_test.c — the gate `igate` (igate.h).
 *
 *   1. open-hf-2800 v0.7.1-beta.2's own unit tests of ohf-igate (aprs.rs,
 *      model.rs, sondehub.rs: every schema, the edge cases, the TNC2 relay's
 *      refusals, Mic-E, calls APRS-IS would drop), their events and asserts
 *      as upstream writes them, plus whole lines worked out by hand;
 *   2. WIFILT's js8-aprs-gate-smoke.js frames (its qAR is our qAO: we never
 *      transmit), the CMD's refusals;
 *   3. the client against stand-ins on 127.0.0.1: an APRS-IS server (the
 *      login, # logresp verified, the lines, a frame once in 120 s, its own
 *      call's TNC2 left out, the server gone and the next line on a new
 *      login; an unverified login sends nothing), a SondeHub (a PUT whose
 *      body is the array, 500 tried again, 400 dropped), an ohfd.org (no
 *      heartbeat without a dial, a 500 tried again, the spots — 503 again,
 *      400 dropped, 200 deduped —, the day's count, a claimed call's 403
 *      not tried every minute, heartbeats only, ohfd.org itself: canonical
 *      only). Part 1 holds ohfd.org to open-hf-2800 v0.6.1-beta.6's
 *      directory.rs tests and ohfd-org's validate.js.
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

  e = sample(1, "{\"kind\":\"balloon\",\"gps_even_sec\":46,\"gps_live\":true,\"gps_stale\":false,\"grid8_suffix\":42,\"altitude_m\":10000,\"temp_c\":-35,\"voltage_mv\":3900,"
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

  e = sample(5, "{\"kind\":\"self_spot\",\"freq_hz\":14062300,\"band\":\"20m\",\"mode_id\":0,\"mode\":\"CW\",\"activity\":\"US-3186\"}");
  char *p5 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(p5, ":!4503.75N/12307.50W-SPOT 14.0623MHz CW US-3186 OHFD60 -23.5dB"), "p5 %s", p5);
  printf("  schema 5: %s\n", p5);
  g_free(p5);
  e = sample(5, "{\"kind\":\"self_spot\",\"freq_hz\":7030000,\"mode\":\"CW\",\"activity\":\"\"}");
  e.grid = "";
  p5 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(p5, ":>SPOT 7.0300MHz CW OHFD60 "), "a self-spot without a place %s", p5);
  g_free(p5);

  e = sample(6, "{\"kind\":\"precision_pos\",\"lat_sub7\":64,\"lon_sub7\":64,\"course_deg\":96,\"speed_kt\":12,"
                "\"voltage_v\":12.5,\"check_in_status\":2,\"check_in_status_label\":\"CAMPED\"}");
  p5 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(p5, ">096/012 CAMPED 12.5V OHFD60"), "a check-in %s", p5);
  g_free(p5);
  e = sample(6, "{\"kind\":\"precision_pos\",\"lat_sub7\":64,\"lon_sub7\":64,\"course_deg\":null,\"speed_kt\":null,"
                "\"temp_c\":-4,\"voltage_v\":null,\"check_in_status\":0,\"check_in_status_label\":\"NONE\"}");
  p5 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(p5, ">000/000 -4C OHFD60"), "no check-in, no course %s", p5);
  g_free(p5);

  e = sample(6, "{\"kind\":\"precision_pos\",\"lat_sub7\":64,\"lon_sub7\":64,\"course_deg6\":15,\"speed_kt\":12}");
  char *p6 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(p6, ">090/012"), "p6 %s", p6);
  /* sub 64/128 = the subsquare's middle: CN85kb's centre again */
  CHECK(has(p6, ":!4503.75N/12307.50W>090/012 OHFD60"), "p6 whole %s", p6);
  printf("  schema 6: %s\n", p6);
  g_free(p6);

  e = sample(7, "{\"kind\":\"extended_call\",\"sub_id\":2,\"call_suffix\":\"ABC\"}");
  e.call = "NT7SABC-1";
  char *p7 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(p7 && g_str_has_prefix(p7, "NT7SABC-1>APOHF1,qAO,K7RX:>NT7SABC-1 OHFD60"), "p72 %s", p7);
  g_free(p7);
  static const char *const CTL[] = { "{\"kind\":\"raw\",\"sub_id\":7,\"bits35_hex\":\"0x1\"}",
    "{\"kind\":\"page_ack\",\"sub_id\":0,\"target_call\":\"NT7S\",\"reason\":4}",
    "{\"kind\":\"sitrep\",\"sub_id\":1,\"severity\":3}" };
  for (guint i = 0; i < G_N_ELEMENTS(CTL); i++) {
    e = sample(7, CTL[i]);
    CHECK(!skim_igate_ohfd_aprs(&e, "K7RX"), "control %s is not for APRS-IS", CTL[i]);
  }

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
  e = sample(2, "{\"kind\":\"weather\",\"temp_c\":20.5,\"humidity_pct\":65,\"pressure_hpa\":1052,\"wind_kt\":10,\"voltage_v\":12.6}");
  wx0 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(wx0, "t069h65b10520 12.6V"), "tenths of a degree %s", wx0);
  g_free(wx0);
  e = sample(2, "{\"kind\":\"weather\",\"temp_c\":-45,\"humidity_pct\":100}");
  char *wx1 = skim_igate_ohfd_aprs(&e, "K7RX");
  CHECK(has(wx1, "t-49h00b....."), "cold and wet %s", wx1);
  g_free(wx1);

  e = sample(1, "{\"kind\":\"balloon\",\"altitude_m\":5000,\"gps_live\":false}");
  CHECK(!skim_igate_ohfd_aprs(&e, "K7RX"), "a stale balloon is skipped");
  e.payload = "{\"kind\":\"balloon\",\"altitude_m\":5000}";
  CHECK(!skim_igate_ohfd_aprs(&e, "K7RX"), "a balloon that does not say its fix is live");
  e.payload = "{\"kind\":\"balloon\",\"altitude_m\":5000,\"gps_live\":true,\"gps_stale\":true}";
  CHECK(!skim_igate_ohfd_aprs(&e, "K7RX"), "live and stale");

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
  e = sample(7, "{\"kind\":\"extended_call\",\"sub_id\":2,\"call_suffix\":\"/P\"}");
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
  SkimIgateOhfd e = sample(1, "{\"kind\":\"balloon\",\"gps_even_sec\":0,\"gps_live\":true,\"gps_stale\":false,"
                              "\"grid8_suffix\":42,\"altitude_m\":12000,\"temp_c\":-40,"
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
  /* the frame began at 19:58:47 here, its GPS second is 0: 19:59:00 at every receiver */
  a = skim_igate_sondehub(&e, "K7RX", "CN85", "x", t, t - 73);
  CHECK(has(a, "\"datetime\":\"2026-12-18T19:59:00Z\"") && has(a, "\"time_received\":\"2026-12-18T20:00:00Z\""),
        "the frame's time by its GPS second %s", a);
  g_free(a);
  a = skim_igate_sondehub(&e, "K7RX", "CN85", "x", t, t - 60 - 58);
  CHECK(has(a, "\"datetime\":\"2026-12-18T19:58:00Z\""), "back over two seconds %s", a);
  g_free(a);
  CHECK(!skim_igate_sondehub(&e, "K7RX", "CN85", "x", t, t - 30), "30 s from either minute");
  CHECK(skim_igate_even_sec(t + 5, 58) == t - 2 && skim_igate_even_sec(t + 55, 2) == t + 62 && skim_igate_even_sec(t + 17, 46) == t + 46 &&
        !skim_igate_even_sec(t + 16, 46) && !skim_igate_even_sec(t, 3) && !skim_igate_even_sec(t, 60), "the nearest GPS second");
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
  e.payload = "{\"kind\":\"balloon\",\"gps_live\":true,\"gps_even_sec\":0}";
  CHECK(!skim_igate_sondehub(&e, "K7RX", "CN85", "x", t, 0), "no altitude");
  static const char *const NOFIX[] = { "\"gps_live\":true", "\"gps_even_sec\":0", "\"gps_live\":true,\"gps_even_sec\":null",
    "\"gps_live\":true,\"gps_even_sec\":7", "\"gps_live\":true,\"gps_even_sec\":60", "\"gps_live\":true,\"gps_even_sec\":0,\"gps_stale\":true" };
  for (guint i = 0; i < G_N_ELEMENTS(NOFIX); i++) {
    char *p = g_strdup_printf("{\"kind\":\"balloon\",\"altitude_m\":5000,%s}", NOFIX[i]);
    e.payload = p;
    CHECK(!skim_igate_sondehub(&e, "K7RX", "CN85", "x", t, 0), "no upload with %s", NOFIX[i]);
    g_free(p);
  }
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

/* what the client says went (igate_hist.h keeps it): a count a kind */
static gint went[SKIM_IGATE_SENT_N];
static gint lines_ok;                  /* each with what its service got: a packet, a balloon, a spot */
static gint64 last_id[SKIM_IGATE_SENT_N];   /* the frame's, of each kind's last (under id_mu) */
static GMutex id_mu;
static void sent_cb(SkimIgateSent kind, gint64 id, gint64 t, const char *text, gpointer u) {
  if (u == went && t > 1700000000) { g_atomic_int_inc(&went[kind]); }
  const gboolean aprs = kind == SKIM_IGATE_SENT_APRS_OHF || kind == SKIM_IGATE_SENT_APRS_JS8;
  if (aprs ? strstr(text, ",qAO,") && !strpbrk(text, "\r\n")
      : kind == SKIM_IGATE_SENT_SONDEHUB ? g_str_has_prefix(text, "[{") && strstr(text, "\"payload_callsign\":") != NULL
      : g_str_has_prefix(text, "{\"tx_call\":")) { g_atomic_int_inc(&lines_ok); }
  g_mutex_lock(&id_mu);
  last_id[kind] = id;
  g_mutex_unlock(&id_mu);
}
static gboolean went_is(int ohf, int js8, int sh, int od, int had) {
  const int w[SKIM_IGATE_SENT_N] = { ohf, js8, sh, od, had };
  gboolean ok = g_atomic_int_get(&lines_ok) == ohf + js8 + sh + od + had;
  g_atomic_int_set(&lines_ok, 0);
  for (guint k = 0; k < SKIM_IGATE_SENT_N; k++) {
    ok = ok && g_atomic_int_get(&went[k]) == w[k];
    g_atomic_int_set(&went[k], 0);
  }
  return ok;
}

static void client_aprs(void) {
  Srv s = { .verified = TRUE, .conns = 2 };
  srv_start(&s);
  GThread *th = g_thread_new("aprs-is", srv_run, &s);
  char server[32];
  g_snprintf(server, sizeof server, "127.0.0.1:%u", s.port);
  SkimHdIgateConfig c = { .aprs = TRUE, .call = "OK1HRA-10", .passcode = "12345", .server = server,
                          .version = "IonoSpotter 0.18.3", .retry_s = 1, .sent = sent_cb, .sent_user = went };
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
  skim_hd_igate_js8_grid(g, "OK2ABC", "JN89HK", 7079000.0, -12.0);
  CHECK(wait_for(&s, 4, 3000) && has(line_at(&s, 3), "OK2ABC>APJ8CL"), "JS8's: %s", line_at(&s, 3));
  spin(200);
  CHECK(went_is(3, 1, 0, 0, 0), "counted as they went: 3 of OHF, 1 of JS8");
  char *j = skim_hd_igate_aprs_json(g, TRUE);
  CHECK(has(j, "\"state\":\"verified\"") && has(j, "\"sent\":4") && has(j, "\"last\":\"OK2ABC\""), "status %s", j);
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
  CHECK(srv_count(&u) == 0 && went_is(0, 0, 0, 0, 0), "nothing sent unverified, nothing counted");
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

/* a balloon as the decoder writes it, its GPS second 10 s from now: never the
 * 30 s away that is no answer */
static const char *live_balloon(void) {
  static char b[256];
  g_snprintf(b, sizeof b, "{\"kind\":\"balloon\",\"gps_even_sec\":%u,\"gps_live\":true,\"gps_stale\":false,"
             "\"grid8_suffix\":42,\"altitude_m\":12000,\"temp_c\":-40,\"voltage_mv\":4100,\"speed_kt\":30}",
             (guint)((g_get_real_time() / G_USEC_PER_SEC + 10) % 60) & ~1u);
  return b;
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
                          .version = "IonoSpotter 0.18.3", .retry_s = 1, .sent = sent_cb, .sent_user = went };
  SkimHdIgate *g = skim_hd_igate_new(&c);
  SkimIgateOhfd e = sample(1, live_balloon());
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
  CHECK(went_is(0, 0, 1, 0, 0), "counted once: neither the 500 nor the 400");
  g_free(j);
  skim_hd_igate_free(g);
  soup_server_disconnect(srv);
  g_object_unref(srv);
  g_ptr_array_unref(h.bodies);
}

/* ---- ohfd.org (directory.rs's tests; ohfd-org's validate.js) ---------------------- */

/* directory.rs's sample_weather_event */
static SkimIgateOhfd weather(void) {
  SkimIgateOhfd e = { .mode = "OHFD30", .rf_hz = 14087600.0, .snr_db = -18.4, .drift = 0.2, .call = "NT7S-2",
                      .grid = "CN85kc", .has_pwr = TRUE, .pwr_dbm = -10, .seq = 1, .schema = 2,
                      .payload = "{\"kind\":\"weather\",\"voltage_v\":4.8,\"temp_c\":19,\"pressure_hpa\":1016,"
                                 "\"humidity_pct\":52,\"wind_kt\":4,\"alarm_flags\":0}" };
  return e;
}

static void upstream_directory(void) {
  char u[256];
  /* public_directory_url_detection_works */
  CHECK(skim_igate_ohfd_public("https://ohfd.org"), "ohfd.org");
  CHECK(skim_igate_ohfd_public("https://ohfd.org."), "ohfd.org.");
  CHECK(skim_igate_ohfd_public("https://www.ohfd.org/"), "www");
  CHECK(skim_igate_ohfd_public("https://api.ohfd.org"), "api");
  CHECK(skim_igate_ohfd_public("https://a@ohfd.org"), "user info");
  CHECK(skim_igate_ohfd_public("https://ohfd.org#frag"), "a fragment");
  CHECK(!skim_igate_ohfd_public("http://127.0.0.1:8787"), "a stand-in");
  CHECK(!skim_igate_ohfd_public("https://my-ohfd.example.com"), "another site");
  CHECK(!skim_igate_ohfd_public("https://notohfd.org"), "not under ohfd.org");
  CHECK(skim_igate_ohfd_url("https://ohfd.org/", u, sizeof u) && !strcmp(u, "https://ohfd.org"), "the base: %s", u);
  CHECK(skim_igate_ohfd_url("http://127.0.0.1:8787", u, sizeof u), "http to 127.0.0.1");
  CHECK(skim_igate_ohfd_url("http://localhost:8787", u, sizeof u), "http to localhost");
  CHECK(skim_igate_ohfd_url("http://[::1]:8787", u, sizeof u), "http to ::1");
  CHECK(!skim_igate_ohfd_url("http://ohfd.org", u, sizeof u), "cleartext elsewhere");
  CHECK(!skim_igate_ohfd_url("https://user:pass@ohfd.org", u, sizeof u), "user info");
  CHECK(!skim_igate_ohfd_url("https://ohfd.org?x=1", u, sizeof u), "a query");
  CHECK(!skim_igate_ohfd_url("https://ohfd.org#frag", u, sizeof u), "a fragment");
  CHECK(!skim_igate_ohfd_url("https://", u, sizeof u), "no host");
  CHECK(!skim_igate_ohfd_url("https://ohfd .org", u, sizeof u), "a space");
  CHECK(!skim_igate_ohfd_url("ftp://ohfd.org", u, sizeof u), "ftp");
  CHECK(skim_igate_ohfd_web_url(""), "no page");
  CHECK(skim_igate_ohfd_web_url("https://nt7s.com/sdr"), "a page");
  CHECK(!skim_igate_ohfd_web_url("http://nt7s.com"), "http");
  CHECK(!skim_igate_ohfd_web_url("https://localhost"), "localhost");
  CHECK(!skim_igate_ohfd_web_url("https://127.0.0.1"), "127.0.0.1");
  CHECK(!skim_igate_ohfd_web_url("https://[::1]"), "::1");
  CHECK(!skim_igate_ohfd_web_url("https://rig.local"), ".local");
  CHECK(!skim_igate_ohfd_web_url("https://"), "no host");
  /* heartbeat_and_spot_formatting_match_ohfd_org_api */
  const guint d1[] = { 14085000 };
  char *hb = skim_igate_ohfd_heartbeat("NT7S", "CN85kc", d1, 1, "ohfd-decode 0.6.1-beta.4", "KiwiSDR", "EFHW",
                                       "https://nt7s.com", 5, "secret-token-123");
  CHECK(hb && !strcmp(hb, "{\"callsign\":\"NT7S\",\"grid\":\"CN85kc\",\"dials_hz\":[14085000],\"software\":\"ohfd-decode "
                          "0.6.1-beta.4\",\"rig\":\"KiwiSDR\",\"antenna\":\"EFHW\",\"web_url\":\"https://nt7s.com\","
                          "\"spots_24h\":5,\"token\":\"secret-token-123\"}"), "the heartbeat: %s", hb);
  g_free(hb);
  hb = skim_igate_ohfd_heartbeat("OK1HRA", "JO60", d1, 1, "IonoSpotter 0.18.6", "", NULL, "", 0, NULL);
  CHECK(hb && !strcmp(hb, "{\"callsign\":\"OK1HRA\",\"grid\":\"JO60\",\"dials_hz\":[14085000],\"software\":\"IonoSpotter "
                          "0.18.6\",\"spots_24h\":0}"), "a bare heartbeat: %s", hb);
  g_free(hb);
  CHECK(!skim_igate_ohfd_heartbeat("NT7S", "CN85kc", NULL, 0, "x", "", "", "", 0, NULL), "no dial: no heartbeat");
  const guint dw[] = { 100000 };
  CHECK(!skim_igate_ohfd_heartbeat("NT7S", "CN85kc", dw, 1, "x", "", "", "", 0, NULL), "a dial under 1.8 MHz");
  SkimIgateOhfd e = weather();
  const gint64 t = 1798051772;                 /* 2026-12-23T18:49:32Z, the event's frame_start_utc */
  char *sp = skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t);
  CHECK(sp && !strcmp(sp, "{\"tx_call\":\"NT7S\",\"tx_ssid\":2,\"tx_grid\":\"CN85kc\",\"tx_pwr_dbm\":-10,\"tier\":\"OHFD30\","
                          "\"schema_id\":2,\"telemetry\":{\"voltage_v\":4.8,\"temp_c\":19.0,\"pressure_hpa\":1016,"
                          "\"humidity_pct\":52,\"wind_kt\":4,\"alarm_flags\":0},\"rx_call\":\"OK1HRA\",\"rx_grid\":\"JO70\","
                          "\"freq_hz\":14087600,\"snr_db\":-18.4,\"ts_utc\":\"2026-12-23T18:49:32Z\"}"), "the spot: %s", sp);
  g_free(sp);
  /* non_finite_snr_is_rejected */
  e.snr_db = NAN;
  CHECK(!skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t), "NaN");
  e.snr_db = INFINITY;
  CHECK(!skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t), "inf");
  e.snr_db = -46;
  CHECK(!skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t), "under −45 dB");
  e = weather();
  e.rf_hz = 1000;
  CHECK(!skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t), "no RF");
  e = weather();
  e.mode = "OHF2800";
  CHECK(!skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t), "not an OHFD tier");
  e = weather();
  CHECK(!skim_igate_ohfd_spot(&e, "N0CALL", "JO70", t), "a placeholder receiver");
  CHECK(!skim_igate_ohfd_spot(&e, "OK1HRA", "", t), "no locator");
  e.call = "EA8/OK1ABC";                       /* CALLSIGN_RE: a suffix only */
  CHECK(!skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t), "a prefixed call");
  e.call = "OK1ABC/P-7";
  sp = skim_igate_ohfd_spot(&e, "OK1HRA-10", "jo70", t);
  CHECK(has(sp, "\"tx_call\":\"OK1ABC/P\",\"tx_ssid\":7") && has(sp, "\"rx_call\":\"OK1HRA-10\",\"rx_grid\":\"JO70\""),
        "a suffix, the SSIDs: %s", sp);
  g_free(sp);
  e = weather();
  e.grid = "";
  e.has_pwr = FALSE;
  e.schema = 7;
  e.snr_db = -23.44;
  sp = skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t);
  CHECK(sp && !has(sp, "tx_grid") && !has(sp, "tx_pwr_dbm") && !has(sp, "telemetry") && has(sp, "\"snr_db\":-23.4,") &&
        has(sp, "\"schema_id\":7"), "no fix, no power, opaque bits: %s", sp);
  g_free(sp);
  e = weather();
  e.pwr_dbm = 70;                              /* −30…60 or none: the rest of the spot stays */
  e.grid = "CN85kc12";
  sp = skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t);
  CHECK(sp && !has(sp, "tx_pwr_dbm") && has(sp, "\"tx_grid\":\"CN85kc\""), "power out of range, 8 characters: %s", sp);
  g_free(sp);
  /* format_directory_telemetry by schema (our own JSON: nulls, extra keys) */
  e = weather();
  e.schema = 1;
  e.payload = "{\"kind\":\"balloon\",\"gps_even_sec\":46,\"gps_live\":true,\"gps_stale\":false,\"grid8_suffix\":42,"
              "\"altitude_m\":12000,\"temp_c\":-40,\"voltage_mv\":4140,\"speed_kt\":null}";
  sp = skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t);
  CHECK(has(sp, "\"telemetry\":{\"altitude_m\":12000,\"temp_c\":-40,\"voltage_v\":4.14,\"gps_live\":true,\"gps_even_sec\":46,"
                "\"grid8_suffix\":42}"), "a balloon: %s", sp);
  g_free(sp);
  e.payload = "{\"kind\":\"balloon\",\"gps_even_sec\":null,\"gps_live\":false,\"gps_stale\":true,\"grid8_suffix\":null}";
  sp = skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t);
  CHECK(has(sp, "\"telemetry\":{\"gps_live\":false,\"gps_stale\":true}"), "a stale balloon: %s", sp);
  g_free(sp);
  e.schema = 3;
  e.payload = "{\"kind\":\"aprs_telemetry\",\"ch\":[1,2,3,255],\"digital_bits\":0}";
  sp = skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t);
  CHECK(has(sp, "\"telemetry\":{\"channels\":[1,2,3,255]}"), "telemetry: %s", sp);
  g_free(sp);
  e.schema = 4;
  e.payload = "{\"kind\":\"short_text\",\"category\":2,\"text\":\" QRV 40M \"}";
  sp = skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t);
  CHECK(has(sp, "\"telemetry\":{\"category\":2,\"text\":\"QRV 40M\"}"), "a short text: %s", sp);
  g_free(sp);
  e.schema = 6;
  e.payload = "{\"kind\":\"precision_pos\",\"lat_sub7\":1,\"lon_sub7\":2,\"course_deg\":96,\"speed_kt\":12,"
              "\"voltage_v\":3.3,\"temp_c\":5,\"check_in_status\":2,\"check_in_status_label\":\"CAMPED\"}";
  sp = skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t);
  CHECK(has(sp, "\"telemetry\":{\"course_deg\":96,\"speed_kt\":12,\"voltage_v\":3.3,\"temp_c\":5,\"check_in_status\":2,"
                "\"check_in_status_label\":\"CAMPED\",\"lat_sub7\":1,\"lon_sub7\":2}"), "a precise position: %s", sp);
  g_free(sp);
  /* the self-spot and the control frames: a row a schema or sub-type, the payload and what goes out */
  static const struct { guint schema; const char *in, *out; } T[] = {
    { 5, "{\"kind\":\"self_spot\",\"freq_hz\":14062300,\"band\":\"20m\",\"mode_id\":0,\"mode\":\"CW\",\"activity\":\"US-3186\",\"activity_ref\":3186}",
      "{\"freq_hz\":14062300,\"band\":\"20m\",\"mode\":\"CW\",\"activity\":\"US-3186\",\"activity_ref\":3186}" },
    { 5, "{\"kind\":\"self_spot\",\"freq_hz\":14062300,\"band\":\"20m\",\"mode\":\"CW\",\"activity\":\"\"}",
      "{\"freq_hz\":14062300,\"band\":\"20m\",\"mode\":\"CW\"}" },
    { 7, "{\"kind\":\"page_ack\",\"sub_id\":0,\"target_call\":\"NT7S\",\"reason\":4,\"reason_label\":\"QSY\"}",
      "{\"sub_id\":0,\"kind\":\"page_ack\",\"target_call\":\"NT7S\",\"reason\":4,\"reason_label\":\"QSY\"}" },
    { 7, "{\"kind\":\"sitrep\",\"sub_id\":1,\"severity\":2,\"needs_mask\":5,\"headcount_bucket\":3,\"battery_v\":12.84,\"net_freq_hz\":7110000,"
         "\"net_band\":\"40m\",\"net_mode_id\":1,\"net_mode_label\":\"LSB\"}",
      "{\"sub_id\":1,\"kind\":\"sitrep\",\"severity\":2,\"needs_mask\":5,\"headcount_bucket\":3,\"battery_v\":12.8,\"net_freq_hz\":7110000,"
      "\"net_band\":\"40m\",\"net_mode_label\":\"LSB\"}" },
    { 7, "{\"kind\":\"extended_call\",\"sub_id\":2,\"call_suffix\":\"ABC\",\"caps\":1,\"aux11\":9}",
      "{\"sub_id\":2,\"kind\":\"extended_call\",\"call_suffix\":\"ABC\",\"caps\":1,\"aux11\":9}" },
    { 7, "{\"kind\":\"raw\",\"sub_id\":7,\"bits35_hex\":\"0x1\"}", "{\"sub_id\":7,\"kind\":\"raw\"}" },
  };
  for (guint i = 0; i < G_N_ELEMENTS(T); i++) {
    e.schema = T[i].schema;
    e.payload = T[i].in;
    sp = skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t);
    char *w = g_strdup_printf("\"telemetry\":%s", T[i].out);
    CHECK(has(sp, w), "schema %u: %s\n  in %s", T[i].schema, w, sp);
    g_free(w);
    g_free(sp);
  }
  e.schema = 0;
  e.payload = "{\"kind\":\"beacon\",\"caps\":0,\"tag\":null}";
  sp = skim_igate_ohfd_spot(&e, "OK1HRA", "JO70", t);
  CHECK(sp && !has(sp, "telemetry"), "a beacon without a tag: %s", sp);
  g_free(sp);
  /* canonical_ohfd_rx_freq_matches_narrow_and_rejects_wide_and_other */
  guint cn = 0;
  for (const SkimIgateOhfdDial *d = SKIM_IGATE_OHFD_DIALS; d->band; d++) {
    CHECK(skim_igate_ohfd_dial(d->hz, &cn) && cn == d->hz, "canonical %u (%s)", d->hz, d->band);
    CHECK(skim_igate_ohfd_rf(d->hz + 2600.0), "a frame at %u + 2600", d->hz);
  }
  CHECK(skim_igate_ohfd_dial(14085100, &cn) && cn == 14085000, "a 100-Hz trim");
  static const guint other[] = { 1845000, 3581000, 5357000, 7058000, 7088000, 14074000, 14095600, 14145000, 21165000,
                                 28110000, 50330000, 14085500 };
  for (guint i = 0; i < G_N_ELEMENTS(other); i++) {
    CHECK(!skim_igate_ohfd_dial(other[i], NULL), "%u is not an OHFD dial", other[i]);
  }
  CHECK(skim_igate_ohfd_rf(14087600 + 400) && !skim_igate_ohfd_rf(14087600 + 401), "±400 Hz");
  CHECK(!skim_igate_ohfd_rf(14147600), "20 m Wide");
  /* validateCallsign */
  static const char *const good[] = { "NT7S", "OK1HRA", "OK1HRA-10", "K7RX/P", "9A1A", "2E0XYZ", "VK2/" };
  static const char *const badc[] = { "N0CALL", "MYCALL-3", "TEST", "AB", "OK1HRA-16", "EA8/OK1ABC", "OK1HRA-", "W1AW-TEST" };
  for (guint i = 0; i < G_N_ELEMENTS(good) - 1; i++) { CHECK(skim_igate_ohfd_call(good[i]), "%s taken", good[i]); }
  CHECK(!skim_igate_ohfd_call(good[G_N_ELEMENTS(good) - 1]), "VK2/ refused");
  for (guint i = 0; i < G_N_ELEMENTS(badc); i++) { CHECK(!skim_igate_ohfd_call(badc[i]), "%s refused", badc[i]); }
}

/* a stand-in ohfd.org: its answers from a list a path (201 / 200 when it runs out) */
typedef struct {
  GPtrArray *hb, *sp;                /* bodies, in order                            */
  guint hcode[4], nh, ah;
  guint scode[4], ns, as;
} Od;

static void od_cb(SoupServer *srv, SoupServerMessage *m, const char *path, GHashTable *q, gpointer u) {
  (void)srv;
  (void)q;
  Od *o = u;
  SoupMessageBody *b = soup_server_message_get_request_body(m);
  GBytes *by = soup_message_body_flatten(b);
  char *body = g_strndup(g_bytes_get_data(by, NULL), g_bytes_get_size(by));
  g_bytes_unref(by);
  const gboolean post = !strcmp(soup_server_message_get_method(m), "POST");
  const char *ct = soup_message_headers_get_content_type(soup_server_message_get_request_headers(m), NULL);
  guint code = 404;
  const char *rep = "{\"ok\":false,\"error\":\"Not found\"}";
  if (post && ct && !strcmp(ct, "application/json") && !strcmp(path, "/api/v1/heartbeat")) {
    g_ptr_array_add(o->hb, body);
    body = NULL;
    code = o->ah < o->nh ? o->hcode[o->ah++] : 200;
    rep = code == 403 ? "{\"ok\":false,\"error\":\"Station token required to update claimed callsign\"}"
        : code < 300 ? "{\"ok\":true,\"callsign\":\"OK1HRA\",\"status\":\"online\",\"claimed\":true}"
        : "{\"ok\":false,\"error\":\"Internal\"}";
  } else if (post && ct && !strcmp(ct, "application/json") && !strcmp(path, "/api/v1/spot")) {
    g_ptr_array_add(o->sp, body);
    body = NULL;
    code = o->as < o->ns ? o->scode[o->as++] : 201;
    rep = code == 200 ? "{\"ok\":true,\"deduped\":true,\"band\":\"20m\"}"
        : code < 300 ? "{\"ok\":true,\"deduped\":false,\"band\":\"20m\"}"
        : code == 400 ? "{\"ok\":false,\"error\":\"Invalid tx_call\"}" : "{\"ok\":false,\"error\":\"busy\"}";
  }
  g_free(body);
  soup_server_message_set_status(m, code, NULL);
  soup_server_message_set_response(m, "application/json", SOUP_MEMORY_COPY, rep, strlen(rep));
}

static gboolean od_wait(GPtrArray *a, guint n, int ms) {
  const gint64 end = g_get_monotonic_time() + ms * 1000;
  while (a->len < n && g_get_monotonic_time() < end) { spin(20); }
  return a->len >= n;
}

static const char *at(GPtrArray *a, guint i) { return i < a->len ? g_ptr_array_index(a, i) : ""; }

static void client_ohfd(void) {
  Od o = { .hb = g_ptr_array_new_with_free_func(g_free), .sp = g_ptr_array_new_with_free_func(g_free),
           .hcode = { 500 }, .nh = 1, .scode = { 503, 201, 400, 200 }, .ns = 4 };
  SoupServer *srv = soup_server_new(NULL, NULL);
  soup_server_add_handler(srv, "/api", od_cb, &o, NULL);
  GError *err = NULL;
  CHECK(soup_server_listen_local(srv, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &err), "listen");
  GSList *uris = soup_server_get_uris(srv);
  const guint port = uris ? (guint)g_uri_get_port(uris->data) : 0;
  g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
  char url[64];
  g_snprintf(url, sizeof url, "http://127.0.0.1:%u/", port);
  SkimHdIgateConfig c = { .ohfd = TRUE, .ohfd_url = url, .ohfd_call = "ok1hra", .grid4 = "JO60WA",
                          .ohfd_web_url = "https://ionospotter.example.net", .ohfd_rig = "Red Pitaya",
                          .ohfd_antenna = "Wire", .ohfd_token = "s3cret-token", .ohfd_spots = TRUE, .ohfd_hb_s = 3,
                          .version = "IonoSpotter 0.18.6", .retry_s = 1, .sent = sent_cb, .sent_user = went };
  SkimHdIgate *g = skim_hd_igate_new(&c);
  spin(1500);
  CHECK(o.hb->len == 0, "no dial scanned: no heartbeat (%u)", o.hb->len);
  char *j = skim_hd_igate_ohfd_json(g, FALSE);
  CHECK(has(j, "\"state\":\"idle\"") && has(j, "\"dials\":[]") && !has(j, "token") && !has(j, "url"), "idle: %s", j);
  g_free(j);
  const double dials[] = { 14085000.0, 7044000.0, 14085000.0 };
  skim_hd_igate_ohfd_dials(g, dials, 3);
  /* a 500 first: again after retry_s (1 s), then 200 */
  CHECK(od_wait(o.hb, 2, 5000), "the heartbeat, again after a 500 (%u)", o.hb->len);
  CHECK(!strcmp(at(o.hb, 0), at(o.hb, 1)), "the same heartbeat");
  CHECK(!strcmp(at(o.hb, 1), "{\"callsign\":\"OK1HRA\",\"grid\":\"JO60\",\"dials_hz\":[7044000,14085000],\"software\":"
                             "\"IonoSpotter 0.18.6\",\"rig\":\"Red Pitaya\",\"antenna\":\"Wire\",\"web_url\":"
                             "\"https://ionospotter.example.net\",\"spots_24h\":0,\"token\":\"s3cret-token\"}"),
        "the heartbeat: %s", at(o.hb, 1));
  spin(200);
  j = skim_hd_igate_ohfd_json(g, TRUE);
  CHECK(has(j, "\"state\":\"online\"") && has(j, "\"heartbeats\":1") && has(j, "\"hb_failed\":1") &&
        has(j, "\"claimed\":true") && has(j, "\"dials\":[7044000,14085000]") && has(j, "\"url\":\"http://127.0.0.1:") &&
        !has(j, "s3cret"), "online: %s", j);
  g_free(j);
  /* a frame: 503 then 201; the same frame again once; our own call never */
  SkimIgateOhfd e = weather();
  const gint64 t = g_get_real_time() / G_USEC_PER_SEC - 40;
  skim_hd_igate_ohfd(g, &e, "20m", t, SKIM_IGATE_TO_OHFD);
  skim_hd_igate_ohfd(g, &e, "20m", t, SKIM_IGATE_TO_OHFD);
  SkimIgateOhfd me = weather();
  me.call = "OK1HRA-5";
  skim_hd_igate_ohfd(g, &me, "20m", t, SKIM_IGATE_TO_OHFD);
  skim_hd_igate_ohfd(g, &e, "20m", t + 300, SKIM_IGATE_TO_APRS);     /* not a sink of ohfd.org */
  CHECK(od_wait(o.sp, 2, 5000), "a spot, again after a 503 (%u)", o.sp->len);
  CHECK(!strcmp(at(o.sp, 0), at(o.sp, 1)) && has(at(o.sp, 0), "\"tx_call\":\"NT7S\",\"tx_ssid\":2") &&
        has(at(o.sp, 0), "\"rx_call\":\"OK1HRA\",\"rx_grid\":\"JO60\""), "the spot: %s", at(o.sp, 0));
  /* a 400: dropped; a 200 deduped: counted apart */
  SkimIgateOhfd e2 = weather();
  e2.call = "K7RX";
  skim_hd_igate_ohfd(g, &e2, "20m", t + 60, SKIM_IGATE_TO_OHFD);
  e2.call = "W7ABC-1";
  skim_hd_igate_ohfd(g, &e2, "20m", t + 60, SKIM_IGATE_TO_OHFD);
  CHECK(od_wait(o.sp, 4, 5000), "two spots more (%u)", o.sp->len);
  spin(2500);
  CHECK(o.sp->len == 4, "a 400 not tried again (%u)", o.sp->len);
  /* the next heartbeat at the interval (3 s), its day's count */
  CHECK(od_wait(o.hb, 3, 6000) && has(at(o.hb, 2), "\"spots_24h\":3"), "the next heartbeat: %s", at(o.hb, 2));
  j = skim_hd_igate_ohfd_json(g, FALSE);
  CHECK(has(j, "\"sent\":1") && has(j, "\"deduped\":1") && has(j, "\"dropped\":1") && has(j, "\"spots_24h\":3") &&
        has(j, "\"last\":\"W7ABC\"") && !has(j, "\"error\""), "the public status: %s", j);
  printf("  ohfd.org status: %s\n", j);
  CHECK(went_is(0, 0, 0, 1, 1), "counted: one taken, one it had; not the 400");
  g_free(j);
  /* no dial any more: silent, idle */
  skim_hd_igate_ohfd_dials(g, NULL, 0);
  const guint nh = o.hb->len;
  spin(4000);
  CHECK(o.hb->len == nh, "no dial: no heartbeat (%u → %u)", nh, o.hb->len);
  j = skim_hd_igate_ohfd_json(g, FALSE);
  CHECK(has(j, "\"state\":\"idle\""), "idle again: %s", j);
  g_free(j);
  skim_hd_igate_free(g);
  /* a claimed call without its token: refused, the server's words, not tried every minute */
  o.hcode[0] = 403;
  o.hcode[1] = 403;
  o.nh = 2;
  o.ah = 0;
  c.ohfd_token = NULL;
  c.ohfd_spots = FALSE;                        /* heartbeats only: a frame counted, never sent */
  c.ohfd_hb_s = 60;
  const guint h0 = o.hb->len, s0 = o.sp->len;
  g = skim_hd_igate_new(&c);
  skim_hd_igate_ohfd(g, &e, "20m", t, SKIM_IGATE_TO_OHFD);
  skim_hd_igate_ohfd_dials(g, dials, 1);
  CHECK(od_wait(o.hb, h0 + 1, 5000), "a heartbeat (%u)", o.hb->len);
  spin(3000);
  CHECK(o.hb->len == h0 + 1 && o.sp->len == s0, "refused: not again at once (%u), no spot (%u)", o.hb->len - h0,
        o.sp->len - s0);
  CHECK(!has(at(o.hb, h0), "token") && has(at(o.hb, h0), "\"spots_24h\":1"), "no token, the frame counted: %s",
        at(o.hb, h0));
  j = skim_hd_igate_ohfd_json(g, TRUE);
  CHECK(has(j, "\"state\":\"refused\"") && has(j, "\"spots\":false") &&
        has(j, "HTTP 403: Station token required to update claimed callsign"), "refused: %s", j);
  g_free(j);
  skim_hd_igate_free(g);
  /* to ohfd.org itself: a frame off the canonical frequencies is skipped, the dials not canonical left out
   * (nothing reaches the internet: the frame is refused before the queue, the heartbeat has no dial) */
  c.ohfd_url = "https://ohfd.org";
  c.ohfd_spots = TRUE;
  g = skim_hd_igate_new(&c);
  const double wide[] = { 14145000.0, 7088000.0 };
  skim_hd_igate_ohfd_dials(g, wide, 2);
  SkimIgateOhfd w = weather();
  w.rf_hz = 14147600.0;
  skim_hd_igate_ohfd(g, &w, "20m", t, SKIM_IGATE_TO_OHFD);
  j = skim_hd_igate_ohfd_json(g, TRUE);
  CHECK(has(j, "\"state\":\"idle\"") && has(j, "\"dials\":[]") && has(j, "\"skipped\":1") && has(j, "\"waiting\":0") &&
        has(j, "\"url\":\"https://ohfd.org\""), "ohfd.org, wide only: %s", j);
  g_free(j);
  skim_hd_igate_free(g);
  /* … without a square or a call: off */
  c.grid4 = "";
  g = skim_hd_igate_new(&c);
  j = skim_hd_igate_ohfd_json(g, FALSE);
  CHECK(!strcmp(j, "null"), "no locator: off (%s)", j);
  g_free(j);
  skim_hd_igate_free(g);
  soup_server_disconnect(srv);
  g_object_unref(srv);
  g_ptr_array_unref(o.hb);
  g_ptr_array_unref(o.sp);
}

/* one frame to all three: one id, so the page shows one message (igate_hist.h) */
static void client_one_id(void) {
  Srv s = { .verified = TRUE, .conns = 1 };
  srv_start(&s);
  GThread *th = g_thread_new("aprs-is", srv_run, &s);
  Sh h = { .bodies = g_ptr_array_new_with_free_func(g_free) };
  Od o = { .hb = g_ptr_array_new_with_free_func(g_free), .sp = g_ptr_array_new_with_free_func(g_free) };
  SoupServer *srv = soup_server_new(NULL, NULL);
  soup_server_add_handler(srv, "/amateur/telemetry", sh_cb, &h, NULL);
  soup_server_add_handler(srv, "/api", od_cb, &o, NULL);
  CHECK(soup_server_listen_local(srv, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL), "listen");
  GSList *uris = soup_server_get_uris(srv);
  const guint port = uris ? (guint)g_uri_get_port(uris->data) : 0;
  g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
  char server[32], sh[64], od[64];
  g_snprintf(server, sizeof server, "127.0.0.1:%u", s.port);
  g_snprintf(sh, sizeof sh, "http://127.0.0.1:%u/amateur/telemetry", port);
  g_snprintf(od, sizeof od, "http://127.0.0.1:%u/", port);
  SkimHdIgateConfig c = { .aprs = TRUE, .call = "OK1HRA-10", .passcode = "12345", .server = server, .sondehub = TRUE,
                          .sondehub_url = sh, .uploader = "OK1HRA", .grid4 = "JO60WA", .ohfd = TRUE, .ohfd_url = od,
                          .ohfd_call = "OK1HRA", .ohfd_spots = TRUE, .version = "IonoSpotter 0.20.4", .retry_s = 1,
                          .sent = sent_cb, .sent_user = went };
  SkimHdIgate *g = skim_hd_igate_new(&c);
  SkimIgateOhfd e = sample(1, live_balloon());
  const gint64 t0 = g_get_real_time();
  skim_hd_igate_ohfd(g, &e, "20m", 0, SKIM_IGATE_TO_APRS | SKIM_IGATE_TO_SONDEHUB | SKIM_IGATE_TO_OHFD);
  CHECK(wait_for(&s, 1, 5000) && od_wait(h.bodies, 1, 5000) && od_wait(o.sp, 1, 5000), "all three have it");
  spin(300);
  CHECK(went_is(1, 0, 1, 1, 0), "one to each, with what it got");
  g_mutex_lock(&id_mu);
  const gint64 a = last_id[SKIM_IGATE_SENT_APRS_OHF];
  CHECK(a >= t0 && a == last_id[SKIM_IGATE_SENT_SONDEHUB] && a == last_id[SKIM_IGATE_SENT_OHFD],
        "one frame, one id (%" G_GINT64_FORMAT ")", a);
  g_mutex_unlock(&id_mu);
  skim_hd_igate_free(g);
  g_socket_listener_close(s.l);
  g_thread_join(th);
  g_object_unref(s.l);
  g_object_unref(srv);
  g_ptr_array_unref(h.bodies);
  g_ptr_array_unref(o.hb);
  g_ptr_array_unref(o.sp);
}

int main(void) {
  printf("1. upstream ohf-igate's tests\n");
  upstream_aprs();
  upstream_edges();
  upstream_model();
  upstream_sondehub();
  upstream_directory();
  printf("2. WIFILT's JS8 frames\n");
  wifilt_js8();
  printf("3. the client against stand-ins\n");
  client_aprs();
  client_sondehub();
  client_ohfd();
  client_one_id();
  printf("igate: %d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
