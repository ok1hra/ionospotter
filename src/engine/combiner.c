/* combiner.c — see combiner.h.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include "combiner.h"
#include "phase2x2.h"

#include <complex.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Diagonal loading: keeps a near-singular R_n (one overwhelming interferer,
 * or B a copy of A) from blowing the weight up. 0.2 % of each antenna's
 * own noise (the same as 0.1 % of the trace where they are alike — but an
 * antenna whose floor lies 30 dB under the other's is not loaded with the
 * other's noise: that halved its weight): at 30 dB INR it costs ~1 dB of
 * null depth (1 % cost ~4 dB). */
#define LOADING        1e-3
#define LOAD(r) do { (r).r11 *= 1.0 + 2.0 * LOADING; (r).r22 *= 1.0 + 2.0 * LOADING; } while (0)
/* A tick's gated samples must add up to this before R_s learns from it. */
#define MIN_GATED_S    0.1
/* R_s − R_n's principal eigenvalue must reach this share of the noise per
 * antenna before its eigenvector steers (else: layer 1, e_A). */
#define MIN_SIG_REL    0.1
/* A channel's tick power over its group's quiet channels' (the same
 * tick) for its gated samples to teach R_s: a keyed station 6 dB over the
 * floor in its marks holds about 2.5 on average. */
#define STAND_OUT      2.0
/* Below this coherence of its group, a channel's weights take the noise
 * as independent between the antennas (r12 = 0: MVDR becomes MRC, the
 * canceller becomes A): a diffuse noise from every direction leaves a
 * weak group correlation whose phase fits no single channel, and
 * "cancelling" it only adds B's noise (rp-f08908, 80 m, 2026-11-26: the
 * floor 0.6 dB up, the stations 2 dB down against MRC). 0.3 = D_max
 * 1.5 dB, about what the estimates' noise eats. */
#define COH_MIN        0.3     /* (on the average and on the last tick)   */
/* The weight is "mostly the reference antenna" while that component holds
 * this share of |w|²: below it drop_db is not defined (the output is the
 * other antenna, turned). */
#define MIN_A_SHARE    0.05
/* The gate and STAND_OUT on both antennas together: this × the
 * one-antenna threshold on the sum of the two whitened powers. 1.5 is as
 * rare in noise alone as the one-antenna test (6 dB: 1.9 % of the samples
 * each), and takes a station that is 3 dB on each antenna. */
#define SUM_REL        1.5
/* AUTO: a group's noise is one source (its correlation used: MVDR, a null)
 * once its coherence held COH_ON for COH_ON_S, until it falls under
 * COH_MIN. The diffuse noise's correlation wanders past 0.3 for a second
 * (80 m, 2026-12-05: |γ|² 0.31 — MVDR 3.4 dB under the better antenna); an
 * interferer that comes and goes by the quarter minute (40 m, 7053–7077,
 * 2026-11-26) is over 0.4 while it is there. Counted in what was decoded
 * (tools/phase-calls-bench.sh, eight pairs of 3 min, FT8 messages / CW v4
 * calls): 0.5 for 10 s 1253 / 35, 0.5 for 2 s 1265 / 35, 0.4 for 2 s
 * 1276 / 36 — MRC 1264 / 35, MVDR 1275 / 37, antenna A alone 1254 / 36. */
#define COH_ON         0.4
#define COH_ON_S       2.0
/* The reference antenna: the median of the held stations' power on B
 * against A is averaged over REF_TC_S, taught by updates that hold
 * REF_MIN_N stations, used after REF_MIN_S of them; a group changes its
 * reference only past REF_HYST_DB either way. A group that holds
 * REF_MIN_N stations itself goes by its own (an FT8 window: 30 m,
 * 2026-11-26 — the band's CW stations alike on both antennas, its FT8
 * window 40 messages on B against 27 on A), until REF_IDLE_S without. */
#define REF_TC_S       30.0
#define REF_MIN_N      3
#define REF_MIN_S      10.0
#define REF_HYST_DB    1.0
#define REF_IDLE_S     600.0
/* Measured: the powers in marks and spaces averaged over MEAS_TC_S, told
 * after MEAS_MIN_S of marks, and only where the best of A, B and the
 * output reaches MEAS_MIN_SNR ((mark − space) / space, −6 dB) — below it
 * the ratio of two near-zero numbers. MEAS_EPS: the least an SNR counts as. */
#define MEAS_TC_S      10.0
#define MEAS_MIN_S     1.0
#define MEAS_MIN_SPACE_S 0.5
#define MEAS_MIN_SNR   0.25
#define MEAS_EPS       0.02
/* … and a gain over what the best one weight gives on the same marks and
 * spaces by more than this is no measurement (split_ok). The truth bench,
 * 2026-12-13: a spot on 160 m read +16.6 dB where its transmission had
 * −9.0 — neither antenna's marks stood over the noise of the seconds
 * around, both SNRs fell to MEAS_EPS and the output's became the "gain". */
#define MEAS_OVER_DB   1.0
/* The measured noise is not every space: the channel filter rings past a
 * key-up, and the decoder calls those samples a space already — at 15 dB
 * (2500 Hz) that leak is several times the noise, in the output more than
 * in one antenna, and every measured SNR ends at mark / leak: the gain read
 * +1.1 dB where it was +3.0 (phase_test "measured"). So a space counts
 * for the noise only while its power (each antenna against its own noise,
 * summed) is within SPACE_TRIM × the running mean of the spaces that
 * counted; the mean follows a sample no further than SPACE_CLIP × itself,
 * so a rise of the channel's own noise is followed in a second and a leak
 * is not. In noise alone 0.5 % of the samples fall out (the same samples
 * of A, B and the output). Fewer than a quarter left: every space, as
 * before. */
#define SPACE_TRIM     4.0
#define SPACE_CLIP     2.0
#define SPACE_TC_S     0.5
/* The keyed measurement: a tick with marks or spaces of the channel's
 * decoder is an entry (their sums: A's and B's covariance and the output's
 * power, in the marks and in the spaces that count), NTICK of them kept —
 * what a spot reads over its own word, the page over MEAS_TC_S, the
 * candidates over tc2. A space counts only SPACE_GUARD_S after the last
 * sample that was none and as long before the next: the channel filter's
 * ringing past a key-up and the decoder's own late or early edge
 * (docs/PHASING.md, "The keyed measurement"). */
#define NTICK          32
#define SPACE_GUARD_S  0.020
#define MAXGUARD       16
/* The candidates' contest: what each of the last update's weights — A
 * alone, B alone, layer 1's, the keyed window's without and with the
 * noise's correlation — gave on the marks and spaces that came AFTER it,
 * summed with SCORE_TC_S, told after SCORE_MIN_S of marks and of spaces.
 * The channel changes to another candidate only where that one measured
 * SCORE_HYST better. */
#define SCORE_TC_S     4.0
#define SCORE_MIN_S    0.4
#define SCORE_HYST     1.0715  /* 0.3 dB */
/* A group's quiet channels together this many times over their averaged
 * noise (on both antennas, each against its own: the sum over 2 ×) are a
 * broadband pulse — a spark, a click of the mains — and that tick does not
 * teach the group's noise or its coherence, up to PULSE_MAX_S of them in a
 * row: a noise that stays is the noise. 160 and 80 m, 2026-11-26: a pulse
 * every 8–20 s, 0.5 s long, 15–20 dB over the floor on both antennas
 * alike: it lifted the group's coherence over COH_ON for seconds, Auto
 * put a null on it, and K4PN went 9 dB under the better antenna for his
 * call (with this −6.8: the rest is the channel's weight, made for the
 * station before him). The truth bench, ten short pairs, 631
 * transmissions (2026-12-14): median +0.67 dB either way, mean +0.69 →
 * +0.71, under −1 dB 5.7 → 4.9 %; 160 m under −0.5 dB 15 → 8 %. Tried and
 * not taken: holding a keyed channel's layer-1 weight until a new one that
 * points elsewhere measured better (as the contest's candidates) — under
 * −3 dB 3.3 → 4.0 %, median +0.63: the weight held was more often the
 * stale one (another station's) than the new one was wrong. */
#define PULSE_REL      4.0     /* 6 dB */
#define PULSE_MAX_S    3.0
/* A window of the channel's keying (a spot's own word) is told after this
 * much of marks; its noise is the channel's key-up of the window and of as
 * much around it as gives KEYED_NOISE_S, told from KEYED_MIN_NOISE_S. */
#define KEYED_MIN_MARK_S   0.25
/* … and reaches for the same station's other marks: a tick whose signal
 * (both antennas, each over its own noise) is KEYED_SAME_SNR or more and
 * lies by KEYED_SAME of its power along the window's signature. */
#define KEYED_SAME         0.85
#define KEYED_SAME_SNR     1.0
#define KEYED_NOISE_S      1.5
#define KEYED_MIN_NOISE_S  0.5
/* The keyed window teaches a weight after this much of marks and of spaces. */
#define L2_MIN_S       0.3
/* A new weight is reached RAMP_S after its update where it points
 * elsewhere (|w_oldᴴ·w_new|² / (|w_old|²·|w_new|²) under RAMP_SAME), and
 * over the whole tick where it is the same weight retouched: a
 * transmission is a few seconds, and a new weight only half there for its
 * first second gives half of it away — while the same weight's update to
 * update jitter, let through in 0.25 s, is lost on every long one. The
 * truth bench: ten short pairs (648 transmissions, mean over the better
 * antenna) the whole tick +0.67 dB, 0.25 s always +0.71, this +0.69; eight
 * pairs of the live hra3's 10 and 15 m (28 770 transmissions, median /
 * mean) +0.29 / +0.29, +0.24 / +0.24, +0.28 / +0.29. */
#define RAMP_S         0.25
#ifndef RAMP_SAME
#define RAMP_SAME      0.9
#endif
/* A weight turns towards its anchor by at most this an update (radians). */
#define TURN_MAX       (10.0 * G_PI / 180.0)

typedef p2_cplx cplx;
typedef P2Cov Cov;          /* r11, r22, r12 = E[a·b*] — phase2x2.h          */

typedef struct {
  double t;                  /* the combiner's clock at its end, s           */
  float  dt;                 /* its length, s                                 */
  float  mn, qn;             /* frames: marks, the spaces that count          */
  float  m11, m22, m12r, m12i, my;   /* sums over the marks                  */
  float  q11, q22, q12r, q12i, qy;   /* … over those spaces                  */
  float  car, cai, cbr, cbi; /* the coefficients in effect (the tick's mean)  */
  float  caa, cbb, cabr, cabi;   /* … and of |ca|², |cb|², ca·cb*: what the
                              * output made of a noise while they moved      */
  guint8 how;                /* what that weight was (SkimPhaseHow)           */
} Tick;

/* The candidates of a channel that holds a keyed station. */
enum { C_A, C_B, C_L1, C_MRC2, C_MVDR2, NC };

