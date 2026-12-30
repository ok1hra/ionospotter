/* visits.h — who watches the Panorama's page (docs/SERVER.md "Visitors"): a
 * visitor signs in with a callsign before the page gets any data, as on a
 * station's own page (Dan, 2026-12-29; until then nobody signed in). The call's
 * check, the cookie's token and the log are the station's (headless/visitors.h):
 * <state>/visitors.tsv — start, end, seconds, call, address, whose waterfall it
 * watched for 10 s or more ("wf:OK1HRA=35") — and visitors-failed.tsv, the
 * refused sign-ins.
 *
 * Before the sign-in the page, its files and a station's files go out, /api/…
 * and a station's data are 401 {"error":"login"}, its page leads to the sign-in,
 * its socket is closed with "login". No sign-in from the manager's address (a
 * direct connection from [admin] from: the SSH tunnel). [visitors] login = false:
 * no SkimSrvVisits at all — every function here takes NULL and lets all in.
 *
 * The address logged is the client's (skim_srv_remote: what apache on this
 * machine says it is). The cookie "skpv": HttpOnly, SameSite=Strict, Secure
 * behind https, 30 days; its own name, for a station on the same host (cookies
 * know no port) signs its visitors in as "skv".
 *
 * Limits: a sign-in 10 a minute an address (limit.h: an IPv6 /64 is one), 300
 * in all; what visitors.h holds of open visits and refusals.
 *
 * Threading: the server's main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include "../headless/visitors.h"

#include <libsoup/soup.h>

G_BEGIN_DECLS

#define SKIM_SRV_VISIT_COOKIE "skpv"
#define SKIM_SRV_VISIT_BODY   256        /* a sign-in's form, bytes            */

typedef struct _SkimSrvVisits SkimSrvVisits;
typedef struct _SkimSrvWeb SkimSrvWeb;

SkimSrvVisits *skim_srv_visits_new(const char *state_dir, GError **error);
/* Ends the open visits (logged). After the relay: its sockets are in them. */
void           skim_srv_visits_free(SkimSrvVisits *v);

/* Who signs in with nothing: is(msg) TRUE (admin.h skim_srv_admin_near). */
void skim_srv_visits_near(SkimSrvVisits *v, gboolean (*is)(SoupServerMessage *msg, gpointer user), gpointer user);

/* May this client have data? Its visit is opened, or kept open. */
gboolean skim_srv_visits_may(SkimSrvVisits *v, SoupServerMessage *msg);

/* /api/visitor: GET {"login","free","need","call"}; POST call=… signs in,
 * logout=1 signs out (from this server's own page only). */
void skim_srv_visits_api(SkimSrvVisits *v, SkimSrvWeb *web, SoupServerMessage *msg, const char *path);

/* The call a request came signed in with ("" = none). */
void skim_srv_visits_call(SkimSrvVisits *v, SoupServerMessage *msg, char call[SKIM_VIS_CALL_MAX + 1]);

/* The visit a request belongs to (owned), or NULL; then socket conn of it
 * watches station's waterfall — NULL = it ended. */
char *skim_srv_visits_token(SkimSrvVisits *v, SoupServerMessage *msg);
void  skim_srv_visits_watch(SkimSrvVisits *v, const char *token, gconstpointer conn, const char *station);

/* Who is on the page now (the call and since when, never the address): each
 * browser that asked within SKIM_SRV_HERE_S — a window out of sight asks once
 * a minute, the browser holds it back. Nobody without a sign-in. */
#define SKIM_SRV_HERE_S 90
void skim_srv_visits_here(SkimSrvVisits *v, void (*each)(const char *call, gint64 since, gpointer user), gpointer user);

/* For the manager: visitors.h skim_hd_visitors_json; {"off":true} without a
 * sign-in. */
char *skim_srv_visits_json(SkimSrvVisits *v);

G_END_DECLS
