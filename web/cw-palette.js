// cw-palette.js — the CW palette over the waterfall: the frequency heard
// decoded in the browser by two networks side by side, a column each, as
// the RTTY palette's decoders (Dan, 2026-12-24: "implementuj nový CW
// dekodér CWformer do webové paletky vedle DeepCW, vytvoř dva bloky jako
// je to v RTTY paletce"):
//
//  - D, e04's DeepCW network — the narrow model of deepcw.cc's pile-up
//    decoder (web-deep-cw-decoder), the same weights as IonoSpotter's CW
//    v4 — in plain JavaScript (web/cw/deepcw-net.js, in a Web Worker:
//    web/cw/deepcw-worker.js). Dan, 2026-12-02: "a CW decoder palette in
//    the waterfall, ideally the original DeepCW for the web". e04's front
//    end: an 80 ms Hann window every 15 ms, 12.5 Hz bins; the tone's bin
//    and its two neighbours are the network's input. Every second the last
//    8 s go through the network; what lies 2 s or more before the window's
//    end is written for good (its context both sides), the rest shows grey
//    until the next window decides it.
//  - F, Harris Butler's CWformer (field v5, github.com/parsimo2010/CWformer,
//    MIT): a streaming Conformer that reads the whole 8 kHz audio itself
//    and writes each character about 0.2 s after it was sent — upstream's
//    own receiver through ONNX Runtime Web (web/cw/cwformer-worker.js,
//    web/cwformer/VENDOR.md). Its first load is about 50 MB, so it is on by
//    default on the LAN and for the manager; a visitor from outside turns it
//    on in ⚙ (Dan, 2026-12-24).
//
// A row is one transmission, the same in both columns: it begins where the
// key went down after 2.5 s or more up (the tone bin, against the window's
// own level), or at a tuning; each decoder's characters go into the row of
// the moment they were sent — DeepCW's by its frames, CWformer's by the
// block that gave them less its delay — so a transmission stands at one
// height in both columns although DeepCW writes it seconds later.
//
// The audio is the waterfall's (8 kHz, the tuned frequency at its CW pitch:
// the list in its bar, 500 Hz by default — Dan, 2026-12-27: a palette opened
// from a spot heard it at 600; Fast RX hands 600). The tone is the loudest
// keyed bin within 100 Hz of the pitch; AUTOTUNE (once after each tuning, or
// the pill) moves the frequency heard so it sits on the pitch.
//
// Opened by CW in the waterfall's bar or a click on a CW spot (⚙: "opens
// on a CW spot"). Its settings and where it stands are this browser's
// (localStorage skcw). One audio palette at a time: it and the RTTY
// palette close each other (waterfall.js).
//
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';
/* global DeepCwNet, fmtKhz */

