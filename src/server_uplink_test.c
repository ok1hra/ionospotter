/* server_uplink_test.c — gate `server-uplink` (docs/SERVER.md): the uplink
 * end to end in one process.
 *
 *  1. a released station's spots reach the server, acknowledged;
 *  2. the server away: what the station spotted meanwhile comes after, once;
 *  3. another installation under the same call: "key";
 *  4. a development build: "dev"; a version that is no release: "version";
 *  5. a signature for another server name: "sig";
 *  6. what a stranger may take (limit.h, docs/SERVER.md "Limits"): the spots
 *     a minute over a reconnect, the calls bound anew by one address, a
 *     WebSocket message without an end, a call bound that never spotted;
 *  7. the spot checks; the readers on junk (no crash, FALSE).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "headless/uplink.h"
#include "minisign_testkit.h"
#include "server/clients.h"
#include "server/limit.h"
#include "server/releases.h"
#include "server/up_srv.h"

#include <glib/gstdio.h>
#include <math.h>
#include <string.h>
#include "test_ports.h"
#include "test_tmp.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; g_printerr("FAIL %s:%d: ", __FILE__, __LINE__); \
  g_printerr(__VA_ARGS__); g_printerr("\n"); } } while (0)

typedef struct {
  GPtrArray *calls;             /* the spots' calls, as they came             */
} Got;

static void on_spot(const SkimSrvStation *st, const SkimUpSpot *s, const char *band, gpointer user) {
  Got *g = user;
  g_ptr_array_add(g->calls, g_strdup_printf("%s>%s@%s", st->call, s->call, band));
}

/* Run the loop until cond holds or secs pass. */
static gboolean wait_for(gboolean (*cond)(gpointer), gpointer data, double secs) {
  const gint64 end = g_get_monotonic_time() + (gint64)(secs * G_USEC_PER_SEC);
  while (g_get_monotonic_time() < end) {
    if (cond(data)) { return TRUE; }
    g_main_context_iteration(NULL, FALSE);
    g_usleep(2000);
  }
  return cond(data);
}

typedef struct { SkimUplink *u; const char *state; const char *why; } St;

static gboolean has_state(gpointer data) {
  St *s = data;
  char *j = skim_uplink_status_json(s->u);
  char want[64];
  g_snprintf(want, sizeof(want), "\"state\":\"%s\"", s->state);
  gboolean ok = strstr(j, want) != NULL;
  if (ok && s->why) {
    char w[96];
    g_snprintf(w, sizeof(w), "\"why\":\"%s", s->why);
    ok = strstr(j, w) != NULL;
  }
  g_free(j);
  return ok;
}

typedef struct { Got *g; guint n; } Count;
static gboolean has_n(gpointer data) { Count *c = data; return c->g->calls->len >= c->n; }

typedef struct { SkimUplink *u; guint64 acked; } Ack;
static gboolean has_ack(gpointer data) {
  Ack *a = data;
  char *j = skim_uplink_status_json(a->u);
  char want[48];
  g_snprintf(want, sizeof(want), "\"acked\":%" G_GUINT64_FORMAT ",", a->acked);
  const gboolean ok = strstr(j, want) != NULL;
  g_free(j);
  return ok;
}

static SkimUpSpot spot(const char *call, double hz) {
  SkimUpSpot s = { .hz = hz, .snr = 12, .wpm = 25, .ph = NAN };
  g_strlcpy(s.call, call, sizeof(s.call));
  g_strlcpy(s.mode, "CW", sizeof(s.mode));
  return s;
}

typedef struct {
  SoupServer *srv;
  SkimSrvUp *up;
} Server;

static Server server_start(guint port, SkimSrvClients *cl, SkimSrvReleases *rel, Got *got, guint *bound) {
  Server s = { soup_server_new(NULL, NULL), NULL };
  const char *hosts[] = { "127.0.0.1", NULL };
  const SkimSrvUpConfig uc = { .hosts = hosts, .name = "gate", .clients = cl, .releases = rel,
                               .spot_cb = on_spot, .user = got };
  s.up = skim_srv_up_new(s.srv, &uc);
  GError *e = NULL;
  GInetAddress *lo = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
  GSocketAddress *sa = g_inet_socket_address_new(lo, (guint16)port);
  /* the same port again after a stop: the old socket may linger a moment */
  gboolean ok = FALSE;
  for (int i = 0; i < 100 && !(ok = soup_server_listen(s.srv, sa, 0, &e)); i++) {
    g_clear_error(&e);
    g_usleep(50000);
  }
  CHECK(ok, "listen: %s", e ? e->message : "?");
  g_clear_error(&e);
  g_object_unref(sa);
  g_object_unref(lo);
  if (bound) {
    GSList *uris = soup_server_get_uris(s.srv);
    *bound = uris ? (guint)g_uri_get_port(uris->data) : 0;
    g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
  }
  return s;
}

static void server_stop(Server *s) {
  skim_srv_up_free(s->up);
  soup_server_disconnect(s->srv);
  g_object_unref(s->srv);
  for (int i = 0; i < 50; i++) { g_main_context_iteration(NULL, FALSE); }
}

