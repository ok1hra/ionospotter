#!/usr/bin/env python3
"""gated-diff.py SPARKGAP_DIR SCP DUMP [PATT3CH] — the Gated Rule's C port (src/engine/gated.c)
against SparkGap's own spot_rule2.py on the very same windows.

DUMP is what the C port judged, written with SKIM_GATED_DUMP=FILE (a replay:
ionospotter-callev-replay --preset gated --scp SCP DIR): a JSON line a window
(bin, key, now, khz, snr, text, db = the words' levels), {"spot": …} for
each spot the port made and {"end": now} after each pass. The same windows go
through GateSpotRule (SparkGap's defaults; its call shapes from PATT3CH as
SparkGap's tracker reads them — '@' a letter, '#' a digit — or, without it,
as the port does then: a MASTER.SCP call a "+" pattern, any other unflagged),
and the two lists of spots must be the same, in order.

SPARKGAP_DIR: a checkout of github.com/hotairfred/SparkGap (spot_rule.py,
spot_rule2.py — pure Python, no other module). Exit 0 = the same spots.
"""
import json
import sys


def main():
    sg, scp_path, dump = sys.argv[1:4]
    sys.path.insert(0, sg)
    import spot_rule2

    scp = set()
    for line in open(scp_path, errors='replace'):
        line = line.strip().upper()
        if line and not line.startswith(('#', '!')):
            scp.add(line)

    def shape(call):
        return 'active' if call in scp else 'rare'

    if len(sys.argv) > 4:                  # sparkgap.py's _load_patt3ch / _matches_patt3ch
        import re
        act, rare = {}, {}
        for line in open(sys.argv[4]):
            line = line.rstrip()
            if len(line) < 2:
                continue
            pat = line[2:].strip()
            if not pat:
                continue
            rx = re.compile('^' + pat.replace('@', '[A-Z]').replace('#', '[0-9]') + '$')
            (act if line[0] == '+' else rare).setdefault(len(pat), []).append(rx)

        def shape(call):  # noqa: F811
            n = len(call)
            if any(rx.match(call) for rx in act.get(n, [])):
                return 'active'
            if any(rx.match(call) for rx in rare.get(n, [])):
                return 'rare'
            return None

    rule = spot_rule2.GateSpotRule(shape)
    py, c = [], []
    for line in open(dump):
        r = json.loads(line)
        if 'spot' in r:
            c.append((r['spot'], round(r['khz'], 3), round(r['now'], 1)))
        elif 'end' in r:
            for call, khz in rule.end_pass():
                py.append((call, round(khz, 3), round(r['end'], 1)))
        else:
            w = rule.window_id(r['bin'], r['key'], r['now'])
            db = [None if v is None else v for v in r['db']]
            rule.feed(w, r['khz'], r['text'], r['now'], snr=r['snr'], word_snr=db)
    same = py == c
    print(f'spots: SparkGap {len(py)}, port {len(c)}, {"the same" if same else "DIFFERENT"}')
    if not same:
        ps, cs = set(py), set(c)
        for x in sorted(ps - cs, key=lambda v: v[2])[:20]:
            print('  only SparkGap', x)
        for x in sorted(cs - ps, key=lambda v: v[2])[:20]:
            print('  only the port', x)
    return 0 if same else 1


if __name__ == '__main__':
    sys.exit(main())
