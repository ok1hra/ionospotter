#!/usr/bin/env python3
"""audit_prep.py OUT --model M --theta T CASE… [--control N] — a blind listening
audit of where a learned model and the rules disagree.

CASE = DIR=IQ: DIR holds words.wtap(.map), hyp-<base>.tsv and spots-<base>.jsonl
(nn/hyp.sh), IQ the recording those words came from (cf32 + .meta, true
orientation). The model's spots (first row ≥ θ) and the rules' are matched by
call (≤ 300 Hz, ≤ 900 s); every spot only one side made, and N random spots both
made (a control: how often the listener calls a sure spot wrong), becomes an
item: a WAV of the last 30 s before the spot at its frequency (a 600 Hz tone,
±250 Hz), and what v4 read there. OUT/index.html lists them shuffled with no
side shown; OUT/key.tsv (not linked from the page) says whose each was; the
page's verdicts come back as a TSV (Export) for audit_score.py."""
import argparse
import json
import os
import random
import sys
import time
import wave

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import load_spots  # noqa: E402
from g0 import DROP  # noqa: E402
from real_train import decide_arr, load_file  # noqa: E402

PRE, POST, FS, PITCH = 30.0, 4.0, 8000, 600.0


def meta(path):
    d = {}
    for line in open(path):
        if ':' in line:
            k, v = line.split(':', 1)
            d[k.strip()] = v.strip()
    return float(d['start_unix']), float(d['rate_hz']), float(d['center_hz']), float(d['duration_s'])


def audio(iqs, w, hz, out):
    from scipy.signal import firwin, lfilter, resample_poly
    best = None
    for iq in iqs.split('+'):                 # the recording that holds most of the window
        t0, rate, center, dur = meta(iq + '.meta')
        cover = min(t0 + dur, w + POST) - max(t0, w - PRE)
        if best is None or cover > best[0]:
            best = (cover, iq, t0, rate, center, dur)
    _, iq, t0, rate, center, dur = best
    a = max(0.0, w - PRE - t0)
    b = min(dur, w + POST - t0)
    if b - a < 5:
        return False
    x = np.memmap(iq, dtype=np.complex64, mode='r')
    i0, i1 = int(a * rate), int(b * rate)
    seg = np.asarray(x[i0:i1], dtype=np.complex128)
    n = np.arange(i0, i1)
    seg *= np.exp(-2j * np.pi * (hz - center) * n / rate)
    y = resample_poly(seg, 1, int(round(rate / FS)))
    y = lfilter(firwin(161, 250.0, fs=FS), 1.0, y)
    s = np.real(y * np.exp(2j * np.pi * PITCH * np.arange(len(y)) / FS))
    s /= max(np.percentile(np.abs(s), 99.9), 1e-12)
    s = np.clip(s * 0.7, -1, 1)
    with wave.open(out, 'wb') as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(FS)
        f.writeframes((s * 32767).astype('<i2').tobytes())
    return True


def words_near(d, items):
    """what v4 read within 120 Hz of each item's frequency in its 30 s"""
    want = {}
    with open(os.path.join(d, 'words.wtap.map')) as f:
        for line in f:
            p = line.split()
            if len(p) != 5:
                continue
            wall, hz, wid = int(p[1]) / 1e6, float(p[3]), int(p[4])
            for k, it in enumerate(items):
                if abs(hz - it['hz']) <= 120 and it['w'] - PRE - 10 <= wall <= it['w'] + POST:
                    want.setdefault(wid, []).append((k, wall, hz))
    got = {k: [] for k in range(len(items))}
    with open(os.path.join(d, 'words.wtap'), 'rb') as f:
        for line in f:
            if not line.startswith(b'{"id":'):
                continue
            wid = int(line[6:line.find(b',', 6)])
            if wid in want:
                r = json.loads(line)
                txt = r.get('w', '') + ((' [' + r['fix'] + ']') if r.get('fix') else '')
                for k, wall, hz in want[wid]:
                    got[k].append((wall, hz, txt))
    for k, it in enumerate(items):
        it['words'] = ['%s %+4.0f Hz  %s' % (time.strftime('%H:%M:%S', time.gmtime(w)), hz - it['hz'], s)
                       for w, hz, s in sorted(got[k])]


