#!/usr/bin/env python3
"""role-fit.py SCENEDIR… [--fold even|odd|all] [--l2 X] — P(role) for the
evidence extractor (callev.c role_feats, knob role_lr; extractor v2 F2.4),
fitted on a synthetic scene set's truth (tools/pileup-sim, Vojta OK1IAK's
method).

Each scene's feat.log (ionospotter-callev-replay with SKIM_CALLEV_FEAT=1) holds
a line per call per turn: "feat NOW HZ CALL f0 … f13". A line is labelled
1 when CALL ran on HZ (±150 Hz) at NOW (a runner segment, t0 − 5 … t1 + 120 s,
as callev-truth.py's "ok"), 0 when CALL is a real station's call that did not
run there (a caller, a QSO's other side, a hopper elsewhere); a call no
station sent (a bust) is left out — P(role) judges who runs, not what was read.

A logistic regression with an L2 penalty (Newton's method, the features
standardised inside), each (scene, call, track) weighted 1 in all so a long
run does not outvote its callers. --fold picks the scenes by their index in
the sorted list (even / odd / all) for a two-fold check of the pipeline.
Prints the knobs: "role_lr=1 rw0=… rw14=…" (role_thr is the pipeline's)."""
import argparse
import json
import math
import os
from collections import defaultdict

NF = 14
NAMES = ['log1p nown', 'log1p ncal', 'own spread/60', 'log1p busy', 'dom', 'log1p r_mine',
         'r_best-r_mine', 'quiet', 'own now', 'caller now', 'log1p turns', 'named', 'scp', 'log1p age']
TOL = 150.0


def load_scene(d, feat='feat.log'):
    sc = json.load(open(os.path.join(d, 'scene.json')))
    t0u = sc['start_unix']
    segs = [json.loads(l) for l in open(os.path.join(d, 'segments.jsonl')) if l.strip()]
    calls = {json.loads(l)['call'] for l in open(os.path.join(d, 'truth.jsonl')) if l.strip()}
    rows = []
    for l in open(os.path.join(d, feat)):
        if not l.startswith('feat '):
            continue
        x = l.split()
        now, hz, call = float(x[1]) - t0u, float(x[2]), x[3]
        f = [float(v) for v in x[4:4 + NF]]
        if call not in calls:
            continue
        y = any(g['call'] == call and abs(hz - g['hz']) <= TOL and g['t0'] - 5 <= now <= g['t1'] + 120 for g in segs)
        rows.append((os.path.basename(os.path.normpath(d)), call, round(hz / 300.0), now, f, 1 if y else 0))
    return rows


def solve(A, b):
    n = len(b)
    M = [A[i][:] + [b[i]] for i in range(n)]
    for c in range(n):
        p = max(range(c, n), key=lambda r: abs(M[r][c]))
        M[c], M[p] = M[p], M[c]
        for r in range(n):
            if r != c and M[c][c] != 0:
                k = M[r][c] / M[c][c]
                for j in range(c, n + 1):
                    M[r][j] -= k * M[c][j]
    return [M[i][n] / M[i][i] for i in range(n)]


def fit(X, y, w, l2):
    d = len(X[0])
    mu = [sum(wi * x[j] for x, wi in zip(X, w)) / sum(w) for j in range(d)]
    sd = [math.sqrt(sum(wi * (x[j] - mu[j]) ** 2 for x, wi in zip(X, w)) / sum(w)) or 1.0 for j in range(d)]
    Z = [[1.0] + [(x[j] - mu[j]) / sd[j] for j in range(d)] for x in X]
    beta = [0.0] * (d + 1)
    for _ in range(30):
        g = [0.0] * (d + 1)
        H = [[0.0] * (d + 1) for _ in range(d + 1)]
        for z, yi, wi in zip(Z, y, w):
            s = sum(bj * zj for bj, zj in zip(beta, z))
            p = 1 / (1 + math.exp(-max(-30, min(30, s))))
            r = wi * (yi - p)
            q = wi * p * (1 - p)
            for i in range(d + 1):
                g[i] += r * z[i]
                zi = q * z[i]
                Hi = H[i]
                for j in range(i, d + 1):
                    Hi[j] += zi * z[j]
        for i in range(d + 1):
            for j in range(i):
                H[i][j] = H[j][i]
        for i in range(1, d + 1):
            g[i] -= l2 * beta[i]
            H[i][i] += l2
        step = solve(H, g)
        beta = [b + s for b, s in zip(beta, step)]
        if max(abs(s) for s in step) < 1e-6:
            break
    # back to the raw features
    w_raw = [beta[j + 1] / sd[j] for j in range(d)]
    b_raw = beta[0] - sum(w_raw[j] * mu[j] for j in range(d))
    return b_raw, w_raw, beta


def auc(ps, ys):
    pairs = sorted(zip(ps, ys))
    npos = sum(ys)
    nneg = len(ys) - npos
    if not npos or not nneg:
        return float('nan')
    rank, s = 0, 0.0
    i = 0
    while i < len(pairs):
        j = i
        while j < len(pairs) and pairs[j][0] == pairs[i][0]:
            j += 1
        r = (i + j + 1) / 2
        s += r * sum(1 for k in range(i, j) if pairs[k][1])
        i = j
    return (s - npos * (npos + 1) / 2) / (npos * nneg)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dirs', nargs='+')
    ap.add_argument('--fold', default='all', choices=['even', 'odd', 'all'])
    ap.add_argument('--l2', type=float, default=1.0)
    ap.add_argument('--feat', default='feat.log', help="each scene's feature dump")
    ap.add_argument('--drop', default='', help='feature indices left out, comma-separated')
    a = ap.parse_args()
    dirs = sorted(a.dirs)
    if a.fold != 'all':
        dirs = [d for i, d in enumerate(dirs) if i % 2 == (0 if a.fold == 'even' else 1)]
    rows = []
    for d in dirs:
        rows += load_scene(d, a.feat)
    drop = {int(v) for v in a.drop.split(',') if v}
    keep = [j for j in range(NF) if j not in drop]
    n_of = defaultdict(int)
    for r in rows:
        n_of[r[:3]] += 1
    X = [[r[4][j] for j in keep] for r in rows]
    y = [r[5] for r in rows]
    w = [1.0 / n_of[r[:3]] for r in rows]
    b, wr, beta = fit(X, y, w, a.l2)
    ps = [1 / (1 + math.exp(-(b + sum(wj * xj for wj, xj in zip(wr, x))))) for x in X]
    import sys
    print('# scenes %d, lines %d (runner %d), candidates %d, line AUC %.3f' %
          (len(dirs), len(rows), sum(y), len(n_of), auc(ps, y)), file=sys.stderr)
    for j, k in enumerate(keep):
        print('#  %-16s raw %+7.3f  std %+6.2f' % (NAMES[k], wr[j], beta[j + 1]), file=sys.stderr)
    full = [0.0] * NF
    for j, k in enumerate(keep):
        full[k] = wr[j]
    print('role_lr=1 rw0=%.4f ' % b + ' '.join('rw%d=%.4f' % (k + 1, full[k]) for k in range(NF)))


if __name__ == '__main__':
    main()
