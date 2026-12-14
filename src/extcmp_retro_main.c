/* ionospotter-extcmp-retro — the extractors' comparison against the RBN
 * (extcmp.h) after the fact, from [datalog] sessions (2026-12-13, Dan: "udělej
 * zpětné srovnání z datalogu").
 *
 *   ionospotter-extcmp-retro spots --x strict,v2,gated --scp FILE [--patterns patt3ch.lst]
 *                            [--config INI] [--knob NAME=V]... [--p] SESSION > spots.tsv
 *   ionospotter-extcmp-retro judge --call CALL --out DIR SESSION=spots.tsv...
 *
 * spots: a session's CW v4 words (words-cw.wtap, a JSON line a word, every
 * band's; words-<band>.map, the words each band's extractor ate: stream µs,
 * wall µs, slot, Hz, id — the ids are a band's own) go, in the order and the
 * blocks its extractor ate them, to one extractor of each named preset a band
 * (the live pipeline's shadows: copies of the same words), ticked on the
 * blocks' wall clock; every spot that passes the session's [filter] (--config:
 * its ini, from the session's meta.jsonl — the live pipeline's call_pass)
 * is a line: t (unix s) slot extractor band call Hz. Slot 0 = the first
 * named (in use), 1 and 2 its shadows.
 *
 * judge: the sessions in time order, each its spots and its RBN feed
 * (rbn-*.txt: ms <TAB> the line) into one extcmp in replay (link: up from the
 * first spot line after a (re)connect, down after 5 min without a line or at
 * a session's end — as the live link), ticked a minute at a time;
 * <DIR>/extcmp.tsv as the live one writes it (the hours judged whole).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/callev.h"
#include "engine/callsign.h"
#include "engine/gated.h"
#include "headless/config.h"
#include "headless/extcmp.h"

#define MAXX 3

/* ---- spots ----------------------------------------------------------------------------- */

typedef struct {
  gint64 wall;
  guint  slot;
  double hz;
  SkimCallevWord *w;              /* parsed, waiting for its turn           */
  gboolean gone;                  /* never came / fed                       */
} MapRec;

typedef struct Band Band;
typedef struct {
  Band *b;
  int   k;
} XRef;

struct Band {
  char        name[16];
  GArray     *recs;               /* MapRec, the map's order                */
  GHashTable *ix;                 /* id → index + 1                         */
  guint       next;               /* the first not fed                      */
  guint       waiting;            /* parsed, not fed                        */
  SkimCallev *ev[MAXX];
  XRef        ref[MAXX];
  double      last_tick;
};

static const char *xname[MAXX];
static guint nx;
static SkimHdConfig *filter_cfg;
static guint64 n_spots[MAXX];

static gboolean show_p;

static void on_spot(const SkimCallevSpot *s, gpointer user) {
  const XRef *r = user;
  if (s->caller) { return; }
  if (filter_cfg && !skim_hd_config_call_pass(filter_cfg, s->call)) { return; }
  char t[G_ASCII_DTOSTR_BUF_SIZE], hz[G_ASCII_DTOSTR_BUF_SIZE];
  printf("%s\t%d\t%s\t%s\t%s\t%s", g_ascii_formatd(t, sizeof t, "%.3f", s->t), r->k, xname[r->k], r->b->name,
         s->call, g_ascii_formatd(hz, sizeof hz, "%.1f", s->hz));
  if (show_p) {                        /* --p: how sure (callev's p, pcal, reads) */
    char a[G_ASCII_DTOSTR_BUF_SIZE], c[G_ASCII_DTOSTR_BUF_SIZE];
    printf("\t%s\t%s\t%u", g_ascii_formatd(a, sizeof a, "%.4f", s->p), g_ascii_formatd(c, sizeof c, "%.4f", s->pcal), s->reads);
  }
  putchar('\n');
  n_spots[r->k]++;
}

