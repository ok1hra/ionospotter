// rx-dsp.js — Fast RX's sound, for the shortest delay (docs/FASTRX.md).
//
// The board sends 12 kHz IQ a millisecond at a time (fastrx.h). Here, in the
// AudioWorklet (rx-worklet.js), in a ScriptProcessor where the page is not a
// secure context (rx.js), and in the node gate (tests/rx-dsp.js):
//   a jitter buffer as short as the link allows (its target from rx.js: the
//   arrivals' spread), a windowed-sinc resampler from 12 kHz to the card's
//   rate whose ratio holds the buffer at its target (±0.5 %), the channel
//   filter as Butterworth IIR sections — CW: a low-pass of half the width
//   around the tuned frequency, then the pitch; USB/LSB: the same low-pass
//   moved to the passband's middle and back, the real part; AM: the
//   envelope — an AGC without look-ahead, the S-meter's level before it.
// IIR, not the waterfall's linear-phase FIR: the same width for a tenth of
// the delay (CW 250 Hz ≈ 3 ms against 26; SSB ≈ 0.4 ms against 16.5).
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

(function (root) {
  const TAU = 2 * Math.PI;

  // Butterworth low-pass of order n (even) at fc for rate fs: biquads, the
  // bilinear transform with the cutoff prewarped.
  function butterLP(n, fc, fs) {
    const k = Math.tan(Math.PI * Math.min(fc, 0.45 * fs) / fs);
    const out = [];
    for (let i = 0; i < n / 2; i++) {
      const q = 1 / (2 * Math.cos(Math.PI * (2 * i + 1) / (2 * n)));
      const norm = 1 / (1 + k / q + k * k);
      out.push({
        b0: k * k * norm, b1: 2 * k * k * norm, b2: k * k * norm,
        a1: 2 * (k * k - 1) * norm, a2: (1 - k / q + k * k) * norm,
      });
    }
    return out;
  }

  // Chebyshev type I low-pass, order n (even), ripple rip dB, its ripple band
  // ending at fc: sharper than Butterworth for a little more delay at the
  // edge — SSB's other sideband 40 dB down 450 Hz past the edge (order 8)
  function chebyLP(n, rip, fc, fs) {
    const K = Math.tan(Math.PI * Math.min(fc, 0.45 * fs) / fs);
    const eps = Math.sqrt(Math.pow(10, rip / 10) - 1);
    const mu = Math.asinh(1 / eps) / n;
    const out = [];
    for (let i = 0; i < n / 2; i++) {
      const th = Math.PI * (2 * i + 1) / (2 * n);
      const sg = -Math.sinh(mu) * Math.sin(th), om = Math.cosh(mu) * Math.cos(th);
      const w0 = Math.hypot(sg, om) * K, q = Math.hypot(sg, om) / (-2 * sg);
      const norm = 1 / (1 + w0 / q + w0 * w0);
      out.push({
        b0: w0 * w0 * norm, b1: 2 * w0 * w0 * norm, b2: w0 * w0 * norm,
        a1: 2 * (w0 * w0 - 1) * norm, a2: (1 - w0 / q + w0 * w0) * norm,
      });
    }
    return out;
  }

  // A cascade run on a complex stream (the same real sections on I and Q).
  class CBiquads {
    constructor(sections) {
      this.s = sections;
      this.z = new Float64Array(sections.length * 4);   // I: z1 z2, Q: z1 z2
    }
    run(x, y) {                      // one sample in, [i, q] out (in place in o)
      let i = x, q = y;
      const z = this.z;
      for (let k = 0; k < this.s.length; k++) {
        const c = this.s[k], o = 4 * k;
        const yi = c.b0 * i + z[o];
        z[o] = c.b1 * i - c.a1 * yi + z[o + 1];
        z[o + 1] = c.b2 * i - c.a2 * yi;
        const yq = c.b0 * q + z[o + 2];
        z[o + 2] = c.b1 * q - c.a1 * yq + z[o + 3];
        z[o + 3] = c.b2 * q - c.a2 * yq;
        i = yi; q = yq;
      }
      this.i = i; this.q = q;
    }
  }

  // The group delay of a cascade at f (Hz), seconds — what the page shows.
  function groupDelay(sections, f, fs) {
    const w = TAU * f / fs, dw = 1e-4;
    const ph = (ww) => {
      let p = 0;
      for (const c of sections) {
        const nr = c.b0 + c.b1 * Math.cos(-ww) + c.b2 * Math.cos(-2 * ww);
        const ni = c.b1 * Math.sin(-ww) + c.b2 * Math.sin(-2 * ww);
        const dr = 1 + c.a1 * Math.cos(-ww) + c.a2 * Math.cos(-2 * ww);
        const di = c.a1 * Math.sin(-ww) + c.a2 * Math.sin(-2 * ww);
        p += Math.atan2(ni, nr) - Math.atan2(di, dr);
      }
      return p;
    };
    let d = ph(w + dw) - ph(w);
    while (d > Math.PI) d -= TAU;
    while (d < -Math.PI) d += TAU;
    return -d / dw / fs;
  }

  const TAPS = 8;                    // the resampler: ± 8 input samples (0.67 ms)

  class Rx {
    constructor(rate) {
      this.fs = rate;                // the card's rate
      this.in = 12000;
      this.cap = 12000 * 4;          // 4 s of IQ
      this.bi = new Float32Array(this.cap);
      this.bq = new Float32Array(this.cap);
      this.w = 0;                    // written (samples, ever)
      this.r = TAPS;                 // the read position (fractional, ever)
      this.target = 0.02 * 12000;    // samples the buffer holds
      this.ratio = 1;
      this.playing = false;
      this.under = 0; this.over = 0; this.drops = 0;
      this.win = new Float64Array(2 * TAPS);
      this.setMode('cw', 250, 600, 0);
      this.agc = 1e-4; this.gain = 0.6;
      this.lvl = 0; this.lvlN = 0; this.lvlMax = 0;
      this.ph = 0;                   // the pitch oscillator's phase
      this.pm = 0;                   // … the passband's middle's
      this.dc = 0;                   // AM: the carrier, taken out
      this.mute = false;
      this.lastIdx = null;
    }

    // mode cw | usb | lsb | am; bw (Hz); pitch (CW, Hz); lo (SSB: the
    // passband's low edge off the dial, Hz)
    setMode(mode, bw, pitch, lo) {
      this.mode = mode;
      this.bw = bw;
      this.pitch = pitch;
      this.lo = lo || 150;
      const half = bw / 2;
      // CW: Butterworth 4 (little delay, no ringing on the keying); SSB, AM:
      // Chebyshev 8 (the other sideband)
      this.sect = mode === 'cw' ? butterLP(4, Math.max(half, 20), this.fs)
                                : chebyLP(8, 0.5, Math.max(half, 100), this.fs);
      this.flt = new CBiquads(this.sect);
      // the passband's middle off the tuned frequency (complex shift there and back)
      this.mid = mode === 'usb' ? this.lo + bw / 2 : mode === 'lsb' ? -(this.lo + bw / 2) : 0;
      this.delayS = groupDelay(this.sect, Math.min(half * 0.5, 100), this.fs);
    }

    // n IQ samples (interleaved floats, 12 kHz) as they came; idx: the board's
    // index of the first (low 32 bits) — a gap is filled with zeros
    push(iq, n, idx) {
      if (this.lastIdx !== null && idx !== undefined) {
        const gap = (idx - this.lastIdx) >>> 0;
        if (gap >= 0x80000000) return;                              // behind: already had it
        if (gap > 0 && gap < 12000) {
          for (let k = 0; k < gap; k++) { this.put(0, 0); }
          this.drops += gap;
        }
      }
      if (idx !== undefined) this.lastIdx = (idx + n) >>> 0;
      for (let k = 0; k < n; k++) this.put(iq[2 * k], iq[2 * k + 1]);
    }
    put(i, q) {
      const p = this.w % this.cap;
      this.bi[p] = i; this.bq[p] = q;
      this.w++;
      if (this.w - this.r > this.cap - 2 * TAPS - 2) {            // full: keep the newest
        this.r = this.w - this.target;
        this.over++;
      }
    }
    fill() { return this.w - this.r - TAPS; }                      // samples in hand

    // the card's next n samples into out (Float32Array)
    render(out, n) {
      const step0 = this.in / this.fs;
      for (let k = 0; k < n; k++) {
        if (!this.playing) {
          if (this.fill() >= this.target) { this.playing = true; } else { out[k] = 0; continue; }
        }
        if (this.fill() < 1) {                                       // ran dry: wait to refill
          this.playing = false;
          this.under++;
          out[k] = 0;
          continue;
        }
        // the ratio holds the buffer at its target, slowly (≤ 0.5 %)
        if ((k & 63) === 0) {
          const err = (this.fill() - this.target) / Math.max(this.target, 24);
          const want = 1 + Math.max(-0.005, Math.min(0.005, 0.01 * err));
          this.ratio += 0.05 * (want - this.ratio);
          if (this.fill() > this.target + Math.max(0.03 * this.in, this.target)) {   // far over: jump
            this.r = this.w - TAPS - this.target;
            this.over++;
          }
        }
        // windowed sinc at r (input is band-limited to ±6 kHz, the output ≥ 12 kHz)
        const r0 = Math.floor(this.r), fr = this.r - r0;
        let si = 0, sq = 0, sw = 0;
        for (let t = -TAPS + 1; t <= TAPS; t++) {
          const x = t - fr;
          const s = x === 0 ? 1 : Math.sin(Math.PI * x) / (Math.PI * x);
          const wv = 0.5 + 0.5 * Math.cos(Math.PI * x / TAPS);
          const c = s * wv;
          const p = (r0 + t) % this.cap;
          si += c * this.bi[p]; sq += c * this.bq[p]; sw += c;
        }
        si /= sw; sq /= sw;
        this.r += step0 * this.ratio;
        out[k] = this.demod(si, sq);
      }
    }

    demod(i, q) {
      // to the passband's middle (SSB), the low-pass, back: a complex band-pass
      let mc = 1, ms = 0;
      if (this.mid) {
        this.pm += TAU * this.mid / this.fs;
        if (this.pm > TAU) this.pm -= TAU; else if (this.pm < -TAU) this.pm += TAU;
        mc = Math.cos(this.pm); ms = Math.sin(this.pm);
        const x = i * mc + q * ms, y = q * mc - i * ms;            // × e^{−jφ}
        i = x; q = y;
      }
      this.flt.run(i, q);
      i = this.flt.i; q = this.flt.q;
      let a;
      const p2 = i * i + q * q;
      if (this.mode === 'am') {
        const e = Math.sqrt(p2);
        this.dc += 0.0005 * (e - this.dc);
        a = e - this.dc;
      } else if (this.mode === 'cw') {
        this.ph += TAU * this.pitch / this.fs;
        if (this.ph > TAU) this.ph -= TAU;
        a = i * Math.cos(this.ph) - q * Math.sin(this.ph);
      } else {
        a = i * mc - q * ms;                                         // Re(× e^{+jφ})
      }
      // the S-meter: the passband's loudest 10 ms before the AGC
      this.lvl += p2;
      if (++this.lvlN >= this.fs / 100) {
        this.lvlMax = Math.max(this.lvlMax, this.lvl / this.lvlN);
        this.lvl = 0; this.lvlN = 0;
      }
      // the AGC: a peak follower, attack ~2 ms, decay ~1.5 s
      const m = Math.abs(a);
      if (m > this.agc) this.agc += (m - this.agc) * (1 - Math.exp(-1 / (0.002 * this.fs)));
      else this.agc *= Math.exp(-1 / (1.5 * this.fs));
      if (this.agc < 1e-7) this.agc = 1e-7;
      const o = this.mute ? 0 : this.gain * a / this.agc * 0.5;
      return Math.max(-1, Math.min(1, o));
    }

    // the S-meter's dBFS since the last call (null: nothing yet)
    level() {
      const v = this.lvlMax;
      this.lvlMax = 0;
      return v > 0 ? 10 * Math.log10(v) : null;
    }
    stats() {
      return { fill_ms: 1000 * this.fill() / this.in, target_ms: 1000 * this.target / this.in,
               ratio: this.ratio, under: this.under, over: this.over, drops: this.drops,
               filter_ms: 1000 * this.delayS, playing: this.playing };
    }
  }

  // The palettes' audio from the IQ (rx.js: CW and RTTY at a 600 Hz tone,
  // JTTY as USB audio; the gate jtty-browser): 12 kHz IQ in, 8 kHz real audio
  // out, 160 samples at a time to deliver(out, want()) while want() is truthy.
  // An output sample falls on an input one or half way between two: a windowed
  // sinc for each of the two (flat to 3.1 kHz). A line between the neighbours
  // damps every other sample's treble, an image 22 dB under the signal: OHF's
  // G7 needs more (docs/OHF.md, gate ohf-browser).
  const FEED_T = 24, FEED_FC = 3800 / 12000;
  const FEED_TAPS = [0, 0.5].map((pos) => Float64Array.from({ length: 2 * FEED_T }, (_, i) => {
    const d = pos + FEED_T - 1 - i, x = 2 * FEED_FC * d;
    return 2 * FEED_FC * (x === 0 ? 1 : Math.sin(Math.PI * x) / (Math.PI * x)) *
           (0.42 + 0.5 * Math.cos(Math.PI * d / FEED_T) + 0.08 * Math.cos(2 * Math.PI * d / FEED_T));
  }));
  function makeFeed(shiftHz, lpHz, outHz, want, deliver) {
    const F_IN = 12000;
    let flt = null, ps = 0, po = 0, pos = 0, at = 0, agc = 1e-4, buf = new Float32Array(160), n = 0;
    const dps = 2 * Math.PI * shiftHz / F_IN, dpo = 2 * Math.PI * outHz / F_IN;
    const L = 2 * FEED_T, hist = new Float64Array(2 * L);   // the last L samples, twice: a window in one piece
    function reset() { flt = null; hist.fill(0); }
    function push(iq, cnt) {
      const w = want();
      if (!w) return;
      if (!flt) flt = mkFilter(lpHz);
      for (let k = 0; k < cnt; k++) {
        let x = iq[2 * k], y = iq[2 * k + 1];
        if (dps) {                                         // × e^{−jφs}
          ps += dps; if (ps > 2 * Math.PI) ps -= 2 * Math.PI;
          const c = Math.cos(ps), sn = Math.sin(ps);
          const xr = x * c + y * sn; y = y * c - x * sn; x = xr;
        }
        flt.run(x, y);
        po += dpo; if (po > 2 * Math.PI) po -= 2 * Math.PI;
        const cur = flt.i * Math.cos(po) - flt.q * Math.sin(po);   // Re{(i + jq)·e^{jφo}}
        hist[at] = hist[at + L] = cur;
        at = (at + 1) % L;                                 // now the oldest
        while (pos < 1) {
          const tp = FEED_TAPS[pos ? 1 : 0];
          let v = 0;
          for (let i = 0; i < L; i++) v += tp[i] * hist[at + i];
          const m = Math.abs(v);
          agc = m > agc ? agc + (m - agc) * 0.01 : agc * 0.99995;
          if (agc < 1e-7) agc = 1e-7;
          buf[n++] = Math.max(-1, Math.min(1, 0.3 * v / agc));
          if (n === buf.length) {
            const out = buf;
            buf = new Float32Array(160);
            n = 0;
            deliver(out, w);
          }
          pos += 1.5;
        }
        pos -= 1;
      }
    }
    return { push, reset };
  }
  function mkFilter(lpHz) {
    const s = butterLP(4, lpHz, 12000);
    const z = new Float64Array(s.length * 4);
    const f = { i: 0, q: 0 };
    f.run = (x, y) => {
      let i = x, qq = y;
      for (let k = 0; k < s.length; k++) {
        const c = s[k], o = 4 * k;
        const yi = c.b0 * i + z[o];
        z[o] = c.b1 * i - c.a1 * yi + z[o + 1];
        z[o + 1] = c.b2 * i - c.a2 * yi;
        const yq = c.b0 * qq + z[o + 2];
        z[o + 2] = c.b1 * qq - c.a1 * yq + z[o + 3];
        z[o + 3] = c.b2 * qq - c.a2 * yq;
        i = yi; qq = yq;
      }
      f.i = i; f.q = qq;
    };
    return f;
  }

  const feed = makeFeed;
  const api = { Rx, butterLP, chebyLP, groupDelay, feed };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.RxDsp = api;
})(typeof globalThis !== 'undefined' ? globalThis : this);
