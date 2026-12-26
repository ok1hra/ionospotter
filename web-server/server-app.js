// server-app.js — the IonoSpotter Server's page (docs/SERVER.md): every
// station's spots as one stream. The map, the DX cluster and their filters
// are the station's own (map.js, dxc.js in its server mode); this file only
// fetches /api/stations and /api/spots, draws the header — the stations
// online and a bar each of what it spotted in 30 min — and the palette of
// the stations behind a spot's "+N".
'use strict';

const $ = (q) => document.querySelector(q);
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
// as app.js: a frequency with a space after the MHz
function fmtKhz(khz, d = 1, sep = ' ') {
  if (khz === undefined || khz === null || !Number.isFinite(Number(khz))) return '–';
  const [i, f] = (d === null ? String(Number(khz)) : Number(khz).toFixed(d)).split('.');
  return `${i.replace(/\B(?=(\d{3})+(?!\d))/g, sep)}${f !== undefined ? `.${f}` : ''}`;
}
const status = null;                // dxc.js asks it for a band's phasing: none here
const utc = (t) => new Date(t * 1000).toISOString().slice(11, 16);

const S = { stations: [], raw: [], list: [], skew: 0, mounted: false, shown: [], marked: null, at: 0 };
const MAX_AGE_S = 30 * 60;

// this window's own id (OPs: the page's windows open now, as the station's page counts them)
const WIN = (() => {
  try {
    let id = sessionStorage.getItem('skwin');
    if (!/^[0-9a-f]{24}$/.test(id || '')) {
      const b = new Uint8Array(12); crypto.getRandomValues(b);
      id = Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
      sessionStorage.setItem('skwin', id);
    }
    return id;
  } catch (e) { return ''; }
})();
async function getJSON(u) {
  const r = await fetch(u, { cache: 'no-store', headers: WIN ? { 'X-Sk-Seat': WIN } : {} });
  if (!r.ok) throw new Error(`${u}: ${r.status}`);
  return r.json();
}

// ---- the header: the stations online, a bar each ---------------------------------
function renderStations(d) {
  const key = (l) => l.map((s) => `${s.call}${s.wf ? '+' : ''}`).join(' ');
  const was = key(S.stations);
  S.stations = d.stations || [];
  S.info = d;                       // the header's telnet and OPs (drawHead)
  $('#srv-name').textContent = d.name || 'IonoSpotter Server';
  document.title = d.name || 'IonoSpotter Server';
  newVersion(d.version);
  drawNote(d.note);
  drawHead();
  if (S.mounted && key(S.stations) !== was) serverMode();
}

// A new version of the server: the page reloads itself, Ctrl-F5's way
// (hardreload.js; Dan, 2026-12-11) — not while a text field has the focus,
// a dialog or the reporters' palette is open: the next poll (10 s) tries again.
let seenVersion = '';
function newVersion(v) {
  if (!v) return;
  if (!seenVersion) { seenVersion = v; return; }
  if (v === seenVersion) return;
  const a = document.activeElement;
  if (document.querySelector('dialog[open]') || !$('#rep-pal').hidden ||
      (a && (a.tagName === 'TEXTAREA' || (a.tagName === 'INPUT' && /^(text|search|password|number|)$/.test(a.type || ''))))) return;
  window.skHardReload();
}

// The manager's note (admin.html; Dan, 2026-12-11): a strip under the top bar
// while the server gives one; × hides that text (localStorage sknote), a
// changed text shows again.
function drawNote(t) {
  const el = $('#srv-note');
  if (!el) return;
  let closed = '';
  try { closed = localStorage.getItem('sknote') || ''; } catch (e) { /* private mode */ }
  el.hidden = !t || t === closed;
  if (t && $('#srv-note-t').textContent !== t) $('#srv-note-t').textContent = t;
}
$('#srv-note-x')?.addEventListener('click', () => {
  try { localStorage.setItem('sknote', $('#srv-note-t').textContent); } catch (e) { /* private mode */ }
  $('#srv-note').hidden = true;
});

// the DX cluster's server mode: the stations, and those that share their waterfall
function serverMode() {
  Dxc.setServer(S.stations.map((s) => s.call), S.stations.filter((s) => s.wf).map((s) => s.call));
}

