#!/usr/bin/env python3
"""The truth bench's tables (docs/PHASING.md, "The truth bench").

    tools/phase-truth-sum.py OUTDIR [OUTDIR2 …] [--losers [dB]] [--all]

Each OUTDIR is a run of tools/phase-truth-bench.sh (its all.truth). Several
runs are compared on the SAME transmissions: the CW transmissions that the
FIRST run's decoder held (so a run that decodes less is not judged on an
easier set), the better antenna 3 to 32 dB over the noise in the channel.
A transmission is found by its keying on the two antennas alone (the truth
tool's mask E), so it is the same in every run of the same pairs.

  g_y      the combiner's output over the better single antenna, dB — the
           number phasing is for. Clamped to ±10 dB in the mean.
  g_mrc    what one fixed MRC weight for the whole transmission would give
           (what there was to gain without a null)

--losers [dB]   list the first run's transmissions under dB (default −1)
--all           also the keyed things no decoder held (mostly broadband
                noise pulses — see PHASING.md), by their keying
"""
import collections
import math
import statistics
import sys

NAN = float('nan')

# The CW parts of the bands (Hz): a transmission elsewhere is a digital mode's.
CW_SEG = [(1810e3, 1838e3), (3500e3, 3570e3), (5351e3, 5354e3), (7000e3, 7040e3), (10100e3, 10130e3),
          (14000e3, 14070e3), (18068e3, 18095e3), (21000e3, 21070e3), (24890e3, 24915e3),
          (28000e3, 28070e3), (50000e3, 50100e3)]
BANDS = [(1.8e6, 2e6, '160m'), (3.5e6, 3.8e6, '80m'), (5.2e6, 5.5e6, '60m'), (7e6, 7.3e6, '40m'),
         (10.1e6, 10.15e6, '30m'), (14e6, 14.35e6, '20m'), (18e6, 18.2e6, '17m'), (21e6, 21.45e6, '15m'),
         (24.8e6, 25e6, '12m'), (28e6, 29.7e6, '10m'), (50e6, 54e6, '6m')]


def num(s):
    try:
        return float(s)
    except ValueError:
        return NAN


def load(path):
    """The T (a transmission) and S (a station report) lines of a run."""
    T, S = [], []
    with open(path + '/all.truth') as fh:
        for line in fh:
            f = line.rstrip('\n').split('\t')
            if f[0] == 'T' and len(f) >= 36:
                T.append(dict(
                    pair=f[1], kind=f[2], chan=int(f[3]), hz=num(f[4]), t0=num(f[5]), t1=num(f[6]),
                    mark=num(f[7]), a=num(f[8]), b=num(f[9]), y=num(f[10]), gy=num(f[11]), gmrc=num(f[12]),
                    gopt=num(f[13]), ab=num(f[14]), share=num(f[15]), coh=num(f[16]),
                    meas=f[18], single=f[19], l2=f[20], how=f[21], mgain=num(f[25]), mab=num(f[26]),
                    steered=f[35], nel=int(f[36]) if len(f) > 36 else 0,
                    elmed=num(f[37]) if len(f) > 37 else NAN, elmax=num(f[38]) if len(f) > 38 else NAN,
                    wchg=num(f[39]) if len(f) > 39 else NAN))
            elif f[0] == 'S' and len(f) >= 25:
                S.append(dict(
                    pair=f[1], call=f[5], gain=num(f[8]), ab=num(f[9]), share=num(f[10]), held=f[11],
                    meas=f[12], how=f[13], has=f[15] != '-', ta=num(f[17]), tb=num(f[18]), tg=num(f[20]),
                    tab=num(f[21]), tshare=num(f[22])))
    return T, S


def key(t):
    return (t['pair'], t['chan'], round(t['t0'], 1), round(t['t1'], 1))


def in_cw(t):
    return any(lo <= t['hz'] <= hi for lo, hi in CW_SEG)


def band_of(t):
    for lo, hi, name in BANDS:
        if lo <= t['hz'] <= hi:
            return name
    return '?'


def best(t):
    return max(t['a'], t['b'])


def held(T):
    """The mask-E transmissions in the CW parts that the decoder judged for half their time or more."""
    D = collections.defaultdict(list)
    for t in T:
        if t['kind'] == 'D':
            D[(t['pair'], t['chan'])].append((t['t0'], t['t1']))
    out = []
    for t in T:
        if t['kind'] != 'E' or not in_cw(t):
            continue
        ov = sum(max(0.0, min(b, t['t1']) - max(a, t['t0'])) for a, b in D.get((t['pair'], t['chan']), ()))
        if ov >= 0.5 * (t['t1'] - t['t0']):
            out.append(t)
    return out


def cw_keyed(t):
    """Keyed as CW is: several short elements, none long."""
    return t['nel'] >= 4 and 30 <= t['elmed'] <= 200 and t['elmax'] < 600


