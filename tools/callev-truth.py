#!/usr/bin/env python3
"""callev-truth.py SCENEDIR SPOTS.jsonl [--json] — the extractor's spots
judged against a synthetic scene's truth (tools/pileup-sim; docs/EXTRACTOR.md,
"Synthetic truth" — Vojta OK1IAK's method).

Every spot ({"w","hz","call",…} from ionospotter-callev-replay --p) is one of:
  ok        a runner, on its frequency (±150 Hz), while it ran there
  held      a real station's call where it was NOT running: a caller (or a
            QSO's other side) spotted as if it called CQ
  bust      no station sent this call; its nearest true call within ±150 Hz
            and ±60 s is kept (edit distance), else "phantom"
  elsewhere a real runner's call, but not where or when it ran
Units: a call × its place (300 Hz) × class — a call respotted every 10 min
counts once. Recall: the runner segments (audible, with a CQ) spotted while
they ran; latency = the first correct spot − the segment's first CQ.
Rates with Clopper–Pearson 95 % one-sided upper bounds. p / pcal calibration
against "the call is a real station's" (ok + held: the call itself is right).
"""
import argparse
import json
import math
import os
from collections import defaultdict

TOL_HZ = 150.0


def lev(a, b):
    if abs(len(a) - len(b)) > 3:
        return 9
    prev = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        cur = [i]
        for j, cb in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (ca != cb)))
        prev = cur
    return prev[-1]


def binom_cdf(k, n, p):
    if p <= 0:
        return 1.0
    if p >= 1:
        return 0.0 if k < n else 1.0
    s, lp, lq = 0.0, math.log(p), math.log1p(-p)
    for i in range(k + 1):
        s += math.exp(math.lgamma(n + 1) - math.lgamma(i + 1) - math.lgamma(n - i + 1) + i * lp + (n - i) * lq)
    return min(1.0, s)


def cp_upper(k, n, alpha=0.05):
    """One-sided Clopper–Pearson upper bound of k/n."""
    if n == 0:
        return float('nan')
    if k >= n:
        return 1.0
    lo, hi = k / n, 1.0
    for _ in range(60):
        mid = (lo + hi) / 2
        if binom_cdf(k, n, mid) > alpha:
            lo = mid
        else:
            hi = mid
    return hi


