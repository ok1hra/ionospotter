/* jtty.c — JTTY beside the skimmer (jtty.h).
 *
 * A dial: digi_rx's stream (100 ms blocks) → a queue → its writer thread,
 * which keeps ionospotter-jttyd running and writes the audio to its stdin (a gap
 * in the IQ becomes that much silence, so the helper's clock stays the
 * dial's; a gap over a minute or a helper that died starts a new one) → its
 * reader thread parses the helper's lines into the messages (kept 15 min
 * for the page) and spots their senders.
 *
 * Which senders (2026-12-09, Dan: "zda se mit ech znacek malo"; hra3's last
 * 200 JTTY spots): a call is read only once its word is closed — a space
 * after it, or the message complete — never from the end of a message still
 * growing ("… DE OK7P" became a spot before the M came, and the fold kept
 * OK7PM out: OK7P, I4K, F8CP, EA7C, F5JD, UR4L). And a message of ONE frame
 * ("CQ K1ABC CQ", "TU K1ABC CQ": a call atom, 32 bits under a 12-bit CRC,
 * the receiver's list of 4 hypotheses tried on every candidate of 600 Hz
 * every 1.9 s) is a spot only once confirmed — the call in another message
 * within 30 min, in MASTER.SCP, or confirmed on JTTY before
 * (<state>/jtty-known.tsv, 90 days): 124 of those 200 spots were such
 * frames, 96 at the −16/−17 dB floor, calls like P50EKO, ZZ9ZZW, W51FKM. A
 * message of two frames or more is taken as decoded.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "jtty.h"

#include <gio/gio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "digi_rx.h"
#include "json.h"
#include "../engine/callsign.h"

const SkimJttyDial SKIM_JTTY_DIALS[] = {
  { "160m", 1839000 }, { "80m", 3572000 }, { "40m", 7078000 }, { "30m", 10140000 },
  { "20m", 14090000 }, { "17m", 18104000 }, { "15m", 21090000 }, { "12m", 24920000 },
  { "10m", 28090000 }, { "6m", 50160000 }, { NULL, 0 },
};

gboolean skim_jtty_covers(double centre, double rate, double dial_hz) {
  const double edge = 0.45 * rate;
  return dial_hz + SKIM_JTTY_LO_HZ >= centre - edge && dial_hz + SKIM_JTTY_HI_HZ <= centre + edge;
}

gboolean skim_jtty_parse_line(const char *line, SkimJttyUpdate *out) {
  memset(out, 0, sizeof *out);
  if (!line || line[0] != 'U' || line[1] != ' ') { return FALSE; }
  long long id = 0;
  int state = 0, snr = 0, used = 0;
  char f[32], s0[32], s1[32];
  if (sscanf(line + 2, "%lld %d %31s %d %31s %31s %n", &id, &state, f, &snr, s0, s1, &used) < 6) { return FALSE; }
  if (state < 0 || state > 3) { return FALSE; }
  out->id = id;
  out->state = state;
  out->freq = g_ascii_strtod(f, NULL);
  out->snr = snr;
  out->start = g_ascii_strtod(s0, NULL);
  out->latest = g_ascii_strtod(s1, NULL);
  if (used > 0) {
    g_strlcpy(out->text, line + 2 + used, sizeof out->text);
    g_strchomp(out->text);
  }
  return isfinite(out->freq);
}

/* the text's words, uppercase, at most n */
static guint words(const char *text, char w[][20], guint n) {
  guint k = 0;
  char **v = g_strsplit_set(text, " ", -1);
  for (char **x = v; *x && k < n; x++) {
    if (!**x) { continue; }
    g_strlcpy(w[k], *x, 20);
    for (char *c = w[k]; *c; c++) { *c = g_ascii_toupper(*c); }
    k++;
  }
  g_strfreev(v);
  return k;
}
static gboolean call_like(const char *w) {
  return strlen(w) >= 3 && strcmp(w, "CQ") != 0 && strcmp(w, "DE") != 0 && strcmp(w, "TEST") != 0 &&
         skim_callsign_is_valid(w);
}

