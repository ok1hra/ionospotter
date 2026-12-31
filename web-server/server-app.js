// server-app.js — the IonoSpotter Server's page (docs/SERVER.md): every
// station's spots as one stream. From the top: the world (worldmap.js), the
// modes by band and continent (the station's own table, ladder.js), the QTHs,
// the DX cluster (dxc.js in its server mode) — one filter for all of them,
// the cluster's. This file fetches /api/stations and /api/spots, draws the
// header, the bands' and the QTHs' tables and the palette of the stations
// that heard a spot; the pages (Home, Compare, and one station's own in a
// frame, under this page's header and beside its rail); and the comparison.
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
const utcDay = (t) => new Date(t * 1000).toISOString().slice(0, 16).replace('T', ' ');

// the page open: home, compare or station — then whose, which of its pages, and the frame it stands in
const P = { tab: 'home', call: '', page: '', listen: '', frame: null, dressed: false, timer: 0, scroll: 0, msg: null };
const S = { stations: [], offline: [], raw: [], list: [], skew: 0, mounted: false, shown: [], marked: null, own: new Map(), modes: [] };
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
  if (r.status === 401) { visitor.need = true; visitor.call = null; showVisitor(); }     // sign in first
  if (!r.ok) throw new Error(`${u}: ${r.status}`);
  return r.json();
}

// ---- who watches: the data come only after a callsign, as on a station's own page (visits.c; Dan, 2026-12-29) ----
const visitor = { need: false, call: null };
function showVisitor() {
  const box = $('#signin'), was = box.hidden, el = $('#visitor');
  box.hidden = !visitor.need;
  if (visitor.need && was) setTimeout(() => $('#signin-call').focus(), 0);
  if (visitor.need) $('#who').close();
  el.hidden = !visitor.call;
  el.innerHTML = visitor.call ? `you: <b>${esc(visitor.call)}</b><button type="button" id="visitor-out" title="sign out, or in with another call">change</button>` : '';
}
async function visitorCheck() {
  try {
    const v = await getJSON('api/visitor');
    visitor.need = !!v.need;
    visitor.call = v.call || null;
    showVisitor();
  } catch (e) { /* the Panorama is away: the next poll says so */ }
}
async function visitorPost(fields) {
  try {
    const r = await fetch('api/visitor', { method: 'POST', body: new URLSearchParams(fields), cache: 'no-store' });
    return { ok: r.ok, ...await r.json() };
  } catch (e) { return { ok: false, error: 'the Panorama does not answer' }; }
}
$('#signin-form').addEventListener('submit', async (e) => {
  e.preventDefault();
  const r = await visitorPost({ call: $('#signin-call').value }), err = $('#signin-err');
  err.hidden = r.ok;
  err.textContent = r.ok ? '' : /callsign/.test(r.error || '') ? `That is not a callsign — ${r.error}.` : r.error || 'not signed in';
  if (!r.ok) { $('#signin-call').select(); return; }
  visitor.need = false;
  visitor.call = r.call || null;
  showVisitor();
  dropFrame();                       // a station's page that lost its data with the sign-in: opened again
  refresh();
  if (P.tab === 'compare') cmpStations();
});
$('#visitor').addEventListener('click', async (e) => {
  if (e.target.id !== 'visitor-out') return;
  const r = await visitorPost({ logout: '1' });
  if (!r.ok) return;
  visitor.call = null;
  visitor.need = !!r.need;
  $('#signin-call').value = '';
  if (visitor.need) dropFrame();     // its sound and its seat end
  showVisitor();
});

// ---- the header -------------------------------------------------------------------
function renderStations(d) {
  const key = (l) => l.map((s) => `${s.call}${s.wf ? '+' : ''}${s.loc || ''} ${s.on || ''}`).join(' ');
  const was = key(S.stations);
  S.stations = d.stations || [];
  S.offline = d.offline || [];      // here before, not now: the QTHs' table alone
  S.info = d;                       // the header's telnet and OPs (drawHead)
  $('#srv-name').textContent = d.name || 'IonoSpotter Panorama';
  $('#about-ver').textContent = d.version ? `v${d.version}` : '';
  newVersion(d.version);
  drawNote(d.note);
  drawHead();
  drawTelnet();
  if (S.mounted && key(S.stations) !== was) serverMode();
  if (key(S.stations) !== was && CMP.known.length) drawPicker();     // online or not
  drawStation();                    // its page may have come, or gone
}

// A new version of the server: the page reloads itself, Ctrl-F5's way
// (hardreload.js; Dan, 2026-12-11) — not while a text field has the focus,
// a dialog, the reporters' palette or a station's page (it may be playing) is open: the next poll (10 s) tries again.
let seenVersion = '';
function newVersion(v) {
  if (!v) return;
  if (!seenVersion) { seenVersion = v; return; }
  if (v === seenVersion) return;
  const a = document.activeElement;
  if (document.querySelector('dialog[open]') || !$('#rep-pal').hidden || P.frame ||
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
                S.stations.map((s) => [s.call, placeOf(s)]).filter(([, at]) => at), S.stations.map((s) => [s.call, s.on || []]));
}