typedef struct {
  /* this tick */
  double sa, sb;
  cplx   sab;
  guint  n;
  double ga, gb;
  cplx   gab;
  guint  gn;
  /* estimates */
  Cov      rs;
  gboolean rs_ok;
  double   rs_idle_s;
  Cov      inst;           /* the last tick's covariance, all samples        */
  double   thr;            /* the gate: |a|²·ia or |b|²·ib over it, or their
                            * sum over SUM_REL × it; 0 = not yet             */
  double   ia, ib;         /* 1 / each antenna's noise here (0: none)        */
  gint8    ref;            /* the reference antenna here: 0 A, 1 B — the
                            * group's, kept while the channel holds a station */
  guint8   dref;           /* the digital modes' own, told from outside
                            * (skim_combiner_set_digi_ref): 0 = ref, 1 A, 2 B */
  gboolean corr;           /* the weight uses the noise's correlation        */
  /* weights: the ramp from c0 to c1 */
  cplx     c0[2], c1[2];
  guint    ramp_pos, ramp_len;
  gboolean steered;
  double   drop_db, share_b;
  double   drop_est_db, gain_est_db, align, sig_deg;
  /* the decoder's marks and spaces in this channel, this tick */
  double   ma, mb, my;         /* A's, B's and the output's power in marks  */
  cplx     mab;
  guint    mn, sn;             /* marks; every space the decoder called     */
  double   qa, qb, qy;         /* … in the spaces that count for the noise  */
  cplx     qab;
  guint    qn;
  double   sp_m;               /* their running mean, whitened and summed   */
  guint8   sp_run, pn, ppos;   /* spaces since a sample that was none; the
                                * spaces waiting to be far from the next    */
  float   *pend;               /* MAXGUARD × 6: pa, pb, py, re, im, whitened */
  Tick    *ring;               /* the last NTICK ticks that held any        */
  guint    rpos;
  guint8   how;                /* what the weight in use is (SkimPhaseHow)  */
  /* the candidates of the last update (y = wᴴx, unit noise) and what each
   * gave since: its output's power in the marks and the spaces after it   */
  cplx     cw[NC][2];
  double   sc_pm[NC], sc_ps[NC], sc_nm, sc_ns;
  guint8   pick;
  gboolean single;             /* the contest put it on one antenna alone   */
  gboolean meas;
  double   meas_snr[3], meas_gain_db, meas_gain_a_db, meas_ab_db;
  SkimCombinerSplit meas_split;
  double   share_a;            /* A's part of the station in the output     */
  gboolean layer2;
  float   *hist;               /* the last HIST frames of A, B and y        */
  guint    hpos;
  cplx     bw[2];          /* the band-level weight, turned and scaled:
                            * c = conj(w)                                  */
  cplx     bd[2];          /* … the digital modes' (no station steering)   */
  /* a hand-set weight (skim_combiner_set_manual) and the phasor's numbers */
  gboolean manual;
  double   man_g_db, man_ph_deg;
  double   sig_a, sig_b, nse_a, nse_b, gain_app_db;
} Ch;

typedef struct {
  double p;
  guint  ch;
} Quiet;

struct _SkimCombiner {
  guint   nchan, ngroup;
  double  rate;
  SkimCombinerConfig cfg;
  gboolean hold;
  Ch     *ch;
  Cov    *grp;             /* R_n per group (exponentially averaged)        */
  Cov    *grp_inst;        /* the last tick's, unaveraged                   */
  gboolean grp_ok;
  double *coh;             /* per group                                     */
  double *coh_inst;        /* … of the last tick alone                      */
  double *coh_hi_s;        /* AUTO: how long the group's coherence held COH_ON */
  double *pulse_s;         /* how long the group's quiet channels stood as a
                            * pulse (PULSE_REL), in a row                    */
  gboolean *corr_on;       /* AUTO: the group's noise is one source          */
  gint8  *ref_b;           /* per group: the reference antenna is B          */
  double  ba_db;           /* the stations' power on B against A, averaged   */
  double  ba_s;            /* seconds that taught it                         */
  double  space_a;         /* SPACE_TC_S as a step a sample                  */
  guint   guard_n;         /* SPACE_GUARD_S in frames                        */
  double  now_s;           /* the clock: the ticks so far, s                 */
  double *ba_g, *ba_g_s;   /* … a group's own, where it holds enough stations */
  double *ba_g_idle_s;
  double *scratch;         /* nchan doubles                                  */
  Quiet  *qs;              /* scratch: a group's channels by power          */
  guint64 updates;
};

void skim_combiner_config_default(SkimCombinerConfig *cfg) {
  memset(cfg, 0, sizeof(*cfg));
  cfg->mode       = SKIM_PHASE_MVDR;
  cfg->tc_s       = 1.0;
  cfg->gate_db    = 6.0;
  cfg->hold_s     = 30.0;
  cfg->group      = 32;
  cfg->quiet_frac = 0.3;
  cfg->layer2     = TRUE;
  cfg->tc2_s      = 5.0;
}

static const char *const mode_names[] = { "mvdr", "mrc", "fixed", "a", "b", "auto" };

gboolean skim_phase_mode_parse(const char *s, SkimPhaseMode *out) {
  for (guint i = 0; s && i < G_N_ELEMENTS(mode_names); i++) {
    if (g_ascii_strcasecmp(s, mode_names[i]) == 0) {
      *out = (SkimPhaseMode)i;
      return TRUE;
    }
  }
  return FALSE;
}

const char *skim_phase_mode_name(SkimPhaseMode m) {
  return (guint)m < G_N_ELEMENTS(mode_names) ? mode_names[m] : "?";
}

/* A channel's place in frequency order: the lowest offset first. */
static guint pos_of(const SkimCombiner *c, guint chan) {
  return (chan + c->nchan / 2) % c->nchan;
}

static guint chan_at(const SkimCombiner *c, guint pos) {
  return (pos + c->nchan - c->nchan / 2) % c->nchan;
}

static void ch_reset(Ch *h) {
  float *hist = h->hist, *pend = h->pend;      /* kept: the buffers         */
  Tick *ring = h->ring;
  memset(h, 0, sizeof(*h));
  h->hist = hist;
  h->pend = pend;
  h->ring = ring;
  if (ring) { memset(ring, 0, NTICK * sizeof(Tick)); }
  for (int k = 0; k < NC; k++) { h->cw[k][k == C_B ? 1 : 0] = 1.0; }
  h->pick = C_L1;
  h->how = SKIM_PHASE_HOW_A;
  h->share_a = NAN;
  h->c0[0] = h->c1[0] = 1.0;
  h->drop_db = h->drop_est_db = h->gain_est_db = h->align = NAN;
  h->sig_a = h->sig_b = h->nse_a = h->nse_b = h->gain_app_db = NAN;
  h->meas_gain_db = h->meas_gain_a_db = h->meas_ab_db = NAN;
  h->meas_snr[0] = h->meas_snr[1] = h->meas_snr[2] = NAN;
  skim_combiner_split(NAN, 0, 0, 0, 0, 0, 0, 0, 0, &h->meas_split);
  h->share_b = 0.0;
  h->bw[0] = 1.0;
  h->bw[1] = 0.0;
  h->bd[0] = 1.0;
  h->bd[1] = 0.0;
}

SkimCombiner *skim_combiner_new(guint nchan, double rate,
                                const SkimCombinerConfig *cfg) {
  if (nchan < 8 || rate <= 0)
    return NULL;
  SkimCombiner *c = g_new0(SkimCombiner, 1);
  c->nchan = nchan;
  c->rate  = rate;
  c->space_a = 1.0 - exp(-1.0 / (SPACE_TC_S * rate));
  c->guard_n = (guint)CLAMP(lrint(SPACE_GUARD_S * rate), 1, MAXGUARD);
  if (cfg) { c->cfg = *cfg; } else { skim_combiner_config_default(&c->cfg); }
  if (c->cfg.group < 4) { c->cfg.group = 4; }
  if (c->cfg.group > nchan) { c->cfg.group = nchan; }
  if (c->cfg.quiet_frac <= 0 || c->cfg.quiet_frac > 1) { c->cfg.quiet_frac = 0.3; }
  if (c->cfg.tc_s <= 0) { c->cfg.tc_s = 1.0; }
  if (c->cfg.hold_s <= 0) { c->cfg.hold_s = 30.0; }
  if (c->cfg.tc2_s <= 0) { c->cfg.tc2_s = 5.0; }
  c->ngroup = (nchan + c->cfg.group - 1) / c->cfg.group;
  c->ch = g_new0(Ch, nchan);                   /* hist NULL: reset keeps it */
  c->grp = g_new0(Cov, c->ngroup);
  c->grp_inst = g_new0(Cov, c->ngroup);
  c->coh = g_new(double, c->ngroup);
  c->coh_inst = g_new(double, c->ngroup);
  c->coh_hi_s = g_new0(double, c->ngroup);
  c->pulse_s = g_new0(double, c->ngroup);
  c->corr_on = g_new0(gboolean, c->ngroup);
  c->ref_b = g_new0(gint8, c->ngroup);
  c->ba_g = g_new0(double, c->ngroup);
  c->ba_g_s = g_new0(double, c->ngroup);
  c->ba_g_idle_s = g_new0(double, c->ngroup);
  c->scratch = g_new(double, nchan);
  c->qs = g_new(Quiet, c->cfg.group);
  skim_combiner_reset(c);
  return c;
}

void skim_combiner_free(SkimCombiner *c) {
  if (!c)
    return;
  for (guint k = 0; k < c->nchan; k++) {
    g_free(c->ch[k].hist);
    g_free(c->ch[k].pend);
    g_free(c->ch[k].ring);
  }
  g_free(c->ch);
  g_free(c->grp);
  g_free(c->grp_inst);
  g_free(c->coh);
  g_free(c->coh_inst);
  g_free(c->coh_hi_s);
  g_free(c->pulse_s);
  g_free(c->corr_on);
  g_free(c->ref_b);
  g_free(c->ba_g);
  g_free(c->ba_g_s);
  g_free(c->ba_g_idle_s);
  g_free(c->scratch);
  g_free(c->qs);
  g_free(c);
}

void skim_combiner_reset(SkimCombiner *c) {
  for (guint k = 0; k < c->nchan; k++) { ch_reset(&c->ch[k]); }
  c->now_s = 0;
  memset(c->grp, 0, c->ngroup * sizeof(Cov));
  memset(c->grp_inst, 0, c->ngroup * sizeof(Cov));
  for (guint g = 0; g < c->ngroup; g++) { c->coh[g] = c->coh_inst[g] = NAN; }
  memset(c->coh_hi_s, 0, c->ngroup * sizeof(double));
  memset(c->pulse_s, 0, c->ngroup * sizeof(double));
  memset(c->corr_on, 0, c->ngroup * sizeof(gboolean));
  memset(c->ref_b, 0, c->ngroup * sizeof(gint8));
  memset(c->ba_g, 0, c->ngroup * sizeof(double));
  memset(c->ba_g_s, 0, c->ngroup * sizeof(double));
  memset(c->ba_g_idle_s, 0, c->ngroup * sizeof(double));
  c->ba_db = NAN;
  c->ba_s = 0;
  c->grp_ok = FALSE;
  c->updates = 0;
}

void skim_combiner_set_mode(SkimCombiner *c, SkimPhaseMode mode) { c->cfg.mode = mode; }
SkimPhaseMode skim_combiner_mode(const SkimCombiner *c) { return c->cfg.mode; }
void skim_combiner_hold(SkimCombiner *c, gboolean hold) { c->hold = hold; }
guint64 skim_combiner_updates(const SkimCombiner *c) { return c->updates; }

