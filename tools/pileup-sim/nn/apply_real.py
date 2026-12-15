#!/usr/bin/env python3
"""apply_real.py BASE OUTDIR REALHYP… -- --scenes SCENEDIR… — the G0 GBDT
trained on every synthetic scene (hyp-BASE.tsv), applied to real word dumps'
rows (REALHYP: a SKIM_CALLEV_HYP file of a real band-hour, same BASE knobs);
its decisions at several θ go to OUTDIR/<name>-gbdt<θ>.jsonl, the spots
tools/callev-rbn-quick.py judges against RBN (a direction check, not the
benches' arbiter).
"""
import argparse
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import Scene, load_hyp  # noqa: E402
from g0 import DROP, build, decide  # noqa: E402

THETAS = (0.9, 0.95, 0.98, 0.99, 0.995)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('base')
    ap.add_argument('outdir')
    ap.add_argument('real', nargs='+')
    ap.add_argument('--scenes', nargs='+', required=True)
    ap.add_argument('--rounds', type=int, default=400)
    a = ap.parse_args()
    import lightgbm as lgb
    scenes = [Scene(d) for d in a.scenes if os.path.exists(os.path.join(d, 'hyp-%s.tsv' % a.base))]
    names, X, y, cls, grp, meta = build(scenes, a.base)
    params = dict(objective='binary', learning_rate=0.05, num_leaves=31, min_data_in_leaf=20,
                  feature_fraction=0.8, bagging_fraction=0.8, bagging_freq=1, lambda_l2=1.0,
                  verbose=-1, num_threads=4, seed=1)
    m = lgb.train(params, lgb.Dataset(X, y.astype(float)), num_boost_round=a.rounds)
    os.makedirs(a.outdir, exist_ok=True)
    m.save_model(os.path.join(a.outdir, 'g0-gbdt-%s.txt' % a.base))
    for path in a.real:
        cols, rows = load_hyp(path)
        ix = {n: i for i, n in enumerate(cols)}
        fi = [ix[n] for n in names]
        Xr = np.array([[r[i] for i in fi] for r in rows], dtype=np.float64)
        p = m.predict(Xr)
        rmeta = [(r[ix['t']], r[ix['tf']], r[ix['vf']], r[ix['key']], r[ix['cand']]) for r in rows]
        name = os.path.basename(path).split('.')[0]
        for th in THETAS:
            spots = decide(rmeta, p, range(len(rows)), th)
            with open(os.path.join(a.outdir, '%s-gbdt%g.jsonl' % (name, th)), 'w') as f:
                for w, hz, call in spots:
                    f.write(json.dumps({'ev': 'spot', 'w': w, 'hz': hz, 'call': call}) + '\n')
            print('%s θ %g: %d spots' % (name, th, len(spots)))


if __name__ == '__main__':
    main()
