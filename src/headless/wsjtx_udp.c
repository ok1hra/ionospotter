/* FT8/FT4 to the RBN: WSJT-X's UDP messages to the RBN Aggregator's FT#
 * source — see wsjtx_udp.h. */
#include "wsjtx_udp.h"

#include <gio/gio.h>
#include <math.h>
#include <string.h>

/* ---- the messages ---------------------------------------------------------------- */

static void put_u8(GByteArray *o, guint8 v) { g_byte_array_append(o, &v, 1); }
static void put_u32(GByteArray *o, guint32 v) {
  const guint32 be = GUINT32_TO_BE(v);
  g_byte_array_append(o, (const guint8 *)&be, 4);
}
static void put_u64(GByteArray *o, guint64 v) {
  const guint64 be = GUINT64_TO_BE(v);
  g_byte_array_append(o, (const guint8 *)&be, 8);
}
static void put_f64(GByteArray *o, double v) {
  guint64 u;
  memcpy(&u, &v, 8);
  put_u64(o, u);
}
/* a QString as WSJT-X writes it: UTF-8 in a QByteArray (length, bytes;
 * 0xffffffff = null) */
static void put_str(GByteArray *o, const char *s) {
  if (!s) {
    put_u32(o, 0xffffffffu);
    return;
  }
  const gsize n = strlen(s);
  put_u32(o, (guint32)n);
  g_byte_array_append(o, (const guint8 *)s, (guint)n);
}
static GByteArray *head(guint32 type, const char *id) {
  GByteArray *o = g_byte_array_sized_new(96);
  put_u32(o, SKIM_WSJTX_MAGIC);
  put_u32(o, SKIM_WSJTX_SCHEMA);
  put_u32(o, type);
  put_str(o, id);
  return o;
}

GBytes *skim_wsjtx_heartbeat(const char *id) {
  GByteArray *o = head(0, id);
  put_u32(o, 3);                                 /* the highest schema it speaks */
  put_str(o, SKIMMER_VERSION);
  put_str(o, "ionospotter");
  return g_byte_array_free_to_bytes(o);
}

GBytes *skim_wsjtx_status(const char *id, guint64 dial_hz, const char *mode, const char *de_call,
                          const char *de_grid, guint32 tr_s) {
  GByteArray *o = head(1, id);
  put_u64(o, dial_hz);
  put_str(o, mode);                              /* mode                         */
  put_str(o, "");                                /* DX call                      */
  put_str(o, "");                                /* report                       */
  put_str(o, mode);                              /* TX mode                      */
  put_u8(o, 0);                                  /* TX enabled                   */
  put_u8(o, 0);                                  /* transmitting                 */
  put_u8(o, 1);                                  /* decoding                     */
  put_u32(o, 1500);                              /* RX DF                        */
  put_u32(o, 1500);                              /* TX DF                        */
  put_str(o, de_call ? de_call : "");            /* DE call                      */
  put_str(o, de_grid ? de_grid : "");            /* DE grid                      */
  put_str(o, "");                                /* DX grid                      */
  put_u8(o, 0);                                  /* TX watchdog                  */
  put_str(o, "");                                /* sub-mode                     */
  put_u8(o, 0);                                  /* fast mode                    */
  put_u8(o, 0);                                  /* special operation: none      */
  put_u32(o, 0);                                 /* frequency tolerance          */
  put_u32(o, tr_s);                              /* T/R period                   */
  put_str(o, "IonoSpotter");                     /* configuration name           */
  put_str(o, "");                                /* TX message                   */
  return g_byte_array_free_to_bytes(o);
}

GBytes *skim_wsjtx_decode(const char *id, guint32 ms_of_day, gint32 snr, double dt, guint32 df,
                          gboolean ft4, const char *msg) {
  GByteArray *o = head(2, id);
  put_u8(o, 1);                                  /* new                          */
  put_u32(o, ms_of_day);
  put_u32(o, (guint32)snr);
  put_f64(o, dt);
  put_u32(o, df);
  put_str(o, ft4 ? "+" : "~");
  put_str(o, msg);
  put_u8(o, 0);                                  /* low confidence               */
  put_u8(o, 0);                                  /* off air                      */
  return g_byte_array_free_to_bytes(o);
}

