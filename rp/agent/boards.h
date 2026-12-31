/* rp/agent/boards.h — the boards IonoSpotter runs (docs/BOARDS.md), one
 * table for the agent on the board (rp/agent/ionospotter-rp.c) and the PC
 * (src/headless/rp_boards.c). The ids are the bitstream's (status word 8,
 * fpga/boards/README.md), the agent's discovery reply and its `ctl status`:
 * never renumber one. Plain C, no library: it builds static for armhf.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#ifndef SK_BOARDS_H
#define SK_BOARDS_H

#include <string.h>

/* The agent's version, for the PC too: a board with an older one is brought
 * to this one after IonoSpotter's own upgrade ([rp] auto_update). It goes up
 * with every change of the agent, of what start.sh does and of a bitstream —
 * nothing else tells a board that something newer is there. */
#define SK_AGENT_MAJOR 0
#define SK_AGENT_MINOR 15

enum {
  SK_BOARD_UNKNOWN = 0,
  SK_BOARD_122_16 = 1,       /* STEMlab 122.88-16 SDR                         */
  SK_BOARD_125_14 = 2,       /* STEMlab 125-14 (Zynq-7010, Gen 1 and 2)       */
  SK_BOARD_125_14_Z20 = 3,   /* STEMlab 125-14 Z7020                          */
  SK_BOARD_TRX_DUO = 4,      /* TRX-duo (Red Pitaya-compatible)               */
  SK_BOARD_N = 5
};

/* what the board's own image streams with, and what the agent does there */
enum {
  SK_STOCK_NONE = 0,         /* no HPSDR receiver for it (125-14 Z7020)        */
  SK_STOCK_P1_122 = 1,       /* Pavel Demin's 122.88 receiver: two IPs, 16
                                DDCs — the agent replaces its servers          */
  SK_STOCK_P1_125 = 2        /* the 125-MHz receiver (Pavel's sdr_receiver_hpsdr,
                                fventuri's _trx_duo / _125M): one IP, 8 DDCs,
                                48/96/192 kHz — its server stays, the agent
                                only watches (--fpga none)                     */
};

typedef struct {
  int         id;
  const char *key;           /* [rp] board, --board, status "key"            */
  const char *name;          /* for people                                    */
  int         zynq;          /* 10 = xc7z010, 20 = xc7z020                    */
  unsigned    adc_hz;
  int         adc_bits;
  int         stock;         /* SK_STOCK_*                                    */
  unsigned    stock_rate_max;/* the stock receiver's top rate (0 = none)      */
  const char *stock_apps;    /* its app under /media/mmcblk0p1/apps, every
                                name an image can give it, ':' between        */
  int         slots;         /* IonoSpotter's bitstream: band slots           */
  int         fast;          /* … its fast variant's receivers (0 = none)     */
  int         fast_slots;    /* … and the band slots beside them (0 on a
                                Zynq-7010: its fast receivers alone)          */
  const char *bit;           /* its file (fpga/bin, the card's apps dir)      */
  const char *bit_fast;      /* the fast variant's (NULL = none)              */
  double      fs_dbm;        /* full scale at the input, dBm into 50 Ω: the
                                S-meter's default ([rp] fs_dbm overrides)     */
} SkBoard;

/* fs_dbm: the 122-16's +10 is the page's value since 2026-11 (SM_CAL), not
 * measured — the Red Pitaya profile's 0.25 V would make it −2 (BOARDS.md
 * "Levels"); the 125-14's is 1 V at LV into a 50-Ω termination; the
 * TRX-duo's the seller's −2 dBm. Each to be checked with a generator. */
static const SkBoard sk_boards[SK_BOARD_N] = {
  { SK_BOARD_UNKNOWN, "", "unknown board", 0, 0, 0, SK_STOCK_NONE, 0, "", 0, 0, 0, NULL, NULL, 10.0 },
  { SK_BOARD_122_16, "122-16", "STEMlab 122.88-16 SDR", 20, 122880000u, 16, SK_STOCK_P1_122, 384000u,
    "sdr_receiver_hpsdr_122_88:sdr_receiver_hpsdr_122M88", 24, 4, 16,
    "ionospotter_rp_122_88.bit", "ionospotter_rp_122_88_fast.bit", 10.0 },
  { SK_BOARD_125_14, "125-14", "STEMlab 125-14", 10, 125000000u, 14, SK_STOCK_P1_125, 192000u,
    "sdr_receiver_hpsdr:sdr_receiver_hpsdr_125M", 8, 4, 0,
    "ionospotter_rp_125_14.bit", "ionospotter_rp_125_14_fast.bit", 10.0 },
  { SK_BOARD_125_14_Z20, "125-14-z20", "STEMlab 125-14 Z7020", 20, 125000000u, 14, SK_STOCK_NONE, 0,
    "", 24, 4, 16,
    "ionospotter_rp_125_14_z20.bit", "ionospotter_rp_125_14_z20_fast.bit", 10.0 },
  { SK_BOARD_TRX_DUO, "trx-duo", "TRX-duo (Red Pitaya-compatible)", 10, 125000000u, 16, SK_STOCK_P1_125, 192000u,
    "sdr_receiver_hpsdr_trx_duo:sdr_receiver_hpsdr_125M:sdr_receiver_hpsdr", 8, 4, 0,
    "ionospotter_rp_trx_duo.bit", "ionospotter_rp_trx_duo_fast.bit", -2.0 },
};

