/* handoff.c — see handoff.h. Part of IonoSpotter. GPL-3.0-or-later. */
#include "handoff.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct {
  char    kind;                   /* 'L' listener, 'C' client               */
  char   *key;
  int     fd;
  char   *login;                  /* clients only                           */
} Entry;

static GMutex     lock;
static GPtrArray *came;           /* Entry* from the environment, not taken  */
static GPtrArray *given;          /* Entry* for the next exec                */
static gboolean   armed;
static guint      taken;

static void entry_free(gpointer p) {
  Entry *e = p;
  g_free(e->key);
  g_free(e->login);
  g_free(e);
}

static void fd_cloexec(int fd, gboolean on) {
  const int fl = fcntl(fd, F_GETFD);
  if (fl >= 0) { fcntl(fd, F_SETFD, on ? (fl | FD_CLOEXEC) : (fl & ~FD_CLOEXEC)); }
}

/* A TCP stream socket — and listening or not, as kind says. */
static gboolean fd_is(int fd, char kind) {
  int v = 0;
  socklen_t n = sizeof(v);
  if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &v, &n) != 0 || v != SOCK_STREAM) { return FALSE; }
  n = sizeof(v);
  if (getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &v, &n) != 0) { return FALSE; }
  return (kind == 'L') == (v != 0);
}

static gboolean key_ok(const char *k) {
  if (!k || !k[0] || strlen(k) > 120) { return FALSE; }
  for (const char *p = k; *p; p++) {
    if (*p == ',' || *p == ';' || (guchar)*p < 0x21 || (guchar)*p > 0x7e) { return FALSE; }
  }
  return TRUE;
}

void skim_handoff_init(void) {
  g_mutex_lock(&lock);
  if (!came) { came = g_ptr_array_new_with_free_func(entry_free); }
  if (!given) { given = g_ptr_array_new_with_free_func(entry_free); }
  const char *env = g_getenv(SKIM_HANDOFF_ENV);
  if (env && g_str_has_prefix(env, "1;")) {
    char **v = g_strsplit(env + 2, ";", -1);
    for (char **x = v; *x; x++) {
      char **f = g_strsplit(*x, ",", 4);
      const guint n = g_strv_length(f);
      char *end = NULL;
      const long fd = n >= 3 ? strtol(f[2], &end, 10) : -1;
      const char kind = n >= 3 && strlen(f[0]) == 1 ? f[0][0] : 0;
      if ((kind == 'L' || kind == 'C') && key_ok(f[1]) && end && !*end && fd > 2 && fd < 65536 &&
          fd_is((int)fd, kind)) {
        Entry *e = g_new0(Entry, 1);
        e->kind = kind;
        e->key = g_strdup(f[1]);
        e->fd = (int)fd;
        if (kind == 'C') {
          char *l = n >= 4 ? g_uri_unescape_string(f[3], NULL) : NULL;
          e->login = g_strdup(l ? l : "");
          g_free(l);
        }
        fd_cloexec(e->fd, TRUE);      /* a helper started later never gets it */
        g_ptr_array_add(came, e);
      }
      g_strfreev(f);
    }
    g_strfreev(v);
  }
  g_unsetenv(SKIM_HANDOFF_ENV);
  g_mutex_unlock(&lock);
}

void skim_handoff_arm(void) {
  g_mutex_lock(&lock);
  armed = TRUE;
  if (!given) { given = g_ptr_array_new_with_free_func(entry_free); }
  g_mutex_unlock(&lock);
}

gboolean skim_handoff_armed(void) {
  g_mutex_lock(&lock);
  const gboolean a = armed;
  g_mutex_unlock(&lock);
  return a;
}

/* An entry of came taken out (the caller owns it), NULL = none. */
static Entry *came_take(char kind, const char *key) {
  if (!came) { return NULL; }
  for (guint i = 0; i < came->len; i++) {
    Entry *e = g_ptr_array_index(came, i);
    if (e->kind == kind && strcmp(e->key, key) == 0) {
      return g_ptr_array_steal_index(came, i);
    }
  }
  return NULL;
}

static GSocket *listen_one(GSocketFamily fam, GInetAddress *a, guint16 port, GError **error) {
  GSocket *s = g_socket_new(fam, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, error);
  if (!s) { return NULL; }
  if (fam == G_SOCKET_FAMILY_IPV6 && !a) {
    g_socket_set_option(s, IPPROTO_IPV6, IPV6_V6ONLY, 0, NULL);   /* IPv4 too */
  }
  GInetAddress *any = a ? NULL : g_inet_address_new_any(fam);
  GSocketAddress *sa = g_inet_socket_address_new(a ? a : any, port);
  const gboolean ok = g_socket_bind(s, sa, TRUE, error) && g_socket_listen(s, error);
  g_object_unref(sa);
  g_clear_object(&any);
  if (!ok) { g_clear_object(&s); }
  return s;
}

