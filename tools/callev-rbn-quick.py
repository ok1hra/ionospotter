#!/usr/bin/env python3
"""callev-rbn-quick.py RBN.zip BAND SPOTS.jsonl… [--skip OK1HRA] — the extractor's spots on a
real band-hour against RBN, quickly: a direction check for a variant against
another on the same word dump (sim → real transfer, tools/pileup-sim), not the
benches' arbiter (skimmer-compare, docs/EXTRACTOR.md).

A spot (call once) is:
  rbn    RBN spotted that call on BAND within 1 kHz and 30 min
  day    RBN spotted it that UTC day, elsewhere (a QSY, S&P, another band)
  bust   neither, and RBN has a call within 2 edits on BAND within 0.5 kHz, 10 min
  other  none of these (unknown to RBN that day)

RBN spotters starting with --skip (default OK1HRA, this station's own node — CW Skimmer
Server on the same antennas in the archives of 2026-10…12, IonoSpotter itself since
2026-12-19: a spot of ours must never confirm itself; '' = none) are left out.
"""
import bisect
import csv
import io
import json
import sys
import zipfile
from datetime import datetime, timezone


def lev(a, b):
    if abs(len(a) - len(b)) > 2:
        return 9
    d = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        p, d[0] = d[0], i
        for j, cb in enumerate(b, 1):
            p, d[j] = d[j], min(d[j] + 1, d[j - 1] + 1, p + (ca != cb))
    return d[-1]


def main():
    args = sys.argv[1:]
    skip = 'OK1HRA'
    if '--skip' in args:
        i = args.index('--skip')
        skip = args[i + 1]
        del args[i:i + 2]
    skip = skip.upper()
    zp, band = args[0], args[1]
    day, on = set(), []
    with zipfile.ZipFile(zp) as z:
        with z.open(z.namelist()[0]) as f:
            for r in csv.DictReader(io.TextIOWrapper(f, 'utf-8', errors='replace')):
                if not r.get('dx') or not r.get('date'):
                    continue
                if skip and r.get('callsign', '').upper().startswith(skip):
                    continue                     # our own node's spot
                c = r['dx'].upper()
                day.add(c)
                if r['band'] == band and r.get('tx_mode', 'CW') == 'CW':
                    t = datetime.strptime(r['date'], '%Y-%m-%d %H:%M:%S').replace(tzinfo=timezone.utc).timestamp()
                    on.append((t, float(r['freq']), c))
    on.sort()
    ts = [x[0] for x in on]

    def near(t, dt):
        return on[bisect.bisect_left(ts, t - dt):bisect.bisect_right(ts, t + dt)]

    print('%-28s %5s %5s %5s %5s %5s' % ('spots', 'calls', 'rbn', 'day', 'bust', 'other'))
    for sp in args[2:]:
        seen = {}
        for l in open(sp):
            if not l.startswith('{'):
                continue
            s = json.loads(l)
            if s.get('ev') != 'spot' or s.get('caller') or s['call'] in seen:
                continue
            khz = s['hz'] / 1000.0
            w = near(s['w'], 1800)
            if any(c == s['call'] and abs(f - khz) <= 1.0 for _, f, c in w):
                v = 'rbn'
            elif s['call'] in day:
                v = 'day'
            elif any(lev(c, s['call']) <= 2 and abs(f - khz) <= 0.5 for _, f, c in near(s['w'], 600)):
                v = 'bust'
            else:
                v = 'other'
            seen[s['call']] = v
        n = {k: sum(1 for v in seen.values() if v == k) for k in ('rbn', 'day', 'bust', 'other')}
        print('%-28s %5d %5d %5d %5d %5d' % (sp.split('/')[-1][:28], len(seen), n['rbn'], n['day'], n['bust'], n['other']))


if __name__ == '__main__':
    main()
