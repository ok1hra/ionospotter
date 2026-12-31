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
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include "uplink_proto.h"

G_BEGIN_DECLS

#define SKIM_UPLINK_KEEP_S   (2 * 3600)
#define SKIM_UPLINK_KEEP_N   20000

typedef struct {
  const char *url;          /* wss://host/up (ws:// for a test)              */
  /* the same Panorama's address of before, NULL = none: tried when url does
   * not answer — each time anew, so it stops by itself once url does */
  const char *url_was;
  const char *call;         /* [feed] call — required                        */
  const char *locator;      /* 4 characters travel                           */
  const char *version;      /* SKIMMER_VERSION                               */
  const char *build;        /* SKIMMER_BUILD ("" = a release)                */
  const char *key_path;     /* <state>/uplink.key                            */
  const char *name;         /* free text the server may show (≤ 40)          */
  gboolean    waterfall;    /* shares its waterfall through the server       */
  gboolean    time;         /* a band decodes the long-wave time signals     */
  guint       retry_s;      /* 0 = 5 s (the gate: shorter)                   */
  /* the waterfall through the server (docs/SERVER.md): this station's own
   * page on 127.0.0.1:web_port, asked with the viewer's address in
   * X-Forwarded-For and relay_key in X-Sk-Relay (web.c: a visitor from
   * outside that needs no sign-in) */
  guint16     web_port;
  const char *relay_key;
  guint       kbps;         /* the waterfall's bytes to the server; 0 = no cap */
  /* [access] users / per_ip (0 = no limit): told to the server in the hello,
   * which caps this station's viewers by them; here the seats (web.c) do —
   * the relay keeps no count of its own */
  guint       users, per_ip;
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
/* … that message (owned): what the page shows before anything is shared. */
char *skim_uplink_state_json(const char *const *on);
/* What each band is set to receive, a skim_up_band_json() each
 * (NULL-terminated): sent once connected and when it changed. */
void skim_uplink_bands(SkimUplink *u, const char *const *msgs);

/* What the server may ask of this station's page (the relay's whitelist):
 * GET of the page, its files and its public data, the waterfall's socket —
 * never a POST, Settings, the log, Fast RX, the database. path with its
 * query. */
gboolean skim_uplink_relay_allowed(const char *method, const char *path, gboolean ws);

/* url = the address in use; "was":true with it when that is url_was.
 * {"on":true,"url":…,"state":"connected|connecting|refused|retrying",
 *  "why":…|null,"since":unix,"sent":N,"acked":N,"queued":N,"dropped":N,
 *  "fingerprint":"…","server":…|null,"relay":{"viewers":N,"http":N,"dropped":N}?} */
char *skim_uplink_status_json(SkimUplink *u);

G_END_DECLS
