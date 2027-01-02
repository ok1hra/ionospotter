/* uplink.c — see uplink.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "uplink.h"

#include "json.h"

#include <libsoup/soup.h>
#include <math.h>
#include <string.h>

#define ERR g_quark_from_static_string("skim-uplink")

enum { P_IDLE, P_CONNECTING, P_CHALLENGE, P_WELCOME, P_UP };

struct _SkimUplink {
  char *url, *host, *call, *loc, *version, *build, *name;
  char *url_was, *host_was;          /* the address of before, or NULL      */
  gboolean wf, time;
  guint retry_s;
  SkimUpKey *key;
  char *pk_b64, *fp;
  char sess[24];

  GMutex lock;                       /* below: any thread                   */
  GQueue q;                          /* SkimUpSpot*, oldest first, unacked  */
  guint64 next_s, acked, sent, dropped;
  char *state_msg;                   /* the newest state message            */
  gboolean state_new;
  char **bands_msg;                  /* what each band is set to receive    */
  gboolean bands_new;
  char status[24], why[64], server[64];
  gint64 since;
  gboolean was;                      /* url_was in use (written by the thread alone) */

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
  char *miss;                        /* why url did not answer, while url_was is tried */

  /* the waterfall relay (docs/SERVER.md): the thread's own */
  guint16 web_port;
  char *relay_key;
  guint users, per_ip, kbps;
  SoupSession *lses;                 /* to this station's own page           */
  GHashTable *chans;                 /* id → Chan*                           */
  double tokens;                     /* the kbps bucket, bytes                */
  gint64 tok_at;
  guint64 relay_dropped;             /* (under lock: the status reads it)     */
  guint relay_ws, relay_http;
};

typedef struct {
  guint32 id;
  SkimUplink *u;
  gboolean ws;
  SoupWebsocketConnection *lws;      /* the station's socket (ws)             */
  GCancellable *cancel;
  GPtrArray *early;                  /* the viewer's texts before it opened   */
} Chan;

static void set_status(SkimUplink *u, const char *st, const char *why) {
  g_mutex_lock(&u->lock);
  if (strcmp(u->status, st) != 0) { u->since = g_get_real_time() / G_USEC_PER_SEC; }
  g_strlcpy(u->status, st, sizeof(u->status));
  g_strlcpy(u->why, why ? why : "", sizeof(u->why));
  g_mutex_unlock(&u->lock);
}

/* The address to connect to: url, or url_was (the status reads it: locked). */
static void use(SkimUplink *u, gboolean was) {
  g_mutex_lock(&u->lock);
  u->was = was;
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
  use(u, FALSE);                        /* each round begins with the address of now */
  u->retry = g_timeout_source_new_seconds(secs);
  g_source_set_callback(u->retry, retry_fire, u, NULL);
  g_source_attach(u->retry, u->ctx);
}

static void relay_close_all(SkimUplink *u);

