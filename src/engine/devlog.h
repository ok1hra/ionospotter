/* devlog.h — the data for development held (headless [datalog] when_full).
 *
 * While the disk under [datalog] dir is 80 % full or more and the manager
 * chose "stop" (or "delete" found nothing old left to delete), the datalog
 * HOLDS: every writer that was handed a path inside the datalog's session —
 * CW v4's and DeepRTTY's words (skim_decode_*_set_wtap), a pipeline's word
 * map, callev trace, tap and decode log (SkimPipelineConfig.devlog_dir), the
 * datalog's own meta, spots, phase and RBN files — drops its lines until
 * the hold is lifted. A file opened by an environment switch
 * (SKIM_DCW4_WTAP, SKIM_CALLEV_TRACE, …) or outside the session is never
 * held. Nothing sets it but datalog.c, so without a datalog every writer
 * is as before (the golden gate never holds).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

void     skim_devlog_hold(gboolean on);
gboolean skim_devlog_held(void);
/* path lies inside dir (a path component boundary); NULL either = FALSE */
gboolean skim_devlog_inside(const char *path, const char *dir);

G_END_DECLS
