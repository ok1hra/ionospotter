/* fastrx.c — see fastrx.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "fastrx.h"
#include "rp_boards.h"

#include <gio/gio.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/socket.h>

typedef struct {
  SkimHdFastRx            *f;
  SoupWebsocketConnection *c;
  char                    *peer;
  gint                     ref;
  volatile gint            dead;
  int                      rx;            /* the receiver it holds; -1 none   */
  SkimRpFastSet            set;
  guint64                  packets;
} Viewer;

struct _SkimHdFastRx {
  gint          ref;                      /* the owner's + each viewer's     */
  GMutex        mu;
  SkimRpStream *s;
  guint         n;
  Viewer       *owner[SKIM_RP_FAST_MAX];
  GMainContext *ctx;
};

static void fastrx_unref(SkimHdFastRx *f) {
  if (!g_atomic_int_dec_and_test(&f->ref)) { return; }
  g_main_context_unref(f->ctx);
  g_mutex_clear(&f->mu);
  g_free(f);
}

static Viewer *viewer_ref(Viewer *v) { g_atomic_int_inc(&v->ref); return v; }

static void viewer_unref(Viewer *v) {
  if (!g_atomic_int_dec_and_test(&v->ref)) { return; }
  g_clear_object(&v->c);
  g_free(v->peer);
  SkimHdFastRx *f = v->f;
  g_free(v);
  fastrx_unref(f);
}

SkimHdFastRx *skim_hd_fastrx_new(void) {
  SkimHdFastRx *f = g_new0(SkimHdFastRx, 1);
  f->ref = 1;
  g_mutex_init(&f->mu);
  f->ctx = g_main_context_ref_thread_default();
  return f;
}

/* The owner lets go: the receivers' holds dropped; a viewer still open keeps
 * the object until its socket goes. */
void skim_hd_fastrx_free(SkimHdFastRx *f) {
  if (!f) { return; }
  Viewer *drop[SKIM_RP_FAST_MAX] = { NULL };
  g_mutex_lock(&f->mu);
  for (guint r = 0; r < SKIM_RP_FAST_MAX; r++) {
    if (f->owner[r]) { drop[r] = f->owner[r]; f->owner[r]->rx = -1; f->owner[r] = NULL; }
  }
  f->s = NULL;
  f->n = 0;
  g_mutex_unlock(&f->mu);
  for (guint r = 0; r < SKIM_RP_FAST_MAX; r++) {
    if (drop[r]) { viewer_unref(drop[r]); }
  }
  fastrx_unref(f);
}

/* ---- the board → the page ------------------------------------------------------- */

typedef struct {
  Viewer *v;
  GBytes *bin;
  char   *text;
} Pkt;

static gboolean pkt_send(gpointer data) {
  Pkt *p = data;
  Viewer *v = p->v;
  if (!g_atomic_int_get(&v->dead) &&
      soup_websocket_connection_get_state(v->c) == SOUP_WEBSOCKET_STATE_OPEN) {
    if (p->bin) {
      soup_websocket_connection_send_message(v->c, SOUP_WEBSOCKET_DATA_BINARY, p->bin);
      v->packets++;
    } else {
      soup_websocket_connection_send_text(v->c, p->text);
    }
  }
  return G_SOURCE_REMOVE;
}

static void pkt_free(gpointer data) {
  Pkt *p = data;
  viewer_unref(p->v);
  if (p->bin) { g_bytes_unref(p->bin); }
  g_free(p->text);
  g_free(p);
}

static void post(SkimHdFastRx *f, Viewer *v, GBytes *bin, char *text) {
  Pkt *p = g_new0(Pkt, 1);
  p->v = v;                                   /* the caller's reference */
  p->bin = bin;
  p->text = text;
  g_main_context_invoke_full(f->ctx, G_PRIORITY_HIGH, pkt_send, p, pkt_free);
}

