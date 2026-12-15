/* rbn_calls.c — see rbn_calls.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "rbn_calls.h"

#include <errno.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>

#define RBN_HOST  "telnet.reversebeacon.net"
#define RBN_PORT  7000
#define RETRY_S   60                   /* a lost connection: again after     */
#define SAVE_S    600                  /* today's file every 10 minutes      */
#define KEEP_DAYS 31

struct _SkimHdRbnCalls {
  char         *dir, *host, *call, *own;   /* own: the call without -N     */
  guint16       port;
  SkimKnown    *k;
  GThread      *thread;
  gint          stop;
  GCancellable *cancel;
  GMutex        lock;                  /* the state below                  */
  gboolean      connected;
  char         *error;
  gint          day;                   /* today (UTC)                       */
  guint64       today, lines;
  GHashTable   *today_calls;           /* call → TRUE                       */
};

static void base_of(const char *s, char *out, gsize n) {
  g_strlcpy(out, s, n);
  char *d = strchr(out, '-');
  if (d) { *d = '\0'; }
  for (char *x = out; *x; x++) { *x = g_ascii_toupper(*x); }
}

gboolean skim_hd_rbn_calls_line(const char *line, char *spotter, gsize ss, char *call, gsize cs) {
  while (*line == ' ' || *line == '\a') { line++; }
  if (g_ascii_strncasecmp(line, "DX de ", 6) != 0) { return FALSE; }
  const char *colon = strchr(line + 6, ':');
  if (!colon || colon == line + 6) { return FALSE; }
  char sp[64];
  g_strlcpy(sp, line + 6, MIN(sizeof sp, (gsize)(colon - line - 6) + 1));
  base_of(sp, spotter, ss);
  char **t = g_strsplit_set(colon + 1, " \t\r\n", -1);
  const char *tok[3] = { NULL, NULL, NULL };
  int n = 0;
  for (char **q = t; *q && n < 3; q++) {
    if (**q) { tok[n++] = *q; }
  }
  gboolean ok = FALSE;
  if (n == 3 && strcmp(tok[2], "CW") == 0) {
    char *end = NULL;
    const double khz = g_ascii_strtod(tok[0], &end);
    if (end && !*end && khz > 100 && khz < 500000 && *tok[1]) {
      g_strlcpy(call, tok[1], cs);
      for (char *x = call; *x; x++) { *x = g_ascii_toupper(*x); }
      ok = TRUE;
    }
  }
  g_strfreev(t);
  return ok && *spotter;
}

static void set_state(SkimHdRbnCalls *r, gboolean connected, const char *error) {
  g_mutex_lock(&r->lock);
  r->connected = connected;
  if (error) {
    g_free(r->error);
    r->error = g_strdup(error);
  } else if (connected) {
    g_clear_pointer(&r->error, g_free);
  }
  g_mutex_unlock(&r->lock);
}

static void save(SkimHdRbnCalls *r, gint day) {
  GError *e = NULL;
  if (!skim_known_save_day(r->k, r->dir, day, &e)) {
    g_warning("rbn calls: %s", e ? e->message : "cannot write");
    g_clear_error(&e);
  }
}

/* a new UTC day: yesterday's file whole, the old days out of memory and disk */
static void new_day(SkimHdRbnCalls *r, gint day) {
  g_mutex_lock(&r->lock);
  const gint old = r->day;
  r->day = day;
  r->today = 0;
  g_hash_table_remove_all(r->today_calls);
  g_mutex_unlock(&r->lock);
  if (old) { save(r, old); }
  skim_known_prune(r->k, day, KEEP_DAYS);
  GDir *gd = g_dir_open(r->dir, 0, NULL);
  if (!gd) { return; }
  GDateTime *t = g_date_time_new_from_unix_utc((gint64)(day - KEEP_DAYS) * 86400);
  char *first = g_date_time_format(t, "%Y%m%d.tsv");
  g_date_time_unref(t);
  const char *name;
  while ((name = g_dir_read_name(gd))) {
    if (strlen(name) == 12 && g_str_has_suffix(name, ".tsv") && strcmp(name, first) < 0) {
      char *p = g_build_filename(r->dir, name, NULL);
      g_unlink(p);
      g_free(p);
    }
  }
  g_free(first);
  g_dir_close(gd);
}

