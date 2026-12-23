/* test_ports.h — a C gate's ports, free and its own: the same as a shell
 * gate's gate_ports (tests/ports.sh, tests/gate_ports.py says why).
 *
 *   const guint16 b = skim_test_ports(3);   b … b+2, or 0 when none was found
 *
 * N consecutive ports nothing has bound (TCP or UDP, IPv4 or IPv6), below the
 * kernel's ephemeral range, each held by an abstract unix socket
 * "\0ionospotter-gate-port-P" until the process ends — the names a shell
 * gate's holder takes too, so a C gate and a shell gate in parallel never
 * pick the same port. Nothing on the disk. A gate that binds the port itself
 * still checks its bind: a program outside the gates may take it first.
 *
 * Header-only, as test_tmp.h.
 *
 * Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA. */
#pragma once

#include <glib.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int skim_test_port_hold(guint p) {
  const int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (s < 0) { return -1; }
  struct sockaddr_un a = { .sun_family = AF_UNIX };
  const int len = snprintf(a.sun_path + 1, sizeof(a.sun_path) - 1, "ionospotter-gate-port-%u", p);
  if (bind(s, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + len)) != 0) {
    close(s);
    return -1;
  }
  return s;
}

static gboolean skim_test_port_free(guint p) {
  const int fams[] = { AF_INET, AF_INET6 }, types[] = { SOCK_STREAM, SOCK_DGRAM };
  for (guint f = 0; f < 2; f++) {
    for (guint t = 0; t < 2; t++) {
      const int s = socket(fams[f], types[t] | SOCK_CLOEXEC, 0);
      if (s < 0) { continue; }                     /* no IPv6 here: nothing to clash with */
      int r;
      if (fams[f] == AF_INET) {
        struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((guint16)p) };
        r = bind(s, (struct sockaddr *)&a, sizeof(a));
      } else {
        const int one = 1;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one));
        struct sockaddr_in6 a = { .sin6_family = AF_INET6, .sin6_port = htons((guint16)p) };
        r = bind(s, (struct sockaddr *)&a, sizeof(a));
      }
      close(s);
      if (r != 0) { return FALSE; }
    }
  }
  return TRUE;
}

static guint16 skim_test_ports(guint n) {
  guint elo = 32768, ehi = 60999, lo = 20000, hi;
  FILE *f = fopen("/proc/sys/net/ipv4/ip_local_port_range", "r");
  if (f) {
    if (fscanf(f, "%u %u", &elo, &ehi) != 2) { elo = 32768; ehi = 60999; }
    fclose(f);
  }
  if (elo >= lo + n + 1000) { hi = elo - n; }
  else if (65535 - ehi >= n + 1000) { lo = ehi + 1; hi = 65536 - n; }
  else { hi = 30000; }
  int held[64];
  if (n < 1 || n > G_N_ELEMENTS(held)) { return 0; }
  for (int tries = 0; tries < 500; tries++) {
    const guint b = (guint)g_random_int_range((gint32)lo, (gint32)hi + 1);
    guint got = 0;
    gboolean ok = TRUE;
    for (; got < n; got++) {
      held[got] = skim_test_port_hold(b + got);
      if (held[got] < 0) { ok = FALSE; break; }
    }
    for (guint i = 0; ok && i < n; i++) { ok = skim_test_port_free(b + i); }
    if (ok) { return (guint16)b; }                 /* held until the process ends */
    for (guint i = 0; i < got; i++) { close(held[i]); }
  }
  return 0;
}
