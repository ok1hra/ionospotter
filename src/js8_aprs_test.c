/* js8_aprs_test.c — gate 'js8-aprs': JS8's @APRSIS messages to the igate.
 *
 * tests/js8/aprs-vectors.txt is WIFILT's js8-protocol.js (web/js8/, copied
 * unchanged; tests/js8/make-aprs-vectors.js): messages as it builds them for
 * the air — GRID and CMD to @APRSIS in the normal, fast and turbo
 * submodes, a portable sender, a message to a station —, each frame's text
 * as it reads it, the finished message as its ActivityStore puts it
 * together; frames of JSC dictionary words; checksum16. Here: js8_unpack's
 * data text against every frame (the JSC dictionary web/js8/js8-jsc.bin
 * read here), js8_aprs's messages against WIFILT's — in order, out of
 * order, a frame twice (merged decoding) —, and what it refuses: a lost
 * frame, a wrong checksum, an untrusted sender, a JSC frame without the
 * dictionary, a message cut by a new one; then the igate's APRS lines.
 *
 *   ionospotter-js8-aprs-test <aprs-vectors.txt> <js8-jsc.bin>
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <stdio.h>
#include <string.h>

#include "headless/igate.h"
#include "headless/js8_aprs.h"
#include "headless/js8_unpack.h"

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

static char *unb64(const char *s) {
  if (!strcmp(s, "-")) { return g_strdup(""); }
  gsize n = 0;
  guchar *d = g_base64_decode(s, &n);
  char *t = g_strndup((const char *)d, n);
  g_free(d);
  return t;
}

#define PERIOD 15000

/* a message's frames through the assembler in the order given (idx), each in
 * its own period from t0; returns the messages out */
