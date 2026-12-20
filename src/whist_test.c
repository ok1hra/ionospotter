/*
 * ionospotter-whist-test — the cluster's workers' machines in the hub's
 * history (src/headless/whist.h).
 *
 * A worker's minutes in the minute ring, a bucket of two minutes: the CPU
 * the mean, the temperature and the IQ lost the worst, the CPUs the last; a
 * minute not known (NAN) leaves its bucket null; the quarter-hour ring holds
 * them too; a worker without a record in the window is left out; a name
 * that could be a path is refused; saved and loaded again, the same answer.
 * Its memory (2026-12-19) the bucket's mean; its losses (2026-12-20) the
 * counts summed and whole, the shares' worst minute and mean; a version-1
 * file (no memory) and a version-2 one (no losses) carried over with their
 * values, the rest null, and written again in the new layout; a file of
 * another layout started again.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "headless/whist.h"
#include "test_tmp.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

/* a version-1 file's length: its header and five values a slot */
static gsize f1_len(const guint len[3]) {
  typedef struct { gint64 start; float v[5]; guint16 n[5]; } SlotV1;
  return 16 + sizeof(SlotV1) * ((gsize)len[0] + len[1] + len[2]);
}

static char *json(SkimHdWhist *w, gint64 t0, guint step, guint res, guint n) {
  GString *o = g_string_new(NULL);
  skim_hd_whist_json(w, o, t0, step, res, n);
  return g_string_free(o, FALSE);
}

