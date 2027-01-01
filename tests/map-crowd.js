// Gate map-crowd: more stations than the map has room for (web/map.js
// crowd, placeCounts; docs/WEB.md "A crowd on the map") — no browser:
//   1. a few stations: each has its dot, no number, the spacing as ever;
//   2. a contest (tools/design/fakeserver.mjs, four stations in Europe) on
//      the azimuthal map and on the world: every country heard has a dot, the
//      watched and the marked call too; no country's dots stand further from
//      its place than its room; Europe's lie in Europe; overseas is whole;
//      what has no dot is in its country's number;
//   3. closer: more dots, never fewer;
//   4. the numbers: at most ten, on the map, none over another or a dot;
//   5. two thousand stations in a few ms (a drag of the world draws each frame).
// Usage: node tests/map-crowd.js web tools/design/fakeserver.mjs
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const web = path.resolve(process.argv[2] || 'web'), fake = path.resolve(process.argv[3] || 'tools/design/fakeserver.mjs');
let failed = 0;
const check = (ok, what) => { console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) failed++; };

const win = { addEventListener() {} };
const ctx = vm.createContext({ window: win, document: { documentElement: { dataset: {} } }, localStorage: { getItem: () => null, setItem() {} },
  SkTheme: { c: () => '', a: () => '', font: () => '' }, addEventListener() {}, Math, Map, Set, JSON, Number, String, Array, Object, Date, console });
const src = ['map/map50.js', 'map/dxcc_prefix_aliases.js', 'map/dxcc_more.js', 'map.js'].map((f) => fs.readFileSync(path.join(web, f), 'utf8'));
// the aliases' file takes the window as its global
const SkMap = vm.runInContext(`${src.join('\n')}\n;SkMap`, ctx);

const RAD = Math.PI / 180, KM = 111.2;
// the two maps as their pages lay them: 816 px across around JN79, and 1660 × 830 for the world
function azimuthal(zoom, size = 816) {
  const c = { lat: 49.5, lon: 15 }, rr = size / 2 - 2;
  const P = (lat, lon) => {
    const d = SkMap.geo(c, lat, lon);
    if (d.km > zoom * 1.05) return null;
    const r = (d.km / zoom) * rr;
    return [size / 2 + r * Math.sin(d.az * RAD), size / 2 - r * Math.cos(d.az * RAD)];
  };
  return { P, k: (rr / zoom) * KM, pitch: 8, inside: (b) => [[b[0], b[1]], [b[2], b[1]], [b[0], b[3]], [b[2], b[3]]].every(([x, y]) => Math.hypot(x - size / 2, y - size / 2) <= rr - 2) };
}
function world(z = 1, lon0 = 11, lat0 = 0) {
  const W = 1660, H = 830, k = (W / 360) * z, wrap = (d) => ((((d + 180) % 360) + 360) % 360) - 180;
  const P = (lat, lon) => { const x = W / 2 + wrap(lon - lon0) * k, y = H / 2 - (lat - lat0) * k; return x < -80 || x > W + 80 || y < -80 || y > H + 80 ? null : [x, y]; };
  return { P, k, wide: (lat) => 1 / Math.max(0.3, Math.cos(lat * RAD)), inside: (b) => b[0] >= 2 && b[2] <= W - 2 && b[1] >= 2 && b[3] <= H - 2 };
}
const g = { measureText: (t) => ({ width: 6.2 * t.length }) };
const spot = (call, snr = 20, more = {}) => { const s = { call, mode: 'CW', snr, age: 30, ...more }; return { ...s, where: SkMap.place(s) }; };
const near = (d) => Math.hypot(d.x - d.p.x, d.y - d.p.y);
// the dots' country and where they are: how far from its own place, in the room's own measure
const outside = (d) => Math.hypot((d.x - d.p.x) / d.p.wide, d.y - d.p.y) - Math.max(d.p.R, d.p.pitch) > 0.01;

