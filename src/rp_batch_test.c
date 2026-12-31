/* rp_batch_test.c — the Red Pitaya agent's ring reader, word by word
 * (rp/agent/ionospotter-rp.c sk_reader, sk_word): the slots' positions seen
 * once a batch must leave everything as seeing them at every sample does.
 *
 * Built twice, with SK_BATCH_BURSTS 0 (at every sample, as until agent 0.14:
 * the reference) and 16 (what a board runs); tests/rp-batch.sh runs both and
 * compares. The agent's source is included with its main renamed: no thread,
 * no socket, no board — the reader and SKRS's sender run in turns on a ring
 * in memory, and their usleep() brings each back here.
 *
 *   replay FILE        22 streams at 48 … 384 kHz, 4 512 kS/s, 1.28 s: what the
 *                      sender sends goes into FILE; every sample at its place,
 *                      no position seen before its sample is there
 *   edge GAP AT N      the safe span 0, 1, 15, 16, 17 and 35 bursts long, then N
 *                      bursts with GAP ticks missing in the one AT: 16 = the
 *                      writer lapped us, the rest is not read, a new sync
 *   fuzz SEED          random words (gaps, repeats, rates that change, slots off
 *                      and on, the packer's helpers, a ring that stood, holes in
 *                      the ticks, unknown and fast words, half of them with the
 *                      indexes going past 2^32): the whole state after
 *                      every look at the ring goes to stdout
 *   round              a slot whose words come again when its rate's index has gone
 *                      2^32 on meanwhile: a new timeline, not the next sample
 *   heads              a word with each of the 65 536 beginnings, after a sync and
 *                      among samples: the state goes to stdout
 *   helpers            the fast variant with 48 kHz slots alone, whose packer
 *                      sk_program keeps going with words nobody wants
 *
 * replay and edge are Pavel OK2PMU's tests (replay.c, boundary.c, 2026-12-31),
 * with which the change came; the others are IonoSpotter's.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <inttypes.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef SK_BATCH_BURSTS
#error "build it with -DSK_BATCH_BURSTS=0 and =16 (meson.build)"
#endif

static int     idle(void);
static ssize_t datagram(const void *p, size_t n);
static void    seen(const volatile void *p, size_t size, uint64_t v);

#define usleep(us) ((void)(us), idle())
#define sendto(fd, p, n, flags, to, len) ((void)(to), datagram((p), (n)))
#define sendmsg(fd, mh, flags) datagram((mh)->msg_iov->iov_base, (mh)->msg_iov->iov_len)
#define __atomic_store_n(p, v, order)                                   \
  do {                                                                  \
    __typeof__(*(p)) v_ = (v);                                          \
    seen((p), sizeof(*(p)), (uint64_t)v_);                              \
    __atomic_store_n((p), v_, (order));                                 \
  } while (0)
#define main agent_main
#include "../rp/agent/ionospotter-rp.c"
#undef main
#undef __atomic_store_n
#undef sendmsg
#undef sendto
#undef usleep

#define NEED(cond)                                                      \
  do {                                                                  \
    if (!(cond)) {                                                      \
      fprintf(stderr, "rp_batch_test.c:%d: not so: %s\n", __LINE__, #cond); \
      exit(1);                                                          \
    }                                                                   \
  } while (0)

/* ---- the agent's threads in turns --------------------------------------------- */

static jmp_buf back;
static enum { IN_TEST, IN_READER, IN_SENDER } turn;

/* The reader sleeps inside sk_sync too: only with the FPGA running (ctrl 5) is
 * it done with the ring. */
static int idle(void) {
  if (turn == IN_SENDER || (turn == IN_READER && sk.ctrl == 5u)) { longjmp(back, 1); }
  return 0;
}

static uint64_t stores;                /* positions made seen */
static int      in_order;              /* … each looked at: is its sample there? */