void skim_combiner_set_manual(SkimCombiner *c, guint chan, gboolean on, double gain_db,
                              double phase_deg) {
  if (!c || chan >= c->nchan)
    return;
  Ch *h = &c->ch[chan];
  h->manual = on;
  h->man_g_db = on ? gain_db : 0.0;
  h->man_ph_deg = on ? phase_deg : 0.0;
}

void skim_combiner_clear_manual(SkimCombiner *c) {
  for (guint k = 0; c && k < c->nchan; k++) { c->ch[k].manual = FALSE; }
}

void skim_combiner_set_digi_ref(SkimCombiner *c, guint chan, int ref) {
  if (c && chan < c->nchan) { c->ch[chan].dref = ref < 0 ? 0 : ref ? 2 : 1; }
}

void skim_combiner_clear_digi_ref(SkimCombiner *c) {
  for (guint k = 0; c && k < c->nchan; k++) { c->ch[k].dref = 0; }
}

/* A channel's hand-set weight holds it (not in modes A and B). */
static gboolean manual_on(const SkimCombiner *c, const Ch *h) {
  return h->manual && c->cfg.mode != SKIM_PHASE_A && c->cfg.mode != SKIM_PHASE_B;
}

/* The hand-set weight as w (y = conj(w)·x = a + g·e^{jφ}·b). */
static void manual_w(const Ch *h, cplx w[2]) {
  const double g = pow(10.0, h->man_g_db / 20.0);
  w[0] = 1.0;
  w[1] = conj(g * cexp(I * h->man_ph_deg * G_PI / 180.0));
}

void skim_combiner_set_fixed(SkimCombiner *c, double gain_db, double phase_deg) {
  c->cfg.fixed_gain_db = gain_db;
  c->cfg.fixed_phase_deg = phase_deg;
}

void skim_combiner_process(SkimCombiner *c, guint chan, const float *a,
                           const float *b, float *y, guint n) {
  if (chan >= c->nchan)
    return;
  Ch *h = &c->ch[chan];
  /* antenna A alone, the ramp done: the output is a, bit for bit */
  const gboolean copy_a = h->ramp_pos >= h->ramp_len && h->c1[0] == 1.0 &&
                          h->c1[1] == 0.0;
  double sa = 0, sb = 0, ga = 0, gb = 0;
  cplx sab = 0, gab = 0;
  guint gn = 0;
  const double thr = h->thr, thr2 = SUM_REL * h->thr, ia = h->ia, ib = h->ib;
  for (guint i = 0; i < n; i++) {
    const float ar = a[2 * i], ai = a[2 * i + 1];
    const float br = b[2 * i], bi = b[2 * i + 1];
    const double pa = (double)ar * ar + (double)ai * ai;
    const double pb = (double)br * br + (double)bi * bi;
    const cplx ab = ((double)ar * br + (double)ai * bi) +
                    I * ((double)ai * br - (double)ar * bi);
    sa += pa;
    sb += pb;
    sab += ab;
    /* over the noise on either antenna — each against its own — or on
     * both together */
    const double wa = pa * ia, wb = pb * ib;
    if (thr > 0 && (wa > thr || wb > thr || wa + wb > thr2)) {
      ga += pa;
      gb += pb;
      gab += ab;
      gn++;
    }
    if (copy_a) {
      y[2 * i] = ar;
      y[2 * i + 1] = ai;
      continue;
    }
    cplx ca = h->c1[0], cb = h->c1[1];
    if (h->ramp_pos < h->ramp_len) {
      const double t = (double)(++h->ramp_pos) / h->ramp_len;
      ca = h->c0[0] + t * (h->c1[0] - h->c0[0]);
      cb = h->c0[1] + t * (h->c1[1] - h->c0[1]);
    }
    const cplx out = ca * (ar + I * ai) + cb * (br + I * bi);
    y[2 * i] = (float)creal(out);
    y[2 * i + 1] = (float)cimag(out);
  }
  h->sa += sa;
  h->sb += sb;
  h->sab += sab;
  h->n += n;
  h->ga += ga;
  h->gb += gb;
  h->gab += gab;
  h->gn += gn;
}

#define HIST 128

/* A space far enough from every mark: the noise's, unless it stands out of
 * the spaces that counted (SPACE_TRIM). */
static inline void space_commit(const SkimCombiner *c, Ch *h, const float *q) {
  const double t = q[5];
  if (!(h->sp_m > 0)) { h->sp_m = 2.0; }       /* the group's noise: 1 an antenna */
  if (t <= SPACE_TRIM * h->sp_m) {
    h->qa += q[0];
    h->qb += q[1];
    h->qy += q[2];
    h->qab += q[3] + I * q[4];
    h->qn++;
  }
  h->sp_m += c->space_a * (MIN(t, SPACE_CLIP * h->sp_m) - h->sp_m);
}

/* The spaces still waiting: no mark came after them. */
static void space_flush(const SkimCombiner *c, Ch *h) {
  const guint G = c->guard_n;
  for (guint j = 0; j < h->pn; j++) {
    space_commit(c, h, h->pend + 6 * ((h->ppos + G - h->pn + j) % G));
  }
  h->pn = 0;
}

void skim_combiner_mark(SkimCombiner *c, guint chan, const float *a, const float *b,
                        const float *y, const float *p, guint n, guint delay) {
  if (!c || chan >= c->nchan || !p || delay > 64)
    return;
  if (n > 64) {                                /* the history holds 64 + 64 */
    for (guint o = 0; o < n; o += 64) {
      const guint m = MIN(64u, n - o);
      skim_combiner_mark(c, chan, a + 2 * o, b + 2 * o, y ? y + 2 * o : NULL, p + o, m, delay);
    }
    return;
  }
  Ch *h = &c->ch[chan];
  if (!h->hist) { h->hist = g_new0(float, 6 * HIST); }
  if (!h->pend) { h->pend = g_new0(float, 6 * MAXGUARD); }
  const guint start = h->hpos;                 /* the block's first frame  */
  for (guint i = 0; i < n; i++) {              /* A, B and y of this block in */
    float *x = h->hist + 6 * ((start + i) % HIST);
    x[0] = a[2 * i];
    x[1] = a[2 * i + 1];
    x[2] = b[2 * i];
    x[3] = b[2 * i + 1];
    if (y) {
      x[4] = y[2 * i];
      x[5] = y[2 * i + 1];
    } else {                                   /* as the weight in use makes it */
      const cplx o = h->c1[0] * (x[0] + I * x[1]) + h->c1[1] * (x[2] + I * x[3]);
      x[4] = (float)creal(o);
      x[5] = (float)cimag(o);
    }
  }
  h->hpos = (start + n) % HIST;
  const guint G = c->guard_n;
  for (guint i = 0; i < n; i++) {
    if (p[i] < 0) {                            /* not judged: no mark follows */
      space_flush(c, h);
      continue;
    }
    const float *x = h->hist + 6 * ((start + i + HIST - delay % HIST) % HIST);
    const float ar = x[0], ai = x[1], br = x[2], bi = x[3];
    const double pa = (double)ar * ar + (double)ai * ai;
    const double pb = (double)br * br + (double)bi * bi;
    const double py = (double)x[4] * x[4] + (double)x[5] * x[5];
    const cplx ab = ((double)ar * br + (double)ai * bi) + I * ((double)ai * br - (double)ar * bi);
    if (p[i] >= 0.75f) {
      h->ma += pa;
      h->mb += pb;
      h->my += py;
      h->mab += ab;
      h->mn++;
      h->sp_run = 0;                           /* the spaces before it were its edge */
      h->pn = 0;
    } else if (p[i] <= 0.25f) {
      h->sn++;
      if (h->sp_run < G) {                     /* the edge after a mark    */
        h->sp_run++;
        continue;
      }
      float *q = h->pend + 6 * h->ppos;        /* the oldest, once G wait  */
      if (h->pn == G) { space_commit(c, h, q); } else { h->pn++; }
      q[0] = (float)pa;
      q[1] = (float)pb;
      q[2] = (float)py;
      q[3] = (float)creal(ab);
      q[4] = (float)cimag(ab);
      q[5] = (float)(pa * h->ia + pb * h->ib);
      h->ppos = (guint8)((h->ppos + 1) % G);
    } else {                                   /* neither: an edge         */
      h->sp_run = 0;
      h->pn = 0;
    }
  }
}

static int cmp_quiet(const void *x, const void *y) {
  const Quiet *a = x, *b = y;
  return a->p < b->p ? -1 : a->p > b->p ? 1 : (a->ch > b->ch) - (a->ch < b->ch);
}

static void cov_ema(Cov *r, const Cov *x, double alpha) {
  r->r11 += alpha * (x->r11 - r->r11);
  r->r22 += alpha * (x->r22 - r->r22);
  r->r12 += alpha * (x->r12 - r->r12);
}

/* R_n at a frequency position: linear between the groups' centres. */
static Cov rn_at(const SkimCombiner *c, const Cov *grp, guint pos) {
  const double G = c->cfg.group;
  double x = ((double)pos + 0.5) / G - 0.5;  /* in units of group centres */
  if (x < 0) { x = 0; }
  if (x > c->ngroup - 1) { x = c->ngroup - 1; }
  const guint g0 = (guint)floor(x);
  const guint g1 = MIN(g0 + 1, c->ngroup - 1);
  const double t = x - g0;
  Cov r = grp[g0];
  if (g1 != g0 && t > 0) {
    r.r11 += t * (grp[g1].r11 - r.r11);
    r.r22 += t * (grp[g1].r22 - r.r22);
    r.r12 += t * (grp[g1].r12 - r.r12);
  }
  return r;
}

/* wᴴ R w; w = R⁻¹ v (FALSE when singular); the principal eigenvector and
 * its eigenvalue — phase2x2.h, shared with the Red Pitaya's fast receivers. */
static double quad(const Cov *r, const cplx w[2]) { return p2_quad(r, w); }
static gboolean solve(const Cov *r, const cplx v[2], cplx w[2]) { return p2_solve(r, v, w); }
static double principal(const Cov *r, cplx v[2]) { return p2_principal(r, v); }

/* The adaptive weight of one channel (w: y = wᴴx; with the noise's
 * correlation — corr — MVDR, without it MRC), whatever the mode applies:
 * the estimates ("what phasing would give") come from it in modes A, B and
 * Fixed too. No station to steer on: the channel's reference antenna (its
 * canceller with corr). Sets h->steered, the station's signature v and its
 * eigenvalue. */
static void adaptive(const SkimCombiner *c, Ch *h, const Cov *rn, gboolean corr, cplx w[2],
                     cplx v[2], double *lam_out) {
  (void)c;
  h->steered = FALSE;
  *lam_out = 0;
  Cov r = *rn;
  if (!corr) { r.r12 = 0; }
  LOAD(r);
  v[0] = h->ref ? 0.0 : 1.0;
  v[1] = h->ref ? 1.0 : 0.0;
  if (h->rs_ok) {
    Cov sig = { h->rs.r11 - rn->r11, h->rs.r22 - rn->r22, h->rs.r12 - rn->r12 };
    cplx u[2];
    const double lam = principal(&sig, u);
    if (lam > MIN_SIG_REL * 0.5 * (rn->r11 + rn->r22)) {
      v[0] = u[0];
      v[1] = u[1];
      h->steered = TRUE;
      *lam_out = lam;
    }
  }
  if (!solve(&r, v, w)) {
    w[0] = h->ref ? 0.0 : 1.0;
    w[1] = h->ref ? 1.0 : 0.0;
  }
}

