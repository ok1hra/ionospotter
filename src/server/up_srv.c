/* up_srv.c — see up_srv.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "up_srv.h"
#include "limit.h"

#include "../engine/callsign.h"
#include "../headless/json.h"

#include <math.h>
#include <openssl/rand.h>
#include <string.h>

#define CHALLENGE_S   30
#define PER_ADDR      4
/* what strangers may take (docs/SERVER.md "Limits"): connections not signed in
 * yet, calls bound anew a day by one address and by all, versions one address
 * has looked up in 10 min; a station's messages that are no new spot; a
 * message that never ends; a station that does not read */
#define WAITING_MAX   200
#define BINDS_ADDR    5
#define BINDS_DAY     200
#define LOOKUPS       4
#define TALK_PER_S    2
#define TALK_MAX      300
#define TALK_OVER     2000
#define UNFRAMED_NEW  (64 << 10)
#define UNFRAMED_MAX  (4 * SKIM_UP_R_MAX)
#define DEAF_S        60

enum { C_CHALLENGE, C_CHECKING, C_UP, C_GONE };

typedef struct {
  guint id;
  SkimSrvUp *u;
  SoupWebsocketConnection *ws;
  GSocket *sock;                  /* its TCP socket: limit.h's two looks      */
  SkimSrvMeter meter;
  gint64 deaf_at;                 /* it takes nothing since                   */
  char *addr, *who;               /* who: whose address it is (skim_srv_group) */
  int phase;
  char nonce[48];
  gint64 born;                    /* monotonic µs                             */
  SkimUpHello h;
  char call[16];
  gint64 since;                   /* unix s, online since                     */
  guint64 last_s, acked;          /* the session's last spot, sent as ack     */
  SkimSrvBucket rate;             /* spots_per_min: goes on over a reconnect (left) */
  SkimSrvBucket talk;             /* all else it says                         */
  guint talk_over;
  guint over_min;                 /* refused by the rate this minute          */
  gint64 over_at;
  guint64 spots, dropped;
  GPtrArray *on;                  /* the newest state's items                 */
  SkimUpBand *bands;              /* how its bands are set, bands_n of bands_of came */
  guint bands_n, bands_of;
} Conn;

struct _SkimSrvUp {
  SkimSrvUpConfig cfg;
  char **hosts;
  char *name;
  GHashTable *conns;              /* id → Conn*                               */
  GHashTable *online;             /* CALL → Conn* (C_UP only)                 */
  GHashTable *left;               /* CALL → SkimSrvBucket* of one that went   */
  GHashTable *guests;             /* who → Guest*, of this day                */
  gint64 day;
  guint binds;                    /* calls bound anew today                   */
  guint next_id;
  guint tick;
  gint64 saved_at;
};

typedef struct {
  guint binds;
  SkimSrvBucket lookups;
} Guest;

static Guest *guest(SkimSrvUp *u, const char *who) {
  const gint64 day = g_get_real_time() / G_USEC_PER_SEC / 86400;
  if (day != u->day) {
    u->day = day;
    u->binds = 0;
    g_hash_table_remove_all(u->guests);
  }
  Guest *g = g_hash_table_lookup(u->guests, who);
  if (!g) {
    if (g_hash_table_size(u->guests) >= 20000) { g_hash_table_remove_all(u->guests); }
    g = g_new0(Guest, 1);
    g_hash_table_replace(u->guests, g_strdup(who), g);
  }
  return g;
}

/* ---- the checks ------------------------------------------------------------------- */

static const struct { const char *band; double lo, hi; } BANDS[] = {
  { "2200m", 135.7e3, 137.8e3 }, { "630m", 472e3, 479e3 }, { "160m", 1.8e6, 2.0e6 },
  { "80m", 3.5e6, 4.0e6 },       { "60m", 5.25e6, 5.45e6 }, { "40m", 7.0e6, 7.3e6 },
  { "30m", 10.1e6, 10.15e6 },    { "20m", 14.0e6, 14.35e6 }, { "17m", 18.068e6, 18.168e6 },
  { "15m", 21.0e6, 21.45e6 },    { "12m", 24.89e6, 24.99e6 }, { "10m", 28.0e6, 29.7e6 },
  { "6m", 50.0e6, 54.0e6 },
};
static const char *const MODES[] = { "CW", "RTTY", "FT8", "FT4", "JS8", "JTTY", "WSPR", "OHF", NULL };

