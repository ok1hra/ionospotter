/* gated.c — the Gated Rule (WX7V/WF8Z) on CW v4's words. See gated.h.
 *
 * A port of SparkGap's spot_rule2.py (GateSpotRule) and the parts of
 * spot_rule.py it calls (split_runs, tokens, slash_reads, is_exchange,
 * _lev1), commit of 2026-12-12 (github.com/hotairfred/SparkGap): the gates,
 * their order, constants and reasons as there; the names of the Python
 * functions are kept in the comments so a change upstream can be followed.
 * What differs: no second filter path (one copy a window), the node options
 * at SparkGap's defaults (gated.h), and how the words reach it (30-s windows
 * of a pipeline slot).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA; the rule: Chris White WX7V, with
 * additions by Fred Krause WF8Z (SparkGap, GPL-3.0).
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "gated.h"

#include "callsign.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define BUFFER_CHARS   256        /* gate S: a signal's text judged at once      */
#define LOOKAHEAD      3          /* gate 7: words after a keyword for its call  */
#define WINDOW_S       600.0      /* window ids live this long                   */
#define PRUNE_S        60.0
#define MOVE_KHZ       1.0        /* gates 9, 10: a move this large = elsewhere  */
#define STRONGER_S     60.0       /* gate 9                                      */
#define SAME_BAND_KHZ  600.0
#define STRONGER_DB    6.0
#define BEACON_KHZ     5.0        /* gate 12                                     */
#define BEACON_MIN_CHARS 3
#define BUSTED_KHZ     0.3        /* gate 4: busted copy                         */
#define BUSTED_S       300.0
#define BUSTED_MIN_WINDOWS 3
#define RESPOT_S       615.0      /* gate 10: 10 min + 15 s, as RBN times it     */
#define SLASH_MIN      2          /* a portable form read in this many windows   */
#define APART_DB       6.0        /* gate 7: words' levels                       */
#define APART_TOKENS   4
#define APART_WEAK_DB  12.0
#define APART_WEAK_SLOPE 0.5
#define APART_WEAK_MAX 5.0
#define NEAR_S         600.0      /* gate 4: one Morse error                     */
#define NEAR_KHZ       0.2
#define OWNER_S        300.0      /* gate 13                                     */
#define OWNER_NOW      90.0
#define OWNER_MIN      4
#define OWNER_RATIO    3.0
#define SIGNOFF_MIN    2          /* gate 7: QSO sign-offs                       */
#define SIGNOFF_WORDS  4
#define PASS_S         30.0       /* SparkGap's decode window                    */
/* Our level over the floor reads 7–9 dB above CW Skimmer's SNR on the same
 * stations (CLAUDE.md, the evidence extractor's SNR): the rule's absolute
 * levels (the weak call's allowance) are on that scale. */
#define LVL_RBN_DB     8.0

/* ---- regular expressions (spot_rule2.CALL_RE, spot_rule.CALL_RE …) ------ */

static GRegex *R_CALL2, *R_CALL1, *R_STRUCT, *R_RST, *R_SUFFIX;

static gpointer regex_init(gpointer unused) {
  (void)unused;
  const GRegexCompileFlags f = G_REGEX_OPTIMIZE;
  R_CALL2 = g_regex_new("^(?:[A-Z0-9]{1,3}/)?(?:[A-Z]{1,2}|[0-9][A-Z]{1,2})[0-9]{1,4}[A-Z]{1,6}"
                        "(?:/[A-Z0-9]{1,3})?$", f, 0, NULL);
  R_CALL1 = g_regex_new("^(?:[A-Z0-9]{1,3}/)?(?:[A-Z]{1,2}|[0-9][A-Z])[0-9]{1,4}[A-Z]{1,6}"
                        "(?:/[A-Z0-9]{1,3})?$", f, 0, NULL);
  R_STRUCT = g_regex_new("^(?:[A-Z]{1,2}|[0-9][A-Z]{1,2})[0-9]{1,4}[A-Z]{1,6}$", f, 0, NULL);
  R_RST = g_regex_new("^[5E][9N][9N]$", f, 0, NULL);
  R_SUFFIX = g_regex_new("^(?:[0-9]|[PMAB]|MM|AM|QRP|(?=[A-Z0-9]{2,3}$)[A-Z]+[0-9][A-Z0-9]*)$", f, 0, NULL);
  return NULL;
}

static void regex_once(void) {
  static GOnce once = G_ONCE_INIT;
  g_once(&once, regex_init, NULL);
}

static gboolean is_call(const char *s) { return g_regex_match(R_CALL2, s, 0, NULL); }   /* spot_rule2 */
static gboolean is_call1(const char *s) { return g_regex_match(R_CALL1, s, 0, NULL); }  /* spot_rule  */
static gboolean is_rst(const char *s) { return g_regex_match(R_RST, s, 0, NULL); }

/* ---- small string helpers ------------------------------------------------ */

static gboolean in_set(const char *s, const char *const *set) {
  for (; *set; set++) {
    if (strcmp(s, *set) == 0) { return TRUE; }
  }
  return FALSE;
}

static gboolean is_alpha(const char *s) {
  if (!*s) { return FALSE; }
  for (; *s; s++) {
    if (!g_ascii_isalpha(*s)) { return FALSE; }
  }
  return TRUE;
}

static gboolean is_alnum(const char *s) {
  if (!*s) { return FALSE; }
  for (; *s; s++) {
    if (!g_ascii_isalnum(*s)) { return FALSE; }
  }
  return TRUE;
}

static gboolean has_digit(const char *s) {
  for (; *s; s++) {
    if (g_ascii_isdigit(*s)) { return TRUE; }
  }
  return FALSE;
}

/* every character of s is one of set's (Python: set(s) <= set(chars)) */
static gboolean only_of(const char *s, const char *chars) {
  for (; *s; s++) {
    if (!strchr(chars, *s)) { return FALSE; }
  }
  return TRUE;
}

static gboolean has_suffix(const char *s, const char *suf) { return g_str_has_suffix(s, suf); }

static const char *const KEYWORDS[] = { "CQ", "TEST", NULL };
static const char *const QUALIFIERS[] = { "SS", "NA", "FD", "CWT", "SST", "MST", "POTA", "SOTA", "WWFF",
                                          "IOTA", "SKCC", "QRP", "DX", NULL };
static const char *const SIGNOFF[] = { "AR", "KN", "SK", "BK", "TU", NULL };    /* gate 7, not K or BT */
static const char *const STOP_WORDS[] = { "TU", "DE", "CQ", "TEST", "CWT", "SST", "MST", "QRZ", "AGN",
                                          "NR", "TNX", "GL", "BK", NULL };
static const char *const PROSIGNS[] = { "K", "AR", "KN", "BK", "SK", "TU", "EE", "DX", "UP", "NA", "GM",
                                        "GE", "GA", "GN", "ES", "HW", "CL", "OK", "RR", "UR", "OP", "VY",
                                        "FB", "HI", NULL };
static const char *const TRIGGER_WORDS[] = { "CQ", "TEST", "CWT", "SST", "MST", NULL };
static const char *const NOT_COUNTY[] = { "QTH", "QRL", "QRZ", "QSL", "QRP", "QSY", "RST", "NAME", "POTA",
                                          "SOTA", "WWFF", "IOTA", "SKCC", "NAQP", "TNX", "AGN", "PSE", NULL };
static const char *const MERGED[] = { "CQ", "TEST", "CWT", "SST", "MST", "DE", NULL };
/* _MERGED_PREFIXES + TU, longest first (Python's stable sort by length) */
static const char *const SRT_PRE[] = { "TEST", "CWT", "SST", "MST", "CQ", "DE", "TU", NULL };
static const char *const NCDXF[] = { "4U1UN", "VE8AT", "W6WX", "KH6RS", "ZL6B", "VK6RBP", "JA2IGY", "RR9O",
                                     "VR2B", "4S7B", "ZS6DN", "5Z4B", "4X6TU", "OH2B", "CS3B", "LU4AA",
                                     "OA4B", "YV5B", NULL };
static const double NCDXF_KHZ[] = { 14100.0, 18110.0, 21150.0, 24930.0, 28200.0 };

static gboolean apart_word(const char *s) {
  return in_set(s, KEYWORDS) || in_set(s, QUALIFIERS) || strcmp(s, "DE") == 0 || strcmp(s, "QRZ") == 0;
}

/* a token array: GPtrArray of g_strdup'd strings */
static GPtrArray *toks_new(void) { return g_ptr_array_new_with_free_func(g_free); }
#define TK(a, i) ((const char *)g_ptr_array_index((a), (i)))

/* Python str.split() */
static GPtrArray *ws_split(const char *text) {
  GPtrArray *out = toks_new();
  const char *p = text;
  while (*p) {
    while (*p && g_ascii_isspace(*p)) { p++; }
    const char *s = p;
    while (*p && !g_ascii_isspace(*p)) { p++; }
    if (p > s) { g_ptr_array_add(out, g_strndup(s, (gsize)(p - s))); }
  }
  return out;
}

/* _SPLIT_RE.split(text): runs of A-Z 0-9 ? / */
static GPtrArray *split_re(const char *text) {
  GPtrArray *out = toks_new();
  const char *p = text;
  while (*p) {
    while (*p && !(g_ascii_isupper(*p) || g_ascii_isdigit(*p) || *p == '?' || *p == '/')) { p++; }
    const char *s = p;
    while (*p && (g_ascii_isupper(*p) || g_ascii_isdigit(*p) || *p == '?' || *p == '/')) { p++; }
    if (p > s) { g_ptr_array_add(out, g_strndup(s, (gsize)(p - s))); }
  }
  return out;
}

static char *strip_slash(const char *s) {
  while (*s == '/') { s++; }
  gsize n = strlen(s);
  while (n && s[n - 1] == '/') { n--; }
  return g_strndup(s, n);
}

/* base(): the longest part of a portable call (HK3/NP4Z/P → NP4Z) */
static char *base_of(const char *call) {
  char **p = g_strsplit(call, "/", -1);
  const char *best = "";
  for (char **q = p; *q; q++) {
    if (strlen(*q) > strlen(best)) { best = *q; }
  }
  char *out = g_strdup(best);
  g_strfreev(p);
  return out;
}

/* _lev1: exactly one edit apart */
static gboolean lev1(const char *a, const char *b) {
  const gsize la = strlen(a), lb = strlen(b);
  if (strcmp(a, b) == 0 || (la > lb ? la - lb : lb - la) > 1) { return FALSE; }
  if (la == lb) {
    guint d = 0;
    for (gsize i = 0; i < la; i++) { d += a[i] != b[i]; }
    return d == 1;
  }
  const char *s = la < lb ? a : b, *l = la < lb ? b : a;
  const gsize ll = MAX(la, lb);
  for (gsize i = 0; i < ll; i++) {          /* long[:i] + long[i+1:] == short */
    if (strncmp(l, s, i) == 0 && strcmp(l + i + 1, s + i) == 0) { return TRUE; }
  }
  return FALSE;
}

static guint edit_distance(const char *a, const char *b) {
  const gsize la = strlen(a), lb = strlen(b);
  guint *prev = g_new(guint, lb + 1), *cur = g_new(guint, lb + 1);
  for (gsize j = 0; j <= lb; j++) { prev[j] = (guint)j; }
  for (gsize i = 1; i <= la; i++) {
    cur[0] = (guint)i;
    for (gsize j = 1; j <= lb; j++) {
      cur[j] = MIN(MIN(prev[j] + 1, cur[j - 1] + 1), prev[j - 1] + (a[i - 1] != b[j - 1]));
    }
    guint *t = prev; prev = cur; cur = t;
  }
  const guint d = prev[lb];
  g_free(prev);
  g_free(cur);
  return d;
}

