/*
 * ionospotter-dxcc-test — a call's DXCC from the map's data (headless/dxcc.h)
 * and [filter] bad (headless/config.h): prefixes, whole calls, country
 * names. The DXCCs are the ones SkMap.locate (web/map.js) gives the page;
 * with a file of calls it prints each one's, to be set beside the page's.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <stdio.h>
#include <string.h>

#include "headless/config.h"
#include "headless/dxcc.h"

static int fails, checks;
static void check(const char *what, int ok) {
  checks++;
  if (!ok) { fails++; }
  printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
}

static void dx(const char *call, const char *want) {
  const char *p = NULL, *n = NULL;
  skim_hd_dxcc_find(call, &p, &n);
  char *what = g_strdup_printf("%s → %s (got %s)", call, want ? want : "none", p ? p : "none");
  check(what, want ? p && strcmp(p, want) == 0 : p == NULL);
  g_free(what);
}

static void ct(const char *call, const char *want) {
  const char *c = skim_hd_dxcc_cont(call);
  char *what = g_strdup_printf("%s → %s (got %s)", call, *want ? want : "none", *c ? c : "none");
  check(what, strcmp(c, want) == 0);
  g_free(what);
}

static gboolean parse(SkimHdConfig *c, const char *text, GError **err) {
  return skim_hd_config_parse(c, text, strlen(text), "/etc/skim/test.ini", err);
}

int main(int argc, char **argv) {
  /* ionospotter-dxcc-test CALLS: each call's DXCC prefix and continent ("-"
   * none) — set beside SkMap.locate's and Cont.of's for the same file, the
   * port is checked call by call */
  if (argc > 1) {
    char *text = NULL;
    if (!g_file_get_contents(argv[1], &text, NULL, NULL)) { return 2; }
    char **lines = g_strsplit(text, "\n", -1);
    for (char **l = lines; *l; l++) {
      if (!**l) { continue; }
      const char *p = NULL, *c = skim_hd_dxcc_cont(*l);
      skim_hd_dxcc_find(*l, &p, NULL);
      printf("%s\t%s\t%s\n", *l, p ? p : "-", *c ? c : "-");
    }
    g_strfreev(lines);
    g_free(text);
    return 0;
  }
  printf("== a call's DXCC (the map's labels and IP-rotator's aliases)\n");
  dx("OK1HRA", "OK");
  dx("OL5Y", "OK");
  dx("DL1ABC", "DL");
  dx("DA0HQ", "DL");
  dx("UA3ABC", "UA/E");
  dx("RA9AB", "UA/AS");
  dx("R0AA", "UA/AS");
  dx("UA2FF", "UA2");
  dx("EW1AB", "EU");
  dx("M0ABC", "G");
  dx("MM0XYZ", "GM");
  dx("2E0AAA", "G");
  dx("EA8AB", "EA8");
  dx("W1AW", "K");
  dx("KL7AB", "KL");
  dx("AH6X", "KH6");
  dx("JA1ABC", "JA");
  dx("OK1HRA/P", "OK");
  /* a portable call's country is its shorter part (Dan, 2026-11-27) */
  dx("F/OK1HRA", "F");
  dx("9A/OK1XYZ", "9A");
  dx("OK1XYZ/9A", "9A");
  dx("DL/OK1XYZ", "DL");
  dx("OK1XYZ/P", "OK");
  dx("W1AW/4", "K");
  /* what only says how it is operated is no country after the call (Dan,
   * 2026-12-22: SM5U/K was the USA); before it a letter is one */
  dx("SM5U/K", "SM");
  dx("K/SM5U", "K");
  dx("F/OK1XYZ/P", "F");
  dx("M/DL1ABC", "G");
  dx("DL1ABC/M", "DL");
  /* MM and AM only after the call are maritime and aeronautical mobile:
   * before it MM is Scotland, AM Spain (Dan, 2026-12-26) */
  dx("MM/OZ2I", "GM");
  dx("MM/LY3X/M", "GM");
  dx("AM/OZ2I", "EA");
  dx("OZ2I/MM", "OZ");
  dx("OZ2I/AM", "OZ");
  dx("OK1XYZ/A", "OK");
  dx("OK1XYZ/B", "OK");
  dx("OK1XYZ/F", "OK");
  dx("OK1XYZ/LH", "OK");
  dx("OK1XYZ/LGT", "OK");
  dx("OK1XYZ/QRPP", "OK");
  dx("OK1XYZ/BCN", "OK");
  dx("OK1XYZ/OE", "OE");
  dx("OK1XYZ/HB0", "HB0");
  dx("W1AW/KH6", "KH6");
  /* where in its own country is no country either (Dan, 2026-12-24:
   * America 250's W1AW/8MI was Japan by 8M, /4FL the Philippines, /7WA
   * Algeria, /1NH none); a digit and one letter, or a part ending in a
   * digit, is still a prefix, and 3DA is eSwatini's label */
  dx("W1AW/1NH", "K");
  dx("W1AW/8MI", "K");
  dx("W1AW/4FL", "K");
  dx("W1AW/7WA", "K");
  dx("W1AW/0NE", "K");
  dx("W1AW/5TX", "K");
  dx("W1AW/9IL", "K");
  dx("W1AW/1NH/P", "K");
  /* … and two letters that are no DXCC's own prefix (Dan, 2027-01-01:
   * EA6AOY/NP was the USA; a call may begin with NP, a country's label it is
   * not): parks, US states, licence upgrades. A label stays a country. */
  dx("EA6AOY/NP", "EA6");
  dx("F8GFA/NP", "F");
  dx("DL8ECA/PK", "DL");
  dx("DU3EA/NC", "DU");
  dx("G0DZB/AE", "G");
  dx("F5JDG/MK", "F");
  dx("HA1DW/CF", "HA");
  dx("EA6AOY/NP/P", "EA6");
  dx("EA6AOY/NP4", "KP4");
  dx("NP/EA6AOY", "K");
  dx("EA6AOY/W6", "K");
  dx("OK1HRA/OE", "OE");
  dx("OK1HRA/PA", "PA");
  dx("DL7GW/HB9", "HB");
  dx("IZ3DVW/9A", "9A");
  /* a part after the call that gives no country leaves the call its own; one
   * before it does not */
  dx("JR2JWI/2K", "JA");
  dx("II2ZME/1I", "I");
  dx("U/K6XX", NULL);
  dx("K3TW/250", "K");
  dx("OK1XYZ/4X", "4X");
  dx("OK1XYZ/3B8", "3B8");
  dx("OK1XYZ/9M6", "9M6");
  dx("OK1XYZ/3DA", "3DA");
  dx("W1AW/KP4", "KP4");
  dx("QQQ", NULL);
  /* a label the call begins with outranks the alias's (2026-12-15): the
   * aliases "K", "F", "VK", "PY", "YU"'s "4O" … had taken these */
  dx("KH6AB", "KH6");
  dx("WH6ABC", "KH6");
  dx("KH7XX", "KH6");
  dx("AH7A", "KH6");
  dx("KH7KA", "KH7K");
  dx("KH0AB", "KH0");
  dx("KH2AB", "KH2");
  dx("KP4AA", "KP4");
  dx("KP3AA", "KP4");
  dx("NP4A", "KP4");
  dx("WP2AB", "KP2");
  dx("KP5X", "KP5");
  dx("KG4AB", "KG4");
  dx("KG4ABC", "K");
  dx("FG5AB", "FG");
  dx("FR5DX", "FR");
  dx("F5ABC", "F");
  dx("TM1A", "F");
  dx("VK9NA", "VK9N");
  dx("VK2AB", "VK");
  dx("PY0FF", "PY0F");
  dx("CE0YAB", "CE0Y");
  dx("HB0X", "HB0");
  dx("HB9X", "HB");
  dx("OH0X", "OH0");
  dx("4O3A", "4O");
  dx("YU1AA", "YU");
  dx("R1FJL", "R1FJ");
  dx("CY0A", "CY0");
  dx("VA3AB", "VE");
  dx("FO/OK1HRA", "FO");
  /* prefixes the map's two files lack (dxcc_more.js; Dan, 2027-01-01) … */
  dx("9W2DCW", "9M2");
  dx("9W6EZ", "9M6");
  dx("9W8ZZK", "9M6");
  dx("BX2AHP", "BV");
  dx("BW9P", "BV9P");
  dx("ZM4T", "ZL");
  dx("ZM7A", "ZL7");
  dx("4K6FO", "4J");
  dx("C4W", "5B");
  dx("UP7L", "UN");
  dx("9Z4Y", "9Y");
  dx("ZR6DM", "ZS");
  dx("3W9T", "XV");
  dx("SW9AA", "SV9");
  dx("U1BD", "UA/E");
  dx("U5WF", "UR");
  dx("4U0ITU", "4U1ITU");
  dx("4U1A", "OE");
  dx("4U1WB", "K");
  dx("T2C", "T2");
  dx("ZM/9A6C", "ZL");
  dx("OK1HRA/4K", "4J");
  /* … and the ones they give to another country (DXCC_FIRST) */
  dx("EC8AQQ", "EA8");
  dx("EA8ABC", "EA8");
  dx("EB6ADS", "EA6");
  dx("EF9A", "EA9");
  dx("EA5RM", "EA");
  dx("CQ3W", "CT3");
  dx("CQ9A", "CT3");
  dx("CR2B", "CU");
  dx("CQ8M", "CU");
  dx("CT1ABC", "CT");
  dx("CR5A", "CT");
  dx("R2FC", "UA2");
  dx("RA2FA", "UA2");
  dx("R2AA", "UA/E");
  dx("RN2A", "UA/E");
  dx("RA9XY", "UA/E");        /* Komi, Perm (F, G, X after 8 or 9): Europe */
  dx("R8FF", "UA/E");
  dx("R9A", "UA/AS");
  dx("UA9SAB", "UA/AS");
  dx("R9XX/0", "UA/E");
  dx("BU2BE", "BV");
  dx("BP0P", "BV");
  dx("BV9P", "BV9P");
  dx("BY1AA", "BY");
  dx("BT1AA", "BY");
  dx("9M8J", "9M6");
  dx("9M4CCH", "9M2");
  dx("AL7T", "KL");
  dx("WL7E", "KL");
  dx("AK1W", "K");
  dx("NN1N", "K");
  dx("GS4AAF", "GM");
  dx("GC4GA", "GW");
  dx("G4AAF", "G");
  dx("M6T", "G");
  dx("SX9C", "SV9");
  dx("SX5P", "SV5");
  dx("SY1AB", "SV");
  dx("5K0A", "HK0A");
  dx("5K3A", "HK");
  dx("HD8R", "HC8");
  dx("OG0C", "OH0");
  dx("OG1A", "OH");
  dx("JD1BOW", "JD1/O");
  dx("PW0F", "PY0F");
  dx("PP0T", "PY0T");
  dx("PY2ZZ", "PY");
  dx("VK9DX", "VK9N");
  dx("VI9X", "VK9X");
  dx("E51A", "E51S");
  dx("FT4XA", "FT5X");
  dx("EC8/OK1HRA", "EA8");
  dx("OK1HRA/CT8", "CU");
  /* … asked last: what had a country keeps it */
  dx("4U1UN", "4U1UN");
  dx("YB1AA", "YB");
  dx("OK1HRA/PK", "OK");
  dx("0AAA", NULL);

  printf("== a call's continent (cont.js)\n");
  ct("OK1HRA", "EU");
  ct("W1AW", "NA");
  ct("PY2AA", "SA");
  ct("ZS6AB", "AF");
  ct("JA1ABC", "AS");
  ct("VK2AB", "OC");
  ct("UA3ABC", "EU");
  ct("RA9AB", "AS");
  ct("TA1AB", "EU");
  ct("TA2AB", "AS");
  ct("5B4AB", "AS");
  ct("9A/OK1XYZ", "EU");
  ct("KH6AB", "OC");
  ct("KP4AA", "NA");
  ct("FR5DX", "AF");
  ct("QQQ", "");
  check("the data's signature: a SHA-256", strlen(skim_hd_dxcc_sig()) == 64);

  printf("== [filter] bad\n");
  {
    SkimHdConfig c;
    GError *err = NULL;
    check("none: everything passes",
          parse(&c, "[bands]\n20m=14045500\n", NULL) && !c.filter_bad && skim_hd_config_call_pass(&c, "UA3ABC"));
    skim_hd_config_clear(&c);

    check("prefixes and calls",
          parse(&c, "[bands]\n20m=14045500\n[filter]\nbad=UA9, ok1abc ,3B8\n", &err) && c.filter_bad &&
          skim_hd_config_filter_on(&c));
    check("  UA9XYZ out", !skim_hd_config_call_pass(&c, "UA9XYZ"));
    check("  UA3XYZ in", skim_hd_config_call_pass(&c, "UA3XYZ"));
    check("  OK1ABC out, any case", !skim_hd_config_call_pass(&c, "ok1abc"));
    check("  OK1ABC/P and DL/OK1ABC out", !skim_hd_config_call_pass(&c, "OK1ABC/P") &&
          !skim_hd_config_call_pass(&c, "DL/OK1ABC"));
    check("  OK1AB in", skim_hd_config_call_pass(&c, "OK1AB"));
    check("  3B8CF out", !skim_hd_config_call_pass(&c, "3B8CF"));
    skim_hd_config_clear(&c);

    check("country names",
          parse(&c, "[bands]\n20m=14045500\n[filter]\nbad=Russia\n", &err) && c.filter_bad_name &&
          !c.filter_bad_pfx);
    check("  European, Asiatic Russia out", !skim_hd_config_call_pass(&c, "RA3ABC") &&
          !skim_hd_config_call_pass(&c, "UA0ABC") && !skim_hd_config_call_pass(&c, "R9DX"));
    check("  Kaliningrad, Franz Josef Land out", !skim_hd_config_call_pass(&c, "UA2FF") &&
          !skim_hd_config_call_pass(&c, "R1FJA"));
    check("  Belarus (Belorussia) out", !skim_hd_config_call_pass(&c, "EW8AB"));
    check("  Ukraine, Czech Republic in", skim_hd_config_call_pass(&c, "UR5AB") &&
          skim_hd_config_call_pass(&c, "OK1HRA"));
    skim_hd_config_clear(&c);

    check("a name's part, a prefix beside it",
          parse(&c, "[bands]\n20m=14045500\n[filter]\nbad=germ, JA\n", &err));
    check("  DL1AB, JA1XYZ out; OK1HRA in", !skim_hd_config_call_pass(&c, "DL1AB") &&
          !skim_hd_config_call_pass(&c, "JA1XYZ") && skim_hd_config_call_pass(&c, "OK1HRA"));
    skim_hd_config_clear(&c);

    check("with the pass filter: both hold",
          parse(&c, "[bands]\n20m=14045500\n[filter]\ncall=OK\nbad=OK1ABC\n", &err) &&
          skim_hd_config_call_pass(&c, "OK1HRA") && !skim_hd_config_call_pass(&c, "OK1ABC") &&
          !skim_hd_config_call_pass(&c, "DL1AB"));
    skim_hd_config_clear(&c);

    g_clear_error(&err);
    check("a token of other characters refused",
          !parse(&c, "[bands]\n20m=14045500\n[filter]\nbad=UA9, R*\n", &err) && err &&
          strstr(err->message, "R*"));
    g_clear_error(&err);
    check("empty tokens and a blank value are nothing",
          parse(&c, "[bands]\n20m=14045500\n[filter]\nbad= , ,\n", &err) && !c.filter_bad);
    skim_hd_config_clear(&c);
  }

  printf("%d of %d checks passed\n", checks - fails, checks);
  return fails ? 1 : 0;
}
