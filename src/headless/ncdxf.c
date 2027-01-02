/* ncdxf.c — see ncdxf.h; the slots' detector is ncdxf_det.c, the words and the
 * measurements behind the numbers docs/NCDXF.md.
 *
 * A receiver's IQ goes down to 1 kHz round the beacons' frequency (decim.h: a
 * sum only where a sample comes out, so a band of 384 kHz costs no more than
 * one of 48), the last seconds stay in a ring, and when a slot is over it is
 * cut out by the UTC its samples were taken at and measured — on the band's
 * own front-end thread.
 *
 * Every transmitter is off its frequency by something of its own, the same in
 * parts per million on all five bands and for weeks. Until that is known a
 * beacon is looked for widely and must be found twice at the same place;
 * after it only there, and then a much weaker one counts.
 *
 * The files (<state>/ncdxf.bin, ncdxf-power.bin the four powers): a header, a ring of cycles (3 min × 90 days)
 * and a ring of hours (2 years), a row of 5 × 18 cells of 4 bytes each, ≈ 22 MB,
 * never in memory but for the last hour; a row is written once its cycle is
 * over. Beside it ncdxf-known.tsv (each transmitter's offset, how late our
 * slots come) and ncdxf-status.csv (NCDXF's list of the silent ones).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "ncdxf.h"

#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "decim.h"
#include "json.h"
#include "scp_update.h"

/* the front end */
#define OUT_HZ    1000.0                /* about: a whole part of the rate          */
#define CUT_HZ    450.0                 /* flat to 315 Hz, nothing folds back there */
#define TAPS_X    16u                   /* so many output samples long              */
#define N_OUT     20u                   /* a block of them                          */
#define LEAD_S    0.30                  /* kept before a slot …                     */
#define HAVE_S    9.70                  /* … and after its start                    */
#define RING_S    12.0
#define GAP_US    250000.0              /* the samples' time jumps by more: begun anew */
/* the search */
#define WIDE_PPM  8.0                   /* no transmitter known yet: our own clock may be off as well */
#define WIDE2_PPM 5.0                   /* … once some are: around where they are   */
#define WIDE_DT_S 0.25                  /* how late our slots come is not known     */
#define NEAR_HZ   2.5                   /* a known one: ± this (the way itself moves it) … */
#define NEAR_PPM  0.10                  /* … and this, more with every hour unheard */
#define NEAR_HOUR 0.02
#define NEAR_MAX  0.60
#define SAME_PPM  0.05                  /* our clock's correction is what it was    */
#define NEAR_DT_S 0.025
#define LONG_KM   9000.0                /* from there on the long way round counts too */
/* what a score and a keying say (docs/NCDXF.md "Heard, maybe, silent": measured
 * on the beacons that are off the air) */
#define S_MAYBE   8.0
#define K_MAYBE   0.20
#define S_STRONG  14.0
#define K_STRONG  0.30
#define K_MARGIN  0.05                  /* … and better than any other call's       */
#define S_WIDE    20.0                  /* one to learn from                        */
#define K_WIDE    0.10
#define AGAIN_S   2400                  /* found twice within that time             */
#define AGAIN_PPM 0.12
#define AGAIN_HZ  0.8
#define AGAIN_DT  0.020
#define AFRESH_S  (12 * 3600)           /* unheard for so long: looked for widely as well */
#define WITH_S    (2 * 3600)            /* heard within that: follows its own signal, moved by no other */
#define WITH_PPM  1.5                   /* a crystal of ours moves no further: nothing to move the others by */
#define OF_LAST   4                     /* two maybes in so many cycles are heard … */
#define SAME_HZ   1.5                   /* … at one frequency                       */
/* the slot running, for the palette that watches it */
#define WATCH_US  (6 * G_USEC_PER_SEC)  /* so long after it was asked for last      */
#define LIVE_BINS 1120u                 /* of a sixth of a dot: ten seconds         */
#define LIVE_BIN_S (SKIM_NCDXF_DOT_S / 6)
/* an opening of the band (prop.h) */
#define FLOOR_DB  25.0                  /* a turn's strength: dB over −25 dB in 2500 Hz, not heard = 0 */
/* the file */
#define MAGIC     "SKNCDXF1"
#define MAGIC_W   "SKNCDXW1"            /* the powers' file */
#define VERSION   1u
#define N1        (90u * 480u)
#define N2        (2u * 8760u)
#define HDR       64
#define RECENT    24u                   /* cycles in memory: an hour and the ones that may still change */
#define STATUS_URL_AGE_S 86400          /* NCDXF asks for once a day at most        */

typedef struct {
  gint8  snr;                           /* half dB                                  */
  guint8 st;                            /* bits 0-1 the state, 2-4 the dashes heard, 5: two antennas */
  gint8  ab;                            /* B less A, half dB; −128 = not both       */
  guint8 lvl;                           /* −dBFS: of the key down where it is heard,
                                         * else of the noise in 1 Hz                */
} Cell;
typedef struct { gint64 key; Cell c[SKIM_NCDXF_BANDS][SKIM_NCDXF_N]; } Row;   /* key: unix time / 180 */
typedef struct { gint8 snr; guint8 heard, n, lvl; } HCell;
typedef struct { gint64 key; HCell c[SKIM_NCDXF_BANDS][SKIM_NCDXF_N]; } HRow; /* key: unix time / 3600 */
/* how strong each of the four dashes was, 100 … 0.1 W: half dB + 128, 0 = not
 * heard (a file of its own beside the first one, since 2027-01-02) */
typedef struct { gint64 key; guint8 p[SKIM_NCDXF_BANDS][SKIM_NCDXF_N][SKIM_NCDXF_DASHES]; } PRow;
typedef struct { guint8 p[SKIM_NCDXF_DASHES], n[SKIM_NCDXF_DASHES]; } PHCell;   /* their means, in how many turns */
typedef struct { gint64 key; PHCell c[SKIM_NCDXF_BANDS][SKIM_NCDXF_N]; } PHRow;
G_STATIC_ASSERT(sizeof(Row) == 368 && sizeof(HRow) == 368 && sizeof(PRow) == 368 && sizeof(PHRow) == 728);
typedef struct { int fd; char *path; gsize row, hour; } File;   /* N1 cycles of row bytes, N2 hours */

typedef struct {
  gboolean used;
  guint    b, k;                        /* the receiver, the frequency              */
  double   rate, fs, path_us;
  guint    M, taps, fill;
  SkimDecim *dec[2];
  double   ph[2][2], step[2];
  guint64  in, out;                     /* frames in, samples out, since the start  */
  double   anchor_us;                   /* when frame 0 was, by the arrivals        */
  gboolean anchored;
  guint64  from, from_b;                /* the samples are whole from here on (B's) */
  float   *ring[2];
  guint    ring_n;
  gint64   next;                        /* the slot waited for, unix s              */
  float   *cut[2];
  guint    cut_n;
  SkimNcdxfDet *det;
} Rx;

typedef struct {
  gboolean known;
  double   raw;                         /* its offset, ppm, with no correction of our clock */
  double   clock;                       /* … which was corrected by so much then    */
  gint64   last;                        /* heard, unix s                            */
  guint    n;
  /* found once, not yet twice: on each frequency its own (a transmitter may stand
   * a few Hz otherwise on another, and they take turns ten seconds apart) */
  struct { double raw, late; gint64 utc; } once[SKIM_NCDXF_BANDS];
  double   km, az, t_short, t_long;     /* the way here, s (t_long < 0: not considered) */
} Beacon;

typedef struct {                        /* a frequency's last slot, as it was decided      */
  gint64         utc;                   /* 0 = none yet                             */
  guint          b;
  int            st;
  gboolean       wide;                  /* looked for widely: not known, or unheard for long */
  SkimNcdxfWhere w;
  SkimNcdxfHit   o;
  SkimNcdxfView  v;
} See;
typedef struct {                        /* … and the one running                    */
  gint64   until;                       /* somebody watches, monotonic              */
  gint64   utc;
  guint    b, first, bins;              /* the bins that are whole: [first, bins)   */
  gboolean known;                       /* where it stands is: else there is nothing to follow */
  double   f, t, ph[2], step[2];
  double   sum[2][LIVE_BINS][2];
} Live;

struct _SkimHdNcdxf {
  GMutex   lock;                        /* everything below but the receivers'      */
  guint    nb;
  Rx      *rx;                          /* [nb]                                     */
  char    *name[SKIM_NCDXF_BANDS];      /* the band a frequency is measured on; NULL */
  double   clock_ppm;
  gboolean have_pos, have_lag;
  double   lag;                         /* how late our slots come beside the way, s */
  Beacon   bc[SKIM_NCDXF_N];
  Row      recent[RECENT];
  PRow     power[RECENT];               /* the same cycles'                         */
  float    f[RECENT][SKIM_NCDXF_BANDS][SKIM_NCDXF_N];   /* where each was found, Hz, by the recent rows */
  gboolean dirty[RECENT];
  See      see[SKIM_NCDXF_BANDS];
  Live     live[SKIM_NCDXF_BANDS];
  guint    seq;                         /* a slot more, on whatever frequency       */
  gboolean known_dirty;
  gint64   known_at;
  char    *dir;
  File     file, pfile;
  /* NCDXF's list */
  char    *url, *spath;
  guint32  off;
  char     off_at[11];
  gint64   url_next;
  GThread *fetch;
  gint     fetching;
  SkimHdNcdxfHitCb cb;
  gpointer cb_user;
};

