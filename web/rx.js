// rx.js — Fast RX, the page (docs/FASTRX.md): one of the board's fast
// receivers — two antennas phased in the FPGA — tuned from here and heard
// with as little delay as the link allows. The socket /ws/fastrx (fastrx.h)
// brings 12 kHz IQ a millisecond at a time; rx-dsp.js turns it into sound
// in an AudioWorklet (rx-worklet.js), or in a ScriptProcessor where the page
// is not a secure context. Opened from the menu or a DX cluster's ⚡:
// rx.html?hz=&mode=cw|usb|lsb|am|rtty&call=
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

(() => {
  const $ = (s) => document.querySelector(s);
  const q = new URLSearchParams(location.search);
  const BW = {
    cw: [50, 100, 150, 200, 250, 300, 400, 500, 800],
    usb: [1800, 2100, 2400, 2700, 2850], lsb: [1800, 2100, 2400, 2700, 2850],
    am: [4000, 5000, 6000, 8000],
  };
  const BW0 = { cw: 250, usb: 2700, lsb: 2700, am: 6000 };
  const STEP0 = { cw: '10', usb: '50', lsb: '50', am: '500' };
  const SSB_LO = 150;                  // the passband from 150 Hz off the dial (Dan: 150 Hz – 3 kHz)
  const BOARD_MS = 4.6;                // the FPGA's filters 3.6 + a datagram's 1 ms (FASTRX.md)
  const RESAMPLER_MS = 0.7;
  const st = {
    hz: Math.round(Number(q.get('hz')) || 7030000),
    mode: 'cw', bw: 250, pitch: 600, ph: 'gain', g: 0, p: 0, vol: 0.6,
    rx: null, ws: null, ctx: null, node: null, sp: null, dsp: null, stats: null, meters: null,
    rtt: null, ant: ['IN1', 'IN2'], quick: null, lastSend: 0, sendT: 0, err: null,
    arr: [], samples: 0, t0: null,
  };
  // the mode a link asks for; RTTY = LSB with the mark at 2125 Hz
  {
    const m = (q.get('mode') || '').toLowerCase();
    if (m === 'rtty') { st.mode = 'lsb'; st.hz += 2125; st.bw = 1800; }
    else if (BW[m]) { st.mode = m; st.bw = BW0[m]; }
    if (q.get('call')) $('#rx-call').textContent = q.get('call');
  }
  try {
    const keep = JSON.parse(localStorage.getItem('skfastrx') || '{}');
    if (keep.pitch) st.pitch = keep.pitch;
    if (keep.vol != null) st.vol = keep.vol;
    if (keep.ph && !q.get('hz')) st.ph = keep.ph;
  } catch (e) { /* none */ }
  const keep = () => {
    try { localStorage.setItem('skfastrx', JSON.stringify({ pitch: st.pitch, vol: st.vol, ph: st.ph })); } catch (e) { /* private */ }
  };

  // ---- the seat: the opener's (window.open copies sessionStorage) --------------
  let seat = '';
  try { seat = sessionStorage.getItem('skseat') || ''; } catch (e) { /* private */ }
  if (!/^[0-9a-f]{24}$/.test(seat)) {
    const b = new Uint8Array(12);
    crypto.getRandomValues(b);
    seat = Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
    try { sessionStorage.setItem('skseat', seat); } catch (e) { /* private */ }
  }

  // ---- what the board is told ---------------------------------------------------
  function passband() {             // around the tuned frequency, Hz (the board's estimates)
    if (st.mode === 'usb') return [SSB_LO, SSB_LO + st.bw];
    if (st.mode === 'lsb') return [-(SSB_LO + st.bw), -SSB_LO];
    return [-Math.round(st.bw / 2), Math.round(st.bw / 2)];
  }
  function tuneNow() {
    if (!st.ws || st.ws.readyState !== 1) return;
    const [lo, hi] = passband();
    const ph = st.quick || st.ph;
    let m = `f=${st.hz}&mode=${ph}&lo=${lo}&hi=${hi}`;
    if (ph === 'fixed') m += `&g=${st.g}&ph=${st.p}`;
    st.ws.send(m);
    st.lastSend = performance.now();
  }
  // no more than one a 20 ms while the wheel turns; the last always goes
  function tune() {
    clearTimeout(st.sendT);
    const wait = 20 - (performance.now() - st.lastSend);
    if (wait <= 0) tuneNow(); else st.sendT = setTimeout(tuneNow, wait);
    showFreq();
  }
  function dspMode() {
    const m = { t: 'mode', mode: st.mode, bw: st.bw, pitch: st.pitch, lo: SSB_LO };
    if (st.node) st.node.port.postMessage(m);
    if (st.dsp) st.dsp.setMode(m.mode, m.bw, m.pitch, m.lo);
  }

  // ---- the frequency ------------------------------------------------------------
  function showFreq() {
    const k = st.hz / 1000;
    const s = k.toFixed(3);
    const [i, f] = s.split('.');
    $('#rx-freq').textContent = `${i.replace(/\B(?=(\d{3})+(?!\d))/g, ' ')}.${f}`;
    document.title = `${s} kHz ${st.mode.toUpperCase()} — IonoSpotter Fast RX`;
  }
  const step = () => Number($('#rx-step').value);
  function nudge(n) {
    const s = step();
    st.hz = Math.round((st.hz + n * s) / s) * s;
    st.hz = Math.max(100000, Math.min(61440000, st.hz));
    tune();
  }
  $('#rx-freq').addEventListener('wheel', (e) => { e.preventDefault(); nudge((e.deltaY < 0 ? 1 : -1) * (e.shiftKey ? 10 : 1)); }, { passive: false });
  $('#rx-freq').addEventListener('click', () => {
    const inp = $('#rx-freq-in');
    inp.value = (st.hz / 1000).toFixed(3);
    inp.hidden = false;
    $('#rx-freq').hidden = true;
    inp.focus();
    inp.select();
  });
  $('#rx-freq-in').addEventListener('keydown', (e) => {
    if (e.key === 'Enter' || e.key === 'Escape') {
      if (e.key === 'Enter') {
        const v = Number(e.target.value.replace(/\s/g, '').replace(',', '.'));
        if (v > 100 && v < 61440) { st.hz = Math.round(v * 1000); tune(); }
      }
      e.target.hidden = true;
      $('#rx-freq').hidden = false;
    }
  });
  document.addEventListener('keydown', (e) => {
    if (e.target.tagName === 'INPUT' && e.target.type === 'text') return;
    if (e.key === 'ArrowRight') { nudge(1); e.preventDefault(); }
    else if (e.key === 'ArrowLeft') { nudge(-1); e.preventDefault(); }
    else if (e.key === 'ArrowUp') { nudge(10); e.preventDefault(); }
    else if (e.key === 'ArrowDown') { nudge(-10); e.preventDefault(); }
    else if (e.key === 'PageUp') { st.hz += 1000; tune(); e.preventDefault(); }
    else if (e.key === 'PageDown') { st.hz -= 1000; tune(); e.preventDefault(); }
    else if ((e.key === 'a' || e.key === 'b') && !e.repeat && !st.quick) { st.quick = e.key; tuneNow(); showPh(); }
  });
  document.addEventListener('keyup', (e) => {
    if ((e.key === 'a' || e.key === 'b') && st.quick) { st.quick = null; tuneNow(); showPh(); }
  });

  // ---- mode, width, pitch, step, volume ----------------------------------------
  function fillBw() {
    $('#rx-bw').innerHTML = BW[st.mode].map((b) => `<option value="${b}"${b === st.bw ? ' selected' : ''}>${
      b >= 1000 ? (b / 1000).toFixed(b % 1000 ? 2 : 0).replace(/0$/, '') + ' kHz' : b + ' Hz'}</option>`).join('');
    document.querySelectorAll('.rx-cw-only').forEach((e) => { e.hidden = st.mode !== 'cw'; });
    document.querySelectorAll('#rx-mode button').forEach((b) => b.classList.toggle('on', b.dataset.m === st.mode));
  }
  $('#rx-mode').addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    st.mode = b.dataset.m;
    st.bw = BW0[st.mode];
    $('#rx-step').value = STEP0[st.mode];
    fillBw();
    dspMode();
    tune();
  });
  $('#rx-bw').addEventListener('change', (e) => { st.bw = Number(e.target.value); dspMode(); tune(); });
  $('#rx-pitch').value = st.pitch;
  $('#rx-pitch-v').textContent = `${st.pitch} Hz`;
  $('#rx-pitch').addEventListener('input', (e) => {
    st.pitch = Number(e.target.value);
    $('#rx-pitch-v').textContent = `${st.pitch} Hz`;
    dspMode();
    keep();
  });
  $('#rx-vol').value = st.vol;
  $('#rx-vol').addEventListener('input', (e) => {
    st.vol = Number(e.target.value);
    if (st.node) st.node.port.postMessage({ t: 'vol', v: st.vol });
    if (st.dsp) st.dsp.gain = st.vol;
    keep();
  });

  // ---- phasing ------------------------------------------------------------------
  function showPh() {
    const cur = st.quick || st.ph;
    document.querySelectorAll('#rx-ph button').forEach((b) => b.classList.toggle('on', b.dataset.ph === cur));
    $('#rx-fixed').hidden = st.ph !== 'fixed';
    $('#rx-g-lbl').textContent = cur === 'null' ? 'the passband\'s power taken off' : 'Φ over the better antenna';
  }
  $('#rx-ph').addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    st.ph = b.dataset.ph;
    showPh();
    keep();
    tuneNow();
  });
  const fixedShow = () => {
    $('#rx-g-v').textContent = `${st.g.toFixed(1)} dB`;
    $('#rx-p-v').textContent = `${st.p}°`;
  };
  $('#rx-g').addEventListener('input', (e) => { st.g = Number(e.target.value); fixedShow(); tune(); });
  $('#rx-p').addEventListener('input', (e) => { st.p = Number(e.target.value); fixedShow(); tune(); });
  $('#rx-null-find').addEventListener('click', () => {
    // the weight in use as y = A + g·e^{jφ}·B (when the reference is A)
    const m = st.meters;
    if (!m || m.w_db == null) return;
    st.g = Math.max(-20, Math.min(20, Math.round(m.w_db * 10) / 10));
    st.p = Math.round(m.w_deg);
    $('#rx-g').value = st.g;
    $('#rx-p').value = st.p;
    fixedShow();
    tuneNow();
  });

  // ---- the sound ----------------------------------------------------------------
  async function startAudio() {
    if (st.ctx) { if (st.ctx.state !== 'running') await st.ctx.resume(); return; }
    let ctx;
    try { ctx = new AudioContext({ latencyHint: 'interactive', sampleRate: 48000 }); }
    catch (e) { ctx = new AudioContext({ latencyHint: 'interactive' }); }
    st.ctx = ctx;
    if (ctx.audioWorklet && window.isSecureContext) {
      await ctx.audioWorklet.addModule('rx-dsp.js');
      await ctx.audioWorklet.addModule('rx-worklet.js');
      st.node = new AudioWorkletNode(ctx, 'fastrx', { numberOfInputs: 0, outputChannelCount: [2] });
      st.node.port.onmessage = (e) => { if (e.data.t === 'stats') stats(e.data); };
      st.node.port.postMessage({ t: 'vol', v: st.vol });
      st.node.connect(ctx.destination);
    } else {
      // no AudioWorklet (http:// on a LAN address): the page's own thread, 512 frames
      st.dsp = new window.RxDsp.Rx(ctx.sampleRate);
      st.dsp.gain = st.vol;
      st.sp = ctx.createScriptProcessor(512, 0, 1);
      let n = 0;
      st.sp.onaudioprocess = (e) => {
        const out = e.outputBuffer.getChannelData(0);
        st.dsp.render(out, out.length);
        n += out.length;
        if (n >= ctx.sampleRate / 10) { n = 0; const s = st.dsp.stats(); s.level = st.dsp.level(); stats(s); }
      };
      st.sp.connect(ctx.destination);
      note('this page is not a secure context (http:// on a LAN address), so its sound runs on the page\'s own thread ' +
           'in blocks of 512 — about 11 ms more delay. Open it as https:// or on localhost for the shortest.');
    }
    dspMode();
    target(20);
    ctx.onstatechange = listenBtn;
    listenBtn();
  }
  function listenBtn() {
    $('#rx-listen').textContent = st.ctx && st.ctx.state === 'running' ? '■ Stop' : '▶ Listen';
  }
  $('#rx-listen').addEventListener('click', async () => {
    if (st.ctx && st.ctx.state === 'running') { await st.ctx.suspend(); return; }
    await startAudio();
    if (st.ctx.state !== 'running') await st.ctx.resume();
    if (st.node) st.node.port.postMessage({ t: 'flush' });
    if (st.dsp) { st.dsp.r = st.dsp.w - st.dsp.target; st.dsp.lastIdx = null; }
  });
  function target(ms) {
    st.targetMs = ms;
    if (st.node) st.node.port.postMessage({ t: 'target', ms });
    if (st.dsp) st.dsp.target = Math.max(24, Math.round(ms * 12));
  }
  function note(t) { $('#rx-note').textContent = t || ''; }

  // the jitter buffer's target from the arrivals: how late a packet comes
  // against the samples' own clock (the newest 3 s), the 99th percentile
  // over the earliest + 3 ms; an under-run puts 5 ms on it for a while
  let lastUnder = 0, underBoost = 0;
  function arrival(n) {
    const t = performance.now();
    if (st.t0 === null) { st.t0 = t; st.samples = 0; }
    st.samples += n;
    const late = t - (st.t0 + st.samples / 12);
    st.arr.push([t, late]);
    while (st.arr.length && st.arr[0][0] < t - 3000) st.arr.shift();
  }
  setInterval(() => {
    if (st.arr.length < 50) return;
    const l = st.arr.map((x) => x[1]).sort((a, b) => a - b);
    const spread = l[Math.floor(l.length * 0.99)] - l[0];
    underBoost = Math.max(0, underBoost - 0.25);
    target(Math.min(300, Math.max(6, spread + 3 + underBoost)));
    // the clock drifts: the earliest packets' line follows it
    if (l[0] < -1) { st.t0 += l[0]; }
  }, 500);

  function stats(s) {
    st.stats = s;
    if (s.under > lastUnder) { underBoost = Math.min(60, underBoost + 5); lastUnder = s.under; }
    if (s.level != null) {
      const dbm = s.level + 10;                       // the Red Pitaya's full scale: +10 dBm
      const S = dbm <= -73 ? Math.max(0, (dbm + 127) / 6) : 9 + (dbm + 73) / 10;
      $('#rx-s').textContent = dbm <= -73 ? `S${Math.max(0, Math.round(S))}` : `S9+${Math.round(dbm + 73)}`;
      $('#rx-s-bar').style.width = `${Math.min(100, S / 15 * 100)}%`;
      $('#rx-s').title = `${dbm.toFixed(1)} dBm`;
    }
    latency();
  }
  function latency() {
    const s = st.stats;
    if (!s) return;
    const net = st.rtt != null ? st.rtt / 2 : null;
    const out = st.ctx ? 1000 * ((st.ctx.baseLatency || 0) + (st.ctx.outputLatency || 0)) : 0;
    const blk = st.sp ? 1000 * 512 / st.ctx.sampleRate : 0;
    const parts = [['board', BOARD_MS], ['network', net], ['buffer', s.fill_ms], ['filter', s.filter_ms],
                   ['resampler', RESAMPLER_MS], ['block', blk || null], ['sound card', out || null]];
    const total = parts.reduce((a, [, v]) => a + (v || 0), 0);
    $('#rx-lat-total').textContent = `${total.toFixed(0)} ms`;
    $('#rx-lat-parts').textContent = parts.filter(([, v]) => v != null).map(([k, v]) => `${k} ${v.toFixed(1)}`).join(' · ') +
      (s.under ? ` · gaps ${s.under}` : '');
    $('#rx-lat-total').title = 'from the antenna to the speaker: the board (the FPGA\'s filters and a 1 ms datagram, ' +
      'computed), the network (half the round trip), the jitter buffer (as short as the link allows), the channel filter ' +
      '(its group delay), the resampler, and what the browser says its sound card adds. The waterfall\'s sound takes ' +
      '110–260 ms the same way (docs/FASTRX.md).';
  }

  // ---- the spectrum -------------------------------------------------------------
  const SN = 1024;
  const ring = new Float32Array(2 * SN);
  let rpos = 0;
  const avg = new Float32Array(SN);
  function fft(re, im) {
    const n = re.length;
    for (let i = 1, j = 0; i < n; i++) {
      let bit = n >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) { [re[i], re[j]] = [re[j], re[i]]; [im[i], im[j]] = [im[j], im[i]]; }
    }
    for (let len = 2; len <= n; len <<= 1) {
      const a = -2 * Math.PI / len;
      for (let i = 0; i < n; i += len) {
        for (let k = 0; k < len / 2; k++) {
          const c = Math.cos(a * k), s = Math.sin(a * k);
          const p = i + k, o = p + len / 2;
          const xr = re[o] * c - im[o] * s, xi = re[o] * s + im[o] * c;
          re[o] = re[p] - xr; im[o] = im[p] - xi; re[p] += xr; im[p] += xi;
        }
      }
    }
  }
  function drawSpec() {
    const cv = $('#rx-spec');
    const w = cv.clientWidth, h = cv.clientHeight;
    if (cv.width !== w) cv.width = w;
    if (cv.height !== h) cv.height = h;
    const g = cv.getContext('2d');
    const re = new Float64Array(SN), im = new Float64Array(SN);
    for (let k = 0; k < SN; k++) {
      const p = (rpos + k) % SN;
      const wv = 0.5 - 0.5 * Math.cos(2 * Math.PI * (k + 0.5) / SN);
      re[k] = ring[2 * p] * wv; im[k] = ring[2 * p + 1] * wv;
    }
    fft(re, im);
    for (let k = 0; k < SN; k++) {
      const p = 10 * Math.log10((re[k] * re[k] + im[k] * im[k]) / SN / SN + 1e-20);
      avg[k] = avg[k] ? avg[k] + 0.35 * (p - avg[k]) : p;
    }
    g.fillStyle = '#05090e';
    g.fillRect(0, 0, w, h);
    const span = 12000, x = (f) => (f + span / 2) / span * w;
    const [lo, hi] = passband();
    g.fillStyle = 'rgba(57,217,138,0.14)';
    g.fillRect(x(lo), 0, x(hi) - x(lo), h);
    g.strokeStyle = '#1f2e42';
    g.lineWidth = 1;
    for (let f = -5000; f <= 5000; f += 1000) {
      g.beginPath(); g.moveTo(x(f) + 0.5, 0); g.lineTo(x(f) + 0.5, h); g.stroke();
    }
    const sorted = Array.from(avg).sort((a, b) => a - b);
    const floor = sorted[SN >> 2], top = Math.max(floor + 40, sorted[SN - 1] + 3);
    const y = (p) => h - (p - floor + 10) / (top - floor + 10) * h;
    g.strokeStyle = '#9fb4d2';
    g.beginPath();
    for (let k = 0; k < SN; k++) {
      const bin = (k + SN / 2) % SN;
      const f = (k - SN / 2) * 12000 / SN;
      const px = x(f), py = Math.max(0, Math.min(h, y(avg[bin])));
      if (k) g.lineTo(px, py); else g.moveTo(px, py);
    }
    g.stroke();
    g.strokeStyle = '#ff5d5d';
    g.beginPath(); g.moveTo(x(0) + 0.5, 0); g.lineTo(x(0) + 0.5, h); g.stroke();
    g.fillStyle = '#7d8fa6';
    g.font = '11px RC, sans-serif';
    for (let f = -4000; f <= 4000; f += 2000) g.fillText(`${f > 0 ? '+' : ''}${f / 1000} k`, x(f) + 3, h - 4);
  }
  setInterval(() => { if (st.rx !== null) drawSpec(); }, 80);
  $('#rx-spec').addEventListener('click', (e) => {
    const cv = e.currentTarget;
    const f = (e.offsetX / cv.clientWidth - 0.5) * 12000;
    // a signal clicked: in CW to the tuned frequency; in SSB the dial so that
    // it lands in the passband's middle; AM its carrier
    const mid = st.mode === 'usb' ? SSB_LO + st.bw / 2 : st.mode === 'lsb' ? -(SSB_LO + st.bw / 2) : 0;
    const s = st.mode === 'cw' ? 10 : 50;
    st.hz = Math.round((st.hz + f - mid) / s) * s;
    tune();
  });
  $('#rx-spec').addEventListener('wheel', (e) => { e.preventDefault(); nudge((e.deltaY < 0 ? 1 : -1) * (e.shiftKey ? 10 : 1)); }, { passive: false });

  // ---- the meters ---------------------------------------------------------------
  const db1 = (v) => (v == null ? '–' : `${v >= 0 ? '+' : ''}${v.toFixed(1)} dB`);
  function meters(m) {
    st.meters = m;
    $('#rx-snr-a').textContent = db1(m.snr_a);
    $('#rx-snr-b').textContent = db1(m.snr_b);
    $('#rx-snr-y').textContent = db1(m.snr_y);
    const ref = m.ref === 'B' ? st.ant[1] : st.ant[0];
    $('#rx-gain').textContent = m.mode === 'null' ? db1(m.drop) : m.gain == null ? '–'
      : `${db1(m.gain)} (estimate ${db1(m.est)})${m.guard ? ` — ${ref} alone: phasing would not pay` : ''}`;
    $('#rx-coh').textContent = `${(m.coh_noise * 100).toFixed(0)} %${m.corr ? ' — one source: its null used (MVDR)' : ''}`;
    $('#rx-w').textContent = m.w_db == null ? `${ref} alone` : `${db1(m.w_db)}, ${m.w_deg.toFixed(0)}° · reference ${ref}`;
    const cv = $('#rx-phasor'), g = cv.getContext('2d'), c = cv.width / 2;
    g.clearRect(0, 0, cv.width, cv.height);
    g.strokeStyle = '#2c3f57';
    g.beginPath(); g.arc(c, c, c - 6, 0, 2 * Math.PI); g.stroke();
    g.beginPath(); g.moveTo(6, c); g.lineTo(cv.width - 6, c); g.moveTo(c, 6); g.lineTo(c, cv.height - 6); g.stroke();
    if (m.w_db != null) {
      const r = (c - 8) * Math.min(1, Math.pow(10, m.w_db / 20) / 2), a = -m.w_deg * Math.PI / 180;
      g.strokeStyle = '#39d98a';
      g.lineWidth = 2;
      g.beginPath(); g.moveTo(c, c); g.lineTo(c + r * Math.cos(a), c + r * Math.sin(a)); g.stroke();
      g.lineWidth = 1;
    }
  }

  // ---- the socket -----------------------------------------------------------------
  const WHY = {
    busy: 'every fast receiver is taken — try again later',
    none: 'the board has no fast receivers (Settings → Receiver → Stream: IonoSpotter 16 slots + 4 fast receivers)',
    access: 'this spotter\'s fast receivers are not for this address (Settings → Receiver → Fast receivers: who may)',
    off: 'the fast receivers are switched off in Settings',
    login: 'sign in on the spotter\'s page first',
    frequency: 'that frequency is outside 0.1–61.44 MHz',
  };
  function state(t, bad) {
    const e = $('#rx-state');
    e.textContent = t;
    e.classList.toggle('bad', !!bad);
  }
  function connect() {
    const ws = new WebSocket(`${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/ws/fastrx?seat=${seat}`);
    ws.binaryType = 'arraybuffer';
    st.ws = ws;
    ws.onopen = () => { state('connected'); tuneNow(); };
    ws.onmessage = (e) => {
      if (typeof e.data === 'string') {
        const m = JSON.parse(e.data);
        if (m.type === 'meters') { meters(m); return; }
        if (m.type === 'hello') { BOARD_MS_FROM(m); return; }
        if (m.type === 'tuned') {
          st.rx = m.rx;
          st.err = null;
          $('#rx-which').textContent = m.rx == null ? '' : `receiver ${m.rx + 1}`;
          state(m.rx == null ? 'given back' : `${(m.hz / 1000).toFixed(3)} kHz · ${m.mode}`);
          return;
        }
        if (m.type === 'pong') { st.rtt = st.rtt == null ? performance.now() - st.pingAt : 0.7 * st.rtt + 0.3 * (performance.now() - st.pingAt); return; }
        if (m.type === 'error') { st.err = m.why; st.rx = null; state(WHY[m.why] || m.why, true); }
        return;
      }
      const d = new DataView(e.data);
      if (d.getUint8(0) !== 6) return;
      const shift = d.getUint8(3), n = d.getUint16(8, true), idx = d.getUint32(4, true);
      const k = Math.pow(2, shift) / 8388608;
      const iq = new Float32Array(2 * n);
      for (let i = 0; i < 2 * n; i++) iq[i] = d.getInt16(12 + 2 * i, true) * k;
      for (let i = 0; i < n; i++) { ring[2 * rpos] = iq[2 * i]; ring[2 * rpos + 1] = iq[2 * i + 1]; rpos = (rpos + 1) % SN; }
      arrival(n);
      if (st.node) st.node.port.postMessage({ t: 'iq', iq, n, idx }, [iq.buffer]);
      else if (st.dsp) st.dsp.push(iq, n, idx);
    };
    ws.onclose = (e) => {
      st.ws = null;
      st.rx = null;
      const why = (e.reason || '').replace(/^seat:.*/, 'seat');
      state(WHY[why] || (why === 'seat' ? 'no seat on this spotter now — try again later' : 'the connection went — again in 3 s'), true);
      if (!WHY[why] || why === 'busy') setTimeout(connect, 3000);
    };
  }
  function BOARD_MS_FROM(m) {
    if (!m.receivers) state(WHY.none, true);
    else state(`${m.receivers - m.busy} of ${m.receivers} fast receivers free`);
  }
  setInterval(() => {
    if (st.ws && st.ws.readyState === 1) { st.pingAt = performance.now(); st.ws.send('p=1'); }
  }, 2000);
  // the antennas' names (Settings → Receiver)
  fetch('status.json', { headers: { 'X-Sk-Seat': seat } }).then((r) => r.json()).then((j) => {
    if (Array.isArray(j.antennas)) {
      st.ant = [j.antennas[0] || 'IN1', j.antennas[1] || 'IN2'];
      $('#rx-ph-a').textContent = st.ant[0];
      $('#rx-ph-b').textContent = st.ant[1];
      $('#rx-na').textContent = st.ant[0];
      $('#rx-nb').textContent = st.ant[1];
    }
  }).catch(() => { /* the names stay IN1, IN2 */ });

  $('#rx-step').value = STEP0[st.mode];
  fillBw();
  showFreq();
  showPh();
  fixedShow();
  connect();
  // a page opened by a click may start its sound at once; else the button
  startAudio().catch(() => { /* not allowed yet: ▶ Listen */ });
  addEventListener('pagehide', () => { if (st.ws) st.ws.send('off'); });
})();
