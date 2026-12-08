/* uplink.c — see uplink.h. Part of IonoSpotter. GPL-3.0-or-later. */
#include "uplink.h"

#include "json.h"

#include <libsoup/soup.h>
#include <math.h>
#include <string.h>

#define ERR g_quark_from_static_string("skim-uplink")

enum { P_IDLE, P_CONNECTING, P_CHALLENGE, P_WELCOME, P_UP };

struct _SkimUplink {
  char *url, *host, *call, *loc, *version, *build, *name;
  gboolean wf;
  guint retry_s;
  SkimUpKey *key;
  char *pk_b64, *fp;
  char sess[24];

  GMutex lock;                       /* below: any thread                   */
  GQueue q;                          /* SkimUpSpot*, oldest first, unacked  */
  guint64 next_s, acked, sent, dropped;
  char *state_msg;                   /* the newest state message            */
  gboolean state_new;
  char status[24], why[64], server[64];
  gint64 since;

  /* the thread's own */
  GThread *th;
  GMainContext *ctx;
  GMainLoop *loop;
  SoupSession *ses;
  SoupWebsocketConnection *ws;
  GCancellable *cancel;
  int phase;
  guint64 sent_upto;
  guint backoff;
  gint64 state_at;
  GSource *retry;
  gboolean stopping;
};

static void set_status(SkimUplink *u, const char *st, const char *why) {
  g_mutex_lock(&u->lock);
  if (strcmp(u->status, st) != 0) { u->since = g_get_real_time() / G_USEC_PER_SEC; }
  g_strlcpy(u->status, st, sizeof(u->status));
  g_strlcpy(u->why, why ? why : "", sizeof(u->why));
  g_mutex_unlock(&u->lock);
}

static void do_connect(SkimUplink *u);

static gboolean retry_fire(gpointer data) {
  SkimUplink *u = data;
  g_clear_pointer(&u->retry, g_source_unref);
  do_connect(u);
  return G_SOURCE_REMOVE;
}

static void schedule(SkimUplink *u, guint secs) {
  if (u->stopping) { return; }
  if (u->retry) {
    g_source_destroy(u->retry);
    g_clear_pointer(&u->retry, g_source_unref);
  }
  u->retry = g_timeout_source_new_seconds(secs);
  g_source_set_callback(u->retry, retry_fire, u, NULL);
  g_source_attach(u->retry, u->ctx);
}

static void drop_ws(SkimUplink *u) {
  if (!u->ws) { return; }
  g_signal_handlers_disconnect_by_data(u->ws, u);
  if (soup_websocket_connection_get_state(u->ws) == SOUP_WEBSOCKET_STATE_OPEN) {
    soup_websocket_connection_close(u->ws, SOUP_WEBSOCKET_CLOSE_NORMAL, NULL);
  }
  g_clear_object(&u->ws);
  u->phase = P_IDLE;
}

static void lost(SkimUplink *u, const char *why) {
  drop_ws(u);
  if (u->stopping) { return; }
  char st[24];
  g_snprintf(st, sizeof(st), "retrying");
  set_status(u, st, why);
  schedule(u, u->backoff);
  u->backoff = MIN(u->backoff * 2, 60u);
}

static void send_text(SkimUplink *u, const char *t) {
  if (u->ws && soup_websocket_connection_get_state(u->ws) == SOUP_WEBSOCKET_STATE_OPEN) {
    soup_websocket_connection_send_text(u->ws, t);
  }
}

/* What waits past sent_upto, at most n a round. */
static void flush(SkimUplink *u, guint n) {
  if (u->phase != P_UP) { return; }
  GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
  g_mutex_lock(&u->lock);
  for (GList *l = u->q.head; l && out->len < n; l = l->next) {
    SkimUpSpot *s = l->data;
    if (s->s <= u->sent_upto) { continue; }
    g_ptr_array_add(out, skim_up_spot_json(s));
    u->sent_upto = s->s;
  }
  u->sent += out->len;
  char *st = NULL;
  const gint64 now = g_get_monotonic_time();
  if (u->state_msg && (u->state_new || now - u->state_at >= 60 * G_USEC_PER_SEC)) {
    st = g_strdup(u->state_msg);
    u->state_new = FALSE;
    u->state_at = now;
  }
  g_mutex_unlock(&u->lock);
  if (st) { send_text(u, st); }
  for (guint i = 0; i < out->len; i++) { send_text(u, out->pdata[i]); }
  g_free(st);
  g_ptr_array_free(out, TRUE);
}

