/* web.c — see web.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "web.h"

#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <string.h>
#include <zlib.h>

#include "json.h"
#include "manager.h"

#define WEB_RES "/ionospotter/web"

/* What one client may hold (docs/WEB-SECURITY.md, the audit of 2026-12-03:
 * the server read any body whole before looking at it, kept half-open
 * connections for ever, and let anyone take every waterfall seat). */
#define CONN_MAX        1024      /* connections at once                    */
#define CONN_PER_IP     24        /* … from one address (loopback: no limit) */
#define CONN_HEAD_S     15        /* a request read whole within this       */
#define CONN_LIFE_S     120       /* any answer out within this (not a WS)  */
#define WS_PER_WINDOW   3         /* sockets a window may hold: the waterfall, a fast
                                   * receiver, one being replaced — × [access] per_ip
                                   * from one address outside (2026-12-09: no fixed cap) */
#define BODY_MAX        (1u << 20)   /* a manager's form                    */
#define BODY_VISITOR    256
#define BODY_PTT        64          /* {"tx":false} and some spaces          */
#define BODY_MANAGER    1024
#define BODY_VIEW       8192        /* the map's view for [link]             */
#define BANNER_MAX      (4u << 20)

/* The page's seats ([access], Dan 2026-12-04): a seat is one window of the
 * page (its id from the page, X-Sk-Seat or ?seat=) of a client from
 * outside; it lives while the page asks (every 2 s) or a waterfall socket
 * of it is open. */
#define SEAT_IDLE_S     30        /* not asked for this long: the seat is free  */
#define SEAT_ID_MAX     40
#define SEAT_WANT_S     30        /* refused as full this recently: someone waits */
#define SEAT_CUT_KEEP_S 3600      /* a seat whose time ran out is told so this long */
#define SEAT_MAX        4096

typedef struct {
  GSocketConnection *c;
  char              *ip;
  gint64             at;           /* monotonic µs, accepted                 */
  gboolean           read, ws, loop, cut;
} Conn;

struct _SkimHdWeb {
  char          *relay_key;            /* [server] waterfall: the uplink's own (uplink.c) */
  SoupServer    *srv;
  GSocketService *svc;
  GSocketService *svc_tls;          /* [status] https_port: the same page over TLS */
  GTlsCertificate *cert;
  GHashTable    *conns;                /* "ip|port" → Conn                   */
  GHashTable    *per_ip;               /* ip → guint (connections, boxed)    */
  GHashTable    *ws_ip;                /* ip → guint (waterfall sockets)     */
  guint          sweep;
  GPtrArray     *nets;                 /* GInetAddressMask                   */
  SkimHdWebHooks hooks;
  SkimHdVisitors *vis;                 /* sign-in on; NULL = off             */
  SkimHdManager *mgr;                  /* the manager's password; NULL = none may manage */
  GPtrArray     *free_nets;            /* [visitors] free_from               */
  GPtrArray     *ptt_nets;             /* POST /api/ptt: the local network   */
  char          *banner_dir;           /* the page's picture: <dir>/banner.img */
  char          *banner_text;          /* [page] banner_text                 */
  char          *link_json;            /* GET /api/link                      */
  char          *link_ancestors;       /* link.html's frame-ancestors; NULL = none */
  SkimHdWebAccess acc;                 /* [access]; all 0 = no seats kept     */
  GHashTable    *seats;                /* "ipkey#id" → Seat                  */
  GHashTable    *seat_cut;             /* "ipkey#id" → gint64 when its time ran out */
  GHashTable    *online;               /* "ipkey#id" → gint64 its last status.json (OPs) */
  gint64         want_at;              /* the last refusal as full (seat clock) */
  gint64         skew;                 /* the gate's hand on the seats' clock */
  GHashTable    *db_ip;                /* ip → DbRate: the database's questions */
  gint64         db_min;               /* this minute (monotonic s / 60)      */
  guint          db_all;               /* questions from outside this minute  */
  GHashTable    *defers;               /* SkimHdWebDefer* waiting (a set)     */
};

typedef struct { gint64 min; guint n, busy; } DbRate;

struct _SkimHdWebDefer {
  SkimHdWeb         *w;                /* NULL: the web went meanwhile          */
  SoupServerMessage *msg;
  char              *ip;
  guint              status;
  char              *body;
  gboolean           mgr;              /* a manager's question: never gzip'd   */
};

typedef struct {
  char      *ipkey;
  gint64     first, last;              /* seat clock, s                       */
  GPtrArray *ws;                       /* its waterfall sockets (refs)        */
} Seat;

/* An IPv4 client on a dual-stack socket shows as ::ffff:a.b.c.d. */
static GInetAddress *unmapped(GInetAddress *a) {
  if (g_inet_address_get_family(a) != G_SOCKET_FAMILY_IPV6) { return g_object_ref(a); }
  const guint8 *b = g_inet_address_to_bytes(a);
  static const guint8 PFX[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
  if (memcmp(b, PFX, 12) != 0) { return g_object_ref(a); }
  return g_inet_address_new_from_bytes(b + 12, G_SOCKET_FAMILY_IPV4);
}

static GPtrArray *nets_parse(const char *const *list) {
  GPtrArray *nets = g_ptr_array_new_with_free_func(g_object_unref);
  for (const char *const *n = list; n && *n; n++) {
    GError *err = NULL;
    GInetAddressMask *m = g_inet_address_mask_new_from_string(*n, &err);
    if (m) {
      g_ptr_array_add(nets, m);
    } else {
      g_warning("web: settings_from \"%s\": %s — ignored", *n, err->message);
      g_clear_error(&err);
    }
  }
  return nets;
}

static gboolean allowed(GPtrArray *nets, GInetAddress *addr) {
  if (!addr) { return FALSE; }
  GInetAddress *a = unmapped(addr);
  gboolean ok = FALSE;
  for (guint i = 0; i < nets->len && !ok; i++) {
    ok = g_inet_address_mask_matches(nets->pdata[i], a);
  }
  g_object_unref(a);
  return ok;
}

gboolean skim_hd_web_addr_allowed(const char *const *nets, GInetAddress *addr) {
  GPtrArray *n = nets_parse(nets);
  const gboolean ok = allowed(n, addr);
  g_ptr_array_unref(n);
  return ok;
}

static void reply(SoupServerMessage *msg, guint status, const char *type, char *body) {
  SoupMessageHeaders *h = soup_server_message_get_response_headers(msg);
  soup_message_headers_replace(h, "Cache-Control", "no-store");
  soup_server_message_set_status(msg, status, NULL);
  if (!body) { body = g_strdup(""); }
  soup_server_message_set_response(msg, type, SOUP_MEMORY_TAKE, body, strlen(body));
}

/* ---- gzip (Dan, 2026-12-06: the statistics were 0.7–1 MB of JSON on a slow
 * link; gzip takes them to ~3 %) ----------------------------------------------
 * Only what anyone who may see the page gets — the data (status, stats,
 * spots, …), the database's answers and the page's own files — never a
 * manager's endpoint (the config, the log): a compressed answer that holds
 * a secret beside words an attacker put in it leaks the secret by its size
 * (BREACH). gzip and not brotli: a browser asks for br only over HTTPS, the
 * LAN's plain http gets gzip, and zlib is linked already. X-Sk-Length tells
 * the page the length unpacked (its progress bar reads unpacked bytes). */
#define GZ_MIN 1024                                /* smaller: not worth a header */

static gboolean gzip_wanted(SoupServerMessage *msg) {
  const char *ae = soup_message_headers_get_list(soup_server_message_get_request_headers(msg),
                                                 "Accept-Encoding");
  if (!ae) { return FALSE; }
  GSList *no = NULL;
  GSList *ok = soup_header_parse_quality_list(ae, &no);
  gboolean yes = FALSE;
  for (GSList *l = ok; l && !yes; l = l->next) {
    yes = g_ascii_strcasecmp(l->data, "gzip") == 0 || strcmp(l->data, "*") == 0;
  }
  for (GSList *l = no; l && yes; l = l->next) { yes = g_ascii_strcasecmp(l->data, "gzip") != 0; }
  soup_header_free_list(ok);
  soup_header_free_list(no);
  return yes;
}

/* data packed as gzip at a level, NULL if zlib refused */
static GBytes *gzip_pack(const void *data, gsize n, int level) {
  z_stream z = { 0 };
  if (deflateInit2(&z, level, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) { return NULL; }
  const uLong cap = deflateBound(&z, (uLong)n);
  guint8 *out = g_malloc(cap);
  z.next_in = (Bytef *)data;
  z.avail_in = (uInt)n;
  z.next_out = out;
  z.avail_out = (uInt)cap;
  const int rc = deflate(&z, Z_FINISH);
  const gsize len = z.total_out;
  deflateEnd(&z);
  if (rc != Z_STREAM_END) {
    g_free(out);
    return NULL;
  }
  return g_bytes_new_take(g_realloc(out, len ? len : 1), len);
}

/* The response's body packed, if the client takes gzip and it pays; a
 * packed copy (static files) may be given. Vary always: a cache in between
 * must not hand one client's packed answer to another that takes none. */
static void gzip_body(SoupServerMessage *msg, GBytes *packed) {
  SoupMessageHeaders *h = soup_server_message_get_response_headers(msg);
  soup_message_headers_append(h, "Vary", "Accept-Encoding");
  SoupMessageBody *mb = soup_server_message_get_response_body(msg);
  if (!gzip_wanted(msg) || !mb || mb->length < GZ_MIN) { return; }
  GBytes *raw = soup_message_body_flatten(mb);
  gsize n = 0;
  const void *data = g_bytes_get_data(raw, &n);
  GBytes *z = packed ? g_bytes_ref(packed) : gzip_pack(data, n, 6);
  if (z && g_bytes_get_size(z) < n) {
    char len[24];
    g_snprintf(len, sizeof(len), "%" G_GSIZE_FORMAT, n);
    soup_message_headers_replace(h, "X-Sk-Length", len);
    soup_message_headers_replace(h, "Content-Encoding", "gzip");
    soup_message_body_truncate(mb);
    soup_message_body_append_bytes(mb, z);
  }
  if (z) { g_bytes_unref(z); }
  g_bytes_unref(raw);
}

static void reply_error(SoupServerMessage *msg, guint status, const char *what) {
  char *esc = skim_json_str(what);                 /* JSON's escapes, UTF-8 kept */
  reply(msg, status, "application/json", g_strdup_printf("{\"error\":\"%s\"}", esc));
  g_free(esc);
}

static const char *type_of(const char *path) {
  /* .mjs: a module (ONNX Runtime Web's, the CW palette's CWformer) — a
   * module script under any other type is refused by the browser */
  if (g_str_has_suffix(path, ".js") || g_str_has_suffix(path, ".mjs")) { return "text/javascript; charset=utf-8"; }
  if (g_str_has_suffix(path, ".json")) { return "application/json"; }
  if (g_str_has_suffix(path, ".wasm")) { return "application/wasm"; }
  if (g_str_has_suffix(path, ".onnx")) { return "application/octet-stream"; }
  if (g_str_has_suffix(path, ".css")) { return "text/css; charset=utf-8"; }
  if (g_str_has_suffix(path, ".svg")) { return "image/svg+xml"; }
  if (g_str_has_suffix(path, ".woff2")) { return "font/woff2"; }
  if (g_str_has_suffix(path, ".bin")) { return "application/octet-stream"; }
  return "text/html; charset=utf-8";
}

/* The page: index.html's <!--admin-->…<!--/admin--> parts (Settings, Log)
 * go only to a client that may change settings — the others never get them,
 * not even hidden. */
/* static files never change while the process runs: each packed once
 * (index.html twice — the manager's page and the others') */
static GHashTable *gz_cache;

/* not what is packed already, nor the CW palette's CWformer model (34 MB,
 * 12 % smaller packed: not worth keeping a copy in memory); its WebAssembly
 * goes packed (15 MB → 4.5 MB) */
static gboolean packs(const char *path) {
  return !g_str_has_suffix(path, ".bin") && !g_str_has_suffix(path, ".png") && !g_str_has_suffix(path, ".jpg") &&
         !g_str_has_suffix(path, ".woff2") && !g_str_has_suffix(path, ".onnx");
}

static void serve_gzip(SoupServerMessage *msg, const char *path, gboolean admin) {
  if (!packs(path)) { return; }
  SoupMessageBody *mb = soup_server_message_get_response_body(msg);
  if (!gzip_wanted(msg) || !mb || mb->length < GZ_MIN) {
    soup_message_headers_append(soup_server_message_get_response_headers(msg), "Vary", "Accept-Encoding");
    return;
  }
  if (!gz_cache) { gz_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref); }
  char *key = g_strdup_printf("%c%s", admin ? 'm' : 'p', path);
  GBytes *z = g_hash_table_lookup(gz_cache, key);
  if (!z) {
    GBytes *raw = soup_message_body_flatten(mb);
    /* a big file at level 1: the CW palette's WebAssembly (15 MB, packed
     * once, on the main loop) takes 0.18 s for 4.5 MB instead of 0.6 s for
     * 3.8 MB; data answers (gzip_body) stay at 6 */
    const gsize n = g_bytes_get_size(raw);
    z = gzip_pack(g_bytes_get_data(raw, NULL), n, n > (4u << 20) ? 1 : 6);
    g_bytes_unref(raw);
    if (z) { g_hash_table_insert(gz_cache, g_strdup(key), z); }
  }
  g_free(key);
  gzip_body(msg, z);
}

static gboolean serve_static(SoupServerMessage *msg, const char *path, gboolean admin) {
  if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) { path = "/index.html"; }
  if (strstr(path, "..")) { return FALSE; }
  char *res = g_strconcat(WEB_RES, path, NULL);
  GBytes *b = g_resources_lookup_data(res, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
  g_free(res);
  if (!b) { return FALSE; }
  soup_server_message_set_status(msg, SOUP_STATUS_OK, NULL);
  /* never from the browser's cache: a page that reloads itself for a new
     version (app.js newVersion) must get that version's files */
  soup_message_headers_replace(soup_server_message_get_response_headers(msg), "Cache-Control", "no-cache");
  if (strcmp(path, "/index.html") == 0 && !admin) {
    GString *o = g_string_new_len(g_bytes_get_data(b, NULL), (gssize)g_bytes_get_size(b));
    for (char *a; (a = strstr(o->str, "<!--admin-->"));) {
      char *e = strstr(a, "<!--/admin-->");
      const gsize from = (gsize)(a - o->str);
      g_string_erase(o, (gssize)from, e ? (gssize)(e - a) + 13 : -1);
    }
    const gsize len = o->len;
    soup_server_message_set_response(msg, type_of(path), SOUP_MEMORY_TAKE, g_string_free(o, FALSE), len);
  } else {
    /* the resource's own bytes, not a copy (the CWformer model is 34 MB) */
    soup_message_headers_replace(soup_server_message_get_response_headers(msg), "Content-Type", type_of(path));
    SoupMessageBody *mb = soup_server_message_get_response_body(msg);
    soup_message_body_truncate(mb);
    soup_message_body_append_bytes(mb, b);
  }
  g_bytes_unref(b);
  serve_gzip(msg, path, admin);
  return TRUE;
}

/* A request a proxy forwarded: its address is the proxy's (127.0.0.1 for one
 * on this machine), not the client's — never trusted as a local one. */
static gboolean via_proxy(SoupServerMessage *msg) {
  SoupMessageHeaders *h = soup_server_message_get_request_headers(msg);
  return soup_message_headers_get_one(h, "X-Forwarded-For") ||
         soup_message_headers_get_one(h, "Forwarded") ||
         soup_message_headers_get_one(h, "X-Real-IP") || soup_message_headers_get_one(h, "Via");
}

/* The Host the browser asked for is this machine — an address, localhost or
 * its own name — and not some domain a page made point here (DNS rebinding:
 * a site that resolves its name to 127.0.0.1 would otherwise be "this page"
 * to the Origin check, with the client address local). */
static gboolean host_ok(SoupServerMessage *msg) {
  const char *host = soup_message_headers_get_one(soup_server_message_get_request_headers(msg), "Host");
  if (!host || !host[0]) { return TRUE; }                       /* HTTP/1.0, curl -0 */
  char *h = g_strdup(host);
  if (h[0] == '[') {                                            /* [::1]:8074        */
    char *e = strchr(h, ']');
    if (e) { *e = '\0'; memmove(h, h + 1, strlen(h)); }
  } else {
    char *c = strrchr(h, ':');
    if (c && strchr(h, ':') == c) { *c = '\0'; }
  }
  const char *me = g_get_host_name();
  gboolean ok = g_hostname_is_ip_address(h) || g_ascii_strcasecmp(h, "localhost") == 0 ||
                g_ascii_strcasecmp(h, me) == 0;
  static const char *const SFX[] = { ".local", ".lan", ".home", ".localdomain", ".home.arpa", NULL };
  for (const char *const *x = SFX; !ok && *x; x++) {
    char *full = g_strconcat(me, *x, NULL);
    ok = g_ascii_strcasecmp(h, full) == 0;
    g_free(full);
  }
  g_free(h);
  return ok;
}

/* May this client sign in as the manager? Its address in settings_from, not
 * through a proxy, and asking for this machine by an address or its name. */
static gboolean addr_ok(SkimHdWeb *w, SoupServerMessage *msg) {
  GSocketAddress *sa = soup_server_message_get_remote_address(msg);
  GInetAddress *a = G_IS_INET_SOCKET_ADDRESS(sa)
                        ? g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(sa))
                        : NULL;
  return allowed(w->nets, a) && !via_proxy(msg) && host_ok(msg);
}