def clean(x):
    return [v for v in x if v == v]


def med(x):
    x = clean(x)
    return statistics.median(x) if x else NAN


def mean(x):
    x = clean(x)
    return statistics.mean(x) if x else NAN


def share(x, f):
    x = clean(x)
    return 100.0 * sum(1 for v in x if f(v)) / len(x) if x else NAN


def p90(x):
    x = sorted(clean(x))
    return x[int(0.9 * len(x))] if x else NAN


def clamp(v):
    return max(-10.0, min(10.0, v))


def main():
    args = sys.argv[1:]
    losers = None
    if '--losers' in args:
        i = args.index('--losers')
        losers = -1.0
        if i + 1 < len(args):
            try:
                losers = float(args[i + 1])
                del args[i + 1]
            except ValueError:
                pass
        del args[i]
    show_all = '--all' in args
    args = [a for a in args if a != '--all']
    if not args:
        print(__doc__)
        return 2
    runs = [(a.rstrip('/').split('/')[-1], *load(a)) for a in args]

    name0, T0, _ = runs[0]
    ref = {key(t): t for t in held(T0) if 3 <= best(t) < 32}
    E = [{key(t): t for t in T if t['kind'] == 'E' and key(t) in ref} for _, T, _ in runs]

    print(f'{len(ref)} CW transmissions the decoder of "{name0}" held (the better antenna 3..32 dB), '
          f'of {sum(1 for t in T0 if t["kind"] == "E")} keyed things\n')
    print('the output over the better single antenna (g_y, dB)')
    print('%-22s %5s %7s %7s %8s %8s %8s %8s' % ('run', 'n', 'median', 'mean', '< -0.5', '< -1', '< -3', '> +1'))
    for (name, _, _), e in zip(runs, E):
        g = [clamp(e[k]['gy']) for k in ref if k in e]
        print('%-22s %5d %+7.2f %+7.2f %7.1f%% %7.1f%% %7.1f%% %7.1f%%' % (
            name[:22], len(g), med(g), mean(g), share(g, lambda v: v < -0.5), share(g, lambda v: v < -1),
            share(g, lambda v: v < -3), share(g, lambda v: v > 1)))
    print('%-22s %5d %+7.2f   (one fixed MRC weight a transmission: what there was to gain)\n' % (
        'oracle MRC', len(ref), med([t['gmrc'] for t in ref.values()])))

    # by class: median / share losing 0.5 dB or more, a column a run
    classes = [('all', lambda t: True)]
    classes += [('%d..%d dB' % (lo, hi), (lambda lo, hi: lambda t: lo <= best(t) < hi)(lo, hi))
                for lo, hi in ((3, 10), (10, 20), (20, 32))]
    classes += [('|B-A| %s' % n, (lambda lo, hi: lambda t: lo <= abs(t['ab']) < hi)(lo, hi))
                for n, lo, hi in (('< 1', 0, 1), ('1..3', 1, 3), ('3..6', 3, 6), ('6..10', 6, 10), ('> 10', 10, 999))]
    seen = sorted(set(band_of(t) for t in ref.values()), key=lambda s: -int(s.rstrip('m')) if s != '?' else 0)
    classes += [(b, (lambda b: lambda t: band_of(t) == b)(b)) for b in seen]
    classes += [('marks %s' % n, (lambda lo, hi: lambda t: lo <= t['mark'] < hi)(lo, hi))
                for n, lo, hi in (('< 1 s', 0, 1), ('1..3 s', 1, 3), ('3..8 s', 3, 8), ('> 8 s', 8, 1e9))]
    print('by class: median g_y / share under -0.5 dB, a column a run' + (' (in the order above)' if len(runs) > 1 else ''))
    for cname, sel in classes:
        ks = [k for k, t in ref.items() if sel(t)]
        if not ks:
            continue
        row = '%-14s %4d' % (cname, len(ks))
        for e in E:
            g = [clamp(e[k]['gy']) for k in ks if k in e]
            row += '   %+5.2f %3.0f%%' % (med(g), share(g, lambda v: v < -0.5)) if g else '        -     '
        print(row + '    mrc %+5.2f' % med([ref[k]['gmrc'] for k in ks]))

    for (name, T, S), e in zip(runs, E):
        print(f'\n== {name}: what it applied, what it said')
        rows = [e[k] for k in ref if k in e]
        for cname, sel in (('MRC', lambda t: t['how'] == 'mrc'), ('MVDR (a null)', lambda t: t['how'] == 'mvdr'),
                           ('A alone', lambda t: t['how'] == 'a'), ('B alone', lambda t: t['how'] == 'b'),
                           ('steered by its decoder', lambda t: t['l2'] == '1'),
                           ('weight steady (< 0.1)', lambda t: t['wchg'] < 0.1),
                           ('weight moved (>= 0.1)', lambda t: t['wchg'] >= 0.1),
                           ('weight turned (>= 0.5)', lambda t: t['wchg'] >= 0.5),
                           ('measured', lambda t: t['meas'] == '1'), ('not measured', lambda t: t['meas'] != '1')):
            g = [clamp(t['gy']) for t in rows if sel(t)]
            if g:
                print('  %-24s %4d  median %+5.2f  under -0.5 dB %3.0f%%  under -3 dB %4.1f%%' % (
                    cname, len(g), med(g), share(g, lambda v: v < -0.5), share(g, lambda v: v < -3)))
        M = [t for t in rows if t['meas'] == '1' and t['mgain'] == t['mgain']]
        if M:
            eg = [abs(t['mgain'] - t['gy']) for t in M]
            ea = [abs(t['mab'] - t['ab']) for t in M]
            print('  its measured numbers at a transmission\'s end against the truth (%d): gain |err| median %.2f, '
                  'p90 %.2f dB; B - A |err| median %.2f, p90 %.2f dB' % (len(M), med(eg), p90(eg), med(ea), p90(ea)))
        X = [s for s in S if s['has'] and 3 <= max(s['ta'], s['tb']) < 32 and s['held'] == '1']
        if X:
            ea = [s['ab'] - s['tab'] for s in X if s['ab'] == s['ab']]
            opp = [1.0 if (s['ab'] > 1 and s['tab'] < -1) or (s['ab'] < -1 and s['tab'] > 1) else 0.0
                   for s in X if s['ab'] == s['ab']]
            es = [100 * (s['share'] - s['tshare']) for s in X if s['share'] == s['share'] and s['tshare'] == s['tshare']]
            eg = [s['gain'] - s['tg'] for s in X if s['gain'] == s['gain']]
            con = [1.0 if (s['share'] > 0.55 and s['ab'] > 1) or (s['share'] < 0.45 and s['ab'] < -1) else 0.0
                   for s in X if s['share'] == s['share'] and s['ab'] == s['ab']]
            print('  the station reports against the truth of their transmission (%d held, of %d; %d measured on the keying):'
                  % (len(X), len(S), sum(1 for s in X if s['meas'] == '1')))
            print('    B - A |err| median %.2f, p90 %.2f dB, the wrong antenna named better (both past 1 dB) %.1f%%'
                  % (med([abs(v) for v in ea]), p90([abs(v) for v in ea]), share(opp, lambda v: v == 1)))
            print('    A\'s part |err| median %.1f, p90 %.1f points;  gain |err| median %.2f, p90 %.2f dB'
                  % (med([abs(v) for v in es]), p90([abs(v) for v in es]), med([abs(v) for v in eg]), p90([abs(v) for v in eg])))
            print('    a report against itself — the part on one side, B - A on the other: %.1f%%' % share(con, lambda v: v == 1))

    if losers is not None:
        e = E[0]
        W = sorted((e[k] for k in ref if k in e and e[k]['gy'] < losers), key=lambda t: (t['pair'], t['chan'], t['t0']))
        print(f'\n== {name0}: {len(W)} transmissions under {losers:+.1f} dB')
        print('%-26s %5s %9s %6s %6s %5s %5s %5s %5s %6s %6s %6s  %-5s %s' % (
            'pair', 'chan', 'kHz', 't0', 't1', 'marks', 'A', 'B', 'Y', 'g_y', 'g_mrc', 'B-A', 'how', 'meas l2'))
        for t in W:
            print('%-26s %5d %9.2f %6.1f %6.1f %5.1f %5.1f %5.1f %5.1f %+6.1f %+6.1f %+6.1f  %-5s %s %s' % (
                t['pair'][:26], t['chan'], t['hz'] / 1e3, t['t0'], t['t1'], t['mark'], t['a'], t['b'], t['y'],
                t['gy'], t['gmrc'], t['ab'], t['how'], t['meas'], t['l2']))

    if show_all:
        J = set(ref)
        rest = [t for t in T0 if t['kind'] == 'E' and in_cw(t) and 3 <= best(t) < 32 and key(t) not in J]
        print(f'\n== {name0}: the {len(rest)} keyed things in the CW parts that no decoder held')
        for cname, sel in (('keyed as CW', cw_keyed), ('not keyed as CW', lambda t: not cw_keyed(t))):
            g = [clamp(t['gy']) for t in rest if sel(t)]
            if g:
                print('  %-18s %5d  median %+5.2f  under -0.5 dB %3.0f%%  over +1 dB %3.0f%%' % (
                    cname, len(g), med(g), share(g, lambda v: v < -0.5), share(g, lambda v: v > 1)))
        sec = collections.Counter((t['pair'], int(t['t0'])) for t in rest)
        burst = sum(n for n in sec.values() if n >= 12)
        print('  %d of them began in a second in which 12 channels or more of their pair did — a broadband pulse, not a station' % burst)
    return 0


if __name__ == '__main__':
    sys.exit(main())