function drawHead() {
  const n = S.stations.length, d = S.info || {};   // sk-filter may draw it before the first answer
  const at = document.activeElement?.dataset?.who;  // drawn anew under the keyboard's focus
  const who = (key, tip, html) => `<button type="button" class="hdr-who" data-who="${key}" aria-haspopup="dialog" title="${esc(`${tip}\nclick: who is connected now`)}">${html}</button>`;
  // the station's header's telnet and OPs, the same words and the same | between the
  // items (app.js renderStatus, HDR_SEP — Dan, 2026-12-22)
  $('#srv-strip').innerHTML = [
    // a narrow window has no room for it beside the name: here, first, where the line scrolls
    d.telnet_at ? `<a class="feed-address hdr-at" href="telnet://${esc(d.telnet_at)}">telnet ${esc(d.telnet_at)}</a>` : '',
    `<span><b>${n}</b> station${n === 1 ? '' : 's'} online</span>`,
    `<span><b>${S.raw.length}</b> spotted stations in 30 min</span>`,
    d.telnet != null ? who('telnet', `${d.telnet} client${d.telnet === 1 ? '' : 's'} on the Panorama's telnet port${d.telnet_at ? `, ${d.telnet_at}: every QTH's spots as one stream` : ''}`, `telnet <b>${d.telnet}</b>`) : '',
    d.ops != null ? who('ops', `OPs: ${d.ops} window${d.ops === 1 ? '' : 's'} of this page open now — the operators and visitors online, this one too`, `OPs <b>${d.ops}</b>`) : '',
    // the version after OPs (Dan, 2026-12-11 — the station's header the same, app.js renderStatus)
    d.version ? `<span class="hdr-ver" title="${esc(`IonoSpotter Panorama ${d.version}`)}">v${esc(d.version.replace(/-.*/, ''))}</span>` : '',
  ].filter(Boolean).join(' <span class="hdr-sep" aria-hidden="true"></span> ');
  if (at) $(`#srv-strip [data-who="${at}"]`)?.focus({ preventScroll: true });
}

// ---- who is connected now (Dan, 2026-12-30): the calls on the page and on the telnet port, the last to come
// first; asked for only while it is open (/api/online). Never an address, nor who was here before: the manager's
const WHO = { by: 'ops' };
async function drawWho() {
  let d = null, err = '';
  try { d = await getJSON('api/online'); } catch (e) { err = e.message; }
  if (visitor.need) return;                            // the sign-in instead
  const day = d ? utcDay(d.now).slice(0, 10) : '';
  const since = (t) => { const x = utcDay(t); return x.slice(0, 10) === day ? x.slice(11) : x.slice(5); };
  const part = (name, g, none, rest) => `<h3>${name} <span class="mut">${g.n}</span></h3>` +
    (g.calls.length ? `<ul class="who-l">${g.calls.map(([call, t]) =>
      `<li${call === visitor.call ? ' class="me"' : ''} title="${esc(`${call}: here since ${utcDay(t)} UTC`)}"><b>${esc(call)}</b><span>${since(t)}${call === visitor.call ? ' · you' : ''}</span></li>`).join('')}</ul>` : `<p class="mut">${none}</p>`) +
    (g.n > g.calls.length ? `<p class="mut">… and ${g.n - g.calls.length} more.</p>` : '') + (rest || '');
  $('#who-b').innerHTML = !d ? `<p class="bad">It could not be read (${esc(err)}).</p>`
    : (d.login ? part('On this page', d.page, 'Nobody signed in.') : '<h3>On this page</h3><p class="mut">Nobody signs in to this Panorama, so it knows no callsigns.</p>') +
      (d.telnet ? part('On the telnet port', d.telnet, 'Nobody with a callsign.', d.telnet.nameless ? `<p class="mut">${d.telnet.nameless} more gave no callsign.</p>` : '') : '') +
      '<p class="mut small">The callsigns as they were typed, each with the time it came (UTC). One that closes the page leaves the list in a minute or two.</p>';
}
$('#srv-strip').addEventListener('click', async (e) => {
  const b = e.target.closest('[data-who]');
  if (!b) return;
  WHO.by = b.dataset.who;
  await drawWho();
  if (!visitor.need && !$('#who').open) $('#who').showModal();
});
$('#who').addEventListener('close', () => {            // the button that opened it was drawn anew since
  if (!visitor.need) $(`#srv-strip [data-who="${WHO.by}"]`)?.focus({ preventScroll: true });
});

// The telnet port's address under the DX cluster's heading: every QTH's every spot as one stream (telnet.c)
function drawTelnet() {
  const at = (S.info || {}).telnet_at || '', el = $('#sv-telnet');
  el.hidden = !at;
  if (at && S.telnetAt !== at) {
    const i = at.lastIndexOf(':');
    el.innerHTML = `Telnet, for a logger or another cluster: <code>${esc(at.slice(0, i))}</code> port <code>${esc(at.slice(i + 1))}</code> — every spot of every QTH in one stream, each under the QTH's own call. Log in with your call.`;
  }
  S.telnetAt = at;
  // … and in the header, where a station's page has its own feed's (app.js renderFeedAddress)
  const top = $('#feed-address');
  top.hidden = !at;
  if (!at || top.dataset.a === at) return;
  top.dataset.a = at;
  top.href = `telnet://${at}`;
  top.title = 'every QTH\'s every spot as one stream: connect a logger or a cluster client with telnet, log in with your call';
  top.innerHTML = `<span class="mut">telnet</span> ${esc(at)}`;
  $('#about-telnet').innerHTML = `<code>${esc(at)}</code> — every spot of every QTH in one stream; log in with your call`;
}

// ---- the modes by band and continent ---------------------------------------------------
// The station's table (app.js renderStatus) over every station's spots: a row a band, the stacked bar of its modes,
// each mode's number, the continents' heat map — the eyes of all three, and who decodes the band now in place of
// the decoders of one machine. The numbers pass every filter of the page; a mode or a band left out stays, grey.
// The bands and the modes are those the QTHs counted supply: one of them alone, its own (Dan, 2026-12-27).
const BANDS_DOWN = ['6m', '10m', '12m', '15m', '17m', '20m', '30m', '40m', '60m', '80m', '160m', '630m', '2200m'];   // the highest on top
const num = (n) => String(n).replace(/\B(?=(\d{3})+(?!\d))/g, ' ');
const plural = (n, w) => `${num(n)} ${w}${n === 1 ? '' : 's'}`;
function drawModes() {
  const age = Dxc.age(), list = Dxc.srvShown(new Set(['mode', 'band']));
  const on = new Map();                             // band → mode → the stations that decode it now
  for (const s of S.stations.filter((x) => Dxc.srcOn(x.call))) {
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

// ---- the QTHs beside the map: the page's filter by station (Dan, 2026-12-27) -------------
// A tick counts a QTH or leaves it out, its name shows it alone (again: everyone), "all" brings all back; the number
// is what it heard with the page's other filters. One that has just gone stays while its spots are here.
function drawSide() {
  const age = Dxc.age(), only = Dxc.srcOnly(), here = new Set(S.stations.map((s) => s.call));
  const list = [...S.stations, ...[...S.own.keys()].filter((k) => !here.has(k)).map((call) => ({ call, gone: true }))]
    .sort((a, b) => a.call.localeCompare(b.call));
  const all = list.every((s) => Dxc.srcOn(s.call)), btn = $('#side-all'), ul = $('#side');
  btn.disabled = all;
  btn.title = all ? 'every QTH is counted' : 'count every QTH again';
  const h = list.map((s) => {
    const on = Dxc.srcOn(s.call), n = (S.own.get(s.call) || []).length, c = esc(s.call);
    const tip = `${s.call === only ? 'every QTH again' : `only ${s.call}: its spots alone, with their paths on the map`}\n${s.gone ? 'offline now' : [s.name, s.loc].filter(Boolean).join(' · ')}\n${plural(n, 'station')} heard in ${age} min`;
    return `<li data-st="${c}" class="${on ? '' : 'off'}${s.call === only ? ' hi' : ''}">` +
      `<input type="checkbox" data-sq="${c}"${on ? ' checked' : ''} aria-label="${c}" title="${esc(`${s.call} ${on ? 'counted' : 'left out'}, everywhere on the page`)}">` +
      `<button type="button" title="${esc(tip.replace(/\n+/g, '\n'))}"><b>${c}</b><i>${num(n)}</i></button></li>`;
  }).join('') || '<li class="none">no station online</li>';
  if (h === S.sideWas) return;
  S.sideWas = h;
  const f = document.activeElement, at = f && f.closest && ul.contains(f) ? [f.closest('li').dataset.st, f.tagName] : null;
  ul.innerHTML = h;
  if (only !== S.sideOnly) {                         // one shown alone (from the map, too): in sight in the list
    S.sideOnly = only;
    const li = ul.querySelector('li.hi'), a = li && li.getBoundingClientRect(), b = ul.getBoundingClientRect();
    if (a && (a.left < b.left || a.right > b.right)) ul.scrollLeft += a.left - b.left;
    if (a && (a.top < b.top || a.bottom > b.bottom)) ul.scrollTop += a.top - b.top;
  }
  if (at) [...ul.querySelectorAll('li')].find((li) => li.dataset.st === at[0])?.querySelector(at[1])?.focus({ preventScroll: true });
}
$('#side').addEventListener('change', (e) => { if (e.target.dataset.sq) Dxc.setSrc(e.target.dataset.sq, e.target.checked); });
$('#side').addEventListener('click', (e) => {
  const b = e.target.closest('button');
  if (b) pickStation(b.closest('li').dataset.st);
});
$('#side-all').addEventListener('click', () => Dxc.setAll('src'));

// ---- the QTHs: a row a station — its version, what it heard, what it decodes, its pages ------
// An overview, no filter (Dan, 2026-12-27): the page is filtered beside the map (drawSide), here every station
// online stays as it is, its number with the page's other filters kept, as there. A mode left out stays grey in the
// bar and in brackets in the number, as in the bands' table (Dan, 2026-12-27). A station that went offline stays under
// them, the last one gone first, with when it was last connected (Dan, 2026-12-28).
function drawQth() {
  const age = Dxc.age(), own = Dxc.perStation(new Set(['mode']));      // the modes left out too
  const list = [...[...S.stations].sort((a, b) => a.call.localeCompare(b.call)), ...S.offline.map((s) => ({ ...s, off: true }))];
  const heard = (s) => (own.get(s.call) || []).length;
  const max = Math.max(1, ...list.map(heard));
  $('#qth-sub').textContent = `${S.stations.length || 'no station'} online${S.offline.length ? ` · ${S.offline.length} offline` : ''}`;
  $('#qth').innerHTML = !list.length ? '' : `<thead><tr><th class="l">Station</th><th class="l q-loc">QTH</th><th class="l q-name">Name</th><th class="l q-ver" title="the version of IonoSpotter the station runs">Version</th>` +
    `<th class="q-n" title="the stations it heard in the last ${age} min: a call on a band in a mode once, the page's filters by band, mode and continent kept — in brackets with the modes left out, grey in the bar">Heard</th><th class="l q-bar"></th><th class="l q-on" title="how many bands, in how many modes — a click: every band with its range and its decoders">Decodes now</th><th class="l q-wf" title="the station's own pages, through this Panorama">Its pages</th><th class="q-since">Online</th></tr></thead><tbody>` +
    list.map((s) => {
      const mine = own.get(s.call) || [], by = new Map();
      for (const x of mine) by.set(x.mode, (by.get(x.mode) || 0) + 1);
      const modes = LADDER_MODES.filter(([m]) => by.get(m)), cnt = mine.filter((x) => modeOn(x.mode)).length;
      const tip = esc(`${s.call} heard in ${age} min: ${modes.map(([m]) => `${m} ${num(by.get(m))}${modeOn(m) ? '' : ' (left out)'}`).join(' · ') || 'nothing that passes the filters'}`);
      const bands = new Set((s.on || []).map((x) => x.split(':')[0])), kinds = new Set((s.on || []).map((x) => x.split(':')[1]));
      const up = S.info && S.info.now ? S.info.now - s.since : 0, d = Math.floor(up / 86400), hr = Math.floor((up % 86400) / 3600);
      const when = s.off ? `offline, last connected ${utcDay(s.last)} UTC` : `online since ${utcDay(s.since)} UTC`;
      return `<tr data-st="${esc(s.call)}"${s.off ? ' class="off"' : ''}>` +
        `<td class="l q-call" title="${esc(`${s.name ? `${s.name}\n` : ''}${when}`)}">${esc(s.call)}</td>` +
        `<td class="l q-loc">${esc(s.loc || '')}</td><td class="l q-name">${esc(s.name || '')}</td>` +
        `<td class="l q-ver" title="${esc(`${s.call} ${s.off ? 'ran' : 'runs'} IonoSpotter ${s.version || '?'}`)}">${s.version ? `v${esc(s.version)}` : '–'}</td>` +
        `<td class="q-n" title="${tip}">${s.off && !mine.length ? '–' : num(cnt)}${mine.length !== cnt ? `<span class="all">(${num(mine.length)})</span>` : ''}</td><td class="q-bar" title="${tip}">${s.off && !mine.length ? '' : `<span>${modes.map(([m, c]) => `<i class="m-${c}${modeOn(m) ? '' : ' x'}" style="width:${((100 * by.get(m)) / max).toFixed(1)}%"></i>`).join('')}</span>`}</td>` +
        (s.off ? `<td class="l q-on" colspan="2"><b>offline</b> last connected ${utcDay(s.last)} UTC</td><td class="q-since"></td></tr>` :
        `<td class="l q-on"><button type="button" class="small" data-info="${esc(s.call)}" aria-haspopup="dialog" title="${esc(`${s.call}: its bands, their ranges and their decoders`)}">${bands.size ? `${plural(bands.size, 'band')} · ${plural(kinds.size, 'mode')}` : 'nothing now'}</button></td>` +
        `<td class="l q-wf">${s.wf ? stPages(s).map(([k, n]) => `<a href="${stHash(s.call, k)}" title="${esc(`${s.call}'s ${n}`)}" aria-label="${esc(`${s.call}'s ${n}`)}">${SkTheme.icon(k)}</a>`).join('') : '<span class="mut">not shared</span>'}</td>` +
        `<td class="q-since">${up > 0 ? (d ? `${d} d ${hr} h` : `${hr} h ${Math.floor((up % 3600) / 60)} min`) : ''}</td></tr>`);
    }).join('') + '</tbody>';
}
// a QTH's name beside the map or its diamond: only its spots; again: everyone's
function pickStation(call) {
  if (Dxc.srcOnly() === call) Dxc.setAll('src'); else Dxc.setOnly('src', call);
}
$('#qth').addEventListener('click', (e) => {
  const info = e.target.closest('button[data-info]');
  if (info) stationInfo(info.dataset.info);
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
  if (MAP.az) {
    if (!MAP.mounted) { SkMap.mount($('#azmap')); MAP.mounted = true; }
    SkMap.update([...last.values()].map((s) => ({ ...s, hi: s.call === S.marked, watch: Dxc.watched(s.call) })), { locator: MAP.loc, over: WorldMap.azimuthal });
  }
}

// ---- the map's two tabs: the world, or the azimuthal map around the viewer's own place (Dan, 2026-12-29) ----------
// The azimuthal one (map.js, a station's own) needs its centre: a locator of 4 characters or more, asked for at the
// first look, changed by the button over the map. Both are this browser's (localStorage skpmap) and are sent nowhere.
// A square map leaves half of a wide window empty: the page then takes a station's layout, the map at the left in
// sight, the bands, the QTHs and the cluster beside it (server.css .az).
const LOC = /^[A-R]{2}\d{2}([A-X]{2})?$/;
const MAP = (() => {
  let m = {};
  try { m = JSON.parse(localStorage.getItem('skpmap') || '{}') || {}; } catch (e) { /* the world */ }
  const loc = LOC.test(m.loc) ? m.loc : '';
  return { loc, az: !!m.az && !!loc, mounted: false };
})();
const narrow = window.matchMedia('(max-width: 1055px)');
function setMap(az, loc = MAP.loc) {
  MAP.az = az && !!loc;
  MAP.loc = loc;
  try { localStorage.setItem('skpmap', JSON.stringify({ az: MAP.az, loc: MAP.loc })); } catch (e) { /* private window */ }
  azAsk(false);
  mapLayout();
  if (S.mounted) mapDraw();
}
function azAsk(on) {
  $('#az-ask').hidden = !on;
  $('#az-err').textContent = '';
  if (on) { $('#az-in').value = MAP.loc; $('#az-in').focus(); $('#az-in').select(); }
  drawMapTabs(on);
}
function drawMapTabs(asking) {
  for (const b of document.querySelectorAll('.wm-tabs [role=tab]')) {
    const on = (b.dataset.map === 'az') === (MAP.az || !!asking);
    b.classList.toggle('on', on);
    b.setAttribute('aria-selected', String(on));
    b.tabIndex = on ? 0 : -1;
  }
}
function mapLayout() {
  const home = $('#tab-home'), hdr = $('header').offsetHeight || 48;
  document.documentElement.style.setProperty('--hdr-h', `${hdr}px`);          // where the rail and what sticks begin
  home.classList.toggle('az', MAP.az);
  home.classList.toggle('slim', MAP.az || narrow.matches);                     // the tables without a column a mode, the QTHs in a row over the map
  $('#worldmap').hidden = $('#wm-foot').hidden = $('#wm-bar').hidden = MAP.az;
  $('#azmap').hidden = $('#az-loc').hidden = !MAP.az;
  $('#az-loc').innerHTML = `centre <b>${esc(MAP.loc)}</b>`;
  drawMapTabs();
  if (!MAP.az || narrow.matches || !home.clientWidth) return;
  // the map's column: as wide as the map can be high, no more than half of the page (a low window: its bars in one row each)
  const box = $('.sv-map'), cv = $('#azmap canvas');
  const rest = cv && cv.offsetHeight ? box.offsetHeight - cv.offsetHeight : 200;
  const w = Math.round(Math.min(Math.max(640, Math.min(innerHeight - hdr - rest + 72, 960)), 0.48 * home.clientWidth));
  if (home.style.getPropertyValue('--az-w') !== `${w}px`) { home.style.setProperty('--az-w', `${w}px`); if (MAP.mounted) SkMap.redraw(); drawLadderHeat(); }
  box.classList.toggle('tall', box.offsetHeight > innerHeight - hdr);          // taller than the window: it scrolls with the page
}
$('.wm-tabs').addEventListener('click', (e) => {
  const b = e.target.closest('[role=tab]');
  if (!b) return;
  if (b.dataset.map === 'world') setMap(false); else if (MAP.loc) setMap(true); else azAsk(true);
});
$('.wm-tabs').addEventListener('keydown', (e) => {
  if (!/^Arrow(Up|Down|Left|Right)$/.test(e.key) || !e.target.closest('[role=tab]')) return;
  e.preventDefault();
  const b = [...document.querySelectorAll('.wm-tabs [role=tab]')].find((x) => x !== document.activeElement);
  b.focus(); b.click();
});
$('#az-loc').addEventListener('click', () => azAsk(true));
$('#az-no').addEventListener('click', () => { azAsk(false); $(MAP.az ? '#wm-t-az' : '#wm-t-world').focus(); });
$('#az-ask').addEventListener('keydown', (e) => { if (e.key === 'Escape') $('#az-no').click(); });
$('#az-ask').addEventListener('submit', (e) => {
  e.preventDefault();
  const typed = $('#az-in').value.trim().toUpperCase(), loc = typed.length >= 6 ? typed.slice(0, 6) : typed;
  if (!LOC.test(loc)) { $('#az-err').textContent = 'A locator is two letters A–R and two digits, then two letters if you like: JN79 or JN79IO.'; $('#az-in').focus(); return; }
  setMap(true, loc);
  $('#wm-t-az').focus();
});
window.addEventListener('resize', () => mapLayout());
new ResizeObserver(() => mapLayout()).observe($('header'));
mapLayout();
// the cluster drew itself, by a poll or a filter: the rest of the page after it
function drawAll(shown, marked) {
  S.shown = shown; S.marked = marked;
  S.own = Dxc.perStation();
  drawModes();
  drawSide();
  drawQth();
  drawChips();
  drawNav();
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
    $('#dxc .dxc-bar').after($('#sv-telnet'));
    serverMode();
    S.mounted = true;
  }
  const bands = [...new Set(S.list.map((s) => s.band))];
  Dxc.update(S.list, bands, []);
}

// ---- "Heard by": the stations that heard it ----------------------------------------------
window.addEventListener('sk-reporters', (e) => {
  const { spot, anchor } = e.detail, pal = $('#rep-pal');
  const reps = [...(spot.reporters || [])].sort((a, b) => (b.snr ?? -99) - (a.snr ?? -99));
  pal.innerHTML = `<div class="rp-h"><b>${esc(spot.call)}</b> ${esc(spot.band)} ${esc(spot.mode)} — heard by ${reps.length}` +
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
  if (e.target.closest('.rp-x, a') || (!pal.contains(e.target) && !e.target.closest('.dxc-more, .dxc-play-srv'))) pal.hidden = true;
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
      `<td><a href="${stHash(r.src, 'waterfall')}?listen=${hz(r)}&amp;mode=${encodeURIComponent(spot.mode)}" ` +
      `title="${esc(`${r.src}'s waterfall, tuned to ${spot.call} — Home at the left brings you back here`)}">its waterfall</a></td></tr>`).join('')}</tbody></table>` +
    '<small class="mut">the loudest first · the station\'s own page through this Panorama; its address is never shown</small>';
  pal.hidden = false;
  const r = anchor.getBoundingClientRect();
  pal.style.left = `${Math.max(8, Math.min(window.innerWidth - pal.offsetWidth - 8, r.left))}px`;
  pal.style.top = `${Math.min(window.innerHeight - pal.offsetHeight - 8, r.bottom + 6) + window.scrollY}px`;
});

// ---- the polls ---------------------------------------------------------------------
async function refresh() {
  const back = visitor.need;
  try {
    const [st, sp] = await Promise.all([getJSON('api/stations'), getJSON(`api/spots?minutes=${MAX_AGE_S / 60}`)]);
    S.skew = sp.now - Date.now() / 1000;
    S.raw = sp.spots || [];
    S.loc = sp.locator || '';
    renderStations(st);
    ageSpots();
    if ($('#who').open) drawWho();
    if (back) visitorCheck();        // signed in in another window
    else hello();
  } catch (err) {
    if (visitor.need) { $('#srv-strip').textContent = 'sign in'; return; }
    $('#srv-strip').innerHTML = `<span class="bad">the Panorama does not answer (${esc(err.message)})</span>`;
  }
}
// ---- the pages: Home, Compare, and one station's own (Dan, 2026-12-27) -------------------
// The address says which: none = Home, #compare?…, #st/CALL/status|stats|waterfall|time — so Back, a reload and a link work.
// A station's page is its own, through this server (rx/CALL/, relay.c), in a frame: this page's header and rail stay,
// embed.css takes the station's away. The frame lives while its page is open: leaving it ends its sound and its seat.
const ST_PAGES = { status: 'Status', stats: 'Statistics', waterfall: 'Waterfall', time: 'Time signals' };
// … Time signals only where a band of the station decodes them (its hello says so): most have none
const stPages = (s) => Object.entries(ST_PAGES).filter(([k]) => k !== 'time' || s.time);
const stHash = (call, page) => `#st/${encodeURIComponent(call)}/${page}`;
function route() {
  const m = /^#st\/([A-Za-z0-9%/-]{3,24})\/(status|stats|waterfall|time)(?:\?listen=(\d{5,9})(?:&mode=([A-Za-z0-9]{2,4}))?)?$/.exec(location.hash);
  if (m) {
    try { return { tab: 'station', call: decodeURIComponent(m[1]).toUpperCase(), page: m[2], listen: m[3] ? `#listen=${m[3]}&mode=${m[4] || 'CW'}` : '' }; }
    catch (e) { /* no address of ours */ }
  }
  return { tab: location.hash.startsWith('#compare') ? 'compare' : 'home' };
}
function go(hash) {
  if (hash === location.hash) return;
  history.pushState(null, '', hash || location.pathname);
  applyRoute();
}
function applyRoute() {
  const r = route(), was = P.tab;
  if (was === 'home' && r.tab !== 'home') P.scroll = window.scrollY;
  P.tab = r.tab;
  document.body.classList.toggle('in-st', r.tab === 'station');
  for (const t of ['home', 'compare', 'station']) $(`#tab-${t}`).hidden = t !== r.tab;
  $('#rep-pal').hidden = true;
  if (r.tab === 'station') {
    if (r.call !== P.call || r.listen) dropFrame();
    Object.assign(P, { call: r.call, page: r.page, listen: r.listen });
  } else {
    dropFrame();
    P.call = '';
  }
  if (r.tab === 'home' && was !== 'home') {
    if (S.mounted) { mapLayout(); WorldMap.redraw(); if (MAP.az) SkMap.redraw(); drawLadderHeat(); }          // measured while they were hidden
    requestAnimationFrame(() => window.scrollTo(0, P.scroll));        // … the map has its height again by then (its own frame, asked for first)
  }
  if (r.tab === 'compare' && was !== 'compare') { window.scrollTo(0, 0); cmpStations(); }
  drawStation();
  drawNav();
}
window.addEventListener('hashchange', () => applyRoute());
$('#nav').addEventListener('click', (e) => {
  const b = e.target.closest('button');
  if (!b) return;
  if (b.dataset.st) go(stHash($('#nav-st-call').textContent, b.dataset.st));
  else if (b.dataset.tab) go(b.dataset.tab === 'compare' ? CMP.link || '#compare' : '');
});
// the station whose pages the rail offers: the one open, else the one the filter shows alone
function drawNav() {
  const call = P.tab === 'station' ? P.call : S.mounted ? Dxc.srcOnly() : '';
  for (const b of document.querySelectorAll('#nav button[data-tab]')) b.classList.toggle('on', b.dataset.tab === P.tab);
  $('#nav-st').hidden = !call;
  // the tour: of this page's own parts, on a station's page that page's (in the frame, once it is there)
  Tour.sync();
  if (P.tab === 'station') $('#tour-open').hidden = !stTour();
  document.title = [P.tab === 'station' ? `${P.call} ${ST_PAGES[P.page]}` : P.tab === 'compare' ? 'Compare' : '', (S.info || {}).name || 'IonoSpotter Panorama'].filter(Boolean).join(' · ');
  if (!call) return;
  $('#nav-st-call').textContent = call;
  for (const b of document.querySelectorAll('#nav button[data-st]')) {
    const no = S.info && whyNot(call, b.dataset.st), here = P.tab === 'station' && b.dataset.st === P.page;
    if (b.dataset.st === 'time') b.hidden = !here && !(S.stations.find((x) => x.call === call) || {}).time;
    b.classList.toggle('on', here);
    b.classList.toggle('dim', !!no);
    b.title = no ? no[0] : `${call}'s own ${ST_PAGES[b.dataset.st]}, through this Panorama`;
  }
}
// why a station's page cannot be shown: [what, what to do] — or null
function whyNot(call, page) {
  const s = S.stations.find((x) => x.call === call);
  if (!s) return [`${call} is offline`, 'It is not connected to this Panorama now. Its page opens here by itself once it is back.'];
  if (!s.wf) return [`${call} does not share its pages`, `Its spots are on Home. Its Status, Statistics and Waterfall open here once its operator ticks “share this waterfall” in Settings → Spots out.`];
  if (page === 'stats' && !s.stats) return [`${call}'s Statistics do not come through yet`, `It runs IonoSpotter ${s.version}, which keeps them to itself; a newer version passes them. Its Status and Waterfall are here.`];
  if (page === 'time' && !s.time) return [`${call} shows no time signals here`, 'No band of it decodes the long-wave time signals now, or its IonoSpotter does not pass them to the Panorama yet; a newer version does.'];
  return null;
}
const stTour = () => { const b = P.frame && P.dressed && P.frame.contentDocument ? P.frame.contentDocument.querySelector('#tour-open') : null; return b && !b.hidden ? b : null; };
$('#tour-open').addEventListener('click', () => { if (P.tab === 'station') stTour()?.click(); });
// a phone: the pages along the bottom, Tour, About and Web under More (as app.js navMore)
function navMore(open) {
  $('#nav').classList.toggle('more', open);
  $('#nav-more').setAttribute('aria-expanded', String(open));
}
$('#nav-more').addEventListener('click', () => navMore(!$('#nav').classList.contains('more')));
document.addEventListener('click', (e) => { if (!e.target.closest('#nav-more')) navMore(false); });
document.addEventListener('keydown', (e) => { if (e.key === 'Escape') navMore(false); });

// ---- the cards: what this page is (the first look at it), the receivers supported (the logo), About ----------------
const HELLO = 'skphello';
let helloDone = (() => { try { return localStorage.getItem(HELLO) === '1'; } catch (e) { return false; } })();
function hello() {                                  // once a browser, on Home, over a page that has its spots
  if (helloDone || P.tab !== 'home' || document.querySelector('dialog[open]')) return;
  helloDone = true;
  const n = S.stations.length;
  $('#hello-n').textContent = `Now: ${n || 'no'} station${n === 1 ? '' : 's'} online, ${num(S.raw.length)} calls heard in the last 30 minutes.`;
  $('#hello').showModal();
}
$('#hello').addEventListener('close', () => { try { localStorage.setItem(HELLO, '1'); } catch (e) { /* private window: again next time */ } });
$('#hello-tour').addEventListener('click', () => { $('#hello').close(); Tour.start('home'); });
for (const [b, d] of [['#brand', '#brand-card'], ['#srv-name', '#brand-card'], ['#about-open', '#about']]) $(b).addEventListener('click', () => $(d).showModal());
for (const d of ['#hello', '#brand-card', '#about', '#who']) $(d).addEventListener('click', (e) => { if (e.target === e.currentTarget || e.target.closest('[data-close]')) $(d).close(); });

function dropFrame() {
  if (!P.frame) return;
  clearInterval(P.timer);
  P.frame.remove();
  P.frame = null;
}
function stMsg(what, more, busy) {
  const h = what ? `<h2>${esc(what)}</h2>${more ? `<p>${esc(more)}</p>` : ''}${busy ? '' : `<button type="button" class="primary" data-home>${SkTheme.icon('home')} Home</button>`}` : '';
  if (h !== P.msg) $('#st-msg').innerHTML = h;
  P.msg = h;
  $('#st-msg').hidden = !h;
}
$('#st-msg').addEventListener('click', (e) => { if (e.target.closest('[data-home]')) go(''); });
// the station's page as the address asks, or why not; after every poll again
function drawStation() {
  if (P.tab !== 'station') return;
  drawNav();
  if (!S.info) { stMsg(`${P.call}…`, '', true); return; }
  const no = whyNot(P.call, P.page);
  if (no) {
    if ((P.page === 'stats' || P.page === 'time') && P.frame) P.frame.classList.remove('on'); else dropFrame();
    stMsg(...no);
    return;
  }
  try { sessionStorage.setItem('ionospotter-tab', P.page); } catch (e) { /* private window */ }   // what its page opens with
  if (!P.frame) {
    const f = document.createElement('iframe');
    f.className = 'st-frame';
    f.title = `${P.call}'s own page`;
    f.src = `rx/${encodeURIComponent(P.call)}/${P.listen || ''}`;
    if (P.listen) history.replaceState(null, '', stHash(P.call, P.page));   // tuned once
    P.listen = '';
    P.frame = f;
    P.dressed = false;
    stMsg(`Opening ${P.call}'s ${ST_PAGES[P.page]}…`, '', true);
    $('#tab-station').append(f);
    P.timer = setInterval(() => dress(f), 60);
    return;
  }
  if (!P.dressed) return;
  stMsg('');
  P.frame.classList.add('on');
  const b = P.frame.contentDocument?.querySelector(`nav button[data-tab="${P.page}"]`);
  if (b && !b.classList.contains('on')) b.click();
}
// the frame's document is there: embed.css into it, then shown; its page reloading itself (a new version): again
function dress(f) {
  const d = f.contentDocument, w = f.contentWindow;
  if (P.frame !== f || !d || !d.body || d.URL === 'about:blank' || d.readyState === 'loading' || d.getElementById('sk-embed')) return;
  const nav = d.querySelector('#nav');
  if (!nav) {                                        // no page of a station: the relay's word why (busy, just gone)
    dropFrame();
    stMsg(`${P.call}'s page does not open`, d.body.textContent.trim().slice(0, 200) || 'The station did not answer.');
    return;
  }
  const l = d.createElement('link');
  l.id = 'sk-embed';
  l.rel = 'stylesheet';
  l.href = new URL('embed.css', document.baseURI).href;
  l.onload = l.onerror = () => {
    if (P.frame !== f) return;
    P.dressed = true;
    w.dispatchEvent(new w.Event('resize'));          // its map and its waterfall were measured with their own header
    drawStation();
  };
  d.head.append(l);
  w.addEventListener('pagehide', () => { P.dressed = false; f.classList.remove('on'); });
  // the page changed its own tab (a spot's speaker opens the waterfall): the rail and the address follow
  new MutationObserver(() => {
    const t = nav.querySelector('button.on[data-tab]')?.dataset.tab;
    if (P.frame !== f || !P.dressed || !ST_PAGES[t] || t === P.page) return;
    P.page = t;
    history.replaceState(null, '', stHash(P.call, t));
    drawNav();
  }).observe(nav, { subtree: true, attributes: true, attributeFilter: ['class'] });
}

// ---- one station: its bands, their ranges and their decoders (/api/station; Dan, 2026-12-27) --------
const DECODER = { 'cw-v4.1': 'DeepCW v4.1', 'cw-v4': 'DeepCW v4', deepcw: 'DeepCW v1', 'cw-v3.1': 'v3.1', 'cw-v2': 'v2', 'cw-v1': 'v1', 'rtty-deep': 'DeepRTTY', rtty: 'classic' };
// the extractor that decides CW's and RTTY's spots, by its version's name (callev.c PRESET_TAG)
const EXTRACTOR = { gated: 'Gated rule (WX7V/WF8Z)' };
const EXT_TIP = [[/^v2/, 'balanced and v2\'s rules: Rudy N2WQ\'s proposals, measured by Vojta OK1IAK\'s method, by Dan OK1HRA'],
  [/^gated/, 'SparkGap\'s spot rule by Chris White WX7V, with additions by Fred Krause WF8Z'], [/^learned/, 'v2.1\'s rules inside, a trained model decides; "o": with the station\'s own spots as its dictionary'],
  [/^strict/, 'a call read once waits longer: fewer wrong spots, later'], [/^balanced/, 'the evidence extractor with its middle settings'], [/^fast/, 'a call read once waits less: sooner, a few more wrong calls']];
async function stationInfo(call) {
  const s = S.stations.find((x) => x.call === call), dlg = $('#st-dlg');
  if (!s) return;
  let d = null, err = '';
  try { d = await getJSON(`api/station?call=${encodeURIComponent(call)}`); } catch (e) { err = e.message; }
  const on = new Set(s.on || []);
  // a station of before says no ranges: the bands and modes it decodes now
  const pairs = (t) => new Map((t || '').split(' ').filter(Boolean).map((x) => x.split('=')));
  const bands = d && d.bands ? d.bands.map((b) => ({ ...b, m: pairs(b.modes), x: pairs(b.ext) }))
    : [...new Set([...on].map((x) => x.split(':')[0]))].map((band) => ({ band, m: new Map([...on].filter((x) => x.startsWith(`${band}:`)).map((x) => [x.split(':')[1], ''])) }));
  const plain = (b) => b.band.split('-')[0];
  const place = (b) => { const i = BANDS_DOWN.indexOf(plain(b)); return i < 0 ? 99 : i; };      // LF, the time signals' band: the last
  bands.sort((a, b) => place(a) - place(b) || (a.lo || 0) - (b.lo || 0));
  const modes = [...LADDER_MODES, ['TIME', 'time']].filter(([m]) => bands.some((b) => b.m.has(m))), full = !!(d && d.bands);
  const label = (m) => (m === 'TIME' ? 'Time signals' : m);
  const cell = (b, m) => {
    if (!b.m.has(m)) return `<td class="l z" data-l="${label(m)}">–</td>`;
    const now = m === 'TIME' || on.has(`${plain(b)}:${m}`), v = b.m.get(m);
    const khz = /^[\d,]+$/.test(v) ? v.split(',').map((x) => fmtKhz(x / 1000, x % 1000 ? 1 : 0)) : null;
    const what = khz ? (m === 'TIME' ? [khz.join(', ')] : khz).map((x) => `<span>${x}</span>`).join('') : `<span>${esc(DECODER[v] || v || 'on')}</span>`;
    const x = b.x && b.x.get(m), about = x && (EXT_TIP.find(([re]) => re.test(x)) || [])[1];
    const ext = x ? `<em title="${esc(`the extractor decides which calls it reads are spotted${about ? `\n${x}: ${about}` : ''}`)}">extractor ${esc(EXTRACTOR[x] || x)}</em>` : '';
    return `<td class="l${now ? '' : ' x'}" data-l="${label(m)}"${now ? '' : ` title="set, but not decoding now: its schedule, a guard or the receiver holds it"`}>${what}${ext}${now ? '' : '<small>paused</small>'}</td>`;
  };
  dlg.innerHTML = `<div class="ab-head"><span class="ab-title" id="st-dlg-t">${esc(call)}</span><span class="ab-ver">${esc([s.name, s.loc].filter(Boolean).join(' · '))}</span>` +
    `<button type="button" class="ab-close" title="close" aria-label="close">${SkTheme.icon('close')}</button></div><div class="ab-body">` +
    (bands.length ? `<div class="wrap"><table class="grid st-bands"><thead><tr><th class="l">Band</th>${full ? '<th class="l">Range, kHz</th><th>Width</th><th class="l">Antenna</th>' : ''}${modes.map(([m, c]) => `<th class="l">${m === 'TIME' ? '' : `<i class="m-${c}"></i>`}${label(m)}</th>`).join('')}</tr></thead><tbody>` +
      bands.map((b) => `<tr><td class="l b"><b style="color:${SkMap.bandColor(plain(b))}">${esc(plain(b))}</b></td>` +
        (full ? `<td class="l r">${fmtKhz(b.lo / 1000)} – ${fmtKhz(b.hi / 1000)}</td><td class="wd" data-l="width">${fmtKhz((b.hi - b.lo) / 1000, 0)} kHz</td><td class="l an" data-l="antenna">${b.in === 3 && b.m.size === 1 && b.m.has('TIME') ? '1 + 2, each alone' : ['', '1', '2', '1 + 2, phased'][b.in]}</td>` : '') +
        `${modes.map(([m]) => cell(b, m)).join('')}</tr>`).join('') + '</tbody></table></div>' : '<p>It decodes nothing now.</p>') +
    `<p class="mut">${full ? `CW and RTTY: across the whole range, by the decoder named${bands.some((b) => b.x.size) ? ', its spots decided by the extractor under it' : ''}. The other modes: on these dial frequencies, kHz.${bands.some((b) => b.m.has('TIME')) ? ' Time signals: these long-wave carriers, kHz.' : ''}${
      bands.some((b) => b.ext == null && (b.m.has('CW') || b.m.has('RTTY'))) ? ` IonoSpotter ${esc(s.version)} does not tell its extractor to the Panorama yet; a newer version does.` : ''}`
      : esc(err ? `Its ranges could not be read (${err}).` : `IonoSpotter ${s.version} does not tell its ranges and decoders to the Panorama yet; a newer version does.`)}</p>` +
    `<p class="mut">IonoSpotter ${esc(s.version)}, online since ${utcDay(s.since)} UTC.</p></div>`;
  if (!dlg.open) dlg.showModal();
}
$('#st-dlg').addEventListener('click', (e) => { if (e.target === e.currentTarget || e.target.closest('.ab-close')) $('#st-dlg').close(); });

// ---- the comparison (/api/compare: docs/SERVER.md "The comparison") ----------------
const CMP_COL = [1, 2, 3, 4, 5, 6, 7, 8].map((i) => SkTheme.c(`--s${i}`));
const CMP = { picked: [], hours: 24, known: [], dir: { pair: 0, from: 'a', band: '' } };
const BAND_ORDER = [...BANDS_DOWN].reverse();
const pct = (a, b) => (b ? Math.round((100 * a) / b) : 0);

async function cmpStations() {
  try {
    const d = await getJSON('api/compare/stations');
    if (!d.ok) throw new Error(d.error || 'no answer');
    if (CMP.unread) $('#cmp-msg').textContent = '';
    CMP.unread = false;
    const online = new Set(S.stations.map((s) => s.call));
    CMP.known = (d.stations || []).sort((a, b) => (online.has(b.call) - online.has(a.call)) || (b.last - a.last));
    if (!CMP.picked.length) {                          // the one the filter shows alone, and another
      const only = Dxc.srcOnly();
      CMP.picked = [...CMP.known].sort((a, b) => (b.call === only) - (a.call === only)).slice(0, 2).map((s) => s.call);
    }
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
    if (visitor.need) return;                          // the sign-in asks again
    CMP.unread = true;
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
    CMP.link = `#compare?${u}`;                      // a link to this comparison
    if (P.tab === 'compare') history.replaceState(null, '', CMP.link);
    $('#cmp-msg').textContent = `${d.events} station${d.events === 1 ? '' : 's'} on air two or more of them could hear, from ${d.rows} spots`;
    drawCompare({ ...d, whole: !u.has('band') && !u.has('mode') });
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

// A QTH's uniques (Dan, 2026-12-27): a call on a band in a mode it heard and none of the others compared did there in
// the whole time compared — though one of them at least was decoding it. Heard most first: one heard again and again
// is no misread call.
function uniqCard(d, i, color) {
  const s = d.stations[i], u = d.uniq[i], long = d.to - d.from > 86400;
  const others = d.stations.filter((_, k) => k !== i).map((x) => x.call).join(', ');
  const rows = u.rows.map(([call, band, mode, khz, snr, n, t, other]) => {
    const w = SkMap.locate(call), at = new Date(t * 1000).toISOString().slice(0, 16).replace('T', ' '), b = d.whole && !other ? 'b' : 'span';
    const tip = `${call}${w ? ` · ${w.name}` : ''}\n${fmtKhz(khz)} kHz, last ${at} UTC${d.whole ? `\n${other ? 'another one compared heard it on another band or in another mode' : 'none of the others heard it on any band'}` : ''}`;
    return `<tr title="${esc(tip)}"><td class="l u-k"><${b}>${esc(call)}</${b}></td><td class="l u-c">${esc(w ? w.name : '')}</td><td class="l"><span style="color:${SkMap.bandColor(band)}">${esc(band)}</span></td><td class="l">${esc(mode)}</td>` +
      `<td>${snr ?? '–'}</td><td>${num(n)}</td><td>${long ? at.slice(5, 10) : at.slice(11)}</td></tr>`;
  }).join('');
  return `<div class="cmp-card" id="uniq-${i}"><h3><i class="sw" style="background:${color}"></i>Unique to ${esc(s.call)} · ${num(u.n)}</h3>` +
    `<p class="cmp-n">Heard by ${esc(s.call)} and not by ${esc(others)} on that band in that mode, while ${d.stations.length > 2 ? 'at least one of them was' : `${esc(others)} was`} decoding it.${d.whole && u.calls ? ` <b>Bold</b>: on no band at all (${plural(u.calls, 'call')}).` : ''}</p>` +
    (u.n ? `<div class="cmp-ub">${u.bands.map(([b, n]) => `<span><b style="color:${SkMap.bandColor(b)}">${esc(b)}</b> ${num(n)}</span>`).join('')}</div>` +
      `<div class="wrap cmp-ul" tabindex="0" role="region" aria-label="${esc(`the stations only ${s.call} heard`)}"><table class="grid"><thead><tr><th class="l">Call</th><th class="l">Country</th><th class="l">Band</th><th class="l">Mode</th><th title="the strongest">dB</th>` +
      `<th title="how many times on air it was heard: a call heard once by one QTH alone may be a misread one">Times</th><th title="the last time it was heard, UTC">Last</th></tr></thead><tbody>${rows}</tbody></table></div>` +
      (u.n > u.rows.length ? `<p class="cmp-n">The ${num(u.rows.length)} heard most of ${num(u.n)} — pick a band, a mode or a shorter time for the rest.</p>` : '')
      : '<p class="cmp-n">None.</p>') + '</div>';
}
$('#cmp-out').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-uniq]');
  if (b) $(`#uniq-${b.dataset.uniq}`)?.scrollIntoView({ block: 'start' });
});

// The SNR of the same spots by direction (Dan, 2026-12-27): the world from one QTH of a pair — a sector of 30° and a
// ring of distance a cell, its colour the station that hears it stronger, grey as good as the same. d.dir: a call on a
// band and, for each pair that heard it at the same time, how often and the mean difference (server_q_main.c). A cell,
// a band and a country's line is the median over the stations in it, each once, so nobody heard all day outweighs the
// rest. A station stands at its country's middle (its DXCC), as on the map.
const RINGS = [500, 1500, 4000, 8000, 20016], SECTORS = 12, DIR_R = 250, DIR_C = 280;
const ringR = (km) => DIR_R * Math.sqrt(Math.min(km, 20016) / 20016);
const median = (l) => { const v = [...l].sort((a, b) => a - b), n = v.length; return !n ? null : n % 2 ? v[(n - 1) / 2] : (v[n / 2 - 1] + v[n / 2]) / 2; };
const dB = (v) => `${v > 0 ? '+' : v < 0 ? '−' : ''}${Math.abs(v).toFixed(Math.abs(v) < 9.95 ? 1 : 0)}`;
const qthAt = (call) => { const s = S.stations.find((x) => x.call === call); return s ? placeOf(s) : SkMap.locate(call); };
// how far apart in four steps: the same (under 1 dB), 1–3, 3–6, over 6 dB
const step = (v) => (Math.abs(v) < 1 ? 0 : Math.abs(v) < 3 ? 1 : Math.abs(v) < 6 ? 2 : 3);
const stepFill = (v, a, b) => { const k = step(v); return k ? `color-mix(in srgb, ${v > 0 ? a : b} ${[0, 40, 72, 100][k]}%, var(--layer-3))` : 'var(--layer-3)'; };
// the coast lines around a place, the distance drawn as the rings are
function coast(at) {
  if (typeof LAND_OUTLINES === 'undefined') return '';
  let d = '';
  for (const ring of LAND_OUTLINES) {
    if (ring.length < 3 || ring[0][0] < -6000) continue;          // Antarctica: as map.js
    let lx = null, ly = null;
    for (const [la, lo] of ring) {
      const g = SkMap.geo(at, la / 100, lo / 100), r = ringR(g.km), x = DIR_C + r * Math.sin(g.az * Math.PI / 180), y = DIR_C - r * Math.cos(g.az * Math.PI / 180);
      if (lx != null && Math.abs(x - lx) < 0.8 && Math.abs(y - ly) < 0.8) continue;
      d += `${lx == null || Math.hypot(x - lx, y - ly) > 60 ? 'M' : 'L'}${x.toFixed(1)} ${y.toFixed(1)}`;   // round the far side: a new line
      lx = x; ly = y;
    }
  }
  return `<path d="${d}" class="dir-land"/>`;
}
function dirCard(d) {
  const st = d.stations, pairs = d.pairs, D = CMP.dir;
  if (D.pair >= pairs.length) D.pair = 0;
  const p = pairs[D.pair], A = st[p.a].call, B = st[p.b].call, ca = CMP_COL[p.a % 8], cb = CMP_COL[p.b % 8];
  const from = D.from === 'b' ? B : A, at = qthAt(from);
  // the pair's differences: a call → its bands
  const calls = new Map();
  for (const [call, band, ...v] of d.dir) {
    for (let i = 0; i + 2 < v.length; i += 3) {
      if (v[i] !== D.pair) continue;
      if (!calls.has(call)) calls.set(call, []);
      calls.get(call).push({ band, n: v[i + 1], v: v[i + 2] });
    }
  }
  const mean = (l) => { const n = l.reduce((a, x) => a + x.n, 0); return n ? l.reduce((a, x) => a + x.n * x.v, 0) / n : null; };
  const bands = [...new Set([...calls.values()].flat().map((x) => x.band))].sort((a, b) => BAND_ORDER.indexOf(a) - BAND_ORDER.indexOf(b));
  if (D.band && !bands.includes(D.band)) D.band = '';
  const byBand = bands.map((b) => { const l = [...calls.values()].map((x) => mean(x.filter((y) => y.band === b))).filter((x) => x != null); return { b, n: l.length, v: median(l) }; });
  const allBands = { b: '', n: calls.size, v: median([...calls.values()].map(mean)) };
  // the cells
  const cells = new Map();
  for (const [call, l] of calls) {
    const w = SkMap.locate(call), v = mean(D.band ? l.filter((x) => x.band === D.band) : l);
    if (!w || v == null || !at) continue;
    const g = SkMap.geo(at, w.lat, w.lon), r = RINGS.findIndex((x) => g.km <= x), s = r === 0 ? 0 : Math.round(g.az / (360 / SECTORS)) % SECTORS, k = `${r}:${s}`;
    if (!cells.has(k)) cells.set(k, { r, s, l: [], names: new Map() });
    const c = cells.get(k);
    c.l.push(v);
    c.names.set(w.name, (c.names.get(w.name) || 0) + 1);
  }
  const pt = (r, deg) => `${(DIR_C + r * Math.sin(deg * Math.PI / 180)).toFixed(1)} ${(DIR_C - r * Math.cos(deg * Math.PI / 180)).toFixed(1)}`;
  const km = (x) => num(x);
  let paths = '', texts = '';
  const list = [];
  for (const c of cells.values()) {
    const v = median(c.l), n = c.l.length, r1 = ringR(RINGS[c.r]), r0 = c.r ? ringR(RINGS[c.r - 1]) : 0, w = 360 / SECTORS, a0 = c.s * w - w / 2, a1 = a0 + w;
    const where = c.r ? `${String(c.s * w).padStart(3, '0')}°, ${km(RINGS[c.r - 1])}–${km(RINGS[c.r])} km` : `under ${km(RINGS[0])} km`;
    const who = [...c.names].sort((x, y) => y[1] - x[1]).slice(0, 3).map(([x]) => x).join(', ');
    const say = step(v) ? `${v > 0 ? A : B} ${dB(Math.abs(v))} dB` : 'the same within 1 dB';
    list.push({ v, n, where, who });
    const shape = c.r ? `M${pt(r0, a0)}L${pt(r1, a0)}A${r1.toFixed(1)} ${r1.toFixed(1)} 0 0 1 ${pt(r1, a1)}L${pt(r0, a1)}A${r0.toFixed(1)} ${r0.toFixed(1)} 0 0 0 ${pt(r0, a0)}Z`
      : `M${pt(r1, 0)}A${r1.toFixed(1)} ${r1.toFixed(1)} 0 1 1 ${pt(r1, 180)}A${r1.toFixed(1)} ${r1.toFixed(1)} 0 1 1 ${pt(r1, 0)}Z`;
    paths += `<path d="${shape}" class="dir-c${n < 3 ? ' few' : ''}" style="--c:${stepFill(v, ca, cb)}"><title>${esc(`${where}: ${say}\n${plural(n, 'station')} both heard — ${who}`)}</title></path>`;
    if (n >= 3) {
      const rt = c.r ? (r0 + r1) / 2 : 14, [x, y] = pt(c.r ? rt : 0, c.s * w).split(' ');
      texts += `<text x="${x}" y="${(Number(y) + (c.r ? 4 : 18)).toFixed(1)}" text-anchor="middle">${step(v) ? Math.round(Math.abs(v)) : '0'}</text>`;
    }
  }
  const compass = [['N', 0], ['E', 90], ['S', 180], ['W', 270]].map(([t, a]) => { const [x, y] = pt(DIR_R + 14, a).split(' '); return `<text x="${x}" y="${(Number(y) + 4).toFixed(1)}" text-anchor="middle">${t}</text>`; }).join('');
  const rings = RINGS.map((x) => `<circle cx="${DIR_C}" cy="${DIR_C}" r="${ringR(x).toFixed(1)}" class="dir-r"/>`).join('') +
    RINGS.slice(1, 4).map((x) => { const [a, b] = pt(ringR(x), 165).split(' '); return `<text x="${a}" y="${(Number(b) + 4).toFixed(1)}" text-anchor="middle" class="km">${km(x)} km</text>`; }).join('');
  const svg = `<svg class="dir-map" viewBox="0 0 ${2 * DIR_C} ${2 * DIR_C}" role="img" aria-label="${esc(`the SNR of ${A} against ${B} by direction and distance from ${from}`)}">` +
    `<circle cx="${DIR_C}" cy="${DIR_C}" r="${DIR_R}" fill="var(--map-sea)"/>${paths}${at ? coast(at) : ''}${rings}${compass}` +
    `<path d="M${DIR_C} ${DIR_C - 6}l6 6-6 6-6-6z" class="dir-q"/>${texts}</svg>`;
  // the scale: B's side at the left, as in the pair's chart
  const sw = (v, t) => `<span><i style="background:${stepFill(v, ca, cb)}"></i>${t}</span>`;
  const scale = `<div class="dir-key"><b>${esc(B)} stronger</b><b>${esc(A)} stronger</b>${sw(-9, '6+')}${sw(-4, '3–6')}${sw(-2, '1–3')}${sw(0, '±1 dB')}${sw(2, '1–3')}${sw(4, '3–6')}${sw(9, '6+')}</div>`;
  const bar = (o) => {
    const w = Math.min(50, (Math.abs(o.v) / 12) * 50).toFixed(1);
    return `<tr class="${D.band === o.b ? 'hi' : ''}"><td class="l"><button type="button" class="cmp-to" data-dband="${o.b}" aria-pressed="${D.band === o.b}"${o.b ? ` style="color:${SkMap.bandColor(o.b)}"` : ''} title="${o.b ? `the map of ${o.b} alone` : 'the map of every band'}">${o.b || 'all'}</button></td>` +
      `<td class="dir-b"><span><i style="${o.v > 0 ? 'left' : 'right'}:50%;width:${w}%;background:${o.v > 0 ? ca : cb}"></i></span></td>` +
      `<td class="v">${step(o.v) ? `${esc(o.v > 0 ? A : B)} ${dB(Math.abs(o.v))}` : 'the same'}</td><td>${num(o.n)}</td></tr>`;
  };
  const best = (sign) => list.filter((x) => x.n >= 5 && step(x.v) && Math.sign(x.v) === sign).sort((x, y) => Math.abs(y.v) - Math.abs(x.v)).slice(0, 3);
  const lines = (sign, who, c) => { const l = best(sign); return `<h3 class="nx"><i class="sw" style="background:${c}"></i>${esc(who)} is ahead most</h3>` +
    (l.length ? `<ul class="dir-l">${l.map((x) => `<li><b>${dB(Math.abs(x.v))} dB</b> ${esc(x.where)} <span class="mut">${esc(x.who)} · ${plural(x.n, 'station')}</span></li>`).join('')}</ul>` : '<p class="cmp-n">Nowhere by 1 dB or more.</p>'); };
  const seg = (k, call) => `<button type="button" data-dfrom="${k}" class="${(D.from === 'b' ? 'b' : 'a') === k ? 'on' : ''}">${esc(call)}</button>`;
  return `<div class="dir-h"><h3>SNR of the same spots, by direction</h3>` +
    (pairs.length > 1 ? `<select id="dir-pair" aria-label="the pair">${pairs.map((x, i) => `<option value="${i}"${i === D.pair ? ' selected' : ''}>${esc(`${st[x.a].call} and ${st[x.b].call}`)}</option>`).join('')}</select>` : '') +
    `<span class="dir-from"><span class="mut">seen from</span><span class="seg" role="group" aria-label="the middle of the map">${seg('a', A)}${seg('b', B)}</span></span></div>` +
    (!calls.size ? `<p class="cmp-n">${esc(A)} and ${esc(B)} heard no station at the same time.</p>` :
      `<div class="dir"><div>${svg}${scale}</div><div class="dir-side">` +
      `<table class="grid"><thead><tr><th class="l">Band</th><th class="l"></th><th title="the median over the stations both heard: who has it stronger, dB">Stronger, dB</th><th title="the stations both heard at the same time">Stations</th></tr></thead><tbody>${bar(allBands)}${byBand.map(bar).join('')}</tbody></table>` +
      `${lines(1, A, ca)}${lines(-1, B, cb)}</div></div>` +
      `<p class="cmp-n">Each number: the median over the stations both heard at the same time, dB; an outline alone: under 3 of them. The SNR as each QTH measures it — its own noise is in it. A station stands in the middle of its country.${d.dir_total > d.dir.length ? ` The ${num(d.dir.length)} heard most of ${num(d.dir_total)}: pick a band, a mode or a shorter time for the rest.` : ''}</p>`);
}
function drawDir() { const el = $('#cmp-dir'); if (el && CMP.d) el.innerHTML = dirCard(CMP.d); }
$('#cmp-out').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-dband], button[data-dfrom]');
  if (!b) return;
  if (b.dataset.dfrom) CMP.dir.from = b.dataset.dfrom; else CMP.dir.band = b.dataset.dband;
  const q = b.dataset.dfrom ? `button[data-dfrom="${b.dataset.dfrom}"]` : `button[data-dband="${b.dataset.dband}"]`;
  drawDir();
  $('#cmp-dir').querySelector(q)?.focus({ preventScroll: true });
});
$('#cmp-out').addEventListener('change', (e) => {
  if (e.target.id !== 'dir-pair') return;
  CMP.dir.pair = Number(e.target.value);
  drawDir();
  $('#dir-pair')?.focus({ preventScroll: true });
});