gboolean skim_wsjtx_aggregator_spots(const char *msg) {
  if (!msg) { return FALSE; }
  char **w = g_strsplit_set(msg, " ", -1);
  guint n = 0;
  const char *v[4] = { 0 };
  for (char **x = w; *x; x++) {
    if (!**x) { continue; }
    if (n < 4) { v[n] = *x; }
    n++;
  }
  gboolean yes = n >= 2 && strcmp(v[0], "CQ") == 0;
  if (!yes && n == 3) {                          /* "<call> <call> R-07" */
    const char *r = v[2];
    yes = r[0] == 'R' && (r[1] == '+' || r[1] == '-') && g_ascii_isdigit(r[2]) && g_ascii_isdigit(r[3]) && !r[4];
  }
  g_strfreev(w);
  return yes;
}

/* ---- the sender ------------------------------------------------------------------ */

#define QUEUE_MAX   400                          /* batches waiting: more = dropped */
#define ID_KEEP_US  (600 * G_USEC_PER_SEC)       /* an id heartbeats 10 min after its last batch */
#define RESOLVE_US  (600 * G_USEC_PER_SEC)       /* a host name looked up again   */

typedef struct {
  char    band[8];
  gboolean ft4;
  gint64  dial;                                  /* Hz                            */
} Dial;                                          /* its port: base + its index    */

typedef struct {
  char      *id;
  guint      off;                                /* its dial's port offset        */
  GPtrArray *dgrams;                             /* GBytes: the Status, the decodes */
  guint      decodes;
} Batch;

typedef struct {
  gint64 last;                                   /* its last batch (monotonic µs) */
  guint  off;
} Id;

struct _SkimHdWsjtx {
  GMutex       lock;                             /* host, port, dials, counters   */
  char        *host;                             /* NULL = nowhere                */
  guint16      port;                             /* the first dial's              */
  guint        gen;                              /* bumped by every change        */
  GArray      *dials;                            /* Dial                          */
  guint64      sent, failed;
  char        *de_call, *de_grid;
  GAsyncQueue *q;
  GThread     *th;
  gint         stop;
  gint64       hb_us, pause_us;
  /* the thread's own */
  GHashTable  *ids;                              /* id → Id                       */
  GSocket     *sock4, *sock6;
  GInetAddress *to;
  guint16      to_port;
  guint        to_gen;
  gint64       relook;                           /* a name's next lookup (0 = an address) */
};

static Batch STOP;                               /* the queue's last item         */

static void batch_free(Batch *b) {
  if (!b || b == &STOP) { return; }
  g_free(b->id);
  g_ptr_array_unref(b->dgrams);
  g_free(b);
}

