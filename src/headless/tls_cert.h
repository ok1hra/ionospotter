/* tls_cert.h — the web page's TLS certificate ([status] https_port).
 *
 * Dan, 2026-12-08: the page over https as well, so that a browser on the
 * LAN gets a secure context (Fast RX's AudioWorklet) without a proxy. The
 * manager's own PEM pair ([status] https_cert, https_key — a Let's Encrypt
 * one, say), else a self-signed one made once with openssl (EC P-256, ten
 * years, this machine's name and addresses as subjectAltName) and kept in
 * <dir>/tls/{cert,key}.pem — the browser warns once and remembers.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* The certificate to serve, or NULL with the reason (no TLS in GIO, no
 * openssl, an unreadable file). *what: a line for the log — which file and
 * its SHA-256 fingerprint. */
GTlsCertificate *skim_hd_tls_cert(const char *cert, const char *key, const char *dir, char **what,
                                  GError **error);

G_END_DECLS