gboolean skim_ncdxf_covers(double centre, double rate, guint k) {
  return k < SKIM_NCDXF_BANDS && rate >= 8000 && fabs(SKIM_NCDXF_HZ[k] - centre) <= 0.45 * rate - 500;
}

/* ---- NCDXF's list of the silent ones ------------------------------------------- */

gboolean skim_ncdxf_parse_status(const char *text, guint32 *off, char date[11]) {
  char **l = g_strsplit(text, "\n", 64);
  guint n = 0;
  *off = 0;
  date[0] = '\0';
  for (guint i = 0; l[i]; i++) {
    g_strstrip(l[i]);
    if (i == 0 && strlen(l[i]) >= 10 && g_ascii_isdigit(l[i][0]) && l[i][4] == '-' && l[i][7] == '-') {
      for (guint j = 0; j < 10; j++) { date[j] = g_ascii_isdigit(l[i][j]) ? l[i][j] : '-'; }
      date[10] = '\0';
      continue;
    }
    char **f = g_strsplit(l[i], ",", 4);
    const int b = f[0] ? skim_ncdxf_find(g_strstrip(f[0])) : -1;
    if (b >= 0 && f[1]) {
      n++;
      if (g_ascii_strcasecmp(g_strstrip(f[1]), "OFF") == 0) { *off |= 1u << b; }
    }
    g_strfreev(f);
  }
  g_strfreev(l);
  return n >= SKIM_NCDXF_N / 2;
}

static size_t on_body(char *ptr, size_t size, size_t nmemb, void *user) {
  GString *b = user;
  if (b->len + size * nmemb > 16384) { return 0; }
  g_string_append_len(b, ptr, (gssize)(size * nmemb));
  return size * nmemb;
}

static gpointer fetch(gpointer data) {
  SkimHdNcdxf *h = data;
  GString *b = g_string_new(NULL);
  CURL *c = curl_easy_init();
  long code = 0;
  CURLcode rc = CURLE_FAILED_INIT;
  if (c) {
    char *ca = skim_scp_env_ca_path();
    char ua[96];
    g_snprintf(ua, sizeof ua, "ionospotter/%s (+https://ok1hra.github.io/ionospotter)", SKIMMER_VERSION);
    curl_easy_setopt(c, CURLOPT_URL, h->url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, ua);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, b);
    if (ca) { curl_easy_setopt(c, CURLOPT_CAINFO, ca); }
    rc = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    g_free(ca);
  }
  guint32 off;
  char date[11];
  if (rc != CURLE_OK || (code != 200 && code != 0)) {
    g_message("ncdxf: the list of the silent beacons was not fetched (%s, HTTP %ld) — asked again in 6 h",
              curl_easy_strerror(rc), code);
  } else if (!skim_ncdxf_parse_status(b->str, &off, date)) {
    g_message("ncdxf: what came is not the list of the beacons' status — the old one kept");
  } else {
    GError *e = NULL;
    if (h->spath && !g_file_set_contents(h->spath, b->str, (gssize)b->len, &e)) {
      g_message("ncdxf: %s", e->message);
      g_clear_error(&e);
    }
    g_mutex_lock(&h->lock);
    h->off = off;
    memcpy(h->off_at, date, sizeof date);
    g_mutex_unlock(&h->lock);
  }
  g_string_free(b, TRUE);
  g_atomic_int_set(&h->fetching, 0);
  return NULL;
}

static void status_tick(SkimHdNcdxf *h, gint64 now) {
  if (!h->url || now < h->url_next || g_atomic_int_get(&h->fetching)) { return; }
  h->url_next = now + 6 * 3600;
  GStatBuf sb;
  if (h->spath && g_stat(h->spath, &sb) == 0 && now - sb.st_mtime < STATUS_URL_AGE_S) { return; }
  if (h->fetch) { g_thread_join(h->fetch); }
  g_atomic_int_set(&h->fetching, 1);
  h->fetch = g_thread_new("skim-ncdxf", fetch, h);
}

/* ---- the file ------------------------------------------------------------------- */

static off_t row_off(const File *f, guint64 slot) { return (off_t)(HDR + slot * f->row); }
static off_t hour_off(const File *f, guint64 slot) { return (off_t)(HDR + (guint64)N1 * f->row + slot * f->hour); }

