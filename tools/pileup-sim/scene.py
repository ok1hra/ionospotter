#!/usr/bin/env python3
"""scene.py — a synthetic CW or RTTY scene with known truth (docs/EXTRACTOR.md,
"Synthetic truth"; Vojta OK1IAK's method).

Writes into OUTDIR:
  stations.tsv   sta, call, rf_hz, pitch_hz, snr_db, gain_db, preset, seed
                 ("#dur S" first) — ionospotter-pileup-sim's input
  keys.tsv       sta, t_on, t_off — every key-down of every AUDIBLE station
  truth.jsonl    one line a transmission: sta, call, role (runner | caller |
                 qso), text, t0, t1, hz, wpm, snr, audible
  segments.jsonl one line a runner's stay on a frequency: call, hz, t0, t1,
                 first_cq (the first CQ/TEST/QRZ it sent there), kind
  scene.json     the parameters

The stations behave as Morse Runner's do (a runner, a pileup answering its CQ,
the one it picks, the exchange, TU, the tail-enders right after it); the code
is written from that behaviour, not taken from Morse Runner's sources.

Kinds (--kind): contest (CQWW-like runs with pileups), cwt (runners that
seldom send CQ: "TU <call>" between QSOs), ragchew (CQ, "<A> DE <B>" QSOs,
long overs, some QSOs already running), split (the DX not heard: its callers
only), skip (a runner whose callers are not heard). Extras: --hoppers N (S&P
stations calling one runner after another), --qsy (a runner moves 150–300 Hz
once), --nonscp F (share of calls MASTER.SCP does not know), --roam N (a
population of S&P stations calling one live runner after another, each heard
or not as a station), --runner-sp F (runners that call others before and after
their run), --off-wide F (callers 40–250 Hz off zero beat). Without --roam,
--runner-sp and --off-wide a scene is the same as before them, byte for byte.

--mode rtty (2026-12-12, Dan): the same traffic in RTTY — 45.45 Bd, ITA2,
1.5 (some 2) stop bits, 170 Hz (±5) shift, continuous-phase FSK with a mark
carrier before and after the text, CR LF around it, as N1MM/MMTTY macros send
it; RTTY's own exchanges ("CQ TEST X X", "X X", "DE X X", "X 599 15 15",
"TU 599 15 15 X", "TU X QRZ?"). keys.tsv then has a fourth column, the tone
off the station's frequency (mark +85, space −85); stations.tsv's frequency
is the pair's centre, truth.jsonl's and segments.jsonl's hz the MARK, as
IonoSpotter spots RTTY. Kinds contest, ragchew, split, skip (cwt is CW's).

Time is the scene's, from 0; wall = start_unix + t.
"""
import argparse
import hashlib
import json
import math
import os
import random
import re

MORSE = {
    'A': '.-', 'B': '-...', 'C': '-.-.', 'D': '-..', 'E': '.', 'F': '..-.',
    'G': '--.', 'H': '....', 'I': '..', 'J': '.---', 'K': '-.-', 'L': '.-..',
    'M': '--', 'N': '-.', 'O': '---', 'P': '.--.', 'Q': '--.-', 'R': '.-.',
    'S': '...', 'T': '-', 'U': '..-', 'V': '...-', 'W': '.--', 'X': '-..-',
    'Y': '-.--', 'Z': '--..', '0': '-----', '1': '.----', '2': '..---',
    '3': '...--', '4': '....-', '5': '.....', '6': '-....', '7': '--...',
    '8': '---..', '9': '----.', '/': '-..-.', '?': '..--..', '=': '-...-',
}

CALL_RE = re.compile(r'^([A-Z0-9]{1,3}/)?[A-Z]{1,2}[0-9][A-Z]{1,4}(/[A-Z0-9]{1,3})?$|'
                     r'^[0-9][A-Z][0-9][A-Z]{1,4}$|^[A-Z][0-9][A-Z]{1,4}$')


class Op:
    """How a station keys: speed, weight, jitter (0 = a keyer)."""

    def __init__(self, rng, wpm_lo, wpm_hi, hand=0.0):
        self.wpm = rng.uniform(wpm_lo, wpm_hi)
        self.dah = rng.uniform(2.8, 3.3)
        self.gap = rng.uniform(0.9, 1.15)          # element space / dit
        self.word = rng.uniform(6.0, 7.5)          # word space / dit
        self.jit = hand
        self.rng = rng

    def key(self, text, t0):
        """Key-downs of text from t0 → ([(on, off)], t_end)."""
        dit = 1.2 / self.wpm
        t = t0
        keys = []
        words = text.split()
        for wi, w in enumerate(words):
            for ci, ch in enumerate(w):
                code = MORSE.get(ch)
                if not code:
                    continue
                for ei, el in enumerate(code):
                    d = dit * (self.dah if el == '-' else 1.0)
                    if self.jit:
                        d *= max(0.5, self.rng.gauss(1.0, self.jit))
                    keys.append((t, t + d))
                    t += d
                    if ei + 1 < len(code):
                        g = dit * self.gap
                        if self.jit:
                            g *= max(0.5, self.rng.gauss(1.0, self.jit))
                        t += g
                if ci + 1 < len(w):
                    t += dit * 3.0 * (max(0.6, self.rng.gauss(1.0, self.jit)) if self.jit else 1.0)
            if wi + 1 < len(words):
                t += dit * self.word
        return keys, t


