/* digi_hist.h — what decoding a phased band's digital modes on both
 * antennas gave, kept in time (Statistics → Phasing's FT8 / FT4 and JS8
 * tables; docs/PHASING.md, "FT8/FT4 on both antennas").
 *
 * Merged decoding ([phase] digital = merged) decodes each cycle of a dial
 * on the band's combination and on each antenna; a cycle all three decoded
 * is counted — its messages by who decoded them (the index = the
 * decoder's src bits: 1 the combination, 2 A, 4 B, their sums), and of
 * those both antennas decoded B's SNR less A's. Until 2026-12-08 those
 * counts lived in memory from the start and a restart emptied the tables
 * (Dan); now each cycle goes into a row of its UTC minute (7 days) and of
 * its quarter hour (90 days), FT8 + FT4 as one mode and JS8 (every
 * submode) as the other, and the page reads them over Statistics' range.
 *
 * The file (<state>/digi-<band>.bin, ≈ 1.8 MB) is held open and a row is
 * written in place whenever a cycle adds to it, so a crash loses nothing
 * counted. A file of another layout is set aside (.old) for a new one.
 *
 * Threading: any thread (the decoders' threads add, the main loop reads);
 * one lock an object.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef enum { SKIM_DIGI_HIST_FT8 = 0, SKIM_DIGI_HIST_JS8 = 1, SKIM_DIGI_HIST_NMODE = 2 } SkimDigiHistMode;

typedef struct _SkimDigiHist SkimDigiHist;

/* The history of band (its name) in dir; NULL when the file cannot be made. */
SkimDigiHist *skim_digi_hist_open(const char *dir, const char *band);
void          skim_digi_hist_free(SkimDigiHist *h);

/* A cycle all three streams decoded, of mode, that started at start_ms
 * (UTC): n[k] its messages by who decoded them (k = the src bits, 1…7;
 * n[0] is ignored); snr_ba_db B's SNR less A's over snr_n messages both
 * antennas decoded (NAN or snr_n 0: none). */
void skim_digi_hist_add(SkimDigiHist *h, SkimDigiHistMode mode, gint64 start_ms,
                        const guint n[8], double snr_ba_db, guint snr_n);

/* The sums over [end_s − hours·3600, end_s]: minute rows up to 168 h,
 * quarter-hour rows beyond (the window of phase_hist.h). */
typedef struct {
  guint64 cycles;
  guint64 n[8];          /* messages by who decoded them                */
  double  snr_ba_db;     /* the mean over the messages both decoded; NAN */
  guint64 snr_n;
  gint64  first_s;       /* the first row that counted a cycle (0: none) */
} SkimDigiHistSum;
void skim_digi_hist_window(SkimDigiHist *h, gint64 end_s, guint hours,
                           SkimDigiHistSum out[SKIM_DIGI_HIST_NMODE]);

G_END_DECLS
