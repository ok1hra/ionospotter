/* srv_web.h — the IonoSpotter Server's page: its static files (built in,
 * GResource /ionospotter/server — web-server/ beside the station's own
 * dxc.js, map.js and the rest), the security headers on every answer, and
 * the log of requests.
 *
 * <state>/access-YYYYMMDD.tsv (UTC), a line a page or socket, an /api/…
 * answer once an address, call and path in 10 min — time, address, method,
 * path, status, browser (cut, tabs out), the call signed in with (visits.h;
 * "-" none); kept keep_days (30). The manager reads them; the page shows no
 * address.
 *
 * Threading: the server's main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include "visits.h"

#include <libsoup/soup.h>

G_BEGIN_DECLS

SkimSrvWeb *skim_srv_web_new(SoupServer *srv, const char *state_dir, guint keep_days, SkimSrvVisits *visits);
void        skim_srv_web_free(SkimSrvWeb *w);

/* The headers every answer carries (CSP, frames, sniffing, referrer). */
void skim_srv_web_harden(SoupServerMessage *msg);
/* … of a station's page (relay.c): this server's own page may frame it, no
 * other site's. */
void skim_srv_web_harden_rx(SoupServerMessage *msg);

/* A JSON / text answer, hardened, logged. */
void skim_srv_web_reply(SkimSrvWeb *w, SoupServerMessage *msg, const char *path, guint code,
                        const char *type, char *body /* taken */);

/* One line in the log of requests (a socket, by its owner). */
void skim_srv_web_log(SkimSrvWeb *w, SoupServerMessage *msg, const char *path, guint code);

/* 200 with a body that is kept and shared (no copy a request). */
void skim_srv_web_reply_bytes(SkimSrvWeb *w, SoupServerMessage *msg, const char *path, const char *type, GBytes *body);

/* What a request carries: a cookie's value (owned) or NULL; a POST from this
 * server's own page (Origin's host = Host) — another site cannot make a
 * browser change anything; its form (x-www-form-urlencoded, ≤ max bytes) or
 * NULL. */
char       *skim_srv_web_cookie(SoupServerMessage *msg, const char *name);
gboolean    skim_srv_web_own_page(SoupServerMessage *msg);
GHashTable *skim_srv_web_form(SoupServerMessage *msg, goffset max);

/* Handler path (added already) takes no body longer than a sign-in's: 413
 * before it is read. */
void skim_srv_web_short_bodies(SoupServer *srv, const char *path);

G_END_DECLS
