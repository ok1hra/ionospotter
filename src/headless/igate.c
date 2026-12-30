/* igate.c — APRS-IS, SondeHub and ohfd.org forwarding (igate.h).
 *
 * The formatters are open-hf-2800 v0.7.1-beta.2's ohf-igate (aprs.rs,
 * model.rs, sondehub.rs, directory.rs; NT7S, MIT) and WIFILT's js8-aprs-gate.js, line for line; the gate
 * `igate` holds them to upstream's own unit tests.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "headless/igate.h"

#include <gio/gio.h>
#include <libsoup/soup.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- the payload's JSON (ohfd_payload_json: flat, upstream's keys) ------------------ */

/* the value after "key": in a flat object (NULL = no such key) */
static const char *jval(const char *j, const char *key) {
  if (!j) { return NULL; }
  const gsize kl = strlen(key);
  for (const char *p = j; (p = strchr(p, '"')); p++) {
    if (!strncmp(p + 1, key, kl) && p[1 + kl] == '"') {
      const char *v = p + 2 + kl;
      while (*v == ' ') { v++; }
      if (*v != ':') { continue; }
      v++;
      while (*v == ' ') { v++; }
      return v;
    }
    /* step over the string this quote opens (a value's or a key's) */
    for (p++; *p && *p != '"'; p++) {
      if (*p == '\\' && p[1]) { p++; }
    }
    if (!*p) { break; }
  }
  return NULL;
}

/* a number (null, missing or not a number = FALSE) */
static gboolean jnum(const char *j, const char *key, double *out) {
  const char *v = jval(j, key);
  if (!v || !(*v == '-' || (*v >= '0' && *v <= '9'))) { return FALSE; }
  char *end = NULL;
  const double d = g_ascii_strtod(v, &end);
  if (end == v || !isfinite(d)) { return FALSE; }
  *out = d;
  return TRUE;
}

/* serde_json's as_u64 / as_i64: an integer (a float or out of range = FALSE) */
static gboolean ju64(const char *j, const char *key, guint64 *out) {
  double d;
  const char *v = jval(j, key);
  if (!jnum(j, key, &d) || d < 0 || d != floor(d) || d > 1e18) { return FALSE; }
  for (const char *p = v; *p && *p != ',' && *p != '}' && *p != ']'; p++) {
    if (*p == '.' || *p == 'e' || *p == 'E') { return FALSE; }
  }
  *out = (guint64)d;
  return TRUE;
}

static gboolean ji64(const char *j, const char *key, gint64 *out) {
  double d;
  const char *v = jval(j, key);
  if (!jnum(j, key, &d) || d != floor(d) || fabs(d) > 1e18) { return FALSE; }
  for (const char *p = v; *p && *p != ',' && *p != '}' && *p != ']'; p++) {
    if (*p == '.' || *p == 'e' || *p == 'E') { return FALSE; }
  }
  *out = (gint64)d;
  return TRUE;
}

/* true / false / missing (-1) */
static int jbool(const char *j, const char *key) {
  const char *v = jval(j, key);
  if (!v) { return -1; }
  if (!strncmp(v, "true", 4)) { return 1; }
  if (!strncmp(v, "false", 5)) { return 0; }
  return -1;
}

/* a string, its escapes undone (NULL = not a string) */
static char *jstr(const char *j, const char *key) {
  const char *v = jval(j, key);
  if (!v || *v != '"') { return NULL; }
  GString *o = g_string_new(NULL);
  for (v++; *v && *v != '"'; v++) {
    if (*v != '\\') {
      g_string_append_c(o, *v);
      continue;
    }
    v++;
    switch (*v) {
    case 'n': g_string_append_c(o, '\n'); break;
    case 'r': g_string_append_c(o, '\r'); break;
    case 't': g_string_append_c(o, '\t'); break;
    case 'b': g_string_append_c(o, '\b'); break;
    case 'f': g_string_append_c(o, '\f'); break;
    case 'u': {
      guint c = 0, i = 0;
      for (; i < 4 && g_ascii_isxdigit(v[1 + i]); i++) { c = c * 16 + (guint)g_ascii_xdigit_value(v[1 + i]); }
      v += i;
      g_string_append_unichar(o, c ? c : 0xFFFD);
      break;
    }
    case 0: v--; break;
    default: g_string_append_c(o, *v); break;
    }
  }
  return g_string_free(o, FALSE);
}

/* ---- model.rs ------------------------------------------------------------------------ */

gboolean skim_igate_grid_ll(const char *grid, double *lat, double *lon) {
  if (!grid) { return FALSE; }
  while (g_ascii_isspace(*grid)) { grid++; }
  gsize n = strlen(grid);
  while (n && g_ascii_isspace(grid[n - 1])) { n--; }
  if (n != 4 && n != 6 && n != 8) { return FALSE; }
  const char a = g_ascii_toupper(grid[0]), b = g_ascii_toupper(grid[1]);
  if (a < 'A' || a > 'R' || b < 'A' || b > 'R' || !g_ascii_isdigit(grid[2]) || !g_ascii_isdigit(grid[3])) {
    return FALSE;
  }
  double lo = (a - 'A') * 20.0 + (grid[2] - '0') * 2.0 - 180.0;
  double la = (b - 'A') * 10.0 + (grid[3] - '0') * 1.0 - 90.0;
  double los = 2.0, las = 1.0;
  if (n >= 6) {
    const char c = g_ascii_tolower(grid[4]), d = g_ascii_tolower(grid[5]);
    if (c < 'a' || c > 'x' || d < 'a' || d > 'x') { return FALSE; }
    los = 2.0 / 24.0;
    las = 1.0 / 24.0;
    lo += (c - 'a') * los;
    la += (d - 'a') * las;
  }
  if (n == 8) {
    if (!g_ascii_isdigit(grid[6]) || !g_ascii_isdigit(grid[7])) { return FALSE; }
    los /= 10.0;
    las /= 10.0;
    lo += (grid[6] - '0') * los;
    la += (grid[7] - '0') * las;
  }
  *lat = la + 0.5 * las;
  *lon = lo + 0.5 * los;
  return TRUE;
}

char *skim_igate_sanitize(const char *s, gsize max) {
  GString *o = g_string_new(NULL);
  for (; s && *s && o->len < max; s++) {
    if ((guchar)*s >= 0x20 && (guchar)*s <= 0x7e) { g_string_append_c(o, *s); }
  }
  return g_string_free(o, FALSE);
}

/* ---- aprs.rs ------------------------------------------------------------------------- */

char *skim_igate_login(const char *call, const char *pass, const char *version) {
  char *c0 = g_ascii_strup(call ? call : "", -1);
  g_strstrip(c0);
  char *p0 = g_strdup(pass ? pass : "");
  g_strstrip(p0);
  char *c = skim_igate_sanitize(c0, 15), *p = skim_igate_sanitize(p0, 16);
  char *v = skim_igate_sanitize(version ? version : "IonoSpotter", 64);
  char *l = g_strdup_printf("user %s pass %s vers %s\r\n", c, p, v);
  g_free(c0);
  g_free(p0);
  g_free(c);
  g_free(p);
  g_free(v);
  return l;
}

void skim_igate_latlon(double lat, double lon, char la[10], char lo[11]) {
  const char lh = lat >= 0.0 ? 'N' : 'S', oh = lon >= 0.0 ? 'E' : 'W';
  const double labs = isfinite(lat) ? MIN(fabs(lat), 90.0) : 0.0;
  const double oabs = isfinite(lon) ? MIN(fabs(lon), 180.0) : 0.0;
  const guint lt = (guint)round(labs * 6000.0), ot = (guint)round(oabs * 6000.0);
  const guint ld = MIN(lt / 6000, 90), od = MIN(ot / 6000, 180);
  const guint lm = ld == 90 ? 0 : lt % 6000, om = od == 180 ? 0 : ot % 6000;
  g_snprintf(la, 10, "%02u%02u.%02u%c", ld, lm / 100, lm % 100, lh);
  g_snprintf(lo, 11, "%03u%02u.%02u%c", od, om / 100, om % 100, oh);
}

/* Rust's {:+.1} / {:.N}: printf's own (both round the exact binary value) */
static char *common_comment(const SkimIgateOhfd *ev) {
  char *m = skim_igate_sanitize(ev->mode ? ev->mode : "", 12);
  GString *o = g_string_new(m);
  g_free(m);
  g_string_append_printf(o, " %+.1fdB", ev->snr_db);
  if (ev->has_pwr) { g_string_append_printf(o, " %+ddBm", ev->pwr_dbm); }
  if (fabs(ev->drift) >= 0.05) { g_string_append_printf(o, " %+.1fHz/m", ev->drift); }
  if (isfinite(ev->rf_hz) && ev->rf_hz >= 100000.0) { g_string_append_printf(o, " %.4fMHz", ev->rf_hz / 1e6); }
  return g_string_free(o, FALSE);
}

static gboolean has_grid(const SkimIgateOhfd *ev) { return ev->grid && ev->grid[0] && strcmp(ev->grid, "-"); }

/* the grid trimmed, 8 characters where a 6-character grid has its suffix */
static char *grid_with_suffix(const SkimIgateOhfd *ev) {
  char *g = g_strstrip(g_strdup(ev->grid));
  guint64 suf;
  if (strlen(g) == 6 && ju64(ev->payload, "grid8_suffix", &suf) && suf <= 99) {
    char *x = g_strdup_printf("%s%02u", g, (guint)suf);
    g_free(g);
    return x;
  }
  return g;
}

/* "a b c" + " " + tail, or tail */
static char *extras_then(GPtrArray *ex, const char *tail) {
  if (!ex->len) { return g_strdup(tail); }
  g_ptr_array_add(ex, NULL);
  char *j = g_strjoinv(" ", (char **)ex->pdata);
  char *o = g_strdup_printf("%s %s", j, tail);
  g_free(j);
  return o;
}

