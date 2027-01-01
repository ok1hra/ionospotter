// fakeserver.mjs — the answers of an IonoSpotter Server that is not there:
// server.mjs gives them to the server's page (web-server/), so it can be
// looked at without a server and its stations. The stations are invented, one
// in each part of the world; so are the spots, each heard by the stations it
// could be heard by — calls with a Q suffix (QAA … QZZ), which no country
// gives. With --data the spots are that station's, dealt out among them.
// Nothing here leaves this machine.
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
const ST = [
  { call: 'OK1TST', loc: 'JN79', name: 'mock north', wf: true, on: ['160m:CW', '80m:CW', '40m:CW', '40m:RTTY', '40m:JS8', '20m:CW', '20m:FT8', '20m:WSPR', '15m:CW'] },
  { call: 'OK2TST', loc: 'JN79', name: 'the same square', wf: false, on: ['80m:CW', '40m:CW', '20m:CW', '20m:RTTY'] },
  { call: 'DL0TST', loc: 'JO50', name: 'two phased verticals', wf: true, on: ['80m:CW', '40m:CW', '20m:CW', '20m:FT8', '20m:FT4', '10m:CW'] },
  { call: 'G0TST', loc: 'IO91', name: '', wf: false, on: ['40m:CW', '30m:CW', '20m:CW', '17m:CW'] },
  { call: 'W1TST', loc: 'FN42', name: 'east coast', wf: true, on: ['40m:CW', '20m:CW', '15m:CW', '10m:CW', '20m:FT8'] },
  { call: 'JA1TST', loc: 'PM95', name: 'a balcony', wf: true, on: ['20m:CW', '15m:CW', '15m:JTTY'] },
  { call: 'VK3TST', loc: 'QF22', name: 'summer', wf: false, on: ['40m:CW', '20m:CW', '20m:OHF'] },
];
const PFX = { EU: 'DL F I EA SP HA YO LZ SM OH LA OZ PA ON G GM EI UR UA3 9A S5 YU SV OE HB9 OM LY YL ES CT', NA: 'K1 K2 K3 K4 K5 K6 K7 K8 K9 K0 W1 W3 W4 W8 W9 VE3 VE7 XE CO KP4',
  SA: 'PY LU CE CX HC YV HK', AS: 'JA JH JR HL BY VU UA9 UN 4X A7 E2 YB', AF: 'ZS CN 5H 7X EA8 V5', OC: 'VK ZL KH6 FK 3D2 YB' };
