/* server_relay_probe.c — the gate `server-mock`'s waterfall through the
 * server: open /rx/<CALL>/ws/waterfall on a running ionospotter-server as a
 * browser would (its Origin the server's own), ask for a band's picture,
 * and say what came: the station's hello and its rows.
 *
 *   ionospotter-server-relay-probe http://127.0.0.1:PORT CALL [ORIGIN]
 *
 * Exit 0 with "hello rows=N" when the hello and two rows came within 20 s;
 * 1 otherwise (the close's reason printed). ORIGIN given: sent as it is
 * (another origin must be refused). SKIM_PROBE_HOLD=N keeps the socket open
 * N s more after the rows (a second viewer meanwhile meets the cap),
 * SKIM_PROBE_COOKIE=… is sent as the Cookie (the visitor signed in).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include <libsoup/soup.h>
#include <stdlib.h>
#include <string.h>

static GMainLoop *loop;
static gboolean hello;
static guint rows;
static char *why;

static gboolean quit_cb(gpointer data) {
  (void)data;
  g_main_loop_quit(loop);
  return G_SOURCE_REMOVE;
}

static void on_message(SoupWebsocketConnection *ws, gint type, GBytes *msg, gpointer data) {
  (void)data;
  gsize n = 0;
  const guint8 *d = g_bytes_get_data(msg, &n);
  if (type == SOUP_WEBSOCKET_DATA_TEXT && n && strstr((const char *)d, "\"type\":\"hello\"")) {
    hello = TRUE;
    soup_websocket_connection_send_text(ws, "band=0&lo=7040000&hi=7050000&w=200&rate=10");
  } else if (type == SOUP_WEBSOCKET_DATA_BINARY && n > 32 && d[0] == 1) {
    char a[24];
    g_snprintf(a, sizeof(a), "a=%u", (guint)(d[4] | d[5] << 8 | d[6] << 16 | (guint)d[7] << 24));
    soup_websocket_connection_send_text(ws, a);
    if (++rows == 2) {
      const char *hold = g_getenv("SKIM_PROBE_HOLD");
      if (hold && atoi(hold) > 0) {
        g_print("holding\n");
        g_timeout_add_seconds((guint)atoi(hold), quit_cb, NULL);
      } else {
        g_main_loop_quit(loop);
      }
    }
  }
}

static void on_closed(SoupWebsocketConnection *ws, gpointer data) {
  (void)data;
  if (rows >= 2) { g_main_loop_quit(loop); return; }   /* closed while held */
  why = g_strdup(soup_websocket_connection_get_close_data(ws));
  g_main_loop_quit(loop);
}

static void on_conn(GObject *src, GAsyncResult *res, gpointer data) {
  (void)data;
  GError *e = NULL;
  SoupWebsocketConnection *ws = soup_session_websocket_connect_finish(SOUP_SESSION(src), res, &e);
  if (!ws) {
    why = g_strdup(e->message);
    g_main_loop_quit(loop);
    return;
  }
  g_signal_connect(ws, "message", G_CALLBACK(on_message), NULL);
  g_signal_connect(ws, "closed", G_CALLBACK(on_closed), NULL);
}

static gboolean late(gpointer data) {
  (void)data;
  why = g_strdup("20 s passed");
  g_main_loop_quit(loop);
  return G_SOURCE_REMOVE;
}

int main(int argc, char **argv) {
  if (argc < 3) { g_printerr("usage: %s http://HOST:PORT CALL [ORIGIN]\n", argv[0]); return 2; }
  loop = g_main_loop_new(NULL, FALSE);
  char *ws_url = g_strdup_printf("ws%s/rx/%s/ws/waterfall", argv[1] + 4, argv[2]);
  SoupSession *s = soup_session_new();
  SoupMessage *m = soup_message_new("GET", ws_url);
  if (!g_getenv("SKIM_PROBE_DIRECT")) {        /* as apache passes a visitor on; without = the manager's address */
    soup_message_headers_replace(soup_message_get_request_headers(m), "X-Forwarded-For", "127.0.0.1");
  }
  if (g_getenv("SKIM_PROBE_COOKIE")) {
    soup_message_headers_replace(soup_message_get_request_headers(m), "Cookie", g_getenv("SKIM_PROBE_COOKIE"));
  }
  soup_session_websocket_connect_async(s, m, argc > 3 ? argv[3] : argv[1], NULL, G_PRIORITY_DEFAULT, NULL, on_conn, NULL);
  const char *hold = g_getenv("SKIM_PROBE_HOLD");
  g_timeout_add_seconds(20 + (hold ? (guint)atoi(hold) : 0), late, NULL);
  g_main_loop_run(loop);
  g_print("%s rows=%u%s%s\n", hello ? "hello" : "no-hello", rows, why ? " closed: " : "", why ? why : "");
  return hello && rows >= 2 ? 0 : 1;
}
