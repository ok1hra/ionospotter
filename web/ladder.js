// ladder.js — the bands' table, the parts the station's Status (app.js
// renderStatus) and the IonoSpotter Server's page (server-app.js drawModes)
// share: the modes in their order, the heat map of the continents beside the
// bands, the eyes and their small menu, the chips of the filters that are on.
// What is filtered is the DX cluster's (dxc.js): one filter for the page.
// Each page draws its own rows — the station from its status, the server from
// its stations' spots — into a table #ladder.
'use strict';

const EYE_ON = SkTheme.icon('eye'), EYE_OFF = SkTheme.icon('eyeoff');

// The modes of the band ladder, in its bars' order, each with its colour
// class (m-cw …); whether one is counted is the page's one mode filter,
// kept by dxc.js with the DX cluster's Mode column. The keyboard modes
// first, then the beacons and FT8/FT4 (Dan, 2026-12-05)
const LADDER_MODES = [['CW', 'cw'], ['RTTY', 'rtty'], ['JTTY', 'jtty'], ['JS8', 'js8'], ['OHF', 'ohf'], ['WSPR', 'wspr'], ['FT8', 'ft8'], ['FT4', 'ft4']];
const modeOn = (m) => typeof Dxc === 'undefined' || Dxc.modeOn(m);
// a continent the eye over the heat map leaves out (the DX cluster keeps it,
// beside its Country filter): out of the counts, the heat map, the map, the cluster
const contOn = (c) => typeof Dxc === 'undefined' || Dxc.contOn(c);

