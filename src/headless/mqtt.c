/* mqtt.c — a value from an MQTT broker for the page's top bar (mqtt.h).
 *
 * MQTT 3.1.1 (OASIS, 2014), the subscriber's part: CONNECT (clean session,
 * no will, no credentials) → CONNACK; SUBSCRIBE (one filter, QoS 0) →
 * SUBACK; then PUBLISH in, PINGREQ/PINGRESP while quiet, DISCONNECT at the
 * end. A broker may still send QoS 1 or 2 (it must not above the granted 0,
 * some do): PUBACK, or PUBREC then PUBCOMP to its PUBREL, so it never waits
 * on us. Blocking GIO on its own thread: the reads time out every `tick`
 * seconds so the keep-alive is kept without a second thread; a stop cancels
 * whatever waits.
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "headless/mqtt.h"

#include "headless/json.h"

#include <gio/gio.h>
#include <string.h>

#define CONNECT_S 10        /* s for the TCP connect, CONNACK, SUBACK          */

struct _SkimHdMqtt {
  char         *broker, *topic, *prefix, *suffix;
  guint         keepalive, retry_max;
  GThread      *th;
  GCancellable *cancel;
  GMutex        mu;
  GCond         cond;
  /* under mu */
  gboolean      stop;
  char         *value, *from;      /* the newest value, its topic; NULL none */
  gint64        value_us;          /* when it came (monotonic)               */
  gboolean      up;                /* subscribed now                          */
  const char   *state;             /* connecting | subscribed | waiting       */
  char         *error;             /* the last one; NULL none                 */
  gint64        since;             /* unix s the state began                  */
  guint64       msgs;
};

/* ---- the packets ------------------------------------------------------------- */

static void put_len(GByteArray *a, guint32 n) {
  do {
    guint8 d = n % 128;
    n /= 128;
    if (n) { d |= 0x80; }
    g_byte_array_append(a, &d, 1);
  } while (n);
}

static void put_u16(GByteArray *a, guint v) {
  const guint8 b[2] = { (guint8)(v >> 8), (guint8)(v & 0xff) };
  g_byte_array_append(a, b, 2);
}

static void put_str(GByteArray *a, const char *s) {
  const gsize n = MIN(strlen(s), 0xffff);
  put_u16(a, (guint)n);
  g_byte_array_append(a, (const guint8 *)s, (guint)n);
}

/* the fixed header in front of a body */
static GByteArray *packet(guint8 first, GByteArray *body) {
  GByteArray *a = g_byte_array_sized_new(body->len + 5);
  g_byte_array_append(a, &first, 1);
  put_len(a, body->len);
  g_byte_array_append(a, body->data, body->len);
  g_byte_array_unref(body);
  return a;
}

GByteArray *skim_hd_mqtt_connect_packet(const char *client_id, guint keepalive_s) {
  GByteArray *b = g_byte_array_new();
  put_str(b, "MQTT");
  const guint8 level_flags[2] = { 4, 0x02 };      /* 3.1.1; clean session only  */
  g_byte_array_append(b, level_flags, 2);
  put_u16(b, MIN(keepalive_s, 0xffff));
  put_str(b, client_id);
  return packet(0x10, b);
}

GByteArray *skim_hd_mqtt_subscribe_packet(guint16 id, const char *topic) {
  GByteArray *b = g_byte_array_new();
  put_u16(b, id);
  put_str(b, topic);
  const guint8 qos = 0;
  g_byte_array_append(b, &qos, 1);
  return packet(0x82, b);
}

int skim_hd_mqtt_remaining(const guint8 *b, gsize n, guint32 *len, guint *hdr) {
  guint32 v = 0, mul = 1;
  for (guint i = 1; i <= 4; i++) {
    if (i >= n) { return 0; }
    v += (guint32)(b[i] & 0x7f) * mul;
    if (!(b[i] & 0x80)) {
      *len = v;
      *hdr = i + 1;
      return 1;
    }
    mul *= 128;
  }
  return -1;
}

/* ---- what is shown ----------------------------------------------------------- */

