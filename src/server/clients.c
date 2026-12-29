/* clients.c — see clients.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "clients.h"

#include "../headless/json.h"
#include "../headless/uplink_proto.h"

#include <string.h>

#define SESS_KEEP_S (3 * 3600)    /* a client keeps 2 h of spots              */

typedef struct {
  char   *pk;
  gint64  first;
  gboolean blocked;
  gboolean spotted;         /* it sent a spot once (a line of before: yes)    */
  gint64  last;             /* unix s it was last here; 0 = not known         */
  char    loc[8], version[24], name[48];      /* … and as what                */
} Client;

typedef struct {
  guint64 s;
  gint64  t;
} Sess;

struct _SkimSrvClients {
  char *path, *spath;
  GHashTable *by_call;      /* CALL → Client*                                 */
  GHashTable *sess;         /* "CALL|sess" → Sess*                            */
  gboolean sess_dirty, seen_dirty;
};

static void client_free(gpointer p) {
  Client *c = p;
  g_free(c->pk);
  g_free(c);
}

static gint64 now_s(void) { return g_get_real_time() / G_USEC_PER_SEC; }

static void save_clients(SkimSrvClients *c) {
  GString *o = g_string_new("# ionospotter-server clients 1\n");
  GList *keys = g_list_sort(g_hash_table_get_keys(c->by_call), (GCompareFunc)strcmp);
  for (GList *l = keys; l; l = l->next) {
    const Client *k = g_hash_table_lookup(c->by_call, l->data);
    g_string_append_printf(o, "%s\t%s\t%" G_GINT64_FORMAT "\t%d\t%" G_GINT64_FORMAT "\t%s\t%s\t%s\t%d\n", (char *)l->data,
                           k->pk ? k->pk : "-", k->first, k->blocked ? 1 : 0, k->last, k->loc, k->version, k->name,
                           k->spotted ? 1 : 0);
  }
  g_list_free(keys);
  GError *e = NULL;
  if (!g_file_set_contents_full(c->path, o->str, (gssize)o->len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, &e)) {
    g_warning("clients: %s", e->message);
    g_clear_error(&e);
  } else {
    c->seen_dirty = FALSE;
  }
  g_string_free(o, TRUE);
}

SkimSrvClients *skim_srv_clients_open(const char *state_dir, GError **error) {
  if (g_mkdir_with_parents(state_dir, 0700) != 0) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_ACCES, "%s: cannot be made", state_dir);
    return NULL;
  }
  SkimSrvClients *c = g_new0(SkimSrvClients, 1);
  c->path = g_build_filename(state_dir, "clients.tsv", NULL);
  c->spath = g_build_filename(state_dir, "sessions.tsv", NULL);
  c->by_call = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, client_free);
  c->sess = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  char *text = NULL;
  if (g_file_get_contents(c->path, &text, NULL, NULL)) {
    char **ln = g_strsplit(text, "\n", -1);
    for (char **p = ln; *p; p++) {
      if (!(*p)[0] || (*p)[0] == '#') { continue; }
      char **f = g_strsplit(*p, "\t", 9);
      const guint nf = g_strv_length(f);
      if (nf >= 4) {
        Client *k = g_new0(Client, 1);
        k->pk = strcmp(f[1], "-") == 0 ? NULL : g_strdup(f[1]);
        k->first = g_ascii_strtoll(f[2], NULL, 10);
        k->blocked = f[3][0] == '1';
        k->spotted = nf < 9 || f[8][0] != '0';
        if (nf >= 8) {
          k->last = g_ascii_strtoll(f[4], NULL, 10);
          g_strlcpy(k->loc, f[5], sizeof(k->loc));
          g_strlcpy(k->version, f[6], sizeof(k->version));
          g_strlcpy(k->name, f[7], sizeof(k->name));
        }
        g_hash_table_replace(c->by_call, g_strdup(f[0]), k);
      }
      g_strfreev(f);
    }
    g_strfreev(ln);
    g_free(text);
  }
  if (g_file_get_contents(c->spath, &text, NULL, NULL)) {
    const gint64 now = now_s();
    char **ln = g_strsplit(text, "\n", -1);
    for (char **p = ln; *p; p++) {
      char **f = g_strsplit(*p, "\t", 5);
      if (g_strv_length(f) >= 4) {
        Sess *s = g_new0(Sess, 1);
        s->s = g_ascii_strtoull(f[2], NULL, 10);
        s->t = g_ascii_strtoll(f[3], NULL, 10);
        if (s->t > now - SESS_KEEP_S) {
          g_hash_table_replace(c->sess, g_strdup_printf("%s|%s", f[0], f[1]), s);
        } else {
          g_free(s);
        }
      }
      g_strfreev(f);
    }
    g_strfreev(ln);
    g_free(text);
  }
  return c;
}