/* the time since `last` listened to, split at midnight */
static void cover(SkimHdRbnCalls *r, gint64 *last_us, gint64 now_us) {
  if (*last_us && now_us > *last_us) {
    gint64 a = *last_us;
    while (a < now_us) {
      const gint d = (gint)(a / G_USEC_PER_SEC / 86400);
      const gint64 end = MIN(now_us, ((gint64)d + 1) * 86400 * G_USEC_PER_SEC);
      skim_known_cover(r->k, d, (double)(end - a) / G_USEC_PER_SEC);
      a = end;
    }
  }
  *last_us = now_us;
}

static gpointer run(gpointer data) {
  SkimHdRbnCalls *r = data;
  char *login = g_strdup_printf("%s\r\n", r->call);
  gint64 saved = g_get_monotonic_time();
  while (!g_atomic_int_get(&r->stop)) {
    GSocketClient *cl = g_socket_client_new();
    g_socket_client_set_timeout(cl, 15);
    GError *err = NULL;
    GSocketConnection *c = g_socket_client_connect_to_host(cl, r->host, r->port, r->cancel, &err);
    g_object_unref(cl);
    if (!c) {
      char *e = g_strdup_printf("%s:%u: %s", r->host, r->port, err->message);
      set_state(r, FALSE, e);
      g_free(e);
      g_clear_error(&err);
    } else {
      set_state(r, TRUE, NULL);
      g_message("rbn calls: the RBN's feed from %s:%u", r->host, r->port);
      GSocket *sock = g_socket_connection_get_socket(c);
      g_socket_set_timeout(sock, 2);
      gboolean sent = FALSE;
      GString *buf = g_string_new(NULL);
      char rd[4096];
      gint64 quiet = 0, last = 0;
      while (!g_atomic_int_get(&r->stop)) {
        const gssize n = g_socket_receive(sock, rd, sizeof rd, r->cancel, &err);
        const gint64 now = g_get_real_time();
        const gint day = (gint)(now / G_USEC_PER_SEC / 86400);
        if (last) { cover(r, &last, now); }      /* listened since the first spot */
        if (day != r->day) { new_day(r, day); }
        if (g_get_monotonic_time() - saved >= (gint64)SAVE_S * G_USEC_PER_SEC) {
          save(r, r->day);
          saved = g_get_monotonic_time();
        }
        if (n < 0 && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
          g_clear_error(&err);
          if (!sent) { g_socket_send(sock, login, strlen(login), NULL, NULL); sent = TRUE; }
          if (++quiet > 300 / 2) {             /* 5 min without a byte: a dead link */
            set_state(r, FALSE, "nothing for 5 minutes — reconnecting");
            break;
          }
          continue;
        }
        if (n <= 0) {
          char *e = g_strdup_printf("the RBN closed the connection%s%s", err ? ": " : "", err ? err->message : "");
          set_state(r, FALSE, e);
          g_free(e);
          g_clear_error(&err);
          break;
        }
        quiet = 0;
        g_string_append_len(buf, rd, n);
        if (!sent && (strstr(buf->str, "call") || strstr(buf->str, "login"))) {
          g_socket_send(sock, login, strlen(login), NULL, NULL);
          sent = TRUE;
          char *nl0 = strrchr(buf->str, '\n');    /* the prompt itself is no line */
          g_string_truncate(buf, nl0 ? (gsize)(nl0 - buf->str) + 1 : 0);
        }
        char *nl;
        while ((nl = strchr(buf->str, '\n'))) {
          *nl = '\0';
          char sp[32], call[32];
          if (skim_hd_rbn_calls_line(buf->str, sp, sizeof sp, call, sizeof call) && strcmp(sp, r->own) != 0) {
            if (!last) { last = now; }           /* listened from the first spot */
            skim_known_add(r->k, r->day, call, 1);
            g_mutex_lock(&r->lock);
            r->today++;
            if (!g_hash_table_contains(r->today_calls, call)) { g_hash_table_add(r->today_calls, g_strdup(call)); }
            g_mutex_unlock(&r->lock);
          }
          g_mutex_lock(&r->lock);
          r->lines++;
          g_mutex_unlock(&r->lock);
          g_string_erase(buf, 0, (gssize)(nl - buf->str) + 1);
        }
        if (buf->len > 65536) { g_string_truncate(buf, 0); }
      }
      g_string_free(buf, TRUE);
      g_io_stream_close(G_IO_STREAM(c), NULL, NULL);
      g_object_unref(c);
      set_state(r, FALSE, NULL);
    }
    for (int i = 0; i < RETRY_S && !g_atomic_int_get(&r->stop); i++) { g_usleep(G_USEC_PER_SEC); }
  }
  g_free(login);
  return NULL;
}