/* near_copy: one station read two ways (gate 13) */
static gboolean near_copy(const char *a, const char *b) {
  if (strcmp(a, b) == 0) { return TRUE; }
  const gsize la = strlen(a), lb = strlen(b);
  if ((g_str_has_prefix(b, a) || has_suffix(b, a)) && lb > la && lb - la <= 3) { return TRUE; }
  if ((g_str_has_prefix(a, b) || has_suffix(a, b)) && la > lb && la - lb <= 3) { return TRUE; }
  if (MIN(la, lb) >= 5 && (la > lb ? la - lb : lb - la) <= 2) { return edit_distance(a, b) <= 2; }
  return lev1(a, b);
}

/* clip_of (spot_rule2): call is a cut-off copy of longer, more than noise or
 * sign-off letters missing */
static gboolean clip_of(const char *call, const char *longer) {
  if (strcmp(longer, call) == 0 || strchr(longer, '/')) { return FALSE; }
  const gsize lc = strlen(call), ll = strlen(longer);
  char *extra = NULL;
  if (g_str_has_prefix(longer, call)) { extra = g_strdup(longer + lc); }
  else if (ll >= lc && has_suffix(longer, call)) { extra = g_strndup(longer, ll - lc); }
  const gboolean r = extra && *extra && !only_of(extra, "ETISK");
  g_free(extra);
  return r;
}

/* fuller_copy: other is a fuller or corrected copy of call */
static gboolean fuller_copy(const char *call, const char *other) {
  const gsize lc = strlen(call), lo = strlen(other);
  if (lo == lc) { return lev1(call, other); }
  if (lo < lc) { return FALSE; }
  if (clip_of(call, other)) { return TRUE; }
  if (lo == lc + 1 && lev1(call, other)) {
    gsize i = 0;
    while (i < lo && i < lc && other[i] == call[i]) { i++; }
    return !strchr("ETIS", other[i]) && i > 0 && i < lo - 1;
  }
  return FALSE;
}

/* ---- Morse (morse_neighbours, morse_near) -------------------------------- */

static const char *const MORSE[36] = {
  ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--", "-.",
  "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--..",
  "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----.",
};

static const char *morse_of(char c) {
  if (c >= 'A' && c <= 'Z') { return MORSE[c - 'A']; }
  if (c >= '0' && c <= '9') { return MORSE[26 + c - '0']; }
  return NULL;
}

static char unmorse(const char *code) {
  for (int i = 0; i < 36; i++) {
    if (strcmp(MORSE[i], code) == 0) { return i < 26 ? (char)('A' + i) : (char)('0' + i - 26); }
  }
  return 0;
}

static void nb_add(GHashTable *out, const char *call, gsize i, gsize drop, const char *ins) {
  GString *s = g_string_new_len(call, (gssize)i);
  g_string_append(s, ins);
  g_string_append(s, call + i + drop);
  g_hash_table_add(out, g_string_free(s, FALSE));
}

static GHashTable *morse_neighbours(const char *call) {
  GHashTable *out = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  const gsize n = strlen(call);
  char buf[16], one[2] = { 0, 0 }, two[3] = { 0, 0, 0 };
  for (gsize i = 0; i < n; i++) {
    const char *code = morse_of(call[i]);
    if (!code) { continue; }
    const gsize L = strlen(code);
    /* an element lost, a dit added, an element flipped */
    for (gsize j = 0; j < L; j++) {
      g_snprintf(buf, sizeof buf, "%.*s%s", (int)j, code, code + j + 1);
      if ((one[0] = unmorse(buf))) { nb_add(out, call, i, 1, one); }
    }
    for (gsize j = 0; j <= L; j++) {
      g_snprintf(buf, sizeof buf, "%.*s.%s", (int)j, code, code + j);
      if ((one[0] = unmorse(buf))) { nb_add(out, call, i, 1, one); }
    }
    for (gsize j = 0; j < L; j++) {
      g_strlcpy(buf, code, sizeof buf);
      buf[j] = code[j] == '.' ? '-' : '.';
      if ((one[0] = unmorse(buf))) { nb_add(out, call, i, 1, one); }
    }
    /* one character read as two (a gap too many) */
    for (gsize j = 1; j < L; j++) {
      char a[8], b[8];
      g_snprintf(a, sizeof a, "%.*s", (int)j, code);
      g_strlcpy(b, code + j, sizeof b);
      if ((two[0] = unmorse(a)) && (two[1] = unmorse(b))) { nb_add(out, call, i, 1, two); }
    }
    /* two as one (a gap lost) */
    if (i + 1 < n && morse_of(call[i + 1])) {
      g_snprintf(buf, sizeof buf, "%s%s", code, morse_of(call[i + 1]));
      if ((one[0] = unmorse(buf))) { nb_add(out, call, i, 2, one); }
    }
  }
  g_hash_table_remove(out, call);
  return out;
}

static gboolean morse_near(GHashTable *cache, const char *a, const char *b) {
  if (g_hash_table_size(cache) > 8192) { g_hash_table_remove_all(cache); }
  const char *x[2] = { a, b }, *y[2] = { b, a };
  for (int k = 0; k < 2; k++) {
    GHashTable *nb = g_hash_table_lookup(cache, x[k]);
    if (!nb) {
      nb = morse_neighbours(x[k]);
      g_hash_table_insert(cache, g_strdup(x[k]), nb);
    }
    if (g_hash_table_contains(nb, y[k])) { return TRUE; }
  }
  return FALSE;
}

/* ---- the text (split_runs, tokens, slash_reads) --------------------------- */

/* _split_run_together: the whole of rest as keywords, an event tag and a
 * call, else NULL */
static GPtrArray *srt(const char *rest, const char *prev) {
  if (!*rest) { return toks_new(); }
  if (prev && is_call1(rest)) {
    GPtrArray *o = toks_new();
    g_ptr_array_add(o, g_strdup(rest));
    return o;
  }
  for (const char *const *pre = SRT_PRE; *pre; pre++) {
    if (g_str_has_prefix(rest, *pre)) {
      GPtrArray *tail = srt(rest + strlen(*pre), *pre);
      if (tail) {
        g_ptr_array_insert(tail, 0, g_strdup(*pre));
        return tail;
      }
    }
  }
  if (prev && in_set(prev, KEYWORDS)) {
    const gsize L = strlen(rest);
    for (int pass = 0; pass < 2; pass++) {
      for (gsize n = MIN((gsize)5, L); n >= 2; n--) {
        if (pass == 0 ? !g_str_has_prefix(rest + n, "DE") : n != L) { continue; }
        char *tag = g_strndup(rest, n);
        if (is_alpha(tag)) {
          GPtrArray *tail = srt(rest + n, tag);
          if (tail) {
            g_ptr_array_insert(tail, 0, tag);
            return tail;
          }
        }
        g_free(tag);
      }
    }
  }
  return NULL;
}

/* _de_rejoin: CQ POTADEW D9DWX → CQ POTA DE WD9DWX */
static GPtrArray *de_rejoin(const char *u, const char *prev, const char *nxt) {
  const gsize L = strlen(u);
  for (gsize k = 1; k <= 2; k++) {
    if (L < k) { continue; }
    char *head = g_strndup(u, L - k);
    const char *lead = u + L - k;
    char *joined = g_strconcat(lead, nxt, NULL);
    if (is_alpha(lead) && has_suffix(head, "DE") && is_call1(joined)) {
      GPtrArray *parts = srt(head, prev);
      if (parts && parts->len && strcmp(TK(parts, parts->len - 1), "DE") == 0 &&
          (parts->len > 1 || (prev && in_set(prev, KEYWORDS)))) {
        g_ptr_array_add(parts, joined);
        g_free(head);
        return parts;
      }
      if (parts) { g_ptr_array_unref(parts); }
    }
    g_free(joined);
    g_free(head);
  }
  return NULL;
}

/* split_runs(text, de_rejoin=True) */
static char *split_runs(const char *text) {
  GPtrArray *w = ws_split(text), *out = toks_new();
  for (guint i = 0; i < w->len;) {
    char *u = g_ascii_strup(TK(w, i), -1);
    const char *prev = NULL;
    char *lastu = out->len ? g_ascii_strup(TK(out, out->len - 1), -1) : NULL;
    if (lastu && in_set(lastu, KEYWORDS)) { prev = lastu; }
    if (i + 1 < w->len && !is_call1(u)) {
      char *nu = g_ascii_strup(TK(w, i + 1), -1);
      GPtrArray *j = de_rejoin(u, prev, nu);
      g_free(nu);
      if (j) {
        for (guint k = 0; k < j->len; k++) { g_ptr_array_add(out, g_strdup(TK(j, k))); }
        g_ptr_array_unref(j);
        g_free(u);
        g_free(lastu);
        i += 2;
        continue;
      }
    }
    GPtrArray *parts = is_call1(u) ? NULL : srt(u, prev);
    if (parts && parts->len > 1) {
      for (guint k = 0; k < parts->len; k++) { g_ptr_array_add(out, g_strdup(TK(parts, k))); }
    } else {
      g_ptr_array_add(out, g_strdup(TK(w, i)));
    }
    if (parts) { g_ptr_array_unref(parts); }
    g_free(u);
    g_free(lastu);
    i++;
  }
  g_ptr_array_add(out, NULL);
  char *s = g_strjoinv(" ", (char **)out->pdata);
  g_ptr_array_unref(out);
  g_ptr_array_unref(w);
  return s;
}

/* _split_merged: CQK1ABC → CQ K1ABC (CQ and a digit is a Portuguese call) */
static void split_merged(const char *tok, GPtrArray *out) {
  const char *rest = tok;
  while (*rest) {
    gboolean cut = FALSE;
    for (const char *const *pre = MERGED; *pre; pre++) {
      const gsize lp = strlen(*pre);
      const char *r = rest + lp;
      if (g_str_has_prefix(rest, *pre) && strlen(rest) > lp && !(strcmp(*pre, "CQ") == 0 && g_ascii_isdigit(*r)) &&
          ((g_ascii_isalnum(r[0]) && g_ascii_isdigit(r[1])) ||
           (g_ascii_isalnum(r[0]) && g_ascii_isalnum(r[1]) && g_ascii_isdigit(r[2])))) {
        g_ptr_array_add(out, g_strdup(*pre));
        rest = r;
        cut = TRUE;
        break;
      }
    }
    if (!cut) {
      g_ptr_array_add(out, g_strdup(rest));
      break;
    }
  }
}

/* tokens(text) */
static GPtrArray *tokens(const char *text) {
  char *u = g_ascii_strup(text, -1);
  GPtrArray *parts = split_re(u), *out = toks_new();
  for (guint i = 0; i < parts->len; i++) {
    char *t = strip_slash(TK(parts, i));
    if (*t) { split_merged(t, out); }
    g_free(t);
  }
  g_ptr_array_unref(parts);
  g_free(u);
  return out;
}

/* tokens(split_runs(text, de_rejoin=True)) */
static GPtrArray *rule_words(const char *text) {
  char *s = split_runs(text);
  GPtrArray *t = tokens(s);
  g_free(s);
  return t;
}

