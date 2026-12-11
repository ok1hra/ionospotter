#!/usr/bin/env python3
"""split_datalog.py SESSION OUTROOT [--scp FILE] — a [datalog] session's CW
word dump (words-cw.wtap, one file for every band, + words-<band>.map) into
band-hour directories OUTROOT/<band>-YYYYMMDD-HH/ with words.wtap and
words.wtap.map as ionospotter-callev-replay reads them (and scene.json naming
the MASTER.SCP, for nn/hyp.sh). One pass over the wtap; ids are the session's
own counter, shared by the bands."""
import argparse
import glob
import json
import os
import re
import time


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('session')
    ap.add_argument('outroot')
    ap.add_argument('--scp', required=True)
    a = ap.parse_args()
    where = {}                                    # id → band-hour name
    maps = {}
    for mp in sorted(glob.glob(os.path.join(a.session, 'words-*.map'))):
        m = re.match(r'words-(\d+m)\.map$', os.path.basename(mp))
        if not m:
            continue                              # RTTY's maps
        band = m.group(1)
        with open(mp, 'rb') as f:
            for line in f:
                p = line.split()
                if len(p) != 5:
                    continue
                bh = '%s-%s' % (band, time.strftime('%Y%m%d-%H', time.gmtime(int(p[1]) / 1e6)))
                where[int(p[4])] = bh
                maps.setdefault(bh, []).append(line)
    print('%d words in %d band-hours' % (len(where), len(maps)), flush=True)
    out = {}
    for bh, lines in maps.items():
        d = os.path.join(a.outroot, bh)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, 'words.wtap.map'), 'wb') as f:
            f.writelines(lines)
        with open(os.path.join(d, 'scene.json'), 'w') as f:
            json.dump({'scp': os.path.abspath(a.scp), 'session': os.path.abspath(a.session)}, f)
        out[bh] = open(os.path.join(d, 'words.wtap.tmp'), 'wb', buffering=1 << 20)
    maps.clear()
    n = 0
    with open(os.path.join(a.session, 'words-cw.wtap'), 'rb', buffering=1 << 22) as f:
        for line in f:
            if not line.startswith(b'{"id":'):
                continue
            e = line.find(b',', 6)
            bh = where.get(int(line[6:e]))
            if bh is not None and line.endswith(b'\n'):
                out[bh].write(line)
                n += 1
    for bh, f in out.items():
        f.close()
        d = os.path.join(a.outroot, bh)
        os.replace(os.path.join(d, 'words.wtap.tmp'), os.path.join(d, 'words.wtap'))
    print('%d words written' % n)


if __name__ == '__main__':
    main()
