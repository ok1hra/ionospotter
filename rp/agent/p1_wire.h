/* rp/agent/p1_wire.h — HPSDR Protocol 1 as Pavel Demin's sdr_receiver_hpsdr
 * speaks it (docs/HPSDR-P1.md), and what IonoSpotter adds to it, in one place
 * for both ends: the PC's shared IQ (src/headless/p1share.c, docs/SHARE.md),
 * which answers as a Red Pitaya, and the client that reads a board or a share
 * (src/engine/hpsdr_p1.c). Plain C, no library: the agent may take it too.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#ifndef SK_P1_WIRE_H
#define SK_P1_WIRE_H

#include <stdint.h>
#include <string.h>

#define P1W_PORT       1024
#define P1W_DISC_BYTES 60          /* a discovery reply, Pavel's length       */

/* A request whose padding says SKRP (bytes 4..7 — byte 3 belongs to the
 * command, so Pavel's server answers it as a plain discovery) comes from an
 * IonoSpotter. The board's agent answers it with "SKRP" at 0x14 (hpsdr_p1.c
 * parse_discovery). IonoSpotter's shared IQ answers it with byte 2 = 3 (busy)
 * whatever its state — an IonoSpotter that does not know a share never takes
 * it by itself — and with this after Pavel's 20 bytes: */
#define P1W_SKSH_OFF         0x14  /* "SKSH"                                  */
#define P1W_SKSH_PROTO       0x18  /* the share's protocol, P1W_SKSH_PROTO_NOW */
#define P1W_SKSH_STATE       0x19  /* 0 = a start from the asker is taken,
                                      1 = full                                */
#define P1W_SKSH_CLIENTS     0x1A  /* clients streaming now                   */
#define P1W_SKSH_MAX         0x1B  /* clients at most                         */
#define P1W_SKSH_NONCE       0x1C  /* 8 bytes: the instance — a client never
                                      starts on its own process's share        */
#define P1W_SKSH_VERSION     0x24  /* 3 bytes: IonoSpotter's version           */
#define P1W_SKSH_BANDS       0x27  /* bands shared                            */
#define P1W_SKSH_END         0x28
#define P1W_SKSH_NONCE_BYTES 8
#define P1W_SKSH_PROTO_NOW   1

/* The start an IonoSpotter sends to a share: EF FE 04 01, "SKSH" in bytes
 * 4..7, then its protocol and flags (a board never gets it — the client
 * knows a share from its reply). */
#define P1W_START_SKSH_PROTO 8
#define P1W_START_SKSH_FLAGS 9
#define P1W_START_F_KEEPALIVE 0x01 /* it sends its control words every second
                                      while it streams: 5 s without = gone     */
#define P1W_START_F_STAMP     0x02 /* stamp its packets as the agent's marked
                                      stream (p1w_ep6_stamp): its phased bands
                                      pair IN1 and IN2 by the sample's index   */

static inline int p1w_is_sksh(const uint8_t *d, long n) {
  return n >= P1W_SKSH_END && memcmp(d + P1W_SKSH_OFF, "SKSH", 4) == 0;
}

/* ---- Pavel's server, as the board's agent serves it (ionospotter-rp.c) ---- */

#define P1W_PKT_BYTES     1032     /* EP2 and EP6: EF FE 01 02|06, seq, 2 frames */
#define P1W_FRAME_BYTES   512      /* 7F 7F 7F C0..C4 + 504 bytes               */
#define P1W_FRAME_PAYLOAD 504
#define P1W_NYQ_HZ        61440000u /* a frequency word above: the last one stays */

/* The discovery reply: EF FE <2 idle | 3 busy> mac[6] 25 1 "R_PITAYA" 8, then
 * zeros to 60 bytes (board id 1 = Hermes: one ADC, so a program never sends
 * the ADC word to it). */
static inline void p1w_discovery_reply(uint8_t out[P1W_DISC_BYTES], const uint8_t mac[6], int busy) {
  static const uint8_t head[20] = { 0xEF, 0xFE, 2, 0, 0, 0, 0, 0, 0, 25, 1,
                                    'R', '_', 'P', 'I', 'T', 'A', 'Y', 'A', 8 };
  memset(out, 0, P1W_DISC_BYTES);
  memcpy(out, head, sizeof(head));
  out[2] = busy ? 3 : 2;
  memcpy(out + 3, mac, 6);
}

/* The EP6 frames' C&C headers, one after another frame by frame (Pavel's
 * cycle of five: status, then four constant ones). */
