/* igate.h — what IonoSpotter hears, forwarded to APRS-IS and SondeHub (an
 * opt-in igate, off by default; Dan, 2026-12-23: "udělej port přijímače
 * 0.6.1 a pak igate, lokátor 4 znaky", after NT7S's offer of "opt-in APRS-IS
 * or SondeHub forwarding for OHFD schemas (ohf-igate style)").
 *
 * What goes where — open-hf-2800 v0.6.1-beta.3's ohf-igate (native/crates/
 * ohf-igate, MIT; aprs.rs, sondehub.rs, model.rs, fanout.rs), ported:
 *   - an OHFD frame (OHFD30/60/120, Deep-SNR beacons) to APRS-IS by its
 *     schema — 0 a beacon (a position from its grid, else a status), 1 a
 *     balloon (8-character grid, altitude, °C, V, kt; never a fix the
 *     balloon says is not live), 2 a weather station, 3 APRS telemetry T#,
 *     4 a short text, 5 an extended call, 6 a precise position with course
 *     and speed; 7 (opaque bits) never;
 *   - an OHF burst's DGRAM on stream 11 (APRS): its payload is a TNC2
 *     information field, re-pathed under our call — only a recognised data
 *     type, never a third-party (`}`) frame nor Mic-E (its position lives in
 *     the AX.25 destination the relay replaces);
 *   - a schema 1 balloon to SondeHub Amateur (api.v2.sondehub.org/amateur/
 *     telemetry, a JSON array PUT) — the uploader's position the centre of
 *     the station's 4-character square (Dan), never the locator whole;
 *   - JS8's @APRSIS GRID and @APRSIS CMD (WIFILT's js8-aprs-gate.js rules).
 * A receive-only RF → IS igate: path qAO,<our call>, tocall APOHF1 (OHF) /
 * APJ8CL (JS8); a source APRS-IS would drop (more than 9 characters,
 * anything but A–Z, 0–9, '-': a portable /P call) is skipped, not sent.
 *
 * The parts below are pure (the gate `igate` checks them against upstream's
 * own tests); the client is its own threads: APRS-IS one TCP connection
 * kept open (login, "# logresp … verified", the server's keepalives read,
 * 90 s silent = gone, tried again after 30 s, an unverified login after
 * 120 s), SondeHub one PUT a frame (libsoup; 4xx dropped, else tried again
 * up to 5 times). A frame once a sink in 120 s (call, schema, seq, band).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>
#include <stdlib.h>
#include <string.h>

G_BEGIN_DECLS

#define SKIM_IGATE_APRS_HOST   "rotate.aprs2.net"
#define SKIM_IGATE_APRS_PORT   14580
#define SKIM_IGATE_SONDEHUB    "https://api.v2.sondehub.org/amateur/telemetry"
#define SKIM_IGATE_TOCALL_OHF  "APOHF1"
#define SKIM_IGATE_TOCALL_JS8  "APJ8CL"
#define SKIM_IGATE_DEDUP_S     120
#define SKIM_IGATE_JS8_DEDUP_S 600    /* WIFILT's js8-aprs-gate.js: 10 minutes … */
#define SKIM_IGATE_JS8_PER_HOUR 30    /* … and 30 an hour                         */

/* An OHFD frame as ionospotter-ohfd's D line gives it (ohf.c). */
typedef struct {
  const char *mode;        /* OHFD30 / OHFD60 / OHFD120                       */
  double      rf_hz;       /* the frame's RF (dial + tone 0); < 100 kHz = none */
  double      snr_db;      /* in 2500 Hz                                       */
  double      drift;       /* Hz/min                                           */
  const char *call;        /* the full call: suffix and -SSID                  */
  const char *grid;        /* "" / NULL = no fix                               */
  gboolean    has_pwr;
  int         pwr_dbm;
  guint       seq, schema;
  const char *payload;     /* ohfd_payload_json's object (upstream's keys)     */
} SkimIgateOhfd;

/* ---- the pure parts ------------------------------------------------------------- */