GSocket *skim_handoff_listen(const char *key, const char *addr, guint16 port, GError **error) {
  if (key && port) {
    g_mutex_lock(&lock);
    Entry *e = came_take('L', key);
    g_mutex_unlock(&lock);
    if (e) {
      GSocket *s = g_socket_new_from_fd(e->fd, NULL);
      if (s) {
        GSocketAddress *la = g_socket_get_local_address(s, NULL);
        const gboolean same = G_IS_INET_SOCKET_ADDRESS(la) &&
                              g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(la)) == port;
        g_clear_object(&la);
        if (same) {
          g_socket_set_blocking(s, TRUE);
          g_mutex_lock(&lock);
          taken++;
          g_mutex_unlock(&lock);
          entry_free(e);
          return s;
        }
        g_socket_shutdown(s, TRUE, TRUE, NULL);
        g_object_unref(s);               /* closes it                        */
      } else {
        close(e->fd);
      }
      entry_free(e);
    }
  }
  if (addr && addr[0]) {
    GInetAddress *a = g_inet_address_new_from_string(addr);
    if (!a) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s: not an address", addr);
      return NULL;
    }
    GSocket *s = listen_one(g_inet_address_get_family(a), a, port, error);
    g_object_unref(a);
    return s;
  }
  GError *e6 = NULL;
  GSocket *s = listen_one(G_SOCKET_FAMILY_IPV6, NULL, port, &e6);
  if (s) { return s; }
  if (g_error_matches(e6, G_IO_ERROR, G_IO_ERROR_ADDRESS_IN_USE)) {
    g_propagate_error(error, e6);
    return NULL;
  }
  g_clear_error(&e6);
  return listen_one(G_SOCKET_FAMILY_IPV4, NULL, port, error);
}

static void client_free(gpointer p) {
  SkimHandoffClient *c = p;
  g_clear_object(&c->sock);
  g_free(c);
}

GPtrArray *skim_handoff_take_clients(const char *key) {
  GPtrArray *out = NULL;
  g_mutex_lock(&lock);
  for (Entry *e; (e = came_take('C', key)) != NULL; entry_free(e)) {
    GSocket *s = g_socket_new_from_fd(e->fd, NULL);
    if (!s) {
      close(e->fd);
      continue;
    }
    if (!out) { out = g_ptr_array_new_with_free_func(client_free); }
    SkimHandoffClient *c = g_new0(SkimHandoffClient, 1);
    c->sock = s;
    g_strlcpy(c->login, e->login ? e->login : "", sizeof(c->login));
    g_ptr_array_add(out, c);
    taken++;
  }
  g_mutex_unlock(&lock);
  return out;
}

static void give(char kind, const char *key, GSocket *s, const char *login) {
  if (!s || !key_ok(key)) { return; }
  g_mutex_lock(&lock);
  if (armed) {
    const int fd = fcntl(g_socket_get_fd(s), F_DUPFD_CLOEXEC, 3);
    if (fd >= 0) {
      Entry *e = g_new0(Entry, 1);
      e->kind = kind;
      e->key = g_strdup(key);
      e->fd = fd;
      e->login = kind == 'C' ? g_strdup(login ? login : "") : NULL;
      g_ptr_array_add(given, e);
    }
  }
  g_mutex_unlock(&lock);
}

void skim_handoff_give_listener(const char *key, GSocket *s) { give('L', key, s, NULL); }

void skim_handoff_give_client(const char *key, GSocket *s, const char *login) {
  give('C', key, s, login);
}

void skim_handoff_shutdown(GSocket *s) {
  if (s && !skim_handoff_armed()) { g_socket_shutdown(s, TRUE, TRUE, NULL); }
}

void skim_handoff_close_rest(void) {
  g_mutex_lock(&lock);
  if (came) {
    for (guint i = 0; i < came->len; i++) {
      Entry *e = g_ptr_array_index(came, i);
      shutdown(e->fd, SHUT_RDWR);
      close(e->fd);
    }
    g_ptr_array_set_size(came, 0);
  }
  g_mutex_unlock(&lock);
}

void skim_handoff_export(void) {
  g_mutex_lock(&lock);
  GString *v = g_string_new("1");
  GPtrArray *const lists[2] = { given, came };
  for (guint l = 0; l < 2; l++) {
    for (guint i = 0; lists[l] && i < lists[l]->len; i++) {
      const Entry *e = g_ptr_array_index(lists[l], i);
      fd_cloexec(e->fd, FALSE);
      g_string_append_printf(v, ";%c,%s,%d", e->kind, e->key, e->fd);
      if (e->kind == 'C') {
        char *l = g_uri_escape_string(e->login ? e->login : "", NULL, FALSE);
        g_string_append_printf(v, ",%s", l);
        g_free(l);
      }
    }
  }
  if (v->len > 1) {
    g_setenv(SKIM_HANDOFF_ENV, v->str, TRUE);
  } else {
    g_unsetenv(SKIM_HANDOFF_ENV);
  }
  g_string_free(v, TRUE);
  g_mutex_unlock(&lock);
}

guint skim_handoff_taken(void) {
  g_mutex_lock(&lock);
  const guint n = taken;
  g_mutex_unlock(&lock);
  return n;
}
