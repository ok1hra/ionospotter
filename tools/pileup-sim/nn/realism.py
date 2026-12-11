#!/usr/bin/env python3
"""realism.py --sim HYP… --real HYP… — how far synthetic rows are from real
ones (gate G1 of the learned extractor): a classifier sim vs real on the
model's features (adversarial validation; AUC 0.5 = indistinguishable), the
features that give the synthetic rows away, and the medians side by side.
Both sides are subsampled to --max rows, the real side evenly over its files.
"""
import argparse
import os
import random
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from g0 import DROP  # noqa: E402
from real_train import load_file  # noqa: E402

SHOW = ['nvoices', 'ncalls', 'r3', 'nhyps', 'kreads', 'creads', 'nown', 'ncal', 'greads', 'clen', 'qf', 'r13']


def rows(paths, names, cap, rng):
    per = max(1, cap // max(1, len(paths)))
    out = []
    for p in paths:
        X = load_file(p, names)[0]
        if len(X) > per:
            X = X[rng.sample(range(len(X)), per)]
        out.append(X)
    return np.vstack(out) if out else np.zeros((0, len(names)), np.float32)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--sim', nargs='+', required=True)
    ap.add_argument('--real', nargs='+', required=True)
    ap.add_argument('--max', type=int, default=60000)
    a = ap.parse_args()
    import lightgbm as lgb
    from sklearn.metrics import roc_auc_score
    from sklearn.model_selection import StratifiedKFold
    with open(a.sim[0]) as f:
        cols = f.readline()[1:].rstrip('\n').split('\t')
    names = [n for n in cols if n not in DROP]
    rng = random.Random(1)
    S, Rr = rows(a.sim, names, a.max, rng), rows(a.real, names, a.max, rng)
    X = np.vstack([S, Rr])
    y = np.r_[np.zeros(len(S)), np.ones(len(Rr))]
    oof, imp = np.zeros(len(y)), np.zeros(X.shape[1])
    for tr, te in StratifiedKFold(5, shuffle=True, random_state=1).split(X, y):
        m = lgb.train(dict(objective='binary', learning_rate=0.05, num_leaves=31, verbose=-1, num_threads=4),
                      lgb.Dataset(X[tr], y[tr]), 200)
        oof[te] = m.predict(X[te])
        imp += m.feature_importance('gain')
    print('sim %d rows, real %d rows: adversarial AUC %.3f' % (len(S), len(Rr), roc_auc_score(y, oof)))
    top = np.argsort(-imp)[:12]
    print('giveaways: ' + ', '.join('%s %.0f' % (names[i], 1000 * imp[i] / imp.sum()) for i in top))
    ix = {n: i for i, n in enumerate(names)}
    uni = []
    for j, n in enumerate(names):
        u = roc_auc_score(y, X[:, j])
        uni.append((abs(u - 0.5), n, u))
    uni.sort(reverse=True)
    print('one feature alone (AUC, >0.5 = real higher): ' + ', '.join('%s %.2f' % (n, u) for _, n, u in uni[:14]))
    print('median (mean)  sim → real')
    for n in SHOW + [n for _, n, _ in uni[:10] if n not in SHOW]:
        j = ix[n]
        print('  %-8s %6.3g (%6.3g) → %6.3g (%6.3g)' % (n, np.median(S[:, j]), S[:, j].mean(),
                                                    np.median(Rr[:, j]), Rr[:, j].mean()))


if __name__ == '__main__':
    main()
