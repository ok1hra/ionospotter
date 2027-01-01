/* source_hub.c — a worker's IQ: the bands its hub passes on ([radio]
 * type=hub; headless/hub.h has the protocol).
 *
 * The start opens the link first (skim_hub_link_open): the hub's answer —
 * the fragment with the bands assigned to this worker's [hub] name — is
 * merged into the worker's config before its pipelines exist. The source
 * then reads the IQ frames on its own thread and hands each block on as
 * floats (n / 2^23 — the samples the hub's radio sent). A gap in a band's
 * seq counts as lost frames. A phased band's frames carry both antennas
 * (SKIM_HD_HUB_F_AB — the HELLO says ab=1): A and B go to iq2_cb, which
 * phases them as the hub would have; a frame without B (missing at the
 * hub) goes to iq_cb, its A alone.
 *
 * When the link drops — the hub restarts on every settings change — the
 * source connects again every RETRY_S, for ever. A hub that now answers
 * with another fragment (other bands, another policy, or bands where there
 * were none) asks the owner for a restart (status.restart): the pipelines
 * are built from the fragment at the start.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "source.h"

#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "discovery.h"
#include "hub.h"

#define RETRY_S        5
#define IQ_SILENCE_S   15             /* bands assigned and no frame that long */
#define MAX_FRAMES     65536

struct _SkimHubLink {
  GSocketConnection *conn;
  GSocket           *sock;
  char               desc[128];      /* "central (192.168.1.201:7380)"       */
  char               hub_version[24]; /* its answer's version= (ver=1), "" = none */
};

/* "… version=0.17.7" at the end of the hub's CONFIG or NONE (it says it to
 * HELLO ver=1, 2026-12-19); "" when it does not (an older hub). */
static void answer_version(const char *ans, char out[24]) {
  out[0] = '\0';
  const char *v = ans ? strstr(ans, " version=") : NULL;
  if (!v) { return; }
  v += strlen(" version=");
  const gsize n = strspn(v, "0123456789.");
  if (n && n < 24 && (v[n] == '\0' || v[n] == ' ')) {
    memcpy(out, v, n);
    out[n] = '\0';
  }
}

/* ---- the link -------------------------------------------------------------------- */

static gboolean helper_on;           /* skim_hub_link_set_helper: once, before the links */
static guint    helper_want;
static char    *helper_prefer;

void skim_hub_link_set_helper(guint want, const char *prefer) {
  helper_on = TRUE;
  helper_want = want;
  g_free(helper_prefer);
  helper_prefer = g_strdup(prefer ? prefer : "");
}

/* " auto=1 want=N prefer=a,b" for a helper's HELLO, "" otherwise: prefer =
 * the bands it runs now (so a hub that restarts gives them back), before it
 * has any the ones of its own config */
static char *helper_hello(const SkimHdConfig *cfg) {
  if (!helper_on) { return g_strdup(""); }
  GString *p = g_string_new(NULL);
  for (guint i = 0; i < cfg->nb; i++) { g_string_append_printf(p, "%s%s", i ? "," : "", cfg->band[i].name); }
  if (!p->len && helper_prefer) { g_string_append(p, helper_prefer); }
  char *o = g_strdup_printf(" auto=1 want=%u%s%s", helper_want, p->len ? " prefer=" : "", p->str);
  g_string_free(p, TRUE);
  return o;
}

/* One field of a flat discovery answer ("" when absent; numbers as text). */
static char *field(const char *obj, const char *key) {
  char *k = g_strdup_printf("\"%s\":", key);
  const char *p = strstr(obj, k);
  g_free(k);
  if (!p) { return g_strdup(""); }
  p = strchr(p, ':') + 1;
  if (*p == '"') {
    const char *e = strchr(p + 1, '"');
    return e ? g_strndup(p + 1, (gsize)(e - p - 1)) : g_strdup("");
  }
  const char *e = p;
  while (*e && *e != ',' && *e != '}') { e++; }
  return g_strndup(p, (gsize)(e - p));
}

/* host=auto: the hub that names this worker in its bands, else the first
 * instance that runs a hub server and is no worker itself. */
