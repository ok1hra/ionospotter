/* relay.h — the waterfall through the server (docs/SERVER.md "The
 * waterfall through the server"): /rx/<CALL>/… is that station's own page
 * as its visitors from outside see it, passed over the station's uplink —
 * the station needs no public address and no viewer's packet reaches it.
 *
 * A GET is one channel: the request goes to the station, its answer comes
 * back in pieces (20 s at most, 8 MB). The waterfall's socket
 * (/rx/<CALL>/ws/waterfall) is one channel both ways. The station checks
 * every request against its own whitelist again (uplink.c) and answers as
 * to a visitor from outside (web.c: through a proxy — never at home, never
 * a manager).
 *
 * The files of its page are kept here while it is online (ETag, 304), so its
 * upload carries them once; its packed answers go on as they are.
 *
 * Never to who may manage (skim_srv_relay_managers): a station's page is code
 * a stranger wrote, and on the manager's own origin — the SSH tunnel's — it
 * could do all the manager can.
 *
 * Limits here: GET only; a socket's Origin must be this server's own; an
 * address 64 requests waiting, a station asked 12 at once (the rest wait, at
 * most 256 and 30 s); a viewer that does not read is skipped, then let go;
 * the sockets by the station's own numbers —
 * [access] users at once, 2 × per_ip from one address, from its hello (its
 * measured upload; none from a station of before, which caps itself). Each
 * page and socket is in the visitors' log, a socket's time when it ends.
 *
 * Threading: the server's main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include "srv_web.h"
#include "up_srv.h"

G_BEGIN_DECLS

typedef struct _SkimSrvRelay SkimSrvRelay;

SkimSrvRelay *skim_srv_relay_new(SoupServer *srv, SkimSrvUp *up, SkimSrvWeb *web);
void          skim_srv_relay_free(SkimSrvRelay *r);

/* Who gets no station's page here: is(msg) TRUE = a request the manager's part
 * would take (admin.h skim_srv_admin_near). */
void skim_srv_relay_managers(SkimSrvRelay *r, gboolean (*is)(SoupServerMessage *msg, gpointer user), gpointer user);

/* From up_srv: a station's relay message / the station went. */
void skim_srv_relay_in(SkimSrvRelay *r, const char *call, GBytes *frame);
void skim_srv_relay_gone(SkimSrvRelay *r, const char *call);

/* A station came online sharing its waterfall (its socket's path is
 * served), or went (not any more). */
void skim_srv_relay_station(SkimSrvRelay *r, const char *call, gboolean shares);

/* Sockets open now through the server (all stations). */
guint skim_srv_relay_viewers(SkimSrvRelay *r);

G_END_DECLS