static void drop_ws(SkimUplink *u) {
  relay_close_all(u);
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
  char **bands = u->bands_new ? g_strdupv(u->bands_msg) : NULL;
  u->bands_new = FALSE;
  g_mutex_unlock(&u->lock);
  if (st) { send_text(u, st); }
  for (guint i = 0; bands && bands[i]; i++) { send_text(u, bands[i]); }
  g_strfreev(bands);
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


/* ---- the waterfall relay -------------------------------------------------------- */

static const char *const RELAY_GET[] = {
  "/", "/index.html", "/status.json", "/api/spots", "/api/ft8", "/api/js8", "/api/wspr", "/api/jtty", "/api/ohf",
  "/api/visitor", "/api/banner", "/banner.img",
  /* Statistics and what its and Status's cards open (Dan, 2026-12-27: the
   * station's pages inside the server's; until then no stats.json, as its
   * 1.4 MB went unpacked: gzip takes them to 90 kB) */
  "/stats.json", "/api/phase_hist", "/api/phase", "/api/prop", "/api/voacap",
  "/api/ncdxf",                      /* Statistics → NCDXF beacons */
  "/api/time",                       /* Time signals, whole milliseconds as for any visitor from outside */
  NULL,
};
static const char *const RELAY_EXT[] = { ".js", ".css", ".svg", ".woff2", ".png", ".bin", NULL };

gboolean skim_uplink_relay_allowed(const char *method, const char *path, gboolean ws) {
  if (!method || strcmp(method, "GET") != 0 || !path || path[0] != '/' || strlen(path) > 240 ||
      strstr(path, "..") || strstr(path, "//")) {
    return FALSE;
  }
  const char *q = strchr(path, '?');
  char *p = g_strndup(path, q ? (gsize)(q - path) : strlen(path));
  gboolean ok = TRUE;
  for (const char *c = p; ok && *c; c++) { ok = g_ascii_isalnum(*c) || strchr("/._-", *c); }
  for (const char *c = q ? q + 1 : ""; ok && *c; c++) { ok = g_ascii_isalnum(*c) || strchr("=&._,:-%+", *c); }
  if (ok) {
    if (ws) {
      ok = strcmp(p, "/ws/waterfall") == 0;
    } else if (g_strv_contains(RELAY_GET, p)) {
      ok = TRUE;
    } else if (g_str_has_prefix(p, "/api/") || g_str_has_prefix(p, "/ws/") || strcmp(p, "/rx.html") == 0 ||
               strcmp(p, "/link.html") == 0 || strcmp(p, "/linkmap.html") == 0) {
      ok = FALSE;                                /* any other answer of the page's */
    } else {
      ok = FALSE;
      for (const char *const *e = RELAY_EXT; !ok && *e; e++) { ok = g_str_has_suffix(p, *e); }
    }
  }
  g_free(p);
  return ok;
}

static void up_send(SkimUplink *u, guint32 id, guint8 kind, const void *d, gsize n) {
  if (!u->ws || soup_websocket_connection_get_state(u->ws) != SOUP_WEBSOCKET_STATE_OPEN) { return; }
  GBytes *b = skim_up_frame(id, kind, d, n);
  gsize len = 0;
  const void *data = g_bytes_get_data(b, &len);
  soup_websocket_connection_send_binary(u->ws, data, len);
  g_bytes_unref(b);
}

static void chan_free(gpointer p) {
  Chan *c = p;
  if (c->cancel) {
    g_cancellable_cancel(c->cancel);
    g_object_unref(c->cancel);
  }
  if (c->lws) {
    g_signal_handlers_disconnect_by_data(c->lws, c);
    if (soup_websocket_connection_get_state(c->lws) == SOUP_WEBSOCKET_STATE_OPEN) {
      soup_websocket_connection_close(c->lws, SOUP_WEBSOCKET_CLOSE_NORMAL, NULL);
    }
    g_object_unref(c->lws);
  }
  if (c->early) { g_ptr_array_unref(c->early); }
  if (c->ws) { c->u->relay_ws--; } else { c->u->relay_http--; }
  g_free(c);
}

static void chan_end(SkimUplink *u, guint32 id, gboolean tell) {
  if (tell) { up_send(u, id, SKIM_UP_R_CLOSE, NULL, 0); }
  g_hash_table_remove(u->chans, GUINT_TO_POINTER(id));
}

static void relay_close_all(SkimUplink *u) {
  if (u->chans) { g_hash_table_remove_all(u->chans); }
}

/* plain: the body is packed (gzip), this long unpacked; 0 = as it is */
static void http_answer(SkimUplink *u, guint32 id, guint status, const char *type, GBytes *body, guint64 plain) {
  char head[200];
  const int k = g_snprintf(head, sizeof(head), "{\"s\":%u,\"t\":\"%s\"", status, type);
  if (plain) { g_snprintf(head + k, sizeof(head) - (gsize)k, ",\"e\":\"gzip\",\"u\":%" G_GUINT64_FORMAT "}", plain); }
  else { g_strlcpy(head + k, "}", sizeof(head) - (gsize)k); }
  up_send(u, id, SKIM_UP_R_HEAD, head, strlen(head));
  gsize n = 0;
  const guint8 *d = body ? g_bytes_get_data(body, &n) : NULL;
  for (gsize o = 0; o < n; o += SKIM_UP_R_PIECE) {
    up_send(u, id, SKIM_UP_R_BODY, d + o, MIN((gsize)SKIM_UP_R_PIECE, n - o));
  }
  up_send(u, id, SKIM_UP_R_END, NULL, 0);
}

static void http_done(GObject *src, GAsyncResult *res, gpointer data) {
  Chan *c = data;
  GError *e = NULL;
  GBytes *body = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &e);
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {   /* the channel went (c is freed) */
    g_clear_error(&e);
    if (body) { g_bytes_unref(body); }
    return;
  }
  SkimUplink *u = c->u;
  SoupMessage *m = soup_session_get_async_result_message(SOUP_SESSION(src), res);
  const guint st = m ? soup_message_get_status(m) : 502;
  SoupMessageHeaders *rh = m ? soup_message_get_response_headers(m) : NULL;
  const char *ct = rh ? soup_message_headers_get_content_type(rh, NULL) : NULL;
  const char *enc = rh ? soup_message_headers_get_one(rh, "Content-Encoding") : NULL;
  const char *len = rh ? soup_message_headers_get_one(rh, "X-Sk-Length") : NULL;
  const guint64 plain = enc && g_ascii_strcasecmp(enc, "gzip") == 0 ? MAX(1, g_ascii_strtoull(len ? len : "", NULL, 10)) : 0;
  char type[64] = "application/octet-stream";
  if (ct && strlen(ct) < sizeof(type) && !strpbrk(ct, "\"\\\r\n")) { g_strlcpy(type, ct, sizeof(type)); }
  if (body && g_bytes_get_size(body) > SKIM_UP_R_BODY_MAX) {
    g_bytes_unref(body);
    body = NULL;
    http_answer(u, c->id, 502, "text/plain", NULL, 0);
  } else {
    http_answer(u, c->id, body ? st : 502, type, body, body ? plain : 0);
  }
  if (body) { g_bytes_unref(body); }
  g_clear_error(&e);
  chan_end(u, c->id, FALSE);
}

