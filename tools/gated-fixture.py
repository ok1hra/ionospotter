#!/usr/bin/env python3
"""gated-fixture.py SPARKGAP_DIR SCP DUMP OUTDIR [PASSES] — the "gated" gate's
inputs: the first PASSES passes (default 120) of a SKIM_GATED_DUMP (see
tools/gated-diff.py) as OUTDIR/windows.tsv, the MASTER.SCP calls their texts
hold as OUTDIR/scp.txt, and what SparkGap's own spot_rule2.py spots on
exactly these windows as OUTDIR/expected.tsv — the C port (src/engine/gated.c)
must spot the same (src/gated_test.c).

windows.tsv: "W bin key now khz snr text db,db,…" (an empty level "n") and
"E now" after each pass; expected.tsv: "call khz now" a spot.
Run with python3 -I; SPARKGAP_DIR = a checkout of github.com/hotairfred/SparkGap.
"""
import json
import os
import sys


def main():
    sg, scp_path, dump, out = sys.argv[1:5]
    passes = int(sys.argv[5]) if len(sys.argv) > 5 else 120
    sys.path.insert(0, sg)
    import spot_rule2

    rows, n = [], 0
    for line in open(dump):
        r = json.loads(line)
        if 'spot' in r:
            continue
        if 'end' in r:
            rows.append(('E', round(r['end'], 3)))
            n += 1
            if n >= passes:
                break
            continue
        db = [None if v is None else round(v, 1) for v in r['db']]
        rows.append(('W', r['bin'], r['key'], round(r['now'], 3), round(r['khz'], 4),
                     None if r['snr'] is None else round(r['snr'], 2), r['text'], db))

    text = ' '.join(r[6] for r in rows if r[0] == 'W')
    scp = set()
    for line in open(scp_path, errors='replace'):
        c = line.strip().upper()
        if c and not c.startswith(('#', '!')) and c in text:
            scp.add(c)

    def shape(call):
        return 'active' if call in scp else 'rare'

    rule = spot_rule2.GateSpotRule(shape)
    spots = []
    for r in rows:
        if r[0] == 'E':
            for call, khz in rule.end_pass():
                spots.append((call, khz, r[1]))
        else:
            _, b, key, now, khz, snr, t, db = r
            rule.feed(rule.window_id(b, key, now), khz, t, now, snr=snr, word_snr=db)

    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, 'windows.tsv'), 'w') as f:
        f.write('# the Gated Rule gate\'s windows (tools/gated-fixture.py)\n')
        for r in rows:
            if r[0] == 'E':
                f.write(f'E\t{r[1]:.3f}\n')
            else:
                _, b, key, now, khz, snr, t, db = r
                dbs = ','.join('n' if v is None else f'{v:.1f}' for v in db)
                f.write(f'W\t{b}\t{key}\t{now:.3f}\t{khz:.4f}\t{"n" if snr is None else f"{snr:.2f}"}\t{t}\t{dbs}\n')
    with open(os.path.join(out, 'scp.txt'), 'w') as f:
        f.write('# MASTER.SCP calls in the gate\'s windows\n')
        for c in sorted(scp):
            f.write(c + '\n')
    with open(os.path.join(out, 'expected.tsv'), 'w') as f:
        f.write('# SparkGap spot_rule2.GateSpotRule on windows.tsv: call, kHz, pass\n')
        for call, khz, t in spots:
            f.write(f'{call}\t{khz:.4f}\t{t:.3f}\n')
    print(f'{n} passes, {sum(1 for r in rows if r[0] == "W")} windows, {len(scp)} SCP calls, {len(spots)} spots')


if __name__ == '__main__':
    main()
