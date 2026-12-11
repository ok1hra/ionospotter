#!/usr/bin/env python3
"""real_train.py BASE — the learned extractor on real CQWW word dumps with
RBN's weak labels (real.py), optionally with synthetic scenes beside them.

Every band-hour of REALROOT/<name>/hyp-BASE.tsv (nn/hyp.sh's rows on
extract-full, the same knobs) gets P out of fold (GroupKFold over band-hours,
hold2 never trained on: its P comes from a model of all the rest — the locked
test, read only with --hold2). Decisions as g0.py (first row ≥ θ); spots
judged as tools/callev-rbn-quick.py does (rbn / day / bust / other, a call
once a band-hour), beside the rules' own spots (spots-BASE.jsonl). --write θ
writes every band-hour's spots at θ as REALROOT/../nn-<tag>/<name>.jsonl for
extract-bench/scorefull.py (the benches' arbiter).
"""
import argparse
import glob
import json
import os
import sys
from collections import defaultdict

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import Scene, load_hyp, load_spots  # noqa: E402
from g0 import DROP, build, decide  # noqa: E402
import real as R  # noqa: E402

LAB = {'pos': 1, 'held': 0, 'bust': 0}
CODE = {None: 0, 'pos': 1, 'held': 2, 'bust': 3}


def load_file(path, names):
    """a hyp TSV → (X float32 [n, len(names)], t, tf, vf, key, cand)"""
    with open(path) as f:
        cols = f.readline()[1:].rstrip('\n').split('\t')
        lines = [l.rstrip('\n').split('\t') for l in f]
    ix = {n: i for i, n in enumerate(cols)}
    if not lines:
        e = np.zeros(0)
        return np.zeros((0, len(names)), np.float32), e, e, e, np.zeros(0, object), np.zeros(0, object)
    A = np.array(lines, dtype=object)
    num = lambda c: A[:, ix[c]].astype(np.float64)
    X = np.stack([num(n) for n in names], axis=1).astype(np.float32)
    return X, num('t'), num('tf'), num('vf'), A[:, ix['key']], A[:, ix['cand']]


def load_real(root, base, rbn_path, cache):
    if os.path.exists(cache):
        z = np.load(cache, allow_pickle=True)
        meta = (z['t'], z['tf'], z['vf'], z['key'], z['cand'])
        return list(z['names']), z['X'], z['lab'], z['grp'], meta, list(z['bh'])
    rbn = R.Rbn(rbn_path)
    paths = sorted(glob.glob(os.path.join(root, '*/hyp-%s.tsv' % base)))
    with open(paths[0]) as f:
        cols = f.readline()[1:].rstrip('\n').split('\t')
    names = [n for n in cols if n not in DROP]
    parts = []
    bh = []
    for gi, path in enumerate(paths):
        name = os.path.basename(os.path.dirname(path))
        band = R.band_of(name)
        X, t, tf, vf, key, cand = load_file(path, names)
        lab = np.array([CODE[rbn.label(band, t[i], vf[i], cand[i])] for i in range(len(t))], dtype=np.int8)
        parts.append((X, lab, np.full(len(t), gi, np.int32), t, tf, vf, key, cand))
        bh.append(name)
    cat = lambda j: np.concatenate([p[j] for p in parts])
    X, lab, grp = cat(0), cat(1), cat(2)
    meta = (cat(3), cat(4), cat(5), cat(6), cat(7))
    np.savez(cache, names=np.array(names, dtype=object), X=X, lab=lab, grp=grp, t=meta[0], tf=meta[1],
             vf=meta[2], key=meta[3], cand=meta[4], bh=np.array(bh, dtype=object))
    return names, X, lab, grp, meta, bh


