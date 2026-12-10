/* relay.c — see relay.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "relay.h"

#include "../headless/json.h"

#include <string.h>

#define HTTP_S        20
#define HTTP_PER_ADDR 16
#define CHANS_MAX     4000
/* how many watch a station at once, and from one address, is the station's
 * own number — its [access] users / per_ip from its measured upload, in its
 * hello (Dan, 2026-12-09: no cap fixed in the code; 8 a station and 2 an
 * address until then); a window's waterfall takes one socket, and one more
 * while a reload replaces it */
#define WS_PER_WINDOW 2

typedef struct {
  guint32 id;
  SkimSrvRelay *r;
  char call[16];
  char *addr, *path;
  gboolean ws;
  SoupServerMessage *msg;           /* a GET: paused till its answer          */
  GByteArray *body;
  guint status;
  char type[64];
  GSource *timeout;
  SoupWebsocketConnection *vws;     /* a socket: the viewer's                 */
  gint64 born;
} Chan;

struct _SkimSrvRelay {
  SoupServer *srv;
  GHashTable *ws_paths;             /* "/rx/CALL/ws" registered               */
  SkimSrvUp *up;
  SkimSrvWeb *web;
  GHashTable *chans;                /* id → Chan*                             */
  guint32 next;
};

static guint count(SkimSrvRelay *r, const char *addr, const char *call, gboolean ws) {
  guint n = 0;
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, r->chans);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const Chan *c = v;
    if (c->ws == ws && (!addr || strcmp(c->addr, addr) == 0) && (!call || strcmp(c->call, call) == 0)) { n++; }
  }
  return n;
}

static void tell(SkimSrvRelay *r, const Chan *c, guint8 kind, const void *d, gsize n) {
  GBytes *f = skim_up_frame(c->id, kind, d, n);
  skim_srv_up_relay_send(r->up, c->call, f);
  g_bytes_unref(f);
}

static void http_finish(Chan *c, guint status, const char *type, char *body_text);

static void chan_free(gpointer p) {
  Chan *c = p;
  if (c->timeout) { g_source_destroy(c->timeout); g_source_unref(c->timeout); }
  if (c->msg) {                                  /* never answered: now */
    http_finish(c, 502, "text/plain", g_strdup("the station went\n"));
  }
  if (c->vws) {
    g_signal_handlers_disconnect_by_data(c->vws, c);
    if (soup_websocket_connection_get_state(c->vws) == SOUP_WEBSOCKET_STATE_OPEN) {
      soup_websocket_connection_close(c->vws, SOUP_WEBSOCKET_CLOSE_GOING_AWAY, "the station went");
    }
    g_object_unref(c->vws);
  }
  if (c->body) { g_byte_array_unref(c->body); }
  g_free(c->addr);
  g_free(c->path);
  g_free(c);
}

/* the GET answered (or not): c->msg unpaused, forgotten */
static void http_finish(Chan *c, guint status, const char *type, char *body_text) {
  SoupServerMessage *m = c->msg;
  c->msg = NULL;
  skim_srv_web_harden(m);
  SoupMessageHeaders *h = soup_server_message_get_response_headers(m);
  soup_message_headers_replace(h, "Cache-Control", "no-cache");
  soup_server_message_set_status(m, status, NULL);
  if (body_text) {
    soup_server_message_set_response(m, type, SOUP_MEMORY_TAKE, body_text, strlen(body_text));
  } else {
    gsize n = c->body ? c->body->len : 0;
    guint8 *d = c->body ? g_byte_array_steal(c->body, &n) : NULL;
    soup_server_message_set_response(m, type, SOUP_MEMORY_TAKE, (const char *)d, n);
  }
  if (g_str_has_suffix(c->path, "/") || g_str_has_suffix(c->path, ".html")) {   /* a page: logged */
    skim_srv_web_log(c->r->web, m, c->path, status);
  }
  soup_server_message_unpause(m);
  g_object_unref(m);
}

static gboolean http_late(gpointer data) {
  Chan *c = data;
  g_source_unref(c->timeout);
  c->timeout = NULL;
  tell(c->r, c, SKIM_UP_R_CLOSE, NULL, 0);
  http_finish(c, 504, "text/plain", g_strdup("the station did not answer in time\n"));
  g_hash_table_remove(c->r->chans, GUINT_TO_POINTER(c->id));
  return G_SOURCE_REMOVE;
}

