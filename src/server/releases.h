/* releases.h — is an IonoSpotter version a signed release? (docs/SERVER.md
 * "What only signed binaries can and cannot mean").
 *
 * The release's .minisig is fetched (the URL template's {v} = the version)
 * and its trusted comment checked against the release keys
 * (skim_minisign_verify_comment): it must be signed and name
 * "ionospotter-<v>-x86_64.AppImage". A yes is kept for good
 * (<state>/releases.txt), a no for 10 min, a failed fetch for 1 min.
 *
 * Threading: new/check/free on the main loop; the fetch runs on a thread
 * of its own, the answer comes back on the loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_SRV_RELEASE_URL \
  "https://github.com/ok1hra/ionospotter/releases/download/v{v}/ionospotter-{v}-x86_64.AppImage.minisig"

typedef enum { SKIM_SRV_REL_YES, SKIM_SRV_REL_NO, SKIM_SRV_REL_UNKNOWN } SkimSrvRelVerdict;

typedef struct _SkimSrvReleases SkimSrvReleases;
typedef void (*SkimSrvRelCb)(SkimSrvRelVerdict v, const char *why, gpointer user);

/* url = NULL → SKIM_SRV_RELEASE_URL; keys = minisign public keys (base64,
 * NULL-terminated; NULL → release_keys.h). */
SkimSrvReleases *skim_srv_releases_new(const char *state_dir, const char *url,
                                       const char *const *keys);
void             skim_srv_releases_free(SkimSrvReleases *r);

/* cb on the loop (at once when the answer is kept): user is passed back
 * as it is — hand an id, not a pointer that may be gone by then. */
void skim_srv_releases_check(SkimSrvReleases *r, const char *version, SkimSrvRelCb cb,
                             gpointer user);

/* Is the answer for version here (no fetch)? */
gboolean skim_srv_releases_knows(SkimSrvReleases *r, const char *version);

G_END_DECLS