# ITA2: the letters and figures shifts (US TTY); 31 LTRS, 27 FIGS, 4 space, 8 CR, 2 LF
ITA2_L = {c: i for i, c in enumerate('\x00E\nA SIU\rDRJNFCKTZLWHYPQOBG\x00MXV\x00') if c not in '\x00'}
ITA2_F = {c: i for i, c in enumerate('\x003\n- \x0787\r$4\',!:(5")2#6019?&\x00./;\x00') if c not in '\x00\x07'}
LTRS, FIGS = 31, 27


def ita2(text):
    """text → ITA2 codes: LTRS first, a shift wherever the case changes,
    USOS (a space puts the receiver back in letters: the sender shifts
    to figures again after one, as MMTTY does)."""
    out, figs = [LTRS], False
    for ch in text:
        if ch in ' \r\n':
            out.append(ITA2_L[ch])
            if ch == ' ':
                figs = False
            continue
        if ch in ITA2_L:
            if figs:
                out.append(LTRS)
                figs = False
            out.append(ITA2_L[ch])
        elif ch in ITA2_F:
            if not figs:
                out.append(FIGS)
                figs = True
            out.append(ITA2_F[ch])
    return out


class RttyOp:
    """How an RTTY station sends: its baud rate (a sound card's clock off by
    a little), stop bits, shift, the carrier before and after."""

    def __init__(self, rng):
        self.baud = 45.45 * rng.uniform(0.998, 1.002)
        self.stop = rng.choice([1.5] * 8 + [2.0] * 2)
        self.shift = rng.uniform(165.0, 175.0)
        self.pre = rng.uniform(0.1, 0.5)
        self.post = rng.uniform(0.05, 0.3)
        self.wpm = 45.45                            # truth's "wpm": the baud rate
        self.rng = rng

    def key(self, text, t0):
        """FSK pieces of text from t0 → ([(on, off, df)], t_end): the mark
        carrier, CR LF, the text, CR LF, the mark again. One piece a run of
        the same tone."""
        bit = 1.0 / self.baud
        m, sp = self.shift / 2, -self.shift / 2
        seq = [(m, self.pre)]
        for c in ita2('\r\n' + text + '\r\n'):
            seq.append((sp, bit))
            for b in range(5):
                seq.append((m if (c >> b) & 1 else sp, bit))
            seq.append((m, bit * self.stop))
        seq.append((m, self.post))
        keys, t, cur, start = [], t0, None, t0
        for df, d in seq:
            if df != cur:
                if cur is not None:
                    keys.append((start, t, cur))
                cur, start = df, t
            t += d
        keys.append((start, t, cur))
        return keys, t


class Station:
    def __init__(self, sid, call, op, snr, preset, seed, audible=True):
        self.sid, self.call, self.op, self.snr = sid, call, op, snr
        self.preset, self.seed, self.audible = preset, seed, audible
        self.hz = None                              # last frequency it used