/* "::ffff:a.b.c.d" → a.b.c.d (owned, either way) */
static GInetAddress *unmapped(GInetAddress *a) {
  if (g_inet_address_get_family(a) != G_SOCKET_FAMILY_IPV6) { return g_object_ref(a); }
  const guint8 *b = g_inet_address_to_bytes(a);
  static const guint8 pre[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
  if (memcmp(b, pre, 12) != 0) { return g_object_ref(a); }
  return g_inet_address_new_from_bytes(b + 12, G_SOCKET_FAMILY_IPV4);
}

/* The target's address as it stands (the thread), *port its first dial's:
 * looked up when it changed, a name again 10 min later (1 min after a failed
 * lookup). NULL = nowhere. */
static GInetAddress *target(SkimHdWsjtx *w, guint16 *port) {
  g_mutex_lock(&w->lock);
  const guint gen = w->gen;
  char *host = g_strdup(w->host);
  *port = w->port;
  g_mutex_unlock(&w->lock);
  const gint64 now = g_get_monotonic_time();
  if (gen == w->to_gen && (!w->relook || now < w->relook)) {
    g_free(host);
    return *port ? w->to : NULL;
  }
  g_clear_object(&w->to);
  w->to_gen = gen;
  w->relook = 0;
  if (host && *port) {
    GInetAddress *a = g_inet_address_new_from_string(host);
    if (!a) {                                    /* a name: the resolver, here    */
      GList *l = g_resolver_lookup_by_name(g_resolver_get_default(), host, NULL, NULL);
      if (l) { a = g_object_ref(l->data); }
      g_resolver_free_addresses(l);
      w->relook = now + (a ? RESOLVE_US : 60 * G_USEC_PER_SEC);
    }
    if (a) {
      w->to = unmapped(a);
      g_object_unref(a);
    }
  }
  g_free(host);
  return *port ? w->to : NULL;
}

static gboolean send_one(SkimHdWsjtx *w, GInetAddress *to, guint port, GBytes *d) {
  if (port > 65535) { return FALSE; }
  const GSocketFamily fam = g_inet_address_get_family(to);
  GSocket **s = fam == G_SOCKET_FAMILY_IPV6 ? &w->sock6 : &w->sock4;
  if (!*s) { *s = g_socket_new(fam, G_SOCKET_TYPE_DATAGRAM, G_SOCKET_PROTOCOL_UDP, NULL); }
  if (!*s) { return FALSE; }
  GSocketAddress *sa = g_inet_socket_address_new(to, (guint16)port);
  gsize n;
  const char *p = g_bytes_get_data(d, &n);
  const gboolean ok = g_socket_send_to(*s, sa, p, n, NULL, NULL) == (gssize)n;
  g_object_unref(sa);
  return ok;
}

static void count(SkimHdWsjtx *w, guint64 ok, guint64 bad) {
  g_mutex_lock(&w->lock);
  w->sent += ok;
  w->failed += bad;
  g_mutex_unlock(&w->lock);
}

static void heartbeats(SkimHdWsjtx *w, GInetAddress *to, guint16 port, gint64 now) {
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, w->ids);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const Id *id = v;
    if (now - id->last > ID_KEEP_US) {
      g_hash_table_iter_remove(&it);
      continue;
    }
    if (!to) { continue; }
    GBytes *hb = skim_wsjtx_heartbeat(k);
    if (!send_one(w, to, (guint)port + id->off, hb)) { count(w, 0, 1); }
    g_bytes_unref(hb);
  }
}

static gpointer run(gpointer data) {
  SkimHdWsjtx *w = data;
  gint64 next_hb = G_MAXINT64;
  while (!g_atomic_int_get(&w->stop)) {
    const gint64 now = g_get_monotonic_time();
    /* the timing each round, under the lock: the gates' shorter one may come after the thread started
       (v0.18.1's first CI build: the first Heartbeat waited for the 15-s period) — once it is set, the
       next Heartbeat is no further than its period */
    g_mutex_lock(&w->lock);
    const gint64 hb_us = w->hb_us, pause_us = w->pause_us;
    g_mutex_unlock(&w->lock);
    if (next_hb - now > hb_us) { next_hb = now + hb_us; }
    Batch *b = g_async_queue_timeout_pop(w->q, (guint64)MAX(next_hb - now, 0));
    if (b == &STOP || g_atomic_int_get(&w->stop)) {
      batch_free(b);
      break;
    }
    guint16 port = 0;
    GInetAddress *to = target(w, &port);
    if (b) {
      guint ok_n = 0, bad_n = 0;
      const guint dport = (guint)port + b->off;
      Id *id = g_hash_table_lookup(w->ids, b->id);
      if (!id) {                                 /* a new id: its Heartbeat first, as WSJT-X starts */
        id = g_new0(Id, 1);
        g_hash_table_insert(w->ids, g_strdup(b->id), id);
        GBytes *hb = skim_wsjtx_heartbeat(b->id);
        if (to && !send_one(w, to, dport, hb)) { bad_n++; }
        g_bytes_unref(hb);
      }
      id->last = g_get_monotonic_time();
      id->off = b->off;
      for (guint i = 0; to && i < b->dgrams->len; i++) {
        if (i && pause_us) { g_usleep((gulong)pause_us); }
        if (send_one(w, to, dport, g_ptr_array_index(b->dgrams, i))) {
          ok_n += i > 0;                         /* the decodes, not the Status   */
        } else {
          bad_n++;
        }
      }
      count(w, ok_n, bad_n + (to ? 0 : b->decodes));
      batch_free(b);
    }
    const gint64 t = g_get_monotonic_time();
    if (t >= next_hb) {
      heartbeats(w, to, port, t);
      next_hb = t + hb_us;
    }
  }
  return NULL;
}

