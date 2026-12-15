"""real.py — weak labels for real word dumps from RBN (rbn_index.py) and a
quick spot judge (tools/callev-rbn-quick.py's classes on the same index).

A row's label (band, t wall s, hz, cand):
  pos   RBN spotted cand on the band within ±0.5 kHz and ±15 min
  held  RBN knows cand those days, but not within ±2 kHz and ±30 min here
  bust  RBN never spotted cand those days, and spotted a call within 2
        edits on the band within ±1 kHz and ±15 min
  None  anything else (unknown to RBN, or between the windows): not used —
        a call RBN missed must not teach the model RBN's recall
"""
import bisect
import calendar
import os
import pickle
import time
from collections import defaultdict

import numpy as np

from common import load_hyp


def lev(a, b, cap=3):
    if abs(len(a) - len(b)) >= cap:
        return cap
    prev = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        cur = [i]
        for j, cb in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (ca != cb)))
        prev = cur
    return prev[-1]


class Rbn:
    def __init__(self, path):
        self.d = pickle.load(open(path, 'rb'))
        self.by_call = {}                    # (band, call) → (t[], khz[]) sorted by t
        self.days = defaultdict(set)         # call → {UTC day}
        for b, (t, k, c) in self.d.items():
            if not len(t):
                continue
            cs = c.astype(str)
            o = np.lexsort((t, cs))
            cs, ts, ks = cs[o], t[o], k[o]
            u, start = np.unique(cs, return_index=True)
            end = np.append(start[1:], len(cs))
            for call, a, z in zip(u, start, end):
                self.by_call[(b, call)] = (ts[a:z], ks[a:z])
                self.days[call].update(np.unique((ts[a:z] // 86400).astype(int)).tolist())
        self._near = {}
        self._lab = {}

    def spotted(self, call, band, t, khz, dk, dt):
        x = self.by_call.get((band, call))
        if x is None:
            return False
        ts, ks = x
        a, z = np.searchsorted(ts, t - dt), np.searchsorted(ts, t + dt, side='right')
        return a < z and bool(np.any(np.abs(ks[a:z] - khz) <= dk))

    def near_calls(self, band, t, khz, dk, dt):
        key = (band, int(t // 60), int(khz * 10 // 5))
        if key in self._near:
            return self._near[key]
        ts, ks, cs = self.d[band]
        a, z = np.searchsorted(ts, t - dt), np.searchsorted(ts, t + dt)
        m = np.abs(ks[a:z] - khz) <= dk
        out = set(cs[a:z][m])
        self._near[key] = out
        return out

    def label(self, band, t, hz, cand):
        k = (band, cand, int(t // 30), int(hz // 100))
        if k not in self._lab:
            self._lab[k] = self._label(band, t, hz, cand)
        return self._lab[k]

    def _label(self, band, t, hz, cand):
        khz = hz / 1000.0
        if self.spotted(cand, band, t, khz, 0.5, 900):
            return 'pos'
        if cand in self.days:
            if not self.spotted(cand, band, t, khz, 2.0, 1800):
                return 'held'
            return None
        if any(lev(cand, c) <= 2 for c in self.near_calls(band, t, khz, 1.0, 900)):
            return 'bust'
        return None

    def judge_call(self, band, t, hz, call):
        """callev-rbn-quick's class of a spot"""
        khz = hz / 1000.0
        if self.spotted(call, band, t, khz, 1.0, 1800):
            return 'rbn'
        if int(t // 86400) in self.days.get(call, ()):
            return 'day'
        if any(lev(call, c) <= 2 for c in self.near_calls(band, t, khz, 0.5, 600)):
            return 'bust'
        return 'other'


def band_of(name):
    return name.split('-')[0]


def start_of(name):
    """extract-full dir name 20m-20261128-190000Z (or a datalog band-hour 20m-20261128-19) → unix start"""
    s = name.split('-', 1)[1].rstrip('Z')
    return calendar.timegm(time.strptime(s, '%Y%m%d-%H%M%S' if len(s) == 15 else '%Y%m%d-%H'))


def load_sets(path):
    """sets*.txt lines 'SET BAND YYYYMMDD-HH' → [(set, band, t0, t1)]"""
    out = []
    for line in open(path):
        x = line.split()
        if len(x) == 3:
            t = calendar.timegm(time.strptime(x[2], '%Y%m%d-%H'))
            out.append((x[0], x[1], t, t + 3600))
    return out


def set_of(name, sets):
    b, t = band_of(name), start_of(name)
    for s, bb, a, z in sets:
        if bb == b and a <= t < z:
            return s
    return None


def judge_spots(rbn, band, spots):
    """[(w, hz, call)] → counts of calls (once a band-hour, its first class)"""
    seen = {}
    for w, hz, call in spots:
        if call not in seen:
            seen[call] = rbn.judge_call(band, w, hz, call)
    n = defaultdict(int)
    for c in seen.values():
        n[c] += 1
    return n