// 1. a few
{
  const list = ['DL1AA', 'DL2BB', 'DL3CC', 'W1AW', 'JA1ZLO', 'VK2AA'].map((c, i) => spot(c, 30 - i));
  for (const [name, v] of [['azimuthal', azimuthal(20000)], ['world', world()]]) {
    const r = SkMap.crowd(list, v);
    check(r.dots.length === 6 && !r.counts.length, `${name}, six stations: six dots, no number`);
  }
  const r = SkMap.crowd(list.slice(0, 3), azimuthal(2000)), d = r.dots.filter((x) => x.s.call.startsWith('DL'));
  check(d.length === 3 && near(d[0]) === 0 && Math.abs(near(d[1]) - 8) < 1e-6 && Math.abs(near(d[2]) - 8 * Math.SQRT2) < 1e-6, 'a few of one country: the strongest at its place, the others 8 px apart round it, as before');
  check(SkMap.crowd([], world()).dots.length === 0, 'nothing heard: nothing drawn');
}

(async () => {
  const { contest } = await import(`file://${fake}`);
  const heard = contest(1.8e9).map((s) => spot(s.call, s.snr, { band: s.band, watch: s.call === 'OK9QQQ' }));
  // the weakest German one is marked: it would have no dot
  const de = heard.filter((s) => s.where && s.where.prefix === 'DL').sort((a, b) => a.snr - b.snr);
  de[0].hi = true;
  const all = new Map();
  for (const s of heard) all.set(s.where.prefix, (all.get(s.where.prefix) || 0) + 1);
  const DX = ['JA', 'PY', 'VK', 'VE', 'BY', 'LU', 'ZS', 'KH6', 'ZL'];

  // 2. the contest
  for (const [name, v, dx] of [['azimuthal', azimuthal(20000), [...DX, 'K']], ['world', world(), [...DX, 'K']]]) {
    const { dots, counts } = SkMap.crowd(heard, v), by = new Map();
    for (const d of dots) by.set(d.s.where.prefix, (by.get(d.s.where.prefix) || 0) + 1);
    check(dots.length < 0.75 * heard.length && dots.length > 150, `${name}: ${dots.length} of ${heard.length} stations have a dot`);
    check([...all.keys()].every((p) => by.get(p) > 0), `${name}: each of the ${all.size} countries heard has one`);
    check(dots.some((d) => d.s.watch) && dots.some((d) => d.s.hi), `${name}: the watched call has one, and the marked one that is its country's weakest`);
    check(!dots.some(outside), `${name}: no dot outside its country's room`);
    check(dx.every((p) => by.get(p) === all.get(p)), `${name}: overseas is whole (${dx.map((p) => `${p} ${by.get(p)}/${all.get(p)}`).join(', ')})`);
    check([...all].every(([p, n]) => { const c = counts.find((x) => x.prefix === p); return by.get(p) === n ? !c : c && c.n === n && c.drawn === by.get(p); }), `${name}: a number for each country with some left out, and it is right`);
    // Europe's dots within Europe: 34–72° N, 25° W – 60° E, and half a dot's spacing
    const px = (la, lo) => v.P(la, lo), eu = dots.filter((d) => { const w = d.s.where; return w.lat > 34 && w.lat < 72 && w.lon > -25 && w.lon < 50; });
    const c = px(50, 15), far = Math.max(...eu.map((d) => Math.hypot(d.x - c[0], d.y - c[1]))) / v.k;
    check(far < (v.wide ? 42 : 33), `${name}: Europe's ${eu.length} dots at most ${Math.round(far)}° from its middle`);
    // a country's first dots are its strongest
    const top = heard.filter((s) => s.where.prefix === 'I').sort((a, b) => b.snr - a.snr), it = dots.filter((d) => d.s.where.prefix === 'I').map((d) => d.s.snr);
    check(Math.min(...it) >= top[it.length - 1].snr, `${name}: Italy's are its ${it.length} strongest`);

    // 4. the numbers
    const boxes = [], out = SkMap.placeCounts(g, counts, dots, boxes, [], v.inside, v.k), over = (a, b) => a[0] < b[2] && a[2] > b[0] && a[1] < b[3] && a[3] > b[1];
    check(out.length > 3 && out.length <= 10 && out.some((c) => c.prefix === 'DL' && c.n === all.get('DL')), `${name}: ${out.map((c) => `${c.prefix} ${c.n}`).join(', ')}`);
    check(out.every((c) => v.inside(c.box)) && out.every((c, i) => out.every((e, j) => i === j || !over(c.box, e.box))), `${name}: the numbers are on the map, none over another`);
    check(!out.some((c) => dots.some((d) => over(c.box, [d.x - d.r, d.y - d.r, d.x + d.r, d.y + d.r]))), `${name}: … nor over a dot`);
    // near its country, on its side of the crowd, and never at another part of the world ("PA 66" over North America)
    const gap = (b, x, y) => Math.hypot(Math.max(b[0] - x, 0, x - b[2]), Math.max(b[1] - y, 0, y - b[3])), reach = (c) => Math.min(130, Math.max(56, 26 * v.k, c.R + 20));
    check(out.every((c) => gap(c.box, c.x, c.y) <= reach(c) + 1), `${name}: each at most ${Math.round(Math.max(56, 26 * v.k))} px from its country (${out.map((c) => Math.round(gap(c.box, c.x, c.y))).join(', ')})`);
    check(out.every((c) => dots.every((d) => d.s.where.prefix === c.prefix || Math.hypot(d.x - c.x, d.y - c.y) <= 1.5 * reach(c) || gap(c.box, d.x, d.y) >= gap(c.box, c.x, c.y))), `${name}: none nearer to far stations than to its own country`);
    check(out.every((c) => SkMap.countAt(out, c.box[0] + 3, c.box[1] + 3) === c) && !SkMap.countAt(out, -50, -50), `${name}: a number is found under the pointer`);
  }

  // a small map (540 px, the station's Status) with half an hour of every mode: Europe's numbers stay off North America
  {
    const v = azimuthal(20000, 540), half = Array.from({ length: 3 }, (_, i) => heard.map((s) => ({ ...s, call: `${s.call}${i}`, hi: false, watch: false }))).flat();
    const { dots, counts } = SkMap.crowd(half, v), out = SkMap.placeCounts(g, counts, dots, [], [], v.inside, v.k), us = dots.filter((d) => d.s.where.prefix === 'K');
    const ext = (f) => [Math.min(...us.map(f)), Math.max(...us.map(f))], [x1, x2] = ext((d) => d.x), [y1, y2] = ext((d) => d.y), eu = out.filter((c) => !['K', 'VE', 'JA', 'UA9'].includes(c.prefix));
    check(eu.length > 3 && !eu.some((c) => c.box[0] < x2 && c.box[2] > x1 && c.box[1] < y2 && c.box[3] > y1), `540 px, ${half.length} stations: ${eu.map((c) => `${c.prefix} ${c.n}`).join(', ')}, none over the American stations`);
  }

  // 3. closer
  const eu = heard.filter((s) => s.where.lat > 34 && s.where.lat < 72 && s.where.lon > -25 && s.where.lon < 40);
  const n = [20000, 10000, 5000, 3000].map((z) => SkMap.crowd(eu, azimuthal(z)).dots.length);
  check(n.every((x, i) => !i || x >= n[i - 1]) && n[3] > 2 * n[0], `azimuthal, 20,000 → 3,000 km: ${n.join(' → ')} of Europe's ${eu.length}`);
  const w = [1, 2, 3, 4].map((z) => SkMap.crowd(eu, world(z, 15, 50)).dots.length);
  check(w.every((x, i) => !i || x >= w[i - 1]), `world, ×1 → ×4: ${w.join(' → ')}`);

  // stations at their own locators (FT8) stand there, no country's spiral
  const ft = Array.from({ length: 300 }, (_, i) => spot(`DL${i % 10}${String.fromCharCode(65 + (i % 26))}${String.fromCharCode(65 + ((i / 26) | 0))}Q`, i % 30, { mode: 'FT8', msg: `CQ DL0XX JO${3 + (i % 4)}${i % 10}` }));
  const f = SkMap.crowd(ft, world());
  check(f.dots.length >= 1 && f.dots.length < 60 && !f.dots.some(outside) && f.counts[0].n === 300, `300 on FT8 in Germany at their locators, the world: ${f.dots.length} dots, its number 300`);

  // 5. its time
  const many = Array.from({ length: 4 }, (_, i) => heard.map((s) => ({ ...s, call: `${s.call}${i}`, hi: false }))).flat();
  SkMap.crowd(many, world());
  const t0 = process.hrtime.bigint();
  for (let i = 0; i < 10; i++) SkMap.crowd(many, world());
  const ms = Number(process.hrtime.bigint() - t0) / 1e7;
  check(ms < 60, `${many.length} stations laid in ${ms.toFixed(1)} ms`);
  console.log(failed ? `map-crowd: ${failed} FAILED` : 'map-crowd: ok');
  process.exit(failed ? 1 : 0);
})();