char *skim_igate_ohfd_aprs(const SkimIgateOhfd *ev, const char *igate_call) {
  char src[16], igate[16], la[10], lo[11];
  double lat, lon;
  if (!ev || !skim_igate_aprs_call(ev->call, src, sizeof src) || !skim_igate_aprs_call(igate_call, igate, sizeof igate)) {
    return NULL;
  }
  const char *pl = ev->payload;
  char *cmt = common_comment(ev), *info = NULL;
  switch (ev->schema) {
  case 0: {                                              /* a beacon */
    char *t0 = jstr(pl, "tag");
    char *t1 = t0 ? g_strstrip(t0) : NULL;
    char *tag = skim_igate_sanitize(t1 ? t1 : "", 12);
    char *c = tag[0] ? g_strdup_printf("%s %s", tag, cmt) : g_strdup(cmt);
    if (has_grid(ev) && skim_igate_grid_ll(ev->grid, &lat, &lon)) {
      skim_igate_latlon(lat, lon, la, lo);
      info = g_strdup_printf("!%s/%s-%s", la, lo, c);
    } else {
      info = g_strdup_printf(">%s", c);
    }
    g_free(t0);
    g_free(tag);
    g_free(c);
    break;
  }
  case 1: {                                              /* a balloon */
    /* only a fix the frame says is live (v0.7.1): stale, or not said, is no position */
    if (jbool(pl, "gps_live") != 1 || jbool(pl, "gps_stale") == 1 || !has_grid(ev)) { break; }
    char *g = grid_with_suffix(ev);
    const gboolean ok = skim_igate_grid_ll(g, &lat, &lon);
    g_free(g);
    if (!ok) { break; }
    skim_igate_latlon(lat, lon, la, lo);
    char alt[16] = "";
    guint64 m, mv, kt;
    gint64 t;
    if (ju64(pl, "altitude_m", &m)) {
      const double ft = CLAMP(round((double)m * 3.28084), 0.0, 999999.0);
      g_snprintf(alt, sizeof alt, "/A=%06u", (guint)ft);
    }
    GPtrArray *ex = g_ptr_array_new_with_free_func(g_free);
    if (ji64(pl, "temp_c", &t)) { g_ptr_array_add(ex, g_strdup_printf("%" G_GINT64_FORMAT "C", t)); }
    if (ju64(pl, "voltage_mv", &mv)) { g_ptr_array_add(ex, g_strdup_printf("%.2fV", (double)mv / 1000.0)); }
    if (ju64(pl, "speed_kt", &kt)) { g_ptr_array_add(ex, g_strdup_printf("%" G_GUINT64_FORMAT "kt", kt)); }
    char *tail = extras_then(ex, cmt);
    info = g_strdup_printf("!%s/%sO%s %s", la, lo, alt, tail);
    g_free(tail);
    g_ptr_array_unref(ex);
    break;
  }
  case 2: {                                              /* a weather station */
    if (!has_grid(ev) || !skim_igate_grid_ll(ev->grid, &lat, &lon)) { break; }
    skim_igate_latlon(lat, lon, la, lo);
    char wind[8] = "...", temp[8] = "...", hum[4] = "..", baro[8] = ".....", vb[16] = "";
    guint64 kt, h, hp;
    double v, c;
    if (ju64(pl, "wind_kt", &kt)) {
      g_snprintf(wind, sizeof wind, "%03u", (guint)CLAMP(round((double)kt * 1.15078), 0.0, 999.0));
    }
    if (jnum(pl, "temp_c", &c)) {
      const int f = (int)CLAMP(round(c * 9.0 / 5.0 + 32.0), -99.0, 999.0);
      if (f < 0) { g_snprintf(temp, sizeof temp, "-%02d", MIN(-f, 99)); }
      else { g_snprintf(temp, sizeof temp, "%03d", f); }
    }
    if (ju64(pl, "humidity_pct", &h)) {
      if (h >= 100) { g_strlcpy(hum, "00", sizeof hum); }
      else if (h > 0) { g_snprintf(hum, sizeof hum, "%02u", (guint)h); }   /* h00 means 100 %: 0 % unknown */
    }
    if (ju64(pl, "pressure_hpa", &hp)) { g_snprintf(baro, sizeof baro, "%05u", (guint)MIN(hp * 10, 99999)); }
    if (jnum(pl, "voltage_v", &v)) { g_snprintf(vb, sizeof vb, " %.1fV", v); }
    info = g_strdup_printf("!%s/%s_.../%sg...t%sh%sb%s%s %s", la, lo, wind, temp, hum, baro, vb, cmt);
    break;
  }
  case 3: {                                              /* APRS telemetry */
    guint ch[4] = { 0, 0, 0, 0 };
    const char *a = jval(pl, "ch");
    if (a && *a == '[') {
      const char *p = a + 1;
      for (guint i = 0; i < 4 && *p && *p != ']'; i++) {
        while (*p == ' ') { p++; }
        char *end = NULL;
        const double d = g_ascii_strtod(p, &end);
        if (end != p && d >= 0 && d == floor(d)) { ch[i] = (guint)MIN(d, 255.0); }
        p = end && end != p ? end : p + 1;
        while (*p == ' ' || *p == ',') { p++; }
      }
    }
    guint64 db = 0;
    if (!ju64(pl, "digital_bits", &db)) { db = 0; }
    db &= 0x3f;
    char bits[7];
    for (int i = 0; i < 6; i++) { bits[i] = (db >> (5 - i)) & 1 ? '1' : '0'; }
    bits[6] = 0;
    info = g_strdup_printf("T#%03u,%03u,%03u,%03u,%03u,000,%s00", ev->seq, ch[0], ch[1], ch[2], ch[3], bits);
    break;
  }
  case 4: {                                              /* a short text */
    char *t0 = jstr(pl, "text");
    char *t = skim_igate_sanitize(t0 ? t0 : "", 32);
    guint64 cat = 0;
    if (!ju64(pl, "category", &cat)) { cat = 0; }
    info = g_strdup_printf(">%s [c%" G_GUINT64_FORMAT "] %s", cmt, cat, t);
    g_free(t0);
    g_free(t);
    break;
  }
  case 5: {                                              /* a self-spot: where the station is active */
    GString *c = g_string_new(NULL);
    guint64 hz;
    if (ju64(pl, "freq_hz", &hz)) { g_string_append_printf(c, "%.4fMHz ", (double)hz / 1e6); }
    static const struct { const char *k; guint max; } W[] = { { "mode", 12 }, { "activity", 16 } };
    for (guint i = 0; i < G_N_ELEMENTS(W); i++) {
      char *s = jstr(pl, W[i].k);
      if (s && *s) {
        char *t = skim_igate_sanitize(s, W[i].max);
        g_string_append_printf(c, "%s ", t);
        g_free(t);
      }
      g_free(s);
    }
    if (c->len) { g_string_prepend(c, "SPOT "); }
    g_string_append(c, cmt);
    if (has_grid(ev) && skim_igate_grid_ll(ev->grid, &lat, &lon)) {
      skim_igate_latlon(lat, lon, la, lo);
      info = g_strdup_printf("!%s/%s-%s", la, lo, c->str);
    } else {
      info = g_strdup_printf(">%s", c->str);
    }
    g_string_free(c, TRUE);
    break;
  }
  case 6: {                                              /* a precise position, a check-in */
    if (!has_grid(ev)) { break; }
    char *g = g_strstrip(g_strdup(ev->grid));
    const gboolean ok = strlen(g) == 6 && skim_igate_grid_ll(g, &lat, &lon);
    g_free(g);
    if (!ok) { break; }
    double dla = 64.0, dlo = 64.0;
    if (!jnum(pl, "lat_sub7", &dla)) { dla = 64.0; }
    if (!jnum(pl, "lon_sub7", &dlo)) { dlo = 64.0; }
    const double ladj = CLAMP(lat - 1.0 / 48.0 + (dla / 128.0) * (1.0 / 24.0), -90.0, 90.0);
    const double loadj = CLAMP(lon - 1.0 / 24.0 + (dlo / 128.0) * (2.0 / 24.0), -180.0, 180.0);
    skim_igate_latlon(ladj, loadj, la, lo);
    guint64 cd = 0, sp = 0, mv;
    gint64 tc;
    double vv;
    if (!ju64(pl, "course_deg", &cd)) { cd = ju64(pl, "course_deg6", &cd) ? cd * 6 : 0; }
    if (!ju64(pl, "speed_kt", &sp)) { sp = 0; }
    GPtrArray *ex = g_ptr_array_new_with_free_func(g_free);
    char *st = jstr(pl, "check_in_status_label");
    if (st && *st && strcmp(st, "NONE")) { g_ptr_array_add(ex, skim_igate_sanitize(st, 12)); }
    g_free(st);
    if (ji64(pl, "temp_c", &tc)) { g_ptr_array_add(ex, g_strdup_printf("%" G_GINT64_FORMAT "C", tc)); }
    if (jnum(pl, "voltage_v", &vv)) { g_ptr_array_add(ex, g_strdup_printf("%.1fV", vv)); }
    else if (ju64(pl, "voltage_mv", &mv)) { g_ptr_array_add(ex, g_strdup_printf("%.2fV", (double)mv / 1000.0)); }
    char *c = extras_then(ex, cmt);
    info = g_strdup_printf("!%s/%s>%03u/%03u %s", la, lo, (guint)MIN(cd, 360), (guint)MIN(sp, 999), c);
    g_free(c);
    g_ptr_array_unref(ex);
    break;
  }
  case 7: {                                              /* control: an extended call, the call says it */
    char *k = jstr(pl, "kind");
    if (k && !strcmp(k, "extended_call")) { info = g_strdup_printf(">%s %s", src, cmt); }
    g_free(k);                                           /* a page, a sitrep, the rest: not for APRS-IS */
    break;
  }
  default: break;
  }
  g_free(cmt);
  if (!info) { return NULL; }
  char *pk = g_strdup_printf("%s>" SKIM_IGATE_TOCALL_OHF ",qAO,%s:%s", src, igate, info);
  g_free(info);
  return pk;
}

/* Rust's str::trim: Unicode white space both ends (a copy) */
static char *utrim(const char *s, gsize n) {
  const char *a = s, *e = s + n;
  while (a < e) {
    const gunichar c = g_utf8_get_char(a);
    if (!g_unichar_isspace(c)) { break; }
    a = g_utf8_next_char(a);
  }
  while (e > a) {
    const char *p = g_utf8_find_prev_char(a, e);
    if (!p || !g_unichar_isspace(g_utf8_get_char(p))) { break; }
    e = p;
  }
  return g_strndup(a, (gsize)(e - a));
}

char *skim_igate_tnc2(const char *src_call, const guint8 *raw, gsize n, const char *igate_call) {
  char src[16], igate[16];
  if (!skim_igate_aprs_call(src_call, src, sizeof src) || !skim_igate_aprs_call(igate_call, igate, sizeof igate)) {
    return NULL;
  }
  if (!raw || !g_utf8_validate((const char *)raw, (gssize)n, NULL) || memchr(raw, 0, n)) { return NULL; }
  char *t = utrim((const char *)raw, n);
  char *info = skim_igate_sanitize(t, 256);
  g_free(t);
  /* a recognised Data Type Identifier — never a third-party frame (}), never
   * Mic-E (` '): its position is in the AX.25 destination this replaces */
  const char d = info[0];
  const gboolean ok = d && strchr("!/=@>:;)T_$", d) != NULL;
  char *pk = ok ? g_strdup_printf("%s>" SKIM_IGATE_TOCALL_OHF ",qAO,%s:%s", src, igate, info) : NULL;
  g_free(info);
  return pk;
}

/* ---- sondehub.rs --------------------------------------------------------------------- */

static void jnumber(GString *o, const char *key, double v, const char *fmt) {
  char b[G_ASCII_DTOSTR_BUF_SIZE];
  g_string_append_printf(o, ",\"%s\":%s", key, g_ascii_formatd(b, sizeof b, fmt, v));
}

static void jtext(GString *o, const char *key, const char *v, gboolean first) {
  g_string_append_printf(o, "%s\"%s\":\"", first ? "" : ",", key);
  for (const char *p = v ? v : ""; *p; p++) {
    if (*p == '"' || *p == '\\') { g_string_append_c(o, '\\'); }
    if ((guchar)*p >= 0x20) { g_string_append_c(o, *p); }
  }
  g_string_append_c(o, '"');
}

static void iso(char out[24], gint64 t) {
  GDateTime *d = g_date_time_new_from_unix_utc(t);
  char *s = d ? g_date_time_format(d, "%Y-%m-%dT%H:%M:%SZ") : g_strdup("1970-01-01T00:00:00Z");
  g_strlcpy(out, s, 24);
  g_free(s);
  if (d) { g_date_time_unref(d); }
}

gint64 skim_igate_even_sec(gint64 ref, guint even_sec) {
  if (even_sec > 58 || even_sec % 2) { return 0; }
  gint64 d = (gint64)even_sec - (ref % 60 + 60) % 60;
  if (d == 30 || d == -30) { return 0; }        /* two minutes as near as each other */
  if (d > 30) { d -= 60; } else if (d < -30) { d += 60; }
  return ref + d;
}