/* a call bound that never spotted, long gone: anybody's again */
static void expire(SkimSrvClients *c) {
  const gint64 old = now_s() - SKIM_SRV_IDLE_DAYS * 86400;
  GHashTableIter it;
  gpointer key, v;
  g_hash_table_iter_init(&it, c->by_call);
  while (g_hash_table_iter_next(&it, &key, &v)) {
    const Client *k = v;
    if (k->blocked || k->spotted || !k->pk || k->first > old || k->last > old) { continue; }
    g_message("clients: %s forgotten: bound %d days ago or more, never a spot", (char *)key, SKIM_SRV_IDLE_DAYS);
    g_hash_table_iter_remove(&it);
    c->seen_dirty = TRUE;
  }
}

void skim_srv_clients_save(SkimSrvClients *c) {
  expire(c);
  if (c->seen_dirty) { save_clients(c); }
  if (!c->sess_dirty) { return; }
  const gint64 now = now_s();
  GString *o = g_string_new(NULL);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, c->sess);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const Sess *s = v;
    if (s->t <= now - SESS_KEEP_S) {
      g_hash_table_iter_remove(&it);
      continue;
    }
    char *bar = strchr(k, '|');
    if (!bar) { continue; }
    g_string_append_printf(o, "%.*s\t%s\t%" G_GUINT64_FORMAT "\t%" G_GINT64_FORMAT "\n", (int)(bar - (char *)k),
                           (char *)k, bar + 1, s->s, s->t);
  }
  GError *e = NULL;
  if (!g_file_set_contents_full(c->spath, o->str, (gssize)o->len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, &e)) {
    g_warning("clients: %s", e->message);
    g_clear_error(&e);
  } else {
    c->sess_dirty = FALSE;
  }
  g_string_free(o, TRUE);
}

void skim_srv_clients_free(SkimSrvClients *c) {
  if (!c) { return; }
  skim_srv_clients_save(c);
  g_hash_table_destroy(c->by_call);
  g_hash_table_destroy(c->sess);
  g_free(c->path);
  g_free(c->spath);
  g_free(c);
}

SkimSrvKeyVerdict skim_srv_clients_check(SkimSrvClients *c, const char *call, const char *pk) {
  Client *k = g_hash_table_lookup(c->by_call, call);
  if (k && k->blocked) { return SKIM_SRV_KEY_BLOCKED; }
  if (k && k->pk) { return strcmp(k->pk, pk) == 0 ? SKIM_SRV_KEY_OK : SKIM_SRV_KEY_OTHER; }
  if (!k) {
    k = g_new0(Client, 1);
    k->first = now_s();
    g_hash_table_replace(c->by_call, g_strdup(call), k);
  }
  k->pk = g_strdup(pk);
  g_message("clients: %s bound to the key %s", call, pk);
  save_clients(c);
  return SKIM_SRV_KEY_OK;
}

gboolean skim_srv_clients_known(SkimSrvClients *c, const char *call) {
  const Client *k = g_hash_table_lookup(c->by_call, call);
  return k && (k->pk || k->blocked);
}

void skim_srv_clients_spotted(SkimSrvClients *c, const char *call) {
  Client *k = g_hash_table_lookup(c->by_call, call);
  if (!k || k->spotted) { return; }
  k->spotted = TRUE;
  c->seen_dirty = TRUE;
}

gboolean skim_srv_clients_release(SkimSrvClients *c, const char *call) {
  Client *k = g_hash_table_lookup(c->by_call, call);
  if (!k || !k->pk) { return FALSE; }
  g_clear_pointer(&k->pk, g_free);
  save_clients(c);
  return TRUE;
}

gboolean skim_srv_clients_block(SkimSrvClients *c, const char *call, gboolean blocked) {
  Client *k = g_hash_table_lookup(c->by_call, call);
  if (!k) {
    k = g_new0(Client, 1);
    k->first = now_s();
    g_hash_table_replace(c->by_call, g_strdup(call), k);
  }
  k->blocked = blocked;
  save_clients(c);
  return TRUE;
}

/* a field of a line: what would end it, a space */
static void field(char *out, gsize sz, const char *in) {
  g_strlcpy(out, in ? in : "", sz);
  for (char *p = out; *p; p++) { if ((guchar)*p < 0x20) { *p = ' '; } }
}

