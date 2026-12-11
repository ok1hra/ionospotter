#!/usr/bin/env python3
"""sum.py SCENEDIR… [--variants FILE] — the extractor variants side by side
over a scene set (each scene's truth-<NAME>.json from run.sh): by kind and in
all, units, held and bust (Clopper–Pearson 95 % upper bound), recall of the
runner segments, median latency from the first CQ. Against the first variant
(the reference, today's extractor): the segments one found and the other did
not (b / c) and McNemar's exact two-sided p on them."""
import argparse
import importlib.util
import json
import math
import os
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('ct', os.path.join(HERE, '..', 'callev-truth.py'))
ct = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ct)


def mcnemar(b, c):
    n = b + c
    if n == 0:
        return 1.0
    k = min(b, c)
    return min(1.0, 2 * ct.binom_cdf(k, n, 0.5))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dirs', nargs='+')
    ap.add_argument('--variants', default=os.path.join(HERE, 'variants.txt'))
    a = ap.parse_args()
    names = [l.split()[0] for l in open(a.variants) if l.strip() and not l.startswith('#')]
    agg = defaultdict(lambda: defaultdict(lambda: defaultdict(float)))
    lats = defaultdict(lambda: defaultdict(list))
    found = defaultdict(lambda: defaultdict(set))
    for d in a.dirs:
        kind = os.path.basename(os.path.normpath(d)).rsplit('-', 1)[0]
        for v in names:
            p = os.path.join(d, 'truth-%s.json' % v)
            if not os.path.exists(p):
                print('# missing %s' % p, file=sys.stderr)   # never a variant summed over fewer scenes in silence
                continue
            r = json.load(open(p))
            for key in (kind, 'ALL'):
                for f in ('units', 'ok', 'held', 'bust', 'elsewhere', 'segments', 'found'):
                    agg[key][v][f] += r[f]
                lats[key][v].extend(r.get('latency_s', []))
                found[key][v].update((d, i) for i in r.get('found_ids', []))
                for m, n in r.get('missed', {}).items():
                    agg[key][v]['miss_' + m] += n
    ref = names[0]
    hdr = '%-9s %-10s %5s %5s %13s %13s %13s %7s %10s' % (
        'kind', 'variant', 'units', 'ok', 'held % (ub)', 'bust % (ub)', 'recall', 'lat s', 'missed r/g/n') + '  vs ' + ref
    print(hdr)
    print('-' * len(hdr))
    for k in sorted(agg, key=lambda k: (k == 'ALL', k)):
        for v in names:
            g = agg[k][v]
            if not g:
                continue
            j = int(g['ok'] + g['held'] + g['bust'])
            hp = 100 * g['held'] / j if j else float('nan')
            bp = 100 * g['bust'] / j if j else float('nan')
            rc = 100 * g['found'] / g['segments'] if g['segments'] else float('nan')
            lt = sorted(lats[k][v])
            cmp_ = ''
            if v != ref:
                b = len(found[k][v] - found[k][ref])
                c = len(found[k][ref] - found[k][v])
                cmp_ = '+%d −%d p=%.2f' % (b, c, mcnemar(b, c))
            mrg = '%d/%d/%d' % (g['miss_read'], g['miss_glued'], g['miss_never'])
            print('%-9s %-10s %5d %5d %5.1f (%5.1f) %5.1f (%5.1f) %5.1f %3d/%-3d %7.1f %10s  %s' % (
                k if v == ref else '', v, g['units'], g['ok'], hp, 100 * ct.cp_upper(int(g['held']), j),
                bp, 100 * ct.cp_upper(int(g['bust']), j), rc, g['found'], g['segments'],
                lt[len(lt) // 2] if lt else float('nan'), mrg, cmp_))


if __name__ == '__main__':
    main()