static gboolean ip_ok(const char *ip) {
  GInetAddress *a = ip && ip[0] ? g_inet_address_new_from_string(ip) : NULL;
  if (a) { g_object_unref(a); }
  return a != NULL;
}

static gboolean seat_ok(const char *s) {
  for (const char *c = s; *c; c++) {
    if (!g_ascii_isalnum(*c) && *c != '-' && *c != '_') { return FALSE; }
  }
  return TRUE;
}

static void local_headers(SkimUplink *u, SoupMessage *m, const SkimUpRelayReq *r) {
  SoupMessageHeaders *h = soup_message_get_request_headers(m);
  soup_message_headers_replace(h, "X-Forwarded-For", r->ip);
  soup_message_headers_replace(h, "X-Sk-Relay", u->relay_key);
  if (r->seat[0] && seat_ok(r->seat)) { soup_message_headers_replace(h, "X-Sk-Seat", r->seat); }
  if (r->gz) { soup_message_headers_replace(h, "Accept-Encoding", "gzip"); }
}

static void lws_message(SoupWebsocketConnection *ws, gint type, GBytes *msg, gpointer data) {
  Chan *c = data;
  (void)ws;
  SkimUplink *u = c->u;
  gsize n = 0;
  const void *d = g_bytes_get_data(msg, &n);
  if (n + 5 > SKIM_UP_R_MAX) { return; }
  if (type == SOUP_WEBSOCKET_DATA_BINARY && u->kbps) {   /* the cap: a row or packet over it goes */
    const gint64 now = g_get_monotonic_time();
    const double rate = u->kbps * 125.0;                 /* bytes a second */
    u->tokens = MIN(rate * 2, u->tokens + (now - u->tok_at) / 1e6 * rate);
    u->tok_at = now;
    if (u->tokens < n) {
      g_mutex_lock(&u->lock);
      u->relay_dropped++;
      g_mutex_unlock(&u->lock);
      return;
    }
    u->tokens -= n;
  }
  up_send(u, c->id, type == SOUP_WEBSOCKET_DATA_TEXT ? SKIM_UP_R_WS_TXT : SKIM_UP_R_WS_BIN, d, n);
}