/* A cookie's value by name, or NULL. */
static char *cookie_named(SoupServerMessage *msg, const char *name) {
  const char *c = soup_message_headers_get_list(soup_server_message_get_request_headers(msg), "Cookie");
  if (!c) { return NULL; }
  char *out = NULL, *pfx = g_strconcat(name, "=", NULL);
  char **parts = g_strsplit(c, ";", -1);
  for (char **p = parts; *p && !out; p++) {
    const char *x = g_strstrip(*p);
    if (g_str_has_prefix(x, pfx)) { out = g_strdup(x + strlen(pfx)); }
  }
  g_strfreev(parts);
  g_free(pfx);
  return out;
}

/* Signed in with the manager's password (a valid skm cookie)? */
static gboolean session_ok(SkimHdWeb *w, SoupServerMessage *msg) {
  if (!w->mgr) { return FALSE; }
  skim_hd_manager_refresh(w->mgr);
  char *t = cookie_named(msg, SKIM_MGR_COOKIE);
  const gboolean ok = t && skim_hd_manager_session_ok(w->mgr, t, g_get_real_time() / G_USEC_PER_SEC);
  g_free(t);
  return ok;
}

/* May this client manage the skimmer (Settings, Log, the config, POSTs)?
 * From an address that may, and signed in with the manager's password. */
static gboolean client_allowed(SkimHdWeb *w, SoupServerMessage *msg) {
  return addr_ok(w, msg) && session_ok(w, msg);
}

/* A browser's request another site made (Sec-Fetch-Site: cross-site or
 * same-site — a page of another port or name): never one that manages, nor
 * one of the costly managers' GETs (an <img> on any page opened on this
 * machine could call the LAN search). A request without the header (curl,
 * an old browser) is judged by the other rules. */
static gboolean fetch_foreign(SoupServerMessage *msg) {
  const char *s = soup_message_headers_get_one(soup_server_message_get_request_headers(msg),
                                               "Sec-Fetch-Site");
  return s && strcmp(s, "same-origin") != 0 && strcmp(s, "none") != 0;
}

/* ---- visitors (visitors.h) ------------------------------------------------------ */

static GInetAddress *remote(SoupServerMessage *msg) {
  GSocketAddress *sa = soup_server_message_get_remote_address(msg);
  return G_IS_INET_SOCKET_ADDRESS(sa) ? g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(sa))
                                      : NULL;
}

/* The client's address as text (an IPv4 one without ::ffff:). */
static char *remote_text(SoupServerMessage *msg) {
  GInetAddress *a = remote(msg);
  if (!a) { return g_strdup("?"); }
  GInetAddress *u = unmapped(a);
  char *t = g_inet_address_to_string(u);
  g_object_unref(u);
  return t;
}

/* What a proxy says it forwarded for: X-Forwarded-For's last entry (the
 * one the proxy itself added), else X-Real-IP; NULL without either. Its
 * word only — for the log, never for a decision. */
static char *forwarded_for(SoupServerMessage *msg) {
  SoupMessageHeaders *h = soup_server_message_get_request_headers(msg);
  const char *x = soup_message_headers_get_list(h, "X-Forwarded-For");
  if (!x) { x = soup_message_headers_get_one(h, "X-Real-IP"); }
  if (!x) { return NULL; }
  const char *c = strrchr(x, ',');
  char *t = g_strndup(c ? c + 1 : x, 64);
  return g_strstrip(t);
}

/* The sign-in cookie's value — or the same token in X-Sk-Visitor: the map in
 * another application's frame (linkmap.html, docs/LINK.md) gets no
 * SameSite=Strict cookie. Another site's script cannot send the header (it
 * would need CORS, which no answer here gives) — or NULL. */
static char *cookie_token(SoupServerMessage *msg) {
  char *t = cookie_named(msg, SKIM_VIS_COOKIE);
  if (t) { return t; }
  const char *h = soup_message_headers_get_one(soup_server_message_get_request_headers(msg), "X-Sk-Visitor");
  return h && h[0] && strlen(h) <= 200 ? g_strdup(h) : NULL;
}

/* Is this client at home? A manager, or an address in free_from not
 * through a proxy. */
static gboolean client_local(SkimHdWeb *w, SoupServerMessage *msg, gboolean admin) {
  return admin || (w->free_nets && !via_proxy(msg) && allowed(w->free_nets, remote(msg)));
}

/* A viewer an IonoSpotter Server passes on (docs/SERVER.md "The waterfall
 * through the server"): this process's uplink asks from this machine, with
 * the viewer's address in X-Forwarded-For and the relay's key — a random
 * key made at each start that never leaves the process. Such a viewer needs
 * no sign-in here (it signed in at the server, which logs it —
 * docs/SERVER.md "Visitors"), and stays a visitor from outside in
 * everything else: through a proxy, so never at home, never a manager. */
static gboolean relayed(SkimHdWeb *w, SoupServerMessage *msg) {
  if (!w->relay_key || !via_proxy(msg)) { return FALSE; }
  const char *k = soup_message_headers_get_one(soup_server_message_get_request_headers(msg), "X-Sk-Relay");
  const gsize n = strlen(w->relay_key);
  if (!k || strlen(k) != n) { return FALSE; }
  guint8 d = 0;
  for (gsize i = 0; i < n; i++) { d |= (guint8)(k[i] ^ w->relay_key[i]); }
  GSocketAddress *sa = soup_server_message_get_remote_address(msg);
  const gboolean lo = G_IS_INET_SOCKET_ADDRESS(sa) &&
                      g_inet_address_get_is_loopback(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(sa)));
  return d == 0 && lo;
}

/* Needs this client no sign-in? One at home — or sign-in off, or a viewer
 * the IonoSpotter Server passes on. */
static gboolean visitor_free(SkimHdWeb *w, SoupServerMessage *msg, gboolean admin) {
  return !w->vis || client_local(w, msg, admin) || relayed(w, msg);
}

/* The signed-in visitor's token (and call), or NULL. */
static char *visitor_token(SkimHdWeb *w, SoupServerMessage *msg, char *call) {
  char *t = cookie_token(msg);
  if (t && !skim_hd_visitors_check(w->vis, t, g_get_real_time() / G_USEC_PER_SEC, call)) {
    g_clear_pointer(&t, g_free);
  }
  return t;
}

/* May this client have the data? A free one, or a signed-in visitor (its
 * visit kept open). */
static gboolean may_see(SkimHdWeb *w, SoupServerMessage *msg, gboolean admin) {
  if (visitor_free(w, msg, admin)) { return TRUE; }
  char call[SKIM_VIS_CALL_MAX + 1];
  char *t = visitor_token(w, msg, call);
  if (!t) { return FALSE; }
  char *addr = remote_text(msg), *fwd = forwarded_for(msg);
  skim_hd_visitors_seen(w->vis, t, call, addr, fwd, g_get_real_time() / G_USEC_PER_SEC);
  g_free(addr);
  g_free(fwd);
  g_free(t);
  return TRUE;
}

static void reply(SoupServerMessage *msg, guint status, const char *type, char *body);
static void reply_error(SoupServerMessage *msg, guint status, const char *what);
static const char *origin_refused(SoupServerMessage *msg);
static const char *ptt_refused(SkimHdWeb *w, SoupServerMessage *msg);
static void db_get(SkimHdWeb *w, SoupServerMessage *msg, const char *what, GHashTable *query, gboolean admin);

/* ---- the seats ([access]) ----------------------------------------------------------
 * Who from outside may watch at once: per_ip windows from one address (a
 * proxy's visitors by its word, as the waterfall's sockets), users in all,
 * each at most max_min minutes (0 = no limit) — busy_min while the page is
 * full and someone waits, the oldest seat first. A manager and a client at
 * home (free_from) take no seat. A refused window gets 429
 * {"error":"seat","why":"ip"|"full"|"time",…} and the page explains. */

static gboolean seats_on(const SkimHdWeb *w) {
  return w->acc.per_ip || w->acc.users || w->acc.max_min;
}
static gint64 seat_now(const SkimHdWeb *w) { return g_get_monotonic_time() / G_USEC_PER_SEC + w->skew; }

static void seat_free(gpointer data) {
  Seat *s = data;
  g_free(s->ipkey);
  g_ptr_array_unref(s->ws);
  g_free(s);
}