static SkimUplink *client2(const char *url, const char *url_was, const char *call, const char *version, const char *build,
                           const char *key) {
  const SkimUplinkConfig c = { .url = url, .url_was = url_was, .call = call, .locator = "JO60WA", .version = version,
                               .build = build, .key_path = key, .name = "gate", .retry_s = 1 };
  GError *e = NULL;
  SkimUplink *u = skim_uplink_new(&c, &e);
  CHECK(u, "uplink: %s", e ? e->message : "?");
  g_clear_error(&e);
  return u;
}
static SkimUplink *client(const char *url, const char *call, const char *version, const char *build, const char *key) {
  return client2(url, NULL, call, version, build, key);
}

static void checks(void) {
  const gint64 now = 1800000000;
  char band[8];
  const char *why = NULL;
  SkimUpSpot s = spot("DL1ABC", 14025000);
  s.ts = now;
  CHECK(skim_srv_spot_check(&s, now, band, sizeof(band), &why) && strcmp(band, "20m") == 0, "a good spot");
  s = spot("DL1ABC", 14500000); s.ts = now;
  CHECK(!skim_srv_spot_check(&s, now, band, sizeof(band), &why) && strcmp(why, "frequency") == 0, "off the band");
  s = spot("<script>", 14025000); s.ts = now;
  CHECK(!skim_srv_spot_check(&s, now, band, sizeof(band), &why) && strcmp(why, "call") == 0, "a bad call");
  s = spot("DL1ABC", 14025000); s.ts = now - 3 * 3600;
  CHECK(!skim_srv_spot_check(&s, now, band, sizeof(band), &why) && strcmp(why, "time") == 0, "too old");
  s = spot("DL1ABC", 14025000); s.ts = now; g_strlcpy(s.mode, "SSB", sizeof(s.mode));
  CHECK(!skim_srv_spot_check(&s, now, band, sizeof(band), &why) && strcmp(why, "mode") == 0, "a mode not listed");
  s = spot("DL1ABC", 14025000); s.ts = now; s.snr = 400;
  CHECK(!skim_srv_spot_check(&s, now, band, sizeof(band), &why) && strcmp(why, "range") == 0, "SNR out of range");
  s = spot("DL1ABC", 14025000); s.ts = now; g_strlcpy(s.msg, "a\001b", sizeof(s.msg));
  CHECK(!skim_srv_spot_check(&s, now, band, sizeof(band), &why), "a control character");

  /* the readers on junk: every prefix of good messages, and noise */
  SkimUpSpot sp = spot("DL1ABC", 7012000);
  sp.s = 7;
  sp.ts = now;
  g_strlcpy(sp.msg, "CQ \"x\" \\ y", sizeof(sp.msg));
  char *j = skim_up_spot_json(&sp);
  SkimUpSpot back;
  CHECK(skim_up_spot_parse(j, strlen(j), &back) && back.s == 7 && strcmp(back.msg, sp.msg) == 0 &&
        fabs(back.hz - 7012000) < 1, "a spot round trip: %s", j);
  for (gsize n = 0; n < strlen(j); n++) { skim_up_spot_parse(j, n, &back); }
  g_free(j);
  /* merged decoding's mark travels; anything but a, b, ab is dropped */
  g_strlcpy(sp.alone, "b", sizeof(sp.alone));
  j = skim_up_spot_json(&sp);
  CHECK(strstr(j, "\"alone\":\"b\"") && skim_up_spot_parse(j, strlen(j), &back) && strcmp(back.alone, "b") == 0,
        "a spot's alone round trip: %s", j);
  g_free(j);
  const char *bad = "{\"t\":\"spot\",\"s\":8,\"ts\":1,\"call\":\"DL1ABC\",\"mode\":\"FT8\",\"hz\":7074000,\"alone\":\"x\"}";
  CHECK(skim_up_spot_parse(bad, strlen(bad), &back) && back.alone[0] == '\0', "alone \"x\": dropped");
  sp.alone[0] = '\0';
  j = skim_up_spot_json(&sp);
  CHECK(!strstr(j, "alone"), "no alone, no key");
  g_free(j);
  SkimUpHello h = { .proto = 1 }, hb;
  g_strlcpy(h.call, "OK1HRA", sizeof(h.call));
  j = skim_up_hello_json(&h);
  CHECK(skim_up_hello_parse(j, strlen(j), &hb) && strcmp(hb.call, "OK1HRA") == 0, "a hello round trip");
  for (gsize n = 0; n < strlen(j); n++) { skim_up_hello_parse(j, n, &hb); }
  g_free(j);
  /* the station's caps ([access] users / per_ip) travel; a hello of before
   * (none) says caps FALSE, 0 = no limit stays 0 */
  h.users = 37;
  h.per_ip = 2;
  j = skim_up_hello_json(&h);
  CHECK(skim_up_hello_parse(j, strlen(j), &hb) && hb.caps && hb.users == 37 && hb.per_ip == 2,
        "the hello carries users/per_ip: %s", j);
  g_free(j);
  h.users = h.per_ip = 0;
  j = skim_up_hello_json(&h);
  CHECK(skim_up_hello_parse(j, strlen(j), &hb) && hb.caps && hb.users == 0 && hb.per_ip == 0, "no limit = 0");
  g_free(j);
  {
    const char *old = "{\"t\":\"hello\",\"proto\":1,\"call\":\"OK1HRA\",\"wf\":true}";
    CHECK(skim_up_hello_parse(old, strlen(old), &hb) && !hb.caps && !hb.stats && !hb.time, "a hello of before: no caps, no statistics, no time signals");
    h.stats = TRUE;
    j = skim_up_hello_json(&h);
    CHECK(skim_up_hello_parse(j, strlen(j), &hb) && hb.stats && !hb.time, "the hello says it passes the statistics: %s", j);
    g_free(j);
    h.time = TRUE;
    j = skim_up_hello_json(&h);
    CHECK(skim_up_hello_parse(j, strlen(j), &hb) && hb.stats && hb.time, "… and that it decodes time signals: %s", j);
    g_free(j);
    SkimUpRelayReq rq;
    const char *q1 = "{\"m\":\"GET\",\"p\":\"/\",\"ip\":\"1.2.3.4\",\"seat\":\"\",\"gz\":true}", *q0 = "{\"m\":\"GET\",\"p\":\"/\",\"ip\":\"1.2.3.4\"}";
    CHECK(skim_up_relay_req_parse(q1, strlen(q1), &rq) && rq.gz && skim_up_relay_req_parse(q0, strlen(q0), &rq) && !rq.gz,
          "a request asks for gzip, one of before does not");
  }
  GRand *r = g_rand_new_with_seed(7);
  for (int i = 0; i < 20000; i++) {
    char buf[64];
    const guint n = (guint)g_rand_int_range(r, 0, sizeof(buf));
    for (guint k = 0; k < n; k++) { buf[k] = "{}[]\":,\\ tsnu0123456789.-e"[g_rand_int_range(r, 0, 27)]; }
    skim_up_spot_parse(buf, n, &back);
    char t[24];
    skim_up_type(buf, n, t, sizeof(t));
  }
  g_rand_free(r);

  /* a band as it is set: there and back, and what is no such thing */
  {
    SkimUpBand b = { .i = 1, .of = 3, .band = "20m-2", .lo = 14000000, .hi = 14096000, .in = 3, .modes = "CW=cw-v4.1 FT8=14074000,14090000 ",
                     .ext_said = TRUE, .ext = "CW=learned-0.2o RTTY=balanced" }, g;
    char *j = skim_up_band_json(&b);
    char ty[24];
    CHECK(skim_up_type(j, strlen(j), ty, sizeof(ty)) && strcmp(ty, "band") == 0, "a band's message: its type");
    CHECK(skim_up_band_parse(j, strlen(j), &g) && memcmp(&g, &b, sizeof(g)) == 0, "a band's message there and back: %s", j);
    g_free(j);
    static const char OLD[] = "{\"t\":\"band\",\"i\":0,\"of\":1,\"b\":\"20m\",\"lo\":1,\"hi\":2,\"in\":1,\"m\":\"CW=cw-v4.1 \"}";
    static const char NONE[] = "{\"t\":\"band\",\"i\":0,\"of\":1,\"b\":\"20m\",\"lo\":1,\"hi\":2,\"in\":1,\"m\":\"CW=cw-v2 \",\"x\":\"\"}";
    CHECK(skim_up_band_parse(OLD, strlen(OLD), &g) && !g.ext_said, "a station of before: a band, no word of its extractors");
    CHECK(skim_up_band_parse(NONE, strlen(NONE), &g) && g.ext_said && !g.ext[0], "a band no extractor decides");
    static const char *const BAD[] = {
      "{\"t\":\"band\",\"i\":0,\"of\":1,\"b\":\"20m\",\"lo\":1,\"hi\":2,\"in\":1,\"m\":\"\",\"x\":\"CW=<b>\"}",
      "{\"t\":\"band\",\"i\":3,\"of\":3,\"b\":\"20m\",\"lo\":1,\"hi\":2,\"in\":1,\"m\":\"\"}",
      "{\"t\":\"band\",\"i\":0,\"of\":99,\"b\":\"20m\",\"lo\":1,\"hi\":2,\"in\":1,\"m\":\"\"}",
      "{\"t\":\"band\",\"i\":0,\"of\":1,\"b\":\"<b>\",\"lo\":1,\"hi\":2,\"in\":1,\"m\":\"\"}",
      "{\"t\":\"band\",\"i\":0,\"of\":1,\"b\":\"20m\",\"lo\":2,\"hi\":2,\"in\":1,\"m\":\"\"}",
      "{\"t\":\"band\",\"i\":0,\"of\":1,\"b\":\"20m\",\"lo\":1,\"hi\":2,\"in\":0,\"m\":\"\"}",
      "{\"t\":\"band\",\"i\":0,\"of\":1,\"b\":\"20m\",\"lo\":1,\"hi\":2,\"in\":1,\"m\":\"CW=<script>\"}",
      "{\"t\":\"band\",\"i\":0,\"of\":1,\"b\":\"20m\",\"lo\":1,\"hi\":2,\"in\":1}",
    };
    for (guint i = 0; i < G_N_ELEMENTS(BAD); i++) { CHECK(!skim_up_band_parse(BAD[i], strlen(BAD[i]), &g), "no band's message: %s", BAD[i]); }
  }

  /* the relay's whitelist (uplink.c): what the server may ask of a station's page */
  static const struct { const char *m, *p; gboolean ws, ok; } RL[] = {
    { "GET", "/", FALSE, TRUE }, { "GET", "/app.js", FALSE, TRUE }, { "GET", "/status.json", FALSE, TRUE },
    { "GET", "/api/spots?minutes=30", FALSE, TRUE }, { "GET", "/api/ft8?dial=14074000&since=0", FALSE, TRUE },
    { "GET", "/neteq/player-worklet.js", FALSE, TRUE }, { "GET", "/cw/deepcw-v4-narrow.bin", FALSE, TRUE },
    { "GET", "/ws/waterfall?seat=ab12-x", TRUE, TRUE },
    { "GET", "/api/config", FALSE, FALSE }, { "GET", "/api/log", FALSE, FALSE }, { "GET", "/api/db/search?q=X", FALSE, FALSE },
    { "GET", "/api/update", FALSE, FALSE }, { "GET", "/api/redpitaya", FALSE, FALSE }, { "GET", "/rx.html", FALSE, FALSE },
    { "GET", "/stats.json?hours=24", FALSE, TRUE }, { "GET", "/api/phase_hist?digi=1&hours=24", FALSE, TRUE },
    { "GET", "/api/prop?band=20m&days=60", FALSE, TRUE }, { "GET", "/api/voacap", FALSE, TRUE },
    { "GET", "/api/time?hours=24&ref=dcf77p", FALSE, TRUE }, { "POST", "/api/time", FALSE, FALSE },
    { "GET", "/api/ncdxf?t0=1797577200&step=720&n=120&band=20m", FALSE, TRUE }, { "GET", "/api/ncdxf?scope=20m&since=41", FALSE, TRUE }, { "POST", "/api/ncdxf", FALSE, FALSE },
    { "GET", "/api/visitors?all=1", FALSE, FALSE }, { "GET", "/api/inbox", FALSE, FALSE }, { "GET", "/x.json", FALSE, FALSE },
    { "POST", "/stats.json", FALSE, FALSE }, { "POST", "/api/visitor", FALSE, FALSE }, { "GET", "/../etc/passwd", FALSE, FALSE },
    { "GET", "//evil/app.js", FALSE, FALSE }, { "GET", "/ws/fastrx", TRUE, FALSE }, { "GET", "/ws/waterfall", FALSE, FALSE },
    { "GET", "/status.json?x=<script>", FALSE, FALSE }, { "GET", "/app.js\r\nX: y", FALSE, FALSE },
  };
  for (guint i = 0; i < G_N_ELEMENTS(RL); i++) {
    CHECK(skim_uplink_relay_allowed(RL[i].m, RL[i].p, RL[i].ws) == RL[i].ok, "the relay's whitelist: %s %s%s → %s",
          RL[i].m, RL[i].p, RL[i].ws ? " (socket)" : "", RL[i].ok ? "allowed" : "refused");
  }
}

