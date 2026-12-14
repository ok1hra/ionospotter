/* devlog.c — see devlog.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "devlog.h"

#include <string.h>

static gint g_held;

void     skim_devlog_hold(gboolean on) { g_atomic_int_set(&g_held, on ? 1 : 0); }
gboolean skim_devlog_held(void) { return g_atomic_int_get(&g_held) != 0; }

gboolean skim_devlog_inside(const char *path, const char *dir) {
  if (!path || !dir || !*dir) { return FALSE; }
  gsize n = strlen(dir);
  while (n > 1 && dir[n - 1] == '/') { n--; }
  return strncmp(path, dir, n) == 0 && path[n] == '/';
}
