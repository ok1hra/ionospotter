/* admin.c — see admin.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "admin.h"

#include "../headless/json.h"
#include "../headless/manager.h"

#include <glib/gstdio.h>
#include <string.h>

#define BODY_MAX   4096
#define LOG_LINES  2000
#define LOG_TAIL   (1 << 20)    /* … of the file's last bytes (a line: up to 400) */
#define NOTE_MAX   1000         /* the note's characters (UTF-8)             */

struct _SkimSrvAdmin {
  SkimSrvAdminConfig cfg;
  char *dir;
  GPtrArray *nets;              /* GInetAddressMask                          */
  SkimHdManager *mgr;
  gboolean note_on;             /* the note shown on the public page          */
  char *note;                   /* its text ("" = none), kept while it is off */
};

/* ---- who asks -------------------------------------------------------------------- */

/* The peer itself (never X-Forwarded-For: through apache nobody manages —
 * see admin.h), "" when the request came through a proxy. */
static char *direct_peer(SoupServerMessage *msg) {
  SoupMessageHeaders *h = soup_server_message_get_request_headers(msg);
  if (soup_message_headers_get_one(h, "X-Forwarded-For") || soup_message_headers_get_one(h, "Forwarded") ||
      soup_message_headers_get_one(h, "X-Real-IP") || soup_message_headers_get_one(h, "Via") ||
      soup_message_headers_get_one(h, "X-Forwarded-Host") || soup_message_headers_get_one(h, "X-Forwarded-Proto")) {
    return g_strdup("");
  }
  GSocketAddress *sa = soup_server_message_get_remote_address(msg);
  return G_IS_INET_SOCKET_ADDRESS(sa) ? g_inet_address_to_string(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(sa)))
                                      : g_strdup("");
}

static gboolean from_ok(SkimSrvAdmin *a, const char *addr) {
  if (!addr[0]) { return FALSE; }
  GInetAddress *ia = g_inet_address_new_from_string(addr);
  gboolean ok = FALSE;
  for (guint i = 0; ia && i < a->nets->len && !ok; i++) { ok = g_inet_address_mask_matches(a->nets->pdata[i], ia); }
  if (ia) { g_object_unref(ia); }
  return ok;
}

/* This machine by an address or its own name — another name that leads here
 * (a page's that turns its own to 127.0.0.1) is no manager's. */
static gboolean host_ok(SoupServerMessage *msg) {
  const char *host = soup_message_headers_get_one(soup_server_message_get_request_headers(msg), "Host");
  if (!host || !host[0]) { return TRUE; }                /* HTTP/1.0 */
  char *h = g_strdup(host[0] == '[' ? host + 1 : host);
  char *e = host[0] == '[' ? strchr(h, ']') : strrchr(h, ':');
  if (e) { *e = '\0'; }
  const gboolean ok = g_hostname_is_ip_address(h) || g_ascii_strcasecmp(h, "localhost") == 0 ||
                      g_ascii_strcasecmp(h, g_get_host_name()) == 0;
  g_free(h);
  return ok;
}

gboolean skim_srv_admin_near(SoupServerMessage *msg, gpointer admin) {
  char *addr = direct_peer(msg);
  const gboolean near = from_ok(admin, addr);
  g_free(addr);
  return near;
}

static char *cookie(SoupServerMessage *msg, const char *name) {
  const char *h = soup_message_headers_get_list(soup_server_message_get_request_headers(msg), "Cookie");
  if (!h) { return NULL; }
  char *out = NULL;
  char **parts = g_strsplit(h, ";", -1);
  for (char **p = parts; *p && !out; p++) {
    char *kv = g_strstrip(*p);
    const gsize n = strlen(name);
    if (strncmp(kv, name, n) == 0 && kv[n] == '=') { out = g_strdup(kv + n + 1); }
  }
  g_strfreev(parts);
  return out;
}

static gint64 now_s(void) { return g_get_real_time() / G_USEC_PER_SEC; }

/* An address that may manage, signed in. */
static gboolean is_manager(SkimSrvAdmin *a, SoupServerMessage *msg, const char *addr) {
  if (!from_ok(a, addr)) { return FALSE; }
  skim_hd_manager_refresh(a->mgr);
  char *t = cookie(msg, SKIM_MGR_COOKIE);
  const gboolean ok = t && skim_hd_manager_session_ok(a->mgr, t, now_s());
  g_free(t);
  return ok;
}

