#!/usr/bin/env python3
"""own.py — IonoSpotter's own dictionary: the calls this station spotted itself
in the UTC days before, and what a candidate takes from it (2026-12-15, Dan:
"udělej slovník z vlastních spotů a přeuč model" — offline, no RBN at run time).

What tells a real call from a bust in one's own spots (docs/EXTRACTOR.md,
"IonoSpotter's own spots as the dictionary?"): a bust repeats on its band (the
same station misread again), seldom on another, and never in a digital mode
(CRC'd). So a call's record is, a UTC day, the bands it was spotted on in CW
(a bit mask) and whether a digital mode (FT8/FT4/JS8/WSPR/JTTY/OHF) had it.

  own.py build OUT.pkl [--telnet LOG…] [--db SPOTS.db…] [--tsv spots.tsv…]
        IonoSpotter's telnet feed as captured (skimmer-compare's local-*.log:
        "<ISO>\\tDX de …: kHz CALL MODE …"), its spot database, its spots.tsv
        → {call: {yyyymmdd: [cwmask, dig]}}
  own.py export PKL DIR       → DIR/YYYYMMDD.tsv, the product's day files
                                ("CALL<TAB>cwmask<TAB>dig")
  own.py feats PKL|DIR DAYS CANDS.tsv  → "cand t f1 … f9" (%.9g of float32)

Own(path, days=30).feats(cand, t) → FEATS, from the `days` UTC days before t's
day (never its own day: the label's echo):
  ob    the CW bands the candidate was spotted on,
  od    the days it was spotted on (any mode),
  og    the days a digital mode had it,
  e1b, e1g   the best other call one edit away: its ob, its og,
  e2b, e2g   … two edits away (both ≥ 5 characters),
  eeb, eeg   … one or two characters longer or shorter at the edges.
The neighbours as known.py finds them."""
import calendar
import datetime
import os
import pickle
import re
import sys
import time
from collections import defaultdict

from known import dels, lev

FEATS = ['ob', 'od', 'og', 'e1b', 'e1g', 'e2b', 'e2g', 'eeb', 'eeg']
BANDS = [('160m', 1800, 2000), ('80m', 3500, 4000), ('60m', 5250, 5450), ('40m', 7000, 7300),
         ('30m', 10100, 10150), ('20m', 14000, 14350), ('17m', 18068, 18168), ('15m', 21000, 21450),
         ('12m', 24890, 24990), ('10m', 28000, 29700), ('6m', 50000, 54000)]
DIG = {'FT8', 'FT4', 'JS8', 'WSPR', 'JTTY', 'OHF'}
CALL = re.compile(r'^[A-Z0-9/]{3,15}$')


def band_bit(khz):
    for i, (_, lo, hi) in enumerate(BANDS):
        if lo <= khz <= hi:
            return 1 << i
    return 0


def popcount(x):
    return bin(x).count('1')


class Rec:
    def __init__(self):
        self.d = defaultdict(lambda: defaultdict(lambda: [0, 0]))

    def add(self, t, khz, call, mode):
        call = call.upper()
        if not CALL.match(call) or not any(ch.isdigit() for ch in call):
            return
        day = int(time.strftime('%Y%m%d', time.gmtime(t)))
        r = self.d[call][day]
        if mode == 'CW':
            r[0] |= band_bit(khz)
        elif mode in DIG:
            r[1] = 1


TEL = re.compile(r'^(\S+)\tDX de \S+:\s+([\d.]+)\s+(\S+)\s+(\S+)\s')


def build(out, telnet=(), dbs=(), tsvs=()):
    R = Rec()
    for p in telnet:
        n = 0
        for line in open(p, errors='replace'):
            m = TEL.match(line)
            if not m:
                continue
            ts = m.group(1)
            t = calendar.timegm(time.strptime(ts, '%Y-%m-%dT%H:%M:%SZ')) if 'T' in ts else int(ts) / 1000.0
            R.add(t, float(m.group(2)), m.group(3), m.group(4))
            n += 1
        print(os.path.basename(p), n, flush=True)
    for p in dbs:
        import sqlite3
        c = sqlite3.connect('file:%s?immutable=1' % p, uri=True)
        name = {i: n for i, k, n in c.execute('select id, kind, name from dict')}
        call = dict(c.execute('select id, call from calls'))
        n = 0
        for t, ci, f, mi in c.execute('select t, call_id, freq, mode_id from spots'):
            R.add(t, f / 1000.0, call[ci], name.get(mi, '?'))
            n += 1
        print(os.path.basename(p), n, flush=True)
    for p in tsvs:
        for line in open(p, errors='replace'):
            if line.startswith('#'):
                continue
            f = line.rstrip('\n').split('\t')
            if len(f) >= 4:
                R.add(float(f[0]), float(f[1]) / 1000.0, f[2], f[3])
    raw = {c: {d: tuple(v) for d, v in dd.items()} for c, dd in R.d.items()}
    pickle.dump(raw, open(out, 'wb'))
    print('%d calls, days %d … %d' % (len(raw), min(d for v in raw.values() for d in v),
                                      max(d for v in raw.values() for d in v)))