SkimHdWsjtx *skim_hd_wsjtx_new(const char *de_call, const char *de_grid) {
  SkimHdWsjtx *w = g_new0(SkimHdWsjtx, 1);
  g_mutex_init(&w->lock);
  w->de_call = g_strdup(de_call ? de_call : "");
  w->de_grid = g_strdup(de_grid ? de_grid : "");
  w->dials = g_array_new(FALSE, TRUE, sizeof(Dial));
  w->q = g_async_queue_new_full((GDestroyNotify)batch_free);
  w->ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  w->hb_us = (gint64)SKIM_WSJTX_HEARTBEAT_S * G_USEC_PER_SEC;
  w->pause_us = SKIM_WSJTX_GAP_US;
  w->th = g_thread_new("skim-wsjtx", run, w);
  return w;
}

void skim_hd_wsjtx_set_test(SkimHdWsjtx *w, guint heartbeat_ms) {
  g_return_if_fail(w);
  g_mutex_lock(&w->lock);                        /* the thread runs already: it reads them each round */
  w->hb_us = heartbeat_ms ? (gint64)heartbeat_ms * 1000 : (gint64)SKIM_WSJTX_HEARTBEAT_S * G_USEC_PER_SEC;
  w->pause_us = 0;
  g_mutex_unlock(&w->lock);
}

void skim_hd_wsjtx_free(SkimHdWsjtx *w) {
  if (!w) { return; }
  g_atomic_int_set(&w->stop, 1);
  g_async_queue_push_front(w->q, &STOP);
  g_thread_join(w->th);
  Batch *b;
  while ((b = g_async_queue_try_pop(w->q))) { batch_free(b); }
  g_async_queue_unref(w->q);
  g_hash_table_destroy(w->ids);
  g_array_unref(w->dials);
  g_clear_object(&w->to);
  g_clear_object(&w->sock4);
  g_clear_object(&w->sock6);
  g_free(w->host);
  g_free(w->de_call);
  g_free(w->de_grid);
  g_mutex_clear(&w->lock);
  g_free(w);
}

void skim_hd_wsjtx_set_target(SkimHdWsjtx *w, const char *host, guint16 port) {
  g_return_if_fail(w);
  const char *h = host && *host ? host : NULL;
  g_mutex_lock(&w->lock);
  if (g_strcmp0(h, w->host) != 0 || port != w->port) {
    g_free(w->host);
    w->host = g_strdup(h);
    w->port = port;
    w->gen++;
  }
  g_mutex_unlock(&w->lock);
}

/* lock held */
static guint dial_off(SkimHdWsjtx *w, const char *band, gboolean ft4, double dial_hz) {
  const gint64 hz = llround(dial_hz);
  for (guint i = 0; i < w->dials->len; i++) {
    const Dial *d = &g_array_index(w->dials, Dial, i);
    if (d->ft4 == !!ft4 && d->dial == hz) { return i; }
  }
  Dial d = { .ft4 = !!ft4, .dial = hz };
  g_strlcpy(d.band, band ? band : "", sizeof d.band);
  g_array_append_val(w->dials, d);
  return w->dials->len - 1;
}

guint skim_hd_wsjtx_add_dial(SkimHdWsjtx *w, const char *band, gboolean ft4, double dial_hz) {
  g_return_val_if_fail(w, 0);
  g_mutex_lock(&w->lock);
  const guint off = dial_off(w, band, ft4, dial_hz);
  g_mutex_unlock(&w->lock);
  return off;
}

