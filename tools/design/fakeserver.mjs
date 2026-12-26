// fakeserver.mjs — the answers of an IonoSpotter Server that is not there:
// server.mjs gives them to the server's page (web-server/), so it can be
// looked at without a server and its stations. The spots are the station's
// own (mock or --data), dealt out among invented stations; nothing here
// leaves this machine.
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
const ST = [
  { call: 'OK1TST', loc: 'JN79', name: 'mock north', wf: true, on: ['160m:CW', '80m:CW', '40m:CW', '40m:RTTY', '20m:CW', '20m:FT8', '15m:CW'] },
  { call: 'DL0TST', loc: 'JO50', name: 'two phased verticals', wf: true, on: ['80m:CW', '40m:CW', '20m:CW', '20m:FT8', '20m:FT4'] },
  { call: 'G0TST', loc: 'IO91', name: '', wf: false, on: ['40m:CW', '30m:CW', '20m:CW', '17m:CW'] },
  { call: 'W1TST', loc: 'FN42', name: 'east coast', wf: true, on: ['20m:CW', '15m:CW', '10m:CW'] },
];
// the same numbers at every run
const rnd = (seed) => { let x = seed; return () => { x = (x * 1103515245 + 12345) % 2147483648; return x / 2147483648; }; };
let note = 'Mock server: a planned outage on Saturday, 08–10 UTC.';

export function answer(url, method, spots) {
  const u = new URL(url, 'http://x'), now = spots.now || Date.now() / 1000, r = rnd(7), p = u.pathname;
  if (p === '/api/spots') {
    const out = (spots.spots || []).map((s) => {
      const heard = ST.filter((_, i) => r() < [0.8, 0.5, 0.35, 0.15][i]);
      const reps = (heard.length ? heard : [ST[0]]).map((st) => ({ ...s, src: st.call, snr: Math.round((s.snr ?? 10) - 6 + 12 * r()), reporters: undefined }));
      return { ...s, src: reps[0].src, reporters: reps };
    });
    return { now, locator: 'JN79', spots: out };
  }
  if (p === '/api/stations') {
    return { name: 'IonoSpotter Server', version: '0.0.0', telnet: 7, ops: 4, note,
      stations: ST.map((s, i) => ({ ...s, version: '0.0.0', since: Math.round(now - 86400 * (i + 1)), spots30: [412, 268, 131, 58][i] })) };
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
