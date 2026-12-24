// The spot database on the page (docs/SPOTDB.md; Dan, 2026-12-05): the
// search field on Status with the spots and calls kept, the results and a
// call's history; for a manager a spot's context (what the decoder knew,
// the config then, the events around it); Statistics → The spot database.
// Since 2026-12-06 (Dan) the field is one low line over the DX cluster and
// the results open in a panel of their own (#tab-search, the browser's Back
// closes it) with the call's charts — the form moves into the panel with
// them, so there is one field, one state. What is typed reaches nothing but
// URLSearchParams after the same check the helper makes (callOk), and
// comes back to the page only through esc()/textContent.
// Since 2026-12-15 (Dan) a * alone (or nothing typed) lists the newest spots
// of the band, mode, continent, time or SNR picked — 200 of them, then
// "older spots"; with none of those picked it lists nothing. The SNR range
// (from … to, in whole dB, either end may stay empty) and the continent (the
// spotted call's, as cont.js has it — the database keeps it with the call)
// narrow every search. "clear all" empties every field of the form at once.
// The results (2026-12-15, Dan): "unique calls" asks the helper for each call
// once — its newest spot the search finds, a page of calls at a time (a call
// on one page never comes back on the next); a whole call ignores it (every
// spot of it). Each column head sorts the results loaded — ▴ ascending, ▾
// descending, a click on the head turns it round; ties stay newest first.
// "share" (2026-12-16, Dan: "ma mit tlacitko na sdileni vyhledavani") puts
// the search shown — the question as it was asked, unique calls, the sort —
// into a link to this page, #search?call=…&band=…, and copies it (a phone:
// its share sheet). Opened, the link fills the form through the same checks
// as a reload's stored question (fill), opens the panel, searches once and
// leaves the address bar; a visitor who must sign in first gets it after.
// Everything comes from GET /api/db/* — the server asks its sandboxed
// helper; nothing here is SQL. Plain JS, uses app.js's $, esc, fmt,
// fmtKhz, getJSON and status.
'use strict';