/* the address a seat counts under: the client's, and a proxy's word */
static char *seat_ipkey(SoupServerMessage *msg) {
  char *a = remote_text(msg), *f = forwarded_for(msg);
  char *k = g_strdup_printf("%s|%s", a, f ? f : "");
  g_free(a);
  g_free(f);
  return k;
}

/* the window's id: letters, digits, - and _ only; none = one for the address */
static char *seat_key(SoupServerMessage *msg, GHashTable *query, const char *ipkey) {
  const char *id = soup_message_headers_get_one(soup_server_message_get_request_headers(msg), "X-Sk-Seat");
  if (!id && query) { id = g_hash_table_lookup(query, "seat"); }
  gboolean ok = id && id[0] && strlen(id) <= SEAT_ID_MAX;
  for (const char *c = id; ok && *c; c++) { ok = g_ascii_isalnum(*c) || *c == '-' || *c == '_'; }
  return g_strdup_printf("%s#%s", ipkey, ok ? id : "-");
}

/* OPs (Dan, 2026-12-08: "online operátoři / uživatelé aktuálně připojení"):
 * the page's windows that asked for status.json in the last 15 s — every
 * open page does each second or two, a manager's and the LAN's too; one an
 * id (X-Sk-Seat) and address, or one an address without an id. */
#define ONLINE_S 15
static guint online_note(SkimHdWeb *w, SoupServerMessage *msg, GHashTable *query) {
  const gint64 now = g_get_monotonic_time() / G_USEC_PER_SEC;
  char *ip = seat_ipkey(msg);
  char *k = seat_key(msg, query, ip);
  g_free(ip);
  if (g_hash_table_size(w->online) < 8192) {
    g_hash_table_replace(w->online, k, g_memdup2(&now, sizeof(now)));
  } else {
    g_free(k);
  }
  GHashTableIter it;
  gpointer key, val;
  guint n = 0;
  g_hash_table_iter_init(&it, w->online);
  while (g_hash_table_iter_next(&it, &key, &val)) {
    if (now - *(gint64 *)val > ONLINE_S) { g_hash_table_iter_remove(&it); } else { n++; }
  }
  return n;
}

/* its time is up: told so from now on, its sockets closed */
static void seat_cut(SkimHdWeb *w, const char *key, gint64 now) {
  Seat *s = g_hash_table_lookup(w->seats, key);
  if (!s) { return; }
  if (g_hash_table_size(w->seat_cut) > SEAT_MAX) { g_hash_table_remove_all(w->seat_cut); }
  gint64 *t = g_new(gint64, 1);
  *t = now;
  g_hash_table_replace(w->seat_cut, g_strdup(key), t);
  GPtrArray *ws = g_ptr_array_ref(s->ws);
  g_hash_table_remove(w->seats, key);
  for (guint i = 0; i < ws->len; i++) {
    if (soup_websocket_connection_get_state(ws->pdata[i]) == SOUP_WEBSOCKET_STATE_OPEN) {
      soup_websocket_connection_close(ws->pdata[i], SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION, "seat:time");
    }
  }
  g_ptr_array_unref(ws);
}

static gint64 seat_limit_s(const SkimHdWeb *w, gboolean busy) {
  const gint64 all = (gint64)w->acc.max_min * 60, b = (gint64)w->acc.busy_min * 60;
  if (busy && b && (!all || b < all)) { return b; }
  return all;
}

/* full, and someone was turned away a moment ago */
static gboolean seats_busy(const SkimHdWeb *w, gint64 now) {
  return w->acc.users && g_hash_table_size(w->seats) >= w->acc.users && w->want_at &&
         now - w->want_at < SEAT_WANT_S;
}

/* Every second: idle seats go, a seat over its time is cut; full with
 * someone waiting, the oldest seat over busy_min makes room. */
static void seats_sweep(SkimHdWeb *w) {
  if (!w->seats) { return; }
  const gint64 now = seat_now(w);
  const gint64 all = seat_limit_s(w, FALSE);
  GPtrArray *cut = g_ptr_array_new_with_free_func(g_free);
  const char *oldest = NULL;
  gint64 oldest_t = G_MAXINT64;
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, w->seats);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    Seat *s = v;
    if (s->ws->len) { s->last = now; }
    if (now - s->last >= SEAT_IDLE_S) {
      g_hash_table_iter_remove(&it);
    } else if (all && now - s->first >= all) {
      g_ptr_array_add(cut, g_strdup(k));
    } else if (s->first < oldest_t) {
      oldest_t = s->first;
      oldest = k;
    }
  }
  const gint64 busy = seat_limit_s(w, TRUE);
  if (oldest && busy && busy != all && seats_busy(w, now) && now - oldest_t >= busy) {
    g_ptr_array_add(cut, g_strdup(oldest));
  }
  for (guint i = 0; i < cut->len; i++) { seat_cut(w, cut->pdata[i], now); }
  g_ptr_array_unref(cut);
  g_hash_table_iter_init(&it, w->seat_cut);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    if (now - *(gint64 *)v >= SEAT_CUT_KEEP_S) { g_hash_table_iter_remove(&it); }
  }
}

/* The window's seat, taken or kept: its key (free it), or NULL and *why. A
 * client that takes none (a manager, at home, no limits) gets "" back. */
static char *seat_take(SkimHdWeb *w, SoupServerMessage *msg, GHashTable *query, gboolean admin,
                       const char **why) {
  *why = NULL;
  if (!seats_on(w) || client_local(w, msg, admin)) { return g_strdup(""); }
  const gint64 now = seat_now(w);
  char *ipkey = seat_ipkey(msg);
  char *key = seat_key(msg, query, ipkey);
  Seat *s = g_hash_table_lookup(w->seats, key);
  if (!s && g_hash_table_contains(w->seat_cut, key)) {
    *why = "time";
  } else if (!s) {
    guint mine = 0;
    GHashTableIter it;
    gpointer v;
    g_hash_table_iter_init(&it, w->seats);
    while (g_hash_table_iter_next(&it, NULL, &v)) { mine += strcmp(((Seat *)v)->ipkey, ipkey) == 0; }
    const guint all = g_hash_table_size(w->seats);
    if (w->acc.per_ip && mine >= w->acc.per_ip) {
      *why = "ip";
    } else if ((w->acc.users && all >= w->acc.users) || all >= SEAT_MAX) {
      *why = "full";
      w->want_at = now;
    } else {
      s = g_new0(Seat, 1);
      s->ipkey = g_strdup(ipkey);
      s->first = now;
      s->ws = g_ptr_array_new_with_free_func(g_object_unref);
      g_hash_table_replace(w->seats, g_strdup(key), s);
    }
  }
  if (s) { s->last = now; }
  g_free(ipkey);
  if (*why) { g_clear_pointer(&key, g_free); }
  return key;
}

/* 429 and what the page needs to explain it */
static void seat_refuse(SkimHdWeb *w, SoupServerMessage *msg, const char *why) {
  reply(msg, 429, "application/json",
        g_strdup_printf("{\"error\":\"seat\",\"why\":\"%s\",\"per_ip\":%u,\"users\":%u,"
                        "\"max_min\":%u,\"busy_min\":%u}", why, w->acc.per_ip, w->acc.users,
                        w->acc.max_min, w->acc.busy_min));
}

/* POST /api/seat leave=<id>: the window closed (the page's beacon) */
static void seat_leave(SkimHdWeb *w, SoupServerMessage *msg) {
  GBytes *bytes = soup_message_body_flatten(soup_server_message_get_request_body(msg));
  char *text = g_strndup(g_bytes_get_data(bytes, NULL), MIN(g_bytes_get_size(bytes), BODY_VISITOR));
  g_bytes_unref(bytes);
  GHashTable *form = text[0] ? soup_form_decode(text) : g_hash_table_new(g_str_hash, g_str_equal);
  g_free(text);
  const char *id = g_hash_table_lookup(form, "leave");
  if (id && w->seats) {
    GHashTable *q = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(q, (gpointer)"seat", (gpointer)id);
    char *ipkey = seat_ipkey(msg), *key = seat_key(msg, q, ipkey);
    Seat *s = g_hash_table_lookup(w->seats, key);
    if (s && !s->ws->len) { g_hash_table_remove(w->seats, key); }
    g_free(ipkey);
    g_free(key);
    g_hash_table_unref(q);
  }
  g_hash_table_unref(form);
  reply(msg, SOUP_STATUS_OK, "application/json", g_strdup("{}"));
}
static gboolean rate_ok(GHashTable *t, const char *ip, guint limit);
static GHashTable *signin_rate;          /* sign-ins a minute an address (10)  */

/* GET /api/visitor: must this client sign in, and as whom it is. */
static void visitor_get(SkimHdWeb *w, SoupServerMessage *msg, gboolean admin) {
  const gboolean fr = visitor_free(w, msg, admin);
  char call[SKIM_VIS_CALL_MAX + 1] = "";
  char *t = fr ? NULL : visitor_token(w, msg, call);
  reply(msg, SOUP_STATUS_OK, "application/json",
        g_strdup_printf("{\"login\":%s,\"free\":%s,\"need\":%s,\"call\":%s%s%s}",
                        w->vis ? "true" : "false", fr ? "true" : "false",
                        !fr && !t ? "true" : "false", t ? "\"" : "", t ? call : "null",
                        t ? "\"" : ""));
  g_free(t);
}

/* POST /api/visitor: call=… signs in, logout=1 signs out. Open to all (the
 * sign-in is for those not free), the same origin only. */
static void visitor_post(SkimHdWeb *w, SoupServerMessage *msg, gboolean admin) {
  const char *why = origin_refused(msg);
  if (why) {
    reply_error(msg, SOUP_STATUS_FORBIDDEN, why);
    return;
  }
  GBytes *bytes = soup_message_body_flatten(soup_server_message_get_request_body(msg));
  if (g_bytes_get_size(bytes) > 256) {
    g_bytes_unref(bytes);
    reply_error(msg, SOUP_STATUS_REQUEST_ENTITY_TOO_LARGE, "too long");
    return;
  }
  char *text = g_strndup(g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
  g_bytes_unref(bytes);
  GHashTable *form = text[0] ? soup_form_decode(text) : g_hash_table_new(g_str_hash, g_str_equal);
  g_free(text);
  SoupMessageHeaders *rh = soup_server_message_get_response_headers(msg);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  char *addr = remote_text(msg), *fwd = forwarded_for(msg);
  if (g_hash_table_lookup(form, "logout")) {
    char *t = cookie_token(msg);
    skim_hd_visitors_leave(w->vis, t, now);
    g_free(t);
    soup_message_headers_append(rh, "Set-Cookie", SKIM_VIS_COOKIE "=; Max-Age=0; Path=/; HttpOnly; SameSite=Strict");
    reply(msg, SOUP_STATUS_OK, "application/json",
          g_strdup_printf("{\"need\":%s}", visitor_free(w, msg, admin) ? "false" : "true"));
  } else {
    const char *typed = g_hash_table_lookup(form, "call");
    char call[SKIM_VIS_CALL_MAX + 1];
    const char *bad = NULL;
    if (!signin_rate) { signin_rate = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free); }
    /* through a proxy every visitor has its address: the proxy's word then
     * (forged without one, it only splits the count — the 300 in all stay) */
    char *key = g_strdup_printf("%s|%s", addr, fwd ? fwd : "");
    const gboolean rate = rate_ok(signin_rate, "*", 300) && rate_ok(signin_rate, key, 10);
    g_free(key);
    if (!rate) {
      reply_error(msg, 429, "too many sign-ins from this address — a minute, please");
    } else if (!skim_hd_visitor_call_ok(typed, call, &bad)) {
      skim_hd_visitors_failed(w->vis, now, addr, fwd, typed, bad);
      reply_error(msg, SOUP_STATUS_BAD_REQUEST, bad);
    } else {
      char *t = skim_hd_visitors_token(w->vis, call, now);
      char *ck = g_strdup_printf(SKIM_VIS_COOKIE "=%s; Max-Age=%d; Path=/; HttpOnly; SameSite=Strict",
                                 t, SKIM_VIS_MAX_AGE_S);
      soup_message_headers_append(rh, "Set-Cookie", ck);
      g_free(ck);
      if (!visitor_free(w, msg, admin)) { skim_hd_visitors_seen(w->vis, t, call, addr, fwd, now); }
      /* token=1: the map in a frame keeps it itself (cookie_token) */
      const gboolean tell = g_strcmp0(g_hash_table_lookup(form, "token"), "1") == 0;
      reply(msg, SOUP_STATUS_OK, "application/json",
            g_strdup_printf("{\"need\":false,\"call\":\"%s\"%s%s%s}", call, tell ? ",\"token\":\"" : "",
                            tell ? t : "", tell ? "\"" : ""));
      g_free(t);
    }
  }
  g_free(addr);
  g_free(fwd);
  g_hash_table_unref(form);
}

/* What every answer carries: no sniffing, no framing (the settings page
 * must not be clickjacked), nothing loaded from elsewhere — and the page's
 * sockets only to this server (ws:/wss: of the Host asked for; a Host of
 * other characters gets 'self' alone). ancestors: the pages that may frame
 * THIS answer (the link's bridge and its map, link_framed, in the applications of [link]
 * — skim_hd_web_set_link); NULL, every other answer: none. */
