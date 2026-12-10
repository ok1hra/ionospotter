/* spotpack.c — see spotpack.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "spotpack.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

typedef struct { unsigned char *p; size_t n, cap; int bad; } Out;

static void put_b(Out *o, const void *d, size_t n) {
  if (o->bad) { return; }
  if (o->n + n > o->cap) {
    size_t c = o->cap ? o->cap * 2 : 4096;
    while (c < o->n + n) { c *= 2; }
    unsigned char *x = realloc(o->p, c);
    if (!x) { o->bad = 1; return; }
    o->p = x;
    o->cap = c;
  }
  memcpy(o->p + o->n, d, n);
  o->n += n;
}

static void put_u(Out *o, uint64_t v) {
  unsigned char b[10];
  size_t k = 0;
  do {
    b[k] = (unsigned char)(v & 0x7f);
    v >>= 7;
    if (v) { b[k] |= 0x80; }
    k++;
  } while (v);
  put_b(o, b, k);
}

static uint64_t zz(int64_t v) { return ((uint64_t)v << 1) ^ (uint64_t)(v >> 63); }
static int64_t unzz(uint64_t u) { return (int64_t)(u >> 1) ^ -(int64_t)(u & 1); }

static void put_s(Out *o, int64_t v) { put_u(o, zz(v)); }
static void put_null(Out *o, int32_t v) { put_u(o, v == SKIM_PACK_NULL ? 0 : zz(v) + 1); }

unsigned char *skim_pack(const SkimPackRow *r, size_t n, size_t *len, size_t *raw) {
  Out c = { 0 };
  int64_t prev = 0;
  for (size_t i = 0; i < n; i++) { put_s(&c, r[i].id - prev); prev = r[i].id; }
  prev = 0;
  for (size_t i = 0; i < n; i++) { put_s(&c, r[i].t - prev); prev = r[i].t; }
  for (size_t i = 0; i < n; i++) { put_u(&c, (uint64_t)r[i].call_id); }
  prev = 0;
  for (size_t i = 0; i < n; i++) { put_s(&c, r[i].freq - prev); prev = r[i].freq; }
  for (size_t i = 0; i < n; i++) { put_u(&c, (uint64_t)r[i].src_id); }
  for (size_t i = 0; i < n; i++) { put_u(&c, (uint64_t)(uint32_t)r[i].flags); }
  for (size_t i = 0; i < n; i++) { put_null(&c, r[i].snr); }
  for (size_t i = 0; i < n; i++) { put_null(&c, r[i].speed); }
  for (size_t i = 0; i < n; i++) { put_null(&c, r[i].phase_db); }
  for (size_t i = 0; i < n; i++) { put_null(&c, r[i].phase_a_db); }
  for (size_t i = 0; i < n; i++) { put_null(&c, r[i].ab_db); }
  for (size_t i = 0; i < n; i++) { put_null(&c, r[i].share_a); }
  for (size_t i = 0; i < n; i++) {
    const size_t l = strnlen(r[i].msg, SKIM_PACK_MSG - 1);
    put_u(&c, l);
    put_b(&c, r[i].msg, l);
  }
  if (c.bad) { free(c.p); return NULL; }
  /* the head stays readable: magic and n; then the columns, deflated */
  Out o = { 0 };
  put_b(&o, "SKP1", 4);
  put_u(&o, n);
  uLongf zl = compressBound((uLong)c.n);
  const size_t head = o.n;
  if (!o.bad) {
    unsigned char *x = realloc(o.p, head + zl);
    if (!x) { o.bad = 1; } else { o.p = x; }
  }
  if (o.bad || compress2(o.p + head, &zl, c.p, (uLong)c.n, 9) != Z_OK) {
    free(c.p);
    free(o.p);
    return NULL;
  }
  if (raw) { *raw = c.n; }
  free(c.p);
  *len = head + zl;
  return o.p;
}

typedef struct { const unsigned char *p, *end; int bad; } In;

static uint64_t get_u(In *in) {
  uint64_t v = 0;
  for (int s = 0; s < 64; s += 7) {
    if (in->p >= in->end) { in->bad = 1; return 0; }
    const unsigned char b = *in->p++;
    v |= (uint64_t)(b & 0x7f) << s;
    if (!(b & 0x80)) { return v; }
  }
  in->bad = 1;
  return 0;
}
static int64_t get_s(In *in) { return unzz(get_u(in)); }
static int32_t get_null(In *in) {
  const uint64_t u = get_u(in);
  if (!u) { return SKIM_PACK_NULL; }
  const int64_t v = unzz(u - 1);
  if (v <= INT32_MIN || v > INT32_MAX) { in->bad = 1; return SKIM_PACK_NULL; }
  return (int32_t)v;
}

SkimPackRow *skim_unpack(const unsigned char *b, size_t len, size_t max_rows, size_t *n_out) {
  *n_out = 0;
  if (!b || len < 6 || memcmp(b, "SKP1", 4) != 0) { return NULL; }
  In h = { b + 4, b + len, 0 };
  const uint64_t n = get_u(&h);
  if (h.bad || n == 0 || n > max_rows) { return NULL; }
  /* the columns' size is not stored: a row takes at most ~140 bytes */
  uLongf cap = (uLongf)(n * (10 * 12 + SKIM_PACK_MSG + 10));
  unsigned char *c = malloc(cap);
  SkimPackRow *r = calloc((size_t)n, sizeof(*r));
  if (!c || !r || uncompress(c, &cap, h.p, (uLong)(h.end - h.p)) != Z_OK) {
    free(c);
    free(r);
    return NULL;
  }
  In in = { c, c + cap, 0 };
  int64_t prev = 0;
  for (size_t i = 0; i < n; i++) { prev += get_s(&in); r[i].id = prev; }
  prev = 0;
  for (size_t i = 0; i < n; i++) { prev += get_s(&in); r[i].t = prev; }
  for (size_t i = 0; i < n; i++) { r[i].call_id = (int64_t)get_u(&in); }
  prev = 0;
  for (size_t i = 0; i < n; i++) { prev += get_s(&in); r[i].freq = prev; }
  for (size_t i = 0; i < n; i++) { r[i].src_id = (int64_t)get_u(&in); }
  for (size_t i = 0; i < n; i++) { r[i].flags = (int32_t)get_u(&in); }
  for (size_t i = 0; i < n; i++) { r[i].snr = get_null(&in); }
  for (size_t i = 0; i < n; i++) { r[i].speed = get_null(&in); }
  for (size_t i = 0; i < n; i++) { r[i].phase_db = get_null(&in); }
  for (size_t i = 0; i < n; i++) { r[i].phase_a_db = get_null(&in); }
  for (size_t i = 0; i < n; i++) { r[i].ab_db = get_null(&in); }
  for (size_t i = 0; i < n; i++) { r[i].share_a = get_null(&in); }
  for (size_t i = 0; i < n && !in.bad; i++) {
    const uint64_t l = get_u(&in);
    if (l >= SKIM_PACK_MSG || (size_t)(in.end - in.p) < l) { in.bad = 1; break; }
    memcpy(r[i].msg, in.p, (size_t)l);
    r[i].msg[l] = '\0';
    in.p += l;
  }
  free(c);
  if (in.bad) { free(r); return NULL; }
  *n_out = (size_t)n;
  return r;
}
