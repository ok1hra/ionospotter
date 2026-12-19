#!/usr/bin/env python3
"""How sure the evidence extractor is of a call (callev.c p / pcal) against RBN.

tools/callev-cal.py RBN.zip BAND SPOTS.p GRP.txt [--skip OK1HRA]

  SPOTS.p  ionospotter-callev-replay --p DIR > SPOTS.p
  GRP.txt  SKIM_CALLEV_GROUPS=1 ionospotter-callev-replay … 2> GRP.txt (its "grp" lines)
  RBN.zip  RBN's raw archive of the day (data.reversebeacon.net/rbn_history/YYYYMMDD.zip)
  --skip   RBN spotters starting with it are left out (default OK1HRA, this station's own
           node — CW Skimmer Server on the same antennas in the archives of 2026-10…12,
           IonoSpotter itself since 2026-12-19: a spot of ours must never confirm itself;
           '' = none)

Truth for a call heard at (t, hz):
  exact = RBN spotted that exact call on BAND within 1.0 kHz and 30 min
  day   = RBN spotted that exact call anywhere (any band) that UTC day
  bust  = not 'day', and RBN has a call within 2 edits on BAND within 0.5 kHz, 10 min
Calibration uses right = day (a real call on the air that day); unknowns
(not day, no near call) are counted as wrong in 'day' and shown apart.
"""
import csv, io, sys, zipfile, bisect
from datetime import datetime, timezone
import json

def lev(a, b):
    if abs(len(a) - len(b)) > 2: return 9
    d = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        p, d[0] = d[0], i
        for j, cb in enumerate(b, 1):
            p, d[j] = d[j], min(d[j] + 1, d[j - 1] + 1, p + (ca != cb))
    return d[-1]

args = sys.argv[1:]
SKIP = 'OK1HRA'
if '--skip' in args:
    i = args.index('--skip')
    SKIP = args[i + 1]
    del args[i:i + 2]
SKIP = SKIP.upper()
zp, band, spf, grf = args[:4]
calls_day = set()
on_band = []          # (t, khz, call)
with zipfile.ZipFile(zp) as z:
    name = z.namelist()[0]
    with z.open(name) as f:
        for r in csv.DictReader(io.TextIOWrapper(f, 'utf-8', errors='replace')):
            if not r.get('dx') or not r.get('date'): continue
            if SKIP and r.get('callsign', '').upper().startswith(SKIP): continue   # our own node
            c = r['dx'].upper()
            calls_day.add(c)
            if r['band'] == band and r.get('tx_mode', 'CW') == 'CW':
                t = datetime.strptime(r['date'], '%Y-%m-%d %H:%M:%S').replace(tzinfo=timezone.utc).timestamp()
                on_band.append((t, float(r['freq']), c))
on_band.sort()
ts = [x[0] for x in on_band]

def near(t, khz, dt, df):
    i = bisect.bisect_left(ts, t - dt)
    j = bisect.bisect_right(ts, t + dt)
    return [x for x in on_band[i:j] if abs(x[1] - khz) <= df]

def judge(t, hz, call):
    khz = hz / 1000.0
    ex = any(x[2] == call for x in near(t, khz, 1800, 1.0))
    day = call in calls_day
    bust = False
    if not day:
        bust = any(x[2] != call and lev(x[2], call) <= 2 for x in near(t, khz, 600, 0.5))
    return ex, day, bust

BINS = [0, .1, .2, .3, .4, .5, .6, .7, .8, .9, .95, .99, 1.0001]

