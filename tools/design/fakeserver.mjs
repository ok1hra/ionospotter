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
// the same numbers at every run
const rnd = (seed) => { let x = seed; return () => { x = (x * 1103515245 + 12345) % 2147483648; return x / 2147483648; }; };
let note = 'Mock server: a planned outage on Saturday, 08–10 UTC.';

export function answer(url, method, spots) {
  const u = new URL(url, 'http://x'), now = spots.now || Date.now() / 1000, r = rnd(7), p = u.pathname;
  if (p === '/api/spots') {
    if ((spots.spots || []).length < 100) return { now, locator: 'JN79', spots: invent(now) };   // the mock station has two
    const out = spots.spots.map((s) => {
      const heard = ST.filter((_, i) => r() < [0.8, 0.6, 0.5, 0.35, 0.15, 0.08, 0.05][i]);
      const reps = (heard.length ? heard : [ST[0]]).map((st) => ({ ...s, src: st.call, snr: Math.round((s.snr ?? 10) - 6 + 12 * r()), reporters: undefined }));
      return { ...s, src: reps[0].src, n: reps.length, reporters: reps };
    });
    return { now, locator: 'JN79', spots: out };
  }
  if (p === '/api/stations') {
    return { name: 'IonoSpotter Server', version: '0.0.0', now, telnet: 7, ops: 4, note,
      stations: ST.map((s, i) => ({ ...s, version: '0.0.0', since: Math.round(now - 86400 * i - 7000), spots30: 400 - 50 * i })) };
  }
  if (p === '/api/compare/stations') return { ok: true, stations: ST.map((s) => ({ call: s.call, first: now - 9e6, last: now - 60 })) };
  if (p === '/api/compare') {
    const st = (u.searchParams.get('st') || '').split(',').filter(Boolean), share = [0.82, 0.64, 0.55, 0.4, 0.5, 0.6, 0.7, 0.3];
    const heard = (n) => st.map((_, i) => Math.round(n * Math.min(1, share[i] * (0.8 + 0.4 * r())))), could = (n) => st.map(() => n);
    const calls = [...new Set((spots.spots || []).map((s) => s.call))].slice(0, 400);
    return { ok: true, events: 1840, rows: 9120,
      stations: st.map((call, i) => ({ call, could: 1840, heard: Math.round(1840 * share[i]), alone: Math.round(300 * share[i] * r()) })),
      pairs: st.flatMap((_, a) => st.slice(a + 1).map((__, k) => ({ a, b: a + 1 + k, both: 700, a_only: 420, b_only: 210,
        dsnr: Array.from({ length: 31 }, (___, i) => Math.round(90 * Math.exp(-((i - 17) ** 2) / 18))) }))),
      bands: ['80m', '40m', '30m', '20m', '15m', '10m'].map((band) => ({ band, heard: heard(300), could: could(300) })),
      hours: Array.from({ length: 24 }, () => ({ heard: heard(80), could: could(80) })),
      calls: calls.map((c) => [c, 6, ...heard(6)]) };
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
      lines: Array.from({ length: 24 }, (_, i) => [now - 600 * (24 - i), `192.0.2.${10 + (i % 5)}`, 'GET', ['/', '/api/spots', '/rx/OK1TST/', '/api/compare'][i % 4], i % 9 ? 200 : 404, 'Mozilla/5.0 (X11; Linux x86_64)']) };
  }
  if (p === '/api/admin/note' && method === 'POST') return { ok: true, on: true };
  return p.startsWith('/api/') ? { ok: false, error: 'the mock server does not do that' } : null;
}
