/* telnet.c — see telnet.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "telnet.h"

#include <gio/gio.h>
#include <math.h>
#include <string.h>

#define LINE_MAX_B     512
#define CLIENTS_MAX    256
#define CLIENTS_PER_IP 8
#define LOGIN_S        60
#define PROMPT         "Please enter your call: "

typedef struct {
  SkimSrvTelnet *t;
  GSocketConnection *conn;
  GSocket *sock;
  GSource *rx, *login_to;
  GString *rxbuf;
  char ip[64];
  char login[16];
} Client;

struct _SkimSrvTelnet {
  GSocketService *svc;
  GPtrArray *clients;          /* Client*                                     */
  char *name;
  guint16 port;
};

static void client_free(gpointer p) {
  Client *c = p;
  if (c->rx) { g_source_destroy(c->rx); g_source_unref(c->rx); }
  if (c->login_to) { g_source_destroy(c->login_to); g_source_unref(c->login_to); }
  g_io_stream_close(G_IO_STREAM(c->conn), NULL, NULL);
  g_object_unref(c->conn);
  g_string_free(c->rxbuf, TRUE);
  g_free(c);
}

static void drop(Client *c) { g_ptr_array_remove(c->t->clients, c); }

static gboolean send_all(Client *c, const char *s) {
  const gsize len = strlen(s);
  gsize done = 0;
  while (done < len) {
    const gssize n = g_socket_send(c->sock, s + done, len - done, NULL, NULL);
    if (n <= 0) { return FALSE; }              /* cannot take it: dropped    */
    done += (gsize)n;
  }
  return TRUE;
}

static gboolean call_ok(const char *s) {
  const gsize n = strlen(s);
  if (n < 3 || n > 15) { return FALSE; }
  for (const char *p = s; *p; p++) {
    if (!g_ascii_isalnum(*p) && *p != '/' && *p != '-') { return FALSE; }
  }
  return TRUE;
}

/* FALSE: c was dropped */
static gboolean on_line(Client *c, char *line) {
  g_strstrip(line);
  if (!c->login[0]) {
    for (char *p = line; *p; p++) { *p = g_ascii_toupper(*p); }
    if (!call_ok(line)) {
      if (!send_all(c, PROMPT)) { drop(c); return FALSE; }
      return TRUE;
    }
    g_strlcpy(c->login, line, sizeof(c->login));
    char *hello = g_strdup_printf("%s: hello %s, every station's spots follow.\r\n", c->t->name, c->login);
    const gboolean ok = send_all(c, hello);
    g_free(hello);
    if (!ok) { drop(c); return FALSE; }
    return TRUE;
  }
  if (g_ascii_strcasecmp(line, "bye") == 0 || g_ascii_strcasecmp(line, "quit") == 0) {
    drop(c);
    return FALSE;
  }
  return TRUE;
}

static gboolean on_rx(GSocket *sock, GIOCondition cond, gpointer data) {
  Client *c = data;
  (void)sock;
  if (cond & (G_IO_HUP | G_IO_ERR)) { drop(c); return G_SOURCE_REMOVE; }
  char buf[512];
  for (;;) {
    GError *e = NULL;
    const gssize n = g_socket_receive(c->sock, buf, sizeof(buf), NULL, &e);
    if (n > 0) {
      g_string_append_len(c->rxbuf, buf, n);
      if (c->rxbuf->len > 4 * LINE_MAX_B) { break; }
      continue;
    }
    if (n < 0 && g_error_matches(e, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) { g_clear_error(&e); break; }
    g_clear_error(&e);
    drop(c);
    return G_SOURCE_REMOVE;
  }
  const char *nl1 = memchr(c->rxbuf->str, '\n', c->rxbuf->len);
  if ((nl1 ? (gsize)(nl1 - c->rxbuf->str) : c->rxbuf->len) > LINE_MAX_B) { drop(c); return G_SOURCE_REMOVE; }
  char *nl;
  while ((nl = memchr(c->rxbuf->str, '\n', c->rxbuf->len))) {
    char *line = g_strndup(c->rxbuf->str, nl - c->rxbuf->str);
    g_string_erase(c->rxbuf, 0, (nl - c->rxbuf->str) + 1);
    const gboolean alive = on_line(c, line);
    g_free(line);
    if (!alive) { return G_SOURCE_REMOVE; }
  }
  return G_SOURCE_CONTINUE;
}

static gboolean on_login_late(gpointer data) {
  Client *c = data;
  g_source_unref(c->login_to);
  c->login_to = NULL;
  if (!c->login[0]) { drop(c); }
  return G_SOURCE_REMOVE;
}

static gboolean on_incoming(GSocketService *svc, GSocketConnection *conn, GObject *src, gpointer user) {
  SkimSrvTelnet *t = user;
  (void)svc;
  (void)src;
  char ip[64] = "?";
  GSocketAddress *ra = g_socket_connection_get_remote_address(conn, NULL);
  if (G_IS_INET_SOCKET_ADDRESS(ra)) {
    char *s = g_inet_address_to_string(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(ra)));
    g_strlcpy(ip, s, sizeof(ip));
    g_free(s);
  }
  g_clear_object(&ra);
  guint same = 0;
  for (guint i = 0; i < t->clients->len; i++) { same += strcmp(((Client *)t->clients->pdata[i])->ip, ip) == 0; }
  GSocket *s = g_socket_connection_get_socket(conn);
  g_socket_set_blocking(s, FALSE);
  if (t->clients->len >= CLIENTS_MAX || same >= CLIENTS_PER_IP) {
    static const char FULL[] = "too many connections - try again later\r\n";
    g_socket_send(s, FULL, sizeof(FULL) - 1, NULL, NULL);
    g_io_stream_close(G_IO_STREAM(conn), NULL, NULL);
    return TRUE;
  }
  Client *c = g_new0(Client, 1);
  c->t = t;
  c->conn = g_object_ref(conn);
  c->sock = s;
  c->rxbuf = g_string_new(NULL);
  g_strlcpy(c->ip, ip, sizeof(c->ip));
  g_ptr_array_add(t->clients, c);
  char *greet = g_strdup_printf("%s — every station's spots (IonoSpotter Server)\r\n" PROMPT, t->name);
  const gboolean ok = send_all(c, greet);
  g_free(greet);
  if (!ok) { drop(c); return TRUE; }
  c->login_to = g_timeout_source_new_seconds(LOGIN_S);
  g_source_set_callback(c->login_to, on_login_late, c, NULL);
  g_source_attach(c->login_to, NULL);
  c->rx = g_socket_create_source(s, G_IO_IN | G_IO_HUP | G_IO_ERR, NULL);
  g_source_set_callback(c->rx, G_SOURCE_FUNC(on_rx), c, NULL);
  g_source_attach(c->rx, NULL);
  return TRUE;
}

