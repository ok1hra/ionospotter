/* ohf.c — OHF (open-hf-2800) beside the skimmer (ohf.h).
 *
 * A dial: digi_rx's stream (100 ms blocks) → a queue → its writer thread,
 * which keeps ionospotter-ohfd running and writes the audio to its stdin (a
 * gap in the IQ becomes that much silence, so the helper's clock stays the
 * dial's; a gap over a minute or a helper that died starts a new one) → its
 * reader thread takes the helper's lines (ohfd_main.c): the events for the
 * page, the senders spotted, what was sent kept on disk.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "ohf.h"

#include <errno.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "digi_rx.h"
#include "json.h"
#include "../engine/callsign.h"

char *skim_ohf_find_decoder(void) {
  char *self = g_file_read_link("/proc/self/exe", NULL);
  if (self) {
    char *dir = g_path_get_dirname(self);
    const char *const tries[] = { "ionospotter-ohfd", "../ionospotter-ohfd", NULL };
    for (const char *const *t = tries; *t; t++) {
      char *p = g_build_filename(dir, *t, NULL);
      if (g_file_test(p, G_FILE_TEST_IS_EXECUTABLE) && !g_file_test(p, G_FILE_TEST_IS_DIR)) {
        char *c = g_canonicalize_filename(p, NULL);
        g_free(p); g_free(dir); g_free(self);
        return c;
      }
      g_free(p);
    }
    g_free(dir);
    g_free(self);
  }
  return g_find_program_in_path("ionospotter-ohfd");
}

/* ---- the whole ------------------------------------------------------------------- */

typedef struct {
  gint64  start_ms;
  guint   n, src;                      /* src: merged — 0 the combination, 1 A, 2 B */
  gint16  pcm[];
} Chunk;

enum { K_BURST, K_FRAME, K_TEXT, K_FILE, K_DEEP };
static const char *const KIND[] = { "burst", "frame", "text", "file", "deep" };

/* an OHFD frame as the DX cluster says it: what, never its words — the first word
 * of the decoder's brief (ohfd_payload_brief: BEACON BALLOON WEATHER TELEMETRY TEXT
 * SPOT POSITION PAGE SITREP CONTROL), its capitals only */
static void deep_what(const char *brief, char *out, gsize n) {
  gsize k = 0;
  while (k + 1 < n && k < 12 && g_ascii_isupper(brief[k])) { out[k] = brief[k]; k++; }
  out[k] = 0;
  if (!k) { g_strlcpy(out, "RAW", n); }
}

typedef struct {
  gint64  id, t_ms;
  guint   slot;
  int     kind;
  double  hz, snr, evm;
  char    call[16], gear[4], ft[16], src[16], dst[16], st[12];
  guint64 bytes;                       /* frame: application bytes; text/file: its length */
  gboolean beacon, hdr, pay, dup;
  char    grid[8];
  int     pwr;
  guint   caps;
  char   *text;                        /* text: what was sent (≤ 4 kB kept here) */
  char   *file;                        /* file: its path under the save dir      */
  guint    det, hdrm, paym;             /* merged: the streams that detected / read /
                                         * decoded it (bit 0 the combination, 1 A, 2 B) */
  char    fname[128];
  guint64 fsize;
  gboolean sha_ok, complete;
  /* deep: an OHFD frame (its call whole, suffix and SSID in it) */
  char    tier[8], stage[6], raw[32], brief[64];
  double  drift;
  guint   seq, schema;
  gboolean has_pwr;
  char   *payload;                     /* its JSON (ohfd_payload_json)           */
} Item;

typedef struct _SkimHdOhf SkimHdOhf;
typedef struct _Slot Slot;

typedef struct {                       /* a stream's front end → its slot      */
  Slot  *s;
  guint  src;
} SrcCtx;

/* merged decoding's counts (status.json "rx"[].div, as JTTY's) */
typedef struct {
  guint64 all, n[3], only[3];          /* bursts whose header was read: by any, by
                                        * each stream, by that stream alone      */
  gint64  since;
} OhfDiv;

struct _Slot {
  SkimHdOhf  *o;
  guint       idx, rx;
  char        band[8];
  double      dial_hz;
  gboolean    narrow;
  SkimDigiRx *drx;
  gboolean    merged;                  /* [phase] merged_ohf: A's and B's own beside */
  SkimDigiRx *drx_ab[2];               /* … their front ends                    */
  SrcCtx      ctx[3];
  GAsyncQueue *q;                      /* Chunk *, start_ms < 0 = stop          */
  GThread    *writer;
  GSubprocess *proc;
  GThread    *reader;
  guint       run;
  gint64      origin_ms;
  gint64      fed, fed_s[3];           /* samples written (merged: each stream's;
                                        * a worker's: what went to it)           */
  double      took_frac;               /* … the part of a sample not counted yet */
  /* the burst whose payload the next lines are about (reader's) */
  char        pend_call[16];
  gint64      pend_ms;
  double      pend_hz, pend_snr;
  guint       pend_len, pend_alone, last_alone;
  gboolean    pending;
  OhfDiv      div;                     /* lock held                              */
  gboolean    remote;                  /* a worker decodes it (no IQ, no helper) */
  guint       rrun;                    /* … the worker's run of its last line    */
  gboolean    deep;                    /* OHFD scanned here (--deep)             */
  /* its helper's E line (this run's) and the runs' before: lock held */
  guint64     deep_scans, deep_scans0, deep_frames;
  double      deep_ms, deep_ms0, deep_drop, deep_drop0;
  guint       deep_run;
  gint64      deep_seen_ms;            /* wall ms of its last E or D line: scanned now */
};

struct _SkimHdOhf {
  SkimHdOhfConfig cfg;
  char        *decoder, *save_dir;
  guint        nb;
  Slot         slot[SKIM_OHF_MAX_SLOTS];
  guint        nslots;
  SkimOhfDial  dials[SKIM_OHF_MAX_SLOTS];
  char         dial_band[SKIM_OHF_MAX_SLOTS][8];
  guint        ndials;
  GMutex       lock;                   /* items, fold, counters, the day file   */
  GQueue       items;                  /* Item *, oldest first                  */
  gint64       next_id;
  GHashTable  *fold;                   /* "CALL band" → last spot (s)            */
  guint64      bursts, headers, payloads, frames, texts, files, spots, restarts, deeps;
  guint64      sacks;                  /* Short-SACKs overheard (0.6.1), apart from headers */
  /* the disk */
  FILE        *day_fp;
  char         day[16];
  gint64       next_prune;             /* monotonic s                            */
  guint64      saved_bytes;
};

static gint64 now_ms(void) { return g_get_real_time() / 1000; }

static void item_free(gpointer p) {
  Item *it = p;
  g_free(it->text);
  g_free(it->file);
  g_free(it->payload);
  g_free(it);
}

/* ---- the disk ---------------------------------------------------------------------- */

static gint64 path_bytes(const char *path, int depth) {
  GStatBuf st;
  if (g_lstat(path, &st) != 0) { return 0; }
  if (!S_ISDIR(st.st_mode)) { return (gint64)st.st_size; }
  if (depth > 3) { return 0; }
  gint64 sum = 0;
  GDir *d = g_dir_open(path, 0, NULL);
  if (!d) { return 0; }
  const char *nm;
  while ((nm = g_dir_read_name(d))) {
    char *p = g_build_filename(path, nm, NULL);
    sum += path_bytes(p, depth + 1);
    g_free(p);
  }
  g_dir_close(d);
  return sum;
}

static void rm_tree(const char *path, int depth) {
  GStatBuf st;
  if (g_lstat(path, &st) != 0) { return; }
  if (S_ISDIR(st.st_mode) && depth < 4) {
    GDir *d = g_dir_open(path, 0, NULL);
    if (d) {
      const char *nm;
      while ((nm = g_dir_read_name(d))) {
        char *p = g_build_filename(path, nm, NULL);
        rm_tree(p, depth + 1);
        g_free(p);
      }
      g_dir_close(d);
    }
    g_rmdir(path);
  } else {
    g_unlink(path);
  }
}

static gboolean is_day(const char *s) {
  if (strlen(s) != 8) { return FALSE; }
  for (int i = 0; i < 8; i++) { if (!g_ascii_isdigit(s[i])) { return FALSE; } }
  return TRUE;
}

static gint cmp_str(gconstpointer a, gconstpointer b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* the days kept, oldest first (YYYYMMDD of a .tsv or a files/ dir) */
static GPtrArray *days_kept(const char *dir) {
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  const char *sub[] = { "", "files", NULL };
  for (const char **s = sub; *s; s++) {
    char *p = g_build_filename(dir, *s, NULL);
    GDir *d = g_dir_open(p, 0, NULL);
    g_free(p);
    if (!d) { continue; }
    const char *nm;
    while ((nm = g_dir_read_name(d))) {
      char day[9];
      g_strlcpy(day, nm, sizeof day);
      if (is_day(day) && (**s || g_str_has_suffix(nm, ".tsv"))) { g_hash_table_add(seen, g_strdup(day)); }
    }
    g_dir_close(d);
  }
  GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, seen);
  while (g_hash_table_iter_next(&it, &k, NULL)) { g_ptr_array_add(a, g_strdup(k)); }
  g_hash_table_unref(seen);
  g_ptr_array_sort(a, cmp_str);
  return a;
}

