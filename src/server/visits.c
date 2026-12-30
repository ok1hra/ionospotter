/* visits.c — see visits.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "visits.h"

#include "limit.h"
#include "srv_web.h"
#include "up_srv.h"

#include <string.h>

#define SIGNINS_ADDR 10          /* a minute from an address, */
#define SIGNINS_ALL  300         /* … and in all              */
#define ADDRS_MAX    5000
#define TICK_S       30
#define SHOWN        500         /* visits and refusals the manager's page gets */

struct _SkimSrvVisits {
  SkimHdVisitors *log;
  gboolean (*near)(SoupServerMessage *msg, gpointer user);
  gpointer near_user;
  SkimSrvBucket all;
  GHashTable *addrs;             /* whose address (skim_srv_group) → SkimSrvBucket* */
  guint tick;
};

static gint64 now_s(void) { return g_get_real_time() / G_USEC_PER_SEC; }

static gboolean tick(gpointer data) {
  skim_hd_visitors_tick(((SkimSrvVisits *)data)->log, now_s());
  return G_SOURCE_CONTINUE;
}

SkimSrvVisits *skim_srv_visits_new(const char *state_dir, GError **error) {
  SkimHdVisitors *log = skim_hd_visitors_new(state_dir, error);
  if (!log) { return NULL; }
  SkimSrvVisits *v = g_new0(SkimSrvVisits, 1);
  v->log = log;
  v->addrs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  v->tick = g_timeout_add_seconds(TICK_S, tick, v);
  return v;
}

void skim_srv_visits_free(SkimSrvVisits *v) {
  if (!v) { return; }
  g_source_remove(v->tick);
  skim_hd_visitors_free(v->log);
  g_hash_table_destroy(v->addrs);
  g_free(v);
}

void skim_srv_visits_near(SkimSrvVisits *v, gboolean (*is)(SoupServerMessage *msg, gpointer user), gpointer user) {
  if (!v) { return; }
  v->near = is;
  v->near_user = user;
}

static gboolean is_free(SkimSrvVisits *v, SoupServerMessage *msg) {
  return !v || (v->near && v->near(msg, v->near_user));
}

/* The token a request carries, checked (its call in call), or NULL. */
static char *token_of(SkimSrvVisits *v, SoupServerMessage *msg, char call[SKIM_VIS_CALL_MAX + 1]) {
  call[0] = '\0';
  char *t = v ? skim_srv_web_cookie(msg, SKIM_SRV_VISIT_COOKIE) : NULL;
  if (t && !skim_hd_visitors_check(v->log, t, now_s(), call)) { g_clear_pointer(&t, g_free); }
  return t;
}

char *skim_srv_visits_token(SkimSrvVisits *v, SoupServerMessage *msg) {
  char call[SKIM_VIS_CALL_MAX + 1];
  return token_of(v, msg, call);
}

void skim_srv_visits_call(SkimSrvVisits *v, SoupServerMessage *msg, char call[SKIM_VIS_CALL_MAX + 1]) {
  g_free(token_of(v, msg, call));
}

gboolean skim_srv_visits_may(SkimSrvVisits *v, SoupServerMessage *msg) {
  if (is_free(v, msg)) { return TRUE; }
  char call[SKIM_VIS_CALL_MAX + 1];
  char *t = token_of(v, msg, call);
  if (!t) { return FALSE; }
  char *addr = skim_srv_remote(msg);
  skim_hd_visitors_seen(v->log, t, call, addr, NULL, now_s());
  g_free(addr);
  g_free(t);
  return TRUE;
}

/* apache on this machine says the visitor came over https */
static gboolean over_https(SoupServerMessage *msg) {
  GSocketAddress *sa = soup_server_message_get_remote_address(msg);
  const char *p = soup_message_headers_get_one(soup_server_message_get_request_headers(msg), "X-Forwarded-Proto");
  return p && strcmp(p, "https") == 0 && G_IS_INET_SOCKET_ADDRESS(sa) &&
         g_inet_address_get_is_loopback(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(sa)));
}

static void set_cookie(SoupServerMessage *msg, const char *value, gint max_age) {
  char *c = g_strdup_printf(SKIM_SRV_VISIT_COOKIE "=%s; Max-Age=%d; Path=/; HttpOnly; SameSite=Strict%s", value,
                            max_age, over_https(msg) ? "; Secure" : "");
  soup_message_headers_append(soup_server_message_get_response_headers(msg), "Set-Cookie", c);
  g_free(c);
}

