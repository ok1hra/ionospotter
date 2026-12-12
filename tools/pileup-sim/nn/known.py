#!/usr/bin/env python3
"""known.py — the air's own dictionary: the calls RBN spotted on CW in the days
before (what IonoSpotter would keep from RBN's telnet feed, path (b) — Dan,
2026-12-12), and the features a candidate takes from it.

  known.py build OUT.pkl ZIP…   RBN's daily archives (data.reversebeacon.net/
                                 rbn_history/YYYYMMDD.zip) → {call: {day: spots}}
                                 (spotters OK1HRA* left out: Dan's own)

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
        raw = pickle.load(open(path, 'rb'))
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
    if len(sys.argv) > 2 and sys.argv[1] == 'build':
        build(sys.argv[2], sys.argv[3:])
    else:
        sys.exit(__doc__)