/* A POST from this server's own page (Origin's host = Host) — another site
 * cannot make a manager's browser change anything */
static gboolean same_origin(SoupServerMessage *msg) {
  SoupMessageHeaders *h = soup_server_message_get_request_headers(msg);
  const char *o = soup_message_headers_get_one(h, "Origin"), *host = soup_message_headers_get_one(h, "Host");
  const char *sfs = soup_message_headers_get_one(h, "Sec-Fetch-Site");
  if (sfs && strcmp(sfs, "same-origin") != 0) { return FALSE; }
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

static void reply(SkimSrvAdmin *a, SoupServerMessage *msg, const char *path, guint code, char *json) {
  skim_srv_web_reply(a->cfg.web, msg, path, code, "application/json", json);
}

static void reply_err(SkimSrvAdmin *a, SoupServerMessage *msg, const char *path, guint code, const char *why) {
  GString *o = g_string_new("{\"ok\":false,\"error\":\"");
  skim_json_append(o, why);
  g_string_append(o, "\"}");
  reply(a, msg, path, code, g_string_free(o, FALSE));
}

static void set_cookie(SoupServerMessage *msg, const char *value, gint64 max_age) {
  /* (no Secure: this is never behind https — an SSH tunnel's http://127.0.0.1) */
  char *c = g_strdup_printf("%s=%s; Path=/; Max-Age=%" G_GINT64_FORMAT "; HttpOnly; SameSite=Strict", SKIM_MGR_COOKIE,
                            value, max_age);
  soup_message_headers_append(soup_server_message_get_response_headers(msg), "Set-Cookie", c);
  g_free(c);
}

/* The form of a POST (x-www-form-urlencoded, ≤ BODY_MAX), or NULL. */
static GHashTable *form(SoupServerMessage *msg) {
  SoupMessageBody *b = soup_server_message_get_request_body(msg);
  if (!b || b->length > BODY_MAX) { return NULL; }
  GBytes *by = soup_message_body_flatten(b);
  gsize n = 0;
  const char *d = g_bytes_get_data(by, &n);
  char *s = g_strndup(d ? d : "", n);
  GHashTable *f = soup_form_decode(s);
  g_free(s);
  g_bytes_unref(by);
  return f;
}

static gboolean call_ok(const char *c) {
  const gsize n = c ? strlen(c) : 0;
  if (n < 3 || n > 15) { return FALSE; }
  for (const char *p = c; *p; p++) {
    if (!g_ascii_isalnum(*p) && *p != '/') { return FALSE; }
  }
  return TRUE;
}

/* ---- the note: a strip under the public page's top bar ------------------------------ */

/* <state>/note.ini, [note] on + text (GKeyFile escapes the lines) */
static char *note_path(SkimSrvAdmin *a) { return g_build_filename(a->dir, "note.ini", NULL); }

static void note_load(SkimSrvAdmin *a) {
  char *p = note_path(a);
  GKeyFile *k = g_key_file_new();
  if (g_key_file_load_from_file(k, p, G_KEY_FILE_NONE, NULL)) {
    a->note_on = g_key_file_get_boolean(k, "note", "on", NULL);
    a->note = g_key_file_get_string(k, "note", "text", NULL);
  }
  if (!a->note || !g_utf8_validate(a->note, -1, NULL)) { g_free(a->note); a->note = g_strdup(""); }
  g_key_file_unref(k);
  g_free(p);
}

static gboolean note_save(SkimSrvAdmin *a, GError **error) {
  GKeyFile *k = g_key_file_new();
  g_key_file_set_boolean(k, "note", "on", a->note_on);
  g_key_file_set_string(k, "note", "text", a->note);
  char *p = note_path(a);
  const gboolean ok = g_key_file_save_to_file(k, p, error);
  g_free(p);
  g_key_file_unref(k);
  return ok;
}

const char *skim_srv_admin_note(SkimSrvAdmin *a) {
  return a && a->note_on && a->note && a->note[0] ? a->note : NULL;
}

/* ---- the answers ----------------------------------------------------------------- */

static void get_state(SkimSrvAdmin *a, SoupServerMessage *msg, const char *path, const char *addr) {
  const gboolean may = from_ok(a, addr), mgr = may && is_manager(a, msg, addr);
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"ok\":true,\"allowed\":%s,\"manager\":%s,\"password\":%s", may ? "true" : "false",
                         mgr ? "true" : "false", skim_hd_manager_has_password(a->mgr) ? "true" : "false");
  if (mgr && a->cfg.state_cb) {
    char *st = a->cfg.state_cb(a->cfg.user);
    g_string_append_printf(o, ",\"server\":%s", st);
    g_free(st);
  }
  if (mgr) {
    g_string_append_printf(o, ",\"note\":{\"on\":%s,\"text\":\"", a->note_on ? "true" : "false");
    skim_json_append(o, a->note);
    g_string_append(o, "\"}");
  }
  g_string_append_c(o, '}');
  reply(a, msg, path, 200, g_string_free(o, FALSE));
}