class Scene:
    def __init__(self, args, rng, calls):
        self.a, self.rng, self.calls = args, rng, calls
        self.rtty = args.mode == 'rtty'
        self.stations = []
        self.keys = []
        self.truth = []
        self.segments = []
        self.used = set()

    def new_call(self):
        for _ in range(1000):
            if self.rng.random() < self.a.nonscp:
                c = self.calls.fake(self.rng)
            elif self.a.call_len:
                L = self.rng.choices(*zip(*self.a.call_len))[0]
                c = self.rng.choice(self.calls.by_len(L))
            else:
                c = self.rng.choice(self.calls.scp_pool)
            if c not in self.used:
                self.used.add(c)
                return c
        raise RuntimeError('call pool exhausted')

    def station(self, op, snr, audible=True, call=None):
        sid = len(self.stations) + 1
        preset = self.rng.choice(self.a.presets)
        st = Station(sid, call or self.new_call(), op, snr, preset,
                     self.a.seed * 1000 + sid, audible)
        self.stations.append(st)
        return st

    def op(self, lo, hi, hand=0.0):
        """a station's way of sending: CW at lo…hi WPM (hand: its jitter), or RTTY"""
        return RttyOp(self.rng) if self.rtty else Op(self.rng, lo, hi, hand)

    def send(self, st, text, t0, hz, role):
        """st keys text at t0 on hz → its end time."""
        keys, t1 = st.op.key(text, t0)
        if t1 > self.a.dur - 0.5:
            return None
        st.hz = hz
        if st.audible:
            self.keys.extend((st.sid, round(hz, 1)) + tuple(k) for k in keys)
        self.truth.append({'sta': st.sid, 'call': st.call, 'role': role, 'text': text,
                           't0': round(t0, 3), 't1': round(t1, 3), 'hz': round(hz, 1),
                           'wpm': round(st.op.wpm, 1), 'snr': round(st.snr, 1),
                           'audible': st.audible})
        return t1

    # ---- a contest run ---------------------------------------------------
    def caller_off(self):
        """A caller's offset from the runner, Hz: near zero beat, or with
        --off-wide F that share of callers 40–250 Hz off (real pileups)."""
        if self.a.off_wide and self.rng.random() < self.a.off_wide:
            return self.rng.choice([-1, 1]) * self.rng.uniform(40.0, 250.0)
        return max(-40.0, min(40.0, self.rng.gauss(0.0, 15.0)))

    def run(self, hz, kind='contest', runner_audible=True, callers_audible=1.0,
            t_start=0.0, t_end=None, qsy=None, hoppers=(), R=None, draw=1.0):
        """One runner on hz with its pileup, from t_start to t_end (R: a
        runner made beforehand, --roam's layout; draw: how many one-off
        callers it draws against --activity, --attract's weight)."""
        a, rng = self.a, self.rng
        t_end = t_end or a.dur
        lo, hi = a.snr
        if R is None:
            R = self.station(self.op(26, 38) if kind == 'contest' else self.op(24, 32),
                             rng.uniform(lo, hi), audible=runner_audible)
        cq_style = rng.choice(['TEST {r}', 'CQ TEST {r}', '{r} TEST', 'CQ {r} {r} TEST', 'TEST {r} {r}'])
        if kind == 'cwt':
            cq_style = rng.choice(['CQ CWT {r}', 'CWT {r}', 'CQ CWT {r} {r}'])
        tu_style = rng.choice(['TU {r}', 'TU {r} TEST', 'TU', 'TU {r}']) if kind == 'contest' \
            else rng.choice(['TU {r}', 'TU {r}', 'TU'])
        exch = lambda c: '5NN ' + str(1 + int(hashlib.md5(c.encode()).hexdigest(), 16) % 40) \
            if kind == 'contest' else self.calls.name(c) + ' ' + str(rng.randint(1, 3999))
        # RTTY: its macros (N1MM/MMTTY style): the exchange twice, the call around it
        if self.rtty:
            cq_style = rng.choice(['CQ TEST {r} {r}', 'CQ TEST {r} {r} CQ', 'CQ CQ TEST {r} {r}',
                                   '{r} {r} TEST', 'CQ {r} {r} TEST', 'TEST {r} {r} CQ'])
            tu_style = rng.choice(['TU {r} TEST', 'TU {r}', 'TU QRZ? {r}', 'TU DE {r} QRZ?', 'TU {r} CQ'])
            x_of = lambda c: '%02d' % (1 + int(hashlib.md5(c.encode()).hexdigest(), 16) % 40)
            r_exch = rng.choice(['{c} 599 {x} {x}', '{c} 599 {x} {x} {c}', '{c} 599-{x}-{x}', '{c} UR 599 {x} {x} BK'])
            c_exch = ['TU 599 {x} {x}', '599 {x} {x} {c}', 'R 599 {x} {x} DE {c}', '{r} 599 {x} {x} {c}',
                      'TU 599 {x} {x} {c}']
        pool = []                                     # callers waiting here
        t = t_start + rng.uniform(0.0, 4.0)
        seg = {'call': R.call, 'hz': hz, 't0': t, 'first_cq': None, 'kind': kind}
        lam = a.activity * draw
        cq_due = True
        qsy_done = False
        last_cq = -1e9
        while t < t_end - 5:
            if qsy and not qsy_done and t >= qsy[0]:
                seg['t1'] = t
                if R.audible:
                    self.segments.append(seg)
                hz = hz + qsy[1]
                seg = {'call': R.call, 'hz': hz, 't0': t, 'first_cq': None, 'kind': kind + '-qsy'}
                qsy_done = True
                cq_due = True
            # a CWT runner calls CQ now and then; a contest runner when idle
            if cq_due or (kind == 'cwt' and t - last_cq > rng.uniform(40, 120)):
                e = self.send(R, cq_style.format(r=R.call), t, hz, 'runner')
                if e is None:
                    break
                if seg['first_cq'] is None:
                    seg['first_cq'] = t
                last_cq = t
                t = e
            # callers come
            for h in hoppers:
                if h['at'] <= t < h.get('until', h['at'] + 90) and h['st'] not in pool and not h.get('done'):
                    if 'off' in h:
                        h['st'].off = h['off']
                    pool.append(h['st'])
                elif 'until' in h and t >= h['until'] and not h.get('done') and h['st'] in pool:
                    pool.remove(h['st'])           # a roaming caller not worked moves on
                    h['done'] = True
            n_new = poisson(rng, lam)
            for _ in range(n_new):
                clo, chi = (lo - 6, hi + 6) if a.caller_snr is None else (lo + a.caller_snr[0], hi + a.caller_snr[1])
                c = self.station(self.op(22, 36), rng.uniform(clo, chi),
                                 audible=rng.random() < callers_audible)
                c.off = self.caller_off()
                pool.append(c)
            if not pool:
                t += rng.uniform(1.5, 3.5)
                cq_due = True
                continue
            # the pileup answers: each its call, once or twice
            ends = []
            callers = rng.sample(pool, min(len(pool), 1 + poisson(rng, a.pile)))
            for c in callers:
                off = getattr(c, 'off', 0.0)
                if self.rtty:
                    txt = rng.choice(['{c} {c}', '{c} {c}', '{c} {c}', '{c}', 'DE {c} {c}']).format(c=c.call)
                else:
                    txt = c.call if rng.random() < 0.7 else c.call + ' ' + c.call
                e = self.send(c, txt, t + rng.uniform(0.1, 1.2), hz + off, 'caller')
                if e:
                    ends.append(e)
            if not ends:
                break
            t = max(ends) + rng.uniform(0.2, 0.6)
            pick = max(callers, key=lambda c: c.snr + rng.gauss(0, 4))
            # a partial, now and then: "K1?" — the picked one sends again
            if rng.random() < 0.15:
                part = pick.call[:max(2, len(pick.call) - 2)] + '?'
                if self.rtty:
                    part = rng.choice(['{p} {p}', '{p} AGN', 'AGN AGN']).format(p=part)
                e = self.send(R, part, t, hz, 'runner')
                if e is None:
                    break
                e = self.send(pick, pick.call + ' ' + pick.call, e + rng.uniform(0.2, 0.5),
                              hz + getattr(pick, 'off', 0.0), 'caller')
                if e is None:
                    break
                t = e + rng.uniform(0.2, 0.5)
            e = self.send(R, self.r_ex(pick.call, R.call, exch, locals()), t, hz, 'runner')
            if e is None:
                break
            t = e + rng.uniform(0.2, 0.6)
            rep = self.c_ex(pick.call, R.call, exch, locals())
            e = self.send(pick, rep, t, hz + getattr(pick, 'off', 0.0), 'caller')
            if e is None:
                break
            t = e + rng.uniform(0.2, 0.5)
            pool.remove(pick)
            for h in hoppers:
                if h['st'] is pick:
                    h['done'] = True
            e = self.send(R, tu_style.format(r=R.call), t, hz, 'runner')
            if e is None:
                break
            t = e
            if a.qso_gap:                    # a slower run: the runner listens, the pileup sorts itself out
                t += rng.uniform(*a.qso_gap)
            cq_due = False
            # the tail-enders: right after the TU (11–20 % of the calls after
            # a TU are not the runner's, SparkGap's CWT test)
            pool = [c for c in pool if rng.random() < 0.6]
            if pool and rng.random() < 0.5:
                c = rng.choice(pool)
                e = self.send(c, c.call + (' ' + c.call if self.rtty else ''), t + rng.uniform(0.05, 0.4),
                              hz + getattr(c, 'off', 0.0), 'caller')
                if e:
                    t = e + rng.uniform(0.2, 0.5)
                    pick = c
                    e = self.send(R, self.r_ex(pick.call, R.call, exch, locals()), t, hz, 'runner')
                    if e is None:
                        break
                    t = e + rng.uniform(0.2, 0.6)
                    e = self.send(pick, self.c_ex(pick.call, R.call, exch, locals(), tu=True), t,
                                  hz + getattr(pick, 'off', 0.0), 'caller')
                    if e is None:
                        break
                    t = e + rng.uniform(0.2, 0.5)
                    pool.remove(pick)
                    e = self.send(R, tu_style.format(r=R.call), t, hz, 'runner')
                    if e is None:
                        break
                    t = e
            if not pool and rng.random() < 0.6:
                cq_due = True
        seg['t1'] = min(t, t_end)
        if R.audible and seg['first_cq'] is not None:
            self.segments.append(seg)
        return R

    def r_ex(self, call, rcall, exch, L):
        """the runner's exchange to call"""
        if self.rtty:
            return L['r_exch'].format(c=call, x=L['x_of'](rcall))
        return call + ' ' + exch(rcall)

    def c_ex(self, call, rcall, exch, L, tu=False):
        """the caller's exchange back"""
        if self.rtty:
            return self.rng.choice(L['c_exch']).format(c=call, r=rcall, x=L['x_of'](call))
        if tu:
            return 'TU ' + exch(call)
        return self.rng.choice(['TU {x}', '{x}', 'R {x}', 'TU {x}']).format(x=exch(call))

    # ---- a ragchew --------------------------------------------------------
    def ragchew(self, hz, t_start, running=False):
        a, rng = self.a, self.rng
        lo, hi = a.snr
        A = self.station(self.op(16, 26, hand=rng.choice([0.0, 0.0, 0.08, 0.12])), rng.uniform(lo, hi))
        B = self.station(self.op(16, 26, hand=rng.choice([0.0, 0.08, 0.12])), rng.uniform(lo, hi))
        offb = rng.uniform(-30, 30)
        t = t_start
        seg = {'call': A.call, 'hz': hz, 't0': t, 'first_cq': None, 'kind': 'ragchew'}
        if not running:
            for _ in range(rng.randint(1, 3)):
                cq = 'CQ CQ CQ DE {a} {a} {a} PSE K' if self.rtty else 'CQ CQ CQ DE {a} {a} {a} K'
                e = self.send(A, cq.format(a=A.call), t, hz, 'runner')
                if e is None:
                    return
                if seg['first_cq'] is None:
                    seg['first_cq'] = t
                t = e + rng.uniform(1.0, 3.0)
            ans = '{a} {a} DE {b} {b} {b} PSE K' if self.rtty else '{a} DE {b} {b} K'
            e = self.send(B, ans.format(a=A.call, b=B.call), t, hz + offb, 'caller')
            if e is None:
                return
            t = e + rng.uniform(0.8, 2.0)
        words = ['GM', 'GE', 'TNX', 'FER', 'CALL', 'UR', 'RST', '579', '599', 'NAME', 'IS',
                 'QTH', 'NR', 'WX', 'HR', 'CLOUDY', 'RIG', 'ANT', 'DIPOLE', 'PWR', '100W',
                 'HW', 'CPY', 'OM', 'FB', 'ES', 'BK']
        for over in range(rng.randint(2, 5)):
            for (S, O, off) in ((A, B, 0.0), (B, A, offb)):
                body = ' '.join(rng.choice(words) for _ in range(rng.randint(6, 16) * (2 if self.rtty else 1)))
                txt = '{o} DE {s} {b} {o} DE {s} K'.format(o=O.call, s=S.call, b=body)
                role = 'runner' if S is A and not running else ('caller' if not running else 'qso')
                e = self.send(S, txt, t, hz + off, role)
                if e is None:
                    seg['t1'] = t
                    if seg['first_cq'] is not None:
                        self.segments.append(seg)
                    return
                t = e + rng.uniform(1.0, 3.0)
        self.send(A, '{b} DE {a} TU 73 SK'.format(a=A.call, b=B.call), t, hz, 'runner' if not running else 'qso')
        seg['t1'] = t
        if seg['first_cq'] is not None:
            self.segments.append(seg)

    # ---- layout ----------------------------------------------------------
    def build(self):
        a, rng = self.a, self.rng
        span = a.rate * 0.42
        slots = []
        tries = 0
        while len(slots) < a.runs:
            tries += 1
            if tries > 200000:
                raise SystemExit('%d runners %g Hz apart do not fit in %g Hz' % (a.runs, a.spacing, 2 * span))
            f = a.center + rng.uniform(-span, span)
            if all(abs(f - g) > a.spacing for g in slots):
                slots.append(round(f, 1))
        if a.roam or a.runner_sp:
            self.build_roam(slots)
            self.junk_stations(slots)
            return
        hoppers = []
        for _ in range(a.hoppers):
            st = self.station(self.op(22, 34), rng.uniform(a.snr[0], a.snr[1]))
            st.off = rng.uniform(-20, 20)
            if a.hop_every:             # S&P over the whole scene, one runner every ~hop_every s
                k, at = 0, rng.uniform(0, a.hop_every)
                while at < a.dur - 120:
                    hoppers.append({'st': st, 'at': at, 'slot': rng.randrange(len(slots))})
                    at += rng.uniform(0.5, 1.5) * a.hop_every
                continue
            for k in range(min(4, a.runs)):
                hoppers.append({'st': st, 'at': 60.0 + k * 120.0 + rng.uniform(0, 30)})
        for i, f in enumerate(slots):
            if a.kind == 'ragchew':
                t = rng.uniform(0, 60)
                while t < a.dur - 120:
                    self.ragchew(f, t, running=rng.random() < 0.3)
                    t = self.truth[-1]['t1'] + rng.uniform(5, 60) if self.truth else a.dur
                continue
            if a.hop_every:
                hop = [h for h in hoppers if h['slot'] == i]
            else:
                hop = [h for h in hoppers if hoppers.index(h) % max(1, a.runs) == i] if hoppers else []
            if a.kind == 'split':
                self.run(f, 'contest', runner_audible=False, hoppers=hop)
            elif a.kind == 'skip':
                self.run(f, 'contest', callers_audible=0.0, hoppers=hop)
            else:
                qsy = (rng.uniform(150, 400), rng.choice([-1, 1]) * rng.uniform(150, 300)) \
                    if a.qsy and i == 0 else None
                if a.qsy_frac > 0 and rng.random() < a.qsy_frac:
                    # --qsy-frac: this runner moves 150–300 Hz, never within 120 Hz of another slot
                    for _ in range(200):
                        d = rng.choice([-1, 1]) * rng.uniform(150, 300)
                        if all(abs(f + d - g) >= 120 for g in slots if g != f):
                            qsy = (rng.uniform(150, 400), d)
                            break
                if a.runner_life is None:
                    self.run(f, a.kind, callers_audible=a.audible, qsy=qsy, hoppers=hop)
                    continue
                # --runner-life: runners come and go on this slot (a contest hour)
                t = rng.uniform(0.0, a.runner_gap[1])
                first = True
                while t < a.dur - 60:
                    life = rng.uniform(*a.runner_life)
                    self.run(f, a.kind, callers_audible=a.audible, qsy=qsy if first else None,
                             t_start=t, t_end=min(a.dur, t + life), hoppers=hop)
                    first = False
                    t += life + rng.uniform(*a.runner_gap)
        self.junk_stations(slots)

    # ---- a band of runners and roaming S&P callers (--roam, --runner-sp) --
    def build_roam(self, slots):
        """Every run planned first (slot, time, its runner), then a population
        of S&P stations that call one live runner after another — each heard
        at the skimmer or not as a station, not as a call — and runners that
        call others before and after their own run: a call is heard on
        several frequencies as on a real contest band."""
        a, rng = self.a, self.rng
        lo, hi = a.snr
        runs = []
        for f in slots:
            if a.runner_life is None:
                spans = [(0.0, a.dur)]
            else:
                spans, t = [], rng.uniform(0.0, a.runner_gap[1])
                while t < a.dur - 60:
                    life = rng.uniform(*a.runner_life)
                    spans.append((t, min(a.dur, t + life)))
                    t += life + rng.uniform(*a.runner_gap)
            for k, (t0, t1) in enumerate(spans):
                qsy = None
                if k == 0 and a.qsy_frac > 0 and rng.random() < a.qsy_frac:
                    for _ in range(200):
                        d = rng.choice([-1, 1]) * rng.uniform(150, 300)
                        if all(abs(f + d - g) >= 120 for g in slots if g != f):
                            qsy = (rng.uniform(150, 400), d)
                            break
                R = self.station(self.op(26, 38) if a.kind == 'contest' else self.op(24, 32), rng.uniform(lo, hi))
                w = math.exp(rng.gauss(0.0, a.attract)) if a.attract else 1.0
                runs.append({'f': f, 't0': t0, 't1': t1, 'R': R, 'qsy': qsy, 'visits': [], 'w': w})
        clo, chi = (lo - 6, hi + 6) if a.caller_snr is None else (lo + a.caller_snr[0], hi + a.caller_snr[1])
        roamers = []
        for _ in range(a.roam):
            st = self.station(self.op(22, 36), rng.uniform(clo, chi), audible=rng.random() < a.audible)
            roamers.append((st, [(0.0, a.dur)], None))
        for r in runs:
            if a.runner_sp and rng.random() < a.runner_sp:
                sp = a.runner_sp_span
                roamers.append((r['R'], [(0.0 if sp is None else r['t0'] - 30.0 - sp, r['t0'] - 30.0),
                                         (r['t1'] + 30.0, a.dur if sp is None else r['t1'] + 30.0 + sp)], r))
        for st, spans, own in roamers:
            for s0, s1 in spans:
                t = s0 + rng.uniform(0.0, a.roam_gap[1])
                while t < s1 - 20:
                    live = [r for r in runs if r is not own and r['t0'] <= t < r['t1'] - 20]
                    if live:
                        r = rng.choices(live, [q['w'] for q in live])[0] if a.attract else rng.choice(live)
                        wait = rng.uniform(*a.roam_wait)
                        r['visits'].append({'st': st, 'at': t, 'until': min(t + wait, s1), 'off': self.caller_off()})
                        t += wait
                    t += rng.uniform(*a.roam_gap)
        for r in runs:
            self.run(r['f'], a.kind, callers_audible=a.audible, qsy=r['qsy'], t_start=r['t0'],
                     t_end=r['t1'], hoppers=r['visits'], R=r['R'], draw=r['w'])

    # ---- junk: what a real band adds that is no call (--junk N) ----------
    def junk_stations(self, slots):
        a, rng = self.a, self.rng
        if not a.junk:
            return
        span = a.rate * 0.42
        frags = ['EEE', 'TTT', 'QRL?', 'QRL', '?', 'AGN', 'NR?', 'CL?', 'TU', 'R', '5NN', 'QRZ?', 'E E', 'II',
                 'TEST', 'K', 'DE', '73']
        for j in range(a.junk):
            st = Station(len(self.stations) + 1, '#J%d' % j,
                         self.op(12, 40, hand=rng.choice([0.0, 0.1, 0.2])),
                         rng.uniform(a.snr[0] - 8, a.snr[1]), rng.choice(a.presets),
                         a.seed * 1000 + len(self.stations) + 1)
            self.stations.append(st)
            f = rng.choice(slots) + rng.gauss(0, 60) if rng.random() < 0.5 else a.center + rng.uniform(-span, span)
            t = rng.uniform(0, a.dur)
            while t < a.dur - 10:
                r = rng.random()
                if r < 0.4:
                    txt = rng.choice(frags)
                elif r < 0.8:
                    txt = ' '.join(''.join(rng.choice('ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789')
                                           for _ in range(rng.randint(1, 6))) for _ in range(rng.randint(1, 3)))
                else:
                    txt = 'T' * rng.randint(1, 3)               # a tune-up, a carrier's bits
                e = self.send(st, txt, t, f + rng.gauss(0, 5), 'junk')
                if e is None:
                    break
                t = e + rng.expovariate(1.0 / rng.choice([5.0, 30.0, 120.0]))