/* The weight the mode applies (before turning and scaling). */
static void applied(const SkimCombiner *c, const cplx ad[2], cplx w[2]) {
  switch (c->cfg.mode) {
  case SKIM_PHASE_A:
    w[0] = 1.0;
    w[1] = 0.0;
    return;
  case SKIM_PHASE_B:
    w[0] = 0.0;
    w[1] = 1.0;
    return;
  case SKIM_PHASE_FIXED: {
    const double g = pow(10.0, c->cfg.fixed_gain_db / 20.0);
    const double ph = c->cfg.fixed_phase_deg * G_PI / 180.0;
    w[0] = 1.0;
    w[1] = conj(g * cexp(I * ph));   /* y = a + g·e^{jφ}·b */
    return;
  }
  case SKIM_PHASE_MVDR:
  case SKIM_PHASE_MRC:
  case SKIM_PHASE_AUTO:
    break;
  }
  w[0] = ad[0];
  w[1] = ad[1];
}

/* The floor a weight takes off the reference antenna's (ref: 0 A, 1 B),
 * that antenna's signals kept at their gain, on the noise covariance r; NAN
 * where the weight barely uses it. */
static double drop_of(const Cov *r, const cplx w[2], int ref) {
  const double pa2 = creal(w[0] * conj(w[0])), pb2 = creal(w[1] * conj(w[1]));
  const double q = quad(r, w);
  const double pr2 = ref ? pb2 : pa2, rr = ref ? r->r22 : r->r11;
  return (pr2 >= MIN_A_SHARE * (pa2 + pb2) && q > 0 && rr > 0)
             ? 10.0 * log10(rr * pr2 / q) : NAN;
}

/* w turned (A's component real, positive) and scaled to A's noise on rn;
 * the coefficients c = conj(w) out. */
static void turn_scale(const Cov *rn, cplx w[2], cplx out[2]) {
  const double wa2 = creal(w[0] * conj(w[0])), wb2 = creal(w[1] * conj(w[1]));
  if (wa2 > 1e-12 * (wa2 + wb2)) {
    const cplx rot = conj(w[0]) / sqrt(wa2);
    w[0] = creal(w[0] * rot);
    w[1] *= rot;
  } else if (wb2 > 0) {
    const cplx rot = conj(w[1]) / sqrt(wb2);
    w[1] = creal(w[1] * rot);
    w[0] = 0;
  }
  const double q = quad(rn, w);
  const double s = q > 0 && rn->r11 > 0 ? sqrt(rn->r11 / q) : 1.0;
  out[0] = conj(w[0] * s);
  out[1] = conj(w[1] * s);
}

/* An adaptive weight's phase (an eigenvector's is free): turned to the
 * weight in use — wᴴ_old·w real and positive, so the ramp between them
 * never passes through less than both — then towards the anchor (the
 * reference antenna's component real and positive) by at most TURN_MAX.
 * With nothing in use to hold on to (the old weight was the other antenna
 * alone) the anchor outright. */
static void turn_to(const Ch *h, cplx w[2]) {
  const cplx o0 = conj(h->c1[0]), o1 = conj(h->c1[1]);     /* the weight in use */
  const cplx ip = conj(o0) * w[0] + conj(o1) * w[1];
  const double wa2 = creal(w[0] * conj(w[0])), wb2 = creal(w[1] * conj(w[1]));
  const double n2 = (creal(o0 * conj(o0)) + creal(o1 * conj(o1))) * (wa2 + wb2);
  const gboolean keep = n2 > 0 && creal(ip * conj(ip)) > 1e-6 * n2;
  if (keep) {
    const cplx rot = conj(ip) / cabs(ip);
    w[0] *= rot;
    w[1] *= rot;
  }
  const int an = h->ref ? (wb2 > 0 ? 1 : 0) : (wa2 > 0 ? 0 : 1);
  const double mag = cabs(w[an]);
  if (!(mag > 0))
    return;
  const double err = carg(w[an]);
  if (!keep || fabs(err) <= TURN_MAX) {
    const cplx rot = conj(w[an]) / mag;
    w[1 - an] *= rot;
    w[an] = mag;
  } else {
    const cplx rot = cexp(-I * (err > 0 ? TURN_MAX : -TURN_MAX));
    w[0] *= rot;
    w[1] *= rot;
  }
}

/* A channel's weight with no station in it — the digital modes' in every
 * mode, the band-level one in MVDR, A, B and Fixed (MRC and AUTO give the
 * waterfall the channel's own): the reference antenna, its own signals at
 * their gain (B as the reference: at the gain B scaled to A's floor has),
 * and with corr the group's interference canceller towards it — smooth
 * across the band, the interference leaves the floor and the stations stay
 * (what a waterfall shows plainly); A; B scaled to A's floor; Fixed: the
 * manual weight, A's signals at their gain. */
static void band_weight(const SkimCombiner *c, const Cov *rn, gboolean corr, gboolean ref_b,
                        cplx out[2]) {
  cplx w[2] = { 1.0, 0.0 };
  switch (c->cfg.mode) {
  case SKIM_PHASE_A:                       /* no preference, no null: A    */
    out[0] = 1.0;
    out[1] = 0.0;
    return;
  case SKIM_PHASE_B:
    w[0] = 0.0;
    w[1] = 1.0;
    break;
  case SKIM_PHASE_FIXED: {
    const double g = pow(10.0, c->cfg.fixed_gain_db / 20.0);
    w[1] = conj(g * cexp(I * c->cfg.fixed_phase_deg * G_PI / 180.0));
    break;
  }
  case SKIM_PHASE_MVDR:
  case SKIM_PHASE_MRC:
  case SKIM_PHASE_AUTO: {
    Cov r = *rn;
    if (!corr) { r.r12 = 0; }
    LOAD(r);
    const cplx e[2] = { ref_b ? 0.0 : 1.0, ref_b ? 1.0 : 0.0 };
    if (!solve(&r, e, w)) {
      w[0] = e[0];
      w[1] = e[1];
    }
    if (ref_b && cabs(w[1]) > 1e-9 * (cabs(w[0]) + cabs(w[1])) && rn->r11 > 0 && rn->r22 > 0) {
      const double s = sqrt(rn->r11 / rn->r22);
      out[0] = s * conj(w[0] / w[1]);
      out[1] = s;
      return;
    }
    break;
  }
  }
  const double wa = cabs(w[0]);
  if (c->cfg.mode != SKIM_PHASE_B && wa > 1e-9 * (wa + cabs(w[1]))) {
    out[0] = 1.0;
    out[1] = conj(w[1] / w[0]);
    return;
  }
  turn_scale(rn, w, out);
}

static int cmp_dbl(const void *x, const void *y) {
  const double a = *(const double *)x, b = *(const double *)y;
  return a < b ? -1 : a > b;
}

/* (mark − space) / space of one stream; 0 where there is none. */
static double ms_snr(double pm, double ps) {
  return ps > 0 && pm > ps ? (pm - ps) / ps : 0.0;
}

void skim_combiner_split(double gain_db, double m11, double m22, double m12r, double m12i,
                         double n11, double n22, double n12r, double n12i,
                         SkimCombinerSplit *o) {
  o->div_db = o->canc_db = o->bound_db = o->best_db = o->ncoh = NAN;
  if (!isfinite(gain_db) || !(n11 > 0) || !(n22 > 0))
    return;
  const cplx m12 = m12r + I * m12i, n12 = n12r + I * n12i;
  const Cov nn = { n11, n22, n12 };
  o->ncoh = p2_coherence(&nn);
  const double sa = MAX(ms_snr(m11, n11), MEAS_EPS), sb = MAX(ms_snr(m22, n22), MEAS_EPS);
  const double best = MAX(sa, sb);
  o->bound_db = 10.0 * log10((sa + sb) / best);
  o->div_db = MIN(gain_db, o->bound_db);
  o->canc_db = gain_db - o->div_db;
  /* the best one weight: max λ of det(R_s − λ·R_n) = 0, R_s = marks − noise */
  const double s11 = MAX(m11 - n11, 0.0), s22 = MAX(m22 - n22, 0.0);
  cplx s12 = m12 - n12;
  /* a signal's covariance is positive semi-definite: where the marks hold
   * less than the noise on an antenna, what they share is capped too (else
   * a "station" that neither antenna shows has an eigenvalue of its own) */
  const double m12a = cabs(s12), cap = sqrt(s11 * s22);
  if (m12a > cap) { s12 = m12a > 0 ? s12 * (cap / m12a) : 0; }
  const double a = n11 * n22 - creal(n12 * conj(n12));
  const double b = -(s11 * n22 + s22 * n11) + 2.0 * creal(s12 * conj(n12));
  const double cc = s11 * s22 - creal(s12 * conj(s12));
  if (a > 1e-9 * n11 * n22) {
    const double disc = b * b - 4.0 * a * cc;
    const double lam = (-b + sqrt(MAX(disc, 0.0))) / (2.0 * a);
    o->best_db = lam > 0 ? 10.0 * log10(lam / best) : -INFINITY;
  }
}

/* A measured gain no weight can give on its own samples (over the best
 * weight's by MEAS_OVER_DB) is a measurement gone wrong: the marks and the
 * spaces went through different weights, or the noise of the seconds
 * around was not the marks' — never phasing. */
static gboolean split_ok(const SkimCombinerSplit *s, double gain_db) {
  return !(gain_db > s->best_db + MEAS_OVER_DB);
}

/* The ring's entries that end in (t0, t1], each weighed by its age
 * (exp(−age / tc); tc ≤ 0: alike): the sums of the marks and of the spaces
 * that count, and their frames. */
typedef struct {
  Cov    m, q;
  double my, qy, nm, nq;
} Win;

static void ring_sum(const SkimCombiner *c, const Ch *h, double t0, double t1, double tc, Win *o) {
  memset(o, 0, sizeof(*o));
  if (!h->ring)
    return;
  for (guint i = 0; i < NTICK; i++) {
    const Tick *t = &h->ring[i];
    if (!(t->dt > 0) || !(t->t > t0) || !(t->t <= t1))
      continue;
    const double a = tc > 0 ? exp(-(c->now_s - t->t) / tc) : 1.0;
    o->m.r11 += a * t->m11;
    o->m.r22 += a * t->m22;
    o->m.r12 += a * (t->m12r + I * t->m12i);
    o->my += a * t->my;
    o->nm += a * t->mn;
    o->q.r11 += a * t->q11;
    o->q.r22 += a * t->q22;
    o->q.r12 += a * (t->q12r + I * t->q12i);
    o->qy += a * t->qy;
    o->nq += a * t->qn;
  }
}

/* The coefficients in effect over the tick that ends now: the ramp's mean
 * over its samples, then the weight it reached. */
