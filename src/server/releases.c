/* releases.c — see releases.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "releases.h"

#include "../headless/minisign.h"
#include "../headless/release_keys.h"

#include <curl/curl.h>
#include <string.h>

#define NO_KEEP_S    600
#define FAIL_KEEP_S  60
#define SIG_MAX      8192

typedef struct {
  SkimSrvRelVerdict v;
  gint64 until;               /* monotonic µs; G_MAXINT64 = for good          */
} Kept;

struct _SkimSrvReleases {
  char *path, *url;
  char **keys;
  GHashTable *kept;           /* version → Kept*                              */
  GMainContext *ctx;
  guint pending;              /* fetches running (at most 2)                 */
  GHashTable *waiting;        /* version → GPtrArray of Waiter*: one fetch a version */
  double budget;              /* fetches left: 20 a 10 min, so a stranger's
                               * made-up versions cost GitHub next to nothing */
  gint64 budget_at;
  gboolean dying;             /* freed while a fetch runs: the last one frees */
};

typedef struct { SkimSrvRelCb cb; gpointer user; } Waiter;

typedef struct {
  SkimSrvReleases *r;         /* only read on the thread: url, keys           */
  char *version, *url;
  char **keys;
  SkimSrvRelVerdict v;
  char why[160];
} Job;

static gboolean version_ok(const char *v) {
  if (!v || !v[0] || strlen(v) > 20 || !g_ascii_isdigit(v[0])) { return FALSE; }
  for (const char *p = v; *p; p++) {
    if (!g_ascii_isdigit(*p) && *p != '.') { return FALSE; }
  }
  return TRUE;
}

SkimSrvReleases *skim_srv_releases_new(const char *state_dir, const char *url,
                                       const char *const *keys) {
  SkimSrvReleases *r = g_new0(SkimSrvReleases, 1);
  r->path = g_build_filename(state_dir, "releases.txt", NULL);
  r->url = g_strdup(url && url[0] ? url : SKIM_SRV_RELEASE_URL);
  r->keys = g_strdupv((char **)(keys ? keys : SKIM_RELEASE_KEYS));
  r->kept = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  r->ctx = g_main_context_ref_thread_default();
  r->waiting = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
  r->budget = 20;
  r->budget_at = g_get_monotonic_time();
  char *text = NULL;
  if (g_file_get_contents(r->path, &text, NULL, NULL)) {
    char **ln = g_strsplit(text, "\n", -1);
    for (char **p = ln; *p; p++) {
      g_strstrip(*p);
      if (version_ok(*p)) {
        Kept *k = g_new0(Kept, 1);
        k->v = SKIM_SRV_REL_YES;
        k->until = G_MAXINT64;
        g_hash_table_replace(r->kept, g_strdup(*p), k);
      }
    }
    g_strfreev(ln);
    g_free(text);
  }
  return r;
}

static void really_free(SkimSrvReleases *r) {
  g_hash_table_destroy(r->waiting);
  g_hash_table_destroy(r->kept);
  g_strfreev(r->keys);
  g_main_context_unref(r->ctx);
  g_free(r->path);
  g_free(r->url);
  g_free(r);
}

void skim_srv_releases_free(SkimSrvReleases *r) {
  if (!r) { return; }
  if (r->pending) {
    r->dying = TRUE;
    return;
  }
  really_free(r);
}

static void save(SkimSrvReleases *r) {
  GString *o = g_string_new(NULL);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, r->kept);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    if (((Kept *)v)->v == SKIM_SRV_REL_YES) { g_string_append_printf(o, "%s\n", (char *)k); }
  }
  g_file_set_contents_full(r->path, o->str, (gssize)o->len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
  g_string_free(o, TRUE);
}

static size_t on_data(char *p, size_t size, size_t n, void *data) {
  GByteArray *b = data;
  if (b->len + size * n > SIG_MAX) { return 0; }
  g_byte_array_append(b, (const guint8 *)p, (guint)(size * n));
  return size * n;
}

static char *expand(const char *tmpl, const char *v) {
  char **parts = g_strsplit(tmpl, "{v}", -1);
  char *u = g_strjoinv(v, parts);
  g_strfreev(parts);
  return u;
}

