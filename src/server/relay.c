/* relay.c — see relay.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "relay.h"
#include "limit.h"

#include "../headless/json.h"

#include <string.h>

#define HTTP_S        20
#define HTTP_PER_ADDR 64            /* a page is some 50 files, asked at once over HTTP/2 */
#define HTTP_PER_ST   12            /* asked of a station at once, the rest wait: it refuses over 16 (uplink.c) */
#define HTTP_WAIT_ST  256           /* … at most, */
#define HTTP_WAIT_S   30            /* … and no longer */
#define CHANS_MAX     4000
#define FILES_MAX     (64u << 20)
#define FILES_ST      (16u << 20)   /* of one station (its page is 2.4 MB)    */
#define FILES_N       5000
/* a viewer's socket: its messages (an answer to each row of the waterfall is
 * one), bytes of one that never ends, how long it may not read */
#define TEXT_PER_S    100
#define TEXT_MAX      500
#define UNFRAMED_MAX  (1 << 20)
#define DEAF_S        30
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
  char *addr, *who, *path;          /* who: whose address (skim_srv_group)    */
  gboolean ws;
  SoupServerMessage *msg;           /* a GET: paused till its answer          */
  char *req;                        /* … not asked yet: what will be          */
  gboolean file, gz;                /* a file of the page's; the viewer takes gzip */
  GByteArray *body;
  guint status;
  char type[64];
  guint64 plain;                    /* the body is packed: its length unpacked */
  GSource *timeout;
  SoupWebsocketConnection *vws;     /* a socket: the viewer's                 */
  GSocket *sock;                    /* … and its TCP one (limit.h)            */
  SkimSrvMeter meter;
  SkimSrvBucket texts;
  gint64 deaf_at;
  gint64 born;
  char *visit;                      /* … whose visit it is (visits.h)         */
} Chan;

/* A file of a station's page, kept while the station is online: its page is
 * built into the program, so its files change with a restart alone. The
 * station's upload carries them once, not for every visitor and every look
 * (2.4 MB; Dan, 2026-12-27: its pages are a click away in the menu now). */
typedef struct {
  GBytes *b;
  guint64 plain;
  char type[64], etag[24];
} File;
static const char *const FILE_EXT[] = { ".js", ".css", ".svg", ".woff2", ".png", ".bin", NULL };

struct _SkimSrvRelay {
  SoupServer *srv;
  GHashTable *ws_paths;             /* "/rx/CALL/ws" registered               */
  SkimSrvUp *up;
  SkimSrvWeb *web;
  SkimSrvVisits *visits;            /* NULL: nobody signs in                  */
  GHashTable *chans;                /* id → Chan*                             */
  guint32 next;
  GHashTable *files;                /* "CALL\n/path" + "\n" packed → File*    */
  gsize files_n;
  guint tick;
  gboolean (*manager)(SoupServerMessage *msg, gpointer user);
  gpointer manager_user;
};

/* what a kept file takes, its name too */
static gsize file_size(const char *key, const File *f) { return g_bytes_get_size(f->b) + strlen(key) + sizeof(File) + 128; }

static void file_free(gpointer p) {
  File *f = p;
  g_bytes_unref(f->b);
  g_free(f);
}
static char *file_key(const char *call, const char *path, gboolean gz) {
  return g_strconcat(call, "\n", path, gz ? "\n" : "", NULL);
}
/* the station went or came: its next run may be another version */
static void files_drop(SkimSrvRelay *r, const char *call) {
  GHashTableIter it;
  gpointer k, v;
  const gsize n = strlen(call);
  g_hash_table_iter_init(&it, r->files);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    if (strncmp(k, call, n) == 0 && ((const char *)k)[n] == '\n') {
      r->files_n -= file_size(k, v);
      g_hash_table_iter_remove(&it);
    }
  }
}