const HOME = { OK: 'EU', DL: 'EU', G0: 'EU', W1: 'NA', JA: 'AS', VK: 'OC' };       // where each station is
const KHZ = { '160m': 1822, '80m': 3512, '40m': 7008, '30m': 10106, '20m': 14010, '17m': 18072, '15m': 21012, '10m': 28015 };
const DIAL = { FT8: 14074, FT4: 14080, WSPR: 14095.6, JS8: 7078, RTTY: 14085, JTTY: 21090, OHF: 14103 };
function invent(now) {
  const r = rnd(11), out = [], one = (l) => l[Math.floor(r() * l.length)], L = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ';
  for (let i = 0; i < 520; i++) {
    const cont = one(['EU', 'EU', 'EU', 'EU', 'EU', 'NA', 'NA', 'NA', 'AS', 'AS', 'SA', 'OC', 'AF']);
    const p = one(PFX[cont].split(' ')), call = `${p}${/\d$/.test(p) ? '' : Math.floor(r() * 10)}Q${one(L)}${one(L)}`;
    const [band, mode] = one(ST.flatMap((s) => s.on)).split(':'), age = Math.floor(1750 * r() * r());
    const digi = mode !== 'CW' && mode !== 'RTTY', khz = Math.round(10 * ((mode === 'CW' ? KHZ[band] : DIAL[mode] || KHZ[band]) + (digi ? 2 : 24) * r())) / 10;
    const nocq = mode === 'CW' && r() < 0.12;
    const reps = ST.filter((s) => s.on.includes(`${band}:${mode}`) && r() < (HOME[s.call.slice(0, 2)] === cont ? 0.85 : 0.3))
      .map((s, k) => ({ src: s.call, t: Math.round(now - age - k * 9 * r()), khz, snr: Math.round((digi ? -12 : 14) + 16 * r()), ...(mode === 'CW' ? { speed: 18 + Math.floor(16 * r()) } : {}),
                        ...(nocq ? { nocq } : {}) }));
    if (!reps.length) continue;
    out.push({ call, band, mode, ...reps[0], t: Math.max(...reps.map((x) => x.t)), n: reps.length, reporters: reps,
               ...(mode === 'FT8' || mode === 'FT4' ? { msg: `CQ ${call}` } : {}) });
  }
  return out.sort((a, b) => b.t - a.t);
}
// a contest's five minutes on CW as four stations in Europe hear them (a page opened with ?crowd): most of it from
// around them, more than the map has room for there. The same invented calls; OK9QQQ is one to watch.
export function contest(now, minutes = 5) {
  const r = rnd(23), out = [], L = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ', one = (l) => l[Math.floor(r() * l.length)], band = ['160m', '80m', '80m', '40m', '40m', '40m', '20m', '20m', '20m', '15m', '15m', '10m'];
  const many = [['DL', 75], ['UA', 44], ['I', 32], ['SP', 26], ['UR', 25], ['OK', 22], ['F', 18], ['G', 17], ['EA', 16], ['OH', 14], ['9A', 12], ['HA', 12], ['YU', 11], ['LY', 10], ['S5', 10], ['SM', 10], ['YO', 10], ['LZ', 10],
    ['PA', 10], ['ON', 8], ['OM', 8], ['EU', 7], ['ES', 6], ['YL', 5], ['HB9', 5], ['OZ', 5], ['OE', 4], ['LA', 4], ['SV', 4], ['CT', 4], ['GM', 3], ['EI', 3], ['E7', 3], ['UA2', 2], ['GW', 2], ['IS0', 2], ['Z3', 2], ['TA', 2], ['EA8', 2],
    ['9H', 1], ['LX', 1], ['TF', 1], ['K', 48], ['UA9', 16], ['JA', 13], ['VE', 7], ['PY', 6], ['4X', 3], ['BY', 3], ['UN', 3], ['LU', 3], ['VK', 2], ['VU', 1], ['HS', 1], ['CN', 1], ['D4', 1], ['ZS', 1], ['KH6', 1], ['PJ2', 1], ['P4', 1], ['KP4', 1], ['CX', 1], ['CE', 1], ['ZL', 1]];
  const far = new Set(many.slice(42).map(([p]) => p));
  for (const [p, n] of many) {
    for (let i = 0; i < n; i++) {
      const call = p === 'OK' && !i ? 'OK9QQQ' : `${p}${/\d$/.test(p) ? '' : Math.floor(r() * 10)}Q${one(L)}${one(L)}`, b = one(band), khz = Math.round(10 * (KHZ[b] + 60 * r())) / 10, age = 60 * minutes * r();
      const reps = ST.slice(0, 4).filter(() => r() < 0.6).map((s, k) => ({ src: s.call, t: Math.round(now - age - k * 5 * r()), khz, snr: Math.round((far.has(p) ? 4 : 10) + 28 * r() * r()), speed: 26 + Math.floor(10 * r()) }));
      if (reps.length) out.push({ call, band: b, mode: 'CW', ...reps[0], n: reps.length, reporters: reps });
    }
  }
  return out.sort((a, b) => b.t - a.t);
}
// how each station's bands are set, as /api/station says it (uplink_proto.h SkimUpBand); VK3TST is of before: none
const DIALS = { FT8: [1840, 3573, 7074, 10136, 14074, 18100, 21074, 28074], FT4: [3575, 7047.5, 14080, 21140, 28180], JS8: [3578, 7078, 14078, 21078, 28078],
  WSPR: [1836.6, 3568.6, 7038.6, 14095.6, 21094.6, 28124.6], JTTY: [3590, 7090, 14090, 21090], OHF: [7110, 14103, 14110, 21110] };
const EXT = { G0TST: 'gated', W1TST: 'learned-0.2o', JA1TST: 'strict-0.1' };           // DL0TST is of before: it does not say
// here before, not now: the newest first (clients.c)
const OFF = [{ call: 'PY2TST', loc: 'GG66', name: 'moving house', version: '0.20.2', ago: 5400 }, { call: 'ZL1TST', loc: 'RF73', name: '', version: '0.19.0', ago: 86400 * 9 }, { call: 'OK3TST', loc: '', name: '', version: '', ago: 86400 * 41 }];
function bandsOf(call) {
  const s = ST.find((x) => x.call === call);
  if (!s) return null;
  if (call === 'VK3TST') return { ok: true, call, bands: null };
  const by = new Map();
  for (const x of s.on) { const [b, m] = x.split(':'); if (!by.has(b)) by.set(b, []); by.get(b).push(m); }
  const lf = call === 'OK1TST' ? [{ band: 'LF', lo: 42000, hi: 234000, in: 1, modes: 'TIME=50000,60000,66667,77500,162000,225000', ext: '' }] : [];   // its time signals
  return { ok: true, call, bands: [...by].map(([band, on], i) => {
    const lo = Math.floor(KHZ[band] / 50) * 50, hi = lo + [96, 192][i % 2], inn = (d) => d.filter((x) => x >= lo && x < hi);
    const modes = [...on, ...(i % 3 === 0 && !on.includes('RTTY') ? ['RTTY'] : [])];          // one set, not decoding now
    return { band, lo: lo * 1000, hi: hi * 1000, in: 1 + (i % 3), modes: modes.map((m) => `${m}=${m === 'CW' ? 'cw-v4.1' : m === 'RTTY' ? 'rtty-deep' : (inn(DIALS[m]).length ? inn(DIALS[m]) : [KHZ[band] + 60]).map((k) => Math.round(k * 1000)).join(',')}`).join(' '),
      ...(call === 'DL0TST' ? {} : { ext: modes.map((m) => (m === 'CW' ? `CW=${EXT[call] || 'v2.1'}` : m === 'RTTY' ? 'RTTY=balanced' : '')).filter(Boolean).join(' ') }) };
  }).concat(lf) };
}
// the same numbers at every run
const rnd = (seed) => { let x = seed; return () => { x = (x * 1103515245 + 12345) % 2147483648; return x / 2147483648; }; };
let note = 'Mock server: a planned outage on Saturday, 08–10 UTC.';