static void harden(SoupServerMessage *msg, const char *ancestors) {
  SoupMessageHeaders *h = soup_server_message_get_response_headers(msg);
  soup_message_headers_replace(h, "X-Content-Type-Options", "nosniff");
  /* X-Frame-Options knows no list of pages: the bridge goes without it, its
   * frame-ancestors below is what browsers go by */
  if (ancestors) {
    soup_message_headers_remove(h, "X-Frame-Options");
  } else {
    soup_message_headers_replace(h, "X-Frame-Options", "DENY");
  }
  soup_message_headers_replace(h, "Referrer-Policy", "no-referrer");
  const char *host = soup_message_headers_get_one(soup_server_message_get_request_headers(msg), "Host");
  const gboolean clean = host && host[0] && strlen(host) < 256 &&
                         strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:[]") ==
                             strlen(host);
  char *ws = clean ? g_strdup_printf(" ws://%s wss://%s", host, host) : g_strdup("");
  /* 'wasm-unsafe-eval': the CW palette's CWformer compiles ONNX Runtime
   * Web's WebAssembly (web/cwformer/vendor/, our own file) — it lets a page
   * compile wasm, never eval a string; every script still comes from 'self' */
  char *csp = g_strdup_printf(
      "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; style-src 'self' 'unsafe-inline'; "
      "img-src 'self' data: blob:; connect-src 'self'%s; font-src 'self'; "
      "frame-ancestors %s; base-uri 'none'; form-action 'self'", ws, ancestors ? ancestors : "'none'");
  soup_message_headers_replace(h, "Content-Security-Policy", csp);
  g_free(csp);
  g_free(ws);
}

/* The two pages another application may frame ([link]): neither has a setting */
static gboolean link_framed(const char *path) {
  return strcmp(path, "/link.html") == 0 || strcmp(path, "/linkmap.html") == 0;
}

/* At most `limit` events a minute from one address (a table of minute
 * counts, emptied when it grows past 4096 addresses). */
typedef struct { gint64 minute; guint n; } Rate;
static gboolean rate_ok(GHashTable *t, const char *ip, guint limit) {
  const gint64 minute = g_get_monotonic_time() / (60 * G_USEC_PER_SEC);
  if (g_hash_table_size(t) > 4096) { g_hash_table_remove_all(t); }
  Rate *r = g_hash_table_lookup(t, ip);
  if (!r) {
    r = g_new0(Rate, 1);
    g_hash_table_insert(t, g_strdup(ip), r);
  }
  if (r->minute != minute) { r->minute = minute; r->n = 0; }
  return ++r->n <= limit;
}

/* A browser's Origin — when it sends one — is this page. */
static const char *origin_refused(SoupServerMessage *msg) {
  SoupMessageHeaders *h = soup_server_message_get_request_headers(msg);
  const char *origin = soup_message_headers_get_one(h, "Origin");
  const char *host = soup_message_headers_get_one(h, "Host");
  if (origin) {
    char *want = host ? g_strconcat("http://", host, NULL) : NULL;
    char *want_s = host ? g_strconcat("https://", host, NULL) : NULL;
    const gboolean same = want && (g_ascii_strcasecmp(origin, want) == 0 ||
                                   g_ascii_strcasecmp(origin, want_s) == 0);
    g_free(want);
    g_free(want_s);
    if (!same) { return "a page from another origin may not change the settings"; }
  }
  return NULL;
}

/* May this POST change the skimmer? The client's address must be in
 * settings_from, and a browser's Origin — when it sends one — this page. */
static const char *post_refused(SkimHdWeb *w, SoupServerMessage *msg) {
  if (!addr_ok(w, msg)) {
    return "settings are read-only from this address ([web] settings_from; not through a "
           "proxy; the page asked for by this machine's address or name)";
  }
  if (!session_ok(w, msg)) { return "sign in as the manager first"; }
  if (fetch_foreign(msg)) { return "a page from another site may not change the settings"; }
  return origin_refused(msg);
}

/* ---- the page's picture (Dan, 2026-11-30) -----------------------------------------
 * Over the page's top when it is unfolded and behind the sign-in: a picture a
 * manager uploads (PNG, JPEG, WebP or GIF — never SVG, which could carry a
 * script on this origin — 4 MB at most, its kind read from its first bytes),
 * else the built-in block diagram (docs/block-diagram.svg). Public: the
 * sign-in shows it before anyone has signed in, like the page's own files. */
static const char *image_kind(const guint8 *d, gsize n) {
  if (n >= 8 && memcmp(d, "\x89PNG\r\n\x1a\n", 8) == 0) { return "image/png"; }
  if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) { return "image/jpeg"; }
  if (n >= 6 && (memcmp(d, "GIF87a", 6) == 0 || memcmp(d, "GIF89a", 6) == 0)) { return "image/gif"; }
  if (n >= 12 && memcmp(d, "RIFF", 4) == 0 && memcmp(d + 8, "WEBP", 4) == 0) { return "image/webp"; }
  return NULL;
}
static char *banner_path(SkimHdWeb *w) {
  return w->banner_dir ? g_build_filename(w->banner_dir, "banner.img", NULL) : NULL;
}
static void banner_get_json(SkimHdWeb *w, SoupServerMessage *msg) {
  char *p = banner_path(w);
  GStatBuf st;
  const gboolean own = p && g_stat(p, &st) == 0 && st.st_size > 0;
  char *t = skim_json_str(w->banner_text ? w->banner_text : "");
  reply(msg, SOUP_STATUS_OK, "application/json",
        g_strdup_printf("{\"text\":\"%s\",\"own\":%s,\"v\":%" G_GINT64_FORMAT ",\"max\":%u}", t,
                        own ? "true" : "false", own ? (gint64)st.st_mtime : (gint64)0, BANNER_MAX));
  g_free(t);
  g_free(p);
}
static void banner_get_image(SkimHdWeb *w, SoupServerMessage *msg) {
  char *p = banner_path(w), *data = NULL;
  gsize n = 0;
  const char *kind = NULL;
  if (p && g_file_get_contents(p, &data, &n, NULL)) { kind = image_kind((const guint8 *)data, n); }
  g_free(p);
  soup_message_headers_replace(soup_server_message_get_response_headers(msg), "Cache-Control",
                               "max-age=86400");   /* the page asks with ?v=<its time> */
  soup_server_message_set_status(msg, SOUP_STATUS_OK, NULL);
  if (kind) {
    soup_server_message_set_response(msg, kind, SOUP_MEMORY_TAKE, data, n);
    return;
  }
  g_free(data);
  GBytes *b = g_resources_lookup_data(WEB_RES "/banner-default.svg", G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
  if (!b) { reply_error(msg, SOUP_STATUS_NOT_FOUND, "no picture"); return; }
  soup_server_message_set_response(msg, "image/svg+xml", SOUP_MEMORY_COPY, g_bytes_get_data(b, NULL),
                                    g_bytes_get_size(b));
  g_bytes_unref(b);
}
/* POST /api/banner: the body is the picture (any Content-Type: its first
 * bytes decide); ?remove=1 takes it away (the block diagram again) */
/* The map's view for the applications of [link] (linkmap.html): what a
 * manager's page has its map at — layers and filters, a JSON object the page
 * makes and the map reads; the server only keeps it. */
static char *link_view_path(SkimHdWeb *w) {
  return w->banner_dir ? g_build_filename(w->banner_dir, "link-view.json", NULL) : NULL;
}
static void link_view_get(SkimHdWeb *w, SoupServerMessage *msg) {
  char *p = link_view_path(w), *t = NULL;
  gsize n = 0;
  const gboolean ok = p && g_file_get_contents(p, &t, &n, NULL) && n <= BODY_VIEW && t[0] == '{';
  g_free(p);
  if (!ok) { g_clear_pointer(&t, g_free); }
  reply(msg, SOUP_STATUS_OK, "application/json", t ? t : g_strdup("{}"));
}
static void link_view_post(SkimHdWeb *w, SoupServerMessage *msg) {
  char *p = link_view_path(w);
  if (!p) { reply_error(msg, SOUP_STATUS_NOT_FOUND, "no state directory"); return; }
  GBytes *bytes = soup_message_body_flatten(soup_server_message_get_request_body(msg));
  gsize n = 0;
  const char *d = g_bytes_get_data(bytes, &n);
  if (n < 2 || d[0] != '{' || d[n - 1] != '}' || !g_utf8_validate(d, (gssize)n, NULL)) {
    reply_error(msg, SOUP_STATUS_BAD_REQUEST, "expected a JSON object");
  } else if (!g_file_set_contents(p, d, (gssize)n, NULL)) {
    reply_error(msg, SOUP_STATUS_INTERNAL_SERVER_ERROR, "could not be saved");
  } else {
    reply(msg, SOUP_STATUS_OK, "application/json", g_strdup("{}"));
  }
  g_bytes_unref(bytes);
  g_free(p);
}

static void banner_post(SkimHdWeb *w, SoupServerMessage *msg, GHashTable *query) {
  char *p = banner_path(w);
  if (!p) { reply_error(msg, SOUP_STATUS_NOT_FOUND, "no state directory"); return; }
  if (query && g_hash_table_lookup(query, "remove")) {
    g_unlink(p);
    g_message("web: the page's picture removed — the block diagram again");
    g_free(p);
    banner_get_json(w, msg);
    return;
  }
  GBytes *b = soup_message_body_flatten(soup_server_message_get_request_body(msg));
  const gsize n = g_bytes_get_size(b);
  const guint8 *d = g_bytes_get_data(b, NULL);
  const char *kind = n ? image_kind(d, n) : NULL;
  GError *e = NULL;
  if (n > BANNER_MAX) {
    reply_error(msg, SOUP_STATUS_REQUEST_ENTITY_TOO_LARGE, "the picture is larger than 4 MB");
  } else if (!kind) {
    reply_error(msg, SOUP_STATUS_UNSUPPORTED_MEDIA_TYPE, "not a PNG, JPEG, WebP or GIF picture");
  } else if (!g_file_set_contents(p, (const char *)d, (gssize)n, &e)) {
    reply_error(msg, SOUP_STATUS_INTERNAL_SERVER_ERROR, e->message);
    g_error_free(e);
  } else {
    g_message("web: the page's picture: %s, %" G_GSIZE_FORMAT " bytes", kind, n);
    banner_get_json(w, msg);
  }
  g_bytes_unref(b);
  g_free(p);
}

/* ---- the manager (manager.h) ------------------------------------------------------ */

static void mgr_cookie(SoupServerMessage *msg, const char *token) {
  char *ck = token ? g_strdup_printf(SKIM_MGR_COOKIE "=%s; Max-Age=%d; Path=/; HttpOnly; SameSite=Strict",
                                     token, SKIM_MGR_MAX_AGE_S)
                   : g_strdup(SKIM_MGR_COOKIE "=; Max-Age=0; Path=/; HttpOnly; SameSite=Strict");
  soup_message_headers_append(soup_server_message_get_response_headers(msg), "Set-Cookie", ck);
  g_free(ck);
}

/* GET /api/manager: may this client sign in as the manager, is a password
 * set, is it signed in. The setup code's file only to one that may. */
static void manager_get(SkimHdWeb *w, SoupServerMessage *msg, gboolean admin) {
  const gboolean may = w->mgr && addr_ok(w, msg);
  if (w->mgr) { skim_hd_manager_refresh(w->mgr); }
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"may\":%s,\"set\":%s,\"in\":%s", may ? "true" : "false",
                         w->mgr && skim_hd_manager_has_password(w->mgr) ? "true" : "false",
                         admin ? "true" : "false");
  if (may && !skim_hd_manager_has_password(w->mgr)) {
    char *f = skim_json_str(skim_hd_manager_setup_path(w->mgr));
    g_string_append_printf(o, ",\"setup_file\":\"%s\"", f);
    g_free(f);
  }
  g_string_append_c(o, '}');
  reply(msg, SOUP_STATUS_OK, "application/json", g_string_free(o, FALSE));
}

/* POST /api/manager: action=login (password), logout, set (password; with
 * no password yet the setup code as code, else old = the current one, from
 * a signed-in manager). From an address that may manage, this page only. */