char *skim_igate_sondehub(const SkimIgateOhfd *ev, const char *uploader, const char *grid4, const char *version,
                          gint64 received, gint64 frame_start) {
  char pc[24], uc[24], tr[24], dt[24];
  guint64 alt, mv, kt, even;
  gint64 tc;
  double lat, lon, ulat, ulon;
  if (!ev || ev->schema != 1 || jbool(ev->payload, "gps_live") != 1 || jbool(ev->payload, "gps_stale") == 1) { return NULL; }
  /* the second the balloon's GPS was read at (v0.7.1): every receiver gives SondeHub
   * the same datetime, so one frame is one point; without it no upload */
  if (!ju64(ev->payload, "gps_even_sec", &even) || even > 58) { return NULL; }
  const gint64 when = skim_igate_even_sec(frame_start > 0 ? frame_start : received, (guint)even);
  if (!when) { return NULL; }
  if (!skim_igate_clean_call(ev->call, pc, sizeof pc) || !skim_igate_clean_call(uploader, uc, sizeof uc)) {
    return NULL;
  }
  if (!ju64(ev->payload, "altitude_m", &alt) || !has_grid(ev)) { return NULL; }
  char *g = grid_with_suffix(ev);
  const gboolean ok = skim_igate_grid_ll(g, &lat, &lon);
  g_free(g);
  if (!ok) { return NULL; }
  iso(tr, received);
  iso(dt, when);
  GString *o = g_string_new("[{");
  jtext(o, "software_name", "IonoSpotter", TRUE);
  jtext(o, "software_version", version, FALSE);
  jtext(o, "uploader_callsign", uc, FALSE);
  /* the station's place: the centre of its 4-character square (Dan, 2026-12-23) —
   * never the locator whole */
  char sq[5] = "";
  if (grid4 && strlen(grid4) >= 4) { memcpy(sq, grid4, 4); }
  if (sq[0] && skim_igate_grid_ll(sq, &ulat, &ulon)) {
    char a[G_ASCII_DTOSTR_BUF_SIZE], b[G_ASCII_DTOSTR_BUF_SIZE];
    g_string_append_printf(o, ",\"uploader_position\":[%s,%s,0.0]", g_ascii_formatd(a, sizeof a, "%.4f", ulat),
                           g_ascii_formatd(b, sizeof b, "%.4f", ulon));
  }
  jnumber(o, "snr", ev->snr_db, "%.1f");
  if (isfinite(ev->rf_hz) && ev->rf_hz >= 100000.0) { jnumber(o, "frequency", ev->rf_hz / 1e6, "%.6f"); }
  jtext(o, "modulation", ev->mode, FALSE);
  jtext(o, "time_received", tr, FALSE);
  jtext(o, "payload_callsign", pc, FALSE);
  jtext(o, "datetime", dt, FALSE);
  jnumber(o, "lat", lat, "%.6f");
  jnumber(o, "lon", lon, "%.6f");
  jnumber(o, "alt", (double)alt, "%.1f");
  g_string_append_printf(o, ",\"frame\":%u", ev->seq);
  if (ji64(ev->payload, "temp_c", &tc)) { g_string_append_printf(o, ",\"temp\":%" G_GINT64_FORMAT, tc); }
  if (ju64(ev->payload, "voltage_mv", &mv)) { jnumber(o, "batt", (double)mv / 1000.0, "%.3f"); }
  if (ju64(ev->payload, "speed_kt", &kt)) { jnumber(o, "vel_h", (double)kt * 0.514444, "%.3f"); }
  g_string_append(o, "}]");
  return g_string_free(o, FALSE);
}

/* ---- JS8 (WIFILT's js8-aprs-gate.js) -------------------------------------------------- */

/* LOCATOR_RE /^[A-R]{2}[0-9]{2}(?:[A-X]{2}(?:[0-9]{2})?)?$/ (upper case) */
static gboolean locator_ok(const char *g) {
  const gsize n = strlen(g);
  if (n != 4 && n != 6 && n != 8) { return FALSE; }
  if (g[0] < 'A' || g[0] > 'R' || g[1] < 'A' || g[1] > 'R' || !g_ascii_isdigit(g[2]) || !g_ascii_isdigit(g[3])) {
    return FALSE;
  }
  if (n >= 6 && (g[4] < 'A' || g[4] > 'X' || g[5] < 'A' || g[5] > 'X')) { return FALSE; }
  return n < 8 || (g_ascii_isdigit(g[6]) && g_ascii_isdigit(g[7]));
}

/* the centre of the cell in thousandths of a minute, integers all the way
 * (gridToThousandths: a half cell is a whole number, ties round half up the
 * same in the JS and here) */
static gboolean grid_aprs_exact(const char *g, char la[10], char lo[11]) {
  static const gint64 LAT_U[4] = { 600000, 60000, 2500, 250 }, LON_U[4] = { 1200000, 120000, 5000, 500 };
  static const gint64 LAT_H[3] = { 30000, 1250, 125 }, LON_H[3] = { 60000, 2500, 250 };
  if (!locator_ok(g)) { return FALSE; }
  gint64 lat = (g[1] - 'A') * LAT_U[0] + (g[3] - '0') * LAT_U[1];
  gint64 lon = (g[0] - 'A') * LON_U[0] + (g[2] - '0') * LON_U[1];
  int lv = 0;
  const gsize n = strlen(g);
  if (n >= 6) {
    lat += (g[5] - 'A') * LAT_U[2];
    lon += (g[4] - 'A') * LON_U[2];
    lv = 1;
  }
  if (n >= 8) {
    lat += (g[7] - '0') * LAT_U[3];
    lon += (g[6] - '0') * LON_U[3];
    lv = 2;
  }
  lat += LAT_H[lv] - 90 * 60 * 1000;
  lon += LON_H[lv] - 180 * 60 * 1000;
  for (int k = 0; k < 2; k++) {
    const gint64 v = k ? lon : lat, a = v < 0 ? -v : v;
    const gint64 deg = a / 60000, hund = (a % 60000 + 5) / 10;
    if (k) {
      g_snprintf(lo, 11, "%03" G_GINT64_FORMAT "%02" G_GINT64_FORMAT ".%02" G_GINT64_FORMAT "%c", deg, hund / 100,
                 hund % 100, v < 0 ? 'W' : 'E');
    } else {
      g_snprintf(la, 10, "%02" G_GINT64_FORMAT "%02" G_GINT64_FORMAT ".%02" G_GINT64_FORMAT "%c", deg, hund / 100,
                 hund % 100, v < 0 ? 'S' : 'N');
    }
  }
  return TRUE;
}

/* CALL_RE of the gate: /^[A-Z0-9]{1,3}[0-9][A-Z0-9]*(?:[/-][A-Z0-9]{1,4})?$/ */
static gboolean js8_call_ok(const char *c) {
  const char *p = c;
  const char *alnum_end = p;
  while (g_ascii_isalnum(*alnum_end) && !g_ascii_islower(*alnum_end)) { alnum_end++; }
  /* the head: 1–3 characters, a digit, then any; try every split of the first run */
  gboolean head = FALSE;
  for (int k = 1; k <= 3 && p + k < alnum_end; k++) {
    if (g_ascii_isdigit(p[k])) { head = TRUE; break; }
  }
  if (!head) { return FALSE; }
  if (!*alnum_end) { return TRUE; }
  if (*alnum_end != '/' && *alnum_end != '-') { return FALSE; }
  const char *s = alnum_end + 1;
  gsize n = 0;
  while (g_ascii_isdigit(s[n]) || (s[n] >= 'A' && s[n] <= 'Z')) { n++; }
  return n >= 1 && n <= 4 && !s[n];
}

/* sourceCall: "/P" has no room in AX.25 — a numeric suffix becomes the SSID */
static void js8_source(const char *from, char *out, gsize n) {
  GString *c = g_string_new(NULL);
  for (const char *p = from; *p; p++) {
    const char u = g_ascii_toupper(*p);
    if (g_ascii_isalnum(u) || u == '/' || u == '-') { g_string_append_c(c, u); }
  }
  char *sl = strchr(c->str, '/');
  if (sl) {
    *sl = 0;
    const char *suf = sl + 1;
    const gsize sn = strlen(suf);
    const gboolean num = sn >= 1 && sn <= 2 && g_ascii_isdigit(suf[0]) && (sn == 1 || g_ascii_isdigit(suf[1]));
    char *x = num ? g_strdup_printf("%s-%s", c->str, suf) : g_strdup(c->str);
    g_string_assign(c, x);
    g_free(x);
  }
  if (c->len > 9) { g_string_truncate(c, 9); }
  g_strlcpy(out, c->str, n);
  g_string_free(c, TRUE);
}

char *skim_igate_js8_grid(const char *from, const char *grid, double freq_hz, double snr_db, const char *igate_call) {
  char src0[24], src[16], igate[16], la[10], lo[11];
  if (!from || !grid) { return NULL; }
  for (const char *p = grid; *p; p++) {          /* a control character: a second packet */
    if ((guchar)*p < 0x20 || *p == 0x7f) { return NULL; }
  }
  /* WIFILT (parseGrids upstream): the first usable locator of the text is
   * the station's own, the rest is conversation */
  char *g = g_ascii_strup(grid, -1);
  char **tok = g_strsplit_set(g, " \t", -1);
  gboolean ok = FALSE;
  for (char **t = tok; *t && !ok; t++) { ok = **t && grid_aprs_exact(*t, la, lo); }
  g_strfreev(tok);
  g_free(g);
  js8_source(from, src0, sizeof src0);
  if (!ok || !skim_igate_aprs_call(src0, src, sizeof src) || !skim_igate_aprs_call(igate_call, igate, sizeof igate)) {
    return NULL;
  }
  GString *c = g_string_new(NULL);
  if (strchr(from, '/')) { g_string_append(c, from); }
  if (freq_hz > 0) { g_string_append_printf(c, "%s%.6fMHz", c->len ? " " : "", freq_hz / 1e6); }
  const long v = lround(isfinite(snr_db) ? snr_db : 0);
  g_string_append_printf(c, "%s%c%02ld" "dB", c->len ? " " : "", v < 0 ? '-' : '+', labs(v));
  if (c->len > 42) { g_string_truncate(c, 42); }
  /* "=": a position without a time, messaging capable; /G the grid square's symbol */
  char *pk = g_strdup_printf("%s>" SKIM_IGATE_TOCALL_JS8 ",qAO,%s:=%s/%sG#JS8 %s", src, igate, la, lo, c->str);
  g_string_free(c, TRUE);
  return pk;
}

/* js8-aprs.js sanitize() as addressee() uses it: upper case, the allowed
 * characters, white space one space, trimmed (ASCII: the frame's text is) */
static char *js8_sanitize(const char *v) {
  static const char ok[] = " .,?!/+@:_'\"()=&$%#*><[]{}|;^`~-";
  GString *o = g_string_new(NULL);
  for (const char *p = v; *p; p++) {
    char c = g_ascii_toupper(*p);
    if (c == '\r' || c == '\n' || c == '\t') { c = ' '; }
    if (!(g_ascii_isalnum(c) || strchr(ok, c))) { continue; }
    if (c == ' ' && (!o->len || o->str[o->len - 1] == ' ')) { continue; }
    g_string_append_c(o, c);
  }
  while (o->len && o->str[o->len - 1] == ' ') { g_string_truncate(o, o->len - 1); }
  return g_string_free(o, FALSE);
}