/* The stream's receive thread: a receiver's samples or meters. */
static void fast_cb(guint rx, const gint32 *iq, guint n, guint64 idx, guint flags, const char *json,
                    gpointer user) {
  SkimHdFastRx *f = user;
  g_mutex_lock(&f->mu);
  Viewer *v = rx < SKIM_RP_FAST_MAX && f->owner[rx] ? viewer_ref(f->owner[rx]) : NULL;
  g_mutex_unlock(&f->mu);
  if (!v) { return; }
  if (json) {
    /* {"rx":…} → {"type":"meters","rx":…} */
    post(f, v, NULL, g_strdup_printf("{\"type\":\"meters\",%s", json[0] == '{' ? json + 1 : "}"));
    return;
  }
  gint32 peak = 0;
  for (guint k = 0; k < 2 * n; k++) { peak = MAX(peak, ABS(iq[k])); }
  guint shift = 0;
  while ((peak >> shift) > 32767) { shift++; }
  const gsize len = 12 + 4 * (gsize)n;
  guint8 *b = g_malloc(len);
  b[0] = 6;
  b[1] = (guint8)rx;
  b[2] = (guint8)(flags & 1);
  b[3] = (guint8)shift;
  const guint32 i32 = (guint32)idx;
  b[4] = (guint8)i32; b[5] = (guint8)(i32 >> 8); b[6] = (guint8)(i32 >> 16); b[7] = (guint8)(i32 >> 24);
  b[8] = (guint8)n; b[9] = (guint8)(n >> 8);
  b[10] = b[11] = 0;
  for (guint k = 0; k < 2 * n; k++) {
    const gint16 x = (gint16)(iq[k] >> shift);
    b[12 + 2 * k] = (guint8)x;
    b[13 + 2 * k] = (guint8)((guint16)x >> 8);
  }
  post(f, v, g_bytes_new_take(b, len), NULL);
}

void skim_hd_fastrx_attach(SkimHdFastRx *f, SkimRpStream *s) {
  g_mutex_lock(&f->mu);
  f->s = s;
  f->n = skim_rp_stream_fast_count(s);
  skim_rp_stream_set_fast_cb(s, fast_cb, f);
  for (guint r = 0; r < SKIM_RP_FAST_MAX; r++) {
    Viewer *v = f->owner[r];
    if (!v) { continue; }
    if (r < f->n) {
      skim_rp_stream_fast_set(s, r, &v->set);           /* tuned again on the new stream */
    } else {
      f->owner[r] = NULL;
      v->rx = -1;
      post(f, v, NULL, g_strdup("{\"type\":\"error\",\"why\":\"none\"}"));   /* takes the ref */
    }
  }
  g_mutex_unlock(&f->mu);
}

void skim_hd_fastrx_detach(SkimHdFastRx *f, SkimRpStream *s) {
  g_mutex_lock(&f->mu);
  if (f->s == s) {
    skim_rp_stream_set_fast_cb(s, NULL, NULL);
    f->s = NULL;
    f->n = 0;
  }
  g_mutex_unlock(&f->mu);
}

guint skim_hd_fastrx_receivers(SkimHdFastRx *f) {
  g_mutex_lock(&f->mu);
  const guint n = f->n;
  g_mutex_unlock(&f->mu);
  return n;
}

guint skim_hd_fastrx_busy(SkimHdFastRx *f) {
  guint k = 0;
  g_mutex_lock(&f->mu);
  for (guint r = 0; r < SKIM_RP_FAST_MAX; r++) { k += f->owner[r] != NULL; }
  g_mutex_unlock(&f->mu);
  return k;
}

char *skim_hd_fastrx_json(SkimHdFastRx *f) {
  g_mutex_lock(&f->mu);
  guint k = 0;
  for (guint r = 0; r < SKIM_RP_FAST_MAX; r++) { k += f->owner[r] != NULL; }
  char *j = g_strdup_printf("{\"receivers\":%u,\"busy\":%u,\"rate\":%d}", f->n, k, SKIM_HD_FASTRX_RATE);
  g_mutex_unlock(&f->mu);
  return j;
}

