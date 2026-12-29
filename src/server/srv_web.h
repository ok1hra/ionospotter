/* srv_web.h — the IonoSpotter Server's page: its static files (built in,
 * GResource /ionospotter/server — web-server/ beside the station's own
 * dxc.js, map.js and the rest), the security headers on every answer, and
 * the visitors' log.
 *
 * Visitors sign in with nothing (Dan, 2026-12-08); each is logged instead:
 * <state>/access-YYYYMMDD.tsv (UTC), a line a page, file or socket, an
 * /api/… answer once an address and path in 10 min — time, address,
 * method, path, status, browser (cut, tabs out); kept keep_days (30). The
 * manager reads them; the page shows no address.
 *
 * Threading: the server's main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <libsoup/soup.h>

G_BEGIN_DECLS

typedef struct _SkimSrvWeb SkimSrvWeb;

SkimSrvWeb *skim_srv_web_new(SoupServer *srv, const char *state_dir, guint keep_days);
void        skim_srv_web_free(SkimSrvWeb *w);

/* The headers every answer carries (CSP, frames, sniffing, referrer). */
void skim_srv_web_harden(SoupServerMessage *msg);
/* … of a station's page (relay.c): this server's own page may frame it, no
 * other site's. */
void skim_srv_web_harden_rx(SoupServerMessage *msg);

/* A JSON / text answer, hardened, logged. */
void skim_srv_web_reply(SkimSrvWeb *w, SoupServerMessage *msg, const char *path, guint code,
                        const char *type, char *body /* taken */);

/* One line in the visitors' log (a socket, by its owner). */
void skim_srv_web_log(SkimSrvWeb *w, SoupServerMessage *msg, const char *path, guint code);

/* 200 with a body that is kept and shared (no copy a request). */
void skim_srv_web_reply_bytes(SkimSrvWeb *w, SoupServerMessage *msg, const char *path, const char *type, GBytes *body);

G_END_DECLS
