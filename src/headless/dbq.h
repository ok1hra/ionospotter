/* dbq.h — ionospotter's side of the spot database's query helper
 * (ionospotter-dbq, src/dbq_main.c; docs/SPOTDB.md).
 *
 * One helper process an instance (the public one, the manager's), started
 * on the first question and again after it died or hung. Questions go into
 * a queue (at most SKIM_HD_DBQ_QUEUE waiting: a full queue says no at once)
 * and a thread of the instance asks them one at a time: a line out, a line
 * of JSON back within SKIM_HD_DBQ_TIMEOUT_MS — or the helper is killed and
 * the question answered 503. Never on the main loop.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_HD_DBQ_QUEUE       16
#define SKIM_HD_DBQ_TIMEOUT_MS  5000

typedef struct _SkimHdDbq SkimHdDbq;

/* exe: the helper's path; dir: the database's (absolute); manager: the
 * manager's instance (analysis.db too). */
SkimHdDbq *skim_hd_dbq_new(const char *exe, const char *dir, gboolean manager);
void       skim_hd_dbq_free(SkimHdDbq *q);

/* The answer (on the instance's thread): json the helper's line (taken),
 * NULL when there is none — status then 503 (down, hung, busy). */
typedef void (*SkimHdDbqDone)(char *json, guint status, gpointer user);

/* Ask (any thread). FALSE: the queue is full — done is not called. */
gboolean skim_hd_dbq_ask(SkimHdDbq *q, const char *line, SkimHdDbqDone done, gpointer user);

/* Ask and wait (gates, the CLI). NULL + *status 503 when no answer came. */
char    *skim_hd_dbq_ask_sync(SkimHdDbq *q, const char *line, guint *status);

/* Starts, restarts (a death, a hang) since the start; for status.json. */
void     skim_hd_dbq_counts(SkimHdDbq *q, guint *starts, guint *restarts, guint *refused);

/* The helper next to this program (or the build tree's), NULL = not found. */
char    *skim_hd_dbq_find(void);

/* A request line from a verb and key/value pairs (NULL-terminated, keys and
 * values alternate), or NULL when a key or value has a character the
 * helper's protocol does not take (A-Z a-z 0-9 / * . _ - and, in a key,
 * a-z _) or is too long. Empty values are left out. */
char    *skim_hd_dbq_line(const char *verb, const char *const *kv);

G_END_DECLS