/* clients.tsv: a file of before read, how a station was last here kept over a
 * restart, who is in the list of those offline and in what order */
static void last_here(void) {
  char *dir = skim_test_tmpdir("skim-srv-XXXXXX", NULL), *f = g_build_filename(dir, "clients.tsv", NULL);
  g_file_set_contents(f, "# ionospotter-server clients 1\nOK1A\tkeyA\t1000\t0\nOK2B\tkeyB\t1000\t0\nOK3C\tkeyC\t1000\t1\nOK4D\tkeyD\t1000\t0\n", -1, NULL);
  GHashTable *on = g_hash_table_new(g_str_hash, g_str_equal);
  SkimSrvClients *c = skim_srv_clients_open(dir, NULL);
  char *j = skim_srv_clients_offline_json(c, on, 0);
  CHECK(strcmp(j, "[]") == 0, "a file of before: when they were here is not known, none listed: %s", j);
  g_free(j);
  CHECK(skim_srv_clients_check(c, "OK1A", "keyA") == SKIM_SRV_KEY_OK && skim_srv_clients_check(c, "OK1A", "keyB") == SKIM_SRV_KEY_OTHER,
        "… its keys hold");
  skim_srv_clients_seen(c, "OK1A", "JO60", "9.9.1", "a\tname", 5000);
  skim_srv_clients_seen_seed(c, "OK1A", 9000);    /* known already */
  skim_srv_clients_seen_seed(c, "OK2B", 7000);
  skim_srv_clients_seen(c, "OK3C", "JO70", "9.9.1", "", 8000);          /* blocked */
  skim_srv_clients_seen(c, "OK4D", "JN79", "9.9.1", "", 6000);
  skim_srv_clients_seen(c, "OK9X", "JN79", "9.9.1", "", 6000);          /* bound to nothing */
  skim_srv_clients_free(c);
  c = skim_srv_clients_open(dir, NULL);
  j = skim_srv_clients_offline_json(c, on, 0);
  CHECK(strcmp(j, "[{\"call\":\"OK2B\",\"loc\":\"\",\"name\":\"\",\"version\":\"\",\"last\":7000},"
                  "{\"call\":\"OK4D\",\"loc\":\"JN79\",\"name\":\"\",\"version\":\"9.9.1\",\"last\":6000},"
                  "{\"call\":\"OK1A\",\"loc\":\"JO60\",\"name\":\"a name\",\"version\":\"9.9.1\",\"last\":5000}]") == 0,
        "kept over a restart, the last one first, a blocked one left out: %s", j);
  g_free(j);
  g_hash_table_add(on, "OK4D");
  j = skim_srv_clients_offline_json(c, on, 5000);
  CHECK(strstr(j, "OK2B") && !strstr(j, "OK4D") && !strstr(j, "OK1A"), "… not one online, nor one gone too long: %s", j);
  g_free(j);
  CHECK(skim_srv_clients_check(c, "OK2B", "keyA") == SKIM_SRV_KEY_OTHER && skim_srv_clients_check(c, "OK3C", "keyC") == SKIM_SRV_KEY_BLOCKED,
        "… the keys and the block too");
  skim_srv_clients_free(c);
  g_hash_table_destroy(on);
  char *rm = g_strdup_printf("rm -rf '%s'", dir);
  if (system(rm) != 0) { g_printerr("could not remove %s\n", dir); }
  g_free(rm);
  g_free(f);
  g_free(dir);
}

