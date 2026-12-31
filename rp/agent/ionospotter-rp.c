/* ionospotter-rp — IonoSpotter's agent on the receiver board (docs/REDPITAYA.md,
 * docs/BOARDS.md): a STEMlab 122.88-16, a STEMlab 125-14 (Zynq-7010 or
 * 7020) or a TRX-duo (Red Pitaya-compatible). Which one it is the agent
 * reads itself (the Zynq's id, the EEPROM's hw_rev — rp/agent/boards.h) and
 * checks against the bitstream's own word; on IonoSpotter's bitstream it
 * serves every board alike. On the 122.88-16's stock bitstream it replaces
 * the two sdr-receiver-hpsdr processes of
 * Pavel Demin's sdr_receiver_hpsdr_122_88 app (red-pitaya-notes, MIT) on the
 * same bitstream:
 *
 *   - one openHPSDR Protocol 1 server per interface (eth0 = DDC 0–7, mvl0 =
 *     DDC 8–15), on the wire the same as Pavel's: discovery, start/stop from
 *     anyone, EP2 rate/receivers/frequencies, EP6 1032-byte packets. CW
 *     Skimmer's HermesIntf and Quisk see no difference. A discovery whose
 *     padding carries "SKRP" (bytes 4–7; byte 3 is part of the command) gets the agent's marker after the standard 20
 *     bytes (version, mode, input mask); a plain one gets Pavel's reply
 *     byte for byte.
 *   - the ADC input of each receiver (IN1/IN2) is a register (rx_sel) the
 *     stock server only writes at start; here `ctl sel` changes it live.
 *   - its own orphan stop: Protocol 1 has no watchdog, so a client that dies
 *     without a stop left the radio streaming to a closed port for good
 *     (2026-11-18, 11-22). With IP_RECVERR the ICMP port-unreachables come
 *     back on the socket; a stream that hears only those for --orphan-s
 *     seconds is stopped. A live client never answers its own stream with
 *     ICMP, so a quiet client (SkimSrv sends its EP2 only once) is safe.
 *   - `ctl status`: a JSON line (board, temperature, load, link, both
 *     streams) for the skimmer's Statistics page, read over SSH.
 *   - for two-antenna phasing (docs/PHASING.md): a marked start whose byte 8
 *     has bit 0 set is PAIRED. When the same client (address) streams paired
 *     from both instances, every FIFO reset — the second start, an overflow
 *     on either side, a new receiver count — resets BOTH FIFO sets back to
 *     back (as rp-spike pair did: lag 0) and starts a new epoch on both.
 *     A marked stream carries, in the C&C bytes of its EP6 frames, the
 *     epoch and the index of the packet's first sample since that reset:
 *       frame 1: 7F 7F 7F 78 epoch idx[47:40] idx[39:32] flags (bit 0 paired)
 *       frame 2: 7F 7F 7F 80 idx[31:24] idx[23:16] idx[15:8] idx[7:0]
 *     so the client aligns A and B by (epoch, index) whatever the packet loss
 *     or the start skew. An unmarked stream keeps Pavel's C&C byte for byte;
 *     a reset of a paired stream never touches a FIFO another client reads.
 *   - its log and the kernel's, kept in RAM and sent to the PC that manages
 *     the board as they are written (`ctl log`): the board runs from RAM, a
 *     reset takes every log on it along ("The board's log on the PC" in
 *     docs/REDPITAYA.md).
 *   - the ring's reader and SKRS's sender each on a CPU of its own (0.14):
 *     Pavel OK2PMU's, measured on OK2PMU's own 122.88-16 with 22 slots
 *     ("The reader, and what it loses" in docs/REDPITAYA.md).
 *
 * --sim replaces /dev/mem with synthetic FIFOs (a tone a receiver, louder on
 * IN1 than on IN2, and a noise both inputs hear, a function of the sample
 * number) so the rp-agent and rp-two-ip gates run it on the build machine.
 *
 * The Protocol 1 server follows Pavel Demin's sdr-receiver-hpsdr.c
 * (red-pitaya-notes, MIT).
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/errqueue.h>
#include <math.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/udp.h>
#ifndef UDP_SEGMENT
#define UDP_SEGMENT 103
#endif
#ifndef SOL_UDP
#define SOL_UDP 17
#endif
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/un.h>
#include <linux/watchdog.h>
#include <time.h>
#include <unistd.h>

#include "../../src/engine/phase2x2.h"   /* the 2×2 algebra of phasing, shared with the PC */
#include "boards.h"                       /* the boards, shared with the PC */

#define AGENT_MAJOR SK_AGENT_MAJOR    /* boards.h: the PC knows it too */
#define AGENT_MINOR SK_AGENT_MINOR    /* 0.15: the slots' positions seen once a batch, the word a slot waits for taken the short way; 0.14: a ring that ran over is always seen (by the ticks), the reader's lag, the reader and the sender on a CPU each, the EEPROM's CRC, start.sh's notes; 0.13: its log and the kernel's sent to the PC, a stall says where each thread stands; 0.12: the watchdog resets the board (RSTEN where the device tree left it to an interrupt); 0.11: Fast RX's gain taken apart, impossible readings refused, pulses kept out; 0.10: the boards (125-14, TRX-duo; --fpga none); 0.9: the hardware watchdog; 0.8: the fast receivers (docs/FASTRX.md); 0.7: renamed ionospotter-rp */
/* the ADC's clock: the board's (boards.h), on IonoSpotter's bitstream its
 * status word 9 — every phase increment and rate is reckoned from it */
static unsigned adc_hz = 122880000u;
#define ADC_HZ      ((double)adc_hz)
#define ADC_NYQ     (adc_hz / 2u)
#define NRX         8
#define MODE_P1     0

/* ---- a CPU for the reader, one for the sender (0.14) --------------------------
 * Pavel OK2PMU's: on the Zynq's two cores the network's interrupts run on
 * CPU 0, so the thread that empties the ring gets CPU 1 and SKRS's sender
 * stays beside its interrupts; the other threads go where the kernel puts
 * them. The kernel's word is not needed for anything else: a refusal is
 * said in the status and the threads run as before. --pin 0|1 (the default
 * 1 on a board, 0 in a simulation: it runs on somebody's PC), and live by
 * `ctl pin 0|1`, so that one run can compare both.
 * Measured on a 122.88-16 with 16 slots, 2026-12-31: the reader's worst lag
 * 15 ms in place of 41; Fast RX's packets (99 %) within 8 ms in place of 12
 * with one receiver, 18 in place of 31 with two; with four both CPUs are
 * full and pinned was the worse (the median 7 ms, 5 without). So the
 * threads are let go while PIN_FX_MAX fast receivers or more run. */
#define PIN_FX_MAX 3
enum { PIN_READER, PIN_SENDER, PIN_N };
static struct {
  int          want;               /* -1 = by the board or the simulation       */
  volatile int away;               /* let go: many fast receivers               */
  volatile int tid[PIN_N];         /* 0 = not running                           */
  volatile int ok[PIN_N];          /* 1 on its CPU, 0 anywhere, -1 refused      */
} pin = { .want = -1 };
static const int pin_cpu[PIN_N] = { 1, 0 };

static void pin_apply(int who) {
  if (!pin.tid[who]) { return; }
  const long n = sysconf(_SC_NPROCESSORS_ONLN);
  cpu_set_t set;
  CPU_ZERO(&set);
  const int on = pin.want > 0 && !pin.away && n > 1;
  if (on) {
    CPU_SET(pin_cpu[who], &set);
  } else {
    for (long c = 0; c < sysconf(_SC_NPROCESSORS_CONF) && c < CPU_SETSIZE; c++) { CPU_SET(c, &set); }
  }
  const int r = sched_setaffinity(pin.tid[who], sizeof(set), &set);
  pin.ok[who] = on ? (r == 0 ? 1 : -1) : 0;
}

/* The fast receivers on now (sk_program). */
static void pin_fast(int n) {
  const int away = n >= PIN_FX_MAX;
  if (away == pin.away) { return; }
  pin.away = away;
  if (pin.want > 0) {
    for (int i = 0; i < PIN_N; i++) { pin_apply(i); }
  }
}

/* The calling thread is that one. */
static void pin_me(int who) {
  pin.tid[who] = (int)syscall(SYS_gettid);
  if (pin.want > 0) { pin_apply(who); }
}

static const char *pin_said(void) {
  return pin.want <= 0 || pin.away ? "false" : pin.ok[PIN_READER] == 1 && pin.ok[PIN_SENDER] == 1 ? "true" : "null";
}

/* ---- the hardware: registers + FIFOs, or a simulation ------------------------ */

typedef struct Inst Inst;

typedef struct {
  int    sim;
  /* sim: one stream clock per instance */
  double t0[2];
  uint64_t taken[2];
  uint64_t base[2];        /* the first sample's index on a common grid    */
  uint64_t n[2][NRX];      /* samples a receiver gave since the reset      */
  volatile int force_overflow[2];   /* ctl sim-overflow                    */
} Hw;

static Hw hw;
static int skrf;                     /* the skimmer's own bitstream (FPGA.md)   */

/* the board (docs/BOARDS.md "Telling the boards apart") */
static struct {
  int         id;                    /* SK_BOARD_*                              */
  const char *why;                   /* hw_rev | zynq | guess | conflict | unsupported | given | sim | bitstream */
  int         zynq;                  /* 10 / 20, 0 = not read                   */
  unsigned    idcode;
  char        rev[64];               /* hw_rev ("" = none)                      */
  int         trx_hint;              /* a TRX-duo image: 2 its apps, 1 a name   */
  const char *opt;                   /* --board KEY                             */
  const char *sim;                   /* --sim-board KEY                         */
  const char *sim_bit;               /* --sim-bit-board KEY (default: sim's)    */
} brd;
/* watching only: the board's own receiver streams (a 125-MHz board's stock
 * server), or a bitstream this agent must not drive (another board's) —
 * no Protocol 1, no register, no FIFO; status and the watchdog go on */
static int monitor;
static char monitor_why[96];

struct Inst {
  int                k;                    /* 0 = eth0 (DDC 0–7), 1 = mvl0      */
  char               name[32];             /* interface (or address for --sim) */
  char               ifname[IFNAMSIZ];     /* "" = bind by address only        */
  struct sockaddr_in bind_addr;
  volatile uint8_t  *rst;
  volatile uint16_t *rate;
  volatile uint8_t  *sel;
  volatile uint32_t *freq[NRX];
  volatile uint16_t *cntr[NRX];
  volatile uint64_t *data[NRX];
  /* sim registers */
  uint8_t  s_rst, s_sel;
  uint16_t s_rate;
  uint32_t s_freq[NRX];
  /* the server */
  int                sock;
  pthread_mutex_t    lock;
  pthread_t          thread;
  volatile int       enable, active;
  struct sockaddr_in client;
  int                receivers;
  uint32_t           freq_hz[NRX];
  time_t             since;
  uint64_t           packets;
  uint32_t           seq;
  int64_t            fifo_reset_ns;        /* CLOCK_MONOTONIC of the last reset */
  uint64_t           overflows;
  /* the skimmer's client (its start carried "SKRP"): its ADC word counts */
  int                marked;
  uint8_t            base_sel;             /* the manager's inputs (--sel, ctl) */
  struct sockaddr_in adc_from;             /* the last ADC word: who, what     */
  int                adc_have;
  uint8_t            adc_sel;
  /* phasing: a paired stream, its epoch and sample index (marked only) */
  int                paired;
  volatile uint32_t  resets;              /* FIFO resets (under pair_lock)    */
  uint8_t            reset_epoch;         /* the epoch the last reset began   */
  uint32_t           seen_resets;         /* the EP6 thread's view            */
  uint8_t            epoch;
  uint64_t           idx;
  uint64_t           pair_resets;
  /* the skimmer's bitstream: where this stream reads its slots */
  uint64_t           sk_rd;               /* the next hardware index           */
  uint32_t           sk_gen[NRX];         /* the slots' timelines it anchored on */
  /* orphan detection */
  int64_t            unreach_first_ns, unreach_last_ns;
  uint64_t           unreach_count, orphan_stops;
  uint8_t            mac[6];
};

static Inst inst[2];
static int  ninst = 2;
static int  orphan_s = 10;
static const char *ctl_path = "/run/ionospotter-rp.sock";

static int64_t mono_ns(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

/* ---- the log, kept and sent to the PC (0.13) --------------------------------------
 * 2026-12-28: the hardware watchdog had reset hra3's board four times in six
 * days, and why the server had stood was never known: this log
 * (/var/log/ionospotter-rp.log) and the kernel's are in RAM and go with the
 * reset. So the last LG_LINES lines — the agent's own and the kernel's
 * (/dev/kmsg) — are kept here, and each goes to the PC the moment it is
 * written, as a UDP datagram of text:
 *
 *   SKRL1 <token> <run> <now ms> <oldest line kept>\n
 *   <seq> <ms> <a | k0…k7> <text>\n …
 *
 * ms = the board's uptime (it has no clock of its own), run = a number of
 * this start of the agent, seq counts from 1. Who gets it says `ctl log IP
 * PORT TOKEN RUN SEQ` (root over SSH only): rp_manage with every status, the
 * SEQ it has every line up to — what a lost datagram carried goes out again.
 * A PC not heard for LG_TTL_MS gets no more. Its own socket, never the
 * stream's: the lines that matter come after a stream has stopped. */
#define LG_LINES  512
#define LG_TEXT   228
#define LG_TO     4
#define LG_TTL_MS 600000

typedef struct {
  uint64_t seq;
  int64_t  ms;
  char     src[4];
  char     text[LG_TEXT];
} LgLine;

typedef struct {
  struct sockaddr_in to;
  char               token[33];
  uint64_t           sent;       /* the last line that went out             */
  int64_t            until_ms;   /* 0 = free                                */
} LgTo;

static struct {
  pthread_mutex_t mu;
  pthread_cond_t  cv;
  LgLine          line[LG_LINES];
  uint64_t        next;          /* the next line's seq                     */
  uint32_t        run;
  LgTo            to[LG_TO];
} lg = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .next = 1 };

static int64_t mono_ms(void) { return mono_ns() / 1000000; }

/* One line kept, the sender woken. Printable bytes only: it is a line of a
 * datagram, then of a file and of a log on the PC. */
static void lg_add(const char *src, int64_t ms, const char *text) {
  pthread_mutex_lock(&lg.mu);
  LgLine *l = &lg.line[lg.next % LG_LINES];
  l->seq = lg.next++;
  l->ms = ms;
  snprintf(l->src, sizeof(l->src), "%s", src);
  size_t n = 0;
  for (const char *p = text; *p && n < sizeof(l->text) - 1; p++) {
    l->text[n++] = (unsigned char)*p < 0x20 || *p == 0x7f ? ' ' : *p;
  }
  l->text[n] = 0;
  pthread_cond_signal(&lg.cv);
  pthread_mutex_unlock(&lg.mu);
}

static void logf_(const char *fmt, ...) {
  char b[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  fprintf(stderr, "ionospotter-rp: %s\n", b);
  lg_add("a", mono_ms(), b);
}

/* `ctl log`: a PC wants the lines after seq of run (another run: all kept). */
static void lg_subscribe(const struct sockaddr_in *to, const char *token, uint32_t run, uint64_t seq) {
  const int64_t now = mono_ms();
  pthread_mutex_lock(&lg.mu);
  LgTo *t = NULL;
  for (int i = 0; i < LG_TO && !t; i++) {
    if (lg.to[i].until_ms && strcmp(lg.to[i].token, token) == 0) { t = &lg.to[i]; }
  }
  for (int i = 0; i < LG_TO && !t; i++) {
    if (lg.to[i].until_ms <= now) { t = &lg.to[i]; }
  }
  if (!t) {                                  /* full: the one not heard for the longest */
    t = &lg.to[0];
    for (int i = 1; i < LG_TO; i++) { if (lg.to[i].until_ms < t->until_ms) { t = &lg.to[i]; } }
  }
  t->to = *to;
  snprintf(t->token, sizeof(t->token), "%s", token);
  t->sent = run == lg.run && seq < lg.next ? seq : 0;
  t->until_ms = now + LG_TTL_MS;
  pthread_cond_signal(&lg.cv);
  pthread_mutex_unlock(&lg.mu);
}

static int lg_listeners(uint64_t *last) {
  const int64_t now = mono_ms();
  int n = 0;
  pthread_mutex_lock(&lg.mu);
  for (int i = 0; i < LG_TO; i++) { n += lg.to[i].until_ms > now; }
  *last = lg.next - 1;
  pthread_mutex_unlock(&lg.mu);
  return n;
}

static void *lg_send_thread(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "log-send");
  const int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (s < 0) { perror("log socket"); return NULL; }
  char b[1400];
  for (;;) {
    struct sockaddr_in to;
    size_t n = 0;
    pthread_mutex_lock(&lg.mu);
    for (;;) {
      const int64_t now = mono_ms();
      for (int i = 0; i < LG_TO && !n; i++) {
        LgTo *t = &lg.to[i];
        if (t->until_ms <= now || t->sent + 1 >= lg.next) { continue; }
        const uint64_t oldest = lg.next > LG_LINES ? lg.next - LG_LINES : 1;
        uint64_t q = t->sent + 1 > oldest ? t->sent + 1 : oldest;
        n = (size_t)snprintf(b, sizeof(b), "SKRL1 %s %08x %lld %llu\n", t->token, lg.run, (long long)now,
                             (unsigned long long)oldest);
        for (; q < lg.next; q++) {
          const LgLine *l = &lg.line[q % LG_LINES];
          char x[LG_TEXT + 64];
          const int m = snprintf(x, sizeof(x), "%llu %lld %s %s\n", (unsigned long long)l->seq,
                                 (long long)l->ms, l->src, l->text);
          if (n + (size_t)m > sizeof(b)) { break; }
          memcpy(b + n, x, (size_t)m);
          n += (size_t)m;
        }
        t->sent = q - 1;
        to = t->to;
      }
      if (n) { break; }
      pthread_cond_wait(&lg.cv, &lg.mu);
    }
    pthread_mutex_unlock(&lg.mu);
    /* never waits for the network: what does not go is asked for again */
    sendto(s, b, n, MSG_DONTWAIT, (struct sockaddr *)&to, sizeof(to));
    usleep(1000);
  }
  return NULL;
}

/* The kernel's messages: a record "prio,seq,µs,flags;text" a read, its
 * details on lines that begin with a space. At most LG_KMSG lines a window
 * of 10 s (the boot's own come at once: the first window takes as many as
 * are kept) — a driver that repeats itself must not push everything else
 * out, nor feed on the datagrams it causes. */
#define LG_KMSG 100
static const char *kmsg_path = "/dev/kmsg";      /* --kmsg: the gate's stand-in; the sims: none */
static int kmsg_window_ms = 10000;               /* --kmsg-window: the gate's shorter one */

static void *kmsg_thread(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "log-kernel");
  const int fd = open(kmsg_path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    logf_("the kernel's messages: %s: %s", kmsg_path, strerror(errno));
    return NULL;
  }
  static char b[8192 + 1];
  int64_t win = mono_ms();
  int room = LG_LINES - 64;
  unsigned dropped = 0;
  for (;;) {
    const ssize_t n = read(fd, b, sizeof(b) - 1);
    if (n < 0) {
      if (errno == EINTR || errno == EINVAL) { continue; }
      if (errno == EPIPE) { logf_("the kernel's messages: some overwritten before they were read"); continue; }
      logf_("the kernel's messages: %s: %s", kmsg_path, strerror(errno));
      close(fd);
      return NULL;
    }
    if (mono_ms() - win >= kmsg_window_ms) {
      if (dropped) { logf_("the kernel's messages: %u more came too fast, not kept", dropped); }
      win = mono_ms();
      room = LG_KMSG;
      dropped = 0;
    }
    if (n == 0) { usleep(100000); continue; }    /* a file's end: the stand-in */
    b[n] = 0;
    char *save = NULL;
    for (char *l = strtok_r(b, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
      unsigned pri;
      unsigned long long sq, us;
      char *text = strchr(l, ';');
      if (*l == ' ' || !text || sscanf(l, "%u,%llu,%llu", &pri, &sq, &us) != 3) { continue; }
      if (room <= 0) { dropped++; continue; }
      room--;
      const char src[3] = { 'k', (char)('0' + (pri & 7)), 0 };
      lg_add(src, (int64_t)(us / 1000), text + 1);
    }
  }
  return NULL;
}

/* Every thread of the agent: its name, its state and the kernel function it
 * waits in. Read from /proc without a lock of the agent's own — one of them
 * may be what they stand on. */
static void log_threads(void) {
  char out[LG_TEXT] = "";
  size_t n = 0;
  DIR *d = opendir("/proc/self/task");
  if (!d) { return; }
  for (struct dirent *e; (e = readdir(d));) {
    if (e->d_name[0] == '.') { continue; }
    char p[64], st[256] = "", wc[48] = "", one[128];
    snprintf(p, sizeof(p), "/proc/self/task/%.16s/stat", e->d_name);
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) { (void)!read(fd, st, sizeof(st) - 1); close(fd); }
    snprintf(p, sizeof(p), "/proc/self/task/%.16s/wchan", e->d_name);
    fd = open(p, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) { (void)!read(fd, wc, sizeof(wc) - 1); close(fd); }
    const char *a = strchr(st, '('), *z = strrchr(st, ')');
    if (!a || !z || z < a || !z[1]) { continue; }
    snprintf(one, sizeof(one), "%.*s %c %s; ", (int)(z - a - 1), a + 1, z[2], wc[0] && wc[0] != '0' ? wc : "-");
    if (n + strlen(one) + 10 > sizeof(out)) {
      logf_("threads: %s", out);
      n = 0;
    }
    n += (size_t)snprintf(out + n, sizeof(out) - n, "%s", one);
  }
  closedir(d);
  if (n) { logf_("threads: %s", out); }
}

/* Why the board started: SLCR REBOOT_STATUS keeps every reason since the
 * power was switched on (docs/REDPITAYA.md "The hardware watchdog"). */
static void log_reset_reason(uint32_t v) {
  static const char *const why[] = { "the watchdog (SWDT)", "a CPU's watchdog (AWDT0)", "a CPU's watchdog (AWDT1)",
                                     "the kernel's own restart (SLC_RST)", "the debugger (DBG)",
                                     "the reset pin (SRST_B)", "the power switched on (POR)" };
  char b[256] = "";
  size_t n = 0;
  for (unsigned i = 0; i < 7; i++) {
    if (v & (1u << (16 + i))) { n += (size_t)snprintf(b + n, sizeof(b) - n, "%s%s", n ? ", " : "", why[i]); }
  }
  logf_("the board's restarts since its power-on, each reason once: %s (REBOOT_STATUS 0x%08x)", n ? b : "none", v);
}

#define SK_STS_ADDR 0x41000000u      /* the skimmer's bitstream's status words */

/* --fpga: which bitstream the board runs (start.sh loaded it) */
static int fpga_opt = 0;             /* 0 auto, 1 stock, 2 skrf, 3 skrf simulated, 4 its fast variant simulated, 5 none (watch only) */

/* auto's look at SK_STS_ADDR: on Pavel's bitstream nothing answers there and
 * the read is a synchronous external abort — SIGBUS (seen on rp-f08908,
 * 2026-11-27: agent 0.6 died at once on his bitstream) — so it is caught */
static sigjmp_buf probe_jb;
static void probe_bus(int sig) { (void)sig; siglongjmp(probe_jb, 1); }

static void board_rev(char *out, size_t room);

/* Which board: --board, else --sim-board, else the Zynq's id (SLCR
 * PSS_IDCODE, 0xF8000530 — as Pavel Demin's own server reads it), the
 * EEPROM's hw_rev and the card's hints, by sk_board_detect (boards.h). */
