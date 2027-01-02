/* prop.c — see prop.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "prop.h"

#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dxcc.h"
#include "json.h"
#include "schedule.h"

const char *const SKIM_PROP_MODE[SKIM_PROP_MODES] = { "CW", "RTTY", "FT8", "FT4", "JS8", "WSPR", "JTTY", "OHF", "NCDXF" };

#define HIST_N        30             /* openings a rank is taken against     */
#define HIST_MIN      5              /* … at least, else "learning"          */
#define KEEP_DAYS     400
#define DAY_MIN       1440
#define FULL_SHARE    0.6            /* decoded less of an opening = partial  */
#define CONTEST_X     3.0            /* calls over 3× the usual = a contest   */
#define SAVE_EVERY_S  600
#define BAND_REC      SKIM_PROP_MODES  /* a Rec's mode for the band's own line */
#define POOL_S        (30 * 86400)   /* the second rank: openings of 30 days …  */
#define POOL_MIN      10             /* … at least 10 of them, else "learning"  */
#define POOL_TIE      1.0f           /* scores a point apart or less: the same  */
#define WEIGHT_N0     20.0f          /* a mode's weight: n / (n + 20) stations  */

#define BEACON_X      10u            /* a beacon weighs as so many stations  */
#define BEACON_MIN    4u             /* heard in so many turns of an opening: heard there */

enum { F_PARTIAL = 1, F_CONTEST = 2 };

/* The beacons of one opening (an NCDXF record's): each against its own past. */
typedef struct {
  float   v[SKIM_NCDXF_N];           /* its strength (ncdxf.h), NAN = not measured */
  guint16 heard[SKIM_NCDXF_N];       /* the turns it was heard in            */
} Bcn;

typedef struct {
  guint  n;                          /* spots                                */
  double snr_sum;
  guint  snr_n;
  int    dx;                         /* DXCC index, -1 = not known           */
} CallAcc;

typedef struct {
  GHashTable *calls;                 /* call → CallAcc                       */
  guint8      act[DAY_MIN / 8];      /* the opening's minutes with a spot    */
  guint       on, spots;
  gint64      on_last;               /* the minute last counted on           */
} ModeAcc;

typedef struct {
  char    name[24];
  gboolean night;
  gint64  open_t, next;              /* this opening began / closes          */
  ModeAcc m[SKIM_PROP_MODES];
} PBand;

typedef struct {
  gint64 t;                          /* the close                            */
  guint8 band, mode, flags;
  guint16 on, act, len, dxcc;
  guint32 calls, spots;
  float  snr, km, idx;               /* idx: the mean of its ranks (kept)    */
  float  q;                          /* the index shown: idx ranked once more
                                      * among its kind's openings (pool_fill;
                                      * worked out, never kept)              */
  float  w;                          /* a mode's weight in its band's score
                                      * (mode_weight; worked out, never kept) */
  guint  bcn;                        /* an NCDXF record's beacons: p->bcn's index + 1, 0 = none */
} Rec;

struct _SkimHdProp {
  GMutex     lock;
  PBand     *band;
  guint      nb;
  gboolean   has_loc;
  double     lat, lon;
  char      *dir;
  GArray    *hist;                   /* Rec, oldest first                    */
  GArray    *bcn;                    /* Bcn, the NCDXF records'              */
  SkimHdPropBeaconsCb beacons;
  gpointer   beacons_user;
  gint64     saved;
};

/* ---- the DXCCs' points ------------------------------------------------------------ */

static GOnce dx_once = G_ONCE_INIT;
static GHashTable *dx_idx;           /* prefix → index + 1                   */
static double *dx_lat, *dx_lon;

static gpointer dx_init(gpointer u) {
  (void)u;
  const guint n = skim_hd_dxcc_count();
  dx_idx = g_hash_table_new(g_str_hash, g_str_equal);
  dx_lat = g_new0(double, n + 1);
  dx_lon = g_new0(double, n + 1);
  for (guint i = 0; i < n; i++) {
    const char *pre, *name;
    if (skim_hd_dxcc_nth(i, &pre, &name, &dx_lat[i], &dx_lon[i]) && !g_hash_table_contains(dx_idx, pre)) {
      g_hash_table_insert(dx_idx, (gpointer)pre, GUINT_TO_POINTER(i + 1));
    }
  }
  return NULL;
}

static int dx_of(const char *call) {
  g_once(&dx_once, dx_init, NULL);
  const char *pre, *name;
  if (!skim_hd_dxcc_find(call, &pre, &name)) { return -1; }
  return (int)GPOINTER_TO_UINT(g_hash_table_lookup(dx_idx, pre)) - 1;
}

static double km_between(double la1, double lo1, double la2, double lo2) {
  const double r = G_PI / 180.0;
  const double a = sin((la2 - la1) * r / 2), b = sin((lo2 - lo1) * r / 2);
  const double h = a * a + cos(la1 * r) * cos(la2 * r) * b * b;
  return 2 * 6371.0 * asin(sqrt(MIN(1.0, h)));
}

/* ---- the clock ------------------------------------------------------------------- */

static gint64 close_on(const SkimHdProp *p, const PBand *b, gint64 day0) {
  int rise = 360, set = 1080;
  if (p->has_loc) {
    skim_sun_times(day0 + 43200, p->lat, p->lon, &rise, &set);
    if (set <= rise || set - rise >= DAY_MIN) { rise = 360; set = 1080; }   /* polar */
  }
  return day0 + (gint64)((b->night ? rise : set) + 60) * 60;
}

/* the first close after t */
static gint64 next_close(const SkimHdProp *p, const PBand *b, gint64 t) {
  const gint64 day0 = t - ((t % 86400) + 86400) % 86400;
  gint64 best = G_MAXINT64;
  for (int d = -1; d <= 2; d++) {
    const gint64 c = close_on(p, b, day0 + d * 86400);
    if (c > t && c < best) { best = c; }
  }
  return best;
}

