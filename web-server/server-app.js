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

async function getJSON(u) {
  const r = await fetch(u, { cache: 'no-store' });
  if (!r.ok) throw new Error(`${u}: ${r.status}`);
  return r.json();
}

// ---- the header: the stations online, a bar each ---------------------------------
function renderStations(d) {
  const was = S.stations.map((s) => s.call).join(' ');
  S.stations = d.stations || [];
  $('#srv-name').textContent = d.name || 'IonoSpotter Server';
  document.title = d.name || 'IonoSpotter Server';
  $('#version').textContent = d.version ? ` ${d.version}` : '';
  drawHead();
  if (S.mounted && S.stations.map((s) => s.call).join(' ') !== was) Dxc.setServer(S.stations.map((s) => s.call));
}

function drawHead() {
  const n = S.stations.length;
  $('#srv-strip').innerHTML = `<b>${n}</b> station${n === 1 ? '' : 's'} online · <b>${S.raw.length}</b> spotted stations in 30 min`;
  $('#srv-list').innerHTML = n ? S.stations.map((s) => {
    const on = (s.on || []).map((x) => x.replace(':', ' ')).join(', ');
    const tip = [`${s.call}${s.loc ? ` · ${s.loc}` : ''}${s.name ? ` · ${s.name}` : ''}`, `IonoSpotter ${s.version}`,
      `online since ${utc(s.since)} UTC`, on ? `decodes ${on}` : 'decodes nothing now'].join('\n');
    return `<button type="button" class="srv-st${Dxc.srcOn(s.call) ? '' : ' off'}" data-st="${esc(s.call)}" title="${esc(tip)}">` +
      `<span class="dot"></span><b>${esc(s.call)}</b>${s.loc ? ` <small>${esc(s.loc)}</small>` : ''}` +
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
    Dxc.setServer(S.stations.map((s) => s.call));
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
    `<button type="button" class="rp-x" aria-label="close">×</button></div>` +
    `<table class="grid"><thead><tr><th>Station</th><th>UTC</th><th>kHz</th><th>SNR</th><th>${spot.mode === 'CW' ? 'WPM' : ''}</th><th>Φ dB</th></tr></thead><tbody>` +
    reps.map((r) => `<tr><td><b>${esc(r.src)}</b>${r.nocq ? ' <small class="mut">·DE</small>' : ''}</td><td>${utc(r.t)}</td>` +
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
  if (e.target.closest('.rp-x') || (!pal.contains(e.target) && !e.target.closest('.dxc-more'))) pal.hidden = true;
});
document.addEventListener('keydown', (e) => { if (e.key === 'Escape') $('#rep-pal').hidden = true; });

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
