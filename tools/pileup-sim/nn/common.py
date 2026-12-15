"""common.py — the learned extractor's bench (tools/pileup-sim/nn/): a scene's
truth, the rows of SKIM_CALLEV_HYP, their labels, and a judge that is
tools/callev-truth.py's verdict (same classes, units and recall) without its
word-dump pass, fast enough to sweep thresholds.

Labels of a row (t = wall s of the decision, hz = its voice's frequency,
cand = the call it would spot), callev-truth's classes:
  ok        a runner segment of cand within ±150 Hz, t in [t0 − 5, t1 + 120]
  held      cand sent near (±150 Hz, [t0 − 30, t1 + 600]) only as a caller/QSO side
  elsewhere cand sent by a real station, not there/then as a runner
  bust      no station sent cand
"""
import json
import math
import os
from collections import defaultdict

TOL_HZ = 150.0
CLASSES = ('ok', 'held', 'elsewhere', 'bust')


def load_jsonl(path):
    with open(path) as f:
        return [json.loads(l) for l in f if l.strip()]


class Scene:
    def __init__(self, d):
        self.dir = d
        self.name = os.path.relpath(os.path.normpath(d), os.path.dirname(os.path.dirname(os.path.normpath(d))))
        self.sc = json.load(open(os.path.join(d, 'scene.json')))
        self.t0u = self.sc['start_unix']
        self.truth = load_jsonl(os.path.join(d, 'truth.jsonl'))
        self.segs = load_jsonl(os.path.join(d, 'segments.jsonl'))
        self.by_call = defaultdict(list)
        for tx in self.truth:
            self.by_call[tx['call']].append(tx)
        self.seg_by_call = defaultdict(list)
        for i, g in enumerate(self.segs):
            self.seg_by_call[g['call']].append((i, g))

    def classify(self, call, hz, t):
        """(class, segment index or None); t in scene seconds."""
        for i, g in self.seg_by_call.get(call, ()):
            if abs(hz - g['hz']) <= TOL_HZ and g['t0'] - 5 <= t <= g['t1'] + 120:
                return 'ok', i
        if call in self.by_call:
            near = [x for x in self.by_call[call] if abs(hz - x['hz']) <= TOL_HZ and x['t0'] - 30 <= t <= x['t1'] + 600]
            if any(x['role'] in ('caller', 'qso') for x in near) and not any(x['role'] == 'runner' for x in near):
                return 'held', None
            return 'elsewhere', None
        return 'bust', None

    def judge(self, spots):
        """spots: [(w wall s, hz, call)] in time order → callev-truth's counts."""
        found = {}
        units = {}
        for w, hz, call in spots:
            t = w - self.t0u
            cls, i = self.classify(call, hz, t)
            if i is not None and (i not in found or t < found[i]):
                found[i] = t
            key = (cls, call, round(hz / 300.0))
            if key not in units:
                units[key] = cls
        n = defaultdict(int)
        for c in units.values():
            n[c] += 1
        lat = [found[i] - self.segs[i]['first_cq'] for i in found if self.segs[i].get('first_cq') is not None]
        return {'ok': n['ok'], 'held': n['held'], 'bust': n['bust'], 'elsewhere': n['elsewhere'],
                'segments': len(self.segs), 'found': len(found), 'lat': lat, 'found_ids': set(found)}


def sum_judged(rs):
    tot = defaultdict(float)
    lat = []
    for r in rs:
        for k in ('ok', 'held', 'bust', 'elsewhere', 'segments', 'found'):
            tot[k] += r[k]
        lat += r['lat']
    j = tot['ok'] + tot['held'] + tot['bust']
    lat.sort()
    return {'recall': 100.0 * tot['found'] / tot['segments'] if tot['segments'] else float('nan'),
            'held': 100.0 * tot['held'] / j if j else float('nan'),
            'bust': 100.0 * tot['bust'] / j if j else float('nan'),
            'err': 100.0 * (tot['held'] + tot['bust']) / j if j else float('nan'),
            'n_held': int(tot['held']), 'n_bust': int(tot['bust']), 'units': int(j),
            'found': int(tot['found']), 'segments': int(tot['segments']),
            'lat_med': lat[len(lat) // 2] if lat else float('nan')}


def load_spots(path):
    out = []
    for s in load_jsonl(path):
        if s.get('ev') == 'spot' and not s.get('caller'):
            out.append((s['w'], s['hz'], s['call']))
    return out


def load_hyp(path):
    """→ (column names, list of row lists with numbers as float, strings kept)."""
    rows = []
    cols = None
    strcols = {'key', 'cand'}
    with open(path) as f:
        for l in f:
            if l.startswith('#'):
                cols = l[1:].rstrip('\n').split('\t')
                si = {i for i, c in enumerate(cols) if c in strcols}
                continue
            x = l.rstrip('\n').split('\t')
            rows.append([v if i in si else float(v) for i, v in enumerate(x)])
    return cols, rows


def cp_upper(k, n, alpha=0.05):
    if n == 0:
        return float('nan')
    if k >= n:
        return 1.0
    from math import lgamma, log, log1p, exp

    def cdf(p):
        s = 0.0
        for i in range(k + 1):
            s += exp(lgamma(n + 1) - lgamma(i + 1) - lgamma(n - i + 1) + i * log(p) + (n - i) * log1p(-p))
        return s
    lo, hi = k / n, 1.0
    for _ in range(60):
        mid = (lo + hi) / 2
        if cdf(mid) > alpha:
            lo = mid
        else:
            hi = mid
    return hi