/* Whose an address is, a bucket, a call kept for nobody. */
static void limits(void) {
  static const struct { const char *a, *who; } W[] = {
    { "192.0.2.7", "192.0.2.7" }, { "::ffff:192.0.2.7", "192.0.2.7" }, { "::1", "::1" }, { "?", "?" },
    { "2001:db8:1:2:aaaa::1", "2001:0db8:0001:0002::/64" }, { "2001:db8:1:2:bbbb::9", "2001:0db8:0001:0002::/64" },
    { "2001:db8:1:3::1", "2001:0db8:0001:0003::/64" },
  };
  for (guint i = 0; i < G_N_ELEMENTS(W); i++) {
    char *w = skim_srv_group(W[i].a);
    CHECK(strcmp(w, W[i].who) == 0, "%s is %s: %s", W[i].a, W[i].who, w);
    g_free(w);
  }
  SkimSrvBucket b = { 0 };
  int n = 0;
  for (int i = 0; i < 10; i++) { n += skim_srv_take(&b, 0.001, 3); }
  CHECK(n == 3, "a bucket of three gives three: %d", n);

  char *dir = skim_test_tmpdir("skim-srv-XXXXXX", NULL), *f = g_build_filename(dir, "clients.tsv", NULL);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC, old = now - 8 * 86400;
  char *text = g_strdup_printf("OK1OLD\tk\t%" G_GINT64_FORMAT "\t0\t%" G_GINT64_FORMAT "\tJO60\t9.9.1\ta\t0\n"
                               "OK1NEW\tk\t%" G_GINT64_FORMAT "\t0\t%" G_GINT64_FORMAT "\tJO60\t9.9.1\ta\t0\n"
                               "OK1SPT\tk\t%" G_GINT64_FORMAT "\t0\t%" G_GINT64_FORMAT "\tJO60\t9.9.1\ta\t1\n"
                               "OK1BLK\tk\t%" G_GINT64_FORMAT "\t1\t%" G_GINT64_FORMAT "\tJO60\t9.9.1\ta\t0\n"
                               "OK1BEF\tk\t%" G_GINT64_FORMAT "\t0\t%" G_GINT64_FORMAT "\tJO60\t9.9.1\ta\n",
                               old, old, now, now, old, old, old, old, old, old);
  g_file_set_contents(f, text, -1, NULL);
  g_free(text);
  SkimSrvClients *c = skim_srv_clients_open(dir, NULL);
  GHashTable *on = g_hash_table_new(g_str_hash, g_str_equal);
  char *j = skim_srv_clients_offline_json(c, on, 0);
  CHECK(strstr(j, "OK1SPT") && strstr(j, "OK1BEF") && !strstr(j, "OK1NEW"), "one that never spotted is not in the list: %s", j);
  g_free(j);
  skim_srv_clients_save(c);
  CHECK(!skim_srv_clients_known(c, "OK1OLD") && skim_srv_clients_known(c, "OK1NEW") && skim_srv_clients_known(c, "OK1SPT") &&
        skim_srv_clients_known(c, "OK1BLK") && skim_srv_clients_known(c, "OK1BEF"),
        "a call bound a week ago that never spotted is anybody's again, no other");
  skim_srv_clients_spotted(c, "OK1NEW");
  skim_srv_clients_free(c);
  c = skim_srv_clients_open(dir, NULL);
  j = skim_srv_clients_offline_json(c, on, 0);
  CHECK(strstr(j, "OK1NEW") && !strstr(j, "OK1OLD"), "… kept over a restart: %s", j);
  g_free(j);
  skim_srv_clients_free(c);
  g_hash_table_destroy(on);
  char *rm = g_strdup_printf("rm -rf '%s'", dir);
  if (system(rm) != 0) { g_printerr("could not remove %s\n", dir); }
  g_free(rm);
  g_free(f);
  g_free(dir);
}

