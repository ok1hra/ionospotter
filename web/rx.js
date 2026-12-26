// rx.js — Fast RX, the page (docs/FASTRX.md): one of the board's fast
// receivers — two antennas phased in the FPGA — tuned from here and heard
// with as little delay as the link allows. The socket /ws/fastrx (fastrx.h)
// brings 12 kHz IQ a millisecond at a time; rx-dsp.js turns it into sound
// in an AudioWorklet (rx-worklet.js), or in a ScriptProcessor where the page
// is not a secure context. Opened from the menu or a DX cluster's ⚡ as a
// popup of its own: rx.html?hz=&mode=cw|usb|lsb|am|rtty|jtty&call=
//
// The decoders' palettes are the waterfall's own (cw-palette.js,
// rtty-palette.js, jtty-palette.js), docked under the meters: CW and RTTY
// get this receiver's IQ as the waterfall's audio would bring it (8 kHz,
// the tuned frequency at a 600 Hz tone — decFeed below, on the page's
// thread, only while one is open); JTTY its USB audio, the tuned frequency
// as the dial. One at a time (a switch); ▴ folds it out of sight while it
// decodes. DeepCW's strip is not shown: its marks go on this page's own
// waterfall (cwMarks). `Wf` is what they ask the waterfall for.
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

/* the globals the palettes read (app.js has them on the main page) */
let status = null;                                    // status.json: [rtty_palette], jtty dials
// the board's top frequency (its Nyquist; Fast RX is the 122.88-16's: 61.44 MHz)
const fMax = () => (status && status.rp_board && status.rp_board.f_max) || 61440000;
let Wf = null;                                        // the palettes' waterfall: rx.js's stand-in
function fmtKhz(khz, d = 1, sep = ' ') {
  if (khz === undefined || khz === null || !Number.isFinite(Number(khz))) return '–';
  const [i, f] = (d === null ? String(Number(khz)) : Number(khz).toFixed(d)).split('.');
  return `${i.replace(/\B(?=(\d{3})+(?!\d))/g, sep)}${f !== undefined ? `.${f}` : ''}`;
}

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
  const RTTY_MARK = 85;                // an RTTY spot's frequency is its mark; the palettes tune the centre
  const st = {
    hz: Math.round(Number(q.get('hz')) || 7030000),
    mode: 'cw', bw: 250, pitch: 600, ph: 'gain', g: 0, p: 0, vol: 0.6,
    rx: null, ws: null, ctx: null, node: null, sp: null, dsp: null, stats: null, meters: null,
    rtt: null, ant: ['IN1', 'IN2'], quick: null, lastSend: 0, sendT: 0, err: null,
    arr: [], samples: 0, t0: null, level: null, levelAt: 0,
  };
  // what a link asks for: RTTY = CW-style listening on the pair's centre
  // (mark − 85, its tones at the pitch ± 85) with the RTTY palette; JTTY = USB
  let want = null;
  {
    const m = (q.get('mode') || '').toLowerCase();
    if (m === 'rtty') { st.mode = 'cw'; st.hz -= RTTY_MARK; st.bw = 500; want = 'rtty'; }
    else if (m === 'jtty') { st.mode = 'usb'; st.bw = BW0.usb; want = 'jtty'; }
    else if (BW[m]) { st.mode = m; st.bw = BW0[m]; if (m === 'cw') want = 'cw'; }
    if (q.get('call')) $('#rx-call').textContent = q.get('call');
  }
  try {
    const keep = JSON.parse(localStorage.getItem('skfastrx') || '{}');
    if (keep.pitch) st.pitch = keep.pitch;
    if (keep.vol != null) st.vol = keep.vol;
    if (keep.ph && !q.get('hz')) st.ph = keep.ph;
    st.fold = !!keep.fold;
  } catch (e) { /* none */ }
  const keep = () => {
    try { localStorage.setItem('skfastrx', JSON.stringify({ pitch: st.pitch, vol: st.vol, ph: st.ph, fold: st.fold })); } catch (e) { /* private */ }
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
  // the user moved the frequency: the palettes hear another station
  function userTune() {
    tune();
    decFeed.reset();
    if (typeof CwPal !== 'undefined' && CwPal.isOpen()) CwPal.tuned();
    if (typeof RttyPal !== 'undefined' && RttyPal.isOpen()) RttyPal.tuned();
    // JTTY decoding here: its dial follows, once the tuning rests (a new receiver each time)
    if (typeof JttyPal !== 'undefined' && JttyPal.hearing && JttyPal.hearing()) {
      clearTimeout(st.jttyT);
      st.jttyT = setTimeout(() => { if (JttyPal.hearing()) JttyPal.openHere(st.hz, bandOf(st.hz)); }, 400);
    }
    if (typeof OhfPal !== 'undefined' && OhfPal.hearing && OhfPal.hearing()) {
      clearTimeout(st.ohfT);
      st.ohfT = setTimeout(() => { if (OhfPal.hearing()) OhfPal.openHere(st.hz, bandOf(st.hz)); }, 400);
    }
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
    st.hz = Math.max(100000, Math.min(fMax(), st.hz));
    userTune();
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
        if (v > 100 && v < 61440) { st.hz = Math.round(v * 1000); userTune(); }
      }
      e.target.hidden = true;
      $('#rx-freq').hidden = false;
    }
  });
  const typing = (e) => e.target.tagName === 'INPUT' && e.target.type === 'text' || e.target.tagName === 'TEXTAREA';
  document.addEventListener('keydown', (e) => {
    if (typing(e)) return;
    if (e.key === 'ArrowRight') { nudge(1); e.preventDefault(); }
    else if (e.key === 'ArrowLeft') { nudge(-1); e.preventDefault(); }
    else if (e.key === 'ArrowUp') { nudge(10); e.preventDefault(); }
    else if (e.key === 'ArrowDown') { nudge(-10); e.preventDefault(); }
    else if (e.key === 'PageUp') { st.hz += 1000; userTune(); e.preventDefault(); }
    else if (e.key === 'PageDown') { st.hz -= 1000; userTune(); e.preventDefault(); }
    else if ((e.key === 'a' || e.key === 'b') && !e.repeat && !st.quick) { st.quick = e.key; tuneNow(); showPh(); }
  });
  document.addEventListener('keyup', (e) => {
    if ((e.key === 'a' || e.key === 'b') && st.quick) { st.quick = null; tuneNow(); showPh(); }
  });

  // ---- mode, width; ⚙: pitch, step ----------------------------------------------
  function fillBw() {
    $('#rx-bw').innerHTML = BW[st.mode].map((b) => `<option value="${b}"${b === st.bw ? ' selected' : ''}>${
      b >= 1000 ? (b / 1000).toFixed(b % 1000 ? 2 : 0).replace(/0$/, '') + ' kHz' : b + ' Hz'}</option>`).join('');
    document.querySelectorAll('.rx-cw-only').forEach((e) => { e.hidden = st.mode !== 'cw'; });
    document.querySelectorAll('#rx-mode button').forEach((b) => b.classList.toggle('on', b.dataset.m === st.mode));
  }
  function setModeTo(m) {
    st.mode = m;
    st.bw = BW0[st.mode];
    $('#rx-step').value = STEP0[st.mode];
    fillBw();
    dspMode();
    tune();
  }
  $('#rx-mode').addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (b) setModeTo(b.dataset.m);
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
  $('#rx-gear').addEventListener('click', (e) => {
    e.stopPropagation();
    const s = $('#rx-set');
    s.hidden = !s.hidden;
    $('#rx-gear').classList.toggle('on', !s.hidden);
  });
  document.addEventListener('click', (e) => {
    const s = $('#rx-set');
    if (!s.hidden && !e.target.closest('#rx-set')) { s.hidden = true; $('#rx-gear').classList.remove('on'); }
  });

  // ---- phasing ------------------------------------------------------------------
  function showPh() {
    const cur = st.quick || st.ph;
    document.querySelectorAll('#rx-ph button').forEach((b) => b.classList.toggle('on', b.dataset.ph === cur));
    const was = $('#rx-fixed').hidden;
    $('#rx-fixed').hidden = st.ph !== 'fixed';
    if (was !== $('#rx-fixed').hidden) fitWindow();
    $('#rx-g-lbl').textContent = cur === 'null' ? 'taken off' : 'Φ';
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
  // It starts by itself: the AudioContext at once, and where the browser keeps
  // it suspended (no click in this window yet), the first click or key here
  // resumes it — ▶ pulses until then.
  async function startAudio() {
    if (st.ctx) { if (st.ctx.state !== 'running') await st.ctx.resume(); return; }
    let ctx;
    try { ctx = new AudioContext({ latencyHint: 'interactive', sampleRate: 48000 }); }
    catch (e) { ctx = new AudioContext({ latencyHint: 'interactive' }); }
    st.ctx = ctx;
    ctx.onstatechange = listenBtn;
    if (ctx.audioWorklet && window.isSecureContext) {
      await ctx.audioWorklet.addModule('rx-dsp.js');
      await ctx.audioWorklet.addModule('rx-worklet.js');
      st.node = new AudioWorkletNode(ctx, 'fastrx', { numberOfInputs: 0, outputChannelCount: [2] });
      st.node.port.onmessage = (e) => { if (e.data.t === 'stats') stats(e.data); };
      st.node.port.postMessage({ t: 'vol', v: st.vol });
      st.node.connect(ctx.destination);
    } else {
      // no AudioWorklet (http:// on a LAN address): the page's own thread, 256 frames
      st.dsp = new window.RxDsp.Rx(ctx.sampleRate);
      st.dsp.gain = st.vol;
      st.sp = ctx.createScriptProcessor(256, 0, 1);
      let n = 0;
      st.sp.onaudioprocess = (e) => {
        const out = e.outputBuffer.getChannelData(0);
        st.dsp.render(out, out.length);
        n += out.length;
        if (n >= ctx.sampleRate / 10) { n = 0; const s = st.dsp.stats(); s.level = st.dsp.level(); stats(s); }
      };
      st.sp.connect(ctx.destination);
      note('http:// on a LAN address is not a secure context: the sound runs on the page\'s own thread (a little more delay, ' +
           'gaps when the page is busy). The shortest: open the spotter as https://, as http://localhost, or tell the browser ' +
           'this address is safe (chrome://flags → "Insecure origins treated as secure").');
    }
    dspMode();
    target(20);
    listenBtn();
  }
  function listenBtn() {
    const on = st.ctx && st.ctx.state === 'running';
    const b = $('#rx-listen');
    b.innerHTML = SkTheme.icon(on ? 'sound' : 'mute');
    b.classList.toggle('on', !!on);
    b.title = on ? 'the sound off' : 'the sound on';
    b.classList.toggle('ask', !on && !st.userStopped);
  }
  function flushAudio() {
    if (st.node) st.node.port.postMessage({ t: 'flush' });
    if (st.dsp) { st.dsp.r = st.dsp.w - st.dsp.target; st.dsp.lastIdx = null; }
  }
  $('#rx-listen').addEventListener('click', async (e) => {
    e.stopPropagation();
    if (st.ctx && st.ctx.state === 'running') { st.userStopped = true; await st.ctx.suspend(); listenBtn(); return; }
    st.userStopped = false;
    await startAudio();
    if (st.ctx.state !== 'running') await st.ctx.resume();
    flushAudio();
  });
  // the first gesture in this window starts the sound the browser held back
  const kick = async () => {
    if (st.userStopped || !st.ctx || st.ctx.state === 'running') return;
    try { await st.ctx.resume(); flushAudio(); } catch (e) { /* not yet */ }
  };
  document.addEventListener('pointerdown', kick, true);
  document.addEventListener('keydown', kick, true);
  function target(ms) {
    st.targetMs = ms;
    if (st.node) st.node.port.postMessage({ t: 'target', ms });
    if (st.dsp) st.dsp.target = Math.max(24, Math.round(ms * 12));
  }
  function note(t) { $('#rx-note').textContent = t || ''; fitWindow(); }

  // the jitter buffer's target from the arrivals: how late a packet comes
  // against the samples' own clock (the newest 3 s), the 99th percentile
  // over the earliest + 3 ms; an under-run puts 5 ms on it for a while
  // (≤ 30 ms, 2 ms a second off again — it once climbed to 60 and took two
  // minutes to come down)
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
    underBoost = Math.max(0, underBoost - 1);
    target(Math.min(300, Math.max(6, spread + 3 + underBoost)));
    // the clock drifts: the earliest packets' line follows it
    if (l[0] < -1) { st.t0 += l[0]; }
  }, 500);

  function stats(s) {
    st.stats = s;
    if (s.under > lastUnder) { underBoost = Math.min(30, underBoost + 5); lastUnder = s.under; }
    if (s.level != null) { st.level = s.level; st.levelAt = performance.now(); smeters(); }
    latency();
  }
  function latency() {
    const s = st.stats;
    if (!s) return;
    const net = st.rtt != null ? st.rtt / 2 : null;
    const out = st.ctx ? 1000 * ((st.ctx.baseLatency || 0) + (st.ctx.outputLatency || 0)) : 0;
    const blk = st.sp ? 1000 * 256 / st.ctx.sampleRate : 0;
    const parts = [['board', BOARD_MS], ['network', net], ['buffer', s.fill_ms], ['filter', s.filter_ms],
                   ['resampler', RESAMPLER_MS], ['block', blk || null], ['sound card', out || null]];
    // the sound card apart: the waterfall's number leaves it out too, and
    // the browser's guess of it (outputLatency) is often the biggest part
    const total = parts.reduce((a, [k, v]) => a + (k === 'sound card' ? 0 : v || 0), 0);
    $('#rx-lat-total').textContent = `${total.toFixed(0)} ms` + (out ? ` + card ${out.toFixed(0)}` : '');
    const txt = parts.filter(([, v]) => v != null).map(([k, v]) => `${k} ${v.toFixed(1)}`).join(' · ') +
      (s.under ? ` · gaps ${s.under}` : '');
    $('#rx-lat-parts').textContent = txt;
    $('#rx-lat-total').title = `from the antenna to the sound card: ${txt}. The board's share is computed, the network is half ` +
      'the round trip, the buffer as short as the link allows, the filter its group delay; "card" is what the browser says its ' +
      'sound output adds (the waterfall\'s delay leaves it out as well).';
  }

  // ---- the S-meter: the waterfall's, doubled — a row an antenna -----------------
  // waterfall.js's meter as an ICOM transceiver draws it (thin blocks along
  // S1 … S9, then +20 … +60 dB in red; dBm = dBFS + 10, the Red Pitaya's
  // full scale; S9 = −73 dBm, 6 dB an S-unit; fast up, 12 dB/s down, the
  // peak held a second), one scale over two rows. The level is the
  // receiver's own (the passband's loudest 10 ms of y, before the AGC, from
  // the DSP); each antenna's is that plus the board's passband power of A or
  // B against y's — with its NOISE taken to y's (2026-12-09, Dan: "v DX
  // clusteru 95|5, ale na S-metru je druhá anténa slabší o 3 S"): a receive
  // loop's level lies 10–20 dB under a full-size antenna's, noise and
  // station alike, and the raw levels said "weaker" of the antenna that
  // heard the station better. So the two rows part by how much better one
  // HEARS it (its signal + noise over its own noise) — what A↔B and A|B %
  // say; the raw level at each input is in the tip. The green mark: the
  // same antenna with phasing's SNR gain over it (snr_y − snr_a / snr_b).
  const SM_S0 = -127, SM_S9 = -73, SM_TOP = -13, SM_SPLIT = 0.56;
  // the board's full scale in dBm (status.json fs_dbm: [rp] fs_dbm over the board's)
  const smCal = () => (status && Number.isFinite(status.fs_dbm) ? status.fs_dbm : 10);
  const sm = [{ v: null, peak: null, peakT: 0, mark: null }, { v: null, peak: null, peakT: 0, mark: null }];
  let smT = 0, smTipT = 0;
  function smX(dbm, w) {
    const v = Math.max(SM_S0, Math.min(SM_TOP, dbm));
    return v <= SM_S9 ? ((v - SM_S0) / (SM_S9 - SM_S0)) * SM_SPLIT * w
      : (SM_SPLIT + ((v - SM_S9) / (SM_TOP - SM_S9)) * (1 - SM_SPLIT)) * w;
  }
  const smText = (dbm) => (dbm >= SM_S9 + 1 ? `S9+${Math.round(dbm - SM_S9)} dB` : `S${Math.max(0, Math.min(9, Math.round((dbm - SM_S0) / 6)))}`);
  function smDraw() {
    const c = $('#rx-smeter');
    const dpr = devicePixelRatio || 1, w = c.clientWidth || 280, h = c.clientHeight || 46;
    if (c.width !== Math.round(w * dpr) || c.height !== Math.round(h * dpr)) { c.width = Math.round(w * dpr); c.height = Math.round(h * dpr); }
    const x = c.getContext('2d');
    x.setTransform(dpr, 0, 0, dpr, 0, 0);
    x.fillStyle = SkTheme.c('--well'); x.fillRect(0, 0, w, h);
    const L = 44, R = 22, bw = w - L - R;            // L: the antennas' names; R: room for "+60dB"
    x.font = SkTheme.font(10, true); x.textBaseline = 'alphabetic';
    x.fillStyle = SkTheme.c('--text'); x.textAlign = 'left'; x.fillText('S', L - 10, 11); x.textAlign = 'center';
    for (const s of [1, 3, 5, 7, 9]) x.fillText(String(s), L + smX(SM_S0 + 6 * s, bw), 11);
    x.fillStyle = SkTheme.c('--bad');
    for (const d of [20, 40, 60]) x.fillText(`+${d}`, L + smX(SM_S9 + d, bw), 11);
    x.textAlign = 'right'; x.font = SkTheme.font(8, true); x.fillText('dB', w - 1, 11);
    x.fillStyle = SkTheme.c('--text-3');
    for (let s = 1; s <= 9; s++) x.fillRect(Math.round(L + smX(SM_S0 + 6 * s, bw)), 14, 1, s % 2 ? 3 : 2);
    x.fillStyle = SkTheme.c('--bad');
    for (let d = 10; d <= 60; d += 10) x.fillRect(Math.round(L + smX(SM_S9 + d, bw)), 14, 1, d % 20 ? 2 : 3);
    const s9 = L + SM_SPLIT * bw;
    for (let r = 0; r < 2; r++) {
      const y0 = 19 + r * 14, m = sm[r];
      x.fillStyle = SkTheme.c('--text-2'); x.textAlign = 'left'; x.font = SkTheme.font(10, true);
      let name = st.ant[r];
      while (name.length > 1 && x.measureText(name).width > L - 14) name = name.slice(0, -1);
      x.fillText(name, 1, y0 + 9);
      const lit = m.v != null ? L + smX(m.v, bw) : -1, pk = m.peak != null ? L + smX(m.peak, bw) : -1;
      for (let px = L; px < L + bw - 1; px += 3) {
        const red = px >= s9, on = px < lit || (pk >= 0 && Math.abs(px - pk) < 1.5);
        x.fillStyle = on ? (red ? SkTheme.c('--bad') : SkTheme.c('--text')) : (red ? SkTheme.a('--bad', 0.25) : SkTheme.c('--layer-2'));
        x.fillRect(px, y0, 2, 11);
      }
      if (m.mark != null && m.v != null) {          // where phasing puts this antenna
        const mx = Math.round(L + smX(m.v + m.mark, bw));
        x.fillStyle = SkTheme.c('--ok');
        x.fillRect(mx - 1, y0 - 2, 3, 15);
      }
    }
  }
  function smeters() {
    const m = st.meters, Lv = st.level;
    if (Lv == null) return;
    const now = performance.now(), dt = smT ? Math.min(1, (now - smT) / 1000) : 0;
    smT = now;
    const ph = st.quick || st.ph;
    const real = (v) => Number.isFinite(v) && v > -100;               // −200: none measured
    const tip = [];
    [['pa', 'snr_a', 'na'], ['pb', 'snr_b', 'nb']].forEach(([p, snr, nz], r) => {
      const s = sm[r];
      const raw = m && Number.isFinite(m[p]) && Number.isFinite(m.py) ? Lv + smCal() + (m[p] - m.py) : null;
      if (raw == null) { s.v = null; s.peak = null; s.mark = null; return; }
      // its noise taken to the output's: the rows compare as the antennas hear
      const some = (v) => Number.isFinite(v) && v > -190;               // −200: none measured
      const eq = some(m[nz]) && some(m.ny) ? m[nz] - m.ny : 0;
      const dbm = raw - eq;
      s.v = s.v == null || dbm > s.v ? dbm : Math.max(dbm, s.v - 12 * dt);   // falls 12 dB a second
      if (s.peak == null || dbm >= s.peak || now - s.peakT > 1000) { s.peak = Math.max(dbm, s.v); s.peakT = now; }
      // only from a measurement (agent 0.11): no station in the passband, or a
      // reading no one weight could give there, puts no mark
      const meas = m.mode === 'null' || m.gain != null;
      s.mark = ph !== 'a' && ph !== 'b' && meas && real(m[snr]) && real(m.snr_y) ? m.snr_y - m[snr] : null;
      tip.push(`${st.ant[r]}: ${smText(s.v)} · ${Math.round(s.v)} dBm` +
        (Math.abs(eq) >= 0.5 ? ` (at its input ${Math.round(raw)} dBm — its noise lies ${Math.abs(eq).toFixed(0)} dB ${eq > 0 ? 'over' : 'under'} the output's, taken out here)` : '') +
        (s.mark != null ? `, phasing ${s.mark >= 0 ? '+' : ''}${s.mark.toFixed(1)} dB over it (the green mark)` : ''));
    });
    smDraw();
    if (now - smTipT > 700) {
      smTipT = now;
      $('#rx-smeter').title = `${tip.join('\n')}\nThe two rows are on one noise floor: they part by how much better one antenna hears the station, not by the antennas' own levels.\n(dBm = dBFS ${smCal() < 0 ? '−' : '+'} ${Math.abs(smCal())}, an estimate — the board's full scale)`;
    }
  }

  // ---- the spectrum and the short waterfall under it ----------------------------
  // One 1024-point FFT every 80 ms on the page's thread (≈ 0.2 ms): a line on
  // the spectrum, a row on the waterfall — the sound never waits for it in an
  // AudioWorklet, and little enough for the ScriptProcessor's thread.
  const SN = 1024;
  const ring = new Float32Array(2 * SN);
  let rpos = 0, gotIq = false, fresh = 0;          // fresh: samples since the last picture
  const avg = new Float32Array(SN), inst = new Float32Array(SN);
  const HANN = new Float32Array(SN).map((_, k) => 0.5 - 0.5 * Math.cos(2 * Math.PI * (k + 0.5) / SN));
  const TW_C = new Float64Array(SN / 2), TW_S = new Float64Array(SN / 2);
  for (let k = 0; k < SN / 2; k++) { TW_C[k] = Math.cos(-2 * Math.PI * k / SN); TW_S[k] = Math.sin(-2 * Math.PI * k / SN); }
  const fre = new Float64Array(SN), fim = new Float64Array(SN);
  function fft(re, im) {
    const n = re.length;
    for (let i = 1, j = 0; i < n; i++) {
      let bit = n >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) { let t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (let len = 2; len <= n; len <<= 1) {
      const half = len >> 1, stp = n / len;
      for (let i = 0; i < n; i += len) {
        for (let k = 0; k < half; k++) {
          const c = TW_C[k * stp], s = TW_S[k * stp];
          const p = i + k, o = p + half;
          const xr = re[o] * c - im[o] * s, xi = re[o] * s + im[o] * c;
          re[o] = re[p] - xr; im[o] = im[p] - xi; re[p] += xr; im[p] += xi;
        }
      }
    }
  }
  const LUT = (() => {                 // the waterfall's colours (waterfall.js)
    const stops = [[0, [0, 0, 12]], [0.15, [0, 24, 90]], [0.35, [0, 80, 200]], [0.55, [0, 200, 200]],
                   [0.72, [210, 225, 0]], [0.86, [255, 120, 0]], [1, [255, 255, 255]]];
    const lut = new Uint8ClampedArray(256 * 3);
    for (let i = 0; i < 256; i++) {
      const v = i / 255;
      let k = 0;
      while (k < stops.length - 2 && v > stops[k + 1][0]) k++;
      const [a, ca] = stops[k], [b, cb] = stops[k + 1], t = (v - a) / (b - a);
      for (let c = 0; c < 3; c++) lut[i * 3 + c] = ca[c] + (cb[c] - ca[c]) * t;
    }
    return lut;
  })();
  let wfRow = null, wfFloor = null;
  function drawSpec() {
    for (let k = 0; k < SN; k++) {
      const p = (rpos + k) % SN;
      fre[k] = ring[2 * p] * HANN[k]; fim[k] = ring[2 * p + 1] * HANN[k];
    }
    fft(fre, fim);
    for (let k = 0; k < SN; k++) {
      const p = 10 * Math.log10((fre[k] * fre[k] + fim[k] * fim[k]) / SN / SN + 1e-20);
      inst[k] = p;
      avg[k] = avg[k] ? avg[k] + 0.35 * (p - avg[k]) : p;
    }
    const sorted = Array.from(avg).sort((a, b) => a - b);
    const floor = sorted[SN >> 2], top = Math.max(floor + 40, sorted[SN - 1] + 3);
    const span = 12000;
    const [lo, hi] = passband();
    // the passband's mean power (Parseval over the Hann window: Σw² = 0.375 N),
    // the S-meters' level while the sound's DSP gives none (not running yet)
    if (!st.ctx || st.ctx.state !== 'running' || st.levelAt < performance.now() - 500) {
      let pw = 0;
      for (let b = Math.ceil(lo * SN / span); b <= Math.floor(hi * SN / span); b++) {
        const k = (b + SN) % SN;
        pw += fre[k] * fre[k] + fim[k] * fim[k];
      }
      st.level = 10 * Math.log10(pw / (0.375 * SN * SN) + 1e-20);
      smeters();
    }
    // the spectrum
    {
      const cv = $('#rx-spec');
      const w = cv.clientWidth, h = cv.clientHeight;
      if (cv.width !== w) cv.width = w;
      if (cv.height !== h) cv.height = h;
      const g = cv.getContext('2d');
      const x = (f) => (f + span / 2) / span * w;
      g.fillStyle = SkTheme.c('--well');
      g.fillRect(0, 0, w, h);
      g.fillStyle = SkTheme.a('--ok', 0.14);
      g.fillRect(x(lo), 0, x(hi) - x(lo), h);
      g.strokeStyle = SkTheme.c('--line');
      g.lineWidth = 1;
      g.beginPath();
      for (let f = -5000; f <= 5000; f += 1000) { g.moveTo(x(f) + 0.5, 0); g.lineTo(x(f) + 0.5, h); }
      g.stroke();
      const y = (p) => h - (p - floor + 10) / (top - floor + 10) * h;
      g.strokeStyle = SkTheme.c('--text-2');
      g.beginPath();
      for (let k = 0; k < SN; k++) {
        const bin = (k + SN / 2) % SN;
        const px = x((k - SN / 2) * span / SN), py = Math.max(0, Math.min(h, y(avg[bin])));
        if (k) g.lineTo(px, py); else g.moveTo(px, py);
      }
      g.stroke();
      g.strokeStyle = SkTheme.c('--bad');
      g.beginPath(); g.moveTo(x(0) + 0.5, 0); g.lineTo(x(0) + 0.5, h); g.stroke();
      g.fillStyle = SkTheme.c('--text-3');
      g.font = SkTheme.font(10);
      for (let f = -4000; f <= 4000; f += 2000) g.fillText(`${f > 0 ? '+' : ''}${f / 1000} k`, x(f) + 3, h - 3);
    }
    // the waterfall: the newest row on top, the picture moved a pixel down
    {
      const cv = $('#rx-wf');
      const w = cv.clientWidth, h = cv.clientHeight;
      if (cv.width !== w || cv.height !== h) { cv.width = w; cv.height = h; wfRow = null; }
      const g = cv.getContext('2d');
      if (!wfRow || wfRow.width !== w) wfRow = g.createImageData(w, 1);
      wfFloor = wfFloor == null ? floor : wfFloor + 0.05 * (floor - wfFloor);
      const range = 45;
      g.drawImage(cv, 0, 0, w, h - 1, 0, 1, w, h - 1);
      const d = wfRow.data;
      for (let px = 0; px < w; px++) {
        const k = Math.floor(px / w * SN);
        const bin = (k + SN / 2) % SN;
        const v = Math.max(0, Math.min(255, Math.round((inst[bin] - wfFloor + 3) / range * 255)));
        d[px * 4] = LUT[v * 3]; d[px * 4 + 1] = LUT[v * 3 + 1]; d[px * 4 + 2] = LUT[v * 3 + 2]; d[px * 4 + 3] = 255;
      }
      g.putImageData(wfRow, 0, 0);
      // the passband's edges, faint
      g.fillStyle = SkTheme.a('--ok', 0.5);
      const x = (f) => Math.round((f + span / 2) / span * w);
      g.fillRect(x(lo), 0, 1, 1); g.fillRect(x(hi), 0, 1, 1);
    }
    cwMarks();
  }
  // The CW palette's strip, drawn here (Dan, 2026-12-08: DeepCW needs no
  // waterfall of its own in Fast RX, this one is finer): its tone — the
  // frequency heard, the 600 Hz of its audio — dashed yellow, the bin it
  // decodes green at the top and bottom, its passband's edges.
  function cwMarks() {
    const o = $('#rx-wf-ov'), w = o.clientWidth, h = o.clientHeight;
    if (o.width !== w || o.height !== h) { o.width = w; o.height = h; }
    const g = o.getContext('2d');
    g.clearRect(0, 0, w, h);
    const m = typeof CwPal !== 'undefined' && CwPal.marks ? CwPal.marks() : null;
    if (!m) return;
    const span = 12000, x = (f) => Math.round((f + span / 2) / span * w) + 0.5;
    g.fillStyle = SkTheme.a('--well', 0.45);
    g.fillRect(0, 0, Math.max(0, x(-m.bw / 2)), h);
    g.fillRect(x(m.bw / 2), 0, Math.max(0, w - x(m.bw / 2)), h);
    g.setLineDash([3, 3]); g.strokeStyle = SkTheme.c('--phase'); g.lineWidth = 1;
    g.beginPath(); g.moveTo(x(0), 0); g.lineTo(x(0), h); g.stroke();
    g.setLineDash([]); g.strokeStyle = SkTheme.c('--ok'); g.lineWidth = 2;
    const xd = x(m.dec);
    g.beginPath(); g.moveTo(xd, 0); g.lineTo(xd, 7); g.moveTo(xd, h - 7); g.lineTo(xd, h); g.stroke();
  }
  setInterval(() => { if (st.rx !== null && fresh >= 480 && !document.hidden) { fresh = 0; drawSpec(); } }, 80);
  function clickTune(e) {
    const cv = e.currentTarget;
    const f = (e.offsetX / cv.clientWidth - 0.5) * 12000;
    // a signal clicked: in CW to the tuned frequency; in SSB the dial so that
    // it lands in the passband's middle; AM its carrier
    const mid = st.mode === 'usb' ? SSB_LO + st.bw / 2 : st.mode === 'lsb' ? -(SSB_LO + st.bw / 2) : 0;
    const s = st.mode === 'cw' ? 10 : 50;
    st.hz = Math.round((st.hz + f - mid) / s) * s;
    userTune();
  }
  for (const id of ['#rx-spec', '#rx-wf']) {
    $(id).addEventListener('click', clickTune);
    $(id).addEventListener('wheel', (e) => { e.preventDefault(); nudge((e.deltaY < 0 ? 1 : -1) * (e.shiftKey ? 10 : 1)); }, { passive: false });
  }

  // ---- the meters ---------------------------------------------------------------
  const db1 = (v) => (v == null || !Number.isFinite(v) || v <= -100 ? '–' : `${v >= 0 ? '+' : ''}${v.toFixed(1)} dB`);
  const sg1 = (v) => `${v >= 0 ? '+' : ''}${v.toFixed(1)}`;
  const grade = (e, v, goodAt = 0.5) => {
    e.classList.toggle('good', v != null && v >= goodAt);
    e.classList.toggle('poor', v != null && v < -0.2);
  };
  function meters(m) {
    st.meters = m;
    $('#rx-snr-a').textContent = db1(m.snr_a);
    $('#rx-snr-b').textContent = db1(m.snr_b);
    $('#rx-snr-y').textContent = db1(m.snr_y);
    const ref = m.ref === 'B' ? st.ant[1] : st.ant[0];
    const g = $('#rx-gain'), gx = $('#rx-gain-x');
    if (m.mode === 'null') {
      g.textContent = db1(m.drop); gx.textContent = 'the passband\'s power'; grade(g, m.drop == null ? null : -m.drop);
    } else {
      // the gain taken apart (agent 0.11; phase2x2.h p2_split, the PC's
      // combiner's): two antennas whose noise is independent give at most the
      // sum of their SNRs, +3 dB; more is noise both hear alike, cancelled by
      // a null — "+2.9 ⊘+1.9" as the DX cluster's Φ dB. Measured only with a
      // station in the passband; a reading over what the best one weight
      // gives on the same bins is refused (`off`)
      const split = m.gain != null && m.canc != null && m.canc >= 0.5;
      if (split) {
        const b = Math.round(m.div * 10) / 10, c = Math.round(m.gain * 10) / 10 - b;
        g.innerHTML = `${sg1(b)} <span class="cx">${SkTheme.icon('cancel')}${sg1(c)}</span> dB`;
      } else {
        g.textContent = m.gain == null ? '–' : db1(m.gain);
      }
      g.title = m.gain != null
        ? (split
          ? `${db1(m.gain)} over the better antenna = ${db1(m.div)} combining (the most two antennas with independent noise give here) `
            + `and ${db1(m.canc)} cancelled: noise both antennas hear alike (its coherence |γ|² ${(m.coh_noise || 0).toFixed(2)}), nulled — `
            + 'a local noise source taken out, not the antennas\' gain'
          : `${db1(m.gain)} over the better antenna, all of it combining`
            + (m.bound != null ? ` (two antennas with independent noise give at most ${db1(m.bound)} here)` : ''))
        : m.off != null
          ? `${db1(m.off)} read — more than the best one weight gives on these bins (${db1(m.best)}): the measurement is off here, not phasing`
          : 'no station in the passband: neither antenna nor Σ stands −6 dB over the noise — nothing to measure the gain on';
      gx.textContent = m.gain != null ? `est. ${db1(m.est)}${m.guard ? ` · ${ref} alone` : ''}` : m.off != null ? 'not measured' : '';
      gx.title = m.gain == null ? g.title : m.guard ? 'phasing would not pay here: the better antenna alone' : 'the estimate from the covariances';
      grade(g, m.gain);
    }
    $('#rx-coh').textContent = `${(m.coh_noise * 100).toFixed(0)} %${m.corr ? ' MVDR' : ''}${m.pulse ? ' · pulse' : ''}`;
    $('#rx-coh').title = (m.corr ? 'the noise is one source: its null used (MVDR)' : '')
      + (m.pulse ? `${m.corr ? '\n' : ''}a broadband pulse (a spark, the mains): nothing learnt from it, the weight holds (3 s at most)` : '');
    $('#rx-w').textContent = m.w_db == null ? `${ref} alone` : `${db1(m.w_db)} ${m.w_deg.toFixed(0)}°`;
    $('#rx-w').title = `reference ${ref}`;
    const cv = $('#rx-phasor'), c2 = cv.getContext('2d'), c = cv.width / 2;
    c2.clearRect(0, 0, cv.width, cv.height);
    c2.strokeStyle = SkTheme.c('--line-2');
    c2.beginPath(); c2.arc(c, c, c - 3, 0, 2 * Math.PI); c2.stroke();
    c2.beginPath(); c2.moveTo(3, c); c2.lineTo(cv.width - 3, c); c2.moveTo(c, 3); c2.lineTo(c, cv.height - 3); c2.stroke();
    if (m.w_db != null) {
      const r = (c - 4) * Math.min(1, Math.pow(10, m.w_db / 20) / 2), a = -m.w_deg * Math.PI / 180;
      c2.strokeStyle = SkTheme.c('--ok');
      c2.lineWidth = 2;
      c2.beginPath(); c2.moveTo(c, c); c2.lineTo(c + r * Math.cos(a), c + r * Math.sin(a)); c2.stroke();
      c2.lineWidth = 1;
    }
    smeters();
  }

  // ---- the decoders' audio: 12 kHz IQ → 8 kHz real audio ---------------------------
  // What the waterfall hands its palettes (waterfall.h SKIM_WF_AUDIO_*), made of
  // this receiver's IQ on the page's thread, only while a palette wants it:
  // the IQ moved down `shift` Hz, a complex low-pass (Butterworth 4, ± lp Hz),
  // moved up `out` Hz, its real part, 12 → 8 kHz by linear interpolation (the
  // signal is under 3.4 kHz), a slow AGC, 20 ms at a time to deliver().
  //   CW, RTTY: shift 0, ± 650 Hz, out 600 — the tuned frequency at a 600 Hz tone
  //   JTTY:     shift 1650, ± 1400 Hz, out 1650 — USB audio 250–3050 Hz over the dial
  const makeFeed = (shiftHz, lpHz, outHz, want, deliver) => window.RxDsp.feed(shiftHz, lpHz, outHz, want, deliver);
  const decFeed = makeFeed(0, 650, 600, () => {
    const cw = typeof CwPal !== 'undefined' && CwPal.isOpen(), rt = typeof RttyPal !== 'undefined' && RttyPal.isOpen();
    return cw || rt ? { cw, rt } : null;
  }, (out, w) => { if (w.cw) CwPal.samples(out); if (w.rt) RttyPal.samples(out); });
  const usbFeed = makeFeed(1650, 1400, 1650,
    () => typeof JttyPal !== 'undefined' && JttyPal.hearing && JttyPal.hearing(),
    (out) => JttyPal.samples(out));
  //   OHF:      shift 1500, ± 1450 Hz, out 1700 — the 2.8 kHz channel as the waterfall
  //             gives it (200 Hz under the dial: the carrier at 1700 Hz, ohf-palette.js)
  const ohfFeed = makeFeed(1500, 1450, 1500 + (typeof OhfPal !== 'undefined' ? OhfPal.OFF : 200),
    () => typeof OhfPal !== 'undefined' && OhfPal.hearing && OhfPal.hearing(),
    (out) => OhfPal.samples(out));

  // ---- the palettes' waterfall ----------------------------------------------------
  const BANDS = [[1800, 2000, '160m'], [3500, 3800, '80m'], [5330, 5410, '60m'], [7000, 7300, '40m'], [10100, 10150, '30m'],
    [14000, 14350, '20m'], [18068, 18168, '17m'], [21000, 21450, '15m'], [24890, 24990, '12m'], [28000, 29700, '10m'], [50000, 54000, '6m']];
  const bandOf = (hz) => { const k = hz / 1000; const b = BANDS.find(([a, z]) => k >= a && k <= z); return b ? b[2] : 'Fast RX'; };
  Wf = {
    state: () => ({ live: !!st.ws && st.rx != null, f: st.hz, on: true, band: bandOf(st.hz) }),
    retune: (hz) => { st.hz = Math.round(hz); tune(); decFeed.reset(); },
    paletteChanged: () => decUi(),
    // the JTTY palette decoding HERE: this receiver on its dial in USB
    jttyListen: (hz) => {
      if (!hz) { decUi(); return; }
      if (st.mode !== 'usb') setModeTo('usb');
      if (Math.abs(hz - st.hz) > 1) { st.hz = Math.round(hz); tune(); }
      usbFeed.reset();
      decUi();
    },
    // the OHF palette the same way (the tuned frequency is the dial: no offset here)
    ohfListen: (hz) => {
      if (!hz) { decUi(); return; }
      if (st.mode !== 'usb') setModeTo('usb');
      if (Math.abs(hz - st.hz) > 1) { st.hz = Math.round(hz); tune(); }
      ohfFeed.reset();
      decUi();
    },
    ohfOff: 0,
    idleDials: () => [],
    ft8Opened() {}, ft8Closed() {}, ft8Focus() {}, ft8Stamp() {}, ft8Ui() { decUi(); },
  };
  const PALS = { cw: () => (typeof CwPal !== 'undefined' ? CwPal : null),
                 rtty: () => (typeof RttyPal !== 'undefined' ? RttyPal : null),
                 jtty: () => (typeof JttyPal !== 'undefined' ? JttyPal : null),
                 ohf: () => (typeof OhfPal !== 'undefined' ? OhfPal : null) };
  let statusT = 0;
  function loadStatus() {
    return fetch('status.json', { headers: { 'X-Sk-Seat': seat }, cache: 'no-store' }).then((r) => r.json()).then((j) => {
      status = j;
      if (Array.isArray(j.antennas)) {
        st.ant = [j.antennas[0] || 'IN1', j.antennas[1] || 'IN2'];
        for (const id of ['#rx-ph-a', '#rx-na2']) $(id).textContent = st.ant[0];
        for (const id of ['#rx-ph-b', '#rx-nb2']) $(id).textContent = st.ant[1];
      }
      return j;
    }).catch(() => null);
  }
  function decUi() {
    let any = false;
    for (const [k, P] of Object.entries(PALS)) {
      const b = document.querySelector(`#rx-dec [data-d="${k}"]`), p = P();
      const on = !!(p && p.isOpen());
      any = any || on;
      if (b) b.classList.toggle('on', on);
    }
    // the fold: the palette's bar and text out of sight, still decoding
    $('#rx-fold').hidden = !any;
    $('#rx-fold').classList.toggle('on', st.fold);
    $('#rx-fold').innerHTML = SkTheme.icon(st.fold ? 'down' : 'up');
    $('#rx-fold').title = st.fold ? 'show the decoder\'s bar and text again'
      : 'fold the decoder\'s bar and text — it keeps decoding; the window gets smaller';
    $('#tab-waterfall').classList.toggle('folded', any && st.fold);
    cwMarks();
    // JTTY's dials come with status.json: fetched while it is open
    const j = PALS.jtty(), o = PALS.ohf(), dOpen = !!((j && j.isOpen()) || (o && o.isOpen()));
    if (dOpen && !statusT) statusT = setInterval(loadStatus, 5000);
    if (!dOpen && statusT) { clearInterval(statusT); statusT = 0; }
    fitWindow();
  }
  // one decoder at a time (Dan, 2026-12-08): a switch, not three toggles —
  // the one lit goes off, another one lit closes it first
  async function decToggle(k) {
    const p = PALS[k]();
    if (!p) return;
    if (p.isOpen()) { p.close(); decUi(); return; }
    let wasJtty = false;
    for (const [o, P] of Object.entries(PALS)) {
      const q2 = P();
      if (o !== k && q2 && q2.isOpen()) { if (o === 'jtty' || o === 'ohf') wasJtty = true; q2.close(); }
    }
    // JTTY put the receiver in USB: CW and RTTY are heard in CW again
    if (wasJtty && k !== 'jtty' && k !== 'ohf' && st.mode === 'usb') setModeTo('cw');
    if (k === 'jtty' || k === 'ohf') {
      await loadStatus();                              // the dials, for the palette's list
      p.openHere(st.hz, bandOf(st.hz));                // decoded here, on this frequency as the dial
    } else {
      p.open();
      p.clear();
      decFeed.reset();
    }
    decUi();
  }
  $('#rx-dec').addEventListener('click', (e) => {
    const b = e.target.closest('button[data-d]');
    if (b) decToggle(b.dataset.d);
  });
  $('#rx-fold').addEventListener('click', () => { st.fold = !st.fold; keep(); decUi(); });

  // the popup as tall as the page: a palette opened or closed grows or shrinks it
  let fitT = 0;
  function fitWindow() {
    clearTimeout(fitT);
    fitT = setTimeout(() => {
      if (!window.opener && !st.popup) return;
      const want = Math.min(screen.availHeight - 40, document.documentElement.scrollHeight);
      const d = want - innerHeight;
      if (Math.abs(d) > 4) { try { resizeBy(0, d); } catch (e) { /* not a popup */ } }
    }, 60);
  }
  st.popup = !!window.opener;

  // ---- the socket -----------------------------------------------------------------
  const WHY = {
    busy: 'every fast receiver is taken — try again later',
    none: 'the board has no fast receivers (Settings → Receiver → Stream: IonoSpotter 16 slots + 4 fast receivers)',
    access: 'this spotter\'s fast receivers are not for this address (Settings → Receiver → Fast receivers: who may)',
    off: 'the fast receivers are switched off in Settings',
    login: 'sign in on the spotter\'s page first',
    get frequency() { return `that frequency is outside 0.1–${(fMax() / 1e6).toFixed(2)} MHz`; },
  };
  function state(t, bad) {
    const e = $('#rx-state');
    e.textContent = t;
    e.title = t;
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
        if (m.type === 'hello') { hello(m); return; }
        if (m.type === 'tuned') {
          st.rx = m.rx;
          st.err = null;
          state(m.rx == null ? 'given back' : `receiver ${m.rx + 1} · ${m.mode}`);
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
      gotIq = true;
      fresh += n;
      arrival(n);
      decFeed.push(iq, n);
      usbFeed.push(iq, n);
      ohfFeed.push(iq, n);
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
  function hello(m) {
    if (!m.receivers) state(WHY.none, true);
    else state(`${m.receivers - m.busy} of ${m.receivers} fast receivers free`);
  }
  setInterval(() => {
    if (st.ws && st.ws.readyState === 1) { st.pingAt = performance.now(); st.ws.send('p=1'); }
  }, 2000);

  if (typeof SkCalls !== 'undefined') SkCalls.setHeaders(() => ({ 'X-Sk-Seat': seat }));
  $('#rx-step').value = STEP0[st.mode];
  fillBw();
  showFreq();
  showPh();
  fixedShow();
  connect();
  // the antennas' names, [rtty_palette]; then the palette the link asked for
  loadStatus().then(() => {
    if (want === 'rtty' && PALS.rtty()) decToggle('rtty');
    else if (want === 'cw' && PALS.cw() && PALS.cw().onSpot()) decToggle('cw');
    else if (want === 'jtty' && PALS.jtty()) decToggle('jtty');
  });
  startAudio().catch(() => { /* not allowed yet: ▶, or the first click */ }).finally(listenBtn);
  fitWindow();
  addEventListener('pagehide', () => { if (st.ws && st.ws.readyState === 1) st.ws.send('off'); });
})();