/* The stations kept, each with its online state. */
static void get_clients(SkimSrvAdmin *a, SoupServerMessage *msg, const char *path) {
  char *kept = skim_srv_clients_json(a->cfg.clients);
  char *on = skim_srv_up_json(a->cfg.up, NULL);
  char *j = g_strdup_printf("{\"ok\":true,\"kept\":%s,\"online\":%s}", kept, on);
  g_free(kept);
  g_free(on);
  reply(a, msg, path, 200, j);
}

/* A day's visitors' log, its last lines (newest last); the days there. */
/* A file's last max bytes, from the start of a line; NULL = none. */
static char *tail(const char *path, glong max) {
  FILE *f = g_fopen(path, "r");
  if (!f) { return NULL; }
  char *b = NULL;
  if (fseek(f, 0, SEEK_END) == 0) {
    const glong n = ftell(f), from = MAX(0, n - max);
    if (n >= 0 && fseek(f, from, SEEK_SET) == 0) {
      b = g_malloc(n - from + 1);
      b[fread(b, 1, n - from, f)] = '\0';
      char *nl = from ? strchr(b, '\n') : NULL;
      if (nl) { memmove(b, nl + 1, strlen(nl)); }
    }
  }
  fclose(f);
  return b;
}

static void get_access(SkimSrvAdmin *a, SoupServerMessage *msg, const char *path, GHashTable *q) {
  const char *day = q ? g_hash_table_lookup(q, "day") : NULL;
  char today[16];
  GDateTime *now = g_date_time_new_now_utc();
  char *t = g_date_time_format(now, "%Y%m%d");
  g_strlcpy(today, t, sizeof(today));
  g_free(t);
  g_date_time_unref(now);
  if (!day || !day[0]) { day = today; }
  gboolean dok = strlen(day) == 8;
  for (const char *p = day; dok && *p; p++) { dok = g_ascii_isdigit(*p); }
  if (!dok) { reply_err(a, msg, path, 400, "day=YYYYMMDD"); return; }
  GString *o = g_string_new("{\"ok\":true,\"days\":[");
  GDir *d = g_dir_open(a->dir, 0, NULL);
  GPtrArray *days = g_ptr_array_new_with_free_func(g_free);
  const char *n;
  while (d && (n = g_dir_read_name(d))) {
    if (g_str_has_prefix(n, "access-") && g_str_has_suffix(n, ".tsv") && strlen(n) == 19) {
      g_ptr_array_add(days, g_strndup(n + 7, 8));
    }
  }
  if (d) { g_dir_close(d); }
  g_ptr_array_sort(days, (GCompareFunc)g_strcmp0);
  for (guint i = 0; i < days->len; i++) {
    g_string_append_printf(o, "%s\"%s\"", i ? "," : "", (char *)days->pdata[i]);
  }
  g_ptr_array_unref(days);
  g_string_append_printf(o, "],\"day\":\"%s\",\"lines\":[", day);
  char *name = g_strdup_printf("access-%s.tsv", day);
  char *p = g_build_filename(a->dir, name, NULL);
  char *text = tail(p, LOG_TAIL);
  if (text) {
    char **ln = g_strsplit(text, "\n", -1);
    const guint total = g_strv_length(ln);
    guint first = total > LOG_LINES + 1 ? total - LOG_LINES - 1 : 0, k = 0;
    for (guint i = first; i < total; i++) {
      if (!ln[i][0]) { continue; }
      char **f = g_strsplit(ln[i], "\t", 6);
      if (g_strv_length(f) >= 5) {
        g_string_append_printf(o, "%s[%s,\"", k++ ? "," : "", f[0]);
        skim_json_append(o, f[1]);
        g_string_append(o, "\",\"");
        skim_json_append(o, f[2]);
        g_string_append(o, "\",\"");
        skim_json_append(o, f[3]);
        g_string_append_printf(o, "\",%u,\"", (guint)g_ascii_strtoull(f[4], NULL, 10));
        skim_json_append(o, f[5] ? f[5] : "");
        g_string_append(o, "\"]");
      }
      g_strfreev(f);
    }
    g_strfreev(ln);
    g_free(text);
  }
  g_free(p);
  g_free(name);
  g_string_append(o, "]}");
  reply(a, msg, path, 200, g_string_free(o, FALSE));
}

