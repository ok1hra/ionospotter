#!/usr/bin/env python3
"""cal-fit.py --train DIR… [--test DIR…] [--l2 X] — P(call) for the evidence
extractor (callev.c call_feats, knob cal_lr; extractor v2 F2.3), fitted on
synthetic truth (tools/pileup-sim, Vojta OK1IAK's method).

Each scene's cfeat.log (ionospotter-callev-replay with SKIM_CALLEV_CFEAT=1):
"cfe NOW HZ CALL f0 … f8" for a decision's call and its group's best. A line
is labelled 1 when a station sent CALL within 150 Hz and 60 s of NOW (any
role: P(call) says whether the call is right, P(role) whether it runs).
Each (scene, call, track) weighs 1 in all. Prints the knobs
"cal_lr=1 cw0=… cw9=…" and, for --test, the fit's calibration there: log
loss, Brier, ECE over 10 equal-count bins, AUC, and the bins."""
import argparse
import importlib.util
import json
import math
import os
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('rf', os.path.join(HERE, 'role-fit.py'))
rf = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rf)

NF = 9
NAMES = ['dnull/read', 'margin/read', 'ln reads', 'scp', 'len', 'quiet', 'scp*dnull', 'scp*ln reads', 'dnull/10']
TOL, DT = 150.0, 60.0


def load(d):
    sc = json.load(open(os.path.join(d, 'scene.json')))
    t0u = sc['start_unix']
    by = defaultdict(list)
    for l in open(os.path.join(d, 'truth.jsonl')):
        if l.strip():
            x = json.loads(l)
            by[x['call']].append(x)
    rows = []
    for l in open(os.path.join(d, 'cfeat.log')):
        x = l.split()
        if len(x) < 4 + NF:
            continue
        now, hz, call = float(x[1]) - t0u, float(x[2]), x[3]
        f = [float(v) for v in x[4:4 + NF]]
        y = any(abs(hz - t['hz']) <= TOL and t['t0'] - DT <= now <= t['t1'] + DT for t in by.get(call, ()))
        rows.append((os.path.basename(os.path.normpath(d)), call, round(hz / 300.0), f, 1 if y else 0))
    return rows


def weights(rows):
    n = defaultdict(int)
    for r in rows:
        n[r[:3]] += 1
    return [1.0 / n[r[:3]] for r in rows]


def metrics(ps, ys, ws):
    W = sum(ws)
    ll = -sum(w * (math.log(max(p, 1e-9)) if y else math.log(max(1 - p, 1e-9))) for p, y, w in zip(ps, ys, ws)) / W
    br = sum(w * (p - y) ** 2 for p, y, w in zip(ps, ys, ws)) / W
    order = sorted(range(len(ps)), key=lambda i: ps[i])
    bins, ece, cum, k = [], 0.0, 0.0, 0
    target = W / 10
    cur = []
    for i in order:
        cur.append(i)
        cum += ws[i]
        if cum >= target * (k + 1) or i == order[-1]:
            bw = sum(ws[j] for j in cur)
            mp = sum(ws[j] * ps[j] for j in cur) / bw
            my = sum(ws[j] * ys[j] for j in cur) / bw
            bins.append((mp, my, len(cur)))
            ece += bw / W * abs(mp - my)
            cur = []
            k += 1
    return ll, br, ece, rf.auc(ps, ys), bins


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--train', nargs='+', required=True)
    ap.add_argument('--test', nargs='*', default=[])
    ap.add_argument('--l2', type=float, default=1.0)
    a = ap.parse_args()
    tr = [r for d in a.train for r in load(d)]
    X = [r[3] for r in tr]
    y = [r[4] for r in tr]
    w = weights(tr)
    b, wr, beta = rf.fit(X, y, w, a.l2)
    print('# train: %d lines, right %d, candidates %d' % (len(tr), sum(y), len(set(r[:3] for r in tr))), file=sys.stderr)
    for j in range(NF):
        print('#  %-14s raw %+7.3f  std %+6.2f' % (NAMES[j], wr[j], beta[j + 1]), file=sys.stderr)

    def pred(f):
        z = b + sum(wj * fj for wj, fj in zip(wr, f))
        return 1 / (1 + math.exp(-max(-30, min(30, z))))
    for name, rows in (('train', tr), ('test', [r for d in a.test for r in load(d)])):
        if not rows:
            continue
        ps = [pred(r[3]) for r in rows]
        ll, br, ece, au, bins = metrics(ps, [r[4] for r in rows], weights(rows))
        print('# %s: log loss %.3f  Brier %.3f  ECE %.3f  AUC %.3f  right %.1f %%' %
              (name, ll, br, ece, au, 100.0 * sum(r[4] for r in rows) / len(rows)), file=sys.stderr)
        print('#   bins (mean P → share right, n): ' + '  '.join('%.2f→%.2f/%d' % x for x in bins), file=sys.stderr)
    print('cal_lr=1 cw0=%.4f ' % b + ' '.join('cw%d=%.4f' % (j + 1, wr[j]) for j in range(NF)))


if __name__ == '__main__':
    main()