gboolean skim_srv_spot_check(const SkimUpSpot *s, gint64 now, char *band, gsize bandsz,
                             const char **why) {
  const char *w = NULL;
  band[0] = '\0';
  if (!skim_callsign_is_valid(s->call)) {
    w = "call";
  } else if (!g_strv_contains(MODES, s->mode)) {
    w = "mode";
  } else if (s->ts < now - 2 * 3600 - 300 || s->ts > now + 120) {
    w = "time";
  } else if ((isfinite(s->snr) && (s->snr < -60 || s->snr > 90)) ||
             (isfinite(s->wpm) && (s->wpm < 0 || s->wpm > 200)) ||
             (isfinite(s->ph) && fabs(s->ph) > 60)) {
    w = "range";
  } else {
    for (guint i = 0; i < G_N_ELEMENTS(BANDS); i++) {
      if (s->hz >= BANDS[i].lo && s->hz <= BANDS[i].hi) {
        g_strlcpy(band, BANDS[i].band, bandsz);
        break;
      }
    }
    if (!band[0]) { w = "frequency"; }
  }
  for (const char *p = s->msg; !w && *p; p++) {
    if ((guchar)*p < 0x20) { w = "message"; }
  }
  for (const char *p = s->how; !w && *p; p++) {
    if (!g_ascii_isalpha(*p)) { w = "how"; }
  }
  if (why) { *why = w; }
  return !w;
}

static gboolean loc_ok(const char *l) {
  if (!l[0]) { return TRUE; }
  return strlen(l) == 4 && l[0] >= 'A' && l[0] <= 'R' && l[1] >= 'A' && l[1] <= 'R' &&
         g_ascii_isdigit(l[2]) && g_ascii_isdigit(l[3]);
}

static void clean_name(char *n) {
  for (char *p = n; *p; p++) {
    if ((guchar)*p < 0x20 || *p == '<' || *p == '>' || *p == '&' || *p == '"') { *p = ' '; }
  }
  g_strstrip(n);
}

char *skim_srv_remote(SoupServerMessage *msg) {
  GInetAddress *a = NULL;
  GSocketAddress *sa = soup_server_message_get_remote_address(msg);
  if (G_IS_INET_SOCKET_ADDRESS(sa)) { a = g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(sa)); }
  char *peer = a ? g_inet_address_to_string(a) : g_strdup("?");
  if (a && g_inet_address_get_is_loopback(a)) {    /* apache: its header names the client */
    const char *xff = soup_message_headers_get_one(soup_server_message_get_request_headers(msg),
                                                   "X-Forwarded-For");
    if (xff && xff[0]) {
      const char *last = strrchr(xff, ',');
      char *x = g_strstrip(g_strndup(last ? last + 1 : xff, 64));
      GInetAddress *ok = g_inet_address_new_from_string(x);
      if (ok) {
        g_object_unref(ok);
        g_free(peer);
        return x;
      }
      g_free(x);
    }
  }
  return peer;
}

/* ---- a connection ----------------------------------------------------------------- */

static SkimSrvStation station(const Conn *c) {
  return (SkimSrvStation){ .call = c->call, .loc = c->h.loc, .name = c->h.name,
                           .version = c->h.version, .wf = c->h.wf };
}

static void send_json(Conn *c, const char *t) {
  if (c->ws && soup_websocket_connection_get_state(c->ws) == SOUP_WEBSOCKET_STATE_OPEN) {
    soup_websocket_connection_send_text(c->ws, t);
  }
}

/* The station is here now: kept for the page's list once it is not. */
static void seen(const Conn *c) {
  skim_srv_clients_seen(c->u->cfg.clients, c->call, c->h.loc, c->h.version, c->h.name, g_get_real_time() / G_USEC_PER_SEC);
}

/* Off the online list (its session's number kept); the socket stays in
 * conns until it is closed. */
