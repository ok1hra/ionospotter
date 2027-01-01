/* dxcc.c — a call's DXCC from the web page's map data (see dxcc.h).
 *
 * A port of SkMap.locate (web/map.js) and canonicalizeDxccPrefixAlias
 * (web/map/dxcc_prefix_aliases.js, IP-rotator's): the call's shortest part
 * (less /P, /QRP, /digits; after the first part also /MM, /AM
 * — before it Scotland, Spain, 2026-12-26 —, a single character, /LH, three letters or more — 2026-12-22 — and a digit with
 * letters that is no label, /1NH — 2026-12-24), its alias (the special cases by
 * hand, as the JS has them, then the longest alias prefix), and the label
 * of that prefix, or of its first 4, 3, 2, 1 characters; the same for the
 * part itself. The tables are parsed from the resource's JS once. A new
 * special case in dxcc_prefix_aliases.js needs its line here too. The
 * continents are web/cont.js's LIST (Cont.of), its TA1 rule here by hand.
 * Since 2026-12-15 (Dan) a label the call itself begins with outranks the
 * alias's when it is not shorter, and the US territories go by their own
 * prefix (us_territory) — map.js's locate the same; a change to that logic
 * = a new LOCATE_REV (the spot database's continents are made again).
 * Since 2027-01-01 a call those two files give nothing is looked up in our own
 * web/map/dxcc_more.js (DXCC_MORE: 9W, BX, ZM, 4K …; Tuvalu's label), and its
 * DXCC_FIRST is asked before them (EC8, CQ3, R2F … had another country).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "headless/dxcc.h"

#include <gio/gio.h>
#include <string.h>

#define RES "/ionospotter/web/map/"
#define RES_CONT "/ionospotter/web/cont.js"
#define LOCATE_REV "locate 2027-01-01 first"   /* in the signature: this file's own logic */

typedef struct { char *prefix, *name, *also; double lat, lon; } Dxcc;

static GHashTable *pfx;      /* prefix → Dxcc (the first label of a prefix) */
static GHashTable *alias;    /* alias prefix → canonical prefix             */
static guint alias_max;      /* the longest alias prefix                    */
static GRegex *first_re;     /* DXCC_FIRST in one: a group a label (dxcc_more.js) */
static GPtrArray *first_lab; /* … the labels, in the groups' order           */
static GHashTable *more;     /* a prefix those two lack → its label's (dxcc_more.js) */
static GPtrArray *order;     /* the Dxcc in the labels' order (skim_hd_dxcc_nth) */
static GHashTable *cont;     /* DXCC prefix → its continent (cont.js's LIST) */
static char *sig;            /* the data's SHA-256 (skim_hd_dxcc_sig)       */
static GChecksum *sum;       /* … while it is read                          */

/* Other names a DXCC goes by, for the bad-calls filter's country names. */
static const struct { const char *prefix, *also; } ALSO[] = {
  { "EU", "BELORUSSIA BYELORUSSIA" },
  { "UA2", "RUSSIA" },
  { "R1FJ", "RUSSIA" },
};

