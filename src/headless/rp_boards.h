/* rp_boards.h — the boards on the PC's side (docs/BOARDS.md): the table is
 * the agent's (rp/agent/boards.h, one source for both), this adds what the
 * PC needs around it — where this build keeps each board's bitstream, what
 * the board's own receiver is called, how sure a detection is, the table
 * for the page (/api/redpitaya "boards").
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

#include "../../rp/agent/boards.h"

G_BEGIN_DECLS

/* The board for a config value ("" / NULL / "auto" = none: detect). */
const SkBoard *skim_hd_rp_board_by_key(const char *key);

/* The environment variable that names a board's bitstream for the gates
 * (SKIM_RP_BIT_125_14, …_FAST); the 122-16 keeps SKIM_RP_BIT and
 * SKIM_RP_BIT_FAST of before. */
char *skim_hd_rp_board_bit_env(const SkBoard *b, gboolean fast);

/* What streams on the board when IonoSpotter's agent does not: for people. */
const char *skim_hd_rp_board_stock_name(const SkBoard *b);

/* The board's stock app among the card's apps (a NULL-terminated list of
 * the directory names found), NULL = none of its names is there. */
const char *skim_hd_rp_board_stock_app(const SkBoard *b, const char *const *apps);

/* Every name any board's stock app has (for the probe's script),
 * NULL-terminated; g_strfreev it. */
char **skim_hd_rp_board_all_stock_apps(void);

/* The table for the page: [{"key","name","zynq","adc_hz","adc_bits","f_max",
 * "stock","stock_rate_max","slots","fast","fast_slots","bit","bit_fast","fs_dbm",
 * "inputs","stock_name"}…] — stock_name: the board's own receiver, null
 * where it has none. */
char *skim_hd_rp_boards_json(void);

G_END_DECLS
