/* clients.h — the IonoSpotter Server's stations: each call bound to the
 * public key of the installation that first spoke as it (TOFU), blocked or
 * not, and each session's last spot number (docs/SERVER.md).
 *
 * Kept in <state>/clients.tsv (call, key, first seen, blocked) and
 * <state>/sessions.tsv (call, session, last s, when), written in place
 * (a temporary file renamed) on each change of a binding and every minute
 * for the sessions.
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
/* The manager: forget a call's key (the next hello binds anew) / block it. */
gboolean skim_srv_clients_release(SkimSrvClients *c, const char *call);
gboolean skim_srv_clients_block(SkimSrvClients *c, const char *call, gboolean blocked);

/* A session's last spot number (0 = new) and its update. */
guint64 skim_srv_clients_session_last(SkimSrvClients *c, const char *call, const char *sess);
void    skim_srv_clients_session_set(SkimSrvClients *c, const char *call, const char *sess, guint64 s);
void    skim_srv_clients_save(SkimSrvClients *c);    /* sessions, when changed */

/* [{"call":…,"fingerprint":…,"first":unix,"blocked":bool}, …] */
char *skim_srv_clients_json(SkimSrvClients *c);

G_END_DECLS