char *skim_igate_js8_cmd(const char *from, const char *text, const char *igate_call, const char **why) {
  const char *w = NULL;
  char src0[24], src[16], igate[16];
  char *pk = NULL, *f = from ? g_strstrip(g_ascii_strup(from, -1)) : g_strdup("");
  char *t = g_strstrip(g_strdup(text ? text : ""));
  for (const char *p = t; !w && *p; p++) {
    if ((guchar)*p < 0x20 || *p == 0x7f) { w = "control character in the message"; }
  }
  for (const char *p = f; !w && *p; p++) {
    if ((guchar)*p < 0x20 || *p == 0x7f) { w = "control character in the message"; }
  }
  if (!w && (!*f || !js8_call_ok(f))) { w = "sender callsign unusable"; }
  /* :ADDRESSEE:text — the addressee 1–9 characters without a colon */
  const char *c2 = t[0] == ':' ? strchr(t + 1, ':') : NULL;
  if (!w && (!c2 || c2 == t + 1 || c2 - t - 1 > 9 || !c2[1])) { w = "not an APRS message"; }
  if (!w) {
    char *ad0 = g_strndup(t + 1, (gsize)(c2 - t - 1));
    char *ad1 = js8_sanitize(ad0);
    GString *ad = g_string_new(NULL);
    for (const char *p = ad1; *p && ad->len < 9; p++) {
      if (*p != ':') { g_string_append_c(ad, *p); }
    }
    while (ad->len < 9) { g_string_append_c(ad, ' '); }
    char *body = g_strstrip(g_strdup(c2 + 1));
    if (!*body) { w = "empty APRS message"; }
    else if (strlen(body) > 67) { w = "APRS text over 67 characters"; }
    js8_source(f, src0, sizeof src0);
    if (!w && (!skim_igate_aprs_call(src0, src, sizeof src) || !skim_igate_aprs_call(igate_call, igate, sizeof igate))) {
      w = "callsign APRS-IS would drop";
    }
    if (!w) { pk = g_strdup_printf("%s>" SKIM_IGATE_TOCALL_JS8 ",qAO,%s::%s:%s", src, igate, ad->str, body); }
    g_free(ad0);
    g_free(ad1);
    g_string_free(ad, TRUE);
    g_free(body);
  }
  if (why) { *why = w; }
  g_free(f);
  g_free(t);
  return pk;
}

/* ---- ohfd.org (directory.rs; ohfd-org's validate.js) ------------------------------------- */

/* CANONICAL_OHFD_DIALS_HZ (the profiles' TOML, docs/22-ohfd-skimmer-guide.md, US 60 m Ch2/Ch4) */
const SkimIgateOhfdDial SKIM_IGATE_OHFD_DIALS[] = {
  { "160m", 1850000 },  { "80m", 3585000 },   { "60m", 5354000 },   { "60m", 5346500 },
  { "60m", 5371500 },   { "40m", 7044000 },   { "30m", 10145000 },  { "20m", 14085000 },
  { "17m", 18106200 },  { "15m", 21085000 },  { "12m", 24926000 },  { "10m", 28105000 },
  { "6m", 50335000 },   { "4m", 70275000 },   { NULL, 0 },
};

/* canonical_ohfd_band_for_rx_freq(dial, 2600): the receiver's OHFD centre
 * within ±200 Hz of a canonical dial's */
gboolean skim_igate_ohfd_dial(double dial_hz, guint *canon) {
  if (!isfinite(dial_hz) || dial_hz < 0) { return FALSE; }
  const guint64 rx = (guint64)llround(dial_hz) + SKIM_IGATE_OHFD_CENTRE;
  for (const SkimIgateOhfdDial *d = SKIM_IGATE_OHFD_DIALS; d->band; d++) {
    const guint64 c = (guint64)d->hz + SKIM_IGATE_OHFD_CENTRE;
    if ((rx > c ? rx - c : c - rx) <= SKIM_IGATE_OHFD_DIAL_TOL) {
      if (canon) { *canon = d->hz; }
      return TRUE;
    }
  }
  return FALSE;
}

/* is_canonical_ohfd_spot_rf_freq: ±(200 + 200) Hz of a canonical dial + 2600 Hz */
gboolean skim_igate_ohfd_rf(double rf_hz) {
  if (!isfinite(rf_hz) || rf_hz < 1800000.0 || rf_hz > 71000000.0) { return FALSE; }
  const guint64 rf = (guint64)llround(rf_hz);
  for (const SkimIgateOhfdDial *d = SKIM_IGATE_OHFD_DIALS; d->band; d++) {
    const guint64 c = (guint64)d->hz + SKIM_IGATE_OHFD_CENTRE;
    if ((rf > c ? rf - c : c - rf) <= SKIM_IGATE_OHFD_DIAL_TOL + 200) { return TRUE; }
  }
  return FALSE;
}

/* validateCallsign: 3–16 characters, CALLSIGN_RE, no placeholder (the base too) */
gboolean skim_igate_ohfd_call(const char *raw) {
  static const char *const placeholder[] = { "N0CALL", "NOCALL", "MYCALL", "TEST", "CALLSIGN", "XXXX", "W1AW-TEST" };
  if (!raw) { return FALSE; }
  char *s = g_ascii_strup(raw, -1);
  g_strstrip(s);
  const gsize n = strlen(s);
  char base[24];
  g_strlcpy(base, s, sizeof base);
  base[strcspn(base, "-")] = 0;
  gboolean ok = n >= 3 && n <= 16;
  for (guint i = 0; ok && i < G_N_ELEMENTS(placeholder); i++) {
    ok = strcmp(s, placeholder[i]) && strcmp(base, placeholder[i]);
  }
  ok = ok && g_regex_match_simple("^[A-Z0-9]{1,4}[0-9][A-Z0-9]{1,4}(?:/[A-Z0-9]{1,4})?(?:-(?:[0-9]|1[0-5]))?$", s, 0, 0);
  g_free(s);
  return ok;
}

/* normalize_grid as ohfd.org takes it: 4 or 6 characters, "CN85kc" (an 8-character one cut to 6) */
static gboolean ohfd_grid(const char *raw, char out[7]) {
  if (!raw) { return FALSE; }
  while (g_ascii_isspace(*raw)) { raw++; }
  gsize n = 0;
  while (raw[n] && !g_ascii_isspace(raw[n])) { n++; }
  if (n == 8) { n = 6; }
  if (n != 4 && n != 6) { return FALSE; }
  const char f1 = g_ascii_toupper(raw[0]), f2 = g_ascii_toupper(raw[1]);
  if (f1 < 'A' || f1 > 'R' || f2 < 'A' || f2 > 'R' || !g_ascii_isdigit(raw[2]) || !g_ascii_isdigit(raw[3])) { return FALSE; }
  out[0] = f1;
  out[1] = f2;
  out[2] = raw[2];
  out[3] = raw[3];
  out[4] = 0;
  if (n == 6) {
    const char s1 = g_ascii_tolower(raw[4]), s2 = g_ascii_tolower(raw[5]);
    if (s1 < 'a' || s1 > 'x' || s2 < 'a' || s2 > 'x') { return FALSE; }
    out[4] = s1;
    out[5] = s2;
    out[6] = 0;
  }
  return TRUE;
}

char *skim_igate_ohfd_heartbeat(const char *call, const char *grid, const guint *dials, guint n,
                                const char *software, const char *rig, const char *antenna, const char *web_url,
                                guint spots_24h, const char *token) {
  GString *dl = g_string_new(NULL);
  for (guint i = 0; i < n; i++) {
    if (dials[i] >= 1800000 && dials[i] <= 71000000) { g_string_append_printf(dl, "%s%u", dl->len ? "," : "", dials[i]); }
  }
  if (!dl->len) {
    g_string_free(dl, TRUE);
    return NULL;
  }
  GString *o = g_string_new("{");
  jtext(o, "callsign", call, TRUE);
  jtext(o, "grid", grid, FALSE);
  g_string_append_printf(o, ",\"dials_hz\":[%s]", dl->str);
  g_string_free(dl, TRUE);
  jtext(o, "software", software, FALSE);
  if (rig && *rig) { jtext(o, "rig", rig, FALSE); }
  if (antenna && *antenna) { jtext(o, "antenna", antenna, FALSE); }
  if (web_url && *web_url) { jtext(o, "web_url", web_url, FALSE); }
  g_string_append_printf(o, ",\"spots_24h\":%u", spots_24h);
  if (token && *token) { jtext(o, "token", token, FALSE); }
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}

/* format_directory_telemetry: the schema's keys ohfd.org shows (NULL = none) */
static char *ohfd_telemetry(const SkimIgateOhfd *ev) {
  const char *p = ev->payload;
  if (!p || *p != '{') { return NULL; }
  GString *o = g_string_new(NULL);
  gint64 i;
  guint64 u;
  double d;
  int b;
#define TI(k)                                                                   \
  if (ji64(p, k, &i)) { g_string_append_printf(o, ",\"%s\":%" G_GINT64_FORMAT, k, i); }
#define TU(k)                                                                   \
  if (ju64(p, k, &u)) { g_string_append_printf(o, ",\"%s\":%" G_GUINT64_FORMAT, k, u); }
#define TTENTH(k)                                                               \
  if (jnum(p, k, &d)) { jnumber(o, k, round(d * 10.0) / 10.0, "%.1f"); }
#define TTEXT(k)                                                                \
  {                                                                             \
    char *s = jstr(p, k);                                                       \
    if (s && *g_strstrip(s)) { jtext(o, k, s, FALSE); }                         \
    g_free(s);                                                                  \
  }
  switch (ev->schema) {
  case 0: TTEXT("tag"); break;
  case 1:
    TI("altitude_m");
    TI("temp_c");
    if (jnum(p, "voltage_mv", &d)) { jnumber(o, "voltage_v", round(d / 10.0) / 100.0, "%.2f"); }
    TI("speed_kt");
    if ((b = jbool(p, "gps_live")) >= 0) { g_string_append_printf(o, ",\"gps_live\":%s", b ? "true" : "false"); }
    TU("gps_even_sec");
    if (jbool(p, "gps_stale") == 1) { g_string_append(o, ",\"gps_stale\":true"); }
    TU("grid8_suffix");
    break;
  case 2:
    TTENTH("voltage_v");
    TTENTH("temp_c");
    TI("pressure_hpa");
    TI("humidity_pct");
    TI("wind_kt");
    TU("alarm_flags");
    break;
  case 3: {                                     /* "ch": [a,b,c,d] → "channels", the array as it is */
    const char *v = jval(p, "ch");
    const char *e = v && *v == '[' ? strchr(v, ']') : NULL;
    if (e) {
      char *in = g_strndup(v + 1, (gsize)(e - v - 1));
      char **parts = g_strsplit(in, ",", -1);
      g_free(in);
      const guint np = g_strv_length(parts);
      gboolean ok = np == 4;
      for (guint k = 0; ok && k < np; k++) {
        char *x = g_strstrip(parts[k]), *end = NULL;
        g_ascii_strtod(x, &end);
        ok = *x && end && !*end;
      }
      if (ok) { g_string_append_printf(o, ",\"channels\":[%s,%s,%s,%s]", parts[0], parts[1], parts[2], parts[3]); }
      g_strfreev(parts);
    }
    break;
  }
  case 4:
    TU("category");
    TTEXT("text");
    break;
  case 5:
    TU("freq_hz");
    TTEXT("band");
    TTEXT("mode");
    TTEXT("activity");
    TU("activity_ref");
    break;
  case 6: {
    TU("course_deg");
    TI("speed_kt");
    TTENTH("voltage_v");
    TI("temp_c");
    TU("check_in_status");
    char *st = jstr(p, "check_in_status_label");
    if (st && *st && strcmp(st, "NONE")) { jtext(o, "check_in_status_label", st, FALSE); }
    g_free(st);
    TU("lat_sub7");
    TU("lon_sub7");
    break;
  }
  case 7: {
    guint64 sub;
    if (!ju64(p, "sub_id", &sub)) { break; }
    TU("sub_id");
    TTEXT("kind");
    if (sub == 0) {                             /* a page's answer */
      TTEXT("target_call");
      TU("reason");
      TTEXT("reason_label");
    } else if (sub == 1) {                      /* a situation report */
      TU("severity");
      TU("needs_mask");
      TU("headcount_bucket");
      TTENTH("battery_v");
      TU("net_freq_hz");
      TTEXT("net_band");
      TTEXT("net_mode_label");
    } else if (sub == 2) {                      /* an extended call */
      TTEXT("call_suffix");
      TU("caps");
      TU("aux11");
    }
    break;
  }
  default: break;
  }
#undef TI
#undef TU
#undef TTENTH
#undef TTEXT
  if (!o->len) {
    g_string_free(o, TRUE);
    return NULL;
  }
  o->str[0] = '{';                                /* the first ",": the object's brace */
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}

