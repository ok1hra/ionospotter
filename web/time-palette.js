// time-palette.js — the TIME palette over the waterfall: how a long-wave time
// signal is read (docs/TIMESIGNALS.md "The palette TIME") — the newest second
// as the decoder sees it, the minute with a column a second, the symbol read
// from each, and the fields they make. Five stations of Europe: MSF, DCF77 by
// its amplitude and by its phase, ALS162, PCSK225 (whose frames of 96 bits
// take the place of the seconds); in North America WWVB in MSF's place. It decodes nothing itself: a second at a
// time from /api/time?scope=<station>&since=<n> (timesig.h).
//
// Opening it puts the carrier's ±1 kHz in the left half of the waterfall and
// the palette in its right half; closing it brings the view back. Opened by
// TIME in the waterfall's bar, by a station on the page Time signals, or by a
// link (#listen=77500&mode=TIME). Its speaker plays the station (Wf.timeListen): off
// whenever it opens, silent again when it closes.
'use strict';

const TimePal = (() => {
  const KEY = 'sktimepal';
  const MIN_W = 360, MIN_H = 260;
  const ONE_LINE = 640;                              // narrower: the transmitter's place under the head's line
  const SIDE = 1000;                                 // Hz on either side of the carrier
  const LIST = [
    { key: 'msf', name: 'MSF', hz: 60000, how: '' },
    { key: 'wwvb', name: 'WWVB', hz: 60000, how: '' },
    { key: 'dcf77', name: 'DCF77', hz: 77500, how: 'amplitude' },
    { key: 'dcf77p', name: 'DCF77', hz: 77500, how: 'phase' },
    { key: 'als162', name: 'ALS162', hz: 162000, how: '' },
    { key: 'pcsk225', name: 'PCSK225', hz: 225000, how: '' },
  ];
  const mem = (() => { try { return JSON.parse(localStorage.getItem(KEY) || '{}') || {}; } catch (e) { return {}; } })();
  const save = () => { try { localStorage.setItem(KEY, JSON.stringify(mem)); } catch (e) { /* private */ } };
  const wf = () => (typeof Wf !== 'undefined' ? Wf : null);
  const escH = (s) => String(s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const two = (n) => String(n).padStart(2, '0');
  const DAY = ['', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday', 'Sunday'];
  const MON = ['', 'January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'];

  let el = null, open = false, dial = null, pollT = 0, tickT = 0, busy = false, err = '';
  let d = null, off = 0, since = null;               // the last answer; IonoSpotter's clock − ours; the last second had
  let col = new Map(), trace = [], frames = [], stamped = new Set();
  const sites = new Map();                           // station → where its transmitter is and how far, as the server said

  // ---- the codes: what each second of the minute carries ---------------------------
  // [from, to, group, name, what it says]; a group has one colour
  const COLOR = { min: '--s1', hour: '--s6', day: '--s2', wday: '--s5', mon: '--s4', year: '--s7', dut: '--s3', flag: '--text', par: '--text-2', mark: '--text-3', none: '--text-3' };
  const bcd = (b, at, w) => w.reduce((v, k, i) => v + (b[at + i] === '1' ? k : 0), 0);
  const L = [1, 2, 4, 8, 10, 20, 40, 80], M = [80, 40, 20, 10, 8, 4, 2, 1];
  const lsb = (at, n) => (b) => bcd(b, at, L.slice(0, n)), msb = (at, n) => (b) => bcd(b, at, M.slice(8 - n));
  const ones = (b, from, to) => { let n = 0; for (let i = from; i <= to; i++) n += b[i] === '1'; return n; };
  const even = (from, to) => (b) => (ones(b, from, to) & 1 ? ['wrong', 0] : ['right', 1]);
  const onoff = (at, yes, no) => (b) => (b[at] === '1' ? yes : no);
  const p2 = (f) => (b) => two(f(b));
  const FROM21 = [                                   // DCF77's and ALS162's time
    [20, 20, 'mark', 'start', 'always 1: the time begins', onoff(20, '1', ['wrong', 0])],
    [21, 27, 'min', 'minute', '1 2 4 8 10 20 40', p2(lsb(21, 7))],
    [28, 28, 'par', 'parity', 'even with the minute', even(21, 28)],
    [29, 34, 'hour', 'hour', '1 2 4 8 10 20', p2(lsb(29, 6))],
    [35, 35, 'par', 'parity', 'even with the hour', even(29, 35)],
    [36, 41, 'day', 'day', '1 2 4 8 10 20', lsb(36, 6)],
    [42, 44, 'wday', 'weekday', '1 2 4, Monday = 1', (b) => DAY[lsb(42, 3)(b)] || ['wrong', 0]],
    [45, 49, 'mon', 'month', '1 2 4 8 10', (b) => MON[lsb(45, 5)(b)] || ['wrong', 0]],
    [50, 57, 'year', 'year', '1 2 4 8 10 20 40 80', (b) => 2000 + lsb(50, 8)(b)],
    [58, 58, 'par', 'parity', 'even with the date', even(36, 58)],
  ];
  const ZONE = [17, 18, 'flag', 'time zone', '10 = summer time, 01 = winter time',
    (b) => (b[17] === b[18] ? ['wrong', 0] : b[17] === '1' ? 'summer, UTC+2' : 'winter, UTC+1')];
  const CHANGE = [16, 16, 'flag', 'zone change', '1 = at the end of this hour', onoff(16, 'at the hour', 'no')];
  const CODE = {
    dcf77: [[0, 0, 'mark', 'mark', 'always 0', onoff(0, ['wrong', 0], '0')], [1, 14, 'none', 'other data', 'weather and warnings, not read', null],
      [15, 15, 'flag', 'call', '1 = the transmitter calls its staff', onoff(15, 'yes', 'no')], CHANGE, ZONE,
      [19, 19, 'flag', 'leap second', '1 = at the end of this hour', onoff(19, 'coming', 'no')], ...FROM21, [59, 59, 'mark', 'gap', 'no fall of the carrier: a minute begins next', null]],
    dcf77p: [[0, 9, 'mark', 'mark', 'ten ones', (b) => (ones(b, 0, 9) === 10 ? 'found' : ['wrong', 0])], [10, 14, 'none', 'zeros', 'nothing sent', null],
      [15, 15, 'flag', 'call', '1 = the transmitter calls its staff', onoff(15, 'yes', 'no')], CHANGE, ZONE,
      [19, 19, 'flag', 'leap second', '1 = at the end of this hour', onoff(19, 'coming', 'no')], ...FROM21, [59, 59, 'mark', 'end', 'always 0', null]],
    als162: [[0, 0, 'mark', 'mark', 'always 0', null], [1, 2, 'flag', 'leap second', '1 = one more, one less', (b) => (b[1] === '1' ? 'one more' : b[2] === '1' ? 'one less' : 'no')],
      [3, 6, 'par', 'ones', '2 4 8 16: how many ones in 21–58', (b) => { const n = bcd(b, 3, [2, 4, 8, 16]); return n === ones(b, 21, 58) ? [`${n}, right`, 1] : [`${n}, not ${ones(b, 21, 58)}`, 0]; }],
      [7, 12, 'none', 'not used', '', null],
      [13, 14, 'flag', 'holiday', 'tomorrow, today — in France', (b) => [b[13] === '1' ? 'tomorrow' : '', b[14] === '1' ? 'today' : ''].filter(Boolean).join(', ') || 'no'],
      [15, 15, 'none', 'not used', '', null], CHANGE, ZONE, [19, 19, 'none', 'not used', '', null], ...FROM21, [59, 59, 'mark', 'gap', 'no phase ramp: a minute begins next', null]],
    msf: [[0, 0, 'mark', 'mark', 'half a second without the carrier', null],
      [1, 16, 'dut', 'DUT1', 'bits B: UT1 − UTC, ones of 0.1 s', (b) => { const v = ones(b, 1, 8) - ones(b, 9, 16); return `${v > 0 ? '+' : v < 0 ? '−' : ''}${(Math.abs(v) / 10).toFixed(1)} s`; }],
      [17, 24, 'year', 'year', '80 40 20 10 8 4 2 1', (b) => 2000 + msb(17, 8)(b)],
      [25, 29, 'mon', 'month', '10 8 4 2 1', (b) => MON[msb(25, 5)(b)] || ['wrong', 0]],
      [30, 35, 'day', 'day', '20 10 8 4 2 1', msb(30, 6)],
      [36, 38, 'wday', 'weekday', '4 2 1, Sunday = 0', (b) => { const v = 4 * b[36] + 2 * b[37] + 1 * b[38]; return DAY[v || 7]; }],
      [39, 44, 'hour', 'hour', '20 10 8 4 2 1', p2(msb(39, 6))],
      [45, 51, 'min', 'minute', '40 20 10 8 4 2 1', p2(msb(45, 7))],
      [52, 52, 'mark', 'mark', 'bit A 0, then six ones, then 0: the minute ends', null],
      [53, 53, 'flag', 'zone change', 'bit B: 1 = within the hour', onoff(53, 'coming', 'no')],
      [54, 57, 'par', 'parities', 'bits B: odd with the year, day, weekday, time',
        (b, a) => { const bad = [[17, 24, 54], [25, 35, 55], [36, 38, 56], [39, 51, 57]].filter(([f, t, p]) => !((ones(a, f, t) + (b[p] === '1')) & 1)).length; return bad ? [`${bad} wrong`, 0] : ['right', 1]; }],
      [58, 58, 'flag', 'time zone', 'bit B: 1 = summer time', onoff(58, 'summer, UTC+1', 'winter, UTC')], [59, 59, 'mark', 'end', 'always 0', null]],
    // UTC of the minute it is sent in; a marker (M) every ten seconds, inside a field too
    wwvb: [[0, 0, 'mark', 'mark', 'the second marker in a row: the minute begins', null],
      [1, 8, 'min', 'minute', '40 20 10 · 8 4 2 1', p2((b) => bcd(b, 1, [40, 20, 10, 0, 8, 4, 2, 1]))],
      [9, 11, 'none', 'marker', 'and two zeros', null],
      [12, 18, 'hour', 'hour', '20 10 · 8 4 2 1', p2((b) => bcd(b, 12, [20, 10, 0, 8, 4, 2, 1]))],
      [19, 21, 'none', 'marker', 'and two zeros', null],
      [22, 33, 'day', 'day of year', '200 100 · 80 40 20 10 · 8 4 2 1', (b) => bcd(b, 22, [200, 100, 0, 80, 40, 20, 10, 0, 8, 4, 2, 1]) || ['wrong', 0]],
      [34, 35, 'none', 'zeros', '', null],
      [36, 43, 'dut', 'DUT1', 'the sign (101 = +, 010 = −), then 0.8 0.4 0.2 0.1 s: UT1 − UTC', (b) => { const s = b.slice(36, 39).join(''), v = bcd(b, 40, [8, 4, 2, 1]); return s === '101' || s === '010' ? `${v ? (s === '101' ? '+' : '−') : ''}${(v / 10).toFixed(1)} s` : ['wrong', 0]; }],
      [44, 44, 'none', 'zero', '', null],
      [45, 53, 'year', 'year', '80 40 20 10 · 8 4 2 1', (b) => 2000 + bcd(b, 45, [80, 40, 20, 10, 0, 8, 4, 2, 1])],
      [54, 54, 'none', 'zero', '', null],
      [55, 55, 'flag', 'leap year', '1 = this year has 366 days', onoff(55, 'yes', 'no')],
      [56, 56, 'flag', 'leap second', '1 = at the end of this month', onoff(56, 'coming', 'no')],
      [57, 58, 'flag', 'US DST', 'the summer time in the USA: 11 = in effect, 10 = begins today, 01 = ends today', (b) => ({ '00': 'no', 11: 'yes', 10: 'begins today', '01': 'ends today' }[`${b[57]}${b[58]}`] || '–')],
      [59, 59, 'mark', 'marker', 'the minute ends', null]],
  };
  // MSF's second has two bits: A (the symbol's 1) and B (its 2). In a cell the one the field is made of.
  const isB = (s) => (s >= 1 && s <= 16) || (s >= 53 && s <= 58);
  const bitOf = (key, c, s) => (!c || c === ' ' ? ' ' : key !== 'msf' || c === 'M' ? c : String(isB(s) ? Number(c) >> 1 : Number(c) & 1));
  const BIG = new Set(['min', 'hour', 'day', 'wday', 'mon', 'year', 'dut']);   // what the picture's own labels say
  const fieldAt = (key, s) => (CODE[key] || []).find(([a, b]) => s >= a && s <= b);
  // the large parts of a minute's code so far (the tape on the page Time signals): where each lies, and what it says
  // once it is read whole and the check after it, when that is there too, does not say no
  function parts(key, minute) {
    const code = CODE[key] || [], b = [...minute].map((c, s) => bitOf(key, c, s)), a = [...minute].map((c) => (c === 'M' || c === ' ' ? c : String(Number(c) & 1)));
    const whole = ([from, to]) => b.length > to && b.slice(from, to + 1).every((c) => c !== ' ' && c !== '-');
    return code.filter(([, , grp]) => BIG.has(grp)).map((p) => {
      const [from, to, grp, name, , f] = p, chk = code.find(([x, , g]) => g === 'par' && x > to), v = whole(p) ? f(b, a) : '';
      const no = Array.isArray(v) || (chk && whole(chk) && chk[5](b, a)[1] === 0);
      return { from, to, grp, name, says: no ? '' : String(v) };
    });
  }

  // what each kind of signal looks like: the trace a 0 and a 1 should give (ms → its own unit), where a symbol is told apart
  const tri = (t) => (t <= 0 || t >= 100 ? 0 : t < 25 ? t / 25 : t < 75 ? 1 - (t - 25) / 25 : -1 + (t - 75) / 25);
  const SHAPE = {
    msf: { unit: 'level', lo: -15, hi: 125, tell: [[100, 200, 'A'], [200, 300, 'B']],
      f: (t, c) => (c === 'M' ? (t >= 0 && t < 500 ? 0 : 100) : (t >= 0 && t < 100) || (t >= 100 && t < 200 && Number(c) & 1) || (t >= 200 && t < 300 && Number(c) & 2) ? 0 : 100) },
    wwvb: { unit: 'level', lo: -15, hi: 125, tell: [[200, 500, 'not a 0'], [500, 800, 'a marker']], f: (t, c) => (t >= 0 && t < ({ 0: 200, 1: 500, M: 800 }[c] || 0) ? 14 : 100) },
    dcf77: { unit: 'level', lo: -15, hi: 125, tell: [[100, 200, '0 or 1']], f: (t, c) => (t >= 0 && t < (c === '1' ? 200 : c === '0' ? 100 : 0) ? 15 : 100) },
    dcf77p: { unit: 'the code\'s sum', lo: -125, hi: 125, tell: [[200, 893, '512 chips: up = 0, down = 1']], f: (t, c) => (t < 200 ? 0 : Math.min(1, (t - 200) / 793) * (c === '1' ? -100 : c === '0' ? 100 : 0)) },
    als162: { unit: 'phase, 100 = 1 rad', lo: -125, hi: 125, tell: [[50, 150, '0 or 1']], f: (t, c) => (c === '-' ? 0 : 100 * (tri(t + 50) + (c === '1' ? tri(t - 50) : 0))) },
  };
  const HOW = { msf: 'the carrier is taken off: 100 ms for the second, 100 ms more for bit A, the next 100 for bit B',
    wwvb: 'the carrier falls by 17 dB: 200 ms are a 0, 500 ms a 1, 800 ms a marker; that it also turns by 180° (a second code) is taken off',
    dcf77: 'the carrier falls to 15 %: 100 ms are a 0, 200 ms a 1', dcf77p: 'the phase follows a code of 512 chips, turned round for a 1',
    als162: 'the phase swings by ±1 rad round the second, once for a 0, twice for a 1', pcsk225: '96 bits of 20 ms every 3 s, the phase to one side for a 1, to the other for a 0' };

  // ---- the stations on the bands received -----------------------------------------
  function dials() {
    const w = wf(), on = typeof status !== 'undefined' && status && status.timesig && status.timesig.on ? status.timesig.band : '';
    if (!w || !w.bandsAt) return [];
    const out = [];
    for (const s of LIST) {
      if (typeof timeNear !== 'undefined' && !timeNear(s.key)) continue;   // MSF or WWVB
      for (const b of w.bandsAt(s.hz - SIDE, s.hz + SIDE)) {
        out.push({ ...s, mode: 'TIME', dial_hz: s.hz, lo_hz: s.hz - SIDE, hi_hz: s.hz + SIDE, rx: b.rx, band: b.name, off: b.name !== on });
      }
    }
    return out;
  }
  const idOf = (x) => `${x.key}@${x.band}`;

  // ---- where it stands -------------------------------------------------------------
  function clampBox() {
    const vw = innerWidth, vh = innerHeight;
    mem.w = Math.max(Math.min(MIN_W, vw - 8), Math.min(vw - 8, Math.round(mem.w || 560)));
    mem.h = Math.max(MIN_H, Math.min(vh - 8, Math.round(mem.h || 560)));
    if (typeof mem.x !== 'number' || typeof mem.y !== 'number') { mem.x = vw - mem.w - 16; mem.y = 80; }
    mem.x = Math.max(0, Math.min(vw - mem.w, mem.x));
    mem.y = Math.max(0, Math.min(vh - mem.h, mem.y));
  }
  function place() {
    clampBox();
    el.style.left = `${mem.x}px`; el.style.top = `${mem.y}px`;
    el.style.width = `${mem.w}px`; el.style.height = `${mem.h}px`;
  }
  // the waterfall's right half (the carrier stands in its left half)
  function toRight() {
    const w = wf(), r = w && w.rightHalf ? w.rightHalf() : null;
    if (!r || !el) return;
    // … down to the window's edge: a minute, its bits and its fields want the height
    Object.assign(mem, { x: r.x, y: r.y, w: Math.max(MIN_W, r.w), h: Math.max(MIN_H, r.h, innerHeight - r.y - 8) });
    place();
    save();
    put = boxOf();
  }
  // opened with the page itself, the picture still moves (the page's own picture over it rolls up after 5 s):
  // for a few seconds the palette goes with it, unless it was moved
  let settled = 0, put = '';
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
    el.className = 'ft8-pal time-pal';
    el.hidden = true;
    el.innerHTML = `
      <div class="fp-head">
        <span class="fp-title">TIME</span>
        <select class="fp-dial" title="the station shown (every one the band holds is decoded all the time)" aria-label="station"></select>
        <span class="tp-from" title="the transmitter, and how far it is from the receiver: by the locator, to 10 km"></span>
        <span class="fp-state"></span>
        <button type="button" class="fp-snd" aria-pressed="false" aria-label="listen to the station"></button>
        <button type="button" class="fp-close" title="close (the waterfall's view comes back)" aria-label="close">${SkTheme.icon('close')}</button>
      </div>
      <div class="tp-body">
        <p class="fp-empty tp-empty" hidden></p>
        <div class="tp-in">
          <div class="tp-now"><b class="tp-clock">--:--:--</b><span class="tp-date"></span></div>
          <h3 class="tp-h1"></h3><canvas class="tp-sec" role="img"></canvas>
          <h3 class="tp-h2"></h3><canvas class="tp-min" role="img"></canvas>
          <div class="tp-fields"></div>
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
    el.querySelector('.fp-dial').addEventListener('change', (e) => {
      const x = dials().find((y) => idOf(y) === e.target.value);
      if (x) setDial(x);
    });
    new ResizeObserver(() => {
      if (!open) return;
      mem.w = el.offsetWidth; mem.h = el.offsetHeight;
      save();
      dialsUi();
      draw();
    }).observe(el);
    addEventListener('resize', () => { if (open) place(); });
    addEventListener('sk-fonts', () => { if (open) draw(); });
  }

  // ---- its sound --------------------------------------------------------------------
  // The carrier as a CW tone: MSF and DCF77 fall silent or faint at each second, ALS162's
  // swings are a warble of some 6 Hz, DCF77's phase code a hiss (its chips want the wider
  // passband). PCSK225's bits are too slow to hear: the radio programme on it instead.
  const SOUND = {
    dcf77p: { mode: 'cw', bw: 500, tip: 'the carrier as a tone in 500 Hz: the phase code is the hiss from 0.2 s of each second on' },
    als162: { mode: 'cw', bw: 250, tip: 'the carrier as a tone in 250 Hz: its phase swings are heard as a warble' },
    pcsk225: { mode: 'usb', bw: 2700, tip: 'the radio programme on the carrier, USB 2.7 kHz: the time bits themselves are too slow to hear' },
  };
  const sound = () => SOUND[dial && dial.key] || { mode: 'cw', bw: 250, tip: 'the carrier as a tone in 250 Hz: it falls at each second' };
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

  // ---- the station shown ----------------------------------------------------------
  function dialsUi() {
    const sel = el.querySelector('.fp-dial'), ds = dials(), many = new Set(ds.map((x) => x.band)).size > 1, slim = el.offsetWidth < 440;   // no room: the frequency is on the scale
    const html = ds.map((x) => `<option value="${escH(idOf(x))}">${escH(`${x.name}${slim && x.how ? '' : ` ${x.hz / 1000} kHz`}${x.how ? ` · ${x.how}` : ''}${many ? ` · ${x.band}` : ''}${x.off ? ' · not decoded' : ''}`)}</option>`).join('');
    if (sel.dataset.html !== html) { sel.dataset.html = html; sel.innerHTML = html; }
    if (dial) sel.value = idOf(dial);
    el.classList.toggle('low', el.offsetWidth < ONE_LINE);
    fromUi();
  }
  // the transmitter beside the list of them; not decoded = the server says nothing of it
  function fromUi() {
    const s = el.querySelector('.tp-from'), t = (dial && !dial.off && sites.get(dial.key)) || '';
    if (s.textContent !== t) s.textContent = t;
  }
  function setDial(x) {
    // heard: the next station is heard too — and the one a sound was already tuned to by hand
    const w0 = wf(), s0 = w0 ? w0.state() : null, on = hearing() || (!!s0 && s0.on && Math.abs(s0.f - x.hz) <= SIDE / 2);
    dial = x;
    d = null; since = null; err = '';
    col = new Map(); trace = []; frames = []; stamped = new Set();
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
      const r = await fetch(`api/time?scope=${mine.key}${since === null ? '' : `&since=${since}`}`, { cache: 'no-store' });
      const a = await r.json();
      if (mine !== dial) return;
      if (!r.ok || !a.on || !a.station) throw new Error(a.error || (r.ok ? 'this IonoSpotter is too old for it' : `HTTP ${r.status}`));
      err = '';
      off = a.now + (performance.now() - t0) / 2 - Date.now();
      d = a;
      sites.set(mine.key, `${a.place}${a.km === undefined ? '' : ` · ${fmt(a.km)} km`}`);
      fromUi();
      for (const s of a.secs || []) {
        since = s.n;
        if (s.s < 60) col.set(s.s, { n: s.n, v: s.v, b: s.b });
        trace.push(s);
      }
      trace = trace.slice(-6);
      for (const f of a.frames || []) { since = f.n; frames.push(f); }
      frames = frames.slice(-10);
      draw();
      const w = wf();
      if (w) w.ft8Stamp();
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
    return [g, w];
  }
  const state60 = () => (d && d.sec !== undefined && d.sec < 60 ? d.sec : -1);
  // the minute's symbols as they stand: this minute's up to now, the last one's after it
  function symbols() {
    const now = state60(), out = [];
    for (let s = 0; s < 60; s++) out.push(s <= now ? { c: (d.bits || '')[s] || ' ', was: false } : { c: ((d && d.was) || '')[s] || ' ', was: true });
    return out;
  }
  function drawSecond() {
    const h = 96, [g, w] = canvas(el.querySelector('.tp-sec'), h), sh = SHAPE[dial.key], foot = 16;
    const from = d && d.from_ms !== undefined ? d.from_ms : -100, step = (d && d.step_ms) || 10, X = (ms) => ((ms - from) / 1000) * w, Y = (v) => (h - foot) * (1 - (v - sh.lo) / (sh.hi - sh.lo));
    g.font = SkTheme.font(12); g.textBaseline = 'alphabetic';
    for (const [a, b, l] of sh.tell) {               // where a 0 and a 1 differ
      g.fillStyle = SkTheme.a('--text', 0.08); g.fillRect(X(a), 0, X(b) - X(a), h - foot);
      g.fillStyle = SkTheme.c('--text-2'); g.textAlign = 'center';
      if (g.measureText(l).width < X(b) - X(a) - 4) g.fillText(l, (X(a) + X(b)) / 2, 12);
    }
    g.fillStyle = SkTheme.c('--grid');
    for (let t = 0; t < 900; t += 100) g.fillRect(Math.round(X(t)), 0, 1, h - foot);
    if (sh.lo < -50) g.fillRect(0, Math.round(Y(0)), w, 1);
    g.fillStyle = SkTheme.c('--text-2');
    for (let t = 0; t < 900; t += w < 400 ? 200 : 100) {
      g.textAlign = t ? 'center' : 'left';
      g.fillText(t ? String(t) : '0 ms', X(t), h - 3);
    }
    const last = trace[trace.length - 1];
    if (!last) return;
    // the shape the symbol read should have, then the seconds before, then the newest
    g.beginPath();
    for (let px = 0; px <= w; px++) { const y = Y(sh.f(from + (px / w) * 1000, last.b)); if (px) g.lineTo(px, y); else g.moveTo(px, y); }
    g.strokeStyle = SkTheme.c('--text-3'); g.lineWidth = 1; g.setLineDash([4, 3]); g.stroke(); g.setLineDash([]);
    trace.forEach((s, i) => {
      const top = i === trace.length - 1;
      g.beginPath();
      s.v.forEach((v, k) => { const x = X(from + (k + 0.5) * step), y = Y(v); if (k) g.lineTo(x, y); else g.moveTo(x, y); });
      g.strokeStyle = top ? SkTheme.c('--time') : SkTheme.a('--time', 0.06 + 0.04 * i);
      g.lineWidth = top ? 2 : 1;
      g.stroke();
    });
  }
  const RAS = 72, CELL = 20, NAMES = 18;
  function drawMinute() {
    const h = RAS + CELL + NAMES + 4, [g, w] = canvas(el.querySelector('.tp-min'), h), cw = w / 60, sy = symbols(), now = state60(), sh = SHAPE[dial.key];
    for (let s = 0; s < 60; s++) {
      const c = col.get(s), x0 = Math.round(s * cw), x1 = Math.round((s + 1) * cw) - (cw > 4 ? 1 : 0), dim = s > now ? 0.4 : 1;
      if (!c) continue;
      for (let k = 0; k < c.v.length; k++) {
        const v = c.v[k];
        g.fillStyle = sh.lo < -50 ? SkTheme.a(v > 0 ? '--s1' : '--s2', dim * Math.min(1, Math.abs(v) / 100)) : SkTheme.a('--time', dim * Math.max(0, Math.min(1, 1 - v / 100)));   // bright where the carrier is taken off
        g.fillRect(x0, (k * RAS) / c.v.length, x1 - x0, RAS / c.v.length + 0.5);
      }
    }
    g.textBaseline = 'middle'; g.textAlign = 'center'; g.font = SkTheme.font(cw >= 8 ? 12 : 10, true);
    for (let s = 0; s < 60; s++) {                   // the symbol read: filled = 1
      const f = fieldAt(dial.key, s), k = COLOR[(f || [])[2]] || '--text-3', b = bitOf(dial.key, sy[s].c, s), x0 = Math.round(s * cw), x1 = Math.round((s + 1) * cw) - 1, dim = sy[s].was ? 0.4 : 1;
      if (b === ' ') continue;
      g.fillStyle = SkTheme.a(k, dim * (b === '1' || b === 'M' ? 0.9 : 0.22)); g.fillRect(x0, RAS + 2, Math.max(1, x1 - x0), CELL - 2);
      if (cw < 7) continue;
      g.fillStyle = b === '1' || b === 'M' ? SkTheme.c('--text-inverse') : SkTheme.a('--text', dim);
      g.fillText(b === '-' ? '·' : b, (x0 + x1) / 2, RAS + 2 + (CELL - 2) / 2);
    }
    g.font = SkTheme.font(12);
    for (const [a, b, grp, nm] of CODE[dial.key]) {   // the fields under them
      const x0 = Math.round(a * cw), x1 = Math.round((b + 1) * cw) - 1;
      g.fillStyle = SkTheme.c(COLOR[grp]); g.fillRect(x0, RAS + CELL + 1, Math.max(1, x1 - x0), 2);
      if (g.measureText(nm).width < x1 - x0) g.fillText(nm, (x0 + x1) / 2, RAS + CELL + 4 + NAMES / 2);
    }
    if (now >= 0) { g.fillStyle = SkTheme.c('--text'); g.fillRect(Math.min(w - 1, Math.round((now + 1) * cw) - 1), 0, 1, RAS + CELL); }
  }
  function drawFields() {
    const sy = symbols(), key = dial.key, now = state60();
    const bits = sy.map((x, s) => bitOf(key, x.c, s)), a = sy.map((x) => (x.c === 'M' || x.c === ' ' ? x.c : String(Number(x.c) & 1)));
    fieldsUi(CODE[key].filter(([, , , , , f]) => f).map(([from, to, grp, nm, how, f]) => {
      // a field under way shows the last minute's until it is whole
      const cur = to <= now, src = cur ? bits.map((c, s) => (s <= now ? c : ' ')) : [...((d && d.was) || '')].map((c, s) => bitOf(key, c, s));
      const need = key === 'als162' && from === 3 ? 58 : to;
      const whole = src.length === 60 && src.slice(from, to + 1).every((c) => c !== ' ' && c !== '-') && (!cur || need <= now);
      const as = cur ? a : [...((d && d.was) || '')].map((c) => (c === 'M' ? c : String(Number(c) & 1)));
      const v = whole ? f(src, as) : '–';
      return [grp, nm, `second${from === to ? '' : 's'} ${from === to ? from : `${from}–${to}`}`, v, how, cur];
    }));
  }
  // what was read, a tile a field: its colour, where it stands, how it is written (its tip)
  function fieldsUi(list, wide) {
    const box = el.querySelector('.tp-fields');
    box.classList.toggle('wide', !!wide);
    box.innerHTML = list.map(([grp, nm, at, v, how, cur]) => {
      const [txt, ok] = Array.isArray(v) ? v : [v, null];
      return `<div${cur ? '' : ' class="was"'} style="--k:var(${COLOR[grp]})" title="${escH(`${at}: ${how}`)}"><span>${escH(nm)} <small>${escH(at.replace(/^\w+ /, ''))}</small></span>` +
        `<b class="${ok === 0 ? 'bad' : ok === 1 ? 'ok' : ''}">${escH(txt)}</b>${wide ? `<small>${escH(how)}</small>` : ''}</div>`;
    }).join('');
  }
  // PCSK225: a frame's bytes — two of rhythm, the kind, five of time, three that put it right, a check
  const BYTES = [[0, 1, 'mark', 'rhythm', '55 55: where the bits begin'], [2, 2, 'flag', 'kind', '60 = the time'], [3, 7, 'min', 'time', 'the 3-second steps since 1 January 2000, scrambled'],
    [8, 10, 'par', 'correction', 'Reed–Solomon: puts two symbols of four bits right'], [11, 11, 'year', 'check', 'CRC-8 over the time']];
  const byteAt = (i) => BYTES.find(([a, b]) => i >= a && i <= b);
  function drawFrame() {
    const h = 96, [g, w] = canvas(el.querySelector('.tp-sec'), h), cw = w / 96, f = frames[frames.length - 1], mid = 40;
    g.fillStyle = SkTheme.c('--grid'); g.fillRect(0, mid, w, 1);
    g.font = SkTheme.font(12); g.textBaseline = 'alphabetic'; g.textAlign = 'center';
    for (let i = 0; i < 12; i++) {
      const x = Math.round(8 * i * cw), k = COLOR[byteAt(i)[2]];
      if (i) { g.fillStyle = SkTheme.c('--grid'); g.fillRect(x, 0, 1, h); }
      if (!f) continue;
      for (let j = 0; j < 8; j++) {
        const v = f.v[8 * i + j], y = Math.min(37, Math.abs(v) * 0.36);
        g.fillStyle = SkTheme.c(k);
        g.fillRect(x + j * cw + 0.5, v > 0 ? mid - y : mid + 1, Math.max(1, cw - 1), y);
      }
      g.fillStyle = SkTheme.c(k);
      if (8 * cw >= 16) g.fillText(f.hex.slice(2 * i, 2 * i + 2), x + 4 * cw, h - 3);
    }
  }
  function drawFrames() {
    const row = 14, h = 10 * row, [g, w] = canvas(el.querySelector('.tp-min'), h), lab = 64, cw = (w - lab) / 96;
    g.font = SkTheme.font(12); g.textBaseline = 'middle'; g.textAlign = 'left';
    [...frames].reverse().forEach((f, r) => {
      const dim = r ? 0.55 : 1;
      g.fillStyle = f.ok ? SkTheme.a('--text', r ? 0.7 : 1) : SkTheme.c('--text-3');
      g.fillText(f.ok ? new Date(f.utc * 1000).toISOString().slice(11, 19) : 'other', 4, r * row + row / 2);
      for (let k = 0; k < 96; k++) {
        const one = (parseInt(f.hex[k >> 2], 16) >> (3 - (k & 3))) & 1;
        g.fillStyle = SkTheme.a(COLOR[byteAt(k >> 3)[2]], dim * (one ? 0.95 : 0.2));
        g.fillRect(lab + k * cw, r * row + 1, Math.max(1, cw - 0.5), row - 2);
      }
    });
  }
  const SCRAMBLE = 0x0A47554D2Bn, LOW37 = (1n << 37n) - 1n;
  function drawBytes() {
    const f = [...frames].reverse().find((x) => x.ok);
    const say = (i) => {
      if (!f) return ['–', null];
      const hex = f.hex.slice(2 * BYTES[i][0], 2 * BYTES[i][1] + 2).replace(/../g, '$& ').trim();
      if (i !== 2) return [i === 3 ? `${hex}${f.fixed ? ' · put right' : ''}` : hex, i === 4 ? 1 : null];
      const v = (BigInt(`0x${f.hex.slice(6, 16)}`) ^ SCRAMBLE) & LOW37, n = Number(v >> 7n), z = Number(((v >> 6n) & 1n) + 2n * ((v >> 5n) & 1n));
      return [`${fmt(n)} × 3 s = ${new Date(946684800000 + 3000 * n).toISOString().slice(0, 19).replace('T', ' ')} UTC, local UTC+${z}${(v >> 4n) & 1n ? ', a leap second is coming' : ''}`, null];
    };
    fieldsUi(BYTES.map(([a, b, grp, nm, how], i) => [grp, nm, `byte${a === b ? '' : 's'} ${a === b ? a : `${a}–${b}`}`, say(i), how, true]), true);
  }
  const STATE = { nothing: 'no carrier', carrier: 'carrier, no seconds yet', seconds: 'seconds, reading the minute', time: 'read once', locked: 'locked' };
  function state() {
    if (!el) return;
    const s = el.querySelector('.fp-state');
    s.textContent = err || (dial && dial.off ? 'not decoded' : d && d.rx ? `${STATE[d.state] || d.state}${d.snr === null || d.snr === undefined ? '' : ` · ${fmt(d.snr)} dB`}${d.ant === undefined ? '' : ` · IN${d.ant + 1}`}` : '');
    s.title = s.textContent + (d && d.rx ? ` — the carrier over the noise of 2500 Hz; codes read whole ${fmt(d.ok)}, failed ${fmt(d.bad)}` : '');
    s.classList.toggle('bad', !!err);
  }
  function draw() {
    if (!el || !open) return;
    const none = !dial || dial.off, box = el.querySelector('.tp-empty');
    box.hidden = !none;
    el.querySelector('.tp-in').hidden = none;
    state();
    if (none) {
      box.textContent = dial ? `${dial.name} is not decoded now — the waterfall shows its carrier. Settings → Bands & modes: a band's TIME, on a band of 192 kHz around 138 kHz.`
        : 'no band received here holds a time signal';
      return;
    }
    const pcsk = dial.key === 'pcsk225', last = trace[trace.length - 1];
    el.querySelector('.tp-h1').innerHTML = pcsk ? `The newest frame, bit by bit <small class="mut">${escH(HOW.pcsk225)}</small>`
      : `The newest second${last ? `: <b>${last.s < 60 ? `${last.s} → ` : ''}${last.b === 'M' ? (dial.key === 'wwvb' ? 'a marker' : 'the minute') : last.b === '-' ? 'nothing' : dial.key === 'msf' ? `A ${last.b & 1}, B ${last.b >> 1}` : last.b}</b>` : ''} <small class="mut">${escH(SHAPE[dial.key].unit)} — ${escH(HOW[dial.key])}</small>`;
    el.querySelector('.tp-h2').innerHTML = pcsk ? 'The last frames <small class="mut">a row each, filled = 1; other = not the time</small>'
      : `The minute, a column a second <small class="mut">${SHAPE[dial.key].lo < -50 ? 'blue up, orange down' : 'bright = the carrier off'}; then what was read, filled = 1, pale = the minute before</small>`;
    if (pcsk) { drawFrame(); drawFrames(); drawBytes(); } else { drawSecond(); drawMinute(); drawFields(); }
    clock();
  }
  function clock() {
    if (!el || !open) return;
    const c = el.querySelector('.tp-clock'), dt = el.querySelector('.tp-date');
    const ms = d && d.utc ? d.utc * 1000 + (Date.now() + off - d.utc_at) : null;
    const t = ms === null ? '--:--:--' : new Date(ms).toISOString().slice(11, 19);
    if (c.textContent !== t) c.textContent = t;
    let s = 'its time is not read yet';
    if (ms !== null) {
      const x = new Date(ms), o = d.last ? d.last.offset_min : 0;
      s = `UTC · ${DAY[x.getUTCDay() || 7]} ${x.getUTCDate()} ${MON[x.getUTCMonth() + 1]} ${x.getUTCFullYear()}${o ? ` · there ${new Date(ms + 60000 * o).toISOString().slice(11, 16)}` : ''}`;
    }
    if (dt.textContent !== s) dt.textContent = s;
  }

  // ---- on the waterfall (waterfall.js calls these) --------------------------------
  // a minute's start: a faint line
  function row(g, w, t, prev) {
    if (!open || !dial || !t || !prev || Math.floor(t / 60) === Math.floor(prev / 60)) return;
    g.fillStyle = SkTheme.a('--time', 0.5);
    for (let x = 0; x < w; x += 6) g.fillRect(x, 0, 3, 1);
  }
  // each second's symbol beside the carrier, where the picture has a line's height a second
  function stamp(g, rowTimes, xOf, w) {
    if (!open || !dial || !d || rowTimes.length < 20) return;
    const put = (id, at, text, strong) => {
      if (stamped.has(id)) return;
      const y = rowTimes.findIndex((t) => t && t <= at);
      if (y < 0 || rowTimes[y] < at - 2) return;
      stamped.add(id);
      const x = xOf(dial.hz) + 10;
      if (x < 0 || x > w - 10) return;
      g.lineWidth = 3; g.strokeStyle = SkTheme.a('--well', 0.85); g.strokeText(text, x, y);
      g.fillStyle = SkTheme.c(strong ? '--text' : '--time');
      g.fillText(text, x, y);
    };
    const tall = rowTimes.findIndex((t) => t && t < rowTimes[0] - 1);
    g.save();
    g.font = SkTheme.font(12, true); g.textAlign = 'left'; g.textBaseline = 'middle';
    if (dial.key === 'pcsk225') {
      if (d.utc && tall >= 5) for (const f of frames) if (f.ok) put(`f${f.n}`, (d.utc_at + 1000 * (f.utc - d.utc)) / 1000 + 1, new Date(f.utc * 1000).toISOString().slice(11, 19), true);
    } else if (d.at) {
      const now = state60(), t0 = (d.at - 1000 * now) / 1000, n0 = d.at_n - now;       // this minute's second 0
      if (tall >= 12) for (const s of trace) put(`s${s.n}`, (d.at + 1000 * (s.n - d.at_n)) / 1000 + 0.5, s.b, false);
      // each field once it is whole, in the middle of its seconds: "hour 22"
      if (now >= 0 && tall >= 4) {
        const bits = [...(d.bits || '')].map((c, s) => bitOf(dial.key, c, s));
        for (const [from, to, grp, nm, , f] of CODE[dial.key]) {
          if (!BIG.has(grp) || to > now || !f || bits.slice(from, to + 1).some((c) => c === ' ' || c === '-')) continue;
          const v = f(bits);
          put(`f${n0 + from}`, t0 + (from + to + 1) / 2, `${tall >= 12 ? '   ' : ''}${nm} ${Array.isArray(v) ? v[0] : v}`, true);
        }
      }
    }
    g.restore();
    if (stamped.size > 400) stamped = new Set([...stamped].slice(-200));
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
        typeof JttyPal !== 'undefined' ? JttyPal : null, typeof OhfPal !== 'undefined' ? OhfPal : null, typeof NcdxfPal !== 'undefined' ? NcdxfPal : null]) if (P && P.isOpen()) P.close();
    }
    open = !!v;
    if (open && !el) build();
    el.hidden = !open;
    const w = wf();
    clearInterval(pollT); clearInterval(tickT);
    if (open) {
      place();
      const ds = dials();
      const x = want || (dial && ds.find((y) => idOf(y) === idOf(dial))) || ds.find((y) => y.key === mem.key) || ds[0] || null;
      if (!was && w) w.ft8Opened();
      if (x) setDial(x); else { dial = null; dialsUi(); draw(); }
      pollT = setInterval(() => { if (typeof tab === 'undefined' || tab === 'waterfall') { follow(); dialsUi(); poll(); } }, 1000);
      tickT = setInterval(clock, 200);
    } else if (w) w.ft8Closed();
    if (w) w.ft8Ui();
    if (!open && was && w) w.paletteChanged(false);   // the passband as it was chosen
    soundUi();
  }
  // a frequency heard: the station there (key: which of DCF77's two)
  function openAt(hz, key) {
    const ds = dials(), x = ds.find((y) => y.key === key) || ds.find((y) => Math.abs(hz - y.hz) <= SIDE && y.key === mem.key) || ds.find((y) => Math.abs(hz - y.hz) <= SIDE);
    if (!x) return false;
    setOpen(true, x);
    return true;
  }
  // the bar's button: the station last shown on the band in view, else any
  function toggleOn(rx) {
    if (open) { setOpen(false); return; }
    const ds = dials(), here = ds.filter((x) => x.rx === rx);
    setOpen(true, here.find((x) => x.key === mem.key) || here[0] || ds.find((x) => x.key === mem.key) || ds[0] || null);
  }

  return {
    title: 'TIME', away: 'time signal',
    isOpen: () => open,
    available: () => dials().length > 0,
    has: (key) => LIST.some((s) => s.key === key),
    parts,
    dial: () => dial,
    sound, soundUi,
    close: () => setOpen(false),
    openAt, toggleOn, row, stamp, restamp,
  };
})();
