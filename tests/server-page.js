// The IonoSpotter Server's page script (web-server/server-app.js) run in node
// over a stand-in DOM: /api/stations and /api/spots answered, the header must
// be drawn — the stations, telnet and OPs — not "the server does not answer".
// 0.14.0–0.15.0 threw "d is not defined" on every refresh (drawHead read
// renderStations' parameter), so the map and the cluster never came.
// With web/ladder.js before it, as in the page: the bands' and the QTHs' tables
// and what the map is given are checked too.
//   node server-page.js web-server/server-app.js web/ladder.js
'use strict';
const fs = require('fs');
const vm = require('vm');
const src = fs.readFileSync(process.argv[2], 'utf8'), ladder = fs.readFileSync(process.argv[3], 'utf8');

const els = new Map();
const el = (q) => {
  if (!els.has(q)) {
    els.set(q, {
      q, innerHTML: '', textContent: '', hidden: false, value: '', style: {}, options: [], dataset: {},
      classList: { toggle() {}, add() {}, remove() {}, contains: () => false },
      addEventListener() {}, insertAdjacentHTML() {}, getBoundingClientRect: () => ({ left: 0, bottom: 0 }),
      contains: () => false, closest: () => null, querySelectorAll: () => [], querySelector: () => null,
    });
  }
  return els.get(q);
};
const noop = () => {};
const stub = (over) => new Proxy(over, { get: (o, k) => (k in o ? o[k] : noop) });
const SPOTS = [
  { call: 'W1AW', band: '40m', mode: 'CW', khz: 7010, snr: 20, age: 60, src: 'OK1GAT' },
  { call: 'JA1ZLO', band: '40m', mode: 'CW', khz: 7012, snr: 12, age: 90, src: 'OK1GAT' },
  { call: 'DL1XX', band: '15m', mode: 'RTTY', khz: 21080, snr: 9, age: 30, src: 'OK1GAT' },
];
const answers = {
  'api/stations': { name: 'Test server', version: '0.15.0', telnet: 2, ops: 3, note: 'Down on Saturday\n08-10 UTC',
    stations: [{ call: 'OK1GAT', loc: 'JO60', version: '0.15.0', since: 1796850000, on: ['40m:CW', '20m:FT8'], spots30: 4, wf: true }] },
  'api/spots': { now: Date.now() / 1000, locator: 'JO60', spots: SPOTS },
};
const ctx = {
  console, URLSearchParams, Promise, Date, Math, Number, String, Set, Map, Array, Object, JSON, Error, Uint8Array,
  setTimeout, setInterval: noop, clearTimeout,
  document: stub({ querySelector: el, querySelectorAll: () => [], addEventListener: noop, title: '' }),
  window: stub({ addEventListener: noop, innerWidth: 1000, innerHeight: 800, scrollY: 0 }),
  sessionStorage: { getItem: () => null, setItem: noop },
  localStorage: { getItem: () => null, setItem: noop },
  crypto: { getRandomValues: (b) => b },
  history: { replaceState: noop },
  location: { pathname: '/', hash: '' },
  fetch: async (u) => {
    const k = Object.keys(answers).find((x) => u.startsWith(x));
    return { ok: !!k, status: k ? 200 : 404, json: async () => answers[k] };
  },
  // the cluster: draws the page after itself, everything shown
  Dxc: stub({ srcOn: () => true, modeOn: () => true, bandOn: () => true, contOn: () => true, srcOnly: () => '', age: () => 30, watched: () => false,
    chips: () => [], srvShown: () => SPOTS, perStation: () => new Map([['OK1GAT', SPOTS]]),
    mount: (e, draw) => { ctx.draw = draw; }, update: () => ctx.draw(SPOTS, null) }),
  SkMap: stub({ bandColor: () => '#000', locToLL: (l) => (l === 'JO60' ? { lat: 50.5, lon: 13 } : null), locate: () => ({ lat: 40, lon: -75, name: 'X' }) }),
  WorldMap: stub({ update: (d) => { ctx.map = d; } }),
  Cont: { of: (c) => ({ W: 'NA', J: 'AS', D: 'EU' }[c[0]]) },
  addEventListener: noop,
  SkTheme: { c: () => '#000', a: () => '#000', font: () => '12px x', icon: (n) => `<svg class="ico" data-i="${n}"></svg>` },   // theme.js
};
vm.createContext(ctx);
vm.runInContext(ladder, ctx, { filename: 'ladder.js' });
vm.runInContext(src, ctx, { filename: 'server-app.js' });

let fails = 0;
const check = (what, ok, more) => {
  console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}${more ? ' — ' + more : ''}`);
  if (!ok) fails++;
};
setTimeout(() => {
  const strip = el('#srv-strip').innerHTML;
  check('the header drawn, not "the server does not answer"', !/does not answer/.test(strip), strip.slice(0, 160));
  check('… the stations online', /<b>1<\/b> station online/.test(strip));
  check('… telnet and OPs from /api/stations', /telnet <b>2<\/b>/.test(strip) && /OPs <b>3<\/b>/.test(strip));
  const qth = el('#qth').innerHTML, lad = el('#ladder').innerHTML, row = (b) => (lad.match(new RegExp(`<tr[^>]*><td class="eye"><button[^>]*data-band="${b}".*?</tr>`)) || [''])[0];
  check('the QTH\'s row: its eye, what it heard, its waterfall', /data-src="OK1GAT"/.test(qth) && /class="q-n"[^>]*>3</.test(qth) && /href="rx\/OK1GAT\/"/.test(qth));
  check('the bands, the highest on top: spotted or decoded', (lad.match(/data-band="\w+"/g) || []).join() === 'data-band="15m",data-band="20m",data-band="40m"', (lad.match(/data-band="\w+"/g) || []).join());
  check('… 40 m: two CW, heard in NA and AS, decoded by the QTH', /class="n sp"[^>]*>2</.test(row('40m')) && /North America: 1 station/.test(row('40m')) && /Asia: 1 station/.test(row('40m')) && /OK1GAT<\/td><\/tr>$/.test(row('40m')));
  check('… 15 m: heard, nobody decodes it now', /nobody now/.test(row('15m')));
  check('… 20 m: FT8 decoded, none heard = 0, a mode nobody decodes there blank', />0<\/td>/.test(row('20m')) && /no QTH decodes CW on 20m now"><\/td>/.test(row('20m')));
  check('the map: the QTH at its locator, the spots, no QTH alone', !!ctx.map && ctx.map.stations[0].lat === 50.5 && ctx.map.stations[0].n === 3 && ctx.map.spots.length === 3 && ctx.map.only === '');
  check('… the version after OPs, a line between them', /OPs <b>3<\/b><\/span> <span class="hdr-sep"[^>]*><\/span> <span class="hdr-ver"[^>]*>v0\.15\.0</.test(strip));
  check('… a line between every two items, no · left', (strip.match(/class="hdr-sep"/g) || []).length === 4 && !/ · /.test(strip));
  check('… the name', el('#srv-name').textContent === 'Test server');
  check('… the manager\'s note shown', !el('#srv-note').hidden && el('#srv-note-t').textContent === 'Down on Saturday\n08-10 UTC');
  console.log(fails ? `FAIL (${fails})` : 'PASS');
  process.exit(fails ? 1 : 0);
}, 200);