static void manager_post(SkimHdWeb *w, SoupServerMessage *msg) {
  const char *why = !w->mgr ? "no manager here (the state directory could not be written)"
                  : !addr_ok(w, msg) ? "not from this address ([web] settings_from; not through a proxy)"
                  : fetch_foreign(msg) ? "not for another site's page"
                  : origin_refused(msg);
  if (why) {
    reply_error(msg, SOUP_STATUS_FORBIDDEN, why);
    return;
  }
  skim_hd_manager_refresh(w->mgr);
  GBytes *bytes = soup_message_body_flatten(soup_server_message_get_request_body(msg));
  char *text = g_strndup(g_bytes_get_data(bytes, NULL), MIN(g_bytes_get_size(bytes), BODY_MANAGER));
  g_bytes_unref(bytes);
  GHashTable *form = text[0] ? soup_form_decode(text) : g_hash_table_new(g_str_hash, g_str_equal);
  memset(text, 0, strlen(text));
  g_free(text);
  const char *action = g_hash_table_lookup(form, "action");
  const char *pw = g_hash_table_lookup(form, "password");
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  char *addr = remote_text(msg);
  if (action && strcmp(action, "logout") == 0) {
    mgr_cookie(msg, NULL);
    reply(msg, SOUP_STATUS_OK, "application/json", g_strdup("{\"in\":false}"));
  } else if (!action || (strcmp(action, "login") != 0 && strcmp(action, "set") != 0)) {
    reply_error(msg, SOUP_STATUS_BAD_REQUEST, "action: login, logout or set");
  } else if (!skim_hd_manager_may_try(w->mgr, addr, now)) {
    reply_error(msg, 429, "too many wrong passwords — try again in a minute");
  } else if (strcmp(action, "login") == 0) {
    if (!skim_hd_manager_has_password(w->mgr)) {
      reply_error(msg, SOUP_STATUS_CONFLICT, "no password set yet");
    } else if (!skim_hd_manager_check_password(w->mgr, pw)) {
      skim_hd_manager_failed(w->mgr, addr, now);
      g_message("manager: a wrong password from %s", addr);
      reply_error(msg, SOUP_STATUS_FORBIDDEN, "wrong password");
    } else {
      char *t = skim_hd_manager_session_new(w->mgr, now);
      mgr_cookie(msg, t);
      g_free(t);
      g_message("manager: signed in from %s", addr);
      reply(msg, SOUP_STATUS_OK, "application/json", g_strdup("{\"in\":true}"));
    }
  } else {                                                       /* set */
    const gboolean first = !skim_hd_manager_has_password(w->mgr);
    const gboolean proof = first ? skim_hd_manager_setup_ok(w->mgr, g_hash_table_lookup(form, "code"))
                                 : session_ok(w, msg) &&
                                   skim_hd_manager_check_password(w->mgr, g_hash_table_lookup(form, "old"));
    GError *e = NULL;
    if (!proof) {
      skim_hd_manager_failed(w->mgr, addr, now);
      reply_error(msg, SOUP_STATUS_FORBIDDEN, first ? "wrong setup code" : "wrong password");
    } else if (!skim_hd_manager_set_password(w->mgr, pw, &e)) {
      reply_error(msg, SOUP_STATUS_BAD_REQUEST, e->message);
      g_error_free(e);
    } else {
      char *t = skim_hd_manager_session_new(w->mgr, now);
      mgr_cookie(msg, t);
      g_free(t);
      g_message("manager: the password %s from %s", first ? "set" : "changed", addr);
      reply(msg, SOUP_STATUS_OK, "application/json", g_strdup("{\"in\":true}"));
    }
  }
  /* the password's bytes out of the form before it goes */
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, form);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    if (v) { memset(v, 0, strlen(v)); }
  }
  g_hash_table_unref(form);
  g_free(addr);
}

/* Before the body is read (libsoup's early handler): what may come with one,
 * and how much. A status set here answers without reading it — the audit of
 * 2026-12-03 sent 1.5 GB to /api/visitor and the process grew by 2.5 GB. */
static void early(SoupServer *srv, SoupServerMessage *msg, const char *path, GHashTable *query,
                  gpointer user) {
  (void)srv; (void)query;
  SkimHdWeb *w = user;
  const char *method = soup_server_message_get_method(msg);
  SoupMessageHeaders *h = soup_server_message_get_request_headers(msg);
  const SoupEncoding enc = soup_message_headers_get_encoding(h);
  const goffset len = enc == SOUP_ENCODING_CONTENT_LENGTH ? soup_message_headers_get_content_length(h) : 0;
  const gboolean body = enc == SOUP_ENCODING_CHUNKED || enc == SOUP_ENCODING_EOF || len > 0;
  guint st = 0;
  const char *why = NULL;
  if (strcmp(method, "POST") != 0) {
    if (body) { st = SOUP_STATUS_REQUEST_ENTITY_TOO_LARGE; why = "no body here"; }
  } else if (enc != SOUP_ENCODING_CONTENT_LENGTH && enc != SOUP_ENCODING_NONE) {
    st = SOUP_STATUS_LENGTH_REQUIRED; why = "a body with its length only";
  } else {
    const gboolean ptt = strcmp(path, "/api/ptt") == 0;
    const gboolean open = strcmp(path, "/api/visitor") == 0 || strcmp(path, "/api/manager") == 0 ||
                          strcmp(path, "/api/seat") == 0 || ptt;
    const goffset max = strcmp(path, "/api/visitor") == 0 || strcmp(path, "/api/seat") == 0 ? BODY_VISITOR
                      : ptt ? BODY_PTT
                      : strcmp(path, "/api/manager") == 0 ? BODY_MANAGER
                      : strcmp(path, "/api/link/view") == 0 ? BODY_VIEW
                      : strcmp(path, "/api/banner") == 0  ? BANNER_MAX
                                                          : BODY_MAX;
    if (ptt && (why = ptt_refused(w, msg))) {
      st = SOUP_STATUS_FORBIDDEN;
    } else if (!open && !addr_ok(w, msg)) {
      st = SOUP_STATUS_FORBIDDEN;
      why = "settings are read-only from this address ([web] settings_from; not through a proxy; the "
            "page asked for by this machine's address or name)";
    } else if (!open && !session_ok(w, msg)) {
      st = SOUP_STATUS_FORBIDDEN; why = "sign in as the manager first";
    } else if (len > max) {
      st = SOUP_STATUS_REQUEST_ENTITY_TOO_LARGE; why = "too large";
    }
  }
  if (st) {
    soup_message_headers_replace(soup_server_message_get_response_headers(msg), "Connection", "close");
    harden(msg, NULL);
    reply_error(msg, st, why);
  }
}

/* ---- the station's PTT (S53ZO's PR #1; Dan, 2026-12-15: "jen v lokální síti
 * bez loginu") ----------------------------------------------------------------------
 * POST /api/ptt {"tx":true|false} from the station's controller (a logger, a
 * sequencer, a script): no sign-in — a controller has no cookie — but only
 * from the local network, whatever settings_from and free_from say: the
 * private networks (as free_from's default), never through a proxy (its
 * address is the proxy's), this machine asked for by an address or its name
 * (DNS rebinding) and never a page of another site (a browser's cross-site
 * POST; a JSON body needs a preflight this server never answers). The worst
 * it can do is hold the decoding, 30 s at most an over (pipeline.c). */
static const char *const PTT_LAN[] = { "127.0.0.0/8", "::1", "10.0.0.0/8", "172.16.0.0/12",
                                       "192.168.0.0/16", "169.254.0.0/16", "fc00::/7",
                                       "fe80::/10", NULL };

static const char *ptt_refused(SkimHdWeb *w, SoupServerMessage *msg) {
  if (via_proxy(msg)) { return "the station's PTT is not taken through a proxy"; }
  if (!allowed(w->ptt_nets, remote(msg))) {
    return "the station's PTT is taken from the local network only";
  }
  if (!host_ok(msg)) { return "ask for this machine by its address or name"; }
  if (fetch_foreign(msg) || origin_refused(msg)) { return "not for another site's page"; }
  return NULL;
}

/* Match the fixed PTT message grammar against the full, length-delimited body. */
static gboolean ptt_token(SkimJsonR *j, const char *token) {
  skim_json_ws(j);
  gsize n = strlen(token);
  if ((gsize)(j->end - j->p) < n || memcmp(j->p, token, n) != 0) { return FALSE; }
  j->p += n;
  return TRUE;
}

static void ptt_post(SkimHdWeb *w, SoupServerMessage *msg) {
  SoupMessageHeaders *headers = soup_server_message_get_request_headers(msg);
  const char *type = soup_message_headers_get_content_type(headers, NULL);
  if (!type || g_ascii_strcasecmp(type, "application/json") != 0) {
    reply_error(msg, SOUP_STATUS_UNSUPPORTED_MEDIA_TYPE, "expected application/json");
    return;
  }
  GBytes *bytes = soup_message_body_flatten(soup_server_message_get_request_body(msg));
  gsize size;
  const char *data = g_bytes_get_data(bytes, &size);
  if (!data) { data = ""; }
  SkimJsonR j = { data, data + size };
  gboolean tx = FALSE;
  gboolean valid = ptt_token(&j, "{") && ptt_token(&j, "\"tx\"") && ptt_token(&j, ":");
  if (valid) {
    tx = ptt_token(&j, "true");
    valid = (tx || ptt_token(&j, "false")) && ptt_token(&j, "}");
    skim_json_ws(&j);
  }
  valid = valid && j.p == j.end;
  g_bytes_unref(bytes);
  if (!valid) {
    reply_error(msg, SOUP_STATUS_BAD_REQUEST, "expected an object with one boolean tx field");
    return;
  }
  char *from = remote_text(msg);
  w->hooks.ptt(tx, from, w->hooks.user);
  g_free(from);
  reply(msg, SOUP_STATUS_OK, "application/json", g_strdup(tx ? "{\"tx\":true}" : "{\"tx\":false}"));
}

