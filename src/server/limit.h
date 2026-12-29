/* limit.h — what one stranger may take of the Panorama (docs/SERVER.md
 * "Limits"): whose an address is, a bucket of tokens, and two looks at a
 * WebSocket's TCP socket libsoup does not offer.
 *
 * libsoup limits a frame, not a message of many (CVE-2025-32049; the total's
 * limit came after the versions of Debian 12 and 13), and queues without end
 * for a peer that does not read. Both are seen from the socket: the bytes read
 * from it with no whole message come of them, and whether it takes any more.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <gio/gio.h>
#include <linux/sockios.h>
#include <linux/tcp.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

/* Whose an address is: IPv4 as it stands (inside IPv6 too), IPv6 its /64 —
 * one connection at home has 2^64 of them. Anything else as it is. */
static inline char *skim_srv_group(const char *addr) {
  GInetAddress *a = addr ? g_inet_address_new_from_string(addr) : NULL;
  if (!a) { return g_strdup(addr ? addr : "?"); }
  char *out = NULL;
  if (g_inet_address_get_family(a) == G_SOCKET_FAMILY_IPV6) {
    static const guint8 V4[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
    guint8 b[16];
    memcpy(b, g_inet_address_to_bytes(a), 16);
    if (memcmp(b, V4, 12) == 0) {
      out = g_strdup_printf("%u.%u.%u.%u", b[12], b[13], b[14], b[15]);
    } else if (!g_inet_address_get_is_loopback(a)) {
      out = g_strdup_printf("%02x%02x:%02x%02x:%02x%02x:%02x%02x::/64", b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
    }
  }
  if (!out) { out = g_inet_address_to_string(a); }
  g_object_unref(a);
  return out;
}

/* max tokens, per_s back; at 0 = a new one, full. */
typedef struct { double left; gint64 at; } SkimSrvBucket;
static inline gboolean skim_srv_take(SkimSrvBucket *b, double per_s, double max) {
  const gint64 now = g_get_monotonic_time();
  b->left = b->at ? MIN(max, b->left + (now - b->at) / 1e6 * per_s) : max;
  b->at = now;
  if (b->left < 1) { return FALSE; }
  b->left -= 1;
  return TRUE;
}

/* The bytes this program has read from a TCP socket so far; -1 = not known. */
static inline gint64 skim_srv_sock_read(GSocket *s) {
  struct tcp_info ti;
  socklen_t n = sizeof(ti);
  int waiting = 0;
  const int fd = s ? g_socket_get_fd(s) : -1;
  memset(&ti, 0, sizeof(ti));
  if (fd < 0 || getsockopt(fd, IPPROTO_TCP, TCP_INFO, &ti, &n) != 0 ||
      n < offsetof(struct tcp_info, tcpi_bytes_received) + sizeof(ti.tcpi_bytes_received) ||
      ioctl(fd, SIOCINQ, &waiting) != 0) {
    return -1;
  }
  return (gint64)ti.tcpi_bytes_received - waiting;
}

/* A WebSocket's meter: looked at now and then. FALSE = over max bytes came
 * since the last whole message — one that never ends. */
typedef struct { gint64 base; gboolean got; } SkimSrvMeter;     /* got: set by each message */
static inline gboolean skim_srv_meter_ok(SkimSrvMeter *m, GSocket *s, gint64 max) {
  const gint64 n = skim_srv_sock_read(s);
  if (n < 0) { return TRUE; }
  if (m->got) {
    m->got = FALSE;
    m->base = n;
  }
  return n - m->base <= max;
}

/* Does it take more now? No = its peer does not read (what waits in the
 * kernel is full), and all that is sent would wait in this program. since:
 * monotonic µs of the first no, 0 while it takes. */
static inline gboolean skim_srv_sock_takes(GSocket *s, gint64 *since) {
  if (!s || g_socket_get_fd(s) < 0 || (g_socket_condition_check(s, G_IO_OUT) & G_IO_OUT)) {
    *since = 0;
    return TRUE;
  }
  if (!*since) { *since = g_get_monotonic_time(); }
  return FALSE;
}
