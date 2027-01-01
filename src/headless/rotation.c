/* rotation.c — see rotation.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2027 Dan Pech OK1HRA. */
#include "rotation.h"

#include <string.h>

gboolean skim_rot_parse(const char *name, const char *text, SkimRotSet *s, char ***bands, char **why) {
  memset(s, 0, sizeof *s);
  *bands = NULL;
  const gsize nl = strlen(name);
  gboolean ok = nl > 0 && nl < sizeof s->name;
  for (const char *c = name; ok && *c; c++) { ok = g_ascii_isalnum(*c) || *c == '-' || *c == '_'; }
  if (!ok) {
    *why = g_strdup_printf("a set's name is letters, digits, - and _, at most %d", (int)sizeof s->name - 1);
    return FALSE;
  }
  g_strlcpy(s->name, name, sizeof s->name);
  char **tk = g_strsplit_set(text ? text : "", ", \t", -1);
  GPtrArray *b = g_ptr_array_new();
  gboolean started = FALSE;
  for (char **t = tk; *t && ok; t++) {
    if (!**t) { continue; }
    if (!started) {
      char *low = g_ascii_strdown(*t, -1);
      ok = started = skim_sched_end_parse(low, &s->start);
      g_free(low);
    } else if (g_ascii_strcasecmp(*t, "weekend") == 0) {
      s->weekend = TRUE;
    } else {
      g_ptr_array_add(b, g_strdup(*t));
    }
  }
  g_strfreev(tk);
  g_ptr_array_add(b, NULL);
  if (!started) {
    *why = g_strdup_printf("\"%s\": its start first — 0600 (UTC), sunrise-30, sunset+1h — then the bands",
                           text ? text : "");
    g_strfreev((char **)g_ptr_array_free(b, FALSE));
    return FALSE;
  }
  *bands = (char **)g_ptr_array_free(b, FALSE);
  return TRUE;
}

char *skim_rot_start_text(const SkimRotSet *s) { return skim_sched_end_text(&s->start); }

/* 1970-01-01 was a Thursday: 2 = Saturday, 3 = Sunday */
static gboolean weekend_day(gint64 day) { return day % 7 == 2 || day % 7 == 3; }

/* The set on at minute m of the UTC day `day`, that day's sun known. */
static int at(const SkimRotSet *s, guint n, gint64 day, int m, int rise, int set) {
  gboolean some = FALSE;
  for (guint i = 0; i < n; i++) { some |= s[i].weekend; }
  const gboolean we = some && weekend_day(day);
  int now = -1, last = -1, now_m = -1, last_m = -1;
  for (guint i = 0; i < n; i++) {
    if (s[i].weekend != we) { continue; }
    const int b = s[i].start.ref == SKIM_SCHED_SUNRISE ? rise : s[i].start.ref == SKIM_SCHED_SUNSET ? set : 0;
    const int x = (((b + s[i].start.min) % 1440) + 1440) % 1440;
    if (x <= m && x >= now_m) { now = (int)i; now_m = x; }
    if (x >= last_m) { last = (int)i; last_m = x; }
  }
  return now >= 0 ? now : last;                  /* before the first start: since yesterday */
}

int skim_rot_at(const SkimRotSet *s, guint n, gint64 t, double lat, double lon) {
  int rise, set;
  skim_sun_times(t, lat, lon, &rise, &set);
  return at(s, n, t / 86400, (int)(t / 60 % 1440), rise, set);
}

gint64 skim_rot_next(const SkimRotSet *s, guint n, gint64 t, double lat, double lon, int *next) {
  const int cur = skim_rot_at(s, n, t, lat, lon);
  int rise = 0, set = 0;
  gint64 day = -1;
  for (gint64 m = t / 60 + 1; cur >= 0 && m <= t / 60 + 8 * 1440; m++) {
    if (m / 1440 != day) {
      day = m / 1440;
      skim_sun_times(day * 86400, lat, lon, &rise, &set);
    }
    const int x = at(s, n, day, (int)(m % 1440), rise, set);
    if (x != cur) {
      if (next) { *next = x; }
      return m * 60;
    }
  }
  if (next) { *next = cur; }
  return 0;
}