static void band_tick(Band *b, double now) {
  for (guint k = 0; k < nx; k++) { skim_callev_tick(b->ev[k], now); }
  b->last_tick = now;
}

/* feed what is whole: the map's blocks (one wall time) whose words are all
 * here; force = the end (a word that never came is skipped) */
static void band_drain(Band *b, gboolean force, guint max_wait) {
  for (;;) {
    if (b->next >= b->recs->len) { return; }
    const gint64 wall = g_array_index(b->recs, MapRec, b->next).wall;
    guint j = b->next;
    gboolean whole = TRUE;
    while (j < b->recs->len && g_array_index(b->recs, MapRec, j).wall == wall) {
      const MapRec *m = &g_array_index(b->recs, MapRec, j);
      if (!m->w && !m->gone) { whole = FALSE; }
      j++;
    }
    if (j >= b->recs->len && !force) { whole = FALSE; }       /* the block may go on */
    if (!whole && !force && b->waiting <= max_wait) { return; }
    const double te = wall / 1e6;
    if (te - b->last_tick >= 1.0) { band_tick(b, te); }
    SkimCallevWord **ws[MAXX];
    guint n = 0;
    for (guint k = 0; k < nx; k++) { ws[k] = g_new(SkimCallevWord *, j - b->next); }
    for (guint i = b->next; i < j; i++) {
      MapRec *m = &g_array_index(b->recs, MapRec, i);
      if (!m->w) { m->gone = TRUE; continue; }
      for (guint k = 0; k < nx; k++) { ws[k][n] = k + 1 < nx ? skim_callev_word_copy(m->w) : m->w; }
      n++;
      m->w = NULL;
      m->gone = TRUE;
      b->waiting--;
    }
    for (guint k = 0; k < nx; k++) {
      if (n) { skim_callev_feed(b->ev[k], ws[k], n); }
      g_free(ws[k]);
    }
    band_tick(b, te);
    b->next = j;
  }
}

