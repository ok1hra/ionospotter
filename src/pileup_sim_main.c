/* pileup_sim_main.c — ionospotter-pileup-sim: synthetic CW traffic with
 * known truth, for the evidence extractor (docs/EXTRACTOR.md, "Synthetic
 * truth").
 *
 * The method is Vojta OK1IAK's: simulated traffic whose every transmission
 * is known (who sent what, when, in which role) goes through an ionospheric
 * channel simulator — his pathsim, a Watterson model (AE4JY's PathSim as a
 * command line tool, github.com/bubnikv/pathsim) — into the decoder and the
 * extractor, so their calls and roles can be judged exactly. The scenes come
 * from tools/pileup-sim/scene.py; this program does the signal work:
 *
 *   render KEYS.tsv STATIONS.tsv DIR
 *       each station's keying (KEYS.tsv: sta, t_on, t_off) as an 8 kHz,
 *       16-bit mono WAV at its audio pitch — DIR/s<sta>.wav, the length of
 *       the scene — for pathsim (which assumes 8 kHz audio). A line with a
 *       fourth column (Hz off the pitch: RTTY's mark +85, space −85) is a
 *       piece of an FSK transmission: one oscillator a station, its phase
 *       continuous, the tone switched where the piece starts; the edges are
 *       raised only where the transmission starts or ends (a piece that does
 *       not touch the station's previous or next one);
 *   mix STATIONS.tsv DIR OUT.cf32 RATE CENTER_HZ START_UNIX SEED
 *       every station's faded audio (DIR/s<sta>.ps.wav, else s<sta>.wav)
 *       at its RF frequency and SNR into complex IQ (cf32, TRUE orientation)
 *       with white Gaussian noise, and OUT.cf32.meta as ionospotter-replay
 *       reads it.
 *
 * STATIONS.tsv: sta, call, rf_hz, pitch_hz, snr_db (key-down power over the
 * noise in 500 Hz — CW Skimmer's convention; SNR in 2.5 kHz is 7 dB less),
 * gain_db (the channel preset's mean power gain, measured on a long carrier:
 * a station's fading stays its own, its mean level is what snr_db says),
 * preset, seed. A line starting with '#' is a comment; "#dur S" gives the
 * scene's length.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FS_AUDIO 8000
#define RISE_S   0.004                 /* raised-cosine edge of an element    */
#define AMP      0.1                   /* the WAV's key-down amplitude: 20 dB
                                        * of headroom for the fading's peaks  */
#define N500     1e-6                  /* the noise's power in 500 Hz (cf32)  */

typedef struct {
  int    sta;
  char   call[24];
  double rf_hz, pitch_hz, snr_db, gain_db;
  char   preset[32];
  guint  seed;
} Sta;

static double g_dur = 0;