/* _slash_join */
static char *slash_join(const char *a, const char *b0) {
  if (is_call1(a) && !strchr(a, '/') && is_alnum(b0)) {
    if (in_set(b0, PROSIGNS)) { return NULL; }
    char *b = g_strdup(b0);
    const gsize lb = strlen(b);
    if (lb >= 2 && b[lb - 1] == 'K') { b[lb - 1] = '\0'; }
    char *r = NULL;
    if (g_regex_match(R_SUFFIX, b, 0, NULL)) {
      char *s = g_strdup_printf("%s/%s", a, b);
      if (is_call1(s)) { r = s; } else { g_free(s); }
    }
    g_free(b);
    return r;
  }
  if (is_call1(b0) && !strchr(b0, '/') && is_alnum(a) && strlen(a) <= 3 && has_digit(a)) {
    char *s = g_strdup_printf("%s/%s", a, b0);
    if (is_call1(s)) { return s; }
    g_free(s);
  }
  return NULL;
}

/* _rejoin_slashes */
static GPtrArray *rejoin_slashes(GPtrArray *parts) {
  GPtrArray *out = toks_new();
  for (guint i = 0; i < parts->len;) {
    const char *p = TK(parts, i);
    const char *nxt = i + 1 < parts->len ? TK(parts, i + 1) : "";
    char *j = NULL;
    if (strcmp(p, "/") == 0 && out->len && *nxt) {
      char *n = strip_slash(nxt);
      j = slash_join(TK(out, out->len - 1), n);
      g_free(n);
      if (j) {                                  /* CALL / 7 */
        g_free(out->pdata[out->len - 1]);
        out->pdata[out->len - 1] = j;
        i += 2;
        continue;
      }
    }
    if (p[0] == '/' && strlen(p) > 1 && out->len) {
      char *n = strip_slash(p);
      j = slash_join(TK(out, out->len - 1), n);
      g_free(n);
      if (j) {                                  /* CALL /P, TI5 /VA3RA */
        g_free(out->pdata[out->len - 1]);
        out->pdata[out->len - 1] = j;
        i += 1;
        continue;
      }
    }
    if (strlen(p) > 1 && p[strlen(p) - 1] == '/' && *nxt && nxt[0] != '/') {
      char *a = strip_slash(p);
      j = slash_join(a, nxt);
      g_free(a);
      if (j) {                                  /* CALL/ P */
        g_ptr_array_add(out, j);
        i += 2;
        continue;
      }
    }
    g_ptr_array_add(out, g_strdup(p));
    i++;
  }
  return out;
}

/* slash_reads: portable calls in the text, with how often (form → count) */
static GHashTable *slash_reads(const char *text) {
  char *u = g_ascii_strup(text, -1);
  GPtrArray *parts = split_re(u);
  GPtrArray *j = rejoin_slashes(parts);
  GHashTable *out = NULL;
  for (guint i = 0; i < j->len; i++) {
    char *t = strip_slash(TK(j, i));
    if (strchr(t, '/') && is_call1(t)) {
      if (!out) { out = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); }
      const guint n = GPOINTER_TO_UINT(g_hash_table_lookup(out, t));
      g_hash_table_replace(out, g_strdup(t), GUINT_TO_POINTER(n + 1));
    }
    g_free(t);
  }
  g_ptr_array_unref(j);
  g_ptr_array_unref(parts);
  g_free(u);
  return out;
}

/* ---- gate 7: ties (keyword_calls and its parts) -------------------------- */

static gboolean county(const char *t) {
  return is_alpha(t) && strlen(t) >= 3 && strlen(t) <= 5 && !in_set(t, STOP_WORDS) && !in_set(t, PROSIGNS) &&
         !in_set(t, KEYWORDS) && !in_set(t, NOT_COUNTY) && !only_of(t, "ETISH") &&
         strspn(t, (char[]){ t[0], 0 }) != strlen(t);
}

static gboolean one_sub_same_kind(const char *a, const char *b) {
  if (strlen(a) != strlen(b)) { return FALSE; }
  int n = 0;
  char x = 0, y = 0;
  for (gsize i = 0; a[i]; i++) {
    if (a[i] != b[i]) { n++; x = a[i]; y = b[i]; }
  }
  return n == 1 && (g_ascii_isalpha(x) != 0) == (g_ascii_isalpha(y) != 0);
}

static gboolean trigger_like(const char *t) {
  return in_set(t, TRIGGER_WORDS) || one_sub_same_kind(t, "CWT") || one_sub_same_kind(t, "TEST");
}

/* _qualifiers(toks) contains name */
static gboolean is_window_qualifier(GPtrArray *t, const char *name) {
  for (guint i = 0; i + 1 < t->len; i++) {
    const char *b = TK(t, i + 1);
    if (in_set(TK(t, i), KEYWORDS) && is_alpha(b) && strlen(b) >= 2 && strlen(b) <= 5 && !in_set(b, STOP_WORDS) &&
        strcmp(b, name) == 0) {
      return TRUE;
    }
  }
  return FALSE;
}

/* is_exchange(toks, j, qualifiers=True) */
static gboolean is_exchange(GPtrArray *t, guint j) {
  guint k = j + 1;
  while (k < t->len && (strcmp(TK(t, k), TK(t, j)) == 0 || strlen(TK(t, k)) <= 1 || strchr(TK(t, k), '?'))) { k++; }
  if (k + 1 >= t->len) { return FALSE; }
  const char *name = TK(t, k), *num = TK(t, k + 1);
  if (is_rst(name)) { return has_digit(num) || county(num); }
  if (is_window_qualifier(t, name) || in_set(num, STOP_WORDS)) { return FALSE; }
  return is_alpha(name) && strlen(name) >= 2 && strlen(name) <= 6 && !in_set(name, STOP_WORDS) &&
         !trigger_like(name) && (has_digit(num) || (is_alpha(num) && strlen(num) == 2));
}

/* _sender: the first callsign within LOOKAHEAD words after the keyword at i */
static int sender(GPtrArray *t, guint i) {
  guint seen = 0;
  for (guint j = i + 1; j < t->len; j++) {
    const char *s = TK(t, j);
    if (strlen(s) == 1 && strchr("ETIS?", s[0])) { continue; }
    if (is_call(s)) { return (int)j; }
    if (in_set(s, SIGNOFF)) { return -1; }
    if (++seen >= LOOKAHEAD) { return -1; }
  }
  return -1;
}

/* _keyword_before_de */
static const char *keyword_before_de(GPtrArray *t, guint i) {
  int start = (int)i - 1;
  if (start >= 0 && is_call(TK(t, start))) { start--; }
  for (int k = start; k > MAX((int)i - 1 - LOOKAHEAD, -1); k--) {
    if (is_call(TK(t, k))) { return NULL; }
    if (in_set(TK(t, k), KEYWORDS)) { return TK(t, k); }
  }
  return NULL;
}

typedef struct { guint j; const char *kw; gboolean other; } Tie;

static int tie_cmp(const void *a, const void *b) {
  const Tie *x = a, *y = b;
  if (x->j != y->j) { return x->j < y->j ? -1 : 1; }
  const int c = strcmp(x->kw, y->kw);
  if (c) { return c; }
  return (x->other > y->other) - (x->other < y->other);
}

/* keyword_calls(toks, KEYWORDS): GArray of Tie, by index */
static GArray *keyword_calls(GPtrArray *t) {
  const guint n = t->len;
  const char **kw = g_new0(const char *, n + 1);
  gboolean *other = g_new0(gboolean, n + 1);
  for (guint i = 0; i < n; i++) {
    const char *s = TK(t, i);
    if (in_set(s, KEYWORDS)) {
      const int j = sender(t, i);
      if (j >= 0 && !kw[j]) {
        kw[j] = s;
        other[j] = i >= 1 && strcmp(TK(t, i - 1), TK(t, j)) != 0 && is_call(TK(t, i - 1));
      }
    } else if (strcmp(s, "DE") == 0 && i + 1 < n && is_call(TK(t, i + 1))) {
      const char *k = keyword_before_de(t, i);
      if (k && !kw[i + 1]) { kw[i + 1] = k; other[i + 1] = FALSE; }
    } else if (strcmp(s, "TU") == 0 && i + 2 < n && is_call(TK(t, i + 1)) && strcmp(TK(t, i + 2), "TEST") == 0) {
      if (!kw[i + 1]) { kw[i + 1] = "TEST"; other[i + 1] = FALSE; }
    }
  }
  /* a repeat right after a tied read is tied too (over the ties found above) */
  GArray *snap = g_array_new(FALSE, FALSE, sizeof(guint));
  for (guint j = 0; j < n; j++) {
    if (kw[j]) { g_array_append_val(snap, j); }
  }
  for (guint s = 0; s < snap->len; s++) {
    const guint j = g_array_index(snap, guint, s);
    for (guint k = j + 1; k < n && strcmp(TK(t, k), TK(t, j)) == 0; k++) {
      if (!kw[k]) { kw[k] = kw[j]; other[k] = other[j]; }
    }
  }
  g_array_unref(snap);
  GArray *out = g_array_new(FALSE, FALSE, sizeof(Tie));
  for (guint j = 0; j < n; j++) {
    if (!kw[j]) { continue; }
    if (j + 1 < n && strcmp(TK(t, j + 1), "DE") == 0) { continue; }
    if (is_exchange(t, j)) { continue; }
    Tie e = { j, kw[j], other[j] };
    g_array_append_val(out, e);
  }
  g_free(kw);
  g_free(other);
  return out;
}

static void count_add(GHashTable *h, const char *k, int n) {
  const int v = GPOINTER_TO_INT(g_hash_table_lookup(h, k));
  g_hash_table_replace(h, g_strdup(k), GINT_TO_POINTER(v + n));
}

static int count_get(GHashTable *h, const char *k) { return h ? GPOINTER_TO_INT(g_hash_table_lookup(h, k)) : 0; }

static GHashTable *counter_new(void) { return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); }

/* runner_signs: each call's runner signs in one window's words */
static GHashTable *runner_signs(GPtrArray *w) {
  GHashTable *out = counter_new();
  GArray *ties = keyword_calls(w);
  for (guint i = 0; i < ties->len; i++) {
    const Tie *e = &g_array_index(ties, Tie, i);
    if (!e->other) { count_add(out, TK(w, e->j), 1); }
  }
  g_array_unref(ties);
  for (guint i = 0; i + 1 < w->len; i++) {
    const char *c = TK(w, i + 1);
    if (strcmp(TK(w, i), "TU") == 0 && is_call(c)) {
      gboolean rst = FALSE;
      for (guint k = i >= 4 ? i - 4 : 0; k < i; k++) { rst |= is_rst(TK(w, k)); }
      if (rst || (i + 2 < w->len && in_set(TK(w, i + 2), KEYWORDS))) { count_add(out, c, 1); }
    }
    if (is_call(TK(w, i)) && strcmp(TK(w, i + 1), "TEST") == 0) { count_add(out, TK(w, i), 1); }
  }
  return out;
}