/* A WebSocket by hand: a message of frames that never ends. TRUE = the server
 * let go of it (sent: how much it took till then). */
static gboolean endless(guint port, gsize *sent) {
  GSocket *k = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL);
  GInetAddress *lo = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
  GSocketAddress *sa = g_inet_socket_address_new(lo, (guint16)port);
  g_socket_connect(k, sa, NULL, NULL);
  g_socket_set_blocking(k, FALSE);
  const char *up = "GET /up HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n"
                   "Sec-WebSocket-Protocol: ionospotter-up.1\r\n\r\n";
  g_socket_send(k, up, strlen(up), NULL, NULL);
  guint8 fr[8 + 4000];
  memset(fr, 'a', sizeof(fr));
  fr[1] = 0x80 | 126;                          /* masked with zeros, 4000 bytes */
  fr[2] = 4000 >> 8;
  fr[3] = 4000 & 0xff;
  memset(fr + 4, 0, 4);
  gboolean gone = FALSE, head = FALSE;
  gsize at = 0;
  *sent = 0;
  const gint64 end = g_get_monotonic_time() + 6 * G_USEC_PER_SEC;
  while (!gone && g_get_monotonic_time() < end) {
    while (g_main_context_iteration(NULL, FALSE)) {}
    char b[4096];
    GError *e = NULL;
    const gssize n = g_socket_receive(k, b, sizeof(b) - 1, NULL, &e);
    if (n > 0) {
      b[n] = '\0';
      head = head || strstr(b, " 101 ");
    }
    gone = n == 0 || (n < 0 && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK));
    g_clear_error(&e);
    if (head && !gone && *sent < (8 << 20)) {
      fr[0] = *sent ? 0x00 : 0x01;             /* text, then "goes on", never FIN */
      const gssize w = g_socket_send(k, (const char *)fr + at, sizeof(fr) - at, NULL, NULL);
      if (w > 0) { at += (gsize)w; }
      if (at == sizeof(fr)) { at = 0; *sent += sizeof(fr); }
    }
    g_usleep(200);
  }
  CHECK(head, "the hand-made WebSocket opened");
  g_object_unref(k);
  g_object_unref(sa);
  g_object_unref(lo);
  return gone;
}

