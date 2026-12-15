#!/usr/bin/env python3
"""fixture_ref.py REPLAY HOURDIR PLAIN.txt KNOWN.txt [--known DAYS] [--theta 0.97] [--reads 2] [--write REF]

The learned preset's spots on a gate fixture (callev_test.c fixture_learned):
the replay (ionospotter-callev-replay --preset learned, SKIM_CALLEV_HYP) gives
the C's hypothesis rows and spots; here Python's LightGBM gives each row its P
(PLAIN = real_train.py's model without the air's dictionary, KNOWN = with it,
for the rows whose kn … kedge the replay filled), rows read fewer than --reads
times wait, g0.decide spots at --theta. Python's spots must be the C's, one for
one; --write REF then writes the reference (the replay's lines up to the call):
spots-learned.ref without --known, spots-learned-known.ref with it.
"""
import argparse
import os
import subprocess
import sys
import tempfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import load_hyp  # noqa: E402
from g0 import DROP, KNOWN, decide  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('replay')
    ap.add_argument('hour')
    ap.add_argument('plain')
    ap.add_argument('known_model')
    ap.add_argument('--known', default=None)
    ap.add_argument('--theta', type=float, default=0.97)
    ap.add_argument('--reads', type=int, default=2)
    ap.add_argument('--write', default=None)
    a = ap.parse_args()
    import lightgbm as lgb
    with tempfile.TemporaryDirectory() as td:
        hyp = os.path.join(td, 'hyp.tsv')
        cmd = [a.replay, '--preset', 'learned', '--scp', os.path.join(a.hour, 'master.scp')]
        if a.known:
            cmd += ['--known', a.known]
        out = subprocess.run(cmd + [a.hour], env=dict(os.environ, SKIM_CALLEV_HYP=hyp), check=True,
                             capture_output=True, text=True).stdout
        cols, rows = load_hyp(hyp)
    names = [n for n in cols if n not in DROP]
    fi = [cols.index(n) for n in names]
    ki = [cols.index(n) for n in KNOWN]
    X = np.array([[r[i] for i in fi] for r in rows], dtype=np.float32)
    K = np.array([[r[i] for i in ki] for r in rows], dtype=np.float32)
    has = ~np.isnan(K).any(axis=1)
    p = lgb.Booster(model_file=a.plain).predict(X)
    if has.any():
        pk = lgb.Booster(model_file=a.known_model).predict(np.hstack([X, K])[has])
        p[has] = pk
    p = np.where(X[:, names.index('creads')] < a.reads, 0.0, p)
    meta = [tuple(r[cols.index(c)] for c in ('t', 'tf', 'vf', 'key', 'cand')) for r in rows]
    py = decide(meta, p, range(len(rows)), a.theta)
    lines = [l for l in out.split('\n') if '"call":"' in l]
    c = []
    for l in lines:
        w = float(l.split('"w":')[1].split(',')[0])
        call = l.split('"call":"')[1].split('"')[0]
        c.append(('%.3f' % w, call))
    pys = [('%.3f' % t, call) for t, vf, call in py]
    print('%s: %d rows (%d with the dictionary), Python %d spots, C %d' % (
        os.path.basename(a.hour.rstrip('/')), len(rows), int(has.sum()), len(pys), len(c)))
    if pys != c:
        for i, (x, y) in enumerate(zip(pys, c)):
            if x != y:
                print('first difference at spot %d: Python %s, C %s' % (i, x, y))
                break
        sys.exit(1)
    print('identical')
    if a.write:
        with open(a.write, 'w') as o:
            for l in lines:
                q = l.index('"call":"') + 8
                o.write(l[:l.index('"', q) + 2] + '\n')


if __name__ == '__main__':
    main()