def poisson(rng, lam):
    L, k, p = math.exp(-lam), 0, 1.0
    while True:
        p *= rng.random()
        if p <= L:
            return k
        k += 1


class Calls:
    """MASTER.SCP's calls split into a dev and a test pool by a hash (a call
    is in one pool only), plus look-alike calls MASTER.SCP does not know."""

    def __init__(self, scp, split):
        allc = []
        with open(scp, errors='replace') as f:
            for line in f:
                c = line.strip().upper()
                if not c or c.startswith('#') or not CALL_RE.match(c):
                    continue
                allc.append(c)
        self.scp = set(allc)
        h = lambda c: int(hashlib.sha1(c.encode()).hexdigest(), 16) % 10
        self.scp_pool = [c for c in allc if (h(c) < 7) == (split == 'dev')]
        self.prefixes = sorted({re.match(r'^[A-Z0-9]*?[0-9]', c).group(0) for c in allc
                                if re.match(r'^[A-Z0-9]*?[0-9]', c)})
        self.split, self.h = split, h
        self._by_len = {}

    def by_len(self, L):
        if L not in self._by_len:
            self._by_len[L] = [c for c in self.scp_pool if len(c) == L] or self.scp_pool
        return self._by_len[L]

    def fake(self, rng):
        for _ in range(1000):
            p = rng.choice(self.prefixes)
            s = ''.join(rng.choice('ABCDEFGHIJKLMNOPQRSTUVWXYZ') for _ in range(rng.randint(1, 3)))
            c = p + s
            if rng.random() < 0.05:
                c += '/P'
            if c not in self.scp and CALL_RE.match(c) and (self.h(c) < 7) == (self.split == 'dev'):
                return c
        raise RuntimeError('no fake call')

    @staticmethod
    def name(c):
        names = ['DAN', 'JOHN', 'PETE', 'BOB', 'JAN', 'TOM', 'ANN', 'JIM', 'MIKE', 'LEE', 'RON', 'JOE']
        return names[int(hashlib.md5(c.encode()).hexdigest(), 16) % len(names)]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('outdir')
    ap.add_argument('--kind', default='contest', choices=['contest', 'cwt', 'ragchew', 'split', 'skip'])
    ap.add_argument('--mode', default='cw', choices=['cw', 'rtty'])
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--split', default='dev', choices=['dev', 'test'])
    ap.add_argument('--scp', default='/var/tmp/skimmer-iq/callev/20m-20261128-19/master.scp')
    ap.add_argument('--dur', type=float, default=600.0)
    ap.add_argument('--runs', type=int, default=8, help='runners (or QSO frequencies)')
    ap.add_argument('--spacing', type=float, default=400.0, help='min Hz between runners')
    ap.add_argument('--activity', type=float, default=0.8, help='new callers a cycle (mean)')
    ap.add_argument('--audible', type=float, default=0.8, help='share of callers heard')
    ap.add_argument('--snr', default='0:25', help='runners\' SNR range, dB in 500 Hz')
    ap.add_argument('--presets', default='ccir-good,midlat-quiet,ccir-good,midlat-quiet,ccir-moderate',
                    help='a station draws one (repeat one to weigh it)')
    ap.add_argument('--nonscp', type=float, default=0.1)
    ap.add_argument('--hoppers', type=int, default=0)
    ap.add_argument('--qsy', action='store_true')
    ap.add_argument('--qsy-frac', type=float, default=0.0, help='share of runners that QSY once')
    ap.add_argument('--center', type=float, default=14030000.0)
    ap.add_argument('--rate', type=int, default=48000)
    ap.add_argument('--start-unix', type=float, default=1797000000.0)
    ap.add_argument('--runner-life', default=None, help='LO:HI s a runner stays on its slot (default: the whole scene)')
    ap.add_argument('--runner-gap', default='30:600', help='LO:HI s between runners on a slot (with --runner-life)')
    ap.add_argument('--caller-snr', default=None, help='LO:HI dB callers\' SNR against the runners\' range (default -6:6)')
    ap.add_argument('--junk', type=int, default=0, help='stations that send no call: fragments, random letters, tune-ups')
    ap.add_argument('--call-len', default=None,
                    help='calls\' lengths as LEN:WEIGHT,… (CQWW 2026 spotted: 3:.03,4:.57,5:.27,6:.13)')
    ap.add_argument('--qso-gap', default=None, help='LO:HI s more after each QSO (a slower run)')
    ap.add_argument('--pile', type=float, default=1.0, help='extra callers answering at once (mean)')
    ap.add_argument('--hop-every', type=float, default=0.0, help='S&P hoppers over the whole scene, a runner every ~S s')
    ap.add_argument('--roam', type=int, default=0,
                    help='S&P stations calling one live runner after another (each heard or not as a station)')
    ap.add_argument('--roam-wait', default='20:90', help='LO:HI s a roaming caller waits on a runner before it moves on')
    ap.add_argument('--roam-gap', default='5:60', help='LO:HI s a roaming caller takes to find the next runner')
    ap.add_argument('--runner-sp', type=float, default=0.0,
                    help='share of runners that call others (as --roam) before and after their own run')
    ap.add_argument('--runner-sp-span', type=float, default=None,
                    help='those runners call others only this many s before and after their run (default: the whole scene)')
    ap.add_argument('--attract', type=float, default=0.0,
                    help='with --roam: each run a lognormal weight (sigma S) for the callers it draws — busy and idle runners')
    ap.add_argument('--off-wide', type=float, default=0.0, help='share of callers 40–250 Hz off the runner')
    a = ap.parse_args()
    a.snr = tuple(float(x) for x in a.snr.split(':'))
    if a.mode == 'rtty' and a.kind == 'cwt':
        raise SystemExit('cwt is a CW kind')
    a.presets = a.presets.split(',')
    pr = lambda v: tuple(float(x) for x in v.split(':')) if v else None
    a.runner_life, a.runner_gap, a.caller_snr = pr(a.runner_life), pr(a.runner_gap), pr(a.caller_snr)
    a.qso_gap = pr(a.qso_gap)
    a.roam_wait, a.roam_gap = pr(a.roam_wait), pr(a.roam_gap)
    a.call_len = [(int(x.split(':')[0]), float(x.split(':')[1])) for x in a.call_len.split(',')] if a.call_len else None
    rng = random.Random(a.seed * 7919 + (0 if a.split == 'dev' else 104729))
    sc = Scene(a, rng, Calls(a.scp, a.split))
    sc.build()
    os.makedirs(a.outdir, exist_ok=True)
    # one mixer station a (station, frequency): a runner that QSYs or a
    # hopper calling several runners gets an id (vid) — its own WAV and its
    # own channel realisation — for each frequency it used
    vids = {}
    for k in sc.keys:
        vids.setdefault((k[0], k[1]), len(vids) + 1)
    by_sid = {st.sid: st for st in sc.stations}
    with open(os.path.join(a.outdir, 'stations.tsv'), 'w') as f:
        f.write('#dur %.1f\n' % a.dur)
        for (sid, hz), vid in sorted(vids.items(), key=lambda kv: kv[1]):
            st = by_sid[sid]
            f.write('%d\t%s\t%.1f\t1000\t%.1f\t0\t%s\t%d\n'
                    % (vid, st.call, hz, st.snr, st.preset, a.seed * 100000 + vid))
    with open(os.path.join(a.outdir, 'keys.tsv'), 'w') as f:
        for k in sorted(sc.keys, key=lambda k: (vids[(k[0], k[1])], k[2])):
            if len(k) > 4:                           # RTTY: a piece of FSK, its tone off the centre
                f.write('%d\t%.5f\t%.5f\t%.1f\n' % (vids[(k[0], k[1])], k[2], k[3], k[4]))
            else:
                f.write('%d\t%.4f\t%.4f\n' % (vids[(k[0], k[1])], k[2], k[3]))
    for t in sc.truth:
        t['vid'] = vids.get((t['sta'], t['hz']))
    if sc.rtty:                                      # an RTTY frequency is its mark (as spotted)
        for t in sc.truth:
            t['hz'] = round(t['hz'] + 85.0, 1)
        for g in sc.segments:
            g['hz'] = round(g['hz'] + 85.0, 1)
    with open(os.path.join(a.outdir, 'truth.jsonl'), 'w') as f:
        for t in sorted(sc.truth, key=lambda t: t['t0']):
            f.write(json.dumps(t) + '\n')
    with open(os.path.join(a.outdir, 'segments.jsonl'), 'w') as f:
        for s in sc.segments:
            s['t0'], s['t1'] = round(s['t0'], 3), round(s['t1'], 3)
            f.write(json.dumps(s) + '\n')
    p = dict(vars(a))
    p['scp_calls'] = len(sc.calls.scp)
    p['scp_in_scene'] = sum(1 for s in sc.stations if s.call in sc.calls.scp)
    p['stations'] = len(sc.stations)
    with open(os.path.join(a.outdir, 'scene.json'), 'w') as f:
        json.dump(p, f, indent=1)


if __name__ == '__main__':
    main()