// The heatmap beside the bands: per band, per continent, the calls heard in
// 30 min — spotted (CW, RTTY: the spots list) or decoded by WSPR (its
// stations' newest decode on the band); each call once, at its strongest.
// A call's weight is how loud it came in (as the map's heat: 0.5 at 0 dB,
// 1.5 at 40 dB and more; WSPR's dB in 2500 Hz from −30 to +10).
const CONT = ['EU', 'NA', 'SA', 'AS', 'AF', 'OC'];
const CONT_NAME = { EU: 'Europe', AS: 'Asia', AF: 'Africa', NA: 'North America', SA: 'South America', OC: 'Oceania' };
const HOW_OF = { RTTY: 'rtty', JTTY: 'jtty', OHF: 'ohf', JS8: 'js8', FT8: 'ft8', FT4: 'ft8', WSPR: 'wspr' };
const HOW_NAME = { wspr: 'WSPR', ft8: 'FT8/FT4', js8: 'JS8', jtty: 'JTTY', ohf: 'OHF' };
function heatByBand(bands, per, w, ageS) {
  const now = Date.now() / 1000, out = new Map();
  const add = (band, call, how, w, db) => {
    const m = out.get(band), c = typeof Cont !== 'undefined' ? Cont.of(call) : '';
    if (!m || !c) return;
    const x = m.get(c);
    x.calls.add(call);
    x[how].add(call);
    if (!(x.w.get(call) >= w)) x.w.set(call, w);
    if (db != null && !(x.top && x.top.w >= w)) x.top = { call, db, how, w };
  };
  const wt = (db) => 0.5 + Math.max(0, Math.min(40, Number(db) || 0)) / 40;
  for (const b of bands) {
    out.set(b, new Map(CONT.map((c) => [c, { calls: new Set(), cw: new Set(), rtty: new Set(), jtty: new Set(), ohf: new Set(), ft8: new Set(), js8: new Set(), wspr: new Set(), w: new Map(), top: null }])));
    for (const s of per(b)) {
      // FT8/FT4's and JS8's SNR are in 2500 Hz (down to −24 and −28 dB): weighed as WSPR's
      const how = HOW_OF[s.mode] || 'cw';
      add(b, s.call, how, how === 'js8' || how === 'ft8' || how === 'wspr' ? wt(Number(s.snr) + 30) : wt(s.snr), s.snr);
    }
  }
  for (const s of (w && w.stations) || []) {
    for (const [band, t] of Object.entries(s.seen || {})) {
      if (now - t > ageS) continue;
      const db = s.band === band ? s.snr : s.best;          // its newest there, else its best
      add(band, s.call, 'wspr', wt(Number(db) + 30), db);
    }
  }
  return out;
}
// a band's cells: empty, each with its tip; how open the band is to each
// continent goes to rows[] for the heat map drawn over them. Open, not how
// busy: two loud stations through say the band is open (there is just no
// one else on), so it saturates fast and does not scale to the busiest
// cell — 1 − e^(−Σweight/1.5): one weak station ~0.3, two loud ~0.85.
function heatCells(m, rows, dim, ageMin) {
  const t = [];
  const cells = CONT.map((c) => {
    const x = m && m.get(c), n = x ? x.calls.size : 0;
    const sw = x ? [...x.w.values()].reduce((a, v) => a + v, 0) : 0;
    t.push(n ? 1 - Math.exp(-sw / 1.5) : 0);
    if (!contOn(c)) return `<td class="hm x" title="${CONT_NAME[c]}: left out (the eye over the column)"></td>`;
    if (!n) return `<td class="hm" title="${CONT_NAME[c]}: none in ${ageMin} min"></td>`;
    const parts = [['CW', x.cw], ['RTTY', x.rtty], ['JTTY', x.jtty], ['JS8', x.js8], ['OHF', x.ohf], ['WSPR', x.wspr], ['FT8/FT4', x.ft8]].filter(([, s]) => s.size)
      .map(([k, s]) => `${k} ${s.size}`).join(', ');
    const some = [...x.calls].slice(0, 12).join(' ') + (n > 12 ? ' …' : '');
    const top = x.top ? ` · loudest ${esc(x.top.call)} ${x.top.db} dB${HOW_NAME[x.top.how] ? ` (${HOW_NAME[x.top.how]})` : ''}` : '';
    return `<td class="hm" title="${CONT_NAME[c]}: ${n} station${n > 1 ? 's' : ''} in ${ageMin} min (${parts})${top} — ${esc(some)}"></td>`;
  }).join('');
  rows.push({ t, dim });
  return cells;
}
// The heat map over the continents' cells: a round blob at each cell's
// centre, the strongest one at a point wins (no sum: neighbours do not
// brighten each other), so it runs smooth from cell to cell; the map's
// colours (SkMap.heatColor: blue, green, yellow, red). A band paused: half.
const ladderHeat = { rows: [], cv: null };
// a blob's width in cells (its sigma), and how far past the cells the edge
// one is still seen: its strength at the canvas's edge is under the 0.02 drawn
const HEAT_SIGMA = 0.38, HEAT_REACH = 0.58;
function drawLadderHeat() {
  const tab = document.querySelector('#ladder'), side = tab && tab.parentElement;   // a resize can come before the page's $
  if (!side) return;
  let cv = ladderHeat.cv;
  if (!cv) { cv = ladderHeat.cv = document.createElement('canvas'); cv.className = 'ladder-heat'; side.appendChild(cv); }
  const cells = [...tab.querySelectorAll('tr:not(.head-row):not(.sum)')].map((tr) => [...tr.querySelectorAll('td.hm')]);
  const color = typeof SkMap !== 'undefined' && SkMap.heatColor;
  if (!cells.length || !cells[0].length || !color) { cv.hidden = true; return; }
  const sr = side.getBoundingClientRect(), a = cells[0][0].getBoundingClientRect();
  const z = cells[cells.length - 1], b = z[z.length - 1].getBoundingClientRect();
  // the canvas reaches past the cells — as far as a blob does, over the pad
  // columns and under what stands beside them (Dan, 2026-12-27: Europe's was
  // cut at its left; app.css .ladder-heat has the other cells over it),
  // and a little over the head and under the last row — and fades out there
  const px0 = Math.ceil(HEAT_REACH * a.width), py0 = 10;
  const iw = b.right - a.left, ih = b.bottom - a.top;
  const W = Math.round(iw + 2 * px0), H = Math.round(ih + 2 * py0);
  if (iw <= 0 || ih <= 0) { cv.hidden = true; return; }
  cv.hidden = false;
  // (the column scrolls on its own in a low, wide window: the canvas sits in its content)
  Object.assign(cv.style, { left: `${a.left - px0 - sr.left + side.scrollLeft}px`, top: `${a.top - py0 - sr.top + side.scrollTop}px`, width: `${W}px`, height: `${H}px` });
  // the blobs: each cell's centre and share, in the canvas's px
  const blobs = [];
  cells.forEach((row, j) => row.forEach((td, i) => {
    const r = ladderHeat.rows[j], t = r ? r.t[i] : 0;
    if (!t) return;
    const c = td.getBoundingClientRect();
    blobs.push({ x: (c.left + c.right) / 2 - a.left + px0, y: (c.top + c.bottom) / 2 - a.top + py0, t, dim: r.dim });
  }));
  const cw = a.width, ch = cells.length > 1 ? (b.bottom - a.top) / cells.length : a.height;
  // wide enough that neighbours meet halfway, narrow enough that a strong
  // cell does not cover the next (an ellipse in a tall cell)
  const sx = HEAT_SIGMA * cw, sy = HEAT_SIGMA * ch, kx = 1 / (2 * sx * sx), ky = 1 / (2 * sy * sy), rx = 3 * sx, ry = 3 * sy;
  const step = 2, w = Math.ceil(W / step), h = Math.ceil(H / step);
  cv.width = w; cv.height = h;
  const g = cv.getContext('2d'), img = g.createImageData(w, h);
  // 1 over the cells, down to 0 at the canvas's edge (smoothstep)
  const edge = (p, lo, hi, m) => {
    const d = p < lo ? (lo - p) / m : p > hi ? (p - hi) / m : 0;
    const u = Math.max(0, 1 - d);
    return u * u * (3 - 2 * u);
  };
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const px = (x + 0.5) * step, py = (y + 0.5) * step;
      const fade = edge(py, py0, py0 + ih, py0);
      if (!fade) continue;
      let best = 0, dim = false;
      for (const o of blobs) {
        const dx = px - o.x, dy = py - o.y;
        if (dx > rx || dx < -rx || dy > ry || dy < -ry) continue;
        const v = o.t * Math.exp(-dx * dx * kx - dy * dy * ky);
        if (v > best) { best = v; dim = o.dim; }
      }
      if (best < 0.02) continue;
      const [r, gg, bb] = color(best);
      const al = Math.min(0.85, 0.25 + 0.6 * best) * Math.min(1, best / 0.08) * (dim ? 0.5 : 1) * fade;
      img.data.set([r, gg, bb, Math.round(255 * al)], (y * w + x) * 4);
    }
  }
  g.putImageData(img, 0, 0);
}
window.addEventListener('resize', () => drawLadderHeat());