char *skim_hd_mqtt_value_text(const guint8 *p, gsize n) {
  if (!p || !n) { return NULL; }
  const gsize take = MIN(n, 512);               /* far more than is ever shown */
  char *raw = g_malloc(take + 1);
  for (gsize i = 0; i < take; i++) { raw[i] = p[i] ? (char)p[i] : ' '; }
  raw[take] = '\0';
  char *v = g_utf8_make_valid(raw, (gssize)take);
  g_free(raw);
  GString *o = g_string_new(NULL);
  gboolean gap = FALSE;
  for (const char *x = v; *x; x = g_utf8_next_char(x)) {
    const gunichar c = g_utf8_get_char(x);
    if (c < 0x20 || (c >= 0x7f && c < 0xa0) || g_unichar_isspace(c)) {
      gap = TRUE;
      continue;
    }
    if (g_unichar_type(c) == G_UNICODE_FORMAT) { continue; }    /* bidi, zero width */
    if (gap && o->len) { g_string_append_c(o, ' '); }
    gap = FALSE;
    g_string_append_unichar(o, c);
  }
  g_free(v);
  if (g_utf8_strlen(o->str, -1) > SKIM_HD_MQTT_VALUE_MAX) {
    const char *cut = g_utf8_offset_to_pointer(o->str, SKIM_HD_MQTT_VALUE_MAX - 1);
    g_string_truncate(o, (gsize)(cut - o->str));
    while (o->len && o->str[o->len - 1] == ' ') { g_string_truncate(o, o->len - 1); }
    g_string_append(o, "…");
  }
  if (!o->len) {
    g_string_free(o, TRUE);
    return NULL;
  }
  return g_string_free(o, FALSE);
}

/* ---- the state ---------------------------------------------------------------- */

static gboolean stopped(SkimHdMqtt *m) {
  g_mutex_lock(&m->mu);
  const gboolean s = m->stop;
  g_mutex_unlock(&m->mu);
  return s;
}

static void set_state(SkimHdMqtt *m, const char *state, gboolean up) {
  g_mutex_lock(&m->mu);
  if (m->state != state) { m->since = g_get_real_time() / G_USEC_PER_SEC; }
  m->state = state;
  m->up = up;
  if (up) { g_clear_pointer(&m->error, g_free); }
  g_mutex_unlock(&m->mu);
}

