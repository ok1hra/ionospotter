#!/usr/bin/env python3
"""realism.py --scp MASTER.SCP REAL_DIR… -- SIM_DIR… — is the synthetic air
like the real one? (tools/pileup-sim/README.md, "Is it like the air?")

For each word dump (a dir with words.wtap: CW v4's or DeepRTTY's) the share
of CLEAN words — a MASTER.SCP call (its text or the call reader's FIX) or a
contest word (CQ TEST 5NN 599 TU DE QRZ AGN K BK R) — by the word's SNR
(lvl − flo, the extractor's own, 5-dB bins), the real dumps against the
synthetic ones. A synthetic set whose curve sits on the real one decodes
like the air at each SNR; one far above is too easy.
"""
import argparse
import json
import math
import os
import sys
from collections import defaultdict

WORDS = {'CQ', 'TEST', '5NN', '599', 'TU', 'DE', 'QRZ', 'QRZ?', 'AGN', 'K', 'BK', 'R', 'CWT', 'PSE', 'KN'}


def curve(dirs, scp):
    bins = defaultdict(lambda: [0, 0])
    for d in dirs:
        p = os.path.join(d, 'words.wtap')
        if not os.path.exists(p):
            continue
        with open(p) as f:
            for line in f:
                try:
                    w = json.loads(line)
                except ValueError:
                    continue
                lvl, flo = w.get('lvl'), w.get('flo')
                if lvl is None or flo is None:
                    continue
                snr = lvl - flo
                b = int(math.floor(snr / 5.0) * 5)
                txt, fix = w.get('w', ''), w.get('fix', '')
                clean = txt in WORDS or txt in scp or (fix and fix in scp)
                bins[b][1] += 1
                bins[b][0] += bool(clean)
    return bins


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--scp', required=True)
    ap.add_argument('dirs', nargs='+', help='real dirs, then -- and the synthetic ones')
    a = ap.parse_args()
    if '--' in sys.argv:
        i = sys.argv.index('--')
        real = [x for x in sys.argv[1:i] if not x.startswith('--') and x != a.scp]
        sim = sys.argv[i + 1:]
    else:
        real, sim = a.dirs, []
    with open(a.scp, errors='replace') as f:
        scp = {l.strip().upper() for l in f if l.strip() and not l.startswith('#')}
    r, s = curve(real, scp), curve(sim, scp)
    print('%6s %18s %18s' % ('SNR dB', 'real clean/words', 'synthetic'))
    for b in sorted(set(r) | set(s)):
        def cell(x):
            c, n = x.get(b, [0, 0])
            return '%5.1f %% of %6d' % (100.0 * c / n, n) if n else '%18s' % '–'
        print('%6d %18s %18s' % (b, cell(r), cell(s)))


if __name__ == '__main__':
    main()
