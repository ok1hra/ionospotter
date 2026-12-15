#!/usr/bin/env python3
"""g0.py BASE SCENEDIR… — gate G0 of the learned extractor (plan
~/.claude/plans/na-hra3-se-nyni-unified-flask-…): on the rows of
SKIM_CALLEV_HYP (hyp-BASE.tsv, hyp.sh), a GBDT judged by cross-validation
across scenes, its decisions simulated (a spot at the first row with
P ≥ θ, the best candidate of a decision, once a call in ±150 Hz and 600 s),
scored as tools/callev-truth.py does, beside the rules' own spots
(spots-BASE.jsonl) and an oracle (the labels as P: the ceiling of these
decision points).
"""
import argparse
import os
import sys
from collections import defaultdict

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import Scene, load_hyp, load_spots, sum_judged  # noqa: E402

# the air's dictionary (callev.c's kn … kedge, nan without one): the
# training takes them from known.py (real_train.py --known), never the dump
KNOWN = ['kn', 'ke1', 'ke2', 'kedge']
# the station's own dictionary (callev.c's ob … eeg, nan without one): the
# training takes them from own.py (real_train.py --own), never the dump
OWN = ['ob', 'od', 'og', 'e1b', 'e1g', 'e2b', 'e2g', 'eeb', 'eeg']
DROP = {'t', 'tf', 'vf', 'key', 'cand', 'kspot_age', 'cspot_age', 'ot_spot', 'csuper'} | set(KNOWN) | set(OWN)
RESPOT = 600.0


def build(scenes, base):
    X, y, cls, grp, meta = [], [], [], [], []
    cols = None
    for gi, s in enumerate(scenes):
        c, rows = load_hyp(os.path.join(s.dir, 'hyp-%s.tsv' % base))
        if cols is None:
            cols = c
            fi = [i for i, n in enumerate(cols) if n not in DROP]
            ix = {n: i for i, n in enumerate(cols)}
        for r in rows:
            t = r[ix['t']] - s.t0u
            k, _ = s.classify(r[ix['cand']], r[ix['vf']], t)
            X.append([r[i] for i in fi])
            y.append(k == 'ok')
            cls.append(k)
            grp.append(gi)
            meta.append((r[ix['t']], r[ix['tf']], r[ix['vf']], r[ix['key']], r[ix['cand']]))
    return [cols[i] for i in fi], np.array(X, dtype=np.float64), np.array(y), np.array(cls), np.array(grp), meta


def decide(meta, p, idx, theta):
    """rows idx of one scene (time order) → spots [(w, hz, call)]"""
    best = {}                                # a decision: (t, track, key) → its best row
    order = []
    for i in idx:
        t, tf, vf, key, cand = meta[i]
        d = (t, tf, key)
        if d not in best:
            best[d] = i
            order.append(d)
        elif p[i] > p[best[d]]:
            best[d] = i
    spots, last = [], defaultdict(list)
    for d in order:
        i = best[d]
        if p[i] < theta:
            continue
        t, tf, vf, key, cand = meta[i]
        if any(abs(vf - h) <= 150.0 and t - w < RESPOT for w, h in last[cand]):
            continue
        last[cand].append((t, vf))
        spots.append((t, vf, cand))
    return spots


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('base')
    ap.add_argument('scenes', nargs='+')
    ap.add_argument('--folds', type=int, default=5)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--rounds', type=int, default=400)
    a = ap.parse_args()
    import lightgbm as lgb
    from sklearn.model_selection import GroupKFold

    scenes = [Scene(d) for d in a.scenes if os.path.exists(os.path.join(d, 'hyp-%s.tsv' % a.base))]
    names, X, y, cls, grp, meta = build(scenes, a.base)
    print('%d scenes, %d rows, %d features, ok rows %.1f %%; classes %s' % (
        len(scenes), len(y), X.shape[1], 100 * y.mean(),
        {k: int((cls == k).sum()) for k in ('ok', 'held', 'elsewhere', 'bust')}))
    oof = np.zeros(len(y))
    gkf = GroupKFold(n_splits=a.folds, shuffle=True, random_state=a.seed)
    params = dict(objective='binary', learning_rate=0.05, num_leaves=31, min_data_in_leaf=20,
                  feature_fraction=0.8, bagging_fraction=0.8, bagging_freq=1, lambda_l2=1.0,
                  verbose=-1, num_threads=4, seed=a.seed)
    imp = np.zeros(X.shape[1])
    for tr, te in gkf.split(X, y, grp):
        m = lgb.train(params, lgb.Dataset(X[tr], y[tr].astype(float)), num_boost_round=a.rounds)
        oof[te] = m.predict(X[te])
        imp += m.feature_importance('gain')
    from sklearn.metrics import roc_auc_score
    print('row AUC (out of fold) %.4f' % roc_auc_score(y, oof))
    top = np.argsort(-imp)[:20]
    print('top features (gain): ' + ', '.join('%s %.0f' % (names[i], imp[i] / imp.sum() * 1000) for i in top))

    by_scene = defaultdict(list)
    for i, g in enumerate(grp):
        by_scene[g].append(i)
    sets = defaultdict(list)
    for gi, s in enumerate(scenes):
        sets[s.name.split('/')[0]].append(gi)
    sets['all'] = list(range(len(scenes)))

    def run(p, theta, gis):
        return sum_judged([scenes[g].judge(decide(meta, p, by_scene[g], theta)) for g in gis])

    def fmt(r):
        return 'recall %5.1f  held %4.1f %%  bust %4.1f %%  err %4.1f %% (%d+%d of %d)  lat %5.1f s' % (
            r['recall'], r['held'], r['bust'], r['err'], r['n_held'], r['n_bust'], r['units'], r['lat_med'])

    for sname in ['all'] + sorted(k for k in sets if k != 'all'):
        gis = sets[sname]
        print('\n== %s (%d scenes)' % (sname, len(gis)))
        rules = sum_judged([scenes[g].judge(load_spots(os.path.join(scenes[g].dir, 'spots-%s.jsonl' % a.base)))
                            for g in gis])
        print('  rules %-9s %s' % (a.base, fmt(rules)))
        print('  oracle          %s' % fmt(run(y.astype(float), 0.5, gis)))
        for theta in (0.5, 0.7, 0.8, 0.9, 0.95, 0.97, 0.98, 0.99, 0.995):
            print('  gbdt θ %-6g   %s' % (theta, fmt(run(oof, theta, gis))))
    np.save(os.path.join(os.path.dirname(os.path.abspath(a.scenes[0])), 'g0-oof-%s.npy' % a.base), oof)


if __name__ == '__main__':
    main()