static void drop_day(const char *dir, const char *day) {
  char *f = g_strdup_printf("%s/%s.tsv", dir, day), *d = g_strdup_printf("%s/files/%s", dir, day);
  g_unlink(f);
  rm_tree(d, 0);
  g_free(f);
  g_free(d);
}

/* keep_days and max_mb (lock held; the day being written stays) */
static void prune_disk(SkimHdOhf *o) {
  if (!o->save_dir) { return; }
  const guint keep = o->cfg.keep_days ? o->cfg.keep_days : 90;
  const gint64 cap = (gint64)(o->cfg.max_mb ? o->cfg.max_mb : 1000) << 20;
  GDateTime *now = g_date_time_new_now_utc(), *old = g_date_time_add_days(now, -(gint)keep);
  char *limit = g_date_time_format(old, "%Y%m%d");
  GPtrArray *days = days_kept(o->save_dir);
  for (guint i = 0; i < days->len; i++) {
    if (strcmp(days->pdata[i], limit) < 0 && strcmp(days->pdata[i], o->day) != 0) {
      drop_day(o->save_dir, days->pdata[i]);
      g_message("ohf: %s's messages dropped (older than %u days)", (char *)days->pdata[i], keep);
    }
  }
  gint64 total = path_bytes(o->save_dir, 0);
  for (guint i = 0; i < days->len && total > cap; i++) {
    if (strcmp(days->pdata[i], o->day) == 0) { break; }
    char *f = g_strdup_printf("%s/%s.tsv", o->save_dir, (char *)days->pdata[i]);
    char *d = g_strdup_printf("%s/files/%s", o->save_dir, (char *)days->pdata[i]);
    const gint64 b = path_bytes(f, 0) + path_bytes(d, 0);
    g_free(f);
    g_free(d);
    drop_day(o->save_dir, days->pdata[i]);
    total -= b;
    g_message("ohf: %s's messages dropped (over %u MB)", (char *)days->pdata[i], o->cfg.max_mb ? o->cfg.max_mb : 1000);
  }
  o->saved_bytes = (guint64)MAX(total, 0);
  g_ptr_array_unref(days);
  g_free(limit);
  g_date_time_unref(old);
  g_date_time_unref(now);
}

/* the day's file, open (lock held) */
static FILE *day_file(SkimHdOhf *o, gint64 t_ms) {
  if (!o->save_dir) { return NULL; }
  GDateTime *t = g_date_time_new_from_unix_utc(t_ms / 1000);
  char *day = g_date_time_format(t, "%Y%m%d");
  g_date_time_unref(t);
  if (!o->day_fp || strcmp(day, o->day) != 0) {
    if (o->day_fp) { fclose(o->day_fp); }
    g_strlcpy(o->day, day, sizeof o->day);
    g_mkdir_with_parents(o->save_dir, 0700);
    char *p = g_strdup_printf("%s/%s.tsv", o->save_dir, day);
    o->day_fp = fopen(p, "a");
    if (!o->day_fp) { g_warning("ohf: %s: %s", p, g_strerror(errno)); }
    else if (ftell(o->day_fp) == 0) {
      fputs("# ionospotter OHF (open-hf-2800) heard — unix_ms band dial_hz rf_hz snr kind ft src dst stream bytes "
            "call data\n", o->day_fp);
    }
    g_free(p);
    o->next_prune = 0;
  }
  g_free(day);
  const gint64 mono = g_get_monotonic_time() / G_USEC_PER_SEC;
  if (mono >= o->next_prune) {
    o->next_prune = mono + 3600;
    prune_disk(o);
  }
  return o->day_fp;
}

/* a line into the day's file (lock held); data: base64 text, a file's path, … */
static void save_line(SkimHdOhf *o, const Slot *s, const Item *it, const char *data) {
  FILE *fp = day_file(o, it->t_ms);
  if (!fp) { return; }
  const int n = fprintf(fp, "%" G_GINT64_FORMAT "\t%s\t%.0f\t%.0f\t%.1f\t%s\t%s\t%s\t%s\t%s\t%" G_GUINT64_FORMAT "\t%s\t%s\n",
                        it->t_ms, s->band[0] ? s->band : "-", s->dial_hz, s->dial_hz + it->hz, it->snr, KIND[it->kind],
                        it->ft[0] ? it->ft : "-", it->src[0] ? it->src : "-", it->dst[0] ? it->dst : "-",
                        it->st[0] ? it->st : "-", it->bytes, it->call[0] ? it->call : "-", data ? data : "-");
  fflush(fp);
  if (n > 0) { o->saved_bytes += (guint64)n; }
}

/* a received file onto the disk: files/YYYYMMDD/HHMMSS-SRC-name[.incomplete]
 * → its path under the save dir (lock held) */
static char *save_file(SkimHdOhf *o, gint64 t_ms, const char *src, const char *name, const guint8 *data, gsize n,
                       gboolean good) {
  if (!o->save_dir) { return NULL; }
  GDateTime *t = g_date_time_new_from_unix_utc(t_ms / 1000);
  char *day = g_date_time_format(t, "%Y%m%d"), *hms = g_date_time_format(t, "%H%M%S");
  g_date_time_unref(t);
  /* a name made safe: letters, digits, . - _ only, no leading dot */
  GString *safe = g_string_new(NULL);
  for (const char *p = name; *p && safe->len < 80; p++) {
    const char c = *p;
    g_string_append_c(safe, g_ascii_isalnum(c) || c == '.' || c == '-' || c == '_' ? c : '_');
  }
  while (safe->len && safe->str[0] == '.') { g_string_erase(safe, 0, 1); }
  if (!safe->len) { g_string_assign(safe, "file"); }
  GString *call = g_string_new(NULL);
  for (const char *p = src; *p && call->len < 15; p++) { g_string_append_c(call, g_ascii_isalnum(*p) ? *p : '_'); }
  char *rel = g_strdup_printf("files/%s/%s-%s-%s%s", day, hms, call->str, safe->str, good ? "" : ".incomplete");
  char *dir = g_strdup_printf("%s/files/%s", o->save_dir, day), *path = g_build_filename(o->save_dir, rel, NULL);
  g_mkdir_with_parents(dir, 0700);
  GError *e = NULL;
  if (!g_file_set_contents(path, (const char *)data, (gssize)n, &e)) {
    g_warning("ohf: %s", e->message);
    g_error_free(e);
    g_clear_pointer(&rel, g_free);
  } else {
    o->saved_bytes += n;
  }
  g_free(dir);
  g_free(path);
  g_free(day);
  g_free(hms);
  g_string_free(safe, TRUE);
  g_string_free(call, TRUE);
  return rel;
}

/* ---- the helper's lines ------------------------------------------------------------- */

static void add_item(SkimHdOhf *o, Item *it) {          /* lock held */
  it->id = ++o->next_id;
  g_queue_push_tail(&o->items, it);
  const gint64 old = now_ms() - SKIM_OHF_KEEP_S * 1000;
  while (o->items.length > SKIM_OHF_KEEP_N ||
         (o->items.head && ((Item *)o->items.head->data)->t_ms < old)) {
    item_free(g_queue_pop_head(&o->items));
  }
}

/* the sender of a burst header: a callsign without its -SSID */
static gboolean sender_call(const char *hdr_call, char *out, gsize size) {
  if (!hdr_call || !*hdr_call || !strcmp(hdr_call, "-")) { return FALSE; }
  g_strlcpy(out, hdr_call, size);
  char *dash = strrchr(out, '-');
  if (dash) { *dash = 0; }
  for (char *c = out; *c; c++) { *c = g_ascii_toupper(*c); }
  return strlen(out) >= 3 && skim_callsign_is_valid(out);
}

static gboolean anycast(const char *dst) {
  return !g_strcmp0(dst, "CQ") || !g_strcmp0(dst, "QST") || !g_strcmp0(dst, "ALL") || !g_strcmp0(dst, "BEACON") ||
         !g_strcmp0(dst, "APRS") || !g_strcmp0(dst, "IGATE") || (dst && dst[0] == '#');
}

static void fmt_size(char *out, gsize size, guint64 b) {
  if (b < 10000) { g_snprintf(out, size, "%" G_GUINT64_FORMAT " B", b); }
  else if (b < 10u << 20) { g_snprintf(out, size, "%.1f kB", b / 1024.0); }
  else { g_snprintf(out, size, "%.1f MB", b / 1048576.0); }
}