static void file_open(File *f, const char *dir, const char *name, const char *magic, gsize row, gsize hour) {
  char hd[HDR] = { 0 };
  const guint32 v[3] = { VERSION, N1, N2 };
  memcpy(hd, magic, 8);
  memcpy(hd + 8, v, sizeof v);
  f->row = row;
  f->hour = hour;
  f->path = g_build_filename(dir, name, NULL);
  f->fd = open(f->path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (f->fd < 0) {
    g_warning("ncdxf: %s: %s — the history is not kept", f->path, g_strerror(errno));
    return;
  }
  char have[HDR] = { 0 };
  const ssize_t got = pread(f->fd, have, HDR, 0);
  if (got > 0 && (got < HDR || memcmp(have, hd, HDR) != 0)) {
    char *keep = g_strdup_printf("%s.old", f->path);
    close(f->fd);
    g_rename(f->path, keep);
    g_message("ncdxf: %s was of another layout — kept as %s, a new one begins", f->path, keep);
    g_free(keep);
    f->fd = open(f->path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  }
  /* the rows come as they are measured: holes until then, read as zeros */
  if (f->fd >= 0 && got != HDR &&
      (pwrite(f->fd, hd, HDR, 0) != HDR || ftruncate(f->fd, hour_off(f, N2)) != 0)) {
    g_warning("ncdxf: %s: %s — the history is not kept", f->path, g_strerror(errno));
    close(f->fd);
    f->fd = -1;
  }
}

static void file_put(const File *f, const void *p, gsize n, off_t at) {
  if (f->fd >= 0 && pwrite(f->fd, p, n, at) != (ssize_t)n) { g_warning("ncdxf: %s: %s", f->path, g_strerror(errno)); }
}

/* The cycles (or hours) [key, key + n) as the file has them, a row 0 where it has
 * none; every kind of row begins with its key. */
static void file_read(const File *f, gboolean hours, gint64 key, guint n, void *out) {
  const gsize size = hours ? f->hour : f->row;
  const guint all = hours ? N2 : N1;
  char *o = out;
  memset(o, 0, n * size);
  for (guint i = 0; f->fd >= 0 && i < n;) {
    const guint slot = (guint)((key + i) % all), run = MIN(n - i, all - slot);
    const ssize_t got = pread(f->fd, o + i * size, run * size, hours ? hour_off(f, slot) : row_off(f, slot));
    if (got < (ssize_t)(run * size)) { memset(o + i * size + MAX(got, 0), 0, run * size - (gsize)MAX(got, 0)); }
    i += run;
  }
  for (guint i = 0; i < n; i++) {
    gint64 k;
    memcpy(&k, o + i * size, sizeof k);
    if (k != key + i) { memset(o + i * size, 0, size); }
  }
}

/* The cycles [key, key + n), those in memory from there (lock held); pw: their powers, or NULL. */
static void rows_read(SkimHdNcdxf *h, gint64 key, guint n, Row *out, PRow *pw) {
  file_read(&h->file, FALSE, key, n, out);
  if (pw) { file_read(&h->pfile, FALSE, key, n, pw); }
  for (guint i = 0; i < n; i++) {
    const guint at = (guint)((key + i) % RECENT);
    if (h->recent[at].key != key + i) { continue; }
    out[i] = h->recent[at];
    if (pw) { pw[i] = h->power[at]; }
  }
}

static int state(const Cell *c) { return c->st & 3; }
static guint dashes(const Cell *c) { return (c->st >> 2) & 7; }

/* The hour a cycle lies in, out of its twenty (lock held). */
static void hour_write(SkimHdNcdxf *h, gint64 hour) {
  Row r[20];
  PRow w[20];
  HRow o = { .key = hour };
  PHRow po = { .key = hour };
  rows_read(h, hour * 20, 20, r, w);
  for (guint k = 0; k < SKIM_NCDXF_BANDS; k++) {
    for (guint b = 0; b < SKIM_NCDXF_N; b++) {
      double snr = 0, lvl = 0, noise = 0;
      guint hd = 0, n = 0;
      for (guint i = 0; i < 20; i++) {
        const Cell *c = &r[i].c[k][b];
        if (state(c) == SKIM_NCDXF_NONE) { continue; }
        n++;
        if (state(c) == SKIM_NCDXF_HEARD) { hd++; snr += c->snr; lvl += c->lvl; } else if (state(c) == SKIM_NCDXF_SILENT) { noise += c->lvl; }
      }
      o.c[k][b] = (HCell){ .heard = (guint8)hd, .n = (guint8)n };
      if (hd) { o.c[k][b].snr = (gint8)lrint(snr / hd); o.c[k][b].lvl = (guint8)lrint(lvl / hd); }
      else if (n) { o.c[k][b].lvl = (guint8)lrint(noise / n); }
      for (guint q = 0; q < SKIM_NCDXF_DASHES; q++) {
        guint v = 0, m = 0;
        for (guint i = 0; i < 20; i++) { if (state(&r[i].c[k][b]) == SKIM_NCDXF_HEARD && w[i].p[k][b][q]) { v += w[i].p[k][b][q]; m++; } }
        if (m) { po.c[k][b].p[q] = (guint8)((v + m / 2) / m); po.c[k][b].n[q] = (guint8)m; }
      }
    }
  }
  file_put(&h->file, &o, sizeof o, hour_off(&h->file, (guint64)hour % N2));
  file_put(&h->pfile, &po, sizeof po, hour_off(&h->pfile, (guint64)hour % N2));
}

/* The cycles that are over (all: every one) to the disk (lock held). */
static void rows_write(SkimHdNcdxf *h, gint64 now, gboolean all) {
  gint64 hour[RECENT];
  guint nh = 0;
  for (guint i = 0; i < RECENT; i++) {
    const Row *r = &h->recent[i];
    if (!h->dirty[i] || (!all && now < (r->key + 1) * SKIM_NCDXF_CYCLE_S + 15)) { continue; }
    file_put(&h->file, r, sizeof *r, row_off(&h->file, (guint64)r->key % N1));
    file_put(&h->pfile, &h->power[i], sizeof h->power[i], row_off(&h->pfile, (guint64)r->key % N1));
    h->dirty[i] = FALSE;
    gboolean have = FALSE;
    for (guint j = 0; j < nh; j++) { have |= hour[j] == r->key / 20; }
    if (!have) { hour[nh++] = r->key / 20; }
  }
  for (guint j = 0; j < nh; j++) { hour_write(h, hour[j]); }
}

/* A cycle's row in memory (lock held); one it takes the place of is written first. */
static Row *row_of(SkimHdNcdxf *h, gint64 key) {
  Row *r = &h->recent[key % RECENT];
  if (r->key == key) { return r; }
  if (r->key > key) { return NULL; }             /* long gone: the clock went back */
  if (h->dirty[key % RECENT]) { rows_write(h, 0, TRUE); }
  PRow *w = &h->power[key % RECENT];
  file_read(&h->file, FALSE, key, 1, r);         /* a restart within the cycle     */
  file_read(&h->pfile, FALSE, key, 1, w);
  r->key = w->key = key;
  return r;
}

/* ---- what is known of each transmitter -------------------------------------------- */

static void known_load(SkimHdNcdxf *h) {
  char *p = g_build_filename(h->dir, "ncdxf-known.tsv", NULL), *t = NULL;
  if (g_file_get_contents(p, &t, NULL, NULL)) {
    char **l = g_strsplit(t, "\n", 64);
    for (guint i = 0; l[i]; i++) {
      char **f = g_strsplit(l[i], "\t", 6);
      const guint n = g_strv_length(f);
      if (n >= 2 && strcmp(f[0], "lag_ms") == 0) {
        const double v = g_ascii_strtod(f[1], NULL) / 1000;
        if (fabs(v) < 1) { h->lag = v; h->have_lag = TRUE; }
      }
      const int b = n >= 4 ? skim_ncdxf_find(f[0]) : -1;
      if (b >= 0 && fabs(g_ascii_strtod(f[1], NULL)) < 100) {
        h->bc[b].known = TRUE;
        h->bc[b].raw = g_ascii_strtod(f[1], NULL);
        h->bc[b].last = g_ascii_strtoll(f[2], NULL, 10);
        h->bc[b].n = (guint)g_ascii_strtoull(f[3], NULL, 10);
        h->bc[b].clock = n >= 5 ? g_ascii_strtod(f[4], NULL) : h->clock_ppm;
      }
      g_strfreev(f);
    }
    g_strfreev(l);
  }
  g_free(t);
  g_free(p);
}

static void known_save(SkimHdNcdxf *h) {         /* lock held */
  if (!h->dir || !h->known_dirty) { return; }
  GString *s = g_string_new("# ionospotter ncdxf v1: each transmitter's offset (ppm, our clock uncorrected), heard last, how often, our clock's correction then\n");
  char a[G_ASCII_DTOSTR_BUF_SIZE], c[G_ASCII_DTOSTR_BUF_SIZE];
  if (h->have_lag) { g_string_append_printf(s, "lag_ms\t%s\n", g_ascii_formatd(a, sizeof a, "%.1f", 1000 * h->lag)); }
  for (guint i = 0; i < SKIM_NCDXF_N; i++) {
    const Beacon *b = &h->bc[i];
    if (!b->known) { continue; }
    g_string_append_printf(s, "%s\t%s\t%" G_GINT64_FORMAT "\t%u\t%s\n", SKIM_NCDXF_BEACON[i].call,
                           g_ascii_formatd(a, sizeof a, "%.3f", b->raw), b->last, b->n, g_ascii_formatd(c, sizeof c, "%.3f", b->clock));
  }
  char *p = g_build_filename(h->dir, "ncdxf-known.tsv", NULL);
  GError *e = NULL;
  if (!g_file_set_contents(p, s->str, (gssize)s->len, &e)) {
    g_warning("ncdxf: %s", e->message);
    g_clear_error(&e);
  }
  g_free(p);
  g_string_free(s, TRUE);
  h->known_dirty = FALSE;
}

static int cmp_d(const void *a, const void *b) {
  const double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}

/* Where beacon b may be on frequency k (lock held): `near` the place known. */
static void where(const SkimHdNcdxf *h, guint b, guint k, gint64 utc, gboolean near, SkimNcdxfWhere *w) {
  const Beacon *c = &h->bc[b];
  const double mhz = SKIM_NCDXF_HZ[k] * 1e-6;
  if (near) {
    const double tol = MIN(NEAR_MAX, NEAR_PPM + NEAR_HOUR * MAX(0, utc - c->last) / 3600.0);
    w->f0 = (c->raw + h->clock_ppm) * mhz;
    w->df = NEAR_HZ + tol * mhz;
  } else {
    double v[SKIM_NCDXF_N];
    guint n = 0;
    for (guint i = 0; i < SKIM_NCDXF_N; i++) { if (h->bc[i].known && fabs(h->bc[i].clock - h->clock_ppm) < SAME_PPM) { v[n++] = h->bc[i].raw; } }
    qsort(v, n, sizeof *v, cmp_d);
    w->f0 = n >= 2 ? (v[n / 2] + h->clock_ppm) * mhz : 0;
    w->df = (n >= 2 ? WIDE2_PPM : WIDE_PPM) * mhz;
  }
  w->t0 = h->lag + c->t_short;
  w->t1 = h->have_lag && h->have_pos && c->t_long > 0 ? h->lag + c->t_long : -1;
  w->dt = !h->have_lag ? WIDE_DT_S : h->have_pos ? NEAR_DT_S : 0.075;
}

/* ---- a slot measured ---------------------------------------------------------------- */

static void cell_put(SkimHdNcdxf *h, guint k, guint b, gint64 utc, int st, const SkimNcdxfHit *o) {
  const gint64 key = utc / SKIM_NCDXF_CYCLE_S;
  Row *r = row_of(h, key);
  if (!r) { return; }
  Cell *c = &r->c[k][b];
  const gboolean both = !isnan(o->snr_ant[0]) && !isnan(o->snr_ant[1]), on = st >= SKIM_NCDXF_MAYBE;
  c->st = (guint8)(st | (on ? o->dashes << 2 : 0) | (both ? 32 : 0));
  c->snr = on ? (gint8)CLAMP(lrint(2 * o->snr), -120, 120) : 0;
  c->ab = on && both ? (gint8)CLAMP(lrint(2 * (o->snr_ant[1] - o->snr_ant[0])), -120, 120) : -128;
  /* the key down's level: the stronger antenna's SNR over that one's noise */
  const double lvl = on ? o->snr + 10 * log10(2500) + o->noise : o->noise;
  c->lvl = (guint8)CLAMP(lrint(-lvl), 0, 255);
  for (guint q = 0; q < SKIM_NCDXF_DASHES; q++) {   /* down to the first not heard: a weaker one alone is a chance */
    h->power[key % RECENT].p[k][b][q] = on && q < o->dashes ? (guint8)CLAMP(lrint(2 * o->dash[q]) + 128, 1, 255) : 0;
  }
  h->f[key % RECENT][k][b] = (float)o->f;
  h->dirty[key % RECENT] = TRUE;
}

/* Cycle key's cell becomes heard (it was a maybe). */
static void promote(SkimHdNcdxf *h, guint k, guint b, gint64 key) {
  Row *r = &h->recent[key % RECENT];
  if (r->key != key || state(&r->c[k][b]) != SKIM_NCDXF_MAYBE) { return; }
  r->c[k][b].st |= SKIM_NCDXF_HEARD;
  h->dirty[key % RECENT] = TRUE;
}

/* Beacon b moved by so much (ppm): most of it is our own crystal, warmer or colder,
 * so those not heard now moved with it — each of those that are heard tells its
 * part, and the parts add up to how far they went together. */
static void move_others(SkimHdNcdxf *h, guint b, double by, double was, gint64 utc) {
  guint m = 1;
  if (fabs(by) > WITH_PPM) { return; }
  for (guint pass = 0; pass < 2; pass++) {
    for (guint i = 0; i < SKIM_NCDXF_N; i++) {
      Beacon *o = &h->bc[i];
      if (i == b || !o->known) { continue; }
      const gboolean now = utc - o->last <= WITH_S && fabs(o->clock - h->clock_ppm) < SAME_PPM;
      if (pass == 0) { m += now; }
      else if (!now && fabs(o->clock - was) < SAME_PPM) {
        o->raw += by / m;
        o->clock = h->clock_ppm;
      }
    }
  }
}

static void learn(SkimHdNcdxf *h, guint b, double raw, double late, gint64 utc, double part) {
  Beacon *c = &h->bc[b];
  const double old = c->raw, was = c->clock;
  const gboolean other = fabs(was - h->clock_ppm) >= SAME_PPM;
  c->raw = c->known && part < 1 && !other && fabs(raw - old) < NEAR_MAX ? old + part * (raw - old) : raw;
  c->clock = h->clock_ppm;
  if (c->known) { move_others(h, b, c->raw - old, was, utc); }
  c->known = TRUE;
  c->last = MAX(c->last, utc);
  c->n++;
  if (h->have_pos && c->t_long < 0) {            /* the way is not in doubt */
    h->lag = h->have_lag ? h->lag + 0.1 * (late - h->lag) : late;
    h->have_lag = TRUE;
  } else if (!h->have_pos && !h->have_lag) {
    h->lag = late;
    h->have_lag = TRUE;
  }
  h->known_dirty = TRUE;
}

static void measure(SkimHdNcdxf *h, Rx *x, gint64 utc, const SkimNcdxfSlot *s) {
  const guint k = x->k, b = skim_ncdxf_who(k, utc);
  const double mhz = SKIM_NCDXF_HZ[k] * 1e-6;
  SkimNcdxfWhere w;
  SkimNcdxfHit o;
  int st = SKIM_NCDXF_SILENT;
  g_mutex_lock(&h->lock);
  const gboolean near = h->bc[b].known && h->have_lag;
  const gboolean afresh = !near || utc - h->bc[b].last > AFRESH_S;
  const double clock = h->clock_ppm, t_short = h->bc[b].t_short, was = h->bc[b].clock;
  if (near) { where(h, b, k, utc, TRUE, &w); }
  g_mutex_unlock(&h->lock);
  gboolean have = FALSE;
  SkimNcdxfView *v = g_new0(SkimNcdxfView, 1);   /* what was decided by            */
  SkimNcdxfWhere vw = { 0 };
  gboolean v_wide = FALSE;
  if (near) {
    have = skim_ncdxf_detect(x->det, s, b, &w, &o);
    *v = *skim_ncdxf_det_view(x->det);
    vw = w;
    if (have && fabs(clock - was) > SAME_PPM) {
      /* our clock is corrected otherwise than then: the same board set right
       * (above), or another one that is right by its own correction */
      SkimNcdxfHit p;
      w.f0 += (was - clock) * mhz;
      if (skim_ncdxf_detect(x->det, s, b, &w, &p) && p.score > o.score) {
        o = p;
        *v = *skim_ncdxf_det_view(x->det);
        vw = w;
      }
    }
    if (have && o.score >= S_STRONG && o.match >= MAX(K_STRONG, o.rival + K_MARGIN)) { st = SKIM_NCDXF_HEARD; }
    else if (have && o.score >= S_MAYBE && o.match >= K_MAYBE) { st = SKIM_NCDXF_MAYBE; }
  }
  gboolean wide = FALSE;
  if (afresh && st == SKIM_NCDXF_SILENT) {
    SkimNcdxfHit p;
    g_mutex_lock(&h->lock);
    where(h, b, k, utc, FALSE, &w);
    g_mutex_unlock(&h->lock);
    if (skim_ncdxf_detect(x->det, s, b, &w, &p)) {
      const gboolean won = p.score >= S_WIDE && p.match >= MAX(K_STRONG, p.rival + K_WIDE);
      if (!have) { o = p; }
      if (!have || won) {
        *v = *skim_ncdxf_det_view(x->det);
        vw = w;
        v_wide = TRUE;
      }
      have = TRUE;
      if (won) {
        o = p;
        wide = TRUE;
        st = SKIM_NCDXF_MAYBE;
      }
    }
  }
  if (!have) {
    g_free(v);
    return;
  }
  const double raw = o.f / mhz - clock, late = o.t - t_short;
  const gint64 key = utc / SKIM_NCDXF_CYCLE_S;
  g_mutex_lock(&h->lock);
  Beacon *c = &h->bc[b];
  if (wide) {
    /* a second time at the same place, on whatever band: it is the beacon */
    int q = -1;
    for (guint i = 0; i < SKIM_NCDXF_BANDS; i++) {
      const gint64 at = c->once[i].utc;
      if (at && utc > at && utc - at <= AGAIN_S && fabs(raw - c->once[i].raw) <= AGAIN_PPM + AGAIN_HZ / mhz &&
          fabs(late - c->once[i].late) <= AGAIN_DT && (q < 0 || i == k)) { q = (int)i; }
    }
    if (q >= 0) {
      st = SKIM_NCDXF_HEARD;
      const gboolean first = !c->known;
      const gint64 at = c->once[q].utc;
      learn(h, b, 0.5 * (raw + c->once[q].raw), 0.5 * (late + c->once[q].late), utc, 1);
      cell_put(h, k, b, utc, st, &o);
      promote(h, (guint)q, b, at / SKIM_NCDXF_CYCLE_S);
      memset(c->once, 0, sizeof c->once);
      if (first) {
        g_message("ncdxf: %s found on %s, %+.2f ppm off its frequency", SKIM_NCDXF_BEACON[b].call, SKIM_NCDXF_BAND[k], raw + clock);
      }
    } else {
      c->once[k].raw = raw;
      c->once[k].late = late;
      c->once[k].utc = utc;
      cell_put(h, k, b, utc, st, &o);
    }
  } else {
    cell_put(h, k, b, utc, st, &o);
    if (st == SKIM_NCDXF_HEARD) { learn(h, b, raw, late, utc, 0.3); }
    gboolean again = FALSE;                      /* two of the last four, at one frequency */
    for (gint64 j = key - OF_LAST + 1; st >= SKIM_NCDXF_MAYBE && j < key; j++) {
      const Row *r = &h->recent[j % RECENT];
      if (r->key != j || state(&r->c[k][b]) < SKIM_NCDXF_MAYBE || fabs(h->f[j % RECENT][k][b] - o.f) > SAME_HZ) { continue; }
      promote(h, k, b, j);
      again = TRUE;
    }
    if (again && st == SKIM_NCDXF_MAYBE) {
      promote(h, k, b, key);
      st = SKIM_NCDXF_HEARD;
      c->last = MAX(c->last, utc);
      h->known_dirty = TRUE;
    }
  }
  h->see[k] = (See){ .utc = utc, .b = b, .st = st, .wide = v_wide, .w = vw, .o = o, .v = *v };
  h->seq++;
  SkimHdNcdxfHitCb cb = h->cb;
  gpointer user = h->cb_user;
  g_mutex_unlock(&h->lock);
  g_free(v);
  if (cb) { cb(k, b, utc, st, &o, user); }
}

/* ---- the front end ------------------------------------------------------------------- */

/* When output sample m was at the antenna, µs since the epoch. */
static double out_us(const Rx *x, double m) { return x->anchor_us + (m * x->M - x->taps / 2.0) * 1e6 / x->rate; }
static double out_at(const Rx *x, double us) { return ((us - x->anchor_us) * x->rate / 1e6 + x->taps / 2.0) / x->M; }

static gint64 slot_after(double us) { return (gint64)ceil(us / (1e6 * SKIM_NCDXF_SLOT_S)) * SKIM_NCDXF_SLOT_S; }

/* The newest block into the slot running, turned down to where the beacon whose
 * turn it is stands — only while somebody watches. */
static void live(SkimHdNcdxf *h, const Rx *x) {
  Live *v = &h->live[x->k];
  g_mutex_lock(&h->lock);
  if (g_get_monotonic_time() > v->until) {
    v->utc = 0;
    g_mutex_unlock(&h->lock);
    return;
  }
  for (guint j = 0; j < N_OUT; j++) {
    const guint64 m = x->out - N_OUT + j;
    const double us = out_us(x, (double)m);
    const gint64 utc = (gint64)floor(us / (1e6 * SKIM_NCDXF_SLOT_S)) * SKIM_NCDXF_SLOT_S;
    const guint bin = (guint)MAX(0.0, (us / 1e6 - utc) / LIVE_BIN_S);
    if (utc != v->utc) {
      const gint64 until = v->until;
      memset(v, 0, sizeof *v);
      v->until = until;
      v->utc = utc;
      v->b = skim_ncdxf_who(x->k, utc);
      v->known = h->bc[v->b].known && h->have_lag;
      v->first = v->bins = bin ? bin + 1 : 0;
      if (v->known) {
        SkimNcdxfWhere w;
        where(h, v->b, x->k, utc, TRUE, &w);
        v->f = w.f0;
        v->t = w.t0;
        v->ph[0] = 1;
        v->step[0] = cos(-2 * G_PI * w.f0 / x->fs);
        v->step[1] = sin(-2 * G_PI * w.f0 / x->fs);
      }
    }
    if (bin >= LIVE_BINS) { continue; }
    v->bins = MAX(v->bins, bin);
    if (!v->known) { continue; }
    for (guint a = 0; a < 2 && x->dec[a]; a++) {
      const float *s = x->ring[a] + 2 * (m % x->ring_n);
      v->sum[a][bin][0] += s[0] * v->ph[0] - s[1] * v->ph[1];
      v->sum[a][bin][1] += s[0] * v->ph[1] + s[1] * v->ph[0];
    }
    const double r = v->ph[0] * v->step[0] - v->ph[1] * v->step[1];
    v->ph[1] = v->ph[0] * v->step[1] + v->ph[1] * v->step[0];
    v->ph[0] = r;
  }
  g_mutex_unlock(&h->lock);
}

static void slots(SkimHdNcdxf *h, Rx *x) {
  while (out_us(x, (double)x->out) >= (x->next + HAVE_S) * 1e6) {
    const gint64 utc = x->next;
    x->next += SKIM_NCDXF_SLOT_S;
    const double at = ceil(out_at(x, utc * 1e6));
    const guint lead = (guint)lrint(LEAD_S * x->fs), n = x->cut_n;
    if (at < lead || (guint64)at - lead < x->from) { continue; }
    const guint64 i0 = (guint64)at - lead;
    if (x->out < i0 + n || x->out - i0 > x->ring_n) { continue; }
    const gboolean two = x->dec[1] && i0 >= x->from_b;
    for (guint a = 0; a < (two ? 2u : 1u); a++) {
      for (guint i = 0; i < n; i++) { memcpy(x->cut[a] + 2 * i, x->ring[a] + 2 * ((i0 + i) % x->ring_n), 2 * sizeof(float)); }
    }
    const SkimNcdxfSlot s = { .iq = { x->cut[0], two ? x->cut[1] : NULL }, .n = n, .lead = lead, .fs = x->fs };
    measure(h, x, utc, &s);
  }
}

void skim_hd_ncdxf_push(SkimHdNcdxf *h, guint b, const float *iq, const float *iq_b, guint n, gint64 t_end_us) {
  if (!h || b >= h->nb || !h->rx[b].used || !n) { return; }
  Rx *x = &h->rx[b];
  /* the samples' time by their arrivals: the soonest ones count, a jump begins anew */
  const double meas = (double)t_end_us - x->path_us - (n - 1) * 1e6 / x->rate, e = meas - (x->anchor_us + (double)x->in * 1e6 / x->rate);
  if (!x->anchored || fabs(e) > GAP_US) {
    x->anchored = TRUE;
    x->anchor_us = meas - (double)x->in * 1e6 / x->rate;
    x->from = x->out + N_OUT + TAPS_X;           /* the filter and the block hold what was before */
    x->next = slot_after(out_us(x, (double)x->from) + LEAD_S * 1e6);
  } else {
    x->anchor_us += e < 0 ? 0.05 * e : 0.002 * e;
  }
  if (iq_b && !x->dec[1]) {                      /* the second antenna's first block: in step with the first */
    x->dec[1] = skim_decim_new(x->M, N_OUT, x->fs, CUT_HZ, x->taps);
    double *z = g_new0(double, 2 * (gsize)MAX(x->fill, 1u));
    skim_decim_put(x->dec[1], z, x->fill);
    g_free(z);
    x->ph[1][0] = x->ph[0][0];
    x->ph[1][1] = x->ph[0][1];
    x->from_b = x->out + 2 * N_OUT + TAPS_X;
  }
  if (x->dec[1] && !iq_b) { x->from_b = x->out + 2 * N_OUT + TAPS_X + n / x->M; }
  const guint blk = N_OUT * x->M;
  for (guint i = 0; i < n;) {
    const guint m = MIN(n - i, blk - x->fill);
    skim_decim_shift(x->dec[0], iq + 2 * (gsize)i, m, x->ph[0], x->step);
    if (x->dec[1]) { skim_decim_shift(x->dec[1], (iq_b ? iq_b : iq) + 2 * (gsize)i, m, x->ph[1], x->step); }
    i += m;
    x->in += m;
    x->fill += m;
    if (x->fill < blk) { break; }
    x->fill = 0;
    for (guint a = 0; a < 2 && x->dec[a]; a++) {
      double o[2 * N_OUT];
      skim_decim_run(x->dec[a], o);
      for (guint j = 0; j < N_OUT; j++) {
        float *r = x->ring[a] + 2 * ((x->out + j) % x->ring_n);
        r[0] = (float)o[2 * j];
        r[1] = (float)o[2 * j + 1];
      }
      const double g = 1 / hypot(x->ph[a][0], x->ph[a][1]);   /* the phasor stays on its circle */
      x->ph[a][0] *= g;
      x->ph[a][1] *= g;
    }
    x->out += N_OUT;
    live(h, x);
    slots(h, x);
  }
}

void skim_hd_ncdxf_break(SkimHdNcdxf *h, guint b) {
  if (h && b < h->nb) { h->rx[b].anchored = FALSE; }
}

/* ---- the whole ------------------------------------------------------------------------- */

static void rx_start(Rx *x, guint b, guint k, double centre, double rate, double path_us) {
  const double w = -2 * G_PI * (SKIM_NCDXF_HZ[k] - centre) / rate;
  x->used = TRUE;
  x->b = b;
  x->k = k;
  x->rate = rate;
  x->path_us = path_us;
  x->M = MAX(1u, (guint)lrint(rate / OUT_HZ));
  x->fs = rate / x->M;
  x->taps = TAPS_X * x->M;
  x->step[0] = cos(w);
  x->step[1] = sin(w);
  x->ring_n = (guint)(RING_S * x->fs);
  x->cut_n = (guint)((LEAD_S + HAVE_S - 0.05) * x->fs);
  x->det = skim_ncdxf_det_new(x->fs, x->cut_n);
  for (guint a = 0; a < 2; a++) {                /* the second antenna's filter: with its first block */
    x->ph[a][0] = 1;
    x->ring[a] = g_new0(float, 2 * (gsize)x->ring_n);
    x->cut[a] = g_new0(float, 2 * (gsize)x->cut_n);
  }
  x->dec[0] = skim_decim_new(x->M, N_OUT, x->fs, CUT_HZ, x->taps);
}

SkimHdNcdxf *skim_hd_ncdxf_new(const SkimHdNcdxfConfig *cfg, guint nb, const char *const *names,
                               const double *centres, const double *rates) {
  SkimHdNcdxf *h = g_new0(SkimHdNcdxf, 1);
  g_mutex_init(&h->lock);
  h->file.fd = h->pfile.fd = -1;
  h->nb = nb;
  h->rx = g_new0(Rx, nb);
  h->clock_ppm = cfg->clock_ppm;
  h->have_pos = cfg->have_pos;
  guint n = 0;
  for (guint k = 0; k < SKIM_NCDXF_BANDS; k++) {
    for (guint b = 0; b < nb && !h->name[k]; b++) {
      if (h->rx[b].used || !skim_ncdxf_covers(centres[b], rates[b], k)) { continue; }
      rx_start(&h->rx[b], b, k, centres[b], rates[b], cfg->path_us ? cfg->path_us[b] : 0);
      h->name[k] = g_strdup(names[b]);
      n++;
    }
  }
  if (!n) {
    skim_hd_ncdxf_free(h);
    return NULL;
  }
  for (guint i = 0; i < SKIM_NCDXF_N; i++) {
    Beacon *b = &h->bc[i];
    b->km = h->have_pos ? skim_ncdxf_km(cfg->lat, cfg->lon, SKIM_NCDXF_BEACON[i].lat, SKIM_NCDXF_BEACON[i].lon) : NAN;
    b->az = h->have_pos ? skim_ncdxf_az(cfg->lat, cfg->lon, SKIM_NCDXF_BEACON[i].lat, SKIM_NCDXF_BEACON[i].lon) : NAN;
    /* up to the layer and back: a little longer than along the ground */
    b->t_short = SKIM_NCDXF_KEY_S + (h->have_pos ? b->km * 1.04 / 299792 : 0.065);
    b->t_long = h->have_pos && b->km > LONG_KM ? SKIM_NCDXF_KEY_S + (40030 - b->km) * 1.03 / 299792 : -1;
  }
  if (cfg->dir) {
    h->dir = g_strdup(cfg->dir);
    g_mkdir_with_parents(h->dir, 0700);
    file_open(&h->file, h->dir, "ncdxf.bin", MAGIC, sizeof(Row), sizeof(HRow));
    file_open(&h->pfile, h->dir, "ncdxf-power.bin", MAGIC_W, sizeof(PRow), sizeof(PHRow));
    known_load(h);
    h->spath = g_build_filename(h->dir, "ncdxf-status.csv", NULL);
    char *t = NULL;
    if (cfg->status_url && g_file_get_contents(h->spath, &t, NULL, NULL)) { skim_ncdxf_parse_status(t, &h->off, h->off_at); }
    g_free(t);
    const gint64 key = g_get_real_time() / G_USEC_PER_SEC / SKIM_NCDXF_CYCLE_S;
    Row r[RECENT];
    PRow w[RECENT];
    rows_read(h, key - RECENT + 1, RECENT, r, w);
    for (guint i = 0; i < RECENT; i++) {
      if (!r[i].key) { continue; }
      h->recent[r[i].key % RECENT] = r[i];
      h->power[r[i].key % RECENT] = w[i];
      h->power[r[i].key % RECENT].key = r[i].key;
    }
  }
  h->url = g_strdup(cfg->status_url);
  return h;
}

void skim_hd_ncdxf_free(SkimHdNcdxf *h) {
  if (!h) { return; }
  if (h->fetch) { g_thread_join(h->fetch); }
  g_mutex_lock(&h->lock);
  rows_write(h, 0, TRUE);
  known_save(h);
  g_mutex_unlock(&h->lock);
  if (h->file.fd >= 0) { close(h->file.fd); }
  if (h->pfile.fd >= 0) { close(h->pfile.fd); }
  for (guint b = 0; b < h->nb; b++) {
    Rx *x = &h->rx[b];
    for (guint a = 0; a < 2; a++) {
      skim_decim_free(x->dec[a]);
      g_free(x->ring[a]);
      g_free(x->cut[a]);
    }
    skim_ncdxf_det_free(x->det);
  }
  for (guint k = 0; k < SKIM_NCDXF_BANDS; k++) { g_free(h->name[k]); }
  g_free(h->rx);
  g_free(h->dir);
  g_free(h->file.path);
  g_free(h->pfile.path);
  g_free(h->spath);
  g_free(h->url);
  g_mutex_clear(&h->lock);
  g_free(h);
}

gboolean skim_hd_ncdxf_band_used(const SkimHdNcdxf *h, guint b) { return h && b < h->nb && h->rx[b].used; }

void skim_hd_ncdxf_set_hit_cb(SkimHdNcdxf *h, SkimHdNcdxfHitCb cb, gpointer user) {
  g_mutex_lock(&h->lock);
  h->cb = cb;
  h->cb_user = user;
  g_mutex_unlock(&h->lock);
}

void skim_hd_ncdxf_set_ppm(SkimHdNcdxf *h, double clock_ppm) {
  if (!h || !isfinite(clock_ppm)) { return; }
  g_mutex_lock(&h->lock);
  h->clock_ppm = clock_ppm;
  g_mutex_unlock(&h->lock);
}

void skim_hd_ncdxf_tick(SkimHdNcdxf *h, gint64 now_us) {
  if (!h) { return; }
  const gint64 now = now_us / G_USEC_PER_SEC;
  g_mutex_lock(&h->lock);
  rows_write(h, now, FALSE);
  if (now - h->known_at >= 600) {
    known_save(h);
    h->known_at = now;
  }
  g_mutex_unlock(&h->lock);
  status_tick(h, now);
}

/* ---- what the page gets ----------------------------------------------------------------- */

/* A frequency's last hour: how many beacons were heard, how many measured (lock held). */
static void last_hour(const SkimHdNcdxf *h, guint k, guint *heard, guint *n) {
  const gint64 top = g_get_real_time() / G_USEC_PER_SEC / SKIM_NCDXF_CYCLE_S;
  *heard = *n = 0;
  for (guint b = 0; b < SKIM_NCDXF_N; b++) {
    gboolean any = FALSE, yes = FALSE;
    for (guint i = 0; i < RECENT; i++) {
      const Row *r = &h->recent[i];
      if (!r->key || r->key <= top - 20) { continue; }
      any |= state(&r->c[k][b]) != SKIM_NCDXF_NONE;
      yes |= state(&r->c[k][b]) == SKIM_NCDXF_HEARD;
    }
    *n += any;
    *heard += yes;
  }
}

static void bands_json(const SkimHdNcdxf *h, GString *o) {
  g_string_append_c(o, '[');
  for (guint k = 0, first = 1; k < SKIM_NCDXF_BANDS; k++) {
    if (!h->name[k]) { continue; }
    guint hd, n;
    last_hour(h, k, &hd, &n);
    g_string_append_printf(o, "%s{\"band\":\"%s\",\"khz\":%.0f,\"on\":\"", first ? "" : ",", SKIM_NCDXF_BAND[k], SKIM_NCDXF_HZ[k] / 1000);
    skim_json_append(o, h->name[k]);
    g_string_append_printf(o, "\",\"heard\":%u,\"measured\":%u}", hd, n);
    first = 0;
  }
  g_string_append_c(o, ']');
}

char *skim_hd_ncdxf_status_json(SkimHdNcdxf *h) {
  if (!h) { return g_strdup("{\"on\":false}"); }
  GString *o = g_string_new("{\"on\":true,\"bands\":");
  g_mutex_lock(&h->lock);
  bands_json(h, o);
  g_string_append_c(o, '}');
  g_mutex_unlock(&h->lock);
  return g_string_free(o, FALSE);
}

typedef struct { guint n, heard, dash; double snr, lvl; } Sum;

/* How strong a beacon came over its turns: the dB over the floor, a turn not heard
 * as none — so a band heard in every turn outdoes one heard once as loud. */
static double strength(const Sum *s) { return s->heard ? MAX(1.0, s->snr / s->heard + FLOOR_DB) * s->heard / s->n : 0; }

static void sum_add(Sum *s, const Cell *c) {
  const int st = state(c);
  if (st == SKIM_NCDXF_NONE) { return; }
  s->n++;
  if (st != SKIM_NCDXF_HEARD) { return; }
  s->heard++;
  s->snr += c->snr / 2.0;
  s->lvl -= c->lvl;
  s->dash = MAX(s->dash, dashes(c));
}

static void sum_hour(Sum *s, const HCell *c) {
  s->n += c->n;
  s->heard += c->heard;
  s->snr += c->heard * (c->snr / 2.0);
  s->lvl -= (double)c->heard * c->lvl;
}

/* One beacon on one band: "st" a letter a bucket (. not measured, - silent,
 * h heard; a maybe that stayed alone is silent), its SNR, the level (full) and how many cycles of how many
 * (many: a bucket holds more than one), the dashes heard. */
static void place_json(GString *o, const SkimHdNcdxf *h, guint b) {
  const SkimNcdxfBeacon *c = &SKIM_NCDXF_BEACON[b];
  g_string_append_printf(o, "\"call\":\"%s\",\"place\":\"%s\",\"cont\":\"%s\",\"off\":%s,", c->call, c->place, c->cont, h->off >> b & 1 ? "true" : "false");
  if (isnan(h->bc[b].km)) { g_string_append(o, "\"km\":null,\"az\":null"); }
  else { g_string_append_printf(o, "\"km\":%.0f,\"az\":%.0f", 100 * rint(h->bc[b].km / 100), fmod(rint(h->bc[b].az), 360)); }
}

static void series_json(GString *o, const Sum *s, guint n, gboolean many, gboolean lvl, gboolean hours) {
  g_string_append(o, "\"st\":\"");
  for (guint i = 0; i < n; i++) { g_string_append_c(o, !s[i].n ? '.' : s[i].heard ? 'h' : '-'); }
  g_string_append(o, "\",\"snr\":[");
  for (guint i = 0; i < n; i++) {
    if (s[i].heard) { g_string_append_printf(o, "%s%.1f", i ? "," : "", s[i].snr / s[i].heard); } else { g_string_append(o, i ? ",null" : "null"); }
  }
  g_string_append_c(o, ']');
  if (lvl) {
    g_string_append(o, ",\"lvl\":[");
    for (guint i = 0; i < n; i++) {
      if (s[i].heard) { g_string_append_printf(o, "%s%.0f", i ? "," : "", s[i].lvl / s[i].heard); } else { g_string_append(o, i ? ",null" : "null"); }
    }
    g_string_append_c(o, ']');
  }
  if (!hours) {
    g_string_append(o, ",\"dash\":\"");
    for (guint i = 0; i < n; i++) { g_string_append_c(o, (char)('0' + s[i].dash)); }
    g_string_append_c(o, '"');
  }
  if (many) {
    for (int w = 0; w < 2; w++) {
      g_string_append(o, w ? ",\"n\":[" : ",\"heard\":[");
      for (guint i = 0; i < n; i++) { g_string_append_printf(o, "%s%u", i ? "," : "", w ? s[i].n : s[i].heard); }
      g_string_append_c(o, ']');
    }
  }
}

/* A beacon's four powers in a bucket: the dB of each over the turns it was heard in. */
typedef struct { double v[SKIM_NCDXF_DASHES]; guint n[SKIM_NCDXF_DASHES]; } PSum;

static void watts_json(GString *o, const PSum *p, guint n, gboolean many) {
  g_string_append(o, ",\"watts\":[");
  for (guint q = 0; q < SKIM_NCDXF_DASHES; q++) {
    g_string_append(o, q ? ",{\"snr\":[" : "{\"snr\":[");
    for (guint i = 0; i < n; i++) {
      if (p[i].n[q]) { g_string_append_printf(o, "%s%.1f", i ? "," : "", p[i].v[q] / p[i].n[q]); } else { g_string_append(o, i ? ",null" : "null"); }
    }
    g_string_append_c(o, ']');
    if (many) {
      g_string_append(o, ",\"heard\":[");
      for (guint i = 0; i < n; i++) { g_string_append_printf(o, "%s%u", i ? "," : "", p[i].n[q]); }
      g_string_append_c(o, ']');
    }
    g_string_append_c(o, '}');
  }
  g_string_append_c(o, ']');
}

char *skim_hd_ncdxf_json(SkimHdNcdxf *h, const char *band, const char *call, gint64 t0, guint step_s, guint n) {
  if (!h) { return g_strdup("{\"on\":false}"); }
  n = MIN(n, SKIM_NCDXF_MAX_BUCKETS);
  step_s = CLAMP(step_s, 60u, 31u * 86400u);
  int sel = -1;
  const gboolean all = g_strcmp0(band, "all") == 0;
  for (guint k = 0; k < SKIM_NCDXF_BANDS; k++) {
    if (h->name[k] && (sel < 0 || g_strcmp0(band, SKIM_NCDXF_BAND[k]) == 0)) { sel = (int)k; }
  }
  const int one = skim_ncdxf_find(call);
  /* the cycles for up to a fortnight, the hours beyond */
  const gint64 end = t0 + (gint64)step_s * n;
  const gboolean hours = end - t0 > 15 * 86400 || t0 < g_get_real_time() / G_USEC_PER_SEC - 89 * 86400;
  const gint64 unit = hours ? 3600 : SKIM_NCDXF_CYCLE_S, k0 = MAX(1, t0 / unit - 1);
  const guint nr = n && t0 > 0 ? (guint)MIN((end - 1) / unit - k0 + 2, (gint64)(hours ? N2 : N1)) : 0;
  void *rows = g_malloc0_n(MAX(nr, 1u), sizeof(Row)), *pws = one >= 0 ? g_malloc0_n(MAX(nr, 1u), hours ? sizeof(PHRow) : sizeof(PRow)) : NULL;
  PSum *pw = one >= 0 ? g_new0(PSum, (gsize)MAX(n, 1u) * SKIM_NCDXF_BANDS) : NULL;   /* [k][n] */
  /* a beacon's line, one beacon's on each band, and with "all" each beacon's on each band */
  Sum *s = g_new0(Sum, (gsize)MAX(n, 1u) * (SKIM_NCDXF_N + SKIM_NCDXF_BANDS + (all ? SKIM_NCDXF_N * SKIM_NCDXF_BANDS : 0)));
  Sum *each = s + (gsize)n * (SKIM_NCDXF_N + SKIM_NCDXF_BANDS);   /* [b][k][n] */
  GString *o = g_string_new("{\"on\":true,\"bands\":");
  g_mutex_lock(&h->lock);
  bands_json(h, o);
  g_string_append_printf(o, ",\"band\":\"%s\",\"off_at\":\"%s\",\"t0\":%" G_GINT64_FORMAT ",\"step_s\":%u,\"n\":%u", all ? "all" : SKIM_NCDXF_BAND[sel],
                         h->off_at, t0, step_s, n);
  if (nr && hours) {
    file_read(&h->file, TRUE, k0, nr, rows);
    if (pws) { file_read(&h->pfile, TRUE, k0, nr, pws); }
  } else if (nr) {
    rows_read(h, k0, nr, rows, pws);
  }
  g_mutex_unlock(&h->lock);
  for (guint i = 0; nr && i < n; i++) {
    /* the cycles that begin in the bucket; of a bucket shorter than one the
     * cycle its middle lies in */
    const gint64 a = t0 + (gint64)i * step_s;
    gint64 r0 = (a + unit - 1) / unit, r1 = (a + step_s + unit - 1) / unit;
    if (step_s <= unit) { r0 = (a + step_s / 2) / unit; r1 = r0 + 1; }
    for (gint64 r = MAX(r0, k0); r < r1 && r < k0 + nr; r++) {
      for (guint b = 0; all && b < SKIM_NCDXF_N; b++) {
        for (guint k = 0; k < SKIM_NCDXF_BANDS; k++) {
          Sum *v = &each[(b * SKIM_NCDXF_BANDS + k) * n + i];
          if (hours) { sum_hour(v, &((HRow *)rows)[r - k0].c[k][b]); } else { sum_add(v, &((Row *)rows)[r - k0].c[k][b]); }
        }
      }
      for (guint b = 0; !all && b < SKIM_NCDXF_N; b++) {
        if (hours) { sum_hour(&s[b * n + i], &((HRow *)rows)[r - k0].c[sel][b]); } else { sum_add(&s[b * n + i], &((Row *)rows)[r - k0].c[sel][b]); }
      }
      for (guint k = 0; one >= 0 && k < SKIM_NCDXF_BANDS; k++) {
        Sum *v = &s[(SKIM_NCDXF_N + k) * n + i];
        if (hours) { sum_hour(v, &((HRow *)rows)[r - k0].c[k][one]); } else { sum_add(v, &((Row *)rows)[r - k0].c[k][one]); }
        PSum *w = &pw[k * n + i];
        for (guint q = 0; q < SKIM_NCDXF_DASHES; q++) {
          const guint8 *p = hours ? ((PHRow *)pws)[r - k0].c[k][one].p : ((PRow *)pws)[r - k0].p[k][one];
          const guint m = hours ? ((PHRow *)pws)[r - k0].c[k][one].n[q] : p[q] && state(&((Row *)rows)[r - k0].c[k][one]) == SKIM_NCDXF_HEARD;
          w->v[q] += (double)m * ((int)p[q] - 128) / 2.0;
          w->n[q] += m;
        }
      }
    }
  }
  const gboolean many = hours || step_s > SKIM_NCDXF_CYCLE_S;
  /* "all": a beacon's best band in each bucket, and every band it was heard on */
  char *best = g_malloc0((gsize)SKIM_NCDXF_N * (n + 1)), *heard = g_malloc0((gsize)SKIM_NCDXF_N * (n + 1));
  for (guint b = 0; all && b < SKIM_NCDXF_N; b++) {
    for (guint i = 0; i < n; i++) {
      int top = -1;
      guint on = 0;
      for (guint k = 0; k < SKIM_NCDXF_BANDS; k++) {
        const Sum *v = &each[(b * SKIM_NCDXF_BANDS + k) * n + i];
        if (v->heard) { on |= 1u << k; }
        if (v->n && (top < 0 || strength(v) > strength(&each[(b * SKIM_NCDXF_BANDS + top) * n + i]))) { top = (int)k; }
      }
      if (top >= 0) { s[b * n + i] = each[(b * SKIM_NCDXF_BANDS + (guint)top) * n + i]; }
      best[b * (n + 1) + i] = on ? (char)('0' + top) : '.';
      heard[b * (n + 1) + i] = "0123456789abcdefghijklmnopqrstuv"[on];
    }
  }
  g_string_append(o, ",\"beacons\":[");
  for (guint b = 0; b < SKIM_NCDXF_N; b++) {
    g_string_append(o, b ? ",{" : "{");
    place_json(o, h, b);
    g_string_append_printf(o, ",\"at\":%u,", skim_ncdxf_slot_s(all ? 0 : (guint)sel, b));
    if (all) { g_string_append_printf(o, "\"best\":\"%s\",\"on\":\"%s\",", best + b * (n + 1), heard + b * (n + 1)); }
    series_json(o, s + b * n, n, many, FALSE, hours);
    g_string_append_c(o, '}');
  }
  g_string_append_c(o, ']');
  if (one >= 0) {
    g_string_append_printf(o, ",\"one\":{\"call\":\"%s\",\"bands\":{", SKIM_NCDXF_BEACON[one].call);
    for (guint k = 0, first = 1; k < SKIM_NCDXF_BANDS; k++) {
      if (!h->name[k]) { continue; }
      g_string_append_printf(o, "%s\"%s\":{", first ? "" : ",", SKIM_NCDXF_BAND[k]);
      series_json(o, s + (SKIM_NCDXF_N + k) * n, n, many, TRUE, hours);
      g_string_append_c(o, '}');
      first = 0;
    }
    g_string_append_c(o, '}');
    /* its four powers on the band shown; with "all" on its best one in each bucket */
    PSum *w = g_new0(PSum, MAX(n, 1u));
    for (guint i = 0; i < n; i++) {
      const char c = best[(guint)one * (n + 1) + i];
      if (!all || c != '.') { w[i] = pw[(all ? (guint)(c - '0') : (guint)sel) * n + i]; }
    }
    watts_json(o, w, n, many);
    g_free(w);
    g_string_append_c(o, '}');
  }
  g_string_append_c(o, '}');
  g_free(pws);
  g_free(pw);
  g_free(best);
  g_free(heard);
  g_free(s);
  g_free(rows);
  return g_string_free(o, FALSE);
}

/* ---- as it goes: the map's beacons, the palette's detector ------------------------------ */

static void num(GString *o, const char *key, double v, const char *fmt) {
  char a[G_ASCII_DTOSTR_BUF_SIZE];
  g_string_append_printf(o, ",\"%s\":%s", key, isfinite(v) ? g_ascii_formatd(a, sizeof a, fmt, v) : "null");
}

/* A call's marks, ms from its start. */
static void marks_json(GString *o, guint b) {
  double m[SKIM_NCDXF_MARKS][2];
  const guint n = skim_ncdxf_marks(SKIM_NCDXF_BEACON[b].call, m);
  g_string_append(o, ",\"marks\":[");
  for (guint i = 0; i < n; i++) { g_string_append_printf(o, "%s[%.0f,%.0f]", i ? "," : "", 1000 * m[i][0], 1000 * m[i][1]); }
  g_string_append_c(o, ']');
}

/* Each beacon's last turn on each band, and the last one it was heard in (lock held). */
static void turns_json(const SkimHdNcdxf *h, GString *o) {
  const gint64 top = g_get_real_time() / G_USEC_PER_SEC / SKIM_NCDXF_CYCLE_S;
  g_string_append(o, ",\"beacons\":[");
  for (guint b = 0; b < SKIM_NCDXF_N; b++) {
    g_string_append(o, b ? ",{" : "{");
    place_json(o, h, b);
    g_string_append_printf(o, ",\"lat\":%.2f,\"lon\":%.2f,\"on\":{", SKIM_NCDXF_BEACON[b].lat, SKIM_NCDXF_BEACON[b].lon);
    for (guint k = 0, first = 1; k < SKIM_NCDXF_BANDS; k++) {
      const Row *last = NULL, *yes = NULL;
      for (guint i = 0; i < RECENT && h->name[k]; i++) {
        const Row *r = &h->recent[i];
        if (!r->key || r->key <= top - RECENT || state(&r->c[k][b]) == SKIM_NCDXF_NONE) { continue; }
        if (!last || r->key > last->key) { last = r; }
        if (state(&r->c[k][b]) == SKIM_NCDXF_HEARD && (!yes || r->key > yes->key)) { yes = r; }
      }
      if (!last) { continue; }
      const gint64 in = skim_ncdxf_slot_s(k, b);
      static const char ST[] = ".-mh";
      g_string_append_printf(o, "%s\"%s\":{\"st\":\"%c\",\"at\":%" G_GINT64_FORMAT, first ? "" : ",", SKIM_NCDXF_BAND[k], ST[state(&last->c[k][b])],
                             last->key * SKIM_NCDXF_CYCLE_S + in);
      if (yes) {
        g_string_append_printf(o, ",\"heard\":%" G_GINT64_FORMAT, yes->key * SKIM_NCDXF_CYCLE_S + in);
        num(o, "snr", yes->c[k][b].snr / 2.0, "%.1f");
        const guint8 *w = h->power[yes - h->recent].p[k][b];
        g_string_append(o, ",\"w\":[");            /* what was left of 100, 10, 1, 0.1 W */
        for (guint q = 0; q < SKIM_NCDXF_DASHES && w[q]; q++) { g_string_append_printf(o, "%s%.1f", q ? "," : "", (w[q] - 128) / 2.0); }
        g_string_append_c(o, ']');
      }
      g_string_append_c(o, '}');
      first = 0;
    }
    g_string_append(o, "}}");
  }
  g_string_append_c(o, ']');
}

static void live_json(const SkimHdNcdxf *h, guint k, GString *o) {
  const Live *v = &h->live[k];
  const SkimNcdxfView *w = &h->see[k].v;
  if (!v->utc) { return; }
  g_string_append_printf(o, ",\"live\":{\"utc\":%" G_GINT64_FORMAT ",\"call\":\"%s\",\"known\":%s", v->utc, SKIM_NCDXF_BEACON[v->b].call, v->known ? "true" : "false");
  marks_json(o, v->b);
  if (v->known) {
    num(o, "hz", v->f, "%.1f");
    num(o, "t_ms", 1000 * v->t, "%.0f");
    /* a dot's length every half a dot, as the detector's trace; over the noise of the slot before */
    const guint i0 = (v->first + 2) / 3;
    double fs = OUT_HZ;
    for (guint b = 0; b < h->nb; b++) { if (h->rx[b].used && h->rx[b].k == k) { fs = h->rx[b].fs; } }
    g_string_append_printf(o, ",\"from_ms\":%.0f,\"step_ms\":%.0f,\"v\":[", 1000 * (3 * i0 + 3) * LIVE_BIN_S, 3000 * LIVE_BIN_S);
    for (guint i = i0; w->n0[0] > 0 && 3 * i + 6 <= v->bins; i++) {
      double p = 0;
      guint n = 0;
      for (guint a = 0; a < 2; a++) {
        if (!(w->n0[a] > 0)) { continue; }
        double re = 0, im = 0;
        for (guint q = 3 * i; q < 3 * i + 6; q++) { re += v->sum[a][q][0]; im += v->sum[a][q][1]; }
        p += (re * re + im * im) / (fs * fs) / (w->n0[a] * SKIM_NCDXF_DOT_S);
        n++;
      }
      g_string_append_printf(o, "%s%ld", i > i0 ? "," : "", p > 1e-3 ? CLAMP(lrint(10 * log10(p / n)), -30L, 90L) : -30L);
    }
    g_string_append_c(o, ']');
  }
  g_string_append_c(o, '}');
}

static void see_json(const SkimHdNcdxf *h, guint k, GString *o) {
  const See *e = &h->see[k];
  if (!e->utc) { return; }
  const double mhz = SKIM_NCDXF_HZ[k] * 1e-6;
  const gboolean longway = e->w.t1 >= 0 && fabs(e->o.t - e->w.t1) < fabs(e->o.t - e->w.t0);
  g_string_append_printf(o, ",\"last\":{\"utc\":%" G_GINT64_FORMAT ",\"call\":\"%s\",\"st\":\"%c\",\"wide\":%s,\"long\":%s", e->utc, SKIM_NCDXF_BEACON[e->b].call,
                         e->st == SKIM_NCDXF_HEARD ? 'h' : e->st == SKIM_NCDXF_MAYBE ? 'm' : '-', e->wide ? "true" : "false", longway ? "true" : "false");
  marks_json(o, e->b);
  num(o, "score", e->o.score, "%.1f");
  num(o, "match", e->o.match, "%.2f");
  num(o, "rival", e->o.rival, "%.2f");
  num(o, "hz", e->o.f, "%.2f");
  num(o, "ppm", e->o.f / mhz, "%.2f");
  num(o, "t_ms", 1000 * e->o.t, "%.0f");
  num(o, "snr", e->o.snr, "%.1f");
  num(o, "a", e->o.snr_ant[0], "%.1f");
  num(o, "b", e->o.snr_ant[1], "%.1f");
  num(o, "noise", e->o.noise, "%.1f");           /* dBFS in 1 Hz */
  char a[G_ASCII_DTOSTR_BUF_SIZE];
  g_string_append_printf(o, ",\"dashes\":%u,\"w\":[", e->o.dashes);
  for (guint q = 0; q < SKIM_NCDXF_DASHES; q++) {
    g_string_append_printf(o, "%s%s", q ? "," : "", isfinite(e->o.dash[q]) ? g_ascii_formatd(a, sizeof a, "%.1f", e->o.dash[q]) : "null");
  }
  g_string_append_c(o, ']');
  num(o, "w_min", 10 * log10(SKIM_NCDXF_DASH_ON / 2500), "%.1f");   /* … and what one must have to be heard */
  g_string_append(o, ",\"look\":{\"hz\":");
  g_string_append(o, g_ascii_formatd(a, sizeof a, "%.1f", e->w.f0));
  num(o, "pm_hz", e->w.df, "%.1f");
  num(o, "t_ms", 1000 * e->w.t0, "%.0f");
  if (e->w.t1 >= 0) { num(o, "t2_ms", 1000 * e->w.t1, "%.0f"); }
  num(o, "pm_ms", 1000 * e->w.dt, "%.0f");
  g_string_append_printf(o, "},\"trace\":{\"from_ms\":%.0f,\"step_ms\":%.0f,\"v\":[", 1000 * SKIM_NCDXF_TRACE_T0, 500 * SKIM_NCDXF_DOT_S);
  for (guint i = 0; i < e->v.n; i++) { g_string_append_printf(o, "%s%d", i ? "," : "", e->v.db[i]); }
  g_string_append_printf(o, "]},\"by_hz\":{\"from\":%s", g_ascii_formatd(a, sizeof a, "%.1f", e->v.f0));
  num(o, "step", e->v.df, "%.1f");
  g_string_append(o, ",\"v\":[");
  for (guint i = 0; i < e->v.nf; i++) { g_string_append_printf(o, "%s%s", i ? "," : "", g_ascii_formatd(a, sizeof a, "%.1f", e->v.score[i])); }
  g_string_append(o, "]},\"keys\":[");
  for (guint i = 0; i < SKIM_NCDXF_N; i++) { g_string_append_printf(o, "%s%s", i ? "," : "", g_ascii_formatd(a, sizeof a, "%.2f", e->v.key[i])); }
  g_string_append(o, "]}");
}

char *skim_hd_ncdxf_now_json(SkimHdNcdxf *h, const char *band, gint64 since, gint64 now_us) {
  if (!h) { return g_strdup("{\"on\":false}"); }
  int k = -1;
  for (guint i = 0; band && i < SKIM_NCDXF_BANDS; i++) { if (h->name[i] && !strcmp(band, SKIM_NCDXF_BAND[i])) { k = (int)i; } }
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"on\":true,\"now\":%" G_GINT64_FORMAT ",\"bands\":", now_us / 1000);
  g_mutex_lock(&h->lock);
  bands_json(h, o);
  g_string_append_printf(o, ",\"seq\":%u", h->seq);
  const gboolean fresh = since != (gint64)h->seq;
  if (fresh) { turns_json(h, o); }
  if (k >= 0) {
    h->live[k].until = g_get_monotonic_time() + WATCH_US;
    g_string_append_printf(o, ",\"band\":\"%s\",\"khz\":%.0f", SKIM_NCDXF_BAND[k], SKIM_NCDXF_HZ[k] / 1000);
    num(o, "maybe", S_MAYBE, "%.0f");
    num(o, "heard", S_STRONG, "%.0f");
    num(o, "wide", S_WIDE, "%.0f");
    num(o, "key", K_STRONG, "%.2f");
    live_json(h, (guint)k, o);
    if (fresh) { see_json(h, (guint)k, o); }
  }
  g_mutex_unlock(&h->lock);
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}

/* ---- an opening of the band, for its conditions (prop.h) -------------------------------- */

gboolean skim_hd_ncdxf_opening(SkimHdNcdxf *h, guint b, gint64 t0, gint64 t1, SkimHdNcdxfOpening *out) {
  memset(out, 0, sizeof *out);
  if (!skim_hd_ncdxf_band_used(h, b) || t1 <= t0) { return FALSE; }
  const guint k = h->rx[b].k;
  const gint64 k0 = (t0 + SKIM_NCDXF_CYCLE_S - 1) / SKIM_NCDXF_CYCLE_S;
  const guint n = (guint)CLAMP((t1 + SKIM_NCDXF_CYCLE_S - 1) / SKIM_NCDXF_CYCLE_S - k0, 0, 3 * 480);
  Row *r = g_new(Row, MAX(n, 1u));
  Sum s[SKIM_NCDXF_N] = { { 0 } };
  g_mutex_lock(&h->lock);
  rows_read(h, k0, n, r, NULL);
  g_mutex_unlock(&h->lock);
  for (guint i = 0; i < n; i++) { for (guint j = 0; j < SKIM_NCDXF_N; j++) { sum_add(&s[j], &r[i].c[k][j]); } }
  g_free(r);
  for (guint j = 0; j < SKIM_NCDXF_N; j++) {
    out->b[j].n = s[j].n;
    out->b[j].heard = s[j].heard;
    out->b[j].snr = s[j].heard ? s[j].snr / s[j].heard : NAN;
    out->b[j].strength = strength(&s[j]);
    out->b[j].km = h->bc[j].km;
    out->cycles = MAX(out->cycles, s[j].n);
  }
  return out->cycles > 0;
}