/* signoffs: <report> … TU <call>, the call at the report's level */
static GHashTable *signoffs(GPtrArray *w, const double *db, guint ndb) {
  if (!db || ndb != w->len) { return NULL; }
  GHashTable *out = NULL;
  for (guint i = 0; i + 1 < w->len; i++) {
    const char *c = TK(w, i + 1);
    if (strcmp(TK(w, i), "TU") != 0 || !is_call(c)) { continue; }
    const guint b0 = i >= SIGNOFF_WORDS ? i - SIGNOFF_WORDS : 0;
    gboolean rst = FALSE;
    for (guint k = b0; k < i; k++) { rst |= is_rst(TK(w, k)); }
    if (!rst || isnan(db[i + 1])) { continue; }
    double best = INFINITY;
    for (guint k = b0; k <= i; k++) {
      if (!isnan(db[k])) { best = MIN(best, fabs(db[i + 1] - db[k])); }
    }
    if (!isfinite(best) || best > APART_DB) { continue; }
    if (!out) { out = counter_new(); }
    count_add(out, c, 1);
  }
  return out;
}

typedef struct { double gap, level; } Gap;

/* level_gaps: each call's distance from the runner's own words before it */
static GHashTable *level_gaps(GPtrArray *w, const double *db, guint ndb) {
  if (!db || ndb != w->len) { return NULL; }
  GHashTable *out = NULL;
  for (guint j = 0; j < w->len; j++) {
    if (isnan(db[j]) || !is_call(TK(w, j))) { continue; }
    const guint b0 = j >= APART_TOKENS ? j - APART_TOKENS : 0;
    gboolean kw = FALSE;
    for (guint k = b0; k < j; k++) { kw |= in_set(TK(w, k), KEYWORDS); }
    if (!kw) { continue; }
    double best = INFINITY;
    for (guint k = b0; k < j; k++) {
      if (apart_word(TK(w, k)) && !isnan(db[k])) { best = MIN(best, fabs(db[j] - db[k])); }
    }
    if (!isfinite(best)) { continue; }
    if (!out) { out = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_array_unref); }
    GArray *a = g_hash_table_lookup(out, TK(w, j));
    if (!a) {
      a = g_array_new(FALSE, FALSE, sizeof(Gap));
      g_hash_table_insert(out, g_strdup(TK(w, j)), a);
    }
    Gap g = { best, db[j] };
    g_array_append_val(a, g);
  }
  return out;
}

static double weak_allowance(double level) {
  return MIN(APART_WEAK_MAX, MAX(0.0, APART_WEAK_DB - level) * APART_WEAK_SLOPE);
}

/* best_reads: a call split by a gap (K1V UT) counted for the longer call */
static GHashTable *best_reads(GPtrArray *buf, GPtrArray *order) {
  GHashTable *n = counter_new();
  for (guint i = 0; i < buf->len; i++) {
    if (is_call(TK(buf, i))) {
      if (!g_hash_table_contains(n, TK(buf, i))) { g_ptr_array_add(order, g_strdup(TK(buf, i))); }
      count_add(n, TK(buf, i), 1);
    }
  }
  for (guint i = 0; i + 1 < buf->len; i++) {
    const char *a = TK(buf, i), *b = TK(buf, i + 1);
    if (count_get(n, a) && is_alpha(b) && strlen(b) <= 3 && !only_of(b, "ETISK")) {
      char *ab = g_strconcat(a, b, NULL);
      if (count_get(n, ab)) {
        count_add(n, a, -1);
        count_add(n, ab, 1);
      }
      g_free(ab);
    }
  }
  return n;
}

/* ---- gate 3: patt3ch.lst ------------------------------------------------- */

#define PAT_MAXLEN 16
static GMutex pat_lock;
static GPtrArray *pat_active[PAT_MAXLEN + 1], *pat_rare[PAT_MAXLEN + 1];
static guint pat_n;

gboolean skim_gated_load_patterns(const char *path, GError **error) {
  char *data = NULL;
  gsize len = 0;
  if (!g_file_get_contents(path, &data, &len, error)) { return FALSE; }
  GPtrArray *act[PAT_MAXLEN + 1], *rare[PAT_MAXLEN + 1];
  for (int i = 0; i <= PAT_MAXLEN; i++) {
    act[i] = g_ptr_array_new_with_free_func(g_free);
    rare[i] = g_ptr_array_new_with_free_func(g_free);
  }
  guint n = 0;
  char **lines = g_strsplit(data, "\n", -1);
  for (char **l = lines; *l; l++) {
    g_strchomp(*l);
    if (strlen(*l) < 2) { continue; }
    char *pat = g_strstrip(g_strdup(*l + 2));
    const gsize pl = strlen(pat);
    if (!pl || pl > PAT_MAXLEN) { g_free(pat); continue; }
    g_ptr_array_add((*l)[0] == '+' ? act[pl] : rare[pl], pat);
    n++;
  }
  g_strfreev(lines);
  g_free(data);
  if (n < 1000) {
    for (int i = 0; i <= PAT_MAXLEN; i++) { g_ptr_array_unref(act[i]); g_ptr_array_unref(rare[i]); }
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "%s: %u patterns, not a patt3ch.lst", path, n);
    return FALSE;
  }
  g_mutex_lock(&pat_lock);
  for (int i = 0; i <= PAT_MAXLEN; i++) {
    if (pat_active[i]) { g_ptr_array_unref(pat_active[i]); }
    if (pat_rare[i]) { g_ptr_array_unref(pat_rare[i]); }
    pat_active[i] = act[i];
    pat_rare[i] = rare[i];
  }
  pat_n = n;
  g_mutex_unlock(&pat_lock);
  return TRUE;
}

guint skim_gated_patterns(void) {
  g_mutex_lock(&pat_lock);
  const guint n = pat_n;
  g_mutex_unlock(&pat_lock);
  return n;
}

static gboolean pat_match(const char *pat, const char *call) {
  for (; *pat && *call; pat++, call++) {
    if (*pat == '@') { if (!g_ascii_isupper(*call)) { return FALSE; } }
    else if (*pat == '#') { if (!g_ascii_isdigit(*call)) { return FALSE; } }
    else if (*pat != *call) { return FALSE; }
  }
  return !*pat && !*call;
}

int skim_gated_shape(const char *call) {
  const gsize n = strlen(call);
  int r = -1;
  g_mutex_lock(&pat_lock);
  if (pat_n && n <= PAT_MAXLEN) {
    r = 0;
    for (guint i = 0; i < pat_active[n]->len && !r; i++) {
      if (pat_match(g_ptr_array_index(pat_active[n], i), call)) { r = 2; }
    }
    for (guint i = 0; i < pat_rare[n]->len && !r; i++) {
      if (pat_match(g_ptr_array_index(pat_rare[n], i), call)) { r = 1; }
    }
  }
  g_mutex_unlock(&pat_lock);
  /* without the list: MASTER.SCP's calls as "+", the rest unflagged */
  if (r < 0) { r = skim_callsign_dict_has(call) ? 2 : 1; }
  return r;
}

/* ---- the rule (GateSpotRule) --------------------------------------------- */

typedef struct {                     /* a window's own data, WINDOW_S long  */
  gint64 id;
  guint bin;
  double first;
  GHashTable *forms;                 /* form → count (slash_reads)          */
  GHashTable *apart;                 /* call → GArray Gap (level_gaps)      */
  GHashTable *signoff;               /* call → QSOs signed                  */
} Win;

typedef struct { gint64 id; char *text; } BinText;   /* gate S: a bin's text */

typedef struct { double t; gint64 win; GHashTable *calls; } Row;   /* calls: set, or counter */

typedef struct { double t; char call[24]; double khz, snr; gint64 win; } Read;

typedef struct { double t, f; } Last;

typedef struct {                     /* where a held call goes out from     */
  double t0, t1, hz, snr, wpm;
} Where;

typedef struct {
  double t;
  char call[24];
  double khz, snr;
  gint64 win;
  guint reads;
  Where at;
} Held;

typedef struct { guint bin; GPtrArray *words; } Pend;   /* SkimCallevWord*, the pass's */

struct _SkimGated {
  SkimCallevSpotFn fn;
  gpointer user;
  gboolean callers;
  SkimCallevRejectFn reject;
  gpointer reject_user;
  GHashTable *bins;                  /* bin → GQueue of BinText*            */
  GHashTable *wins;                  /* id → Win*                           */
  GHashTable *win_ids;               /* "bin:key" → id                      */
  gint64 next_win;
  GHashTable *heard, *nearq, *signs; /* 0.1 kHz → GQueue of Row*            */
  guint heard_feeds, signs_feeds;
  GArray *reads;                     /* Read: gate 9                        */
  GHashTable *last_spot, *last_heard;/* "CALL|MHz" → Last                   */
  GArray *held, *calls_heard;        /* Held                                */
  GHashTable *mcache;                /* morse_neighbours                    */
  double pruned;
  /* the pass being gathered */
  gint64 pass_key;                   /* G_MININT64: none yet                */
  GHashTable *pend;                  /* bin → Pend*                         */
  GPtrArray *recent;                 /* SkimCallevWord copies: dedup        */
  int last_gate;
};

static void bintext_free(gpointer p) {
  BinText *b = p;
  g_free(b->text);
  g_free(b);
}

static void bin_free(gpointer p) { g_queue_free_full(p, bintext_free); }

static void win_free(gpointer p) {
  Win *w = p;
  if (w->forms) { g_hash_table_unref(w->forms); }
  if (w->apart) { g_hash_table_unref(w->apart); }
  if (w->signoff) { g_hash_table_unref(w->signoff); }
  g_free(w);
}

static void row_free(gpointer p) {
  Row *r = p;
  if (r->calls) { g_hash_table_unref(r->calls); }
  g_free(r);
}

static void rowq_free(gpointer p) { g_queue_free_full(p, row_free); }

static void pend_free(gpointer p) {
  Pend *x = p;
  g_ptr_array_unref(x->words);
  g_free(x);
}

SkimGated *skim_gated_new(SkimCallevSpotFn fn, gpointer user) {
  regex_once();
  SkimGated *g = g_new0(SkimGated, 1);
  g->fn = fn;
  g->user = user;
  g->bins = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, bin_free);
  g->wins = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, win_free);
  g->win_ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  g->heard = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, rowq_free);
  g->nearq = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, rowq_free);
  g->signs = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, rowq_free);
  g->reads = g_array_new(FALSE, FALSE, sizeof(Read));
  g->last_spot = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  g->last_heard = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  g->held = g_array_new(FALSE, FALSE, sizeof(Held));
  g->calls_heard = g_array_new(FALSE, FALSE, sizeof(Held));
  g->mcache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_hash_table_unref);
  g->pass_key = G_MININT64;
  g->pend = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, pend_free);
  g->recent = g_ptr_array_new_with_free_func((GDestroyNotify)skim_callev_word_free);
  return g;
}

void skim_gated_free(SkimGated *g) {
  if (!g) { return; }
  g_hash_table_unref(g->bins);
  g_hash_table_unref(g->wins);
  g_hash_table_unref(g->win_ids);
  g_hash_table_unref(g->heard);
  g_hash_table_unref(g->nearq);
  g_hash_table_unref(g->signs);
  g_array_unref(g->reads);
  g_hash_table_unref(g->last_spot);
  g_hash_table_unref(g->last_heard);
  g_array_unref(g->held);
  g_array_unref(g->calls_heard);
  g_hash_table_unref(g->mcache);
  g_hash_table_unref(g->pend);
  g_ptr_array_unref(g->recent);
  g_free(g);
}

void skim_gated_set_callers(SkimGated *g, gboolean on) { g->callers = on; }

void skim_gated_set_reject(SkimGated *g, SkimCallevRejectFn fn, gpointer user) {
  g->reject = fn;
  g->reject_user = user;
}