static void post_login(SkimSrvAdmin *a, SoupServerMessage *msg, const char *path, const char *addr, GHashTable *f) {
  const gint64 now = now_s();
  const char *pw = f ? g_hash_table_lookup(f, "password") : NULL;
  const char *setup = f ? g_hash_table_lookup(f, "setup") : NULL;
  if (!skim_hd_manager_may_try(a->mgr, addr, now)) {
    reply_err(a, msg, path, 429, "too many wrong passwords — a minute");
    return;
  }
  if (!skim_hd_manager_has_password(a->mgr)) {           /* the first: with the setup code */
    GError *e = NULL;
    if (!setup || !skim_hd_manager_setup_ok(a->mgr, setup)) {
      skim_hd_manager_failed(a->mgr, addr, now);
      char *w = g_strdup_printf("the setup code is wrong — it is in the Panorama's log and in %s",
                                skim_hd_manager_setup_path(a->mgr));
      reply_err(a, msg, path, 403, w);
      g_free(w);
      return;
    }
    if (!pw || !skim_hd_manager_set_password(a->mgr, pw, &e)) {
      reply_err(a, msg, path, 400, e ? e->message : "a password of 8 characters at least");
      g_clear_error(&e);
      return;
    }
    g_message("admin: the manager's password set from %s", addr);
  } else if (!pw || !skim_hd_manager_check_password(a->mgr, pw)) {
    skim_hd_manager_failed(a->mgr, addr, now);
    g_message("admin: a wrong password from %s", addr);
    reply_err(a, msg, path, 403, "wrong password");
    return;
  }
  char *t = skim_hd_manager_session_new(a->mgr, now);
  set_cookie(msg, t, SKIM_MGR_MAX_AGE_S);
  g_free(t);
  g_message("admin: the manager signed in from %s", addr);
  reply(a, msg, path, 200, g_strdup("{\"ok\":true}"));
}

static void post_password(SkimSrvAdmin *a, SoupServerMessage *msg, const char *path, const char *addr, GHashTable *f) {
  const char *old = f ? g_hash_table_lookup(f, "old") : NULL, *pw = f ? g_hash_table_lookup(f, "password") : NULL;
  const gint64 now = now_s();
  if (!skim_hd_manager_may_try(a->mgr, addr, now)) { reply_err(a, msg, path, 429, "too many wrong passwords — a minute"); return; }
  if (!old || !skim_hd_manager_check_password(a->mgr, old)) {
    skim_hd_manager_failed(a->mgr, addr, now);
    reply_err(a, msg, path, 403, "the present password is wrong");
    return;
  }
  GError *e = NULL;
  if (!pw || !skim_hd_manager_set_password(a->mgr, pw, &e)) {
    reply_err(a, msg, path, 400, e ? e->message : "a password of 8 characters at least");
    g_clear_error(&e);
    return;
  }
  char *t = skim_hd_manager_session_new(a->mgr, now);    /* a new key: every other session ends */
  set_cookie(msg, t, SKIM_MGR_MAX_AGE_S);
  g_free(t);
  g_message("admin: the manager's password changed from %s", addr);
  reply(a, msg, path, 200, g_strdup("{\"ok\":true}"));
}