static guint count(SkimSrvRelay *r, const char *who, const char *call, gboolean ws) {
  guint n = 0;
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, r->chans);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const Chan *c = v;
    if (c->ws == ws && (!who || strcmp(c->who, who) == 0) && (!call || strcmp(c->call, call) == 0)) { n++; }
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
  g_clear_object(&c->sock);
  if (c->visit) { skim_srv_visits_watch(c->r->visits, c->visit, c, NULL); }
  g_free(c->visit);
  if (c->body) { g_byte_array_unref(c->body); }
  g_free(c->req);
  g_free(c->addr);
  g_free(c->who);
  g_free(c->path);
  g_free(c);
}

/* a kept file, or 304 when the browser has it */
static void file_reply(SoupServerMessage *m, const File *f) {
  skim_srv_web_harden_rx(m);
  SoupMessageHeaders *h = soup_server_message_get_response_headers(m);
  soup_message_headers_replace(h, "Cache-Control", "no-cache");
  soup_message_headers_replace(h, "ETag", f->etag);
  soup_message_headers_replace(h, "Vary", "Accept-Encoding");
  const char *has = soup_message_headers_get_list(soup_server_message_get_request_headers(m), "If-None-Match");
  char tag[24];                                  /* without its quotes: a proxy may add to it ("…-gzip") */
  g_strlcpy(tag, f->etag + 1, sizeof(tag));
  tag[strlen(tag) - 1] = '\0';
  if (has && strstr(has, tag)) {
    soup_server_message_set_status(m, 304, NULL);
    return;
  }
  if (f->plain) { soup_message_headers_replace(h, "Content-Encoding", "gzip"); }
  soup_server_message_set_status(m, 200, NULL);
  gsize n = 0;
  const char *d = g_bytes_get_data(f->b, &n);
  soup_server_message_set_response(m, f->type, SOUP_MEMORY_COPY, d, n);
}

/* the answer is a file of the page's: kept; NULL = too much */
static const File *file_keep(Chan *c) {
  SkimSrvRelay *r = c->r;
  const gsize n = c->body ? c->body->len : 0;
  if (!n) { return NULL; }
  gsize mine = 0;                                /* one station's never push the others' out */
  GHashTableIter it;
  gpointer key, val;
  const gsize cl = strlen(c->call);
  g_hash_table_iter_init(&it, r->files);
  while (g_hash_table_iter_next(&it, &key, &val)) {
    if (strncmp(key, c->call, cl) == 0 && ((const char *)key)[cl] == '\n') { mine += file_size(key, val); }
  }
  if (mine + n > FILES_ST) { return NULL; }
  if (r->files_n + n > FILES_MAX || g_hash_table_size(r->files) >= FILES_N) { g_hash_table_remove_all(r->files); r->files_n = 0; }
  File *f = g_new0(File, 1);
  f->b = g_byte_array_free_to_bytes(g_steal_pointer(&c->body));
  f->plain = c->plain;
  g_strlcpy(f->type, c->type, sizeof(f->type));
  char *sum = g_compute_checksum_for_bytes(G_CHECKSUM_SHA256, f->b);
  g_snprintf(f->etag, sizeof(f->etag), "\"%.20s\"", sum);
  g_free(sum);
  char *k = file_key(c->call, c->path + 4 + cl, c->gz);
  const File *was = g_hash_table_lookup(r->files, k);
  if (was) { r->files_n -= file_size(k, was); }
  r->files_n += file_size(k, f);
  g_hash_table_replace(r->files, k, f);
  return f;
}

