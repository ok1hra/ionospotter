// ohf-palette.js — the OHF palette over the waterfall: what open-hf-2800
// (NT7S's open HF data modem: single-carrier bursts, LDPC + HARQ, 2.8 kHz
// wide or 500 Hz narrow slots) carries on a dial — a line a burst or a
// frame: UTC, SNR, audio Hz, the sender, what it was and how big.
//
// What was sent (a chat line, a file's name) only for the manager (Dan,
// 2026-12-11: the DX cluster shows a message's size only, what is kept on
// disk is the manager's) — everyone else sees the kind and the size.
//
// Where it comes from (the pill in its head, kept per browser):
// HERE (the default) — WIFILT's JavaScript port of the same receiver
// (web/ohf/, unchanged; upstream pin 5ae4fb7 as the station's
// ionospotter-ohfd) in a Web Worker on the sound heard: the waterfall tunes
// its audio 200 Hz under the dial in USB 3 kHz (dial + 100…3100 Hz: a wide
// burst is 2.8 kHz around 1500) while it decodes and hands over every
// packet; Fast RX makes the same audio of its IQ (rx.js) — any dial,
// decoded by the station or not. STATION — what the station's own
// ionospotter-ohfd decodes on that dial (/api/ohf).
'use strict';

const OhfPal = (() => {
  const KEY = 'skohf';
  const MIN_W = 420, MIN_H = 200, FIT_W = 520, FIT_H = 260;
  const OFF = 200;                                      // the audio's 0 Hz = dial − OFF
  let setW = 0, setH = 0;
  const mem = (() => { try { return JSON.parse(localStorage.getItem(KEY) || '{}') || {}; } catch (e) { return {}; } })();
  const save = () => { try { localStorage.setItem(KEY, JSON.stringify(mem)); } catch (e) { /* private */ } };
  const wf = () => (typeof Wf !== 'undefined' ? Wf : null);
  const escH = (s) => String(s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const manager = () => !!document.getElementById('tab-settings');   // the page cut for the others
  const src = () => (mem.src === 'station' ? 'station' : 'here');

  let el = null, open = false, dial = null, since = 0, pollT = 0, busy = false, err = '';
  let lines = [], stamped = new Set(), seq = 0;
  let orx = null, drx = null, here = { wall0: 0, pushed: 0, ts: null, stats: null };

  function decoded() {
    const j = typeof status !== 'undefined' && status && status.ohf;
    return j && j.on && j.decoder && Array.isArray(j.dials) ? j.dials : [];
  }
  function dials() {
    const d = decoded(), w = wf();
    return [...d, ...(w && w.idleDials ? w.idleDials('ohf', d) : [])];
  }

  // ---- where it stands -------------------------------------------------------------
  function clampBox() {
    const vw = innerWidth, vh = innerHeight;
    mem.w = Math.max(MIN_W, Math.min(vw - 8, Math.round(mem.w || FIT_W)));
    mem.h = Math.max(MIN_H, Math.min(vh - 8, Math.round(mem.h || FIT_H)));
    if (typeof mem.x !== 'number' || typeof mem.y !== 'number') { mem.x = vw - mem.w - 16; mem.y = 80; }
    mem.x = Math.max(0, Math.min(vw - mem.w, mem.x));
    mem.y = Math.max(0, Math.min(vh - mem.h, mem.y));
  }
  function place() {
    clampBox();
    el.style.left = `${mem.x}px`; el.style.top = `${mem.y}px`;
    el.style.width = `${mem.w}px`; el.style.height = `${mem.h}px`;
    setW = el.offsetWidth; setH = el.offsetHeight;
  }
  function toRight() {
    const w = wf(), r = w && w.rightHalf ? w.rightHalf() : null;
    if (!r || !el) return;
    const pw = mem.hand ? mem.w : Math.min(FIT_W, Math.max(MIN_W, r.w));
    const ph = mem.hand ? mem.h : Math.min(FIT_H, Math.max(MIN_H, r.h));
    Object.assign(mem, { x: r.x + Math.max(MIN_W, r.w) - pw, y: r.y, w: pw, h: ph });
    place();
    save();
  }
  function mountDrag(head) {
    let d = null;
    head.addEventListener('pointerdown', (e) => {
      if (e.target.closest('button, select')) return;
      d = { dx: e.clientX - el.offsetLeft, dy: e.clientY - el.offsetTop };
      try { head.setPointerCapture(e.pointerId); } catch (err2) { /* not a live pointer */ }
      e.preventDefault();
    });
    head.addEventListener('pointermove', (e) => {
      if (!d) return;
      mem.x = e.clientX - d.dx; mem.y = e.clientY - d.dy;
      clampBox();
      el.style.left = `${mem.x}px`; el.style.top = `${mem.y}px`;
    });
    const end = () => { if (d) { d = null; save(); } };
    head.addEventListener('pointerup', end);
    head.addEventListener('pointercancel', end);
  }

  // ---- build ----------------------------------------------------------------------
  function build() {
    el = document.createElement('div');
    el.className = 'ft8-pal ohf-pal';
    el.hidden = true;
    el.innerHTML = `
      <div class="fp-head">
        <span class="fp-title">OHF</span>
        <select class="fp-dial" title="the dial: HERE tunes the sound to it, STATION shows what the station decodes on it"></select>
        <button type="button" class="rp-pill oh-src" title="HERE: this browser decodes the sound heard (any dial); STATION: what the station's own decoder copies on this dial — a click switches"></button>
        <span class="fp-state"></span>
        <button type="button" class="fp-close" title="close (the waterfall's view comes back)" aria-label="close">${SkTheme.icon('close')}</button>
      </div>
      <div class="fp-cols oh-cols"><span>UTC</span><span>dB</span><span>Hz</span><span>from</span><span>what</span></div>
      <div class="fp-list ohf-rx" aria-live="polite"></div>`;
    document.querySelector('#tab-waterfall').appendChild(el);
    mountDrag(el.querySelector('.fp-head'));
    el.querySelector('.fp-close').addEventListener('click', () => setOpen(false));
    el.querySelector('.oh-src').addEventListener('click', () => {
      mem.src = src() === 'here' ? 'station' : 'here';
      save();
      if (dial) setDial(dial);
      srcUi();
    });
    el.querySelector('.fp-dial').addEventListener('change', (e) => {
      const d = dials().find((x) => String(x.dial_hz) === e.target.value);
      if (d) setDial(d);
    });
    new ResizeObserver(() => {
      if (!open) return;
      if (Math.abs(el.offsetWidth - setW) > 2 || Math.abs(el.offsetHeight - setH) > 2) mem.hand = true;
      mem.w = el.offsetWidth; mem.h = el.offsetHeight;
      setW = mem.w; setH = mem.h;
      save();
    }).observe(el);
    addEventListener('resize', () => { if (open) place(); });
  }

  // ---- the dial -------------------------------------------------------------------
  function dialText(d) {
    const f = typeof fmtKhz === 'function' ? fmtKhz(d.dial_hz / 1000, 1) : (d.dial_hz / 1000).toFixed(1);
    return `${d.band} OHF ${f}${d.narrow ? ' narrow' : ''}${d.own ? ' · tuned here' : d.off ? (src() === 'here' ? ' · not by the station' : ' · not decoded') : ''}`;
  }
  function dialsUi() {
    const sel = el.querySelector('.fp-dial'), ds = dials().slice();
    if (dial && !ds.find((x) => x.dial_hz === dial.dial_hz)) ds.unshift(dial);
    const html = ds.map((d) => `<option value="${d.dial_hz}">${escH(dialText(d))}</option>`).join('');
    if (sel.dataset.html !== html) { sel.dataset.html = html; sel.innerHTML = html; }
    if (dial) sel.value = String(dial.dial_hz);
  }
  function setDial(d) {
    dial = d;
    since = 0; stamped = new Set(); err = ''; lines = [];
    mem.dial = d.dial_hz; save();
    dialsUi();
    hereStop();
    const w = wf();
    if (w) w.ft8Focus(d, true);
    toRight();
    if (src() === 'here') hereStart(d);
    else if (w && w.ohfListen) w.ohfListen(0);
    render();
    srcUi();
    poll();
  }
  function srcUi() {
    if (!el) return;
    const b = el.querySelector('.oh-src');
    b.textContent = src() === 'here' ? 'HERE' : 'STATION';
    b.classList.toggle('on', src() === 'here');
  }

  // ---- what a line says -----------------------------------------------------------
  // an OHFD frame's kind: its brief's first word (BEACON, BALLOON, SPOT, …), as ohf.c's
  const briefWhat = (brief) => (/^[A-Z]+/.exec(brief || '') || ['RAW'])[0];
  const deepWhat = (tier, kind, grid, pwr) =>
    `${tier} ${kind || ''}${grid ? ` ${grid}` : ''}${Number.isFinite(pwr) ? ` · ${pwr} dBm` : ''}`;
  const size = (n) => (n >= 10485760 ? `${(n / 1048576).toFixed(1)} MB` : n >= 10000 ? `${(n / 1024).toFixed(1)} kB` : `${n} B`);   // as the spots (ohf.c fmt_size)
  // a Compact Narrow Short-SACK: a 500 Hz burst of 12 bytes that only acknowledges
  // what another station sent — no call in it, nothing to put together
  const SACK_WHAT = 'Short-SACK · an acknowledgement, no call';
  const STREAMS = ['RAW', 'CHAT', 'FILE', 'BBS', 'IMAGE', 'WINLINK', 'VOICE', 'TELEMETRY', 'IP', 'DTN', 'QSO', 'APRS', 'KISS'];
  // a line: {id, t (ms), hz (RF), snr, call, what (plain), text (the manager's), cls}
  function add(ln) {
    ln.id = ln.id || `h${++seq}`;
    const i = lines.findIndex((x) => x.id === ln.id);
    if (i >= 0) lines[i] = ln; else lines.push(ln);
    if (lines.length > 400) lines.splice(0, lines.length - 400);
  }
  // the station's item (/api/ohf)
  function fromItem(it) {
    let what = '', text = '', cls = '';
    if (it.kind === 'burst') {
      if (!it.hdr) { what = 'a burst, its header not read'; cls = 'oh-weak'; }
      else if (it.gear === 'SS') { what = SACK_WHAT; cls = 'oh-weak'; }   // open-hf-2800 0.6.1: no call, no frame
      else if (it.beacon) { what = `beacon${it.beacon.grid ? ` ${it.beacon.grid}` : ''}${it.beacon.pwr ? ` · ${it.beacon.pwr} dBm` : ''}`; cls = 'oh-cq'; }
      else { what = `${it.gear} ${size(it.bytes)}${it.pay ? '' : ' · payload not decoded'}`; cls = it.pay ? '' : 'oh-weak'; }
    } else if (it.kind === 'file') {
      what = `FILE ${size(it.size)}${it.complete ? '' : ' (part)'}${it.complete && !it.sha_ok ? ' · SHA-256 wrong' : ''}`;
      if (it.name) text = it.name;
      cls = 'oh-file';
    } else if (it.kind === 'deep') {           // an OHFD frame (Deep-SNR, v0.6.0): what it is, the brief for the manager
      what = deepWhat(it.tier, it.what, it.grid, it.pwr);
      if (it.brief) text = it.brief;
      cls = 'oh-cq oh-deep';
    } else {
      what = `${it.ft}${it.st ? ` ${it.st}` : ''} ${size(it.bytes)}${it.dst ? ` → ${it.dst}` : ''}${it.dup ? ' · again' : ''}`;
      if (it.text) text = it.text;
    }
    // /api/ohf's hz is the audio's (above the dial); a line's is the RF
    add({ id: `s${it.id}`, t: it.t, hz: (it.dial || dial.dial_hz) + it.hz, snr: it.snr, call: it.call || it.src || '', what,
          text, cls, path: it.path || '' });
  }
  // HERE: a burst the browser decoded (ohf-modem.js's event)
  function fromBurst(e) {
    const t = here.wall0 + (Number(e.t) || here.pushed / 8000) * 1000;
    const hz = dial.dial_hz - OFF + (e.carrierHz || 0);
    const snr = Number.isFinite(e.snrDb) ? e.snrDb : 0;
    if (!e.headerOk) {
      add({ t, hz, snr, call: '', what: 'a burst, its header not read', cls: 'oh-weak' });
      return;
    }
    if (e.shortSack) {                       // an acknowledgement two other stations exchanged (0.6.1)
      add({ t, hz, snr, call: '', what: SACK_WHAT, cls: 'oh-weak' });
      return;
    }
    const h = e.header, call = String(h.callsign || '').replace(/-\d+$/, '');
    if (h.isBeacon) {
      const b = h.beacon || {};
      add({ t, hz, snr, call, what: `beacon${b.grid ? ` ${b.grid}` : ''}${b.pwrDbm ? ` · ${b.pwrDbm} dBm` : ''}`, cls: 'oh-cq' });
      return;
    }
    const gear = String(h.gearId);
    if (!e.payloadOk || !e.payload) {
      add({ t, hz, snr, call, what: `${gear} ${size(h.payloadLen || 0)} · payload not decoded${e.nextRvNeeded ? ' (HARQ waits)' : ''}`, cls: 'oh-weak' });
      return;
    }
    // the payload: an L2 frame (a DGRAM's text, DATA chunks) — kind and size for all, the text for the manager
    let what = `${gear} ${size(e.payload.length)}`, text = '', cls = '';
    if (typeof OhfL2 !== 'undefined') {
      try {
        const fr = OhfL2.unpackFrame(e.payload);
        const ft = OhfL2.FT_NAME[fr.ftype] || `type ${fr.ftype}`;
        const parts = fr.ftype === OhfL2.FT.DATA_BURST ? (fr.subframes || [])
          : fr.payload ? [{ streamId: fr.streamId, flags: fr.flags, payload: fr.payload }] : [];
        const sid = parts.length ? parts[0].streamId : fr.streamId;
        const st = parts.length ? STREAMS[sid] || `stream ${sid}` : '';
        const dst = fr.dst ? OhfL2.formatAddress(fr.dst) : '';
        const n = parts.reduce((a2, x) => a2 + x.payload.length, 0);
        what = `${ft}${st ? ` ${st}` : ''} ${size(parts.length ? n : e.payload.length)}${dst ? ` → ${dst}` : ''}`;
        // a file's chunks stay a size here: the station puts the file together
        if (manager() && st !== 'FILE' && st !== 'IMAGE') {
          const td = new TextDecoder('utf-8', { fatal: false });
          for (const x of parts) {
            let body = x.payload;
            const comp = x.flags & OhfL2.FLAG.COMP_MASK;
            if (comp) { try { body = OhfL2.decompressPayload(body, comp); } catch (e2) { body = null; } }
            if (body && body.length) text += td.decode(body).replace(/[\u0000-\u0008\u000b-\u001f]/g, '·');
          }
          if (text.length > 600) text = `${text.slice(0, 600)}…`;
        }
        if (/^(CQ|QST|ALL|BEACON)/.test(dst)) cls = 'oh-cq';
      } catch (e3) { what = `RAW ${size(e.payload.length)}`; }
    }
    add({ t, hz, snr, call, what, text, cls });
  }

  // HERE: an OHFD frame the browser decoded (ohf-deep.js through ohf-modem.js's "ohfd" event)
  function fromDeep(e) {
    add({ t: here.wall0 + (Number(e.t) || 0) * 1000, hz: dial.dial_hz - OFF + (e.hz || 0),
          snr: Number.isFinite(e.snrDb) ? e.snrDb : 0, call: String(e.call || '').replace(/-\d+$/, ''),
          what: deepWhat(e.tier, briefWhat(e.brief), e.grid, e.pwr), text: manager() ? e.brief || '' : '',
          cls: 'oh-cq oh-deep' });
  }
  // the Deep-SNR beacons where the band plans call them (the station's D dials), or a dial whose list says so
  const deepDial = (d) => d.deep != null ? !!d.deep
    : typeof OHF_DIALS !== 'undefined' && OHF_DIALS.some(([, hz, , , , dp]) => hz === d.dial_hz && dp);

  // ---- HERE: the sound heard, decoded in this browser -----------------------------
  function hereStart(d) {
    if (typeof OhfRx === 'undefined') { err = 'the OHF receiver module is missing'; return; }
    here = { wall0: Date.now(), pushed: 0, ts: null, stats: null };
    const narrow = [600, 1150, 1700, 2250].map((x) => x + OFF);
    const abs = (u) => new URL(u, location.href).href;   // the worker resolves from its own folder
    try {
      orx = OhfRx.create({
        modemUrl: 'ohf/ohf-modem.js',
        scripts: [abs('ohf/ohf-core.js'), abs('ohf/ohf-phy.js'), abs('ohf/ohf-demod.js')],
        // a narrow dial (30 m, the band plans' R1 narrow callers) has no wide bursts
        config: { fsAudio: 8000, wide: !d.narrow, narrowSlots: true, narrowSlotsHz: narrow, wideCarrierHz: 1500 + OFF },
        onEvents: (events, stats) => {
          if (stats) here.stats = stats;
          if (!open || !dial) return;
          for (const e of events) if (e.type === 'burst') fromBurst(e);
          if (events.length) { render(); const w = wf(); if (w) w.ft8Stamp(); }
          else state();
        },
        onError: (m) => { err = `OHF: ${String(m).split('\n')[0]}`; state(); },
      });
    } catch (e) {
      orx = null;
      err = 'no Web Worker here: OHF cannot be decoded in this browser';
      return;
    }
    // OHFD in a worker of its own: a scan of the last 130 s takes seconds and must not hold the bursts up
    if (deepDial(d)) {
      try {
        drx = OhfRx.create({
          modemUrl: 'ohf/ohf-modem.js',
          scripts: [abs('ohf/ohf-core.js'), abs('ohf/ohf-phy.js'), abs('ohf/ohf-demod.js'), abs('ohf/ohf-deep.js')],
          config: { fsAudio: 8000, bursts: false, deep: true, deepCenterHz: 2600 + OFF },
          onEvents: (events) => {
            if (!open || !dial) return;
            let n = 0;
            for (const e of events) if (e.type === 'ohfd') { fromDeep(e); n++; }
            if (n) { render(); const w = wf(); if (w) w.ft8Stamp(); }
          },
          onError: (m) => { err = `OHFD: ${String(m).split('\n')[0]}`; state(); },
        });
      } catch (e) { drx = null; }
    }
    const w = wf();
    if (w && w.ohfListen) w.ohfListen(d.dial_hz);
  }
  function hereStop() {
    if (orx) { orx.stop(); orx = null; }
    if (drx) { drx.stop(); drx = null; }
  }
  // the sound's 8 kHz samples (the waterfall's packets, Fast RX's feed)
  function samples(f32, ts) {
    if (!orx || !open) return;
    if (ts !== undefined) {
      if (here.ts !== null) {
        const gap = (ts - here.ts) >>> 0;
        if (gap > 0 && gap < 8000 * 60) { orx.gap(gap); if (drx) drx.gap(gap); here.pushed += gap; }
      }
      here.ts = (ts + f32.length) >>> 0;
    }
    if (drx) drx.push(f32);                   // ohf-rx.js copies what it batches
    orx.push(f32);
    here.pushed += f32.length;
  }
  const hearing = () => open && src() === 'here' && !!orx && !!dial;

  // ---- the station's ---------------------------------------------------------------
  async function poll() {
    if (!open || !dial || dial.off || busy || src() === 'here') return;
    busy = true;
    try {
      const r = await fetch(`api/ohf?dial=${dial.dial_hz}&since=${since}`, { cache: 'no-store' });
      const d = await r.json();
      if (!r.ok || d.off) throw new Error(d.off ? 'OHF is off' : (d.error || `HTTP ${r.status}`));
      err = '';
      let n = 0;
      for (const it of d.items || []) {
        if (Math.abs(it.dial - dial.dial_hz) > 1) continue;
        since = Math.max(since, it.t);
        fromItem(it);
        n++;
      }
      if (n) { render(); const w = wf(); if (w) w.ft8Stamp(); } else state();
    } catch (e) {
      err = e.message || String(e);
      state();
    } finally {
      busy = false;
    }
  }
  function utc(t) { const d = new Date(t); return d.toISOString().slice(11, 19); }
  function render() {
    if (!el) return;
    const lst = el.querySelector('.fp-list');
    if (!dial) { lst.innerHTML = '<p class="fp-empty">no OHF dial on the bands received</p>'; state(); return; }
    if (dial.off && src() !== 'here') {
      lst.innerHTML = `<p class="fp-empty">${escH(dial.band)} OHF is not decoded now — the waterfall shows its window. ` +
        'Settings → Bands & modes → Modes and schedules ticks it (or its schedule or the band rotation has it off now). HERE decodes it in this browser.</p>';
      state();
      return;
    }
    if (!lines.length) {
      lst.innerHTML = '<p class="fp-empty">nothing heard yet — OHF has no time slots: a burst (0.5–5 s) can come any moment</p>';
      state();
      return;
    }
    const atEnd = lst.scrollTop + lst.clientHeight >= lst.scrollHeight - 8;
    const sorted = lines.slice().sort((a, b) => a.t - b.t);
    lst.innerHTML = sorted.map((l) => {
      const call = l.call && typeof SkCalls !== 'undefined' && SkCalls.has(l.call, 'OHF') ? `<b class="sk-call">${escH(l.call)}</b>` : escH(l.call || '–');
      const file = l.path && manager() ? ` <a href="api/ohf/file?path=${encodeURIComponent(l.path)}" download title="the file as it was received — download (it is not opened here)">${SkTheme.icon('download')}</a>` : '';
      return `<div class="oh-line ${l.cls || ''}"><span>${utc(l.t)}</span><span>${Math.round(l.snr)}</span>` +
        `<span>${Math.round(l.hz - dial.dial_hz)}</span><span class="oh-call">${call}</span>` +
        `<span class="oh-what">${escH(l.what)}${l.text ? `<span class="oh-text">${escH(l.text)}</span>` : ''}${file}</span></div>`;
    }).join('');
    if (atEnd) lst.scrollTop = lst.scrollHeight;
    state();
  }
  function state() {
    if (!el) return;
    const s = el.querySelector('.fp-state');
    const calls = new Set(lines.map((l) => l.call).filter(Boolean));
    const st = wf() && wf().state ? wf().state() : null;
    const off = wf() && wf().ohfOff != null ? wf().ohfOff : OFF;   // Fast RX tunes the dial itself
    const away = src() === 'here' && dial && st && st.f && Math.abs(st.f - (dial.dial_hz - off)) > 5;
    const hs = here.stats;
    s.textContent = err ? err
      : src() === 'here' ? (away ? 'the sound is tuned elsewhere — pick the dial again'
        : `decoded here · ${hs ? `${hs.bursts} bursts, ${hs.headers} headers` : 'listening'} · ${calls.size} stations`)
      : dial && dial.off ? 'not decoded by the station — HERE decodes it' : dial ? `${lines.length} lines · ${calls.size} stations in 2 h` : '';
    s.classList.toggle('bad', !!err);
  }

  // ---- on the waterfall -----------------------------------------------------------
  function row() { /* OHF has no cycles: no period lines */ }
  // each line with a sender, once: its call upright on its trace when it came
  function stamp(g, rowTimes, xOf, w) {
    if (!open || !dial || !rowTimes.length) return;
    g.save();
    g.font = SkTheme.font(12, true); g.textAlign = 'center'; g.textBaseline = 'middle';
    for (const l of lines) {
      if (!l.call || stamped.has(l.id)) continue;
      const at = l.t / 1000;
      let y = -1;
      for (let i = 0; i < rowTimes.length; i++) {
        if (!rowTimes[i]) continue;
        if (rowTimes[i] <= at) { y = i; break; }
      }
      if (y < 0 || rowTimes[y] < at - 3) continue;
      stamped.add(l.id);
      const fx = xOf(l.hz);
      if (fx < -10 || fx > w + 10) continue;
      g.save();
      g.translate(Math.round(fx) + 0.5, y);
      g.rotate(-Math.PI / 2);
      g.lineWidth = 3; g.strokeStyle = SkTheme.a('--well', 0.85); g.strokeText(l.call, 0, 0);
      g.fillStyle = SkTheme.c('--ohf');
      g.fillText(l.call, 0, 0);
      g.restore();
    }
    g.restore();
  }
  function restamp() { stamped = new Set(); }
  if (typeof SkCalls !== 'undefined') SkCalls.onChange(() => { if (open) render(); });

  // ---- open / close ---------------------------------------------------------------
  function setOpen(v, want) {
    if (!!v === open && !want) return;
    const was = open;
    if (typeof SkCalls !== 'undefined' && !!v !== was) SkCalls.want(!!v);
    for (const P of [typeof Ft8Pal !== 'undefined' ? Ft8Pal : null, typeof Js8Pal !== 'undefined' ? Js8Pal : null,
      typeof WsprPal !== 'undefined' ? WsprPal : null, typeof JttyPal !== 'undefined' ? JttyPal : null,
      typeof TimePal !== 'undefined' ? TimePal : null, typeof NcdxfPal !== 'undefined' ? NcdxfPal : null]) {
      if (v && !was && P && P.isOpen()) P.close();
    }
    open = !!v;
    if (open && !el) build();
    el.hidden = !open;
    const w = wf();
    if (open) {
      place();
      const ds = dials();
      const d = want || (dial && ds.find((x) => x.dial_hz === dial.dial_hz)) ||
                ds.find((x) => x.dial_hz === mem.dial) || ds[0] || null;
      if (!was && w) w.ft8Opened();
      if (d) setDial(d); else { dial = null; dialsUi(); render(); }
      clearInterval(pollT);
      pollT = setInterval(() => { if (el && !el.hidden) { dialsUi(); poll(); } }, 2000);
    } else {
      clearInterval(pollT);
      hereStop();
      if (w && w.ohfListen) w.ohfListen(0);
      if (w) w.ft8Closed();
    }
    if (w) w.ft8Ui();
  }
  // Fast RX: HERE on its own frequency (a dial of the list when it is one)
  function openHere(hz, band) {
    const d = dials().find((x) => x.dial_hz === hz) ||
      { dial_hz: hz, band: band || '', lo_hz: hz + 200, hi_hz: hz + 2800, rx: -1, own: true };
    if (src() !== 'here') { mem.src = 'here'; save(); }
    setOpen(true, d);
    return true;
  }
  function openAt(hz) {
    const d = dials().find((x) => hz >= x.lo_hz - 50 && hz <= x.hi_hz + 50);
    if (!d) return false;
    setOpen(true, d);
    return true;
  }
  function toggleOn(rx) {
    if (open) { setOpen(false); return; }
    const ds = dials();
    setOpen(true, ds.find((x) => x.rx === rx && !x.off) || ds.find((x) => x.rx === rx) || ds[0] || null);
  }
  // the last lines, for the listening palette of another tab
  function tail(n) {
    return lines.slice(-(n || 3)).map((l) => `${utc(l.t).slice(0, 5)} ${l.call || '–'} ${l.what}`);
  }

  return {
    isOpen: () => open,
    available: () => decoded().length > 0,
    dial: () => dial,
    close: () => setOpen(false),
    openAt, openHere, toggleOn, row, stamp, restamp, tail,
    samples, hearing, OFF,
  };
})();