/* "/rx/CALL/rest" → CALL, "/rest?query" (FALSE: not that shape) */
static gboolean split(SoupServerMessage *msg, const char *path, char call[16], char **rest) {
  const char *p = path + 4;                      /* past "/rx/" */
  if (!g_str_has_prefix(path, "/rx/")) { return FALSE; }
  const char *slash = strchr(p, '/');
  const gsize n = slash ? (gsize)(slash - p) : strlen(p);
  if (n < 3 || n > 15) { return FALSE; }
  for (gsize i = 0; i < n; i++) {
    if (!g_ascii_isalnum(p[i]) && p[i] != '/') { return FALSE; }
  }
  memcpy(call, p, n);
  call[n] = '\0';
  for (char *x = call; *x; x++) { *x = g_ascii_toupper(*x); }
  const char *q = g_uri_get_query(soup_server_message_get_uri(msg));
  *rest = slash ? g_strdup_printf("%s%s%s", slash, q ? "?" : "", q ? q : "") : NULL;
  return TRUE;
}

static void on_http(SoupServer *srv, SoupServerMessage *msg, const char *path, GHashTable *q, gpointer user) {
  SkimSrvRelay *r = user;
  (void)srv;
  (void)q;
  char call[16];
  char *rest = NULL;
  if (strcmp(soup_server_message_get_method(msg), "GET") != 0) {
    skim_srv_web_reply(r->web, msg, path, 405, "text/plain", g_strdup("GET only through the server\n"));
    return;
  }
  if (!split(msg, path, call, &rest)) {
    skim_srv_web_reply(r->web, msg, path, 404, "text/plain", g_strdup("not here\n"));
    return;
  }
  if (!rest) {                                   /* /rx/CALL → /rx/CALL/ (its relative paths) */
    char *to = g_strdup_printf("/rx/%s/", call);
    soup_server_message_set_redirect(msg, 302, to);
    g_free(to);
    return;
  }
  char *addr = skim_srv_remote(msg);
  if (!skim_srv_up_shares(r->up, call)) {
    skim_srv_web_reply(r->web, msg, path, 404, "text/plain",
                       g_strdup("this station does not share its waterfall through this server now\n"));
  } else if (count(r, addr, NULL, FALSE) >= HTTP_PER_ADDR || g_hash_table_size(r->chans) >= CHANS_MAX) {
    skim_srv_web_reply(r->web, msg, path, 429, "text/plain", g_strdup("too many at once — a moment\n"));
  } else {
    Chan *c = g_new0(Chan, 1);
    c->id = ++r->next ? r->next : ++r->next;
    c->r = r;
    g_strlcpy(c->call, call, sizeof(c->call));
    c->addr = g_strdup(addr);
    c->path = g_strdup(path);
    c->msg = g_object_ref(msg);
    c->body = g_byte_array_new();
    c->born = g_get_monotonic_time();
    g_strlcpy(c->type, "application/octet-stream", sizeof(c->type));
    g_hash_table_replace(r->chans, GUINT_TO_POINTER(c->id), c);
    const char *seat = soup_message_headers_get_one(soup_server_message_get_request_headers(msg), "X-Sk-Seat");
    GString *j = g_string_new("{\"m\":\"GET\",\"p\":\"");
    skim_json_append(j, rest);
    g_string_append(j, "\",\"ip\":\"");
    skim_json_append(j, addr);
    g_string_append(j, "\",\"seat\":\"");
    skim_json_append(j, seat && strlen(seat) < 40 ? seat : "");
    g_string_append(j, "\"}");
    soup_server_message_pause(msg);
    tell(r, c, SKIM_UP_R_HTTP, j->str, j->len);
    g_string_free(j, TRUE);
    c->timeout = g_timeout_source_new_seconds(HTTP_S);
    g_source_set_callback(c->timeout, http_late, c, NULL);
    g_source_attach(c->timeout, NULL);
  }
  g_free(addr);
  g_free(rest);
}

/* ---- the waterfall's socket ----------------------------------------------------- */

static void vws_message(SoupWebsocketConnection *ws, gint type, GBytes *msg, gpointer data) {
  Chan *c = data;
  (void)ws;
  gsize n = 0;
  const void *d = g_bytes_get_data(msg, &n);
  if (type == SOUP_WEBSOCKET_DATA_TEXT && n <= 512) { tell(c->r, c, SKIM_UP_R_WS_TEXT, d, n); }
}

