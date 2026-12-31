/* ntpd.h — an NTP server for the home network whose time is the long-wave
 * transmitters' ([ntp], docs/NTP.md): the averaged clock of timesig.h, never
 * this computer's own, which it neither reads for the time nor sets.
 *
 * It answers one kind of packet — a client's question (mode 3) — with one of
 * the same length, only to the private networks, only so many a second from one
 * address. No control or monitoring queries: what NTP servers were abused for.
 * While the clock does not run it says so (LI 3, stratum 0), and a client goes
 * to its other servers.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define SKIM_NTP_LEN 48u                /* the packet with no extensions          */

typedef struct {                        /* the clock at a raw time (timesig.h)    */
  gboolean on;
  gboolean leap;                        /* today ends with a leap second          */
  double   utc_us;                      /* UTC, unix µs                           */
  double   disp_us;                     /* how far off it may be: the root dispersion */
  double   ref_us;                      /* the newest minute measured, UTC        */
  char     refid[5];                    /* RFC 5905's: "DCF", "MSF", "TDF" …      */
} SkimNtpTime;

/* Called on the server's own thread. */
typedef void (*SkimNtpClock)(gint64 raw_us, SkimNtpTime *o, gpointer user);

typedef struct {
  guint16      port;
  gboolean     this_pc;                 /* the test signal: this computer alone is answered */
  SkimNtpClock clock;
  gpointer     user;
} SkimHdNtpdConfig;

typedef struct _SkimHdNtpd SkimHdNtpd;

/* Its thread starts; a port that cannot be had is asked for again every
 * minute, why in the JSON. */
SkimHdNtpd *skim_hd_ntpd_new(const SkimHdNtpdConfig *cfg);
void        skim_hd_ntpd_free(SkimHdNtpd *n);
/* {"on":true,"port":…,"up":…,"why":…,"synced":…,"clients":N,"asked":…,"refused":…};
 * list: each client's address too (the manager's). NULL n: {"on":false}. */
char       *skim_hd_ntpd_json(SkimHdNtpd *n, gboolean list);

/* The port was refused for want of a right: the command that gives it once, as
 * root, for this very process (g_free); NULL = it is not that. */
char       *skim_hd_ntpd_grant(SkimHdNtpd *n);
/* … the command by the text of /proc/self/cgroup: a system service gets the
 * capability in a drop-in of its unit and a restart; anything else (a user's
 * service, a terminal) cannot be given one and gets the computer's lowest free
 * port set to this one. NULL = the port needs no right. */
char       *skim_ntp_grant_command(guint port, const char *cgroup);

/* The answer to q (n bytes), t the clock when it came (rx) and tx_us UTC when
 * the answer goes; FALSE = no question to answer. */
gboolean    skim_ntp_answer(const guint8 *q, gsize n, const SkimNtpTime *rx, double tx_us, guint8 out[SKIM_NTP_LEN]);

G_END_DECLS