static void coef_mean(const Ch *h, cplx out[2], double mom[2], cplx *cab) {
  out[0] = h->c1[0];
  out[1] = h->c1[1];
  mom[0] = creal(h->c1[0] * conj(h->c1[0]));
  mom[1] = creal(h->c1[1] * conj(h->c1[1]));
  *cab = h->c1[0] * conj(h->c1[1]);
  if (h->ramp_len == 0 || h->n == 0)
    return;
  const double done = MIN(h->ramp_pos, h->ramp_len);
  if (!(done > 0))
    return;
  /* on the ramp c = c0 + t·d, t = k / ramp_len for k = 1 … done */
  const double L = h->ramp_len;
  const double t1 = (done + 1.0) / (2.0 * L);
  const double t2 = (done + 1.0) * (2.0 * done + 1.0) / (6.0 * L * L);
  const double fr = MIN(1.0, done / h->n);
  const cplx d[2] = { h->c1[0] - h->c0[0], h->c1[1] - h->c0[1] };
  for (int i = 0; i < 2; i++) {
    const cplx m = h->c0[i] + t1 * d[i];
    out[i] = fr * m + (1.0 - fr) * h->c1[i];
    const double m2 = creal(h->c0[i] * conj(h->c0[i])) + 2.0 * t1 * creal(h->c0[i] * conj(d[i])) +
                      t2 * creal(d[i] * conj(d[i]));
    mom[i] = fr * m2 + (1.0 - fr) * mom[i];
  }
  const cplx x = h->c0[0] * conj(h->c0[1]) + t1 * (h->c0[0] * conj(d[1]) + d[0] * conj(h->c0[1])) +
                 t2 * d[0] * conj(d[1]);
  *cab = fr * x + (1.0 - fr) * *cab;
}

/* What a weight is (SkimPhaseHow): one antenna alone, or both — with the
 * noise's correlation (a null) or without. */
static guint8 how_of(const SkimCombiner *c, const Ch *h, const cplx ca, const cplx cb, gboolean corr,
                     gboolean manual) {
  const double pa = creal(ca * conj(ca)), pb = creal(cb * conj(cb));
  return c->cfg.mode == SKIM_PHASE_FIXED || manual ? SKIM_PHASE_HOW_FIXED
         : pb <= 1e-9 * pa ? SKIM_PHASE_HOW_A
         : pa <= 1e-9 * pb ? SKIM_PHASE_HOW_B
         : corr ? SKIM_PHASE_HOW_MVDR : SKIM_PHASE_HOW_MRC;
  (void)h;
}

/* A candidate kept for the contest: its noise on r taken as 1. */
static void cand_store(cplx dst[2], const cplx w[2], const Cov *r) {
  const double q = quad(r, w);
  const double k = q > 0 ? 1.0 / sqrt(q) : 1.0;
  dst[0] = w[0] * k;
  dst[1] = w[1] * k;
}

/* A's part of the station λ·v·vᴴ-like covariance sg in the output of the
 * coefficients (ca, cb) — y = ca·a + cb·b: the output's signal is the sum of
 * A's part and B's, in voltage; each one's share of its power is its own
 * term and half of what they make together. NAN where there is none. */
static double share_of(const Cov *sg, cplx ca, cplx cb) {
  const double x = creal(ca * conj(cb) * sg->r12);
  const double pa = creal(ca * conj(ca)) * sg->r11 + x;
  const double pb = creal(cb * conj(cb)) * sg->r22 + x;
  return pa + pb > 0 ? CLAMP(pa / (pa + pb), 0.0, 1.0) : NAN;
}