static const uint8_t P1W_EP6_HEADER[40] = {
  127, 127, 127, 0, 0, 33, 17, 25,
  127, 127, 127, 8, 0, 0, 0, 0,
  127, 127, 127, 16, 0, 0, 0, 0,
  127, 127, 127, 24, 0, 0, 0, 0,
  127, 127, 127, 32, 66, 66, 66, 66,
};
#define P1W_EP6_HEADERS 5

/* The C&C headers of a stamped packet in place of the cycle above — the
 * agent's marked stream (docs/REDPITAYA.md "Paired streams"): frame 1
 * 7F 7F 7F 78 epoch idx[47:40] idx[39:32] flags, frame 2 7F 7F 7F 80
 * idx[31:0]; idx = the packet's first sample since the epoch began, every
 * receiver's (hpsdr_p1.c reads it). */
static inline void p1w_ep6_stamp(uint8_t *f1, uint8_t *f2, uint8_t epoch, uint64_t idx, uint8_t flags) {
  const uint8_t h1[8] = { 127, 127, 127, 0x78, epoch, (uint8_t)(idx >> 40), (uint8_t)(idx >> 32), flags };
  const uint8_t h2[8] = { 127, 127, 127, 0x80, (uint8_t)(idx >> 24), (uint8_t)(idx >> 16), (uint8_t)(idx >> 8),
                          (uint8_t)idx };
  memcpy(f1, h1, 8);
  memcpy(f2, h2, 8);
}

static inline unsigned p1w_rate_hz(unsigned code) { return 48000u << (code & 3); }
/* samples a frame carries for nrx receivers: I[3] Q[3] each + a mic word */
static inline unsigned p1w_per_frame(unsigned nrx) { return P1W_FRAME_PAYLOAD / (6 * nrx + 2); }
/* packets a second at rate_hz for nrx receivers */
static inline double p1w_pps(unsigned rate_hz, unsigned nrx) {
  return (double)rate_hz / (2.0 * p1w_per_frame(nrx));
}

/* What a client's EP2 frames set (Pavel's process_ep2: the rate word, the
 * receivers' frequencies, the ADC word; MOX — C0 bit 0 — ignored). */
typedef struct {
  unsigned nrx;                    /* 1 … 8                                     */
  unsigned rate_code;              /* 0 = 48 kHz … 3 = 384 kHz                   */
  uint32_t hz[8];                  /* RX1 … RX8                                 */
  uint8_t  adc[2];                 /* the ADC word's C1, C2: 2 bits a receiver, 1 = IN2 */
  int      adc_seen;               /* the client sent one                        */
} P1wLayout;

static inline void p1w_layout_init(P1wLayout *l) {
  memset(l, 0, sizeof(*l));
  l->nrx = 1;
}

/* One EP2 frame (f = its C0): 1 when it changed the layout. */
static inline int p1w_ep2_frame(P1wLayout *l, const uint8_t *f) {
  const unsigned c0 = f[0] & 0xFE;
  if (c0 == 0x00) {
    const unsigned nrx = ((f[4] >> 3) & 7) + 1, rc = f[1] & 3;
    const int ch = nrx != l->nrx || rc != l->rate_code;
    l->nrx = nrx;
    l->rate_code = rc;
    return ch;
  }
  if (c0 == 0x1C) {
    const int ch = !l->adc_seen || l->adc[0] != f[1] || l->adc[1] != f[2];
    l->adc[0] = f[1];
    l->adc[1] = f[2];
    l->adc_seen = 1;
    return ch;
  }
  int rx = -1;
  if (c0 >= 0x04 && c0 <= 0x10) { rx = (int)(c0 - 0x04) / 2; }
  else if (c0 == 0x24) { rx = 7; }
  if (rx < 0) { return 0; }
  const uint32_t hz = (uint32_t)f[1] << 24 | (uint32_t)f[2] << 16 | (uint32_t)f[3] << 8 | f[4];
  if (hz > P1W_NYQ_HZ || hz == l->hz[rx]) { return 0; }
  l->hz[rx] = hz;
  return 1;
}

/* Receiver r on IN2 by the ADC word (2 bits a receiver: 1 = IN2) */
static inline int p1w_layout_in2(const P1wLayout *l, unsigned r) {
  return l->adc_seen && ((l->adc[r / 4] >> (2 * (r % 4))) & 3) == 1;
}

#endif /* SK_P1_WIRE_H */
