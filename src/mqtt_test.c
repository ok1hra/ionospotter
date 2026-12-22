/*
 * ionospotter-mqtt-test — the top bar's MQTT value (headless/mqtt.h): the
 * packets it sends byte for byte, the remaining length, the topic filters
 * allowed, a payload as the text shown; then the whole client against a
 * stand-in broker on 127.0.0.1, two topics (a value each) — six connections
 * in a row:
 *   1 CONNECT/SUBSCRIBE as sent (both filters in one), a retained value on
 *     each, a QoS 1 one in two pieces (its PUBACK), one of 70 000 bytes
 *     skipped with the next one read, one no filter matches, the
 *     keep-alive's PINGREQ;
 *   2 CONNACK "not authorised": the error, the values kept, up false;
 *   3 SUBACK refused for both: the client closes;
 *   4 SUBACK refused for one: the client stays, that value marked;
 *   5 a broker that answers no ping: gone within 1.5 × the keep-alive;
 *   6 the end: DISCONNECT, and quickly.
 * And a broker that is not there at all (the second topic alone).
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "headless/mqtt.h"

#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

static int fails, checks;
static GMutex check_mu;
static void check(const char *what, int ok) {
  g_mutex_lock(&check_mu);
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
  fflush(stdout);
  g_mutex_unlock(&check_mu);
}

static gboolean bytes_eq(const GByteArray *a, const guint8 *b, gsize n) {
  return a && a->len == n && memcmp(a->data, b, n) == 0;
}

static gboolean vis(const char *payload, const char *want) {
  char *v = skim_hd_mqtt_value_text((const guint8 *)payload, payload ? strlen(payload) : 0);
  const gboolean ok = want ? v && strcmp(v, want) == 0 : v == NULL;
  if (!ok) { printf("       got \"%s\", want \"%s\"\n", v ? v : "(null)", want ? want : "(null)"); }
  g_free(v);
  return ok;
}

static void parts(void) {
  printf("the parts\n");
  {
    GByteArray *c = skim_hd_mqtt_connect_packet("ionospotter-0000abcd", 60);
    static const guint8 want[] = { 0x10, 32, 0, 4, 'M', 'Q', 'T', 'T', 4, 0x02, 0, 60, 0, 20,
                                   'i', 'o', 'n', 'o', 's', 'p', 'o', 't', 't', 'e', 'r', '-',
                                   '0', '0', '0', '0', 'a', 'b', 'c', 'd' };
    check("CONNECT: MQTT 3.1.1, clean session, keep-alive 60, the client id", bytes_eq(c, want, sizeof(want)));
    g_byte_array_unref(c);
    const char *one[] = { "a/+/#" }, *two[] = { "a/+/#", "b" };
    GByteArray *s = skim_hd_mqtt_subscribe_packet(1, one, 1);
    static const guint8 ws[] = { 0x82, 10, 0, 1, 0, 5, 'a', '/', '+', '/', '#', 0 };
    check("SUBSCRIBE: id 1, the filter, QoS 0", bytes_eq(s, ws, sizeof(ws)));
    g_byte_array_unref(s);
    s = skim_hd_mqtt_subscribe_packet(2, two, 2);
    static const guint8 ws2[] = { 0x82, 14, 0, 2, 0, 5, 'a', '/', '+', '/', '#', 0, 0, 1, 'b', 0 };
    check("SUBSCRIBE of two filters: one packet, each with its QoS 0", bytes_eq(s, ws2, sizeof(ws2)));
    g_byte_array_unref(s);
    char *t = g_strnfill(200, 'x');
    const char *big[] = { t };
    s = skim_hd_mqtt_subscribe_packet(7, big, 1);
    check("SUBSCRIBE of 205 bytes: a two-byte remaining length", s->len == 3 + 205 && s->data[1] == (205 % 128 | 0x80)
          && s->data[2] == 1);
    g_byte_array_unref(s);
    g_free(t);
  }
  {
    guint32 len = 0;
    guint hdr = 0;
    static const guint8 a[] = { 0x30, 0x00 }, b[] = { 0x30, 0xc1, 0x02 }, c[] = { 0x30, 0xff, 0xff, 0xff, 0x7f },
                        d[] = { 0x30, 0x80, 0x80, 0x80, 0x80, 0x01 }, e[] = { 0x30, 0x80 };
    check("remaining length 0", skim_hd_mqtt_remaining(a, 2, &len, &hdr) == 1 && len == 0 && hdr == 2);
    check("remaining length 321 (two bytes)", skim_hd_mqtt_remaining(b, 3, &len, &hdr) == 1 && len == 321 && hdr == 3);
    check("remaining length 268 435 455 (four bytes, the most)",
          skim_hd_mqtt_remaining(c, 5, &len, &hdr) == 1 && len == 268435455 && hdr == 5);
    check("a fifth length byte: malformed", skim_hd_mqtt_remaining(d, 6, &len, &hdr) == -1);
    check("a length not whole yet: more needed", skim_hd_mqtt_remaining(e, 2, &len, &hdr) == 0 &&
          skim_hd_mqtt_remaining(a, 1, &len, &hdr) == 0);
  }
  {
    check("topics allowed: a/b, +, #, a/+/c, a/#, $SYS/x, a//b, spaces",
          !skim_hd_mqtt_topic_bad("a/b") && !skim_hd_mqtt_topic_bad("+") && !skim_hd_mqtt_topic_bad("#") &&
          !skim_hd_mqtt_topic_bad("a/+/c") && !skim_hd_mqtt_topic_bad("a/#") && !skim_hd_mqtt_topic_bad("$SYS/x") &&
          !skim_hd_mqtt_topic_bad("a//b") && !skim_hd_mqtt_topic_bad("shack temp/°C"));
    check("topics refused: empty, a/#/b, a#, a/b#, a+, +a/b, a tab",
          skim_hd_mqtt_topic_bad("") && skim_hd_mqtt_topic_bad("a/#/b") && skim_hd_mqtt_topic_bad("a#") &&
          skim_hd_mqtt_topic_bad("a/b#") && skim_hd_mqtt_topic_bad("a+") && skim_hd_mqtt_topic_bad("+a/b") &&
          skim_hd_mqtt_topic_bad("a\tb"));
    char *t = g_strnfill(201, 'x');
    check("a topic of 201 characters refused, invalid UTF-8 refused",
          skim_hd_mqtt_topic_bad(t) != NULL && skim_hd_mqtt_topic_bad("a\xff") != NULL);
    g_free(t);
  }
  {
    static const struct { const char *f, *t; gboolean yes; } M[] = {
      { "a/b", "a/b", TRUE }, { "a/b", "a/c", FALSE }, { "a/b", "a/b/c", FALSE }, { "a/b/c", "a/b", FALSE },
      { "A/b", "a/b", FALSE }, { "+", "a", TRUE }, { "+", "a/b", FALSE }, { "+", "", TRUE },
      { "a/+/c", "a/b/c", TRUE }, { "a/+/c", "a//c", TRUE }, { "a/+/c", "a/b/d", FALSE },
      { "a/+", "a", FALSE }, { "a/+", "a/", TRUE }, { "+/+", "/x", TRUE }, { "/+", "/x", TRUE },
      { "#", "a/b/c", TRUE }, { "a/#", "a", TRUE }, { "a/#", "a/b/c", TRUE }, { "a/#", "ab", FALSE },
      { "a/b/#", "a", FALSE }, { "+/b/#", "x/b", TRUE },
      { "#", "$SYS/x", FALSE }, { "+/x", "$SYS/x", FALSE }, { "$SYS/#", "$SYS/x", TRUE }, { "$SYS/+", "$SYS/x", TRUE },
      { "shack temp/°C", "shack temp/°C", TRUE },
    };
    guint bad = 0;
    for (guint i = 0; i < G_N_ELEMENTS(M); i++) {
      if (skim_hd_mqtt_topic_match(M[i].f, M[i].t) != M[i].yes) {
        bad++;
        printf("       \"%s\" ~ \"%s\": %s\n", M[i].f, M[i].t, M[i].yes ? "should match" : "should not match");
      }
    }
    check("topic matching (MQTT 3.1.1 4.7): levels, +, #, a/# ↔ a, $ names, case", bad == 0);
  }
  {
    check("value: \"21.5\" as it is", vis("21.5", "21.5"));
    check("value: spaces and a line feed around it gone", vis("  21.5\r\n", "21.5"));
    check("value: control characters and runs of spaces → one space", vis("on\t\x01 air", "on air"));
    check("value: UTF-8 kept (°, Ω)", vis("12 °C · 50 Ω", "12 °C · 50 Ω"));
    check("value: invalid UTF-8 replaced", vis("a\xffz", "a\xef\xbf\xbdz"));
    check("value: bidi and zero-width characters dropped", vis("a\xe2\x80\xae" "b\xe2\x80\x8b" "c", "abc"));
    check("value: empty, only spaces = none", vis("", NULL) && vis(" \n ", NULL));
    check("value: 40 characters cut to 31 + …", vis("0123456789012345678901234567890123456789",
                                                     "0123456789012345678901234567890…"));
    check("value: 32 characters whole", vis("01234567890123456789012345678901", "01234567890123456789012345678901"));
    static const guint8 nul[] = { '2', 0, '1' };
    char *v = skim_hd_mqtt_value_text(nul, 3);
    check("value: a NUL byte in it is a space", v && strcmp(v, "2 1") == 0);
    g_free(v);
  }
}

/* ---- the stand-in broker -------------------------------------------------------- */

