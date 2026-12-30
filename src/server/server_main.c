/* server_main.c — ionospotter-server: the IonoSpotter Panorama (docs/SERVER.md).
 *
 * The uplink (stations connect, their spots checked), the spots as one
 * stream (merge.c, 2 h in memory), the page (srv_web.c): /api/stations,
 * /api/spots, /api/online (who is connected now) — for a visitor signed in with a callsign (visits.c).
 *
 * Exit codes as ionospotter: 0 stopped, 2 a bad config.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "../headless/gio_types.h"
#include "../headless/json.h"
#include "../headless/release_keys.h"
#include "clients.h"
#include "merge.h"
#include "srv_web.h"
#include "telnet.h"
#include "store.h"
#include "relay.h"
#include "admin.h"
#include "limit.h"
#include "../headless/manager.h"
#include "../headless/dbq.h"
#include "../headless/update.h"
#include "../engine/handoff.h"
#include "releases.h"
#include "up_srv.h"
#include "visits.h"

#include <glib-unix.h>
#include <libsoup/soup.h>
#include <math.h>
#include <string.h>

static const char DEFAULT_INI[] =
  "# ionospotter-server — the IonoSpotter Panorama (docs/SERVER.md)\n"
  "\n"
  "[server]\n"
  "# where apache passes it (never a public address: apache does TLS)\n"
  "listen = 127.0.0.1:8090\n"
  "# the public names apache serves it under (comma-separated) — required:\n"
  "# a station signs the name it connected to\n"
  "host =\n"
  "# its name, shown to the stations and on the page\n"
  "name = IonoSpotter Panorama\n"
  "\n"
  "[clients]\n"
  "# development builds (a build suffix) too — for tests only\n"
  "allow_dev = false\n"
  "# stations online at once, spots a minute a station\n"
  "max = 500\n"
  "spots_per_min = 600\n"
  "\n"
  "[telnet]\n"
  "# every station's every spot, each under its own call (as the RBN): the\n"
  "# port loggers connect to — straight, not through apache; 0 = off\n"
  "port = 7300\n"
  "#listen = 0.0.0.0\n"
  "\n"
  "[page]\n"
  "# where the server is: a locator (4 or 6 characters) - about the Pacific the map opens turned to it\n"
  "locator =\n"
  "\n"
  "[visitors]\n"
  "# a visitor signs in with a callsign before the page shows anything (kept in\n"
  "# the browser 30 days); who it was, from which address, when and how long:\n"
  "# visitors.tsv in the state directory. false: the page is open to everybody\n"
  "login = true\n"
  "\n"
  "[db]\n"
  "# every station's spots kept (spots.db in the state directory) for the\n"
  "# comparison, and an offline station in the page's list: days\n"
  "keep_days = 365\n"
  "\n"
  "[admin]\n"
  "# who may open the manager's page (admin.html) — always with the manager's\n"
  "# password, and never through apache: an SSH tunnel to the listen port\n"
  "# (ssh -L 8090:127.0.0.1:8090 THIS-SERVER, http://127.0.0.1:8090/admin.html).\n"
  "# Addresses or networks, separated by ; (empty = this machine only)\n"
  "#from = 127.0.0.1/32;::1/128\n"
  "\n"
  "[update]\n"
  "# off | notify | auto: a newer signed release of ionospotter-server swapped\n"
  "# in at hour_utc (an AppImage in a directory it may write)\n"
  "mode = auto\n"
  "hour_utc = 3\n"
  "\n"
  "[log]\n"
  "# the log of requests (access-YYYYMMDD.tsv in the state directory): days kept\n"
  "keep_days = 30\n";

typedef struct {
  GMainLoop *loop;
  SoupServer *srv;
  SkimSrvClients *clients;
  SkimSrvReleases *releases;
  SkimSrvUp *up;
  SkimSrvMerge *merge;
  SkimSrvWeb *web;
  SkimSrvVisits *visits;       /* the visitors' sign-in; NULL = [visitors] login = false */
  SkimSrvTelnet *telnet;
  SkimSrvStore *store;
  SkimSrvRelay *relay;
  SkimSrvAdmin *admin;
  SkimHdUpdater *upd;
  SkimHdDbq *dbq;              /* the comparison's sandboxed helper; NULL = none */
  guint keep_days;             /* [db] keep_days: the spots, and a station offline in the page's list */
  GHashTable *cache;           /* request line → Cached*                       */
  gsize cache_n;               /* … their bytes                                */
  GHashTable *asking;          /* whose address → its comparisons running      */
  GHashTable *kept;            /* "spots 30", "stations", "online" → Kept*: the page's answers, a moment */
  char *kept_note;             /* … the manager's note in the second           */
  GHashTable *online;          /* a window's id → gint64 its last /api/stations (OPs) */
  GMainContext *ctx;
  char *name;
  char loc[8];                  /* [page] locator: the map's centre            */
  char *telnet_at;             /* "host:port" for the page; NULL = none from outside */
} Srv;

static void on_spot(const SkimSrvStation *st, const SkimUpSpot *s, const char *band, gpointer user) {
  Srv *v = user;
  skim_srv_merge_add(v->merge, st->call, s, band);
  skim_srv_telnet_spot(v->telnet, st->call, s);    /* every spot, each under its station */
  skim_srv_store_spot(v->store, st->call, s, band);
}

static void on_relay(const char *call, GBytes *frame, gpointer user) {
  Srv *v = user;
  skim_srv_relay_in(v->relay, call, frame);
}

static void on_online(const SkimSrvStation *st, gboolean online, gpointer user) {
  Srv *v = user;
  if (v->kept) { g_hash_table_remove(v->kept, "stations"); }
  if (!v->relay) { return; }
  if (!online) { skim_srv_relay_gone(v->relay, st->call); }
  skim_srv_relay_station(v->relay, st->call, online && st->wf);
}

static void on_state(const SkimSrvStation *st, const char *const *on, gpointer user) {
  Srv *v = user;
  skim_srv_store_state(v->store, st->call, on, g_get_real_time() / G_USEC_PER_SEC);
}

/* ---- the comparison (ionospotter-server-q, through dbq.c) ------------------------- */

#define CACHE_MAX (32u << 20)
#define ASK_ADDR  2             /* comparisons of one address at once           */

typedef struct { char *json; gint64 at; } Cached;

