#!/usr/bin/env python3
"""rtty_referee.py — a band-hour's RTTY spots against RBN (after
skimmer-compare/skimcmp/rtty.py's definitions, simplified):

  recall  RBN RTTY stations (a call RBN spotted in RTTY inside our span and
          hour) we spotted too: same call, |df| <= 1 kHz, within the hour
          ± slack; "strong" = heard by >= 3 RBN spotters.
  bust    our calls no RBN spot (any mode, any band) within ±60 min names
          and MASTER.SCP does not list.
  held    our spot of X at f, t where RBN has another call Y within 0.25 kHz
          and ±120 s (by >= 2 spotters) and no spot of X within 0.5 kHz of f
          ±10 min: a caller spotted on the runner's frequency.

  rtty_referee.py --rbn A.zip [B.zip] --scp master.scp --lo 7002 --hi 7089 [--skip OK1HRA]
                  --t0 UNIX --t1 UNIX (--spots ev.jsonl | --feed feed.txt --start UNIX)
"""
import argparse, bisect, calendar, csv, io, json, re, sys, time, zipfile
from collections import defaultdict


def load_rbn(paths, t0, t1, skip="OK1HRA"):
    """RBN rows (t, khz, call, spotter, mode) of ±1 h around [t0, t1), without the spotters
    starting with skip (this station's own node — CW Skimmer Server on the same antennas in
    the archives of 2026-10…12, IonoSpotter itself since 2026-12-19: a spot of ours must never
    confirm itself). Cached (rbn-cache.pkl beside the zips): 7000–7300 and
    14000–14350 kHz whole, any other band as (t to the minute, call) only — all bust needs
    of it."""
    import os, pickle
    cache = os.path.join(os.path.dirname(os.path.abspath(paths[0])), "rbn-cache.pkl")
    key = ["v3-7-14", "skip=" + skip] + [(p, os.path.getmtime(p)) for p in paths]
    allrows = None
    try:
        with open(cache, "rb") as f:
            ck, allrows = pickle.load(f)
        if ck != key:
            allrows = None
    except (OSError, EOFError, pickle.PickleError, ValueError):
        pass
    if allrows is None:
        band, other = [], set()
        for r in load_rbn_all(paths, skip):
            if 7000 <= r[1] <= 7300 or 14000 <= r[1] <= 14350:
                band.append(r)
            else:
                other.add((int(r[0]) // 60 * 60, r[2]))
        allrows = band + [(t, 0.0, c, "", "") for t, c in other]
        allrows.sort()
        with open(cache + ".tmp", "wb") as f:
            pickle.dump((key, allrows), f, protocol=pickle.HIGHEST_PROTOCOL)
        os.replace(cache + ".tmp", cache)
    return [r for r in allrows if t0 - 3600 <= r[0] <= t1 + 3600]


def load_rbn_all(paths, skip="OK1HRA"):
    t0, t1 = -1e18, 1e18
    skip = (skip or "").upper()
    rows = []
    for p in paths:
        z = zipfile.ZipFile(p)
        name = z.namelist()[0]
        with z.open(name) as f:
            r = csv.reader(io.TextIOWrapper(f, encoding="utf-8", errors="replace"))
            next(r)
            for row in r:
                if len(row) < 13:
                    continue
                try:
                    t = calendar.timegm(time.strptime(row[10], "%Y-%m-%d %H:%M:%S"))
                except ValueError:
                    continue
                if t < t0 - 3600 or t > t1 + 3600:
                    continue
                if skip and row[0].upper().startswith(skip):
                    continue                     # our own node's spot
                rows.append((t, float(row[3]), row[5].upper(), row[0], row[12].strip()))
    rows.sort()
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rbn", nargs="+", required=True)
    ap.add_argument("--scp", required=True)
    ap.add_argument("--lo", type=float, required=True)
    ap.add_argument("--hi", type=float, required=True)
    ap.add_argument("--t0", type=float, required=True)
    ap.add_argument("--t1", type=float, required=True)
    ap.add_argument("--spots")
    ap.add_argument("--feed")
    ap.add_argument("--start", type=float, help="the feed's stream start (unix)")
    ap.add_argument("--slack", type=float, default=300)
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--skip", default="OK1HRA",
                    help="leave out RBN spotters starting with this (our own node; '' = none)")
    a = ap.parse_args()
    scp = {l.strip().upper() for l in open(a.scp, errors="replace") if l.strip() and not l.startswith("#")}
    rbn = load_rbn(a.rbn, a.t0, a.t1, a.skip)
    ours = []                                       # (t, khz, call)
    if a.spots:
        for l in open(a.spots):
            l = l.strip()
            if not l.startswith("{"):
                continue
            d = json.loads(l)
            if d.get("ev") == "spot":
                ours.append((d["w"], d["hz"] / 1000.0, d["call"]))
    if a.feed:
        rx = re.compile(r"^feed: (\S+)\s+([\d.]+) kHz.* t=([\d.]+)")
        for l in open(a.feed):
            m = rx.match(l)
            if m:
                ours.append((a.start + float(m.group(3)), float(m.group(2)), m.group(1)))
    ours = [o for o in ours if a.t0 <= o[0] < a.t1]
    # RBN RTTY stations in our span and hour
    st = defaultdict(lambda: {"spotters": set(), "khz": []})
    for t, khz, call, sp, mode in rbn:
        if mode == "RTTY" and a.t0 <= t < a.t1 and a.lo <= khz <= a.hi:
            st[call]["spotters"].add(sp)
            st[call]["khz"].append(khz)
    seen_any = defaultdict(list)                    # call -> times (any mode/band)
    by_t = []
    for t, khz, call, sp, mode in rbn:
        seen_any[call].append(t)
        by_t.append((t, khz, call, sp))
    tlist = [r[0] for r in by_t]
    our_calls = defaultdict(list)
    for t, khz, call in ours:
        our_calls[call].append((t, khz))

    def hit(call):
        if call not in our_calls:
            return False
        ks = st[call]["khz"]
        return any(any(abs(k - ok) <= 1.0 for k in ks) for _, ok in our_calls[call])

    real = list(st)
    strong = [c for c in real if len(st[c]["spotters"]) >= 3]
    rec = sum(hit(c) for c in real)
    srec = sum(hit(c) for c in strong)
    busts = []
    for call in our_calls:
        ts = seen_any.get(call, [])
        near = any(abs(t - ot) <= 3600 for t in ts for ot, _ in our_calls[call])
        if not near and call not in scp:
            busts.append(call)
    held = []
    for t, khz, call in ours:
        i0 = bisect.bisect_left(tlist, t - 600)
        i1 = bisect.bisect_right(tlist, t + 600)
        own_here = any(by_t[i][2] == call and abs(by_t[i][1] - khz) <= 0.5 for i in range(i0, i1))
        if own_here:
            continue
        j0 = bisect.bisect_left(tlist, t - 120)
        j1 = bisect.bisect_right(tlist, t + 120)
        others = defaultdict(set)
        for i in range(j0, j1):
            if by_t[i][2] != call and abs(by_t[i][1] - khz) <= 0.25:
                others[by_t[i][2]].add(by_t[i][3])
        if any(len(s) >= 2 for s in others.values()):
            held.append(call)
    res = {
        "spots": len(ours), "calls": len(our_calls), "rbn": len(real), "rbn_strong": len(strong),
        "recall": rec, "recall_strong": srec, "busts": len(busts), "held": len(held),
        "bust_calls": sorted(busts), "held_calls": sorted(set(held)),
        "hit": sorted(c for c in real if hit(c)), "missed_strong": sorted(c for c in strong if not hit(c)),
    }
    if a.json:
        print(json.dumps(res))
    else:
        print(f"spots {res['spots']} ({res['calls']} calls) | RBN {len(real)} ({len(strong)} strong) | "
              f"recall {rec} = {100*rec/max(1,len(real)):.1f} %, strong {srec} = {100*srec/max(1,len(strong)):.1f} % | "
              f"busts {len(busts)} {sorted(busts)} | held {len(held)} {sorted(set(held))}")


if __name__ == "__main__":
    main()
