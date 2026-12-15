#!/usr/bin/env python3
"""scoreset.py SETNAME VARIANT_DIR... — extract-bench's scorefull.py (compare's
analysis, L = the variant's spots, R = W) on the band-hours of one set of
/var/tmp/extract/sets*.txt only (e.g. hold2, the locked test)."""
import calendar, glob, os, sys, time
sys.path.insert(0, "/var/tmp/extract")
import score as S
from skimcmp.config import Config
from skimcmp.stats import recall_block, bust_block, held_block, latency_block

FULL = "/mnt/sda/skimmer-cqww2026/extract-full"


def meta(p):
    d = {}
    for line in open(p):
        if ":" in line:
            k, v = line.split(":", 1)
            d[k.strip()] = v.strip()
    return d


def main():
    name, dirs = sys.argv[1], sys.argv[2:]
    want = set()
    for f in glob.glob("/var/tmp/extract/sets*.txt"):
        for line in open(f):
            s, band, h = line.split()
            if s == name:
                want.add((band, calendar.timegm(time.strptime(h, "%Y%m%d-%H"))))
    W = []
    for d in sorted(glob.glob(f"{FULL}/*/")):
        if not os.path.exists(d + "done"):
            continue
        m = meta(d + "in.cf32.meta")
        band = os.path.basename(d.rstrip("/")).split("-")[0]
        t0 = float(m["start_unix"])
        if (band, int(t0 // 3600) * 3600) in want:
            W.append((band, t0 + 120, t0 + float(m["duration_s"])))
    print(f"set {name}: {len(W)} pieces, {sum(z - a for _, a, z in W) / 3600:.1f} band-hours")
    cfg = Config(os.path.join(S.CMP, "compare.ini"))
    for d in dirs:
        A = S.analyse(cfg, d)
        evs = [e for e in A.events if any(e["band"] == b and a <= e["t0"] < z for b, a, z in W)]
        rec, bust, held = recall_block(evs), bust_block(evs), held_block(evs)
        print(f"== {d}: recall L {S.pct(rec['L'])} R {S.pct(rec['R'])} (n {rec['n']})  bust L {S.pct(bust['L'])} "
              f"R {S.pct(bust['R'])}  held L {S.pct(held['L'])} ({held['L']['k']}/{held['L']['n']}) "
              f"R {S.pct(held['R'])} ({held['R']['k']}/{held['R']['n']})")


if __name__ == "__main__":
    main()
