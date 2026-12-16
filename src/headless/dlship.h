/* dlship.h — the cluster's data for development (docs/HUB.md "The
 * cluster"): a worker's [datalog] session goes to its hub as it is written,
 * so every PC's words, traces, taps and decodes are in one place.
 *
 * The worker: a thread reads every file of its session directory from
 * where it was last sent (regular files directly in it, no link followed)
 * and sends what was added, a chunk a line:
 *
 *   DLF <session> <file> <offset> <base64 of the bytes>
 *
 * at most `budget` bytes a second. A line the link did not take is sent
 * again (the offset stays): a hub that was away gets the rest once it is
 * back.
 *
 * The hub: each line's bytes are written at their offset into
 * <[datalog] dir>/workers/<worker>/<session>/<file> — a file of the hub's
 * own directory tree, apart from its sessions, so a hub's restart neither
 * cuts nor pads it. While the hub's datalog holds (the disk 80 % full,
 * datalog.h) the bytes are dropped, as its own lines are.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_HD_DLSHIP_CHUNK  (96 * 1024)    /* bytes a line (128 KiB of base64) */
#define SKIM_HD_DLSHIP_BUDGET (4u << 20)     /* bytes a second                   */

/* TRUE: the line went whole. */
typedef gboolean (*SkimHdDlShipSend)(const char *line, gpointer user);

typedef struct _SkimHdDlShip SkimHdDlShip;

/* The session directory (its name is the session's) and how a line goes up;
 * thread: FALSE = none (the gate runs the rounds itself). */
SkimHdDlShip *skim_hd_dlship_new(const char *session_dir, SkimHdDlShipSend send, gpointer user,
                                 gboolean thread);
/* Stops the thread (what was not sent stays on the worker's disk). */
void          skim_hd_dlship_free(SkimHdDlShip *s);
/* One round: every file's new bytes, at most budget of them; the bytes sent. */
gsize         skim_hd_dlship_round(SkimHdDlShip *s, gsize budget);
/* Bytes sent since the start, lines the link refused. */
void          skim_hd_dlship_counts(SkimHdDlShip *s, guint64 *bytes, guint64 *refused);

/* The hub: a DLF line (its text after "DLF ") of worker into root (its
 * [datalog] dir). FALSE + error: refused (a name that is no session's or
 * no file's, an offset out of reach, the disk). */
gboolean skim_hd_dlship_take(const char *root, const char *worker, const char *line, GError **error);

/* A worker's name or a file's: letters, digits, '.', '_', '-', at most 64,
 * not starting with '.'. */
gboolean skim_hd_dlship_name_ok(const char *n);

G_END_DECLS
