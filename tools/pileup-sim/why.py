#!/usr/bin/env python3
"""why.py SCENEDIR… [--preset P] [--knob K=V …] [--late S] — why the
extractor missed a runner or spotted it late: callev-replay with
SKIM_CALLEV_WHY=1 on each scene's word dump, its reasons ("why <t> <call>
<reason> <own> <caller>") for every runner segment's call on its frequency —
a missed segment's all, a late one's (first spot − first CQ > --late s)
before its spot — summed by kind. Also how v4 read the missed ones (exactly,
only glued, never)."""
import argparse
import json
import os
import subprocess
import sys
from collections import Counter, defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.environ.get('BUILD', os.path.join(HERE, '..', '..', 'builddir'))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dirs', nargs='+')
    ap.add_argument('--preset', default='balanced')
    ap.add_argument('--knob', action='append', default=[])
    ap.add_argument('--late', type=float, default=30.0)
    ap.add_argument('-v', action='store_true', help='every segment')
    a = ap.parse_args()
    miss = defaultdict(Counter)
    late = defaultdict(Counter)
    nmiss, nlate, nfound = Counter(), Counter(), Counter()
    for d in a.dirs:
        sc = json.load(open(os.path.join(d, 'scene.json')))
        t0u = sc['start_unix']
        kind = os.path.basename(os.path.normpath(d)).rsplit('-', 1)[0]
        cmd = [os.path.join(BUILD, 'ionospotter-callev-replay'), '--preset', a.preset, '--scp', sc['scp'], '--p']
        for k in a.knob:
            cmd += ['--knob', k]
        env = dict(os.environ, SKIM_CALLEV_WHY='1')
        r = subprocess.run(cmd + [d], capture_output=True, text=True, env=env)
        spots = [json.loads(l) for l in r.stdout.splitlines() if l.startswith('{')]
        turns = []                       # (t, hz) of the last turn line, for a why's place
        whys = []
        for l in r.stderr.splitlines():
            x = l.split()
            if not x:
                continue
            if x[0] == 'turn' and len(x) >= 3:
                turns.append((float(x[1]) - t0u, float(x[2])))
            elif x[0] == 'why' and len(x) >= 4 and turns:
                whys.append((float(x[1]) - t0u, turns[-1][1], x[2], x[3]))
        segs = [json.loads(l) for l in open(os.path.join(d, 'segments.jsonl'))]
        for g in segs:
            fq = g.get('first_cq')
            sp = [s['w'] - t0u for s in spots
                  if s['call'] == g['call'] and abs(s['hz'] - g['hz']) <= 150 and g['t0'] - 5 <= s['w'] - t0u <= g['t1'] + 120]
            first = min(sp) if sp else None
            ws = [w for w in whys if w[2] == g['call'] and abs(w[1] - g['hz']) <= 150 and g['t0'] - 5 <= w[0] <= g['t1'] + 120]
            if first is None:
                nmiss[kind] += 1
                c = Counter(w[3] for w in ws) or Counter({'(no read on its track)': 1})
                for k in c:
                    miss[kind][k] += 1           # a segment once a reason
                if a.v:
                    print('MISS', d, g['call'], round(g['hz']), dict(c))
            else:
                nfound[kind] += 1
                if fq is not None and first - fq > a.late:
                    nlate[kind] += 1
                    c = Counter(w[3] for w in ws if w[0] < first) or Counter({'(none)': 1})
                    for k in c:
                        late[kind][k] += 1
                    if a.v:
                        print('LATE %5.0f s' % (first - fq), d, g['call'], round(g['hz']), dict(c))
    for k in sorted(set(nmiss) | set(nfound)):
        print('%-9s missed %3d: %s' % (k, nmiss[k], ', '.join('%s %d' % kv for kv in miss[k].most_common())))
        print('%-9s late   %3d of %d found: %s' % ('', nlate[k], nfound[k], ', '.join('%s %d' % kv for kv in late[k].most_common())))


if __name__ == '__main__':
    main()