function drawHead() {
  const n = S.stations.length, d = S.info || {};   // sk-filter may draw it before the first answer
  // the station's header's telnet and OPs, the same words and the same | between the
  // items (app.js renderStatus, HDR_SEP — Dan, 2026-12-22)
  $('#srv-strip').innerHTML = [
    `<span><b>${n}</b> station${n === 1 ? '' : 's'} online</span>`,
    `<span><b>${S.raw.length}</b> spotted stations in 30 min</span>`,
    d.telnet != null ? `<span title="${d.telnet} client${d.telnet === 1 ? '' : 's'} on the server's telnet port">telnet <b>${d.telnet}</b></span>` : '',
    d.ops != null ? `<span title="OPs: ${d.ops} window${d.ops === 1 ? '' : 's'} of this page open now — the operators and visitors online, this one too">OPs <b>${d.ops}</b></span>` : '',
    // the version after OPs (Dan, 2026-12-11 — the station's header the same, app.js renderStatus)
    d.version ? `<span class="hdr-ver" title="${esc(`IonoSpotter Server ${d.version}`)}">v${esc(d.version.replace(/-.*/, ''))}</span>` : '',
  ].filter(Boolean).join(' <span class="hdr-sep" aria-hidden="true"></span> ');
  $('#srv-list').innerHTML = n ? S.stations.map((s) => {
    const on = (s.on || []).map((x) => x.replace(':', ' ')).join(', ');
    const tip = [`${s.call}${s.loc ? ` · ${s.loc}` : ''}${s.name ? ` · ${s.name}` : ''}`, `IonoSpotter ${s.version}`,
      `online since ${utc(s.since)} UTC`, on ? `decodes ${on}` : 'decodes nothing now'].join('\n');
    return `<button type="button" class="srv-st${Dxc.srcOn(s.call) ? '' : ' off'}" data-st="${esc(s.call)}" title="${esc(tip)}">` +
      `<span class="dot"></span><b>${esc(s.call)}</b>${s.loc ? ` <small>${esc(s.loc)}</small>` : ''}` +
      `${s.wf ? ' <span class="wf" title="shares its waterfall through this server">' + SkTheme.icon('sound') + '</span>' : ''}` +
      `${s.name ? ` <small class="mut">${esc(s.name)}</small>` : ''}</button>`;
  }).join('') : '<span class="mut">no station online</span>';
  renderBars();
}

function renderBars() {
  const el = $('#srv-bars'), list = S.stations;
  if (!list.length) { el.innerHTML = ''; return; }
  const max = Math.max(1, ...list.map((s) => s.spots30 || 0));
  const H = 90;
  el.innerHTML = `<div class="bars">${list.map((s) => {
    const v = s.spots30 || 0, h = Math.max(v ? 2 : 0, Math.round((v / max) * H));
    return `<button type="button" class="bar${Dxc.srcOn(s.call) ? '' : ' off'}" data-st="${esc(s.call)}" ` +
      `title="${esc(`${s.call}: ${v} station${v === 1 ? '' : 's'} spotted in 30 min — click: only ${s.call}'s spots`)}">` +
      `<span class="v">${v}</span><span class="col" style="height:${h}px"></span><span class="l">${esc(s.call)}</span></button>`;
  }).join('')}</div>`;
}

// a station's bar or chip: only its spots; again (or every station shown already only it): all
function pickStation(call) {
  const alone = S.stations.every((s) => (s.call === call) === Dxc.srcOn(s.call));
  if (alone) Dxc.setAll('src'); else Dxc.setOnly('src', call);
}
document.addEventListener('click', (e) => {
  const b = e.target.closest('[data-st]');
  if (b && (b.closest('#srv-bars') || b.closest('#srv-list'))) pickStation(b.dataset.st);
});

// ---- the map and the DX cluster ----------------------------------------------------
function mapDraw() {
  const last = new Map();                  // a call once, at its newest spot
  for (const s of S.shown) {
    const o = last.get(s.call);
    if (!o || s.t > o.t) last.set(s.call, s);
  }
  SkMap.update([...last.values()].map((s) => ({ ...s, hi: s.call === S.marked, watch: Dxc.watched(s.call) })),
               { locator: S.loc || '', centre: null, call: '' });
}
function renderAge() {
  const a = Dxc.age();
  for (const btn of document.querySelectorAll('#map-age button')) btn.classList.toggle('on', Number(btn.dataset.age) === a);
}
$('#map-age').addEventListener('click', (e) => {
  const btn = e.target.closest('button[data-age]');
  if (btn) Dxc.setAge(Number(btn.dataset.age));
});
window.addEventListener('sk-filter', () => { renderAge(); drawHead(); });