int main(void) {
  char *dir = skim_test_tmpdir("skim-whist-XXXXXX", NULL);
  char *wd = g_build_filename(dir, "workers", NULL);
  SkimHdWhist *w = skim_hd_whist_new(wd);
  const gint64 m0 = 29600040;                  /* a unix minute, divisible by 15 and 60 */
  /* machine (cpu … mem_helpers), then the losses (pipe_drop … js8_periods, digi_drop, v4_late, lost_mean,
   * digi_drop_mean, v4_late_mean); d knows no losses but the CW/RTTY blocks */
  float a[SKIM_WH_N], b[SKIM_WH_N], c[SKIM_WH_N], d[SKIM_WH_N];
  {
    const float A[] = { 100, 20, 60, 0.0f, 8, 900, 0, 300, 3, 46875, 1, 4, 0, 6, 0.5f, 2, 0, 0.5f, 2 },
                B[] = { 300, 40, 75, 0.5f, 8, 1100, 9, 360, 12345, 46875, 0, 4, 1, 6, 1.5f, 0, 0.5f, 1.5f, 0 },
                D[] = { 50, 0, 58, 0, 4, 1000, 0, 0, 0, 46875 };
    G_STATIC_ASSERT(G_N_ELEMENTS(A) == SKIM_WH_N && G_N_ELEMENTS(B) == SKIM_WH_N);
    for (guint i = 0; i < SKIM_WH_N; i++) {
      a[i] = A[i];
      b[i] = B[i];
      c[i] = NAN;
      d[i] = i < G_N_ELEMENTS(D) ? D[i] : NAN;
    }
  }
  skim_hd_whist_put(w, "pc2", m0, a);
  skim_hd_whist_put(w, "pc2", m0 + 1, b);
  skim_hd_whist_put(w, "pc2", m0 + 2, c);
  skim_hd_whist_put(w, "pc2", m0 + 3, d);
  skim_hd_whist_put(w, "../x", m0, a);
  skim_hd_whist_put(w, "pc9", m0 - 600, a);    /* outside the window below */

  char *j = json(w, m0 * 60, 2, 1, 3);
  const char *want =
    ",\"workers\":{\"pc2\":{\"cpu\":[200,50,null],\"cpu_helpers\":[30,0,null],\"cpu_temp\":[75,58,null],"
    "\"lost\":[0.5,0,null],\"cpus\":[8,4,null],\"mem_anon\":[1000,1000,null],\"mem_swap\":[4.5,0,null],"
    "\"mem_helpers\":[330,0,null],\"pipe_drop\":[12348,0,null],\"pipe_blocks\":[93750,46875,null],"
    "\"ft8_skip\":[1,null,null],\"ft8_cycles\":[8,null,null],\"js8_skip\":[1,null,null],\"js8_periods\":[12,null,null],"
    "\"digi_drop\":[1.5,null,null],\"v4_late\":[2,null,null],\"lost_mean\":[0.25,null,null],"
    "\"digi_drop_mean\":[1,null,null],\"v4_late_mean\":[1,null,null]}}";
  check("two-minute buckets: CPU the mean, temperature and lost the worst, CPUs the last, the memory the mean; "
        "the losses' counts summed and whole (12348, not 1.235e+04), their shares the worst and the mean; "
        "NAN known as nothing",
        strcmp(j, want) == 0);
  if (strcmp(j, want) != 0) { printf("    got  %s\n    want %s\n", j, want); }
  check("… pc9 (no record in the window) and \"../x\" (refused) left out", !strstr(j, "pc9") && !strstr(j, "../x"));
  g_free(j);
  j = json(w, m0 * 60, 15, 15, 1);
  {
    const char *wq = ",\"workers\":{\"pc2\":{\"cpu\":[150],\"cpu_helpers\":[20],\"cpu_temp\":[75],\"lost\":[0.5],\"cpus\":[4],"
                     "\"mem_anon\":[1000],\"mem_swap\":[3],\"mem_helpers\":[220],\"pipe_drop\":[12348],\"pipe_blocks\":[140625],"
                     "\"ft8_skip\":[1],\"ft8_cycles\":[8],\"js8_skip\":[1],\"js8_periods\":[12],\"digi_drop\":[1.5],"
                     "\"v4_late\":[2],\"lost_mean\":[0.25],\"digi_drop_mean\":[1],\"v4_late_mean\":[1]}}";
    check("the quarter-hour ring: the four minutes in one bucket", strcmp(j, wq) == 0);
    if (strcmp(j, wq) != 0) { printf("    got  %s\n    want %s\n", j, wq); }
  }
  g_free(j);
  j = json(w, (m0 + 100) * 60, 1, 1, 5);
  check("a window without any record: nothing at all", j[0] == '\0');
  g_free(j);

  char *before = json(w, m0 * 60, 2, 1, 3);
  GError *e = NULL;
  check("saved", skim_hd_whist_save(w, &e));
  g_clear_error(&e);
  skim_hd_whist_free(w);
  char *f = g_build_filename(wd, "pc2.bin", NULL);
  check("a file a worker (pc2.bin)", g_file_test(f, G_FILE_TEST_IS_REGULAR));
  g_free(f);
  w = skim_hd_whist_new(wd);
  char *after = json(w, m0 * 60, 2, 1, 3);
  check("loaded again: the same answer", strcmp(before, after) == 0);
  g_free(before);
  g_free(after);
  skim_hd_whist_free(w);

  /* a version-1 file (2026-12-16 … 12-19: five values, no memory): pc1's minute m0 in the
   * minute ring; and pc3.bin of another layout */
  {
    typedef struct { gint64 start; float v[5]; guint16 n[5]; } SlotV1;
    const guint len[3] = { 7 * 24 * 60, 90 * 24 * 4, 2 * 365 * 24 };
    const guint32 head[4] = { 0x54534857u, 1, 5, sizeof(SlotV1) };
    GByteArray *f1 = g_byte_array_new();
    g_byte_array_append(f1, (const guint8 *)head, sizeof head);
    for (guint t = 0; t < 3; t++) {
      for (guint s = 0; s < len[t]; s++) {
        SlotV1 o;
        memset(&o, 0, sizeof o);
        if (t == 0 && s == (guint)(m0 % len[0])) {
          o = (SlotV1){ m0, { 100, 20, 60, 0, 8 }, { 1, 1, 1, 1, 1 } };
        }
        g_byte_array_append(f1, (const guint8 *)&o, sizeof o);
      }
    }
    char *p1 = g_build_filename(wd, "pc1.bin", NULL), *p3 = g_build_filename(wd, "pc3.bin", NULL);
    check("a version-1 file written", g_file_set_contents(p1, (const char *)f1->data, (gssize)f1->len, NULL));
    {                                            /* a version-2 file (… 2026-12-20: eight values, no losses): pc4 */
      typedef struct { gint64 start; float v[8]; guint16 n[8]; } SlotV2;
      const guint32 h2v[4] = { 0x54534857u, 2, 8, sizeof(SlotV2) };
      GByteArray *f2 = g_byte_array_new();
      g_byte_array_append(f2, (const guint8 *)h2v, sizeof h2v);
      for (guint t = 0; t < 3; t++) {
        for (guint s2 = 0; s2 < len[t]; s2++) {
          SlotV2 o;
          memset(&o, 0, sizeof o);
          if (t == 0 && s2 == (guint)(m0 % len[0])) {
            o = (SlotV2){ m0, { 70, 10, 55, 0.25f, 6, 800, 1, 200 }, { 1, 1, 1, 1, 1, 1, 1, 1 } };
          }
          g_byte_array_append(f2, (const guint8 *)&o, sizeof o);
        }
      }
      char *p4 = g_build_filename(wd, "pc4.bin", NULL);
      check("a version-2 file written", g_file_set_contents(p4, (const char *)f2->data, (gssize)f2->len, NULL));
      g_byte_array_unref(f2);
      g_free(p4);
    }
    check("… and one of another layout", g_file_set_contents(p3, "WHST and nothing more", -1, NULL));
    g_byte_array_unref(f1);
    w = skim_hd_whist_new(wd);
    j = json(w, m0 * 60, 1, 1, 1);
#define NO_LOSSES "\"pipe_drop\":[null],\"pipe_blocks\":[null],\"ft8_skip\":[null],\"ft8_cycles\":[null],\"js8_skip\":[null]," \
                  "\"js8_periods\":[null],\"digi_drop\":[null],\"v4_late\":[null],\"lost_mean\":[null]," \
                  "\"digi_drop_mean\":[null],\"v4_late_mean\":[null]"
    const char *w1 = ",\"workers\":{\"pc1\":{\"cpu\":[100],\"cpu_helpers\":[20],\"cpu_temp\":[60],\"lost\":[0],"
                     "\"cpus\":[8],\"mem_anon\":[null],\"mem_swap\":[null],\"mem_helpers\":[null]," NO_LOSSES "},\"pc2\":{";
    check("version 1 carried over: its values kept, its memory null", g_str_has_prefix(j, w1));
    if (!g_str_has_prefix(j, w1)) { printf("    got  %s\n    want %s…\n", j, w1); }
    check("… the file of another layout started again (pc3 left out)", !strstr(j, "pc3"));
    const char *w4 = ",\"pc4\":{\"cpu\":[70],\"cpu_helpers\":[10],\"cpu_temp\":[55],\"lost\":[0.25],\"cpus\":[6],"
                     "\"mem_anon\":[800],\"mem_swap\":[1],\"mem_helpers\":[200]," NO_LOSSES "}}";
    check("version 2 carried over: its eight values kept, its losses null", g_str_has_suffix(j, w4));
    if (!g_str_has_suffix(j, w4)) { printf("    got  %s\n    want …%s\n", j, w4); }
    check("saved", skim_hd_whist_save(w, &e));
    g_clear_error(&e);
    skim_hd_whist_free(w);
    char *data = NULL;
    gsize n = 0;
    guint32 h2[4] = { 0 };
    if (g_file_get_contents(p1, &data, &n, NULL) && n >= sizeof h2) { memcpy(h2, data, sizeof h2); }
    check("… pc1.bin written again in the new layout (version 3, nineteen values)", h2[1] == 3 && h2[2] == SKIM_WH_N && n > f1_len(len));
    g_free(data);
    w = skim_hd_whist_new(wd);
    char *again = json(w, m0 * 60, 1, 1, 1);
    check("… and loaded from it: the same answer", strcmp(j, again) == 0);
    g_free(again);
    g_free(j);
    skim_hd_whist_free(w);
    g_free(p1);
    g_free(p3);
  }

  char *rm = g_strdup_printf("rm -rf '%s'", dir);
  if (system(rm) != 0) { /* left in /tmp */ }
  g_free(rm);
  g_free(wd);
  g_free(dir);
  printf("%d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
