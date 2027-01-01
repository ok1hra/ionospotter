// worldmap.js — the IonoSpotter Server's map: the whole Earth across the page
// (Dan, 2026-12-27: with spots from many QTHs a map centred on one of them
// says nothing about the others). Longitude and latitude at one scale (plate
// carrée, the locator's own grid): 2 : 1, every place on it, the meridians
// upright. Two kinds of things stand on it and never look alike: a spotter's
// QTH — a green diamond with its call on a plate, at its locator — and a
// station spotted — a dot in its band's colour (a ring: not calling CQ) at its
// DXCC or its own locator, those of one place fanned out around it.
//
// No line joins them: with every station's spots at once they would be a
// tangle. Only while the page is filtered to one QTH does each of its spots
// get its path, the great circle — curved here, as a straight line is not the
// way the signal went.
//
// The geography (a call's place, distance, the sun) and the colours are the
// station's own map's (map.js, SkMap); this file only draws. The view — the
// zoom, where it is moved — is not kept: the page opens with the whole world.
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
'use strict';

const WorldMap = (() => {
  const rad = (d) => (d * Math.PI) / 180, deg = (r) => (r * 180) / Math.PI;
  const wrap = (d) => ((((d + 180) % 360) + 360) % 360) - 180;
  const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, v));
  const text = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const LAYERS = ['grayline', 'borders', 'prefixes', 'lines', 'dots', 'calls', 'db', 'heat'];
  const ZMAX = 24;

  // ---- state ---------------------------------------------------------------------------
  const opt = { grayline: true, borders: true, prefixes: true, lines: true, dots: true, calls: true, db: false, heat: false };
  try { Object.assign(opt, JSON.parse(localStorage.getItem('skworld') || '{}')); } catch (e) { /* the defaults */ }
  const save = () => { try { localStorage.setItem('skworld', JSON.stringify(Object.fromEntries(LAYERS.map((k) => [k, !!opt[k]])))); } catch (e) { /* private window */ } };
  let el = null, bar = null, foot = null, cv = null, read = null, pick = () => {};
  let spots = [], qths = [], only = '', homeLon = 0;
  // the view: z = 1 the whole world; lon, lat its middle; k px a degree (set by fit)
  const v = { W: 0, H: 0, z: 1, lon: null, lat: 0, k: 1 };
  let marks = [], pins = [], heat = [], counts = [];

  // the height: half the width; no more than the window has between the bar over the map and the line under it — then the world stands in
  // the middle and goes on at its sides, dimmed
  function fit() {
    const W = Math.max(280, Math.round(el.clientWidth));
    const tabs = parseFloat(getComputedStyle(document.documentElement).getPropertyValue('--shell-tabs')) || 0;
    const over = el.getBoundingClientRect().top + window.scrollY;
    const H = Math.round(Math.min(W / 2, Math.max(320, window.innerHeight - over - tabs - Math.min(40, foot.offsetHeight))));
    v.W = W; v.H = H;
    if (v.lon === null) v.lon = homeLon;
    settle();
  }
  function settle() {                               // the scale, and the middle kept where no pole is passed
    v.k = Math.min(v.W / 360, v.H / 180) * v.z;
    const half = v.H / 2 / v.k;
    v.lat = half >= 90 ? 0 : clamp(v.lat, half - 90, 90 - half);
    v.lon = wrap(v.lon);
  }
  const X = (lon) => v.W / 2 + wrap(lon - v.lon) * v.k;
  const Y = (lat) => v.H / 2 - (lat - v.lat) * v.k;
  const edges = () => [Math.max(0, v.W / 2 - 180 * v.k), Math.min(v.W, v.W / 2 + 180 * v.k)];   // the one world the marks stand in
  function inv(x, y) {
    const [l, r] = edges(), lat = v.lat - (y - v.H / 2) / v.k;
    return x < l || x > r || Math.abs(lat) > 90 ? null : { lat, lon: wrap(v.lon + (x - v.W / 2) / v.k) };
  }

  // ---- the ground ------------------------------------------------------------------------
  // map50.js's outlines as paths in degrees, once: a ring over the date line runs on past 180°
  // (drawn again a world further), Antarctica's is closed under the pole
  let land = null, coast = null, borders = null;
  function paths() {
    if (land || typeof LAND_OUTLINES === 'undefined') return;
    land = new Path2D();
    coast = new Path2D();                             // as the land, without the line that closes Antarctica under the pole
    borders = new Path2D();
    for (const ring of LAND_OUTLINES) {
      if (ring.length < 3) continue;
      let off = 0, was = ring[0][1], x = 0;
      land.moveTo(was / 100, -ring[0][0] / 100);
      coast.moveTo(was / 100, -ring[0][0] / 100);
      for (const [la, lo] of ring.slice(1)) {
        if (lo - was > 18000) off -= 360; else if (was - lo > 18000) off += 360;
        was = lo;
        x = lo / 100 + off;
        land.lineTo(x, -la / 100);
        coast.lineTo(x, -la / 100);
      }
      if (Math.abs(x - ring[0][1] / 100) > 180) { land.lineTo(x, 90); land.lineTo(ring[0][1] / 100, 90); } else coast.closePath();
      land.closePath();
    }
    for (const line of typeof COUNTRY_BORDERS === 'undefined' ? [] : COUNTRY_BORDERS) {
      line.forEach(([la, lo], i) => {
        if (i && Math.abs(lo - line[i - 1][1]) < 18000) borders.lineTo(lo / 100, -la / 100); else borders.moveTo(lo / 100, -la / 100);
      });
    }
  }
  // each copy of the world the canvas shows (its own, and what is over the date line)
  function worlds(fn) {
    const half = v.W / 2 / v.k;
    for (let n = Math.floor((v.lon - half - 180) / 360) - 1; n <= Math.ceil((v.lon + half + 180) / 360); n++) {
      const x = v.W / 2 + (360 * n - v.lon) * v.k;      // where that world's Greenwich is
      if (x + 200 * v.k > 0 && x - 200 * v.k < v.W) fn(x);
    }
  }
  function drawGround(g, dpr) {
    paths();
    g.fillStyle = SkTheme.c('--map-sea');
    g.fillRect(0, 0, v.W, v.H);
    g.strokeStyle = SkTheme.a('--text-3', 0.14); g.lineWidth = 1;
    const step = v.k > 24 ? 10 : v.k > 1.8 ? 30 : 60;
    for (let lo = -180; lo < 180; lo += step) { const x = Math.round(X(lo)) + 0.5; g.beginPath(); g.moveTo(x, 0); g.lineTo(x, v.H); g.stroke(); }
    for (let la = -90 + step; la < 90; la += step) { const y = Math.round(Y(la)) + 0.5; g.beginPath(); g.moveTo(0, y); g.lineTo(v.W, y); g.stroke(); }
    if (land) {
      worlds((x) => {
        g.save();
        g.setTransform(dpr * v.k, 0, 0, dpr * v.k, dpr * x, dpr * Y(0));
        g.fillStyle = SkTheme.c('--map-land'); g.strokeStyle = SkTheme.c('--map-border'); g.lineWidth = 0.7 / v.k; g.lineJoin = 'round';
        g.fill(land); g.stroke(coast);
        if (opt.borders) { g.strokeStyle = SkTheme.a('--text-3', v.k > 6 ? 0.4 : 0.26); g.lineWidth = 0.6 / v.k; g.stroke(borders); }
        g.restore();
      });
    }
    if (opt.grayline) drawNight(g);
  }
  // the night by the sun's altitude, a pixel a degree, once a minute; the canvas smooths it
  let night = null, nightAt = 0;
  function drawNight(g) {
    const minute = Math.floor(Date.now() / 60000), sun = SkMap.subsolar(minute * 60);
    if (minute !== nightAt) {
      night = document.createElement('canvas');
      night.width = 360; night.height = 180;
      const c = night.getContext('2d'), img = c.createImageData(360, 180), [r, gg, b] = SkTheme.rgb('--well');
      for (let y = 0; y < 180; y++) {
        for (let x = 0; x < 360; x++) {
          const alt = SkMap.sunAlt(89.5 - y, x - 179.5, sun);
          if (alt < 1) img.data.set([r, gg, b, Math.round(255 * (alt <= -5 ? 0.5 : (0.5 * (1 - alt)) / 6))], (y * 360 + x) * 4);
        }
      }
      c.putImageData(img, 0, 0);
      nightAt = minute;
    }
    g.imageSmoothingEnabled = true;
    worlds((x) => g.drawImage(night, x - 180 * v.k, Y(90), 360 * v.k, 180 * v.k));
    g.fillStyle = SkTheme.c('--watch');               // the sun overhead
    g.beginPath(); g.arc(X(sun.lon), Y(sun.lat), v.k < 2 ? 3 : 5, 0, 7); g.fill();
  }
  // last, where nothing else stands: a prefix under a call reads as a part of it
  function drawPrefixes(g, boxes) {
    if (typeof DXCC_PREFIX_LABELS === 'undefined') return;
    const fs = v.k > 20 ? 12 : v.k > 9 ? 11 : 10, max = clamp(Math.round((v.W * v.H) / 13000), 6, 90), placed = [];
    const all = DXCC_PREFIX_LABELS.map((r) => [r[0], r[1], r[2], r[3], false]);
    if (v.k > 11 && typeof STATE_ABBR_LABELS !== 'undefined') for (const r of STATE_ABBR_LABELS) all.push([r[0], r[1], r[2], r[3] * 40, true]);
    g.font = SkTheme.font(fs, true); g.textAlign = 'center'; g.textBaseline = 'middle';
    for (const [la, lo, t, , state] of all.sort((a, b) => b[3] - a[3])) {
      if (placed.length >= max) break;
      const x = X(lo / 100), y = Y(la / 100), w = g.measureText(t).width / 2 + 5, h = fs / 2 + 3;
      if (x < w || x > v.W - w || y < h || y > v.H - h) continue;
      if (placed.some((o) => Math.abs(o[0] - x) < o[2] + w && Math.abs(o[1] - y) < o[3] + h)) continue;
      if (hits([x - w + 3, y - h + 2, x + w - 3, y + h - 2], boxes) || marks.some((m) => m.r && Math.abs(m.x - x) < w + m.r - 3 && Math.abs(m.y - y) < h + m.r - 2)) continue;
      placed.push([x, y, w, h]);
      g.fillStyle = SkTheme.a('--text-2', state ? 0.34 : 0.46);
      g.fillText(t, x, y);
    }
    g.textAlign = 'start'; g.textBaseline = 'alphabetic';
  }

  // ---- one QTH's paths ---------------------------------------------------------------------
  const unit = (lat, lon) => [Math.cos(rad(lat)) * Math.cos(rad(lon)), Math.cos(rad(lat)) * Math.sin(rad(lon)), Math.sin(rad(lat))];
  function circle(from, to) {                          // the great circle, a point every 3°
    const a = unit(from.lat, from.lon), b = unit(to.lat, to.lon);
    const w = Math.acos(clamp(a[0] * b[0] + a[1] * b[1] + a[2] * b[2], -1, 1)), sw = Math.sin(w);
    if (w < 1e-4 || sw < 1e-6) return [];
    const n = Math.max(2, Math.ceil(deg(w) / 3));
    return Array.from({ length: n + 1 }, (_, i) => {
      const p = Math.sin(w * (1 - i / n)) / sw, q = Math.sin((w * i) / n) / sw;
      const x = p * a[0] + q * b[0], y = p * a[1] + q * b[1], z = p * a[2] + q * b[2];
      return { lat: deg(Math.atan2(z, Math.hypot(x, y))), lon: deg(Math.atan2(y, x)) };
    });
  }
  function drawPath(g, from, to) {
    let was = wrap(from.lon - v.lon);
    const pts = circle(from, to).map((p) => {
      was += wrap(p.lon - v.lon - was);                // on past the map's edge, not back across it
      return [v.W / 2 + was * v.k, Y(p.lat)];
    });
    if (!pts.length) return;
    const xs = pts.map((p) => p[0]), lo = Math.min(...xs), hi = Math.max(...xs), [l, r] = edges();
    for (const off of [-360 * v.k, 0, 360 * v.k]) {
      if (hi + off < l || lo + off > r) continue;
      g.beginPath();
      pts.forEach((p, i) => (i ? g.lineTo(p[0] + off, p[1]) : g.moveTo(p[0] + off, p[1])));
      g.stroke();
    }
  }

  // ---- the labels ----------------------------------------------------------------------------
  // A label beside its dot; without room there, a short leader out from the middle of its place (the DXCC's
  // point); without room at all none — the dot stays, and the zoom makes room. A crowded country's come after
  // everyone else's: the DX keep their calls.
  const hits = (b, list) => list.some((o) => b[0] < o[2] && b[2] > o[0] && b[1] < o[3] && b[3] > o[1]);
  function cross(p, q, r, t) {
    const o = (a, b, c) => Math.sign((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]));
    return o(p, q, r) * o(p, q, t) < 0 && o(r, t, p) * o(r, t, q) < 0;
  }
  // first: the marked and the watched calls alone, before the countries' numbers; then the others
  function placeLabels(g, boxes, leaders, first) {
    // the dots in cells of 32 px: a label asks only those around it
    const grid = new Map(), cell = (x, y) => `${x >> 5},${y >> 5}`;
    for (const m of marks) { const c = cell(m.x, m.y); if (!grid.has(c)) grid.set(c, []); grid.get(c).push(m); }
    const dots = (b, own) => {
      for (let i = (b[0] - 8) >> 5; i <= (b[2] + 8) >> 5; i++) {
        for (let j = (b[1] - 8) >> 5; j <= (b[3] + 8) >> 5; j++) {
          for (const m of grid.get(`${i},${j}`) || []) if (m !== own && b[0] < m.x + m.r && b[2] > m.x - m.r && b[1] < m.y + m.r && b[3] > m.y - m.r) return true;
        }
      }
      return false;
    };
    const [l, r] = edges(), out = (b) => b[0] < l + 2 || b[2] > r - 2 || b[1] < 2 || b[3] > v.H - 2;
    const free = (b, own) => !out(b) && !hits(b, boxes) && !dots(b, own);
    let missed = 0;
    for (const m of marks.filter(({ s }) => (first ? s.hi || s.watch : (opt.calls || opt.db) && !s.hi && !s.watch)).sort((a, b) => !!b.s.hi - !!a.s.hi || !!a.c.count - !!b.c.count || (b.s.snr ?? -99) - (a.s.snr ?? -99))) {
      const s = m.s, must = first;
      if (missed > 160 && !must) break;               // a full map: the rest would be tried in vain
      const call = opt.calls || must ? s.call : '';
      g.font = SkTheme.font(12, true);
      const wc = call ? g.measureText(call).width : 0, db = opt.db && s.snr != null ? `${call ? ' ' : ''}${Math.round(s.snr)}` : '';
      if (!call && !db) continue;
      g.font = SkTheme.font(12);
      const w = wc + (db ? g.measureText(db).width : 0) + 2, phi = m.n > 1 ? m.th : 0;
      let at = null, line = null;
      for (const left of Math.cos(phi) < 0 ? [true, false] : [false, true]) {
        const x = left ? m.x - m.r - 3 - w : m.x + m.r + 3, b = [x, m.y - 7, x + w, m.y + 6];
        if (free(b, m)) { at = b; break; }
      }
      for (const d of at ? [] : must ? [18, 30, 44, 60, 80, 105, 135] : [18, 30, 44]) {
        for (const f of must ? [0, 0.35, -0.35, 0.8, -0.8, 1.4, -1.4, 2.2, -2.2, 3.1] : [0, 0.35, -0.35, 0.8, -0.8]) {
          const a = phi + f, ux = Math.cos(a), uy = Math.sin(a), ax = m.x + ux * d, ay = m.y + uy * d;
          const x = ux < -0.2 ? ax - w : ux > 0.2 ? ax : ax - w / 2, y = Math.abs(ux) > 0.2 ? ay - 7 : uy < 0 ? ay - 13 : ay;
          const b = [x, y, x + w, y + 13], p = [m.x + ux * (m.r + 1), m.y + uy * (m.r + 1)], q = [ax, ay];
          if (free(b, m) && !leaders.some(([c, e]) => cross(p, q, c, e))) { at = b; line = [p, q]; break; }
        }
        if (at) break;
      }
      if (!at && !must) { missed++; continue; }
      if (!at) at = [m.x + m.r + 3, m.y - 7, m.x + m.r + 3 + w, m.y + 6];
      boxes.push(at);
      const col = s.hi ? SkTheme.c('--text') : s.watch ? SkTheme.c('--watch') : SkMap.bandColor(s.band);
      g.globalAlpha = 1 - Math.min(1, s.age / 1800) * 0.5;
      if (line) { leaders.push(line); g.strokeStyle = col; g.lineWidth = 0.8; g.beginPath(); g.moveTo(...line[0]); g.lineTo(...line[1]); g.stroke(); }
      g.textBaseline = 'middle';
      g.lineWidth = 3; g.lineJoin = 'round'; g.strokeStyle = SkTheme.a('--map-sea', 0.75);
      const y = (at[1] + at[3]) / 2 + 0.5;
      if (call) { g.font = SkTheme.font(12, true); g.strokeText(call, at[0] + 1, y); g.fillStyle = col; g.fillText(call, at[0] + 1, y); }
      if (db) { g.font = SkTheme.font(12); g.strokeText(db, at[0] + 1 + wc, y); g.fillStyle = col; g.fillText(db, at[0] + 1 + wc, y); }
      g.textBaseline = 'alphabetic';
      g.globalAlpha = 1;
    }
  }

  // ---- the QTHs --------------------------------------------------------------------------------
  // each a diamond at its locator (two of one square side by side), its call on a plate where there is room
  // P(q): where on the map, null = off it; room(b): a plate may stand there
  function layPins(g, boxes, R, P, room) {
    const pins = [], d = 2 * R + 2;
    for (const q of [...qths].sort((a, b) => (b.call === only) - (a.call === only) || b.on - a.on)) {
      const at = P(q);
      if (!at) continue;
      let [x, y] = at;
      for (let i = 1; i < 60 && pins.some((p) => Math.abs(p.x - x) + Math.abs(p.y - y) < d); i++) {
        const a = i * 2.39996, r = (d / 1.6) * Math.sqrt(i);
        x = at[0] + r * Math.cos(a); y = at[1] + r * Math.sin(a);
      }
      pins.push({ q, x, y, r: R, plate: null });
      boxes.push([x - R, y - R, x + R, y + R]);
    }
    g.font = SkTheme.font(12, true);
    for (const p of pins) {
      const w = g.measureText(p.q.call).width + 8, h = 16, o = p.r + 3;
      const tries = [[o, -h / 2], [-o - w, -h / 2], [-w / 2, -o - h], [-w / 2, o], [o, -h - 2], [o, 2], [-o - w, -h - 2], [-o - w, 2]];
      for (const [dx, dy] of tries) {
        const b = [p.x + dx, p.y + dy, p.x + dx + w, p.y + dy + h];
        if (!room(b) || hits(b, boxes)) continue;
        p.plate = b;
        boxes.push(b);
        break;
      }
    }
    return pins;
  }
  function placePins(g, boxes) {
    const R = v.k < 2 ? 5 : 7, [l, r] = edges();
    pins = layPins(g, boxes, R, (q) => {
      const x = X(q.lon), y = Y(q.lat);
      return y < -R || y > v.H + R || x < -R || x > v.W + R ? null : [x, y];
    }, (b) => b[0] >= l && b[2] <= r && b[1] >= 0 && b[3] <= v.H);
  }
  function diamond(g, x, y, r) { g.beginPath(); g.moveTo(x, y - r); g.lineTo(x + r, y); g.lineTo(x, y + r); g.lineTo(x - r, y); g.closePath(); }
  function drawPins(g, list = pins) {
    for (const p of [...list].reverse()) {
      const sel = p.q.call === only;
      diamond(g, p.x, p.y, p.r + 2); g.fillStyle = SkTheme.c('--map-sea'); g.fill();
      diamond(g, p.x, p.y, p.r);
      if (p.q.on) { g.fillStyle = SkTheme.c('--ok'); g.fill(); }
      g.lineWidth = 1.5; g.strokeStyle = SkTheme.c(sel ? '--text' : p.q.on ? '--ok' : '--text-3'); g.stroke();
      if (sel) { diamond(g, p.x, p.y, p.r + 5); g.stroke(); }
      if (!p.plate) continue;
      const [x, y, x2, y2] = p.plate;
      g.fillStyle = sel ? SkTheme.c('--text') : SkTheme.a('--layer-1', 0.92);
      g.fillRect(x, y, x2 - x, y2 - y);
      g.fillStyle = SkTheme.c(sel ? '--text-inverse' : p.q.on ? '--text' : '--text-3');
      g.font = SkTheme.font(12, true); g.textBaseline = 'middle';
      g.fillText(p.q.call, x + 4, (y + y2) / 2 + 0.5);
      g.textBaseline = 'alphabetic';
    }
  }

  // ---- the heat map: the DXCCs by their stations and how strong, as the station's own (map.js) --------
  function drawHeat(g) {
    const by = new Map();
    for (const s of spots) {
      if (!s.where) continue;
      const k = `${s.where.lat},${s.where.lon}`, snr = Number(s.snr) || 0;
      if (!by.has(k)) by.set(k, { lat: s.where.lat, lon: s.where.lon, name: s.where.name, prefix: s.where.prefix, n: 0, w: 0, snr: 0 });
      const d = by.get(k);
      d.n++; d.snr += snr; d.w += 0.5 + clamp(snr, 0, 40) / 40;
    }
    heat = [...by.values()].map((d) => ({ ...d, snr: d.snr / d.n, x: X(d.lon), y: Y(d.lat), u: unit(d.lat, d.lon) }));
    const sigma = Math.max(250, (26 * 111) / v.k) / 6371, k2 = 1 / (2 * sigma * sigma), cut = Math.cos(Math.min(Math.PI, 4 * sigma));
    const step = Math.max(4, Math.round(v.W / 240)), w = Math.ceil(v.W / step), h = Math.ceil(v.H / step), sum = new Float32Array(w * h);
    let max = 0;
    for (let j = 0; j < h; j++) {
      for (let i = 0; i < w; i++) {
        const q = inv((i + 0.5) * step, (j + 0.5) * step);
        if (!q) continue;
        const [x, y, z] = unit(q.lat, q.lon);
        let t = 0;
        for (const d of heat) {
          const dot = x * d.u[0] + y * d.u[1] + z * d.u[2];
          if (dot >= cut) t += d.w * Math.exp(-(2 - 2 * dot) * k2);
        }
        sum[j * w + i] = t;
        if (t > max) max = t;
      }
    }
    if (!(max > 0)) return;
    const c = document.createElement('canvas');
    c.width = w; c.height = h;
    const cg = c.getContext('2d'), img = cg.createImageData(w, h), lm = Math.log1p(max);
    for (let p = 0; p < w * h; p++) {
      const t = Math.log1p(sum[p]) / lm;
      if (t >= 0.02) img.data.set([...SkMap.heatColor(t), Math.round(255 * Math.min(0.62, 0.18 + 0.5 * t) * Math.min(1, t / 0.08))], p * 4);
    }
    cg.putImageData(img, 0, 0);
    g.imageSmoothingEnabled = true;
    g.drawImage(c, 0, 0, w * step, h * step);
  }

  // ---- drawing ---------------------------------------------------------------------------------
  // as many dots a country as it has room for, the rest in its number: the station's own map does the same (SkMap.crowd)
  function placeDots() {
    const { dots, counts } = SkMap.crowd(spots, { k: v.k, wide: (lat) => 1 / Math.max(0.3, Math.cos(rad(lat))), P: (lat, lon) => {
      const x = X(lon), y = Y(lat);
      return x < -80 || x > v.W + 80 || y < -80 || y > v.H + 80 ? null : [x, y];
    } });
    for (const d of dots) d.r = opt.dots || d.s.hi || d.s.watch ? Math.max(1.4, d.r) : 0;
    return { dots: dots.sort((a, b) => (a.s.snr ?? -99) - (b.s.snr ?? -99)), counts };     // the strongest on top
  }
  function draw(moving) {
    if (!el || !el.clientWidth) return;                // the page shows the azimuthal map, or another page
    fit();
    const dpr = devicePixelRatio || 1;
    if (cv.width !== Math.round(v.W * dpr) || cv.height !== Math.round(v.H * dpr)) {
      cv.width = Math.round(v.W * dpr); cv.height = Math.round(v.H * dpr);
      cv.style.width = `${v.W}px`; cv.style.height = `${v.H}px`;
    }
    const g = cv.getContext('2d'), [l, r] = edges(), boxes = [];
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    drawGround(g, dpr);
    marks = []; heat = []; counts = [];
    placePins(g, boxes);
    g.save();
    g.beginPath(); g.rect(l, 0, r - l, v.H); g.clip();
    if (opt.heat) drawHeat(g);
    else {
      const laid = placeDots();
      marks = laid.dots;
      const from = only && opt.lines ? qths.find((q) => q.call === only) : null;
      for (const m of from ? marks : []) {
        g.globalAlpha = 0.75 - Math.min(1, m.s.age / 1800) * 0.45;
        g.strokeStyle = SkMap.bandColor(m.s.band); g.lineWidth = m.s.hi ? 2 : 0.8;
        drawPath(g, from, m.s.where);
      }
      for (const m of marks) {
        const { s, x, y } = m;
        if (!m.r) continue;
        g.globalAlpha = 1 - Math.min(1, s.age / 1800) * 0.6;
        if (s.nocq) { g.strokeStyle = SkMap.bandColor(s.band); g.lineWidth = 1.5; g.beginPath(); g.arc(x, y, Math.max(1.4, m.r - 0.7), 0, 7); g.stroke(); }
        else { g.fillStyle = SkMap.bandColor(s.band); g.beginPath(); g.arc(x, y, m.r, 0, 7); g.fill(); }
        g.globalAlpha = 1;
        if (s.watch) { g.strokeStyle = SkTheme.c('--watch'); g.lineWidth = 2; g.beginPath(); g.arc(x, y, m.r + 3, 0, 7); g.stroke(); }
        if (s.hi) { g.strokeStyle = SkTheme.c('--text'); g.lineWidth = 1.5; g.beginPath(); g.arc(x, y, m.r + (s.watch ? 6 : 4), 0, 7); g.stroke(); }
      }
      g.globalAlpha = 1;
      if (!moving) {
        const leaders = [];
        placeLabels(g, boxes, leaders, true);
        counts = SkMap.placeCounts(g, laid.counts, marks, boxes, leaders, (b) => b[0] >= l + 2 && b[2] <= r - 2 && b[1] >= 2 && b[3] <= v.H - 2, v.k);
        placeLabels(g, boxes, leaders, false);
        SkMap.drawCounts(g, counts);
      }
    }
    if (opt.prefixes && !moving) drawPrefixes(g, boxes);
    drawPins(g);
    g.restore();
    if (l > 0) {                                      // the world going on at its sides
      g.fillStyle = SkTheme.a('--bg', 0.78);
      g.fillRect(0, 0, l, v.H); g.fillRect(r, 0, v.W - r, v.H);
    }
    el.classList.toggle('zoomed', v.z > 1);
    drawBar();
    if (last && !read.hidden) hover(...last);
  }
  let raf = 0, calm = 0;
  const redraw = () => { cancelAnimationFrame(raf); raf = requestAnimationFrame(() => draw()); };
  function moved() {                                  // while it moves without the calls' labels, then with them
    cancelAnimationFrame(raf);
    raf = requestAnimationFrame(() => draw(true));
    clearTimeout(calm);
    calm = setTimeout(redraw, 160);
  }

  // ---- the bar over it, the line under it ---------------------------------------------------------
  const WHY = { lines: 'the paths from a QTH to what it heard — they come once the page shows one station: click its diamond, or its name in the list beside the map' };
  function drawBar() {
    for (const b of bar.querySelectorAll('[data-o]')) {
      const k = b.dataset.o;
      if (b.dataset.was === undefined) b.dataset.was = b.title;
      const none = k === 'lines' ? !only || opt.heat : opt.heat && ['dots', 'calls', 'db'].includes(k);
      b.disabled = none;
      b.classList.toggle('on', !!opt[k] && !none);
      b.setAttribute('aria-pressed', String(!!opt[k] && !none));
      b.title = !none ? b.dataset.was : k === 'lines' && !opt.heat ? WHY.lines : 'not while the heat map is on';
    }
    bar.querySelector('[data-z="0"]').classList.toggle('on', v.z === 1);
    bar.querySelector('[data-z="-1"]').disabled = v.z <= 1;
    bar.querySelector('[data-z="1"]').disabled = v.z >= ZMAX;
    const un = spots.filter((s) => !s.where).length, away = qths.length;
    const drawn = marks.filter((m) => m.x >= 0 && m.x <= v.W && m.y >= 0 && m.y <= v.H).length, some = !opt.heat && drawn < spots.length - un;
    foot.querySelector('.wm-n').title = some ? SkMap.someText : '';
    foot.querySelector('.wm-n').textContent = `${some ? `${drawn} of ` : ''}${spots.length} station${spots.length === 1 ? '' : 's'}${un ? ` (${un} of no known country)` : ''} · ${away} QTH${away === 1 ? '' : 's'}`;
    foot.querySelector('.wm-ring').hidden = !spots.some((s) => s.nocq);
  }
  function zoomBy(f, x = v.W / 2, y = v.H / 2) {
    const lon = v.lon + (x - v.W / 2) / v.k, lat = v.lat - (y - v.H / 2) / v.k;
    v.z = clamp(v.z * f, 1, ZMAX);
    if (v.z < 1.02) v.z = 1;
    v.k = Math.min(v.W / 360, v.H / 180) * v.z;
    v.lon = lon - (x - v.W / 2) / v.k;                // what was under the pointer stays there
    v.lat = lat + (y - v.H / 2) / v.k;
    settle();
    moved();
  }
  function pan(dx, dy) { v.lon -= dx / v.k; v.lat += dy / v.k; settle(); moved(); }

  // ---- the pointer ----------------------------------------------------------------------------------
  const near = (list, x, y, d) => list.reduce((b, m) => { const q = Math.hypot(m.x - x, m.y - y); return q < d && (!b || q < b.q) ? { m, q } : b; }, null);
  const pinAt = (x, y, list = pins) => (near(list, x, y, 12) || { m: list.find((p) => p.plate && x >= p.plate[0] && x <= p.plate[2] && y >= p.plate[1] && y <= p.plate[3]) }).m;
  const pinText = (s) => `<span class="spot"><b>${text(s.call)}</b> ${text(s.loc)}${s.name ? ` · ${text(s.name)}` : ''} · a spotter, <b>${s.n}</b> station${s.n === 1 ? '' : 's'} heard — click: ${s.call === only ? 'every station again' : 'only its spots, and their paths'}</span>`;
  function heardBy(s) {
    const by = [...(s.reporters || [])].sort((a, b) => (b.snr ?? -99) - (a.snr ?? -99));
    return `<span class="spot">heard by ${by.slice(0, 5).map((r) => `<b>${text(r.src)}</b>${r.snr != null ? ` ${text(r.snr)} dB` : ''}`).join(', ')}${by.length > 5 ? ` and ${by.length - 5} more` : ''}</span>`;
  }
  // The QTHs over the azimuthal map (map.js's `over`; Dan, 2026-12-29): the same diamonds with the same clicks, and
  // the paths of the one shown alone — great circles there too, straight only from the map's own centre.
  const azimuthal = {
    pins: [],
    under(g, view, boxes, lines) {
      const inside = (x, y, r) => Math.hypot(x - view.cx, y - view.cy) <= view.rr - r;
      const from = lines && only ? qths.find((q) => q.call === only) : null;
      for (const s of from ? spots : []) {
        if (!s.where) continue;
        g.globalAlpha = 0.75 - Math.min(1, s.age / 1800) * 0.45;
        g.strokeStyle = SkMap.bandColor(s.band); g.lineWidth = s.hi ? 2 : 0.8;
        g.beginPath();
        let was = null;
        for (const at of circle(from, s.where)) {
          const p = view.P(at.lat, at.lon);
          if (was && Math.hypot(p[0] - was[0], p[1] - was[1]) < view.rr) g.lineTo(...p); else g.moveTo(...p);   // past the far side of the Earth: on from its other edge
          was = p;
        }
        g.stroke();
      }
      g.globalAlpha = 1;
      this.pins = layPins(g, boxes, 6, (q) => { const p = view.P(q.lat, q.lon); return inside(...p, 0) ? p : null; },
        (b) => inside(b[0], b[1], 2) && inside(b[2], b[1], 2) && inside(b[0], b[3], 2) && inside(b[2], b[3], 2));
    },
    draw(g) { drawPins(g, this.pins); },
    hover(x, y) { const p = pinAt(x, y, this.pins); return p ? pinText(p.q) : ''; },
    more: heardBy,
    click(x, y) { const p = pinAt(x, y, this.pins); if (p) pick(p.q.call); return !!p; },
    lines: () => (only ? '' : WHY.lines),
  };
  let last = null;                                    // where the readout was asked for: the map may move under it
  function hover(x, y) {
    last = [x, y];
    const q = inv(x, y);
    read.hidden = !q;
    if (!q) return;
    const pin = pinAt(x, y), number = pin ? null : SkMap.countAt(counts, x, y), hit = pin || number ? null : near(marks, x, y, 9), h = near(heat, x, y, 24);
    cv.style.cursor = pin || hit ? 'pointer' : '';
    const from = only && qths.find((s) => s.call === only), way = from && SkMap.geo(from, q.lat, q.lon);
    const km = (d) => `${Math.round(d).toLocaleString('en-US')} km`;
    let t = `<span>LOC <b>${SkMap.llToLoc(q.lat, q.lon).slice(0, 4)}</b></span>` +
      (way ? `<span>from ${text(only)} <b>${km(way.km)}</b> <b>${Math.round(way.az)}°</b></span>` : '');
    if (pin) {
      t += pinText(pin.q);
    } else if (hit) {
      const s = hit.m.s;
      t += `<span class="spot"><b>${text(s.call)}</b> ${fmtKhz(s.khz)} ${text(s.mode)}${s.nocq ? ' (not calling CQ)' : ''}${s.where ? ` · ${text(s.where.name)}` : ''}</span>` + heardBy(s) + (hit.m.c.count ? SkMap.countText(hit.m.c.count) : '');
    } else if (number) {
      t += SkMap.countText(number);
    } else if (h) {
      t += `<span class="spot"><b>${text(h.m.prefix)}</b> ${text(h.m.name)} · <b>${h.m.n}</b> station${h.m.n === 1 ? '' : 's'} · mean SNR <b>${Math.round(h.m.snr)} dB</b></span>`;
    }
    read.innerHTML = t;
  }
  function pointer() {
    const down = new Map();
    let drag = false, gap = 0;
    const at = (e) => { const r = cv.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; };
    cv.addEventListener('pointerdown', (e) => {
      if (e.button) return;
      down.set(e.pointerId, at(e));
      drag = down.size > 1;
      gap = 0;
    });
    cv.addEventListener('pointermove', (e) => {
      const p = at(e), was = down.get(e.pointerId);
      if (!was) { hover(...p); return; }
      if (down.size === 1) {
        if (!drag && Math.hypot(p[0] - was[0], p[1] - was[1]) < 5) return;
        if (!drag) { drag = true; cv.setPointerCapture(e.pointerId); read.hidden = true; }
        pan(p[0] - was[0], p[1] - was[1]);
        down.set(e.pointerId, p);
        return;
      }
      down.set(e.pointerId, p);                       // two fingers: the zoom, about the point between them
      const [a, b] = [...down.values()], d = Math.hypot(a[0] - b[0], a[1] - b[1]);
      if (gap) zoomBy(d / gap, (a[0] + b[0]) / 2, (a[1] + b[1]) / 2);
      gap = d;
    });
    const up = (e) => { down.delete(e.pointerId); gap = 0; };
    cv.addEventListener('pointerup', up);
    cv.addEventListener('pointercancel', up);
    cv.addEventListener('pointerleave', () => { if (!down.size) read.hidden = true; });
    cv.addEventListener('click', (e) => {
      if (drag) { drag = false; return; }
      const [x, y] = at(e), pin = pinAt(x, y);
      hover(x, y);                                    // a finger has no hover: the tap says it
      if (pin) { pick(pin.q.call); return; }
      const hit = near(marks, x, y, 9);
      window.dispatchEvent(new CustomEvent('skmap-spot', { detail: hit && !hit.m.s.hi ? hit.m.s.call : '' }));
    });
    cv.addEventListener('dblclick', (e) => zoomBy(2, ...at(e)));
    // the wheel alone scrolls the page — the map is as wide as it, there would be no way past
    cv.addEventListener('wheel', (e) => {
      if (!e.ctrlKey && !e.metaKey) return;
      e.preventDefault();
      zoomBy(Math.exp(-clamp(e.deltaY, -60, 60) / 150), ...at(e));
    }, { passive: false });
    cv.addEventListener('keydown', (e) => {
      const step = { ArrowLeft: [60, 0], ArrowRight: [-60, 0], ArrowUp: [0, 60], ArrowDown: [0, -60] }[e.key];
      if (step && (v.z > 1 || step[0])) { e.preventDefault(); pan(...step); }
      else if (e.key === '+' || e.key === '=') zoomBy(1.5);
      else if (e.key === '-') zoomBy(1 / 1.5);
      else if (e.key === '0') whole();
    });
  }
  function whole() { v.z = 1; v.lon = homeLon; v.lat = 0; draw(); }

  // o: { bar, foot — the elements with the layers' buttons and the line under the map —, pick(call): a QTH clicked }
  function mount(container, o) {
    el = container; bar = o.bar; foot = o.foot; pick = o.pick || pick;
    el.innerHTML = '<canvas tabindex="0" role="img" aria-label="the world: the stations spotted and the QTHs that heard them"></canvas><div class="map-read" hidden></div>';
    cv = el.querySelector('canvas'); read = el.querySelector('.map-read');
    bar.addEventListener('click', (e) => {
      const b = e.target.closest('button[data-o], button[data-z]');
      if (!b || b.disabled) return;
      if (b.dataset.z) { const z = Number(b.dataset.z); if (z) zoomBy(z > 0 ? 1.6 : 1 / 1.6); else whole(); return; }
      opt[b.dataset.o] = !opt[b.dataset.o];
      save(); draw();
    });
    pointer();
    new ResizeObserver(redraw).observe(el.parentElement);
    addEventListener('resize', redraw);
    addEventListener('sk-fonts', redraw);
  }
  // d: { spots: [{ call, khz, mode, band, snr, age, where, reporters, nocq, hi, watch }],
  //      stations: [{ call, loc, name, lat, lon, n, on }], only: the one filtered or '', locator: the server's }
  function update(d) {
    spots = d.spots; qths = d.stations.filter((s) => Number.isFinite(s.lat)); only = d.only || '';
    const home = SkMap.locToLL(d.locator), was = homeLon;
    // the middle by where the server is, of the two that cut no continent at the map's edge: 11° E (the edge in
    // the Bering Strait), for a server about the Pacific 150° E (the edge in the Atlantic)
    homeLon = home && (home.lon > 90 || home.lon < -150) ? 150 : 11;
    if (v.lon === was && v.z === 1) v.lon = homeLon;
    draw();
  }
  return { mount, update, redraw, azimuthal };
})();