static void lws_closed(SoupWebsocketConnection *ws, gpointer data) {
  Chan *c = data;
  (void)ws;
  chan_end(c->u, c->id, TRUE);
}

static void lws_connected(GObject *src, GAsyncResult *res, gpointer data) {
  Chan *c = data;
  GError *e = NULL;
  SoupWebsocketConnection *ws = soup_session_websocket_connect_finish(SOUP_SESSION(src), res, &e);
  if (!ws) {
    const gboolean gone = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_clear_error(&e);
    if (!gone) { chan_end(c->u, c->id, TRUE); }
    return;
  }
  c->lws = ws;
  soup_websocket_connection_set_max_incoming_payload_size(ws, SKIM_UP_R_MAX);
  g_signal_connect(ws, "message", G_CALLBACK(lws_message), c);
  g_signal_connect(ws, "closed", G_CALLBACK(lws_closed), c);
  up_send(c->u, c->id, SKIM_UP_R_WS_UP, NULL, 0);
  for (guint i = 0; c->early && i < c->early->len; i++) { soup_websocket_connection_send_text(ws, c->early->pdata[i]); }
  g_clear_pointer(&c->early, g_ptr_array_unref);
}

static void relay_in(SkimUplink *u, GBytes *msg) {
  guint32 id = 0;
  guint8 kind = 0;
  const guint8 *d = NULL;
  gsize n = 0;
  if (!skim_up_frame_parse(msg, &id, &kind, &d, &n)) { return; }
  Chan *c = g_hash_table_lookup(u->chans, GUINT_TO_POINTER(id));
  if (kind == SKIM_UP_R_CLOSE) {
    if (c) { chan_end(u, id, FALSE); }
    return;
  }
  if (kind == SKIM_UP_R_WS_TEXT) {
    if (!c || !c->ws || n > 512) { return; }
    char *t = g_strndup((const char *)d, n);
    if (c->lws) { soup_websocket_connection_send_text(c->lws, t); g_free(t); }
    else if (c->early && c->early->len < 16) { g_ptr_array_add(c->early, t); }
    else { g_free(t); }
    return;
  }
  if (kind != SKIM_UP_R_HTTP && kind != SKIM_UP_R_WS_OPEN) { return; }
  SkimUpRelayReq r;
  const gboolean ws = kind == SKIM_UP_R_WS_OPEN;
  if (c || !skim_up_relay_req_parse((const char *)d, n, &r)) {   /* a channel twice, junk */
    up_send(u, id, SKIM_UP_R_CLOSE, NULL, 0);
    return;
  }
  if (ws) { g_strlcpy(r.m, "GET", sizeof(r.m)); }
  if (!u->wf || !u->web_port || !u->relay_key || !ip_ok(r.ip) || !skim_uplink_relay_allowed(r.m, r.p, ws) ||
      (!ws && u->relay_http >= 16)) {   /* the sockets: the page's seats ([access]) */
    if (ws) { up_send(u, id, SKIM_UP_R_CLOSE, NULL, 0); }
    else { http_answer(u, id, 403, "text/plain", NULL, 0); }
    return;
  }
  c = g_new0(Chan, 1);
  c->id = id;
  c->u = u;
  c->ws = ws;
  c->cancel = g_cancellable_new();
  if (ws) { u->relay_ws++; } else { u->relay_http++; }
  g_hash_table_replace(u->chans, GUINT_TO_POINTER(id), c);
  char *url = g_strdup_printf("%s://127.0.0.1:%u%s", ws ? "ws" : "http", u->web_port, r.p);
  SoupMessage *m = soup_message_new("GET", url);
  g_free(url);
  if (!m) { chan_end(u, id, TRUE); return; }
  local_headers(u, m, &r);
  if (ws) {
    c->early = g_ptr_array_new_with_free_func(g_free);
    char *origin = g_strdup_printf("http://127.0.0.1:%u", u->web_port);
    soup_session_websocket_connect_async(u->lses, m, origin, NULL, G_PRIORITY_DEFAULT, c->cancel, lws_connected, c);
    g_free(origin);
  } else {
    soup_session_send_and_read_async(u->lses, m, G_PRIORITY_DEFAULT, c->cancel, http_done, c);
  }
  g_object_unref(m);
}