void skim_combiner_update(SkimCombiner *c) {
  /* 1. every channel's tick covariance */
  double tick_s = 0;
  for (guint k = 0; k < c->nchan; k++) {
    Ch *h = &c->ch[k];
    if (h->n > 0) {
      h->inst.r11 = h->sa / h->n;
      h->inst.r22 = h->sb / h->n;
      h->inst.r12 = h->sab / h->n;
      tick_s = MAX(tick_s, h->n / c->rate);
    }
  }
  if (tick_s <= 0)
    return;
  c->now_s += tick_s;
  const double alpha = 1.0 - exp(-tick_s / c->cfg.tc_s);
  const SkimPhaseMode mode = c->cfg.mode;
  const gboolean adapt = SKIM_PHASE_ADAPTIVE(mode);

  /* 2. R_n per group: the quietest channels' covariances, averaged. The
   * quietest by both antennas, each against its own noise (the group's so
   * far): by the plain sum the antenna with the higher floor alone chose */
  for (guint g = 0; g < c->ngroup; g++) {
    guint m = 0;
    const Cov *gr = &c->grp[g];
    const gboolean white = c->grp_ok && gr->r11 > 0 && gr->r22 > 0;
    for (guint p = g * c->cfg.group; p < MIN((g + 1) * c->cfg.group, c->nchan); p++) {
      const guint k = chan_at(c, p);
      const Ch *h = &c->ch[k];
      if (h->n == 0)
        continue;
      c->qs[m].p = white ? h->inst.r11 / gr->r11 + h->inst.r22 / gr->r22
                         : h->inst.r11 + h->inst.r22;
      c->qs[m].ch = k;
      m++;
    }
    if (m == 0)
      continue;
    qsort(c->qs, m, sizeof(Quiet), cmp_quiet);
    const guint q = MAX(1u, (guint)ceil(c->cfg.quiet_frac * m));
    Cov x = { 0 };
    for (guint s = 0; s < q; s++) {
      const Cov *r = &c->ch[c->qs[s].ch].inst;
      x.r11 += r->r11 / q;
      x.r22 += r->r22 / q;
      x.r12 += r->r12 / q;
    }
    c->grp_inst[g] = x;
    const gboolean pulse = white && x.r11 / gr->r11 + x.r22 / gr->r22 > 2.0 * PULSE_REL;
    c->pulse_s[g] = pulse ? c->pulse_s[g] + tick_s : 0.0;
    if (pulse && c->pulse_s[g] <= PULSE_MAX_S)
      continue;                    /* a pulse: the noise as it was           */
    if (!c->grp_ok) { c->grp[g] = x; } else { cov_ema(&c->grp[g], &x, alpha); }
    const Cov *r = &c->grp[g];
    c->coh[g] = r->r11 > 0 && r->r22 > 0
                    ? creal(r->r12 * conj(r->r12)) / (r->r11 * r->r22) : NAN;
    c->coh_inst[g] = x.r11 > 0 && x.r22 > 0
                         ? creal(x.r12 * conj(x.r12)) / (x.r11 * x.r22) : NAN;
    /* AUTO: one source only once the coherence has stayed, until it is gone */
    if (c->coh[g] >= COH_ON) { c->coh_hi_s[g] += tick_s; } else { c->coh_hi_s[g] = 0; }
    if (!c->corr_on[g]) {
      if (c->coh_hi_s[g] >= COH_ON_S) { c->corr_on[g] = TRUE; }
    } else if (!(c->coh[g] >= COH_MIN)) {
      c->corr_on[g] = FALSE;
    }
  }
  c->grp_ok = TRUE;

  /* 3. every channel: R_s, the weight, its ramp */
  const double gate = pow(10.0, c->cfg.gate_db / 10.0);
  const double d_sc = exp(-tick_s / SCORE_TC_S);
  guint nba = 0;
  for (guint k = 0; k < c->nchan; k++) {
    Ch *h = &c->ch[k];
    const guint pos = pos_of(c, k);
    const guint g = pos / c->cfg.group;
    Cov rn = rn_at(c, c->grp, pos);
    /* coherent on average AND in the last second: an interferer that
     * comes and goes (rp-f08908, 80 m: every ~40 s) is nulled while it
     * is there, not for a second after it went (that only adds B's noise) */
    const gboolean coh_ok = c->coh[g] >= COH_MIN && c->coh_inst[g] >= COH_MIN;
    if (!coh_ok) { rn.r12 = 0; }
    const gboolean corr = coh_ok && (mode == SKIM_PHASE_AUTO ? c->corr_on[g] : mode != SKIM_PHASE_MRC);
    const Cov rn_inst = rn_at(c, c->grp_inst, pos);
    const double min_gated = MIN_GATED_S * c->rate;
    /* a station stands out of its own group's quiet channels in the same
     * tick: a broadband noise that rises (live 2026-11-26, 160 and 80 m: a
     * common interferer came up) lifts the samples over the gate of the
     * averaged floor in every channel at once — that is no station. On
     * either antenna against its own noise, or on both together. */
    const double ta = rn_inst.r11 > 0 ? h->inst.r11 / rn_inst.r11 : 0.0;
    const double tb = rn_inst.r22 > 0 ? h->inst.r22 / rn_inst.r22 : 0.0;
    const gboolean stands_out = h->n > 0 && (ta > STAND_OUT || tb > STAND_OUT ||
                                             ta + tb > SUM_REL * STAND_OUT);
    if (h->gn >= min_gated && stands_out) {
      Cov x = { h->ga / h->gn, h->gb / h->gn, h->gab / h->gn };
      if (!h->rs_ok) { h->rs = x; } else { cov_ema(&h->rs, &x, alpha); }
      h->rs_ok = TRUE;
      h->rs_idle_s = 0;
    } else if (h->rs_ok && (h->rs_idle_s += tick_s) > c->cfg.hold_s) {
      h->rs_ok = FALSE;
    }
    h->ia = rn.r11 > 0 ? 1.0 / rn.r11 : 0.0;
    h->ib = rn.r22 > 0 ? 1.0 / rn.r22 : 0.0;
    h->thr = h->ia > 0 || h->ib > 0 ? gate : 0.0;

    /* the decoder's marks and spaces of this tick: an entry of the keyed
     * measurement, and what each of the last update's candidates gave on
     * them — the weight it would have been, on samples it never saw */
    for (int q = 0; q < NC; q++) {
      h->sc_pm[q] *= d_sc;
      h->sc_ps[q] *= d_sc;
    }
    h->sc_nm *= d_sc;
    h->sc_ns *= d_sc;
    if (h->mn + h->qn > 0) {
      if (!h->ring) { h->ring = g_new0(Tick, NTICK); }
      Tick *t = &h->ring[h->rpos];
      h->rpos = (h->rpos + 1) % NTICK;
      cplx ce[2], cab;
      double cm[2];
      coef_mean(h, ce, cm, &cab);
      *t = (Tick){ .t = c->now_s, .dt = (float)tick_s, .mn = (float)h->mn, .qn = (float)h->qn,
                   .m11 = (float)h->ma, .m22 = (float)h->mb, .m12r = (float)creal(h->mab),
                   .m12i = (float)cimag(h->mab), .my = (float)h->my,
                   .q11 = (float)h->qa, .q22 = (float)h->qb, .q12r = (float)creal(h->qab),
                   .q12i = (float)cimag(h->qab), .qy = (float)h->qy,
                   .car = (float)creal(ce[0]), .cai = (float)cimag(ce[0]),
                   .cbr = (float)creal(ce[1]), .cbi = (float)cimag(ce[1]),
                   .caa = (float)cm[0], .cbb = (float)cm[1], .cabr = (float)creal(cab),
                   .cabi = (float)cimag(cab), .how = h->how };
      const Cov sm = { h->ma, h->mb, h->mab }, sq = { h->qa, h->qb, h->qab };
      for (int q = 0; q < NC; q++) {
        h->sc_pm[q] += quad(&sm, h->cw[q]);
        h->sc_ps[q] += quad(&sq, h->cw[q]);
      }
      h->sc_nm += h->mn;
      h->sc_ns += h->qn;
    }
    h->ma = h->mb = h->my = h->qa = h->qb = h->qy = 0;
    h->mab = h->qab = 0;
    h->mn = h->sn = h->qn = 0;

    /* measured: A's, B's and the output's power in the marks and in the
     * spaces, the last MEAS_TC_S of them */
    h->meas = FALSE;
    h->meas_gain_db = h->meas_gain_a_db = h->meas_ab_db = h->share_a = NAN;
    h->meas_snr[0] = h->meas_snr[1] = h->meas_snr[2] = NAN;
    skim_combiner_split(NAN, 0, 0, 0, 0, 0, 0, 0, 0, &h->meas_split);
    Win wm;
    ring_sum(c, h, c->now_s - c->cfg.hold_s, c->now_s, MEAS_TC_S, &wm);
    if (wm.nm >= MEAS_MIN_S * c->rate && wm.nq >= MEAS_MIN_SPACE_S * c->rate) {
      const double sn[3] = { ms_snr(wm.m.r11 / wm.nm, wm.q.r11 / wm.nq),
                             ms_snr(wm.m.r22 / wm.nm, wm.q.r22 / wm.nq),
                             ms_snr(wm.my / wm.nm, wm.qy / wm.nq) };
      const double best = MAX(sn[0], sn[1]);
      if (MAX(best, sn[2]) >= MEAS_MIN_SNR) {
        h->meas = TRUE;
        for (int q = 0; q < 3; q++) { h->meas_snr[q] = 10.0 * log10(MAX(sn[q], MEAS_EPS)); }
        h->meas_gain_db = h->meas_snr[2] - 10.0 * log10(MAX(best, MEAS_EPS));
        h->meas_gain_a_db = h->meas_snr[2] - h->meas_snr[0];
        h->meas_ab_db = h->meas_snr[1] - h->meas_snr[0];
        skim_combiner_split(h->meas_gain_db, wm.m.r11 / wm.nm, wm.m.r22 / wm.nm,
                            creal(wm.m.r12) / wm.nm, cimag(wm.m.r12) / wm.nm, wm.q.r11 / wm.nq,
                            wm.q.r22 / wm.nq, creal(wm.q.r12) / wm.nq, cimag(wm.q.r12) / wm.nq,
                            &h->meas_split);
        if (!split_ok(&h->meas_split, h->meas_gain_db)) {
          h->meas = FALSE;
          h->meas_gain_db = h->meas_gain_a_db = h->meas_ab_db = NAN;
          h->meas_snr[0] = h->meas_snr[1] = h->meas_snr[2] = NAN;
          skim_combiner_split(NAN, 0, 0, 0, 0, 0, 0, 0, 0, &h->meas_split);
        }
      }
    }

    /* the reference antenna: the group's, while the channel holds nobody */
    const gboolean keyed = h->sc_nm >= 0.05 * c->rate;
    if (!h->rs_ok && !keyed) { h->ref = c->ref_b[g]; }

    /* layer 1: the power gate's station against the group's noise */
    cplx ad[2], v[2], w[2];
    double lam;
    adaptive(c, h, &rn, corr, ad, v, &lam);
    h->corr = corr;
    /* never below the better antenna, by the estimates (Dan, 2026-12-05):
     * a weight that leaves the noise's correlation out (r12 = 0 — no null,
     * no cancelling of the station) can give less than one antenna alone
     * where the noise on A and B is alike; on the same estimates (λ, v,
     * R_n), that antenna alone then */
    if (adapt && !h->corr && h->steered && rn.r11 > 0 && rn.r22 > 0) {
      const double sa = lam * creal(v[0] * conj(v[0])) / rn.r11;
      const double sb = lam * creal(v[1] * conj(v[1])) / rn.r22;
      const cplx wv = conj(ad[0]) * v[0] + conj(ad[1]) * v[1];
      const double q = quad(&rn, ad);
      const double sy = q > 0 ? lam * creal(wv * conj(wv)) / q : 0;
      if (sy < MAX(sa, sb)) {
        ad[0] = sa >= sb ? 1.0 : 0.0;
        ad[1] = sa >= sb ? 0.0 : 1.0;
      }
    }

    /* layer 2: the station's covariance in its own marks, the channel's own
     * noise in its spaces (the last tc2 of them) — its signature where no
     * power gate could tell it, and what disturbs it HERE, which the group's
     * quiet channels do not know (a carrier on one antenna, the neighbour's
     * clicks). Two weights of it: the noise taken as independent between
     * the antennas, and with its correlation (another station on the
     * frequency: MVDR always, AUTO where it is COH_ON coherent, MRC never).
     * Neither below the better antenna on these same numbers. */
    cplx v2[2] = { 1.0, 0.0 }, w_m2[2], w_v2[2];
    double lam2 = 0;
    gboolean have_m2 = FALSE, have_v2 = FALSE, own = FALSE;
    Cov nq = rn, sg2 = { 0 };
    if (c->cfg.layer2 && h->ring) {
      Win w2;
      ring_sum(c, h, c->now_s - c->cfg.hold_s, c->now_s, c->cfg.tc2_s, &w2);
      if (w2.nm >= L2_MIN_S * c->rate && w2.nq >= L2_MIN_S * c->rate) {
        const Cov nn = { w2.q.r11 / w2.nq, w2.q.r22 / w2.nq, w2.q.r12 / w2.nq };
        sg2 = (Cov){ w2.m.r11 / w2.nm - nn.r11, w2.m.r22 / w2.nm - nn.r22, w2.m.r12 / w2.nm - nn.r12 };
        lam2 = principal(&sg2, v2);
        if (nn.r11 > 0 && nn.r22 > 0 && lam2 > 0.02 * 0.5 * (nn.r11 + nn.r22)) {
          own = TRUE;
          nq = nn;
          const double sa = MAX(sg2.r11, 0.0) / nn.r11, sb = MAX(sg2.r22, 0.0) / nn.r22;
          const double best = MAX(sa, sb);
          Cov r2 = nn;
          r2.r12 = 0;
          LOAD(r2);
          if (solve(&r2, v2, w_m2)) {
            const double q = quad(&nn, w_m2);
            if (q > 0 && quad(&sg2, w_m2) / q >= best) { have_m2 = TRUE; }
          }
          if (!have_m2) {                      /* that antenna alone        */
            w_m2[0] = sa >= sb ? 1.0 : 0.0;
            w_m2[1] = sa >= sb ? 0.0 : 1.0;
            have_m2 = TRUE;
          }
          const double c2 = creal(nn.r12 * conj(nn.r12)) / (nn.r11 * nn.r22);
          if (mode == SKIM_PHASE_MVDR || (mode == SKIM_PHASE_AUTO && c2 >= COH_ON)) {
            Cov r3 = nn;
            LOAD(r3);
            if (solve(&r3, v2, w_v2)) {
              const double q = quad(&nn, w_v2), qm = quad(&nn, w_m2);
              if (q > 0 && qm > 0 && quad(&sg2, w_v2) / q > quad(&sg2, w_m2) / qm) { have_v2 = TRUE; }
            }
          }
        }
      }
    }

    /* the contest: the candidate that measured best on the marks and spaces
     * after it was made — one antenna alone among them, so the channel is
     * never left below the better antenna for longer than it takes to see it */
    const cplx l1[2] = { ad[0], ad[1] };
    guint8 pick = C_L1;
    const gboolean sc_ok = adapt && !manual_on(c, h) &&
                           h->sc_nm >= SCORE_MIN_S * c->rate && h->sc_ns >= SCORE_MIN_S * c->rate;
    if (sc_ok) {
      double sc[NC];
      gboolean can[NC];
      for (int q = 0; q < NC; q++) { sc[q] = ms_snr(h->sc_pm[q] / h->sc_nm, h->sc_ps[q] / h->sc_ns); }
      can[C_A] = can[C_B] = TRUE;
      can[C_L1] = TRUE;
      can[C_MRC2] = have_m2;
      can[C_MVDR2] = have_v2;
      pick = can[h->pick] ? h->pick : C_L1;
      int top = pick;
      for (int q = 0; q < NC; q++) {
        if (can[q] && sc[q] > sc[top]) { top = q; }
      }
      if (top != pick && sc[top] > SCORE_HYST * sc[pick]) { pick = (guint8)top; }
      if (sc[pick] < MEAS_MIN_SNR) { pick = C_L1; }  /* too weak to tell   */
    }
    h->pick = pick;
    h->layer2 = FALSE;
    h->single = FALSE;
    switch (pick) {
    case C_A:
    case C_B:
      ad[0] = pick == C_A ? 1.0 : 0.0;
      ad[1] = pick == C_A ? 0.0 : 1.0;
      h->corr = FALSE;
      h->single = TRUE;
      break;
    case C_MRC2:
    case C_MVDR2:
      ad[0] = pick == C_MVDR2 ? w_v2[0] : w_m2[0];
      ad[1] = pick == C_MVDR2 ? w_v2[1] : w_m2[1];
      h->corr = pick == C_MVDR2;
      h->layer2 = TRUE;
      break;
    default:
      break;
    }
    /* what the next ticks judge */
    h->cw[C_A][0] = 1.0;
    h->cw[C_A][1] = 0.0;
    h->cw[C_B][0] = 0.0;
    h->cw[C_B][1] = 1.0;
    cand_store(h->cw[C_L1], l1, &nq);
    cand_store(h->cw[C_MRC2], have_m2 ? w_m2 : l1, &nq);
    cand_store(h->cw[C_MVDR2], have_v2 ? w_v2 : have_m2 ? w_m2 : l1, &nq);
    /* the station as the page shows it: the keyed window's where there is
     * one (its own noise), else layer 1's against the group's */
    if (own) {
      v[0] = v2[0];
      v[1] = v2[1];
      lam = lam2;
      h->steered = TRUE;
    }
    applied(c, ad, w);
    if (manual_on(c, h)) { manual_w(h, w); }
    /* what the adaptive weight gives, whatever the mode applies */
    h->drop_est_db = drop_of(&rn_inst, ad, h->ref);
    h->gain_est_db = NAN;
    h->align = NAN;
    h->sig_deg = NAN;
    h->sig_a = h->sig_b = h->nse_a = h->nse_b = h->gain_app_db = NAN;
    if (h->steered) {
      /* the station's phase on B against A (its signature's, so the
       * eigenvector's own arbitrary phase cancels) */
      if (cabs(v[0]) > 1e-12 && cabs(v[1]) > 1e-12) { h->sig_deg = carg(v[1] / v[0]) * 180.0 / M_PI; }
      /* the station alone: λ·v·vᴴ; the SINR of A, B and the weight */
      const double na = nq.r11, nb = nq.r22;
      const double sa = lam * creal(v[0] * conj(v[0])) / na;
      const double sb = lam * creal(v[1] * conj(v[1])) / nb;
      const cplx wv = conj(ad[0]) * v[0] + conj(ad[1]) * v[1];
      const double qy = quad(&nq, ad);
      const double sy = qy > 0 ? lam * creal(wv * conj(wv)) / qy : 0;
      const double best = MAX(sa, sb);
      if (best > 0 && sy > 0) { h->gain_est_db = 10.0 * log10(sy / best); }
      /* the phasor: the station on each antenna, their noise, and what the
       * weight applied (the mode's, or the hand-set one) gives */
      h->sig_a = lam * creal(v[0] * conj(v[0]));
      h->sig_b = lam * creal(v[1] * conj(v[1]));
      h->nse_a = na;
      h->nse_b = nb;
      const cplx wv2 = conj(w[0]) * v[0] + conj(w[1]) * v[1];
      const double q2 = quad(&nq, w);
      const double s2 = q2 > 0 ? lam * creal(wv2 * conj(wv2)) / q2 : 0;
      if (best > 0 && s2 > 0) { h->gain_app_db = 10.0 * log10(s2 / best); }
      /* the station's signature against the noise's own direction */
      cplx un[2];
      principal(&rn, un);
      const cplx d = conj(un[0]) * v[0] + conj(un[1]) * v[1];
      h->align = creal(d * conj(d));
      /* what teaches the band's reference antenna: its power on B against A */
      if (h->sig_a > 0 && h->sig_b > 0) { c->scratch[nba++] = 10.0 * log10(h->sig_b / h->sig_a); }
    }
    /* the weight's phase */
    if (adapt && !manual_on(c, h)) {
      turn_to(h, w);                           /* to the one in use, then the anchor */
    } else {
      /* A's component real and positive */
      const double wa2 = creal(w[0] * conj(w[0])), wb2 = creal(w[1] * conj(w[1]));
      if (wa2 > 1e-12 * (wa2 + wb2)) {
        const cplx rot = conj(w[0]) / sqrt(wa2);
        w[0] *= rot;
        w[1] *= rot;
        w[0] = creal(w[0]);
      } else if (wb2 > 0) {
        const cplx rot = conj(w[1]) / sqrt(wb2);
        w[1] = creal(w[1] * rot);
        w[0] = 0;
      }
    }
    /* the output's noise = A's noise */
    const double q = quad(&rn, w);
    const double s = q > 0 && rn.r11 > 0 ? sqrt(rn.r11 / q) : 1.0;
    if (mode != SKIM_PHASE_A) {
      w[0] *= s;
      w[1] *= s;
    }
    if (!c->hold) {
      /* the group's own correlation here, a station's layer 2 aside */
      const gboolean gcorr = corr && adapt;
      if (manual_on(c, h)) {                   /* heard as it is decoded */
        cplx mw[2];
        manual_w(h, mw);
        h->bw[0] = h->bd[0] = 1.0;
        h->bw[1] = h->bd[1] = conj(mw[1]);
      } else {
        /* the digital modes: no station's; the reference antenna the
         * channel's, or the one its window was measured to hear better */
        band_weight(c, &rn, gcorr, h->dref ? h->dref == 2 : h->ref != 0, h->bd);
        if (mode == SKIM_PHASE_MRC || mode == SKIM_PHASE_AUTO) {
          /* the waterfall and its sound hear the channel as its decoder
           * does: the station's weight where one is held, else the
           * reference antenna */
          h->bw[0] = conj(w[0]);
          h->bw[1] = conj(w[1]);
        } else {
          h->bw[0] = h->bd[0];
          h->bw[1] = h->bd[1];
        }
      }
    }
    if (!c->hold) {
      /* the ramp starts where the output is now */
      cplx now0 = h->c1[0], now1 = h->c1[1];
      if (h->ramp_pos < h->ramp_len) {
        const double t = (double)h->ramp_pos / h->ramp_len;
        now0 = h->c0[0] + t * (h->c1[0] - h->c0[0]);
        now1 = h->c0[1] + t * (h->c1[1] - h->c0[1]);
      }
      h->c0[0] = now0;
      h->c0[1] = now1;
      if (mode == SKIM_PHASE_A) {
        h->c1[0] = 1.0;
        h->c1[1] = 0.0;
      } else {
        h->c1[0] = conj(w[0]);
        h->c1[1] = conj(w[1]);
      }
      h->ramp_pos = 0;
      h->ramp_len = h->n > 0 ? h->n : (guint)(c->rate * tick_s);
      {
        const double n0 = creal(h->c0[0] * conj(h->c0[0]) + h->c0[1] * conj(h->c0[1]));
        const double n1 = creal(h->c1[0] * conj(h->c1[0]) + h->c1[1] * conj(h->c1[1]));
        const cplx x = conj(h->c0[0]) * h->c1[0] + conj(h->c0[1]) * h->c1[1];
        const double same = n0 > 0 && n1 > 0 ? creal(x * conj(x)) / (n0 * n1) : 0.0;
        if (same < RAMP_SAME)
          h->ramp_len = MAX(1u, MIN(h->ramp_len, (guint)(RAMP_S * c->rate)));
      }
      if (h->c0[0] == h->c1[0] && h->c0[1] == h->c1[1]) { h->ramp_len = 0; }
    }
    /* the numbers of the weight the output is heading for (held or new) */
    const cplx wa[2] = { conj(h->c1[0]), conj(h->c1[1]) };
    const double pa2 = creal(wa[0] * conj(wa[0])), pb2 = creal(wa[1] * conj(wa[1]));
    h->drop_db = drop_of(&rn_inst, wa, h->ref);
    const double na = pa2 * rn.r11, nb = pb2 * rn.r22;
    h->share_b = na + nb > 0 ? nb / (na + nb) : 0.0;
    h->how = how_of(c, h, h->c1[0], h->c1[1], h->corr, manual_on(c, h));
    /* A's part of the station in the output this weight makes */
    if (own) {
      h->share_a = share_of(&sg2, h->c1[0], h->c1[1]);
    } else if (h->steered) {
      const Cov sg = { lam * creal(v[0] * conj(v[0])), lam * creal(v[1] * conj(v[1])), lam * v[0] * conj(v[1]) };
      h->share_a = share_of(&sg, h->c1[0], h->c1[1]);
    }
    h->sa = h->sb = h->ga = h->gb = 0;
    h->sab = h->gab = 0;
    h->n = h->gn = 0;
  }

  /* 4. the band's reference antenna: the median of its held stations'
   * power on B against A, slowly; a group takes B where that and its noise
   * on A against B say B hears the band's stations better by REF_HYST_DB,
   * A where A does, and keeps what it has in between */
  if (nba >= REF_MIN_N) {
    qsort(c->scratch, nba, sizeof(double), cmp_dbl);
    const double med = nba & 1 ? c->scratch[nba / 2]
                               : 0.5 * (c->scratch[nba / 2 - 1] + c->scratch[nba / 2]);
    if (isnan(c->ba_db)) {
      c->ba_db = med;
    } else {
      c->ba_db += (1.0 - exp(-tick_s / REF_TC_S)) * (med - c->ba_db);
    }
    c->ba_s += tick_s;
  }
  const double a_ref = 1.0 - exp(-tick_s / REF_TC_S);
  for (guint g = 0; g < c->ngroup; g++) {
    /* the group's own stations, where it holds enough of them */
    guint m = 0;
    for (guint p = g * c->cfg.group; p < MIN((g + 1) * c->cfg.group, c->nchan); p++) {
      const Ch *h = &c->ch[chan_at(c, p)];
      if (h->steered && h->sig_a > 0 && h->sig_b > 0) {
        c->qs[m].p = 10.0 * log10(h->sig_b / h->sig_a);
        c->qs[m].ch = p;
        m++;
      }
    }
    if (m >= REF_MIN_N) {
      qsort(c->qs, m, sizeof(Quiet), cmp_quiet);
      const double med = m & 1 ? c->qs[m / 2].p : 0.5 * (c->qs[m / 2 - 1].p + c->qs[m / 2].p);
      if (!(c->ba_g_s[g] > 0)) { c->ba_g[g] = med; } else { c->ba_g[g] += a_ref * (med - c->ba_g[g]); }
      c->ba_g_s[g] += tick_s;
      c->ba_g_idle_s[g] = 0;
    } else if (c->ba_g_s[g] > 0 && (c->ba_g_idle_s[g] += tick_s) > REF_IDLE_S) {
      c->ba_g_s[g] = 0;
    }
    const Cov *r = &c->grp[g];
    if (!(r->r11 > 0 && r->r22 > 0))
      continue;
    double ba;
    if (c->ba_g_s[g] >= REF_MIN_S) {
      ba = c->ba_g[g];
    } else if (c->ba_s >= REF_MIN_S) {
      ba = c->ba_db;
    } else {
      continue;
    }
    const double d = ba + 10.0 * log10(r->r11 / r->r22);
    if (d > REF_HYST_DB) { c->ref_b[g] = 1; } else if (d < -REF_HYST_DB) { c->ref_b[g] = 0; }
  }
  c->updates++;
}

