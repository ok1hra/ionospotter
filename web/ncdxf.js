// ncdxf.js — the NCDXF beacons on the page (GET /api/ncdxf, ncdxf.c; docs/NCDXF.md):
// the schedule and the words everybody uses (the palette, the map), the map's feed,
// and Statistics → NCDXF beacons: how strong each of the eighteen was on a band, or on
// its best one, over the charts' window, and one of them on every band and by its four
// powers. Its buckets are stats.json's, so the card stands under the other charts on
// one time axis and shares their crosshair.
//
// Copyright (C) 2027 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
const Ncdxf = (() => {
  const LO = -25, HI = 15;                            // dB in 2500 Hz: the ramp's ends
  const WATTS = ['100 W', '10 W', '1 W', '0.1 W'];    // the four dashes
  const LIST = [['20m', 14100], ['17m', 18110], ['15m', 21150], ['12m', 24930], ['10m', 28200]];
  const kept = (() => { try { return JSON.parse(localStorage.getItem('skncdxf') || '{}') || {}; } catch (e) { return {}; } })();
  const S = { band: kept.band || '', call: kept.call || '', view: kept.view === 'lvl' ? 'lvl' : 'snr', data: null, key: '', at: 0, n: 0 };
  const keep = () => { try { localStorage.setItem('skncdxf', JSON.stringify({ band: S.band, call: S.call, view: S.view })); } catch (e) { /* private window */ } };
  const on = () => !!(status && status.ncdxf && status.ncdxf.on);
  const db = (v) => `${v > 0 ? '+' : v < 0 ? '−' : ''}${Math.abs(v) < 10 && v % 1 ? Math.abs(v).toFixed(1) : Math.abs(Math.round(v))} dB`;
  const dbm = (v) => `${v < 0 ? '−' : ''}${Math.abs(Math.round(v))} dBm`;
  const esc1 = (t) => esc(String(t ?? ''));
  // the schedule: slot = unix time / 10 s; on each band the beacon that is so far down the list
  const index = (slot, band) => { const k = LIST.findIndex((b) => b[0] === band); return k < 0 ? -1 : (((slot - k) % 18) + 18) % 18; };
  const who = (list, slot, band) => (list && list.length === 18 ? list[index(slot, band)] || null : null);
  const level = (v) => Math.min(1, Math.max(0, (v - LO) / (HI - LO)));
  const arrow = (az) => (az == null ? '' : `<span class="arr" style="transform:rotate(${Math.round(az)}deg)">↑</span>`);
  // "100 W +3 dB, 10 W −7 dB": what was left of each power
  const powers = (w) => (w && w.length ? w.map((v, q) => `${WATTS[q]} ${db(v)}`).join(', ') : '');
  const bands = () => (on() ? status.ncdxf.bands : []);
  // the band shown: the one chosen while it is received, else where the most beacons were heard last hour
  function band() {
    const b = bands();
    if (S.band === 'all' && b.length > 1) return 'all';
    return (b.find((v) => v.band === S.band) || b.reduce((m, v) => (!m || v.heard > m.heard ? v : m), null) || {}).band || '';
  }
  const ask = (d) => `api/ncdxf?t0=${d.t0}&step=${d.step_min * 60}&n=${d.n}&band=${encodeURIComponent(band())}${S.call ? `&call=${encodeURIComponent(S.call)}` : ''}`;

  function load(force) {
    const d = stats.data;
    if (!d || !on()) { draw(); return; }
    const url = ask(d);
    if (!force && url === S.key && Date.now() - S.at < 30000) return;
    const n = ++S.n;
    $('#chart-ncdxf').classList.add('loading');
    getJSON(url).then((j) => {
      if (n !== S.n) return;                          // asked otherwise meanwhile
      S.data = j; S.key = url; S.at = Date.now();
      draw();
    }).catch(() => { if (n === S.n) $('#chart-ncdxf').classList.remove('loading'); });
  }

  // a bucket's words for the tip
  function words(s, i) {
    if (s.st[i] === '.') return [{ value: 'not measured', label: '' }];
    const turns = s.n ? ` of ${s.n[i]} turns` : '';
    if (s.st[i] !== 'h') return [{ value: 'not heard', label: s.n && s.n[i] > 1 ? `in ${s.n[i]} turns` : '' }];
    const out = [{ value: db(s.snr[i]), label: 'SNR in 2500 Hz' }];
    if (s.n && s.n[i] > 1) out.push({ value: `${s.heard[i]}${turns}`, label: 'heard' });
    if (s.dash && Number(s.dash[i]) > 1) out.push({ value: WATTS[Number(s.dash[i]) - 1], label: 'the weakest power heard' });
    if (s.best) {                                     // every band: which carried it best, and the others it was heard on
      const k = Number(s.best[i]), all = LIST.filter((b, q) => (parseInt(s.on[i], 32) >> q) & 1).map((b) => b[0]);
      out.unshift({ value: LIST[k][0], label: all.length > 1 ? `best; heard on ${all.join(', ')}` : 'the only band it was heard on' });
    }
    return out;
  }

  function draw() {
    const card = $('#card-ncdxf'), d = stats.data, x = stats.x;
    card.hidden = !on() || !d || !x;
    if (card.hidden) return;
    const j = S.data, now = band(), seg = $('#ncdxf-band');
    const keys = bands().map((b) => b.band).join(), all = now === 'all';
    if (seg.dataset.k !== keys) {
      seg.dataset.k = keys;
      seg.innerHTML = bands().map((b) => `<button type="button" data-b="${esc1(b.band)}" title="${esc1(b.khz)} kHz">${esc1(b.band)}</button>`).join('') +
        (bands().length > 1 ? '<button type="button" data-b="all" title="every beacon on the band that carried it best at the time">all</button>' : '');
    }
    for (const b of seg.children) { b.classList.toggle('on', b.dataset.b === now); b.setAttribute('aria-pressed', String(b.dataset.b === now)); }
    // another window than the charts': the old picture stays, dim, until its own comes
    const fits = j && j.on && j.t0 === d.t0 && j.n === d.n && j.step_s === d.step_min * 60 && j.band === now;
    $('#chart-ncdxf').classList.toggle('loading', !fits);
    if (!fits) return;
    const khz = (bands().find((b) => b.band === now) || {}).khz;
    $('#ncdxf-sub').textContent = (all ? `eighteen transmitters around the world with 100 W into a vertical — each one on the band that carried it best at the time, of ${bands().map((b) => b.band).join(', ')}; the bar has that band's colour`
      : `eighteen transmitters around the world take turns on ${esc1(khz)} kHz, ten seconds each every three minutes, with 100 W into a vertical — how strong each one arrived here`) +
      `${j.beacons.some((b) => b.km != null) ? '; the nearest on top' : ''}. Click a beacon for its lines on every band and its four powers`;
    const many = j.beacons.some((b) => b.n && b.n.some((v) => v > 1)), off = j.beacons.some((b) => b.off);
    $('#legend-ncdxf').innerHTML =
      (all ? bands().map((b) => `<span><i style="background:${SkMap.bandColor(b.band)}"></i>${esc1(b.band)}</span>`).join('') + `<span class="mut">the brighter the stronger: SNR in 2500 Hz ${db(LO)} … ${db(HI)}</span>`
        : `<span><i class="ramp ncdxf-ramp"></i>heard, SNR in 2500 Hz <span class="mut">${db(LO)} … ${db(HI)}</span></span>`) +
      (many ? '<span><i class="ncdxf-low"></i>heard in a part of its turns: a lower bar</span>' : '') +
      '<span><i class="line ncdxf-none"></i>listened, not heard</span><span class="mut">empty: not measured</span>' +
      (off ? `<span class="mut">dim: not on the air by NCDXF's list${j.off_at ? ` of ${esc1(j.off_at)}` : ''}</span>` : '');
    const list = [...j.beacons].sort((a, b) => (a.km ?? a.at) - (b.km ?? b.at)), hues = LIST.map((b) => SkMap.bandColor(b[0]));
    const part = (r) => r.snr.map((v, i) => (v == null || !r.n || !r.n[i] ? 1 : r.heard[i] / r.n[i]));
    Charts.beacons($('#chart-ncdxf'), x, list.map((b) => ({ name: b.call, right: b.km == null ? (b.off ? 'off' : b.cont) : fmt(b.km), az: b.az, dim: b.off, st: b.st, v: b.snr, part: part(b),
      ...(b.best ? { hue: [...b.best].map((k) => hues[Number(k)]) } : {}), b })), {
      lo: LO, hi: HI, sel: S.call, head: list.some((b) => b.km != null) ? 'km, azimuth' : '', pick: choose,
      tip: (r, i) => [...words(r.b, i), { value: r.b.place, label: r.b.km == null ? '' : `${fmt(r.b.km)} km, ${r.b.az}°` }, ...(r.b.off ? [{ value: 'off the air', label: "by NCDXF's list" }] : [])] });
    const sel = $('#ncdxf-call');
    if (!sel.options.length || sel.dataset.k !== list.map((b) => b.call).join()) {
      sel.dataset.k = list.map((b) => b.call).join();
      sel.innerHTML = '<option value="">none</option>' + list.map((b) => `<option value="${esc1(b.call)}">${esc1(b.call)} — ${esc1(b.place)}</option>`).join('');
    }
    sel.value = S.call;
    one(j, x, list.find((b) => b.call === S.call));
  }

  // one beacon on every band
  function one(j, x, b) {
    const s = b && j.one && j.one.call === b.call ? j.one.bands : null;
    $('#ncdxf-lines').hidden = $('#ncdxf-view').hidden = !s;
    if (!s) return;
    for (const v of $('#ncdxf-view').children) { v.classList.toggle('on', v.dataset.v === S.view); v.setAttribute('aria-pressed', String(v.dataset.v === S.view)); }
    const fs = Number.isFinite(status.fs_dbm) ? status.fs_dbm : null, lvl = S.view === 'lvl';
    const f = lvl ? (fs == null ? (v) => `${Math.round(v)} dBFS` : dbm) : db;
    const rows = Object.entries(s).map(([name, v]) => ({ name, color: SkMap.bandColor(name), b: v,
      values: lvl ? v.lvl.map((y) => (y == null ? null : y + (fs || 0))) : v.snr }));
    $('#ncdxf-one-sub').textContent = `${b.call}, ${b.place}${b.km == null ? '' : `, ${fmt(b.km)} km`} — ` +
      (lvl ? `the level of its 100-W signal at the antenna's socket${fs == null ? ' (dB under the full scale)' : ''}` : 'its 100-W signal over the noise in 2500 Hz') +
      '; a gap is where it was not heard or not measured';
    $('#legend-ncdxf-one').innerHTML = rows.map((r) => {
      const v = r.values.filter((y) => y != null), w = r.b.dash ? Math.max(0, ...[...r.b.dash].map(Number)) : 0;
      return `<span><i style="background:${r.color}"></i>${esc1(r.name)} <span class="mut">${v.length ? `best ${f(Math.max(...v))}${w > 1 ? `, heard down to ${WATTS[w - 1]}` : ''}` : /h|-/.test(r.b.st) ? 'not heard' : 'not measured'}</span></span>`;
    }).join('');
    const [a, ...more] = rows;
    Charts.line($('#chart-ncdxf-one'), x, a.values, { name: a.name, color: a.color, more, height: 150, minSpan: 30, ends: { name: a.name }, fmtV: f, fmtEnd: lvl ? (v) => f(v).replace(/ dB.*/, '') : f, fmtTick: f });
    watts(j, x, b);
  }

  // … and by its four powers: what was left of 100, 10, 1 and 0.1 W
  function watts(j, x, b) {
    const w = j.one.watts, now = band(), all = now === 'all';
    $('#ncdxf-pw').hidden = !w;
    if (!w) return;
    const st = b.st, any = w.map((p) => p.snr.some((v) => v != null)), low = any.lastIndexOf(true);
    $('#ncdxf-pw-sub').textContent = `${b.call} on ${all ? 'its best band' : now}, by its power — it ends each turn with four dashes, every one ten times weaker than the one before: ` +
      (low < 0 ? (/h/.test(st) ? 'the powers were not kept yet then' : 'none was heard here') : `down to ${WATTS[low]} came through`) + '. A dash of one second needs about −25 dB';
    Charts.beacons($('#chart-ncdxf-pw'), x, w.map((p, q) => ({ name: WATTS[q], right: '', st: [...st].map((c, i) => (c === '.' ? '.' : p.snr[i] == null ? '-' : 'h')).join(''), v: p.snr,
      part: p.snr.map((v, i) => (v == null || !p.heard || !b.n || !b.n[i] ? 1 : p.heard[i] / b.n[i])), q })), { lo: LO - 5, hi: HI, sel: '', tip: (r, i) => {
      const v = w[r.q].snr[i], n = b.n ? b.n[i] : 1;
      if (st[i] === '.') return [{ value: 'not measured', label: '' }];
      return v == null ? [{ value: 'not through', label: st[i] === 'h' ? 'under the noise' : 'the beacon was not heard' }]
        : [{ value: db(v), label: 'SNR in 2500 Hz' }, ...(p_(r.q, i) ? [{ value: `${p_(r.q, i)} of ${n} turns`, label: 'came through' }] : [])]; } });
    function p_(q, i) { return w[q].heard && b.n && b.n[i] > 1 ? w[q].heard[i] : 0; }
  }

  // ---- the map's beacons (map.js SkMap.beacons): each one's last turns, asked for once a slot,
  // a little after its end, while the map is looked at and its layer is on
  const M = { seq: -1, data: null, t: 0, busy: false };
  async function mapFeed() {
    if (typeof SkMap === 'undefined' || !SkMap.beacons || M.busy) return;
    if (!on()) { if (M.data) { M.data = null; M.seq = -1; SkMap.beacons(null); } return; }
    if (!M.data) SkMap.beacons({ bands: [], beacons: [] });       // its button
    if (document.hidden || tab !== 'status' || !SkMap.beaconsOn()) return;
    const now = Date.now() + (M.data ? M.data.off : 0), turn = Math.floor((now - 2500) / 10000);
    if (M.data && turn === M.t) return;
    M.busy = true;
    try {
      const t0 = performance.now(), j = await getJSON(`api/ncdxf?now=1&since=${M.seq}`), off = j.now + (performance.now() - t0) / 2 - Date.now();
      M.t = Math.floor((Date.now() + off - 2500) / 10000);
      if (j.seq === undefined) return;                // an older IonoSpotter behind the page
      M.seq = j.seq;
      M.data = { bands: j.bands, beacons: j.beacons || (M.data || {}).beacons || [], off };
      SkMap.beacons(M.data);
    } catch (e) { M.t = turn; } finally { M.busy = false; }
  }
  setInterval(mapFeed, 1000);

  // the waterfall on a band's beacons, the palette open
  function watch(name) {
    const b = bands().find((v) => v.band === name) || bands()[0];
    if (!b || typeof Wf === 'undefined') return;
    show('waterfall');
    Wf.listen(b.on, b.khz * 1000, 'NCDXF');
  }
  // a beacon clicked on the map: its lines in Statistics
  window.addEventListener('skmap-beacon', (e) => {
    S.call = e.detail.call;
    if (e.detail.band) S.band = e.detail.band;
    keep();
    show('stats');
    draw();
    load(true);
    setTimeout(() => $('#card-ncdxf').scrollIntoView({ block: 'start' }), 300);
  });

  function choose(call) {
    S.call = call === S.call ? '' : call;
    keep();
    draw();
    load(true);
  }
  function wire() {
    $('#ncdxf-band').addEventListener('click', (e) => { const b = e.target.closest('button'); if (b) { S.band = b.dataset.b; keep(); draw(); load(true); } });
    $('#ncdxf-view').addEventListener('click', (e) => { const b = e.target.closest('button'); if (b) { S.view = b.dataset.v; keep(); draw(); } });
    $('#ncdxf-watch').addEventListener('click', () => watch(band()));
    $('#ncdxf-call').addEventListener('change', (e) => { S.call = e.target.value; keep(); draw(); load(true); });
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', wire); else wire();
  return { load, draw, LIST, WATTS, db, arrow, level, powers, index, who };
})();