/* A Panorama that moves (url_was): nobody at the new address yet — the one of
 * before, signed for its own name; once the new one answers, there. One server
 * at a time (up_srv.c the_up), a call bound already (OK1HRA, key). */
static gboolean at_url(gpointer data) {
  St *s = data;
  char *j = skim_uplink_status_json(s->u), *w = g_strdup_printf("\"url\":\"%s\"%s,\"state\":\"connected\"", s->state, s->why);
  const gboolean ok = strstr(j, w) != NULL;
  g_free(w);
  g_free(j);
  return ok;
}
static void moves(const char *dir, const char *key, Server *s, guint port, SkimSrvClients *cl, SkimSrvReleases *rr, Got *got) {
  const guint np = skim_test_ports(1);         /* free and this gate's (test_ports.h) */
  char *was = g_strdup_printf("ws://127.0.0.1:%u/up", port), *was_l = g_strdup_printf("ws://localhost:%u/up", port);
  char *now = g_strdup_printf("ws://127.0.0.1:%u/up", np), *kf = g_build_filename(dir, "f.key", NULL);
  SkimUplink *f = client2(was_l, was, "OK2DDD", "9.9.1", "", kf);       /* (the server is not called localhost) */
  St st = { f, "refused", "sig" };
  CHECK(wait_for(has_state, &st, 10), "an address that answers is the one used, its refusal too");
  skim_uplink_free(f);
  f = client2(now, was_l, "OK2DDD", "9.9.1", "", kf);
  st.u = f;
  CHECK(wait_for(has_state, &st, 10), "the address of before is signed for by its own name");
  skim_uplink_free(f);
  f = client2(now, was, "OK1HRA", "9.9.1", "", key);
  st = (St){ f, was, ",\"was\":true" };
  CHECK(wait_for(at_url, &st, 10), "nobody at the new address: connected at the one of before, and the status says so");
  server_stop(s);
  *s = server_start(np, cl, rr, got, NULL);
  st = (St){ f, now, "" };
  CHECK(wait_for(at_url, &st, 10), "the new one answers: connected there");
  server_stop(s);
  st = (St){ f, "retrying", NULL };
  CHECK(wait_for(has_state, &st, 10), "neither answers: tried again");
  *s = server_start(port, cl, rr, got, NULL);
  st = (St){ f, was, ",\"was\":true" };
  CHECK(wait_for(at_url, &st, 10), "... until one does");
  skim_uplink_free(f);
  g_free(was);
  g_free(was_l);
  g_free(now);
  g_free(kf);
}