static void handler(SoupServer *srv, SoupServerMessage *msg, const char *path,
                    GHashTable *query, gpointer user) {
  (void)srv;
  SkimHdWeb *w = user;
  const char *method = soup_server_message_get_method(msg);
  const gboolean get = strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0;
  const gboolean post = strcmp(method, "POST") == 0;
  const SkimHdWebHooks *k = &w->hooks;

  /* libsoup 3.2 (Debian 12, the AppImage's) never closes a kept-alive
   * connection the client has hung up: each one stayed in CLOSE-WAIT until
   * the 1024 fds ran out (~60 h of status polls). Close after every reply. */
  soup_message_headers_replace(soup_server_message_get_response_headers(msg),
                               "Connection", "close");
  harden(msg, link_framed(path) ? w->link_ancestors : NULL);
  const gboolean admin = client_allowed(w, msg);

  if (get) {
    /* the config, the log and the LAN search (0.8 s on the main loop) are
     * for the signed-in manager only — and never asked for by another site */
    if (strcmp(path, "/api/config") == 0 || strcmp(path, "/api/log") == 0 ||
        strcmp(path, "/api/spotters") == 0 || strcmp(path, "/api/skimsrv") == 0 ||
        strcmp(path, "/api/update") == 0 || strcmp(path, "/api/redpitaya") == 0 ||
        strcmp(path, "/api/ppm") == 0 || strcmp(path, "/api/radios") == 0 ||
        strcmp(path, "/api/goodcalls") == 0 || strcmp(path, "/api/speedtest") == 0 ||
        strcmp(path, "/api/panorama") == 0 ||
        strcmp(path, "/api/ohf/saved") == 0 || strcmp(path, "/api/ohf/file") == 0) {
      if (!admin || fetch_foreign(msg)) {
        reply_error(msg, SOUP_STATUS_FORBIDDEN, !addr_ok(w, msg)
                    ? "only from an address that may change the settings"
                    : fetch_foreign(msg) ? "not for another site's page" : "sign in as the manager first");
        return;
      }
    }
    /* the station's messages (inbox.h): the LAN and the manager only, this
     * machine asked for by its address or name (DNS rebinding), never for
     * another site's page */
    if (strcmp(path, "/api/inbox") == 0 &&
        (!client_local(w, msg, admin) || !host_ok(msg) || fetch_foreign(msg))) {
      reply_error(msg, SOUP_STATUS_FORBIDDEN, !client_local(w, msg, admin)
                  ? "the station's messages are for the local network and the manager only"
                  : !host_ok(msg) ? "ask for this machine by its address or name" : "not for another site's page");
      return;
    }
    if (strcmp(path, "/api/manager") == 0) {
      manager_get(w, msg, admin);
      return;
    }
    if (strcmp(path, "/api/visitor") == 0) {
      visitor_get(w, msg, admin);
      return;
    }
    if (strcmp(path, "/api/link") == 0) {              /* the link: whom it answers (web.h) */
      reply(msg, SOUP_STATUS_OK, "application/json",
            g_strdup(w->link_json ? w->link_json : "{\"origins\":[],\"app\":null}"));
      return;
    }
    if (strcmp(path, "/api/link/view") == 0) {         /* as the spots it is drawn with */
      if (may_see(w, msg, admin)) { link_view_get(w, msg); } else { reply_error(msg, SOUP_STATUS_UNAUTHORIZED, "login"); }
      return;
    }
    if (strcmp(path, "/api/banner") == 0) { banner_get_json(w, msg); return; }
    if (strcmp(path, "/api/ohf/file") == 0) {          /* the manager's (checked above) */
      char *name = NULL;
      GBytes *b = k->ohf_file ? k->ohf_file(query ? g_hash_table_lookup(query, "path") : NULL, &name, k->user) : NULL;
      if (!b) {
        reply_error(msg, SOUP_STATUS_NOT_FOUND, "no such file");
        return;
      }
      /* bytes from the air: an attachment, never rendered by the browser */
      SoupMessageHeaders *rh = soup_server_message_get_response_headers(msg);
      soup_message_headers_replace(rh, "Cache-Control", "no-store");
      GString *cd = g_string_new("attachment; filename=\"");
      for (const char *c = name ? name : "file"; *c; c++) {
        g_string_append_c(cd, g_ascii_isalnum(*c) || *c == '.' || *c == '-' || *c == '_' ? *c : '_');
      }
      g_string_append_c(cd, '"');
      soup_message_headers_replace(rh, "Content-Disposition", cd->str);
      soup_message_headers_replace(rh, "Content-Security-Policy", "sandbox; default-src 'none'");
      g_string_free(cd, TRUE);
      g_free(name);
      soup_server_message_set_status(msg, SOUP_STATUS_OK, NULL);
      gsize n = 0;
      const void *d = g_bytes_get_data(b, &n);
      soup_server_message_set_response(msg, "application/octet-stream", SOUP_MEMORY_COPY, d, n);
      g_bytes_unref(b);
      return;
    }
    if (g_str_has_prefix(path, "/api/db/")) { db_get(w, msg, path + 8, query, admin); return; }
    if (strcmp(path, "/banner.img") == 0) { banner_get_image(w, msg); return; }
    /* the visitors' log: whole at home (a manager, the LAN — Dan,
     * 2026-11-21; all=1 = every visit the log keeps, Statistics — Dan,
     * 2026-12-06; else the last 200, the Log tab); from outside, signed
     * in, the last 24 h's calls and how long they stayed */
    if (strcmp(path, "/api/visitors") == 0) {
      const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
      if (!w->vis) {
        reply(msg, SOUP_STATUS_OK, "application/json", g_strdup("{\"off\":true}"));
      } else if (client_local(w, msg, admin)) {
        reply(msg, SOUP_STATUS_OK, "application/json", skim_hd_visitors_json(w->vis, query && g_hash_table_lookup(query, "all") ? G_MAXUINT : 200, 200, now));
      } else if (!may_see(w, msg, admin)) {
        reply_error(msg, SOUP_STATUS_UNAUTHORIZED, "login");
      } else {
        reply(msg, SOUP_STATUS_OK, "application/json", skim_hd_visitors_public_json(w->vis, 24, now));
      }
      return;
    }
    /* the data: for a visitor from outside only once signed in */
    if ((strcmp(path, "/status.json") == 0 || strcmp(path, "/stats.json") == 0 ||
         strcmp(path, "/api/spots") == 0 || strcmp(path, "/api/wspr") == 0 ||
         strcmp(path, "/api/ft8") == 0 || strcmp(path, "/api/js8") == 0 || strcmp(path, "/api/jtty") == 0 ||
         strcmp(path, "/api/ohf") == 0 || strcmp(path, "/api/time") == 0 || strcmp(path, "/api/ncdxf") == 0 ||
         strcmp(path, "/api/voacap") == 0 || strcmp(path, "/api/prop") == 0 ||
         strcmp(path, "/api/extcmp") == 0 ||
         strcmp(path, "/api/phase") == 0 || strcmp(path, "/api/phase_hist") == 0) &&
        !may_see(w, msg, admin)) {
      reply_error(msg, SOUP_STATUS_UNAUTHORIZED, "login");
      return;
    }
    /* the data and the visitors' list take a seat ([access]) */
    if (strcmp(path, "/status.json") == 0 || strcmp(path, "/stats.json") == 0 ||
        strcmp(path, "/api/spots") == 0 || strcmp(path, "/api/wspr") == 0 ||
        strcmp(path, "/api/ft8") == 0 || strcmp(path, "/api/js8") == 0 || strcmp(path, "/api/jtty") == 0 ||
        strcmp(path, "/api/ohf") == 0 || strcmp(path, "/api/time") == 0 || strcmp(path, "/api/ncdxf") == 0 ||
        strcmp(path, "/api/voacap") == 0 || strcmp(path, "/api/phase") == 0 ||
        strcmp(path, "/api/phase_hist") == 0 || strcmp(path, "/api/prop") == 0 ||
        strcmp(path, "/api/extcmp") == 0) {
      const char *why = NULL;
      char *seat = seat_take(w, msg, query, admin, &why);
      if (!seat) {
        seat_refuse(w, msg, why);
        return;
      }
      g_free(seat);
    }
    SkimHdWebGet hook = strcmp(path, "/status.json") == 0 ? k->status
                      : strcmp(path, "/stats.json") == 0  ? k->stats
                      : strcmp(path, "/api/log") == 0     ? k->log
                      : strcmp(path, "/api/config") == 0  ? k->config
                      : strcmp(path, "/api/spotters") == 0 ? k->spotters
                      : strcmp(path, "/api/spots") == 0    ? k->spots
                      : strcmp(path, "/api/skimsrv") == 0  ? k->skimsrv
                      : strcmp(path, "/api/update") == 0   ? k->update
                      : strcmp(path, "/api/redpitaya") == 0 ? k->redpitaya
                      : strcmp(path, "/api/ppm") == 0      ? k->ppm
                      : strcmp(path, "/api/radios") == 0   ? k->radios
                      : strcmp(path, "/api/goodcalls") == 0 ? k->goodcalls
                      : strcmp(path, "/api/speedtest") == 0 ? k->speedtest
                      : strcmp(path, "/api/wspr") == 0     ? k->wspr
                      : strcmp(path, "/api/ft8") == 0      ? k->ft8
                      : strcmp(path, "/api/js8") == 0      ? k->js8
                      : strcmp(path, "/api/jtty") == 0     ? k->jtty
                      : strcmp(path, "/api/ohf") == 0      ? k->ohf
                      : strcmp(path, "/api/time") == 0     ? k->time
                      : strcmp(path, "/api/ncdxf") == 0   ? k->ncdxf
                      : strcmp(path, "/api/ohf/saved") == 0 ? k->ohf_saved
                      : strcmp(path, "/api/voacap") == 0   ? k->voacap
                      : strcmp(path, "/api/prop") == 0     ? k->prop
                      : strcmp(path, "/api/extcmp") == 0   ? k->extcmp
                      : strcmp(path, "/api/inbox") == 0    ? k->inbox
                      : strcmp(path, "/api/panorama") == 0 ? k->panorama
                      : strcmp(path, "/api/phase") == 0    ? k->phase
                      : strcmp(path, "/api/phase_hist") == 0 ? k->phase_hist
                                                          : NULL;
    if (hook) {
      guint status = SOUP_STATUS_OK;
      const char *type = "application/json";
      const SkimHdWebWho who = admin ? SKIM_HD_WEB_MANAGER
                             : client_local(w, msg, admin) ? SKIM_HD_WEB_LOCAL
                                                           : SKIM_HD_WEB_PUBLIC;
      char *body = hook(query, who, &status, &type, k->user);
      if (hook == k->status && status == SOUP_STATUS_OK && body && body[0] == '{') {
        const guint ops = online_note(w, msg, query);        /* the windows open now */
        char *with = g_strdup_printf("{\"ops\":%u%s%s", ops, body[1] == '}' ? "" : ",", body + 1);
        g_free(body);
        body = with;
      }
      reply(msg, status, type, body);
      if (hook != k->log && hook != k->config && hook != k->spotters && hook != k->skimsrv &&
          hook != k->update && hook != k->redpitaya && hook != k->ppm && hook != k->radios &&
          hook != k->goodcalls && hook != k->speedtest && hook != k->ohf_saved && hook != k->inbox && hook != k->panorama &&
          !(hook == k->ohf && admin)) {
        gzip_body(msg, NULL);                      /* the data anyone who may see it gets */
      }
      return;
    }
    if (!serve_static(msg, path, admin)) { reply_error(msg, SOUP_STATUS_NOT_FOUND, "not found"); }
    return;
  }
  if (post && strcmp(path, "/api/manager") == 0) {
    manager_post(w, msg);
    return;
  }
  if (post && strcmp(path, "/api/banner") == 0) {
    const char *why = post_refused(w, msg);
    if (why) { reply_error(msg, SOUP_STATUS_FORBIDDEN, why); } else { banner_post(w, msg, query); }
    return;
  }
  if (post && strcmp(path, "/api/link/view") == 0) {
    const char *why = post_refused(w, msg);
    if (why) { reply_error(msg, SOUP_STATUS_FORBIDDEN, why); } else { link_view_post(w, msg); }
    return;
  }
  if (post && strcmp(path, "/api/seat") == 0) {
    if (fetch_foreign(msg) || origin_refused(msg)) {
      reply_error(msg, SOUP_STATUS_FORBIDDEN, "not for another site's page");
    } else {
      seat_leave(w, msg);
    }
    return;
  }
  if (post && strcmp(path, "/api/ptt") == 0) {
    const char *why = k->ptt ? ptt_refused(w, msg) : NULL;
    if (!k->ptt) {
      reply_error(msg, SOUP_STATUS_NOT_FOUND, "not found");
    } else if (why) {
      reply_error(msg, SOUP_STATUS_FORBIDDEN, why);
    } else {
      ptt_post(w, msg);
    }
    return;
  }
  if (post && strcmp(path, "/api/visitor") == 0) {
    if (fetch_foreign(msg)) {
      reply_error(msg, SOUP_STATUS_FORBIDDEN, "not for another site's page");
    } else if (!w->vis) {
      reply_error(msg, SOUP_STATUS_NOT_FOUND, "no sign-in here");
    } else {
      visitor_post(w, msg, admin);
    }
    return;
  }
  if (post) {
    SkimHdWebPost hook = strcmp(path, "/api/config") == 0   ? k->config_post
                       : strcmp(path, "/api/config/import") == 0 ? k->config_import
                       : strcmp(path, "/api/restart") == 0  ? k->restart
                       : strcmp(path, "/api/rollback") == 0 ? k->rollback
                       : strcmp(path, "/api/deepcw") == 0   ? k->deepcw
                       : strcmp(path, "/api/v4bench") == 0  ? k->v4bench
                       : strcmp(path, "/api/update") == 0   ? k->update_post
                       : strcmp(path, "/api/redpitaya") == 0 ? k->redpitaya_post
                       : strcmp(path, "/api/ppm") == 0      ? k->ppm_post
                       : strcmp(path, "/api/phase") == 0    ? k->phase_post
                       : strcmp(path, "/api/goodcalls") == 0 ? k->goodcalls_post
                       : strcmp(path, "/api/speedtest") == 0 ? k->speedtest_post
                       : strcmp(path, "/api/share") == 0    ? k->share_post
                       : strcmp(path, "/api/aprsis") == 0   ? k->aprsis_post
                       : strcmp(path, "/api/ohfd_org") == 0 ? k->ohfd_post
                       : strcmp(path, "/api/inbox") == 0    ? k->inbox_post
                       : strcmp(path, "/api/panorama") == 0 ? k->panorama_post
                                                            : NULL;
    if (!hook) {
      reply_error(msg, SOUP_STATUS_NOT_FOUND, "not found");
      return;
    }
    const char *why = post_refused(w, msg);
    if (why) {
      reply_error(msg, SOUP_STATUS_FORBIDDEN, why);
      return;
    }
    SoupMessageBody *b = soup_server_message_get_request_body(msg);
    GBytes *bytes = soup_message_body_flatten(b);
    char *text = g_strndup(g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
    g_bytes_unref(bytes);
    GHashTable *form = text[0] ? soup_form_decode(text)
                               : g_hash_table_new(g_str_hash, g_str_equal);
    g_free(text);
    guint status = SOUP_STATUS_OK;
    char *body = hook(form, &status, k->user);
    g_hash_table_unref(form);
    reply(msg, status, "application/json", body);
    return;
  }
  reply_error(msg, SOUP_STATUS_METHOD_NOT_ALLOWED, "method not allowed");
}

/* ---- the spot database's questions (later answers) -------------------------------------- */

static gboolean defer_finish(gpointer user) {        /* the main loop */
  SkimHdWebDefer *d = user;
  if (d->w) {
    g_hash_table_remove(d->w->defers, d);
    DbRate *r = g_hash_table_lookup(d->w->db_ip, d->ip);
    if (r && r->busy) { r->busy--; }
    reply(d->msg, d->status, "application/json", d->body);
    d->body = NULL;
    if (!d->mgr) { gzip_body(d->msg, NULL); }      /* the public questions' answers */
    soup_server_message_unpause(d->msg);
  }
  g_object_unref(d->msg);
  g_free(d->body);
  g_free(d->ip);
  g_free(d);
  return G_SOURCE_REMOVE;
}

void skim_hd_web_defer_done(SkimHdWebDefer *d, guint status, char *body) {
  d->status = status;
  d->body = body;
  g_main_context_invoke(NULL, defer_finish, d);
}

/* May this client ask the database now? NULL = yes (counted), else why not. */
static const char *db_rate(SkimHdWeb *w, const char *ip, gboolean admin, gboolean local) {
  const gint64 min = g_get_monotonic_time() / G_USEC_PER_SEC / 60;
  if (min != w->db_min) {
    w->db_min = min;
    w->db_all = 0;
    /* addresses with nothing waiting are forgotten each minute */
    GHashTableIter it;
    gpointer v;
    g_hash_table_iter_init(&it, w->db_ip);
    while (g_hash_table_iter_next(&it, NULL, &v)) {
      if (!((DbRate *)v)->busy) { g_hash_table_iter_remove(&it); }
    }
  }
  DbRate *r = g_hash_table_lookup(w->db_ip, ip);
  if (!r) {
    r = g_new0(DbRate, 1);
    g_hash_table_insert(w->db_ip, g_strdup(ip), r);
  }
  if (r->min != min) { r->min = min; r->n = 0; }
  const guint at_once = admin || local ? SKIM_HD_WEB_DB_AT_ONCE_HOME : SKIM_HD_WEB_DB_AT_ONCE;
  if (r->busy >= at_once) { return "one question at a time"; }
  if (!admin) {
    if (r->n >= (local ? SKIM_HD_WEB_DB_LOCAL_MIN : SKIM_HD_WEB_DB_PUBLIC_MIN)) {
      return "too many questions this minute — wait a moment";
    }
    if (!local && w->db_all >= SKIM_HD_WEB_DB_PUBLIC_ALL) { return "the database is busy — try again in a minute"; }
  }
  r->n++;
  r->busy++;
  if (!local && !admin) { w->db_all++; }
  return NULL;
}

static void db_get(SkimHdWeb *w, SoupServerMessage *msg, const char *what, GHashTable *query, gboolean admin) {
  static const char *const PUB[] = { "counts", "search", "call", "summary", "stats", "info", NULL };
  static const char *const MGR[] = { "spot", "config", "configs", "events", "candidates", NULL };
  gboolean pub = FALSE, mgr = FALSE;
  for (const char *const *p = PUB; *p; p++) { pub |= strcmp(what, *p) == 0; }
  for (const char *const *p = MGR; *p; p++) { mgr |= strcmp(what, *p) == 0; }
  if (!w->hooks.db || (!pub && !mgr)) { reply_error(msg, SOUP_STATUS_NOT_FOUND, "not found"); return; }
  if (mgr && (!admin || fetch_foreign(msg))) {
    reply_error(msg, SOUP_STATUS_FORBIDDEN, fetch_foreign(msg) ? "not for another site's page"
                                                               : "sign in as the manager first");
    return;
  }
  if (!may_see(w, msg, admin)) { reply_error(msg, SOUP_STATUS_UNAUTHORIZED, "login"); return; }
  const char *why = NULL;
  char *seat = seat_take(w, msg, query, admin, &why);
  if (!seat) { seat_refuse(w, msg, why); return; }
  g_free(seat);
  const gboolean local = client_local(w, msg, admin);
  char *ip = seat_ipkey(msg);                        /* behind a proxy: its word too */
  if ((why = db_rate(w, ip, admin, local))) {
    g_free(ip);
    reply_error(msg, 429, why);
    return;
  }
  SkimHdWebDefer *d = g_new0(SkimHdWebDefer, 1);
  d->w = w;
  d->msg = g_object_ref(msg);
  d->ip = ip;
  d->mgr = mgr;
  g_hash_table_add(w->defers, d);
  soup_server_message_pause(msg);
  const SkimHdWebWho who = admin ? SKIM_HD_WEB_MANAGER : local ? SKIM_HD_WEB_LOCAL : SKIM_HD_WEB_PUBLIC;
  w->hooks.db(what, query, who, d, w->hooks.user);
}

/* ---- connections ----------------------------------------------------------------------
 * Accepted here, not by libsoup's own listener, so that one address cannot
 * hold them all and a request must arrive whole within CONN_HEAD_S (a
 * client that sends a header line a minute held its connection for ever). */

static char *conn_key(GSocketAddress *sa) {
  if (!G_IS_INET_SOCKET_ADDRESS(sa)) { return NULL; }
  GInetAddress *u = unmapped(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(sa)));
  char *ip = g_inet_address_to_string(u);
  char *k = g_strdup_printf("%s|%u", ip, g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(sa)));
  g_free(ip);
  g_object_unref(u);
  return k;
}

