/* clients.h — the IonoSpotter Server's stations: each call bound to the
 * public key of the installation that first spoke as it (TOFU), blocked or
 * not, and each session's last spot number (docs/SERVER.md).
 *
 * Kept in <state>/clients.tsv (call, key, first seen, blocked, and since
 * 2026-12-28 how it was last here: when, locator, version, name, and since
 * 2026-12-29 whether it ever spotted — a server of before reads the first
 * four) and <state>/sessions.tsv (call, session,
 * last s, when), written in place (a temporary file renamed) on each change
 * of a binding and every minute while stations are online.
 *
 * Threading: one thread (the server's main loop).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef enum {
  SKIM_SRV_KEY_OK,          /* known with this key, or bound now           */
  SKIM_SRV_KEY_OTHER,       /* the call is bound to another key            */
  SKIM_SRV_KEY_BLOCKED,
} SkimSrvKeyVerdict;

typedef struct _SkimSrvClients SkimSrvClients;

SkimSrvClients *skim_srv_clients_open(const char *state_dir, GError **error);
void            skim_srv_clients_free(SkimSrvClients *c);   /* sessions saved */

/* pk = base64 of the raw 32 B. A new call is bound to it. */
SkimSrvKeyVerdict skim_srv_clients_check(SkimSrvClients *c, const char *call, const char *pk);
/* Is call bound to a key already (no new binding)? */
gboolean skim_srv_clients_known(SkimSrvClients *c, const char *call);
/* call spotted: it stays. A call bound that never did, and was not here for
 * SKIM_SRV_IDLE_DAYS, is forgotten — a stranger's made-up calls do not hold
 * other people's for good, nor stand in the page's list. */
#define SKIM_SRV_IDLE_DAYS 7
void skim_srv_clients_spotted(SkimSrvClients *c, const char *call);
/* The manager: forget a call's key (the next hello binds anew) / block it. */
gboolean skim_srv_clients_release(SkimSrvClients *c, const char *call);
gboolean skim_srv_clients_block(SkimSrvClients *c, const char *call, gboolean blocked);

/* The station as it is here at unix t (the online ones each minute, and when
 * they come and go): what the page's list says once it is offline. */
void skim_srv_clients_seen(SkimSrvClients *c, const char *call, const char *loc, const char *version,
                           const char *name, gint64 t);
/* A time alone, for a call kept from before with none (spots.db's); no change
 * to one that has it. */
void skim_srv_clients_seen_seed(SkimSrvClients *c, const char *call, gint64 t);
/* [{"call","loc","name","version","last":unix}, …] — the stations not in
 * online (a set by the call) that were here after since, the last one first,
 * at most SKIM_SRV_OFFLINE_MAX; a blocked one and one that never spotted are
 * left out. */
#define SKIM_SRV_OFFLINE_MAX 200
char *skim_srv_clients_offline_json(SkimSrvClients *c, GHashTable *online, gint64 since);

/* A session's last spot number (0 = new) and its update. */
guint64 skim_srv_clients_session_last(SkimSrvClients *c, const char *call, const char *sess);
void    skim_srv_clients_session_set(SkimSrvClients *c, const char *call, const char *sess, guint64 s);
void    skim_srv_clients_save(SkimSrvClients *c);    /* sessions and last here, when changed */

/* [{"call":…,"fingerprint":…,"first":unix,"blocked":bool}, …] */
char *skim_srv_clients_json(SkimSrvClients *c);

G_END_DECLS