function ageSpots() {
  const now = Date.now() / 1000 + S.skew;
  S.list = S.raw.map((s) => ({ ...s, age: now - s.t })).filter((s) => s.age <= MAX_AGE_S);
  if (!S.mounted) {
    SkMap.mount($('#skmap'));
    Dxc.mount($('#dxc'), (shown, marked) => { S.shown = shown; S.marked = marked; mapDraw(); renderAge(); });
    serverMode();
    S.mounted = true;
    SkMap.update([], { locator: S.loc || '', centre: null, call: '' });
  }
  const bands = [...new Set(S.list.map((s) => s.band))];
  Dxc.update(S.list, bands, []);
}

// ---- "+N": the stations that heard it ----------------------------------------------
window.addEventListener('sk-reporters', (e) => {
  const { spot, anchor } = e.detail, pal = $('#rep-pal');
  const reps = [...(spot.reporters || [])].sort((a, b) => (b.snr ?? -99) - (a.snr ?? -99));
  pal.innerHTML = `<div class="rp-h"><b>${esc(spot.call)}</b> ${esc(spot.band)} ${esc(spot.mode)} — ${reps.length} stations` +
    `<button type="button" class="rp-x" aria-label="close">${SkTheme.icon('close')}</button></div>` +
    `<table class="grid"><thead><tr><th>Station</th><th>UTC</th><th>kHz</th><th>SNR</th><th>${spot.mode === 'CW' ? 'WPM' : ''}</th><th>Φ dB</th></tr></thead><tbody>` +
    reps.map((r) => `<tr><td><b>${esc(r.src)}</b>${r.nocq ? ' <small class="mut">·DE</small>' : ''}` +
      // merged decoding: only that station's antenna A / B decoded it (dxc.js's mark)
      `${r.alone ? ` <small class="rp-alone" title="merged decoding: only its antenna ${esc(r.alone.toUpperCase().split('').join(' and '))} decoded it, its combination did not">${esc(r.alone.toUpperCase())} alone</small>` : ''}</td><td>${utc(r.t)}</td>` +
      `<td>${fmtKhz(r.khz)}</td><td>${r.snr ?? '–'}</td><td>${r.speed ?? ''}</td><td>${r.phase != null ? r.phase : ''}</td></tr>`).join('') +
    '</tbody></table><small class="mut">the loudest first · SNR as each station measures it</small>';
  pal.hidden = false;
  const r = anchor.getBoundingClientRect();
  pal.style.left = `${Math.max(8, Math.min(window.innerWidth - pal.offsetWidth - 8, r.left - pal.offsetWidth / 2))}px`;
  pal.style.top = `${Math.min(window.innerHeight - pal.offsetHeight - 8, r.bottom + 6) + window.scrollY}px`;
});
document.addEventListener('click', (e) => {
  const pal = $('#rep-pal');
  if (pal.hidden) return;
  if (e.target.closest('.rp-x') || (!pal.contains(e.target) && !e.target.closest('.dxc-more, .dxc-play-srv'))) pal.hidden = true;
});
document.addEventListener('keydown', (e) => { if (e.key === 'Escape') $('#rep-pal').hidden = true; });