static gboolean find_hub(const char *name, char **host, guint16 *port, char **hub_name) {
  char *found = skim_hd_discovery_find(1000);
  char **objs = g_strsplit(found, "{\"addr\":", -1);
  char *mine = g_strdup_printf(" @%s\"", name);
  int best = -1, any = -1;
  for (int i = 1; objs[i]; i++) {
    char *obj = g_strconcat("{\"addr\":", objs[i], NULL);
    char *hp = field(obj, "hub_port"), *role = field(obj, "role");
    if (atoi(hp) > 0 && strcmp(role, "worker") != 0) {
      if (best < 0 && strstr(obj, mine)) { best = i; }
      if (any < 0) { any = i; }
    }
    g_free(hp);
    g_free(role);
    g_free(obj);
  }
  const int pick = best >= 0 ? best : any;
  if (pick >= 0) {
    char *obj = g_strconcat("{\"addr\":", objs[pick], NULL);
    char *hp = field(obj, "hub_port");
    *host = field(obj, "addr");
    *port = (guint16)atoi(hp);
    *hub_name = field(obj, "name");
    g_free(hp);
    g_free(obj);
  }
  g_free(mine);
  g_strfreev(objs);
  g_free(found);
  return pick >= 0;
}

static char *read_line(GSocket *s) {
  GString *l = g_string_new(NULL);
  char c;
  for (;;) {
    const gssize n = g_socket_receive(s, &c, 1, NULL, NULL);
    if (n <= 0) {
      g_string_free(l, TRUE);
      return NULL;
    }
    if (c == '\n') { break; }
    if (l->len > 512) {
      g_string_free(l, TRUE);
      return NULL;
    }
    g_string_append_c(l, c);
  }
  return g_string_free(l, FALSE);
}

static gboolean read_n(GSocket *s, void *buf, gsize n) {
  char *p = buf;
  while (n) {
    const gssize r = g_socket_receive(s, p, n, NULL, NULL);
    if (r <= 0) { return FALSE; }
    p += r;
    n -= (gsize)r;
  }
  return TRUE;
}

/* One try: find, connect, HELLO, the answer. */
static SkimHubLink *link_try(const SkimHdConfig *cfg, char **fragment, GError **error) {
  const char *spec = cfg->hosts && cfg->hosts[0] ? cfg->hosts[0] : SKIM_HD_HOST_AUTO;
  char *host = NULL, *hub_name = NULL;
  guint16 port = SKIM_HD_HUB_PORT;
  if (g_ascii_strcasecmp(spec, SKIM_HD_HOST_AUTO) == 0) {
    if (!find_hub(cfg->hub_name, &host, &port, &hub_name)) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                  "no hub answered on this LAN ([radio] host=auto)");
      return NULL;
    }
  } else {
    const char *colon = strrchr(spec, ':');
    guint64 p = 0;
    if (colon && strchr(spec, ':') == colon &&
        g_ascii_string_to_unsigned(colon + 1, 10, 1, 65535, &p, NULL)) {
      host = g_strndup(spec, (gsize)(colon - spec));
      port = (guint16)p;
    } else {
      host = g_strdup(spec);
    }
  }
  GSocketClient *sc = g_socket_client_new();
  g_socket_client_set_timeout(sc, 5);
  GSocketConnection *conn = g_socket_client_connect_to_host(sc, host, port, NULL, error);
  g_object_unref(sc);
  SkimHubLink *l = NULL;
  if (conn) {
    GSocket *sock = g_socket_connection_get_socket(conn);
    g_socket_set_timeout(sock, 5);
    char *extra = helper_hello(cfg);
    char *hello = g_strdup_printf(SKIM_HD_HUB_PROTO " HELLO name=%s version=%s files=1 ab=1 ctl=1 rates=1 ver=1%s\n",
                                  cfg->hub_name, SKIMMER_VERSION, extra);
    g_free(extra);
    const gboolean sent = g_socket_send(sock, hello, strlen(hello), NULL, error) > 0;
    g_free(hello);
    char *ans = sent ? read_line(sock) : NULL;
    char hv[24];
    answer_version(ans, hv);
    gsize n = 0;
    if (ans && sscanf(ans, SKIM_HD_HUB_PROTO " CONFIG %zu", &n) == 1 && n < SKIM_HD_HUB_FRAG_MAX) {
      char *frag = g_malloc0(n + 1);
      if (read_n(sock, frag, n)) {
        *fragment = frag;
        l = g_new0(SkimHubLink, 1);
      } else {
        g_free(frag);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "the hub's CONFIG was cut short");
      }
    } else if (ans && (strcmp(ans, SKIM_HD_HUB_PROTO " NONE") == 0 ||
                       g_str_has_prefix(ans, SKIM_HD_HUB_PROTO " NONE "))) {
      *fragment = NULL;
      l = g_new0(SkimHubLink, 1);
    } else if (ans && g_str_has_prefix(ans, SKIM_HD_HUB_PROTO " REFUSED")) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "the hub refused: %s",
                  ans + strlen(SKIM_HD_HUB_PROTO " REFUSED "));
    } else if (sent) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "%s:%u is no hub", host, port);
    }
    g_free(ans);
    if (l) {
      l->conn = conn;
      l->sock = sock;
      g_strlcpy(l->hub_version, hv, sizeof(l->hub_version));
      g_socket_set_timeout(sock, 0);
      g_socket_set_keepalive(sock, TRUE);
      g_snprintf(l->desc, sizeof(l->desc), "%s%s%s:%u%s", hub_name ? hub_name : "",
                 hub_name ? " (" : "", host, port, hub_name ? ")" : "");
    } else {
      g_object_unref(conn);
    }
  }
  if (!l && error && *error) { g_prefix_error(error, "hub %s:%u: ", host, port); }
  g_free(host);
  g_free(hub_name);
  return l;
}