static void on_message(SoupWebsocketConnection *ws, gint type, GBytes *msg, gpointer data) {
  SkimUplink *u = data;
  (void)ws;
  if (type != SOUP_WEBSOCKET_DATA_TEXT) {               /* the waterfall relay */
    if (u->phase == P_UP) { relay_in(u, msg); }
    return;
  }
  gsize len = 0;
  const char *m = g_bytes_get_data(msg, &len);
  char t[24];
  if (!skim_up_type(m, len, t, sizeof(t))) { return; }
  if (u->phase == P_CHALLENGE && strcmp(t, "challenge") == 0) {
    SkimUpChallenge c;
    if (!skim_up_challenge_parse(m, len, &c) || c.proto != SKIM_UP_PROTO) {
      lost(u, "the Panorama speaks another protocol");
      return;
    }
    g_mutex_lock(&u->lock);
    g_strlcpy(u->server, c.server, sizeof(u->server));
    g_mutex_unlock(&u->lock);
    char *txt = skim_up_signed_text(c.nonce, u->call, u->version, u->build, u->sess,
                                    u->was ? u->host_was : u->host);
    guint8 sig[64];
    const gboolean ok = skim_up_key_sign(u->key, txt, strlen(txt), sig);
    g_free(txt);
    if (!ok) {
      lost(u, "could not sign");
      return;
    }
    SkimUpHello h = { .proto = SKIM_UP_PROTO, .wf = u->wf, .users = u->users, .per_ip = u->per_ip,
                      .stats = TRUE, .time = u->time };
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
    u->bands_new = TRUE;
    g_mutex_unlock(&u->lock);
    set_status(u, "connected", NULL);
    flush(u, 500);
  } else if (strcmp(t, "refused") == 0) {
    char why[24] = "", text[96] = "";
    skim_up_str_field(m, len, "why", why, sizeof(why));
    skim_up_str_field(m, len, "text", text, sizeof(text));
    g_warning("server: %s refused this IonoSpotter (%s)%s%s", u->was ? u->host_was : u->host, why, text[0] ? ": " : "", text);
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
    if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      g_clear_error(&e);
      return;
    }
    if (u->url_was && !u->was) {                         /* not there: at once where it was */
      g_free(u->miss);
      u->miss = g_strdup(e ? e->message : "no connection");
      g_clear_error(&e);
      use(u, TRUE);
      do_connect(u);
      return;
    }
    lost(u, u->was ? u->miss : e ? e->message : "no connection");   /* neither: why url did not */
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
  SoupMessage *msg = soup_message_new("GET", u->was ? u->url_was : u->url);
  if (!msg) {
    set_status(u, "refused", "not a ws:// or wss:// address");
    return;
  }
  /* a session of its own each time: libsoup keeps a host's address for as long
   * as it is asked for within 5 min, so a station that tried again and again
   * never saw the DNS move the name to another machine */
  char *ua = g_strdup_printf("ionospotter/%s%s", u->version, u->build);
  g_clear_object(&u->ses);
  u->ses = soup_session_new_with_options("user-agent", ua, "timeout", 30, NULL);
  g_free(ua);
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
  u->lses = soup_session_new_with_options("user-agent", "ionospotter-relay", "timeout", 20,
                                          "max-conns", 64, "max-conns-per-host", 32, NULL);
  soup_session_remove_feature_by_type(u->lses, SOUP_TYPE_CONTENT_DECODER);   /* a packed answer goes on as it is */
  u->chans = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, chan_free);
  u->tok_at = g_get_monotonic_time();
  GSource *t = g_timeout_source_new(250);
  g_source_set_callback(t, tick, u, NULL);
  g_source_attach(t, u->ctx);
  do_connect(u);
  g_main_loop_run(u->loop);
  g_source_destroy(t);
  g_source_unref(t);
  relay_close_all(u);
  g_clear_pointer(&u->chans, g_hash_table_destroy);
  g_clear_object(&u->lses);
  g_clear_object(&u->ses);
  /* what the session left pending, finished before the context goes */
  while (g_main_context_iteration(u->ctx, FALSE)) {}
  g_main_context_pop_thread_default(u->ctx);
  return NULL;
}