static gint64 window_id(SkimGated *g, guint bin, gint64 key, double now) {
  char *k = g_strdup_printf("%u:%" G_GINT64_FORMAT, bin, key);
  gint64 *id = g_hash_table_lookup(g->win_ids, k);
  if (id) {
    g_free(k);
    return *id;
  }
  Win *w = g_new0(Win, 1);
  w->id = g->next_win++;
  w->bin = bin;
  w->first = now;
  g_hash_table_insert(g->wins, &w->id, w);
  id = g_new(gint64, 1);
  *id = w->id;
  g_hash_table_insert(g->win_ids, k, id);
  return w->id;
}

static Win *win_get(SkimGated *g, gint64 id) { return g_hash_table_lookup(g->wins, &id); }

/* the bin's queue of texts, oldest first */
static GQueue *bin_of(SkimGated *g, guint bin) {
  GQueue *q = g_hash_table_lookup(g->bins, GUINT_TO_POINTER(bin));
  if (!q) {
    q = g_queue_new();
    g_hash_table_insert(g->bins, GUINT_TO_POINTER(bin), q);
  }
  return q;
}

/* _trim: windows wholly older than the last BUFFER_CHARS before the newest */
static void trim(GQueue *q) {
  gsize size = 0;
  for (int i = (int)q->length - 2; i >= 0; i--) {
    if (size >= BUFFER_CHARS) {
      for (int k = 0; k <= i; k++) { bintext_free(g_queue_pop_head(q)); }
      return;
    }
    size += strlen(((BinText *)g_queue_peek_nth(q, (guint)i))->text) + 1;
  }
}

/* buffer(): the tokens of the bin's last BUFFER_CHARS characters, and each
 * token's window (wins, as _level_ties counts them) */
static GPtrArray *buffer(GQueue *q, GArray *wins) {
  GPtrArray *all = toks_new();
  GArray *aw = g_array_new(FALSE, FALSE, sizeof(gint64));
  for (GList *l = q->head; l; l = l->next) {
    BinText *b = l->data;
    GPtrArray *w = ws_split(b->text);
    for (guint i = 0; i < w->len; i++) {
      g_ptr_array_add(all, g_strdup(TK(w, i)));
      g_array_append_val(aw, b->id);
    }
    g_ptr_array_unref(w);
  }
  gsize size = 0;
  guint first = all->len;
  while (first > 0 && size + strlen(TK(all, first - 1)) + 1 <= BUFFER_CHARS) {
    size += strlen(TK(all, first - 1)) + 1;
    first--;
  }
  GPtrArray *out = toks_new();
  for (guint i = first; i < all->len; i++) {
    g_ptr_array_add(out, g_strdup(TK(all, i)));
    if (wins) { g_array_append_val(wins, g_array_index(aw, gint64, i)); }
  }
  g_ptr_array_unref(all);
  g_array_unref(aw);
  return out;
}

/* _level_ties */
static void level_ties(SkimGated *g, GPtrArray *buf, GArray *wins, GArray *tied) {
  if (!tied->len || wins->len != buf->len) { return; }
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, (GDestroyNotify)g_array_unref);
  for (guint t = 0; t < tied->len; t++) {
    const guint i = g_array_index(tied, Tie, t).j;
    const char *c = TK(buf, i);
    GArray *a = g_hash_table_lookup(seen, c);
    if (!a) {
      a = g_array_new(FALSE, FALSE, sizeof(Gap));
      g_hash_table_insert(seen, (gpointer)c, a);
    }
    Win *w = win_get(g, g_array_index(wins, gint64, i));
    GArray *ga = w && w->apart ? g_hash_table_lookup(w->apart, c) : NULL;
    if (ga) { g_array_append_vals(a, ga->data, ga->len); }
  }
  for (guint t = 0; t < tied->len;) {
    GArray *ds = g_hash_table_lookup(seen, TK(buf, g_array_index(tied, Tie, t).j));
    gboolean drop = ds && ds->len;
    for (guint k = 0; drop && k < ds->len; k++) {
      const Gap *x = &g_array_index(ds, Gap, k);
      drop = x->gap > APART_DB + weak_allowance(x->level);
    }
    if (drop) { g_array_remove_index(tied, t); } else { t++; }
  }
  g_hash_table_unref(seen);
}

/* _signoff_ties */
static void signoff_ties(SkimGated *g, GPtrArray *buf, GArray *wins, GArray *tied) {
  if (wins->len != buf->len) { return; }
  GHashTable *count = counter_new(), *done = g_hash_table_new(g_int64_hash, g_int64_equal);
  for (guint i = 0; i < wins->len; i++) {
    gint64 *id = &g_array_index(wins, gint64, i);
    if (g_hash_table_contains(done, id)) { continue; }
    g_hash_table_add(done, id);
    Win *w = win_get(g, *id);
    if (!w || !w->signoff) { continue; }
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, w->signoff);
    while (g_hash_table_iter_next(&it, &k, &v)) { count_add(count, k, GPOINTER_TO_INT(v)); }
  }
  if (g_hash_table_size(count)) {
    GHashTable *have = g_hash_table_new(g_str_hash, g_str_equal);
    for (guint t = 0; t < tied->len; t++) { g_hash_table_add(have, (gpointer)TK(buf, g_array_index(tied, Tie, t).j)); }
    gboolean added = FALSE;
    for (guint i = 1; i < buf->len; i++) {
      if (strcmp(TK(buf, i - 1), "TU") == 0 && !g_hash_table_contains(have, TK(buf, i)) &&
          count_get(count, TK(buf, i)) >= SIGNOFF_MIN) {
        Tie e = { i, "TU", FALSE };
        g_array_append_val(tied, e);
        added = TRUE;
      }
    }
    if (added) { g_array_sort(tied, tie_cmp); }
    g_hash_table_unref(have);
  }
  g_hash_table_unref(count);
  g_hash_table_unref(done);
}

static gboolean known_beacon(const char *call, double f) {
  if (!in_set(call, NCDXF)) { return FALSE; }
  for (guint i = 0; i < G_N_ELEMENTS(NCDXF_KHZ); i++) {
    if (fabs(f - NCDXF_KHZ[i]) <= BEACON_KHZ) { return TRUE; }
  }
  return FALSE;
}

static gboolean is_beacon(const char *call, double f) { return has_suffix(call, "/B") || known_beacon(call, f); }

/* _read_as_b: KI6MTV /B read so in SLASH_MIN windows of the bin */
static gboolean read_as_b(SkimGated *g, const char *call, gint64 window) {
  if (strchr(call, '/')) { return FALSE; }
  Win *w = win_get(g, window);
  if (!w) { return FALSE; }
  char *form = g_strconcat(call, "/B", NULL);
  guint n = 0;
  for (GList *l = bin_of(g, w->bin)->head; l; l = l->next) {
    Win *x = win_get(g, ((BinText *)l->data)->id);
    if (x && x->forms && g_hash_table_contains(x->forms, form)) { n++; }
  }
  g_free(form);
  return n >= SLASH_MIN;
}

/* _slash_form: the portable form read in SLASH_MIN windows or more */
static char *slash_form(SkimGated *g, const char *call, gint64 window) {
  if (strchr(call, '/')) { return g_strdup(call); }
  Win *w = win_get(g, window);
  if (!w) { return g_strdup(call); }
  GPtrArray *forms = toks_new();
  GArray *nw = g_array_new(FALSE, TRUE, sizeof(guint)), *nr = g_array_new(FALSE, TRUE, sizeof(guint));
  for (GList *l = bin_of(g, w->bin)->head; l; l = l->next) {
    Win *x = win_get(g, ((BinText *)l->data)->id);
    if (!x || !x->forms) { continue; }
    /* the window's forms in a fixed order (the hash table's is not) */
    GList *keys = g_list_sort(g_hash_table_get_keys(x->forms), (GCompareFunc)strcmp);
    for (GList *k = keys; k; k = k->next) {
      char **parts = g_strsplit(k->data, "/", -1);
      const gboolean has = g_strv_contains((const char *const *)parts, call);
      g_strfreev(parts);
      if (!has) { continue; }
      guint i = 0;
      while (i < forms->len && strcmp(TK(forms, i), k->data) != 0) { i++; }
      if (i == forms->len) {
        g_ptr_array_add(forms, g_strdup(k->data));
        const guint z = 0;
        g_array_append_val(nw, z);
        g_array_append_val(nr, z);
      }
      g_array_index(nw, guint, i)++;
      g_array_index(nr, guint, i) += GPOINTER_TO_UINT(g_hash_table_lookup(x->forms, k->data));
    }
    g_list_free(keys);
  }
  int best = -1;
  for (guint i = 0; i < forms->len; i++) {
    if (best < 0 || g_array_index(nw, guint, i) > g_array_index(nw, guint, best) ||
        (g_array_index(nw, guint, i) == g_array_index(nw, guint, best) &&
         g_array_index(nr, guint, i) > g_array_index(nr, guint, best))) {
      best = (int)i;
    }
  }
  char *out = best >= 0 && g_array_index(nw, guint, best) >= SLASH_MIN ? g_strdup(TK(forms, best)) : g_strdup(call);
  g_ptr_array_unref(forms);
  g_array_unref(nw);
  g_array_unref(nr);
  return out;
}

static char *last_key(const char *call, double f) {
  return g_strdup_printf("%s|%d", call, (int)floor(f / 1000.0));
}

/* gate 10, _spotted */
static gboolean spotted(SkimGated *g, const char *call, const char *out, double f, double now) {
  const char *cs[2] = { call, out };
  for (int i = 0; i < 2; i++) {
    char *k = last_key(cs[i], f);
    const Last *l = g_hash_table_lookup(g->last_spot, k);
    g_free(k);
    if (l && now - l->t < RESPOT_S && fabs(f - l->f) < MOVE_KHZ) { return TRUE; }
  }
  return FALSE;
}

/* gate 9, _stronger */
static gboolean stronger(SkimGated *g, const char *call, double f, double snr) {
  if (isnan(snr)) { return FALSE; }
  for (guint i = 0; i < g->reads->len; i++) {
    const Read *r = &g_array_index(g->reads, Read, i);
    if (strcmp(r->call, call) == 0 && fabs(r->khz - f) > MOVE_KHZ && fabs(r->khz - f) < SAME_BAND_KHZ &&
        r->snr > snr - STRONGER_DB) {
      return TRUE;
    }
  }
  return FALSE;
}

static GQueue *rowq(GHashTable *h, int k) {
  GQueue *q = g_hash_table_lookup(h, GINT_TO_POINTER(k));
  if (!q) {
    q = g_queue_new();
    g_hash_table_insert(h, GINT_TO_POINTER(k), q);
  }
  return q;
}

static void rowq_expire(GQueue *q, double now, double keep) {
  while (q->length && now - ((Row *)g_queue_peek_head(q))->t > keep) { row_free(g_queue_pop_head(q)); }
}

static void rowq_sweep(GHashTable *h, double now, double keep) {
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, h);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    GQueue *q = v;
    if (!q->length || now - ((Row *)g_queue_peek_tail(q))->t > keep) { g_hash_table_iter_remove(&it); }
  }
}

