/* server_main.c — ionospotter-server: the IonoSpotter Server (docs/SERVER.md).
 *
 * The uplink (stations connect, their spots checked), the spots as one
 * stream (merge.c, 2 h in memory), the page (srv_web.c): /api/stations,
 * /api/spots.
 *
 * Exit codes as ionospotter: 0 stopped, 2 a bad config.
 *
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "../headless/json.h"
#include "../headless/release_keys.h"
#include "clients.h"
#include "merge.h"
#include "srv_web.h"
#include "telnet.h"
#include "store.h"
#include "relay.h"
#include "../headless/dbq.h"
#include "releases.h"
#include "up_srv.h"

#include <glib-unix.h>
#include <libsoup/soup.h>
#include <math.h>
#include <string.h>

static const char DEFAULT_INI[] =
  "# ionospotter-server — the IonoSpotter Server (docs/SERVER.md)\n"
  "\n"
  "[server]\n"
  "# where apache passes it (never a public address: apache does TLS)\n"
  "listen = 127.0.0.1:8090\n"
  "# the public names apache serves it under (comma-separated) — required:\n"
  "# a station signs the name it connected to\n"
  "host =\n"
  "# the server's name, shown to the stations and on the page\n"
  "name = IonoSpotter Server\n"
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
  "# the map's centre: a locator (4 or 6 characters); empty = JN18\n"
  "locator =\n"
  "\n"
  "[db]\n"
  "# every station's spots kept (spots.db in the state directory) for the\n"
  "# comparison: days\n"
  "keep_days = 365\n"
  "\n"
  "[log]\n"
  "# the visitors' log (access-YYYYMMDD.tsv in the state directory): days kept\n"
  "keep_days = 30\n";

typedef struct {
  GMainLoop *loop;
  SoupServer *srv;
  SkimSrvClients *clients;
  SkimSrvReleases *releases;
  SkimSrvUp *up;
  SkimSrvMerge *merge;
  SkimSrvWeb *web;
  SkimSrvTelnet *telnet;
  SkimSrvStore *store;
  SkimSrvRelay *relay;
  SkimHdDbq *dbq;              /* the comparison's sandboxed helper; NULL = none */
  GHashTable *cache;           /* request line → Cached*                       */
  GMainContext *ctx;
  char *name;
  char loc[8];                  /* [page] locator: the map's centre            */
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
  if (!v->relay) { return; }
  if (!online) { skim_srv_relay_gone(v->relay, st->call); }
  skim_srv_relay_station(v->relay, st->call, online && st->wf);
}

static void on_state(const SkimSrvStation *st, const char *const *on, gpointer user) {
  Srv *v = user;
  skim_srv_store_state(v->store, st->call, on, g_get_real_time() / G_USEC_PER_SEC);
}

/* ---- the comparison (ionospotter-server-q, through dbq.c) ------------------------- */

typedef struct { char *json; gint64 at; } Cached;

static void cached_free(gpointer p) {
  Cached *c = p;
  g_free(c->json);
  g_free(c);
}

typedef struct {
  Srv *v;
  SoupServerMessage *msg;
  char *path, *line, *json;
  guint status;
  gint64 keep_s;
} Ask;