static void vws_closed(SoupWebsocketConnection *ws, gpointer data) {
  Chan *c = data;
  (void)ws;
  tell(c->r, c, SKIM_UP_R_CLOSE, NULL, 0);
  g_hash_table_remove(c->r->chans, GUINT_TO_POINTER(c->id));
}

/* the viewer's Origin is this server's own page (as the station's own check) */
static gboolean same_origin(SoupServerMessage *msg) {
  SoupMessageHeaders *h = soup_server_message_get_request_headers(msg);
  const char *o = soup_message_headers_get_one(h, "Origin"), *host = soup_message_headers_get_one(h, "Host");
  if (!o || !host) { return FALSE; }
  GUri *u = g_uri_parse(o, G_URI_FLAGS_NONE, NULL);
  gboolean ok = FALSE;
  if (u && g_uri_get_host(u)) {
    char *oh = g_uri_get_port(u) > 0 ? g_strdup_printf("%s:%d", g_uri_get_host(u), g_uri_get_port(u))
                                     : g_strdup(g_uri_get_host(u));
    ok = g_ascii_strcasecmp(oh, host) == 0;
    g_free(oh);
  }
  if (u) { g_uri_unref(u); }
  return ok;
}

static void on_ws(SoupServer *srv, SoupServerMessage *msg, const char *path, SoupWebsocketConnection *ws, gpointer user) {
  SkimSrvRelay *r = user;
  (void)srv;
  char call[16];
  char *rest = NULL;
  char *addr = skim_srv_remote(msg);
  const char *why = NULL;
  if (!split(msg, path, call, &rest) || !rest || !g_str_has_prefix(rest, "/ws/waterfall")) { why = "not here"; }
  else if (!same_origin(msg)) { why = "another origin"; }
  else if (!skim_srv_up_shares(r->up, call)) { why = "the station does not share its waterfall now"; }
  else if (g_hash_table_size(r->chans) >= CHANS_MAX) { why = "busy"; }
  else {
    guint users = 0, per_ip = 0;
    if (skim_srv_up_caps(r->up, call, &users, &per_ip) &&
        ((users && count(r, NULL, call, TRUE) >= users) ||
         (per_ip && count(r, addr, call, TRUE) >= WS_PER_WINDOW * per_ip))) {
      why = "busy";
    }
  }
  if (why) {
    soup_websocket_connection_close(ws, SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION, why);
    g_free(addr);
    g_free(rest);
    return;
  }
  Chan *c = g_new0(Chan, 1);
  c->id = ++r->next ? r->next : ++r->next;
  c->r = r;
  c->ws = TRUE;
  g_strlcpy(c->call, call, sizeof(c->call));
  c->addr = addr;
  c->path = g_strdup(path);
  c->vws = g_object_ref(ws);
  c->born = g_get_monotonic_time();
  soup_websocket_connection_set_max_incoming_payload_size(ws, 4096);
  soup_websocket_connection_set_keepalive_interval(ws, 30);
  g_hash_table_replace(r->chans, GUINT_TO_POINTER(c->id), c);
  g_signal_connect(ws, "message", G_CALLBACK(vws_message), c);
  g_signal_connect(ws, "closed", G_CALLBACK(vws_closed), c);
  GString *j = g_string_new("{\"p\":\"");
  skim_json_append(j, rest);
  g_string_append(j, "\",\"ip\":\"");
  skim_json_append(j, addr);
  g_string_append(j, "\"}");
  tell(r, c, SKIM_UP_R_WS_OPEN, j->str, j->len);
  g_string_free(j, TRUE);
  skim_srv_web_log(r->web, msg, path, 101);
  g_free(rest);
}

/* ---- from the station ----------------------------------------------------------- */