static void board_find(void) {
  if (brd.opt) {
    const SkBoard *b = sk_board_by_key(brd.opt);
    brd.id = b ? b->id : SK_BOARD_UNKNOWN;
    brd.why = "given";
  } else if (hw.sim || fpga_opt == 3 || fpga_opt == 4) {      /* --sim-skrf[-fast]; 5 (none) is a real board */
    const SkBoard *b = sk_board_by_key(brd.sim ? brd.sim : "122-16");
    brd.id = b ? b->id : SK_BOARD_122_16;
    brd.zynq = sk_board(brd.id)->zynq;
    brd.why = "sim";
  } else {
    int fd = open("/dev/mem", O_RDONLY | O_SYNC);
    if (fd >= 0) {
      volatile uint32_t *slcr = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0xF8000000);
      if (slcr != MAP_FAILED) {
        brd.idcode = slcr[0x530 / 4];
        log_reset_reason(slcr[0x258 / 4]);
        munmap((void *)slcr, 4096);
      }
      close(fd);
    }
    if (sk_zynq_of_idcode(brd.idcode) == 0) {
      /* the kernel's copy of the same bits (arch/arm/mach-zynq: soc_id =
       * PSS_IDCODE 16:12) — where /dev/mem refuses the SLCR page */
      FILE *sf = fopen("/sys/devices/soc0/soc_id", "r");
      unsigned dev = 0;
      if (sf) {
        if (fscanf(sf, "%x", &dev) == 1 && dev) { brd.idcode = (dev & 0x1fu) << 12; }
        fclose(sf);
      }
    }
    brd.zynq = sk_zynq_of_idcode(brd.idcode);
    char rev[64];
    board_rev(rev, sizeof(rev));
    snprintf(brd.rev, sizeof(brd.rev), "%s", strcmp(rev, "?") ? rev : "");
    char host[64] = "";
    gethostname(host, sizeof(host) - 1);
    brd.trx_hint = access("/media/mmcblk0p1/apps/sdr_receiver_hpsdr_trx_duo", F_OK) == 0 ? 2
                   : strcmp(host, "trx-duo") == 0 ||
                     access("/media/mmcblk0p1/trx-duo.apkovl.tar.gz", F_OK) == 0 ? 1 : 0;
    brd.id = sk_board_detect(brd.zynq, brd.rev, brd.trx_hint, &brd.why);
  }
  if (brd.id != SK_BOARD_UNKNOWN) { adc_hz = sk_board(brd.id)->adc_hz; }
}

static void hw_map(void) {
  if (fpga_opt == 0 && !hw.sim) {    /* auto: the skimmer's bitstream says SKRF */
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("/dev/mem"); exit(1); }
    volatile uint32_t *st = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, SK_STS_ADDR);
    volatile uint32_t magic = 0;
    if (st != MAP_FAILED) {
      struct sigaction sa, old;
      memset(&sa, 0, sizeof(sa));
      sa.sa_handler = probe_bus;
      sigemptyset(&sa.sa_mask);
      sigaction(SIGBUS, &sa, &old);
      if (sigsetjmp(probe_jb, 1) == 0) { magic = st[0]; }
      sigaction(SIGBUS, &old, NULL);
      munmap((void *)st, 4096);
    }
    fpga_opt = magic == 0x46524B53u ? 2 : 1;
    close(fd);
  }
  /* a stock bitstream the agent serves only on the 122.88-16: the 125-MHz
   * boards' own receiver (one IP, its own register map) keeps its server */
  if ((fpga_opt == 1 || (fpga_opt == 0 && hw.sim)) && sk_board(brd.id)->stock != SK_STOCK_P1_122) {
    fpga_opt = 5;
    snprintf(monitor_why, sizeof(monitor_why), "the %s's own receiver streams; watching only",
             sk_board(brd.id)->name);
  }
  if (fpga_opt == 5) { monitor = 1; }
  if (fpga_opt >= 2) {               /* registers are shadows; the slots get them */
    for (int k = 0; k < 2; k++) {
      Inst *in = &inst[k];
      in->rst = &in->s_rst;
      in->rate = &in->s_rate;
      in->sel = &in->s_sel;
      for (int i = 0; i < NRX; i++) { in->freq[i] = &in->s_freq[i]; }
    }
    return;
  }
  if (hw.sim) {
    for (int k = 0; k < 2; k++) {
      Inst *in = &inst[k];
      in->rst = &in->s_rst;
      in->rate = &in->s_rate;
      in->sel = &in->s_sel;
      for (int i = 0; i < NRX; i++) { in->freq[i] = &in->s_freq[i]; }
    }
    return;
  }
  int fd = open("/dev/mem", O_RDWR | O_SYNC);
  if (fd < 0) { perror("/dev/mem"); exit(1); }
  const long pg = sysconf(_SC_PAGESIZE);
  volatile uint8_t *sts = mmap(NULL, pg, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x40000000);
  volatile uint8_t *cfg = mmap(NULL, pg, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x40001000);
  if (sts == MAP_FAILED || cfg == MAP_FAILED) { perror("mmap"); exit(1); }
  for (int k = 0; k < 2; k++) {
    Inst *in = &inst[k];
    const int c0 = k ? 40 : 0, s0 = k ? 28 : 12;
    in->rst = cfg + c0;
    in->rate = (volatile uint16_t *)(cfg + c0 + 4);
    in->sel = cfg + c0 + 6;
    for (int i = 0; i < NRX; i++) {
      in->freq[i] = (volatile uint32_t *)(cfg + c0 + 8 + i * 4);
      in->cntr[i] = (volatile uint16_t *)(sts + s0 + i * 2);
      void *p = mmap(NULL, 2 * pg, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                     (k ? 0x40020000 : 0x40010000) + i * 0x2000);
      if (p == MAP_FAILED) { perror("mmap fifo"); exit(1); }
      in->data[i] = p;
    }
  }
}

static double rate_hz(const Inst *in) { return ADC_HZ / *in->rate / 2.0; }

/* sim: the sample a stream would give next. */
static uint64_t sim_next(const Inst *in) { return hw.base[in->k] + hw.n[in->k][0]; }

/* One FIFO set's reset at now_ns (sim: its stream clock restarts there and
 * its samples go on from sim_base — a solo reset where it stopped, so a
 * tone stays continuous; a paired one where the further of the two is, so
 * both give the same sample at the same index). */
static void fifo_reset_bookkeeping(Inst *in, int64_t now_ns, uint64_t sim_base);

static void fifo_reset_at(Inst *in, int64_t now_ns, uint64_t sim_base) {
  *in->rst |= 1;
  *in->rst &= ~1;
  fifo_reset_bookkeeping(in, now_ns, sim_base);
}

/* Both FIFO sets at once: both reset bits set, then both released — as
 * rp-spike pair did (lag 0). Releasing one before setting the other left
 * B 5 samples (52 µs at 96 kHz) behind A on rp-f08908 (2026-11-26: the
 * register writes take that long). */
static void fifo_reset_pair(Inst *a, Inst *b, int64_t now_ns, uint64_t sim_base) {
  *a->rst |= 1;
  *b->rst |= 1;
  *a->rst &= ~1;
  *b->rst &= ~1;
  fifo_reset_bookkeeping(a, now_ns, sim_base);
  fifo_reset_bookkeeping(b, now_ns, sim_base);
}

static void fifo_reset_bookkeeping(Inst *in, int64_t now_ns, uint64_t sim_base) {
  in->fifo_reset_ns = now_ns;
  if (hw.sim) {
    hw.t0[in->k] = now_ns * 1e-9;
    hw.taken[in->k] = 0;
    hw.base[in->k] = sim_base;
    memset(hw.n[in->k], 0, sizeof(hw.n[in->k]));
  }
}

static uint64_t sk_anchor(Inst *in);
static void sk_set_rd(Inst *in, uint64_t at);
static void sk_program(void);
static void sk_settle(Inst *in);

/* The resets, and the epochs they begin. An EP6 thread reads a batch under
 * fifo_rw's read lock (both instances at once); a reset takes it for
 * writing, so it never lands inside a batch: a batch that popped samples
 * after a reset would leave the next one's index off by that many. */
static pthread_mutex_t pair_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_rwlock_t fifo_rw = PTHREAD_RWLOCK_INITIALIZER;
static uint8_t pair_gen;

/* The other instance when it streams paired to the same client address. */
static Inst *partner_of(Inst *in) {
  if (ninst < 2 || !in->marked || !in->paired) { return NULL; }
  Inst *o = &inst[1 - in->k];
  pthread_mutex_lock(&o->lock);
  const int same = o->active && o->marked && o->paired &&
                   o->client.sin_addr.s_addr == in->client.sin_addr.s_addr;
  pthread_mutex_unlock(&o->lock);
  return same ? o : NULL;
}

/* A reset of in's FIFOs (a start, an overflow, a new receiver count) — and
 * its partner's in the same breath when paired: one new epoch for both. */
static void stream_reset(Inst *in) {
  if (skrf) { sk_settle(in); }          /* its slots on their new rate first */
  pthread_mutex_lock(&pair_lock);
  Inst *o = partner_of(in);
  pthread_rwlock_wrlock(&fifo_rw);                        /* no batch runs */
  const uint8_t e = ++pair_gen;
  const int64_t now = mono_ns();
  if (skrf) {
    /* no FIFO to reset: anchor at a common hardware index */
    uint64_t at = sk_anchor(in);
    if (o && sk_anchor(o) > at) { at = sk_anchor(o); }
    sk_set_rd(in, at);
    in->fifo_reset_ns = now;
    if (o) {
      sk_set_rd(o, at);
      o->fifo_reset_ns = now;
    }
  } else {
    uint64_t base = sim_next(in);
    if (o && sim_next(o) > base) { base = sim_next(o); }
    if (o) {
      fifo_reset_pair(in, o, now, base);                  /* at once      */
    } else {
      fifo_reset_at(in, now, base);
    }
  }
  in->reset_epoch = e;
  __atomic_add_fetch(&in->resets, 1, __ATOMIC_SEQ_CST);
  if (o) {
    o->reset_epoch = e;
    __atomic_add_fetch(&o->resets, 1, __ATOMIC_SEQ_CST);
    in->pair_resets++;
    o->pair_resets++;
  }
  pthread_rwlock_unlock(&fifo_rw);
  pthread_mutex_unlock(&pair_lock);
}

/* RX1's FIFO fill, in 32-bit halves as the bitstream counts it. */
static unsigned fifo_count(Inst *in) {
  if (!hw.sim) { return *in->cntr[0]; }
  const double avail = (mono_ns() * 1e-9 - hw.t0[in->k]) * rate_hz(in) - (double)hw.taken[in->k];
  const double halves = avail * 2;
  return halves >= 65535 ? 65535 : halves <= 0 ? 0 : (unsigned)halves;
}

static uint64_t sim_sample(double rate, int rx, int in2, uint64_t t) {
  /* receiver rx: a tone (rx+1) kHz above its centre at true RF, so the wire
   * (RF-inverted) carries its conjugate; IN1 −12 dBFS, IN2 −26 dBFS. Its
   * phase is a function of the sample number t (fifo_reset_at; with
   * --sim-skrf the hardware index): two streams of one instant give the
   * same sample at the same index */
  const double amp = in2 ? 0.05 : 0.25;
  const double f = 1000.0 * (rx + 1);
  const uint64_t per = (uint64_t)llround(rate);          /* whole seconds */
  const double ph = 2 * M_PI * f * (double)(t % per) / rate;
  /* and a noise both inputs hear, a function of the sample number too
   * (-40 dBFS on IN1, half of it on IN2): a common interferer — two streams
   * paired off by a block lose its coherence, aligned ones can null it */
  uint64_t hsh = t * 0x9E3779B97F4A7C15ull;
  hsh ^= hsh >> 31;
  hsh *= 0xBF58476D1CE4E5B9ull;
  hsh ^= hsh >> 29;
  const double nr = ((double)(hsh & 0xFFFFFF) / 8388608.0 - 1.0);
  const double ni = ((double)((hsh >> 24) & 0xFFFFFF) / 8388608.0 - 1.0);
  const double na = in2 ? 0.005 : 0.01;
  const int32_t vi = (int32_t)lrint((amp * cos(ph) + na * nr) * 8388607.0);
  const int32_t vq = (int32_t)lrint((-amp * sin(ph) + na * ni) * 8388607.0);
  uint64_t w = 0;
  uint8_t *b = (uint8_t *)&w;
  b[0] = (uint8_t)(vi >> 16); b[1] = (uint8_t)(vi >> 8); b[2] = (uint8_t)vi;
  b[3] = (uint8_t)(vq >> 16); b[4] = (uint8_t)(vq >> 8); b[5] = (uint8_t)vq;
  return w;
}

/* A 24-bit big-endian I then Q in the first 6 bytes of the word (memory
 * order), as the bitstream's FIFO hands them and the server copies them. */
static uint64_t sim_word(Inst *in, int rx) {
  const uint64_t t = hw.base[in->k] + hw.n[in->k][rx]++;
  return sim_sample(rate_hz(in), rx, (*in->sel >> rx) & 1, t);
}

static uint64_t fifo_read(Inst *in, int rx) {
  if (!hw.sim) { return *in->data[rx]; }
  return sim_word(in, rx);
}

/* How the FIFOs are read (--read): 0 = one 64-bit load a sample (Pavel's
 * server), 2 = NEON 256 bits at the window's base (4 samples a load: the
 * bitstream pops a sample per 64-bit beat whatever the address). Measured on
 * rp-f08908 2026-11-25 (rp-spike burst/rdcost): NEON 128/256 bits give the
 * same spectrum as 64-bit loads, no repeated word; 8 RX × 384 kHz cost 81 %
 * of a core with mode 0, 54 % with 256-bit loads. LDM (32-bit beats) reads
 * garbage — never. */
static int read_mode = 2;
static int use_gso = 1;             /* --gso 0: sendmmsg as Pavel's server */

static void fifo_read_n(Inst *in, int rx, uint64_t *out, int n) {
#if defined(__arm__)
  if (read_mode == 2 && !hw.sim) {
    int k = 0;
    for (; k + 4 <= n; k += 4) {
      __asm__ volatile("vld1.64 {d0-d3}, [%0]\n vst1.64 {d0-d3}, [%1]"
                       : : "r"(in->data[rx]), "r"(out + k) : "d0", "d1", "d2", "d3", "memory");
    }
    for (; k < n; k++) { out[k] = *in->data[rx]; }
    return;
  }
#endif
  for (int k = 0; k < n; k++) { out[k] = fifo_read(in, rx); }
}

static uint32_t phase_word(uint32_t hz) { return (uint32_t)floor(hz / ADC_HZ * (1 << 30) + 0.5); }

/* ---- the skimmer's own bitstream (docs/FPGA.md): slots and the ring ------------- */

/* With fpga/projects/ionospotter_rp_122_88 loaded, the same two P1 instances run
 * on its slots: instance k on slots 8k … 8k+7, all at the instance's rate,
 * each receiver's frequency and input its slot's. The FPGA writes every
 * sample as a tagged 64-bit word into a ring in DDR; one reader thread
 * copies the new bursts out (NEON: 245 MB/s uncached, 64-bit loads 66) and
 * files each sample into its slot's buffer at its HARDWARE index — the
 * stage's vector number since the sync, unwrapped. A stream reads its
 * receivers' buffers at one index range, so they are aligned by
 * construction, across instances too; a reset (start, overflow, a new
 * receiver count or rate) re-anchors it — with its partner when paired —
 * at a common index and starts a new epoch, as on the stock FIFOs. */

#define SK_MAGIC     0x46524B53u       /* "SKRF" */
#define SK_CFG       0x40000000u
#define SK_STS       0x41000000u
#define SK_RING      0x1E000000u
#define SK_RING_SIZE (8u << 20)
#define SK_BURST     128u
#define SK_NBURSTS   (SK_RING_SIZE / SK_BURST)
#define SK_MAX       32
#define SK_BUF       (1u << 16)        /* a slot's buffer: 65536 samples      */
/* The reader makes its slots' new positions seen by the other threads once in
 * this many bursts at most, never waiting for them to fill (0 = at every
 * sample, as until 0.14: the reference of the gate rp-batch). A sample is at
 * its place at once; the 64-bit store that shows it, with its barrier, is what
 * costs the board's CPU (Pavel OK2PMU's, docs/REDPITAYA.md "Positions seen
 * once a batch"). A slot is behind by 256 samples at most, a reader of it has
 * 8192 to spare (sk_avail, skrs_send_thread). */
#ifndef SK_BATCH_BURSTS
#define SK_BATCH_BURSTS 16
#endif
#if SK_BATCH_BURSTS < 0 || SK_BATCH_BURSTS > 32
#error "SK_BATCH_BURSTS: 0 to 32"
#endif

typedef struct {
  uint64_t          w[SK_BUF];         /* index i at w[i % SK_BUF]; bytes 6–7 = i's low 16 bits */
  volatile uint64_t wr;                /* the next index to come (all below are in) */
  volatile int      stage;             /* 0 = 384 k … 3 = 48 k; -1 = nothing yet    */
  volatile uint32_t gen;               /* bumps when the timeline restarts          */
} SkSlot;

typedef struct {
  int               on, sim;
  int               nslots, version;
  int               nfast;             /* fast receivers (the _fast variant; 0 = none) */
  int               bit_board;         /* whose bitstream (status word 8; 0.6/0.7: the 122.88-16) */
  int               bit_adc_bits;
  unsigned          bit_adc_khz;       /* its ADC clock (status word 9)              */
  volatile uint32_t *cfg, *sts;
  volatile uint64_t *ring;
  uint32_t          sim_cfg[128], sim_sts[16];   /* sts: as many words as the bitstream's (10) */
  uint64_t          *sim_ring;
  SkSlot            *slot;
  pthread_mutex_t   lock;              /* register writes (and the sim's packer)    */
  uint32_t          ctrl;              /* cfg word 0 as written                     */
  uint32_t          rd_burst;
  uint64_t          stage_idx[4];
  int               stage_have[4];
  volatile uint32_t sync_gen;
  /* what the reader saw */
  uint64_t          words, ticks, peak_words, unknown, overruns, syncs;
  uint64_t          missing;           /* a slot's samples between two that came */
  uint64_t          tick_last;         /* the last tick word's count              */
  unsigned          tick_run;          /* ticks in a row without a hole           */
  uint64_t          hole;              /* … how many ticks                        */
  uint8_t           want[SK_MAX];      /* each slot's stage as programmed          */
  volatile uint8_t  fresh[SK_MAX];     /* switched on, no word of it yet           */
  uint32_t          ena;               /* the slots on, as programmed              */
  int               runs;              /* the packer goes on (the fast variant's   */
  volatile int      stale;             /* … stands at times); it went on again: what */
  uint32_t          runs_at;           /* it held from before this tick comes first */
  int               lapped;            /* … and then a hole: the writer lapped us */
  unsigned          flags, peak1, peak2, clips;
  uint64_t          clip_n[2];         /* 5-ms windows with a full-scale sample */
  int64_t           clip_last[2];      /* … the last one (unix s, 0 = none)     */
} Sk;

static Sk sk;

/* The reader's lag (0.14): how long since it last looked at the writer's
 * counter, so how old the oldest unread word can be. A ring lasts ring_ms at
 * the stream's rate (248 ms at 4 224 kS/s): a lag past it is a loss. The
 * worst of this minute and of the one before, and of the whole run. */
static struct {
  int64_t         seen_ns;             /* the last look                            */
  int64_t         min_ns;              /* this minute's start                      */
  volatile double cur_ms, prev_ms, max_ms;
  volatile int64_t max_at_ms;          /* the board's uptime at max_ms             */
  volatile uint64_t late;              /* looks more than LAG_LATE_MS late         */
  uint64_t        bursts;              /* read since rate_ns                       */
  int64_t         rate_ns;
  volatile double ring_ms;             /* how long the ring lasts at this rate     */
  int64_t         said_ns;             /* the last line about an overrun …         */
  unsigned        unsaid;              /* … and the overruns since without one     */
} lag;
#define LAG_LATE_MS  50.0
/* a hole in the ticks (48 000 a second) of this many or more: from 16 on the
 * words' 7-bit vector number (at 384 kHz) cannot tell how many are missing */
#define SK_TICK_HOLE 16u
/* … believed only after this many ticks without one (10 ms) */
#define SK_TICK_RUN  480u

/* What the reader is ahead of the positions the other threads see
 * (SK_BATCH_BURSTS), and the word it expects of every slot next: nearly every
 * word is that one, and sk_word_next has it in its place in some 33
 * instructions (0.14's way took twice that). The reader's alone — sk_sync runs on it, or before it starts.
 * Indexes here are their low 32 bits; the whole ones are SkSlot.wr and
 * Sk.stage_idx. */
typedef struct {
  uint32_t  tag;                       /* its words' top 4 bits, 4 + its stage; SK_ANY   */
  uint32_t  next;                      /* the index to come …                      */
  uint32_t  shown;                     /* … and the one the others see (wr's)      */
  uint64_t *w;                         /* its buffer                               */
} SkNext;
static struct {
  SkNext   slot[SK_MAX];
  uint32_t last[8];                    /* [4 + stage]: the index of its last word  */
  unsigned flushes;
} ahead __attribute__((aligned(32)));
/* 32 bits of an index are enough only while a stage cannot go round them
 * between two words of a slot: after this many batches (2^20 words, each at
 * most 127 indexes on) every slot's next word is looked at whole again */
#define SK_AHEAD_FLUSHES 4096u
/* no word's top 4 bits (0 are a word's of zeros): the slot's next one goes
 * through sk_word, whatever it is */
#define SK_ANY 16u

/* The next word of every slot with this tag (SK_ANY: of every slot) through
 * sk_word. */
static void sk_look_whole(uint32_t tag) {
  for (int s = 0; s < SK_MAX; s++) {
    if (tag == SK_ANY || ahead.slot[s].tag == tag) { ahead.slot[s].tag = SK_ANY; }
  }
}

/* The other threads see everything that is in its place. */
static __attribute__((noinline)) void sk_flush(void) {
  uint32_t words = 0;
  __atomic_thread_fence(__ATOMIC_RELEASE);     /* one barrier: the samples before their positions */
  for (int s = 0; s < sk.nslots; s++) {
    SkNext *h = &ahead.slot[s];
    const uint32_t n = h->next - h->shown;
    if (!n) { continue; }
    __atomic_store_n(&sk.slot[s].wr, sk.slot[s].wr + n, __ATOMIC_RELAXED);
    h->shown = h->next;
    words += n;
  }
  sk.words += words;
  if (++ahead.flushes % SK_AHEAD_FLUSHES == 0) { sk_look_whole(SK_ANY); }
}

/* A slot's position as another thread may read it (64 bits on a 32-bit ARM). */
static inline uint64_t sk_wr(const SkSlot *x) { return __atomic_load_n(&x->wr, __ATOMIC_ACQUIRE); }

static const uint16_t sk_rate_reg[4] = { 160, 320, 640, 1280 };   /* stage → stock rate register */
static int sk_stage_of(uint16_t rate_reg) {
  for (int r = 0; r < 4; r++) {
    if (sk_rate_reg[r] == rate_reg) { return r; }
  }
  return 3;
}

static void sk_burst_copy(uint64_t *dst, const volatile uint64_t *src) {
#if defined(__arm__)
  if (!sk.sim) {
    __asm__ volatile("vld1.64 {d0-d3}, [%0]!\n\t"
                     "vld1.64 {d4-d7}, [%0]!\n\t"
                     "vld1.64 {d16-d19}, [%0]!\n\t"
                     "vld1.64 {d20-d23}, [%0]\n\t"
                     "vst1.64 {d0-d3}, [%1]!\n\t"
                     "vst1.64 {d4-d7}, [%1]!\n\t"
                     "vst1.64 {d16-d19}, [%1]!\n\t"
                     "vst1.64 {d20-d23}, [%1]\n\t"
                     : "+r"(src), "+r"(dst)
                     :
                     : "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "d16", "d17", "d18", "d19",
                       "d20", "d21", "d22", "d23", "memory");
    return;
  }
#endif
  for (unsigned k = 0; k < SK_BURST / 8; k++) { dst[k] = src[k]; }
}

/* ---- SKRS: the skimmer's own stream (docs/FPGA.md, "The ARM side") -------------
 * P1 cannot mix rates and has 8 receivers an IP. A client that sends SKRC
 * datagrams to port 1025 of eth0 gets up to every slot, each at its own
 * rate, as SKRS datagrams — one slot a datagram:
 *   SKRC: "SKRC" ver(1)=1 cmd(1): 1 = start (n(1), then n × { id(1),
 *         hz(4, BE), rate(1: 0 = 48 … 3 = 384 k), input(1: 1|2) }),
 *         2 = stop, 3 = keep-alive (every second; 5 s without one = stop;
 *         optionally followed by mask(4, BE), as 4), 4 = active (mask(4,
 *         BE): bit i = the i-th stream of the start runs; one that does not
 *         keeps its slot but the slot is off — no DSP, no words, no
 *         datagrams: a band the skimmer does not decode costs the board
 *         nothing, 2026-11-27; the start's streams all run).
 *   SKRS: "SKRS" ver(1)=1 id(1) rate(1) flags(1: bit 0 samples lost
 *         before this one, bit 1 IN1 clipped, bit 2 IN2 clipped — since
 *         the last datagram of that id) epoch(4, BE: the syncs) index(8,
 *         BE: the hardware index of the first sample) count(2, BE), then
 *         count × 6 bytes I/Q (24-bit BE, RF-inverted as P1's).
 * Two ids at one rate share the hardware timeline: one index is one
 * instant (a phased pair). The slots come from 16 … N-1 first, then from
 * an instance no P1 client streams on; while SKRS holds an instance's
 * slots that instance answers busy and ignores a start. */