typedef struct {
  char   call[16];
  double rf;
  int    snr;
  gboolean cq;
  char   msg[48];
  gboolean any;
  guint  alone;                        /* merged: bit 0 A, bit 1 B alone had it */
} Spot;

/* once a call and band in 10 min (lock held); the file: a key of its own */
static gboolean fold_ok(SkimHdOhf *o, const char *call, const char *band, const char *extra) {
  char *fk = g_strdup_printf("%s %s%s", call, band, extra ? extra : "");
  gpointer last;
  const gsize t = (gsize)(now_ms() / 1000);
  if (g_hash_table_lookup_extended(o->fold, fk, NULL, &last) && GPOINTER_TO_SIZE(last) + SKIM_OHF_FOLD_S > t) {
    g_free(fk);
    return FALSE;
  }
  if (g_hash_table_size(o->fold) > 4096) {
    GHashTableIter it;
    gpointer v;
    g_hash_table_iter_init(&it, o->fold);
    while (g_hash_table_iter_next(&it, NULL, &v)) {
      if (GPOINTER_TO_SIZE(v) + SKIM_OHF_FOLD_S < t) { g_hash_table_iter_remove(&it); }
    }
  }
  g_hash_table_replace(o->fold, fk, GSIZE_TO_POINTER(t));
  o->spots++;
  return TRUE;
}

/* the helper's and the day log's "-" = none */
static const char *nd(const char *v) { return v && strcmp(v, "-") ? v : ""; }

