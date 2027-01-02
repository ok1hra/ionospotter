/*
 * ionospotter-config-test — headless.ini parsing (src/headless/config.h).
 *
 * The default ini parses to the defaults; a band names its modes (cw,
 * cw:deepcw, rtty) or none (cw with [decode] engine); host@ppm lists keep
 * each radio's clock; 0 in the file switches a feed timer off; and every
 * malformed value stops the parse with a message that names it — the same
 * call a settings page validates with before it writes the file.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <math.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

#include "engine/combiner.h"
#include "headless/config.h"
#include "headless/datalog.h"
#include "test_tmp.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

/* the known calls of the own call's filter case */
static gboolean known_test(const char *k) {
  return !strcmp(k, "OK1BR") || !strcmp(k, "OK1RR") || !strcmp(k, "OK1HRA");
}

static gboolean parse(SkimHdConfig *c, const char *text, GError **err) {
  return skim_hd_config_parse(c, text, strlen(text), "/etc/skim/test.ini", err);
}

int main(void) {
  printf("== the default ini\n");
  {
    char *dir = skim_test_tmpdir("skim-config-XXXXXX", NULL);
    char *path = g_build_filename(dir, "sub", "headless.ini", NULL);
    GError *err = NULL;
    check("written (directory created)", skim_hd_config_write_default(path, "#   192.0.2.7  R_PITAYA, 8 RX, idle\n", &err));
    SkimHdConfig c;
    const gboolean ok = skim_hd_config_load(&c, path, &err);
    check("parses", ok);
    if (!ok) { printf("       (%s)\n", err->message); }
    check("a Red Pitaya at 96 kHz, found on the LAN (host=auto)",
          ok && c.source == SKIM_HD_SOURCE_HPSDR_P1 && c.rate == 96000 &&
          g_strv_length(c.hosts) == 1 && strcmp(c.hosts[0], "auto") == 0);
    check("eight bands on (160 … 10 m), CW v4 and RTTY on each; 12 m listed, off",
          ok && c.nb == 8 && c.nlisted == 9 && c.listed[8].off &&
          strcmp(c.listed[8].name, "12m") == 0 && c.listed[8].rtty && c.band[0].cw && c.band[0].rtty && c.band[7].rtty &&
          c.band[0].cw_engine == SKIM_CW_ENGINE_V4 && strcmp(c.band[2].name, "40m") == 0 &&
          c.band[2].centre_hz == 7045500 && strcmp(c.band[7].name, "10m") == 0);
    {
      char *text = NULL;
      g_file_get_contents(path, &text, NULL, NULL);
      check("the radios found on the LAN noted in it, and how to find them",
            text && strstr(text, "#   192.0.2.7  R_PITAYA") && strstr(text, "--find-radios") &&
            strstr(text, "clock_ppm = D / F * 1000"));
      g_free(text);
    }
    check("feed on 7300 with no call, the policy left to the pipeline",
          ok && c.feed_port == 7300 && c.feed_call && !c.feed_call[0] &&
          c.feed_min_score == 0 && c.feed_fresh_s == 0);
    check("status 10 s / 8074, no recording",
          ok && c.console_s == 10 && c.http_port == 8074 && !c.rec_bands);
    check("RTTY spots go to the feed unless told otherwise", ok && c.feed_rtty);
    check("the matrix: every mode everywhere it can go (telnet + archive all eight, RBN CW/RTTY (FT8/FT4 when ticked), "
          "PSK Reporter FT8/FT4/JS8/JTTY/OHF, WSPRnet WSPR); no call yet: no upload, and that is said",
          ok && c.route[SKIM_HD_TO_TELNET] == SKIM_HD_R_ALL && c.route[SKIM_HD_TO_ARCHIVE] == SKIM_HD_R_ALL &&
          c.route[SKIM_HD_TO_RBN] == (SKIM_HD_R_CW | SKIM_HD_R_RTTY) &&
          c.route[SKIM_HD_TO_PSKR] == (SKIM_HD_R_FT8 | SKIM_HD_R_FT4 | SKIM_HD_R_JS8 | SKIM_HD_R_JTTY | SKIM_HD_R_OHF) &&
          c.route[SKIM_HD_TO_WSPRNET] == SKIM_HD_R_WSPR && !c.ft8_upload && !c.wspr_upload &&
          c.upload_no_station);
    check("the RBN port off, 7550, no delay", ok && !c.rbn_on && c.rbn_port == 7550 &&
          c.rbn_delay_s == 0);
    check("CW is not kept off the RTTY pairs unless told to", ok && !c.suppress_cw_on_rtty);
    skim_hd_config_clear(&c);
    g_remove(path);
    char *sub = g_path_get_dirname(path);
    g_rmdir(sub);
    g_rmdir(dir);
    g_free(sub);
    g_free(path);
    g_free(dir);
  }

  printf("== CW v4\n");
  {
    SkimHdConfig c;
    GError *err = NULL;
    gboolean ok = parse(&c, "[decode]\nengine=v4\nv4_workers=3\n"
                            "[bands]\n40m=7045500\n20m=14045500 cw:v3\n", &err);
    check("engine=v4, v4_workers=3 parse", ok);
    check("a band with no modes runs v4, cw:v3 stays v3",
          ok && c.band[0].cw_engine == SKIM_CW_ENGINE_V4 && c.band[1].cw_engine == SKIM_CW_ENGINE_V3);
    check("v4_workers 3, v4_guard on by default", ok && c.v4_workers == 3 && c.v4_guard);
    char *m = ok ? skim_hd_band_modes(&c.band[1], SKIM_CW_ENGINE_V3) : NULL;
    char *m4 = ok ? skim_hd_band_modes(&c.band[0], SKIM_CW_ENGINE_V3) : NULL;
    check("written back: cw:v4 against a v3 default", m4 && strcmp(m4, "cw:v4") == 0 && m && strcmp(m, "cw") == 0);
    g_free(m); g_free(m4);
    g_clear_error(&err);
    ok = parse(&c, "[decode]\nv4_guard=false\n[bands]\n40m=7045500 cw:v4\n", NULL);
    check("v4_guard=false, cw:v4 per band", ok && !c.v4_guard && c.band[0].cw_engine == SKIM_CW_ENGINE_V4);
    check("v4_workers 65 is refused", !parse(&c, "[decode]\nv4_workers=65\n[bands]\n40m=7045500\n", NULL));
    check("engine_threads: 0 by default, 4 parses, 65 is refused",
          parse(&c, "[bands]\n40m=7045500\n", NULL) && c.engine_threads == 0 &&
          parse(&c, "[decode]\nengine_threads=4\n[bands]\n40m=7045500\n", NULL) && c.engine_threads == 4 &&
          !parse(&c, "[decode]\nengine_threads=65\n[bands]\n40m=7045500\n", NULL));
    check("engine=v5 is refused, the message names v4",
          !parse(&c, "[decode]\nengine=v5\n[bands]\n40m=7045500\n", &err) && err && strstr(err->message, "v4"));
    g_clear_error(&err);
  }

  printf("== the extractor v2 and the shadow extractor\n");
  {
    SkimHdConfig c;
    GError *err = NULL;
    check("by default: v2, strict and the Gated Rule beside it (2026-12-23)",
          parse(&c, "[bands]\n40m=7045500\n", NULL) && c.ev && c.ev_preset == SKIM_CALLEV_V2 &&
          c.ev_shadow && c.ev_shadow_preset == SKIM_CALLEV_STRICT && c.ev_shadow2 &&
          c.ev_shadow2_preset == SKIM_CALLEV_GATED);
    check("extractor=strict parses; shadow 1 then v2, shadow 2 gated",
          parse(&c, "[decode]\nextractor=strict\n[bands]\n40m=7045500\n", NULL) && c.ev && c.ev_preset == SKIM_CALLEV_STRICT &&
          c.ev_shadow && c.ev_shadow_preset == SKIM_CALLEV_V2 && c.ev_shadow2 && c.ev_shadow2_preset == SKIM_CALLEV_GATED);
    check("extractor=gated: shadow 1 strict, shadow 2 (gated) the same = none",
          parse(&c, "[decode]\nextractor=gated\n[bands]\n40m=7045500\n", NULL) && c.ev_preset == SKIM_CALLEV_GATED &&
          c.ev_shadow && c.ev_shadow_preset == SKIM_CALLEV_STRICT && !c.ev_shadow2);
    check("extractor_shadow=balanced beside v2 runs it",
          parse(&c, "[decode]\nextractor_shadow=balanced\n[bands]\n40m=7045500\n", NULL) && c.ev_preset == SKIM_CALLEV_V2 &&
          c.ev_shadow && c.ev_shadow_preset == SKIM_CALLEV_BALANCED);
    check("the shadow the same as the extractor = none; empty = the default; none = none",
          parse(&c, "[decode]\nextractor=v2\nextractor_shadow=v2\n[bands]\n40m=7045500\n", NULL) && !c.ev_shadow &&
          parse(&c, "[decode]\nextractor_shadow=\nextractor_shadow2=\n[bands]\n40m=7045500\n", NULL) && c.ev_shadow &&
          c.ev_shadow_preset == SKIM_CALLEV_STRICT && c.ev_shadow2 &&
          parse(&c, "[decode]\nextractor_shadow=none\nextractor_shadow2=none\n[bands]\n40m=7045500\n", NULL) &&
          !c.ev_shadow && !c.ev_shadow2);
    check("shadow 2 the same as shadow 1 = none",
          parse(&c, "[decode]\nextractor_shadow=gated\n[bands]\n40m=7045500\n", NULL) && c.ev_shadow &&
          c.ev_shadow_preset == SKIM_CALLEV_GATED && !c.ev_shadow2);
    check("extractor_shadow=bogus is refused",
          !parse(&c, "[decode]\nextractor_shadow=bogus\n[bands]\n40m=7045500\n", &err) && err &&
          strstr(err->message, "extractor_shadow"));
    g_clear_error(&err);
    check("rtty_extractor=v2 is refused (measured on CW only)",
          !parse(&c, "[decode]\nrtty_extractor=v2\n[bands]\n40m=7045500\n", &err));
    g_clear_error(&err);
    check("rtty_extractor_shadow: none by default, strict beside balanced runs it",
          parse(&c, "[bands]\n40m=7045500\n", NULL) && !c.rtty_ev_shadow &&
          parse(&c, "[decode]\nrtty_extractor_shadow=strict\n[bands]\n40m=7045500\n", NULL) && c.rtty_ev &&
          c.rtty_ev_shadow && c.rtty_ev_shadow_preset == SKIM_CALLEV_STRICT);
    check("rtty_extractor_shadow: the same preset or the text extractor = none",
          parse(&c, "[decode]\nrtty_extractor_shadow=balanced\n[bands]\n40m=7045500\n", NULL) && !c.rtty_ev_shadow &&
          parse(&c, "[decode]\nrtty_extractor=current\nrtty_extractor_shadow=fast\n[bands]\n40m=7045500\n", NULL) &&
          !c.rtty_ev_shadow);
    check("rtty_extractor_shadow=v2 is refused (not tuned for RTTY yet)",
          !parse(&c, "[decode]\nrtty_extractor_shadow=v2\n[bands]\n40m=7045500\n", &err));
    g_clear_error(&err);
    check("rtty_extractor_shadow=bogus is refused",
          !parse(&c, "[decode]\nrtty_extractor_shadow=bogus\n[bands]\n40m=7045500\n", &err) && err &&
          strstr(err->message, "rtty_extractor_shadow"));
    g_clear_error(&err);
  }

  printf("== the RTTY engine\n");
  {
    SkimHdConfig c;
    GError *err = NULL;
    gboolean ok = parse(&c, "[bands]\n40m=7045500 cw,rtty\n", NULL);
    check("no [decode] rtty_engine: classic, hop 8 s",
          ok && c.rtty_engine == SKIM_RTTY_ENGINE_CLASSIC && c.rtty_deep_hop == 8.0 &&
          skim_hd_band_rtty_engine(&c, &c.band[0]) == SKIM_RTTY_ENGINE_CLASSIC);
    ok = parse(&c, "[decode]\nrtty_engine=deep\nrtty_deep_hop=10\n[bands]\n40m=7045500 cw,rtty\n"
               "20m=14045500 rtty:classic\n15m=21045500 rtty:deep\n", &err);
    if (!ok) { printf("       (%s)\n", err->message); }
    check("rtty_engine=deep, hop 10: a plain rtty band runs deep",
          ok && c.rtty_engine == SKIM_RTTY_ENGINE_DEEP && c.rtty_deep_hop == 10.0 &&
          skim_hd_band_rtty_engine(&c, &c.band[0]) == SKIM_RTTY_ENGINE_DEEP);
    check("rtty:classic and rtty:deep are the bands' own",
          ok && c.band[1].rtty && skim_hd_band_rtty_engine(&c, &c.band[1]) == SKIM_RTTY_ENGINE_CLASSIC &&
          c.band[2].rtty && skim_hd_band_rtty_engine(&c, &c.band[2]) == SKIM_RTTY_ENGINE_DEEP);
    char *m0 = ok ? skim_hd_band_modes(&c.band[0], c.engine) : NULL;
    char *m1 = ok ? skim_hd_band_modes(&c.band[1], c.engine) : NULL;
    char *m2 = ok ? skim_hd_band_modes(&c.band[2], c.engine) : NULL;
    check("written back: \"cw,rtty\", \"rtty:classic\", \"rtty:deep\"",
          m0 && strcmp(m0, "cw,rtty") == 0 && m1 && strcmp(m1, "rtty:classic") == 0 &&
          m2 && strcmp(m2, "rtty:deep") == 0);
    g_free(m0); g_free(m1); g_free(m2);
    g_clear_error(&err);
    check("rtty_engine=fast is refused, the message names deep",
          !parse(&c, "[decode]\nrtty_engine=fast\n[bands]\n40m=7045500\n", &err) && err &&
          strstr(err->message, "deep"));
    g_clear_error(&err);
    check("rtty_deep_hop 11 is refused (the merger's overlap)",
          !parse(&c, "[decode]\nrtty_deep_hop=11\n[bands]\n40m=7045500\n", NULL));
    check("rtty_deep_hop 3 is refused", !parse(&c, "[decode]\nrtty_deep_hop=3\n[bands]\n40m=7045500\n", NULL));
    skim_hd_config_clear(&c);
  }

  printf("== bands and modes\n");
  {
    SkimHdConfig c;
    GError *err = NULL;
    const gboolean ok = parse(&c,
        "[decode]\nengine=deepcw\n"
        "[bands]\n160m=1845500\n40m = 7045500 cw,rtty\n20m=14045500 cw:v2, rtty\n"
        "15m=21045500 rtty\n17m=18113500 cw:deepcw\n", &err);
    check("parses", ok);
    if (!ok) { printf("       (%s)\n", err->message); }
    check("no modes: CW with [decode] engine (deepcw)",
          ok && c.band[0].cw && !c.band[0].rtty && c.band[0].cw_engine == SKIM_CW_ENGINE_DEEPCW);
    check("cw,rtty: both, the default engine",
          ok && c.band[1].cw && c.band[1].rtty && c.band[1].centre_hz == 7045500 &&
          c.band[1].cw_engine == SKIM_CW_ENGINE_DEEPCW);
    check("cw:v2, rtty (space after the comma): v2 and RTTY",
          ok && c.band[2].cw && c.band[2].rtty && c.band[2].cw_engine == SKIM_CW_ENGINE_V2);
    check("rtty alone: no CW", ok && !c.band[3].cw && c.band[3].rtty);
    check("file order is receiver order", ok && c.nb == 5 && strcmp(c.band[4].name, "17m") == 0);
    char *m1 = ok ? skim_hd_band_modes(&c.band[2], c.engine) : NULL;
    char *m2 = ok ? skim_hd_band_modes(&c.band[0], c.engine) : NULL;
    check("modes written back: \"cw:v2,rtty\" and \"cw\"",
          m1 && strcmp(m1, "cw:v2,rtty") == 0 && m2 && strcmp(m2, "cw") == 0);
    g_free(m1);
    g_free(m2);
    skim_hd_config_clear(&c);
  }

  printf("== bands kept but off\n");
  {
    SkimHdConfig c;
    GError *err = NULL;
    const gboolean ok = parse(&c,
        "[bands]\n160m=1845500 cw,off\n80m=3545500\n12m=24915500 off\n"
        "a=1900000\nb=3600000\nc=7000000\nd=10100000\ne=14000000\nf=18100000\n"
        "g=21000000\n", &err);
    check("parses: eight on, three off (more lines than receivers)", ok && c.nb == 8 &&
          c.nlisted == 10);
    if (!ok) { printf("       (%s)\n", err->message); }
    check("the receivers skip the bands off (80m is RX1)",
          ok && strcmp(c.band[0].name, "80m") == 0 && strcmp(c.band[1].name, "a") == 0);
    check("listed keeps file order, off marked; \"off\" alone is CW",
          ok && strcmp(c.listed[0].name, "160m") == 0 && c.listed[0].off &&
          c.listed[2].off && c.listed[2].cw && !c.listed[1].off);
    char *m = ok ? skim_hd_band_modes(&c.listed[0], c.engine) : NULL;
    check("modes written back: \"cw,off\"", m && strcmp(m, "cw,off") == 0);
    g_free(m);
    skim_hd_config_clear(&c);
    g_clear_error(&err);
    check("refused: every band off",
          !parse(&c, "[bands]\n20m=14045500 off\n", &err) && err &&
          strstr(err->message, "every band is off"));
    g_clear_error(&err);
  }

  printf("== hub and worker\n");
  {
    static const char HUB[] =
        "[radio]\nrate=96000\n[bands]\n40m=7045500 cw,rtty\n20m=14045500 cw,rtty @pc2\n"
        "15m=21045500 cw:v2 @pc2\n10m=28045500 @pc3,off\n[decode]\nengine=v3\nsuppress_cw_on_rtty=true\n"
        "[feed]\ncall=OK1HRA\nport=7300\nmin_score=0.85\nlearn=true\n[hub]\nname=central\n"
        "[mqtt]\nbroker=192.168.1.10\ntopic=shack/temp\n";
    SkimHdConfig c;
    GError *err = NULL;
    const gboolean ok = parse(&c, HUB, &err);
    check("a hub: @pc2 on two bands, 40m here", ok && c.nb == 3 && !c.band[0].worker[0] &&
          strcmp(c.band[1].worker, "pc2") == 0 && c.band[1].rtty &&
          strcmp(c.band[2].worker, "pc2") == 0 && c.hub_port == 7380 &&
          strcmp(c.hub_name, "central") == 0 && g_strv_length(c.hub_allow) >= 4);
    if (!ok) { printf("       (%s)\n", err->message); }
    char *m = ok ? skim_hd_band_modes(&c.band[1], c.engine) : NULL;
    check("modes written back: \"cw,rtty @pc2\"", m && strcmp(m, "cw,rtty @pc2") == 0);
    g_free(m);
    skim_hd_config_clear(&c);
    g_clear_error(&err);
    char *frag = skim_hd_config_worker_fragment(HUB, strlen(HUB), "pc2");
    check("pc2's fragment: its two bands, no @, the rate, decode and the feed policy",
          frag && strstr(frag, "20m=14045500 cw,rtty\n") && strstr(frag, "15m=21045500 cw:v2\n") &&
          !strstr(frag, "40m") && !strstr(frag, "@") && strstr(frag, "rate=96000") &&
          strstr(frag, "suppress_cw_on_rtty=true") && strstr(frag, "min_score=0.85") &&
          strstr(frag, "call=OK1HRA") && !strstr(frag, "port=") && strstr(frag, "[cluster]") &&
          strstr(frag, "hub=central") && !strstr(frag, "[hub]"));
    check("… without the hub's [mqtt] (its page's own)", frag && !strstr(frag, "[mqtt]") && !strstr(frag, "shack/temp"));
    check("pc3 (its only band off) and an unknown worker get nothing",
          !skim_hd_config_worker_fragment(HUB, strlen(HUB), "pc3") &&
          !skim_hd_config_worker_fragment(HUB, strlen(HUB), "pc9"));
    static const char OWN[] =
        "# pc2\n[radio]\ntype=hub\nhost=auto\n[feed]\nport=7301\nmin_score=0.99\n"
        "[status]\nhttp_port=8074\n[hub]\nname=pc2\n[ft8]\ndepth=3\n[archive]\ndir=/tmp/x\n"
        "[datalog]\ndir=/tmp/pc2-dl\n";
    check("a worker's own ini parses without [bands]", parse(&c, OWN, &err) && c.nb == 0 &&
          c.source == SKIM_HD_SOURCE_HUB && strcmp(c.hub_name, "pc2") == 0);
    skim_hd_config_clear(&c);
    g_clear_error(&err);
    char *merged = frag ? skim_hd_config_worker_merge(OWN, strlen(OWN), frag, strlen(frag), &err) : NULL;
    gboolean mok = merged && parse(&c, merged, &err);
    check("merged: the hub's bands and policy, the worker's own type, page and name, no feed port",
          mok && c.nb == 2 && c.source == SKIM_HD_SOURCE_HUB && c.feed_port == 0 &&
          c.feed_min_score == 0.85 && c.suppress_cw_on_rtty && c.http_port == 8074 &&
          strcmp(c.hub_name, "pc2") == 0 && strcmp(c.feed_call, "OK1HRA") == 0 &&
          c.band[1].cw_engine == SKIM_CW_ENGINE_V2 && strstr(merged, "# pc2"));
    check("merged: the worker's own [ft8] gone (the hub has none: its defaults), no archive, "
          "its own datalog dir",
          mok && c.ft8_depth == 2 && !c.archive_dir && !c.db_dir && !c.rbn_on && !c.server_on &&
          c.datalog_dir && strcmp(c.datalog_dir, "/tmp/pc2-dl") == 0);
    if (!mok) { printf("       (%s)\n", err ? err->message : "?"); }
    if (mok) { skim_hd_config_clear(&c); }
    g_clear_error(&err);
    g_free(merged);
    g_free(frag);

    /* the whole config: every group the hub has but its own machine */
    static const char HUB2[] =
        "[radio]\nrate=96000\nhost=192.168.1.21\n[rp]\nmode=extended\n[bands]\n"
        "80m=3545500 cw,rtty,ft8,js8\n40m=7045500 cw,rtty,ft8,ft4,wspr,jtty,ohf @pc2\n"
        "20m=14045500 cw @pc2\n[schedule]\n80m=night\n40m.ft8=0600-1800\n20m=day\n"
        "[ft8]\ndepth=3\nthreads=4\nupload=true\n[js8]\nsubmodes=normal,fast\n[wspr]\ndeep=true\nupload=true\n"
        "[ohf]\nnarrow=false\n[thermal]\nenabled=true\nlimit_c=75\n[idle]\nenabled=true\n"
        "[cpu]\nturbo=off\n[decode]\nengine=v4\nextractor=strict\nextractor_shadow=v2\n"
        "[filter]\ncall_enabled=true\nbad=UA9\ngood=OK1ABC\n[station]\nlocator=JO60\n"
        "[datalog]\nenabled=true\ndir=/srv/dl\nrbn=telnet.reversebeacon.net:7000\n"
        "[db]\ncandidates=true\ndir=/srv/db\n[feed]\ncall=OK1HRA\nport=7300\naddress=x.example:7300\n"
        "pskreporter=FT8,FT4,JS8\n[rbn]\nenabled=true\n[server]\nenabled=true\nurl=wss://s.example/up\n"
        "[record]\nbands=40m\n[peers]\nhosts=10.0.0.9\n[status]\nhttp_port=9000\n[web]\n"
        "settings_from=10.0.0.1\n[hub]\nname=central\n[update]\nmode=notify\nfollow_hub=false\n"
        "[phase.80m]\nm1=1,2\n[visitors]\nlogin=false\n[page]\nbanner_text=hi\n[share]\nenabled=true\nbands=80m:1\n"
        "[aprsis]\nenabled=true\ncall=OK1HRA-10\n[sondehub]\nenabled=true\n";
    static const char *const GOOD[] = { "OK1XYZ", "OK1ABC", NULL };
    frag = skim_hd_config_worker_fragment_mask(HUB2, strlen(HUB2), "pc2", 0, TRUE, GOOD);
    check("the whole config: the modes' groups, the guards, the filter, the station, the update",
          frag && strstr(frag, "[ft8]\ndepth=3\nthreads=4\n") && strstr(frag, "submodes=normal,fast") &&
          strstr(frag, "[wspr]\ndeep=true") && strstr(frag, "[ohf]\nnarrow=false") &&
          strstr(frag, "limit_c=75") && strstr(frag, "[idle]") && strstr(frag, "turbo=off") &&
          strstr(frag, "extractor_shadow=v2") && strstr(frag, "bad=UA9") && strstr(frag, "locator=JO60") &&
          strstr(frag, "mode=notify") && strstr(frag, "candidates=true"));
    check("… its bands' schedule only, and the good calls whole",
          frag && strstr(frag, "40m.ft8=0600-1800") && strstr(frag, "20m=day") && !strstr(frag, "80m") &&
          strstr(frag, "good=OK1XYZ OK1ABC") && strstr(frag, "good_enabled=true"));
    check("… never the hub's own: radio host, board, hub, page, peers, RBN port, server, "
          "archive, record, its directories, its feed port and address",
          frag && !strstr(frag, "192.168.1.21") && !strstr(frag, "[rp]") && !strstr(frag, "name=central") &&
          !strstr(frag, "[status]") && !strstr(frag, "[web]") && !strstr(frag, "[peers]") &&
          !strstr(frag, "[rbn]") && !strstr(frag, "[server]") && !strstr(frag, "[record]") &&
          !strstr(frag, "/srv/") && !strstr(frag, "reversebeacon") && !strstr(frag, "7300") &&
          !strstr(frag, "phase.80m") && !strstr(frag, "[visitors]") && !strstr(frag, "banner") &&
          !strstr(frag, "[share]") && !strstr(frag, "[aprsis]") && !strstr(frag, "[sondehub]"));
    merged = frag ? skim_hd_config_worker_merge(OWN, strlen(OWN), frag, strlen(frag), &err) : NULL;
    mok = merged && parse(&c, merged, &err);
    check("merged: the hub's modes, guards and filter; uploads, the database, OHF's saving (the hub "
          "keeps them) and the RBN's raw feed off at the worker",
          mok && c.nb == 2 && c.ft8_depth == 3 && c.thermal && c.idle && c.cpu_turbo == 0 &&
          c.band[0].ft8 && c.band[0].ohf && !c.ohf_save && !c.ft8_upload && !c.wspr_upload && !c.db_dir &&
          c.db_candidates && c.datalog_on && strcmp(c.datalog_dir, "/tmp/pc2-dl") == 0 &&
          (!c.datalog_rbn || !c.datalog_rbn[0]) && c.filter_bad && c.good_calls &&
          g_strv_length(c.good_calls) == 2 && strcmp(c.locator, "JO60") == 0 &&
          c.band[0].sched[SKIM_HD_M_FT8].n > 0 && c.http_port == 8074 && c.update_mode == 1 &&
          !c.update_follow && !(c.route[SKIM_HD_TO_PSKR]) && !c.aprsis_on && !c.sondehub_on &&
          !c.route[SKIM_HD_TO_APRSIS] && !c.route[SKIM_HD_TO_SONDEHUB]);
    if (!mok) { printf("       (%s)\n", err ? err->message : "?"); }
    if (mok) { skim_hd_config_clear(&c); }
    g_clear_error(&err);
    g_free(merged);
    g_free(frag);
    {                                          /* an older hub's fragment: as before */
      static const char OLD[] = "# from the hub central for the worker pc2\n[radio]\nrate=96000\n"
                                "[bands]\n20m=14045500 cw\n[decode]\nengine=v3\n[feed]\ncall=OK1HRA\n";
      merged = skim_hd_config_worker_merge(OWN, strlen(OWN), OLD, strlen(OLD), &err);
      mok = merged && parse(&c, merged, &err);
      check("an older hub's fragment: the bands and decode from it, the rest the worker's own",
            mok && c.nb == 1 && c.feed_port == 7301 && c.ft8_depth == 3 && c.archive_dir);
      if (mok) { skim_hd_config_clear(&c); }
      g_clear_error(&err);
      g_free(merged);
    }
    {                                          /* a phased band on a worker (2026-12-17) */
      static const char HUB3[] =
          "[radio]\nhost=192.168.1.21\nrate=96000\n[bands]\n40m=7045500 cw ip=ab\n"
          "20m=14045500 cw,ft8 ip=ab @pc2\n15m=21045500 cw in=12 @pc2\n17m=18085500 cw @pc2\n"
          "[phase]\nmode=mrc\ndigital=merged\n[phase.20m]\nfixed_gain_db=3.00\nm2=6.00,180.0\n"
          "[phase.40m]\nm1=1.00,2.0\n[hub]\nname=central\n";
      check("a hub: a phased band named for a worker parses (received here, both antennas)",
            parse(&c, HUB3, &err) && c.nb == 4 && c.band[1].phased && strcmp(c.band[1].worker, "pc2") == 0 &&
            c.band[2].phased && c.band[2].same_ip && !c.band[3].phased);
      if (err) { printf("       (%s)\n", err->message); }
      skim_hd_config_clear(&c);
      g_clear_error(&err);
      frag = skim_hd_config_worker_fragment_mask(HUB3, strlen(HUB3), "pc2", 0, TRUE, NULL);
      check("pc2's fragment: 20m and 15m phased as \"ip=ab\" (in=12's IP layout left at the hub), 17m not",
            frag && strstr(frag, "20m=14045500 cw,ft8 ip=ab\n") && strstr(frag, "15m=21045500 cw ip=ab\n") &&
            strstr(frag, "17m=18085500 cw\n") && !strstr(frag, "in=12"));
      check("… with [phase] and its bands' [phase.20m], never the hub's own 40m",
            frag && strstr(frag, "[phase]\nmode=mrc\ndigital=merged") &&
            strstr(frag, "[phase.20m]\nfixed_gain_db=3.00\nm2=6.00,180.0\n") && !strstr(frag, "phase.40m"));
      static const char OWN3[] = "[radio]\ntype=hub\n[hub]\nname=pc2\n[phase.20m]\nfixed_gain_db=-9.00\n"
                                 "[phase.10m]\nm3=1.00,1.0\n";
      merged = frag ? skim_hd_config_worker_merge(OWN3, strlen(OWN3), frag, strlen(frag), &err) : NULL;
      mok = merged && parse(&c, merged, &err);
      check("merged on the worker (type=hub): 20m and 15m phased, the hub's Fixed weight and "
            "memory over its own, [phase] mode from the hub",
            mok && c.nb == 3 && c.source == SKIM_HD_SOURCE_HUB && c.band[0].phased && !c.band[0].same_ip &&
            c.band[1].phased && !c.band[2].phased && c.band[0].fixed_gain_db == 3.0 &&
            c.band[0].mem[1][0] == 6.0 && c.band[0].mem[1][1] == 180.0 && c.phase_mode == SKIM_PHASE_MRC &&
            c.phase_digital == 2 && !strstr(merged, "-9.00"));
      if (!mok) { printf("       (%s)\n", err ? err->message : "?"); }
      if (mok) { skim_hd_config_clear(&c); }
      g_clear_error(&err);
      g_free(merged);
      g_free(frag);
      frag = skim_hd_config_worker_fragment_mask(HUB3, strlen(HUB3), "pc2", 0, FALSE, NULL);
      check("an older worker (one antenna): every band unphased, no [phase.20m]",
            frag && strstr(frag, "20m=14045500 cw,ft8\n") && strstr(frag, "15m=21045500 cw\n") &&
            !strstr(frag, "ip=ab") && !strstr(frag, "phase.20m"));
      g_free(frag);
      /* bands of several rates for one worker (2026-12-17, Dan: "160m and
       * 10m: one worker (@hra2) takes one rate" — refused until then; and a
       * band with its own rate= never reached a worker at all: the hub's
       * fragment and the worker's merge refused rate= without SKRS) */
      static const char HUB4[] =
          "[radio]\nhost=a\nrate=96000\n[rp]\nstream=skrs\n[bands]\n160m=1830000 cw rate=48 @hra2\n"
          "40m=7030000 cw\n10m=28030000 cw rate=384 @hra2\n20m=14030000 cw @hra2\n17m=18090000 cw rate=48 @pc3\n";
      check("a hub: one worker's bands at 48, 384 and 96 kHz parse",
            parse(&c, HUB4, &err) && c.nb == 5 && c.band[0].rate == 48000 && c.band[2].rate == 384000);
      if (err) { printf("       (%s)\n", err->message); } else { skim_hd_config_clear(&c); }
      g_clear_error(&err);
      frag = skim_hd_config_worker_fragment_mask(HUB4, strlen(HUB4), "hra2", 0, TRUE, NULL);
      check("hra2's fragment: [radio] rate its first band's, the others their own rate=",
            frag && strstr(frag, "[radio]\nrate=48000\n") && strstr(frag, "160m=1830000 cw\n") &&
            strstr(frag, "10m=28030000 cw rate=384\n") && strstr(frag, "20m=14030000 cw rate=96\n"));
      mok = frag && parse(&c, frag, &err);
      check("… which the hub reads back (its bands, their rates: the link's queue)",
            mok && c.nb == 3 && c.band[0].rate == 48000 && c.band[1].rate == 384000 && c.band[2].rate == 96000);
      if (!mok) { printf("       (%s)\n", err ? err->message : "?"); } else { skim_hd_config_clear(&c); }
      g_clear_error(&err);
      static const char OWN4[] = "[radio]\ntype=hub\nhost=auto\n[hub]\nname=hra2\n";
      merged = frag ? skim_hd_config_worker_merge(OWN4, strlen(OWN4), frag, strlen(frag), &err) : NULL;
      mok = merged && parse(&c, merged, &err);
      check("… merged on the worker (P1 of its own, no [rp]): each band at the hub's rate",
            mok && c.nb == 3 && c.source == SKIM_HD_SOURCE_HUB && c.band[0].rate == 48000 &&
            c.band[1].rate == 384000 && c.band[2].rate == 96000);
      if (!mok) { printf("       (%s)\n", err ? err->message : "?"); } else { skim_hd_config_clear(&c); }
      g_clear_error(&err);
      g_free(merged);
      g_free(frag);
      frag = skim_hd_config_worker_fragment_mask(HUB4, strlen(HUB4), "pc3", 0, TRUE, NULL);
      merged = frag ? skim_hd_config_worker_merge(OWN4, strlen(OWN4), frag, strlen(frag), &err) : NULL;
      mok = merged && parse(&c, merged, &err);
      check("one band with its own rate= on a worker: no rate= (one rate, as an older worker reads it), 48 kHz",
            frag && strstr(frag, "[radio]\nrate=48000\n") && strstr(frag, "17m=18090000 cw\n") && mok &&
            c.nb == 1 && c.band[0].rate == 48000);
      if (!mok) { printf("       (%s)\n", err ? err->message : "?"); } else { skim_hd_config_clear(&c); }
      g_clear_error(&err);
      g_free(merged);
      g_free(frag);
      check("refused still: rate= on a hub without its own bitstream",
            !parse(&c, "[radio]\nhost=a\n[bands]\n20m=14030000 cw rate=48 @pc2\n", &err) &&
            strstr(err->message, "rate= is IonoSpotter's own bitstream's"));
      g_clear_error(&err);
      check("the mock's phased band (a second synthetic antenna, the gate hub-phase)",
            parse(&c, "[radio]\ntype=mock\n[bands]\n20m=14045500 cw ip=ab @pc2\n40m=7045500 cw\n", &err) &&
            c.band[0].phased && !c.band[1].phased);
      if (err) { printf("       (%s)\n", err->message); } else { skim_hd_config_clear(&c); }
      g_clear_error(&err);
    }
    check("refused: @worker on a worker",
          !parse(&c, "[radio]\ntype=hub\n[bands]\n20m=14045500 @pc3\n", &err) &&
          strstr(err->message, "cannot pass"));
    g_clear_error(&err);
    check("refused: @worker with the hub server off",
          !parse(&c, "[bands]\n20m=14045500 @pc3\n[hub]\nport=0\n", &err) &&
          strstr(err->message, "[hub] port is 0"));
    g_clear_error(&err);
    check("refused: a bad worker name",
          !parse(&c, "[bands]\n20m=14045500 @pc/3\n", &err) && strstr(err->message, "@pc/3"));
    g_clear_error(&err);
  }

  printf("== radio and feed\n");
  {
    SkimHdConfig c;
    GError *err = NULL;
    const gboolean ok = parse(&c,
        "[radio]\nhost=192.168.1.21@3.81, 192.168.1.71\nclock_ppm=-1.5\nrate=192000\n"
        "[bands]\n20m=14045500\n"
        "[feed]\ncall= OK1HRA \nport=7302\nmin_score=0.9\nsettle_s=0\nfresh_s=120\n"
        "gate=gates/g.ini\ngate_mode= on\n"
        "[record]\nbands=20m, 40m\nminutes=0\n", &err);
    check("parses", ok);
    if (!ok) { printf("       (%s)\n", err->message); }
    check("two radios in order, each with its clock",
          ok && g_strv_length(c.hosts) == 2 && strcmp(c.hosts[1], "192.168.1.71") == 0 &&
          c.host_ppm[0] == 3.81 && c.host_ppm[1] == -1.5 &&
          strcmp(c.hosts_text, "192.168.1.21, 192.168.1.71") == 0);
    check("rate 192 kHz", ok && c.rate == 192000);
    {
      SkimHdConfig a;
      static const char T[] = "[radio]\nhost=192.168.1.21@3.81, AUTO\nclock_ppm=1\n[bands]\n20m=14045500\n";
      GError *e = NULL;
      const gboolean aok = skim_hd_config_parse(&a, T, strlen(T), "/tmp/a.ini", &e);
      check("a named radio, then auto (at clock_ppm)",
            aok && g_strv_length(a.hosts) == 2 && strcmp(a.hosts[1], "auto") == 0 &&
            a.host_ppm[1] == 1.0);
      if (aok) { skim_hd_config_clear(&a); }
      g_clear_error(&e);
      static const char N[] = "[bands]\n20m=14045500\n";
      const gboolean nok = skim_hd_config_parse(&a, N, strlen(N), "/tmp/n.ini", &e);
      check("no host = auto", nok && strcmp(a.hosts[0], "auto") == 0);
      if (nok) { skim_hd_config_clear(&a); }
      g_clear_error(&e);
    }
    check("call trimmed, port, score", ok && strcmp(c.feed_call, "OK1HRA") == 0 &&
          c.feed_port == 7302 && c.feed_min_score == 0.9);
    check("settle_s=0 in the file = off (-1), fresh_s kept",
          ok && c.feed_settle_s < 0 && c.feed_fresh_s == 120 && c.feed_fold_s == 0);
    /* gate=, gate_mode= above: the learned gate's keys (gone 2026-12-24) —
     * a file that still has them parses ("parses" above) */
    check("record: both bands, minutes 0 → 10, the default dir",
          ok && g_strv_length(c.rec_bands) == 2 && strcmp(c.rec_bands[1], "40m") == 0 &&
          c.rec_minutes == 10 && strcmp(c.rec_dir, "/var/tmp/ionospotter-iq") == 0);
    check("no rtty= in [feed]: RTTY on the feed", ok && c.feed_rtty);
    check("[datalog] when_full: stop without the key", ok && c.datalog_full == SKIM_DL_FULL_STOP);
    skim_hd_config_clear(&c);
    {
      SkimHdConfig w;
      GError *e = NULL;
      static const char WD[] = "[bands]\n20m=14045500\n[datalog]\nwhen_full= delete \n";
      const gboolean wok = skim_hd_config_parse(&w, WD, strlen(WD), "/tmp/w.ini", &e);
      check("[datalog] when_full=delete", wok && w.datalog_full == SKIM_DL_FULL_DELETE);
      if (wok) { skim_hd_config_clear(&w); }
      g_clear_error(&e);
      static const char WS[] = "[bands]\n20m=14045500\n[datalog]\nwhen_full=\n";
      const gboolean sok = skim_hd_config_parse(&w, WS, strlen(WS), "/tmp/w.ini", &e);
      check("… blank = stop", sok && w.datalog_full == SKIM_DL_FULL_STOP);
      if (sok) { skim_hd_config_clear(&w); }
      g_clear_error(&e);
      static const char WB[] = "[bands]\n20m=14045500\n[datalog]\nwhen_full=rotate\n";
      const gboolean bok = skim_hd_config_parse(&w, WB, strlen(WB), "/tmp/w.ini", &e);
      check("… anything else refused, the two named", !bok && e && strstr(e->message, "stop or delete"));
      if (bok) { skim_hd_config_clear(&w); }
      g_clear_error(&e);
    }
    /* each tile's switch (2026-12-04): off keeps the values, without the key as before */
    check("switches off: no seats, no archive, no filters, no hub or peers, a quiet console",
          parse(&c, "[bands]\n20m=14045500\n[access]\nenabled=false\nper_ip=3\n"
                    "[archive]\nenabled=false\ndir=/tmp/a\n[filter]\ncall_enabled=false\ncall=OK\nmycall=true\n"
                    "bad_enabled=false\nbad=UA9\ngood_enabled=false\ngood=OK1ABC\n"
                    "[hub]\nenabled=false\n[peers]\nenabled=false\nhosts=pc2\n[status]\nconsole=false\nconsole_s=5\n", NULL) &&
          c.access_per_ip == 0 && c.access_users == 0 && !c.archive_dir && c.archive_where &&
          strcmp(c.archive_where, "/tmp/a") == 0 && !c.filter_call && !c.filter_mycall &&
          !c.filter_bad && !c.good_on && !c.good_calls && c.hub_port == 0 && !c.peers[0] && c.console_s == 0);
    skim_hd_config_clear(&c);
    check("without the switches: as before (seats 1/20, the archive while dir, the hub, console default)",
          parse(&c, "[bands]\n20m=14045500\n[archive]\ndir=/tmp/a\n[filter]\nbad=UA9\n[peers]\nhosts=pc2\n", NULL) &&
          c.access_per_ip == 1 && c.access_users == 20 && c.archive_dir && strcmp(c.archive_dir, "/tmp/a") == 0 &&
          c.filter_bad && c.good_on && c.hub_port == SKIM_HD_HUB_PORT && c.peers[0] && c.console_s == -1);
    skim_hd_config_clear(&c);
    check("the archive on without a directory: ~/ionospotter-spots; the console on with 0 s: the default",
          parse(&c, "[bands]\n20m=14045500\n[archive]\nenabled=true\n[status]\nconsole=true\nconsole_s=0\n", NULL) &&
          c.archive_dir && g_str_has_suffix(c.archive_dir, "/ionospotter-spots") && c.console_s == -1);
    skim_hd_config_clear(&c);
    check("record off: no bands, its directory still known (the disk chart counts what lies there)",
          parse(&c, "[bands]\n20m=14045500\n[record]\nenabled=false\nbands=20m\ndir=/srv/iq\n", NULL) &&
          !c.rec_bands && c.rec_dir && strcmp(c.rec_dir, "/srv/iq") == 0);
    skim_hd_config_clear(&c);
    check("no [record] at all: the default directory, nothing recorded",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && !c.rec_bands && c.rec_dir &&
          strcmp(c.rec_dir, "/var/tmp/ionospotter-iq") == 0 && !c.archive_dir && c.archive_where &&
          g_str_has_suffix(c.archive_where, "/ionospotter-spots"));
    skim_hd_config_clear(&c);
    check("[feed] rtty=false keeps the feed CW only",
          parse(&c, "[bands]\n20m=14045500 cw,rtty\n[feed]\nrtty=false\n", NULL) &&
          !c.feed_rtty && c.band[0].rtty);
    skim_hd_config_clear(&c);
    check("[decode] suppress_cw_on_rtty=true",
          parse(&c, "[bands]\n20m=14045500 cw,rtty\n[decode]\nsuppress_cw_on_rtty=true\n", NULL) &&
          c.suppress_cw_on_rtty);
    skim_hd_config_clear(&c);
    check("[decode] adaptive RTTY off by default: 100 spots in 2 min",
          parse(&c, "[bands]\n20m=14045500 cw,rtty\n[decode]\nrtty_adaptive_spots=\n", NULL) &&
          !c.rtty_adaptive && c.rtty_adaptive_spots == 100 && c.rtty_adaptive_minutes == 2);
    skim_hd_config_clear(&c);
    check("[decode] rtty_adaptive=true, 50 spots in 3 min",
          parse(&c, "[bands]\n20m=14045500 cw,rtty\n[decode]\nrtty_adaptive=true\n"
                    "rtty_adaptive_spots=50\nrtty_adaptive_minutes=3\n", NULL) &&
          c.rtty_adaptive && c.rtty_adaptive_spots == 50 && c.rtty_adaptive_minutes == 3);
    skim_hd_config_clear(&c);
    check("[decode] rtty_adaptive_minutes refused out of 1–30, spots not whole",
          !parse(&c, "[bands]\n20m=14045500\n[decode]\nrtty_adaptive_minutes=0\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[decode]\nrtty_adaptive_minutes=31\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[decode]\nrtty_adaptive_spots=2.5\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[decode]\nrtty_adaptive_spots=many\n", NULL));
    skim_hd_config_clear(&c);
    check("[visitors] sign-in on by default, free from the private networks",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && c.visitors_login &&
          g_strv_contains((const char *const *)c.visitors_free, "192.168.0.0/16") &&
          g_strv_contains((const char *const *)c.visitors_free, "fc00::/7"));
    skim_hd_config_clear(&c);
    check("[visitors] off, free from one network",
          parse(&c, "[bands]\n20m=14045500\n[visitors]\nlogin=false\nfree_from=203.0.113.0/24\n", NULL) &&
          !c.visitors_login && g_strv_length(c.visitors_free) == 1);
    skim_hd_config_clear(&c);
    check("[visitors] free_from refused when it is no network",
          !parse(&c, "[bands]\n20m=14045500\n[visitors]\nfree_from=lan\n", NULL));
    check("[thermal] off by default: limit from the sensor, 5 min, margin 3, a test 5 min each 30; FPGA 82, margin 1",
          parse(&c, "[bands]\n20m=14045500\n[thermal]\nlimit_c=\n", NULL) && !c.thermal &&
          c.thermal_limit_c == 0 && c.thermal_average_min == 5 && c.thermal_margin_c == 3 &&
          c.thermal_probe_every_min == 30 && c.thermal_probe_min == 5 &&
          c.thermal_fpga_limit_c == 82 && c.thermal_fpga_margin_c == 1);
    skim_hd_config_clear(&c);
    check("[thermal] fpga_restore_margin_c=2.5; 30 refused",
          parse(&c, "[bands]\n20m=14045500\n[thermal]\nfpga_restore_margin_c=2.5\n", NULL) &&
          c.thermal_fpga_margin_c == 2.5 &&
          !parse(&c, "[bands]\n20m=14045500\n[thermal]\nfpga_restore_margin_c=30\n", NULL));
    skim_hd_config_clear(&c);
    check("[thermal] probe_every_min=0 (no rotation), =60 with probe_min=10",
          parse(&c, "[bands]\n20m=14045500\n[thermal]\nprobe_every_min=0\n", NULL) &&
          c.thermal_probe_every_min == 0 &&
          parse(&c, "[bands]\n20m=14045500\n[thermal]\nprobe_every_min=60\nprobe_min=10\n", NULL) &&
          c.thermal_probe_every_min == 60 && c.thermal_probe_min == 10);
    skim_hd_config_clear(&c);
    check("[thermal] refused: probe_every_min=5, probe_min=0",
          !parse(&c, "[bands]\n20m=14045500\n[thermal]\nprobe_every_min=5\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[thermal]\nprobe_min=0\n", NULL));
    skim_hd_config_clear(&c);
    check("[thermal] on at 82.5 °C, 10 min, margin 2",
          parse(&c, "[bands]\n20m=14045500\n[thermal]\nenabled=true\nlimit_c=82.5\naverage_min=10\n"
                    "restore_margin_c=2\n", NULL) &&
          c.thermal && c.thermal_limit_c == 82.5 && c.thermal_average_min == 10 &&
          c.thermal_margin_c == 2);
    skim_hd_config_clear(&c);
    check("[thermal] refused: limit 30 °C, 120 °C, average 0 min",
          !parse(&c, "[bands]\n20m=14045500\n[thermal]\nlimit_c=30\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[thermal]\nlimit_c=120\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[thermal]\naverage_min=0\n", NULL));
    check("[wspr] default: off, no upload",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && !c.wspr && !c.wspr_upload &&
          !c.wspr_call && !c.wspr_locator[0] && !c.wspr_deep && c.wspr_subtract);
    check("[wspr] deep=true, subtract=false read",
          parse(&c, "[bands]\n20m=14045500\n[wspr]\ndeep=true\nsubtract=false\n", NULL) &&
          c.wspr_deep && !c.wspr_subtract);
    skim_hd_config_clear(&c);
    check("[wspr] on, upload with [feed] call and [station] locator; call/locator in capitals",
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=ok1hra\n[station]\nlocator=jo70\n"
                    "[wspr]\nenabled=true\nupload=true\n", NULL) && c.wspr && c.wspr_upload &&
          /* [wspr] call / locator of before: read, left (Dan, 2026-11-27: the global ones) —
           * without [feed] call nothing is uploaded */
          parse(&c, "[bands]\n20m=14045500\n[wspr]\nenabled=true\nupload=true\ncall=ok1hra/p\n"
                    "locator=jo70ab\n", NULL) && !c.wspr_upload && c.upload_no_station &&
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=ok1hra\n[station]\nlocator=jo70\n"
                    "[wspr]\nenabled=true\nupload=true\ncall=ok1hra/p\nlocator=jo70ab\n", NULL) &&
          !c.wspr_call && !c.wspr_locator[0]);
    skim_hd_config_clear(&c);
    check("[wspr] an upload without a call or a locator: off, said (no refusal); a bad call, a bad locator refused",
          parse(&c, "[bands]\n20m=14045500\n[station]\nlocator=JO70\n[wspr]\nenabled=true\nupload=true\n", NULL) &&
          !c.wspr_upload && c.upload_no_station &&
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=OK1HRA\n[wspr]\nenabled=true\nupload=true\n", NULL) &&
          !c.wspr_upload && c.upload_no_station &&
          !parse(&c, "[bands]\n20m=14045500\n[wspr]\ncall=OK-1\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[wspr]\nlocator=JO7\n", NULL));
    check("[ft8] default: off; FT8 + FT4, to the feed, depth 2, 200-3500 Hz, a thread a CPU",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && !c.ft8 && c.ft8_ft8 && c.ft8_ft4 &&
          c.ft8_feed && c.ft8_depth == 2 && c.ft8_lo_hz == 200 && c.ft8_hi_hz == 3500 &&
          c.ft8_threads == (guint)MAX(1, g_get_num_processors()));
    check("[ft8] blank values are the defaults (the web form's empty fields)",
          parse(&c, "[bands]\n20m=14045500\n[ft8]\nenabled=true\ndepth=\nlo_hz=\nhi_hz=\nthreads=\n", NULL) &&
          c.ft8 && c.ft8_depth == 2 && c.ft8_lo_hz == 200 && c.ft8_hi_hz == 3500 && c.ft8_threads == (guint)MAX(1, g_get_num_processors()));
    check("[ft8] read: FT4 off, page only, depth 3, 300-3000 Hz, 4 threads",
          parse(&c, "[bands]\n20m=14045500\n[ft8]\nenabled=true\nft4=false\nfeed=false\ndepth=3\n"
                    "lo_hz=300\nhi_hz=3000\nthreads=4\n", NULL) &&
          c.ft8 && c.ft8_ft8 && !c.ft8_ft4 && !c.ft8_feed && c.ft8_depth == 3 && c.ft8_lo_hz == 300 &&
          c.ft8_hi_hz == 3000 && c.ft8_threads == 4);
    check("[ft8] PSK Reporter: none without a call; on by default with [feed] call and [station] locator "
          "(every mode where it can go), off with upload=false; the gate's host:port",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && !c.ft8_upload && !c.ft8_call &&
          !c.ft8_locator[0] && !c.ft8_pskr_host &&
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=ok1hra\n[station]\nlocator=jo70\n"
                    "[ft8]\nenabled=true\n", NULL) && c.ft8_upload &&
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=ok1hra\n[station]\nlocator=jo70\n"
                    "[ft8]\nenabled=true\nupload=false\n", NULL) && !c.ft8_upload &&
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=ok1hra\n[station]\nlocator=jo70\n"
                    "[ft8]\nenabled=true\nupload=true\n", NULL) && c.ft8_upload &&
          parse(&c, "[bands]\n20m=14045500\n[ft8]\nenabled=true\nupload=true\ncall=ok1hra/p\n"
                    "locator=jo70ab\n", NULL) && !c.ft8_upload &&
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=ok1hra\n[station]\nlocator=jo70\n"
                    "[ft8]\nenabled=true\nupload=true\ncall=ok1hra/p\nlocator=jo70ab\n"
                    "pskreporter=127.0.0.1:14739\n", NULL) &&
          !c.ft8_call && !c.ft8_locator[0] &&
          g_strcmp0(c.ft8_pskr_host, "127.0.0.1") == 0 && c.ft8_pskr_port == 14739);
    skim_hd_config_clear(&c);
    check("[ft8] an upload without a call or a locator: off (no refusal); refused: a bad call, locator, host:port",
          parse(&c, "[bands]\n20m=14045500\n[station]\nlocator=JO70\n[ft8]\nenabled=true\nupload=true\n", NULL) &&
          !c.ft8_upload &&
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=OK1HRA\n[ft8]\nenabled=true\nupload=true\n", NULL) &&
          !c.ft8_upload &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\ncall=OK-1\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\nlocator=JO7\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\npskreporter=localhost\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\npskreporter=localhost:0\n", NULL));
    {
      const char *st = "[bands]\n20m=14045500\n[feed]\ncall=OK1HRA\n[station]\nlocator=JO70\n";
      char *t1 = g_strconcat(st, "[feed]\nrtty=false\n[ft8]\nfeed=false\nupload=true\n[js8]\nupload=false\n"
                             "[wspr]\nupload=false\n", NULL);
      check("the matrix from the keys of before: RTTY off the telnet feed and the RBN's port, FT8/FT4 "
            "the page only, PSK Reporter FT8/FT4 not JS8, no WSPRnet; WSPR on the telnet feed",
            parse(&c, t1, NULL) &&
            c.route[SKIM_HD_TO_TELNET] == (SKIM_HD_R_CW | SKIM_HD_R_JS8 | SKIM_HD_R_WSPR | SKIM_HD_R_JTTY | SKIM_HD_R_OHF) &&
            c.route[SKIM_HD_TO_RBN] == SKIM_HD_R_CW &&
            c.route[SKIM_HD_TO_PSKR] == (SKIM_HD_R_FT8 | SKIM_HD_R_FT4 | SKIM_HD_R_OHF | SKIM_HD_R_JTTY) &&
            c.route[SKIM_HD_TO_WSPRNET] == 0 &&
            !c.feed_rtty && !c.ft8_feed && c.js8_feed);
      g_free(t1);
      t1 = g_strconcat(st, "[feed]\nrtty=false\ntelnet=cw, rtty,FT4\nrbn=none\npskreporter=JS8\nwsprnet=\n"
                       "archive=CW\n[js8]\nenabled=true\nupload=false\n", NULL);
      /* the long-wave time signals (docs/TIMESIGNALS.md): a band's `time` */
      check("time: LF=138000 time — no CW, no RTTY, no digital mode; its own rate on the bitstream; written back",
            parse(&c, "[radio]\nrate=96000\n[rp]\nstream=skrs\n[bands]\nLF=138000 time,rate=192\n40m=7045500 cw\n", NULL) && c.nb == 2 &&
            c.time && c.band[0].time && !c.band[0].cw && !c.band[0].rtty && !c.band[0].ft8 && !c.band[0].wspr && c.band[0].rate == 192000 &&
            !c.band[1].time && c.band[1].cw && c.band[1].rate == 96000);
      {
        SkimHdBand b = { .time = TRUE, .phase_mode = -1 };
        char *m = skim_hd_band_modes(&b, SKIM_CW_ENGINE_V4);
        check("time: named by skim_hd_band_modes", g_strcmp0(m, "time") == 0);
        g_free(m);
      }
      check("time: beside CW; none of it by default; the test signal's band may have its own rate",
            parse(&c, "[bands]\nLF=138000 cw,time\n", NULL) && c.band[0].cw && c.band[0].time &&
            parse(&c, "[bands]\n160m=1845000\n", NULL) && !c.time && !c.band[0].time &&
            parse(&c, "[radio]\ntype=mock\nrate=48000\n[bands]\nLF=138000 time,rate=192\n", NULL) && c.band[0].rate == 192000);
      check("time: a file's old [ft8] stays the way it was",
            parse(&c, "[bands]\nLF=138000 time\n40m=7074000 cw\n[ft8]\nenabled=true\n[station]\ncall=OK1HRA\n", NULL) && c.band[1].ft8 == (parse(&c, "[bands]\n40m=7074000 cw\n[ft8]\nenabled=true\n[station]\ncall=OK1HRA\n", NULL) && c.band[0].ft8));
      check("time on both antennas: in=12, ip=ab, written back; alone in its band or not",
            parse(&c, "[rp]\nstream=skrs\n[bands]\nLF=138000 time,in=12,rate=192\n40m=7045500 cw,time\n", NULL) && c.band[0].time && c.band[0].phased &&
            c.nslots == 3 && skim_hd_band_time_only(&c.band[0]) && !skim_hd_band_time_only(&c.band[1]) &&
            parse(&c, "[bands]\nLF=138000 time ip=ab\n", NULL) && c.band[0].time && c.band[0].phased && !c.band[0].same_ip);
      {
        SkimHdBand b = { .time = TRUE, .phased = TRUE, .same_ip = TRUE, .phase_mode = -1 };
        char *m = skim_hd_band_modes(&b, SKIM_CW_ENGINE_V4);
        check("time on both antennas: named by skim_hd_band_modes", g_strcmp0(m, "time in=12") == 0);
        g_free(m);
      }
      check("time refused: on a worker; a centre under 50 kHz",
            !parse(&c, "[hub]\nenabled=true\n[bands]\nLF=138000 time @pc2\n", NULL) &&
            !parse(&c, "[bands]\nLF=49000 time\n", NULL) && parse(&c, "[bands]\nLF=50000 time\n", NULL));
      check("[ohf]: the band plans' dials, narrow slots, kept 90 days / 1000 MB by default; dials read (MHz, kHz, Hz, n); "
            "refused: a bad dial, 0 days; a band's ohf token; OHF to the telnet feed and PSK Reporter (v0.5.3)",
            parse(&c, "[bands]\n40m=7045500 cw,ohf\n", NULL) && !c.ohf_dials && c.ohf_narrow && c.ohf_deep && c.ohf_save &&
            c.ohf_keep_days == 90 && c.ohf_max_mb == 1000 && c.band[0].ohf && c.ohf &&
            (c.route[SKIM_HD_TO_TELNET] & SKIM_HD_R_OHF) && (c.route[SKIM_HD_TO_PSKR] & SKIM_HD_R_OHF) &&
            c.pskr_more == 0 /* no call, no locator */ && c.upload_no_station &&
            parse(&c, "[bands]\n40m=7045500 cw,ohf\n[station]\nlocator=JO70\n[feed]\ncall=OK1HRA\npskreporter=OHF\n", NULL) &&
            c.route[SKIM_HD_TO_PSKR] == SKIM_HD_R_OHF && c.pskr_more == SKIM_HD_R_OHF && !c.upload_no_station);
      check("[ohf] dials read (MHz, kHz, Hz, n), the switches and limits",
            parse(&c, "[bands]\n40m=7045500 cw,ohf\n[ohf]\ndials=7.088 10133n 14115000 14.120nd 7.090D\nnarrow=false\n"
                      "deep=false\nsave=false\nkeep_days=7\nmax_mb=50\n", NULL) &&
            g_strcmp0(c.ohf_dials, "7.088 10133n 14115000 14.120nd 7.090D") == 0 &&
            !c.ohf_narrow && !c.ohf_deep && !c.ohf_save && c.ohf_keep_days == 7 && c.ohf_max_mb == 50);
      check("[ohf] dials=none taken (Settings' table, every tick off)",
            parse(&c, "[bands]\n40m=7045500 cw,ohf\n[ohf]\ndials=none\n", NULL) && g_strcmp0(c.ohf_dials, "none") == 0);
      check("[ohf] refused: a bad dial, 0 days",
            !parse(&c, "[bands]\n40m=7088000\n[ohf]\ndials=7.088 banana\n", NULL) &&
            !parse(&c, "[bands]\n40m=7088000\n[ohf]\nkeep_days=0\n", NULL));
      check("JTTY to PSK Reporter (2026-12-20): by default and when named, with a call and locator (pskr_more); "
            "a JTTY band's upload without them is upload_no_station",
            parse(&c, "[bands]\n40m=7045500 cw,jtty\n[feed]\ncall=OK1HRA\n[station]\nlocator=JO70\n[feed]\npskreporter=JTTY\n", NULL) &&
            c.route[SKIM_HD_TO_PSKR] == SKIM_HD_R_JTTY && c.pskr_more == SKIM_HD_R_JTTY && !c.upload_no_station &&
            parse(&c, "[bands]\n40m=7045500 cw,jtty\n", NULL) && (c.route[SKIM_HD_TO_PSKR] & SKIM_HD_R_JTTY) &&
            c.pskr_more == 0 && c.upload_no_station &&
            parse(&c, "[bands]\n40m=7045500 cw,jtty\n[feed]\ncall=OK1HRA\n[station]\nlocator=JO70\n[feed]\npskreporter=FT8\n", NULL) &&
            !(c.pskr_more & SKIM_HD_R_JTTY));
      check("the matrix keys win over the keys of before; none = nothing, blank = the default, any case",
            parse(&c, t1, NULL) && c.route[SKIM_HD_TO_TELNET] == (SKIM_HD_R_CW | SKIM_HD_R_RTTY | SKIM_HD_R_FT4) &&
            c.route[SKIM_HD_TO_RBN] == 0 && c.route[SKIM_HD_TO_PSKR] == SKIM_HD_R_JS8 &&
            c.route[SKIM_HD_TO_WSPRNET] == SKIM_HD_R_WSPR && c.route[SKIM_HD_TO_ARCHIVE] == SKIM_HD_R_CW &&
            c.feed_rtty && c.ft8_feed /* FT4 */ && !c.js8_feed && c.js8_upload);
      g_free(t1);
      check("PSK Reporter takes CW, RTTY and WSPR when asked (pskr_more, with a call and locator), "
            "its default FT8/FT4/JS8, OHF and JTTY",
            parse(&c, "[bands]\n20m=14045500\n[station]\nlocator=JO70\n[feed]\ncall=OK1ABC\npskreporter=CW,RTTY,WSPR,FT8\n", NULL) &&
            c.route[SKIM_HD_TO_PSKR] == (SKIM_HD_R_CW | SKIM_HD_R_RTTY | SKIM_HD_R_WSPR | SKIM_HD_R_FT8) &&
            c.pskr_more == (SKIM_HD_R_CW | SKIM_HD_R_RTTY | SKIM_HD_R_WSPR) &&
            parse(&c, "[bands]\n20m=14045500\n[feed]\npskreporter=CW\n", NULL) && c.pskr_more == 0 && c.upload_no_station &&
            parse(&c, "[bands]\n20m=14045500\n[station]\nlocator=JO70\n[feed]\ncall=OK1ABC\n", NULL) &&
            c.route[SKIM_HD_TO_PSKR] == (SKIM_HD_R_FT8 | SKIM_HD_R_FT4 | SKIM_HD_R_JS8 | SKIM_HD_R_OHF | SKIM_HD_R_JTTY) &&
            c.pskr_more == (SKIM_HD_R_OHF | SKIM_HD_R_JTTY));
      check("the matrix refuses a mode nobody knows and one a destination cannot take",
            !parse(&c, "[bands]\n20m=14045500\n[feed]\ntelnet=CW,PSK31\n", NULL) &&
            !parse(&c, "[bands]\n20m=14045500\n[feed]\nrbn=CW,JS8\n", NULL) &&
            !parse(&c, "[bands]\n20m=14045500\n[feed]\nwsprnet=CW\n", NULL));
      check("modes: a spot's mode to its bit and back",
            skim_hd_mode_bit("FT4") == SKIM_HD_R_FT4 && skim_hd_mode_bit("rtty") == SKIM_HD_R_RTTY &&
            skim_hd_mode_bit("PSK31") == 0);
      char *m = skim_hd_route_modes(SKIM_HD_R_CW | SKIM_HD_R_WSPR), *none = skim_hd_route_modes(0);
      check("… \"CW,WSPR\", none \"\"", strcmp(m, "CW,WSPR") == 0 && !*none);
      g_free(m);
      g_free(none);
      skim_hd_config_clear(&c);
    }
    check("[cpu]: left as it is by default; turbo off/on, max_mhz read; refused: maybe, 100 MHz, 20000 MHz",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && c.cpu_turbo == -1 && c.cpu_max_mhz == -1 &&
          parse(&c, "[bands]\n20m=14045500\n[cpu]\nturbo=off\nmax_mhz=1800\n", NULL) && c.cpu_turbo == 0 &&
          c.cpu_max_mhz == 1800 &&
          parse(&c, "[bands]\n20m=14045500\n[cpu]\nturbo=On\nmax_mhz=0\n", NULL) && c.cpu_turbo == 1 && c.cpu_max_mhz == 0 &&
          parse(&c, "[bands]\n20m=14045500\n[cpu]\nturbo=\nmax_mhz=\n", NULL) && c.cpu_turbo == -1 && c.cpu_max_mhz == -1 &&
          !parse(&c, "[bands]\n20m=14045500\n[cpu]\nturbo=maybe\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[cpu]\nmax_mhz=100\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[cpu]\nmax_mhz=20000\n", NULL));
    check("[voacap]: on by default (100 W, 0 dBi, residential, 3°, 24 dB, NOAA's SSN); names and numbers read; refused: loud, 99 dBW, ssn 400",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && c.voacap && c.voacap_power_w == 100 && c.voacap_gain_dbi == 0 &&
          c.voacap_noise == 145 && c.voacap_min_angle == 3 && c.voacap_req_snr == 24 && c.voacap_ssn < 0 &&
          parse(&c, "[bands]\n20m=14045500\n[voacap]\nenabled=false\npower_w=1000\ngain_dbi=7\nnoise=Quiet\nmin_angle=1.5\n"
                    "req_snr=13\nssn=80.9\n", NULL) && !c.voacap && c.voacap_power_w == 1000 && c.voacap_gain_dbi == 7 &&
          c.voacap_noise == 153 && c.voacap_min_angle == 1.5 && c.voacap_req_snr == 13 && c.voacap_ssn == 80.9 &&
          parse(&c, "[bands]\n20m=14045500\n[voacap]\nnoise=-148\n", NULL) && c.voacap_noise == 148 &&
          parse(&c, "[bands]\n20m=14045500\n[voacap]\nnoise=\nssn=\n", NULL) && c.voacap_noise == 145 && c.voacap_ssn < 0 &&
          !parse(&c, "[bands]\n20m=14045500\n[voacap]\nnoise=loud\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[voacap]\nnoise=99\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[voacap]\nssn=400\n", NULL));
    check("[ft8] bands: none = all (NULL); \"40m, 20m\" read; a band not received refused",
          parse(&c, "[bands]\n20m=14045500\n40m=7045500\n", NULL) && !c.ft8_bands &&
          parse(&c, "[bands]\n20m=14045500\n40m=7045500\n[ft8]\nbands=40m, 20m\n", NULL) &&
          c.ft8_bands && g_strv_length(c.ft8_bands) == 2 && strcmp(c.ft8_bands[0], "40m") == 0 &&
          strcmp(c.ft8_bands[1], "20m") == 0 &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\nbands=40m\n", NULL));
    skim_hd_config_clear(&c);
    check("[ft8] the narrowest window, 1000-2000 Hz, one thread",
          parse(&c, "[bands]\n20m=14045500\n[ft8]\nlo_hz=1000\nhi_hz=2000\nthreads=1\n", NULL) &&
          c.ft8_lo_hz == 1000 && c.ft8_hi_hz == 2000 && c.ft8_threads == 1);
    check("[ft8] refused: depth 4, lo 100 (no room before the dial), lo 1100, hi 1900, hi 5000, "
          "-1 or 65 threads",
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\ndepth=4\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\nlo_hz=100\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\nlo_hz=1100\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\nhi_hz=1900\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\nhi_hz=5000\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\nthreads=-1\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[ft8]\nthreads=65\n", NULL));
    skim_hd_config_clear(&c);
    check("[js8] default: off; all four submodes, to the feed, 200-3500 Hz, a thread a CPU, kept "
          "running, clean from 0.80, no upload",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && !c.js8 && c.js8_submodes == 0xf &&
          c.js8_feed && c.js8_lo_hz == 200 && c.js8_hi_hz == 3500 && c.js8_threads == (guint)MAX(1, g_get_num_processors()) &&
          c.js8_serve && fabs(c.js8_clean - 0.80) < 1e-9 && !c.js8_upload && !c.js8_bands);
    check("[js8] blank values are the defaults (the web form's empty fields)",
          parse(&c, "[bands]\n20m=14045500\n[js8]\nenabled=true\nsubmodes=\nlo_hz=\nhi_hz=\n"
                    "threads=\nclean=\n", NULL) &&
          c.js8 && c.js8_submodes == 0xf && c.js8_lo_hz == 200 && c.js8_threads == (guint)MAX(1, g_get_num_processors()) &&
          fabs(c.js8_clean - 0.80) < 1e-9);
    check("[js8] read: normal + slow, page only, 300-3000 Hz, 4 threads, once a period, clean 0.9",
          parse(&c, "[bands]\n20m=14045500\n40m=7045500\n[js8]\nenabled=true\nsubmodes=Normal, slow\n"
                    "feed=false\nlo_hz=300\nhi_hz=3000\nthreads=4\nserve=false\nclean=0.9\n"
                    "bands=40m\n", NULL) &&
          c.js8 && c.js8_submodes == 0x9 && !c.js8_feed && c.js8_lo_hz == 300 && c.js8_hi_hz == 3000 &&
          c.js8_threads == 4 && !c.js8_serve && fabs(c.js8_clean - 0.9) < 1e-9 && c.js8_bands &&
          g_strv_length(c.js8_bands) == 1 && strcmp(c.js8_bands[0], "40m") == 0);
    skim_hd_config_clear(&c);
    check("[js8] refused: ultra, no submode, clean 0.4, lo 100, 9 threads, a band not received; "
          "an upload without a call: off, not refused",
          !parse(&c, "[bands]\n20m=14045500\n[js8]\nsubmodes=normal,ultra\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[js8]\nsubmodes=,\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[js8]\nclean=0.4\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[js8]\nlo_hz=100\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[js8]\nthreads=65\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[js8]\nbands=40m\n", NULL) &&
          parse(&c, "[bands]\n20m=14045500\n[station]\nlocator=JO70\n[js8]\nenabled=true\nupload=true\n", NULL) &&
          !c.js8_upload && c.upload_no_station);
    check("[js8] upload: under [feed] call and [station] locator only",
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=ok1hra\n[station]\nlocator=jo70\n"
                    "[js8]\nenabled=true\nupload=true\n", NULL) && c.js8_upload &&
          parse(&c, "[bands]\n20m=14045500\n[ft8]\ncall=ok1hra\nlocator=jo70\n"
                    "[js8]\nenabled=true\nupload=true\n", NULL) && !c.js8_upload);
    skim_hd_config_clear(&c);
    /* the band × mode matrix (Dan, 2026-11-27) */
    check("matrix: the old way — [ft8] enabled + bands, [js8] enabled, [wspr] enabled give each band its modes",
          parse(&c, "[bands]\n20m=14045500 cw\n40m=7045500 cw,rtty\n[ft8]\nenabled=true\nft4=false\n"
                    "bands=40m\n[js8]\nenabled=true\n[wspr]\nenabled=true\n", NULL) && !c.digi_matrix &&
          !c.band[0].ft8 && c.band[1].ft8 && !c.band[1].ft4 && c.band[0].js8 && c.band[1].js8 &&
          c.band[0].wspr && c.band[1].wspr && c.ft8 && c.ft8_ft8 && !c.ft8_ft4 && c.js8 && c.wspr);
    skim_hd_config_clear(&c);
    check("matrix: a band line naming ft8 decides — [ft8] enabled/bands, [js8], [wspr] enabled left",
          parse(&c, "[bands]\n20m=14045500 cw,ft4,wspr\n40m=7045500 rtty,ft8,js8\n[ft8]\nenabled=false\n"
                    "bands=20m\n[js8]\nenabled=false\n", NULL) && c.digi_matrix &&
          c.band[0].cw && !c.band[0].rtty && !c.band[0].ft8 && c.band[0].ft4 && c.band[0].wspr && !c.band[0].js8 &&
          !c.band[1].cw && c.band[1].rtty && c.band[1].ft8 && c.band[1].js8 && !c.band[1].wspr &&
          c.ft8 && c.ft8_ft8 && c.ft8_ft4 && c.js8 && c.wspr);
    skim_hd_config_clear(&c);
    check("matrix: none = received, nothing decoded; no digital mode anywhere = all off",
          parse(&c, "[bands]\n20m=14045500 none\n40m=7045500 cw\n[ft8]\nenabled=true\n", NULL) &&
          c.digi_matrix && !c.band[0].cw && !c.band[0].rtty && !skim_hd_band_mode_bits(&c.band[0]) &&
          c.band[1].cw && !c.ft8 && !c.js8 && !c.wspr);
    skim_hd_config_clear(&c);
    check("matrix: a band with no mode at all is CW, as before",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && c.band[0].cw && !c.digi_matrix);
    skim_hd_config_clear(&c);
    {
      char *m = NULL;
      parse(&c, "[bands]\n20m=14045500 cw:v3,rtty,ft8,js8,off\n40m=7045500\n", NULL);
      m = skim_hd_band_modes(&c.listed[0], c.engine);
      check("matrix: the line written back (cw:v3,rtty,ft8,js8,off)", g_strcmp0(m, "cw:v3,rtty,ft8,js8,off") == 0);
      g_free(m);
      skim_hd_config_clear(&c);
      parse(&c, "[bands]\n20m=14045500 none\n40m=7045500\n", NULL);
      m = skim_hd_band_modes(&c.listed[0], c.engine);
      check("matrix: … and none", g_strcmp0(m, "none") == 0);
      g_free(m);
      skim_hd_config_clear(&c);
    }
    check("schedule: a band's and a mode's, read; utc= is the band's",
          parse(&c, "[bands]\n20m=14045500 cw,rtty utc=0600-1800\n40m=7045500 cw,rtty\n[station]\nlocator=JN79\n"
                    "[schedule]\n40m=2000-0600\n40m.rtty=sunset-60..sunrise+60, 1200-1300\n", NULL) &&
          c.any_sched && c.band[0].sched[SKIM_HD_SCHED_BAND].n == 1 &&
          c.band[1].sched[SKIM_HD_SCHED_BAND].n == 1 && c.band[1].sched[SKIM_HD_M_RTTY].n == 2 &&
          c.sun_known && c.sun_lat == 49.5 && c.sun_lon == 15.0);
    check("schedule: 40m at 21:00 with sunset 23:00 — RTTY off (its night starts 22:00), CW and the band on",
          skim_hd_band_sched_off(&c.band[1], 21 * 60, 390, 1380) == (1u << SKIM_HD_M_RTTY));
    check("schedule: 40m at 22:00 — the band on, RTTY on (night)",
          skim_hd_band_sched_off(&c.band[1], 22 * 60, 390, 900) == 0);
    check("schedule: 40m at 12:30 — the band off (2000-0600) though RTTY is on",
          skim_hd_band_sched_off(&c.band[1], 750, 390, 900) & 1u);
    skim_hd_config_clear(&c);
    check("schedule: every mode a band decodes off = the band off",
          parse(&c, "[bands]\n20m=14045500 cw,rtty\n[schedule]\n20m.cw=0800-1000\n20m.rtty=0800-1000\n", NULL) &&
          skim_hd_band_sched_off(&c.band[0], 720, 0, 0) == (1u | (1u << SKIM_HD_M_CW) | (1u << SKIM_HD_M_RTTY)) &&
          skim_hd_band_sched_off(&c.band[0], 540, 0, 0) == 0);
    skim_hd_config_clear(&c);
    check("schedule: a mode the band does not decode is never off",
          parse(&c, "[bands]\n20m=14045500 cw\n[schedule]\n20m.rtty=0800-1000\n", NULL) &&
          skim_hd_band_sched_off(&c.band[0], 720, 0, 0) == 0);
    skim_hd_config_clear(&c);
    check("schedule: refused — the sun without a locator, no such band, no such mode, a bad window",
          !parse(&c, "[bands]\n20m=14045500\n[schedule]\n20m=night\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[schedule]\n30m=0800-1000\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[schedule]\n20m.psk=0800-1000\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[schedule]\n20m=0800\n", NULL));
    /* [rotation]: sets of bands that take turns, each counted by itself */
    {
      static const char NINE[] =
          "[radio]\nhost=a\n[rp]\nstream=skrs\nboard=125-14\n[station]\nlocator=JN79\n[bands]\n"
          "160m=1845500 cw\n80m=3545500 cw,rtty in=12\n40m=7045500 cw\n30m=10120000 cw\n20m=14045500 cw\n"
          "17m=18090000 cw\n15m=21045500 cw\n12m=24910000 cw\n10m=28045500 cw\n6m=50045500 cw,off\n";
      char *tx = g_strconcat(NINE, "[rotation]\nday=sunrise-30 40m,30m,20m,17m,15m,12m,10m\n"
                                   "night=17:00 160m 80m, 40m 30m 6m\ncontest=0000 weekend 80m,40m,20m,15m,10m\n", NULL);
      GError *e = NULL;
      gboolean ok = parse(&c, NINE, &e);
      check("rotation: nine bands, one on both antennas, without it — refused on 8 slots",
            !ok && e && strstr(e->message, "8 slots") && !strstr(e->message, "rotation"));
      if (ok) { skim_hd_config_clear(&c); }
      g_clear_error(&e);
      ok = parse(&c, tx, &e);
      if (!ok) { printf("       (%s)\n", e ? e->message : "?"); }
      check("rotation: … in three sets they fit: 7 slots the fullest, all nine bands known",
            ok && c.rot_on && c.nrot == 3 && c.nb == 9 && c.nslots == 7);
      check("rotation: each set's bands (the one off is in none)",
            ok && c.rot[0].bands == 0x1fc && c.rot[1].bands == 0xf && c.rot[2].bands == 0x156 &&
            (c.rot[1].listed & (1u << 9)) && c.rot[2].weekend && !c.rot[0].weekend);
      if (ok) {
        /* 2027-01-01 is a Friday; JN79's sun then: up 07:00, down 15:07 UTC */
        const gint64 fri = 1798761600;
        int nx = -1;
        check("rotation: Friday 03:00 night, 12:00 day, 18:00 night; Saturday 12:00 contest; Monday 00:00 night",
              skim_hd_config_rot_at(&c, fri + 3 * 3600) == 1 && skim_hd_config_rot_at(&c, fri + 12 * 3600) == 0 &&
              skim_hd_config_rot_at(&c, fri + 18 * 3600) == 1 && skim_hd_config_rot_at(&c, fri + 36 * 3600) == 2 &&
              skim_hd_config_rot_at(&c, fri + 72 * 3600) == 1);
        check("rotation: … the next after Friday noon: night at 17:00; after 18:00: contest at midnight",
              skim_hd_config_rot_next(&c, fri + 12 * 3600, &nx) == fri + 17 * 3600 && nx == 1 &&
              skim_hd_config_rot_next(&c, fri + 18 * 3600, &nx) == fri + 86400 && nx == 2);
        skim_hd_config_clear(&c);
      }
      g_clear_error(&e);
      char *off = g_strconcat(tx, "enabled=false\n", NULL);
      ok = parse(&c, off, &e);
      check("rotation: enabled=false = all the bands at once: refused again", !ok && e && strstr(e->message, "8 slots"));
      if (ok) { skim_hd_config_clear(&c); }
      g_clear_error(&e);
      g_free(off);
      char *all = g_strconcat(NINE, "[rotation]\nday=0600 40m,20m,17m,15m,12m,10m\nnight=1800 160m,40m\n", NULL);
      ok = parse(&c, all, &e);
      check("rotation: a band no set names is on in each: 80m (two slots) and 30m with the day's six — refused, the set named",
            !ok && e && strstr(e->message, "set day") && strstr(e->message, "8 slots"));
      if (ok) { skim_hd_config_clear(&c); }
      g_clear_error(&e);
      g_free(all);
#define ROT(x) "[radio]\nhost=a\n[bands]\n20m=14045500\n40m=7045500\n80m=3545500 cw,off\n[rotation]\n" x
      static const char *const BAD[][2] = {
        { ROT("day=sunrise 20m\nnight=1800 40m\n"), "locator" },
        { ROT("day=0600 20m,15m\nnight=1800 40m\n"), "\"15m\" is no band" },
        { ROT("day=20m\nnight=1800 40m\n"), "start first" },
        { ROT("day=0600 20m\nnight=0600 40m\n"), "same time" },
        { ROT("day=0600 20m,40m\nnight=1800 80m,\n"), "no band is received" },
        { ROT("day=0600 weekend 20m\nnight=1800 weekend 40m\n"), "Monday to Friday" },
        { ROT("my day=0600 20m\n"), "letters, digits" },
        { ROT("a=0100 20m\nb=0200 20m\nc=0300 20m\nd=0400 20m\ne=0500 20m\nf=0600 20m\ng=0700 20m\nh=0800 20m\ni=0900 20m\n"), "8 sets" },
      };
      for (guint i = 0; i < G_N_ELEMENTS(BAD); i++) {
        ok = parse(&c, BAD[i][0], &e);
        char *w = g_strdup_printf("rotation: refused — %s", BAD[i][1]);
        check(w, !ok && e && strstr(e->message, BAD[i][1]));
        if (!ok && e && !strstr(e->message, BAD[i][1])) { printf("       (%s)\n", e->message); }
        g_free(w);
        if (ok) { skim_hd_config_clear(&c); }
        g_clear_error(&e);
      }
      /* P1: eight receivers an IP, in each set */
      GString *p1 = g_string_new("[radio]\nhost=a\n[bands]\n");
      for (guint i = 0; i < 12; i++) { g_string_append_printf(p1, "b%u=%u cw\n", i, 2000000 + i * 1000000); }
      ok = parse(&c, p1->str, &e);
      check("rotation: twelve bands on one IP refused …", !ok && e && strstr(e->message, "8 receivers an IP"));
      if (ok) { skim_hd_config_clear(&c); }
      g_clear_error(&e);
      g_string_append(p1, "[rotation]\nx=0000 b0,b1,b2,b3,b4,b5\ny=1200 b6,b7,b8,b9\n");
      ok = parse(&c, p1->str, &e);
      check("rotation: … in two sets (b10 and b11 in both) they pass: 8 receivers the fullest",
            ok && c.nb == 12 && c.nb_ip[0] == 8 && c.rot[0].bands == 0xc3f && c.rot[1].bands == 0xfc0);
      if (ok) { skim_hd_config_clear(&c); }
      g_clear_error(&e);
      g_string_free(p1, TRUE);

      /* the page's form: the whole group, its switch by itself */
      GHashTable *f = g_hash_table_new(g_str_hash, g_str_equal);
      g_hash_table_insert(f, (gpointer)"rotation", (gpointer)"d=0700 40m,20m\nn=1900 160m,80m,40m");
      char *nt = skim_hd_config_apply_form(tx, strlen(tx), f, &e);
      check("rotation: the form writes its sets, the old ones gone",
            nt && strstr(nt, "d=0700 40m,20m") && !strstr(nt, "contest="));
      g_free(nt);
      g_hash_table_insert(f, (gpointer)"rotation.enabled", (gpointer)"false");
      nt = skim_hd_config_apply_form(tx, strlen(tx), f, &e);
      check("rotation: … and its switch", nt && strstr(nt, "enabled=false") && strstr(nt, "n=1900 160m,80m,40m"));
      g_free(nt);
      g_hash_table_destroy(f);
      g_clear_error(&e);

      /* a worker: the sets with its bands alone */
      static const char HUBR[] =
          "[radio]\nhost=a\n[hub]\nname=c\n[station]\nlocator=JN79\n[bands]\n40m=7045500 cw\n20m=14045500 cw @pc2\n"
          "10m=28045500 cw @pc2\n[rotation]\nday=sunrise+15 20m,10m\nnight=sunset 40m\nwe=0100 weekend 40m,20m\n";
      char *fr = skim_hd_config_worker_fragment_mask(HUBR, strlen(HUBR), "pc2", 0, TRUE, NULL);
      check("rotation: a worker's fragment — the sets with its bands, an empty one stays",
            fr && strstr(fr, "[rotation]\nenabled=true\nday=sunrise+15 20m,10m\nnight=sunset\nwe=0100 weekend 20m\n") &&
            !strstr(fr, "40m"));
      ok = fr && parse(&c, fr, &e);
      check("rotation: … the hub reads it back (its bands' rates)", ok && c.nb == 2 && c.rot[1].bands == 0);
      if (ok) { skim_hd_config_clear(&c); }
      g_clear_error(&e);
      static const char WKR[] = "[radio]\ntype=hub\nhost=c\n[hub]\nname=pc2\n[rotation]\nold=0300 20m\n";
      char *mg = fr ? skim_hd_config_worker_merge(WKR, strlen(WKR), fr, strlen(fr), &e) : NULL;
      ok = mg && parse(&c, mg, &e);
      if (!ok) { printf("       (%s)\n", e ? e->message : "?"); }
      check("rotation: … it parses there, and rests by night",
            ok && c.rot_on && c.nrot == 3 && c.rot[0].bands == 3 && c.rot[1].bands == 0 && c.rot[2].bands == 1);
      if (ok) { skim_hd_config_clear(&c); }
      g_clear_error(&e);
      g_free(mg);
      g_free(fr);
      g_free(tx);
    }
    check("[rtty_palette] defaults: on a spot, 400 Hz, autotune, AFC 60/60, squelch off, clean, sound",
          parse(&c, "[bands]\n20m=14045500\n[rtty_palette]\nbandwidth=\n", NULL) &&
          c.rtty_palette.open_on_spot && c.rtty_palette.bandwidth == 400 && c.rtty_palette.autotune &&
          c.rtty_palette.afc && c.rtty_palette.afc_max_hz == 60 && c.rtty_palette.afc_rate == 60 &&
          !c.rtty_palette.reverse && c.rtty_palette.usos && c.rtty_palette.squelch_db == 0 &&
          c.rtty_palette.second_decoder && c.rtty_palette.clean && c.rtty_palette.sound);
    {
      char *j = skim_hd_config_rtty_palette_json(&c);
      check("[rtty_palette] as JSON for the page",
            strcmp(j, "{\"open_on_spot\":true,\"bandwidth\":400,\"autotune\":true,\"afc\":true,"
                      "\"afc_max_hz\":60,\"afc_rate\":60,\"reverse\":false,\"usos\":true,"
                      "\"squelch_db\":0,\"second_decoder\":true,\"clean\":true,\"sound\":true}") == 0);
      g_free(j);
    }
    skim_hd_config_clear(&c);
    check("[rtty_palette] set: 300 Hz, AFC 120 Hz at 20, squelch 3, reverse, not clean, silent",
          parse(&c, "[bands]\n20m=14045500\n[rtty_palette]\nopen_on_spot=false\nbandwidth=300\n"
                    "afc_max_hz=120\nafc_rate=20\nsquelch_db=3\nreverse=true\nclean=false\nsound=false\n",
                NULL) &&
          !c.rtty_palette.open_on_spot && c.rtty_palette.bandwidth == 300 &&
          c.rtty_palette.afc_max_hz == 120 && c.rtty_palette.afc_rate == 20 &&
          c.rtty_palette.squelch_db == 3 && c.rtty_palette.reverse && !c.rtty_palette.clean &&
          !c.rtty_palette.sound);
    skim_hd_config_clear(&c);
    check("[rtty_palette] refused: 200 Hz, AFC 200 Hz, squelch 11, sound=maybe",
          !parse(&c, "[bands]\n20m=14045500\n[rtty_palette]\nbandwidth=200\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[rtty_palette]\nafc_max_hz=200\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[rtty_palette]\nsquelch_db=11\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[rtty_palette]\nsound=maybe\n", NULL));
    check("[feed] address: none by default, empty = none",
          parse(&c, "[bands]\n20m=14045500\n[feed]\naddress=\n", NULL) && !c.feed_address);
    skim_hd_config_clear(&c);
    check("[feed] address host:port kept, a telnet:// URL too",
          parse(&c, "[bands]\n20m=14045500\n[feed]\naddress= skimmer.example.net:7300 \n", NULL) &&
          strcmp(c.feed_address, "skimmer.example.net:7300") == 0);
    skim_hd_config_clear(&c);
    check("… telnet://203.0.113.5:7300",
          parse(&c, "[bands]\n20m=14045500\n[feed]\naddress=telnet://203.0.113.5:7300\n", NULL) &&
          strcmp(c.feed_address, "telnet://203.0.113.5:7300") == 0);
    skim_hd_config_clear(&c);
    check("[feed] address refused: a space, a quote, javascript:",
          !parse(&c, "[bands]\n20m=14045500\n[feed]\naddress=a b:7300\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[feed]\naddress=x\"y\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[feed]\naddress=javascript://x\n", NULL));
    check("[peers] two feeds, one with its port",
          parse(&c, "[bands]\n20m=14045500\n[peers]\nhosts=192.168.1.30, pc2:7302\n", NULL) &&
          g_strv_length(c.peers) == 2 && strcmp(c.peers[1], "pc2:7302") == 0);
    skim_hd_config_clear(&c);
    check("[station] locator jn18eu → JN18EU",
          parse(&c, "[bands]\n20m=14045500\n[station]\nlocator=jn18eu\n", NULL) &&
          strcmp(c.locator, "JN18EU") == 0);
    skim_hd_config_clear(&c);
    check("[station] locator refused when it is none (JO6)",
          !parse(&c, "[bands]\n20m=14045500\n[station]\nlocator=JO6\n", NULL));
    check("[rbn] on, port 7551, held 99 s",
          parse(&c, "[bands]\n20m=14045500\n[rbn]\nenabled=true\nport=7551\ndelay_s=99\n", NULL) &&
          c.rbn_on && c.rbn_port == 7551 && c.rbn_delay_s == 99);
    check("[rbn] no name, no QTH: NULL (the banner takes the call, an empty QTH)",
          !c.rbn_name && !c.rbn_qth);
    skim_hd_config_clear(&c);
    check("[rbn] name and qth for CW Skimmer Server's banner, trimmed; blank = none",
          parse(&c, "[bands]\n20m=14045500\n[rbn]\nname= Jan Novak \nqth=Praha 4 - Cholupice\n", NULL) &&
          g_strcmp0(c.rbn_name, "Jan Novak") == 0 && g_strcmp0(c.rbn_qth, "Praha 4 - Cholupice") == 0);
    skim_hd_config_clear(&c);
    check("[rbn] name blank = none",
          parse(&c, "[bands]\n20m=14045500\n[rbn]\nname=\nqth=  \n", NULL) && !c.rbn_name && !c.rbn_qth);
    check("[rbn] level: none = the extractor in use (NULL)", !c.rbn_level);
    check("[update] follow_hub: on unless the file says off (a worker installs its hub's version)", c.update_follow);
    skim_hd_config_clear(&c);
    check("[rbn] level: a word of one's own, trimmed (Normal, strict-0.1)",
          parse(&c, "[bands]\n20m=14045500\n[rbn]\nlevel= Normal \n", NULL) && g_strcmp0(c.rbn_level, "Normal") == 0);
    skim_hd_config_clear(&c);
    check("… strict-0.1",
          parse(&c, "[bands]\n20m=14045500\n[rbn]\nlevel=strict-0.1\n", NULL) && g_strcmp0(c.rbn_level, "strict-0.1") == 0);
    skim_hd_config_clear(&c);
    check("[rbn] level blank = the extractor in use",
          parse(&c, "[bands]\n20m=14045500\n[rbn]\nlevel=  \n", NULL) && !c.rbn_level);
    skim_hd_config_clear(&c);
    check("[rbn] level refused: two words (the Aggregator takes one)",
          !parse(&c, "[bands]\n20m=14045500\n[rbn]\nlevel=very strict\n", NULL));
    check("[rbn] FT8/FT4 to the Aggregator's FT# tab: UDP 2237 to the address it connected from by default",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && c.rbn_ft_port == 2237 && !c.rbn_ft_host);
    check("[rbn] ft_port, ft_host read (an address, a name, IPv6); blank host = the Aggregator's; 0 = none",
          parse(&c, "[bands]\n20m=14045500\n[rbn]\nft_port=2244\nft_host= 192.168.1.5 \n", NULL) &&
          c.rbn_ft_port == 2244 && g_strcmp0(c.rbn_ft_host, "192.168.1.5") == 0 &&
          parse(&c, "[bands]\n20m=14045500\n[rbn]\nft_host=agg-pc.local\n", NULL) &&
          g_strcmp0(c.rbn_ft_host, "agg-pc.local") == 0 &&
          parse(&c, "[bands]\n20m=14045500\n[rbn]\nft_host=fd00::5\n", NULL) && g_strcmp0(c.rbn_ft_host, "fd00::5") == 0 &&
          parse(&c, "[bands]\n20m=14045500\n[rbn]\nft_port=0\nft_host=\n", NULL) && c.rbn_ft_port == 0 &&
          !c.rbn_ft_host);
    check("[feed] rbn takes FT8 and FT4 (2026-12-20), not JS8, WSPR, JTTY or OHF",
          parse(&c, "[bands]\n20m=14045500\n[feed]\nrbn=FT8,ft4\n", NULL) &&
          c.route[SKIM_HD_TO_RBN] == (SKIM_HD_R_FT8 | SKIM_HD_R_FT4) &&
          !parse(&c, "[bands]\n20m=14045500\n[feed]\nrbn=CW,JS8\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[feed]\nrbn=OHF\n", NULL));
    check("[rbn] level refused: a slash, 25 characters",
          !parse(&c, "[bands]\n20m=14045500\n[rbn]\nlevel=a/b\n", NULL) &&
          !parse(&c, "[bands]\n20m=14045500\n[rbn]\nlevel=abcdefghijklmnopqrstuvwxy\n", NULL));
    skim_hd_config_clear(&c);
    check("[update] follow_hub=false",
          parse(&c, "[bands]\n20m=14045500\n[update]\nfollow_hub=false\n", NULL) && !c.update_follow);
    skim_hd_config_clear(&c);
    check("type=mock is the synthetic source",
          parse(&c, "[radio]\ntype=mock\n[bands]\n20m=14045500\n", NULL) &&
          c.source == SKIM_HD_SOURCE_MOCK);
    skim_hd_config_clear(&c);
  }

  printf("== the spot archive\n");
  {
    SkimHdConfig c;
    check("none: off", parse(&c, "[bands]\n20m=14045500\n[archive]\ndir=\n", NULL) && !c.archive_dir);
    skim_hd_config_clear(&c);
    char *home = g_build_filename(g_get_home_dir(), "spots", NULL);
    check("~/spots: in the home", parse(&c, "[bands]\n20m=14045500\n[archive]\ndir=~/spots\n", NULL) &&
          c.archive_dir && strcmp(c.archive_dir, home) == 0);
    skim_hd_config_clear(&c);
    g_free(home);
    check("a relative path: next to the config file",
          parse(&c, "[bands]\n20m=14045500\n[archive]\ndir=spots/../log\n", NULL) &&
          c.archive_dir && strcmp(c.archive_dir, "/etc/skim/log") == 0);
    skim_hd_config_clear(&c);
    check("an absolute path as it is",
          parse(&c, "[bands]\n20m=14045500\n[archive]\ndir=/srv/spots/\n", NULL) &&
          c.archive_dir && strcmp(c.archive_dir, "/srv/spots") == 0);
    skim_hd_config_clear(&c);
  }

  printf("== the callsign filter\n");
  {
    SkimHdConfig c;
    check("none: every call passes",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && !c.filter_call &&
          skim_hd_config_call_pass(&c, "RA3AA"));
    skim_hd_config_clear(&c);
    check("plain text: part of a call, any case",
          parse(&c, "[bands]\n20m=14045500\n[filter]\ncall=ok1\n", NULL) &&
          skim_hd_config_call_pass(&c, "OK1HRA") && !skim_hd_config_call_pass(&c, "DL1ABC"));
    skim_hd_config_clear(&c);
    /* IP-rotator's default DX filter: every call but the Russian and Belarusian ones */
    const gboolean ok = parse(&c, "[bands]\n20m=14045500\n[filter]\nregex=true\n"
                              "call=^(?!^(?:R[A-Z]?|U[A-I0]|E[UVW])[0-9]{1,3}[A-Z]{1,4}(?:/[A-Z0-9]+)?$).+\n",
                              NULL);
    gboolean pass = ok, drop = ok;
    for (const char *const *k = (const char *const[]){ "OK1HRA", "DL1ABC", "UR5A", "K1AR", "ok1hra", NULL }; ok && *k; k++) {
      pass = pass && skim_hd_config_call_pass(&c, *k);
    }
    for (const char *const *k = (const char *const[]){ "RA3AA", "R7AB", "UA9XYZ", "UI8A", "EW1AB", "EU7A", "RK3A/P", NULL }; ok && *k; k++) {
      drop = drop && !skim_hd_config_call_pass(&c, *k);
    }
    check("IP-rotator's default regex parses (lookahead, backslash-free, raw value)", ok);
    check("… it passes OK1HRA DL1ABC UR5A K1AR (any case)", pass);
    check("… it drops RA3AA R7AB UA9XYZ UI8A EW1AB EU7A RK3A/P", drop);
    skim_hd_config_clear(&c);
    check("a backslash stays in the expression (\\d)",
          parse(&c, "[bands]\n20m=14045500\n[filter]\nregex=true\ncall=^OK\\d\n", NULL) &&
          skim_hd_config_call_pass(&c, "OK1HRA") && !skim_hd_config_call_pass(&c, "OKAB"));
    skim_hd_config_clear(&c);
    /* the own call's filter: [feed] call and the calls within mycall_diff edits */
    check("changes place by place: OK1HRA–OK1HRB 1, –OK1HR (cut) 1, –OK1H 2, –OK2HRB 2, –OK1BR 2, "
          "–OK1RA 3, backwards ARH1KO 6, –DL1ABC 5",
          skim_hd_call_distance("OK1HRA", "OK1HRB") == 1 && skim_hd_call_distance("OK1HRA", "ok1hr") == 1 &&
          skim_hd_call_distance("OK1HRA", "OK1H") == 2 && skim_hd_call_distance("OK1HRA", "OK2HRB") == 2 &&
          skim_hd_call_distance("OK1HRA", "OK1BR") == 2 && skim_hd_call_distance("OK1HRA", "OK1RA") == 3 &&
          skim_hd_call_distance("OK1HRA", "ARH1KO") == 6 && skim_hd_call_distance("OK1HRA", "DL1ABC") == 5);
    check("mycall on: not in force without a [feed] call",
          parse(&c, "[bands]\n20m=14045500\n[filter]\nmycall=true\n", NULL) &&
          !skim_hd_config_filter_on(&c) && skim_hd_config_call_pass(&c, "OK1HRA"));
    skim_hd_config_clear(&c);
    check("mycall on, OK1HRA, default 2: drops OK1HRA OK1HRB OK1HR OK2HRB OK1HRA/P (and OK1RR, OK1BR: 2 off), passes OK2ABC DL1ABC ARH1KO OK1RA",
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=OK1HRA\n[filter]\nmycall=true\n", NULL) &&
          c.filter_mycall_diff == 2 && skim_hd_config_filter_on(&c) &&
          !skim_hd_config_call_pass(&c, "OK1HRA") && !skim_hd_config_call_pass(&c, "OK1HRB") &&
          !skim_hd_config_call_pass(&c, "OK1HR") && !skim_hd_config_call_pass(&c, "OK2HRB") &&
          !skim_hd_config_call_pass(&c, "OK1HRA/P") && !skim_hd_config_call_pass(&c, "OK1RR") &&
          !skim_hd_config_call_pass(&c, "OK1BR") && skim_hd_config_call_pass(&c, "OK2ABC") &&
          skim_hd_config_call_pass(&c, "ARH1KO") && skim_hd_config_call_pass(&c, "OK1RA") &&
          skim_hd_config_call_pass(&c, "DL1ABC"));
    skim_hd_config_clear(&c);
    /* with the known calls: a real neighbour passes, a bust and the own call do not */
    skim_hd_config_set_known(known_test);
    check("known calls: OK1BR, OK1RR, OK1BR/P pass; OK1HRB, OK1HR stay out; OK1HRA (known) itself too",
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=OK1HRA\n[filter]\nmycall=true\n", NULL) &&
          skim_hd_config_call_pass(&c, "OK1BR") && skim_hd_config_call_pass(&c, "OK1RR") &&
          skim_hd_config_call_pass(&c, "OK1BR/P") && !skim_hd_config_call_pass(&c, "OK1HRB") &&
          !skim_hd_config_call_pass(&c, "OK1HR") && !skim_hd_config_call_pass(&c, "OK1HRA") &&
          !skim_hd_config_call_pass(&c, "OK1HRA/P"));
    skim_hd_config_clear(&c);
    skim_hd_config_set_known(NULL);
    check("mycall_diff=0: only the call itself (and with a /suffix)",
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=OK1HRA\n[filter]\nmycall=true\nmycall_diff=0\n", NULL) &&
          !skim_hd_config_call_pass(&c, "OK1HRA") && !skim_hd_config_call_pass(&c, "OK1HRA/P") &&
          skim_hd_config_call_pass(&c, "OK1HRB"));
    skim_hd_config_clear(&c);
    check("mycall with a pattern: both apply",
          parse(&c, "[bands]\n20m=14045500\n[feed]\ncall=OK1HRA\n[filter]\ncall=OK\nmycall=true\n", NULL) &&
          !skim_hd_config_call_pass(&c, "OK1HRB") && skim_hd_config_call_pass(&c, "OK2ABC") &&
          !skim_hd_config_call_pass(&c, "DL1ABC"));
    skim_hd_config_clear(&c);
    GError *err = NULL;
    check("mycall_diff past 3 is refused",
          !parse(&c, "[bands]\n20m=14045500\n[filter]\nmycall_diff=5\n", &err) && err &&
          strstr(err->message, "mycall_diff"));
    g_clear_error(&err);
    check("a bad expression is refused with the reason",
          !parse(&c, "[bands]\n20m=14045500\n[filter]\nregex=true\ncall=(OK\n", &err) &&
          err && strstr(err->message, "not a regular expression"));
    g_clear_error(&err);
  }

  printf("== refused, with the reason\n");
  {
    static const struct { const char *what, *text, *says; } BAD[] = {
      { "no band", "[radio]\nrate=96000\n", "no [bands]" },
      { "a centre that is no number", "[bands]\n20m=fourteen\n", "20m" },
      { "a centre out of range", "[bands]\n20m=14045\n", "not a centre" },
      { "an unknown mode", "[bands]\n20m=14045500 psk\n", "\"psk\"" },
      { "an unknown CW engine", "[bands]\n20m=14045500 cw:v9\n", "\"cw:v9\"" },
      { "nine bands", "[bands]\na=1900000\nb=3600000\nc=7000000\nd=10100000\n"
        "e=14000000\nf=18100000\ng=21000000\nh=24900000\ni=28000000\n", "8 receivers" },
      { "a rate the radio has not", "[radio]\nrate=44100\n[bands]\n20m=14045500\n", "44100" },
      { "a bad host@ppm", "[radio]\nhost=192.168.1.21@x\n[bands]\n20m=14045500\n",
        "192.168.1.21@x" },
      { "auto with a ppm", "[radio]\nhost=auto@3\n[bands]\n20m=14045500\n", "auto@" },
      { "an unknown radio type", "[radio]\ntype=soapy\n[bands]\n20m=14045500\n", "soapy" },
      { "an unknown [decode] engine", "[decode]\nengine=v9\n[bands]\n20m=14045500\n", "v9" },
      { "[feed] rtty that is no boolean", "[bands]\n20m=14045500\n[feed]\nrtty=maybe\n",
        "rtty: true or false" },
      { "[decode] suppress_cw_on_rtty that is no boolean",
        "[bands]\n20m=14045500\n[decode]\nsuppress_cw_on_rtty=1x\n",
        "[decode] suppress_cw_on_rtty: true or false" },
      { "an RBN delay past 99 s", "[bands]\n20m=14045500\n[rbn]\ndelay_s=100\n", "0 to 99" },
      { "an RBN delay that is no number", "[bands]\n20m=14045500\n[rbn]\ndelay_s=5s\n",
        "delay_s" },
      { "an RBN name with a comma (the banner's \"NAME, CALL\")",
        "[bands]\n20m=14045500\n[rbn]\nname=Novak, Jan\n", "[rbn] name" },
      { "an RBN QTH with brackets (the banner's \"QTH (GRID)\")",
        "[bands]\n20m=14045500\n[rbn]\nqth=Praha (CZ)\n", "[rbn] qth" },
      { "an RBN QTH not in ASCII", "[bands]\n20m=14045500\n[rbn]\nqth=\xc5\x98\xc3\xad\xc4\x8d" "any\n",
        "English letters" },
      { "an RBN name over 40 characters",
        "[bands]\n20m=14045500\n[rbn]\nname=12345678901234567890123456789012345678901\n", "40 characters" },
      { "an RBN FT# port past 65535", "[bands]\n20m=14045500\n[rbn]\nft_port=70000\n", "[rbn] ft_port" },
      { "an RBN FT# host with a space", "[bands]\n20m=14045500\n[rbn]\nft_host=agg pc\n", "[rbn] ft_host" },
      { "an RBN FT# host with a port in it", "[bands]\n20m=14045500\n[rbn]\nft_host=10.0.0.5/2237\n",
        "[rbn] ft_host" },
      { "the RBN on the feed's port",
        "[bands]\n20m=14045500\n[feed]\nport=7300\n[rbn]\nenabled=true\nport=7300\n",
        "[feed] port too" },
      { "not an ini", "[bands\n20m=1\n", "test.ini" },
    };
    for (guint i = 0; i < G_N_ELEMENTS(BAD); i++) {
      SkimHdConfig c;
      GError *err = NULL;
      const gboolean ok = parse(&c, BAD[i].text, &err);
      char what[160];
      g_snprintf(what, sizeof(what), "%s (\"%s\")", BAD[i].what,
                 err ? err->message : "no error");
      check(what, !ok && err && strstr(err->message, BAD[i].says) &&
                  strstr(err->message, "test.ini") && c.nb == 0 && !c.hosts);
      g_clear_error(&err);
    }
  }

  printf("== the settings page: edit, save, back up, restore\n");
  {
    char *dir = skim_test_tmpdir("skim-edit-XXXXXX", NULL);
    char *path = g_build_filename(dir, "headless.ini", NULL);
    static const char INI[] =
        "# my skimmer\n[radio]\nhost=192.168.1.21\nrate=96000\n"
        "[bands]\n160m=1845500\n40m=7045500\n"
        "[feed]\ncall=OK1HRA\nport=7302\n# tuned live\nmin_score=0.90\ngate=g.ini\n"
        "[web]\nsettings_from=127.0.0.1\n";
    g_file_set_contents(path, INI, -1, NULL);
    GHashTable *f = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(f, "radio.host", "192.168.1.21@3.81, 192.168.1.71");
    g_hash_table_insert(f, "bands", "20m=14045500 cw,rtty\r\n\n40m = 7045500\n");
    g_hash_table_insert(f, "feed.port", "7300");
    GError *err = NULL;
    char *out = skim_hd_config_apply_form(INI, strlen(INI), f, &err);
    SkimHdConfig c;
    const gboolean ok = out && skim_hd_config_parse(&c, out, strlen(out), path, &err);
    check("the form applied parses", ok);
    if (!ok) { printf("       (%s)\n", err ? err->message : "?"); }
    check("hosts, port and the new band list (20m with RTTY, then 40m) taken",
          ok && g_strv_length(c.hosts) == 2 && c.feed_port == 7300 && c.nb == 2 &&
          strcmp(c.band[0].name, "20m") == 0 && c.band[0].rtty &&
          strcmp(c.band[1].name, "40m") == 0);
    check("what the form does not touch stays: call, policy, an old key, settings_from, comments",
          ok && strcmp(c.feed_call, "OK1HRA") == 0 && c.feed_min_score == 0.90 &&
          strstr(out, "gate=g.ini") && strcmp(c.settings_from[0], "127.0.0.1") == 0 &&
          strstr(out, "# my skimmer") && strstr(out, "# tuned live"));
    skim_hd_config_clear(&c);
    g_clear_error(&err);

    GHashTable *bad = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(bad, "web.settings_from", "0.0.0.0/0");
    char *no = skim_hd_config_apply_form(INI, strlen(INI), bad, &err);
    check("refused: a key the page may not change (web.settings_from)",
          !no && err && strstr(err->message, "web.settings_from"));
    g_clear_error(&err);
    g_hash_table_remove_all(bad);
    g_hash_table_insert(bad, "feed.call", "OK1HRA\nport=1");
    no = skim_hd_config_apply_form(INI, strlen(INI), bad, &err);
    check("refused: a value with a line break (no key smuggled in)", !no && err);
    g_clear_error(&err);
    g_hash_table_unref(bad);

    GHashTable *low = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(low, "feed.call", "ok1rak/p");
    g_hash_table_insert(low, "station.locator", "jo60wa");
    char *up = skim_hd_config_apply_form(INI, strlen(INI), low, &err);
    check("a call and a locator typed small go into the file in capitals",
          up && strstr(up, "call=OK1RAK/P") && strstr(up, "locator=JO60WA") && !strstr(up, "ok1rak"));
    g_free(up);
    g_hash_table_unref(low);
    {
      /* [link]: the origins as a browser writes them */
      static const struct { const char *in; gboolean path; const char *out; } O[] = {
        { "https://log.example.org", FALSE, "https://log.example.org" },
        { "HTTP://Shack.LAN:8080/", FALSE, "http://shack.lan:8080" },
        { "http://192.168.1.20:80", FALSE, "http://192.168.1.20" },
        { "https://log.example.org:443", FALSE, "https://log.example.org" },
        { "http://[::1]:8073", FALSE, "http://[::1]:8073" },
        { "http://app.example.net:8073/log/index.html?x=1", TRUE, "http://app.example.net:8073" },
        { "http://app.example.net/log", FALSE, NULL },          /* a path where an origin is asked */
        { "ftp://example.org", FALSE, NULL },
        { "log.example.org", FALSE, NULL },
        { "http://user@example.org", FALSE, NULL },
        { "http://exa mple.org", FALSE, NULL },
        { "http://ex\"ample.org", FALSE, NULL },
      };
      gboolean ook = TRUE;
      for (guint i = 0; i < G_N_ELEMENTS(O); i++) {
        char *o = skim_hd_config_origin(O[i].in, O[i].path);
        if (g_strcmp0(o, O[i].out) != 0) {
          printf("      origin \"%s\": %s, expected %s\n", O[i].in, o ? o : "(none)", O[i].out ? O[i].out : "(none)");
          ook = FALSE;
        }
        g_free(o);
      }
      check("[link]: an origin as a browser writes it (lower case, the scheme's own port left out); no path, no "
            "other scheme, no user", ook);
      GHashTable *lt = g_hash_table_new(g_str_hash, g_str_equal);
      g_hash_table_insert(lt, "link.origins", "https://log.example.org, HTTP://Shack.LAN:8080/ https://log.example.org");
      g_hash_table_insert(lt, "link.app", "http://app.example.net:8073/log/");
      char *t = skim_hd_config_apply_form(INI, strlen(INI), lt, &err);
      SkimHdConfig lc = { 0 };
      const gboolean lok = t && skim_hd_config_parse(&lc, t, strlen(t), path, NULL);
      check("[link] origins and app from the page: read back, each origin once",
            lok && lc.link_origins && g_strv_length(lc.link_origins) == 2 &&
            strcmp(lc.link_origins[0], "https://log.example.org") == 0 &&
            strcmp(lc.link_origins[1], "http://shack.lan:8080") == 0 &&
            g_strcmp0(lc.link_app, "http://app.example.net:8073/log/") == 0);
      if (lok) { skim_hd_config_clear(&lc); }
      g_free(t);
      g_hash_table_unref(lt);
      static const char *const BADL[] = { "[bands]\n40m=7045500\n[link]\norigins=https://a.example/x\n",
                                          "[bands]\n40m=7045500\n[link]\norigins=a.example\n",
                                          "[bands]\n40m=7045500\n[link]\napp=javascript:alert(1)\n" };
      gboolean refused = TRUE;
      for (guint i = 0; i < G_N_ELEMENTS(BADL); i++) {
        SkimHdConfig bc2 = { 0 };
        GError *le = NULL;
        if (skim_hd_config_parse(&bc2, BADL[i], strlen(BADL[i]), path, &le)) {
          refused = FALSE;
          skim_hd_config_clear(&bc2);
        }
        g_clear_error(&le);
      }
      check("[link]: an origin with a path, one without a scheme and an app that is no http(s) address refused", refused);
      SkimHdConfig sc = { 0 };
      static const char STAR[] = "[bands]\n40m=7045500\n[link]\norigins=*\n";
      const gboolean sok = skim_hd_config_parse(&sc, STAR, strlen(STAR), path, NULL);
      check("[link] origins = *: any page", sok && sc.link_origins && strcmp(sc.link_origins[0], "*") == 0 && !sc.link_origins[1]);
      if (sok) { skim_hd_config_clear(&sc); }
      /* [mqtt] (mqtt.h): values for the top bar — the broker, two topics, their words */
      {
        SkimHdConfig mq = { 0 };
        GError *me = NULL;
        static const char M0[] = "[bands]\n40m=7045500\n";
        gboolean mok = skim_hd_config_parse(&mq, M0, strlen(M0), path, &me);
        check("[mqtt]: off without a broker", mok && !mq.mqtt_on && !mq.mqtt_broker && !mq.mqtt_topic[0] &&
              !mq.mqtt_topic[1]);
        if (mok) { skim_hd_config_clear(&mq); }
        static const char M1[] = "[bands]\n40m=7045500\n[mqtt]\nbroker=mqtt://192.168.1.10:1884/\n"
                                 "topic=shack/+/temp\nprefix= Shack \nsuffix=°C\n"
                                 "topic2=attic/temp\nprefix2=Attic\nsuffix2= °C \n";
        mok = skim_hd_config_parse(&mq, M1, strlen(M1), path, &me);
        check("[mqtt]: on while a broker is named (no enabled=), mqtt:// and the slash dropped, the words trimmed, "
              "the second topic beside",
              mok && mq.mqtt_on && g_strcmp0(mq.mqtt_broker, "192.168.1.10:1884") == 0 &&
              g_strcmp0(mq.mqtt_topic[0], "shack/+/temp") == 0 && g_strcmp0(mq.mqtt_prefix[0], "Shack") == 0 &&
              g_strcmp0(mq.mqtt_suffix[0], "°C") == 0 && g_strcmp0(mq.mqtt_topic[1], "attic/temp") == 0 &&
              g_strcmp0(mq.mqtt_prefix[1], "Attic") == 0 && g_strcmp0(mq.mqtt_suffix[1], "°C") == 0);
        if (!mok) { printf("       (%s)\n", me->message); g_clear_error(&me); }
        if (mok) { skim_hd_config_clear(&mq); }
        static const char M2[] = "[bands]\n40m=7045500\n[mqtt]\nenabled=false\nbroker=[fd00::5]:1883\ntopic=#\n";
        mok = skim_hd_config_parse(&mq, M2, strlen(M2), path, &me);
        check("[mqtt] enabled=false: off, the broker ([IPv6]:port) and topic # kept",
              mok && !mq.mqtt_on && g_strcmp0(mq.mqtt_broker, "[fd00::5]:1883") == 0 &&
              g_strcmp0(mq.mqtt_topic[0], "#") == 0 && !mq.mqtt_topic[1]);
        if (mok) { skim_hd_config_clear(&mq); }
        static const char M3[] = "[bands]\n40m=7045500\n[mqtt]\nbroker=host\ntopic=\ntopic2=rotator/az\nsuffix2=°\n";
        mok = skim_hd_config_parse(&mq, M3, strlen(M3), path, &me);
        check("[mqtt] topic2 alone: on, the first topic none",
              mok && mq.mqtt_on && !mq.mqtt_topic[0] && g_strcmp0(mq.mqtt_topic[1], "rotator/az") == 0 &&
              g_strcmp0(mq.mqtt_suffix[1], "°") == 0);
        if (!mok) { printf("       (%s)\n", me->message); g_clear_error(&me); }
        if (mok) { skim_hd_config_clear(&mq); }
        GHashTable *mf = g_hash_table_new(g_str_hash, g_str_equal);
        g_hash_table_insert(mf, "mqtt.enabled", "true");
        g_hash_table_insert(mf, "mqtt.broker", "broker.lan");
        g_hash_table_insert(mf, "mqtt.topic", "rotator/OK1HRA/azimuth");
        g_hash_table_insert(mf, "mqtt.prefix", "Az");
        g_hash_table_insert(mf, "mqtt.suffix", "°");
        g_hash_table_insert(mf, "mqtt.topic2", "shack/temp");
        g_hash_table_insert(mf, "mqtt.prefix2", "Shack");
        g_hash_table_insert(mf, "mqtt.suffix2", "°C");
        char *t = skim_hd_config_apply_form(INI, strlen(INI), mf, &me);
        mok = t && skim_hd_config_parse(&mq, t, strlen(t), path, NULL);
        check("[mqtt] from the page: read back, both topics (the ° too)",
              mok && mq.mqtt_on && g_strcmp0(mq.mqtt_broker, "broker.lan") == 0 &&
              g_strcmp0(mq.mqtt_topic[0], "rotator/OK1HRA/azimuth") == 0 && g_strcmp0(mq.mqtt_prefix[0], "Az") == 0 &&
              g_strcmp0(mq.mqtt_suffix[0], "°") == 0 && g_strcmp0(mq.mqtt_topic[1], "shack/temp") == 0 &&
              g_strcmp0(mq.mqtt_prefix[1], "Shack") == 0 && g_strcmp0(mq.mqtt_suffix[1], "°C") == 0);
        if (mok) { skim_hd_config_clear(&mq); }
        g_free(t);
        g_hash_table_unref(mf);
        static const char *const BADM[] = {
          "[bands]\n40m=7045500\n[mqtt]\nenabled=true\nbroker=192.168.1.10\n",
          "[bands]\n40m=7045500\n[mqtt]\nenabled=true\ntopic=a\n",
          "[bands]\n40m=7045500\n[mqtt]\nbroker=a b\ntopic=a\n",
          "[bands]\n40m=7045500\n[mqtt]\nbroker=host:99999\ntopic=a\n",
          "[bands]\n40m=7045500\n[mqtt]\nbroker=user@host\ntopic=a\n",
          "[bands]\n40m=7045500\n[mqtt]\nbroker=host/x\ntopic=a\n",
          "[bands]\n40m=7045500\n[mqtt]\nbroker=host\ntopic=a/#/b\n",
          "[bands]\n40m=7045500\n[mqtt]\nbroker=host\ntopic=a\nprefix=0123456789012345678901234\n",
          "[bands]\n40m=7045500\n[mqtt]\nbroker=host\ntopic=a\nenabled=maybe\n",
          "[bands]\n40m=7045500\n[mqtt]\nbroker=host\ntopic=a\ntopic2=b/#/c\n",
          "[bands]\n40m=7045500\n[mqtt]\nbroker=host\ntopic=a\ntopic2=b\nsuffix2=0123456789012345678901234\n",
          "[bands]\n40m=7045500\n[mqtt]\nenabled=true\nbroker=host\nprefix2=x\n",
        };
        gboolean mref = TRUE;
        for (guint i = 0; i < G_N_ELEMENTS(BADM); i++) {
          if (skim_hd_config_parse(&mq, BADM[i], strlen(BADM[i]), path, &me)) {
            printf("       (accepted: %s)\n", BADM[i]);
            mref = FALSE;
            skim_hd_config_clear(&mq);
          } else if (!strstr(me->message, "[mqtt]")) {
            printf("       (refused, not by [mqtt]: %s)\n", me->message);
            mref = FALSE;
          }
          g_clear_error(&me);
        }
        check("[mqtt] refused: on without topic or broker, a space, port 99999, user@, a path, a/#/b, "
              "25 characters before the value, enabled=maybe; topic2 b/#/c, 25 characters after the second, "
              "on with neither topic", mref);
      }
      /* [ncdxf] (ncdxf.h): on without the key; a worker's is its hub's */
      {
        SkimHdConfig nc = { 0 };
        GError *ne = NULL;
        static const char N0[] = "[bands]\n20m=14091000\n", N1[] = "[bands]\n20m=14091000\n[ncdxf]\nenabled=false\nlist=true\n",
                          N2[] = "[bands]\n20m=14091000\n[ncdxf]\nenabled=maybe\n";
        gboolean nok = skim_hd_config_parse(&nc, N0, strlen(N0), path, &ne);
        check("[ncdxf]: on by default, its list not fetched", nok && nc.ncdxf_on && !nc.ncdxf_list);
        if (nok) { skim_hd_config_clear(&nc); }
        nok = skim_hd_config_parse(&nc, N1, strlen(N1), path, &ne);
        check("[ncdxf] enabled=false, list=true", nok && !nc.ncdxf_on && nc.ncdxf_list);
        if (nok) { skim_hd_config_clear(&nc); }
        nok = skim_hd_config_parse(&nc, N2, strlen(N2), path, &ne);
        check("[ncdxf] enabled=maybe refused", !nok && ne);
        g_clear_error(&ne);
      }
      /* [inbox] (inbox.h): calls, and since 2026-12-24 groups beside them */
      {
        SkimHdConfig ic = { 0 };
        GError *ie = NULL;
        static const char I0[] = "[bands]\n40m=7045500\n";
        gboolean iok = skim_hd_config_parse(&ic, I0, strlen(I0), path, &ie);
        check("[inbox]: on by default, calls and groups blank", iok && ic.inbox_on && !ic.inbox_calls && !ic.inbox_groups);
        if (iok) { skim_hd_config_clear(&ic); }
        static const char I1[] = "[bands]\n40m=7045500\n[inbox]\ncalls=ok1abc  ok2xyz/p\ngroups= @emcomm #net,@EMCOMM \n";
        iok = skim_hd_config_parse(&ic, I1, strlen(I1), path, &ie);
        check("[inbox] groups: separated by spaces (a comma too), upper-cased, each once; the calls beside them",
              iok && ic.inbox_calls && g_strv_length(ic.inbox_calls) == 2 && !strcmp(ic.inbox_calls[0], "OK1ABC") &&
              !strcmp(ic.inbox_calls[1], "OK2XYZ/P") && ic.inbox_groups && g_strv_length(ic.inbox_groups) == 2 &&
              !strcmp(ic.inbox_groups[0], "@EMCOMM") && !strcmp(ic.inbox_groups[1], "#NET"));
        if (!iok) { printf("       (%s)\n", ie->message); g_clear_error(&ie); }
        if (iok) { skim_hd_config_clear(&ic); }
        static const char I2[] = "[bands]\n40m=7045500\n[inbox]\ncalls=OK1TST, @EMCOMM\n";
        iok = skim_hd_config_parse(&ic, I2, strlen(I2), path, &ie);
        check("[inbox] calls: a group in it as before", iok && ic.inbox_calls && g_strv_length(ic.inbox_calls) == 2 &&
              !strcmp(ic.inbox_calls[1], "@EMCOMM") && !ic.inbox_groups);
        if (iok) { skim_hd_config_clear(&ic); }
        GString *g15 = g_string_new("[bands]\n40m=7045500\n[inbox]\ngroups=");
        for (int i = 0; i < 15; i++) { g_string_append_printf(g15, "@G%02d ", i); }
        g_string_append_c(g15, '\n');
        iok = skim_hd_config_parse(&ic, g15->str, g15->len, path, &ie);
        check("[inbox] groups: 15 beside the station's call (16 in all)", iok && ic.inbox_groups &&
              g_strv_length(ic.inbox_groups) == 15);
        if (iok) { skim_hd_config_clear(&ic); }
        g_string_free(g15, TRUE);
        GHashTable *ifm = g_hash_table_new(g_str_hash, g_str_equal);
        g_hash_table_insert(ifm, "inbox.enabled", "true");
        g_hash_table_insert(ifm, "inbox.calls", "");
        g_hash_table_insert(ifm, "inbox.groups", "@EMCOMM @AMRRON #NET");
        char *it = skim_hd_config_apply_form(INI, strlen(INI), ifm, &ie);
        iok = it && skim_hd_config_parse(&ic, it, strlen(it), path, NULL);
        check("[inbox] groups from the page: read back, the calls blank (the station's call)",
              iok && !ic.inbox_calls && ic.inbox_groups && g_strv_length(ic.inbox_groups) == 3 &&
              !strcmp(ic.inbox_groups[1], "@AMRRON") && !strcmp(ic.inbox_groups[2], "#NET"));
        if (iok) { skim_hd_config_clear(&ic); }
        g_free(it);
        g_hash_table_unref(ifm);
        GString *g16 = g_string_new("[bands]\n40m=7045500\n[inbox]\ngroups=");
        for (int i = 0; i < 16; i++) { g_string_append_printf(g16, "@G%02d ", i); }
        g_string_append_c(g16, '\n');
        const char *const BADI[] = {
          "[bands]\n40m=7045500\n[inbox]\ngroups=EMCOMM\n",
          "[bands]\n40m=7045500\n[inbox]\ngroups=@EMCOMM OK1ABC\n",
          "[bands]\n40m=7045500\n[inbox]\ngroups=@\n",
          "[bands]\n40m=7045500\n[inbox]\ngroups=@EMCOMM!\n",
          "[bands]\n40m=7045500\n[inbox]\ncalls=OK1ABC!\n",
          g16->str,
        };
        gboolean iref = TRUE;
        for (guint i = 0; i < G_N_ELEMENTS(BADI); i++) {
          if (skim_hd_config_parse(&ic, BADI[i], strlen(BADI[i]), path, &ie)) {
            printf("       (accepted: %s)\n", BADI[i]);
            iref = FALSE;
            skim_hd_config_clear(&ic);
          } else if (!strstr(ie->message, "[inbox]")) {
            printf("       (refused, not by [inbox]: %s)\n", ie->message);
            iref = FALSE;
          }
          g_clear_error(&ie);
        }
        g_string_free(g16, TRUE);
        check("[inbox] refused: a group without @ or #, a call among the groups, @ alone, a group with !, a call "
              "with !, 16 groups beside the station's call", iref);
      }
      /* [aprsis], [sondehub] (igate.h): off by default, the login call, the routes, refusals */
      {
        SkimHdConfig ag = { 0 };
        GError *ae = NULL;
        static const char A0[] = "[bands]\n40m=7045500\n[feed]\ncall=OK1HRA-1\n";
        gboolean aok = skim_hd_config_parse(&ag, A0, strlen(A0), path, &ae);
        char *ac = aok ? skim_hd_config_aprsis_call(&ag) : NULL;
        check("[aprsis], [sondehub]: off by default (the routes what each can take: the switch decides, as the "
              "RBN's); the login call [feed] call's base + -10",
              aok && !ag.aprsis_on && !ag.sondehub_on && ag.route[SKIM_HD_TO_APRSIS] == (SKIM_HD_R_OHF | SKIM_HD_R_JS8) &&
              ag.route[SKIM_HD_TO_SONDEHUB] == SKIM_HD_R_OHF && !ag.aprsis_server && !ag.sondehub_url &&
              g_strcmp0(ac, "OK1HRA-10") == 0);
        g_free(ac);
        if (aok) { skim_hd_config_clear(&ag); }
        static const char A1[] = "[bands]\n40m=7045500\n[feed]\ncall=OK1HRA/P\naprsis=OHF,JS8\nsondehub=OHF\n"
                                 "[aprsis]\nenabled=true\ncall= ok1hra-3 \nserver=euro.aprs2.net:14580\n"
                                 "[sondehub]\nenabled=true\nurl=http://127.0.0.1:9/amateur/telemetry\n";
        aok = skim_hd_config_parse(&ag, A1, strlen(A1), path, &ae);
        ac = aok ? skim_hd_config_aprsis_call(&ag) : NULL;
        check("[aprsis] on: its own call (capitals, trimmed), the server; [sondehub] its url; the routes OHF+JS8, OHF",
              aok && ag.aprsis_on && ag.sondehub_on && g_strcmp0(ac, "OK1HRA-3") == 0 &&
              g_strcmp0(ag.aprsis_server, "euro.aprs2.net:14580") == 0 &&
              g_strcmp0(ag.sondehub_url, "http://127.0.0.1:9/amateur/telemetry") == 0 &&
              ag.route[SKIM_HD_TO_APRSIS] == (SKIM_HD_R_OHF | SKIM_HD_R_JS8) &&
              ag.route[SKIM_HD_TO_SONDEHUB] == SKIM_HD_R_OHF);
        if (!aok) { printf("       (%s)\n", ae->message); g_clear_error(&ae); }
        g_free(ac);
        if (aok) { skim_hd_config_clear(&ag); }
        static const char A2[] = "[bands]\n40m=7045500\n[feed]\ncall=OK1HRA/P\n[aprsis]\nenabled=true\n";
        aok = skim_hd_config_parse(&ag, A2, strlen(A2), path, &ae);
        ac = aok ? skim_hd_config_aprsis_call(&ag) : NULL;
        check("[aprsis] without its call: OK1HRA/P's base + -10", aok && g_strcmp0(ac, "OK1HRA-10") == 0);
        g_free(ac);
        if (aok) { skim_hd_config_clear(&ag); }
        GHashTable *af = g_hash_table_new(g_str_hash, g_str_equal);
        g_hash_table_insert(af, "aprsis.enabled", "true");
        g_hash_table_insert(af, "aprsis.call", "OK1HRA-10");
        g_hash_table_insert(af, "sondehub.enabled", "true");
        g_hash_table_insert(af, "feed.aprsis", "OHF");
        g_hash_table_insert(af, "feed.sondehub", "OHF");
        char *at = skim_hd_config_apply_form(INI, strlen(INI), af, &ae);
        aok = at && skim_hd_config_parse(&ag, at, strlen(at), path, NULL);
        check("[aprsis], [sondehub] from the page: read back (no passcode in the text)",
              aok && ag.aprsis_on && ag.sondehub_on && g_strcmp0(ag.aprsis_call, "OK1HRA-10") == 0 &&
              ag.route[SKIM_HD_TO_APRSIS] == SKIM_HD_R_OHF && ag.route[SKIM_HD_TO_SONDEHUB] == SKIM_HD_R_OHF &&
              !strstr(at, "pass"));
        if (aok) { skim_hd_config_clear(&ag); }
        g_free(at);
        g_hash_table_unref(af);
        static const char *const BADA[] = {
          "[bands]\n40m=7045500\n[aprsis]\ncall=OK1HRA/P\n",
          "[bands]\n40m=7045500\n[aprsis]\ncall=OK1HRA-16\n",
          "[bands]\n40m=7045500\n[aprsis]\ncall=TOOLONGCALL1\n",
          "[bands]\n40m=7045500\n[aprsis]\nserver=host:99999\n",
          "[bands]\n40m=7045500\n[aprsis]\nserver=host/x\n",
          "[bands]\n40m=7045500\n[aprsis]\nenabled=maybe\n",
          "[bands]\n40m=7045500\n[sondehub]\nurl=ftp://x\n",
          "[bands]\n40m=7045500\n[feed]\nsondehub=CW\n",
          "[bands]\n40m=7045500\n[feed]\naprsis=FT8\n",
        };
        gboolean aref = TRUE;
        for (guint i = 0; i < G_N_ELEMENTS(BADA); i++) {
          if (skim_hd_config_parse(&ag, BADA[i], strlen(BADA[i]), path, &ae)) {
            printf("       (accepted: %s)\n", BADA[i]);
            aref = FALSE;
            skim_hd_config_clear(&ag);
          }
          g_clear_error(&ae);
        }
        check("[aprsis]/[sondehub] refused: call /P, SSID 16, 12 characters, port 99999, a path, enabled=maybe, "
              "an ftp url; a route of a mode it cannot take (sondehub=CW, aprsis=FT8)", aref);
      }
      /* [ohfd_org] (igate.h): off by default, the route OHF, its words; refusals; a worker never */
      {
        SkimHdConfig og = { 0 };
        GError *oe = NULL;
        static const char O0[] = "[bands]\n40m=7045500\n[feed]\ncall=OK1HRA\n";
        gboolean ook = skim_hd_config_parse(&og, O0, strlen(O0), path, &oe);
        check("[ohfd_org]: off by default, [feed] ohfd_org = OHF (the switch decides), no url = ohfd.org",
              ook && !og.ohfd_on && og.route[SKIM_HD_TO_OHFD] == SKIM_HD_R_OHF && !og.ohfd_url && !og.ohfd_web_url &&
              !og.ohfd_rig && !og.ohfd_antenna && SKIM_HD_TO_CAN[SKIM_HD_TO_OHFD] == SKIM_HD_R_OHF &&
              !strcmp(SKIM_HD_TO_KEY[SKIM_HD_TO_OHFD], "ohfd_org"));
        if (ook) { skim_hd_config_clear(&og); }
        static const char O1[] = "[bands]\n40m=7045500\n[feed]\ncall=OK1HRA\nohfd_org=none\n"
                                 "[ohfd_org]\nenabled=true\nurl=https://ohfd.org/\nweb_url= https://ionospotter.example.net/ \n"
                                 "rig=Red Pitaya STEMlab 122.88-16\nantenna= EFHW + wideband RX \n";
        ook = skim_hd_config_parse(&og, O1, strlen(O1), path, &oe);
        check("[ohfd_org] on: the url's trailing / gone, the page and the words trimmed; ohfd_org=none = heartbeats only",
              ook && og.ohfd_on && g_strcmp0(og.ohfd_url, "https://ohfd.org") == 0 &&
              g_strcmp0(og.ohfd_web_url, "https://ionospotter.example.net/") == 0 &&
              g_strcmp0(og.ohfd_rig, "Red Pitaya STEMlab 122.88-16") == 0 &&
              g_strcmp0(og.ohfd_antenna, "EFHW + wideband RX") == 0 && og.route[SKIM_HD_TO_OHFD] == 0);
        if (!ook) { printf("       (%s)\n", oe->message); g_clear_error(&oe); }
        if (ook) { skim_hd_config_clear(&og); }
        GHashTable *of = g_hash_table_new(g_str_hash, g_str_equal);
        g_hash_table_insert(of, "ohfd_org.enabled", "true");
        g_hash_table_insert(of, "ohfd_org.web_url", "https://ionospotter.remoteqth.com");
        g_hash_table_insert(of, "ohfd_org.rig", "Red Pitaya");
        g_hash_table_insert(of, "feed.ohfd_org", "OHF");
        char *ot = skim_hd_config_apply_form(INI, strlen(INI), of, &oe);
        ook = ot && skim_hd_config_parse(&og, ot, strlen(ot), path, NULL);
        check("[ohfd_org] from the page: read back (no token in the text)",
              ook && og.ohfd_on && g_strcmp0(og.ohfd_web_url, "https://ionospotter.remoteqth.com") == 0 &&
              g_strcmp0(og.ohfd_rig, "Red Pitaya") == 0 && og.route[SKIM_HD_TO_OHFD] == SKIM_HD_R_OHF &&
              !strstr(ot, "token"));
        if (ook) { skim_hd_config_clear(&og); }
        g_free(ot);
        g_hash_table_unref(of);
        static const char *const BADO[] = {
          "[bands]\n40m=7045500\n[ohfd_org]\nurl=http://ohfd.org\n",
          "[bands]\n40m=7045500\n[ohfd_org]\nurl=https://ohfd.org/?x=1\n",
          "[bands]\n40m=7045500\n[ohfd_org]\nurl=https://me:pw@ohfd.org\n",
          "[bands]\n40m=7045500\n[ohfd_org]\nweb_url=http://example.net\n",
          "[bands]\n40m=7045500\n[ohfd_org]\nweb_url=https://pc.local/\n",
          "[bands]\n40m=7045500\n[ohfd_org]\nrig=<b>bold</b>\n",
          "[bands]\n40m=7045500\n[ohfd_org]\nantenna=12345678901234567890123456789012345678901234567890123456789012345\n",
          "[bands]\n40m=7045500\n[ohfd_org]\nenabled=maybe\n",
          "[bands]\n40m=7045500\n[feed]\nohfd_org=JS8\n",
        };
        gboolean oref = TRUE;
        for (guint i = 0; i < G_N_ELEMENTS(BADO); i++) {
          if (skim_hd_config_parse(&og, BADO[i], strlen(BADO[i]), path, &oe)) {
            printf("       (accepted: %s)\n", BADO[i]);
            oref = FALSE;
            skim_hd_config_clear(&og);
          }
          g_clear_error(&oe);
        }
        check("[ohfd_org] refused: http:// elsewhere, a query, user:pass@, an http or .local page, < >, 65 "
              "characters, enabled=maybe, a route of JS8", oref);
        gboolean keep = FALSE, off_on = FALSE, off_route = FALSE;
        for (const char *const *k = SKIM_HD_CLUSTER_KEEP; *k; k++) { keep = keep || !strcmp(*k, "ohfd_org"); }
        for (guint i = 0; SKIM_HD_CLUSTER_OFF[i][0]; i++) {
          off_on = off_on || (!strcmp(SKIM_HD_CLUSTER_OFF[i][0], "ohfd_org.enabled") && !strcmp(SKIM_HD_CLUSTER_OFF[i][1], "false"));
          off_route = off_route || (!strcmp(SKIM_HD_CLUSTER_OFF[i][0], "feed.ohfd_org") && !strcmp(SKIM_HD_CLUSTER_OFF[i][1], "none"));
        }
        check("[ohfd_org] the hub's own: kept by the hub, off on a worker (the hub sends)", keep && off_on && off_route);
      }
      /* [server] (docs/SERVER.md): the url, the route; refusals */
      SkimHdConfig vc = { 0 };
      static const char SRV[] = "[bands]\n40m=7045500\n[feed]\ncall=OK1HRA\nserver=CW,FT8\n"
                                "[server]\nenabled=true\nurl=wss://Spots.example.org/up\nname=JO60 north\n";
      const gboolean vok = skim_hd_config_parse(&vc, SRV, strlen(SRV), path, NULL);
      check("[server]: on, its url, its name; [feed] server = its modes",
            vok && vc.server_on && g_strcmp0(vc.server_url, "wss://Spots.example.org/up") == 0 &&
            g_strcmp0(vc.server_name, "JO60 north") == 0 && !vc.server_waterfall &&
            vc.route[SKIM_HD_TO_SERVER] == (SKIM_HD_R_CW | SKIM_HD_R_FT8));
      if (vok) { skim_hd_config_clear(&vc); }
      static const char SRV0[] = "[bands]\n40m=7045500\n";
      const gboolean v0 = skim_hd_config_parse(&vc, SRV0, strlen(SRV0), path, NULL);
      check("[server]: off by default, its address preset all the same, every mode when on", v0 && !vc.server_on &&
            g_strcmp0(vc.server_url, SKIM_HD_SERVER_URL) == 0 && !vc.server_url_given &&
            vc.route[SKIM_HD_TO_SERVER] == SKIM_HD_R_ALL);
      if (v0) { skim_hd_config_clear(&vc); }
      static const char SRV1[] = "[bands]\n40m=7045500\n[server]\nenabled=true\n";
      const gboolean v1 = skim_hd_config_parse(&vc, SRV1, strlen(SRV1), path, NULL);
      check("[server]: on without a url goes to the preset", v1 && vc.server_on && g_strcmp0(vc.server_url, SKIM_HD_SERVER_URL) == 0);
      if (v1) { skim_hd_config_clear(&vc); }
      /* the project's Panorama at an address of before: remoteqth.com:8443,
       * 0.21.0's preset; another's on that port is its own */
      static const struct { const char *url; gboolean was; } WAS[] = {
        { SKIM_HD_SERVER_URL_WAS, TRUE }, { "wss://www.RemoteQTH.com:8443/up", TRUE }, { "wss://remoteqth.com:8443", TRUE },
        { "wss://ionospotter.remoteqth.com:8443/up", TRUE }, { SKIM_HD_SERVER_URL, FALSE },
        { "wss://remoteqth.com/up", FALSE }, { "wss://spots.example.org:8443/up", FALSE },
        { "wss://remoteqth.com.example.org:8443/up", FALSE },
      };
      gboolean was_ok = TRUE;
      for (guint i = 0; i < G_N_ELEMENTS(WAS); i++) {
        char *t = g_strdup_printf("[bands]\n40m=7045500\n[server]\nenabled=true\nurl=%s\n", WAS[i].url);
        const gboolean ok2 = skim_hd_config_parse(&vc, t, strlen(t), path, NULL);
        if (!ok2 || !vc.server_on || !vc.server_url_given || vc.server_url_was != WAS[i].was ||
            strcmp(vc.server_url, WAS[i].was ? SKIM_HD_SERVER_URL : WAS[i].url) != 0) {
          printf("       (%s → %s)\n", WAS[i].url, ok2 ? vc.server_url : "refused");
          was_ok = FALSE;
        }
        if (ok2) { skim_hd_config_clear(&vc); }
        g_free(t);
      }
      check("[server]: the project's Panorama at an address of before is read as the preset, and as given; another's stays", was_ok);
      static const char *const BADS[] = { "[bands]\n40m=7045500\n[server]\nurl=https://a.example/up\n",
                                          "[bands]\n40m=7045500\n[server]\nurl=wss://a.example/u\"p\n" };
      refused = TRUE;
      for (guint i = 0; i < G_N_ELEMENTS(BADS); i++) {
        SkimHdConfig bc3 = { 0 };
        if (skim_hd_config_parse(&bc3, BADS[i], strlen(BADS[i]), path, NULL)) {
          refused = FALSE;
          skim_hd_config_clear(&bc3);
        }
      }
      check("[server]: an https:// url, a quote in it refused", refused);
    }
    {
      GHashTable *bt = g_hash_table_new(g_str_hash, g_str_equal);
      g_hash_table_insert(bt, "page.banner_text", "OK1HRA's skimmer\r\na loop, JO70\n[bands]\nx=1");
      char *t = skim_hd_config_apply_form(INI, strlen(INI), bt, &err);
      SkimHdConfig bc = { 0 };
      const gboolean bok = t && skim_hd_config_parse(&bc, t, strlen(t), path, NULL);
      check("[page] banner_text: its lines kept, escaped in the file (no key smuggled in), read back whole",
            bok && strstr(t, "banner_text=OK1HRA's skimmer\\na loop, JO70\\n[bands]\\nx=1") &&
            bc.page_banner_text && strcmp(bc.page_banner_text, "OK1HRA's skimmer\na loop, JO70\n[bands]\nx=1") == 0);
      if (bok) { skim_hd_config_clear(&bc); }
      g_free(t);
      g_hash_table_unref(bt);
      static const char LONGT[] = "[bands]\n40m=7045500\n[page]\nbanner_text=a\\tb\n";
      check("[page] banner_text: a control character refused",
            !skim_hd_config_parse(&bc, LONGT, strlen(LONGT), path, NULL));
    }
    {
      static const char SMALL[] = "[bands]\n40m=7045500\n[feed]\ncall=ok1rak\n";
      const gboolean sok = skim_hd_config_parse(&c, SMALL, strlen(SMALL), path, &err);
      check("a call written small by hand is used in capitals",
            sok && c.feed_call && strcmp(c.feed_call, "OK1RAK") == 0);
      if (sok) { skim_hd_config_clear(&c); }
      g_clear_error(&err);
    }

    static const char FOREIGN[] =
        "# exported elsewhere\n[radio]\nhost=auto\n[bands]\n20m=14045500 cw,rtty\n"
        "[web]\nsettings_from=0.0.0.0/0\n";
    char *imp = skim_hd_config_import(INI, strlen(INI), FOREIGN, strlen(FOREIGN), &err);
    const gboolean iok = imp && skim_hd_config_parse(&c, imp, strlen(imp), path, &err);
    check("an imported file parses, its bands and radio taken",
          iok && c.nb == 1 && strcmp(c.band[0].name, "20m") == 0 &&
          strcmp(c.hosts[0], "auto") == 0 && strstr(imp, "# exported elsewhere"));
    check("… but [web] settings_from stays this machine's (0.0.0.0/0 not taken)",
          iok && g_strv_length(c.settings_from) == 1 &&
          strcmp(c.settings_from[0], "127.0.0.1") == 0 && !strstr(imp, "0.0.0.0"));
    if (iok) { skim_hd_config_clear(&c); }
    g_free(imp);
    g_clear_error(&err);
    imp = skim_hd_config_import(INI, strlen(INI), "not [an ini", 11, &err);
    check("an import that is no ini refused", !imp && err && strstr(err->message, "imported"));
    g_clear_error(&err);

    char *bak = NULL;
    check("saved, the old file backed up", skim_hd_config_save(path, out, &bak, &err) && bak &&
          g_str_has_prefix(bak, "headless.ini.bak-"));
    char *now = NULL;
    g_file_get_contents(path, &now, NULL, NULL);
    check("the config is the new text", now && strcmp(now, out) == 0);
    g_free(now);
    char **list = skim_hd_config_backups(path);
    check("one backup listed", g_strv_length(list) == 1 && strcmp(list[0], bak) == 0);
    check("restore refuses a name that is no backup",
          !skim_hd_config_restore(path, "../../etc/passwd", &err) && err);
    g_clear_error(&err);
    check("restore puts the backup back", skim_hd_config_restore(path, bak, &err));
    g_file_get_contents(path, &now, NULL, NULL);
    check("… the old text is the config again", now && strcmp(now, INI) == 0);
    g_free(now);
    g_strfreev(list);
    list = skim_hd_config_backups(path);
    check("… and the replaced one is a backup itself (two now)", g_strv_length(list) == 2);
    g_strfreev(list);
    for (int i = 0; i < 14; i++) { skim_hd_config_save(path, INI, NULL, NULL); }
    list = skim_hd_config_backups(path);
    check("at most 10 backups kept", g_strv_length(list) == SKIM_HD_BACKUPS);
    for (char **x = list; *x; x++) {
      char *p = g_build_filename(dir, *x, NULL);
      g_remove(p);
      g_free(p);
    }
    g_strfreev(list);
    g_free(bak);
    g_free(out);
    g_hash_table_unref(f);
    g_remove(path);
    g_rmdir(dir);
    g_free(path);
    g_free(dir);
  }

  printf("== a blank value is the default (what the web form sends for an empty field)\n");
  {
    static const char BL[] =
        "[bands]\n20m=14045500\n[feed]\nport=\n[hub]\nport= \n[rbn]\nport=\ndelay_s=\n"
        "[status]\nconsole_s=\nhttp_port=\n[radio]\nclock_ppm=\nrate=\n[record]\nminutes=\n"
        "[decode]\nlog=\n";
    SkimHdConfig c;
    GError *e = NULL;
    const gboolean ok = skim_hd_config_parse(&c, BL, strlen(BL), "/tmp/blank.ini", &e);
    check(e ? e->message : "parses", ok);
    check("feed 7300, hub 7380, RBN 7550 delay 0, web/console unset (-1)",
          ok && c.feed_port == 7300 && c.hub_port == SKIM_HD_HUB_PORT && c.rbn_port == 7550 &&
          c.rbn_delay_s == 0 && c.http_port == -1 && c.console_s == -1);
    check("clock 0 ppm, rate 96 kHz, no decode log", ok && c.ppm == 0 && c.rate == 96000 && !c.decode_log);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);
  }

  printf("== phased bands (ip=ab, docs/PHASING.md)\n");
  {
    SkimHdConfig c;
    GError *e = NULL;
    gboolean ok = parse(&c, "[radio]\nhost=192.0.2.7\n[phase]\nmode=mrc\ntc_s=2\n[bands]\n"
                            "20m=14045500 cw ip=ab\n40m=7025000 ip=ab phase=fixed\n80m=3525000\n", &e);
    check(e ? e->message : "parses", ok);
    check("20m and 40m phased, 80m not; A and B each two or three receivers",
          ok && c.band[0].phased && c.band[1].phased && !c.band[2].phased && c.band[0].ip == 0 &&
          c.nb_ip[0] == 3 && c.nb_ip[1] == 2 && c.nb_phased == 2);
    check("[phase] mode mrc, tc_s 2, gate 6 dB by default; 40m's old phase=fixed read and dropped",
          ok && c.phase_mode == SKIM_PHASE_MRC && c.phase_tc_s == 2.0 && c.phase_gate_db == 6.0 &&
          c.band[0].phase_mode == -1 && c.band[1].phase_mode == -1);
    check("WSPR, JTTY and OHF merged off by default", ok && !c.phase_merged_wspr && !c.phase_merged_jtty &&
          !c.phase_merged_ohf);
    char *m = ok ? skim_hd_band_modes(&c.band[1], c.engine) : NULL;
    check("written back without it: \"cw ip=ab\"", m && strcmp(m, "cw ip=ab") == 0);
    g_free(m);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);
    ok = parse(&c, "[radio]\nhost=192.0.2.7\n[phase]\nmerged_wspr=true\nmerged_jtty=true\nmerged_ohf=true\n[bands]\n"
                   "20m=14045500 cw,wspr,jtty,ohf ip=ab\n", &e);
    check("[phase] merged_wspr, merged_jtty, merged_ohf parse",
          ok && c.phase_merged_wspr && c.phase_merged_jtty && c.phase_merged_ohf);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);
    struct { const char *ini, *want; } bad_cases[] = {
      { "[radio]\nhost=a\n[bands]\n20m=14045500 ip=ab in=2\n", "no in=" },
      { "[radio]\nhost=a\nrate=96000\n[rp]\nb_rate=192000\n[bands]\n20m=14045500 ip=ab\n",
        "one rate on both IPs" },
      { "[radio]\nhost=a\n[bands]\n20m=14045500 ip=ab phase=best\n", "phase=auto, mvdr, mrc" },
      { "[radio]\nhost=a\n[phase]\nmode=strong\n[bands]\n20m=14045500 ip=ab\n", "[phase] mode" },
      { "[radio]\nhost=a\n[phase]\nmerged_wspr=sometimes\n[bands]\n20m=14045500 ip=ab\n", "merged_wspr" },
    };
    for (guint i = 0; i < G_N_ELEMENTS(bad_cases); i++) {
      GError *e2 = NULL;
      const gboolean ok2 = parse(&c, bad_cases[i].ini, &e2);
      char what[200];
      g_snprintf(what, sizeof(what), "refused: %s", e2 ? e2->message : "(accepted)");
      check(what, !ok2 && e2 && strstr(e2->message, bad_cases[i].want));
      if (ok2) { skim_hd_config_clear(&c); }
      g_clear_error(&e2);
    }
    /* the phasing panel's Save: phase= in the band's line, [phase.<band>] */
    {
      const char *INI = "# mine\n[radio]\nhost=a\n[bands]\n# the band\n20m=14045500 cw,ip=ab,phase=mrc\n";
      const double mem[3][2] = { { 6.0, 180.0 }, { NAN, NAN }, { -1.5, 42.5 } };
      GError *e4 = NULL;
      char *out = skim_hd_config_set_phase(INI, strlen(INI), "20m", SKIM_PHASE_FIXED, 6.02, -179.5, mem, &e4);
      gboolean ok4 = out && parse(&c, out, &e4);
      check("Save: the file parses again", ok4);
      check("… no phase= in the band's line (the old mrc gone: [phase] mode decides), comments kept",
            ok4 && c.band[0].phase_mode == -1 && c.band[0].phased && strstr(out, "# the band") &&
            !strstr(out, "phase="));
      check("… [phase.20m]: the fixed weight and memories 1 and 3",
            ok4 && fabs(c.band[0].fixed_gain_db - 6.02) < 1e-9 && fabs(c.band[0].fixed_phase_deg + 179.5) < 1e-9 &&
            c.band[0].mem[0][0] == 6.0 && c.band[0].mem[0][1] == 180.0 && isnan(c.band[0].mem[1][0]) &&
            c.band[0].mem[2][1] == 42.5);
      if (ok4) { skim_hd_config_clear(&c); }
      g_free(out);
      g_clear_error(&e4);
      out = skim_hd_config_set_phase(INI, strlen(INI), "40m", SKIM_PHASE_A, 0, 0, mem, &e4);
      check("Save for a band with no line: refused", !out && e4);
      g_clear_error(&e4);
      const gboolean bad5 = !parse(&c, "[radio]\nhost=a\n[bands]\n20m=14045500 ip=ab\n[phase.20m]\nm1=6\n", &e4);
      check("[phase.20m] m1=6 (no phase) refused", bad5 && e4 && strstr(e4->message, "gain_db,phase_deg"));
      if (!bad5) { skim_hd_config_clear(&c); }
      g_clear_error(&e4);
    }
    /* in=12: phased on one IP, two of its receivers */
    {
      GError *e6 = NULL;
      gboolean ok6 = parse(&c, "[radio]\nhost=a\n[bands]\n20m=14045500 cw in=12\n40m=7025000\n"
                               "80m=3525000 ip=b in=12 phase=mrc\n", &e6);
      check(e6 ? e6->message : "in=12 parses", ok6);
      check("in=12: phased on its own IP, two receivers there (A 3, B 2)",
            ok6 && c.band[0].phased && c.band[0].same_ip && c.band[0].ip == 0 && !c.band[0].input &&
            c.band[2].phased && c.band[2].same_ip && c.band[2].ip == 1 && c.nb_ip[0] == 3 &&
            c.nb_ip[1] == 2);
      char *m6 = ok6 ? skim_hd_band_modes(&c.band[2], c.engine) : NULL;
      check("written back: \"cw ip=b in=12\" (phase= dropped)", m6 && strcmp(m6, "cw ip=b in=12") == 0);
      g_free(m6);
      if (ok6) { skim_hd_config_clear(&c); }
      g_clear_error(&e6);
      struct { const char *ini, *want; } bad6[] = {
        { "[radio]\nhost=a\n[bands]\n20m=14045500 ip=ab in=12\n", "not both" },
        { "[radio]\nhost=a\n[rp]\nmode=extended\n[bands]\n20m=14045500 in=12\n", "mode=extended" },
        { "[radio]\nhost=a\n[bands]\na=1845500 in=12\nb=3545500 in=12\nc=7045500 in=12\nd=10145500 in=12\n"
          "e=14045500 in=12\n", "two receivers of IP A" },
      };
      for (guint i = 0; i < G_N_ELEMENTS(bad6); i++) {
        GError *e7 = NULL;
        const gboolean ok7 = parse(&c, bad6[i].ini, &e7);
        char what7[200];
        g_snprintf(what7, sizeof(what7), "refused: %s", e7 ? e7->message : "(accepted)");
        check(what7, !ok7 && e7 && strstr(e7->message, bad6[i].want));
        if (ok7) { skim_hd_config_clear(&c); }
        g_clear_error(&e7);
      }
    }
    /* eight phased bands fill both IPs; a ninth has no receiver on B */
    GString *ini = g_string_new("[radio]\nhost=a\n[bands]\n");
    for (int i = 0; i < 9; i++) { g_string_append_printf(ini, "b%d=%d000000 ip=ab\n", i, i + 2); }
    GError *e3 = NULL;
    const gboolean ok3 = parse(&c, ini->str, &e3);
    check("a ninth phased band is refused: IP B's eight receivers are taken",
          !ok3 && e3 && strstr(e3->message, "IP B too"));
    if (ok3) { skim_hd_config_clear(&c); }
    g_clear_error(&e3);
    g_string_free(ini, TRUE);
  }

  printf("== [rp] in1_name, in2_name: the antennas' names\n");
  {
    SkimHdConfig c;
    GError *e = NULL;
    const gboolean ok = parse(&c, "[radio]\nhost=a\n[rp]\nin1_name =  Beverage NE \nin2_name=\n[bands]\n20m=14045500\n", &e);
    check("IN1's name kept (trimmed), IN2 without one", ok && c.rp_in_name[0] &&
          strcmp(c.rp_in_name[0], "Beverage NE") == 0 && !c.rp_in_name[1]);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);
    const gboolean ok2 = parse(&c, "[radio]\nhost=a\n[rp]\nin2_name=a name far longer than twenty-four characters\n"
                               "[bands]\n20m=14045500\n", &e);
    check("a name over 24 characters refused", !ok2 && e && strstr(e->message, "in2_name"));
    if (ok2) { skim_hd_config_clear(&c); }
    g_clear_error(&e);
  }

  printf("== [rp] board, fs_dbm: the board's slots, IPs and rate (docs/BOARDS.md)\n");
  {
    /* N bands of 20 kHz steps from 3.5 MHz, the first PHASED of them ip=ab */
    GString *ini = g_string_new(NULL);
#define BANDS(head, n, phased) do {                                                  \
      g_string_assign(ini, head);                                                     \
      g_string_append(ini, "\n[bands]\n");                                            \
      for (int q = 0; q < (n); q++) {                                                 \
        g_string_append_printf(ini, "b%d=%d%s\n", q, 3500000 + q * 1000000,           \
                               q < (phased) ? " ip=ab" : "");                         \
      }                                                                               \
    } while (0)
    SkimHdConfig c;
    GError *e = NULL;
    gboolean ok;

    ok = parse(&c, "[radio]\nhost=a\n[rp]\nboard=auto\n[bands]\n20m=14045500\n", &e);
    check("board=auto: no board named, fs_dbm the board's (NAN)", ok && !c.rp_board && isnan(c.rp_fs_dbm));
    check("[rp] auto_update: on unless the file says off (the agent follows IonoSpotter)", ok && c.rp_auto_update);
    {
      SkimHdConfig u;
      check("… auto_update=false", parse(&u, "[radio]\nhost=a\n[rp]\nauto_update=false\n[bands]\n20m=14045500\n", NULL) && !u.rp_auto_update);
      skim_hd_config_clear(&u);
    }
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\n[rp]\nboard=125-15\n[bands]\n20m=14045500\n", &e);
    check("an unknown board refused, the keys named", !ok && e && strstr(e->message, "trx-duo"));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    BANDS("[radio]\nhost=a\n[rp]\nstream=skrs\nboard=trx-duo\nfs_dbm=-2.5", 9, 0);
    ok = parse(&c, ini->str, &e);
    check("TRX-duo, SKRS: a ninth band refused — its bitstream's 8 slots, the board named",
          !ok && e && strstr(e->message, "band b8") && strstr(e->message, "TRX-duo") &&
          strstr(e->message, "8 slots"));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    BANDS("[radio]\nhost=a\n[rp]\nstream=skrs\nboard=trx-duo\nfs_dbm=-2.5", 6, 2);
    ok = parse(&c, ini->str, &e);
    check("TRX-duo, SKRS: 6 bands, 2 of them phased = 8 slots; fs_dbm kept",
          ok && c.nslots == 8 && strcmp(c.rp_board, "trx-duo") == 0 && c.rp_fs_dbm == -2.5);
    if (!ok) { printf("       (%s)\n", e ? e->message : "?"); }
    if (ok) {
      char *m = skim_hd_config_board_misfit(&c, "trx-duo");
      check("… it fits its board", !m);
      g_free(m);
      skim_hd_config_clear(&c);
    }
    g_clear_error(&e);

    BANDS("[radio]\nhost=a\n[rp]\nstream=skrs\nboard=125-14-z20", 14, 10);
    ok = parse(&c, ini->str, &e);
    check("125-14 Z7020, SKRS: 24 slots", ok && c.nslots == 24);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    BANDS("[radio]\nhost=a\n[rp]\nstream=skrs", 10, 1);
    ok = parse(&c, ini->str, &e);
    check("board=auto, SKRS: 11 slots pass (24 at most)", ok && c.nslots == 11);
    if (ok) {
      char *m = skim_hd_config_board_misfit(&c, "trx-duo");
      check("… but not the TRX-duo found: misfit names 11 slots of its 8",
            m && strstr(m, "11 slots") && strstr(m, "has 8"));
      g_free(m);
      m = skim_hd_config_board_misfit(&c, "122-16");
      check("… the 122-16 takes them", !m);
      g_free(m);
      m = skim_hd_config_board_misfit(&c, "nonsense");
      check("… no board, no word", !m);
      g_free(m);
      skim_hd_config_clear(&c);
    }
    g_clear_error(&e);

    /* the Zynq-7010's fast variant: its fast receivers alone, no band slot (BOARDS.md) */
    ok = parse(&c, "[radio]\nhost=a\n[rp]\nstream=skrs-fast\nboard=125-14\n[bands]\n", &e);
    check("skrs-fast on a 125-14: no band at all is fine (Fast RX alone)", ok);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);
    ok = parse(&c, "[radio]\nhost=a\n[rp]\nstream=skrs-fast\nboard=125-14\n[bands]\n20m=14045500\n", &e);
    check("… a band refused: no slot beside the fast receivers", !ok && e && strstr(e->message, "has 0"));
    if (!ok && e && !strstr(e->message, "has 0")) { printf("     %s\n", e->message); }
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);
    ok = parse(&c, "[radio]\nhost=a\n[rp]\nstream=skrs\nboard=125-14\n[bands]\n", &e);
    check("… no band without the fast variant: still an error", !ok && e && strstr(e->message, "no [bands]"));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\n[rp]\nstream=skrs-fast\nboard=122-16\n[bands]\n20m=14045500\n", &e);
    check("skrs-fast on the 122-16 passes", ok && c.rp_fast);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\n[rp]\nboard=trx-duo\n[bands]\n20m=14045500\n40m=7045500 ip=b\n", &e);
    check("TRX-duo's own receiver: ip=b refused (one IP)",
          !ok && e && strstr(e->message, "band 40m") && strstr(e->message, "second IP"));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\n[rp]\nboard=125-14\n[bands]\n20m=14045500 ip=ab\n", &e);
    check("125-14's own receiver: ip=ab refused", !ok && e && strstr(e->message, "ip=ab"));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\n[rp]\nboard=125-14\n[bands]\n20m=14045500 in=12\n", &e);
    check("… in=12 phases on its one IP", ok);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\n[rp]\nboard=trx-duo\nmode=extended\n[bands]\n20m=14045500\n", &e);
    check("TRX-duo: mode=extended refused", !ok && e && strstr(e->message, "mode=extended"));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\nrate=384000\n[rp]\nboard=trx-duo\n[bands]\n20m=14045500\n", &e);
    check("TRX-duo's own receiver at 384 kHz refused (192 kHz at most)",
          !ok && e && strstr(e->message, "192 kHz"));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\nrate=384000\n[rp]\nboard=trx-duo\nstream=skrs\n[bands]\n20m=14045500\n", &e);
    check("… on IonoSpotter's bitstream 384 kHz passes", ok);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\n[rp]\nboard=125-14-z20\n[bands]\n20m=14045500\n", &e);
    check("125-14 Z7020 with stream=p1 refused: no receiver of its own",
          !ok && e && strstr(e->message, "no HPSDR receiver"));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\n[rp]\nboard=122-16\nmode=extended\n[bands]\n20m=14045500\n40m=7045500 ip=b\n", &e);
    check("the 122-16: two IPs as before", ok);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\nhost=a\n[rp]\nfs_dbm=45\n[bands]\n20m=14045500\n", &e);
    check("fs_dbm out of range refused", !ok && e && strstr(e->message, "fs_dbm"));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    ok = parse(&c, "[radio]\ntype=mock\n[rp]\nboard=trx-duo\n[bands]\n20m=14045500 ip=b\n", &e);
    check("a board named but no Red Pitaya as the source: not counted",
          ok || (e && !strstr(e->message, "TRX-duo")));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);

    static const char INI[] = "[radio]\nhost=a\n[bands]\n20m=14045500\n";
    GHashTable *f = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(f, "rp.board", "trx-duo");
    g_hash_table_insert(f, "rp.fs_dbm", "-2");
    char *out = skim_hd_config_apply_form(INI, strlen(INI), f, &e);
    ok = out && parse(&c, out, &e);
    check("the page sets rp.board and rp.fs_dbm", ok && c.rp_board && strcmp(c.rp_board, "trx-duo") == 0 &&
          c.rp_fs_dbm == -2.0);
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);
    g_free(out);
    g_hash_table_insert(f, "rp.board", "");
    g_hash_table_insert(f, "rp.fs_dbm", "");
    out = skim_hd_config_apply_form(INI, strlen(INI), f, &e);
    ok = out && parse(&c, out, &e);
    check("… and back to auto, the board's scale", ok && !c.rp_board && isnan(c.rp_fs_dbm));
    if (ok) { skim_hd_config_clear(&c); }
    g_clear_error(&e);
    g_free(out);
    g_hash_table_unref(f);
