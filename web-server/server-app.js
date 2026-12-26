// server-app.js — the IonoSpotter Server's page (docs/SERVER.md): every
// station's spots as one stream. From the top: the world (worldmap.js), the
// modes by band and continent (the station's own table, ladder.js), the QTHs,
// the DX cluster (dxc.js in its server mode) — one filter for all of them,
// the cluster's. This file fetches /api/stations and /api/spots, draws the
// header, the bands' and the QTHs' tables and the palette of the stations
// behind a spot's "+N"; and the comparison.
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

const S = { stations: [], raw: [], list: [], skew: 0, mounted: false, shown: [], marked: null, own: new Map(), modes: [] };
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

// ---- the header -------------------------------------------------------------------
function renderStations(d) {
  const key = (l) => l.map((s) => `${s.call}${s.wf ? '+' : ''}${s.loc || ''}`).join(' ');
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

// the DX cluster's server mode: the stations, those that share their waterfall, and where each is
const placeOf = (s) => SkMap.locToLL(s.loc) || SkMap.locate(s.call);   // no locator: its DXCC
function serverMode() {
  Dxc.setServer(S.stations.map((s) => s.call), S.stations.filter((s) => s.wf).map((s) => s.call),
                S.stations.map((s) => [s.call, placeOf(s)]).filter(([, at]) => at));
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
}

// ---- the modes by band and continent ---------------------------------------------------
// The station's table (app.js renderStatus) over every station's spots: a row a band, the stacked bar of its modes,
// each mode's number, the continents' heat map — the eyes of all three, and who decodes the band now in place of
// the decoders of one machine. The numbers pass every filter of the page; a mode or a band left out stays, grey.
const BANDS_DOWN = ['6m', '10m', '12m', '15m', '17m', '20m', '30m', '40m', '60m', '80m', '160m', '630m', '2200m'];   // the highest on top
const num = (n) => String(n).replace(/\B(?=(\d{3})+(?!\d))/g, ' ');
const plural = (n, w) => `${num(n)} ${w}${n === 1 ? '' : 's'}`;
function drawModes() {
  const age = Dxc.age(), list = Dxc.srvShown(new Set(['mode', 'band']));
  const on = new Map();                             // band → mode → the stations that decode it now
  for (const s of S.stations) {
    for (const x of s.on || []) {
      const [b, m] = x.split(':');
      if (!on.has(b)) on.set(b, new Map());
      if (!on.get(b).has(m)) on.get(b).set(m, []);
      on.get(b).get(m).push(s.call);
    }
  }
  const bands = BANDS_DOWN.filter((b) => on.has(b) || list.some((s) => s.band === b));
  const modes = LADDER_MODES.filter(([m]) => list.some((s) => s.mode === m) || [...on.values()].some((x) => x.has(m)));
  S.modes = modes.map(([m]) => m);
  const n = new Map(bands.map((b) => [b, Object.fromEntries(modes.map(([m]) => [m, 0]))]));
  for (const s of list) if (n.has(s.band) && s.mode in n.get(s.band)) n.get(s.band)[s.mode]++;
  const total = (v, all) => modes.reduce((a, [m]) => a + (all || modeOn(m) ? v[m] : 0), 0);
  const max = Math.max(1, ...bands.map((b) => total(n.get(b), true)));
  const counted = list.filter((s) => Dxc.bandOn(s.band) && modeOn(s.mode));
  const heat = heatByBand(bands.filter((b) => Dxc.bandOn(b)), (b) => counted.filter((s) => s.band === b), null, age * 60), heatRows = [];
  const what = 'the map, the bands, the QTHs and the DX cluster';
  const eye = (m, cls, inner) => `<button type="button" class="${cls}${modeOn(m) ? '' : ' x'}" data-mode="${m}" aria-pressed="${modeOn(m)}" aria-haspopup="menu" ` +
    `title="${m} ${modeOn(m) ? 'counted' : 'left out'} — click: OFF/ON, ONLY ${m}, or ALL the modes (${what})">${inner}</button>`;
  const cols = 4 + modes.length + 1 + CONT.length + 2;
  let h = `<tr class="head-row legend-row"><th colspan="${cols}" class="l"><div class="lad-legend">${modes.map(([m, c]) =>
    eye(m, 'lg', `${modeOn(m) ? EYE_ON : EYE_OFF}<i class="m-${c}"></i>${m} <b>${num(list.filter((s) => s.mode === m && Dxc.bandOn(s.band)).length)}</b>`)).join('')}</div></th></tr>` +
    `<tr class="head-row"><th></th><th class="l">band</th><th class="n" title="a call on a band in a mode once, whoever heard it">spots</th><th class="l bar" title="the band's spots by mode, in the modes' order and colours"></th>` +
    modes.map(([m, c]) => `<th class="mcol">${eye(m, 'lg', `${modeOn(m) ? EYE_ON : EYE_OFF}<span><i class="m-${c}"></i>${m}</span>`)}</th>`).join('') +
    '<th class="hm-pad"></th>' + CONT.map((c) => `<th class="hm${contOn(c) ? '' : ' x'}"><button type="button" data-cont="${c}" aria-pressed="${contOn(c)}" aria-haspopup="menu" ` +
      `title="${CONT_NAME[c]}: ${contOn(c) ? `the stations heard on the band in the last ${age} min, by any QTH — the modes counted, each call once` : 'left out'}. ` +
      `Click: OFF/ON, ONLY ${CONT_NAME[c]}, or ALL the continents (${what})">${contOn(c) ? EYE_ON : EYE_OFF}<span>${c}</span></button></th>`).join('') +
    '<th class="hm-pad"></th><th class="l w" title="the QTHs that decode the band now, in any mode">decoded by</th></tr>';
  for (const b of bands) {
    const v = n.get(b), off = !Dxc.bandOn(b), all = total(v, true), cnt = total(v), who = on.get(b) || new Map();
    const tip = esc(`${b}, spots in ${age} min: ${modes.filter(([m]) => v[m] || who.has(m)).map(([m]) => `${m} ${num(v[m])}${modeOn(m) ? '' : ' (left out)'}`).join(' · ') || 'none'}`);
    const calls = [...new Set([...who.values()].flat())].sort();
    const whoTip = calls.map((c) => `${c}: ${[...who].filter(([, l]) => l.includes(c)).map(([m]) => m).join(' ')}`).join('\n');
    h += `<tr class="${off ? 'off-map' : ''}"><td class="eye"><button type="button" data-band="${b}" aria-pressed="${!off}" aria-haspopup="menu" ` +
      `title="${b} ${off ? 'left out' : 'shown'} — click: OFF/ON, ONLY ${b}, or ALL the bands (${what})">${off ? EYE_OFF : EYE_ON}</button></td>` +
      `<td class="b" style="color:${SkMap.bandColor(b)}">${b}</td><td class="n sp" title="${tip}">${num(cnt)}${all !== cnt ? `<span class="all">(${num(all)})</span>` : ''}</td>` +
      `<td class="bar stack" title="${tip}"><span>${modes.filter(([m]) => v[m]).map(([m, c]) => `<i class="m-${c}${modeOn(m) ? '' : ' x'}" style="width:${((100 * v[m]) / max).toFixed(1)}%"></i>`).join('')}</span></td>` +
      modes.map(([m]) => `<td class="mcol${modeOn(m) ? '' : ' x'}${v[m] ? '' : ' z'}"${who.has(m) ? '' : ` title="no QTH decodes ${m} on ${b} now"`}>${v[m] ? num(v[m]) : who.has(m) ? '0' : ''}</td>`).join('') +
      `<td class="hm-pad"></td>${heatCells(heat.get(b), heatRows, off, age)}<td class="hm-pad"></td>` +
      `<td class="w mut" title="${esc(whoTip)}">${calls.length ? (calls.length > 3 ? `${calls.length} QTHs` : esc(calls.join(', '))) : 'nobody now'}</td></tr>`;
  }
  // all bands: the modes' spots, the continents' stations
  const cont = Object.fromEntries(CONT.map((c) => [c, new Set()]));
  for (const s of counted) { const c = Cont.of(s.call); if (cont[c]) cont[c].add(s.call); }
  const shown = list.filter((s) => Dxc.bandOn(s.band));
  h += `<tr class="sum"><td></td><td class="b">all</td><td class="n sp">${num(counted.length)}</td><td class="bar"></td>` +
    modes.map(([m]) => `<td class="mcol${modeOn(m) ? '' : ' x'}">${num(shown.filter((s) => s.mode === m).length)}</td>`).join('') +
    `<td class="hm-pad"></td>${CONT.map((c) => `<td class="ct" title="${CONT_NAME[c]}: ${plural(cont[c].size, 'station')} heard, each call once">${contOn(c) ? num(cont[c].size) : ''}</td>`).join('')}<td class="hm-pad"></td><td class="w"></td></tr>`;
  $('#ladder').innerHTML = h;
  $('#ladder-sub').textContent = `spots in ${age} min, by mode · where the stations are · an eye: leave it out, show it alone`;
  ladderHeat.rows = heatRows;
  drawLadderHeat();
}

// ---- the QTHs: a row a station — what it heard, what it decodes, its waterfall -------------
function drawQth() {
  const age = Dxc.age(), only = Dxc.srcOnly(), modes = LADDER_MODES.filter(([m]) => (S.modes || []).includes(m)), own = S.own;
  const list = [...S.stations].sort((a, b) => a.call.localeCompare(b.call));
  const heard = (s) => (own.get(s.call) || []).length;
  const max = Math.max(1, ...list.map(heard));
  $('#qth-sub').textContent = list.length ? 'the stations online · a row, or its diamond on the map: only its spots, with their paths · again: everyone\'s' : 'no station online';
  $('#qth').innerHTML = !list.length ? '' : `<thead><tr><th class="q-eye"></th><th class="l">Station</th><th class="l q-loc">QTH</th><th class="l q-name">Name</th>` +
    `<th class="q-n" title="the stations it heard in the last ${age} min: a call on a band in a mode once, the page's filters kept">Heard</th><th class="l q-bar"></th><th class="l q-on">Decodes now</th><th class="l">Waterfall</th><th class="q-since">Online</th></tr></thead><tbody>` +
    list.map((s) => {
      const on = Dxc.srcOn(s.call), mine = own.get(s.call) || [], by = new Map();
      for (const x of mine) by.set(x.mode, (by.get(x.mode) || 0) + 1);
      const tip = esc(`${s.call} heard in ${age} min: ${modes.filter(([m]) => by.get(m)).map(([m]) => `${m} ${num(by.get(m))}`).join(' · ') || 'nothing that passes the filters'}`);
      const bands = new Map();
      for (const x of s.on || []) { const [b, m] = x.split(':'); if (!bands.has(b)) bands.set(b, []); bands.get(b).push(m); }
      const up = S.info && S.info.now ? S.info.now - s.since : 0, d = Math.floor(up / 86400), hr = Math.floor((up % 86400) / 3600);
      return `<tr data-st="${esc(s.call)}" class="${on ? '' : 'off'}${s.call === only ? ' hi' : ''}">` +
        `<td class="q-eye"><button type="button" data-src="${esc(s.call)}" aria-pressed="${on}" aria-haspopup="menu" title="${esc(`${s.call} ${on ? 'counted' : 'left out'} — click: OFF/ON, ONLY ${s.call}, or ALL the stations`)}">${on ? EYE_ON : EYE_OFF}</button></td>` +
        `<td class="l q-call"><button type="button" title="${esc(`${s.call === only ? 'every station again' : `only ${s.call}'s spots, with their paths on the map`}${s.name ? `\n${s.name}` : ''}\nIonoSpotter ${s.version}, online since ${new Date(s.since * 1000).toISOString().slice(0, 16).replace('T', ' ')} UTC`)}">${esc(s.call)}</button></td>` +
        `<td class="l q-loc">${esc(s.loc || '')}</td><td class="l q-name">${esc(s.name || '')}</td>` +
        `<td class="q-n" title="${tip}">${num(mine.length)}</td><td class="q-bar" title="${tip}"><span>${modes.filter(([m]) => by.get(m)).map(([m, c]) => `<i class="m-${c}" style="width:${((100 * by.get(m)) / max).toFixed(1)}%"></i>`).join('')}</span></td>` +
        `<td class="l q-on">${BANDS_DOWN.filter((b) => bands.has(b)).map((b) => `<span><b style="color:${SkMap.bandColor(b)}">${b}</b> ${esc(bands.get(b).join(' '))}</span>`).join('') || '<span>nothing now</span>'}</td>` +
        `<td class="l q-wf">${s.wf ? `<a href="rx/${encodeURIComponent(s.call)}/" target="_blank" rel="noopener" title="${esc(`${s.call}'s own page through this server: its waterfall, to watch and to hear (a new tab)`)}">${SkTheme.icon('sound')}open ↗</a>` : '<span class="mut">not shared</span>'}</td>` +
        `<td class="q-since">${up > 0 ? (d ? `${d} d ${hr} h` : `${hr} h ${Math.floor((up % 3600) / 60)} min`) : ''}</td></tr>`;
    }).join('') + '</tbody>';
}
// a QTH's row or its diamond: only its spots; again: everyone's
function pickStation(call) {
  if (Dxc.srcOnly() === call) Dxc.setAll('src'); else Dxc.setOnly('src', call);
}
$('#qth').addEventListener('click', (e) => {
  if (eyeClick(e) || e.target.closest('a')) return;
  const tr = e.target.closest('tr[data-st]');
  if (tr) pickStation(tr.dataset.st);
});
$('#ladder').addEventListener('click', (e) => eyeClick(e));
// what is filtered now, over the map: a chip each, and "clear all"
function drawChips() {
  const list = Dxc.chips(S.modes || []);
  $('#sv-chips').innerHTML = list.length ? filterChips(list, 'filtered') : '';
}
$('#sv-chips').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-unchip]');
  if (b) Dxc.unchip(b.dataset.unchip);
  else if (e.target.closest('.lad-clear')) Dxc.clear();
});