gboolean skim_combiner_chan_info(const SkimCombiner *c, guint chan,
                                 SkimCombinerChanInfo *out) {
  if (!c || chan >= c->nchan)
    return FALSE;
  const Ch *h = &c->ch[chan];
  out->ca[0] = (float)creal(h->c1[0]);
  out->ca[1] = (float)cimag(h->c1[0]);
  out->cb[0] = (float)creal(h->c1[1]);
  out->cb[1] = (float)cimag(h->c1[1]);
  out->steered = h->steered;
  out->drop_db = c->updates ? h->drop_db : NAN;
  out->share_b = h->share_b;
  out->drop_est_db = c->updates ? h->drop_est_db : NAN;
  out->gain_est_db = h->gain_est_db;
  out->align = h->align;
  out->sig_phase_deg = h->sig_deg;
  out->layer2 = h->layer2;
  out->sig_a = h->sig_a;
  out->sig_b = h->sig_b;
  out->noise_a = h->nse_a;
  out->noise_b = h->nse_b;
  out->gain_db = h->gain_app_db;
  out->manual = h->manual;
  out->manual_gain_db = h->man_g_db;
  out->manual_phase_deg = h->man_ph_deg;
  out->ref_b = h->ref != 0;
  out->corr = h->corr;
  out->meas = h->meas;
  for (int s = 0; s < 3; s++) { out->meas_snr_db[s] = h->meas_snr[s]; }
  out->meas_gain_db = h->meas_gain_db;
  out->meas_gain_a_db = h->meas_gain_a_db;
  out->meas_ab_db = h->meas_ab_db;
  out->meas_split = h->meas_split;
  out->guard = h->single;
  out->share_a = h->share_a;
  out->how = (SkimPhaseHow)h->how;
  return TRUE;
}

