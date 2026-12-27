/* Gate wsjtx-udp: FT8/FT4 to the RBN — WSJT-X's UDP messages to the RBN
 * Aggregator's FT# source (src/headless/wsjtx_udp.c, docs/RBN.md "FT8 and
 * FT4").
 *
 *  1. Status and Decode byte for byte as the ones RBN Aggregator 6.7 took
 *     under Wine (2026-12-20: "spot generated", the spot at the Status'
 *     dial), the Heartbeat's fields.
 *  2. The sender against local listeners: two threads' batches of four
 *     dials, a dial its own port (the first + its index, by frequency) — on
 *     each port only its dial: a Heartbeat first, every Decode after a
 *     Status of its own id, dial and mode, each once; only what the
 *     Aggregator spots (CQ, "call call R-report") goes, the counters.
 *  3. Heartbeats on their own for the ids heard; "::ffff:127.0.0.1" goes to
 *     127.0.0.1; no target = nothing out, counted; a new port is followed, a
 *     dial not added comes after the others; a batch of nothing it spots
 *     sends nothing.
 */
#include <gio/gio.h>
#include <stdio.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>

#include "headless/wsjtx_udp.h"
#include "test_ports.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
  fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

/* what the Aggregator took (tools: ~/aggtest wsjtx_send.py, the same layout) */
static const char REF_STATUS[] =
  "adbccbda000000020000000100000013496f6e6f53706f747465722032306d204654380000000000d6c090000000034654"
  "38000000000000000000000003465438000001000005dc000005dc000000064f4b31485241000000064a4f36305741000000"
  "0000000000000000000000000000000f0000000b496f6e6f53706f7474657200000000";
static const char REF_DECODE[] =
  "adbccbda000000020000000200000013496f6e6f53706f747465722032306d20465434010240e58cfffffff43fc999999999"
  "999a00000258000000012b000000124f4b3141414120444c3242424220522d30370000";

static char *hex(GBytes *b) {
  gsize n;
  const guint8 *p = g_bytes_get_data(b, &n);
  GString *o = g_string_new(NULL);
  for (gsize i = 0; i < n; i++) { g_string_append_printf(o, "%02x", p[i]); }
  return g_string_free(o, FALSE);
}

/* ---- a reader of what arrives -------------------------------------------------- */

typedef struct {
  const guint8 *p;
  gsize n, at;
  gboolean bad;
} Rd;

static guint32 rd_u32(Rd *r) {
  if (r->at + 4 > r->n) {
    r->bad = TRUE;
    return 0;
  }
  guint32 v;
  memcpy(&v, r->p + r->at, 4);
  r->at += 4;
  return GUINT32_FROM_BE(v);
}
static guint64 rd_u64(Rd *r) {
  const guint64 hi = rd_u32(r);
  return hi << 32 | rd_u32(r);
}
static guint8 rd_u8(Rd *r) {
  if (r->at + 1 > r->n) {
    r->bad = TRUE;
    return 0;
  }
  return r->p[r->at++];
}
static char *rd_str(Rd *r) {
  const guint32 n = rd_u32(r);
  if (n == 0xffffffffu) { return NULL; }
  if (r->bad || r->at + n > r->n) {
    r->bad = TRUE;
    return NULL;
  }
  char *s = g_strndup((const char *)r->p + r->at, n);
  r->at += n;
  return s;
}

typedef struct {
  guint   sock;                                  /* which listener (its dial)    */
  guint32 type;
  char   *id;
  guint64 dial;                                  /* Status                       */
  char   *mode;                                  /* Status: FT8/FT4; Decode: ~/+  */
  char   *msg;                                   /* Decode                       */
  char   *version;                               /* Heartbeat                    */
} Msg;

static void msg_clear(Msg *m) {
  g_free(m->id);
  g_free(m->mode);
  g_free(m->msg);
  g_free(m->version);
  memset(m, 0, sizeof *m);
}

