#!/usr/bin/env python3
"""audit2.py OUT ROOT:RBN:PFILE[:OFFSET] … [--theta T] [--min-reads N] [--control N] [--seed S]
— a blind audit of the learned model's spots that RBN calls wrong (day, bust,
other), from the decoder's own words and RBN's spots, for real air without IQ.

Each ROOT (band-hours with hyp-v2g.tsv, cache-v2g.npz from real_train.py) is
decided with its P (PFILE rows OFFSET… — real_train.py's p-<tag>.npy over
several roots is one array), θ and the second read as the product does; every
spot RBN does not confirm, and N random confirmed ones (a control: how often
the listener calls a right spot wrong), becomes OUT/items/bNNN.txt with no
class shown: v4's words at the spot's frequency ± 250 Hz from 120 s before to
45 s after, RBN's spots of the call that UTC day (any band), and RBN's calls
within 1 kHz and 10 min. OUT/key.tsv says each item's class."""
import argparse
import os
import random
import sys
import time
from collections import defaultdict

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import real as R  # noqa: E402
from listen import v4_words  # noqa: E402
from real_train import decide_arr  # noqa: E402

PRE, POST = 120.0, 45.0


def utc(t):
    return time.strftime('%Y-%m-%d %H:%M:%S', time.gmtime(t))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('cases', nargs='+')
    ap.add_argument('--theta', type=float, default=0.97)
    ap.add_argument('--min-reads', type=int, default=2)
    ap.add_argument('--control', type=int, default=15)
    ap.add_argument('--seed', type=int, default=2)
    ap.add_argument('--diff', action='store_true', help='CASE carries a second P (ROOT:RBN:P:OFF:P2): the spots only one makes, blind; key says which')
    ap.add_argument('--sets', nargs='*', default=[], help='band-hours of their hold2 stay out (the locked test)')
    a = ap.parse_args()
    sets = []
    for sp in a.sets:
        sets += R.load_sets(sp)
    items = []
    for case in a.cases:
        root, rbn_path, pfile, *more = case.split(':')
        off = int(more[0]) if more else 0
        z = np.load(os.path.join(root, 'cache-v2g.npz'), allow_pickle=True)
        names = list(z['names'])
        n = len(z['t'])
        wait = z['X'][:, names.index('creads')] < a.min_reads
        p = np.load(pfile)[off:off + n].copy()
        p[wait] = 0.0
        p2 = None
        if a.diff:
            p2 = np.load(more[1])[off:off + n].copy()
            p2[wait] = 0.0
        meta = (z['t'], z['tf'], z['vf'], z['key'], z['cand'])
        rbn = R.Rbn(rbn_path)
        by = defaultdict(list)
        for i, g in enumerate(z['grp']):
            by[g].append(i)
        for g, bh in enumerate(z['bh']):
            if R.set_of(bh, sets) == 'hold2':
                continue
            band = R.band_of(bh)
            sides = [('a', p)] + ([('b', p2)] if p2 is not None else [])
            got = {}
            for side, pp in sides:
                seen = {}
                for w, hz, call in decide_arr(meta, pp, by[g], a.theta):
                    seen.setdefault(call, (w, hz))
                got[side] = seen
            for side, seen in got.items():
                for call, (w, hz) in seen.items():
                    if p2 is not None and all(call in got[o] for o in got):
                        continue                        # both made it: not a difference
                    cls = rbn.judge_call(band, w, hz, call)
                    items.append(dict(dir=os.path.join(root, bh), band=band, w=float(w), hz=float(hz),
                                      call=str(call), cls=cls + ('/' + side if p2 is not None else ''), rbn=rbn))
    bad = [x for x in items if x['cls'] != 'rbn']
    good = [x for x in items if x['cls'] == 'rbn']
    rnd = random.Random(a.seed)
    pick = bad + rnd.sample(good, min(a.control, len(good)))
    if a.diff:
        bad = items
        pick = list(items)
    rnd.shuffle(pick)
    os.makedirs(os.path.join(a.out, 'items'), exist_ok=True)
    with open(os.path.join(a.out, 'key.tsv'), 'w') as key:
        key.write('id\tclass\tcall\tkhz\tutc\tdir\n')
        for k, x in enumerate(pick, 1):
            iid = 'b%03d' % k
            key.write('%s\t%s\t%s\t%.2f\t%s\t%s\n' % (iid, x['cls'], x['call'], x['hz'] / 1e3, utc(x['w']), x['dir']))
            with open(os.path.join(a.out, 'items', iid + '.txt'), 'w') as f:
                f.write('%s  spot %s  %.2f kHz  %s  (%s)\n\n' % (iid, x['call'], x['hz'] / 1e3, utc(x['w']),
                                                             os.path.basename(x['dir'])))
                f.write('v4 words ±250 Hz, %d s before to %d s after (t rel. to spot, df Hz, word, fix, snr, wpm):\n'
                        % (PRE, POST))
                for wall, df, word, fix, snr, wpm in v4_words(x['dir'], x['w'] - PRE, x['w'] + POST, x['hz']):
                    f.write('  %+7.1f %+5.0f  %-14s %-10s %5.1f %4.0f\n' % (wall - x['w'], df, word, fix, snr, wpm))
                rbn = x['rbn']
                day = int(x['w'] // 86400)
                f.write('\nRBN spots of %s that UTC day:\n' % x['call'])
                cnt = 0
                for (b, c), (ts, ks) in rbn.by_call.items():
                    if c != x['call']:
                        continue
                    sel = [(t, k) for t, k in zip(ts, ks) if int(t // 86400) == day]
                    if sel:
                        near = min(sel, key=lambda q: abs(q[0] - x['w']))
                        f.write('  %s: %d spots, %s .. %s, nearest %s at %.1f kHz\n' % (
                            b, len(sel), utc(sel[0][0])[11:16], utc(sel[-1][0])[11:16], utc(near[0])[11:19], near[1]))
                        cnt += len(sel)
                if not cnt:
                    f.write('  none\n')
                f.write('\nRBN spots of %s on %s within ±40 min (minute, kHz, spotters):\n' % (x['call'], x['band']))
                q = rbn.by_call.get((x['band'], x['call']))
                rows = defaultdict(list)
                if q is not None:
                    for t, k in zip(*q):
                        if abs(t - x['w']) <= 2400:
                            rows[(int(t // 60), round(k, 1))].append(t)
                for (mi, k), v in sorted(rows.items()):
                    f.write('  %s  %+4.0f min  %.1f  %d\n' % (utc(mi * 60)[11:16], mi - x['w'] // 60, k, len(v)))
                if not rows:
                    f.write('  none\n')
                f.write('\nRBN calls within 1 kHz, ±10 min (spots, nearest kHz):\n')
                ts, ks, cs = rbn.d[x['band']]
                lo, hi = np.searchsorted(ts, x['w'] - 600), np.searchsorted(ts, x['w'] + 600)
                agg = defaultdict(list)
                for t, k, c in zip(ts[lo:hi], ks[lo:hi], cs[lo:hi]):
                    if abs(k - x['hz'] / 1e3) <= 1.0:
                        agg[c].append(k)
                for c, v in sorted(agg.items(), key=lambda q: -len(q[1]))[:12]:
                    f.write('  %-10s %3d  %.1f\n' % (c, len(v), min(v, key=lambda k: abs(k - x['hz'] / 1e3))))
                if not agg:
                    f.write('  none\n')
    print('%d spots, %d not confirmed, %d items (%d controls) → %s' % (
        len(items), len(bad), len(pick), len(pick) - len(bad), a.out))


if __name__ == '__main__':
    main()
