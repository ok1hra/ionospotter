/* rbn_calls.h — the air's dictionary kept from the RBN's telnet feed (Dan,
 * 2026-12-12: "cesta (b)"): the learned extractor's kn, ke1, ke2, kedge
 * (src/engine/known_calls.h) want the calls the RBN spotted on CW in the 30
 * days before; IonoSpotter reads the RBN's feed (telnet.reversebeacon.net
 * port 7000, logged in under [feed] call — as the clock's measurement and
 * [datalog] rbn do) for as long as it runs and counts each call's CW spots
 * a UTC day. Only read: nothing goes to the RBN but the login.
 *
 * Its own skimmer's spots are left out (a spotter "CALL-#" of [feed] call:
 * what it spotted itself must not vouch for itself). A day is a file
 * <dir>/YYYYMMDD.tsv ("# seconds S" listened, then "CALL<TAB>N"), today's
 * written every 10 minutes and at the end, 31 days kept. [decode] rbn_calls
 * (default on) with the learned extractor; under 7 days listened in the 30
 * before, the learned extractor decides without the dictionary.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

#include "engine/known_calls.h"

G_BEGIN_DECLS

typedef struct _SkimHdRbnCalls SkimHdRbnCalls;

/* Loads dir's days, makes them skim_known_global() and starts reading
 * host:port (NULL = the RBN's) under `call`. NULL + error without a call. */
SkimHdRbnCalls *skim_hd_rbn_calls_start(const char *dir, const char *hostport, const char *call,
                                        GError **error);
/* Stops reading, writes today, and takes the dictionary away. */
void            skim_hd_rbn_calls_stop(SkimHdRbnCalls *r);

/* "DX de SPOTTER-#: 14025.1 OK1ABC CW …" → the spotter (without -#, -2-#),
 * the call (upper case); FALSE for another mode or no spot. */
gboolean        skim_hd_rbn_calls_line(const char *line, char *spotter, gsize ss, char *call, gsize cs);

/* {"connected":b,"error":s|null,"today":spots today,"calls":calls today,
 *  "history_days":days listened in the 30 before today,"dir":s} */
char           *skim_hd_rbn_calls_json(SkimHdRbnCalls *r);

G_END_DECLS