char *skim_igate_ohfd_spot(const SkimIgateOhfd *ev, const char *rx_call, const char *rx_grid, gint64 t) {
  if (!ev || !ev->mode || !(isfinite(ev->rf_hz) && ev->rf_hz >= 1800000.0 && ev->rf_hz <= 71000000.0)) { return NULL; }
  if (!isfinite(ev->snr_db) || ev->snr_db < -45.0 || ev->snr_db > 60.0) { return NULL; }
  if (strcmp(ev->mode, "OHFD30") && strcmp(ev->mode, "OHFD60") && strcmp(ev->mode, "OHFD120")) { return NULL; }
  /* split_callsign_ssid: the call and its SSID apart, both as ohfd.org takes them */
  char *tx = g_ascii_strup(ev->call ? ev->call : "", -1);
  g_strstrip(tx);
  guint ssid = 0;
  char *dash = strrchr(tx, '-');
  if (dash && dash > tx && dash[1]) {
    gboolean dig = TRUE;
    for (const char *x = dash + 1; *x; x++) { dig = dig && g_ascii_isdigit(*x); }
    const guint64 v = dig && strlen(dash + 1) <= 3 ? g_ascii_strtoull(dash + 1, NULL, 10) : 99;
    if (v <= 15) {
      ssid = (guint)v;
      *dash = 0;
    }
  }
  char rx[24], rgrid[7], tgrid[7];
  const gboolean ok = skim_igate_ohfd_call(tx) && !strchr(tx, '-') && skim_igate_clean_call(rx_call, rx, sizeof rx) &&
                      skim_igate_ohfd_call(rx) && ohfd_grid(rx_grid, rgrid);
  if (!ok) {
    g_free(tx);
    return NULL;
  }
  char ts[24];
  iso(ts, t);
  GString *o = g_string_new("{");
  jtext(o, "tx_call", tx, TRUE);
  g_string_append_printf(o, ",\"tx_ssid\":%u", ssid);
  if (ohfd_grid(ev->grid, tgrid)) { jtext(o, "tx_grid", tgrid, FALSE); }
  if (ev->has_pwr && ev->pwr_dbm >= -30 && ev->pwr_dbm <= 60) { g_string_append_printf(o, ",\"tx_pwr_dbm\":%d", ev->pwr_dbm); }
  jtext(o, "tier", ev->mode, FALSE);
  g_string_append_printf(o, ",\"schema_id\":%u", ev->schema & 7u);
  char *tl = ohfd_telemetry(ev);
  if (tl) { g_string_append_printf(o, ",\"telemetry\":%s", tl); }
  g_free(tl);
  jtext(o, "rx_call", rx, FALSE);
  jtext(o, "rx_grid", rgrid, FALSE);
  g_string_append_printf(o, ",\"freq_hz\":%.0f", round(ev->rf_hz));
  jnumber(o, "snr_db", round(ev->snr_db * 10.0) / 10.0, "%.1f");
  jtext(o, "ts_utc", ts, FALSE);
  g_string_append_c(o, '}');
  g_free(tx);
  return g_string_free(o, FALSE);
}

/* ---- the client ------------------------------------------------------------------------ */

#define QUEUE_MAX      256          /* lines waiting; the oldest go first        */
#define TTL_S          300          /* a position later than this is not sent    */
#define SILENCE_S      90           /* the server's keepalives come every ~20 s  */
#define UNVERIFIED_S   120
#define SH_TRIES       5
#define OD_TRIES       3            /* a spot to ohfd.org                         */
#define OD_TTL_S       1800         /* … older is not sent (it takes ±1 h)        */
#define OD_DIALS       16           /* validate.js reads 16 dials at most         */
#define OD_RING        2048

typedef struct {
  char  *s;
  gint64 t;                          /* monotonic µs when queued */
  guint  tries;
  gint64 next;                       /* SondeHub: not before (monotonic µs) */
  SkimIgateSent kind;                /* what it counts as once it went (the count kept) */
  gint64 id;                         /* the frame's, one for all its services; 0 = to this one alone */
} Job;

static void job_free(gpointer p) {
  Job *j = p;
  if (j) {
    g_free(j->s);
    g_free(j);
  }
}

struct _SkimHdIgate {
  gboolean aprs, sh;
  void (*sent)(SkimIgateSent kind, gint64 id, gint64 t, const char *text, gpointer user);
  gpointer sent_user;
  char *call, *pass, *host, *url, *uploader, *grid4, *version;
  guint16 port;
  guint retry, sh_base;              /* s: APRS-IS's next login, SondeHub's first retry */
  GMutex mu;
  GCond cond;
  gboolean stop;
  GCancellable *cancel;
  GThread *ath, *sth;
  GQueue aq, sq;
  GHashTable *seen;                  /* key → monotonic µs sent */
  gint64      js8_t[SKIM_IGATE_JS8_PER_HOUR];   /* JS8 frames gated in the last hour (a ring) */
  guint       js8_h, js8_n;
  /* APRS-IS, under mu */
  const char *astate;                /* connecting | verified | waiting | unverified */
  gint64 asince, alast_t;
  char *aerr, *apeer;
  char alast[16];
  guint64 asent, adropped, aerrors, arefused;
  /* SondeHub */
  gint64 slast_t;
  char *serr;
  char slast[16];
  guint64 ssent, sdropped, serrors;
  /* ohfd.org (o_run's; under mu) */
  gboolean od, od_spots, od_public;
  char *od_url, *od_call, *od_web, *od_rig, *od_ant, *od_token;
  guint od_hb_s, od_qsy_s, od_retry_s, od_sbase;
  GThread *oth;
  GQueue oq;                         /* spots' bodies (Job)                          */
  guint od_dials[OD_DIALS], od_nd;   /* scanned now (canonical, or all for a stand-in) */
  guint od_sent[OD_DIALS], od_ns;    /* … as the last heartbeat named them            */
  gint64 od_hb_last, od_hb_next;     /* monotonic µs: the last one taken; not before  */
  gint64 od_ring[OD_RING];           /* frames for ohfd.org (monotonic µs): spots_24h  */
  guint od_rh, od_rn;
  const char *ostate;                /* starting | online | failed | refused          */
  gint64 osince, ohb_t, olast_t;     /* real s                                         */
  char *oerr;
  char olast[16];
  gboolean oclaimed;
  guint64 ohb, ohb_fail, osent, odeduped, odropped, oskipped, oerrors;
};

/* one went out: counted and kept (no lock held) */
static void went(SkimHdIgate *g, SkimIgateSent kind, const Job *j) {
  if (g->sent) { g->sent(kind, j->id, g_get_real_time() / G_USEC_PER_SEC, j->s, g->sent_user); }
}

static gboolean stopped(SkimHdIgate *g) {
  g_mutex_lock(&g->mu);
  const gboolean s = g->stop;
  g_mutex_unlock(&g->mu);
  return s;
}

static void a_state(SkimHdIgate *g, const char *st) {
  g_mutex_lock(&g->mu);
  if (g->astate != st) { g->asince = g_get_real_time() / G_USEC_PER_SEC; }
  g->astate = st;
  if (!strcmp(st, "verified")) { g_clear_pointer(&g->aerr, g_free); }
  g_mutex_unlock(&g->mu);
}

static void a_fail(SkimHdIgate *g, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void a_fail(SkimHdIgate *g, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char *e = g_strdup_vprintf(fmt, ap);
  va_end(ap);
  g_mutex_lock(&g->mu);
  const gboolean is_new = !g->aerr || strcmp(g->aerr, e) != 0;
  g_free(g->aerr);
  g->aerr = e;
  g->aerrors++;
  const gboolean st = g->stop;
  g_mutex_unlock(&g->mu);
  if (is_new && !st) { g_warning("aprs-is: %s:%u — %s", g->host, g->port, e); }
}

/* the oldest line still young enough (NULL = none), taken off the queue */
static Job *a_take(SkimHdIgate *g) {
  const gint64 now = g_get_monotonic_time();
  g_mutex_lock(&g->mu);
  Job *j;
  while ((j = g_queue_pop_head(&g->aq)) && now - j->t > (gint64)TTL_S * G_USEC_PER_SEC) {
    g->adropped++;
    job_free(j);
  }
  g_mutex_unlock(&g->mu);
  return j;
}

static gboolean write_line(GOutputStream *out, const char *s, GCancellable *c, GError **err) {
  char *w = g_strdup_printf("%s\r\n", s);
  const gboolean ok = g_output_stream_write_all(out, w, strlen(w), NULL, c, err);
  g_free(w);
  return ok;
}

/* One connection: login, wait for logresp, then lines out and keepalives in. */
static void a_session(SkimHdIgate *g, guint *wait) {
  GError *err = NULL;
  GSocketClient *cl = g_socket_client_new();
  g_socket_client_set_timeout(cl, 10);
  GSocketConnection *conn = g_socket_client_connect_to_host(cl, g->host, g->port, g->cancel, &err);
  g_object_unref(cl);
  if (!conn) {
    if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { a_fail(g, "no connection: %s", err->message); }
    g_error_free(err);
    return;
  }
  GSocket *sk = g_socket_connection_get_socket(conn);
  g_socket_set_timeout(sk, 1);
  GInetSocketAddress *pa = G_INET_SOCKET_ADDRESS(g_socket_connection_get_remote_address(conn, NULL));
  if (pa) {
    char *ip = g_inet_address_to_string(g_inet_socket_address_get_address(pa));
    g_mutex_lock(&g->mu);
    g_free(g->apeer);
    g->apeer = ip;
    g_mutex_unlock(&g->mu);
    g_object_unref(pa);
  }
  GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(conn));
  GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(conn));
  char *login = skim_igate_login(g->call, g->pass, g->version);
  gboolean alive = g_output_stream_write_all(out, login, strlen(login), NULL, g->cancel, &err);
  g_free(login);
  gint64 now = g_get_monotonic_time(), t0 = now, last_rx = now;
  gboolean verified = FALSE;
  guint lines = 0;
  GString *ln = g_string_new(NULL);
  char buf[2048];
  while (alive && !stopped(g)) {
    const gssize r = g_input_stream_read(in, buf, sizeof buf, g->cancel, &err);
    now = g_get_monotonic_time();
    if (r < 0 && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
      g_clear_error(&err);
    } else if (r < 0) {
      break;
    } else if (r == 0) {
      a_fail(g, verified ? "the server closed the connection" : "the server closed the connection before # logresp");
      break;
    } else {
      last_rx = now;
      for (gssize i = 0; i < r && alive; i++) {      /* lines of 512 B at most: the rest dropped */
        if (buf[i] == '\n') {
          if (!verified && g_str_has_prefix(ln->str, "# logresp ")) {
            if (strstr(ln->str, " unverified")) {
              a_fail(g, "the server took the login unverified — the passcode does not match %s", g->call);
              a_state(g, "unverified");
              *wait = UNVERIFIED_S;
              alive = FALSE;
            } else {
              verified = TRUE;
              a_state(g, "verified");
              g_message("aprs-is: logged in as %s at %s:%u, verified", g->call, g->host, g->port);
            }
          } else if (!verified && ++lines >= 8) {
            a_fail(g, "no # logresp after the login");
            alive = FALSE;
          }
          g_string_truncate(ln, 0);
        } else if (buf[i] != '\r' && ln->len < 512) {
          g_string_append_c(ln, buf[i]);
        }
      }
    }
    if (!alive) { break; }
    if (!verified && now - t0 > 15 * G_USEC_PER_SEC) {
      a_fail(g, "no # logresp in 15 s (is it an APRS-IS server?)");
      break;
    }
    if (now - last_rx > (gint64)SILENCE_S * G_USEC_PER_SEC) {
      a_fail(g, "the server went silent for %d s", SILENCE_S);
      break;
    }
    if (!verified) { continue; }
    for (Job *j; alive && (j = a_take(g)); ) {
      if (write_line(out, j->s, g->cancel, &err)) {
        g_mutex_lock(&g->mu);
        g->asent++;
        g->alast_t = g_get_real_time() / G_USEC_PER_SEC;
        const char *gt = strchr(j->s, '>');
        g_strlcpy(g->alast, j->s, MIN(sizeof g->alast, gt ? (gsize)(gt - j->s) + 1 : sizeof g->alast));
        g_mutex_unlock(&g->mu);
        went(g, j->kind, j);
        job_free(j);
      } else {                                     /* back to the head: the next login sends it */
        g_mutex_lock(&g->mu);
        g_queue_push_head(&g->aq, j);
        g_mutex_unlock(&g->mu);
        alive = FALSE;
      }
    }
  }
  if (err) {
    if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { a_fail(g, "%s", err->message); }
    g_clear_error(&err);
  }
  g_string_free(ln, TRUE);
  g_io_stream_close(G_IO_STREAM(conn), NULL, NULL);
  g_object_unref(conn);
  if (verified) { *wait = g->retry; }
}

