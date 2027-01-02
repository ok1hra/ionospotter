// jtty-palette.js — the JTTY palette over the waterfall: what the skimmer
// decodes on a JTTY dial (ionospotter-jttyd — WSJT-X 3.3's own receiver, every
// message 200–2800 Hz above the dial), shown with
// WIFILT's receive log (web/jtty/jtty-rxlog.js, unchanged): a line a message
// — UTC, SNR, audio Hz, text — growing in place while its frames arrive.
//
// Opening it puts the dial's window in the waterfall's left half and the
// palette in its right half (as JS8 and WSPR), and stands each sender
// upright on its trace; closing it brings the view back. A band where JTTY
// is not decoded now opens all the same: its window, "not decoded" said.
// Opened by JTTY in the waterfall's bar or a click on a JTTY spot.
//
// Where the messages come from (the pill in its head, kept per browser):
// HERE (the default since 2026-12-08, Dan: "JTTY dekódování v prohlížeči pro
// waterfall i fastrx") — WIFILT's port of the same WSJT-X receiver in a Web
// Worker (web/jtty/jtty-rx.js, jtty-modem.js) on the sound heard: the
// waterfall tunes its audio to the dial in USB 2.7 kHz while it decodes
// (Wf.jttyListen) and hands over every packet, Fast RX makes USB audio of
// its IQ (rx.js) — any dial, decoded by the station or not; STATION — what
// the station's own ionospotter-jttyd decodes on that dial (/api/jtty).
'use strict';