static void cached_free(gpointer p) {
  Cached *c = p;
  g_free(c->json);
  g_free(c);
}

typedef struct {
  Srv *v;
  SoupServerMessage *msg;
  char *path, *line, *json, *who;
  guint status;
  gint64 keep_s;
} Ask;

static gboolean ask_reply(gpointer data) {
  Ask *a = data;
  if (a->json && a->status != 503) {
    Cached *c = g_new0(Cached, 1);
    c->json = g_strdup(a->json);
    c->at = g_get_monotonic_time();
    const Cached *was = g_hash_table_lookup(a->v->cache, a->line);
    const gsize n = strlen(c->json);
    if (was) { a->v->cache_n -= strlen(was->json); }
    if (g_hash_table_size(a->v->cache) > 200 || a->v->cache_n + n > CACHE_MAX) {
      g_hash_table_remove_all(a->v->cache);
      a->v->cache_n = 0;
    }
    a->v->cache_n += n;
    g_hash_table_replace(a->v->cache, g_strdup(a->line), c);
  }
  const guint run = GPOINTER_TO_UINT(g_hash_table_lookup(a->v->asking, a->who));
  if (run > 1) { g_hash_table_replace(a->v->asking, g_strdup(a->who), GUINT_TO_POINTER(run - 1)); }
  else { g_hash_table_remove(a->v->asking, a->who); }
  skim_srv_web_reply(a->v->web, a->msg, a->path, a->json ? 200 : 503, a->json ? "application/json" : "text/plain",
                     a->json ? a->json : g_strdup("the comparison is busy or down — later\n"));
  a->json = NULL;
  soup_server_message_unpause(a->msg);
  g_object_unref(a->msg);
  g_free(a->path);
  g_free(a->line);
  g_free(a->who);
  g_free(a);
  return G_SOURCE_REMOVE;
}

static void ask_done(char *json, guint status, gpointer user) {   /* (dbq's thread) */
  Ask *a = user;
  a->json = json;
  a->status = status;
  g_main_context_invoke(a->v->ctx, ask_reply, a);
}

/* Ask the helper (paused till the answer), or the answer kept keep_s. */
static void ask(Srv *v, SoupServerMessage *msg, const char *path, char *line, gint64 keep_s) {
  const Cached *c = g_hash_table_lookup(v->cache, line);
  if (c && g_get_monotonic_time() - c->at < keep_s * G_USEC_PER_SEC) {
    skim_srv_web_reply(v->web, msg, path, 200, "application/json", g_strdup(c->json));
    g_free(line);
    return;
  }
  if (!v->dbq) {
    skim_srv_web_reply(v->web, msg, path, 503, "text/plain", g_strdup("no comparison here (ionospotter-server-q not found)\n"));
    g_free(line);
    return;
  }
  char *addr = skim_srv_remote(msg), *who = skim_srv_group(addr);
  const guint run = GPOINTER_TO_UINT(g_hash_table_lookup(v->asking, who));
  g_free(addr);
  if (run >= ASK_ADDR) {
    skim_srv_web_reply(v->web, msg, path, 429, "text/plain", g_strdup("your last comparison still runs — a moment\n"));
    g_free(who);
    g_free(line);
    return;
  }
  g_hash_table_replace(v->asking, g_strdup(who), GUINT_TO_POINTER(run + 1));
  Ask *a = g_new0(Ask, 1);
  a->v = v;
  a->who = who;
  a->msg = g_object_ref(msg);
  a->path = g_strdup(path);
  a->line = line;
  soup_server_message_pause(msg);
  if (!skim_hd_dbq_ask(v->dbq, line, ask_done, a)) {
    a->json = NULL;
    ask_reply(a);
  }
}

/* When each station kept was last here is in clients.tsv since 2026-12-28: for
 * those of before, once at the start, the last minute spots.db has of it (INFO
 * above) — the page's list then holds them too, not only who goes offline
 * from now on. */
static gboolean seed_take(gpointer data) {
  Ask *a = data;
  GHashTable *t = a->json ? skim_json_flat(a->json, strlen(a->json)) : NULL;
  const char *l = t ? g_hash_table_lookup(t, "stations") : NULL;
  if (l && l[0] == '[') {
    SkimJsonR j = { l + 1, l + strlen(l) };
    for (;;) {
      skim_json_ws(&j);
      const char *at = j.p;
      if (j.p >= j.end || *j.p != '{' || !skim_json_skip(&j, 1)) { break; }
      GHashTable *s = skim_json_flat(at, (gsize)(j.p - at));
      const char *call = s ? g_hash_table_lookup(s, "call") : NULL;
      const double last = skim_json_num(s, "last");
      if (call && isfinite(last)) { skim_srv_clients_seen_seed(a->v->clients, call, (gint64)last); }
      if (s) { g_hash_table_unref(s); }
      skim_json_ws(&j);
      if (j.p >= j.end || *j.p++ != ',') { break; }
    }
  }
  if (t) { g_hash_table_unref(t); }
  g_free(a->json);
  g_free(a);
  return G_SOURCE_REMOVE;
}

static void seed_done(char *json, guint status, gpointer user) {   /* (dbq's thread) */
  Ask *a = user;
  (void)status;
  a->json = json;
  g_main_context_invoke(a->v->ctx, seed_take, a);
}

static void api_compare(Srv *v, SoupServerMessage *msg, const char *path, GHashTable *q) {
  const char *st = q ? g_hash_table_lookup(q, "st") : NULL;
  const char *hours = q ? g_hash_table_lookup(q, "hours") : NULL;
  const char *band = q ? g_hash_table_lookup(q, "band") : NULL;
  const char *mode = q ? g_hash_table_lookup(q, "mode") : NULL;
  char *dots = g_strdup(st ? st : "");
  g_strdelimit(dots, ", ", '.');
  const gint64 h = hours ? g_ascii_strtoll(hours, NULL, 10) : 24;
  char hs[16];
  g_snprintf(hs, sizeof(hs), "%" G_GINT64_FORMAT, h == 168 || h == 720 ? h : 24);
  /* the time rounded up to 5 min: one answer for everyone in that while,
   * the newest spots in it */
  char to[24];
  g_snprintf(to, sizeof(to), "%" G_GINT64_FORMAT, (g_get_real_time() / G_USEC_PER_SEC / 300 + 1) * 300);
  const char *kv[] = { "st", dots, "hours", hs, "to", to, "band", band ? band : "", "mode", mode ? mode : "", NULL };
  char *line = skim_hd_dbq_line("COMPARE", kv);
  g_free(dots);
  if (!line) {
    skim_srv_web_reply(v->web, msg, path, 400, "text/plain", g_strdup("st=CALL,CALL hours=24|168|720 [band mode]\n"));
    return;
  }
  ask(v, msg, path, line, 300);
}