#undef BANDS
    g_string_free(ini, TRUE);
  }

  printf("== [ntp]: the averaged long-wave time for the LAN\n");
  {
    SkimHdConfig c;
    GError *e = NULL;
    gboolean ok = parse(&c, "[bands]\nLF=138000 time,rate=192\n[rp]\nstream=skrs\n", &e);
    check("[ntp] off by default, port 123, the receive path worked out", ok && !c.ntp_on && c.ntp_port == 123 && isnan(c.ntp_path_us));
    if (!ok) { printf("       (%s)\n", e->message); }
    g_clear_error(&e);
    ok = parse(&c, "[bands]\n20m=14045500\n[ntp]\nenabled=true\nport=1123\npath_us=990.5\n", &e);
    check("… on, its port, the path as measured; with no band that has time it is no error", ok && c.ntp_on && c.ntp_port == 1123 && c.ntp_path_us == 990.5);
    g_clear_error(&e);
    ok = parse(&c, "[bands]\n20m=14045500\n[ntp]\nport=0\n", &e);
    check("… port 0 is an error", !ok && e && strstr(e->message, "[ntp] port"));
    g_clear_error(&e);
  }

  printf("== [share]: this PC as a Red Pitaya\n");
  {
    SkimHdConfig c;
    GError *e = NULL;
    const char *B = "[bands]\n20m=14045500\n40m=7045500 in=2\n17m=18090750 in=12\n30m=10145500 off\n";
    char *t = g_strconcat(B, "[share]\nenabled=true\n", NULL);
    gboolean ok = parse(&c, t, &e);
    check("[share] on, bands blank: every band on every input it is received on (IN1; IN2; both), 4 programs, "
          "200 Mb/s, IN1 for one that cannot choose",
          ok && c.share && c.nb == 3 && c.share_in[0] == 1 && c.share_in[1] == 2 && c.share_in[2] == 3 &&
          c.share_clients == 4 && c.share_mbps == 200 && c.share_default_input == 0);
    if (!ok) { printf("       (%s)\n", e->message); }
    g_clear_error(&e);
    g_free(t);
    t = g_strconcat(B, "[share]\nenabled=true\nbands=17m:2, 20m 30m:1\ndefault_input=2\nclients=8\nmbps=50\n", NULL);
    ok = parse(&c, t, &e);
    check("… a band's inputs named (17m:2), a bare name all its inputs, a band switched off taken (and nothing of it), "
          "IN2 for one that cannot choose, the limits",
          ok && c.share_in[0] == 1 && c.share_in[1] == 0 && c.share_in[2] == 2 && c.share_default_input == 1 &&
          c.share_clients == 8 && c.share_mbps == 50);
    g_clear_error(&e);
    g_free(t);
    t = g_strconcat(B, "[share]\nbands=none\n", NULL);
    ok = parse(&c, t, &e);
    check("… none: nothing shared; off by default", ok && !c.share && !c.share_in[0] && !c.share_in[1] && !c.share_in[2]);
    g_clear_error(&e);
    g_free(t);
    static const struct { const char *v, *why; } BAD[] = {
      { "bands=20m:2\n", "has no IN2 here (received on IN1)" },
      { "bands=40m:12\n", "has no IN1 here (received on IN2)" },
      { "bands=15m\n", "\"15m\" is no band received" },
      { "bands=20m:3\n", "the inputs are 1, 2 or 12" },
      { "default_input=3\n", "default_input" },
      { "clients=9\n", "clients" },
      { "mbps=0\n", "mbps" },
    };
    gboolean all = TRUE;
    for (guint i = 0; i < G_N_ELEMENTS(BAD); i++) {
      t = g_strconcat(B, "[share]\nenabled=true\n", BAD[i].v, NULL);
      const gboolean bad = !parse(&c, t, &e) && e && strstr(e->message, BAD[i].why);
      if (!bad) { printf("       %s: %s\n", BAD[i].v, e ? e->message : "taken"); all = FALSE; }
      g_clear_error(&e);
      g_free(t);
    }
    check("… refused with the reason: an input the band has not, a band not received, an input not 1/2/12, "
          "default_input 3, 9 programs, 0 Mb/s", all);
    ok = parse(&c, "[radio]\ntype=hub\nhost=192.168.1.5\n[bands]\n[share]\nenabled=true\nbands=80m:2\n", &e);
    check("… a worker: its hub's bands, [share] taken as it is (the share is the hub's)", ok);
    if (!ok) { printf("       (%s)\n", e->message); }
    g_clear_error(&e);
  }

  printf("\n%s (%d of %d checks failed)\n", fails ? "FAIL" : "PASS", fails, checks);
  return fails ? 1 : 0;
}
