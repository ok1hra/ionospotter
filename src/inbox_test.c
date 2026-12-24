/* inbox_test.c — gate 'inbox': the station's messages (inbox.h, js8_inbox.h).
 *
 * The watched calls (a call in any form, a group itself only), the store
 * (a message once, a link's chat in one, the newest SKIM_HD_INBOX_MAX, kept
 * across a restart with its id, the JSON a LAN viewer and the manager get,
 * deleting), and JS8's messages put together from WIFILT's own frames
 * (tests/js8/inbox-vectors.txt, tests/js8/make-inbox-vectors.js): to the
 * call, its /P, a compound addressee, a group; a relay and MSG TO: for it
 * further on; single frames; what is no message for it (another station, a
 * heartbeat's answer); a message cut — a frame lost, the last one never
 * heard, another transmission on the channel —, a wrong checksum, a deep
 * unconfirmed sender, a frame twice (merged decoding), the frames out of
 * order.
 *
 *   ionospotter-inbox-test <inbox-vectors.txt> <js8-jsc.bin>
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "headless/inbox.h"
#include "headless/js8_inbox.h"
#include "headless/js8_unpack.h"
#include "test_tmp.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

typedef struct { char raw[16]; int type; char text[96]; } VF;
typedef struct {
  char name[24], from[20], to[20], cmd[16], payload[256];
  int ok;
  VF f[12];
  guint nf;
} VM;

static VM ms[32];
static guint nm;

static const VM *vec(const char *name) {
  for (guint i = 0; i < nm; i++) {
    if (!strcmp(ms[i].name, name)) { return &ms[i]; }
  }
  printf("  FAIL no vector %s\n", name);
  fails++;
  return &ms[0];
}

static char *unb64(const char *s) {
  if (!strcmp(s, "-")) { return g_strdup(""); }
  gsize n = 0;
  guchar *d = g_base64_decode(s, &n);
  char *t = g_strndup((const char *)d, n);
  g_free(d);
  return t;
}

/* ---- the JS8 assembler -------------------------------------------------------- */

static const char *const WATCHED[] = { "OK1HRA", "@EMCOMM", NULL };

static gboolean watch(const char *call, gpointer user) {
  (void)user;
  for (const char *const *w = WATCHED; *w; w++) {
    if (skim_hd_inbox_call_match(*w, call)) { return TRUE; }
  }
  return FALSE;
}

#define PERIOD 15000
static const gint64 T0 = 1798000005000 / PERIOD * PERIOD;

/* frames idx[] of m, each in its own period from T0 (slot = idx + shift),
 * through the assembler; the messages it gave */
static void feed_into(SkimJs8Inbox *a, const VM *m, const guint *idx, guint n, gboolean trusted, gint64 shift,
                      GArray *out) {
  for (guint k = 0; k < n; k++) {
    const VF *f = &m->f[idx[k]];
    SkimJs8Frame fr;
    skim_js8_unpack(f->raw, f->type, &fr);
    skim_js8_inbox_frame(a, 3, 0, PERIOD, T0 + ((gint64)idx[k] + shift) * PERIOD, 1500.0 + (idx[k] & 1) * 2.0,
                         -12 - (int)idx[k], f->raw, f->type, &fr, trusted, out);
  }
}

static GArray *run(const SkimJs8Jsc *jsc, const VM *m, const guint *idx, guint n, gboolean trusted, gboolean expire) {
  SkimJs8Inbox *a = skim_js8_inbox_new(jsc, watch, NULL);
  GArray *out = g_array_new(FALSE, TRUE, sizeof(SkimJs8InboxMsg));
  feed_into(a, m, idx, n, trusted, 0, out);
  if (expire) { skim_js8_inbox_expire(a, T0 + 100 * (gint64)PERIOD, out); }
  skim_js8_inbox_free(a);
  return out;
}

