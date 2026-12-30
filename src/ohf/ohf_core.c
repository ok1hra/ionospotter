/* ohf_core.c — see ohf_core.h. A port of WIFILT data/ohf-core.js.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 * Ported from open-hf-2800 (C) Jason Milldrum NT7S, MIT (src/ohf/LICENSE).
 */
#include "ohf_core.h"

#include <stdio.h>
#include <strings.h>

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "ohf_tables.inc"

/* ── caches: one recursive lock (builders call other getters) ─────────── */
static pthread_mutex_t cache_mu;
static pthread_once_t cache_once = PTHREAD_ONCE_INIT;
static void cache_init(void) {
  pthread_mutexattr_t at;
  pthread_mutexattr_init(&at);
  pthread_mutexattr_settype(&at, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(&cache_mu, &at);
}
static void lock(void) { pthread_once(&cache_once, cache_init); pthread_mutex_lock(&cache_mu); }
static void unlock(void) { pthread_mutex_unlock(&cache_mu); }

static void *xcalloc(size_t n, size_t s) {
  void *p = calloc(n ? n : 1, s ? s : 1);
  if (!p) abort();
  return p;
}

/* ── arena ────────────────────────────────────────────────────────────── */
typedef struct Chunk { struct Chunk *next; size_t used, cap; max_align_t data[]; } Chunk;
struct OhfArena { Chunk *head; };

OhfArena *ohf_arena_new(void) { return xcalloc(1, sizeof(OhfArena)); }
void ohf_arena_free(OhfArena *a) {
  if (!a) return;
  for (Chunk *c = a->head; c;) { Chunk *n = c->next; free(c); c = n; }
  free(a);
}
void *ohf_arena_alloc(OhfArena *a, size_t bytes) {
  bytes = (bytes + 15) & ~(size_t)15;
  if (!bytes) bytes = 16;
  Chunk *c = a->head;
  if (!c || c->cap - c->used < bytes) {
    size_t cap = bytes > (1u << 20) ? bytes : (1u << 20);
    c = malloc(sizeof(Chunk) + cap);
    if (!c) abort();
    c->next = a->head; c->used = 0; c->cap = cap;
    a->head = c;
  }
  void *p = (char *)c->data + c->used;
  c->used += bytes;
  memset(p, 0, bytes);
  return p;
}

OhfCx ohf_cx(OhfArena *a, int n) {
  OhfCx x = { OA_NEW(a, double, n), OA_NEW(a, double, n), n };
  return x;
}
OhfCx ohf_cx_copy(OhfArena *a, OhfCx x) {
  OhfCx y = ohf_cx(a, x.n);
  if (x.n) { memcpy(y.re, x.re, sizeof(double) * x.n); memcpy(y.im, x.im, sizeof(double) * x.n); }
  return y;
}
OhfCx ohf_cx_slice(OhfArena *a, OhfCx x, int lo, int hi) {
  if (lo < 0) lo = 0;
  if (hi > x.n) hi = x.n;
  if (hi < lo) hi = lo;
  OhfCx y = ohf_cx(a, hi - lo);
  if (hi > lo) { memcpy(y.re, x.re + lo, sizeof(double) * (hi - lo)); memcpy(y.im, x.im + lo, sizeof(double) * (hi - lo)); }
  return y;
}
OhfCx ohf_cx_view(OhfCx x, int lo, int hi) {
  if (lo < 0) lo = 0;
  if (hi > x.n) hi = x.n;
  if (hi < lo) hi = lo;
  OhfCx y = { x.re + lo, x.im + lo, hi - lo };
  return y;
}

double ohf_jsround(double x) {
  double r = floor(x);
  return (x - r >= 0.5) ? r + 1 : r;
}

/* ── gears ────────────────────────────────────────────────────────────── */
const OhfGear OHF_GEARS[OHF_N_GEARS] = {
  { "G0", "pi2_bpsk", "1/3", true },
  { "G1", "pi2_bpsk", "1/3", false },
  { "G2", "qpsk", "1/2", false },
  { "G3", "8psk", "2/3", false },
  { "G4", "16apsk", "3/4", false },
  { "G5", "32apsk", "3/4", false },
  { "G6", "64apsk", "5/6", false },
  { "G7", "128apsk", "5/6", false },
  { "N1", "qpsk", "1/2", true },
  { "N2", "8psk", "2/3", true },
  { "N3", "16apsk", "3/4", true },
  { "N0", "qpsk", "1/3", true },        /* v0.6.1 Phase B: split-geometry narrow gears */
  { "N1H", "qpsk", "3/4", true },
  { "N2H", "16apsk", "2/3", true },
  { "N4", "32apsk", "2/3", true },
  { "N5", "64apsk", "5/6", true },
  { "G1H", "qpsk", "1/3", false },      /* v0.7.0: between G1 and G2, in the header 8 without the narrow flag */
};
int ohf_gear_index(const char *id) {
  if (!id) return -1;
  for (int i = 0; i < OHF_N_GEARS; i++) {
    const char *g = OHF_GEARS[i].id;
    int k = 0;
    while (g[k] && id[k] && toupper((unsigned char)id[k]) == g[k]) k++;
    if (!g[k] && !id[k]) return i;
  }
  return -1;
}

OhfGeom ohf_mode_geom(bool narrow) {
  OhfGeom g;
  if (narrow) { g.baud = 400; g.alpha = 0.18; g.nData = 24; g.nUw = 16; g.hdrBlocks = 24; g.lPre = 2; g.lPost = 3; }
  else        { g.baud = 2400; g.alpha = 0.15; g.nData = 96; g.nUw = 32; g.hdrBlocks = 6; g.lPre = 3; g.lPost = 11; }
  g.sps = (int)ohf_jsround(OHF_FS_BB / g.baud);
  return g;
}
OhfGeom ohf_payload_geom(int gearIdx) {
  bool narrow = gearIdx >= 0 && gearIdx < OHF_N_GEARS && OHF_GEARS[gearIdx].narrow;
  OhfGeom g = ohf_mode_geom(narrow);
  if (gearIdx >= 0 && gearIdx < OHF_N_GEARS) {
    const char *id = OHF_GEARS[gearIdx].id;
    if (!strcmp(id, "N0")) g.nData = 32;
    else if (!strcmp(id, "N2H")) g.nData = 40;
    else if (!strcmp(id, "N1H") || !strcmp(id, "N4") || !strcmp(id, "N5")) g.nData = 48;
  }
  return g;
}

/* ── tables ───────────────────────────────────────────────────────────── */
static const int ILV_MULT[5] = { 383, 383, 293, 417, 239 };
#define FILLER_LFSR_INIT_BASE 0x4A80
#define FILLER_LFSR_RV_XOR    0x1357

/* parse "a b . c / ..." into rows × cols (cols from the first row) */
static int *parse_rows(const char *txt, int *nrows, int *ncols) {
  int rows = 1, cols = 0, cur = 0, cap = 64, n = 0;
  int *v = xcalloc(cap, sizeof(int));
  const char *p = txt;
  while (*p) {
    while (*p == ' ') p++;
    if (!*p) break;
    if (*p == '/') {
      if (!cols) cols = cur;
      cur = 0; rows++; p++;
      continue;
    }
    int val;
    if (*p == '.') { val = -1; p++; }
    else { val = (int)strtol(p, (char **)&p, 10); }
    if (n == cap) { cap *= 2; v = realloc(v, sizeof(int) * cap); if (!v) abort(); }
    v[n++] = val; cur++;
  }
  if (!cols) cols = cur;
  *nrows = rows; *ncols = cols;
  return v;
}

static int gcd_i(int a, int b) { while (b) { int t = a % b; a = b; b = t; } return a; }

typedef struct IlvNode { struct IlvNode *next; int n, tag; OhfIlv ilv; } IlvNode;
static IlvNode *ilv_list;

const OhfIlv *ohf_interleaver(int n, int tag) {
  lock();
  for (IlvNode *x = ilv_list; x; x = x->next)
    if (x->n == n && x->tag == tag) { unlock(); return &x->ilv; }
  IlvNode *x = xcalloc(1, sizeof(IlvNode));
  x->n = n; x->tag = tag;
  x->ilv.n = n;
  x->ilv.perm = xcalloc(n, sizeof(int));
  x->ilv.inv = xcalloc(n, sizeof(int));
  if (n > 0) {
    int mult = ILV_MULT[tag % 5];
    long long stride = (long long)n * mult / 1000;
    if (stride < 1) stride = 1;
    while (gcd_i((int)stride, n) != 1) stride++;
    long long offset = (long long)n * tag * 73 / 256;
    for (int i = 0; i < n; i++) {
      int p = (int)((stride * i + offset) % n);
      x->ilv.perm[i] = p; x->ilv.inv[p] = i;
    }
  }
  x->next = ilv_list; ilv_list = x;
  unlock();
  return &x->ilv;
}

void ohf_filler_bits(int n, int rv, uint8_t *out) {
  int state = (FILLER_LFSR_INIT_BASE ^ ((rv & 3) * FILLER_LFSR_RV_XOR)) & 0x7FFF;
  if (state == 0) state = FILLER_LFSR_INIT_BASE;
  for (int i = 0; i < n; i++) {
    int bit = ((state >> 14) ^ (state >> 13)) & 1;
    out[i] = (uint8_t)bit;
    state = ((state << 1) | bit) & 0x7FFF;
  }
}

static int popcount8(int x) { int c = 0; while (x) { c += x & 1; x >>= 1; } return c; }

static OhfCx pre_cache[2];
OhfCx ohf_preamble(bool narrow) {
  lock();
  OhfCx *c = &pre_cache[narrow ? 1 : 0];
  if (!c->re) {
    int len = 256, mask = (narrow ? 0x171 : 0x11D) & 0xFF, reg = narrow ? 0x5A : 0xA5;
    double *re = xcalloc(len, sizeof(double)), *im = xcalloc(len, sizeof(double));
    for (int i = 0; i < len; i++) {
      double v = 1 - 2 * (reg & 1);
      int fb = popcount8(reg & mask) & 1;
      reg = (reg >> 1) | (fb << 7);
      switch (i & 3) {
        case 0: re[i] = v; break;
        case 1: im[i] = v; break;
        case 2: re[i] = -v; break;
        default: im[i] = -v;
      }
    }
    c->im = im; c->n = len; c->re = re;
  }
  OhfCx r = *c;
  unlock();
  return r;
}

typedef struct ZcNode { struct ZcNode *next; int len, root; OhfCx x; } ZcNode;
static ZcNode *zc_list;
OhfCx ohf_zadoff_chu(int len, int root) {
  lock();
  for (ZcNode *z = zc_list; z; z = z->next)
    if (z->len == len && z->root == root) { OhfCx r = z->x; unlock(); return r; }
  ZcNode *z = xcalloc(1, sizeof(ZcNode));
  z->len = len; z->root = root;
  z->x.re = xcalloc(len, sizeof(double)); z->x.im = xcalloc(len, sizeof(double)); z->x.n = len;
  for (int n = 0; n < len; n++) {
    double ph = (len % 2 == 0) ? -M_PI * root * n * n / len : -M_PI * root * n * (n + 1) / len;
    z->x.re[n] = cos(ph); z->x.im[n] = sin(ph);
  }
  z->next = zc_list; zc_list = z;
  OhfCx r = z->x;
  unlock();
  return r;
}

/* ── QC-LDPC ───────────────────────────────────────────────────────────── */
struct OhfGraph {
  int E, mTot, nTot, kBits;
  int *eV, *cStart, *cEdges, *vStart, *vEdges;
};

static const char *RATE_NAMES[6] = { "1/4", "1/3", "1/2", "2/3", "3/4", "5/6" };
int ohf_rate_label(const char *rate) {
  if (!rate) return -1;
  for (int i = 0; i < 6; i++) if (!strcmp(rate, RATE_NAMES[i])) return i;
  return -1;
}

/* fullH: mb × nb (nb = kb + mb); ext: nExt tables of 12 × kb */
static OhfGraph *compile_graph(const int *fullH, int kb, int mb, int *const *ext, int nExt, int kBits) {
  int nb = kb + mb;
  int cap = 4096, E = 0;
  int *eC = xcalloc(cap, sizeof(int)), *eVv = xcalloc(cap, sizeof(int));
#define PUSH(c, v) do { if (E == cap) { cap *= 2; eC = realloc(eC, sizeof(int) * cap); eVv = realloc(eVv, sizeof(int) * cap); if (!eC || !eVv) abort(); } eC[E] = (c); eVv[E] = (v); E++; } while (0)
  for (int br = 0; br < mb; br++)
    for (int bc = 0; bc < nb; bc++) {
      int sh = fullH[br * nb + bc];
      if (sh < 0) continue;
      for (int i = 0; i < OHF_Z; i++) PUSH(br * OHF_Z + i, bc * OHF_Z + ((i + sh) % OHF_Z));
    }
  int mTot = mb * OHF_Z, nTot = nb * OHF_Z;
  for (int b = 0; b < nExt; b++) {
    const int *hx = ext[b];
    int rowOff = mb * OHF_Z + b * OHF_IR_EXT_BITS, colOff = nb * OHF_Z + b * OHF_IR_EXT_BITS;
    for (int br = 0; br < OHF_IR_EXT_MB; br++) {
      for (int bc = 0; bc < kb; bc++) {
        int sh = hx[br * kb + bc];
        if (sh < 0) continue;
        for (int i = 0; i < OHF_Z; i++) PUSH(rowOff + br * OHF_Z + i, bc * OHF_Z + ((i + sh) % OHF_Z));
      }
      for (int i = 0; i < OHF_Z; i++) PUSH(rowOff + br * OHF_Z + i, colOff + br * OHF_Z + i);
    }
    mTot += OHF_IR_EXT_BITS; nTot += OHF_IR_EXT_BITS;
  }
#undef PUSH
  OhfGraph *g = xcalloc(1, sizeof(OhfGraph));
  g->E = E; g->mTot = mTot; g->nTot = nTot; g->kBits = kBits;
  g->eV = eVv;
  g->cStart = xcalloc(mTot + 1, sizeof(int));
  for (int e = 0; e < E; e++) g->cStart[eC[e] + 1]++;
  for (int c = 0; c < mTot; c++) g->cStart[c + 1] += g->cStart[c];
  g->cEdges = xcalloc(E, sizeof(int));
  int *fill = xcalloc(mTot + 1, sizeof(int));
  memcpy(fill, g->cStart, sizeof(int) * mTot);
  for (int e = 0; e < E; e++) g->cEdges[fill[eC[e]]++] = e;
  free(fill);
  g->vStart = xcalloc(nTot + 1, sizeof(int));
  for (int e = 0; e < E; e++) g->vStart[eVv[e] + 1]++;
  for (int v = 0; v < nTot; v++) g->vStart[v + 1] += g->vStart[v];
  g->vEdges = xcalloc(E, sizeof(int));
  int *vfill = xcalloc(nTot + 1, sizeof(int));
  memcpy(vfill, g->vStart, sizeof(int) * nTot);
  for (int e = 0; e < E; e++) g->vEdges[vfill[eVv[e]]++] = e;
  free(vfill);
  free(eC);
  return g;
}

/* Flooding normalized min-sum, identical schedule to fec.QCLDPCCode.decode. */
static bool graph_decode(const OhfGraph *g, const double *llr, int maxIter, double alpha, double clipv,
                         uint8_t *codedOut, double *extOut) {
  int E = g->E, nTot = g->nTot, mTot = g->mTot;
  const int *eV = g->eV, *cStart = g->cStart, *cEdges = g->cEdges, *vStart = g->vStart, *vEdges = g->vEdges;
  double *v2c = malloc(sizeof(double) * E), *c2v = malloc(sizeof(double) * E);
  double *ch = malloc(sizeof(double) * nTot), *post = malloc(sizeof(double) * nTot);
  uint8_t *hard = malloc(nTot);
  if (!v2c || !c2v || !ch || !post || !hard) abort();
  for (int v = 0; v < nTot; v++) {
    double x = llr[v];
    ch[v] = x > clipv ? clipv : (x < -clipv ? -clipv : x);
    post[v] = ch[v];
  }
  for (int e = 0; e < E; e++) { v2c[e] = ch[eV[e]]; c2v[e] = 0; }
  bool converged = false;
  for (int it = 0; it < maxIter; it++) {
    for (int c = 0; c < mTot; c++) {
      int a = cStart[c], b = cStart[c + 1];
      double sgn = 1, min1 = 1e9, min2 = 1e9;
      int idx1 = -1;
      for (int k = a; k < b; k++) {
        double m = v2c[cEdges[k]];
        if (m < 0) sgn = -sgn;
        double am = m < 0 ? -m : m;
        if (am < min1) { min2 = min1; min1 = am; idx1 = k; }
        else if (am < min2) min2 = am;
      }
      for (int k = a; k < b; k++) {
        int e = cEdges[k];
        double m = v2c[e];
        double s = (m < 0 ? -1 : 1) * sgn;
        double out = alpha * s * (k == idx1 ? min2 : min1);
        if (out > clipv) out = clipv; else if (out < -clipv) out = -clipv;
        c2v[e] = out;
      }
    }
    for (int v = 0; v < nTot; v++) {
      double s = 0;
      for (int k = vStart[v]; k < vStart[v + 1]; k++) s += c2v[vEdges[k]];
      post[v] = ch[v] + s;
      hard[v] = post[v] < 0 ? 1 : 0;
    }
    bool ok = true;
    for (int c = 0; c < mTot && ok; c++) {
      int x = 0;
      for (int k = cStart[c]; k < cStart[c + 1]; k++) x ^= hard[eV[cEdges[k]]];
      if (x) ok = false;
    }
    if (ok) { converged = true; break; }
    for (int e = 0; e < E; e++) {
      double x = post[eV[e]] - c2v[e];
      if (x > clipv) x = clipv; else if (x < -clipv) x = -clipv;
      v2c[e] = x;
    }
  }
  for (int v = 0; v < nTot; v++) {
    if (codedOut) codedOut[v] = post[v] < 0 ? 1 : 0;
    if (extOut) {
      double x = post[v] - ch[v];
      if (x > clipv) x = clipv; else if (x < -clipv) x = -clipv;
      extOut[v] = x;
    }
  }
  free(v2c); free(c2v); free(ch); free(post); free(hard);
  return converged;
}

static OhfLdpc *ldpc_cache[6];

static void build_full(int label, OhfLdpc *c) {
  int rows, cols;
  c->hd = parse_rows(OHF_BASE_HD[label], &rows, &cols);
  c->mb = rows; c->kb = cols; c->rMid = rows >> 1;
  int nb = c->kb + c->mb;
  c->full = xcalloc(c->mb * nb, sizeof(int));
  for (int r = 0; r < c->mb; r++) {
    for (int j = 0; j < nb; j++) c->full[r * nb + j] = j < c->kb ? c->hd[r * c->kb + j] : -1;
  }
  int kb = c->kb, mb = c->mb;
  c->full[0 * nb + kb] = 1; c->full[c->rMid * nb + kb] = 0; c->full[(mb - 1) * nb + kb] = 1;
  for (int j = 1; j < mb; j++) { c->full[(j - 1) * nb + kb + j] = 0; c->full[j * nb + kb + j] = 0; }
}

const OhfLdpc *ohf_ldpc(const char *rate) {
  int label = ohf_rate_label(rate);
  if (label < 0) return NULL;
  lock();
  if (!ldpc_cache[label]) {
    OhfLdpc *c = xcalloc(1, sizeof(OhfLdpc));
    c->label = label;
    build_full(label, c);
    c->K = c->kb * OHF_Z; c->M = c->mb * OHF_Z; c->N = c->K + c->M;
    ldpc_cache[label] = c;
  }
  OhfLdpc *c = ldpc_cache[label];
  unlock();
  return c;
}

/* syndrome s[r] ^= roll(u_c, -sh) */
static void block_syndrome(const uint8_t *u, const int *rowsTab, int nRows, int kb, uint8_t *out) {
  for (int r = 0; r < nRows; r++) {
    int base = r * OHF_Z;
    for (int c = 0; c < kb; c++) {
      int sh = rowsTab[r * kb + c];
      if (sh < 0) continue;
      int uo = c * OHF_Z;
      for (int i = 0; i < OHF_Z; i++) out[base + i] ^= u[uo + ((i + sh) % OHF_Z)];
    }
  }
}

void ohf_ldpc_encode(const OhfLdpc *c, const uint8_t *u, uint8_t *out) {
  int M = c->M, mb = c->mb, K = c->K;
  uint8_t *s = xcalloc(M, 1), *p = xcalloc(M, 1);
  block_syndrome(u, c->hd, mb, c->kb, s);
  for (int r = 0; r < mb; r++) for (int i = 0; i < OHF_Z; i++) p[i] ^= s[r * OHF_Z + i];
  for (int i = 0; i < OHF_Z; i++) p[OHF_Z + i] = s[i] ^ p[(i + 1) % OHF_Z];
  for (int r = 1; r < mb - 1; r++)
    for (int i = 0; i < OHF_Z; i++) {
      uint8_t x = s[r * OHF_Z + i] ^ p[r * OHF_Z + i];
      if (r == c->rMid) x ^= p[i];
      p[(r + 1) * OHF_Z + i] = x;
    }
  memcpy(out, u, K);
  memcpy(out + K, p, M);
  free(s); free(p);
}

bool ohf_ldpc_decode(const OhfLdpc *c, const double *llr, int maxIter, double alpha, double clipv,
                     uint8_t *coded, double *ext) {
  lock();
  if (!c->g) ((OhfLdpc *)c)->g = compile_graph(c->full, c->kb, c->mb, NULL, 0, c->K);
  unlock();
  return graph_decode(c->g, llr, maxIter, alpha, clipv, coded, ext);
}

/* ── IR-HARQ ──────────────────────────────────────────────────────────── */
static OhfHarq *harq_cache[6];

const OhfHarq *ohf_harq(const char *rate) {
  int label = ohf_rate_label(rate);
  if (label < 0 || !OHF_HARQ_EXT[label][0]) return NULL;
  lock();
  if (!harq_cache[label]) {
    OhfHarq *h = xcalloc(1, sizeof(OhfHarq));
    h->base = ohf_ldpc(rate);
    int r, c;
    h->h1 = parse_rows(OHF_HARQ_EXT[label][0], &r, &c);
    h->h2 = parse_rows(OHF_HARQ_EXT[label][1], &r, &c);
    harq_cache[label] = h;
  }
  OhfHarq *h = harq_cache[label];
  unlock();
  return h;
}
int ohf_harq_rv_len(const OhfHarq *h, int rv) { return (rv == 0 || rv == 3) ? h->base->N : OHF_IR_EXT_BITS; }
void ohf_harq_encode_rv(const OhfHarq *h, const uint8_t *u, int rv, uint8_t *out) {
  if (rv == 0 || rv == 3) { ohf_ldpc_encode(h->base, u, out); return; }
  memset(out, 0, OHF_IR_EXT_BITS);
  block_syndrome(u, rv == 1 ? h->h1 : h->h2, OHF_IR_EXT_MB, h->base->kb, out);
}
bool ohf_harq_decode_joint1(const OhfHarq *h, const double *llr, int maxIter, double alpha, double clipv,
                            uint8_t *coded, double *ext) {
  lock();
  if (!h->g1) { int *e[1] = { h->h1 }; ((OhfHarq *)h)->g1 = compile_graph(h->base->full, h->base->kb, h->base->mb, e, 1, h->base->K); }
  unlock();
  return graph_decode(h->g1, llr, maxIter, alpha, clipv, coded, ext);
}
bool ohf_harq_decode_joint2(const OhfHarq *h, const double *llr, int maxIter, double alpha, double clipv,
                            uint8_t *coded, double *ext) {
  lock();
  if (!h->g2) { int *e[2] = { h->h1, h->h2 }; ((OhfHarq *)h)->g2 = compile_graph(h->base->full, h->base->kb, h->base->mb, e, 2, h->base->K); }
  unlock();
  return graph_decode(h->g2, llr, maxIter, alpha, clipv, coded, ext);
}

OhfHarqEntry *ohf_harq_entry_new(unsigned seq, int gearIdx, unsigned payloadLen, const char *rate, int nCw) {
  OhfHarqEntry *e = xcalloc(1, sizeof(OhfHarqEntry));
  e->seq = seq; e->gearIdx = gearIdx; e->payloadLen = payloadLen; e->nCw = nCw;
  snprintf(e->rate, sizeof e->rate, "%s", rate);
  return e;
}
void ohf_harq_entry_free(OhfHarqEntry *e) {
  if (!e) return;
  free(e->l0); free(e->l1); free(e->l2); free(e);
}
void ohf_harq_entry_add(OhfHarqEntry *e, int rv, const double *llrs) {
  e->rvCount++;
  double **slot = (rv == 0 || rv == 3) ? &e->l0 : rv == 1 ? &e->l1 : &e->l2;
  int len = (rv == 0 || rv == 3) ? OHF_N_CW : OHF_IR_EXT_BITS;
  size_t n = (size_t)e->nCw * len;
  if (!*slot) { *slot = xcalloc(n, sizeof(double)); memcpy(*slot, llrs, sizeof(double) * n); }
  else for (size_t j = 0; j < n; j++) (*slot)[j] += llrs[j];
}
/* a copy to combine a candidate stream into without touching this entry (copy.deepcopy upstream) */
OhfHarqEntry *ohf_harq_entry_clone(const OhfHarqEntry *e) {
  OhfHarqEntry *c = xcalloc(1, sizeof(OhfHarqEntry));
  *c = *e;
  const size_t n0 = (size_t)e->nCw * OHF_N_CW, n1 = (size_t)e->nCw * OHF_IR_EXT_BITS;
  c->l0 = e->l0 ? memcpy(xcalloc(n0, sizeof(double)), e->l0, sizeof(double) * n0) : NULL;
  c->l1 = e->l1 ? memcpy(xcalloc(n1, sizeof(double)), e->l1, sizeof(double) * n1) : NULL;
  c->l2 = e->l2 ? memcpy(xcalloc(n1, sizeof(double)), e->l2, sizeof(double) * n1) : NULL;
  return c;
}
int ohf_harq_entry_next_rv(const OhfHarqEntry *e) {
  if (!e->l0) return 0;
  if (!e->l1) return 1;
  if (!e->l2) return 2;
  return 3;
}
void ohf_harq_entry_decode(const OhfHarqEntry *e, int maxIter, double clipv, uint8_t *info) {
  const OhfHarq *h = ohf_harq(e->rate);
  int n0 = h->base->N, K = h->base->K;
  double *j = xcalloc(n0 + 2 * OHF_IR_EXT_BITS, sizeof(double));
  uint8_t *coded = xcalloc(n0 + 2 * OHF_IR_EXT_BITS, 1);
  for (int i = 0; i < e->nCw; i++) {
    memset(j, 0, sizeof(double) * (n0 + 2 * OHF_IR_EXT_BITS));
    if (e->l0) memcpy(j, e->l0 + (size_t)i * n0, sizeof(double) * n0);
    if (e->l2) {
      if (e->l1) memcpy(j + n0, e->l1 + (size_t)i * OHF_IR_EXT_BITS, sizeof(double) * OHF_IR_EXT_BITS);
      memcpy(j + n0 + OHF_IR_EXT_BITS, e->l2 + (size_t)i * OHF_IR_EXT_BITS, sizeof(double) * OHF_IR_EXT_BITS);
      ohf_harq_decode_joint2(h, j, maxIter, 0.75, clipv, coded, NULL);
    } else if (e->l1) {
      memcpy(j + n0, e->l1 + (size_t)i * OHF_IR_EXT_BITS, sizeof(double) * OHF_IR_EXT_BITS);
      ohf_harq_decode_joint1(h, j, maxIter, 0.75, clipv, coded, NULL);
    } else {
      ohf_ldpc_decode(h->base, j, maxIter, 0.75, clipv, coded, NULL);
    }
    memcpy(info + (size_t)i * K, coded, K);
  }
  free(j); free(coded);
}

/* ── constellations ───────────────────────────────────────────────────── */
static int gray(int i) { return i ^ (i >> 1); }

typedef struct { double absR, ang; int idx; } LblKey;
static int lbl_cmp(const void *pa, const void *pb) {
  const LblKey *a = pa, *b = pb;
  double d = a->absR - b->absR;
  if (d != 0) return d < 0 ? -1 : 1;
  d = a->ang - b->ang;
  if (d != 0) return d < 0 ? -1 : 1;
  return a->idx - b->idx;
}

/* _optimize_quadrant_labels, line for line */
static void optimize_quadrant_labels(const double *pr, const double *pi, int m, int nBits, int *labels) {
  LblKey *order = xcalloc(m, sizeof(LblKey));
  for (int i = 0; i < m; i++) {
    order[i].absR = ohf_jsround(hypot(pr[i], pi[i]) * 1e6) / 1e6;
    order[i].ang = atan2(pi[i], pr[i]);
    order[i].idx = i;
  }
  qsort(order, m, sizeof(LblKey), lbl_cmp);
  for (int k = 0; k < m; k++) labels[order[k].idx] = gray(k);
  free(order);
  double d2min = INFINITY;
  double *d2 = xcalloc((size_t)m * m, sizeof(double)), *w = xcalloc((size_t)m * m, sizeof(double));
  for (int i = 0; i < m; i++) for (int j = 0; j < m; j++) {
    if (i == j) { d2[i * m + j] = INFINITY; continue; }
    double dr = pr[i] - pr[j], di = pi[i] - pi[j], v = dr * dr + di * di;
    d2[i * m + j] = v;
    if (v < d2min) d2min = v;
  }
  for (int i = 0; i < m; i++) for (int j = 0; j < m; j++) w[i * m + j] = i == j ? 0 : exp(-d2[i * m + j] / (1.5 * d2min));
  int npc = 1 << nBits;
  double *pc = xcalloc(npc, sizeof(double));
  for (int i = 0; i < npc; i++) pc[i] = popcount8(i);
  bool improved = true;
  int passes = 0;
  while (improved && passes < 8) {
    improved = false; passes++;
    for (int i = 0; i < m; i++)
      for (int j = i + 1; j < m; j++) {
        int li = labels[i], lj = labels[j];
        double delta = 0;
        for (int k = 0; k < m; k++) {
          double a = pc[li ^ labels[k]], b = pc[lj ^ labels[k]];
          delta += (b * w[i * m + k] + a * w[j * m + k]) - (a * w[i * m + k] + b * w[j * m + k]);
        }
        if (delta < -1e-12) { labels[i] = lj; labels[j] = li; improved = true; }
      }
  }
  free(d2); free(w); free(pc);
}

static OhfConst *finish_const(const char *name, int bps, double *re, double *im, int M, bool pi2) {
  double e = 0;
  for (int i = 0; i < M; i++) e += re[i] * re[i] + im[i] * im[i];
  double s = sqrt(e / M);
  for (int i = 0; i < M; i++) { re[i] /= s; im[i] /= s; }
  OhfConst *c = xcalloc(1, sizeof(OhfConst));
  snprintf(c->name, sizeof c->name, "%s", name);
  c->bps = bps; c->order = M; c->re = re; c->im = im; c->pi2 = pi2;
  return c;
}

static OhfConst *build_apsk(const char *name, int bps, const int *ringCounts, const double *radii, int nRings) {
  int np = 0;
  for (int r = 0; r < nRings; r++) np += ringCounts[r] / 4;
  double *pr = xcalloc(np, sizeof(double)), *pi = xcalloc(np, sizeof(double));
  int q = 0;
  for (int r = 0; r < nRings; r++) {
    int perQ = ringCounts[r] / 4;
    double off = (M_PI / 2) / (2 * perQ);
    for (int k = 0; k < perQ; k++) {
      double a = off + k * (M_PI / 2) / perQ;
      pr[q] = radii[r] * cos(a); pi[q] = radii[r] * sin(a); q++;
    }
  }
  int intra = bps - 2;
  int *lbl = xcalloc(np, sizeof(int));
  optimize_quadrant_labels(pr, pi, np, intra, lbl);
  int M = 1 << bps;
  double *re = xcalloc(M, sizeof(double)), *im = xcalloc(M, sizeof(double));
  static const int tf[4][3] = { { 0, 1, 1 }, { 1, -1, 1 }, { 3, -1, -1 }, { 2, 1, -1 } };
  for (int t = 0; t < 4; t++)
    for (int k = 0; k < np; k++) {
      int idx = (tf[t][0] << intra) | lbl[k];
      re[idx] = tf[t][1] * pr[k]; im[idx] = tf[t][2] * pi[k];
    }
  free(pr); free(pi); free(lbl);
  return finish_const(name, bps, re, im, M, false);
}

static const char *CONST_NAMES[8] = { "bpsk", "pi2_bpsk", "qpsk", "8psk", "16apsk", "32apsk", "64apsk", "128apsk" };
static OhfConst *const_cache[8];

const OhfConst *ohf_const(const char *name) {
  int k = -1;
  for (int i = 0; i < 8; i++) if (!strcasecmp(name, CONST_NAMES[i])) k = i;
  if (k < 0) return NULL;
  lock();
  if (!const_cache[k]) {
    OhfConst *c = NULL;
    if (k <= 1) {
      double *re = xcalloc(2, sizeof(double)), *im = xcalloc(2, sizeof(double));
      re[0] = 1; re[1] = -1;
      c = finish_const(CONST_NAMES[k], 1, re, im, 2, k == 1);
    } else if (k == 2) {
      double *re = xcalloc(4, sizeof(double)), *im = xcalloc(4, sizeof(double));
      const double lv[2] = { -1, 1 };
      for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++) { int idx = (gray(a) << 1) | gray(b); re[idx] = lv[a]; im[idx] = lv[b]; }
      c = finish_const("qpsk", 2, re, im, 4, false);
    } else if (k == 3) {
      double *re = xcalloc(8, sizeof(double)), *im = xcalloc(8, sizeof(double));
      for (int i = 0; i < 8; i++) { double a = 2 * M_PI * i / 8 + M_PI / 8; re[gray(i)] = cos(a); im[gray(i)] = sin(a); }
      c = finish_const("8psk", 3, re, im, 8, false);
    } else if (k == 4) { static const int rc[] = { 4, 12 }; static const double rr[] = { 1.0, 2.85 }; c = build_apsk("16apsk", 4, rc, rr, 2); }
    else if (k == 5) { static const int rc[] = { 4, 12, 16 }; static const double rr[] = { 1.0, 2.72, 4.87 }; c = build_apsk("32apsk", 5, rc, rr, 3); }
    else if (k == 6) { static const int rc[] = { 4, 12, 20, 28 }; static const double rr[] = { 1.0, 2.65, 4.35, 6.10 }; c = build_apsk("64apsk", 6, rc, rr, 4); }
    else { static const int rc[] = { 8, 16, 24, 32, 48 }; static const double rr[] = { 1.0, 2.15, 3.35, 4.65, 6.20 }; c = build_apsk("128apsk", 7, rc, rr, 5); }
    const_cache[k] = c;
  }
  OhfConst *c = const_cache[k];
  unlock();
  return c;
}