static void take_line(Slot *s, guint run, gint64 origin_ms, char *line) {
  SkimHdOhf *o = s->o;
  char **f = g_strsplit(line, "\t", -1);
  const guint nf = g_strv_length(f);
  if (nf < 2) { g_strfreev(f); return; }
  const char k = f[0][0];
  Spot sp = { 0 };
  struct { gboolean any; char mode[8], call[16], grid[8]; double rf, snr; } rep = { 0 };   /* PSK Reporter's */
  char heard[16] = "";
  double heard_snr = 0;
  /* the igate's (igate.h), handed on after the lock */
  struct { gboolean any; char tier[8], call[16], grid[8]; double rf, snr, drift; gboolean has_pwr; int pwr;
           guint seq, schema; char *payload; } dp = { 0 };
  struct { guchar *raw; gsize n; char src[16]; } ap = { 0 };
  /* the inbox's (inbox.h): a text or a file to an addressee */
  struct { gboolean any, link, whole; char src[16], dst[16], kind[16]; char *text, *file; double hz, snr; } tx = { 0 };
  const double t = g_ascii_strtod(f[1], NULL);
  const gint64 t_ms = origin_ms + (gint64)llround(t * 1000);
  g_mutex_lock(&o->lock);
  if (k == 'B' && nf >= 18) {
    /* B t hz narrow hdr pay gear call seq rv len beacon grid pwr caps snr evm cfo */
    o->bursts++;
    const gboolean hdr = atoi(f[4]), pay = atoi(f[5]), beacon = atoi(f[11]);
    /* a Short-SACK (open-hf-2800 0.6.1): an acknowledgement two other
     * stations exchanged — no call, no L2 frame; counted on its own, never a
     * header read nor a payload (WIFILT's ohf-modem.js the same) */
    const gboolean ss = hdr && !strcmp(f[6], "SS");
    if (ss) {
      o->sacks++;
    } else {
      if (hdr) { o->headers++; }
      if (pay) { o->payloads++; }
    }
    Item *it = g_new0(Item, 1);
    it->kind = K_BURST;
    it->t_ms = t_ms;
    it->slot = s->idx;
    it->hz = g_ascii_strtod(f[2], NULL);
    it->snr = g_ascii_strtod(f[15], NULL);
    it->evm = g_ascii_strtod(f[16], NULL);
    it->hdr = hdr;
    it->pay = pay;
    it->beacon = beacon;
    guint alone_h = 0, alone_p = 0;            /* merged: the antennas that alone had it */
    if (nf >= 21) {
      it->det = (guint)atoi(f[18]);
      it->hdrm = (guint)atoi(f[19]);
      it->paym = (guint)atoi(f[20]);
      if (it->hdrm && !ss) {
        OhfDiv *d = &s->div;
        d->all++;
        for (guint q = 0; q < 3; q++) {
          if (it->hdrm & (1u << q)) {
            d->n[q]++;
            if (it->hdrm == (1u << q)) { d->only[q]++; }
          }
        }
      }
      if (!(it->hdrm & 1u)) { alone_h = (it->hdrm >> 1) & 3u; }
      if (!(it->paym & 1u)) { alone_p = (it->paym >> 1) & 3u; }
    }
    if (!ss) { s->last_alone = alone_p; }      /* a Short-SACK between data bursts is not one of them */
    if (hdr) {
      g_strlcpy(it->gear, f[6], sizeof it->gear);
      g_strlcpy(it->call, nd(f[7]), sizeof it->call);
      it->bytes = strtoull(f[10], NULL, 10);
      if (beacon) {
        g_strlcpy(it->grid, strcmp(f[12], "-") ? f[12] : "", sizeof it->grid);
        it->pwr = atoi(f[13]);
        it->caps = (guint)atoi(f[14]);
      }
    }
    add_item(o, it);
    char call[16];
    if (hdr && sender_call(it->call, call, sizeof call)) {
      g_strlcpy(heard, call, sizeof heard);
      heard_snr = it->snr;
      if (beacon || pay) {                       /* not a header alone (pskreporter.rs's rule) */
        rep.any = TRUE;
        g_strlcpy(rep.mode, atoi(f[3]) ? "OHF500" : "OHF2800", sizeof rep.mode);
        g_strlcpy(rep.call, call, sizeof rep.call);
        g_strlcpy(rep.grid, beacon ? it->grid : "", sizeof rep.grid);
        rep.rf = s->dial_hz + it->hz + g_ascii_strtod(f[17], NULL);   /* + the CFO: the burst's own RF */
        rep.snr = it->snr;
      }
      if (beacon) {
        save_line(o, s, it, it->grid[0] ? it->grid : "-");
        if (fold_ok(o, call, s->band, NULL)) {
          sp.any = TRUE;
          g_strlcpy(sp.call, call, sizeof sp.call);
          sp.rf = s->dial_hz + it->hz;
          sp.snr = (int)lround(it->snr);
          sp.cq = TRUE;
          sp.alone = alone_h;
          g_strlcpy(sp.msg, "BEACON", sizeof sp.msg);
        }
      } else if (pay) {
        /* the frame line that follows says what it was */
        s->pending = TRUE;
        g_strlcpy(s->pend_call, call, sizeof s->pend_call);
        s->pend_ms = t_ms;
        s->pend_hz = it->hz;
        s->pend_snr = it->snr;
        s->pend_len = (guint)it->bytes;
        s->pend_alone = alone_p;
      } else if (fold_ok(o, call, s->band, NULL)) {
        /* a header alone: its sender, the payload's size */
        sp.any = TRUE;
        g_strlcpy(sp.call, call, sizeof sp.call);
        sp.rf = s->dial_hz + it->hz;
        sp.snr = (int)lround(it->snr);
        sp.alone = alone_h;
        char sz[24];
        fmt_size(sz, sizeof sz, it->bytes);
        g_snprintf(sp.msg, sizeof sp.msg, "%s %s", it->gear, sz);
      }
    }
  } else if (k == 'F' && nf >= 12) {
    /* F t hz snr call ftype src dst stream session bytes dup */
    o->frames++;
    Item *it = g_new0(Item, 1);
    it->kind = K_FRAME;
    it->t_ms = t_ms;
    it->slot = s->idx;
    it->hz = g_ascii_strtod(f[2], NULL);
    it->snr = g_ascii_strtod(f[3], NULL);
    g_strlcpy(it->call, nd(f[4]), sizeof it->call);
    g_strlcpy(it->ft, nd(f[5]), sizeof it->ft);
    g_strlcpy(it->src, nd(f[6]), sizeof it->src);
    g_strlcpy(it->dst, nd(f[7]), sizeof it->dst);
    g_strlcpy(it->st, nd(f[8]), sizeof it->st);
    it->bytes = strtoull(f[10], NULL, 10);
    it->dup = atoi(f[11]);
    add_item(o, it);
    if (!it->dup) { save_line(o, s, it, NULL); }
    if (s->pending) {
      s->pending = FALSE;
      if (fold_ok(o, s->pend_call, s->band, NULL)) {
        sp.any = TRUE;
        g_strlcpy(sp.call, s->pend_call, sizeof sp.call);
        sp.rf = s->dial_hz + s->pend_hz;
        sp.snr = (int)lround(s->pend_snr);
        sp.cq = anycast(it->dst);
        sp.alone = s->pend_alone;
        char sz[24];
        fmt_size(sz, sizeof sz, it->bytes);
        if (!strcmp(it->ft, "DGRAM") || !strcmp(it->ft, "DATA") || !strcmp(it->ft, "DATA_BURST") ||
            !strcmp(it->ft, "RAW")) {
          g_snprintf(sp.msg, sizeof sp.msg, "%s %s",
                     !strcmp(it->ft, "DATA_BURST") ? "DATA" : it->ft, sz);
        } else {
          g_strlcpy(sp.msg, it->ft, sizeof sp.msg);   /* a control frame: no bytes of its own */
        }
      }
    }
  } else if (k == 'T' && nf >= 9) {
    /* T t hz snr ftype src dst stream b64 */
    o->texts++;
    gsize n = 0;
    guchar *raw = strcmp(f[8], "-") ? g_base64_decode(f[8], &n) : NULL;
    Item *it = g_new0(Item, 1);
    it->kind = K_TEXT;
    it->t_ms = t_ms;
    it->slot = s->idx;
    it->hz = g_ascii_strtod(f[2], NULL);
    it->snr = g_ascii_strtod(f[3], NULL);
    g_strlcpy(it->ft, nd(f[4]), sizeof it->ft);
    g_strlcpy(it->src, nd(f[5]), sizeof it->src);
    g_strlcpy(it->dst, nd(f[6]), sizeof it->dst);
    g_strlcpy(it->st, nd(f[7]), sizeof it->st);
    it->bytes = n;
    if (raw) {
      /* for the page: valid UTF-8 as it is, else the bytes replaced */
      const gsize keep = MIN(n, (gsize)4096);
      it->text = g_utf8_make_valid((const char *)raw, (gssize)keep);
    }
    add_item(o, it);
    save_line(o, s, it, f[8]);                    /* the bytes whole, in base64 */
    if (it->text && it->text[0] && it->dst[0] && o->cfg.text) {
      tx.any = TRUE;
      tx.link = strcmp(it->ft, "DGRAM") != 0;      /* a link's stream: its pieces in order */
      tx.whole = TRUE;
      g_strlcpy(tx.src, it->src, sizeof tx.src);
      g_strlcpy(tx.dst, it->dst, sizeof tx.dst);
      g_strlcpy(tx.kind, tx.link ? it->st : it->ft, sizeof tx.kind);
      tx.text = g_strdup(it->text);
      tx.hz = it->hz;
      tx.snr = it->snr;
    }
    if (raw && n && !strcmp(it->st, "APRS") && !strcmp(it->ft, "DGRAM") && it->src[0]) {
      ap.raw = g_memdup2(raw, n);                 /* a TNC2 information field: the igate's */
      ap.n = n;
      g_strlcpy(ap.src, it->src, sizeof ap.src);
    }
    g_free(raw);
  } else if (k == 'X' && nf >= 12) {
    /* X t hz snr src dst b64name size sha256 sha_ok complete b64data */
    o->files++;
    gsize nn = 0, dn = 0;
    guchar *name = strcmp(f[6], "-") ? g_base64_decode(f[6], &nn) : NULL;
    guchar *data = strcmp(f[11], "-") ? g_base64_decode(f[11], &dn) : NULL;
    char nm[128] = "file";
    if (name && nn) {
      char *v = g_utf8_make_valid((const char *)name, (gssize)nn);
      g_strlcpy(nm, v, sizeof nm);
      g_free(v);
    }
    Item *it = g_new0(Item, 1);
    it->kind = K_FILE;
    it->t_ms = t_ms;
    it->slot = s->idx;
    it->hz = g_ascii_strtod(f[2], NULL);
    it->snr = g_ascii_strtod(f[3], NULL);
    g_strlcpy(it->ft, "FILE", sizeof it->ft);
    g_strlcpy(it->src, nd(f[4]), sizeof it->src);
    g_strlcpy(it->dst, nd(f[5]), sizeof it->dst);
    g_strlcpy(it->st, "FILE", sizeof it->st);
    g_strlcpy(it->fname, nm, sizeof it->fname);
    it->fsize = strtoull(f[7], NULL, 10);
    it->sha_ok = atoi(f[9]);
    it->complete = atoi(f[10]);
    it->bytes = dn;
    it->file = save_file(o, t_ms, it->src, nm, data ? data : (const guchar *)"", dn, it->sha_ok && it->complete);
    add_item(o, it);
    char extra[300];
    g_snprintf(extra, sizeof extra, "%s|%" G_GUINT64_FORMAT "|%s|%d|%d", it->file ? it->file : "-", it->fsize, f[8],
               it->sha_ok, it->complete);
    save_line(o, s, it, extra);
    if (it->dst[0] && o->cfg.text) {
      char sz[24];
      fmt_size(sz, sizeof sz, it->fsize ? it->fsize : dn);
      tx.any = TRUE;
      tx.link = FALSE;
      tx.whole = it->sha_ok && it->complete;
      g_strlcpy(tx.src, it->src, sizeof tx.src);
      g_strlcpy(tx.dst, it->dst, sizeof tx.dst);
      g_strlcpy(tx.kind, "FILE", sizeof tx.kind);
      tx.text = g_strdup_printf("%s · %s", it->fname, sz);
      tx.file = g_strdup(it->file);
      tx.hz = it->hz;
      tx.snr = it->snr;
    }
    char call[16];
    if (sender_call(it->src, call, sizeof call) && fold_ok(o, call, s->band, " file")) {
      sp.any = TRUE;
      g_strlcpy(sp.call, call, sizeof sp.call);
      sp.rf = s->dial_hz + it->hz;
      sp.snr = (int)lround(it->snr);
      char sz[24];
      fmt_size(sz, sizeof sz, it->fsize ? it->fsize : dn);
      g_snprintf(sp.msg, sizeof sp.msg, "FILE %s%s", sz, it->sha_ok && it->complete ? "" : " (part)");
      sp.alone = s->last_alone;              /* the burst that completed it */
    }
    g_free(name);
    g_free(data);
  } else if (k == 'D' && nf >= 15) {
    /* D t hz tier snr drift stage call grid pwr seq schema raw brief json [det] */
    o->deeps++;
    s->deep_seen_ms = now_ms();
    s->deep_frames++;
    Item *it = g_new0(Item, 1);
    it->kind = K_DEEP;
    it->t_ms = t_ms;
    it->slot = s->idx;
    it->hz = g_ascii_strtod(f[2], NULL);
    g_strlcpy(it->tier, f[3], sizeof it->tier);
    it->snr = g_ascii_strtod(f[4], NULL);
    it->drift = g_ascii_strtod(f[5], NULL);
    g_strlcpy(it->stage, f[6], sizeof it->stage);
    g_strlcpy(it->call, nd(f[7]), sizeof it->call);
    g_strlcpy(it->grid, nd(f[8]), sizeof it->grid);
    it->has_pwr = strcmp(f[9], "-") != 0;
    it->pwr = it->has_pwr ? atoi(f[9]) : 0;
    it->seq = (guint)atoi(f[10]);
    it->schema = (guint)atoi(f[11]) & 7u;
    g_strlcpy(it->raw, nd(f[12]), sizeof it->raw);
    g_strlcpy(it->brief, nd(f[13]), sizeof it->brief);
    it->payload = f[14][0] == '{' ? g_strdup(f[14]) : NULL;
    g_strlcpy(it->ft, it->tier, sizeof it->ft);   /* the day's log: tier, sender, stage, 15 bytes */
    g_strlcpy(it->src, it->call, sizeof it->src);
    deep_what(it->brief, it->dst, sizeof it->dst);
    g_strlcpy(it->st, it->stage, sizeof it->st);
    it->bytes = 15;
    guint alone = 0;
    if (nf >= 16) {                              /* merged: the streams that decoded it (not in div: bursts) */
      it->det = it->hdrm = it->paym = (guint)atoi(f[15]);
      if (!(it->det & 1u)) { alone = (it->det >> 1) & 3u; }
    }
    add_item(o, it);
    save_line(o, s, it, it->raw[0] ? it->raw : "-");   /* the 15 bytes: the frame whole */
    if (it->call[0]) {                           /* every frame to the igate, its call whole */
      dp.any = TRUE;
      g_strlcpy(dp.tier, it->tier, sizeof dp.tier);
      g_strlcpy(dp.call, it->call, sizeof dp.call);
      g_strlcpy(dp.grid, it->grid, sizeof dp.grid);
      dp.rf = s->dial_hz + it->hz;
      dp.snr = it->snr;
      dp.drift = it->drift;
      dp.has_pwr = it->has_pwr;
      dp.pwr = it->pwr;
      dp.seq = it->seq;
      dp.schema = it->schema;
      dp.payload = g_strdup(it->payload ? it->payload : "{}");
    }
    char call[16];
    if (sender_call(it->call, call, sizeof call)) {
      g_strlcpy(heard, call, sizeof heard);
      heard_snr = it->snr;
      rep.any = TRUE;                            /* every frame (CRC-24 under the LDPC code) */
      g_strlcpy(rep.mode, it->tier, sizeof rep.mode);
      g_strlcpy(rep.call, call, sizeof rep.call);
      g_strlcpy(rep.grid, it->grid, sizeof rep.grid);
      rep.rf = s->dial_hz + it->hz;
      rep.snr = it->snr;
      if (fold_ok(o, call, s->band, NULL)) {
        sp.any = TRUE;
        g_strlcpy(sp.call, call, sizeof sp.call);
        sp.rf = s->dial_hz + it->hz;
        sp.snr = (int)lround(it->snr);
        sp.cq = TRUE;                            /* a beacon, telemetry: to all */
        sp.alone = alone;
        g_snprintf(sp.msg, sizeof sp.msg, "%s %s", it->tier, it->dst);
      }
    }
  } else if (k == 'E' && nf >= 5) {
    /* E scans scan_ms frames dropped_s: this run's, every minute */
    s->deep_seen_ms = now_ms();
    if (s->deep_run != run) {                    /* a new helper: the run before's into the base */
      s->deep_run = run;
      s->deep_scans0 += s->deep_scans;
      s->deep_ms0 += s->deep_ms;
      s->deep_drop0 += s->deep_drop;
    }
    s->deep_scans = strtoull(f[1], NULL, 10);
    s->deep_ms = g_ascii_strtod(f[2], NULL);
    s->deep_drop = g_ascii_strtod(f[4], NULL);
  }
  g_mutex_unlock(&o->lock);
  g_strfreev(f);
  if (heard[0] && o->cfg.heard) { o->cfg.heard(heard, s->band, heard_snr, o->cfg.user); }
  if (rep.any && o->cfg.report) {
    o->cfg.report(rep.call, rep.rf, rep.snr, rep.mode, rep.grid, s->band, t_ms / 1000, o->cfg.user);
  }
  if (dp.any && o->cfg.deep_frame) {
    const SkimHdOhfDeep d = { .tier = dp.tier, .rf = dp.rf, .snr = dp.snr, .drift = dp.drift, .call = dp.call,
                              .grid = dp.grid, .has_pwr = dp.has_pwr, .pwr = dp.pwr, .seq = dp.seq,
                              .schema = dp.schema, .payload = dp.payload, .band = s->band, .start = t_ms / 1000 };
    o->cfg.deep_frame(&d, o->cfg.user);
  }
  g_free(dp.payload);
  if (ap.raw && o->cfg.aprs) { o->cfg.aprs(ap.src, ap.raw, ap.n, s->band, o->cfg.user); }
  g_free(ap.raw);
  if (tx.any) {
    const SkimHdOhfText m = { .src = tx.src, .dst = tx.dst, .kind = tx.kind, .text = tx.text, .file = tx.file,
                              .band = s->band, .rf = s->dial_hz + tx.hz, .snr = tx.snr, .t = t_ms / 1000,
                              .link = tx.link, .whole = tx.whole };
    o->cfg.text(&m, o->cfg.user);
  }
  g_free(tx.text);
  g_free(tx.file);
  if (sp.any && o->cfg.spot) {
    o->cfg.spot(sp.call, sp.rf, sp.snr, sp.cq, s->band, now_ms() / 1000, sp.msg, sp.alone, o->cfg.user);
  }
}

