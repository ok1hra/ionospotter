/* tls_cert.c — see tls_cert.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "tls_cert.h"
#include "helper_run.h"

#include <glib/gstdio.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <net/if.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* subjectAltName: this machine's names and every address it has now */
static char *alt_names(const char *host) {
  GString *s = g_string_new("subjectAltName=DNS:localhost,IP:127.0.0.1,IP:::1");
  gboolean name = host && host[0];
  for (const char *x = host; name && *x; x++) { name = g_ascii_isalnum(*x) || *x == '-' || *x == '.'; }
  if (name) {
    g_string_append_printf(s, ",DNS:%s", host);
    if (!strchr(host, '.')) { g_string_append_printf(s, ",DNS:%s.local", host); }
  }
  struct ifaddrs *ifa = NULL;
  if (getifaddrs(&ifa) == 0) {
    for (struct ifaddrs *i = ifa; i; i = i->ifa_next) {
      if (!i->ifa_addr || (i->ifa_flags & IFF_LOOPBACK)) { continue; }
      const int fam = i->ifa_addr->sa_family;
      if (fam != AF_INET && fam != AF_INET6) { continue; }
      char a[NI_MAXHOST];
      if (getnameinfo(i->ifa_addr, fam == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6), a,
                      sizeof(a), NULL, 0, NI_NUMERICHOST) != 0) { continue; }
      if (strchr(a, '%')) { continue; }                           /* link-local with a scope */
      char *ip = g_strdup_printf(",IP:%s", a);
      if (!strstr(s->str, ip)) { g_string_append(s, ip); }
      g_free(ip);
    }
    freeifaddrs(ifa);
  }
  return g_string_free(s, FALSE);
}

/* openssl makes the pair: EC P-256, ten years, CN this machine's name */
static gboolean make_pair(const char *cert, const char *key, GError **error) {
  const char *host = g_get_host_name();
  char *san = alt_names(host);
  gboolean name = host && host[0] && strlen(host) < 64;
  for (const char *x = host; name && *x; x++) { name = g_ascii_isalnum(*x) || *x == '-' || *x == '.'; }
  char *subj = g_strdup_printf("/O=IonoSpotter/CN=%s", name ? host : "ionospotter");
  char *tmp_c = g_strconcat(cert, ".new", NULL), *tmp_k = g_strconcat(key, ".new", NULL);
  const char *argv[] = { "openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                         "-nodes", "-days", "3650", "-subj", subj, "-addext", san,
                         "-keyout", tmp_k, "-out", tmp_c, NULL };
  char *err = NULL;
  int code = -1;
  const mode_t old = umask(077);                                  /* the key: this user's only */
  gboolean ok = skim_hd_spawn_run(argv, NULL, NULL, 30, NULL, NULL, &err, &code, error);
  umask(old);
  if (ok && code != 0) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "openssl: %s", err && err[0] ? err : "failed");
    ok = FALSE;
  }
  if (ok && (g_rename(tmp_k, key) != 0 || g_rename(tmp_c, cert) != 0)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "cannot write %s", cert);
    ok = FALSE;
  }
  g_unlink(tmp_c);
  g_unlink(tmp_k);
  g_free(err);
  g_free(tmp_c);
  g_free(tmp_k);
  g_free(subj);
  g_free(san);
  return ok;
}

/* the SHA-256 of the certificate's DER, as browsers show it */
static char *fingerprint(GTlsCertificate *c) {
  GByteArray *der = NULL;
  g_object_get(c, "certificate", &der, NULL);
  if (!der) { return g_strdup("?"); }
  char *hex = g_compute_checksum_for_data(G_CHECKSUM_SHA256, der->data, der->len);
  g_byte_array_unref(der);
  GString *s = g_string_new(NULL);
  for (gsize i = 0; hex[i] && hex[i + 1]; i += 2) {
    g_string_append_printf(s, "%s%c%c", i ? ":" : "", g_ascii_toupper(hex[i]), g_ascii_toupper(hex[i + 1]));
  }
  g_free(hex);
  return g_string_free(s, FALSE);
}

GTlsCertificate *skim_hd_tls_cert(const char *cert, const char *key, const char *dir, char **what,
                                  GError **error) {
  *what = NULL;
  if (!g_tls_backend_supports_tls(g_tls_backend_get_default())) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                "this system's GIO has no TLS (install glib-networking)");
    return NULL;
  }
  char *c = NULL, *k = NULL;
  gboolean own = cert && cert[0] && key && key[0];
  if (own) {
    c = g_strdup(cert);
    k = g_strdup(key);
  } else {
    char *d = g_build_filename(dir, "tls", NULL);
    g_mkdir_with_parents(d, 0700);
    c = g_build_filename(d, "cert.pem", NULL);
    k = g_build_filename(d, "key.pem", NULL);
    g_free(d);
    if ((!g_file_test(c, G_FILE_TEST_EXISTS) || !g_file_test(k, G_FILE_TEST_EXISTS)) && !make_pair(c, k, error)) {
      g_free(c);
      g_free(k);
      return NULL;
    }
  }
  GTlsCertificate *t = g_tls_certificate_new_from_files(c, k, error);
  if (t) {
    char *fp = fingerprint(t);
    *what = g_strdup_printf("%s %s, SHA-256 %s", own ? "the certificate" : "a self-signed certificate", c, fp);
    g_free(fp);
  }
  g_free(c);
  g_free(k);
  return t;
}