/* A 4-, 6- or 8-character locator's centre; FALSE if malformed. */
gboolean skim_igate_grid_ll(const char *grid, double *lat, double *lon);
/* APRS's DDMM.mmN / DDDMM.mmE (6000 a degree, 60.00 carried). */
void     skim_igate_latlon(double lat, double lon, char la[10], char lo[11]);
/* The calls (inline: config.c checks [aprsis] call with them, and config.c
 * goes into many a gate that has no igate). */
/* The APRS-IS passcode of a call (aprsc's hash; the SSID left out). */
/* A call safe for SondeHub (upper case, SSID 0–15, 0 dropped; a valid amateur
 * call ≤ 15 characters) / … and for an APRS-IS source or path (≤ 9, A–Z 0–9 -).
 * Same base call (the SSID left out)? */
static inline guint skim_igate_passcode(const char *call) {
  char base[32] = "";
  if (call) {
    while (g_ascii_isspace(*call)) { call++; }
    gsize k = 0;
    for (; call[k] && call[k] != '-' && k + 1 < sizeof base; k++) { base[k] = g_ascii_toupper(call[k]); }
    base[k] = 0;
    while (k && g_ascii_isspace(base[k - 1])) { base[--k] = 0; }
  }
  guint hash = 0x73e2;
  for (gsize i = 0; base[i]; i += 2) {
    hash ^= (guint)(guchar)base[i] << 8;
    if (base[i + 1]) { hash ^= (guchar)base[i + 1]; }
  }
  return hash & 0x7fff;
}


/* pskreporter.rs extract_base_call: (full normalised, base) */
static inline gboolean skim_igate_base_call_(const char *raw, char *full, gsize nf, char *base, gsize nb) {
  if (!raw) { return FALSE; }
  char *s = g_ascii_strup(raw, -1);
  g_strstrip(s);
  gboolean ok = *s && *s != '#';
  char *dash = ok ? strrchr(s, '-') : NULL;
  if (ok && dash) {
    *dash = 0;
    const char *ss = dash + 1;
    ok = *s && *ss && strlen(ss) <= 3;
    for (const char *p = ss; ok && *p; p++) { ok = g_ascii_isdigit(*p); }
    const guint ssid = ok ? (guint)g_ascii_strtoull(ss, NULL, 10) : 99;
    ok = ok && ssid <= 15;
    if (ok) {
      if (ssid) { g_snprintf(full, nf, "%s-%u", s, ssid); } else { g_strlcpy(full, s, nf); }
      g_strlcpy(base, s, nb);
    }
  } else if (ok) {
    g_strlcpy(full, s, nf);
    g_strlcpy(base, s, nb);
  }
  g_free(s);
  return ok;
}

/* pskreporter.rs is_valid_callsign */
static inline gboolean skim_igate_valid_base_(const char *b) {
  const gsize n = strlen(b);
  if (n < 3 || n > 11 || !g_ascii_strcasecmp(b, "N0CALL")) { return FALSE; }
  if (b[0] == '/' || b[n - 1] == '/' || strstr(b, "//")) { return FALSE; }
  gboolean al = FALSE, dg = FALSE;
  for (const char *p = b; *p; p++) {
    if (*p >= 'A' && *p <= 'Z') { al = TRUE; }
    else if (*p >= '0' && *p <= '9') { dg = TRUE; }
    else if (*p != '/') { return FALSE; }
  }
  return al && dg;
}

static inline gboolean skim_igate_clean_call(const char *raw, char *out, gsize n) {
  char full[64], base[64];
  if (!skim_igate_base_call_(raw, full, sizeof full, base, sizeof base) || !skim_igate_valid_base_(base) || strlen(full) > 15) {
    return FALSE;
  }
  for (const char *p = full; *p; p++) {
    if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '/')) { return FALSE; }
  }
  g_strlcpy(out, full, n);
  return TRUE;
}

static inline gboolean skim_igate_aprs_call(const char *raw, char *out, gsize n) {
  char full[32];
  if (!skim_igate_clean_call(raw, full, sizeof full) || strlen(full) > 9) { return FALSE; }
  for (const char *p = full; *p; p++) {
    if (!g_ascii_isalnum(*p) && *p != '-') { return FALSE; }
  }
  g_strlcpy(out, full, n);
  return TRUE;
}

