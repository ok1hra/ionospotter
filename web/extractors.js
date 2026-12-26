// extractors.js — the extractors compared against the RBN (2026-12-13, Dan):
// /api/extcmp's hourly counts (src/headless/extcmp.c) drawn as three charts in
// time — recall, held, bust — with one crosshair through them, a totals table
// and a table by band; CW / RTTY while both are compared; under the range the
// whole history in miniature with the charts' window on it, dragged as
// Statistics' time bar. An extractor's versions (callev.c's tags: strict →
// strict-0.1, v2 → v2.1) are one line, its colour its own whatever its role,
// a dashed mark where its version changed (Dan, 2026-12-15: the same
// extractors compared on, in another order; the server keeps the tags apart).
// The tables count equal conditions only (2026-12-17, Dan: "jen rovnocenné
// podmínky, tedy od poslední změny nastavení extraktorů a jejich shadow"):
// /api/extcmp's "same" — the extractors that ran together at the range's end,
// from the hour they did on, each band-hour's stations for every one of them;
// the charts keep the range, the hours before that dimmed.
// Plain SVG, no library (the page works offline).
'use strict';

(() => {
  const $ = (id) => document.getElementById(id);
  const NS = 'http://www.w3.org/2000/svg';
  const css = (n) => getComputedStyle(document.documentElement).getPropertyValue(n).trim();
  const el = (tag, attrs = {}, parent) => {
    const e = document.createElementNS(NS, tag);
    for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
    if (parent) parent.appendChild(e);
    return e;
  };
  const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

  // the seat the main page holds in this tab (web.c's [access]); a tab of its own gets one
  let seat = '';
  try { seat = sessionStorage.getItem('skseat') || ''; } catch (e) { /* private */ }
  if (!/^[0-9a-f]{24}$/.test(seat)) {
    const b = new Uint8Array(12);
    crypto.getRandomValues(b);
    seat = Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
    try { sessionStorage.setItem('skseat', seat); } catch (e) { /* private */ }
  }

  const ABOUT = {
    balanced: 'The evidence extractor\'s default: CW v4\'s words as events — tracks, voices and turns; a call by '
      + 'its CTC score summed over repeats, the frequency\'s owner from CQ / TEST / TU.',
    fast: 'The evidence extractor, a call read once waits less: earlier spots, more of them wrong.',
    strict: 'The evidence extractor, a call read once waits longer: fewer wrong spots, later.',
    v2: 'Balanced and v2\'s rules: who calls whom by P(role), the runner\'s over, a QSY handed over, Morse-step, '
      + 'glued and torn pieces — Rudy N2WQ\'s proposals, measured by Vojta OK1IAK\'s method.',
    gated: 'The Gated Rule (WX7V/WF8Z) — SparkGap\'s spot rule by Chris White WX7V, with additions by Fred Krause WF8Z '
      + '(GPL-3.0), ported to C: the same words '
      + 'in 30-s windows, a call through 13 gates — RBN\'s patt3ch reads, keyword ties, the frequency\'s owner.',
    learned: 'v2.1\'s rules inside, a model decides (LightGBM, trained on CQWW and off-contest air judged by the RBN): '
      + 'a call goes out at P ≥ 0.97 after its second read. It needs no internet: it reads the words, MASTER.SCP, '
      + 'the good calls and the station\'s own spots of the 30 days before; "o" = with that dictionary (from 7 days of '
      + 'spots on).',
    current: 'The text extractor: calls read from the decoded text.',
  };
  const ROLE = ['in use', 'shadow 1', 'shadow 2'];
  const st = { mode: 'CW', h: 48, data: null, end: null, over: null, overAt: 0, overMode: '', drag: false };
  try {
    const k = JSON.parse(localStorage.getItem('skxc') || '{}');
    if (k.mode) st.mode = k.mode;
    if (k.h) st.h = k.h;
  } catch (e) { /* private */ }
  const qm = new URLSearchParams(location.search).get('mode');
  if (qm) st.mode = qm.toUpperCase();
  const keep = () => { try { localStorage.setItem('skxc', JSON.stringify({ mode: st.mode, h: st.h })); } catch (e) { /* private */ } };

  // ---- the numbers ------------------------------------------------------------------
  // a row: [eps, conf, held, bust, unconf, found, basis]
  const pct = (a, b) => (b ? (100 * a) / b : null);
  const M = {
    recall: (v) => pct(v[5], v[6]), held: (v) => pct(v[2], v[0]), bust: (v) => pct(v[3], v[0]),
    unconf: (v) => pct(v[4], v[0]),
  };
  const N = { recall: (v) => v[6], held: (v) => v[0], bust: (v) => v[0] };
  const add = (a, b) => { for (let i = 0; i < 7; i++) a[i] += b[i]; return a; };
  const fmtP = (v) => (v == null ? '–' : `${v.toFixed(v < 10 ? 1 : 0)} %`);

  // ---- one extractor across its versions --------------------------------------------
  // a preset's tag = its name + the version of what it spots (callev.c PRESET_TAG)
  const fam = (n) => n.replace(/(-\d+)?\.\d+[ko]?$/, '');   // learned-0.2o: its own dictionary (0.1k: the RBN's, a few hours 2026-12-15)
  // two versions in one hour (the upgrade's, all bands summed): their episodes
  // add; the stations any extractor confirmed (basis) are the band-hour's, the
  // same for both — counted once — and those found no more than them
  const join = (a, b) => {
    const v = add(a.slice(), b);
    v[6] = Math.max(a[6], b[6]);
    v[5] = Math.min(a[5] + b[5], v[6]);
    return v;
  };
  // /api/extcmp's answer with an extractor a line: x, roles, series and bands by
  // the name without its version; vh[f][i] the versions of hour i, vers[f] the
  // first version and each change {t, n}, marks the changes by hour (all lines)
  function byFamily(d) {
    const nh = d.hours.length;
    const o = { ...d, x: [], series: {}, bands: {}, vh: {}, vers: {}, marks: [],
                roles: d.roles.map((r) => (r ? fam(r) : null)) };
    for (const n of d.x) {
      const f = fam(n);
      if (!o.series[f]) {
        o.x.push(f);
        o.series[f] = Array(nh).fill(null);
        o.vh[f] = Array.from({ length: nh }, () => []);
      }
      (d.series[n] || []).forEach((row, i) => {
        if (!row) return;
        o.series[f][i] = o.series[f][i] ? join(o.series[f][i], row) : row.slice();
        o.vh[f][i].push(n);
      });
    }
    // a range's sums by band: added (the upgrade's hour, both versions in it,
    // counts its stations twice — one hour of the range)
    for (const [b, row] of Object.entries(d.bands)) {
      const r = (o.bands[b] = {});
      for (const [n, v] of Object.entries(row)) {
        const f = fam(n);
        r[f] = r[f] ? add(r[f], v) : v.slice();
      }
    }
    // the changes: in an hour with two versions the one the next hour still has
    // came last
    const at = {};
    for (const f of o.x) {
      const hs = o.vh[f], v = (o.vers[f] = { first: null, chg: [] });
      let cur = null;
      hs.forEach((ns, i) => {
        if (!ns.length) return;
        let nx = [];
        for (let j = i + 1; j < nh; j++) if (hs[j].length) { nx = hs[j]; break; }
        const k = (n) => (n === cur ? 0 : nx.includes(n) ? 2 : 1);
        for (const n of ns.slice().sort((a, b) => k(a) - k(b))) {
          if (cur == null) v.first = n;
          else if (n !== cur) {
            v.chg.push({ t: d.hours[i], n });
            (at[d.hours[i]] = at[d.hours[i]] || []).push(n);
          }
          cur = n;
        }
      });
    }
    o.marks = Object.keys(at).map(Number).sort((a, b) => a - b).map((t) => ({ t, names: at[t] }));
    // equal conditions: the set's lines take each counted hour's stations
    // (a band where one spotted nothing counts against it too)
    const sm = d.same || { from: 0, roles: [], basis: [], tot: {}, bands: {} };
    o.same = sm;
    o.set = sm.roles.filter((f) => f);
    for (const f of o.set) {
      if (!o.series[f]) {
        o.x.push(f);
        o.series[f] = Array(nh).fill(null);
        o.vh[f] = Array.from({ length: nh }, () => []);
        o.vers[f] = { first: null, chg: [] };
      }
      sm.basis.forEach((n, i) => {
        if (n == null) return;
        const s = o.series[f];
        if (!s[i]) { if (n) s[i] = [0, 0, 0, 0, 0, 0, n]; return; }
        s[i][6] = n;
        s[i][5] = Math.min(s[i][5], n);
      });
    }
    return o;
  }
  const fmtH = (t) => {
    const x = new Date(t * 1000);
    return `${x.getUTCDate()}.${x.getUTCMonth() + 1}. ${String(x.getUTCHours()).padStart(2, '0')}Z`;
  };
  // after the name: "strict-0.1", "→ strict-0.1 from 15.12. 10Z" (the bare name
  // before it), "strict-0.1 → strict-0.2 from …"; short: without the hours
  function verText(d, f, short) {
    const v = d.vers[f];
    if (!v || !v.first) return '';
    const p = [...(v.first !== f ? [v.first] : []), ...v.chg.map((c) => (short ? c.n : `${c.n} from ${fmtH(c.t)}`))];
    return (v.first === f && p.length ? '→ ' : '') + p.join(' → ');
  }

  // an extractor's colour is its own, whatever its role (a role swapped keeps it)
  const FAM_COL = { strict: 1, v2: 2, gated: 3, balanced: 4, fast: 5, current: 6, text: 6, learned: 7 };
  const LEAD = 'learned';   // the family whose line is drawn on top, stronger
  function colours(d) {
    const c = {};
    let free = 8;
    for (const f of d.x) c[f] = css(`--s${FAM_COL[f] || ((free++ - 1) % 8) + 1}`);
    return c;
  }

  // the window's end (exclusive, a whole hour): the time bar's, else the last hour judged
  const nowH = () => { const now = Math.floor(Date.now() / 1000); return now - (now % 3600); };
  const winEnd = (d) => (st.end ? st.end : Math.min(d ? d.closed_to : nowH(), nowH()));

  // the hours as buckets: an hour up to 2 days, then 3 h, 12 h, a day
  function buckets(d) {
    const step = st.h <= 48 ? 1 : st.h <= 168 ? 3 : st.h <= 720 ? 12 : 24;
    const end = winEnd(d);
    const t0 = end - st.h * 3600;
    const n = Math.max(1, Math.ceil(st.h / step));
    const t = Array.from({ length: n }, (_, i) => t0 + i * step * 3600);
    const ser = {}, ver = {};
    for (const name of d.x) {
      const v = Array.from({ length: n }, () => null), w = Array.from({ length: n }, () => []);
      (d.series[name] || []).forEach((row, i) => {
        if (!row) return;
        const k = Math.floor((d.hours[i] - t0) / (step * 3600));
        if (k < 0 || k >= n) return;
        v[k] = add(v[k] || [0, 0, 0, 0, 0, 0, 0], row);
        for (const x of d.vh[name][i]) if (!w[k].includes(x)) w[k].push(x);
      });
      const seq = [d.vers[name].first, ...d.vers[name].chg.map((c) => c.n)];   /* old → new */
      for (const x of w) x.sort((a, c) => seq.indexOf(a) - seq.indexOf(c));
      ser[name] = v;
      ver[name] = w;
    }
    return { t, t0, step, ser, ver };
  }

  // ---- the charts: one crosshair through all three ------------------------------------
  const charts = [];
  function chart(box, b, d, col, key) {
    box.textContent = '';
    const W = 1000, H = 170, m = { l: 46, r: 46, t: 8, b: 22 };
    const svg = el('svg', { viewBox: `0 0 ${W} ${H}`, preserveAspectRatio: 'none', role: 'img',
                            'aria-label': key }, box);
    const pw = W - m.l - m.r, ph = H - m.t - m.b, n = b.t.length;
    const vals = {};
    let max = 0;
    for (const name of d.x) {
      vals[name] = b.ser[name].map((v) => (v ? M[key](v) : null));
      for (const y of vals[name]) if (y != null) max = Math.max(max, y);
    }
    // the scale: the lines' own range, not from zero (Dan, 2026-12-13: "zoom na
    // rozsah" — the difference between the lines is what the page is for),
    // on a round step, within 0–100 %
    let min = Infinity;
    for (const name of d.x) for (const y of vals[name]) if (y != null) min = Math.min(min, y);
    if (!Number.isFinite(min)) { min = 0; max = key === 'recall' ? 100 : 1; }
    const nice = (x) => {
      const p = 10 ** Math.floor(Math.log10(x)), f = x / p;
      return (f <= 1 ? 1 : f <= 2 ? 2 : f <= 2.5 ? 2.5 : f <= 5 ? 5 : 10) * p;
    };
    const step = nice(Math.max(max - min, key === 'recall' ? 2 : 0.2) / 4);
    let lo = Math.max(0, Math.floor(min / step) * step), hi = Math.min(100, Math.ceil(max / step) * step);
    if (hi - lo < step) hi = Math.min(100, lo + step);
    if (hi - lo < step) lo = Math.max(0, hi - step);
    const px = (i) => m.l + ((i + 0.5) * pw) / n, py = (y) => m.t + ph - (ph * (y - lo)) / (hi - lo);
    const nt = Math.round((hi - lo) / step);
    for (let k = 0; k <= nt; k++) {
      const y = lo + k * step, yy = Math.round(py(y)) + 0.5;
      el('line', { x1: m.l, x2: W - m.r, y1: yy, y2: yy, stroke: k ? css('--grid') : css('--axis'),
                   'stroke-width': 1, 'vector-effect': 'non-scaling-stroke' }, svg);
      for (const [x, a] of [[m.l - 6, 'end'], [W - m.r + 6, 'start']]) {
        const t = el('text', { x, y: yy + 4, 'text-anchor': a, 'font-size': 11, fill: css('--tick') }, svg);
        t.textContent = `${+y.toFixed(2)} %`;
      }
    }
    // the time axis on round marks: whole hours (3 h, 6 h …) or days at UTC
    // midnight, at most ~9 of them; a mark where its moment falls in a bucket
    const L = [1, 2, 3, 6, 12, 24, 48, 72, 168, 240, 336].find((h) => st.h / h <= 9) || 720;
    for (let i = 0; i < n; i++) {
      const a = b.t[i], z = a + b.step * 3600, mark = Math.ceil(a / (L * 3600)) * L * 3600;
      if (mark >= z) continue;
      const x = px(i) + ((mark - a) / (b.step * 3600) - 0.5) * (pw / n);
      const t = el('text', { x, y: H - 6, 'text-anchor': 'middle', 'font-size': 11, fill: css('--tick') }, svg);
      const dt = new Date(mark * 1000);
      t.textContent = L >= 24 ? `${dt.getUTCDate()}.${dt.getUTCMonth() + 1}.`
        : dt.getUTCHours() === 0 ? `${dt.getUTCDate()}.${dt.getUTCMonth() + 1}.` : `${String(dt.getUTCHours()).padStart(2, '0')}Z`;
    }
    // a version changed: a dashed mark at its hour, the new versions over the first chart
    for (const mk of d.marks) {
      const f = (mk.t - b.t0) / (b.step * 3600);
      if (f < 0 || f >= n) continue;
      const x = m.l + (f * pw) / n;
      el('line', { x1: x, x2: x, y1: m.t, y2: m.t + ph, stroke: css('--text-2'), 'stroke-width': 1,
                   'stroke-dasharray': '4 3', 'vector-effect': 'non-scaling-stroke' }, svg);
      if (key === 'recall') {
        const right = x > m.l + pw * 0.7;
        const t = el('text', { x: right ? x - 4 : x + 4, y: m.t + 11, 'text-anchor': right ? 'end' : 'start',
                               'font-size': 11, fill: css('--tick') }, svg);
        t.textContent = `→ ${mk.names.join(' · ')}`;
      }
    }
    // the hours the tables do not count (before the extractors set now ran
    // together): dimmed under a veil, a line where counting starts — after
    // the bucket that holds both kinds (a point of 3 h, 12 h, a day)
    const sf = d.same.from;
    const veilI = sf > b.t0 ? Math.min(n, Math.ceil((sf - b.t0) / (b.step * 3600))) : null;
    const veilX = veilI != null ? m.l + (veilI * pw) / n : null;
    // learned drawn last and stronger: on top, never hidden under the others
    // (Dan, 2026-12-16)
    let any = false;
    for (const name of [...d.x].sort((a, c) => (a === LEAD) - (c === LEAD))) {
      const lead = name === LEAD;
      let p = '', pen = false;
      vals[name].forEach((y, i) => {
        if (y == null) { pen = false; return; }
        if (i === veilI) pen = false;            /* no line across the veil's edge */
        any = true;
        p += `${pen ? 'L' : 'M'}${px(i).toFixed(1)},${py(y).toFixed(1)}`;
        pen = true;
        if (vals[name][i - 1] == null && vals[name][i + 1] == null) {
          el('circle', { cx: px(i), cy: py(y), r: lead ? 4 : 2.5, fill: col[name] }, svg);
        }
      });
      el('path', { d: p, fill: 'none', stroke: col[name], 'stroke-width': lead ? 3.5 : 2, 'stroke-linejoin': 'round',
                   'vector-effect': 'non-scaling-stroke' }, svg);
    }
    if (veilX != null) {
      const x = veilX;
      el('rect', { x: m.l, y: m.t, width: Math.max(0, x - m.l), height: ph, fill: css('--layer-1'), opacity: 0.72 }, svg);
      if (x < m.l + pw) {
        el('line', { x1: x, x2: x, y1: m.t, y2: m.t + ph, stroke: css('--accent'), 'stroke-width': 1.5,
                     'vector-effect': 'non-scaling-stroke' }, svg);
        if (key === 'recall') {
          const right = x > m.l + pw * 0.7;
          const t = el('text', { x: right ? x - 4 : x + 4, y: m.t + ph - 6, 'text-anchor': right ? 'end' : 'start',
                                 'font-size': 11, fill: css('--accent') }, svg);
          t.textContent = 'the totals count from here';
        }
      }
    }
    if (!any) {
      const t = el('text', { x: m.l + pw / 2, y: m.t + ph / 2, 'text-anchor': 'middle', 'font-size': 13,
                             fill: css('--tick') }, svg);
      t.textContent = 'nothing judged in this range yet';
    }
    const cross = el('line', { y1: m.t, y2: m.t + ph, stroke: css('--text-2'), 'stroke-width': 1,
                               'vector-effect': 'non-scaling-stroke', visibility: 'hidden' }, svg);
    const tip = document.createElement('div');
    tip.className = 'tip';
    box.appendChild(tip);
    const c = {
      at(i) { cross.setAttribute('x1', px(i)); cross.setAttribute('x2', px(i)); cross.setAttribute('visibility', 'visible'); },
      off() { cross.setAttribute('visibility', 'hidden'); tip.style.display = 'none'; },
    };
    charts.push(c);
    const hit = el('rect', { x: m.l, y: m.t, width: pw, height: ph, fill: 'transparent' }, svg);
    hit.addEventListener('pointermove', (e) => {
      const r = svg.getBoundingClientRect();
      const mx = ((e.clientX - r.left) * W) / r.width;
      const i = Math.min(n - 1, Math.max(0, Math.floor(((mx - m.l) * n) / pw)));
      for (const o of charts) o.at(i);
      const dt = new Date(b.t[i] * 1000), de = new Date((b.t[i] + b.step * 3600) * 1000);
      const hh = (x) => `${String(x.getUTCHours()).padStart(2, '0')}Z`;
      let h = `<div class="h">${dt.getUTCDate()}.${dt.getUTCMonth() + 1}. ${hh(dt)}–${hh(de)}</div>`;
      for (const name of d.x) {
        const v = b.ser[name][i], vs = b.ver[name][i];
        h += `<div><span class="dot" style="background:${col[name]}"></span><b>${fmtP(v ? M[key](v) : null)}</b> `
          + esc(vs.length ? vs.join(' + ') : name)
          + (v ? ` <span class="note">(n ${N[key](v)})</span>` : '') + '</div>';
      }
      tip.innerHTML = h;
      tip.style.display = 'block';
      const bx = box.getBoundingClientRect();
      const x = e.clientX - bx.left;
      tip.style.left = `${Math.min(x + 14, bx.width - tip.offsetWidth - 4)}px`;
      tip.style.top = `${e.clientY - bx.top + 12}px`;
    });
    hit.addEventListener('pointerleave', () => { for (const o of charts) o.off(); });
  }

  // ---- the tables -------------------------------------------------------------------
  // what the tables count: from when, why, who is left out
  function sameNote(d) {
    const sm = d.same, end = winEnd(d), start = end - st.h * 3600;
    const fmtHM = (t) => {
      const x = new Date(t * 1000);
      return `${x.getUTCDate()}.${x.getUTCMonth() + 1}. ${x.toISOString().slice(11, 16)}Z`;
    };
    const out = d.x.filter((f) => !d.set.includes(f));
    const left = out.length ? ` Not counted: ${out.map(esc).join(', ')} — it ran under other settings.` : '';
    const each = 'each on the same air, every band-hour\'s confirmed stations counted for every one of them';
    if (!d.set.length) return 'No extractors ran together in this range.';
    if (sm.from <= start) return `The whole range: the same extractors all along — ${each}.${left}`;
    const why = sm.why === 'set' ? `the extractors were set on ${fmtHM(sm.set_at)}; the hour that fell in ran both sets`
      : 'the same extractors since then';
    const none = sm.from >= end || !d.set.some((f) => (sm.tot[f] || [0])[0] || (sm.tot[f] || [0])[6])
      ? ' Nothing judged since yet: an hour shows about 1 h 50 min after its end.' : '';
    return `Counted from ${fmtH(sm.from)} (${why}) — ${each}.${none}${left}`;
  }
  function totals(d, col) {
    const tot = {};
    for (const name of d.set) tot[name] = d.same.tot[name] || [0, 0, 0, 0, 0, 0, 0];
    $('xc-same').textContent = sameNote(d);
    const cols = [
      ['Recall ↑', (v) => M.recall(v), 'hi'], ['Held ↓', (v) => M.held(v), 'lo'],
      ['Bust ↓', (v) => M.bust(v), 'lo'], ['Unconfirmed', (v) => M.unconf(v), ''],
    ];
    const best = cols.map(([, f, w]) => {
      if (!w) return null;
      const xs = d.set.map((n) => f(tot[n])).filter((y) => y != null);
      return xs.length > 1 ? (w === 'hi' ? Math.max(...xs) : Math.min(...xs)) : null;
    });
    let h = '<tr><th>Extractor</th><th>Role</th>' + cols.map((c) => `<th>${c[0]}</th>`).join('')
      + '<th>Stations found</th><th>Episodes</th></tr>';
    for (const name of d.set) {
      const v = tot[name], r = d.same.roles.indexOf(name);
      const vt = verText(d, name, true);
      h += `<tr><td><span class="dot" style="background:${col[name]}"></span>${esc(name)}`
        + (vt ? ` <span class="note">${esc(vt)}</span>` : '') + '</td>'
        + `<td>${ROLE[r]}</td>`
        + cols.map(([, f], k) => {
          const y = f(v);
          return `<td class="${best[k] != null && y === best[k] ? 'best' : ''}">${fmtP(y)}</td>`;
        }).join('')
        + `<td>${v[5]} / ${v[6]}</td><td>${v[0]}</td></tr>`;
    }
    $('xc-tot').innerHTML = h;
  }

  const BAND_ORDER = ['160m', '80m', '60m', '40m', '30m', '20m', '17m', '15m', '12m', '10m', '6m'];
  function byBand(d, col) {
    const sb = d.same.bands;
    const bands = Object.keys(sb).sort((a, b) => {
      const ia = BAND_ORDER.indexOf(a.replace(/-.*/, '')), ib = BAND_ORDER.indexOf(b.replace(/-.*/, ''));
      return (ia < 0 ? 99 : ia) - (ib < 0 ? 99 : ib) || a.localeCompare(b);
    });
    let h = '<tr><th>Band</th>' + d.set.map((n) => `<th colspan="3"><span class="dot" style="background:${col[n]}"></span>${esc(n)}</th>`).join('')
      + '</tr><tr><th></th>' + d.set.map(() => '<th>recall</th><th>held</th><th>bust</th>').join('') + '</tr>';
    for (const b of bands) {
      const row = sb[b];
      const bestOf = (f, hi) => {
        const ys = d.set.map((n) => (row[n] ? f(row[n]) : null)).filter((y) => y != null);
        return ys.length > 1 ? (hi ? Math.max(...ys) : Math.min(...ys)) : null;
      };
      const bR = bestOf(M.recall, true), bH = bestOf(M.held, false), bB = bestOf(M.bust, false);
      h += `<tr><td>${esc(b)}</td>` + d.set.map((n) => {
        const v = row[n];
        if (!v) return '<td>–</td><td>–</td><td>–</td>';
        const cell = (y, best) => `<td class="${best != null && y === best ? 'best' : ''}">${fmtP(y)}</td>`;
        return cell(M.recall(v), bR) + cell(M.held(v), bH) + cell(M.bust(v), bB);
      }).join('') + '</tr>';
    }
    $('xc-band').innerHTML = bands.length ? h : '<tr><td class="empty">nothing judged under these settings in this range yet</td></tr>';
  }

  function who(d, col) {
    $('xc-who').innerHTML = d.x.map((n) => {
      const r = d.same.roles.indexOf(n), vt = verText(d, n, false);
      return `<div><span class="dot" style="background:${col[n]}"></span><b>${esc(n)}</b> `
        + (vt ? `<span class="note">${esc(vt)}</span> ` : '')
        + `<span class="r">${r >= 0 ? ROLE[r] : 'earlier in this range — not in the totals'}</span><div class="d">${esc(ABOUT[n] || '')}</div></div>`;
    }).join('') || '<div class="d">No extractor judged in this range yet.</div>';
  }

  function seg(box, items, cur, pick) {
    box.textContent = '';
    for (const [v, label] of items) {
      const b = document.createElement('button');
      b.textContent = label;
      b.setAttribute('aria-pressed', String(v === cur));
      b.addEventListener('click', () => pick(v));
      box.appendChild(b);
    }
  }

  // ---- the time bar: the whole history, the charts' window on it -------------------------
  function overSpan() {
    const t1 = nowH() + 3600;
    let t0 = t1 - st.h * 3600;
    const o = st.over;
    if (o && o.hours.length) t0 = Math.min(t0, o.hours[0]);
    return { t0, t1 };
  }
  function drawOver() {
    const box = $('xc-over');
    const W = Math.max(200, box.clientWidth), H = 44;
    const { t0, t1 } = overSpan(), xt = (t) => ((t - t0) / (t1 - t0)) * W;
    const o = st.over;
    let bars = '';
    if (o && o.hours.length) {
      const tot = o.hours.map((_, i) => o.x.reduce((a, n) => a + ((o.series[n] || [])[i] ? o.series[n][i][0] : 0), 0));
      const mx = Math.max(1, ...tot), bw = Math.max(1, xt(t0 + 3600) - xt(t0));
      tot.forEach((v, i) => {
        if (!v) return;
        const x = xt(o.hours[i]), h = Math.max(1, (H - 4) * Math.sqrt(v / mx));
        bars += `M${x.toFixed(1)},${H}v${(-h).toFixed(1)}h${bw.toFixed(1)}v${h.toFixed(1)}Z`;
      });
    }
    const end = winEnd(st.data), a = Math.max(0, xt(end - st.h * 3600)), b = Math.min(W, xt(end));
    box.innerHTML = `<svg viewBox="0 0 ${W} ${H}" height="${H}" preserveAspectRatio="none">`
      + `<defs><clipPath id="xc-win"><rect x="${a.toFixed(1)}" y="0" width="${Math.max(2, b - a).toFixed(1)}" height="${H}"/></clipPath></defs>`
      + `<path d="${bars}" fill="var(--axis)" opacity=".7"/>`
      + `<rect class="win" x="${a.toFixed(1)}" y="1" width="${Math.max(3, b - a).toFixed(1)}" height="${H - 2}"/>`
      + `<path d="${bars}" fill="var(--text)" opacity=".8" clip-path="url(#xc-win)"/>`
      + (o ? '' : `<text x="${W / 2}" y="${H / 2 + 4}" text-anchor="middle" font-size="11" fill="var(--tick)">loading the history…</text>`)
      + '</svg>';
    const f = (t) => { const x = new Date(t * 1000); return `${x.getUTCDate()}.${x.getUTCMonth() + 1}. ${String(x.getUTCHours()).padStart(2, '0')}:00`; };
    $('xc-tlabel').textContent = st.end ? `${f(end - st.h * 3600)} – ${f(end)} UTC`
      : `the last ${st.h >= 48 ? `${st.h / 24} days` : `${st.h} h`}, up to now`;
    $('xc-now').disabled = !st.end;
  }
  // press or drag puts the window's middle under the pointer, a whole hour, inside the history
  function overPick(e) {
    const box = $('xc-over'), r = box.getBoundingClientRect(), { t0 } = overSpan();
    const t = t0 + ((e.clientX - r.left) / r.width) * (overSpan().t1 - t0) + (st.h * 3600) / 2;
    let end = Math.round(t / 3600) * 3600;
    end = Math.max(t0 + st.h * 3600, Math.min(end, nowH()));
    st.end = end >= Math.min(st.data ? st.data.closed_to : nowH(), nowH()) ? null : end;
    drawOver();
  }
  async function loadOver() {
    if (st.overMode === st.mode && Date.now() - st.overAt < 300000) { drawOver(); return; }
    try {
      const r = await fetch(`api/extcmp?mode=${encodeURIComponent(st.mode)}&hours=2160`,
                            { headers: { 'X-Sk-Seat': seat }, cache: 'no-store' });
      if (r.ok) { st.over = await r.json(); st.overAt = Date.now(); st.overMode = st.mode; }
    } catch (e) { /* the charts say it */ }
    drawOver();
  }

  function draw() {
    const d = st.data;
    if (!d) return;
    const col = colours(d);
    if (d.modes.length > 1) {
      $('xc-mode').hidden = false;
      seg($('xc-mode'), d.modes.map((m) => [m, m]), d.mode, (m) => { st.mode = m; st.end = null; keep(); load(); });
    } else {
      $('xc-mode').hidden = true;
    }
    for (const b of $('xc-range').children) b.setAttribute('aria-pressed', String(Number(b.dataset.h) === st.h));
    const link = d.rbn.link ? (d.rbn.since ? `RBN link up since ${new Date(d.rbn.since * 1000).toISOString().slice(11, 16)}Z`
      : 'RBN link: connecting') : 'no RBN link ([feed] call not set)';
    $('xc-state').textContent = `${d.mode} · ${link}`;
    who(d, col);
    totals(d, col);
    const b = buckets(d);
    charts.length = 0;
    chart($('xc-c-recall'), b, d, col, 'recall');
    chart($('xc-c-held'), b, d, col, 'held');
    chart($('xc-c-bust'), b, d, col, 'bust');
    byBand(d, col);
    loadOver();
  }

  function say(text) {
    $('xc-state').textContent = '';
    $('xc-sub').innerHTML = text;
  }

  async function load() {
    try {
      const r = await fetch(`api/extcmp?mode=${encodeURIComponent(st.mode)}&hours=${st.h}`
                            + (st.end ? `&end=${st.end - 1}` : ''),
                            { headers: { 'X-Sk-Seat': seat }, cache: 'no-store' });
      if (r.status === 401) { say('Sign in on <a href="./">the main page</a> first, then come back.'); return; }
      if (r.status === 429) { say('All the seats are taken now — <a href="./">the main page</a> says more.'); return; }
      if (r.status === 404) {
        say('No shadow extractor runs on this spotter now: the comparison needs one (Settings → Decoders → '
          + 'Shadow extractor).');
        return;
      }
      const d = await r.json();
      if (d.mode !== st.mode && !d.modes.includes(st.mode)) st.mode = d.mode;
      st.data = byFamily(d);
      draw();
    } catch (e) {
      say('The spotter does not answer.');
    }
  }

  for (const b of $('xc-range').children) {
    b.addEventListener('click', () => { st.h = Number(b.dataset.h); st.end = null; keep(); load(); });
  }
  const over = $('xc-over');
  over.addEventListener('pointerdown', (e) => { st.drag = true; over.setPointerCapture(e.pointerId); overPick(e); });
  over.addEventListener('pointermove', (e) => { if (st.drag) overPick(e); });
  const overDone = () => { if (!st.drag) return; st.drag = false; load(); };
  over.addEventListener('pointerup', overDone);
  over.addEventListener('pointercancel', overDone);
  $('xc-now').addEventListener('click', () => { st.end = null; load(); });
  window.addEventListener('resize', drawOver);
  load();
  setInterval(load, 5 * 60 * 1000);
})();