#define SKRS_PORT  1025
#define SKRS_MAXN  240                 /* samples a datagram: 22 + 1440 bytes  */
#define SKRS_HDR   22

typedef struct {
  uint8_t  id, stage, in2;
  uint32_t hz;
  int      slot;
  uint64_t rd;                         /* the next hardware index to send     */
  uint32_t gen;
  int      lost;
  uint64_t packets;
} SkrsStream;

typedef struct {
  int                sock;
  pthread_mutex_t    lock;
  int                on;
  struct sockaddr_in to;
  int64_t            last_ka_ns;
  int                n;
  SkrsStream         st[SK_MAX];
  uint32_t           holds;            /* slot mask SKRS holds                */
  uint32_t           active;           /* bit i: stream i runs (SKRC 4)       */
  uint64_t           starts, timeouts;
} Skrs;

static Skrs skrs = { .sock = -1, .lock = PTHREAD_MUTEX_INITIALIZER };

/* Does SKRS hold any of instance k's slots? (that instance is busy) */
static int skrs_holds_inst(int k) {
  return skrf && (skrs.holds & (0xffu << (8 * k))) != 0;
}

static void fx_program_locked(void);
static int fx_is_on(int r);

/* Every slot's register from both instances' state and SKRS's: rate,
 * input, frequency, on (the receivers a streaming instance reads, SKRS's
 * streams); then one apply, so the new frequencies take effect on one
 * clock. */
static void sk_program(void) {
  if (!sk.on) { return; }
  pthread_mutex_lock(&sk.lock);
  uint32_t ins = 0, ena = 0, mask[4] = { 0, 0, 0, 0 };
  for (int i = 0; i < skrs.n && skrs.on; i++) {
    const SkrsStream *x = &skrs.st[i];
    if (!((skrs.active >> i) & 1)) { continue; }        /* its slot off (SKRC 4) */
    sk.cfg[11 + x->slot] = (uint32_t)llround(x->hz / ADC_HZ * 4294967296.0);
    ena |= 1u << x->slot;
    mask[x->stage] |= 1u << x->slot;
    if (x->in2) { ins |= 1u << x->slot; }
  }
  for (int k = 0; k < ninst; k++) {
    Inst *in = &inst[k];
    const int stage = sk_stage_of(*in->rate);
    for (int r = 0; r < NRX; r++) {
      const int s = 8 * k + r;
      if (s >= sk.nslots || ((skrs.holds >> s) & 1)) { continue; }
      sk.cfg[11 + s] = (uint32_t)llround(in->freq_hz[r] / ADC_HZ * 4294967296.0);
      if (!in->active || r >= in->receivers) { continue; }
      ena |= 1u << s;
      mask[stage] |= 1u << s;
      if ((*in->sel >> r) & 1) { ins |= 1u << s; }
    }
  }
  /* the new phase increments first (apply: the rising edge), then the
   * slots on: from bitstream 0.4 a slot that is off holds its DDS in reset,
   * so one switched on starts at phase 0 with its new frequency that cycle
   * — slots switched on by one write (a phased pair) are coherent */
  for (int k = 0; k < sk.nslots; k++) {
    for (int r = 0; r < 4; r++) {
      if ((mask[r] >> k) & 1) { sk.want[k] = (uint8_t)r; }
    }
    if (((ena & ~sk.ena) >> k) & 1) { sk.fresh[k] = 1; }
  }
  /* The fast variant's packer stands (docs/FPGA.md, "The packer that
   * stands"; measured 2026-12-31): its merge takes a word of the fourth
   * stream — the 48 kHz slots' and the ticks — only after a word of another
   * one. A 48 kHz tick brings n + 1 of the fourth's (and a peak word at
   * times) and 2, 4 or 8 a slot at 96, 192 or 384 kHz: too few of these, and
   * the 48 kHz slots lose samples; none, and nothing reaches the ring. So as
   * many 48 kHz slots as it takes send their 192 kHz words too, which sk_word
   * leaves out. Nothing on: let it stand, and what went missing meanwhile is
   * no overrun (runs_at). */
  sk.ena = ena;
  int others = 1;
  if (sk.nfast) {
    int have = 8 * __builtin_popcount(mask[0]) + 4 * __builtin_popcount(mask[1]) + 2 * __builtin_popcount(mask[2]);
    const int need = mask[3] ? __builtin_popcount(mask[3]) + 2 : 0;
    for (int k = 0; k < sk.nslots && have < need; k++) {
      if ((mask[3] >> k) & 1) { mask[1] |= 1u << k; have += 4; }
    }
    others = have > 0;
    for (int r = 0; r < sk.nfast; r++) { others |= fx_is_on(r); }
    if (others && !sk.runs) {
      sk.runs_at = sk.sim ? sk.sim_sts[5] : sk.sts[5];
      __atomic_store_n(&sk.stale, 1, __ATOMIC_RELEASE);
    }
    sk.runs = others;
  }
  sk.cfg[0] = sk.ctrl | 2u;
  sk.cfg[0] = sk.ctrl;
  sk.cfg[1] = ins;
  sk.cfg[2] = ena;
  for (int r = 0; r < 4; r++) { sk.cfg[3 + r] = mask[r]; }
  fx_program_locked();
  pthread_mutex_unlock(&sk.lock);
}

/* The sync: every NCO, CIC, filter and the packer held and released, the
 * DMA writer back to the ring's start. Every slot's timeline restarts. */
static void sk_sync(void) {
  sk_flush();                         /* what is pending belongs to the timeline that ends */
  pthread_mutex_lock(&sk.lock);
  sk.cfg[0] = sk.ctrl = 0;
  usleep(1000);
  if (sk.sim) {
    memset(sk.sim_ring, 0, SK_RING_SIZE);
    sk.sim_sts[2] = 0;
  } else {
    for (uint32_t i = 0; i < SK_RING_SIZE / 8; i++) { sk.ring[i] = 0; }
  }
  sk.cfg[7] = 0;                      /* unity gain: stock's levels (FPGA.md)   */
  sk.cfg[8] = SK_RING;
  sk.rd_burst = 0;
  memset(sk.stage_idx, 0, sizeof(sk.stage_idx));
  memset(sk.stage_have, 0, sizeof(sk.stage_have));
  memset(ahead.last, 0, sizeof(ahead.last));
  for (int s = 0; s < SK_MAX; s++) {
    ahead.slot[s] = (SkNext){ .tag = SK_ANY, .w = s < sk.nslots ? sk.slot[s].w : NULL };
  }
  sk.tick_run = 0;                    /* the ticks count from the sync          */
  sk.lapped = 0;
  sk.hole = 0;
  sk.stale = 0;
  for (int s = 0; s < sk.nslots; s++) {
    sk.slot[s].stage = -1;
    __atomic_store_n(&sk.slot[s].wr, 0, __ATOMIC_RELEASE);
    __atomic_add_fetch(&sk.slot[s].gen, 1, __ATOMIC_SEQ_CST);
  }
  sk.cfg[0] = sk.ctrl = 4u;           /* DMA on (non-cacheable: /dev/mem)       */
  usleep(1000);
  sk.cfg[0] = sk.ctrl = 5u;           /* run: the sync                          */
  sk.syncs++;
  __atomic_add_fetch(&sk.sync_gen, 1, __ATOMIC_SEQ_CST);
  pthread_mutex_unlock(&sk.lock);
}

static void fx_word(uint64_t w);

/* A slot's word that does not simply follow the one before it: a new
 * timeline, a gap, or one that is not for the slot. 1 = leave it out. Kept
 * out of the way of the words that do: with these looks at every word, 2.7
 * million a second, 0.14 took 8 % of the board's CPU more (2026-12-31). */
static __attribute__((noinline)) int sk_word_odd(SkSlot *x, unsigned s, unsigned r, uint64_t full) {
  if (r != 3 && sk.want[s] == 3) { return 1; }     /* sk_program's, to keep the packer going */
  if (r == 3 && sk.stale) { return 1; }            /* held since the packer stood */
  /* what is left out above ends no batch: with 48 kHz slots alone on the fast
   * variant those words come all the time. From here on wr is read, and gen
   * may change. */
  sk_flush();
  if (x->stage != (int)r || full > x->wr + 4096) {
    /* a new rate, or the slot back from off (SKRC 4: its words stopped
     * while the stage's index went on): a new timeline — its readers
     * anchor afresh, nothing stale goes out */
    x->stage = (int)r;
    __atomic_store_n(&x->wr, full, __ATOMIC_RELEASE);
    __atomic_add_fetch(&x->gen, 1, __ATOMIC_SEQ_CST);
  } else if (full < x->wr) {
    return 1;
  } else if (full > x->wr && !sk.fresh[s]) {
    sk.missing += full - x->wr;                    /* the FPGA lost them: they never came */
  }
  sk.fresh[s] = 0;
  return 0;
}

/* One word from the ring: with batches, one that sk_word_next did not take. */
static __attribute__((noinline)) void sk_word(uint64_t w) {
  const unsigned tag = (unsigned)(w >> 56);
  if ((tag >> 6) == 1) {
    const unsigned s = (unsigned)(w >> 48) & 0x1f, r = (tag >> 4) & 3;
    const unsigned vc = (tag & 0xf) | (unsigned)((w >> 53) & 7) << 4;
    if (s >= (unsigned)sk.nslots) { sk.unknown++; return; }
    uint64_t full;
#if SK_BATCH_BURSTS
    sk.stage_idx[r] += ahead.last[4 + r] - (uint32_t)sk.stage_idx[r];   /* where sk_word_next got to */
#endif
    if (!sk.stage_have[r]) {
      full = vc;
      sk.stage_have[r] = 1;
    } else {
      full = sk.stage_idx[r] + ((vc - (unsigned)sk.stage_idx[r]) & 127u);
    }
    sk.stage_idx[r] = full;
    SkSlot *x = &sk.slot[s];
#if SK_BATCH_BURSTS
    SkNext *h = &ahead.slot[s];
    ahead.last[4 + r] = (uint32_t)full;
    const int odd = x->stage != (int)r || full != x->wr + (h->next - h->shown) || (r == 3 && sk.stale);
    if (odd && sk_word_odd(x, s, r, full)) { return; }
    x->w[full % SK_BUF] = (w & 0x0000ffffffffffffull) | (full & 0xffff) << 48;
    h->tag = 4 + r;
    h->next = (uint32_t)full + 1;
    if (!odd) { return; }                /* seen with its batch */
    h->shown = h->next;
#else
    if (__builtin_expect(x->stage != (int)r || full != x->wr || (r == 3 && sk.stale), 0) &&
        sk_word_odd(x, s, r, full)) {
      return;
    }
    x->w[full % SK_BUF] = (w & 0x0000ffffffffffffull) | (full & 0xffff) << 48;
#endif
    __atomic_store_n(&x->wr, full + 1, __ATOMIC_RELEASE);
    sk.words++;
  } else if (tag == 0xff) {
    /* its count since the sync, big-endian in bytes 0 … 5: every one follows
     * the one before it, unless the writer has overwritten what was not read
     * yet — a word's own vector number (7 bits) hides that: the samples went
     * on as if nothing were missing, 248 ms late, and no counter said so
     * (found 2026-12-30 from Pavel OK2PMU's report) */
    const uint64_t t = (w & 0xff) << 40 | (w >> 8 & 0xff) << 32 | (w >> 16 & 0xff) << 24 |
                       (w >> 24 & 0xff) << 16 | (w >> 32 & 0xff) << 8 | (w >> 40 & 0xff);
    if (sk.tick_run && t == sk.tick_last + 1) {
      sk.tick_run++;
    } else {
      if (sk.tick_run >= SK_TICK_RUN && t - sk.tick_last - 1 >= SK_TICK_HOLE && !sk.stale) {
        sk.lapped = 1;
        sk.hole = t - sk.tick_last - 1;
      }
      sk.tick_run = 1;
    }
    sk.tick_last = t;
    sk.ticks++;
    /* (a difference near 0 whenever it is looked at: 32 bits last 12 h) */
    if (sk.stale && (int32_t)((uint32_t)t - sk.runs_at) >= 0) { sk.stale = 0; }
    sk.flags |= (unsigned)(w >> 48) & 0xff;
  } else if (tag == 0xfe) {
    sk.peak_words++;
    sk.peak1 = (unsigned)((w & 0xff) << 8 | ((w >> 8) & 0xff));
    sk.peak2 = (unsigned)(((w >> 16) & 0xff) << 8 | ((w >> 24) & 0xff));
    const unsigned cw = (unsigned)(w >> 32) & 3;   /* clipped in this window */
    sk.clips |= cw;
    for (int k = 0; k < 2; k++) {
      if (cw & (1u << k)) { sk.clip_n[k]++; sk.clip_last[k] = (int64_t)time(NULL); }
    }
    sk.flags |= (unsigned)(w >> 48) & 0xff;
  } else if ((tag >> 6) == 2) {
    fx_word(w);                          /* a fast receiver's A, B or y */
  } else {
    sk.unknown++;
  }
}

/* … and the one its slot waits for, 2.7 million times a second: of the slot's
 * stage, its 7-bit number the expected one, and the stage not further than
 * that already (it would be if the slot had missed 128, or 256, …). An
 * instruction here is some 0.4 % of a CPU: anything else goes to sk_word. */
static inline __attribute__((always_inline)) void sk_word_next(uint64_t w) {
  const uint32_t hi = (uint32_t)(w >> 32), tag = hi >> 28, vc = (hi >> 24 & 15) | (hi >> 17 & 0x70);
  SkNext *h = &ahead.slot[hi >> 16 & 31];
  const uint32_t n = h->next;
  if (__builtin_expect(tag == h->tag && !((n ^ vc) & 127) && n - ahead.last[tag] <= 1, 1)) {
    ahead.last[tag] = n;
    h->w[n % SK_BUF] = (uint64_t)((hi & 0xffff) | n << 16) << 32 | (uint32_t)w;
    h->next = n + 1;
  } else {
    sk_word(w);
  }
}

static volatile int fx_any;

static volatile int sim_lag_ms;          /* ctl sim-lag: the reader stands once, that long */

/* The writer went over words not read yet: every sample's index would be
 * wrong from here on, so a new sync — every stream's new epoch. A line at
 * most every 10 s: a board that cannot keep up would fill the log. */
static void sk_ran_over(double lag_ms) {
  const int64_t now = mono_ns();
  sk.overruns++;
  if (!lag.said_ns || now - lag.said_ns >= 10000000000LL) {
    char more[48] = "", gone[48] = "";
    if (sk.hole) { snprintf(gone, sizeof(gone), "; %.0f ms of samples missing", (double)sk.hole / 48.0); }
    if (lag.unsaid) { snprintf(more, sizeof(more), "; %u more since the last such line", lag.unsaid); }
    logf_("the ring ran over (the reader %.0f ms behind, the ring lasts %.0f ms%s) — a new sync%s", lag_ms,
          lag.ring_ms, gone, more);
    lag.said_ns = now;
    lag.unsaid = 0;
  } else {
    lag.unsaid++;
  }
  sk_sync();
  lag.seen_ns = 0;                       /* the sync's own time is not a lag */
}

/* The reader looks at the writer's counter: the time since the last look. */
static double lag_look(void) {
  const int64_t now = mono_ns();
  const double ms = lag.seen_ns ? (double)(now - lag.seen_ns) * 1e-6 : 0;
  lag.seen_ns = now;
  if (now - lag.min_ns >= 60000000000LL) {
    lag.min_ns = now;
    lag.prev_ms = lag.cur_ms;
    lag.cur_ms = 0;
  }
  if (ms > lag.cur_ms) { lag.cur_ms = ms; }
  if (ms > lag.max_ms) {
    lag.max_ms = ms;
    lag.max_at_ms = now / 1000000;
  }
  if (ms > LAG_LATE_MS) { lag.late++; }
  if (now - lag.rate_ns >= 1000000000LL) {
    const double s = (double)(now - lag.rate_ns) * 1e-9;
    lag.ring_ms = lag.bursts ? (double)SK_NBURSTS * s / (double)lag.bursts * 1e3 : 0;
    lag.bursts = 0;
    lag.rate_ns = now;
  }
  return ms;
}

static void *sk_reader(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "ring");
  pin_me(PIN_READER);
  lag.min_ns = lag.rate_ns = mono_ns();
  uint64_t b[SK_BURST / 8] __attribute__((aligned(16)));
  for (;;) {
    if (sim_lag_ms) {
      const int ms = sim_lag_ms;
      sim_lag_ms = 0;
      usleep((useconds_t)ms * 1000u);
    }
    const double late = lag_look();
    const uint32_t wr = (sk.sim ? sk.sim_sts[2] : sk.sts[2]) & 0xffff;
    /* the writer's counter moves at the address phase: the last two bursts
       may still be in flight */
    uint32_t avail = (wr - sk.rd_burst - 2) & (SK_NBURSTS - 1);
    if (avail > SK_NBURSTS - 512) {
      if (avail < SK_NBURSTS - 2) { sk_ran_over(late); }   /* not "just behind": it is about to lap us */
      usleep(500);
      continue;
    }
    if (!avail) { usleep(fx_any ? 200 : 1000); continue; }   /* a fast receiver: ≤ 0.2 ms late */
    lag.bursts += avail;
    while (avail && !sk.lapped) {
      uint32_t n = SK_BATCH_BURSTS && avail > SK_BATCH_BURSTS ? SK_BATCH_BURSTS : avail;
      for (; n && !sk.lapped; n--, avail--) {
        sk_burst_copy(b, (sk.sim ? (volatile uint64_t *)sk.sim_ring : sk.ring) + sk.rd_burst * (SK_BURST / 8));
#if SK_BATCH_BURSTS
        if (__builtin_expect(sk.stale, 0)) { sk_look_whole(4 + 3); }   /* set before its words came */
        for (unsigned k = 0; k < SK_BURST / 8; k++) { sk_word_next(b[k]); }
#else
        for (unsigned k = 0; k < SK_BURST / 8; k++) { sk_word(b[k]); }
#endif
        sk.rd_burst = (sk.rd_burst + 1) & (SK_NBURSTS - 1);
      }
      sk_flush();                      /* nothing is held over a sleep or a sync */
    }
    if (sk.lapped) { sk_ran_over(late); }
  }
  return NULL;
}

/* --sim-skrf: the FPGA's packer as a thread — every stage's vectors at its
 * rate, the slots in its mask as words (the stock sim's tone and noise, a
 * function of the hardware index), tick and peak words, 128-byte bursts. */
static uint64_t sim_sample(double rate, int rx, int in2, uint64_t t);
static void sim_fx(uint64_t t);

static uint64_t sim_burst[SK_BURST / 8];
static unsigned sim_nb;

static void sim_put1(uint64_t w);

/* The fast variant's merge as it is (sk_program): a word of the fourth
 * stream goes only after another one's; its FIFO holds 512, the rest is lost. */
static uint64_t sim_held[512];
static unsigned sim_nheld, sim_rheld;
static int sim_may4;
static void sim_put4(uint64_t w) {
  if (!sk.nfast) { sim_put1(w); return; }
  if (sim_nheld < 512) { sim_held[(sim_rheld + sim_nheld++) % 512] = w; }
  if (!sim_may4) { return; }
  sim_may4 = 0;
  sim_put1(sim_held[sim_rheld]);
  sim_rheld = (sim_rheld + 1) % 512;
  sim_nheld--;
}
static void sim_put(uint64_t w) {
  sim_put1(w);
  sim_may4 = 1;
  if (sk.nfast && sim_nheld) {
    sim_may4 = 0;
    sim_put1(sim_held[sim_rheld]);
    sim_rheld = (sim_rheld + 1) % 512;
    sim_nheld--;
  }
}

/* A word into the simulated packer's burst; a full burst into the ring. */
static void sim_put1(uint64_t w) {
  sim_burst[sim_nb++] = w;
  if (sim_nb == SK_BURST / 8) {
    const uint32_t at = sk.sim_sts[2] & (SK_NBURSTS - 1);
    memcpy(sk.sim_ring + at * (SK_BURST / 8), sim_burst, SK_BURST);
    __atomic_store_n(&sk.sim_sts[2], (at + 1) & 0xffff, __ATOMIC_RELEASE);
    sim_nb = 0;
  }
}

static void *sk_sim_thread(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "sim");
  uint32_t seen = 0;
  double t0 = 0;
  uint64_t v[4] = { 0, 0, 0, 0 }, ticks = 0, vf = 0;
  for (;;) {
    usleep(1000);
    pthread_mutex_lock(&sk.lock);
    const uint32_t g = __atomic_load_n(&sk.sync_gen, __ATOMIC_SEQ_CST);
    if (g != seen) {                  /* a sync: the packer starts over         */
      seen = g;
      t0 = mono_ns() * 1e-9;
      memset(v, 0, sizeof(v));
      ticks = 0;
      vf = 0;
      sim_nb = 0;
      sim_nheld = 0;
      sim_may4 = 1;
    }
    if (!(sk.sim_cfg[0] & 1)) { pthread_mutex_unlock(&sk.lock); continue; }
    const double t = mono_ns() * 1e-9 - t0;
    const uint64_t want = (uint64_t)(t * 48000.0);
    while (v[3] < want) {
      for (int q = 0; q < 15; q++) {      /* a tick: 8, 4, 2 and 1 vectors */
        const int r = q < 8 ? 0 : q < 12 ? 1 : q < 14 ? 2 : 3;
        const double rate = 384000.0 / (1 << r);
        const uint32_t mask = sk.sim_cfg[3 + r], ins = sk.sim_cfg[1];
        for (int s = 0; s < sk.nslots; s++) {
          if (!((mask >> s) & 1)) { continue; }
          const uint64_t p = sim_sample(rate, s % 8, (ins >> s) & 1, v[r]);
          const unsigned vc = (unsigned)(v[r] & 127);
          (r == 3 ? sim_put4 : sim_put)(p | (uint64_t)((1u << 6) | ((unsigned)r << 4) | (vc & 15)) << 56 |
                                        (uint64_t)(((vc >> 4) << 5) | (unsigned)s) << 48);
        }
        v[r]++;
        if (r == 3) {
          ticks++;
          sk.sim_sts[5] = (uint32_t)ticks;
          sim_put4(0xffull << 56 | ((ticks >> 40) & 0xff) | ((ticks >> 32) & 0xff) << 8 |
                  ((ticks >> 24) & 0xff) << 16 | ((ticks >> 16) & 0xff) << 24 |
                  ((ticks >> 8) & 0xff) << 32 | (ticks & 0xff) << 40);
        }
      }
    }
    for (const uint64_t want = (uint64_t)(t * 12000.0); vf < want; vf++) { sim_fx(vf); }
    pthread_mutex_unlock(&sk.lock);
  }
  return NULL;
}

static void fx_init(void);

/* IonoSpotter's bitstream: 0 = serving it, -1 = not (another board's:
 * the agent watches only, monitor_why says why). */
