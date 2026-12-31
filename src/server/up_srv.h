/* up_srv.h — the server's end of the uplink (/up; docs/SERVER.md "The
 * uplink protocol"): challenge, hello (signature → release → the call's
 * key, in that order: an unsigned build never binds a call), the spots read
 * and checked, acknowledged once a second; a station's minute state.
 *
 * Every spot is checked before it is handed on (skim_srv_spot_check): a
 * valid call, an amateur band, a mode of the list, its time within the
 * client's 2 h, numbers in range; at most spots_per_min a station (over 5×
 * that in a minute closes it). A browser cannot open /up (an Origin header
 * is refused), an address at most 4 sockets.
 *
 * Threading: the server's main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include "../headless/uplink_proto.h"
#include "clients.h"
#include "releases.h"

#include <libsoup/soup.h>

G_BEGIN_DECLS

typedef struct {
  const char *call;          /* the station                                  */
  const char *loc;           /* ≤ 4 characters                               */
  const char *name;
  const char *version;
  gboolean    wf;
} SkimSrvStation;

typedef void (*SkimSrvSpotCb)(const SkimSrvStation *st, const SkimUpSpot *s, const char *band,
                              gpointer user);
typedef void (*SkimSrvOnlineCb)(const SkimSrvStation *st, gboolean online, gpointer user);
/* A relay message from a station that shares its waterfall (binary, the
 * frame as uplink_proto.h has it). */
typedef void (*SkimSrvRelayCb)(const char *call, GBytes *frame, gpointer user);
/* A station's state: what it decodes now ("20m:CW", NULL-terminated). */
typedef void (*SkimSrvStateCb)(const SkimSrvStation *st, const char *const *on, gpointer user);

typedef struct {
  const char *const *hosts;  /* [server] host: the names the clients sign     */
  const char *name;          /* shown to the clients                          */
  gboolean    allow_dev;     /* [clients] allow_dev: builds with a suffix too */
  guint       max_stations;  /* 0 = 500                                       */
  guint       spots_per_min; /* 0 = 600                                       */
  SkimSrvClients  *clients;
  SkimSrvReleases *releases; /* NULL = every version taken (allow_dev only)   */
  SkimSrvSpotCb    spot_cb;
  SkimSrvOnlineCb  online_cb;
  SkimSrvStateCb   state_cb;
  SkimSrvRelayCb   relay_cb;
  gpointer         user;
} SkimSrvUpConfig;

typedef struct _SkimSrvUp SkimSrvUp;

SkimSrvUp *skim_srv_up_new(SoupServer *srv, const SkimSrvUpConfig *cfg);
void       skim_srv_up_free(SkimSrvUp *u);

/* [{"call","loc","name","version","wf","stats","time","since","spots","dropped",
 *   "on":["20m:CW",…],"spots30":N?}, …] — the stations online now;
 * spots30 from counts (station → N) when given. */
char *skim_srv_up_json(SkimSrvUp *u, GHashTable *counts);
/* The stations not online now that were here after since (unix s), as
 * skim_srv_clients_offline_json gives them. */
char *skim_srv_up_offline_json(SkimSrvUp *u, gint64 since);
/* {"ok":true,"call","bands":[{"band","lo","hi" (Hz),"in":1|2|3,"modes","ext"},…]} —
 * how call's bands are set, as it said (SkimUpBand); "bands":null, a band
 * without "ext" = a station of before that says none. NULL = not online. */
char *skim_srv_up_bands_json(SkimSrvUp *u, const char *call);

/* A relay message to a station online that shares its waterfall; FALSE =
 * none such. */
gboolean skim_srv_up_relay_send(SkimSrvUp *u, const char *call, GBytes *frame);
/* The manager: drop call's connection now (why to it). FALSE = not online. */
gboolean skim_srv_up_kick(SkimSrvUp *u, const char *call, const char *why, const char *text);

/* Is call online, sharing its waterfall? */
gboolean skim_srv_up_shares(SkimSrvUp *u, const char *call);
/* How many of its visitors call takes at once and from one address — the
 * numbers its hello brought ([access] users, per_ip: from its measured
 * upload; 0 = no limit). FALSE = not online, or a station of before that
 * sends none (it caps its relay itself). */
gboolean skim_srv_up_caps(SkimSrvUp *u, const char *call, guint *users, guint *per_ip);

/* The spot's band ("20m") into band; FALSE = refused, why says it. */
gboolean skim_srv_spot_check(const SkimUpSpot *s, gint64 now, char *band, gsize bandsz,
                             const char **why);

/* The address a request came from: the peer, or (the peer being this
 * machine — apache) X-Forwarded-For's last entry. */
char *skim_srv_remote(SoupServerMessage *msg);

G_END_DECLS