static GArray *run_all(const SkimJs8Jsc *jsc, const char *name, gboolean trusted) {
  const VM *m = vec(name);
  guint idx[12];
  for (guint i = 0; i < m->nf; i++) { idx[i] = i; }
  return run(jsc, m, idx, m->nf, trusted, TRUE);
}

static const SkimJs8InboxMsg *one(GArray *out) {
  return out->len == 1 ? &g_array_index(out, SkimJs8InboxMsg, 0) : NULL;
}

/* a message as expected: from → to (via), its command and text, its flags */
static void expect(const SkimJs8Jsc *jsc, const char *name, const char *from, const char *to, const char *via,
                   const char *cmd, const char *text, guint flags) {
  GArray *out = run_all(jsc, name, TRUE);
  const SkimJs8InboxMsg *m = one(out);
  char what[256];
  g_snprintf(what, sizeof what, "%s: %s → %s%s%s [%s] \"%s\"", name, from, to, via[0] ? " via " : "", via, cmd, text);
  const gboolean ok = m && !strcmp(m->from, from) && !strcmp(m->to, to) && !strcmp(m->via, via) &&
                      !strcmp(m->cmd, cmd) && !strcmp(m->text, text) && m->flags == flags &&
                      m->t_ms == T0 && m->dial == 3;
  if (!ok && m) {
    printf("       (got %s → %s via \"%s\" [%s] \"%s\" flags %u, %u messages)\n", m->from, m->to, m->via, m->cmd, m->text,
           m->flags, out->len);
  } else if (!ok) {
    printf("       (got %u messages)\n", out->len);
  }
  check(what, ok);
  g_array_unref(out);
}

static void none(const SkimJs8Jsc *jsc, const char *name, const char *why) {
  GArray *out = run_all(jsc, name, TRUE);
  char what[160];
  g_snprintf(what, sizeof what, "%s: no message for the station (%s)", name, why);
  check(what, out->len == 0);
  g_array_unref(out);
}