/* One more sign-in now? The address's own first: one that floods takes
 * nothing from the others' 300. */
static gboolean rate_ok(SkimSrvVisits *v, const char *addr) {
  char *who = skim_srv_group(addr);
  SkimSrvBucket *b = g_hash_table_lookup(v->addrs, who);
  if (!b) {
    if (g_hash_table_size(v->addrs) >= ADDRS_MAX) { g_hash_table_remove_all(v->addrs); }
    b = g_new0(SkimSrvBucket, 1);
    g_hash_table_insert(v->addrs, g_strdup(who), b);
  }
  g_free(who);
  return skim_srv_take(b, SIGNINS_ADDR / 60.0, SIGNINS_ADDR) && skim_srv_take(&v->all, SIGNINS_ALL / 60.0, SIGNINS_ALL);
}

void skim_srv_visits_api(SkimSrvVisits *v, SkimSrvWeb *web, SoupServerMessage *msg, const char *path) {
  const char *m = soup_server_message_get_method(msg);
  const gboolean fr = is_free(v, msg);
  char call[SKIM_VIS_CALL_MAX + 1];
  char *t = token_of(v, msg, call);
  guint code = 200;
  char *json = NULL;
  if (strcmp(m, "GET") == 0) {
    json = g_strdup_printf("{\"login\":%s,\"free\":%s,\"need\":%s,\"call\":%s%s%s}", v ? "true" : "false",
                           fr ? "true" : "false", !fr && !t ? "true" : "false", t ? "\"" : "", t ? call : "null",
                           t ? "\"" : "");
  } else if (strcmp(m, "POST") != 0 || !v) {
    code = 405;
    json = g_strdup("{\"error\":\"nothing to sign in to here\"}");
  } else if (!skim_srv_web_own_page(msg)) {
    code = 403;
    json = g_strdup("{\"error\":\"from the Panorama's own page only\"}");
  } else {
    GHashTable *f = skim_srv_web_form(msg, SKIM_SRV_VISIT_BODY);
    const char *typed = f ? g_hash_table_lookup(f, "call") : NULL, *bad = NULL;
    char *addr = skim_srv_remote(msg);
    if (f && g_hash_table_lookup(f, "logout")) {
      skim_hd_visitors_leave(v->log, t, now_s());
      set_cookie(msg, "", 0);
      json = g_strdup_printf("{\"need\":%s}", fr ? "false" : "true");
    } else if (!rate_ok(v, addr)) {
      code = 429;
      json = g_strdup("{\"error\":\"too many sign-ins from this address — a minute, please\"}");
    } else if (!skim_hd_visitor_call_ok(typed, call, &bad)) {
      skim_hd_visitors_failed(v->log, now_s(), addr, NULL, typed, bad);
      code = 400;
      json = g_strdup_printf("{\"error\":\"%s\"}", bad);
    } else {
      char *made = skim_hd_visitors_token(v->log, call, now_s());
      set_cookie(msg, made, SKIM_VIS_MAX_AGE_S);
      if (!fr) { skim_hd_visitors_seen(v->log, made, call, addr, NULL, now_s()); }
      json = g_strdup_printf("{\"need\":false,\"call\":\"%s\"}", call);
      g_free(made);
    }
    g_free(addr);
    if (f) { g_hash_table_unref(f); }
  }
  g_free(t);
  skim_srv_web_reply(web, msg, path, code, "application/json", json);
}

void skim_srv_visits_watch(SkimSrvVisits *v, const char *token, gconstpointer conn, const char *station) {
  if (v) { skim_hd_visitors_watch(v->log, token, conn, station, now_s()); }
}

void skim_srv_visits_here(SkimSrvVisits *v, void (*each)(const char *call, gint64 since, gpointer user), gpointer user) {
  if (v) { skim_hd_visitors_here(v->log, SKIM_SRV_HERE_S, now_s(), each, user); }
}

char *skim_srv_visits_json(SkimSrvVisits *v) {
  return v ? skim_hd_visitors_json(v->log, SHOWN, SHOWN, now_s()) : g_strdup("{\"off\":true}");
}