gboolean skim_jtty_sender(const char *text, gboolean whole, char *call, gsize size, gboolean *cq) {
  char w[24][20];
  const guint n = words(text ? text : "", w, G_N_ELEMENTS(w));
  *cq = FALSE;
  /* the last word of a message still growing may be a call's beginning */
  const gsize tl = text ? strlen(text) : 0;
  const guint closed = whole || (tl && text[tl - 1] == ' ') ? n : (n ? n - 1 : 0);
  /* "CALL: text", the prefix WSJT-X (since 3.3.0-beta11) puts before a chat's
   * messages: whatever calls the text then names, this one sends. Growing: once
   * the word after it is whole — it may be CQ */
  char pre[20];
  g_strlcpy(pre, n ? w[0] : "", sizeof pre);
  char *colon = strchr(pre, ':');
  if (colon && !colon[1]) {
    *colon = 0;
    if (call_like(pre)) {
      if (!whole && closed < 2) { return FALSE; }
      g_strlcpy(call, pre, size);
      *cq = n > 1 && strcmp(w[1], "CQ") == 0;
      return TRUE;
    }
  }
  /* "… DE CALL": the station sending */
  for (guint i = 0; i + 1 < n; i++) {
    if (strcmp(w[i], "DE") == 0 && i + 1 < closed && call_like(w[i + 1])) {
      g_strlcpy(call, w[i + 1], size);
      for (guint k = 0; k < i; k++) { if (strcmp(w[k], "CQ") == 0) { *cq = TRUE; } }
      return TRUE;
    }
  }
  /* "CQ [TEST|DX|…] CALL …" and "CALL CQ" (JTTY's own "CQ KA1ABC CQ") */
  for (guint i = 0; i < n; i++) {
    if (strcmp(w[i], "CQ") != 0) { continue; }
    for (guint k = i + 1; k < closed && k <= i + 3; k++) {
      if (call_like(w[k])) { g_strlcpy(call, w[k], size); *cq = TRUE; return TRUE; }
    }
    if (i > 0 && call_like(w[i - 1])) { g_strlcpy(call, w[i - 1], size); *cq = TRUE; return TRUE; }
  }
  /* "CALL1 CALL2 …": to CALL1 (said once or more) from CALL2, as in FT8; a call
   * said twice and no other: its own. The message's first words only — a call
   * named inside a chat sends nothing. A spot is not taken back, so a growing
   * message waits while the calls or a "DE" may still go on
   * ("OK1HRA OK1HRA" … "DE OK2ABC") */
  if (closed < 2 || !call_like(w[0])) { return FALSE; }
  guint k = 1;
  while (k < closed && strcmp(w[k], w[0]) == 0) { k++; }
  const gboolean other = k < closed && call_like(w[k]);
  if (!whole) {
    const char *last = w[n - 1];
    if (!other || k + 1 >= n || (closed < n && (strcmp(last, "D") == 0 || strcmp(last, "DE") == 0)) ||
        strcmp(w[closed - 1], "DE") == 0) {
      return FALSE;
    }
  }
  if (!other && k < 2) { return FALSE; }
  g_strlcpy(call, other ? w[k] : w[0], size);
  return TRUE;
}

char *skim_jtty_find_decoder(void) {
  char *self = g_file_read_link("/proc/self/exe", NULL);
  if (self) {
    char *dir = g_path_get_dirname(self);
    const char *const tries[] = { "ionospotter-jttyd", "vendor/wsjtx-jtty/ionospotter-jttyd",
                                  "../vendor/wsjtx-jtty/ionospotter-jttyd", NULL };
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
  return g_find_program_in_path("ionospotter-jttyd");
}

/* ---- the whole ------------------------------------------------------------------- */

typedef struct {
  gint64  start_ms;
  guint   n;
  gint16  pcm[];
} Chunk;

typedef struct {
  gint64   key;                        /* slot << 40 | the helper's run << 32 | id */
  guint    slot;
  double   audio_hz;
  int      snr;
  gint64   start_ms, latest_ms, updated_ms;
  int      state;
  char     text[96];
  char     call[20];                   /* its sender, once spotted              */
  gint64   gid;                        /* its group: the same transmission on the
                                        * dial's other streams (merged)          */
} Msg;

/* A transmission as the dial's streams decoded it (merged: up to three
 * messages, one a stream; else one) — the page shows it once. */
typedef struct {
  gint64   gid;
  guint    base;                       /* the dial's slot (the combination's)   */
  guint    mask;                       /* 1 << src of the streams that have it  */
  gint64   updated_ms;
  gboolean counted, held;              /* in the dial's counts; a call held     */
} Group;

typedef struct {
  gint64 ms;                           /* the call last read from a message …   */
  gint64 gid;                          /* … of this transmission …              */
  gint64 start_ms;                     /* … which began then                    */
} Heard;

typedef struct _SkimHdJtty SkimHdJtty;

/* merged decoding's counts of a dial (its combination's slot) */
typedef struct {
  guint64 all, n[3], only[3];          /* transmissions decoded, by stream      */
  guint64 frames;                      /* IQ frames the antennas' streams took  */
  gint64  since;                       /* unix s, the first counted             */
} Div;

typedef struct {
  SkimHdJtty *j;
  guint       idx, rx;
  guint       src;                     /* SKIM_JTTY_SRC_*: the combination, A, B */
  guint       base;                    /* the dial's combination slot           */
  gboolean    merged;                  /* (the combination's) A and B beside it */
  double      rate;                    /* the receiver's                        */
  Div         div;
  char        band[16];
  double      dial_hz;
  SkimDigiRx *drx;
  GAsyncQueue *q;                      /* Chunk *, NULL = stop                   */
  GThread    *writer;
  /* the helper (writer thread's) */
  GSubprocess *proc;
  GThread    *reader;
  guint       run;                     /* the helper's number (ids are per run)  */
  gint64      origin_ms;               /* the wall time of its first sample      */
  gint64      fed;                     /* samples written                        */
  gboolean    remote;                  /* a worker decodes it (no IQ, no helper) */
  guint       rrun;                    /* … the worker's run of its last line    */
} Slot;

struct _SkimHdJtty {
  SkimHdJttyConfig cfg;
  char        *decoder;
  guint        nb;
  char       **names;
  Slot         slot[SKIM_JTTY_MAX_SLOTS];
  guint        nslots;
  GMutex       lock;                   /* msgs, fold, counters                   */
  GHashTable  *msgs;                   /* key → Msg *                            */
  GHashTable  *fold;                   /* "CALL band" → last spot (s)            */
  GHashTable  *groups;                 /* gid → Group *                          */
  GHashTable  *heard;                  /* call → Heard *: one-frame calls held   */
  GHashTable  *known;                  /* call → gint64 *: confirmed (unix s)    */
  char        *known_path;             /* <state>/jtty-known.tsv, NULL = none    */
  gboolean     known_dirty;
  gint64       known_saved;            /* monotonic s                            */
  guint64      spots, restarts, held;
};

static gint64 now_ms(void) { return g_get_real_time() / 1000; }

/* ---- the calls confirmed on JTTY (jtty-known.tsv: CALL<TAB>unix, as JS8's) ------- */

static void known_load(SkimHdJtty *j) {
  char *text = NULL;
  if (!j->known_path || !g_file_get_contents(j->known_path, &text, NULL, NULL)) { return; }
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  char **lines = g_strsplit(text, "\n", -1);
  for (char **ln = lines; *ln; ln++) {
    char call[20];
    long long t = 0;
    if (sscanf(*ln, "%19s %lld", call, &t) != 2 || now - t > (gint64)SKIM_JTTY_KNOWN_DAYS * 86400 ||
        !skim_callsign_is_valid(call)) {
      continue;
    }
    gint64 *v = g_new(gint64, 1);
    *v = t;
    g_hash_table_replace(j->known, g_strdup(call), v);
  }
  g_strfreev(lines);
  g_free(text);
}

static char *known_text(SkimHdJtty *j) {          /* lock held */
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  GString *s = g_string_new("# calls confirmed on JTTY (ionospotter), call<TAB>unix time\n");
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, j->known);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    if (now - *(gint64 *)v > (gint64)SKIM_JTTY_KNOWN_DAYS * 86400) {
      g_hash_table_iter_remove(&it);
      continue;
    }
    g_string_append_printf(s, "%s\t%" G_GINT64_FORMAT "\n", (const char *)k, *(gint64 *)v);
  }
  j->known_dirty = FALSE;
  j->known_saved = g_get_monotonic_time() / G_USEC_PER_SEC;
  return g_string_free(s, FALSE);
}