// ---- the speaker: whose waterfall (those that heard it and share theirs, the loudest first)
window.addEventListener('sk-listen-srv', (e) => {
  const { spot, anchor, wf } = e.detail, pal = $('#rep-pal'), share = new Set(wf);
  const reps = (spot.reporters || []).filter((r) => share.has(r.src)).sort((a, b) => (b.snr ?? -99) - (a.snr ?? -99));
  const hz = (r) => Math.round((r.khz || spot.khz) * 1000);
  pal.innerHTML = `<div class="rp-h">listen to <b>${esc(spot.call)}</b> ${esc(spot.band)} ${esc(spot.mode)} through` +
    '<button type="button" class="rp-x" aria-label="close">' + SkTheme.icon('close') + '</button></div>' +
    `<table class="grid"><thead><tr><th>Station</th><th>SNR</th><th>kHz</th><th></th></tr></thead><tbody>${reps.map((r) =>
      `<tr><td><b>${esc(r.src)}</b></td><td>${r.snr ?? '–'}</td><td>${fmtKhz(r.khz)}</td>` +
      `<td><a href="rx/${encodeURIComponent(r.src)}/#listen=${hz(r)}&amp;mode=${encodeURIComponent(spot.mode)}" target="_blank" rel="noopener" ` +
      `title="${esc(`${r.src}'s waterfall through this server, tuned to ${spot.call} (a new tab)`)}">its waterfall ↗</a></td></tr>`).join('')}</tbody></table>` +
    '<small class="mut">the loudest first · the station\'s own page through this server; its address is never shown</small>';
  pal.hidden = false;
  const r = anchor.getBoundingClientRect();
  pal.style.left = `${Math.max(8, Math.min(window.innerWidth - pal.offsetWidth - 8, r.left))}px`;
  pal.style.top = `${Math.min(window.innerHeight - pal.offsetHeight - 8, r.bottom + 6) + window.scrollY}px`;
});

// ---- the polls ---------------------------------------------------------------------
async function refresh() {
  try {
    const [st, sp] = await Promise.all([getJSON('api/stations'), getJSON(`api/spots?minutes=${MAX_AGE_S / 60}`)]);
    S.skew = sp.now - Date.now() / 1000;
    S.raw = sp.spots || [];
    S.loc = sp.locator || '';
    renderStations(st);
    ageSpots();
  } catch (err) {
    $('#srv-strip').innerHTML = `<span class="bad">the server does not answer (${esc(err.message)})</span>`;
  }
}
refresh();
setInterval(refresh, 10000);

// ---- the tabs ----------------------------------------------------------------------
document.querySelector('#nav').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-tab]');
  if (!b) return;
  for (const x of document.querySelectorAll('#nav button[data-tab]')) x.classList.toggle('on', x === b);
  $('#tab-status').hidden = b.dataset.tab !== 'status';
  $('#srv-head').hidden = b.dataset.tab !== 'status';
  $('#tab-compare').hidden = b.dataset.tab !== 'compare';
  if (b.dataset.tab === 'compare') cmpStations();
  else history.replaceState(null, '', location.pathname);
});

// ---- the comparison (/api/compare: docs/SERVER.md "The comparison") ----------------
const CMP_COL = [1, 2, 3, 4, 5, 6, 7, 8].map((i) => SkTheme.c(`--s${i}`));
const CMP = { picked: [], hours: 24, known: [] };
const BAND_ORDER = ['2200m', '630m', '160m', '80m', '60m', '40m', '30m', '20m', '17m', '15m', '12m', '10m', '6m'];
const pct = (a, b) => (b ? Math.round((100 * a) / b) : 0);

