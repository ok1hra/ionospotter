// charts.js — the few charts the statistics tab draws, in plain SVG.
//
// Specs (the dataviz method): the categorical hues in their validated fixed
// order (CSS --s1…--s8, colour follows the band, never its rank); 2 px surface
// gap between stacked segments, ≤ 24 px columns with a 4 px rounded data end;
// 2 px lines; hairline recessive grid; one y-axis per chart; text in text
// colours only; every mark has a hover/focus tooltip, values lead; one
// crosshair runs through all the charts at the bucket under the cursor.
'use strict';

const Charts = (() => {
  const NS = 'http://www.w3.org/2000/svg';
  // kept by SkTheme: asked of the browser between two cells put in, each question styles all of them again
  // (the bands' heat map took 2.7 s of it, 2026-12-29)
  const css = SkTheme.c;
  const el = (tag, attrs = {}, parent) => {
    const e = document.createElementNS(NS, tag);
    for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
    if (parent) parent.appendChild(e);
    return e;
  };
  const seriesColor = (i) => css(`--s${(i % 8) + 1}`);
  // a y-axis label at the left, and the same at the right, where the fresh
  // data are (Dan, 2026-12-04); the right one only where no second axis is
  function yLab(svg, m, W, y, text, attrs, right = true) {
    const l = el('text', { x: m.l - 6, y, 'text-anchor': 'end', ...attrs }, svg);
    l.textContent = text;
    if (right) {
      const r = el('text', { x: W - m.r + 6, y, 'text-anchor': 'start', ...attrs }, svg);
      r.textContent = text;
    }
    return l;
  }
  // one plot frame for every chart: their time axes line up under each other
  // (the right margin holds the CPU chart's second axis, and where there is room
  // for it a beacon's distance and bearing: frame() sets it, the same for one width)
  const ML = 48;
  let MR = 46;

  // ---- one crosshair for every chart -------------------------------------------------
  // The charts share their buckets (one time axis). The cursor over any of them
  // puts a vertical line at its bucket in all of them, moving together; the
  // tooltip stays with the chart under the cursor.
  const sync = new Map();                        // box → { at(i), off() }
  function syncAt(i) { for (const [box, h] of sync) { if (box.isConnected) h.at(i); else sync.delete(box); } }
  function syncOff() { for (const h of sync.values()) h.off(); }
  // a hairline at bucket centre x(i), above the marks, never in the way of the pointer
  function crossLine(box, svg, y1, y2, xOf) {
    const ln = el('line', { y1, y2, stroke: css('--text'), 'stroke-opacity': 0.45, 'stroke-width': 1,
                            visibility: 'hidden', 'pointer-events': 'none', 'shape-rendering': 'crispEdges' }, svg);
    sync.set(box, {
      at(i) { const x = xOf(i); ln.setAttribute('x1', x); ln.setAttribute('x2', x); ln.setAttribute('visibility', 'visible'); },
      off() { ln.setAttribute('visibility', 'hidden'); },
    });
  }

  // ---- scales and axes -------------------------------------------------------------
  function niceMax(v) {
    if (!(v > 0)) return 1;
    const p = 10 ** Math.floor(Math.log10(v));
    for (const m of [1, 2, 2.5, 5, 10]) if (m * p >= v) return m * p;
    return 10 * p;
  }
  const compact = (v) => v >= 1e6 ? `${+(v / 1e6).toFixed(1)}M` : v >= 1e3 ? `${+(v / 1e3).toFixed(1)}K`
    : `${+v.toFixed(v < 10 && v % 1 ? 1 : 0)}`;
  const two = (n) => String(n).padStart(2, '0');
  // The width is measured with the old chart still in, and the new one takes
  // its place in one step (Dan, 2026-12-05: Statistics jumped up and down at
  // each refresh): emptied first, the box was 0 px high while its width was
  // read, the whole page up to 600 px shorter at each chart, and a browser
  // that does not hold the place being read (Firefox turns its correction
  // off after a run of them, Safari has none, any page at its bottom) jumped.
  function frame(box, height) {
    const W = Math.max(box.clientWidth, 280);
    MR = W < 700 ? 46 : 80;
    const svg = el('svg', { viewBox: `0 0 ${W} ${height}`, height, role: 'img' });
    box.replaceChildren(svg);
    return { svg, W, H: height };
  }
  // ---- the night at the station, the plot darkened while the sun is down -------------
  // x.site { lat, lon } and x.sun { at(t) → the subsolar point, alt(lat, lon, s) → ° }
  // (map.js's formulae: the date and the place both count). Each ~3 px column of
  // the plot is shaded by its MEAN darkness over its own stretch of time: within
  // a day the dusk is a soft edge, over days soft stripes, and once a column is
  // a day or longer its shade is that day's share of the night — no thicket of
  // edges over months and years, and winter reads darker than summer. Dark from
  // the civil dusk (−6°), light from +1° (the map's grey line uses the same).
  const NIGHT_MAX = 0.38;
  let nightOn = true, nightN = 0;
  const darkness = (alt) => (alt >= 1 ? 0 : alt <= -6 ? 1 : (1 - alt) / 7);
  function night(svg, l, t, pw, ph, x, scale = 1) {
    if (!nightOn || !x.site || !x.sun || !x.step || !x.t.length || pw <= 0 || ph <= 0) return;
    const n = x.t.length, t0 = x.t[0], span = n * x.step;
    const cols = Math.max(2, Math.min(400, Math.round(pw / 3))), dt = span / cols;
    const whole = dt >= 86400, len = whole ? 86400 : dt;
    const k = whole ? 48 : Math.max(4, Math.min(24, Math.ceil(len / 900)));
    const g = el('linearGradient', { id: `night${++nightN}`, x1: 0, x2: 1, y1: 0, y2: 0 }, el('defs', {}, svg));
    for (let c = 0; c < cols; c++) {
      const from = whole ? t0 + (c + 0.5) * dt - 43200 : t0 + c * dt;
      let d = 0;
      for (let j = 0; j < k; j++) {
        d += darkness(x.sun.alt(x.site.lat, x.site.lon, x.sun.at(from + ((j + 0.5) * len) / k)));
      }
      el('stop', { offset: ((c + 0.5) / cols).toFixed(4), 'stop-color': SkTheme.c('--well'),
                   'stop-opacity': ((NIGHT_MAX * scale * d) / k).toFixed(3) }, g);
    }
    el('rect', { x: l, y: t, width: pw, height: ph, fill: `url(#${g.id})`, 'pointer-events': 'none' }, svg);
  }

  // The time axis (Dan, 2026-12-06: "the scales in whole hours or half
  // hours, with short ticks"): labels only on round UTC times — 30 min, 1, 2,
  // 3, 6, 12 h, a day, 2 days, a week, a month, a quarter, a year — the
  // finest step that leaves ~90 px a label, each with a short tick under the
  // plot at its exact time (a bucket i spans l + i·pw/n … l + (i+1)·pw/n);
  // a midnight under a day's step names the date. Shared with app.js's
  // phasing waterfall (timeTicks).
  const DAY = 86400;
  const T_STEPS = [1800, 3600, 7200, 10800, 21600, 43200, DAY, 2 * DAY, 7 * DAY];
  function timeTicks(t0, span, maxN) {
    const end = t0 + span, out = [];
    let st = T_STEPS.find((v) => span / v <= maxN);
    if (st) {
      // a week from a Monday (1970-01-01 was a Thursday: +3 days)
      const off = st === 7 * DAY ? 3 * DAY : 0;
      for (let t = Math.ceil((t0 - off) / st) * st + off; t <= end; t += st) out.push(t);
      return { step: st, t: out };
    }
    const months = [1, 3, 6, 12].find((k) => span / (k * 30.44 * DAY) <= maxN) || 24;
    const d = new Date(t0 * 1000);
    let y = d.getUTCFullYear(), mo = Math.ceil((d.getUTCMonth() + (d.getUTCDate() > 1 || t0 % DAY ? 1 : 0)) / months) * months;
    for (;;) {
      const t = Date.UTC(y + Math.floor(mo / 12), mo % 12, 1) / 1000;
      if (t > end) break;
      if (t >= t0) out.push(t);
      mo += months;
    }
    return { step: months * 30 * DAY, t: out };
  }
  function tickLabel(t, step, spanH) {
    const d = new Date(t * 1000);
    const dm = `${d.getUTCDate()}.${d.getUTCMonth() + 1}.`;
    if (step >= 28 * DAY) return spanH > 2160 && (d.getUTCMonth() === 0 || step >= 365 * DAY) ? `${dm}${d.getUTCFullYear()}` : dm;
    if (step >= DAY || t % DAY === 0) return dm;
    return `${two(d.getUTCHours())}:${two(d.getUTCMinutes())}`;
  }
  function xAxis(svg, x, l, pw, y0, H) {
    const n = x.t.length;
    if (!n || pw <= 0) return;
    const bs = x.step || (n > 1 ? x.t[1] - x.t[0] : 60), t0 = x.t[0], span = n * bs;
    const k = timeTicks(t0, span, Math.max(2, Math.floor(pw / 90)));
    for (const t of k.t) {
      const px = l + ((t - t0) / span) * pw;
      if (px < l - 0.5 || px > l + pw + 0.5) continue;
      const xx = Math.round(px) + 0.5;
      el('line', { x1: xx, x2: xx, y1: y0, y2: y0 + 5, stroke: css('--axis'), 'stroke-width': 1,
                   'shape-rendering': 'crispEdges' }, svg);
      const e = el('text', { x: Math.max(l + 14, Math.min(l + pw - 14, px)), y: H - 6, 'text-anchor': 'middle',
                             'font-size': 11, fill: css('--tick') }, svg);
      e.textContent = tickLabel(t, k.step, x.spanH);
    }
  }

  // y grid + ticks (4 lines), x ticks at ~6 positions; returns the plot area
  function axes(svg, W, H, x, yMax, left = 40, right = 8, mirrorY = true) {
    const m = { l: left, r: right, t: 6, b: 22 };
    const pw = W - m.l - m.r, ph = H - m.t - m.b;
    for (let i = 0; i <= 4; i++) {
      const v = (yMax * i) / 4, y = m.t + ph - (ph * i) / 4;
      el('line', { x1: m.l, x2: W - m.r, y1: y, y2: y, stroke: i ? css('--grid') : css('--axis'),
                   'stroke-width': 1, 'shape-rendering': 'crispEdges' }, svg);
      yLab(svg, m, W, y + 4, compact(v), { 'font-size': 11, fill: css('--tick') }, mirrorY);
    }
    xAxis(svg, x, m.l, pw, m.t + ph, H);
    return { ...m, pw, ph };
  }

  // ---- tooltip -------------------------------------------------------------------
  function tip(box) {
    let t = box.querySelector('.tip');
    if (!t) { t = document.createElement('div'); t.className = 'tip'; t.hidden = true; box.appendChild(t); }
    return {
      show(px, py, head, rows) {
        t.replaceChildren();
        const h = document.createElement('div'); h.className = 'h'; h.textContent = head; t.appendChild(h);
        for (const r of rows) {
          const d = document.createElement('div'); d.className = 'r';
          const b = document.createElement('b'); b.textContent = r.value;
          const s = document.createElement('span'); s.textContent = r.label;
          if (r.color) { const i = document.createElement('i'); i.style.background = r.color; d.appendChild(i); }
          d.append(b, s); t.appendChild(d);
        }
        t.hidden = false;
        const bw = box.clientWidth, tw = t.offsetWidth;
        t.style.left = `${Math.min(Math.max(0, px + 12), bw - tw)}px`;
        t.style.top = `${Math.max(0, py - t.offsetHeight - 8)}px`;
      },
      hide() { t.hidden = true; },
    };
  }

  // ---- the lines named at the right, where they end ---------------------------------
  // A chart with a line for each PC (Dan, 2026-12-22: "sjednotit více křivek
  // stejných hodnot do jednoho grafu s popiskami vpravo, protože tam grafy
  // začínají"): each line's name in the right margin, in its colour, at the
  // height where it ends, its last value under the name — in place of the
  // repeated ticks there. Labels that would overlap are pushed apart; where
  // two lines each do not fit, the names alone; a line that ends before the
  // range does (a worker not connected) is named fainter. A short stub at the
  // plot's edge marks where the line ends, joined to a label moved off it.
  // items: [{ name, color, values, fmt(v) → the value's text[, colorOf(v): a ramp's colour] }]
  let measureCtx = null;
  function textW(s, size) {
    if (!measureCtx) measureCtx = document.createElement('canvas').getContext('2d');
    measureCtx.font = SkTheme.font(size);
    return measureCtx.measureText(s).width;
  }
  function fitText(s, size, room) {                // cut with an ellipsis to the room
    if (textW(s, size) <= room) return s;
    let t = s;
    while (t.length > 1 && textW(`${t}…`, size) > room) t = t.slice(0, -1);
    return `${t}…`;
  }
  function endLabels(svg, W, m, ph, n, py, items) {
    const x0 = W - m.r, room = m.r - 4;
    const its = [];
    for (const q of items) {
      let k = q.values.length - 1;
      while (k >= 0 && q.values[k] == null) k--;
      if (k < 0) continue;
      its.push({ ...q, k, v: q.values[k], y: py(q.values[k]), color: q.colorOf ? q.colorOf(q.values[k]) : q.color });
    }
    if (!its.length) return;
    its.sort((a, b) => a.y - b.y);
    // a label's middle: its name above, its value under; the whole label
    // within the chart's height (the plot and the time axis' row)
    const H = m.t + ph + m.b;
    const place = (gap, lo, hi) => {
      const c = its.map((q) => Math.min(hi, Math.max(lo, q.y)));
      for (let i = 1; i < c.length; i++) c[i] = Math.max(c[i], c[i - 1] + gap);
      if (c[c.length - 1] > hi) {
        c[c.length - 1] = hi;
        for (let i = c.length - 2; i >= 0; i--) c[i] = Math.min(c[i], c[i + 1] - gap);
      }
      return c[0] >= lo - 0.5 ? c : null;
    };
    let two = true, c = place(23, 11, H - 14);
    if (!c) { two = false; c = place(12, 8, H - 4) || its.map((q) => q.y); }
    const late = Math.max(2, Math.round(n * 0.03));  // ended earlier than the range: fainter
    its.forEach((q, i) => {
      const g = el('g', { opacity: q.k < n - late ? 0.55 : 1 }, svg);
      const yc = c[i], val = q.fmt(q.v);
      el('line', { x1: x0, x2: x0 + 3, y1: q.y, y2: q.y, stroke: q.color, 'stroke-width': 2 }, g);
      if (Math.abs(yc - q.y) > 3) {
        el('line', { x1: x0 + 3, x2: x0 + 5, y1: q.y, y2: yc, stroke: q.color, 'stroke-width': 1 }, g);
      }
      const name = el('text', { x: x0 + 6, y: two ? yc - 2 : yc + 4, 'font-size': 11, 'font-weight': 700, fill: q.color }, g);
      name.textContent = fitText(q.name, 11, room - 2);
      if (two) {
        const t = el('text', { x: x0 + 6, y: yc + 10, 'font-size': 11, fill: q.color }, g);
        t.textContent = fitText(val, 11, room - 2);
      }
      el('title', {}, g).textContent = `${q.name}: ${val}`;
    });
  }

  // a series averaged with its neighbours: Gaussian weights of σ buckets, cut at
  // 3σ; a bucket without data (null: a restart, a paused mode) counts as no
  // spots — so a lone spot in a paused stretch stays a small hump, not a
  // plateau — and only where the whole window is without data is it null
  // a bucket not recorded (null: the skimmer was not running) stays a gap and
  // weighs nothing in its neighbours' means — it is no zero
  function gauss(v, sg) {
    const r = Math.ceil(3 * sg), w = [];
    for (let j = -r; j <= r; j++) w.push(Math.exp(-(j * j) / (2 * sg * sg)));
    return v.map((c, i) => {
      if (c == null) return null;
      let s = 0, ws = 0;
      for (let j = -r; j <= r; j++) {
        const x = v[i + j];
        if (x == null) continue;                 // outside, or not recorded
        s += w[j + r] * x; ws += w[j + r];
      }
      return s / ws;
    });
  }
  // the points joined by a Catmull-Rom spline (as cubic Béziers), from the first
  function curve(p) {
    let d = '';
    for (let i = 0; i < p.length - 1; i++) {
      const a = p[i - 1] || p[i], b = p[i], c = p[i + 1], e = p[i + 2] || c;
      d += `C${(b[0] + (c[0] - a[0]) / 6).toFixed(1)},${(b[1] + (c[1] - a[1]) / 6).toFixed(1)} ` +
        `${(c[0] - (e[0] - b[0]) / 6).toFixed(1)},${(c[1] - (e[1] - b[1]) / 6).toFixed(1)} ${c[0].toFixed(1)},${c[1].toFixed(1)}`;
    }
    return d;
  }

  // ---- mirrored stacked columns: CW up, RTTY down from one zero line -----------------
  // halves: [{ name, series }, …] — the first grows up, the second (if any) down.
  // Each half has its own scale, its tallest column reaching 100 % of the half.
  // log: the column's height is log10(1 + total) — the quiet hours readable
  // beside a contest peak; its bands share the column in proportion as before,
  // the grid at the powers of ten.
  // smooth: each band's values averaged with their nearest neighbours (a
  // Gaussian, σ = 1 bucket: 2 min of a day, 14 min of a week) and drawn
  // as stacked areas with round edges instead of columns; the tooltip gives
  // the averaged values. It rounds the columns off, it does not redraw the
  // chart: σ = 1/100 of the range (15 min of a day) flattened the peaks and
  // turned a quiet hour into a slope (Dan, 2026-11-30).
  //
  // A half with `bottom: true` (2026-12-13, Dan: "ohf a byt zespoda nahoru …
  // grafy proti sobe v jednom") shares the lower half with the one hanging
  // from the zero: it grows up from the bottom edge, the two on one scale
  // that never lets them meet. Each half's name stands at the left and the
  // right edge (Dan, the same day).
  function mirror(box, x, halves, fmtV, halfH = 160, log = false, smooth = false) {
    if (smooth) {
      const sg = 1;
      halves = halves.map((h) => ({ ...h, series: h.series.map((s) => ({ ...s, values: gauss(s.values, sg) })) }));
    }
    const m = { l: ML, r: MR, t: 8, b: 22 };
    const two = halves.length > 1;
    const { svg, W, H } = frame(box, m.t + halfH * (two ? 2 : 1) + m.b);
    const n = x.t.length, pw = W - m.l - m.r;
    const zero = m.t + halfH;
    const slot = pw / n, bw = Math.min(24, Math.max(1, slot - (slot > 4 ? 2 : 0)));
    const tot = halves.map((h) => x.t.map((_, i) => h.series.reduce((a, s) => a + (s.values[i] || 0), 0)));
    const max = tot.map((t) => Math.max(0, ...t) || 1);
    const kb = halves.findIndex((h, k) => k > 1 && h.bottom);      // the one from the bottom
    const kd = kb > 0 ? 1 : -1;                                     // … and the one it faces
    if (kb > 0) {                          // one scale for both: their columns never meet
      const both = x.t.map((_, i) => (log ? (1 + tot[kd][i]) * (1 + tot[kb][i]) - 1 : tot[kd][i] + tot[kb][i]));
      max[kd] = max[kb] = Math.max(0, ...both) || 1;
    }
    const baseOf = (k) => (k === kb ? zero + halfH : zero);
    const dirOf = (k) => (k === kb ? -1 : k ? 1 : -1);
    night(svg, m.l, m.t, pw, halfH * (two ? 2 : 1), x);
    // a column's length in px for a total v of half k
    const len = (k, v) => (log ? (halfH * Math.log10(1 + Math.max(0, v))) / Math.log10(1 + max[k])
      : (halfH * v) / max[k]);
    halves.forEach((h, k) => {
      const dir = dirOf(k), base = baseOf(k);                   // up for the first
      const yv = (v) => base + dir * len(k, v);
      // grid: 0, 50 %, 100 % of this half's maximum — or the powers of ten
      const marks = [];
      if (log) { for (let p = 1; p <= max[k]; p *= 10) marks.push(p); if (max[k] / marks[marks.length - 1] > 3) marks.push(max[k]); }
      else marks.push(max[k] * 0.5, max[k]);
      for (const v of (k === kb ? [] : marks)) {               // the bottom one: its facing half's marks
        const y = yv(v);
        el('line', { x1: m.l, x2: W - m.r, y1: y, y2: y, stroke: css('--grid'), 'stroke-width': 1,
                     'shape-rendering': 'crispEdges' }, svg);
        yLab(svg, m, W, y + 4, compact(v), { 'font-size': 11, fill: css('--tick') });
      }
      const ly = k === kb ? zero + halfH - 6 : k === kd ? zero + 14 : k ? zero + halfH - 6 : m.t + 12;
      h.lab = [[m.l + 6, 'start'], [W - m.r - 6, 'end']].map(([lx, anchor]) => {
        const lab = el('text', { x: lx, y: ly, 'text-anchor': anchor, 'font-size': 11, 'font-weight': 700,
                                 fill: h.color || css('--text-2'), stroke: css('--layer-1'), 'stroke-width': 3,
                                 'paint-order': 'stroke' }, svg);
        lab.textContent = h.name;
        return lab;
      });
      if (smooth) {                                            // stacked areas, round edges
        const cx = (i) => m.l + (i + 0.5) * slot;
        const acc = x.t.map(() => 0);
        let below = x.t.map((_, i) => [cx(i), base]);
        h.series.forEach((s) => {
          if (!s.values.some((v) => v > 0)) return;
          const top = x.t.map((_, i) => {
            acc[i] += s.values[i] || 0;
            return [cx(i), tot[k][i] > 0 ? base + (dir * len(k, tot[k][i]) * acc[i]) / tot[k][i] : base];
          });
          const back = [...below].reverse();
          el('path', { d: `M${top[0][0].toFixed(1)},${top[0][1].toFixed(1)}${curve(top)}` +
            `L${back[0][0].toFixed(1)},${back[0][1].toFixed(1)}${curve(back)}Z`, fill: s.color }, svg);
          below = top;
        });
        return;
      }
      for (let i = 0; i < n; i++) {
        let acc = 0;
        const x0 = m.l + i * slot + (slot - bw) / 2;
        const col = len(k, tot[k][i]);                         // the whole column; bands share it
        const top = h.series.reduce((q, s, j) => (s.values[i] > 0 ? j : q), -1);
        h.series.forEach((s, j) => {
          const v = s.values[i] || 0;
          if (v <= 0) return;
          const sl = (col * v) / tot[k][i];
          const gap = j === top ? 0 : Math.min(2, sl / 2);       // surface gap before the next one
          const ll = Math.max(0.5, sl - gap);
          const inner = base + dir * (col * acc) / tot[k][i];     // the end nearer its base
          acc += v;
          const y0 = dir > 0 ? inner : inner - ll;                // top edge of the segment
          if (j === top && ll > 4 && bw >= 6) {                   // 4 px rounded data end
            const r = 4;
            el('path', { d: dir > 0
              ? `M${x0},${y0}V${y0 + ll - r}q0,${r} ${r},${r}h${bw - 2 * r}q${r},0 ${r},-${r}V${y0}Z`
              : `M${x0},${y0 + ll}V${y0 + r}q0,-${r} ${r},-${r}h${bw - 2 * r}q${r},0 ${r},${r}V${y0 + ll}Z`,
            fill: s.color }, svg);
          } else {
            el('rect', { x: x0, y: y0, width: bw, height: ll, fill: s.color }, svg);
          }
        });
      }
    });
    el('line', { x1: m.l, x2: W - m.r, y1: zero, y2: zero, stroke: css('--axis'), 'stroke-width': 1,
                 'shape-rendering': 'crispEdges' }, svg);
    for (const h of halves) { for (const l of h.lab) svg.appendChild(l); delete h.lab; }   // above the columns
    yLab(svg, m, W, zero + 4, '0', { 'font-size': 11, fill: css('--tick') });
    xAxis(svg, x, m.l, pw, H - m.b, H);
    // hit targets: the whole slot, both halves
    const tt = tip(box);
    const plotH = halfH * (two ? 2 : 1);
    crossLine(box, svg, m.t, m.t + plotH, (i) => Math.round(m.l + (i + 0.5) * slot) + 0.5);
    for (let i = 0; i < n; i++) {
      const r = el('rect', { x: m.l + i * slot, y: m.t, width: slot, height: plotH, fill: 'transparent',
                             tabindex: -1 }, svg);
      const show = () => {
        const rows = [];
        halves.forEach((h, k) => {
          rows.push({ value: fmtV(tot[k][i]), label: `${h.name}, all bands` });
          for (const s of [...h.series].reverse()) {
            if (s.values[i] != null && s.values[i] > 0) rows.push({ value: fmtV(s.values[i]), label: `${h.name} ${s.name}`, color: s.color });
          }
        });
        tt.show(m.l + (i + 1) * slot, zero - len(0, tot[0][i]), x.label(i), rows);
        r.setAttribute('fill', SkTheme.c('--hover'));
        syncAt(i);
      };
      r.addEventListener('pointerenter', show);
      r.addEventListener('focus', show);
      r.addEventListener('pointerleave', () => { tt.hide(); r.setAttribute('fill', 'transparent'); syncOff(); });
    }
  }

  // ---- heatmap: a row per band, a cell per bucket, one-hue ramp --------------------
  function mix(a, b, t) {
    const p = (h) => [1, 3, 5].map((k) => parseInt(h.slice(k, k + 2), 16));
    const A = p(a), B = p(b);
    return `rgb(${A.map((c, i) => Math.round(c + (B[i] - c) * t)).join(',')})`;
  }
  // rows: [{ name, parts: [{ label, values | null, lo, hi }, …], off }] — a band is
  // one block, its parts stacked inside it with no gap (CW over RTTY), a gap
  // between bands. Each part label has its own ramp and its own maximum. off: per
  // bucket the share (0–1) the band was paused (the thermal guard) — a faint red
  // over the whole block (0.1–0.3), the deeper the longer; load: the same for
  // the CW v4 guard, amber over the CW strip alone.
  // A band: its name over its block with a rule across (the bands never run
  // together), then a strip a mode, the mode named left of it (Dan,
  // 2026-11-30: which strip is which was not to be seen)
  function heat(box, x, rows, fmtV, what) {
    const partH = 13, bandGap = 4, headH = 15;
    const np = Math.max(1, ...rows.map((r) => r.parts.length));
    const blockH = partH * np, rowH = headH + blockH + bandGap;
    const { svg, W, H } = frame(box, rows.length * rowH + 26);
    const m = { l: ML, r: MR, t: 2 };
    const n = x.t.length, pw = W - m.l - m.r, cw = pw / n;
    const max = {};
    for (const r of rows) for (const p of r.parts) {
      if (!p.values) continue;
      max[p.label] = Math.max(max[p.label] || 1, ...p.values.filter((v) => v != null));
    }
    const gap = cw > 4 ? 1 : 0;
    const tt = tip(box);
    rows.forEach((r, j) => {
      const yy = m.t + j * rowH + headH;
      const t = el('text', { x: m.l, y: yy - 4, 'font-size': 12, 'font-weight': 700, fill: css('--text') }, svg);
      t.textContent = r.name;
      el('line', { x1: m.l + 8 + 7.5 * r.name.length, x2: m.l + pw - gap, y1: yy - 8.5, y2: yy - 8.5,
                   stroke: css('--grid'), 'stroke-width': 1 }, svg);
      r.parts.forEach((p, k) => {
        const py = yy + k * partH;
        yLab(svg, m, W, py + partH / 2 + 3.5, p.label, { 'font-size': 10, fill: p.color || css('--text-2') });
        if (!p.values) {                                         // the band does not decode it
          el('rect', { x: m.l, y: py, width: pw - gap, height: partH, fill: css('--grid'), opacity: 0.5 }, svg);
          return;
        }
        const lo = css(p.lo), hi = css(p.hi);
        p.values.forEach((v, i) => {
          if (v == null) return;
          const c = el('rect', { x: m.l + i * cw, y: py, width: Math.max(0.5, cw - gap), height: partH,
                                 fill: mix(lo, hi, Math.sqrt(v / max[p.label])) }, svg);
          c.addEventListener('pointerenter', () => {
            tt.show(m.l + (i + 1) * cw, py, `${r.name} ${p.label} · ${x.label(i)}`, [{ value: fmtV(v), label: what }]);
            c.setAttribute('stroke', css('--text'));
          });
          c.addEventListener('pointerleave', () => { tt.hide(); c.removeAttribute('stroke'); });
        });
      });
    });
    // the shared crosshair: the bucket under the cursor anywhere in the rows
    const plotB = m.t + rows.length * rowH - bandGap;
    xAxis(svg, x, m.l, n * cw, plotB, H);
    night(svg, m.l, m.t, pw, plotB - m.t, x, 0.6);   // over the cells (they fill the plot), lighter
    // the pauses over the night: they must read in any light
    rows.forEach((r, j) => {
      if (!r.off) return;
      const yy = m.t + j * rowH + headH;
      r.off.forEach((f, i) => {
        if (!(f > 0)) return;
        const c = el('rect', { x: m.l + i * cw, y: yy, width: Math.max(0.5, cw - gap), height: blockH,
                               fill: css('--bad'), opacity: (0.1 + 0.2 * Math.min(1, f)).toFixed(2) }, svg);   // muted: a note, not an alarm
        c.addEventListener('pointerenter', () => {
          tt.show(m.l + (i + 1) * cw, yy, `${r.name} · ${x.label(i)}`,
                  [{ value: `${Math.round(100 * f)} %`, label: 'of the time off — the thermal guard' }]);
          c.setAttribute('stroke', css('--text'));
        });
        c.addEventListener('pointerleave', () => { tt.hide(); c.removeAttribute('stroke'); });
      });
    });
    // the CW v4 guard's pauses: amber over the CW strip alone (it pauses CW only)
    rows.forEach((r, j) => {
      const k = r.parts.findIndex((p) => p.label === 'CW');
      if (!r.load || k < 0) return;
      const py = m.t + j * rowH + headH + k * partH;
      r.load.forEach((f, i) => {
        if (!(f > 0)) return;
        const c = el('rect', { x: m.l + i * cw, y: py, width: Math.max(0.5, cw - gap), height: partH,
                               fill: css('--warn'), opacity: (0.25 + 0.35 * Math.min(1, f)).toFixed(2) }, svg);
        c.addEventListener('pointerenter', () => {
          tt.show(m.l + (i + 1) * cw, py, `${r.name} CW · ${x.label(i)}`,
                  [{ value: `${Math.round(100 * f)} %`, label: 'of the time off — the CW v4 guard (the CPU behind)' }]);
          c.setAttribute('stroke', css('--text'));
        });
        c.addEventListener('pointerleave', () => { tt.hide(); c.removeAttribute('stroke'); });
      });
    });
    crossLine(box, svg, m.t, plotB, (i) => Math.round(m.l + (i + 0.5) * cw) + 0.5);
    svg.addEventListener('pointermove', (e) => {
      const r = svg.getBoundingClientRect(), mx = ((e.clientX - r.left) * W) / r.width;
      if (mx < m.l || mx > m.l + pw) { syncOff(); return; }
      syncAt(Math.min(n - 1, Math.max(0, Math.floor((mx - m.l) / cw))));
    });
    svg.addEventListener('pointerleave', syncOff);
    return max;
  }

  // ---- the NCDXF beacons: a row each (ncdxf.js) ---------------------------------------
  // rows: [{ name, right, az (its bearing: an arrow after it, and the degrees where the
  // margin has room), dim, hue: [the colour of each bar] in place of the ramp's, st: a letter a bucket (h heard, - listened in vain,
  // . not measured), v: [dB|null], part: [0–1|null] }]. Heard: a bar in the ramp's
  // colour, as high as the share of its turns it was heard in; listened in vain: a
  // thin line; not measured: nothing. opts: lo, hi (the ramp's ends, dB), sel (the
  // row marked), pick(name) or none, tip(row, i) → rows of the tip, head (over the right column).
  function beacons(box, x, rows, opts) {
    const rowH = 16, top = 16, barH = 12;
    const { svg, W, H } = frame(box, top + rows.length * rowH + 24);
    const l = ML, pw = W - ML - MR, n = x.t.length, cw = pw / n, gap = cw > 4 ? 1 : 0;
    const plotB = top + rows.length * rowH;
    const lo = css('--seq-lo'), hi = css('--seq-hi'), color = (v, hue) => mix(lo, hue || hi, 0.25 + 0.75 * Math.min(1, Math.max(0, (v - opts.lo) / (opts.hi - opts.lo))));
    if (opts.head) el('text', { x: W - MR + 6, y: 11, 'font-size': 10, fill: css('--tick') }, svg).textContent = opts.head;
    rows.forEach((r, j) => {
      const y = top + j * rowH, mid = y + rowH / 2, on = r.name === opts.sel;
      if (on) el('rect', { x: 0, y, width: r.az != null && MR < 60 ? W + 10 : W, height: rowH, fill: css('--layer-2') }, svg);
      const t = el('text', { x: l - 6, y: mid + 4, 'text-anchor': 'end', 'font-size': 11, 'font-weight': on ? 600 : 400, fill: r.dim ? css('--tick') : css('--text') }, svg);
      t.textContent = r.name;
      const rt = el('text', { x: r.az == null ? W - MR + 6 : W - MR + 41, y: mid + 4, 'font-size': 11, 'text-anchor': r.az == null ? 'start' : 'end', fill: css('--tick') }, svg);
      rt.textContent = r.right;
      if (r.az != null) {
        const ax = W - MR + (MR > 60 ? 73 : 50);
        if (MR > 60) el('text', { x: W - MR + 67, y: mid + 4, 'font-size': 11, 'text-anchor': 'end', fill: css('--tick') }, svg).textContent = `${r.az}°`;
        el('text', { x: ax, y: mid + 4, 'font-size': 12, 'text-anchor': 'middle', fill: css('--tick'), transform: `rotate(${r.az} ${ax} ${mid})` }, svg).textContent = '↑';
      }
      let d = '', from = -1;
      for (let i = 0; i <= n; i++) {
        const c = r.st[i];
        if (c === '-' && from < 0) from = i;
        if (c !== '-' && from >= 0) { d += `M${(l + from * cw).toFixed(1)},${mid}H${(l + i * cw - gap).toFixed(1)}`; from = -1; }
      }
      if (d) el('path', { d, stroke: css('--axis'), 'stroke-width': 1, fill: 'none', 'shape-rendering': 'crispEdges' }, svg);
      for (let i = 0; i < n; i++) {
        if (r.v[i] == null) continue;
        const h = Math.max(4, Math.round(barH * (r.part[i] ?? 1)));
        el('rect', { x: (l + i * cw).toFixed(2), y: y + (rowH - h) / 2, width: Math.max(0.8, cw - gap).toFixed(2), height: h, fill: color(r.v[i], r.hue && r.hue[i]) }, svg);
      }
    });
    xAxis(svg, x, l, pw, plotB, H);
    night(svg, l, top, pw, plotB - top, x, 0.6);
    crossLine(box, svg, top, plotB, (i) => Math.round(l + (i + 0.5) * cw) + 0.5);
    const tt = tip(box), mark = el('rect', { x: 0, width: W, height: rowH, fill: 'none', stroke: css('--axis'), 'pointer-events': 'none', visibility: 'hidden' }, svg);
    const at = (e) => {
      const q = svg.getBoundingClientRect(), mx = ((e.clientX - q.left) * W) / q.width, my = ((e.clientY - q.top) * H) / q.height;
      return { j: Math.floor((my - top) / rowH), i: mx < l || mx > l + pw ? -1 : Math.min(n - 1, Math.floor((mx - l) / cw)), my };
    };
    const hit = el('rect', { x: 0, y: top, width: W, height: plotB - top, fill: 'transparent', ...(opts.pick ? { style: 'cursor:pointer' } : {}) }, svg);
    hit.addEventListener('pointermove', (e) => {
      const { j, i } = at(e), r = rows[j];
      if (!r) return;
      mark.setAttribute('y', top + j * rowH);
      mark.setAttribute('visibility', 'visible');
      if (i < 0) { tt.hide(); syncOff(); return; }
      syncAt(i);
      tt.show(l + (i + 0.5) * cw, top + j * rowH, `${r.name} · ${x.label(i)}`, opts.tip(r, i));
    });
    hit.addEventListener('pointerleave', () => { tt.hide(); mark.setAttribute('visibility', 'hidden'); syncOff(); });
    hit.addEventListener('click', (e) => { const r = rows[at(e).j]; if (r && opts.pick) opts.pick(r.name); });
  }

  // ---- stacked areas under a total line, crosshair tooltip --------------------------
  // layers: [{ name, values, color }] stacked from zero (a bucket where any layer is
  // null draws no area); total: the line on top. right: { name, values, color, fmtV }
  // — a second quantity as a line on its own scale, the right axis in its colour.
  // opts.yMax: the scale's top fixed (a disk's size), not the data's highest.
  // opts.mark: { value, label } — a level to compare with (a memory limit),
  // dashed, inside the scale. opts.tipRows: [{ name, values, fmtV }] — more
  // rows in the tip, drawn nowhere (a part of a part: the huge pages).
  // layers: { name, color, values[, opacity][, hatch: stripes in its colour] }
  let hatchSeq = 0;
  // opts.more: [{ name, color, values, dash, fmtV(v, i) }] — further lines on the
  // left scale over the stack (another PC's total, a part drawn apart), each on
  // a dark halo so it reads over the layers; opts.ends: { name } — the total
  // (named so) and those lines named at the right where they end (endLabels;
  // not beside a second scale, which holds the right margin)
  function area(box, x, layers, total, fmtV, totalName, right, opts = {}) {
    const { svg, W, H } = frame(box, 180);
    const lmore = opts.more || [];
    const ends = opts.ends && !right ? opts.ends : null;
    const markV = opts.mark && opts.mark.value > 0 ? opts.mark.value : null;
    const yMax = opts.yMax > 0 ? opts.yMax : niceMax(Math.max(0, markV || 0, ...total.filter((v) => v != null),
      ...lmore.flatMap((q) => q.values.filter((v) => v != null))));
    const a = axes(svg, W, H, x, yMax, ML, MR, !right && !ends);
    night(svg, a.l, a.t, a.pw, a.ph, x);
    const n = x.t.length, px = (i) => a.l + ((i + 0.5) * a.pw) / n,
      py = (v) => a.t + a.ph - (a.ph * Math.min(v, yMax)) / yMax;
    const ok = (i) => layers.every((l) => l.values[i] != null);
    const base = new Array(n).fill(0);
    for (const l of layers) {
      let d = '';
      for (let i = 0; i < n;) {
        if (!ok(i)) { i++; continue; }
        let j = i;
        while (j + 1 < n && ok(j + 1)) j++;
        const up = [], lo = [];
        for (let k = i; k <= j; k++) {
          up.push(`${px(k).toFixed(1)},${py(base[k] + l.values[k]).toFixed(1)}`);
          lo.push(`${px(k).toFixed(1)},${py(base[k]).toFixed(1)}`);
        }
        if (i === j) {                                         // a lone bucket: a thin bar
          const w = Math.max(1, a.pw / n / 2);
          d += `M${(px(i) - w).toFixed(1)},${py(base[i]).toFixed(1)}V${py(base[i] + l.values[i]).toFixed(1)}` +
               `H${(px(i) + w).toFixed(1)}V${py(base[i]).toFixed(1)}Z`;
        } else {
          d += `M${up.join('L')}L${lo.reverse().join('L')}Z`;
        }
        i = j + 1;
      }
      if (d && l.hatch) {                                       // hatched in its colour: another PC's part
        const id = `hatch${++hatchSeq}`;
        const pat = el('pattern', { id, patternUnits: 'userSpaceOnUse', width: 6, height: 6, patternTransform: 'rotate(45)' },
          el('defs', {}, svg));
        el('rect', { width: 6, height: 6, fill: l.color, 'fill-opacity': 0.3 }, pat);
        el('rect', { width: 3, height: 6, fill: l.color, 'fill-opacity': 0.95 }, pat);
        el('path', { d, fill: `url(#${id})`, stroke: l.color, 'stroke-width': 0.8, 'stroke-opacity': 0.9 }, svg);
      } else if (d) el('path', { d, fill: l.color, 'fill-opacity': l.opacity ?? 0.8, stroke: 'none' }, svg);
      for (let i = 0; i < n; i++) if (ok(i)) base[i] += l.values[i];
    }
    let d = '', pen = false;
    total.forEach((v, i) => {
      if (v == null) { pen = false; return; }
      d += `${pen ? 'L' : 'M'}${px(i).toFixed(1)},${py(v).toFixed(1)}`;
      pen = true;
    });
    const ink = css('--text');
    el('path', { d, fill: 'none', stroke: ink, 'stroke-width': 1.5, 'stroke-linejoin': 'round',
                 'stroke-opacity': 0.75 }, svg);
    const halo = css('--layer-1') || css('--bg');
    for (const q of lmore) {                       // the other lines on this scale, over the stack
      let qd = '', qp = false;
      q.values.forEach((v, i) => {
        if (v == null) { qp = false; return; }
        qd += `${qp ? 'L' : 'M'}${px(i).toFixed(1)},${py(v).toFixed(1)}`;
        qp = true;
        if (q.values[i - 1] == null && q.values[i + 1] == null) el('circle', { cx: px(i), cy: py(v), r: 2, fill: q.color }, svg);
      });
      const dash = q.dash ? { 'stroke-dasharray': q.dash } : {};
      el('path', { d: qd, fill: 'none', stroke: halo, 'stroke-width': 4.5, 'stroke-opacity': 0.85,
                   'stroke-linejoin': 'round', 'stroke-linecap': 'round', ...dash }, svg);
      el('path', { d: qd, fill: 'none', stroke: q.color, 'stroke-width': 2, 'stroke-linejoin': 'round',
                   'stroke-linecap': 'round', ...dash }, svg);
    }
    if (ends) {
      endLabels(svg, W, a, a.ph, n, py, [
        { name: ends.name, color: ink, values: total, fmt: (v) => fmtV(v) },
        ...lmore.map((q) => ({ name: q.name, color: q.color, values: q.values, fmt: (v) => fmtV(v) })),
      ]);
    }
    if (markV != null) {                           // a level to compare with: dashed
      const my = Math.round(py(markV)) + 0.5;
      el('line', { x1: a.l, x2: a.l + a.pw, y1: my, y2: my, stroke: css('--bad'), 'stroke-width': 1,
                   'stroke-dasharray': '5 4', 'shape-rendering': 'crispEdges' }, svg);
      const t = el('text', { x: a.l + 4, y: my - 4, 'font-size': 11, fill: css('--bad') }, svg);
      t.textContent = opts.mark.label;
    }
    let ry = null;
    // right.more: further lines on the same right scale (each its colour, `dash`)
    const rMore = (right && right.more) || [];
    if (right) {                                   // the second scale, at the right
      const rMax = niceMax(Math.max(0, ...[right, ...rMore].flatMap((q) => q.values.filter((v) => v != null))));
      ry = (v) => a.t + a.ph - (a.ph * Math.min(v, rMax)) / rMax;
      for (let i = 0; i <= 4; i++) {
        const t = el('text', { x: W - a.r + 6, y: a.t + a.ph - (a.ph * i) / 4 + 4, 'font-size': 11,
                               fill: right.color }, svg);
        t.textContent = right.fmtTick ? right.fmtTick((rMax * i) / 4) : compact((rMax * i) / 4);
      }
      let rd = '', rp = false;
      right.values.forEach((v, i) => {
        if (v == null) { rp = false; return; }
        rd += `${rp ? 'L' : 'M'}${px(i).toFixed(1)},${ry(v).toFixed(1)}`;
        rp = true;
      });
      el('path', { d: rd, fill: 'none', stroke: right.color, 'stroke-width': 2, 'stroke-linejoin': 'round',
                   'stroke-linecap': 'round' }, svg);
      for (const q of rMore) {
        let qd = '', qp = false;
        q.values.forEach((v, i) => {
          if (v == null) { qp = false; return; }
          qd += `${qp ? 'L' : 'M'}${px(i).toFixed(1)},${ry(v).toFixed(1)}`;
          qp = true;
        });
        el('path', { d: qd, fill: 'none', stroke: q.color, 'stroke-width': 1.5, 'stroke-linejoin': 'round',
                     ...(q.dash ? { 'stroke-dasharray': q.dash } : {}) }, svg);
      }
    }
    crossLine(box, svg, a.t, a.t + a.ph, (i) => Math.round(px(i)) + 0.5);
    const tt = tip(box);
    const hit = el('rect', { x: a.l, y: a.t, width: a.pw, height: a.ph, fill: 'transparent' }, svg);
    hit.addEventListener('pointermove', (e) => {
      const r = svg.getBoundingClientRect();
      const mx = ((e.clientX - r.left) * W) / r.width;
      const i = Math.min(n - 1, Math.max(0, Math.floor(((mx - a.l) * n) / a.pw)));
      syncAt(i);
      const rows = [{ value: total[i] == null ? 'no data' : fmtV(total[i]), label: totalName }];
      if (ok(i)) for (const l of [...layers].reverse()) rows.push({ value: fmtV(l.values[i]), label: l.name, color: l.color });
      else if (total[i] != null) rows.push({ value: '–', label: 'no split recorded' });
      for (const q of lmore) rows.push({ value: q.values[i] == null ? '–' : (q.fmtV || fmtV)(q.values[i], i), label: q.name, color: q.color });
      if (right) rows.push({ value: right.values[i] == null ? '–' : right.fmtV(right.values[i]), label: right.name, color: right.color });
      for (const q of rMore) if (q.values[i] != null) rows.push({ value: (q.fmtV || right.fmtV)(q.values[i]), label: q.name, color: q.color });
      for (const t of opts.tipRows || []) if (t.values[i] != null) rows.push({ value: t.fmtV(t.values[i]), label: t.name });
      tt.show((px(i) * r.width) / W, (py(total[i] ?? 0) * r.height) / H, x.label(i), rows);
    });
    hit.addEventListener('pointerleave', () => { tt.hide(); syncOff(); });
  }

  // ---- stacked columns: few buckets (a young spot database's hours, a
  // month's days) — an area between two or three points says nothing ------------------
  // layers as area()'s; each bucket a column ≤ 24 px, the parts 2 px apart,
  // the top one rounded 4 px; the tip and the crosshair as area()'s.
  function columns(box, x, layers, total, fmtV, totalName) {
    const { svg, W, H } = frame(box, 180);
    const yMax = niceMax(Math.max(0, ...total.filter((v) => v != null)));
    const a = axes(svg, W, H, x, yMax, ML, MR, true);
    night(svg, a.l, a.t, a.pw, a.ph, x);
    const n = x.t.length, bw = a.pw / n, cw = Math.max(2, Math.min(24, bw * 0.72));
    const px = (i) => a.l + (i + 0.5) * bw, hy = (v) => (a.ph * Math.min(v, yMax)) / yMax;
    const base = a.t + a.ph;
    for (let i = 0; i < n; i++) {
      if (!total[i]) continue;
      const parts = layers.map((l) => ({ v: l.values[i] || 0, color: l.color })).filter((p) => p.v > 0);
      let y = base;
      parts.forEach((p, k) => {
        const h = hy(p.v), top = k === parts.length - 1, gap = top ? 0 : 2;
        const x0 = px(i) - cw / 2, y1 = y - h, hh = Math.max(0.5, h - gap);
        if (top) {
          const r = Math.min(4, cw / 2, hh);
          el('path', { d: `M${x0},${y}V${y1 + r}Q${x0},${y1} ${x0 + r},${y1}H${x0 + cw - r}Q${x0 + cw},${y1} ${x0 + cw},${y1 + r}V${y}Z`,
                       fill: p.color }, svg);
        } else {
          el('rect', { x: x0, y: y1 + gap, width: cw, height: hh, fill: p.color }, svg);
        }
        y = y1;
      });
    }
    crossLine(box, svg, a.t, a.t + a.ph, (i) => Math.round(px(i)) + 0.5);
    const tt = tip(box);
    const hit = el('rect', { x: a.l, y: a.t, width: a.pw, height: a.ph, fill: 'transparent' }, svg);
    hit.addEventListener('pointermove', (e) => {
      const r = svg.getBoundingClientRect();
      const mx = ((e.clientX - r.left) * W) / r.width;
      const i = Math.min(n - 1, Math.max(0, Math.floor(((mx - a.l) * n) / a.pw)));
      syncAt(i);
      const rows = [{ value: total[i] == null ? 'no data' : fmtV(total[i]), label: totalName }];
      for (const l of [...layers].reverse()) if (l.values[i]) rows.push({ value: fmtV(l.values[i]), label: l.name, color: l.color });
      tt.show((px(i) * r.width) / W, ((base - hy(total[i] || 0)) * r.height) / H, x.label(i), rows);
    });
    hit.addEventListener('pointerleave', () => { tt.hide(); syncOff(); });
  }

  // ---- one quantity as a line on its own scale (not from zero) ---------------------
  let rampN = 0;
  function rampAt(ramp, v) {                       // the colour at v, mixed between the stops
    if (v <= ramp[0][0]) return ramp[0][1];
    for (let k = 1; k < ramp.length; k++) {
      if (v <= ramp[k][0]) return mix(ramp[k - 1][1], ramp[k][1], (v - ramp[k - 1][0]) / (ramp[k][0] - ramp[k - 1][0]));
    }
    return ramp[ramp.length - 1][1];
  }
  // opts: { name, color, fmtV, fmtTick, height, minSpan, ramp, zero } — the scale
  // spans the values' range rounded out to tens, at least minSpan wide; zero: from
  // 0 up (a quantity, as memory, read against nothing). ramp:
  // [[value, '#rrggbb'], …] ascending — the line takes the colour of its height
  // (a gradient up the plot), the dots too. more: [{ name, color, values }] —
  // other lines on the same scale, each in its colour, in the tip too. ends:
  // { name } — every line named at the right where it ends (endLabels), the
  // main one so, in place of the repeated ticks there.
  function line(box, x, values, opts) {
    const { svg, W, H } = frame(box, opts.height || 110);
    const more = opts.more || [];
    const ends = opts.ends || null;
    const v = [values, ...more.map((o) => o.values)].flat().filter((y) => y != null);
    const span = opts.minSpan || 20;
    let lo = v.length ? Math.floor(Math.min(...v) / 10) * 10 : 0;
    let hi = v.length ? Math.ceil(Math.max(...v) / 10) * 10 : span;
    if (opts.mark) { lo = Math.min(lo, Math.floor(opts.mark.value / 10) * 10); hi = Math.max(hi, Math.ceil(opts.mark.value / 10) * 10); }
    if (opts.zero) { lo = 0; hi = Math.max(hi, span); }
    else if (hi - lo < span) { const c = (hi + lo) / 2; lo = Math.floor((c - span / 2) / 10) * 10; hi = lo + span; }
    const m = { l: ML, r: MR, t: 6, b: 22 };
    const pw = W - m.l - m.r, ph = H - m.t - m.b, n = x.t.length;
    const px = (i) => m.l + ((i + 0.5) * pw) / n, py = (y) => m.t + ph - (ph * (y - lo)) / (hi - lo);
    night(svg, m.l, m.t, pw, ph, x);
    for (let i = 0; i <= 2; i++) {
      const y = lo + ((hi - lo) * i) / 2, yy = py(y);
      el('line', { x1: m.l, x2: W - m.r, y1: yy, y2: yy, stroke: i ? css('--grid') : css('--axis'),
                   'stroke-width': 1, 'shape-rendering': 'crispEdges' }, svg);
      yLab(svg, m, W, yy + 4, opts.fmtTick(y), { 'font-size': 11, fill: opts.ramp || ends ? css('--tick') : opts.color }, !ends);
    }
    xAxis(svg, x, m.l, pw, m.t + ph, H);
    // events (opts.events: [{ i, label, short }]): a red line through the
    // plot at that bucket — the Red Pitaya's restarts; the ↻ and its short
    // words are drawn over the pointer's rect (below), the label in the tip
    const evs = opts.events || [];
    for (const e of evs) {
      const ex = Math.round(px(e.i)) + 0.5;
      el('line', { x1: ex, x2: ex, y1: m.t, y2: m.t + ph, stroke: css('--bad'), 'stroke-width': 1.5,
                   'stroke-dasharray': '3 3', 'shape-rendering': 'crispEdges' }, svg);
    }
    if (opts.mark) {                               // a level to compare with: dashed
      const my = Math.round(py(opts.mark.value)) + 0.5;
      el('line', { x1: m.l, x2: W - m.r, y1: my, y2: my, stroke: css('--bad'), 'stroke-width': 1,
                   'stroke-dasharray': '5 4', 'shape-rendering': 'crispEdges' }, svg);
      el('title', {}, svg).textContent = opts.mark.label;
    }
    let d = '', pen = false;
    values.forEach((y, i) => {
      if (y == null) { pen = false; return; }
      d += `${pen ? 'L' : 'M'}${px(i).toFixed(1)},${py(y).toFixed(1)}`;
      pen = true;
    });
    const at = (y) => (opts.ramp ? rampAt(opts.ramp, y) : opts.color);
    let stroke = opts.color;
    if (opts.ramp) {                               // bottom → top: the ramp's colours
      const id = `ramp${++rampN}`, g = el('linearGradient', { id, gradientUnits: 'userSpaceOnUse',
        x1: 0, x2: 0, y1: py(lo), y2: py(hi) }, el('defs', {}, svg));
      for (let k = 0; k <= 20; k++) el('stop', { offset: k / 20, 'stop-color': at(lo + ((hi - lo) * k) / 20) }, g);
      stroke = `url(#${id})`;
    }
    el('path', { d, fill: 'none', stroke, 'stroke-width': 2, 'stroke-linejoin': 'round',
                 'stroke-linecap': 'round' }, svg);
    values.forEach((y, i) => {                     // a bucket alone between gaps: a dot
      if (y != null && values[i - 1] == null && values[i + 1] == null) {
        el('circle', { cx: px(i), cy: py(y), r: 2, fill: at(y) }, svg);
      }
    });
    for (const o of more) {
      let od = '', op = false;
      o.values.forEach((y, i) => {
        if (y == null) { op = false; return; }
        od += `${op ? 'L' : 'M'}${px(i).toFixed(1)},${py(y).toFixed(1)}`;
        op = true;
        if (o.values[i - 1] == null && o.values[i + 1] == null) el('circle', { cx: px(i), cy: py(y), r: 2, fill: o.color }, svg);
      });
      el('path', { d: od, fill: 'none', stroke: o.color, 'stroke-width': 2, 'stroke-linejoin': 'round',
                   'stroke-linecap': 'round' }, svg);
    }
    if (ends) {
      const fe = opts.fmtEnd || opts.fmtV;
      endLabels(svg, W, m, ph, n, py, [
        { name: ends.name || opts.name, values, fmt: fe, color: opts.color, colorOf: at },
        ...more.map((o) => ({ name: o.name, color: o.color, values: o.values, fmt: fe })),
      ]);
    }
    if (!v.length) {
      const t = el('text', { x: m.l + pw / 2, y: m.t + ph / 2 + 4, 'text-anchor': 'middle', 'font-size': 12,
                             fill: css('--tick') }, svg);
      t.textContent = 'not recorded in this range';
    }
    crossLine(box, svg, m.t, m.t + ph, (i) => Math.round(px(i)) + 0.5);
    const tt = tip(box);
    const hit = el('rect', { x: m.l, y: m.t, width: pw, height: ph, fill: 'transparent' }, svg);
    // the events' ↻ over the pointer's rect, so its tip shows (Dan, 2026-12-07:
    // under the rect it was an icon without words), with its short words beside
    for (const e of evs) {
      const ex = Math.round(px(e.i)) + 0.5;
      const g = el('g', { style: 'cursor:help' }, svg);
      el('circle', { cx: ex, cy: m.t + 7, r: 7, fill: css('--bad') }, g);
      const tx = el('text', { x: ex, y: m.t + 11, 'text-anchor': 'middle', 'font-size': 11, 'font-weight': 700, fill: SkTheme.c('--text') }, g);
      tx.textContent = '↻';
      if (e.short) {
        const left = ex > m.l + pw * 0.7;           // near the right edge: the words on its left
        const w = el('text', { x: left ? ex - 11 : ex + 11, y: m.t + 11, 'text-anchor': left ? 'end' : 'start',
                               'font-size': 11, fill: css('--bad') }, g);
        w.textContent = e.short;
      }
      el('title', {}, g).textContent = e.label;
    }
    hit.addEventListener('pointermove', (e) => {
      const r = svg.getBoundingClientRect(), mx = ((e.clientX - r.left) * W) / r.width;
      const i = Math.min(n - 1, Math.max(0, Math.floor(((mx - m.l) * n) / pw)));
      syncAt(i);
      const ev = evs.filter((v) => v.i === i);
      tt.show((px(i) * r.width) / W, (py(values[i] ?? lo) * r.height) / H, x.label(i),
              [{ value: values[i] == null ? '–' : opts.fmtV(values[i]), label: opts.name,
                 color: values[i] == null ? opts.color : at(values[i]) },
               ...more.map((o) => ({ value: o.values[i] == null ? '–' : opts.fmtV(o.values[i]), label: o.name, color: o.color })),
               ...ev.map((v) => ({ value: '↻', label: v.short || v.label, color: css('--bad') }))]);
    });
    hit.addEventListener('pointerleave', () => { tt.hide(); syncOff(); });
  }

  // Several series on one logarithmic axis (log10(1 + v)): numbers that
  // differ by orders — FT8's senders beside CW's decoders (Dan, 2026-12-05)
  // — each readable; the tip names every series' value at the bucket.
  function lines(box, x, series, opts) {
    const { svg, W, H } = frame(box, opts.height || 130);
    const all = series.flatMap((s) => s.values).filter((v) => v != null && v >= 0);
    const L = (v) => Math.log10(1 + Math.max(0, v));
    const max = all.length ? Math.max(...all) : 1;
    const steps = [0, 1, 3, 10, 30, 100, 300, 1000, 3000, 10000, 30000, 100000];
    const top = steps.find((s) => s >= max) || max;
    const hiL = Math.max(L(top), L(1));
    const m = { l: ML, r: MR, t: 6, b: 22 };
    const pw = W - m.l - m.r, ph = H - m.t - m.b, n = x.t.length;
    const px = (i) => m.l + ((i + 0.5) * pw) / n, py = (y) => m.t + ph - (ph * L(y)) / hiL;
    night(svg, m.l, m.t, pw, ph, x);
    for (const s of steps.filter((v) => v <= top)) {
      const yy = Math.round(py(s)) + 0.5;
      el('line', { x1: m.l, x2: W - m.r, y1: yy, y2: yy, stroke: s ? css('--grid') : css('--axis'),
                   'stroke-width': 1, 'shape-rendering': 'crispEdges' }, svg);
      yLab(svg, m, W, yy + 4, opts.fmtTick(s), { 'font-size': 11, fill: css('--tick') });
    }
    xAxis(svg, x, m.l, pw, m.t + ph, H);
    for (const s of series) {
      let d = '', pen = false;
      s.values.forEach((y, i) => {
        if (y == null) { pen = false; return; }
        d += `${pen ? 'L' : 'M'}${px(i).toFixed(1)},${py(y).toFixed(1)}`;
        pen = true;
        if (s.values[i - 1] == null && s.values[i + 1] == null) el('circle', { cx: px(i), cy: py(y), r: 2, fill: s.color }, svg);
      });
      el('path', { d, fill: 'none', stroke: s.color, 'stroke-width': 2, 'stroke-linejoin': 'round', 'stroke-linecap': 'round' }, svg);
    }
    if (!all.length) {
      const t = el('text', { x: m.l + pw / 2, y: m.t + ph / 2 + 4, 'text-anchor': 'middle', 'font-size': 12, fill: css('--tick') }, svg);
      t.textContent = 'not recorded in this range';
    }
    crossLine(box, svg, m.t, m.t + ph, (i) => Math.round(px(i)) + 0.5);
    const tt = tip(box);
    const hit = el('rect', { x: m.l, y: m.t, width: pw, height: ph, fill: 'transparent' }, svg);
    hit.addEventListener('pointermove', (e) => {
      const r = svg.getBoundingClientRect(), mx = ((e.clientX - r.left) * W) / r.width;
      const i = Math.min(n - 1, Math.max(0, Math.floor(((mx - m.l) * n) / pw)));
      syncAt(i);
      const hiY = Math.max(0, ...series.map((s) => s.values[i] ?? 0));
      tt.show((px(i) * r.width) / W, (py(hiY) * r.height) / H, x.label(i),
              series.map((s) => ({ value: s.values[i] == null ? '–' : opts.fmtV(s.values[i]), label: s.name, color: s.color })));
    });
    hit.addEventListener('pointerleave', () => { tt.hide(); syncOff(); });
  }

  return { mirror, heat, beacons, area, columns, line, lines, seriesColor, timeTicks, tickLabel,
           setNight(on) { nightOn = !!on; } };
})();