/* A failure: kept for the manager, said in the log when it is new. */
static void fail(SkimHdMqtt *m, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void fail(SkimHdMqtt *m, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char *e = g_strdup_vprintf(fmt, ap);
  va_end(ap);
  g_mutex_lock(&m->mu);
  const gboolean is_new = !m->error || strcmp(m->error, e) != 0;
  const gboolean stop = m->stop;
  g_free(m->error);
  m->error = e;
  m->up = FALSE;
  g_mutex_unlock(&m->mu);
  if (is_new && !stop) { g_warning("mqtt: %s — %s (tried again in a while)", m->broker, e); }
}

static void take_value(SkimHdMqtt *m, const char *topic, const guint8 *p, gsize n) {
  char *v = skim_hd_mqtt_value_text(p, n);
  g_mutex_lock(&m->mu);
  g_free(m->value);
  m->value = v;
  g_free(m->from);
  m->from = g_strdup(topic);
  m->value_us = g_get_monotonic_time();
  m->msgs++;
  g_mutex_unlock(&m->mu);
}

/* ---- the link ------------------------------------------------------------------ */

static gboolean send_all(GOutputStream *out, const guint8 *b, gsize n, GCancellable *c, GError **err) {
  return g_output_stream_write_all(out, b, n, NULL, c, err);
}

static gboolean send_arr(GOutputStream *out, GByteArray *a, GCancellable *c, GError **err) {
  const gboolean ok = send_all(out, a->data, a->len, c, err);
  g_byte_array_unref(a);
  return ok;
}

static const char *connack_why(guint rc) {
  switch (rc) {
  case 1: return "it does not speak MQTT 3.1.1";
  case 2: return "it refused the client id";
  case 3: return "the broker is unavailable";
  case 4: return "it wants a user name and password (IonoSpotter sends none)";
  case 5: return "not authorised (the broker wants a user name and password, or refuses this client)";
  default: return "it refused the connection";
  }
}

/* One connection, until it fails or a stop: TRUE when it got as far as
 * the SUBACK (the retry starts short again). */
static gboolean session(SkimHdMqtt *m) {
  GError *err = NULL;
  GSocketClient *cl = g_socket_client_new();
  g_socket_client_set_timeout(cl, CONNECT_S);
  GSocketConnection *conn = g_socket_client_connect_to_host(cl, m->broker, SKIM_HD_MQTT_PORT, m->cancel, &err);
  g_object_unref(cl);
  if (!conn) {
    if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { fail(m, "no connection: %s", err->message); }
    g_error_free(err);
    return FALSE;
  }
  const guint tick = MAX(1, MIN(5, m->keepalive / 4));
  g_socket_set_timeout(g_socket_connection_get_socket(conn), tick);
  GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(conn));
  GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(conn));

  char id[24];
  g_snprintf(id, sizeof(id), "ionospotter-%08x", g_random_int());
  gint64 now = g_get_monotonic_time(), t0 = now, last_tx = now, last_rx = now, t_sub = 0;
  gboolean acked = FALSE, subscribed = FALSE, alive = TRUE;
  if (!send_arr(out, skim_hd_mqtt_connect_packet(id, m->keepalive), m->cancel, &err)) {
    alive = FALSE;
  }
  GByteArray *acc = g_byte_array_new();
  guint32 skip = 0;                   /* bytes left of a packet too big to keep */
  guint8 buf[4096];
  while (alive) {
    const gssize r = g_input_stream_read(in, buf, sizeof(buf), m->cancel, &err);
    now = g_get_monotonic_time();
    if (r < 0 && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
      g_clear_error(&err);
    } else if (r < 0) {
      break;
    } else if (r == 0) {
      fail(m, subscribed ? "the broker closed the connection" : "the broker closed the connection before it "
           "took the subscription");
      alive = FALSE;
      break;
    } else {
      last_rx = now;
      gsize off = 0;
      if (skip) {
        const gsize s = MIN((gsize)skip, (gsize)r);
        skip -= (guint32)s;
        off = s;
      }
      g_byte_array_append(acc, buf + off, (guint)((gsize)r - off));
    }
    /* every whole packet in acc */
    while (alive && acc->len >= 2) {
      guint32 len = 0;
      guint hdr = 0;
      const int got = skim_hd_mqtt_remaining(acc->data, acc->len, &len, &hdr);
      if (got < 0) {
        fail(m, "a malformed packet from the broker");
        alive = FALSE;
        break;
      }
      if (got == 0) { break; }
      if (len > SKIM_HD_MQTT_PACKET_MAX) {      /* not kept: skipped as it comes */
        const gsize have = acc->len - hdr;
        if (have >= len) {
          g_byte_array_remove_range(acc, 0, hdr + len);
        } else {
          skip = len - (guint32)have;
          g_byte_array_set_size(acc, 0);
        }
        continue;
      }
      if (acc->len < hdr + len) { break; }
      const guint8 first = acc->data[0], *p = acc->data + hdr;
      switch (first >> 4) {
      case 2:                                   /* CONNACK */
        if (len < 2 || p[1] != 0) {
          fail(m, "%s", len < 2 ? "a short CONNACK" : connack_why(p[1]));
          alive = FALSE;
        } else if (!acked) {
          acked = TRUE;
          t_sub = now;
          alive = send_arr(out, skim_hd_mqtt_subscribe_packet(1, m->topic), m->cancel, &err);
          last_tx = now;
        }
        break;
      case 9:                                   /* SUBACK */
        if (len < 3 || p[len - 1] == 0x80) {
          fail(m, "the broker refused the subscription to %s", m->topic);
          alive = FALSE;
        } else if (!subscribed) {
          subscribed = TRUE;
          set_state(m, "subscribed", TRUE);
          g_message("mqtt: subscribed to %s at %s", m->topic, m->broker);
        }
        break;
      case 3: {                                 /* PUBLISH */
        const guint qos = (first >> 1) & 3;
        if (len < 2) { break; }
        const guint tl = ((guint)p[0] << 8) | p[1];
        const guint at = 2 + tl + (qos ? 2 : 0);
        if (at > len || qos == 3) { break; }
        char *topic = g_strndup((const char *)p + 2, tl);
        take_value(m, topic, p + at, len - at);
        g_free(topic);
        if (qos) {                              /* PUBACK, or PUBREC (QoS 2) */
          const guint8 a[4] = { qos == 1 ? 0x40 : 0x50, 2, p[2 + tl], p[3 + tl] };
          alive = send_all(out, a, 4, m->cancel, &err);
          last_tx = now;
        }
        break;
      }
      case 6:                                   /* PUBREL → PUBCOMP */
        if (len >= 2) {
          const guint8 a[4] = { 0x70, 2, p[0], p[1] };
          alive = send_all(out, a, 4, m->cancel, &err);
          last_tx = now;
        }
        break;
      default:                                  /* PINGRESP, anything else */
        break;
      }
      g_byte_array_remove_range(acc, 0, hdr + len);
    }
    if (!alive) { break; }
    /* the clock: an answer that never came, the keep-alive both ways */
    if (!acked && now - t0 > CONNECT_S * G_USEC_PER_SEC) {
      fail(m, "no answer to CONNECT in %d s (is it an MQTT broker?)", CONNECT_S);
      alive = FALSE;
    } else if (acked && !subscribed && now - t_sub > CONNECT_S * G_USEC_PER_SEC) {
      fail(m, "no answer to SUBSCRIBE in %d s", CONNECT_S);
      alive = FALSE;
    } else if (now - last_rx > (gint64)m->keepalive * 3 / 2 * G_USEC_PER_SEC) {
      fail(m, "the broker went silent (no answer to a ping)");
      alive = FALSE;
    } else if (now - last_tx >= (gint64)m->keepalive * G_USEC_PER_SEC / 2) {
      const guint8 ping[2] = { 0xc0, 0 };
      alive = send_all(out, ping, 2, m->cancel, &err);
      last_tx = now;
    }
  }
  if (err) {
    if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { fail(m, "%s", err->message); }
    g_clear_error(&err);
  }
  if (stopped(m) && acked) {                    /* a clean goodbye, if it can */
    const guint8 bye[2] = { 0xe0, 0 };
    send_all(out, bye, 2, NULL, NULL);
  }
  g_byte_array_unref(acc);
  g_io_stream_close(G_IO_STREAM(conn), NULL, NULL);
  g_object_unref(conn);
  return subscribed;
}

