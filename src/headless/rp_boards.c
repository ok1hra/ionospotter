/* rp_boards.c — the boards on the PC's side (rp_boards.h).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "rp_boards.h"

#include <string.h>

#include "json.h"

const SkBoard *skim_hd_rp_board_by_key(const char *key) {
  if (!key || !*key || strcmp(key, "auto") == 0) { return NULL; }
  return sk_board_by_key(key);
}

char *skim_hd_rp_board_bit_env(const SkBoard *b, gboolean fast) {
  if (b->id == SK_BOARD_122_16) { return g_strdup(fast ? "SKIM_RP_BIT_FAST" : "SKIM_RP_BIT"); }
  char *k = g_ascii_strup(b->key, -1);
  g_strdelimit(k, "-", '_');
  char *e = g_strdup_printf("SKIM_RP_BIT_%s%s", k, fast ? "_FAST" : "");
  g_free(k);
  return e;
}

const char *skim_hd_rp_board_stock_name(const SkBoard *b) {
  switch (b->id) {
  case SK_BOARD_122_16: return "Pavel Demin's servers";
  case SK_BOARD_125_14: return "Pavel Demin's sdr_receiver_hpsdr";
  case SK_BOARD_TRX_DUO: return "the TRX-duo image's HPSDR receiver";
  default: return "the board's own receiver";
  }
}

const char *skim_hd_rp_board_stock_app(const SkBoard *b, const char *const *apps) {
  if (!b->stock_apps || !*b->stock_apps || !apps) { return NULL; }
  /* in the board's order: its own name first (a TRX-duo card with Pavel's
   * plain receiver beside fventuri's takes fventuri's) */
  char **names = g_strsplit(b->stock_apps, ":", -1);
  const char *found = NULL;
  for (char **n = names; *n && !found; n++) {
    for (const char *const *a = apps; *a && !found; a++) {
      if (strcmp(*a, *n) == 0) { found = *a; }
    }
  }
  g_strfreev(names);
  return found;
}

char **skim_hd_rp_board_all_stock_apps(void) {
  GPtrArray *all = g_ptr_array_new();
  for (int i = 1; i < SK_BOARD_N; i++) {
    char **names = g_strsplit(sk_boards[i].stock_apps, ":", -1);
    for (char **n = names; *n; n++) {
      gboolean dup = !**n;
      for (guint k = 0; k < all->len && !dup; k++) { dup = strcmp(all->pdata[k], *n) == 0; }
      if (!dup) { g_ptr_array_add(all, g_strdup(*n)); }
    }
    g_strfreev(names);
  }
  g_ptr_array_add(all, NULL);
  return (char **)g_ptr_array_free(all, FALSE);
}

/* What the inputs are, where it matters to the manager (Settings). */
static const char *inputs_note(const SkBoard *b) {
  switch (b->id) {
  case SK_BOARD_125_14:
  case SK_BOARD_125_14_Z20:
    return "IN1/IN2 are 1 MΩ inputs with an LV/HV jumper: set LV and terminate each in 50 Ω for an antenna";
  case SK_BOARD_TRX_DUO: return "RX1/RX2, 50 Ω";
  default: return "IN1/IN2, 50 Ω";
  }
}

/* How far IonoSpotter has been on the board itself (docs/BOARDS.md "Live
 * checks"): "board" = run on a real one, "sim" = simulation, synthesis and
 * timing only (the setup guide says so beside the board's name). */
static const char *checked_on(const SkBoard *b) {
  return b->id == SK_BOARD_122_16 || b->id == SK_BOARD_TRX_DUO ? "board" : "sim";
}

static void str_or_null(GString *o, const char *k, const char *v) {
  g_string_append_printf(o, ",\"%s\":", k);
  if (!v) {
    g_string_append(o, "null");
    return;
  }
  g_string_append_c(o, '"');
  skim_json_append(o, v);
  g_string_append_c(o, '"');
}

char *skim_hd_rp_boards_json(void) {
  static const char *stock[] = { "none", "p1-122", "p1-125" };
  GString *o = g_string_new("[");
  for (int i = 1; i < SK_BOARD_N; i++) {
    const SkBoard *b = &sk_boards[i];
    char fs[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(fs, sizeof(fs), "%.1f", b->fs_dbm);
    g_string_append_printf(o, "%s{\"key\":\"%s\"", i > 1 ? "," : "", b->key);
    str_or_null(o, "name", b->name);
    g_string_append_printf(o,
                           ",\"zynq\":%d,\"adc_hz\":%u,\"adc_bits\":%d,\"f_max\":%u,\"stock\":\"%s\","
                           "\"stock_rate_max\":%u,\"slots\":%d,\"fast\":%d,\"fast_slots\":%d",
                           b->zynq, b->adc_hz, b->adc_bits, b->adc_hz / 2, stock[b->stock],
                           b->stock_rate_max, b->slots, b->fast, b->fast_slots);
    str_or_null(o, "bit", b->bit);
    str_or_null(o, "bit_fast", b->bit_fast);
    g_string_append_printf(o, ",\"fs_dbm\":%s", fs);
    str_or_null(o, "inputs", inputs_note(b));
    str_or_null(o, "stock_name", b->stock != SK_STOCK_NONE ? skim_hd_rp_board_stock_name(b) : NULL);
    str_or_null(o, "checked", checked_on(b));
    /* the TRX-duo's XADC reads 0 on every channel (BOARDS.md): no FPGA temperature */
    g_string_append_printf(o, ",\"fpga_temp\":%s", b->id == SK_BOARD_TRX_DUO ? "false" : "true");
    g_string_append_c(o, '}');
  }
  g_string_append_c(o, ']');
  return g_string_free(o, FALSE);
}