static gpointer job_thread(gpointer data) {
  Job *j = data;
  GByteArray *b = g_byte_array_new();
  CURL *c = curl_easy_init();
  long code = 0;
  CURLcode rc = CURLE_FAILED_INIT;
  if (c) {
    curl_easy_setopt(c, CURLOPT_URL, j->url);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#endif
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "ionospotter-server/" SKIMMER_VERSION);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, b);
    rc = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
  }
  const gboolean file = g_str_has_prefix(j->url, "file:");
  if (rc != CURLE_OK && !(file && rc == CURLE_FILE_COULDNT_READ_FILE)) {
    j->v = SKIM_SRV_REL_UNKNOWN;
    g_snprintf(j->why, sizeof(j->why), "the release list could not be read (%s)", curl_easy_strerror(rc));
  } else if ((!file && code == 404) || (file && rc == CURLE_FILE_COULDNT_READ_FILE)) {
    j->v = SKIM_SRV_REL_NO;
    g_snprintf(j->why, sizeof(j->why), "%s is not a release", j->version);
  } else if (!file && code != 200) {
    j->v = SKIM_SRV_REL_UNKNOWN;
    g_snprintf(j->why, sizeof(j->why), "the release list answered %ld", code);
  } else {
    g_byte_array_append(b, (const guint8 *)"", 1);
    char *comment = NULL;
    GError *e = NULL;
    char *asset = g_strdup_printf("ionospotter-%s-x86_64.AppImage", j->version);
    if (!skim_minisign_verify_comment((const char *)b->data, (const char *const *)j->keys, &comment, &e)) {
      j->v = SKIM_SRV_REL_NO;
      g_snprintf(j->why, sizeof(j->why), "%s: %s", j->version, e->message);
      g_clear_error(&e);
    } else if (!strstr(comment, asset)) {
      j->v = SKIM_SRV_REL_NO;
      g_snprintf(j->why, sizeof(j->why), "%s: the signature names another file", j->version);
    } else {
      j->v = SKIM_SRV_REL_YES;
    }
    g_free(asset);
    g_free(comment);
  }
  g_byte_array_unref(b);
  return NULL;
}

static gboolean job_done(gpointer data) {
  Job *j = data;
  SkimSrvReleases *r = j->r;
  r->pending--;
  if (r->dying) {
    if (!r->pending) { really_free(r); }
    g_free(j->version);
    g_free(j->url);
    g_strfreev(j->keys);
    g_free(j);
    return G_SOURCE_REMOVE;
  }
  Kept *k = g_new0(Kept, 1);
  k->v = j->v;
  k->until = j->v == SKIM_SRV_REL_YES ? G_MAXINT64
           : g_get_monotonic_time() + (j->v == SKIM_SRV_REL_NO ? NO_KEEP_S : FAIL_KEEP_S) * G_USEC_PER_SEC;
  g_hash_table_replace(j->r->kept, g_strdup(j->version), k);
  if (j->v == SKIM_SRV_REL_YES) {
    save(j->r);
    g_message("releases: %s is a signed release", j->version);
  } else {
    g_message("releases: %s", j->why);
  }
  GPtrArray *w = NULL;
  char *wkey = NULL;
  g_hash_table_steal_extended(r->waiting, j->version, (gpointer *)&wkey, (gpointer *)&w);
  g_free(wkey);
  for (guint i = 0; w && i < w->len; i++) {
    const Waiter *x = w->pdata[i];
    x->cb(j->v, j->why, x->user);
  }
  if (w) { g_ptr_array_unref(w); }
  g_free(j->version);
  g_free(j->url);
  g_strfreev(j->keys);
  g_free(j);
  return G_SOURCE_REMOVE;
}

static gpointer job_run(gpointer data) {
  Job *j = data;
  job_thread(j);
  g_main_context_invoke(j->r->ctx, job_done, j);
  return NULL;
}

gboolean skim_srv_releases_knows(SkimSrvReleases *r, const char *version) {
  const Kept *k = version ? g_hash_table_lookup(r->kept, version) : NULL;
  return !version_ok(version) || (k && k->until > g_get_monotonic_time()) || g_hash_table_contains(r->waiting, version);
}

void skim_srv_releases_check(SkimSrvReleases *r, const char *version, SkimSrvRelCb cb,
                             gpointer user) {
  if (!version_ok(version)) {
    cb(SKIM_SRV_REL_NO, "not a version number", user);
    return;
  }
  const Kept *k = g_hash_table_lookup(r->kept, version);
  if (k && k->until > g_get_monotonic_time()) {
    cb(k->v, k->v == SKIM_SRV_REL_YES ? NULL : "not a release (checked lately)", user);
    return;
  }
  Waiter *x = g_new0(Waiter, 1);
  x->cb = cb;
  x->user = user;
  GPtrArray *w = g_hash_table_lookup(r->waiting, version);
  if (w) {                                     /* a fetch of it runs: its answer */
    g_ptr_array_add(w, x);
    return;
  }
  const gint64 now = g_get_monotonic_time();
  r->budget = MIN(20.0, r->budget + (now - r->budget_at) / (600.0 * G_USEC_PER_SEC) * 20.0);
  r->budget_at = now;
  if (r->pending >= 2 || r->budget < 1) {
    g_free(x);
    cb(SKIM_SRV_REL_UNKNOWN, "the release check is busy — later", user);
    return;
  }
  r->budget -= 1;
  r->pending++;
  w = g_ptr_array_new_with_free_func(g_free);
  g_ptr_array_add(w, x);
  g_hash_table_replace(r->waiting, g_strdup(version), w);
  Job *j = g_new0(Job, 1);
  j->r = r;
  j->version = g_strdup(version);
  j->url = expand(r->url, version);
  j->keys = g_strdupv(r->keys);
  g_thread_unref(g_thread_new("skim-release", job_run, j));
}