SkimHubLink *skim_hub_link_open(const SkimHdConfig *cfg, guint wait_s, char **fragment,
                                GError **error) {
  const gint64 end = g_get_monotonic_time() + (gint64)wait_s * G_USEC_PER_SEC;
  for (;;) {
    GError *e = NULL;
    SkimHubLink *l = link_try(cfg, fragment, &e);
    if (l || g_get_monotonic_time() >= end ||
        g_error_matches(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) {
      if (!l) { g_propagate_error(error, e); }
      return l;
    }
    g_clear_error(&e);
    g_usleep(2 * G_USEC_PER_SEC);
  }
}

void skim_hub_link_close(SkimHubLink *l) {
  if (!l) { return; }
  g_io_stream_close(G_IO_STREAM(l->conn), NULL, NULL);
  g_object_unref(l->conn);
  g_free(l);
}

const char *skim_hub_link_desc(const SkimHubLink *l) { return l ? l->desc : ""; }

/* ---- the source ------------------------------------------------------------------ */

typedef struct {
  SkimIqSource  base;
  GThread      *th;
  volatile gint stop;
  GMutex        lock;               /* link, status fields                   */
  GMutex        send_lock;          /* a line up the link at a time — never
                                     * h->lock while it blocks: the reader takes
                                     * that one for every IQ frame          */
  SkimHubLink  *link;
  char         *running;            /* the fragment the start built on       */
  guint         nb;
  gboolean      restart;
  char          state[160], desc[128];
  char          hub_version[24];    /* the hub's, as its last answer said    */
  guint64       packets, lost;
  gboolean      resting;                  /* the rotation has all its bands off      */
  gint64        last_frame_us;
  guint64       next_seq[SKIM_HD_MAX_BANDS];
  gboolean      seen[SKIM_HD_MAX_BANDS];
  gboolean      tx[SKIM_HD_MAX_BANDS];   /* the hub's PTT as its last frame said */
  SkimHubFileCb file_cb;            /* the hub's files (lock)                */
  gpointer      file_user;
  SkimHubCtlCb  ctl_cb;             /* its control lines (lock)              */
  gpointer      ctl_user;
  GPtrArray    *file_wait;          /* GBytes "name\0bytes" before the cb (lock) */
} Hub;

static gboolean same_frag(const char *a, const char *b) {
  return (!a && !b) || (a && b && strcmp(a, b) == 0);
}

static void hub_state(Hub *h, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void hub_state(Hub *h, const char *fmt, ...) {
  char s[160];
  va_list ap;
  va_start(ap, fmt);
  g_vsnprintf(s, sizeof(s), fmt, ap);
  va_end(ap);
  g_mutex_lock(&h->lock);
  const gboolean changed = strcmp(s, h->state) != 0;
  g_strlcpy(h->state, s, sizeof(h->state));
  g_mutex_unlock(&h->lock);
  if (changed) { g_message("hub link: %s", s); }
}

/* Read frames until the link breaks. */
static void read_frames(Hub *h, SkimHubLink *l) {
  float *buf = g_new(float, 2 * MAX_FRAMES), *buf_b = g_new(float, 2 * MAX_FRAMES);
  guint8 *raw = g_malloc(12 * MAX_FRAMES);
  memset(h->seen, 0, sizeof(h->seen));
  if (h->nb) { g_socket_set_timeout(l->sock, IQ_SILENCE_S); }
  while (!g_atomic_int_get(&h->stop)) {
    guint8 hd[SKIM_HD_HUB_HDR];
    if (!read_n(l->sock, hd, sizeof(hd))) { break; }
    guint32 magic, n, rate;
    guint64 seq, cu;
    memcpy(&magic, hd, 4);
    memcpy(&n, hd + 8, 4);
    memcpy(&rate, hd + 12, 4);
    memcpy(&seq, hd + 16, 8);
    memcpy(&cu, hd + 24, 8);
    magic = GUINT32_FROM_LE(magic);
    n = GUINT32_FROM_LE(n);
    rate = GUINT32_FROM_LE(rate);
    seq = GUINT64_FROM_LE(seq);
    union { guint64 u; double d; } c = { .u = GUINT64_FROM_LE(cu) };
    const guint band = hd[4];
    if (magic == SKIM_HD_HUB_CTL_MAGIC) {          /* a control line (hub.h) */
      if (n > SKIM_HD_HUB_CTL_MAX) { break; }
      char *line = g_malloc(n + 1);
      if (!read_n(l->sock, line, n)) {
        g_free(line);
        break;
      }
      line[n] = '\0';
      g_mutex_lock(&h->lock);
      SkimHubCtlCb cb = h->ctl_cb;
      gpointer u = h->ctl_user;
      g_mutex_unlock(&h->lock);
      if (cb && strlen(line) == n) { cb(line, u); }
      g_free(line);
      continue;
    }
    if (magic == SKIM_HD_HUB_FILE_MAGIC) {         /* a file of the hub's (hub.h) */
      if (n > SKIM_HD_HUB_FILE_MAX) { break; }
      guint8 *f = g_malloc(n + 1);
      if (!read_n(l->sock, f, n)) {
        g_free(f);
        break;
      }
      f[n] = 0;
      const gsize nl = strnlen((const char *)f, n);
      if (nl && nl < n) {
        g_mutex_lock(&h->lock);
        SkimHubFileCb cb = h->file_cb;
        gpointer u = h->file_user;
        if (!cb) { g_ptr_array_add(h->file_wait, g_bytes_new(f, n)); }   /* for the cb, once set */
        g_mutex_unlock(&h->lock);
        if (cb) { cb((const char *)f, f + nl + 1, n - nl - 1, u); }
      }
      g_free(f);
      continue;
    }
    const gboolean two = (hd[5] & SKIM_HD_HUB_F_AB) != 0;   /* A and B: 12 bytes a frame */
    if (magic != SKIM_HD_HUB_MAGIC || n > MAX_FRAMES || !read_n(l->sock, raw, (gsize)n * (two ? 12 : 6))) {
      break;
    }
    for (guint i = 0; i < (two ? 4 : 2) * n; i++) {
      const guint8 *p = raw + 3 * i;
      const gint32 x = (gint32)((guint32)p[0] | (guint32)p[1] << 8 | (guint32)p[2] << 16);
      const float v = (float)((x ^ 0x800000) - 0x800000) / SKIM_HD_HUB_FULLSCALE;
      if (!two) {
        buf[i] = v;
      } else if (i % 4 < 2) {                    /* I_A Q_A I_B Q_B */
        buf[i / 4 * 2 + i % 4] = v;
      } else {
        buf_b[i / 4 * 2 + i % 4 - 2] = v;
      }
    }
    if (band >= h->nb) { continue; }
    g_mutex_lock(&h->lock);
    if (h->seen[band] && seq > h->next_seq[band]) { h->lost += seq - h->next_seq[band]; }
    h->seen[band] = TRUE;
    h->next_seq[band] = seq + n;
    h->packets++;
    h->last_frame_us = g_get_monotonic_time();
    g_mutex_unlock(&h->lock);
    const gboolean tx = (hd[5] & SKIM_HD_HUB_F_TX) != 0;
    if (tx != h->tx[band]) {               /* before the block: it takes the state */
      h->tx[band] = tx;
      if (h->base.tx_cb) { h->base.tx_cb(band, tx, h->base.iq_user); }
    }
    if (two && h->base.iq2_cb) {
      h->base.iq2_cb(band, buf, buf_b, n, rate, c.d, h->base.iq_user);
    } else {
      h->base.iq_cb(band, buf, n, rate, c.d, h->base.iq_user);
    }
  }
  for (guint b = 0; b < SKIM_HD_MAX_BANDS; b++) {   /* the link broke mid-over: */
    if (h->tx[b]) {                                  /* no hold left behind     */
      h->tx[b] = FALSE;
      if (h->base.tx_cb && b < h->nb) { h->base.tx_cb(b, FALSE, h->base.iq_user); }
    }
  }
  g_free(raw);
  g_free(buf);
  g_free(buf_b);
}

static gpointer hub_thread(gpointer data) {
  Hub *h = data;
  for (;;) {
    SkimHubLink *l = h->link;
    if (l) {
      if (h->nb) {
        hub_state(h, "streaming from the hub %s: %u band%s", l->desc, h->nb, h->nb == 1 ? "" : "s");
        read_frames(h, l);
      } else {
        hub_state(h, "connected to the hub %s — no band assigned to %s yet", l->desc,
                  h->base.cfg->hub_name);
        char c;                                  /* idle: wait for it to close */
        while (!g_atomic_int_get(&h->stop) && g_socket_receive(l->sock, &c, 1, NULL, NULL) > 0) {}
      }
      g_mutex_lock(&h->lock);
      h->link = NULL;
      g_mutex_unlock(&h->lock);
      skim_hub_link_close(l);
      if (g_atomic_int_get(&h->stop)) { break; }
      hub_state(h, "the hub %s dropped the link — again in %d s", h->desc, RETRY_S);
    }
    for (int i = 0; i < RETRY_S * 10 && !g_atomic_int_get(&h->stop); i++) { g_usleep(100000); }
    if (g_atomic_int_get(&h->stop)) { break; }
    char *frag = NULL;
    GError *err = NULL;
    l = skim_hub_link_open(h->base.cfg, 0, &frag, &err);
    if (!l) {
      hub_state(h, "%s — again in %d s", err->message, RETRY_S);
      g_clear_error(&err);
      continue;
    }
    g_strlcpy(h->desc, l->desc, sizeof(h->desc));
    g_mutex_lock(&h->lock);
    g_strlcpy(h->hub_version, l->hub_version, sizeof(h->hub_version));   /* a hub updated: the new one */
    g_mutex_unlock(&h->lock);
    if (!same_frag(frag, h->running)) {          /* other bands: rebuild      */
      hub_state(h, "the hub %s assigns other bands now — restarting", l->desc);
      g_mutex_lock(&h->lock);
      h->restart = TRUE;
      h->link = l;                               /* keep it until the restart */
      g_mutex_unlock(&h->lock);
      g_free(frag);
      while (!g_atomic_int_get(&h->stop)) { g_usleep(100000); }
      break;
    }
    g_free(frag);
    g_mutex_lock(&h->lock);
    h->link = l;
    g_mutex_unlock(&h->lock);
  }
  return NULL;
}

static void hub_start(SkimIqSource *s) {
  Hub *h = (Hub *)s;
  h->th = g_thread_new("skim-hub-link", hub_thread, h);
}

static void hub_tick(SkimIqSource *s) { (void)s; }

static void hub_status(SkimIqSource *s, SkimIqSourceStatus *o) {
  Hub *h = (Hub *)s;
  memset(o, 0, sizeof(*o));
  g_mutex_lock(&h->lock);
  o->streaming = h->link && h->nb &&
                 (h->resting || g_get_monotonic_time() - h->last_frame_us < 2 * G_USEC_PER_SEC);
  o->restart = h->restart;
  o->why = o->streaming ? NULL : "hub";        /* the hub's IQ is not coming */
  g_strlcpy(o->state, h->state, sizeof(o->state));
  g_strlcpy(o->host, h->link ? h->link->desc : h->desc, sizeof(o->host));
  o->packets = h->packets;
  o->lost_frames = h->lost;
  g_strlcpy(o->hub_version, h->hub_version, sizeof(o->hub_version));
  g_mutex_unlock(&h->lock);
}

static void hub_free(SkimIqSource *s) {
  Hub *h = (Hub *)s;
  g_atomic_int_set(&h->stop, 1);
  g_mutex_lock(&h->lock);
  if (h->link) { g_socket_shutdown(h->link->sock, TRUE, TRUE, NULL); }   /* wake the reader */
  g_mutex_unlock(&h->lock);
  if (h->th) { g_thread_join(h->th); }
  skim_hub_link_close(h->link);
  g_ptr_array_unref(h->file_wait);
  g_mutex_clear(&h->lock);
  g_mutex_clear(&h->send_lock);
  g_free(h->running);
  g_free(h);
}

/* [rotation] of the hub, this worker's bands of it: a set without any of
 * them rests — no IQ comes then, and nothing is wrong with the link. */
static void hub_set_bands_on(SkimIqSource *s, guint32 bands) {
  Hub *h = (Hub *)s;
  g_mutex_lock(&h->lock);
  h->resting = h->nb && !(bands & (h->nb >= 32 ? 0xffffffffu : (1u << h->nb) - 1u));
  g_mutex_unlock(&h->lock);
}

static const SkimIqSourceVtable HUB_VT = {
  .start = hub_start, .tick = hub_tick, .status = hub_status, .free = hub_free, .set_bands_on = hub_set_bands_on,
};

SkimIqSource *skim_iq_source_hub_new(const SkimHdConfig *cfg, SkimHubLink *link,
                                     const char *fragment) {
  Hub *h = g_new0(Hub, 1);
  h->base.vt = &HUB_VT;
  g_mutex_init(&h->lock);
  g_mutex_init(&h->send_lock);
  h->file_wait = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
  h->link = link;
  h->running = g_strdup(fragment);
  h->nb = cfg->nb;
  if (link) {
    g_strlcpy(h->desc, link->desc, sizeof(h->desc));
    g_strlcpy(h->hub_version, link->hub_version, sizeof(h->hub_version));
  }
  g_strlcpy(h->state, link ? "connected to the hub" : "looking for the hub", sizeof(h->state));
  return &h->base;
}

void skim_iq_source_hub_set_file_cb(SkimIqSource *s, SkimHubFileCb cb, gpointer user) {
  Hub *h = (Hub *)s;
  g_mutex_lock(&h->lock);
  h->file_cb = cb;
  h->file_user = user;
  GPtrArray *wait = h->file_wait;
  h->file_wait = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
  g_mutex_unlock(&h->lock);
  for (guint i = 0; cb && i < wait->len; i++) {   /* what came before, in order */
    gsize n = 0;
    const char *f = g_bytes_get_data(wait->pdata[i], &n);
    const gsize nl = strlen(f);
    cb(f, (const guint8 *)f + nl + 1, n - nl - 1, user);
  }
  g_ptr_array_unref(wait);
}

void skim_iq_source_hub_set_ctl_cb(SkimIqSource *s, SkimHubCtlCb cb, gpointer user) {
  Hub *h = (Hub *)s;
  g_mutex_lock(&h->lock);
  h->ctl_cb = cb;
  h->ctl_user = user;
  g_mutex_unlock(&h->lock);
}

gboolean skim_iq_source_hub_send(SkimIqSource *s, const char *line) {
  Hub *h = (Hub *)s;
  g_mutex_lock(&h->lock);
  GSocket *sock = h->link ? g_object_ref(h->link->sock) : NULL;
  g_mutex_unlock(&h->lock);
  if (!sock) { return FALSE; }
  gsize n = strlen(line);
  const char *p = line;
  g_mutex_lock(&h->send_lock);
  while (n) {
    const gssize w = g_socket_send(sock, p, n, NULL, NULL);
    if (w <= 0) { break; }                       /* the reader sees the break */
    p += w;
    n -= (gsize)w;
  }
  g_mutex_unlock(&h->send_lock);
  g_object_unref(sock);
  return n == 0;
}