static void conn_free(gpointer data) {
  Conn *c = data;
  g_object_unref(c->c);
  g_free(c->ip);
  g_free(c);
}

static void per_ip_add(SkimHdWeb *w, const char *ip, int d) {
  const guint n = GPOINTER_TO_UINT(g_hash_table_lookup(w->per_ip, ip));
  if (d > 0) {
    g_hash_table_insert(w->per_ip, g_strdup(ip), GUINT_TO_POINTER(n + 1));
  } else if (n <= 1) {
    g_hash_table_remove(w->per_ip, ip);
  } else {
    g_hash_table_insert(w->per_ip, g_strdup(ip), GUINT_TO_POINTER(n - 1));
  }
}

/* Every second: forget the closed ones, cut the slow ones. */
static gboolean conn_sweep(gpointer user) {
  SkimHdWeb *w = user;
  const gint64 now = g_get_monotonic_time();
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, w->conns);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    Conn *c = v;
    GSocket *sock = g_socket_connection_get_socket(c->c);
    if (g_io_stream_is_closed(G_IO_STREAM(c->c)) || g_socket_is_closed(sock)) {
      per_ip_add(w, c->ip, -1);
      g_hash_table_iter_remove(&it);
      continue;
    }
    const gint64 age = (now - c->at) / G_USEC_PER_SEC;
    if (!c->ws && !c->cut && ((!c->read && age >= CONN_HEAD_S) || age >= CONN_LIFE_S)) {
      /* libsoup sees its reads and writes fail and lets the connection go */
      g_socket_shutdown(sock, TRUE, TRUE, NULL);
      c->cut = TRUE;
    } else if (c->cut && age >= CONN_LIFE_S + 30) {
      g_socket_close(sock, NULL);
    }
  }
  seats_sweep(w);
  return G_SOURCE_CONTINUE;
}

/* A TLS connection's handshake done: libsoup takes it as a plain one. A
 * client that never finishes it is cut by conn_sweep (CONN_HEAD_S). */
typedef struct {
  SkimHdWeb      *w;
  GSocketAddress *la, *ra;
  char           *ip;
} TlsWait;

static void tls_shaken(GObject *src, GAsyncResult *res, gpointer data) {
  TlsWait *t = data;
  GTlsConnection *tls = G_TLS_CONNECTION(src);
  GError *e = NULL;
  if (!g_tls_connection_handshake_finish(tls, res, &e)) {
    g_debug("web: TLS from %s: %s", t->ip, e->message);       /* a browser's first refusal of a self-signed one */
    g_clear_error(&e);
    g_io_stream_close(G_IO_STREAM(tls), NULL, NULL);
  } else if (!soup_server_accept_iostream(t->w->srv, G_IO_STREAM(tls), t->la, t->ra, &e)) {
    g_warning("web: a connection from %s: %s", t->ip, e->message);
    g_clear_error(&e);
    g_io_stream_close(G_IO_STREAM(tls), NULL, NULL);
  }
  g_object_unref(tls);
  g_object_unref(t->la);
  g_object_unref(t->ra);
  g_free(t->ip);
  g_free(t);
}

/* A connection let in by the same limits on either port; tls: wrap it first. */
static gboolean incoming(SkimHdWeb *w, GSocketConnection *sc, gboolean tls) {
  GSocketAddress *ra = g_socket_connection_get_remote_address(sc, NULL);
  GSocketAddress *la = g_socket_connection_get_local_address(sc, NULL);
  char *key = ra ? conn_key(ra) : NULL;
  if (!key || !la) {
    g_clear_object(&ra);
    g_clear_object(&la);
    g_free(key);
    return TRUE;                                   /* dropped: unref closes it */
  }
  GInetAddress *ia = unmapped(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(ra)));
  const gboolean loop = g_inet_address_get_is_loopback(ia);
  char *ip = g_inet_address_to_string(ia);
  g_object_unref(ia);
  /* a proxy on this machine brings everyone from loopback: it limits them */
  const guint n_ip = GPOINTER_TO_UINT(g_hash_table_lookup(w->per_ip, ip));
  if (g_hash_table_size(w->conns) >= CONN_MAX || (!loop && n_ip >= CONN_PER_IP)) {
    g_io_stream_close(G_IO_STREAM(sc), NULL, NULL);
  } else {
    Conn *c = g_new0(Conn, 1);
    c->c = g_object_ref(sc);
    c->ip = g_strdup(ip);
    c->at = g_get_monotonic_time();
    c->loop = loop;
    g_hash_table_replace(w->conns, g_strdup(key), c);
    per_ip_add(w, ip, +1);
    GError *e = NULL;
    if (tls) {
      GIOStream *t = g_tls_server_connection_new(G_IO_STREAM(sc), w->cert, &e);
      if (!t) {
        g_warning("web: TLS for %s: %s", ip, e->message);
        g_clear_error(&e);
        g_io_stream_close(G_IO_STREAM(sc), NULL, NULL);
      } else {
        TlsWait *tw = g_new0(TlsWait, 1);
        tw->w = w;
        tw->la = g_object_ref(la);
        tw->ra = g_object_ref(ra);
        tw->ip = g_strdup(ip);
        g_tls_connection_handshake_async(G_TLS_CONNECTION(t), G_PRIORITY_DEFAULT, NULL, tls_shaken, tw);
      }
    } else if (!soup_server_accept_iostream(w->srv, G_IO_STREAM(sc), la, ra, &e)) {
      g_warning("web: a connection from %s: %s", ip, e->message);
      g_clear_error(&e);
      g_io_stream_close(G_IO_STREAM(sc), NULL, NULL);
    }
  }
  g_free(ip);
  g_free(key);
  g_object_unref(ra);
  g_object_unref(la);
  return TRUE;
}

static gboolean on_incoming(GSocketService *svc, GSocketConnection *sc, GObject *src, gpointer user) {
  (void)svc; (void)src;
  return incoming(user, sc, FALSE);
}

static gboolean on_incoming_tls(GSocketService *svc, GSocketConnection *sc, GObject *src, gpointer user) {
  (void)svc; (void)src;
  return incoming(user, sc, TRUE);
}

/* The request answered (or given up): one request a connection (Connection:
 * close), so the connection no longer counts — at once, not at the next
 * sweep (a page's burst of requests would hit CONN_PER_IP otherwise). A
 * WebSocket counts on in ws_ip. */
static void on_request_done(SoupServer *srv, SoupServerMessage *msg, gpointer user) {
  (void)srv;
  SkimHdWeb *w = user;
  char *key = conn_key(soup_server_message_get_remote_address(msg));
  Conn *c = key ? g_hash_table_lookup(w->conns, key) : NULL;
  if (c) {
    per_ip_add(w, c->ip, -1);
    g_hash_table_remove(w->conns, key);
  }
  g_free(key);
}

/* The request is in (headers and body): the CONN_HEAD_S limit is met. */
static void on_request_read(SoupServer *srv, SoupServerMessage *msg, gpointer user) {
  (void)srv;
  SkimHdWeb *w = user;
  char *key = conn_key(soup_server_message_get_remote_address(msg));
  Conn *c = key ? g_hash_table_lookup(w->conns, key) : NULL;
  if (c) { c->read = TRUE; }
  g_free(key);
}

typedef struct {
  SkimHdWeb *w;
  char      *ip;
} WsSeat;

/* a waterfall socket of a seat's window closed: the seat no longer holds it */
typedef struct {
  SkimHdWeb *w;
  char      *key;
} WsHold;
static void ws_hold_closed(SoupWebsocketConnection *conn, gpointer data) {
  WsHold *h = data;
  Seat *s = h->key ? g_hash_table_lookup(h->w->seats, h->key) : NULL;
  if (s) {
    s->last = seat_now(h->w);
    g_ptr_array_remove(s->ws, conn);
  }
  g_clear_pointer(&h->key, g_free);
}
static void ws_hold_destroy(gpointer data, GClosure *closure) {
  (void)closure;
  WsHold *h = data;
  g_free(h->key);
  g_free(h);
}

static void ws_seat_free(SoupWebsocketConnection *conn, gpointer data) {
  (void)conn;
  WsSeat *s = data;
  const guint n = GPOINTER_TO_UINT(g_hash_table_lookup(s->w->ws_ip, s->ip));
  if (n <= 1) {
    g_hash_table_remove(s->w->ws_ip, s->ip);
  } else {
    g_hash_table_insert(s->w->ws_ip, g_strdup(s->ip), GUINT_TO_POINTER(n - 1));
  }
  g_clear_pointer(&s->ip, g_free);       /* counted once: "closed" comes once */
}

static void ws_seat_destroy(gpointer data, GClosure *closure) {
  (void)closure;
  WsSeat *s = data;
  g_free(s->ip);
  g_free(s);
}

/* A page's socket let in — the waterfall's and a fast receiver's alike: from
 * this page, a visitor signed in, its window's seat held while it is open,
 * WS_PER_WINDOW × [access] per_ip from one address outside. FALSE: closed already. */