static GArray *read_stations(const char *path) {
  char *txt = NULL;
  if (!g_file_get_contents(path, &txt, NULL, NULL)) {
    fprintf(stderr, "cannot read %s\n", path);
    exit(2);
  }
  GArray *a = g_array_new(FALSE, TRUE, sizeof(Sta));
  char **lines = g_strsplit(txt, "\n", -1);
  for (char **l = lines; *l; l++) {
    if (!**l) { continue; }
    if (**l == '#') {
      if (g_str_has_prefix(*l, "#dur ")) { g_dur = g_ascii_strtod(*l + 5, NULL); }
      continue;
    }
    char **f = g_strsplit(*l, "\t", -1);
    if (g_strv_length(f) >= 8) {
      Sta s = {0};
      s.sta = atoi(f[0]);
      g_strlcpy(s.call, f[1], sizeof s.call);
      s.rf_hz = g_ascii_strtod(f[2], NULL);
      s.pitch_hz = g_ascii_strtod(f[3], NULL);
      s.snr_db = g_ascii_strtod(f[4], NULL);
      s.gain_db = g_ascii_strtod(f[5], NULL);
      g_strlcpy(s.preset, f[6], sizeof s.preset);
      s.seed = (guint)g_ascii_strtoull(f[7], NULL, 10);
      g_array_append_val(a, s);
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(txt);
  return a;
}

/* ---- WAV, 16-bit PCM mono (pathsim's AudioFile keeps the input's format) */

static void put32(FILE *f, guint32 v) { fwrite(&v, 4, 1, f); }
static void put16(FILE *f, guint16 v) { fwrite(&v, 2, 1, f); }

static gboolean wav_write(const char *path, const float *x, gsize n) {
  FILE *f = fopen(path, "wb");
  if (!f) { return FALSE; }
  fwrite("RIFF", 1, 4, f); put32(f, 36 + 2 * n); fwrite("WAVE", 1, 4, f);
  fwrite("fmt ", 1, 4, f); put32(f, 16); put16(f, 1); put16(f, 1);
  put32(f, FS_AUDIO); put32(f, FS_AUDIO * 2); put16(f, 2); put16(f, 16);
  fwrite("data", 1, 4, f); put32(f, 2 * n);
  gint16 *b = g_new(gint16, n);
  for (gsize i = 0; i < n; i++) {
    double v = x[i] * 32767.0;
    b[i] = (gint16)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrint(v));
  }
  gboolean ok = fwrite(b, 2, n, f) == n;
  g_free(b);
  return fclose(f) == 0 && ok;
}

/* Returns the samples as floats (channel 0), NULL on error. */
static float *wav_read(const char *path, gsize *n_out) {
  gchar *d = NULL;
  gsize len = 0;
  if (!g_file_get_contents(path, &d, &len, NULL)) { return NULL; }
  if (len < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) { g_free(d); return NULL; }
  guint ch = 1, bits = 16, rate = 0;
  float *out = NULL;
  gsize p = 12;
  while (p + 8 <= len) {
    guint32 sz;
    memcpy(&sz, d + p + 4, 4);
    if (!memcmp(d + p, "fmt ", 4) && sz >= 16) {
      guint16 v;
      memcpy(&v, d + p + 10, 2); ch = v;
      memcpy(&rate, d + p + 12, 4);
      memcpy(&v, d + p + 22, 2); bits = v;
    } else if (!memcmp(d + p, "data", 4)) {
      if (bits != 16 || rate != FS_AUDIO) {
        fprintf(stderr, "%s: %u-bit %u Hz — need 16-bit %d Hz\n", path, bits, rate, FS_AUDIO);
        break;
      }
      gsize avail = MIN((gsize)sz, len - p - 8);
      gsize n = avail / (2 * ch);
      out = g_new(float, n);
      for (gsize i = 0; i < n; i++) {
        gint16 s;
        memcpy(&s, d + p + 8 + 2 * ch * i, 2);
        out[i] = s / 32768.0f;
      }
      *n_out = n;
      break;
    }
    p += 8 + sz + (sz & 1);
  }
  g_free(d);
  return out;
}

/* ---- render ------------------------------------------------------------- */

/* the key line's sta, t_on, t_off (and its tone's offset, Hz) */
static gboolean key_row(char **l, int *sta, double *a, double *b, double *df) {
  char **f = g_strsplit(*l, "\t", -1);
  const gboolean ok = g_strv_length(f) >= 4;
  if (ok) {
    *sta = atoi(f[0]);
    *a = g_ascii_strtod(f[1], NULL);
    *b = g_ascii_strtod(f[2], NULL);
    *df = g_ascii_strtod(f[3], NULL);
  }
  g_strfreev(f);
  return ok;
}

/* An FSK piece (KEYS.tsv's four-column line *l, split in f): the station's
 * one oscillator at pitch + df from t_on to t_off, its phase carried over
 * from the piece before (sta → phase in fsk); an edge rises only where the
 * line before is not this station's piece ending here, falls only where the
 * line after is not its piece starting here (scene.py writes a station's
 * pieces in order, one after another). */
static void fsk_row(GArray *st, GHashTable *buf, GHashTable *span, GHashTable *fsk, char **f, char **l,
                    gsize n, int rise) {
  const int sta = atoi(f[0]);
  float *x = g_hash_table_lookup(buf, GINT_TO_POINTER(sta));
  double pitch = 1000;
  for (guint i = 0; i < st->len; i++) {
    if (g_array_index(st, Sta, i).sta == sta) { pitch = g_array_index(st, Sta, i).pitch_hz; }
  }
  const double t0 = g_ascii_strtod(f[1], NULL), t1 = g_ascii_strtod(f[2], NULL);
  const double df = g_ascii_strtod(f[3], NULL);
  int ps; double pa, pb, pdf;
  gboolean rise_here = TRUE, fall_here = TRUE;
  double *ph = g_hash_table_lookup(fsk, GINT_TO_POINTER(sta));
  if (ph && fabs(ph[1] - t0) < 1e-6) { rise_here = FALSE; }   /* the station's last piece ended here */
  if (l[1] && key_row(l + 1, &ps, &pa, &pb, &pdf) && ps == sta && fabs(pa - t1) < 1e-6) { fall_here = FALSE; }
  if (!ph) {
    ph = g_new0(double, 2);                                    /* phase, the last piece's end */
    g_hash_table_insert(fsk, GINT_TO_POINTER(sta), ph);
  }
  gssize a = (gssize)lrint(t0 * FS_AUDIO), b = (gssize)lrint(t1 * FS_AUDIO);
  gssize *sp = g_hash_table_lookup(span, GINT_TO_POINTER(sta));
  if (!sp) {
    sp = g_new(gssize, 2);
    sp[0] = a; sp[1] = b + rise;
    g_hash_table_insert(span, GINT_TO_POINTER(sta), sp);
  }
  sp[0] = MIN(sp[0], a);
  sp[1] = MAX(sp[1], b + (fall_here ? rise : 0));
  const double w = 2 * M_PI * (pitch + df) / FS_AUDIO;
  const gssize end = fall_here ? b + rise : b;
  for (gssize k = a; x && k < end; k++) {
    double e = 1.0;
    if (rise_here && k - a < rise) { e = 0.5 - 0.5 * cos(M_PI * (k - a) / rise); }
    if (fall_here && k >= b) { e = 0.5 + 0.5 * cos(M_PI * (k - b) / rise); }
    if (k >= 0 && k < (gssize)n) { x[k] += (float)(AMP * e * sin(ph[0])); }
    ph[0] += w;
  }
  ph[0] = fmod(ph[0], 2 * M_PI);
  ph[1] = t1;
}

static int cmd_render(const char *keys, const char *stations, const char *dir) {
  GArray *st = read_stations(stations);
  if (g_dur <= 0) { fprintf(stderr, "no #dur in %s\n", stations); return 2; }
  gsize n = (gsize)ceil(g_dur * FS_AUDIO);
  char *txt = NULL;
  if (!g_file_get_contents(keys, &txt, NULL, NULL)) { fprintf(stderr, "cannot read %s\n", keys); return 2; }
  /* One buffer a station, filled from its key intervals. */
  GHashTable *buf = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
  for (guint i = 0; i < st->len; i++) {
    g_hash_table_insert(buf, GINT_TO_POINTER(g_array_index(st, Sta, i).sta), g_new0(float, n));
  }
  const int rise = (int)lrint(RISE_S * FS_AUDIO);
  /* each station's keyed span: only it (± 1 s for pathsim's delays and the
   * filters' tails) goes to a file — a caller on for 20 s of a 600-s scene
   * costs pathsim 22 s, not 600; DIR/s<sta>.t0 = the span's first sample */
  GHashTable *span = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
  GHashTable *fsk = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);   /* sta → phase */
  char **lines = g_strsplit(txt, "\n", -1);
  for (char **l = lines; *l; l++) {
    if (!**l || **l == '#') { continue; }
    char **f = g_strsplit(*l, "\t", -1);
    if (g_strv_length(f) >= 4) {
      fsk_row(st, buf, span, fsk, f, l, n, rise);
    } else if (g_strv_length(f) >= 3) {
      int sta = atoi(f[0]);
      float *x = g_hash_table_lookup(buf, GINT_TO_POINTER(sta));
      double pitch = 1000;
      for (guint i = 0; i < st->len; i++) {
        if (g_array_index(st, Sta, i).sta == sta) { pitch = g_array_index(st, Sta, i).pitch_hz; }
      }
      gssize a = (gssize)lrint(g_ascii_strtod(f[1], NULL) * FS_AUDIO);
      gssize b = (gssize)lrint(g_ascii_strtod(f[2], NULL) * FS_AUDIO);
      gssize *sp = g_hash_table_lookup(span, GINT_TO_POINTER(sta));
      if (!sp) {
        sp = g_new(gssize, 2);
        sp[0] = a; sp[1] = b + rise;
        g_hash_table_insert(span, GINT_TO_POINTER(sta), sp);
      }
      sp[0] = MIN(sp[0], a);
      sp[1] = MAX(sp[1], b + rise);
      for (gssize k = MAX(a, 0); x && k < b + rise && k < (gssize)n; k++) {
        double e = 1.0;
        if (k - a < rise) { e = 0.5 - 0.5 * cos(M_PI * (k - a) / rise); }
        if (k >= b) { e = 0.5 + 0.5 * cos(M_PI * (k - b) / rise); }
        /* the phase runs on the scene's clock: one oscillator a station */
        x[k] += (float)(AMP * e * sin(2 * M_PI * pitch * k / FS_AUDIO));
      }
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(txt);
  g_mkdir_with_parents(dir, 0755);
  for (guint i = 0; i < st->len; i++) {
    int sta = g_array_index(st, Sta, i).sta;
    const gssize *sp = g_hash_table_lookup(span, GINT_TO_POINTER(sta));
    if (!sp) { continue; }                   /* never keyed: no file, mix skips it */
    const gssize a0 = MAX(0, sp[0] - FS_AUDIO), a1 = MIN((gssize)n, sp[1] + FS_AUDIO);
    char *p = g_strdup_printf("%s/s%d.wav", dir, sta);
    float *x = g_hash_table_lookup(buf, GINT_TO_POINTER(sta));
    if (a1 <= a0 || !wav_write(p, x + a0, (gsize)(a1 - a0))) {
      fprintf(stderr, "cannot write %s\n", p);
      return 1;
    }
    g_free(p);
    p = g_strdup_printf("%s/s%d.t0", dir, sta);
    char num[32];
    g_snprintf(num, sizeof num, "%" G_GSSIZE_FORMAT "\n", a0);
    if (!g_file_set_contents(p, num, -1, NULL)) { fprintf(stderr, "cannot write %s\n", p); return 1; }
    g_free(p);
  }
  g_hash_table_destroy(buf);
  g_hash_table_destroy(span);
  g_hash_table_destroy(fsk);
  g_array_free(st, TRUE);
  return 0;
}

/* ---- mix ---------------------------------------------------------------- */

/* A windowed-sinc low-pass, ntaps odd, cutoff fc (cycles a sample). */
static double *lowpass(int ntaps, double fc) {
  double *h = g_new(double, ntaps);
  double s = 0;
  const int m = ntaps / 2;
  for (int i = 0; i < ntaps; i++) {
    const int k = i - m;
    const double sinc = k == 0 ? 2 * fc : sin(2 * M_PI * fc * k) / (M_PI * k);
    const double w = 0.42 - 0.5 * cos(2 * M_PI * i / (ntaps - 1)) + 0.08 * cos(4 * M_PI * i / (ntaps - 1));
    h[i] = sinc * w;
    s += h[i];
  }
  for (int i = 0; i < ntaps; i++) { h[i] /= s; }
  return h;
}

static double gauss(GRand *r) {
  double u = g_rand_double_range(r, 1e-300, 1.0), v = g_rand_double(r);
  return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

/* One station's blocks, split among threads by stride: a block writes only
 * its own samples (z at 8 kHz, then the scene's at RATE), so every output
 * is the same sum in the same station order as one thread — the file is
 * byte for byte the single thread's (MIX_THREADS, default 4). */
typedef struct {
  int stage, th, nth;
  gsize nblk, blk, na_s, off, n;
  int up, na, nb;
  const gboolean *use;
  const double *ha, *hb;
  const float *mr, *mi;
  float *zr, *zi, *iq;
  double scale, shift;
  int rate;
} MixJob;

static gpointer mix_work(gpointer data) {
  const MixJob *J = data;
  for (gsize b = (gsize)J->th; b < J->nblk; b += (gsize)J->nth) {
    if (!J->use[b]) { continue; }
    if (J->stage == 1) {
      for (gsize k = b * J->blk; k < MIN((b + 1) * J->blk, J->na_s); k++) {
        double sr = 0, si = 0;
        for (int q = 0; q < J->na; q++) {
          const gssize m = (gssize)k - q + J->na / 2;
          if (m < 0 || m >= (gssize)J->na_s) { continue; }
          sr += J->ha[q] * J->mr[m];
          si += J->ha[q] * J->mi[m];
        }
        J->zr[k] = (float)sr;
        J->zi[k] = (float)si;
      }
      continue;
    }
    const int up = J->up, nb = J->nb;
    for (gsize o = b * J->blk * up; o < MIN((b + 1) * J->blk, J->na_s) * up && o + J->off * up < J->n; o++) {
      double re = 0, im = 0;
      const int ph0 = (int)(((gssize)o + nb / 2) % up);
      for (int j = ph0; j < nb; j += up) {
        const gssize m = ((gssize)o - j + nb / 2) / up;
        if (m < 0 || m >= (gssize)J->na_s) { continue; }
        re += J->hb[j] * J->zr[m];
        im += J->hb[j] * J->zi[m];
      }
      re *= up;
      im *= up;
      const gsize og = o + J->off * up;      /* the scene's sample */
      const double ph = 2 * M_PI * J->shift * (double)og / J->rate;
      const double c = cos(ph), sn = sin(ph);
      J->iq[2 * og]     += (float)(J->scale * (re * c - im * sn));
      J->iq[2 * og + 1] += (float)(J->scale * (re * sn + im * c));
    }
  }
  return NULL;
}

/* both stages of one station, nth threads (fewer for a short station) */
static void mix_run(MixJob *proto, int nth) {
  gsize nuse = 0;
  for (gsize b = 0; b < proto->nblk; b++) { nuse += proto->use[b]; }
  if (nuse < 32) { nth = 1; }
  MixJob J[64];
  GThread *th[64];
  nth = CLAMP(nth, 1, 64);
  for (int stage = 1; stage <= 2; stage++) {
    for (int i = 0; i < nth; i++) {
      J[i] = *proto;
      J[i].stage = stage;
      J[i].th = i;
      J[i].nth = nth;
      th[i] = i ? g_thread_new("mix", mix_work, &J[i]) : NULL;
    }
    mix_work(&J[0]);
    for (int i = 1; i < nth; i++) { g_thread_join(th[i]); }
  }
}

static int cmd_mix(int argc, char **argv) {
  if (argc < 9) {
    fprintf(stderr, "usage: mix STATIONS.tsv DIR OUT.cf32 RATE CENTER_HZ START_UNIX SEED\n");
    return 2;
  }
  GArray *st = read_stations(argv[2]);
  const char *dir = argv[3], *out = argv[4];
  const int rate = atoi(argv[5]);
  const double center = g_ascii_strtod(argv[6], NULL);
  const double start_unix = g_ascii_strtod(argv[7], NULL);
  const guint seed = (guint)g_ascii_strtoull(argv[8], NULL, 10);
  if (rate % FS_AUDIO) { fprintf(stderr, "rate must be a multiple of %d\n", FS_AUDIO); return 2; }
  const int up = rate / FS_AUDIO;
  const char *mt = g_getenv("MIX_THREADS");
  const int nthreads = mt ? atoi(mt) : 4;
  if (g_dur <= 0) { fprintf(stderr, "no #dur in %s\n", argv[2]); return 2; }
  const gsize n = (gsize)ceil(g_dur * rate);
  float *iq = g_new(float, 2 * n);

  /* The noise: white, complex, N500 in 500 Hz. */
  GRand *r = g_rand_new_with_seed(seed);
  const double sig = sqrt(N500 * rate / 500.0 / 2.0);  /* each of I and Q */
  for (gsize i = 0; i < 2 * n; i++) { iq[i] = (float)(sig * gauss(r)); }
  g_rand_free(r);

  /* Audio → complex baseband at 0 Hz (the tone's pitch shifted down, a
   * 400-Hz low-pass at 8 kHz takes the mirror off), up to RATE (zeros
   * between, the same low-pass at RATE takes the images off), then to the
   * station's RF frequency. Only the stretches the station is on. */
  const int na = 63, nb = 31 * up | 1;
  double *ha = lowpass(na, 400.0 / FS_AUDIO);
  double *hb = lowpass(nb, 400.0 / rate);
  for (guint s = 0; s < st->len; s++) {
    const Sta *t = &g_array_index(st, Sta, s);
    char *p = g_strdup_printf("%s/s%d.ps.wav", dir, t->sta);
    if (!g_file_test(p, G_FILE_TEST_EXISTS)) {
      g_free(p);
      p = g_strdup_printf("%s/s%d.wav", dir, t->sta);
    }
    char *tp = g_strdup_printf("%s/s%d.t0", dir, t->sta);
    char *tt = NULL;
    gsize off = 0;                           /* the file's first sample in the scene (8 kHz) */
    if (g_file_get_contents(tp, &tt, NULL, NULL)) { off = (gsize)g_ascii_strtoull(tt, NULL, 10); }
    g_free(tt);
    if (!g_file_test(p, G_FILE_TEST_EXISTS) && !g_file_test(tp, G_FILE_TEST_EXISTS)) {
      g_free(p); g_free(tp);
      continue;                              /* never keyed */
    }
    g_free(tp);
    gsize na_s = 0;
    float *x = wav_read(p, &na_s);
    if (!x) { fprintf(stderr, "cannot read %s\n", p); return 1; }
    g_free(p);
    /* key-down: a sine of AMP → AMP/2 complex after the mirror goes; the
     * preset's mean gain taken out, the station's SNR put in */
    const double a_c = sqrt(N500 * pow(10, t->snr_db / 10.0));
    const double scale = a_c / (AMP / 2) / sqrt(pow(10, t->gain_db / 10.0));
    const double shift = t->rf_hz - center;
    /* 1) the 8-kHz baseband z = LPF{x·e^{−j2π pitch t}}, only where the
     *    station (or the filter's tail of it) is on */
    const gsize blk = FS_AUDIO / 10;
    const gsize nblk = (na_s + blk - 1) / blk;
    gboolean *act = g_new0(gboolean, nblk + 2);
    for (gsize b = 0; b < nblk; b++) {
      for (gsize k = b * blk; k < MIN((b + 1) * blk, na_s); k++) {
        if (fabsf(x[k]) > 1e-5f) { act[b] = TRUE; break; }
      }
    }
    /* a block next to an active one carries the filters' tails */
    gboolean *use = g_new0(gboolean, nblk);
    for (gsize b = 0; b < nblk; b++) {
      use[b] = act[b] || (b > 0 && act[b - 1]) || act[b + 1];
    }
    float *zr = g_new0(float, na_s), *zi = g_new0(float, na_s);
    float *mr = g_new0(float, na_s), *mi_ = g_new0(float, na_s);
    for (gsize k = 0; k < na_s; k++) {
      if (x[k] == 0.0f) { continue; }
      const double ph = -2 * M_PI * t->pitch_hz * (double)(k + off) / FS_AUDIO;
      mr[k] = (float)(x[k] * cos(ph));
      mi_[k] = (float)(x[k] * sin(ph));
    }
    MixJob mj = { .nblk = nblk, .blk = blk, .na_s = na_s, .off = off, .n = n, .up = up, .na = na, .nb = nb,
                  .use = use, .ha = ha, .hb = hb, .mr = mr, .mi = mi_, .zr = zr, .zi = zi, .iq = iq,
                  .scale = scale, .shift = shift, .rate = rate };
    mix_run(&mj, nthreads);
    g_free(act); g_free(use);
    g_free(zr); g_free(zi); g_free(mr); g_free(mi_);
    g_free(x);
  }
  g_free(ha);
  g_free(hb);

  FILE *f = fopen(out, "wb");
  if (!f || fwrite(iq, sizeof(float), 2 * n, f) != 2 * n || fclose(f)) {
    fprintf(stderr, "cannot write %s\n", out);
    return 1;
  }
  g_free(iq);
  char *mp = g_strdup_printf("%s.meta", out);
  GDateTime *dt = g_date_time_new_from_unix_utc((gint64)start_unix);
  char *ds = g_date_time_format(dt, "%Y-%m-%d %H:%M:%S +0000");
  char *meta = g_strdup_printf(
      "file: %s\nstart: %s\nstart_unix: %.0f\nsource: ionospotter-pileup-sim (synthetic; pathsim channel)\n"
      "format: cf32 interleaved I,Q — TRUE spectrum orientation\ncenter_hz: %.0f\nrate_hz: %d\n"
      "clock_ppm: 0.000\nframes: %" G_GSIZE_FORMAT "\nduration_s: %.1f\n---\n",
      out, ds, start_unix, center, rate, n, g_dur);
  g_file_set_contents(mp, meta, -1, NULL);
  g_free(meta);
  g_free(ds);
  g_date_time_unref(dt);
  g_free(mp);
  g_array_free(st, TRUE);
  return 0;
}

/* power IN.wav OUT.wav: the mean power gain OUT/IN in dB — a channel
 * preset's on a long carrier (run.sh's calibration). */
static int cmd_power(const char *a, const char *b) {
  gsize na = 0, nb = 0;
  float *x = wav_read(a, &na), *y = wav_read(b, &nb);
  if (!x || !y) { fprintf(stderr, "cannot read %s / %s\n", a, b); return 1; }
  double pa = 0, pb = 0;
  for (gsize i = 0; i < na; i++) { pa += (double)x[i] * x[i]; }
  for (gsize i = 0; i < nb; i++) { pb += (double)y[i] * y[i]; }
  printf("%.3f\n", 10 * log10(pb / pa));
  g_free(x);
  g_free(y);
  return 0;
}

int main(int argc, char **argv) {
  if (argc >= 5 && !strcmp(argv[1], "render")) { return cmd_render(argv[2], argv[3], argv[4]); }
  if (argc >= 4 && !strcmp(argv[1], "power")) { return cmd_power(argv[2], argv[3]); }
  if (argc >= 2 && !strcmp(argv[1], "mix")) { return cmd_mix(argc, argv); }
  fprintf(stderr, "usage: ionospotter-pileup-sim render KEYS.tsv STATIONS.tsv DIR\n"
                  "       ionospotter-pileup-sim mix STATIONS.tsv DIR OUT.cf32 RATE CENTER_HZ START_UNIX SEED\n");
  return 2;
}