typedef struct {
  Slot   *s;
  GInputStream *out;
  guint   run;
  gint64  origin_ms;
} ReaderArg;

static gpointer reader_main(gpointer p) {
  ReaderArg *a = p;
  GDataInputStream *d = g_data_input_stream_new(a->out);
  for (;;) {
    gsize len = 0;
    char *line = g_data_input_stream_read_line(d, &len, NULL, NULL);
    if (!line) { break; }
    if (a->s->o->cfg.tap) {                    /* a worker: the line for its hub */
      const SkimHdOhfTap t = { a->s->dial_hz, a->run, a->origin_ms, line };
      a->s->o->cfg.tap(&t, a->s->o->cfg.user);
    }
    take_line(a->s, a->run, a->origin_ms, line);
    g_free(line);
  }
  g_object_unref(d);
  g_free(a);
  return NULL;
}

static void helper_stop(Slot *s) {
  if (!s->proc) { return; }
  GOutputStream *in = g_subprocess_get_stdin_pipe(s->proc);
  if (in) { g_output_stream_close(in, NULL, NULL); }   /* EOF: the last burst, files given up on */
  g_subprocess_wait(s->proc, NULL, NULL);
  if (s->reader) { g_thread_join(s->reader); s->reader = NULL; }
  g_clear_object(&s->proc);
}

static gboolean helper_start(Slot *s, gint64 origin_ms) {
  SkimHdOhf *o = s->o;
  if (!o->decoder) { return FALSE; }
  GError *e = NULL;
  char rate[16];
  g_snprintf(rate, sizeof rate, "%d", SKIM_DIGI_RATE);
  const char *opt = s->narrow ? "--narrow-only" : !o->cfg.narrow ? "--no-narrow" : NULL;
  const char *argv[12] = { "nice", "-n", "10", o->decoder, "--rate", rate };
  guint ac = 6;
  if (s->merged) { argv[ac++] = "--streams"; argv[ac++] = "3"; }
  if (opt) { argv[ac++] = opt; }
  if (s->deep) { argv[ac++] = "--deep"; argv[ac++] = "--digi-agc"; }   /* digi_rx's stream: its AGC undone for OHFD */
  argv[ac] = NULL;
  s->proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE, &e);
  if (!s->proc) {
    g_warning("ohf: %s: %s", s->band, e->message);
    g_error_free(e);
    return FALSE;
  }
  s->run++;
  s->origin_ms = origin_ms;
  s->fed = 0;
  memset(s->fed_s, 0, sizeof s->fed_s);
  s->pending = FALSE;
  ReaderArg *a = g_new0(ReaderArg, 1);
  a->s = s;
  a->out = g_subprocess_get_stdout_pipe(s->proc);
  a->run = s->run;
  a->origin_ms = origin_ms;
  s->reader = g_thread_new("skim-ohf-rd", reader_main, a);
  if (s->run > 1) {
    g_mutex_lock(&o->lock);
    o->restarts++;
    g_mutex_unlock(&o->lock);
  }
  return TRUE;
}

/* n samples of stream src (merged: framed — "OHF" + src + u32 LE n; a
 * jump: "OHJ" + src + n, the stream's clock moved on without them) */
static gboolean write_hd(Slot *s, char kind, guint src, guint n) {
  GOutputStream *in = g_subprocess_get_stdin_pipe(s->proc);
  const guint8 hd[8] = { 'O', 'H', (guint8)kind, (guint8)src, n & 255, (n >> 8) & 255, (n >> 16) & 255, n >> 24 };
  gsize done = 0;
  return in && g_output_stream_write_all(in, hd, sizeof hd, &done, NULL, NULL);
}

static gboolean write_all(Slot *s, guint src, const gint16 *pcm, guint n) {
  GOutputStream *in = g_subprocess_get_stdin_pipe(s->proc);
  if (!in) { return FALSE; }
  if (s->merged && !write_hd(s, 'F', src, n)) { return FALSE; }
  gsize done = 0;
  const gboolean ok = g_output_stream_write_all(in, pcm, n * sizeof *pcm, &done, NULL, NULL);
  if (ok) {
    if (src == 0) { s->fed += n; }
    s->fed_s[src] += n;
  }
  return ok;
}

static gpointer writer_main(gpointer p) {
  Slot *s = p;
  static const gint16 zeros[SKIM_DIGI_RATE / 10];
  for (;;) {
    Chunk *c = g_async_queue_pop(s->q);
    if (!c->n && c->start_ms < 0) { g_free(c); break; }
    const guint src = s->merged ? MIN(c->src, 2u) : 0;
    if (s->proc) {
      const gint64 at = s->origin_ms + s->fed_s[src] * 1000 / SKIM_DIGI_RATE, gap = c->start_ms - at;
      if (gap < -2000 || (gap > 60000 && src == 0)) { helper_stop(s); }
      else if (gap > 60000) {                    /* an antenna back after long: its clock jumps */
        const guint k = (guint)MIN(gap * SKIM_DIGI_RATE / 1000, (gint64)G_MAXUINT32);
        if (write_hd(s, 'J', src, k)) { s->fed_s[src] += k; }
        else { helper_stop(s); }
      } else {
        for (gint64 left = gap > 200 ? gap * SKIM_DIGI_RATE / 1000 : 0; left > 0 && s->proc;) {
          const guint k = (guint)MIN(left, (gint64)G_N_ELEMENTS(zeros));
          if (!write_all(s, src, zeros, k)) { helper_stop(s); break; }
          left -= k;
        }
      }
    }
    if (!s->proc && (src != 0 || !helper_start(s, c->start_ms))) { g_free(c); continue; }   /* the combination starts it */
    if (s->merged && src == 0 && !s->div.since) {
      g_mutex_lock(&s->o->lock);
      s->div.since = now_ms() / 1000;
      g_mutex_unlock(&s->o->lock);
    }
    if (!write_all(s, src, c->pcm, c->n)) {
      g_warning("ohf: %s: the decoder stopped — started again", s->band);
      helper_stop(s);
    }
    g_free(c);
  }
  helper_stop(s);
  return NULL;
}