/* (call → set of windows) within span of k0, newer than keep */
static GHashTable *seen_windows(GHashTable *rows, int k0, int span, double now, double keep, GPtrArray *order) {
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_hash_table_unref);
  for (int k = k0 - span; k <= k0 + span; k++) {
    GQueue *q = g_hash_table_lookup(rows, GINT_TO_POINTER(k));
    for (GList *l = q ? q->head : NULL; l; l = l->next) {
      Row *r = l->data;
      if (now - r->t > keep) { continue; }
      GList *cs = g_list_sort(g_hash_table_get_keys(r->calls), (GCompareFunc)strcmp);
      for (GList *c = cs; c; c = c->next) {
        GHashTable *ws = g_hash_table_lookup(seen, c->data);
        if (!ws) {
          ws = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
          g_hash_table_insert(seen, g_strdup(c->data), ws);
          if (order) { g_ptr_array_add(order, g_strdup(c->data)); }
        }
        gint64 *w = g_new(gint64, 1);
        *w = r->win;
        g_hash_table_add(ws, w);
      }
      g_list_free(cs);
    }
  }
  return seen;
}

static gboolean subset_of(GHashTable *a, GHashTable *b) {
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, a);
  while (g_hash_table_iter_next(&it, &k, NULL)) {
    if (!g_hash_table_contains(b, k)) { return FALSE; }
  }
  return TRUE;
}

/* gate 4, _fuller_read (+ clip_windows) */
static char *fuller_read(SkimGated *g, const char *call, double f, double now) {
  GPtrArray *order = toks_new();
  GHashTable *seen = seen_windows(g->heard, (int)lround(f * 10), (int)lround(BUSTED_KHZ * 10), now, BUSTED_S, order);
  GHashTable *mw = g_hash_table_lookup(seen, call);
  const guint mine = mw ? g_hash_table_size(mw) : 0;
  char *why = NULL;
  for (guint i = 0; i < order->len && !why; i++) {
    const char *o = TK(order, i);
    const guint n = g_hash_table_size(g_hash_table_lookup(seen, o));
    if (strcmp(o, call) && !strchr(o, '/') && n > mine && n >= BUSTED_MIN_WINDOWS && fuller_copy(call, o)) {
      why = g_strdup_printf("a busted copy of %s (%u windows, this %u)", o, n, mine);
    }
  }
  for (guint i = 0; i < order->len && !why && mine; i++) {
    const char *o = TK(order, i);
    if (!strchr(o, '/') && clip_of(call, o) && subset_of(mw, g_hash_table_lookup(seen, o))) {
      why = g_strdup_printf("a cut-off copy of %s, read whole in the same windows (%u)", o, mine);
    }
  }
  g_hash_table_unref(seen);
  g_ptr_array_unref(order);
  return why;
}

/* gate 4, _morse_rival */
static char *morse_rival(SkimGated *g, const char *call, double f, double now) {
  GPtrArray *order = toks_new();
  GHashTable *seen = seen_windows(g->nearq, (int)lround(f * 10), (int)lround(NEAR_KHZ * 10), now, NEAR_S, order);
  GHashTable *mw = g_hash_table_lookup(seen, call);
  const guint mine = mw ? g_hash_table_size(mw) : 0;
  const char *best = NULL;
  guint bn = 0;
  for (guint i = 0; i < order->len; i++) {
    const char *c = TK(order, i);
    if (strcmp(c, call) == 0 || strchr(c, '/') || !morse_near(g->mcache, call, c)) { continue; }
    const guint n = g_hash_table_size(g_hash_table_lookup(seen, c));
    if (n > mine && (!best || n > bn)) { best = c; bn = n; }
  }
  char *r = best ? g_strdup(best) : NULL;
  g_hash_table_unref(seen);
  g_ptr_array_unref(order);
  return r;
}

/* gate 13, _owned */
static void tally(GHashTable *signs, const int *ks, int nk, double now, GHashTable *out) {
  for (int i = 0; i < nk; i++) {
    GQueue *q = g_hash_table_lookup(signs, GINT_TO_POINTER(ks[i]));
    for (GList *l = q ? q->head : NULL; l; l = l->next) {
      Row *r = l->data;
      if (now - r->t > OWNER_S) { continue; }
      GHashTableIter it;
      gpointer k, v;
      g_hash_table_iter_init(&it, r->calls);
      while (g_hash_table_iter_next(&it, &k, &v)) {
        char *b = base_of(k);
        count_add(out, b, GPOINTER_TO_INT(v));
        g_free(b);
      }
    }
  }
}

static GList *sorted_keys(GHashTable *h) { return g_list_sort(g_hash_table_get_keys(h), (GCompareFunc)strcmp); }

static char *owned(SkimGated *g, const char *call0, double f, double now) {
  const int k0 = (int)lround(f * 10);
  char *call = base_of(call0);
  GHashTable *here = counter_new(), *wide = counter_new();
  const int kh[1] = { k0 }, kw[3] = { k0 - 1, k0, k0 + 1 };
  tally(g->signs, kh, 1, now, here);
  tally(g->signs, kw, 3, now, wide);
  GHashTable *same = g_hash_table_new(g_str_hash, g_str_equal);
  GHashTable *hw[2] = { wide, here };
  for (int s = 0; s < 2; s++) {
    GHashTableIter it;
    gpointer k;
    g_hash_table_iter_init(&it, hw[s]);
    while (g_hash_table_iter_next(&it, &k, NULL)) {
      if (near_copy(k, call)) { g_hash_table_add(same, k); }
    }
  }
  int mine = 0;
  {
    GHashTableIter it;
    gpointer k;
    g_hash_table_iter_init(&it, same);
    while (g_hash_table_iter_next(&it, &k, NULL)) { mine += count_get(wide, k); }
  }
  const int mine_exact = count_get(wide, call);
  char *why = NULL;
  int bv = 0;
  const char *bc = "";
  GList *sk = sorted_keys(same);
  for (GList *l = sk; l; l = l->next) {
    const char *c = l->data;
    if (strcmp(c, call) == 0 || g_str_has_prefix(call, c) || has_suffix(call, c)) { continue; }
    const int v = count_get(wide, c);
    if (v > bv || (v == bv && strcmp(c, bc) > 0)) { bv = v; bc = c; }
  }
  g_list_free(sk);
  if (bv >= OWNER_MIN && bv >= OWNER_RATIO * MAX(mine_exact, 1)) {
    why = g_strdup_printf("a copy of %s, the call signing on this frequency (%d signs, this %d)", bc, bv, mine_exact);
  }
  if (!why) {
    GHashTable *last = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    GQueue *q = g_hash_table_lookup(g->signs, GINT_TO_POINTER(k0));
    for (GList *l = q ? q->head : NULL; l; l = l->next) {
      Row *r = l->data;
      if (now - r->t > OWNER_S) { continue; }
      GHashTableIter it;
      gpointer k;
      g_hash_table_iter_init(&it, r->calls);
      while (g_hash_table_iter_next(&it, &k, NULL)) {
        char *b = base_of(k);
        double *u = g_hash_table_lookup(last, b);
        if (!u) {
          u = g_new(double, 1);
          *u = 0.0;
          g_hash_table_insert(last, g_strdup(b), u);
        }
        *u = MAX(*u, r->t);
        g_free(b);
      }
    }
    int ov = 0;
    const char *oc = "";
    GList *hk = sorted_keys(here);
    for (GList *l = hk; l; l = l->next) {
      const char *c = l->data;
      if (g_hash_table_contains(same, c)) { continue; }
      double latest = 0.0;
      int sum = 0;
      for (GList *m = hk; m; m = m->next) {
        const char *x = m->data;
        if (g_hash_table_contains(same, x) || !near_copy(x, c)) { continue; }
        const double *u = g_hash_table_lookup(last, x);
        latest = MAX(latest, u ? *u : 0.0);
        sum += count_get(here, x);
      }
      if (now - latest <= OWNER_NOW && (sum > ov || (sum == ov && strcmp(c, oc) > 0))) { ov = sum; oc = c; }
    }
    g_list_free(hk);
    if (ov >= OWNER_MIN && ov >= OWNER_RATIO * MAX(mine, 1)) {
      why = g_strdup_printf("%s runs this frequency (%d signs in %d s, this %d)", oc, ov, (int)OWNER_S, mine);
    }
    g_hash_table_unref(last);
  }
  g_hash_table_unref(same);
  g_hash_table_unref(here);
  g_hash_table_unref(wide);
  g_free(call);
  return why;
}

/* _decide: a gate's verdict (0 = spotted), reported where it holds a call */
static gboolean decide(SkimGated *g, double f, const char *call, int gate, const char *why) {
  g->last_gate = gate;
  if (gate && g->reject && gate != 1 && gate != 10) {
    char r[8];
    g_snprintf(r, sizeof r, "gate%d", gate);
    g->reject(call, r, 0, 0, f * 1000.0, g->reject_user);
  }
  if (gate && g_getenv("SKIM_CALLEV_WHY")) { g_printerr("gated %s %.1f: gate %d false: %s\n", call, f, gate, why ? why : ""); }
  return gate == 0;
}

static guint buf_count(GPtrArray *buf, const char *call) {
  guint n = 0;
  for (guint i = 0; i < buf->len; i++) { n += strcmp(TK(buf, i), call) == 0; }
  return n;
}

static gboolean buf_has(GPtrArray *buf, const char *w) { return buf_count(buf, w) > 0; }

