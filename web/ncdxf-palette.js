// ncdxf-palette.js — the NCDXF palette over the waterfall: the detector of the
// beacons at work on one of their five frequencies (docs/NCDXF.md "The palette"):
// the slot running as it comes, the one before as it was decided — the power at
// the place found, which of the four powers got through and how strong, where it was
// looked for, whose call the keying was likest to — and every beacon's last turn
// on every band. It measures nothing itself: /api/ncdxf?scope=<band>&since=<n>.
//
// Opening it puts the frequency ± 500 Hz in the left half of the waterfall and the
// palette in its right half; closing it brings the view back. Opened by NCDXF in the
// waterfall's bar, from Statistics, by a beacon on the map, or by a link
// (#listen=14100000&mode=NCDXF). Its speaker plays the frequency (Wf.timeListen).
//
// Copyright (C) 2027 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

const NcdxfPal = (() => {
  const KEY = 'skncdxfpal';
  const MIN_W = 360, MIN_H = 260, SIDE = 500;
  const { LIST, WATTS, db, arrow } = Ncdxf;
  const escH = (s) => String(s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const mem = (() => { try { return JSON.parse(localStorage.getItem(KEY) || '{}') || {}; } catch (e) { return {}; } })();
  const save = () => { try { localStorage.setItem(KEY, JSON.stringify(mem)); } catch (e) { /* private */ } };
  const wf = () => (typeof Wf !== 'undefined' ? Wf : null);
  const still = typeof matchMedia === 'function' ? matchMedia('(prefers-reduced-motion: reduce)') : { matches: false };

  let el = null, open = false, dial = null, pollT = 0, tickT = 0, busy = false, err = '';
  let d = null, off = 0, since = -1, last = null, beacons = [], turns = [], stamped = new Set();

  // the beacon frequencies on the bands received; off = [ncdxf] does not measure it
  function dials() {
    const w = wf(), n = typeof status !== 'undefined' && status && status.ncdxf, on = n && n.on ? n.bands.map((b) => b.band) : [];
    if (!w || !w.bandsAt) return [];
    const out = [];
    for (const [band, khz] of LIST) {
      const hz = khz * 1000, b = w.bandsAt(hz - SIDE, hz + SIDE)[0];
      if (b) out.push({ key: band, hz, mode: 'NCDXF', dial_hz: hz, lo_hz: hz - SIDE, hi_hz: hz + SIDE, rx: b.rx, band: b.name, off: !on.includes(band) });
    }
    return out;
  }
  const now = () => Date.now() + off;                // IonoSpotter's clock, ms
  const slotOf = (ms) => Math.floor(ms / 10000);
  const whose = (slot, band) => Ncdxf.who(beacons, slot, band);
  const ago = (utc) => { const s = Math.max(0, now() / 1000 - utc); return s < 90 ? 'just now' : `${Math.round(s / 60)} min ago`; };

  // ---- where it stands (as time-palette.js) ---------------------------------------
  function clampBox() {
    const vw = innerWidth, vh = innerHeight;
    mem.w = Math.max(Math.min(MIN_W, vw - 8), Math.min(vw - 8, Math.round(mem.w || 600)));
    mem.h = Math.max(MIN_H, Math.min(vh - 8, Math.round(mem.h || 620)));
    if (typeof mem.x !== 'number' || typeof mem.y !== 'number') { mem.x = vw - mem.w - 16; mem.y = 80; }
    mem.x = Math.max(0, Math.min(vw - mem.w, mem.x));
    mem.y = Math.max(0, Math.min(vh - mem.h, mem.y));
  }
  function place() {
    clampBox();
    el.style.left = `${mem.x}px`; el.style.top = `${mem.y}px`;
    el.style.width = `${mem.w}px`; el.style.height = `${mem.h}px`;
  }
  function toRight() {                               // the waterfall's right half, down to the window's edge
    const w = wf(), r = w && w.rightHalf ? w.rightHalf() : null;
    if (!r || !el) return;
    Object.assign(mem, { x: r.x, y: r.y, w: Math.max(MIN_W, r.w), h: Math.max(MIN_H, r.h, innerHeight - r.y - 8) });
    place();
    save();
    put = boxOf();
  }
  let settled = 0, put = '';                         // the page's picture rolls up after it was opened: it goes with the waterfall
  const boxOf = () => `${mem.x},${mem.y},${mem.w},${mem.h}`;
  function follow() { if (Date.now() - settled < 9000 && put === boxOf()) toRight(); }
  function mountDrag(head) {
    let g = null;
    head.addEventListener('pointerdown', (e) => {
      if (e.target.closest('button, select')) return;
      g = { dx: e.clientX - el.offsetLeft, dy: e.clientY - el.offsetTop };
      try { head.setPointerCapture(e.pointerId); } catch (err2) { /* not a live pointer */ }
      e.preventDefault();
    });
    head.addEventListener('pointermove', (e) => {
      if (!g) return;
      mem.x = e.clientX - g.dx; mem.y = e.clientY - g.dy;
      clampBox();
      el.style.left = `${mem.x}px`; el.style.top = `${mem.y}px`;
    });
    const end = () => { if (g) { g = null; save(); } };
    head.addEventListener('pointerup', end);
    head.addEventListener('pointercancel', end);
  }
  function build() {
    el = document.createElement('div');
    el.className = 'ft8-pal ncdxf-pal';
    el.hidden = true;
    el.innerHTML = `
      <div class="fp-head">
        <span class="fp-title">NCDXF</span>
        <select class="fp-dial" title="the beacons' frequency shown (every one a band holds is measured all the time)" aria-label="frequency"></select>
        <span class="fp-state"></span>
        <button type="button" class="fp-snd" aria-pressed="false" aria-label="listen to the beacons"></button>
        <button type="button" class="fp-close" title="close (the waterfall's view comes back)" aria-label="close">${SkTheme.icon('close')}</button>
      </div>
      <div class="tp-body">
        <p class="fp-empty tp-empty" hidden></p>
        <div class="tp-in">
          <div class="tp-now"><b class="tp-clock np-call">–</b><span class="np-who"></span></div>
          <canvas class="np-live" role="img" aria-label="the slot running: the power at the beacon's frequency"></canvas>
          <h3 class="np-h"></h3><canvas class="np-was" role="img" aria-label="the slot before: the power at the place found"></canvas>
          <div class="np-two">
            <div><h3>Which power got through</h3><div class="np-pw"></div></div>
            <div class="np-why">
              <div><h3>Where it was found <small class="mut">score by Hz</small></h3><canvas class="np-hz" role="img" aria-label="the score at each frequency looked at"></canvas></div>
              <div><h3>Whose call it is <small class="mut">likeness, 1 = exactly</small></h3><canvas class="np-key" role="img" aria-label="how well the keying is each beacon's call"></canvas></div>
            </div>
          </div>
          <div class="tp-fields"></div>
          <h3>Every beacon, its last turn <small class="mut">dB in 2500 Hz and the weakest power heard; a band's name switches to it</small></h3>
          <div class="np-tab"></div>
        </div>
      </div>`;
    document.querySelector('#tab-waterfall').appendChild(el);
    mountDrag(el.querySelector('.fp-head'));
    el.querySelector('.fp-close').addEventListener('click', () => setOpen(false));
    el.querySelector('.fp-snd').addEventListener('click', () => {
      const w = wf();
      if (!w || !dial) return;
      before = false;                                // the sound is the palette's now: it ends with it
      w.timeListen(dial.hz, !hearing());
    });
    const to = (key) => { const x = dials().find((y) => y.key === key); if (x && (!dial || x.key !== dial.key)) setDial(x); };
    el.querySelector('.fp-dial').addEventListener('change', (e) => to(e.target.value));
    el.querySelector('.np-tab').addEventListener('click', (e) => { const b = e.target.closest('button[data-b]'); if (b) to(b.dataset.b); });
    new ResizeObserver(() => {
      if (!open) return;
      mem.w = el.offsetWidth; mem.h = el.offsetHeight;
      save();
      el.classList.toggle('low', el.offsetWidth < 520);
      draw();
    }).observe(el);
    addEventListener('resize', () => { if (open) place(); });
    addEventListener('sk-fonts', () => { if (open) draw(); });
  }

  // ---- its sound --------------------------------------------------------------------
  const sound = () => ({ mode: 'cw', bw: 250, tip: 'the beacons as they are sent, CW in 250 Hz: each one\'s call, then its four dashes' });
  let before = false;                                // a sound was on when the palette opened: it stays after it
  function hearing() {
    const w = wf(), s = w && dial ? w.state() : null;
    return !!s && s.on && Math.abs(s.f - dial.hz) < 1;
  }
  function soundUi() {
    if (!el || !open) return;
    const b = el.querySelector('.fp-snd'), on = hearing();
    b.hidden = !dial;
    if (b.dataset.on !== String(on)) { b.dataset.on = String(on); b.innerHTML = SkTheme.icon(on ? 'sound' : 'mute'); b.classList.toggle('on', on); b.setAttribute('aria-pressed', String(on)); }
    b.title = on ? `heard: ${sound().tip} — click to mute` : `listen — ${sound().tip}`;
  }

  // ---- the frequency shown ----------------------------------------------------------
  function dialsUi() {
    const sel = el.querySelector('.fp-dial'), html = dials().map((x) => `<option value="${escH(x.key)}">${escH(`${x.key} · ${fmtKhz(x.hz / 1000)} kHz${x.off ? ' · not measured' : ''}`)}</option>`).join('');
    if (sel.dataset.html !== html) { sel.dataset.html = html; sel.innerHTML = html; }
    if (dial) sel.value = dial.key;
  }
  function setDial(x) {
    const w0 = wf(), s0 = w0 ? w0.state() : null, on = hearing() || (!!s0 && s0.on && Math.abs(s0.f - x.hz) <= SIDE);
    dial = x;
    d = null; since = -1; last = null; turns = []; err = ''; stamped = new Set();
    mem.key = x.key; save();
    dialsUi();
    const w = wf();
    if (w) { w.ft8Focus(x, true); w.timeListen(x.hz, on || undefined); }
    toRight();
    settled = Date.now();
    draw();
    poll();
  }
  async function poll() {
    if (!open || !dial || dial.off || busy || document.hidden) return;
    const mine = dial;
    busy = true;
    try {
      const t0 = performance.now();
      const r = await fetch(`api/ncdxf?scope=${encodeURIComponent(mine.key)}&since=${since}`, { cache: 'no-store' });
      const a = await r.json();
      if (mine !== dial) return;
      if (!r.ok || !a.on || a.seq === undefined) throw new Error(a.error || (r.ok ? 'this IonoSpotter is too old for it' : `HTTP ${r.status}`));
      err = '';
      off = a.now + (performance.now() - t0) / 2 - Date.now();
      d = a; since = a.seq;
      if (a.beacons) beacons = a.beacons;
      const fresh = a.last && (!last || a.last.utc !== last.utc);
      if (fresh) { last = a.last; turns.push(last); turns = turns.slice(-24); }
      if (fresh || a.beacons) draw(); else { state(); live(); }
      if (fresh) { const w = wf(); if (w) w.ft8Stamp(); }
    } catch (e) {
      err = e.message || String(e);
      state();
    } finally {
      busy = false;
    }
  }

  // ---- drawing ----------------------------------------------------------------------
  function canvas(c, h) {
    const dpr = devicePixelRatio || 1, w = Math.max(60, c.clientWidth);
    c.style.height = `${h}px`;
    if (c.width !== Math.round(w * dpr) || c.height !== Math.round(h * dpr)) { c.width = Math.round(w * dpr); c.height = Math.round(h * dpr); }
    const g = c.getContext('2d');
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    g.fillStyle = SkTheme.c('--well'); g.fillRect(0, 0, w, h);
    g.font = SkTheme.font(12); g.textBaseline = 'alphabetic';
    return [g, w];
  }
  // the dots and dashes of a character, for the letters over them
  const LEN = { A: 2, B: 4, C: 4, D: 3, E: 1, F: 4, G: 3, H: 4, I: 2, J: 4, K: 3, L: 4, M: 2, N: 2, O: 3, P: 4, Q: 4, R: 3, S: 3, T: 1, U: 3, V: 4, W: 3, X: 4, Y: 4, Z: 4 };
  const FROM = -200, SPAN = 10200;                   // ms of a slot drawn
  // the power over the slot: what is sent when behind it, the letters and the watts over it
  function trace(cls, t, at) {
    const h = 88, top = 17, foot = 15, [g, w] = canvas(el.querySelector(cls), h), X = (ms) => ((ms - FROM) / SPAN) * w;
    const v = t && t.v ? t.v : [], hi = Math.max(24, ...v) + 2, lo = -8, Y = (x) => top + (h - top - foot) * (1 - (Math.max(lo, x) - lo) / (hi - lo));
    if (t && t.marks) {
      const start = t.t_ms ?? 80, m = t.marks, cw = m.length - 4;
      for (const [a, b] of m) { g.fillStyle = SkTheme.a('--ncdxf', 0.2); g.fillRect(X(start + a), top, Math.max(1, X(b) - X(a)), h - top - foot); }
      g.fillStyle = SkTheme.c('--text-2'); g.textAlign = 'center';
      let i = 0;
      for (const ch of t.call) {
        const n = LEN[ch] || 5;
        if (i + n <= cw) g.fillText(ch, X(start + (m[i][0] + m[i + n - 1][1]) / 2), 12);
        i += n;
      }
      WATTS.forEach((p, q) => { const x = m[cw + q], l = w < 460 ? p.replace(' W', '') : p; g.fillText(l, X(start + (x[0] + x[1]) / 2), 12); });
    }
    g.fillStyle = SkTheme.c('--grid'); g.fillRect(0, Math.round(Y(0)), w, 1);
    g.fillStyle = SkTheme.c('--text-2');
    for (let s = 0; s < 10; s += w < 460 ? 2 : 1) { g.textAlign = s ? 'center' : 'left'; g.fillText(s ? String(s) : '0 s', X(1000 * s), h - 3); }
    if (v.length) {
      const P = new Path2D();
      v.forEach((x, k) => { const px = X(t.from + k * t.step), py = Y(x); if (k) P.lineTo(px, py); else P.moveTo(px, py); });
      const F = new Path2D(P);
      F.lineTo(X(t.from + (v.length - 1) * t.step), Y(lo)); F.lineTo(X(t.from), Y(lo)); F.closePath();
      g.fillStyle = SkTheme.a('--ncdxf', 0.2); g.fill(F);
      g.strokeStyle = SkTheme.c('--ncdxf'); g.lineWidth = 1.5; g.lineJoin = 'round'; g.stroke(P);
    }
    if (at !== undefined) { g.fillStyle = SkTheme.c('--text'); g.fillRect(Math.round(X(at)), top, 1, h - top - foot); }
    return [g, w, h];
  }
  function live() {
    if (!el || !open || !dial || dial.off) return;
    const t = now(), slot = slotOf(t), b = whose(slot, dial.key), nx = whose(slot + 1, dial.key), L = d && d.live && d.live.utc === slot * 10 ? d.live : null, in_ = t - slot * 10000;
    const call = el.querySelector('.np-call'), who = el.querySelector('.np-who');
    if (call.textContent !== (b ? b.call : '–')) call.textContent = b ? b.call : '–';
    const html = b ? `<span>${escH(b.place)}${b.km == null ? '' : ` · ${fmt(b.km)} km · ${b.az}° ${arrow(b.az)}`}</span><span class="mut">sends now, ${10 - Math.floor(in_ / 1000)} s left · then ${escH(nx ? nx.call : '–')}</span>` : '';
    if (who.dataset.html !== html) { who.dataset.html = html; who.innerHTML = html; }
    const [g, w, h] = trace('.np-live', L ? { call: L.call, marks: L.marks, t_ms: L.t_ms, v: L.v, from: L.from_ms, step: L.step_ms } : null, still.matches ? Math.floor(in_ / 1000) * 1000 : in_);
    const say = L && !L.known ? 'its exact frequency is not known yet: it is looked for when its turn is over' : L && L.v && !L.v.length && in_ > 2500 ? 'the noise is measured at the end of the first slot' : '';
    if (say) {
      g.textAlign = 'center'; g.lineWidth = 4; g.lineJoin = 'round';
      g.strokeStyle = SkTheme.c('--well'); g.strokeText(say, w / 2, h / 2 + 8, w - 16);
      g.fillStyle = SkTheme.c('--text'); g.fillText(say, w / 2, h / 2 + 8, w - 16);
    }
  }
  const VERDICT = { h: 'heard', m: 'maybe', '-': 'not heard' };
  const WHY = { h: 'its place and its call both fit', m: 'something is there, too weak to be sure: twice within four turns at the same place would do', '-': 'nothing at its place keys its call' };
  function before_() {
    const H = el.querySelector('.np-h'), l = last;
    if (!l) { H.innerHTML = 'The turn before <small class="mut">comes when this one is over</small>'; trace('.np-was', null); return; }
    H.innerHTML = `The turn before: <b>${escH(l.call)}</b> <span class="np-v ${l.st === 'h' ? 'ok' : ''}">${VERDICT[l.st]}${l.st === 'h' ? `, ${db(l.snr)}` : ''}</span> <small class="mut">${WHY[l.st]}</small>`;
    // not heard: where it was looked for, not where the noise happened to fit best
    trace('.np-was', { call: l.call, marks: l.marks, t_ms: l.st === '-' ? l.look.t_ms : l.t_ms, v: l.trace.v, from: l.trace.from_ms, step: l.trace.step_ms });
  }
  // the four powers: how strong each was, the limit under which a dash of a second is lost
  function powers() {
    const LO = -35, HI = 25, X = (v) => Math.max(0, Math.min(100, (100 * (v - LO)) / (HI - LO))), l = last;
    el.querySelector('.np-pw').innerHTML = WATTS.map((p, q) => {
      const v = l && l.st !== '-' && q < l.dashes ? l.w[q] : null;
      return `<div${v == null ? ' class="no"' : ''} title="${escH(v == null ? `the dash with ${p} did not stand over the noise` : `the dash with ${p}: ${db(v)} in 2500 Hz`)}"><span>${p}</span><i><u style="width:${v == null ? 0 : X(v).toFixed(1)}%"></u><s style="left:${X(l ? l.w_min : -25.5).toFixed(1)}%"></s></i><b>${v == null ? 'lost' : db(v)}</b></div>`;
    }).join('') + `<small class="mut">SNR in 2500 Hz; the line, ${db(l ? l.w_min : -25.5)}, is the least a dash of one second needs</small>`;
  }
  function byHz() {
    const h = 96, foot = 15, [g, w] = canvas(el.querySelector('.np-hz'), h), l = last;
    if (!l || !l.by_hz.v.length) return;
    const v = l.by_hz.v, a = l.by_hz.from, b = a + l.by_hz.step * (v.length - 1), R = Math.sqrt, hi = R(Math.max(20, ...v) * 1.1), X = (f) => ((f - a) / Math.max(1e-6, b - a)) * w, Y = (s) => (h - foot) * (1 - R(s) / hi);
    for (const [s, t] of [[d.maybe, 'maybe'], [l.wide ? d.wide : d.heard, 'heard']]) {
      g.fillStyle = SkTheme.a('--text', 0.28); g.fillRect(0, Math.round(Y(s)), w, 1);
      g.fillStyle = SkTheme.c('--text-2'); g.textAlign = t === 'heard' ? 'left' : 'right'; g.fillText(`${t} ${s}`, t === 'heard' ? 3 : w - 3, Math.max(11, Math.round(Y(s)) - 3));   // apart: the two lines lie close
    }
    g.beginPath();
    v.forEach((s, k) => { const x = X(a + k * l.by_hz.step), y = Y(s); if (k) g.lineTo(x, y); else g.moveTo(x, y); });
    g.strokeStyle = SkTheme.c('--ncdxf'); g.lineWidth = 1.5; g.stroke();
    if (l.st !== '-') { g.fillStyle = SkTheme.c('--text'); g.fillRect(Math.round(X(l.hz)), 0, 1, h - foot); }
    g.fillStyle = SkTheme.c('--text-2');
    const say = (f) => `${f > 0 ? '+' : f < 0 ? '−' : ''}${Math.abs(f).toFixed(Math.abs(b - a) < 20 ? 1 : 0)}`;
    g.textAlign = 'left'; g.fillText(`${say(a)} Hz`, 2, h - 3); g.textAlign = 'center'; g.fillText(say((a + b) / 2), w / 2, h - 3); g.textAlign = 'right'; g.fillText(say(b), w - 2, h - 3);
  }
  function whoseCall() {
    const lab = 48, h = 96 + lab - 15, [g, w] = canvas(el.querySelector('.np-key'), h), l = last, cw = w / 18, H = h - lab;
    if (!l || beacons.length < 18) return;
    const best = l.keys.reduce((m, v, i) => (beacons[i].call !== l.call && v > l.keys[m < 0 ? i : m] - (m < 0 ? 1 : 0) ? i : m), -1);
    const yes = Math.round(H * (1 - d.key));
    g.textBaseline = 'middle';
    l.keys.forEach((v, i) => {
      const own = beacons[i].call === l.call, y = Math.max(0, Math.min(1, v)) * (H - 4);
      g.fillStyle = own ? SkTheme.c('--ncdxf') : SkTheme.a('--text', i === best ? 0.5 : 0.24);
      g.fillRect(Math.round(i * cw) + 1, H - y, Math.max(2, cw - 2), Math.max(1, y));
      g.save();
      g.translate((i + 0.5) * cw, H + 4); g.rotate(-Math.PI / 2);
      g.textAlign = 'right'; g.fillStyle = SkTheme.c(own ? '--text' : '--text-2'); g.font = SkTheme.font(cw < 13 ? 10 : 12, own);
      g.fillText(beacons[i].call, 0, 0.5);
      g.restore();
    });
    g.fillStyle = SkTheme.a('--text', 0.28); g.fillRect(0, yes, w, 1);
    g.textAlign = 'right'; g.textBaseline = 'alphabetic';
    g.lineWidth = 3; g.strokeStyle = SkTheme.a('--well', 0.85); g.strokeText(`heard ${d.key}`, w - 3, yes - 4);
    g.fillStyle = SkTheme.c('--text-2'); g.fillText(`heard ${d.key}`, w - 3, yes - 4);
  }
  function fields() {
    const l = last, F = [], n1 = (v, k = 1) => (v == null ? '–' : `${v < 0 ? '−' : ''}${Math.abs(v).toFixed(k)}`), add = (k, nm, v, sub, tip) => F.push(`<div style="--k:var(${k})" title="${escH(tip)}"><span>${escH(nm)}</span><b>${escH(v)}</b><small>${escH(sub)}</small></div>`);
    if (l) {
      const there = l.st !== '-', b = beacons.find((x) => x.call === l.call), fs = typeof status !== 'undefined' && status && Number.isFinite(status.fs_dbm) ? status.fs_dbm : null;
      add('--ncdxf', 'score', n1(l.score), `heard from ${l.wide ? d.wide : d.heard}`, 'how much better the slot follows this beacon\'s dots and dashes than the noise does, over every frequency and delay looked at');
      add('--ncdxf', 'likeness', n1(l.match, 2), `the next call ${n1(l.rival, 2)}`, 'the keying against the call, 1 = exactly; every other beacon\'s call is tried as well');
      add('--s2', 'off frequency', there ? `${n1(l.hz)} Hz` : '–', there ? `${n1(l.ppm, 2)} ppm` : 'nothing found', 'the transmitter\'s own error and this receiver\'s together');
      add('--s2', 'came after', there ? `${Math.round(l.t_ms)} ms` : '–', there ? (l.long ? 'the long way round' : b && b.km != null ? `the way: ${Math.round(b.km * 1.04 / 299.792)} ms` : 'of the slot\'s start') : '', 'from the second the slot begins: the transmitter\'s own start, the way and this receiver');
      if (l.a != null && l.b != null) add('--s5', 'antennas', there ? `${db(l.a).replace(' dB', '')} · ${db(l.b)}` : '–', 'IN1 · IN2 alone', 'each antenna by itself; the verdict is made on both together');
      add('--s7', 'noise', fs == null ? `${n1(l.noise, 0)} dBFS` : `${n1(l.noise + fs, 0)} dBm`, 'in 1 Hz', 'the noise density round the frequency in this slot');
      add('--s7', 'looked for', `±${l.look.pm_hz < 10 ? n1(l.look.pm_hz) : Math.round(l.look.pm_hz)} Hz`, `±${Math.round(l.look.pm_ms)} ms${l.wide ? ', widely' : ''}`, l.wide ? 'the transmitter\'s own error is not known yet, or it was not heard for long: looked for over the whole range' : 'the transmitter stands where it stood: looked for only there, so a weaker one counts');
    }
    el.querySelector('.tp-fields').innerHTML = F.join('');
  }
  function table() {
    const bands = (d && d.bands ? d.bands : []).map((b) => b.band), box = el.querySelector('.np-tab');
    if (!beacons.length || !bands.length) { box.innerHTML = ''; return; }
    const list = beacons.map((b, i) => ({ ...b, i })).sort((a, b) => (a.km ?? a.i) - (b.km ?? b.i));
    box.innerHTML = `<table><thead><tr><th>beacon</th><th class="n">${list[0].km == null ? '' : 'km'}</th>${bands.map((b) => `<th><button type="button" data-b="${escH(b)}" class="${dial && b === dial.key ? 'on' : ''}" aria-pressed="${!!dial && b === dial.key}" title="show ${escH(b)}">${escH(b)}</button></th>`).join('')}</tr></thead><tbody>` +
      list.map((b) => `<tr><td title="${escH(b.place)}"><b>${escH(b.call)}</b></td><td class="n">${b.km == null ? escH(b.cont) : `${fmt(b.km)} ${arrow(b.az)}`}</td>${bands.map((k) => {
        const s = b.on[k], is = s && s.snr != null, w = is && s.w ? WATTS[s.w.length - 1] : '';
        const tip = !s ? `${b.call} on ${k}: not measured yet` : is ? `${b.call} on ${k}, heard ${ago(s.heard)}: ${Ncdxf.powers(s.w) || db(s.snr)}${s.st === 'h' ? '' : ' — not in its last turn'}` : `${b.call} on ${k}: not heard in the last hour`;
        return `<td data-at="${b.i}:${escH(k)}" class="${is ? (s.st === 'h' ? 'h' : 'was') : ''}" title="${escH(tip)}"${is ? ` style="--v:${Math.round(100 * Ncdxf.level(s.snr))}%"` : ''}>${is ? `<b>${db(s.snr).replace(' dB', '')}</b> <small>${w}</small>` : s ? '·' : ''}</td>`;
      }).join('')}</tr>`).join('') + '</tbody></table>';
    turnUi();
  }
  let lit = '';
  function turnUi() {                                // whose turn it is on each band: its cell framed
    const slot = slotOf(now());
    lit = String(slot);
    for (const td of el.querySelectorAll('.np-tab td[data-at]')) {
      const [i, k] = td.dataset.at.split(':');
      td.classList.toggle('now', Ncdxf.index(slot, k) === Number(i));
    }
  }
  function state() {
    if (!el) return;
    const s = el.querySelector('.fp-state'), b = d && dial && d.bands ? d.bands.find((x) => x.band === dial.key) : null;
    s.textContent = err || (dial && dial.off ? 'not measured' : b && b.measured ? `${b.heard} of ${b.measured} heard in the last hour` : '');
    s.title = s.textContent;
    s.classList.toggle('bad', !!err);
  }
  function draw() {
    if (!el || !open) return;
    const none = !dial || dial.off, box = el.querySelector('.tp-empty');
    box.hidden = !none;
    el.querySelector('.tp-in').hidden = none;
    state();
    if (none) {
      box.textContent = dial ? 'The beacons are not measured now — the waterfall shows their frequency. Settings → Decoders → NCDXF beacons.'
        : 'no band received here holds a beacon frequency: 14100, 18110, 21150, 24930, 28200 kHz';
      return;
    }
    live(); before_(); powers(); byHz(); whoseCall(); fields(); table();
  }
  function tick() {
    if (!el || !open || document.hidden || (typeof tab !== 'undefined' && tab !== 'waterfall')) return;
    live();
    if (lit !== String(slotOf(now()))) turnUi();
  }

  // ---- on the waterfall (waterfall.js calls these) --------------------------------
  // a slot's start: a faint line
  function row(g, w, t, prev) {
    if (!open || !dial || !t || !prev || Math.floor(t / 10) === Math.floor(prev / 10)) return;
    g.fillStyle = SkTheme.a('--ncdxf', 0.5);
    for (let x = 0; x < w; x += 6) g.fillRect(x, 0, 3, 1);
  }
  // each turn by its call beside the frequency, what was heard with its dB
  function stamp(g, rowTimes, xOf, w) {
    if (!open || !dial || rowTimes.length < 20) return;
    g.save();
    g.font = SkTheme.font(12, true); g.textAlign = 'left'; g.textBaseline = 'middle';
    for (const l of turns) {
      if (stamped.has(l.utc)) continue;
      const at = l.utc + 5, y = rowTimes.findIndex((t) => t && t <= at);
      if (y < 0 || rowTimes[y] < at - 3) continue;
      stamped.add(l.utc);
      const x = xOf(dial.hz + 140);                  // beside the passband
      if (x < 0 || x > w - 10) continue;
      const text = l.st === 'h' ? `${l.call} ${db(l.snr)}` : l.call;
      g.lineWidth = 3; g.strokeStyle = SkTheme.a('--well', 0.85); g.strokeText(text, x, y);
      g.fillStyle = SkTheme.c(l.st === 'h' ? '--ncdxf' : '--text-3');
      g.fillText(text, x, y);
    }
    g.restore();
  }
  function restamp() { stamped = new Set(); }

  // ---- open / close ---------------------------------------------------------------
  function setOpen(v, want) {
    if (!!v === open && !want) return;
    const was = open, w0 = wf();
    if (v && !was) before = !!w0 && w0.state().on;
    if (!v && w0 && !before && hearing()) w0.timeListen(dial.hz, false);   // what its speaker began ends with it
    if (v && !was) {                                 // one digital palette at a time
      for (const P of [typeof Ft8Pal !== 'undefined' ? Ft8Pal : null, typeof Js8Pal !== 'undefined' ? Js8Pal : null, typeof WsprPal !== 'undefined' ? WsprPal : null,
        typeof JttyPal !== 'undefined' ? JttyPal : null, typeof OhfPal !== 'undefined' ? OhfPal : null, typeof TimePal !== 'undefined' ? TimePal : null]) if (P && P.isOpen()) P.close();
    }
    open = !!v;
    if (open && !el) build();
    if (el) el.hidden = !open;
    const w = wf();
    clearInterval(pollT); clearInterval(tickT);
    if (open) {
      place();
      const ds = dials(), x = want || (dial && ds.find((y) => y.key === dial.key)) || ds.find((y) => y.key === mem.key) || ds[0] || null;
      if (!was && w) w.ft8Opened();
      if (x) setDial(x); else { dial = null; dialsUi(); draw(); }
      pollT = setInterval(() => { if (typeof tab === 'undefined' || tab === 'waterfall') { follow(); dialsUi(); poll(); } }, 1000);
      tickT = setInterval(tick, still.matches ? 1000 : 200);
    } else if (w) w.ft8Closed();
    if (w) w.ft8Ui();
    if (!open && was && w) w.paletteChanged(false);   // the passband as it was chosen
    soundUi();
  }
  function openAt(hz) {
    const x = dials().find((y) => Math.abs(hz - y.hz) <= SIDE);
    if (!x) return false;
    setOpen(true, x);
    return true;
  }
  // the bar's button: the frequency of the band in view, else the one last shown
  function toggleOn(rx) {
    if (open) { setOpen(false); return; }
    const ds = dials();
    setOpen(true, ds.find((x) => x.rx === rx) || ds.find((x) => x.key === mem.key) || ds[0] || null);
  }

  return {
    title: 'NCDXF', away: 'NCDXF beacons',
    isOpen: () => open,
    available: () => dials().length > 0,
    dial: () => (dial ? { ...dial, name: (whose(slotOf(now()), dial.key) || {}).call || 'NCDXF' } : null),
    sound, soundUi,
    close: () => setOpen(false),
    openAt, toggleOn, row, stamp, restamp,
  };
})();
