#!/usr/bin/env python3
"""listen.py IQ --hz F --utc 'YYYY-MM-DD HH:MM:SS' [--call X] [--words DIR] [--out PREFIX]
— take a disputed spot apart from the air itself, independently of CW v4.

The recording's window (--pre s before the spot to --post after) at F ± 250 Hz,
complex baseband at 8 kHz:
  * signals: every carrier keyed in the window (a short-time spectrum's keyed
    level a bin over the floor), offset and level — who else is on the frequency;
  * a classical decoder a signal (its own 30-Hz channel, envelope against a
    running floor and peak, dit from the transmission's marks, spaces 1/3/7):
    text a transmission with its time, offset, WPM and SNR; a character whose
    element sits between dit and dah, or a space between char and element gap,
    is marked '~', a weak element (< 6 dB) puts the char in lower case;
  * what v4 read there (DIR/words.wtap, ± 250 Hz);
  * --call: every reading within Levenshtein 2 of it from both decoders, so a
    call heard as two variants (E74R / E74A) is counted, not guessed;
  * PREFIX.png: the spectrogram, a row a minute, v4's words and the spot time on it.
"""
import argparse
import calendar
import json
import os
import sys
import time

import numpy as np

sys.path.insert(0, '/usr/lib/python3/dist-packages')   # PIL (the system's) for the picture

FS = 8000
MORSE = {'.-': 'A', '-...': 'B', '-.-.': 'C', '-..': 'D', '.': 'E', '..-.': 'F', '--.': 'G', '....': 'H',
         '..': 'I', '.---': 'J', '-.-': 'K', '.-..': 'L', '--': 'M', '-.': 'N', '---': 'O', '.--.': 'P',
         '--.-': 'Q', '.-.': 'R', '...': 'S', '-': 'T', '..-': 'U', '...-': 'V', '.--': 'W', '-..-': 'X',
         '-.--': 'Y', '--..': 'Z', '-----': '0', '.----': '1', '..---': '2', '...--': '3', '....-': '4',
         '.....': '5', '-....': '6', '--...': '7', '---..': '8', '----.': '9', '-..-.': '/', '..--..': '?',
         '-...-': '=', '.-.-.': '+', '.-.-.-': '.', '--..--': ',', '...-.-': '<SK>', '-.--.': '<KN>'}


def meta(path):
    d = {}
    for line in open(path):
        if ':' in line:
            k, v = line.split(':', 1)
            d[k.strip()] = v.strip()
    return float(d['start_unix']), float(d['rate_hz']), float(d['center_hz']), float(d['duration_s'])


def baseband(iq, w0, w1, hz):
    from scipy.signal import firwin, lfilter, resample_poly
    t0, rate, center, dur = meta(iq + '.meta')
    a, b = max(0.0, w0 - t0), min(dur, w1 - t0)
    x = np.memmap(iq, dtype=np.complex64, mode='r')
    i0, i1 = int(a * rate), int(b * rate)
    seg = np.asarray(x[i0:i1], dtype=np.complex128)
    seg *= np.exp(-2j * np.pi * (hz - center) * np.arange(i0, i1) / rate)
    y = resample_poly(seg, 1, int(round(rate / FS)))
    y = lfilter(firwin(161, 260.0, fs=FS), 1.0, y)
    return t0 + i0 / rate, y


def stft(y, nfft=256, hop=64, pad=2048):
    win = np.hanning(nfft)
    n = (len(y) - nfft) // hop
    idx = np.arange(nfft)[None, :] + hop * np.arange(n)[:, None]
    S = np.fft.fftshift(np.fft.fft(y[idx] * win, pad, axis=1), axes=1)
    f = np.fft.fftshift(np.fft.fftfreq(pad, 1.0 / FS))
    keep = np.abs(f) <= 250
    return np.abs(S[:, keep]) ** 2, f[keep], hop / FS