/* the GET answered (or not): c->msg unpaused, forgotten */
static void http_finish(Chan *c, guint status, const char *type, char *body_text) {
  SoupServerMessage *m = c->msg;
  c->msg = NULL;
  const File *f = !body_text && status == 200 && c->file ? file_keep(c) : NULL;
  if (f) {
    file_reply(m, f);
    soup_server_message_unpause(m);
    g_object_unref(m);
    return;
  }
  skim_srv_web_harden_rx(m);
  SoupMessageHeaders *h = soup_server_message_get_response_headers(m);
  soup_message_headers_replace(h, "Cache-Control", "no-cache");
  soup_server_message_set_status(m, status, NULL);
  if (body_text) {
    soup_server_message_set_response(m, type, SOUP_MEMORY_TAKE, body_text, strlen(body_text));
  } else {
    gsize n = c->body ? c->body->len : 0;
    guint8 *d = c->body ? g_byte_array_steal(c->body, &n) : NULL;
    if (c->plain) {
      char len[24];
      g_snprintf(len, sizeof(len), "%" G_GUINT64_FORMAT, c->plain);
      soup_message_headers_replace(h, "Content-Encoding", "gzip");
      soup_message_headers_replace(h, "X-Sk-Length", len);   /* the page's loading bar (app.js getJSON) */
    }
    soup_message_headers_replace(h, "Vary", "Accept-Encoding");
    soup_server_message_set_response(m, type, SOUP_MEMORY_TAKE, (const char *)d, n);
  }
  if (g_str_has_suffix(c->path, "/") || g_str_has_suffix(c->path, ".html")) {   /* a page: logged */
    skim_srv_web_log(c->r->web, m, c->path, status);
  }
  soup_server_message_unpause(m);
  g_object_unref(m);
}

static gboolean http_late(gpointer data);

/* A station is asked HTTP_PER_ST things at once, the oldest first; the rest
 * wait here (until 2026-12-27 the 17th was refused: a page some of whose
 * files were missing). */
static void pump(SkimSrvRelay *r, const char *call) {
  for (;;) {
    guint asked = 0;
    Chan *first = NULL;
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, r->chans);
    while (g_hash_table_iter_next(&it, &k, &v)) {
      Chan *c = v;
      if (c->ws || strcmp(c->call, call) != 0) { continue; }
      if (!c->req) { asked++; } else if (!first || c->born < first->born || (c->born == first->born && c->id < first->id)) { first = c; }
    }
    if (!first || asked >= HTTP_PER_ST) { return; }
    tell(r, first, SKIM_UP_R_HTTP, first->req, strlen(first->req));
    g_clear_pointer(&first->req, g_free);
    first->timeout = g_timeout_source_new_seconds(HTTP_S);
    g_source_set_callback(first->timeout, http_late, first, NULL);
    g_source_attach(first->timeout, NULL);
  }
}
/* a GET's channel is over: the next one's turn */
static void http_drop(SkimSrvRelay *r, guint32 id, const char *call) {
  g_hash_table_remove(r->chans, GUINT_TO_POINTER(id));
  pump(r, call);
}

static gboolean http_late(gpointer data) {
  Chan *c = data;
  g_source_unref(c->timeout);
  c->timeout = NULL;
  tell(c->r, c, SKIM_UP_R_CLOSE, NULL, 0);
  http_finish(c, 504, "text/plain", g_strdup("the station did not answer in time\n"));
  char call[16];
  g_strlcpy(call, c->call, sizeof(call));
  http_drop(c->r, c->id, call);
  return G_SOURCE_REMOVE;
}

/* "/rx/CALL/rest" → CALL, "/rest?query" (FALSE: not that shape). A call may
 * hold a slash itself (OK1ABC/P): the longest one that is a station here. */