static int cmd_spots(int argc, char **argv) {
  const char *xs = "strict,v2,gated", *scp = NULL, *patt = NULL, *ini = NULL, *dir = NULL;
  const char *knob[16];
  guint nknob = 0;
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "--x") == 0 && i + 1 < argc) { xs = argv[++i]; }
    else if (strcmp(argv[i], "--p") == 0) { show_p = TRUE; }
    else if (strcmp(argv[i], "--knob") == 0 && i + 1 < argc && nknob < G_N_ELEMENTS(knob)) { knob[nknob++] = argv[++i]; }
    else if (strcmp(argv[i], "--scp") == 0 && i + 1 < argc) { scp = argv[++i]; }
    else if (strcmp(argv[i], "--patterns") == 0 && i + 1 < argc) { patt = argv[++i]; }
    else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) { ini = argv[++i]; }
    else if (argv[i][0] != '-' && !dir) { dir = argv[i]; }
    else { return 2; }
  }
  if (!dir || !scp) { return 2; }
  char **xv = g_strsplit(xs, ",", MAXX);
  SkimCallevPreset pre[MAXX];
  for (char **q = xv; *q; q++) {
    if (!skim_callev_preset_parse(*q, &pre[nx])) { g_printerr("extcmp-retro: no extractor %s\n", *q); return 2; }
    xname[nx] = skim_callev_preset_name(pre[nx]);
    nx++;
  }
  GError *err = NULL;
  if (!skim_callsign_dict_load(scp, &err)) { g_printerr("extcmp-retro: %s\n", err->message); return 2; }
  if (patt && !skim_gated_load_patterns(patt, &err)) { g_printerr("extcmp-retro: %s\n", err->message); return 2; }
  if (ini) {
    filter_cfg = g_new0(SkimHdConfig, 1);
    if (!skim_hd_config_load(filter_cfg, ini, &err)) {
      g_printerr("extcmp-retro: %s: %s\n", ini, err->message);
      return 2;
    }
  }

  /* the maps */
  GPtrArray *bands = g_ptr_array_new();
  GDir *d = g_dir_open(dir, 0, &err);
  if (!d) { g_printerr("extcmp-retro: %s\n", err->message); return 2; }
  const char *fn;
  while ((fn = g_dir_read_name(d))) {
    if (!g_str_has_prefix(fn, "words-") || !g_str_has_suffix(fn, ".map") || strstr(fn, "-rtty")) { continue; }
    Band *b = g_new0(Band, 1);
    g_strlcpy(b->name, fn + 6, MIN(sizeof b->name, strlen(fn) - 6 - 4 + 1));
    b->recs = g_array_new(FALSE, FALSE, sizeof(MapRec));
    b->ix = g_hash_table_new(g_int64_hash, g_int64_equal);
    char *p = g_build_filename(dir, fn, NULL);
    FILE *f = fopen(p, "r");
    char line[512];
    while (f && fgets(line, sizeof line, f)) {
      gint64 ts, wall, id;
      guint slot;
      double hz;
      if (sscanf(line, "%" G_GINT64_FORMAT " %" G_GINT64_FORMAT " %u %lf %" G_GINT64_FORMAT, &ts, &wall, &slot, &hz,
                 &id) != 5) { continue; }
      MapRec m = { .wall = wall, .slot = slot, .hz = hz };
      g_array_append_val(b->recs, m);
      gint64 *key = g_new(gint64, 1);
      *key = id;
      g_hash_table_replace(b->ix, key, GUINT_TO_POINTER(b->recs->len));
    }
    if (f) { fclose(f); }
    g_free(p);
    for (guint k = 0; k < nx; k++) {
      b->ref[k] = (XRef){ b, (int)k };
      b->ev[k] = skim_callev_new(pre[k], on_spot, &b->ref[k]);
      for (guint q = 0; q < nknob; q++) {   /* every named preset: a bench's what-if */
        char **kv = g_strsplit(knob[q], "=", 2);
        if (kv[0] && kv[1]) { skim_callev_set_knob(b->ev[k], kv[0], g_ascii_strtod(kv[1], NULL)); }
        g_strfreev(kv);
      }
    }
    g_ptr_array_add(bands, b);
    g_printerr("extcmp-retro: %s %s: %u words\n", dir, b->name, b->recs->len);
  }
  g_dir_close(d);

  /* the words, as they were written: each to its band's place in the map */
  char *wp = g_build_filename(dir, "words-cw.wtap", NULL);
  FILE *fw = fopen(wp, "r");
  if (!fw) { g_printerr("extcmp-retro: %s: cannot read\n", wp); return 2; }
  char *line = NULL;
  size_t cap = 0;
  ssize_t len;
  guint64 nw = 0, nlost = 0;
  while ((len = getline(&line, &cap, fw)) > 0) {
    const char *ip = strstr(line, "\"id\":");
    const char *fp = strstr(line, "\"fhz\":");
    if (!ip || !fp) { continue; }
    gint64 id = g_ascii_strtoll(ip + 5, NULL, 10);
    const double fhz = g_ascii_strtod(fp + 6, NULL);
    Band *best = NULL;
    guint bi = 0;
    double bd = 1e18;
    for (guint i = 0; i < bands->len; i++) {             /* ids are a band's own: the nearest */
      Band *b = bands->pdata[i];
      const guint at = GPOINTER_TO_UINT(g_hash_table_lookup(b->ix, &id));
      if (!at) { continue; }
      const double dd = fabs(g_array_index(b->recs, MapRec, at - 1).hz - fhz);
      if (dd < bd) { bd = dd; best = b; bi = at - 1; }
    }
    if (!best || bd > 200e3) { continue; }
    MapRec *m = &g_array_index(best->recs, MapRec, bi);
    if (m->w || m->gone || bi < best->next) { continue; }
    SkimCallevWord *w = skim_callev_word_parse(line);
    if (!w) { m->gone = TRUE; continue; }
    w->te = m->wall / 1e6;
    w->t0 = w->te - w->d0;
    w->t1 = w->te - w->d1;
    w->slot = m->slot;
    w->hz = m->hz;
    m->w = w;
    best->waiting++;
    nw++;
    band_drain(best, FALSE, 20000);
  }
  free(line);
  fclose(fw);
  g_free(wp);
  for (guint i = 0; i < bands->len; i++) {
    Band *b = bands->pdata[i];
    for (guint j = b->next; j < b->recs->len; j++) {
      if (!g_array_index(b->recs, MapRec, j).w) { nlost++; }
    }
    band_drain(b, TRUE, 0);
    for (guint k = 0; k < nx; k++) {
      skim_callev_flush(b->ev[k]);
      skim_callev_free(b->ev[k]);
    }
  }
  fflush(stdout);
  g_printerr("extcmp-retro: %s: %" G_GUINT64_FORMAT " words, %" G_GUINT64_FORMAT " not in the dump;", dir, nw, nlost);
  for (guint k = 0; k < nx; k++) { g_printerr(" %s %" G_GUINT64_FORMAT, xname[k], n_spots[k]); }
  g_printerr(" spots\n");
  return 0;
}