void skim_srv_clients_seen(SkimSrvClients *c, const char *call, const char *loc, const char *version,
                           const char *name, gint64 t) {
  Client *k = g_hash_table_lookup(c->by_call, call);
  if (!k) { return; }                          /* bound before it is online */
  field(k->loc, sizeof(k->loc), loc);
  field(k->version, sizeof(k->version), version);
  field(k->name, sizeof(k->name), name);
  k->last = t;
  c->seen_dirty = TRUE;
}

void skim_srv_clients_seen_seed(SkimSrvClients *c, const char *call, gint64 t) {
  Client *k = g_hash_table_lookup(c->by_call, call);
  if (!k || k->last || t <= 0) { return; }
  k->last = t;
  c->seen_dirty = TRUE;
}

static int by_last(gconstpointer a, gconstpointer b, gpointer user) {
  const char *x = *(char *const *)a, *y = *(char *const *)b;
  const Client *p = g_hash_table_lookup(user, x), *q = g_hash_table_lookup(user, y);
  return p->last != q->last ? (p->last < q->last ? 1 : -1) : strcmp(x, y);
}

char *skim_srv_clients_offline_json(SkimSrvClients *c, GHashTable *online, gint64 since) {
  GPtrArray *a = g_ptr_array_new();
  GHashTableIter it;
  gpointer key, val;
  g_hash_table_iter_init(&it, c->by_call);
  while (g_hash_table_iter_next(&it, &key, &val)) {
    const Client *k = val;
    if (!k->blocked && k->spotted && k->last > since && !g_hash_table_contains(online, key)) { g_ptr_array_add(a, key); }
  }
  g_ptr_array_sort_with_data(a, by_last, c->by_call);
  GString *o = g_string_new("[");
  for (guint i = 0; i < a->len && i < SKIM_SRV_OFFLINE_MAX; i++) {
    const Client *k = g_hash_table_lookup(c->by_call, a->pdata[i]);
    g_string_append(o, i ? ",{\"call\":\"" : "{\"call\":\"");
    skim_json_append(o, a->pdata[i]);
    g_string_append(o, "\",\"loc\":\"");
    skim_json_append(o, k->loc);
    g_string_append(o, "\",\"name\":\"");
    skim_json_append(o, k->name);
    g_string_append(o, "\",\"version\":\"");
    skim_json_append(o, k->version);
    g_string_append_printf(o, "\",\"last\":%" G_GINT64_FORMAT "}", k->last);
  }
  g_string_append_c(o, ']');
  g_ptr_array_free(a, TRUE);
  return g_string_free(o, FALSE);
}

guint64 skim_srv_clients_session_last(SkimSrvClients *c, const char *call, const char *sess) {
  char *key = g_strdup_printf("%s|%s", call, sess);
  const Sess *s = g_hash_table_lookup(c->sess, key);
  g_free(key);
  return s ? s->s : 0;
}

void skim_srv_clients_session_set(SkimSrvClients *c, const char *call, const char *sess, guint64 s) {
  char *key = g_strdup_printf("%s|%s", call, sess);
  Sess *v = g_hash_table_lookup(c->sess, key);
  if (!v) {
    v = g_new0(Sess, 1);
    g_hash_table_replace(c->sess, key, v);
  } else {
    g_free(key);
  }
  v->s = s;
  v->t = now_s();
  c->sess_dirty = TRUE;
}

char *skim_srv_clients_json(SkimSrvClients *c) {
  GString *o = g_string_new("[");
  GList *keys = g_list_sort(g_hash_table_get_keys(c->by_call), (GCompareFunc)strcmp);
  for (GList *l = keys; l; l = l->next) {
    const Client *k = g_hash_table_lookup(c->by_call, l->data);
    char *fp = NULL;
    guint8 raw[32];
    if (k->pk && skim_up_b64_exact(k->pk, raw, 32)) { fp = skim_up_key_fingerprint(raw); }
    g_string_append_printf(o, "%s{\"call\":\"", o->len > 1 ? "," : "");
    skim_json_append(o, l->data);
    g_string_append_printf(o, "\",\"fingerprint\":%s%s%s,\"first\":%" G_GINT64_FORMAT ",\"blocked\":%s}",
                           fp ? "\"" : "", fp ? fp : "null", fp ? "\"" : "", k->first,
                           k->blocked ? "true" : "false");
    g_free(fp);
  }
  g_list_free(keys);
  g_string_append_c(o, ']');
  return g_string_free(o, FALSE);
}