export function answer(url, method, spots, crowd) {
  const u = new URL(url, 'http://x'), now = spots.now || Date.now() / 1000, r = rnd(7), p = u.pathname;
  if (p === '/api/spots') {
    if (crowd) return { now, locator: 'JN79', spots: contest(now) };
    if ((spots.spots || []).length < 100) return { now, locator: 'JN79', spots: invent(now) };   // the mock station has two
    const out = spots.spots.map((s) => {
      const heard = ST.filter((_, i) => r() < [0.8, 0.6, 0.5, 0.35, 0.15, 0.08, 0.05][i]);
      const reps = (heard.length ? heard : [ST[0]]).map((st) => ({ ...s, src: st.call, snr: Math.round((s.snr ?? 10) - 6 + 12 * r()), reporters: undefined }));
      return { ...s, src: reps[0].src, n: reps.length, reporters: reps };
    });
    return { now, locator: 'JN79', spots: out };
  }
  if (p === '/api/stations') {
    return { name: 'IonoSpotter Panorama', version: '0.0.0', now, telnet: 7, telnet_at: 'spots.example.org:7300', ops: 13, note,
      stations: (crowd ? ST.slice(0, 4) : ST).map((s, i) => ({ ...s, stats: s.wf && s.call !== 'W1TST', time: s.call === 'OK1TST', version: ['0.20.2', '0.20.2', '0.20.1', '0.19.0', '0.20.2', '0.18.12', '0.17.9'][i], since: Math.round(now - 86400 * i - 7000), spots30: 400 - 50 * i })),
      offline: OFF.map(({ ago, ...s }) => ({ ...s, last: Math.round(now - ago) })) };
  }
  if (p === '/api/online') {
    const c = ['W1TST', 'OK1TST', 'JA1TST/P', 'G0TST', 'DL0TST', 'OK2TST', 'VK3TST', 'EA8TST', 'F5TST', 'LU2TST', 'ZS6TST'];
    return { now, login: true, page: { n: c.length, nameless: 0, calls: c.map((x, i) => [x, Math.round(now - 300 - 9000 * i * i)]) },
      telnet: { n: 3, nameless: 4, calls: [['OK2TST', Math.round(now - 7000)], ['SM0TST', Math.round(now - 90000)], ['PY5TST/QRP', Math.round(now - 4e5)]] } };
  }
  if (p === '/api/station') return bandsOf(u.searchParams.get('call')) || { ok: false, error: 'this station is not online' };
  if (p === '/api/compare/stations') return { ok: true, stations: ST.map((s) => ({ call: s.call, first: now - 9e6, last: now - 60 })) };
  if (p === '/api/compare') {
    const to = now, from = now - 3600 * (Number(u.searchParams.get('hours')) || 24);
    const st = (u.searchParams.get('st') || '').split(',').filter(Boolean), share = [0.82, 0.64, 0.55, 0.4, 0.5, 0.6, 0.7, 0.3];
    const heard = (n) => st.map((_, i) => Math.round(n * Math.min(1, share[i] * (0.8 + 0.4 * r())))), could = (n) => st.map(() => n);
    const calls = [...new Set((spots.spots || []).map((s) => s.call))].slice(0, 400);
    return { ok: true, from, to, events: 1840, rows: 9120,
      stations: st.map((call, i) => ({ call, could: 1840, heard: Math.round(1840 * share[i]), alone: Math.round(300 * share[i] * r()) })),
      pairs: st.flatMap((_, a) => st.slice(a + 1).map((__, k) => ({ a, b: a + 1 + k, both: 700, a_only: 420, b_only: 210,
        dsnr: Array.from({ length: 31 }, (___, i) => Math.round(90 * Math.exp(-((i - 17) ** 2) / 18))) }))),
      bands: ['80m', '40m', '30m', '20m', '15m', '10m'].map((band) => ({ band, heard: heard(300), could: could(300) })),
      hours: Array.from({ length: 24 }, () => ({ heard: heard(80), could: could(80) })),
      calls: calls.map((c) => [c, 6, ...heard(6)]),
      ...(() => {                        // the SNR by direction: a lean of each country's own, the pairs' own in it
        const np = (st.length * (st.length - 1)) / 2, lean = (c, k) => 9 * Math.sin([...c.slice(0, 2)].reduce((a, x) => a * 31 + x.charCodeAt(0), 7) + k);
        const dir = invent(now).filter((s, i, l) => l.findIndex((x) => x.call === s.call && x.band === s.band) === i)
          .map((s) => [s.call, s.band, ...Array.from({ length: np }, (_, k) => (r() < 0.7 ? [k, 1 + Math.floor(12 * r() * r()), Math.round(10 * (lean(s.call, k) + 6 * (r() - 0.5))) / 10] : [])).flat()]).filter((x) => x.length > 2);
        return { dir_total: dir.length + 210, dir };
      })(),
      uniq: st.map((_, i) => {
        const rows = invent(now).filter((__, k) => k % st.length === i).slice(0, i === 2 ? 0 : 90)
          .map((s) => [s.call, s.band, s.mode, s.khz, s.snr, 1 + Math.floor(9 * r() * r()), Math.round(now - 86400 * 6 * r()), r() < 0.4 ? 1 : 0]).sort((a, b) => b[5] - a[5]);
        const by = new Map();
        for (const x of rows) by.set(x[1], (by.get(x[1]) || 0) + 1);
        return { n: rows.length + (i ? 0 : 412), calls: rows.filter((x) => !x[7]).length, bands: ['160m', '80m', '40m', '30m', '20m', '17m', '15m', '10m'].filter((b) => by.has(b)).map((b) => [b, by.get(b)]), rows };
      }) };
  }
  if (p === '/api/admin/state') {
    return { ok: true, manager: true, password: true, note: { on: !!note, text: note },
      server: { version: '0.0.0', stations: ST.map((s) => s.call), relay_viewers: 2, telnet_clients: 7, db_spots: 128400, db_intervals: 9210,
        update: { mode: 'auto', hour_utc: 3, latest: '0.0.0', newer: false, result: 'checked', prev: '' } } };
  }
  if (p === '/api/admin/clients') {
    return { ok: true, online: ST.slice(0, 3).map((s, i) => ({ call: s.call, name: s.name, since: now - 86400 * (i + 1), version: '0.0.0', spots: 4200 - 900 * i, dropped: i === 2 ? 14 : 0, wf: s.wf })),
      kept: ST.map((s, i) => ({ call: s.call, fingerprint: `mock ${1000 + i} ${2000 + i} ${3000 + i}`, first: now - 9e6, blocked: false })) };
  }
  if (p === '/api/admin/access') {      // addresses of the documentation range (RFC 5737)
    return { ok: true, day: '2026-01-02', days: ['2026-01-01', '2026-01-02'],
      lines: Array.from({ length: 24 }, (_, i) => [now - 600 * (24 - i), `192.0.2.${10 + (i % 5)}`, 'GET', ['/', '/api/spots', '/rx/OK1TST/', '/api/compare'][i % 4], i % 9 ? 200 : 404, 'Mozilla/5.0 (X11; Linux x86_64)', ['', 'G0TST', 'W1TST'][i % 3]]) };
  }
  if (p === '/api/visitor') return { login: true, free: false, need: false, call: 'OK1TST' };
  if (p === '/api/admin/visitors') {
    const at = (s) => new Date((now - s) * 1000).toISOString().slice(0, 19) + 'Z', c = ['W1TST', 'G0TST', 'OK2TST', 'JA1TST/P', 'DL0TST'];
    const v = (i, ago) => ({ start: at(ago), end: at(ago - 700), secs: `${(i * 977) % 7300}`, call: c[i % 5], addr: i % 7 === 3 ? '2001:db8:4a2:91f0:1c2d:3e4f:5a6b:7c8d' : `192.0.2.${10 + (i % 5)}`, fwd: '', freqs: i % 3 ? '' : 'wf:OK1TST=1260,wf:DL0TST=35' });
    return { ok: true, open: [v(0, 500), v(3, 4100)], visits: Array.from({ length: 30 }, (_, i) => v(i + 1, 9000 + 3300 * i)), top: [],
      failed: [{ time: at(800), addr: '198.51.100.7', fwd: '', typed: 'hello', why: 'a callsign has a digit and a letter at least' }] };
  }
  if (p === '/api/admin/note' && method === 'POST') return { ok: true, on: true };
  return p.startsWith('/api/') ? { ok: false, error: 'the mock server does not do that' } : null;
}
