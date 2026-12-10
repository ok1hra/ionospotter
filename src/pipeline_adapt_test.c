/* pipeline_adapt_test.c — gate engine-adapt: a live band (an external
 * source, cfg.threads 0 = auto) takes helper threads while its queue backs
 * up and gives them back once it is light again; an explicit thread count
 * never moves. A recorded phased pair is pushed faster than real time, then
 * silence at real time. SKIM_ENGINE_ADAPT_HOLD_S shortens the minute a
 * helper waits before it is given back. Skips (77) without the pair.
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "engine/pipeline.h"

#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 2048

static float *load(const char *path, gsize *nframes) {
  gchar *data = NULL;
  gsize len = 0;
  if (!g_file_get_contents(path, &data, &len, NULL))
    return NULL;
  *nframes = len / (2 * sizeof(float));
  return (float *)data;
}

/* Push [from, from + secs) of the pair, `speed` × real time; the most
 * threads seen. */
static guint push(SkimPipeline *p, const float *a, const float *b, gsize n, double rate,
                  double centre, double secs, double speed, gboolean silence) {
  const gint64 t0 = g_get_monotonic_time();
  const gsize total = (gsize)(secs * rate);
  float *zero = g_new0(float, 2 * BLOCK);
  guint most = skim_pipeline_threads(p);
  for (gsize k = 0, off = 0; k < total; k += BLOCK, off = (off + BLOCK) % (n - BLOCK)) {
    if (silence) {
      skim_pipeline_push2(p, zero, zero, BLOCK, rate, centre);
    } else {
      skim_pipeline_push2(p, a + 2 * off, b + 2 * off, BLOCK, rate, centre);
    }
    const gint64 due = t0 + (gint64)((double)(k + BLOCK) / rate / speed * G_USEC_PER_SEC);
    const gint64 now = g_get_monotonic_time();
    if (due > now) { g_usleep((gulong)(due - now)); }
    most = MAX(most, skim_pipeline_threads(p));
  }
  g_free(zero);
  return most;
}

static SkimPipeline *start(guint threads) {
  static SkimCombinerConfig pcfg;
  skim_combiner_config_default(&pcfg);
  SkimPipelineConfig cfg = {
    .source = SKIM_PIPELINE_SOURCE_EXTERNAL,
    .host = "test",
    .iq_rate = 96000,
    .center_hz = 14045000,
    .mode = SKIM_PIPELINE_MODE_CW,
    .cw_engine = SKIM_CW_ENGINE_V3,
    .phased = TRUE,
    .phase = &pcfg,
    .threads = threads,
  };
  SkimPipeline *p = skim_pipeline_new(&cfg);
  GError *err = NULL;
  if (!skim_pipeline_start(p, &err)) {
    fprintf(stderr, "start: %s\n", err ? err->message : "?");
    exit(1);
  }
  return p;
}

int main(void) {
  const char *dir = g_getenv("SKIM_PHASE_DIR");
  if (!dir || !dir[0]) { dir = "/var/tmp/skimmer-iq/phase-p0"; }
  char *pa = g_build_filename(dir, "hd-20m-20261126-192147Z.cf32", NULL);
  char *pb = g_build_filename(dir, "hd-20m-20261126-192147Z-b.cf32", NULL);
  gsize na = 0, nb = 0;
  float *a = load(pa, &na), *b = load(pb, &nb);
  if (!a || !b || na < 96000 * 20) {
    printf("engine-adapt: SKIP — no phased pair in %s\n", dir);
    return 77;
  }
  const gsize n = MIN(MIN(na, nb), (gsize)96000 * 60);
  g_unsetenv("SKIM_ENGINE_THREADS");
  g_setenv("SKIM_ENGINE_ADAPT_HOLD_S", "3", TRUE);
  const guint cap = MAX(g_get_num_processors() / 4, 1u);
  int fail = 0;

  /* auto: the base (768 channels, phased = 1), then more under load */
  SkimPipeline *p = start(0);
  push(p, a, b, n, 96000, 14045000, 2, 1.0, FALSE);
  const guint base = skim_pipeline_threads(p);
  const guint most = push(p, a, b, n, 96000, 14045000, 600, 60.0, FALSE);
  /* light: silence at real time until it is back at the base */
  guint now = most;
  for (int i = 0; i < 40 && now > base; i++) {
    push(p, a, b, n, 96000, 14045000, 1, 1.0, TRUE);
    now = skim_pipeline_threads(p);
  }
  printf("auto: base %u, under load up to %u (cap %u), light again %u\n", base, most, cap, now);
  if (base != 1) { printf("FAIL: base %u, want 1\n", base); fail = 1; }
  if (cap > 1 && most <= base) { printf("FAIL: never grew under load\n"); fail = 1; }
  if (most > cap) { printf("FAIL: %u threads over the cap %u\n", most, cap); fail = 1; }
  if (now != base) { printf("FAIL: not back at the base (%u)\n", now); fail = 1; }
  skim_pipeline_stop(p);
  skim_pipeline_free(p);

  /* the same load with an explicit count: it stays */
  p = start(2);
  push(p, a, b, n, 96000, 14045000, 2, 1.0, FALSE);
  const guint fixed = push(p, a, b, n, 96000, 14045000, 600, 60.0, FALSE);
  const guint fnow = skim_pipeline_threads(p);
  printf("threads=2: under load up to %u, now %u\n", fixed, fnow);
  if (fixed != 2 || fnow != 2) { printf("FAIL: an explicit count moved\n"); fail = 1; }
  skim_pipeline_stop(p);
  skim_pipeline_free(p);

  /* the budget came back whole: a second auto band can grow as far */
  p = start(0);
  push(p, a, b, n, 96000, 14045000, 2, 1.0, FALSE);
  const guint again = push(p, a, b, n, 96000, 14045000, 600, 60.0, FALSE);
  printf("auto again: up to %u\n", again);
  if (cap > 1 && again < MIN(most, 3u)) { printf("FAIL: the extras were not given back (%u < %u)\n", again, most); fail = 1; }
  skim_pipeline_stop(p);
  skim_pipeline_free(p);

  g_free(a);
  g_free(b);
  g_free(pa);
  g_free(pb);
  printf(fail ? "engine-adapt: FAIL\n" : "engine-adapt: ok\n");
  return fail;
}
