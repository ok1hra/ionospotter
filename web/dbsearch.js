// The spot database on the page (docs/SPOTDB.md; Dan, 2026-12-05): the
// search field on Status with the spots and calls kept, the results and a
// call's history; for a manager a spot's context (what the decoder knew,
// the config then, the events around it); Statistics → The spot database.
// Everything comes from GET /api/db/* — the server asks its sandboxed
// helper; nothing here is SQL. Plain JS, uses app.js's $, esc, fmt,
// fmtKhz, getJSON and status.
'use strict';

const Dbs = (() => {
  const S = { q: null, rows: [], more: false, busy: false, counted: '', countAt: 0, info: null, infoAt: 0 };
  const manager = () => !!document.getElementById('hdr-update');   // the manager's page has the update badge
  const COLS = ['id', 't', 'call', 'hz', 'band', 'mode', 'snr', 'speed', 'src', 'flags', 'phase_db', 'phase_a_db',
                'ab_db', 'share_a', 'msg'];
  const col = (r, k) => r[COLS.indexOf(k)];
  const tenth = (v, d = 0) => (v === null || v === undefined ? '–' : fmt(v / 10, d));
  const when = (t) => new Date(t * 1000).toISOString().replace('T', ' ').slice(0, 16);
  const bytes = (n) => (n == null ? '–' : n >= 1e9 ? `${fmt(n / 1e9, 2)} GB` : n >= 1e6 ? `${fmt(n / 1e6, 1)} MB`
    : n >= 1e3 ? `${fmt(n / 1e3, 0)} kB` : `${fmt(n)} B`);

  // a call as the helper takes it: letters, digits, / and one * at the end
  const clean = (v) => v.toUpperCase().replace(/\s+/g, '');
  const callOk = (v) => !v || /^[A-Z0-9/]{1,15}\*?$/.test(v) || /^[A-Z0-9/]{1,14}\*$/.test(v);

  // the error the server gave (400/429/503 carry {"error": …})
  async function ask(url) {
    const r = await fetch(url, { cache: 'no-store' });
    let j = {};
    try { j = await r.json(); } catch (e) { /* none */ }
    if (r.status === 401) { if (typeof showVisitor === 'function') { visitor.need = true; showVisitor(); } throw new Error('sign in first'); }
    if (r.status === 429 && j.error === 'seat') { if (typeof accessShow === 'function') accessShow(j); throw new Error('no seat'); }
    if (!r.ok || j.ok === false) throw new Error(j.error || `HTTP ${r.status}`);
    return j;
  }

  function params(extra = {}) {
    const p = new URLSearchParams();
    const call = clean($('#dbs-call').value);
    if (call) p.set('call', call);
    if ($('#dbs-band').value) p.set('band', $('#dbs-band').value);
    if ($('#dbs-mode').value) p.set('mode', $('#dbs-mode').value);
    const days = Number($('#dbs-when').value);
    if (days) p.set('from', String(Math.floor(Date.now() / 1000) - days * 86400));
    for (const [k, v] of Object.entries(extra)) p.set(k, String(v));
    return p;
  }

  // ---- the counts beside the field -------------------------------------------------
  // the whole database: status.json's db (every second, free); a band, mode
  // or time picked: /api/db/counts once for that choice
  async function counts() {
    const el = $('#dbs-count');
    if (!el || !status || !status.db || status.db.spots === undefined) return;
    const p = params();
    p.delete('call');
    const key = p.toString();
    let spots = status.db.spots, calls = status.db.calls, since = status.db.oldest_t;
    if (key) {
      if (key !== S.counted || Date.now() - S.countAt > 60000) {
        S.counted = key;
        S.countAt = Date.now();
        try {
          const j = await ask(`api/db/counts?${key}`);
          S.cnt = j;
        } catch (e) { S.cnt = null; }
      }
      if (!S.cnt) { el.textContent = ''; return; }
      spots = S.cnt.spots;
      calls = S.cnt.calls;
      since = 0;
    }
    el.innerHTML = `<b>${fmt(spots)}</b> spot${spots === 1 ? '' : 's'} · <b>${calls == null ? '?' : fmt(calls)}</b> ` +
      `call${calls === 1 ? '' : 's'}${since ? ` <span class="mut">since ${esc(when(since).slice(0, 10))}</span>` : ''}`;
  }

  // ---- the search ---------------------------------------------------------------------
  async function search(next) {
    const call = clean($('#dbs-call').value);
    const msg = $('#dbs-msg');
    if (!callOk(call)) { msg.textContent = 'a call: letters, digits, / and one * at its end'; return; }
    if (S.busy) return;
    S.busy = true;
    msg.textContent = 'searching…';
    const extra = { limit: manager() ? 200 : 100 };
    if (next && S.rows.length) {
      const last = S.rows[S.rows.length - 1];
      extra.before_t = col(last, 't');
      extra.before_id = col(last, 'id');
    }
    try {
      const j = await ask(`api/db/search?${params(extra)}`);
      S.rows = next ? S.rows.concat(j.rows) : j.rows;
      S.more = j.more;
      msg.textContent = '';
      draw();
      // a whole call: its history beside the list
      if (!next && call && !call.endsWith('*')) callBox(call); else $('#dbs-callbox').hidden = true;
    } catch (e) {
      msg.textContent = e.message;
    } finally {
      S.busy = false;
    }
  }

  function draw() {
    const box = $('#dbs-res');
    box.hidden = false;
    const mgr = manager();
    const phased = S.rows.some((r) => col(r, 'phase_db') !== null);
    const head = '<tr><th class="l">UTC</th><th>kHz</th><th class="l">call</th><th class="l">mode</th>' +
      '<th class="l">band</th><th>SNR</th><th>WPM</th>' + (phased ? '<th title="what phasing gave: dB over the better antenna">Φ dB</th>' : '') +
      '<th class="l">from · message</th></tr>';
    const body = S.rows.map((r) => {
      const f = col(r, 'flags');
      const src = (f & 1) ? 'not CQ' : (col(r, 'src') || '');
      const extra = [src, col(r, 'msg') || ''].filter(Boolean).join(' · ');
      return `<tr data-id="${col(r, 'id')}"${mgr ? ' class="dbs-pick" title="what the decoder knew of this spot"' : ''}>` +
        `<td class="l">${esc(when(col(r, 't')))}</td><td>${fmtKhz(col(r, 'hz') / 1000)}</td>` +
        `<td class="l"><a href="#" class="dbs-c${(f & 1) ? ' nocq' : ''}">${esc(col(r, 'call'))}</a></td>` +
        `<td class="l">${esc(col(r, 'mode'))}</td><td class="l">${esc(col(r, 'band'))}</td>` +
        `<td>${tenth(col(r, 'snr'))}</td><td>${col(r, 'speed') ? tenth(col(r, 'speed')) : '–'}</td>` +
        (phased ? `<td>${tenth(col(r, 'phase_db'), 1)}</td>` : '') +
        `<td class="l mut">${esc(extra)}</td></tr>`;
    }).join('');
    $('#dbs-t').innerHTML = head + (body || `<tr><td colspan="${phased ? 9 : 8}" class="mut">no spot found</td></tr>`);
    $('#dbs-more').hidden = !S.more;
    $('#dbs-n').textContent = S.rows.length ? `${fmt(S.rows.length)}${S.more ? '+' : ''} spot${S.rows.length === 1 ? '' : 's'}, newest first` : '';
    $('#dbs-csv').hidden = !S.rows.length;
  }

  // ---- a call's history ---------------------------------------------------------------
  async function callBox(call) {
    const box = $('#dbs-callbox');
    let j;
    try { j = await ask(`api/db/call?call=${encodeURIComponent(call)}`); } catch (e) { box.hidden = true; return; }
    if (!j.n) { box.hidden = true; return; }
    const hours = new Array(24).fill(0);
    for (const [h, n] of j.hours || []) hours[h] = n;
    const top = Math.max(1, ...hours);
    const bars = hours.map((n, h) => `<i style="height:${Math.round(100 * n / top)}%" title="${String(h).padStart(2, '0')} UTC: ${fmt(n)}"></i>`).join('');
    const by = (j.by || []).map(([band, mode, n, snr, phi, last]) =>
      `<tr><td class="l">${esc(band || '–')}</td><td class="l">${esc(mode)}</td><td>${fmt(n)}</td>` +
      `<td>${snr == null ? '–' : fmt(snr, 0)}</td><td>${phi == null ? '–' : fmt(phi, 1)}</td><td class="l">${esc(when(last))}</td></tr>`).join('');
    box.innerHTML = `<div class="dbs-callh"><b>${esc(j.call)}</b> · ${fmt(j.n)} spot${j.n === 1 ? '' : 's'} · ` +
      `first ${esc(when(j.first_t))} · last ${esc(when(j.last_t))} UTC</div>` +
      `<div class="dbs-hours" title="when it was heard: the hours of the day, UTC">${bars}</div>` +
      '<div class="dbs-hl mut"><span>00</span><span>06</span><span>12</span><span>18</span><span>24 UTC</span></div>' +
      `<table class="grid"><tr><th class="l">band</th><th class="l">mode</th><th>spots</th><th>SNR</th><th>Φ dB</th><th class="l">last UTC</th></tr>${by}</table>` +
      (manager() && status && status.db && status.db.candidates !== undefined
        ? `<p><a href="#" class="dbs-cand" data-call="${esc(j.call)}">what was read of it but not spotted</a></p>` : '');
    box.hidden = false;
  }

  // ---- a spot's context (the manager) ---------------------------------------------------
  async function spotBox(id) {
    const dlg = $('#dbs-spot');
    if (!dlg) return;
    let j;
    try { j = await ask(`api/db/spot?id=${encodeURIComponent(id)}`); } catch (e) { return; }
    const r = j.spot && j.spot[0];
    if (!r) return;
    const c = j.ctx && j.ctx[0];
    const kv = (k, v) => `<tr><th class="l">${esc(k)}</th><td class="l">${v}</td></tr>`;
    const num = (v, d = 2) => (v == null ? '–' : fmt(v, d));
    let html = `<h3>${esc(col(r, 'call'))} · ${fmtKhz(col(r, 'hz') / 1000)} kHz · ${esc(col(r, 'mode'))} · ${esc(when(col(r, 't')))} UTC</h3><table class="grid">`;
    if (c) {
      const [engine, extractor, score, gate, hear, rep, cq, addr, snr2, sa, sb, deg, abm, pm] = c;
      html += kv('engine · extractor', `${esc(engine)} · ${esc(extractor)}`) +
        kv('the call\'s score', num(score)) + kv('the learned gate\'s p', num(gate)) +
        kv('heard · reports', `${fmt(hear)} · ${fmt(rep)}`) + kv('calling CQ · addressed', `${cq ? 'yes' : 'no'} · ${addr ? 'yes' : 'no'}`) +
        kv('SNR in 2500 Hz', num(snr2, 1)) +
        (sa != null || sb != null ? kv('SNR on A · on B', `${num(sa, 1)} · ${num(sb, 1)}`) + kv('B against A', `${num(abm, 1)} dB · ${num(deg, 0)}°`) +
          kv('Φ by the meters', num(pm, 1)) : '');
    } else {
      html += kv('the decoder\'s context', '<span class="mut">none kept (a digital mode, a peer\'s or a worker\'s spot, or from before analysis.db)</span>');
    }
    html += '</table>';
    const cf = j.config && j.config[0];
    if (cf) {
      const [cid, ct, origin, diff, version] = cf;
      html += `<h4>The config then <span class="mut">— kept ${esc(when(ct))} UTC (${esc(origin)}, ${esc(version || '?')})</span></h4>` +
        (diff ? `<pre class="dbs-diff">${esc(diff)}</pre>` : '<p class="mut">the first one kept, or only comments changed</p>') +
        `<p><a href="#" class="dbs-cfg" data-id="${cid}">the whole file</a></p>`;
    }
    const ev = j.events || [];
    if (ev.length) {
      html += '<h4>Around it <span class="mut">— ±10 min, its band and the receiver</span></h4><table class="grid">' +
        ev.map(([t, band, kind, js]) => `<tr><td class="l">${esc(new Date(t).toISOString().slice(11, 19))}</td>` +
          `<td class="l">${esc(band || '')}</td><td class="l">${esc(kind)}</td><td class="l mut">${esc(js)}</td></tr>`).join('') + '</table>';
    }
    const cands = j.candidates || [];
    if (cands.length) {
      html += '<h4>Read but not spotted <span class="mut">— this call ±30 min, and why</span></h4>' +
        candTable(cands.map((r) => [r[0], null, ...r.slice(1)]), false);
    }
    $('#dbs-spot-body').innerHTML = html;
    if (!dlg.open) dlg.showModal();
  }

  // the reasons a candidate was not spotted, in words (pipeline.h, callev.h)
  const WHY = {
    filter: 'turned down by [filter]', gate: 'the learned gate held the line back', 'rbn-gate': 'held, then no longer passed the RBN gate',
    held: 'held until its record left (never confirmed)', glued: 'glued to another call', own: 'not heard as the frequency\'s owner',
    busy: 'a pileup on the frequency', dom: 'another call runs the frequency', once: 'read once, not clearly',
    unknown: 'not in MASTER.SCP, not read often enough', 'best-nodict': 'its best reading not in MASTER.SCP',
    near: 'too near a known call', runner: 'not the track\'s runner', superseded: 'corrected on the same track',
  };
  function candTable(rows, withCall) {
    return '<table class="grid"><tr><th class="l">UTC</th>' + (withCall ? '<th class="l">call</th>' : '') +
      '<th class="l">band</th><th class="l">mode</th><th>kHz</th><th class="l">why</th><th>a · b</th></tr>' +
      rows.map(([t, call, band, mode, hz, why, a, b]) => `<tr><td class="l">${esc(new Date(t).toISOString().slice(0, 19).replace('T', ' '))}</td>` +
        (withCall ? `<td class="l">${esc(call)}</td>` : '') +
        `<td class="l">${esc(band || '')}</td><td class="l">${esc(mode)}</td><td>${hz ? fmtKhz(hz / 1000) : '–'}</td>` +
        `<td class="l" title="${esc(why)}">${esc(WHY[why] || why)}</td><td>${fmt(a, 0)} · ${fmt(b, 0)}</td></tr>`).join('') + '</table>';
  }

  // the manager: what was read of a call but never spotted
  async function candBox(call) {
    const box = $('#dbs-callbox');
    let j;
    try { j = await ask(`api/db/candidates?call=${encodeURIComponent(call)}&limit=200`); } catch (e) {
      box.insertAdjacentHTML('beforeend', `<p class="mut">${esc(e.message)}</p>`);
      return;
    }
    box.insertAdjacentHTML('beforeend', `<h4>Read but not spotted <span class="mut">— ${fmt(j.rows.length)} (once a band and reason in 10 min)</span></h4>` +
      (j.rows.length ? candTable(j.rows, false) : '<p class="mut">nothing kept</p>'));
  }

  async function configShow(id) {
    let j;
    try { j = await ask(`api/db/config?id=${encodeURIComponent(id)}`); } catch (e) { return; }
    $('#dbs-spot-body').insertAdjacentHTML('beforeend', `<pre class="dbs-diff">${esc(j.text || '')}</pre>`);
  }

  // the results as CSV (the browser makes it: nothing more to ask)
  function csv() {
    const q = (v) => (v === null || v === undefined ? '' : /[",\n]/.test(String(v)) ? `"${String(v).replace(/"/g, '""')}"` : String(v));
    const lines = ['utc,khz,call,mode,band,snr_db,speed,source,phase_db,message'];
    for (const r of S.rows) {
      lines.push([when(col(r, 't')), (col(r, 'hz') / 1000).toFixed(1), col(r, 'call'), col(r, 'mode'), col(r, 'band'),
                  col(r, 'snr') == null ? '' : col(r, 'snr') / 10, col(r, 'speed') ? col(r, 'speed') / 10 : '',
                  (col(r, 'flags') & 1) ? 'not CQ' : col(r, 'src'), col(r, 'phase_db') == null ? '' : col(r, 'phase_db') / 10,
                  col(r, 'msg')].map(q).join(','));
    }
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([lines.join('\n') + '\n'], { type: 'text/csv' }));
    a.download = `spots-${clean($('#dbs-call').value).replace(/[*/]/g, '_') || 'all'}.csv`;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  }

  // ---- Statistics → The spot database ---------------------------------------------------
  async function statsBox(force) {
    const box = $('#stats-db');
    if (!box) return;
    if (!status || !status.db || !status.db.search) { box.hidden = true; return; }
    if (!force && Date.now() - S.infoAt < 60000 && S.info) return;
    S.infoAt = Date.now();
    try { S.info = await ask('api/db/info'); } catch (e) { box.hidden = true; return; }
    const i = S.info, d = status.db;
    box.hidden = false;
    const days = i.oldest_t ? Math.max(1, (Date.now() / 1000 - i.oldest_t) / 86400) : 0;
    const perDay = days ? i.spots / days : 0;
    const ratio = i.text_bytes_per_spot && i.bytes_per_spot ? i.text_bytes_per_spot / i.bytes_per_spot : null;
    const a = i.analysis;
    const zr = a && a.z_bytes ? a.raw_bytes / a.z_bytes : null;
    $('#stats-db-h').textContent = `The spot database · ${fmt(i.spots)} spots · ${fmt(i.calls)} calls · ${bytes((i.bytes || 0) + (i.wal_bytes || 0) + (a ? a.bytes + a.wal_bytes : 0))}`;
    const row = (k, v, note = '') => `<tr><th class="l">${k}</th><td>${v}</td><td class="l mut">${note}</td></tr>`;
    $('#stats-db-t').innerHTML =
      row('spots kept', fmt(i.spots), i.oldest_t ? `since ${esc(when(i.oldest_t))} UTC` : '') +
      row('calls', fmt(i.calls), 'each once, in a dictionary') +
      row('spots.db', bytes((i.bytes || 0) + (i.wal_bytes || 0)), i.wal_bytes ? `of it ${bytes(i.wal_bytes)} not yet checkpointed` : '') +
      row('a spot takes', i.bytes_per_spot == null ? '–' : `${fmt(i.bytes_per_spot, 1)} B`,
          ratio ? `its line in the text archive: ${fmt(i.text_bytes_per_spot, 0)} B unpacked — ` +
            (ratio >= 1 ? `${fmt(ratio, 1)}× smaller, the indexes included` : `${fmt(1 / ratio, 1)}× more: the indexes that make every search quick`) : '') +
      row('growth', perDay ? `${fmt(perDay)} spots a day` : '–',
          perDay && i.bytes_per_spot ? `≈ ${bytes(perDay * i.bytes_per_spot)} a day, ${bytes(perDay * i.bytes_per_spot * 365)} a year` : '') +
      (i.packed && i.packed.spots ? (() => {
        const p = i.packed;
        const live = i.live_spots ? Math.max(0, (i.bytes || 0) - p.bytes - p.call_rows * 9) / i.live_spots : null;
        const packed = (p.bytes + p.call_rows * 9) / p.spots;
        return row('packed days', `${fmt(p.spots)} spots`, `${fmt(p.blocks)} blocks (a UTC day × band × mode) · ${bytes(p.bytes)}`) +
          row('compression', live ? `${fmt(live / packed, 1)}×` : p.bytes ? `zlib ${fmt(p.raw_bytes / p.bytes, 1)}×` : '–',
              `a packed spot ${fmt(packed, 1)} B with its call index, a live one ${live ? fmt(live, 1) : '–'} B; ` +
              `zlib took the columns ${bytes(p.raw_bytes)} → ${bytes(p.bytes)}`);
      })() : row('packed days', '–', 'none yet: a day is packed once it is older than [db] pack_after_days')) +
      row('hourly aggregate', fmt(i.hourly_rows), 'kept for good, for the long statistics') +
      (a ? row('analysis.db', bytes(a.bytes + a.wal_bytes),
               `${fmt(a.spot_ctx)} spot contexts · ${fmt(a.events)} events · ${fmt(a.configs)} configs · ${fmt(a.sessions)} starts · ${fmt(a.phase_states)} phasing states`) +
           row('its packed texts', zr ? `${fmt(zr, 1)}× (zlib)` : '–', a.raw_bytes ? `${bytes(a.raw_bytes)} → ${bytes(a.z_bytes)}` : '') : '') +
      (d.candidates || d.cand_folded ? row('candidates not spotted', fmt(d.candidates),
        `kept since the start (once a call, band and reason in 10 min), ${fmt(d.cand_folded)} more folded`) : '') +
      row('the writer', d.error ? `<span class="bad">${esc(d.error)}</span>` : '<span class="ok">writing</span>',
          `${fmt(d.written)} spots since the start${d.waiting ? ` · ${fmt(d.waiting)} waiting` : ''}`) +
      row('the search', d.search ? '<span class="ok">on</span>' : '<span class="bad">off</span>',
          `its sandboxed helper restarted ${fmt(d.helper_restarts || 0)}× · ${fmt(d.helper_refused || 0)} questions refused (busy)`);
  }

  // ---- wiring ---------------------------------------------------------------------------
  function bandsFill() {
    const sel = $('#dbs-band');
    if (!sel || !status || !status.bands || sel.dataset.filled) return;
    sel.dataset.filled = '1';
    const names = [...new Set(status.bands.map((b) => b.band))];
    sel.insertAdjacentHTML('beforeend', names.map((n) => `<option value="${esc(n)}">${esc(n)}</option>`).join(''));
  }

  function tick() {                                   // after each status.json
    const box = $('#dbs');
    if (!box) return;
    const on = !!(status && status.db && status.db.search);
    box.hidden = !on;
    if (!on) return;
    bandsFill();
    counts();
  }

  function init() {
    if (!$('#dbs')) return;
    $('#dbs-form').addEventListener('submit', (e) => { e.preventDefault(); search(false); });
    $('#dbs-more').addEventListener('click', () => search(true));
    $('#dbs-csv').addEventListener('click', csv);
    $('#dbs-close').addEventListener('click', () => { $('#dbs-res').hidden = true; $('#dbs-callbox').hidden = true; S.rows = []; });
    for (const id of ['#dbs-band', '#dbs-mode', '#dbs-when']) $(id).addEventListener('change', () => counts());
    $('#dbs-t').addEventListener('click', (e) => {
      const a = e.target.closest('a.dbs-c');
      if (a) {
        e.preventDefault();
        $('#dbs-call').value = a.textContent;
        search(false);
        return;
      }
      const tr = e.target.closest('tr.dbs-pick');
      if (tr) spotBox(tr.dataset.id);
    });
    $('#dbs-callbox').addEventListener('click', (e) => {
      const a = e.target.closest('a.dbs-cand');
      if (!a) return;
      e.preventDefault();
      a.remove();
      candBox(a.dataset.call);
    });
    const dlg = $('#dbs-spot');
    if (dlg) {
      dlg.addEventListener('click', (e) => {
        const c = e.target.closest('a.dbs-cfg');
        if (c) { e.preventDefault(); c.remove(); configShow(c.dataset.id); return; }
        if (e.target === dlg || e.target.closest('.dbs-x')) dlg.close();
      });
    }
    window.addEventListener('sk-status', tick);
    setInterval(tick, 5000);                          // in case no event comes
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', init); else init();
  return { tick, statsBox };
})();
