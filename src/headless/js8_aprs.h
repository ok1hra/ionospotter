/* js8_aprs — JS8's @APRSIS messages put together for the igate (igate.h).
 *
 * A station sends "@APRSIS GRID JO70FD" or "@APRSIS CMD :OK1ABC   :text" as
 * one transmission: a directed frame (from, @APRSIS, the command; or a
 * compound sender's pair) and the data frames that follow in the next
 * periods, the last one marked. This collects them a channel (dial,
 * submode, the frequency within 5 Hz — WIFILT's ActivityStore), reads the
 * data frames' text (js8_unpack's Huffman / JSC), and hands on a message
 * only once it is WHOLE: its first and last frame and every period between
 * (a frame lost = the message dropped — a cut "JN89HK" reads as "JN89", a
 * cut text as another text), the CMD's checksum16 right, the sender's frame
 * trusted (js8.c: a clean frame, or a deep one confirmed). A channel no
 * frame came to for 4 periods is dropped (WIFILT's REASSEMBLY_TIMEOUT).
 *
 * Not thread-safe: js8.c calls it under its lock. GLib only. */
#ifndef SKIM_JS8_APRS_H
#define SKIM_JS8_APRS_H

#include <glib.h>

#include "js8_unpack.h"

G_BEGIN_DECLS

typedef struct {
  char   from[20];       /* the sender, as the directed frame names it       */
  char   cmd[8];         /* "GRID" or "CMD"                                   */
  char   payload[256];   /* after the command, trimmed; CMD without its checksum */
  double df;             /* the audio frequency of its first frame, Hz        */
  int    snr;            /* its last frame's                                  */
  guint  dial, sub;
  gint64 t_ms;           /* its last frame's period start                     */
} SkimJs8AprsMsg;

typedef struct _SkimJs8Aprs SkimJs8Aprs;

/* jsc: the JSC dictionary (NULL = JSC frames cannot be read: a message with
 * one is dropped); it must outlive this. */
SkimJs8Aprs *skim_js8_aprs_new(const SkimJs8Jsc *jsc);
void         skim_js8_aprs_free(SkimJs8Aprs *a);

/* One decoded frame of a dial (any order within a few periods): period_ms
 * its submode's, t_ms its period's start, f its unpacked frame (from filled
 * for a compound-directed one by the caller), trusted = its sender may be
 * believed. A message it completes is appended to out (SkimJs8AprsMsg). */
void skim_js8_aprs_frame(SkimJs8Aprs *a, guint dial, guint sub, gint64 period_ms, gint64 t_ms, double df,
                         int snr, const char *raw, int type, const SkimJs8Frame *f, gboolean trusted,
                         GArray *out);

/* Channels with no frame since 4 periods before now_ms dropped; returns how
 * many (the incomplete ones). */
guint skim_js8_aprs_expire(SkimJs8Aprs *a, gint64 now_ms);

/* how many messages were dropped and why, since the start */
typedef struct { guint64 whole, gap, checksum, untrusted, nojsc, expired; } SkimJs8AprsCounts;
void skim_js8_aprs_counts(const SkimJs8Aprs *a, SkimJs8AprsCounts *c);

G_END_DECLS

#endif