char *skim_hd_wsjtx_dials_json(SkimHdWsjtx *w) {
  g_return_val_if_fail(w, g_strdup("[]"));
  GString *o = g_string_new("[");
  g_mutex_lock(&w->lock);
  for (guint i = 0; i < w->dials->len; i++) {
    const Dial *d = &g_array_index(w->dials, Dial, i);
    const guint p = w->port ? w->port + i : 0;
    g_string_append_printf(o, "%s{\"band\":\"%s\",\"mode\":\"%s\",\"dial\":%" G_GINT64_FORMAT ",\"port\":%u}",
                           i ? "," : "", d->band, d->ft4 ? "FT4" : "FT8", d->dial, p <= 65535 ? p : 0);
  }
  g_mutex_unlock(&w->lock);
  g_string_append_c(o, ']');
  return g_string_free(o, FALSE);
}

/* The name the dial's WSJT-X goes by: "IonoSpotter 20m FT8"; a band's second
 * dial of a mode (6 m FT8: 50.313 and 50.323) has its kHz too, for the name
 * is what tells one WSJT-X from another (its Heartbeats here as well). Lock
 * held. */
static char *dial_id(SkimHdWsjtx *w, guint off) {
  const Dial *d = &g_array_index(w->dials, Dial, off);
  const char *mode = d->ft4 ? "FT4" : "FT8";
  for (guint i = 0; i < off; i++) {
    const Dial *o = &g_array_index(w->dials, Dial, i);
    if (o->ft4 == d->ft4 && strcmp(o->band, d->band) == 0) {
      return g_strdup_printf("IonoSpotter %s %s %" G_GINT64_FORMAT, d->band, mode, d->dial / 1000);
    }
  }
  return g_strdup_printf("IonoSpotter %s %s", d->band, mode);
}

void skim_hd_wsjtx_batch(SkimHdWsjtx *w, const char *band, gboolean ft4, double dial_hz,
                         const SkimHdWsjtxDecode *d, guint n) {
  g_return_if_fail(w);
  if (!n) { return; }
  guint want = 0;
  for (guint i = 0; i < n; i++) { want += skim_wsjtx_aggregator_spots(d[i].msg); }
  g_mutex_lock(&w->lock);
  const gboolean any = w->host && w->port;
  const guint off = dial_off(w, band, ft4, dial_hz);
  if (want && (!any || g_async_queue_length(w->q) >= QUEUE_MAX)) {  /* nowhere, or stuck: never grow */
    w->failed += want;
    want = 0;
  }
  char *id = want ? dial_id(w, off) : NULL;
  g_mutex_unlock(&w->lock);
  if (!want) { return; }
  const char *mode = ft4 ? "FT4" : "FT8";
  Batch *b = g_new0(Batch, 1);
  b->id = id;
  b->off = off;
  b->dgrams = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
  g_ptr_array_add(b->dgrams, skim_wsjtx_status(b->id, (guint64)llround(dial_hz), mode, w->de_call,
                                               w->de_grid, ft4 ? 7 : 15));
  for (guint i = 0; i < n; i++) {
    if (!skim_wsjtx_aggregator_spots(d[i].msg)) { continue; }   /* it drops the rest */
    const gint64 t = d[i].t_ms >= 0 ? d[i].t_ms : 0;
    g_ptr_array_add(b->dgrams, skim_wsjtx_decode(b->id, (guint32)(t % 86400000), d[i].snr, d[i].dt,
                                                 (guint32)MAX(d[i].df, 0), ft4, d[i].msg));
    b->decodes++;
  }
  if (!b->decodes) {
    batch_free(b);
    return;
  }
  g_async_queue_push(w->q, b);
}

guint64 skim_hd_wsjtx_sent(SkimHdWsjtx *w) {
  g_return_val_if_fail(w, 0);
  g_mutex_lock(&w->lock);
  const guint64 v = w->sent;
  g_mutex_unlock(&w->lock);
  return v;
}

guint64 skim_hd_wsjtx_failed(SkimHdWsjtx *w) {
  g_return_val_if_fail(w, 0);
  g_mutex_lock(&w->lock);
  const guint64 v = w->failed;
  g_mutex_unlock(&w->lock);
  return v;
}