static GSocketListener *lst;
static guint16 bport;
static GAsyncQueue *to_main, *to_broker;

static gboolean rd(GInputStream *in, guint8 *b, gsize n) {
  gsize got = 0;
  return g_input_stream_read_all(in, b, n, &got, NULL, NULL) && got == n;
}

static gboolean wr(GOutputStream *out, const guint8 *b, gsize n) {
  return g_output_stream_write_all(out, b, n, NULL, NULL, NULL);
}

/* the next packet: its first byte and body; FALSE at the end or on error */
static gboolean read_pk(GInputStream *in, guint8 *first, GByteArray **body) {
  *body = NULL;
  if (!rd(in, first, 1)) { return FALSE; }
  guint32 len = 0, mul = 1;
  for (int i = 0; i < 4; i++) {
    guint8 c;
    if (!rd(in, &c, 1)) { return FALSE; }
    len += (guint32)(c & 0x7f) * mul;
    mul *= 128;
    if (!(c & 0x80)) { break; }
  }
  *body = g_byte_array_sized_new(len);
  g_byte_array_set_size(*body, len);
  return len == 0 || rd(in, (*body)->data, len);
}

typedef struct {
  GSocketConnection *c;
  GInputStream *in;
  GOutputStream *out;
  gboolean pong;          /* answer PINGREQ while waiting for something else */
  guint pings;
} Conn;

