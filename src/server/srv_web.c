/* srv_web.c — see srv_web.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "srv_web.h"

#include "limit.h"
#include "up_srv.h"
#include "visits.h"

#include <glib/gstdio.h>
#include <string.h>

#define RES "/ionospotter/server"
#define API_EVERY_S 600
#define DAY_MAX     (64 << 20)     /* a day's log, and lines a second: a flood is not all written down */
#define LINES_PER_S 10
#define LINES_MAX   600

struct _SkimSrvWeb {
  char *dir;
  guint keep_days;
  SkimSrvVisits *visits;        /* who signed in; NULL = nobody does          */
  GHashTable *api_seen;         /* "addr call path" → monotonic s             */
  char day[12];
  FILE *f;
  gsize day_n;
  gboolean day_full;
  SkimSrvBucket lines;
};

static const struct { const char *ext, *type; } TYPES[] = {
  { ".html", "text/html; charset=utf-8" }, { ".js", "text/javascript; charset=utf-8" },
  { ".css", "text/css; charset=utf-8" },   { ".svg", "image/svg+xml" },
  { ".woff2", "font/woff2" },              { ".png", "image/png" },
  { ".json", "application/json" },
};

static void harden(SoupServerMessage *msg, gboolean own_frame) {
  SoupMessageHeaders *h = soup_server_message_get_response_headers(msg);
  /* the sockets of this host by name too ('self' alone leaves ws: out in
   * older browsers); a Host of other characters gets 'self' alone */
  const char *host = soup_message_headers_get_one(soup_server_message_get_request_headers(msg), "Host");
  gboolean hok = host && host[0] && strlen(host) < 100;
  for (const char *p = host; hok && *p; p++) { hok = g_ascii_isalnum(*p) || strchr(".-:[]", *p); }
  char *csp = g_strdup_printf("default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; "
                              "img-src 'self' data: blob:; connect-src 'self'%s%s%s%s; font-src 'self'; "
                              "frame-ancestors %s; base-uri 'none'; form-action 'self'",
                              hok ? " wss://" : "", hok ? host : "", hok ? " ws://" : "", hok ? host : "",
                              own_frame ? "'self'" : "'none'");
  soup_message_headers_replace(h, "X-Content-Type-Options", "nosniff");
  soup_message_headers_replace(h, "X-Frame-Options", own_frame ? "SAMEORIGIN" : "DENY");
  soup_message_headers_replace(h, "Referrer-Policy", "no-referrer");
  soup_message_headers_replace(h, "Content-Security-Policy", csp);
  g_free(csp);
}
void skim_srv_web_harden(SoupServerMessage *msg) { harden(msg, FALSE); }
void skim_srv_web_harden_rx(SoupServerMessage *msg) { harden(msg, TRUE); }

/* ---- what a request carries ------------------------------------------------------ */