const JttyPal = (() => {
  const KEY = 'skjtty';
  const MIN_W = 380, MIN_H = 200;
  // its size when it opens (Dan, 2026-12-06: half the waterfall was too much):
  // a few messages — bigger only by the hand
  const FIT_W = 460, FIT_H = 240;
  let setW = 0, setH = 0;                               // the size place() gave it
  const mem = (() => { try { return JSON.parse(localStorage.getItem(KEY) || '{}') || {}; } catch (e) { return {}; } })();
  const save = () => { try { localStorage.setItem(KEY, JSON.stringify(mem)); } catch (e) { /* private */ } };
  const wf = () => (typeof Wf !== 'undefined' ? Wf : null);
  const escH = (s) => String(s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

  let el = null, open = false, dial = null, since = 0, pollT = 0, busy = false, err = '';
  let store = null, view = null, stamped = new Set();
  // HERE: the receiver in this browser and the audio's clock (8 kHz samples)
  let jrx = null, here = { wall0: 0, pushed: 0, ts: null };
  const src = () => (mem.src === 'station' ? 'station' : 'here');

  function decoded() {
    const j = typeof status !== 'undefined' && status && status.jtty;
    return j && j.on && j.decoder && Array.isArray(j.dials) ? j.dials : [];
  }
  function dials() {
    const d = decoded(), w = wf();
    return [...d, ...(w && w.idleDials ? w.idleDials('jtty', d) : [])];
  }

  // ---- where it stands -------------------------------------------------------------
  function clampBox() {
    const vw = innerWidth, vh = innerHeight;
    mem.w = Math.max(MIN_W, Math.min(vw - 8, Math.round(mem.w || 480)));
    mem.h = Math.max(MIN_H, Math.min(vh - 8, Math.round(mem.h || 340)));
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
  // the top right corner of the waterfall, small (a size pulled by the hand stays)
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
    el.className = 'ft8-pal jtty-pal';
    el.hidden = true;
    el.innerHTML = `
      <div class="fp-head">
        <span class="fp-title">JTTY</span>
        <select class="fp-dial" title="the dial: HERE tunes the sound to it, STATION shows what the station decodes on it"></select>
        <button type="button" class="rp-pill jt-src" title="HERE: this browser decodes the sound heard (any dial); STATION: what the station's own decoder copies on this dial — a click switches"></button>
        <span class="fp-state"></span>
        <button type="button" class="fp-close" title="close (the waterfall's view comes back)" aria-label="close">${SkTheme.icon('close')}</button>
      </div>
      <div class="fp-cols jt-cols"><span>UTC</span><span>dB</span><span>Hz</span><span>message</span></div>
      <div class="fp-list jtty-rx" aria-live="polite"></div>`;
    document.querySelector('#tab-waterfall').appendChild(el);
    mountDrag(el.querySelector('.fp-head'));
    el.querySelector('.fp-close').addEventListener('click', () => setOpen(false));
    el.querySelector('.jt-src').addEventListener('click', () => {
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
      if (Math.abs(el.offsetWidth - setW) > 2 || Math.abs(el.offsetHeight - setH) > 2) mem.hand = true;   // pulled by the hand
      mem.w = el.offsetWidth; mem.h = el.offsetHeight;
      setW = mem.w; setH = mem.h;
      save();
    }).observe(el);
    addEventListener('resize', () => { if (open) place(); });
  }
  function freshLog() {
    if (typeof JttyRxLog === 'undefined') { store = null; view = null; return; }
    const lst = el.querySelector('.fp-list');
    lst.innerHTML = '';
    store = JttyRxLog.createStore();
    view = JttyRxLog.createView({ el: lst, placeholder: 'nothing decoded yet — a frame takes 1.9 s, a message grows frame by frame',
      // a word: a call in the message marked, again to clear it
      onToken: (w) => { el.querySelectorAll('.jtty-tok').forEach((t) => t.classList.toggle('hl', t.textContent === w && !t.classList.contains('hl'))); } });
  }

  // ---- the dial -------------------------------------------------------------------
  function dialText(d) {
    return `${d.band} JTTY ${typeof fmtKhz === 'function' ? fmtKhz(d.dial_hz / 1000, 1) : (d.dial_hz / 1000).toFixed(1)}${d.own ? ' · tuned here' : d.off ? (src() === 'here' ? ' · not by the station' : ' · not decoded') : ''}`;
  }
  function dialsUi() {
    const sel = el.querySelector('.fp-dial'), ds = dials().slice();
    if (dial && !ds.find((x) => x.dial_hz === dial.dial_hz)) ds.unshift(dial);   // Fast RX's own frequency
    const html = ds.map((d) => `<option value="${d.dial_hz}">${escH(dialText(d))}</option>`).join('');
    if (sel.dataset.html !== html) { sel.dataset.html = html; sel.innerHTML = html; }
    if (dial) sel.value = String(dial.dial_hz);
  }
  function setDial(d) {
    dial = d;
    since = 0; stamped = new Set(); err = '';
    mem.dial = d.dial_hz; save();
    dialsUi();
    freshLog();
    hereStop();
    const w = wf();
    if (w) w.ft8Focus(d, true);
    toRight();
    if (src() === 'here') hereStart(d);
    else if (w && w.jttyListen) w.jttyListen(0);
    render();
    srcUi();
    poll();
  }
  function srcUi() {
    if (!el) return;
    const b = el.querySelector('.jt-src');
    b.textContent = src() === 'here' ? 'HERE' : 'STATION';
    b.classList.toggle('on', src() === 'here');
  }

  // ---- HERE: the sound heard, decoded in this browser -----------------------------
  function hereStart(d) {
    if (typeof JttyRx === 'undefined') { err = 'the JTTY receiver module is missing'; return; }
    here = { wall0: Date.now(), pushed: 0, ts: null };
    try {
      jrx = JttyRx.create({
        modemUrl: 'jtty/jtty-modem.js',
        codecUrl: new URL('jtty/jtty-codec.js', location.href).href,   // the worker resolves from its own folder
        config: { searchLowHz: 200, searchHighHz: 2800 },   // the station's (ionospotter-jttyd's NFA … NFB)
        onUpdates: hereUpdates,
        onError: (m) => { err = `JTTY: ${String(m).split('\n')[0]}`; state(); },
      });
    } catch (e) {
      jrx = null;
      err = 'no Web Worker here: JTTY cannot be decoded in this browser';
      return;
    }
    const w = wf();
    if (w && w.jttyListen) w.jttyListen(d.dial_hz);     // the sound: the dial, USB
  }
  function hereStop() {
    if (jrx) { jrx.stop(); jrx = null; }
  }
  // the sound's 8 kHz samples (the waterfall's packets, Fast RX's feed); ts:
  // the packet's sample count — a jump is a gap the receiver's clock keeps
  function samples(f32, ts) {
    if (!jrx || !open) return;
    if (ts !== undefined) {
      if (here.ts !== null) {
        const gap = (ts - here.ts) >>> 0;
        if (gap > 0 && gap < 8000 * 60) { jrx.gap(gap); here.pushed += gap; }
      }
      here.ts = (ts + f32.length) >>> 0;
    }
    jrx.push(f32);
    here.pushed += f32.length;
  }
  // the sender, as the station's decoder reads it (skim_jtty_sender in
  // src/headless/jtty.c — the two change together, gate jtty-browser):
  // "CALL: …", "… DE CALL", "CQ … CALL", "CALL CQ", "CALL1 CALL2 …" (from CALL2);
  // whole: complete — a growing message's last word is no call yet
  const NO_CALL = /^(\d{1,3}(M|CM|MM|W|KW)|\d[N\d]{1,2}|[A-R]{2}\d{2}([A-X]{2})?)$/;   // a band, a power, a report, a locator
  const isCall = (w) => /^(?=.*\d)(?=.*[A-Z])[A-Z0-9]{1,4}(\/?[A-Z0-9]{1,6})*$/.test(w) && w.length >= 3 && w.length <= 12 && !NO_CALL.test(w);
  function senderOf(text, whole) {
    const t = String(text || '').toUpperCase().split(/\s+/).filter(Boolean), n = t.length;
    const closed = whole || /\s$/.test(text || '') ? n : Math.max(0, n - 1);
    if (n && t[0].endsWith(':') && isCall(t[0].slice(0, -1))) return whole || closed >= 2 ? t[0].slice(0, -1) : '';
    for (let i = 0; i + 1 < closed; i++) if (t[i] === 'DE' && isCall(t[i + 1])) return t[i + 1];
    for (let i = 0; i < n; i++) {
      if (t[i] !== 'CQ') continue;
      for (let k = i + 1; k < closed && k <= i + 3; k++) if (isCall(t[k])) return t[k];
      if (i > 0 && isCall(t[i - 1])) return t[i - 1];
    }
    if (closed < 2 || !isCall(t[0])) return '';
    let k = 1;
    while (k < closed && t[k] === t[0]) k++;
    const other = k < closed && isCall(t[k]);
    if (!whole && (!other || k + 1 >= n || (closed < n && /^DE?$/.test(t[n - 1])) || t[closed - 1] === 'DE')) return '';
    return other ? t[k] : k >= 2 ? t[0] : '';
  }
  function hereUpdates(updates) {
    if (!store || !open) return;
    const ups = updates.map((u) => ({ ...u, call: senderOf(u.text, u.complete),
      firstSeenMs: here.wall0 + (Number(u.startT) || 0) * 1000 }));   // startT: s of this stream
    for (const m of store.apply(ups)) view.upsert(m);
    markCalls();
    state();
    const w = wf();
    if (w && ups.length) w.ft8Stamp();
  }
  const hearing = () => open && src() === 'here' && !!jrx && !!dial;

  // ---- the messages ---------------------------------------------------------------
  async function poll() {
    if (!open || !dial || dial.off || busy || src() === 'here') return;
    busy = true;
    try {
      const r = await fetch(`api/jtty?dial=${dial.dial_hz}&since=${since}`, { cache: 'no-store' });
      const d = await r.json();
      if (!r.ok || d.off) throw new Error(d.off ? 'JTTY is off' : (d.error || `HTTP ${r.status}`));
      err = '';
      const ups = [];
      for (const m of d.messages || []) {
        if (m.dial !== dial.dial_hz) continue;
        since = Math.max(since, m.updated);
        // the receive log's update: WSJT-X's fields, the time it began
        ups.push({ id: m.id, audioHz: m.audioHz, snr: m.snr, text: m.text, complete: m.complete, status: m.status,
                   firstSeenMs: m.startT, latestT: m.latestT, call: m.call });
      }
      if (store && ups.length) {
        for (const m of store.apply(ups)) { m.firstSeenMs = m.startT || m.firstSeenMs; view.upsert(m); }
        markCalls();
      }
      state();
      const w = wf();
      if (w && ups.length) w.ft8Stamp();
    } catch (e) {
      err = e.message || String(e);
      state();
    } finally {
      busy = false;
    }
  }
  function render() {
    if (!el) return;
    const lst = el.querySelector('.fp-list');
    if (!dial) { lst.innerHTML = '<p class="fp-empty">no JTTY dial on the bands received</p>'; state(); return; }
    if (dial.off && src() !== 'here') {
      lst.innerHTML = `<p class="fp-empty">${escH(dial.band)} JTTY is not decoded now — the waterfall shows its window. ` +
        'Settings → Bands & modes → Modes and schedules ticks it (or its schedule or the band rotation has it off now).</p>';
      state();
      return;
    }
    if (!store) lst.innerHTML = '<p class="fp-empty">the JTTY receive log module is missing</p>';
    state();
  }
  function state() {
    if (!el) return;
    const s = el.querySelector('.fp-state');
    const all = store ? store.all() : [];
    const calls = new Set(all.map((m) => m.call).filter(Boolean));
    const st = wf() && wf().state ? wf().state() : null;
    const away = src() === 'here' && dial && st && st.f && Math.abs(st.f - dial.dial_hz) > 5;
    s.textContent = err ? err
      : src() === 'here' ? (away ? 'the sound is tuned elsewhere — pick the dial again' : `decoded here · ${all.length} messages · ${calls.size} stations`)
      : dial && dial.off ? 'not decoded by the station — HERE decodes it' : dial ? `${all.length} messages · ${calls.size} stations in 15 min` : '';
    s.classList.toggle('bad', !!err);
  }

  // ---- on the waterfall -----------------------------------------------------------
  function row() { /* JTTY has no cycles: no period lines */ }
  // each message with a sender, once: its call upright on its trace where it began
  function stamp(g, rowTimes, xOf, w) {
    if (!open || !dial || !store || !rowTimes.length) return;
    g.save();
    g.font = SkTheme.font(12, true); g.textAlign = 'center'; g.textBaseline = 'middle';
    for (const m of store.all()) {
      if (!m.call || stamped.has(m.id)) continue;
      const at = (m.firstSeenMs + 1000) / 1000;
      let y = -1;
      for (let i = 0; i < rowTimes.length; i++) {
        if (!rowTimes[i]) continue;
        if (rowTimes[i] <= at) { y = i; break; }
      }
      if (y < 0 || rowTimes[y] < at - 2) continue;
      stamped.add(m.id);
      const fx = xOf(dial.dial_hz + m.audioHz + 47);
      if (fx < -10 || fx > w + 10) continue;
      g.save();
      g.translate(Math.round(fx) + 0.5, y);
      g.rotate(-Math.PI / 2);
      g.lineWidth = 3; g.strokeStyle = SkTheme.a('--well', 0.85); g.strokeText(m.call, 0, 0);
      g.fillStyle = SkTheme.c('--jtty');
      g.fillText(m.call, 0, 0);
      g.restore();
    }
    g.restore();
  }
  function restamp() { stamped = new Set(); }

  // the call the spotter named (spotcalls.js: its JTTY spots) in another
  // colour — WIFILT's .jtty-tok words, a class added; a message is a line of
  // its own already, so a CQ starts one
  function markCalls() {
    if (!el || typeof SkCalls === 'undefined') return;
    for (const t of el.querySelectorAll('.jtty-tok')) {
      const on = SkCalls.has(t.textContent, 'JTTY');
      if (t.classList.contains('sk-call') !== on) t.classList.toggle('sk-call', on);
    }
  }
  if (typeof SkCalls !== 'undefined') SkCalls.onChange(() => { if (open) markCalls(); });

  // ---- open / close ---------------------------------------------------------------
  function setOpen(v, want) {
    if (!!v === open && !want) return;
    const was = open;
    if (typeof SkCalls !== 'undefined' && !!v !== was) SkCalls.want(!!v);
    for (const P of [typeof Ft8Pal !== 'undefined' ? Ft8Pal : null, typeof Js8Pal !== 'undefined' ? Js8Pal : null,
      typeof WsprPal !== 'undefined' ? WsprPal : null, typeof TimePal !== 'undefined' ? TimePal : null, typeof NcdxfPal !== 'undefined' ? NcdxfPal : null]) { if (v && !was && P && P.isOpen()) P.close(); }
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
      if (w && w.jttyListen) w.jttyListen(0);           // the sound as it was chosen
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

  return {
    isOpen: () => open,
    available: () => decoded().length > 0,
    dial: () => dial,
    close: () => setOpen(false),
    openAt, openHere, toggleOn, row, stamp, restamp,
    samples, hearing, senderOf,
  };
})();
