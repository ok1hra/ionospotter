#!/usr/bin/env python3
"""randset.py OUTDIR N [--seed S] — N synthetic scenes with their parameters
drawn around the pilot closest to real air (F1's pilot-c7: 96 kHz, short-lived
runners, busy pileups mostly not heard, mild channels), so a set covers a
spread of densities instead of one point: ~3/4 busy contest, ~1/8 a quiet
contest band, ~1/8 CWT. Writes the scenes (scene.py) and OUTDIR/params.tsv;
run them with run.sh and nn/hyp.sh."""
import argparse
import os
import random
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SCENE = os.path.join(HERE, '..', 'scene.py')
CQWW_LEN = '3:.03,4:.57,5:.27,6:.13'


def draw(rng):
    u = rng.random()
    kind = 'busy' if u < 0.75 else ('quiet' if u < 0.875 else 'cwt')
    presets = rng.choice(['direct,ccir-good,ccir-good,midlat-quiet', 'direct,ccir-good',
                          'ccir-good,ccir-good,midlat-quiet', 'direct,ccir-good,midlat-quiet,ccir-moderate'])
    p = ['--kind', 'cwt' if kind == 'cwt' else 'contest', '--dur', '1800', '--rate', '96000',
         '--spacing', '300', '--caller-snr=-15:0',
         '--snr=%d:%d' % (rng.randint(-2, 5), rng.randint(34, 45)),
         '--presets', presets, '--nonscp', '%.2f' % rng.uniform(0.04, 0.2),
         '--junk', str(rng.randint(10, 40)), '--hoppers', str(rng.randint(3, 10)),
         '--hop-every', str(rng.randint(150, 400)),
         '--audible', '%.2f' % rng.uniform(0.08, 0.3), '--pile', '%.2f' % rng.uniform(0.2, 0.8)]
    g0 = rng.uniform(0, 4)
    p += ['--qso-gap', '%.1f:%.1f' % (g0, g0 + rng.uniform(4, 16))]
    if kind == 'busy':
        p += ['--runs', str(rng.randint(40, 90)), '--activity', '%.2f' % rng.uniform(0.3, 0.9),
              '--runner-life', '60:%d' % rng.randint(600, 1800), '--runner-gap', '10:%d' % rng.randint(120, 400),
              '--call-len', CQWW_LEN]
    elif kind == 'quiet':
        p += ['--runs', str(rng.randint(6, 20)), '--activity', '%.2f' % rng.uniform(0.15, 0.5),
              '--runner-life', '300:2400', '--runner-gap', '60:1200']
    else:
        p += ['--runs', str(rng.randint(10, 30)), '--activity', '%.2f' % rng.uniform(0.3, 0.8),
              '--runner-life', '120:1800', '--runner-gap', '30:600']
    return kind, p


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('outdir')
    ap.add_argument('n', type=int)
    ap.add_argument('--seed', type=int, default=9500)
    a = ap.parse_args()
    os.makedirs(a.outdir, exist_ok=True)
    rng = random.Random(a.seed)
    with open(os.path.join(a.outdir, 'params.tsv'), 'a') as f:
        for i in range(a.n):
            kind, p = draw(rng)
            name = 'r-%d' % (a.seed + i)
            d = os.path.join(a.outdir, name)
            subprocess.run([sys.executable, SCENE, d, '--seed', str(a.seed + i)] + p, check=True)
            f.write('%s\t%s\t%s\n' % (name, kind, ' '.join(p)))
            print(name, kind, flush=True)


if __name__ == '__main__':
    main()