static void seen(const volatile void *p, size_t size, uint64_t v) {
  const char *a = (const char *)(uintptr_t)p, *slots = (const char *)sk.slot;
  if (size != 8 || turn != IN_READER || !slots || a < slots || a >= slots + SK_MAX * sizeof(SkSlot)) { return; }
  const SkSlot *x = &sk.slot[(size_t)(a - slots) / sizeof(SkSlot)];
  NEED(p == &x->wr);
  stores++;
  if (in_order && v) { NEED(x->w[(v - 1) % SK_BUF] >> 48 == ((v - 1) & 0xffff)); }
}

static void read_ring(void) {
  turn = IN_READER;
  if (!setjmp(back)) { sk_reader(NULL); }
  turn = IN_TEST;
  for (int s = 0; s < sk.nslots && SK_BATCH_BURSTS; s++) {       /* nothing is held over a sleep */
    NEED(ahead.slot[s].next == (uint32_t)sk.slot[s].wr && ahead.slot[s].shown == ahead.slot[s].next);
  }
}

static FILE    *out;
static uint64_t datagrams;

static ssize_t datagram(const void *p, size_t n) {
  const uint8_t *d = p;
  const size_t dsize = SKRS_HDR + 6 * SKRS_MAXN;
  NEED(turn == IN_SENDER && n && n % dsize == 0);
  for (size_t at = 0; at < n; at += dsize, datagrams++) {
    NEED(memcmp(d + at, "SKRS", 4) == 0 && !(d[at + 7] & 1));      /* none lost */
  }
  NEED(!out || fwrite(p, 1, n, out) == n);
  return (ssize_t)n;
}

static void send_all(void) {
  turn = IN_SENDER;
  if (!setjmp(back)) { skrs_send_thread(NULL); }
  turn = IN_TEST;
}

/* ---- the FPGA's words --------------------------------------------------------- */

static uint32_t at_word;               /* the writer's place, in words since the sync */

static void put(uint64_t w) { sk.sim_ring[at_word++ % (SK_RING_SIZE / 8)] = w; }

static uint64_t sample(unsigned s, uint64_t idx) {
  return (idx * 0x123456788765ull ^ (0xc001ull * (s + 1)) << 26) & 0xffffffffffffull;
}

static void put_iq(unsigned s, unsigned r, uint64_t idx) {
  const uint64_t vc = idx & 127;
  put((64 + ((uint64_t)r << 4) + (vc & 15)) << 56 | (vc >> 4) << 53 | (uint64_t)s << 48 | sample(s, idx));
}

static void put_tick(uint64_t n) { put(0xffull << 56 | __builtin_bswap64(n) >> 16); }

/* The writer's counter: two bursts further than what is whole. */
static void show(void) { sk.sim_sts[2] = (at_word / 16 + 2) & (SK_NBURSTS - 1); }

static void start(int nslots, int nfast) {
  sk.on = sk.sim = hw.sim = 1;
  sk.nslots = nslots;
  sk.nfast = nfast;
  sk.cfg = sk.sim_cfg;
  sk.sts = sk.sim_sts;
  sk.sim_ring = calloc(1, SK_RING_SIZE);
  sk.slot = calloc(SK_MAX, sizeof(SkSlot));
  fx = nfast ? calloc((size_t)nfast, sizeof(Fx)) : NULL;
  NEED(sk.sim_ring && sk.slot && (fx || !nfast) && pthread_mutex_init(&sk.lock, NULL) == 0);
  sk_sync();
}

/* ---- replay, edge (Pavel OK2PMU's) -------------------------------------------- */

#define NST 22
static const unsigned khz[NST / 2] = { 96, 384, 48, 192, 96, 192, 48, 384, 48, 384, 384 };
static const uint32_t hz[NST / 2] = { 1843194,  3681987,  5352731,  7086375,  10145465, 14090951,
                                      18090687, 21181926, 24912663, 28181902, 50181825 };
static uint64_t idx4[4];               /* each rate's next vector */