function drawCompare(d) {
  const st = d.stations, col = (i) => CMP_COL[i % 8];
  CMP.d = d;
  CMP.dir = { pair: 0, from: 'a', band: '' };
  const key = `<div class="cmp-key">${st.map((s, i) => `<span><i style="background:${col(i)}"></i>${esc(s.call)}</span>`).join('')}</div>`;
  // the summary
  let h = `<div class="wrap"><table class="grid"><thead><tr><th>Station</th><th title="the stations on air while this one was decoding their band and mode (another one of the picked heard them)">could hear</th>` +
    '<th>heard</th><th>of those</th><th title="how many times a station was on air and this one alone heard it">heard alone</th>' +
    `${d.uniq ? '<th title="the stations this one heard and none of the others did, a call on a band in a mode once: the list is below">unique</th>' : ''}</tr></thead><tbody>` +
    st.map((s, i) => `<tr><td><span class="cmp-key"><span><i style="background:${col(i)}"></i><b>${esc(s.call)}</b></span></span></td>` +
      `<td>${s.could}</td><td>${s.heard}</td><td>${pct(s.heard, s.could)} %</td><td>${s.alone}</td>${d.uniq ? `<td><button type="button" class="cmp-to" data-uniq="${i}" title="${esc(`to the list of what only ${s.call} heard`)}">${num(d.uniq[i].n)}</button></td>` : ''}</tr>`).join('') + '</tbody></table></div>';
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
  // … by direction and by band, of any pair
  if (d.dir && d.pairs.length) h += '</div><div class="cmp-card cmp-dir" id="cmp-dir"></div><div class="cmp-grid">';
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
  // each one's uniques, a row of their own
  if (d.uniq) h += `</div><div class="cmp-grid">${st.map((s, i) => uniqCard(d, i, col(i))).join('')}</div><div class="cmp-grid">`;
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
  let map = `<svg class="cmp-world" viewBox="0 0 ${W} ${H}" aria-label="who heard more, by DXCC"><rect width="${W}" height="${H}" fill="var(--map-sea)"/>${land(W, H)}`;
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
  drawDir();
}

// a link to a comparison: #compare?st=A,B&hours=168&band=20m&mode=CW
if (location.hash.startsWith('#compare?')) {
  const q = new URLSearchParams(location.hash.slice(location.hash.indexOf('?') + 1));
  CMP.picked = (q.get('st') || '').split(',').filter(Boolean).slice(0, 8);
  const h = Number(q.get('hours'));
  if ([24, 168, 720].includes(h)) {
    CMP.hours = h;
    for (const x of document.querySelectorAll('#cmp-h button')) x.classList.toggle('on', Number(x.dataset.h) === h);
  }
  CMP.autorun = { band: q.get('band') || '', mode: q.get('mode') || '' };
}
applyRoute();
visitorCheck();
refresh();
setInterval(refresh, 10000);