SkimSrvTelnet *skim_srv_telnet_new(const char *addr, guint16 port, const char *name, GError **error) {
  SkimSrvTelnet *t = g_new0(SkimSrvTelnet, 1);
  t->svc = g_socket_service_new();
  t->clients = g_ptr_array_new_with_free_func(client_free);
  t->name = g_strdup(name && name[0] ? name : "IonoSpotter Server");
  gboolean ok;
  if (addr && addr[0]) {
    GInetAddress *a = g_inet_address_new_from_string(addr);
    GSocketAddress *sa = a ? g_inet_socket_address_new(a, port) : NULL;
    GSocketAddress *eff = NULL;
    ok = sa && g_socket_listener_add_address(G_SOCKET_LISTENER(t->svc), sa, G_SOCKET_TYPE_STREAM,
                                             G_SOCKET_PROTOCOL_TCP, NULL, &eff, error);
    if (!sa && error && !*error) { g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s: not an address", addr); }
    if (ok && G_IS_INET_SOCKET_ADDRESS(eff)) { t->port = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(eff)); }
    g_clear_object(&eff);
    g_clear_object(&sa);
    g_clear_object(&a);
  } else if (port) {
    ok = g_socket_listener_add_inet_port(G_SOCKET_LISTENER(t->svc), port, NULL, error);
    t->port = port;
  } else {
    t->port = g_socket_listener_add_any_inet_port(G_SOCKET_LISTENER(t->svc), NULL, error);
    ok = t->port != 0;
  }
  if (!ok) {
    skim_srv_telnet_free(t);
    return NULL;
  }
  g_signal_connect(t->svc, "incoming", G_CALLBACK(on_incoming), t);
  g_socket_service_start(t->svc);
  return t;
}

void skim_srv_telnet_free(SkimSrvTelnet *t) {
  if (!t) { return; }
  g_socket_service_stop(t->svc);
  g_socket_listener_close(G_SOCKET_LISTENER(t->svc));
  g_object_unref(t->svc);
  g_ptr_array_free(t->clients, TRUE);
  g_free(t->name);
  g_free(t);
}

char *skim_srv_telnet_line(const char *station, const SkimUpSpot *s) {
  char khz[G_ASCII_DTOSTR_BUF_SIZE], spotter[24];
  g_ascii_formatd(khz, sizeof(khz), "%8.1f", s->hz / 1000.0);
  g_snprintf(spotter, sizeof(spotter), "%s-#:", station);
  GDateTime *at = g_date_time_new_from_unix_utc(s->ts);
  const int hh = at ? g_date_time_get_hour(at) : 0, mm = at ? g_date_time_get_minute(at) : 0;
  if (at) { g_date_time_unref(at); }
  const double snr = isfinite(s->snr) ? s->snr : 0;
  const gboolean classic = strcmp(s->mode, "CW") == 0 || strcmp(s->mode, "RTTY") == 0;
  if (!classic) {
    return g_strdup_printf("DX de %-9s %s  %-12s %-4s %3.0f dB  %-16s%02d%02dZ\r\n", spotter, khz, s->call, s->mode,
                           snr, s->msg[0] && strncmp(s->msg, "CQ", 2) == 0 ? "CQ" : "DE", hh, mm);
  }
  return g_strdup_printf("DX de %-9s %s  %-12s %-4s %3.0f dB  %2.0f %s  CQ      %02d%02dZ\r\n", spotter, khz, s->call,
                         s->mode, snr, isfinite(s->wpm) ? s->wpm : 0, strcmp(s->mode, "CW") == 0 ? "WPM" : "BPS", hh,
                         mm);
}

void skim_srv_telnet_spot(SkimSrvTelnet *t, const char *station, const SkimUpSpot *s) {
  if (!t || s->nocq) { return; }               /* not calling CQ: never out  */
  char *line = skim_srv_telnet_line(station, s);
  for (guint i = t->clients->len; i > 0; i--) {
    Client *c = t->clients->pdata[i - 1];
    if (c->login[0] && !send_all(c, line)) { g_ptr_array_remove_index(t->clients, i - 1); }
  }
  g_free(line);
}

guint skim_srv_telnet_clients(const SkimSrvTelnet *t) { return t ? t->clients->len : 0; }
guint16 skim_srv_telnet_port(const SkimSrvTelnet *t) { return t ? t->port : 0; }
