#!/usr/bin/env python3
"""known.py — the air's own dictionary: the calls RBN spotted on CW in the days
before (what IonoSpotter would keep from RBN's telnet feed, path (b) — Dan,
2026-12-12), and the features a candidate takes from it.

  known.py build OUT.pkl ZIP…   RBN's daily archives (data.reversebeacon.net/
                                 rbn_history/YYYYMMDD.zip) → {call: {day: spots}}
                                 (spotters OK1HRA* left out: Dan's own)
  known.py export PKL DIR [FROM TO] [--calls FILE]
                                 → DIR/YYYYMMDD.tsv, IonoSpotter's day files
                                 (src/engine/known_calls.h: "# seconds 86400",
                                 CALL<TAB>N); FILE = only these calls
  known.py feats PKL|DIR DAYS CANDS.tsv
                                 CANDS "cand<TAB>t" → "cand t kn ke1 ke2 kedge"
                                 (%.9g of float32: the gate known-calls)

Known(pkl, days=30).feats(cand, t) → (kn, ke1, ke2, kedge): log1p of RBN spots
in the `days` UTC days before t's day (never t's own day: no echo of the label)
of the candidate itself, the best other call one edit away, two edits away
(both ≥ 5 characters), and the best call one or two characters longer or shorter
at the edges (EA1E ↔ EA1EYL, N3TWX ↔ IN3TWX, ON5SECQ ↔ ON5SE)."""
import csv
import io
import math
import os
import pickle
import sys
import zipfile
from collections import defaultdict

FEATS = ['kn', 'ke1', 'ke2', 'kedge']


def build(out, zips, skip='OK1HRA'):
    calls = defaultdict(lambda: defaultdict(int))
    for z in sorted(zips):
        with zipfile.ZipFile(z) as zf:
            for name in zf.namelist():
                with zf.open(name) as raw:
                    rd = csv.reader(io.TextIOWrapper(raw, errors='replace'))
                    head = next(rd)
                    ix = {h: i for i, h in enumerate(head)}
                    n = 0
                    for r in rd:
                        if len(r) < len(head) or r[ix['tx_mode']] != 'CW' or r[0].startswith(skip):
                            continue
                        day = int(r[ix['date']][:10].replace('-', ''))
                        calls[r[ix['dx']].upper()][day] += 1
                        n += 1
        print(os.path.basename(z), n, len(calls), flush=True)
    pickle.dump({c: dict(d) for c, d in calls.items()}, open(out, 'wb'))


def load_dir(d):
    """IonoSpotter's day files → {call: {yyyymmdd: spots}}"""
    raw = defaultdict(dict)
    for name in sorted(os.listdir(d)):
        if len(name) != 12 or not name.endswith('.tsv') or not name[:8].isdigit():
            continue
        day = int(name[:8])
        for line in open(os.path.join(d, name)):
            if line.startswith('#') or '\t' not in line:
                continue
            c, n = line.rstrip('\n').split('\t')
            if int(n) > 0:
                raw[c][day] = raw[c].get(day, 0) + int(n)
    return dict(raw)


def export(pkl, out, first=None, last=None, calls=None):
    raw = pickle.load(open(pkl, 'rb'))
    keep = None
    if calls:
        keep = {l.strip() for l in open(calls) if l.strip()}
    byday = defaultdict(dict)
    for c, v in raw.items():
        if keep is not None and c not in keep:
            continue
        for d, n in v.items():
            if (first is None or d >= first) and (last is None or d <= last):
                byday[d][c] = n
    os.makedirs(out, exist_ok=True)
    for d, cs in sorted(byday.items()):
        with open(os.path.join(out, '%08d.tsv' % d), 'w') as o:
            o.write('# seconds 86400\n')
            for c in sorted(cs, key=lambda x: x.encode()):
                o.write('%s\t%d\n' % (c, cs[c]))