static int sk_init(int sim, int sim_fast) {
  sk.sim = sim;
  pthread_mutex_init(&sk.lock, NULL);
  if (sim) {
    /* a bitstream of the board --sim-bit-board names (default: the board) */
    const SkBoard *bb = brd.sim_bit ? sk_board_by_key(brd.sim_bit) : NULL;
    if (!bb) { bb = sk_board(brd.id ? brd.id : SK_BOARD_122_16); }
    sk.cfg = sk.sim_cfg;
    sk.sts = sk.sim_sts;
    sk.sim_ring = calloc(1, SK_RING_SIZE);
    sk.ring = sk.sim_ring;
    sk.sim_sts[0] = SK_MAGIC;
    sk.sim_sts[1] = (unsigned)(sim_fast ? 16 : bb->slots) << 24 | 16u << 16 | 8u;
    sk.sim_sts[7] = sim_fast ? 0x46410000u | 4u : 0;
    sk.sim_sts[8] = 0x42440000u | (unsigned)bb->id << 8 | (unsigned)bb->adc_bits;
    sk.sim_sts[9] = bb->adc_hz / 1000u;
  } else {
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("/dev/mem"); exit(1); }
    sk.cfg = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, SK_CFG);
    sk.sts = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, SK_STS);
    sk.ring = mmap(NULL, SK_RING_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, SK_RING);
    close(fd);
    if (sk.cfg == MAP_FAILED || sk.sts == MAP_FAILED || sk.ring == MAP_FAILED) { perror("mmap skrf"); exit(1); }
    if (sk.sts[0] != SK_MAGIC) {
      logf_("--fpga skrf, but the FPGA does not say SKRF (%08x)", sk.sts[0]);
      exit(1);
    }
  }
  sk.nslots = (int)(sk.sts[1] >> 24);
  sk.version = (int)(sk.sts[1] & 0xffff);
  /* whose bitstream: 0.8 says it in word 8 ("BD", board, ADC bits) and its
   * clock in word 9; a 0.6/0.7 is the 122.88-16's (the only one there was) */
  if (sk.version >= 0x0008 && (sk.sts[8] >> 16) == 0x4244u) {
    sk.bit_board = (int)((sk.sts[8] >> 8) & 0xff);
    sk.bit_adc_bits = (int)(sk.sts[8] & 0xff);
    sk.bit_adc_khz = sk.sts[9];
  } else {
    sk.bit_board = SK_BOARD_122_16;
    sk.bit_adc_bits = 16;
    sk.bit_adc_khz = 122880;
  }
  if (brd.id == SK_BOARD_UNKNOWN) {
    /* the configuration logic took it, so it is for this part: its board */
    brd.id = sk.bit_board;
    brd.why = "bitstream";
  } else if (sk.bit_board != brd.id) {
    snprintf(monitor_why, sizeof(monitor_why), "a bitstream for the %s on a %s: not driven",
             sk_board(sk.bit_board)->name, sk_board(brd.id)->name);
    logf_("%s (reinstall IonoSpotter's bitstream for this board)", monitor_why);
    return -1;
  }
  if (sk.bit_adc_khz >= 1000u) { adc_hz = sk.bit_adc_khz * 1000u; }
  sk.on = skrf = 1;
  /* the fast variant says "FA" and its receivers in status word 7 */
  sk.nfast = (sk.sts[7] >> 16) == 0x4641u ? (int)(sk.sts[7] & 0xff) : 0;
  if (sk.nfast > 4) { sk.nfast = 4; }
  fx_init();
  if (sk.nslots > SK_MAX) { sk.nslots = SK_MAX; }
  sk.slot = calloc((size_t)sk.nslots, sizeof(SkSlot));
  if (!sk.slot || (sim && !sk.sim_ring)) { perror("calloc"); exit(1); }
  for (int s = 0; s < sk.nslots; s++) { sk.cfg[11 + s] = 0; }
  for (int k = 1; k <= 6; k++) { sk.cfg[k] = 0; }   /* the slots of the agent before: off */
  sk_sync();
  pthread_t t;
  if (pthread_create(&t, NULL, sk_reader, NULL) == 0) { pthread_detach(t); }
  if (sim && pthread_create(&t, NULL, sk_sim_thread, NULL) == 0) { pthread_detach(t); }
  return 0;
}

/* An instance's receivers' buffers: the samples every one of them has from
 * in->sk_rd on (avail), or -1 when one of them restarted its timeline (a
 * new rate, a sync) or fell a buffer behind (an overflow): reset. */
static int sk_avail(Inst *in, int receivers, uint64_t *avail) {
  const int stage = sk_stage_of(*in->rate);
  uint64_t a = UINT64_MAX;
  for (int r = 0; r < receivers; r++) {
    SkSlot *x = &sk.slot[8 * in->k + r];
    if (x->stage != stage) { *avail = 0; return 0; }   /* not at this rate yet */
    if (x->gen != in->sk_gen[r]) { return -2; }
    const uint64_t w = __atomic_load_n(&x->wr, __ATOMIC_ACQUIRE);
    const uint64_t have = w > in->sk_rd ? w - in->sk_rd : 0;
    if (have > SK_BUF - 8192) { return -1; }
    if (have < a) { a = have; }
  }
  *avail = a == UINT64_MAX ? 0 : a;
  return 0;
}

/* A reset right after a new rate or receiver count waits (≤ 100 ms) for its
 * slots' first words at that rate: anchored before, the stream would only
 * meet the new timeline later and reset again. */
static void sk_settle(Inst *in) {
  const int stage = sk_stage_of(*in->rate);
  for (int tries = 0; tries < 200; tries++) {
    int ok = 1;
    for (int r = 0; r < in->receivers && ok; r++) {
      ok = sk.slot[8 * in->k + r].stage == stage && sk_wr(&sk.slot[8 * in->k + r]) > 0;
    }
    if (ok) { return; }
    usleep(500);
  }
}

/* The common index a reset anchors at: past every receiver's newest sample. */
static uint64_t sk_anchor(Inst *in) {
  uint64_t a = 0;
  for (int r = 0; r < in->receivers; r++) {
    const uint64_t w = sk_wr(&sk.slot[8 * in->k + r]);
    if (w > a) { a = w; }
  }
  return a;
}

static void sk_set_rd(Inst *in, uint64_t at) {
  in->sk_rd = at;
  for (int r = 0; r < NRX; r++) {
    if (8 * in->k + r < sk.nslots) { in->sk_gen[r] = sk.slot[8 * in->k + r].gen; }
  }
}

static void fx_all_off_locked(void);
static void fx_command_locked(const uint8_t *b, ssize_t len, uint8_t ans[8]);

static void skrs_stop_locked(const char *why) {
  if (!skrs.on) { return; }
  char a[32];
  inet_ntop(AF_INET, &skrs.to.sin_addr, a, sizeof(a));
  logf_("SKRS: %s:%u's %d streams stopped (%s)", a, ntohs(skrs.to.sin_port), skrs.n, why);
  skrs.on = 0;
  skrs.n = 0;
  skrs.holds = 0;
  fx_all_off_locked();
}

/* A start: the slots for n streams, or 0 when they do not fit. */
static int skrs_start_locked(const struct sockaddr_in *from, const uint8_t *b, ssize_t len) {
  const int n = b[6];
  /* n = 0: no band stream — a client of the fast receivers alone (the
   * Zynq-7010's fast variant has no band slot beside them, BOARDS.md) */
  if (n < (sk.nfast ? 0 : 1) || n > sk.nslots || len < 7 + 7 * n) { return 0; }
  /* free slots: 16 … first, then an idle instance's */
  int order[SK_MAX], no = 0;
  for (int sl = 16; sl < sk.nslots; sl++) { order[no++] = sl; }
  for (int k = 0; k < ninst; k++) {
    if (inst[k].active) { continue; }
    for (int r = 0; r < NRX && 8 * k + r < sk.nslots; r++) { order[no++] = 8 * k + r; }
  }
  if (ninst < 2) {
    for (int r = 0; r < NRX && 8 + r < sk.nslots; r++) { order[no++] = 8 + r; }
  }
  if (no < n) { return 0; }
  skrs.to = *from;
  skrs.n = n;
  skrs.holds = 0;
  for (int i = 0; i < n; i++) {
    const uint8_t *e = b + 7 + 7 * i;
    SkrsStream *x = &skrs.st[i];
    memset(x, 0, sizeof(*x));
    x->id = e[0];
    x->hz = (uint32_t)e[1] << 24 | (uint32_t)e[2] << 16 | (uint32_t)e[3] << 8 | e[4];
    if (x->hz > ADC_NYQ) { x->hz = ADC_NYQ; }
    x->stage = (uint8_t)(3 - (e[5] & 3));      /* 0 = 48 k on the wire, stage 3 */
    x->in2 = e[6] == 2;
    x->slot = order[i];
    x->rd = 0;
    x->gen = 0;
    skrs.holds |= 1u << x->slot;
  }
  skrs.active = n >= 32 ? 0xffffffffu : (1u << n) - 1u;
  skrs.on = 1;
  skrs.last_ka_ns = mono_ns();
  skrs.starts++;
  char a[32];
  inet_ntop(AF_INET, &from->sin_addr, a, sizeof(a));
  logf_("SKRS: %d streams to %s:%u", n, a, ntohs(from->sin_port));
  return 1;
}

/* The control socket: starts, stops, keep-alives; the 5-s timeout. */
static void *skrs_ctl_thread(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "skrs-ctl");
  for (;;) {
    struct pollfd p = { .fd = skrs.sock, .events = POLLIN };
    const int pr = poll(&p, 1, 500);
    pthread_mutex_lock(&skrs.lock);
    if (skrs.on && mono_ns() - skrs.last_ka_ns > 5000000000LL) {
      skrs.timeouts++;
      skrs_stop_locked("no keep-alive for 5 s");
      pthread_mutex_unlock(&skrs.lock);
      sk_program();
      continue;
    }
    pthread_mutex_unlock(&skrs.lock);
    if (pr <= 0 || !(p.revents & POLLIN)) { continue; }
    uint8_t b[512];
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    const ssize_t len = recvfrom(skrs.sock, b, sizeof(b), MSG_DONTWAIT, (struct sockaddr *)&from, &fl);
    if (len < 6 || memcmp(b, "SKRC", 4) != 0 || b[4] != 1) { continue; }
    int changed = 0;
    pthread_mutex_lock(&skrs.lock);
    const int same = skrs.on && from.sin_addr.s_addr == skrs.to.sin_addr.s_addr &&
                     from.sin_port == skrs.to.sin_port;
    if (b[5] == 1) {                     /* start (or a new set from the same client) */
      if (skrs.on && !same) {
        /* one SKRS client at a time: a second one is refused (no reply) */
      } else {
        skrs_stop_locked("a new start");
        uint8_t ack[8] = { 'S', 'K', 'R', 'C', 1, 0x81, 0, 0 };
        ack[6] = (uint8_t)skrs_start_locked(&from, b, len);
        ack[7] = (uint8_t)sk.nfast;          /* agent 0.8: the fast receivers (docs/FASTRX.md) */
        sendto(skrs.sock, ack, sizeof(ack), 0, (struct sockaddr *)&from, fl);
        changed = 1;
      }
    } else if (b[5] == 2 && same) {
      skrs_stop_locked("the client's stop");
      changed = 1;
    } else if ((b[5] == 5 || b[5] == 6) && same) {   /* a fast receiver: set / off */
      uint8_t ans[8];
      fx_command_locked(b, len, ans);
      sendto(skrs.sock, ans, sizeof(ans), 0, (struct sockaddr *)&from, fl);
      changed = 1;
    } else if ((b[5] == 3 || b[5] == 4) && same) {
      if (b[5] == 3) { skrs.last_ka_ns = mono_ns(); }
      if (len >= 10) {
        const uint32_t m = (uint32_t)b[6] << 24 | (uint32_t)b[7] << 16 | (uint32_t)b[8] << 8 | b[9];
        const uint32_t all = skrs.n >= 32 ? 0xffffffffu : (1u << skrs.n) - 1u;
        if ((m & all) != skrs.active) {
          for (int i = 0; i < skrs.n; i++) {     /* on again: anchor afresh — what   */
            if ((m >> i) & 1 && !((skrs.active >> i) & 1)) {  /* its slot wrote while */
              skrs.st[i].gen = UINT32_MAX;       /* the off took effect is stale     */
            }
          }
          skrs.active = m & all;
          changed = 1;
        }
      }
    }
    pthread_mutex_unlock(&skrs.lock);
    if (changed) { sk_program(); }
  }
  return NULL;
}

/* The sender: every stream's new samples, SKRS_MAXN a datagram, a slot's
 * datagrams of one round in one GSO send. */
static void *skrs_send_thread(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "skrs-send");
  pin_me(PIN_SENDER);
  static uint8_t buf[8 * (SKRS_HDR + 6 * SKRS_MAXN)];
  const size_t dsize = SKRS_HDR + 6 * SKRS_MAXN;
  for (;;) {
    int sent_any = 0;
    pthread_mutex_lock(&skrs.lock);
    for (int i = 0; i < skrs.n && skrs.on; i++) {
      SkrsStream *x = &skrs.st[i];
      SkSlot *sl = &sk.slot[x->slot];
      if (!((skrs.active >> i) & 1)) { continue; }                 /* off (SKRC 4)        */
      if (sl->stage != x->stage || sk_wr(sl) == 0) { continue; }   /* not yet at its rate */
      if (sl->gen != x->gen) {                       /* (re)anchor on its timeline */
        x->gen = sl->gen;
        x->rd = sk_wr(sl);
        continue;
      }
      const uint64_t wr = __atomic_load_n(&sl->wr, __ATOMIC_ACQUIRE);
      uint64_t have = wr > x->rd ? wr - x->rd : 0;
      if (have > SK_BUF - 8192) {                    /* fell behind: skip ahead */
        x->rd = wr - 4096;
        x->lost = 1;
        have = 4096;
      }
      int m = 0;
      while (have >= SKRS_MAXN && m < 8) {
        uint8_t *d = buf + (size_t)m * dsize;
        memcpy(d, "SKRS", 4);
        d[4] = 1;
        d[5] = x->id;
        d[6] = (uint8_t)(3 - x->stage);
        d[7] = (uint8_t)((x->lost ? 1 : 0) | ((sk.flags >> 1) & 3) << 1);
        x->lost = 0;
        const uint32_t ep = sk.sync_gen;
        d[8] = (uint8_t)(ep >> 24); d[9] = (uint8_t)(ep >> 16); d[10] = (uint8_t)(ep >> 8); d[11] = (uint8_t)ep;
        for (int b = 0; b < 8; b++) { d[12 + b] = (uint8_t)(x->rd >> (56 - 8 * b)); }
        d[20] = SKRS_MAXN >> 8;
        d[21] = SKRS_MAXN & 0xff;
        uint8_t *q = d + SKRS_HDR;
        for (int k = 0; k < SKRS_MAXN; k++, q += 6) {
          const uint64_t idx = x->rd + (uint64_t)k;
          const uint64_t w = sl->w[idx % SK_BUF];
          if ((w >> 48) == (idx & 0xffff)) { memcpy(q, &w, 6); } else { memset(q, 0, 6); }
        }
        x->rd += SKRS_MAXN;
        have -= SKRS_MAXN;
        m++;
      }
      if (!m) { continue; }
      struct sockaddr_in to = skrs.to;
      int done = 0;
      if (use_gso && m > 1) {
        char cbuf[CMSG_SPACE(sizeof(uint16_t))];
        memset(cbuf, 0, sizeof(cbuf));
        struct iovec iov = { buf, (size_t)m * dsize };
        struct msghdr mh = { .msg_name = &to, .msg_namelen = sizeof(to), .msg_iov = &iov, .msg_iovlen = 1,
                             .msg_control = cbuf, .msg_controllen = sizeof(cbuf) };
        struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
        cm->cmsg_level = SOL_UDP;
        cm->cmsg_type = UDP_SEGMENT;
        cm->cmsg_len = CMSG_LEN(sizeof(uint16_t));
        const uint16_t seg = (uint16_t)dsize;
        memcpy(CMSG_DATA(cm), &seg, sizeof(seg));
        done = sendmsg(skrs.sock, &mh, 0) >= 0;
      }
      for (int k = 0; !done && k < m; k++) {
        sendto(skrs.sock, buf + (size_t)k * dsize, dsize, 0, (struct sockaddr *)&to, sizeof(to));
      }
      x->packets += (uint64_t)m;
      sent_any = 1;
    }
    pthread_mutex_unlock(&skrs.lock);
    if (!sent_any) { usleep(1000); }
  }
  return NULL;
}

/* ---- Fast RX: the low-latency two-antenna receivers (docs/FASTRX.md) ------------
 * On the fast variant of the skimmer's bitstream (ionospotter_rp_122_88_fast:
 * 16 slots + FX_MAX fast receivers) each fast receiver is one DDS feeding a
 * mixer on IN1 and one on IN2, through the shared chain to 48 kHz and the
 * fast block's two half-bands to 12 kHz; the block combines them,
 * y = ca·A + cb·B, with the weights in its registers, and writes A, B and
 * y as tagged words into the ring:
 *   byte 7: 10 rr ss vv (rr receiver, ss 0 A / 1 B / 2 y, vv the vector's
 *   bits 1:0), byte 6: the vector's bits 9:2, bytes 0–5 I/Q 24-bit BE,
 *   RF-inverted as the slots'.
 * Registers: cfg 9 bit r = receiver r on (off: its DDS in reset, its mixers
 * fed 0, its part of the block idle); cfg FX_CFG + 8r (FX_CFG = 11 + the
 * slots): 0 the phase increment (taken at control's apply), 1–4 ca I,
 * ca Q, cb I, cb Q (signed Q4.20, FX_ONE = 1.0, |c| < 16); cfg 10 a write
 * of bit r = receiver r takes its new weights at its next vector. The
 * block works on the RF-inverted samples, so it is given conj(c): its
 * y_inv = conj(c)·conj(x) is conj(c·x), y in true orientation once the PC
 * conjugates it as every SKRS stream.
 * Status 7: "FA" << 16 | the fast receivers.
 *
 * Here: the weights. A thread looks at A and B 20 times a second (256-point
 * FFTs, 47 Hz bins): the passband the client named (lo…hi around the tuned
 * frequency) against the quiet bins outside it, and sets
 *   gain   — the station's signature from R_pass − R_noise, w = R_n⁻¹ v (MRC;
 *            MVDR once the noise outside is one source: coherence 0.4 for
 *            2 s, back under 0.3 — combiner.c's AUTO), never 1 dB under the
 *            better antenna by the estimates;
 *   null   — the minor eigenvector of R_pass: the strongest coherent source
 *            in the passband nulled (a carrier, a noise under the station);
 *   fixed  — y = a + g·e^{jφ}·b;  A, B — one antenna alone;
 * every weight turned to the one in use and scaled to the reference
 * antenna's noise (phase2x2.h: the PC's combiner's algebra). The client
 * gets y as SKRX datagrams of FX_PER_DG samples (1 ms) the moment they are
 * in, and the meters as SKRM (JSON) ten times a second.
 *
 * The gain over the better antenna is the combiner's measurement (0.11,
 * 2026-12-15, Dan): only where the better antenna or y stands −6 dB over
 * the noise, taken apart into combining (at most the sum of the two SNRs,
 * +3 dB) and noise both antennas hear alike cancelled, and refused where it
 * is over what the best one weight gives on the same bins (p2_split,
 * docs/PHASING.md "Combining and cancelling"). A tick whose quiet bins
 * stand 6 dB over the noise is a broadband pulse (a spark, the mains): it
 * teaches the estimates nothing and the weight holds, up to FX_PULSE_MAX_S
 * in a row — a noise that stays is the noise (combiner.c's PULSE_REL). */

#define FX_MAX     4
#define FX_RATE    12000.0
#define FX_BUF     (1u << 14)              /* 1.37 s a stream                    */
#define FX_EN      9
#define FX_APPLY   10
#define FX_CFG     (11 + sk.nslots)        /* receiver r's block: right after the slots' increments */
#define FX_ONE     1048576.0               /* 1.0 in a weight register (Q11.20)  */
#define FX_PER_DG  12
#define FX_NFFT    256
#define FX_HOP     128
#define FX_EDGE_HZ 4500.0                  /* the half-bands' passband (filters/fast_hb.py) */
#define FX_TC_S    0.5
#define FX_GUARD_DB 1.0
#define FX_PULSE_REL 4.0                   /* 6 dB: a pulse (combiner.c's PULSE_REL) */
#define FX_PULSE_MAX_S 3.0

enum { FX_GAIN = 0, FX_NULL, FX_FIXED, FX_A, FX_B, FX_NMODE };
static const char *const fx_mode_name[FX_NMODE] = { "gain", "null", "fixed", "a", "b" };

typedef struct {
  /* what the client set (under skrs.lock) */
  int               on;
  uint32_t          hz;
  int               mode;
  double            g_db, ph_deg;
  int               lo, hi;
  uint32_t          gen;                   /* bumps with every set: the estimates restart */
  /* the ring's words (the reader) */
  uint64_t          w[3][FX_BUF];          /* bytes 6–7 = the index's low 16 bits */
  volatile uint64_t wr;                    /* the next y index to come           */
  uint64_t          idx;
  int               have_idx;
  volatile uint32_t tgen;                  /* the timeline restarted             */
  /* the sender */
  uint64_t          rd;
  uint32_t          rd_tgen;
  int               lost;
  uint64_t          packets;
  /* the estimator */
  uint64_t          est_rd;
  uint32_t          est_tgen, est_gen;
  double            c11[FX_NFFT], c22[FX_NFFT], cy[FX_NFFT];
  p2_cplx           c12[FX_NFFT];
  int               est_ok;
  double            coh_hi_s;
  int               corr, ref;
  p2_cplx           wcur[2];               /* the weight in use (y = wᴴx)        */
  double            ca[2], cb[2];          /* … as written: c = conj(w)          */
  double            pa, pb, py, na, nb, ny, snr_a, snr_b, snr_y, gain_db, est_db, coh_n, coh_p;
  double            drop_db;                /* the passband's power off the reference antenna's */
  int               guard;
  P2Split           split;                  /* gain_db taken apart (phase2x2.h)   */
  double            off_db;                 /* a gain refused: over what one weight can give */
  double            pulse_s;                /* how long the quiet bins have stood over the noise */
  int               pulse;                  /* this tick was a pulse: nothing learnt */
  uint64_t          pulses;                 /* ticks held for a pulse (status)    */
} Fx;

static Fx *fx;                             /* sk.nfast of them                   */

static double fx_s24(const uint8_t *b) {
  int32_t v = (b[0] << 16) | (b[1] << 8) | b[2];
  if (v & 0x800000) { v -= 0x1000000; }
  return v / 8388608.0;
}

/* One fast word from the ring (the reader thread). */
static void fx_word(uint64_t w) {
  const unsigned tag = (unsigned)(w >> 56);
  const unsigned r = (tag >> 4) & 3, ss = (tag >> 2) & 3;
  const unsigned vc = (tag & 3) | (unsigned)((w >> 48) & 0xff) << 2;
  if (!fx || (int)r >= sk.nfast || ss > 2) { sk.unknown++; return; }
  Fx *x = &fx[r];
  uint64_t full;
  if (!x->have_idx) {
    full = vc;
    x->have_idx = 1;
  } else {
    full = x->idx + ((vc - (unsigned)x->idx) & 1023u);
  }
  if (full > x->wr + 1024 || full + 1024 < x->idx) {          /* back from off: a new timeline */
    x->wr = full;
    __atomic_add_fetch(&x->tgen, 1, __ATOMIC_SEQ_CST);
  }
  x->idx = full;
  x->w[ss][full % FX_BUF] = (w & 0x0000ffffffffffffull) | (full & 0xffff) << 48;
  if (ss == 2 && full >= x->wr) { __atomic_store_n(&x->wr, full + 1, __ATOMIC_RELEASE); }
  sk.words++;
}

/* Sample k of stream ss in true orientation (0 where the ring lost it). */
static int fx_get(const Fx *x, int ss, uint64_t k, double *re, double *im) {
  const uint64_t w = x->w[ss][k % FX_BUF];
  if ((w >> 48) != (k & 0xffff)) { *re = *im = 0; return 0; }
  const uint8_t *b = (const uint8_t *)&w;
  *re = fx_s24(b);
  *im = -fx_s24(b + 3);                                 /* the wire is RF-inverted */
  return 1;
}

static void fx_fft(double *re, double *im, int n) {
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) { j ^= bit; }
    j ^= bit;
    if (i < j) {
      double t = re[i]; re[i] = re[j]; re[j] = t;
      t = im[i]; im[i] = im[j]; im[j] = t;
    }
  }
  for (int len = 2; len <= n; len <<= 1) {
    const double a = -2 * M_PI / len;
    for (int i = 0; i < n; i += len) {
      for (int k = 0; k < len / 2; k++) {
        const double c = cos(a * k), s = sin(a * k);
        const double xr = re[i + k + len / 2] * c - im[i + k + len / 2] * s;
        const double xi = re[i + k + len / 2] * s + im[i + k + len / 2] * c;
        re[i + k + len / 2] = re[i + k] - xr;
        im[i + k + len / 2] = im[i + k] - xi;
        re[i + k] += xr;
        im[i + k] += xi;
      }
    }
  }
}