/* the next packet of this type; PINGREQs on the way answered (or not) */
static GByteArray *expect(Conn *k, guint type, guint8 *first_out) {
  for (;;) {
    guint8 first = 0;
    GByteArray *b = NULL;
    if (!read_pk(k->in, &first, &b)) {
      if (b) { g_byte_array_unref(b); }
      return NULL;
    }
    if ((first >> 4) == 12 && type != 12) {
      k->pings++;
      if (k->pong) {
        static const guint8 pr[] = { 0xd0, 0 };
        wr(k->out, pr, 2);
      }
      g_byte_array_unref(b);
      continue;
    }
    if (first_out) { *first_out = first; }
    if ((first >> 4) != type) {
      printf("       broker: packet type %u, wanted %u\n", first >> 4, type);
      g_byte_array_unref(b);
      return NULL;
    }
    return b;
  }
}

static gboolean accept_conn(Conn *k) {
  memset(k, 0, sizeof(*k));
  k->c = g_socket_listener_accept(lst, NULL, NULL, NULL);
  if (!k->c) { return FALSE; }
  g_socket_set_timeout(g_socket_connection_get_socket(k->c), 8);
  k->in = g_io_stream_get_input_stream(G_IO_STREAM(k->c));
  k->out = g_io_stream_get_output_stream(G_IO_STREAM(k->c));
  k->pong = TRUE;
  return TRUE;
}