static void go_offline(Conn *c) {
  SkimSrvUp *u = c->u;
  if (c->call[0] && g_hash_table_lookup(u->online, c->call) == c) {
    g_hash_table_remove(u->online, c->call);
    g_hash_table_replace(u->left, g_strdup(c->call), g_memdup2(&c->rate, sizeof(c->rate)));
    skim_srv_clients_session_set(u->cfg.clients, c->call, c->h.sess, c->last_s);
    seen(c);
    g_message("up: %s offline (%" G_GUINT64_FORMAT " spots, %" G_GUINT64_FORMAT " dropped)", c->call,
              c->spots, c->dropped);
    if (u->cfg.online_cb) {
      const SkimSrvStation st = station(c);
      u->cfg.online_cb(&st, FALSE, u->cfg.user);
    }
  }
}

static void refuse(Conn *c, const char *why, const char *text) {
  GString *o = g_string_new("{\"t\":\"refused\",\"why\":\"");
  skim_json_append(o, why);
  g_string_append(o, "\",\"text\":\"");
  skim_json_append(o, text ? text : "");
  g_string_append(o, "\"}");
  send_json(c, o->str);
  g_string_free(o, TRUE);
  g_message("up: %s (%s) refused: %s%s%s", c->h.call[0] ? c->h.call : "?", c->addr, why,
            text ? " — " : "", text ? text : "");
  go_offline(c);
  c->phase = C_GONE;
  /* last: "closed" (→ on_closed, which frees c) may come at once */
  if (c->ws && soup_websocket_connection_get_state(c->ws) == SOUP_WEBSOCKET_STATE_OPEN) {
    soup_websocket_connection_close(c->ws, SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION, why);
  }
}

static void conn_free(gpointer p) {
  Conn *c = p;
  if (c->ws) {
    g_signal_handlers_disconnect_by_data(c->ws, c);
    if (soup_websocket_connection_get_state(c->ws) == SOUP_WEBSOCKET_STATE_OPEN) {
      soup_websocket_connection_close(c->ws, SOUP_WEBSOCKET_CLOSE_GOING_AWAY, NULL);
    }
    g_object_unref(c->ws);
  }
  if (c->on) { g_ptr_array_unref(c->on); }
  g_clear_object(&c->sock);
  g_free(c->bands);
  g_free(c->addr);
  g_free(c->who);
  g_free(c);
}

static void welcome(Conn *c) {
  SkimSrvUp *u = c->u;
  Conn *old = g_hash_table_lookup(u->online, c->h.call);
  if (old && old != c) {                       /* the same station again: the newer wins */
    refuse(old, "replaced", "a newer connection of this station");
  }
  g_strlcpy(c->call, c->h.call, sizeof(c->call));
  c->last_s = skim_srv_clients_session_last(u->cfg.clients, c->call, c->h.sess);
  c->acked = c->last_s;
  c->phase = C_UP;
  c->since = g_get_real_time() / G_USEC_PER_SEC;
  const SkimSrvBucket *left = g_hash_table_lookup(u->left, c->call);
  if (left) { c->rate = *left; }               /* a reconnect gives no spots anew */
  soup_websocket_connection_set_max_incoming_payload_size(c->ws, SKIM_UP_R_MAX + 1024);   /* the relay's; text checked */
  g_hash_table_replace(u->online, g_strdup(c->call), c);
  seen(c);
  char *w = g_strdup_printf("{\"t\":\"welcome\",\"ack\":%" G_GUINT64_FORMAT "}", c->last_s);
  send_json(c, w);
  g_free(w);
  g_message("up: %s online from %s (%s%s, key %.16s…)", c->call, c->addr, c->h.version, c->h.build,
            c->h.pk);
  if (u->cfg.online_cb) {
    const SkimSrvStation st = station(c);
    u->cfg.online_cb(&st, TRUE, u->cfg.user);
  }
}

/* The release check's answer: the call's key next. */
static void released(SkimSrvRelVerdict v, const char *why, gpointer user);