static void on_stream(gint64 start_ms, const gint16 *pcm, guint n, gpointer user) {
  SrcCtx *x = user;
  Slot *s = x->s;
  if (g_async_queue_length(s->q) > (s->merged ? 900 : 300)) { return; }
  Chunk *c = g_malloc(sizeof(Chunk) + n * sizeof(gint16));
  c->start_ms = start_ms;
  c->n = n;
  c->src = x->src;
  memcpy(c->pcm, pcm, n * sizeof(gint16));
  g_async_queue_push(s->q, c);
}

SkimHdOhf *skim_hd_ohf_new(const SkimHdOhfConfig *cfg, guint nb, const char *const *names,
                           const double *centres, const double *rates) {
  (void)names;
  SkimHdOhf *o = g_new0(SkimHdOhf, 1);
  o->cfg = *cfg;
  o->cfg.dials = NULL;
  o->cfg.decoder = NULL;
  o->cfg.save_dir = NULL;
  o->decoder = cfg->decoder ? g_strdup(cfg->decoder) : skim_ohf_find_decoder();
  o->save_dir = cfg->save_dir ? g_strdup(cfg->save_dir) : NULL;
  o->nb = nb;
  g_mutex_init(&o->lock);
  g_queue_init(&o->items);
  o->fold = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  o->ndials = skim_ohf_parse_dials(cfg->dials, o->dials, o->dial_band, SKIM_OHF_MAX_SLOTS, NULL);
  for (guint b = 0; b < nb; b++) {
    if (!cfg->band_on || !cfg->band_on[b]) { continue; }
    for (guint di = 0; di < o->ndials && o->nslots < SKIM_OHF_MAX_SLOTS; di++) {
      const SkimOhfDial *d = &o->dials[di];
      if (!skim_ohf_covers(centres[b], rates[b], d->dial_hz)) { continue; }
      gboolean taken = FALSE;                     /* a dial once, the first receiver */
      for (guint i = 0; i < o->nslots; i++) { if (fabs(o->slot[i].dial_hz - d->dial_hz) < 1) { taken = TRUE; } }
      if (taken) { continue; }
      Slot *s = &o->slot[o->nslots];
      s->o = o;
      s->idx = o->nslots++;
      s->rx = b;
      g_strlcpy(s->band, d->band && d->band[0] ? d->band : names[b], sizeof s->band);
      s->dial_hz = d->dial_hz;
      s->narrow = d->narrow;
      s->deep = cfg->deep && d->deep;
      for (guint k = 0; k < 3; k++) { s->ctx[k].s = s; s->ctx[k].src = k; }
      s->q = g_async_queue_new();
      s->remote = cfg->band_remote && cfg->band_remote[b];
      /* a worker's merged dial: its helper's lines carry the streams'
       * masks, counted here */
      s->merged = cfg->band_merged && cfg->band_merged[b];
      if (s->remote) { continue; }              /* a worker's: no IQ here */
      s->drx = skim_digi_rx_new(rates[b], centres[b], d->dial_hz, SKIM_OHF_LO_HZ, SKIM_OHF_HI_HZ, NULL, 0, NULL, NULL);
      skim_digi_rx_set_stream(s->drx, on_stream, &s->ctx[0]);
      for (guint k = 0; s->merged && k < 2; k++) {
        s->drx_ab[k] = skim_digi_rx_new(rates[b], centres[b], d->dial_hz, SKIM_OHF_LO_HZ, SKIM_OHF_HI_HZ, NULL, 0,
                                        NULL, NULL);
        skim_digi_rx_set_stream(s->drx_ab[k], on_stream, &s->ctx[k + 1]);
      }
      if (o->decoder) { s->writer = g_thread_new("skim-ohf-wr", writer_main, s); }
    }
  }
  if (o->save_dir) {
    g_mutex_lock(&o->lock);
    prune_disk(o);
    o->next_prune = g_get_monotonic_time() / G_USEC_PER_SEC + 3600;
    g_mutex_unlock(&o->lock);
  }
  return o;
}

void skim_hd_ohf_free(SkimHdOhf *o) {
  if (!o) { return; }
  for (guint i = 0; i < o->nslots; i++) {
    Slot *s = &o->slot[i];
    if (s->writer) {
      Chunk *stop = g_malloc0(sizeof(Chunk));
      stop->start_ms = -1;
      g_async_queue_push(s->q, stop);
      g_thread_join(s->writer);
    }
    Chunk *c;
    while ((c = g_async_queue_try_pop(s->q))) { g_free(c); }
    g_async_queue_unref(s->q);
    skim_digi_rx_free(s->drx);
    for (guint k = 0; k < 2; k++) { if (s->drx_ab[k]) { skim_digi_rx_free(s->drx_ab[k]); } }
  }
  if (o->day_fp) { fclose(o->day_fp); }
  g_queue_clear_full(&o->items, item_free);
  g_hash_table_unref(o->fold);
  g_mutex_clear(&o->lock);
  g_free(o->decoder);
  g_free(o->save_dir);
  g_free(o);
}

void skim_hd_ohf_push_at(SkimHdOhf *o, guint b, const float *iq, guint n, gint64 t_end_us) {
  if (!o) { return; }
  for (guint i = 0; i < o->nslots; i++) {
    if (o->slot[i].rx == b && o->slot[i].drx) { skim_digi_rx_feed(o->slot[i].drx, iq, n, t_end_us); }
  }
}

void skim_hd_ohf_push_div(SkimHdOhf *o, guint b, guint src, const float *iq, guint n, gint64 t_end_us) {
  if (!o || src < 1 || src > 2) { return; }
  for (guint i = 0; i < o->nslots; i++) {
    if (o->slot[i].rx == b && o->slot[i].merged && o->slot[i].drx_ab[src - 1]) {
      skim_digi_rx_feed(o->slot[i].drx_ab[src - 1], iq, n, t_end_us);
    }
  }
}

void skim_hd_ohf_remote_took(SkimHdOhf *o, guint b, guint n, double rate) {
  if (!o || rate <= 0) { return; }
  g_mutex_lock(&o->lock);
  for (guint i = 0; i < o->nslots; i++) {
    Slot *s = &o->slot[i];
    if (s->rx != b || !s->remote || !s->merged) { continue; }
    /* in the helper's samples (SKIM_DIGI_RATE), the fraction kept */
    s->took_frac += (double)n * SKIM_DIGI_RATE / rate;
    const gint64 k = (gint64)s->took_frac;
    s->took_frac -= (double)k;
    for (guint q = 0; q < 3; q++) { s->fed_s[q] += k; }
    if (!s->div.since) { s->div.since = now_ms() / 1000; }
  }
  g_mutex_unlock(&o->lock);
}

gboolean skim_hd_ohf_band_merged(SkimHdOhf *o, guint b) {
  if (!o) { return FALSE; }
  for (guint i = 0; i < o->nslots; i++) { if (o->slot[i].rx == b && o->slot[i].merged) { return TRUE; } }
  return FALSE;
}

gboolean skim_hd_ohf_inject_line(SkimHdOhf *o, const char *line) {
  if (!o || !line) { return FALSE; }
  const char *tab = strchr(line, '\t');
  double dial = 0;
  guint run = 0;
  gint64 origin = 0;
  if (!tab || !tab[1] || sscanf(line, "%lf %u %" G_GINT64_FORMAT, &dial, &run, &origin) != 3) { return FALSE; }
  Slot *s = NULL;
  for (guint i = 0; i < o->nslots && !s; i++) {
    if (o->slot[i].remote && fabs(o->slot[i].dial_hz - dial) < 1) { s = &o->slot[i]; }
  }
  if (!s) { return FALSE; }
  /* the worker's helper: a new run, or the worker started again */
  g_mutex_lock(&o->lock);
  if (run != s->rrun || origin != s->origin_ms) {
    s->run++;
    s->rrun = run;
    s->origin_ms = origin;
    s->pending = FALSE;                         /* a burst of the run before: gone */
  }
  const guint myrun = s->run;
  g_mutex_unlock(&o->lock);
  char *l = g_strdup(tab + 1);
  take_line(s, myrun, origin, l);
  g_free(l);
  return TRUE;
}

char *skim_hd_ohf_tap_line(const SkimHdOhfTap *t) {
  char n[G_ASCII_DTOSTR_BUF_SIZE];
  return g_strdup_printf("OHFX %s %u %" G_GINT64_FORMAT "\t%s\n", g_ascii_formatd(n, sizeof n, "%.1f", t->dial_hz),
                         t->run, t->origin_ms, t->line);
}