def lev(a, b, cap=3):
    if abs(len(a) - len(b)) >= cap:
        return cap
    p = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        c = [i]
        for j, cb in enumerate(b, 1):
            c.append(min(p[j] + 1, c[j - 1] + 1, p[j - 1] + (ca != cb)))
        p = c
    return p[-1]


def dels(s):
    return {s[:i] + s[i + 1:] for i in range(len(s))}


class Known:
    def __init__(self, path, days=30):
        import datetime
        self.days = days
        raw = load_dir(path) if os.path.isdir(path) else pickle.load(open(path, 'rb'))
        alld = sorted({d for v in raw.values() for d in v})
        self.d0 = datetime.date(alld[0] // 10000, alld[0] // 100 % 100, alld[0] % 100).toordinal()
        self.cnt = {}
        for c, v in raw.items():
            self.cnt[c] = {datetime.date(d // 10000, d // 100 % 100, d % 100).toordinal(): n for d, n in v.items()}
        self.del1 = defaultdict(set)              # a call with one char deleted → calls
        self.del2 = defaultdict(set)              # two deleted (calls of ≥ 5)
        self.edge = defaultdict(set)              # a call trimmed 1–2 chars at its edges → calls
        for c in self.cnt:
            for d in dels(c):
                self.del1[d].add(c)
                if len(c) >= 5:
                    for e in dels(d):
                        self.del2[e].add(c)
            for a in range(3):
                for b in range(3 - a):
                    if 0 < a + b and len(c) - a - b >= 3:
                        self.edge[c[a:len(c) - b]].add(c)
        self.memo = {}

    def spots(self, c, day):
        v = self.cnt.get(c)
        if not v:
            return 0
        return sum(n for d, n in v.items() if day - self.days <= d < day)

    def feats(self, cand, t):
        day = int(t // 86400) + 719163              # unix day → ordinal
        k = (cand, day)
        if k in self.memo:
            return self.memo[k]
        e1, e2 = set(), set()
        d1 = dels(cand)
        e1 |= self.del1.get(cand, set())            # one inserted
        for d in d1:
            if d in self.cnt:
                e1.add(d)                           # one deleted
            e1 |= self.del1.get(d, set())           # one changed (or swapped)
        if len(cand) >= 5:
            for d in d1:
                e2 |= self.del2.get(d, set())
                e2 |= self.del1.get(d, set())
                for e in dels(d):
                    if e in self.cnt:
                        e2.add(e)
                    e2 |= self.del1.get(e, set())
                    e2 |= self.del2.get(e, set())
                e2 |= self.del2.get(d, set())
            e2 |= self.del2.get(cand, set())
            e2 = {c for c in e2 if len(c) >= 5 and lev(cand, c) == 2}
        e1 = {c for c in e1 if c != cand and lev(cand, c) == 1}
        ed = set(self.edge.get(cand, set()))
        for a in range(3):
            for b in range(3 - a):
                if 0 < a + b and len(cand) - a - b >= 3:
                    s = cand[a:len(cand) - b]
                    if s in self.cnt:
                        ed.add(s)
        best = lambda cs: math.log1p(max((self.spots(c, day) for c in cs), default=0))
        r = (math.log1p(self.spots(cand, day)), best(e1), best(e2), best(ed))
        self.memo[k] = r
        return r


if __name__ == '__main__':
    av = sys.argv[1:]
    if len(av) > 1 and av[0] == 'build':
        build(av[1], av[2:])
    elif len(av) >= 3 and av[0] == 'export':
        calls = None
        if '--calls' in av:
            i = av.index('--calls')
            calls = av[i + 1]
            av = av[:i] + av[i + 2:]
        export(av[1], av[2], *(int(x) for x in av[3:5]), calls=calls)
    elif len(av) == 4 and av[0] == 'feats':
        import numpy as np
        K = Known(av[1], int(av[2]))
        for line in open(av[3]):
            c, t = line.split()
            f = np.array(K.feats(c, float(t)), dtype=np.float32)
            print('%s\t%s\t%s' % (c, t, '\t'.join('%.9g' % v for v in f)))
    else:
        sys.exit(__doc__)