def load_dir(d):
    raw = defaultdict(dict)
    for name in sorted(os.listdir(d)):
        if len(name) != 12 or not name.endswith('.tsv') or not name[:8].isdigit():
            continue
        day = int(name[:8])
        for line in open(os.path.join(d, name)):
            if line.startswith('#'):
                continue
            f = line.rstrip('\n').split('\t')
            if len(f) == 3:
                raw[f[0]][day] = (int(f[1]), int(f[2]))
    return dict(raw)


def export(pkl, out):
    raw = pickle.load(open(pkl, 'rb'))
    byday = defaultdict(dict)
    for c, v in raw.items():
        for d, r in v.items():
            byday[d][c] = r
    os.makedirs(out, exist_ok=True)
    for d, cs in sorted(byday.items()):
        with open(os.path.join(out, '%08d.tsv' % d), 'w') as o:
            for c in sorted(cs, key=lambda x: x.encode()):
                o.write('%s\t%d\t%d\n' % (c, cs[c][0], cs[c][1]))


def ordinal(d):
    return datetime.date(d // 10000, d // 100 % 100, d % 100).toordinal()


class Own:
    def __init__(self, path, days=30):
        self.days = days
        raw = load_dir(path) if os.path.isdir(path) else pickle.load(open(path, 'rb'))
        self.rec = {c: {ordinal(d): r for d, r in v.items()} for c, v in raw.items()}
        self.alldays = sorted({d for v in self.rec.values() for d in v})
        self.del1 = defaultdict(set)
        self.del2 = defaultdict(set)
        self.edge = defaultdict(set)
        for c in self.rec:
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
        self.smemo = {}

    def history(self, day):
        """the days before `day` (ordinal) within the window that hold any spot"""
        return sum(1 for d in self.alldays if day - self.days <= d < day)

    def stat(self, c, day):
        k = (c, day)
        if k in self.smemo:
            return self.smemo[k]
        mask, nd, ng = 0, 0, 0
        for d, (m, g) in self.rec.get(c, {}).items():
            if day - self.days <= d < day:
                mask |= m
                nd += 1
                ng += g
        r = (popcount(mask), nd, ng)
        self.smemo[k] = r
        return r

    def near(self, cand):
        e1, e2 = set(), set()
        d1 = dels(cand)
        e1 |= self.del1.get(cand, set())
        for d in d1:
            if d in self.rec:
                e1.add(d)
            e1 |= self.del1.get(d, set())
        if len(cand) >= 5:
            for d in d1:
                e2 |= self.del2.get(d, set())
                e2 |= self.del1.get(d, set())
                for e in dels(d):
                    if e in self.rec:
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
                    if s in self.rec:
                        ed.add(s)
        ed.discard(cand)
        return e1, e2, ed

    def feats(self, cand, t):
        day = int(t // 86400) + 719163
        k = (cand, day)
        if k in self.memo:
            return self.memo[k]
        ob, od, og = self.stat(cand, day)
        out = [ob, od, og]
        for cs in self.near(cand):
            st = [self.stat(c, day) for c in cs]
            out += [max((s[0] for s in st), default=0), max((s[2] for s in st), default=0)]
        r = tuple(float(x) for x in out)
        self.memo[k] = r
        return r


if __name__ == '__main__':
    av = sys.argv[1:]
    if len(av) > 1 and av[0] == 'build':
        kw = {'telnet': [], 'dbs': [], 'tsvs': []}
        cur = None
        for x in av[2:]:
            if x in ('--telnet', '--db', '--tsv'):
                cur = {'--telnet': 'telnet', '--db': 'dbs', '--tsv': 'tsvs'}[x]
            else:
                kw[cur].append(x)
        build(av[1], **kw)
    elif len(av) == 3 and av[0] == 'export':
        export(av[1], av[2])
    elif len(av) == 4 and av[0] == 'feats':
        import numpy as np
        K = Own(av[1], int(av[2]))
        for line in open(av[3]):
            c, t = line.split()
            f = np.array(K.feats(c, float(t)), dtype=np.float32)
            print('%s\t%s\t%s' % (c, t, '\t'.join('%.9g' % v for v in f)))
    else:
        sys.exit(__doc__)
