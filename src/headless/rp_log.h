/* rp_log.h — the Red Pitaya's log on this PC (docs/REDPITAYA.md, "The
 * board's log on the PC").
 *
 * The board runs from RAM: its agent's log and the kernel's go with every
 * restart, and why its watchdog restarted it could not be read afterwards
 * (2026-12-28). Agent 0.13 sends each line the moment it is written, as UDP
 * datagrams (the format: rp/agent/ionospotter-rp.c "the log, kept and sent
 * to the PC") to whoever asked over ssh; rp_manage asks with every status.
 *
 * Kept in <state>/rp-log.txt, a line a line of the board's:
 *   <UTC> <run> <seq> <agent | kernel.N> <text>
 * at most SKIM_HD_RP_LOG_MAX bytes, the one before it as rp-log.1.txt. The
 * agent's lines and the kernel's errors (0–3) go to the program's own log
 * too.
 *
 * The socket is bound to this PC's address towards the board alone, and a
 * datagram without this run's token (128 random bits, handed over by ssh) is
 * dropped unread.
 *
 * Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_HD_RP_LOG_MAX (1024 * 1024)

typedef struct _SkimHdRpLog SkimHdRpLog;

/* dir: <state>/ionospotter. The file's last line says where to go on. */
SkimHdRpLog *skim_hd_rp_log_new(const char *dir);
void         skim_hd_rp_log_free(SkimHdRpLog *l);

/* What the board's agent is to be told — "log IP PORT TOKEN RUN SEQ" for its
 * `ctl` — so that the lines after the last one here come: opens the socket
 * towards host (an IPv4 address) the first time, and anew when this PC's
 * address changed. NULL: no way there. */
char        *skim_hd_rp_log_ask(SkimHdRpLog *l, const char *host);

/* A datagram as it came (the thread's own; the gate's too). TRUE = ours. */
gboolean     skim_hd_rp_log_take(SkimHdRpLog *l, const char *data, gsize len);

G_END_DECLS