gboolean skim_hd_ohf_band_used(SkimHdOhf *o, guint b) {
  if (!o) { return FALSE; }
  for (guint i = 0; i < o->nslots; i++) { if (o->slot[i].rx == b) { return TRUE; } }
  return FALSE;
}

guint skim_hd_ohf_band_dials(SkimHdOhf *o, guint b, double *out, guint max) {
  guint n = 0;
  for (guint k = 0; o && k < o->nslots; k++) {
    gboolean dup = o->slot[k].rx != b;
    for (guint i = 0; i < n && !dup; i++) { dup = out[i] == o->slot[k].dial_hz; }
    if (!dup && n < max) { out[n++] = o->slot[k].dial_hz; }
  }
  return n;
}

static void jstr(GString *o, const char *v) {
  g_string_append_c(o, '"');
  skim_json_append(o, v);
  g_string_append_c(o, '"');
}

guint skim_hd_ohf_deep_live(SkimHdOhf *o, double *dials, guint max) {
  if (!o) { return 0; }
  const gint64 since = now_ms() - 150 * 1000;
  guint n = 0;
  g_mutex_lock(&o->lock);
  for (guint i = 0; i < o->nslots && n < max; i++) {
    const Slot *s = &o->slot[i];
    if (s->deep && s->deep_seen_ms >= since) { dials[n++] = s->dial_hz; }
  }
  g_mutex_unlock(&o->lock);
  return n;
}

char *skim_hd_ohf_status_json(SkimHdOhf *o) {
  GString *j = g_string_new("{\"on\":true,\"decoder\":");
  g_string_append(j, o->decoder ? "true" : "false");
  g_string_append_printf(j, ",\"save\":%s,\"dials\":[", o->save_dir ? "true" : "false");
  for (guint i = 0; i < o->nslots; i++) {
    const Slot *s = &o->slot[i];
    g_string_append_printf(j, "%s{\"band\":", i ? "," : "");
    jstr(j, s->band);
    g_string_append_printf(j, ",\"mode\":\"OHF\",\"dial_hz\":%.0f,\"rx\":%u,\"lo_hz\":%.0f,\"hi_hz\":%.0f,\"narrow\":%s,"
                           "\"deep\":%s}", s->dial_hz, s->rx, s->dial_hz + SKIM_OHF_LO_HZ, s->dial_hz + SKIM_OHF_HI_HZ,
                           s->narrow ? "true" : "false", s->deep ? "true" : "false");
  }
  g_mutex_lock(&o->lock);
  g_string_append(j, "],\"rx\":[");            /* merged decoding, a band once */
  guint nr = 0;
  for (guint b = 0; b < o->nb; b++) {
    OhfDiv d = { 0 };
    gint64 fed = -1;
    gboolean mg = FALSE;
    const char *band = NULL;
    for (guint i = 0; i < o->nslots; i++) {
      const Slot *s = &o->slot[i];
      if (s->rx != b || !s->merged) { continue; }
      mg = TRUE;
      band = s->band;
      d.all += s->div.all;
      for (guint k = 0; k < 3; k++) { d.n[k] += s->div.n[k]; d.only[k] += s->div.only[k]; }
      const gint64 m = MIN(s->fed_s[0], MIN(s->fed_s[1], s->fed_s[2]));
      fed = fed < 0 ? m : fed + m;
      if (s->div.since && (!d.since || s->div.since < d.since)) { d.since = s->div.since; }
    }
    if (!mg) { continue; }
    g_string_append_printf(j, "%s{\"band\":", nr++ ? "," : "");
    jstr(j, band);
    g_string_append_printf(j, ",\"div\":{\"mode\":\"merged\",\"cycles\":%" G_GINT64_FORMAT ",\"all\":%" G_GUINT64_FORMAT
                           ",\"sum\":%" G_GUINT64_FORMAT ",\"a\":%" G_GUINT64_FORMAT ",\"b\":%" G_GUINT64_FORMAT
                           ",\"only_sum\":%" G_GUINT64_FORMAT ",\"only_a\":%" G_GUINT64_FORMAT ",\"only_b\":%" G_GUINT64_FORMAT
                           ",\"since\":%" G_GINT64_FORMAT "}}", MAX(fed, 0) / SKIM_DIGI_RATE / 60, d.all, d.n[0], d.n[1],
                           d.n[2], d.only[0], d.only[1], d.only[2], d.since);
  }
  g_string_append_printf(j, "],\"bursts\":%" G_GUINT64_FORMAT ",\"headers\":%" G_GUINT64_FORMAT ",\"payloads\":%"
                         G_GUINT64_FORMAT ",\"frames\":%" G_GUINT64_FORMAT ",\"texts\":%" G_GUINT64_FORMAT ",\"files\":%"
                         G_GUINT64_FORMAT ",\"spots\":%" G_GUINT64_FORMAT ",\"restarts\":%" G_GUINT64_FORMAT
                         ",\"saved_bytes\":%" G_GUINT64_FORMAT ",\"sacks\":%" G_GUINT64_FORMAT ",",
                         o->bursts, o->headers, o->payloads, o->frames, o->texts, o->files, o->spots, o->restarts,
                         o->saved_bytes, o->sacks);
  {
    guint dials = 0;
    guint64 scans = 0;
    double ms = 0, drop = 0;
    for (guint i = 0; i < o->nslots; i++) {
      const Slot *s = &o->slot[i];
      if (!s->deep) { continue; }
      dials++;
      scans += s->deep_scans0 + s->deep_scans;
      ms += s->deep_ms0 + s->deep_ms;
      drop += s->deep_drop0 + s->deep_drop;
    }
    g_string_append_printf(j, "\"deep\":{\"dials\":%u,\"frames\":%" G_GUINT64_FORMAT ",\"scans\":%" G_GUINT64_FORMAT
                           ",\"scan_ms\":%.0f,\"dropped_s\":%.0f},\"recent\":[", dials, o->deeps, scans,
                           scans ? ms / (double)scans : 0.0, drop);
  }
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  const gint64 since = now_ms() - 1800 * 1000;
  gboolean first = TRUE;
  for (GList *l = o->items.tail; l; l = l->prev) {
    const Item *it = l->data;
    if (it->t_ms < since) { break; }
    char call[16];
    if (!(it->kind == K_DEEP || (it->kind == K_BURST && it->hdr)) || !sender_call(it->call, call, sizeof call)) { continue; }
    char *key = g_strdup_printf("%s %s", call, o->slot[it->slot].band);
    if (!g_hash_table_add(seen, key)) { continue; }
    g_string_append(j, first ? "{\"call\":" : ",{\"call\":");
    first = FALSE;
    jstr(j, call);
    g_string_append(j, ",\"band\":");
    jstr(j, o->slot[it->slot].band);
    g_string_append_c(j, '}');
  }
  g_hash_table_unref(seen);
  g_mutex_unlock(&o->lock);
  g_string_append(j, "]}");
  return g_string_free(j, FALSE);
}

static void item_json(GString *j, SkimHdOhf *o, const Item *it, gboolean with_content) {
  const Slot *s = &o->slot[it->slot];
  g_string_append_printf(j, "{\"id\":%" G_GINT64_FORMAT ",\"t\":%" G_GINT64_FORMAT ",\"dial\":%.0f,\"band\":", it->id,
                         it->t_ms, s->dial_hz);
  jstr(j, s->band);
  g_string_append_printf(j, ",\"hz\":%.1f,\"snr\":%.1f,\"kind\":\"%s\"", it->hz, it->snr, KIND[it->kind]);
  if (it->kind == K_BURST) {
    g_string_append_printf(j, ",\"hdr\":%s,\"pay\":%s,\"evm\":%.1f", it->hdr ? "true" : "false",
                           it->pay ? "true" : "false", it->evm);
    if (it->hdr) {
      g_string_append(j, ",\"call\":");
      jstr(j, it->call);
      g_string_append(j, ",\"gear\":");
      jstr(j, it->gear);
      g_string_append_printf(j, ",\"bytes\":%" G_GUINT64_FORMAT, it->bytes);
      if (it->beacon) {
        g_string_append(j, ",\"beacon\":{\"grid\":");
        jstr(j, it->grid);
        g_string_append_printf(j, ",\"pwr\":%d,\"caps\":%u}", it->pwr, it->caps);
      }
    }
  } else if (it->kind == K_DEEP) {
    g_string_append(j, ",\"tier\":");
    jstr(j, it->tier);
    g_string_append(j, ",\"call\":");
    jstr(j, it->call);
    g_string_append(j, ",\"grid\":");
    jstr(j, it->grid);
    if (it->has_pwr) { g_string_append_printf(j, ",\"pwr\":%d", it->pwr); }
    else { g_string_append(j, ",\"pwr\":null"); }
    g_string_append_printf(j, ",\"seq\":%u,\"schema\":%u,\"what\":\"%s\",\"stage\":", it->seq, it->schema,
                           it->dst);
    jstr(j, it->stage);
    g_string_append_printf(j, ",\"drift\":%.2f", it->drift);
    if (it->det) { g_string_append_printf(j, ",\"det\":%u", it->det); }
    if (with_content) {
      g_string_append(j, ",\"brief\":");
      jstr(j, it->brief);
      g_string_append(j, ",\"raw\":");
      jstr(j, it->raw);
      if (it->payload) { g_string_append(j, ",\"payload\":"); g_string_append(j, it->payload); }
    }
  } else {
    if (it->call[0]) { g_string_append(j, ",\"call\":"); jstr(j, it->call); }
    g_string_append(j, ",\"ft\":");
    jstr(j, it->ft);
    g_string_append(j, ",\"src\":");
    jstr(j, it->src);
    g_string_append(j, ",\"dst\":");
    jstr(j, it->dst);
    g_string_append(j, ",\"st\":");
    jstr(j, it->st);
    g_string_append_printf(j, ",\"bytes\":%" G_GUINT64_FORMAT, it->bytes);
    if (it->dup) { g_string_append(j, ",\"dup\":true"); }
    if (it->kind == K_TEXT && with_content && it->text) {
      g_string_append(j, ",\"text\":");
      jstr(j, it->text);
    }
    if (it->kind == K_FILE) {
      g_string_append_printf(j, ",\"size\":%" G_GUINT64_FORMAT ",\"sha_ok\":%s,\"complete\":%s", it->fsize,
                             it->sha_ok ? "true" : "false", it->complete ? "true" : "false");
      if (with_content) {
        g_string_append(j, ",\"name\":");
        jstr(j, it->fname);
        if (it->file) { g_string_append(j, ",\"path\":"); jstr(j, it->file); }
      }
    }
  }
  g_string_append_c(j, '}');
}