static void known_write(SkimHdJtty *j, char *text) {
  GError *e = NULL;
  if (text && j->known_path && !g_file_set_contents(j->known_path, text, -1, &e)) {
    g_warning("jtty: %s", e->message);
    g_error_free(e);
  }
  g_free(text);
}

static gboolean scp_has(const char *call) {
  if (skim_callsign_dict_has(call)) { return TRUE; }
  const char *slash = strrchr(call, '/');                 /* OK1ABC/P → OK1ABC */
  if (slash && slash - call >= 3) {
    char base[20];
    g_strlcpy(base, call, MIN(sizeof base, (gsize)(slash - call) + 1));
    return skim_callsign_dict_has(base);
  }
  return FALSE;
}

static void prune(SkimHdJtty *j, gint64 now) {
  GHashTableIter it;
  gpointer v;
  g_hash_table_iter_init(&it, j->msgs);
  while (g_hash_table_iter_next(&it, NULL, &v)) {
    if (((Msg *)v)->updated_ms < now - SKIM_JTTY_KEEP_S * 1000) { g_hash_table_iter_remove(&it); }
  }
  g_hash_table_iter_init(&it, j->heard);
  while (g_hash_table_iter_next(&it, NULL, &v)) {
    if (((Heard *)v)->ms < now - SKIM_JTTY_CONFIRM_S * 1000) { g_hash_table_iter_remove(&it); }
  }
  /* a transmission quiet for 30 s on every stream: counted (merged) */
  g_hash_table_iter_init(&it, j->groups);
  while (g_hash_table_iter_next(&it, NULL, &v)) {
    Group *g = v;
    Slot *b = &j->slot[g->base];
    if (!g->counted && b->merged && g->updated_ms < now - 30000) {
      g->counted = TRUE;
      if (!b->div.since) { b->div.since = now / 1000; }
      b->div.all++;
      for (guint k = 0; k < 3; k++) {
        if (g->mask & (1u << k)) { b->div.n[k]++; }
        if (g->mask == (1u << k)) { b->div.only[k]++; }
      }
    }
    if (g->updated_ms < now - SKIM_JTTY_KEEP_S * 1000) { g_hash_table_iter_remove(&it); }
  }
  if (g_hash_table_size(j->fold) > 4096) {
    g_hash_table_iter_init(&it, j->fold);
    while (g_hash_table_iter_next(&it, NULL, &v)) {
      if (GPOINTER_TO_SIZE(v) + SKIM_JTTY_FOLD_S < (gsize)(now / 1000)) { g_hash_table_iter_remove(&it); }
    }
  }
}

