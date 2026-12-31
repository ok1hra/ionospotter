// The IonoSpotter Server's page script (web-server/server-app.js) run in node
// over a stand-in DOM: /api/stations and /api/spots answered, the header must
// be drawn — the stations, telnet and OPs — not "the server does not answer".
// 0.14.0–0.15.0 threw "d is not defined" on every refresh (drawHead read
// renderStations' parameter), so the map and the cluster never came.
// With web/ladder.js before it, as in the page: the bands' and the QTHs' tables
// and what the map is given are checked too.
// web/dxc.js: the filter offers only what the QTHs counted supply.
//   node server-page.js web-server/server-app.js web/ladder.js web/dxc.js
'use strict';
const fs = require('fs');
const vm = require('vm');
const src = fs.readFileSync(process.argv[2], 'utf8'), ladder = fs.readFileSync(process.argv[3], 'utf8');

const els = new Map();
const el = (q) => {
  if (!els.has(q)) {
    els.set(q, {
      q, innerHTML: '', textContent: '', hidden: false, value: '', style: { setProperty() {}, getPropertyValue: () => '' }, options: [], dataset: {},
      classList: { toggle() {}, add() {}, remove() {}, contains: () => false },
      addEventListener(t, f) { (this.on = this.on || {})[t] = f; }, focus() {}, select() {}, insertAdjacentHTML() {}, showModal() { this.open = true; }, close() { this.open = false; }, getBoundingClientRect: () => ({ left: 0, bottom: 0 }), after(x) { this.next = x; },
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
  'api/stations': { name: 'Test server', version: '0.15.0', telnet: 2, telnet_at: 'spots.example.org:7300', ops: 3, note: 'Down on Saturday\n08-10 UTC',
    stations: [{ call: 'OK1GAT', loc: 'JO60', version: '0.15.0', since: 1796850000, on: ['40m:CW', '20m:FT8'], spots30: 4, wf: true, stats: false, time: false }],
    offline: [{ call: 'OK3GONE', loc: 'JN88', name: 'a <b>', version: '0.20.3', last: 1796860000 }, { call: 'OK2OLD', loc: '', name: '', version: '', last: 1796000000 }] },
  'api/station?': { ok: true, call: 'OK1GAT', bands: [{ band: '20m', lo: 14000000, hi: 14096000, in: 3, modes: 'FT8=14074000 ', ext: '' }, { band: '40m', lo: 6997500, hi: 7093500, in: 1, modes: 'CW=cw-v4.1 RTTY=rtty-deep ', ext: 'CW=v2.1 RTTY=balanced' }] },
  'api/online': { now: 1796860000, login: true, page: { n: 3, nameless: 0, calls: [['OK1VIS', 1796859000], ['W1<b>', 1796700000]] }, telnet: { n: 1, nameless: 2, calls: [['OK9LOG', 1796858000]] } },
  'api/spots': { now: Date.now() / 1000, locator: 'JO60', spots: SPOTS },
};
const kept = {};
const ctx = {
  console, URLSearchParams, decodeURIComponent, encodeURIComponent, RegExp, Promise, Date, Math, Number, String, Set, Map, Array, Object, JSON, Error, Uint8Array,
  setTimeout, setInterval: noop, clearTimeout,
  ResizeObserver: class { observe() {} },
  Tour: stub({}),
  document: stub({ body: el('body'), documentElement: el('html'), baseURI: 'http://x/', querySelector: (q) => (q === 'dialog[open]' ? [...els.values()].find((e) => e.open) || null : el(q)), querySelectorAll: () => [], addEventListener: noop, title: '' }),
  window: stub({ addEventListener: noop, matchMedia: () => ({ matches: false, addEventListener: noop }), innerWidth: 1000, innerHeight: 800, scrollY: 0 }),
  sessionStorage: { getItem: () => null, setItem: noop },
  localStorage: { getItem: (k) => (k in kept ? kept[k] : null), setItem: (k, v) => { kept[k] = v; } },
  crypto: { getRandomValues: (b) => b },
  history: { replaceState: (a, b, h) => { ctx.location.hash = h.startsWith('#') ? h : ''; }, pushState: (a, b, h) => { ctx.location.hash = h.startsWith('#') ? h : ''; } },
  requestAnimationFrame: (f) => f(), clearInterval: noop, URL,
  location: { pathname: '/', hash: '' },
  fetch: async (u, o) => {
    if (u === 'api/visitor') {                       // the sign-in (visits.c)
      if (o && o.method === 'POST') {
        const f = o.body;
        if (f.get('logout')) ctx.who = null;
        else if (!/\d/.test(f.get('call'))) return { ok: false, status: 400, json: async () => ({ error: 'a callsign has a digit and a letter at least' }) };
        else ctx.who = f.get('call').toUpperCase();
        return { ok: true, status: 200, json: async () => ({ need: !ctx.who, call: ctx.who || undefined }) };
      }
      return { ok: true, status: 200, json: async () => ({ login: !!ctx.login, free: false, need: !!ctx.login && !ctx.who, call: ctx.who || null }) };
    }
    if (ctx.login && !ctx.who) return { ok: false, status: 401, json: async () => ({ error: 'login' }) };
    const k = Object.keys(answers).find((x) => u.startsWith(x));
    return { ok: !!k, status: k ? 200 : 404, json: async () => answers[k] };
  },
  // the cluster: draws the page after itself, everything shown
  Dxc: stub({ srcOn: () => true, modeOn: (m) => m !== ctx.off, bandOn: () => true, contOn: () => true, srcOnly: () => ctx.only || '', age: () => 30, watched: () => false,
    chips: () => [], srvShown: () => SPOTS, perStation: (skip) => new Map([['OK1GAT', SPOTS.filter((s) => (skip && skip.has('mode')) || s.mode !== ctx.off)]]),
    mount: (e, draw) => { ctx.draw = draw; }, update: () => ctx.draw(SPOTS, null) }),
  innerHeight: 800,
  SkMap: stub({ update: (spots, st) => { ctx.az = { spots, st }; }, geo: (f, la, lo) => ({ km: 6500, az: 300 }), bandColor: () => '#000', locToLL: (l) => (l === 'JO60' ? { lat: 50.5, lon: 13 } : null), locate: () => ({ lat: 40, lon: -75, name: 'X' }) }),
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
  check('the QTH\'s row: its version, what it heard, its waterfall', /class="l q-ver"[^>]*>v0\.15\.0</.test(qth) && /class="q-n"[^>]*>3</.test(qth) && /href="#st\/OK1GAT\/waterfall"/.test(qth));
  check('… what it decodes in a few words, a button to all of it', /data-info="OK1GAT"[^>]*>2 bands · 2 modes</.test(qth));
  check('… no filter: no eye, nothing to press but its bands and its pages', !/data-src=/.test(qth) && (qth.match(/<button/g) || []).length === 1);
  const gone = (c) => (qth.match(new RegExp(`<tr data-st="${c}" class="off">[^]*?</tr>`)) || [''])[0];
  check('… one gone offline stays, under those online: since when, its version then, no pages', /<b>offline<\/b> last connected 2026-12-09 23:46 UTC</.test(gone('OK3GONE')) && /v0\.20\.3</.test(gone('OK3GONE')) &&
    />a &lt;b&gt;</.test(gone('OK3GONE')) && !/<a |<button/.test(gone('OK3GONE')) && qth.indexOf('data-st="OK1GAT"') < qth.indexOf('data-st="OK3GONE"') && qth.indexOf('data-st="OK3GONE"') < qth.indexOf('data-st="OK2OLD"'), gone('OK3GONE').slice(-120));
  check('… counted apart, in the header and beside the map not at all', el('#qth-sub').textContent === '1 online · 2 offline' && !/OK3GONE/.test(el('#side').innerHTML));
  ctx.off = 'RTTY';
  vm.runInContext('drawQth()', ctx);
  check('… a mode left out: grey in the bar, in brackets in the number', /class="q-n"[^>]*>2<span class="all">\(3\)<\/span></.test(el('#qth').innerHTML) && /class="m-rtty x"/.test(el('#qth').innerHTML) && /class="m-cw"/.test(el('#qth').innerHTML) && /RTTY 1 \(left out\)/.test(el('#qth').innerHTML));
  ctx.off = '';
  const side = el('#side').innerHTML;
  check('the QTHs beside the map: a tick, its name, its square, what it heard', /<li data-st="OK1GAT"/.test(side) && /data-sq="OK1GAT" checked/.test(side) && /<b>OK1GAT<\/b><i>3<\/i>/.test(side) && /JO60/.test(side) && el('#side-all').disabled === true, side.slice(0, 120));
  check('the telnet port\'s address under the cluster\'s heading', !el('#sv-telnet').hidden && /<code>spots\.example\.org<\/code> port <code>7300<\/code>/.test(el('#sv-telnet').innerHTML) && el('#dxc .dxc-bar').next === el('#sv-telnet'));
  check('… and in the header, a link; in a narrow window the first of its line', !el('#feed-address').hidden && el('#feed-address').href === 'telnet://spots.example.org:7300' &&
    /telnet<\/span> spots\.example\.org:7300/.test(el('#feed-address').innerHTML) && /^<a class="feed-address hdr-at" href="telnet:\/\/spots\.example\.org:7300">/.test(strip));
  // the first look: what the page is, once a browser
  check('the first look says what it is, with the numbers of now', el('#hello').open === true && /1 station online, 3 calls heard/.test(el('#hello-n').textContent));
  el('#hello').open = false;
  el('#hello').on.close();
  vm.runInContext('hello()', ctx);
  check('… once a browser', kept.skphello === '1' && !el('#hello').open);
  // the azimuthal map: a locator first, then around it; the world's stays the one drawn till then
  const say = (loc) => { el('#az-in').value = loc; el('#az-ask').on.submit({ preventDefault: noop }); return kept.skpmap ? JSON.parse(kept.skpmap) : null; };
  check('the azimuthal map: no centre, no map', el('#azmap').hidden === true && !ctx.az && say('nowhere') === null && say('JN7') === null && say('ZZ99') === null && /A locator is/.test(el('#az-err').textContent));
  const m4 = say(' jn79 '), m6 = say('jn79io');
  check('… around the locator typed, kept in this browser', m4.az === true && m4.loc === 'JN79' && m6.loc === 'JN79IO' && ctx.az && ctx.az.st.locator === 'JN79IO' && ctx.az.spots.length === 3 &&
    !el('#azmap').hidden && el('#worldmap').hidden === true, JSON.stringify(m6));
  vm.runInContext('setMap(false)', ctx);
  check('… and back to the world: the centre stays', el('#azmap').hidden === true && !el('#worldmap').hidden && JSON.parse(kept.skpmap).loc === 'JN79IO' && JSON.parse(kept.skpmap).az === false);
  check('the bands, the highest on top: spotted or decoded', (lad.match(/data-band="\w+"/g) || []).join() === 'data-band="15m",data-band="20m",data-band="40m"', (lad.match(/data-band="\w+"/g) || []).join());
  check('… 40 m: two CW, heard in NA and AS, decoded by the QTH', /class="n sp"[^>]*>2</.test(row('40m')) && /North America: 1 station/.test(row('40m')) && /Asia: 1 station/.test(row('40m')) && /OK1GAT<\/td><\/tr>$/.test(row('40m')));
  check('… 15 m: heard, nobody decodes it now', /nobody now/.test(row('15m')));
  check('… 20 m: FT8 decoded, none heard = 0, a mode nobody decodes there blank', />0<\/td>/.test(row('20m')) && /no QTH decodes CW on 20m now"><\/td>/.test(row('20m')));
  check('the map: the QTH at its locator, the spots, no QTH alone', !!ctx.map && ctx.map.stations[0].lat === 50.5 && ctx.map.stations[0].n === 3 && ctx.map.spots.length === 3 && ctx.map.only === '');
  check('… the version after OPs, a line between them', /OPs <b>3<\/b><\/button> <span class="hdr-sep"[^>]*><\/span> <span class="hdr-ver"[^>]*>v0\.15\.0</.test(strip));
  check('… a line between every two items, no · left', (strip.match(/class="hdr-sep"/g) || []).length === 5 && !/ · /.test(strip));
  check('… the name', el('#srv-name').textContent === 'Test server');
  check('… the manager\'s note shown', !el('#srv-note').hidden && el('#srv-note-t').textContent === 'Down on Saturday\n08-10 UTC');
  // the comparison: each QTH's uniques, by what the helper answers (server_q_main.c "uniq")
  // one QTH's pages: the address, what is said where one cannot be shown (server-app.js "the pages")
  const at = (h) => { ctx.location.hash = h; vm.runInContext('applyRoute()', ctx); return el('#st-msg').innerHTML; };
  const r = (h) => { ctx.location.hash = h; return JSON.stringify(vm.runInContext('route()', ctx)); };
  check('the addresses: Home, Compare, a station\'s page, a tuned one', r('') === '{"tab":"home"}' && r('#compare?st=A,B') === '{"tab":"compare"}' &&
    r('#st/OK1EE%2FP/stats') === '{"tab":"station","call":"OK1EE/P","page":"stats","listen":""}' &&
    /"listen":"#listen=7010000&mode=CW"/.test(r('#st/OK1GAT/waterfall?listen=7010000&mode=CW')) && r('#st/<b>/stats') === '{"tab":"home"}' && r('#st/OK1GAT/log') === '{"tab":"home"}');
  check('a station of before: its Statistics do not come, and why', /OK1GAT's Statistics|OK1GAT&#39;s Statistics/.test(at('#st/OK1GAT/stats')) && /IonoSpotter 0\.15\.0/.test(el('#st-msg').innerHTML) && !el('#tab-station').hidden && el('#tab-home').hidden);
  check('no time signals at the station: the page says so', /OK1GAT shows no time signals/.test(at('#st/OK1GAT/time')) && r('#st/OK2LF/time') === '{"tab":"station","call":"OK2LF","page":"time","listen":""}');
  check('… nor a link to it among its pages', /href="#st\/OK1GAT\/waterfall"/.test(el('#qth').innerHTML) && !/\/time"/.test(el('#qth').innerHTML));
  vm.runInContext('S.stations[0].time = true; drawQth()', ctx);
  check('… one that decodes them: a link, and its page opens', /href="#st\/OK1GAT\/time"/.test(el('#qth').innerHTML) && vm.runInContext("whyNot('OK1GAT', 'time')", ctx) === null);
  vm.runInContext('S.stations[0].time = false; drawQth()', ctx);
  check('one not here: offline', /OK9NIC is offline/.test(at('#st/OK9NIC/status')) && el('#nav-st-call').textContent === 'OK9NIC');
  at('');
  check('Home again', !el('#tab-home').hidden && el('#tab-station').hidden && el('#nav-st').hidden);
  ctx.only = 'OK1GAT';
  vm.runInContext('drawNav()', ctx);
  check('the filter on one QTH: its group in the rail', !el('#nav-st').hidden && el('#nav-st-call').textContent === 'OK1GAT');
  ctx.only = '';
  const pair = { a: 0, b: 1, both: 1, a_only: 2, b_only: 0, dsnr: Array(31).fill(0) };
  ctx.cmp = { from: 1796850000, to: 1796936400, events: 3, rows: 4, whole: true, pairs: [pair], bands: [], calls: [],
    dir_total: 5, dir: [['W1AW', '20m', 0, 3, 7.4], ['K1AA', '20m', 0, 1, 6.6], ['K2BB', '20m', 0, 1, 7], ['K3CC', '40m', 0, 1, 7], ['K4DD', '40m', 0, 2, 7, 1, 1, -9]],
    hours: Array.from({ length: 24 }, () => ({ heard: [0, 0], could: [0, 0] })),
    stations: [{ call: 'OK1GAT', could: 3, heard: 3, alone: 2 }, { call: 'OK1TWO', could: 3, heard: 1, alone: 0 }],
    uniq: [{ n: 2, calls: 1, bands: [['20m', 1], ['40m', 1]], rows: [['W1AW', '20m', 'CW', 14010.1, 22, 3, 1796860000, 0], ['JA1ZLO', '40m', 'CW', 7014, null, 1, 1796860000, 1]] },
           { n: 0, calls: 0, bands: [], rows: [] }] };
  vm.runInContext('drawCompare(cmp)', ctx);
  const cmp = el('#cmp-out').innerHTML;
  check('the comparison: a QTH\'s uniques in the table and in a card of their own', /data-uniq="0"[^>]*>2</.test(cmp) && /Unique to OK1GAT · 2</.test(cmp) && /not by OK1TWO on that band/.test(cmp));
  check('… one heard nowhere else bold, one the other heard on another band not; no SNR = –', /<b>W1AW<\/b>/.test(cmp) && /<span>JA1ZLO<\/span>/.test(cmp) && /<td>–<\/td><td>1<\/td>/.test(cmp));
  check('… none', /Unique to OK1TWO · 0<\/h3>.*None\./.test(cmp));
  const dir = el('#cmp-dir').innerHTML;
  check('… the SNR by direction: one cell to 300°, OK1GAT 7 dB ahead over 5 stations', (dir.match(/class="dir-c/g) || []).length === 1 && /300°, 4 000–8 000 km: OK1GAT \+7\.0 dB\n5 stations both heard/.test(dir) && /<b>\+7\.0 dB<\/b> 300°/.test(dir));
  check('… by band, another pair\'s numbers left out', /data-dband="20m"/.test(dir) && /data-dband="40m"/.test(dir) && />OK1GAT \+7\.0<\/td><td>5</.test(dir) && /Nowhere by 1 dB or more/.test(dir));
  vm.runInContext("stationInfo('OK1GAT')", ctx).then(() => {
    const t = el('#st-dlg').innerHTML;
    check('a station\'s bands: range, antenna, decoder, dials; set and not decoding = paused', /6\D997\.5 – 7\D093\.5/.test(t) && /14\D000\.0 – 14\D096\.0/.test(t) && /1 \+ 2, phased/.test(t) && /DeepCW v4\.1/.test(t) && /<span>14\D074<\/span>/.test(t) && /DeepRTTY<\/span><em[^>]*>[^<]*<\/em><small>paused/.test(t) && !/14\D074<\/span><small>/.test(t));
    check('… the extractor under the decoder, by its version\'s name', /DeepCW v4\.1<\/span><em title="[^"]*OK1IAK[^"]*">extractor v2\.1</.test(t) && /DeepRTTY<\/span><em[^>]*>extractor balanced<\/em><small>paused/.test(t) && !/does not tell its extractor/.test(t));
    const b = answers['api/station?'].bands;
    b[1].ext = 'CW=gated';
    return vm.runInContext("stationInfo('OK1GAT')", ctx).then(() => {
      const g = el('#st-dlg').innerHTML;
      check('… the Gated Rule by its whole name, credited', /WX7V, with additions by Fred Krause WF8Z">extractor Gated rule \(WX7V\/WF8Z\)</.test(g) && !/extractor balanced/.test(g));
      for (const x of b) delete x.ext;
      return vm.runInContext("stationInfo('OK1GAT')", ctx);
    });
  }).then(() => {
    check('… a station of before: no extractor, and why', !/<em/.test(el('#st-dlg').innerHTML) && /IonoSpotter 0\.15\.0 does not tell its extractor/.test(el('#st-dlg').innerHTML));
    supplied();
    return signIn();
  }).then(done, (e) => { check('the sign-in', false, e.stack); done(); });
}, 200);
// the visitor's callsign before any data (visits.c, 2026-12-29)
async function signIn() {
  const strip = el('#srv-strip'), card = el('#signin'), out = () => el('#visitor').on.click({ target: { id: 'visitor-out' } });
  const send = (call) => { el('#signin-call').value = call; return el('#signin-form').on.submit({ preventDefault: noop }); };
  const settle = () => new Promise((r) => setTimeout(r, 20));
  check('no sign-in asked: no card, no call in the header', card.hidden === true && el('#visitor').hidden === true);
  for (const k of Object.keys(kept)) delete kept[k];
  for (const e of els.values()) e.open = false;
  vm.runInContext("helloDone = false; P.tab = 'home'", ctx);      // a new browser, on Home
  ctx.login = true;
  await vm.runInContext('refresh()', ctx);
  check('a 401: the card, and no "does not answer"', card.hidden === false && strip.textContent === 'sign in' && !/does not answer/.test(strip.innerHTML), strip.innerHTML);
  check('… no first look over it', !el('#hello').open);
  await vm.runInContext('cmpStations()', ctx);
  check('… and nothing red on Compare', !/could not be read/.test(el('#cmp-msg').textContent), el('#cmp-msg').textContent);
  await send('hello');
  check('no callsign: why, the card stays', card.hidden === false && el('#signin-err').hidden === false && /not a callsign — a callsign has a digit/.test(el('#signin-err').textContent), el('#signin-err').textContent);
  await send('ok1vis');
  await settle();
  check('signed in: the card goes, the header says who, the data come', card.hidden === true && el('#signin-err').hidden === true && /<b>OK1VIS<\/b>/.test(el('#visitor').innerHTML) && /online/.test(strip.innerHTML), strip.innerHTML);
  check('… and the first look then', el('#hello').open === true);
  // who is connected now: telnet N and OPs N in the header open it, the page's poll keeps it
  check('telnet and OPs: a button each', /<button type="button" class="hdr-who" data-who="telnet"[^>]*>telnet <b>2<\/b><\/button>/.test(strip.innerHTML) && /data-who="ops"[^>]*>OPs <b>3<\/b><\/button>/.test(strip.innerHTML));
  await strip.on.click({ target: { closest: () => ({ dataset: { who: 'ops' } }) } });
  const who = () => el('#who-b').innerHTML;
  check('… open the list of who is connected now: you marked, the time, a day before with its date', el('#who').open === true && /On this page <span class="mut">3</.test(who()) &&
    /<li class="me"[^>]*><b>OK1VIS<\/b><span>23:30 · you</.test(who()) && /<b>W1&lt;b&gt;<\/b><span>12-08 03:20</.test(who()) && /and 1 more/.test(who()), who().slice(0, 300));
  check('… and on the telnet port, those without a callsign counted', /On the telnet port <span class="mut">1<\/span><\/h3><ul class="who-l"><li title="[^"]*"><b>OK9LOG<\/b>/.test(who()) && /2 more gave no callsign/.test(who()));
  answers['api/online'] = { now: 1796860000, login: false, page: { n: 0, nameless: 0, calls: [] }, telnet: null };
  await vm.runInContext('refresh()', ctx);
  await settle();
  check('… kept as the page asks again; no sign-in here = no callsigns, no telnet port = none', /knows no callsigns/.test(who()) && !/telnet port/.test(who()), who());
  await out();
  check('change: the card again, no call', card.hidden === false && el('#visitor').hidden === true);
  check('… the list of who is connected closed', !el('#who').open);
  ctx.who = 'W1VIS';                                 // signed in in another window
  await vm.runInContext('refresh()', ctx);
  await settle();
  check('signed in in another window: this one opens by itself', card.hidden === true && /W1VIS/.test(el('#visitor').innerHTML));
}
// the cluster's filter on the server (dxc.js setServer): one QTH alone = its own bands and modes
function supplied() {
  const c = { ...ctx, SkMap: ctx.SkMap, document: stub({ querySelector: () => null, querySelectorAll: () => [], addEventListener: noop, documentElement: { dataset: { dxc: 'skdxc-server' } } }),
    localStorage: { getItem: () => null, setItem: (k) => { c.key = k; } }, Event: class {}, navigator: {}, CustomEvent: class {} };
  c.window = stub({ addEventListener: noop, dispatchEvent: noop, SkView: undefined });
  c.SkTheme = { ...ctx.SkTheme, mark: () => '' };
  vm.createContext(c);
  vm.runInContext(fs.readFileSync(process.argv[4], 'utf8'), c, { filename: 'dxc.js' });
  const ask = (k) => vm.runInContext(`[...Dxc.supplied('${k}')].sort().join()`, c);
  vm.runInContext("Dxc.setServer(['OK1A', 'OK2B'], [], [], [['OK1A', ['20m:CW', '20m:FT8']], ['OK2B', ['40m:RTTY']]])", c);
  const all = `${ask('band')} ${ask('mode')}`;
  vm.runInContext("Dxc.setOnly('src', 'OK2B')", c);
  check('the filter: every QTH, all they supply; one alone, its own', all === '20m,40m CW,FT8,RTTY' && `${ask('band')} ${ask('mode')}` === '40m RTTY', `${all} | ${ask('band')} ${ask('mode')}`);
  check('… kept under the server\'s own name, apart from its stations\' pages', c.key === 'skdxc-server', c.key);
}
const done = () => {
  console.log(fails ? `FAIL (${fails})` : 'PASS');
  process.exit(fails ? 1 : 0);
};