const CwPal = (() => {
  const RATE = 8000, BIN_HZ = 12.5, HOP = 120, HOP_S = HOP / RATE;
  const NB = 65;                                     // the strip: the pitch ± 400 Hz (a low one: from 12.5 Hz up)
  // the pitch the tuned frequency is heard at, and the strip's bins with it (setTone)
  let TONE = 600, TONE_BIN = TONE / BIN_HZ, LO_BIN = TONE_BIN - 32, HI_BIN = LO_BIN + NB - 1;
  const WIN_S = 8, MARGIN_S = 2;                     // the window; its last 2 s stay tentative
  const RING = Math.ceil(WIN_S / HOP_S) + 64;        // frames kept
  const SEARCH_HZ = 100;
  const ROW_GAP_S = 2.5;                             // key up this long: the next key down is a new transmission
  const SLACK = Math.round(0.3 * RATE);              // a character this close before a row's start is the row's
  // CWformer's character comes this long after its last element ends (the
  // end of the block that gave it; measured on synthetic CW, 18–35 WPM:
  // 0.17–0.29 s, gate cwformer-web)
  const F_DELAY = Math.round(0.2 * RATE);
  const F_BLOCK = 960;                               // its step: 120 ms
  const F_BEHIND = 25;                               // blocks waiting (3 s): it cannot keep up
  const DEC = {
    D: { name: 'DeepCW', tip: "e04's DeepCW (deepcw.cc) narrow network — CW v4's own weights — in this browser: the last 8 s read every second, so its text comes about 2 s late, the newest grey until it settles" },
    F: { name: 'CWformer', tip: "Harris Butler's CWformer field v5 (github.com/parsimo2010/CWformer) in this browser through ONNX Runtime Web: it reads the whole audio as it comes and writes a character about 0.2 s after it was sent; its first load is about 50 MB, later ones come from the browser's cache" },
  };
  const KEYS = ['D', 'F'];
  // the network reads the tone's bin ± 1 (37.5 Hz); the passband is what is
  // heard and where AUTOTUNE looks (± SEARCH_HZ): 250 Hz holds both (Dan,
  // 2026-12-05: "why 500 Hz?" — 500 let the neighbours into the sound).
  // cwformer null: on for the LAN and the manager (status.json viewer), off from
  // outside — and off while the page does not know yet who it is
  const DEF = { bandwidth: 250, autotune: true, sound: true, open_on_spot: true, deepcw: true, cwformer: null };
  const KEY = 'skcw', MIN_W = 360, MIN_H = 240, DEF_W = 440, DEF_H = 300, DEF_W2 = 600, DEF_H2 = 340, MAX_TEXT = 8000;
  const mem = (() => { try { return JSON.parse(localStorage.getItem(KEY) || '{}') || {}; } catch (e) { return {}; } })();
  const save = () => { try { localStorage.setItem(KEY, JSON.stringify(mem)); } catch (e) { /* private */ } };
  const viewer = () => (typeof status !== 'undefined' && status && status.viewer) || '';
  const cfg = () => {
    const c = { ...DEF, ...(mem.prefs || {}) };
    if (c.cwformer == null) c.cwformer = viewer() === 'lan' || viewer() === 'manager';
    return c;
  };
  // the decoders in use, in column order (one always stays)
  const uses = () => {
    const c = cfg(), u = [];
    if (c.deepcw) u.push('D');
    if (c.cwformer) u.push('F');
    return u.length ? u : ['D'];
  };
  const wf = () => (typeof Wf !== 'undefined' ? Wf : null);
  const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

  let el = null, open = false, stateT = 0, runT = 0;
  let worker = null, wReady = false, wError = '', busy = false, reqId = 0, lastMs = 0;
  let fr = null, frLo = -1;                          // DeepCwNet.frames: the strip's bins (from frLo)
  const ring = new Float32Array(RING * NB);
  let fN = 0;                                        // frames seen since the last reset
  let clk = 0;                                       // samples heard since the palette opened (the rows' clock)
  let fBase = 0;                                     // clk at the last reset: frame f begins at fBase + f·HOP
  let mute = 0;                                      // samples to drop (the audio before a retune)
  let committed = 0;                                 // the first frame not yet written
  let lastCharF = -1e9;                              // the frame of the last character written
  let toneBin = TONE_BIN, steady = 0, autoDone = false, snrNow = -Infinity;
  let flash = null, flashT = 0;
  let gen = 0, pending = null;                       // gen: a reset makes a window in flight stale
  // the rows: where transmissions began (the clock, ascending), and those holding text
  let starts = [0], rows = [], scanF = 0, upRun = 1e9, writes = 0;
  // CWformer: its worker, the stream's generation, the block being filled
  let fw = null, fReady = false, fError = '', fGen = 0, fQ = 0, fDrain = false, fLoad = null;
  let fBuf = new Float32Array(F_BLOCK), fFill = 0, fRtf = 0, fBehind = [];
  // the strip's picture
  let cv = null, g = null, rowAcc = null, rowN = 0, span = 30;

  // ---- the audio, from the waterfall ------------------------------------------------
  function samples(f32) {
    if (!open || !fr) return;
    let x = f32;
    if (mute > 0) {
      if (x.length <= mute) { mute -= x.length; return; }
      x = x.subarray(mute);
      mute = 0;
    }
    for (const m of fr.push(x)) {
      ring.set(m, (fN % RING) * NB);
      fN++;
      strip(m);
    }
    feedF(x);
    clk += x.length;
  }
  // the host's pitch now (waterfall.js pitch(); none said: 600), whole bins:
  // the strip and the tone's search move with it
  function setTone() {
    const w = wf(), hz = (w && w.cwPitch && w.cwPitch()) || 600;
    TONE_BIN = Math.round(hz / BIN_HZ);
    TONE = TONE_BIN * BIN_HZ;
    LO_BIN = Math.max(1, TONE_BIN - 32);
    HI_BIN = LO_BIN + NB - 1;
    if (LO_BIN === frLo) return;
    fr = DeepCwNet.frames(LO_BIN, HI_BIN);
    frLo = LO_BIN;
    if (g) { g.fillStyle = SkTheme.c('--well'); g.fillRect(0, 0, cv.width, cv.height); }   // another scale: the picture begins anew
    rowAcc = null; rowN = 0;
  }
  // the passband never wider than twice the pitch: under 0 Hz it would fold
  // back over the stations
  const passband = () => Math.min(cfg().bandwidth, 2 * TONE);
  function reset(gapMs) {
    setTone();
    gen++;
    fN = 0; committed = 0; lastCharF = -1e9;
    if (fr) fr.reset();
    mute = Math.round((gapMs || 0) / 1000 * RATE);
    fBase = clk + mute;
    scanF = 0; upRun = 1e9;
    toneBin = TONE_BIN; steady = 0;
    tentative('');
    restartF();
  }

  // The strip's bins inside the audio's passband (indices into a frame). The
  // noise is read there only: outside it the filter leaves nothing, and a
  // median over the whole strip was that nothing once the passband (250 Hz)
  // was under half of it — the noise then stood 40 dB over "the floor", the
  // strip without a station was all white and every tone read 40 dB of SNR
  // (Dan, 2026-12-05).
  function passBins() {
    const bw = passband();
    const p0 = Math.max(LO_BIN, Math.ceil((TONE - bw / 2) / BIN_HZ)), p1 = Math.min(HI_BIN, Math.floor((TONE + bw / 2) / BIN_HZ));
    return [p0 - LO_BIN, Math.max(p0, p1) - LO_BIN];
  }
  function passMedian(m, frames) {                   // of `frames` frames of NB bins in m
    const [p0, p1] = passBins(), w = p1 - p0 + 1, v = new Float32Array(frames * w);
    for (let k = 0; k < frames; k++) v.set(m.subarray(k * NB + p0, k * NB + p1 + 1), k * w);
    v.sort();
    return Math.max(v[Math.floor(v.length / 2)], 1e-9);
  }

  // ---- the tone: the loudest keyed bin near the pitch ------------------------------------
  // per bin its keyed level (the 90th percentile over the last 3 s), against
  // the passband's median (the noise): the best within SEARCH_HZ and the passband
  function findTone() {
    const n = Math.min(fN, Math.round(3 / HOP_S));
    if (n < 40) return { bin: toneBin, snr: -Infinity };
    const half = Math.min(SEARCH_HZ, passband() / 2 - 25) / BIN_HZ;
    const b0 = Math.max(LO_BIN, Math.round(TONE_BIN - half)), b1 = Math.min(HI_BIN, Math.round(TONE_BIN + half));
    const all = new Float32Array(n * NB), col = new Float32Array(n);
    for (let k = 0; k < n; k++) all.set(ring.subarray(((fN - n + k) % RING) * NB, ((fN - n + k) % RING) * NB + NB), k * NB);
    const noise = passMedian(all, n);
    let best = toneBin, bestL = -1, curL = -1;
    for (let b = b0; b <= b1; b++) {
      for (let k = 0; k < n; k++) col[k] = all[k * NB + b - LO_BIN];
      col.sort();
      const l = col[Math.floor(0.9 * (n - 1))];
      if (l > bestL) { bestL = l; best = b; }
      if (b === toneBin) curL = l;
    }
    // stay unless the new one is clearly louder (3 dB)
    if (best !== toneBin && curL > 0 && bestL < curL * 1.41) best = toneBin;
    return { bin: best, snr: 20 * Math.log10(Math.max(best === toneBin && curL > 0 ? curL : bestL, 1e-9) / noise) };
  }

  // ---- the decoding loop ---------------------------------------------------------------
  function schedule() {
    clearTimeout(runT);
    if (!open) return;
    // a second, or twice what the last window took (a slow machine decodes less often)
    runT = setTimeout(tick, Math.max(1000, 2 * lastMs));
  }
  function tick() {
    if (!open) return;
    if (uses().join() !== usedNow) decoders();       // status.json came: now it knows who looks
    if (fN < Math.round(2 / HOP_S)) { schedule(); state(); return; }
    const t = findTone();
    snrNow = t.snr;
    if (t.bin !== toneBin) { toneBin = t.bin; steady = 0; } else steady++;
    autotuneTick();
    const T = Math.min(fN, Math.round(WIN_S / HOP_S), RING);
    const f0 = fN - T, tile = new Float32Array(T * 3);
    for (let k = 0; k < T; k++) {
      const o = ((f0 + k) % RING) * NB + toneBin - LO_BIN;
      tile[k * 3] = ring[o - 1]; tile[k * 3 + 1] = ring[o]; tile[k * 3 + 2] = ring[o + 1];
    }
    // key down / key up: between the tone bin's 20th and 95th percentile (the
    // pauses between characters and words are measured against it, and so
    // are the transmissions the rows hold)
    const mid = Float32Array.from({ length: T }, (_, k) => tile[k * 3 + 1]).sort();
    const thr = Math.sqrt(Math.max(mid[Math.floor(0.2 * (T - 1))], 1e-9) * Math.max(mid[Math.floor(0.95 * (T - 1))], 1e-9));
    detect(toneBin, thr);
    if (!uses().includes('D') || busy || !wReady) { schedule(); state(); return; }
    DeepCwNet.normalize(tile);
    busy = true;
    const id = ++reqId;
    pending = { id, f0, T, gen, bin: toneBin, thr };
    worker.postMessage({ id, tile, T }, [tile.buffer]);
    state();
  }
  function result(d) {
    if (d.ready) { wReady = true; state(); return; }
    if (d.error && d.id == null) { wError = d.error; state(); return; }
    busy = false;
    const p = pending;
    pending = null;
    if (d.error) { wError = d.error; state(); schedule(); return; }
    lastMs = d.ms || 0;
    if (!p || p.id !== d.id || !open || p.gen !== gen || !uses().includes('D')) { schedule(); return; }   // reset since: stale
    // absolute input frames: a CTC frame t is input frame 2t
    const chars = d.chars.map((c) => ({ ...c, a: p.f0 + 2 * c.start, b: p.f0 + 2 * c.end + 1 }));
    let cut = p.f0 + p.T - Math.round(MARGIN_S / HOP_S);
    // never through a character: the cut moves to the end of one it crosses
    for (const c of chars) if (c.a < cut && c.b > cut) cut = c.b;
    const fresh = [], tail = [];
    for (const c of chars) {
      const mid = (c.a + c.b) / 2;
      if (mid < committed) continue;                   // written by an earlier window
      (mid < cut ? fresh : tail).push(c);
    }
    if (cut > committed) committed = cut;
    for (const c of fresh) write(c, p);
    tentative(tail.map((c) => c.ch).join(''), tail.length ? frameT(tail[0].b) : 0);
    schedule();
  }

  // ---- CWformer: blocks of 120 ms to its worker, its characters back ---------------------
  function startF() {
    if (fw || fError) return;
    fReady = false; fQ = 0; fDrain = false; fFill = 0; fLoad = { got: 0, total: 0 };
    try {
      fw = new Worker('cw/cwformer-worker.js', { type: 'module' });
      fw.onmessage = (ev) => resultF(ev.data || {});
      fw.onerror = (e) => { failF(e.message || 'it cannot run in this browser'); };
    } catch (e) {
      failF('no module worker in this browser');
    }
  }
  function stopF() {
    if (fw) fw.terminate();
    fw = null; fReady = false; fQ = 0; fFill = 0; fLoad = null; fDrain = false;
  }
  function failF(why) {
    fError = why;
    stopF();
    state();
  }
  // a new stream: the old one's last characters first (the worker flushes it)
  function restartF() {
    fFill = 0;
    fGen++;
    if (fw && fReady) fw.postMessage({ type: 'start', gen: fGen, t: clk });
  }
  function feedF(x) {
    if (!fw || !fReady || fDrain) return;
    let k = 0;
    while (k < x.length) {
      const take = Math.min(x.length - k, F_BLOCK - fFill);
      fBuf.set(x.subarray(k, k + take), fFill);
      fFill += take; k += take;
      if (fFill === F_BLOCK) {
        fw.postMessage({ type: 'block', gen: fGen, t: clk + k, samples: fBuf }, [fBuf.buffer]);
        fBuf = new Float32Array(F_BLOCK);
        fFill = 0;
        if (++fQ > F_BEHIND) { behindF(); return; }
      }
    }
  }
  // it fell 3 s behind: what waits is dropped and it starts again; three
  // times in two minutes and it is too slow in this browser
  function behindF() {
    const now = Date.now();
    fBehind = fBehind.filter((t) => now - t < 120000);
    fBehind.push(now);
    if (fBehind.length >= 3) { failF(`too slow in this browser (${fRtf ? `${fRtf.toFixed(2)} s for a second of audio` : 'it fell behind'})`); return; }
    fDrain = true;
    restartF();
    say('CWformer fell behind: it starts again', true);
  }
  function resultF(d) {
    if (d.type === 'progress') { fLoad = { got: d.got, total: d.total }; state(); return; }
    if (d.type === 'ready') {
      fReady = true; fLoad = null;
      fw.postMessage({ type: 'start', gen: fGen, t: clk });
      state();
      return;
    }
    if (d.type === 'error') { failF(d.message || 'it failed'); return; }
    if (d.type !== 'text') return;
    if (d.of === 'block') {
      fQ = Math.max(0, fQ - 1);
      if (fDrain && fQ === 0) fDrain = false;
      if (!d.skipped) fRtf = fRtf ? 0.95 * fRtf + 0.05 * (d.ms / 120) : d.ms / 120;
    }
    if (!open || !el) return;
    for (const e of d.em || []) writeF(e.text, e.confidence, d.t - F_DELAY);
  }

  // ---- the rows: one transmission each, the same in every column --------------------------
  const frameT = (f) => fBase + f * HOP + 320;       // a frame's centre on the rows' clock
  // the key down after ROW_GAP_S or more up, on the tone bin: a transmission begins
  function detect(bin, thr) {
    const from = Math.max(scanF, fN - RING + 1, 0);
    for (let f = from; f < fN; f++) {
      if (ring[(f % RING) * NB + bin - LO_BIN] >= thr) {
        if (upRun * HOP_S >= ROW_GAP_S) addStart(fBase + f * HOP);
        upRun = 0;
      } else upRun++;
    }
    scanF = fN;
  }
  function addStart(t0, always) {
    if (!always && t0 <= starts[starts.length - 1] + ROW_GAP_S * RATE) return;
    if (t0 <= starts[starts.length - 1]) return;
    starts.push(t0);
    if (starts.length > 400) starts.splice(0, starts.length - 300);
    // a decoder already wrote from t0 on (CWformer is quicker than the key's
    // reading): those characters move into the new row
    const r = rows[rows.length - 1];
    if (r && r.t0 < t0) splitRow(r, t0);
  }
  function splitRow(r, t0) {
    let nr = null;
    for (const k of KEYS) {
      const cell = r.cells[k], move = [];
      for (let n = cell.lastChild; n; n = n.previousSibling) {
        if (n.nodeType === 1 && n._t != null && n._t < t0 - SLACK) break;
        move.unshift(n);
      }
      while (move.length && (move[0].nodeType !== 1 || move[0]._t == null)) move.shift();   // its leading blanks stay
      if (!move.length) continue;
      if (!nr) nr = rowAt(t0);
      nr.cells[k].append(...move);
    }
  }
  function segStart(t) {
    let i = starts.length - 1;
    while (i > 0 && starts[i] - SLACK > t) i--;
    return starts[i];
  }
  function rowAt(t) {
    const t0 = segStart(t);
    let i = rows.length - 1;
    while (i >= 0 && rows[i].t0 > t0) i--;
    if (i >= 0 && rows[i].t0 === t0) return rows[i];
    const r = { t0, el: document.createElement('div'), cells: {} };
    r.el.className = 'cw-row';
    const u = uses();
    for (const k of KEYS) {
      const c = document.createElement('span');
      c.className = `cw-c cw-${k}`;
      c.hidden = !u.includes(k);
      r.cells[k] = c;
      r.el.appendChild(c);
    }
    rows.splice(i + 1, 0, r);
    el.querySelector('.cw-rows').insertBefore(r.el, rows[i + 2] ? rows[i + 2].el : null);
    return r;
  }
  function showCols() {
    if (!el) return;
    const u = uses(), two = u.length > 1, rx = rxEl();
    rx.classList.toggle('cw-two', two);
    rx.style.setProperty('--cw-n', u.length);
    for (const r of rows) for (const k of KEYS) r.cells[k].hidden = !u.includes(k);
    const sub = el.querySelector('.cp-sub');
    sub.textContent = u.map((k) => DEC[k].name).join(' · ');
    sub.title = u.map((k) => `${DEC[k].name}: ${DEC[k].tip}`).join('\n');
    const h = el.querySelector('.cw-colh');
    h.hidden = !two;
    h.style.setProperty('--cw-n', u.length);
    colHead();
  }
  // the columns' heads: the letter, the name, how it is doing
  function colHead() {
    const h = el && el.querySelector('.cw-colh');
    if (!h || h.hidden) return;
    const st = (k) => {
      if (k === 'D') return wError ? 'error' : !wReady ? 'loading…' : lastMs ? `${(lastMs / 1000).toFixed(1)} s a window` : '';
      if (fError) return 'stopped';
      if (fLoad) return fLoad.total && fLoad.got < fLoad.total ? `loading ${Math.round(fLoad.got / 1e6)} of ${Math.round(fLoad.total / 1e6)} MB` : 'starting…';
      return fRtf ? `${fRtf.toFixed(2)} s a second` : '';
    };
    const html = uses().map((k) => {
      const why = k === 'D' ? wError : fError;
      const tip = `${DEC[k].name}: ${DEC[k].tip}` + (why ? ` — ${why}` : '') +
        (k === 'F' && fRtf ? ` — here it takes ${fRtf.toFixed(2)} s for a second of audio` : '') +
        (k === 'D' && lastMs ? ` — here an 8-s window takes ${(lastMs / 1000).toFixed(1)} s` : '');
      return `<span class="cw-h cw-${k}${why ? ' bad' : ''}" title="${esc(tip)}"><b>${k}</b> ${esc(DEC[k].name)}<small>${esc(st(k))}</small></span>`;
    }).join('');
    if (h.innerHTML !== html) h.innerHTML = html;
  }

  // ---- the text -------------------------------------------------------------------------
  function rxEl() { return el.querySelector('.cw-rx'); }
  // the longest run of key-up frames between two frames (the ring's, the
  // tone bin of the window that read them)
  function silence(a, b, p) {
    const from = Math.max(a, fN - RING + 1, 0);
    let run = 0, best = from > a ? Infinity : 0;
    for (let f = from; f < b; f++) {
      if (ring[(f % RING) * NB + p.bin - LO_BIN] < p.thr) { run++; if (run > best) best = run; } else run = 0;
    }
    return best * HOP_S;
  }
  const isTail = (n) => n.nodeType === 1 && n.classList.contains('cw-tail');
  // the word just ended (the spans before the last space or line break):
  // the call the spotter's extractor named in another colour (spotcalls.js),
  // and a CQ — not one of a CQ CQ run — opens a line of its own
  function wordBefore(body, end) {
    const spans = [];
    for (let n = end; n; n = n.previousSibling) {
      if (isTail(n)) continue;
      if (n.nodeType !== 1 || n.textContent === ' ' || n.textContent === '\n') break;
      spans.unshift(n);
    }
    return spans;
  }
  function wordEnd(body) {
    let boundary = body.lastChild;
    while (boundary && isTail(boundary)) boundary = boundary.previousSibling;
    const w = wordBefore(body, boundary && boundary.previousSibling);
    if (!w.length) return;
    const word = w.map((x) => x.textContent).join('');
    if (typeof SkCalls !== 'undefined' && SkCalls.has(word, 'CW')) w.forEach((x) => x.classList.add('sk-call'));
    if (/^(CQ)+$/.test(word)) {
      const before = w[0].previousSibling;               // a space, a line break, or nothing
      const prev = before && before.textContent === ' ' ? wordBefore(body, before.previousSibling) : [];
      const prevWord = prev.map((x) => x.textContent).join('');
      if (before && before.textContent !== '\n' && !/^(CQ)+$/.test(prevWord)) {
        before.textContent = '\n';                       // the space before it becomes the line break
      }
    }
  }
  // the spots came after the words: colour what the last rows hold
  function remark() {
    if (!el || typeof SkCalls === 'undefined') return;
    for (const r of rows.slice(-40)) {
      for (const k of KEYS) {
        let w = [];
        const flush = () => {
          const word = w.map((x) => x.textContent).join('');
          if (w.length && SkCalls.has(word, 'CW')) w.forEach((x) => x.classList.add('sk-call'));
          w = [];
        };
        for (let n = r.cells[k].firstChild; n; n = n.nextSibling) {
          if (isTail(n)) continue;
          if (n.nodeType !== 1 || n.textContent === ' ' || n.textContent === '\n') flush(); else w.push(n);
        }
        flush();
      }
    }
  }
  // the oldest rows go once the text is long
  function trim() {
    if (++writes % 200) return;
    let n = 0;
    for (const r of rows) n += r.el.textContent.length;
    while (n > MAX_TEXT && rows.length > 1) { const r = rows.shift(); n -= r.el.textContent.length; r.el.remove(); }
    if (n > MAX_TEXT && rows.length === 1) {
      for (const k of KEYS) {
        const c = rows[0].cells[k];
        while (c.textContent.length > MAX_TEXT / 2 && c.firstChild && !isTail(c.firstChild)) c.firstChild.remove();
      }
    }
  }
  const lastCh = (body) => {
    for (let n = body.lastChild; n; n = n.previousSibling) if (!isTail(n)) return n.textContent.slice(-1);
    return '';
  };
  // into a cell, before DeepCW's tentative end if that stands there
  function put(body, node) {
    const t = body.lastChild && isTail(body.lastChild) ? body.lastChild : null;
    if (t) body.insertBefore(node, t); else body.append(node);
  }
  function write(c, p) {
    const rx = rxEl(), t = frameT(c.b), body = rowAt(t).cells.D;
    const atEnd = rx.scrollHeight - rx.scrollTop - rx.clientHeight < 24;
    // the key up 2.5 s or longer since the last character and no new row for
    // it: the next transmission on a new line; 0.75 s (longer than a 5-WPM
    // letter gap) a space, if the network gave none — it has no right
    // context for the word space at a transmission's end
    const tail = lastCh(body);
    const quiet = tail && tail !== '\n' && c.ch !== ' ' ? silence(lastCharF, c.a, p) : 0;
    if (quiet > ROW_GAP_S) { put(body, document.createTextNode('\n')); wordEnd(body); }
    else if (quiet > 0.75 && tail !== ' ') { put(body, document.createTextNode(' ')); wordEnd(body); }
    const last = lastCh(body);
    if (c.ch === ' ' && (!last || last === ' ' || last === '\n')) return;
    lastCharF = c.b;
    const s = document.createElement('span');
    s.textContent = c.ch;
    s._t = t;
    if (c.p < 0.8) s.className = c.p < 0.5 ? 'lo' : 'mid';   // the network unsure: dimmer
    put(body, s);
    if (c.ch === ' ') wordEnd(body);
    trim();
    if (atEnd) rx.scrollTop = rx.scrollHeight;
  }
  // CWformer's character (a letter, a prosign as <AR>, or the word space it
  // heard itself — it gets no space from the key's silence); under 0.7 is
  // upstream's "low confidence"
  function writeF(ch, conf, t) {
    if (!uses().includes('F') || !ch) return;
    const rx = rxEl(), body = rowAt(t).cells.F;
    const atEnd = rx.scrollHeight - rx.scrollTop - rx.clientHeight < 24;
    const space = !ch.trim(), last = lastCh(body);
    if (space && (!last || last === ' ' || last === '\n')) return;
    const s = document.createElement('span');
    s.textContent = space ? ' ' : ch;
    s._t = t;
    if (!space && conf < 0.7) s.className = conf < 0.4 ? 'lo' : 'mid';
    body.append(s);
    if (space) wordEnd(body);
    trim();
    if (atEnd) rx.scrollTop = rx.scrollHeight;
  }
  // DeepCW's tentative end, grey, at the end of the row it belongs to
  function tentative(text, t) {
    if (!el) return;
    const s = el.querySelector('.cw-tail');
    if (s.textContent !== text) s.textContent = text;
    if (text) {
      const cell = rowAt(t || clk).cells.D;
      if (s.parentNode !== cell || s.nextSibling) cell.appendChild(s);
    }
  }
  function clearText() {
    const s = el.querySelector('.cw-tail');
    s.textContent = '';
    rxEl().appendChild(s);                             // parked after the rows until it has text again
    el.querySelector('.cw-rows').textContent = '';
    rows = [];
  }
  // the last n characters of a column, for the palette over another tab
  function textOf(k, n) {
    let out = '';
    for (let i = rows.length - 1; i >= 0 && out.length < n; i--) {
      let txt = '';
      for (let x = rows[i].cells[k].firstChild; x; x = x.nextSibling) if (!isTail(x)) txt += x.textContent;
      if (txt.trim()) out = txt + (out ? '\n' : '') + out;
    }
    return out.slice(-n);
  }

  // ---- tuning -----------------------------------------------------------------------------
  function retuneBy(dHz) {
    const w = wf(), st = w && w.state();
    if (!st || !st.f) return false;
    w.retune(Math.round(st.f + dHz));
    autoDone = true;
    reset(400);                                        // the audio of before is still on its way
    return true;
  }
  // the waterfall was tuned (a click, a spot, the wheel): what was heard is
  // another station — a new row in every column
  function tuned() {
    autoDone = false;
    if (!open) return;
    reset(300);
    addStart(fBase, true);
  }
  function autotuneTick() {
    if (autoDone || !cfg().autotune) return;
    const off = toneBin - TONE_BIN;
    if (steady >= 2 && snrNow >= 10) {
      autoDone = true;
      if (off) { retuneBy(off * BIN_HZ); say(`autotune ${off > 0 ? '+' : '−'}${Math.abs(off * BIN_HZ)} Hz`); }
    }
  }
  function runAutotune() {
    const off = toneBin - TONE_BIN;
    if (!(snrNow >= 6)) { say('no keyed signal near the tone', true); return; }
    if (!off) { say('on the tone'); return; }
    if (retuneBy(off * BIN_HZ)) say(`autotune ${off > 0 ? '+' : '−'}${Math.abs(off * BIN_HZ)} Hz`);
  }

  // ---- the strip: the audio's spectrum around the tone ----------------------------------
  // the waterfall's colours (waterfall.js LUT): dark → blue → cyan → yellow → red → white
  const LUT = (() => {
    const stops = [[0, [0, 0, 12]], [0.15, [0, 24, 90]], [0.35, [0, 80, 200]], [0.55, [0, 200, 200]],
                   [0.72, [210, 225, 0]], [0.86, [255, 120, 0]], [1, [255, 255, 255]]];
    const lut = new Uint8ClampedArray(256 * 3);
    for (let i = 0; i < 256; i++) {
      const t = i / 255;
      let k = 0;
      while (k < stops.length - 2 && t > stops[k + 1][0]) k++;
      const [t0, c0] = stops[k], [t1, c1] = stops[k + 1], f = (t - t0) / (t1 - t0);
      for (let j = 0; j < 3; j++) lut[i * 3 + j] = c0[j] + (c1[j] - c0[j]) * f;
    }
    return lut;
  })();
  function strip(m) {
    if (!g) return;
    if (!rowAcc) rowAcc = new Float32Array(NB);
    for (let b = 0; b < NB; b++) rowAcc[b] = Math.max(rowAcc[b], m[b]);
    if (++rowN < 4) return;                            // a row each 60 ms
    rowN = 0;
    const W = cv.width, H = cv.height;
    g.drawImage(cv, 0, 0, W, H - 1, 0, 1, W, H - 1);   // the picture down by a row
    const row = g.createImageData(W, 1);
    let mx = 1e-9;
    const floor = passMedian(rowAcc, 1);
    for (let b = 0; b < NB; b++) mx = Math.max(mx, rowAcc[b]);
    // dB over the passband's median, 30 dB full scale — or the row's peak, so a
    // loud station's window leakage stays dim beside its line
    span = Math.max(30, span * 0.98, 20 * Math.log10(mx / floor));
    for (let x = 0; x < W; x++) {
      const b = Math.min(NB - 1, Math.floor((x / W) * NB));
      const db = 20 * Math.log10(Math.max(rowAcc[b], 1e-9) / floor);
      const v = Math.max(0, Math.min(1, (db + 6) / (span + 6)));
      const i = Math.round(v * 255) * 3;
      row.data[x * 4] = LUT[i]; row.data[x * 4 + 1] = LUT[i + 1]; row.data[x * 4 + 2] = LUT[i + 2];
      row.data[x * 4 + 3] = 255;
    }
    g.putImageData(row, 0, 0);
    rowAcc.fill(0);
    overlay();
  }
  function binX(b) { return ((b - LO_BIN + 0.5) / NB) * el.querySelector('.cw-strip').clientWidth; }
  function overlay() {
    const o = el.querySelector('.cw-ov'), box = el.querySelector('.cw-strip');
    const W = box.clientWidth, H = box.clientHeight;
    if (o.width !== W || o.height !== H) { o.width = W; o.height = H; }
    const og = o.getContext('2d');
    og.clearRect(0, 0, W, H);
    // outside the passband: shaded
    const bw = passband(), lo = binX((TONE - bw / 2) / BIN_HZ - 0.5), hi = binX((TONE + bw / 2) / BIN_HZ - 0.5);
    og.fillStyle = SkTheme.a('--well', 0.6);
    og.fillRect(0, 0, Math.max(0, lo), H); og.fillRect(hi, 0, Math.max(0, W - hi), H);
    // the tone (yellow) and the bin decoded (green)
    const xt = Math.round(binX(TONE_BIN)) + 0.5, xd = Math.round(binX(toneBin)) + 0.5;
    og.setLineDash([3, 3]); og.strokeStyle = SkTheme.c('--phase'); og.beginPath(); og.moveTo(xt, 0); og.lineTo(xt, H); og.stroke();
    og.setLineDash([]); og.strokeStyle = SkTheme.c('--ok'); og.lineWidth = 2;
    og.beginPath(); og.moveTo(xd, 0); og.lineTo(xd, 6); og.moveTo(xd, H - 6); og.lineTo(xd, H); og.stroke();
    og.lineWidth = 1;
  }

  // ---- the head ---------------------------------------------------------------------------
  function say(text, bad) {
    flash = { text, bad: !!bad };
    clearTimeout(flashT);
    flashT = setTimeout(() => { flash = null; state(); }, 3000);
    state();
  }
  function state() {
    if (!el) return;
    const w = wf(), st = w ? w.state() : null, s = el.querySelector('.cp-state');
    const u = uses(), one = u.length === 1 ? u[0] : '';
    let text, bad = false;
    if (flash) ({ text, bad } = flash);
    else if (one === 'D' && wError) { text = `DeepCW: ${wError}`; bad = true; }
    else if (one === 'D' && !wReady) text = 'loading DeepCW…';
    else if (one === 'F' && fError) { text = `CWformer: ${fError}`; bad = true; }
    else if (one === 'F' && fLoad) {
      text = fLoad.total && fLoad.got < fLoad.total ? `loading CWformer… ${Math.round(fLoad.got / 1e6)} of ${Math.round(fLoad.total / 1e6)} MB` : 'starting CWformer…';
    } else if (!st || !st.live) { text = 'no waterfall'; bad = true; }
    else if (!st.f) text = 'click in the waterfall to tune';
    else if (!st.on) { text = `${fmtKhz(st.f / 1000, 2)} kHz — the speaker is off`; bad = true; }
    else {
      const f = st.f + (toneBin - TONE_BIN) * BIN_HZ;
      text = `${st.band} · ${fmtKhz(f / 1000, 2)} kHz` + (Number.isFinite(snrNow) && snrNow > 0 ? ` · ${Math.round(snrNow)} dB` : '') +
        (cfg().sound ? '' : ' · silent');
    }
    if (s.textContent !== text) s.textContent = text;
    s.classList.toggle('bad', bad);
    const a = el.querySelector('.cp-auto');
    a.classList.toggle('on', toneBin === TONE_BIN && snrNow >= 10);
    colHead();
  }

  // ---- where it stands ---------------------------------------------------------------------
  function clampBox() {
    const vw = innerWidth, vh = innerHeight;
    mem.w = Math.max(MIN_W, Math.min(vw - 8, Math.round(mem.w || DEF_W)));
    mem.h = Math.max(MIN_H, Math.min(vh - 8, Math.round(mem.h || DEF_H)));
    if (typeof mem.x !== 'number' || typeof mem.y !== 'number') {
      const box = document.querySelector('#wf-box'), r = box ? box.getBoundingClientRect() : null;
      mem.x = r ? r.right - mem.w - 8 : vw - mem.w - 16;
      mem.y = r ? Math.max(60, r.top + 8) : 80;
    }
    mem.x = Math.max(0, Math.min(vw - mem.w, mem.x));
    mem.y = Math.max(0, Math.min(vh - mem.h, mem.y));
  }
  function place() {
    clampBox();
    el.style.left = `${mem.x}px`; el.style.top = `${mem.y}px`;
    el.style.width = `${mem.w}px`; el.style.height = `${mem.h}px`;
  }
  // at the waterfall's right half (Dan, 2026-12-04: every palette, as JS8); the
  // frequency heard goes to the left half where the view can move — the
  // view's width stays (only FT8, JS8, WSPR and JTTY zoom to their window)
  function toRight() {
    const w = wf(), r = w && w.rightHalf ? w.rightHalf() : null;
    if (w && w.leftHalf) w.leftHalf();
    if (!r || !el) return;
    // its own small size, its left edge on the waterfall's half — not
    // stretched over that half (Dan, 2026-12-04: the palette stays minimal);
    // wider with two columns, as the RTTY palette with its decoders
    const two = uses().length > 1;
    Object.assign(mem, { x: r.x, y: r.y, w: two ? DEF_W2 : DEF_W, h: two ? DEF_H2 : DEF_H });
    place();
    save();
  }
  function mountDrag(head) {
    let d = null;
    head.addEventListener('pointerdown', (e) => {
      if (e.target.closest('button')) return;
      d = { dx: e.clientX - el.offsetLeft, dy: e.clientY - el.offsetTop };
      try { head.setPointerCapture(e.pointerId); } catch (err) { /* not a live pointer */ }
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

  // ---- build -------------------------------------------------------------------------------
  function build() {
    el = document.createElement('div');
    el.className = 'rtty-pal cw-pal';
    el.hidden = true;
    el.innerHTML = `
      <div class="rp-head">
        <span class="rp-title">CW</span><span class="cp-sub"></span>
        <button type="button" class="rp-pill cp-auto" title="AUTOTUNE: move the frequency heard so the keyed signal sits on the pitch (once by itself after each tuning, if the gear says so)">AUTOTUNE</button>
        <button type="button" class="rp-pill cp-clear" title="clear the text">CLEAR</button>
        <span class="rp-state cp-state"></span>
        <button type="button" class="rp-gear" title="the palette's settings (kept in this browser)" aria-label="settings">${SkTheme.icon('settings')}</button>
        <button type="button" class="rp-close" title="close (the audio stays as it is)" aria-label="close">${SkTheme.icon('close')}</button>
      </div>
      <div class="rp-set" hidden>
        <label title="${esc(DEC.D.tip)}"><input type="checkbox" data-p="deepcw"> DeepCW</label>
        <label title="${esc(DEC.F.tip)}"><input type="checkbox" data-p="cwformer"> CWformer <small>(about 50 MB the first time)</small></label>
        <label>Passband <select data-p="bandwidth">${[250, 300, 400, 500, 700, 1000].map((v) => `<option value="${v}">${v} Hz</option>`).join('')}</select></label>
        <label title="put a keyed signal on the tone once after each tuning"><input type="checkbox" data-p="autotune"> autotune</label>
        <label title="hear the audio while it decodes"><input type="checkbox" data-p="sound"> sound</label>
        <label title="a click on a CW spot (the DX cluster's speaker, a call over the waterfall) opens this palette"><input type="checkbox" data-p="open_on_spot"> opens on a CW spot</label>
        <button type="button" class="rp-pill rp-def" title="forget this browser's choices">defaults</button>
      </div>
      <div class="cw-strip" title="the audio around the CW pitch (yellow; the waterfall's list), the bin decoded marked green; click to put a signal on it">
        <canvas width="${NB * 4}" height="56"></canvas><canvas class="cw-ov"></canvas></div>
      <div class="cw-colh" hidden></div>
      <div class="cw-rx" aria-live="polite"><div class="cw-rows"></div><span class="cw-tail" title="not decided yet: the next window may read it differently"></span></div>`;
    document.querySelector('#tab-waterfall').appendChild(el);
    cv = el.querySelector('.cw-strip canvas');
    g = cv.getContext('2d');
    g.fillStyle = SkTheme.c('--well'); g.fillRect(0, 0, cv.width, cv.height);
    setTone();
    if (typeof SkCalls !== 'undefined') SkCalls.onChange(remark);

    mountDrag(el.querySelector('.rp-head'));
    el.querySelector('.rp-close').addEventListener('click', () => setOpen(false));
    el.querySelector('.cp-auto').addEventListener('click', runAutotune);
    el.querySelector('.cp-clear').addEventListener('click', clearText);
    el.querySelector('.cw-strip').addEventListener('click', (e) => {
      const r = e.currentTarget.getBoundingClientRect();
      const hz = (LO_BIN + ((e.clientX - r.left) / r.width) * NB - 0.5) * BIN_HZ;
      retuneBy(Math.round(hz - TONE));
    });
    const set = el.querySelector('.rp-set');
    const fill = () => {
      const c = cfg(), u = uses();
      for (const i of set.querySelectorAll('[data-p]')) {
        if (i.dataset.p === 'deepcw') i.checked = u.includes('D');
        else if (i.dataset.p === 'cwformer') i.checked = u.includes('F');
        else if (i.type === 'checkbox') i.checked = !!c[i.dataset.p]; else i.value = String(c[i.dataset.p]);
      }
    };
    el.querySelector('.rp-gear').addEventListener('click', () => { set.hidden = !set.hidden; if (!set.hidden) fill(); });
    set.addEventListener('change', (e) => {
      const i = e.target.closest('[data-p]');
      if (!i) return;
      const p = i.dataset.p, dec = p === 'deepcw' || p === 'cwformer';
      mem.prefs = { ...(mem.prefs || {}), [p]: i.type === 'checkbox' ? i.checked : Number(i.value) };
      if (dec) {
        // one always stays on: switching the last one off turns the other on
        const c = cfg();
        if (!c.deepcw && !c.cwformer) mem.prefs[p === 'deepcw' ? 'cwformer' : 'deepcw'] = true;
        if (p === 'cwformer' && i.checked) { fError = ''; fBehind = []; }   // on again: a new try
        fill();
      }
      save();
      const w = wf();
      if (w && p === 'bandwidth') w.paletteChanged(open);   // the audio's passband follows
      if (dec) decoders();
      overlay();
    });
    set.querySelector('.rp-def').addEventListener('click', () => {
      delete mem.prefs; save(); fill(); fError = ''; fBehind = []; decoders();
      const w = wf(); if (w) w.paletteChanged(open); overlay();
    });
    new ResizeObserver(() => {
      if (!open) return;
      mem.w = el.offsetWidth; mem.h = el.offsetHeight;
      overlay();
      save();
    }).observe(el);
    addEventListener('resize', () => { if (open) place(); });
  }
  function startWorker() {
    if (worker) return;
    try {
      worker = new Worker('cw/deepcw-worker.js');
      worker.onmessage = (ev) => result(ev.data || {});
      worker.onerror = (e) => { wError = e.message || 'the worker failed'; busy = false; state(); };
    } catch (e) {
      wError = 'no Web Worker here';
    }
  }
  // the decoders switched in ⚙ (or the palette opened): CWformer's worker
  // runs only while it is in use and the palette open — it holds ~150 MB
  let usedNow = '';                                  // the decoders decoders() last set up
  function decoders() {
    const u = uses();
    usedNow = u.join();
    if (open && u.includes('D')) startWorker();
    if (open && u.includes('F')) startF(); else stopF();
    showCols();
    state();
  }

  // ---- open / close -----------------------------------------------------------------------
  function setOpen(v) {
    if (!!v === open) return;
    open = !!v;
    if (open && !el) build();
    el.hidden = !open;
    if (typeof SkCalls !== 'undefined') SkCalls.want(open);      // the extractor's calls while open
    if (open) {
      clk = 0; starts = [0]; fBehind = [];
      clearText();
      decoders();
      place();
      toRight();
      reset(0);
      autoDone = false;
      overlay();
      state();
      schedule();
      stateT = setInterval(state, 500);
    } else {
      clearTimeout(runT);
      clearInterval(stateT);
      stopF();
    }
    const w = wf();
    if (w) w.paletteChanged(open);                     // its passband, the audio on, the button
  }

  return {
    open: () => setOpen(true),
    close: () => setOpen(false),
    toggle: () => setOpen(!open),
    isOpen: () => open,
    onSpot: () => cfg().open_on_spot,
    bandwidth: () => passband(),
    sound: () => cfg().sound,
    samples, tuned,
    // where it listens, for a host that draws the strip's marks itself (Fast
    // RX, whose own waterfall is finer than the strip): Hz off the frequency
    // heard — the tone at 0, the bin decoded at `dec`; `bw` the passband
    marks: () => (open ? { dec: (toneBin - TONE_BIN) * BIN_HZ, bw: passband(),
                           on: toneBin === TONE_BIN && snrNow >= 10 } : null),
    clear: () => { if (el) clearText(); },             // a new frequency: an empty window
    // the end of its text (soft: not decided yet), for the waterfall's
    // palette over another tab: DeepCW's while it is in use, else CWformer's
    tail: (n = 400) => {
      if (!open || !el) return null;
      const k = uses()[0];
      return { name: `CW · ${DEC[k].name}`, text: textOf(k, n), soft: k === 'D' ? el.querySelector('.cw-tail').textContent : '' };
    },
  };
})();