static gboolean tick(gpointer data) {
  flush(data, 500);
  return G_SOURCE_CONTINUE;
}

/* Spots up to s are the server's: forgotten. */
static void acked_to(SkimUplink *u, guint64 s) {
  g_mutex_lock(&u->lock);
  while (u->q.head && ((SkimUpSpot *)u->q.head->data)->s <= s) { g_free(g_queue_pop_head(&u->q)); }
  if (s > u->acked) { u->acked = s; }
  g_mutex_unlock(&u->lock);
}

static void on_message(SoupWebsocketConnection *ws, gint type, GBytes *msg, gpointer data) {
  SkimUplink *u = data;
  (void)ws;
  if (type != SOUP_WEBSOCKET_DATA_TEXT) { return; }      /* the relay: phase 5 */
  gsize len = 0;
  const char *m = g_bytes_get_data(msg, &len);
  char t[24];
  if (!skim_up_type(m, len, t, sizeof(t))) { return; }
  if (u->phase == P_CHALLENGE && strcmp(t, "challenge") == 0) {
    SkimUpChallenge c;
    if (!skim_up_challenge_parse(m, len, &c) || c.proto != SKIM_UP_PROTO) {
      lost(u, "the server speaks another protocol");
      return;
    }
    g_mutex_lock(&u->lock);
    g_strlcpy(u->server, c.server, sizeof(u->server));
    g_mutex_unlock(&u->lock);
    char *txt = skim_up_signed_text(c.nonce, u->call, u->version, u->build, u->sess, u->host);
    guint8 sig[64];
    const gboolean ok = skim_up_key_sign(u->key, txt, strlen(txt), sig);
    g_free(txt);
    if (!ok) {
      lost(u, "could not sign");
      return;
    }
    SkimUpHello h = { .proto = SKIM_UP_PROTO, .wf = u->wf };
    g_strlcpy(h.call, u->call, sizeof(h.call));
    g_strlcpy(h.version, u->version, sizeof(h.version));
    g_strlcpy(h.build, u->build, sizeof(h.build));
    g_strlcpy(h.loc, u->loc, 5);
    g_strlcpy(h.sess, u->sess, sizeof(h.sess));
    g_strlcpy(h.pk, u->pk_b64, sizeof(h.pk));
    char *s64 = g_base64_encode(sig, 64);
    g_strlcpy(h.sig, s64, sizeof(h.sig));
    g_free(s64);
    g_strlcpy(h.name, u->name, 41);
    char *j = skim_up_hello_json(&h);
    send_text(u, j);
    g_free(j);
    u->phase = P_WELCOME;
  } else if (u->phase == P_WELCOME && strcmp(t, "welcome") == 0) {
    guint64 ack = 0;
    skim_up_u64_field(m, len, "ack", &ack);
    acked_to(u, ack);
    u->sent_upto = ack;
    u->phase = P_UP;
    u->backoff = u->retry_s;
    g_mutex_lock(&u->lock);
    u->state_new = TRUE;                 /* the state at once, then a minute */
    g_mutex_unlock(&u->lock);
    set_status(u, "connected", NULL);
    flush(u, 500);
  } else if (strcmp(t, "refused") == 0) {
    char why[24] = "", text[96] = "";
    skim_up_str_field(m, len, "why", why, sizeof(why));
    skim_up_str_field(m, len, "text", text, sizeof(text));
    g_warning("server: %s refused this IonoSpotter (%s)%s%s", u->host, why, text[0] ? ": " : "", text);
    drop_ws(u);
    char st[64];
    g_snprintf(st, sizeof(st), "%s%s%s", why, text[0] ? " — " : "", text);
    set_status(u, "refused", st);
    schedule(u, strcmp(why, "full") == 0 || strcmp(why, "later") == 0 ? 60 : 3600);
  } else if (u->phase == P_UP && strcmp(t, "ack") == 0) {
    guint64 s = 0;
    if (skim_up_u64_field(m, len, "s", &s)) { acked_to(u, s); }
  }
}

static void on_closed(SoupWebsocketConnection *ws, gpointer data) {
  SkimUplink *u = data;
  (void)ws;
  if (u->phase == P_IDLE) { return; }
  lost(u, "the connection dropped");
}