async function cmpStations() {
  try {
    const d = await getJSON('api/compare/stations');
    if (!d.ok) throw new Error(d.error || 'no answer');
    const online = new Set(S.stations.map((s) => s.call));
    CMP.known = (d.stations || []).sort((a, b) => (online.has(b.call) - online.has(a.call)) || (b.last - a.last));
    if (!CMP.picked.length) CMP.picked = CMP.known.slice(0, 2).map((s) => s.call);
    drawPicker();
    const sel = $('#cmp-band');
    if (sel.options.length < 2) sel.insertAdjacentHTML('beforeend', BAND_ORDER.map((b) => `<option>${b}</option>`).join(''));
    if (CMP.autorun) {
      sel.value = CMP.autorun.band;
      $('#cmp-mode').value = CMP.autorun.mode;
      CMP.autorun = null;
      if (CMP.picked.length >= 2) $('#cmp-go').click();
    }
  } catch (err) {
    $('#cmp-msg').textContent = `the stations could not be read (${err.message})`;
  }
}
function drawPicker() {
  const online = new Set(S.stations.map((s) => s.call));
  $('#cmp-st').innerHTML = CMP.known.map((s) => {
    const i = CMP.picked.indexOf(s.call);
    return `<label class="${i >= 0 ? 'on' : ''}" title="${esc(`kept from ${s.first ? utc(s.first) : '?'}; last decoding ${s.last ? new Date(s.last * 1000).toISOString().slice(0, 16).replace('T', ' ') : '?'} UTC`)}">` +
      `<input type="checkbox" data-cs="${esc(s.call)}"${i >= 0 ? ' checked' : ''}>` +
      `<span class="sw" style="background:${i >= 0 ? CMP_COL[i % 8] : 'var(--text-3)'}"></span>${esc(s.call)}${online.has(s.call) ? '' : ' <small class="mut">offline</small>'}</label>`;
  }).join('') || '<span class="mut">no station kept yet</span>';
}
$('#cmp-st').addEventListener('change', (e) => {
  const c = e.target.dataset.cs;
  if (!c) return;
  if (e.target.checked && CMP.picked.length < 8) CMP.picked.push(c);
  else if (!e.target.checked) CMP.picked = CMP.picked.filter((x) => x !== c);
  drawPicker();
});
$('#cmp-h').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-h]');
  if (!b) return;
  CMP.hours = Number(b.dataset.h);
  for (const x of document.querySelectorAll('#cmp-h button')) x.classList.toggle('on', x === b);
});
$('#cmp-go').addEventListener('click', async () => {
  if (CMP.picked.length < 2) { $('#cmp-msg').textContent = 'pick two stations at least'; return; }
  $('#cmp-msg').textContent = 'comparing…';
  const u = new URLSearchParams({ st: CMP.picked.join(','), hours: CMP.hours });
  if ($('#cmp-band').value) u.set('band', $('#cmp-band').value);
  if ($('#cmp-mode').value) u.set('mode', $('#cmp-mode').value);
  try {
    const d = await getJSON(`api/compare?${u}`);
    if (!d.ok) throw new Error(d.error || 'no answer');
    history.replaceState(null, '', `#compare?${u}`);   // a link to this comparison
    $('#cmp-msg').textContent = `${d.events} station${d.events === 1 ? '' : 's'} on air two or more of them could hear, from ${d.rows} spots`;
    drawCompare(d);
  } catch (err) {
    $('#cmp-msg').innerHTML = `<span class="bad">${esc(err.message)}</span>`;
  }
});

// the land (map50.js: Natural Earth outlines, [lat, lon] × 100) as one path, equirectangular — kept
let LAND = null;
function land(W, H) {
  if (LAND || typeof LAND_OUTLINES === 'undefined') return LAND || '';
  let d = '';
  for (const ring of LAND_OUTLINES) {
    if (ring.length < 3 || ring[0][0] < -6000) continue;          // Antarctica: as map.js
    let lx = null, ly = null, part = '', off = 0, rawx = null;
    for (const [la, lo] of ring) {
      const x0 = ((lo / 100 + 180) / 360) * W, y = ((90 - la / 100) / 180) * H;
      if (rawx != null && x0 - rawx > W / 2) off -= W;              // over the date line: unwrapped,
      else if (rawx != null && rawx - x0 > W / 2) off += W;         // what falls outside is clipped
      rawx = x0;
      const x = x0 + off;
      if (lx != null && Math.abs(x - lx) < 0.8 && Math.abs(y - ly) < 0.8) continue;
      part += `${lx == null ? 'M' : 'L'}${x.toFixed(1)} ${y.toFixed(1)}`;
      lx = x; ly = y;
    }
    d += `${part}Z`;
  }
  LAND = `<path d="${d}" fill="var(--map-land)" stroke="var(--map-border)" stroke-width=".3"/>`;
  return LAND;
}