const Dbs = (() => {
  const S = { q: null, rows: [], more: false, busy: false, counted: '', countAt: 0, info: null, infoAt: 0, call: null,
              uniq: false, sort: { k: 't', down: true } };
  const manager = () => !!document.getElementById('hdr-update');   // the manager's page has the update badge
  const COLS = ['id', 't', 'call', 'hz', 'band', 'mode', 'snr', 'speed', 'src', 'flags', 'phase_db', 'phase_a_db',
                'ab_db', 'share_a', 'msg'];
  const col = (r, k) => r[COLS.indexOf(k)];
  const tenth = (v, d = 0) => (v === null || v === undefined ? '–' : fmt(v / 10, d));
  const when = (t) => new Date(t * 1000).toISOString().replace('T', ' ').slice(0, 16);
  const bytes = (n) => (n == null ? '–' : n >= 1e9 ? `${fmt(n / 1e9, 2)} GB` : n >= 1e6 ? `${fmt(n / 1e6, 1)} MB`
    : n >= 1e3 ? `${fmt(n / 1e3, 0)} kB` : `${fmt(n)} B`);

  // a call as the helper takes it: letters, digits, / and one * at the end;
  // a * alone (or nothing) = every call, sent as no call at all
  const clean = (v) => v.toUpperCase().replace(/\s+/g, '');
  const callOk = (v) => !v || v === '*' || /^[A-Z0-9/]{1,15}\*?$/.test(v) || /^[A-Z0-9/]{1,14}\*$/.test(v);
  const anyCall = (v) => !v || v === '*';
  const wholeCall = (v) => !anyCall(v) && !v.endsWith('*');
  // "unique calls": ticked, and the call not a whole one
  const uniqOn = () => $('#dbs-uniq').checked && !wholeCall(clean($('#dbs-call').value));

  // the SNR range's ends: whole dB, null = open
  const snrOf = (id) => {
    const v = $(id).value.trim();
    if (v === '') return null;
    const x = Number(v);
    return Number.isFinite(x) ? Math.max(-99, Math.min(99, Math.round(x))) : NaN;
  };
  // a filter besides the call: what a * alone needs
  const narrowed = () => !!($('#dbs-band').value || $('#dbs-mode').value || $('#dbs-cont').value || $('#dbs-when').value ||
    snrOf('#dbs-snr-lo') !== null || snrOf('#dbs-snr-hi') !== null);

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
    if (!anyCall(call)) p.set('call', call);
    if ($('#dbs-band').value) p.set('band', $('#dbs-band').value);
    if ($('#dbs-mode').value) p.set('mode', $('#dbs-mode').value);
    if ($('#dbs-cont').value) p.set('cont', $('#dbs-cont').value);
    const days = Number($('#dbs-when').value);
    if (days) p.set('from', String(Math.floor(Date.now() / 1000) - days * 86400));
    const lo = snrOf('#dbs-snr-lo'), hi = snrOf('#dbs-snr-hi');
    if (Number.isFinite(lo)) p.set('snr_min', String(lo));
    if (Number.isFinite(hi)) p.set('snr_max', String(hi));
    if (uniqOn()) p.set('unique', '1');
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
    for (const k of ['call', 'cont', 'snr_min', 'snr_max', 'unique']) p.delete(k);   // the counts are by band, mode and time
    const key = p.toString();
    let spots = status.db.spots, calls = status.db.calls, since = status.db.oldest_t;
    if (key) {
      if (key !== S.counted || Date.now() - S.countAt > 60000) {
        if (S.busy) return;           // a visitor from outside asks one question at a time: after the search
        S.counted = key;
        S.countAt = Date.now();
        try {
          const j = await ask(`api/db/counts?${key}`);
          S.cnt = j;
        } catch (e) { S.cnt = null; S.countAt = Date.now() - 55000; }   // refused (busy): asked again in 5 s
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
    if (!callOk(call)) { msg.textContent = 'a call: letters, digits, / and one * at its end — or * alone'; return; }
    const lo = snrOf('#dbs-snr-lo'), hi = snrOf('#dbs-snr-hi');
    if (Number.isNaN(lo) || Number.isNaN(hi)) { msg.textContent = 'SNR: a number of dB'; return; }
    if (lo !== null && hi !== null && lo > hi) { msg.textContent = 'SNR: from is over to'; return; }
    if (anyCall(call) && !narrowed()) {
      msg.textContent = call ? '* alone: pick a band, mode, continent, time or SNR too' : '';
      if (!call) $('#dbs-call').focus();
      return;
    }
    if (S.busy) return;
    S.busy = true;
    if (!next) open();
    const asked = keep();
    msg.textContent = 'searching…';
    const extra = { limit: anyCall(call) || manager() ? 200 : 100 };
    const uniq = uniqOn();
    if (next && S.rows.length) {
      const last = S.rows[S.rows.length - 1];
      extra.before_t = col(last, 't');
      extra.before_id = col(last, 'id');
    }
    try {
      const j = await ask(`api/db/search?${params(extra)}`);
      S.rows = next ? S.rows.concat(j.rows) : j.rows;
      S.more = j.more;
      if (!next) { S.uniq = uniq; S.asked = asked; linkHide(); }
      msg.textContent = '';
      draw();
      // a whole call: its history and charts over the list; a prefix or
      // nothing typed: what the search finds summed up the same way, and
      // the calls found, each a click away (asked one after the other: a
      // visitor from outside asks one question at a time)
      if (!next && wholeCall(call)) { $('#dbs-calls').hidden = true; await callBox(call); }
      else if (!next) { callsBox(); await sumBox(asked); }
      else callsBox();
    } catch (e) {
      msg.textContent = e.message;
    } finally {
      S.busy = false;
    }
  }

  // ---- the results' columns: key, head, class, tip, what it sorts by --------------------
  const fromText = (r) => [(col(r, 'flags') & 1) ? 'not CQ' : (col(r, 'src') || ''), col(r, 'msg') || ''].filter(Boolean).join(' · ');
  const COLDEF = [
    ['t', 'UTC', 'l', 'when it was spotted', (r) => col(r, 't')],
    ['hz', 'kHz', '', 'the frequency', (r) => col(r, 'hz')],
    ['call', 'call', 'l', 'the station spotted', (r) => col(r, 'call')],
    ['mode', 'mode', 'l', 'the mode', (r) => col(r, 'mode')],
    // a band by its frequency: 160 m before 80 m (a band's name is its wavelength)
    ['band', 'band', 'l', 'the band', (r) => { const m = parseFloat(col(r, 'band')); return Number.isFinite(m) && m > 0 ? 1 / m : null; }],
    ['snr', 'SNR', '', 'dB', (r) => col(r, 'snr')],
    ['speed', 'WPM', '', 'CW: words a minute', (r) => col(r, 'speed') || null],
    ['phase_db', 'Φ dB', '', 'what phasing gave: dB over the better antenna', (r) => col(r, 'phase_db')],
    ['from', 'from · message', 'l', 'where the spot came from, a digital spot\'s message', (r) => fromText(r)],
  ];
  const UP_FIRST = new Set(['hz', 'call', 'mode', 'band', 'from']);   // a new column: these A → Z, the rest highest first
  // the rows loaded, as the column heads sort them (an empty value last either way)
  function sorted() {
    const c = COLDEF.find((d) => d[0] === S.sort.k) || COLDEF[0];
    if (c[0] === 't' && S.sort.down) return S.rows;                    // the helper's own order
    const dir = S.sort.down ? -1 : 1;
    const none = (v) => v === null || v === undefined || v === '' || Number.isNaN(v);
    return S.rows.map((r, i) => [r, c[4](r), i]).sort((a, b) => {
      const x = a[1], y = b[1];
      if (none(x) || none(y)) return none(x) && none(y) ? a[2] - b[2] : none(x) ? 1 : -1;
      return (typeof x === 'string' ? x.localeCompare(y) : x - y) * dir || a[2] - b[2];
    }).map((x) => x[0]);
  }
  function sortWords() {
    const { k, down } = S.sort;
    if (k === 't') return down ? 'newest first' : 'oldest first';
    const c = COLDEF.find((d) => d[0] === k);
    const name = c ? c[1] : k;
    return `sorted by ${name}, ${k === 'call' || k === 'mode' || k === 'from' ? (down ? 'Z → A' : 'A → Z')
      : down ? 'highest first' : 'lowest first'}${S.more ? ` — the ${fmt(S.rows.length)} loaded` : ''}`;
  }

  function draw() {
    const box = $('#dbs-res');
    box.hidden = false;
    $('#srch-empty').hidden = true;
    const mgr = manager();
    const phased = S.rows.some((r) => col(r, 'phase_db') !== null);
    const cols = COLDEF.filter((d) => d[0] !== 'phase_db' || phased);
    const head = '<tr>' + cols.map(([k, name, c, tip]) => {
      const on = S.sort.k === k;
      return `<th class="${c} sort${on ? ' on' : ''}" data-k="${k}" title="${esc(tip)} — a click sorts by it"` +
        ` aria-sort="${on ? (S.sort.down ? 'descending' : 'ascending') : 'none'}">${name}<span class="sa" aria-hidden="true">` +
        `<i data-d="up"${on && !S.sort.down ? ' class="on"' : ''} title="ascending">▴</i>` +
        `<i data-d="dn"${on && S.sort.down ? ' class="on"' : ''} title="descending">▾</i></span></th>`;
    }).join('') + '</tr>';
    const body = sorted().map((r) => {
      const f = col(r, 'flags');
      const extra = fromText(r);
      return `<tr data-id="${col(r, 'id')}"${mgr ? ' class="dbs-pick" title="what the decoder knew of this spot"' : ''}>` +
        `<td class="l">${esc(when(col(r, 't')))}</td><td>${fmtKhz(col(r, 'hz') / 1000)}</td>` +
        `<td class="l"><a href="#" class="dbs-c${(f & 17) ? ' nocq' : ''}">${esc(col(r, 'call'))}</a></td>` +
        `<td class="l">${esc(col(r, 'mode'))}</td><td class="l">${esc(col(r, 'band'))}</td>` +
        `<td>${tenth(col(r, 'snr'))}</td><td>${col(r, 'speed') ? tenth(col(r, 'speed')) : '–'}</td>` +
        (phased ? `<td>${tenth(col(r, 'phase_db'), 1)}</td>` : '') +
        `<td class="l mut">${esc(extra)}</td></tr>`;
    }).join('');
    $('#dbs-t').innerHTML = head + (body || `<tr><td colspan="${cols.length}" class="mut">no spot found</td></tr>`);
    $('#dbs-more').hidden = !S.more;
    $('#dbs-more').textContent = S.uniq ? 'more calls' : 'older spots';
    const n = S.rows.length;
    $('#dbs-n').textContent = !n ? '' : S.uniq
      ? `${fmt(n)}${S.more ? '+' : ''} call${n === 1 ? '' : 's'}, each its newest spot · ${sortWords()}`
      : `${fmt(n)}${S.more ? '+' : ''} spot${n === 1 ? '' : 's'}, ${sortWords()}`;
    $('#dbs-csv').hidden = !n;
    $('#dbs-share').hidden = !S.asked;
    uniqShow();
  }
  // a whole call: every spot of it, "unique calls" has nothing to do
  function uniqShow() {
    const whole = wholeCall(clean($('#dbs-call').value));
    $('#dbs-uniq').disabled = whole;
    $('#dbs-uniq').parentElement.classList.toggle('off', whole);
  }

  // ---- a call's history ---------------------------------------------------------------
  async function callBox(call) {
    const box = $('#dbs-callbox');
    S.call = null;
    box.hidden = true;                    // not another question's charts meanwhile
    let j;
    try { j = await ask(`api/db/call?call=${encodeURIComponent(call)}`); } catch (e) { box.hidden = true; return; }
    if (!j.n) { box.hidden = true; return; }
    histBox(j, `<b>${esc(j.call)}</b> · ${fmt(j.n)} spot${j.n === 1 ? '' : 's'} · ` +
      `first ${esc(when(j.first_t))} · last ${esc(when(j.last_t))} UTC`, 'When it is heard',
      manager() && status && status.db && status.db.candidates !== undefined
        ? `<p><a href="#" class="dbs-cand" data-call="${esc(j.call)}">what was read of it but not spotted</a></p>` : '');
  }

  // ---- what a search finds, summed up (2026-12-17, Dan: "i generické dotazy
  // typu #search?mode=OHF mají mít grafy rozložení během dne (celou
  // historii), nebo statistiky rozložení po pásmech") -------------------------------------
  // A call's start, or none, with the form's filters: the helper's SUMMARY —
  // every spot the filters pass over the time picked (none picked: all the
  // database holds), not the 200 listed. A band, mode and time alone come from
  // the hourly aggregate (kept past [db] keep_days); a continent, an SNR range
  // or a call's start read the spots, newest first, as far as the time limit
  // lets them (partial: how far back it read).
  const optText = (id, v) => { const o = [...$(id).options].find((x) => x.value === v); return o ? o.textContent : v; };
  function askedWords(q) {
    const w = [];
    w.push(q.call && q.call !== '*' ? esc(q.call) : 'every call');
    if (q.band) w.push(esc(q.band));
    if (q.mode) w.push(esc(q.mode));
    if (q.cont) w.push(esc(optText('#dbs-cont', q.cont)));
    if (q.snr_lo !== '' || q.snr_hi !== '') {
      w.push(q.snr_lo !== '' && q.snr_hi !== '' ? `${esc(q.snr_lo)} to ${esc(q.snr_hi)} dB`
        : q.snr_lo !== '' ? `${esc(q.snr_lo)} dB or more` : `${esc(q.snr_hi)} dB or less`);
    }
    w.push(q.when ? esc(optText('#dbs-when', q.when)) : 'all the time kept');
    return w.join(' · ');
  }
  async function sumBox(q) {
    const box = $('#dbs-callbox');
    S.call = null;
    box.hidden = true;
    const p = params();
    p.delete('unique');
    let j;
    try { j = await ask(`api/db/summary?${p}`); } catch (e) { box.hidden = true; return; }
    if (!j.n) { box.hidden = true; return; }
    const day = (t) => esc(when(t).slice(0, 10));
    const span = day(j.first_t) === day(j.last_t) ? day(j.first_t) : `${day(j.first_t)} – ${day(j.last_t)}`;
    histBox(j, `${askedWords(q)} <span class="mut">—</span> ${fmt(j.n)} spot${j.n === 1 ? '' : 's'}` +
      (j.calls == null ? '' : ` of <b>${fmt(j.calls)}</b> call${j.calls === 1 ? '' : 's'}`) + ` · ${span}` +
      (j.partial ? `<div class="dbs-part warn">read back to ${day(j.covered_from)} only — the rest took too long; ` +
        'a band, a mode or a shorter time reads it whole</div>' : ''),
    'When they are heard', '');
  }

  // a call's history or a search's summary: the charts (spots by band over
  // time, the SNR), the hours of the day, the bands, band × mode
  // a band's colour as Statistics draws it: its place in this spotter's
  // bands, the others after them by wavelength (160 m first) — one order for
  // the legend, the chart and the bars
  const wave = (b) => { const m = parseFloat(b); return Number.isFinite(m) && m > 0 ? -m : 1e9; };
  function bandOrder(names) {
    const known = status && status.bands ? [...new Set(status.bands.map((b) => b.band))] : [];
    const rest = names.filter((b) => known.indexOf(b) < 0).sort((a, b) => wave(a) - wave(b) || (a < b ? -1 : 1));
    return { known, rest, list: known.filter((b) => names.includes(b)).concat(rest) };
  }
  function bandColors(names) {
    const o = bandOrder(names);
    return (b) => (typeof Charts === 'undefined' ? ''
      : Charts.seriesColor(o.known.indexOf(b) >= 0 ? o.known.indexOf(b) : o.known.length + o.rest.indexOf(b)));
  }

  function histBox(j, head, title, foot) {
    const box = $('#dbs-callbox');
    const hours = new Array(24).fill(0);
    for (const [h, n] of j.hours || []) hours[h] = n;
    const top = Math.max(1, ...hours);
    const bars = hours.map((n, h) => `<i style="height:${Math.round(100 * n / top)}%" title="${String(h).padStart(2, '0')} UTC: ${fmt(n)}"></i>`).join('');
    const days = Array.isArray(j.series) ? j.series : [];
    const hourly = j.series_s === 3600;
    const all = j.n || 1;
    const share = (n) => `<td class="dbs-sh"><i style="width:${Math.max(1, Math.round(100 * n / all))}%"></i>` +
      `<span>${fmt(100 * n / all, n * 100 < all ? 1 : 0)} %</span></td>`;   // under 1 %: a decimal
    const by = (j.by || []).map(([band, mode, n, snr, phi, last]) =>
      `<tr><td class="l">${esc(band || '–')}</td><td class="l">${esc(mode)}</td><td>${fmt(n)}</td>${share(n)}` +
      `<td>${snr == null ? '–' : fmt(snr, 0)}</td><td>${phi == null ? '–' : fmt(phi, 1)}</td><td class="l">${esc(when(last))}</td></tr>`).join('');
    // the bands alone (every mode together), the most spots first: a bar each in the band's colour
    const perBand = new Map();
    for (const [band, , n] of j.by || []) perBand.set(band || '–', (perBand.get(band || '–') || 0) + n);
    const bandList = [...perBand].sort((a, b) => b[1] - a[1]);
    const bcol = bandColors([...perBand.keys()]);
    const btop = bandList.length ? bandList[0][1] : 1;
    const bands = bandList.map(([b, n]) => `<div class="dbs-bb" title="${esc(b)}: ${fmt(n)} spot${n === 1 ? '' : 's'}, ` +
      `${fmt(100 * n / all, 1)} %"><span class="l">${esc(b)}</span><i style="width:${Math.max(0.5, 100 * n / btop)}%;` +
      `background:${bcol(b)}"></i><span>${fmt(n)}</span></div>`).join('');
    box.innerHTML = `<div class="dbs-callh">${head}</div>` +
      '<div class="srch-charts">' +
      (days.length ? `<div class="chart-card srch-wide"><h3>Spots ${hourly ? 'an hour' : 'a day'}, by band <span class="mut" id="srch-days-sub"></span></h3>` +
        '<div class="legend" id="srch-days-leg"></div><div class="chart" id="srch-days"></div></div>' +
        `<div class="chart-card srch-wide"><h3>SNR <span class="mut">— the ${hourly ? 'hour' : 'day'}'s mean, every band</span></h3>` +
        '<div class="chart" id="srch-snr"></div></div>' : '') +
      `<div class="chart-card"><h3>${title} <span class="mut">— the hours of the day, UTC</span></h3>` +
      `<div class="dbs-hours">${bars}</div>` +
      '<div class="dbs-hl mut"><span>00</span><span>06</span><span>12</span><span>18</span><span>24 UTC</span></div></div>' +
      (bandList.length > 1 ? `<div class="chart-card"><h3>By band <span class="mut">— every mode together</span></h3>` +
        `<div class="dbs-bands">${bands}</div></div>` : '') +
      `<div class="chart-card${bandList.length > 1 ? ' srch-wide' : ''}"><h3>By band and mode</h3>` +
      '<div class="wrap"><table class="grid"><tr><th class="l">band</th><th class="l">mode</th><th>spots</th><th>share</th>' +
      `<th>SNR</th><th>Φ dB</th><th class="l">last UTC</th></tr>${by}</table></div></div>` +
      '</div>' + foot;
    box.hidden = false;
    S.call = { days, step: hourly ? 3600 : 86400 };
    drawCharts();
  }

  // ---- the call's charts (Charts, as Statistics draws them) ------------------------------
  // series: [[t, band, spots, mean SNR]] oldest first, an hour a bucket
  // (the call's spots within a week: a young database) or a UTC day — a
  // week once the days span over 400; up to 90 buckets as columns, more as
  // an area. The band's colour is Statistics' (its place in this
  // spotter's bands, else after them).
  function drawCharts() {
    if (!S.call || typeof Charts === 'undefined' || tab !== 'search') return;
    const days = S.call.days, boxD = $('#srch-days'), boxS = $('#srch-snr');
    if (!days.length || !boxD || !boxS) return;
    const t0 = days[0][0], t1 = days[days.length - 1][0];
    const step = S.call.step === 3600 ? 3600 : (t1 - t0) / 86400 > 400 ? 7 * 86400 : 86400;
    const n = Math.floor((t1 - t0) / step) + 1;
    const bands = bandOrder([...new Set(days.map((d) => d[1] || '–'))]).list;
    const color = bandColors(bands);
    const per = new Map(bands.map((b) => [b, new Array(n).fill(0)]));
    const total = new Array(n).fill(0), snrS = new Array(n).fill(0), snrN = new Array(n).fill(0);
    for (const [t, band, cnt, snr] of days) {
      const i = Math.min(n - 1, Math.floor((t - t0) / step));
      per.get(band || '–')[i] += cnt;
      total[i] += cnt;
      if (snr != null) { snrS[i] += snr * cnt; snrN[i] += cnt; }
    }
    const date = (t) => new Date(t * 1000).toISOString().slice(0, 10);
    const hour = (t) => `${new Date(t * 1000).toISOString().slice(0, 13).replace('T', ' ')}:00 UTC`;
    const x = { t: Array.from({ length: n }, (_, i) => t0 + i * step), step, spanH: Math.max(25, (n * step) / 3600),
                label: (i) => (step > 86400 ? `the week from ${date(t0 + i * step)}` : step < 86400 ? hour(t0 + i * step)
                  : date(t0 + i * step)) };
    const layers = bands.map((b) => ({ name: b, color: color(b), values: per.get(b) }));
    $('#srch-days-sub').textContent = step > 86400 ? '— a week a column' : step < 86400 ? '— UTC; a week of history or less, so by the hour' : '';
    $('#srch-days-leg').replaceChildren(...layers.map((l) => {
      const sp = document.createElement('span'), i = document.createElement('i');
      i.style.background = l.color;
      sp.append(i, document.createTextNode(l.name));
      return sp;
    }));
    const what = step > 86400 ? 'spots that week' : step < 86400 ? 'spots that hour' : 'spots that day';
    (n <= 90 ? Charts.columns : Charts.area)(boxD, x, layers, total, (v) => fmt(v), what);
    Charts.line(boxS, x, snrS.map((v, i) => (snrN[i] ? v / snrN[i] : null)),
      { name: 'SNR, the mean', color: getComputedStyle(document.documentElement).getPropertyValue('--hot').trim(),
        fmtV: (v) => `${fmt(v, 1)} dB`, fmtTick: (v) => `${fmt(v)} dB`, height: 120, minSpan: 20 });
  }

  // a prefix (or nothing typed): the calls in the results, the most spots first
  function callsBox() {
    const box = $('#dbs-calls');
    if (S.uniq) { box.hidden = true; return; }                       // each call once already: the list says it
    const cnt = new Map();
    for (const r of S.rows) cnt.set(col(r, 'call'), (cnt.get(col(r, 'call')) || 0) + 1);
    if (cnt.size < 2) { box.hidden = true; return; }
    const list = [...cnt].sort((a, b) => b[1] - a[1] || (a[0] < b[0] ? -1 : 1)).slice(0, 60);
    box.innerHTML = `<span class="mut">${fmt(cnt.size)} call${cnt.size === 1 ? '' : 's'} in these spots:</span> ` +
      list.map(([c, k]) => `<a href="#" class="dbs-c">${esc(c)}</a><span class="mut">${fmt(k)}</span>`).join(' ');
    box.hidden = false;
  }

  // ---- the panel ------------------------------------------------------------------------
  // The form moves with the results: one field, whichever page it is on.
  // Opened from the page, it is a step in the browser's history: Back (or
  // the panel's own back) returns to the page.
  function open() {
    if (tab === 'search') return;
    try { history.pushState({ sk: 'search' }, ''); } catch (e) { /* a sandboxed frame */ }
    show('search');
  }
  function back() {
    if (history.state && history.state.sk === 'search') history.back(); else show('status');
  }
  function place(inPanel) {
    const f = $('#dbs-form'), to = $(inPanel ? '#srch-home' : '#dbs-home');
    if (f && to && f.parentElement !== to) to.appendChild(f);
  }
  // the last question, for a reload of the panel (this browser tab only);
  // read back only through the same checks a typed one passes
  function keep() {
    const q = { call: clean($('#dbs-call').value), band: $('#dbs-band').value, mode: $('#dbs-mode').value, cont: $('#dbs-cont').value,
                when: $('#dbs-when').value,
                snr_lo: $('#dbs-snr-lo').value, snr_hi: $('#dbs-snr-hi').value };
    try { sessionStorage.setItem('skdbs', JSON.stringify(q)); } catch (e) { /* private window */ }
    return q;
  }
  function restore() {
    let q = null;
    try { q = JSON.parse(sessionStorage.getItem('skdbs') || 'null'); } catch (e) { q = null; }
    return fill(q);
  }
  // a question into the form — the stored one or a shared link's — taken
  // only as far as a typed one would pass: a call callOk takes, a band, mode,
  // continent or time the lists offer, the SNR whole dB
  function fill(q) {
    if (!q || typeof q !== 'object') return false;
    const call = typeof q.call === 'string' ? clean(q.call).slice(0, 16) : '';
    if (!callOk(call)) return false;
    $('#dbs-call').value = call;
    for (const [id, v] of [['#dbs-band', q.band], ['#dbs-mode', q.mode], ['#dbs-cont', q.cont], ['#dbs-when', q.when]]) {
      const sel = $(id);
      if (typeof v === 'string' && [...sel.options].some((o) => o.value === v)) sel.value = v;
    }
    // the bands come with the first status: picked once they are there (bandsFill)
    S.wantBand = typeof q.band === 'string' && q.band && $('#dbs-band').value !== q.band ? q.band : null;
    for (const [id, v] of [['#dbs-snr-lo', q.snr_lo], ['#dbs-snr-hi', q.snr_hi]]) {
      $(id).value = typeof v === 'string' && /^-?\d{1,2}$/.test(v) ? v : '';
    }
    clearShow();
    return true;
  }
  // the field's × and the form's "clear all": shown while there is something to clear
  const FIELDS = ['#dbs-call', '#dbs-band', '#dbs-mode', '#dbs-cont', '#dbs-when', '#dbs-snr-lo', '#dbs-snr-hi'];
  const clearShow = () => {
    $('#dbs-clear').hidden = !$('#dbs-call').value;
    $('#dbs-reset').hidden = !FIELDS.some((id) => $(id).value !== '' || ($(id).validity && $(id).validity.badInput));
  };
  function resetAll() {
    for (const id of FIELDS) $(id).value = '';
    S.wantBand = null;
    $('#dbs-msg').textContent = '';
    clearShow();
    counts();
    $('#dbs-call').focus();
  }
  // the results' view: unique calls and the sort, for this browser tab
  function viewKeep() {
    try { sessionStorage.setItem('skdbsv', JSON.stringify({ u: $('#dbs-uniq').checked, k: S.sort.k, d: S.sort.down })); } catch (e) { /* private window */ }
  }
  function viewRestore() {
    let v = null;
    try { v = JSON.parse(sessionStorage.getItem('skdbsv') || 'null'); } catch (e) { v = null; }
    if (!v || typeof v !== 'object') return;
    $('#dbs-uniq').checked = v.u === true;
    if (COLDEF.some((d) => d[0] === v.k)) S.sort = { k: v.k, down: v.d === true };
  }

  // ---- share: the search shown as a link ---------------------------------------------------
  function linkOf() {
    const q = S.asked || {};
    const p = new URLSearchParams();
    if (q.call) p.set('call', q.call);
    for (const [k, v] of [['band', q.band], ['mode', q.mode], ['cont', q.cont], ['days', q.when],
                          ['snr_min', q.snr_lo], ['snr_max', q.snr_hi]]) if (v) p.set(k, v);
    if (S.uniq) p.set('unique', '1');
    if (S.sort.k !== 't' || !S.sort.down) { p.set('sort', S.sort.k); p.set('order', S.sort.down ? 'desc' : 'asc'); }
    return `${location.href.split('#')[0]}#search?${p}`;
  }
  // a LAN address works on the LAN only: the field says so
  const lanHost = (h) => /^(localhost|127\.|10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|169\.254\.|\[?::1\]?$|\[?f[cd][0-9a-f]{2}:)/i.test(h) ||
    /\.(local|lan|home|internal)$/i.test(h) || !/[.:]/.test(h);   // one word: a name on this network
  function linkHide() { $('#dbs-link').hidden = true; }
  async function share() {
    if (!S.asked) return;
    const url = linkOf();
    const box = $('#dbs-link'), f = $('#dbs-link-url'), note = $('#dbs-link-note');
    if (navigator.share && matchMedia('(pointer: coarse)').matches) {
      try { await navigator.share({ title: document.title, text: `Search the spots: ${S.asked.call || '*'}`, url }); return; }
      catch (e) { if (e && e.name === 'AbortError') return; /* no share sheet: the field below */ }
    }
    f.value = url;
    box.hidden = false;
    f.focus();
    f.select();
    let copied = false;
    try { if (navigator.clipboard && window.isSecureContext) { await navigator.clipboard.writeText(url); copied = true; } } catch (e) { /* refused */ }
    if (!copied) { try { copied = document.execCommand('copy'); } catch (e) { copied = false; } }   // a plain-http page: no clipboard API
    note.textContent = (copied ? 'link copied' : 'copy the link (Ctrl+C)') +
      (lanHost(location.hostname) ? ' — this page\'s address is on your LAN: the link opens on this network only' : '');
    note.classList.toggle('warn', lanHost(location.hostname));
  }
  // a shared link: #search?… — read once the database answers (after a
  // sign-in, too); its question replaces the one this tab kept
  function linkParse() {
    const m = /^#search\?(.{0,400})$/.exec(location.hash);
    if (!m) return null;
    const p = new URLSearchParams(m[1]);
    const g = (k) => (p.get(k) || '').slice(0, 16);
    return { call: g('call'), band: g('band'), mode: g('mode'), cont: g('cont'), when: g('days'),
             snr_lo: g('snr_min'), snr_hi: g('snr_max'), unique: p.get('unique') === '1', sort: g('sort'), order: g('order') };
  }
  function linkApply() {
    const q = S.link;
    S.link = null;
    try { history.replaceState(null, '', location.pathname + location.search); } catch (e) { /* a sandboxed frame */ }
    bandsFill();
    if (!fill(q)) { if (tab === 'search') show('status'); return; }
    $('#dbs-uniq').checked = q.unique;
    if (COLDEF.some((d) => d[0] === q.sort)) S.sort = { k: q.sort, down: q.order !== 'asc' };
    viewKeep();
    uniqShow();
    S.rows = [];
    search(false);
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
        kv('the call\'s score', num(score)) + (gate == null ? '' : kv('the learned gate\'s p (until 2026-12-24)', num(gate))) +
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
    filter: 'turned down by [filter]', gate: 'the learned gate held the line back (until 2026-12-24)', 'rbn-gate': 'held, then no longer passed the RBN gate',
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
    for (const r of sorted()) {
      lines.push([when(col(r, 't')), (col(r, 'hz') / 1000).toFixed(1), col(r, 'call'), col(r, 'mode'), col(r, 'band'),
                  col(r, 'snr') == null ? '' : col(r, 'snr') / 10, col(r, 'speed') ? col(r, 'speed') / 10 : '',
                  (col(r, 'flags') & 1) ? 'not CQ' : col(r, 'src'), col(r, 'phase_db') == null ? '' : col(r, 'phase_db') / 10,
                  col(r, 'msg')].map(q).join(','));
    }
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([lines.join('\n') + '\n'], { type: 'text/csv' }));
    const call = clean($('#dbs-call').value);
    a.download = `spots-${anyCall(call) ? 'all' : call.replace(/[*/]/g, '_')}.csv`;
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
    if (S.wantBand && names.includes(S.wantBand)) sel.value = S.wantBand;
    S.wantBand = null;
  }

  function tick() {                                   // after each status.json
    const box = $('#dbs');
    if (!box) return;
    const on = !!(status && status.db && status.db.search);
    box.hidden = !on;
    if (!on) {
      if (tab === 'search' && status) show('status');   // no database (any more): nothing to show there
      return;
    }
    bandsFill();                                      // before a pending search: its band may be one of them
    if (S.link) { S.pending = false; linkApply(); }
    else if (S.pending) { S.pending = false; if (tab === 'search') search(false); }
    counts();
  }

  function init() {
    if (!$('#dbs')) return;
    $('#dbs-form').addEventListener('submit', (e) => { e.preventDefault(); search(false); });
    $('#dbs-more').addEventListener('click', () => search(true));
    $('#dbs-csv').addEventListener('click', csv);
    $('#dbs-share').addEventListener('click', share);
    $('#dbs-link-x').addEventListener('click', linkHide);
    S.link = linkParse();
    window.addEventListener('hashchange', () => { const l = linkParse(); if (l) { S.link = l; tick(); } });
    $('#dbs-form').addEventListener('input', clearShow);
    $('#dbs-form').addEventListener('change', clearShow);
    $('#dbs-call').addEventListener('input', uniqShow);
    $('#dbs-clear').addEventListener('click', () => {
      $('#dbs-call').value = '';
      $('#dbs-msg').textContent = '';
      clearShow();
      uniqShow();
      $('#dbs-call').focus();
    });
    $('#dbs-reset').addEventListener('click', () => { resetAll(); uniqShow(); });
    viewRestore();
    $('#dbs-uniq').addEventListener('change', () => {
      viewKeep();
      if (S.rows.length || !$('#dbs-res').hidden) search(false);   // the same question, each call once (or not)
    });
    $('#srch-back').addEventListener('click', back);
    $('#dbs-calls').addEventListener('click', (e) => {
      const a = e.target.closest('a.dbs-c');
      if (!a) return;
      e.preventDefault();
      $('#dbs-call').value = a.textContent;
      clearShow();
      search(false);
    });
    window.addEventListener('popstate', (e) => {
      if (tab === 'search' && !(e.state && e.state.sk === 'search')) show('status');
    });
    let rs = 0;
    window.addEventListener('resize', () => { clearTimeout(rs); rs = setTimeout(drawCharts, 200); });
    tabs.search = {
      enter() {
        place(true);
        // a reload on the panel: the last question again; else the field.
        // Not when a search opens it (S.busy): the first search after the
        // page loaded took the stored question over the one just typed
        // (2026-12-13, Dan: "ok3kw … seznam předchozího hledání ok1cf")
        if (!S.rows.length && !S.busy && !S.link && restore()) {
          if (status && status.db && status.db.search) search(false); else S.pending = true;   // after the first status
        } else if (!S.rows.length) $('#dbs-call').focus();
        drawCharts();
      },
      leave() { place(false); },
    };
    if (tab === 'search') tabs.search.enter();
    for (const id of ['#dbs-band', '#dbs-mode', '#dbs-when']) $(id).addEventListener('change', () => counts());
    $('#dbs-t').addEventListener('click', (e) => {
      const th = e.target.closest('th[data-k]');
      if (th) {
        const k = th.dataset.k, d = e.target.closest('i[data-d]');
        if (d) S.sort = { k, down: d.dataset.d === 'dn' };
        else if (S.sort.k === k) S.sort = { k, down: !S.sort.down };
        else S.sort = { k, down: !UP_FIRST.has(k) };
        viewKeep();
        draw();
        return;
      }
      const a = e.target.closest('a.dbs-c');
      if (a) {
        e.preventDefault();
        $('#dbs-call').value = a.textContent;
        clearShow();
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