static char *helper_path(void) {
  char *self = g_file_read_link("/proc/self/exe", NULL);
  char *dir = self ? g_path_get_dirname(self) : NULL;
  char *p = dir ? g_build_filename(dir, "ionospotter-server-q", NULL) : NULL;
  g_free(self);
  g_free(dir);
  if (p && g_file_test(p, G_FILE_TEST_IS_EXECUTABLE)) { return p; }
  g_free(p);
  return NULL;
}

static gboolean minute(gpointer data) {
  Srv *v = data;
  skim_srv_merge_expire(v->merge, g_get_real_time() / G_USEC_PER_SEC);
  return G_SOURCE_CONTINUE;
}

/* OPs, as the station's page counts them (web.c online_note): the page's
 * windows that asked in the last 25 s (it asks every 10 s) — each sends an
 * id of its own (X-Sk-Seat; behind apache every visitor comes from one
 * address), a request without one counts by its forwarded address. */
#define ONLINE_S 25
static guint online_note(Srv *v, SoupServerMessage *msg) {
  const gint64 now = g_get_monotonic_time() / G_USEC_PER_SEC;
  SoupMessageHeaders *h = soup_server_message_get_request_headers(msg);
  const char *id = soup_message_headers_get_one(h, "X-Sk-Seat");
  const char *fwd = soup_message_headers_get_one(h, "X-Forwarded-For");
  gboolean ok = id && id[0] && strlen(id) <= 40;
  for (const char *c = id; ok && *c; c++) { ok = g_ascii_isalnum(*c) || *c == '-' || *c == '_'; }
  char *k = ok ? g_strdup_printf("#%s", id) : g_strndup(fwd ? fwd : "-", 64);
  if (!v->online) { v->online = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free); }
  if (g_hash_table_size(v->online) < 8192) { g_hash_table_replace(v->online, k, g_memdup2(&now, sizeof(now))); }
  else { g_free(k); }
  GHashTableIter it;
  gpointer key, val;
  guint n = 0;
  g_hash_table_iter_init(&it, v->online);
  while (g_hash_table_iter_next(&it, &key, &val)) {
    if (now - *(gint64 *)val > ONLINE_S) { g_hash_table_iter_remove(&it); } else { n++; }
  }
  return n;
}

/* {"name":…,"now":…,"stations":[… "spots30":N …],"offline":[… "last":unix],"telnet":N,
 * "telnet_at":"host:port","ops":N,"note":…} — the stations online, each with the entries it
 * spotted in 30 min (the header's bars); those that were here in the last keep_days, but are
 * not now; the telnet port's clients, where it is (the first public name
 * of [server] host; not when it listens on this machine alone) and the page's windows open now; the
 * manager's note while it is on (a strip under the page's top bar). */
static char *stations_json(Srv *v, guint ops) {
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  GHashTable *n30 = skim_srv_merge_counts(v->merge, now - 1800);
  char *list = skim_srv_up_json(v->up, n30), *off = skim_srv_up_offline_json(v->up, now - (gint64)v->keep_days * 86400);
  GString *o = g_string_new("{\"name\":\"");
  skim_json_append(o, v->name);
  g_string_append_printf(o, "\",\"version\":\"%s%s\",\"now\":%" G_GINT64_FORMAT ",\"stations\":%s,\"offline\":%s,\"ops\":%u",
                         SKIMMER_VERSION, SKIMMER_BUILD, now, list, off, ops);
  if (v->telnet) { g_string_append_printf(o, ",\"telnet\":%u", skim_srv_telnet_clients(v->telnet)); }
  if (v->telnet && v->telnet_at) {
    g_string_append(o, ",\"telnet_at\":\"");
    skim_json_append(o, v->telnet_at);
    g_string_append_c(o, '"');
  }
  const char *note = skim_srv_admin_note(v->admin);     /* the manager's note, while it is on */
  if (note) {
    g_string_append(o, ",\"note\":\"");
    skim_json_append(o, note);
    g_string_append_c(o, '"');
  }
  g_string_append_c(o, '}');
  g_free(list);
  g_free(off);
  g_hash_table_destroy(n30);
  return g_string_free(o, FALSE);
}

/* Who is connected now (Dan, 2026-12-30), for everybody signed in: a call once,
 * since the first of its browsers or connections came. The call and the time
 * alone: the address, and who was here before, are the manager's
 * (/api/admin/visitors). A telnet login is any word: one that is no callsign
 * is counted, never shown — what stands on the page is not a stranger's to
 * write. Its "-2" is left out. */
#define HERE_MAX 500
typedef struct {
  GHashTable *calls;           /* CALL → gint64* since                         */
  guint nameless;
} Here;

static void here_add(const char *login, gint64 since, gpointer user) {
  Here *h = user;
  char call[SKIM_VIS_CALL_MAX + 1];
  const char *why = NULL;
  char *base = g_strndup(login, strcspn(login, "-"));
  if (!skim_hd_visitor_call_ok(base, call, &why)) {
    h->nameless++;
  } else {
    gint64 *was = g_hash_table_lookup(h->calls, call);
    if (!was) { g_hash_table_insert(h->calls, g_strdup(call), g_memdup2(&since, sizeof(since))); }
    else { *was = MIN(*was, since); }
  }
  g_free(base);
}

static gint here_cmp(gconstpointer a, gconstpointer b, gpointer calls) {
  const char *x = *(char *const *)a, *y = *(char *const *)b;
  const gint64 p = *(gint64 *)g_hash_table_lookup(calls, x), q = *(gint64 *)g_hash_table_lookup(calls, y);
  return p != q ? (p < q ? 1 : -1) : strcmp(x, y);
}

