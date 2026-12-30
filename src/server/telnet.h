/* telnet.h — the IonoSpotter Server's telnet port: every spot of every
 * station, as the RBN gives them (Dan, 2026-12-08: not merged), each under
 * its station: "DX de OK1HRA-#:  7046.5  OK1MCK  CW  31 dB  25 WPM  CQ  1149Z"
 * — the station's feed's dialect (rbn_feed.c), the digital modes as
 * "FT8 -12 dB CQ|DE". A station heard not calling CQ never goes out (as on
 * the station itself).
 *
 * Limits as the station's feed (docs/WEB-SECURITY.md): 256 clients, 8 an
 * address, a call within 60 s, a line at most 512 bytes; a client that
 * cannot take a line is dropped. Commands after the login: bye / quit; the
 * rest is read and ignored.
 *
 * An update keeps the listener and the clients (handoff.h).
 *
 * Threading: the server's main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include "../headless/uplink_proto.h"

G_BEGIN_DECLS

typedef struct _SkimSrvTelnet SkimSrvTelnet;

/* addr NULL = every address. */
SkimSrvTelnet *skim_srv_telnet_new(const char *addr, guint16 port, const char *name, GError **error);
void           skim_srv_telnet_free(SkimSrvTelnet *t);

/* station's spot (checked). */
void skim_srv_telnet_spot(SkimSrvTelnet *t, const char *station, const SkimUpSpot *s);

/* The line as it goes out (owned) — the gate's. */
char *skim_srv_telnet_line(const char *station, const SkimUpSpot *s);

guint   skim_srv_telnet_clients(const SkimSrvTelnet *t);
/* Each client: what it logged in as ("" = at the prompt yet; no callsign's
 * check beyond its letters) and since when, unix s (the restart, for one kept
 * over it). */
void    skim_srv_telnet_here(const SkimSrvTelnet *t, void (*each)(const char *login, gint64 since, gpointer user),
                             gpointer user);
guint16 skim_srv_telnet_port(const SkimSrvTelnet *t);

G_END_DECLS