SkimHdRbnCalls *skim_hd_rbn_calls_start(const char *dir, const char *hostport, const char *call,
                                        GError **error) {
  if (!call || !*call) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "the RBN wants a call to log in — [feed] call");
    return NULL;
  }
  GNetworkAddress *na = G_NETWORK_ADDRESS(g_network_address_parse(hostport && *hostport ? hostport : RBN_HOST,
                                                                  RBN_PORT, error));
  if (!na) { return NULL; }
  SkimHdRbnCalls *r = g_new0(SkimHdRbnCalls, 1);
  r->host = g_strdup(g_network_address_get_hostname(na));
  r->port = g_network_address_get_port(na);
  g_object_unref(na);
  r->dir = g_strdup(dir);
  r->call = g_ascii_strup(call, -1);
  char own[32];
  base_of(call, own, sizeof own);
  r->own = g_strdup(own);
  g_mutex_init(&r->lock);
  r->cancel = g_cancellable_new();
  r->today_calls = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  r->k = skim_known_new(30);
  const guint nd = skim_known_load_dir(r->k, dir);
  const gint day = (gint)(g_get_real_time() / G_USEC_PER_SEC / 86400);
  skim_known_prune(r->k, day, KEEP_DAYS);
  g_message("rbn calls: %u days in %s, %.1f of the 30 before today listened to", nd, dir,
            skim_known_history(r->k, day));
  skim_known_set_global(r->k);
  r->thread = g_thread_new("skim-rbn-calls", run, r);
  return r;
}

void skim_hd_rbn_calls_stop(SkimHdRbnCalls *r) {
  if (!r) { return; }
  g_atomic_int_set(&r->stop, 1);
  g_cancellable_cancel(r->cancel);
  g_thread_join(r->thread);
  if (r->day) { save(r, r->day); }
  if (skim_known_global() == r->k) { skim_known_set_global(NULL); }
  /* a pipeline may still be asking: the dictionary stays until the process ends */
  g_object_unref(r->cancel);
  g_hash_table_unref(r->today_calls);
  g_free(r->error);
  g_free(r->dir);
  g_free(r->host);
  g_free(r->call);
  g_free(r->own);
  g_mutex_clear(&r->lock);
  g_free(r);
}

char *skim_hd_rbn_calls_json(SkimHdRbnCalls *r) {
  const gint day = (gint)(g_get_real_time() / G_USEC_PER_SEC / 86400);
  const double hist = skim_known_history(r->k, day);
  g_mutex_lock(&r->lock);
  char *err = r->error ? g_strescape(r->error, NULL) : NULL;
  char *dir = g_strescape(r->dir, NULL);
  char *s = g_strdup_printf("{\"connected\":%s,\"error\":%s%s%s,\"today\":%" G_GUINT64_FORMAT
                            ",\"calls\":%u,\"history_days\":%.1f,\"dir\":\"%s\"}",
                            r->connected ? "true" : "false", err ? "\"" : "", err ? err : "null", err ? "\"" : "",
                            r->today, g_hash_table_size(r->today_calls), hist, dir);
  g_mutex_unlock(&r->lock);
  g_free(err);
  g_free(dir);
  return s;
}
