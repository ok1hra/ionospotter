/* source.h — where ionospotter's IQ comes from.
 *
 * A source delivers one IQ stream per band, in TRUE spectrum orientation
 * (whatever the wire carries — an RF-inverted HPSDR feed is conjugated
 * inside the source). How it gets there is the source's business: hardware
 * DDCs, a software DDC off one wideband stream, a TCI receiver. The owner
 * sees only bands, blocks and a state.
 *
 * Threading: the iq callback fires on the source's own thread(s); tick(),
 * status() and free() are called from the owner's main loop only.
 *
 * A source never stops the owner. A radio it cannot have (busy, silent) it
 * tries again (the Red Pitaya's: every minute) and says why in status()
 * (why), so the owner keeps serving its page meanwhile. gave_up — no radio
 * ever — makes ionospotter exit with code 3; no source sets it now.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

#include "config.h"

G_BEGIN_DECLS

typedef struct _SkimIqSource SkimIqSource;

/* One IQ block of band (index into the config's bands). */
typedef void (*SkimIqSourceIqCb)(guint band, const float *iq, guint nframes,
                                 double rate, double centre_hz, gpointer user);

/* One block of a phased band (ip=ab, docs/PHASING.md): antenna A's and
 * antenna B's IQ, the same instants (aligned by the agent's epoch and
 * sample index). b = NULL: B is missing for this block (not streaming,
 * busy, no stamps, realigning) — a, the band's own input, goes on alone. */
typedef void (*SkimIqSourceIq2Cb)(guint band, const float *a, const float *b, guint nframes,
                                  double rate, double centre_hz, gpointer user);

/* A worker's band: the hub's station began or stopped transmitting (the
 * frame's SKIM_HD_HUB_F_TX, hub.h) — called on the source's thread just
 * before the first block it changed on goes to iq_cb. */
typedef void (*SkimIqSourceTxCb)(guint band, gboolean tx, gpointer user);

typedef struct {
  gboolean streaming;
  gboolean gave_up;              /* no radio: the owner should stop          */
  const char *why;               /* not streaming: "busy" (another client has
                                  * the radio), "silent" (no radio answers),
                                  * "lost" (the stream went, searching again),
                                  * "search" (starting), "hub" (a worker: the
                                  * hub's IQ is not coming); NULL = streaming */
  char     state[320];           /* one line for the console and the web    */
  char     host[64];             /* the radio streaming now (or the first)  */
  char     host_b[64];           /* … and its IP B, when that streams too   */
  double   ppm;                  /* … its clock correction                  */
  guint64  packets;              /* since start (rate: the owner's delta)   */
  guint64  lost_frames;          /* frames the wire lost, zero-filled       */
  guint64  frames;               /* … of these many that should have come
                                  * (received + lost, every stream; 0 = not
                                  * kept: lost_pct goes by band 0's frames) */
  gboolean restart;              /* the source wants a restart (a worker's
                                  * hub assigned other bands)               */
  char     hub_version[24];      /* a worker: its hub's version (HELLO ver=1;
                                  * "" = an older hub, or not connected yet) */
  gboolean from_share;           /* it streams from an IonoSpotter's shared
                                  * IQ (p1share.h): shared on no further    */
  /* the board, as its agent says it (agent 0.10, rp/agent/boards.h): id
   * (0 = not said: Pavel's server, an older agent), ADC bits and clock */
  guint    board_id, adc_bits, adc_hz;
} SkimIqSourceStatus;

typedef struct {
  void (*start)(SkimIqSource *s);          /* begin (first search now)       */
  void (*tick)(SkimIqSource *s);           /* 1 Hz supervision               */
  void (*status)(SkimIqSource *s, SkimIqSourceStatus *out);
  void (*free)(SkimIqSource *s);           /* stops a stream that is ours    */
  /* Which bands the owner uses now (bit b = band b decodes or is watched).
   * A source that can spare the radio the rest does (SKRS: their slots
   * off, 2026-11-27); NULL or a source that cannot: they keep streaming. */
  void (*set_bands_active)(SkimIqSource *s, guint32 bands);
  /* [rotation]: the bands received from now on; the others take no receiver
   * at all. A radio's stream starts anew with them — no IQ for a moment. */
  void (*set_bands_on)(SkimIqSource *s, guint32 bands);
} SkimIqSourceVtable;

struct _SkimIqSource {
  const SkimIqSourceVtable *vt;
  const SkimHdConfig       *cfg;           /* borrowed, outlives the source  */
  SkimIqSourceIqCb          iq_cb;
  gpointer                  iq_user;
  SkimIqSourceIq2Cb         iq2_cb;        /* phased bands (NULL: their A
                                            * goes to iq_cb)                 */
  SkimIqSourceTxCb          tx_cb;         /* a worker: the hub's PTT (NULL:
                                            * not wanted); user = iq_user    */
};