/* ---- judge ----------------------------------------------------------------------------- */

typedef struct {
  double t;
  int    slot;
  char   x[16], band[16], call[16];
  double hz;
} Sp;

typedef struct {
  SkimHdExtcmp *x;
  gint64 clock;                   /* ticked to                              */
  gint64 last_line;               /* the RBN's last line                    */
  gboolean up;
} Judge;

static void advance(Judge *j, gint64 t) {
  while (j->clock + 60 <= t) {
    j->clock += 60;
    if (j->up && j->clock - j->last_line > 300) {   /* 5 min without a line: the link is down */
      skim_hd_extcmp_link(j->x, 0);
      j->up = FALSE;
    }
    skim_hd_extcmp_tick(j->x, j->clock);
  }
}

static GArray *spots_load(const char *path) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Sp));
  FILE *f = fopen(path, "r");
  char line[512];
  while (f && fgets(line, sizeof line, f)) {
    char **v = g_strsplit(g_strchomp(line), "\t", -1);
    if (g_strv_length(v) == 6) {
      Sp s = { .t = g_ascii_strtod(v[0], NULL), .slot = atoi(v[1]), .hz = g_ascii_strtod(v[5], NULL) };
      g_strlcpy(s.x, v[2], sizeof s.x);
      g_strlcpy(s.band, v[3], sizeof s.band);
      g_strlcpy(s.call, v[4], sizeof s.call);
      g_array_append_val(a, s);
    }
    g_strfreev(v);
  }
  if (f) { fclose(f); }
  return a;
}

static int sp_cmp(const void *a, const void *b) {
  const Sp *x = a, *y = b;
  return (x->t > y->t) - (x->t < y->t);
}