/* "key":{"n":N,"nameless":N,"calls":[["OK1HRA",unix], …]} — the last to come first */
static void here_json(GString *o, const char *key, const Here *h) {
  guint n = 0;
  gpointer *calls = g_hash_table_get_keys_as_array(h->calls, &n);
  g_qsort_with_data(calls, (gint)n, sizeof(*calls), here_cmp, h->calls);
  g_string_append_printf(o, "\"%s\":{\"n\":%u,\"nameless\":%u,\"calls\":[", key, n, h->nameless);
  for (guint i = 0; i < n && i < HERE_MAX; i++) {      /* (checked: letters, digits, /) */
    g_string_append_printf(o, "%s[\"%s\",%" G_GINT64_FORMAT "]", i ? "," : "", (char *)calls[i],
                           *(gint64 *)g_hash_table_lookup(h->calls, calls[i]));
  }
  g_string_append(o, "]}");
  g_free(calls);
}

/* {"now":unix,"login":bool,"page":{…},"telnet":{…}|null}: login = the page's visitors
 * sign in (else it knows no calls); telnet null = no telnet port. */
static char *online_json(Srv *v) {
  Here page = { g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free), 0 };
  Here tel = { g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free), 0 };
  skim_srv_visits_here(v->visits, here_add, &page);
  skim_srv_telnet_here(v->telnet, here_add, &tel);
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"now\":%" G_GINT64_FORMAT ",\"login\":%s,", g_get_real_time() / G_USEC_PER_SEC,
                         v->visits ? "true" : "false");
  here_json(o, "page", &page);
  g_string_append_c(o, ',');
  if (v->telnet) { here_json(o, "telnet", &tel); } else { g_string_append(o, "\"telnet\":null"); }
  g_string_append_c(o, '}');
  g_hash_table_destroy(page.calls);
  g_hash_table_destroy(tel.calls);
  return g_string_free(o, FALSE);
}

/* The page's answers are the same for everyone in the same moment: made
 * once for all who ask in ms (a flood of them costs the bytes alone). */
typedef struct { GBytes *b; gint64 at; } Kept;
static void kept_free(gpointer p) {
  Kept *k = p;
  g_bytes_unref(k->b);
  g_free(k);
}
static gboolean kept_reply(Srv *v, SoupServerMessage *msg, const char *path, const char *key, gint64 ms) {
  const Kept *k = g_hash_table_lookup(v->kept, key);
  if (!k || g_get_monotonic_time() - k->at > ms * 1000) { return FALSE; }
  skim_srv_web_reply_bytes(v->web, msg, path, "application/json", k->b);
  return TRUE;
}
static void keep_reply(Srv *v, SoupServerMessage *msg, const char *path, const char *key, char *json) {
  Kept *k = g_new0(Kept, 1);
  k->b = g_bytes_new_take(json, strlen(json));
  k->at = g_get_monotonic_time();
  g_hash_table_replace(v->kept, g_strdup(key), k);
  skim_srv_web_reply_bytes(v->web, msg, path, "application/json", k->b);
}

static void on_api(SoupServer *srv, SoupServerMessage *msg, const char *path, GHashTable *q, gpointer user) {
  Srv *v = user;
  (void)srv;
  if (strcmp(path, "/api/visitor") == 0) {
    skim_srv_visits_api(v->visits, v->web, msg, path);
    return;
  }
  if (strcmp(soup_server_message_get_method(msg), "GET") != 0) {
    skim_srv_web_reply(v->web, msg, path, 405, "text/plain", g_strdup("GET only\n"));
    return;
  }
  if (!skim_srv_visits_may(v->visits, msg)) {
    skim_srv_web_reply(v->web, msg, path, 401, "application/json", g_strdup("{\"error\":\"login\"}"));
    return;
  }
  if (strcmp(path, "/api/stations") == 0) {
    const guint ops = online_note(v, msg);
    const char *note = skim_srv_admin_note(v->admin);
    if (g_strcmp0(note, v->kept_note) != 0) {             /* at once, not in a moment */
      g_free(v->kept_note);
      v->kept_note = g_strdup(note);
      g_hash_table_remove(v->kept, "stations");
    }
    if (!kept_reply(v, msg, path, "stations", 500)) { keep_reply(v, msg, path, "stations", stations_json(v, ops)); }
  } else if (strcmp(path, "/api/online") == 0) {
    if (!kept_reply(v, msg, path, "online", 500)) { keep_reply(v, msg, path, "online", online_json(v)); }
  } else if (strcmp(path, "/api/spots") == 0) {
    const char *m = q ? g_hash_table_lookup(q, "minutes") : NULL;
    static const gint64 STEP[] = { 5, 10, 15, 30, 60, 120 };       /* rounded up: that many answers are kept */
    const gint64 want = m ? g_ascii_strtoll(m, NULL, 10) : 30;
    gint64 minutes = 120;
    for (guint i = G_N_ELEMENTS(STEP); i-- > 0;) { if (want <= STEP[i]) { minutes = STEP[i]; } }
    char key[24];
    g_snprintf(key, sizeof(key), "spots %d", (int)minutes);
    if (kept_reply(v, msg, path, key, 2000)) { return; }
    char *j = skim_srv_merge_json(v->merge, g_get_real_time() / G_USEC_PER_SEC, minutes);
    char *with = g_strdup_printf("{\"locator\":\"%s\",%s", v->loc, j + 1);   /* (checked: letters, digits) */
    g_free(j);
    keep_reply(v, msg, path, key, with);
  } else if (strcmp(path, "/api/station") == 0) {       /* one station's bands, on demand (the page's table) */
    const char *c = q ? g_hash_table_lookup(q, "call") : NULL;
    char *j = c ? skim_srv_up_bands_json(v->up, c) : NULL;
    skim_srv_web_reply(v->web, msg, path, j ? 200 : 404, "application/json",
                       j ? j : g_strdup("{\"ok\":false,\"error\":\"this station is not online\"}"));
  } else if (strcmp(path, "/api/compare") == 0) {
    api_compare(v, msg, path, q);
  } else if (strcmp(path, "/api/compare/stations") == 0) {
    ask(v, msg, path, g_strdup("INFO"), 60);
  } else {
    skim_srv_web_reply(v->web, msg, path, 404, "text/plain", g_strdup("not here\n"));
  }
}