static gpointer a_run(gpointer user) {
  SkimHdIgate *g = user;
  while (!stopped(g)) {
    a_state(g, "connecting");
    guint wait = g->retry;
    a_session(g, &wait);
    if (stopped(g)) { break; }
    g_mutex_lock(&g->mu);
    if (strcmp(g->astate, "unverified")) {
      if (g->astate != (const char *)"waiting") { g->asince = g_get_real_time() / G_USEC_PER_SEC; }
      g->astate = "waiting";
    }
    const gint64 end = g_get_monotonic_time() + (gint64)wait * G_USEC_PER_SEC;
    while (!g->stop && g_cond_wait_until(&g->cond, &g->mu, end)) { }
    g_mutex_unlock(&g->mu);
  }
  return NULL;
}

static void s_fail(SkimHdIgate *g, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void s_fail(SkimHdIgate *g, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char *e = g_strdup_vprintf(fmt, ap);
  va_end(ap);
  g_mutex_lock(&g->mu);
  const gboolean is_new = !g->serr || strcmp(g->serr, e) != 0;
  g_free(g->serr);
  g->serr = e;
  g->serrors++;
  g_mutex_unlock(&g->mu);
  if (is_new) { g_warning("sondehub: %s", e); }
}

static gpointer s_run(gpointer user) {
  SkimHdIgate *g = user;
  GMainContext *ctx = g_main_context_new();                /* libsoup's sync calls run here */
  g_main_context_push_thread_default(ctx);
  char *ua = g_strdup_printf("%s", g->version);
  SoupSession *ss = soup_session_new_with_options("timeout", 20, "idle-timeout", 60, "user-agent", ua, NULL);
  g_free(ua);
  for (;;) {
    g_mutex_lock(&g->mu);
    Job *j = NULL;
    while (!g->stop) {
      const gint64 now = g_get_monotonic_time();
      j = g_queue_peek_head(&g->sq);
      if (j && j->next <= now) {
        g_queue_pop_head(&g->sq);
        break;
      }
      const gint64 until = j ? j->next : now + 60 * G_USEC_PER_SEC;
      j = NULL;
      g_cond_wait_until(&g->cond, &g->mu, until);
    }
    const gboolean st = g->stop;
    g_mutex_unlock(&g->mu);
    if (st) {
      job_free(j);
      break;
    }
    SoupMessage *m = soup_message_new("PUT", g->url);
    if (!m) {
      s_fail(g, "\"%s\" is no URL", g->url);
      job_free(j);
      continue;
    }
    GBytes *b = g_bytes_new(j->s, strlen(j->s));
    soup_message_set_request_body_from_bytes(m, "application/json", b);
    g_bytes_unref(b);
    GError *e = NULL;
    GBytes *reply = soup_session_send_and_read(ss, m, g->cancel, &e);
    const guint code = soup_message_get_status(m);
    g_object_unref(m);
    if (reply) { g_bytes_unref(reply); }
    if (reply && code >= 200 && code < 300) {
      g_mutex_lock(&g->mu);
      g->ssent++;
      g->slast_t = g_get_real_time() / G_USEC_PER_SEC;
      const char *pc = strstr(j->s, "\"payload_callsign\":\"");
      if (pc) {
        pc += 20;
        const char *q = strchr(pc, '"');
        g_strlcpy(g->slast, pc, MIN(sizeof g->slast, q ? (gsize)(q - pc) + 1 : sizeof g->slast));
      }
      g_clear_pointer(&g->serr, g_free);
      g_mutex_unlock(&g->mu);
      went(g, j->kind, j);
      job_free(j);
      continue;
    }
    if (e && g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      g_clear_error(&e);
      job_free(j);
      break;
    }
    const gboolean refused = reply && code >= 400 && code < 500;   /* it will not do better */
    if (e) { s_fail(g, "%s", e->message); } else { s_fail(g, "SondeHub answered HTTP %u", code); }
    g_clear_error(&e);
    g_mutex_lock(&g->mu);
    if (refused || ++j->tries >= SH_TRIES) {
      g->sdropped++;
      job_free(j);
    } else {
      j->next = g_get_monotonic_time() + (gint64)(g->sh_base << (j->tries - 1)) * G_USEC_PER_SEC;   /* 15, 30, 60, 120 s */
      g_queue_push_head(&g->sq, j);
    }
    g_mutex_unlock(&g->mu);
  }
  g_object_unref(ss);
  g_main_context_pop_thread_default(ctx);
  g_main_context_unref(ctx);
  return NULL;
}

/* ---- ohfd.org: the heartbeat and the spots, one thread -------------------------------- */

static void o_fail(SkimHdIgate *g, const char *st, const char *fmt, ...) G_GNUC_PRINTF(3, 4);
static void o_fail(SkimHdIgate *g, const char *st, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char *e = g_strdup_vprintf(fmt, ap);
  va_end(ap);
  g_mutex_lock(&g->mu);
  const gboolean is_new = !g->oerr || strcmp(g->oerr, e) != 0;
  g_free(g->oerr);
  g->oerr = e;
  g->oerrors++;
  if (st) {
    if (g_strcmp0(g->ostate, st) != 0) { g->osince = g_get_real_time() / G_USEC_PER_SEC; }
    g->ostate = st;
  }
  g_mutex_unlock(&g->mu);
  if (is_new) { g_warning("ohfd.org: %s", e); }
}

/* POST a JSON body: the HTTP status (0 = no answer, *err why), *reply its body */
static guint o_post(SkimHdIgate *g, SoupSession *ss, const char *url, const char *body, char **reply, char **err) {
  *reply = NULL;
  *err = NULL;
  SoupMessage *m = soup_message_new("POST", url);
  if (!m) {
    *err = g_strdup_printf("\"%s\" is no URL", url);
    return 0;
  }
  GBytes *b = g_bytes_new(body, strlen(body));
  soup_message_set_request_body_from_bytes(m, "application/json", b);
  g_bytes_unref(b);
  GError *e = NULL;
  GBytes *r = soup_session_send_and_read(ss, m, g->cancel, &e);
  const guint code = r ? soup_message_get_status(m) : 0;
  g_object_unref(m);
  if (r) {
    *reply = g_strndup(g_bytes_get_data(r, NULL), MIN(g_bytes_get_size(r), 4096));
    g_bytes_unref(r);
  }
  if (e) {
    *err = g_strdup(e->message);
    g_error_free(e);
  }
  return code;
}

/* the server's words for a refusal ({"ok":false,"error":"…"}), else the code */
static char *o_why(guint code, const char *reply) {
  char *w = reply && *reply == '{' ? jstr(reply, "error") : NULL;
  char *s = w ? skim_igate_sanitize(w, 160) : NULL;
  char *o = s && *s ? g_strdup_printf("HTTP %u: %s", code, s) : g_strdup_printf("HTTP %u", code);
  g_free(w);
  g_free(s);
  return o;
}

static guint o_spots24(SkimHdIgate *g) {           /* lock held */
  const gint64 day = g_get_monotonic_time() - (gint64)86400 * G_USEC_PER_SEC;
  while (g->od_rn && g->od_ring[g->od_rh] < day) {
    g->od_rh = (g->od_rh + 1) % OD_RING;
    g->od_rn--;
  }
  return g->od_rn;
}

static gboolean o_same(const guint *a, guint na, const guint *b, guint nb) {
  if (na != nb) { return FALSE; }
  for (guint i = 0; i < na; i++) {
    if (a[i] != b[i]) { return FALSE; }
  }
  return TRUE;
}

static gpointer o_run(gpointer user) {
  SkimHdIgate *g = user;
  GMainContext *ctx = g_main_context_new();
  g_main_context_push_thread_default(ctx);
  SoupSession *ss = soup_session_new_with_options("timeout", 20, "idle-timeout", 60, "user-agent", g->version, NULL);
  char *hb_url = g_strdup_printf("%s/api/v1/heartbeat", g->od_url), *sp_url = g_strdup_printf("%s/api/v1/spot", g->od_url);
  for (;;) {
    char *hb = NULL;
    guint dials[OD_DIALS], nd = 0;
    Job *j = NULL;
    g_mutex_lock(&g->mu);
    while (!g->stop) {
      const gint64 now = g_get_monotonic_time();
      /* the heartbeat: at once, then every interval, a new set of dials after QSY_S */
      gint64 hb_at = G_MAXINT64;
      if (g->od_nd) {
        if (!g->od_hb_last) {
          hb_at = g->od_hb_next;
        } else {
          gint64 at = g->od_hb_last + (gint64)g->od_hb_s * G_USEC_PER_SEC;
          if (!o_same(g->od_dials, g->od_nd, g->od_sent, g->od_ns)) {
            at = MIN(at, g->od_hb_last + (gint64)g->od_qsy_s * G_USEC_PER_SEC);
          }
          hb_at = MAX(at, g->od_hb_next);
        }
      }
      if (hb_at <= now) {
        nd = g->od_nd;
        memcpy(dials, g->od_dials, nd * sizeof *dials);
        hb = skim_igate_ohfd_heartbeat(g->od_call, g->grid4, dials, nd, g->version, g->od_rig, g->od_ant, g->od_web,
                                       o_spots24(g), g->od_token);
        if (hb) { break; }
        g->od_hb_next = now + (gint64)g->od_hb_s * G_USEC_PER_SEC;
        continue;
      }
      while ((j = g_queue_peek_head(&g->oq)) && now - j->t > (gint64)OD_TTL_S * G_USEC_PER_SEC) {
        g_queue_pop_head(&g->oq);
        g->odropped++;
        job_free(j);
      }
      if (j && j->next <= now) {
        g_queue_pop_head(&g->oq);
        break;
      }
      gint64 until = j ? j->next : now + 60 * G_USEC_PER_SEC;
      until = MIN(until, hb_at);
      j = NULL;
      g_cond_wait_until(&g->cond, &g->mu, until);
    }
    const gboolean st = g->stop;
    g_mutex_unlock(&g->mu);
    if (st) {
      g_free(hb);
      job_free(j);
      break;
    }
    char *reply = NULL, *err = NULL;
    if (hb) {
      const guint code = o_post(g, ss, hb_url, hb, &reply, &err);
      g_free(hb);
      const gint64 now = g_get_monotonic_time();
      if (code >= 200 && code < 300) {
        g_mutex_lock(&g->mu);
        const gboolean first = !g->ohb;
        g->ohb++;
        g->od_hb_last = now;
        g->od_hb_next = 0;
        memcpy(g->od_sent, dials, nd * sizeof *dials);
        g->od_ns = nd;
        g->ohb_t = g_get_real_time() / G_USEC_PER_SEC;
        if (g_strcmp0(g->ostate, "online") != 0) { g->osince = g->ohb_t; }
        g->ostate = "online";
        g->oclaimed = jbool(reply, "claimed") == 1;
        g_clear_pointer(&g->oerr, g_free);
        g_mutex_unlock(&g->mu);
        if (first) { g_message("ohfd.org: %s listed online (%u dial%s)", g->od_call, nd, nd == 1 ? "" : "s"); }
      } else if (code && code >= 400 && code < 500 && code != 429) {
        char *w = o_why(code, reply);           /* it will not do better: the next one at the interval */
        g_mutex_lock(&g->mu);
        g->ohb_fail++;
        g->od_hb_last = now;
        memcpy(g->od_sent, dials, nd * sizeof *dials);
        g->od_ns = nd;
        g_mutex_unlock(&g->mu);
        o_fail(g, "refused", "the heartbeat refused — %s", w);
        g_free(w);
      } else if (!(err && g_cancellable_is_cancelled(g->cancel))) {
        char *w = code ? o_why(code, reply) : g_strdup(err ? err : "no answer");
        g_mutex_lock(&g->mu);
        g->ohb_fail++;
        g->od_hb_next = now + (gint64)g->od_retry_s * G_USEC_PER_SEC;
        g_mutex_unlock(&g->mu);
        o_fail(g, "failed", "the heartbeat — %s", w);
        g_free(w);
      }
    } else {
      const guint code = o_post(g, ss, sp_url, j->s, &reply, &err);
      if (code >= 200 && code < 300) {
        const gboolean had = jbool(reply, "deduped") == 1;
        g_mutex_lock(&g->mu);
        if (had) { g->odeduped++; } else { g->osent++; }
        g->olast_t = g_get_real_time() / G_USEC_PER_SEC;
        char *tc = jstr(j->s, "tx_call");
        g_strlcpy(g->olast, tc ? tc : "", sizeof g->olast);
        g_free(tc);
        g_mutex_unlock(&g->mu);
        went(g, had ? SKIM_IGATE_SENT_OHFD_HAD : SKIM_IGATE_SENT_OHFD, j);
        job_free(j);
      } else if (err && g_cancellable_is_cancelled(g->cancel)) {
        job_free(j);
      } else {
        const gboolean refused = code >= 400 && code < 500 && code != 429;
        char *w = code ? o_why(code, reply) : g_strdup(err ? err : "no answer");
        o_fail(g, NULL, "a spot %s — %s", refused || j->tries + 1 >= OD_TRIES ? "dropped" : "to be tried again", w);
        g_free(w);
        g_mutex_lock(&g->mu);
        if (refused || ++j->tries >= OD_TRIES) {
          g->odropped++;
          job_free(j);
        } else {                                  /* 15, 30 s; a 429 after its minute */
          const guint wait = code == 429 ? MAX(g->od_sbase, 60u) : g->od_sbase << (j->tries - 1);
          j->next = g_get_monotonic_time() + (gint64)wait * G_USEC_PER_SEC;
          g_queue_push_head(&g->oq, j);
        }
        g_mutex_unlock(&g->mu);
      }
    }
    g_free(reply);
    g_free(err);
  }
  g_free(hb_url);
  g_free(sp_url);
  g_object_unref(ss);
  g_main_context_pop_thread_default(ctx);
  g_main_context_unref(ctx);
  return NULL;
}

SkimHdIgate *skim_hd_igate_new(const SkimHdIgateConfig *c) {
  SkimHdIgate *g = g_new0(SkimHdIgate, 1);
  g->call = g_ascii_strup(c->call ? c->call : "", -1);
  g->pass = g_strdup(c->passcode ? c->passcode : "");
  g->version = g_strdup(c->version ? c->version : "IonoSpotter");
  g->url = g_strdup(c->sondehub_url && *c->sondehub_url ? c->sondehub_url : SKIM_IGATE_SONDEHUB);
  g->uploader = g_strdup(c->uploader ? c->uploader : "");
  g->grid4 = g_strndup(c->grid4 ? c->grid4 : "", 4);
  g->sent = c->sent;
  g->sent_user = c->sent_user;
  g->retry = c->retry_s ? c->retry_s : 30;
  g->sh_base = c->retry_s ? c->retry_s : 15;
  GNetworkAddress *na = c->server && *c->server
      ? G_NETWORK_ADDRESS(g_network_address_parse(c->server, SKIM_IGATE_APRS_PORT, NULL)) : NULL;
  g->host = g_strdup(na ? g_network_address_get_hostname(na) : SKIM_IGATE_APRS_HOST);
  g->port = na ? g_network_address_get_port(na) : SKIM_IGATE_APRS_PORT;
  g_clear_object(&na);
  g_mutex_init(&g->mu);
  g_cond_init(&g->cond);
  g_queue_init(&g->aq);
  g_queue_init(&g->sq);
  g->seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  g->cancel = g_cancellable_new();
  g->astate = "connecting";
  g->asince = g_get_real_time() / G_USEC_PER_SEC;
  /* the passcode is the call's (config.c checks it; a stand-in server may not) */
  g->aprs = c->aprs && g->call[0];
  g->sh = c->sondehub && g->uploader[0];
  /* ohfd.org: a base it takes, the station's call and its square */
  char ou[512];
  g_queue_init(&g->oq);
  g->ostate = "starting";
  g->osince = g->asince;
  g->od = c->ohfd && skim_igate_ohfd_url(c->ohfd_url && *c->ohfd_url ? c->ohfd_url : SKIM_IGATE_OHFD_URL, ou, sizeof ou) &&
          c->ohfd_call && *c->ohfd_call && strlen(g->grid4) == 4;
  if (g->od) {
    g->od_url = g_strdup(ou);
    g->od_public = skim_igate_ohfd_public(ou);
    g->od_call = g_ascii_strup(c->ohfd_call, -1);
    g_strstrip(g->od_call);
    g->od_web = g_strdup(c->ohfd_web_url && skim_igate_ohfd_web_url(c->ohfd_web_url) ? c->ohfd_web_url : "");
    g_strstrip(g->od_web);
    g->od_rig = skim_igate_sanitize(c->ohfd_rig ? c->ohfd_rig : "", 64);
    g->od_ant = skim_igate_sanitize(c->ohfd_antenna ? c->ohfd_antenna : "", 64);
    g->od_token = g_strdup(c->ohfd_token && strlen(c->ohfd_token) >= 8 && strlen(c->ohfd_token) <= 128 ? c->ohfd_token : "");
    g->od_spots = c->ohfd_spots;
    g->od_hb_s = c->ohfd_hb_s ? c->ohfd_hb_s : SKIM_IGATE_OHFD_HB_S;
    g->od_qsy_s = MIN((guint)SKIM_IGATE_OHFD_QSY_S, g->od_hb_s);
    g->od_retry_s = c->retry_s ? c->retry_s : SKIM_IGATE_OHFD_RETRY_S;
    g->od_sbase = c->retry_s ? c->retry_s : 15;
  }
  if (g->aprs) { g->ath = g_thread_new("skim-aprsis", a_run, g); }
  if (g->sh) { g->sth = g_thread_new("skim-sondehub", s_run, g); }
  if (g->od) { g->oth = g_thread_new("skim-ohfd", o_run, g); }
  return g;
}

void skim_hd_igate_free(SkimHdIgate *g) {
  if (!g) { return; }
  g_mutex_lock(&g->mu);
  g->stop = TRUE;
  g_cond_broadcast(&g->cond);
  g_mutex_unlock(&g->mu);
  g_cancellable_cancel(g->cancel);
  if (g->ath) { g_thread_join(g->ath); }
  if (g->sth) { g_thread_join(g->sth); }
  if (g->oth) { g_thread_join(g->oth); }
  g_queue_clear_full(&g->aq, job_free);
  g_queue_clear_full(&g->sq, job_free);
  g_queue_clear_full(&g->oq, job_free);
  g_hash_table_unref(g->seen);
  g_object_unref(g->cancel);
  g_mutex_clear(&g->mu);
  g_cond_clear(&g->cond);
  g_free(g->call);
  g_free(g->pass);
  g_free(g->host);
  g_free(g->url);
  g_free(g->uploader);
  g_free(g->grid4);
  g_free(g->version);
  g_free(g->aerr);
  g_free(g->apeer);
  g_free(g->serr);
  g_free(g->od_url);
  g_free(g->od_call);
  g_free(g->od_web);
  g_free(g->od_rig);
  g_free(g->od_ant);
  if (g->od_token) { memset(g->od_token, 0, strlen(g->od_token)); }
  g_free(g->od_token);
  g_free(g->oerr);
  g_free(g);
}

/* once a key in SKIM_IGATE_DEDUP_S (under mu): TRUE = new, now marked */
static gboolean fresh_for(SkimHdIgate *g, char *key, gint64 window_s);
static gboolean fresh(SkimHdIgate *g, char *key) { return fresh_for(g, key, SKIM_IGATE_DEDUP_S); }

static gboolean fresh_for(SkimHdIgate *g, char *key, gint64 window_s) {
  const gint64 now = g_get_monotonic_time();
  if (g_hash_table_size(g->seen) > 2048) {
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, g->seen);
    while (g_hash_table_iter_next(&it, &k, &v)) {
      if (now - *(gint64 *)v >= (gint64)SKIM_IGATE_JS8_DEDUP_S * G_USEC_PER_SEC) { g_hash_table_iter_remove(&it); }
    }
  }
  gint64 *t = g_hash_table_lookup(g->seen, key);
  if (t && now - *t < window_s * G_USEC_PER_SEC) {
    g_free(key);
    return FALSE;
  }
  gint64 *nt = g_new(gint64, 1);
  *nt = now;
  g_hash_table_replace(g->seen, key, nt);
  return TRUE;
}