void skim_srv_relay_in(SkimSrvRelay *r, const char *call, GBytes *frame) {
  guint32 id = 0;
  guint8 kind = 0;
  const guint8 *d = NULL;
  gsize n = 0;
  if (!skim_up_frame_parse(frame, &id, &kind, &d, &n)) { return; }
  Chan *c = g_hash_table_lookup(r->chans, GUINT_TO_POINTER(id));
  if (!c || strcmp(c->call, call) != 0) { return; }   /* another station's channel: never */
  switch (kind) {
  case SKIM_UP_R_HEAD: {
    if (c->ws || !c->msg) { break; }
    char *j = g_strndup((const char *)d, MIN(n, 200));
    guint64 st = 0;
    char type[64] = "";
    if (skim_up_u64_field(j, strlen(j), "s", &st) && st >= 100 && st < 600) { c->status = (guint)st; }
    skim_up_str_field(j, strlen(j), "t", type, sizeof(type));
    if (type[0] && !strpbrk(type, "\r\n\"")) { g_strlcpy(c->type, type, sizeof(c->type)); }
    g_free(j);
    break;
  }
  case SKIM_UP_R_BODY:
    if (c->ws || !c->msg) { break; }
    if (c->body->len + n > SKIM_UP_R_BODY_MAX) {
      tell(r, c, SKIM_UP_R_CLOSE, NULL, 0);
      http_finish(c, 502, "text/plain", g_strdup("the station's answer is too long\n"));
      g_hash_table_remove(r->chans, GUINT_TO_POINTER(id));
      break;
    }
    g_byte_array_append(c->body, d, (guint)n);
    break;
  case SKIM_UP_R_END:
    if (c->ws || !c->msg) { break; }
    http_finish(c, c->status ? c->status : 502, c->type, NULL);
    g_hash_table_remove(r->chans, GUINT_TO_POINTER(id));
    break;
  case SKIM_UP_R_WS_TXT:
  case SKIM_UP_R_WS_BIN:
    if (c->ws && c->vws && soup_websocket_connection_get_state(c->vws) == SOUP_WEBSOCKET_STATE_OPEN) {
      if (kind == SKIM_UP_R_WS_TXT) {
        char *t = g_strndup((const char *)d, n);
        soup_websocket_connection_send_text(c->vws, t);
        g_free(t);
      } else {
        soup_websocket_connection_send_binary(c->vws, d, n);
      }
    }
    break;
  case SKIM_UP_R_CLOSE:
    if (c->ws && c->vws) {
      const gint64 secs = (g_get_monotonic_time() - c->born) / G_USEC_PER_SEC;
      g_message("relay: %s's waterfall to %s ended after %" G_GINT64_FORMAT " s", c->call, c->addr, secs);
    }
    if (c->msg) { http_finish(c, 502, "text/plain", g_strdup("the station refused it\n")); }
    g_hash_table_remove(r->chans, GUINT_TO_POINTER(id));
    break;
  default: break;
  }
}

void skim_srv_relay_gone(SkimSrvRelay *r, const char *call) {
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, r->chans);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    if (strcmp(((Chan *)v)->call, call) == 0) { g_hash_table_iter_remove(&it); }
  }
}

guint skim_srv_relay_viewers(SkimSrvRelay *r) { return count(r, NULL, NULL, TRUE); }

SkimSrvRelay *skim_srv_relay_new(SoupServer *srv, SkimSrvUp *up, SkimSrvWeb *web) {
  SkimSrvRelay *r = g_new0(SkimSrvRelay, 1);
  r->up = up;
  r->web = web;
  r->chans = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, chan_free);
  r->ws_paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  r->srv = srv;
  /* the sockets: a handler a sharing station (/rx/CALL/ws, skim_srv_relay_station)
   * — one path with both kinds of handler makes libsoup answer a GET 400 */
  soup_server_add_handler(srv, "/rx", on_http, r, NULL);
  return r;
}

void skim_srv_relay_station(SkimSrvRelay *r, const char *call, gboolean shares) {
  char *p = g_strdup_printf("/rx/%s/ws", call);
  const gboolean has = g_hash_table_contains(r->ws_paths, p);
  if (shares && !has) {
    soup_server_add_websocket_handler(r->srv, p, NULL, NULL, on_ws, r, NULL);
    g_hash_table_add(r->ws_paths, g_strdup(p));
  } else if (!shares && has) {
    soup_server_remove_handler(r->srv, p);
    g_hash_table_remove(r->ws_paths, p);
  }
  g_free(p);
}

void skim_srv_relay_free(SkimSrvRelay *r) {
  if (!r) { return; }
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, r->ws_paths);
  while (g_hash_table_iter_next(&it, &k, NULL)) { soup_server_remove_handler(r->srv, k); }
  g_hash_table_destroy(r->ws_paths);
  g_hash_table_destroy(r->chans);
  g_free(r);
}