static void js8_part(const SkimJs8Jsc *jsc) {
  printf("JS8: WIFILT's messages put together\n");
  /* WIFILT's own reading of every frame, first: js8_unpack must agree */
  guint nfr = 0, fok = 0;
  for (guint i = 0; i < nm; i++) {
    for (guint k = 0; k < ms[i].nf; k++) {
      const VF *f = &ms[i].f[k];
      SkimJs8Frame fr;
      char got[96] = "";
      skim_js8_unpack(f->raw, f->type, &fr);
      if (fr.kind == SKIM_JS8_DATA) { skim_js8_data_text(f->raw, f->type, jsc, got, sizeof got); }
      else { g_strlcpy(got, fr.text, sizeof got); }
      char *a = g_strstrip(g_strdup(got)), *b = g_strstrip(g_strdup(f->text));
      nfr++;
      fok += !strcmp(a, b);
      if (strcmp(a, b)) { printf("       (%s frame %u: \"%s\", WIFILT \"%s\")\n", ms[i].name, k, a, b); }
      g_free(a);
      g_free(b);
    }
  }
  char w[96];
  g_snprintf(w, sizeof w, "every frame's text as WIFILT reads it (%u/%u)", fok, nfr);
  check(w, nfr > 30 && fok == nfr);

  expect(jsc, "text", "OK2ABC", "OK1HRA", "", "", "HELLO DAN HOW ARE YOU", 0);
  expect(jsc, "text-fast", "OK2ABC", "OK1HRA", "", "", "HELLO DAN HOW ARE YOU", 0);
  expect(jsc, "msg", "OK2ABC", "OK1HRA", "", "MSG", "SEE YOU ON 40M", 0);
  expect(jsc, "snr-query", "OK2ABC", "OK1HRA", "", "SNR?", "SNR?", 0);
  expect(jsc, "snr", "OK2ABC", "OK1HRA", "", "SNR", "SNR -12", 0);
  expect(jsc, "msg-to", "OK2ABC", "OK1HRA", "OK1XYZ", "MSG TO:", "PSE QSY 7078", 0);
  expect(jsc, "relay", "OK2ABC", "OK1HRA", "OK1XYZ", ">", "HELLO VIA RELAY", 0);
  expect(jsc, "relay-hop", "OK2ABC", "OK1HRA", "OK1XYZ", ">", "OK7DEF HI TOM", 0);
  expect(jsc, "relayed", "OK1XYZ", "OK1HRA", "", ">", "HELLO VIA RELAY DE OK2ABC", 0);
  expect(jsc, "portable", "OK2ABC", "OK1HRA/P", "", "", "HELLO PORTABLE", 0);
  expect(jsc, "compound-to", "OK2ABC", "PA/OK1HRA", "", "", "HELLO HOLLAND", 0);
  expect(jsc, "group", "OK2ABC", "@EMCOMM", "", "", "NET AT 1900Z", 0);
  expect(jsc, "from-portable", "OK2ABC/P", "OK1HRA", "", "", "HI FROM THE HILL", 0);
  expect(jsc, "long", "OK2ABC", "OK1HRA", "", "", "THE QUICK BROWN FOX JUMPS OVER THE LAZY DOG 0123456789 73", 0);
  none(jsc, "other", "to another station");
  none(jsc, "other-msg", "a MSG for another station");
  none(jsc, "hb-ack", "JS8Call's answer to a heartbeat");

  /* every message's payload as WIFILT's ActivityStore made it (whole ones) */
  {
    const char *const same[] = { "text", "text-fast", "msg", "relayed", "portable", "group", "from-portable", "long" };
    guint ok = 0;
    for (guint i = 0; i < G_N_ELEMENTS(same); i++) {
      GArray *out = run_all(jsc, same[i], TRUE);
      const SkimJs8InboxMsg *m = one(out);
      ok += m && !strcmp(m->text, vec(same[i])->payload) && vec(same[i])->ok;
      g_array_unref(out);
    }
    check("… the text the same as WIFILT's ActivityStore put together", ok == G_N_ELEMENTS(same));
  }

  /* out of order, a frame twice (merged decoding): the same message once */
  {
    const VM *m = vec("long");
    const guint idx[] = { 0, 2, 1, 3, 3, 5, 4, 2 };
    GArray *out = run(jsc, m, idx, G_N_ELEMENTS(idx), TRUE, TRUE);
    const SkimJs8InboxMsg *r = one(out);
    check("frames out of order and twice: the message once, whole", r && !strcmp(r->text, m->payload) && !r->flags);
    g_array_unref(out);
  }
  /* merged decoding: the header twice (the other antenna's stream), deep first then clean */
  {
    const VM *m = vec("msg");
    SkimJs8Inbox *ib = skim_js8_inbox_new(jsc, watch, NULL);
    GArray *out = g_array_new(FALSE, TRUE, sizeof(SkimJs8InboxMsg));
    const guint i0[] = { 0 }, rest[] = { 0, 1, 1, 2, 2, 0 };
    feed_into(ib, m, i0, 1, FALSE, 0, out);          /* deep: the sender not confirmed */
    feed_into(ib, m, rest, G_N_ELEMENTS(rest), TRUE, 0, out);
    skim_js8_inbox_expire(ib, T0 + 100 * (gint64)PERIOD, out);
    const SkimJs8InboxMsg *r = one(out);
    check("its header twice, deep then clean, every frame twice: one message, whole, confirmed",
          r && !strcmp(r->text, "SEE YOU ON 40M") && r->flags == 0);
    g_array_unref(out);
    out = g_array_new(FALSE, TRUE, sizeof(SkimJs8InboxMsg));
    const VM *q = vec("snr-query");
    const guint two[] = { 0, 0 };
    feed_into(ib, q, two, 2, TRUE, 10, out);
    check("a single frame twice: one message", out->len == 1);
    g_array_unref(out);
    skim_js8_inbox_free(ib);
  }
  /* a frame lost: the rest, cut, once the channel falls quiet */
  {
    const VM *m = vec("long");
    const guint idx[] = { 0, 1, 2, 4, 5 };
    GArray *out = run(jsc, m, idx, G_N_ELEMENTS(idx), TRUE, FALSE);
    check("a frame lost: nothing while it may still come", out->len == 0);
    g_array_unref(out);
    out = run(jsc, m, idx, G_N_ELEMENTS(idx), TRUE, TRUE);
    const SkimJs8InboxMsg *r = one(out);
    check("… then what came, PARTIAL, \"…\" where the frame was",
          r && r->flags == SKIM_JS8_INBOX_PARTIAL && strstr(r->text, "…") && g_str_has_prefix(r->text, "THE QUICK") &&
          g_str_has_suffix(r->text, "73") && !strcmp(r->to, "OK1HRA"));
    if (r) { printf("       (\"%s\")\n", r->text); }
    g_array_unref(out);
  }
  /* the last frame never heard */
  {
    const VM *m = vec("msg");
    const guint idx[] = { 0, 1 };
    GArray *out = run(jsc, m, idx, G_N_ELEMENTS(idx), TRUE, TRUE);
    const SkimJs8InboxMsg *r = one(out);
    check("its last frame never heard: PARTIAL, ending \"…\"", r && r->flags == SKIM_JS8_INBOX_PARTIAL &&
          g_str_has_suffix(r->text, "…") && g_str_has_prefix(r->text, "SEE YOU"));
    g_array_unref(out);
  }
  /* the header alone */
  {
    const VM *m = vec("text");
    const guint idx[] = { 0 };
    GArray *out = run(jsc, m, idx, 1, TRUE, TRUE);
    const SkimJs8InboxMsg *r = one(out);
    check("the header alone: a message \"…\", PARTIAL (someone called)", r && !strcmp(r->text, "…") &&
          r->flags == SKIM_JS8_INBOX_PARTIAL && !strcmp(r->from, "OK2ABC"));
    g_array_unref(out);
  }
  /* another transmission takes the channel: the cut one out at once */
  {
    const VM *a = vec("long"), *b = vec("text");
    SkimJs8Inbox *ib = skim_js8_inbox_new(jsc, watch, NULL);
    GArray *out = g_array_new(FALSE, TRUE, sizeof(SkimJs8InboxMsg));
    const guint ia[] = { 0, 1, 2 };
    feed_into(ib, a, ia, 3, TRUE, 0, out);
    const guint n0 = out->len;
    const guint ibx[] = { 0, 1, 2 };
    feed_into(ib, b, ibx, 3, TRUE, 3, out);
    check("a new transmission on the channel: the cut one out (PARTIAL), the new one whole",
          n0 == 0 && out->len == 2 && g_array_index(out, SkimJs8InboxMsg, 0).flags == SKIM_JS8_INBOX_PARTIAL &&
          !strcmp(g_array_index(out, SkimJs8InboxMsg, 1).text, "HELLO DAN HOW ARE YOU") &&
          !g_array_index(out, SkimJs8InboxMsg, 1).flags);
    g_array_unref(out);
    skim_js8_inbox_free(ib);
  }
  /* a wrong checksum: MSG's last frame from another message */
  {
    VM m = *vec("msg");
    const VM *o = vec("other-msg");
    m.f[2] = o->f[o->nf - 1];
    const guint idx[] = { 0, 1, 2 };
    GArray *out = run(jsc, &m, idx, 3, TRUE, TRUE);
    const SkimJs8InboxMsg *r = one(out);
    check("a wrong checksum: kept, marked CHECKSUM", r && r->flags == SKIM_JS8_INBOX_CHECKSUM);
    g_array_unref(out);
  }
  /* a deep, unconfirmed sender */
  {
    GArray *out = run_all(jsc, "text", FALSE);
    const SkimJs8InboxMsg *r = one(out);
    check("a sender js8.c did not confirm: kept, marked UNCONFIRMED", r && r->flags == SKIM_JS8_INBOX_UNCONFIRMED);
    g_array_unref(out);
  }
  /* no JSC dictionary: a JSC frame unread */
  {
    const VM *m = vec("long");
    guint idx[12], jsc_frames = 0;
    for (guint i = 0; i < m->nf; i++) {
      idx[i] = i;
      jsc_frames += i > 0 && !(m->f[i].type & SKIM_JS8_TYPE_FAST) && m->f[i].raw[0] != 0;
    }
    GArray *out = run(NULL, m, idx, m->nf, TRUE, TRUE);
    const SkimJs8InboxMsg *r = one(out);
    char tmp[96];
    gboolean any_jsc = FALSE;
    for (guint i = 1; i < m->nf; i++) {
      any_jsc = any_jsc || !skim_js8_data_text(m->f[i].raw, m->f[i].type, NULL, tmp, sizeof tmp);
    }
    check("without the JSC dictionary: a message all the same (PARTIAL where a JSC frame is)",
          r && (any_jsc ? (r->flags & SKIM_JS8_INBOX_PARTIAL) != 0 : r->flags == 0));
    g_array_unref(out);
    (void)jsc_frames;
  }
  /* the hops of a relay */
  {
    char hops[8][20];
    gsize ends[8];
    guint n = skim_js8_inbox_hops("OK1HRA>OK7DEF>HELLO", hops, ends, 8);
    check("hops: OK1HRA>OK7DEF>HELLO", n == 2 && !strcmp(hops[0], "OK1HRA") && !strcmp(hops[1], "OK7DEF") &&
          ends[1] == 14);
    n = skim_js8_inbox_hops("OK1HRA HELLO VIA RELAY", hops, ends, 8);
    check("hops: a call before a space", n == 1 && !strcmp(hops[0], "OK1HRA") && ends[0] == 7);
    n = skim_js8_inbox_hops("MSG TEST 73", hops, ends, 8);
    check("hops: \"MSG TEST\" is no hop (no call's shape before a space)", n == 0);
    n = skim_js8_inbox_hops("ok1hra/p>hi", hops, ends, 8);
    check("hops: a /P one, any case", n == 1 && !strcmp(hops[0], "OK1HRA/P"));
  }
}

