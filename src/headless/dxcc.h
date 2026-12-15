/* dxcc.h — a call's DXCC, as the web page's map finds it.
 *
 * The data is the map's own (web/map/, built into ionospotter as the
 * web GResource): DXCC_PREFIX_LABELS of map50.js (prefix → name) and
 * IP-rotator's prefix aliases (dxcc_prefix_aliases.js) — read once, on the
 * first lookup, so the server and the page name the same country for a call
 * (SkMap.locate in web/map.js is the same search). A binary without the web
 * resource knows no DXCC (every lookup is NULL).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* The DXCC of a call: its label's prefix ("UA/E") and name ("European
 * Russia"), or FALSE when the call's prefix is not known. Thread-safe. */
gboolean skim_hd_dxcc_find(const char *call, const char **prefix, const char **name);

/* Does the DXCC's name — or one of its other names (Belarus: Belorussia;
 * Kaliningrad and Franz Josef Land: Russia) — contain the text, any case? */
gboolean skim_hd_dxcc_name_has(const char *call, const char *text_upper);

/* The DXCCs as the map labels them, in map50.js's order (a prefix once, at
 * its first label — the point SkMap.locate places its calls at): how many,
 * and the i-th one's prefix, name and point (°, north and east positive).
 * 0 / FALSE without the web resource. Thread-safe. */
guint    skim_hd_dxcc_count(void);
gboolean skim_hd_dxcc_nth(guint i, const char **prefix, const char **name, double *lat, double *lon);

/* The continent of a call as the page's cont.js has it (Cont.of): "EU",
 * "AS", "AF", "NA", "SA", "OC", or "" when its DXCC is not known (or the
 * resource is missing). Thread-safe. */
const char *skim_hd_dxcc_cont(const char *call);

/* What the answers above stand on: a SHA-256 of the map's labels, its
 * aliases and cont.js — a new one = new answers for some calls. "" without
 * the web resource. Thread-safe. */
const char *skim_hd_dxcc_sig(void);

G_END_DECLS
