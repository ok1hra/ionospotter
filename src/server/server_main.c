/* server_main.c — ionospotter-server: the IonoSpotter Server (docs/SERVER.md).
 *
 * Phase 1: the uplink — stations connect, their spots are checked and kept
 * (2 h in memory); /api/stations, /api/spots.
 *
 * Exit codes as ionospotter: 0 stopped, 2 a bad config.
 *
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "../headless/json.h"
#include "../headless/release_keys.h"
#include "clients.h"
#include "releases.h"
#include "up_srv.h"

#include <glib-unix.h>
#include <libsoup/soup.h>
#include <math.h>
#include <string.h>

#define SPOT_KEEP_S (2 * 3600)
#define SPOT_MAX    200000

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
  "spots_per_min = 600\n";

typedef struct {
  gint64 t;
  char station[16];
  char band[8];
  SkimUpSpot s;
} Spot;

typedef struct {
  GMainLoop *loop;
  SoupServer *srv;
  SkimSrvClients *clients;
  SkimSrvReleases *releases;
  SkimSrvUp *up;
  GQueue spots;                 /* Spot*, oldest first                        */
} Srv;

static void on_spot(const SkimSrvStation *st, const SkimUpSpot *s, const char *band, gpointer user) {
  Srv *v = user;
  Spot *p = g_new0(Spot, 1);
  p->t = s->ts;
  g_strlcpy(p->station, st->call, sizeof(p->station));
  g_strlcpy(p->band, band, sizeof(p->band));
  p->s = *s;
  g_queue_push_tail(&v->spots, p);
  const gint64 old = g_get_real_time() / G_USEC_PER_SEC - SPOT_KEEP_S;
  while (v->spots.length > SPOT_MAX || (v->spots.head && ((Spot *)v->spots.head->data)->t < old)) {
    g_free(g_queue_pop_head(&v->spots));
  }
}

static void num(GString *o, const char *k, double v) {
  if (isfinite(v)) { g_string_append_printf(o, ",\"%s\":%.1f", k, v); }
  else { g_string_append_printf(o, ",\"%s\":null", k); }
}

static char *spots_json(Srv *v, gint64 minutes) {
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"now\":%" G_GINT64_FORMAT ",\"minutes\":%" G_GINT64_FORMAT ",\"spots\":[", now,
                         minutes);
  guint n = 0;
  for (GList *l = v->spots.tail; l; l = l->prev) {
    const Spot *p = l->data;
    if (p->t < now - minutes * 60) { break; }
    g_string_append_printf(o, "%s{\"t\":%" G_GINT64_FORMAT ",\"call\":\"", n++ ? "," : "", p->t);
    skim_json_append(o, p->s.call);
    g_string_append(o, "\",\"mode\":\"");
    skim_json_append(o, p->s.mode);
    g_string_append_printf(o, "\",\"khz\":%.2f", p->s.hz / 1000.0);
    num(o, "snr", p->s.snr);
    num(o, "speed", p->s.wpm);
    g_string_append(o, ",\"band\":\"");
    skim_json_append(o, p->band);
    g_string_append(o, "\",\"src\":\"");
    skim_json_append(o, p->station);
    g_string_append_c(o, '"');
    if (p->s.nocq) { g_string_append(o, ",\"nocq\":true"); }
    if (p->s.msg[0]) {
      g_string_append(o, ",\"msg\":\"");
      skim_json_append(o, p->s.msg);
      g_string_append_c(o, '"');
    }
    g_string_append_c(o, '}');
  }
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

static void reply(SoupServerMessage *msg, guint code, const char *type, char *body) {
  SoupMessageHeaders *h = soup_server_message_get_response_headers(msg);
  soup_message_headers_replace(h, "Cache-Control", "no-store");
  soup_message_headers_replace(h, "X-Content-Type-Options", "nosniff");
  soup_server_message_set_status(msg, code, NULL);
  soup_server_message_set_response(msg, type, SOUP_MEMORY_TAKE, body, strlen(body));
}

static void on_api(SoupServer *srv, SoupServerMessage *msg, const char *path, GHashTable *q, gpointer user) {
  Srv *v = user;
  (void)srv;
  if (strcmp(soup_server_message_get_method(msg), "GET") != 0) {
    reply(msg, 405, "text/plain", g_strdup("GET only\n"));
    return;
  }
  if (strcmp(path, "/api/stations") == 0) {
    reply(msg, 200, "application/json", skim_srv_up_json(v->up));
  } else if (strcmp(path, "/api/spots") == 0) {
    const char *m = q ? g_hash_table_lookup(q, "minutes") : NULL;
    const gint64 minutes = CLAMP(m ? g_ascii_strtoll(m, NULL, 10) : 30, 1, 120);
    reply(msg, 200, "application/json", spots_json(v, minutes));
  } else {
    reply(msg, 404, "text/plain", g_strdup("not here\n"));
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
  g_queue_init(&v.spots);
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
    .user = &v,
  };
  v.up = skim_srv_up_new(v.srv, &uc);
  soup_server_add_handler(v.srv, "/api", on_api, &v, NULL);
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
  skim_srv_up_free(v.up);
  soup_server_disconnect(v.srv);
  g_object_unref(v.srv);
  skim_srv_releases_free(v.releases);
  skim_srv_clients_free(v.clients);
  g_queue_clear_full(&v.spots, g_free);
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