/* a line of the helper: the message updated; its sender spotted once */
static void take(Slot *s, guint run, gint64 origin_ms, const SkimJttyUpdate *u) {
  SkimHdJtty *j = s->j;
  const gint64 now = now_ms();
  const gint64 key = ((gint64)s->idx << 40) | ((gint64)(run & 0xff) << 32) | (u->id & 0xffffffff);
  char call[20] = "";
  gboolean cq = FALSE, spot = FALSE;
  /* whole: complete; expired or ended may stop inside a word */
  const gboolean has = skim_jtty_sender(u->text, u->state == 1, call, sizeof call, &cq);
  const gboolean terminal = u->state != 0;
  const gboolean frames2 = u->latest - u->start > SKIM_JTTY_FRAME_S / 2;   /* two frames or more */
  char *save = NULL;
  g_mutex_lock(&j->lock);
  prune(j, now);
  const gint64 start_ms = origin_ms + (gint64)llround(u->start * 1000);
  const gint64 latest_ms = origin_ms + (gint64)llround(u->latest * 1000);
  Msg *m = g_hash_table_lookup(j->msgs, &key);
  if (!m) {
    m = g_new0(Msg, 1);
    m->key = key;
    m->slot = s->idx;
    m->gid = key;
    /* merged: the same transmission on another stream of the dial — its
     * frames overlap (a stream may miss the first ones), its tones within
     * 20 Hz */
    if (j->slot[s->base].merged) {
      GHashTableIter it;
      gpointer v;
      g_hash_table_iter_init(&it, j->msgs);
      while (g_hash_table_iter_next(&it, NULL, &v)) {
        const Msg *o = v;
        const Slot *os = &j->slot[o->slot];
        if (os->base == s->base && os->src != s->src && fabs(o->audio_hz - u->freq) <= 20 &&
            o->start_ms - 1000 <= latest_ms && start_ms <= o->latest_ms + 1000) {
          m->gid = o->gid;
          break;
        }
      }
    }
    g_hash_table_insert(j->msgs, &m->key, m);
  }
  Group *g = g_hash_table_lookup(j->groups, &m->gid);
  if (!g) {
    g = g_new0(Group, 1);
    g->gid = m->gid;
    g->base = s->base;
    g_hash_table_insert(j->groups, &g->gid, g);
  }
  g->mask |= 1u << s->src;
  g->updated_ms = now;
  m->audio_hz = u->freq;
  m->snr = u->snr;
  m->start_ms = start_ms;
  m->latest_ms = latest_ms;
  m->updated_ms = now;
  m->state = u->state;
  g_strlcpy(m->text, u->text, sizeof m->text);
  gboolean ok = FALSE;
  if (has && !m->call[0]) {
    /* confirmed: two frames; else a call known (MASTER.SCP, JTTY before) or
     * read from another message within 30 min — a one-frame message is
     * judged once it ended, a growing one may still get its second frame */
    gint64 *kn = g_hash_table_lookup(j->known, call);
    ok = frames2 || kn || scp_has(call);
    if (!ok && terminal) {
      /* another transmission: not this one on another stream (merged: the
       * same frame decoded thrice confirms nothing) */
      Heard *h = g_hash_table_lookup(j->heard, call);
      if (h && h->gid != m->gid && llabs(h->start_ms - start_ms) > (gint64)(SKIM_JTTY_FRAME_S * 500) &&
          now - h->ms <= SKIM_JTTY_CONFIRM_S * 1000) {
        ok = TRUE;
      } else {
        if (!h) {
          h = g_new0(Heard, 1);
          g_hash_table_insert(j->heard, g_strdup(call), h);
        }
        h->ms = now;
        h->gid = m->gid;
        h->start_ms = start_ms;
        if (!g->held) { g->held = TRUE; j->held++; }
      }
    }
    if (ok && !scp_has(call)) {                   /* kept: confirmed on JTTY */
      if (!kn) {
        kn = g_new(gint64, 1);
        g_hash_table_insert(j->known, g_strdup(call), kn);
      }
      *kn = now / 1000;
      j->known_dirty = TRUE;
      if (j->known_path && g_get_monotonic_time() / G_USEC_PER_SEC - j->known_saved >= 300) {
        save = known_text(j);
      }
    }
  }
  if (ok) {
    if (g->held) { g->held = FALSE; j->held--; }
    g_strlcpy(m->call, call, sizeof m->call);
    char *fk = g_strdup_printf("%s %s", call, s->band);
    gpointer last;
    const gsize t = (gsize)(now / 1000);
    if (!(g_hash_table_lookup_extended(j->fold, fk, NULL, &last) && GPOINTER_TO_SIZE(last) + SKIM_JTTY_FOLD_S > t)) {
      g_hash_table_replace(j->fold, fk, GSIZE_TO_POINTER(t));
      j->spots++;
      spot = TRUE;
    } else {
      g_free(fk);
    }
  }
  const double rf = s->dial_hz + u->freq + 47;   /* the signal's middle: 4 tones of 31.25 Hz */
  const int snr = u->snr;
  char text[sizeof m->text];
  g_strlcpy(text, m->text, sizeof text);       /* the message so far, outside the lock */
  g_mutex_unlock(&j->lock);
  known_write(j, save);
  if (spot && j->cfg.spot) { j->cfg.spot(call, rf, snr, cq, s->band, now / 1000, text, j->cfg.user); }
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
    char *line = g_data_input_stream_read_line_utf8(d, &len, NULL, NULL);
    if (!line) { break; }
    SkimJttyUpdate u;
    if (skim_jtty_parse_line(line, &u)) {
      take(a->s, a->run, a->origin_ms, &u);
      if (a->s->j->cfg.tap) {                  /* a worker: the line for its hub */
        const SkimHdJttyTap t = { a->s->dial_hz, a->s->src, a->run, a->origin_ms, line };
        a->s->j->cfg.tap(&t, a->s->j->cfg.user);
      }
    }
    g_free(line);
  }
  g_object_unref(d);
  g_free(a);
  return NULL;
}