static void bind_key(Conn *c) {
  SkimSrvUp *u = c->u;
  Guest *g = skim_srv_clients_known(u->cfg.clients, c->h.call) ? NULL : guest(u, c->who);
  if (g && (g->binds >= BINDS_ADDR || u->binds >= BINDS_DAY)) {
    refuse(c, "later", "too many new stations today — tomorrow again");
    return;
  }
  if (g) {
    g->binds++;
    u->binds++;
  }
  switch (skim_srv_clients_check(c->u->cfg.clients, c->h.call, c->h.pk)) {
  case SKIM_SRV_KEY_OK: welcome(c); break;
  case SKIM_SRV_KEY_OTHER:
    refuse(c, "key", "this call is bound to another installation's key — the Panorama's manager can release it");
    break;
  case SKIM_SRV_KEY_BLOCKED: refuse(c, "blocked", NULL); break;
  }
}

static void on_hello(Conn *c, const char *m, gsize len) {
  SkimSrvUp *u = c->u;
  SkimUpHello *h = &c->h;
  if (!skim_up_hello_parse(m, len, h)) { refuse(c, "proto", "a hello that cannot be read"); return; }
  if (h->proto != SKIM_UP_PROTO) { refuse(c, "proto", "another protocol version"); return; }
  for (char *p = h->call; *p; p++) { *p = g_ascii_toupper(*p); }
  for (char *p = h->loc; *p; p++) { *p = g_ascii_toupper(*p); }
  h->loc[4] = '\0';
  clean_name(h->name);
  if (!skim_callsign_is_valid(h->call)) { refuse(c, "call", "no valid [feed] call"); return; }
  if (!loc_ok(h->loc)) { h->loc[0] = '\0'; }
  guint8 pk[32], sig[64];
  gboolean sess = h->sess[0] != 0;             /* into sessions.tsv */
  for (const char *p = h->sess; sess && *p; p++) { sess = g_ascii_isalnum(*p) || strchr("+/=_-", *p); }
  if (!skim_up_b64_exact(h->pk, pk, 32) || !skim_up_b64_exact(h->sig, sig, 64) || !sess) {
    refuse(c, "sig", "no key or signature");
    return;
  }
  gboolean ok = FALSE;
  for (char **host = u->hosts; *host && !ok; host++) {
    char *txt = skim_up_signed_text(c->nonce, h->call, h->version, h->build, h->sess, *host);
    ok = skim_up_verify(pk, sig, txt, strlen(txt));
    g_free(txt);
  }
  if (!ok) { refuse(c, "sig", "the signature does not hold for this Panorama's host name"); return; }
  if (h->build[0] && !u->cfg.allow_dev) {
    refuse(c, "dev", "a development build — only releases take part");
    return;
  }
  if (g_hash_table_size(u->online) >= u->cfg.max_stations && !g_hash_table_lookup(u->online, h->call)) {
    refuse(c, "full", NULL);
    return;
  }
  c->phase = C_CHECKING;
  if (!u->cfg.releases || (h->build[0] && u->cfg.allow_dev)) {
    bind_key(c);
    return;
  }
  if (!skim_srv_releases_knows(u->cfg.releases, h->version) &&
      !skim_srv_take(&guest(u, c->who)->lookups, LOOKUPS / 600.0, LOOKUPS)) {
    refuse(c, "later", "too many versions asked for from this address");
    return;
  }
  skim_srv_releases_check(u->cfg.releases, h->version, released, GUINT_TO_POINTER(c->id));
}

/* (the answer may come after the socket went: by its id) */
static SkimSrvUp *the_up;

static void released(SkimSrvRelVerdict v, const char *why, gpointer user) {
  if (!the_up) { return; }
  Conn *c = g_hash_table_lookup(the_up->conns, user);
  if (!c || c->phase != C_CHECKING) { return; }
  if (v == SKIM_SRV_REL_YES) { bind_key(c); }
  else if (v == SKIM_SRV_REL_NO) { refuse(c, "version", why); }
  else { refuse(c, "later", why); }
}

static gboolean rate_ok(Conn *c) {
  if (skim_srv_take(&c->rate, c->u->cfg.spots_per_min / 60.0, c->u->cfg.spots_per_min)) { return TRUE; }
  const gint64 now = g_get_monotonic_time();
  if (now - c->over_at > 60 * G_USEC_PER_SEC) {
    c->over_at = now;
    c->over_min = 0;
  }
  c->over_min++;
  return FALSE;
}

/* A message that is no new spot: its state, its bands, junk. FALSE = more of
 * them than a station has to say (far more: c refused). */
