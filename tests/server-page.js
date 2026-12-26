// The IonoSpotter Server's page script (web-server/server-app.js) run in node
// over a stand-in DOM: /api/stations and /api/spots answered, the header must
// be drawn — the stations, telnet and OPs — not "the server does not answer".
// 0.14.0–0.15.0 threw "d is not defined" on every refresh (drawHead read
// renderStations' parameter), so the map and the cluster never came.
//   node server-page.js web-server/server-app.js
'use strict';
const fs = require('fs');
const vm = require('vm');
const src = fs.readFileSync(process.argv[2], 'utf8');

const els = new Map();
const el = (q) => {
  if (!els.has(q)) {
    els.set(q, {
      q, innerHTML: '', textContent: '', hidden: false, value: '', style: {}, options: [], dataset: {},
      classList: { toggle() {}, add() {}, remove() {}, contains: () => false },
      addEventListener() {}, insertAdjacentHTML() {}, getBoundingClientRect: () => ({ left: 0, bottom: 0 }),
      contains: () => false, closest: () => null,
    });
  }
  return els.get(q);
};
const noop = () => {};
const stub = (over) => new Proxy(over, { get: (o, k) => (k in o ? o[k] : noop) });
const answers = {
  'api/stations': { name: 'Test server', version: '0.15.0', telnet: 2, ops: 3, note: 'Down on Saturday\n08-10 UTC',
    stations: [{ call: 'OK1GAT', loc: 'JO60', version: '0.15.0', since: 1796850000, on: ['40m:CW'], spots30: 4, wf: true }] },
  'api/spots': { now: Date.now() / 1000, locator: 'JO60', spots: [] },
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
  Dxc: stub({ srcOn: () => true, age: () => 30, watched: () => false }),
  SkMap: stub({}),
  SkTheme: { c: () => '#000', a: () => '#000', font: () => '12px x', icon: (n) => `<svg class="ico" data-i="${n}"></svg>` },   // theme.js
};
vm.createContext(ctx);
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
  check('… the station\'s chip', /OK1GAT/.test(el('#srv-list').innerHTML));
  check('… the version after OPs, a line between them', /OPs <b>3<\/b><\/span> <span class="hdr-sep"[^>]*><\/span> <span class="hdr-ver"[^>]*>v0\.15\.0</.test(strip));
  check('… a line between every two items, no · left', (strip.match(/class="hdr-sep"/g) || []).length === 4 && !/ · /.test(strip));
  check('… the name', el('#srv-name').textContent === 'Test server');
  check('… the manager\'s note shown', !el('#srv-note').hidden && el('#srv-note-t').textContent === 'Down on Saturday\n08-10 UTC');
  console.log(fails ? `FAIL (${fails})` : 'PASS');
  process.exit(fails ? 1 : 0);
}, 200);