static gboolean split(SkimSrvRelay *r, SoupServerMessage *msg, const char *path, char call[16], char **rest) {
  const char *p = path + 4;                      /* past "/rx/" */
  if (!g_str_has_prefix(path, "/rx/")) { return FALSE; }
  const char *slash = strchr(p, '/');
  for (const char *s = slash ? strchr(slash + 1, '/') : NULL; s && s - p <= 15; s = strchr(s + 1, '/')) {
    char *longer = g_ascii_strup(p, s - p);
    if (skim_srv_up_shares(r->up, longer)) { slash = s; }
    g_free(longer);
  }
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

/* the viewer takes a packed answer (q=0: it does not) */
static gboolean takes_gzip(SoupServerMessage *msg) {
  const char *a = soup_message_headers_get_list(soup_server_message_get_request_headers(msg), "Accept-Encoding");
  GSList *no = NULL, *yes = a ? soup_header_parse_quality_list(a, &no) : NULL;
  const gboolean ok = g_slist_find_custom(yes, "gzip", (GCompareFunc)g_ascii_strcasecmp) != NULL;
  soup_header_free_list(yes);
  soup_header_free_list(no);
  return ok;
}

/* To another page here: the address as it is — libsoup makes it whole with the
 * scheme it sees, http, whatever apache speaks to the browser. */
static void lead_to(SoupServerMessage *msg, const char *to) {
  soup_message_headers_replace(soup_server_message_get_response_headers(msg), "Location", to);
  soup_server_message_set_status(msg, 302, NULL);
}

static void on_http(SoupServer *srv, SoupServerMessage *msg, const char *path, GHashTable *q, gpointer user) {
  SkimSrvRelay *r = user;
  (void)srv;
  (void)q;
  char call[16];
  char *rest = NULL;
  /* its page asks who watches, and signs them in: the Panorama's sign-in */
  const gboolean who_is = r->visits && g_str_has_suffix(path, "/api/visitor");
  if (!who_is && strcmp(soup_server_message_get_method(msg), "GET") != 0) {
    skim_srv_web_reply(r->web, msg, path, 405, "text/plain", g_strdup("GET only through the server\n"));
    return;
  }
  if (r->manager && r->manager(msg, r->manager_user)) {
    skim_srv_web_reply(r->web, msg, path, 403, "text/plain",
                       g_strdup("A station's own page opens at the Panorama's public address, never here: this address is the\n"
                                "manager's, and a station's page is code somebody else wrote.\n"));
    return;
  }
  if (!split(r, msg, path, call, &rest)) {
    skim_srv_web_reply(r->web, msg, path, 404, "text/plain", g_strdup("not here\n"));
    return;
  }
  if (!rest) {                                   /* /rx/CALL → /rx/CALL/ (its relative paths) */
    char *to = g_strdup_printf("/rx/%s/", call);
    lead_to(msg, to);
    g_free(to);
    return;
  }
  if (who_is) {
    skim_srv_visits_api(r->visits, r->web, msg, path);
    g_free(rest);
    return;
  }
  gboolean file = FALSE;
  for (const char *const *e = FILE_EXT; !file && *e; e++) { file = g_str_has_suffix(rest, *e); }   /* (one with a query is none) */
  if (!file && !skim_srv_visits_may(r->visits, msg)) {
    if (g_str_has_suffix(path, "/") || g_str_has_suffix(path, ".html")) {   /* its page: the Panorama's own, with the sign-in, then it */
      char *c = g_uri_escape_string(call, NULL, FALSE), *to = g_strdup_printf("/#st/%s/status", c);
      lead_to(msg, to);
      g_free(to);
      g_free(c);
    } else {                                     /* (not logged: a page left open asks every 2 s) */
      skim_srv_web_reply(NULL, msg, path, 401, "application/json", g_strdup("{\"error\":\"login\"}"));
    }
    g_free(rest);
    return;
  }
  char *addr = skim_srv_remote(msg), *who = skim_srv_group(addr);
  const gboolean gz = takes_gzip(msg);
  char *key = file ? file_key(call, rest, gz) : NULL;
  const File *kept = key ? g_hash_table_lookup(r->files, key) : NULL;
  g_free(key);
  if (!skim_srv_up_shares(r->up, call)) {
    skim_srv_web_reply(r->web, msg, path, 404, "text/plain",
                       g_strdup("this station does not share its page through this Panorama now\n"));
  } else if (kept) {
    file_reply(msg, kept);
  } else if (count(r, who, NULL, FALSE) >= HTTP_PER_ADDR || count(r, NULL, call, FALSE) >= HTTP_WAIT_ST ||
             g_hash_table_size(r->chans) >= CHANS_MAX) {
    skim_srv_web_reply(r->web, msg, path, 429, "text/plain", g_strdup("too many at once — a moment\n"));
  } else {
    Chan *c = g_new0(Chan, 1);
    c->id = ++r->next ? r->next : ++r->next;
    c->r = r;
    g_strlcpy(c->call, call, sizeof(c->call));
    c->addr = g_strdup(addr);
    c->who = g_strdup(who);
    c->path = g_strdup(path);
    c->file = file;
    c->gz = gz;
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
    g_string_append(j, gz ? "\",\"gz\":true}" : "\"}");
    soup_server_message_pause(msg);
    c->req = g_string_free(j, FALSE);
    pump(r, call);
  }
  g_free(addr);
  g_free(who);
  g_free(rest);
}

/* ---- the waterfall's socket ----------------------------------------------------- */

static void vws_message(SoupWebsocketConnection *ws, gint type, GBytes *msg, gpointer data) {
  Chan *c = data;
  c->meter.got = TRUE;
  if (!skim_srv_take(&c->texts, TEXT_PER_S, TEXT_MAX)) {      /* (→ vws_closed, which frees c) */
    if (soup_websocket_connection_get_state(ws) == SOUP_WEBSOCKET_STATE_OPEN) {
      soup_websocket_connection_close(ws, SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION, "too many messages");
    }
    return;
  }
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
  char *addr = skim_srv_remote(msg), *who = skim_srv_group(addr);
  const char *why = NULL;
  if (r->manager && r->manager(msg, r->manager_user)) { why = "not at the manager's address"; }
  else if (!split(r, msg, path, call, &rest) || !rest || !g_str_has_prefix(rest, "/ws/waterfall")) { why = "not here"; }
  else if (!same_origin(msg)) { why = "another origin"; }
  else if (!skim_srv_visits_may(r->visits, msg)) { why = "login"; }        /* the station's own word for it */
  else if (!skim_srv_up_shares(r->up, call)) { why = "the station does not share its waterfall now"; }
  else if (g_hash_table_size(r->chans) >= CHANS_MAX) { why = "busy"; }
  else {
    guint users = 0, per_ip = 0;
    if (skim_srv_up_caps(r->up, call, &users, &per_ip) &&
        ((users && count(r, NULL, call, TRUE) >= users) ||
         (per_ip && count(r, who, call, TRUE) >= WS_PER_WINDOW * per_ip))) {
      why = "busy";
    }
  }
  if (why) {
    soup_websocket_connection_close(ws, SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION, why);
    g_free(addr);
    g_free(who);
    g_free(rest);
    return;
  }
  Chan *c = g_new0(Chan, 1);
  c->id = ++r->next ? r->next : ++r->next;
  c->r = r;
  c->ws = TRUE;
  g_strlcpy(c->call, call, sizeof(c->call));
  c->addr = addr;
  c->who = who;
  c->path = g_strdup(path);
  c->vws = g_object_ref(ws);
  c->born = g_get_monotonic_time();
  GSocket *sock = soup_server_message_get_socket(msg);
  c->sock = sock ? g_object_ref(sock) : NULL;
  c->meter.got = TRUE;                           /* from here on */
  skim_srv_meter_ok(&c->meter, c->sock, UNFRAMED_MAX);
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
  c->visit = skim_srv_visits_token(r->visits, msg);
  skim_srv_visits_watch(r->visits, c->visit, c, call);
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
    if (skim_up_u64_field(j, strlen(j), "s", &st) && st >= 200 && st < 600) { c->status = (guint)st; }
    skim_up_str_field(j, strlen(j), "t", type, sizeof(type));
    if (type[0] && !strpbrk(type, "\r\n\"")) { g_strlcpy(c->type, type, sizeof(c->type)); }
    char enc[8] = "";
    guint64 plain = 0;
    skim_up_str_field(j, strlen(j), "e", enc, sizeof(enc));
    if (c->gz && strcmp(enc, "gzip") == 0) {     /* asked for alone */
      c->plain = skim_up_u64_field(j, strlen(j), "u", &plain) && plain ? plain : 1;
    }
    g_free(j);
    break;
  }
  case SKIM_UP_R_BODY:
    if (c->ws || !c->msg) { break; }
    if (c->body->len + n > SKIM_UP_R_BODY_MAX) {
      tell(r, c, SKIM_UP_R_CLOSE, NULL, 0);
      http_finish(c, 502, "text/plain", g_strdup("the station's answer is too long\n"));
      http_drop(r, id, call);
      break;
    }
    g_byte_array_append(c->body, d, (guint)n);
    break;
  case SKIM_UP_R_END:
    if (c->ws || !c->msg) { break; }
    http_finish(c, c->status ? c->status : 502, c->type, NULL);
    http_drop(r, id, call);
    break;
  case SKIM_UP_R_WS_TXT:
  case SKIM_UP_R_WS_BIN:
    if (c->ws && c->vws && soup_websocket_connection_get_state(c->vws) == SOUP_WEBSOCKET_STATE_OPEN) {
      if (kind == SKIM_UP_R_WS_TXT) {
        char *t = g_strndup((const char *)d, n);
        soup_websocket_connection_send_text(c->vws, t);
        g_free(t);
      } else if (skim_srv_sock_takes(c->sock, &c->deaf_at)) {     /* a row it cannot take now: left out */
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
    http_drop(r, id, call);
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
  files_drop(r, call);
}

/* Every few seconds: the requests a station was never asked in time, the
 * viewers that do not read or send a message without an end. */
static gboolean sweep(gpointer data) {
  SkimSrvRelay *r = data;
  const gint64 now = g_get_monotonic_time();
  GPtrArray *late = g_ptr_array_new();
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, r->chans);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    Chan *c = v;
    const gboolean over = c->ws ? !skim_srv_meter_ok(&c->meter, c->sock, UNFRAMED_MAX) ||
                                    (!skim_srv_sock_takes(c->sock, &c->deaf_at) && now - c->deaf_at > DEAF_S * G_USEC_PER_SEC)
                                : c->req && now - c->born > HTTP_WAIT_S * G_USEC_PER_SEC;
    if (over) { g_ptr_array_add(late, k); }
  }
  for (guint i = 0; i < late->len; i++) {
    Chan *c = g_hash_table_lookup(r->chans, late->pdata[i]);
    if (!c) { continue; }
    if (c->ws) {
      g_message("relay: %s's waterfall to %s let go: %s", c->call, c->addr, c->deaf_at ? "it does not read" : "a message without an end");
      tell(r, c, SKIM_UP_R_CLOSE, NULL, 0);
    } else if (c->msg) {
      http_finish(c, 504, "text/plain", g_strdup("the station has too much to answer now\n"));
    }
    g_hash_table_remove(r->chans, late->pdata[i]);
  }
  g_ptr_array_free(late, TRUE);
  return G_SOURCE_CONTINUE;
}

