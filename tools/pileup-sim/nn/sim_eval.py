#!/usr/bin/env python3
"""sim_eval.py MODEL SET=DIR… [--base v2g] — a model trained on REAL air
(real_train.py) judged on synthetic scenes with exact truth (callev-truth's
classes): an independent check of a gain the RBN-judged numbers show, the RBN
plays no part here. Each SET is a label and its scene dirs (glob them in the
shell, comma-joined): e.g. dense=a,b,c pilots=x,y."""
import argparse
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import Scene, load_spots, sum_judged  # noqa: E402
from g0 import DROP  # noqa: E402
from real_train import decide_arr, load_file  # noqa: E402

THETAS = (0.9, 0.95, 0.97, 0.98, 0.99)


def fmt(s):
    return 'recall %5.1f  err %4.1f %% (held %3d bust %3d of %4d)' % (
        s['recall'], s['err'], s['n_held'], s['n_bust'], s['units'])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('model')
    ap.add_argument('sets', nargs='+')
    ap.add_argument('--base', default='v2g')
    a = ap.parse_args()
    import lightgbm as lgb
    m = lgb.Booster(model_file=a.model)
    for spec in a.sets:
        label, dirs = spec.split('=', 1)
        dirs = [d for d in dirs.split(',') if os.path.exists(os.path.join(d, 'hyp-%s.tsv' % a.base))]
        rules, nn = [], {th: [] for th in THETAS}
        for d in dirs:
            sc = Scene(d)
            rules.append(sc.judge(load_spots(os.path.join(d, 'spots-%s.jsonl' % a.base))))
            hp = os.path.join(d, 'hyp-%s.tsv' % a.base)
            with open(hp) as f:
                cols = f.readline()[1:].rstrip('\n').split('\t')
            names = [n for n in cols if n not in DROP]
            X, t, tf, vf, key, cand = load_file(hp, names)
            if not len(t):
                continue
            p = m.predict(X)
            for th in THETAS:
                nn[th].append(sc.judge(decide_arr((t, tf, vf, key, cand), p, range(len(t)), th)))
        print('== %s: %d scenes' % (label, len(dirs)))
        print('  rules %-6s %s' % (a.base, fmt(sum_judged(rules))))
        for th in THETAS:
            print('  real model θ %-4g %s' % (th, fmt(sum_judged(nn[th]))))


if __name__ == '__main__':
    main()