static gboolean talk_ok(Conn *c) {
  if (skim_srv_take(&c->talk, TALK_PER_S, TALK_MAX)) { return TRUE; }
  c->dropped++;
  if (++c->talk_over > TALK_OVER) { refuse(c, "rate", "far over the messages a station has to send"); }
  return FALSE;
}

static void on_spot(Conn *c, const char *m, gsize len) {
  SkimSrvUp *u = c->u;
  SkimUpSpot s;
  if (!skim_up_spot_parse(m, len, &s)) {
    if (talk_ok(c)) { c->dropped++; }
    return;
  }
  if (s.s <= c->last_s) {                      /* sent again after a reconnect */
    talk_ok(c);
    return;
  }
  c->last_s = s.s;
  if (!rate_ok(c)) {
    c->dropped++;
    if (c->over_min > 5 * u->cfg.spots_per_min) { refuse(c, "rate", "far over the spots a minute"); }
    return;
  }
  char band[8];
  const char *why = NULL;
  for (char *p = s.call; *p; p++) { *p = g_ascii_toupper(*p); }
  if (!skim_srv_spot_check(&s, g_get_real_time() / G_USEC_PER_SEC, band, sizeof(band), &why)) {
    c->dropped++;
    return;
  }
  if (!c->spots++) { skim_srv_clients_spotted(u->cfg.clients, c->call); }
  if (u->cfg.spot_cb) {
    const SkimSrvStation st = station(c);
    u->cfg.spot_cb(&st, &s, band, u->cfg.user);
  }
}

/* "20m:CW": a band of ours and a mode of the list, else left out */
static void add_item(const char *item, gpointer user) {
  GPtrArray *a = user;
  const char *colon = strchr(item, ':');
  if (!colon || a->len >= 128 || !g_strv_contains(MODES, colon + 1)) { return; }
  for (guint i = 0; i < G_N_ELEMENTS(BANDS); i++) {
    if ((gsize)(colon - item) == strlen(BANDS[i].band) && strncmp(item, BANDS[i].band, colon - item) == 0) {
      g_ptr_array_add(a, g_strdup(item));
      return;
    }
  }
}

static void on_message(SoupWebsocketConnection *ws, gint type, GBytes *msg, gpointer data) {
  Conn *c = data;
  (void)ws;
  gsize len = 0;
  const char *m = g_bytes_get_data(msg, &len);
  c->meter.got = TRUE;
  if (type != SOUP_WEBSOCKET_DATA_TEXT) {                /* the waterfall relay */
    if (c->phase == C_UP && c->h.wf && len <= SKIM_UP_R_MAX && c->u->cfg.relay_cb) {
      c->u->cfg.relay_cb(c->call, msg, c->u->cfg.user);
    }
    return;
  }
  if (len > SKIM_UP_MAX_TEXT) { refuse(c, "proto", "a message too long"); return; }
  char t[24];
  if (!skim_up_type(m, len, t, sizeof(t))) {
    if (c->phase == C_UP) { talk_ok(c); return; }
    refuse(c, "proto", "not a message");
    return;
  }
  if (c->phase == C_CHALLENGE) {
    if (strcmp(t, "hello") == 0) { on_hello(c, m, len); }
    else { refuse(c, "proto", "a hello first"); }
  } else if (c->phase == C_UP) {
    if (strcmp(t, "spot") == 0) {
      on_spot(c, m, len);
    } else if (!talk_ok(c)) {
      return;
    } else if (strcmp(t, "state") == 0) {
      GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
      if (skim_up_state_parse(m, len, NULL, add_item, a)) {
        if (c->on) { g_ptr_array_unref(c->on); }
        c->on = a;
        if (c->u->cfg.state_cb) {
          g_ptr_array_add(a, NULL);
          const SkimSrvStation st = station(c);
          c->u->cfg.state_cb(&st, (const char *const *)a->pdata, c->u->cfg.user);
          g_ptr_array_remove_index(a, a->len - 1);
        }
      } else {
        g_ptr_array_unref(a);
      }
    } else if (strcmp(t, "band") == 0) {
      SkimUpBand b;
      if (!skim_up_band_parse(m, len, &b)) { return; }
      if (b.i == 0) {                             /* from the first: all of them anew */
        g_free(c->bands);
        c->bands = g_new0(SkimUpBand, b.of);
        c->bands_of = b.of;
        c->bands_n = 0;
      }
      if (c->bands && b.of == c->bands_of && b.i == c->bands_n) { c->bands[c->bands_n++] = b; }
    }
  }
}