static double fx_bin_hz(int k) { return (k < FX_NFFT / 2 ? k : k - FX_NFFT) * FX_RATE / FX_NFFT; }

static int fx_cmp_dbl(const void *a, const void *b) {
  const double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}

static double fx_db(double p) { return p > 0 ? 10.0 * log10(p) : -200.0; }

/* The weights' registers (y = ca·A + cb·B) and the apply; under sk.lock. */
static int32_t fx_q420(double v) {
  const double m = 15.99;                     /* Q4.20 in the block's 25 bits */
  return (int32_t)lrint((v > m ? m : v < -m ? -m : v) * FX_ONE);
}

static void fx_write_locked(int r) {
  volatile uint32_t *c = sk.cfg + FX_CFG + 8 * r;
  c[1] = (uint32_t)fx_q420(fx[r].ca[0]);
  c[2] = (uint32_t)fx_q420(-fx[r].ca[1]);     /* conj: the block sees RF-inverted samples */
  c[3] = (uint32_t)fx_q420(fx[r].cb[0]);
  c[4] = (uint32_t)fx_q420(-fx[r].cb[1]);
  sk.cfg[FX_APPLY] = 1u << r;
  sk.cfg[FX_APPLY] = 0;
}

/* Turned to the weight in use (wᴴ_old·w real, positive: the change never
 * passes through less than both), then towards the reference antenna's
 * component real and positive by ≤ 10° — combiner.c's turn_to. */
static void fx_turn(const Fx *x, p2_cplx w[2]) {
  const p2_cplx ip = conj(x->wcur[0]) * w[0] + conj(x->wcur[1]) * w[1];
  const double n2 = (cabs(x->wcur[0]) * cabs(x->wcur[0]) + cabs(x->wcur[1]) * cabs(x->wcur[1])) *
                    (cabs(w[0]) * cabs(w[0]) + cabs(w[1]) * cabs(w[1]));
  const int keep = n2 > 0 && cabs(ip) * cabs(ip) > 1e-6 * n2;
  if (keep) {
    const p2_cplx rot = conj(ip) / cabs(ip);
    w[0] *= rot;
    w[1] *= rot;
  }
  const int an = cabs(w[x->ref]) > 0 ? x->ref : 1 - x->ref;
  const double mag = cabs(w[an]);
  if (!(mag > 0)) { return; }
  const double err = carg(w[an]), lim = 10.0 * M_PI / 180.0;
  const p2_cplx rot = (!keep || fabs(err) <= lim) ? conj(w[an]) / mag : cexp(-I * (err > 0 ? lim : -lim));
  w[0] *= rot;
  w[1] *= rot;
}

/* The noise: the quietest 30 % of the bins outside the passband (100 Hz
 * off its edges, inside the half-bands' passband) of the estimates, A's, B's
 * and y's per bin. The bins' count; 0 = too few to tell. */
static int fx_noise(const Fx *x, int lo, int hi, P2Cov *rn, double *yn) {
  double key[FX_NFFT];
  int nn = 0;
  for (int k = 0; k < FX_NFFT; k++) {
    const double f = fx_bin_hz(k);
    if (fabs(f) > FX_EDGE_HZ || (f >= lo - 100 && f <= hi + 100)) { continue; }
    key[nn++] = x->c11[k] + x->c22[k];
  }
  if (nn < 4) { return 0; }
  double sorted[FX_NFFT];
  memcpy(sorted, key, sizeof(double) * (size_t)nn);
  qsort(sorted, (size_t)nn, sizeof(double), fx_cmp_dbl);
  const double thr = sorted[(nn * 3) / 10];
  P2Cov n = { 0, 0, 0 };
  double y = 0;
  int nq = 0;
  for (int k = 0; k < FX_NFFT; k++) {
    const double f = fx_bin_hz(k);
    if (fabs(f) > FX_EDGE_HZ || (f >= lo - 100 && f <= hi + 100)) { continue; }
    if (x->c11[k] + x->c22[k] > thr) { continue; }
    n.r11 += x->c11[k]; n.r22 += x->c22[k]; n.r12 += x->c12[k];
    y += x->cy[k];
    nq++;
  }
  if (!nq) { return 0; }
  rn->r11 = n.r11 / nq; rn->r22 = n.r22 / nq; rn->r12 = n.r12 / nq;
  *yn = y / nq;
  return nq;
}

typedef struct { double t, a, b; } FxQ;

static int fx_cmp_q(const void *a, const void *b) {
  const double x = ((const FxQ *)a)->t, y = ((const FxQ *)b)->t;
  return x < y ? -1 : x > y;
}

/* A broadband pulse: the tick's own quietest bins outside the passband, each
 * antenna against the estimates' noise, together over 2 × FX_PULSE_REL — the
 * PC's combiner's rule (a group's quiet channels against its noise). 160 and
 * 80 m, 2026-11-26: a pulse every 8–20 s, 0.5 s long, 15–20 dB over the floor
 * on both antennas alike; on the PC it made the noise coherent and Auto
 * nulled it, the station 9 dB down. Here a pulse also lifts the passband:
 * nothing is learnt, the weight holds (fx_estimate). */
static int fx_is_pulse(const Fx *x, const double *s11, const double *s22, int frames, int lo, int hi) {
  P2Cov rn;
  double yn;
  if (!fx_noise(x, lo, hi, &rn, &yn) || !(rn.r11 > 0) || !(rn.r22 > 0)) { return 0; }
  FxQ q[FX_NFFT];
  int nn = 0;
  for (int k = 0; k < FX_NFFT; k++) {
    const double f = fx_bin_hz(k);
    if (fabs(f) > FX_EDGE_HZ || (f >= lo - 100 && f <= hi + 100)) { continue; }
    const double a = s11[k] / frames, b = s22[k] / frames;
    q[nn++] = (FxQ){ a / rn.r11 + b / rn.r22, a, b };
  }
  if (nn < 4) { return 0; }
  qsort(q, (size_t)nn, sizeof(FxQ), fx_cmp_q);
  const int m = (nn * 3) / 10 + 1;
  double a = 0, b = 0;
  for (int i = 0; i < m; i++) { a += q[i].a; b += q[i].b; }
  return (a / m) / rn.r11 + (b / m) / rn.r22 > 2.0 * FX_PULSE_REL;
}

/* One receiver's look: new frames into the bins' estimates, the weight. */
static void fx_estimate(int r, double dt) {
  Fx *x = &fx[r];
  pthread_mutex_lock(&skrs.lock);
  const int on = x->on, mode = x->mode, lo = x->lo, hi = x->hi;
  const double g_db = x->g_db, ph_deg = x->ph_deg;
  const uint32_t gen = x->gen;
  pthread_mutex_unlock(&skrs.lock);
  if (!on) { return; }
  const uint64_t wr = __atomic_load_n(&x->wr, __ATOMIC_ACQUIRE);
  const uint32_t tg = __atomic_load_n(&x->tgen, __ATOMIC_SEQ_CST);
  if (x->est_tgen != tg || x->est_gen != gen || wr < x->est_rd || wr - x->est_rd > FX_BUF / 2) {
    x->est_tgen = tg;
    if (x->est_gen != gen) { x->est_ok = 0; x->coh_hi_s = 0; x->corr = 0; x->pulse_s = 0; x->pulse = 0; }
    x->est_gen = gen;
    x->est_rd = wr > FX_NFFT ? wr - FX_NFFT : 0;
  }
  static double win[FX_NFFT];
  if (win[1] == 0) {
    for (int k = 0; k < FX_NFFT; k++) { win[k] = 0.5 - 0.5 * cos(2 * M_PI * (k + 0.5) / FX_NFFT); }
  }
  double s11[FX_NFFT] = { 0 }, s22[FX_NFFT] = { 0 }, sy[FX_NFFT] = { 0 };
  p2_cplx s12[FX_NFFT] = { 0 };
  int frames = 0;
  while (x->est_rd + FX_NFFT <= wr) {
    double ar[FX_NFFT], ai[FX_NFFT], br[FX_NFFT], bi[FX_NFFT], yr[FX_NFFT], yi[FX_NFFT];
    for (int k = 0; k < FX_NFFT; k++) {
      fx_get(x, 0, x->est_rd + k, &ar[k], &ai[k]);
      fx_get(x, 1, x->est_rd + k, &br[k], &bi[k]);
      fx_get(x, 2, x->est_rd + k, &yr[k], &yi[k]);
      ar[k] *= win[k]; ai[k] *= win[k]; br[k] *= win[k]; bi[k] *= win[k]; yr[k] *= win[k]; yi[k] *= win[k];
    }
    fx_fft(ar, ai, FX_NFFT);
    fx_fft(br, bi, FX_NFFT);
    fx_fft(yr, yi, FX_NFFT);
    for (int k = 0; k < FX_NFFT; k++) {
      const p2_cplx A = ar[k] + I * ai[k], B = br[k] + I * bi[k];
      s11[k] += creal(A * conj(A));
      s22[k] += creal(B * conj(B));
      s12[k] += A * conj(B);
      sy[k] += yr[k] * yr[k] + yi[k] * yi[k];
    }
    frames++;
    x->est_rd += FX_HOP;
  }
  if (frames) {
    const double tick_s = frames * FX_HOP / FX_RATE;
    const int pulse = x->est_ok && fx_is_pulse(x, s11, s22, frames, lo, hi);
    x->pulse_s = pulse ? x->pulse_s + tick_s : 0.0;
    x->pulse = pulse && x->pulse_s <= FX_PULSE_MAX_S;
    if (x->pulse) {                                   /* the estimates and the weight as they were */
      x->pulses++;
      return;
    }
    double al = tick_s / FX_TC_S;
    if (!x->est_ok || al > 1) { al = 1; }
    for (int k = 0; k < FX_NFFT; k++) {
      x->c11[k] += al * (s11[k] / frames - x->c11[k]);
      x->c22[k] += al * (s22[k] / frames - x->c22[k]);
      x->c12[k] += al * (s12[k] / frames - x->c12[k]);
      x->cy[k] += al * (sy[k] / frames - x->cy[k]);
    }
    x->est_ok = 1;
  }
  if (!x->est_ok) { return; }
  /* the passband's bins summed; the noise = the quietest bins outside it */
  P2Cov rp = { 0, 0, 0 }, rn;
  double yp = 0, yn;
  int np = 0;
  for (int k = 0; k < FX_NFFT; k++) {
    const double f = fx_bin_hz(k);
    if (fabs(f) > FX_EDGE_HZ) { continue; }
    if (f >= lo && f <= hi) {
      rp.r11 += x->c11[k]; rp.r22 += x->c22[k]; rp.r12 += x->c12[k];
      yp += x->cy[k];
      np++;
    }
  }
  if (!np || !fx_noise(x, lo, hi, &rn, &yn)) { return; }
  const P2Cov rs = { rp.r11 - np * rn.r11, rp.r22 - np * rn.r22, rp.r12 - np * rn.r12 };
  x->pa = rp.r11; x->pb = rp.r22; x->py = yp;
  x->na = rn.r11; x->nb = rn.r22; x->ny = yn;
  x->snr_a = rn.r11 > 0 ? (rp.r11 - np * rn.r11) / (np * rn.r11) : 0;
  x->snr_b = rn.r22 > 0 ? (rp.r22 - np * rn.r22) / (np * rn.r22) : 0;
  x->snr_y = yn > 0 ? (yp - np * yn) / (np * yn) : 0;
  /* the gain, measured as the PC's combiner measures it: only where the
   * better antenna or y stands over P2_MEAS_MIN_SNR, then taken apart into
   * combining and cancelling — and refused where no one weight could give it
   * on these bins (until 0.11 an empty passband read the ratio of two
   * near-zero SNRs as the gain) */
  const double best = x->snr_a > x->snr_b ? x->snr_a : x->snr_b;
  x->gain_db = x->off_db = NAN;
  p2_split(NAN, &rp, &rn, &x->split);
  if ((best > x->snr_y ? best : x->snr_y) >= P2_MEAS_MIN_SNR) {
    const double g = 10 * log10(x->snr_y > P2_MEAS_EPS ? x->snr_y : P2_MEAS_EPS) -
                     10 * log10(best > P2_MEAS_EPS ? best : P2_MEAS_EPS);
    const P2Cov rpm = { rp.r11 / np, rp.r22 / np, rp.r12 / np };   /* a bin's, as rn */
    p2_split(g, &rpm, &rn, &x->split);
    if (p2_split_ok(&x->split, g)) {
      x->gain_db = g;
    } else {
      x->off_db = g;
      p2_split(NAN, &rp, &rn, &x->split);
    }
  }
  x->coh_n = p2_coherence(&rn);
  x->coh_p = p2_coherence(&rp);
  /* the reference antenna: the better passband SNR, 1 dB either way */
  if (x->ref == 0 && x->snr_b > 1.26 * x->snr_a) { x->ref = 1; }
  else if (x->ref == 1 && x->snr_a > 1.26 * x->snr_b) { x->ref = 0; }
  /* AUTO's correlation: the noise outside one source */
  if (x->coh_n >= 0.4) { x->coh_hi_s += dt; } else { x->coh_hi_s = 0; }
  if (!x->corr && x->coh_hi_s >= 2.0) { x->corr = 1; }
  if (x->corr && x->coh_n < 0.3) { x->corr = 0; }
  p2_cplx w[2] = { x->ref ? 0.0 : 1.0, x->ref ? 1.0 : 0.0 };
  x->guard = 0;
  x->est_db = NAN;
  switch (mode) {
  case FX_GAIN: {
    P2Cov r = rn;
    if (!x->corr) { r.r12 = 0; }
    r.r11 *= 1.002; r.r22 *= 1.002;
    p2_cplx v[2] = { w[0], w[1] }, u[2];
    const double lam = p2_principal(&rs, u);
    if (lam > 0.1 * np * 0.5 * (rn.r11 + rn.r22)) { v[0] = u[0]; v[1] = u[1]; }
    p2_cplx ww[2];
    if (p2_solve(&r, v, ww)) {
      /* the estimates: this weight against each antenna alone */
      const p2_cplx ea[2] = { 1, 0 }, eb[2] = { 0, 1 };
      P2Cov rnf = rn;
      rnf.r11 *= 1.002; rnf.r22 *= 1.002;
      const double sw = p2_sinr(&rnf, lam, v, ww), sa = p2_sinr(&rnf, lam, v, ea), sb = p2_sinr(&rnf, lam, v, eb);
      const double sbest = sa > sb ? sa : sb;
      x->est_db = sbest > 0 && sw > 0 ? 10 * log10(sw / sbest) : NAN;
      if (!(x->est_db < -FX_GUARD_DB)) { w[0] = ww[0]; w[1] = ww[1]; }
      else { x->guard = 1; }                 /* the better antenna alone */
    }
    break;
  }
  case FX_NULL:
    if (x->coh_p >= 0.3) { p2_minor(&rp, w); }
    break;
  case FX_FIXED:
    w[0] = 1.0;
    w[1] = conj(pow(10.0, g_db / 20.0) * cexp(I * ph_deg * M_PI / 180.0));
    break;
  case FX_A: w[0] = 1; w[1] = 0; break;
  case FX_B: w[0] = 0; w[1] = 1; break;
  }
  if (mode != FX_A && mode != FX_B && mode != FX_FIXED) { fx_turn(x, w); }
  x->wcur[0] = w[0];
  x->wcur[1] = w[1];
  /* scaled: the output's noise = the reference antenna's (A's for A, Fixed) */
  P2Cov rnl = rn;
  const double q = p2_quad(&rnl, w);
  const double rr = (mode == FX_B || (mode != FX_A && mode != FX_FIXED && x->ref)) ? rn.r22 : rn.r11;
  const double s = (mode == FX_A || mode == FX_B || mode == FX_FIXED) ? 1.0 : (q > 0 && rr > 0 ? sqrt(rr / q) : 1.0);
  x->ca[0] = creal(conj(w[0]) * s); x->ca[1] = cimag(conj(w[0]) * s);
  x->cb[0] = creal(conj(w[1]) * s); x->cb[1] = cimag(conj(w[1]) * s);
  x->drop_db = yp > 0 ? 10 * log10((x->ref ? rp.r22 : rp.r11) / yp) : NAN;
  if (mode == FX_NULL) {                          /* the "signal" there is what it nulls */
    x->gain_db = x->off_db = NAN;
    p2_split(NAN, &rp, &rn, &x->split);
  }
  pthread_mutex_lock(&sk.lock);
  fx_write_locked(r);
  pthread_mutex_unlock(&sk.lock);
}

/* A number for JSON: "null" when it is not one. */
static const char *fx_num(char *buf, size_t room, const char *fmt, double v) {
  if (!isfinite(v)) { return "null"; }
  snprintf(buf, room, fmt, v);
  return buf;
}

/* The meters: an SKRM datagram to the client — "SKRM" ver(1)=1 rx(1), then
 * a JSON object (the browser gets it as it is). */
static void fx_meters(int r) {
  Fx *x = &fx[r];
  uint8_t d[800];
  const p2_cplx ca = x->ca[0] + I * x->ca[1], cb = x->cb[0] + I * x->cb[1];
  const int both = cabs(ca) > 0 && cabs(cb) > 0;
  const double ab_db = both ? 20 * log10(cabs(cb) / cabs(ca)) : NAN;
  const double ab_deg = both ? carg(cb / ca) * 180 / M_PI : NAN;
  char g[24], e[24], dr[24], wd[24], wp[24], dv[24], cn[24], bd[24], bs[24], of[24];
  memcpy(d, "SKRM", 4);
  d[4] = 1;
  d[5] = (uint8_t)r;
  const int n = snprintf((char *)d + 6, sizeof(d) - 6,
                         "{\"rx\":%d,\"mode\":\"%s\",\"ref\":\"%s\",\"corr\":%s,\"guard\":%s,"
                         "\"coh_noise\":%.3f,\"coh_pass\":%.3f,\"pa\":%.1f,\"pb\":%.1f,\"py\":%.1f,"
                         "\"na\":%.1f,\"nb\":%.1f,\"ny\":%.1f,\"snr_a\":%.1f,\"snr_b\":%.1f,\"snr_y\":%.1f,"
                         "\"gain\":%s,\"est\":%s,\"drop\":%s,\"w_db\":%s,\"w_deg\":%s,"
                         "\"div\":%s,\"canc\":%s,\"bound\":%s,\"best\":%s,\"off\":%s,\"pulse\":%s}",
                         r, fx_mode_name[x->mode], x->ref ? "B" : "A", x->corr ? "true" : "false",
                         x->guard ? "true" : "false", x->coh_n, x->coh_p, fx_db(x->pa), fx_db(x->pb),
                         fx_db(x->py), fx_db(x->na), fx_db(x->nb), fx_db(x->ny), fx_db(x->snr_a),
                         fx_db(x->snr_b), fx_db(x->snr_y), fx_num(g, sizeof(g), "%.2f", x->gain_db),
                         fx_num(e, sizeof(e), "%.2f", x->est_db), fx_num(dr, sizeof(dr), "%.2f", x->drop_db),
                         fx_num(wd, sizeof(wd), "%.2f", ab_db),
                         fx_num(wp, sizeof(wp), "%.1f", ab_deg),
                         fx_num(dv, sizeof(dv), "%.2f", x->split.div_db),
                         fx_num(cn, sizeof(cn), "%.2f", x->split.canc_db),
                         fx_num(bd, sizeof(bd), "%.2f", x->split.bound_db),
                         fx_num(bs, sizeof(bs), "%.2f", x->split.best_db),
                         fx_num(of, sizeof(of), "%.2f", x->off_db), x->pulse ? "true" : "false");
  if (n <= 0 || (size_t)n >= sizeof(d) - 6) { return; }
  pthread_mutex_lock(&skrs.lock);
  if (skrs.on) { sendto(skrs.sock, d, (size_t)n + 6, 0, (struct sockaddr *)&skrs.to, sizeof(skrs.to)); }
  pthread_mutex_unlock(&skrs.lock);
}

static void *fx_ctl_thread(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "fast-ctl");
  int tick = 0;
  for (;;) {
    usleep(50000);
    for (int r = 0; r < sk.nfast; r++) {
      fx_estimate(r, 0.05);
      if (fx[r].on && (tick & 1)) { fx_meters(r); }
    }
    tick++;
  }
  return NULL;
}

/* The sender: every receiver's new y, FX_PER_DG samples a datagram, at once. */
static void *fx_send_thread(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "fast-send");
  uint8_t d[SKRS_HDR + 6 * 64];
  for (;;) {
    int sent = 0;
    for (int r = 0; r < sk.nfast; r++) {
      Fx *x = &fx[r];
      if (!x->on) { continue; }
      const uint64_t wr = __atomic_load_n(&x->wr, __ATOMIC_ACQUIRE);
      const uint32_t tg = __atomic_load_n(&x->tgen, __ATOMIC_SEQ_CST);
      if (x->rd_tgen != tg || wr < x->rd) { x->rd_tgen = tg; x->rd = wr; continue; }
      if (wr - x->rd > FX_BUF / 2) { x->rd = wr - FX_PER_DG; x->lost = 1; }
      while (wr - x->rd >= FX_PER_DG) {
        memcpy(d, "SKRX", 4);
        d[4] = 1;
        d[5] = (uint8_t)r;
        d[6] = (uint8_t)x->mode;
        d[7] = (uint8_t)((x->lost ? 1 : 0) | ((sk.flags >> 1) & 3) << 1);
        x->lost = 0;
        const uint32_t ep = sk.sync_gen;
        d[8] = (uint8_t)(ep >> 24); d[9] = (uint8_t)(ep >> 16); d[10] = (uint8_t)(ep >> 8); d[11] = (uint8_t)ep;
        for (int b = 0; b < 8; b++) { d[12 + b] = (uint8_t)(x->rd >> (56 - 8 * b)); }
        d[20] = 0;
        d[21] = FX_PER_DG;
        uint8_t *q = d + SKRS_HDR;
        for (int k = 0; k < FX_PER_DG; k++, q += 6) {
          const uint64_t idx = x->rd + (uint64_t)k;
          const uint64_t w = x->w[2][idx % FX_BUF];
          if ((w >> 48) == (idx & 0xffff)) { memcpy(q, &w, 6); } else { memset(q, 0, 6); }
        }
        x->rd += FX_PER_DG;
        pthread_mutex_lock(&skrs.lock);
        if (skrs.on) {
          sendto(skrs.sock, d, SKRS_HDR + 6 * FX_PER_DG, 0, (struct sockaddr *)&skrs.to, sizeof(skrs.to));
        }
        pthread_mutex_unlock(&skrs.lock);
        x->packets++;
        sent = 1;
      }
    }
    if (!sent) { usleep(fx_any ? 200 : 20000); }
  }
  return NULL;
}

/* SKRC 5 (set) / 6 (off) from the SKRS client; under skrs.lock. The answer:
 * "SKRC" 1 0x85 rx on why (0 ok, 1 no fast receivers in this bitstream, 2 no
 * such receiver, 3 short). */
static void fx_command_locked(const uint8_t *b, ssize_t len, uint8_t ans[8]) {
  memcpy(ans, "SKRC", 4);
  ans[4] = 1;
  ans[5] = 0x85;
  ans[6] = len >= 7 ? b[6] : 0;
  ans[7] = 0;
  if (!sk.nfast) { ans[7] = 1; return; }
  if (len < 7) { ans[7] = 3; return; }
  const int r = b[6];
  if (r >= sk.nfast) { ans[7] = 2; return; }
  Fx *x = &fx[r];
  if (b[5] == 6) {
    x->on = 0;
    ans[6] = (uint8_t)r;
    return;
  }
  if (len < 20) { ans[7] = 3; return; }
  uint32_t hz = (uint32_t)b[7] << 24 | (uint32_t)b[8] << 16 | (uint32_t)b[9] << 8 | b[10];
  if (hz > ADC_NYQ) { hz = ADC_NYQ; }
  const int mode = b[11] < FX_NMODE ? b[11] : FX_GAIN;
  const int16_t g = (int16_t)(b[12] << 8 | b[13]), ph = (int16_t)(b[14] << 8 | b[15]);
  const int16_t lo = (int16_t)(b[16] << 8 | b[17]), hi = (int16_t)(b[18] << 8 | b[19]);
  const int was_on = x->on;
  if (!was_on || x->lo != lo || x->hi != hi || x->hz != hz) { x->gen++; }
  if (!was_on) {
    x->ref = 0;
    x->wcur[0] = 1;
    x->wcur[1] = 0;
    x->ca[0] = 1; x->ca[1] = 0; x->cb[0] = 0; x->cb[1] = 0;
  }
  x->on = 1;
  x->hz = hz;
  x->mode = mode;
  x->g_db = g / 100.0;
  x->ph_deg = ph / 10.0;
  x->lo = lo < hi ? lo : hi;
  x->hi = lo < hi ? hi : lo;
  ans[7] = 0;
}