def find_signals(y):
    """keyed carriers: local maxima (±20 Hz) of a bin's keyed level in a 128-ms
    spectrum, ≥ 8 dB over the floor and within 35 dB of the strongest (a strong
    signal's keying sidebands are not stations)"""
    P, f, _ = stft(y, nfft=1024, hop=256, pad=4096)
    lp = 10 * np.log10(P + 1e-20)
    floor = np.percentile(lp, 30)
    keyed = np.percentile(lp, 97, axis=0) - floor
    ok = np.abs(f) <= 220
    top = keyed[ok].max()
    out = []
    for i in np.where(ok)[0]:
        near = np.abs(f - f[i]) <= 20
        if keyed[i] >= 8 and keyed[i] >= top - 35 and keyed[i] == keyed[near].max():
            out.append((float(f[i]), float(keyed[i])))
    return out


def envelope(y, off):
    from scipy.signal import firwin, lfilter
    z = y * np.exp(-2j * np.pi * off * np.arange(len(y)) / FS)
    z = lfilter(firwin(401, 30.0, fs=FS), 1.0, z)[200:]
    p = np.abs(z) ** 2
    m = len(p) // 8 * 8
    e = p[:m].reshape(-1, 8).mean(1)                  # 1 ms
    e = np.convolve(e, np.ones(5) / 5, mode='same')
    return 10 * np.log10(e + 1e-20)