def decide_arr(meta, p, idx, theta):
    """g0.decide over column arrays"""
    t, tf, vf, key, cand = meta
    best, order = {}, []
    for i in idx:
        d = (t[i], tf[i], key[i])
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
        c = cand[i]
        if any(abs(vf[i] - h) <= 150.0 and t[i] - w < 600.0 for w, h in last[c]):
            continue
        last[c].append((t[i], vf[i]))
        spots.append((t[i], vf[i], c))
    return spots


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('base')
    ap.add_argument('--root', default='/mnt/sda/skimmer-sim/real-cqww')
    ap.add_argument('--rbn', default='/mnt/sda/skimmer-sim/rbn-cqww.pkl')
    ap.add_argument('--sets', nargs='+', default=['/mnt/sda/skimmer-cqww2026/extract-bench/sets.txt',
                                                  '/mnt/sda/skimmer-cqww2026/extract-bench/sets2.txt'])
    ap.add_argument('--sim', nargs='*', default=[], help='synthetic scene dirs added to the training')
    ap.add_argument('--sim-weight', type=float, default=1.0)
    ap.add_argument('--folds', type=int, default=5)
    ap.add_argument('--rounds', type=int, default=400)
    ap.add_argument('--leaves', type=int, default=31)
    ap.add_argument('--hold2', action='store_true', help='also show the locked hold2 (once a candidate)')
    ap.add_argument('--write', type=float, default=None)
    ap.add_argument('--tag', default='gbdt')
    ap.add_argument('--load-p', action='store_true', help='reuse REALROOT/p-<tag>.npy (no training)')
    a = ap.parse_args()
    import lightgbm as lgb
    from sklearn.model_selection import GroupKFold

    names, X, lab, grp, meta, bh = load_real(a.root, a.base, a.rbn, os.path.join(a.root, 'cache-%s.npz' % a.base))
    sets = []
    for p in a.sets:
        sets += R.load_sets(p)
    bset = [R.set_of(n, sets) or 'rest' for n in bh]
    lk = np.array([LAB.get({0: None, 1: 'pos', 2: 'held', 3: 'bust'}[c], -1) for c in lab])
    print('%d band-hours, %d rows; labelled %d (pos %d, held %d, bust %d), unlabelled %d' % (
        len(bh), len(lab), (lk >= 0).sum(), (lab == 1).sum(), (lab == 2).sum(), (lab == 3).sum(), (lab == 0).sum()))
    Xs = ys = None
    if a.sim:
        scenes = [Scene(d) for d in a.sim if os.path.exists(os.path.join(d, 'hyp-%s.tsv' % a.base))]
        sn, Xs, ys, _, _, _ = build(scenes, a.base)
        assert sn == names, 'sim and real columns differ'
        Xs = Xs.astype(np.float32)
        print('+ %d synthetic rows (weight %g)' % (len(ys), a.sim_weight))
    params = dict(objective='binary', learning_rate=0.05, num_leaves=a.leaves, min_data_in_leaf=40,
                  feature_fraction=0.8, bagging_fraction=0.8, bagging_freq=1, lambda_l2=1.0,
                  verbose=-1, num_threads=4, seed=1)

    def fit(idx):
        sel = idx[lk[idx] >= 0]
        Xt, yt, wt = X[sel], lk[sel].astype(float), np.ones(len(sel))
        if Xs is not None:
            Xt = np.vstack([Xt, Xs])
            yt = np.concatenate([yt, ys.astype(float)])
            wt = np.concatenate([wt, np.full(len(ys), a.sim_weight)])
        return lgb.train(params, lgb.Dataset(Xt, yt, weight=wt), num_boost_round=a.rounds)

    p = np.zeros(len(lab))
    is_h2 = np.array([bset[g] == 'hold2' for g in grp])
    pfile = os.path.join(a.root, 'p-%s.npy' % a.tag)
    if a.load_p:
        p = np.load(pfile)
    open_idx = np.where(~is_h2)[0]
    if not a.load_p:
        gkf = GroupKFold(n_splits=a.folds, shuffle=True, random_state=1)
        imp = np.zeros(X.shape[1])
        for tr, te in gkf.split(open_idx, groups=grp[open_idx]):
            m = fit(open_idx[tr])
            p[open_idx[te]] = m.predict(X[open_idx[te]])
            imp += m.feature_importance('gain')
        m = fit(open_idx)
        m.save_model(os.path.join(a.root, 'model-%s.txt' % a.tag))
        h2 = np.where(is_h2)[0]
        if len(h2):
            p[h2] = m.predict(X[h2])
        np.save(pfile, p)
        top = np.argsort(-imp)[:15]
        print('top features: ' + ', '.join('%s %.0f' % (names[i], 1000 * imp[i] / imp.sum()) for i in top))
    from sklearn.metrics import roc_auc_score
    ok = (lk >= 0) & ~is_h2
    print('labelled-row AUC out of fold %.4f' % roc_auc_score(lk[ok], p[ok]))

    rbn = R.Rbn(a.rbn)
    by_bh = defaultdict(list)
    for i, g in enumerate(grp):
        by_bh[g].append(i)

    def judged(gis, theta=None):
        tot = defaultdict(int)
        for g in gis:
            band = R.band_of(bh[g])
            if theta is None:
                sp = load_spots(os.path.join(a.root, bh[g], 'spots-%s.jsonl' % a.base))
            else:
                sp = decide_arr(meta, p, by_bh[g], theta)
            for k, v in R.judge_spots(rbn, band, sp).items():
                tot[k] += v
        n = sum(tot.values())
        return '%5d calls  rbn %5d  day %4d  bust %3d  other %4d   day+bust %4.1f %%  (+other %4.1f %%)' % (
            n, tot['rbn'], tot['day'], tot['bust'], tot['other'],
            100.0 * (tot['day'] + tot['bust']) / max(n, 1), 100.0 * (tot['day'] + tot['bust'] + tot['other']) / max(n, 1))

    groups = defaultdict(list)
    for g, s in enumerate(bset):
        groups[s].append(g)
    show = ['dev', 'hold', 'rest'] + (['hold2'] if a.hold2 else [])
    allopen = [g for g, s in enumerate(bset) if s != 'hold2']
    for sname, gis in [('open (all but hold2)', allopen)] + [(s, groups[s]) for s in show]:
        print('\n== %s: %d band-hours' % (sname, len(gis)))
        print('  rules %-6s %s' % (a.base, judged(gis)))
        for th in (0.8, 0.9, 0.95, 0.97, 0.98, 0.99):
            print('  gbdt θ %-5g %s' % (th, judged(gis, th)))
    if a.write is not None:
        od = os.path.join(os.path.dirname(a.root.rstrip('/')), 'nn-%s-%g' % (a.tag, a.write))
        os.makedirs(od, exist_ok=True)
        rd = os.path.join(os.path.dirname(a.root.rstrip('/')), 'rules-%s-open' % a.base)
        os.makedirs(rd, exist_ok=True)
        for g in range(len(bh)):
            if bset[g] == 'hold2' and not a.hold2:
                continue                       # the locked test stays out of the arbiter's files
            with open(os.path.join(od, bh[g] + '.jsonl'), 'w') as f:
                for w, hz, call in decide_arr(meta, p, by_bh[g], a.write):
                    f.write(json.dumps({'ev': 'spot', 'w': round(float(w), 3), 'hz': round(float(hz), 1),
                                        'call': call}, separators=(',', ':')) + '\n')
            src = os.path.join(a.root, bh[g], 'spots-%s.jsonl' % a.base)
            dst = os.path.join(rd, bh[g] + '.jsonl')
            if not os.path.exists(dst):
                os.symlink(src, dst)
        print('wrote', od)


if __name__ == '__main__':
    main()