static void push(SkimHdIgate *g, GQueue *q, char *line, SkimIgateSent kind, gint64 id, guint64 *dropped) {
  Job *j = g_new0(Job, 1);
  j->s = line;
  j->kind = kind;
  j->id = id;
  j->t = g_get_monotonic_time();
  g_queue_push_tail(q, j);
  while (g_queue_get_length(q) > QUEUE_MAX) {
    job_free(g_queue_pop_head(q));
    (*dropped)++;
  }
  g_cond_broadcast(&g->cond);
}

void skim_hd_igate_ohfd(SkimHdIgate *g, const SkimIgateOhfd *ev, const char *band, gint64 frame_start,
                        guint sinks) {
  if (!g || !ev) { return; }
  char *up = g_ascii_strup(ev->call ? ev->call : "", -1);
  const gint64 id = g_get_real_time();         /* one message, whichever services take it */
  if (g->aprs && (sinks & SKIM_IGATE_TO_APRS)) {
    char *pk = skim_igate_ohfd_aprs(ev, g->call);
    g_mutex_lock(&g->mu);
    if (!pk) {
      g->arefused++;
    } else if (fresh(g, g_strdup_printf("a|%s|%u|%u|%s", up, ev->schema, ev->seq, band ? band : ""))) {
      push(g, &g->aq, pk, SKIM_IGATE_SENT_APRS_OHF, id, &g->adropped);
      pk = NULL;
    }
    g_mutex_unlock(&g->mu);
    g_free(pk);
  }
  if (g->sh && (sinks & SKIM_IGATE_TO_SONDEHUB) && ev->schema == 1) {
    char *body = skim_igate_sondehub(ev, g->uploader, g->grid4, g->version, g_get_real_time() / G_USEC_PER_SEC,
                                     frame_start);
    g_mutex_lock(&g->mu);
    if (body && fresh(g, g_strdup_printf("s|%s|%u|%u|%s", up, ev->schema, ev->seq, band ? band : ""))) {
      push(g, &g->sq, body, SKIM_IGATE_SENT_SONDEHUB, id, &g->sdropped);
      body = NULL;
    }
    g_mutex_unlock(&g->mu);
    g_free(body);
  }
  /* ohfd.org: from a canonical frequency only (to ohfd.org itself, as upstream),
   * never this station's own frame back; a spot it would refuse is skipped */
  if (g->od && (sinks & SKIM_IGATE_TO_OHFD) && !skim_igate_same_base(ev->call, g->od_call)) {
    const gint64 t = frame_start > 0 ? frame_start : g_get_real_time() / G_USEC_PER_SEC;
    char *body = !g->od_public || skim_igate_ohfd_rf(ev->rf_hz) ? skim_igate_ohfd_spot(ev, g->od_call, g->grid4, t) : NULL;
    g_mutex_lock(&g->mu);
    if (!body) {
      g->oskipped++;
    } else if (fresh(g, g_strdup_printf("o|%s|%s|%" G_GINT64_FORMAT, up, ev->mode ? ev->mode : "", t / 30))) {
      if (g->od_rn == OD_RING) {                 /* the oldest out: the count stays a day's at most */
        g->od_rh = (g->od_rh + 1) % OD_RING;
        g->od_rn--;
      }
      g->od_ring[(g->od_rh + g->od_rn++) % OD_RING] = g_get_monotonic_time();
      if (g->od_spots) {                         /* else heartbeats only: counted, not sent */
        push(g, &g->oq, body, SKIM_IGATE_SENT_OHFD, id, &g->odropped);
        body = NULL;
      }
    }
    g_mutex_unlock(&g->mu);
    g_free(body);
  }
  g_free(up);
}