static void on_connected(GObject *src, GAsyncResult *res, gpointer data) {
  SkimUplink *u = data;
  GError *e = NULL;
  SoupWebsocketConnection *ws = soup_session_websocket_connect_finish(SOUP_SESSION(src), res, &e);
  if (!ws) {
    if (!g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { lost(u, e ? e->message : "no connection"); }
    g_clear_error(&e);
    return;
  }
  u->ws = ws;
  soup_websocket_connection_set_max_incoming_payload_size(ws, 1 << 20);
  soup_websocket_connection_set_keepalive_interval(ws, 30);
  g_signal_connect(ws, "message", G_CALLBACK(on_message), u);
  g_signal_connect(ws, "closed", G_CALLBACK(on_closed), u);
  u->phase = P_CHALLENGE;
}

static void do_connect(SkimUplink *u) {
  if (u->stopping) { return; }
  drop_ws(u);
  SoupMessage *msg = soup_message_new("GET", u->url);
  if (!msg) {
    set_status(u, "refused", "not a ws:// or wss:// address");
    return;
  }
  set_status(u, "connecting", NULL);
  u->phase = P_CONNECTING;
  char *protos[] = { (char *)SKIM_UP_SUBPROTO, NULL };
  soup_session_websocket_connect_async(u->ses, msg, NULL, protos, G_PRIORITY_DEFAULT, u->cancel,
                                       on_connected, u);
  g_object_unref(msg);
}

static gboolean quit_loop(gpointer data) {
  SkimUplink *u = data;
  u->stopping = TRUE;
  g_cancellable_cancel(u->cancel);
  drop_ws(u);
  if (u->retry) {
    g_source_destroy(u->retry);
    g_clear_pointer(&u->retry, g_source_unref);
  }
  g_main_loop_quit(u->loop);
  return G_SOURCE_REMOVE;
}

static gpointer thread_main(gpointer data) {
  SkimUplink *u = data;
  g_main_context_push_thread_default(u->ctx);
  char *ua = g_strdup_printf("ionospotter/%s%s", u->version, u->build);
  u->ses = soup_session_new_with_options("user-agent", ua, "timeout", 30, NULL);
  g_free(ua);
  GSource *t = g_timeout_source_new(250);
  g_source_set_callback(t, tick, u, NULL);
  g_source_attach(t, u->ctx);
  do_connect(u);
  g_main_loop_run(u->loop);
  g_source_destroy(t);
  g_source_unref(t);
  g_clear_object(&u->ses);
  /* what the session left pending, finished before the context goes */
  while (g_main_context_iteration(u->ctx, FALSE)) {}
  g_main_context_pop_thread_default(u->ctx);
  return NULL;
}

SkimUplink *skim_uplink_new(const SkimUplinkConfig *cfg, GError **error) {
  if (!cfg->call || !cfg->call[0]) {
    g_set_error(error, ERR, 1, "[server] needs [feed] call: it is the station's name on the server");
    return NULL;
  }
  GUri *uri = cfg->url ? g_uri_parse(cfg->url, G_URI_FLAGS_NONE, NULL) : NULL;
  const char *sch = uri ? g_uri_get_scheme(uri) : NULL;
  if (!uri || !sch || (g_ascii_strcasecmp(sch, "wss") != 0 && g_ascii_strcasecmp(sch, "ws") != 0) ||
      !g_uri_get_host(uri) || !g_uri_get_host(uri)[0]) {
    if (uri) { g_uri_unref(uri); }
    g_set_error(error, ERR, 2, "[server] url must be wss://host/up");
    return NULL;
  }
  SkimUpKey *key = skim_up_key_load(cfg->key_path, error);
  if (!key) {
    g_uri_unref(uri);
    return NULL;
  }
  SkimUplink *u = g_new0(SkimUplink, 1);
  u->url = g_strdup(cfg->url);
  u->host = g_ascii_strdown(g_uri_get_host(uri), -1);
  g_uri_unref(uri);
  u->call = g_ascii_strup(cfg->call, -1);
  u->loc = g_strndup(cfg->locator ? cfg->locator : "", 4);
  u->version = g_strdup(cfg->version ? cfg->version : "");
  u->build = g_strdup(cfg->build ? cfg->build : "");
  u->name = g_strdup(cfg->name ? cfg->name : "");
  u->wf = cfg->waterfall;
  u->retry_s = cfg->retry_s ? cfg->retry_s : 5;
  u->backoff = u->retry_s;
  u->key = key;
  u->pk_b64 = skim_up_key_pk_b64(key);
  u->fp = skim_up_key_fingerprint(skim_up_key_pk(key));
  guint8 rnd[12];
  for (guint i = 0; i < sizeof(rnd); i++) { rnd[i] = (guint8)g_random_int_range(0, 256); }
  char *s = g_base64_encode(rnd, sizeof(rnd));
  g_strlcpy(u->sess, s, sizeof(u->sess));
  g_free(s);
  g_mutex_init(&u->lock);
  g_queue_init(&u->q);
  u->next_s = 1;
  g_strlcpy(u->status, "connecting", sizeof(u->status));
  u->since = g_get_real_time() / G_USEC_PER_SEC;
  u->ctx = g_main_context_new();
  u->loop = g_main_loop_new(u->ctx, FALSE);
  u->cancel = g_cancellable_new();
  u->th = g_thread_new("skim-uplink", thread_main, u);
  return u;
}

void skim_uplink_free(SkimUplink *u) {
  if (!u) { return; }
  g_main_context_invoke(u->ctx, quit_loop, u);
  g_thread_join(u->th);
  g_main_loop_unref(u->loop);
  g_main_context_unref(u->ctx);
  g_object_unref(u->cancel);
  g_queue_clear_full(&u->q, g_free);
  g_mutex_clear(&u->lock);
  skim_up_key_free(u->key);
  g_free(u->pk_b64);
  g_free(u->fp);
  g_free(u->state_msg);
  g_free(u->url);
  g_free(u->host);
  g_free(u->call);
  g_free(u->loc);
  g_free(u->version);
  g_free(u->build);
  g_free(u->name);
  g_free(u);
}

void skim_uplink_spot(SkimUplink *u, const SkimUpSpot *s) {
  if (!u || !s) { return; }
  SkimUpSpot *c = g_memdup2(s, sizeof(*s));
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  if (!c->ts) { c->ts = now; }
  g_mutex_lock(&u->lock);
  c->s = u->next_s++;
  g_queue_push_tail(&u->q, c);
  while (u->q.length > SKIM_UPLINK_KEEP_N ||
         (u->q.head && ((SkimUpSpot *)u->q.head->data)->ts < now - SKIM_UPLINK_KEEP_S)) {
    g_free(g_queue_pop_head(&u->q));
    u->dropped++;
  }
  g_mutex_unlock(&u->lock);
}

void skim_uplink_state(SkimUplink *u, const char *const *on) {
  if (!u) { return; }
  GString *o = g_string_new("{\"t\":\"state\",\"on\":[");
  for (guint i = 0; on && on[i]; i++) {
    g_string_append_printf(o, "%s\"", i ? "," : "");
    skim_json_append(o, on[i]);
    g_string_append_c(o, '"');
  }
  g_string_append(o, "]}");
  g_mutex_lock(&u->lock);
  if (g_strcmp0(u->state_msg, o->str) != 0) {
    g_free(u->state_msg);
    u->state_msg = g_strdup(o->str);
    u->state_new = TRUE;
  }
  g_mutex_unlock(&u->lock);
  g_string_free(o, TRUE);
}

char *skim_uplink_status_json(SkimUplink *u) {
  GString *o = g_string_new("{\"on\":true,\"url\":\"");
  skim_json_append(o, u->url);
  g_mutex_lock(&u->lock);
  g_string_append(o, "\",\"state\":\"");
  skim_json_append(o, u->status);
  g_string_append(o, "\",\"why\":");
  if (u->why[0]) {
    g_string_append_c(o, '"');
    skim_json_append(o, u->why);
    g_string_append_c(o, '"');
  } else {
    g_string_append(o, "null");
  }
  g_string_append_printf(o, ",\"since\":%" G_GINT64_FORMAT ",\"sent\":%" G_GUINT64_FORMAT
                         ",\"acked\":%" G_GUINT64_FORMAT ",\"queued\":%u,\"dropped\":%" G_GUINT64_FORMAT,
                         u->since, u->sent, u->acked, u->q.length, u->dropped);
  g_string_append(o, ",\"server\":");
  if (u->server[0]) {
    g_string_append_c(o, '"');
    skim_json_append(o, u->server);
    g_string_append_c(o, '"');
  } else {
    g_string_append(o, "null");
  }
  g_mutex_unlock(&u->lock);
  g_string_append(o, ",\"fingerprint\":\"");
  g_string_append(o, u->fp);
  g_string_append(o, "\"}");
  return g_string_free(o, FALSE);
}