static void on_closed(SoupWebsocketConnection *ws, gpointer data) {
  Conn *c = data;
  (void)ws;
  go_offline(c);
  g_hash_table_remove(c->u->conns, GUINT_TO_POINTER(c->id));
}

/* its connections (all), those not signed in yet (new) */
static guint addr_count(SkimSrvUp *u, const char *who, guint *new) {
  guint n = 0;
  *new = 0;
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, u->conns);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const Conn *c = v;
    if (strcmp(c->who, who) == 0) { n++; }
    if (c->phase == C_CHALLENGE || c->phase == C_CHECKING) { (*new)++; }
  }
  return n;
}

static void on_ws(SoupServer *srv, SoupServerMessage *msg, const char *path, SoupWebsocketConnection *ws,
                  gpointer data) {
  SkimSrvUp *u = data;
  (void)srv;
  (void)path;
  char *addr = skim_srv_remote(msg), *who = skim_srv_group(addr);
  SoupMessageHeaders *rq = soup_server_message_get_request_headers(msg);
  guint new = 0;
  if (soup_message_headers_get_one(rq, "Origin") || addr_count(u, who, &new) >= PER_ADDR || new >= WAITING_MAX) {
    /* a browser's page cannot speak for a station; nor one address for many */
    soup_websocket_connection_close(ws, SOUP_WEBSOCKET_CLOSE_POLICY_VIOLATION, "refused");
    g_free(addr);
    g_free(who);
    return;
  }
  Conn *c = g_new0(Conn, 1);
  c->id = ++u->next_id;
  c->u = u;
  c->ws = g_object_ref(ws);
  c->addr = addr;
  c->who = who;
  c->born = g_get_monotonic_time();
  GSocket *sock = soup_server_message_get_socket(msg);
  c->sock = sock ? g_object_ref(sock) : NULL;
  c->meter.got = TRUE;                         /* from here on */
  skim_srv_meter_ok(&c->meter, c->sock, UNFRAMED_NEW);
  soup_websocket_connection_set_max_incoming_payload_size(ws, SKIM_UP_MAX_TEXT + 1024);   /* till it is welcome */
  soup_websocket_connection_set_keepalive_interval(ws, 30);
  g_hash_table_replace(u->conns, GUINT_TO_POINTER(c->id), c);
  g_signal_connect(ws, "message", G_CALLBACK(on_message), c);
  g_signal_connect(ws, "closed", G_CALLBACK(on_closed), c);
  guint8 rnd[32];
  if (RAND_bytes(rnd, sizeof(rnd)) != 1) {     /* a nonce must be unguessable */
    soup_websocket_connection_close(ws, SOUP_WEBSOCKET_CLOSE_SERVER_ERROR, "no randomness");
    return;
  }
  char *n64 = g_base64_encode(rnd, sizeof(rnd));
  g_strlcpy(c->nonce, n64, sizeof(c->nonce));
  g_free(n64);
  SkimUpChallenge ch = { .proto = SKIM_UP_PROTO };
  g_strlcpy(ch.nonce, c->nonce, sizeof(ch.nonce));
  g_strlcpy(ch.server, u->name, sizeof(ch.server));
  char *j = skim_up_challenge_json(&ch);
  send_json(c, j);
  g_free(j);
}

/* Once a second: acknowledgements, the unanswered challenges closed, the
 * sessions saved each minute. */