static void helper_stop(Slot *s) {
  if (!s->proc) { return; }
  GOutputStream *in = g_subprocess_get_stdin_pipe(s->proc);
  if (in) { g_output_stream_close(in, NULL, NULL); }   /* EOF: the last window, the terminal lines */
  g_subprocess_wait(s->proc, NULL, NULL);
  if (s->reader) { g_thread_join(s->reader); s->reader = NULL; }
  g_clear_object(&s->proc);
}

static gboolean helper_start(Slot *s, gint64 origin_ms) {
  SkimHdJtty *j = s->j;
  if (!j->decoder) { return FALSE; }
  char f0[16], ftol[16];
  g_snprintf(f0, sizeof f0, "%d", SKIM_JTTY_F0);
  g_snprintf(ftol, sizeof ftol, "%d", SKIM_JTTY_FTOL);
  GError *e = NULL;
  /* nice 10, as the other decoders */
  s->proc = g_subprocess_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE, &e,
                             "nice", "-n", "10", j->decoder, f0, ftol, NULL);
  if (!s->proc) {
    g_warning("jtty: %s: %s", s->band, e->message);
    g_error_free(e);
    return FALSE;
  }
  s->run++;
  s->origin_ms = origin_ms;
  s->fed = 0;
  ReaderArg *a = g_new0(ReaderArg, 1);
  a->s = s;
  a->out = g_subprocess_get_stdout_pipe(s->proc);
  a->run = s->run;
  a->origin_ms = origin_ms;
  s->reader = g_thread_new("skim-jtty-rd", reader_main, a);
  if (s->run > 1) {
    g_mutex_lock(&j->lock);
    j->restarts++;
    g_mutex_unlock(&j->lock);
  }
  return TRUE;
}

static gboolean write_all(Slot *s, const gint16 *pcm, guint n) {
  GOutputStream *in = g_subprocess_get_stdin_pipe(s->proc);
  if (!in) { return FALSE; }
  gsize done = 0;
  const gboolean ok = g_output_stream_write_all(in, pcm, n * sizeof *pcm, &done, NULL, NULL);
  if (ok) { s->fed += n; }
  return ok;
}

static gpointer writer_main(gpointer p) {
  Slot *s = p;
  static const gint16 zeros[SKIM_DIGI_RATE / 10];
  for (;;) {
    Chunk *c = g_async_queue_pop(s->q);
    if (!c->n && c->start_ms < 0) { g_free(c); break; }   /* stop */
    if (s->proc) {
      /* the helper's clock: a gap in the IQ is silence; one over a minute,
       * or a block from before (a clock step), a new helper */
      const gint64 at = s->origin_ms + s->fed * 1000 / SKIM_DIGI_RATE, gap = c->start_ms - at;
      if (gap > 60000 || gap < -2000) { helper_stop(s); }   /* a helper that died: its write fails below */
      else {
        for (gint64 left = gap > 200 ? gap * SKIM_DIGI_RATE / 1000 : 0; left > 0 && s->proc;) {
          const guint k = (guint)MIN(left, (gint64)G_N_ELEMENTS(zeros));
          if (!write_all(s, zeros, k)) { helper_stop(s); break; }
          left -= k;
        }
      }
    }
    if (!s->proc && !helper_start(s, c->start_ms)) { g_free(c); continue; }
    if (!write_all(s, c->pcm, c->n)) {
      g_warning("jtty: %s: the decoder stopped — started again", s->band);
      helper_stop(s);
    }
    g_free(c);
  }
  helper_stop(s);
  return NULL;
}

/* digi_rx's stream (the source's digi thread): into the dial's queue; a
 * helper far behind (30 s queued) drops blocks rather than the IQ thread */
static void on_stream(gint64 start_ms, const gint16 *pcm, guint n, gpointer user) {
  Slot *s = user;
  if (g_async_queue_length(s->q) > 300) { return; }
  Chunk *c = g_malloc(sizeof(Chunk) + n * sizeof(gint16));
  c->start_ms = start_ms;
  c->n = n;
  memcpy(c->pcm, pcm, n * sizeof(gint16));
  g_async_queue_push(s->q, c);
}