char *skim_srv_web_cookie(SoupServerMessage *msg, const char *name) {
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

gboolean skim_srv_web_own_page(SoupServerMessage *msg) {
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

GHashTable *skim_srv_web_form(SoupServerMessage *msg, goffset max) {
  SoupMessageBody *b = soup_server_message_get_request_body(msg);
  if (!b || b->length > max) { return NULL; }
  GBytes *by = soup_message_body_flatten(b);
  gsize n = 0;
  const char *d = g_bytes_get_data(by, &n);
  char *s = g_strndup(d ? d : "", n);
  GHashTable *f = soup_form_decode(s);
  g_free(s);
  g_bytes_unref(by);
  return f;
}

/* Before a body is read (libsoup takes it whole first): only a short form, with
 * its length. The manager's part has its own handler, behind its own address. */
static void early(SoupServer *srv, SoupServerMessage *msg, const char *path, GHashTable *q, gpointer user) {
  (void)srv;
  (void)path;
  (void)q;
  (void)user;
  SoupMessageHeaders *h = soup_server_message_get_request_headers(msg);
  const SoupEncoding enc = soup_message_headers_get_encoding(h);
  const gboolean open_end = enc == SOUP_ENCODING_CHUNKED || enc == SOUP_ENCODING_EOF;
  if (!open_end && (enc != SOUP_ENCODING_CONTENT_LENGTH || soup_message_headers_get_content_length(h) <= SKIM_SRV_VISIT_BODY)) {
    return;
  }
  soup_message_headers_replace(soup_server_message_get_response_headers(msg), "Connection", "close");
  skim_srv_web_reply(NULL, msg, path, 413, "text/plain", g_strdup("too large\n"));
}

void skim_srv_web_short_bodies(SoupServer *srv, const char *path) {
  soup_server_add_early_handler(srv, path, early, NULL, NULL);
}

static void clean(GString *o, const char *s, gsize max) {
  gsize n = 0;
  for (const char *p = s ? s : ""; *p && n < max; p++, n++) {
    g_string_append_c(o, (guchar)*p < 0x20 || *p == 0x7f ? ' ' : *p);
  }
  if (!s || !s[0]) { g_string_append_c(o, '-'); }
}

static void sweep(SkimSrvWeb *w) {
  GDir *d = g_dir_open(w->dir, 0, NULL);
  if (!d) { return; }
  GDateTime *now = g_date_time_new_now_utc();
  GDateTime *old = g_date_time_add_days(now, -(gint)w->keep_days);
  char *cut = g_date_time_format(old, "access-%Y%m%d.tsv");
  const char *n;
  while ((n = g_dir_read_name(d))) {
    if (g_str_has_prefix(n, "access-") && g_str_has_suffix(n, ".tsv") && strlen(n) == strlen(cut) &&
        strcmp(n, cut) < 0) {
      char *p = g_build_filename(w->dir, n, NULL);
      g_unlink(p);
      g_free(p);
    }
  }
  g_free(cut);
  g_date_time_unref(old);
  g_date_time_unref(now);
  g_dir_close(d);
}

void skim_srv_web_log(SkimSrvWeb *w, SoupServerMessage *msg, const char *path, guint code) {
  if (!w) { return; }
  char *addr = skim_srv_remote(msg);
  char call[SKIM_VIS_CALL_MAX + 1];
  skim_srv_visits_call(w->visits, msg, call);
  const gint64 mono = g_get_monotonic_time() / G_USEC_PER_SEC;
  if (g_str_has_prefix(path, "/api/")) {        /* the page polls: once in 10 min */
    char *k = g_strdup_printf("%s %s %s", addr, call, code == 404 ? "404" : path);   /* made-up ones: one */
    const gpointer seen = g_hash_table_lookup(w->api_seen, k);
    if (seen && mono - GPOINTER_TO_SIZE(seen) < API_EVERY_S) {
      g_free(k);
      g_free(addr);
      return;
    }
    g_hash_table_replace(w->api_seen, k, GSIZE_TO_POINTER((gsize)mono));
    if (g_hash_table_size(w->api_seen) > 50000) { g_hash_table_remove_all(w->api_seen); }
  }
  if (!skim_srv_take(&w->lines, LINES_PER_S, LINES_MAX)) {
    g_free(addr);
    return;
  }
  GDateTime *now = g_date_time_new_now_utc();
  char *day = g_date_time_format(now, "%Y%m%d");
  if (strcmp(day, w->day) != 0 || !w->f) {
    if (w->f) { fclose(w->f); }
    char *name = g_strdup_printf("access-%s.tsv", day);
    char *p = g_build_filename(w->dir, name, NULL);
    w->f = g_fopen(p, "a");
    if (w->f) { g_chmod(p, 0600); }
    GStatBuf st;
    w->day_n = w->f && g_stat(p, &st) == 0 ? (gsize)st.st_size : 0;
    w->day_full = FALSE;
    g_free(p);
    g_free(name);
    g_strlcpy(w->day, day, sizeof(w->day));
    sweep(w);
  }
  if (w->f && w->day_n >= DAY_MAX) {
    if (!w->day_full) { g_warning("access: today's log is full (%d MB)", DAY_MAX >> 20); }
    w->day_full = TRUE;
  } else if (w->f) {
    GString *o = g_string_new(NULL);
    g_string_append_printf(o, "%" G_GINT64_FORMAT "\t%s\t%s\t", g_date_time_to_unix(now), addr,
                           soup_server_message_get_method(msg));
    clean(o, path, 200);
    g_string_append_printf(o, "\t%u\t", code);
    clean(o, soup_message_headers_get_one(soup_server_message_get_request_headers(msg), "User-Agent"), 120);
    g_string_append_printf(o, "\t%s\n", call[0] ? call : "-");
    fputs(o->str, w->f);
    fflush(w->f);
    w->day_n += o->len;
    g_string_free(o, TRUE);
  }
  g_free(day);
  g_date_time_unref(now);
  g_free(addr);
}

void skim_srv_web_reply(SkimSrvWeb *w, SoupServerMessage *msg, const char *path, guint code,
                        const char *type, char *body) {
  skim_srv_web_harden(msg);
  SoupMessageHeaders *h = soup_server_message_get_response_headers(msg);
  soup_message_headers_replace(h, "Cache-Control", "no-store");
  soup_server_message_set_status(msg, code, NULL);
  soup_server_message_set_response(msg, type, SOUP_MEMORY_TAKE, body, strlen(body));
  skim_srv_web_log(w, msg, path, code);
}

void skim_srv_web_reply_bytes(SkimSrvWeb *w, SoupServerMessage *msg, const char *path, const char *type, GBytes *body) {
  skim_srv_web_harden(msg);
  SoupMessageHeaders *h = soup_server_message_get_response_headers(msg);
  soup_message_headers_replace(h, "Cache-Control", "no-store");
  soup_message_headers_set_content_type(h, type, NULL);
  soup_server_message_set_status(msg, 200, NULL);
  soup_message_body_append_bytes(soup_server_message_get_response_body(msg), body);
  skim_srv_web_log(w, msg, path, 200);
}

static void on_file(SoupServer *srv, SoupServerMessage *msg, const char *path, GHashTable *q, gpointer user) {
  SkimSrvWeb *w = user;
  (void)srv;
  (void)q;
  const char *m = soup_server_message_get_method(msg);
  if (strcmp(m, "GET") != 0 && strcmp(m, "HEAD") != 0) {
    skim_srv_web_reply(w, msg, path, 405, "text/plain", g_strdup("GET only\n"));
    return;
  }
  const char *rel = strcmp(path, "/") == 0 ? "/index.html" : path;
  if (strstr(rel, "..") || strlen(rel) > 120) {
    skim_srv_web_reply(w, msg, path, 404, "text/plain", g_strdup("not here\n"));
    return;
  }
  char *res = g_strconcat(RES, rel, NULL);
  GBytes *b = g_resources_lookup_data(res, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
  g_free(res);
  if (!b) {
    skim_srv_web_reply(w, msg, path, 404, "text/plain", g_strdup("not here\n"));
    return;
  }
  const char *type = "application/octet-stream";
  for (guint i = 0; i < G_N_ELEMENTS(TYPES); i++) {
    if (g_str_has_suffix(rel, TYPES[i].ext)) { type = TYPES[i].type; }
  }
  skim_srv_web_harden(msg);
  soup_message_headers_replace(soup_server_message_get_response_headers(msg), "Cache-Control", "no-cache");
  soup_server_message_set_status(msg, 200, NULL);
  gsize len = 0;
  const char *data = g_bytes_get_data(b, &len);
  soup_server_message_set_response(msg, type, SOUP_MEMORY_COPY, data, len);
  g_bytes_unref(b);
  if (g_str_has_suffix(rel, ".html")) { skim_srv_web_log(w, msg, path, 200); }   /* a page, not its every file */
}

SkimSrvWeb *skim_srv_web_new(SoupServer *srv, const char *state_dir, guint keep_days, SkimSrvVisits *visits) {
  SkimSrvWeb *w = g_new0(SkimSrvWeb, 1);
  w->dir = g_strdup(state_dir);
  w->keep_days = keep_days ? keep_days : 30;
  w->api_seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  w->visits = visits;
  soup_server_add_handler(srv, "/", on_file, w, NULL);
  skim_srv_web_short_bodies(srv, "/");
  return w;
}

void skim_srv_web_free(SkimSrvWeb *w) {
  if (!w) { return; }
  if (w->f) { fclose(w->f); }
  g_hash_table_destroy(w->api_seen);
  g_free(w->dir);
  g_free(w);
}
