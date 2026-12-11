// rtty-dec.js — IonoTTY's RTTY decoders A ("ML") and B ("ATC + Bayes") in
// JavaScript, for the RTTY palette's merge (web/rtty-merge.js).
//
// A port of OK2ZAW's IonoTTY core/rtty_dec.c and core/front.c (ok2zaw/IonoTTY
// c5d6a1c, GPL-3.0-or-later; VENDOR.md), which is itself a port of this
// project's src/engine/decode_rtty.c with IonoTTY's own additions: the tuned
// mode, the soft frame sync with a flywheel, the per-tone likelihood slicer
// (ML), the timing-marginal bit LLRs (Bayes) and the squelch on the bits'
// certainty. The algorithm and its constants are IonoTTY's, step for step;
// the C file's float arrays are Float32Array here. What is added: each
// character carries `t`, the audio sample its start bit began at (the clock
// the palette's other decoders count), so the merge can line them up.
//
// IonoTTY runs both on the operator's tuned pair (MMTTY mode):
//   A: sync, ml, sq_llr 5, sq_q 2.5
//   B: sync, ATC + bayes, sq_llr 2, sq_q 2.5
// create('A' | 'B', { rate, toneHz, reverse, usos }) gives that decoder with
// its front end; push(f32 audio) → characters { ch, code, conf, p, t }.
//
// Copyright (C) 2026 Jan OK2ZAW (IonoTTY), Dan Pech OK1HRA (this port).
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

