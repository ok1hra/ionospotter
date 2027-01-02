// scenes.mjs — what check.mjs looks at: every screen of the page, each brought
// to the state worth looking at. `run` gets the page (cdp.mjs Page) as soon as it
// is loaded; `ready` is waited for after it, then `wait` ms.
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
const tab = (name) => async (p) => {
  await p.eval(`(document.querySelector('nav [data-tab="${name}"]') || { click() {} }).click()`);
};
const pause = (ms) => new Promise((r) => setTimeout(r, ms));
// a card the page itself hides again at its next status: held open
const hold = (sel) => `{ const e = document.querySelector('${sel}'); e.removeAttribute('hidden'); Object.defineProperty(e, 'hidden', { get: () => false, set() {} }); }`;
const settings = (pane) => async (p) => {
  await tab('settings')(p);
  await p.until("document.querySelector('#set-tabs button')");
  await p.eval(`document.querySelector('#set-tabs [data-pane="${pane}"]').click()`);
  await pause(1200);
};

const change = async (p) => {
  await p.eval("{ const i = document.querySelector('[name=\"feed.address\"]'); i.value = 'test.example.net:7300'; for (const t of ['input', 'change']) i.dispatchEvent(new Event(t, { bubbles: true })); }");
  await pause(300);
};

// the long-wave time signals as they are once read — the mock's stations need three minutes for it —: over the page's own
// /api/time
// … and the minute as it comes (?minute=1): DCF77's, ALS162's and MSF's codes worked out from this computer's clock as they
// would be sent now, so the tape says the clock's own date; the others' symbols from a minute of the air
const TIME_MINUTE = `(() => {
  const UP = [1, 2, 4, 8, 10, 20, 40, 80], DN = [80, 40, 20, 10, 8, 4, 2, 1];
  const bcd = (o, at, v, w) => w.forEach((x, i) => { o[at + i] = x >= 10 ? +!!(Math.floor(v / 10) & (x / 10)) : +!!((v % 10) & x); });
  const par = (o, f, t) => o.slice(f, t + 1).reduce((p, x) => p ^ x, 0);
  const code = (key, m) => {
    const d = new Date(m + 6e4 + (key === 'msf' ? 0 : 36e5)), y = d.getUTCFullYear() % 100, mo = d.getUTCMonth() + 1, da = d.getUTCDate(), wd = d.getUTCDay() || 7, h = d.getUTCHours(), mi = d.getUTCMinutes();
    const A = Array(60).fill(0), B = Array(60).fill(0);
    if (key === 'msf') {
      bcd(A, 17, y, DN); bcd(A, 25, mo, DN.slice(3)); bcd(A, 30, da, DN.slice(2)); [4, 2, 1].forEach((w, i) => { A[36 + i] = +!!(wd % 7 & w); }); bcd(A, 39, h, DN.slice(2)); bcd(A, 45, mi, DN.slice(1));
      for (let i = 53; i < 59; i++) A[i] = 1;
      B[9] = 1; [[17, 24], [25, 35], [36, 38], [39, 51]].forEach(([f, t], i) => { B[54 + i] = +!par(A, f, t); });
      return 'M' + A.map((x, i) => x + 2 * B[i]).slice(1).join('');
    }
    A[18] = 1; A[20] = 1; bcd(A, 21, mi, UP.slice(0, 7)); A[28] = par(A, 21, 27); bcd(A, 29, h, UP.slice(0, 6)); A[35] = par(A, 29, 34);
    bcd(A, 36, da, UP.slice(0, 6)); [1, 2, 4].forEach((w, i) => { A[42 + i] = +!!(wd & w); }); bcd(A, 45, mo, UP.slice(0, 5)); bcd(A, 50, y, UP); A[58] = par(A, 36, 57);
    return A.slice(0, 59).join('') + '-';
  };
  const AIR = { rtz: '30000000020110000000021300010013300001101000001000010002222M', rbu: '30000000020110000000021300010013300001101000001000010002222M',
    wwvb: 'M01010010M000001000M001100101M010000010M0000000000M110000000M'.slice(0, 60), pcsk225: '10100001000010000100' };
  return (keys) => {
    const t = Date.now() - 3400, sec = Math.floor(t / 1000) % 60, m = t - t % 6e4;
    return { on: true, stations: keys.map((key) => {
      const step = key === 'pcsk225' ? 3 : 1, k = key === 'dcf77p' ? 'dcf77' : key, now = AIR[k] || code(k, m), got = now.slice(0, Math.floor(sec / step) + (step === 1));
      return { key, step, sec, bits: step === 1 ? got : got.padEnd(20), was: AIR[k] || code(k, m - 6e4) };
    }) };
  };
})()`;
const TIME_READ = `{
  const MINUTE = ${TIME_MINUTE};
  const M = { rtz: [41.2, 12.1, 3.1, 24, '1300100010201000000000213000100130'], msf: [-18.4, 7.3, -0.4, 14, 'M00000000200000000010011010010110'], rbu: [71.9, 25.7, 12.6, 6, '300100010201000000000213000100130'],
    dcf77: [94.8, 8.3, 0.2, 21, '0000000000000000001010010110101'], dcf77p: [0, 1.6, 0, 21, '1111111111000000001010010110101'], als162: [-533, 41.3, 0.4, 20, '0000000000000000001010010110101'], pcsk225: [5488.2, 67.3, -0.7, 24, ''] };
  const real = getJSON; getJSON = async (u, ...a) => {
    if (u === 'api/time?minute=1') return MINUTE(window.TIME_HOLD ? [] : window.TIME_NA ? ['wwvb'] : ['rtz', 'msf', 'rbu', 'dcf77', 'dcf77p', 'als162', 'pcsk225'].filter((k) => k !== 'rtz' || !window.TIME_NONE));
    const d = await real(u, ...a);
    if (u === 'status.json') { d.lf_clock = { utc_ms: Date.now() - 2.31, hold: false, minutes: 20, best: 'dcf77p' }; return d; }
    if (!u.startsWith('api/time') || !d.on) return d;
    const s0 = Math.floor(d.now / 1000);
    Object.assign(d, { ref: 'dcf77p', measured: s0 - 47, clock_ppm: 2.613 });
    if (window.TIME_NA) {                              // North America: WWVB in MSF's place, nothing of the others but DCF77's carrier
      const w = d.stations.find((s) => s.key === 'msf'), off = Object.keys(M);
      for (const k of off) delete M[k];
      M.wwvb = [0, 11.2, 0, 31, 'M10000001M001000010M00110'];
      for (const s of d.stations) Object.assign(s, { state: s.key === 'dcf77' ? 'carrier' : 'nothing', snr: s.key === 'dcf77' ? -9 : null, ok: 0, bad: 0, last: undefined, bits: '', min: null, utc: undefined, km: { rtz: 9190, rbu: 8460, dcf77: 7320, dcf77p: 7320, als162: 6990, pcsk225: 7790 }[s.key] });
      if (w) Object.assign(w, { key: 'wwvb', name: 'WWVB', place: 'Fort Collins, Colorado', km: 1090 });
      if (d.hist) for (const h of [d.hist.dev, d.hist.pc, d.hist.clock, d.hist.cn0]) { h.wwvb = h.msf; delete h.msf; for (const k of Object.keys(h)) if (k !== 'wwvb') h[k] = h[k].map(() => null); }
      Object.assign(d, { ref: 'wwvb' });
    }
    if (window.TIME_NONE) { delete M.rtz; Object.assign(d.stations.find((s) => s.key === 'rtz'), { state: 'nothing', snr: null, ok: 0, last: undefined, bits: '', min: null }); }
    d.avg = { state: 'on', minutes: 20, need: 3, utc_ms: d.now - 2.31, pc_us: window.TIME_MS ? 2000 : 2310, sigma_us: window.TIME_MS ? 210 : 212, age_s: 47, path_us: window.TIME_MS ? null : 990, best: 'dcf77p', used: ['msf', 'rbu', 'dcf77p', 'als162', 'pcsk225'] };
    // … each against it: RTZ too far from the rest, so left out; not told from outside, nor while none is measured
    if (!window.TIME_MS && !window.TIME_HOLD) d.avg.says = window.TIME_NA ? { wwvb: { off_us: 0, sd_us: 328, in: true } } : { rtz: { off_us: -1480, sd_us: 318, in: false }, msf: { off_us: 134, sd_us: 152, in: true },
      rbu: { off_us: -365, sd_us: 300, in: true }, dcf77p: { off_us: -3, sd_us: 21, in: true }, als162: { off_us: -113, sd_us: 157, in: true }, pcsk225: { off_us: 16, sd_us: 202, in: true } };
    if (window.TIME_NONE && d.avg.says) delete d.avg.says.rtz;
    if (window.TIME_NA) Object.assign(d.avg, { sigma_us: 372, best: 'wwvb', used: ['wwvb'] });
    if (window.TIME_HOLD) Object.assign(d.avg, { state: 'hold', sigma_us: 1240, age_s: 4100 });
    if (window.TIME_MS) d.ntp = null;                  // the home network's and the manager's alone
    if (d.ntp) Object.assign(d.ntp, { on: true, up: true, port: 123, why: null, this_pc: false, synced: true, disp_us: 636, clients: 3, asked: 4211, refused: 2,
      list: [['192.0.2.21', 2204, 12, 4], ['192.0.2.40', 1998, 31, 4], ['192.0.2.77', 9, 1900, 3]].map(([addr, n, ago, v]) => ({ addr, n, v, last: d.now - 1000 * ago })) });
    for (const s of d.stations) {
      const m = M[s.key];
      if (!m) continue;
      const loc = { rtz: 180, rbu: 180, msf: 0, wwvb: 0 }[s.key] ?? 60, w = new Date((s0 - s0 % 60 + loc * 60) * 1000).toISOString().slice(0, 19).replace('T', ' ');
      Object.assign(s, { state: s.key === 'rbu' ? 'time' : 'locked', snr: m[3], ok: s.key === 'pcsk225' ? 5210 : 873, bad: s.key === 'rbu' ? 41 : 2, bits: m[4], utc: s0, utc_at: s0 * 1000 + 4,
        last: { utc: s0 - s0 % 60, local: w, wday: new Date((s0 + loc * 60) * 1000).getUTCDay(), offset_min: loc, dst: false, dst_change: false, leap: false, fixed: s.key === 'pcsk225', dut1_ms: { msf: -100, wwvb: -100, rbu: -80, rtz: -80 }[s.key] ?? null },
        min: { dev_us: m[0], pc_us: m[0] + 2310, se_us: m[1], clock_ppm: 2.613, carrier_ppb: m[2], marks: 60, seconds_off: 0 } });
    }
    // … on both antennas (window.TIME_AB), as in=12 gives them: MSF on IN1 alone, RBU on IN2 alone
    if (window.TIME_AB) {
      const A = { rtz: ['locked', 11, 19.2], msf: ['locked', 14, 7.3], rbu: ['nothing', null, null], dcf77: ['locked', 9, 15.8], dcf77p: ['locked', 9, 4.4], als162: ['seconds', 2, 44.1], pcsk225: ['locked', 21, 71.5] };
      d.bands[0].ants = 2; d.bands[0].b_missing = !!window.TIME_GONE;
      const wob = (v, by) => v.map((y, i) => (y === null ? null : y + by + 1.5 * Math.sin(i / 7)));
      for (const s of d.stations) {
        const a = A[s.key], one = s.key === 'msf' ? 0 : 1, m = s.min || {};
        s.ant = one; if (s.min) s.min.ant = one;
        const own = { state: s.state, ok: s.ok, snr: s.snr, se_us: m.se_us ?? null }, other = { state: 'nothing', ok: 0, snr: null, se_us: null };
        s.ants = one ? [{ state: a[0], ok: 40, snr: a[1], se_us: a[2] }, own] : [own, other];
        s.ab_us = s.key === 'msf' || s.key === 'rbu' ? null : { rtz: 3.4, als162: -11.8, pcsk225: 21 }[s.key] ?? 1.2;
      }
      if (d.hist) {
        d.hist.cn0_a = {}; d.hist.cn0_b = {}; d.hist.ant = {};
        for (const [k, v] of Object.entries(d.hist.cn0)) {
          const none = v.map(() => null);
          d.hist.cn0_a[k] = k === 'rbu' ? none : k === 'msf' ? v : wob(v, -8);
          d.hist.cn0_b[k] = k === 'msf' ? none : v;
          d.hist.ant[k] = v.map((y, i) => (y === null ? null : k === 'msf' ? 0 : k === 'als162' && i % 9 === 0 ? 0 : 1));
        }
      }
    }
    // … and as a visitor from outside gets them (window.TIME_MS): whole milliseconds, no scatter
    if (window.TIME_MS) {
      const ms = (v) => (v === null || v === undefined ? v : 1000 * Math.round(v / 1000));
      d.coarse = true;
      for (const s of d.stations) if (s.min) Object.assign(s.min, { dev_us: ms(s.min.dev_us), pc_us: ms(s.min.pc_us), se_us: null });
      for (const w of d.hist ? [d.hist.dev, d.hist.pc] : []) for (const k of Object.keys(w)) w[k] = w[k].map(ms);
    }
    return d;
  };
}`;
// /api/time?scope= as a station's decoder gives it, invented: a minute of 2026-12-31 21:41 UTC up to second 37
const timePal = (key) => async (p) => {
  await tab('waterfall')(p);
  await p.until("document.querySelector('#wf-timep') && !document.querySelector('#wf-timep').hidden", 8000);
  await p.eval(`{
    const NA = ${key === 'wwvb'};                      // … or WWVB's 22:41 UTC, day 365: a station in North America
    const B = NA ? Array.from({ length: 60 }, (_, i) => (i === 0 || i % 10 === 9 ? 'M' : [1, 8, 12, 17, 22, 23, 26, 27, 31, 33, 37, 43, 47, 51, 52].includes(i) ? '1' : '0')).join('') : '00000000000000000010101000010010001010001100101001011001001';      // DCF77 for Thursday 31 December 2026 22:42
    if (NA) {
      const near = ['rtz', 'wwvb', 'rbu', 'dcf77', 'dcf77p', 'als162', 'pcsk225'], rj = getJSON;
      getJSON = async (u, ...a) => { const d = await rj(u, ...a); if (u === 'status.json') d.time_near = near; return d; };
      status.time_near = near;
    }
    const real = window.fetch; let n = 0;
    window.fetch = (u, ...a) => {
      if (!String(u).startsWith('api/time?scope=')) return real(u, ...a);
      const key = /scope=(\\w+)/.exec(u)[1], first = !/since=/.test(u), now = Date.now(), s0 = Math.floor(now / 1000), o = { on: true, now, station: key, rx: true, snr: 21.4, ant: 1, ok: 873, bad: 2, utc: s0, utc_at: s0 * 1000 + 4,
        place: { dcf77: 'Mainflingen, Germany', wwvb: 'Fort Collins, Colorado', pcsk225: 'Solec Kujawski, Poland' }[key], km: { dcf77: 430, wwvb: 1290, pcsk225: 440 }[key],
        last: { utc: s0, local: '2026-12-31 22:41:00', wday: 4, offset_min: NA ? 0 : 60 }, state: 'locked' };
      const nz = () => 5 * (Math.random() + Math.random() - 1);
      if (key === 'pcsk225') {
        const s3 = s0 - s0 % 3, time = (t) => ((BigInt((t - 946684800) / 3) << 7n | 64n) ^ (0x0A47554D2Bn & (1n << 37n) - 1n) | 5n << 37n).toString(16).padStart(10, '0');
        o.frames = first ? Array.from({ length: 10 }, (_, i) => { const t = s3 - 27 + 3 * i, hex = i % 3 === 1 ? '55557065150e9364643f806c' : '555560' + time(t) + '8e21c7a4'; return { n: i + 1, ok: i % 3 !== 1, fixed: false, utc: t, hex,
          v: Array.from({ length: 96 }, (_, k) => Math.round(((parseInt(hex[k >> 2], 16) >> (3 - (k & 3))) & 1 ? 95 : -95) + 3 * nz())) }; }) : [];
      } else {
        const from = first ? 0 : 38 + n++, upto = first ? 37 : 36;
        Object.assign(o, { kind: 'level', sec: 37, bits: B.slice(0, 38), was: NA ? B.slice(0, 8) + '0' + B.slice(9) : B.slice(0, 21) + '10000010' + B.slice(29) + '-', from_ms: -100, step_ms: 10, at_n: 37, at: now - 1200, secs: [] });
        for (let s = from; s <= upto; s++) o.secs.push({ n: s, s, b: B[s], v: Array.from({ length: 100 }, (_, i) => { const t = 10 * i - 95; return Math.round((t >= 0 && t < (NA ? { 0: 200, 1: 500, M: 800 }[B[s]] : B[s] === '1' ? 200 : 100) ? 15 : 100) + nz()); }) });
      }
      return Promise.resolve(new Response(JSON.stringify(o)));
    };
    Wf.listen('LF', ${{ dcf77: 77500, wwvb: 60000, pcsk225: 225000 }[key]}, 'TIME', '${key}'); }`);
  await p.until("document.querySelector('.time-pal') && !document.querySelector('.time-pal').hidden", 8000);
  await pause(2500);
};
// the NCDXF beacons, invented: four bands, each beacon up and down with the day, a pause, five off the air — the history,
// every band at once, each one's last turns (the map), and the detector's own view of a slot (the palette)
const BEACONS = `{
  const B = [['4U1UN', 'New York, United Nations', 'NA', 6600, 1], ['VE8AT', 'Inuvik, Canada', 'NA', 6700, 1], ['W6WX', 'Mt. Umunhum, California', 'NA', 9500, 0, -14], ['KH6RS', 'Maui, Hawaii', 'OC', 12200, 0, -19], ['ZL6B', 'Masterton, New Zealand', 'OC', 18200, 0, -12], ['VK6RBP', 'Rolystone, Australia', 'OC', 13400, 0, -15], ['JA2IGY', 'Mt. Asama, Japan', 'AS', 9100, 0, -10], ['RR9O', 'Novosibirsk, Russia', 'AS', 4500, 0, 2], ['VR2B', 'Hong Kong', 'AS', 8800, 1], ['4S7B', 'Colombo, Sri Lanka', 'AS', 7600, 0, -6], ['ZS6DN', 'Pretoria, South Africa', 'AF', 8600, 0, -11], ['5Z4B', 'Kimathi, Kenya', 'AF', 6000, 1], ['4X6TU', 'Tel Aviv, Israel', 'AS', 2500, 0, 10], ['OH2B', 'Lohja, Finland', 'EU', 1300, 0, -4], ['CS3B', 'Madeira, Portugal', 'AF', 3200, 0, 0], ['LU4AA', 'Buenos Aires, Argentina', 'SA', 11800, 0, -13], ['OA4B', 'Lima, Peru', 'SA', 11200, 0, -17], ['YV5B', 'Caracas, Venezuela', 'SA', 8600, 1]];
  const G = {'4U1UN': [40.77, -73.96, 299], 'VE8AT': [68.31, -133.46, 347], 'W6WX': [37.15, -121.88, 327], 'KH6RS': [20.77, -156.38, 351], 'ZL6B': [-41.06, 175.62, 65], 'VK6RBP': [-32.1, 116.04, 105], 'JA2IGY': [34.44, 136.79, 45], 'RR9O': [54.98, 82.88, 55], 'VR2B': [22.27, 114.12, 69], '4S7B': [6.9, 79.88, 105], 'ZS6DN': [-26.65, 27.96, 168], '5Z4B': [-1.1, 36.88, 153], '4X6TU': [32.06, 34.79, 132], 'OH2B': [60.31, 24.38, 23], 'CS3B': [32.81, -17.21, 247], 'LU4AA': [-34.6, -58.38, 235], 'OA4B': [-12.06, -76.96, 264], 'YV5B': [10.15, -66.88, 271]};
  const bands = [['20m', 14100, 9], ['17m', 18110, 7], ['15m', 21150, 4], ['10m', 28200, 0]].map(([band, khz, heard]) => ({ band, khz, on: band, heard, measured: 18 }));
  const ser = (b, k, q, lvl) => { const o = { st: '', snr: [], dash: '', heard: [], n: [], ...(lvl ? { lvl: [] } : {}) }, per = Math.max(1, Math.round(q.step / 180));
    for (let i = 0; i < q.n; i++) { const t = q.t0 + i * q.step, h = (t % 86400) / 3600, z = 2 * Math.sin(t / 2900 + b[3]) + 3 * ((Math.sin(127.1 * i + 31 * k + b[3]) * 43758.5) % 1);
      const s = b[4] ? -99 : b[5] - 4 * k + 11 * Math.cos(((h - 12 + b[3] / 2500) * Math.PI) / 9) - 4 + z, hd = Math.max(0, Math.min(per, Math.round(per * (s + 24) / 8))), no = i > q.n * 0.42 && i < q.n * 0.47;
      o.n.push(no ? 0 : per); o.heard.push(no ? 0 : hd); o.st += no ? '.' : hd ? 'h' : '-'; o.snr.push(no || !hd ? null : +s.toFixed(1)); o.dash += no || !hd ? 0 : s > 8 ? 4 : s > 0 ? 3 : s > -10 ? 2 : 1; if (lvl) o.lvl.push(no || !hd ? null : Math.round(s - 103)); }
    return o; };
  const real = getJSON;
  getJSON = async (u, ...a) => {
    if (!u.startsWith('api/ncdxf')) { const d = await real(u, ...a); if (u === 'status.json') Object.assign(d, { ncdxf: { on: true, bands }, fs_dbm: 4 }); return d; }
    const p = new URLSearchParams(u.split('?')[1]), q = { t0: +p.get('t0'), step: +p.get('step'), n: +p.get('n') }, k = bands.findIndex((b) => b.band === p.get('band')), c = B.find((b) => b[0] === p.get('call'));
    const base = (b, i) => ({ call: b[0], place: b[1], cont: b[2], at: ((i + Math.max(0, k)) % 18) * 10, off: !!window.BEACON_LIST && !!b[4], km: b[3], az: G[b[0]][2] });
    if (p.get('now')) return nowJson(null);
    // the four powers out of a beacon's SNR: each dash 10 dB under the one before, lost under -25
    const watts = (o) => [0, 1, 2, 3].map((w) => ({ snr: o.snr.map((v) => (v == null || v - 10 * w < -25 ? null : +(v - 10 * w + 1.5 * Math.sin(v * 7 + w)).toFixed(1))), ...(q.step > 180 ? { heard: o.heard.map((n, i) => (o.snr[i] == null ? 0 : Math.max(0, Math.round(n * Math.min(1, (o.snr[i] - 10 * w + 27) / 8))))) } : {}) }));
    const IDX = { '20m': 0, '17m': 1, '15m': 2, '12m': 3, '10m': 4 };
    const every = (b) => { const a = bands.map((x, j) => ser(b, j, q)), o = { st: '', snr: [], dash: '', heard: [], n: [], best: '', on: '' };
      for (let i = 0; i < q.n; i++) { const h = a.map((x, j) => [x.snr[i], j]).filter((x) => x[0] != null).sort((x, y) => y[0] - x[0]), x = a[h.length ? h[0][1] : 0];
        o.st += x.st[i]; o.snr.push(x.snr[i]); o.dash += x.dash[i]; o.heard.push(x.heard[i]); o.n.push(x.n[i]); o.best += h.length ? IDX[bands[h[0][1]].band] : '.'; o.on += h.reduce((m, y) => m | 1 << IDX[bands[y[1]].band], 0).toString(32); }
      return o; };
    const all = p.get('band') === 'all', of = (b) => (all ? every(b) : ser(b, k, q));
    return { on: true, bands, band: all ? 'all' : bands[k].band, t0: q.t0, step_s: q.step, n: q.n, beacons: B.map((b, i) => ({ ...base(b, i), ...of(b) })),
      ...(c ? { one: { call: c[0], bands: Object.fromEntries(bands.map((b, i) => [b.band, ser(c, i, q, true)])), watts: watts(of(c)) } } : {}) };
  };
  // what every beacon's last turn gave, as the map and the palette ask for it
  const IDX = ['20m', '17m', '15m', '12m', '10m'], dbs = (i, k) => (B[i][4] ? -99 : Math.round(10 * (B[i][5] + 8 - 5 * k + 4 * Math.sin(i * 5 + k))) / 10);
  const wats = (v) => [0, 1, 2, 3].map((w) => +(v - 10 * w + 1.2 * Math.sin(v + 2 * w)).toFixed(1)).filter((x) => x > -25.5);
  const nowJson = () => ({ on: true, now: Date.now(), bands, seq: Math.floor(Date.now() / 10000), beacons: B.map((b, i) => ({ call: b[0], place: b[1], cont: b[2], off: !!window.BEACON_LIST && !!b[4], km: b[3], az: G[b[0]][2], lat: G[b[0]][0], lon: G[b[0]][1],
    on: Object.fromEntries(bands.map((x, k) => { const t = Math.floor(Date.now() / 1000), v = dbs(i, k), h = v > -24, was = !h && v > -28; return [x.band, { st: h ? 'h' : '-', at: t - 60, ...(h || was ? { heard: h ? t - 60 : t - 1500, snr: h ? v : -23, w: wats(h ? v : -23) } : {}) }]; })) })) });
  const MORSE = { A: '.-', B: '-...', C: '-.-.', D: '-..', E: '.', F: '..-.', G: '--.', H: '....', I: '..', J: '.---', K: '-.-', L: '.-..', M: '--', N: '-.', O: '---', P: '.--.', Q: '--.-', R: '.-.', S: '...', T: '-', U: '..-', V: '...-', W: '.--', X: '-..-', Y: '-.--', Z: '--..', 0: '-----', 1: '.----', 2: '..---', 3: '...--', 4: '....-', 5: '.....', 6: '-....', 7: '--...', 8: '---..', 9: '----.' };
  const marks = (call) => { const o = []; let t = 0; for (const c of call) { for (const m of MORSE[c]) { const l = m === '-' ? 162 : 54; o.push([t, t + l]); t += l + 54; } t += 108; } t += 216; for (let k = 0; k < 4; k++) { o.push([t, t + 1000]); t += 1162; } return o; };
  const key = (c) => marks(c).slice(0, -4).flatMap(([a, b]) => Array.from({ length: (b - a) / 54 }, (_, k) => Math.round(a / 54) + k));
  const like = (a, b) => { const x = new Set(key(a)), y = key(b); return (2 * y.filter((v) => x.has(v)).length) / (x.size + y.length); };
  const noise = (t) => 4 * Math.sin(t * 0.91) * Math.cos(t * 0.37) - 1 - 3 * (((Math.sin(t * 12.9) * 43758.5) % 1 + 1) % 1);
  const trace = (i, v, from, to, t0) => { const m = marks(B[i][0]), n = m.length, o = []; for (let t = from; t < to; t += 27) { const q = m.findIndex(([a, b]) => t - t0 >= a - 14 && t - t0 < b - 14), w = q < 0 ? -99 : v + 21 - (q >= n - 4 ? 10 * (q - n + 4) : 0); o.push(Math.round(10 * Math.log10(10 ** (w / 10) + 10 ** (noise(t) / 10)))); } return o; };
  const rf = window.fetch, MUTE = !!window.BEACON_LOST;
  window.fetch = (u, ...a) => {
    const m = /^api\\/ncdxf\\?scope=(\\w+)&since=(-?\\d+)/.exec(String(u));
    if (!m) return rf(u, ...a);
    const k = Math.max(0, bands.findIndex((b) => b.band === m[1])), sl = Math.floor(Date.now() / 10000), at = (s) => (((s - IDX.indexOf(m[1])) % 18) + 18) % 18, j = nowJson();
    const i = at(sl), p = at(sl - 1), ms = Date.now() - sl * 10000, vi = dbs(i, k), v0 = dbs(p, k), v = MUTE ? -99 : v0 < -20 ? -3.4 : v0, st = MUTE ? '-' : 'h', t0 = 60 + B[p][3] / 290, hz = 0.4 * Math.sin(p * 3) + 1.1, w = wats(v);
    const keys = B.map((b, q) => +(q === p ? (MUTE ? 0.11 : 0.91) : Math.max(0, like(B[p][0], b[0]) - 0.35) * (MUTE ? 0.3 : 0.9)).toFixed(2));
    const o = { ...j, band: m[1], khz: bands[k].khz, maybe: 8, heard: 14, wide: 20, key: 0.3,
      live: { utc: sl * 10, call: B[i][0], known: true, marks: marks(B[i][0]), hz, t_ms: 60 + B[i][3] / 290, from_ms: -189, step_ms: 27, v: trace(i, vi, -189, ms - 300, 60 + B[i][3] / 290) },
      last: { utc: sl * 10 - 10, call: B[p][0], st, wide: false, long: false, marks: marks(B[p][0]), score: MUTE ? 3.1 : +(70 + 2.4 * v).toFixed(1), match: keys[p], rival: Math.max(...keys.filter((_, q) => q !== p)), hz, ppm: +(hz / bands[k].khz * 1000).toFixed(3), t_ms: t0, snr: MUTE ? null : v,
        a: MUTE ? null : v - 1.2, b: MUTE ? null : v - 4.6, noise: -142.3, dashes: w.length, w: [0, 1, 2, 3].map((q) => w[q] ?? null), w_min: -25.5, look: { hz, pm_hz: 1.5, t_ms: t0, pm_ms: 40 },
        trace: { from_ms: -200, step_ms: 27, v: trace(p, v, -200, 9300, t0) }, by_hz: { from: hz - 3.2, step: 0.2, v: Array.from({ length: 33 }, (_, q) => +Math.max(0.2, (MUTE ? 2 : (70 + 2.4 * v) * Math.exp(-(((q - 16) * 0.2) ** 2) / 0.18)) + 1.2 + Math.sin(q * 2.2)).toFixed(1)) }, keys } };
    if (Number(m[2]) === o.seq) delete o.beacons;
    return Promise.resolve(new Response(JSON.stringify(o)));
  };
}`;
const BEACON_PAL = "document.querySelectorAll('.ncdxf-pal .np-tab tbody tr').length === 18 && document.querySelectorAll('.ncdxf-pal .tp-fields > div').length > 5";
const beaconPal = (first) => async (p) => {
  await p.eval(first + BEACONS);
  await pause(2500);
  await tab('waterfall')(p);
  await p.until("document.querySelector('#wf-ncdxfp') && !document.querySelector('#wf-ncdxfp').hidden", 8000);
  await p.eval("Wf.listen('17m', 18110000, 'NCDXF')");
  await p.until("document.querySelector('.ncdxf-pal') && !document.querySelector('.ncdxf-pal').hidden", 8000);
  await p.until("Date.now() % 10000 > 5500 && Date.now() % 10000 < 7000", 12000);
};
export const VIEWS = {
  desktop: { w: 1440, h: 900 },
  wide: { w: 1920, h: 1080 },
  low: { w: 1920, h: 440 },
  tablet: { w: 820, h: 1180, touch: true },
  mobile: { w: 390, h: 844, touch: true },
};
const MAIN = ['desktop', 'tablet', 'mobile'];
export const SCENES = {
  // the top bar with the averaged long-wave time and two MQTT values: the most it ever holds
  'bar-clock': { views: [...MAIN, 'wide', 'low'], ready: "!document.querySelector('#hdr-clock').hidden && document.querySelectorAll('.hdr-mqtt').length === 2 && document.querySelector('#dxc table')", wait: 500,
    run: async (p) => { await p.eval(`{ const real = getJSON; getJSON = async (u, ...a) => { const d = await real(u, ...a);
      if (u === 'status.json') Object.assign(d, { lf_clock: { utc_ms: Date.now() - 2.31, hold: false, minutes: 20, best: 'dcf77p' },
        mqtt: { up: true, values: [{ value: '21.5', prefix: 'SHACK', suffix: '°C', age_s: 4 }, { value: '4.2', prefix: 'ATTIC', suffix: '°C', age_s: 9 }] } });
      return d; }; }`); await pause(2500); } },
  status: { views: [...MAIN, 'wide', 'low'], ready: "document.querySelectorAll('#ladder tr').length > 4 && document.querySelector('#dxc table')" },
  // … a contest's crowd on its map
  'status-crowd': { views: [...MAIN, 'wide', 'low'], path: '/?crowd', store: { skdxc: '{"age":5,"v":8}', skwatch: '{"calls":["OK9QQQ"]}' }, ready: "document.querySelectorAll('#dxc tbody tr').length > 50", wait: 1200 },
  'status-crowd-near': { views: ['desktop', 'mobile'], path: '/?crowd', store: { skdxc: '{"age":5,"v":8}', skmap: '{"zoom":2600,"v":4}', skwatch: '{"calls":["OK9QQQ"]}' }, ready: "document.querySelectorAll('#dxc tbody tr').length > 50", wait: 1200 },
  'status-crowd-tip': { views: ['desktop'], path: '/?crowd', store: { skdxc: '{"age":5,"v":8}' }, ready: "/room for/.test(document.querySelector('#skmap .map-read').textContent)", wait: 300,
    run: async (p) => { await p.until("document.querySelectorAll('#dxc tbody tr').length > 50"); await p.eval("{ const c = document.querySelector('#skmap canvas'), r = c.getBoundingClientRect(), t = document.querySelector('#skmap .map-read'); find: for (let y = 4; y < r.height; y += 6) for (let x = 4; x < r.width; x += 8) { c.dispatchEvent(new MouseEvent('mousemove', { clientX: r.left + x, clientY: r.top + y })); if (/room for/.test(t.textContent)) break find; } }"); } },
  visitor: { views: MAIN, viewer: 'lan', store: { skwhat: null, skhints: null }, ready: "document.querySelectorAll('#ladder tr').length > 4", wait: 1500 },
  stats: { views: MAIN, full: true, run: tab('stats'), ready: "document.querySelector('#chart-spots svg')", wait: 1500 },
  // Statistics → NCDXF beacons: a day of a band, one beacon's lines under it
  'stats-beacons': { views: MAIN, store: { skncdxf: '{"band":"20m","call":"4X6TU","view":"snr"}' }, ready: "document.querySelector('#chart-ncdxf svg') && document.querySelector('#chart-ncdxf-one svg')", wait: 500,
    run: async (p) => { await p.eval(BEACONS); await pause(2500); await tab('stats')(p); await p.until("document.querySelector('#chart-ncdxf-one svg')", 15000); await p.eval("document.querySelector('#card-ncdxf').scrollIntoView()"); } },
  // … a week of it: a bucket holds many of its turns; the tip over one; NCDXF's list fetched
  'stats-beacons-week': { views: MAIN, store: { skncdxf: '{"band":"17m","call":"RR9O","view":"lvl"}' }, ready: "document.querySelector('#chart-ncdxf svg') && document.querySelector('#chart-ncdxf .tip') && !document.querySelector('#chart-ncdxf').classList.contains('loading')", wait: 500,
    run: async (p) => { await p.eval('window.BEACON_LIST = true;' + BEACONS); await pause(2500); await tab('stats')(p); await p.until("document.querySelector('#chart-ncdxf svg')", 15000); await p.eval("document.querySelector('#range [data-h=\"168\"]').click()"); await pause(2500);
      await p.eval("{ document.querySelector('#card-ncdxf').scrollIntoView(); const s = document.querySelector('#chart-ncdxf svg'), r = s.getBoundingClientRect(), h = s.querySelector('rect[fill=transparent]'); h.dispatchEvent(new PointerEvent('pointermove', { bubbles: true, clientX: r.left + r.width * 0.3, clientY: r.top + 16 + 16 * 8.5 })); }"); } },
  // … every band at once: each beacon on its best one
  'stats-beacons-all': { views: MAIN, store: { skncdxf: '{"band":"all","call":"CS3B","view":"snr"}' }, ready: "document.querySelector('#chart-ncdxf svg') && document.querySelector('#chart-ncdxf-pw svg') && !document.querySelector('#chart-ncdxf').classList.contains('loading')", wait: 500,
    run: async (p) => { await p.eval(BEACONS); await pause(2500); await tab('stats')(p); await p.until("document.querySelector('#chart-ncdxf-pw svg')", 15000); await p.eval("document.querySelector('#card-ncdxf').scrollIntoView()"); } },
  // the beacons on Status' map, one of them under the mouse
  'status-beacons': { views: [...MAIN, 'wide', 'low'], store: { skmap: '{"zoom":20000,"v":4}' }, ready: "!document.querySelector('.map-bar [data-o=ncdxf]').hidden && document.querySelectorAll('#ladder tr').length > 4", wait: 1500,
    run: async (p) => { await p.eval(BEACONS); await pause(6000); } },
  'status-beacons-tip': { views: ['desktop', 'mobile'], store: { skmap: '{"zoom":20000,"v":4}' }, ready: "/NCDXF beacon/.test(document.querySelector('#skmap .map-read').textContent)", wait: 300,
    run: async (p) => { await p.eval(BEACONS); await pause(6000); await p.eval("{ const c = document.querySelector('#skmap canvas'), r = c.getBoundingClientRect(), t = document.querySelector('#skmap .map-read'); find: for (let y = 4; y < r.height; y += 5) for (let x = 4; x < r.width; x += 5) { c.dispatchEvent(new MouseEvent('mousemove', { clientX: r.left + x, clientY: r.top + y })); if (/CS3B/.test(t.textContent)) break find; } }"); } },
  // the palette NCDXF: the slot running, the one before, the four powers
  'ncdxf-pal': { views: MAIN, run: beaconPal(''), ready: BEACON_PAL, wait: 500 },
  'ncdxf-pal-lost': { views: ['desktop', 'mobile'], run: beaconPal('window.BEACON_LOST = true;'), ready: BEACON_PAL, wait: 500 },
  // … its lower half: where and whose, the fields, every beacon on every band
  'ncdxf-pal-more': { views: MAIN, run: async (p) => { await beaconPal('')(p); await p.eval("document.querySelector('.ncdxf-pal .np-two').scrollIntoView()"); }, ready: BEACON_PAL, wait: 500 },
  // Statistics → Red Pitaya, the board's tiles: its reader fell behind once
  'stats-board': { views: MAIN, ready: "document.querySelectorAll('#rp-tiles .tile').length > 5", wait: 300,
    run: async (p) => {
      await tab('stats')(p); await p.until("document.querySelector('#chart-spots svg')");
      await p.eval(`{
        const r = { managed: true, board: 'STEM_122-16SDR_v1.1', firmware: 'ionospotter-rp 0.14', bitstream: 'skrf', bit_version: '0.9', slots: 24, peak_in1: 2100, peak_in2: 900, clips: 0,
          fpga_c: 61, uptime_s: 410000, rp_load: 1.2, watchdog: 'armed', watchdog_reset: true, overruns: 1, lag_ms: 11.4, lag_max_ms: 301.2, ring_ms: 248,
          ips: [{ host: '192.0.2.21', streaming: false, mbps: 158.2, overflows: 0 }, { host: '192.0.2.71', streaming: false, overflows: 0 }] };
        const real = renderRp; renderRp = (x, g) => { status.redpitaya = r; real(x, g); };
        document.querySelector('nav [data-tab="stats"]').click(); }`);
      await p.until("document.querySelectorAll('#rp-tiles .tile').length > 5", 15000);
      await p.eval("document.querySelector('#card-rp').scrollIntoView()");
    } },
  search: { views: MAIN, full: true, ready: "document.querySelector('#dbs-form') && !document.querySelector('#dbs').hidden",
    run: async (p) => { await p.until("!document.querySelector('#dbs').hidden", 5000); await p.eval("document.querySelector('#dbs-call').value = 'OK1*'; document.querySelector('.dbs-go').click()"); await pause(1500); } },
  waterfall: { views: [...MAIN, 'wide'], run: async (p) => { await tab('waterfall')(p); await pause(4000); } },
  palette: { views: ['desktop', 'tablet', 'mobile'], run: async (p) => { await tab('waterfall')(p); await pause(1500); await p.eval("document.querySelector('#wf-cw').click()"); await pause(2500); } },
  // the RTTY palette: the decoders' columns over the merge, as high as the waterfall
  rtty: { views: MAIN, run: async (p) => { await tab('waterfall')(p); await pause(1500); await p.eval("document.querySelector('#wf-rtty').click()"); await pause(2500); } },
  // the long-wave time signals: the clocks, how far apart they are over a day (station.sh's are invented), the codes
  time: { views: [...MAIN, 'low'], full: true, ready: "document.querySelectorAll('#time-hist svg').length > 5 && document.querySelectorAll('#time-now tbody tr').length === 7", wait: 800,
    run: async (p) => {
      await p.until("document.querySelector('#nav-time') && !document.querySelector('#nav-time').hidden", 8000);
      await p.eval(TIME_READ);
      await tab('time')(p); await p.until("document.querySelector('#time-hist svg')", 8000); await p.eval("document.querySelector('#time-range [data-h=\"24\"]').click()"); await pause(1500); } },
  // … RTZ not heard: at the tables' end, no plot and no code of it; as a visitor from outside, before anything is read, has the page: no NTP
  'time-none': { views: ['desktop'], full: true, ready: "document.querySelectorAll('#time-hist svg').length > 4 && !document.querySelector('#time-codes-no').hidden", wait: 800,
    run: async (p) => {
      await p.until("document.querySelector('#nav-time') && !document.querySelector('#nav-time').hidden", 8000);
      await p.eval('window.TIME_NONE = 1;');
      await p.eval(TIME_READ);
      await tab('time')(p); await p.until("document.querySelector('#time-hist svg')", 8000); await pause(800); } },
  // … no station measured for an hour: the large clock yellow, less sure
  'time-hold': { views: ['desktop', 'mobile'], full: true, ready: "document.querySelector('#time-clock.warn') && !document.querySelector('#time-sure').hidden", wait: 800,
    run: async (p) => {
      await p.until("document.querySelector('#nav-time') && !document.querySelector('#nav-time').hidden", 8000);
      await p.eval('window.TIME_HOLD = 1;');
      await p.eval(TIME_READ);
      await tab('time')(p); await p.until("document.querySelector('#time-hist svg')", 8000); await pause(800); } },
  // the palette TIME, its seconds drawn here from the codes' own rules: DCF77 half way through a minute, and PCSK225's frames
  'time-pal': { views: MAIN, run: timePal('dcf77'), ready: "document.querySelectorAll('.time-pal .tp-fields > div').length > 8", wait: 500 },
  'time-pal-frames': { views: ['desktop', 'mobile'], run: timePal('pcsk225'), ready: "document.querySelectorAll('.time-pal .tp-fields > div').length === 5", wait: 500 },
  // … WWVB, as a station in North America has it in MSF's place
  'time-pal-wwvb': { views: MAIN, run: timePal('wwvb'), ready: "document.querySelectorAll('.time-pal .tp-fields > div').length > 7", wait: 500 },
  // … its speaker on: the station heard
  'time-pal-sound': { views: MAIN, run: async (p) => { await timePal('dcf77')(p); await p.eval("document.querySelector('.time-pal .fp-snd').click()"); await pause(1500); },
    ready: "document.querySelectorAll('.time-pal .tp-fields > div').length > 8 && document.querySelector('.time-pal .fp-snd.on')", wait: 500 },
  // … a station in North America: one transmitter to read, the rest far
  'time-na': { views: MAIN, full: true, ready: "document.querySelectorAll('#time-hist svg').length >= 1", wait: 800,
    run: async (p) => {
      await p.until("document.querySelector('#nav-time') && !document.querySelector('#nav-time').hidden", 8000);
      await p.eval('window.TIME_NA = 1;');
      await p.eval(TIME_READ);
      await tab('time')(p); await p.until("document.querySelector('#time-hist svg')", 8000); await pause(800); } },
  // … on both antennas: the column antenna, the card that compares them, the signal as each hears it
  'time-ab': { views: MAIN, full: true, ready: "document.querySelectorAll('#time-hist svg').length > 5 && document.querySelectorAll('#time-ants-t tbody tr').length === 7", wait: 800,
    run: async (p) => {
      await p.until("document.querySelector('#nav-time') && !document.querySelector('#nav-time').hidden", 8000);
      await p.eval('window.TIME_AB = 1;');
      await p.eval(TIME_READ);
      await tab('time')(p); await p.until("document.querySelector('#time-hist svg')", 8000);
      await p.eval("document.querySelector('#time-range [data-h=\"24\"]').click(); document.querySelector('#time-what [data-w=\"cn0\"]').click()"); await pause(1500); } },
  'set-station': { views: MAIN, full: true, run: settings('station') },
  'set-receiver': { views: MAIN, full: true, run: settings('receiver') },
  // the card of a managed Red Pitaya (the mock station has none): one with an
  // agent whose update waits, the choices beside the bitstream, what start.sh said
  'set-board': { views: MAIN, ready: "document.querySelector('#rp-said:not([hidden])')", wait: 500,
    run: async (p) => {
      await settings('receiver')(p);
      await p.eval(`{
        const d = { ssh: true, agent_file: true, bit_file: true, bit_fast_file: true, agent_sha: 'b', bit_sha: 'c', host: '192.0.2.21', key: true, connected: true,
          need_password: false, host_key_changed: false, job: null, step: null, error: null, boards: (typeof status !== 'undefined' && status && status.boards) || [],
          board: { hw: 'STEM_122-16SDR_v1.1', alpine: '3.12.0', agent: 'ionospotter-rp 0.13', sel: '0x00,0x00', eth0: '192.0.2.21', mvl0: '192.0.2.71', fpga: 'ionospotter',
            sha_agent: 'a', sha_bit: 'c', key: '122-16', name: 'STEMlab 122.88-16 SDR', why: 'hw_rev', stock_app: 'sdr_receiver_hpsdr_122_88', backup: 'start.sh.pavel',
            start_sh: 'changed', boot_guard: '', second_ip: '1', key_only: '0', xdevcfg: true, installed: true, stock: false, needs_reboot: false },
          update: { state: 'waiting', from: '0.13', to: '0.14', why: 'the card\\'s start.sh is not as IonoSpotter wrote it — Install updates the agent, by your word' },
          status: { start_notes: 'the FPGA was loaded 2 times since the board started (ionospotter_rp_122_88.bit last)' }, ips: [] };
        const real = getJSON; getJSON = async (u, ...a) => (u === 'api/redpitaya' ? d : real(u, ...a));
        for (const [n, v] of [['radio.type', 'hpsdr-p1'], ['rp.stream', 'skrs']]) { const e = document.querySelector('[name="' + n + '"]'); e.value = v; e.dispatchEvent(new Event('change', { bubbles: true })); }
        const adv = document.querySelector('#adv-on, #set-adv'); if (adv && !adv.checked) adv.click();
        rp.d = d; rpRender(); document.querySelector('#rp-card').scrollIntoView(); }`);
      await pause(1500);
      await p.eval("rpRender(); document.querySelector('#rp-card').scrollIntoView()");
    } },
  // the fast receivers' tile over a bitstream without them: dimmed, nothing to change, and why
  'set-fastrx': { views: MAIN, ready: "document.querySelector('#fastrx-card.tile-na #fastrx-why:not([hidden])') && document.querySelector('[name=\"fastrx.enabled\"]').disabled", wait: 500,
    run: async (p) => {
      await settings('receiver')(p);
      await p.eval(`for (const [n, v] of [['radio.type', 'hpsdr-p1'], ['rp.stream', 'skrs']]) { const e = document.querySelector('[name="' + n + '"]'); e.value = v; e.dispatchEvent(new Event('change', { bubbles: true })); }`);
      await pause(800);
      await p.eval("document.querySelector('#fastrx-card').scrollIntoView({ block: 'center' })");
    } },
  'set-bands': { views: MAIN, full: true, ready: "document.querySelector('#band-rows tr')", run: settings('bands') },
  // the time signals' band on both antennas: its antenna's choice, no Φ in the board's diagram, no way of combining asked
  'set-lf-ab': { views: MAIN, ready: "document.querySelector('#band-rows tr[data-seg=LF] [data-k=input]').value === '12'", wait: 500,
    run: async (p) => {
      await settings('bands')(p);
      await p.until("document.querySelector('#band-rows tr[data-seg=LF] [data-k=input]')", 8000);
      await p.eval(`{
        for (const [n, v] of [['radio.type', 'hpsdr-p1'], ['rp.stream', 'skrs']]) { const e = document.querySelector('[name="' + n + '"]'); e.value = v; e.dispatchEvent(new Event('change', { bubbles: true })); }
        const e = document.querySelector('#band-rows tr[data-seg=LF] [data-k=input]'); e.value = '12'; e.dispatchEvent(new Event('change', { bubbles: true })); }`);
      await pause(500);
      await p.eval("document.querySelector('#band-rows tr[data-seg=LF]').scrollIntoView({ block: 'center' })");
    } },
  // more bands than a board of 8 slots holds: three sets of the band rotation, the contest's for the weekend
  'set-rotation': { views: MAIN, ready: "document.querySelectorAll('#rot-tab th.rot-s').length === 9", wait: 500,
    run: async (p) => {
      await settings('bands')(p);
      await p.until("document.querySelector('#band-rows tr[data-seg=\"20m\"] [data-k=on]')", 8000);
      await p.eval(`{
        const set = (n, v) => { const e = document.querySelector('[name="' + n + '"]'); if (e.type === 'checkbox') e.checked = v; else e.value = v; e.dispatchEvent(new Event('change', { bubbles: true })); };
        set('radio.type', 'hpsdr-p1'); set('rp.stream', 'skrs'); set('rp.board', 'trx-duo'); set('rotation.enabled', true);
        for (const n of ['LF', '60m', '30m', '12m']) { const e = document.querySelector('#band-rows tr[data-seg="' + n + '"] [data-k=on]'); if (e && !e.checked) e.click(); }
        document.querySelector('#rot-add').click();
        const s = rot.sets[2]; s.name = 'contest'; s.val = '00:00'; s.weekend = true;
        for (const b of readBands()) mxSet(b.name, (m) => { m.rot = [...m.rot.filter((x) => x !== s.id), ...(/^(160|80|40|20|15|10)m$/.test(b.name) ? [s.id] : [])]; });
        drawBands(readBands()); }`);
      await pause(500);
      await p.eval("document.querySelector('#rot-card').scrollIntoView()");
    } },
  // … its tile of the NCDXF beacons, beside OHF's long one
  'set-beacons': { views: MAIN, ready: "/^(Measured|Not)/.test(document.querySelector('#ncdxf-note').textContent)", wait: 300,
    run: async (p) => { await p.eval(BEACONS); await settings('decoders')(p); await pause(2500); await p.eval("wsprShow(); document.querySelector('#ncdxf-note').closest('fieldset').scrollIntoView({ block: 'center' })"); } },
  'set-decoders': { views: MAIN, full: true, run: settings('decoders') },
  // station.sh runs the test signal, which goes nowhere (synthetic_mute): the form as a Red Pitaya's here, the test signal's beside it
  'set-spots': { views: MAIN, full: true, run: async (p) => { await settings('spots')(p); await p.eval("document.querySelector('[name=\"radio.type\"]').value = 'hpsdr-p1'; drawRoutes(); inlineWarn()"); await pause(300); } },
  // a setting looked for by a piece of its name, then the one it led to (an advanced one, on another tab)
  'set-find': { views: MAIN, ready: "document.querySelector('#set-found:not([hidden]) [role=option]')", wait: 300,
    run: async (p) => { await settings('station')(p); await p.eval("{ const i = document.querySelector('#set-find'); i.focus(); i.value = 'addr'; i.dispatchEvent(new Event('input')); }"); } },
  'set-found': { views: MAIN, ready: "document.querySelector('.sf-lit')", wait: 300,
    run: async (p) => { await settings('station')(p); await p.eval("{ const i = document.querySelector('#set-find'); i.focus(); i.value = 'upload cap'; i.dispatchEvent(new Event('input')); document.querySelector('#set-found [role=option]').click(); }"); } },
  'set-spots-mock': { views: MAIN, full: true, run: settings('spots') },
  'set-visitors': { views: MAIN, full: true, run: settings('visitors') },
  'set-system': { views: MAIN, full: true, run: settings('system') },
  // … the NTP server refused its port: the command that gives the right, for a user's service and for a system one
  ...Object.fromEntries([['set-ntp', 'echo net.ipv4.ip_unprivileged_port_start=123 | sudo tee /etc/sysctl.d/60-ionospotter-ntp.conf && sudo sysctl -p /etc/sysctl.d/60-ionospotter-ntp.conf'],
    ['set-ntp-unit', "sudo mkdir -p /etc/systemd/system/ionospotter.service.d && printf '[Service]\\\\nCapabilityBoundingSet=CAP_NET_BIND_SERVICE\\\\nAmbientCapabilities=CAP_NET_BIND_SERVICE\\\\n' | sudo tee /etc/systemd/system/ionospotter.service.d/ntp.conf >/dev/null && sudo systemctl daemon-reload && sudo systemctl restart ionospotter.service"]]
    .map(([k, cmd]) => [k, { views: k === 'set-ntp' ? MAIN : ['desktop'], full: true, ready: "document.querySelector('#ntp-state [data-copy]')", wait: 400, run: async (p) => {
      await p.eval(`{ const real = getJSON; getJSON = async (u, ...a) => { const d = await real(u, ...a);
        if (u === 'status.json') Object.assign(d, { ntp_grant: \`${cmd}\`, ntp: { on: true, port: 123, up: false, why: 'UDP port 123 needs a right this service does not have', this_pc: false, synced: false, clients: 0, asked: 0, refused: 0 } });
        return d; }; }`);
      await settings('system')(p); } }])),
  // a setting changed: the bar over every page, then the list of what is saved
  unsaved: { views: MAIN, run: async (p) => { await settings('station')(p); await change(p); } },
  saving: { views: MAIN, run: async (p) => { await settings('station')(p); await change(p); await p.eval("document.querySelector('#settings .actions .primary').click()"); await pause(500); } },
  // a band's conditions, out of its row in the ladder
  conditions: { views: MAIN, run: async (p) => { await p.until("document.querySelector('#ladder button[data-prop]')"); await p.eval("document.querySelector('#ladder button[data-prop]').click()"); await p.until("document.querySelector('#prop-body svg')", 5000); await pause(300); } },
  // … learned, with the beacons among its modes (invented: 24 openings of 20m)
  'conditions-beacons': { views: MAIN, ready: "document.querySelectorAll('#prop-body .pc-tab tr').length > 4", wait: 300,
    run: async (p) => { await p.eval(`{ const real = getJSON; getJSON = async (u, ...a) => { if (!u.startsWith('api/prop')) return real(u, ...a);
      const d0 = Math.floor(Date.now() / 86400000) * 86400 + 17 * 3600 - 86400, w = (i, k) => 50 + 26 * Math.sin(i * 0.9 + k) + 14 * Math.sin(i * 2.3 + 2 * k);
      const mode = (i, k, calls, snr, km, dxcc, wt, act) => ({ idx: w(i, k), raw: w(i, k), w: wt, calls, snr, km, dxcc, act, on: 600, spots: calls * 5, partial: false });
      const sessions = Array.from({ length: 24 }, (_, i) => ({ t: d0 - (23 - i) * 86400, idx: i < 5 ? null : w(i, 0.5), raw: w(i, 0.5), partial: false, contest: false,
        modes: { CW: mode(i, 0, 212, 14.2, 2100, 48, 0.91, 590), FT8: mode(i, 0.4, 804, -8.1, 3400, 71, 0.97, 600), RTTY: mode(i, 1, 9, 11, 1500, 6, 0.31, 40), NCDXF: mode(i, 0.7, 8, -6.4, 7600, 0, 0.8, 212) } }));
      const ty = (calls, snr, km, dxcc, act) => ({ calls, snr, km, dxcc, act });
      return { band: '20m', night: false, next: d0 + 86400, sessions, typical: { CW: ty(188, 13.6, 2000, 44, 0.97), FT8: ty(760, -8.8, 3200, 66, 1), RTTY: ty(8, 10.4, 1500, 5, 0.06), NCDXF: ty(7, -8, 7600, 0, 0.3) },
        now: { CW: { calls: 61, spots: 210, on: 120 }, FT8: { calls: 302, spots: 900, on: 120 }, NCDXF: { calls: 5, spots: 90, on: 120 } } }; }; }`);
      await p.until("document.querySelector('#ladder button[data-prop]')"); await p.eval("document.querySelector('#ladder button[data-prop=\"20m\"]').click()"); await p.until("document.querySelector('#prop-body svg')", 5000); } },
  log: { views: MAIN, run: settings('log') },
  // … a hub's: the buttons over it pick this PC or a worker
  'log-hub': { views: MAIN, ready: "document.querySelector('#log-src button')", run: async (p) => {
    await p.eval("{ const real = getJSON; getJSON = async (u, ...a) => { if (u.startsWith('api/log?worker=')) return real('api/log'); const d = await real(u, ...a); if (u === 'status.json') d.hub = { workers: [{ name: 'pc2', addr: '192.168.1.30', bands: [], assigned: 0, mbps: 0, dropped: 0, spots: 0 }] }; return d; }; }");
    await settings('log')(p); } },
  // Statistics → Passed on, the messages opened (station.sh's are invented)
  passed: { views: MAIN, ready: "document.querySelectorAll('#igate-msgs-t tr').length > 6", wait: 600,
    run: async (p) => { await tab('stats')(p); await p.until("document.querySelector('#chart-spots svg') && !document.querySelector('#card-igate').hidden"); await p.eval("document.querySelector('#igate-msgs').open = true"); await pause(800); await p.eval("document.querySelector('#card-igate').scrollIntoView()"); } },
  // the station's messages, out of the header; its × closes them (2026-12-28 it did not)
  inbox: { views: MAIN, ready: "document.querySelector('#inbox[open] .ib-msg')", wait: 300,
    run: async (p) => {
      await p.until("document.querySelector('#inbox-note') && !document.querySelector('#inbox-note').hidden");
      await p.eval("document.querySelector('#inbox-note').click()");
      await p.until("document.querySelector('#inbox[open] .ib-msg')");
      await p.eval("document.querySelector('#ib-close').click(); document.querySelector('#ohf-saved').showModal(); document.querySelector('#os-close').click()");
      if (await p.eval("document.querySelectorAll('dialog[open]').length")) throw new Error('a dialog its × does not close');
      await p.eval("document.querySelector('#inbox-note').click()");
    } },
  about: { views: MAIN, run: async (p) => { await p.eval("document.querySelector('#about-open').click()"); await pause(300); } },
  signin: { views: MAIN, viewer: 'lan', run: async (p) => { await p.eval(hold('#signin')); await pause(300); } },
  offline: { views: MAIN, viewer: 'lan', run: async (p) => { await p.eval(`${hold('#offline')} document.querySelector('#offline-why').textContent = 'The Red Pitaya does not answer.'`); await pause(300); } },
  access: { views: MAIN, viewer: 'lan', run: async (p) => { await p.eval(`${hold('#access')} document.querySelector('#access-head').textContent = 'Every place is taken'; document.querySelector('#access-why').textContent = 'Twenty visitors watch this station now.'`); await pause(300); } },
  wizard: { views: MAIN, run: async (p) => { await settings('station')(p); await p.eval("document.querySelector('#wz-open').click()"); await pause(500); } },
  // … its step 6, the receiver on the board: as a new spotter has it
  'wizard-stream': { views: MAIN, run: async (p) => { await settings('station')(p); await p.eval("document.querySelector('[name=\"feed.call\"]').value = ''; wzOpen(); document.querySelector('input[name=\"wz-src\"][value=\"hpsdr-p1\"]').checked = true; wzAt = WZ_STEPS.indexOf('stream'); wzShow()"); await pause(500); } },
  // the guide's step about the IonoSpotter Panorama: nothing chosen yet, then "share"
  'wizard-share': { views: MAIN, run: async (p) => { await settings('station')(p); await p.eval("pano.d.answer = null; wzOpen(); document.querySelector('input[name=\"wz-src\"][value=\"hpsdr-p1\"]').checked = true; wzAt = WZ_STEPS.indexOf('server'); wzShow()"); await pause(500); } },
  'wizard-shared': { views: MAIN, run: async (p) => { await settings('station')(p); await p.eval("pano.d.answer = null; wzOpen(); document.querySelector('input[name=\"wz-src\"][value=\"hpsdr-p1\"]').checked = true; wzAt = WZ_STEPS.indexOf('server'); document.querySelector('input[name=\"wz-srv\"][value=\"1\"]').click()"); await pause(300); await p.eval("document.querySelector('#wz-srv-note').scrollIntoView({ block: 'end' })"); await pause(300); } },
  // the same question on Status, for a station never asked (station.sh's has said no: taken back here), what goes out opened, and "share" at Save's list
  panorama: { views: [...MAIN, 'low'], ready: "document.querySelectorAll('#ladder tr').length > 4 && document.querySelector('#pano-ask:not([hidden])')", wait: 600,
    run: async (p) => { await p.until('pano.d'); await p.eval('panoTake({ ...pano.d, answer: null, ask: true })'); } },
  'panorama-more': { views: MAIN, ready: "document.querySelector('#pano-ask:not([hidden])')", wait: 300,
    run: async (p) => { await p.until('pano.d'); await p.eval('panoTake({ ...pano.d, answer: null, ask: true }); for (const x of document.querySelectorAll("#pano-ask details")) x.open = true'); } },
  'panorama-save': { views: MAIN, ready: "document.querySelector('#save-sum[open]')", wait: 300,
    run: async (p) => { await p.until('pano.d'); await p.eval('panoShare()'); } },
  'stats-visitor': { views: ['desktop'], viewer: 'lan', full: true, run: tab('stats'), ready: "document.querySelector('#chart-spots svg')", wait: 1500 },
  fastrx: { views: MAIN, path: '/rx.html', wait: 1500 },
  extractors: { views: MAIN, path: '/extractors.html', full: true, wait: 2000 },
  linkmap: { views: ['desktop', 'mobile'], path: '/linkmap.html', wait: 2000 },
  // the IonoSpotter Server's pages (web-server/), their data from fakeserver.mjs
  server: { views: [...MAIN, 'wide', 'low'], viewer: 'server', full: true, ready: "document.querySelector('#qth tbody tr')", wait: 1200 },
  // … filtered to one QTH beside the map: its paths on the map, its numbers in the modes' table
  'server-one': { views: MAIN, viewer: 'server', ready: "document.querySelector('#side li.hi')", wait: 600,
    run: async (p) => { await p.until("document.querySelector('#side li button')"); await p.eval("document.querySelector('#side li[data-st=\"W1TST\"] button').click()"); } },
  // … the azimuthal map: its centre asked for, then around it, then one QTH's paths on it
  'server-az-ask': { views: MAIN, viewer: 'server', ready: "document.querySelector('#az-ask:not([hidden])')", wait: 400,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("document.querySelector('[data-map=\"az\"]').click()"); } },
  'server-az': { views: [...MAIN, 'wide', 'low'], viewer: 'server', store: { skpmap: '{"az":true,"loc":"JN79"}' }, ready: "document.querySelector('#qth tbody tr') && document.querySelector('#azmap canvas')", wait: 1200 },
  // … a contest: four stations in Europe, more stations spotted around them than the map has room for
  'server-crowd': { views: [...MAIN, 'wide', 'low'], viewer: 'server', path: '/?crowd', store: { 'skdxc-server': '{"age":5,"v":8}', skwatch: '{"calls":["OK9QQQ"]}' }, ready: "document.querySelector('#qth tbody tr')", wait: 1200 },
  // … and Europe closer: more of them have a dot
  'server-crowd-near': { views: ['desktop', 'mobile'], viewer: 'server', path: '/?crowd', store: { 'skdxc-server': '{"age":5,"v":8}', skwatch: '{"calls":["OK9QQQ"]}' }, ready: "document.querySelector('#wm-bar [data-z=\"0\"]:not(.on)')", wait: 800,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("{ const c = document.querySelector('#worldmap canvas'), r = c.getBoundingClientRect(), k = Math.min(r.width / 360, r.height / 180); for (let i = 0; i < 4; i++) c.dispatchEvent(new WheelEvent('wheel', { ctrlKey: true, deltaY: -60, clientX: r.left + r.width / 2 + 4 * k, clientY: r.top + r.height / 2 - 64 * k, cancelable: true })); }"); } },
  // … the tip of a country's number
  'server-crowd-tip': { views: ['desktop', 'mobile'], viewer: 'server', path: '/?crowd', store: { 'skdxc-server': '{"age":5,"v":8}' }, ready: "/room for/.test(document.querySelector('#worldmap .map-read').textContent)", wait: 300,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("{ const c = document.querySelector('#worldmap canvas'), r = c.getBoundingClientRect(), t = document.querySelector('#worldmap .map-read'); find: for (let y = 4; y < r.height; y += 6) for (let x = 4; x < r.width; x += 8) { c.dispatchEvent(new PointerEvent('pointermove', { clientX: r.left + x, clientY: r.top + y })); if (/room for/.test(t.textContent)) break find; } }"); } },
  'server-az-crowd': { views: [...MAIN, 'wide', 'low'], viewer: 'server', path: '/?crowd', store: { 'skdxc-server': '{"age":5,"v":8}', skwatch: '{"calls":["OK9QQQ"]}', skpmap: '{"az":true,"loc":"JN79"}' }, ready: "document.querySelector('#qth tbody tr') && document.querySelector('#azmap canvas')", wait: 1200 },
  'server-az-one': { views: ['desktop'], viewer: 'server', store: { skpmap: '{"az":true,"loc":"FN42"}' }, ready: "document.querySelector('#side li.hi')", wait: 800,
    run: async (p) => { await p.until("document.querySelector('#side li')"); await p.eval("document.querySelector('#side li[data-st=\"DL0TST\"] button').click()"); } },
  // … its first look, the logo's card, About, the phone's More
  'server-hello': { views: MAIN, viewer: 'server', store: { skphello: null }, ready: "document.querySelector('#hello[open]')", wait: 500 },
  // before any data: who is watching
  'server-signin': { views: [...MAIN, 'low'], viewer: 'server', run: async (p) => { await p.eval(hold('#signin')); await pause(300); } },
  'server-brand': { views: MAIN, viewer: 'server', ready: "document.querySelector('#brand-card[open]')", wait: 400,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("document.querySelector('#brand').click()"); } },
  'server-about': { views: MAIN, viewer: 'server', ready: "document.querySelector('#about[open]')", wait: 400,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("document.querySelector('#about-open').click()"); } },
  // who is connected now (telnet N, OPs N in the top bar)
  'server-who': { views: MAIN, viewer: 'server', ready: "document.querySelector('#who[open] li')", wait: 400,
    run: async (p) => { await p.until("document.querySelector('#srv-strip [data-who]')"); await p.eval("document.querySelector('#srv-strip [data-who=\"ops\"]').click()"); } },
  'server-tour': { views: MAIN, viewer: 'server', ready: "document.querySelector('.tour:not([hidden])')", wait: 700,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("document.querySelector('#tour-open').click(); document.querySelector('.tour-next').click(); document.querySelector('.tour-next').click(); document.querySelector('.tour-next').click()"); } },
  // … a station's own pages in the server's frame, the message where one cannot be shown, its bands and decoders
  'server-st': { views: [...MAIN, 'low'], viewer: 'server', path: '/#st/OK1TST/status', ready: "document.querySelector('.st-frame.on')?.contentDocument.querySelectorAll('#ladder tr').length > 4", wait: 1500 },
  'server-st-stats': { views: MAIN, viewer: 'server', path: '/#st/OK1TST/stats', ready: "document.querySelector('.st-frame.on')?.contentDocument.querySelector('#chart-spots svg')", wait: 1500 },
  'server-st-wf': { views: MAIN, viewer: 'server', path: '/#st/OK1TST/waterfall', ready: "document.querySelector('.st-frame.on')", wait: 4000 },
  'server-st-time': { views: [...MAIN, 'low'], viewer: 'server', path: '/#st/OK1TST/time', ready: "document.querySelector('.st-frame.on')?.contentDocument.querySelectorAll('#time-hist svg').length > 5", wait: 1200,
    run: async (p) => {
      const st = "document.querySelector('.st-frame.on')?.contentDocument";
      await p.until(`${st}?.querySelector('#time-now tbody tr')`, 15000);
      await p.eval(`document.querySelector('.st-frame').contentWindow.eval(${JSON.stringify(`window.TIME_MS = true; ${TIME_READ}`)})`);
      await p.eval(`${st}.querySelector('#time-range [data-h="24"]').click()`); await pause(1500); } },
  'server-st-notime': { views: ['desktop'], viewer: 'server', path: '/#st/DL0TST/time', ready: "document.querySelector('#st-msg [data-home]')", wait: 400 },
  'server-st-no': { views: MAIN, viewer: 'server', path: '/#st/W1TST/stats', ready: "document.querySelector('#st-msg [data-home]')", wait: 400 },
  'server-info': { views: MAIN, viewer: 'server', ready: "document.querySelector('#st-dlg[open]')", wait: 400,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("document.querySelector('#qth button[data-info=\"OK1TST\"]').click()"); } },
  compare: { views: MAIN, viewer: 'server', full: true, path: '/#compare?st=OK1TST,DL0TST,G0TST&hours=168', ready: "document.querySelector('#cmp-out svg')", wait: 800 },
  // … its SNR by direction, in the window
  'compare-dir': { views: MAIN, viewer: 'server', path: '/#compare?st=OK1TST,DL0TST,G0TST&hours=168', ready: "document.querySelector('#cmp-dir svg')", wait: 600,
    run: async (p) => { await p.until("document.querySelector('#cmp-dir svg')"); await p.eval("document.querySelector('#cmp-dir').scrollIntoView()"); } },
  admin: { views: MAIN, viewer: 'server', full: true, path: '/admin.html', ready: "document.querySelector('#adm-st td')", wait: 500 },
};
// the browser as someone who has been here before: no first-visit tips, the picture folded
export const STORE = { skbanner: 'folded', skhints: 'eye,spk,age', skwhat: '1', skwfhint: '1', skadv: '0', skphello: '1' };