/* ---- the store ----------------------------------------------------------------- */

static void store_part(void) {
  printf("the calls and the store\n");
  check("OK1HRA is OK1HRA", skim_hd_inbox_call_match("OK1HRA", "ok1hra"));
  check("… OK1HRA/P, OL/OK1HRA, OHF's OK1HRA-7", skim_hd_inbox_call_match("OK1HRA", "OK1HRA/P") &&
        skim_hd_inbox_call_match("OK1HRA", "OL/OK1HRA") && skim_hd_inbox_call_match("OK1HRA", "OK1HRA-7"));
  check("… and watched as OK1HRA-1 or OK1HRA/P the same station", skim_hd_inbox_call_match("OK1HRA-1", "OK1HRA") &&
        skim_hd_inbox_call_match("OK1HRA/P", "OK1HRA/M"));
  check("… not OK1HR, OK1HRAX, OK1HRA's group", !skim_hd_inbox_call_match("OK1HRA", "OK1HR") &&
        !skim_hd_inbox_call_match("OK1HRA", "OK1HRAX") && !skim_hd_inbox_call_match("OK1HRA", "@OK1HRA"));
  check("a group itself only: @EMCOMM, #NET", skim_hd_inbox_call_match("@EMCOMM", "@emcomm") &&
        !skim_hd_inbox_call_match("@EMCOMM", "@EMCOMMX") && skim_hd_inbox_call_match("#NET", "#NET") &&
        !skim_hd_inbox_call_match("#NET", "NET"));
  check("nothing matches \"<....>\", CQ, an empty one", !skim_hd_inbox_call_match("OK1HRA", "<....>") &&
        !skim_hd_inbox_call_match("OK1HRA", "") && !skim_hd_inbox_call_match("OK1HRA", "CQ"));
  char ok[32];
  check("calls as written: ok1hra, OK1HRA/P, OK1HRA-7, @EMCOMM, #NET",
        skim_hd_inbox_call_ok("ok1hra", ok, sizeof ok) && !strcmp(ok, "OK1HRA") &&
        skim_hd_inbox_call_ok("OK1HRA/P", ok, sizeof ok) && skim_hd_inbox_call_ok("OK1HRA-7", ok, sizeof ok) &&
        skim_hd_inbox_call_ok("@emcomm", ok, sizeof ok) && !strcmp(ok, "@EMCOMM") &&
        skim_hd_inbox_call_ok("#NET", ok, sizeof ok));
  check("… not HELLO, 123, OK, @, a <tag>, one too long", !skim_hd_inbox_call_ok("HELLO", ok, sizeof ok) &&
        !skim_hd_inbox_call_ok("123", ok, sizeof ok) && !skim_hd_inbox_call_ok("OK", ok, sizeof ok) &&
        !skim_hd_inbox_call_ok("@", ok, sizeof ok) && !skim_hd_inbox_call_ok("<b>OK1A</b>", ok, sizeof ok) &&
        !skim_hd_inbox_call_ok("OK1ABCDEFGHIJKLMNOP", ok, sizeof ok));

  char *dir = skim_test_tmpdir("ionospotter-inbox-XXXXXX", NULL);
  char *path = g_build_filename(dir, "ionospotter", "inbox.tsv", NULL);
  const char *const calls[] = { "OK1HRA", "@EMCOMM", "bad call!", NULL };
  SkimHdInbox *ib = skim_hd_inbox_new(path, calls);
  check("the watched: OK1HRA, @EMCOMM (a wrong one left out)", skim_hd_inbox_match(ib, "OK1HRA/P") &&
        skim_hd_inbox_match(ib, "@EMCOMM") && !skim_hd_inbox_match(ib, "OK1XYZ"));
  const gint64 t = 1798000000;
  SkimHdInboxIn m = { .t = t, .mode = "JS8", .band = "40m", .freq_hz = 7079500, .snr = -12, .from = "ok2abc",
                      .to = "OK1HRA", .kind = "MSG", .text = "SEE YOU\tON 40M\x01" };
  const guint64 id1 = skim_hd_inbox_add(ib, &m);
  check("a message in: id 1", id1 == 1);
  check("… the same text again within 30 min: once", skim_hd_inbox_add(ib, &m) == 0);
  SkimHdInboxIn o = m;
  o.to = "OK1XYZ";
  check("… one to a call not watched: refused", skim_hd_inbox_add(ib, &o) == 0);
  o = m;
  o.text = "  ";
  check("… an empty one: refused", skim_hd_inbox_add(ib, &o) == 0);
  o = m;
  o.t = t + SKIM_HD_INBOX_DUP_S + 1;
  check("… the same text an hour later: a new one", skim_hd_inbox_add(ib, &o) == 2);
  /* OHF: a link's chat in pieces, one message; a file */
  SkimHdInboxIn c = { .t = t + 4000, .mode = "OHF", .band = "20m", .freq_hz = 14115000, .snr = 3, .from = "OK2ABC-1",
                      .to = "OK1HRA-7", .kind = "CHAT", .text = "Hello ", .merge = TRUE };
  const guint64 c1 = skim_hd_inbox_add(ib, &c);
  c.t += 20;
  c.text = "Dan, 73";
  const guint64 c2 = skim_hd_inbox_add(ib, &c);
  c.t += SKIM_HD_INBOX_MERGE_S + 1;
  c.text = "again";
  const guint64 c3 = skim_hd_inbox_add(ib, &c);
  SkimHdInboxIn f = { .t = t + 5000, .mode = "OHF", .band = "20m", .from = "OK2ABC", .to = "OK1HRA",
                      .kind = "FILE", .text = "report.txt · 8.6 kB", .file = "files/20261224/101010-OK2ABC-report.txt",
                      .flags = SKIM_HD_INBOX_F_INCOMPLETE };
  const guint64 f1 = skim_hd_inbox_add(ib, &f);
  check("a link's chat: its pieces one message, new again (id 3 → 4), a pause = another",
        c1 == 3 && c2 == 4 && c3 == 5 && f1 == 6);
  char *lan = skim_hd_inbox_json(ib, 0, 0, FALSE), *mgr = skim_hd_inbox_json(ib, 0, 0, TRUE);
  check("the LAN's JSON: newest first, the file there but not its path",
        g_str_has_prefix(lan, "{\"calls\":[\"OK1HRA\",\"@EMCOMM\"],\"n\":5,\"last\":6,\"msgs\":[{\"id\":6,") &&
        strstr(lan, "\"file\":true") && !strstr(lan, "files/2026") && strstr(lan, "\"flags\":[\"incomplete\"]"));
  check("… the manager's with its path", strstr(mgr, "\"file\":\"files/20261224/101010-OK2ABC-report.txt\"") != NULL);
  check("… the chat whole, the control characters gone, the TAB a space",
        strstr(lan, "\"text\":\"Hello Dan, 73\"") && strstr(lan, "\"text\":\"SEE YOU ON 40M\"") &&
        strstr(lan, "\"from\":\"OK2ABC\"") && strstr(lan, "\"to\":\"OK1HRA-7\""));
  g_free(lan);
  g_free(mgr);
  char *after = skim_hd_inbox_json(ib, 4, 0, FALSE);
  check("after=4: the two newer ones", strstr(after, "\"id\":6") && strstr(after, "\"id\":5") && !strstr(after, "\"id\":4"));
  g_free(after);
  char *st = skim_hd_inbox_status_json(ib);
  check("status.json's: what is watched, how many, the newest",
        !strcmp(st, "{\"calls\":[\"OK1HRA\",\"@EMCOMM\"],\"n\":5,\"last\":6,\"last_t\":1798005000,\"last_from\":\"OK2ABC\","
                    "\"last_mode\":\"OHF\"}"));
  if (strcmp(st, "{\"calls\":[\"OK1HRA\",\"@EMCOMM\"],\"n\":5,\"last\":6,\"last_t\":1798005000,\"last_from\":\"OK2ABC\",\"last_mode\":\"OHF\"}")) {
    printf("       (%s)\n", st);
  }
  g_free(st);
  skim_hd_inbox_free(ib);

  /* a restart: the same messages, the ids going on */
  ib = skim_hd_inbox_new(path, calls);
  char *again = skim_hd_inbox_json(ib, 0, 0, TRUE);
  check("after a restart: the same five, the file's path, the chat whole",
        strstr(again, "\"n\":5,\"last\":6") && strstr(again, "\"text\":\"Hello Dan, 73\"") &&
        strstr(again, "\"file\":\"files/20261224/101010-OK2ABC-report.txt\""));
  g_free(again);
  SkimHdInboxIn n2 = m;
  n2.t = t + 9000;
  n2.text = "NEW ONE";
  check("… a new message id 7", skim_hd_inbox_add(ib, &n2) == 7);
  check("delete one: gone", skim_hd_inbox_delete(ib, 7) && !skim_hd_inbox_delete(ib, 7));
  char *st2 = skim_hd_inbox_status_json(ib);
  check("… the newest is 6 again", strstr(st2, "\"n\":5,\"last\":6") != NULL);
  g_free(st2);
  /* the newest SKIM_HD_INBOX_MAX kept */
  for (guint i = 0; i < SKIM_HD_INBOX_MAX + 10; i++) {
    char tx[32];
    g_snprintf(tx, sizeof tx, "number %u", i);
    SkimHdInboxIn k = m;
    k.t = t + 20000 + i;
    k.text = tx;
    skim_hd_inbox_add(ib, &k);
  }
  char *big = skim_hd_inbox_status_json(ib);
  char want[64];
  g_snprintf(want, sizeof want, "\"n\":%u,", SKIM_HD_INBOX_MAX);
  check("the newest 1000 kept", strstr(big, want) != NULL);
  g_free(big);
  check("delete all", skim_hd_inbox_delete(ib, 0) && strstr(skim_hd_inbox_json(ib, 0, 0, FALSE), "\"n\":0") != NULL);
  skim_hd_inbox_free(ib);
  ib = skim_hd_inbox_new(path, calls);
  char *empty = skim_hd_inbox_status_json(ib);
  check("… and none after a restart", strstr(empty, "\"n\":0,\"last\":0") != NULL);
  g_free(empty);
  SkimHdInboxIn z = m;
  z.t = t + 90000;
  z.text = "AFTER ALL WERE DELETED";
  check("… the next one's id goes on: never one a browser has shown", skim_hd_inbox_add(ib, &z) == 1018);
  GStatBuf sb;
  check("the file only its owner may read (0600)", g_stat(path, &sb) == 0 && (sb.st_mode & 0077) == 0);
  skim_hd_inbox_free(ib);
  g_free(path);
  g_free(dir);
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: %s inbox-vectors.txt js8-jsc.bin\n", argv[0]);
    return 2;
  }
  char *txt = NULL, *bin = NULL;
  gsize nbin = 0;
  if (!g_file_get_contents(argv[1], &txt, NULL, NULL) || !g_file_get_contents(argv[2], &bin, &nbin, NULL)) {
    fprintf(stderr, "cannot read the vectors or the dictionary\n");
    return 2;
  }
  GBytes *bb = g_bytes_new_take(bin, nbin);
  SkimJs8Jsc *jsc = skim_js8_jsc_new(bb);
  g_bytes_unref(bb);
  char **lines = g_strsplit(txt, "\n", -1);
  for (char **l = lines; *l; l++) {
    char **w = g_strsplit(*l, " ", -1);
    const guint n = g_strv_length(w);
    if (n == 8 && !strcmp(w[0], "M") && nm < G_N_ELEMENTS(ms)) {
      VM *m = &ms[nm++];
      memset(m, 0, sizeof *m);
      g_strlcpy(m->name, w[1], sizeof m->name);
      g_strlcpy(m->from, w[3], sizeof m->from);
      g_strlcpy(m->to, w[4], sizeof m->to);
      g_strlcpy(m->cmd, w[5], sizeof m->cmd);
      for (char *c = m->cmd; *c; c++) { if (*c == '_') { *c = ' '; } }
      char *p = unb64(w[6]);
      g_strlcpy(m->payload, p, sizeof m->payload);
      g_free(p);
      m->ok = atoi(w[7]);
    } else if (n == 4 && !strcmp(w[0], "F") && nm && ms[nm - 1].nf < G_N_ELEMENTS(ms[0].f)) {
      VF *f = &ms[nm - 1].f[ms[nm - 1].nf++];
      g_strlcpy(f->raw, w[1], sizeof f->raw);
      f->type = atoi(w[2]);
      char *t = unb64(w[3]);
      g_strlcpy(f->text, t, sizeof f->text);
      g_free(t);
    }
    g_strfreev(w);
  }
  g_strfreev(lines);
  g_free(txt);
  check("the vectors read (17 messages)", nm == 17 && jsc != NULL);

  store_part();
  js8_part(jsc);

  skim_js8_jsc_free(jsc);
  printf("%d of %d checks failed\n", fails, checks);
  return fails ? 1 : 0;
}