static int cmd_judge(int argc, char **argv) {
  const char *call = NULL, *out = NULL;
  GPtrArray *sess = g_ptr_array_new();
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "--call") == 0 && i + 1 < argc) { call = argv[++i]; }
    else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) { out = argv[++i]; }
    else if (strchr(argv[i], '=')) { g_ptr_array_add(sess, argv[i]); }
    else { return 2; }
  }
  if (!call || !out || !sess->len) { return 2; }
  Judge j = { 0 };
  for (guint s = 0; s < sess->len; s++) {
    char *arg = g_strdup(sess->pdata[s]);
    char *eq = strchr(arg, '=');
    *eq = '\0';
    const char *dir = arg, *spath = eq + 1;
    GArray *sp = spots_load(spath);
    qsort(sp->data, sp->len, sizeof(Sp), sp_cmp);
    /* the session's RBN files, a UTC day each, in order */
    GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *fn;
    while (d && (fn = g_dir_read_name(d))) {
      if (g_str_has_prefix(fn, "rbn-") && g_str_has_suffix(fn, ".txt")) {
        g_ptr_array_add(files, g_build_filename(dir, fn, NULL));
      }
    }
    if (d) { g_dir_close(d); }
    g_ptr_array_sort(files, (GCompareFunc)g_strcmp0);
    guint si = 0, fi = 0;
    FILE *f = NULL;
    char *line = NULL;
    size_t cap = 0;
    gint64 lt = 0;
    const char *ltext = NULL;
    guint64 nr = 0, nl = 0;
    for (;;) {
      if (!ltext) {                                  /* the next RBN line */
        for (;;) {
          if (!f) {
            if (fi >= files->len) { break; }
            f = fopen(files->pdata[fi++], "r");
            if (!f) { continue; }
          }
          if (getline(&line, &cap, f) <= 0) { fclose(f); f = NULL; continue; }
          char *tab = strchr(line, '\t');
          if (!tab) { continue; }
          lt = g_ascii_strtoll(line, NULL, 10) / 1000;
          ltext = tab + 1;
          break;
        }
      }
      const gboolean have_s = si < sp->len, have_r = ltext != NULL;
      if (!have_s && !have_r) { break; }
      if (have_s && (!have_r || (gint64)g_array_index(sp, Sp, si).t <= lt)) {
        const Sp *p = &g_array_index(sp, Sp, si++);
        if (!j.clock) { j.x = skim_hd_extcmp_new_replay(out, call, (gint64)p->t); j.clock = (gint64)p->t / 60 * 60; }
        advance(&j, (gint64)p->t);
        skim_hd_extcmp_spot(j.x, p->slot, p->x, "CW", p->band, p->call, p->hz, (gint64)p->t);
        continue;
      }
      if (!j.clock) { j.x = skim_hd_extcmp_new_replay(out, call, lt); j.clock = lt / 60 * 60; }
      advance(&j, lt);
      nl++;
      if (strstr(ltext, "Connected.") || strstr(ltext, "Please enter your call")) {   /* a (re)connect */
        if (j.up) { skim_hd_extcmp_link(j.x, 0); j.up = FALSE; }
      } else if (skim_hd_extcmp_rbn_line(j.x, ltext, lt)) {
        nr++;
        if (!j.up) { skim_hd_extcmp_link(j.x, lt); j.up = TRUE; }
        j.last_line = lt;
      }
      ltext = NULL;
    }
    if (j.up) { skim_hd_extcmp_link(j.x, 0); j.up = FALSE; }   /* the session's end: a restart */
    free(line);
    g_printerr("extcmp-retro: %s: %u spots, %" G_GUINT64_FORMAT " RBN lines, %" G_GUINT64_FORMAT " RBN spots\n",
               dir, sp->len, nl, nr);
    g_ptr_array_unref(files);
    g_array_unref(sp);
    g_free(arg);
  }
  /* what the last line lets judge: the hours whose 30 min after are in */
  skim_hd_extcmp_free(j.x);
  return 0;
}

int main(int argc, char **argv) {
  int rc = 2;
  if (argc >= 2 && strcmp(argv[1], "spots") == 0) { rc = cmd_spots(argc - 2, argv + 2); }
  else if (argc >= 2 && strcmp(argv[1], "judge") == 0) { rc = cmd_judge(argc - 2, argv + 2); }
  if (rc == 2) {
    g_printerr("usage: ionospotter-extcmp-retro spots --x strict,v2,gated --scp FILE [--patterns patt3ch.lst] "
               "[--config INI] SESSION > spots.tsv\n"
               "       ionospotter-extcmp-retro judge --call CALL --out DIR SESSION=spots.tsv...\n");
  }
  return rc;
}