static gboolean ws_admit(SkimHdWeb *w, SoupServerMessage *msg, SoupWebsocketConnection *conn,
                         gboolean *admin_out, char **token_out) {
  /* a page from elsewhere may not open it (read-only, but it costs CPU) */
  SoupMessageHeaders *rh = soup_server_message_get_request_headers(msg);
  const char *origin = soup_message_headers_get_one(rh, "Origin");
  const char *host = soup_message_headers_get_one(rh, "Host");
  if (origin && host) {
    const char *o = strstr(origin, "://");
    if (!o || g_ascii_strcasecmp(o + 3, host) != 0) {
      soup_websocket_connection_close(conn, SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION, "another origin");
      return FALSE;
    }
  }
  /* a visitor from outside: signed in first (its visit kept open) */
  const gboolean admin = client_allowed(w, msg);
  char *token = NULL;
  if (!visitor_free(w, msg, admin)) {
    if (!may_see(w, msg, admin)) {
      soup_websocket_connection_close(conn, SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION, "login");
      return FALSE;
    }
    char call[SKIM_VIS_CALL_MAX + 1];
    token = visitor_token(w, msg, call);
  }
  /* its window's seat ([access]): held while the socket is open */
  {
    const char *why = NULL;
    GUri *u = soup_server_message_get_uri(msg);
    const char *qs = u ? g_uri_get_query(u) : NULL;
    GHashTable *q = qs ? soup_form_decode(qs) : NULL;
    char *seat = seat_take(w, msg, q, admin, &why);
    if (q) { g_hash_table_unref(q); }
    if (!seat) {
      char *r = g_strdup_printf("seat:%s", why);
      soup_websocket_connection_close(conn, SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION, r);
      g_free(r);
      g_free(token);
      return FALSE;
    }
    Seat *s = seat[0] ? g_hash_table_lookup(w->seats, seat) : NULL;
    if (s) {
      g_ptr_array_add(s->ws, g_object_ref(conn));
      WsHold *h = g_new0(WsHold, 1);
      h->w = w;
      h->key = g_strdup(seat);
      g_signal_connect_data(conn, "closed", G_CALLBACK(ws_hold_closed), h, ws_hold_destroy, 0);
    }
    g_free(seat);
  }
  /* the socket lives on: no longer cut at CONN_LIFE_S */
  char *key = conn_key(soup_server_message_get_remote_address(msg));
  Conn *cn = key ? g_hash_table_lookup(w->conns, key) : NULL;
  if (cn) { cn->ws = TRUE; }
  g_free(key);
  /* WS_PER_WINDOW × per_ip from one address outside (a proxy's visitors by
   * its word): anyone who types a call must not take every seat; per_ip 0
   * (no limit, or [access] off) = none */
  if (!client_local(w, msg, admin) && w->acc.per_ip) {
    char *a = remote_text(msg), *f = forwarded_for(msg);
    char *ip = g_strdup_printf("%s|%s", a, f ? f : "");
    g_free(a);
    g_free(f);
    const guint n = GPOINTER_TO_UINT(g_hash_table_lookup(w->ws_ip, ip));
    if (n >= WS_PER_WINDOW * w->acc.per_ip) {
      g_free(ip);
      g_free(token);
      soup_websocket_connection_close(conn, SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION, "busy");
      return FALSE;
    }
    g_hash_table_insert(w->ws_ip, g_strdup(ip), GUINT_TO_POINTER(n + 1));
    WsSeat *seat = g_new0(WsSeat, 1);
    seat->w = w;
    seat->ip = ip;
    g_signal_connect_data(conn, "closed", G_CALLBACK(ws_seat_free), seat, ws_seat_destroy, 0);
  }
  *admin_out = admin;
  *token_out = token;
  return TRUE;
}

static void ws_waterfall(SoupServer *srv, SoupServerMessage *msg, const char *path,
                         SoupWebsocketConnection *conn, gpointer user) {
  (void)srv; (void)path;
  SkimHdWeb *w = user;
  gboolean admin = FALSE;
  char *token = NULL;
  if (!ws_admit(w, msg, conn, &admin, &token)) { return; }
  char *peer = remote_text(msg);
  if (w->hooks.waterfall) {
    w->hooks.waterfall(conn, peer, token, w->hooks.user);
  } else {
    soup_websocket_connection_close(conn, SOUP_WEBSOCKET_CLOSE_NORMAL, "no waterfall");
  }
  g_free(peer);
  g_free(token);
}

/* A fast receiver (fastrx.h): admitted as the waterfall, [fastrx] access
 * judged by the hook. */
static void ws_fastrx(SoupServer *srv, SoupServerMessage *msg, const char *path,
                      SoupWebsocketConnection *conn, gpointer user) {
  (void)srv; (void)path;
  SkimHdWeb *w = user;
  gboolean admin = FALSE;
  char *token = NULL;
  if (!ws_admit(w, msg, conn, &admin, &token)) { return; }
  g_free(token);
  const SkimHdWebWho who = admin ? SKIM_HD_WEB_MANAGER
                         : client_local(w, msg, admin) ? SKIM_HD_WEB_LOCAL : SKIM_HD_WEB_PUBLIC;
  char *peer = remote_text(msg);
  if (w->hooks.fastrx) {
    w->hooks.fastrx(conn, peer, who, w->hooks.user);
  } else {
    soup_websocket_connection_close(conn, SOUP_WEBSOCKET_CLOSE_NORMAL, "no fast receivers");
  }
  g_free(peer);
}

SkimHdWeb *skim_hd_web_new(guint16 port, const char *const *settings_from,
                           const SkimHdWebHooks *hooks, GError **error) {
  SkimHdWeb *w = g_new0(SkimHdWeb, 1);
  w->hooks = *hooks;
  w->nets = nets_parse(settings_from);
  w->ptt_nets = nets_parse(PTT_LAN);
  w->conns = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, conn_free);
  w->per_ip = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  w->ws_ip = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  w->seats = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, seat_free);
  w->db_ip = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  w->defers = g_hash_table_new(g_direct_hash, g_direct_equal);
  w->seat_cut = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  w->online = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  w->srv = soup_server_new("server-header", "ionospotter", NULL);
  soup_server_add_early_handler(w->srv, NULL, early, w, NULL);
  soup_server_add_handler(w->srv, NULL, handler, w, NULL);
  /* the waterfall's rows; permessage-deflate is on by default */
  soup_server_add_websocket_handler(w->srv, "/ws/waterfall", NULL, NULL, ws_waterfall, w, NULL);
  soup_server_add_websocket_handler(w->srv, "/ws/fastrx", NULL, NULL, ws_fastrx, w, NULL);
  g_signal_connect(w->srv, "request-read", G_CALLBACK(on_request_read), w);
  g_signal_connect(w->srv, "request-finished", G_CALLBACK(on_request_done), w);
  g_signal_connect(w->srv, "request-aborted", G_CALLBACK(on_request_done), w);
  /* both families on one port, as soup_server_listen_all did; a backlog
   * that a burst of visitors does not overflow */
  w->svc = g_socket_service_new();
  g_socket_listener_set_backlog(G_SOCKET_LISTENER(w->svc), 128);
  if (!g_socket_listener_add_inet_port(G_SOCKET_LISTENER(w->svc), port, NULL, error)) {
    skim_hd_web_free(w);
    return NULL;
  }
  g_signal_connect(w->svc, "incoming", G_CALLBACK(on_incoming), w);
  g_socket_service_start(w->svc);
  w->sweep = g_timeout_add_seconds(1, conn_sweep, w);
  return w;
}

gboolean skim_hd_web_listen_tls(SkimHdWeb *w, guint16 port, GTlsCertificate *cert, GError **error) {
  if (w->svc_tls) { return TRUE; }
  GSocketService *svc = g_socket_service_new();
  g_socket_listener_set_backlog(G_SOCKET_LISTENER(svc), 128);
  if (!g_socket_listener_add_inet_port(G_SOCKET_LISTENER(svc), port, NULL, error)) {
    g_object_unref(svc);
    return FALSE;
  }
  w->cert = g_object_ref(cert);
  w->svc_tls = svc;
  g_signal_connect(svc, "incoming", G_CALLBACK(on_incoming_tls), w);
  g_socket_service_start(svc);
  return TRUE;
}

void skim_hd_web_set_manager(SkimHdWeb *w, SkimHdManager *m) { w->mgr = m; }

void skim_hd_web_set_relay_key(SkimHdWeb *w, const char *key) {
  g_free(w->relay_key);
  w->relay_key = key && key[0] ? g_strdup(key) : NULL;
}

void skim_hd_web_set_access(SkimHdWeb *w, const SkimHdWebAccess *a) {
  w->acc = *a;
  if (!seats_on(w)) {
    g_hash_table_remove_all(w->seats);
    g_hash_table_remove_all(w->seat_cut);
  }
}

void skim_hd_web_access_skew(SkimHdWeb *w, gint64 s) {
  w->skew += s;
  seats_sweep(w);
}

char *skim_hd_web_access_json(SkimHdWeb *w) {
  return g_strdup_printf("{\"used\":%u,\"per_ip\":%u,\"users\":%u,\"max_min\":%u,\"busy_min\":%u,"
                         "\"busy\":%s}", g_hash_table_size(w->seats), w->acc.per_ip, w->acc.users,
                         w->acc.max_min, w->acc.busy_min, seats_busy(w, seat_now(w)) ? "true" : "false");
}

void skim_hd_web_set_visitors(SkimHdWeb *w, SkimHdVisitors *v, const char *const *free_from) {
  w->vis = v;
  if (w->free_nets) { g_ptr_array_unref(w->free_nets); }
  w->free_nets = nets_parse(free_from);
}

void skim_hd_web_set_banner(SkimHdWeb *w, const char *dir, const char *text) {
  g_free(w->banner_dir);
  g_free(w->banner_text);
  w->banner_dir = g_strdup(dir);
  w->banner_text = g_strdup(text);
}

void skim_hd_web_set_link(SkimHdWeb *w, const char *const *origins, const char *app) {
  g_clear_pointer(&w->link_json, g_free);
  g_clear_pointer(&w->link_ancestors, g_free);
  GString *j = g_string_new("{\"origins\":["), *a = g_string_new(NULL);
  gboolean any = FALSE;
  guint n = 0;
  for (const char *const *o = origins; o && *o; o++, n++) {
    g_string_append_printf(j, "%s\"", n ? "," : "");
    skim_json_append(j, *o);
    g_string_append_c(j, '"');
    any = any || strcmp(*o, "*") == 0;
    /* a header's value: an origin is letters, digits and .-:_[]/ (config.h) */
    if (strspn(*o, "abcdefghijklmnopqrstuvwxyz0123456789.-:_[]/") == strlen(*o)) {
      g_string_append_printf(a, "%s%s", a->len ? " " : "", *o);
    }
  }
  g_string_append(j, "],\"app\":");
  if (app && app[0]) {
    g_string_append_c(j, '"');
    skim_json_append(j, app);
    g_string_append_c(j, '"');
  } else {
    g_string_append(j, "null");
  }
  g_string_append_c(j, '}');
  w->link_json = g_string_free(j, FALSE);
  if (any) { g_string_assign(a, "*"); }
  w->link_ancestors = a->len ? g_string_free(a, FALSE) : (g_string_free(a, TRUE), NULL);
}

void skim_hd_web_free(SkimHdWeb *w) {
  if (!w) { return; }
  g_free(w->relay_key);
  g_free(w->link_json);
  g_free(w->link_ancestors);
  if (w->sweep) { g_source_remove(w->sweep); }
  if (w->svc) {
    g_socket_service_stop(w->svc);
    g_socket_listener_close(G_SOCKET_LISTENER(w->svc));
    g_object_unref(w->svc);
  }
  if (w->svc_tls) {
    g_socket_service_stop(w->svc_tls);
    g_socket_listener_close(G_SOCKET_LISTENER(w->svc_tls));
    g_object_unref(w->svc_tls);
  }
  g_clear_object(&w->cert);
  g_free(w->banner_dir);
  g_free(w->banner_text);
  if (w->free_nets) { g_ptr_array_unref(w->free_nets); }
  if (w->srv) {
    soup_server_disconnect(w->srv);
    g_object_unref(w->srv);
  }
  g_ptr_array_unref(w->nets);
  g_ptr_array_unref(w->ptt_nets);
  g_hash_table_unref(w->conns);
  g_hash_table_unref(w->per_ip);
  g_hash_table_unref(w->ws_ip);
  g_hash_table_unref(w->seats);
  g_hash_table_unref(w->seat_cut);
  g_hash_table_unref(w->online);
  /* answers still to come find no web: they free themselves */
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, w->defers);
  while (g_hash_table_iter_next(&it, &k, NULL)) { ((SkimHdWebDefer *)k)->w = NULL; }
  g_hash_table_unref(w->defers);
  g_hash_table_unref(w->db_ip);
  g_free(w);
}