static void fx_all_off_locked(void) {
  for (int r = 0; r < sk.nfast; r++) { fx[r].on = 0; }
}

static int fx_is_on(int r) { return fx[r].on; }

/* The fast receivers' registers (sk_program, under sk.lock). */
static void fx_program_locked(void) {
  if (!sk.nfast) { return; }
  uint32_t en = 0;
  for (int r = 0; r < sk.nfast; r++) {
    const Fx *x = &fx[r];
    sk.cfg[FX_CFG + 8 * r] = (uint32_t)llround(x->hz / ADC_HZ * 4294967296.0);
    if (x->on) { en |= 1u << r; }
  }
  /* the new increments take effect at control's apply (skr_latch), as the slots' */
  sk.cfg[0] = sk.ctrl | 2u;
  sk.cfg[0] = sk.ctrl;
  for (int r = 0; r < sk.nfast; r++) { fx_write_locked(r); }
  sk.cfg[FX_EN] = en;
  fx_any = en != 0;
  pin_fast(__builtin_popcount(en));
}

/* --sim-skrf-fast: the fast block's words — each receiver's A and B as a
 * scene in its 12 kHz (a station 700 Hz up, on B 70° ahead; a carrier 1500 Hz
 * up, 9 dB over the station on A, on B 0.8 × at −110°; each input's own
 * noise), y from the registers as the FPGA forms it. Tuned on 160 m the
 * scene has broadband pulses besides (1.5 s every 8 s, 18 dB over the noise,
 * both antennas alike, from near the station's direction: B 60° ahead —
 * longer than the 0.5 s heard on 160 m, so that learnt they would also
 * bring Auto's null: without the pulse rule the station fell to −0.4 dB
 * over the better antenna and the weight turned round), on
 * 80 m a local noise source both antennas hear, 6 dB over their own noise
 * (B 0.9 × at −100°) — the gate fastrx. */
static void sim_put(uint64_t w);

static double sim_noise(uint64_t t, unsigned salt) {
  uint64_t h = (t + 1) * 0x9E3779B97F4A7C15ull ^ (uint64_t)salt * 0xD1B54A32D192ED03ull;
  h ^= h >> 31; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 29; h *= 0x94D049BB133111EBull; h ^= h >> 32;
  return ((double)(h & 0xFFFFFF) / 8388608.0 - 1.0) + ((double)((h >> 24) & 0xFFFFFF) / 8388608.0 - 1.0);
}

static void sim_fx_word(int r, int ss, uint64_t t, double re, double im) {
  const int32_t vi = (int32_t)lrint(fmax(-1, fmin(1, re)) * 8388607.0);
  const int32_t vq = (int32_t)lrint(fmax(-1, fmin(1, -im)) * 8388607.0);   /* RF-inverted */
  uint64_t w = 0;
  uint8_t *b = (uint8_t *)&w;
  b[0] = (uint8_t)(vi >> 16); b[1] = (uint8_t)(vi >> 8); b[2] = (uint8_t)vi;
  b[3] = (uint8_t)(vq >> 16); b[4] = (uint8_t)(vq >> 8); b[5] = (uint8_t)vq;
  const unsigned vc = (unsigned)(t & 1023);
  w |= (uint64_t)((vc >> 2) & 0xff) << 48 | (uint64_t)(0x80u | (unsigned)r << 4 | (unsigned)ss << 2 | (vc & 3)) << 56;
  sim_put(w);
}

static void sim_fx(uint64_t t) {
  const uint32_t en = sk.sim_cfg[FX_EN];
  for (int r = 0; r < sk.nfast; r++) {
    if (!((en >> r) & 1)) { continue; }
    const double ts = (double)(t % 12000) / FX_RATE;
    const p2_cplx st = 0.004 * cexp(I * 2 * M_PI * 700.0 * ts);
    const p2_cplx cr = 0.0112 * cexp(I * 2 * M_PI * 1500.0 * ts);
    const p2_cplx na = 0.0012 * (sim_noise(t, 11u + 4u * r) + I * sim_noise(t, 12u + 4u * r));
    const p2_cplx nb = 0.0012 * (sim_noise(t, 13u + 4u * r) + I * sim_noise(t, 14u + 4u * r));
    p2_cplx a = st + cr + na;
    p2_cplx b = st * cexp(I * 70.0 * M_PI / 180) + 0.8 * cr * cexp(-I * 110.0 * M_PI / 180) + nb;
    const uint32_t hz = fx[r].hz;
    if (hz >= 1800000 && hz < 2000000 && t % 96000 < 18000) {            /* 160 m: a pulse */
      const p2_cplx pl = 0.0095 * (sim_noise(t, 31u + 4u * r) + I * sim_noise(t, 32u + 4u * r));
      a += pl;
      b += pl * cexp(I * 60.0 * M_PI / 180);
    } else if (hz >= 3500000 && hz < 4000000) {                          /* 80 m: a local noise */
      const p2_cplx ln = 0.0024 * (sim_noise(t, 33u + 4u * r) + I * sim_noise(t, 34u + 4u * r));
      a += ln;
      b += 0.9 * ln * cexp(-I * 100.0 * M_PI / 180);
    }
    /* as the block: y_inv = c_reg·conj(x) — in true orientation conj(c_reg)·x */
    const volatile uint32_t *c = sk.sim_cfg + FX_CFG + 8 * r;
    const p2_cplx ca = (int32_t)c[1] / FX_ONE + I * ((int32_t)c[2] / FX_ONE);
    const p2_cplx cb = (int32_t)c[3] / FX_ONE + I * ((int32_t)c[4] / FX_ONE);
    const p2_cplx y = conj(ca) * a + conj(cb) * b;
    sim_fx_word(r, 0, t, creal(a), cimag(a));
    sim_fx_word(r, 1, t, creal(b), cimag(b));
    sim_fx_word(r, 2, t, creal(y), cimag(y));
  }
}

static void fx_status_json(FILE *f) {
  fprintf(f, ",\"fast\":{\"receivers\":%d,\"rx\":[", sk.nfast);
  for (int r = 0; r < sk.nfast; r++) {
    const Fx *x = &fx[r];
    fprintf(f, "%s{\"on\":%s,\"hz\":%u,\"mode\":\"%s\",\"lo\":%d,\"hi\":%d,\"packets\":%llu,\"pulses\":%llu}",
            r ? "," : "", x->on ? "true" : "false", x->hz, fx_mode_name[x->mode], x->lo, x->hi,
            (unsigned long long)x->packets, (unsigned long long)x->pulses);
  }
  fprintf(f, "]}");
}

static void fx_init(void) {
  if (!sk.nfast) { return; }
  fx = calloc((size_t)sk.nfast, sizeof(Fx));
  if (!fx) { perror("calloc"); exit(1); }
  for (int r = 0; r < sk.nfast; r++) {
    fx[r].ca[0] = 1;
    fx[r].wcur[0] = 1;
    fx[r].gain_db = fx[r].off_db = NAN;          /* nothing measured yet */
    p2_split(NAN, &(P2Cov){ 0, 0, 0 }, &(P2Cov){ 0, 0, 0 }, &fx[r].split);
  }
}

static void skrs_init(const Inst *a) {
  skrs.sock = socket(AF_INET, SOCK_DGRAM, 0);
  if (skrs.sock < 0) { perror("socket"); return; }
  int yes = 1, big = 4 << 20;
  setsockopt(skrs.sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
  setsockopt(skrs.sock, SOL_SOCKET, SO_SNDBUF, &big, sizeof(big));
  struct sockaddr_in b = a->bind_addr;
  b.sin_port = htons((uint16_t)(ntohs(a->bind_addr.sin_port) + 1));     /* 1025 beside 1024 */
  if (a->ifname[0]) {
    setsockopt(skrs.sock, SOL_SOCKET, SO_BINDTODEVICE, a->ifname, strlen(a->ifname) + 1);
  }
  if (bind(skrs.sock, (struct sockaddr *)&b, sizeof(b)) < 0) {
    perror("SKRS bind");
    close(skrs.sock);
    skrs.sock = -1;
    return;
  }
  pthread_t t;
  if (pthread_create(&t, NULL, skrs_ctl_thread, NULL) == 0) { pthread_detach(t); }
  if (pthread_create(&t, NULL, skrs_send_thread, NULL) == 0) { pthread_detach(t); }
  if (sk.nfast) {
    if (pthread_create(&t, NULL, fx_ctl_thread, NULL) == 0) { pthread_detach(t); }
    if (pthread_create(&t, NULL, fx_send_thread, NULL) == 0) { pthread_detach(t); }
  }
}

/* n samples of receiver r from in->sk_rd on, as the stock FIFO's words (the
 * first 6 bytes I then Q, big-endian 24 bits); a sample the ring lost is 0. */
static void sk_read(Inst *in, int r, uint64_t *out, int n) {
  const SkSlot *x = &sk.slot[8 * in->k + r];
  for (int k = 0; k < n; k++) {
    const uint64_t i = in->sk_rd + (uint64_t)k;
    const uint64_t w = x->w[i % SK_BUF];
    out[k] = (w >> 48) == (i & 0xffff) ? w : 0;
  }
}


/* ---- EP6: the stream ----------------------------------------------------------- */

static void *ep6_thread(void *arg) {
  Inst *in = arg;
  static const uint8_t header[40] = {
    127, 127, 127, 0, 0, 33, 17, 25,
    127, 127, 127, 8, 0, 0, 0, 0,
    127, 127, 127, 16, 0, 0, 0, 0,
    127, 127, 127, 24, 0, 0, 0, 0,
    127, 127, 127, 32, 66, 66, 66, 66,
  };
  static __thread uint64_t data[NRX][512];
  uint8_t buffer[25 * 1032];
  struct iovec iov[25];
  struct mmsghdr dgram[25];
  memset(dgram, 0, sizeof(dgram));
  pthread_mutex_lock(&in->lock);
  struct sockaddr_in to = in->client;
  pthread_mutex_unlock(&in->lock);
  for (int i = 0; i < 25; i++) {
    *(uint32_t *)(buffer + i * 1032) = 0x0601feef;
    iov[i].iov_base = buffer + i * 1032;
    iov[i].iov_len = 1032;
    dgram[i].msg_hdr.msg_iov = &iov[i];
    dgram[i].msg_hdr.msg_iovlen = 1;
    dgram[i].msg_hdr.msg_name = &to;
    dgram[i].msg_hdr.msg_namelen = sizeof(to);
  }
  /* GSO: the m datagrams of a batch as one send (UDP_SEGMENT, kernel 4.18+),
   * cut into 1032-byte datagrams by the kernel — each identical to one
   * sendmmsg would send; refused once, sendmmsg from then on */
  int gso = use_gso;
  char cbuf[CMSG_SPACE(sizeof(uint16_t))];
  struct iovec giov = { buffer, 0 };
  struct msghdr gmsg = { .msg_name = &to, .msg_namelen = sizeof(to), .msg_iov = &giov, .msg_iovlen = 1,
                         .msg_control = cbuf, .msg_controllen = sizeof(cbuf) };
  memset(cbuf, 0, sizeof(cbuf));
  struct cmsghdr *cm = CMSG_FIRSTHDR(&gmsg);
  cm->cmsg_level = SOL_UDP;
  cm->cmsg_type = UDP_SEGMENT;
  cm->cmsg_len = CMSG_LEN(sizeof(uint16_t));
  const uint16_t seg = 1032;
  memcpy(CMSG_DATA(cm), &seg, sizeof(seg));
  int header_offset = 0;
  in->seq = 0;
  sk_program();                                  /* its slots on (skrf)     */
  stream_reset(in);
  int was = in->receivers;
  const int marked = in->marked;
  while (in->enable) {
    const int receivers = in->receivers;
    const int size = receivers * 6 + 2, n = 504 / size, m = 256 / n;
    const uint32_t r0 = __atomic_load_n(&in->resets, __ATOMIC_SEQ_CST);
    if (r0 != in->seen_resets) {                 /* a reset began an epoch */
      in->seen_resets = r0;
      in->epoch = in->reset_epoch;
      in->idx = 0;
    }
    /* only the receivers asked for are read (the rest overflow on their
     * own — F0: that stalls nobody); a new count realigns them all */
    if (receivers != was) {
      was = receivers;
      sk_program();
      stream_reset(in);
      continue;
    }
    if (skrf) {
      pthread_rwlock_rdlock(&fifo_rw);
      if (__atomic_load_n(&in->resets, __ATOMIC_SEQ_CST) != in->seen_resets) {
        pthread_rwlock_unlock(&fifo_rw);
        continue;
      }
      uint64_t avail = 0;
      int st = sk_avail(in, receivers, &avail);
      if (hw.force_overflow[in->k]) {
        hw.force_overflow[in->k] = 0;
        st = -1;
      }
      if (st < 0) {                    /* fell a buffer behind, or a new timeline */
        pthread_rwlock_unlock(&fifo_rw);
        if (st == -1) {
          in->overflows++;
          logf_("%s: overflow — RX1's slot %d at %llu, the stream at %llu (%d receivers)", in->name,
                8 * in->k, (unsigned long long)sk_wr(&sk.slot[8 * in->k]), (unsigned long long)in->sk_rd,
                receivers);
        }
        stream_reset(in);
        continue;
      }
      const uint64_t need = (uint64_t)(m * n * 2);
      if (avail < need) {
        pthread_rwlock_unlock(&fifo_rw);
        long us = (long)((double)(need - avail) * 1e6 / rate_hz(in));
        usleep((useconds_t)(us < 200 ? 200 : us > 20000 ? 20000 : us));
        continue;
      }
      for (int r = 0; r < receivers; r++) { sk_read(in, r, data[r], m * n * 2); }
      in->sk_rd += need;
      pthread_rwlock_unlock(&fifo_rw);
    } else {
    pthread_rwlock_rdlock(&fifo_rw);
    if (__atomic_load_n(&in->resets, __ATOMIC_SEQ_CST) != in->seen_resets) {
      pthread_rwlock_unlock(&fifo_rw);           /* reset meanwhile: adopt it */
      continue;
    }
    unsigned c = fifo_count(in);
    /* the stock FIFO's depth; --sim: 8× — a gate on a loaded PC (12 on 8
     * cores, 2026-11-27) missed 2.7 ms at 384 k and counted overflows the
     * board never has; ctl sim-overflow forces one where a gate wants it */
    if (c >= (hw.sim ? 16384u : 2048u) || (hw.sim && hw.force_overflow[in->k])) {
      pthread_rwlock_unlock(&fifo_rw);
      hw.force_overflow[in->k] = 0;
      in->overflows++;
      stream_reset(in);
      continue;
    }
    const unsigned need = (unsigned)(m * n * 4);
    if (c < need) {                    /* sleep until the batch is due, not 1 ms polls */
      pthread_rwlock_unlock(&fifo_rw);
      long us = (long)((need - c) / 2 * 1e6 / rate_hz(in));
      usleep((useconds_t)(us < 200 ? 200 : us > 20000 ? 20000 : us));
      continue;
    }
    for (int r = 0; r < receivers; r++) { fifo_read_n(in, r, data[r], m * n * 2); }
    if (hw.sim) { hw.taken[in->k] += (uint64_t)(m * n * 2); }
    pthread_rwlock_unlock(&fifo_rw);
    }
    for (int i = 0; i < m; i++) {
      const uint32_t be = htonl(in->seq++);
      memcpy(buffer + i * 1032 + 4, &be, 4);
    }
    int data_offset = 0;
    for (int i = 0; i < m * 2; i++) {
      uint8_t *p = buffer + i * 516 - i % 2 * 4 + 8;
      if (marked) {
        /* the epoch and the packet's first sample (docs/PHASING.md) */
        const uint64_t ix = in->idx + (uint64_t)(i / 2) * 2 * n;
        const uint8_t h[8] = { 127, 127, 127,
                               i % 2 ? 0x80 : 0x78,
                               i % 2 ? (uint8_t)(ix >> 24) : in->epoch,
                               i % 2 ? (uint8_t)(ix >> 16) : (uint8_t)(ix >> 40),
                               i % 2 ? (uint8_t)(ix >> 8) : (uint8_t)(ix >> 32),
                               i % 2 ? (uint8_t)ix : (uint8_t)(in->paired ? 1 : 0) };
        memcpy(p, h, 8);
      } else {
        memcpy(p, header + header_offset, 8);
        header_offset = header_offset >= 32 ? 0 : header_offset + 8;
      }
      p += 8;
      memset(p, 0, 504);
      for (int j = 0; j < n; j++) {
        for (int r = 0; r < receivers; r++) { memcpy(p + r * 6, &data[r][data_offset], 6); }
        data_offset++;
        p += size;
      }
    }
    int sent;
    if (gso) {
      giov.iov_len = (size_t)m * 1032;
      sent = sendmsg(in->sock, &gmsg, 0) < 0 ? -1 : m;
      if (sent < 0 && (errno == EINVAL || errno == ENOPROTOOPT || errno == EIO || errno == EOPNOTSUPP)) {
        logf_("%s: UDP GSO refused (%s) — sendmmsg from now on", in->name, strerror(errno));
        gso = use_gso = 0;
        sent = sendmmsg(in->sock, dgram, m, 0);
      }
    } else {
      sent = sendmmsg(in->sock, dgram, m, 0);
    }
    if (sent > 0) { in->packets += (uint64_t)sent; }
    in->idx += (uint64_t)m * 2 * n;
  }
  in->active = 0;
  return NULL;
}

static void stream_stop(Inst *in) {
  if (!in->active) { return; }
  in->enable = 0;
  pthread_join(in->thread, NULL);
  in->active = 0;
  if (in->marked) {                 /* the skimmer's inputs end with its stream */
    in->marked = 0;
    in->paired = 0;
    *in->sel = in->base_sel;
  }
  sk_program();                     /* its slots off (skrf)                     */
}

static void stream_start(Inst *in, const struct sockaddr_in *from, int marked, int paired) {
  stream_stop(in);
  pthread_mutex_lock(&in->lock);
  in->marked = marked;
  in->paired = marked && paired;
  in->client = *from;
  in->since = time(NULL);
  in->packets = 0;
  in->unreach_first_ns = in->unreach_last_ns = 0;
  in->unreach_count = 0;
  pthread_mutex_unlock(&in->lock);
  in->enable = 1;
  in->active = 1;
  if (pthread_create(&in->thread, NULL, ep6_thread, in) != 0) {
    perror("pthread_create");
    in->active = in->enable = 0;
  }
}

/* The ADC word (C0 = 0x1C: C1 RX1..RX4, C2 RX5..RX8, 2 bits each, 1 = IN2)
 * from from: taken when from is the marked client streaming now; kept for
 * a marked start from that address that follows (the client configures
 * before it starts). Another client's word changes nothing — its inputs
 * are the manager's (ctl sel), not its own. */
static void adc_word(Inst *in, const uint8_t *f, const struct sockaddr_in *from) {
  uint8_t sel = 0;
  for (int r = 0; r < 8; r++) {
    if (((f[1 + r / 4] >> (2 * (r % 4))) & 3) == 1) { sel |= (uint8_t)(1u << r); }
  }
  in->adc_from = *from;
  in->adc_sel = sel;
  in->adc_have = 1;
  if (in->active && in->marked && from->sin_addr.s_addr == in->client.sin_addr.s_addr &&
      from->sin_port == in->client.sin_port) {
    *in->sel = sel;
    sk_program();
  }
}

/* An instance's IPv4 now (network order; 0 = none): its interface's (DHCP
 * may change it), or the address it is bound to (--sim). */
static uint32_t inst_ipv4(const Inst *in) {
  if (!in->ifname[0]) { return in->bind_addr.sin_addr.s_addr; }
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) { return 0; }
  struct ifreq ifr;
  memset(&ifr, 0, sizeof(ifr));
  snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", in->ifname);
  uint32_t a = 0;
  if (ioctl(s, SIOCGIFADDR, &ifr) == 0) { a = ((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr.s_addr; }
  close(s);
  return a;
}

/* One EP2 control frame (C0 at frame[0]), as Pavel's process_ep2. */
static void ep2_frame(Inst *in, const uint8_t *f, const struct sockaddr_in *from) {
  if (f[0] == 0x1C || f[0] == 0x1D) {
    adc_word(in, f, from);
    return;
  }
  static const int rx_of[38] = {
    [4] = 1, [5] = 1, [6] = 2, [7] = 2, [8] = 3, [9] = 3, [10] = 4, [11] = 4,
    [12] = 5, [13] = 5, [14] = 6, [15] = 6, [16] = 7, [17] = 7, [36] = 8, [37] = 8,
  };
  if (f[0] == 0 || f[0] == 1) {
    in->receivers = ((f[4] >> 3) & 7) + 1;
    static const uint16_t reg[4] = { 1280, 640, 320, 160 };
    const uint16_t was = *in->rate;
    *in->rate = reg[f[1] & 3];
    if (skrf && *in->rate != was) { sk_program(); }   /* its slots to that stage */
    return;
  }
  if (f[0] >= 38 || !rx_of[f[0]]) { return; }
  uint32_t hz;
  memcpy(&hz, f + 1, 4);
  hz = ntohl(hz);
  if (hz > ADC_NYQ) { return; }
  const int rx = rx_of[f[0]] - 1;
  const uint32_t was = in->freq_hz[rx];
  in->freq_hz[rx] = hz;
  *in->freq[rx] = phase_word(hz);
  if (skrf && hz != was) { sk_program(); }
}

/* An ICMP error queued on the socket: port unreachable from our client
 * counts towards the orphan stop. */
static void read_errqueue(Inst *in) {
  for (;;) {
    uint8_t buf[64], cbuf[512];
    struct sockaddr_in from;
    struct iovec iov = { buf, sizeof(buf) };
    struct msghdr msg = { .msg_name = &from, .msg_namelen = sizeof(from), .msg_iov = &iov,
                          .msg_iovlen = 1, .msg_control = cbuf, .msg_controllen = sizeof(cbuf) };
    if (recvmsg(in->sock, &msg, MSG_ERRQUEUE | MSG_DONTWAIT) < 0) { return; }
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
      if (c->cmsg_level != IPPROTO_IP || c->cmsg_type != IP_RECVERR) { continue; }
      const struct sock_extended_err *ee = (const void *)CMSG_DATA(c);
      if (ee->ee_origin != SO_EE_ORIGIN_ICMP || ee->ee_type != 3 || ee->ee_code != 3) { continue; }
      pthread_mutex_lock(&in->lock);
      const int ours = in->active && from.sin_addr.s_addr == in->client.sin_addr.s_addr &&
                       from.sin_port == in->client.sin_port;
      if (ours) {
        const int64_t now = mono_ns();
        if (!in->unreach_first_ns || now - in->unreach_last_ns > 3000000000LL) {
          in->unreach_first_ns = now;               /* a fresh run of them */
        }
        in->unreach_last_ns = now;
        in->unreach_count++;
      }
      pthread_mutex_unlock(&in->lock);
    }
  }
}

static void check_orphan(Inst *in) {
  if (!in->active || !in->unreach_first_ns) { return; }
  const int64_t now = mono_ns();
  if (now - in->unreach_last_ns > 3000000000LL) {   /* the run ended: not dead */
    in->unreach_first_ns = 0;
    return;
  }
  if (in->unreach_last_ns - in->unreach_first_ns >= (int64_t)orphan_s * 1000000000LL) {
    char a[32];
    inet_ntop(AF_INET, &in->client.sin_addr, a, sizeof(a));
    logf_("%s: %s:%u answers its stream only with port-unreachable for %d s — "
          "an orphan, stopped", in->name, a, ntohs(in->client.sin_port), orphan_s);
    stream_stop(in);
    in->orphan_stops++;
    in->unreach_first_ns = 0;
  }
}

static int open_socket(Inst *in) {
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) { perror("socket"); return -1; }
  int yes = 1, big = 2 << 20;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
  setsockopt(s, SOL_SOCKET, SO_SNDBUF, &big, sizeof(big));
  setsockopt(s, IPPROTO_IP, IP_RECVERR, &yes, sizeof(yes));
  if (in->ifname[0]) {
    if (setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, in->ifname, strlen(in->ifname) + 1) < 0) {
      perror("SO_BINDTODEVICE");
      close(s);
      return -1;
    }
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, in->ifname, IFNAMSIZ - 1);
    if (ioctl(s, SIOCGIFHWADDR, &ifr) == 0) { memcpy(in->mac, ifr.ifr_hwaddr.sa_data, 6); }
  }
  if (bind(s, (struct sockaddr *)&in->bind_addr, sizeof(in->bind_addr)) < 0) {
    perror("bind");
    close(s);
    return -1;
  }
  return s;
}