OhfCx ohf_map_bits(OhfArena *a, const uint8_t *bits, int nbits, const OhfConst *c, int startIndex) {
  int m = c->bps, n = nbits / m;
  OhfCx out = ohf_cx(a, n);
  for (int s = 0; s < n; s++) {
    int idx = 0;
    for (int b = 0; b < m; b++) idx = (idx << 1) | bits[s * m + b];
    double r = c->re[idx], i = c->im[idx];
    if (c->pi2 && ((s + startIndex) & 1)) { double t = r; r = -i; i = t; }
    out.re[s] = r; out.im[s] = i;
  }
  return out;
}

void ohf_demap_llr(OhfCx sym, double nvs, const double *nva, const OhfConst *c, int startIndex,
                   double clipv, double *out) {
  int n = sym.n, m = c->bps, M = c->order;
  double metric[128];
  for (int s = 0; s < n; s++) {
    double yr = sym.re[s], yi = sym.im[s];
    if (c->pi2 && ((s + startIndex) & 1)) { double t = yr; yr = yi; yi = -t; }
    double nv = nva ? nva[s] : nvs;
    if (!(nv > 1e-9)) nv = 1e-9;
    if (m == 1) {
      double l = 4 * yr / nv;
      if (clipv > 0) l = l > clipv ? clipv : (l < -clipv ? -clipv : l);
      out[s] = l;
      continue;
    }
    for (int k = 0; k < M; k++) {
      double dr = yr - c->re[k], di = yi - c->im[k];
      metric[k] = -(dr * dr + di * di) / nv;
    }
    for (int b = 0; b < m; b++) {
      int bit = 1 << (m - 1 - b);
      double m0 = -INFINITY, m1 = -INFINITY;
      for (int k = 0; k < M; k++) {
        if (k & bit) { if (metric[k] > m1) m1 = metric[k]; }
        else if (metric[k] > m0) m0 = metric[k];
      }
      double l = m0 - m1;
      if (clipv > 0) l = l > clipv ? clipv : (l < -clipv ? -clipv : l);
      out[s * m + b] = l;
    }
  }
}