static void close_conn(Conn *k) {
  if (!k->c) { return; }
  g_io_stream_close(G_IO_STREAM(k->c), NULL, NULL);
  g_object_unref(k->c);
  k->c = NULL;
}

/* CONNECT read and checked, CONNACK rc */
static gboolean hello(Conn *k, guint8 rc, gboolean check_it) {
  GByteArray *b = expect(k, 1, NULL);
  if (check_it) {
    static const guint8 head[] = { 0, 4, 'M', 'Q', 'T', 'T', 4, 0x02, 0, 2, 0, 20 };
    check("broker: CONNECT is MQTT 3.1.1, clean session, keep-alive 2 s, a 20-character client id",
          b && b->len == sizeof(head) + 20 && memcmp(b->data, head, sizeof(head)) == 0 &&
          memcmp(b->data + sizeof(head), "ionospotter-", 12) == 0);
  }
  if (!b) { return FALSE; }
  g_byte_array_unref(b);
  const guint8 ack[] = { 0x20, 2, 0, rc };
  return wr(k->out, ack, 4);
}

/* SUBSCRIBE read and checked, SUBACK rc1 rc2 (a code a filter) */
static gboolean subscribed(Conn *k, guint8 rc1, guint8 rc2, gboolean check_it) {
  guint8 first = 0;
  GByteArray *b = expect(k, 8, &first);
  if (check_it) {
    static const guint8 want[] = { 0, 1, 0, 12, 's', 'h', 'a', 'c', 'k', '/', '+', '/', 't', 'e', 'm', 'p', 0,
                                   0, 10, 'r', 'o', 't', 'a', 't', 'o', 'r', '/', 'a', 'z', 0 };
    check("broker: SUBSCRIBE 0x82, id 1, shack/+/temp and rotator/az at QoS 0, in one",
          first == 0x82 && b && b->len == sizeof(want) && memcmp(b->data, want, sizeof(want)) == 0);
  }
  if (!b) { return FALSE; }
  const guint8 ack[] = { 0x90, 4, b->data[0], b->data[1], rc1, rc2 };
  g_byte_array_unref(b);
  return wr(k->out, ack, 6);
}

static GByteArray *pub(guint8 first, const char *topic, gint id, const char *payload, gsize n) {
  GByteArray *body = g_byte_array_new();
  const guint tl = (guint)strlen(topic);
  const guint8 th[2] = { (guint8)(tl >> 8), (guint8)tl };
  g_byte_array_append(body, th, 2);
  g_byte_array_append(body, (const guint8 *)topic, tl);
  if (id >= 0) {
    const guint8 ih[2] = { (guint8)(id >> 8), (guint8)id };
    g_byte_array_append(body, ih, 2);
  }
  g_byte_array_append(body, (const guint8 *)payload, (guint)n);
  GByteArray *a = g_byte_array_new();
  g_byte_array_append(a, &first, 1);
  guint32 len = body->len;
  do {
    guint8 d = len % 128;
    len /= 128;
    if (len) { d |= 0x80; }
    g_byte_array_append(a, &d, 1);
  } while (len);
  g_byte_array_append(a, body->data, body->len);
  g_byte_array_unref(body);
  return a;
}

static void say(const char *s) { g_async_queue_push(to_main, g_strdup(s)); }
static void wait_go(void) { g_free(g_async_queue_timeout_pop(to_broker, 20 * G_USEC_PER_SEC)); }

/* the end of a connection the client closes: read until it does */
static gboolean until_eof(Conn *k, double secs, guint *pings) {
  const gint64 t0 = g_get_monotonic_time();
  for (;;) {
    guint8 first;
    GByteArray *b = NULL;
    const gboolean got = read_pk(k->in, &first, &b);
    if (b) { g_byte_array_unref(b); }
    if (!got) { break; }
    if ((first >> 4) == 12 && pings) { (*pings)++; }
  }
  return (g_get_monotonic_time() - t0) / 1e6 <= secs;
}