static GArray *feed(SkimJs8Aprs *a, const VM *m, const guint *idx, guint n, gboolean trusted, guint sub) {
  GArray *out = g_array_new(FALSE, TRUE, sizeof(SkimJs8AprsMsg));
  const gint64 t0 = 1798000005000 / PERIOD * PERIOD;
  for (guint k = 0; k < n; k++) {
    const VF *f = &m->f[idx[k]];
    SkimJs8Frame fr;
    skim_js8_unpack(f->raw, f->type, &fr);
    skim_js8_aprs_frame(a, 3, sub, PERIOD, t0 + (gint64)idx[k] * PERIOD, 1500.0 + (idx[k] & 1) * 2.0, -12 - (int)idx[k],
                        f->raw, f->type, &fr, trusted, out);
  }
  return out;
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: %s aprs-vectors.txt js8-jsc.bin\n", argv[0]);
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
  check("the JSC dictionary (JSC3, 262144 words) read", jsc != NULL);
  GBytes *junk = g_bytes_new_static("JSC3\0\0\0\0xx", 10);
  check("… a file that is no dictionary refused", skim_js8_jsc_new(junk) == NULL);
  g_bytes_unref(junk);

  VM ms[16];
  guint nm = 0, nw = 0, wok = 0, nc = 0, cok = 0;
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
    } else if (n == 4 && !strcmp(w[0], "W")) {
      char *t = unb64(w[3]), got[96];
      nw++;
      const gboolean ok = skim_js8_data_text(w[1], atoi(w[2]), jsc, got, sizeof got) && !strcmp(got, t);
      if (!ok) { printf("       (word frame %s: \"%s\", WIFILT \"%s\")\n", w[1], got, t); }
      wok += ok;
      g_free(t);
    } else if (n == 3 && !strcmp(w[0], "C")) {
      char *t = unb64(w[1]), sum[4];
      skim_js8_checksum16(t, sum);
      nc++;
      cok += !strcmp(sum, w[2]);
      if (strcmp(sum, w[2])) { printf("       (checksum16 \"%s\": %s, WIFILT %s)\n", t, sum, w[2]); }
      g_free(t);
    }
    g_strfreev(w);
  }
  g_strfreev(lines);
  g_free(txt);
  check("vectors: six messages, six word frames, six checksums", nm == 6 && nw == 6 && nc == 6);
  check("JSC words: every frame's text as WIFILT's JscDictionary reads it (normal and fast frames)", nw && wok == nw);
  check("checksum16 as WIFILT's", nc && cok == nc);

  /* each frame: the header unpacked, the data frames' text as WIFILT's */
  guint nd = 0, dok = 0, hok = 0, nh = 0;
  for (guint i = 0; i < nm; i++) {
    for (guint k = 0; k < ms[i].nf; k++) {
      const VF *f = &ms[i].f[k];
      SkimJs8Frame fr;
      const gboolean up = skim_js8_unpack(f->raw, f->type, &fr);
      if (k == 0) {
        nh++;
        const gboolean ok = up && fr.kind == SKIM_JS8_DIRECTED && !strcmp(fr.from, ms[i].from) &&
                            !strcmp(fr.to, ms[i].to) && !strcmp(fr.cmd, ms[i].cmd);
        if (!ok) { printf("       (%s header: %s → %s %s)\n", ms[i].name, fr.from, fr.to, fr.cmd); }
        hok += ok;
      } else {
        char got[96];
        nd++;
        const gboolean ok = up && fr.kind == SKIM_JS8_DATA && skim_js8_data_text(f->raw, f->type, jsc, got, sizeof got) &&
                            !strcmp(got, f->text);
        if (!ok) { printf("       (%s frame %u: \"%s\", WIFILT \"%s\")\n", ms[i].name, k, got, f->text); }
        dok += ok;
      }
    }
  }
  check("each message's directed frame: from, @APRSIS (or the station), the command", nh == nm && hok == nh);
  check("each data frame's text as WIFILT's decodeFrame (Huffman, JSC, fast)", nd >= 12 && dok == nd);

  /* the messages: in order */
  guint idx[12];
  SkimJs8Aprs *a = skim_js8_aprs_new(jsc);
  guint nok = 0, naprs = 0;
  for (guint i = 0; i < nm; i++) {
    for (guint k = 0; k < ms[i].nf; k++) { idx[k] = k; }
    GArray *o = feed(a, &ms[i], idx, ms[i].nf, TRUE, 0);
    const gboolean aprs = !strcmp(ms[i].to, "@APRSIS");
    naprs += aprs;
    gboolean ok;
    if (aprs) {
      const SkimJs8AprsMsg *m = o->len ? &g_array_index(o, SkimJs8AprsMsg, 0) : NULL;
      ok = o->len == 1 && ms[i].ok && !strcmp(m->from, ms[i].from) && !strcmp(m->cmd, ms[i].cmd) &&
           !strcmp(m->payload, ms[i].payload) && m->df == 1500.0 && m->snr == -12 - (int)(ms[i].nf - 1) && m->dial == 3;
      if (!ok && m) { printf("       (%s: %s %s \"%s\")\n", ms[i].name, m->from, m->cmd, m->payload); }
    } else {
      ok = o->len == 0;
    }
    nok += ok;
    g_array_unref(o);
  }
  check("in order: each @APRSIS message whole as WIFILT's (payload, CMD without its checksum, its frequency, "
        "the last frame's SNR); a message to a station not", nok == nm && naprs == 5);

  /* out of order (decoder threads end in any order), a frame twice (merged) */
  {
    const VM *m = &ms[3];                          /* cmd: 5 frames */
    const guint rev[] = { 0, 3, 1, 4, 2, 3, 1 };
    GArray *o = feed(a, m, rev, G_N_ELEMENTS(rev), TRUE, 1);
    check("out of order, two frames twice: the message once, whole",
          o->len == 1 && !strcmp(g_array_index(o, SkimJs8AprsMsg, 0).payload, m->payload));
    g_array_unref(o);
  }
  /* a frame lost: nothing, dropped after 4 periods */
  {
    const VM *m = &ms[3];
    const guint lost[] = { 0, 1, 3, 4 };
    GArray *o = feed(a, m, lost, G_N_ELEMENTS(lost), TRUE, 2);
    SkimJs8AprsCounts c0, c1;
    skim_js8_aprs_counts(a, &c0);
    const guint gone_early = skim_js8_aprs_expire(a, 1798000005000 / PERIOD * PERIOD + 6 * PERIOD);
    const guint gone = skim_js8_aprs_expire(a, 1798000005000 / PERIOD * PERIOD + 10 * PERIOD);
    skim_js8_aprs_counts(a, &c1);
    check("a frame lost: no message; the channel waits 4 periods, then dropped as cut",
          o->len == 0 && gone_early == 0 && gone == 1 && c1.gap == c0.gap + 1);
    g_array_unref(o);
  }
  /* a wrong checksum: one data frame of another message in its place */
  {
    VM m = ms[3];
    m.f[2] = ms[4].f[2];
    for (guint k = 0; k < m.nf; k++) { idx[k] = k; }
    SkimJs8AprsCounts c0, c1;
    skim_js8_aprs_counts(a, &c0);
    GArray *o = feed(a, &m, idx, m.nf, TRUE, 3);
    skim_js8_aprs_counts(a, &c1);
    check("a CMD whose text does not match its checksum16: refused", o->len == 0 && c1.checksum == c0.checksum + 1);
    g_array_unref(o);
  }
  /* an untrusted sender (a deep frame not confirmed) */
  {
    for (guint k = 0; k < ms[0].nf; k++) { idx[k] = k; }
    SkimJs8AprsCounts c0, c1;
    skim_js8_aprs_counts(a, &c0);
    GArray *o = feed(a, &ms[0], idx, ms[0].nf, FALSE, 0);
    skim_js8_aprs_counts(a, &c1);
    check("a sender not trusted (a deep frame not confirmed): refused", o->len == 0 && c1.untrusted == c0.untrusted + 1);
    g_array_unref(o);
  }
  /* a new message on the channel before the last one ended */
  {
    const VM *m = &ms[3];
    GArray *o = g_array_new(FALSE, TRUE, sizeof(SkimJs8AprsMsg));
    const gint64 t0 = 1798000005000 / PERIOD * PERIOD;
    for (guint k = 0; k < 3; k++) {
      SkimJs8Frame fr;
      skim_js8_unpack(m->f[k].raw, m->f[k].type, &fr);
      skim_js8_aprs_frame(a, 5, 0, PERIOD, t0 + k * PERIOD, 1200, -10, m->f[k].raw, m->f[k].type, &fr, TRUE, o);
    }
    const VM *g = &ms[0];
    for (guint k = 0; k < g->nf; k++) {
      SkimJs8Frame fr;
      skim_js8_unpack(g->f[k].raw, g->f[k].type, &fr);
      skim_js8_aprs_frame(a, 5, 0, PERIOD, t0 + (3 + k) * PERIOD, 1202, -10, g->f[k].raw, g->f[k].type, &fr, TRUE, o);
    }
    check("a new @APRSIS message cuts the one before: only the new one, whole",
          o->len == 1 && !strcmp(g_array_index(o, SkimJs8AprsMsg, 0).cmd, "GRID"));
    g_array_unref(o);
  }
  skim_js8_aprs_free(a);
  /* without the dictionary: a JSC frame cannot be read, the message is dropped */
  {
    SkimJs8Aprs *b = skim_js8_aprs_new(NULL);
    guint got = 0, jscs = 0;
    for (guint i = 0; i < nm; i++) {
      if (strcmp(ms[i].to, "@APRSIS")) { continue; }
      for (guint k = 0; k < ms[i].nf; k++) { idx[k] = k; }
      GArray *o = feed(b, &ms[i], idx, ms[i].nf, TRUE, 0);
      got += o->len;
      g_array_unref(o);
    }
    SkimJs8AprsCounts c;
    skim_js8_aprs_counts(b, &c);
    jscs = (guint)c.nojsc;
    check("without the JSC dictionary: what has a JSC frame dropped, Huffman-only ones whole", jscs >= 1 && got + jscs == 5);
    skim_js8_aprs_free(b);
  }

  /* the igate's lines from them (igate.h, WIFILT's js8-aprs-gate.js) */
  {
    char *g1 = skim_igate_js8_grid("OK2ABC", "JN79FX", 14079200, -7, "OK1HRA-10");
    char *g2 = skim_igate_js8_grid("OK2ABC/P", "JO70FD12 HELLO", 7079000, -15, "OK1HRA-10");
    char *g3 = skim_igate_js8_grid("OK2ABC", "HELLO", 7079000, -15, "OK1HRA-10");
    const char *why = NULL;
    char *c1 = skim_igate_js8_cmd("OK2ABC", ":OK1HRA   :HELLO DAN, 73", "OK1HRA-10", &why);
    printf("  %s\n  %s\n  %s\n", g1 ? g1 : "(null)", g2 ? g2 : "(null)", c1 ? c1 : "(null)");
    check("igate: a GRID's position (the locator's centre, /G, the frequency, SNR)",
          g1 && g_str_has_prefix(g1, "OK2ABC>APJ8CL,qAO,OK1HRA-10:=4") && strstr(g1, "N/014") &&
          g_str_has_suffix(g1, "EG#JS8 14.079200MHz -07dB"));
    check("igate: a GRID's payload — its first usable locator (JO70FD12 of \"JO70FD12 HELLO\"), /P left out of the source",
          g2 && g_str_has_prefix(g2, "OK2ABC>APJ8CL,qAO,OK1HRA-10:=") && strstr(g2, "OK2ABC/P"));
    check("igate: a GRID without a locator refused", g3 == NULL);
    check("igate: a CMD's APRS message, the addressee nine wide",
          c1 && strstr(c1, "OK2ABC>APJ8CL,qAO,OK1HRA-10::OK1HRA   :HELLO DAN, 73"));
    g_free(g1);
    g_free(g2);
    g_free(g3);
    g_free(c1);
  }
  skim_js8_jsc_free(jsc);
  g_bytes_unref(bb);
  printf("js8-aprs: %d/%d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