static double logaddexp0(double x) { return x > 0 ? x + log1p(exp(-x)) : log1p(exp(x)); }

void ohf_soft_symbols(const double *llrs, int nllr, const OhfConst *c, int startIndex, OhfCx mean, double *var) {
  int m = c->bps, n = nllr / m, M = c->order;
  double lp[128];
  for (int s = 0; s < n; s++) {
    if (m == 1) {
      double l = llrs[s]; l = l > 20 ? 20 : (l < -20 ? -20 : l);
      double mn = tanh(0.5 * l);
      mean.re[s] = mn; mean.im[s] = 0;
      var[s] = fmax(1 - mn * mn, 1e-6);
    } else {
      double mx = -INFINITY;
      for (int k = 0; k < M; k++) {
        double acc = 0;
        for (int b = 0; b < m; b++) {
          double l = llrs[s * m + b]; l = l > 20 ? 20 : (l < -20 ? -20 : l);
          acc += ((k >> (m - 1 - b)) & 1) ? -logaddexp0(l) : -logaddexp0(-l);
        }
        lp[k] = acc; if (acc > mx) mx = acc;
      }
      double tot = 0;
      for (int k = 0; k < M; k++) { lp[k] = exp(lp[k] - mx); tot += lp[k]; }
      double ar = 0, ai = 0, e2 = 0;
      for (int k = 0; k < M; k++) {
        double p = lp[k] / tot;
        ar += p * c->re[k]; ai += p * c->im[k];
        e2 += p * (c->re[k] * c->re[k] + c->im[k] * c->im[k]);
      }
      mean.re[s] = ar; mean.im[s] = ai;
      var[s] = fmax(e2 - (ar * ar + ai * ai), 1e-6);
    }
    if (c->pi2 && ((s + startIndex) & 1)) { double t = mean.re[s]; mean.re[s] = -mean.im[s]; mean.im[s] = t; }
  }
}