/* _check: every gate in order; *n_reads = gate 3's count */
static gboolean check(SkimGated *g, const char *call, GPtrArray *buf, GArray *tied, double f, double now, double snr,
                      gint64 window, guint *n_reads) {
  const gboolean slash = strchr(call, '/') != NULL;
  const gboolean asb = read_as_b(g, call, window);
  if (!slash && !is_beacon(call, f) && !asb) {
    char *rival = morse_rival(g, call, f, now);
    if (rival) {
      char *why = g_strdup_printf("one Morse error from %s, read more", rival);
      decide(g, f, call, 4, why);
      g_free(why);
      g_free(rival);
      return FALSE;
    }
    char *fuller = fuller_read(g, call, f, now);
    if (fuller) {
      decide(g, f, call, 4, fuller);
      g_free(fuller);
      return FALSE;
    }
  }
  char *b = base_of(call);
  if (!g_regex_match(R_STRUCT, b, 0, NULL)) {
    g_free(b);
    return decide(g, f, call, 1, "not a callsign structure");
  }
  const gboolean beacon = is_beacon(call, f) || asb;
  const gboolean known = known_beacon(call, f);
  const int kind = skim_gated_shape(b);
  const guint need = known ? 1 : kind == 2 ? 2 : kind == 1 ? 3 : 5;
  const guint n = buf_count(buf, call);
  *n_reads = n;
  if (n < need) {
    char *why = g_strdup_printf("%u of %u reads (%s pattern, normal)", n, need, kind == 2 ? "active" : kind ? "rare" : "no");
    decide(g, f, call, 3, why);
    g_free(why);
    g_free(b);
    return FALSE;
  }
  if (!beacon) {
    GPtrArray *order = toks_new();
    GHashTable *counts = best_reads(buf, order);
    const char *longer = NULL;
    for (guint i = 0; i < order->len && !longer; i++) {
      if (count_get(counts, TK(order, i)) > 0 && clip_of(call, TK(order, i))) { longer = TK(order, i); }
    }
    if (longer) {
      char *why = g_strdup_printf("a cut-off copy of %s", longer);
      decide(g, f, call, 4, why);
      g_free(why);
      g_hash_table_unref(counts);
      g_ptr_array_unref(order);
      g_free(b);
      return FALSE;
    }
    const int mine = count_get(counts, call);
    const gboolean fuzzy = buf_has(buf, "TEST");
    int rv = 0;
    const char *rc = "";
    for (guint i = 0; i < order->len; i++) {
      const char *t = TK(order, i);
      const int c = count_get(counts, t);
      char *bt = base_of(t);
      const gboolean skip = strcmp(bt, b) == 0 || clip_of(t, call);
      g_free(bt);
      if (skip) { continue; }
      int v = c;
      if (fuzzy && c > 0) {                    /* rival_reads */
        v = c;
        for (guint k = 0; k < order->len; k++) {
          const char *u = TK(order, k);
          const int cu = count_get(counts, u);
          if (cu > 0 && strcmp(u, call) && lev1(u, t) && !lev1(u, call)) { v += cu; }
        }
      }
      if (v > rv || (v == rv && strcmp(t, rc) > 0)) { rv = v; rc = t; }
    }
    g_hash_table_unref(counts);
    g_ptr_array_unref(order);
    if (rv >= mine) {
      char *why = g_strdup_printf("%s read %dx, this %dx", rc, rv, mine);
      decide(g, f, call, 4, why);
      g_free(why);
      g_free(b);
      return FALSE;
    }
  }
  g_free(b);
  const char *kw = NULL;
  if (!beacon) {
    gboolean any = FALSE;
    for (guint i = 0; i < tied->len; i++) {
      const Tie *e = &g_array_index(tied, Tie, i);
      if (strcmp(TK(buf, e->j), call) != 0) { continue; }
      any = TRUE;
      if (!e->other && !kw) { kw = e->kw; }
    }
    if (!kw && any) { return decide(g, f, call, 8, "the keyword follows another call"); }
    if (!kw && !buf_has(buf, "CQ") && !buf_has(buf, "TEST")) { return decide(g, f, call, 5, "no keyword"); }
    if (!kw) { return decide(g, f, call, 7, "call not with the keyword"); }
  }
  if (stronger(g, call, f, snr)) { return decide(g, f, call, 9, "stronger copy elsewhere"); }
  char *out = slash_form(g, call, window);
  const gboolean sp = spotted(g, call, out, f, now);
  g_free(out);
  if (sp) { return decide(g, f, call, 10, "spotted in the last 10 min"); }
  if (!beacon && !slash) {
    char *own = owned(g, call, f, now);
    if (own) {
      decide(g, f, call, 13, own);
      g_free(own);
      return FALSE;
    }
  }
  return decide(g, f, call, 0, NULL);
}

static void expire(SkimGated *g, double now) {
  guint drop = 0;
  while (drop < g->reads->len && now - g_array_index(g->reads, Read, drop).t > STRONGER_S) { drop++; }
  if (drop) { g_array_remove_range(g->reads, 0, drop); }
  if (now - g->pruned < PRUNE_S) { return; }
  g->pruned = now;
  GHashTable *ls[2] = { g->last_spot, g->last_heard };
  for (int i = 0; i < 2; i++) {
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, ls[i]);
    while (g_hash_table_iter_next(&it, &k, &v)) {
      if (now - ((Last *)v)->t >= RESPOT_S) { g_hash_table_iter_remove(&it); }
    }
  }
  rowq_sweep(g->nearq, now, NEAR_S);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, g->win_ids);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    Win *w = win_get(g, *(gint64 *)v);
    if (!w || now - w->first > WINDOW_S) {
      if (w) { g_hash_table_remove(g->wins, &w->id); }
      g_hash_table_iter_remove(&it);
    }
  }
}

/* feed(): one window's text of a bin. at: where its calls go out from */
typedef struct { char *call; Where at; } CallAt;

static void feed_window(SkimGated *g, guint bin, gint64 key, double khz, const char *raw, const double *db,
                        guint ndb, double now, double snr, const CallAt *ats, guint nats) {
  const gint64 window = window_id(g, bin, key, now);
  const int k = (int)lround(khz * 10);
  GPtrArray *words = rule_words(raw);
  /* gate 4's busted copies: every window's calls by 0.1 kHz */
  {
    GQueue *q = rowq(g->heard, k);
    Row *r = g_new0(Row, 1);
    r->t = now;
    r->win = window;
    r->calls = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (guint i = 0; i < words->len; i++) {
      if (is_call(TK(words, i))) { g_hash_table_add(r->calls, g_strdup(TK(words, i))); }
    }
    g_queue_push_tail(q, r);
    rowq_expire(q, now, BUSTED_S);
    if (++g->heard_feeds % 1000 == 0) { rowq_sweep(g->heard, now, BUSTED_S); }
  }
  /* gate 4's one-Morse-error rivals */
  {
    GQueue *q = rowq(g->nearq, k);
    GHashTable *calls = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (guint i = 0; i < words->len; i++) {
      if (is_call(TK(words, i))) { g_hash_table_add(calls, g_strdup(TK(words, i))); }
    }
    Row *last = q->length ? g_queue_peek_tail(q) : NULL;
    if (last && last->win == window) {
      GHashTableIter it;
      gpointer c;
      g_hash_table_iter_init(&it, calls);
      while (g_hash_table_iter_next(&it, &c, NULL)) { g_hash_table_add(last->calls, g_strdup(c)); }
      g_hash_table_unref(calls);
    } else if (g_hash_table_size(calls)) {
      Row *r = g_new0(Row, 1);
      r->t = now;
      r->win = window;
      r->calls = calls;
      g_queue_push_tail(q, r);
    } else {
      g_hash_table_unref(calls);
    }
    rowq_expire(q, now, NEAR_S);
  }
  /* gate 13: the window's runner signs */
  {
    GQueue *q = rowq(g->signs, k);
    gboolean have = FALSE;
    for (GList *l = q->head; l; l = l->next) { have |= ((Row *)l->data)->win == window; }
    if (!have) {
      Row *r = g_new0(Row, 1);
      r->t = now;
      r->win = window;
      r->calls = runner_signs(words);
      g_queue_push_tail(q, r);
    }
    rowq_expire(q, now, OWNER_S);
    if (++g->signs_feeds % 1000 == 0) { rowq_sweep(g->signs, now, OWNER_S); }
  }
  expire(g, now);
  Win *w = win_get(g, window);
  if (w->forms) { g_hash_table_unref(w->forms); }
  w->forms = slash_reads(raw);
  GPtrArray *rw = ws_split(raw);
  if (w->apart) { g_hash_table_unref(w->apart); }
  w->apart = level_gaps(rw, db, ndb);
  if (w->signoff) { g_hash_table_unref(w->signoff); }
  w->signoff = signoffs(rw, db, ndb);
  g_ptr_array_unref(rw);
  /* the text the buffer keeps; an NCDXF frequency's words read as its beacons */
  gboolean ncdxf = FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(NCDXF_KHZ); i++) { ncdxf |= fabs(khz - NCDXF_KHZ[i]) <= BEACON_KHZ; }
  if (ncdxf) {
    for (guint i = 0; i < words->len; i++) {
      const char *t = TK(words, i);
      if (in_set(t, NCDXF) || strlen(t) < BEACON_MIN_CHARS) { continue; }
      const char *hit = NULL;
      guint nh = 0;
      for (const char *const *c = NCDXF; *c; c++) {
        if (lev1(t, *c)) { hit = *c; nh++; }
      }
      if (nh == 1) {
        g_free(words->pdata[i]);
        words->pdata[i] = g_strdup(hit);
      }
    }
  }
  g_ptr_array_add(words, NULL);
  char *text = g_strjoinv(" ", (char **)words->pdata);
  g_ptr_array_set_size(words, words->len - 1);
  GQueue *q = bin_of(g, bin);
  for (GList *l = q->head; l; l = l->next) {            /* texts.pop(window) */
    if (((BinText *)l->data)->id == window) {
      bintext_free(l->data);
      g_queue_delete_link(q, l);
      break;
    }
  }
  BinText *bt = g_new0(BinText, 1);
  bt->id = window;
  bt->text = text;
  g_queue_push_tail(q, bt);
  trim(q);
  GArray *wins = g_array_new(FALSE, FALSE, sizeof(gint64));
  GPtrArray *buf = buffer(q, wins);
  GArray *tied = keyword_calls(buf);
  level_ties(g, buf, wins, tied);
  signoff_ties(g, buf, wins, tied);
  GHashTable *done = g_hash_table_new(g_str_hash, g_str_equal);
  for (guint i = 0; i < words->len; i++) {
    const char *call = TK(words, i);
    if (!is_call(call) || g_hash_table_contains(done, call)) { continue; }
    g_hash_table_add(done, (gpointer)call);
    if (!isnan(snr)) {
      Read r = { .t = now, .khz = khz, .snr = snr, .win = window };
      g_strlcpy(r.call, call, sizeof r.call);
      g_array_append_val(g->reads, r);
    }
    guint nr = 0;
    Held h = { .t = now, .khz = khz, .snr = snr, .win = window };
    g_strlcpy(h.call, call, sizeof h.call);
    h.at = nats ? ats[0].at : (Where){ NAN, NAN, khz * 1000.0, snr, NAN };   /* [0]: the window's last word */
    for (guint a = 0; a < nats; a++) {
      if (strcmp(ats[a].call, call) == 0) { h.at = ats[a].at; }
    }
    if (check(g, call, buf, tied, khz, now, snr, window, &nr)) {
      h.reads = nr;
      g_array_append_val(g->held, h);
    } else if (g->callers && (g->last_gate == 5 || g->last_gate == 7 || g->last_gate == 8)) {
      h.reads = nr;
      g_array_append_val(g->calls_heard, h);
    }
  }
  g_hash_table_unref(done);
  g_array_unref(tied);
  g_ptr_array_unref(buf);
  g_array_unref(wins);
  g_ptr_array_unref(words);
}

static void dump_spot(const char *call, double khz, double now, gboolean caller);

static void emit(SkimGated *g, const Held *h, const char *out, double now, gboolean caller) {
  dump_spot(out, h->khz, now, caller);
  SkimCallevSpot s;
  memset(&s, 0, sizeof s);
  s.t = now;
  s.t0 = h->at.t0;
  s.t1 = h->at.t1;
  s.hz = h->at.hz;
  g_strlcpy(s.call, out, sizeof s.call);
  s.snr_db = h->at.snr;
  s.wpm = h->at.wpm;
  s.p = s.pcal = NAN;
  s.reads = h->reads;
  s.caller = caller;
  g->fn(&s, g->user);
}