static gboolean parse(const guint8 *p, gsize n, Msg *m) {
  Rd r = { p, n, 0, FALSE };
  memset(m, 0, sizeof *m);
  if (rd_u32(&r) != SKIM_WSJTX_MAGIC || rd_u32(&r) != SKIM_WSJTX_SCHEMA) { return FALSE; }
  m->type = rd_u32(&r);
  m->id = rd_str(&r);
  if (m->type == 0) {
    rd_u32(&r);
    m->version = rd_str(&r);
    g_free(rd_str(&r));
  } else if (m->type == 1) {
    m->dial = rd_u64(&r);
    m->mode = rd_str(&r);
  } else if (m->type == 2) {
    rd_u8(&r);
    rd_u32(&r);
    rd_u32(&r);
    rd_u64(&r);
    rd_u32(&r);
    m->mode = rd_str(&r);
    m->msg = rd_str(&r);
    rd_u8(&r);
    rd_u8(&r);
    if (r.at != r.n) { r.bad = TRUE; }
  }
  return !r.bad;
}

/* n listeners on consecutive ports (the dials'), *base the first */
static gboolean listeners(guint n, GSocket **s, guint16 *base) {
  GInetAddress *lo = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
  gboolean ok = FALSE;
  for (int tries = 0; tries < 100 && !ok; tries++) {
    const guint16 p0 = skim_test_ports(n);        /* free and this gate's (test_ports.h) */
    if (!p0) { break; }
    ok = TRUE;
    for (guint i = 0; i < n; i++) {
      s[i] = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_DATAGRAM, G_SOCKET_PROTOCOL_UDP, NULL);
      GSocketAddress *a = g_inet_socket_address_new(lo, (guint16)(p0 + i));
      const gboolean b = g_socket_bind(s[i], a, FALSE, NULL);
      g_object_unref(a);
      if (!b) {
        for (guint j = 0; j <= i; j++) { g_clear_object(&s[j]); }
        ok = FALSE;
        break;
      }
      g_socket_set_option(s[i], SOL_SOCKET, SO_RCVBUF, 4 << 20, NULL);
    }
    if (ok) { *base = p0; }
  }
  g_object_unref(lo);
  return ok;
}

static void listeners_free(guint n, GSocket **s) {
  for (guint i = 0; i < n; i++) { g_clear_object(&s[i]); }
}

/* every datagram on the n listeners until quiet for quiet_ms (or max), parsed */
/* the sender counts a batch once its last datagram is out: the receiver may have it first (a run under
   load read 237 of 240) — wait up to a second for the count to come, then read it */
static guint64 sent_settled(SkimHdWsjtx *w, guint64 want) {
  for (guint i = 0; i < 200 && skim_hd_wsjtx_sent(w) < want; i++) { g_usleep(5000); }
  return skim_hd_wsjtx_sent(w);
}

static GArray *drain(guint n, GSocket **s, guint quiet_ms, guint max) {
  GArray *out = g_array_new(FALSE, TRUE, sizeof(Msg));
  g_array_set_clear_func(out, (GDestroyNotify)msg_clear);
  guint8 buf[2048];
  struct pollfd pf[8];
  for (guint i = 0; i < n; i++) { pf[i] = (struct pollfd){ .fd = g_socket_get_fd(s[i]), .events = POLLIN }; }
  while (out->len < max) {
    if (poll(pf, n, (int)quiet_ms) <= 0) { break; }
    for (guint i = 0; i < n; i++) {
      if (!(pf[i].revents & POLLIN)) { continue; }
      const gssize got = g_socket_receive(s[i], (char *)buf, sizeof buf, NULL, NULL);
      if (got <= 0) { continue; }
      Msg m;
      if (!parse(buf, (gsize)got, &m)) {
        CHECK(FALSE, "a datagram that does not parse (%zd B)", got);
        msg_clear(&m);
        continue;
      }
      m.sock = i;
      g_array_append_val(out, m);
    }
  }
  return out;
}

/* ---- 2: two threads, four dials ------------------------------------------------- */