char *skim_hd_ohf_items_json(SkimHdOhf *o, double dial_hz, gint64 since_ms, gboolean with_content) {
  const gint64 now = now_ms();
  GString *j = g_string_new(NULL);
  g_string_append_printf(j, "{\"now\":%" G_GINT64_FORMAT ",\"items\":[", now);
  g_mutex_lock(&o->lock);
  gboolean first = TRUE;
  for (GList *l = o->items.head; l; l = l->next) {
    const Item *it = l->data;
    if (it->t_ms <= since_ms) { continue; }
    if (dial_hz > 0 && fabs(o->slot[it->slot].dial_hz - dial_hz) > 1) { continue; }
    if (!first) { g_string_append_c(j, ','); }
    first = FALSE;
    item_json(j, o, it, with_content);
  }
  g_mutex_unlock(&o->lock);
  g_string_append(j, "]}");
  return g_string_free(j, FALSE);
}

char *skim_hd_ohf_saved_json(SkimHdOhf *o, const char *day) {
  if (!o->save_dir) { return g_strdup("{\"save\":false,\"days\":[]}"); }
  GString *j = g_string_new(NULL);
  if (!day || !*day) {
    g_mutex_lock(&o->lock);
    GPtrArray *days = days_kept(o->save_dir);
    g_mutex_unlock(&o->lock);
    g_string_append(j, "{\"save\":true,\"days\":[");
    for (guint i = days->len; i-- > 0;) {
      char *f = g_strdup_printf("%s/%s.tsv", o->save_dir, (char *)days->pdata[i]);
      char *d = g_strdup_printf("%s/files/%s", o->save_dir, (char *)days->pdata[i]);
      guint nfiles = 0;
      GDir *dd = g_dir_open(d, 0, NULL);
      if (dd) {
        while (g_dir_read_name(dd)) { nfiles++; }
        g_dir_close(dd);
      }
      g_string_append_printf(j, "%s{\"day\":\"%s\",\"bytes\":%" G_GINT64_FORMAT ",\"files\":%u}",
                             i + 1 < days->len ? "," : "", (char *)days->pdata[i], path_bytes(f, 0) + path_bytes(d, 0),
                             nfiles);
      g_free(f);
      g_free(d);
    }
    g_ptr_array_unref(days);
    g_string_append(j, "]}");
    return g_string_free(j, FALSE);
  }
  if (!is_day(day)) {
    g_string_free(j, TRUE);
    return NULL;
  }
  char *path = g_strdup_printf("%s/%s.tsv", o->save_dir, day), *text = NULL;
  gsize len = 0;
  g_mutex_lock(&o->lock);
  if (o->day_fp) { fflush(o->day_fp); }
  const gboolean ok = g_file_get_contents(path, &text, &len, NULL);
  g_mutex_unlock(&o->lock);
  g_free(path);
  g_string_append_printf(j, "{\"day\":\"%s\",\"items\":[", day);
  if (ok) {
    char **lines = g_strsplit(text, "\n", -1);
    gboolean first = TRUE;
    guint count = 0;
    for (char **ln = lines; *ln && count < 20000; ln++) {
      if (!**ln || **ln == '#') { continue; }
      char **f = g_strsplit(*ln, "\t", -1);
      if (g_strv_length(f) >= 13) {
        g_string_append(j, first ? "{" : ",{");
        first = FALSE;
        count++;
        g_string_append_printf(j, "\"t\":%s,\"band\":", f[0]);
        jstr(j, f[1]);
        g_string_append_printf(j, ",\"dial\":%s,\"rf\":%s,\"snr\":%s,\"kind\":", f[2], f[3], f[4]);
        jstr(j, f[5]);
        g_string_append(j, ",\"ft\":"); jstr(j, nd(f[6]));
        g_string_append(j, ",\"src\":"); jstr(j, nd(f[7]));
        g_string_append(j, ",\"dst\":"); jstr(j, nd(f[8]));
        g_string_append(j, ",\"st\":"); jstr(j, nd(f[9]));
        g_string_append_printf(j, ",\"bytes\":%s,\"call\":", f[10]);
        jstr(j, nd(f[11]));
        if (!strcmp(f[5], "text") && strcmp(f[12], "-")) {
          gsize n = 0;
          guchar *raw = g_base64_decode(f[12], &n);
          char *v = g_utf8_make_valid((const char *)raw, (gssize)MIN(n, (gsize)65536));
          g_string_append(j, ",\"text\":");
          jstr(j, v);
          g_free(v);
          g_free(raw);
        } else if (!strcmp(f[5], "file")) {
          char **x = g_strsplit(f[12], "|", 5);
          if (g_strv_length(x) == 5) {
            if (strcmp(x[0], "-")) { g_string_append(j, ",\"path\":"); jstr(j, x[0]); }
            g_string_append_printf(j, ",\"size\":%s,\"sha256\":", x[1]);
            jstr(j, x[2]);
            g_string_append_printf(j, ",\"sha_ok\":%s,\"complete\":%s", atoi(x[3]) ? "true" : "false",
                                   atoi(x[4]) ? "true" : "false");
          }
          g_strfreev(x);
        } else if (!strcmp(f[5], "burst") && strcmp(f[12], "-")) {
          g_string_append(j, ",\"grid\":");
          jstr(j, f[12]);
        } else if (!strcmp(f[5], "deep") && strcmp(f[12], "-")) {
          g_string_append(j, ",\"raw\":");       /* the 15 bytes: tier = ft, what = dst, stage = st */
          jstr(j, f[12]);
        }
        g_string_append_c(j, '}');
      }
      g_strfreev(f);
    }
    g_strfreev(lines);
    g_free(text);
  }
  g_string_append(j, "]}");
  return g_string_free(j, FALSE);
}

GBytes *skim_hd_ohf_file(SkimHdOhf *o, const char *rel, char **name) {
  if (!o->save_dir || !rel) { return NULL; }
  /* files/YYYYMMDD/NAME only: no "..", no other folder */
  char **p = g_strsplit(rel, "/", -1);
  const gboolean ok = g_strv_length(p) == 3 && !strcmp(p[0], "files") && is_day(p[1]) && p[2][0] &&
                      p[2][0] != '.' && !strchr(p[2], '\\');
  char *path = ok ? g_build_filename(o->save_dir, "files", p[1], p[2], NULL) : NULL;
  if (ok && name) {
    /* HHMMSS-CALL-name → name */
    const char *b = p[2], *d1 = strchr(b, '-'), *d2 = d1 ? strchr(d1 + 1, '-') : NULL;
    *name = g_strdup(d2 ? d2 + 1 : b);
  }
  g_strfreev(p);
  if (!path) { return NULL; }
  char *data = NULL;
  gsize n = 0;
  GBytes *b = NULL;
  if (!g_file_test(path, G_FILE_TEST_IS_SYMLINK) && g_file_get_contents(path, &data, &n, NULL)) {
    b = g_bytes_new_take(data, n);
  } else if (name) {
    g_clear_pointer(name, g_free);
  }
  g_free(path);
  return b;
}