def match(a, b):
    """indices of spots in a that b also made"""
    out = set()
    for i, (w, hz, c) in enumerate(a):
        if any(c == c2 and abs(hz - h2) <= 300 and abs(w - w2) <= 900 for w2, h2, c2 in b):
            out.add(i)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('cases', nargs='+')
    ap.add_argument('--model', required=True)
    ap.add_argument('--theta', type=float, required=True)
    ap.add_argument('--base', default='v2g')
    ap.add_argument('--control', type=int, default=20)
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    import lightgbm as lgb
    m = lgb.Booster(model_file=a.model)
    rng = random.Random(a.seed)
    os.makedirs(os.path.join(a.out, 'wav'), exist_ok=True)
    items, both_all = [], []
    for case in a.cases:
        d, iq = case.split('=', 1)
        hp = os.path.join(d, 'hyp-%s.tsv' % a.base)
        with open(hp) as f:
            cols = f.readline()[1:].rstrip('\n').split('\t')
        names = [n for n in cols if n not in DROP]
        X, t, tf, vf, key, cand = load_file(hp, names)
        nn = [(float(w), float(hz), c) for w, hz, c in
              decide_arr((t, tf, vf, key, cand), m.predict(X), range(len(t)), a.theta)]
        ru = load_spots(os.path.join(d, 'spots-%s.jsonl' % a.base))
        in_ru, in_nn = match(nn, ru), match(ru, nn)
        mine = []
        mine += [dict(w=w, hz=hz, call=c, side='model') for i, (w, hz, c) in enumerate(nn) if i not in in_ru]
        mine += [dict(w=w, hz=hz, call=c, side='rules') for i, (w, hz, c) in enumerate(ru) if i not in in_nn]
        both = [dict(w=w, hz=hz, call=c, side='both') for i, (w, hz, c) in enumerate(nn) if i in in_ru]
        for it in mine + both:
            it['case'], it['iq'] = d, iq
        print('%s: model %d, rules %d, only model %d, only rules %d, both %d' % (
            os.path.basename(d.rstrip('/')), len(nn), len(ru), len(nn) - len(in_ru), len(ru) - len(in_nn), len(both)))
        items += mine
        both_all += both
    items += rng.sample(both_all, min(a.control, len(both_all)))
    rng.shuffle(items)
    by_case = {}
    for k, it in enumerate(items):
        it['id'] = 'a%03d' % (k + 1)
        by_case.setdefault(it['case'], []).append(it)
    for d, its in by_case.items():
        words_near(d, its)
    keep = []
    for it in items:
        if audio(it['iq'], it['w'], it['hz'], os.path.join(a.out, 'wav', it['id'] + '.wav')):
            keep.append(it)
    with open(os.path.join(a.out, 'key.tsv'), 'w') as f:
        f.write('id\tside\tcall\tkhz\tutc\tcase\n')
        for it in keep:
            f.write('%s\t%s\t%s\t%.2f\t%s\t%s\n' % (it['id'], it['side'], it['call'], it['hz'] / 1e3,
                                                  time.strftime('%Y-%m-%d %H:%M:%S', time.gmtime(it['w'])), it['case']))
    page = [dict(id=it['id'], call=it['call'], khz='%.2f' % (it['hz'] / 1e3),
                 utc=time.strftime('%Y-%m-%d %H:%M:%S', time.gmtime(it['w'])), words=it['words']) for it in keep]
    tpl = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'audit.html')).read()
    with open(os.path.join(a.out, 'index.html'), 'w') as f:
        f.write(tpl.replace('/*ITEMS*/[]', json.dumps(page)))
    print('%d items (%d control) → %s' % (len(keep), sum(1 for it in keep if it['side'] == 'both'), a.out))


if __name__ == '__main__':
    main()