/* 11 bands on both inputs, nt ticks of them, read and sent every millisecond. */
static void run_streams(unsigned nt) {
  ninst = skrf = 1;
  start(24, 0);
  inst[0].rate = &inst[0].s_rate;
  inst[0].s_rate = 160;
  struct sockaddr_in from = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
  uint8_t b[7 + NST * 7] = { 'S', 'K', 'R', 'C', 1, 1, NST };
  for (unsigned i = 0; i < NST; i++) {
    uint8_t *q = b + 7 + i * 7;
    const uint32_t f = htonl(hz[i / 2]);
    q[0] = (uint8_t)(i + 1);
    memcpy(q + 1, &f, 4);
    q[5] = (uint8_t)__builtin_ctz(khz[i / 2] / 48);
    q[6] = (uint8_t)(1 + i % 2);
  }
  NEED(skrs_start_locked(&from, b, sizeof(b)) == 1);
  sk_program();
  for (unsigned i = 0; i < NST; i++) {
    const SkrsStream *x = &skrs.st[i];
    NEED((384u >> x->stage) == khz[i / 2] && (sk.cfg[3 + x->stage] >> x->slot) & 1);
  }
  in_order = 1;
  for (unsigned t = 1; t <= nt; t++) {
    for (unsigned r = 0; r < 4; r++) {
      for (unsigned j = 0; j < 8u >> r; j++, idx4[r]++) {
        for (unsigned s = 0; s < 24; s++) {
          if ((sk.cfg[3 + r] >> s) & 1) { put_iq(s, r, idx4[r]); }
        }
      }
    }
    put_tick(t);
    if (t % 256 == 0) { put(0xfe00000012345678ull); }
    if (t % 48 == 0) {
      show();
      read_ring();
      send_all();
    }
  }
  in_order = 0;
  NEED(at_word % 16 == 0 && sk.words == 94ull * nt && sk.ticks == nt && sk.peak_words == nt / 256);
  NEED(!sk.unknown && !sk.overruns && !sk.missing && sk.syncs == 1);
  for (unsigned i = 0; i < NST; i++) {
    const unsigned s = (unsigned)skrs.st[i].slot;
    const uint64_t n = (uint64_t)nt * (khz[i / 2] / 48);
    NEED(sk.slot[s].wr == n);
    for (uint64_t k = n > SK_BUF ? n - SK_BUF : 0; k < n; k++) {
      NEED(sk.slot[s].w[k % SK_BUF] == (sample(s, k) | (k & 0xffff) << 48));
    }
  }
}

static void replay(const char *path) {
  out = fopen(path, "wb");
  NEED(out);
  run_streams(61440);
  NEED(fclose(out) == 0);
  printf("samples %" PRIu64 " positions %" PRIu64 " datagrams %" PRIu64 " wraps %u\n", sk.words, stores,
         datagrams, at_word / (SK_RING_SIZE / 8));
}

static void edge(unsigned gap, unsigned at, unsigned n) {
  const unsigned nt = 12288;           /* to the end of a burst */
  run_streams(nt);
  const unsigned s = (unsigned)skrs.st[0].slot, r = (unsigned)skrs.st[0].stage;
  uint64_t idx = idx4[r], tick = nt, words = sk.words;
  static const unsigned span[] = { 0, 1, 15, 16, 17, 35 };
  for (unsigned i = 0; i < sizeof(span) / sizeof(span[0]); i++) {
    for (unsigned k = 0; k < 16 * span[i]; k++) { put_iq(s, r, idx++); }
    words += 16 * span[i];
    show();
    read_ring();
    NEED(sk.slot[s].wr == idx && sk.words == words && sk.rd_burst == ((at_word / 16) & (SK_NBURSTS - 1)));
  }
  /* a burst: a sample, 14 ticks, a sample; the hole after two of the ticks */
  for (unsigned j = 0; j < n; j++) {
    put_iq(s, r, idx++);
    for (unsigned k = 1; k < 15; k++) {
      if (j == at && k == 3) { tick += gap; }
      put_tick(++tick);
    }
    put_iq(s, r, idx++);
  }
  show();
  read_ring();
  NEED(!sk.lapped);
  if (gap >= SK_TICK_HOLE) {           /* the burst it was in to its end, no other one */
    NEED(sk.overruns == 1 && sk.syncs == 2 && sk.words == words + 2 * (at + 1) && sk.rd_burst == 0);
    for (int k = 0; k < sk.nslots; k++) { NEED(sk.slot[k].wr == 0 && sk.slot[k].stage == -1); }
  } else {
    NEED(sk.overruns == 0 && sk.syncs == 1 && sk.words == words + 2 * n && sk.slot[s].wr == idx);
  }
}

