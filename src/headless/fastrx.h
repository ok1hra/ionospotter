/* fastrx.h — Fast RX: the board's low-latency two-antenna receivers, to the
 * browser (docs/FASTRX.md).
 *
 * The fast variant of IonoSpotter's bitstream (ionospotter_rp_122_88_fast:
 * 16 slots + 4 fast receivers) phases IN1 and IN2 in the FPGA and the agent
 * sends each receiver's combined 12 kHz IQ a millisecond at a time (SKRX,
 * rp_stream.h). This hands it to the page that tuned the receiver —
 * /ws/fastrx, web/rx.html — the moment it is in: no blocks, no queue but the
 * main loop's (at G_PRIORITY_HIGH). One socket holds one receiver while it
 * is open; a receiver nobody holds is off on the board.
 *
 * The socket's text messages (form-encoded, as the waterfall's):
 *   f=HZ&mode=gain|null|fixed|a|b&lo=&hi=[&g=DB&ph=DEG]  tune (claims a receiver)
 *   off                                                  give it back
 *   p=N                                                  answered {"type":"pong","p":N}
 * and back: {"type":"hello",…}, {"type":"tuned",…}, {"type":"error","why":…},
 * {"type":"meters",…} (the agent's, ten a second), and binary packets:
 *   u8 6 | u8 rx | u8 flags (bit 0: lost before) | u8 shift | u32 index (LE,
 *   the board's, low 32 bits) | u16 n (LE) | u16 0 | n × { i16 I, i16 Q } (LE)
 * a sample = v · 2^shift / 2²³ of full scale, 12 kHz, TRUE orientation.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>
#include <libsoup/soup.h>

#include "engine/rp_stream.h"

G_BEGIN_DECLS

#define SKIM_HD_FASTRX_RATE 12000

typedef struct _SkimHdFastRx SkimHdFastRx;

SkimHdFastRx *skim_hd_fastrx_new(void);
void          skim_hd_fastrx_free(SkimHdFastRx *f);

/* The source's SKRS started (attach; it takes the stream's fast callback)
 * or is about to be freed (detach). Any thread. */
void          skim_hd_fastrx_attach(SkimHdFastRx *f, SkimRpStream *s);
void          skim_hd_fastrx_detach(SkimHdFastRx *f, SkimRpStream *s);

/* The receivers the board has now (0: none — no fast bitstream, no SKRS)
 * and how many a page holds. Any thread. */
guint         skim_hd_fastrx_receivers(SkimHdFastRx *f);
guint         skim_hd_fastrx_busy(SkimHdFastRx *f);

/* A page's socket (main thread; the hook takes its own reference). */
void          skim_hd_fastrx_add(SkimHdFastRx *f, SoupWebsocketConnection *c, const char *peer);

/* status.json's "fastrx": {"receivers":n,"busy":k,"rate":12000} (a new string). */
char         *skim_hd_fastrx_json(SkimHdFastRx *f);

G_END_DECLS