/* --apache-config HOST: a vhost for apache2 with its TLS certificate */
static void print_apache(const char *host, const char *listen) {
  g_print("# /etc/apache2/sites-available/ionospotter-server.conf — the IonoSpotter Panorama behind apache2\n"
          "# (docs/SERVER.md \"Install\"). Needs: a2enmod ssl proxy proxy_http proxy_wstunnel headers\n"
          "# and a certificate (certbot --apache -d %s, or your own: the two SSLCertificate lines).\n"
          "<VirtualHost *:80>\n"
          "  ServerName %s\n"
          "  Redirect permanent / https://%s/\n"
          "</VirtualHost>\n"
          "<VirtualHost *:443>\n"
          "  ServerName %s\n"
          "  SSLEngine on\n"
          "  SSLCertificateFile    /etc/letsencrypt/live/%s/fullchain.pem\n"
          "  SSLCertificateKeyFile /etc/letsencrypt/live/%s/privkey.pem\n"
          "  # the Host as the browser wrote it (the sockets' Origin check), the client's\n"
          "  # address (apache adds X-Forwarded-For; the server believes it only from 127.0.0.1)\n"
          "  ProxyPreserveHost On\n"
          "  RequestHeader set X-Forwarded-Proto \"https\"\n"
          "  # every path, the WebSockets too (/up: the stations; /rx/…/ws: the waterfall)\n"
          "  ProxyPass        / http://%s/ upgrade=websocket timeout=120\n"
          "  ProxyPassReverse / http://%s/\n"
          "  # a request at most 1 MB (the uplink's messages are smaller; a socket is not limited by it)\n"
          "  LimitRequestBody 1048576\n"
          "  # browsers: this name over https alone, for half a year\n"
          "  Header always set Strict-Transport-Security \"max-age=15768000\"\n"
          "  # the manager's page is not for here (the program refuses it as well): an SSH tunnel\n"
          "  <LocationMatch \"^/(api/admin|admin\\.(html|js))\">\n"
          "    Require all denied\n"
          "  </LocationMatch>\n"
          "</VirtualHost>\n"
          "# then: a2ensite ionospotter-server && systemctl reload apache2\n"
          "# and [server] host = %s in server.ini\n",
          host, host, host, host, host, host, listen, listen, host);
}

/* --install-service: the system unit (root installs it; this prints it) */
static void print_service(const char *exe) {
  g_print("# /etc/systemd/system/ionospotter-server.service — as root:\n"
          "#   useradd --system --home-dir /var/lib/ionospotter-server --shell /usr/sbin/nologin ionospotter-server\n"
          "#   install -d -o ionospotter-server -m 0755 /opt/ionospotter-server\n"
          "#   install -o ionospotter-server -m 0755 %s /opt/ionospotter-server/ionospotter-server-x86_64.AppImage\n"
          "#   /opt/ionospotter-server/ionospotter-server-x86_64.AppImage --config /etc/ionospotter-server/server.ini\n"
          "#     (writes the config with its defaults and stops) — then set [server] host in it\n"
          "#   this unit into the file above; systemctl daemon-reload && systemctl enable --now ionospotter-server\n"
          "#   apache: ionospotter-server --apache-config YOUR.HOST.NAME\n"
          "[Unit]\n"
          "Description=IonoSpotter Panorama — every station's spots as one stream\n"
          "After=network-online.target\n"
          "Wants=network-online.target\n"
          "\n"
          "[Service]\n"
          "User=ionospotter-server\n"
          "ExecStart=/opt/ionospotter-server/ionospotter-server-x86_64.AppImage --config /etc/ionospotter-server/server.ini\n"
          "Environment=APPIMAGE_EXTRACT_AND_RUN=1\n"
          "StateDirectory=ionospotter-server\n"
          "# the config: root's, read here (/etc stays read-only to it)\n"
          "Restart=on-failure\n"
          "RestartSec=10\n"
          "RestartPreventExitStatus=2\n"
          "# the walls (docs/SERVER.md \"Install\"): its own user, a read-only system, its\n"
          "# state and its own directory (the updater swaps the AppImage there) writable\n"
          "NoNewPrivileges=yes\n"
          "ProtectSystem=strict\n"
          "ReadWritePaths=/opt/ionospotter-server\n"
          "ProtectHome=yes\n"
          "PrivateTmp=yes\n"
          "PrivateDevices=yes\n"
          "ProtectKernelTunables=yes\n"
          "ProtectKernelModules=yes\n"
          "ProtectControlGroups=yes\n"
          "RestrictAddressFamilies=AF_INET AF_INET6 AF_UNIX\n"
          "RestrictNamespaces=yes\n"
          "LockPersonality=yes\n"
          "RestrictRealtime=yes\n"
          "SystemCallArchitectures=native\n"
          "ProtectKernelLogs=yes\n"
          "ProtectClock=yes\n"
          "ProtectHostname=yes\n"
          "ProtectProc=invisible\n"
          "RestrictSUIDSGID=yes\n"
          "CapabilityBoundingSet=\n"
          "UMask=0077\n"
          "LimitNOFILE=65536\n"
          "TasksMax=512\n"
          "# a flood ends this program, not the machine\n"
          "MemoryHigh=1G\n"
          "MemoryMax=2G\n"
          "\n"
          "[Install]\n"
          "WantedBy=multi-user.target\n", exe);
}

/* The server's state for its manager (admin.c). */
static char *admin_state(gpointer user) {
  Srv *v = user;
  guint64 sp = 0, iv = 0;
  skim_srv_store_counts(v->store, &sp, &iv);
  char *upd = v->upd ? skim_hd_updater_json(v->upd) : g_strdup("null");
  char *st = skim_srv_up_json(v->up, NULL);
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"version\":\"%s%s\",\"stations\":%s,\"relay_viewers\":%u,\"telnet_clients\":%u,"
                         "\"db_spots\":%" G_GUINT64_FORMAT ",\"db_intervals\":%" G_GUINT64_FORMAT ",\"update\":%s}",
                         SKIMMER_VERSION, SKIMMER_BUILD, st, v->relay ? skim_srv_relay_viewers(v->relay) : 0,
                         skim_srv_telnet_clients(v->telnet), sp, iv, upd);
  g_free(upd);
  g_free(st);
  return g_string_free(o, FALSE);
}

static gboolean exec_new;          /* the updater swapped the file: exec it at the end */