gboolean skim_combiner_keyed(const SkimCombiner *c, guint chan, double ago0_s, double ago1_s,
                             double reach_s, SkimCombinerKeyed *o) {
  if (!c || chan >= c->nchan || !o)
    return FALSE;
  const Ch *h = &c->ch[chan];
  if (!h->ring)
    return FALSE;
  /* the marks: the entries that hold any of the window (one ends dt after
   * it began) */
  const double t0 = c->now_s - ago0_s, t1 = c->now_s - ago1_s;
  Cov m = { 0 };
  double my = 0, nm = 0;
  const Tick *in[NTICK];
  guint nin = 0;
  for (guint i = 0; i < NTICK; i++) {
    const Tick *t = &h->ring[i];
    if (!(t->dt > 0) || !(t->mn > 0) || !(t->t > t0) || !(t->t - t->dt < t1))
      continue;
    in[nin++] = t;
    m.r11 += t->m11;
    m.r22 += t->m22;
    m.r12 += t->m12r + I * t->m12i;
    my += t->my;
    nm += t->mn;
  }
  if (nm < KEYED_MIN_MARK_S * c->rate)
    return FALSE;
  /* the noise: the channel's key-up of the window and, while that is under
   * KEYED_NOISE_S, of the seconds around it — the nearest first. A word
   * holds a second of marks and a few frames of clear space; the noise of
   * the two antennas is the channel's, not the word's (the truth bench: a
   * report's gain off by 2.3 dB at the 90th percentile from the window's
   * own spaces, 2.1 with these) */
  Cov q = { 0 };
  double nq = 0;
  static const double REACH[] = { 0.0, 1.0, 2.0, 4.0, 8.0, 16.0, 1e9 };
  for (guint r = 0; r < G_N_ELEMENTS(REACH) && nq < KEYED_NOISE_S * c->rate; r++) {
    q = (Cov){ 0 };
    nq = 0;
    for (guint i = 0; i < NTICK; i++) {
      const Tick *t = &h->ring[i];
      if (!(t->dt > 0) || !(t->qn > 0) || c->now_s - t->t > c->cfg.hold_s)
        continue;
      const double d = MAX(MAX(t0 - t->t, (t->t - t->dt) - t1), 0.0);
      if (d > REACH[r])
        continue;
      q.r11 += t->q11;
      q.r22 += t->q22;
      q.r12 += t->q12r + I * t->q12i;
      nq += t->qn;
    }
  }
  if (nq < KEYED_MIN_NOISE_S * c->rate || !(q.r11 > 0) || !(q.r22 > 0))
    return FALSE;
  const Cov nn = { q.r11 / nq, q.r22 / nq, q.r12 / nq };
  /* the same station's other keying: the channel's marks within reach_s of
   * the window that carry the window's signature — the station's amplitude
   * and phase on B against A, each antenna in units of its own noise. A
   * word alone is a second of marks; its station's transmission is ten.
   * Another station on the frequency (the one it answers) has a signature
   * of its own and stays out; one that happens to share it is heard by the
   * two antennas alike, so it changes nothing that is read here. */
  if (reach_s > 0) {
    const double w1 = 1.0 / nn.r11, w2 = 1.0 / nn.r22, w12 = 1.0 / sqrt(nn.r11 * nn.r22);
    const Cov ref = { MAX(m.r11 - nm * nn.r11, 0.0) * w1, MAX(m.r22 - nm * nn.r22, 0.0) * w2,
                      (m.r12 - nm * nn.r12) * w12 };
    cplx v[2];
    if (ref.r11 + ref.r22 > 0 && p2_principal(&ref, v) > 0) {
      for (guint i = 0; i < NTICK && nin < NTICK; i++) {
        const Tick *t = &h->ring[i];
        if (!(t->dt > 0) || !(t->mn > 0) || c->now_s - t->t > c->cfg.hold_s)
          continue;
        if ((t->t > t0) && (t->t - t->dt < t1))
          continue;                            /* in the window already   */
        if (MAX(t0 - t->t, (t->t - t->dt) - t1) > reach_s)
          continue;
        const Cov sg = { (t->m11 - t->mn * nn.r11) * w1, (t->m22 - t->mn * nn.r22) * w2,
                         ((t->m12r + I * t->m12i) - t->mn * nn.r12) * w12 };
        const double tr = sg.r11 + sg.r22;
        if (!(tr > KEYED_SAME_SNR * t->mn) || !(sg.r11 > -0.5 * tr) || !(sg.r22 > -0.5 * tr))
          continue;                            /* nothing keyed stands in it */
        if (p2_quad(&sg, v) < KEYED_SAME * tr)
          continue;                            /* another signature        */
        in[nin++] = t;
        m.r11 += t->m11;
        m.r22 += t->m22;
        m.r12 += t->m12r + I * t->m12i;
        my += t->my;
        nm += t->mn;
      }
    }
  }
  /* the output's noise under the marks: that noise through the coefficients
   * that were in effect then, tick by tick — its key-up of another second
   * went through other weights. Measured instead (the output's own power
   * in those spaces, 2026-12-13): the truth bench's 555 station reports
   * |err| median 0.52 → 0.56 dB, bias +0.06 → +0.12 — kept as it was */
  double ny = 0, pa = 0, pb = 0, hown[SKIM_PHASE_HOW_FIXED + 1] = { 0 };
  for (guint i = 0; i < nin; i++) {
    const Tick *t = in[i];
    const cplx cab = t->cabr + I * t->cabi;
    ny += t->mn * (t->caa * nn.r11 + t->cbb * nn.r22 + 2.0 * creal(cab * nn.r12));
    /* each antenna's part of the station in the output */
    const cplx ca = t->car + I * t->cai, cb = t->cbr + I * t->cbi;
    const Cov sg = { t->m11 - t->mn * nn.r11, t->m22 - t->mn * nn.r22,
                     (t->m12r + I * t->m12i) - t->mn * nn.r12 };
    const double x = creal(ca * conj(cb) * sg.r12);
    pa += creal(ca * conj(ca)) * sg.r11 + x;
    pb += creal(cb * conj(cb)) * sg.r22 + x;
    if (t->how <= SKIM_PHASE_HOW_FIXED) { hown[t->how] += t->mn; }
  }
  const double sn[3] = { ms_snr(m.r11 / nm, nn.r11), ms_snr(m.r22 / nm, nn.r22),
                         ny > 0 ? ms_snr(my / nm, ny / nm) : 0.0 };
  const double best = MAX(sn[0], sn[1]);
  if (MAX(best, sn[2]) < MEAS_MIN_SNR)
    return FALSE;
  for (int k = 0; k < 3; k++) { o->snr_db[k] = 10.0 * log10(MAX(sn[k], MEAS_EPS)); }
  o->gain_db = o->snr_db[2] - 10.0 * log10(MAX(best, MEAS_EPS));
  o->gain_a_db = o->snr_db[2] - o->snr_db[0];
  o->ab_db = o->snr_db[1] - o->snr_db[0];
  o->mark_s = nm / c->rate;
  o->space_s = nq / c->rate;
  o->share_a = pa + pb > 0 ? CLAMP(pa / (pa + pb), 0.0, 1.0) : NAN;
  guint hw = SKIM_PHASE_HOW_NONE;
  for (guint k = SKIM_PHASE_HOW_A; k <= SKIM_PHASE_HOW_FIXED; k++) {
    if (hown[k] > hown[hw]) { hw = k; }
  }
  o->how = (SkimPhaseHow)hw;
  const Cov sg = { m.r11 / nm - nn.r11, m.r22 / nm - nn.r22, m.r12 / nm - nn.r12 };
  const double m2 = creal(sg.r12 * conj(sg.r12));
  o->phase_deg = m2 > 0 ? -carg(sg.r12) * 180.0 / M_PI : NAN;
  o->coherence = sg.r11 > 0 && sg.r22 > 0 ? MIN(1.0, m2 / (sg.r11 * sg.r22)) : NAN;
  skim_combiner_split(o->gain_db, m.r11 / nm, m.r22 / nm, creal(m.r12) / nm, cimag(m.r12) / nm,
                      nn.r11, nn.r22, creal(nn.r12), cimag(nn.r12), &o->split);
  return split_ok(&o->split, o->gain_db);
}

gboolean skim_combiner_coef_now(const SkimCombiner *c, guint chan, float ca[2], float cb[2]) {
  if (!c || chan >= c->nchan)
    return FALSE;
  const Ch *h = &c->ch[chan];
  cplx a = h->c1[0], b = h->c1[1];
  if (h->ramp_pos < h->ramp_len) {
    const double t = (double)h->ramp_pos / h->ramp_len;
    a = h->c0[0] + t * (h->c1[0] - h->c0[0]);
    b = h->c0[1] + t * (h->c1[1] - h->c0[1]);
  }
  ca[0] = (float)creal(a);
  ca[1] = (float)cimag(a);
  cb[0] = (float)creal(b);
  cb[1] = (float)cimag(b);
  return TRUE;
}

gboolean skim_combiner_band_coef(const SkimCombiner *c, guint chan, float ca[2], float cb[2]) {
  if (!c || chan >= c->nchan)
    return FALSE;
  const Ch *h = &c->ch[chan];
  ca[0] = (float)creal(h->bw[0]);
  ca[1] = (float)cimag(h->bw[0]);
  cb[0] = (float)creal(h->bw[1]);
  cb[1] = (float)cimag(h->bw[1]);
  return TRUE;
}

gboolean skim_combiner_digi_coef(const SkimCombiner *c, guint chan, float ca[2], float cb[2]) {
  if (!c || chan >= c->nchan)
    return FALSE;
  const Ch *h = &c->ch[chan];
  ca[0] = (float)creal(h->bd[0]);
  ca[1] = (float)cimag(h->bd[0]);
  cb[0] = (float)creal(h->bd[1]);
  cb[1] = (float)cimag(h->bd[1]);
  return TRUE;
}

guint skim_combiner_groups(const SkimCombiner *c) { return c->ngroup; }

guint skim_combiner_group_of(const SkimCombiner *c, guint chan) {
  return chan < c->nchan ? pos_of(c, chan) / c->cfg.group : 0;
}

double skim_combiner_coherence(const SkimCombiner *c, guint group) {
  return group < c->ngroup ? c->coh[group] : NAN;
}

gboolean skim_combiner_group_ref_b(const SkimCombiner *c, guint group) {
  return group < c->ngroup && c->ref_b[group] != 0;
}

double skim_combiner_ref_ba_db(const SkimCombiner *c) {
  return c->ba_s >= REF_MIN_S ? c->ba_db : NAN;
}

gboolean skim_combiner_null_weight(const SkimCombiner *c, double *gain_db, double *phase_deg,
                                   double *coh) {
  if (!c || !c->grp_ok)
    return FALSE;
  cplx num = 0;
  double den = 0, cw = 0, cs = 0;
  for (guint g = 0; g < c->ngroup; g++) {
    const Cov *r = &c->grp[g];
    if (!(r->r11 > 0 && r->r22 > 0) || isnan(c->coh[g]))
      continue;
    num += c->coh[g] * (-r->r12 / r->r22);
    den += c->coh[g];
    cs += c->coh[g] * c->coh[g];
    cw += c->coh[g];
  }
  if (!(den > 0) || !(cabs(num) > 0))
    return FALSE;
  const cplx cb = num / den;
  *gain_db = 20.0 * log10(cabs(cb));
  *phase_deg = carg(cb) * 180.0 / G_PI;
  *coh = cw > 0 ? cs / cw : 0.0;
  return TRUE;
}

gboolean skim_combiner_group_corr(const SkimCombiner *c, guint group) {
  return group < c->ngroup && c->cfg.mode == SKIM_PHASE_AUTO && c->corr_on[group];
}

gboolean skim_combiner_group_info(const SkimCombiner *c, guint group, SkimCombinerGroupInfo *out) {
  memset(out, 0, sizeof(*out));
  out->coherence = out->ba_db = out->noise_ab_db = NAN;
  if (!c || group >= c->ngroup)
    return FALSE;
  out->coherence = c->coh[group];
  out->ref_b = c->ref_b[group] != 0;
  out->corr = c->cfg.mode == SKIM_PHASE_MVDR || (c->cfg.mode == SKIM_PHASE_AUTO && c->corr_on[group]);
  if (c->ba_g_s[group] >= REF_MIN_S) { out->ba_db = c->ba_g[group]; }
  const Cov *r = &c->grp[group];
  if (c->grp_ok && r->r11 > 0 && r->r22 > 0) { out->noise_ab_db = 10.0 * log10(r->r11 / r->r22); }
  return TRUE;
}