/* ── CRCs ───────────────────────────────────────────────────────────────── */
unsigned ohf_crc16ccitt(const uint8_t *d, size_t n) {
  unsigned crc = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= (unsigned)d[i] << 8;
    for (int k = 0; k < 8; k++) crc = (crc & 0x8000) ? ((crc << 1) ^ 0x1021) & 0xFFFF : (crc << 1) & 0xFFFF;
  }
  return crc;
}
unsigned ohf_crc24q(const uint8_t *d, size_t n) {
  unsigned crc = 0xB704CE;
  for (size_t i = 0; i < n; i++) {
    crc ^= (unsigned)d[i] << 16;
    for (int k = 0; k < 8; k++) { crc <<= 1; if (crc & 0x1000000) crc ^= 0x1864CFB; }
  }
  return crc & 0xFFFFFF;
}
static uint32_t crc_tab[256];
static pthread_once_t crc_once = PTHREAD_ONCE_INIT;
static void crc_init(void) {
  for (uint32_t k = 0; k < 256; k++) { uint32_t c = k; for (int j = 0; j < 8; j++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1); crc_tab[k] = c; }
}
uint32_t ohf_crc32(const uint8_t *d, size_t n) {
  pthread_once(&crc_once, crc_init);
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; i++) c = crc_tab[(c ^ d[i]) & 0xFF] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

