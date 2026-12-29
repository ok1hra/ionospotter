/* admin.h — the IonoSpotter Server's manager (docs/SERVER.md "The
 * manager"): admin.html and the /api/admin answers.
 *
 * A manager = a DIRECT connection from an address of [admin] from (default
 * this machine only: an SSH tunnel to the listen port, `ssh -L
 * 8090:127.0.0.1:8090 server`, then http://127.0.0.1:8090/admin.html) AND
 * the manager's password. Never through apache (a request with proxy
 * headers is refused): the public origin also serves the stations' own
 * pages (/rx/CALL/, relay.c) — code a station wrote, which in a manager's
 * browser on that origin could otherwise call /api/admin with the
 * manager's cookie; the tunnel's origin (http://127.0.0.1:8090) is another
 * one. Then (manager.c, the station's: scrypt in
 * <state>/manager.pw, a setup code in the log until one is set,
 * `--set-password`, 5 wrong a minute an address, cookie skm — HttpOnly,
 * SameSite=Strict, Secure behind https). A POST must come from this
 * server's own page (Origin = Host). Answers no-store; nothing of it in the
 * public pages.
 *
 * What a manager does: the stations kept (call, key, first seen, blocked,
 * online) — release a call's key (its next connection binds anew), block
 * or unblock it (a block drops it at once), drop a station now; read the
 * visitors (visits.h: who signed in, from where, how long; the refused) and
 * the log of requests (a day's last lines); the server's state; change the
 * password; the updater's Check now / Install now / back to the previous
 * (POST /api/admin/update action=check|install|rollback — 2026-12-10, Dan:
 * the station's Settings → Updates buttons, here too); the note — a text
 * shown on the public page as a strip under its top bar while it is on
 * (POST /api/admin/note on=1|0 text=…, ≤ 1000 characters, kept in
 * <state>/note.ini; 2026-12-11, Dan: a station's planned outage and such).
 *
 * Threading: the server's main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include "clients.h"
#include "srv_web.h"
#include "up_srv.h"
#include "visits.h"

G_BEGIN_DECLS

typedef struct _SkimSrvAdmin SkimSrvAdmin;

/* The server's state for the manager (JSON object, owned). */
typedef char *(*SkimSrvAdminState)(gpointer user);
/* The updater asked to act (check | install | rollback): NULL = started or
 * done, else why not (owned). */
typedef char *(*SkimSrvAdminUpdate)(const char *action, gpointer user);

typedef struct {
  const char *state_dir;
  const char *const *from;     /* [admin] from: CIDRs; NULL = 127.0.0.1/32 ::1/128 */
  SkimSrvClients *clients;
  SkimSrvUp *up;
  SkimSrvWeb *web;
  SkimSrvVisits *visits;          /* NULL: nobody signs in */
  SkimSrvAdminState state_cb;
  SkimSrvAdminUpdate update_cb;   /* NULL: no updater (the buttons say so) */
  gpointer user;
} SkimSrvAdminConfig;

/* NULL with error: the manager's files cannot be read or made, or a CIDR
 * of from is wrong. */
SkimSrvAdmin *skim_srv_admin_new(SoupServer *srv, const SkimSrvAdminConfig *cfg, GError **error);
void          skim_srv_admin_free(SkimSrvAdmin *a);
/* The note while it is on (owned by the admin), else NULL — /api/stations
 * gives it to everyone. */
const char   *skim_srv_admin_note(SkimSrvAdmin *a);

/* Is this request one the manager's part would take: a direct connection from
 * [admin] from (admin: the SkimSrvAdmin)? Stations' pages are not served to it
 * (relay.h). */
gboolean skim_srv_admin_near(SoupServerMessage *msg, gpointer admin);

G_END_DECLS