/* ---- fuzz, helpers ------------------------------------------------------------- */

static uint64_t rng;
static unsigned rnd(unsigned n) {
  rng ^= rng << 13;
  rng ^= rng >> 7;
  rng ^= rng << 17;
  return (unsigned)((rng >> 11) % n);
}

static uint64_t buffers_hash(void) {
  uint64_t h = 1469598103934665603ull;
  for (int s = 0; s < sk.nslots; s++) {
    for (unsigned k = 0; k < SK_BUF; k++) { h = (h ^ sk.slot[s].w[k]) * 1099511628211ull; }
  }
  return h;
}

static void say_state(unsigned n, int whole) {
  printf("%u: %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %u %d |", n, sk.words,
         sk.missing, sk.ticks, sk.peak_words, sk.unknown, sk.overruns, sk.syncs, sk.rd_burst, sk.stale);
  for (int s = 0; s < sk.nslots; s++) {
    const SkSlot *x = &sk.slot[s];
    printf(" %" PRIu64 "/%u/%d/%d", x->wr, x->gen, x->stage, sk.fresh[s]);
  }
  if (whole) { printf(" %016" PRIx64, buffers_hash()); }
  putchar('\n');
}

/* Rate r's next vector is this one, as if the FPGA had run that long. */
static void index_at(int r, uint64_t idx) {
  sk.stage_have[r] = 1;
  sk.stage_idx[r] = idx - 1;
  ahead.last[4 + r] = (uint32_t)(idx - 1);
}

static void fuzz(uint64_t seed) {
  rng = 88172645463325252ull ^ seed * 0x9e3779b97f4a7c15ull;
  const int fast = (int)rnd(2);
  start(fast ? 16 : 24, fast ? 4 : 0);
  int rate[SK_MAX];                    /* -1 = off */
  unsigned off[SK_MAX] = { 0 };        /* this many of its samples never come */
  uint32_t helper = 0;                 /* 48 kHz slots whose 192 kHz words come too */
  uint64_t v[4] = { 0 }, fv = 0, t = 0;
  for (int s = 0; s < sk.nslots; s++) {
    rate[s] = (int)rnd(5) - 1;
    if (rate[s] >= 0) { sk.want[s] = (uint8_t)rate[s]; }
  }
  const unsigned nt = 24000;
  if (rnd(2)) {
    for (int r = 0; r < 4; r++) { index_at(r, v[r] = (1ull << 32) - (8u >> r) * (1 + rnd(nt))); }
  }
  for (unsigned n = 1; n <= nt; n++) {
    t++;
    if (!rnd(300)) {
      const unsigned s = rnd((unsigned)sk.nslots);
      rate[s] = (int)rnd(5) - 1;
      if (rate[s] >= 0) {
        sk.want[s] = (uint8_t)rate[s];
        if (rnd(2)) { sk.fresh[s] = 1; }
      }
    }
    if (!rnd(500)) {
      static const unsigned gap[] = { 1, 2, 127, 4095, 4096, 4097, 5000 };
      off[rnd((unsigned)sk.nslots)] = gap[rnd(7)];
    }
    if (!rnd(2000)) { v[rnd(4)] += 16 * (1 + rnd(7)); }   /* a whole rate's vectors */
    if (!rnd(700)) { helper ^= 1u << rnd((unsigned)sk.nslots); }
    if (!rnd(3000)) { t += rnd(20); }                     /* from 16 on: lapped */
    if (!rnd(4000)) {                                     /* the packer stood */
      sk.runs_at = (uint32_t)t + rnd(200);
      sk.stale = 1;
    }
    if (!rnd(900)) { put((uint64_t)rnd(64) << 56 | rnd(1000)); }
    for (int r = 0; r < 4; r++) {
      for (int j = 0; j < 8 >> r; j++, v[r]++) {
        for (int s = 0; s < sk.nslots; s++) {
          if (rate[s] == r) {
            if (off[s]) { off[s]--; continue; }
            put_iq((unsigned)s, (unsigned)r, v[r]);
            if (!rnd(20000)) { put_iq((unsigned)s, (unsigned)r, v[r]); }   /* twice */
          } else if (r == 1 && rate[s] == 3 && (helper >> s) & 1) {
            put_iq((unsigned)s, 1, v[1]);
          }
        }
      }
    }
    put_tick(t);
    if (fast && n % 4 == 0) {
      for (uint64_t ss = 0; ss < 3; ss++) {
        put((0x80 | ss << 2 | (fv & 3)) << 56 | ((fv >> 2) & 0xff) << 48 | (fv * 77 & 0xffffffffffffull));
      }
      fv++;
    }
    if (n % 256 == 0) { put(0xfe00000000001234ull); }
    if (!rnd(60) || n == nt) {
      const uint64_t syncs = sk.syncs;
      show();
      read_ring();
      say_state(n, !rnd(40) || n == nt);
      if (sk.syncs != syncs) { at_word = 0; }             /* the ring begins anew */
    }
  }
}