void skim_srv_relay_managers(SkimSrvRelay *r, gboolean (*is)(SoupServerMessage *msg, gpointer user), gpointer user) {
  r->manager = is;
  r->manager_user = user;
}

guint skim_srv_relay_viewers(SkimSrvRelay *r) { return count(r, NULL, NULL, TRUE); }

SkimSrvRelay *skim_srv_relay_new(SoupServer *srv, SkimSrvUp *up, SkimSrvWeb *web, SkimSrvVisits *visits) {
  SkimSrvRelay *r = g_new0(SkimSrvRelay, 1);
  r->up = up;
  r->web = web;
  r->visits = visits;
  r->chans = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, chan_free);
  r->files = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, file_free);
  r->ws_paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  r->srv = srv;
  r->tick = g_timeout_add_seconds(5, sweep, r);
  /* the sockets: a handler a sharing station (/rx/CALL/ws/waterfall, skim_srv_relay_station)
   * — one path with both kinds of handler makes libsoup answer a GET 400, and it
   * takes a path by its beginning: /rx/CALL/ws was /rx/CALL/wspr-palette.js too */
  soup_server_add_handler(srv, "/rx", on_http, r, NULL);
  skim_srv_web_short_bodies(srv, "/rx");
  return r;
}

void skim_srv_relay_station(SkimSrvRelay *r, const char *call, gboolean shares) {
  files_drop(r, call);                           /* a session in place of another one */
  char *p = g_strdup_printf("/rx/%s/ws/waterfall", call);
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
  g_source_remove(r->tick);
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, r->ws_paths);
  while (g_hash_table_iter_next(&it, &k, NULL)) { soup_server_remove_handler(r->srv, k); }
  g_hash_table_destroy(r->ws_paths);
  g_hash_table_destroy(r->chans);
  g_hash_table_destroy(r->files);
  g_free(r);
}
