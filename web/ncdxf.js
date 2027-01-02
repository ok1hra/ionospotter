// ncdxf.js — Statistics → NCDXF beacons: how strong each of the eighteen was on a
// band over the charts' window, and one of them on every band (GET /api/ncdxf,
// ncdxf.c; docs/NCDXF.md). Its buckets are stats.json's, so the card stands under
// the other charts on one time axis and shares their crosshair.
//
// Copyright (C) 2027 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
const Ncdxf = (() => {
  const LO = -25, HI = 15;                            // dB in 2500 Hz: the ramp's ends
  const WATTS = ['', '100 W', '10 W', '1 W', '0.1 W'];
  const kept = (() => { try { return JSON.parse(localStorage.getItem('skncdxf') || '{}') || {}; } catch (e) { return {}; } })();
  const S = { band: kept.band || '', call: kept.call || '', view: kept.view === 'lvl' ? 'lvl' : 'snr', data: null, key: '', at: 0, n: 0 };
  const keep = () => { try { localStorage.setItem('skncdxf', JSON.stringify({ band: S.band, call: S.call, view: S.view })); } catch (e) { /* private window */ } };
  const on = () => !!(status && status.ncdxf && status.ncdxf.on);
  const db = (v) => `${v > 0 ? '+' : v < 0 ? '−' : ''}${Math.abs(v) < 10 && v % 1 ? Math.abs(v).toFixed(1) : Math.abs(Math.round(v))} dB`;
  const dbm = (v) => `${v < 0 ? '−' : ''}${Math.abs(Math.round(v))} dBm`;
  const esc1 = (t) => esc(String(t ?? ''));
  const bands = () => (on() ? status.ncdxf.bands : []);
  // the band shown: the one chosen while it is received, else where the most beacons were heard last hour
  function band() {
    const b = bands();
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
    if (s.dash && Number(s.dash[i]) > 1) out.push({ value: WATTS[Number(s.dash[i])], label: 'the weakest power heard' });
    return out;
  }

  function draw() {
    const card = $('#card-ncdxf'), d = stats.data, x = stats.x;
    card.hidden = !on() || !d || !x;
    if (card.hidden) return;
    const j = S.data, now = band(), seg = $('#ncdxf-band');
    const keys = bands().map((b) => b.band).join();
    if (seg.dataset.k !== keys) {
      seg.dataset.k = keys;
      seg.innerHTML = bands().map((b) => `<button type="button" data-b="${esc1(b.band)}" title="${esc1(b.khz)} kHz">${esc1(b.band)}</button>`).join('');
    }
    for (const b of seg.children) { b.classList.toggle('on', b.dataset.b === now); b.setAttribute('aria-pressed', String(b.dataset.b === now)); }
    // another window than the charts': the old picture stays, dim, until its own comes
    const fits = j && j.on && j.t0 === d.t0 && j.n === d.n && j.step_s === d.step_min * 60 && j.band === now;
    $('#chart-ncdxf').classList.toggle('loading', !fits);
    if (!fits) return;
    const khz = (bands().find((b) => b.band === now) || {}).khz;
    $('#ncdxf-sub').textContent = `eighteen transmitters around the world take turns on ${esc1(khz)} kHz, ten seconds each every three minutes, with 100 W into a vertical — ` +
      `how strong each one arrived here${j.beacons.some((b) => b.km != null) ? ', the nearest on top' : ''}. Click a beacon for its lines on every band`;
    const many = j.beacons.some((b) => b.n && b.n.some((v) => v > 1)), off = j.beacons.some((b) => b.off);
    $('#legend-ncdxf').innerHTML =
      `<span><i class="ramp ncdxf-ramp"></i>heard, SNR in 2500 Hz <span class="mut">${db(LO)} … ${db(HI)}</span></span>` +
      (many ? '<span><i class="ncdxf-low"></i>heard in a part of its turns: a lower bar</span>' : '') +
      '<span><i class="line ncdxf-none"></i>listened, not heard</span><span class="mut">empty: not measured</span>' +
      (off ? `<span class="mut">off: not on the air by NCDXF's list${j.off_at ? ` of ${esc1(j.off_at)}` : ''}</span>` : '');
    const list = [...j.beacons].sort((a, b) => (a.km ?? a.at) - (b.km ?? b.at));
    Charts.beacons($('#chart-ncdxf'), x, list.map((b) => ({ name: b.call, right: b.off ? 'off' : b.km == null ? b.cont : fmt(b.km), dim: b.off, st: b.st, v: b.snr,
      part: b.snr.map((v, i) => (v == null || !b.n || !b.n[i] ? 1 : b.heard[i] / b.n[i])), b })), {
      lo: LO, hi: HI, sel: S.call, head: list.some((b) => b.km != null) ? 'km' : '', pick: choose,
      tip: (r, i) => [...words(r.b, i), { value: r.b.place, label: r.b.km == null ? '' : `${fmt(r.b.km)} km` }, ...(r.b.off ? [{ value: 'off the air', label: "by NCDXF's list" }] : [])] });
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
      return `<span><i style="background:${r.color}"></i>${esc1(r.name)} <span class="mut">${v.length ? `best ${f(Math.max(...v))}${w > 1 ? `, heard down to ${WATTS[w]}` : ''}` : /h|-/.test(r.b.st) ? 'not heard' : 'not measured'}</span></span>`;
    }).join('');
    const [a, ...more] = rows;
    Charts.line($('#chart-ncdxf-one'), x, a.values, { name: a.name, color: a.color, more, height: 150, minSpan: 30, ends: { name: a.name }, fmtV: f, fmtEnd: lvl ? (v) => f(v).replace(/ dB.*/, '') : f, fmtTick: f });
  }

  function choose(call) {
    S.call = call === S.call ? '' : call;
    keep();
    draw();
    load(true);
  }
  function wire() {
    $('#ncdxf-band').addEventListener('click', (e) => { const b = e.target.closest('button'); if (b) { S.band = b.dataset.b; keep(); draw(); load(true); } });
    $('#ncdxf-view').addEventListener('click', (e) => { const b = e.target.closest('button'); if (b) { S.view = b.dataset.v; keep(); draw(); } });
    $('#ncdxf-call').addEventListener('change', (e) => { S.call = e.target.value; keep(); draw(); load(true); });
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', wire); else wire();
  return { load, draw };
})();