def running(x, n, q):
    """x's q-th percentile in windows of n samples, stepped n/4, interpolated back"""
    step = max(1, n // 4)
    c = np.arange(0, len(x), step)
    v = np.array([np.percentile(x[max(0, i - n // 2):i + n // 2 + 1], q) for i in c])
    return np.interp(np.arange(len(x)), c, v)


def marks(e):
    """key-down runs of a 1-ms envelope in dB: (on_ms, off_ms, snr_db)"""
    floor = running(e, 10000, 20)
    peak = np.maximum(running(e, 2000, 98), floor + 6)
    thr = (floor + peak) / 2
    hi, lo = thr + 1.5, thr - 1.5
    on, st, out = False, 0, []
    for i, v in enumerate(e):
        if not on and v > hi[i] and peak[i] - floor[i] >= 8:
            on, st = True, i
        elif on and v < lo[i]:
            on = False
            if i - st >= 8:                                # a click is no element
                out.append((st, i, float(np.median(e[st:i]) - floor[st])))
    return out


def kmeans2(d):
    d = np.log(np.asarray(d, float))
    a, b = np.percentile(d, 25), np.percentile(d, 85)
    if b - a < 0.6:
        b = a + np.log(3)
    for _ in range(20):
        m = np.abs(d - a) < np.abs(d - b)
        if m.all() or (~m).all():
            break
        a, b = d[m].mean(), d[~m].mean()
    return float(np.exp(a)), float(np.exp(b))


def fit_dit(t):
    """the dit (ms) that puts a transmission's marks nearest {1, 3} dits and its
    spaces nearest {1, 3, 7}: a grid over 10–50 WPM, log error"""
    m = np.array([b - a for a, b, _ in t], float)
    g = np.array([t[i + 1][0] - t[i][1] for i in range(len(t) - 1)], float)
    best = None
    for dit in np.exp(np.linspace(np.log(24), np.log(120), 160)):
        em = np.minimum(np.abs(np.log(m / dit)), np.abs(np.log(m / (3 * dit))))
        eg = np.minimum.reduce([np.abs(np.log(g / (k * dit))) for k in (1, 3, 7)]) if len(g) else np.zeros(1)
        e = np.mean(np.minimum(em, 0.7)) + 0.5 * np.mean(np.minimum(eg, 0.7))
        if best is None or e < best[0]:
            best = (e, dit)
    return best[1]


def decode(mk, min_snr=10.0):
    """marks → transmissions [(t_on_ms, t_off_ms, wpm, snr, text)]"""
    if len(mk) < 3:
        return []
    dit_g = fit_dit(mk)
    tx, cur = [], [mk[0]]
    for m in mk[1:]:
        if m[0] - cur[-1][1] > max(900, 12 * dit_g):
            tx.append(cur)
            cur = [m]
        else:
            cur.append(m)
    tx.append(cur)
    out = []
    for t in tx:
        snr = float(np.median([s for _, _, s in t]))
        if snr < min_snr:
            continue
        dit = fit_dit(t) if len(t) >= 6 else dit_g
        text, code, amb, weak = '', '', False, False

        def flush():
            nonlocal text, code, amb, weak
            if code:
                ch = MORSE.get(code, '[%s]' % code)
                text += (ch.lower() if weak else ch) + ('~' if amb else '')
            code, amb, weak = '', False, False
        for i, (a, b, sn) in enumerate(t):
            r = (b - a) / dit
            code += '.' if r < 2 else '-'
            amb |= 1.6 < r < 2.4
            weak |= sn < 6
            if i + 1 < len(t):
                g = (t[i + 1][0] - b) / dit
                if g >= 2:
                    amb |= 1.6 < g < 2.4 or 4.2 < g < 5.8
                    flush()
                    if g >= 5:
                        text += ' '
        flush()
        out.append((t[0][0], t[-1][1], 1200.0 / dit, snr, text))
    return out


def v4_words(d, w0, w1, hz):
    want = {}
    with open(os.path.join(d, 'words.wtap.map')) as f:
        for line in f:
            p = line.split()
            if len(p) == 5:
                wall, fh, wid = int(p[1]) / 1e6, float(p[3]), int(p[4])
                if abs(fh - hz) <= 250 and w0 <= wall <= w1:
                    want[wid] = (wall, fh)
    got = []
    with open(os.path.join(d, 'words.wtap'), 'rb') as f:
        for line in f:
            if line.startswith(b'{"id":'):
                wid = int(line[6:line.find(b',', 6)])
                if wid in want:
                    r = json.loads(line)
                    got.append((want[wid][0], want[wid][1] - hz, r.get('w', ''), r.get('fix', ''),
                                r.get('wsnr', 0.0), r.get('wwpm', 0.0)))
    return sorted(got)


def lev(a, b):
    p = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        c = [i]
        for j, cb in enumerate(b, 1):
            c.append(min(p[j] + 1, c[j - 1] + 1, p[j - 1] + (ca != cb)))
        p = c
    return p[-1]


def picture(P, f, dt, t0, words, spot_w, out, row_s=60.0):
    from PIL import Image, ImageDraw, ImageFont
    lp = 10 * np.log10(P + 1e-20)
    lo, hi = np.percentile(lp, 40), np.percentile(lp, 99.7)
    g = np.clip((lp - lo) / (hi - lo), 0, 1)
    px_s = 25                                          # 40 ms a pixel
    step = max(1, int(round(1.0 / (px_s * dt))))
    g = g[::step]
    nrow = int(np.ceil(len(g) / (row_s * px_s)))
    W, H = int(row_s * px_s), len(f) // 2
    band = H + 34
    img = Image.new('L', (W + 60, nrow * band), 255)
    dr = ImageDraw.Draw(img)
    try:
        font = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf', 10)
    except OSError:
        font = ImageFont.load_default()
    for r in range(nrow):
        a = int(r * row_s * px_s)
        blk = g[a:a + W, ::2]
        im = Image.fromarray((255 - 255 * blk.T[::-1]).astype(np.uint8))
        img.paste(im, (60, r * band + 22))
        dr.text((2, r * band + 22), time.strftime('%H:%M:%S', time.gmtime(t0 + r * row_s)), fill=0, font=font)
        for hz in (-200, -100, 0, 100, 200):
            yy = r * band + 22 + int((250 - hz) / 500 * H)
            dr.text((40, yy - 5), '%+d' % hz if hz else ' 0', fill=0, font=font)
    for w, off, txt, fix, _, _ in words:
        x = (w - t0) * px_s
        r = int(x // W)
        if 0 <= r < nrow:
            yy = r * band + 22 + int((250 - off) / 500 * H)
            dr.text((60 + x % W, max(r * band, yy - 12)), txt + ('[%s]' % fix if fix else ''), fill=0, font=font)
    x = (spot_w - t0) * px_s
    r = int(x // W)
    if 0 <= r < nrow:
        dr.line([(60 + x % W, r * band + 18), (60 + x % W, r * band + 22 + H)], fill=0, width=2)
    img.save(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('iq')
    ap.add_argument('--hz', type=float, required=True)
    ap.add_argument('--utc', required=True)
    ap.add_argument('--pre', type=float, default=180.0)
    ap.add_argument('--post', type=float, default=60.0)
    ap.add_argument('--call')
    ap.add_argument('--words')
    ap.add_argument('--out')
    ap.add_argument('--brief', type=float, default=None,
                    help='Hz: only signals and v4 words within this of the spot, v4 words as turns')
    a = ap.parse_args()
    w = calendar.timegm(time.strptime(a.utc, '%Y-%m-%d %H:%M:%S'))
    t0, y = baseband(a.iq, w - a.pre, w + a.post, a.hz)
    P, f, dt = stft(y)
    sig = find_signals(y)
    hms = lambda s: time.strftime('%H:%M:%S', time.gmtime(s))
    print('spot %s %.2f kHz, window %s–%s' % (a.call or '', a.hz / 1e3, hms(t0), hms(t0 + len(y) / FS)))
    print('signals (offset Hz, keyed level over floor dB): ' + ', '.join('%+.0f %.0f' % s for s in sig))
    reads = []
    lim = a.brief if a.brief is not None else 200
    for off, lvl in sig:
        if abs(off) > lim:
            continue
        tx = decode(marks(envelope(y, off)))
        if not tx:
            continue
        print('\n-- signal %+.0f Hz (%.0f dB)' % (off, lvl))
        for on, of, wpm, snr, text in tx:
            print('  %s %5.1fs %3.0f wpm %4.1f dB  %s' % (hms(t0 + on / 1000), (of - on) / 1000, wpm, snr, text))
            for tok in text.split():
                reads.append(('cl', t0 + on / 1000, off, tok.replace('~', '').upper()))
    words = []
    if a.words:
        words = v4_words(a.words, t0, t0 + len(y) / FS, a.hz)
        if a.brief is not None:
            words = [q for q in words if abs(q[1]) <= a.brief]
            print('\n-- v4 turns (±%.0f Hz; a turn = words < 2 s apart within 15 Hz)' % a.brief)
            turns = []
            for q in words:
                if turns and q[0] - turns[-1][-1][0] < 2.0 and abs(q[1] - turns[-1][-1][1]) < 15:
                    turns[-1].append(q)
                else:
                    turns.append([q])
            for tq in turns:
                print('  %s %+4.0f Hz %3.0f wpm %4.0f dB  %s' % (
                    hms(tq[0][0]), np.median([q[1] for q in tq]), np.median([q[5] for q in tq]),
                    np.median([q[4] for q in tq]), ' '.join(q[2] + ('[%s]' % q[3] if q[3] else '') for q in tq)))
        else:
            print('\n-- v4 words (±250 Hz)')
            for ww, off, txt, fix, snr, wpm in words:
                print('  %s %+5.0f Hz %3.0f wpm %5.1f dB  %s%s' % (hms(ww), off, wpm, snr, txt, ' [%s]' % fix if fix else ''))
        for ww, off, txt, fix, snr, wpm in words:
            for tok in (txt + ' ' + fix).split():
                reads.append(('v4', ww, off, tok.upper()))
    if a.call:
        C = a.call.upper()
        print('\n-- readings within Levenshtein 2 of %s (or containing it)' % C)
        cnt = {}
        for src, ww, off, tok in sorted(reads, key=lambda r: r[1]):
            if len(tok) >= 3 and (lev(tok, C) <= 2 or C in tok):
                if a.brief is None:
                    print('  %s %s %+5.0f Hz  %s' % (src, hms(ww), off, tok))
                cnt[(src, tok)] = cnt.get((src, tok), 0) + 1
        print('  counts: ' + ', '.join('%s %s ×%d' % (s, t, n) for (s, t), n in sorted(cnt.items(), key=lambda kv: -kv[1])))
    if a.out:
        picture(P, f, dt, t0, words, w, a.out + '.png')
        print('\npicture %s.png' % a.out)


if __name__ == '__main__':
    main()