static void post_client(SkimSrvAdmin *a, SoupServerMessage *msg, const char *path, const char *addr, GHashTable *f) {
  const char *call = f ? g_hash_table_lookup(f, "call") : NULL, *act = f ? g_hash_table_lookup(f, "action") : NULL;
  char up[16] = "";
  if (call) { g_strlcpy(up, call, sizeof(up)); }
  for (char *p = up; *p; p++) { *p = g_ascii_toupper(*p); }
  if (!call_ok(up) || !act) { reply_err(a, msg, path, 400, "call=… action=release|block|unblock|drop"); return; }
  gboolean ok = TRUE;
  if (strcmp(act, "release") == 0) {
    ok = skim_srv_clients_release(a->cfg.clients, up);
    if (ok) { skim_srv_up_kick(a->cfg.up, up, "key", "the Panorama's manager released this call's key — connect again"); }
  } else if (strcmp(act, "block") == 0) {
    skim_srv_clients_block(a->cfg.clients, up, TRUE);
    skim_srv_up_kick(a->cfg.up, up, "blocked", "the Panorama's manager blocked this call");
  } else if (strcmp(act, "unblock") == 0) {
    skim_srv_clients_block(a->cfg.clients, up, FALSE);
  } else if (strcmp(act, "drop") == 0) {
    ok = skim_srv_up_kick(a->cfg.up, up, "full", "the Panorama's manager dropped the connection");
  } else {
    reply_err(a, msg, path, 400, "action=release|block|unblock|drop");
    return;
  }
  g_message("admin: %s %s from %s%s", act, up, addr, ok ? "" : " (nothing to do)");
  reply(a, msg, path, 200, g_strdup_printf("{\"ok\":%s}", ok ? "true" : "false"));
}

/* the updater: check, install (a staged version at once, else after its
 * download and checks), rollback — then the process restarts by itself */
static void post_update(SkimSrvAdmin *a, SoupServerMessage *msg, const char *path, const char *addr, GHashTable *f) {
  const char *act = f ? g_hash_table_lookup(f, "action") : NULL;
  if (!act || (strcmp(act, "check") != 0 && strcmp(act, "install") != 0 && strcmp(act, "rollback") != 0)) {
    reply_err(a, msg, path, 400, "action=check|install|rollback");
    return;
  }
  if (!a->cfg.update_cb) { reply_err(a, msg, path, 409, "no updater here"); return; }
  char *why = a->cfg.update_cb(act, a->cfg.user);
  g_message("admin: update %s from %s%s%s", act, addr, why ? " — " : "", why ? why : "");
  if (why) {
    reply_err(a, msg, path, 409, why);
    g_free(why);
    return;
  }
  reply(a, msg, path, 200, g_strdup("{\"ok\":true}"));
}

/* the note: on=1|0, text=… (≤ NOTE_MAX characters; CR LF → LF, other
 * control characters out); on with an empty text = off */
static void post_note(SkimSrvAdmin *a, SoupServerMessage *msg, const char *path, const char *addr, GHashTable *f) {
  const char *on = f ? g_hash_table_lookup(f, "on") : NULL, *text = f ? g_hash_table_lookup(f, "text") : NULL;
  if (!on || !text || !g_utf8_validate(text, -1, NULL)) { reply_err(a, msg, path, 400, "on=1|0 text=…"); return; }
  if (g_utf8_strlen(text, -1) > NOTE_MAX) {
    char *w = g_strdup_printf("the note: %d characters at most", NOTE_MAX);
    reply_err(a, msg, path, 400, w);
    g_free(w);
    return;
  }
  GString *t = g_string_new(NULL);
  for (const char *c = text; *c; c++) {
    if (*c == '\r') { continue; }
    if ((guchar)*c < 0x20 && *c != '\n' && *c != '\t') { continue; }
    g_string_append_c(t, *c == '\t' ? ' ' : *c);
  }
  char *clean = g_strstrip(g_string_free(t, FALSE));
  g_free(a->note);
  a->note = clean;
  a->note_on = strcmp(on, "1") == 0 && clean[0];
  GError *e = NULL;
  if (!note_save(a, &e)) {
    g_warning("admin: the note not saved: %s", e->message);
    reply_err(a, msg, path, 500, e->message);
    g_clear_error(&e);
    return;
  }
  g_message("admin: the note %s from %s", a->note_on ? "shown" : "hidden", addr);
  reply(a, msg, path, 200, g_strdup_printf("{\"ok\":true,\"on\":%s}", a->note_on ? "true" : "false"));
}