static gboolean tick(gpointer data) {
  SkimSrvUp *u = data;
  const gint64 now = g_get_monotonic_time();
  GPtrArray *late = g_ptr_array_new(), *over = g_ptr_array_new();
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, u->conns);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    Conn *c = v;
    if (!skim_srv_meter_ok(&c->meter, c->sock, c->phase == C_UP ? UNFRAMED_MAX : UNFRAMED_NEW) ||
        (!skim_srv_sock_takes(c->sock, &c->deaf_at) && now - c->deaf_at > DEAF_S * G_USEC_PER_SEC)) {
      g_ptr_array_add(over, c);
      continue;
    }
    if (c->phase == C_UP && c->last_s > c->acked) {
      char *a = g_strdup_printf("{\"t\":\"ack\",\"s\":%" G_GUINT64_FORMAT "}", c->last_s);
      send_json(c, a);
      g_free(a);
      c->acked = c->last_s;
      skim_srv_clients_session_set(u->cfg.clients, c->call, c->h.sess, c->last_s);
    } else if (c->phase == C_CHALLENGE && now - c->born > CHALLENGE_S * G_USEC_PER_SEC) {
      g_ptr_array_add(late, c);
    }
  }
  for (guint i = 0; i < late->len; i++) {
    Conn *c = late->pdata[i];
    refuse(c, "proto", "no hello in time");
  }
  g_ptr_array_free(late, TRUE);
  for (guint i = 0; i < over->len; i++) {
    Conn *c = over->pdata[i];
    const guint id = c->id;                      /* (refuse may free it) */
    refuse(c, "proto", c->deaf_at ? "it does not read what it is sent" : "a message without an end");
    /* no farewell: what is half in, or waits for it, goes at once */
    g_hash_table_remove(u->conns, GUINT_TO_POINTER(id));
  }
  g_ptr_array_free(over, TRUE);
  if (now - u->saved_at > 60 * G_USEC_PER_SEC) {
    u->saved_at = now;
    g_hash_table_iter_init(&it, u->online);      /* a crash: at most a minute off */
    while (g_hash_table_iter_next(&it, &k, &v)) { seen(v); }
    g_hash_table_iter_init(&it, u->left);        /* full again by now */
    while (g_hash_table_iter_next(&it, &k, &v)) {
      if (now - ((SkimSrvBucket *)v)->at > 60 * G_USEC_PER_SEC) { g_hash_table_iter_remove(&it); }
    }
    skim_srv_clients_save(u->cfg.clients);
  }
  return G_SOURCE_CONTINUE;
}

SkimSrvUp *skim_srv_up_new(SoupServer *srv, const SkimSrvUpConfig *cfg) {
  SkimSrvUp *u = g_new0(SkimSrvUp, 1);
  u->cfg = *cfg;
  if (!u->cfg.max_stations) { u->cfg.max_stations = 500; }
  if (!u->cfg.spots_per_min) { u->cfg.spots_per_min = 600; }
  u->hosts = g_strdupv((char **)cfg->hosts);
  for (char **h = u->hosts; h && *h; h++) {
    char *l = g_ascii_strdown(*h, -1);
    g_free(*h);
    *h = l;
  }
  u->name = g_strdup(cfg->name ? cfg->name : "");
  u->conns = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, conn_free);
  u->online = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  u->left = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  u->guests = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  char *protos[] = { (char *)SKIM_UP_SUBPROTO, NULL };
  soup_server_add_websocket_handler(srv, "/up", NULL, protos, on_ws, u, NULL);
  u->tick = g_timeout_add_seconds(1, tick, u);
  u->saved_at = g_get_monotonic_time();
  the_up = u;
  return u;
}

void skim_srv_up_free(SkimSrvUp *u) {
  if (!u) { return; }
  the_up = NULL;
  g_source_remove(u->tick);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, u->online);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const Conn *c = v;
    skim_srv_clients_session_set(u->cfg.clients, c->call, c->h.sess, c->last_s);
    seen(c);
  }
  g_hash_table_destroy(u->online);
  g_hash_table_destroy(u->conns);
  g_hash_table_destroy(u->left);
  g_hash_table_destroy(u->guests);
  g_strfreev(u->hosts);
  g_free(u->name);
  g_free(u);
}

gboolean skim_srv_up_relay_send(SkimSrvUp *u, const char *call, GBytes *frame) {
  Conn *c = call ? g_hash_table_lookup(u->online, call) : NULL;
  if (!c || !c->h.wf || !c->ws || soup_websocket_connection_get_state(c->ws) != SOUP_WEBSOCKET_STATE_OPEN) {
    return FALSE;
  }
  if (!skim_srv_sock_takes(c->sock, &c->deaf_at)) { return FALSE; }     /* it would wait here */
  gsize n = 0;
  const void *d = g_bytes_get_data(frame, &n);
  soup_websocket_connection_send_binary(c->ws, d, n);
  return TRUE;
}

