/* logring.c — see logring.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "logring.h"

#include "json.h"

#include <string.h>

typedef struct {
  gint64 t_us;
  char   level[8];
  char  *text;
} Line;

static GMutex  lock;
static Line    ring[SKIM_LOG_RING_LINES];
static guint   head, count;
static guint64 total;                  /* lines ever kept: skim_log_ring_since */

static const char *level_name(GLogLevelFlags l) {
  if (l & G_LOG_LEVEL_ERROR) { return "error"; }
  if (l & G_LOG_LEVEL_CRITICAL) { return "crit"; }
  if (l & G_LOG_LEVEL_WARNING) { return "warn"; }
  if (l & G_LOG_LEVEL_MESSAGE) { return "message"; }
  if (l & G_LOG_LEVEL_INFO) { return "info"; }
  return "debug";
}

static GLogWriterOutput writer(GLogLevelFlags level, const GLogField *fields, gsize n,
                               gpointer user) {
  (void)user;
  if (!(level & G_LOG_LEVEL_DEBUG)) {           /* debug stays on the console */
    const char *msg = NULL;
    for (gsize i = 0; i < n; i++) {
      if (strcmp(fields[i].key, "MESSAGE") == 0) { msg = fields[i].value; break; }
    }
    if (msg) {
      g_mutex_lock(&lock);
      Line *l = &ring[head];
      g_free(l->text);
      l->text = g_strdup(msg);
      l->t_us = g_get_real_time();
      g_strlcpy(l->level, level_name(level), sizeof(l->level));
      head = (head + 1) % SKIM_LOG_RING_LINES;
      if (count < SKIM_LOG_RING_LINES) { count++; }
      total++;
      g_mutex_unlock(&lock);
    }
  }
  return g_log_writer_default(level, fields, n, user);
}

void skim_log_ring_install(void) { g_log_set_writer_func(writer, NULL, NULL); }

static void line_json(GString *o, const Line *l) {
  GDateTime *t = g_date_time_new_from_unix_utc(l->t_us / G_USEC_PER_SEC);
  char *ts = g_date_time_format(t, "%H:%M:%S");
  g_date_time_unref(t);
  g_string_append_printf(o, "{\"t\":\"%sZ\",\"level\":\"%s\",\"text\":\"", ts, l->level);
  skim_json_append(o, l->text);
  g_string_append(o, "\"}");
  g_free(ts);
}

char *skim_log_ring_json(void) {
  GString *o = g_string_new("[");
  g_mutex_lock(&lock);
  for (guint k = 0; k < count; k++) {
    if (k) { g_string_append_c(o, ','); }
    line_json(o, &ring[(head + SKIM_LOG_RING_LINES - count + k) % SKIM_LOG_RING_LINES]);
  }
  g_mutex_unlock(&lock);
  g_string_append_c(o, ']');
  return g_string_free(o, FALSE);
}

char *skim_log_ring_since(guint64 *seq) {
  g_mutex_lock(&lock);
  const guint64 first = total - count;           /* the oldest line still kept */
  if (*seq < first) { *seq = first; }
  GString *o = NULL;
  for (; *seq < total; (*seq)++) {
    if (!o) { o = g_string_new(NULL); }
    line_json(o, &ring[(head + SKIM_LOG_RING_LINES - (guint)(total - *seq)) % SKIM_LOG_RING_LINES]);
    g_string_append_c(o, '\n');
  }
  g_mutex_unlock(&lock);
  return o ? g_string_free(o, FALSE) : NULL;
}