static inline gboolean skim_igate_same_base(const char *a, const char *b) {
  char fa[64], ba[64], fb[64], bb[64];
  return skim_igate_base_call_(a, fa, sizeof fa, ba, sizeof ba) && skim_igate_base_call_(b, fb, sizeof fb, bb, sizeof bb) && !strcmp(ba, bb);
}


/* Printable ASCII only, at most max characters (newly allocated). */
char    *skim_igate_sanitize(const char *s, gsize max);

/* The login line, CRLF at its end. */
char    *skim_igate_login(const char *call, const char *pass, const char *version);
/* An OHFD frame as an APRS-IS line (no CRLF; NULL = not for APRS-IS). */
char    *skim_igate_ohfd_aprs(const SkimIgateOhfd *ev, const char *igate_call);
/* A stream-11 DGRAM's payload re-pathed (NULL = refused). */
char    *skim_igate_tnc2(const char *src, const guint8 *info, gsize n, const char *igate_call);
/* A schema-1 frame as SondeHub's array of one (NULL = not for SondeHub):
 * received / frame_start unix s (frame_start ≤ 0 = received). */
char    *skim_igate_sondehub(const SkimIgateOhfd *ev, const char *uploader, const char *grid4,
                             const char *version, gint64 received, gint64 frame_start);
/* JS8 (WIFILT's js8-aprs-gate.js): a GRID's position or a CMD's ":ADDRESSEE:text"
 * under our call (NULL = refused; *why the reason when not NULL). */
char    *skim_igate_js8_grid(const char *from, const char *grid, double freq_hz, double snr_db,
                             const char *igate_call);
char    *skim_igate_js8_cmd(const char *from, const char *text, const char *igate_call, const char **why);

/* ---- the client ------------------------------------------------------------------ */

typedef struct _SkimHdIgate SkimHdIgate;

typedef struct {
  gboolean    aprs;          /* APRS-IS on                                       */
  const char *call;          /* the login and the path's call (-10 by custom)    */
  const char *passcode;      /* checked against call before the start            */
  const char *server;        /* host[:port]; NULL = rotate.aprs2.net:14580       */
  gboolean    sondehub;      /* SondeHub on                                      */
  const char *sondehub_url;  /* NULL = SKIM_IGATE_SONDEHUB                       */
  const char *uploader;      /* SondeHub's uploader_callsign ([feed] call)       */
  const char *grid4;         /* its position: the square's centre                */
  const char *version;       /* "IonoSpotter 0.18.3"                             */
  guint       retry_s;       /* 0 = 30 s to the next APRS-IS login, 15 s to
                              * SondeHub's first retry (the gate: less)          */
} SkimHdIgateConfig;

SkimHdIgate *skim_hd_igate_new(const SkimHdIgateConfig *c);
void         skim_hd_igate_free(SkimHdIgate *g);
/* From any thread: queued, never blocks. band = the receiver's band name;
 * sinks = where it may go ([feed] aprsis / sondehub take the mode). */
#define SKIM_IGATE_TO_APRS     1u
#define SKIM_IGATE_TO_SONDEHUB 2u
void         skim_hd_igate_ohfd(SkimHdIgate *g, const SkimIgateOhfd *ev, const char *band, gint64 frame_start,
                                guint sinks);
void         skim_hd_igate_tnc2(SkimHdIgate *g, const char *src, const guint8 *info, gsize n);
void         skim_hd_igate_js8_grid(SkimHdIgate *g, const char *from, const char *grid, double freq_hz,
                                    double snr_db);
void         skim_hd_igate_js8_cmd(SkimHdIgate *g, const char *from, const char *text);
/* status.json "aprsis" / "sondehub" objects ("null" when off); the manager's
 * carry the server and the last error's words. */
char        *skim_hd_igate_aprs_json(SkimHdIgate *g, gboolean manager);
char        *skim_hd_igate_sondehub_json(SkimHdIgate *g, gboolean manager);

G_END_DECLS
