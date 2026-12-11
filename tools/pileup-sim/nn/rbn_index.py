#!/usr/bin/env python3
"""rbn_index.py LOG OUT.pkl [DAYS…] — RBN CW spots (skimmer-compare's telnet
log) of the given UTC days (default the CQWW 2026 weekend ±1 day) → a
pickle {band: (t[], khz[], call[])} sorted by time, for weak labels of real
word dumps (real_labels.py). Spotters named --skip (default OK1HRA*, Dan's
own CW Skimmer = W) are left out, so a label never confirms our own side.
"""
import argparse
import calendar
import pickle
import re
import time

import numpy as np

BANDS = {'160m': (1800, 2000), '80m': (3500, 3800), '40m': (7000, 7300), '30m': (10100, 10150),
         '20m': (14000, 14350), '17m': (18068, 18168), '15m': (21000, 21450), '10m': (28000, 28300)}
# skimmer-compare's log (ISO time) or a [datalog] session's raw telnet (epoch ms)
RX = re.compile(r'^(\S+Z|\d{13})\tDX de (\S+?):\s+([\d.]+)\s+(\S+)\s+CW\s')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('log', help='a log, or several joined by commas')
    ap.add_argument('out')
    ap.add_argument('days', nargs='*', default=['2026-11-27', '2026-11-28', '2026-11-29', '2026-11-30'])
    ap.add_argument('--skip', default='OK1HRA')
    a = ap.parse_args()
    out = {b: [] for b in BANDS}
    pre = tuple(a.days)
    n = skipped = 0
    for log in a.log.split(','):
      with open(log, errors='replace') as f:
        for line in f:
            m = RX.match(line)
            if not m:
                continue
            ts = m.group(1)
            t = int(ts) / 1000.0 if ts.isdigit() else calendar.timegm(time.strptime(ts, '%Y-%m-%dT%H:%M:%SZ'))
            if not time.strftime('%Y-%m-%d', time.gmtime(t)).startswith(pre):
                continue
            if m.group(2).startswith(a.skip):
                skipped += 1
                continue
            khz = float(m.group(3))
            for b, (lo, hi) in BANDS.items():
                if lo <= khz <= hi:
                    out[b].append((t, khz, m.group(4).upper()))
                    n += 1
                    break
    res = {}
    for b, v in out.items():
        v.sort()
        res[b] = (np.array([x[0] for x in v], dtype=np.float64), np.array([x[1] for x in v]),
                  np.array([x[2] for x in v], dtype=object))
    pickle.dump(res, open(a.out, 'wb'))
    print('%d spots kept, %d skipped (%s*): %s' % (n, skipped, a.skip, {b: len(v[0]) for b, v in res.items()}))


if __name__ == '__main__':
    main()