static gpointer broker(gpointer unused) {
  (void)unused;
  Conn k;
  /* 1 */
  if (accept_conn(&k) && hello(&k, 0, TRUE) && subscribed(&k, 0, 0, TRUE)) {
    GByteArray *p = pub(0x31, "shack/attic/temp", -1, " 21.5\n", 6);
    wr(k.out, p->data, p->len);
    g_byte_array_unref(p);
    p = pub(0x31, "rotator/az", -1, "123", 3);
    wr(k.out, p->data, p->len);
    g_byte_array_unref(p);
    say("retained");
    wait_go();
    p = pub(0x32, "shack/attic/temp", 0x1234, "22.0", 4);    /* QoS 1, in two pieces */
    wr(k.out, p->data, 5);
    g_usleep(60000);
    wr(k.out, p->data + 5, p->len - 5);
    g_byte_array_unref(p);
    GByteArray *a = expect(&k, 4, NULL);
    static const guint8 wa[] = { 0x12, 0x34 };
    check("broker: PUBACK for the QoS 1 message, its id", bytes_eq(a, wa, 2));
    if (a) { g_byte_array_unref(a); }
    char *big = g_strnfill(70000, 'x');
    GByteArray *b1 = pub(0x30, "shack/attic/temp", -1, big, 70000), *b2 = pub(0x30, "shack/cellar/temp", -1, "23.0", 4),
               *b3 = pub(0x30, "other/x", -1, "99", 2);
    g_byte_array_append(b1, b2->data, b2->len);
    g_byte_array_append(b1, b3->data, b3->len);
    wr(k.out, b1->data, b1->len);
    g_byte_array_unref(b1);
    g_byte_array_unref(b2);
    g_byte_array_unref(b3);
    g_free(big);
    say("big");
    wait_go();
    const guint before = k.pings;
    const gint64 t0 = g_get_monotonic_time();
    GByteArray *pg = expect(&k, 12, NULL);
    check("broker: a PINGREQ within the keep-alive while quiet",
          (pg && pg->len == 0 && (g_get_monotonic_time() - t0) < 3 * G_USEC_PER_SEC) || k.pings > before);
    if (pg) { g_byte_array_unref(pg); }
    static const guint8 pr[] = { 0xd0, 0 };
    wr(k.out, pr, 2);
  }
  close_conn(&k);
  /* 2: not authorised */
  if (accept_conn(&k) && hello(&k, 5, FALSE)) {
    check("broker: the client closes after a refused CONNACK", until_eof(&k, 3, NULL));
  }
  close_conn(&k);
  say("refused");
  wait_go();
  /* 3: both subscriptions refused */
  if (accept_conn(&k) && hello(&k, 0, FALSE) && subscribed(&k, 0x80, 0x80, FALSE)) {
    check("broker: the client closes after a SUBACK that refused both", until_eof(&k, 3, NULL));
  }
  close_conn(&k);
  say("suback");
  wait_go();
  /* 4: one of them refused: the client stays */
  if (accept_conn(&k) && hello(&k, 0, FALSE) && subscribed(&k, 0, 0x80, FALSE)) {
    GByteArray *p = pub(0x30, "shack/attic/temp", -1, "24.5", 4);
    wr(k.out, p->data, p->len);
    g_byte_array_unref(p);
    say("partial");
    wait_go();
  }
  close_conn(&k);
  /* 5: no answer to the pings */
  if (accept_conn(&k) && hello(&k, 0, FALSE) && subscribed(&k, 0, 0, FALSE)) {
    k.pong = FALSE;
    guint pings = 0;
    const gboolean in_time = until_eof(&k, 6, &pings);
    check("broker: unanswered PINGREQs, then the client gives up within 1.5 × the keep-alive (+ a tick)",
          (pings + k.pings) >= 1 && in_time);
  }
  close_conn(&k);
  say("silent");
  wait_go();
  /* 6: the end */
  if (accept_conn(&k) && hello(&k, 0, FALSE) && subscribed(&k, 0, 0, FALSE)) {
    say("up");
    guint8 first = 0;
    GByteArray *b = expect(&k, 14, &first);
    check("broker: DISCONNECT at the end", b && first == 0xe0 && b->len == 0);
    if (b) { g_byte_array_unref(b); }
  }
  close_conn(&k);
  return NULL;
}