static int cmp_u(gconstpointer a, gconstpointer b) {
  const guint x = *(const guint *)a, y = *(const guint *)b;
  return x < y ? -1 : x > y;
}

void skim_hd_igate_ohfd_dials(SkimHdIgate *g, const double *dials, guint n) {
  if (!g || !g->od) { return; }
  guint d[OD_DIALS], nd = 0;
  for (guint i = 0; i < n && nd < OD_DIALS; i++) {
    guint hz = 0;
    if (g->od_public ? !skim_igate_ohfd_dial(dials[i], &hz) : !(isfinite(dials[i]) && dials[i] >= 1800000.0 &&
                                                                 dials[i] <= 71000000.0)) {
      continue;
    }
    if (!g->od_public) { hz = (guint)llround(dials[i]); }
    gboolean dup = FALSE;
    for (guint k = 0; k < nd; k++) { dup = dup || d[k] == hz; }
    if (!dup) { d[nd++] = hz; }
  }
  qsort(d, nd, sizeof *d, cmp_u);
  g_mutex_lock(&g->mu);
  if (!o_same(d, nd, g->od_dials, g->od_nd)) {
    memcpy(g->od_dials, d, nd * sizeof *d);
    g->od_nd = nd;
    g_cond_broadcast(&g->cond);
  }
  g_mutex_unlock(&g->mu);
}

void skim_hd_igate_tnc2(SkimHdIgate *g, const char *src, const guint8 *info, gsize n) {
  if (!g || !g->aprs || skim_igate_same_base(src, g->call)) { return; }   /* our own frame back */
  char *pk = skim_igate_tnc2(src, info, n, g->call);
  g_mutex_lock(&g->mu);
  if (!pk) {
    g->arefused++;
  } else {
    char *up = g_ascii_strup(src, -1);
    char *key = g_strdup_printf("t|%s|%.*s", up, (int)MIN(n, 300), (const char *)info);
    g_free(up);
    if (fresh(g, key)) {
      push(g, &g->aq, pk, SKIM_IGATE_SENT_APRS_OHF, 0, &g->adropped);
      pk = NULL;
    }
  }
  g_mutex_unlock(&g->mu);
  g_free(pk);
}

/* WIFILT's hourly cap of JS8 frames gated (lock held) */
static gboolean js8_hour_ok(SkimHdIgate *g) {
  const gint64 now = g_get_monotonic_time();
  while (g->js8_n && now - g->js8_t[g->js8_h] >= (gint64)3600 * G_USEC_PER_SEC) {
    g->js8_h = (g->js8_h + 1) % SKIM_IGATE_JS8_PER_HOUR;
    g->js8_n--;
  }
  return g->js8_n < SKIM_IGATE_JS8_PER_HOUR;
}
static void js8_hour_add(SkimHdIgate *g) {
  g->js8_t[(g->js8_h + g->js8_n) % SKIM_IGATE_JS8_PER_HOUR] = g_get_monotonic_time();
  g->js8_n++;
}

void skim_hd_igate_js8_grid(SkimHdIgate *g, const char *from, const char *grid, double freq_hz, double snr_db) {
  if (!g || !g->aprs || skim_igate_same_base(from, g->call)) { return; }
  char *pk = skim_igate_js8_grid(from, grid, freq_hz, snr_db, g->call);
  g_mutex_lock(&g->mu);
  if (!pk) {
    g->arefused++;
  } else {
    char *up = g_ascii_strup(from, -1);
    const char *eq = strchr(pk, '=');            /* the position itself: the grid used */
    /* WIFILT: the same station with the same content once in 10 minutes, 30 an hour */
    char *key = g_strdup_printf("j|%s|grid|%.19s", up, eq ? eq : pk);
    if (!js8_hour_ok(g)) {
      g->arefused++;
      g_free(key);
    } else if (fresh_for(g, key, SKIM_IGATE_JS8_DEDUP_S)) {
      js8_hour_add(g);
      push(g, &g->aq, pk, SKIM_IGATE_SENT_APRS_JS8, 0, &g->adropped);
      pk = NULL;
    }
    g_free(up);
  }
  g_mutex_unlock(&g->mu);
  g_free(pk);
}

void skim_hd_igate_js8_cmd(SkimHdIgate *g, const char *from, const char *text) {
  if (!g || !g->aprs || skim_igate_same_base(from, g->call)) { return; }
  const char *why = NULL;
  char *pk = skim_igate_js8_cmd(from, text, g->call, &why);
  g_mutex_lock(&g->mu);
  if (!pk) {
    g->arefused++;
  } else {
    char *up = g_ascii_strup(from, -1);
    const char *colon = strstr(pk, "::");
    char *key = g_strdup_printf("j|%s|cmd|%s", up, colon ? colon : pk);
    if (!js8_hour_ok(g)) {
      g->arefused++;
      g_free(key);
    } else if (fresh_for(g, key, SKIM_IGATE_JS8_DEDUP_S)) {
      js8_hour_add(g);
      push(g, &g->aq, pk, SKIM_IGATE_SENT_APRS_JS8, 0, &g->adropped);
      pk = NULL;
    }
    g_free(up);
  }
  g_mutex_unlock(&g->mu);
  g_free(pk);
}

/* ---- status.json --------------------------------------------------------------------- */

static void jopt(GString *o, const char *key, const char *v) {
  if (!v) {
    g_string_append_printf(o, ",\"%s\":null", key);
    return;
  }
  jtext(o, key, v, FALSE);
}

char *skim_hd_igate_aprs_json(SkimHdIgate *g, gboolean manager) {
  if (!g || !g->aprs) { return g_strdup("null"); }
  GString *o = g_string_new("{");
  g_mutex_lock(&g->mu);
  jtext(o, "call", g->call, TRUE);
  jtext(o, "state", g->astate, FALSE);
  g_string_append_printf(o, ",\"since\":%" G_GINT64_FORMAT ",\"sent\":%" G_GUINT64_FORMAT ",\"waiting\":%u"
                         ",\"dropped\":%" G_GUINT64_FORMAT ",\"skipped\":%" G_GUINT64_FORMAT
                         ",\"errors\":%" G_GUINT64_FORMAT, g->asince, g->asent, g_queue_get_length(&g->aq),
                         g->adropped, g->arefused, g->aerrors);
  if (g->alast_t) {
    g_string_append_printf(o, ",\"last_t\":%" G_GINT64_FORMAT, g->alast_t);
    jtext(o, "last", g->alast, FALSE);
  } else {
    g_string_append(o, ",\"last_t\":null,\"last\":null");
  }
  if (manager) {
    char *srv = g_strdup_printf("%s:%u", g->host, g->port);
    jtext(o, "server", srv, FALSE);
    g_free(srv);
    jopt(o, "peer", g->apeer);
    jopt(o, "error", g->aerr);
  }
  g_mutex_unlock(&g->mu);
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}

char *skim_hd_igate_ohfd_json(SkimHdIgate *g, gboolean manager) {
  if (!g || !g->od) { return g_strdup("null"); }
  GString *o = g_string_new("{");
  g_mutex_lock(&g->mu);
  jtext(o, "call", g->od_call, TRUE);
  /* idle: no OHFD dial scanned now — nothing said, the directory ages it */
  jtext(o, "state", g->od_nd ? g->ostate : "idle", FALSE);
  g_string_append_printf(o, ",\"since\":%" G_GINT64_FORMAT ",\"dials\":[", g->osince);
  for (guint i = 0; i < g->od_nd; i++) { g_string_append_printf(o, "%s%u", i ? "," : "", g->od_dials[i]); }
  g_string_append_printf(o, "],\"spots\":%s,\"heartbeats\":%" G_GUINT64_FORMAT ",\"hb_failed\":%" G_GUINT64_FORMAT,
                         g->od_spots ? "true" : "false", g->ohb, g->ohb_fail);
  if (g->ohb_t) { g_string_append_printf(o, ",\"hb_t\":%" G_GINT64_FORMAT, g->ohb_t); } else { g_string_append(o, ",\"hb_t\":null"); }
  g_string_append_printf(o, ",\"claimed\":%s,\"spots_24h\":%u,\"sent\":%" G_GUINT64_FORMAT ",\"deduped\":%" G_GUINT64_FORMAT
                         ",\"waiting\":%u,\"dropped\":%" G_GUINT64_FORMAT ",\"skipped\":%" G_GUINT64_FORMAT
                         ",\"errors\":%" G_GUINT64_FORMAT, g->oclaimed ? "true" : "false", o_spots24(g), g->osent,
                         g->odeduped, g_queue_get_length(&g->oq), g->odropped, g->oskipped, g->oerrors);
  if (g->olast_t) {
    g_string_append_printf(o, ",\"last_t\":%" G_GINT64_FORMAT, g->olast_t);
    jtext(o, "last", g->olast, FALSE);
  } else {
    g_string_append(o, ",\"last_t\":null,\"last\":null");
  }
  if (manager) {
    jtext(o, "url", g->od_url, FALSE);
    jopt(o, "error", g->oerr);
  }
  g_mutex_unlock(&g->mu);
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}

char *skim_hd_igate_sondehub_json(SkimHdIgate *g, gboolean manager) {
  if (!g || !g->sh) { return g_strdup("null"); }
  GString *o = g_string_new("{");
  g_mutex_lock(&g->mu);
  jtext(o, "uploader", g->uploader, TRUE);
  g_string_append_printf(o, ",\"sent\":%" G_GUINT64_FORMAT ",\"waiting\":%u,\"dropped\":%" G_GUINT64_FORMAT
                         ",\"errors\":%" G_GUINT64_FORMAT, g->ssent, g_queue_get_length(&g->sq), g->sdropped,
                         g->serrors);
  if (g->slast_t) {
    g_string_append_printf(o, ",\"last_t\":%" G_GINT64_FORMAT, g->slast_t);
    jtext(o, "last", g->slast, FALSE);
  } else {
    g_string_append(o, ",\"last_t\":null,\"last\":null");
  }
  if (manager) {
    jtext(o, "url", g->url, FALSE);
    jopt(o, "error", g->serr);
  }
  g_mutex_unlock(&g->mu);
  g_string_append_c(o, '}');
  return g_string_free(o, FALSE);
}