def load(path):
    with open(path) as f:
        return [json.loads(l) for l in f if l.strip()]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('scene')
    ap.add_argument('spots')
    ap.add_argument('--json', action='store_true')
    ap.add_argument('--list', action='store_true', help='every held/bust/elsewhere spot')
    a = ap.parse_args()
    sc = json.load(open(os.path.join(a.scene, 'scene.json')))
    t0u = sc['start_unix']
    truth = load(os.path.join(a.scene, 'truth.jsonl'))
    segs = load(os.path.join(a.scene, 'segments.jsonl'))
    spots = [s for s in load(a.spots) if s.get('ev') == 'spot' and not s.get('caller')]
    scp = set()
    try:
        with open(sc['scp'], errors='replace') as f:
            scp = {l.strip().upper() for l in f if l.strip() and not l.startswith('#')}
    except OSError:
        pass
    by_call = defaultdict(list)
    for tx in truth:
        by_call[tx['call']].append(tx)
    found = {}
    units = {}
    rows = []
    for s in spots:
        t = s['w'] - t0u
        call, hz = s['call'], s['hz']
        cls, info = None, ''
        for i, g in enumerate(segs):
            if g['call'] == call and abs(hz - g['hz']) <= TOL_HZ and g['t0'] - 5 <= t <= g['t1'] + 120:
                cls = 'ok'
                if i not in found or t < found[i]:
                    found[i] = t
                break
        if cls is None and call in by_call:
            near = [x for x in by_call[call] if abs(hz - x['hz']) <= TOL_HZ and x['t0'] - 30 <= t <= x['t1'] + 600]
            if any(x['role'] in ('caller', 'qso') for x in near) and not any(x['role'] == 'runner' for x in near):
                cls = 'held'
                info = ','.join(sorted({x['role'] for x in near}))
            else:
                cls = 'elsewhere'
        if cls is None:
            cand = [x for x in truth if abs(hz - x['hz']) <= TOL_HZ and x['t0'] - 60 <= t <= x['t1'] + 60]
            best = min(cand, key=lambda x: lev(call, x['call'])) if cand else None
            if best is not None and lev(call, best['call']) <= 3:
                cls, info = 'bust', '%s(%d)' % (best['call'], lev(call, best['call']))
            else:
                cls, info = 'bust', 'phantom'
        key = (cls, call, round(hz / 300.0))
        right_call = cls in ('ok', 'held', 'elsewhere')
        if key not in units:
            units[key] = {'cls': cls, 'call': call, 'hz': hz, 't': t, 'info': info, 'p': s.get('p'),
                          'pcal': s.get('pcal'), 'reads': s.get('reads'), 'right': right_call,
                          'scp': call in scp}
        rows.append((cls, call, hz, t, info, s.get('pcal')))

    # the missed segments: did v4 read the call at all? (the word dump: a
    # word's text or the call reader's FIX, the map's frequency and time)
    words = []
    wp, mp = os.path.join(a.scene, 'words.wtap'), os.path.join(a.scene, 'words.wtap.map')
    if os.path.exists(wp) and os.path.exists(mp):
        where = {}
        with open(mp) as f:
            for l in f:
                x = l.split()
                if len(x) >= 5:
                    where[int(x[4])] = (int(x[1]) / 1e6 - t0u, float(x[3]))
        with open(wp) as f:
            for l in f:
                w = json.loads(l)
                if w.get('id') in where:
                    t, hz = where[w['id']]
                    words.append((t, hz, w.get('w', ''), w.get('fix', '')))
    miss = defaultdict(int)
    for i, g in enumerate(segs):
        if i in found:
            continue
        ws = [w for w in words if abs(w[1] - g['hz']) <= TOL_HZ and g['t0'] - 5 <= w[0] <= g['t1'] + 10]
        if any(w[2] == g['call'] or w[3] == g['call'] for w in ws):
            miss['read'] += 1
        elif any(g['call'] in w[2] for w in ws):
            miss['glued'] += 1
        else:
            miss['never'] += 1
    n_cls = defaultdict(int)
    for u in units.values():
        n_cls[u['cls']] += 1
    judged = n_cls['ok'] + n_cls['held'] + n_cls['bust']
    nseg = len(segs)
    lat = sorted(found[i] - segs[i]['first_cq'] for i in found if segs[i].get('first_cq') is not None)
    med = lat[len(lat) // 2] if lat else float('nan')
    # recall by the runner's SNR
    snr_of = {}
    for tx in truth:
        if tx['role'] == 'runner':
            snr_of[tx['call']] = tx['snr']
    bins = defaultdict(lambda: [0, 0])
    for i, g in enumerate(segs):
        b = int(math.floor(snr_of.get(g['call'], 0) / 5.0) * 5)
        bins[b][1] += 1
        bins[b][0] += i in found
    # calibration of pcal against "the call is right"
    cal = defaultdict(lambda: [0, 0])
    for u in units.values():
        pc = u['pcal']
        if pc is None or (isinstance(pc, float) and math.isnan(pc)):
            continue
        b = min(9, int(pc * 10))
        cal[b][1] += 1
        cal[b][0] += u['right']
    out = {
        'scene': os.path.basename(os.path.normpath(a.scene)), 'spots': len(spots), 'units': len(units),
        'ok': n_cls['ok'], 'held': n_cls['held'], 'bust': n_cls['bust'], 'elsewhere': n_cls['elsewhere'],
        'held_pct': 100.0 * n_cls['held'] / judged if judged else float('nan'),
        'held_ub': 100.0 * cp_upper(n_cls['held'], judged),
        'bust_pct': 100.0 * n_cls['bust'] / judged if judged else float('nan'),
        'bust_ub': 100.0 * cp_upper(n_cls['bust'], judged),
        'segments': nseg, 'found': len(found),
        'recall_pct': 100.0 * len(found) / nseg if nseg else float('nan'),
        'latency_med_s': med,
        'latency_s': lat,
        'found_ids': sorted(found),
        'latency_by_id': {str(i): found[i] - segs[i]['first_cq'] for i in sorted(found) if segs[i].get('first_cq') is not None},
        'missed': dict(miss),
        'held_calls': sorted(u['call'] for u in units.values() if u['cls'] == 'held'),
        'bust_calls': sorted('%s:%s' % (u['call'], u['info']) for u in units.values() if u['cls'] == 'bust'),
        'recall_by_snr': {str(k): v for k, v in sorted(bins.items())},
        'pcal_bins': {'%.1f' % (k / 10): v for k, v in sorted(cal.items())},
        'units_pc': [[u['p'], u['pcal'], int(u['right']), int(u['scp']), u['reads']] for u in units.values()],
    }
    if a.json:
        print(json.dumps(out))
        return
    print('%s: %d spots, %d units — ok %d, held %d (%.1f %%, ≤ %.1f), bust %d (%.1f %%, ≤ %.1f), elsewhere %d'
          % (out['scene'], out['spots'], out['units'], out['ok'], out['held'], out['held_pct'], out['held_ub'],
             out['bust'], out['bust_pct'], out['bust_ub'], out['elsewhere']))
    print('recall %d / %d = %.1f %%, median latency from the first CQ %.1f s'
          % (out['found'], nseg, out['recall_pct'], med))
    print('missed segments: read exactly %d, only glued %d, never read %d'
          % (miss['read'], miss['glued'], miss['never']))
    print('recall by runner SNR (dB in 500 Hz): ' + ', '.join(
        '%s: %d/%d' % (k, v[0], v[1]) for k, v in out['recall_by_snr'].items()))
    if out['pcal_bins']:
        print('pcal → right call: ' + ', '.join('%s: %d/%d' % (k, v[0], v[1]) for k, v in out['pcal_bins'].items()))
    if a.list:
        for u in sorted(units.values(), key=lambda u: u['t']):
            if u['cls'] != 'ok':
                print('  %-9s %-10s %10.1f %6.1f s  %s  pcal %s reads %s scp %s'
                      % (u['cls'], u['call'], u['hz'], u['t'], u['info'], u['pcal'], u['reads'], u['scp']))


if __name__ == '__main__':
    main()