gboolean skim_srv_up_kick(SkimSrvUp *u, const char *call, const char *why, const char *text) {
  Conn *c = call ? g_hash_table_lookup(u->online, call) : NULL;
  if (!c) { return FALSE; }
  refuse(c, why, text);
  return TRUE;
}

gboolean skim_srv_up_shares(SkimSrvUp *u, const char *call) {
  const Conn *c = call ? g_hash_table_lookup(u->online, call) : NULL;
  return c && c->h.wf;
}

gboolean skim_srv_up_caps(SkimSrvUp *u, const char *call, guint *users, guint *per_ip) {
  const Conn *c = call ? g_hash_table_lookup(u->online, call) : NULL;
  if (!c || !c->h.caps) { return FALSE; }
  *users = c->h.users;
  *per_ip = c->h.per_ip;
  return TRUE;
}

char *skim_srv_up_bands_json(SkimSrvUp *u, const char *call) {
  const Conn *c = g_hash_table_lookup(u->online, call);
  if (!c) { return NULL; }
  GString *o = g_string_new("{\"ok\":true,\"call\":\"");
  skim_json_append(o, c->call);
  g_string_append(o, "\",\"bands\":");
  if (!c->bands || c->bands_n < c->bands_of) {    /* a station of before says none */
    g_string_append(o, "null}");
    return g_string_free(o, FALSE);
  }
  for (guint i = 0; i < c->bands_n; i++) {
    const SkimUpBand *b = &c->bands[i];
    g_string_append_printf(o, "%s{\"band\":\"%s\",\"lo\":%" G_GUINT64_FORMAT ",\"hi\":%" G_GUINT64_FORMAT ",\"in\":%u,\"modes\":\"%s\"",
                           i ? "," : "[", b->band, b->lo, b->hi, b->in, b->modes);   /* (checked: letters, digits, =.,-) */
    if (b->ext_said) { g_string_append_printf(o, ",\"ext\":\"%s\"", b->ext); }
    g_string_append_c(o, '}');
  }
  g_string_append(o, "]}");
  return g_string_free(o, FALSE);
}

char *skim_srv_up_offline_json(SkimSrvUp *u, gint64 since) {
  return skim_srv_clients_offline_json(u->cfg.clients, u->online, since);
}

char *skim_srv_up_json(SkimSrvUp *u, GHashTable *counts) {
  GString *o = g_string_new("[");
  GList *keys = g_list_sort(g_hash_table_get_keys(u->online), (GCompareFunc)strcmp);
  for (GList *l = keys; l; l = l->next) {
    const Conn *c = g_hash_table_lookup(u->online, l->data);
    g_string_append_printf(o, "%s{\"call\":\"", o->len > 1 ? "," : "");
    skim_json_append(o, c->call);
    g_string_append(o, "\",\"loc\":\"");
    skim_json_append(o, c->h.loc);
    g_string_append(o, "\",\"name\":\"");
    skim_json_append(o, c->h.name);
    g_string_append(o, "\",\"version\":\"");
    skim_json_append(o, c->h.version);
    g_string_append_printf(o, "\",\"wf\":%s,\"stats\":%s,\"time\":%s,\"since\":%" G_GINT64_FORMAT ",\"spots\":%" G_GUINT64_FORMAT
                           ",\"dropped\":%" G_GUINT64_FORMAT ",\"on\":[",
                           c->h.wf ? "true" : "false", c->h.wf && c->h.stats ? "true" : "false",
                           c->h.wf && c->h.time ? "true" : "false", c->since, c->spots, c->dropped);

    for (guint i = 0; c->on && i < c->on->len; i++) {
      g_string_append_printf(o, "%s\"", i ? "," : "");
      skim_json_append(o, c->on->pdata[i]);
      g_string_append_c(o, '"');
    }
    g_string_append_c(o, ']');
    if (counts) { g_string_append_printf(o, ",\"spots30\":%u", GPOINTER_TO_UINT(g_hash_table_lookup(counts, c->call))); }
    g_string_append_c(o, '}');
  }
  g_list_free(keys);
  g_string_append_c(o, ']');
  return g_string_free(o, FALSE);
}