// A click on an eye (a mode in the legend, a band, a continent over the heat
// map) opens a small menu by it (Dan, 2026-11-28): OFF — this one out (ON
// while it is out), ONLY — this one alone, the rest of its group out, ALL —
// the whole group back. The menu lives in <body>: the ladder is redrawn
// with every status.
const EYE_KIND = {
  mode: { is: (k) => Dxc.modeOn(k), set: (k, v) => Dxc.setMode(k, v), name: (k) => k, all: 'every mode' },
  band: { is: (k) => Dxc.bandOn(k), set: (k, v) => Dxc.setBand(k, v), name: (k) => k, all: 'every band' },
  cont: { is: (k) => Dxc.contOn(k), set: (k, v) => Dxc.setCont(k, v), name: (k) => CONT_NAME[k] || k, all: 'every continent' },
  // the server's page alone: a station (its QTH list, #qth)
  src: { is: (k) => Dxc.srcOn(k), set: (k, v) => Dxc.setSrc(k, v), name: (k) => k, all: 'every station' },
};
// the buttons that open it: in the bands' table, and in the server's list of stations
const EYE_BTN = '#ladder button[data-mode], #ladder button[data-cont], #ladder button[data-band], #qth button[data-src]';
let eyeMenu = null;
function closeEyeMenu() { if (eyeMenu) { eyeMenu.remove(); eyeMenu = null; } }
function openEyeMenu(btn, kind, key) {
  closeEyeMenu();
  const K = EYE_KIND[kind], on = K.is(key), name = K.name(key);
  // the group as the ladder shows it: is this one alone, is every one on
  const keys = [...document.querySelectorAll(EYE_BTN)].map((b) => b.dataset[kind]).filter(Boolean);
  const only = on && keys.every((k) => k === key || !K.is(k)), all = keys.every((k) => K.is(k));
  const where = 'the bands, the heat map, the map and the DX cluster';
  eyeMenu = document.createElement('div');
  eyeMenu.className = 'fmenu eyemenu';
  eyeMenu.dataset.kind = kind;
  eyeMenu.dataset.key = key;
  eyeMenu.innerHTML = `<div class="fm-t">${esc(name)}</div><div class="fm-act">` +
    `<button type="button" data-eye="toggle" title="${esc(on ? `leave ${name} out of ${where}` : `count ${name} again`)}">${on ? 'OFF' : 'ON'}</button>` +
    `<button type="button" data-eye="only"${only ? ' class="on"' : ''} title="${esc(`${name} alone: ${K.all} else left out`)}">ONLY</button>` +
    `<button type="button" data-eye="all"${all ? ' class="on"' : ''} title="${esc(`${K.all} counted`)}">ALL</button></div>`;
  document.body.appendChild(eyeMenu);
  const r = btn.getBoundingClientRect();
  eyeMenu.style.left = `${Math.max(8, Math.min(innerWidth - eyeMenu.offsetWidth - 8, r.left + scrollX))}px`;
  eyeMenu.style.top = `${r.bottom + scrollY + 4}px`;
  eyeMenu.querySelector('button').focus({ preventScroll: true });
}
// a click on one of them: its menu, or — the same one again — closed; false when it was none of them
function eyeClick(e) {
  const btn = e.target.closest(EYE_BTN);
  if (!btn || typeof Dxc === 'undefined') return false;
  const kind = ['mode', 'cont', 'band', 'src'].find((k) => btn.dataset[k]), key = btn.dataset[kind];
  if (eyeMenu && eyeMenu.dataset.kind === kind && eyeMenu.dataset.key === key) closeEyeMenu();
  else openEyeMenu(btn, kind, key);
  return true;
}
document.addEventListener('click', (e) => {
  if (!eyeMenu) return;
  const t = e.target.closest('button[data-eye]');
  if (t && eyeMenu.contains(t)) {
    const { kind, key } = eyeMenu.dataset, K = EYE_KIND[kind];
    closeEyeMenu();
    if (t.dataset.eye === 'toggle') K.set(key, !K.is(key));       // 'sk-filter' redraws
    else if (t.dataset.eye === 'only') Dxc.setOnly(kind, key);
    else Dxc.setAll(kind);
    return;
  }
  if (!eyeMenu.contains(e.target) && !e.target.closest(EYE_BTN)) closeEyeMenu();
});
document.addEventListener('keydown', (e) => { if (e.key === 'Escape') closeEyeMenu(); });

// The filters that are on, in words (Dxc.chips), each with its × (data-unchip), and
// at their end every filter off at once (.lad-clear) — `word` before them
const filterChips = (list, word) => '<div class="lad-chips" role="group" aria-label="the filters on now">' +
  (list.length ? `<span class="lc-h">${word}:</span>` : '') +
  list.map((c) => `<span class="fchip" title="${esc(c.tip)}">${esc(c.text)}<button type="button" data-unchip="${esc(c.id)}" ` +
    `aria-label="${esc(`remove this filter: ${c.text}`)}">${SkTheme.icon('close')}</button></span>`).join('') +
  '<button type="button" class="small lad-clear" title="every filter off: the modes, the bands, the continents, the age (back to 30 min) and the DX ' +
  'cluster\'s columns — the map, the bands and the cluster show everything again">clear all</button></div>';
