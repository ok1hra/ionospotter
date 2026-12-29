/* pano_ask.h — whether the page may ask the manager to share this station on
 * an IonoSpotter Panorama, and what they answered (docs/SERVER.md "Asking").
 *
 * The answer is the station's, not a browser's: <state>/ionospotter/
 * panorama.ini. "Later" is asked once more, SKIM_PANO_AGAIN_S after it, and
 * never again; "no" is for good. A station that ran shared once ("yes") was
 * asked too: turned off later, it is not asked again. Nothing of it leaves
 * this PC.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_PANO_AGAIN_S  (30 * 86400)

typedef enum { SKIM_PANO_NONE, SKIM_PANO_LATER, SKIM_PANO_NO, SKIM_PANO_YES } SkimPanoAnswer;

typedef struct {
  SkimPanoAnswer answer;
  gint64         at;         /* the (last) answer, unix s                     */
  guint          asked;      /* how many times "later" was said               */
} SkimPanoAsk;

/* The file read; none there or one that does not read = never answered. */
void     skim_pano_ask_load(SkimPanoAsk *a, const char *path);
gboolean skim_pano_ask_save(const SkimPanoAsk *a, const char *path, GError **error);

/* May the page ask now? *last: it would be the last time. */
gboolean skim_pano_ask_due(const SkimPanoAsk *a, gint64 now, gboolean *last);

/* The manager's word, "later" or "no": FALSE = neither. A "no" stays a no;
 * a second "later" is one. */
gboolean skim_pano_ask_answer(SkimPanoAsk *a, const char *word, gint64 now);

/* The station starts shared ([server] enabled): TRUE = that is news, save it. */
gboolean skim_pano_ask_shared(SkimPanoAsk *a, gint64 now);

/* "later", "no", "yes" or NULL (never answered) */
const char *skim_pano_ask_word(const SkimPanoAsk *a);

G_END_DECLS