SkimHdJtty *skim_hd_jtty_new(const SkimHdJttyConfig *cfg, guint nb, const char *const *names,
                             const double *centres, const double *rates) {
  SkimHdJtty *j = g_new0(SkimHdJtty, 1);
  j->cfg = *cfg;
  j->decoder = cfg->decoder ? g_strdup(cfg->decoder) : skim_jtty_find_decoder();
  j->nb = nb;
  j->names = g_new0(char *, nb + 1);
  for (guint b = 0; b < nb; b++) { j->names[b] = g_strdup(names[b]); }
  g_mutex_init(&j->lock);
  j->msgs = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, g_free);
  j->fold = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  j->heard = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  j->groups = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, g_free);
  j->known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  if (cfg->dir) { j->known_path = g_build_filename(cfg->dir, "jtty-known.tsv", NULL); }
  known_load(j);
  j->known_saved = g_get_monotonic_time() / G_USEC_PER_SEC;
  for (guint b = 0; b < nb; b++) {
    if (!cfg->band_on || !cfg->band_on[b]) { continue; }
    for (const SkimJttyDial *d = SKIM_JTTY_DIALS; d->band && j->nslots < SKIM_JTTY_MAX_SLOTS; d++) {
      if (!skim_jtty_covers(centres[b], rates[b], d->dial_hz)) { continue; }
      /* merged: antenna A's and B's own streams beside the combination,
       * each its own front end and helper */
      const gboolean remote = cfg->band_remote && cfg->band_remote[b];   /* a worker's: no IQ here */
      /* a worker's merged dial: its three streams' lines into three slots,
       * grouped here as there */
      const gboolean mg = cfg->band_merged && cfg->band_merged[b];
      const guint base = j->nslots;
      for (guint src = 0; src < (mg ? 3u : 1u) && j->nslots < SKIM_JTTY_MAX_SLOTS; src++) {
        Slot *s = &j->slot[j->nslots];
        s->j = j;
        s->idx = j->nslots++;
        s->rx = b;
        s->src = src;
        s->base = base;
        s->merged = mg && src == 0;
        s->rate = rates[b];
        g_strlcpy(s->band, d->band, sizeof s->band);
        s->dial_hz = d->dial_hz;
        s->remote = remote;
        s->q = g_async_queue_new();
        if (remote) { continue; }
        s->drx = skim_digi_rx_new(rates[b], centres[b], d->dial_hz, SKIM_JTTY_LO_HZ, SKIM_JTTY_HI_HZ,
                                  NULL, 0, NULL, NULL);
        skim_digi_rx_set_stream(s->drx, on_stream, s);
        if (j->decoder) { s->writer = g_thread_new("skim-jtty-wr", writer_main, s); }
      }
    }
  }
  return j;
}

void skim_hd_jtty_free(SkimHdJtty *j) {
  if (!j) { return; }
  for (guint i = 0; i < j->nslots; i++) {
    Slot *s = &j->slot[i];
    if (s->writer) {
      Chunk *stop = g_malloc0(sizeof(Chunk));
      stop->start_ms = -1;
      g_async_queue_push(s->q, stop);              /* after what is queued: nothing heard is lost */
      g_thread_join(s->writer);
    }
    Chunk *c;
    while ((c = g_async_queue_try_pop(s->q))) { g_free(c); }
    g_async_queue_unref(s->q);
    skim_digi_rx_free(s->drx);
  }
  if (j->known_dirty) { known_write(j, known_text(j)); }   /* the threads are gone */
  g_hash_table_unref(j->msgs);
  g_hash_table_unref(j->fold);
  g_hash_table_unref(j->heard);
  g_hash_table_unref(j->groups);
  g_hash_table_unref(j->known);
  g_free(j->known_path);
  g_mutex_clear(&j->lock);
  g_strfreev(j->names);
  g_free(j->decoder);
  g_free(j);
}

void skim_hd_jtty_push_at(SkimHdJtty *j, guint b, const float *iq, guint n, gint64 t_end_us) {
  if (!j) { return; }
  for (guint i = 0; i < j->nslots; i++) {
    if (j->slot[i].rx == b && j->slot[i].src == SKIM_JTTY_SRC_SUM && j->slot[i].drx) {
      skim_digi_rx_feed(j->slot[i].drx, iq, n, t_end_us);
    }
  }
}

void skim_hd_jtty_push_div(SkimHdJtty *j, guint b, guint src, const float *iq, guint n, gint64 t_end_us) {
  if (!j || src < 1 || src > 2) { return; }
  for (guint i = 0; i < j->nslots; i++) {
    Slot *s = &j->slot[i];
    if (s->rx != b || s->src != src || !s->drx) { continue; }
    skim_digi_rx_feed(s->drx, iq, n, t_end_us);
    if (src == SKIM_JTTY_SRC_A) {                 /* the time the antennas were decoded */
      g_mutex_lock(&j->lock);
      j->slot[s->base].div.frames += n;
      g_mutex_unlock(&j->lock);
    }
  }
}

void skim_hd_jtty_remote_took(SkimHdJtty *j, guint b, guint n) {
  if (!j) { return; }
  g_mutex_lock(&j->lock);
  for (guint i = 0; i < j->nslots; i++) {
    if (j->slot[i].rx == b && j->slot[i].remote && j->slot[i].merged) { j->slot[i].div.frames += n; }
  }
  g_mutex_unlock(&j->lock);
}

gboolean skim_hd_jtty_band_merged(SkimHdJtty *j, guint b) {
  if (!j) { return FALSE; }
  for (guint i = 0; i < j->nslots; i++) { if (j->slot[i].rx == b && j->slot[i].merged) { return TRUE; } }
  return FALSE;
}