void skim_gated_end_pass(SkimGated *g, double now) {
  (void)now;
  GArray *held = g->held;
  g->held = g_array_new(FALSE, FALSE, sizeof(Held));
  for (guint i = 0; i < held->len; i++) {
    const Held *h = &g_array_index(held, Held, i);
    if (stronger(g, h->call, h->khz, h->snr)) {
      decide(g, h->khz, h->call, 9, "stronger copy elsewhere");
      continue;
    }
    char *out = slash_form(g, h->call, h->win);
    if (spotted(g, h->call, out, h->khz, h->t)) {
      g_free(out);
      continue;
    }
    const char *cs[2] = { h->call, out };
    for (int k = 0; k < 2; k++) {
      Last *l = g_new(Last, 1);
      l->t = h->t;
      l->f = h->khz;
      g_hash_table_replace(g->last_spot, last_key(cs[k], h->khz), l);
    }
    emit(g, h, out, h->t, FALSE);
    g_free(out);
  }
  g_array_unref(held);
  /* calls heard, not calling (end_heard): the page's "not calling CQ" */
  GArray *heard = g->calls_heard;
  g->calls_heard = g_array_new(FALSE, FALSE, sizeof(Held));
  for (guint i = 0; i < heard->len; i++) {
    const Held *h = &g_array_index(heard, Held, i);
    char *key = last_key(h->call, h->khz);
    gboolean recent = FALSE;
    GHashTable *ls[2] = { g->last_spot, g->last_heard };
    for (int k = 0; k < 2; k++) {
      const Last *l = g_hash_table_lookup(ls[k], key);
      recent |= l && h->t - l->t < RESPOT_S && fabs(h->khz - l->f) < MOVE_KHZ;
    }
    if (recent || stronger(g, h->call, h->khz, h->snr)) {
      g_free(key);
      continue;
    }
    Last *l = g_new(Last, 1);
    l->t = h->t;
    l->f = h->khz;
    g_hash_table_replace(g->last_heard, key, l);
    char *out = slash_form(g, h->call, h->win);
    emit(g, h, out, h->t, TRUE);
    g_free(out);
  }
  g_array_unref(heard);
}

void skim_gated_feed_text(SkimGated *g, guint bin, gint64 window_key, double khz, const char *text,
                          const double *word_snr, guint n_snr, double now) {
  double snr = NAN;
  if (word_snr && n_snr) {
    double *v = g_new(double, n_snr);
    guint m = 0;
    for (guint i = 0; i < n_snr; i++) {
      if (!isnan(word_snr[i])) { v[m++] = word_snr[i]; }
    }
    if (m) {
      for (guint i = 1; i < m; i++) {           /* the median */
        for (guint j = i; j > 0 && v[j - 1] > v[j]; j--) { const double t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
      }
      snr = m % 2 ? v[m / 2] : 0.5 * (v[m / 2 - 1] + v[m / 2]);
    }
    g_free(v);
  }
  feed_window(g, bin, window_key, khz, text, word_snr, n_snr, now, snr, NULL, 0);
}

/* ---- v4's words into passes ------------------------------------------------ */

static double word_hz(const SkimCallevWord *w) { return isfinite(w->off) ? w->fhz + w->off : w->hz; }

/* a word's own level on the rule's scale (its level over the floor) */
static double word_db(const SkimCallevWord *w) {
  if (isfinite(w->lvl) && isfinite(w->flo)) { return w->lvl - w->flo - LVL_RBN_DB; }
  return isfinite(w->wsnr) ? w->wsnr : NAN;
}

static int word_cmp(gconstpointer a, gconstpointer b) {
  const SkimCallevWord *x = *(SkimCallevWord *const *)a, *y = *(SkimCallevWord *const *)b;
  if (x->t0 != y->t0) { return x->t0 < y->t0 ? -1 : 1; }
  return (x->te > y->te) - (x->te < y->te);
}

static int dbl_cmp(const void *a, const void *b) {
  const double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

static int uint_cmp(gconstpointer a, gconstpointer b) {
  const guint x = GPOINTER_TO_UINT(*(gpointer const *)a), y = GPOINTER_TO_UINT(*(gpointer const *)b);
  return (x > y) - (x < y);
}

/* SKIM_GATED_DUMP=FILE: every window the rule judges (bin, key, now, kHz,
 * level, text, the words' levels) and every pass's end, a JSON line each —
 * the same windows through SparkGap's own spot_rule2.py (tools/gated-diff.py) */
static FILE *dump_file(void) {
  static FILE *f;
  static gsize once;
  if (g_once_init_enter(&once)) {
    const char *p = g_getenv("SKIM_GATED_DUMP");
    f = p && *p ? fopen(p, "w") : NULL;
    g_once_init_leave(&once, 1);
  }
  return f;
}

static void dump_num(GString *s, double v) {
  if (isnan(v)) { g_string_append(s, "null"); return; }
  char b[G_ASCII_DTOSTR_BUF_SIZE];
  g_string_append(s, g_ascii_formatd(b, sizeof b, "%.4f", v));
}

static void dump_window(guint bin, gint64 key, double now, double khz, double snr, const char *text,
                        const double *db, guint n) {
  FILE *f = dump_file();
  if (!f) { return; }
  GString *s = g_string_new(NULL);
  g_string_append_printf(s, "{\"bin\":%u,\"key\":%" G_GINT64_FORMAT ",\"now\":", bin, key);
  dump_num(s, now);
  g_string_append(s, ",\"khz\":");
  dump_num(s, khz);
  g_string_append(s, ",\"snr\":");
  dump_num(s, snr);
  g_string_append(s, ",\"text\":\"");
  for (const char *c = text; *c; c++) {
    if (*c == '"' || *c == '\\') { g_string_append_c(s, '\\'); }
    if ((guchar)*c >= 0x20) { g_string_append_c(s, *c); }
  }
  g_string_append(s, "\",\"db\":[");
  for (guint i = 0; i < n; i++) {
    if (i) { g_string_append_c(s, ','); }
    dump_num(s, db[i]);
  }
  g_string_append(s, "]}\n");
  fputs(s->str, f);
  g_string_free(s, TRUE);
}

static void dump_spot(const char *call, double khz, double now, gboolean caller) {
  FILE *f = dump_file();
  if (!f) { return; }
  fprintf(f, "{\"spot\":\"%s\",\"khz\":%.4f,\"now\":%.4f,\"caller\":%s}\n", call, khz, now,
          caller ? "true" : "false");
}

static void dump_end(double now) {
  FILE *f = dump_file();
  if (!f) { return; }
  fprintf(f, "{\"end\":%.4f}\n", now);
  fflush(f);
}

/* the pass: every bin's window, in bin order, then end_pass — as SparkGap
 * judges a 30-s decode of all its bins */
static void run_pass(SkimGated *g) {
  if (g->pass_key == G_MININT64) { return; }
  const double now = (double)(g->pass_key + 1) * PASS_S;
  GPtrArray *keys = g_ptr_array_new();
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, g->pend);
  while (g_hash_table_iter_next(&it, &k, &v)) { g_ptr_array_add(keys, k); }
  g_ptr_array_sort(keys, uint_cmp);
  for (guint i = 0; i < keys->len; i++) {
    Pend *p = g_hash_table_lookup(g->pend, keys->pdata[i]);
    if (!p->words->len) { continue; }
    g_ptr_array_sort(p->words, word_cmp);
    GString *text = g_string_new(NULL);
    GArray *db = g_array_new(FALSE, FALSE, sizeof(double));
    double *hz = g_new(double, p->words->len);
    GArray *ats = g_array_new(FALSE, FALSE, sizeof(CallAt));
    for (guint j = 0; j < p->words->len; j++) {
      const SkimCallevWord *w = g_ptr_array_index(p->words, j);
      if (text->len) { g_string_append_c(text, ' '); }
      g_string_append(text, w->text);
      GPtrArray *ws = ws_split(w->text);           /* a level a whitespace word */
      const double d = word_db(w);
      for (guint q = 0; q < ws->len; q++) { g_array_append_val(db, d); }
      g_ptr_array_unref(ws);
      hz[j] = word_hz(w);
      /* where a call goes out from: its last word in the window */
      const Where at = { w->t0, w->t1, hz[j], isfinite(w->wsnr) ? w->wsnr : d, w->dit > 0 ? 1200.0 / w->dit : NAN };
      GPtrArray *tw = rule_words(w->text);
      for (guint q = 0; q < tw->len; q++) {
        if (!is_call(TK(tw, q))) { continue; }
        CallAt c = { g_strdup(TK(tw, q)), at };
        g_array_append_val(ats, c);
      }
      g_ptr_array_unref(tw);
      if (j == p->words->len - 1) {                /* no call: the window's last word */
        CallAt c = { g_strdup(""), at };
        g_array_prepend_val(ats, c);
      }
    }
    qsort(hz, p->words->len, sizeof(double), dbl_cmp);
    const guint n = p->words->len;
    const double khz = (n % 2 ? hz[n / 2] : 0.5 * (hz[n / 2 - 1] + hz[n / 2])) / 1000.0;
    /* the window's level: the median of its words' (as WF8Z's converter) */
    double snr = NAN;
    {
      double *s = g_new(double, db->len);
      guint m = 0;
      for (guint j = 0; j < db->len; j++) {
        if (!isnan(g_array_index(db, double, j))) { s[m++] = g_array_index(db, double, j); }
      }
      if (m) {
        qsort(s, m, sizeof(double), dbl_cmp);
        snr = m % 2 ? s[m / 2] : 0.5 * (s[m / 2 - 1] + s[m / 2]);
      }
      g_free(s);
    }
    dump_window(GPOINTER_TO_UINT(keys->pdata[i]), g->pass_key, now, khz, snr, text->str, (const double *)db->data,
                db->len);
    feed_window(g, GPOINTER_TO_UINT(keys->pdata[i]), g->pass_key, khz, text->str, (const double *)db->data, db->len,
                now, snr, (const CallAt *)ats->data, ats->len);
    for (guint j = 0; j < ats->len; j++) { g_free(g_array_index(ats, CallAt, j).call); }
    g_array_unref(ats);
    g_free(hz);
    g_array_unref(db);
    g_string_free(text, TRUE);
  }
  g_ptr_array_unref(keys);
  g_hash_table_remove_all(g->pend);
  skim_gated_end_pass(g, now);
  dump_end(now);
}

void skim_gated_tick(SkimGated *g, double now) {
  const gint64 key = (gint64)floor(now / PASS_S);
  if (g->pass_key != G_MININT64 && key > g->pass_key) {
    run_pass(g);
    g->pass_key = key;
  }
}

void skim_gated_feed(SkimGated *g, SkimCallevWord **in, guint n) {
  for (guint i = 0; i < n; i++) {
    SkimCallevWord *w = in[i];
    if (g->pass_key == G_MININT64) { g->pass_key = (gint64)floor(w->te / PASS_S); }
    skim_gated_tick(g, w->te);
    /* the same word from two slots (a station between channels): one */
    const double f = word_hz(w);
    gboolean dup = FALSE;
    for (guint r = 0; r < g->recent->len && !dup;) {
      SkimCallevWord *o = g_ptr_array_index(g->recent, r);
      if (w->te - o->te > 30.0) { g_ptr_array_remove_index(g->recent, r); continue; }
      dup = fabs(o->t0 - w->t0) < 0.5 && strcmp(o->text, w->text) == 0 && fabs(word_hz(o) - f) < 15;
      r++;
    }
    if (dup || !w->text[0]) {
      skim_callev_word_free(w);
      continue;
    }
    SkimCallevWord *c = skim_callev_word_new();
    c->te = w->te;
    c->t0 = w->t0;
    c->hz = w->hz;
    c->fhz = w->fhz;
    c->off = w->off;
    g_strlcpy(c->text, w->text, sizeof c->text);
    g_ptr_array_add(g->recent, c);
    Pend *p = g_hash_table_lookup(g->pend, GUINT_TO_POINTER(w->slot));
    if (!p) {
      p = g_new0(Pend, 1);
      p->words = g_ptr_array_new_with_free_func((GDestroyNotify)skim_callev_word_free);
      g_hash_table_insert(g->pend, GUINT_TO_POINTER(w->slot), p);
    }
    g_ptr_array_add(p->words, w);
  }
}

void skim_gated_flush(SkimGated *g) {
  run_pass(g);
  g->pass_key = G_MININT64;
}