function drawCompare(d) {
  const st = d.stations, col = (i) => CMP_COL[i % 8];
  const key = `<div class="cmp-key">${st.map((s, i) => `<span><i style="background:${col(i)}"></i>${esc(s.call)}</span>`).join('')}</div>`;
  // the summary
  let h = `<div class="wrap"><table class="grid"><thead><tr><th>Station</th><th title="the stations on air while this one was decoding their band and mode (another one of the picked heard them)">could hear</th>` +
    '<th>heard</th><th>of those</th><th title="heard by this station and none of the others">heard alone</th></tr></thead><tbody>' +
    st.map((s, i) => `<tr><td><span class="cmp-key"><span><i style="background:${col(i)}"></i><b>${esc(s.call)}</b></span></span></td>` +
      `<td>${s.could}</td><td>${s.heard}</td><td>${pct(s.heard, s.could)} %</td><td>${s.alone}</td></tr>`).join('') + '</tbody></table></div>';
  h += '<div class="cmp-grid">';
  // each pair: alone / both / alone, the SNR difference
  for (const p of d.pairs.slice(0, 6)) {
    const A = st[p.a], B = st[p.b], tot = p.both + p.a_only + p.b_only;
    const seg = (n, c, t) => (n ? `<span style="flex:${n};background:${c}" title="${esc(t)}">${pct(n, tot) >= 8 ? n : ''}</span>` : '');
    const bins = p.dsnr, max = Math.max(1, ...bins), n = bins.reduce((a, b) => a + b, 0);
    let med = null, acc = 0;
    for (let k = 0; k < 31 && n; k++) { acc += bins[k]; if (acc >= n / 2) { med = (k - 15) * 2; break; } }
    const W = 400, H = 120, bw = W / 31;
    const svg = `<svg viewBox="0 0 ${W} ${H + 18}" aria-label="the SNR difference">` +
      bins.map((v, k) => `<rect x="${(k * bw + 1).toFixed(1)}" y="${(H - (v / max) * H).toFixed(1)}" width="${(bw - 2).toFixed(1)}" height="${((v / max) * H).toFixed(1)}" fill="${k < 15 ? col(p.b) : k > 15 ? col(p.a) : 'var(--text-2)'}"><title>${(k - 15) * 2} dB: ${v}</title></rect>`).join('') +
      `<line x1="${W / 2}" y1="0" x2="${W / 2}" y2="${H}" stroke="var(--line-2)"/>` +
      [-30, -20, -10, 0, 10, 20, 30].map((x) => `<text x="${((x / 2 + 15) * bw + bw / 2).toFixed(1)}" y="${H + 14}" text-anchor="middle">${x > 0 ? '+' : ''}${x}</text>`).join('') + '</svg>';
    h += `<div class="cmp-card"><h3>${esc(A.call)} and ${esc(B.call)}</h3>` +
      `<div class="cmp-split">${seg(p.a_only, col(p.a), `${A.call} alone: ${p.a_only}`)}${seg(p.both, 'var(--text)', `both: ${p.both}`)}${seg(p.b_only, col(p.b), `${B.call} alone: ${p.b_only}`)}</div>` +
      `<div class="cmp-key"><span><i style="background:${col(p.a)}"></i>${esc(A.call)} alone ${p.a_only}</span><span><i style="background:var(--text)"></i>both ${p.both}</span><span><i style="background:${col(p.b)}"></i>${esc(B.call)} alone ${p.b_only}</span></div>` +
      `<h3 class="nx">SNR ${esc(A.call)} − ${esc(B.call)} on the stations both heard${med != null ? ` · median ${med > 0 ? '+' : ''}${med} dB` : ''}</h3>${svg}</div>`;
  }
  // by band and by hour: the share each heard of what it could
  const shares = (rows, label, title) => {
    const W = 420, H = 140, gw = W / Math.max(1, rows.length), bw = Math.max(2, Math.min(22, (gw - 6) / st.length));
    return `<div class="cmp-card"><h3>${title}</h3><svg viewBox="0 0 ${W} ${H + 18}">` + rows.map((r, g) => st.map((s, i) => {
      const v = pct(r.heard[i], r.could[i]);
      return `<rect x="${(g * gw + (gw - bw * st.length) / 2 + i * bw).toFixed(1)}" y="${(H - (v / 100) * H).toFixed(1)}" width="${(bw - 1).toFixed(1)}" height="${((v / 100) * H).toFixed(1)}" fill="${col(i)}"><title>${esc(label(r, g))} · ${esc(s.call)}: ${r.heard[i]} of ${r.could[i]} (${v} %)</title></rect>`;
    }).join('') + `<text x="${(g * gw + gw / 2).toFixed(1)}" y="${H + 14}" text-anchor="middle">${esc(label(r, g))}</text>`).join('') + `</svg>${key}</div>`;
  };
  if (d.bands.length) h += shares(d.bands, (r) => r.band, 'Heard of what it could hear, by band');
  h += shares(d.hours.map((r, i) => ({ ...r, h: i })), (r, g) => (g % 3 === 0 ? String(g).padStart(2, '0') : ''), 'Heard of what it could hear, by UTC hour');
  // the world: by continent and by DXCC (who heard more, from the calls' countries)
  const dx = new Map(), ct = new Map();
  for (const [call, ev, ...hs] of d.calls) {
    const w = SkMap.locate(call), c = typeof Cont !== 'undefined' ? Cont.of(call) : '';
    const add = (m, k, extra) => {
      if (!k) return;
      const o = m.get(k) || { ev: 0, h: st.map(() => 0), ...extra };
      o.ev += ev;
      hs.forEach((v, i) => { o.h[i] += v; });
      m.set(k, o);
    };
    if (w) add(dx, w.name, { lat: w.lat, lon: w.lon });
    add(ct, c, {});
  }
  const W = 840, H = 420;
  const px = (lon) => ((lon + 180) / 360) * W, py = (lat) => ((90 - lat) / 180) * H;
  let map = `<svg viewBox="0 0 ${W} ${H}" aria-label="who heard more, by DXCC"><rect width="${W}" height="${H}" fill="var(--map-sea)"/>${land(W, H)}`;
  for (let lo = -150; lo <= 150; lo += 30) map += `<line x1="${px(lo)}" y1="0" x2="${px(lo)}" y2="${H}" stroke="var(--line)"/>`;
  for (let la = -60; la <= 60; la += 30) map += `<line x1="0" y1="${py(la)}" x2="${W}" y2="${py(la)}" stroke="var(--line)"/>`;
  const maxEv = Math.max(1, ...[...dx.values()].map((o) => o.ev));
  for (const [name, o] of [...dx.entries()].sort((a, b) => b[1].ev - a[1].ev)) {
    const best = o.h.indexOf(Math.max(...o.h)), tie = o.h.filter((v) => v === o.h[best]).length > 1;
    const r = 3 + 12 * Math.sqrt(o.ev / maxEv);
    map += `<circle cx="${px(o.lon).toFixed(1)}" cy="${py(o.lat).toFixed(1)}" r="${r.toFixed(1)}" fill="${tie ? 'var(--text-2)' : col(best)}" fill-opacity=".8">` +
      `<title>${esc(name)}: ${o.ev} heard on air · ${st.map((s, i) => `${s.call} ${o.h[i]}`).join(' · ')}</title></circle>`;
  }
  map += '</svg>';
  h += `<div class="cmp-card" style="grid-column:1/-1"><h3>Who heard more, by DXCC <span class="mut">(a dot a country, its colour the station that heard most of its stations, grey a tie; the size how many)</span></h3>${map}${key}</div>`;
  const conts = [...ct.entries()].sort((a, b) => b[1].ev - a[1].ev);
  h += `<div class="cmp-card"><h3>By continent</h3><table class="grid cmp-dx"><tbody>${conts.map(([c, o]) => `<tr><td><b>${esc(c)}</b></td><td>${o.ev}</td><td><div class="bar2">${o.h.map((v, i) => `<span style="flex:${v};background:${col(i)}" title="${esc(`${st[i].call}: ${v} of ${o.ev}`)}"></span>`).join('')}</div></td></tr>`).join('')}</tbody></table>${key}</div>`;
  h += '</div>';
  $('#cmp-out').innerHTML = h;
}

// a link to a comparison: #compare?st=A,B&hours=168&band=20m&mode=CW
(function cmpFromLink() {
  if (!location.hash.startsWith('#compare')) return;
  const q = new URLSearchParams(location.hash.slice(location.hash.indexOf('?') + 1));
  CMP.picked = (q.get('st') || '').split(',').filter(Boolean).slice(0, 8);
  const h = Number(q.get('hours'));
  if ([24, 168, 720].includes(h)) {
    CMP.hours = h;
    for (const x of document.querySelectorAll('#cmp-h button')) x.classList.toggle('on', Number(x.dataset.h) === h);
  }
  document.querySelector('#nav button[data-tab="compare"]').click();
  CMP.autorun = { band: q.get('band') || '', mode: q.get('mode') || '' };
})();