/* ---- the hardware watchdog (0.9) ------------------------------------------------
 * 2026-12-08: the board's kernel oopsed (a corrupt mount list: every read of
 * /proc/mounts segfaulted), a forced reboot then hung it, and nobody was at
 * the station to pull the plug. The Zynq's own watchdog (cadence_wdt,
 * /dev/watchdog) resets the board when it is not fed: a thread feeds it while
 * the P1 server's loop (it turns at least once a second) still turns. Armed
 * only
 *   - with --watchdog N (start.sh passes it; the sims never do),
 *   - after the agent has run --watchdog-after s (120): an agent that
 *     crashes at boot never arms it, so a bad install cannot become a reboot
 *     loop, and
 *   - when the kernel lets it be disarmed (its nowayout 0): a clean stop
 *     (stop.sh's killall = SIGTERM: Uninstall, a reinstall) writes the magic
 *     'V' and closes it, so Pavel Demin's servers after an Uninstall are not
 *     reset by it. A crash leaves it armed: the board restarts, start.sh
 *     brings the agent back.
 *
 * 0.12, the reset itself (2026-12-17: hra3's board restarted after a kernel
 * panic, and its watchdog was seen to be no use): cadence_wdt resets the
 * board only where the device tree says `reset-on-timeout`; Pavel Demin's
 * does not, so the driver starts the Zynq's SWDT with its interrupt alone
 * (mode register 0x35: WDEN, IRQEN, a 16-clock pulse; IRQ 48 "Watchdog timed
 * out. Internal reset not enabled") and a hung board never restarted. Once
 * armed, the agent sets RSTEN in the SWDT's mode register (ZMR, 0xF8005000,
 * written with the key 0xABC) and clears IRQEN — only where /dev/watchdog is
 * the cdns-wdt driver's f8005000.watchdog (sysfs), and the register says it
 * runs (WDEN). The driver's keepalive writes the restart register alone, so
 * the bit stays; every feed looks again. The magic close (its stop) clears
 * the whole register, as before. `watchdog_reset` in ctl status: true = a
 * hung board restarts, false = it would not, null = not the Zynq's. */
#define SWDT_BASE  0xF8005000u
#define ZMR_WDEN   0x001u
#define ZMR_RSTEN  0x002u
#define ZMR_IRQEN  0x004u
#define ZMR_KEY    0x00ABC000u          /* ZKEY, bits 23:12: a write without it is ignored */
static struct {
  int         secs, after, fd, timeout;
  const char *dev, *nowayout;
  volatile unsigned beat;
  const char *state;                   /* off | waiting | armed | refused: why */
  char        why[96];
  const char *regs;                    /* --watchdog-regs: the gate's stand-in for the SWDT's page */
  volatile uint32_t *zmr;              /* the SWDT's mode register, mapped once armed */
  int         reset;                   /* 1 resets the board, 0 does not, -1 not known */
} wd = { 0, 120, -1, 0, "/dev/watchdog", NULL, 0, "off", "", NULL, NULL, -1 };

static void wd_signal(int sig) {
  /* IonoSpotter's bitstream: the DMA and the slots off before the agent goes
   * — a reload of the PL must never meet the ACP writing (fventuri's warning
   * for the TRX-duo, docs/BOARDS.md "fventuri's reboot guard") */
  if (skrf && !sk.sim && sk.cfg) {
    sk.cfg[0] = 0;
    usleep(2000);
  }
  if (wd.fd >= 0) {
    (void)!write(wd.fd, "V", 1);          /* the magic close: disarmed */
    close(wd.fd);
  }
  signal(sig, SIG_DFL);
  raise(sig);
}

/* the kernel's nowayout: '0' = the magic close disarms it */
static int wd_may_disarm(void) {
  const char *paths[] = { wd.nowayout, "/sys/class/watchdog/watchdog0/nowayout",
                          "/sys/module/cadence_wdt/parameters/nowayout" };
  for (int i = 0; i < 3; i++) {
    if (!paths[i]) { continue; }
    FILE *f = fopen(paths[i], "r");
    if (!f) { continue; }
    int c = fgetc(f);
    fclose(f);
    return c == '0' || c == 'N';
  }
  return -1;                               /* nobody says: do not arm it */
}

/* is this open device the Zynq's SWDT? /dev/watchdog (misc 10:130) is
 * watchdog0, a /dev/watchdogN its own number; its sysfs device must be
 * f8005000.watchdog, bound to cdns-wdt */
static int wd_last_is(const char *path, const char *name) {
  char *r = realpath(path, NULL);
  if (!r) { return 0; }
  const char *b = strrchr(r, '/');
  const int ok = strcmp(b ? b + 1 : r, name) == 0;
  free(r);
  return ok;
}

static int wd_is_swdt(int fd) {
  struct stat st;
  if (fstat(fd, &st) != 0 || !S_ISCHR(st.st_mode)) { return 0; }
  const unsigned ma = major(st.st_rdev), mi = minor(st.st_rdev);
  int n = ma == 10 && mi == 130 ? 0 : -1;
  for (int i = 0; i < 8 && n < 0; i++) {
    char p[64];
    snprintf(p, sizeof(p), "/sys/class/watchdog/watchdog%d/dev", i);
    FILE *f = fopen(p, "r");
    if (!f) { continue; }
    unsigned a, b;
    if (fscanf(f, "%u:%u", &a, &b) == 2 && a == ma && b == mi) { n = i; }
    fclose(f);
  }
  if (n < 0) { return 0; }
  char d[64], drv[72];
  snprintf(d, sizeof(d), "/sys/class/watchdog/watchdog%d/device", n);
  snprintf(drv, sizeof(drv), "%s/driver", d);
  return wd_last_is(d, "f8005000.watchdog") && wd_last_is(drv, "cdns-wdt");
}

/* RSTEN on and IRQEN off in a running SWDT; 1 = it resets the board now */
static int wd_zmr_set(volatile uint32_t *z) {
  const uint32_t v = *z;
  if (!(v & ZMR_WDEN)) { return 0; }
  if ((v & (ZMR_RSTEN | ZMR_IRQEN)) != ZMR_RSTEN) {
    *z = ZMR_KEY | (v & 0x1f0u) | ZMR_WDEN | ZMR_RSTEN;   /* the pulses' lengths kept */
  }
  return (*z & (ZMR_WDEN | ZMR_RSTEN | ZMR_IRQEN)) == (ZMR_WDEN | ZMR_RSTEN);
}

/* once armed: make the watchdog reset the board (0.12, above) */
static void wd_reset_on(int fd) {
  volatile uint32_t *z = NULL;
  if (wd.regs) {                                   /* the gate's stand-in */
    const int rf = open(wd.regs, O_RDWR | O_CLOEXEC);
    if (rf >= 0) {
      void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, rf, 0);
      z = p == MAP_FAILED ? NULL : p;
      close(rf);
    }
  } else if (!hw.sim && !sk.sim && wd_is_swdt(fd)) {
    const int mf = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
    if (mf >= 0) {
      void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, mf, SWDT_BASE);
      z = p == MAP_FAILED ? NULL : p;
      close(mf);
    }
    if (!z) { logf_("watchdog: the SWDT's registers not mapped (%s) — whether it resets the board is the kernel's", strerror(errno)); }
  } else {
    logf_("watchdog: %s is not the Zynq's SWDT (cdns-wdt, f8005000) — whether it resets the board is the kernel's", wd.dev);
  }
  if (!z) { return; }
  const uint32_t before = *z;
  wd.reset = wd_zmr_set(z);
  if (!wd.reset) {
    logf_("watchdog: its mode register says it is not running (0x%03x) — left as it is; a hung board would not restart",
          (unsigned)(before & 0xfffu));
    munmap((void *)z, 4096);
    return;
  }
  wd.zmr = z;
  if ((before & (ZMR_RSTEN | ZMR_IRQEN)) != ZMR_RSTEN) {
    logf_("watchdog: resets the board — RSTEN set (the kernel had left it to an interrupt: 0x%03x → 0x%03x)",
          (unsigned)(before & 0xfffu), (unsigned)(*z & 0xfffu));
  } else {
    logf_("watchdog: resets the board (the kernel's own setting)");
  }
}

static void *wd_thread(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "watchdog");
  wd.state = "waiting";
  sleep((unsigned)wd.after);
  const int may = wd_may_disarm();
  if (may != 1) {
    snprintf(wd.why, sizeof(wd.why), may == 0 ? "the kernel's nowayout: it could never be disarmed"
                                              : "the kernel does not say whether it can be disarmed");
    wd.state = "refused";
    logf_("watchdog not armed: %s", wd.why);
    return NULL;
  }
  const int fd = open(wd.dev, O_WRONLY | O_CLOEXEC);
  if (fd < 0) {
    snprintf(wd.why, sizeof(wd.why), "%s: %s", wd.dev, strerror(errno));
    wd.state = "refused";
    logf_("watchdog not armed: %s", wd.why);
    return NULL;
  }
  int t = wd.secs;
  if (ioctl(fd, WDIOC_SETTIMEOUT, &t) != 0 || ioctl(fd, WDIOC_GETTIMEOUT, &t) != 0) { t = wd.secs; }
  wd.timeout = t;
  wd.fd = fd;
  wd.state = "armed";
  logf_("watchdog armed: %s, %d s", wd.dev, t);
  wd_reset_on(fd);                          /* after the last ioctl: SETTIMEOUT rewrites the register */
  if (write(fd, "\0", 1) != 1) { logf_("watchdog: %s", strerror(errno)); }
  const int every = t >= 6 ? t / 3 : 1;
  unsigned last = __atomic_load_n(&wd.beat, __ATOMIC_RELAXED);
  int still = 0;                            /* seconds the server's loop stood */
  int again = 0;                            /* RSTEN set again (logged once) */
  for (;;) {
    sleep((unsigned)every);
    const unsigned b = __atomic_load_n(&wd.beat, __ATOMIC_RELAXED);
    still = b == last ? still + every : 0;
    last = b;
    if (still >= 10) {                      /* stuck: let the board restart */
      if (still < 10 + every) { logf_("watchdog: the server stood %d s — no longer fed", still); }
      continue;
    }
    if (wd.zmr && (*wd.zmr & (ZMR_RSTEN | ZMR_IRQEN)) != ZMR_RSTEN) {   /* rewritten under us */
      wd.reset = wd_zmr_set(wd.zmr);
      if (!again++) { logf_("watchdog: its mode register was rewritten — RSTEN set again (%s)", wd.reset ? "ok" : "failed"); }
    }
    if (write(fd, "\0", 1) != 1) { logf_("watchdog: %s", strerror(errno)); }
  }
  return NULL;
}

/* What stands (0.13): the server's loop, which the watchdog waits for, and
 * the datagrams of the stream. Only the log — the watchdog decides by its
 * own count above. Without a lock: a lock may be what they stand on (a
 * counter torn between its two halves here only makes it "moved"). */
#define STAND_SAY_S 3
static volatile int64_t sim_stand_ns;            /* ctl sim-stand: the server's loops stand until then */

static uint64_t packets_sent(int *streaming) {
  uint64_t n = 0;
  *streaming = 0;
  if (skrs.on && skrs.active) {
    *streaming = 1;
    for (int i = 0; i < skrs.n && i < (int)(sizeof(skrs.st) / sizeof(skrs.st[0])); i++) { n += skrs.st[i].packets; }
  }
  for (int k = 0; k < ninst; k++) {
    if (inst[k].active) {
      *streaming = 1;
      n += inst[k].packets;
    }
  }
  return n;
}

static void *stand_thread(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "stand");
  unsigned beat = __atomic_load_n(&wd.beat, __ATOMIC_RELAXED);
  uint64_t sent = 0, words = 0;
  int still = 0, silent = 0;
  for (;;) {
    const int64_t t0 = mono_ns();
    sleep(1);
    const double late = (mono_ns() - t0) * 1e-9 - 1.0;
    if (late > 1.0) { logf_("the board stood: a sleep of 1 s took %.1f s", late + 1.0); }
    const unsigned b = __atomic_load_n(&wd.beat, __ATOMIC_RELAXED);
    if (b != beat) {
      if (still >= STAND_SAY_S) { logf_("the server's loop goes on after %d s", still); }
      still = 0;
      beat = b;
    } else if (++still == STAND_SAY_S || still == 10) {
      logf_("the server's loop has stood for %d s", still);
      log_threads();
    }
    int on;
    const uint64_t n = packets_sent(&on), w = sk.words;
    if (!on || n != sent) {
      if (on && silent >= STAND_SAY_S) { logf_("the stream goes on after %d s", silent); }
      silent = 0;
    } else if (++silent == STAND_SAY_S) {
      logf_("no datagram of the stream sent for %d s%s", silent,
            !skrf ? "" : w != words ? " (the FPGA's words come)" : " (no word from the FPGA either)");
      log_threads();
    }
    sent = n;
    words = w;
  }
  return NULL;
}

static void *server_thread(void *arg) {
  Inst *in = arg;
  pthread_setname_np(pthread_self(), in->k ? "server-B" : "server-A");
  uint8_t reply[20] = { 0xef, 0xfe, 2, 0, 0, 0, 0, 0, 0, 25, 1, 'R', '_', 'P', 'I', 'T', 'A', 'Y', 'A', 8 };
  memcpy(reply + 3, in->mac, 6);
  for (;;) {
    struct pollfd p = { .fd = in->sock, .events = POLLIN };
    const int pr = poll(&p, 1, 1000);
    while (sim_stand_ns > mono_ns()) { usleep(20000); }
    __atomic_add_fetch(&wd.beat, 1, __ATOMIC_RELAXED);   /* the watchdog's sign of life */
    if (pr > 0 && (p.revents & POLLERR)) { read_errqueue(in); }
    check_orphan(in);
    if (pr <= 0 || !(p.revents & POLLIN)) { continue; }
    uint8_t buf[1032];
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    const ssize_t n = recvfrom(in->sock, buf, sizeof(buf), MSG_DONTWAIT, (struct sockaddr *)&from, &fl);
    if (n < 4) { continue; }                     /* errors (ECONNREFUSED…) too */
    uint32_t code;
    memcpy(&code, buf, 4);
    switch (code) {
    case 0x0201feef:
      if (n >= 1032) {
        ep2_frame(in, buf + 11, &from);
        ep2_frame(in, buf + 523, &from);
      }
      break;
    case 0x0002feef: {
      uint8_t out[60];
      memset(out, 0, sizeof(out));
      memcpy(out, reply, 20);
      out[2] = (uint8_t)(2 + (in->active || skrs_holds_inst(in->k) ? 1 : 0));
      if (n >= 8 && memcmp(buf + 4, "SKRP", 4) == 0) {   /* our client asks (byte 3 stays 0: it is part of the command) */
        memcpy(out + 0x14, "SKRP", 4);
        out[0x18] = AGENT_MAJOR;
        out[0x19] = AGENT_MINOR;
        out[0x1A] = MODE_P1;
        out[0x1B] = *in->sel;
        out[0x1C] = (uint8_t)in->k;
        if (ninst > 1) {                         /* the other instance's IPv4 */
          const uint32_t peer = inst_ipv4(&inst[1 - in->k]);
          memcpy(out + 0x1D, &peer, 4);
        }
        /* the skimmer's bitstream: its slots, and SKRS's port (FPGA.md) */
        out[0x21] = skrf ? (uint8_t)sk.nslots : 0;
        if (skrf && skrs.sock >= 0) {
          const uint16_t sp = (uint16_t)(ntohs(in->bind_addr.sin_port) + 1);
          out[0x22] = (uint8_t)(sp >> 8);
          out[0x23] = (uint8_t)sp;
        }
        /* 0.10: the board (boards.h), its ADC's bits and clock (Hz, big-endian) */
        out[0x24] = (uint8_t)brd.id;
        out[0x25] = (uint8_t)(skrf ? sk.bit_adc_bits : sk_board(brd.id)->adc_bits);
        out[0x26] = (uint8_t)(adc_hz >> 24);
        out[0x27] = (uint8_t)(adc_hz >> 16);
        out[0x28] = (uint8_t)(adc_hz >> 8);
        out[0x29] = (uint8_t)adc_hz;
      }
      sendto(in->sock, out, sizeof(out), 0, (struct sockaddr *)&from, fl);
      break;
    }
    case 0x0004feef:
      stream_stop(in);
      break;
    case 0x0104feef:
    case 0x0204feef:
    case 0x0304feef: {
      /* marked: "SKRP" in bytes 4–7; paired: byte 8 bit 0 (docs/PHASING.md) */
      const int mk = n >= 8 && memcmp(buf + 4, "SKRP", 4) == 0;
      if (skrs_holds_inst(in->k)) { break; }     /* its slots stream as SKRS */
      stream_start(in, &from, mk, mk && n >= 9 && (buf[8] & 1));
      if (in->marked && in->adc_have && in->adc_from.sin_addr.s_addr == from.sin_addr.s_addr &&
          in->adc_from.sin_port == from.sin_port) {
        *in->sel = in->adc_sel;
        sk_program();
      }
      break;
    }
    default:
      break;
    }
  }
  return NULL;
}

/* ---- status ---------------------------------------------------------------------- */

static int read_file(const char *path, char *buf, size_t room) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) { return -1; }
  ssize_t n = read(fd, buf, room - 1);
  close(fd);
  if (n < 0) { return -1; }
  buf[n] = 0;
  return (int)n;
}

static double read_num(const char *path, double dflt) {
  char b[64];
  return read_file(path, b, sizeof(b)) > 0 ? atof(b) : dflt;
}

/* The Zynq's XADC temperature, °C (NaN = none). */
static double fpga_temp(void) {
  const char *d = "/sys/bus/iio/devices/iio:device0/in_temp0_";
  char p[128];
  snprintf(p, sizeof(p), "%sraw", d);
  const double raw = read_num(p, NAN);
  snprintf(p, sizeof(p), "%soffset", d);
  const double off = read_num(p, NAN);
  snprintf(p, sizeof(p), "%sscale", d);
  const double sc = read_num(p, NAN);
  /* a code of 0 is no reading: Dan's TRX-duo (2026-12-13) answers 0 on every
   * XADC channel, the supplies too — −273 °C would reach the page and the
   * thermal guard */
  return isnan(raw) || isnan(off) || isnan(sc) || raw <= 0 ? NAN : (raw + off) * sc / 1000.0;
}

/* The board's EEPROM: the factory environment at 0x1800 — U-Boot's: the
 * CRC-32 of the 1020 bytes after it, then name=value, a NUL after each and
 * two at the end, the rest filled with 00 or FF. FALSE: not read. */
#define EE_ENV 1024
static const char *ee_path = "/sys/bus/i2c/devices/0-0050/eeprom";
static int ee_read(uint8_t env[EE_ENV]) {
  int fd = open(ee_path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) { return 0; }
  const ssize_t n = pread(fd, env, EE_ENV, 6144);
  close(fd);
  return n == EE_ENV;
}

/* Is it whole (0.14, after Pavel OK2PMU's check)? 1 its CRC is right, 0 it
 * is not, -1 not read. Said, never acted on: which boards and clones ship
 * with a wrong one is not known. */
static int ee_crc = -1;
static void ee_check(void) {
  uint8_t env[EE_ENV];
  if (!ee_read(env)) { return; }
  uint32_t c = 0xffffffffu;
  for (int i = 4; i < EE_ENV; i++) {
    c ^= env[i];
    for (int k = 0; k < 8; k++) { c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0); }
  }
  c = ~c;
  const uint32_t want = (uint32_t)env[0] | (uint32_t)env[1] << 8 | (uint32_t)env[2] << 16 | (uint32_t)env[3] << 24;
  ee_crc = c == want;
  if (!ee_crc) {
    logf_("the EEPROM's environment has a wrong CRC (%08x, it says %08x): its hw_rev may be damaged — "
          "nothing is refused for it", c, want);
  }
}

/* hw_rev=… from it. */
static void board_rev(char *out, size_t room) {
  snprintf(out, room, "%s", hw.sim || sk.sim ? "SIM" : "?");
  uint8_t raw[EE_ENV];
  if (!ee_read(raw)) { return; }
  const char *env = (const char *)raw + 4;                    /* after the CRC */
  for (size_t i = 0, n = EE_ENV - 4; i < n;) {
    const char *s = env + i;
    const size_t l = strnlen(s, n - i);
    if (strncmp(s, "hw_rev=", 7) == 0) {
      snprintf(out, room, "%.*s", (int)(l - 7 < 63 ? l - 7 : 63), s + 7);
      return;
    }
    i += l + 1;
  }
}

/* What start.sh found before it started the agent (a bitstream whose SHA-256
 * is not the installed one's, another board's card, which load of the FPGA
 * this is): a line each in a file of its own, into the log — and so to the
 * PC — and the status. A file, not an option: a start.sh and an agent of two
 * versions still go together. */
static const char *notes_path = "/tmp/ionospotter-rp.start";
static char start_notes[400];
static void notes_read(void) {
  FILE *f = fopen(notes_path, "r");
  if (!f) { return; }
  char l[LG_TEXT];
  size_t n = 0;
  for (int i = 0; i < 8 && fgets(l, sizeof(l), f); i++) {
    l[strcspn(l, "\r\n")] = 0;
    if (!*l) { continue; }
    logf_("start.sh: %s", l);
    const int k = snprintf(start_notes + n, sizeof(start_notes) - n, "%s%s", n ? "; " : "", l);
    n = k > 0 && (size_t)k < sizeof(start_notes) - n ? n + (size_t)k : sizeof(start_notes) - 1;
    if (n >= sizeof(start_notes) - 1) { break; }
  }
  fclose(f);
}

static void json_str(FILE *f, const char *s) {
  fputc('"', f);
  for (; *s; s++) {
    if (*s == '"' || *s == '\\') { fputc('\\', f); }
    if ((unsigned char)*s >= 0x20) { fputc(*s, f); }
  }
  fputc('"', f);
}

