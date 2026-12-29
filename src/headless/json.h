/* json.h — the one JSON string escape ionospotter's bodies use, and a
 * small bounded reader for the JSON it fetches (no JSON library).
 *
 * Quote, backslash and control characters escaped, UTF-8 passed through
 * (g_strescape octal-escapes it — not JSON).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>
#include <math.h>
#include <string.h>

static inline void skim_json_append(GString *o, const char *in) {
  for (const guchar *p = (const guchar *)(in ? in : ""); *p; p++) {
    if (*p == '"' || *p == '\\') { g_string_append_c(o, '\\'); g_string_append_c(o, (char)*p); }
    else if (*p < 0x20) { g_string_append_printf(o, "\\u%04x", *p); }
    else { g_string_append_c(o, (char)*p); }
  }
}

/* A newly allocated escaped copy (no quotes around it). */
static inline char *skim_json_str(const char *in) {
  GString *o = g_string_new(NULL);
  skim_json_append(o, in);
  return g_string_free(o, FALSE);
}

/* --- reading: no JSON library ---------------------------------------------------
 * Tolerant of order, whitespace and unknown keys; anything it cannot follow
 * (an error page, a truncated body, nesting past the limit) is a FALSE, never
 * a crash: every read is bounded by `end`. */

typedef struct { const char *p, *end; } SkimJsonR;

static inline void skim_json_ws(SkimJsonR *j) {
  while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' ||
                           *j->p == '\r')) {
    j->p++;
  }
}

/* A string value → out (truncated to fit; escapes flattened — nothing we
 * compare holds one; a raw control byte, which no JSON has, a space: what is
 * read here goes into logs and lines of fields). */
static inline gboolean skim_json_string(SkimJsonR *j, char *out, gsize outsz) {
  if (j->p >= j->end || *j->p != '"') { return FALSE; }
  j->p++;
  gsize n = 0;
  while (j->p < j->end && *j->p != '"') {
    char c = *j->p++;
    if (c == '\\') {
      if (j->p >= j->end) { return FALSE; }
      char e = *j->p++;
      if (e == 'u') {
        if (j->end - j->p < 4) { return FALSE; }
        j->p += 4;
        c = '?';
      } else {
        c = (e == 'n' || e == 'r' || e == 't' || e == 'b' || e == 'f') ? ' ' : e;
      }
    }
    if ((guchar)c < 0x20) { c = ' '; }
    if (out && n + 1 < outsz) { out[n++] = c; }
  }
  if (j->p >= j->end) { return FALSE; }        /* no closing quote           */
  j->p++;
  if (out && outsz) { out[n] = '\0'; }
  return TRUE;
}

static inline gboolean skim_json_skip(SkimJsonR *j, int depth) {
  skim_json_ws(j);
  if (j->p >= j->end || depth > 16) { return FALSE; }
  char c = *j->p;
  if (c == '"') { return skim_json_string(j, NULL, 0); }
  if (c == '{' || c == '[') {
    char close = c == '{' ? '}' : ']';
    j->p++;
    skim_json_ws(j);
    if (j->p < j->end && *j->p == close) { j->p++; return TRUE; }
    for (;;) {
      if (c == '{') {
        skim_json_ws(j);
        if (!skim_json_string(j, NULL, 0)) { return FALSE; }
        skim_json_ws(j);
        if (j->p >= j->end || *j->p++ != ':') { return FALSE; }
      }
      if (!skim_json_skip(j, depth + 1)) { return FALSE; }
      skim_json_ws(j);
      if (j->p >= j->end) { return FALSE; }
      if (*j->p == ',') { j->p++; continue; }
      if (*j->p == close) { j->p++; return TRUE; }
      return FALSE;
    }
  }
  const char *start = j->p;                    /* number, true, false, null  */
  while (j->p < j->end && (g_ascii_isalnum(*j->p) || *j->p == '-' ||
                           *j->p == '+' || *j->p == '.')) {
    j->p++;
  }
  return j->p > start;
}

/* A string value whole (no length cap but the body's): escapes undone —
 * \n \r \t \b \f as themselves, \uXXXX of ASCII as that character, any
 * other as '?'. NULL when it is no string. */
static inline char *skim_json_string_dup(SkimJsonR *j) {
  if (j->p >= j->end || *j->p != '"') { return NULL; }
  j->p++;
  GString *o = g_string_new(NULL);
  while (j->p < j->end && *j->p != '"') {
    char c = *j->p++;
    if (c == '\\') {
      if (j->p >= j->end) { break; }
      const char e = *j->p++;
      if (e == 'u') {
        if (j->end - j->p < 4) { break; }
        char hex[5] = { j->p[0], j->p[1], j->p[2], j->p[3], 0 };
        const guint64 u = g_ascii_strtoull(hex, NULL, 16);
        c = u >= 0x20 && u < 0x7f ? (char)u : u == '\n' || u == '\t' || u == '\r' ? (char)u : '?';
        j->p += 4;
      } else {
        c = e == 'n' ? '\n' : e == 'r' ? '\r' : e == 't' ? '\t' : e == 'b' ? '\b' : e == 'f' ? '\f' : e;
      }
    }
    g_string_append_c(o, c);
  }
  if (j->p >= j->end) {                        /* no closing quote           */
    g_string_free(o, TRUE);
    return NULL;
  }
  j->p++;
  return g_string_free(o, FALSE);
}

/* A flat object → a table, key → its value as text: a string unescaped
 * (skim_json_string_dup), a number, true, false or null as written, a
 * nested object or array as its raw text. NULL when it is no object or
 * cannot be followed. */
static inline GHashTable *skim_json_flat(const char *s, gsize len) {
  SkimJsonR j = { s, s + len };
  skim_json_ws(&j);
  if (j.p >= j.end || *j.p != '{') { return NULL; }
  j.p++;
  GHashTable *t = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  skim_json_ws(&j);
  if (j.p < j.end && *j.p == '}') { return t; }
  for (;;) {
    skim_json_ws(&j);
    char *k = skim_json_string_dup(&j);
    skim_json_ws(&j);
    if (!k || j.p >= j.end || *j.p++ != ':') {
      g_free(k);
      break;
    }
    skim_json_ws(&j);
    char *v = NULL;
    if (j.p < j.end && *j.p == '"') {
      v = skim_json_string_dup(&j);
    } else {
      const char *start = j.p;
      if (skim_json_skip(&j, 1)) { v = g_strndup(start, (gsize)(j.p - start)); }
    }
    if (!v) {
      g_free(k);
      break;
    }
    g_hash_table_replace(t, k, v);
    skim_json_ws(&j);
    if (j.p < j.end && *j.p == ',') { j.p++; continue; }
    if (j.p < j.end && *j.p == '}') { return t; }
    break;
  }
  g_hash_table_unref(t);
  return NULL;
}

/* A member of skim_json_flat's table as a number (NAN: absent, null, no
 * number) or a boolean. */
static inline double skim_json_num(GHashTable *t, const char *k) {
  const char *v = t ? g_hash_table_lookup(t, k) : NULL;
  if (!v || !*v || g_strcmp0(v, "null") == 0) { return NAN; }
  char *end = NULL;
  const double d = g_ascii_strtod(v, &end);
  return end && end != v ? d : NAN;
}
static inline gboolean skim_json_bool(GHashTable *t, const char *k) {
  const char *v = t ? g_hash_table_lookup(t, k) : NULL;
  return v && strcmp(v, "true") == 0;
}