SkimUplink *skim_uplink_new(const SkimUplinkConfig *cfg, GError **error) {
  if (!cfg->call || !cfg->call[0]) {
    g_set_error(error, ERR, 1, "[server] needs [feed] call: it is the station's name on the Panorama");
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
  uri = cfg->url_was ? g_uri_parse(cfg->url_was, G_URI_FLAGS_NONE, NULL) : NULL;
  if (uri && g_uri_get_host(uri)) {
    u->url_was = g_strdup(cfg->url_was);
    u->host_was = g_ascii_strdown(g_uri_get_host(uri), -1);
  }
  g_clear_pointer(&uri, g_uri_unref);
  u->call = g_ascii_strup(cfg->call, -1);
  u->loc = g_strndup(cfg->locator ? cfg->locator : "", 4);
  u->version = g_strdup(cfg->version ? cfg->version : "");
  u->build = g_strdup(cfg->build ? cfg->build : "");
  u->name = g_strdup(cfg->name ? cfg->name : "");
  u->wf = cfg->waterfall;
  u->time = cfg->time;
  u->web_port = cfg->web_port;
  u->relay_key = g_strdup(cfg->relay_key);
  u->users = cfg->users;
  u->per_ip = cfg->per_ip;
  u->kbps = cfg->kbps;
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
  g_strfreev(u->bands_msg);
  g_free(u->url);
  g_free(u->host);
  g_free(u->url_was);
  g_free(u->host_was);
  g_free(u->miss);
  g_free(u->call);
  g_free(u->loc);
  g_free(u->version);
  g_free(u->build);
  g_free(u->name);
  g_free(u->relay_key);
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

char *skim_uplink_state_json(const char *const *on) {
  GString *o = g_string_new("{\"t\":\"state\",\"on\":[");
  for (guint i = 0; on && on[i]; i++) {
    g_string_append_printf(o, "%s\"", i ? "," : "");
    skim_json_append(o, on[i]);
    g_string_append_c(o, '"');
  }
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

void skim_uplink_state(SkimUplink *u, const char *const *on) {
  if (!u) { return; }
  char *m = skim_uplink_state_json(on);
  g_mutex_lock(&u->lock);
  if (g_strcmp0(u->state_msg, m) != 0) {
    g_free(u->state_msg);
    u->state_msg = g_steal_pointer(&m);
    u->state_new = TRUE;
  }
  g_mutex_unlock(&u->lock);
  g_free(m);
}

void skim_uplink_bands(SkimUplink *u, const char *const *msgs) {
  if (!u) { return; }
  g_mutex_lock(&u->lock);
  if (!u->bands_msg || !g_strv_equal((const char *const *)u->bands_msg, msgs)) {
    g_strfreev(u->bands_msg);
    u->bands_msg = g_strdupv((char **)msgs);
    u->bands_new = TRUE;
  }
  g_mutex_unlock(&u->lock);
}

char *skim_uplink_status_json(SkimUplink *u) {
  GString *o = g_string_new("{\"on\":true,\"url\":\"");
  g_mutex_lock(&u->lock);
  skim_json_append(o, u->was ? u->url_was : u->url);
  g_string_append(o, u->was ? "\",\"was\":true,\"state\":\"" : "\",\"state\":\"");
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
  if (u->wf) {
    g_string_append_printf(o, ",\"relay\":{\"viewers\":%u,\"http\":%u,\"dropped\":%" G_GUINT64_FORMAT "}",
                           u->relay_ws, u->relay_http, u->relay_dropped);
  }
  g_mutex_unlock(&u->lock);
  g_string_append(o, ",\"fingerprint\":\"");
  g_string_append(o, u->fp);
  g_string_append(o, "\"}");
  return g_string_free(o, FALSE);
}