/* ---- numbers --------------------------------------------------------------------- */

static int cmp_f(const void *a, const void *b) {
  const float x = *(const float *)a, y = *(const float *)b;
  return x < y ? -1 : x > y;
}

static float median(float *v, guint n) {
  if (!n) { return NAN; }
  qsort(v, n, sizeof(float), cmp_f);
  return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

/* x's rank among v: 0 … 100 (ties count half) */
static double pct(double x, const float *v, guint n) {
  guint lt = 0, eq = 0;
  for (guint i = 0; i < n; i++) {
    if (v[i] < x - 1e-6) { lt++; }
    else if (fabs(v[i] - x) <= 1e-6) { eq++; }
  }
  return n ? 100.0 * (lt + 0.5 * eq) / n : NAN;
}

int skim_hd_prop_cat(double idx) {
  if (!isfinite(idx)) { return 0; }
  return idx < 20 ? 1 : idx < 40 ? 2 : idx < 60 ? 3 : idx < 80 ? 4 : 5;
}

static int mode_of(const char *mode) {
  for (int k = 0; mode && k < SKIM_PROP_MODES; k++) {
    if (g_ascii_strcasecmp(mode, SKIM_PROP_MODE[k]) == 0) { return k; }
  }
  return -1;
}

static guint popcount(const guint8 *a, gsize n) {
  guint c = 0;
  for (gsize i = 0; i < n; i++) { c += (guint)__builtin_popcount(a[i]); }
  return c;
}

/* ---- the history ----------------------------------------------------------------- */

static char *path_of(const SkimHdProp *p, const char *file) {
  return p->dir ? g_build_filename(p->dir, file, NULL) : NULL;
}

static int band_of(const SkimHdProp *p, const char *name) {
  for (guint i = 0; i < p->nb; i++) {
    if (strcmp(p->band[i].name, name) == 0) { return (int)i; }
  }
  return -1;
}

static void rec_line(GString *o, const SkimHdProp *p, const Rec *r) {
  g_string_append_printf(o, "%" G_GINT64_FORMAT "\t%s\t%s\t%u\t%u\t%u\t%u\t%u\t%.1f\t%.0f\t%u\t%u\t%.1f\n",
                         r->t, p->band[r->band].name, r->mode == BAND_REC ? "*" : SKIM_PROP_MODE[r->mode],
                         r->on, r->act, r->len, r->calls, r->spots, r->snr, r->km, r->dxcc, r->flags, r->idx);
  if (!r->bcn) { return; }
  const Bcn *b = &g_array_index(p->bcn, Bcn, r->bcn - 1);
  o->str[o->len - 1] = '\t';                     /* one column more: heard:strength of each beacon */
  for (guint i = 0; i < SKIM_NCDXF_N; i++) {
    if (i) { g_string_append_c(o, ','); }
    if (isfinite(b->v[i])) { g_string_append_printf(o, "%u:%.2f", b->heard[i], b->v[i]); } else { g_string_append_c(o, '-'); }
  }
  g_string_append_c(o, '\n');
}

static guint bcn_read(SkimHdProp *p, const char *s) {
  Bcn b;
  char **f = g_strsplit(s, ",", -1);
  const guint n = g_strv_length(f);
  for (guint i = 0; i < SKIM_NCDXF_N; i++) {
    const char *c = i < n ? strchr(f[i], ':') : NULL;
    b.heard[i] = c ? (guint16)atoi(f[i]) : 0;
    b.v[i] = c ? (float)g_ascii_strtod(c + 1, NULL) : NAN;
  }
  g_strfreev(f);
  g_array_append_val(p->bcn, b);
  return p->bcn->len;
}

static void hist_load(SkimHdProp *p, gint64 now) {
  char *path = path_of(p, "prop-hist.tsv"), *text = NULL;
  if (!path || !g_file_get_contents(path, &text, NULL, NULL)) { g_free(path); return; }
  char **lines = g_strsplit(text, "\n", -1);
  gboolean dropped = FALSE;
  for (char **l = lines; *l; l++) {
    if (!**l || **l == '#') { continue; }
    char **f = g_strsplit(*l, "\t", -1);
    if (g_strv_length(f) >= 13) {
      Rec r = { 0 };
      r.t = g_ascii_strtoll(f[0], NULL, 10);
      const int b = band_of(p, f[1]);
      const int m = strcmp(f[2], "*") == 0 ? BAND_REC : mode_of(f[2]);
      if (b >= 0 && m >= 0 && r.t > now - (gint64)KEEP_DAYS * 86400) {
        r.band = (guint8)b;
        r.mode = (guint8)m;
        r.on = (guint16)atoi(f[3]);
        r.act = (guint16)atoi(f[4]);
        r.len = (guint16)atoi(f[5]);
        r.calls = (guint32)atoi(f[6]);
        r.spots = (guint32)atoi(f[7]);
        r.snr = (float)g_ascii_strtod(f[8], NULL);
        r.km = (float)g_ascii_strtod(f[9], NULL);
        r.dxcc = (guint16)atoi(f[10]);
        r.flags = (guint8)atoi(f[11]);
        r.idx = (float)g_ascii_strtod(f[12], NULL);
        if (m == SKIM_PROP_NCDXF) { r.bcn = bcn_read(p, f[13] ? f[13] : ""); }
        g_array_append_val(p->hist, r);
      } else {
        dropped = TRUE;      /* too old — a band no longer received stays out too */
      }
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(text);
  if (dropped) {                                 /* the file without them        */
    GString *o = g_string_new("# t\tband\tmode\ton\tact\tlen\tcalls\tspots\tsnr\tkm\tdxcc\tflags\tidx\n");
    for (guint i = 0; i < p->hist->len; i++) { rec_line(o, p, &g_array_index(p->hist, Rec, i)); }
    g_file_set_contents(path, o->str, (gssize)o->len, NULL);
    g_string_free(o, TRUE);
  }
  g_free(path);
}

static void hist_append(SkimHdProp *p, const Rec *recs, guint n) {
  char *path = path_of(p, "prop-hist.tsv");
  if (!path) { return; }
  const gboolean fresh = !g_file_test(path, G_FILE_TEST_EXISTS);
  FILE *f = g_fopen(path, "a");
  if (f) {
    if (fresh) { fputs("# t\tband\tmode\ton\tact\tlen\tcalls\tspots\tsnr\tkm\tdxcc\tflags\tidx\n", f); }
    GString *o = g_string_new(NULL);
    for (guint i = 0; i < n; i++) { rec_line(o, p, &recs[i]); }
    fputs(o->str, f);
    g_string_free(o, TRUE);
    fclose(f);
  }
  g_free(path);
}

/* the share of the minutes a mode decoded that had a spot, in steps of half a
 * per cent: an opening's length moves with the sun a minute a day, and 601 of
 * 1440 minutes against 601 of 1441 ranked as 100 against 0 — the second rank
 * (pool_fill) made such a hair a fifth apart */
static float act_share(guint act, guint on) {
  return on ? rintf(200.0f * (float)act / (float)on) / 200.0f : 0.0f;
}

/* the last HIST_N full openings of band × mode, metric by metric */
typedef struct { float calls[HIST_N], snr[HIST_N], km[HIST_N], dxcc[HIST_N], act[HIST_N]; guint n, nsnr, nkm; } Past;

static void past_of(const SkimHdProp *p, guint band, guint mode, Past *o) {
  memset(o, 0, sizeof(*o));
  for (guint i = p->hist->len; i-- > 0 && o->n < HIST_N;) {
    const Rec *r = &g_array_index(p->hist, Rec, i);
    if (r->band != band || r->mode != mode || (r->flags & F_PARTIAL)) { continue; }
    o->calls[o->n] = (float)r->calls;
    o->dxcc[o->n] = r->dxcc;
    o->act[o->n] = act_share(r->act, r->on);
    if (isfinite(r->snr)) { o->snr[o->nsnr++] = r->snr; }
    if (isfinite(r->km)) { o->km[o->nkm++] = r->km; }
    o->n++;
  }
}

/* ---- the band's score: its modes weighted ---------------------------------------- */

/* A mode's weight in its band's score (Dan, 2026-12-22: "uprav váhu módů
 * podle počtu stanic"): by the stations it usually hears on the band — the
 * median of its last full openings, the same `usual` a contest is judged by;
 * never this opening's own count, or a mode having a poor opening would weigh
 * less for it. n / (n + 20): a mode heard by one or two stations hardly
 * counts (its ranks are noise — hra3's 17 m: JS8, one station, ranked 72),
 * 20 stations count half, from about a hundred the modes count alike, so
 * FT8's thousands still do not drown CW's hundreds. */
static float mode_weight(float usual) {
  return usual > 0 ? usual / (usual + WEIGHT_N0) : 0.0f;
}

/* The beacons count by how many of them are usually heard, each as BEACON_X
 * stations: two heard weigh as twenty stations of a mode, ten as a hundred —
 * there are eighteen in all, but each is the same transmitter at the same
 * power every three minutes, where a station is on the air when it likes. */
static guint stations_of(const Rec *r) { return r->mode == SKIM_PROP_NCDXF ? r->calls * BEACON_X : r->calls; }

/* The band's score from its n mode records: their scores weighted, the full
 * ones when there are any; where none weighs anything (no mode usually hears
 * a station), their plain mean. */
static float band_score(const Rec *m, guint n) {
  gboolean full = FALSE;
  for (guint i = 0; i < n; i++) { full |= isfinite(m[i].idx) && !(m[i].flags & F_PARTIAL); }
  double sw = 0, s = 0, sp = 0;
  guint np = 0;
  for (guint i = 0; i < n; i++) {
    if (!isfinite(m[i].idx) || (full && (m[i].flags & F_PARTIAL))) { continue; }
    sw += m[i].w;
    s += (double)m[i].w * m[i].idx;
    sp += m[i].idx;
    np++;
  }
  const double v = sw > 0 ? s / sw : np ? sp / np : NAN;
  return isfinite(v) ? rintf((float)v * 10.0f) / 10.0f : NAN;   /* to 0.1, as the file keeps it */
}

/* The history read back: each mode record's weight as it was at its close
 * (the band × mode's last HIST_N full openings before it, in the order kept,
 * as past_of saw them) and each band line's score again from its modes — the
 * lines kept from before the weights were plain means, and the 30 days the
 * second rank looks back over must not mix the two. */
typedef struct { float c[HIST_N]; guint n, pos; } CallRing;

static void weights_fill(SkimHdProp *p) {
  CallRing *rg = g_new0(CallRing, (gsize)MAX(p->nb, 1u) * SKIM_PROP_MODES);
  for (guint i = 0; i < p->hist->len; i++) {
    Rec *r = &g_array_index(p->hist, Rec, i);
    if (r->mode != BAND_REC) {
      CallRing *c = &rg[(gsize)r->band * SKIM_PROP_MODES + r->mode];
      float tmp[HIST_N];
      memcpy(tmp, c->c, sizeof(float) * c->n);
      r->w = c->n >= HIST_MIN ? mode_weight(median(tmp, c->n)) : 0.0f;
      if (!(r->flags & F_PARTIAL)) {
        c->c[c->pos] = (float)stations_of(r);
        c->pos = (c->pos + 1) % HIST_N;
        c->n = MIN(c->n + 1, (guint)HIST_N);
      }
      continue;
    }
    guint j = i;                                 /* its modes: the records just before */
    while (j > 0) {
      const Rec *m = &g_array_index(p->hist, Rec, j - 1);
      if (m->t != r->t || m->band != r->band || m->mode == BAND_REC) { break; }
      j--;
    }
    if (j < i) { r->idx = band_score(&g_array_index(p->hist, Rec, j), i - j); }
  }
  g_free(rg);
}

/* ---- the second rank: the fifths ------------------------------------------------- */

/* A mean of 3–5 ranks a mode, and the band's mean over its modes, stays near
 * 50 by itself — hra3's first two weeks lay 26–63 on every band, so poor
 * (< 20) and excellent (> 80) were never reached (Dan, 2026-12-22: "předělej
 * kategorie na pětiny"). The index shown is that score ranked once more:
 * a band's line among the lines of ALL bands, a mode among the same mode on
 * all bands, of the 30 days before it (each score is against its own band's
 * usual already, so they compare) — 0 … 100 spread evenly, the categories
 * fifths. The full openings are the reference, a partial one is ranked
 * against them; under POOL_MIN of them: none yet ("learning"). Scores within
 * POOL_TIE of each other count as the same (half each, as a rank's ties): a
 * step of one measure of one mode moves a score ~0.7, and a mode that does
 * not change drifted 48.9 → 49.3 — ranked as it was, a fifth apart. Only what
 * came before counts, so an index never changes once given; worked out for
 * the records from `from` on (all of them as the history is read). */
typedef struct { gint64 t; float v; } PoolEnt;

static int pool_cmp(const void *a, const void *b) {
  const gint64 x = ((const PoolEnt *)a)->t, y = ((const PoolEnt *)b)->t;
  return x < y ? -1 : x > y;
}

static guint pool_lb(const PoolEnt *e, guint n, gint64 key) {   /* the first at or after key */
  guint lo = 0, hi = n;
  while (lo < hi) {
    const guint mid = lo + (hi - lo) / 2;
    if (e[mid].t < key) { lo = mid + 1; } else { hi = mid; }
  }
  return lo;
}

static void pool_fill(SkimHdProp *p, guint from) {
  const guint n = p->hist->len;
  PoolEnt *e = g_new(PoolEnt, n + 1);
  for (guint kind = 0; kind <= BAND_REC; kind++) {   /* each mode, then the bands' lines */
    gboolean any = FALSE;
    for (guint i = from; i < n && !any; i++) { any = g_array_index(p->hist, Rec, i).mode == kind; }
    if (!any) { continue; }
    guint ne = 0;
    for (guint i = 0; i < n; i++) {
      const Rec *r = &g_array_index(p->hist, Rec, i);
      if (r->mode == kind && !(r->flags & F_PARTIAL) && isfinite(r->idx)) { e[ne++] = (PoolEnt){ r->t, r->idx }; }
    }
    qsort(e, ne, sizeof(*e), pool_cmp);
    for (guint i = from; i < n; i++) {
      Rec *r = &g_array_index(p->hist, Rec, i);
      if (r->mode != kind) { continue; }
      r->q = NAN;
      if (!isfinite(r->idx)) { continue; }
      const guint a = pool_lb(e, ne, r->t - POOL_S), z = pool_lb(e, ne, r->t);
      if (z - a < POOL_MIN) { continue; }
      guint lt = 0, eq = 0;
      for (guint j = a; j < z; j++) {
        if (e[j].v < r->idx - POOL_TIE - 1e-4f) { lt++; } else if (fabsf(e[j].v - r->idx) <= POOL_TIE + 1e-4f) { eq++; }
      }
      r->q = (float)(100.0 * (lt + 0.5 * eq) / (z - a));
    }
  }
  g_free(e);
}

/* ---- an opening closes ----------------------------------------------------------- */

static void acc_reset(ModeAcc *m) {
  g_hash_table_remove_all(m->calls);
  memset(m->act, 0, sizeof(m->act));
  m->on = m->spots = 0;
}

/* The beacons over [t0, t1), if anything was measured: the record's numbers. */
static gboolean bcn_rec(const SkimHdNcdxfOpening *e, Rec *r, Bcn *b) {
  float snr[SKIM_NCDXF_N], km[SKIM_NCDXF_N];
  guint ns = 0, nk = 0, turns = 0;
  r->on = (guint16)MIN(e->cycles * SKIM_NCDXF_CYCLE_S / 60, 65535u);
  for (guint i = 0; i < SKIM_NCDXF_N; i++) {
    b->v[i] = NAN;
    b->heard[i] = 0;
    if (!e->b[i].n) { continue; }
    b->v[i] = (float)e->b[i].strength;
    b->heard[i] = (guint16)MIN(e->b[i].heard, 65535u);
    turns += e->b[i].n;
    r->spots += e->b[i].heard;
    if (e->b[i].heard < BEACON_MIN) { continue; }
    r->calls++;
    if (isfinite(e->b[i].snr)) { snr[ns++] = (float)e->b[i].snr; }
    if (isfinite(e->b[i].km)) { km[nk++] = (float)e->b[i].km; }
  }
  r->act = (guint16)(turns ? (r->on * r->spots + turns / 2) / turns : 0);   /* the share of the turns heard */
  r->snr = median(snr, ns);
  r->km = median(km, nk);
  return turns > 0;
}

/* Each beacon's strength ranked against its own in the band's last full
 * openings, and of these ranks the weighted median, the weights the turns each
 * is usually heard in. The median and not the mean: a beacon that broke down or
 * came back looks like a band that closed or opened, nobody here can tell them
 * apart (NCDXF's list would, but nothing may hang on the internet), and it is
 * one among the many. What a beacon sends is the same in a contest. Too few
 * openings: NAN. */
typedef struct { float x; double w; } Rank;

static int cmp_rank(const void *a, const void *b) {
  const float x = ((const Rank *)a)->x, y = ((const Rank *)b)->x;
  return x < y ? -1 : x > y;
}

static float bcn_idx(const SkimHdProp *p, guint band, const Bcn *b) {
  float v[SKIM_NCDXF_N][HIST_N];
  guint n[SKIM_NCDXF_N] = { 0 }, heard[SKIM_NCDXF_N] = { 0 }, seen = 0;
  for (guint i = p->hist->len; i-- > 0 && seen < HIST_N;) {
    const Rec *r = &g_array_index(p->hist, Rec, i);
    if (r->band != band || r->mode != SKIM_PROP_NCDXF || (r->flags & F_PARTIAL) || !r->bcn) { continue; }
    const Bcn *o = &g_array_index(p->bcn, Bcn, r->bcn - 1);
    for (guint k = 0; k < SKIM_NCDXF_N; k++) {
      if (isfinite(o->v[k])) { v[k][n[k]++] = o->v[k]; heard[k] += o->heard[k]; }
    }
    seen++;
  }
  Rank r[SKIM_NCDXF_N];
  guint nr = 0;
  double sw = 0;
  for (guint k = 0; k < SKIM_NCDXF_N; k++) {
    if (!isfinite(b->v[k]) || n[k] < HIST_MIN) { continue; }
    r[nr] = (Rank){ (float)pct(b->v[k], v[k], n[k]), mode_weight((float)heard[k] / (float)n[k]) };
    sw += r[nr++].w;
  }
  if (!nr) { return NAN; }
  if (!(sw > 0)) {                               /* none of them is ever heard: all alike */
    for (guint i = 0; i < nr; i++) { r[i].w = 1; }
    sw = nr;
  }
  qsort(r, nr, sizeof *r, cmp_rank);
  /* where half the weight lies; between two when it lies there exactly */
  double c = 0, x = r[nr - 1].x;
  for (guint i = 0; i < nr; i++) {
    c += r[i].w;
    if (c < sw / 2 - 1e-9) { continue; }
    guint j = i;
    if (c <= sw / 2 + 1e-9) { for (j = i + 1; j < nr - 1 && !(r[j].w > 0);) { j++; } j = MIN(j, nr - 1); }
    x = 0.5 * (r[i].x + r[j].x);
    break;
  }
  return rintf((float)x * 10.0f) / 10.0f;
}

static void finish(SkimHdProp *p, guint bi, gint64 tc) {
  PBand *b = &p->band[bi];
  const guint len = (guint)CLAMP((tc - b->open_t) / 60, 1, 65535);
  Rec recs[SKIM_PROP_MODES + 1];
  guint nr = 0, npart = 0;
  guint8 bflags = 0;
  for (guint k = 0; k < SKIM_PROP_MODES; k++) {
    ModeAcc *m = &b->m[k];
    const guint act = popcount(m->act, sizeof(m->act));
    if (!m->on && !m->spots) { continue; }
    Rec r = { .t = tc, .band = (guint8)bi, .mode = (guint8)k, .len = (guint16)len };
    r.on = (guint16)MIN(MAX(m->on, act), 65535u);
    r.act = (guint16)act;
    r.spots = m->spots;
    r.calls = g_hash_table_size(m->calls);
    /* each call once: its mean SNR (heard twice — else every call), its DXCC's distance */
    float *snr2 = g_new(float, r.calls + 1), *snr1 = g_new(float, r.calls + 1), *km = g_new(float, r.calls + 1);
    guint n2 = 0, n1 = 0, nk = 0;
    GHashTable *dxs = g_hash_table_new(g_direct_hash, g_direct_equal);
    GHashTableIter it;
    gpointer key, val;
    g_hash_table_iter_init(&it, m->calls);
    while (g_hash_table_iter_next(&it, &key, &val)) {
      const CallAcc *c = val;
      if (c->snr_n) {
        const float s = (float)(c->snr_sum / c->snr_n);
        snr1[n1++] = s;
        if (c->n >= 2) { snr2[n2++] = s; }
      }
      if (c->dx >= 0) {
        g_hash_table_add(dxs, GINT_TO_POINTER(c->dx + 1));
        if (p->has_loc) { km[nk++] = (float)km_between(p->lat, p->lon, dx_lat[c->dx], dx_lon[c->dx]); }
      }
    }
    r.snr = n2 >= 3 ? median(snr2, n2) : median(snr1, n1);
    r.km = median(km, nk);
    r.dxcc = (guint16)MIN(g_hash_table_size(dxs), 65535u);
    g_hash_table_unref(dxs);
    g_free(snr2); g_free(snr1); g_free(km);
    if (r.on < FULL_SHARE * MAX(len, DAY_MIN - 60)) { r.flags |= F_PARTIAL; }
    /* its ranks against the same band and mode's last full openings */
    Past h;
    past_of(p, bi, k, &h);
    r.idx = NAN;
    if (h.n >= HIST_MIN) {
      float tmp[HIST_N];
      memcpy(tmp, h.calls, sizeof(float) * h.n);
      const float usual = median(tmp, h.n);
      r.w = mode_weight(usual);
      if (usual >= 5 && r.calls > CONTEST_X * usual) { r.flags |= F_CONTEST; }
      double s = 0;
      guint ns = 0;
      if (!(r.flags & F_CONTEST)) {
        s += pct(r.calls, h.calls, h.n);
        s += pct(r.dxcc, h.dxcc, h.n);
        s += pct(act_share(r.act, r.on), h.act, h.n);
        ns += 3;
      }
      if (isfinite(r.snr) && h.nsnr >= HIST_MIN) { s += pct(r.snr, h.snr, h.nsnr); ns++; }
      if (isfinite(r.km) && h.nkm >= HIST_MIN) { s += pct(r.km, h.km, h.nkm); ns++; }
      if (ns) { r.idx = rintf((float)(s / ns) * 10.0f) / 10.0f; }   /* to 0.1, as the file keeps it */
    }
    if (r.flags & F_PARTIAL) { npart++; }
    if (r.flags & F_CONTEST) { bflags |= F_CONTEST; }
    recs[nr++] = r;
  }
  SkimHdNcdxfOpening e;
  if (p->beacons && p->beacons(bi, b->open_t, tc, &e, p->beacons_user)) {
    Rec r = { .t = tc, .band = (guint8)bi, .mode = SKIM_PROP_NCDXF, .len = (guint16)len };
    Bcn x;
    if (bcn_rec(&e, &r, &x)) {
      if (r.on < FULL_SHARE * MAX(len, DAY_MIN - 60)) { r.flags |= F_PARTIAL; npart++; }
      r.idx = bcn_idx(p, bi, &x);
      Past h;
      past_of(p, bi, SKIM_PROP_NCDXF, &h);
      r.w = h.n >= HIST_MIN ? mode_weight(BEACON_X * median(h.calls, h.n)) : 0.0f;
      g_array_append_val(p->bcn, x);
      r.bcn = p->bcn->len;
      recs[nr++] = r;
    }
  }
  for (guint k = 0; k < SKIM_PROP_MODES; k++) { acc_reset(&b->m[k]); }
  if (!nr) { return; }
  Rec br = { .t = tc, .band = (guint8)bi, .mode = BAND_REC, .len = (guint16)len, .flags = bflags };
  if (npart == nr) { br.flags |= F_PARTIAL; }
  /* the band: its modes' scores, each normalised on its own and weighted by
   * the stations it usually hears — the full ones when there are any */
  br.idx = band_score(recs, nr);
  for (guint i = 0; i < nr; i++) {
    br.on = MAX(br.on, recs[i].on);
    br.act = MAX(br.act, recs[i].act);
    if (recs[i].mode == SKIM_PROP_NCDXF) { continue; }   /* no stations, no spots */
    br.calls += recs[i].calls;
    br.spots += recs[i].spots;
  }
  br.snr = br.km = NAN;
  recs[nr++] = br;
  /* every score to 0.1 as the file keeps it (%.1f): read back after a restart,
   * the band's score and the second rank come out as they were */
  g_array_append_vals(p->hist, recs, nr);
  pool_fill(p, p->hist->len - nr);
  hist_append(p, recs, nr);
}

/* ---- the opening running now, kept over a restart -------------------------------- */

static void acc_save(SkimHdProp *p) {
  char *path = path_of(p, "prop-acc.tsv");
  if (!path) { return; }
  GString *o = g_string_new("# the openings running now (prop.c)\n");
  for (guint i = 0; i < p->nb; i++) {
    const PBand *b = &p->band[i];
    g_string_append_printf(o, "B\t%s\t%" G_GINT64_FORMAT "\t%" G_GINT64_FORMAT "\n", b->name, b->open_t, b->next);
    for (guint k = 0; k < SKIM_PROP_MODES; k++) {
      const ModeAcc *m = &b->m[k];
      if (!m->on && !m->spots) { continue; }
      g_string_append_printf(o, "M\t%s\t%s\t%u\t%u\t", b->name, SKIM_PROP_MODE[k], m->on, m->spots);
      for (gsize j = 0; j < sizeof(m->act); j++) { g_string_append_printf(o, "%02x", m->act[j]); }
      g_string_append_c(o, '\n');
      GHashTableIter it;
      gpointer key, val;
      g_hash_table_iter_init(&it, m->calls);
      while (g_hash_table_iter_next(&it, &key, &val)) {
        const CallAcc *c = val;
        g_string_append_printf(o, "C\t%s\t%s\t%s\t%u\t%.1f\t%u\n", b->name, SKIM_PROP_MODE[k], (const char *)key,
                               c->n, c->snr_sum, c->snr_n);
      }
    }
  }
  g_file_set_contents(path, o->str, (gssize)o->len, NULL);
  g_string_free(o, TRUE);
  g_free(path);
}

static void acc_load(SkimHdProp *p) {
  char *path = path_of(p, "prop-acc.tsv"), *text = NULL;
  if (!path || !g_file_get_contents(path, &text, NULL, NULL)) { g_free(path); return; }
  char **lines = g_strsplit(text, "\n", -1);
  for (char **l = lines; *l; l++) {
    char **f = g_strsplit(*l, "\t", -1);
    const guint nf = g_strv_length(f);
    const int b = nf >= 2 ? band_of(p, f[1]) : -1;
    if (b >= 0 && f[0][0] == 'B' && nf >= 4) {
      const gint64 o = g_ascii_strtoll(f[2], NULL, 10), n = g_ascii_strtoll(f[3], NULL, 10);
      if (o > 0 && n > o) { p->band[b].open_t = o; p->band[b].next = n; }
    } else if (b >= 0 && f[0][0] == 'M' && nf >= 6 && mode_of(f[2]) >= 0) {
      ModeAcc *m = &p->band[b].m[mode_of(f[2])];
      m->on = (guint)atoi(f[3]);
      m->spots = (guint)atoi(f[4]);
      for (gsize j = 0; j < sizeof(m->act) && f[5][2 * j] && f[5][2 * j + 1]; j++) {
        char hx[3] = { f[5][2 * j], f[5][2 * j + 1], 0 };
        m->act[j] = (guint8)strtoul(hx, NULL, 16);
      }
    } else if (b >= 0 && f[0][0] == 'C' && nf >= 7 && mode_of(f[2]) >= 0) {
      ModeAcc *m = &p->band[b].m[mode_of(f[2])];
      CallAcc *c = g_new0(CallAcc, 1);
      c->n = (guint)atoi(f[4]);
      c->snr_sum = g_ascii_strtod(f[5], NULL);
      c->snr_n = (guint)atoi(f[6]);
      c->dx = dx_of(f[3]);
      g_hash_table_replace(m->calls, g_strdup(f[3]), c);
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(text);
  g_free(path);
}

/* ---- the API --------------------------------------------------------------------- */

SkimHdProp *skim_hd_prop_new(const char *const *names, const double *centre_hz, guint nb,
                             gboolean has_loc, double lat, double lon, const char *dir, gint64 now) {
  SkimHdProp *p = g_new0(SkimHdProp, 1);
  g_mutex_init(&p->lock);
  p->nb = MIN(nb, 255u);
  p->band = g_new0(PBand, p->nb ? p->nb : 1);
  p->has_loc = has_loc;
  p->lat = lat;
  p->lon = lon;
  p->dir = g_strdup(dir);
  p->hist = g_array_new(FALSE, FALSE, sizeof(Rec));
  p->bcn = g_array_new(FALSE, FALSE, sizeof(Bcn));
  p->saved = now;
  if (dir) { g_mkdir_with_parents(dir, 0755); }
  for (guint i = 0; i < p->nb; i++) {
    PBand *b = &p->band[i];
    g_strlcpy(b->name, names[i], sizeof(b->name));
    b->night = centre_hz[i] < 13e6;              /* 160 … 30 m: night bands     */
    for (guint k = 0; k < SKIM_PROP_MODES; k++) {
      b->m[k].calls = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    }
  }
  hist_load(p, now);
  weights_fill(p);
  pool_fill(p, 0);
  acc_load(p);
  for (guint i = 0; i < p->nb; i++) {
    PBand *b = &p->band[i];
    if (!b->next) { b->open_t = now; b->next = next_close(p, b, now); }
  }
  return p;
}

void skim_hd_prop_free(SkimHdProp *p) {
  if (!p) { return; }
  acc_save(p);
  for (guint i = 0; i < p->nb; i++) {
    for (guint k = 0; k < SKIM_PROP_MODES; k++) { g_hash_table_unref(p->band[i].m[k].calls); }
  }
  g_array_unref(p->hist);
  g_array_unref(p->bcn);
  g_free(p->band);
  g_free(p->dir);
  g_mutex_clear(&p->lock);
  g_free(p);
}

void skim_hd_prop_set_beacons(SkimHdProp *p, SkimHdPropBeaconsCb cb, gpointer user) {
  if (!p) { return; }
  g_mutex_lock(&p->lock);
  p->beacons = cb;
  p->beacons_user = user;
  g_mutex_unlock(&p->lock);
}

void skim_hd_prop_spot(SkimHdProp *p, gint64 t, guint band, const char *mode, const char *call,
                       double snr_db) {
  const int k = mode_of(mode);
  if (!p || band >= p->nb || k < 0 || k == SKIM_PROP_NCDXF || !call || !call[0]) { return; }
  const int dx = dx_of(call);                    /* outside the lock: a map lookup */
  g_mutex_lock(&p->lock);
  PBand *b = &p->band[band];
  ModeAcc *m = &b->m[k];
  CallAcc *c = g_hash_table_lookup(m->calls, call);
  if (!c) {
    c = g_new0(CallAcc, 1);
    c->dx = dx;
    g_hash_table_insert(m->calls, g_strdup(call), c);
  }
  c->n++;
  if (isfinite(snr_db) && snr_db > -60 && snr_db < 90) { c->snr_sum += snr_db; c->snr_n++; }
  m->spots++;
  const gint64 mi = (t - b->open_t) / 60;
  if (mi >= 0) { m->act[(mi % DAY_MIN) / 8] |= (guint8)(1u << (mi % 8)); }
  g_mutex_unlock(&p->lock);
}

void skim_hd_prop_minute(SkimHdProp *p, gint64 t, const guint *on) {
  if (!p) { return; }
  g_mutex_lock(&p->lock);
  for (guint i = 0; i < p->nb; i++) {
    PBand *b = &p->band[i];
    for (int guard = 0; t >= b->next && guard < 1000; guard++) {   /* one close, or the ones missed */
      finish(p, i, b->next);
      b->open_t = b->next;
      b->next = next_close(p, b, b->next);
    }
    for (guint k = 0; on && k < SKIM_PROP_NCDXF; k++) {
      ModeAcc *m = &b->m[k];
      if ((on[i] & (1u << k)) && t / 60 != m->on_last) {
        m->on++;
        m->on_last = t / 60;
      }
    }
  }
  if (t - p->saved >= SAVE_EVERY_S) {
    p->saved = t;
    acc_save(p);
  }
  g_mutex_unlock(&p->lock);
}

static void jnum(GString *o, double v, int prec) {
  if (isfinite(v)) { g_string_append_printf(o, "%.*f", prec, v); } else { g_string_append(o, "null"); }
}

static const Rec *last_band_rec(const SkimHdProp *p, guint band) {
  for (guint i = p->hist->len; i-- > 0;) {
    const Rec *r = &g_array_index(p->hist, Rec, i);
    if (r->band == band && r->mode == BAND_REC) { return r; }
  }
  return NULL;
}

char *skim_hd_prop_band_json(SkimHdProp *p, guint band) {
  if (!p || band >= p->nb) { return g_strdup("null"); }
  g_mutex_lock(&p->lock);
  const PBand *b = &p->band[band];
  const Rec *r = last_band_rec(p, band);
  guint n = 0;
  for (guint i = 0; i < p->hist->len; i++) {
    const Rec *x = &g_array_index(p->hist, Rec, i);
    if (x->band == band && x->mode == BAND_REC && !(x->flags & F_PARTIAL)) { n++; }
  }
  GString *o = g_string_new("{\"idx\":");
  jnum(o, r ? r->q : NAN, 1);
  g_string_append(o, ",\"raw\":");
  jnum(o, r ? r->idx : NAN, 1);
  g_string_append_printf(o, ",\"cat\":%d,\"t\":%" G_GINT64_FORMAT ",\"n\":%u,\"partial\":%s,\"contest\":%s,"
                         "\"night\":%s,\"next\":%" G_GINT64_FORMAT "}",
                         r ? skim_hd_prop_cat(r->q) : 0, r ? r->t : 0, n,
                         r && (r->flags & F_PARTIAL) ? "true" : "false",
                         r && (r->flags & F_CONTEST) ? "true" : "false", b->night ? "true" : "false", b->next);
  g_mutex_unlock(&p->lock);
  return g_string_free(o, FALSE);
}

static void rec_json(GString *o, const Rec *r) {
  g_string_append(o, "{\"idx\":");
  jnum(o, r->q, 1);
  g_string_append(o, ",\"raw\":");
  jnum(o, r->idx, 1);
  g_string_append(o, ",\"w\":");
  jnum(o, r->w, 3);
  g_string_append_printf(o, ",\"calls\":%u,\"spots\":%u,\"snr\":", r->calls, r->spots);
  jnum(o, r->snr, 1);
  g_string_append(o, ",\"km\":");
  jnum(o, r->km, 0);
  g_string_append_printf(o, ",\"dxcc\":%u,\"act\":%u,\"on\":%u,\"partial\":%s,\"contest\":%s}", r->dxcc, r->act, r->on,
                         (r->flags & F_PARTIAL) ? "true" : "false", (r->flags & F_CONTEST) ? "true" : "false");
}

char *skim_hd_prop_hist_json(SkimHdProp *p, const char *band, guint days) {
  if (!p || !band) { return NULL; }
  g_mutex_lock(&p->lock);
  const int bi = band_of(p, band);
  if (bi < 0) { g_mutex_unlock(&p->lock); return NULL; }
  const PBand *b = &p->band[bi];
  /* the beacons so far are read from their file: not while the spots wait */
  SkimHdNcdxfOpening e;
  gboolean bcn = FALSE;
  if (p->beacons) {
    const SkimHdPropBeaconsCb cb = p->beacons;
    const gpointer user = p->beacons_user;
    const gint64 t0 = b->open_t, t1 = MIN(g_get_real_time() / G_USEC_PER_SEC, b->next);
    g_mutex_unlock(&p->lock);
    bcn = cb((guint)bi, t0, t1, &e, user);
    g_mutex_lock(&p->lock);
  }
  const gint64 from = g_get_real_time() / G_USEC_PER_SEC - (gint64)MAX(days, 1u) * 86400;
  GString *o = g_string_new("{\"band\":\"");
  skim_json_append(o, b->name);
  g_string_append_printf(o, "\",\"night\":%s,\"next\":%" G_GINT64_FORMAT ",\"since\":%" G_GINT64_FORMAT ",\"sessions\":[",
                         b->night ? "true" : "false", b->next, b->open_t);
  /* the band's line and its modes' lines share their close */
  guint ns = 0;
  for (guint i = 0; i < p->hist->len; i++) {
    const Rec *r = &g_array_index(p->hist, Rec, i);
    if (r->band != (guint)bi || r->mode != BAND_REC || r->t < from) { continue; }
    g_string_append_printf(o, "%s{\"t\":%" G_GINT64_FORMAT ",\"idx\":", ns++ ? "," : "", r->t);
    jnum(o, r->q, 1);
    g_string_append(o, ",\"raw\":");
    jnum(o, r->idx, 1);
    g_string_append_printf(o, ",\"partial\":%s,\"contest\":%s,\"modes\":{", (r->flags & F_PARTIAL) ? "true" : "false",
                           (r->flags & F_CONTEST) ? "true" : "false");
    guint nm = 0;
    for (guint j = i; j-- > 0;) {
      const Rec *m = &g_array_index(p->hist, Rec, j);
      if (m->t != r->t) { break; }
      if (m->band != (guint)bi || m->mode == BAND_REC) { continue; }
      g_string_append_printf(o, "%s\"%s\":", nm++ ? "," : "", SKIM_PROP_MODE[m->mode]);
      rec_json(o, m);
    }
    g_string_append(o, "}}");
  }
  g_string_append(o, "],\"typical\":{");
  guint nt = 0;
  for (guint k = 0; k < SKIM_PROP_MODES; k++) {
    Past h;
    past_of(p, (guint)bi, k, &h);
    if (!h.n) { continue; }
    g_string_append_printf(o, "%s\"%s\":{\"n\":%u,\"calls\":", nt++ ? "," : "", SKIM_PROP_MODE[k], h.n);
    jnum(o, median(h.calls, h.n), 0);
    g_string_append(o, ",\"snr\":");
    jnum(o, median(h.snr, h.nsnr), 1);
    g_string_append(o, ",\"km\":");
    jnum(o, median(h.km, h.nkm), 0);
    g_string_append(o, ",\"dxcc\":");
    jnum(o, median(h.dxcc, h.n), 0);
    g_string_append(o, ",\"act\":");
    jnum(o, median(h.act, h.n), 3);
    g_string_append_c(o, '}');
  }
  g_string_append(o, "},\"now\":{");
  guint nn = 0;
  for (guint k = 0; k < SKIM_PROP_MODES; k++) {
    const ModeAcc *m = &b->m[k];
    if (!m->on && !m->spots) { continue; }
    g_string_append_printf(o, "%s\"%s\":{\"calls\":%u,\"spots\":%u,\"on\":%u,\"act\":%u}", nn++ ? "," : "",
                           SKIM_PROP_MODE[k], g_hash_table_size(m->calls), m->spots, m->on,
                           popcount(m->act, sizeof(m->act)));
  }
  Rec nr = { 0 };
  Bcn nb;
  if (bcn && bcn_rec(&e, &nr, &nb)) {
    g_string_append_printf(o, "%s\"%s\":{\"calls\":%u,\"spots\":%u,\"on\":%u,\"act\":%u}", nn++ ? "," : "",
                           SKIM_PROP_MODE[SKIM_PROP_NCDXF], nr.calls, nr.spots, nr.on, nr.act);
  }
  g_string_append(o, "}}");
  g_mutex_unlock(&p->lock);
  return g_string_free(o, FALSE);
}