static gboolean ask_reply(gpointer data) {
  Ask *a = data;
  if (a->json && a->status != 503) {
    Cached *c = g_new0(Cached, 1);
    c->json = g_strdup(a->json);
    c->at = g_get_monotonic_time();
    if (g_hash_table_size(a->v->cache) > 200) { g_hash_table_remove_all(a->v->cache); }
    g_hash_table_replace(a->v->cache, g_strdup(a->line), c);
  }
  skim_srv_web_reply(a->v->web, a->msg, a->path, a->json ? 200 : 503, a->json ? "application/json" : "text/plain",
                     a->json ? a->json : g_strdup("the comparison is busy or down — later\n"));
  a->json = NULL;
  soup_server_message_unpause(a->msg);
  g_object_unref(a->msg);
  g_free(a->path);
  g_free(a->line);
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
  Ask *a = g_new0(Ask, 1);
  a->v = v;
  a->msg = g_object_ref(msg);
  a->path = g_strdup(path);
  a->line = line;
  soup_server_message_pause(msg);
  if (!skim_hd_dbq_ask(v->dbq, line, ask_done, a)) {
    a->json = NULL;
    ask_reply(a);
  }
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

/* {"name":…,"now":…,"stations":[… "spots30":N …]} — the stations online,
 * each with the entries it spotted in 30 min (the header's bars). */
static char *stations_json(Srv *v) {
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  GHashTable *n30 = skim_srv_merge_counts(v->merge, now - 1800);
  char *list = skim_srv_up_json(v->up, n30);
  GString *o = g_string_new("{\"name\":\"");
  skim_json_append(o, v->name);
  g_string_append_printf(o, "\",\"version\":\"%s%s\",\"now\":%" G_GINT64_FORMAT ",\"stations\":%s}",
                         SKIMMER_VERSION, SKIMMER_BUILD, now, list);
  g_free(list);
  g_hash_table_destroy(n30);
  return g_string_free(o, FALSE);
}

static void on_api(SoupServer *srv, SoupServerMessage *msg, const char *path, GHashTable *q, gpointer user) {
  Srv *v = user;
  (void)srv;
  if (strcmp(soup_server_message_get_method(msg), "GET") != 0) {
    skim_srv_web_reply(v->web, msg, path, 405, "text/plain", g_strdup("GET only\n"));
    return;
  }
  if (strcmp(path, "/api/stations") == 0) {
    skim_srv_web_reply(v->web, msg, path, 200, "application/json", stations_json(v));
  } else if (strcmp(path, "/api/spots") == 0) {
    const char *m = q ? g_hash_table_lookup(q, "minutes") : NULL;
    const gint64 minutes = CLAMP(m ? g_ascii_strtoll(m, NULL, 10) : 30, 1, 120);
    char *j = skim_srv_merge_json(v->merge, g_get_real_time() / G_USEC_PER_SEC, minutes);
    char *with = g_strdup_printf("{\"locator\":\"%s\",%s", v->loc, j + 1);   /* (checked: letters, digits) */
    g_free(j);
    skim_srv_web_reply(v->web, msg, path, 200, "application/json", with);
  } else if (strcmp(path, "/api/compare") == 0) {
    api_compare(v, msg, path, q);
  } else if (strcmp(path, "/api/compare/stations") == 0) {
    ask(v, msg, path, g_strdup("INFO"), 60);
  } else {
    skim_srv_web_reply(v->web, msg, path, 404, "text/plain", g_strdup("not here\n"));
  }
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
  char *config = NULL, *state = NULL;
  gboolean version = FALSE, check = FALSE;
  GOptionEntry opts[] = {
    { "config", 'c', 0, G_OPTION_ARG_FILENAME, &config, "server.ini", "FILE" },
    { "state", 0, 0, G_OPTION_ARG_FILENAME, &state, "the state directory", "DIR" },
    { "check-config", 0, 0, G_OPTION_ARG_NONE, &check, "read the config and stop", NULL },
    { "version", 0, 0, G_OPTION_ARG_NONE, &version, "print the version", NULL },
    { NULL, 0, 0, 0, NULL, NULL, NULL },
  };
  GOptionContext *oc = g_option_context_new("— the IonoSpotter Server");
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
  if (!config) { config = default_path("CONFIGURATION_DIRECTORY", g_get_user_config_dir(), "server.ini"); }
  if (!state) {
    const char *d = g_getenv("STATE_DIRECTORY");
    state = d && d[0] ? g_strdup(d) : g_build_filename(g_get_user_state_dir(), "ionospotter-server", NULL);
  }
  if (!g_file_test(config, G_FILE_TEST_EXISTS)) {
    char *dir = g_path_get_dirname(config);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    g_file_set_contents_full(config, DEFAULT_INI, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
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
  if (check) {
    g_print("%s: fine\n", config);
    return 0;
  }

  Srv v = { 0 };
  v.name = g_strdup(name && name[0] ? name : "IonoSpotter Server");
  v.merge = skim_srv_merge_new();
  v.ctx = g_main_context_default();
  v.cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, cached_free);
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
    v.store = skim_srv_store_open(state, kd > 0 ? (guint)kd : 365, &e);
    if (!v.store) {
      g_printerr("%s\n", e->message);
      return 2;
    }
    char *hp = helper_path();
    char *abs = g_canonicalize_filename(state, NULL);
    if (hp) {
      v.dbq = skim_hd_dbq_new(hp, abs, FALSE);
    } else {
      g_warning("ionospotter-server-q not found beside this program: no comparison");
    }
    g_free(abs);
    g_free(hp);
  }
  v.srv = soup_server_new("server-header", "", NULL);
  const SkimSrvUpConfig uc = {
    .hosts = (const char *const *)hv->pdata,
    .name = name && name[0] ? name : "IonoSpotter Server",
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
  v.web = skim_srv_web_new(v.srv, state, keep > 0 ? (guint)keep : 30);
  v.relay = skim_srv_relay_new(v.srv, v.up, v.web);
  soup_server_add_handler(v.srv, "/api", on_api, &v, NULL);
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
    }
    g_free(tl);
  }
  GSocketAddress *sa = g_inet_socket_address_new(la, (guint16)lport);
  if (!soup_server_listen(v.srv, sa, 0, &e)) {
    g_printerr("listen %s:%u: %s\n", lhost, lport, e->message);
    return 2;
  }
  g_object_unref(sa);
  g_message("ionospotter-server %s%s on %s:%u, for %s, state in %s", SKIMMER_VERSION, SKIMMER_BUILD, lhost,
            lport, hosts_s, state);
  g_unix_signal_add(SIGTERM, on_signal, &v);
  g_unix_signal_add(SIGINT, on_signal, &v);
  g_main_loop_run(v.loop);
  g_message("stopping");
  skim_srv_relay_free(v.relay);                    /* before the stations it talks to */
  v.relay = NULL;
  skim_srv_up_free(v.up);
  soup_server_disconnect(v.srv);
  g_object_unref(v.srv);
  skim_srv_releases_free(v.releases);
  skim_srv_clients_free(v.clients);
  skim_srv_telnet_free(v.telnet);
  skim_hd_dbq_free(v.dbq);
  skim_srv_store_free(v.store);
  g_hash_table_destroy(v.cache);
  skim_srv_web_free(v.web);
  skim_srv_merge_free(v.merge);
  g_free(v.name);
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
  g_free(config);
  g_free(state);
  return 0;
}