static gpointer run(gpointer user) {
  SkimHdMqtt *m = user;
  const guint first = MIN(2, m->retry_max);
  guint wait = first;
  while (!stopped(m)) {
    set_state(m, "connecting", FALSE);
    if (session(m)) { wait = first; }
    if (stopped(m)) { break; }
    set_state(m, "waiting", FALSE);
    g_mutex_lock(&m->mu);
    const gint64 end = g_get_monotonic_time() + (gint64)wait * G_USEC_PER_SEC;
    while (!m->stop && g_cond_wait_until(&m->cond, &m->mu, end)) { }
    g_mutex_unlock(&m->mu);
    wait = MIN(wait * 2, m->retry_max);
  }
  return NULL;
}

/* ---- the object ---------------------------------------------------------------- */

SkimHdMqtt *skim_hd_mqtt_new(const SkimHdMqttConfig *c) {
  SkimHdMqtt *m = g_new0(SkimHdMqtt, 1);
  m->broker = g_strdup(c->broker ? c->broker : "");
  m->topic = g_strdup(c->topic ? c->topic : "");
  m->prefix = g_strdup(c->prefix ? c->prefix : "");
  m->suffix = g_strdup(c->suffix ? c->suffix : "");
  m->keepalive = c->keepalive_s ? c->keepalive_s : SKIM_HD_MQTT_KEEPALIVE;
  m->retry_max = c->retry_max_s ? c->retry_max_s : 60;
  m->cancel = g_cancellable_new();
  g_mutex_init(&m->mu);
  g_cond_init(&m->cond);
  m->state = "connecting";
  m->since = g_get_real_time() / G_USEC_PER_SEC;
  m->th = g_thread_new("skim-mqtt", run, m);
  return m;
}

void skim_hd_mqtt_free(SkimHdMqtt *m) {
  if (!m) { return; }
  g_mutex_lock(&m->mu);
  m->stop = TRUE;
  g_cond_signal(&m->cond);
  g_mutex_unlock(&m->mu);
  g_cancellable_cancel(m->cancel);
  g_thread_join(m->th);
  g_object_unref(m->cancel);
  g_mutex_clear(&m->mu);
  g_cond_clear(&m->cond);
  g_free(m->broker);
  g_free(m->topic);
  g_free(m->prefix);
  g_free(m->suffix);
  g_free(m->value);
  g_free(m->from);
  g_free(m->error);
  g_free(m);
}

static void jstr(GString *o, const char *key, const char *v) {
  g_string_append_printf(o, ",\"%s\":", key);
  if (!v) {
    g_string_append(o, "null");
    return;
  }
  g_string_append_c(o, '"');
  skim_json_append(o, v);
  g_string_append_c(o, '"');
}

char *skim_hd_mqtt_json(SkimHdMqtt *m, gboolean manager) {
  GString *o = g_string_new("{\"prefix\":\"");
  g_mutex_lock(&m->mu);
  skim_json_append(o, m->prefix);
  g_string_append_c(o, '"');
  jstr(o, "suffix", m->suffix);
  jstr(o, "value", m->value);
  if (m->value) {
    g_string_append_printf(o, ",\"age_s\":%" G_GINT64_FORMAT,
                           (g_get_monotonic_time() - m->value_us) / G_USEC_PER_SEC);
  } else {
    g_string_append(o, ",\"age_s\":null");
  }
  g_string_append_printf(o, ",\"up\":%s", m->up ? "true" : "false");
  if (manager) {
    jstr(o, "broker", m->broker);
    jstr(o, "topic", m->topic);
    jstr(o, "state", m->state);
    jstr(o, "error", m->error);
    jstr(o, "from", m->from);
    g_string_append_printf(o, ",\"since\":%" G_GINT64_FORMAT ",\"msgs\":%" G_GUINT64_FORMAT, m->since, m->msgs);
  }
  g_mutex_unlock(&m->mu);
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}