/* ---- the page → the board ------------------------------------------------------- */

static void release_locked(SkimHdFastRx *f, Viewer *v) {
  if (v->rx < 0) { return; }
  const int r = v->rx;
  v->rx = -1;
  g_message("fastrx: %s gave receiver %d back", v->peer, r);
  if (f->owner[r] == v) {
    f->owner[r] = NULL;
    viewer_unref(v);
    if (f->s) {
      const SkimRpFastSet off = { .on = FALSE };
      skim_rp_stream_fast_set(f->s, (guint)r, &off);
    }
  }
}

static double qnum(GHashTable *q, const char *k, double dflt) {
  const char *s = q ? g_hash_table_lookup(q, k) : NULL;
  char *end = NULL;
  const double v = s ? g_ascii_strtod(s, &end) : dflt;
  return s && end && end != s && *end == 0 ? v : dflt;
}

static gboolean mode_parse(const char *s, SkimRpFastMode *m) {
  static const char *const names[] = { "gain", "null", "fixed", "a", "b" };
  for (guint i = 0; s && i < G_N_ELEMENTS(names); i++) {
    if (strcmp(s, names[i]) == 0) { *m = (SkimRpFastMode)i; return TRUE; }
  }
  return FALSE;
}

static void on_message(SoupWebsocketConnection *c, gint type, GBytes *msg, gpointer data) {
  Viewer *v = data;
  SkimHdFastRx *f = v->f;
  if (type != SOUP_WEBSOCKET_DATA_TEXT) { return; }
  gsize len = 0;
  const char *p = g_bytes_get_data(msg, &len);
  if (len == 0 || len > 512) { return; }
  char *t = g_strndup(p, len);
  if (strcmp(t, "off") == 0) {
    g_mutex_lock(&f->mu);
    release_locked(f, v);
    g_mutex_unlock(&f->mu);
    soup_websocket_connection_send_text(c, "{\"type\":\"tuned\",\"rx\":null}");
    g_free(t);
    return;
  }
  GHashTable *q = soup_form_decode(t);
  g_free(t);
  if (g_hash_table_contains(q, "p")) {
    char *pong = g_strdup_printf("{\"type\":\"pong\",\"p\":%.0f}", qnum(q, "p", 0));
    soup_websocket_connection_send_text(c, pong);
    g_free(pong);
  }
  if (g_hash_table_contains(q, "f")) {
    SkimRpFastSet set = v->set;
    set.on = TRUE;
    set.hz = qnum(q, "f", set.hz);
    const char *m = g_hash_table_lookup(q, "mode");
    if (m && !mode_parse(m, &set.mode)) { set.mode = SKIM_RP_FAST_GAIN; }
    set.lo = (int)CLAMP(qnum(q, "lo", set.lo), -5000, 5000);
    set.hi = (int)CLAMP(qnum(q, "hi", set.hi), -5000, 5000);
    if (set.hi <= set.lo) { set.lo = -150; set.hi = 150; }
    set.gain_db = CLAMP(qnum(q, "g", set.gain_db), -40, 40);
    set.phase_deg = CLAMP(qnum(q, "ph", set.phase_deg), -360, 360);
    const char *why = NULL;
    int rx = -1;
    /* up to the highest Nyquist of a board with a fast variant (61.44 MHz
     * on the 122.88-16, 62.5 on the 125-MHz boards; the agent holds its
     * own board's) */
    unsigned nyq = 0;
    for (int i = 1; i < SK_BOARD_N; i++) {
      if (sk_boards[i].bit_fast && sk_boards[i].adc_hz / 2 > nyq) { nyq = sk_boards[i].adc_hz / 2; }
    }
    if (!(set.hz >= 100000 && set.hz <= nyq)) {
      why = "frequency";
    } else {
      g_mutex_lock(&f->mu);
      if (!f->s || !f->n) {
        why = "none";
      } else {
        if (v->rx < 0) {
          for (guint r = 0; r < f->n; r++) {
            if (!f->owner[r]) {
              f->owner[r] = viewer_ref(v);
              v->rx = (int)r;
              g_message("fastrx: %s took receiver %u", v->peer, r);
              break;
            }
          }
        }
        if (v->rx < 0) {
          why = "busy";
        } else {
          v->set = set;
          skim_rp_stream_fast_set(f->s, (guint)v->rx, &set);
          rx = v->rx;
        }
      }
      g_mutex_unlock(&f->mu);
    }
    char *ans;
    if (why) {
      ans = g_strdup_printf("{\"type\":\"error\",\"why\":\"%s\"}", why);
    } else {
      static const char *const names[] = { "gain", "null", "fixed", "a", "b" };
      ans = g_strdup_printf("{\"type\":\"tuned\",\"rx\":%d,\"hz\":%.0f,\"mode\":\"%s\",\"lo\":%d,\"hi\":%d}", rx,
                            set.hz, names[set.mode], set.lo, set.hi);
    }
    soup_websocket_connection_send_text(c, ans);
    g_free(ans);
  }
  g_hash_table_unref(q);
}

