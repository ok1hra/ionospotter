/* uplink.h — this IonoSpotter's spots to an IonoSpotter Server ([server] in
 * headless.ini; docs/SERVER.md).
 *
 * One WebSocket, opened from here (no public address needed), on the
 * module's own thread: the server's challenge signed with the
 * installation's key, then every spot handed in, numbered; what the server
 * has not acknowledged is sent again after a reconnect (2 h or 20 000 spots
 * kept). A dropped socket is tried again 5 s → 60 s; a refusal waits a
 * minute ("full") or an hour, its reason in the status.
 *
 * Threading: skim_uplink_spot / _state / _status_json from any thread;
 * new/free from one.
 *
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include "uplink_proto.h"

G_BEGIN_DECLS

#define SKIM_UPLINK_KEEP_S   (2 * 3600)
#define SKIM_UPLINK_KEEP_N   20000

typedef struct {
  const char *url;          /* wss://host/up (ws:// for a test)              */
  const char *call;         /* [feed] call — required                        */
  const char *locator;      /* 4 characters travel                           */
  const char *version;      /* SKIMMER_VERSION                               */
  const char *build;        /* SKIMMER_BUILD ("" = a release)                */
  const char *key_path;     /* <state>/uplink.key                            */
  const char *name;         /* free text the server may show (≤ 40)          */
  gboolean    waterfall;    /* shares its waterfall (phase 5)                */
  guint       retry_s;      /* 0 = 5 s (the gate: shorter)                   */
} SkimUplinkConfig;

typedef struct _SkimUplink SkimUplink;

/* NULL with error when the key cannot be read or made, or the URL is not
 * ws:// / wss://. */
SkimUplink *skim_uplink_new(const SkimUplinkConfig *cfg, GError **error);
void        skim_uplink_free(SkimUplink *u);

/* A spot (s and ts are set here; ts kept when given). */
void skim_uplink_spot(SkimUplink *u, const SkimUpSpot *s);

/* What decodes now, "band:MODE" items (NULL-terminated): sent at once when
 * it changed, else every minute. */
void skim_uplink_state(SkimUplink *u, const char *const *on);

/* {"on":true,"url":…,"state":"connected|connecting|refused|retrying",
 *  "why":…|null,"since":unix,"sent":N,"acked":N,"queued":N,"dropped":N,
 *  "fingerprint":"…","server":…|null} */
char *skim_uplink_status_json(SkimUplink *u);

G_END_DECLS
