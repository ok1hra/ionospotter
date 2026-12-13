/* patt3ch.c — see patt3ch.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "patt3ch.h"

#include "gated.h"
#include "scp_update.h"

#include <curl/curl.h>
#include <glib/gstdio.h>
#include <string.h>

#define PATT_URL   "https://data.reversebeacon.net/downloads/patt3ch/patt3ch.lst"
#define PATT_AGE_S (7 * 86400)
#define PATT_MAX   (4u << 20)
#define PATT_MIN   5000

static gint fetching;

gboolean skim_hd_patt3ch_looks_right(const char *text, gsize len) {
  guint good = 0, bad = 0;
  const char *p = text, *end = text + len;
  while (p < end) {
    const char *nl = memchr(p, '\n', (gsize)(end - p));
    const char *e = nl ? nl : end;
    gsize n = (gsize)(e - p);
    if (n && p[n - 1] == '\r') { n--; }
    if (n) {
      gboolean ok = n >= 3 && n <= 18 && p[1] == ' ';
      for (gsize i = 2; ok && i < n; i++) {
        const char c = p[i];
        ok = c == '@' || c == '#' || c == '/' || g_ascii_isupper(c) || g_ascii_isdigit(c);
      }
      if (ok) { good++; } else { bad++; }
    }
    p = e + 1;
  }
  return good >= PATT_MIN && bad * 100 <= good;
}

static size_t on_body(char *ptr, size_t size, size_t nmemb, void *user) {
  GByteArray *b = user;
  if (b->len + size * nmemb > PATT_MAX) { return 0; }
  g_byte_array_append(b, (const guint8 *)ptr, (guint)(size * nmemb));
  return size * nmemb;
}

static gpointer fetch(gpointer data) {
  char *path = data;
  const char *env = g_getenv("SKIM_PATT3CH_URL");
  const char *url = env && *env ? env : PATT_URL;
  GByteArray *b = g_byte_array_new();
  CURL *h = curl_easy_init();
  long code = 0;
  CURLcode rc = CURLE_FAILED_INIT;
  if (h) {
    char *ca = skim_scp_env_ca_path();
    char ua[96];
    g_snprintf(ua, sizeof ua, "ionospotter/%s (+https://ok1hra.github.io/ionospotter)", SKIMMER_VERSION);
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_USERAGENT, ua);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT, 120L);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, b);
    if (ca) { curl_easy_setopt(h, CURLOPT_CAINFO, ca); }
    rc = curl_easy_perform(h);
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(h);
    g_free(ca);
  }
  if (rc != CURLE_OK || code != 200) {
    g_message("patt3ch.lst: not fetched (%s, HTTP %ld) — the old one kept", curl_easy_strerror(rc), code);
  } else if (!skim_hd_patt3ch_looks_right((const char *)b->data, b->len)) {
    g_message("patt3ch.lst: the download does not look like the RBN's call patterns — the old one kept");
  } else {
    GError *e = NULL;
    if (!g_file_set_contents(path, (const char *)b->data, (gssize)b->len, &e) ||
        !skim_gated_load_patterns(path, &e)) {
      g_message("patt3ch.lst: %s", e->message);
      g_clear_error(&e);
    } else {
      g_message("patt3ch.lst: the RBN's call patterns fetched, %u", skim_gated_patterns());
    }
  }
  g_byte_array_unref(b);
  g_free(path);
  g_atomic_int_set(&fetching, 0);
  return NULL;
}

void skim_hd_patt3ch_start(const char *dir) {
  static char *path;
  static gint64 next;
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  if (!path) {
    if (!dir) { return; }
    g_mkdir_with_parents(dir, 0755);
    path = g_build_filename(dir, "patt3ch.lst", NULL);
    GError *e = NULL;
    if (g_file_test(path, G_FILE_TEST_EXISTS)) {
      if (skim_gated_load_patterns(path, &e)) {
        g_message("patt3ch.lst: %u call patterns for the Gated Rule", skim_gated_patterns());
      } else {
        g_message("patt3ch.lst: %s", e->message);
        g_clear_error(&e);
      }
    }
  }
  if (now < next || g_atomic_int_get(&fetching)) { return; }
  next = now + 6 * 3600;                         /* looked at again in 6 h (the caller's tick) */
  GStatBuf sb;
  if (g_stat(path, &sb) == 0 && now - sb.st_mtime <= PATT_AGE_S) { return; }
  g_atomic_int_set(&fetching, 1);
  g_thread_unref(g_thread_new("skim-patt3ch", fetch, g_strdup(path)));
}