int main(void) {
  checks();
  last_here();
  limits();

  char *dir = skim_test_tmpdir("skim-srv-XXXXXX", NULL);
  char *state = g_build_filename(dir, "state", NULL);
  char *rel = g_build_filename(dir, "rel", NULL);
  g_mkdir_with_parents(rel, 0700);
  /* the releases: 9.9.1 signed with the gate's key, 9.9.2 not there */
  SkimMsKey *mk = skim_ms_key_new();
  char *dummy = g_build_filename(dir, "dummy", NULL);
  g_file_set_contents(dummy, "x", 1, NULL);
  char *sig = skim_ms_sign(mk, dummy, "timestamp:0\tfile:ionospotter-9.9.1-x86_64.AppImage\thashed", TRUE);
  char *sp = g_build_filename(rel, "9.9.1.minisig", NULL);
  g_file_set_contents(sp, sig, -1, NULL);
  char *tmpl = g_strdup_printf("file://%s/{v}.minisig", rel);
  const char *keys[] = { skim_ms_key_pub(mk), NULL };

  SkimSrvClients *cl = skim_srv_clients_open(state, NULL);
  SkimSrvReleases *rr = skim_srv_releases_new(state, tmpl, keys);
  Got got = { g_ptr_array_new_with_free_func(g_free) };
  guint port = 0;
  Server s = server_start(0, cl, rr, &got, &port);
  CHECK(port > 0, "a port");
  char *url = g_strdup_printf("ws://127.0.0.1:%u/up", port);
  char *ka = g_build_filename(dir, "a.key", NULL), *kb = g_build_filename(dir, "b.key", NULL);

  /* 1. a released station */
  SkimUplink *a = client(url, "OK1HRA", "9.9.1", "", ka);
  St st = { a, "connected", NULL };
  CHECK(wait_for(has_state, &st, 10), "station A connected");
  SkimUpSpot x = spot("DL1ABC", 14025000);
  skim_uplink_spot(a, &x);
  x = spot("W1AW", 7012000);
  skim_uplink_spot(a, &x);
  x = spot("<bad>", 7012000);                  /* dropped by the server */
  skim_uplink_spot(a, &x);
  Count cn = { &got, 2 };
  CHECK(wait_for(has_n, &cn, 10), "two spots arrived (%u)", got.calls->len);
  Ack ak = { a, 3 };
  CHECK(wait_for(has_ack, &ak, 10), "all three acknowledged (the bad one too)");
  CHECK(got.calls->len == 2 && strcmp(got.calls->pdata[0], "OK1HRA>DL1ABC@20m") == 0 &&
        strcmp(got.calls->pdata[1], "OK1HRA>W1AW@40m") == 0, "the spots as sent");
  char *sj = skim_srv_up_json(s.up, NULL);
  CHECK(strstr(sj, "\"call\":\"OK1HRA\"") && strstr(sj, "\"loc\":\"JO60\"") && strstr(sj, "\"dropped\":1"),
        "online, locator cut to 4, one dropped: %s", sj);
  g_free(sj);
  char *oj = skim_srv_up_offline_json(s.up, 0);
  CHECK(strcmp(oj, "[]") == 0, "… and not among those offline: %s", oj);
  g_free(oj);

  /* 2. the server away: spotted meanwhile, sent after, once */
  server_stop(&s);
  St rs = { a, "retrying", NULL };
  CHECK(wait_for(has_state, &rs, 10), "A sees the server gone");
  {
    GHashTable *none = g_hash_table_new(g_str_hash, g_str_equal);
    oj = skim_srv_clients_offline_json(cl, none, g_get_real_time() / G_USEC_PER_SEC - 60);
    CHECK(strstr(oj, "{\"call\":\"OK1HRA\",\"loc\":\"JO60\",\"name\":\"gate\",\"version\":\"9.9.1\",\"last\":"),
          "a server that stops keeps who was here, as what and when: %s", oj);
    g_free(oj);
    g_hash_table_destroy(none);
  }
  x = spot("JA1XYZ", 21020000);
  skim_uplink_spot(a, &x);
  x = spot("VK2ABC", 28020000);
  skim_uplink_spot(a, &x);
  s = server_start(port, cl, rr, &got, NULL);
  cn.n = 4;
  CHECK(wait_for(has_n, &cn, 15), "the two came after the restart (%u)", got.calls->len);
  for (int i = 0; i < 300; i++) { g_main_context_iteration(NULL, FALSE); g_usleep(2000); }
  CHECK(got.calls->len == 4 && strcmp(got.calls->pdata[2], "OK1HRA>JA1XYZ@15m") == 0 &&
        strcmp(got.calls->pdata[3], "OK1HRA>VK2ABC@10m") == 0, "… once each (%u)", got.calls->len);

  /* 3. another installation, the same call */
  SkimUplink *b = client(url, "OK1HRA", "9.9.1", "", kb);
  St sb = { b, "refused", "key" };
  CHECK(wait_for(has_state, &sb, 10), "another key refused");
  skim_uplink_free(b);

  /* 4. a development build; a version that is no release */
  char *kc = g_build_filename(dir, "c.key", NULL), *kd = g_build_filename(dir, "d.key", NULL);
  SkimUplink *c = client(url, "OK2AAA", "9.9.1", "-gabc123", kc);
  St sc = { c, "refused", "dev" };
  CHECK(wait_for(has_state, &sc, 10), "a development build refused");
  skim_uplink_free(c);
  SkimUplink *d = client(url, "OK2BBB", "9.9.2", "", kd);
  St sd = { d, "refused", "version" };
  CHECK(wait_for(has_state, &sd, 10), "no release refused");
  skim_uplink_free(d);
  char *cj = skim_srv_clients_json(cl);
  CHECK(!strstr(cj, "OK2AAA") && !strstr(cj, "OK2BBB"), "the refused calls bound to nothing: %s", cj);
  g_free(cj);

  /* 5. a signature for another name (the client connected to "localhost") */
  char *url2 = g_strdup_printf("ws://localhost:%u/up", port);
  char *ke = g_build_filename(dir, "e.key", NULL);
  SkimUplink *e = client(url2, "OK2CCC", "9.9.1", "", ke);
  St se = { e, "refused", "sig" };
  CHECK(wait_for(has_state, &se, 10), "a signature for another name refused");
  skim_uplink_free(e);

  /* 6a. the spots a minute (600) are the station's, not the connection's: a
   * reconnect gives none anew */
  skim_uplink_free(a);
  moves(dir, ka, &s, port, cl, rr, &got);
  const guint had = got.calls->len;
  for (int round = 0; round < 2; round++) {
    a = client(url, "OK1HRA", "9.9.1", "", ka);
    st = (St){ a, "connected", NULL };
    CHECK(wait_for(has_state, &st, 10), "station A again");
    const guint n = round ? 200 : 700;
    for (guint i = 0; i < n; i++) {
      char call[16];
      g_snprintf(call, sizeof(call), "DL%u%c%c%c", round, 'A' + i / 676 % 26, 'A' + i / 26 % 26, 'A' + i % 26);
      x = spot(call, 14001000 + 100 * i);
      skim_uplink_spot(a, &x);
    }
    ak = (Ack){ a, n };
    CHECK(wait_for(has_ack, &ak, 15), "all %u acknowledged", n);
    if (!round) { skim_uplink_free(a); }
  }
  CHECK(got.calls->len - had >= 590 && got.calls->len - had < 750, "900 sent over two connections: some 600 taken (%u)", got.calls->len - had);

  /* 6b. calls bound anew: five a day from one address (one is bound: A) */
  for (int i = 0; i < 5; i++) {
    char call[8], *kf = g_strdup_printf("%s/n%d.key", dir, i);
    g_snprintf(call, sizeof(call), "OK3AA%c", 'A' + i);
    SkimUplink *n = client(url, call, "9.9.1", "", kf);
    St sn = { n, "connected", NULL };
    CHECK(wait_for(has_state, &sn, 10), "a new station %s", call);
    skim_uplink_free(n);
    g_free(kf);
  }
  SkimUplink *n6 = client(url, "OK3AAZ", "9.9.1", "", kc);
  St s6 = { n6, "refused", "later" };
  CHECK(wait_for(has_state, &s6, 10), "the sixth new one: later");
  skim_uplink_free(n6);
  CHECK(!skim_srv_clients_known(cl, "OK3AAZ"), "… bound to nothing");

  /* 6c. a message without an end */
  gsize took = 0;
  const gboolean let_go = endless(port, &took);
  CHECK(let_go, "a message that never ends: let go (after %" G_GSIZE_FORMAT " KB)", took >> 10);

  /* the key file: 0600 */
  GStatBuf sb2;
  CHECK(g_stat(ka, &sb2) == 0 && (sb2.st_mode & 0777) == 0600, "the key file is 0600");

  skim_uplink_free(a);
  server_stop(&s);
  skim_srv_releases_free(rr);
  skim_srv_clients_free(cl);
  g_ptr_array_free(got.calls, TRUE);
  skim_ms_key_free(mk);
  char *rm = g_strdup_printf("rm -rf '%s'", dir);
  if (system(rm) != 0) { g_printerr("could not remove %s\n", dir); }
  g_free(rm);
  if (fails) {
    g_printerr("server-uplink: %d failed\n", fails);
    return 1;
  }
  g_print("server-uplink: all passed\n");
  return 0;
}