/* The source [radio] type names; take_over: take the first busy radio when
 * none is idle, on the first start only. */
SkimIqSource *skim_iq_source_new(const SkimHdConfig *cfg, gboolean take_over,
                                 SkimIqSourceIqCb iq_cb, gpointer user);

static inline void skim_iq_source_start(SkimIqSource *s) { s->vt->start(s); }
static inline void skim_iq_source_tick(SkimIqSource *s) { s->vt->tick(s); }
static inline void skim_iq_source_status(SkimIqSource *s, SkimIqSourceStatus *o) {
  s->vt->status(s, o);
}
static inline void skim_iq_source_free(SkimIqSource *s) { if (s) { s->vt->free(s); } }
static inline void skim_iq_source_set_bands_active(SkimIqSource *s, guint32 bands) {
  if (s && s->vt->set_bands_active) { s->vt->set_bands_active(s, bands); }
}
static inline void skim_iq_source_set_bands_on(SkimIqSource *s, guint32 bands) {
  if (s && s->vt->set_bands_on) { s->vt->set_bands_on(s, bands); }
}

/* Fast RX (fastrx.h): the receivers of the fast bitstream go to f while
 * SKRS streams (source_hpsdr_p1.c attaches and detaches it). Once, at start. */
typedef struct _SkimHdFastRx SkimHdFastRx;
void skim_iq_source_set_fastrx(SkimHdFastRx *f);
/* The board the owner knows ([rp] board, or what rp_manage found:
 * rp/agent/boards.h key; NULL = not known): the limits of what its own
 * receiver gives (the 125-MHz boards': 192 kHz at most). */
void skim_iq_source_set_board(const char *key);

/* The implementations (source_hpsdr_p1.c, source_mock.c). */
SkimIqSource *skim_iq_source_hpsdr_p1_new(const SkimHdConfig *cfg, gboolean take_over);

/* The Red Pitayas on the LAN (a 1 s broadcast discovery — what host=auto
 * tries): SkimHpsdrFound, sorted by address; empty when none answered.
 * SKIM_HPSDR_DISCOVER=addr[:port] aims it elsewhere (a gate's fake radio). */
GArray *skim_iq_source_hpsdr_discover(void);
SkimIqSource *skim_iq_source_mock_new(const SkimHdConfig *cfg);

/* A worker's link to its hub (source_hub.c, headless/hub.h). open: find
 * the hub (host=auto: discovery) and say HELLO, retrying for wait_s; the
 * hub's fragment in *fragment (NULL: nothing assigned to this worker). */
typedef struct _SkimHubLink SkimHubLink;
SkimHubLink *skim_hub_link_open(const SkimHdConfig *cfg, guint wait_s, char **fragment,
                                GError **error);
void         skim_hub_link_close(SkimHubLink *l);
const char  *skim_hub_link_desc(const SkimHubLink *l);
/* This process joined its hub by itself (headless_main.c, [hub] join): every
 * HELLO from now on says auto=1, want=<want> and prefer= the bands it runs
 * (none yet: prefer, its own config's bands) — the hub's offered bands. */
void         skim_hub_link_set_helper(guint want, const char *prefer);
/* The worker's source: takes link (NULL: none yet — it keeps looking);
 * fragment = what cfg was built from. cfg, iq_cb and iq_user are set by
 * the caller as skim_iq_source_new() would. */
SkimIqSource *skim_iq_source_hub_new(const SkimHdConfig *cfg, SkimHubLink *link,
                                     const char *fragment);
/* A file from the hub (hub.h "SKFL": its MASTER.SCP, good calls,
 * patt3ch.lst, its own dictionary's days) — the source's thread; what came
 * before the callback was set is handed to it at once, in order. */
typedef void (*SkimHubFileCb)(const char *name, const guint8 *data, gsize len, gpointer user);
void          skim_iq_source_hub_set_file_cb(SkimIqSource *s, SkimHubFileCb cb, gpointer user);
/* A control line from the hub (hub.h "SKCT": PHW, PHP — its page asks of a
 * band this worker decodes) — the source's thread; none before it is set
 * (they are of the moment, not kept). */
typedef void (*SkimHubCtlCb)(const char *line, gpointer user);
void          skim_iq_source_hub_set_ctl_cb(SkimIqSource *s, SkimHubCtlCb cb, gpointer user);
/* A line up to the hub (SPOTX, STAT, STATUS, …); dropped while no link.
 * TRUE: sent whole. Any thread (one line at a time; it may block while the
 * hub reads). */
gboolean      skim_iq_source_hub_send(SkimIqSource *s, const char *line);

G_END_DECLS