/* The manager's Check now / Install now / back to the previous (admin.c). */
static char *admin_update(const char *action, gpointer user) {
  Srv *v = user;
  return v->upd ? skim_hd_updater_action(v->upd, action) : g_strdup("the updater is not running yet");
}

static void on_update(const char *why, gpointer user) {
  g_message("update: %s — restarting", why);
  exec_new = TRUE;
  g_main_loop_quit(((Srv *)user)->loop);
}

static gboolean on_signal(gpointer data) {
  g_main_loop_quit(((Srv *)data)->loop);
  return G_SOURCE_REMOVE;
}

static char *default_path(const char *env, const char *base, const char *file) {
  const char *d = g_getenv(env);           /* systemd's StateDirectory= / ConfigurationDirectory= */
  return d && d[0] ? g_build_filename(d, file, NULL) : g_build_filename(base, "ionospotter-server", file, NULL);
}

int main(int argc, char **argv) {
  skim_gio_types_ready();                     /* before any thread: GLib's type deadlock (gio_types.h) */
  char *config = NULL, *state = NULL;
  gboolean version = FALSE, check = FALSE, service = FALSE, setpw = FALSE;
  char *apache = NULL;
  GOptionEntry opts[] = {
    { "apache-config", 0, 0, G_OPTION_ARG_STRING, &apache, "print an apache2 vhost for this public name and stop", "HOST" },
    { "install-service", 0, 0, G_OPTION_ARG_NONE, &service, "print the systemd unit and how to install it", NULL },
    { "set-password", 0, 0, G_OPTION_ARG_NONE, &setpw, "set the manager's password (from stdin) and stop", NULL },
    { "config", 'c', 0, G_OPTION_ARG_FILENAME, &config, "server.ini", "FILE" },
    { "state", 0, 0, G_OPTION_ARG_FILENAME, &state, "the state directory", "DIR" },
    { "check-config", 0, 0, G_OPTION_ARG_NONE, &check, "read the config and stop", NULL },
    { "version", 0, 0, G_OPTION_ARG_NONE, &version, "print the version", NULL },
    { NULL, 0, 0, 0, NULL, NULL, NULL },
  };
  skim_handoff_init();                         /* the telnet sockets of before an exec */
  char **as_started = g_strdupv(argv);         /* for an exec into another version: GOption
                                                * takes what it parsed (--config) out of argv */
  GOptionContext *oc = g_option_context_new("— the IonoSpotter Panorama");
  g_option_context_add_main_entries(oc, opts, NULL);
  GError *e = NULL;
  if (!g_option_context_parse(oc, &argc, &argv, &e)) {
    g_printerr("%s\n", e->message);
    return 2;
  }
  g_option_context_free(oc);
  if (version) {
    g_print("ionospotter-server %s%s\n", SKIMMER_VERSION, SKIMMER_BUILD);
    return 0;
  }
  if (service) {
    const char *ai = g_getenv("APPIMAGE");
    print_service(ai && ai[0] ? ai : "ionospotter-server-X.Y.Z-x86_64.AppImage");
    return 0;
  }
  if (!config) { config = default_path("CONFIGURATION_DIRECTORY", g_get_user_config_dir(), "server.ini"); }
  if (!state) {
    const char *d = g_getenv("STATE_DIRECTORY");
    state = d && d[0] ? g_strdup(d) : g_build_filename(g_get_user_state_dir(), "ionospotter-server", NULL);
  }
  if (apache) {                                /* before any config: the listen from it if there is one */
    gboolean hok = apache[0] && strlen(apache) < 200;
    for (const char *p = apache; hok && *p; p++) { hok = g_ascii_isalnum(*p) || *p == '.' || *p == '-'; }
    if (!hok) { g_printerr("--apache-config: a host name (spots.example.org)\n"); return 2; }
    GKeyFile *k = g_key_file_new();
    char *l = g_key_file_load_from_file(k, config, G_KEY_FILE_NONE, NULL)
                ? g_key_file_get_string(k, "server", "listen", NULL) : NULL;
    if (l) { g_strstrip(l); }
    print_apache(apache, l && l[0] ? l : "127.0.0.1:8090");
    g_free(l);
    g_key_file_unref(k);
    return 0;
  }
  if (setpw) { return skim_hd_manager_set_password_cli(state); }
  if (!g_file_test(config, G_FILE_TEST_EXISTS)) {
    char *dir = g_path_get_dirname(config);
    g_mkdir_with_parents(dir, 0755);   /* (/etc/ionospotter-server: the service user reads it) */
    g_free(dir);
    g_file_set_contents_full(config, DEFAULT_INI, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0644, NULL);
    g_printerr("%s written: set [server] host (the public name apache serves this under), then start again\n",
               config);
    return 2;
  }
  GKeyFile *kf = g_key_file_new();
  if (!g_key_file_load_from_file(kf, config, G_KEY_FILE_NONE, &e)) {
    g_printerr("%s: %s\n", config, e->message);
    return 2;
  }
  char *listen = g_key_file_get_string(kf, "server", "listen", NULL);
  char *hosts_s = g_key_file_get_string(kf, "server", "host", NULL);
  char *name = g_key_file_get_string(kf, "server", "name", NULL);
  /* the default the first start wrote before the program was renamed
   * (0.20.2 and older) is no name anybody gave it */
  if (!name || !name[0] || strcmp(name, "IonoSpotter Server") == 0) {
    g_free(name);
    name = g_strdup("IonoSpotter Panorama");
  }
  char *rel_url = g_key_file_get_string(kf, "clients", "release_url", NULL);
  char **extra_keys = g_key_file_get_string_list(kf, "clients", "release_keys", NULL, NULL);
  const gboolean allow_dev = g_key_file_get_boolean(kf, "clients", "allow_dev", NULL);
  const gint max = g_key_file_get_integer(kf, "clients", "max", NULL);
  const gint spm = g_key_file_get_integer(kf, "clients", "spots_per_min", NULL);
  char **hosts = g_strsplit(hosts_s ? hosts_s : "", ",", -1);
  GPtrArray *hv = g_ptr_array_new_with_free_func(g_free);
  for (char **h = hosts; *h; h++) {
    g_strstrip(*h);
    if ((*h)[0]) { g_ptr_array_add(hv, g_ascii_strdown(*h, -1)); }
  }
  g_ptr_array_add(hv, NULL);
  if (hv->len < 2) {
    g_printerr("%s: [server] host is empty — the public name apache serves this under\n", config);
    return 2;
  }
  char *lhost = NULL;
  guint lport = 8090;
  {
    const char *l = listen && listen[0] ? listen : "127.0.0.1:8090";
    const char *colon = strrchr(l, ':');
    lhost = colon ? g_strndup(l, colon - l) : g_strdup(l);
    if (colon) { lport = (guint)g_ascii_strtoull(colon + 1, NULL, 10); }
  }
  GInetAddress *la = g_inet_address_new_from_string(lhost);
  if (!la || !lport || lport > 65535) {
    g_printerr("%s: [server] listen must be an address:port\n", config);
    return 2;
  }
  char *umode = g_key_file_get_string(kf, "update", "mode", NULL);
  SkimHdUpdateMode upmode = SKIM_HD_UPDATE_AUTO;
  if (umode) {
    g_strstrip(umode);
    if (strcmp(umode, "off") == 0) { upmode = SKIM_HD_UPDATE_OFF; }
    else if (strcmp(umode, "notify") == 0) { upmode = SKIM_HD_UPDATE_NOTIFY; }
    else if (umode[0] && strcmp(umode, "auto") != 0) {
      g_printerr("%s: [update] mode: off, notify or auto\n", config);
      return 2;
    }
  }
  g_free(umode);
  const gint uhour = g_key_file_has_key(kf, "update", "hour_utc", NULL) ? g_key_file_get_integer(kf, "update", "hour_utc", NULL) : 3;
  if (uhour < 0 || uhour > 23) {
    g_printerr("%s: [update] hour_utc: 0 to 23\n", config);
    return 2;
  }
  gboolean login = TRUE;
  if (g_key_file_has_key(kf, "visitors", "login", NULL)) {
    login = g_key_file_get_boolean(kf, "visitors", "login", &e);
    if (e) {
      g_printerr("%s: [visitors] login: true or false\n", config);
      return 2;
    }
  }
  if (check) {
    g_print("%s: fine\n", config);
    return 0;
  }
  /* [update]: a version installed a moment ago that keeps crashing goes back */
  char *ustate = g_build_filename(state, "update.state", NULL);
  g_mkdir_with_parents(state, 0700);
  const char *ai = g_getenv("APPIMAGE");
  char *cfg_abs = g_canonicalize_filename(config, NULL);
  char *ubase = skim_hd_update_env_base_url();
  SkimHdUpdateEnv uenv = {
    .appimage = ai && g_path_is_absolute(ai) && g_file_test(ai, G_FILE_TEST_IS_REGULAR) ? ai : NULL,
    .version = SKIMMER_VERSION, .build = SKIMMER_BUILD, .config_path = cfg_abs, .state_path = ustate,
    .base_url = ubase, .program = "ionospotter-server",
  };
  if (skim_hd_update_boot(&uenv)) {
    g_warning("update: starting the earlier version again");
    skim_hd_update_exec(uenv.appimage, as_started);
  }

  Srv v = { 0 };
  v.name = g_strdup(name);
  v.merge = skim_srv_merge_new();
  v.ctx = g_main_context_default();
  v.cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, cached_free);
  v.asking = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  v.kept = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, kept_free);
  {
    char *l = g_key_file_get_string(kf, "page", "locator", NULL);
    if (l) {
      g_strstrip(l);
      gboolean ok = (strlen(l) == 4 || strlen(l) == 6);
      for (guint i = 0; ok && l[i]; i++) {
        const char c = g_ascii_toupper(l[i]);
        ok = (i < 2 || i >= 4) ? (c >= 'A' && c <= 'X') : g_ascii_isdigit(c);
        l[i] = i >= 4 ? g_ascii_tolower(c) : c;
      }
      if (ok) {
        g_strlcpy(v.loc, l, sizeof(v.loc));
      } else if (l[0]) {
        g_printerr("%s: [page] locator: 4 or 6 characters (JO60, JO60wa)\n", config);
        return 2;
      }
      g_free(l);
    }
  }
  v.loop = g_main_loop_new(NULL, FALSE);
  v.clients = skim_srv_clients_open(state, &e);
  if (!v.clients) {
    g_printerr("%s\n", e->message);
    return 2;
  }
  GPtrArray *keys = g_ptr_array_new();
  for (const char *const *k = SKIM_RELEASE_KEYS; *k; k++) { g_ptr_array_add(keys, (gpointer)*k); }
  for (char **k = extra_keys; k && *k; k++) {
    g_strstrip(*k);
    if ((*k)[0]) { g_ptr_array_add(keys, *k); }
  }
  g_ptr_array_add(keys, NULL);
  v.releases = skim_srv_releases_new(state, rel_url, (const char *const *)keys->pdata);
  {
    const gint kd = g_key_file_get_integer(kf, "db", "keep_days", NULL);
    v.keep_days = kd > 0 ? (guint)kd : 365;
    v.store = skim_srv_store_open(state, v.keep_days, &e);
    if (!v.store) {
      g_printerr("%s\n", e->message);
      return 2;
    }
    char *hp = helper_path();
    char *abs = g_canonicalize_filename(state, NULL);
    if (hp) {
      v.dbq = skim_hd_dbq_new(hp, abs, FALSE);
      Ask *a = g_new0(Ask, 1);
      a->v = &v;
      if (!skim_hd_dbq_ask(v.dbq, "INFO", seed_done, a)) { g_free(a); }
    } else {
      g_warning("ionospotter-server-q not found beside this program: no comparison");
    }
    g_free(abs);
    g_free(hp);
  }
  v.srv = soup_server_new("server-header", "", NULL);
  /* no packed WebSocket messages: a frame of 256 KB unpacks to 256 MB before
   * anybody sees how long it is */
  soup_server_remove_websocket_extension(v.srv, SOUP_TYPE_WEBSOCKET_EXTENSION_DEFLATE);
  const SkimSrvUpConfig uc = {
    .hosts = (const char *const *)hv->pdata,
    .name = name,
    .allow_dev = allow_dev,
    .max_stations = max > 0 ? (guint)max : 0,
    .spots_per_min = spm > 0 ? (guint)spm : 0,
    .clients = v.clients,
    .releases = v.releases,
    .spot_cb = on_spot,
    .state_cb = on_state,
    .relay_cb = on_relay,
    .online_cb = on_online,
    .user = &v,
  };
  v.up = skim_srv_up_new(v.srv, &uc);
  const gint keep = g_key_file_get_integer(kf, "log", "keep_days", NULL);
  v.visits = login ? skim_srv_visits_new(state, &e) : NULL;
  if (e) {
    g_printerr("%s\n", e->message);
    return 2;
  }
  v.web = skim_srv_web_new(v.srv, state, keep > 0 ? (guint)keep : 30, v.visits);
  v.relay = skim_srv_relay_new(v.srv, v.up, v.web, v.visits);
  {
    char **from = g_key_file_get_string_list(kf, "admin", "from", NULL, NULL);
    const SkimSrvAdminConfig ac = { .state_dir = state, .from = (const char *const *)from, .clients = v.clients,
                                    .up = v.up, .web = v.web, .visits = v.visits, .state_cb = admin_state,
                                    .update_cb = admin_update, .user = &v };
    v.admin = skim_srv_admin_new(v.srv, &ac, &e);
    g_strfreev(from);
    if (!v.admin) {
      g_printerr("%s: [admin]: %s\n", config, e->message);
      return 2;
    }
    skim_srv_relay_managers(v.relay, skim_srv_admin_near, v.admin);
    skim_srv_visits_near(v.visits, skim_srv_admin_near, v.admin);
  }
  soup_server_add_handler(v.srv, "/api", on_api, &v, NULL);
  skim_srv_web_short_bodies(v.srv, "/api");
  g_timeout_add_seconds(60, minute, &v);
  {
    GError *te = NULL;
    const gboolean has = g_key_file_has_key(kf, "telnet", "port", NULL);
    const gint tport = has ? g_key_file_get_integer(kf, "telnet", "port", NULL) : 7300;
    char *tl = g_key_file_get_string(kf, "telnet", "listen", NULL);
    if (tport < 0 || tport > 65535) {
      g_printerr("%s: [telnet] port: 0 (off) to 65535\n", config);
      return 2;
    }
    if (tport > 0) {
      v.telnet = skim_srv_telnet_new(tl ? g_strstrip(tl) : NULL, (guint16)tport, v.name, &te);
      if (!v.telnet) {
        g_printerr("[telnet] port %d: %s\n", tport, te->message);
        return 2;
      }
      g_message("telnet: every station's spots on port %u", skim_srv_telnet_port(v.telnet));
      GInetAddress *ta = tl && tl[0] ? g_inet_address_new_from_string(tl) : NULL;
      if (!(ta && g_inet_address_get_is_loopback(ta))) {
        v.telnet_at = g_strdup_printf("%s:%u", (const char *)hv->pdata[0], skim_srv_telnet_port(v.telnet));
      }
      g_clear_object(&ta);
    }
    g_free(tl);
    skim_handoff_close_rest();                 /* a telnet port no longer here: its clients told */
  }
  GSocketAddress *sa = g_inet_socket_address_new(la, (guint16)lport);
  if (!soup_server_listen(v.srv, sa, 0, &e)) {
    g_printerr("listen %s:%u: %s\n", lhost, lport, e->message);
    return 2;
  }
  g_object_unref(sa);
  g_message("visitors: %s", v.visits ? "sign in with a callsign" : "no sign-in ([visitors] login = false)");
  g_message("ionospotter-server %s%s on %s:%u, for %s, state in %s", SKIMMER_VERSION, SKIMMER_BUILD, lhost,
            lport, hosts_s, state);
  g_unix_signal_add(SIGTERM, on_signal, &v);
  g_unix_signal_add(SIGINT, on_signal, &v);
  SkimHdUpdater *upd = skim_hd_updater_new(&uenv, upmode, (guint)uhour, on_update, &v);
  v.upd = upd;
  skim_hd_updater_start(upd, 600);
  {
    char *why = skim_hd_update_why_not(&uenv);
    g_message("update: %s%s%s", upmode == SKIM_HD_UPDATE_OFF ? "off" : upmode == SKIM_HD_UPDATE_NOTIFY ? "notify" : "auto",
              why ? " — this copy only reports: " : "", why ? why : "");
    g_free(why);
  }
  g_main_loop_run(v.loop);
  if (exec_new && uenv.appimage) { skim_handoff_arm(); }   /* telnet's sockets to the next process */
  v.upd = NULL;
  skim_hd_updater_free(upd);
  g_message("stopping");
  skim_srv_visits_near(v.visits, NULL, NULL);
  skim_srv_admin_free(v.admin);
  skim_srv_relay_free(v.relay);                    /* before the stations it talks to */
  v.relay = NULL;
  skim_srv_up_free(v.up);
  soup_server_disconnect(v.srv);
  g_object_unref(v.srv);
  skim_srv_releases_free(v.releases);
  skim_srv_clients_free(v.clients);
  skim_srv_telnet_free(v.telnet);
  if (v.online) { g_hash_table_destroy(v.online); }
  skim_hd_dbq_free(v.dbq);
  skim_srv_store_free(v.store);
  g_hash_table_destroy(v.cache);
  g_hash_table_destroy(v.asking);
  g_hash_table_destroy(v.kept);
  v.kept = NULL;
  g_free(v.kept_note);
  skim_srv_web_free(v.web);
  skim_srv_visits_free(v.visits);                  /* after the relay's sockets: the open visits logged */
  skim_srv_merge_free(v.merge);
  g_free(v.name);
  g_free(v.telnet_at);
  g_ptr_array_free(keys, TRUE);
  g_ptr_array_free(hv, TRUE);
  g_strfreev(hosts);
  g_strfreev(extra_keys);
  g_object_unref(la);
  g_key_file_unref(kf);
  g_main_loop_unref(v.loop);
  g_free(lhost);
  g_free(listen);
  g_free(hosts_s);
  g_free(name);
  g_free(rel_url);
  skim_hd_update_stopped(&uenv);
  if (exec_new && uenv.appimage) { skim_hd_update_exec(uenv.appimage, as_started); }
  g_strfreev(as_started);
  g_free(ustate);
  g_free(cfg_abs);
  g_free(ubase);
  g_free(config);
  g_free(state);
  g_free(apache);
  return 0;
}