def table(rows, key, title):
    print(f"\n{title}  (by {key})")
    print(f"{'bin':>11} {'n':>6} {'mean':>6} {'day%':>6} {'exact%':>7} {'bust%':>6} {'unk%':>6}")
    tot = [0, 0.0, 0, 0, 0]
    brier = 0.0; nn = 0
    for a, b in zip(BINS, BINS[1:]):
        sel = [r for r in rows if r[key] is not None and a <= r[key] < b]
        if not sel: continue
        n = len(sel)
        m = sum(r[key] for r in sel) / n
        d = sum(r['day'] for r in sel); e = sum(r['ex'] for r in sel); bu = sum(r['bust'] for r in sel)
        u = n - d - bu
        print(f"{a:4.2f}-{min(b,1):4.2f} {n:6d} {m:6.3f} {100*d/n:6.1f} {100*e/n:7.1f} {100*bu/n:6.1f} {100*u/n:6.1f}")
    for r in rows:
        if r[key] is None: continue
        brier += (r[key] - r['day']) ** 2; nn += 1
    ece = 0.0
    for a, b in zip(BINS, BINS[1:]):
        sel = [r for r in rows if r[key] is not None and a <= r[key] < b]
        if sel:
            ece += len(sel) / nn * abs(sum(r[key] for r in sel) / len(sel) - sum(r['day'] for r in sel) / len(sel))
    # only the decided ones: day or bust (drop unknowns)
    dec = [r for r in rows if r[key] is not None and (r['day'] or r['bust'])]
    ece2 = 0.0
    for a, b in zip(BINS, BINS[1:]):
        sel = [r for r in dec if a <= r[key] < b]
        if sel:
            ece2 += len(sel) / len(dec) * abs(sum(r[key] for r in sel) / len(sel) - sum(r['day'] for r in sel) / len(sel))
    print(f"  n={nn}  Brier={brier/max(nn,1):.3f}  ECE(day)={ece:.3f}  ECE(day vs bust, unknowns out, n={len(dec)})={ece2:.3f}")

spots = []
for ln in open(spf):
    s = json.loads(ln)
    ex, day, bust = judge(s['w'], s['hz'], s['call'])
    spots.append(dict(call=s['call'], p=s.get('p'), pcal=s.get('pcal'), reads=s.get('reads'), ex=ex, day=day, bust=bust))

grp = []
last = {}
for ln in open(grf):
    if not ln.startswith('grp '): continue
    _, t, hz, gid, tok, best, p, pc, reads, margin, scp = ln.split()
    ex, day, bust = judge(float(t), float(hz), best)
    r = dict(call=best, p=float(p), pcal=float(pc), reads=int(reads), scp=int(scp), ex=ex, day=day, bust=bust)
    grp.append(r)
    last[(round(float(hz) / 200), gid)] = r     # a group's last state (track ~ 200 Hz)

print(f"RBN {band}: {len(on_band)} spots, {len(calls_day)} calls that day")
print(f"\n=== SPOTS ({len(spots)}) ===")
table(spots, 'pcal', 'spots')
table(spots, 'p', 'spots')
print("  spots not confirmed by RBN that day:", ", ".join(f"{s['call']}({s['pcal']:.2f})" for s in spots if not s['day'] and s['pcal'] is not None))
print(f"\n=== GROUP UPDATES ({len(grp)}) ===")
table(grp, 'pcal', 'every update')
table(grp, 'p', 'every update')
for scp in (1, 0):
    table([r for r in grp if r['scp'] == scp], 'pcal', f"every update, SCP={scp}")
gl = list(last.values())
print(f"\n=== GROUPS, LAST STATE ({len(gl)}) ===")
table(gl, 'pcal', 'last state')
print("\nby reads (every update): reads  n  mean pcal  day%")
for k in (1, 2, 3, 4, 6, 10):
    sel = [r for r in grp if (r['reads'] == k if k < 4 else (k <= r['reads'] < (6 if k == 4 else 10 if k == 6 else 999)))]
    for scp in (1, 0):
        s2 = [r for r in sel if r['scp'] == scp]
        if s2:
            print(f"  {k:>3}{'+' if k>=4 else ' '} SCP={scp} {len(s2):6d} {sum(r['pcal'] for r in s2)/len(s2):6.3f} {100*sum(r['day'] for r in s2)/len(s2):6.1f}")