static void words_of(unsigned s, uint64_t *idx, unsigned n) {
  for (unsigned k = 0; k < n; k++) { put_iq(s, 1, (*idx)++); }
  show();
  read_ring();
}

static void round_again(void) {
  start(24, 0);
  uint64_t idx = 0;
  words_of(5, &idx, 1600);
  const SkSlot *x = &sk.slot[5];
  const uint32_t gen = x->gen;
  NEED(x->wr == idx && idx == 1600);
  /* six hours of the other slots' words: their batches, the rate's index */
  for (unsigned k = 0; k < 1u << 22; k++) { sk_flush(); }
  idx += 1ull << 32;
  sk.stage_idx[1] = idx - 1;
  words_of(5, &idx, 1600);
  NEED(x->gen == gen + 1 && x->wr == idx && !sk.missing && sk.words == 3200);
}

static void heads(void) {
  start(16, 4);
  uint64_t idx = 0;
  for (unsigned pass = 0; pass < 3; pass++) {
    for (uint64_t h = 0; h < 65536; h++) {
      put(h << 48 | h * 7);
      if (pass == 2) { put_iq((unsigned)h % 16, 1, idx += h % 16 == 0); }
      if (h % 1024 == 1023) {
        const uint64_t syncs = sk.syncs;
        show();
        read_ring();
        say_state((unsigned)h, h == 65535);
        if (sk.syncs != syncs) { at_word = 0; }
      }
    }
  }
}

static void helpers(void) {
  start(16, 4);
  memset(sk.want, 3, sizeof(sk.want));
  uint64_t v1 = 0, v3 = 0;
  for (unsigned t = 1; t <= 24000; t++) {
    for (unsigned j = 0; j < 4; j++, v1++) {
      for (unsigned s = 0; s < 5; s++) { put_iq(s, 1, v1); }      /* sk_program's five for 16 slots */
    }
    for (unsigned s = 0; s < 16; s++) { put_iq(s, 3, v3); }
    v3++;
    put_tick(t);
    if (t % 48 == 0) {
      show();
      read_ring();
    }
  }
  show();
  read_ring();
  NEED(!sk.missing && !sk.overruns && !sk.unknown);
  printf("samples %" PRIu64 " positions %" PRIu64 "\n", sk.words, stores);
}

int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "";
  if (strcmp(what, "replay") == 0 && argc == 3) {
    replay(argv[2]);
  } else if (strcmp(what, "edge") == 0 && argc == 5) {
    edge((unsigned)atoi(argv[2]), (unsigned)atoi(argv[3]), (unsigned)atoi(argv[4]));
  } else if (strcmp(what, "fuzz") == 0 && argc == 3) {
    fuzz(strtoull(argv[2], NULL, 10));
  } else if (strcmp(what, "round") == 0) {
    round_again();
  } else if (strcmp(what, "heads") == 0) {
    heads();
  } else if (strcmp(what, "helpers") == 0) {
    helpers();
  } else {
    fprintf(stderr, "usage: %s replay FILE | edge GAP AT BURSTS | fuzz SEED | round | heads | helpers\n", argv[0]);
    return 2;
  }
  return 0;
}