static inline const SkBoard *sk_board(int id) {
  return id > 0 && id < SK_BOARD_N ? &sk_boards[id] : &sk_boards[0];
}

static inline const SkBoard *sk_board_by_key(const char *key) {
  for (int i = 1; key && i < SK_BOARD_N; i++) {
    if (strcmp(sk_boards[i].key, key) == 0) { return &sk_boards[i]; }
  }
  return NULL;
}

/* The Zynq's device code (SLCR PSS_IDCODE bits 16:12) → 10 / 20 (0 = other). */
static inline int sk_zynq_of_idcode(unsigned idcode) {
  const unsigned dev = (idcode >> 12) & 0x1f;
  return dev == 2 ? 10 : dev == 7 ? 20 : 0;
}

/* The board from what the card says (docs/BOARDS.md "Telling the boards
 * apart"): the Zynq (10 / 20, 0 = not known), the EEPROM's hw_rev ("" =
 * none), whether the card is a TRX-duo image: trx_hint 1 = hostname
 * trx-duo or trx-duo.apkovl (weak — fventuri's combined image says trx-duo
 * on a 122-16 too), 2 = an app named *_trx_duo (fventuri's TRX-duo-only
 * image, <= v0.6.5). A TRX-duo's EEPROM may carry a STEMlab 125-14's whole
 * environment (Dan's, 2026-12-13: hw_rev STEM_125-14_v1.1, a Red Pitaya
 * MAC), so on a Zynq-7010 hint 2 outweighs a 125-14 hw_rev. *why gets how
 * sure: "hw_rev" (a Red Pitaya's, agreeing with the Zynq), "zynq" (a 7z010
 * without a Red Pitaya hw_rev, a TRX-duo image — the TRX-duo), "image" (a
 * 125-14 hw_rev on a card of TRX-duo apps — the TRX-duo), "guess" (to be
 * confirmed by the manager: no hw_rev and nothing else to go by),
 * "conflict" (hw_rev and the Zynq disagree: the Zynq wins), "unsupported"
 * (a Red Pitaya model this does not run: LL, TI, 4-Input, 125-10, 250-12,
 * 65-16). */
static inline int sk_board_detect(int zynq, const char *hw_rev, int trx_hint, const char **why) {
  const char *w = "guess";
  int id = SK_BOARD_UNKNOWN;
  const int rp = hw_rev && strncmp(hw_rev, "STEM_", 5) == 0;
  if (rp && strstr(hw_rev, "122-16")) {
    id = SK_BOARD_122_16;
    w = "hw_rev";
  } else if (rp && strncmp(hw_rev, "STEM_125-14", 11) == 0) {
    if (strstr(hw_rev, "_LL") || strstr(hw_rev, "_TI") || strstr(hw_rev, "4IN") || strstr(hw_rev, "4ADC")) {
      if (why) { *why = "unsupported"; }
      return SK_BOARD_UNKNOWN;
    }
    id = strstr(hw_rev, "Z7020") ? SK_BOARD_125_14_Z20 : SK_BOARD_125_14;
    w = "hw_rev";
    if (id == SK_BOARD_125_14 && trx_hint >= 2 && zynq != 20) {
      if (why) { *why = "image"; }
      return SK_BOARD_TRX_DUO;
    }
  } else if (rp) {
    if (why) { *why = "unsupported"; }
    return SK_BOARD_UNKNOWN;
  }
  if (id != SK_BOARD_UNKNOWN && zynq && sk_boards[id].zynq != zynq) {
    /* the EEPROM says one model, the silicon another: the silicon is right
     * about the part; the clock follows it */
    id = zynq == 10 ? SK_BOARD_125_14 : SK_BOARD_122_16;
    w = "conflict";
  } else if (id == SK_BOARD_UNKNOWN) {
    if (zynq == 10) {
      id = SK_BOARD_TRX_DUO;          /* a 7z010 without a Red Pitaya hw_rev */
      w = trx_hint ? "zynq" : "guess";
    } else if (zynq == 20) {
      id = SK_BOARD_122_16;           /* the 7z020 board IonoSpotter ran first */
      w = "guess";
    }
  }
  if (why) { *why = w; }
  return id;
}

#endif
