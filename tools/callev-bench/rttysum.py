#!/usr/bin/env python3
"""rttysum.py DIR… — rttyrun.sh's runs side by side: recall of RBN's RTTY
stations (all / strong = heard by ≥ 3 RBN spotters), held (a caller spotted on
the runner's frequency, of our spots) and busts, over the dev hours and the two
holdout sets (docs/EXTRACTOR.md, "RTTY": choose on dev only)."""
import json
import os
import sys
from collections import defaultdict

SETS = {'dev': [0, 2, 4, 6, 8, 10], 'hold1': [1, 5, 9, 12], 'hold2': [3, 7, 11], 'all': list(range(13))}


def main():
    runs = []
    for d in sys.argv[1:]:
        rows = [json.loads(l) for l in open(os.path.join(d, 'score.jsonl')) if l.strip()]
        runs.append((os.path.basename(os.path.normpath(d)), rows))
    for name, hs in SETS.items():
        print('== %s %s' % (name, hs))
        for run, rows in runs:
            s = defaultdict(int)
            bc = []
            for x in rows:
                if x['h'] in hs:
                    for f in ('spots', 'rbn', 'rbn_strong', 'recall', 'recall_strong', 'busts', 'held'):
                        s[f] += x['r'][f]
                    bc += x['r']['bust_calls']
            print('  %-12s recall %5.1f %% (%d/%d)  strong %5.1f %% (%d/%d)  held %5.1f %% (%d/%d)  busts %d %s'
                  % (run, 100.0 * s['recall'] / max(1, s['rbn']), s['recall'], s['rbn'],
                     100.0 * s['recall_strong'] / max(1, s['rbn_strong']), s['recall_strong'], s['rbn_strong'],
                     100.0 * s['held'] / max(1, s['spots']), s['held'], s['spots'], s['busts'], bc[:6]))


if __name__ == '__main__':
    main()
