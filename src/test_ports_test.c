/* test_ports_test.c — for the gate-ports gate: N ports from test_ports.h,
 * the first printed, held until stdin ends.
 *
 *   ionospotter-test-ports-test N
 *
 * Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA. */
#include "test_ports.h"

#include <stdlib.h>

int main(int argc, char **argv) {
  const guint n = argc > 1 ? (guint)atoi(argv[1]) : 1;
  const guint16 b = skim_test_ports(n);
  if (!b) { return 1; }
  printf("%u\n", b);
  fflush(stdout);
  char c;
  while (read(0, &c, 1) > 0) { }
  return 0;
}