// ---- the map and the DX cluster ----------------------------------------------------
function mapDraw() {
  const last = new Map();                  // a call once, at its newest spot
  for (const s of S.shown) {
    const o = last.get(s.call);
    if (!o || s.t > o.t) last.set(s.call, s);
  }
  WorldMap.update({ spots: [...last.values()].map((s) => ({ ...s, hi: s.call === S.marked, watch: Dxc.watched(s.call) })),
    stations: S.stations.map((s) => ({ ...s, ...(({ lat, lon }) => ({ lat, lon }))(placeOf(s) || {}), n: (S.own.get(s.call) || []).length, on: Dxc.srcOn(s.call) })),
    only: Dxc.srcOnly(), locator: S.loc || '' });
}
// the cluster drew itself, by a poll or a filter: the rest of the page after it
function drawAll(shown, marked) {
  S.shown = shown; S.marked = marked;
  S.own = Dxc.perStation();
  drawModes();
  drawQth();
  drawChips();
  renderAge();
  mapDraw();
}
function renderAge() {
  const a = Dxc.age();
  for (const btn of document.querySelectorAll('#map-age button')) btn.classList.toggle('on', Number(btn.dataset.age) === a);
}
$('#map-age').addEventListener('click', (e) => {
  const btn = e.target.closest('button[data-age]');
  if (btn) Dxc.setAge(Number(btn.dataset.age));
});
window.addEventListener('sk-filter', () => renderAge());

function ageSpots() {
  const now = Date.now() / 1000 + S.skew;
  S.list = S.raw.map((s) => ({ ...s, age: now - s.t })).filter((s) => s.age <= MAX_AGE_S);
  if (!S.mounted) {
    WorldMap.mount($('#worldmap'), { bar: $('#wm-bar'), foot: $('#wm-foot'), pick: pickStation });
    Dxc.mount($('#dxc'), drawAll);
    serverMode();
    S.mounted = true;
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
  $('#tab-compare').hidden = b.dataset.tab !== 'compare';
  if (b.dataset.tab === 'status' && S.mounted) { WorldMap.redraw(); drawLadderHeat(); }   // measured while they were hidden
  if (b.dataset.tab === 'compare') cmpStations();
  else history.replaceState(null, '', location.pathname);
});

// ---- the comparison (/api/compare: docs/SERVER.md "The comparison") ----------------
const CMP_COL = [1, 2, 3, 4, 5, 6, 7, 8].map((i) => SkTheme.c(`--s${i}`));
const CMP = { picked: [], hours: 24, known: [] };
const BAND_ORDER = [...BANDS_DOWN].reverse();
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