static void on_closed(SoupWebsocketConnection *c, gpointer data) {
  Viewer *v = data;
  g_atomic_int_set(&v->dead, 1);
  g_mutex_lock(&v->f->mu);
  release_locked(v->f, v);
  g_mutex_unlock(&v->f->mu);
  /* the handlers hold the viewer and the viewer the socket: let go */
  g_signal_handlers_disconnect_by_data(c, v);
}

static void viewer_destroy(gpointer data, GClosure *closure) {
  (void)closure;
  viewer_unref(data);
}

/* No Nagle: a millisecond's packet goes out when it is written. */
static void no_delay(SoupWebsocketConnection *c) {
  GIOStream *io = soup_websocket_connection_get_io_stream(c), *base = NULL;
  if (G_IS_TLS_CONNECTION(io)) {                /* https: the socket under the TLS */
    g_object_get(io, "base-io-stream", &base, NULL);
    io = base;
  }
  if (G_IS_SOCKET_CONNECTION(io)) {
    GSocket *s = g_socket_connection_get_socket(G_SOCKET_CONNECTION(io));
    g_socket_set_option(s, IPPROTO_TCP, TCP_NODELAY, 1, NULL);
  }
  g_clear_object(&base);
}

void skim_hd_fastrx_add(SkimHdFastRx *f, SoupWebsocketConnection *c, const char *peer) {
  Viewer *v = g_new0(Viewer, 1);
  g_atomic_int_inc(&f->ref);
  v->f = f;
  v->c = g_object_ref(c);
  v->peer = g_strdup(peer ? peer : "?");
  v->ref = 1;
  v->rx = -1;
  v->set = (SkimRpFastSet){ .on = FALSE, .mode = SKIM_RP_FAST_GAIN, .lo = -150, .hi = 150 };
  no_delay(c);
  soup_websocket_connection_set_keepalive_interval(c, 30);
  g_signal_connect_data(c, "message", G_CALLBACK(on_message), viewer_ref(v), viewer_destroy, 0);
  g_signal_connect_data(c, "closed", G_CALLBACK(on_closed), viewer_ref(v), viewer_destroy, 0);
  g_mutex_lock(&f->mu);
  guint busy = 0;
  for (guint r = 0; r < SKIM_RP_FAST_MAX; r++) { busy += f->owner[r] != NULL; }
  char *hello = g_strdup_printf("{\"type\":\"hello\",\"receivers\":%u,\"busy\":%u,\"rate\":%d,\"board_ms\":4.6}",
                                f->n, busy, SKIM_HD_FASTRX_RATE);
  g_mutex_unlock(&f->mu);
  soup_websocket_connection_send_text(c, hello);
  g_free(hello);
  viewer_unref(v);
}