static void on_admin(SoupServer *srv, SoupServerMessage *msg, const char *path, GHashTable *q, gpointer user) {
  SkimSrvAdmin *a = user;
  (void)srv;
  char *addr = direct_peer(msg);
  const gboolean post = strcmp(soup_server_message_get_method(msg), "POST") == 0;
  if (!post && strcmp(soup_server_message_get_method(msg), "GET") != 0) {
    reply_err(a, msg, path, 405, "GET or POST");
  } else if (!from_ok(a, addr)) {                       /* not even the sign-in: from elsewhere nothing */
    reply_err(a, msg, path, 403, addr[0] ? "not from this address ([admin] from)"
                                          : "never through the proxy — an SSH tunnel to the Panorama's listen port (docs/SERVER.md \"The manager\")");
  } else if (!host_ok(msg)) {
    reply_err(a, msg, path, 403, "by this machine's address (http://127.0.0.1:8090/admin.html), not by another name");
  } else if (!post && strcmp(path, "/api/admin/state") == 0) {
    get_state(a, msg, path, addr);
  } else if (post && !same_origin(msg)) {
    reply_err(a, msg, path, 403, "from the Panorama's own page only");
  } else if (post && strcmp(path, "/api/admin/login") == 0) {
    GHashTable *f = form(msg);
    post_login(a, msg, path, addr, f);
    if (f) { g_hash_table_unref(f); }
  } else if (!is_manager(a, msg, addr)) {
    reply_err(a, msg, path, 401, "sign in");
  } else if (post && strcmp(path, "/api/admin/logout") == 0) {
    set_cookie(msg, "", 0);
    reply(a, msg, path, 200, g_strdup("{\"ok\":true}"));
  } else if (post && strcmp(path, "/api/admin/password") == 0) {
    GHashTable *f = form(msg);
    post_password(a, msg, path, addr, f);
    if (f) { g_hash_table_unref(f); }
  } else if (post && strcmp(path, "/api/admin/client") == 0) {
    GHashTable *f = form(msg);
    post_client(a, msg, path, addr, f);
    if (f) { g_hash_table_unref(f); }
  } else if (post && strcmp(path, "/api/admin/update") == 0) {
    GHashTable *f = form(msg);
    post_update(a, msg, path, addr, f);
    if (f) { g_hash_table_unref(f); }
  } else if (post && strcmp(path, "/api/admin/note") == 0) {
    GHashTable *f = form(msg);
    post_note(a, msg, path, addr, f);
    if (f) { g_hash_table_unref(f); }
  } else if (!post && strcmp(path, "/api/admin/clients") == 0) {
    get_clients(a, msg, path);
  } else if (!post && strcmp(path, "/api/admin/access") == 0) {
    get_access(a, msg, path, q);
  } else {
    reply_err(a, msg, path, 404, "no such question");
  }
  g_free(addr);
}

SkimSrvAdmin *skim_srv_admin_new(SoupServer *srv, const SkimSrvAdminConfig *cfg, GError **error) {
  SkimSrvAdmin *a = g_new0(SkimSrvAdmin, 1);
  a->cfg = *cfg;
  a->dir = g_strdup(cfg->state_dir);
  a->nets = g_ptr_array_new_with_free_func(g_object_unref);
  static const char *const LOCAL[] = { "127.0.0.1/32", "::1/128", NULL };
  for (const char *const *c = cfg->from && cfg->from[0] ? cfg->from : LOCAL; *c; c++) {
    char *s = g_strstrip(g_strdup(*c));
    if (!s[0]) { g_free(s); continue; }
    GInetAddressMask *m = g_inet_address_mask_new_from_string(s, error);
    g_free(s);
    if (!m) {
      skim_srv_admin_free(a);
      return NULL;
    }
    g_ptr_array_add(a->nets, m);
  }
  a->mgr = skim_hd_manager_new(cfg->state_dir, error);
  if (!a->mgr) {
    skim_srv_admin_free(a);
    return NULL;
  }
  if (!skim_hd_manager_has_password(a->mgr)) {
    g_message("admin: no manager's password yet — open /admin.html and set one with the setup code %s "
              "(also in %s), or --set-password", skim_hd_manager_setup_code(a->mgr), skim_hd_manager_setup_path(a->mgr));
  }
  note_load(a);
  soup_server_add_handler(srv, "/api/admin", on_admin, a, NULL);
  return a;
}

void skim_srv_admin_free(SkimSrvAdmin *a) {
  if (!a) { return; }
  skim_hd_manager_free(a->mgr);
  g_ptr_array_unref(a->nets);
  g_free(a->note);
  g_free(a->dir);
  g_free(a);
}