void ohf_bytes_to_bits(const uint8_t *b, size_t n, uint8_t *bits) {
  for (size_t i = 0; i < n; i++) for (int k = 0; k < 8; k++) bits[i * 8 + k] = (b[i] >> (7 - k)) & 1;
}
void ohf_bits_to_bytes(const uint8_t *bits, size_t nbits, uint8_t *b) {
  memset(b, 0, (nbits + 7) / 8);
  for (size_t i = 0; i < nbits; i++) if (bits[i]) b[i >> 3] |= 0x80 >> (i & 7);
}

/* ── burst header ─────────────────────────────────────────────────────── */
#define HEADER_MAGIC_NIBBLE 0x40
#define PROTOCOL_VERSION    2
#define HDR_FLAG_NARROW     0x40
#define HDR_FLAG_BEACON     0x80
static const char CALL_ALPHABET[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";
#define HDR_CALL_CHARS 11

bool ohf_pack_grid(const char *grid, unsigned *code, bool *is6) {
  char g[16] = { 0 };
  /* trim */
  while (grid && *grid == ' ') grid++;
  size_t n = grid ? strlen(grid) : 0;
  while (n && grid[n - 1] == ' ') n--;
  if (!n) { *code = OHF_GRID_NONE; *is6 = false; return true; }
  char g6[7];
  if (n == 4) { for (int i = 0; i < 4; i++) g6[i] = (char)toupper((unsigned char)grid[i]); g6[4] = 'M'; g6[5] = 'M'; *is6 = false; }
  else if (n >= 6) { for (int i = 0; i < 6; i++) g6[i] = (char)toupper((unsigned char)grid[i]); *is6 = true; }
  else return false;
  (void)g;
  int f1 = g6[0] - 'A', f2 = g6[1] - 'A', s1 = g6[2] - '0', s2 = g6[3] - '0', u1 = g6[4] - 'A', u2 = g6[5] - 'A';
  if (!(f1 >= 0 && f1 < 18 && f2 >= 0 && f2 < 18 && s1 >= 0 && s1 < 10 && s2 >= 0 && s2 < 10 && u1 >= 0 && u1 < 24 && u2 >= 0 && u2 < 24))
    return false;
  *code = (unsigned)(((((f1 * 18 + f2) * 10 + s1) * 10 + s2) * 24 + u1) * 24 + u2);
  return true;
}
void ohf_unpack_grid(unsigned code, bool is6, char out[8]) {
  out[0] = 0;
  if (code == OHF_GRID_NONE || code >= 18u * 18 * 10 * 10 * 24 * 24) return;
  unsigned v = code;
  unsigned u2 = v % 24; v /= 24;
  unsigned u1 = v % 24; v /= 24;
  unsigned s2 = v % 10; v /= 10;
  unsigned s1 = v % 10; v /= 10;
  unsigned f2 = v % 18, f1 = v / 18;
  out[0] = (char)('A' + f1); out[1] = (char)('A' + f2); out[2] = (char)('0' + s1); out[3] = (char)('0' + s2);
  if (is6) { out[4] = (char)('a' + u1); out[5] = (char)('a' + u2); out[6] = 0; }
  else out[4] = 0;
}

static bool pack_hdr_callsign(const char *callsign, int spare, uint8_t out[8]) {
  char s[64];
  int n = 0;
  const char *p = callsign ? callsign : "";
  while (*p == ' ') p++;
  for (; *p && n < 63; p++) s[n++] = (char)toupper((unsigned char)*p);
  while (n && s[n - 1] == ' ') n--;
  s[n] = 0;
  int ssid = 0;
  char *dash = strrchr(s, '-');
  if (dash) {
    const char *ss = dash + 1;
    bool digits = *ss != 0;
    for (const char *q = ss; *q; q++) if (!isdigit((unsigned char)*q)) digits = false;
    if (digits && atoi(ss) <= 15) {
      ssid = atoi(ss); *dash = 0;
      n = (int)strlen(s);
      while (n && s[n - 1] == ' ') s[--n] = 0;
    }
  }
  char clean[64];
  int m = 0;
  for (int i = 0; s[i]; i++) if (s[i] != ' ' && strchr(CALL_ALPHABET, s[i]) && s[i]) clean[m++] = s[i];
  if (m > HDR_CALL_CHARS) return false;
  while (m < HDR_CALL_CHARS) clean[m++] = ' ';
  unsigned __int128 v = 0;
  for (int i = 0; i < HDR_CALL_CHARS; i++) v = v * 38 + (unsigned)(strchr(CALL_ALPHABET, clean[i]) - CALL_ALPHABET);
  unsigned __int128 word = (v << 6) | ((unsigned __int128)ssid << 2) | (unsigned)(spare & 3);
  for (int i = 7; i >= 0; i--) { out[i] = (uint8_t)(word & 0xFF); word >>= 8; }
  return true;
}
static void unpack_hdr_callsign(const uint8_t raw[8], char *call, size_t size, int *spare) {
  uint64_t word = 0;
  for (int i = 0; i < 8; i++) word = (word << 8) | raw[i];
  int ssid = (int)((word >> 2) & 0xF);
  uint64_t v = word >> 6;
  char chars[HDR_CALL_CHARS + 1];
  for (int i = HDR_CALL_CHARS - 1; i >= 0; i--) { chars[i] = CALL_ALPHABET[v % 38]; v /= 38; }
  chars[HDR_CALL_CHARS] = 0;
  const char *a = chars;
  while (*a == ' ') a++;
  int n = (int)strlen(a);
  while (n && a[n - 1] == ' ') n--;
  if (n && ssid) snprintf(call, size, "%.*s-%d", n, a, ssid);
  else snprintf(call, size, "%.*s", n, a);
  *spare = (int)(word & 3);
}

/* 48-bit beacon word: grid(25) | is6(1) | pwr(6) | caps(8) | seq(8) */
static bool pack_beacon48(const OhfHdr *h, unsigned out[3]) {
  unsigned code; bool is6;
  if (!ohf_pack_grid(h->grid, &code, &is6)) return false;
  int pwr = h->pwrDbm < 0 ? 0 : h->pwrDbm > 63 ? 63 : h->pwrDbm;
  uint64_t w = (uint64_t)(code & 0x1FFFFFF) | ((uint64_t)(is6 ? 1 : 0) << 25) | ((uint64_t)(pwr & 0x3F) << 26) |
               ((uint64_t)(h->caps & 0xFF) << 32) | ((uint64_t)(h->beaconSeq & 0xFF) << 40);
  out[0] = (unsigned)((w >> 32) & 0xFFFF); out[1] = (unsigned)((w >> 16) & 0xFFFF); out[2] = (unsigned)(w & 0xFFFF);
  return true;
}

#define GEAR_G1H 16
bool ohf_pack_header(const OhfHdr *h, uint8_t out[18]) {
  if (h->gearIdx < 0 || h->gearIdx >= OHF_N_GEARS) return false;
  uint8_t body[15] = { 0 };
  body[0] = HEADER_MAGIC_NIBBLE | (PROTOCOL_VERSION & 0x0F);
  int nf = h->narrow ? HDR_FLAG_NARROW : 0;
  unsigned n1, w1, w2;
  if (h->isBeacon) {
    unsigned b[3];
    if (!pack_beacon48(h, b)) return false;
    unsigned bseq = b[0] >> 8, caps = b[0] & 0xFF;
    body[1] = (uint8_t)(HDR_FLAG_BEACON | nf | (bseq & 0x3F));
    if (!pack_hdr_callsign(h->callsign, (int)(bseq >> 6), body + 2)) return false;
    n1 = caps; w1 = b[1]; w2 = b[2];
  } else {
    const int wi = h->gearIdx == GEAR_G1H ? 8 : h->gearIdx;
    body[1] = (uint8_t)((wi & 0x0F) | ((h->rv & 3) << 4) | nf);
    if (!pack_hdr_callsign(h->callsign, 0, body + 2)) return false;
    n1 = (unsigned)h->nPayloadBlocks; w1 = h->payloadLen; w2 = h->seqNum & 0xFFFF;
  }
  body[10] = (uint8_t)(n1 & 0xFF);
  body[11] = (uint8_t)((w1 >> 8) & 0xFF); body[12] = (uint8_t)(w1 & 0xFF);
  body[13] = (uint8_t)((w2 >> 8) & 0xFF); body[14] = (uint8_t)(w2 & 0xFF);
  unsigned crc = ohf_crc24q(body, 15);
  memcpy(out, body, 15);
  out[15] = (uint8_t)((crc >> 16) & 0xFF); out[16] = (uint8_t)((crc >> 8) & 0xFF); out[17] = (uint8_t)(crc & 0xFF);
  return true;
}

bool ohf_unpack_header(const uint8_t raw[18], OhfHdr *h) {
  unsigned rx = ((unsigned)raw[15] << 16) | ((unsigned)raw[16] << 8) | raw[17];
  if (rx != ohf_crc24q(raw, 15)) return false;
  int ver = raw[0] & 0x0F;
  if ((raw[0] & 0xF0) != HEADER_MAGIC_NIBBLE || ver != PROTOCOL_VERSION) return false;
  memset(h, 0, sizeof *h);
  int gf = raw[1], spare;
  unpack_hdr_callsign(raw + 2, h->callsign, sizeof h->callsign, &spare);
  h->narrow = (gf & HDR_FLAG_NARROW) != 0;
  int nBlk = raw[10];
  unsigned f1 = ((unsigned)raw[11] << 8) | raw[12], f2 = ((unsigned)raw[13] << 8) | raw[14];
  if (gf & HDR_FLAG_BEACON) {
    unsigned bseq = ((unsigned)spare << 6) | (gf & 0x3F);
    unsigned hi = (bseq << 8) | (unsigned)nBlk;
    uint64_t w = ((uint64_t)(hi & 0xFFFF) << 32) | ((uint64_t)(f1 & 0xFFFF) << 16) | (f2 & 0xFFFF);
    unsigned code = (unsigned)(w & 0x1FFFFFF);
    bool is6 = ((w >> 25) & 1) == 1;
    ohf_unpack_grid(code, is6, h->grid);
    h->pwrDbm = (int)((w >> 26) & 0x3F);
    h->caps = (unsigned)((w >> 32) & 0xFF);
    h->beaconSeq = (unsigned)((w >> 40) & 0xFF);
    h->gearIdx = h->narrow ? 0 : 1;
    h->isBeacon = true;
    h->seqNum = h->beaconSeq;
    return true;
  }
  /* GearId::from_wire: the 4 bits with the narrow flag — 8 is N1 narrow, G1H
   * wide; a gear of the other width is no header (before v0.7: taken) */
  int gidx = gf & 0x0F;
  if (!h->narrow && gidx == 8) gidx = GEAR_G1H;
  if (OHF_GEARS[gidx].narrow != h->narrow) return false;
  h->gearIdx = gidx; h->nPayloadBlocks = nBlk; h->payloadLen = f1; h->seqNum = f2; h->rv = (gf >> 4) & 3;
  return true;
}

void ohf_pack_short_sack(const OhfShortSack *s, uint8_t out[OHF_SSACK_BYTES]) {
  uint8_t b[9];
  b[0] = (uint8_t)(0xA0 | (s->ok ? 0x08 : 0) | (s->robust ? 0x04 : 0) | (s->nextRv & 3));
  b[1] = (uint8_t)(s->session >> 8); b[2] = (uint8_t)s->session;
  b[3] = (uint8_t)(s->ackSeq >> 8); b[4] = (uint8_t)s->ackSeq;
  b[5] = (uint8_t)(((s->subCount & 0x0F) << 4) | (s->recGear == GEAR_G1H ? 1 : s->recGear & 0x0F));
  b[6] = (uint8_t)s->ackBitmap;
  double v;
  if (s->haveSnr && isfinite(s->snrDb)) { v = round((s->snrDb + 30) * 2); b[7] = (uint8_t)(v < 0 ? 0 : v > 254 ? 254 : v); }
  else b[7] = 0xFF;
  if (s->haveEvm && isfinite(s->evmDb) && s->evmDb <= 0) { v = round(-s->evmDb * 4); b[8] = (uint8_t)(v < 0 ? 0 : v > 254 ? 254 : v); }
  else b[8] = 0xFF;
  unsigned crc = ohf_crc24q(b, 9);
  memcpy(out, b, 9);
  out[9] = (uint8_t)(crc >> 16); out[10] = (uint8_t)(crc >> 8); out[11] = (uint8_t)crc;
}
bool ohf_unpack_short_sack(const uint8_t raw[OHF_SSACK_BYTES], OhfShortSack *s) {
  unsigned rx = ((unsigned)raw[9] << 16) | ((unsigned)raw[10] << 8) | raw[11];
  if (rx != ohf_crc24q(raw, 9) || (raw[0] & 0xF0) != 0xA0) return false;
  memset(s, 0, sizeof *s);
  s->ok = (raw[0] & 0x08) != 0; s->robust = (raw[0] & 0x04) != 0; s->nextRv = raw[0] & 3;
  s->session = ((unsigned)raw[1] << 8) | raw[2]; s->ackSeq = ((unsigned)raw[3] << 8) | raw[4];
  s->subCount = raw[5] >> 4; s->recGear = raw[5] & 0x0F; s->ackBitmap = raw[6];
  /* GearId::from_idx: every 4-bit index names a gear since v0.6.1 (G1H, wide
   * only, has none here: a sender writes G1) */
  if (raw[7] != 0xFF) { s->haveSnr = true; s->snrDb = raw[7] * 0.5 - 30; }
  if (raw[8] != 0xFF) { s->haveEvm = true; s->evmDb = -(raw[8] * 0.25); }
  return true;
}

void ohf_pack_payload_crc(const uint8_t *p, size_t n, uint8_t *out) {
  if (n) memcpy(out, p, n);
  uint32_t c = ohf_crc32(p, n);
  out[n] = (uint8_t)(c >> 24); out[n + 1] = (uint8_t)(c >> 16); out[n + 2] = (uint8_t)(c >> 8); out[n + 3] = (uint8_t)c;
}
bool ohf_unpack_payload_crc(const uint8_t *raw, size_t rawn, size_t len) {
  if (rawn < len + 4) return false;
  uint32_t rx = ((uint32_t)raw[len] << 24) | ((uint32_t)raw[len + 1] << 16) | ((uint32_t)raw[len + 2] << 8) | raw[len + 3];
  return rx == ohf_crc32(raw, len);
}

/* ── DSP kit ──────────────────────────────────────────────────────────── */
typedef struct FftPlan { struct FftPlan *next; int n; uint32_t *rev; double *c, *s; } FftPlan;
static FftPlan *fft_plans;

static const FftPlan *fft_plan(int n) {
  lock();
  for (FftPlan *p = fft_plans; p; p = p->next) if (p->n == n) { unlock(); return p; }
  FftPlan *pl = xcalloc(1, sizeof(FftPlan));
  pl->n = n;
  pl->rev = xcalloc(n, sizeof(uint32_t));
  int bits = 0; while ((1 << bits) < n) bits++;
  for (int i = 0; i < n; i++) { uint32_t r = 0, x = (uint32_t)i; for (int b = 0; b < bits; b++) { r = (r << 1) | (x & 1); x >>= 1; } pl->rev[i] = r; }
  pl->c = xcalloc(n > 1 ? n : 1, sizeof(double)); pl->s = xcalloc(n > 1 ? n : 1, sizeof(double));
  for (int h = 1; h < n; h <<= 1) for (int k = 0; k < h; k++) { pl->c[h - 1 + k] = cos(M_PI * k / h); pl->s[h - 1 + k] = sin(M_PI * k / h); }
  pl->next = fft_plans; fft_plans = pl;
  unlock();
  return pl;
}

/* restrict: re and im never overlap — lets the compiler run the k loops in
 * SIMD lanes; each element's arithmetic, and so every bit, stays the JS's */
#if defined(__x86_64__) && defined(__GNUC__)
__attribute__((target_clones("avx2", "default")))   /* no fma: the same sums */
#endif
void ohf_fft_pow2(double *re_, double *im_, int n, bool inverse) {
  if (n < 2) return;
  const FftPlan *pl = fft_plan(n);
  const uint32_t *restrict rev = pl->rev;
  const double *restrict c = pl->c, *restrict s = pl->s;
  double *restrict re = re_, *restrict im = im_;
  for (int i = 0; i < n; i++) {
    int j = (int)rev[i];
    if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
  }
  for (int i = 0; i < n; i += 2) {
    double ar = re[i], ai = im[i], br = re[i + 1], bi = im[i + 1];
    re[i] = ar + br; im[i] = ai + bi; re[i + 1] = ar - br; im[i + 1] = ai - bi;
  }
  double sg = inverse ? 1 : -1;
  int h = 2;
  for (; (h << 2) <= n; h <<= 2) {
    int len = h << 2, o1 = h - 1, o2 = 2 * h - 1;
    for (int i = 0; i < n; i += len) {
      for (int k = 0; k < h; k++) {
        double w1r = c[o1 + k], w1i = sg * s[o1 + k], w2r = c[o2 + k], w2i = sg * s[o2 + k];
        double w3r = -sg * w2i, w3i = sg * w2r;
        int a0 = i + k, a1 = a0 + h, a2 = a1 + h, a3 = a2 + h;
        double tr = re[a1] * w1r - im[a1] * w1i, ti = re[a1] * w1i + im[a1] * w1r;
        double y0r = re[a0] + tr, y0i = im[a0] + ti, y1r = re[a0] - tr, y1i = im[a0] - ti;
        tr = re[a3] * w1r - im[a3] * w1i; ti = re[a3] * w1i + im[a3] * w1r;
        double y2r = re[a2] + tr, y2i = im[a2] + ti, y3r = re[a2] - tr, y3i = im[a2] - ti;
        tr = y2r * w2r - y2i * w2i; ti = y2r * w2i + y2i * w2r;
        re[a0] = y0r + tr; im[a0] = y0i + ti; re[a2] = y0r - tr; im[a2] = y0i - ti;
        tr = y3r * w3r - y3i * w3i; ti = y3r * w3i + y3i * w3r;
        re[a1] = y1r + tr; im[a1] = y1i + ti; re[a3] = y1r - tr; im[a3] = y1i - ti;
      }
    }
  }
  for (; h < n; h <<= 1) {
    int len = h << 1, o = h - 1;
    for (int i = 0; i < n; i += len) {
      for (int k = 0; k < h; k++) {
        double wr = c[o + k], wi = sg * s[o + k];
        int a = i + k, b = a + h;
        double xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
        re[b] = re[a] - xr; im[b] = im[a] - xi;
        re[a] += xr; im[a] += xi;
      }
    }
  }
  if (inverse) { double g = 1.0 / n; for (int i = 0; i < n; i++) { re[i] *= g; im[i] *= g; } }
}

OhfCx ohf_fft(OhfArena *a, OhfCx x, bool inverse) {
  int n = x.n;
  if ((n & (n - 1)) == 0) {
    OhfCx y = ohf_cx_copy(a, x);
    ohf_fft_pow2(y.re, y.im, n, inverse);
    return y;
  }
  const double *re = x.re, *im = x.im;
  if (n <= 64) {
    OhfCx o = ohf_cx(a, n);
    double sg = inverse ? 1 : -1;
    for (int k = 0; k < n; k++) {
      double sr = 0, si = 0;
      for (int t = 0; t < n; t++) {
        double an = sg * 2 * M_PI * ((k * t) % n) / n, c = cos(an), s = sin(an);
        sr += re[t] * c - im[t] * s; si += re[t] * s + im[t] * c;
      }
      o.re[k] = inverse ? sr / n : sr; o.im[k] = inverse ? si / n : si;
    }
    return o;
  }
  int m = 1; while (m < 2 * n - 1) m <<= 1;
  double sg = inverse ? 1 : -1;
  double *wr = malloc(sizeof(double) * n), *wi = malloc(sizeof(double) * n);
  for (int k = 0; k < n; k++) { double an = sg * M_PI * (double)(((long long)k * k) % (2 * n)) / n; wr[k] = cos(an); wi[k] = sin(an); }
  double *ar = calloc(m, sizeof(double)), *ai = calloc(m, sizeof(double)), *br = calloc(m, sizeof(double)), *bi = calloc(m, sizeof(double));
  if (!wr || !wi || !ar || !ai || !br || !bi) abort();
  for (int k = 0; k < n; k++) {
    ar[k] = re[k] * wr[k] - im[k] * wi[k]; ai[k] = re[k] * wi[k] + im[k] * wr[k];
    br[k] = wr[k]; bi[k] = -wi[k];
    if (k) { br[m - k] = wr[k]; bi[m - k] = -wi[k]; }
  }
  ohf_fft_pow2(ar, ai, m, false); ohf_fft_pow2(br, bi, m, false);
  for (int k = 0; k < m; k++) { double r = ar[k] * br[k] - ai[k] * bi[k]; ai[k] = ar[k] * bi[k] + ai[k] * br[k]; ar[k] = r; }
  ohf_fft_pow2(ar, ai, m, true);
  OhfCx o = ohf_cx(a, n);
  for (int k = 0; k < n; k++) {
    double r = ar[k] * wr[k] - ai[k] * wi[k], i = ar[k] * wi[k] + ai[k] * wr[k];
    o.re[k] = inverse ? r / n : r; o.im[k] = inverse ? i / n : i;
  }
  free(wr); free(wi); free(ar); free(ai); free(br); free(bi);
  return o;
}

typedef struct RrcNode { struct RrcNode *next; int sps, span; double alpha; int n; double *h; } RrcNode;
static RrcNode *rrc_list;
const double *ohf_rrc_taps(int sps, double alpha, int span, int *ntaps) {
  lock();
  for (RrcNode *r = rrc_list; r; r = r->next)
    if (r->sps == sps && r->alpha == alpha && r->span == span) { *ntaps = r->n; unlock(); return r->h; }
  int n = span * sps + 1;
  double *h = xcalloc(n, sizeof(double));
  for (int k = 0; k < n; k++) {
    double t = (k - (n - 1) / 2.0) / sps;
    if (fabs(t) < 1e-12) h[k] = 1 - alpha + 4 * alpha / M_PI;
    else if (alpha > 0 && fabs(fabs(t) - 1 / (4 * alpha)) < 1e-12)
      h[k] = (alpha / M_SQRT2) * ((1 + 2 / M_PI) * sin(M_PI / (4 * alpha)) + (1 - 2 / M_PI) * cos(M_PI / (4 * alpha)));
    else {
      double num = sin(M_PI * t * (1 - alpha)) + 4 * alpha * t * cos(M_PI * t * (1 + alpha));
      double den = M_PI * t * (1 - (4 * alpha * t) * (4 * alpha * t));
      h[k] = num / den;
    }
  }
  double e = 0; for (int k = 0; k < n; k++) e += h[k] * h[k];
  double s = sqrt(e); for (int k = 0; k < n; k++) h[k] /= s;
  RrcNode *r = xcalloc(1, sizeof(RrcNode));
  r->sps = sps; r->alpha = alpha; r->span = span; r->n = n; r->h = h;
  r->next = rrc_list; rrc_list = r;
  *ntaps = n;
  unlock();
  return h;
}

OhfCx ohf_rrc_upsample(OhfArena *a, OhfCx sym, int sps, double alpha, int span) {
  int nh;
  const double *h = ohf_rrc_taps(sps, alpha, span, &nh);
  int ns = sym.n, nOut = ns * sps + nh - 1;
  OhfCx out = ohf_cx(a, nOut);
  double g = sqrt((double)sps);
  for (int s = 0; s < ns; s++) {
    double r = sym.re[s] * g, i = sym.im[s] * g;
    int o = s * sps;
    if (r == 0 && i == 0) continue;
    for (int k = 0; k < nh; k++) { out.re[o + k] += r * h[k]; out.im[o + k] += i * h[k]; }
  }
  return out;
}

double ohf_bessel_i0(double x) {
  double sum = 1, term = 1, q = x * x / 4;
  for (int k = 1; k < 200; k++) { term *= q / ((double)k * k); sum += term; if (term < sum * 1e-17) break; }
  return sum;
}
double ohf_sinc(double x) { if (x == 0) return 1; double a = M_PI * x; return sin(a) / a; }
void ohf_kaiser_lpf(double cut, int nTaps, double beta, double *h) {
  double i0b = ohf_bessel_i0(beta), s = 0;
  for (int k = 0; k < nTaps; k++) {
    double n = k - (nTaps - 1) / 2.0;
    double r = 2.0 * k / (nTaps - 1) - 1;
    double w = ohf_bessel_i0(beta * sqrt(fmax(0, 1 - r * r))) / i0b;
    h[k] = 2 * cut * ohf_sinc(2 * cut * n) * w; s += h[k];
  }
  for (int k = 0; k < nTaps; k++) h[k] /= s;
}

OhfCx ohf_resample_rational(OhfArena *a, OhfCx x, int up, int down) {
  int n = x.n;
  if (up == down) return ohf_cx_copy(a, x);
  int mx = up > down ? up : down;
  int nt = 24 * mx + 1;
  double *h = OA_NEW(a, double, nt);
  ohf_kaiser_lpf(0.45 / mx, nt, 8, h);
  int half = (nt - 1) >> 1;
  long long nUp = (long long)n * up;
  int nOut = (int)((nUp + down - 1) / down);
  OhfCx out = ohf_cx(a, nOut);
  for (int o = 0; o < nOut; o++) {
    long long m = (long long)o * down + half;
    double sr = 0, si = 0;
    int k0 = (int)(m % up);
    for (int k = k0; k < nt; k += up) {
      long long j = (m - k) / up;
      if (j < 0) break;
      if (j >= n) continue;
      sr += h[k] * x.re[j]; si += h[k] * x.im[j];
    }
    out.re[o] = sr * up; out.im[o] = si * up;
  }
  return out;
}