/* the client's JSON holds every one of these within secs */
static gboolean wait_json(SkimHdMqtt *m, gboolean mgr, double secs, const char *a, const char *b, const char *c) {
  const gint64 end = g_get_monotonic_time() + (gint64)(secs * G_USEC_PER_SEC);
  char *j = NULL;
  for (;;) {
    g_free(j);
    j = skim_hd_mqtt_json(m, mgr);
    const gboolean ok = (!a || strstr(j, a)) && (!b || strstr(j, b)) && (!c || strstr(j, c));
    if (ok || g_get_monotonic_time() > end) {
      if (!ok) { printf("       json: %s\n", j); }
      g_free(j);
      return ok;
    }
    g_usleep(20000);
  }
}

static void from_broker(const char *want) {
  char *s = g_async_queue_timeout_pop(to_main, 20 * G_USEC_PER_SEC);
  if (!s || strcmp(s, want) != 0) { printf("       broker said \"%s\", wanted \"%s\"\n", s ? s : "(nothing)", want); }
  g_free(s);
}
static void go(void) { g_async_queue_push(to_broker, g_strdup("go")); }

static void whole(void) {
  printf("against a stand-in broker\n");
  lst = g_socket_listener_new();
  GInetAddress *lo = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
  GSocketAddress *sa = g_inet_socket_address_new(lo, 0), *eff = NULL;
  g_object_unref(lo);
  if (!g_socket_listener_add_address(lst, sa, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL, &eff, NULL)) {
    check("the stand-in listens", FALSE);
    return;
  }
  g_object_unref(sa);
  bport = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(eff));
  g_object_unref(eff);
  to_main = g_async_queue_new_full(g_free);
  to_broker = g_async_queue_new_full(g_free);
  GThread *bt = g_thread_new("broker", broker, NULL);

  char *addr = g_strdup_printf("127.0.0.1:%u", bport);
  const SkimHdMqttConfig mc = { .broker = addr,
                                .v = { { "shack/+/temp", "Shack", "°C" }, { "rotator/az", "Az", "°" } },
                                .keepalive_s = 2, .retry_max_s = 1 };
  SkimHdMqtt *m = skim_hd_mqtt_new(&mc);
  from_broker("retained");
  check("1: the retained values, trimmed; up; the topic each came on",
        wait_json(m, TRUE, 5, "\"value\":\"21.5\"", "\"value\":\"123\"", "\"from\":\"shack/attic/temp\"") &&
        wait_json(m, TRUE, 1, "\"up\":true", "\"from\":\"rotator/az\"", NULL));
  check("1: state subscribed, no error, two messages, each value one",
        wait_json(m, TRUE, 1, "\"state\":\"subscribed\"", "\"error\":null", ",\"msgs\":2,\"values\"") &&
        wait_json(m, TRUE, 1, "\"topic\":\"shack/+/temp\",\"from\":\"shack/attic/temp\",\"msgs\":1,\"refused\":false",
                  "\"topic\":\"rotator/az\",\"from\":\"rotator/az\",\"msgs\":1,\"refused\":false", NULL));
  {
    char *pj = skim_hd_mqtt_json(m, FALSE);
    const char *a = strstr(pj, "\"prefix\":\"Shack\""), *b = strstr(pj, "\"prefix\":\"Az\"");
    check("1: for everyone: up, then each value's prefix, suffix, value, age in the config's order — no broker, "
          "topic or error",
          a && b && a < b && strstr(pj, "\"suffix\":\"°C\"") && strstr(pj, "\"suffix\":\"°\"") &&
          strstr(pj, "\"value\":\"21.5\",\"age_s\":0") && strstr(pj, "\"value\":\"123\",\"age_s\":0") &&
          g_str_has_prefix(pj, "{\"up\":true,\"values\":[") && !strstr(pj, "broker") && !strstr(pj, "topic") &&
          !strstr(pj, "error") && !strstr(pj, "msgs") && !strstr(pj, "127.0.0.1"));
    g_free(pj);
  }
  go();
  from_broker("big");
  check("1: the QoS 1 value, then 70 000 bytes skipped and the one after them read, one of no filter counted "
        "(5 messages)",
        wait_json(m, TRUE, 5, "\"value\":\"23.0\"", ",\"msgs\":5,\"values\"", "\"from\":\"shack/cellar/temp\""));
  {
    char *j = skim_hd_mqtt_json(m, TRUE);
    check("1: … the message of no filter is nobody's value, the other value unchanged",
          !strstr(j, "\"99\"") && !strstr(j, "other/x") && strstr(j, "\"value\":\"123\"") &&
          strstr(j, "\"from\":\"shack/cellar/temp\",\"msgs\":3"));
    g_free(j);
  }
  go();
  from_broker("refused");
  check("2: CONNACK 5 → not authorised, the values kept, up false",
        wait_json(m, TRUE, 5, "not authorised", "\"value\":\"23.0\"", "\"up\":false") &&
        wait_json(m, TRUE, 1, "\"value\":\"123\"", NULL, NULL));
  go();
  from_broker("suback");
  check("3: SUBACK 0x80 for both → both named refused",
        wait_json(m, TRUE, 5, "refused the subscription to shack/+/temp, rotator/az", NULL, NULL));
  go();
  from_broker("partial");
  check("4: SUBACK 0x80 for one: up, that one refused and named, the other's new value",
        wait_json(m, TRUE, 5, "\"up\":true", "\"error\":\"the broker refused the subscription to rotator/az\"",
                  "\"value\":\"24.5\"") &&
        wait_json(m, TRUE, 1, "\"topic\":\"rotator/az\",\"from\":\"rotator/az\",\"msgs\":1,\"refused\":true",
                  "\"topic\":\"shack/+/temp\",\"from\":\"shack/attic/temp\",\"msgs\":4,\"refused\":false", NULL));
  go();
  from_broker("silent");
  check("5: no PINGRESP → the broker went silent", wait_json(m, TRUE, 5, "went silent", NULL, NULL));
  go();
  from_broker("up");
  check("6: subscribed again, the error gone", wait_json(m, TRUE, 5, "\"up\":true", "\"error\":null", NULL));
  {
    char *j = skim_hd_mqtt_json(m, TRUE);
    check("6: … neither filter refused any more", !strstr(j, "\"refused\":true"));
    g_free(j);
  }
  const gint64 t0 = g_get_monotonic_time();
  skim_hd_mqtt_free(m);
  const double took = (g_get_monotonic_time() - t0) / 1e6;
  check("6: the end takes under a second", took < 1.0);
  g_thread_join(bt);

  /* a broker that is not there: the port closed now */
  g_socket_listener_close(lst);
  g_object_unref(lst);
  const SkimHdMqttConfig nc = { .broker = addr, .v = { { NULL, "unused", NULL }, { "a", "Second", NULL } },
                                .keepalive_s = 2, .retry_max_s = 1 };
  m = skim_hd_mqtt_new(&nc);
  check("nobody at the address: no connection, state waiting, no value",
        wait_json(m, TRUE, 5, "no connection", "\"value\":null", "\"up\":false"));
  {
    char *j = skim_hd_mqtt_json(m, FALSE);
    check("the second topic alone: one value, its own words", g_str_has_suffix(j, "\"values\":[{\"prefix\":"
          "\"Second\",\"suffix\":\"\",\"value\":null,\"age_s\":null}]}") && !strstr(j, "unused"));
    g_free(j);
  }
  skim_hd_mqtt_free(m);
  g_free(addr);
  g_async_queue_unref(to_main);
  g_async_queue_unref(to_broker);
}

int main(void) {
  parts();
  whole();
  printf("%d of %d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
