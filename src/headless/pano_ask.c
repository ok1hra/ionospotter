/* pano_ask.c — the question about the IonoSpotter Panorama: its answer kept,
 * when it may be asked again (pano_ask.h).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "pano_ask.h"

#include <string.h>

void skim_pano_ask_load(SkimPanoAsk *a, const char *path) {
  memset(a, 0, sizeof(*a));
  GKeyFile *kf = g_key_file_new();
  if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
    char *w = g_key_file_get_string(kf, "ask", "answer", NULL);
    a->answer = g_strcmp0(w, "no") == 0 ? SKIM_PANO_NO : g_strcmp0(w, "later") == 0 ? SKIM_PANO_LATER
              : g_strcmp0(w, "yes") == 0 ? SKIM_PANO_YES : SKIM_PANO_NONE;
    g_free(w);
    if (a->answer != SKIM_PANO_NONE) {
      a->at = g_key_file_get_int64(kf, "ask", "at", NULL);
      const int n = g_key_file_get_integer(kf, "ask", "asked", NULL);
      a->asked = (guint)CLAMP(n, a->answer == SKIM_PANO_LATER ? 1 : 0, 2);
    }
  }
  g_key_file_free(kf);
}

gboolean skim_pano_ask_save(const SkimPanoAsk *a, const char *path, GError **error) {
  char *dir = g_path_get_dirname(path);
  g_mkdir_with_parents(dir, 0700);
  g_free(dir);
  const char *w = skim_pano_ask_word(a);
  char *t = g_strdup_printf("# IonoSpotter: the manager's answer about sharing on an IonoSpotter Panorama\n"
                            "# (docs/SERVER.md). Delete this file to be asked again.\n"
                            "[ask]\nanswer=%s\nat=%" G_GINT64_FORMAT "\nasked=%u\n", w ? w : "", a->at, a->asked);
  const gboolean ok = g_file_set_contents(path, t, -1, error);
  g_free(t);
  return ok;
}

gboolean skim_pano_ask_due(const SkimPanoAsk *a, gint64 now, gboolean *last) {
  if (last) { *last = a->answer == SKIM_PANO_LATER; }
  switch (a->answer) {
    case SKIM_PANO_NONE:  return TRUE;
    case SKIM_PANO_LATER: return a->asked < 2 && now - a->at >= SKIM_PANO_AGAIN_S;
    default:              return FALSE;
  }
}

gboolean skim_pano_ask_answer(SkimPanoAsk *a, const char *word, gint64 now) {
  const gboolean later = g_strcmp0(word, "later") == 0;
  if (!later && g_strcmp0(word, "no") != 0) { return FALSE; }
  if (a->answer == SKIM_PANO_NO || a->answer == SKIM_PANO_YES) { return TRUE; }
  if (later && ++a->asked < 2) {
    a->answer = SKIM_PANO_LATER;
  } else {
    a->answer = SKIM_PANO_NO;
  }
  a->at = now;
  return TRUE;
}

gboolean skim_pano_ask_shared(SkimPanoAsk *a, gint64 now) {
  if (a->answer == SKIM_PANO_YES) { return FALSE; }
  a->answer = SKIM_PANO_YES;
  a->at = now;
  return TRUE;
}

const char *skim_pano_ask_word(const SkimPanoAsk *a) {
  return a->answer == SKIM_PANO_LATER ? "later" : a->answer == SKIM_PANO_NO ? "no" : a->answer == SKIM_PANO_YES ? "yes" : NULL;
}