/* by frequency: added in this order, their ports the first + k */
static const struct { const char *band; gboolean ft4; double dial; } DIAL[4] = {
  { "80m", FALSE, 3573000 }, { "40m", FALSE, 7074000 }, { "20m", FALSE, 14074000 }, { "20m", TRUE, 14080000 },
};
#define BATCHES 40
#define PER     3

typedef struct { SkimHdWsjtx *w; guint first; } Prod;

static gpointer produce(gpointer data) {
  Prod *p = data;
  for (guint i = 0; i < BATCHES; i++) {
    const guint k = p->first + (i & 1);         /* this thread's two dials, by turns */
    SkimHdWsjtxDecode d[PER + 2];
    char msg[PER][40];
    for (guint j = 0; j < PER; j++) {
      /* the message names its dial: the reader checks it came on its port, after its Status;
       * a CQ, or a caller's "R-report" (the Aggregator spots both) */
      if (j == PER - 1) {
        g_snprintf(msg[j], sizeof msg[j], "OK1ABC K%uX%02u%u R-07", k, i, j);
      } else {
        g_snprintf(msg[j], sizeof msg[j], "CQ K%uX%02u%u JO60", k, i, j);
      }
      d[j] = (SkimHdWsjtxDecode){ .t_ms = 1766225400000 + i * 15000, .snr = -10, .dt = 0.1, .df = 500 + 100 * j,
                                  .msg = msg[j] };
    }
    /* … and two it drops: not sent */
    d[PER] = (SkimHdWsjtxDecode){ .t_ms = 1766225400000, .snr = -3, .df = 900, .msg = "OK1ABC W9XYZ -12" };
    d[PER + 1] = (SkimHdWsjtxDecode){ .t_ms = 1766225400000, .snr = -3, .df = 900, .msg = "W9XYZ OK1ABC RR73" };
    skim_hd_wsjtx_batch(p->w, DIAL[k].band, DIAL[k].ft4, DIAL[k].dial, d, PER + 2);
    g_usleep(300);
  }
  return NULL;
}

static gboolean has_decode(GArray *got, guint sock, const char *msg) {
  for (guint i = 0; i < got->len; i++) {
    const Msg *m = &g_array_index(got, Msg, i);
    if (m->type == 2 && m->sock == sock && g_strcmp0(m->msg, msg) == 0) { return TRUE; }
  }
  return FALSE;
}