gboolean skim_hd_jtty_inject_line(SkimHdJtty *j, const char *line) {
  if (!j || !line) { return FALSE; }
  const char *tab = strchr(line, '\t');
  double dial = 0;
  guint src = 0, run = 0;
  gint64 origin = 0;
  SkimJttyUpdate u;
  if (!tab || sscanf(line, "%lf %u %u %" G_GINT64_FORMAT, &dial, &src, &run, &origin) != 4 ||
      !skim_jtty_parse_line(tab + 1, &u)) {
    return FALSE;
  }
  Slot *s = NULL;
  for (guint i = 0; i < j->nslots && !s; i++) {
    if (j->slot[i].remote && j->slot[i].src == src && fabs(j->slot[i].dial_hz - dial) < 1) { s = &j->slot[i]; }
  }
  if (!s) { return FALSE; }
  /* the worker's helper: a new run, or the worker started again (its runs
   * from 1 once more) — this hub's own run, so no id meets an old one */
  g_mutex_lock(&j->lock);
  if (run != s->rrun || origin != s->origin_ms) {
    s->run++;
    s->rrun = run;
    s->origin_ms = origin;
  }
  const guint myrun = s->run;
  g_mutex_unlock(&j->lock);
  take(s, myrun, origin, &u);
  return TRUE;
}

char *skim_hd_jtty_tap_line(const SkimHdJttyTap *t) {
  char n[G_ASCII_DTOSTR_BUF_SIZE];
  char *l = g_strdup(t->line);
  for (char *c = l; *c; c++) {                   /* one line */
    if (*c == '\n' || *c == '\r' || *c == '\t') { *c = ' '; }
  }
  char *o = g_strdup_printf("JTTYX %s %u %u %" G_GINT64_FORMAT "\t%s\n", g_ascii_formatd(n, sizeof n, "%.1f", t->dial_hz),
                            t->src, t->run, t->origin_ms, l);
  g_free(l);
  return o;
}

gboolean skim_hd_jtty_band_used(SkimHdJtty *j, guint b) {
  if (!j) { return FALSE; }
  for (guint i = 0; i < j->nslots; i++) { if (j->slot[i].rx == b) { return TRUE; } }
  return FALSE;
}

guint skim_hd_jtty_band_dials(SkimHdJtty *j, guint b, double *out, guint max) {
  guint n = 0;
  for (guint k = 0; j && k < j->nslots; k++) {
    gboolean dup = j->slot[k].rx != b;
    for (guint i = 0; i < n && !dup; i++) { dup = out[i] == j->slot[k].dial_hz; }
    if (!dup && n < max) { out[n++] = j->slot[k].dial_hz; }
  }
  return n;
}

static void jstr(GString *o, const char *v) {
  g_string_append_c(o, '"');
  skim_json_append(o, v);
  g_string_append_c(o, '"');
}