const IonoRtty = (() => {
  const RT_FFT = 128, RT_HOP = 32, RT_TONE_WIN = 2, RT_MS_MAX = 256, RT_PEND = 24;
  const RT_ACQ_RATIO = 8.0, RT_REL_RATIO = 3.0, RT_REL_SECS = 2.0;
  const RT_OK_BAR = 0.55, RT_OK_CLOSE = 0.35, RT_CORR_BAR = -0.35, RT_CORR_CLOSE = -0.15;
  const RT_PRES_BAR = 0.35, RT_ACQ_PROVE = 1.2, RT_SETTLE = 0.7;
  const ITA2_FIGS = 0x1B, ITA2_LTRS = 0x1F, ITA2_SP = 0x04;
  const LTRS = ['', 'E', '\n', 'A', ' ', 'S', 'I', 'U', '\r', 'D', 'R', 'J', 'N', 'F', 'C', 'K',
                'T', 'Z', 'L', 'W', 'H', 'Y', 'P', 'Q', 'O', 'B', 'G', '', 'M', 'X', 'V', ''];
  const FIGS = ['', '3', '\n', '-', ' ', '\x07', '8', '7', '\r', '$', '4', '\'', ',', '!', ':', '(',
                '5', '"', ')', '2', '#', '6', '0', '1', '9', '?', '&', '', '.', '/', ';', ''];
  const f = Math.fround;
  const TWO_PI = 2 * Math.PI;

  // ---- front.c: real audio → complex baseband, the pair's centre at 0 Hz ------------
  function frontMinRate(shift, capture) {
    const r = 2.0 * (Math.abs(shift) / 2.0 + capture + 60.0);
    return r < 500.0 ? 500.0 : r;
  }
  class Front {
    constructor(fs, mark, space, minRate) {
      this.fs = fs;
      this.decim = Math.max(1, Math.floor(fs / (minRate > 1 ? minRate : 500.0)));
      this.outRate = fs / this.decim;
      this.ntaps = 48 * this.decim + 1;
      this.taps = new Float32Array(this.ntaps);
      this.ring = new Float32Array(this.ntaps * 4);
      this.rpos = 0; this.phaseCnt = 0; this.ph = 0;
      // Blackman windowed sinc, cutoff 0.42 × out rate, unity DC gain
      const fc = 0.42 * this.outRate / fs, m = this.ntaps - 1, tmp = new Float64Array(this.ntaps);
      let sum = 0;
      for (let i = 0; i <= m; i++) {
        const k = i - m / 2.0;
        const s = Math.abs(k) < 1e-9 ? 2.0 * fc : Math.sin(TWO_PI * fc * k) / (Math.PI * k);
        const w = 0.42 - 0.5 * Math.cos(TWO_PI * i / m) + 0.08 * Math.cos(2 * TWO_PI * i / m);
        tmp[i] = f(s * w);
        sum += s * w;
      }
      for (let i = 0; i <= m; i++) this.taps[i] = f(tmp[i] / sum);
      this.setTones(mark, space);
    }
    // the pair moved (the palette's AFC, REV): the mix follows, nothing restarts
    setTones(mark, space) {
      this.dph = TWO_PI * 0.5 * (mark + space) / this.fs;
      this.flip = mark < space;
    }
    // audio → interleaved I/Q frames at outRate
    process(x) {
      const N = this.ntaps, out = [];
      for (let i = 0; i < x.length; i++) {
        const re = f(x[i] * Math.cos(this.ph));
        let im = f(-x[i] * Math.sin(this.ph));
        if (this.flip) im = -im;
        this.ph += this.dph;
        if (this.ph > TWO_PI) this.ph -= TWO_PI;
        const r = this.ring;
        r[2 * this.rpos] = re; r[2 * this.rpos + 1] = im;
        r[2 * (this.rpos + N)] = re; r[2 * (this.rpos + N) + 1] = im;
        this.rpos = (this.rpos + 1) % N;
        if (++this.phaseCnt >= this.decim) {
          this.phaseCnt = 0;
          const o = 2 * this.rpos;
          let sr = 0, si = 0;
          for (let k = 0; k < N; k++) { sr += r[o + 2 * k] * this.taps[k]; si += r[o + 2 * k + 1] * this.taps[k]; }
          out.push(f(2.0 * sr), f(2.0 * si));
        }
      }
      return out;
    }
  }

  // ---- rtty_dec.c ------------------------------------------------------------------
  const UART_HUNT = 0, UART_START = 1, UART_DATA = 2, UART_WAIT = 3;
  const newUart = () => ({ phase: UART_HUNT, t: 0, nextPt: 0, bit: 0, code: 0, okEma: 0, prevMark: 1 });
  const uartReset = (u) => { u.phase = UART_HUNT; u.prevMark = 1; };
  function uartStep(u, mark, bitLen, stopWait) {
    let framed = -1;
    switch (u.phase) {
      case UART_WAIT:
        u.t += 1.0;
        if (u.t >= u.nextPt) u.phase = UART_HUNT;
        break;
      case UART_HUNT:
        if (u.prevMark && !mark) { u.phase = UART_START; u.t = 0.0; }
        break;
      case UART_START:
        u.t += 1.0;
        if (u.t >= 0.5 * bitLen) {
          if (!mark) { u.phase = UART_DATA; u.bit = 0; u.code = 0; u.nextPt = 1.5 * bitLen; } else u.phase = UART_HUNT;
        }
        break;
      case UART_DATA:
        u.t += 1.0;
        if (u.t >= u.nextPt) {
          if (u.bit < 5) {
            if (mark) u.code |= 1 << u.bit;
            u.bit++;
            u.nextPt = (1.5 + u.bit) * bitLen;
          } else {
            if (mark) {
              u.okEma += 0.15 * (1.0 - u.okEma);
              framed = u.code;
              if (stopWait > 0) { u.phase = UART_WAIT; u.nextPt = u.t + stopWait * bitLen; break; }
            } else {
              u.okEma += 0.15 * (0.0 - u.okEma);
            }
            u.phase = UART_HUNT;
          }
        }
        break;
    }
    u.prevMark = mark;
    return framed;
  }

  function fft128(re, im, cs, sn) {
    const n = RT_FFT;
    for (let i = 1, j = 0; i < n; i++) {
      let bit = n >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) {
        let t = re[i]; re[i] = re[j]; re[j] = t;
        t = im[i]; im[i] = im[j]; im[j] = t;
      }
    }
    for (let len = 2; len <= n; len <<= 1) {
      const step = n / len;
      for (let i = 0; i < n; i += len) {
        for (let k = 0; k < len / 2; k++) {
          const wr = cs[k * step], wi = -sn[k * step];
          const a = i + k, b = i + k + len / 2;
          const xr = f(f(re[b] * wr) - f(im[b] * wi));
          const xi = f(f(re[b] * wi) + f(im[b] * wr));
          re[b] = re[a] - xr; im[b] = im[a] - xi;
          re[a] += xr; im[a] += xi;
        }
      }
    }
  }

  function nthSmallest(v, n, k) {
    let lo = 0, hi = n - 1;
    while (lo < hi) {
      const pivot = v[(lo + hi) >> 1];
      let i = lo, j = hi;
      while (i <= j) {
        while (v[i] < pivot) i++;
        while (v[j] > pivot) j--;
        if (i <= j) {
          const t = v[i]; v[i] = v[j]; v[j] = t;
          i++;
          if (j === 0) break;
          j--;
        }
      }
      if (k <= j) hi = j;
      else if (k >= i) lo = i;
      else break;
    }
    return v[k];
  }

  function lnI0(x) {
    x = Math.abs(x);
    if (x < 3.75) {
      const t = (x / 3.75) * (x / 3.75);
      return Math.log(1.0 + t * (3.5156229 + t * (3.0899424 + t * (1.2067492 + t * (0.2659732 +
                      t * (0.0360768 + t * 0.0045813))))));
    }
    const t = 3.75 / x;
    return x - 0.5 * Math.log(x) + Math.log(0.39894228 + t * (0.01328592 + t * (0.00225319 + t * (-0.00157565 +
                      t * (0.00916281 + t * (-0.02057706 + t * (0.02635537 + t * (-0.01647633 +
                      t * 0.00392377))))))));
  }
  const lse = (a, b) => (a > b ? a + Math.log1p(Math.exp(b - a)) : b + Math.log1p(Math.exp(a - b)));
  const lnSig = (x) => (x > 0 ? -Math.log1p(Math.exp(-x)) : x - Math.log1p(Math.exp(x)));

  class Decoder {
    // p: rate, baud, shift, capture_hz, uos, raw, rev, tuned, afc, nosq,
    //    stop_wait, no_atc, ml, sq_q, sq_llr, sync, sub, bayes
    constructor(p) {
      this.prm = { ...p };
      this.rate = p.rate > 0 ? p.rate : 500.0;
      this.baud = p.baud > 0 ? p.baud : 45.45;
      this.half = (p.shift > 0 ? p.shift : 170.0) / 2.0;
      this.bitLen = this.rate / this.baud;
      let ms = (p.sub > 1 && p.sync ? this.bitLen / p.sub : this.bitLen) + 0.5;
      ms = Math.min(RT_MS_MAX, Math.max(2, ms));
      this.msLen = Math.floor(ms);
      const binHz = this.rate / RT_FFT;
      const lim = this.rate / 2.0 - this.half - RT_TONE_WIN * binHz;
      this.capture = p.capture_hz > 0 ? Math.min(p.capture_hz, lim) : lim;
      if (this.capture < binHz) this.capture = binHz;
      this.fre = new Float32Array(RT_FFT); this.fim = new Float32Array(RT_FFT);
      this.twC = new Float32Array(RT_FFT); this.twS = new Float32Array(RT_FFT); this.win = new Float32Array(RT_FFT);
      for (let i = 0; i < RT_FFT; i++) {
        this.win[i] = f(0.5 - 0.5 * Math.cos(f(2.0 * Math.PI * i / (RT_FFT - 1))));
        this.twC[i] = Math.cos(f(2.0 * Math.PI * i / RT_FFT));
        this.twS[i] = Math.sin(f(2.0 * Math.PI * i / RT_FFT));
      }
      this.wbuf = new Float32Array(2 * RT_FFT);
      this.wpos = 0; this.wfill = 0; this.hopFill = 0;
      this.psd = new Float64Array(RT_FFT);
      this.primed = false;
      this.alpha = RT_HOP / (this.rate * 0.8);
      this.kPk = 1.0 - Math.exp(-1.0 / (this.rate * 2.5));
      this.kCorr = 1.0 - Math.exp(-1.0 / (this.rate * 1.0));
      this.kPres = 1.0 - Math.exp(-1.0 / (this.rate * 0.06));
      this.acq = 0; this.centerHz = 0; this.pairQ = 0; this.lostS = 0;
      this.phM = 0; this.phS = 0;
      this.mr = new Float32Array(RT_MS_MAX); this.mi = new Float32Array(RT_MS_MAX);
      this.sr = new Float32Array(RT_MS_MAX); this.si = new Float32Array(RT_MS_MAX);
      this.msPos = 0; this.msumR = 0; this.msumI = 0; this.ssumR = 0; this.ssumI = 0;
      this.mpk = 0; this.spk = 0;
      this.cM = 0; this.cS = 0; this.cMs = 0; this.cMm = 0; this.cSs = 0; this.corr = 0;
      this.presence = 0; this.acqSamps = 0;
      this.uart = [newUart(), newUart()];
      this.elected = p.rev ? 1 : 0;
      this.shift = 0; this.lastWasSp = 0;
      this.pend = []; this.emitted = 0; this.sqOpen = 0;
      this.mlKa = 1.0 - Math.exp(-1.0 / (this.rate * 0.15));
      this.mlKn = 1.0 - Math.exp(-1.0 / (this.rate * 1.0));
      this.mlPm = 0; this.mlPs = 0; this.mlNm = 0; this.mlNs = 0; this.mlInit = 0;
      this.llrEma = 0;
      this.yrLen = Math.floor(this.bitLen * 24) + 64;
      this.yr = new Float32Array(this.yrLen);
      this.n = 0; this.nextTau = 0; this.locked = 0; this.qEma = 0;
      this.frames = 0;        // output frames seen (this port: the characters' clock)
      this.n0 = -1;           // the frame of sync index 0
      if (p.tuned) {
        this.acq = 1; this.centerHz = 0;
        this.cM = this.cS = 0.5; this.cMm = this.cSs = 0.30; this.cMs = 0.25;
        this.presence = 1.0; this.acqSamps = 0;
      }
    }

    binAt(hz) {
      const b = Math.floor(hz / (this.rate / RT_FFT) + 0.5);
      return ((b % RT_FFT) + RT_FFT) % RT_FFT;
    }
    toneCentroid(hz, floorP) {
      const c = this.binAt(hz), binHz = this.rate / RT_FFT;
      let psum = 0, wsum = 0;
      for (let d = -RT_TONE_WIN; d <= RT_TONE_WIN; d++) {
        const b = (c + d + RT_FFT) % RT_FFT;
        const w = Math.max(this.psd[b] - floorP, 0.0);
        const fr = (b <= RT_FFT / 2 ? b : b - RT_FFT) * binHz;
        psum += w; wsum += w * fr;
      }
      return psum > 0 ? wsum / psum : hz;
    }
    release() {
      this.acq = 0; this.pend = []; this.sqOpen = 0; this.shift = 0;
      this.uart[0].okEma *= 0.5; this.uart[1].okEma *= 0.5;
      uartReset(this.uart[0]); uartReset(this.uart[1]);
    }
    pairScan() {
      for (let i = 0; i < RT_FFT; i++) {
        const idx = (this.wpos + i) % RT_FFT;
        this.fre[i] = f(this.wbuf[2 * idx] * this.win[i]);
        this.fim[i] = f(this.wbuf[2 * idx + 1] * this.win[i]);
      }
      fft128(this.fre, this.fim, this.twC, this.twS);
      for (let i = 0; i < RT_FFT; i++) {
        const p = this.fre[i] * this.fre[i] + this.fim[i] * this.fim[i];
        this.psd[i] = this.primed ? this.psd[i] + this.alpha * (p - this.psd[i]) : p;
      }
      this.primed = true;
      const binHz = this.rate / RT_FFT;
      if (this.prm.tuned) {
        const floorP = Math.max(nthSmallest(Float64Array.from(this.psd), RT_FFT, RT_FFT / 2), 1e-30);
        let bestQ = 0, bestC = this.centerHz;
        const lo = this.prm.afc ? -this.capture : this.centerHz;
        const hi = this.prm.afc ? this.capture : this.centerHz;
        for (let c = lo; c <= hi + 1e-9; c += binHz) {
          let pm = 0, ps = 0;
          for (let d = -RT_TONE_WIN; d <= RT_TONE_WIN; d++) {
            pm = Math.max(pm, this.psd[(this.binAt(c + this.half) + d + RT_FFT) % RT_FFT]);
            ps = Math.max(ps, this.psd[(this.binAt(c - this.half) + d + RT_FFT) % RT_FFT]);
          }
          const q = Math.min(pm, ps) / floorP;
          if (q > bestQ) { bestQ = q; bestC = c; }
        }
        this.pairQ = bestQ;
        this.qEma += (RT_HOP / (this.rate * 0.4)) * (bestQ - this.qEma);
        if (this.prm.afc && bestQ >= RT_ACQ_RATIO) {
          const cRef = 0.5 * (this.toneCentroid(bestC + this.half, floorP) + this.toneCentroid(bestC - this.half, floorP));
          this.centerHz += 0.1 * (cRef - this.centerHz);
        }
        return;
      }
      let top = 0;
      if (!this.acq) {
        for (let i = 0; i < RT_FFT; i++) top = Math.max(top, this.psd[i]);
        const thr = top / (RT_ACQ_RATIO - 0.1);
        let under = 0;
        for (let i = 0; i < RT_FFT; i++) under += this.psd[i] < thr;
        if (under <= RT_FFT / 2) return;
      }
      const floorP = Math.max(nthSmallest(Float64Array.from(this.psd), RT_FFT, RT_FFT / 2), 1e-30);
      if (!this.acq && top / floorP < RT_ACQ_RATIO) return;
      const lim = this.rate / 2.0 - this.half - RT_TONE_WIN * binHz;
      let lo = -this.capture, hi = this.capture;
      if (this.acq) { lo = this.centerHz - 3.0 * binHz; hi = this.centerHz + 3.0 * binHz; }
      const nearMax = new Float64Array(RT_FFT);
      for (let b = 0; b < RT_FFT; b++) {
        let p = 0;
        for (let d = -RT_TONE_WIN; d <= RT_TONE_WIN; d++) p = Math.max(p, this.psd[(b + d + RT_FFT) % RT_FFT]);
        nearMax[b] = p;
      }
      let bestQ = 0, bestC = 0, bestSum = 0;
      for (let c = lo; c <= hi; c += binHz) {
        if (Math.abs(c) > lim) continue;
        const pm = nearMax[this.binAt(c + this.half)], ps = nearMax[this.binAt(c - this.half)];
        const q = Math.min(pm, ps) / floorP;
        if (q > bestQ || (q === bestQ && pm + ps > bestSum)) { bestQ = q; bestC = c; bestSum = pm + ps; }
      }
      this.pairQ = bestQ;
      if (!this.acq && bestQ < RT_ACQ_RATIO) return;
      const cRef = 0.5 * (this.toneCentroid(bestC + this.half, floorP) + this.toneCentroid(bestC - this.half, floorP));
      if (!this.acq) {
        this.acq = 1; this.centerHz = cRef; this.lostS = 0; this.pend = []; this.emitted = 0;
        this.sqOpen = 0; this.shift = 0; this.acqSamps = 0;
        this.cM = this.cS = 0.5; this.cMm = this.cSs = 0.30; this.cMs = 0.25; this.corr = 0; this.presence = 1.0;
        uartReset(this.uart[0]); uartReset(this.uart[1]);
        return;
      }
      this.centerHz += 0.3 * (cRef - this.centerHz);
      if (bestQ < RT_REL_RATIO) {
        this.lostS += RT_HOP / this.rate;
        if (this.lostS > RT_REL_SECS) this.release();
      } else this.lostS = 0;
    }

    emit(o, rc) { o.push(rc); }
    ita2Decode(code) {
      if (code === ITA2_LTRS) { this.shift = 0; return ''; }
      if (code === ITA2_FIGS) { this.shift = 1; return ''; }
      let c = this.shift ? FIGS[code] : LTRS[code];
      if (code === ITA2_SP && this.prm.uos) this.shift = 0;
      if (!this.prm.raw) {
        if (c === '\n') c = ' ';
        else if (c === '\r' || c === '\x07') c = '';
      }
      return c;
    }
    takeChar(rc, o) {
      const c = rc.ch;
      if (!c) return;
      if (!this.prm.raw) {
        if (c === ' ') { if (this.lastWasSp) return; this.lastWasSp = 1; } else this.lastWasSp = 0;
      }
      if (this.sqOpen || this.prm.nosq) { this.emit(o, rc); this.emitted = 1; }
      else { this.pend.push(rc); if (this.pend.length > RT_PEND) this.pend.shift(); }
    }
    makeChar(code, llr, conf, tFrame) {
      const fig = this.shift;
      const ch = this.ita2Decode(code);
      const c255 = conf * 255.0;
      const q = c255 < 0 ? 0 : c255 > 255 ? 255 : Math.floor(c255);
      return { ch, code, fig, conf: q, llr: llr ? Array.from(llr, (v) => f(v)) : null, frame: tFrame };
    }
    mlSlice(rm, rs) {
      const pm = rm * rm, ps = rs * rs;
      if (!this.mlInit) {
        this.mlPm = this.mlPs = Math.max(pm, ps);
        this.mlNm = this.mlNs = 0.1 * Math.max(pm + ps, 1e-20);
        this.mlInit = 1;
      }
      if (rm > rs) { this.mlPm += this.mlKa * (pm - this.mlPm); this.mlNs += this.mlKn * (ps - this.mlNs); }
      else { this.mlPs += this.mlKa * (ps - this.mlPs); this.mlNm += this.mlKn * (pm - this.mlNm); }
      const nm = Math.max(this.mlNm, 1e-20), ns = Math.max(this.mlNs, 1e-20);
      const am = Math.sqrt(Math.max(this.mlPm - nm, 0.0)), as = Math.sqrt(Math.max(this.mlPs - ns, 0.0));
      let l = (lnI0(2.0 * am * rm / nm) - am * am / nm) - (lnI0(2.0 * as * rs / ns) - as * as / ns);
      if (l > 30) l = 30;
      if (l < -30) l = -30;
      return l;
    }
    yat(i) { const k = Math.floor(i + 0.5); return this.yr[((k % this.yrLen) + this.yrLen) % this.yrLen]; }
    ybit(e) {
      const nsub = this.prm.sub > 1 ? this.prm.sub : 1;
      if (nsub === 1) return this.yat(e);
      const w = this.bitLen / nsub;
      let v = 0;
      for (let j = 0; j < nsub; j++) v += this.yat(e - j * w);
      return v;
    }
    frameMetric(tau, s) {
      const L = this.bitLen;
      const ys = s * this.ybit(tau + L), yp = s * this.ybit(tau + 7 * L);
      let m = yp - ys, c = 0;
      for (let k = 1; k <= 5; k++) {
        const v = s * this.ybit(tau + (k + 1) * L);
        m += Math.abs(v);
        if (v >= 0) c |= 1 << (k - 1);
      }
      return { m, valid: ys < 0 && yp > 0, code: c };
    }
    llrScale() { return this.prm.ml ? 1.0 : 6.0; }
    bayesBits(t0, s, k, llr) {
      const L = this.bitLen, span = Math.floor(0.4 * L);
      const w = [], l1 = new Float64Array(5).fill(-1e300), l0 = new Float64Array(5).fill(-1e300);
      let wmax = -1e300;
      for (let dt = -span; dt <= span && w.length < 129; dt++) {
        const tau = t0 + dt;
        let ll = lnSig(-k * s * this.ybit(tau + L)) + lnSig(k * s * this.ybit(tau + 7 * L));
        for (let j = 1; j <= 5; j++) { const y = k * s * this.ybit(tau + (j + 1) * L); ll += lse(lnSig(y), lnSig(-y)); }
        w.push(ll);
        if (ll > wmax) wmax = ll;
      }
      let nt = 0;
      for (let dt = -span; dt <= span && nt < 129; dt++, nt++) {
        const tau = t0 + dt, lw = w[nt] - wmax;
        for (let j = 1; j <= 5; j++) {
          const y = k * s * this.ybit(tau + (j + 1) * L);
          l1[j - 1] = lse(l1[j - 1], lw + lnSig(y));
          l0[j - 1] = lse(l0[j - 1], lw + lnSig(-y));
        }
      }
      let c = 0;
      for (let j = 0; j < 5; j++) { llr[j] = l1[j] - l0[j]; if (llr[j] >= 0) c |= 1 << j; }
      return c;
    }
    syncTry(a, b, o) {
      const s = this.elected ? -1.0 : 1.0;
      let best = -1e30, bestTau = 0, bestCode = 0, found = false;
      for (let tau = a; tau <= b + 1e-9; tau += 1.0) {
        const r = this.frameMetric(tau, s);
        if (r.valid && r.m > best) { best = r.m; bestTau = tau; bestCode = r.code; found = true; }
      }
      if (!found) return false;
      let pass;
      if (this.prm.sq_llr > 0) {
        const L = this.bitLen, k = this.llrScale();
        let m = 0;
        for (let j = 0; j < 7; j++) m += Math.abs(k * this.ybit(bestTau + (j + 1) * L));
        m /= 7.0;
        this.llrEma += 0.35 * (m - this.llrEma);
        pass = this.llrEma >= this.prm.sq_llr && (this.prm.sq_q <= 0 || this.qEma >= this.prm.sq_q);
      } else if (this.prm.sq_q > 0) {
        pass = this.qEma >= this.prm.sq_q && this.presence >= RT_PRES_BAR;
      } else {
        pass = this.prm.nosq || this.presence >= RT_PRES_BAR;
      }
      if (pass) {
        const L = this.bitLen, k = this.llrScale(), llr = new Float64Array(5);
        let weakest = Math.abs(s * this.ybit(bestTau + L));
        const stp = Math.abs(s * this.ybit(bestTau + 7 * L));
        if (stp < weakest) weakest = stp;
        for (let j = 1; j <= 5; j++) {
          llr[j - 1] = k * s * this.ybit(bestTau + (j + 1) * L);
          if (Math.abs(llr[j - 1]) / k < weakest) weakest = Math.abs(llr[j - 1]) / k;
        }
        if (this.prm.bayes) bestCode = this.bayesBits(bestTau, s, k, llr);
        // LLR 8 → full; ATC reads about half the LLR units for the same certainty
        const rc = this.makeChar(bestCode, llr, weakest * k / (this.prm.ml ? 8.0 : 4.0), this.n0 + bestTau);
        this.takeChar(rc, o);
      }
      this.nextTau = bestTau;
      return true;
    }
    syncStep(o) {
      const L = this.bitLen, n = this.n;
      if (this.locked) {
        const a = this.nextTau + 6.8 * L, b = this.nextTau + 8.2 * L;
        if (n < b + 7 * L + 1) return;
        if (this.syncTry(a, b, o)) return;
        this.locked = 0;
        this.nextTau = a;
        return;
      }
      const a = this.nextTau, b = this.nextTau + 0.5 * L;
      if (n < b + 7 * L + 1) return;
      if (this.syncTry(a, b, o)) { this.locked = 1; return; }
      this.nextTau = b + 1.0;
    }

    // interleaved I/Q frames → characters (each with `frame`, its start bit's frame)
    process(iq) {
      const o = [];
      for (let n = 0; n < iq.length; n += 2) {
        const xi = iq[n], xq = iq[n + 1];
        this.frames++;
        this.wbuf[2 * this.wpos] = xi; this.wbuf[2 * this.wpos + 1] = xq;
        this.wpos = (this.wpos + 1) % RT_FFT;
        if (this.wfill < RT_FFT) this.wfill++;
        this.hopFill++;
        if (this.hopFill >= RT_HOP && this.wfill === RT_FFT) {
          this.hopFill = 0;
          const wasAcq = this.acq;
          this.pairScan();
          if (wasAcq && !this.acq && this.emitted) { this.emitted = 0; this.lastWasSp = 1; }
        }
        if (!this.acq) continue;
        const wm = TWO_PI * (this.centerHz + this.half) / this.rate;
        const ws = TWO_PI * (this.centerHz - this.half) / this.rate;
        this.phM = (this.phM + wm) % TWO_PI;
        this.phS = (this.phS + ws) % TWO_PI;
        const cm = f(Math.cos(this.phM)), sm = f(Math.sin(this.phM));
        const cs = f(Math.cos(this.phS)), ss = f(Math.sin(this.phS));
        const zmr = f(f(xi * cm) + f(xq * sm)), zmi = f(f(xq * cm) - f(xi * sm));
        const zsr = f(f(xi * cs) + f(xq * ss)), zsi = f(f(xq * cs) - f(xi * ss));
        const p = this.msPos;
        this.msumR += zmr - this.mr[p]; this.msumI += zmi - this.mi[p];
        this.ssumR += zsr - this.sr[p]; this.ssumI += zsi - this.si[p];
        this.mr[p] = zmr; this.mi[p] = zmi; this.sr[p] = zsr; this.si[p] = zsi;
        this.msPos = (p + 1) % this.msLen;
        const magM = Math.sqrt(this.msumR * this.msumR + this.msumI * this.msumI) / this.msLen;
        const magS = Math.sqrt(this.ssumR * this.ssumR + this.ssumI * this.ssumI) / this.msLen;
        this.mpk = magM > this.mpk ? magM : this.mpk + this.kPk * (magM - this.mpk);
        this.spk = magS > this.spk ? magS : this.spk + this.kPk * (magS - this.spk);
        const mn = magM / Math.max(this.mpk, 1e-12), sn = magS / Math.max(this.spk, 1e-12);
        const y = this.prm.ml ? this.mlSlice(magM, magS) : this.prm.no_atc ? magM - magS : mn - sn;
        this.acqSamps += 1.0;
        this.presence += this.kPres * (Math.max(mn, sn) - this.presence);
        this.cM += this.kCorr * (mn - this.cM);
        this.cS += this.kCorr * (sn - this.cS);
        this.cMs += this.kCorr * (mn * sn - this.cMs);
        this.cMm += this.kCorr * (mn * mn - this.cMm);
        this.cSs += this.kCorr * (sn * sn - this.cSs);
        {
          const vm = this.cMm - this.cM * this.cM, vs = this.cSs - this.cS * this.cS;
          this.corr = (this.cMs - this.cM * this.cS) / Math.sqrt(Math.max(vm * vs, 1e-20));
        }
        if (this.acqSamps < RT_SETTLE * this.rate) continue;
        if (this.prm.sync) {
          if (this.n0 < 0) this.n0 = this.frames - 1;
          this.yr[this.n % this.yrLen] = f(y);
          this.n++;
          this.syncStep(o);
        }
        for (let fl = 0; fl < 2; fl++) {
          const mark = fl ? (y < 0.0) : (y >= 0.0);
          const code = uartStep(this.uart[fl], mark ? 1 : 0, this.bitLen, this.prm.stop_wait || 0);
          if (code >= 0 && fl === this.elected && !this.prm.sync && (this.prm.nosq || this.presence >= RT_PRES_BAR)) {
            this.takeChar(this.makeChar(code, null, 0.8, this.frames - 1 - 7 * this.bitLen), o);
          }
        }
        const el = this.elected, ot = 1 - el;
        if (this.uart[ot].okEma > this.uart[el].okEma + 0.2 && this.uart[ot].okEma > 0.5) {
          this.elected = ot; this.shift = 0; this.pend = [];
        }
        if (this.sqOpen && (this.uart[this.elected].okEma < RT_OK_CLOSE || this.corr > RT_CORR_CLOSE)) this.sqOpen = 0;
        if (!this.sqOpen && this.acqSamps > RT_ACQ_PROVE * this.rate &&
            this.uart[this.elected].okEma >= RT_OK_BAR && this.corr < RT_CORR_BAR) {
          this.sqOpen = 1;
          for (const rc of this.pend) o.push(rc);
          if (this.pend.length) this.emitted = 1;
          this.pend = [];
        }
      }
      return o;
    }
    resync() {
      uartReset(this.uart[0]); uartReset(this.uart[1]);
      this.pend = [];
      this.mr.fill(0); this.mi.fill(0); this.sr.fill(0); this.si.fill(0);
      this.msumR = this.msumI = this.ssumR = this.ssumI = 0;
      this.msPos = 0;
    }
    status() {
      return { acquired: this.acq, sqOpen: this.sqOpen, centreHz: this.acq ? this.centerHz : 0,
               snrDb: 10 * Math.log10(Math.max(this.pairQ, 1.0)), quality: this.uart[this.elected].okEma,
               reversed: this.elected, fig: this.shift };
    }
  }

  // IonoTTY's two decoders on the operator's pair (win/main.c, MMTTY mode)
  const PRESETS = {
    A: { sync: 1, ml: 1, sq_llr: 5.0, sq_q: 2.5 },
    B: { sync: 1, ml: 0, bayes: 1, sq_llr: 2.0, sq_q: 2.5 },
  };

  // One decoder with its front end on the palette's audio: o.rate (8000),
  // o.toneHz (the pair's centre in the audio), o.shift (170), o.reverse (mark
  // below space), o.usos, o.origin (the audio sample the first push starts at).
  // push(f32) → [{ ch, code, conf (0..255), p (0..1), t (audio sample of the
  // start bit) }].
  function create(which, o = {}) {
    const rate = o.rate || 8000, shift = o.shift || 170, baud = o.baud || 45.45;
    const capture = 15;                                  // the palette's AFC keeps the pair; no own AFC
    let tone = o.toneHz || 600, rev = !!o.reverse;
    const tones = () => (rev ? [tone - shift / 2, tone + shift / 2] : [tone + shift / 2, tone - shift / 2]);
    const fr = new Front(rate, ...tones(), frontMinRate(shift, capture));
    const dec = new Decoder({ rate: fr.outRate, baud, shift, capture_hz: capture, uos: o.usos !== false ? 1 : 0,
                              raw: 0, tuned: 1, afc: 0, ...PRESETS[which] });
    const origin = o.origin || 0;
    // a frame → the audio sample it stands for: its last input sample, less
    // the FIR's half length
    const delay = (fr.ntaps - 1) / 2;
    return {
      which,
      push(x) {
        const out = [];
        for (const rc of dec.process(fr.process(x))) {
          out.push({ ch: rc.ch, code: rc.code, conf: rc.conf, p: rc.conf / 255,
                     t: Math.round(origin + (rc.frame + 1) * fr.decim - 1 - delay) });
        }
        return out;
      },
      setTone(hz) { tone = hz; fr.setTones(...tones()); },
      setReverse(v) { rev = !!v; fr.setTones(...tones()); },
      setUsos(v) { dec.prm.uos = v ? 1 : 0; },
      status: () => dec.status(),
      outRate: fr.outRate,
    };
  }

  return { create, Decoder, Front, frontMinRate, PRESETS };
})();

if (typeof module !== 'undefined' && module.exports) module.exports = IonoRtty;