static void status_json(FILE *f) {
  char rev[64], b[256];
  board_rev(rev, sizeof(rev));
  const double t = fpga_temp();
  double l1 = 0, l5 = 0, l15 = 0, up = 0;
  if (read_file("/proc/loadavg", b, sizeof(b)) > 0) { sscanf(b, "%lf %lf %lf", &l1, &l5, &l15); }
  if (read_file("/proc/uptime", b, sizeof(b)) > 0) { up = atof(b); }
  long mem_total = 0, mem_avail = 0;
  FILE *mi = fopen("/proc/meminfo", "r");
  if (mi) {
    char line[128];
    while (fgets(line, sizeof(line), mi)) {
      sscanf(line, "MemTotal: %ld", &mem_total);
      sscanf(line, "MemAvailable: %ld", &mem_avail);
    }
    fclose(mi);
  }
  fprintf(f, "{\"agent\":\"%d.%d\",\"read_mode\":%d,\"gso\":%s,\"board\":", AGENT_MAJOR, AGENT_MINOR,
          read_mode, use_gso ? "true" : "false");
  json_str(f, rev);
  fprintf(f, ",\"mode\":\"%s\",\"sim\":%s,\"watchdog\":\"%s\",\"watchdog_s\":%d,\"watchdog_reset\":%s",
          monitor ? "monitor" : "p1", hw.sim || sk.sim ? "true" : "false", wd.state, wd.timeout,
          wd.reset > 0 ? "true" : wd.reset == 0 ? "false" : "null");   /* 0.12: does a hung board restart */
  /* 0.10: the board as the agent found it (boards.h; "board" above stays the hw_rev) */
  const SkBoard *bd = sk_board(brd.id);
  fprintf(f, ",\"hw\":{\"id\":%d,\"key\":", brd.id);
  json_str(f, bd->key);
  fprintf(f, ",\"name\":");
  json_str(f, bd->name);
  fprintf(f, ",\"zynq\":%d,\"idcode\":\"0x%08x\",\"source\":", brd.zynq, brd.idcode);
  json_str(f, brd.why ? brd.why : "");
  fprintf(f, ",\"trx_image\":%s,\"adc_bits\":%d,\"adc_hz\":%u,\"eeprom_crc\":%s}", brd.trx_hint ? "true" : "false",
          skrf ? sk.bit_adc_bits : bd->adc_bits, adc_hz, ee_crc < 0 ? "null" : ee_crc ? "true" : "false");
  if (start_notes[0]) {
    fprintf(f, ",\"start_notes\":");
    json_str(f, start_notes);
  }
  if (monitor) {
    fprintf(f, ",\"monitor\":");
    json_str(f, monitor_why);
  }
  fprintf(f, ",\"needs_reboot\":%s", access("/tmp/needs-reboot", F_OK) == 0 ? "true" : "false");
  if (skrf) {
    fprintf(f, ",\"fpga\":{\"bitstream\":\"%s\",\"version\":\"%d.%d\",\"slots\":%d,\"ticks\":%llu,"
               "\"words\":%llu,\"unknown\":%llu,\"overruns\":%llu,\"missing\":%llu,\"syncs\":%llu,\"flags\":%u,"
               "\"peak_in1\":%u,\"peak_in2\":%u,\"clips\":%u,\"clip_n1\":%llu,\"clip_n2\":%llu,"
               "\"clip_windows\":[%llu,%llu],\"clip_last\":[%lld,%lld],\"board\":\"%s\",\"adc_khz\":%u}",
            sk.nfast ? "skrf-fast" : "skrf", (sk.version >> 8) & 0xff, sk.version & 0xff, sk.nslots, (unsigned long long)sk.ticks,
            (unsigned long long)sk.words, (unsigned long long)sk.unknown, (unsigned long long)sk.overruns,
            (unsigned long long)sk.missing, (unsigned long long)sk.syncs, sk.flags, sk.peak1, sk.peak2, sk.clips,
            (unsigned long long)sk.clip_n[0], (unsigned long long)sk.clip_n[1],
            (unsigned long long)sk.clip_n[0], (unsigned long long)sk.clip_n[1],
            (long long)sk.clip_last[0], (long long)sk.clip_last[1], sk_board(sk.bit_board)->key, sk.bit_adc_khz);
    /* 0.14: the reader — its worst lag of the last one to two minutes and of
     * the run, how long the ring lasts, the two threads' CPUs */
    fprintf(f, ",\"reader\":{\"lag_ms\":%.1f,\"lag_max_ms\":%.1f,\"lag_max_up_s\":%lld,\"lag_late\":%llu,"
               "\"ring_ms\":%.0f,\"pin\":%s}",
            lag.cur_ms > lag.prev_ms ? lag.cur_ms : lag.prev_ms, lag.max_ms, (long long)(lag.max_at_ms / 1000),
            (unsigned long long)lag.late, lag.ring_ms,
            pin_said());
    pthread_mutex_lock(&skrs.lock);
    char a[32] = "";
    if (skrs.on) { inet_ntop(AF_INET, &skrs.to.sin_addr, a, sizeof(a)); }
    fprintf(f, ",\"skrs\":{\"streaming\":%s,\"client\":\"%s\",\"starts\":%llu,\"timeouts\":%llu,\"streams\":[",
            skrs.on ? "true" : "false", a, (unsigned long long)skrs.starts, (unsigned long long)skrs.timeouts);
    for (int i = 0; i < skrs.n && skrs.on; i++) {
      const SkrsStream *x = &skrs.st[i];
      fprintf(f, "%s{\"id\":%u,\"slot\":%d,\"hz\":%u,\"rate\":%u,\"input\":%d,\"active\":%s,\"packets\":%llu}",
              i ? "," : "", x->id, x->slot, x->hz, 384000u >> x->stage, x->in2 ? 2 : 1,
              (skrs.active >> i) & 1 ? "true" : "false", (unsigned long long)x->packets);
    }
    fprintf(f, "]}");
    fx_status_json(f);
    pthread_mutex_unlock(&skrs.lock);
  } else if (sk.sts && sk.bit_board) {      /* IonoSpotter's, another board's: not driven */
    fprintf(f, ",\"fpga\":{\"bitstream\":\"skrf\",\"version\":\"%d.%d\",\"slots\":%d,\"board\":\"%s\","
               "\"adc_khz\":%u,\"mismatch\":true}",
            (sk.version >> 8) & 0xff, sk.version & 0xff, sk.nslots, sk_board(sk.bit_board)->key, sk.bit_adc_khz);
  } else {
    fprintf(f, ",\"fpga\":{\"bitstream\":\"stock\"}");
  }
  if (isnan(t)) { fprintf(f, ",\"fpga_c\":null"); } else { fprintf(f, ",\"fpga_c\":%.1f", t); }
  fprintf(f, ",\"load\":[%.2f,%.2f,%.2f],\"uptime_s\":%.0f,\"mem_kb\":%ld,\"mem_avail_kb\":%ld",
          l1, l5, l15, up, mem_total, mem_avail);
  uint64_t lines = 0;
  const int hear = lg_listeners(&lines);
  fprintf(f, ",\"log\":{\"run\":\"%08x\",\"lines\":%llu,\"listeners\":%d}", lg.run, (unsigned long long)lines, hear);
  fprintf(f, ",\"orphan_s\":%d,\"inst\":[", orphan_s);
  for (int k = 0; k < ninst; k++) {
    Inst *in = &inst[k];
    char a[32] = "", p[160];
    pthread_mutex_lock(&in->lock);
    if (in->active) { inet_ntop(AF_INET, &in->client.sin_addr, a, sizeof(a)); }
    fprintf(f, "%s{\"iface\":", k ? "," : "");
    json_str(f, in->name);
    fprintf(f, ",\"ddc\":\"%d-%d\",\"streaming\":%s,\"client\":", k * 8, k * 8 + 7,
            in->active ? "true" : "false");
    json_str(f, a);
    fprintf(f, ",\"client_port\":%u,\"since\":%ld,\"rate\":%.0f,\"receivers\":%d,\"sel\":%u,"
               "\"packets\":%llu,\"overflows\":%llu,\"orphan_stops\":%llu,\"fifo_reset_ns\":%lld,"
               "\"marked\":%s,\"paired\":%s,\"epoch\":%u,\"pair_resets\":%llu,\"freq\":[",
            in->active ? ntohs(in->client.sin_port) : 0, in->active ? (long)in->since : 0L,
            rate_hz(in), in->receivers, *in->sel, (unsigned long long)in->packets,
            (unsigned long long)in->overflows, (unsigned long long)in->orphan_stops,
            (long long)in->fifo_reset_ns, in->active && in->marked ? "true" : "false",
            in->active && in->paired ? "true" : "false", in->epoch,
            (unsigned long long)in->pair_resets);
    for (int i = 0; i < NRX; i++) { fprintf(f, "%s%u", i ? "," : "", in->freq_hz[i]); }
    fprintf(f, "]");
    pthread_mutex_unlock(&in->lock);
    if (in->ifname[0]) {
      snprintf(p, sizeof(p), "/sys/class/net/%s/statistics/tx_bytes", in->ifname);
      const double txb = read_num(p, 0);
      snprintf(p, sizeof(p), "/sys/class/net/%s/statistics/tx_packets", in->ifname);
      const double txp = read_num(p, 0);
      /* a macvlan's link speed is its parent's (eth0) */
      snprintf(p, sizeof(p), "/sys/class/net/%.15s/speed", k ? "eth0" : in->ifname);
      fprintf(f, ",\"tx_bytes\":%.0f,\"tx_packets\":%.0f,\"link_mbps\":%.0f", txb, txp, read_num(p, -1));
    }
    fprintf(f, "}");
  }
  fprintf(f, "]}\n");
}

/* ---- ctl: a unix socket, one command a connection -------------------------------- */

static void ctl_handle(int c) {
  char line[256];
  ssize_t n = read(c, line, sizeof(line) - 1);
  if (n <= 0) { return; }
  line[n] = 0;
  line[strcspn(line, "\r\n")] = 0;
  FILE *f = fdopen(dup(c), "w");
  if (!f) { return; }
  char which;
  unsigned mask;
  char ip[16], token[33];
  unsigned port, run, secs;
  unsigned long long seq;
  struct sockaddr_in to = { .sin_family = AF_INET };
  if (sscanf(line, "log %15s %u %32s %x %llu", ip, &port, token, &run, &seq) == 5 &&
      inet_pton(AF_INET, ip, &to.sin_addr) == 1 && port > 0 && port < 65536 && strlen(token) == 32 &&
      strspn(token, "0123456789abcdef") == 32) {
    to.sin_port = htons((uint16_t)port);
    lg_subscribe(&to, token, run, seq);
    fprintf(f, "ok\n");
  } else if (strcmp(line, "status") == 0) {
    status_json(f);
  } else if (strcmp(line, "version") == 0) {
    fprintf(f, "ionospotter-rp %d.%d\n", AGENT_MAJOR, AGENT_MINOR);
  } else if (monitor && strncmp(line, "sel ", 4) == 0) {
    fprintf(f, "error: watching only (%s)\n", monitor_why);
  } else if (sscanf(line, "sel %c %i", &which, &mask) == 2 && (which == 'a' || which == 'b') &&
             mask <= 0xff && (which == 'a' || ninst > 1)) {
    Inst *in = &inst[which == 'b'];
    *in->sel = (uint8_t)mask;          /* the manager's word: live, and the base */
    in->base_sel = (uint8_t)mask;
    sk_program();
    logf_("%s: inputs 0x%02x (bit = receiver on IN2)", in->name, mask);
    fprintf(f, "ok\n");
  } else if ((hw.sim || sk.sim) && sscanf(line, "sim-overflow %c", &which) == 1 &&
             (which == 'a' || (which == 'b' && ninst > 1))) {
    hw.force_overflow[which == 'b'] = 1;   /* --sim: as if its FIFO ran over */
    fprintf(f, "ok\n");
  } else if (skrf && sscanf(line, "pin %u", &secs) == 1 && secs <= 1) {
    pin.want = (int)secs;
    for (int i = 0; i < PIN_N; i++) { pin_apply(i); }
    lag.cur_ms = lag.prev_ms = 0;            /* the lag from here on is this setting's */
    logf_("the reader and the sender %s", !pin.want || pin.away ? "on any CPU"
          : pin.ok[PIN_READER] == 1 && pin.ok[PIN_SENDER] == 1 ? "on CPU 1 and CPU 0" : "could not be given their CPUs");
    fprintf(f, "ok\n");
  } else if (sk.sim && sscanf(line, "sim-lag %u", &secs) == 1 && secs <= 5000) {
    sim_lag_ms = (int)secs;                  /* --sim-skrf: the reader stands once, ms */
    fprintf(f, "ok\n");
  } else if ((hw.sim || sk.sim) && sscanf(line, "sim-stand %u", &secs) == 1 && secs <= 60) {
    sim_stand_ns = mono_ns() + (int64_t)secs * 1000000000LL;   /* --sim: the server's loops stand */
    fprintf(f, "ok\n");
  } else {
    fprintf(f, "error: unknown command (status | version | sel a|b MASK | pin 0|1 | log IP PORT TOKEN RUN SEQ)\n");
  }
  fclose(f);
}

static void *ctl_thread(void *arg) {
  (void)arg;
  pthread_setname_np(pthread_self(), "ctl");
  int s = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un a = { .sun_family = AF_UNIX };
  snprintf(a.sun_path, sizeof(a.sun_path), "%s", ctl_path);
  unlink(ctl_path);
  if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(s, 4) < 0) {
    perror(ctl_path);
    return NULL;
  }
  chmod(ctl_path, 0600);                     /* root (over SSH) only */
  for (;;) {
    int c = accept(s, NULL, NULL);
    if (c < 0) { continue; }
    ctl_handle(c);
    close(c);
  }
  return NULL;
}

static int ctl_client(const char *path, int argc, char **argv) {
  char line[256] = "";
  for (int i = 0; i < argc; i++) {
    strncat(line, argv[i], sizeof(line) - strlen(line) - 2);
    if (i + 1 < argc) { strncat(line, " ", sizeof(line) - strlen(line) - 1); }
  }
  strncat(line, "\n", sizeof(line) - strlen(line) - 1);
  int s = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un a = { .sun_family = AF_UNIX };
  snprintf(a.sun_path, sizeof(a.sun_path), "%s", path);
  if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
    fprintf(stderr, "ionospotter-rp: %s: %s (is the agent running?)\n", path, strerror(errno));
    return 1;
  }
  if (write(s, line, strlen(line)) < 0) { return 1; }
  shutdown(s, SHUT_WR);
  char buf[4096];
  ssize_t n;
  int bad = 0;
  while ((n = read(s, buf, sizeof(buf))) > 0) {
    if (fwrite(buf, 1, (size_t)n, stdout) != (size_t)n) { return 1; }
    if (strncmp(buf, "error", 5) == 0) { bad = 1; }
  }
  close(s);
  return bad;
}

/* ---- main ------------------------------------------------------------------------ */

/* "eth0" (an interface, port 1024) or "127.0.0.2:5000" (an address, --sim). */
static void parse_bind(Inst *in, const char *spec) {
  snprintf(in->name, sizeof(in->name), "%s", spec);
  in->bind_addr.sin_family = AF_INET;
  in->bind_addr.sin_port = htons(1024);
  in->bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
  char host[64];
  snprintf(host, sizeof(host), "%s", spec);
  char *colon = strchr(host, ':');
  if (colon) {
    *colon = 0;
    in->bind_addr.sin_port = htons((uint16_t)atoi(colon + 1));
  }
  if (inet_pton(AF_INET, host, &in->bind_addr.sin_addr) != 1) {
    in->bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    snprintf(in->ifname, sizeof(in->ifname), "%.15s", host);
  }
}

static void usage(void) {
  fprintf(stderr,
          "ionospotter-rp serve [--sim | --sim-skrf | --sim-skrf-fast] [--fpga auto|stock|skrf|none] [--bind A[,B]] [--sel A,B]\n"
          "                 [--board KEY] [--sim-board KEY] [--sim-bit-board KEY]\n"
          "                 [--ctl PATH] [--orphan-s N] [--read 0|2] [--gso 0|1]\n"
          "                 [--watchdog SECS [--watchdog-after S] [--watchdog-dev PATH] [--watchdog-nowayout PATH]\n"
          "                  [--watchdog-regs PATH]] [--kmsg PATH [--kmsg-window MS]]\n"
          "                 [--pin 0|1] [--notes PATH] [--eeprom PATH]\n"
          "   --watchdog: the hardware watchdog (/dev/watchdog), fed while the server runs, armed after\n"
          "     --watchdog-after s (120) and only where the kernel lets a clean stop disarm it; on the Zynq's\n"
          "     SWDT it is made to reset the board (RSTEN); --watchdog-regs: a file in place of its registers\n"
          "   --fpga: the bitstream start.sh loaded (auto: SKRF in its status word = IonoSpotter's);\n"
          "     none: watch only (status, the watchdog) — a 125-MHz board's own receiver keeps streaming\n"
          "   --board: 122-16 | 125-14 | 125-14-z20 | trx-duo, in place of what the board says (Zynq id, hw_rev)\n"
          "   --sim-board, --sim-bit-board: the simulated board, and whose bitstream it runs (default: its own)\n"
          "   --read 0: one 64-bit load a sample (default 2: NEON, 4 a load); --gso 0: no UDP GSO\n"
          "   A, B: an interface (eth0, mvl0 — port 1024) or addr:port (--sim)\n"
          "   --sel: each instance's input mask (bit r set = receiver r on IN2)\n"
          "   --kmsg: the kernel's messages (/dev/kmsg; the simulations read none without it)\n"
          "   --pin: the ring's reader on CPU 1, the sender on CPU 0 (default 1; a simulation 0)\n"
          "   --notes: what start.sh found (default /tmp/ionospotter-rp.start); --eeprom: a file in its place\n"
          "ionospotter-rp ctl [--ctl PATH] status | version | sel a|b MASK | pin 0|1 | log IP PORT TOKEN RUN SEQ\n"
          "   log: the agent's log and the kernel's to IP:PORT (UDP, text), the lines after SEQ of RUN first\n");
  exit(2);
}

int main(int argc, char **argv) {
  if (argc < 2) { usage(); }
  if (strcmp(argv[1], "ctl") == 0) {
    int i = 2;
    if (i + 1 < argc && strcmp(argv[i], "--ctl") == 0) {
      ctl_path = argv[i + 1];
      i += 2;
    }
    if (i >= argc) { usage(); }
    return ctl_client(ctl_path, argc - i, argv + i);
  }
  if (strcmp(argv[1], "serve") != 0) { usage(); }
  const char *binds = "eth0,mvl0";
  unsigned sel[2] = { 0, 0 };
  int kmsg = 0, notes = 0;                          /* --kmsg, --notes given */
  for (int i = 2; i < argc; i++) {
    if (strcmp(argv[i], "--sim") == 0) { hw.sim = 1; }
    else if (strcmp(argv[i], "--sim-skrf") == 0) { fpga_opt = 3; }
    else if (strcmp(argv[i], "--sim-skrf-fast") == 0) { fpga_opt = 4; }
    else if (strcmp(argv[i], "--fpga") == 0 && i + 1 < argc) {
      const char *v = argv[++i];
      fpga_opt = !strcmp(v, "stock") ? 1 : !strcmp(v, "skrf") ? 2 : !strcmp(v, "auto") ? 0 : !strcmp(v, "none") ? 5 : -1;
      if (fpga_opt < 0) { usage(); }
    }
    else if (strcmp(argv[i], "--bind") == 0 && i + 1 < argc) { binds = argv[++i]; }
    else if (strcmp(argv[i], "--board") == 0 && i + 1 < argc) {
      brd.opt = argv[++i];
      if (!sk_board_by_key(brd.opt)) { usage(); }
    } else if (strcmp(argv[i], "--sim-board") == 0 && i + 1 < argc) {
      brd.sim = argv[++i];
      if (!sk_board_by_key(brd.sim)) { usage(); }
    } else if (strcmp(argv[i], "--sim-bit-board") == 0 && i + 1 < argc) {
      brd.sim_bit = argv[++i];
      if (!sk_board_by_key(brd.sim_bit)) { usage(); }
    }
    else if (strcmp(argv[i], "--read") == 0 && i + 1 < argc) { read_mode = atoi(argv[++i]) == 2 ? 2 : 0; }
    else if (strcmp(argv[i], "--gso") == 0 && i + 1 < argc) { use_gso = atoi(argv[++i]) != 0; }
    else if (strcmp(argv[i], "--sel") == 0 && i + 1 < argc) {
      if (sscanf(argv[++i], "%i,%i", &sel[0], &sel[1]) < 1) { usage(); }
    } else if (strcmp(argv[i], "--ctl") == 0 && i + 1 < argc) { ctl_path = argv[++i]; }
    else if (strcmp(argv[i], "--orphan-s") == 0 && i + 1 < argc) { orphan_s = atoi(argv[++i]); }
    else if (strcmp(argv[i], "--watchdog") == 0 && i + 1 < argc) { wd.secs = atoi(argv[++i]); }
    else if (strcmp(argv[i], "--watchdog-after") == 0 && i + 1 < argc) { wd.after = atoi(argv[++i]); }
    else if (strcmp(argv[i], "--watchdog-dev") == 0 && i + 1 < argc) { wd.dev = argv[++i]; }
    else if (strcmp(argv[i], "--watchdog-nowayout") == 0 && i + 1 < argc) { wd.nowayout = argv[++i]; }
    else if (strcmp(argv[i], "--watchdog-regs") == 0 && i + 1 < argc) { wd.regs = argv[++i]; }
    else if (strcmp(argv[i], "--kmsg") == 0 && i + 1 < argc) { kmsg_path = argv[++i]; kmsg = 1; }
    else if (strcmp(argv[i], "--kmsg-window") == 0 && i + 1 < argc) { kmsg_window_ms = atoi(argv[++i]); }
    else if (strcmp(argv[i], "--pin") == 0 && i + 1 < argc) { pin.want = atoi(argv[++i]) != 0; }
    else if (strcmp(argv[i], "--notes") == 0 && i + 1 < argc) { notes_path = argv[++i]; notes = 1; }
    else if (strcmp(argv[i], "--eeprom") == 0 && i + 1 < argc) { ee_path = argv[++i]; }
    else { usage(); }
  }
  int rfd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (rfd < 0 || read(rfd, &lg.run, sizeof(lg.run)) != sizeof(lg.run) || !lg.run) {
    lg.run = (uint32_t)mono_ns() | 1u;
  }
  if (rfd >= 0) { close(rfd); }
  signal(SIGPIPE, SIG_IGN);
  signal(SIGTERM, wd_signal);
  signal(SIGINT, wd_signal);
  char spec[128];
  snprintf(spec, sizeof(spec), "%s", binds);
  char *second = strchr(spec, ',');
  if (second) { *second++ = 0; }
  ninst = second ? 2 : 1;
  for (int k = 0; k < 2; k++) {
    inst[k].k = k;
    pthread_mutex_init(&inst[k].lock, NULL);
    inst[k].receivers = 1;
  }
  parse_bind(&inst[0], spec);
  if (second) { parse_bind(&inst[1], second); }
  const int sim = hw.sim || fpga_opt == 3 || fpga_opt == 4;
  if (pin.want < 0) { pin.want = !sim; }
  if (notes || !sim) { notes_read(); }
  if (!sim || strncmp(ee_path, "/sys/", 5) != 0) { ee_check(); }
  board_find();
  hw_map();
  if (fpga_opt >= 2 && fpga_opt <= 4 && sk_init(fpga_opt >= 3, fpga_opt == 4) < 0) { monitor = 1; }
  if (skrf && ninst > 1 && sk.nslots < 16) {
    /* P1 instance k serves slots 8k … 8k+7: an 8-slot bitstream (the
     * Zynq-7010's) has instance A only — B's IP stays free, SKRS serves all */
    logf_("%d slots: Protocol 1 on %s only", sk.nslots, inst[0].name);
    ninst = 1;
  }
  if (monitor) { ninst = 0; }
  for (int k = 0; k < 2; k++) {                     /* Pavel's defaults */
    for (int i = 0; i < NRX; i++) {
      *inst[k].freq[i] = phase_word(600000);
      inst[k].freq_hz[i] = 600000;
    }
    *inst[k].rate = 1280;
    *inst[k].sel = (uint8_t)sel[k];
    inst[k].base_sel = (uint8_t)sel[k];
  }
  sk_program();
  for (int k = 0; k < ninst; k++) {
    inst[k].sock = open_socket(&inst[k]);
    if (inst[k].sock < 0) { return 1; }
  }
  if (skrf) { skrs_init(&inst[0]); }
  pthread_t t;
  if (pthread_create(&t, NULL, lg_send_thread, NULL) == 0) { pthread_detach(t); }
  if ((kmsg || !(hw.sim || sk.sim)) && pthread_create(&t, NULL, kmsg_thread, NULL) == 0) { pthread_detach(t); }
  if (pthread_create(&t, NULL, stand_thread, NULL) == 0) { pthread_detach(t); }
  if (pthread_create(&t, NULL, ctl_thread, NULL) == 0) { pthread_detach(t); }
  if (wd.secs > 0 && pthread_create(&t, NULL, wd_thread, NULL) == 0) { pthread_detach(t); }
  if (monitor) {
    logf_("%d.%d on a %s (%s): %s", AGENT_MAJOR, AGENT_MINOR, sk_board(brd.id)->name,
          brd.why ? brd.why : "?", monitor_why[0] ? monitor_why : "watching only (--fpga none)");
    for (;;) {                                     /* the watchdog's sign of life */
      sleep(1);
      __atomic_add_fetch(&wd.beat, 1, __ATOMIC_RELAXED);
    }
  }
  for (int k = 1; k < ninst; k++) {
    if (pthread_create(&t, NULL, server_thread, &inst[k]) == 0) { pthread_detach(t); }
  }
  logf_("%d.%d on a %s (%s), serving %s%s%s (%s), orphan stop after %d s", AGENT_MAJOR, AGENT_MINOR,
        sk_board(brd.id)->name, brd.why ? brd.why : "?",
        inst[0].name, ninst > 1 ? ", " : "", ninst > 1 ? inst[1].name : "",
        skrf ? (sk.sim ? "IonoSpotter's bitstream, simulated" : "IonoSpotter's bitstream (SKRF)")
             : hw.sim ? "simulated FIFOs" : "/dev/mem, the stock bitstream", orphan_s);
  server_thread(&inst[0]);
  return 0;
}