char *skim_hd_jtty_status_json(SkimHdJtty *j) {
  GString *o = g_string_new("{\"on\":true,\"decoder\":");
  g_string_append(o, j->decoder ? "true" : "false");
  g_string_append(o, ",\"dials\":[");
  for (guint i = 0, nd = 0; i < j->nslots; i++) {
    const Slot *s = &j->slot[i];
    if (s->src != SKIM_JTTY_SRC_SUM) { continue; }
    g_string_append_printf(o, "%s{\"band\":", nd++ ? "," : "");
    jstr(o, s->band);
    g_string_append_printf(o, ",\"mode\":\"JTTY\",\"dial_hz\":%.0f,\"rx\":%u,\"lo_hz\":%.0f,\"hi_hz\":%.0f}",
                           s->dial_hz, s->rx, s->dial_hz + SKIM_JTTY_LO_HZ, s->dial_hz + SKIM_JTTY_HI_HZ);
  }
  g_mutex_lock(&j->lock);
  prune(j, now_ms());
  /* merged: a receiver's dials' counts together (as ft8.rx[].div); cycles =
   * the minutes the antennas' streams were decoded */
  g_string_append(o, "],\"rx\":[");
  for (guint b = 0, nr = 0; b < j->nb; b++) {
    Div d = { 0 };
    gboolean mg = FALSE;
    for (guint i = 0; i < j->nslots; i++) {
      const Slot *s = &j->slot[i];
      if (s->rx != b || !s->merged) { continue; }
      mg = TRUE;
      d.all += s->div.all;
      for (guint k = 0; k < 3; k++) {
        d.n[k] += s->div.n[k];
        d.only[k] += s->div.only[k];
      }
      d.frames += (guint64)(s->div.frames / s->rate);   /* s */
      if (s->div.since && (!d.since || s->div.since < d.since)) { d.since = s->div.since; }
    }
    if (!mg) { continue; }
    g_string_append_printf(o, "%s{\"band\":", nr++ ? "," : "");
    jstr(o, j->names[b]);
    g_string_append_printf(o, ",\"div\":{\"mode\":\"merged\",\"cycles\":%" G_GUINT64_FORMAT ",\"all\":%" G_GUINT64_FORMAT
                           ",\"sum\":%" G_GUINT64_FORMAT ",\"a\":%" G_GUINT64_FORMAT ",\"b\":%" G_GUINT64_FORMAT
                           ",\"only_sum\":%" G_GUINT64_FORMAT ",\"only_a\":%" G_GUINT64_FORMAT ",\"only_b\":%" G_GUINT64_FORMAT
                           ",\"since\":%" G_GINT64_FORMAT "}}", d.frames / 60, d.all, d.n[0], d.n[1], d.n[2],
                           d.only[0], d.only[1], d.only[2], d.since);
  }
  g_string_append_printf(o, "],\"messages\":%u,\"spots\":%" G_GUINT64_FORMAT ",\"held\":%" G_GUINT64_FORMAT
                         ",\"restarts\":%" G_GUINT64_FORMAT ",\"recent\":[",
                         g_hash_table_size(j->msgs), j->spots, j->held, j->restarts);
  GHashTableIter it;
  gpointer v;
  gboolean first = TRUE;
  const gint64 since = now_ms() - 1800 * 1000;
  g_hash_table_iter_init(&it, j->msgs);
  while (g_hash_table_iter_next(&it, NULL, &v)) {
    const Msg *m = v;
    if (!m->call[0] || m->updated_ms < since) { continue; }
    g_string_append(o, first ? "{\"call\":" : ",{\"call\":");
    first = FALSE;
    jstr(o, m->call);
    g_string_append(o, ",\"band\":");
    jstr(o, j->slot[m->slot].band);
    g_string_append_c(o, '}');
  }
  g_mutex_unlock(&j->lock);
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

static gint by_start(gconstpointer a, gconstpointer b) {
  const Msg *x = *(Msg *const *)a, *y = *(Msg *const *)b;
  return x->start_ms < y->start_ms ? -1 : x->start_ms > y->start_ms;
}

char *skim_hd_jtty_messages_json(SkimHdJtty *j, double dial_hz, gint64 since_ms) {
  const gint64 now = now_ms();
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "{\"now\":%" G_GINT64_FORMAT ",\"messages\":[", now);
  g_mutex_lock(&j->lock);
  prune(j, now);
  /* a transmission once (merged: its streams' messages are one group): the
   * member that holds the most text — complete before not, the combination
   * first — under the group's id, updated when any member was */
  GHashTable *best = g_hash_table_new(g_int64_hash, g_int64_equal);
  GHashTableIter it;
  gpointer v;
  g_hash_table_iter_init(&it, j->msgs);
  while (g_hash_table_iter_next(&it, NULL, &v)) {
    const Msg *m = v;
    if (dial_hz > 0 && fabs(j->slot[m->slot].dial_hz - dial_hz) > 1) { continue; }
    const Msg *b = g_hash_table_lookup(best, &m->gid);
    if (b) {
      const gsize lm = strlen(m->text), lb = strlen(b->text);
      const gboolean better = lm != lb ? lm > lb : (m->state == 1) != (b->state == 1) ? m->state == 1
                              : j->slot[m->slot].src < j->slot[b->slot].src;
      if (!better) { continue; }
    }
    g_hash_table_replace(best, (gpointer)&m->gid, v);
  }
  GPtrArray *l = g_ptr_array_new();
  g_hash_table_iter_init(&it, best);
  while (g_hash_table_iter_next(&it, NULL, &v)) {
    const Msg *m = v;
    const Group *g = g_hash_table_lookup(j->groups, &m->gid);
    if ((g ? g->updated_ms : m->updated_ms) <= since_ms) { continue; }
    g_ptr_array_add(l, v);
  }
  g_hash_table_unref(best);
  g_ptr_array_sort(l, by_start);
  static const char *const ST[] = { "growing", "complete", "expired", "ended" };
  for (guint i = 0; i < l->len; i++) {
    const Msg *m = l->pdata[i];
    const Group *g = g_hash_table_lookup(j->groups, &m->gid);
    /* the group's call: any member's that was spotted */
    const char *call = m->call;
    if (!call[0]) {
      GHashTableIter mi;
      gpointer mv;
      g_hash_table_iter_init(&mi, j->msgs);
      while (!call[0] && g_hash_table_iter_next(&mi, NULL, &mv)) {
        if (((Msg *)mv)->gid == m->gid && ((Msg *)mv)->call[0]) { call = ((Msg *)mv)->call; }
      }
    }
    g_string_append_printf(o, "%s{\"id\":%" G_GINT64_FORMAT ",\"dial\":%.0f,\"band\":", i ? "," : "", m->gid,
                           j->slot[m->slot].dial_hz);
    jstr(o, j->slot[m->slot].band);
    g_string_append_printf(o, ",\"audioHz\":%.1f,\"snr\":%d,\"startT\":%" G_GINT64_FORMAT ",\"latestT\":%" G_GINT64_FORMAT
                           ",\"updated\":%" G_GINT64_FORMAT ",\"text\":", m->audio_hz, m->snr, m->start_ms,
                           m->latest_ms, g ? g->updated_ms : m->updated_ms);
    jstr(o, m->text);
    g_string_append_printf(o, ",\"complete\":%s,\"status\":\"%s\",\"call\":", m->state == 1 ? "true" : "false",
                           ST[CLAMP(m->state, 0, 3)]);
    jstr(o, call);
    if (g && j->slot[g->base].merged) {           /* merged: who decoded it */
      g_string_append_printf(o, ",\"src\":\"%s%s%s\"", g->mask & 1 ? "S" : "", g->mask & 2 ? "A" : "",
                             g->mask & 4 ? "B" : "");
    }
    g_string_append_c(o, '}');
  }
  g_mutex_unlock(&j->lock);
  g_ptr_array_unref(l);
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}