int main(void) {
  /* 1. the bytes */
  {
    GBytes *st = skim_wsjtx_status("IonoSpotter 20m FT8", 14074000, "FT8", "OK1HRA", "JO60WA", 15);
    char *h = hex(st);
    CHECK(strcmp(h, REF_STATUS) == 0, "Status:\n got %s\nwant %s", h, REF_STATUS);
    g_free(h);
    g_bytes_unref(st);
    GBytes *de = skim_wsjtx_decode("IonoSpotter 20m FT4", 37807500, -12, 0.2, 600, TRUE, "OK1AAA DL2BBB R-07");
    h = hex(de);
    CHECK(strcmp(h, REF_DECODE) == 0, "Decode:\n got %s\nwant %s", h, REF_DECODE);
    g_free(h);
    g_bytes_unref(de);
    GBytes *hb = skim_wsjtx_heartbeat("IonoSpotter 40m FT8");
    gsize n;
    const guint8 *p = g_bytes_get_data(hb, &n);
    Msg m;
    CHECK(parse(p, n, &m) && m.type == 0 && g_strcmp0(m.id, "IonoSpotter 40m FT8") == 0 &&
          g_strcmp0(m.version, SKIMMER_VERSION) == 0, "Heartbeat");
    msg_clear(&m);
    g_bytes_unref(hb);
  }
  /* what the Aggregator spots (tried 2026-12-20) */
  {
    static const struct { const char *msg; gboolean yes; } T[] = {
      { "CQ DL1ABC JO62", TRUE }, { "CQ DX W1AW FN31", TRUE }, { "CQ POTA G4EDG/P IO70", TRUE },
      { "CQ RA0SCZ", TRUE }, { "OK1AAA DL2BBB R-07", TRUE }, { "OK1AAA DL2BBB R+05", TRUE },
      { "OK1XYZ F5ABC -12", FALSE }, { "OK1EEE DL4FFF JO40", FALSE }, { "DL5GGG OK1HHH RR73", FALSE },
      { "DL5GGG OK1HHH 73", FALSE }, { "OK1AAA DL2BBB R-7", FALSE }, { "OK1AAA DL2BBB RR-07", FALSE },
      { "CQ", FALSE }, { "", FALSE }, { NULL, FALSE }, { "QRZ OK1ABC JO60", FALSE },
    };
    for (guint i = 0; i < G_N_ELEMENTS(T); i++) {
      CHECK(skim_wsjtx_aggregator_spots(T[i].msg) == T[i].yes, "spots \"%s\": want %d", T[i].msg ? T[i].msg : "NULL",
            T[i].yes);
    }
  }

  GSocket *ls[4];
  guint16 port;
  if (!listeners(4, ls, &port)) {
    fprintf(stderr, "wsjtx-udp: no 4 free ports in a row\n");
    return 1;
  }
  SkimHdWsjtx *w = skim_hd_wsjtx_new("OK1HRA", "JO60WA");
  /* its thread running before the test's timing comes, as on CI's runner (v0.18.1's first build: the
     Heartbeats then waited for the 15-s period and 3c heard none) */
  g_usleep(20000);
  skim_hd_wsjtx_set_test(w, 400);
  for (guint k = 0; k < 4; k++) {
    CHECK(skim_hd_wsjtx_add_dial(w, DIAL[k].band, DIAL[k].ft4, DIAL[k].dial) == k, "dial %u's index", k);
  }
  CHECK(skim_hd_wsjtx_add_dial(w, "40m", FALSE, 7074000.2) == 1, "a dial again: its own index");
  {
    char *j = skim_hd_wsjtx_dials_json(w);
    CHECK(strstr(j, "{\"band\":\"80m\",\"mode\":\"FT8\",\"dial\":3573000,\"port\":0}") != NULL, "no port yet: %s", j);
    g_free(j);
  }

  /* 3a. no target: nothing goes, counted (what it spots: 1 of 2) */
  {
    const SkimHdWsjtxDecode d[2] = { { .snr = -5, .df = 900, .msg = "CQ OK1NUL JO60" },
                                     { .snr = -5, .df = 900, .msg = "OK1NUL W1AW 73" } };
    skim_hd_wsjtx_batch(w, "20m", FALSE, 14074000, d, 2);
    GArray *got = drain(4, ls, 300, 10);
    CHECK(got->len == 0, "no target: %u datagrams", got->len);
    CHECK(skim_hd_wsjtx_failed(w) == 1, "no target: failed %" G_GUINT64_FORMAT, skim_hd_wsjtx_failed(w));
    g_array_unref(got);
  }

  /* 2. two threads, four dials, through "::ffff:127.0.0.1" (3b) */
  skim_hd_wsjtx_set_target(w, "::ffff:127.0.0.1", port);
  {
    char *j = skim_hd_wsjtx_dials_json(w), want[96];
    g_snprintf(want, sizeof want, "{\"band\":\"20m\",\"mode\":\"FT4\",\"dial\":14080000,\"port\":%u}", port + 3u);
    CHECK(strstr(j, want) != NULL, "the dials' ports: %s", j);
    g_free(j);
  }
  Prod pa = { w, 0 }, pb = { w, 2 };
  GThread *ta = g_thread_new("prod-a", produce, &pa), *tb = g_thread_new("prod-b", produce, &pb);
  const guint want = 2 * BATCHES * (PER + 1) + 4;    /* decodes, Statuses, a Heartbeat a port */
  GArray *got = drain(4, ls, 300, want);
  g_thread_join(ta);
  g_thread_join(tb);
  {
    const Msg *st[4] = { 0 };
    gboolean heard[4] = { 0 };
    guint hb = 0, sts = 0, decs = 0, order = 0;
    GHashTable *msgs = g_hash_table_new(g_str_hash, g_str_equal);
    for (guint i = 0; i < got->len; i++) {
      const Msg *m = &g_array_index(got, Msg, i);
      const guint k = m->sock;
      char want_id[40];
      g_snprintf(want_id, sizeof want_id, "IonoSpotter %s %s", DIAL[k].band, DIAL[k].ft4 ? "FT4" : "FT8");
      CHECK(g_strcmp0(m->id, want_id) == 0, "port %u (dial %u) got %s's", port + k, k, m->id);
      if (m->type == 0) {
        hb++;
        heard[k] = TRUE;
        continue;
      }
      if (!heard[k]) { order++; }               /* its Heartbeat came first */
      if (m->type == 1) {
        sts++;
        st[k] = m;
        CHECK(m->dial == (guint64)DIAL[k].dial && g_strcmp0(m->mode, DIAL[k].ft4 ? "FT4" : "FT8") == 0,
              "port %u: Status %" G_GUINT64_FORMAT " %s", port + k, m->dial, m->mode);
        continue;
      }
      decs++;
      /* "CQ K<k>X<i><j> JO60" / "OK1ABC K<k>X<i><j> R-07": on its own port, after its Status */
      guint mk = 9;
      if (sscanf(m->msg, "CQ K%u", &mk) != 1) { sscanf(m->msg, "OK1ABC K%u", &mk); }
      CHECK(mk == k && st[k] && g_strcmp0(m->mode, DIAL[k].ft4 ? "+" : "~") == 0,
            "decode \"%s\" on port %u (dial %u)", m->msg, port + k, k);
      CHECK(!g_hash_table_contains(msgs, m->msg), "decode \"%s\" twice", m->msg);
      g_hash_table_add(msgs, m->msg);
    }
    CHECK(order == 0, "%u datagrams on a port before its Heartbeat", order);
    CHECK(sts == 2 * BATCHES, "%u Statuses, want %u", sts, 2 * BATCHES);
    CHECK(decs == 2 * BATCHES * PER, "%u decodes, want %u (none it drops)", decs, 2 * BATCHES * PER);
    CHECK(hb >= 4, "%u Heartbeats", hb);
    const guint64 sent = sent_settled(w, 2 * BATCHES * PER);
    CHECK(sent == 2 * BATCHES * PER, "sent %" G_GUINT64_FORMAT, sent);
    CHECK(skim_hd_wsjtx_failed(w) == 1, "failed %" G_GUINT64_FORMAT, skim_hd_wsjtx_failed(w));
    g_hash_table_destroy(msgs);
  }
  g_array_unref(got);

  /* 3c. the Heartbeats on their own (every 400 ms here), each dial on its port */
  {
    GArray *hb = drain(4, ls, 1000, 8);
    guint on[4] = { 0 };
    for (guint i = 0; i < hb->len; i++) {
      const Msg *m = &g_array_index(hb, Msg, i);
      CHECK(m->type == 0, "a type %u on its own", m->type);
      on[m->sock]++;
    }
    CHECK(on[0] && on[1] && on[2] && on[3], "Heartbeats on the ports: %u %u %u %u", on[0], on[1], on[2], on[3]);
    g_array_unref(hb);
  }

  /* 3d. a new first port is followed; a dial not added comes after the others (index 4) */
  {
    GSocket *l2[5];
    guint16 port2;
    CHECK(listeners(5, l2, &port2), "5 free ports");
    skim_hd_wsjtx_set_target(w, "127.0.0.1", port2);
    const SkimHdWsjtxDecode a = { .t_ms = 1766225400000, .snr = -3, .df = 1200, .msg = "CQ OK1NEW JO60" };
    const SkimHdWsjtxDecode b = { .t_ms = 1766225400000, .snr = -4, .df = 1300, .msg = "CQ OK1TWO JO60" };
    skim_hd_wsjtx_batch(w, "17m", FALSE, 18100000, &a, 1);
    skim_hd_wsjtx_batch(w, "20m", FALSE, 14074000, &b, 1);
    /* 3e. a batch of nothing it spots: nothing, not even its Status */
    const SkimHdWsjtxDecode c = { .t_ms = 1766225400000, .snr = -4, .df = 1300, .msg = "OK1TWO W1AW RR73" };
    skim_hd_wsjtx_batch(w, "40m", FALSE, 7074000, &c, 1);
    GArray *g2 = drain(5, l2, 500, 20);
    CHECK(has_decode(g2, 4, "CQ OK1NEW JO60"), "17m (not added) on the 5th port (%u datagrams)", g2->len);
    CHECK(has_decode(g2, 2, "CQ OK1TWO JO60"), "20m FT8 on the new 3rd port");
    for (guint i = 0; i < g2->len; i++) {
      const Msg *m = &g_array_index(g2, Msg, i);
      CHECK(m->sock != 1 || m->type == 0, "40m sent a type %u for a batch of nothing", m->type);
    }
    g_array_unref(g2);
    listeners_free(5, l2);
  }

  /* 4. two dials of one band and mode (6 m FT8: 50.313 and 50.323): each a WSJT-X of its own name, its
   * Status with its own dial, its Heartbeats on its own port */
  {
    GSocket *l3[3];
    guint16 port3;
    CHECK(listeners(3, l3, &port3), "3 free ports");
    SkimHdWsjtx *w2 = skim_hd_wsjtx_new("OK1HRA", "JO60WA");
    g_usleep(20000);
    skim_hd_wsjtx_set_test(w2, 400);
    CHECK(skim_hd_wsjtx_add_dial(w2, "6m", FALSE, 50313000) == 0 && skim_hd_wsjtx_add_dial(w2, "6m", TRUE, 50318000) == 1 &&
          skim_hd_wsjtx_add_dial(w2, "6m", FALSE, 50323000) == 2, "6 m: three dials, three ports");
    skim_hd_wsjtx_set_target(w2, "127.0.0.1", port3);
    const SkimHdWsjtxDecode a = { .t_ms = 1766225400000, .snr = -3, .df = 1200, .msg = "CQ OK1EUR JO60" };
    const SkimHdWsjtxDecode b = { .t_ms = 1766225400000, .snr = -4, .df = 1300, .msg = "CQ W1DX FN42" };
    skim_hd_wsjtx_batch(w2, "6m", FALSE, 50313000, &a, 1);
    skim_hd_wsjtx_batch(w2, "6m", FALSE, 50323000, &b, 1);
    GArray *g3 = drain(3, l3, 1000, 10);          /* 2 × (Heartbeat, Status, Decode) + later Heartbeats */
    static const char *const ID[3] = { "IonoSpotter 6m FT8", NULL, "IonoSpotter 6m FT8 50323" };
    static const guint64 AT[3] = { 50313000, 0, 50323000 };
    guint hb[3] = { 0 };
    for (guint i = 0; i < g3->len; i++) {
      const Msg *m = &g_array_index(g3, Msg, i);
      CHECK(ID[m->sock] && g_strcmp0(m->id, ID[m->sock]) == 0, "6 m: port %u got \"%s\"'s", m->sock, m->id);
      if (m->type == 0) { hb[m->sock]++; }
      if (m->type == 1) { CHECK(m->dial == AT[m->sock], "6 m: port %u: Status %" G_GUINT64_FORMAT, m->sock, m->dial); }
    }
    CHECK(has_decode(g3, 0, "CQ OK1EUR JO60") && has_decode(g3, 2, "CQ W1DX FN42"), "6 m: each decode on its dial's port");
    CHECK(hb[0] >= 2 && hb[2] >= 2, "6 m: Heartbeats on both FT8 ports, the first and later: %u, %u", hb[0], hb[2]);
    g_array_unref(g3);
    skim_hd_wsjtx_free(w2);
    listeners_free(3, l3);
  }

  skim_hd_wsjtx_free(w);
  listeners_free(4, ls);
  if (fails) {
    fprintf(stderr, "wsjtx-udp: %d failed\n", fails);
    return 1;
  }
  printf("wsjtx-udp: ok\n");
  return 0;
}
