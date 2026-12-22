/* mqtt.h — a value from an MQTT broker in the page's top bar ([mqtt]; Dan,
 * 2026-12-22: "přidej do ionospoteru MQTT klienta - v settings se nastaví IP
 * brokeru, topic a hodnota před (název) a za proměnnou, typicky °C - hodnota
 * se zobrazí v horní liště před telnet").
 *
 * A subscriber only: MQTT 3.1.1 over plain TCP (GIO, no library), clean
 * session, QoS 0, no will, no user name or password, up to TOPICS topic
 * filters on one connection (Dan, the same day: "pridej dalsi topic (at jsou
 * dva)") — a value each, its own words around it; + and # allowed: the
 * newest message of any topic a filter matches is its value. It never
 * publishes. Its own thread (skim-mqtt): connect, CONNECT, SUBSCRIBE,
 * then PUBLISHes in, PINGREQ every 30 s of quiet (keep-alive 60 s); a broker
 * that goes, refuses or stays silent is tried again after 2, 4 … 60 s.
 *
 * The value is the payload as text: UTF-8 (invalid bytes replaced), control
 * characters as spaces, spaces folded, at most VALUE_MAX characters (a longer
 * one cut with "…"); an empty payload (a retained message cleared) = no value.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>
#include <string.h>

G_BEGIN_DECLS

#define SKIM_HD_MQTT_PORT       1883
#define SKIM_HD_MQTT_TOPICS     2       /* values shown, a topic filter each  */
#define SKIM_HD_MQTT_VALUE_MAX  32      /* characters of a value shown        */
#define SKIM_HD_MQTT_KEEPALIVE  60      /* s: what CONNECT asks the broker    */
#define SKIM_HD_MQTT_PACKET_MAX (64 * 1024)   /* a bigger packet is skipped  */

typedef struct _SkimHdMqtt SkimHdMqtt;

typedef struct {
  const char *topic;    /* the topic filter subscribed to; NULL/"" = unused  */
  const char *prefix;   /* the page's words before the value ("" none)       */
  const char *suffix;   /* … after it ("°C")                                 */
} SkimHdMqttValueConfig;

typedef struct {
  const char *broker;   /* host, host:port or [v6]:port; 1883 when none     */
  SkimHdMqttValueConfig v[SKIM_HD_MQTT_TOPICS];   /* in the header's order */
  guint       keepalive_s;   /* 0 = SKIM_HD_MQTT_KEEPALIVE (the gate: less)  */
  guint       retry_max_s;   /* 0 = 60                                       */
} SkimHdMqttConfig;

/* Starts its thread at once (copies the config). */
SkimHdMqtt *skim_hd_mqtt_new(const SkimHdMqttConfig *c);
/* Ends the thread (a DISCONNECT where the link is up), frees. */
void        skim_hd_mqtt_free(SkimHdMqtt *m);

/* status.json "mqtt": for everyone {"up" (subscribed now), "values": [a
 * used topic each, in the config's order: {"prefix", "suffix", "value" (null
 * none), "age_s" (s since it came; null none)}]}; for the manager also
 * "broker", "state" (connecting|subscribed|waiting), "error" (the last one,
 * null none), "since" (unix s the state began), "msgs" (messages since the
 * start) and in each value "topic", "from" (the topic its value came on),
 * "msgs" (its own), "refused" (the broker refused that filter). */
char       *skim_hd_mqtt_json(SkimHdMqtt *m, gboolean manager);

/* The parts, for the gate. */
/* A topic filter MQTT allows: 1–200 characters of UTF-8 ≥ U+0020, "+" a
 * whole level, "#" only as the last level; NULL = fine, else why not.
 * Here, not in mqtt.c: config.c checks [mqtt] topic with it, and config.c
 * goes into many a gate that has no MQTT. */
static inline const char *skim_hd_mqtt_topic_bad(const char *t) {
  if (!t || !*t) { return "empty"; }
  if (!g_utf8_validate(t, -1, NULL)) { return "not UTF-8"; }
  if (g_utf8_strlen(t, -1) > 200) { return "longer than 200 characters"; }
  for (const guchar *x = (const guchar *)t; *x; x++) {
    if (*x < 0x20 || *x == 0x7f) { return "a control character in it"; }
  }
  const char *why = NULL;
  for (const char *lv = t; !why; ) {                 /* level by level */
    const char *end = strchr(lv, '/');
    const gsize n = end ? (gsize)(end - lv) : strlen(lv);
    if (memchr(lv, '#', n) && (n != 1 || end)) {
      why = "# stands alone, as the last level only (a/b/#)";
    } else if (memchr(lv, '+', n) && n != 1) {
      why = "+ stands for a whole level only (a/+/c)";
    }
    if (!end) { break; }
    lv = end + 1;
  }
  return why;
}

/* Does the topic name match the filter (MQTT 3.1.1 4.7: "+" one level, "#"
 * the rest — a/# matches a too —, a name starting with "$" matched by no
 * filter that starts with a wildcard)? */
gboolean    skim_hd_mqtt_topic_match(const char *filter, const char *name);
/* A payload as the value shown (newly allocated; NULL = none). */
char       *skim_hd_mqtt_value_text(const guint8 *p, gsize n);
/* The packets it sends. */
GByteArray *skim_hd_mqtt_connect_packet(const char *client_id, guint keepalive_s);
GByteArray *skim_hd_mqtt_subscribe_packet(guint16 id, const char *const *topics, guint n);
/* The remaining length's bytes from b (n available): 1 when whole, with
 * *len and *hdr (1 + its bytes); 0 = more needed; -1 = malformed. */
int         skim_hd_mqtt_remaining(const guint8 *b, gsize n, guint32 *len, guint *hdr);

G_END_DECLS