static char *res_text(const char *file) {
  GBytes *b = g_resources_lookup_data(file, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
  if (!b) { return NULL; }
  gsize n = 0;
  const char *d = g_bytes_get_data(b, &n);
  if (sum) { g_checksum_update(sum, (const guchar *)d, (gssize)n); }
  char *s = g_strndup(d, n);
  g_bytes_unref(b);
  return s;
}

/* the labels of one file: map50.js, and dxcc_more.js for those it lacks */
static void load_labels(const char *js) {
  if (!js) { return; }
  const char *p = strstr(js, "DXCC_PREFIX_LABELS");
  const char *end = p ? strstr(p, "];") : NULL;
  if (p && end) {
    char *sect = g_strndup(p, (gsize)(end - p));
    GRegex *re = g_regex_new("\\[(-?\\d+),(-?\\d+),\"([^\"]+)\",-?\\d+,\"([^\"]*)\"\\]", 0, 0, NULL);
    GMatchInfo *mi = NULL;
    g_regex_match(re, sect, 0, &mi);
    while (g_match_info_matches(mi)) {
      char *pf = g_match_info_fetch(mi, 3);
      if (!g_hash_table_contains(pfx, pf)) {
        Dxcc *d = g_new0(Dxcc, 1);
        d->prefix = pf;
        d->name = g_match_info_fetch(mi, 4);
        char *la = g_match_info_fetch(mi, 1), *lo = g_match_info_fetch(mi, 2);
        d->lat = g_ascii_strtod(la, NULL) / 100.0;       /* the label's point, as map.js */
        d->lon = g_ascii_strtod(lo, NULL) / 100.0;
        g_free(la);
        g_free(lo);
        g_ptr_array_add(order, d);
        for (guint i = 0; i < G_N_ELEMENTS(ALSO); i++) {
          if (strcmp(ALSO[i].prefix, pf) == 0) { d->also = g_strdup(ALSO[i].also); }
        }
        g_hash_table_insert(pfx, d->prefix, d);
      } else {
        g_free(pf);
      }
      g_match_info_next(mi, NULL);
    }
    g_match_info_free(mi);
    g_regex_unref(re);
    g_free(sect);
  }
}

/* a row "  'LABEL': '…'," of a table "NAME = {" … "};" */
typedef void (*RowFn)(const char *label, const char *text, gpointer user);

static void table_rows(const char *js, const char *name, RowFn fn, gpointer user) {
  const char *p = strstr(js, name);
  const char *end = p ? strstr(p, "};") : NULL;
  if (p && end) {
    char *sect = g_strndup(p, (gsize)(end - p));
    GRegex *re = g_regex_new("^  '([^']+)': '([^']+)',$", G_REGEX_MULTILINE, 0, NULL);
    GMatchInfo *mi = NULL;
    g_regex_match(re, sect, 0, &mi);
    while (g_match_info_matches(mi)) {
      char *label = g_match_info_fetch(mi, 1), *list = g_match_info_fetch(mi, 2);
      fn(label, list, user);
      g_free(label);
      g_free(list);
      g_match_info_next(mi, NULL);
    }
    g_match_info_free(mi);
    g_regex_unref(re);
    g_free(sect);
  }
}

static void more_row(const char *label, const char *list, gpointer user) {
  (void)user;
  char **ps = g_strsplit(list, " ", -1);
  for (char **q = ps; *q; q++) { g_hash_table_replace(more, g_strdup(*q), g_strdup(label)); }
  g_strfreev(ps);
}

static void first_row(const char *label, const char *pattern, gpointer user) {
  GString *re = user;
  g_string_append(re, re->len ? "|(" : "(");
  for (const char *c = pattern; *c; c++) {      /* a row is one group: its own brackets take none */
    g_string_append_c(re, *c);
    if (*c == '(') { g_string_append(re, "?:"); }
  }
  g_string_append_c(re, ')');
  g_ptr_array_add(first_lab, g_strdup(label));
}

/* dxcc_more.js: what the map's other two files have wrong (DXCC_FIRST) or do
 * not know (DXCC_MORE), and the labels they lack */
static void load_more(void) {
  char *js = res_text(RES "dxcc_more.js");
  if (!js) { return; }
  table_rows(js, "DXCC_MORE = {", more_row, NULL);
  GString *re = g_string_new(NULL);
  table_rows(js, "DXCC_FIRST = {", first_row, re);
  if (re->len) {
    g_string_prepend(re, "^(?:");
    g_string_append_c(re, ')');
    GError *err = NULL;
    first_re = g_regex_new(re->str, G_REGEX_OPTIMIZE, 0, &err);
    if (!first_re) { g_warning("dxcc_more.js: %s", err->message); g_error_free(err); }
  }
  g_string_free(re, TRUE);
  load_labels(js);
  g_free(js);
}

static void load_aliases(void) {
  char *js = res_text(RES "dxcc_prefix_aliases.js");
  if (!js) { return; }
  GRegex *re = g_regex_new("addAliases\\(aliasMap,\\s*\"([^\"]+)\",\\s*\\[([^\\]]*)\\]\\)", 0, 0, NULL);
  GRegex *q = g_regex_new("\"([^\"]+)\"", 0, 0, NULL);
  GMatchInfo *mi = NULL;
  g_regex_match(re, js, 0, &mi);
  while (g_match_info_matches(mi)) {
    char *canon = g_match_info_fetch(mi, 1), *list = g_match_info_fetch(mi, 2);
    GMatchInfo *mq = NULL;
    g_regex_match(q, list, 0, &mq);
    while (g_match_info_matches(mq)) {
      char *a = g_match_info_fetch(mq, 1);
      char *up = g_ascii_strup(a, -1);
      g_free(a);
      alias_max = MAX(alias_max, (guint)strlen(up));
      g_hash_table_replace(alias, up, g_strdup(canon));   /* a later one wins, as aliasMap[] = */
      g_match_info_next(mq, NULL);
    }
    g_match_info_free(mq);
    g_free(canon);
    g_free(list);
    g_match_info_next(mi, NULL);
  }
  g_match_info_free(mi);
  g_regex_unref(q);
  g_regex_unref(re);
  g_free(js);
}

/* cont.js: "  EU: '1A 3A …'," inside LIST = { … } */
static void load_cont(void) {
  char *js = res_text(RES_CONT);
  if (!js) { return; }
  const char *p = strstr(js, "LIST = {");
  const char *end = p ? strstr(p, "};") : NULL;
  if (p && end) {
    char *sect = g_strndup(p, (gsize)(end - p));
    GRegex *re = g_regex_new("\\b(AF|AS|EU|NA|OC|SA): '([^']*)'", 0, 0, NULL);
    GMatchInfo *mi = NULL;
    g_regex_match(re, sect, 0, &mi);
    while (g_match_info_matches(mi)) {
      char *c = g_match_info_fetch(mi, 1), *list = g_match_info_fetch(mi, 2);
      const char *k = g_intern_string(c);
      char **ps = g_strsplit(list, " ", -1);
      for (char **q = ps; *q; q++) {
        if (**q) { g_hash_table_replace(cont, g_strdup(*q), (gpointer)k); }
      }
      g_strfreev(ps);
      g_free(c);
      g_free(list);
      g_match_info_next(mi, NULL);
    }
    g_match_info_free(mi);
    g_regex_unref(re);
    g_free(sect);
  }
  g_free(js);
}

static gpointer load(gpointer unused) {
  (void)unused;
  pfx = g_hash_table_new(g_str_hash, g_str_equal);
  order = g_ptr_array_new();
  alias = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  cont = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  sum = g_checksum_new(G_CHECKSUM_SHA256);
  first_lab = g_ptr_array_new();
  more = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  char *js = res_text(RES "map50.js");
  load_labels(js);
  g_free(js);
  load_more();
  load_aliases();
  load_cont();
  g_checksum_update(sum, (const guchar *)LOCATE_REV, -1);
  sig = g_hash_table_size(pfx) ? g_strdup(g_checksum_get_string(sum)) : g_strdup("");
  g_checksum_free(sum);
  sum = NULL;
  return NULL;
}

static void load_once(void) {
  static GOnce once = G_ONCE_INIT;
  g_once(&once, load, NULL);
}

static gboolean starts(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }

/* resolveSpecialCases + resolveAlias: the canonical prefix (newly allocated) */
static char *canonical(const char *s) {
  static const char *const EXACT[] = { "JD1/M", "JD1/O", "EA6", "EA8", "EA9", "CT3", "CU", "IS0", "3B9" };
  if (!*s) { return g_strdup(""); }
  for (guint i = 0; i < G_N_ELEMENTS(EXACT); i++) {
    if (starts(s, EXACT[i])) { return g_strdup(EXACT[i]); }
  }
  if ((s[0] == 'A' || s[0] == 'N' || s[0] == 'W') && s[1] == 'H' && g_ascii_isdigit(s[2])) {
    return g_strdup_printf("KH%c", s[2]);
  }
  if (s[0] == 'L' && s[1] >= '2' && s[1] <= '9') { return g_strdup("LU"); }
  static const char *const UK[][4] = {
    { "GI", "2I", "MI", "GI" }, { "GM", "2M", "MM", "GM" }, { "GW", "2W", "MW", "GW" },
    { "GD", "2D", "MD", "GD" }, { "GJ", "2J", "MJ", "GJ" }, { "GU", "2U", "MU", "GU" },
  };
  for (guint i = 0; i < G_N_ELEMENTS(UK); i++) {
    if (starts(s, UK[i][0]) || starts(s, UK[i][1]) || starts(s, UK[i][2])) { return g_strdup(UK[i][3]); }
  }
  if (s[0] == 'M' || starts(s, "2E") || starts(s, "GB") || starts(s, "GX") || starts(s, "MX")) {
    return g_strdup("G");
  }
  /* Russia: R0…, RA0…, UA0…, UAA0… — the first digit 0, 8, 9 is Asia */
  const gboolean r = s[0] == 'R', u = s[0] == 'U' && s[1] >= 'A' && s[1] <= 'I';
  if ((r && (g_ascii_isdigit(s[1]) || (g_ascii_isupper(s[1]) && g_ascii_isdigit(s[2])))) ||
      (u && (g_ascii_isdigit(s[2]) || (g_ascii_isupper(s[2]) && g_ascii_isdigit(s[3]))))) {
    if (starts(s, "UA2")) { return g_strdup("UA2"); }
    const char *d = s;
    while (*d && !g_ascii_isdigit(*d)) { d++; }
    return g_strdup(*d == '0' || *d == '8' || *d == '9' ? "UA/AS" : "UA/E");
  }
  const guint n = (guint)strlen(s);
  for (guint k = MIN(n, alias_max); k >= 1; k--) {
    char *head = g_strndup(s, k);
    const char *c = g_hash_table_lookup(alias, head);
    g_free(head);
    if (c) { return g_strdup(c); }
  }
  return g_strdup(s);
}

static const Dxcc *by_prefix(const char *cand) {
  const Dxcc *d = g_hash_table_lookup(pfx, cand);
  if (d) { return d; }
  for (guint n = MIN(4, (guint)strlen(cand)); n >= 1; n--) {
    char *head = g_strndup(cand, n);
    d = g_hash_table_lookup(pfx, head);
    g_free(head);
    if (d) { return d; }
  }
  return NULL;
}

/* AH, KH, NH, WH + digit (KH7 is Hawaii, KH7K Kure); KP, NP, WP 1–5 (3 is
 * Puerto Rico): the label, else FALSE — the alias "K" took them all */
static gboolean us_territory(const char *s, char out[8]) {
  if ((s[0] == 'A' || s[0] == 'K' || s[0] == 'N' || s[0] == 'W') && s[1] == 'H' && g_ascii_isdigit(s[2])) {
    if (starts(s, "KH7K")) { g_strlcpy(out, "KH7K", 8); }
    else if (s[2] == '7') { g_strlcpy(out, "KH6", 8); }
    else { g_snprintf(out, 8, "KH%c", s[2]); }
    return TRUE;
  }
  if ((s[0] == 'K' || s[0] == 'N' || s[0] == 'W') && s[1] == 'P' && s[2] >= '1' && s[2] <= '5') {
    g_snprintf(out, 8, "KP%c", s[2] == '3' ? '4' : s[2]);
    return TRUE;
  }
  return FALSE;
}

/* KG4 is Guantanamo only with a 2-letter suffix (KG4AB); KG4ABC is the USA */
static gboolean kg4_two(const char *s) {
  return starts(s, "KG4") && g_ascii_isupper(s[3]) && g_ascii_isupper(s[4]) && !s[5];
}

/* three letters or more and nothing else (QRPP, BCN, LGT): no prefix is */
static gboolean letters3(const char *x) {
  const char *c = x;
  while (*c >= 'A' && *c <= 'Z') { c++; }
  return !*c && c - x >= 3;
}

/* digits and nothing else (/4, /250): no prefix is */
static gboolean digits(const char *x) {
  const char *c = x;
  while (g_ascii_isdigit(*c)) { c++; }
  return !*c && c > x;
}

/* a digit and two letters or more (1NH, 8MI, 0NE — W1AW/1NH is America
 * 250's New Hampshire): a prefix is a digit and ONE letter (9A, 4X) or ends
 * in a digit (3B8, 9M6) — but 3DA, eSwatini's label, stays */
static gboolean area_tag(const char *x) {
  if (!g_ascii_isdigit(x[0])) { return FALSE; }
  const char *c = x + 1;
  while (*c >= 'A' && *c <= 'Z') { c++; }
  return !*c && c - x >= 3 && !g_hash_table_contains(pfx, x);
}

/* two letters that are no DXCC's own prefix (NP, PK, NC, AE): after a call
 * they say nothing of a country, though a call may begin so — EA6AOY/NP was
 * the USA (Dan, 2027-01-01); /OE, /DL, /PA are labels and stay */
static gboolean letters2_no_label(const char *x) {
  return g_ascii_isupper(x[0]) && g_ascii_isupper(x[1]) && !x[2] && !g_hash_table_contains(pfx, x);
}

/* a prefix map50.js and the aliases lack (9W, BX, ZM, 4K …): asked last, so
 * nothing those two place can change by it */
static const Dxcc *by_more(const char *s) {
  for (guint n = MIN(6, (guint)strlen(s)); n >= 1; n--) {
    char *head = g_strndup(s, n);
    const char *label = g_hash_table_lookup(more, head);
    g_free(head);
    if (label) { return g_hash_table_lookup(pfx, label); }
  }
  return NULL;
}

/* the prefixes the aliases give to another country (EC8, CQ3, R2F …), asked
 * first; the one group that matched names the label */
static const Dxcc *by_first(const char *s) {
  GMatchInfo *mi = NULL;
  const Dxcc *d = NULL;
  if (first_re && g_regex_match(first_re, s, 0, &mi)) {
    const int k = g_match_info_get_match_count(mi) - 2;    /* the highest group that matched */
    if (k >= 0 && k < (int)first_lab->len) { d = g_hash_table_lookup(pfx, g_ptr_array_index(first_lab, k)); }
  }
  g_match_info_free(mi);
  return d;
}

/* one part's DXCC */
static const Dxcc *part_land(const char *base) {
  /* normalize: A-Z, 0-9 and / only */
  GString *b = g_string_new(NULL);
  for (const char *c = base; *c; c++) {
    if (g_ascii_isupper(*c) || g_ascii_isdigit(*c) || *c == '/') { g_string_append_c(b, *c); }
  }
  char terr[8];
  const Dxcc *d = by_first(b->str);
  if (!d && us_territory(b->str, terr)) { d = g_hash_table_lookup(pfx, terr); }
  if (!d) {
    /* a label the call itself begins with outranks the alias's when it is
     * not shorter ("K", "F", "VK", "PY" … took KH6, FG, VK9N, PY0F …) */
    char *canon = canonical(b->str);
    const Dxcc *via = *canon ? by_prefix(canon) : NULL, *own = *b->str ? by_prefix(b->str) : NULL;
    if (own && own != via && (!via || strlen(own->prefix) >= strlen(via->prefix)) &&
        !(strcmp(own->prefix, "KG4") == 0 && !kg4_two(b->str))) {
      d = own;
    } else {
      d = via ? via : *base ? by_prefix(base) : NULL;
      if (!d) { d = by_more(b->str); }
    }
    g_free(canon);
  }
  g_string_free(b, TRUE);
  return d;
}

static const Dxcc *locate(const char *call) {
  load_once();
  if (!g_hash_table_size(pfx)) { return NULL; }
  char *up = g_ascii_strup(call, -1);
  char **parts = g_strsplit(up, "/", -1);
  guint at = 0;   /* the non-empty parts before this one */
  const char *first = NULL;
  for (char **p = parts; *p; p++) {
    char *x = *p;
    if (!*x) { continue; }
    const gboolean after = at++ > 0;
    if (!after) { first = x; }
    /* what only says how it is operated, or where in its own country, is
     * no country: /P, /QRP, /digits anywhere (/4, /250); after the first
     * part also /MM, /AM (before it MM is Scotland, AM Spain: MM/OZ2I —
     * Dan, 2026-12-26), any single character, /LH, three letters or
     * more (/QRPP, /BCN, /LGT) — K/SM5U is the USA, SM5U/K Sweden (Dan,
     * 2026-12-22) —, a digit with two letters or more that is no label
     * (America 250's W1AW/1NH, /8MI: 8M had made it Japan; Dan, 2026-12-24)
     * and two letters that are none */
    if (strcmp(x, "P") == 0 || strcmp(x, "QRP") == 0 || digits(x) ||
        (after && (!x[1] || strcmp(x, "MM") == 0 || strcmp(x, "AM") == 0 || strcmp(x, "LH") == 0 || letters3(x) || area_tag(x) || letters2_no_label(x)))) {
      *x = 0;     /* out */
    }
  }
  /* a portable call's country is its shorter part: 9A/OK1XYZ and OK1XYZ/9A
   * are Croatia (Dan, 2026-11-27) — the first of the shortest, as map.js's
   * stable sort; one after the call that gives none leaves the call its own
   * (JR2JWI/2K), one before it does not (T2/OM2X is no Slovak) */
  const Dxcc *d = NULL;
  for (;;) {
    char *base = NULL;
    for (char **p = parts; *p; p++) {
      if (**p && (!base || strlen(*p) < strlen(base))) { base = *p; }
    }
    if (!base || (d = part_land(base)) || base == first) { break; }
    *base = 0;
  }
  g_strfreev(parts);
  g_free(up);
  return d;
}

gboolean skim_hd_dxcc_find(const char *call, const char **prefix, const char **name) {
  const Dxcc *d = call ? locate(call) : NULL;
  if (prefix) { *prefix = d ? d->prefix : NULL; }
  if (name) { *name = d ? d->name : NULL; }
  return d != NULL;
}

guint skim_hd_dxcc_count(void) {
  load_once();
  return order->len;
}

gboolean skim_hd_dxcc_nth(guint i, const char **prefix, const char **name, double *lat, double *lon) {
  load_once();
  if (i >= order->len) { return FALSE; }
  const Dxcc *d = g_ptr_array_index(order, i);
  if (prefix) { *prefix = d->prefix; }
  if (name) { *name = d->name; }
  if (lat) { *lat = d->lat; }
  if (lon) { *lon = d->lon; }
  return TRUE;
}

static gboolean has_caseless(const char *hay, const char *needle_upper) {
  if (!hay) { return FALSE; }
  char *up = g_ascii_strup(hay, -1);
  const gboolean ok = strstr(up, needle_upper) != NULL;
  g_free(up);
  return ok;
}

gboolean skim_hd_dxcc_name_has(const char *call, const char *text_upper) {
  const Dxcc *d = call ? locate(call) : NULL;
  return d && (has_caseless(d->name, text_upper) || has_caseless(d->also, text_upper));
}

const char *skim_hd_dxcc_cont(const char *call) {
  if (!call) { return ""; }
  if (g_ascii_strncasecmp(call, "TA1", 3) == 0) { return "EU"; }    /* Thrace: cont.js's rule */
  const Dxcc *d = locate(call);
  const char *c = d ? g_hash_table_lookup(cont, d->prefix) : NULL;
  return c ? c : "";
}

const char *skim_hd_dxcc_sig(void) {
  load_once();
  return sig;
}
