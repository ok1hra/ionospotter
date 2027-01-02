// ionospotter web page — status, statistics, settings, log.
// Plain JS, no libraries: the page is served by the skimmer itself and must
// work on a LAN with no internet. Everything it shows comes from JSON
// (/status.json, /stats.json, /api/log, /api/config).
'use strict';

const $ = (sel) => document.querySelector(sel);
// a listener on an element that may not be on the page (Settings and Log are
// served only to the addresses that may change settings)
const on = (sel, ev, fn, o) => { const e = document.querySelector(sel); if (e) e.addEventListener(ev, fn, o); };
const esc = (s) => String(s).replace(/[&<>"']/g,
  (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
// ---- this window's seat ([access], Dan 2026-12-04) -------------------------------
// Each window of the page has its own id (kept over a reload, sessionStorage)
// and sends it with every request to this server: a visitor from outside
// holds a seat with it, the waterfall's socket too (?seat=). Closing the
// window gives the seat back at once (a beacon).
const seat = { id: '' };
seat.fresh = () => {
  const b = new Uint8Array(12);
  try { crypto.getRandomValues(b); } catch (e) { for (let i = 0; i < b.length; i++) b[i] = Math.random() * 256; }
  seat.id = Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
  try { sessionStorage.setItem('skseat', seat.id); } catch (e) { /* private */ }
};
try { seat.id = sessionStorage.getItem('skseat') || ''; } catch (e) { /* private */ }
if (!/^[0-9a-f]{24}$/.test(seat.id)) seat.fresh();
{
  const f0 = window.fetch.bind(window);
  window.fetch = (url, o = {}) => {
    if (typeof url === 'string' && !/^[a-z]+:/i.test(url)) {
      const h = new Headers(o.headers || {});
      h.set('X-Sk-Seat', seat.id);
      o = { ...o, headers: h };
    }
    return f0(url, o);
  };
}
window.addEventListener('pagehide', () => {
  try { navigator.sendBeacon('api/seat', new URLSearchParams({ leave: seat.id })); } catch (e) { /* none */ }
});
const fmt = (v, d = 0) => (v === undefined || v === null || Number.isNaN(v)) ? '–'
  : Number(v).toLocaleString('en-US', { minimumFractionDigits: d, maximumFractionDigits: d });

// A frequency in kHz the way the shack reads it: a space after the MHz
// ("14 025.3"), everywhere on the page (map.js and dxc.js use it too).
// sep: a no-break space for display, a plain one for an input to edit.
function fmtKhz(khz, d = 1, sep = '\u00a0') {
  if (khz === undefined || khz === null || !Number.isFinite(Number(khz))) return '–';
  const [i, f] = (d === null ? String(Number(khz)) : Number(khz).toFixed(d)).split('.');
  return `${i.replace(/\B(?=(\d{3})+(?!\d))/g, sep)}${f !== undefined ? `.${f}` : ''}`;
}

// progress(got, total): the bytes read so far and the body's length, both
// unpacked (0 = unknown) — for a big answer on a slow link
async function getJSON(url, progress) {
  const r = await fetch(url, { cache: 'no-store' });
  if (r.status === 401 && url !== 'api/visitor') {           // a visitor from outside: sign in first
    visitor.need = true;
    visitor.call = null;
    showVisitor();
    throw new Error('sign in first');
  }
  if (r.status === 429) {                                     // no seat for this window ([access])
    let j = {};
    try { j = await r.json(); } catch (e) { /* none */ }
    if (j.error === 'seat') { accessShow(j); throw new Error('no seat'); }
  }
  if (!r.ok) throw new Error(`${url}: HTTP ${r.status}`);
  if (!progress || !r.body || !r.body.getReader) return r.json();
  // packed (gzip): the body's length unpacked is the server's X-Sk-Length
  const total = Number(r.headers.get('X-Sk-Length')) ||
    (r.headers.get('Content-Encoding') ? 0 : Number(r.headers.get('Content-Length')) || 0);
  const rd = r.body.getReader(), parts = [];
  let got = 0;
  progress(0, total);
  for (;;) {
    const { done, value } = await rd.read();
    if (done) break;
    parts.push(value);
    got += value.length;
    progress(got, total);
  }
  const all = new Uint8Array(got);
  let o = 0;
  for (const p of parts) { all.set(p, o); o += p.length; }
  return JSON.parse(new TextDecoder().decode(all));
}

// ---- visitors from outside the LAN sign in with their call (visitors.h) ----------
// need: this browser must sign in before it gets any data; call: as whom it
// is signed in (null for a client on the LAN, who needs none)
const visitor = { need: false, call: null };
async function visitorCheck() {
  try {
    const v = await getJSON('api/visitor');
    visitor.need = !!v.need;
    visitor.call = v.call || null;
  } catch (e) { /* an old IonoSpotter: no sign-in */ }
  showVisitor();
}
function showVisitor() {
  const box = $('#signin'), was = box.hidden;
  box.hidden = !visitor.need;
  if (visitor.need && was) setTimeout(() => $('#signin-call').focus(), 0);
  const el = $('#visitor');
  el.hidden = !visitor.call;
  el.innerHTML = visitor.call ? `you: <b>${esc(visitor.call)}</b><button type="button" id="visitor-out" ` +
    'title="sign out, or in with another call">change</button>' : '';
}
async function visitorPost(fields) {
  const r = await fetch('api/visitor', { method: 'POST', body: new URLSearchParams(fields),
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' } });
  let j = {};
  try { j = await r.json(); } catch (e) { /* none */ }
  return { ok: r.ok, ...j };
}
on('#signin-form', 'submit', async (e) => {
  e.preventDefault();
  const err = $('#signin-err');
  // the skimmer checks the call (and logs a refusal) — the page only shows why
  const r = await visitorPost({ call: $('#signin-call').value });
  if (!r.ok) {
    err.hidden = false;
    err.textContent = r.error === 'no callsign entered' || /callsign has|not a callsign/.test(r.error || '')
      ? `That is not a callsign — ${r.error}.` : (r.error || 'not signed in');
    $('#signin-call').select();
    return;
  }
  err.hidden = true;
  visitor.need = !!r.need;
  visitor.call = r.call || null;
  showVisitor();
  poll();
  if (tab !== 'status' && tabs[tab] && tabs[tab].enter) tabs[tab].enter();
});
on('#visitor', 'click', async (e) => {
  if (e.target.id !== 'visitor-out') return;
  const r = await visitorPost({ logout: '1' });
  visitor.call = null;
  visitor.need = !!r.need;
  $('#signin-call').value = '';
  showVisitor();
});

// ---- the page's picture (Dan, 2026-11-30) ---------------------------------------
// Unfolded over the top of the page (at most 2/3 of the window — plainly
// something to fold away) and behind the sign-in: the picture a manager
// uploaded in Settings → Station → The page, else the block diagram; the
// words over it are [page] banner_text. Folded or not: this browser's choice.
const banner = { d: null, folded: (() => { try { return localStorage.getItem('skbanner') === 'folded'; } catch (e) { return false; } })() };
async function bannerLoad() {
  try {
    const r = await fetch('api/banner', { cache: 'no-store' });
    banner.d = r.ok ? await r.json() : null;
  } catch (e) { banner.d = null; }
  bannerShow();
  bannerAuto();
}
// the page's words: the first line a title, the lines after it smaller
// (Dan, 2026-12-04); text nodes only — the words are the manager's, not HTML
function bannerWords(el, text) {
  el.textContent = '';
  const t = String(text).replace(/^\s+|\s+$/g, '');
  if (!t) return;
  const nl = t.indexOf('\n'), head = document.createElement('span'), rest = t.slice(nl + 1).replace(/^\s+/, '');
  head.className = 'bw-title';
  head.textContent = nl < 0 ? t : t.slice(0, nl);
  el.appendChild(head);
  if (nl >= 0 && rest) {
    const r = document.createElement('span');
    r.className = 'bw-rest';
    r.textContent = rest;
    el.appendChild(r);
  }
}
function bannerShow() {
  const d = banner.d, url = d ? `url("banner.img?v=${Number(d.v) || 0}")` : 'none';
  for (const el of [$('#banner'), $('#signin'), $('#offline'), $('#bn-prev')]) {
    if (!el) continue;
    el.style.setProperty('--pic', url);
    el.classList.toggle('diagram', !!d && !d.own);    // the diagram whole; a photo fills
  }
  // the unfolded top keeps the photo whole: its height from the photo's aspect
  const bn = $('#banner');
  bn.classList.toggle('photo', !!d && !!d.own);
  if (d && d.own && banner.arFor !== url) {
    banner.arFor = url;
    const im = new Image();
    im.onload = () => {
      if (im.naturalWidth && im.naturalHeight) bn.style.setProperty('--ar', (im.naturalWidth / im.naturalHeight).toFixed(4));
      if (typeof SkMap !== 'undefined' && SkMap.redraw) SkMap.redraw();
    };
    im.src = `banner.img?v=${Number(d.v) || 0}`;
  }
  $('#signin').classList.toggle('pic', !!d);
  $('#offline').classList.toggle('pic', !!d);
  bannerWords($('#banner-text'), (d && d.text) || '');
  $('#banner').hidden = !d || banner.folded;
  // the header's arrow stays while unfolded, turned up (Dan, 2026-12-04)
  const bo = $('#banner-open');
  bo.hidden = !d;
  document.querySelector('header').classList.toggle('has-banner', !!d);
  bo.classList.toggle('up', !banner.folded);
  bo.title = banner.folded ? "unfold the page's top: its picture and its words" : 'fold the picture away (this browser remembers it)';
  bo.setAttribute('aria-label', banner.folded ? 'unfold the picture' : 'fold the picture away');
  if ($('#bn-del')) $('#bn-del').hidden = !(d && d.own);
}
// folding rolls the picture up slowly (its height to 0), never a jump; keep
// = this browser's choice saved (the arrow), else only for this page
function bannerFold(folded, keep = true) {
  clearTimeout(banner.auto);
  if (keep) { try { localStorage.setItem('skbanner', folded ? 'folded' : 'open'); } catch (e) { /* private */ } }
  const bn = $('#banner');
  const done = () => {
    bn.classList.remove('rolling');
    bn.style.height = '';
    banner.folded = folded;
    bannerShow();
    if (typeof SkMap !== 'undefined' && SkMap.redraw) SkMap.redraw();
  };
  if (!folded || bn.hidden || window.matchMedia('(prefers-reduced-motion: reduce)').matches) {
    done();
    if (!folded) bannerAuto();
    return;
  }
  bn.style.height = `${bn.getBoundingClientRect().height}px`;
  void bn.offsetHeight;                             // the height above is where it starts
  bn.classList.add('rolling');
  bn.style.height = '0px';
  let fin = false;
  const end = () => { if (!fin) { fin = true; done(); } };
  bn.addEventListener('transitionend', (e) => { if (e.propertyName === 'height') end(); }, { once: true });
  setTimeout(end, 2500);                            // a transition that never ends (a hidden tab)
}
// unfolded — at the page's first look or by the arrow — it rolls itself up
// after 5 s (Dan, 2026-12-04), not while the mouse is over it; that fold is
// not remembered: the next visit shows the picture again
function bannerAuto() {
  clearTimeout(banner.auto);
  if (banner.folded || !banner.d) return;
  banner.auto = setTimeout(() => {
    if ($('#banner').matches(':hover')) { bannerAuto(); return; }
    bannerFold(true, false);
  }, 5000);
}
on('#banner-close', 'click', () => bannerFold(true));
on('#banner-open', 'click', () => {
  if (!banner.folded) { bannerFold(true); return; }
  bannerFold(false); window.scrollTo({ top: 0 });
});
// the call shows the logo's card as the logo does; anywhere else on the top
// bar but a link, a button or the menu folds/unfolds the picture as the
// arrow (Dan, 2026-12-04)
function brandCard(e) {
  e.preventDefault();
  e.stopPropagation();
  const d = $('#brand-card');
  if (!d || d.open) return;
  if (!d.dataset.filled) {                     /* the small tip's words, as they are */
    $('#brand-card-text').innerHTML = $('#brand-tip').innerHTML;
    d.dataset.filled = '1';
  }
  document.activeElement && document.activeElement.blur && document.activeElement.blur();
  d.showModal();
}
on('#call', 'click', brandCard);
on('.brand', 'click', (e) => { if (!e.target.closest('a')) brandCard(e); });
on('.brand', 'keydown', (e) => { if (e.key === 'Enter' || e.key === ' ') brandCard(e); });
on('#brand-card', 'click', (e) => { if (e.target.id === 'brand-card' || !e.target.closest('a')) $('#brand-card').close(); });
on('header', 'click', (e) => {
  if (e.target.closest('a, button, input, select, label, nav, .brand, #call, #visitor')) return;
  const bo = $('#banner-open');
  if (bo && !bo.hidden) bo.click();
});
// Settings: upload (it takes effect at once — not part of Save), remove
async function bannerPost(body, q = '') {
  const msg = $('#bn-msg');
  msg.textContent = body ? 'uploading…' : '';
  try {
    const r = await fetch(`api/banner${q}`, { method: 'POST', body: body || '' });
    const j = await r.json();
    if (!r.ok) throw new Error(j.error || `HTTP ${r.status}`);
    banner.d = j;
    msg.textContent = q ? 'removed — the block diagram again' : 'uploaded — the page shows it now';
    msg.classList.remove('bad');
  } catch (e) {
    msg.textContent = e.message;
    msg.classList.add('bad');
  }
  bannerShow();
}
on('#bn-up', 'click', () => $('#bn-file').click());
on('#bn-file', 'change', (e) => {
  const f = e.target.files && e.target.files[0];
  e.target.value = '';
  if (!f) return;
  if (banner.d && banner.d.max && f.size > banner.d.max) { $('#bn-msg').textContent = 'larger than 4 MB'; $('#bn-msg').classList.add('bad'); return; }
  bannerPost(f);
});
on('#bn-del', 'click', () => bannerPost(null, '?remove=1'));

// ---- tabs ------------------------------------------------------------------------
const tabs = {};
let tab = 'status';
// the receiver offline (offlineShow, below): want = the card is due
const offline = { fails: 0, dismissed: false, lastSeen: 0, want: false };
// sharing on an IonoSpotter Panorama (panoSync, below): /api/panorama's answer
const pano = { d: null, shown: false };
function show(name) {
  if (tab !== name && tabs[tab] && tabs[tab].leave) tabs[tab].leave();
  tab = name;
  for (const b of document.querySelectorAll('nav button')) b.classList.toggle('on', b.dataset.tab === name);
  for (const s of document.querySelectorAll('main > section')) s.hidden = s.id !== `tab-${name}`;
  try { sessionStorage.setItem('ionospotter-tab', name); } catch (e) { /* private window */ }
  if (tabs[name] && tabs[name].enter) tabs[name].enter();
  if (typeof Tour !== 'undefined') Tour.sync();         // the "?" on the pages with a tour
  offlineApply();                                       // the offline card never over Settings
  panoSync();                                           // the question about the Panorama: on Status only
}
for (const b of document.querySelectorAll('nav button[data-tab]')) b.addEventListener('click', () => show(b.dataset.tab));
// a phone: the pages along the bottom, the rest of them (Fast RX, the tour, About …) under More
function navMore(open) {
  $('#nav').classList.toggle('more', open);
  $('#nav-more').setAttribute('aria-expanded', String(open));
}
on('#nav-more', 'click', () => navMore(!$('#nav').classList.contains('more')));
document.addEventListener('click', (e) => { if (!e.target.closest('#nav-more')) navMore(false); });
document.addEventListener('keydown', (e) => { if (e.key === 'Escape') navMore(false); });
// About: a palette over whatever tab is open (Esc or a click beside it closes it)
on('#about-open', 'click', () => {
  const d = $('#about');
  $('#about-ver').textContent = status && status.version ? `v${status.version}` : '';
  if (!d.open) d.showModal();
});
on('#about-close', 'click', () => $('#about').close());
on('#about', 'click', (e) => { if (e.target === e.currentTarget) e.currentTarget.close(); });

// ---- status ----------------------------------------------------------------------
function age(s) {
  return s < 60 ? `${s} s` : s < 3600 ? `${Math.floor(s / 60)} min` : `${Math.floor(s / 3600)} h`;
}
function uptime(s) {
  const d = Math.floor(s / 86400), h = Math.floor(s / 3600) % 24, m = Math.floor(s / 60) % 60;
  return d ? `${d} d ${h} h` : `${h}:${String(m).padStart(2, '0')}`;
}
// "since the start, 04:35 UTC" (an older start: "12-07 04:35 UTC") — for
// counters the program keeps from its start only (a restart empties them):
// they must not read as a day's numbers (Dan, 2026-12-08)
function sinceStart(d) {
  const ms = d && d.started_us ? d.started_us / 1000 : d && d.uptime_s != null ? Date.now() - d.uptime_s * 1000 : 0;
  if (!ms) return 'since the start';
  const iso = new Date(ms).toISOString();
  const old = Date.now() - ms > 20 * 3600 * 1000;
  return `since the start, ${old ? `${iso.slice(5, 10)} ` : ''}${iso.slice(11, 16)} UTC`;
}
function tile(k, v, unit = '') {
  return `<div class="tile"><div class="k">${esc(k)}</div><div class="v">${v}${unit ? ` <small>${esc(unit)}</small>` : ''}</div></div>`;
}

// The bands as decoded, low band first (Settings may list them in any
// order): a band a worker decodes ("worker") is shown with that worker's own
// numbers (its status comes with the hub's), or as waiting.
// A band with nothing but the time signals has no spots: its page is Time
// signals (timesig.js), in the lists of spots it would be an empty row.
const spotBands = (d) => ((d && d.bands) || []).filter((b) => !b.time_only);
function bandsDecoded(d) {
  const workers = (d.hub && d.hub.workers) || [];
  return spotBands(d).sort((a, b) => a.centre_hz - b.centre_hz).map((b) => {
    if (!b.worker) return b;
    if (b.worker === 'auto') {                 // offered (@auto), no helper holds it yet
      const empty = { decoders: 0, active: 0, stations: 0, drops: 0, recent: [], engine: '' };
      return { ...empty, band: b.band, centre_hz: b.centre_hz, ksps: b.ksps, worker: 'a helper', offered: true,
               waiting: true, cw: b.worker_cw, spots: b.remote_spots,
               rtty: b.worker_rtty ? { ...empty, spots: b.remote_spots_rtty } : null };
    }
    const w = workers.find((x) => x.name === b.worker);
    const wb = w && w.status && (w.status.bands || []).find((x) => x.band === b.band);
    if (wb) return { ...wb, centre_hz: b.centre_hz, ksps: b.ksps, worker: b.worker };
    const empty = { decoders: 0, active: 0, stations: 0, drops: 0, recent: [], engine: '' };
    return { ...empty, band: b.band, centre_hz: b.centre_hz, ksps: b.ksps, worker: b.worker,
             waiting: true, cw: b.worker_cw, spots: b.remote_spots,
             rtty: b.worker_rtty ? { ...empty, spots: b.remote_spots_rtty } : null };
  });
}

// A band the eye in the ladder leaves out: the DX cluster's band filter
// (one filter for the page: the map, the cluster, the counts, the heat map).
const bandOn = (b) => typeof Dxc === 'undefined' || Dxc.bandOn(b);

// the CPU temperature's colour: fine, warm, hot
const tempClass = (c) => (c >= 85 ? 'hot' : c >= 70 ? 'warm' : 'cool');

// [feed] address in the header: host:port → a telnet:// link; a URL as it is
// (the server lets telnet://, http:// and https:// through only)
// [mqtt] (Settings → Station → MQTT value): up to two values from the
// station's MQTT broker in the header, before telnet — each with its words
// around it as the manager wrote them ("Shack 21.5 °C"); dimmed while the
// broker is not reachable (the last value, with its age in the tip). A value
// not received yet is left out. One item of the header a value.
const mqttAgo = (s) => (s == null ? '' : s < 90 ? `${Math.round(s)} s ago` : s < 5400 ? `${Math.round(s / 60)} min ago`
  : s < 172800 ? `${fmt(s / 3600, 1)} h ago` : `${Math.round(s / 86400)} days ago`);
function mqttHeader(mq) {
  if (!mq || !Array.isArray(mq.values)) return [];
  return mq.values.filter((v) => v.value != null && v.value !== '').map((v) => {
    // the unit after a space ("21.5 °C", "45 %"), an angle's ° beside the number
    const unit = v.suffix ? `${v.suffix === '°' ? '' : ' '}${v.suffix}` : '';
    const at = v.topic ? ` — ${v.from || v.topic} at ${mq.broker}` : '';
    const tip = mq.up ? `from the station's MQTT broker, received ${mqttAgo(v.age_s)}${at}`
      : `the station's MQTT broker is not reachable now — the last value, received ${mqttAgo(v.age_s)}${at}`;
    return `<span class="hdr-mqtt${mq.up ? '' : ' stale'}" title="${esc(tip)}">${v.prefix ? `${esc(v.prefix)} ` : ''}` +
      `<b>${esc(v.value)}${esc(unit)}</b></span>`;
  });
}
// between the header's items (Dan, 2026-12-22: "CPU 19% 64°C | telnet 2 |
// OPs 5 | v0.18.1"; the server's header the same, server-app.js drawHead)
const HDR_SEP = ' <span class="hdr-sep" aria-hidden="true"></span> ';

function renderFeedAddress(a) {
  const el = $('#feed-address');
  el.hidden = !a;
  if (!a || el.dataset.a === a) return;
  el.dataset.a = a;
  const url = /^(telnet|https?):\/\//i.test(a) ? a : `telnet://${a}`;
  el.href = url;
  el.innerHTML = `<span class="mut">telnet</span> ${esc(a.replace(/^telnet:\/\//i, ''))}`;
}

// [inbox] (Settings → Station → Inbox; src/headless/inbox.c): what JS8 and OHF
// carried for the station's call — status.json `inbox` comes to the LAN and the
// manager only (null from outside), so a visitor never sees the notice. Unread
// = newer than the newest this browser has shown (localStorage skinbox: an
// id; the server's ids are never given twice); the header's ✉ then says how
// many, in amber, and the tab's title starts with it; with none unread a
// quiet ✉ N opens the list. Opening the list marks them read here only —
// another browser, another operator still sees them new.
const INBOX_KEY = 'skinbox';
const Inbox = { last: -1, unread: 0, newest: null, asked: -1, busy: false };
const inboxSeen = () => +(localStorage.getItem(INBOX_KEY) || 0);
const inboxTitle = () => { const d = status || {}; document.title = `${Inbox.unread ? `✉ ${Inbox.unread} · ` /* design-ok: the tab's title is the browser's font */ : ''}${d.call ? `${d.call} · ` : ''}IonoSpotter`; };
// read in another window of this browser: this one's count again
window.addEventListener('storage', (e) => { if (e.key === INBOX_KEY && status) { Inbox.asked = -1; inboxSync(status.inbox); } });
const inboxAgo = (t) => { const s = Date.now() / 1000 - t; return s < 90 ? 'just now' : s < 5400 ? `${Math.round(s / 60)} min ago` : s < 172800 ? `${fmt(s / 3600, 1)} h ago` : `${Math.round(s / 86400)} days ago`; };
async function inboxSync(ib) {
  const el = $('#inbox-note');
  if (!el) return;
  renderInboxState(ib);
  if (!ib || ib.off || !ib.calls) { el.hidden = true; Inbox.unread = 0; document.body.classList.remove('inbox-new'); inboxTitle(); return; }
  const seen = inboxSeen();
  if (ib.last > seen && Inbox.asked !== ib.last && !Inbox.busy) {   // how many are new here: the ids after the one seen
    Inbox.busy = true;
    try {
      const j = await (await fetch(`api/inbox?after=${seen}&limit=1000`, { cache: 'no-store' })).json();
      Inbox.unread = (j.msgs || []).length;
      Inbox.newest = (j.msgs || [])[0] || null;
      Inbox.asked = ib.last;
    } catch (e) { /* the next status tries again */ }
    Inbox.busy = false;
  } else if (ib.last <= seen) {
    Inbox.unread = 0;
    Inbox.asked = ib.last;
  }
  Inbox.last = ib.last;
  const n = Inbox.unread, nw = Inbox.newest;
  el.hidden = !n && !ib.n;
  el.classList.toggle('new', n > 0);
  document.body.classList.toggle('inbox-new', n > 0);
  const to = (ib.calls || []).join(', ');
  el.innerHTML = n ? `${SkTheme.icon('mail')} <b>${fmt(n)}</b> new message${n === 1 ? '' : 's'}` +
      (nw ? ` <span class="ib-from">from ${esc(nw.from)}</span>` : '')
    : `${SkTheme.icon('mail')} ${fmt(ib.n)}`;
  inboxTitle();
  el.title = n ? `${fmt(n)} new message${n === 1 ? '' : 's'} for ${to} on JS8 / OHF${nw ? ` — the newest from ${nw.from} on ${nw.mode} ${nw.band || ''}, ${inboxAgo(nw.t_last || nw.t)}` : ''}. A click shows them.`
    : `the station's inbox: ${fmt(ib.n)} message${ib.n === 1 ? '' : 's'} for ${to} on JS8 / OHF, none new — a click shows them`;
}
const INBOX_FLAG = { partial: ['part', 'not every frame of it was heard: … stands where one is missing'],
  checksum: ['checksum wrong', "JS8's checksum did not match: the text may be wrong"],
  unconfirmed: ['unconfirmed', 'the sender was decoded deep, under the noise, and not confirmed yet: the call may be wrong'],
  incomplete: ['part', 'the file did not come whole, or its SHA-256 is wrong'] };
async function inboxOpen() {
  const dlg = $('#inbox');
  if (!dlg) return;
  if (!dlg.open) dlg.showModal();
  const list = $('#ib-list'), mgr = !!document.getElementById('hdr-update');
  const seen = inboxSeen();
  try {
    const j = await (await fetch('api/inbox?limit=1000', { cache: 'no-store' })).json();
    const ms = j.msgs || [];
    $('#ib-sum').textContent = j.off ? (j.why || 'off') : `for ${(j.calls || []).join(', ')} · ${fmt(ms.length)} message${ms.length === 1 ? '' : 's'}`;
    $('#ib-clear').hidden = !mgr || !ms.length;
    $('#ib-clear').parentElement.hidden = $('#ib-clear').hidden;   // no empty foot
    list.innerHTML = ms.map((m) => {
      const t = new Date(m.t * 1000).toISOString().replace('T', ' ').slice(0, 16);
      const flags = (m.flags || []).map((f) => INBOX_FLAG[f] ? `<span class="ib-flag" title="${esc(INBOX_FLAG[f][1])}">${INBOX_FLAG[f][0]}</span>` : '').join('');
      const file = m.file && typeof m.file === 'string'
        ? ` <a href="api/ohf/file?path=${encodeURIComponent(m.file)}" download title="the file as it was received — download (it is not opened here)">download</a>`
        : m.file ? ' <span class="mut" title="the manager can download it">(kept)</span>' : '';
      const where = `${esc(m.mode)}${m.band ? ` ${esc(m.band)}` : ''}${m.freq ? ` · ${fmtKhz(m.freq / 1000, 1, ' ')}` : ''}${m.snr != null ? ` · ${m.snr > 0 ? '+' : ''}${m.snr} dB` : ''}`;
      return `<div class="ib-msg${m.id > seen ? ' new' : ''}" data-id="${m.id}">` +
        `<div class="ib-head"><span class="ib-t" title="UTC">${t}</span> <b class="ib-call">${esc(m.from || '?')}</b> → <b>${esc(m.to)}</b>` +
        `${m.via ? ` <span class="mut" title="relayed by, or left with, this station">via ${esc(m.via)}</span>` : ''}` +
        ` <span class="mut">${where}</span>${m.kind ? ` <span class="ib-kind">${esc(m.kind)}</span>` : ''}${flags}` +
        `${mgr ? `<button type="button" class="ib-del" title="delete this message" aria-label="delete">${SkTheme.icon('close')}</button>` : ''}</div>` +
        `<div class="ib-text">${esc(m.text)}${file}</div></div>`;
    }).join('') || `<p class="mut">${j.off ? esc(j.why || 'the inbox is off') : 'no message yet'}</p>`;
    if (j.last) {                                    // shown: read here
      localStorage.setItem(INBOX_KEY, String(Math.max(seen, j.last)));
      Inbox.unread = 0;
      Inbox.asked = -1;
      if (status) inboxSync(status.inbox);
    }
  } catch (e) {
    list.innerHTML = `<p class="bad">${esc(e.message || String(e))}</p>`;
  }
}
async function inboxDelete(body) {
  try {
    const r = await fetch('api/inbox', { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body });
    const j = await r.json();
    if (!r.ok) throw new Error(j.error || r.statusText);
    if (status) { status.inbox = j.inbox; inboxSync(j.inbox); }
  } catch (e) {
    $('#ib-sum').textContent = `not deleted: ${e.message || e}`;
    return;
  }
  inboxOpen();
}
on('#inbox-note', 'click', (e) => { e.preventDefault(); inboxOpen(); });
if ($('#ib-close')) $('#ib-close').addEventListener('click', () => $('#inbox').close());
if ($('#ib-list')) $('#ib-list').addEventListener('click', (e) => {
  const b = e.target.closest('.ib-del');
  if (b) inboxDelete(`delete=${b.closest('.ib-msg').dataset.id}`);
});
if ($('#ib-clear')) $('#ib-clear').addEventListener('click', () => {
  if (confirm('Delete every message in the inbox — for everyone, on every page?')) inboxDelete('clear=1');
});
// Settings → Station → Inbox: what it watches now, how many it keeps
function renderInboxState(ib) {
  const box = $('#inbox-state');
  if (!box) return;
  box.innerHTML = !ib ? '<span class="mut">off</span>'
    : ib.off ? `<span class="bad">off</span> — ${esc(ib.why || '')}`
    : `<span class="ok">watching</span> ${esc((ib.calls || []).join(', '))} <small class="mut">· ${fmt(ib.n)} message${ib.n === 1 ? '' : 's'} kept` +
      `${ib.last_from ? ` · the newest from ${esc(ib.last_from)} on ${esc(ib.last_mode || '')}, ${inboxAgo(ib.last_t)}` : ''}</small>`;
}
// the field shows the station's call while it watches that one ([inbox] calls
// blank): the call's base, as the server takes it; saved like that it stays
// blank, so it follows [feed] call when that changes
const inboxBase = () => { const f = $('#settings'); return f && f.elements['feed.call'] ? f.elements['feed.call'].value.trim().toUpperCase().split('-')[0] : ''; };
const inboxList = (v) => String(v || '').toUpperCase().split(/[\s,;]+/).filter(Boolean).join(',');
function inboxPrefill(d) {
  const f = $('#settings'), ic = f && f.elements['inbox.calls'];
  if (!ic || (d.values['inbox.calls'] || '').trim()) return;
  ic.value = inboxBase();
  ic.dataset.auto = ic.value;
}
on('#settings', 'input', (e) => {
  if (e.target.name !== 'feed.call') return;
  const ic = $('#settings').elements['inbox.calls'];
  if (ic && ic.dataset.auto != null && ic.value === ic.dataset.auto) { ic.value = inboxBase(); ic.dataset.auto = ic.value; }
});

// (LADDER_MODES, modeOn, contOn, the heat map and the eyes' menu: ladder.js, shared with the server's page)
let ladPresent = [], ladMm = null;                // the ladder's modes now; a low window's modes menu (ladMmOpen)
// the age the map, the ladder and the heat map show (5, 10, 15 or 30 min)
const ladderAgeS = () => (typeof Dxc === 'undefined' ? 30 : Dxc.age()) * 60;
let status = null;
// app.js runs before the deferred scripts (map.js, charts.js …): what draws with them and may have its data sooner
// — on a slow way to the page — waits for this
const scriptsReady = new Promise((r) => { if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', r, { once: true }); else r(); });
// The antennas on the Red Pitaya's inputs as the user names them ([rp]
// in1_name, in2_name; status.antennas): "IN1 · Beverage NE", or just "IN1";
// a phased band's antenna A is IN1, B is IN2.
const antName = (k) => (status && status.antennas && status.antennas[k]) || '';
const antIn = (k) => (antName(k) ? `IN${k + 1} · ${antName(k)}` : `IN${k + 1}`);
const antAB = (k) => `antenna ${k ? 'B' : 'A'} (${antIn(k)})`;

// the header's CW engine: the default, and any other one with its bands
// ("cw-v3.1 · cw-v4.1 40m 20m") — a band's own engine (cw:v4) is not the default
function engines(d) {
  const other = new Map();
  for (const b of d.bands || []) {
    if (b.cw === false || !b.engine || b.engine === d.engine) continue;
    if (!other.has(b.engine)) other.set(b.engine, []);
    other.get(b.engine).push(b.band);
  }
  return [esc(d.engine || ''), ...[...other].map(([e, bs]) => `${esc(e)} ${bs.map(esc).join(' ')}`)].filter(Boolean).join(' · ');
}
// The time in the top bar (Dan, 2026-12-31), before the receiver: UTC averaged
// from the long-wave time signals (status.json lf_clock; docs/TIMESIGNALS.md
// "The averaged clock"), only while it runs. Never this browser's clock: how far
// that one is comes from the quickest of the last ten answers.
const lfClock = {
  c: null, at: 0, off: 0, asked: [], timer: 0,
  got(c, rtt) {
    this.c = c || null;
    this.at = Date.now();
    if (c) {
      this.asked = [...this.asked, { rtt, off: c.utc_ms + rtt / 2 - this.at }].slice(-10);
      this.off = this.asked.reduce((p, x) => (x.rtt < p.rtt ? x : p)).off;
    } else this.asked = [];
    this.tick();
  },
  tick() {
    clearTimeout(this.timer);
    const el = $('#hdr-clock'), c = Date.now() - this.at < 60000 ? this.c : null;   // no answer for a minute: no clock
    if (el.hidden !== !c) { el.hidden = !c; hdrLines(); }
    if (!c) return;
    const ms = Date.now() + this.off, w = new Date(ms).toUTCString();               // "Thu, 31 Dec 2026 20:27:00 GMT"
    const set = (id, t) => { const e = $(id); if (e.textContent !== t) e.textContent = t; };
    set('#hdr-time', w.slice(17, 25));
    set('#hdr-date', `${w.slice(0, 3)} ${Number(w.slice(5, 7))} ${w.slice(8, 16)}`);
    el.classList.toggle('stale', !!c.hold);
    el.title = c.hold ? 'UTC by the long-wave time signals: none is measured now, the clock goes on by the last of them'
      : 'UTC averaged from the long-wave time signals received here — not this device\'s clock (Time signals)';
    this.timer = setTimeout(() => this.tick(), 1000 - (ms % 1000) + 5);
  },
};
// the strip on two lines (app.css .strip): then no line after the receiver, which ends the first
function hdrLines() {
  const s = $('#hdr-strip');
  s.classList.toggle('two', !$('#hdr-clock').hidden && $('#hdr-stats').offsetTop > $('#radio').offsetTop + 8);
}
addEventListener('resize', () => hdrLines());

// The CPU load in the header: status.json's cpu_pct is the percent of ONE
// core ("724 %" read as a fault) — shown as the share of the whole machine
// where the status carries its CPU count (cpus), else as cores busy. With
// the helper programs' load in it (cpu_helpers_pct, v0.11.2: the FT8, JS8,
// WSPR and JTTY decoders run beside the spotter's own process — Dan,
// 2026-12-05: "CPU 16 %, 87 °C" was that process alone, the helpers another
// 9 cores); the tip says the two apart. worker: a worker's status in the
// hub's table — the same figure of the worker's machine.
function cpuLoad(d, worker = false) {
  if (d.cpu_pct == null) return null;
  const own = d.cpu_pct, help = d.cpu_helpers_pct > 0 ? d.cpu_helpers_pct : 0, all = own + help;
  const cores = (v) => { const t = fmt(v / 100, 1); return `${t} core${t === '1.0' || t === '1' ? '' : 's'}`; };
  // no reading of the helpers: the first seconds, or a worker older than 0.11.2
  const parts = d.cpu_helpers_pct != null
    ? ` — the spotter's own threads ${cores(own)}, its helper decoders (FT8, JS8, WSPR, JTTY, OHF) ${cores(help)} over the last half minute`
    : ' — its own process; the helper decoders (FT8, JS8, WSPR, JTTY, OHF) are not in this figure';
  if (d.cpus > 0) {
    return { text: `${fmt(all / d.cpus)} %`,
             tip: `IonoSpotter's load: ${fmt(all / d.cpus)} % of ${worker ? "the worker's" : "this PC's"} ${d.cpus} CPU${d.cpus === 1 ? '' : 's'} (${cores(all)} busy)${parts}` };
  }
  return { text: `${fmt(all / 100, 1)} cores`,
           tip: `IonoSpotter's load on ${worker ? 'the worker' : 'this PC'}: ${cores(all)} busy${parts}` };
}
// The receiver's state in the header, in plain words: "receiving 8 bands",
// or why it does not (status.json offline.why, as the offline card's).
const RADIO_OFF = { busy: 'receiver busy — another program has it', silent: 'receiver does not answer',
  lost: 'stream lost — reconnecting', search: 'looking for the receiver…', hub: 'waiting for the hub\'s signal' };
function radioShort(d) {
  const n = (d.bands || []).length;
  if (d.streaming && d.hub_joined) return `helping a hub: ${n === 1 ? '1 band' : `${n} bands`}`;
  const rest = ((d.rotation || {}).off || []).length;      // the band rotation: those that rest are not received now
  if (d.streaming) return `receiving ${n - rest === 1 ? '1 band' : `${n - rest} bands`}${rest ? ` of ${n}` : ''}`;
  return (d.offline && RADIO_OFF[d.offline.why]) || 'receiver offline';
}
// A call's country (the map's DXCC), for the readouts' count
const countryOf = (() => {
  const seen = new Map();
  return (call) => {
    if (!seen.has(call)) {
      if (seen.size > 5000) seen.clear();
      const w = typeof SkMap !== 'undefined' && SkMap.locate ? SkMap.locate(call) : null;
      seen.set(call, w ? w.name : '');
    }
    return seen.get(call);
  };
})();
// One sentence of what this page is, for a visitor's first look (Dan,
// 2026-12-05): who runs it, how many bands, which modes — not for a manager
// (Settings is on the page), gone for good on its × (this browser).
const whatIs = { off: (() => { try { return localStorage.getItem('skwhat') === '1'; } catch (e) { return false; } })() };
function renderWhatIs(d, modes) {
  const el = $('#whatis');
  if (!el) return;
  const show = !whatIs.off && !document.getElementById('tab-settings');
  el.hidden = !show;
  if (!show) return;
  const n = (d.bands || []).length;
  const list = modes.length > 1 ? `${modes.slice(0, -1).join(', ')} and ${modes[modes.length - 1]}` : modes[0] || '';
  const html = `<b>IonoSpotter</b>${d.call ? ` at <b>${esc(d.call)}</b>` : ''}${d.locator ? ` (${esc(d.locator)})` : ''}: a receiver that ` +
    `listens to ${n === 1 ? 'one band' : `${n} bands at once`}${list ? ` and decodes ${esc(list)}` : ''} — ` +
    'the map and the list show who it hears right now.';
  if (el.dataset.t !== html) { $('#whatis-text').innerHTML = html; el.dataset.t = html; }
}
on('#whatis-more', 'click', brandCard);            // the logo's card: what it is, whose it is
on('#whatis-close', 'click', () => {
  whatIs.off = true;
  try { localStorage.setItem('skwhat', '1'); } catch (e) { /* private */ }
  $('#whatis').hidden = true;
});
// a link that tunes (#listen=HZ&mode=CW — the IonoSpotter Server's speaker,
// docs/SERVER.md): once, on the first status
let hashTuned = false;
function tuneFromHash() {
  hashTuned = true;
  const m = /^#listen=(\d{5,9})(?:&mode=([A-Za-z0-9]{2,5}))?$/.exec(location.hash);
  if (!m) return;
  history.replaceState(null, '', location.pathname + location.search);
  setTimeout(() => linkTune(Number(m[1]), (m[2] || 'CW').toUpperCase()), 0);
}
// A phased band a worker decodes: its phasing is the worker's (its status
// comes with the hub's) — the waterfall's Φ and Statistics → Phasing read
// status.bands (docs/HUB.md "A phased band on a worker")
function workerPhase(d) {
  const ws = (d.hub && d.hub.workers) || [];
  for (const b of d.bands || []) {
    if (!b.worker || b.phase) continue;
    const w = ws.find((x) => x.name === b.worker);
    const wb = w && w.status && (w.status.bands || []).find((x) => x.band === b.band);
    if (wb && wb.phase) b.phase = wb.phase;
  }
}
// the Workers card: the table of the workers now (renderStatus, every poll),
// shown while any is connected; their machines in time are lines in the CPU,
// temperature and Memory charts (Dan, 2026-12-22: one chart a quantity)
function renderStatus(d) {
  workerPhase(d);
  status = d;
  rotNow(d);                                        // Settings → Bands & modes → Band rotation (the manager's page only)
  shareClients(d);                                  // Settings → Receiver → Share the IQ (the manager's page only)
  if (!hashTuned) tuneFromHash();
  // Fast RX (rx.html): the menu's link and the DX cluster's ⚡ while this viewer may tune one
  { const fx = $('#nav-fastrx'); if (fx) fx.hidden = !d.fastrx; }
  Dxc.setFast(!!d.fastrx);
  // the time signals (timesig.js) while a band decodes them
  { const tn = $('#nav-time'), on = !!(d.timesig && d.timesig.on); if (tn) tn.hidden = !on; if (!on && tab === 'time') show('status'); }
  // the extractors' comparison (extractors.html) while a shadow extractor runs
  { const xl = $('#xc-link'); if (xl) xl.hidden = !(d.extcmp && d.extcmp.modes && d.extcmp.modes.length); }
  $('#call').textContent = d.call || 'IONOSPOTTER';
  $('#version').textContent = d.locator || (d.version ? `v${d.version}` : '');
  renderFeedAddress(d.feed_address);
  inboxSync(d.inbox);                               // [inbox]: the station's messages (the LAN and the manager)
  // the VOACAP prediction (voacap.js; the map's layer, the DX cluster's wheel) and its line in Settings → System
  if (typeof Voacap !== 'undefined') Voacap.setStatus(d.voacap, d.locator);
  const vs = $('#voa-state'), vo = d.voacap;
  if (vs) {
    vs.textContent = !vo ? '' : vo.busy ? `computing: ${vo.done} of ${vo.n} DXCC`
      : vo.on ? `the prediction of ${vo.month}: SSN ${vo.ssn} (${vo.ssn_from === 'config' ? 'set here' : vo.ssn_from === 'builtin' ? 'NOAA SWPC, built in — NOAA not reached' : 'NOAA SWPC'}), made ${new Date(vo.made * 1000).toISOString().slice(0, 16).replace('T', ' ')} UTC${vo.why ? ` — ${vo.why}` : ''}`
      : vo.why || 'off';
  }
  // the CPU load and the temperature go to everyone (status_public; the load
  // since 2026-12-17), the memory and the board's load to the LAN only
  const tC = d.cpu_temp_c != null ? `<b class="temp ${tempClass(d.cpu_temp_c)}" title="the hottest CPU sensor: under 70 °C fine, 70–85 °C warm, 85 °C and more hot">${fmt(d.cpu_temp_c)} °C</b>` : '';
  const cpu = cpuLoad(d);
  const nTel = d.feed_port ? d.feed_clients || 0 : 0;
  $('#hdr-stats').innerHTML = [
    cpu ? `<span title="${esc(cpu.tip)}">CPU <b>${cpu.text}</b>${tC ? ` ${tC}` : ''}</span>` : tC ? `<span>CPU ${tC}</span>` : '',
    // the IQ lost and the CW decoder left the header (Dan, 2026-12-08:
    // Statistics, Details and About have them); OPs = the people on this page
    // now (its windows open, web.c online_note); the version after OPs (Dan,
    // 2026-12-11 — the server's header the same, server-app.js drawHead)
    ...mqttHeader(d.mqtt),
    `<span title="${d.feed_port ? `${fmt(nTel)} client${nTel === 1 ? '' : 's'} on the telnet feed` : 'the telnet feed is off'}">telnet <b>${d.feed_port ? fmt(nTel) : 'off'}</b></span>`,
    d.ops != null ? `<span title="OPs: ${fmt(d.ops)} window${d.ops === 1 ? '' : 's'} of this page open now — the operators and visitors online, this one too">OPs <b>${fmt(d.ops)}</b></span>` : '',
    d.version ? `<span class="hdr-ver" title="${esc(`IonoSpotter ${d.build || d.version}`)}">v${esc(d.version)}</span>` : '',
  ].filter(Boolean).join(HDR_SEP);
  inboxTitle();
  const dot = $('#radio .dot');
  dot.className = `dot ${d.streaming ? 'ok' : 'bad'}`;
  // the receiver in a few words for everyone; the source's own line (its
  // board, streams, clock) in the tip and under Details
  $('#radio-text').textContent = radioShort(d);
  $('#radio').title = d.radio || '';
  hdrLines();
  // a band's modes: its CW at the top level (when it decodes CW), its RTTY in .rtty
  const modes = bandsDecoded(d).flatMap((b) => [
    ...(b.cw !== false ? [{ ...b, mode: 'CW' }] : []),
    ...(b.rtty ? [{ ...b.rtty, band: b.band, centre_hz: b.centre_hz, ksps: b.ksps, mode: 'RTTY',
                    worker: b.worker, waiting: b.waiting, offered: b.offered }] : []),
  ]);
  const spots = modes.reduce((a, b) => a + b.spots, 0);
  const workers = (d.hub && d.hub.workers) || [];
  // beside the map: the bands as a ladder — two stacked bars a band, each
  // mode its part in its colour (the legend in the head, in the bars'
  // order): the spots of the age the map shows (CW, RTTY, FT8, FT4, JS8 from
  // the spots list; WSPR its stations decoded), and how busy the decoders are
  // now (CW and RTTY channel decoders reading a signal; FT8/FT4 and JS8 the
  // senders of the last minute; WSPR the stations of its newest cycle) — then where
  // the band goes: a heatmap of the continents heard. A mode whose eye is
  // shut stays in the bar, grey, and leaves the numbers, the heat map, the
  // map and the DX cluster (one filter: dxc.js keeps it).
  const decoded = bandsDecoded(d);
  const ageS = ladderAgeS(), ageMin = ageS / 60;
  const now = Date.now() / 1000;
  // the band's spots that pass the page's filters (the DX cluster's: call,
  // distance, bearing, dB, speed, country, who made it, the age) — the mode
  // and the band left out show their own way: grey in the bars, a shut eye
  const keepMB = new Set(['mode', 'band']);
  const passes = (s, skip) => typeof Dxc === 'undefined' || Dxc.passes(s, skip);
  const per = (band) => window.spots ? window.spots.list.filter((s) => s.band === band && s.age <= ageS && passes(s, keepMB)) : [];
  // a WSPR station: the same filters, less those of a spot (its dB, speed, source)
  const keepW = new Set(['mode', 'band', 'age', 'db', 'speed', 'src']);
  // WSPR, while its decoder runs; FT8/FT4 while theirs does, each mode with a dial
  const wsprOn = !!(d.wspr && d.wspr.on && d.wspr.decoder);
  const wsprRx = new Map(wsprOn ? (d.wspr.rx || []).map((r) => [r.band, r]) : []);
  if (wsprOn) wsprFetch();
  const ft8On = !!(d.ft8 && d.ft8.on && d.ft8.decoder && (d.ft8.dials || []).length);
  const ft8Rx = new Map(ft8On ? (d.ft8.rx || []).map((r) => [r.band, r]) : []);
  const dialModes = new Set(ft8On ? d.ft8.dials.map((x) => x.mode) : []);
  // JS8 while its decoder runs a dial (every submode in one count)
  const js8On = !!(d.js8 && d.js8.on && d.js8.decoder && (d.js8.dials || []).length);
  const js8Rx = new Map(js8On ? (d.js8.rx || []).map((r) => [r.band, r]) : []);
  // JTTY while its decoder runs a dial: active = the senders of 30 min
  const jtOn = !!(d.jtty && d.jtty.on && d.jtty.decoder && (d.jtty.dials || []).length);
  const jtBand = (band) => (jtOn ? d.jtty.dials.some((x) => x.band === band) : false);
  const jtRecent = (band) => (jtOn ? new Set((d.jtty.recent || []).filter((x) => x.band === band).map((x) => x.call)).size : 0);
  // OHF the same: active = the senders of 30 min
  const ohOn = !!(d.ohf && d.ohf.on && d.ohf.decoder && (d.ohf.dials || []).length);
  const ohBand = (band) => (ohOn ? d.ohf.dials.some((x) => x.band === band) : false);
  const ohRecent = (band) => (ohOn ? new Set((d.ohf.recent || []).filter((x) => x.band === band).map((x) => x.call)).size : 0);
  const present = LADDER_MODES.filter(([m]) => (m === 'CW' ? decoded.some((b) => b.cw !== false)
    : m === 'RTTY' ? decoded.some((b) => b.rtty) : m === 'WSPR' ? wsprOn : m === 'JS8' ? js8On : m === 'JTTY' ? jtOn : m === 'OHF' ? ohOn : dialModes.has(m)));
  renderWhatIs(d, present.map(([m]) => m));
  const wsprSeen = (band) => (wsprOn && wspr.data && wspr.data.stations
    ? wspr.data.stations.filter((x) => x.seen && now - x.seen[band] <= ageS && passes(x, keepW)).length : 0);
  // per band, per mode: [spots, active]; null = the mode does not run there
  const rows = decoded.map((b) => {
    const sp = per(b.band), rt = b.rtty, fr = ft8Rx.get(b.band), jr = js8Rx.get(b.band), wr = wsprRx.get(b.band);
    const n = (m) => sp.filter((x) => x.mode === m).length;
    const v = {
      CW: b.cw !== false ? [n('CW'), b.paused ? 0 : b.active] : null,
      RTTY: rt ? [n('RTTY'), rt.paused ? 0 : rt.active] : null,
      FT8: fr || n('FT8') ? [n('FT8'), fr ? fr.active_ft8 || 0 : 0] : null,
      FT4: fr || n('FT4') ? [n('FT4'), fr ? fr.active_ft4 || 0 : 0] : null,
      JS8: jr || n('JS8') ? [n('JS8'), jr ? jr.active_js8 || 0 : 0] : null,
      WSPR: wr ? [wsprSeen(b.band), wr.active || 0] : null,
      JTTY: jtBand(b.band) || n('JTTY') ? [n('JTTY'), jtRecent(b.band)] : null,
      OHF: ohBand(b.band) || n('OHF') ? [n('OHF'), ohRecent(b.band)] : null,
    };
    return { b, v };
  });
  const total = (v, k) => present.reduce((a, [m]) => a + (v[m] ? v[m][k] : 0), 0);
  const maxSpots = Math.max(1, ...rows.map((r) => total(r.v, 0)));
  const maxAct = Math.max(1, ...rows.map((r) => total(r.v, 1)));
  // the heat map: the modes counted, the bands shown
  // (WSPR's spots — on the map and in the DX cluster since 2026-11-28 — are
  // counted here as its stations, below: not twice)
  const heat = heatByBand(decoded.map((b) => b.band).filter(bandOn), (band) => per(band).filter((x) => x.mode !== 'WSPR' && modeOn(x.mode)),
                          wsprOn && modeOn('WSPR') && wspr.data && wspr.data.stations ? { stations: wspr.data.stations.filter((x) => passes(x, keepW)) } : null, ageS);
  const heatRows = [];
  // the stacked bar and its number (the modes counted); its tip, mode by mode
  const stack = (v, k, max, what, pausedOf) => {
    let counted = 0, all = 0;
    const tip = [], segs = [];
    for (const [m, cls] of present) {
      const x = v[m];
      if (!x) continue;
      const on = modeOn(m), val = x[k], why = pausedOf(m);
      if (on) counted += val;
      all += val;
      tip.push(`${m} ${why ? `OFF ${pausedShort(why)}` : fmt(val)}${on ? '' : ' (left out)'}`);
      if (val) segs.push(`<i class="m-${cls}${on ? '' : ' x'}" style="width:${(100 * val / max).toFixed(1)}%"></i>`);
    }
    const t = esc(`${what}: ${tip.join(' · ') || 'none'}`);
    const of = all !== counted ? `<span class="all">(${fmt(all)})</span>` : '';
    // the active decoders muted, so the spots lead the eye (Dan, 2026-11-27)
    return `<td class="n${k ? ' act' : ' sp'}" title="${t}">${fmt(counted)}${of}</td><td class="bar stack${k ? ' act' : ''}" title="${t}"><span>${segs.join('')}</span></td>`;
  };
  // the head: the columns, and over them the legend — each mode in its
  // colour, in the bars' order, its eye counting it in or out. A mode left
  // out says so under itself, in its own column: "hidden ×", the × (the
  // whole tag) brings it back (v0.11.2 — Dan, 2026-12-05: "filtry (WSPR
  // hidden) a dalsi dej pod wspr s ocickem, at jsou zarovnane"; of three
  // drawn designs he took this one)
  const legend = present.map(([m, cls]) => {
    const on = modeOn(m);
    return `<span class="lg-col"><button type="button" class="lg${on ? '' : ' x'}" data-mode="${m}" aria-pressed="${on}" aria-haspopup="menu" title="${m} ${on
      ? 'counted' : 'left out'} — click: OFF/ON, ONLY ${m}, or ALL the modes (the bands, the heat map, the map and the DX cluster)">${on ? EYE_ON : EYE_OFF}<i class="m-${cls}"></i>${m}</button>` +
      (on ? '' : `<button type="button" class="lg-tag" data-unchip="mode:${m}" aria-label="${m} is hidden: show it again" ` +
        `title="${m} is left out of the map, the bands' counts and the DX cluster — click brings it back">hidden<b>×</b></button>`) + '</span>';
  }).join('');
  const anyModeOff = present.some(([m]) => !modeOn(m));
  // a low window's bands' column (Dan, 2026-12-22: "v prostřednim sloupci se lámou při zúžení módy … jako v
  // mapě"): the legend one button, its menu a mode a line — the swatches in the bars' order, a mode left out
  // grey, "N hidden" after them; the menu (ladMmOpen) lives in the body, so the ladder's redraw leaves it be
  ladPresent = present;
  const nOff = present.filter(([m]) => !modeOn(m)).length;
  const mm = present.length ? `<button type="button" class="lad-mm" aria-haspopup="menu" aria-expanded="${!!ladMm}" title="the modes counted: ${
    esc(present.map(([m]) => `${m}${modeOn(m) ? '' : ' (left out)'}`).join(', '))} — click: each mode ON/OFF, ONLY one, or ALL (the bands, the heat map, the map and the DX cluster)">${EYE_ON}modes` +
    `<span class="mm-sw">${present.map(([m, cls]) => `<i class="m-${cls}${modeOn(m) ? '' : ' x'}"></i>`).join('')}</span>` +
    (nOff ? `<span class="mm-off">${nOff} hidden</span>` : '') + '</button>' : '';
  const nCols = 2 + 4 + CONT.length + 2 + 1 + 1;
  // What else is filtered now, in words, beside the legend (Dan, 2026-12-05:
  // a first look leaves FT8, FT4 and WSPR out, and an eye or a column filter
  // can empty the page without saying why): a chip a restriction, its ×
  // lifts just that one; at their end every filter of the page off at once
  // (Dan, 2026-11-30: the modes, the bands, the continents, the age, the DX
  // cluster's columns). Nothing filtered = nothing there. The legend's own
  // modes say "hidden" under themselves; a chip names only a mode the legend
  // has not — one this spotter does not decode, but its spots carry (a peer's).
  const chipModes = [...new Set(window.spots ? window.spots.list.map((x) => x.mode) : [])].filter((m) => !present.some(([p]) => p === m));
  const chipList = typeof Dxc !== 'undefined' && Dxc.chips ? Dxc.chips(chipModes, true) : [];
  const chips = chipList.length || anyModeOff ? filterChips(chipList, anyModeOff ? 'also' : 'filtered') : '';
  $('#ladder').innerHTML =
    `<tr class="head-row legend-row"><th colspan="2"></th><th colspan="${nCols - 2}" class="l"><div class="lad-top"><div class="lad-legend">${legend}</div>${mm}${chips}</div></th></tr>` +
    '<tr class="head-row"><th title="on the map"></th><th class="l">band</th>' +
    `<th colspan="2" class="l" title="the spots of the last ${ageMin} min, mode by mode (WSPR: its stations decoded) — the age is the map's">spots ${ageMin} min</th>` +
    '<th colspan="2" class="l act" title="now: CW and RTTY channel decoders reading a signal, FT8/FT4 and JS8 the senders of the last minute, WSPR the stations of its newest cycle">active decoders</th>' +
    '<th class="hm-pad"></th>' + CONT.map((c) => {
      const on = contOn(c);
      return `<th class="hm${on ? '' : ' x'}"><button type="button" data-cont="${c}" aria-pressed="${on}" aria-haspopup="menu" title="${CONT_NAME[c]}: ${on
        ? `the stations heard on the band in the last ${ageMin} min — the modes counted, each call once` : 'left out'}. ` +
        `Click: OFF/ON, ONLY ${CONT_NAME[c]}, or ALL the continents (the bands, the heat map, the map and the DX cluster)">${on ? EYE_ON : EYE_OFF}<span>${c}</span></button></th>`;
    }).join('') + '<th class="hm-pad"></th>' +
    '<th class="pc-h" title="conditions: the band\'s last opening against its own last 30 — each mode ranked on its own, then averaged. A day band\'s opening ends an hour after sunset, a night band\'s (160–30 m) an hour after sunrise. Click: the trend">cond.</th>' +
    '<th class="l" title="what the band does besides decoding: a worker decodes it, the thermal guard tests it, a mode is paused">status</th></tr>' +
    ladderOrder(rows.map((r) => r.b)).map((b) => {
    const { v } = rows.find((r) => r.b === b);
    // the thermal guard testing this paused band in place of the quietest one
    const pr = d.thermal && d.thermal.probe && d.thermal.probe.band === b.band ? d.thermal.probe : null;
    const cwOn = b.cw !== false, rt = b.rtty;
    const col = typeof SkMap !== 'undefined' ? SkMap.bandColor(b.band) : '';   // the band's own colour
    const pausedOf = (m) => (m === 'CW' ? (cwOn && b.paused) || null : m === 'RTTY' ? (rt && rt.paused) || null : null);
    const off = !bandOn(b.band);
    // a band with every mode paused is grey all along its row — its spots are from before the pause
    const allOff = (cwOn || !!rt) && (!cwOn || !!b.paused) && (!rt || !!rt.paused);
    const trCls = [off ? 'off-map' : '', allOff ? 'paused' : ''].filter(Boolean).join(' ');
    // the status: a worker, the thermal guard's test, a mode paused by the
    // guards (adaptive RTTY's pause is every band's: the readouts say it)
    const st = [];
    if (b.worker) st.push(`${b.waiting ? 'waiting for ' : 'on '}${esc(b.worker)}`);
    if (b.phase && b.phase.b_missing) {
      st.push(`<span class="off-hot" title="phased, but ${esc(antIn(1))} does not come — another program holds IP B (Settings → Bands & modes: both antennas Φ keeps both antennas on IP A); the band decodes ${esc(antIn(0))} alone">Φ off · IN2 missing</span>`);
    } else if (b.phase && b.phase.mode) {
      // the phasing mode now, quietly (Dan, 2026-12-04: "nevýrazným textem,
      // např. ΦMRC"), and what it gives over the better antenna, measured on
      // the stations' own keying; changed in the waterfall = a star, back to
      // the preset once nobody watches the band there; the watchdog's hold
      const PH = { auto: 'Auto', mrc: 'MRC', mvdr: 'MVDR', fixed: 'Fixed', a: 'A', b: 'B' };
      const PHT = { auto: 'Auto: the two antennas added for the most signal, a null only where a steady interferer sits',
        mrc: 'MRC: the two antennas added for the most signal', mvdr: 'MVDR: the station kept, interference nulled',
        fixed: 'Fixed: one weight for the whole band', a: `${antIn(0)} alone, unphased`, b: `${antIn(1)} alone, unphased` };
      const p = b.phase, m = p.mode, one = m === 'a' || m === 'b', wd = p.watchdog;
      const sg = (x) => (x == null ? '—' : `${x > 0 ? '+' : x < 0 ? '−' : ''}${Math.abs(x).toFixed(1)}`);
      if (wd) {
        st.push(`<span class="warn" title="${esc(`the phasing watchdog: over 10 min of stations the combination measured ${sg(wd.gain_db)} dB against the better antenna — `
          + `${b.band} runs on ${antIn(wd.ant === 'b' ? 1 : 0)} alone until ${new Date(wd.until * 1000).toISOString().slice(11, 16)} UTC, then phased again `
          + `(${PH[p.preset] || p.preset})`)}">Φ → ${esc(antIn(wd.ant === 'b' ? 1 : 0))} alone</span>`);
      } else {
        const has = !one && p.meas_db != null && p.meas_n >= 3;
        const cls = has && p.meas_db >= 0.5 ? 'good' : has && p.meas_db <= -0.5 ? 'bad' : '';
        const tip = `phasing: ${PHT[m] || m}` + (p.live
          ? ` — changed in the waterfall; back to ${PH[p.preset] || p.preset} 15 s after nobody watches ${b.band} there`
          : ' (set in Settings → Bands & modes)')
          + (has ? `\nmeasured on ${p.meas_n} stations now: ${sg(p.meas_db)} dB over the better antenna (${sg(p.meas_a_db)} over ${antIn(0)}, ${sg(p.meas_b_db)} over ${antIn(1)})`
            : one ? '' : '\nno station measured now')
          + (!one && p.ref_b != null ? `\nwhere no station is held, and for the digital modes: ${p.ref_b >= 0.5 ? antIn(1) : antIn(0)}` : '');
        st.push(`<span class="ph-mode" title="${esc(tip)}">Φ${PH[m] || esc(m)}${p.live ? '*' : ''}${has ? ` <b class="${cls}">${sg(p.meas_db)} dB</b>` : ''}</span>`);
      }
    }
    if (pr) {
      st.push(`<span class="off-hot" title="paused by the thermal guard; on for ${d.thermal.probe_min} min in place of ` +
        `${esc(pr.vs)} (the band with the fewest spots${pr.vs_rate != null ? `, ${fmt(pr.vs_rate, 1)} a minute` : ''}) until ` +
        `${hmUtc(pr.until)} UTC — with at least 2 spots and more a minute than ${esc(pr.vs)} it stays on, else it is paused again">` +
        `thermal test till ${hmUtc(pr.until)} · ${fmt(pr.spots)} spot${pr.spots === 1 ? '' : 's'}</span>`);
    }
    const rests = [pausedOf('CW'), pausedOf('RTTY')].includes('rotation');     // the whole band: said once
    if (rests) st.push(`<span class="mut" title="${esc(pausedText('rotation'))}">rests (rotation)</span>`);
    for (const [m, why] of rests ? [] : [['CW', pausedOf('CW')], ['RTTY', pausedOf('RTTY')]]) {
      if (why && why !== 'rtty-adaptive' && !pr) {
        st.push(`<span class="${offClass(why)}" title="${esc(pausedText(why))}">${m} off ${esc(pausedShort(why))}</span>`);
      }
    }
    return `<tr${trCls ? ` class="${trCls}"` : ''}><td class="eye"><button type="button" data-band="${esc(b.band)}" ` +
      `title="${esc(b.band)} ${off ? 'left out' : 'shown'} — click: OFF/ON, ONLY ${esc(b.band)}, or ALL the bands (the map, the DX cluster, the heat map)" ` +
      `aria-pressed="${off ? 'false' : 'true'}" aria-haspopup="menu">${off ? EYE_OFF : EYE_ON}</button></td>` +
      `<td class="b" style="color:${col}">${esc(b.band)}</td>` +
      stack(v, 0, maxSpots, `spots in ${ageMin} min`, () => null) +
      stack(v, 1, maxAct, 'active now', pausedOf) +
      '<td class="hm-pad"></td>' + heatCells(heat.get(b.band), heatRows, allOff, ageMin) + '<td class="hm-pad"></td>' +
      propCell(b.band, ((d.bands || []).find((x) => x.band === b.band) || {}).prop) +
      `<td class="w mut">${st.join(' · ')}</td></tr>`;
  }).join('');
  ladderHeat.rows = heatRows;
  drawLadderHeat();
  if (ladMm) { ladMmFill(); ladMmPlace(); }        // a low window's modes menu: the modes as they are now
  $('#wspr-link').hidden = !wsprOn;
  // [feed] pskreporter on: the spotter's own reports on PSK Reporter's map —
  // its call, the azimuthal map centred on its square, framed as Dan's link
  // (2026-12-02) frames JO60: the view 27° south and 20° east of the station
  const pk = d.pskreporter, pkOn = !!(pk && pk.on && pk.call);
  if (pkOn) {
    const ll = typeof SkMap !== 'undefined' && SkMap.locToLL ? SkMap.locToLL(pk.locator) : null;
    const q = [`callsign=${encodeURIComponent(pk.call)}`, 'txrx=rx', 'hideunrec=1', 'hidelight=1', 'showsnr=1',
      'monitorfreq=1', 'showlines=1'];
    if (ll) {
      q.push(`azcenter=${encodeURIComponent(String(pk.locator).toLowerCase())}`);
      q.push(`mapCenter=${Math.min(45, Math.max(-45, ll.lat - 27.44)).toFixed(4)},${(((ll.lon + 20.1 + 540) % 360) - 180).toFixed(4)},2.31`);
    }
    $('#pskr-href').href = `https://pskreporter.info/pskmap#preset&${q.join('&')}`;
    $('#pskr-href').title = `PSK Reporter: what ${pk.call} reported (receive side), live`;
  }
  $('#pskr-link').hidden = !pkOn;
  // spots going to the RBN (an RBN Aggregator logged in on the [rbn] port,
  // status.json rbn.call = its call, the one the RBN shows them under): the
  // RBN's page of that spotter, the last 10 hours — Dan's link (2026-12-20)
  const rb = d.rbn, rbOn = !!(rb && rb.call);
  if (rbOn) {
    $('#rbn-href').href = 'https://beta.reversebeacon.net/main.php?max_age=10,hours&rows=100' +
      `&spotter_call=${encodeURIComponent(rb.call)}&hide=distance_mi,grid,type,speed,time`;
    $('#rbn-href').title = `the Reverse Beacon Network: the spots of ${rb.call}, the last 10 hours`;
  }
  $('#rbn-link').hidden = !rbOn;
  // the igate (igate.h): its call on aprs.fi; SondeHub's map while balloons go there
  const ag = d.aprsis, agOn = !!(ag && ag.call && ag.state !== 'off');
  if (agOn) {
    $('#aprs-href').href = `https://aprs.fi/info/a/${encodeURIComponent(ag.call)}`;
    $('#aprs-href').title = `aprs.fi: ${ag.call}, the igate — what it heard is under "Stations heard"`;
  }
  $('#aprs-link').hidden = !agOn;
  const shOn = !!(d.sondehub && d.sondehub.state !== 'off' && (d.sondehub.sent || 0) > 0);
  $('#sh-link').hidden = !shOn;
  const odOn = !!(d.ohfd_org && d.ohfd_org.state === 'online');   // the OHFD Skimmer Directory lists it now
  $('#ohfd-link').hidden = !odOn;
  // Settings → Spots out → RBN: each FT8/FT4 dial's port (an FT# source each)
  { const fd = $('#rbn-ft-dials'), ds = rb && rb.ft && rb.ft.dials;
    if (fd) {
      fd.hidden = !(ds && ds.length);
      if (ds && ds.length) {
        fd.innerHTML = 'Now: ' + ds.map((x) => `${esc(x.band)} ${esc(x.mode)} ${fmtKhz(x.dial / 1e3)} → <b>${x.port || '–'}</b>` +
          (x.port >= 2237 && x.port <= 2247 ? ` <small>(source ${x.port - 2226})</small>` : '')).join(' · ') +
          ` — ${fmt(rb.ft.sent)} sent${rb.ft.failed ? `, ${fmt(rb.ft.failed)} not (no Aggregator logged in, or the queue full or a send refused)` : ''}`;
      }
    }
  }
  $('#map-links').hidden = !wsprOn && !pkOn && !rbOn && !agOn && !shOn && !odOn;
  const sumDec = (f) => decoded.reduce((a, b) => a + (f(b) || 0), 0);
  const ro = (k, v, tip) => `<span${tip ? ` title="${esc(tip)}"` : ''}>${k} <b>${v}</b></span>`;
  const anyRtty = decoded.some((b) => b.rtty);
  const inAge = rows.reduce((a, r) => a + (!bandOn(r.b.band) ? 0 : present.reduce((x, [m]) => x + (m !== 'WSPR' && modeOn(m) && r.v[m] ? r.v[m][0] : 0), 0)), 0);
  // Under the bands, what a visitor reads (Dan, 2026-12-05): the spots of the
  // age shown, the stations and the countries heard in it — what the page's
  // filters leave, as the map and the DX cluster — and a guard only while it
  // holds something off (it is why a band is grey). The engine room's numbers
  // (decoders, packets, MASTER.SCP, the counts since the start, the telnet
  // feed, the RBN port) are the owner's: under Details, below.
  const heard = window.spots ? window.spots.list.filter((x) => x.age <= ageS && passes(x)) : [];
  const nCalls = new Set(heard.map((x) => x.call)).size;
  const nCountries = new Set(heard.map((x) => countryOf(x.call)).filter(Boolean)).size;
  const th = d.thermal, thActs = !!th && (th.state === 'hot' || (th.shed || []).length > 0);
  $('#readouts').innerHTML = [
    ro(`spots in ${ageMin} min`, fmt(inAge), `the spots of the last ${ageMin} min the filters leave — the modes and bands counted`),
    ro('stations', fmt(nCalls), `the different calls heard in the last ${ageMin} min — the dots on the map`),
    ro('countries', fmt(nCountries), `the DXCC countries those stations are in`),
    ...(d.rtty_adaptive ? [ro('adaptive RTTY', rttyAdaptiveText(d.rtty_adaptive))] : []),
    ...(thActs ? [ro('thermal guard', thermalText(th))] : []),
  ].join('');
  const engineRoom =
    `<dt>receiver</dt><dd>${esc(d.radio || '')}</dd>` +
    `<dt>decoders now</dt><dd>${fmt(sumDec((b) => (b.cw !== false ? b.decoders : 0)))} CW` +
      `${anyRtty ? ` · ${fmt(sumDec((b) => (b.rtty ? b.rtty.decoders : 0)))} RTTY` : ''}</dd>` +
    `<dt>since the start</dt><dd>${uptime(d.uptime_s)} ago · ${fmt(spots)} spots` +
      `${d.feed_port ? ` · ${fmt(d.feed_lines)} telnet lines out` : ''}</dd>` +
    (d.feed_port ? `<dt>telnet now</dt><dd>${fmt(d.feed_clients)} client${d.feed_clients === 1 ? '' : 's'} on :${d.feed_port}</dd>` : '') +
    (d.muted ? `<dt>sent out</dt><dd>nothing — ${esc(d.muted)}</dd>` : '') +
    (d.rbn ? `<dt>RBN now</dt><dd>${fmt(d.rbn.clients)} on :${d.rbn.port} · ${fmt(d.rbn.lines)} sent since the start${d.rbn.delay_s ? ` · held ${d.rbn.delay_s} s` : ''}` +
      // FT8/FT4 to the Aggregator's FT# tab (WSJT-X's UDP): messages sent, not delivered
      `${d.rbn.ft ? ` · FT8/FT4 ${fmt(d.rbn.ft.sent)} messages to its FT# tab (UDP ${d.rbn.ft.port} and up, a dial a port)${d.rbn.ft.failed ? `, ${fmt(d.rbn.ft.failed)} not sent — no Aggregator logged in, or the queue full or a send refused` : ''}` : ''}</dd>` : '') +
    (d.packets_per_s != null ? `<dt>packets</dt><dd>${fmt(d.packets_per_s)}/s</dd>` : '') +
    (d.dict_calls != null ? `<dt>MASTER.SCP</dt><dd>${fmt(d.dict_calls)} calls</dd>` : '') +
    (th ? `<dt>thermal guard</dt><dd>${thermalText(th)}</dd>` : '');

  const since = sinceStart(d);
  const head = '<tr><th>band</th><th class="l">mode</th><th>centre kHz</th><th>engine</th><th>decoders</th><th>active</th><th>stations</th>'
    + `<th title="spots ${esc(since)} (a restart counts from 0; Statistics keeps them over time)">spots<br><small class="mut">${esc(since)}</small></th>`
    + `<th title="drops ${esc(since)}">drops<br><small class="mut">${esc(since)}</small></th><th>kS/s</th></tr>`;
  // a band that asks for DeepCW and runs v3 (no model or no runtime) says so
  const dc = d.deepcw || {};
  const engineCell = (b) => b.worker && b.offered && b.waiting
    ? '<td class="mut" title="offered to any helper on the LAN (decoded by: auto) — a spotter that finds the Red Pitaya busy joins for it">offered · waiting for a helper</td>'
    : b.worker
    ? `<td class="${b.waiting ? 'bad' : ''}" title="decoded by the ${b.offered ? 'helper' : 'worker'} ${esc(b.worker)}">` +
      `${b.waiting ? 'waiting for' : `${esc(b.engine)} · on`} <b>${esc(b.worker)}</b></td>`
    : b.mode === 'CW' && b.engine_wanted === 'deepcw' && b.engine !== 'deepcw'
    ? `<td class="bad" title="DeepCW v1 not available: ${esc(dc.fallback || '')}">${esc(b.engine)} · DeepCW v1 not available</td>`
    : b.mode === 'CW' && b.engine_wanted === 'v4' && !String(b.engine || '').startsWith('cw-v4')
    ? `<td class="bad" title="CW v4 not available: ${esc((d.v4 && d.v4.error) || '')}">${esc(b.engine)} · v4 not available</td>`
    : b.paused
    ? `<td class="${offClass(b.paused)}" title="${esc(pausedText(b.paused))}">${esc(b.engine || d.engine)} · OFF ${esc(pausedShort(b.paused))}</td>`
    : `<td>${esc(b.engine || d.engine)}</td>`;
  // a paused mode decodes nothing now: OFF over its live counters (its spots
  // and drops since the start stay — they happened)
  const live = (b, v) => b.paused ? `<td class="${offClass(b.paused)}" title="${esc(pausedText(b.paused))}">OFF</td>` : `<td>${fmt(v)}</td>`;
  // the decoders and, past one, the threads their channels share ([decode] engine_threads)
  const decCell = (b) => b.paused || !(b.threads > 1) ? live(b, b.decoders)
    : `<td title="its channels on ${b.threads} threads ([decode] engine_threads)">${fmt(b.decoders)} <small>×${b.threads}</small></td>`;
  $('#bands').innerHTML = head + ladderOrder(modes).map((b) =>
    `<tr><td>${esc(b.band)}</td><td class="l">${b.mode}</td><td>${fmtKhz(b.centre_hz / 1000, 1)}</td>${engineCell(b)}` +
    `${decCell(b)}${live(b, b.active)}${live(b, b.stations)}` +
    `<td>${fmt(b.spots)}</td><td>${fmt(b.drops)}</td><td>${fmt(b.ksps)}</td></tr>`).join('');

  // Statistics → Workers (the table left Status: Dan, 2026-12-17)
  $('#card-workers').hidden = !workers.length;
  if (workers.length) {
    // the cluster (docs/HUB.md): each worker's own status comes up its link
    // every 10 s — its machine read here, no page of its own needed
    const shipped = (d.datalog && d.datalog.workers) || {};
    const wcell = (w) => {
      const s = w.status;
      if (!s) return '<td>–</td><td>–</td><td>–</td><td>–</td>';
      const other = d.build && s.build && s.build !== d.build;
      // following this hub's version (2026-12-19, [update] follow_hub): its
      // updater's word on it — downloading, not installed: why …
      const fol = s.follow && s.follow.to ? s.follow : null;
      const ver = `<td class="${other ? 'warm' : ''}" title="${esc(fol
        ? `IonoSpotter ${s.build || s.version} → ${fol.to}, this hub's: ${fol.note || 'following it'}`
        : other
          ? `IonoSpotter ${s.build} — not this hub's ${d.build}: a worker installs the hub's release as soon as it sees it (Settings → System → Updates: workers follow this PC's version), else it updates at its hour, or by hand`
          : `IonoSpotter ${s.build || s.version}`)}">${esc(s.version || '–')}${fol ? ` → ${esc(fol.to)}` : ''}</td>`;
      const temp = s.cpu_temp_c != null
        ? `<td title="the worker's hottest CPU sensor: under 70 °C fine, 70–85 °C warm, 85 °C and more hot${s.thermal && s.thermal.paused && s.thermal.paused.length ? ` — its thermal guard pauses ${esc(s.thermal.paused.join(', '))}` : ''}"><b class="temp ${tempClass(s.cpu_temp_c)}">${fmt(s.cpu_temp_c)} °C</b></td>`
        : '<td class="mut" title="the worker reads no CPU sensor">–</td>';
      const up = `<td title="since the worker's start">${s.uptime_s != null ? uptime(s.uptime_s) : '–'}</td>`;
      const lost = `<td class="${s.lost_pct > 0.1 ? 'bad' : ''}" title="the IQ the worker missed of what this hub sent (sequence gaps), % since its start">${s.lost_pct != null ? fmt(s.lost_pct, 2) + ' %' : '–'}</td>`;
      return ver + temp + up + lost;
    };
    const dlCell = (w) => {
      const x = shipped[w.name];
      return x ? `<td title="[datalog]: what ${esc(w.name)} shipped of its session into this hub's ${esc(d.datalog.dir || '')}/../workers/${esc(w.name)}/${x.refused ? ` — ${fmt(x.refused)} lines refused (the log says why)` : ''}" class="${x.refused ? 'warm' : ''}">${fmt(x.bytes / 1e6, 1)} MB</td>` : '<td>–</td>';
    };
    const hasDl = Object.keys(shipped).length > 0;
    $('#workers').innerHTML = '<tr><th>worker</th><th class="l">address</th><th class="l">bands</th><th>Mb/s</th>' +
      '<th>dropped</th><th>spots in</th><th>CPU</th><th>version</th><th>CPU °C</th><th>up</th><th>IQ lost</th>' +
      (hasDl ? '<th>datalog</th>' : '') + '<th></th></tr>' + workers.map((w) =>
        `<tr><td>${esc(w.name)}${w.auto ? ' <small class="mut" title="joined by itself: the Red Pitaya was busy, this hub offered bands">helper</small>' : ''}</td>` +
        `<td class="l">${esc(w.addr)}</td><td class="l">${w.assigned
          ? esc(w.bands.map((i) => d.bands[i] ? d.bands[i].band : `#${i}`).join(', '))
          : w.auto ? '<span class="mut">no offered band free</span>'
          : '<span class="mut">none assigned — Settings → Bands & modes → decoded by</span>'}</td>` +
        `<td>${fmt(w.mbps, 1)}</td><td class="${w.dropped ? 'bad' : ''}">${fmt(w.dropped)}</td><td>${fmt(w.spots)}</td>` +
        `${((c) => c ? `<td title="${esc(c.tip)}">${c.text}</td>` : '<td>–</td>')(w.status && cpuLoad(w.status, true))}` +
        wcell(w) + (hasDl ? dlCell(w) : '') +
        `<td>${$('#log') ? `<a href="#" class="wlog" data-worker="${esc(w.name)}" title="the worker's log, here (Settings → Log)">log</a>` : ''}</td></tr>`).join('');
  }
  const peers = d.peers || [];
  $('#card-peers').hidden = !peers.length;   // Statistics → Peers (Dan, 2026-12-17)
  if (peers.length) {
    $('#peers').innerHTML = '<tr><th>feed</th><th class="l">state</th><th>CQ spots in</th><th>lines</th></tr>' +
      peers.map((p) => `<tr><td>${esc(p.host)}</td><td class="l ${p.connected ? 'ok' : 'bad'}">${esc(p.state)}</td>` +
        `<td>${fmt(p.spots)}</td><td>${fmt(p.lines)}</td></tr>`).join('') +
      `<tr><td colspan="4" class="mut">${fmt(d.external_dups)} of their spots dropped as duplicates of what the feed sent already</td></tr>`;
  }

  const p = d.feed_policy;
  const sw = Object.entries(d.switches || {});
  $('#policy').innerHTML = '<dl class="kv">' + engineRoom +
    `<dt>feed policy</dt><dd>score ≥ ${fmt(p.min_score, 2)}, read ${p.min_hearings}×, settle ${fmt(p.settle_s)} s ` +
    `(unknown calls ${fmt(p.settle_nodict_s)} s), fresh ${fmt(p.fresh_s)} s, fold ${fmt(p.fold_s)} s — ${fmt(p.folded)} folded` +
    `${d.bands.some((b) => b.rtty) ? `; RTTY ${d.feed_rtty ? 'on the feed too' : 'kept off the feed'}` : ''}</dd>` +
    (d.bands.some((b) => b.rtty && b.cw !== false)
      ? `<dt>CW on RTTY</dt><dd>${d.suppress_cw_on_rtty
        ? `kept off the RTTY stations copied now (${fmt(d.bands.reduce((a, b) => a + (b.rtty ? b.rtty.pairs : 0), 0))}) — ` +
          `${fmt(d.bands.reduce((a, b) => a + (b.rtty_suppressed || 0), 0))} CW decodes dropped`
        : `decoded as anywhere else (${fmt(d.bands.reduce((a, b) => a + (b.rtty ? b.rtty.pairs : 0), 0))} RTTY stations copied now)`}</dd>`
      : '') +
    // the station's PTT (POST /api/ptt, S53ZO's PR #1): only once it has been used
    (d.ptt && (d.ptt.n || d.ptt.tx)
      ? `<dt>station PTT</dt><dd>${d.ptt.tx ? `<b>transmitting</b> — ${fmt(d.ptt.holding)} of ${fmt(d.ptt.of)} CW/RTTY decoders held · ` : ''}` +
        `${fmt(d.ptt.n)} over${d.ptt.n === 1 ? '' : 's'} since the start` +
        `${d.ptt.last ? `, the last at ${new Date(d.ptt.last * 1000).toISOString().slice(11, 19)} UTC` : ''}` +
        `${d.ptt.via === 'hub' ? ' (the hub\'s PTT)' : d.ptt.via === 'http' ? ' (POST /api/ptt)' : ''}</dd>`
      : '') +
    // the shared IQ ([share], p1share.c): only while it is on (the LAN's status.json)
    (d.share
      ? `<dt>shared IQ</dt><dd>${d.share.disabled ? `off — ${esc(d.share.disabled)}`
        : `UDP ${esc(String(d.share.port))} as a Red Pitaya · ${fmt((d.share.bands || []).length)} band${(d.share.bands || []).length === 1 ? '' : 's'} · ` +
          `${fmt((d.share.clients || []).length)} of ${fmt(d.share.clients_max)} programs` +
          `${(d.share.clients || []).length ? ` (${fmt(d.share.clients.reduce((a, c) => a + (c.mbps || 0), 0), 1)} Mb/s)` : ''}` +
          `${d.share.refused ? ` · ${fmt(d.share.refused)} start${d.share.refused === 1 ? '' : 's'} not taken` : ''}` +
          `${d.share.load >= 0.005 ? ` · its thread ${fmt(100 * d.share.load, 1)} % of a core` : ''}`}</dd>`
      : '') +
    `<dt>switches</dt><dd>${sw.length ? sw.map(([k, v]) => `${esc(k)}=${esc(v)}`).join('<br>') : 'none'}</dd>` +
    '</dl>';
  $('#updated').textContent = `updated ${d.time}`;

  // the UDP receive buffer (net.core.rmem_max): this PC's users only — the
  // public status carries null; a Red Pitaya's streams want 16 MB
  const rw = $('#rmem-warn');
  const rlow = Number.isFinite(d.rmem_max) && d.rmem_max >= 0 && d.rmem_min && d.rmem_max < d.rmem_min;
  rw.hidden = !rlow;
  if (rlow) {
    rw.innerHTML = `<b class="bad">The UDP buffer is too small for the Red Pitaya</b> — the kernel lets a program buffer ` +
      `${Math.round(d.rmem_max / 1024)} kB (net.core.rmem_max), its streams want ${d.rmem_want >> 20} MB: a short hiccup ` +
      `of this PC loses IQ. Run once as root (it holds at every boot), then restart IonoSpotter:` +
      `<br><code>${esc(d.rmem_command || '')}</code>`;
  }

  const fb = d.bands.filter((b) => b.cw !== false && b.engine_wanted === 'deepcw' && b.engine !== 'deepcw');
  const warn = $('#dcw-warn');
  warn.hidden = !fb.length;
  if (fb.length) {
    warn.innerHTML = `<b class="bad">DeepCW v1 not available</b> — ${fb.map((b) => esc(b.band)).join(', ')} ` +
      `${fb.length === 1 ? 'runs' : 'run'} the v3 decoder instead: ${esc(dc.fallback || '')}. ` +
      (dc.model_ok ? 'The model is in place now — a restart puts it to work.'
                   : 'The model is fetched on this PC with <code>ionospotter --fetch-deepcw-model</code>.');
  }
  renderDcw(dc);
  renderV4(d.v4);
  renderArchive(d.archive);
  renderUplink(d.uplink);
  renderDb(d.db);
  renderDatalog(d.datalog);
  renderMqtt(d.mqtt);
  renderNtp(d.ntp, d.ntp_grant);
  renderIgate(d.aprsis, d.sondehub);
  renderOhfd(d.ohfd_org);
  if (tab === 'stats') { renderStatsSummary(); renderPassedOn(); }
  window.dispatchEvent(new CustomEvent('sk-status'));   // dbsearch.js: the counts beside the search
}

// The spot database (Settings → System): what it holds, where, the writer.
function renderDb(db) {
  const box = $('#db-state');
  if (!box) return;
  const mb = (n) => (n == null ? '–' : `${fmt(n / 1e6, 1)} MB`);
  box.innerHTML = !db ? '<span class="mut">off</span>'
    : db.path === undefined ? `<span class="bad">${esc(db.error || 'not open')}</span>`
    : `<span class="${db.error ? 'bad' : 'ok'}">${db.error ? 'not writing' : 'writing'}</span> <span class="mut">${esc(db.path)}</span>` +
      `<small class="mut"> · ${fmt(db.spots)} spots, ${fmt(db.calls)} calls · ${mb(db.bytes)}` +
      `${db.analysis_bytes ? ` + analysis ${mb(db.analysis_bytes)}` : ''}${db.waiting ? ` · ${fmt(db.waiting)} waiting` : ''}` +
      `${db.search ? '' : ' · <span class="bad">the search helper is missing</span>'}</small>` +
      (db.error ? `<div class="bad">${esc(db.error)}</div>` : '');
}

// Data for development (Settings → System): the disk under it, held or not, deleted.
function renderDatalog(dl) {
  const box = $('#dl-state');
  if (!box) return;
  const k = dl && dl.disk;
  if (!k) { box.innerHTML = dl ? '' : '<span class="mut">off</span>'; return; }
  const pct = k.pct == null ? '–' : `${fmt(k.pct, 1)} %`;
  const since = k.held_since ? new Date(k.held_since * 1000).toISOString().slice(0, 16).replace('T', ' ') + ' UTC' : '';
  box.innerHTML = (k.held
    ? `<span class="bad">not keeping</span> — the disk is ${pct} full${since ? ` (since ${since})` : ''}; again under ${fmt(k.limit - 2)} %`
    : `<span class="ok">keeping</span> <span class="mut">${esc(dl.dir || '')}</span>`) +
    `<small class="mut"> · the disk ${pct} of ${fmt(k.limit)} %` +
    `${k.deleted ? ` · ${fmt(k.deleted)} old ${k.deleted === 1 ? 'directory' : 'directories'} deleted (${fmt(k.deleted_bytes / 1e9, 1)} GB)` : ''}</small>`;
}

// The IonoSpotter Server (Settings → Spots out): the connection, what went.
function renderUplink(u) {
  const el = $('#server-state');
  if (!el) return;
  if (!u || !u.on) { el.innerHTML = u && u.why ? `<br>Now: <span class="warn">off</span> — ${esc(u.why)}` : ''; return; }
  const since = u.since ? new Date(u.since * 1000).toISOString().slice(11, 16) + ' UTC' : '';
  const st = u.state === 'connected' ? `<span class="ok">connected${u.server ? ` to ${esc(u.server)}` : ''}</span>`
    : u.state === 'refused' ? `<span class="bad">refused${u.why ? `: ${esc(u.why)}` : ''}</span>`
    : `<span class="warn">${esc(u.state)}${u.why ? ` (${esc(u.why)})` : ''}</span>`;
  const was = u.was ? ', at its earlier address (the new one does not answer yet)' : '';     // uplink.h url_was
  el.innerHTML = `<br>Now: ${st}${since ? ` since ${since}` : ''}${was} · ${fmt(u.sent)} sent, ${fmt(u.acked)} taken` +
    `${u.queued ? `, ${fmt(u.queued)} waiting` : ''}${u.dropped ? `, <span class="warn">${fmt(u.dropped)} too old to send</span>` : ''}` +
    `${u.relay ? ` · waterfall through the Panorama: ${fmt(u.relay.viewers)} watching${u.relay.dropped ? `, <span class="warn">${fmt(u.relay.dropped)} packets over the cap</span>` : ''}` : ''}` +
    `${u.fingerprint ? ` · this installation's key <code>${esc(u.fingerprint)}</code>` : ''}`;
}

// The NTP server (Settings → System): its port, whether it has a time to give, who asked.
function renderNtp(n, grant) {
  const box = $('#ntp-state');
  if (!box) return;
  const html = !n || !n.on ? '<span class="mut">off</span>'
    : !n.up ? `<span class="bad">not running</span>${n.why ? `: ${esc(n.why)}` : ''}${grant ? ntpGrant(grant) : ''}`
    : `<span class="ok">answering</span> on UDP port ${esc(String(n.port))} · ${n.synced ? `the time sure to ±${fmt(n.disp_us / 1000, 1)} ms` : '<span class="warn">no time to give yet</span>'}` +
      ` · ${fmt(n.clients)} client${n.clients === 1 ? '' : 's'} in the last hour, ${fmt(n.asked)} question${n.asked === 1 ? '' : 's'} since the start`;
  if (box.dataset.t !== html) { box.innerHTML = html; box.dataset.t = html; }     // not every 2 s: the command may be selected
}
// the port needs a right: the one command that gives it (ntpd.c skim_ntp_grant_command)
const ntpGrant = (cmd) => `<br>Give it once, in a terminal on this computer (sudo asks for your password; as root leave the word out). ${
  /systemctl restart/.test(cmd) ? 'It restarts IonoSpotter: about a minute without reception.' : 'Nothing is restarted: the server answers within a minute.'}` +
  `<code>${esc(cmd)}</code><button type="button" class="small" data-copy>copy</button>`;
// a command's copy button: the <code> before it. The clipboard is the browser's only on https and
// localhost; on http:// in the LAN the old way, by the selection
on('#settings', 'click', async (e) => {
  const b = e.target.closest('[data-copy]'), c = b && b.previousElementSibling;
  if (!c) return;
  let ok = false;
  try { await navigator.clipboard.writeText(c.textContent); ok = true; } catch (err) {
    const s = getSelection(), r = document.createRange();
    r.selectNodeContents(c);
    s.removeAllRanges(); s.addRange(r);
    try { ok = String(s) === c.textContent && document.execCommand('copy'); } catch (er) { /* selected, for the keys */ }
  }
  b.textContent = ok ? 'copied' : 'selected: Ctrl+C';
});

// The MQTT values (Settings → Station): the link to the broker, each topic's last value.
function renderMqtt(mq) {
  const box = $('#mqtt-state');
  if (!box) return;
  if (!mq) { box.innerHTML = '<span class="mut">off</span>'; return; }
  const since = mq.since ? new Date(mq.since * 1000).toISOString().slice(11, 16) + ' UTC' : '';
  const st = mq.up ? `<span class="ok">subscribed</span> at ${esc(mq.broker || '')}`
    : mq.state === 'connecting' ? `<span class="warn">connecting</span> to ${esc(mq.broker || '')}`
    : `<span class="bad">not connected</span> to ${esc(mq.broker || '')}`;
  const vals = (mq.values || []).map((v) => `<br><b>${esc(v.topic || '')}</b>: ` +
    (v.refused ? '<span class="bad">refused by the broker</span>'
      : v.value != null ? `<b>${esc(v.value)}</b>${v.from && v.from !== v.topic ? ` from ${esc(v.from)}` : ''}` +
        ` <small class="mut">· ${mqttAgo(v.age_s)} · ${fmt(v.msgs || 0)} message${v.msgs === 1 ? '' : 's'} since the start</small>`
      : `<span class="mut">${mq.up ? 'no message on the topic yet' : 'no value yet'}</span>`));
  box.innerHTML = `${st}${since ? ` <small class="mut">since ${since}</small>` : ''}${vals.join('')}` +
    (mq.error ? `<div class="bad">${esc(mq.error)}</div>` : '');
}

// The spot archive (Settings): where today's spots go, what was written.
function renderArchive(a) {
  const box = $('#archive-state');
  if (!box) return;
  box.innerHTML = !a ? '<span class="mut">off</span>'
    : !a.dir ? `<span class="bad">not writing: ${esc(a.error || '')}</span>`
    : `<span class="${a.error ? 'bad' : 'ok'}">${a.error ? 'not writing' : 'writing'}</span> ` +
      `<span class="mut">${esc(a.dir)}/</span><b>${esc(a.file)}</b>` +
      `<small class="mut"> · ${fmt(a.written)} spots written since the start${a.waiting ? ` · ${fmt(a.waiting)} waiting` : ''}</small>` +
      (a.error ? `<div class="bad">${esc(a.error)}</div>` : '');
}

// CW v4's compute check (Settings → Decoders): what this machine carries
// (keyed channels in real time from the measured windows/s), what the
// bands asked of it this week, the verdict, a new measurement.
const V4_VERDICT = {
  ok: ['ok', 'enough compute for v4'],
  tight: ['warn', 'v4 fits, with little room — under load the governor pauses the quietest band'],
  short: ['bad', 'not enough compute for v4 on all these bands — the governor will pause bands'],
  unknown: ['mut', 'not measured yet'],
};
function v4Short() { return status && status.v4 && status.v4.verdict === 'short'; }
function v4Chosen() {
  const f = $('#settings');
  if (!f || !f.elements['decode.engine']) return false;
  if (f.elements['decode.engine'].value === 'v4') return true;
  return readBands().some((b) => b.on && b.cw && b.engine === 'v4');
}
function renderV4(v) {
  const box = $('#v4');
  if (!box) return;
  if (!v) { box.innerHTML = ''; box.dataset.html = ''; return; }
  const may = cfg.data && cfg.data.may_change;
  const [cls, say] = V4_VERDICT[v.verdict] || V4_VERDICT.unknown;
  let html = '<div class="k">v4.1 DeepCW · compute check</div>';
  if (v.error) {
    html += `<div class="bad">not available: ${esc(v.error)}</div>`;
  } else {
    html += `<div><b class="${cls}">${esc(say)}</b></div>`;
    if (v.bench_wps > 0) {
      html += `<small>this machine: ${fmt(v.bench_wps)} windows/s on ${fmt(v.bench_threads)} thread${v.bench_threads === 1 ? '' : 's'} ` +
        `(${esc(v.bench_isa)}) = about <b>${fmt(v.capacity)}</b> keyed channels in real time · ` +
        `needed: about <b>${fmt(v.need)}</b> (${v.peak_active == null ? 'no history yet: 150 per CW band'
          : `this week's most CW decoders at once ${fmt(v.peak_active)}, × 1.5`})</small>`;
    }
    if (v.running) {
      const share = v.ticks ? (100 * v.skipped) / v.ticks : 0;
      html += `<small class="mut">running on ${esc(v.runtime || '')} · ${fmt(v.windows)} windows, ` +
        `${fmt(share, 1)} % of them late · ${fmt(v.cpu_s)} s CPU since the start</small>`;
    }
  }
  html += `<div><button type="button" class="small" id="v4-bench"${may && v.bench_state !== 'running' ? '' : ' disabled'}>` +
    `${v.bench_state === 'running' ? 'measuring…' : 'Measure again'}</button></div>`;
  if (box.dataset.html === html) return;
  box.dataset.html = html;
  box.innerHTML = html;
  const go = $('#v4-bench');
  if (go) {
    go.addEventListener('click', async () => {
      go.disabled = true;
      go.textContent = 'measuring…';
      try { await post('api/v4bench', new URLSearchParams()); } catch (err) { go.textContent = err.message; }
    });
  }
}

// The DeepCW model's box (#dcw): installed or not, the runtime, a fetch
// with its progress, and the restart that puts a new model to work. The box
// left index.html with DeepCW v1's choice (2026-12-03), so this returns at
// once; a band set to DeepCW v1 without it runs v3 (pipeline.c).
function renderDcw(dc) {
  const box = $('#dcw');
  if (!box || !dc || dc.model === undefined) return;
  const may = cfg.data && cfg.data.may_change;
  const f = dc.fetch || {};
  const short = (dc.commit || '').slice(0, 7);
  let html = '<div class="k">DeepCW v1 model <span class="warn">· not tested with this spotter</span></div>';
  if (f.state === 'running') {
    const pct = f.total ? Math.floor((100 * f.got) / f.total) : 0;
    html += `<div>fetching… ${pct} % <span class="mut">(${fmt(f.got / 1e6, 1)} of ${fmt(f.total / 1e6, 1)} MB)</span></div>` +
      `<progress max="100" value="${pct}"></progress>`;
  } else if (dc.model_ok) {
    html += `<div><span class="ok">installed</span> <span class="mut">· e04/deepcw-engine ${esc(short)} · AGPL-3.0</span></div>`;
    if (dc.wanted && dc.fallback) {
      html += `<div>the bands that ask for it still run v3 — <button type="button" class="small" id="dcw-restart"${may ? '' : ' disabled'}>Restart</button></div>`;
    }
  } else {
    html += `<div><span class="${dc.wanted ? 'bad' : 'mut'}">not installed</span> ` +
      `<button type="button" class="small" id="dcw-fetch"${may ? '' : ' disabled'}>Download (15 MB)</button></div>` +
      `<small>by e04, AGPL-3.0, from <a href="https://github.com/e04/deepcw-engine" target="_blank" rel="noopener">github.com/e04/deepcw-engine</a> ` +
      `at ${esc(short)}, checked against its sha256 · without it a band set to DeepCW runs v3</small>`;
    if (f.state === 'failed') html += `<div class="bad">download failed: ${esc(f.error || '')}</div>`;
  }
  html += `<small class="mut">runtime: ${dc.runtime ? esc(dc.runtime) : (dc.wanted && dc.model_ok && dc.fallback ? esc(dc.fallback) : 'loaded when a band uses DeepCW')}</small>`;
  if (box.dataset.html === html) return;          // no flicker, keep focus
  box.dataset.html = html;
  box.innerHTML = html;
  const go = $('#dcw-fetch');
  if (go) {
    go.addEventListener('click', async () => {
      go.disabled = true;
      try { renderDcw({ ...dc, fetch: { state: 'running', got: 0, total: 0 } }); await post('api/deepcw', new URLSearchParams()); }
      catch (err) { renderDcw({ ...dc, fetch: { state: 'failed', error: err.message } }); }
    });
  }
  const rs = $('#dcw-restart');
  if (rs) rs.addEventListener('click', () => $('#set-restart').click());
}

// Updates (Settings → System → Updates): what runs, the latest release, a version
// downloaded and checked, the file kept from before — and the header's note.
let upd = null, updPoll = 0;
// a unix s as HH:MM UTC
const hmUtc = (t) => { const x = new Date(t * 1000); return `${String(x.getUTCHours()).padStart(2, '0')}:${String(x.getUTCMinutes()).padStart(2, '0')}`; };
const utcMin = (t) => new Date(t * 1000).toISOString().replace('T', ' ').slice(0, 16) + ' UTC';

function updBadge(u) {
  const a = $('#hdr-update');
  if (!a) return;
  const text = u && u.ready ? `update ${u.ready} ready` : u && u.newer && u.latest && u.latest !== u.skip ? `${u.latest} is out` : '';
  a.hidden = !text;
  a.textContent = text;
}

function renderUpd(u) {
  upd = u;
  updBadge(u);
  const box = $('#upd');
  if (!box || !u) return;
  const may = cfg.data && cfg.data.may_change;
  const rows = [];
  rows.push(`<div><span class="k">running</span> <b>${esc(u.version)}${esc(u.build || '')}</b>` +
    (u.appimage ? ` <small class="mut">${esc(u.appimage)}</small>` : '') + '</div>');
  if (u.latest) {
    const page = u.latest_url ? `<a href="${esc(u.latest_url)}" target="_blank" rel="noopener">${esc(u.latest)} ↗</a>` : esc(u.latest);
    rows.push(`<div><span class="k">latest release</span> ${page}` +
      (u.latest_published ? ` <small class="mut">${esc(u.latest_published.slice(0, 10))}</small>` : '') +
      ` ${u.newer ? '<span class="warn">newer</span>' : '<span class="ok">up to date</span>'}</div>`);
  }
  if (u.ready) {
    rows.push(`<div class="ok">${esc(u.ready)} is downloaded and checked — ` +
      (u.mode === 'auto' && !u.why_not ? `goes in at ${String(u.hour_utc).padStart(2, '0')}:00 UTC, or now:` : 'Install now puts it in:') + '</div>');
  }
  if (u.skip && u.skip === u.latest) rows.push(`<div class="warn">${esc(u.skip)} went back here once — not tried again; the next release is</div>`);
  if (u.pending) rows.push(`<div class="mut">updated from ${esc(u.pending)} ${u.installed_at ? utcMin(u.installed_at) : ''} — kept once it has run 15 min</div>`);
  if (u.why_not) rows.push(`<div class="warn">${esc(u.why_not)}</div>`);
  if (u.busy) rows.push('<div>checking…</div>');
  else if (u.result) rows.push(`<div><small class="mut">${u.result_at ? esc(utcMin(u.result_at)) + ': ' : ''}</small>${esc(u.result)}</div>`);
  if (!u.busy && u.mode !== 'off' && u.next_check) rows.push(`<small class="mut">next look ${esc(utcMin(u.next_check))}</small>`);
  if (u.mode === 'off') rows.push('<small class="mut">off: the releases are not looked at (Check now still does)</small>');
  const canInstall = !u.why_not && (u.ready || (u.newer && u.latest !== u.skip));
  rows.push('<div class="upd-btns">' +
    `<button type="button" class="small" id="upd-check"${may && !u.busy ? '' : ' disabled'}>Check now</button>` +
    `<button type="button" class="small primary" id="upd-install"${may && !u.busy && canInstall ? '' : ' disabled'}>Install now</button>` +
    (u.prev ? `<button type="button" class="small" id="upd-back"${may && !u.busy ? '' : ' disabled'}>Back to ${esc(u.prev)}</button>` : '') +
    ' <span id="upd-msg" class="mut"></span></div>');
  const html = rows.join('');
  if (box.dataset.html === html) return;
  box.dataset.html = html;
  box.innerHTML = html;
  on('#upd-check', 'click', () => updAction('check'));
  on('#upd-install', 'click', () => {
    if (cfg.dirty && !confirm('Install and restart without the unsaved changes in the form? They are lost.')) return;
    updAction('install');
  });
  on('#upd-back', 'click', () => {
    if (!confirm(`Put ${u.prev} back in place of ${u.version} and restart? ${u.version} is then not installed again — the next release is.`)) return;
    updAction('rollback');
  });
}

async function loadUpd() {
  if (!$('#hdr-update')) return;                 // not a manager: no such page
  try { renderUpd(await getJSON('api/update')); } catch (e) { /* the next look */ }
  clearTimeout(updPoll);
  if (upd && upd.busy) updPoll = setTimeout(loadUpd, 2000);
}

async function updAction(action) {
  const before = upd ? upd.installed_at : 0;
  try { await post('api/update', new URLSearchParams({ action })); }
  catch (err) { const m = $('#upd-msg'); if (m) m.textContent = err.message; return; }
  if (action === 'rollback') { setDirty(false); await waitRestart('Back to the earlier version'); return; }
  if (action === 'check') { setTimeout(loadUpd, 300); return; }
  // install: at once when staged, else after the download and its checks
  for (let i = 0; i < 600; i++) {
    let u;
    try { u = await getJSON('api/update'); } catch (e) { setDirty(false); await waitRestart('Update'); return; }
    if (u.installed_at !== before) { setDirty(false); await waitRestart('Update'); return; }
    renderUpd(u);
    if (!u.busy) return;                         // landed without an install: the result says why
    await new Promise((r) => setTimeout(r, 1000));
  }
}
on('#hdr-update', 'click', (e) => { e.preventDefault(); show('settings'); showPane('system'); setTimeout(() => $('#upd') && $('#upd').scrollIntoView({ block: 'center' }), 200); });
loadUpd();
setInterval(loadUpd, 10 * 60 * 1000);

// The map (and the DX cluster): the spots the feed sent in the last half hour,
// fetched every 10 s while the status page is open. Their age runs on between
// fetches (on the skimmer's clock), and a spot older than 30 min leaves the
// map, the cluster and the ladder at the next poll — also when a fetch fails
// or the page was in another tab for a while.
const SPOT_MAX_AGE_S = 30 * 60;
// centre: the map's (/api/spots: the locator whole on the LAN, a cell of
// 3 × 3 subsquares from outside — the locator's text is its square there)
const spots = { raw: [], list: [], at: 0, skew: 0, locator: '', call: '', centre: null };
window.spots = spots;
let mapMounted = false;
function ageSpots(fresh) {
  const now = Date.now() / 1000 + spots.skew;
  const n = spots.list.length;
  spots.list = spots.raw.map((s) => ({ ...s, age: now - s.t })).filter((s) => s.age <= SPOT_MAX_AGE_S);
  if (fresh || spots.list.length !== n) renderSpots();
}
async function refreshSpots(force) {
  if (!force && Date.now() - spots.at < 10000) { ageSpots(false); return; }
  spots.at = Date.now();
  const d = await getJSON(`api/spots?minutes=${SPOT_MAX_AGE_S / 60}`);
  spots.locator = d.locator;
  spots.centre = d.centre || null;
  spots.call = d.call;
  spots.skew = d.now - Date.now() / 1000;
  spots.raw = d.spots;
  ageSpots(true);
  if (status) renderStatus(status);   // the ladder and readouts count these spots
}
// The DX cluster filters the spots; the map draws what the filters leave, the
// row clicked marked on it.
// The DX cluster: under the band ladder beside the map on a wide page, under
// the map on a narrow one, in a column of its own in a low, wide window (stLayout);
// the spot search (#dbs) goes with it, always right over it (Dan, 2026-12-06: it
// was left under the map, below the cluster).
const wideDxc = matchMedia('(min-width: 1312px)');
const dxcHome = $('#dxc').nextElementSibling;   // what follows it under the map (Details)
function placeDxc() {
  const el = $('#dxc'), dbs = $('#dbs');
  const where = stLow.on ? $('#st-dx') : wideDxc.matches ? $('.st-side') : null;
  if (where) {
    if (el.parentNode !== where) {
      where.append(dbs, el);
      el.classList.remove('pad'); el.classList.add('side'); dbs.classList.add('side');
    }
  } else if (el.parentNode !== dxcHome.parentNode) {
    dxcHome.before(dbs, el);
    el.classList.add('pad'); el.classList.remove('side'); dbs.classList.remove('side');
  }
}

// A low, wide window (Dan, 2026-12-22: the page in the top half of a full HD
// screen): the map's title and bar over it took the little height there was,
// and the bands and the DX cluster were one column. Where the map with its
// title and bar does not fit under the top bar and the width holds three
// columns, the map is as tall as that room, its controls in its corners
// (map.js compact: the age top left, the layers a menu top right), and right
// of it the bands and the DX cluster side by side. Then (Dan, same day):
// each of the two columns scrolls on its own beside the map that stays (the
// page itself does not scroll: Details goes under the bands), the bands
// without the active decoders' columns, and the line between the bands and
// the DX cluster is dragged as the map's line on the normal page (its width
// kept in the browser apart from that one; the map's line is not there). And
// the top bar folds away to its lower edge, unfolding over the page under the
// mouse (Dan, same day: "horní lišta zasouvací … jen v tomto úzkém setupu").
// The window's own size decides, never the layout's — no flapping: whether the
// normal map fits is asked under the whole top bar, the room is the folded one's.
// The normal map dragged wider than fits turns the page low too, and there the
// same line taken back gives the two columns back (Dan, 2026-12-28: "při návratu
// rozměru se nepřepne zpět na dva sloupce"): stLow.line.
const ST_LOW_LADDER = 600;    // the bands' column reserved, wider as far as the ladder needs (its narrowest + padding)
const ST_LOW_DXC = 828;       // the DX cluster's column reserved: its first look whole (hra3 with phasing: 800 px) + padding
const ST_LOW_DXC_MIN = 360;   // … and the narrowest the line may leave it (as the normal page's side)
const ST_LOW_MAP = 260;       // the map at its smallest (map.js)
const ST_LOW_PAD = 8;         // the map's room above and below it
const ST_LOW_STRIP = 8;       // what shows of the folded top bar (app.css body.hdr-fold)
const ST_LOW_BACK = 16;       // how far under the switch the map's line gives the two columns back: taking its grip moves it a few px
// head: the normal map's title and bar over its canvas; ladMin: the ladder at its narrowest without the active
// decoders, padding and all; lad: the bands' column reserved (all measured; col: the one set); pre: the lines
// over the map (#whatis, the warnings); fit: the map the window decides by, map: the one drawn (fit, or the
// line left of the bands dragged), tall: the most the room's height holds; wide: the widest column whose normal
// map fits the window; line: low by the map's line dragged over it, not by the window
const stLow = { on: false, line: false, fit: 0, map: 0, tall: 0, wide: 0, head: 89, lad: ST_LOW_LADDER, ladMin: ST_LOW_LADDER, col: 0, pre: 0 };
let stKept = 0;               // the map's width the line was dragged to (px; 0 = the default)
try { stKept = Number(localStorage.getItem('ionospotter-mapw')) || 0; } catch (e) { /* private */ }
let stKeptHere = false;       // … dragged so in the window as large as it is now
let stLadKept = 0;            // the bands' column the line right of it was dragged to (a low window; 0 = the default)
try { stLadKept = Number(localStorage.getItem('ionospotter-ladw')) || 0; } catch (e) { /* private */ }
let stLowMapKept = 0;         // the map the line left of the bands was dragged to (a low window; 0 = the default)
try { stLowMapKept = Number(localStorage.getItem('ionospotter-lowmapw')) || 0; } catch (e) { /* private */ }
// the map in a low window (Dan, 2026-12-22: "má smysl umožnit posouvat i levé vertikální rozhraní — teď jsem ve
// full-hd a layout je pevně na tři sloupce a mapa nejde zvětšit": the normal map dragged wide in a full HD
// window turned the page low, and there the reservations left the map 468 px of a 930-px room): the size
// wanted (the default fit, or as dragged) — never taller than the room, never leaving the bands less than their
// narrowest nor the DX cluster its least (it gives way first, then the bands, each back as the map narrows)
function stLowMap(want) {
  const max = Math.min(stLow.tall, $('.st-top').clientWidth - 21 - stLow.ladMin - ST_LOW_DXC_MIN);
  return Math.round(Math.max(ST_LOW_MAP, Math.min(max, want)));
}
// the bands' column beside a map of fit: never narrower than the ladder, never leaving the DX cluster less than its least
function stLadCol(fit) {
  const max = $('.st-top').clientWidth - (fit + 21) - ST_LOW_DXC_MIN;
  return Math.round(Math.max(stLow.ladMin, Math.min(max, stLadKept || stLow.lad)));
}
function stCols() {
  const top = $('.st-top');
  if (stLow.on) {
    top.style.gridTemplateColumns = `${stLow.map + 21}px ${stLow.col}px minmax(0, 1fr)`;
    const h = $('#st-split2');
    if (h) h.style.left = `${stLow.map + 21 + stLow.col - 5}px`;
  } else if (stKept) top.style.gridTemplateColumns = `${Math.round(Math.max(300, Math.min(top.clientWidth - 360, stKept)))}px 1fr`;
  else top.style.gridTemplateColumns = '';
}
// the map's column as app.css has it (.st-top): 42 % of the page, at most 700 px
const stMapCol = (w) => Math.min(700, Math.round(w * 0.42));
function stLayout() {
  const top = $('.st-top'), map = $('.st-map'), hdr = $('header');
  if (!top) return;
  const cv = map.querySelector('canvas');
  if (!stLow.on && cv && map.offsetParent !== null && cv.offsetHeight > 0) {
    stLow.head = cv.getBoundingClientRect().top - map.getBoundingClientRect().top;
  }
  const lad = $('#ladder');
  if (lad && lad.offsetParent !== null && lad.rows.length) {   // the ladder at its narrowest as a low window has it
    lad.classList.add('no-act');
    lad.style.width = 'min-content';
    stLow.ladMin = lad.offsetWidth + 28;
    lad.style.width = '';
    lad.classList.remove('no-act');
    stLow.lad = Math.max(ST_LOW_LADDER, stLow.ladMin);
  }
  const sec = $('#tab-status');
  if (sec && sec.offsetParent !== null) stLow.pre = Math.max(0, Math.round(top.getBoundingClientRect().top - sec.getBoundingClientRect().top));
  const hh = hdr ? hdr.offsetHeight : 48;                       // folded or not: a transform, the same height
  document.documentElement.style.setProperty('--hdr-h', `${hh}px`);   // where the rail and what sticks begin
  const mainW = $('main').clientWidth;                          // the window without the rail
  const full = innerHeight - hh - stLow.pre, room = innerHeight - ST_LOW_STRIP - stLow.pre;
  const own = stMapCol(mainW), col = stKept || own;               // the normal map's column, its canvas 32 px narrower
  stLow.wide = Math.floor(full - stLow.head + 32);
  const fit = Math.floor(Math.min(room - 2 * ST_LOW_PAD, mainW - 21 - stLow.lad - ST_LOW_DXC));
  const low = innerWidth >= 1312 && col > stLow.wide && fit >= ST_LOW_MAP;
  stLow.line = low && stKept > 0 && (own <= stLow.wide || stKeptHere);
  map.classList.toggle('tall', !low && map.offsetHeight > innerHeight - hh);   // taller than the window: it scrolls with the page
  stLow.tall = room - 2 * ST_LOW_PAD;
  const lmap = low ? stLowMap(stLow.line ? stKept - 21 : stLowMapKept || fit) : 0;
  const lcol = low ? stLadCol(lmap) : 0;
  const changed = low !== stLow.on || (low && (fit !== stLow.fit || lmap !== stLow.map || lcol !== stLow.col));
  top.style.setProperty('--st-room', `${room}px`);              // a low window's columns: as tall as the room
  if (!changed) return;
  const was = stLow.on;
  stLow.on = low; stLow.fit = low ? fit : 0; stLow.map = lmap; stLow.col = lcol;
  top.classList.toggle('low', low);
  if (!low) ladMmClose();
  stCols();
  if (low !== was) stDetails();
  placeDxc();
  stAge();
  if (typeof SkMap !== 'undefined') SkMap.redraw();
  requestAnimationFrame(() => { drawLadderHeat(); toTop(); });  // the ladder's cells moved
}
// Details (every band and mode, the counters) and the page's footer (status.json, stats.json, updated):
// under the bands in a low window, where the page does not scroll — the footer only while Status shows, as
// the top bar folded (body.hdr-fold)
const stDetHome = dxcHome ? { parent: dxcHome.parentNode, next: dxcHome.nextSibling } : null;
const stFoot = $('body > footer'), stFootHome = stFoot ? { parent: stFoot.parentNode, next: stFoot.nextSibling } : null;
function stDetails(here = tab === 'status') {
  const side = $('.st-side');
  if (stDetHome) {
    if (stLow.on) { if (dxcHome.parentNode !== side) side.append(dxcHome); }
    else if (dxcHome.parentNode !== stDetHome.parent) stDetHome.parent.insertBefore(dxcHome, stDetHome.next);
  }
  if (stFootHome) {
    if (stLow.on && here) { if (stFoot.parentNode !== side) side.append(stFoot); }
    else if (stFoot.parentNode !== stFootHome.parent) stFootHome.parent.insertBefore(stFoot, stFootHome.next);
  }
  document.body.classList.toggle('hdr-fold', stLow.on && here);
}
// the age's buttons: in the normal map's title, or in its top left corner
const stAgeHome = (() => { const a = $('#map-age'); return a ? { parent: a.parentNode, next: a.nextSibling } : null; })();
function stAge() {
  const age = $('#map-age');
  if (!age || !stAgeHome || typeof SkMap === 'undefined' || !mapMounted) return;
  const tl = SkMap.compact(stLow.on);
  if (stLow.on && tl && age.parentNode !== tl) {
    tl.replaceChildren(age, Object.assign(document.createElement('span'), { className: 'mut', textContent: 'min' }));
  } else if (!stLow.on && age.parentNode !== stAgeHome.parent) {
    stAgeHome.parent.insertBefore(age, stAgeHome.next);
  }
}
wideDxc.addEventListener('change', placeDxc);
addEventListener('resize', () => { stKeptHere = false; stLayout(); });
if (typeof ResizeObserver !== 'undefined') {           // the top bar wraps, Unsaved shows; the ladder fills; a line over the map
  const ro = new ResizeObserver(() => stLayout());
  for (const s of ['header', '.st-map', '#ladder', '#whatis', '#rollback', '#dcw-warn', '#rmem-warn']) if ($(s)) ro.observe($(s));
}
stCols();                                         // the width the line was dragged to
stLayout();
placeDxc();

// The line between the map and the rest: dragged, it sets the map's width
// (kept in the browser). In a low, wide window it sets the map there (the
// map as tall as the room at most; kept apart: the normal map's width decides
// whether the window is low, a width dragged here must not), the bands and
// the DX cluster taking the rest; each width comes back with its page. Where
// the line itself made the page low (stLow.line) it goes on setting the normal
// map's width, so taken back it brings the two columns back.
(() => {
  const top = $('.st-top'), handle = $('#st-split');
  const set = (px) => {
    const w = Math.round(Math.max(300, Math.min(top.clientWidth - 360, px)));
    stKeptHere = true;
    if (!stLow.on) { stKept = w; stCols(); }                    // … over stLow.wide: low (stLayout, by the observer on the map)
    else if (w < Math.min(stLow.wide, stLowMap(Infinity) + 21) - ST_LOW_BACK) { stKept = w; stLayout(); }   // the two columns back
    else {
      stKept = Math.max(w, stLow.wide + 1);
      stLow.map = stLowMap(stKept - 21);
      stLow.col = stLadCol(stLow.map);
      stCols();
    }
    return stKept;
  };
  const setLow = (px) => {                                      // the map's column: the map + its padding and line
    stLowMapKept = stLow.map = stLowMap(px - 21);
    stLow.col = stLadCol(stLow.map);
    stCols();
    return stLow.map;
  };
  let dragging = false, raf = 0;
  handle.addEventListener('pointerdown', (e) => { dragging = true; handle.classList.add('on'); handle.setPointerCapture(e.pointerId); e.preventDefault(); });
  handle.addEventListener('pointermove', (e) => {
    if (!dragging) return;
    const x = e.clientX - top.getBoundingClientRect().left;
    const own = stLow.on && !stLow.line, w = own ? setLow(x) : set(x);   // own: low by the window
    cancelAnimationFrame(raf);
    raf = requestAnimationFrame(() => { if (typeof SkMap !== 'undefined') SkMap.redraw(); if (stLow.on) drawLadderHeat(); toTop(); });
    try { localStorage.setItem(own ? 'ionospotter-lowmapw' : 'ionospotter-mapw', String(w)); } catch (err) { /* private */ }
  });
  const end = () => { dragging = false; handle.classList.remove('on'); stLayout(); };
  handle.addEventListener('pointerup', end);
  handle.addEventListener('pointercancel', end);
  handle.addEventListener('dblclick', () => {                   // back to the default
    if (stLow.on && !stLow.line) {
      stLowMapKept = 0;
      try { localStorage.removeItem('ionospotter-lowmapw'); } catch (err) { /* private */ }
      stLow.map = stLowMap(stLow.fit);
      stLow.col = stLadCol(stLow.map);
      stCols();
      if (typeof SkMap !== 'undefined') SkMap.redraw();
      requestAnimationFrame(() => { drawLadderHeat(); toTop(); });
      return;
    }
    stKept = 0;
    stCols();
    try { localStorage.removeItem('ionospotter-mapw'); } catch (err) { /* private */ }
    if (typeof SkMap !== 'undefined') SkMap.redraw();
    stLayout();
  });
})();
// The line between the bands and the DX cluster in a low, wide window: dragged,
// it sets the bands' column (kept in the browser, the map's line's own kept
// apart); the DX cluster takes the rest. Double click: back to the default.
(() => {
  const top = $('.st-top'), handle = $('#st-split2');
  if (!handle) return;
  let dragging = false, raf = 0;
  handle.addEventListener('pointerdown', (e) => { dragging = true; handle.classList.add('on'); handle.setPointerCapture(e.pointerId); e.preventDefault(); });
  handle.addEventListener('pointermove', (e) => {
    if (!dragging || !stLow.on) return;
    stLadKept = Math.round(e.clientX - top.getBoundingClientRect().left - (stLow.map + 21));
    stLadKept = stLow.col = stLadCol(stLow.map);
    stCols();
    cancelAnimationFrame(raf);
    raf = requestAnimationFrame(() => { drawLadderHeat(); toTop(); });
    try { localStorage.setItem('ionospotter-ladw', String(stLadKept)); } catch (err) { /* private */ }
  });
  const end = () => { dragging = false; handle.classList.remove('on'); stLayout(); };
  handle.addEventListener('pointerup', end);
  handle.addEventListener('pointercancel', end);
  handle.addEventListener('dblclick', () => {
    stLadKept = 0;
    try { localStorage.removeItem('ionospotter-ladw'); } catch (err) { /* private */ }
    if (stLow.on) { stLow.col = stLadCol(stLow.map); stCols(); requestAnimationFrame(() => { drawLadderHeat(); toTop(); }); }
  });
})();

// Back to the top (Dan, 2026-11-28): once the Status page is scrolled, an
// arrow on the line between the map and the bands, at the window's bottom
// edge — it stays there over the DX cluster below, so the way up is always
// at hand; one column (a narrow window, no line): at the right. A low, wide
// window: once the bands or the DX cluster are scrolled (each its own), on
// the line between them (the map's bottom right corner holds its count
// there), and it takes both back up.
const toTop = (() => {
  const btn = $('#to-top');
  let raf = 0;
  const place = () => {
    raf = 0;
    const map = stLow.on ? $('.st-side') : $('.st-map');
    if (!btn || !map) return;
    const cols = stLow.on ? [$('.st-side'), $('#st-dx')] : [];
    const show = tab === 'status' && (stLow.on ? cols.some((c) => c && c.scrollTop > 120) : window.scrollY > 120);
    btn.hidden = !show;
    if (!show) return;
    const r = map.getBoundingClientRect(), one = getComputedStyle(map).borderRightStyle === 'none' || r.right > innerWidth - 40;
    btn.classList.toggle('one', one);
    btn.style.left = one ? '' : `${Math.round(r.right - 0.5)}px`;
  };
  const ask = () => { if (!raf) raf = requestAnimationFrame(place); };
  addEventListener('scroll', ask, { passive: true });
  document.addEventListener('scroll', ask, { capture: true, passive: true });   // a low window's columns
  addEventListener('resize', ask);
  if (btn) btn.addEventListener('click', () => {
    if (stLow.on) for (const c of [$('.st-side'), $('#st-dx')]) c.scrollTo({ top: 0, behavior: 'smooth' });
    else window.scrollTo({ top: 0, behavior: 'smooth' });
    btn.blur();
  });
  return ask;
})();

// What the DX cluster shows goes to the map (its filters are the page's: the
// ladder's eyes and legend, the map's age buttons, the cluster's menus).
const mapShown = { list: [], marked: null };
function mapDraw() {
  if (typeof SkMap === 'undefined') return;
  // a call the feed spotted again (on the same band or another) is one
  // station on the map — at its newest spot; the DX cluster keeps every row
  const last = new Map();
  for (const s of mapShown.list) {
    const o = last.get(s.call);
    if (!o || (s.t != null && o.t != null ? s.t > o.t : s.age < o.age)) last.set(s.call, s);
  }
  SkMap.update([...last.values()].map((s) => ({ ...s, hi: s.call === mapShown.marked, watch: Dxc.watched(s.call) })),
               { locator: spots.locator, centre: spots.centre, call: spots.call, visitor: visitor.call });
}
// a low window's legend: one button (.lad-mm), its menu a mode a line — the eye ON/OFF, ONLY, and ALL at the
// end, as the eye's menu; it stays open while modes are switched, refilled as the ladder redraws
function ladMmFill() {
  if (!ladMm || typeof Dxc === 'undefined') return;
  const on = ladPresent.filter(([m]) => modeOn(m));
  const html = '<div class="fm-t">modes</div><div class="mm-rows">' + ladPresent.map(([m, cls]) => {
    const o = modeOn(m), only = o && on.length === 1;
    return `<button type="button" class="lg${o ? '' : ' x'}" data-mm="toggle" data-m="${m}" aria-pressed="${o}" title="${o
      ? `leave ${m} out of the bands, the heat map, the map and the DX cluster` : `count ${m} again`}">${o ? EYE_ON : EYE_OFF}<i class="m-${cls}"></i>${m}</button>` +
      `<span class="mm-h">${o ? '' : 'hidden'}</span>` +
      `<button type="button" class="mm-only${only ? ' on' : ''}" data-mm="only" data-m="${m}" title="${m} alone: every mode else left out">only</button>`;
  }).join('') + '</div><div class="fm-act">' +
    `<button type="button" data-mm="all"${on.length === ladPresent.length ? ' class="on"' : ''} title="every mode counted">ALL</button></div>`;
  if (html === ladMm.dataset.html) return;          // the ladder redraws every poll: the same menu stays, its focus too
  const a = document.activeElement, keep = a && ladMm.contains(a) ? `button[data-mm="${a.dataset.mm}"]${a.dataset.m ? `[data-m="${a.dataset.m}"]` : ''}` : null;
  ladMm.innerHTML = html;
  ladMm.dataset.html = html;
  const k = keep && ladMm.querySelector(keep);
  if (k) k.focus({ preventScroll: true });
}
function ladMmPlace() {
  const b = $('#ladder .lad-mm');
  if (!ladMm || !b || !b.getClientRects().length) { ladMmClose(); return; }
  const r = b.getBoundingClientRect();
  ladMm.style.left = `${Math.max(8, Math.min(innerWidth - ladMm.offsetWidth - 8, r.left + scrollX))}px`;
  ladMm.style.top = `${r.bottom + scrollY + 4}px`;
}
function ladMmOpen() {
  closeEyeMenu();
  ladMm = document.createElement('div');
  ladMm.className = 'fmenu eyemenu ladmm';
  ladMm.setAttribute('role', 'menu');
  document.body.appendChild(ladMm);
  ladMmFill();
  ladMmPlace();
  const b = $('#ladder .lad-mm');
  if (b) b.setAttribute('aria-expanded', 'true');
  const f = ladMm.querySelector('button');
  if (f) f.focus({ preventScroll: true });
}
function ladMmClose() {
  if (!ladMm) return;
  ladMm.remove();
  ladMm = null;
  const b = $('#ladder .lad-mm');
  if (b) b.setAttribute('aria-expanded', 'false');
}
document.addEventListener('click', (e) => {
  if (!ladMm) return;
  const t = e.target.closest('button[data-mm]');
  if (t && ladMm.contains(t)) {
    coachDone('eye');
    const m = t.dataset.m;
    if (t.dataset.mm === 'toggle') Dxc.setMode(m, !modeOn(m));    // 'sk-filter' redraws, the menu refilled
    else if (t.dataset.mm === 'only') Dxc.setOnly('mode', m);
    else Dxc.setAll('mode');
    ladMmFill();                                    // the button pressed keeps the focus
    return;
  }
  if (!ladMm.contains(e.target) && !e.target.closest('#ladder .lad-mm')) ladMmClose();
});
document.addEventListener('keydown', (e) => {
  if (e.key === 'Escape' && ladMm) { ladMmClose(); const b = $('#ladder .lad-mm'); if (b) b.focus(); }
});
document.addEventListener('scroll', (e) => { if (ladMm && e.target && e.target.nodeType === 1 && e.target.contains($('#ladder'))) ladMmClose(); }, true);
addEventListener('resize', () => ladMmClose());
on('#ladder', 'click', (e) => {
  if (e.target.closest('.lad-mm')) { coachDone('eye'); if (ladMm) ladMmClose(); else ladMmOpen(); return; }
  if (e.target.closest('.lad-clear') && typeof Dxc !== 'undefined') { closeEyeMenu(); Dxc.clear(); return; }
  const chip = e.target.closest('button[data-unchip]');
  if (chip && typeof Dxc !== 'undefined') { closeEyeMenu(); Dxc.unchip(chip.dataset.unchip); return; }
  const pb = e.target.closest('button[data-prop]');
  if (pb) { propOpen(pb.dataset.prop); return; }
  if (eyeClick(e)) coachDone('eye');                // ladder.js; the eye's tip: the eye is found
});
// the age the map shows: its buttons, the DX cluster's UTC filter — one setting
function renderAge() {
  const a = typeof Dxc === 'undefined' ? 30 : Dxc.age();
  for (const btn of document.querySelectorAll('#map-age button')) btn.classList.toggle('on', Number(btn.dataset.age) === a);
  const h = $('#ladder-sub');
  if (h) h.innerHTML = `spots in ${a} min<span class="lad-act"> · active decoders</span> · where from`;
}
on('#map-age', 'click', (e) => {
  const btn = e.target.closest('button[data-age]');
  if (btn && typeof Dxc !== 'undefined') Dxc.setAge(Number(btn.dataset.age));
  if (btn) coachDone('age');                        // the age's tip: the buttons are found
});
// a filter changed (the legend, the age buttons, the DX cluster's menus)
window.addEventListener('sk-filter', () => { renderAge(); if (status) renderStatus(status); });
function renderSpots() {
  if (typeof SkMap === 'undefined' || typeof Dxc === 'undefined') return;
  if (!mapMounted) {
    SkMap.mount($('#skmap'));
    Dxc.mount($('#dxc'), (shown, marked) => {
      mapShown.list = shown; mapShown.marked = marked; mapDraw();
      renderAge();
    });
    mapMounted = true;
    SkMap.update([], { locator: spots.locator, centre: spots.centre, call: spots.call, visitor: visitor.call });   // the centre before the rows
    stAge();                                          // a low, wide window: the age into the map's corner
  }
  const bands = status ? topDown(spotBands(status).map((b) => b.band)) : [];
  const workers = status && status.hub ? status.hub.workers.map((w) => w.name) : [];
  Dxc.update(spots.list, bands, workers);
}

tabs.status = {
  enter() { toTop(); stLayout(); stDetails(); if (status) refreshSpots(true).catch(() => ageSpots(false)); },
  leave() { toTop(); stDetails(false); ladMmClose(); },
  async refresh() {
    const t0 = performance.now(), d = await getJSON('status.json');
    lfClock.got(d.lf_clock, performance.now() - t0);
    renderStatus(d);
    if (tab === 'status') refreshSpots().catch(() => ageSpots(false));
  },
};

// ---- statistics ------------------------------------------------------------------
const stats = { hours: 24, data: null, at: 0, end: null };   // end: unix s, null = now
// the spots chart's y-axis, linear or log (kept in the browser)
stats.logY = (() => { try { return localStorage.getItem('ionospotter-spots-y') === 'log'; } catch (e) { return false; } })();
// … and smoothed (averaged, round areas) or as it is, column by column
stats.smooth = (() => { try { return localStorage.getItem('ionospotter-spots-smooth') !== 'off'; } catch (e) { return true; } })();
function spotsYButtons() {
  for (const b of document.querySelectorAll('#spots-y button')) b.classList.toggle('on', (b.dataset.y === 'log') === stats.logY);
  $('#spots-smooth').classList.toggle('on', stats.smooth);
}
on('#spots-smooth', 'click', () => {
  stats.smooth = !stats.smooth;
  try { localStorage.setItem('ionospotter-spots-smooth', stats.smooth ? 'on' : 'off'); } catch (err) { /* private window */ }
  spotsYButtons();
  renderStats();
});
spotsYButtons();
// the night under the charts (the grey line at the station), on unless turned off
// (charts.js loads deferred, after this file: handed over in renderStats)
stats.night = (() => { try { return localStorage.getItem('ionospotter-stats-night') !== 'off'; } catch (e) { return true; } })();
$('#stats-night').classList.toggle('on', stats.night);
on('#stats-night', 'click', () => {
  stats.night = !stats.night;
  $('#stats-night').classList.toggle('on', stats.night);
  try { localStorage.setItem('ionospotter-stats-night', stats.night ? 'on' : 'off'); } catch (err) { /* private */ }
  renderStats();
});
on('#spots-y', 'click', (e) => {
  const y = e.target.dataset && e.target.dataset.y;
  if (!y) return;
  stats.logY = y === 'log';
  try { localStorage.setItem('ionospotter-spots-y', y); } catch (err) { /* private window */ }
  spotsYButtons();
  renderStats();
});

// Statistics' summary (Dan, 2026-11-28: the tiles were a column of numbers
// each, hard to read): a row a mode — what it does now (live, the status),
// its spots and the calls it decoded in the range (the history); the
// station beside it; and what the decoders let go in the range, so a
// decoder that cannot keep up shows. A paused mode (adaptive RTTY, the
// thermal guard) gets no IQ: its decoders are not counted, the small line
// says how many bands are off and why; every band of a mode off is OFF.
function renderStatsSummary(dd) {
  const d = dd || stats.data, st = status;
  if (!d || !$('#stats-modes')) return;
  const hrs = (d.n * d.step_min) / 60, span = hrs < 48 ? `${fmt(hrs)} h` : `${fmt(hrs / 24)} days`;
  const all = (mm, k) => (mm ? d.bands.reduce((a, b) => a + sum(mm[k][b] || []), 0) : null);
  // now (live): CW and RTTY the channel decoders reading a signal, of those
  // running, the bands and why some are off; FT8/FT4 and JS8 the senders of
  // the last minute; WSPR the stations of its newest cycle
  const live = st ? bandsDecoded(st) : [];
  const cwrt = (list, f) => {
    if (!list.length) return '–';
    const on = list.filter((b) => !f(b).paused), off = list.filter((b) => f(b).paused);
    const whys = [...new Set(off.map((b) => f(b).paused))];
    const offTxt = whys.map((w) => `${off.filter((b) => f(b).paused === w).length} off ${pausedShort(w)}`).join(' · ');
    const n = (g) => on.reduce((a, b) => a + (g(b) || 0), 0);
    const num = on.length ? fmt(n((b) => f(b).active)) : `<span class="${offClass(whys.includes('thermal') ? 'thermal' : whys[0])}">OFF</span>`;
    return `<b>${num}</b><small>${[on.length ? `of ${fmt(n((b) => f(b).decoders))} decoders` : '',
      `${on.length} of ${list.length} band${list.length === 1 ? '' : 's'}`, offTxt].filter(Boolean).join(' · ')}</small>`;
  };
  const rxSum = (o, k) => (o && o.on && o.rx ? o.rx.reduce((a, r) => a + (k(r) || 0), 0) : null);
  const ft8Now = rxSum(st && st.ft8, (r) => (r.active_ft8 || 0) + (r.active_ft4 || 0));
  const js8Now = rxSum(st && st.js8, (r) => r.active_js8);
  const wsNow = rxSum(st && st.wspr, (r) => r.active);
  // JTTY and OHF: the calls of their last 30 min (status.json recent)
  const recentN = (o) => (o && o.on && o.decoder && (o.dials || []).length ? new Set((o.recent || []).map((x) => `${x.call} ${x.band}`)).size : null);
  const jtNow = recentN(st && st.jtty), ohNow = recentN(st && st.ohf);
  const w24 = wspr.data && st && st.wspr && st.wspr.on ? wspr.data : null;
  const rows = [
    ['CW', 'cw', live.some((b) => b.cw !== false) || d.cw, cwrt(live.filter((b) => b.cw !== false), (b) => b), d.cw,
      'channel decoders reading running text (not noise) now, of all those running'],
    ['RTTY', 'rtty', live.some((b) => b.rtty) || d.rtty, cwrt(live.filter((b) => b.rtty), (b) => b.rtty), d.rtty,
      'channel decoders reading running text now, of all those running'],
    ['FT8', 'ft8', ft8Now != null || d.ft8, ft8Now == null ? '–' : `<b>${fmt(ft8Now)}</b><small>senders in the last minute</small>`, d.ft8,
      'FT8 and FT4: the stations heard sending in the last minute'],
    ['JS8', 'js8', js8Now != null || d.js8, js8Now == null ? '–' : `<b>${fmt(js8Now)}</b><small>senders in the last minute</small>`, d.js8,
      'JS8, every submode: the stations heard sending in the last minute'],
    ['WSPR', 'wspr', wsNow != null, wsNow == null ? '–' : `<b>${fmt(wsNow)}</b><small>stations, its newest cycle</small>`, null,
      'WSPR: the stations its newest 2-minute cycle decoded'],
    ['JTTY', 'jtty', jtNow != null || d.jtty, jtNow == null ? '–' : `<b>${fmt(jtNow)}</b><small>calls in 30 min</small>`, d.jtty,
      'JTTY: the calls spotted in the last 30 minutes'],
    ['OHF', 'ohf', ohNow != null || d.ohf, ohNow == null ? '–' : `<b>${fmt(ohNow)}</b><small>calls in 30 min</small>`, d.ohf,
      'OHF: the stations whose burst header was read in the last 30 minutes'],
  ].filter((r) => r[2]);
  const cell = (mm, k, mode) => {
    if (mode === 'WSPR') {                     // its own list, of 24 h
      if (!w24) return '–';
      const v = k === 'spots' ? w24.spots : (w24.stations || []).length;
      return `${fmt(v)}<small>24 h</small>`;
    }
    const v = all(mm, k);
    return v == null ? '–' : fmt(v);
  };
  $('#stats-modes').innerHTML = `<thead><tr><th>mode</th><th style="text-align:left">now</th>` +
    `<th title="spots sent in the range (FT8, JS8: the stations spotted; WSPR: its decodes of 24 h)">spots, ${span}</th>` +
    `<th title="calls that came into a band's station list in the range — every call read and validated, spotted or not (heard again after it dropped out: again); FT8, JS8: the senders that appeared, none from the band in the 10 min before; WSPR: its stations of 24 h">calls decoded, ${span}</th></tr></thead><tbody>` +
    rows.map(([m, cls, , now, mm, tip]) => `<tr class="${cls}"><td class="m"><i class="m-${cls}"></i>${m}</td>` +
      `<td class="now" title="${esc(tip)}">${now}</td><td>${cell(mm, 'spots', m)}</td><td>${cell(mm, 'stations', m)}</td></tr>`).join('') +
    '</tbody>';
  // the station: the telnet feed's clients (now, and over the range), the radio
  const cl = d.global.clients.filter((v) => v != null), streamed = mean(d.global.streaming);
  const clNow = st && st.feed_port ? st.feed_clients : null;
  const kv = (k, v, cls = '', tip = '') => `<span${tip ? ` title="${esc(tip)}"` : ''}>${esc(k)}</span><b class="${cls}">${v}</b>`;
  $('#stats-station').innerHTML = '<div class="k">Station</div><div class="sum-kv">' +
    kv('telnet clients now', clNow == null ? '<small>feed off</small>' : fmt(clNow)) +
    kv(`… mean · busiest, ${span}`, cl.length ? `${fmt(mean(cl), 1)} · ${fmt(Math.max(...cl), 1)}` : '–') +
    (st && st.rbn ? kv('RBN Aggregator now', fmt(st.rbn.clients)) : '') +
    kv('radio streamed', streamed == null ? '–' : `${fmt(100 * streamed)}<small>% of the time</small>`) +
    '</div>';
  renderLossSummary();
}
// What the decoders let go (Dan, 2026-11-28) in the last hour and the last
// 24 h, whatever range the charts show (Dan, 2026-11-30): a decoder that
// cannot keep up shows here — 0 everywhere is a machine that keeps up. Two
// small questions of their own (5-minute and hourly buckets); everyone sees
// it since 2026-12-09 (Dan) — an older server sends the series empty from
// outside the LAN, and then nothing more is asked. A share
// (%) is of the column's whole time — the mean of its minutes (Dan,
// 2026-12-02), its worst minute in the value's tip; a count is the sum, and
// over zero it stands with what it is a part of — "12 / 34.6k" (Dan,
// 2026-12-05: "samotné číslo nevypovídá, zda jde o polovinu nebo promile"):
// the row's total series (stats v12: blocks, cycles, periods handed over; the
// board's packets), where the whole column has it.
const lossH = { at: 0, h1: null, h24: null, busy: false };
function fetchLoss(force) {
  const g = stats.data && stats.data.global;
  if (!g || g.lost === null || lossH.busy || (!force && Date.now() - lossH.at < 30000)) return;
  lossH.busy = true;
  getJSON('stats.json?hours=1&step=5')
    .then((a) => getJSON('stats.json?hours=24&step=60').then((b) => { lossH.h1 = a; lossH.h24 = b; lossH.at = Date.now(); }))
    .catch(() => {})
    .finally(() => { lossH.busy = false; renderLossSummary(); });
}
// a total too long for its cell, short: 34 560 → "34.6k", 2 880 000 → "2.88M"
const fmtBig = (v) => {
  if (v < 10000) return fmt(v);
  const [d, u] = v < 999500 ? [1e3, 'k'] : v < 999.5e6 ? [1e6, 'M'] : [1e9, 'G'];
  const x = v / d;
  return `${x < 9.995 ? x.toFixed(2) : x < 99.95 ? x.toFixed(1) : x.toFixed(0)}${u}`;
};
// a part of a whole in %, with the digits its size needs
const fmtShare = (p) => (p >= 10 ? `${fmt(p)} %` : p >= 1 ? `${fmt(p, 1)} %` : p >= 0.01 ? `${fmt(p, 2)} %`
  : p >= 0.001 ? `${fmt(p, 3)} %` : 'under 0.001 %');
// one cell of the Losses table: the value and what it says, for its tip
// (g: a helper PC's series of the same names — stats.json workers, whist.h)
function lossCell(d, row, span, g = d.global) {
  if (!g) return null;
  const a = g[row.key];
  const idx = (a || []).map((v, i) => [v, i]).filter(([v]) => v != null);
  if (!idx.length) return null;
  // the bucket the worst of it fell in, in words
  const at = (i) => {
    const t = d.t0 + i * d.step_min * 60;
    return d.step_min >= 60 ? `in the hour from ${hmUtc(t)} UTC` : `in the ${d.step_min} min from ${hmUtc(t)} UTC`;
  };
  const [wv, wi] = idx.reduce((m, x) => (x[0] > m[0] ? x : m));
  const lines = [row.tip, ''];
  let v, of = null;
  if (row.pct) {
    const mm = (g[`${row.key}_mean`] || []).filter((x) => x != null);
    v = mm.length ? mean(mm) : wv;                     // an older build: the worst minute
    lines.push(`${span}: ${fmt(v, row.dp)} % of the time${mm.length ? ' (the mean of its minutes)' : ' — the worst minute'}`);
    if (wv > 0) lines.push(`the worst minute: ${fmt(wv, row.dp)} % (${at(wi)})`);
  } else {
    v = sum(idx.map(([x]) => x));
    // of how many: the total over the same buckets — only where each of them
    // has one (a history from before v0.11.2 has none: the bare count then)
    const tt = row.total && g[row.total];
    if (tt && idx.every(([, i]) => tt[i] != null)) {
      const t = sum(idx.map(([, i]) => tt[i]));
      if (t > 0 && t >= v) of = t;
    }
    lines.push(of == null ? `${span}: ${fmt(v)} ${row.unit} in all`
      : row.beside ? `${span}: ${fmt(v)} ${row.unit} while ${row.beside.replace('%', fmtBig(of))}`
      : `${span}: ${fmt(v)} of ${fmtBig(of)} ${row.unit}${v > 0 ? ` — ${fmtShare(100 * v / of)}` : ''}`);
    if (of == null && v > 0 && row.total) lines.push('of how many: counted from v0.11.2 on — shown once this whole column has it');
    if (wv > 0 && wv < v) lines.push(`the most: ${fmt(wv)} ${at(wi)}`);
    else if (wv > 0) lines.push(`all of it ${at(wi)}`);
  }
  if (v > 0 && row.why) lines.push('', row.why);
  return { v, of, tip: lines.join('\n') };
}
function renderLossSummary() {
  const box = $('#stats-losses');
  if (!box || !stats.data) return;
  if (stats.data.global.lost === null) {
    box.innerHTML = '<div class="k">Losses</div><div class="mut small">no losses recorded</div>';
    return;
  }
  const ROWS = [
    { label: 'IQ lost on the wire', key: 'lost', pct: true, dp: 3,
      tip: 'IQ frames lost between the radio and this PC, % of all frames',
      why: 'the network, the PC\'s UDP receive buffer (net.core.rmem_max) or a stall of the receiving thread' },
    { label: 'FT8/JS8/WSPR front ends dropped', key: 'digi_drop', pct: true, dp: 2,
      tip: 'IQ the FT8, JS8 and WSPR front ends could not take — their queue more than 2 s behind; % of their IQ (the worst front end of each minute)',
      why: 'the PC was too busy to filter the digital dials in time' },
    { label: 'CW/RTTY decoders dropped', key: 'pipe_drop', unit: 'blocks', total: 'pipe_blocks',
      tip: 'IQ blocks the CW and RTTY pipelines dropped because their thread was behind — a gap in that band\'s decoding',
      why: 'a wide band\'s threads were behind (automatic threads take more within seconds — a burst shorter than that, or a fixed count in Settings → Decoders → Threads per band, [decode] engine_threads; the Status table shows each band\'s), or the PC too busy (other programs, or too many bands and modes for its CPU)' },
    { label: 'CW v4 windows late', key: 'v4_late', pct: true, dp: 1,
      tip: 'CW v4 windows its workers could not run in time and skipped, % of all windows; the CW v4 guard pauses the quietest band when it lasts',
      why: 'more CW signals than the v4 workers manage ([decode] v4_workers), or the CPU busy with something else' },
    { label: 'FT8/FT4 cycles skipped', key: 'ft8_skip', unit: 'cycles', total: 'ft8_cycles',
      tip: 'FT8/FT4 cycles not decoded: the next one was ready while it still waited for a decoder',
      why: 'more FT8/FT4 dials than the decoders keep up with — [ft8] threads, or fewer dials (FT4) in Settings → Bands & modes' },
    { label: 'JS8 periods skipped', key: 'js8_skip', unit: 'periods', total: 'js8_periods',
      tip: 'JS8 periods not decoded: the next one was ready while it still waited for a decoder',
      why: 'the JS8 helpers behind — the CPU busy' },
    { label: 'Red Pitaya FIFO overflows', key: 'rp_ovf', unit: 'overflows', total: 'rp_pkts', beside: 'the board sent % packets',
      tip: 'the board\'s FIFO ran over: it could not send the IQ in time (an overflow loses a FIFO\'s worth of IQ, not one packet — the packets sent say how rare it is)',
      why: 'the board\'s CPU or its network link' },
  ];
  const a = lossH.h1, b = lossH.h24;
  if (!a || !b) {
    box.innerHTML = '<div class="k">Losses <small>the last hour · 24 h</small></div><div class="mut small">…</div>';
    fetchLoss(true);
    return;
  }
  const rows = ROWS.map((r) => [r, lossCell(a, r, 'the last hour'), lossCell(b, r, 'the last 24 h')])
    .filter(([, x, y]) => x || y);
  // the cluster's helper PCs: under a row, the part of it each one let go (their
  // IQ: what they lost on the way from this PC), in its colour — only where it
  // let go any (Dan, 2026-12-20)
  const wcol = Object.fromEntries(workerSeries(stats.data).map(({ n, color }) => [n, color]));
  const wnames = [...new Set([...Object.keys(a.workers || {}), ...Object.keys(b.workers || {})])].sort();
  const subs = (r) => wnames.map((n) => {
    const sp = (d, span) => {
      const c = lossCell(d, r, span, d.workers && d.workers[n]);
      if (c) c.tip = `${n}, a helper PC: ${r.key === 'lost' ? 'the IQ it lost on its way from this PC (the hub)' : 'its part of this'}\n\n${c.tip}`;
      return c;
    };
    return [n, sp(a, 'the last hour'), sp(b, 'the last 24 h')];
  }).filter(([, x, y]) => (x && x.v) || (y && y.v));
  const all = [];
  for (const r of ROWS) {              // a helper's IQ in the IQ's place, this PC's row or not
    const row = rows.find(([q]) => q === r);
    if (row) all.push(row);
    if (row || r.key === 'lost') for (const [n, x, y] of subs(r)) all.push([r, x, y, n]);
  }
  // a share too small for its digits says so ("< 0.01"), not "0.00" in amber
  // (Dan, 2026-12-04: a zero that is not green looked like a mistake)
  const tiny = (r, v) => v > 0 && v < Math.pow(10, -r.dp);
  // a count over zero: "/ of how many" after it (the total short: 34.6k, 2.88M)
  const show = (r, v, of) => (r.pct ? `${v === 0 ? '0' : tiny(r, v) ? `&lt;&#8202;${fmt(Math.pow(10, -r.dp), r.dp)}` : fmt(v, v < 0.1 ? r.dp : 1)}<small>%</small>`
    : `${fmt(v)}${v > 0 && of != null ? `<small class="of">/&#8202;${fmtBig(of)}</small>` : ''}${r.unit === 'blocks' ? '<small>blocks</small>' : ''}`);
  const cell = (r, c) => (c
    ? `<b class="${c.v === 0 ? 'ok' : 'warn'}" title="${esc(c.tip)}">${show(r, c.v, c.of)}</b>`
    : '<b title="nothing recorded in this time">–</b>');
  const clean = all.every(([, x, y]) => !(x && x.v) && !(y && y.v));
  const label = (r, n) => (!n ? `<span title="${esc(r.tip)}">${esc(r.label)}</span>`
    : `<span class="sub" title="${esc(`${n}, a helper PC — its part (Statistics → Workers)`)}"><i style="background:${wcol[n] || 'var(--text-2)'}"></i>${
      r.key === 'lost' ? `${esc(n)}: IQ lost from this PC` : r.pct ? `${esc(n)}'s own` : `of it on ${esc(n)}`}</span>`);
  box.innerHTML = '<div class="k">Losses</div>' + (all.length
    ? '<div class="sum-kv sum-kv3"><i></i><em title="the last 60 minutes">1 h</em><em title="the last 24 hours">24 h</em>' +
      all.map(([r, x, y, n]) => `${label(r, n)}${cell(r, x)}${cell(r, y)}`).join('') + '</div>' +
      (clean ? '<div class="small ok">nothing let go — the machine keeps up</div>'
        : '<div class="small mut">a share (%) is of the column\'s whole time, a count stands as “let go / of how many”; the worst minute is in its tip</div>')
    : '<div class="mut small">nothing recorded yet</div>');
}
// the ladder's rows: the highest band on top, 160 m at the bottom (as a
// band map stands); a band without a centre keeps its place at the end
function ladderOrder(bands) {
  return bands.map((b, i) => [b, i])
    .sort(([a, i], [b, j]) => (b.centre_hz || -1) - (a.centre_hz || -1) || i - j).map(([b]) => b);
}
// Every list of bands on the page stands as the ladder does: the highest
// band on top, 160 m at the bottom (Dan, 2026-11-30). A band by its name:
// its centre from the status, else what the name says (160m → 1.875 MHz,
// 70cm, 80m-2 just above 80m); a name that says nothing goes to the end.
function bandFreq(name) {
  const b = status && (status.bands || []).find((x) => x.band === name);
  if (b && b.centre_hz) return b.centre_hz;
  const m = /^(\d+(?:\.\d+)?)\s*(cm|m)(?:-(\d+))?$/i.exec(String(name || '').trim());
  if (!m) return -1;
  return 3e8 / (Number(m[1]) / (m[2].toLowerCase() === 'cm' ? 100 : 1)) + (m[3] ? Number(m[3]) : 0);
}
const topDown = (list, name = (x) => x) => list.map((v, i) => [v, i, bandFreq(name(v))])
  .sort((a, b) => b[2] - a[2] || a[1] - b[1]).map(([v]) => v);
// the band rotation now: "the set day is on, night from 16:10 UTC" (status.json rotation); '' without one
function rotWhen() {
  const r = status && status.rotation;
  return r ? `the set ${r.set} is on${r.next ? `, ${r.next.set} from ${hmUtc(r.next.at)} UTC` : ''}` : '';
}
// why the skimmer paused a band's mode on its own (status.json "paused")
function pausedText(why) {
  return why === 'rtty-adaptive' ? 'off: adaptive RTTY found no contest — on again for a test at the next full hour'
    : why === 'thermal' ? 'off: the CPU runs hot — the band with the fewest spots is paused until it cools'
    : why === 'v4-load' ? 'off: CW v4 cannot keep up — the v4 band with the fewest spots is paused until it can'
    : why === 'idle' ? 'off: no spot for a long time — parked (Settings → System → Closed bands), tested now and then; its slots off on IonoSpotter\'s own bitstream'
    : why === 'fpga-hot' ? 'off: the Red Pitaya\'s FPGA runs hot — the band with the fewest spots is paused (its slots off) until it cools'
    : why === 'rotation' ? `off: it rests in the band rotation — ${rotWhen() || 'another set is on now'} (Settings → Bands & modes → Band rotation)`
    : why === 'schedule' ? 'off: outside its schedule (Settings → Bands & modes → Modes and schedules) — on IonoSpotter\'s own bitstream its slots are off too'
    : `paused (${why})`;
}
// a pause in a few words (the bands table) and its cell's class: the thermal
// guard's in amber — it is what the operator must see — adaptive RTTY's grey
function pausedShort(why) {
  return why === 'thermal' ? '(CPU hot)' : why === 'rtty-adaptive' ? '(no contest)'
    : why === 'v4-load' ? '(v4 load)' : why === 'schedule' ? '(schedule)' : why === 'fpga-hot' ? '(FPGA hot)' : why === 'idle' ? '(closed)' : `(${why})`;
}
function offClass(why) { return why === 'thermal' || why === 'v4-load' || why === 'fpga-hot' ? 'off-hot' : 'mut'; }
// a band's mode paused right now (status.json), for the Statistics table
function pausedNow(band, mode) {
  const b = status && (status.bands || []).find((x) => x.band === band);
  if (!b) return null;
  // FT8 and JS8 are off with the band only when the thermal guard has it off, or it rests in the rotation
  if (mode === 'FT8' || mode === 'JS8') return [b.paused, b.rtty && b.rtty.paused].find((p) => p === 'thermal' || p === 'rotation') || null;
  return mode === 'CW' ? (b.cw !== false ? b.paused : null) : (b.rtty ? b.rtty.paused : null);
}
// the thermal guard, one line: the mean against the limit, the bands paused
// (each with the drop its pause brought and the mean it waits for)
function thermalText(t) {
  if (t.limit_c == null) {           // from outside: no temperatures, what it did
    const off = (t.shed || []).map((s) => esc(t.probe && t.probe.band === s.band ? t.probe.vs : s.band)).join(', ');
    return `on${t.state === 'hot' ? ' — the CPU runs hot' : ''}${off ? ` · paused: ${off}` : ''}`;
  }
  const m = t.mean_c == null ? '–' : `${fmt(t.mean_c, 1)} °C`;
  const pr = t.probe;
  const shed = (t.shed || []).map((s) => (pr && pr.band === s.band
    ? `${esc(s.band)} on test in place of ${esc(pr.vs)} till ${hmUtc(pr.until)}`
    : `${esc(s.band)} off${s.drop_c == null ? '' : ` (−${fmt(s.drop_c, 1)} °C)`}`) +
    `, back ≤ ${fmt(s.back_at_c, 1)} °C` +
    (s.test_at && !(pr && pr.band === s.band) ? `, test ${hmUtc(Math.max(s.test_at, Date.now() / 1000))}` : '')).join(' · ');
  return `${m} / ${fmt(t.limit_c, 1)} °C, ${t.average_min}-min mean` +
    (t.state === 'hot' ? ' — <span class="bad">over the limit</span>' : '') +
    // how close the next pause is: the seconds over in the last 5 min against the need
    (t.over_s ? ` · over ${fmt(t.over_s / 60, 1)} of 5 min (a pause at ${fmt(t.over_need_s / 60)})` : '') +
    (shed ? ` · ${shed}` : '');
}
// adaptive RTTY's state, one line: testing, on (a contest) or off till the hour
function rttyAdaptiveText(a) {
  const hm = (t) => { const x = new Date(t * 1000); return `${String(x.getUTCHours()).padStart(2, '0')}:${String(x.getUTCMinutes()).padStart(2, '0')}`; };
  const last = a.last == null ? '' : ` · last test ${fmt(a.last)} spots`;
  return a.state === 'test' ? `testing till ${hm(a.until)} UTC: ${fmt(a.count)} of > ${fmt(a.spots)} spots`
    : a.state === 'on' ? `on — a contest${last} · next test ${hm(a.until)} UTC`
    : `off — no contest${last} (> ${fmt(a.spots)} in ${a.minutes} min) · next test ${hm(a.until)} UTC`;
}
function sum(a) { return a.reduce((x, v) => x + (v || 0), 0); }
// CW and RTTY keep one colour each across Statistics (CSS --cw, --rtty)
function modeColor(m) { return SkTheme.c(`--${m}`); }
function mean(a) { const v = a.filter((x) => x != null); return v.length ? sum(v) / v.length : null; }

function renderStats() {
  const d = stats.data;
  if (!d) return;
  const t = Array.from({ length: d.n }, (_, i) => d.t0 + i * d.step_min * 60);
  const stepH = d.step_min / 60;
  const label = (i) => {
    const a = new Date(t[i] * 1000), b = new Date((t[i] + d.step_min * 60) * 1000);
    const f = (x) => `${String(x.getUTCHours()).padStart(2, '0')}:${String(x.getUTCMinutes()).padStart(2, '0')}`;
    const day = (x) => `${x.getUTCDate()}.${x.getUTCMonth() + 1}.${stats.hours > 2160 ? x.getUTCFullYear() : ''}`;
    return d.step_min >= 1440 || a.getUTCDate() !== b.getUTCDate() && d.step_min >= 360
      ? `${day(a)} ${f(a)} – ${day(b)} ${f(b)} UTC` : `${day(a)} ${f(a)}–${f(b)} UTC`;
  };
  // the night at the station (the grey line): where the map has its centre
  const site = status && typeof SkMap !== 'undefined' ? SkMap.site(status.locator, status.call) : null;
  stats.sited = !!site;
  Charts.setNight(stats.night);
  const x = { t, spanH: stats.hours, label, step: d.step_min * 60, site,
              sun: typeof SkMap !== 'undefined' ? { at: SkMap.subsolar, alt: SkMap.sunAlt } : null };
  stats.x = x;
  Ncdxf.draw();
  renderTimebar(d);
  const per = d.step_min % 1440 === 0 ? `${d.step_min / 1440}-day` : d.step_min % 60 === 0
    ? `${d.step_min / 60}-hour` : `${d.step_min}-minute`;
  $('#stats-note').textContent = `${per} buckets · times in UTC` +
    (d.res_min > 1 ? ` · kept as ${d.res_min === 60 ? 'hourly' : `${d.res_min}-minute`} records for this range` : '');

  // colour follows the band — its own, as on Status —, never its rank; CW up, RTTY down
  const perHour = (mm) => d.bands.map((b) => ({
    name: b, color: SkMap.bandColor(b),
    values: mm.spots[b].map((v) => v == null ? null : v / stepH),
  }));
  const series = perHour(d.cw);
  $('#legend-spots').replaceChildren(...series.map((s) => {
    const sp = document.createElement('span'); const i = document.createElement('i');
    i.style.background = s.color; sp.append(i, document.createTextNode(s.name)); return sp;
  }));
  const loading = (id, on) => $(id).classList.toggle('loading', on);
  Charts.mirror($('#chart-spots'), x,
    [{ name: 'CW', series, color: modeColor('cw') },
     ...(d.rtty ? [{ name: 'RTTY', series: perHour(d.rtty), color: modeColor('rtty') }] : [])],
    (v) => fmt(v, v < 10 && v % 1 ? 1 : 0), 160, stats.logY, stats.smooth);
  // FT8 + FT4 ([ft8]) and JS8 ([js8]): the digital modes, far more spots than
  // CW — a chart of their own below, FT8/FT4 up and JS8 down from one zero
  $('#ft8-spots').hidden = !d.ft8 && !d.js8;
  if (d.ft8 || d.js8) {
    $('#ft8-spots-sub').textContent = `${d.ft8 ? 'FT8 and FT4' : ''}${d.ft8 && d.js8 ? ' up, JS8 down from the same zero' : d.js8 ? 'JS8' : ''}` +
      ', on a scale of their own — each station that sent, spotted once a band in 10 min';
    Charts.mirror($('#chart-spots-ft8'), x,
      [...(d.ft8 ? [{ name: 'FT8/FT4', series: perHour(d.ft8), color: modeColor('ft8') }] : []),
       ...(d.js8 ? [{ name: 'JS8', series: perHour(d.js8), color: modeColor('js8') }] : [])],
      (v) => fmt(v, v < 10 && v % 1 ? 1 : 0), d.ft8 && d.js8 ? 160 : 110, stats.logY, stats.smooth);
  }
  // WSPR, JTTY and OHF (stats v13, Dan 2026-12-09; OHF v14, 2026-12-11: "přidej
  // k nějaké řídké statistice, třeba jtty"): a few spots an hour each — a chart
  // of their own, WSPR up, JTTY down from the zero and OHF up from the bottom
  // (2026-12-13, Dan: "jtty ma zustat jak je, ale ohf a byt zespoda nahoru"),
  // the two of the lower half on one scale
  const wj = [...(d.wspr ? [{ name: 'WSPR', series: perHour(d.wspr), color: modeColor('wspr') }] : []),
              ...(d.jtty ? [{ name: 'JTTY', series: perHour(d.jtty), color: modeColor('jtty') }] : []),
              ...(d.ohf ? [{ name: 'OHF', series: perHour(d.ohf), color: modeColor('ohf'), bottom: true }] : [])];
  $('#wj-spots').hidden = !wj.length;
  if (wj.length) {
    const facing = wj.length === 3;
    $('#wj-spots-sub').textContent = (facing ? 'WSPR up; JTTY down from the same zero, OHF up from the bottom, the two on one scale'
      : wj.length === 2 ? `${wj[0].name} up, ${wj[1].name} down from the same zero` : wj[0].name) +
      ', on a scale of their own — each call spotted once a band in 10 min';
    Charts.mirror($('#chart-spots-wj'), x, wj, (v) => fmt(v, v < 10 && v % 1 ? 1 : 0),
      wj.length > 1 ? 160 : 110, stats.logY, stats.smooth);
  }
  // a band's block: CW over RTTY (a mode the band does not decode: an empty
  // strip), both in one ramp — the strip's place says the mode, each its own scale
  const decoded = (mm, b) => mm && mm.active[b] && mm.active[b].some((v) => v != null) ? mm.active[b] : null;
  // the thermal guard's pauses: the band's share off per bucket (CW and RTTY
  // go together; an older history has none)
  const offOf = (b) => {
    const s = [d.cw, d.rtty, d.ft8, d.js8].map((mm) => (mm && mm.thermal && mm.thermal[b]) || []);
    const v = Array.from({ length: d.n }, (_, i) => Math.max(...s.map((x) => x[i] || 0)));
    return v.some((f) => f > 0) ? v : null;
  };
  const offs = Object.fromEntries(d.bands.map((b) => [b, offOf(b)]));
  // the CW v4 guard's pauses (the CPU behind; its CW only — Dan, 2026-12-02:
  // they were nowhere to be seen): amber over the band's CW strip
  const loadOf = (b) => {
    const v = d.cw && d.cw.load_shed && d.cw.load_shed[b];
    return v && v.some((f) => f > 0) ? v : null;
  };
  const loads = Object.fromEntries(d.bands.map((b) => [b, loadOf(b)]));
  const amax = Charts.heat($('#chart-active'), x, topDown(d.bands).map((b) => ({ name: b, off: offs[b], load: loads[b], parts: [
    { label: 'CW', color: modeColor('cw'), values: decoded(d.cw, b), lo: '--seq-lo', hi: '--seq-hi' },
    ...(d.rtty ? [{ label: 'RTTY', color: modeColor('rtty'), values: decoded(d.rtty, b), lo: '--seq-lo', hi: '--seq-hi' }] : []),
    // FT8: the stations heard sending a minute (it has no channel decoders)
    ...(d.ft8 ? [{ label: 'FT8', color: modeColor('ft8'), values: decoded(d.ft8, b), lo: '--seq-lo', hi: '--seq-hi' }] : []),
    ...(d.js8 ? [{ label: 'JS8', color: modeColor('js8'), values: decoded(d.js8, b), lo: '--seq-lo', hi: '--seq-hi' }] : []),
  ] })), (v) => fmt(v, 1), 'active decoders · FT8, JS8: stations heard a minute');
  // the same, all bands together, a line a mode (Dan, 2026-12-05: the heat
  // map shows where, not how many): log, FT8's senders beside CW's decoders
  const sumOf = (mm) => (mm ? Array.from({ length: d.n }, (_, i) => {
    let s = null;
    for (const b of d.bands) { const v = mm.active[b] && mm.active[b][i]; if (v != null) s = (s || 0) + v; }
    return s;
  }) : null);
  const sums = [['CW', d.cw, 'cw'], ['RTTY', d.rtty, 'rtty'], ['FT8/FT4', d.ft8, 'ft8'], ['JS8', d.js8, 'js8']]
    .map(([name, mm, k]) => ({ name, color: modeColor(k), values: sumOf(mm) }))
    .filter((s) => s.values && s.values.some((v) => v != null));
  $('#legend-active-sum').innerHTML = sums.map((s) => `<span><i style="background:${s.color}"></i>${esc(s.name)}</span>`).join('');
  Charts.lines($('#chart-active-sum'), x, sums, { height: 130, fmtV: (v) => fmt(v, v < 10 && v % 1 ? 1 : 0),
    fmtTick: (v) => fmt(v) });
  const span = (l) => (amax[l] ? ` <span class="mut">0–${fmt(amax[l], amax[l] < 10 ? 1 : 0)}</span>` : '');
  $('#legend-active').innerHTML = '<span><i class="ramp" style="background:linear-gradient(90deg,var(--seq-lo),var(--seq-hi))"></i>' +
    `CW${span('CW')}${d.rtty ? ` · RTTY${span('RTTY')}` : ''}` +
    `${d.ft8 ? ` · FT8/FT4: the stations heard sending a minute${span('FT8')}` : ''}` +
    `${d.js8 ? ` · JS8: the stations heard sending a minute${span('JS8')}` : ''}</span>` +
    (Object.values(offs).some((v) => v) ? '<span><i style="background:var(--bad);opacity:.3"></i>off — paused by the thermal guard</span>' : '') +
    (Object.values(loads).some((v) => v) ? '<span><i style="background:var(--warn);opacity:.5"></i>CW off — paused by the CW v4 guard (the CPU behind)</span>' : '');
  // CPU: the CW and RTTY pipelines' threads and the rest of the process, stacked
  // under the total (history before the split has the total line only)
  const g = d.global;
  // from outside the LAN the history comes without IQ lost (null); a
  // history without the CPU load too shows the temperature alone
  $('#card-cpu').hidden = !g.cpu && !g.cpu_temp;
  if (g.cpu || g.cpu_temp) renderCpu(d, x, g);
  renderRp(x, g);
  renderMem(x, g, workerSeries(d));
  renderDisk(x, d.disk);
  renderShareHist(x, d.share);
  renderPassedOn();
  ['#chart-spots', '#chart-active', '#chart-cpu', '#chart-temp', '#chart-mem', '#chart-disk'].forEach((id) => loading(id, false));
  renderStatsTables(d);
}
// the cluster's workers' machines (whist.h; Dan, 2026-12-16: "všechno by
// mělo být vidět v main, například teplota sub CPU"): what each worker told
// this hub every minute — to everyone since 2026-12-21, its memory at home
// only. The workers whose machine this hub keeps: name, colour (the Workers
// table's, the losses chart's hatching), history — each a line in the CPU,
// temperature and Memory charts beside this PC's (Dan, 2026-12-17: one chart
// of temperatures, not the hub's twice; 2026-12-22: the load and memory too,
// every line named at the right)
// every line, the hatching and the Losses table's rows in the worker's colour:
// magenta, cyan first — the hues the layers under them do not have (CW's light
// blue, the program's blue in Memory, FT8's violet, the temperature's green
// and amber: a worker's line on the same hue vanished into the layer); magenta
// first since 2026-12-25 (Dan: cyan beside this PC's green temperature
// "splývají" — the two lines ran into one)
const WORKER_HUES = [4, 5, 1, 0, 6, 2, 3, 7];
const workerSeries = (d) => Object.keys(d.workers || {}).map((n, i) => ({ n, color: Charts.seriesColor(WORKER_HUES[i % 8]), s: d.workers[n] }));
// the shared IQ in time (share_hist.h): stats.json "share" — the LAN and
// the manager only (from outside the card stays hidden)
function renderShareHist(x, s) {
  $('#card-share').hidden = !s;
  if (!s) return;
  const css = SkTheme.c;
  const cP = Charts.seriesColor(0), cR = Charts.seriesColor(1), cD = Charts.seriesColor(2), cM = Charts.seriesColor(7);
  const lineKey = (c, t) => `<span><i class="line" style="border-color:${c};opacity:1"></i>${t}</span>`;
  $('#legend-share-use').innerHTML = lineKey(cP, 'programs') + lineKey(cR, 'their receivers');
  Charts.line($('#chart-share-use'), x, s.clients, { name: 'programs', color: cP, fmtV: (v) => fmt(v), fmtTick: (v) => fmt(v),
    height: 100, minSpan: 10, more: [{ name: 'their receivers', color: cR, values: s.rx }] });
  const ddc = s.ddc || s.cpu.map(() => null);
  const layers = [
    { name: 'the DDC (receivers off a band\'s centre or rate)', color: cD, values: ddc },
    { name: 'the rest (the packets, the sends)', color: css('--axis'),
      values: s.cpu.map((v, i) => (v == null ? null : Math.max(0, v - (ddc[i] || 0)))) },
  ];
  $('#legend-share-load').innerHTML = layers.map((l) => `<span><i style="background:${l.color}"></i>${esc(l.name)}</span>`).join('') +
    '<span><i class="line"></i>its thread, all</span>' + lineKey(cM, 'Mb/s sent (right)');
  Charts.area($('#chart-share-load'), x, layers, s.cpu, (v) => `${fmt(v, v < 10 ? 2 : 1)} %`, 'its thread, % of a core',
    { name: 'Mb/s sent', values: s.mbps, color: cM, fmtV: (v) => `${fmt(v, v < 10 ? 2 : 1)} Mb/s`, fmtTick: (v) => `${+v.toPrecision(2)}` });
  const any = (a) => a && a.some((v) => v);
  $('#share-short').hidden = !any(s.zeros) && !any(s.late);
  if ($('#share-short').hidden) return;
  const cZ = css('--warn'), cL = css('--bad');
  $('#legend-share-short').innerHTML = lineKey(cZ, 'zeros') + lineKey(cL, 'packets skipped, the worst minute');
  Charts.line($('#chart-share-short'), x, s.zeros, { name: 'zeros', color: cZ, fmtV: (v) => `${fmt(v, 2)} %`,
    fmtTick: (v) => `${fmt(v)} %`, height: 100, minSpan: 10, more: [{ name: 'packets skipped, the worst minute', color: cL, values: s.late }] });
}
// One chart a quantity (Dan, 2026-12-22: "sjednotit více křivek stejných
// hodnot do jednoho grafu s popiskami vpravo"): the workers' load is a line
// in the CPU chart, their temperature in the temperature chart, their memory
// in the Memory card's, each named at the right where it ends; this PC's IQ
// lost went to "What the decoders let go", beside the workers' (the right
// margin holds the names now); Statistics → Workers is their table, now.
function renderCpu(d, x, g) {
  const ws = workerSeries(d);
  $('#cpu-load').hidden = !g.cpu;
  $('#cpu-h').textContent = g.cpu ? (ws.length ? 'CPU and its temperature, this PC and the workers' : 'CPU and its temperature')
    : 'CPU temperature';
  $('#cpu-sub').textContent = g.cpu
    ? 'CPU in % of one core: this PC\'s stacked by what takes it' +
      (ws.length ? ', each worker\'s a line (its process and its helper decoders)' : '') +
      '; below, the hottest CPU sensor in the hottest minute of each bucket' +
      (ws.length ? ' — every line named at the right where it ends' : '') +
      '. IQ lost on the wire: in "What the decoders let go", while the range has any'
    : 'the hottest CPU sensor in the hottest minute of each bucket — over the thermal guard\'s limit the ' +
      'band with the fewest spots goes OFF until the CPU cools';
  if (g.cpu) renderLoad(x, g, ws);
  renderTemp(x, g, ws);
  renderLoss(x, g, ws);
}
// what the decoders let go, over time (Dan, 2026-11-28): only while the
// range has any (to everyone since 2026-12-09, as the Losses table)
// The cluster's helper PCs (Dan, 2026-12-20: "zobrazují se někde losses na
// workerech, asi stačí v grafu jiná barva a vysvětlivky"): what each one's
// decoders let go, in its colour (the one of Statistics → Workers), stacked
// on this PC's; the hub's own series hold them summed (hub_min), so this
// PC's part is the rest. A helper's IQ lost on its way from this PC dashed
// at the right. stats.json's workers (whist.h). This PC's own IQ lost on the
// wire (the Red Pitaya's packets) dashed beside them since 2026-12-22 — it
// left the CPU chart, whose right margin names the PCs' lines now.
const LOSS_COUNTS = ['pipe_drop', 'ft8_skip', 'js8_skip'];
function renderLoss(x, g, ws) {
  const nul = x.t.map(() => null), css = SkTheme.c;
  const any = (a) => a && a.some((v) => v);
  const helpers = (ws || []).filter(({ s }) => LOSS_COUNTS.some((k) => any(s[k])) || any(s.lost));
  const wk = (k, i) => helpers.reduce((a, { s }) => a + ((s[k] && s[k][i]) || 0), 0);
  const own = (k) => (g[k] ? g[k].map((v, i) => (v == null ? null : Math.max(0, v - wk(k, i)))) : nul);
  const here = helpers.length ? ' — this PC' : '';
  const layers = [
    { name: `CW/RTTY blocks dropped${here}`, color: modeColor('cw'), values: own('pipe_drop') },
    { name: `FT8/FT4 cycles skipped${here}`, color: modeColor('ft8'), values: own('ft8_skip') },
    { name: `JS8 periods skipped${here}`, color: modeColor('js8'), values: own('js8_skip') },
    { name: 'Red Pitaya FIFO overflows', color: css('--bad'), values: g.rp_ovf || nul },
  ].filter((l) => any(l.values));
  // a helper's layer: its blocks, cycles and periods together (each in the tip's rows)
  const hl = helpers.map(({ n, color, s }) => ({
    n, color, s,
    values: x.t.map((_, i) => (LOSS_COUNTS.every((k) => !s[k] || s[k][i] == null)
      ? (LOSS_COUNTS.some((k) => g[k] && g[k][i] != null) ? 0 : null)
      : LOSS_COUNTS.reduce((a, k) => a + ((s[k] && s[k][i]) || 0), 0))),
  })).filter((h) => any(h.values));
  for (const h of hl) layers.push({ name: `${h.n} (helper): its decoders`, color: h.color, values: h.values, hatch: true });
  const dd = g.digi_drop || nul;
  const wlost = [
    ...(any(g.lost) ? [{ name: 'IQ lost on the wire — this PC, from the radio, worst minute', color: css('--text'), values: g.lost, dash: '2 3' }] : []),
    ...helpers.filter(({ s }) => any(s.lost))
      .map(({ n, color, s }) => ({ name: `${n} (helper): IQ lost from this PC, worst minute`, color, values: s.lost, dash: '5 4' })),
  ];
  $('#card-loss').hidden = !layers.length && !any(dd) && !wlost.length;
  if ($('#card-loss').hidden) return;
  const right = Charts.seriesColor(7);
  const sw = (l) => (l.hatch ? `repeating-linear-gradient(45deg, ${l.color} 0 2px, transparent 2px 4px); outline: 1px solid ${l.color}` : l.color);
  $('#legend-loss').innerHTML = layers.map((l) => `<span><i style="background:${sw(l)}"></i>${esc(l.name)}</span>`).join('') +
    `<span><i class="line" style="border-color:${right};opacity:1"></i>FT8/JS8/WSPR front ends dropped, worst minute (right)</span>` +
    wlost.map((l) => `<span><i class="line dash" style="border-color:${l.color};opacity:1"></i>${esc(l.name)} (right)</span>`).join('') +
    (helpers.length ? `<span class="mut">a helper PC's part hatched in its colour (Statistics → Workers), stacked on this PC's —
      ${hl.length ? 'its CW/RTTY blocks, FT8/FT4 cycles and JS8 periods apart in the tip' : 'its decoders let go nothing here'}</span>` : '');
  const tot = x.t.map((_, i) => (layers.every((l) => l.values[i] == null) ? null : layers.reduce((a, l) => a + (l.values[i] || 0), 0)));
  // the tip: each helper's three kinds apart
  const KIND = { pipe_drop: 'CW/RTTY blocks', ft8_skip: 'FT8/FT4 cycles', js8_skip: 'JS8 periods' };
  const tipRows = hl.flatMap((h) => LOSS_COUNTS.filter((k) => any(h.s[k]))
    .map((k) => ({ name: `… ${h.n}: ${KIND[k]}`, values: h.s[k], fmtV: (v) => fmt(v) })));
  Charts.area($('#chart-loss'), x, layers.length ? layers : [{ name: '', color: 'transparent', values: x.t.map(() => 0) }],
    layers.length ? tot : x.t.map(() => 0), (v) => fmt(v), 'let go, all',
    { name: 'front ends dropped, worst minute', values: dd, color: right, fmtV: (v) => `${fmt(v, 2)} %`, fmtTick: (v) => `${+v.toPrecision(2)} %`,
      more: wlost.map((l) => ({ ...l, fmtV: (v) => `${fmt(v, 3)} %` })) },
    { tipRows });
}
function renderLoad(x, g, ws) {
  const cpuCw = g.cpu_cw || g.cpu.map(() => null), cpuRt = g.cpu_rtty || g.cpu.map(() => null);
  const anyRt = cpuRt.some((v) => v != null);
  // the helper programs (ionospotter-ft8d, ionospotter-js8d, ionospotter-wsprd, and since
  // v0.11.2 ionospotter-jttyd, which never ends) run beside the process: on top of it, and in "all"
  const help = g.cpu_helpers || g.cpu.map(() => null), anyHelp = help.some((v) => v != null);
  const layers = [
    { name: 'CW decoders', color: modeColor('cw'), values: cpuCw },
    ...(anyRt ? [{ name: 'RTTY decoders', color: modeColor('rtty'), values: cpuRt }] : []),
    { name: 'rest (IQ in, feed, web)', color: SkTheme.c('--axis'),
      values: g.cpu.map((v, i) => v == null || cpuCw[i] == null ? null
        : Math.max(0, v - cpuCw[i] - (anyRt ? cpuRt[i] || 0 : 0))) },
    ...(anyHelp ? [{ name: 'FT8, JS8, WSPR, JTTY and OHF decoders (helper programs)', color: modeColor('ft8'), values: help }] : []),
  ];
  const all = anyHelp ? g.cpu.map((v, i) => (v == null ? null : v + (help[i] || 0))) : g.cpu;
  // each worker: its process and its helper decoders, % of one core as this
  // PC's "all"; the tip says it of its CPUs too (whist.h cpus, its last)
  const wl = (ws || []).map(({ n, color, s }) => {
    const v = s.cpu ? s.cpu.map((c, i) => (c == null ? null : c + ((s.cpu_helpers && s.cpu_helpers[i]) || 0))) : null;
    return { name: n, color, values: v,
      fmtV: (y, i) => {
        let c = null;
        for (let k = i; k >= 0 && c == null; k--) c = s.cpus && s.cpus[k];
        return `${fmt(y)} %${c ? ` · ${fmt(y / c, y / c < 10 ? 1 : 0)} % of its ${c} CPUs` : ''}`;
      } };
  }).filter((q) => q.values && q.values.some((y) => y != null));
  $('#legend-cpu').innerHTML = layers.map((l) => `<span><i style="background:${l.color}"></i>${esc(l.name)}</span>`).join('') +
    `<span><i class="line"></i>${wl.length ? 'this PC, all' : 'all'}</span>` +
    (wl.length ? '<span class="mut">a line a worker, named at the right</span>' : '');
  Charts.area($('#chart-cpu'), x, layers, all, (v) => `${fmt(v)} %`, wl.length ? 'this PC, all, % of a core' : 'CPU, all, % of a core',
    undefined, wl.length ? { more: wl, ends: { name: 'this PC' } } : {});
}
// the memory IonoSpotter takes (memuse.c; Dan, 2026-12-19: "karta Paměť"):
// stats.json's mem_* series (v15, MiB, a minute's reading; null from outside —
// the card stays hidden there), the now from status.json's memory. The
// process's anonymous memory, resident and in swap, split by malloc's
// mallinfo2: what the program holds (in use), what malloc keeps for nobody
// after a peak (free), the rest (outside malloc: stacks, …); its helper
// programs on top; the service's cgroup limit dashed (hra3 2026-12-17: a 3 G
// MemoryHigh under a 6.5 G process swapped and dropped 48 k blocks). The
// process in swap a dashed line on the same scale, each worker's total a
// line (Dan, 2026-12-22: one chart a quantity), named at the right.
function renderMem(x, g, ws) {
  const has = (a) => a && a.some((v) => v != null);
  $('#card-mem').hidden = !has(g.mem_anon);
  if ($('#card-mem').hidden) return;
  const css = SkTheme.c;
  const nul = x.t.map(() => null);
  const used = g.mem_used || nul, free = g.mem_free || nul, swap = g.mem_swap || nul, helpers = g.mem_helpers || nul;
  const lim = g.mem_limit || nul, huge = g.mem_huge || nul, cg = g.mem_cgroup || nul;
  const proc = g.mem_anon.map((v, i) => (v == null ? null : v + (swap[i] || 0)));
  // malloc counts what it handed out, pages never written too (a calloc'd
  // ring not yet filled): the parts are cut to what the process has
  const split = (u, f, p) => {
    if (p == null || u == null || f == null) return [null, null, null];
    const uu = Math.min(u, p), ff = Math.min(f, p - uu);
    return [uu, ff, p - uu - ff];
  };
  const parts = proc.map((v, i) => split(used[i], free[i], v));
  const [usedC, freeC, rest] = [0, 1, 2].map((k) => parts.map((q) => q[k]));
  const tot = proc.map((v, i) => (v == null ? null : v + (helpers[i] || 0)));
  const limNow = [...lim].reverse().find((v) => v != null);
  // each worker: what its IonoSpotter takes, the process resident and in swap
  // with its helper decoders (whist.h mem_*, MiB — null from outside)
  const memOf = (s) => (s && s.mem_anon ? s.mem_anon.map((v, i) => (v == null ? null
    : v + ((s.mem_swap && s.mem_swap[i]) || 0) + ((s.mem_helpers && s.mem_helpers[i]) || 0))) : null);
  const wm = (ws || []).map(({ n, color, s }) => ({ name: n, color, values: memOf(s) })).filter((q) => has(q.values));
  const top = Math.max(limNow || 0, ...tot.filter((v) => v != null), ...wm.flatMap((q) => q.values.filter((v) => v != null)));
  const [div, unit] = top >= 1024 ? [1024, 'GiB'] : [1, 'MiB'];
  const U = (a) => a.map((v) => (v == null ? null : v / div));
  const fv = (v) => `${fmt(v, unit === 'GiB' ? (v < 10 ? 2 : 1) : 0)} ${unit}`;
  const mib = (v) => (v >= 1024 ? `${fmt(v / 1024, v < 10240 ? 2 : 1)} GiB` : `${fmt(v, 0)} MiB`);
  const m = status && status.memory, B = (b) => (b == null ? null : b / 1048576);
  const now = (b) => (m && b != null ? ` <span class="mut">${mib(B(b))}</span>` : '');
  const mp = m && m.rss_anon != null ? split(m.in_use, m.free, m.rss_anon + (m.swap || 0)) : [null, null, null];
  const layers = [
    { name: 'held by the program (malloc: in use)', color: Charts.seriesColor(0), values: U(usedC), now: mp[0] },
    { name: 'kept by malloc for nobody (free after a peak)', color: css('--warn'), values: U(freeC), opacity: 0.6, now: mp[1] },
    { name: 'the rest of the process (outside malloc)', color: css('--axis'), values: U(rest), now: mp[2] },
    { name: 'its helper programs (FT8, JS8, JTTY, OHF, WSPR … decoders)', color: modeColor('ft8'), values: U(helpers), now: m && m.helpers },
  ];
  const anySwap = swap.some((v) => v);
  const bad = css('--bad');
  $('#mem-sub').textContent = `this PC's memory IonoSpotter takes, in ${unit}, stacked: what the program holds, what malloc ` +
    'keeps for nobody after a peak (it is not given back to the system), the rest of the process, its helper programs' +
    (anySwap ? '; the process in swap, a dashed line' : '') + (limNow != null ? '; dashed across, the service\'s memory limit' : '') +
    (wm.length ? '; each worker\'s IonoSpotter — the process resident and in swap with its helper decoders — a line, ' +
      'every line named at the right where it ends' : '') +
    ' — a reading a minute, a bucket\'s mean, shown only at home';
  const nowAll = m && m.rss_anon != null ? m.rss_anon + (m.swap || 0) + (m.helpers || 0) : null;
  $('#legend-mem').innerHTML = layers.map((l) => `<span><i style="background:${l.color}"></i>${esc(l.name)}${now(l.now)}</span>`).join('') +
    `<span><i class="line"></i>${wm.length ? 'this PC, all' : 'all'}${nowAll != null ? ` <b>${mib(B(nowAll))}</b>` : ''}</span>` +
    (anySwap || (m && m.swap) ? `<span><i class="line dash" style="border-color:${bad};opacity:1"></i>the process in swap${now(m && m.swap)}</span>` : '') +
    (m && m.anon_huge != null ? `<span class="mut">in huge pages ${mib(B(m.anon_huge))}</span>` : '') +
    (limNow != null ? `<span><i class="line dash" style="border-color:${bad};opacity:1"></i>the service's limit ${mib(limNow)}` +
      (m && m.cgroup != null ? ` <span class="mut">its cgroup now ${mib(B(m.cgroup))}, the page cache too</span>` : '') + '</span>' : '') +
    (wm.length ? '<span class="mut">a line a worker, named at the right</span>' : '');
  const more = [
    ...(anySwap ? [{ name: wm.length ? 'in swap' : 'the process in swap', color: bad, values: U(swap), dash: '4 3',
      fmtV: (v) => mib(v * div) }] : []),
    ...wm.map((q) => ({ ...q, values: U(q.values) })),
  ];
  Charts.area($('#chart-mem'), x, layers, U(tot), fv, wm.length ? 'this PC, IonoSpotter, all' : 'IonoSpotter, all', undefined,
    { more, ends: wm.length ? { name: 'this PC' } : null,
      mark: limNow != null ? { value: limNow / div, label: `limit ${mib(limNow)}` } : null,
      tipRows: [
        { name: 'of the process in huge pages', values: huge, fmtV: mib },
        { name: 'its cgroup, the page cache too (highest)', values: cg, fmtV: mib },
        { name: 'the service\'s limit', values: lim, fmtV: mib },
        ...(anySwap ? [] : [{ name: 'the process in swap', values: swap, fmtV: mib }]),
      ] });
}
// the disk IonoSpotter's data takes (diskuse.c; Dan, 2026-12-09): stats.json
// carries it to the LAN and the manager only — a visitor from outside never
// gets "disk", the card stays hidden
const DISK_CATS = [
  ['record', 'IQ recordings'], ['datalog', 'data for development'], ['db', 'spot database'],
  ['analysis', 'analysis database'], ['archive', 'spot archive'], ['ohf', 'OHF messages and files'],
  ['stats', 'statistics and histories'],
  ['other', 'the rest of its state (spot log, lists, VOACAP …)'],
];
function renderDisk(x, k) {
  $('#card-disk').hidden = !k;
  if (!k) return;
  const cats = DISK_CATS.filter(([c]) => k[c] && (k[c].some((v) => v) || (k.now && k.now[c])));
  const tot = x.t.map((_, i) => (cats.some(([c]) => k[c][i] == null) ? null : cats.reduce((a, [c]) => a + k[c][i], 0)));
  const nowAll = k.now ? cats.reduce((a, [c]) => a + (k.now[c] || 0), 0) : 0;
  const top = Math.max(nowAll, ...tot.filter((v) => v != null));
  const [div, unit] = top >= 1e12 ? [1e12, 'TB'] : top >= 1e9 ? [1e9, 'GB'] : [1e6, 'MB'];
  const dec = (v) => (v < 10 ? 2 : v < 100 ? 1 : 0);
  const fv = (v) => `${fmt(v, dec(v))} ${unit}`;
  $('#disk-sub').textContent = `what IonoSpotter's own data takes on the disk, stacked, in ${unit} (left); the space ` +
    'left on the disk that holds its state, in GB (right) — measured every 10 minutes, shown only at home';
  const gb = (b) => (b >= 1e12 ? `${fmt(b / 1e12, 2)} TB` : b >= 1e9 ? `${fmt(b / 1e9, b < 1e10 ? 2 : 1)} GB` : `${fmt(b / 1e6, 0)} MB`);
  const layers = cats.map(([c, name], i) => ({
    name, color: Charts.seriesColor(i), values: k[c].map((v) => (v == null ? null : v / div)) }));
  const free = (k.free || []).map((v) => (v == null ? null : v / 1e9));
  const right = Charts.seriesColor(7);
  const n = k.now;
  // the whole disk (one scale, its size: ours, the rest used, free — how full
  // it is, at a glance) or the data alone (each axis its own highest: how
  // ours grows); the whole disk only where everything lies on one disk
  const oneFs = !(n && n.fs && n.fs.length > 1) && (k.total || []).some((v) => v);
  const whole = oneFs && stats.diskView !== 'data';
  const seg = $('#disk-view');
  if (seg) {
    seg.hidden = !oneFs;
    for (const b of seg.querySelectorAll('button')) b.classList.toggle('on', (b.dataset.v === 'data') !== whole);
  }
  // the file systems now: where each category lies, when they are not all on one
  const fsNote = n && n.fs && n.fs.length > 1
    ? ' · ' + n.fs.map((f) => `${f.cats.map((c) => (DISK_CATS.find(([d]) => d === c) || [c, c])[1]).join(', ')}: ` +
      `${gb(f.free)} free of ${gb(f.total)}`).join(' · ') : '';
  $('#legend-disk').innerHTML = layers.map((l, i) => `<span><i style="background:${l.color}"></i>${esc(l.name)}` +
      (n ? ` <span class="mut">${gb(n[cats[i][0]] || 0)}</span>` : '') + '</span>').join('') +
    `<span><i class="line"></i>all${n ? ` <b>${gb(nowAll)}</b>` : ''}</span>` +
    `<span><i class="line" style="border-color:${right};opacity:1"></i>free on the disk (right)` +
    (n && n.total ? ` <b>${gb(n.free)}</b> of ${gb(n.total)} (${fmt((100 * n.free) / n.total)} %)` : '') + '</span>' +
    (fsNote ? `<span class="mut">${esc(fsNote.slice(3))}</span>` : '');
  if (whole) {
    const size = Math.max(...k.total.filter((v) => v));           // in % of the disk: the scale 0–100
    const G = (v) => (v == null ? null : (100 * v) / size), fg = (p) => `${gb((p * size) / 100)} · ${fmt(p, p < 10 ? 1 : 0)} %`;
    const rest = x.t.map((_, i) => (tot[i] == null || !k.total[i] || k.free[i] == null ? null
      : Math.max(0, k.total[i] - k.free[i] - tot[i])));
    const ours = cats.map(([c, name], i) => ({ name, color: Charts.seriesColor(i), values: k[c].map(G) }));
    const used = x.t.map((_, i) => (rest[i] == null ? null : (100 * (tot[i] + rest[i])) / size));
    $('#disk-sub').textContent = `the disk that holds IonoSpotter's state, in % of its ${gb(size)}: IonoSpotter's own data ` +
      '(coloured), the rest of what is used (grey), free (above, faint) — measured every 10 minutes, shown only at home';
    $('#legend-disk').innerHTML = ours.map((l, i) => `<span><i style="background:${l.color}"></i>${esc(l.name)}` +
        (n ? ` <span class="mut">${gb(n[cats[i][0]] || 0)}</span>` : '') + '</span>').join('') +
      `<span><i style="background:var(--text-2)"></i>other programs and the system${n && n.total
        ? ` <span class="mut">${gb(Math.max(0, n.total - n.free - nowAll))}</span>` : ''}</span>` +
      `<span><i class="line"></i>used${n && n.total ? ` <b>${gb(n.total - n.free)}</b> of ${gb(n.total)} ` +
        `(${fmt((100 * (n.total - n.free)) / n.total)} %) · free <b>${gb(n.free)}</b>` : ''}</span>`;
    Charts.area($('#chart-disk'), x, [...ours,
      { name: 'other programs and the system', color: SkTheme.c('--text-2'),
        values: rest.map(G), opacity: 0.45 },
      { name: 'free', color: right, values: (k.free || []).map(G), opacity: 0.12 }],
    used, fg, 'used on the disk', null, { yMax: 100 });
    return;
  }
  Charts.area($('#chart-disk'), x, layers.length ? layers : [{ name: '', color: 'transparent', values: x.t.map(() => 0) }],
    tot.map((v) => (v == null ? null : v / div)), fv, `IonoSpotter's data, all, ${unit}`,
    { name: 'free on the disk', values: free, color: right, fmtV: (v) => `${fmt(v, dec(v))} GB`,
      fmtTick: (v) => `${+v.toPrecision(3)} GB` });
}
stats.diskView = (() => { try { return localStorage.getItem('skdisk') || 'disk'; } catch (e) { return 'disk'; } })();
on('#disk-view', 'click', (e) => {
  const b = e.target.closest('button[data-v]');
  if (!b) return;
  stats.diskView = b.dataset.v;
  try { localStorage.setItem('skdisk', stats.diskView); } catch (err) { /* private window */ }
  renderStats();
});
// what the igate sent on (stats.json "igate", igate_hist.c; Dan, 2026-12-26):
// kept by the UTC day over restarts, whatever the range above — with where to
// see it. Drawn at every status too (the state, "min ago"): only when changed.
function renderPassedOn() {
  const k = stats.data && stats.data.igate;
  $('#card-igate').hidden = !k;
  if (!k) return;
  const s = status || {}, a = s.aprsis, sh = s.sondehub, od = s.ohfd_org;
  const put = (id, h) => { const el = $(id); if (el.dataset.h !== h) { el.dataset.h = h; el.innerHTML = h; } };
  const day = (back) => new Date(Date.now() - back * 864e5).toISOString().slice(0, 10);
  const utc = (t) => `${new Date(t * 1000).toISOString().slice(0, 16).replace('T', ' ')} UTC`;
  const off = (x) => (x ? `<span class="warn">not sending</span> <span class="mut">${esc(x.why || '')}</span>` : '<span class="mut">off</span>');
  const on = (c, how) => `<span class="ok">${how}</span> as <b>${esc(c || '')}</b>`;
  // [to, its columns in the counts, its state now, where to see it, the parts of its total]
  const rows = [
    ['APRS-IS', [0, 1], a, !a || a.state === 'off' ? off(a) : a.state === 'verified' ? on(a.call, 'logged in')
      : a.state === 'unverified' ? '<span class="bad">passcode refused</span>' : `<span class="warn">${esc(a.state || 'connecting')}</span>`,
    [a && a.call ? `https://aprs.fi/info/a/${encodeURIComponent(a.call)}` : 'https://aprs.fi', a && a.call ? `${a.call} on aprs.fi` : 'aprs.fi'],
    (n) => (n[0] || n[1] ? `OHF ${fmt(n[0])} · JS8 ${fmt(n[1])}` : '')],
    ['SondeHub', [2], sh, !sh || sh.state === 'off' ? off(sh) : on(sh.uploader, 'on'),
      ['https://amateur.sondehub.org', 'amateur.sondehub.org'], () => ''],
    ['ohfd.org', [3, 4], od, !od || od.state === 'off' ? off(od) : od.state === 'online' ? on(od.call, 'online')
      : od.state === 'idle' ? '<span class="mut">waiting: OHFD not scanned now</span>'
      : `<span class="${od.state === 'refused' ? 'bad' : 'warn'}">${esc(od.state || 'starting')}</span>`,
    ['https://ohfd.org', 'ohfd.org'], (n) => (n[4] ? `${fmt(n[4])} it had already` : '')],
  ];
  const since = (from, ix) => k.days.reduce((q, d) => (d[0] >= from ? q + ix.reduce((p, i) => p + d[i + 1], 0) : q), 0);
  const last = (ix, x) => {
    const t = Math.max(...ix.map((i) => k.last[i] || 0));
    if (!t) return '<span class="mut">none yet</span>';
    const who = x && x.last && x.last_t && Math.abs(x.last_t - t) < 2 ? ` <b>${esc(x.last)}</b>` : '';   // since the start only
    return `<span title="${utc(t)}">${Date.now() / 1000 - t < 172800 ? igateAgo(t) : utc(t).slice(0, 10)}</span>${who}`;
  };
  put('#igate-sub', `To APRS-IS (the map at aprs.fi): the positions, weather, telemetry and texts OHF's beacons, balloons and stations send, and what a JS8 station sent to @APRSIS — its position or a message. ` +
    `To SondeHub: OHF's balloons. To ohfd.org: every Deep-SNR beacon heard. Each counted once it was sent; kept by the UTC day since ${utc(k.since).slice(0, 10)}, over restarts and updates; the range above does not change it.`);
  put('#igate-t', '<tr><th>sent to</th><th class="l">now</th><th>today</th><th>7 days</th><th>30 days</th><th>in all</th>' +
    '<th class="l">the last one</th><th class="l">see it at</th></tr>' +
    rows.map(([name, ix, x, st, [href, label], parts]) => {
      const p = parts(k.total);
      return `<tr><td>${name}</td><td class="l">${st}</td>` +
        [day(0), day(6), day(29)].map((f) => `<td>${fmt(since(f, ix))}</td>`).join('') +
        `<td><b>${fmt(ix.reduce((q, i) => q + k.total[i], 0))}</b>${p ? `<br><small class="mut">${p}</small>` : ''}</td>` +
        `<td class="l">${last(ix, x)}</td>` +
        `<td class="l"><a href="${esc(href)}" target="_blank" rel="noopener noreferrer">${esc(label)}</a></td></tr>`;
    }).join(''));
  passedMessages(k, [a, sh, od].some((x) => x && x.state !== 'off'), put, utc);
  $('#igate-days').hidden = !k.days.length;
  put('#igate-days-t', '<tr><th>UTC day</th><th>APRS-IS, from OHF</th><th>APRS-IS, from JS8</th><th>SondeHub</th><th>ohfd.org</th>' +
    '<th title="ohfd.org had the same frame from this station before (it counts one a transmitter in 25 seconds)">ohfd.org had it already</th></tr>' +
    k.days.map((d) => `<tr><td>${esc(d[0])}</td>${d.slice(1).map((v) => `<td${v ? '' : ' class="mut"'}>${fmt(v)}</td>`).join('')}</tr>`).join(''));
}
// … and the messages themselves, the newest first (the last 100 to each
// service, igate_hist.c): whose, what, where, what it says, and where it went —
// each service a link to that station there (aprs.js)
function passedMessages(k, running, put, utc) {
  const list = k.messages || [], sent = k.total.some((n) => n > 0);
  $('#igate-msgs').hidden = !list.length && !sent && !running;
  put('#igate-msgs-h', `What was sent${list.length ? ` · ${list.length === 1 ? 'one message' : `${fmt(list.length)} messages`}` : ''}`);
  put('#igate-msgs-sub', list.length
    ? 'The last 100 to each service. The last column says where a message went; each name there opens its station: at aprs.fi on the map (a position, for 7 days) or its own page, at SondeHub on the map, at ohfd.org its page (30 days). ' +
      'When another igate passed the same packet on first, aprs.fi names that one. A row\'s tip is the message as it was sent.'
    : sent ? 'None kept yet: the messages are listed from this version on, the earlier ones were only counted.' : 'Nothing was sent yet.');
  const now = Date.now() / 1000;
  put('#igate-msgs-t', !list.length ? '' : '<tr><th class="l">UTC</th><th class="l">station</th><th class="l">what</th><th class="l">where</th>' +
    '<th class="l">what it says</th><th class="l">sent to</th></tr>' +
    list.map(([t, ...parts]) => {
      const m = SkAprs.message(parts, now - t), loc = m.lat != null ? SkMap.llToLoc(m.lat, m.lon) : m.grid;
      const where = !loc ? '<span class="mut">—</span>' : m.lat == null ? esc(loc)
        : `<span title="${Math.abs(m.lat).toFixed(4)}° ${m.lat < 0 ? 'S' : 'N'}, ${Math.abs(m.lon).toFixed(4)}° ${m.lon < 0 ? 'W' : 'E'}">${esc(loc)}</span>`;
      const to = m.sent.map((x) => `<span><a href="${esc(x.href)}" title="${esc(x.what)}" target="_blank" rel="noopener noreferrer">${esc(x.to)}</a>` +
        `${x.had ? ' <span class="mut" title="ohfd.org had this frame from this station already">had it</span>' : ''}</span>`).join(' ');
      return `<tr title="${esc(m.sent.map((x) => `${x.to}: ${x.raw}`).join('\n'))}"><td class="l" title="${utc(t)}">${utc(t).slice(5, 16)}</td>` +
        `<td class="l"><b>${esc(m.name)}</b>${m.name === m.from ? '' : ` <span class="mut">from ${esc(m.from)}</span>`}</td>` +
        `<td class="l">${m.js8 ? 'JS8' : 'OHF'} ${esc(m.kind)}${m.to ? ` to <b>${esc(m.to)}</b>` : ''}</td><td class="l">${where}</td>` +
        `<td class="l says">${m.says ? esc(m.says) : `<span class="mut">${m.cut ? 'its text is shown only at home' : '—'}</span>`}</td>` +
        `<td class="l to">${to}</td></tr>`;
    }).join(''));
}
function renderTemp(x, g, workers) {
  // the CPU temperature: the hottest minute of each bucket (from v0.8.2 on);
  // the line coloured by its height — green while fine, amber from 70 °C, red
  // at 85 °C and above (the header's colours)
  const css = SkTheme.c;
  const tempRamp = [[60, css('--ok')], [70, css('--ok')], [78, css('--warn')], [85, css('--bad')]];
  const nowT = status && status.cpu_temp_c != null ? status.cpu_temp_c : null;
  // a hub's workers beside it, each a line in its colour (Statistics →
  // Workers' table), every line named at the right where it ends
  const wk = (workers || []).filter((w) => w.s.cpu_temp && w.s.cpu_temp.some((v) => v != null));
  $('#legend-temp').innerHTML = '<span><i class="ramp" style="background:linear-gradient(90deg,var(--ok),var(--ok) 35%,var(--warn) 65%,var(--bad))"></i>' +
    `${wk.length ? 'this PC\'s line coloured by its height: ' : 'CPU temperature, the hottest minute — '}green fine, amber from 70 °C, red from 85 °C${nowT != null ? ` · ${wk.length ? 'this PC ' : ''}now <b class="temp ${tempClass(nowT)}">${fmt(nowT)} °C</b>` : ''}</span>` +
    (wk.length ? '<span class="mut">a line a worker, in its colour, named at the right</span>' : '') +
    (status && status.thermal ? `<span><i class="line dash"></i>the thermal guard's limit (on the ${status.thermal.average_min}-min mean${wk.length ? '; every worker takes it' : ''})</span>` : '');
  const guard = status && status.thermal ? status.thermal.limit_c : null;
  Charts.line($('#chart-temp'), x, g.cpu_temp || x.t.map(() => null),
    { name: wk.length ? 'this PC' : 'CPU temperature, the hottest minute', color: css('--ok'), ramp: tempRamp, fmtV: (v) => `${fmt(v)} °C`,
      fmtTick: (v) => `${fmt(v)} °C`, height: 110, minSpan: 20,
      more: wk.map((w) => ({ name: w.n, color: w.color, values: w.s.cpu_temp })),
      ends: wk.length ? { name: 'this PC' } : null,
      mark: guard == null ? null : { value: guard, label: `thermal guard ${fmt(guard)} °C (on the mean)` } });
}
function renderStatsTables(d) {

  // CW, RTTY, FT8 and JS8 one under the other in every table cell
  const modes = [['CW', d.cw], ...(d.rtty ? [['RTTY', d.rtty]] : []), ...(d.ft8 ? [['FT8', d.ft8]] : []),
    ...(d.js8 ? [['JS8', d.js8]] : [])];
  renderStatsSummary(d);

  const hrs = (d.n * d.step_min) / 60;
  // the range in words, for the heads: "24 h", "7 days", and when a past window
  const span = hrs < 48 ? `${fmt(hrs)} h` : `${fmt(hrs / 24)} days`;
  const upTo = stats.end ? ` to ${new Date(stats.end * 1000).toISOString().slice(0, 16).replace('T', ' ')} UTC` : '';
  $('#stats-table-h').textContent = `Table: the bands over the last ${span}${upTo}`;
  const has = (mm, b) => ['spots', 'active'].some((k) => mm[k][b].some((v) => v != null));
  // the columns, each with what it counts (the note under the table too) and
  // its number for the bar beside the value (longest bar = the column's most)
  const cols = [
    [`spots in ${span}`, 'spots sent to the telnet feed in the range', (b, mm) => sum(mm.spots[b]), (v) => fmt(v)],
    ['spots per hour', `the spots divided by the ${span} of the range`, (b, mm) => sum(mm.spots[b]) / hrs, (v) => fmt(v, 1)],
    [`calls decoded in ${span}`, 'calls that came into the band\'s station list — read and validated, spotted or not',
      (b, mm) => sum(mm.stations[b]), (v) => fmt(v)],
    [`busy decoders, mean of ${span}`, 'channel decoders reading running text, on average over the range (FT8, JS8: the stations heard sending a minute)', (b, mm) => mean(mm.active[b]),
      (v) => fmt(v, 1)],
    [`SNR, mean of ${span}`, 'the typical SNR of the spots: the median of each minute\'s spots, averaged',
      (b, mm) => mean(mm.snr[b]), (v) => `${fmt(v)} dB`],
  ];
  const top = cols.map(([, , f]) => Math.max(0, ...d.bands.flatMap((b) => modes.map(([, mm]) => (has(mm, b) ? f(b, mm) || 0 : 0)))));
  const cell = (b, c) => modes.map(([l, mm]) => {
    const v = has(mm, b) ? cols[c][2](b, mm) : null;
    const w = v == null || !(top[c] > 0) ? 0 : Math.max(0, (100 * v) / top[c]);
    return `<div class="ml ${l.toLowerCase()} tb"><span class="tv">${v == null ? '–' : cols[c][3](v)}</span>` +
      `<span class="trk"><i style="width:${w.toFixed(1)}%"></i></span></div>`;
  }).join('');
  $('#stats-table').innerHTML = '<tr><th class="l">band</th><th class="l">mode</th>' +
    `${cols.map(([n, t]) => `<th class="l" title="${esc(t)}">${n}</th>`).join('')}</tr>` +
    topDown(d.bands).map((b) => `<tr><td class="l">${esc(b)}</td>` +
      `<td class="l">${modes.map(([l]) => {
        const p = stats.end ? null : pausedNow(b, l);
        return `<div class="ml ${l.toLowerCase()}">${l}${p ? ` <span class="${offClass(p)}" title="${esc(pausedText(p))}">OFF now</span>` : ''}</div>`;
      }).join('')}</td>` +
      cols.map((_, c) => `<td>${cell(b, c)}</td>`).join('') + '</tr>').join('');
  $('#stats-cols').innerHTML = cols.map(([n, t]) => `<b>${n}</b> = ${esc(t)}`).join(' · ');
}

// The ten calls that stayed longest in all (Dan, 2026-12-07): /api/visitors'
// top (summed over every visit the log keeps), this station's own call left
// out — its portable forms too
function visTopRows(v) {
  const own = String((status && status.call) || '').toUpperCase();
  const base = (c) => String(c || '').toUpperCase().split('/').reduce((a, p) => (p.length > a.length ? p : a), '');
  const dur = (s) => { s = Number(s) || 0; return s >= 86400 ? `${Math.floor(s / 86400)} d ${Math.floor(s / 3600) % 24} h` : s >= 3600 ? `${Math.floor(s / 3600)} h ${Math.floor(s / 60) % 60} min` : s >= 60 ? `${Math.floor(s / 60)} min` : `${s} s`; };
  const top = (v.top || []).filter((r) => !own || base(r.call) !== base(own)).slice(0, 10);
  return '<tr><th>#</th><th class="l">call</th><th>stayed in all</th><th>visits</th><th class="l">last UTC</th></tr>' +
    top.map((r, i) => `<tr><td>${i + 1}</td><td class="l"><b>${esc(r.call)}</b></td><td>${dur(r.secs)}</td>` +
      `<td>${fmt(Number(r.visits) || 0)}</td><td class="l">${esc(String(r.last || '').replace('T', ' ').replace(/:\d\dZ$/, ''))}</td></tr>`).join('') +
    (!top.length ? '<tr><td colspan="5" class="mut">no visitor yet</td></tr>' : '');
}

// Under the table, the visitors: at home (the LAN, a manager) the whole log —
// every visit it keeps (all=1: visitors.tsv and its .1, Dan 2026-12-06),
// address, what they watched, the newest STATS_VIS_PAGE rows and "more";
// from outside the calls of the last 24 h and how long each stayed
// (/api/visitors answers by who asks)
let statsVisAt = 0, statsVisData = null, statsVisShown = 0;
const STATS_VIS_PAGE = 300;
async function renderStatsVisitors(force) {
  if (!force && Date.now() - statsVisAt < 60000) return;
  statsVisAt = Date.now();
  try { statsVisData = await getJSON('api/visitors?all=1'); } catch (e) { return; }
  drawStatsVisitors();
}
function drawStatsVisitors() {
  const v = statsVisData;
  if (!v) return;
  const box = $('#stats-vis');
  box.hidden = !!v.off;
  if (v.off) return;
  const t = (s) => esc(String(s || '').replace('T', ' ').replace(/:\d\dZ$/, ''));
  const dur = (s) => { s = Number(s) || 0; return s >= 86400 ? `${Math.floor(s / 86400)} d ${Math.floor(s / 3600) % 24} h` : s >= 3600 ? `${Math.floor(s / 3600)} h ${Math.floor(s / 60) % 60} min` : s >= 60 ? `${Math.floor(s / 60)} min` : `${s} s`; };
  const open = v.open || [], past = v.visits || [];
  const calls = new Set([...open, ...past].map((r) => r.call));
  const total = [...open, ...past].reduce((a, r) => a + (Number(r.secs) || 0), 0);
  const oldest = past.length ? past[past.length - 1].start : open.length ? open[0].start : '';
  const n = past.length + open.length;
  $('#stats-vis-h').textContent = v.public
    ? `Visitors from outside · the last ${v.hours} h · ${calls.size} call${calls.size === 1 ? '' : 's'}`
    : `Visitors from outside · ${fmt(n)} visit${n === 1 ? '' : 's'}${oldest ? ` since ${t(oldest).slice(0, 10)}` : ''} · ${calls.size} call${calls.size === 1 ? '' : 's'} · ${dur(total)} together`;
  const full = !v.public;
  const freqs = (f) => esc(f || '').replace(/,/g, ', ').replace(/=(\d+)/g, ' $1 s');
  const addr = (r) => `${esc(r.addr)}${r.fwd ? ` <span class="mut">for ${esc(r.fwd)}</span>` : ''}`;
  const row = (r, now) => `<tr${now ? ' class="ok"' : ''}><td class="l">${t(r.start)}${now ? ' <b>now</b>' : ''}</td>` +
    `<td class="l"><b>${esc(r.call)}</b></td><td>${dur(r.secs)}</td>` +
    (full ? `<td class="l">${addr(r)}</td><td class="l">${freqs(r.freqs)}</td>` : '') + '</tr>';
  $('#stats-vis-top').hidden = !full || !v.top;
  if (full && v.top) $('#stats-vis-top-t').innerHTML = visTopRows(v);
  // from outside: narrow tables side by side, read down then across (Dan, 2026-12-07)
  $('#stats-vis-w').hidden = !full;
  $('#stats-vis-cols').hidden = full;
  if (!full) {
    const rows = open.map((r) => row(r, true)).concat(past.map((r) => row(r, false)));
    const head = '<tr><th class="l">start UTC</th><th class="l">call</th><th>stayed</th></tr>';
    if (!rows.length) { $('#stats-vis-cols').innerHTML = `<table class="grid">${head}<tr><td colspan="3" class="mut">no visitor in 24 h</td></tr></table>`; return; }
    const per = Math.min(20, Math.max(8, Math.ceil(rows.length / 4)));
    let html = '';
    for (let i = 0; i < rows.length; i += per) html += `<table class="grid">${head}${rows.slice(i, i + per).join('')}</table>`;
    $('#stats-vis-cols').innerHTML = html;
    return;
  }
  // the whole log can be tens of thousands of visits: a page of them, "more" adds one
  statsVisShown = Math.max(statsVisShown, STATS_VIS_PAGE);
  const shown = past.slice(0, statsVisShown), rest = past.length - shown.length;
  const cols = 5;
  $('#stats-vis-t').innerHTML = '<tr><th class="l">start UTC</th><th class="l">call</th><th>stayed</th>' +
    '<th class="l">address</th><th class="l">watched on the waterfall (10 s or more)</th></tr>' +
    open.map((r) => row(r, true)).join('') + shown.map((r) => row(r, false)).join('') +
    (!open.length && !past.length ? `<tr><td colspan="${cols}" class="mut">no visitor yet</td></tr>` : '') +
    (rest > 0 ? `<tr><td colspan="${cols}" class="l"><button type="button" class="small" id="stats-vis-more">show ${fmt(Math.min(rest, 1000))} older</button>` +
      ` <button type="button" class="small" id="stats-vis-all">all ${fmt(past.length)}</button> <span class="mut">${fmt(rest)} older not shown</span></td></tr>` : '');
}
document.addEventListener('click', (e) => {
  if (e.target.id === 'stats-vis-more') { statsVisShown += 1000; drawStatsVisitors(); }
  if (e.target.id === 'stats-vis-all') { statsVisShown = Infinity; drawStatsVisitors(); }
});

// Under the bands' table, the WSPR stations of the last 24 h (/api/wspr):
// newest first, or by a column clicked; the distance from the station's place
const wspr = { at: 0, data: null, sort: 'last', down: true, all: false };
// the stations, at most once a minute (the Status page's heatmap too)
async function wsprFetch(force) {
  if (!force && Date.now() - wspr.at < 60000) return;
  wspr.at = Date.now();
  try { wspr.data = await getJSON('api/wspr'); } catch (e) { /* the last one stays */ }
}
// ---- Statistics → Phasing (docs/PHASING.md) ----------------------------------------
// A phased band's coarse waterfall: /api/phase_hist, one byte a channel a
// row (0.25 dB, -128 none), the rows of the stats window (a minute each up
// to 7 days, a quarter hour beyond; merged to ≤ 720), and the band's medians.
// band 'all' (the default, 2026-12-22, Dan: "všechna pásma naskládaná vedle
// sebe … aby se zjistilo, jak jsou rušení rozprostřena"): every phased band
// side by side, low to high, a line between them, each named in its middle
const phaseH = { band: 'all', plane: 'drop', at: 0, key: '', data: null, hours: 48 };
// the picture's window: Statistics' range, but never under 48 h (Dan, the
// same day: two evenings of the interference one over the other)
const PHASE_MIN_H = 48;
function phaseHours() { return Math.max(PHASE_MIN_H, stats.hours); }
// a held station's channel in the interference plane: its weight serves the
// station (under MRC it adds the other antenna's own noise, the price the
// station's gain repays), so no floor drop is read there — its number is
// in the gain plane
const PHASE_HELD = [26, 58, 70];
function phaseBands() {
  return status && status.bands ? status.bands.filter((b) => b.phase) : [];
}
function phaseColour(db, plane) {
  // interference: 0 grey, red where it got worse, yellow → green up to 30 dB;
  // gain the same way, its scale 15 dB
  const top = plane === 'gain' ? 15 : 30;
  if (db < -1) { const t = Math.min(1, (-db - 1) / 6); return [120 + 135 * t, 40, 40]; }
  if (db < 1) return [52, 60, 72];
  const t = Math.min(1, (db - 1) / (top - 1));
  return t < 0.5 ? [80 + 350 * t, 80 + 260 * t, 40] : [255 - 300 * (t - 0.5), 210 + 30 * (t - 0.5), 40 + 120 * (t - 0.5)];
}
// The card: its summary (phaseSummary), and three chapters folded until
// opened (Dan, 2026-12-27) — the bands' verdict, the digital modes, the
// picture. The first two are read either way: the summary is made of them;
// the picture is fetched and drawn only while its chapter is open.
async function renderPhase(force) {
  const list = phaseBands();
  $('#card-phase').hidden = !list.length;
  if (!list.length) return;
  phaseHead(list);
  // merged FT8/FT4 and JS8 counts over Statistics' range (kept: digi_hist.h)
  const dkey = `${stats.hours}|${stats.end || 0}`;
  if (phaseDigiOn() && (force || dkey !== phaseD.key || Date.now() - phaseD.at > 60000)) {
    try {
      phaseD.data = await getJSON(`api/phase_hist?digi=1&hours=${stats.hours}${stats.end ? `&end=${stats.end}` : ''}`);
      phaseD.key = dkey;
      phaseD.at = Date.now();
    } catch (e) { phaseD.data = null; }
  }
  phaseDigi();
  await phaseVerdict();
  $('#phase-digi-d').hidden = !$('#phase-digi').innerHTML;
  $('#phase-verdict-d').hidden = !$('#phase-verdict').innerHTML;
  phaseSummary();
  await phasePicture(force);
}
on('#phase-pic-d', 'toggle', () => { if (stats.data) phasePicture(false); });
// the head: how many bands, the interference off each one's floor now
function phaseHead(list) {
  $('#phase-card-sub').textContent = `${list.length} band${list.length > 1 ? 's' : ''} on both antennas — interference off the floor now: `
    + list.slice().sort((a, b) => (a.centre_hz || 0) - (b.centre_hz || 0))
      .map((b) => `${b.band} ${b.phase.drop_db == null ? '—' : b.phase.drop_db.toFixed(1)}`).join(' · ') + ' dB';
}
async function phasePicture(force) {
  const list = phaseBands();
  if (!list.length || !$('#phase-pic-d').open) return;
  const sel = $('#phase-band');
  if (phaseH.band !== 'all' && !list.some((b) => b.band === phaseH.band)) phaseH.band = 'all';
  sel.innerHTML = `<option value="all"${phaseH.band === 'all' ? ' selected' : ''}>all bands</option>`
    + ladderOrder(list).map((b) => `<option${b.band === phaseH.band ? ' selected' : ''}>${esc(b.band)}</option>`).join('');
  // all: each band's channels averaged to about its share of the canvas
  // (the server's cols=), in steps of 32 so a resize does not refetch
  const hours = phaseHours(), all = phaseH.band === 'all';
  const wpx = (($('#phase-cv').clientWidth || 800) - 56 - 98) * (devicePixelRatio || 1);
  const cols = all ? Math.max(32, Math.min(512, Math.ceil(wpx / list.length / 32) * 32)) : 0;
  const key = `${phaseH.band}|${hours}|${stats.end || 0}|${cols}`;
  if (force || key !== phaseH.key || Date.now() - phaseH.at > 60000) {
    try {
      phaseH.data = await getJSON(`api/phase_hist?band=${encodeURIComponent(phaseH.band)}&hours=${hours}`
        + `${cols ? `&cols=${cols}` : ''}${stats.end ? `&end=${stats.end}` : ''}`);
      phaseH.key = key;
      phaseH.hours = hours;
      phaseH.at = Date.now();
    } catch (e) { phaseH.data = null; }
  }
  drawPhase();
}
// FT8 / FT4 and JS8 on a band on both antennas (Settings → Bands & modes,
// [phase] digital): what the FT8 window measures on B against A and the
// antenna it picked, and — merged decoding — what each way decoded, counted
// over the cycles all three decoded since the start (status.ft8,
// status.js8, docs/PHASING.md).
// a merged band's counts (rx[].div of either): cycles, merged, the
// combination, each antenna, and what merging gave — six cells
function phaseDigiCells(d, noun) {
  if (!d.cycles || !d.all) {
    return `<td>${fmt(d.cycles)}</td><td>—</td><td>—</td><td>—</td><td>—</td><td class="l flat">nothing decoded yet</td>`;
  }
  const add = d.all - d.sum, pct = d.sum ? 100 * add / d.sum : null;
  const cls = add > 0 && (pct == null || pct >= 2) ? 'good' : 'flat';
  const say = add > 0 ? `+${fmt(add)} ${noun}${pct == null ? '' : ` (+${pct.toFixed(pct < 10 ? 1 : 0)} %)`} over the combination alone`
    : 'nothing over the combination alone';
  return `<td>${fmt(d.cycles)}</td><td class="${cls}"><b>${fmt(d.all)}</b></td>`
    + `<td title="only the combination decoded ${fmt(d.only_sum)} of them">${fmt(d.sum)}</td>`
    + `<td title="only this antenna decoded ${fmt(d.only_a)} of them">${fmt(d.a)}</td>`
    + `<td title="only this antenna decoded ${fmt(d.only_b)} of them">${fmt(d.b)}</td>`
    + `<td class="l ${cls}">${say}</td>`;
}
// Merged decoding's counts, kept (GET /api/phase_hist?digi=1): a band's
// FT8/FT4 or JS8 over Statistics' range — survives a restart; status.json's
// div (counted since the start) only says which bands decode merged, and
// stands in while the history has nothing for the band.
const phaseD = { at: 0, key: '', data: null };
function phaseDigiOn() {
  const has = (m) => m && m.on && (m.rx || []).some((r) => r.div && r.div.mode === 'merged');
  return !!status && (has(status.ft8) || has(status.js8) || has(status.wspr) || has(status.jtty) || has(status.ohf));
}
function phaseDigiKept(band, mode) {
  const b = phaseD.data && (phaseD.data.bands || []).find((x) => x.band === band);
  return b && b[mode] ? b[mode] : null;
}
function phaseDigi() {
  const el = $('#phase-digi');
  if (!el) return;
  const f = status && status.ft8, rx = f && f.on ? (f.rx || []).filter((r) => r.div) : [];
  const j8 = status && status.js8, jrx = j8 && j8.on ? (j8.rx || []).filter((r) => r.div) : [];
  const kept = (r, mode) => (r.div.mode === 'merged' && phaseDigiKept(r.band, mode)) || null;
  // WSPR, JTTY and OHF merged ([phase] merged_wspr, merged_jtty, merged_ohf): counted since the start only
  const wsp = status && status.wspr, wrx = wsp && wsp.on ? (wsp.rx || []).filter((r) => r.div) : [];
  const jt = status && status.jtty, trx = jt && jt.on ? (jt.rx || []).filter((r) => r.div) : [];
  const oh = status && status.ohf, orx = oh && oh.on ? (oh.rx || []).filter((r) => r.div) : [];
  const more = (wrx.length ? `<table class="grid">${'<tr><th class="l">WSPR</th><th title="the 2-minute cycles all three were decoded in — only those are counted">cycles</th>'
      + '<th title="the stations decoded, each once a cycle: what goes out">merged</th><th title="what the band\'s combination alone decoded of them">the combination</th>'
      + `<th>${esc(antIn(0))} alone</th><th>${esc(antIn(1))} alone</th><th class="l">what merging gives</th></tr>`}`
      + ladderOrder(wrx).map((r) => `<tr><td class="l"><b>${esc(r.band)}</b></td>${phaseDigiCells(r.div, 'stations')}</tr>`).join('') + '</table>' : '')
    + (trx.length ? `<table class="grid">${'<tr><th class="l">JTTY</th><th title="the minutes all three streams were decoded">minutes</th>'
      + '<th title="the transmissions decoded, each once: what the page shows">merged</th><th title="what the band\'s combination alone decoded of them">the combination</th>'
      + `<th>${esc(antIn(0))} alone</th><th>${esc(antIn(1))} alone</th><th class="l">what merging gives</th></tr>`}`
      + ladderOrder(trx).map((r) => `<tr><td class="l"><b>${esc(r.band)}</b></td>${phaseDigiCells(r.div, 'transmissions')}</tr>`).join('') + '</table>' : '')
    + (orx.length ? `<table class="grid">${'<tr><th class="l">OHF</th><th title="the minutes all three streams were decoded">minutes</th>'
      + '<th title="the bursts whose header was read, each once: what the page shows">merged</th><th title="what the band\'s combination alone read of them">the combination</th>'
      + `<th>${esc(antIn(0))} alone</th><th>${esc(antIn(1))} alone</th><th class="l">what merging gives</th></tr>`}`
      + ladderOrder(orx).map((r) => `<tr><td class="l"><b>${esc(r.band)}</b></td>${phaseDigiCells(r.div, 'bursts')}</tr>`).join('') + '</table>' : '')
    + (wrx.length || trx.length || orx.length ? `<p class="sub mut">${[wrx.length ? 'WSPR' : '', trx.length ? 'JTTY' : '', orx.length ? 'OHF' : ''].filter(Boolean).join(', ').replace(/, ([^,]*)$/, ' and $1')} counted since `
      + `${new Date(Math.min(...wrx.concat(trx, orx).map((r) => r.div.since || Date.now() / 1000)) * 1000).toISOString().slice(0, 16).replace('T', ' ')} UTC (this run), `
      + 'for three times those decoders\' CPU.</p>' : '');
  if (!rx.length && !jrx.length) { el.innerHTML = more; return; }
  const sg = (x) => (x == null ? '—' : `${x > 0 ? '+' : x < 0 ? '−' : ''}${Math.abs(x).toFixed(1)}`);
  const merged = rx.some((r) => r.div.mode === 'merged') || jrx.length > 0;
  const rows = ladderOrder(rx).map((r) => {
    const d = r.div, band = (status.bands || []).find((b) => b.band === r.band);
    const wins = (band && band.phase && band.phase.win) || [];
    // each dial: the window on B against A, and the antenna the decoders get there
    const dials = (f.dials || []).filter((x) => x.rx_band === r.band).map((x) => {
      const w = wins.find((y) => Math.abs(y.lo_khz * 1000 - x.lo_hz) < 2);
      const ref = w && w.ref ? ` → ${esc(antIn(w.ref === 'b' ? 1 : 0))}` : '';
      const dec = merged && x.snr_ba_db != null ? ` (the decoder ${sg(x.snr_ba_db)})` : '';
      return `${esc(x.mode)} ${x.win_ba_db == null ? '—' : `${sg(x.win_ba_db)} dB`}${dec}${ref}`;
    }).join(' · ');
    if (d.mode !== 'merged') {
      return `<tr><td class="l"><b>${esc(r.band)}</b></td>${merged ? '<td>—</td><td>—</td><td>—</td><td>—</td><td>—</td><td class="l flat">measured only</td>' : ''}`
        + `<td class="l">${dials}</td></tr>`;
    }
    return `<tr><td class="l"><b>${esc(r.band)}</b></td>${phaseDigiCells(kept(r, 'ft8') || d, 'messages')}<td class="l">${dials}</td></tr>`;
  }).join('');
  // JS8, merged: its frames the same way, and of those both antennas
  // decoded the decoder's SNR on B against A
  const jrows = ladderOrder(jrx).map((r) => {
    const d = kept(r, 'js8') || r.div;
    return `<tr><td class="l"><b>${esc(r.band)}</b></td>${phaseDigiCells(d, 'frames')}`
      + `<td class="l">${d.snr_ba_db == null ? '—' : `${sg(d.snr_ba_db)} dB`}</td></tr>`;
  }).join('');
  // the range in words (Statistics' own), and where the history begins later
  // than the range: from when it counts
  const utc = (t) => new Date(t * 1000).toISOString().slice(0, 16).replace('T', ' ');
  const hrs = stats.hours || 24;
  const span = hrs < 48 ? `${fmt(hrs)} h` : `${fmt(hrs / 24)} days`;
  let from = '';
  if (merged && phaseD.data) {
    const start = (phaseD.data.end || Date.now() / 1000) - hrs * 3600;
    const firsts = [];
    for (const r of rx) { const k = kept(r, 'ft8'); if (k && k.since) firsts.push(k.since); }
    for (const r of jrx) { const k = kept(r, 'js8'); if (k && k.since) firsts.push(k.since); }
    const first = firsts.length ? Math.min(...firsts) : 0;
    from = ` over the last ${span}${stats.end ? ` to ${utc(stats.end)} UTC` : ''}`
      + (first > start + 900 ? ` (kept since ${utc(first)} UTC)` : '');
  } else if (merged) {
    const since = Math.min(...rx.concat(jrx).map((r) => r.div.since || Infinity));
    from = isFinite(since) ? ` since ${utc(since)} UTC` : '';
  }
  const head = (what, unit, last) => `<tr><th class="l">${what}</th>${merged
    ? `<th title="the ${unit} all three were decoded in — only those are counted">${unit}</th>`
      + '<th title="what was decoded, each once: what goes out">merged</th>'
      + '<th title="what the band\'s combination alone decoded of them — what goes out without merging">the combination</th>'
      + `<th>${esc(antIn(0))} alone</th><th>${esc(antIn(1))} alone</th><th class="l">what merging gives</th>` : ''}${last}</tr>`;
  el.innerHTML = (rx.length ? `<table class="grid">${head('FT8 / FT4', 'cycles',
      `<th class="l" title="every cycle the window's stations measured on ${esc(antIn(1))} against ${esc(antIn(0))} (dB of SNR, the last cycles' mean) — past ±2 dB the decoders get that antenna">the window on ${esc(antIn(1))} against ${esc(antIn(0))}</th>`)}${rows}</table>` : '')
    + (jrx.length ? `<table class="grid">${head('JS8', 'periods',
      `<th class="l" title="the frames both antennas decoded: the decoder's SNR on ${esc(antIn(1))} against ${esc(antIn(0))}, the last ones' mean">${esc(antIn(1))} against ${esc(antIn(0))}</th>`)}${jrows}</table>` : '')
    + `<p class="sub mut">${merged ? `Messages${from}, counted over the cycles all three were decoded in. Merging takes about three times the ${rx.length && jrx.length ? 'FT8 and JS8' : jrx.length ? 'JS8' : 'FT8'} decoders' CPU.`
      : 'The window\'s own measure picks the antenna FT8 and FT4 decode on; Settings → Bands &amp; modes can also decode each antenna beside the combination and count what that gives.'}</p>` + more;
}
// Does phasing pay? A week of each phased band, measured on the stations'
// own keying: what the combination gave over the better antenna, over each
// antenna alone — and, where it gives nothing, the way to hand the second
// receiver back (the band on its better antenna alone, in Settings, unsaved).
const phaseV = { at: 0, data: null };
async function phaseVerdict() {
  const el = $('#phase-verdict');
  if (!el) return;
  if (!phaseV.data || Date.now() - phaseV.at > 300000) {
    try { phaseV.data = await getJSON('api/phase_hist?verdict=1&hours=168'); phaseV.at = Date.now(); } catch (e) { phaseV.data = null; }
  }
  const d = phaseV.data, list = d && d.bands ? d.bands : [];
  if (!list.length) { el.innerHTML = ''; return; }
  const sg = (x) => (x == null ? '—' : `${x > 0 ? '+' : x < 0 ? '−' : ''}${Math.abs(x).toFixed(1)}`);
  const may = !!document.getElementById('hdr-update');
  const rows = ladderOrder(list.map((v) => ({ ...v, band: v.band }))).map((v) => {
    const h = (v.meas_minutes || 0) / 60;
    if (h < 1 || v.meas_db == null) {
      return `<tr><td class="l"><b>${esc(v.band)}</b></td><td>${h.toFixed(1)} h</td><td>—</td><td>—</td><td>—</td>`
        + '<td class="l flat">not enough measured yet — it needs CW stations the decoder holds, an hour of them at least</td></tr>';
    }
    // the better antenna alone: the one the combination gains less over
    const better = (v.meas_b_db != null && v.meas_a_db != null && v.meas_b_db < v.meas_a_db) ? 1 : 0;
    const diff = v.meas_a_db != null && v.meas_b_db != null ? Math.abs(v.meas_a_db - v.meas_b_db) : 0;
    const cls = v.meas_db >= 0.5 ? 'good' : v.meas_db <= -0.5 ? 'bad' : 'flat';
    const btn = may ? ` <button type="button" class="small" data-solo="${esc(v.band)}" data-ant="${better + 1}" `
      + `title="Settings → Bands &amp; modes with ${esc(v.band)} set to ${esc(antIn(better))} — not saved until you press Save">run ${esc(v.band)} on ${esc(antIn(better))} alone</button>` : '';
    const say = cls === 'good' ? `pays: ${sg(v.meas_db)} dB over the better antenna (${esc(antIn(better))})`
      : cls === 'bad' ? `costs: ${sg(v.meas_db)} dB against ${esc(antIn(better))} alone — one antenna does better.${btn}`
        : `nothing either way: ${esc(antIn(better))} alone gives the same`
          + (diff >= 1 ? ` (the antennas are ${diff.toFixed(1)} dB apart — picking the better one is the whole gain)` : '')
          + ` and frees a receiver of the board.${btn}`;
    const held = v.held ? ` · the watchdog held it ${v.held >= 90 ? `${(v.held / 60).toFixed(1)} h` : `${v.held} min`}` : '';
    return `<tr><td class="l"><b>${esc(v.band)}</b></td><td>${h.toFixed(h < 10 ? 1 : 0)} h</td><td class="${cls}"><b>${sg(v.meas_db)}</b></td>`
      + `<td>${sg(v.meas_a_db)}</td><td>${sg(v.meas_b_db)}</td><td class="l ${cls}">${say}<span class="mut">${held}</span></td></tr>`;
  }).join('');
  el.innerHTML = '<table class="grid"><tr><th class="l">band</th><th title="the time with stations measured (CW stations a decoder held, three at least)">measured</th>'
    + '<th title="the combination\'s SNR over the better antenna\'s, on the stations\' own keying (dB, the mean of the minutes\' medians)">over the better</th>'
    + `<th>over ${esc(antIn(0))}</th><th>over ${esc(antIn(1))}</th><th class="l">does it pay?</th></tr>${rows}</table>`
    + '<p class="sub mut">dB of SNR, measured on the stations\' own keying (CW). Against it stands what a phased band takes: a second receiver of the board and about twice the band\'s CPU.</p>';
}
// The card's head (Dan, 2026-12-11: "na začátku shrnutí, kolik je průměrný
// přínos a absolutní počet spotů navíc"): the bands' and modes' tables in
// three numbers — CW's gain over the better antenna (7 days, the bands'
// measured minutes weighing it), what merged decoding decoded more than the
// combination alone (FT8/FT4 and JS8 over Statistics' range, WSPR and JTTY
// since the start) and the spots an antenna alone gave (status.json bands[]
// alone, since the start — the DX cluster marks each).
function phaseSummary() {
  const el = $('#phase-sum');
  if (!el) return;
  const sg = (x, d = 1) => `${x > 0 ? '+' : x < 0 ? '−' : '±'}${Math.abs(x).toFixed(d)}`;
  const tiles = [];
  const t = (k, v, small, tip, cls = '') => tiles.push(`<div class="tile" title="${esc(tip)}"><div class="k">${esc(k)}</div>` +
    `<div class="v${cls ? ` ${cls}` : ''}">${v}${small ? ` <small>${small}</small>` : ''}</div></div>`);
  // CW: the measured gain, weighed by the minutes each band measured
  const vb = ((phaseV.data && phaseV.data.bands) || []).filter((v) => v.meas_db != null && (v.meas_minutes || 0) >= 60);
  if (vb.length) {
    const w = vb.reduce((a, v) => a + v.meas_minutes, 0);
    const g = vb.reduce((a, v) => a + v.meas_db * v.meas_minutes, 0) / w;
    const best = vb.reduce((a, v) => (v.meas_db > a.meas_db ? v : a));
    t('average gain · CW, 7 days', `${sg(g)} dB`,
      `over the better antenna · ${vb.length} band${vb.length === 1 ? '' : 's'}${vb.length > 1 ? `, best ${esc(best.band)} ${sg(best.meas_db)}` : ''}`,
      `the combination's SNR over the better antenna alone, measured on the CW stations' own keying, the bands' means weighed by the time each measured (${fmt(Math.round(w / 60))} h in all) — each band is in the first chapter below`,
      g >= 0.5 ? 'good' : g <= -0.5 ? 'bad' : 'flat');
  }
  // merged decoding: decoded more than the combination alone
  const more = [];
  const add = (mode, rx, kept) => {
    let n = 0, base = 0, any = false;
    for (const r of rx) {
      const d = (kept && phaseDigiKept(r.band, kept)) || r.div;
      if (!d || !d.cycles || !d.all) continue;
      any = true;
      n += d.all - d.sum;
      base += d.sum;
    }
    if (any) more.push({ mode, n, base });
  };
  const rxOf = (m, merged) => (m && m.on ? (m.rx || []).filter((r) => r.div && (!merged || r.div.mode === 'merged')) : []);
  if (status) {
    add('FT8/FT4', rxOf(status.ft8, true), 'ft8');
    add('JS8', rxOf(status.js8), 'js8');
    add('WSPR', rxOf(status.wspr));
    add('JTTY', rxOf(status.jtty));
    add('OHF', rxOf(status.ohf));
  }
  if (more.length) {
    const n = more.reduce((a, m) => a + m.n, 0), base = more.reduce((a, m) => a + m.base, 0);
    t('merging decoded more', `+${fmt(n)}`,
      `messages${base ? ` (+${(100 * n / base).toFixed(n * 10 < base ? 1 : 0)} %)` : ''}${more.length > 1 ? ` · ${more.map((m) => `${m.mode} +${fmt(m.n)}`).join(', ')}` : ` · ${more[0].mode}`}`,
      'the messages decoded on the antennas alone that the band\'s combination did not — FT8/FT4 and JS8 over Statistics\' range, WSPR, JTTY and OHF since this run started; counted over the cycles all three streams were decoded in (band by band in the digital modes\' chapter below)',
      n > 0 ? 'good' : 'flat');
  }
  // the spots that came of it
  const sp = {};
  for (const b of (status && status.bands) || []) {
    for (const [m, n] of Object.entries(b.alone || {})) if (n) sp[m] = (sp[m] || 0) + n;
  }
  const nsp = Object.values(sp).reduce((a, n) => a + n, 0);
  if (nsp || more.length) {
    t('spots one antenna alone gave', fmt(nsp),
      `since the start${nsp ? ` · ${Object.entries(sp).map(([m, n]) => `${m} ${fmt(n)}`).join(', ')}` : ''}`,
      'spots (a call once a band and mode in 10 min) whose message only antenna A or B decoded, not the combination — without merged decoding they would not be there; the DX cluster marks each with the antenna\'s letter at the end of its message. Counted since this run started',
      nsp ? 'good' : 'flat');
  }
  el.hidden = !tiles.length;
  el.innerHTML = tiles.join('');
}
// "run it on one antenna alone": the band's row in Settings → Bands & modes, changed and not saved
on('#phase-verdict', 'click', async (e) => {
  const b = e.target.closest('button[data-solo]');
  if (!b) return;
  show('settings');
  showPane('bands');
  for (let i = 0; i < 40; i++) {                     // the form loads
    const tr = [...document.querySelectorAll('#band-rows tr')].find((r) => (r.dataset.seg || (r.querySelector('[data-k=name]') || {}).value) === b.dataset.solo);
    const sel = tr && tr.querySelector('select[data-k=input]');
    if (sel && !sel.disabled) {
      if (sel.value !== b.dataset.ant) {
        sel.value = b.dataset.ant;                    // as a pick by hand: both events (input marks the form unsaved)
        sel.dispatchEvent(new Event('input', { bubbles: true }));
        sel.dispatchEvent(new Event('change', { bubbles: true }));
      }
      tr.scrollIntoView({ block: 'center' });
      tr.classList.add('flash');
      setTimeout(() => tr.classList.remove('flash'), 2500);
      return;
    }
    await new Promise((r) => setTimeout(r, 100));
  }
});
// the strip's day and night (drawPhase) and the picture's colour key under it
const PHASE_DAY = [226, 190, 92], PHASE_NIGHT = [22, 34, 72];
function phaseKey(plane, sited, all) {
  const top = plane === 'gain' ? 15 : 30, lo = -7;
  const at = (db) => ((db - lo) / (top - lo) * 100).toFixed(1);
  const stops = [];
  for (let i = 0; i <= 48; i++) {
    const db = lo + (top - lo) * i / 48, c = phaseColour(db, plane).map(Math.round);
    stops.push(`rgb(${c[0]},${c[1]},${c[2]}) ${at(db)}%`);
  }
  const rgb = (c) => `rgb(${c.map(Math.round).join(',')})`;
  const dim = rgb(phaseColour(top / 2, plane).map((x) => 0.45 * x + 0.55 * 70));
  const what = plane === 'gain' ? 'a station over the better antenna'
    : 'interference taken off the floor where no station is held (against the antenna the band\'s stations are better on)';
  const tick = (db, txt) => `<i style="left:${at(db)}%">${txt}</i>`;
  $('#phase-key').innerHTML =
    `<span class="pk-l">colour = ${what}:</span>` +
    `<span class="pk-bar"><b style="background:linear-gradient(to right,${stops.join(',')})"></b>` +
    `${tick(-4, 'worse')}${tick(0, '0')}${tick(top / 2, `+${top / 2}`)}${tick(top, `+${top} dB`)}</span>` +
    (plane === 'drop' ? `<span class="pk-sw" title="A station's weight serves the station: it takes in the other antenna's own noise too, which its gain repays — not interference. Its number is in &quot;gain over the better antenna&quot;."><b style="background:${rgb(PHASE_HELD)}"></b>a station held there (see the gain)</span>` : '') +
    `<span class="pk-sw"><b style="background:${dim}"></b>dimmed: A or B alone (an estimate)</span>` +
    `<span class="pk-sw"><b style="background:var(--well);border-color:var(--axis)"></b>nothing read, B missing</span>` +
    (sited ? `<span class="pk-sw"><b style="background:${rgb(PHASE_DAY)}"></b>day</span>` +
      `<span class="pk-sw"><b style="background:${rgb(PHASE_NIGHT)}"></b>night at the station (the strip left of the picture)</span>` : '') +
    `<span class="pk-sw"><b class="ln" style="background:var(--phase)"></b>interference, ${all ? 'the bands\' ' : ''}median (right, 0–30 dB)</span>` +
    `<span class="pk-sw"><b class="ln" style="background:var(--null)"></b>gain, ${all ? 'the bands\' ' : ''}median (right, 0–15 dB)</span>`;
}
// One band's rows as a picture, a pixel a channel (or column) and a row.
// The interference plane: a pixel with no floor drop where a station was
// held is the held station's colour; in a row of before 2026-12-22 (quiet
// 0: its drop counted a held station's channel too) so is one that held a
// station and reads under −1 dB — the price of the station's gain, never an
// empty channel's (one antenna alone there: 0; a null: ≥ 0).
function phaseImage(h, plane) {
  const dec = (b64) => new Int8Array(Uint8Array.from(atob(b64), (c) => c.charCodeAt(0)).buffer);
  const n = h.nchan, rows = h.rows, v = dec(h[plane]), gv = plane === 'drop' ? dec(h.gain) : null;
  const img = new ImageData(n, rows);
  for (let r = 0; r < rows; r++) {
    const y = rows - 1 - r, est = h.est[r], quiet = !h.quiet || h.quiet[r];
    for (let c = 0; c < n; c++) {
      const i = r * n + c, q = v[i], o = (y * n + c) * 4;
      const held = gv && gv[i] !== -128 && (q === -128 || (!quiet && q < -4));
      let rgb = held ? PHASE_HELD : q === -128 ? [5, 9, 14] : phaseColour(q / 4, plane);
      if (est && (held || q !== -128)) rgb = rgb.map((x) => 0.45 * x + 0.55 * 70);
      img.data[o] = rgb[0]; img.data[o + 1] = rgb[1]; img.data[o + 2] = rgb[2]; img.data[o + 3] = 255;
    }
  }
  const tmp = document.createElement('canvas'); tmp.width = n; tmp.height = rows;
  tmp.getContext('2d').putImageData(img, 0, 0);
  return tmp;
}
function drawPhase() {
  const d = phaseH.data, cv = $('#phase-cv'), all = phaseH.band === 'all';
  const list = phaseBands(), band = list.find((b) => b.band === phaseH.band);
  const now = band && band.phase;
  const sgn = (x) => (x == null ? '—' : `${x > 0 ? '+' : x < 0 ? '−' : ''}${Math.abs(x).toFixed(1)} dB`);
  // one band picked: how it is now (every band's drop is in the card's head)
  $('#phase-now').hidden = !now;
  $('#phase-now').textContent = now
      ? `${phaseH.band}: now ${now.mode.toUpperCase()}${now.b_missing ? ', IN2 missing' : ''}`
        + (now.watchdog ? ` — the watchdog holds it on antenna ${now.watchdog.ant.toUpperCase()} alone` : '')
        + ` — measured ${sgn(now.meas_db)} over the better antenna on ${now.meas_n || 0} stations, interference ${now.drop_db == null ? '—' : `${now.drop_db.toFixed(1)} dB`} off the floor, coherence ${now.coherence == null ? '—' : now.coherence.toFixed(2)}`
      : '';
  // the panels: the band, or every band side by side (band=all, low to high)
  const panels = !d ? [] : all ? (d.bands || []).filter((p) => p.h && p.h.rows).map((p) => ({ band: p.band, centre: p.centre_hz, h: p.h }))
    : d.rows ? [{ band: phaseH.band, centre: band ? band.centre_hz : 0, h: d }] : [];
  if (!panels.length) {
    cv.height = 0;
    $('#phase-note').textContent = 'nothing kept yet — a row a minute from the first one on';
    return;
  }
  const plane = phaseH.plane, h0 = panels[0].h, rows = h0.rows;
  const dpr = devicePixelRatio || 1, W = cv.clientWidth || 800, strip = 90, H = Math.max(140, Math.min(380, rows * 2));
  cv.width = Math.round(W * dpr); cv.height = Math.round(H * dpr); cv.style.height = `${H}px`;
  const g = cv.getContext('2d');
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.fillStyle = SkTheme.c('--well'); g.fillRect(0, 0, W, H);
  // the pictures: n × rows pixels each, the newest row on top, scaled to fit;
  // side by side a 3-px gap with a line in it between two bands
  const left = 56, bottom = 16, pw = W - left - strip - 8, ph = H - bottom;
  const gap = panels.length > 1 ? 3 : 0, each = (pw - gap * (panels.length - 1)) / panels.length;
  g.imageSmoothingEnabled = false;
  panels.forEach((p, i) => {
    p.x0 = left + i * (each + gap);
    p.w = each;
    g.drawImage(phaseImage(p.h, plane), p.x0, 0, each, ph);
    if (i) {
      g.fillStyle = SkTheme.c('--text-2');
      g.fillRect(Math.round(p.x0 - gap / 2 - 0.5), 0, 1, ph);
    }
  });
  // the day and the night at the station, a strip left of the picture, row by
  // row (Dan, 2026-12-06): each row's mean darkness over its own minutes —
  // the sun as Statistics' charts shade it (−6° dark, +1° light)
  const site = typeof SkMap !== 'undefined' && status ? SkMap.site(status.locator, status.call) : null;
  if (site) {
    const sx0 = left - 11, len = h0.step_min * 60, k = Math.max(2, Math.min(12, Math.ceil(len / 900)));
    const dark = (alt) => (alt >= 1 ? 0 : alt <= -6 ? 1 : (1 - alt) / 7);
    for (let r = 0; r < rows; r++) {
      let m = 0;
      for (let j = 0; j < k; j++) m += dark(SkMap.sunAlt(site.lat, site.lon, SkMap.subsolar(h0.t0 + r * len + ((j + 0.5) * len) / k)));
      m /= k;
      const c = PHASE_DAY.map((x, i) => Math.round(x + (PHASE_NIGHT[i] - x) * m));
      g.fillStyle = `rgb(${c[0]},${c[1]},${c[2]})`;
      const y0 = ph - ((r + 1) / rows) * ph;
      g.fillRect(sx0, Math.floor(y0), 8, Math.ceil(ph / rows) + 1);
    }
  }
  // time on the left, frequency (or the bands' names) below
  g.fillStyle = SkTheme.c('--tick'); g.font = SkTheme.font(12); g.textBaseline = 'middle'; g.textAlign = 'right';
  // round UTC times only, each with a short tick (Charts' time axis, Dan 2026-12-06)
  const span = rows * h0.step_min * 60, tk = Charts.timeTicks(h0.t0, span, Math.max(2, Math.floor(ph / 40)));
  g.strokeStyle = SkTheme.c('--axis'); g.lineWidth = 1;
  for (const t of tk.t) {
    const y = ph - ((t - h0.t0) / span) * ph;
    if (y < -0.5 || y > ph + 0.5) continue;
    const yy = Math.round(y) + 0.5;
    g.beginPath(); g.moveTo(left - 16, yy); g.lineTo(left - 12, yy); g.stroke();
    g.fillText(Charts.tickLabel(t, tk.step, phaseH.hours), left - 18, Math.max(6, Math.min(ph - 6, y)));
  }
  g.textBaseline = 'alphabetic';
  if (all) {
    g.textAlign = 'center';
    g.font = SkTheme.font(12, true); g.fillStyle = SkTheme.c('--text-2');
    for (const p of panels) g.fillText(p.band, p.x0 + p.w / 2, H - 3);
    g.font = SkTheme.font(12); g.fillStyle = SkTheme.c('--tick');
  } else {
    const p = panels[0], n = p.h.nchan;
    for (let k = 0; k <= 4; k++) {
      const i = (n - 1) * k / 4, f = p.centre + p.h.first_hz + i * p.h.spacing_hz;
      g.textAlign = k === 0 ? 'left' : k === 4 ? 'right' : 'center';
      g.fillText(fmtKhz(f / 1000), left + ((i + 0.5) / n) * pw, H - 3);
    }
  }
  // the medians on the right: interference (yellow) and gain (cyan), 0 … 30 dB;
  // side by side the bands' median a row
  const med = (a) => { const x = a.filter((y) => y != null).sort((p, q) => p - q); return x.length ? x[x.length >> 1] : null; };
  const series = (key) => (panels.length === 1 ? panels[0].h.sum[key]
    : Array.from({ length: rows }, (_, r) => med(panels.map((p) => (p.h.sum[key] || [])[r]))));
  const sDrop = series('drop_db'), sGain = series('gain_db'), sCoh = series('coherence');
  const sx = W - strip, sw = strip - 6;
  g.strokeStyle = SkTheme.c('--grid'); g.strokeRect(sx + 0.5, 0.5, sw, ph - 1);
  const line = (arr, colour, top) => {
    g.strokeStyle = colour; g.lineWidth = 1.5; g.beginPath();
    let on = false;
    for (let r = 0; r < rows; r++) {
      const val = arr[r];
      if (val == null) { on = false; continue; }
      const x = sx + Math.max(0, Math.min(1, val / top)) * sw, y = ph - ((r + 0.5) / rows) * ph;
      if (on) g.lineTo(x, y); else g.moveTo(x, y);
      on = true;
    }
    g.stroke();
  };
  line(sDrop, SkTheme.c('--phase'), 30);
  line(sGain, SkTheme.c('--null'), 15);
  g.fillStyle = SkTheme.c('--tick'); g.textAlign = 'left'; g.fillText('0', sx + 2, H - 3); g.textAlign = 'right'; g.fillText('dB', W - 8, H - 3);
  const md = med(sDrop), mg = med(sGain), mc = med(sCoh);
  $('#phase-legend').innerHTML = `A = ${esc(antIn(0))}, B = ${esc(antIn(1))}`;
  phaseKey(plane, !!site, panels.length > 1);
  const hrs = phaseH.hours, win = hrs <= 48 ? `${hrs} h` : `${Math.round(hrs / 24)} days`;
  $('#phase-note').textContent = `over the window (${win}): interference ${md == null ? '—' : `${md.toFixed(1)} dB`} off the floor, `
    + `stations ${mg == null ? '—' : `${mg > 0 ? '+' : ''}${mg.toFixed(1)} dB`} over the better antenna, coherence ${mc == null ? '—' : mc.toFixed(2)} (medians); `
    + `a row ${h0.step_min} min, ${rows} rows, `
    + (all ? `${panels.length} band${panels.length > 1 ? 's' : ''} side by side` : `${h0.nchan} channels of ${h0.spacing_hz} Hz`);
}
document.addEventListener('change', (e) => {
  if (e.target.id === 'phase-band') { phaseH.band = e.target.value; phasePicture(true); }
  if (e.target.id === 'phase-plane') { phaseH.plane = e.target.value; drawPhase(); }
});

async function renderStatsWspr(force) {
  await wsprFetch(force);
  const d = wspr.data, box = $('#stats-wspr');
  box.hidden = !d || !!d.off;
  if (box.hidden) return;
  const site = status && typeof SkMap !== 'undefined' ? SkMap.site(status.locator, status.call) : null;
  const rows = d.stations.map((s) => {
    const ll = typeof SkMap !== 'undefined' ? SkMap.locToLL(s.grid) : null;
    return { ...s, km: site && ll ? SkMap.geo(site, ll.lat, ll.lon).km : null };
  });
  const key = wspr.sort, dir = wspr.down ? -1 : 1;
  rows.sort((a, b) => {
    const x = a[key], y = b[key];
    if (x == null || y == null) return x == null ? (y == null ? 0 : 1) : -1;
    return (typeof x === 'string' ? x.localeCompare(y) : x - y) * dir || b.last - a.last;
  });
  const cols = [
    ['call', 'call', 'l', 'the station heard'],
    ['grid', 'locator', 'l', 'the locator it sends (the longest heard)'],
    ['km', 'km', '', 'the distance from this station (its locator, else its call\'s DXCC)'],
    ['bands', 'bands', 'l', 'every band it was heard on in 24 h'],
    ['last', 'last heard UTC', 'l', 'the even minute of its newest decode — the band and the frequency beside'],
    ['snr', 'SNR', '', 'dB in 2500 Hz, the newest decode (wsprd)'],
    ['best', 'best', '', 'the best SNR in 24 h'],
    ['dbm', 'power', '', 'the power it sends, dBm (and in W)'],
    ['n', 'decodes', '', 'its decodes in 24 h, all bands'],
    ['drift', 'drift', '', 'Hz a minute, the newest decode'],
  ];
  const watt = (dbm) => { const w = 10 ** ((dbm - 30) / 10); return w >= 1 ? `${fmt(w, w < 10 ? 1 : 0)} W` : `${fmt(w * 1000, w < 0.01 ? 1 : 0)} mW`; };
  const cell = (r, k) => k === 'call' ? `<b>${esc(r.call)}</b>`
    : k === 'grid' ? esc(r.grid || '–')
    : k === 'km' ? (r.km == null ? '–' : fmt(r.km))
    : k === 'bands' ? esc(r.bands.replace(/,/g, ', '))
    : k === 'last' ? `${new Date(r.last * 1000).toISOString().slice(11, 16)} <span class="mut">${esc(r.band)} ${fmtKhz(r.freq / 1000, 3)}</span>`
    : k === 'snr' || k === 'best' ? `${fmt(r[k])} dB`
    : k === 'dbm' ? `${fmt(r.dbm)} <span class="mut">${watt(r.dbm)}</span>`
    : fmt(r[k]);
  const shown = wspr.all ? rows : rows.slice(0, 200);
  const calls = rows.length;
  $('#stats-wspr-h').textContent = `WSPR: the stations heard in the last ${d.hours} h · ${fmt(calls)} call${calls === 1 ? '' : 's'} · ${fmt(d.spots)} decodes`;
  $('#stats-wspr-t').innerHTML = '<tr>' + cols.map(([k, n, c, t]) =>
    `<th class="${c} sort${k === key ? ' on' : ''}" data-k="${k}" title="${esc(t)} — click: sort">${n}${k === key ? SkTheme.icon(wspr.down ? 'down2' : 'up2', 'sort-i') : ''}</th>`).join('') + '</tr>' +
    (shown.length ? shown.map((r) => '<tr>' + cols.map(([k, , c]) => `<td class="${c}">${cell(r, k)}</td>`).join('') + '</tr>').join('')
      : `<tr><td colspan="${cols.length}" class="mut">no WSPR station decoded in ${d.hours} h${status && status.wspr && status.wspr.on && !status.wspr.dials.length ? ' — no WSPR frequency inside the bands received' : ''}</td></tr>`);
  $('#stats-wspr-note').innerHTML = (rows.length > shown.length
    ? `the first ${fmt(shown.length)} of ${fmt(rows.length)} · <a href="#" id="wspr-all">show all</a> · ` : '') +
    (status && status.wspr && status.wspr.on
      ? `decoded on ${status.wspr.dials.map((x) => `${esc(x.band)} ${fmtKhz(x.dial_hz / 1000)}`).join(', ') || 'no frequency'}` +
        (status.wspr.upload ? ` · sent to WSPRnet as ${esc(status.wspr.call)}` : '')
      : 'WSPR is off now (Settings → Decoders) — the stations heard before');
}
on('#stats-wspr-t', 'click', (e) => {
  const th = e.target.closest('th[data-k]');
  if (!th) return;
  const k = th.dataset.k;
  if (wspr.sort === k) wspr.down = !wspr.down;
  else { wspr.sort = k; wspr.down = !['call', 'grid', 'bands'].includes(k); }
  renderStatsWspr();
});
on('#stats-wspr-note', 'click', (e) => {
  if (e.target.id !== 'wspr-all') return;
  e.preventDefault();
  wspr.all = true;
  renderStatsWspr();
});

// Statistics load for a while on a slow link (a range's stats.json is up to
// ~1 MB, the slider's history as much again) — a bar under the range says
// what is coming and how far it got (Dan, 2026-12-06: "uživatel neví, co se
// děje"). Every load in flight adds its bytes; the bar goes once all are in.
const stLoad = { jobs: new Map(), n: 0, err: '' };
function stLoadDraw() {
  const box = $('#stats-load');
  if (!box) return;
  const jobs = [...stLoad.jobs.values()];
  if (!jobs.length) {
    box.hidden = !stLoad.err;
    box.classList.toggle('err', !!stLoad.err);
    $('#stats-load-txt').textContent = stLoad.err;
    return;
  }
  let got = 0, total = 0, known = true;
  for (const j of jobs) { got += j.got; total += j.total; if (!j.total) known = false; }
  const kb = (v) => fmt(Math.round(v / 1024));
  box.hidden = false;
  box.classList.remove('err');
  box.classList.toggle('busy', !known);
  const pct = known && total ? Math.min(100, (100 * got) / total) : 0;
  box.querySelector('i').style.width = known ? `${pct.toFixed(1)}%` : '';
  box.setAttribute('aria-valuenow', known ? String(Math.round(pct)) : '');
  $('#stats-load-txt').textContent = 'Loading the statistics… ' +
    (known && total ? `${Math.round(pct)} % · ${kb(got)} of ${kb(total)} kB` : got ? `${kb(got)} kB` : 'asking the spotter');
}
// getJSON with its bytes on the bar
function stGet(url) {
  const id = ++stLoad.n;
  stLoad.jobs.set(id, { got: 0, total: 0 });
  stLoad.err = '';
  stLoadDraw();
  return getJSON(url, (got, total) => { stLoad.jobs.set(id, { got, total }); stLoadDraw(); })
    .catch((e) => {
      if (!/sign in|no seat/.test(e.message)) stLoad.err = 'The statistics did not load — the next try in 30 s.';
      throw e;
    })
    .finally(() => { stLoad.jobs.delete(id); stLoadDraw(); });
}

tabs.stats = {
  enter() { this.refresh(true); },
  async refresh(force) {
    // drawn before the first status came: again now that the station's place is known
    if (!force && stats.data && !stats.sited && status) renderStats();
    // history moves by the minute: refetch at most every 30 s
    if (!force && (stats.end || Date.now() - stats.at < 30000)) return;   // a past window stays
    ['#chart-spots', '#chart-active', '#chart-cpu', '#chart-temp', '#chart-mem', '#chart-disk'].forEach((id) => $(id).classList.add('loading'));
    stats.at = Date.now();                     // a failed load is tried again in 30 s, not at every status
    try {
      stats.data = await stGet(`stats.json?hours=${stats.hours}${stats.end ? `&end=${stats.end}` : ''}`);
      { const t = new Set(((status && status.bands) || []).filter((b) => b.time_only).map((b) => b.band)); stats.data.bands = stats.data.bands.filter((b) => !t.has(b)); }
      await scriptsReady;
    } catch (e) {
      return;
    }
    stats.at = Date.now();
    renderStats();
    Ncdxf.load(force);
    fetchLoss(force);
    renderStatsVisitors(force);
    renderStatsWspr(force);
    renderPhase(force);
    if (typeof Dbs !== 'undefined') Dbs.statsBox(force);
  },
};
// The time slider: shown while the range is shorter than the history kept;
// right = now, left = as far back as the oldest record. All charts follow.
// Above it, the whole history in small (spots per bucket, CW + RTTY) with the
// window the charts show as a frame that moves with the slider while it is
// dragged — and the frame can be dragged (or the history clicked) directly.
function sliderStep() { return stats.hours <= 24 ? 1 : stats.hours <= 168 ? 6 : stats.hours <= 2160 ? 24 : 24 * 7; }
const over = { key: '', at: 0, data: null, maxOff: 0, busy: false };
function renderTimebar(d) {
  const bar = $('#timebar'), inp = $('#t-end');
  const nowS = Math.floor(Date.now() / 1000);
  const back = d.first ? Math.floor((nowS - d.first) / 3600) - stats.hours : 0;
  bar.hidden = back < sliderStep();
  if (bar.hidden) return;
  const step = sliderStep(), maxOff = Math.floor(back / step) * step;
  inp.min = String(-maxOff); inp.max = '0'; inp.step = String(step);
  const off = stats.end ? Math.round((nowS - stats.end) / 3600) : 0;
  if (document.activeElement !== inp && !over.drag) inp.value = String(-Math.min(off, maxOff));
  over.maxOff = maxOff;
  timeLabel(-Number(inp.value));
  // the history the slider spans: fetched once per range, again after 5 min
  const key = `${maxOff + stats.hours}`;
  if ((over.key !== key || Date.now() - over.at > 300000) && !over.busy) {
    over.busy = true;
    stGet(`stats.json?hours=${Math.min(17520, maxOff + stats.hours)}`)
      .then((o) => { over.data = o; over.key = key; over.at = Date.now(); drawOver(); })
      .catch(() => {})
      .finally(() => { over.busy = false; });
  }
  drawOver();
}
// the overview's time axis: from the slider's leftmost window start to now
function overSpan() {
  const nowS = Math.floor(Date.now() / 1000);
  return { t0: nowS - (over.maxOff + stats.hours) * 3600, t1: nowS };
}
function drawOver() {
  const box = $('#t-over');
  if (!box || $('#timebar').hidden) return;
  const W = Math.max(200, box.clientWidth), H = 48;
  const { t0, t1 } = overSpan(), xt = (t) => ((t - t0) / (t1 - t0)) * W;
  let bars = '';
  const o = over.data;
  if (o) {
    const tot = Array.from({ length: o.n }, (_, i) => {
      let v = 0, any = false;
      for (const mm of [o.cw, o.rtty]) {
        if (!mm) continue;
        for (const b of o.bands) { const x = mm.spots[b][i]; if (x != null) { v += x; any = true; } }
      }
      return any ? v : null;
    });
    const mx = Math.max(1, ...tot.filter((v) => v != null));
    const bw = Math.max(1, xt(o.t0 + o.step_min * 60) - xt(o.t0));
    tot.forEach((v, i) => {
      if (!v) return;
      const x = xt(o.t0 + i * o.step_min * 60), h = Math.max(1, (H - 4) * Math.sqrt(v / mx));
      if (x + bw < 0 || x > W) return;
      bars += `M${x.toFixed(1)},${H}v${(-h).toFixed(1)}h${bw.toFixed(1)}v${h.toFixed(1)}Z`;
    });
  }
  const off = -Number($('#t-end').value), end = t1 - off * 3600, start = end - stats.hours * 3600;
  const a = Math.max(0, xt(start)), b = Math.min(W, xt(end));
  // the history dim, the charts' window bright inside a green frame
  box.innerHTML = `<svg viewBox="0 0 ${W} ${H}" height="${H}" preserveAspectRatio="none">` +
    `<defs><clipPath id="t-win"><rect x="${a.toFixed(1)}" y="0" width="${Math.max(2, b - a).toFixed(1)}" height="${H}"/></clipPath></defs>` +
    `<path d="${bars}" fill="var(--axis)" opacity=".7"/>` +
    `<rect class="win" x="${a.toFixed(1)}" y="1" width="${Math.max(3, b - a).toFixed(1)}" height="${H - 2}"/>` +
    `<path d="${bars}" fill="var(--text)" opacity=".8" clip-path="url(#t-win)"/>` +
    `${o ? '' : `<text x="${W / 2}" y="${H / 2 + 4}" text-anchor="middle" font-size="11" fill="var(--tick)">loading the history…</text>`}</svg>`;
}
function timeLabel(offH) {
  const nowS = Math.floor(Date.now() / 1000), end = nowS - offH * 3600, start = end - stats.hours * 3600;
  const f = (t) => { const x = new Date(t * 1000); return `${x.getUTCDate()}.${x.getUTCMonth() + 1}.${stats.hours > 2160 ? x.getUTCFullYear() : ''} ${String(x.getUTCHours()).padStart(2, '0')}:00`; };
  $('#t-label').textContent = offH ? `${f(start)} – ${f(end)} UTC` : `the last ${stats.hours >= 48 ? `${stats.hours / 24} days` : `${stats.hours} h`}, up to now`;
  $('#t-now').disabled = !offH;
}
on('#t-end', 'input', (e) => { timeLabel(-Number(e.target.value)); drawOver(); });
on('#t-end', 'change', (e) => {
  const off = -Number(e.target.value);
  stats.end = off ? Math.floor(Date.now() / 1000) - off * 3600 : null;
  tabs.stats.refresh(true);
});
// the overview: press or drag puts the window's middle under the pointer
function overPick(e) {
  const box = $('#t-over'), r = box.getBoundingClientRect(), { t0, t1 } = overSpan();
  const t = t0 + ((e.clientX - r.left) / r.width) * (t1 - t0) + (stats.hours * 3600) / 2;
  const step = sliderStep();
  const off = Math.min(over.maxOff, Math.max(0, Math.round((t1 - t) / 3600 / step) * step));
  $('#t-end').value = String(-off);
  timeLabel(off);
  drawOver();
}
on('#t-over', 'pointerdown', (e) => {
  over.drag = true;
  e.currentTarget.setPointerCapture(e.pointerId);
  overPick(e);
});
on('#t-over', 'pointermove', (e) => { if (over.drag) overPick(e); });
const overDone = () => {
  if (!over.drag) return;
  over.drag = false;
  $('#t-end').dispatchEvent(new Event('change'));
};
on('#t-over', 'pointerup', overDone);
on('#t-over', 'pointercancel', overDone);
on('#t-now', 'click', () => { stats.end = null; tabs.stats.refresh(true); });

for (const b of document.querySelectorAll('#range button')) {
  b.addEventListener('click', () => {
    stats.hours = Number(b.dataset.h);
    stats.end = null;
    for (const o of document.querySelectorAll('#range button')) o.classList.toggle('on', o === b);
    tabs.stats.refresh(true);
  });
}
let resizeT = 0;
window.addEventListener('resize', () => {
  clearTimeout(resizeT);
  resizeT = setTimeout(() => { if (tab === 'stats') renderStats(); }, 150);
});

// ---- settings --------------------------------------------------------------------
const cfg = { data: null, dirty: false };
// The settings in tabs of related ones, each a page; the form is one (Save
// takes every tab). A tab with an edit not saved carries a dot, one with a
// field marked wrong a red one; the tab is kept for a reload.
// Seven tabs by the manager's questions since 2026-12-05 (Station, Receiver,
// Bands & modes, Decoders, Spots out, Visitors, System); a tab of before (kept
// in sessionStorage, or named by older code) opens where its settings went.
const PANE_WAS = { radio: 'receiver', rp: 'receiver', decoding: 'decoders', digital: 'decoders', feed: 'spots',
  filters: 'spots', network: 'visitors' };
const paneName = (n) => PANE_WAS[n] || n || 'station';
let setPane = (() => { try { return paneName(sessionStorage.getItem('ionospotter-settab')); } catch (e) { return 'station'; } })();
let setLast = setPane === 'log' ? 'station' : setPane;      // the last part with settings on it: the Log has none
const paneShown = (b) => b && getComputedStyle(b).display !== 'none';
function showPane(name) {
  name = paneName(name);
  const btns = [...document.querySelectorAll('#set-tabs button[data-pane]')];
  let b = btns.find((x) => x.dataset.pane === name);
  if (!paneShown(b)) b = btns.find(paneShown);       // a tab hidden now (nothing but advanced settings on it)
  if (!b) return;
  setPane = b.dataset.pane;
  for (const x of btns) { x.classList.toggle('on', x === b); x.setAttribute('aria-selected', String(x === b)); }
  for (const p of document.querySelectorAll('#settings .set-pane')) p.hidden = p.dataset.pane !== setPane;
  try { sessionStorage.setItem('ionospotter-settab', setPane); } catch (e) { /* private window */ }
  if (setPane !== 'log') setLast = setPane;
  $('#set-actions').hidden = setPane === 'log';      // nothing to save there
  const row = $('#set-tabs'), r = row.getBoundingClientRect(), t = b.getBoundingClientRect();
  if (t.left < r.left || t.right > r.right) row.scrollLeft += t.left - r.left - (r.width - t.width) / 2;   // a narrow window: the row scrolls
  if (setPane === 'bands') wkLanFetch();
  if (setPane === 'log' && tab === 'settings') logRefresh().catch(() => {});   // no answer: the next poll's
}
// from the Log back to the settings: the first part with a change not saved, else the last one open
function paneSettings() {
  if (setPane !== 'log') return;
  const b = document.querySelector('#set-tabs button.err, #set-tabs button.chg');
  showPane(b ? b.dataset.pane : setLast);
}
on('#set-tabs', 'click', (e) => { const b = e.target.closest('button[data-pane]'); if (b) showPane(b.dataset.pane); });
// A note under a field or a tile: its first sentence stays in sight, the rest
// folds under "(i) more" (the i drawn by the stylesheet: no font needed — Dan, 2026-12-05: walls of text under nearly every
// field). A note of one sentence, a short one, a warning, one the page writes
// itself (it has an id), the board's card and the notes marked data-nofold
// stay as they are. The nodes are moved, never written anew — a link or a
// field inside keeps its listeners.
const NOTE_MIN = 150, NOTE_MIN_REST = 70;
const NOTE_ABBR = /(?:\b(?:e\.g|i\.e|vs|cf|approx|ca|No)|\.\.)$/;
// where the first sentence of a note's own text ends: . ! or ? (and a closing
// quote or bracket), then a space and a capital, a digit or an opening quote
// or bracket — or the text's end when more of the note follows it; -1 = none
function noteCut(text, more) {
  const re = /[.!?]["”')\]]?(?=\s+["“'(\[]?[A-Z0-9]|\s*$)/g;
  for (let m; (m = re.exec(text));) {
    const end = m.index + m[0].length;
    if (NOTE_ABBR.test(text.slice(0, m.index))) continue;
    if (/^\s*$/.test(text.slice(end)) && !more) return -1;   // the note's own end
    return end;
  }
  return -1;
}
function noteFold(n) {
  if (n.textContent.length < NOTE_MIN) return;
  let cut = null;
  for (const c of [...n.childNodes]) {               // only the note's own text: never inside <b>, <code>, a link
    if (c.nodeType !== 3) continue;
    const k = noteCut(c.data, !!c.nextSibling);
    if (k >= 0) { cut = c.splitText(k); break; }
  }
  if (!cut) return;
  const tail = [];
  for (let x = cut; x; x = x.nextSibling) tail.push(x);
  if (tail.reduce((t, x) => t + x.textContent.trim().length, 0) < NOTE_MIN_REST) { n.normalize(); return; }
  const rest = document.createElement('span'), a = document.createElement('a');
  rest.className = 'note-rest';
  rest.hidden = true;
  for (const x of tail) rest.appendChild(x);
  a.href = '#';
  a.className = 'note-more';
  a.setAttribute('role', 'button');
  a.setAttribute('aria-expanded', 'false');
  a.textContent = 'more';
  n.append(' ', a, rest);
}
for (const n of document.querySelectorAll('#settings .set-pane small, #settings .set-pane p.note')) {
  if (n.id || n.hidden || n.dataset.nofold != null || n.matches('.bad, .warn, .ferr, .inline-w') ||
      n.closest('#rp-card, details.more, .mx-pop, label.check, .upd, .dcw') || n.querySelector('[id], button, input, select')) continue;
  noteFold(n);
}
on('#settings', 'click', (e) => {
  const a = e.target.closest && e.target.closest('a.note-more');
  if (!a) return;
  e.preventDefault();
  const rest = a.nextElementSibling, open = rest.hidden;
  rest.hidden = !open;
  a.textContent = open ? 'less' : 'more';
  a.setAttribute('aria-expanded', String(open));
});
// a link from one part of the settings to another: the matrix, the routes
const SET_GOTO = { mx: ['bands', '#mx-card'], routes: ['spots', '#routes'] };
on('#settings', 'click', (e) => {
  const a = e.target.closest && e.target.closest('a[data-goto]');
  if (!a) return;
  e.preventDefault();
  const [pane, sel] = SET_GOTO[a.dataset.goto] || [];
  if (!pane) return;
  showPane(pane);
  const t = $(sel);
  if (t) t.scrollIntoView({ block: 'center', behavior: 'smooth' });
});
const paneOf = (el) => el && el.closest && el.closest('.set-pane');
function paneMark(cls, els) {
  for (const b of document.querySelectorAll('#set-tabs button')) b.classList.remove(cls);
  for (const el of els) {
    const p = paneOf(el);
    const b = p && document.querySelector(`#set-tabs button[data-pane="${p.dataset.pane}"]`);
    if (b) b.classList.add(cls);
  }
}
function paneChanged(e) {
  const p = paneOf(e.target);
  if (!p || !cfg.data || (!e.target.name && !e.target.closest('#band-rows, #matrix, #mx-pop, #routes, #rot-tab'))) return;   // a config field only
  const b = document.querySelector(`#set-tabs button[data-pane="${p.dataset.pane}"]`);
  if (b) b.classList.add('chg');
}
on('#settings', 'input', paneChanged);
on('#settings', 'change', paneChanged);
// An edit not saved yet: a bar in the header on every tab, and the browser
// asks before the page is left.
function setDirty(v) {
  cfg.dirty = v;
  const bar = $('#unsaved');
  if (bar) bar.hidden = !v;
}
addEventListener('beforeunload', (e) => {
  if (!cfg.dirty) return;
  e.preventDefault();
  e.returnValue = '';
});
on('#unsaved-show', 'click', () => { show('settings'); paneSettings(); });
on('#unsaved-save', 'click', () => { show('settings'); paneSettings(); $('#settings').requestSubmit(); });
on('#unsaved-discard', 'click', () => {
  if (tab === 'settings') tabs.settings.refresh(true); else setDirty(false);
});
// A call and a locator in capitals, whatever is typed (the caret stays put).
const upperFields = () => document.querySelectorAll('#settings input.upper');
on('#settings', 'input', (e) => {
  const t = e.target;
  if (!t.classList || !t.classList.contains('upper')) return;
  const u = t.value.toUpperCase();
  if (u === t.value) return;
  const a = t.selectionStart, b = t.selectionEnd;
  t.value = u;
  try { t.setSelectionRange(a, b); } catch (err) { /* not a text field */ }
});
const MAX_BANDS = 8;          // receivers an IP: the bands on it (a Red Pitaya's IP A, IP B)
// 384 kHz: 4 (the board's ARM); IP B on a board with one IP: none
const maxOn = (ip) => (ip === 'b' && rpOn() && !skrsOn() && !twoIps() ? 0 : ipRate(ip) === 384000 ? 4 : MAX_BANDS);
const MAX_LISTED = 32;        // [bands] lines, the ones off included

// Read-only settings (an address outside [web] settings_from) stay readable:
// a choice list still opens to show its options, a text field can be selected
// and copied — only nothing takes a change. Ticks and buttons are disabled.
function applyLock(root, may) {
  for (const inp of root.querySelectorAll('input, select, button')) {
    if (inp.tagName === 'SELECT') {
      inp.disabled = false;
      inp.dataset.locked = may ? '' : '1';
      inp.dataset.v = inp.value;
    } else if (inp.tagName === 'BUTTON' || inp.type === 'checkbox' || inp.type === 'file') {
      inp.disabled = !may;
    } else {
      inp.disabled = false;
      inp.readOnly = !may;
    }
  }
}
// a locked list snaps back to its value before anything sees the change
for (const ev of ['input', 'change']) {
  on('#settings', ev, (e) => {
    const t = e.target;
    if (t.tagName === 'SELECT' && t.dataset.locked === '1') {
      t.value = t.dataset.v;
      e.stopImmediatePropagation();
    }
  }, true);
}

// The segments a rate offers, as CW Skimmer offers them: per band its low
// edge and how many segments each rate takes (48, 96, 192 kHz). A segment
// spans 91/96 of the rate (45.5, 91, 182 kHz — the rest is the filter's
// edge), the first from the band's low edge, the next right above it. The
// rate is one for every receiver (the Red Pitaya's), so it sets the list;
// up to 8 of them are on (its receivers).
// (the last column, 384 kHz: not CW Skimmer's — a segment of 364 kHz each)
// 60 m (Dan, 2026-12-04; not in CW Skimmer's list): from 5330 kHz, so the
// first segment holds WRC-15's 5351.5–5366.5 kHz, its FT8 and WSPR dials
// and the US channels from 5332 kHz
const SEG_BANDS = [['160m', 1800000, 1, 1, 1, 1], ['80m', 3500000, 2, 1, 1, 1], ['60m', 5330000, 1, 1, 1, 1], ['40m', 7000000, 1, 1, 1, 1],
  ['30m', 10100000, 1, 1, 1, 1], ['20m', 14000000, 2, 1, 1, 1], ['17m', 18068000, 1, 1, 1, 1], ['15m', 21000000, 2, 1, 1, 1],
  ['12m', 24890000, 1, 1, 1, 1], ['10m', 28000000, 2, 2, 1, 1], ['6m', 50000000, 4, 2, 1, 1]];
// Under 160 m: the band of the long-wave time signals (docs/TIMESIGNALS.md),
// one mode in it, `time`. Its centre takes the most of them its rate holds
// (each ± 1 kHz inside 0.474 of the rate, timesig.h): all six at 192 kHz.
const LF = 'LF';
const TIME_HZ = [['RTZ', 50000, 'rtz'], ['MSF', 60000, 'msf'], ['WWVB', 60000, 'wwvb'], ['RBU', 66666.7, 'rbu'], ['DCF77', 77500, 'dcf77'], ['ALS162', 162000, 'als162'], ['PCSK225', 225000, 'pcsk225']];
// Of MSF and WWVB, both on 60 kHz, a station has the nearer (status.json `time_near`; an older one, or none yet: MSF)
const timeNear = (key) => (status && status.time_near ? status.time_near.includes(key) : key !== 'wwvb');
const timeHere = () => TIME_HZ.filter(([, , key]) => timeNear(key));
const lfHz = (rate) => ({ 48000: 68000, 96000: 94000, 384000: 200000 }[rate] || 138000);
const isTime = (b) => !!b.time || (!!b.seg && b.name === LF);
// … and nothing else in it: on both antennas each is decoded by itself, nothing is combined
const timeOnly = (b) => isTime(b) && !MX_MODES.some(([k]) => b[k]);
const timeModes = () => ({ ...defModes(), ...Object.fromEntries(MX_MODES.map(([k]) => [k, false])), time: true });
const timeHeld = (b, f) => Math.abs(f - bandHz(b)) + 1000 <= 0.474 * bandOwnRate(b);
function segments(rate) {
  const col = rate === 48000 ? 2 : rate === 192000 ? 4 : rate === 384000 ? 5 : 3, step = (rate * 91) / 96;
  const out = [{ name: LF, hz: lfHz(rate), time: true }];
  for (const b of SEG_BANDS) {
    for (let k = 0; k < b[col]; k++) out.push({ name: k ? `${b[0]}-${k + 1}` : b[0], hz: Math.round(b[1] + step / 2 + k * step) });
  }
  return out;
}
const bandRate = () => Number($('[name="radio.rate"]').value) || 96000;
const parseKhz = (v) => parseFloat(String(v).replace(/\s/g, '').replace(',', '.'));
// a band's centre in Hz: the one typed, else its segment's
const bandHz = (b) => (b.khz ? Math.round(parseKhz(b.khz) * 1000) : b.def);
// IQ on the wire for n receivers at a rate (HPSDR P1: 24-bit I and Q per
// receiver and a 16-bit mic word per sample, 504 bytes of them in each half
// of a 1032-byte packet; + Ethernet, IP and UDP headers)
function wireMbps(n, rate) {
  if (!n) return 0;
  return (rate / (2 * Math.floor(504 / (6 * n + 2)))) * (1032 + 42) * 8 / 1e6;
}

// The rows: every segment of the rate (a band of the config with its name
// takes it, its own centre kept — empty = the segment's) and the config's
// other bands as bands of the user's own, all in frequency order = the
// receivers' order. A segment band the new rate has not (80m-2 at 96 kHz)
// stays as a band of its own while it is on or set up, else it goes.
function withSegments(list, rate) {
  const left = [...list];
  const out = [];
  for (const s of segments(rate)) {
    const i = left.findIndex((b) => b.name === s.name), b = i >= 0 ? left.splice(i, 1)[0] : null;
    if (s.time) s.hz = lfHz(b && ownRates(b) && b.rate ? b.rate : rate);
    if (!b) { out.push({ seg: true, def: s.hz, name: s.name, khz: '', ...(s.time ? timeModes() : defModes()), on: false, worker: '', ip: 'a', input: 1 }); continue; }
    const hz = bandHz(b);
    out.push({ ...b, seg: true, def: s.hz, khz: b.khz && hz !== s.hz && !(b.seg && hz === b.def) ? b.khz : '' });
  }
  for (const b of left) {
    if (b.seg && !b.on && !setUp(b)) continue;
    out.push({ ...b, seg: false, khz: b.khz || fmtKhz(b.def / 1000, null, ' '), def: 0 });
  }
  return out.sort((a, b) => (bandHz(a) || Infinity) - (bandHz(b) || Infinity));
}
// a band off that is still saved: its own, or a segment set up beyond a plain CW one
function setUp(b) {
  const d = isTime(b) ? timeModes() : defModes();
  const modes = MX_MODES.some(([k]) => !!b[k] !== d[k]) || !!b.time !== !!d.time || !!b.engine || Object.keys(b.sched || {}).length > 0;
  return !b.seg || modes || !!b.worker || !!b.khz || b.ip === 'b' || b.ip === 'ab' || b.input === 2 || b.input === 12;
}
// The band × mode matrix (Dan, 2026-11-27): what a band decodes, each mode
// with an optional schedule (schedule.h), CW with its engine. A new band
// decodes everything; the row of Bands carries it (tr.dataset.modes).
const MX_MODES = [['cw', 'CW'], ['rtty', 'RTTY'], ['ft8', 'FT8'], ['ft4', 'FT4'], ['js8', 'JS8'], ['wspr', 'WSPR'], ['jtty', 'JTTY'], ['ohf', 'OHF']];
const defModes = () => ({ cw: true, engine: '', rtty: true, rtty_engine: '', ft8: true, ft4: true, js8: true, wspr: true, jtty: true, ohf: true, time: false, sched: {}, rot: [] });
function modesOf(tr) {
  try { return { ...defModes(), ...JSON.parse(tr.dataset.modes || '{}') }; } catch (e) { return defModes(); }
}
const modesPick = (b) => ({ cw: !!b.cw, engine: b.engine || '', rtty: !!b.rtty, rtty_engine: b.rtty_engine || '',
  ft8: !!b.ft8, ft4: !!b.ft4,
  js8: !!b.js8, wspr: !!b.wspr, jtty: !!b.jtty, ohf: !!b.ohf, time: !!b.time, sched: { ...(b.sched || {}) },
  rot: [...(b.rot || [])] });               /* rot: its sets (Band rotation, below) */
// the board's two IPs: a Red Pitaya source only; extended = IN1 → A, IN2 → B
const rpOn = () => $('[name="radio.type"]').value === 'hpsdr-p1';
const rpSplit = () => !skrsOn() && $('[name="rp.mode"]').value === 'extended';
// SKRS (the skimmer's own bitstream): no IPs — slots, each band its own rate
// ---- the board (docs/BOARDS.md): Receiver → Board ([rp] board), else the one found ----
// /api/config's boards: {key, name, zynq, adc_hz, adc_bits, f_max, stock
// none|p1-122|p1-125, stock_rate_max, slots, fast, fast_slots, bit, bit_fast, fs_dbm,
// inputs, stock_name}
const boardTab = () => (cfg.data && cfg.data.boards) || [];
const boardByKey = (k) => (k && boardTab().find((b) => b.key === k)) || null;
// the board the spotter found — the agent's word or rp_manage's probe, never [rp] board's own echo
function boardFound() {
  const s = typeof status !== 'undefined' && status && status.rp_board;
  if (s && s.from !== 'config') return boardByKey(s.key);
  const p = rp.d && rp.d.board;
  return p && p.key && p.why !== 'config' ? boardByKey(p.key) : null;
}
// (the setup guide, while open, by its own choice: its board step)
const boardNow = () => {
  const g = document.querySelector('#wizard[open] input[name="wz-board"]:checked');
  return (g && boardByKey(g.value)) || boardByKey(($('[name="rp.board"]') || {}).value) || boardFound();
};
// a second IP: Pavel Demin's 122.88 receiver's, or the agent's on a bitstream of
// 16 slots or more (config.c board_two_ips); not known = two, as before
const twoIps = () => { const b = boardNow(); return !b || b.stock === 'p1-122' || b.slots >= 16; };
// the board's own receiver: its name, its top rate (0 = none of its own)
const stockName = (b = boardNow()) => (!b || b.key === '122-16' ? 'Pavel Demin\'s original receiver' : b.stock_name || 'the board\'s own receiver');
// a board's name inside a sentence (the TRX-duo without its "(Red Pitaya-compatible)")
const boardShort = (b) => (b ? b.name.replace(/ \(Red Pitaya-compatible\)$/, '') : 'board');
const stockRateMax = () => { const b = boardNow(); return b ? b.stock_rate_max : 384000; };
// the bitstream's slots: the board's (24 not known), or its fast variant's beside the 4 fast
// receivers (16 on a Zynq-7020, 4 on a Zynq-7010 — docs/FASTRX.md, BOARDS.md)
const fastOn = () => rpOn() && ($('[name="rp.stream"]') || {}).value === 'skrs-fast';
const slotsMax = () => (fastOn() ? ((boardNow() || {}).fast_slots ?? 16) : (boardNow() || { slots: 24 }).slots);
const skrsOn = () => rpOn() && /^skrs(-fast)?$/.test(($('[name="rp.stream"]') || {}).value || '');
// (the test signal's band of time signals has one too: source_mock.c)
const ownRates = (b) => skrsOn() || (isTime(b) && $('[name="radio.type"]').value === 'mock');
const bandOwnRate = (b) => (ownRates(b) && b.rate) || bandRate();
const ipRate = (ip) => (ip === 'b' && Number($('[name="rp.b_rate"]').value)) || bandRate();
// A band's CW engine: '' = the default ([decode] engine, "cw" in [bands]),
// so a new default reaches it; a named one (cw:v4) stays whatever the
// default becomes. The file cannot tell "cw:v3" under a v3 default from
// "cw", so a band on the default's engine reads back as the default.
const ENGINE_SHORT = { v3: 'v3.1', v4: 'v4.1 DeepCW', v2: 'v2', deepcw: 'DeepCW v1' };
function defaultEngineText() {
  const e = $('[name="decode.engine"]').value || 'v4';
  return `default (${ENGINE_SHORT[e] || e})`;
}
// A digital mode's depth under its tick, as the engine's name under CW's and
// RTTY's (Dan, 2026-12-05: "pod digitální módy nastavení hloubky dekódování,
// když u CW a RTTY je dekodér"): the decoder's own setting — one for every
// band (Decoders, advanced) — in a word, def = it is the default
const JS8_SUBS = [['normal', '15 s'], ['fast', '10 s'], ['turbo', '6 s'], ['slow', '30 s, the deepest']];
function js8Subs() {
  const got = (($('[name="js8.submodes"]') || {}).value || '').toLowerCase().split(/[\s,]+/).filter(Boolean);
  const set = JS8_SUBS.map(([k]) => k).filter((k) => got.includes(k));
  return set.length ? set : JS8_SUBS.map(([k]) => k);            // empty = all four
}
function digDepth(k) {
  const f = (n) => $(`[name="${n}"]`) || {};
  if (k === 'ft8' || k === 'ft4') {
    const d = f('ft8.depth').value || '2';
    return { text: { 1: 'Fast', 2: 'Normal', 3: 'Deep' }[d] || `depth ${d}`, def: d === '2', cost: costOf(f('ft8.depth')),
             tip: `FT8 and FT4 depth ${d} of 3 (WSJT-X's Decode menu: Fast, Normal, Deep)` };
  }
  if (k === 'js8') {
    // the decoder started anew every period (js8.serve off) costs about ten
    // times the CPU of the kept-running one (34 s against 3 s of CPU in 180 s
    // a frequency, 2026-12-05; docs/JS8.md 144 against 14): said under the
    // tick — it hid in Decoders' advanced settings
    const set = js8Subs(), kept = f('js8.serve').checked !== false;
    return { text: `${set.length === JS8_SUBS.length ? '4 submodes' : set.length <= 2 ? set.join('+') : `${set.length} submodes`}${kept ? '' : ' · restarted'}`,
             def: set.length === JS8_SUBS.length && kept, cost: costOf(f('js8.serve')),
             tip: `JS8 submodes decoded: ${set.join(', ')}${kept ? '' : ' · not kept running'}` };
  }
  if (k === 'wspr') {
    const deep = !!f('wspr.deep').checked, sub = f('wspr.subtract').checked !== false;
    return { text: `${deep ? 'Deep' : 'Normal'}${sub ? '' : ' · 1 pass'}`, def: !deep && sub,
             tip: `WSPR: ${deep ? 'the deeper candidate search' : 'the normal candidate search'}, ${sub ? 'decoded signals subtracted and the rest decoded again' : 'one pass (nothing subtracted)'}` };
  }
  return null;
}
// … and in the cell's panel: the same setting, changed there (it writes the
// Decoders field, so Save lists it once)
function digPanel(mode) {
  const f = (n) => $(`[name="${n}"]`) || {};
  const note = '<small>the decoder\'s own setting — one for every band (the same field as under Decoders, advanced settings)</small>';
  if (mode === 'ft8' || mode === 'ft4') {
    const s = f('ft8.depth');
    return `<label>Depth — FT8 and FT4 <select data-dig="ft8.depth">${[...(s.options || [])].map((o) =>
      `<option value="${esc(o.value)}"${o.value === s.value ? ' selected' : ''}>${esc(o.textContent)}</option>`).join('')}</select>${costNote('ft8.depth')}${note}</label>`;
  }
  if (mode === 'js8') {
    const set = js8Subs();
    return `<div>Submodes — JS8</div><div class="mx-subs">${JS8_SUBS.map(([k, t]) =>
      `<label class="check"><input type="checkbox" data-sub="${k}"${set.includes(k) ? ' checked' : ''}> ${k} <small>(${t})</small></label>`).join('')}</div>` +
      `<label class="check"><input type="checkbox" data-dig="js8.serve"${f('js8.serve').checked !== false ? ' checked' : ''}> one decoder per frequency kept running</label>${costNote('js8.serve')}${note}`;
  }
  if (mode === 'wspr') {
    return `<label class="check"><input type="checkbox" data-dig="wspr.deep"${f('wspr.deep').checked ? ' checked' : ''}> Deeper candidate search <small>(slower, a few more decodes)</small></label>` +
      `<label class="check"><input type="checkbox" data-dig="wspr.subtract"${f('wspr.subtract').checked !== false ? ' checked' : ''}> Subtract decoded signals <small>(off = one pass)</small></label>${note}`;
  }
  return '';
}
// the RTTY engine the same way: a band's own (rtty:deep) or [decode] rtty_engine's
const RTTY_ENGINE_SHORT = { classic: 'classic', deep: 'DeepRTTY' };
function defaultRttyEngineText() {
  const e = $('[name="decode.rtty_engine"]').value || 'classic';
  return `default (${RTTY_ENGINE_SHORT[e] || e})`;
}

// ---- who decodes a band (Bands & modes → decoded by) ----
// A pick, never a name typed (Dan, 2026-12-17: "proč musím zadávat název pc,
// když se workery mohou samy propagovat do sítě … rozbalovací paleta s
// výběrem — outsourcované řádky barevně zvýrazněné"): the PCs connected to
// this hub now (status.json hub.workers — a worker whose Source is "a hub",
// Hosts auto, connects by itself and waits idle until a band names it), the
// workers the LAN's discovery finds (searched as the tab opens, a minute
// apart) and a name a band has already. Each PC its own colour, its rows
// and its matrix line tinted with it, a legend under the table.
const WK_COL = [6, 2, 7, 3, 5, 4, 1, 8].map((i) => SkTheme.c(`--s${i}`));   // apart, in order
const WK_AUTO = SkTheme.c('--text-3');
const wk = { lan: [], lanAt: 0, sig: '' };
function wkKnown() {                                  /* name → what this hub knows of it */
  const m = new Map();
  for (const w of (status && status.hub && status.hub.workers) || []) {
    m.set(w.name, { live: true, helper: !!w.auto, n: (w.bands || []).length, addr: w.addr });
  }
  for (const s of wk.lan) {
    if (s.role === 'worker' && s.name && !m.has(s.name)) m.set(s.name, { lan: true, addr: s.addr, of: s.radio || '' });
  }
  m.delete('auto');
  return m;
}
// a colour a name, the names in order: two PCs never share one (eight first)
function wkColours(names) {
  const col = new Map([...names].sort().map((n, i) => [n, WK_COL[i % WK_COL.length]]));
  col.set('auto', WK_AUTO);
  return col;
}
// a row's pick: its select's, or the config's until the list is filled
const wkOf = (s) => (s.options.length ? s.value : s.dataset.v || '');
function wkNamed() {                                  /* the names the rows hold now */
  return [...document.querySelectorAll('#band-rows select[data-k=worker]')].map(wkOf).filter(Boolean);
}
const wkCol = () => wkColours(new Set([...wkKnown().keys(), ...wkNamed().filter((n) => n !== 'auto')]));
function wkLabel(n, k) {
  if (n === '') return 'this PC';
  if (n === 'auto') return 'any helper on the LAN (offered)';
  if (!k) return `${n} — not connected`;
  if (k.live) return `${n} — ${k.helper ? 'helper, ' : ''}${k.n ? `decoding ${k.n} band${k.n > 1 ? 's' : ''}` : 'connected, idle'}`;
  return `${n} — on the LAN${k.of ? `, a worker of ${k.of}` : ''}`;
}
function wkOptions(cur, known, col) {
  const names = new Set(known.keys());
  if (cur && cur !== 'auto') names.add(cur);
  return ['', 'auto', ...[...names].sort()].map((n) =>
    `<option value="${esc(n)}"${n ? ` style="color:${col.get(n) || ''}"` : ''}${n === cur ? ' selected' : ''}>${esc(wkLabel(n, known.get(n)))}</option>`).join('');
}
// the selects' lists, the rows' colours, the legend, the column in sight —
// on every status poll while Settings are open (a list rebuilt only when it
// changed: an open drop-down stays open)
function wkRefresh() {
  const sels = [...document.querySelectorAll('#band-rows select[data-k=worker]')];
  const known = wkKnown(), named = wkNamed(), col = wkCol();
  const sig = JSON.stringify([[...known].map(([n, k]) => [n, wkLabel(n, k)]), [...new Set(named)].sort()]);
  for (const s of sels) {
    if (sig !== wk.sig || !s.options.length) {
      const v = wkOf(s);
      s.innerHTML = wkOptions(v, known, col);
      s.value = v;
    }
    const tr = s.closest('tr'), v = s.value;
    tr.classList.toggle('wk', !!v);
    if (v) tr.style.setProperty('--wk', col.get(v)); else tr.style.removeProperty('--wk');
    s.title = v ? `decoded by ${v === 'auto' ? 'a helper that joins by itself' : v}: received here, its IQ passed on` : 'decoded here';
  }
  wk.sig = sig;
  const f = $('#settings');
  if (f) f.classList.toggle('wk-seen', known.size > 0 || named.length > 0);
  const note = $('#wk-note');
  if (!note) return;
  const hubOn = !$('[name="hub.enabled"]') || $('[name="hub.enabled"]').checked;
  const per = new Map();
  for (const n of named) per.set(n, (per.get(n) || 0) + 1);
  const chip = (n, txt) => `<span class="wk-chip" style="--wk:${col.get(n)}"><i></i><b>${esc(n === 'auto' ? 'any helper' : n)}</b> ${esc(txt)}</span>`;
  const parts = [];
  for (const n of [...new Set([...per.keys(), ...known.keys()])].sort()) {
    const k = known.get(n), c = per.get(n) || 0;
    const what = c ? `${c} band${c > 1 ? 's' : ''}` : 'no band here';
    parts.push(chip(n, n === 'auto' ? `${what} offered` : `${what} · ${k ? (k.live ? 'connected' : 'on the LAN, not connected') : 'not connected'}`));
  }
  note.classList.toggle('bad', !hubOn && named.length > 0);
  note.innerHTML = !hubOn && named.length > 0
    ? 'Another PC decodes a band here, but this hub is off: System → Other spotters → tick “a hub”.'
    : (parts.length ? parts.join('') : '') +
      (known.size ? '' : '<span class="mut">No other PC is connected: on it, Settings → Receiver → Source “a hub” (Hosts auto) — it then appears in this list by itself.</span>');
  note.hidden = false;
}
on('[name="hub.enabled"]', 'change', () => wkRefresh());
// the LAN's spotters (GET /api/spotters: a broadcast, 0.8 s), at most once a minute
async function wkLanFetch(force) {
  if (!force && Date.now() - wk.lanAt < 60000) return;
  wk.lanAt = Date.now();
  try {
    const d = await getJSON('api/spotters');
    wk.lan = d.found || [];
    wkRefresh();
  } catch (e) { /* not a manager, or no answer: the connected ones only */ }
}

// A band's row. The antenna column is the one choice of what the band listens
// to (Dan, 2026-12-05: phasing was switched in two columns): IN1, IN2, or
// both combined (Φ). The file keeps its keys: both is ip=ab (a receiver on
// each IP) or in=12 (two receivers of one IP — two slots of IonoSpotter's own
// bitstream, which has no IPs, so there the IP column is not shown at all).
// With Pavel Demin's original the IP column says where the receivers are
// taken: A or B, and for a band on both antennas A (2 receivers), B (2
// receivers) or A + B (1 on each). Inputs = Split: the antenna names the IP.
function bandRow(b, may, rx, rate) {
  if (skrsOn() && b.ip === 'b') b.ip = 'a';          /* SKRS has no IPs */
  if (skrsOn() || (ownRates(b) && b.rate)) rate = bandOwnRate(b);
  const time = isTime(b);                            /* on this PC (config.c) */
  if (b.seg && time) b.def = lfHz(rate);
  const split = rpSplit();
  const ip = b.ip === 'b' || b.ip === 'ab' ? b.ip : 'a';
  const input = ip === 'ab' ? 12 : split ? (ip === 'b' ? 2 : 1) : b.input === 12 ? 12 : b.input === 2 ? 2 : 1;
  const both = input === 12;
  const tr = document.createElement('tr');
  tr.dataset.phase = b.phase || '';
  const dis = may ? '' : ' disabled';
  tr.classList.toggle('off', !b.on);
  tr.dataset.seg = b.seg ? b.name : '';
  tr.dataset.def = b.def || '';
  tr.dataset.ip0 = ip;                               /* what the row had: a choice refused goes back to it */
  tr.dataset.in0 = String(input);
  const hz = bandHz(b);
  const span = Number.isFinite(hz) && hz > 0
    ? `${fmtKhz((hz - rate / 2) / 1000, 0, ' ')} – ${fmtKhz((hz + rate / 2) / 1000, 0, ' ')}` : '–';
  const bothTip = `both antennas at this centre — ${antIn(0)} and ${antIn(1)} — combined channel by channel before decoding (phasing): ` +
    `${skrsOn() ? 'two slots' : 'two receivers — two of one IP, or one on each IP (the column IP)'}; needs IonoSpotter's agent on the board. ` +
    'How they are combined: the list under the table';
  const timeTip = `both antennas at this centre — ${antIn(0)} and ${antIn(1)} —, each decoded by itself, every station taken from the one that ` +
    `measures it better; never combined: ${skrsOn() ? 'two slots' : 'two receivers'}; needs IonoSpotter's agent on the board`;
  const ipTip = split ? 'Inputs = Split (Receiver): the antenna names the IP — IN1 on A, IN2 on B, both = a receiver on each'
    : both ? 'where this band\'s two receivers are taken' : 'the board\'s IP this band\'s receiver is taken on';
  const noB = twoIps() ? '' : ' disabled title="the board\'s own receiver has one IP"';   // a 125-MHz board's
  tr.innerHTML =
    `<td class="rxl">${b.on && rotOn() ? (rotOf(b).length ? `<span title="${esc(`received in turn: ${rotOf(b).map((s) => s.name).join(', ')} (Band rotation, below)`)}">in turn</span>` : 'always')
      : b.on ? (skrsOn() ? `slot ${rx}${both ? `+${rx + 1}` : ''}`
      : ip === 'ab' && rpOn() ? `A·RX${rx} + B·RX${(b.rxB || 0) + 8}`
      : `${rpOn() ? `${ip.toUpperCase()}·` : ''}RX${ip === 'b' ? rx + 8 : rx}${both ? `+${(ip === 'b' ? rx + 8 : rx) + 1}` : ''}`) : '<span class="mut">off</span>'}` +
      `${b.on && phaseMissing(b.name) ? ` <span class="warn" title="on both antennas, but ${esc(antIn(1))} does not come: another program holds IP B — this band decodes ${esc(antIn(0))} alone. Choose IP “A · 2 receivers” (both antennas on IP A) or free IP B">${SkTheme.icon('warn')} Φ off</span>` : ''}</td>` +
    `<td><input type="checkbox" data-k="on"${b.on ? ' checked' : ''}${dis} title="received"></td>` +
    (b.seg ? `<td class="segname" title="${time ? 'long wave: the time signals' : 'a segment of the rate'}">${esc(b.name)}${time ? '<small class="mut">time signals</small>' : ''}</td>`
      : `<td><input data-k="name" value="${esc(b.name)}" size="6"${dis} title="a band of your own"></td>`) +
    `<td><input data-k="khz" value="${esc(b.khz)}" inputmode="decimal" size="9"${b.seg ? ` placeholder="${esc(fmtKhz(b.def / 1000, null, ' '))}" title="empty = the segment's centre; a number moves it"` : ''}${dis}></td>` +
    `<td class="mut span">${span}</td>` +
    `<td class="rp-only"><select data-k="input"${dis} title="the antenna this band listens to">` +
      `<option value="1">${esc(antIn(0))}</option><option value="2">${esc(antIn(1))}</option>` +
      (timeOnly(b) ? `<option value="12" title="${esc(timeTip)}">both — the better</option>` : `<option value="12" title="${esc(bothTip)}">both — combined Φ</option>`) + '</select></td>' +
    `<td class="rp-only p1-only"><select data-k="ip"${!may || split ? ' disabled' : ''} title="${esc(ipTip)}">${both
      ? '<option value="a" title="both antennas on IP A: two of its receivers at this centre, one stream — aligned by itself; up to 4 such bands per IP, IP B stays free (e.g. for CW Skimmer Server)">A · 2 receivers</option>' +
        `<option value="b"${noB} title="both antennas on IP B: two of its receivers at this centre; up to 4 such bands per IP">B · 2 receivers</option>` +
        `<option value="ab"${noB} title="${esc(`${antIn(0)} on IP A and ${antIn(1)} on IP B at this centre — one receiver on each IP (so up to 8 such bands), one rate on both; IP B must be free`)}">A + B · 1 on each</option>`
      : `<option value="a">A</option><option value="b"${noB}>B</option>`}</select></td>` +
    `<td class="skrs-only"><select data-k="rate"${dis} title="the band's own rate; default = Receiver → Rate"><option value="">default (${bandRate() / 1000} k)</option>` +
      [48000, 96000, 192000, 384000].filter((r) => r !== bandRate()).map((r) => `<option value="${r}">${r / 1000} k</option>`).join('') +
      `</select></td>` +
    `<td class="adv wkc"><select data-k="worker" data-v="${esc(b.worker || '')}"${dis}${time ? ' hidden' : ''}></select>${time ? '<span class="mut" title="the time signals are decoded where the radio is">this PC</span>' : ''}</td>` +
    `<td>${b.seg ? '' : `<button type="button" data-a="del" title="remove this band of your own"${may ? '' : ' disabled'}>${SkTheme.icon('trash')}</button>`}</td>`;
  tr.dataset.modes = JSON.stringify(modesPick(b));
  tr.querySelector('select[data-k=ip]').value = ip;
  tr.querySelector('select[data-k=input]').value = String(input);
  tr.querySelector('select[data-k=rate]').value = b.rate && b.rate !== bandRate() ? String(b.rate) : '';
  if (!may) applyLock(tr, false);
  return tr;
}
// The antenna picked in a row: both antennas is one way at a time (ip=ab, or
// in=12 on the row's IP), so IN1 or IN2 takes a band off A + B; with Inputs =
// Split the antenna names the IP.
function antPicked(tr) {
  const ipS = tr.querySelector('[data-k=ip]'), v = tr.querySelector('[data-k=input]').value;
  const want = rpSplit() ? (v === '12' ? 'ab' : v === '2' ? 'b' : 'a') : v !== '12' && ipS.value === 'ab' ? 'a' : ipS.value;
  if (want === ipS.value) return;
  if (![...ipS.options].some((o) => o.value === want)) ipS.add(new Option(want, want));
  ipS.value = want;
}
// how two antennas are combined (the list under the table): asked only while a band is on both
function phaseModeShow(list) {
  const none = !(rpOn() && list.some((b) => b.on && !timeOnly(b) && (b.ip === 'ab' || b.input === 12)));
  for (const id of ['#phase-mode-l', '#phase-digi-l', '#phase-mw-l', '#phase-mj-l', '#phase-mo-l']) {
    const l = $(id);
    if (l) l.hidden = none;
  }
}
// a phased band whose antenna B does not come (status: phase.b_missing)
function phaseMissing(name) {
  const b = status && (status.bands || []).find((x) => (x.band || x.name) === name);
  return !!(b && b.phase && b.phase.b_missing);
}
// WSPR (Settings → Decoders → WSPR): the WSPR-2 dials (WSJT-X's) that the bands as
// edited take — dial + 1500 ± 150 Hz inside 45 % of the rate around a
// centre, the first receiver once (wspr.c's rule) — and, from status, how it runs
const WSPR_DIALS = [['2200m', 136000], ['630m', 474200], ['160m', 1836600], ['80m', 3568600], ['60m', 5287200],
  ['60m', 5364700], ['40m', 7038600], ['30m', 10138700], ['20m', 14095600], ['17m', 18104600], ['15m', 21094600],
  ['12m', 24924600], ['10m', 28124600], ['6m', 50293000], ['4m', 70091000], ['2m', 144489000]];
function wsprDials(centres, rate) {
  const edge = 0.45 * rate, got = [];
  for (const c of centres) {
    for (const [band, dial] of WSPR_DIALS) {
      const mid = dial + 1500;
      if (mid - 150 >= c - edge && mid + 150 <= c + edge && !got.some((g) => g[1] === dial)) got.push([band, dial]);
    }
  }
  return got;
}
// each digital tile's first line, for everyone (Dan, 2026-12-05: without "advanced settings" the tiles were bare
// notes): where the mode decodes with the bands as edited, the way to the matrix, and under it how it runs
const DIG_LINK = ' · <a href="#" class="set-link" data-goto="mx">which bands, and when…</a>';
const digRun = (run) => (run ? `<span class="dig-run">${run.replace(/^ · /, '')}</span>` : '');
function wsprShow() {
  const el = $('#wspr-note');
  if (!el || !document.querySelector('#band-rows tr')) return;
  const centres = readBands().filter((b) => b.on && b.wspr).map((b) => (b.khz ? Math.round(parseKhz(b.khz) * 1000) : b.def))
    .filter((hz) => Number.isFinite(hz) && hz > 0);
  const got = wsprDials(centres, bandRate());
  const w = status && status.wspr;
  let run = '';
  if (w && w.on) {
    const last = w.last_cycle ? new Date(w.last_cycle * 1000).toISOString().slice(11, 16) + ' UTC' : '';
    run = ` · running: ${w.dials.length ? w.dials.map((d) => esc(d.band)).join(', ') : 'no frequency'}` +
      (w.decoder ? '' : ' — <b class="bad">no decoder (ionospotter-wsprd) found</b>') +
      ` · ${sinceStart(status)}: ${fmt(w.cycles)} band cycles decoded, ${fmt(w.decodes)} spots${last ? `, the last at ${last} (${fmt(w.last_decodes)})` : ''}` +
      (w.upload ? ` · WSPRnet: ${fmt(w.uploaded)} sent since the start${w.queued ? `, ${fmt(w.queued)} waiting` : ''}` : '') +
      (w.error ? ` · <span class="bad">${esc(w.error)}</span>` : '');
  }
  el.innerHTML = (got.length
    ? `Decoded on ${got.map(([b, d]) => `<b>${esc(b)}</b> ${fmtKhz(d / 1000)}`).join(', ')}`
    : 'Not decoded now: no WSPR frequency inside the bands ticked for WSPR at their rate (20 m, 15 m and 10 m need 192 kHz from the band\'s low edge, or a centre of their own)') +
    DIG_LINK + digRun(run);
  // the bands, with what the matrix gives each
  const named = readBands().filter((b) => b.on)
    .map((b) => ({ ...b, hz: b.khz ? Math.round(parseKhz(b.khz) * 1000) : b.def }))
    .filter((b) => Number.isFinite(b.hz) && b.hz > 0);
  ft8Show(named);
  js8Show(named);
  ohfShow(named);
  ncdxfShow(named);
}

// NCDXF beacons (Settings → Decoders): the beacon frequencies the bands as edited hold
// (ncdxf.c's rule: 45 % of the rate around a centre, less 500 Hz; the first receiver once)
const NCDXF_KHZ = [['20m', 14100], ['17m', 18110], ['15m', 21150], ['12m', 24930], ['10m', 28200]];
function ncdxfShow(bands) {
  const el = $('#ncdxf-note'), n = status && status.ncdxf;
  if (!el) return;
  const got = NCDXF_KHZ.filter(([, k]) => bands.some((b) => Math.abs(k * 1000 - b.hz) <= 0.45 * (b.rate || bandRate()) - 500));
  const run = n && n.on ? ` · heard in the last hour: ${n.bands.map((b) => `${esc(b.band)} ${b.measured ? `${b.heard} of ${b.measured}` : '–'}`).join(', ')}` : '';
  el.innerHTML = (got.length
    ? `Measured on ${got.map(([b, k]) => `<b>${b}</b> ${fmtKhz(k)}`).join(', ')}`
    : 'Not measured now: no band received holds a beacon frequency at its rate') + digRun(run);
}
// OHF (Settings → Decoders → OHF): its dials the bands as edited take, and how it runs
function ohfShow(bands) {
  const el = $('#ohf-note');
  if (!el) return;
  const got = [];
  for (const b of bands) {
    if (!b.ohf) continue;
    const edge = 0.45 * bandOwnRate(b);
    for (const d of ohfDialsEdited()) {
      if (d + 200 >= b.hz - edge && d + 2800 <= b.hz + edge && !got.some((x) => x[1] === d)) got.push([b.name, d]);
    }
  }
  const o = status && status.ohf;
  let run = '';
  if (o && o.on) {
    const size = (n) => (n >= 1048576 ? `${(n / 1048576).toFixed(1)} MB` : n >= 1024 ? `${(n / 1024).toFixed(0)} kB` : `${n} B`);
    // several dials a band since the band plans' list (60 m holds up to 7): a band once, ×N
    const per = [];
    for (const d of o.dials) { const x = per.find((p) => p[0] === d.band); if (x) x[1]++; else per.push([d.band, 1]); }
    run = ` · running: ${o.dials.length ? per.map(([bd, n]) => `${esc(bd)}${n > 1 ? ` ×${n}` : ''}`).join(', ') : 'no frequency'}` +
      (o.decoder ? '' : ' — <b class="bad">no decoder (ionospotter-ohfd) found</b>') +
      ` · ${sinceStart(status)}: ${fmt(o.bursts)} bursts, ${fmt(o.headers)} headers read, ${fmt(o.payloads)} payloads, ` +
      `${fmt(o.files)} files, ${fmt(o.spots)} spots` +
      (o.save ? ` · kept on the disk: ${size(o.saved_bytes || 0)}` : ' · nothing kept on the disk');
  }
  el.innerHTML = (got.length
    ? `Decoded on ${got.map(([b, d]) => `<b>${esc(b)}</b> ${fmtKhz(d / 1000)}`).join(', ')}`
    : 'Not decoded now: no OHF frequency inside the bands ticked for OHF at their rate') + DIG_LINK + digRun(run);
  // a frequency no band takes: why — its band (by name, or a centre within 1 MHz: any two
  // bands lie further apart) not received, received without OHF, or ticked for OHF but
  // too narrow at its rate (160 m at 48 kHz from its low edge stops at 1 844.3 kHz)
  const short = (hz) => {
    const name = (OHF_DIALS.find((x) => x[1] === hz) || [])[0] || '';
    const mine = bands.filter((b) => b.name.replace(/-\d+$/, '') === name || Math.abs(b.hz - hz) <= 1e6)
      .sort((a, b) => Math.abs(a.hz - hz) - Math.abs(b.hz - hz));
    const b = mine.find((x) => x.ohf);
    if (!b) {
      return mine.length ? `${mine[0].name} is received, but OHF is not ticked on it (Bands & modes)`
        : `no band ticked for OHF receives it: ${name || 'its band'} is not received (Bands & modes)`;
    }
    const rate = bandOwnRate(b), edge = 0.45 * rate;
    return `${b.name} is ticked for OHF, but at ${rate / 1000} kHz it receives ${fmtKhz((b.hz - edge) / 1000)}–` +
      `${fmtKhz((b.hz + edge) / 1000)} kHz, and this frequency needs ${fmtKhz((hz + 200) / 1000)}–` +
      `${fmtKhz((hz + 2800) / 1000)} kHz: a wider rate or a centre of its own (Bands & modes)`;
  };
  // the table: is the frequency received by a band ticked for OHF (as edited), is it decoded now
  const live = new Set(((o && o.on && o.dials) || []).map((d) => d.dial_hz));
  for (const tr of document.querySelectorAll('#ohf-dials tbody tr')) {
    const hz = Number(tr.dataset.hz), td = tr.querySelector('.now'), ticked = tr.querySelector('.ohf-on').checked;
    const here = got.find(([, d]) => d === hz), now = ticked && live.has(hz);
    td.className = `now ${ticked && here ? 'here' : 'no'}`;
    td.innerHTML = !ticked ? '' : now ? SkTheme.icon('filled') : here ? SkTheme.icon('ring') : '–';
    td.title = !ticked ? '' : now ? 'decoded now' : here ? `${here[0]} takes it: decoded once saved` : short(hz);
  }
}
on('#settings', 'input', (e) => { if (e.target.name === 'ohf.dials') { wsprShow(); drawMatrix(); } });

// What OHF kept on the disk (the manager's: /api/ohf/saved, /api/ohf/file) —
// a day a page; a text as it was sent, a file a download (never opened here)
async function ohfSaved(day) {
  const dlg = $('#ohf-saved');
  if (!dlg) return;
  if (!dlg.open) dlg.showModal();
  const list = $('#os-list'), sel = $('#os-day'), sum = $('#os-sum');
  const size = (n) => (n >= 10485760 ? `${(n / 1048576).toFixed(1)} MB` : n >= 10000 ? `${(n / 1024).toFixed(1)} kB` : `${n} B`);   // as the spots (ohf.c fmt_size)
  try {
    const days = await (await fetch('api/ohf/saved', { cache: 'no-store' })).json();
    const ds = (days.days || []).slice().sort((a, b) => (a.day < b.day ? 1 : -1));
    sel.innerHTML = ds.map((d) => `<option value="${esc(d.day)}">${esc(d.day.replace(/(\d{4})(\d\d)(\d\d)/, '$1-$2-$3'))} · ${size(d.bytes)}${d.files ? ` · ${d.files} file${d.files === 1 ? '' : 's'}` : ''}</option>`).join('');
    if (!ds.length) { list.innerHTML = '<p class="mut">nothing kept yet</p>'; sum.textContent = ''; return; }
    day = day || ds[0].day;
    sel.value = day;
    const j = await (await fetch(`api/ohf/saved?day=${encodeURIComponent(day)}`, { cache: 'no-store' })).json();
    const items = j.items || [];
    sum.textContent = `${items.length} line${items.length === 1 ? '' : 's'}`;
    list.innerHTML = items.map((it) => {
      const t = new Date(it.t).toISOString().slice(11, 19);
      const what = it.kind === 'file'
        ? `FILE ${esc(it.name || (it.path || '').split('/').pop().replace(/^\d{6}-[A-Z0-9_]+-/, '').replace(/\.incomplete$/, ' (part)'))} ${size(it.size || 0)}${it.complete ? '' : ' (part)'}${it.complete && !it.sha_ok ? ' · SHA-256 wrong' : ''}` +
          (it.path ? ` <a href="api/ohf/file?path=${encodeURIComponent(it.path)}" download>download</a>` : '')
        : `${esc(it.ft || it.kind)}${it.st && it.st !== '-' ? ` ${esc(it.st)}` : ''} ${size(it.bytes || 0)}${it.dst && it.dst !== '-' ? ` → ${esc(it.dst)}` : ''}` +
          (it.text ? `<span class="oh-text">${esc(it.text)}</span>` : '');
      return `<div class="oh-line os-line"><span>${t}</span><span>${esc(it.band || '')}</span><span>${Math.round(it.snr || 0)}</span>` +
        `<span class="oh-call">${esc(it.src || it.call || '–')}</span><span class="oh-what">${what}</span></div>`;
    }).join('') || '<p class="mut">nothing that day</p>';
  } catch (e) {
    list.innerHTML = `<p class="bad">${esc(e.message || String(e))}</p>`;
  }
}
on('#settings', 'click', (e) => { if (e.target.closest('#ohf-saved-open')) ohfSaved(); });
if ($('#os-day')) $('#os-day').addEventListener('change', (e) => ohfSaved(e.target.value));
if ($('#os-close')) $('#os-close').addEventListener('click', () => $('#ohf-saved').close());

// JS8 (Settings → Decoders → JS8): JS8Call's dials that the bands as edited take — the
// same rule as FT8's (js8.c) — and, from status, how it runs
// JTTY: WSJT-X 3.3's dials (models/FrequencyList.cpp; src/headless/jtty.c)
const JTTY_DIALS = [['160m', 1839000], ['80m', 3572000], ['40m', 7078000], ['30m', 10140000], ['20m', 14090000],
  ['17m', 18104000], ['15m', 21090000], ['12m', 24920000], ['10m', 28090000], ['6m', 50160000]];
// OHF: the calling frequencies of open-hf-2800's band plan profiles, every region's —
// [band, dial Hz, narrow (the 500 Hz slots only), the band plans that name it, each one's
// own words, OHFD (the Deep-SNR beacons called there)]; src/headless/ohf_dials.c holds the
// same (gate ohf-product), both made by tools/ohf-dials.py
const OHF_DIALS = [
  ['160m', 1845000, false, 'all', 'IARU Region 1 (Europe / Africa): 160m Wide, wide — R1 2.7k (above 1.840–1.843 FT8)\nIARU Region 2 (Americas, Non-US): 160m, wide — R2 160m calling (above 1.840–1.843 FT8)\nIARU Region 3 (Asia-Pacific): 160m, wide — R3 160m calling (above 1.840–1.843 FT8)\nUnited Kingdom (Ofcom / RSGB): 160m Wide, wide — RSGB 2.7k (above 1.840–1.843 FT8)\nUnrestricted (Operator Responsibility): 160m, wide — Above 1.840–1.843 FT8\nUnited States (FCC Part 97): 160m, wide — US 160m digital calling (above 1.840–1.843 FT8)', false],
  ['160m', 1850000, true, 'all', 'IARU Region 1 (Europe / Africa): 160m N, narrow — 500 Hz + OHFD (clear of 1.845 wide & 1.840 FT8)\nIARU Region 2 (Americas, Non-US): 160m N, narrow — 500 Hz + OHFD (clear of 1.845 wide & 1.840 FT8)\nIARU Region 3 (Asia-Pacific): 160m N, narrow — 500 Hz + OHFD (clear of 1.845 wide & 1.840 FT8)\nUnited Kingdom (Ofcom / RSGB): 160m N, narrow — 500 Hz + OHFD (clear of 1.845 wide & 1.840 FT8)\nUnrestricted (Operator Responsibility): 160m N, narrow — 500 Hz + OHFD (clear of 1.845 wide & 1.840 FT8)\nUnited States (FCC Part 97): 160m N, narrow — 500 Hz + OHFD (clear of 1.845 wide & 1.840 FT8)', true],
  ['80m', 3581000, false, 'R2 US any', 'IARU Region 2 (Americas, Non-US): 80m, wide — R2 80m calling\nUnrestricted (Operator Responsibility): 80m (3.581), wide — R2 / Narrow global\nUnited States (FCC Part 97): 80m, wide — US 80m NVIS calling (above JS8, below ACDS)', false],
  ['80m', 3585000, true, 'all', 'IARU Region 1 (Europe / Africa): 80m N, narrow — 500 Hz + OHFD (clear of 3.581 wide & 3.590 R1 ACDS)\nIARU Region 2 (Americas, Non-US): 80m N, narrow — 500 Hz + OHFD (clear of 3.581 wide & 3.590 R1 ACDS)\nIARU Region 3 (Asia-Pacific): 80m N, narrow — 500 Hz + OHFD (clear of 3.581 wide & 3.590 R1 ACDS)\nUnited Kingdom (Ofcom / RSGB): 80m N, narrow — 500 Hz + OHFD (clear of 3.581 wide & 3.590 R1 ACDS)\nUnrestricted (Operator Responsibility): 80m N, narrow — 500 Hz + OHFD (clear of 3.581 wide & 3.590 R1 ACDS)\nUnited States (FCC Part 97): 80m N, narrow — 500 Hz + OHFD (clear of 3.581 wide & 3.590 R1 ACDS)', true],
  ['80m', 3635000, false, 'R1 R3 UK any', 'IARU Region 1 (Europe / Africa): 80m Wide, wide — R1 2.7k (above 3.600–3.620 ACDS & 3.630 DV)\nIARU Region 3 (Asia-Pacific): 80m Wide, wide — R3/R1 2.7k\nUnited Kingdom (Ofcom / RSGB): 80m Wide, wide — RSGB 2.7k (above 3.600–3.620 ACDS & 3.630 DV)\nUnrestricted (Operator Responsibility): 80m (3.635), wide — R1/R3 wide', false],
  ['60m', 5330500, false, 'US', 'United States (FCC Part 97): 60m Ch1, wide — US 2.8k', false],
  ['60m', 5346500, false, 'US', 'United States (FCC Part 97): 60m Ch2, wide — US 2.8k (quiet shared Narrow/OHFD)', true],
  ['60m', 5354000, true, 'R1 R2 R3 UK any', 'IARU Region 1 (Europe / Africa): 60m N, narrow — 500 Hz + OHFD (below 5.357 wide/FT8)\nIARU Region 2 (Americas, Non-US): 60m N, narrow — 500 Hz + OHFD (below 5.357 wide/FT8)\nIARU Region 3 (Asia-Pacific): 60m N, narrow — 500 Hz + OHFD (below 5.357 wide/FT8)\nUnited Kingdom (Ofcom / RSGB): 60m N, narrow — 500 Hz + OHFD (below 5.357 wide/FT8)\nUnrestricted (Operator Responsibility): 60m N, narrow — 500 Hz + OHFD (below 5.357 wide/FT8)', true],
  ['60m', 5357000, false, 'R1 R2 R3 US any', 'IARU Region 1 (Europe / Africa): 60m Wide, wide — WRC-15 USB\nIARU Region 2 (Americas, Non-US): 60m, wide — WRC-15 USB\nIARU Region 3 (Asia-Pacific): 60m, wide — WRC-15 USB\nUnrestricted (Operator Responsibility): 60m, wide — WRC-15 / US Ch3\nUnited States (FCC Part 97): 60m Ch3, wide — US 2.8k', false],
  ['60m', 5367000, false, 'UK', 'United Kingdom (Ofcom / RSGB): 60m Wide, wide — UK 5362–5374.5 (above WRC-15)', false],
  ['60m', 5371500, false, 'US', 'United States (FCC Part 97): 60m Ch4, wide — US 2.8k (quiet shared Narrow/OHFD)', true],
  ['60m', 5403500, false, 'UK US', 'United Kingdom (Ofcom / RSGB): 60m US/UK, wide — UK/US Ch5\nUnited States (FCC Part 97): 60m Ch5, wide — US 2.8k', false],
  ['40m', 7044000, true, 'all', 'IARU Region 1 (Europe / Africa): 40m N, narrow — 500 Hz + OHFD (clear of 7.058/7.088 wide & 7.0475 FT4)\nIARU Region 2 (Americas, Non-US): 40m N, narrow — 500 Hz + OHFD (clear of 7.058/7.088 wide & 7.0475 FT4)\nIARU Region 3 (Asia-Pacific): 40m N, narrow — 500 Hz + OHFD (clear of 7.058/7.088 wide & 7.0475 FT4)\nUnited Kingdom (Ofcom / RSGB): 40m N, narrow — 500 Hz + OHFD (clear of 7.058/7.088 wide & 7.0475 FT4)\nUnrestricted (Operator Responsibility): 40m N, narrow — 500 Hz + OHFD (clear of 7.058/7.088 wide & 7.0475 FT4)\nUnited States (FCC Part 97): 40m N, narrow — 500 Hz + OHFD (clear of 7.058/7.088 wide & 7.0475 FT4)', true],
  ['40m', 7058000, false, 'R1 R3 UK any', 'IARU Region 1 (Europe / Africa): 40m Wide, wide — R1 2.7k digi\nIARU Region 3 (Asia-Pacific): 40m Wide, wide — R3 2.7k\nUnited Kingdom (Ofcom / RSGB): 40m Wide, wide — RSGB 2.7k digi\nUnrestricted (Operator Responsibility): 40m (7.058), wide — R1/R3 wide', false],
  ['40m', 7088000, false, 'R2 US any', 'IARU Region 2 (Americas, Non-US): 40m, wide — R2 40m calling\nUnrestricted (Operator Responsibility): 40m (7.088), wide — R2 wide\nUnited States (FCC Part 97): 40m, wide — Primary US regional / NVIS calling', false],
  ['30m', 10145000, true, 'all', 'IARU Region 1 (Europe / Africa): 30m N, narrow — 500 Hz + OHFD (clear of FT8/FT4/JS8/WSPR/PSK31)\nIARU Region 2 (Americas, Non-US): 30m N, narrow — 500 Hz + OHFD (clear of FT8/FT4/JS8/WSPR/PSK31)\nIARU Region 3 (Asia-Pacific): 30m N, narrow — 500 Hz + OHFD (clear of FT8/FT4/JS8/WSPR/PSK31)\nUnited Kingdom (Ofcom / RSGB): 30m N, narrow — 500 Hz + OHFD (clear of FT8/FT4/JS8/WSPR/PSK31)\nUnrestricted (Operator Responsibility): 30m N, narrow — 500 Hz + OHFD (clear of FT8/FT4/JS8/WSPR/PSK31)\nUnited States (FCC Part 97): 30m N, narrow — 500 Hz + OHFD (clear of FT8/FT4/JS8/WSPR/PSK31)', true],
  ['20m', 14085000, true, 'all', 'IARU Region 1 (Europe / Africa): 20m N, narrow — 500 Hz + OHFD (below 14.089 ACDS, clear of 14.145 wide)\nIARU Region 2 (Americas, Non-US): 20m N, narrow — 500 Hz + OHFD (below 14.089 ACDS, clear of 14.145 wide)\nIARU Region 3 (Asia-Pacific): 20m N, narrow — 500 Hz + OHFD (below 14.089 ACDS, clear of 14.145 wide)\nUnited Kingdom (Ofcom / RSGB): 20m N, narrow — 500 Hz + OHFD (below 14.089 ACDS, clear of 14.145 wide)\nUnrestricted (Operator Responsibility): 20m N, narrow — 500 Hz + OHFD (below 14.089 ACDS, clear of 14.145 wide)\nUnited States (FCC Part 97): 20m N, narrow — 500 Hz + OHFD (below 14.089 ACDS, clear of 14.145 wide)', true],
  ['20m', 14145000, false, 'all', 'IARU Region 1 (Europe / Africa): 20m Wide, wide — Global 20m wide calling\nIARU Region 2 (Americas, Non-US): 20m, wide — Global 20m wide calling\nIARU Region 3 (Asia-Pacific): 20m Wide, wide — Global 20m wide calling\nUnited Kingdom (Ofcom / RSGB): 20m Wide, wide — Global 20m wide calling\nUnrestricted (Operator Responsibility): 20m, wide — Global 20m wide calling\nUnited States (FCC Part 97): 20m, wide — Global 20m wide calling (QSY off-channel for long sessions)', false],
  ['17m', 18095000, false, 'R2 US any', 'IARU Region 2 (Americas, Non-US): 17m, wide — R2 17m calling (below 18.100 FT8 & 18.105–18.109 ACDS)\nUnrestricted (Operator Responsibility): 17m, wide — Below 18.100 FT8 & 18.105 ACDS\nUnited States (FCC Part 97): 17m, wide — US 17m calling (below 18.100 FT8 & 18.105–18.110 § 97.221 ACDS)', false],
  ['17m', 18106200, true, 'all', 'IARU Region 1 (Europe / Africa): 17m N, narrow — 500 Hz + OHFD (global DX, clear of WSPR & 18.109 IBP)\nIARU Region 2 (Americas, Non-US): 17m N, narrow — 500 Hz + OHFD (global DX, clear of WSPR & 18.109 IBP)\nIARU Region 3 (Asia-Pacific): 17m N, narrow — 500 Hz + OHFD (global DX, clear of WSPR & 18.109 IBP)\nUnited Kingdom (Ofcom / RSGB): 17m N, narrow — 500 Hz + OHFD (global DX, clear of WSPR & 18.109 IBP)\nUnrestricted (Operator Responsibility): 17m N, narrow — 500 Hz + OHFD (global DX, clear of WSPR & 18.109 IBP)\nUnited States (FCC Part 97): 17m N, narrow — 500 Hz + OHFD (global DX, clear of WSPR & 18.109 IBP)', true],
  ['17m', 18122000, false, 'R1 R3 UK', 'IARU Region 1 (Europe / Africa): 17m Wide, wide — R1 2.7k (above 18.111–18.120 ACDS)\nIARU Region 3 (Asia-Pacific): 17m Wide, wide — R3/R1 2.7k\nUnited Kingdom (Ofcom / RSGB): 17m Wide, wide — RSGB 2.7k (above 18.111–18.120 ACDS)', false],
  ['15m', 21085000, true, 'all', 'IARU Region 1 (Europe / Africa): 15m N, narrow — 500 Hz + OHFD (below 21.090 ACDS, clear of 21.165 wide)\nIARU Region 2 (Americas, Non-US): 15m N, narrow — 500 Hz + OHFD (below 21.090 ACDS, clear of 21.165 wide)\nIARU Region 3 (Asia-Pacific): 15m N, narrow — 500 Hz + OHFD (below 21.090 ACDS, clear of 21.165 wide)\nUnited Kingdom (Ofcom / RSGB): 15m N, narrow — 500 Hz + OHFD (below 21.090 ACDS, clear of 21.165 wide)\nUnrestricted (Operator Responsibility): 15m N, narrow — 500 Hz + OHFD (below 21.090 ACDS, clear of 21.165 wide)\nUnited States (FCC Part 97): 15m N, narrow — 500 Hz + OHFD (below 21.090 ACDS, clear of 21.165 wide)', true],
  ['15m', 21165000, false, 'all', 'IARU Region 1 (Europe / Africa): 15m Wide, wide — Global 15m wide calling\nIARU Region 2 (Americas, Non-US): 15m, wide — Global 15m wide calling\nIARU Region 3 (Asia-Pacific): 15m Wide, wide — Global 15m wide calling\nUnited Kingdom (Ofcom / RSGB): 15m Wide, wide — Global 15m wide calling\nUnrestricted (Operator Responsibility): 15m, wide — Global 15m wide calling\nUnited States (FCC Part 97): 15m, wide — Global 15m wide calling', false],
  ['12m', 24908000, false, 'US any', 'Unrestricted (Operator Responsibility): 12m, wide — Below 24.915 FT8 & 24.925 ACDS\nUnited States (FCC Part 97): 12m, wide — US 12m calling (below 24.915 FT8 & 24.925–24.930 § 97.221 ACDS)', false],
  ['12m', 24926000, true, 'all', 'IARU Region 1 (Europe / Africa): 12m N, narrow — 500 Hz + OHFD (above WSPR/JS8, below 24.929 IBP)\nIARU Region 2 (Americas, Non-US): 12m N, narrow — 500 Hz + OHFD (above WSPR/JS8, below 24.929 IBP)\nIARU Region 3 (Asia-Pacific): 12m N, narrow — 500 Hz + OHFD (above WSPR/JS8, below 24.929 IBP)\nUnited Kingdom (Ofcom / RSGB): 12m N, narrow — 500 Hz + OHFD (above WSPR/JS8, below 24.929 IBP)\nUnrestricted (Operator Responsibility): 12m N, narrow — 500 Hz + OHFD (above WSPR/JS8, below 24.929 IBP)\nUnited States (FCC Part 97): 12m N, narrow — 500 Hz + OHFD (above WSPR/JS8, below 24.929 IBP)', true],
  ['12m', 24942000, false, 'R1 R2 R3 UK', 'IARU Region 1 (Europe / Africa): 12m Wide, wide — R1 2.7k (above 24.931–24.940 ACDS)\nIARU Region 2 (Americas, Non-US): 12m, wide — R2 12m wide calling (all-modes above 24.931–24.940 ACDS, matches R1/RSGB/R3)\nIARU Region 3 (Asia-Pacific): 12m Wide, wide — R3/R1 2.7k\nUnited Kingdom (Ofcom / RSGB): 12m Wide, wide — RSGB 2.7k (above 24.931–24.940 ACDS)', false],
  ['10m', 28105000, true, 'all', 'IARU Region 1 (Europe / Africa): 10m N, narrow — 500 Hz + OHFD (clear of 28.110 wide & 28.120 PSK31/ACDS)\nIARU Region 2 (Americas, Non-US): 10m N, narrow — 500 Hz + OHFD (clear of 28.110 wide & 28.120 PSK31/ACDS)\nIARU Region 3 (Asia-Pacific): 10m N, narrow — 500 Hz + OHFD (clear of 28.110 wide & 28.120 PSK31/ACDS)\nUnited Kingdom (Ofcom / RSGB): 10m N, narrow — 500 Hz + OHFD (clear of 28.110 wide & 28.120 PSK31/ACDS)\nUnrestricted (Operator Responsibility): 10m N, narrow — 500 Hz + OHFD (clear of 28.110 wide & 28.120 PSK31/ACDS)\nUnited States (FCC Part 97): 10m N, narrow — 500 Hz + OHFD (clear of 28.110 wide & 28.120 PSK31/ACDS)', true],
  ['10m', 28110000, false, 'R2 US any', 'IARU Region 2 (Americas, Non-US): 10m, wide — R2 10m calling\nUnrestricted (Operator Responsibility): 10m, wide\nUnited States (FCC Part 97): 10m, wide — Tech/Gen/Extra 10m calling', false],
  ['10m', 28322000, false, 'R1 R3 UK', 'IARU Region 1 (Europe / Africa): 10m Wide, wide — R1 2.7k (above 28.300–28.320 ACDS)\nIARU Region 3 (Asia-Pacific): 10m Wide, wide — R3/R1 2.7k\nUnited Kingdom (Ofcom / RSGB): 10m Wide, wide — RSGB 2.7k (above 28.300–28.320 ACDS)', false],
  ['6m', 50330000, false, 'all', 'IARU Region 1 (Europe / Africa): 6m, wide — 6m digital calling (clear of FT8/FT4)\nIARU Region 2 (Americas, Non-US): 6m, wide — 6m digital calling (clear of FT8/FT4)\nIARU Region 3 (Asia-Pacific): 6m, wide — 6m digital calling (clear of FT8/FT4)\nUnited Kingdom (Ofcom / RSGB): 6m, wide — 6m MGM digital (clear of FT8/FT4)\nUnrestricted (Operator Responsibility): 6m, wide — 6m digital calling\nUnited States (FCC Part 97): 6m, wide — US 6m digital calling (clear of FT8/FT4)', false],
  ['6m', 50335000, true, 'all', 'IARU Region 1 (Europe / Africa): 6m N, narrow — 500 Hz + OHFD (clear of 50.330 wide & FT8/FT4)\nIARU Region 2 (Americas, Non-US): 6m N, narrow — 500 Hz + OHFD (clear of 50.330 wide & FT8/FT4)\nIARU Region 3 (Asia-Pacific): 6m N, narrow — 500 Hz + OHFD (clear of 50.330 wide & FT8/FT4)\nUnited Kingdom (Ofcom / RSGB): 6m N, narrow — 500 Hz + OHFD (clear of 50.330 wide & FT8/FT4)\nUnrestricted (Operator Responsibility): 6m N, narrow — 500 Hz + OHFD (clear of 50.330 wide & FT8/FT4)\nUnited States (FCC Part 97): 6m N, narrow — 500 Hz + OHFD (clear of 50.330 wide & FT8/FT4)', true],
];
const JS8_DIALS = [['160m', 1842000], ['80m', 3578000], ['40m', 7078000], ['30m', 10130000],
  ['20m', 14078000], ['17m', 18104000], ['15m', 21078000], ['12m', 24922000], ['10m', 28078000],
  ['6m', 50318000]];
function js8Show(bands) {
  const el = $('#js8-note');
  if (!el) return;
  const centres = bands.map((b) => (b.js8 ? b.hz : null));
  const num = (n, dv) => { const v = Number(($(`[name="js8.${n}"]`) || {}).value); return Number.isFinite(v) && v > 0 ? v : dv; };
  const lo = num('lo_hz', 200), hi = num('hi_hz', 3500), edge = 0.45 * bandRate(), got = [];
  for (const c of centres) {
    if (c == null) continue;
    for (const [band, dial] of JS8_DIALS) {
      if (dial + lo < c - edge || dial + hi > c + edge || got.some((g) => g[1] === dial)) continue;
      got.push([band, dial]);
    }
  }
  const j = status && status.js8;
  let run = '';
  if (j && j.on) {
    const last = j.last_cycle ? new Date(j.last_cycle).toISOString().slice(11, 19) + ' UTC' : '';
    run = ` · running: ${j.dials.length ? j.dials.map((x) => esc(x.band)).join(', ') : 'no frequency'}` +
      ` (${(j.submodes || []).map((x) => esc(x.name)).join(', ')})` +
      (j.decoder ? '' : ' — <b class="bad">no decoder (ionospotter-js8d) found</b>') +
      ` · ${sinceStart(status)}: ${fmt(j.cycles)} periods decoded, ${fmt(j.decodes)} frames (${fmt(j.deep)} deep), ${fmt(j.spots)} spots` +
      ` · ${fmt(j.known)} calls confirmed on JS8 (kept 90 days)` + (last ? ` · the last period at ${last}` : '') +
      (j.skipped ? ` · <span class="warn">${fmt(j.skipped)} periods skipped (the decoders were behind)</span>` : '') +
      (j.error ? ` · <span class="bad">${esc(j.error)}</span>` : '');
  }
  el.innerHTML = (got.length
    ? `Decoded on ${got.map(([b, d]) => `<b>${esc(b)}</b> ${fmtKhz(d / 1000)}`).join(', ')}`
    : 'Not decoded now: no JS8 frequency inside the bands ticked for JS8 at this rate') + DIG_LINK + digRun(run);
}

// FT8 / FT4 (Settings → Decoders → FT8 / FT4): WSJT-X's FT8/FT4 dials that the bands as
// edited take — dial + lo … hi Hz inside 45 % of the rate around a centre,
// the first receiver once (ft8.c's rule) — and, from status, how it runs
const FT8_DIALS = [['160m', 'FT8', 1840000], ['80m', 'FT8', 3573000], ['80m', 'FT4', 3575000],
  ['60m', 'FT8', 5357000], ['40m', 'FT8', 7074000], ['40m', 'FT4', 7047500], ['30m', 'FT8', 10136000],
  ['30m', 'FT4', 10140000], ['20m', 'FT8', 14074000], ['20m', 'FT4', 14080000], ['17m', 'FT8', 18100000],
  ['17m', 'FT4', 18104000], ['15m', 'FT8', 21074000], ['15m', 'FT4', 21140000], ['12m', 'FT8', 24915000],
  ['12m', 'FT4', 24919000], ['10m', 'FT8', 28074000], ['10m', 'FT4', 28180000], ['6m', 'FT8', 50313000],
  ['6m', 'FT4', 50318000], ['6m', 'FT8', 50323000]];
function ft8Dials(centres, rate, lo, hi, modes) {
  const edge = 0.45 * rate, got = [];
  for (const c of centres) {
    if (c == null) continue;                      // a band [ft8] bands leaves out
    for (const [band, mode, dial] of FT8_DIALS) {
      if (!modes[mode] || dial + lo < c - edge || dial + hi > c + edge || got.some((g) => g[2] === dial)) continue;
      got.push([band, mode, dial]);
    }
  }
  return got;
}
function ft8Show(bands) {
  const el = $('#ft8-note');
  if (!el) return;
  const num = (n, d) => { const v = Number(($(`[name="ft8.${n}"]`) || {}).value); return Number.isFinite(v) && v > 0 ? v : d; };
  const got = [];
  for (const b of bands) {                        // each band its own FT8 / FT4 (the matrix)
    for (const g of ft8Dials([b.hz], bandOwnRate(b), num('lo_hz', 200), num('hi_hz', 3500), { FT8: b.ft8, FT4: b.ft4 })) {
      if (!got.some((x) => x[2] === g[2])) got.push(g);
    }
  }
  const f = status && status.ft8;
  let run = '';
  if (f && f.on) {
    const last = f.last_cycle ? new Date(f.last_cycle).toISOString().slice(11, 19) + ' UTC' : '';
    // two dials of one band and mode (6 m FT8) are told apart by their kHz
    const twin = (d) => f.dials.filter((x) => x.band === d.band && x.mode === d.mode).length > 1;
    run = ` · running: ${f.dials.length ? f.dials.map((d) => `${esc(d.band)} ${esc(d.mode)}${twin(d) ? ` ${fmtKhz(d.dial_hz / 1000)}` : ''}`).join(', ') : 'no frequency'}` +
      (f.decoder ? '' : ' — <b class="bad">no decoder (ionospotter-ft8d) found</b>') +
      ` · ${sinceStart(status)}: ${fmt(f.cycles)} cycles decoded, ${fmt(f.decodes)} decodes, ${fmt(f.spots)} spots` +
      (last ? `, the last cycle at ${last}` : '') +
      (f.skipped ? ` · <span class="warn">${fmt(f.skipped)} cycles skipped (the decoders were behind)</span>` : '') +
      (f.error ? ` · <span class="bad">${esc(f.error)}</span>` : '');
    const p = status.pskreporter;
    if (p && p.on) {
      const at = p.last ? new Date(p.last * 1000).toISOString().slice(11, 16) + ' UTC' : '';
      run += ` · PSK Reporter as ${esc(p.call)} ${esc(p.locator)}: ${fmt(p.sent)} sent in ${fmt(p.datagrams)} datagrams since the start` +
        `${at ? `, the last at ${at}` : ''}${p.queued ? `, ${fmt(p.queued)} waiting` : ''}` +
        (p.error ? ` · <span class="bad">${esc(p.error)}</span>` : '');
    }
  }
  el.innerHTML = (got.length
    ? `Decoded on ${got.map(([b, m, d]) => `<b>${esc(b)} ${m}</b> ${fmtKhz(d / 1000)}`).join(', ')}`
    : 'Not decoded now: no FT8/FT4 frequency inside the bands ticked for FT8 / FT4 at their rate') + DIG_LINK + digRun(run);
}

// the FT8 tile's own fields change which dials count
on('#settings', 'input', (e) => { if (e.target.name && /^(ft8|js8)\./.test(e.target.name)) wsprShow(); });
on('#settings', 'change', (e) => {
  if (e.target.name && /^(ft8|js8)\./.test(e.target.name)) wsprShow();
  if (e.target.name === 'decode.engine' || e.target.name === 'decode.rtty_engine') drawMatrix();
});
// what stands under the digital modes' ticks follows its fields
const MX_DIG_FIELDS = /^(ft8\.depth|js8\.submodes|js8\.serve|wspr\.deep|wspr\.subtract|phase\.digital|phase\.merged_wspr|phase\.merged_jtty|phase\.merged_ohf)$/;   // (their costs: costShow)
on('#settings', 'input', (e) => { if (MX_DIG_FIELDS.test(e.target.name || '')) drawMatrix(); });
on('#settings', 'change', (e) => { if (MX_DIG_FIELDS.test(e.target.name || '')) drawMatrix(); });

const rowName = (tr) => tr.dataset.seg || tr.querySelector('[data-k=name]').value.trim();
// the rows stand top-down (the highest band first): read back in frequency order
function readBands() {
  return [...document.querySelectorAll('#band-rows tr')].reverse().map((tr) => ({
    seg: !!tr.dataset.seg,
    def: Number(tr.dataset.def) || 0,
    name: rowName(tr),
    khz: tr.querySelector('[data-k=khz]').value.trim(),
    ...modesOf(tr),
    on: tr.querySelector('[data-k=on]').checked,
    worker: wkOf(tr.querySelector('[data-k=worker]')),
    ip: tr.querySelector('[data-k=ip]').value,
    input: tr.querySelector('[data-k=ip]').value === 'ab' ? 1 : Number(tr.querySelector('[data-k=input]').value),
    rate: Number(tr.querySelector('[data-k=rate]').value) || 0,
    phase: tr.dataset.phase || '',
  }));
}
function drawBandsSkrs(list, note) {
  const may = cfg.data && cfg.data.may_change;
  let slot = 0;
  document.body.classList.add('skrs');
  $('#band-rows').replaceChildren(...list.map((b) => {     /* in frequency order (the slots), shown top-down */
    const two = b.ip === 'ab' || b.input === 12;
    const row = bandRow(b, may, b.on ? slot + 1 : 0, bandOwnRate(b));
    if (b.on) slot += two ? 2 : 1;
    return row;
  }).reverse());
  if (rotOn()) slot = rotMost(list, useSlots);
  const mbps = rotMost(list, (b) => wireMbps(useSlots(b), bandOwnRate(b)));
  $('#band-count').textContent = `${slot} of ${slotsMax()} slots${rotOn() ? ' in the fullest set' : ''} (IonoSpotter's own bitstream) · ≈ ${Math.round(mbps)} Mb/s of a 1 Gb/s link` +
    `${note ? ` · ${note}` : ''}`;
  $('#band-count').classList.toggle('bad', slot > slotsMax() || !!note);
  wk.sig = '';
  wkRefresh();
  phaseModeShow(list);
  rpDiagram();
  drawMatrix();
  drawRot(list);
  shareDraw();
  $('#band-add').disabled = !may || list.filter((b) => b.on || setUp(b)).length >= MAX_LISTED;
  wsprShow();
}
function drawBands(list, note) {
  if (skrsOn()) { drawBandsSkrs(list, note); return; }
  document.body.classList.remove('skrs');
  const may = cfg.data && cfg.data.may_change, rate = bandRate();
  const n = { a: 0, b: 0 };
  if (!rpOn()) for (const b of list) b.ip = 'a';
  $('#band-rows').replaceChildren(...list.map((b) => {     /* in frequency order (the receivers), shown top-down */
    if (b.ip === 'ab') {                       /* phased: a receiver on each IP */
      if (b.on) b.rxB = ++n.b;
      return bandRow(b, may, b.on ? ++n.a : 0, ipRate('a'));
    }
    const ip = b.ip === 'b' ? 'b' : 'a';
    const row = bandRow(b, may, b.on ? ++n[ip] : 0, ipRate(ip));
    if (b.on && b.input === 12 && !rpSplit()) n[ip]++;   /* in=12: its IN2 receiver too */
    return row;
  }).reverse());
  if (rotOn()) for (const ip of ['a', 'b']) n[ip] = rotMost(list, useIp(ip));
  wk.sig = '';
  wkRefresh();
  const ma = wireMbps(n.a, rate), mb = wireMbps(n.b, ipRate('b'));
  const ipText = (k, cnt, r, m) => `${rpOn() ? `IP ${k} ` : ''}${cnt} of ${maxOn(k.toLowerCase())} receivers · ${r / 1000} kHz` +
    `${cnt ? ` · ≈ ${Math.round(m)} Mb/s` : ''}`;
  $('#band-count').textContent = ipText('A', n.a, rate, ma) +
    (n.b ? ` | ${ipText('B', n.b, ipRate('b'), mb)} | together ≈ ${Math.round(ma + mb)} Mb/s of a 1 Gb/s link` : '') +
    `${rotOn() ? ' · in the fullest set' : ''}${note ? ` · ${note}` : ''}`;
  $('#band-count').classList.toggle('bad', n.a > maxOn('a') || n.b > maxOn('b') || !!note);
  phaseModeShow(list);
  rpDiagram();
  drawMatrix();
  drawRot(list);
  shareDraw();
  $('#band-add').disabled = !may || list.filter((b) => b.on || setUp(b)).length >= MAX_LISTED;
  wsprShow();
}
// ---- [share]: this PC as a Red Pitaya (Settings → Receiver; p1share.c, docs/SHARE.md) ----
// The bands as the table edits them, each with the inputs it is received on;
// the hidden share.bands is the one truth: blank = every band on every
// input it has (a band added later comes by itself), "none", or
// "20m, 40m:1, 10m:12". The ticks are read from it at every redraw, and it
// is written again only when a tick changes or it names what the table no
// longer has (a band gone, an input gone): Save never trips over a band
// renamed or removed, and a fresh fill leaves the form unchanged.
function shareInputs(tr) {                        // as config.c: phased = both, Split = the IP's, else in=
  const v = tr.querySelector('[data-k=input]').value, ip = tr.querySelector('[data-k=ip]').value;
  if (v === '12' || ip === 'ab') return [1, 2];
  if (rpSplit()) return [ip === 'b' ? 2 : 1];
  return [v === '2' ? 2 : 1];
}
// every band of the table, top-down (10 m first); one that is off is kept
// in the words as they name it (config.c takes it and shares nothing of it)
// and comes back ticked as it was once it is on again
function shareBands() {
  return [...document.querySelectorAll('#band-rows tr')].map((tr) => {
    const ip = tr.querySelector('[data-k=ip]').value;
    const rate = skrsOn() ? (Number(tr.querySelector('[data-k=rate]').value) || bandRate()) : ipRate(ip === 'b' ? 'b' : 'a');
    const kv = tr.querySelector('[data-k=khz]').value.trim();
    const hz = kv ? Math.round(parseKhz(kv) * 1000) : Number(tr.dataset.def) || 0;
    return { name: rowName(tr), hz, rate, ins: shareInputs(tr), on: tr.querySelector('[data-k=on]').checked };
  });
}
const shareSplit = (w) => { const i = w.lastIndexOf(':'); return i > 0 ? [w.slice(0, i), w.slice(i + 1)] : [w, '']; };
const shareList = (v) => String(v || '').trim().split(/[\s,]+/).filter(Boolean);
// what a share.bands value shares of the bands on: "name:k" pairs; stale =
// it names a band the table has not, or an input a band on has not (config.c
// would refuse it — the words are made again from the ticks)
function shareWants(v, bands) {
  v = String(v || '').trim();
  const pairs = new Set();
  let stale = false;
  if (!v) {
    for (const b of bands) if (b.on) for (const k of b.ins) pairs.add(`${b.name}:${k}`);
    return { pairs, stale };
  }
  if (/^none$/i.test(v)) return { pairs, stale };
  for (const w of shareList(v)) {
    const [name, ins] = shareSplit(w);
    const b = bands.find((x) => x.name === name);
    if (!b) { stale = true; continue; }
    if (!b.on) continue;
    if (!/^(|1|2|12|21)$/.test(ins)) { stale = true; continue; }
    const want = ins === '' ? b.ins : ins === '1' ? [1] : ins === '2' ? [2] : [1, 2];
    for (const k of want) {
      if (b.ins.includes(k)) pairs.add(`${name}:${k}`); else stale = true;
    }
  }
  return { pairs, stale };
}
function shareCompose() {                        // the ticks → the field's words
  const rows = [...document.querySelectorAll('#share-rows tr')];
  const offs = new Set(shareBands().filter((b) => !b.on).map((b) => b.name));
  const kept = shareList($('[name="share.bands"]').value).filter((w) => offs.has(shareSplit(w)[0]));
  let all = rows.length > 0 && !kept.length, any = kept.length > 0;
  const words = [];
  for (const tr of rows.slice().reverse()) {     // frequency order, as [bands]
    const boxes = [...tr.querySelectorAll('.sh-in')];
    const on = boxes.filter((c) => c.checked).map((c) => Number(c.dataset.in));
    if (on.length !== boxes.length) all = false;
    if (!on.length) continue;
    any = true;
    words.push(on.length === boxes.length ? tr.dataset.name : `${tr.dataset.name}:${on.join('')}`);
  }
  return all ? '' : any ? [...words, ...kept].join(', ') : 'none';
}
function shareSet(v) {
  const hid = $('[name="share.bands"]');
  if (!hid || hid.value === v) return;
  hid.value = v;
  hid.dispatchEvent(new Event('input', { bubbles: true }));
}
function shareMark() {
  const rows = [...document.querySelectorAll('#share-rows tr')];
  for (const tr of rows) tr.classList.toggle('off', !tr.querySelector('.sh-in:checked'));
  for (const k of [1, 2]) {
    const all = $(`#sh-all${k}`);
    if (!all) continue;
    const boxes = [...document.querySelectorAll(`#share-rows .sh-in[data-in="${k}"]`)];
    const n = boxes.filter((c) => c.checked).length;
    all.disabled = !boxes.length || all.dataset.locked === '1';
    all.checked = boxes.length > 0 && n === boxes.length;
    all.indeterminate = n > 0 && n < boxes.length;
  }
  const both = rows.some((tr) => tr.querySelectorAll('.sh-in:checked').length === 2);
  const dl = $('#share-dflt-l');
  if (dl) dl.hidden = !both;
}
function shareDraw() {
  const t = $('#share-rows'), hid = $('[name="share.bands"]');
  if (!t || !hid) return;
  const bands = shareBands(), may = !!(cfg.data && cfg.data.may_change);
  const want = shareWants(hid.value, bands);
  for (const k of [0, 1]) {
    const sp = document.querySelector(`#share-tab .ant${k + 1}`);
    if (sp) sp.textContent = antIn(k);
    const all = $(`#sh-all${k + 1}`);
    if (all) all.dataset.locked = may ? '' : '1';
  }
  t.replaceChildren(...bands.filter((b) => b.on).map((b) => {
    const tr = document.createElement('tr');
    tr.dataset.name = b.name;
    const cell = (k) => (b.ins.includes(k)
      ? `<td><input type="checkbox" class="sh-in" data-in="${k}"${want.pairs.has(`${b.name}:${k}`) ? ' checked' : ''}${may ? '' : ' disabled'}` +
        ` title="${esc(`${b.name} from ${antIn(k - 1)} to the programs`)}"></td>`
      : `<td class="mut sh-none" title="${esc(`${b.name} is not received on ${antIn(k - 1)}`)}">–</td>`);
    const at = b.hz > 0 ? `${fmtKhz(b.hz / 1000, 1, ' ')} kHz at ${b.rate / 1000} kHz` : '–';
    tr.innerHTML = `<td class="l">${esc(b.name)}</td><td class="l" title="a receiver of the program there gets ${esc(b.name)}'s IQ as the board sent it">${esc(at)}</td>` +
      `${cell(1)}${cell(2)}<td class="mut">${fmt(wireMbps(1, b.rate), 1)}</td>`;
    return tr;
  }));
  const none = $('#share-none');
  if (none) none.hidden = bands.some((b) => b.on);
  if (want.stale && bands.length) shareSet(shareCompose());   // a band or an input it named is gone
  shareMark();
}
on('#share-tab', 'change', (e) => {
  const m = /^sh-all([12])$/.exec(e.target.id || '');
  if (m) for (const c of document.querySelectorAll(`#share-rows .sh-in[data-in="${m[1]}"]`)) c.checked = e.target.checked;
  shareSet(shareCompose());
  shareMark();
});
// the bands' table edited (a band on, off, moved, renamed, its antenna): the palette follows
on('#band-rows', 'input', () => shareDraw());
on('#band-rows', 'change', () => shareDraw());
// the saved summary: the band × input pairs that go on and off
function shareDiff(a, b) {
  const bands = shareBands(), s0 = shareWants(a, bands).pairs, s1 = shareWants(b, bands).pairs;
  const name = (p) => p.replace(/:(\d)$/, (m, k) => ` IN${k}`);
  const on = [...s1].filter((p) => !s0.has(p)), off = [...s0].filter((p) => !s1.has(p));
  return [on.length ? `on ${on.map(name).join(', ')}` : '', off.length ? `off ${off.map(name).join(', ')}` : '']
    .filter(Boolean).join('; ') || shareWords(b);
}
function shareWords(v) {
  v = String(v || '').trim();
  return !v ? 'every band on every input' : /^none$/i.test(v) ? 'none' : v;
}
// the clients streaming now (status.json share — the manager's has their addresses)
const SHARE_HOW = { pass: 'the band\'s IQ, byte for byte', ddc: 'the DDC: the band\'s IQ moved to it',
  noband: 'zeros — on no shared band', noinput: 'zeros — that input of the band is not shared',
  cpu: 'zeros — no CPU for a new DDC receiver now (the decoders first; tried again every 2 s)',
  thermal: 'zeros — no new DDC receiver while the CPU\'s guard holds a decoder off (tried again every 2 s)' };
function shareClients(d) {
  const box = $('#share-clients');
  if (!box) return;
  const sh = d && d.share;
  if (!sh) { box.replaceChildren(); return; }
  const ago = (s) => (s === null || s === undefined ? '–' : s < 90 ? `${Math.round(s)} s ago` : s < 5400 ? `${Math.round(s / 60)} min ago` : `${fmt(s / 3600, 1)} h ago`);
  const hot = (sh.bands || []).filter((b) => b.used && b.why).map((b) => `${b.band}: ${b.why === 'rotation' ? 'rests in the band rotation' : b.why}`);
  let h = '';
  if (sh.disabled) h += `<p class="warn">Not serving: ${esc(sh.disabled)}</p>`;
  else if (sh.offline) h += `<p class="warn">The receiver is offline (${esc(sh.offline)}): the programs get zeros at their own pace until it is back.</p>`;
  if (hot.length) h += `<p class="warn">No IQ now for ${esc(hot.join(', '))} — the programs get zeros there.</p>`;
  if (sh.ddc_no) h += `<p class="warn">No new receiver off a band's centre or rate now: ${sh.ddc_no === 'thermal' ? 'the CPU\'s thermal guard holds a decoder off' : 'the decoders are short of CPU'} — the ones running go on.</p>`;
  const cl = sh.clients || [];
  if (!cl.length) {
    h += `<p class="mut">No program takes the IQ now${sh.port ? ` (UDP ${sh.port}, up to ${sh.clients_max} at once)` : ''}.` +
      `${sh.refused ? ` ${fmt(sh.refused)} start${sh.refused === 1 ? '' : 's'} not taken: ${esc(sh.refused_why || '')}.` : ''}</p>`;
    box.dataset.n = '0';
    box.innerHTML = h;
    return;
  }
  h += `<table class="grid share-cl"><thead><tr><th class="l">program</th><th>since</th><th>receivers</th><th>Mb/s</th><th title="receiver-samples that went as zeros, the last second">zeros</th><th class="l">sign of life</th><th></th></tr></thead><tbody>`;
  for (const c of cl) {
    const who = c.addr ? esc(c.addr) : 'a program';
    const life = c.resumed ? 'resumed after a restart — nothing heard since'
      : c.alive === 'keepalive' ? `an IonoSpotter: its control words ${ago(c.heard_s)}`
      : c.alive === 'ep2' ? `its control words ${ago(c.heard_s)}`
      : `none it gives (the start ${ago(c.heard_s)}) — Stop if the program is gone`;
    const since = c.since ? new Date(c.since * 1000).toISOString().slice(11, 16) + ' UTC' : '–';
    h += `<tr><td class="l">${who}${c.ionospotter ? ' · IonoSpotter' : ''}${c.stamped ? ' · <span title="its stream carries the board\'s sample index (the agent\'s stamps), as the IonoSpotter asked: it pairs IN1 and IN2 of a phased band">phasing</span>' : ''}${c.local ? ' · this PC' : ''}</td><td>${since}</td>` +
      `<td>${c.nrx} × ${c.rate / 1000} kHz</td><td>${fmt(c.mbps, 1)}</td><td>${fmt(100 * c.zeros, 0)} %</td><td class="l">${esc(life)}</td>` +
      `<td>${c.addr && cfg.data && cfg.data.may_change ? `<button type="button" class="sh-stop" data-key="${esc(c.addr)}" title="stop this program's stream (it may start again)">Stop</button>` : ''}</td></tr>`;
    const bandRate = (n) => ((sh.bands || []).find((b) => b.band === n) || {}).rate;
    h += `<tr class="sub"><td></td><td colspan="6" class="l">${(c.rx || []).map((r, i) =>
      `RX${i + 1} ${fmtKhz(r.hz / 1000, 1, ' ')} → ${r.band ? `${esc(r.band)} IN${r.in}` : '—'} · ` +
      `${r.how === 'ddc' && bandRate(r.band) ? `DDC ${bandRate(r.band) / 1000} → ${c.rate / 1000} kHz` : esc(SHARE_HOW[r.how] || r.how)}` +
      `${r.hole ? ' · <b>no IQ now</b>' : ''}`).join('<br>')}</td></tr>`;
  }
  h += '</tbody></table>';
  if (cl.some((c) => (c.rx || []).some((r) => r.how === 'ddc'))) {
    h += `<p class="mut">The DDC (receivers off a band's centre or rate): ${fmt(100 * (sh.ddc_load || 0), 1)} % of a core.</p>`;
  }
  if (box.matches(':hover') && box.dataset.n === String(cl.length)) return;   // the same rows, the pointer on them
  box.dataset.n = String(cl.length);
  box.innerHTML = h;
}
on('#share-clients', 'click', async (e) => {
  const b = e.target.closest('.sh-stop');
  if (!b) return;
  b.disabled = true;
  try {
    await post('api/share', new URLSearchParams({ stop: b.dataset.key }));
  } catch (err) {
    b.disabled = false;
    b.title = String(err.message || err);
  }
});

// ---- the band × mode matrix (Settings → Bands & modes → Modes and schedules) ----
// A schedule as schedule.c reads it: windows "," between them — HHMM-HHMM,
// A..B (HHMM, HH:MM, sunrise/sunset ±N or ±Nh, sr/ss), night, day,
// grayline. → [[from, to], …] with each end {ref: 'utc'|'sr'|'ss', min}, or
// null when it does not read.
function schedParse(text) {
  const out = [];
  const end = (t, hh) => {
    const m = /^(sunrise|sunset|sr|ss)(?:([+-])(\d+)(h|m)?)?$/.exec(t);
    if (m) {
      const n = m[3] ? Number(m[3]) * (m[4] === 'h' ? 60 : 1) : 0;
      if (n > 720) return null;
      return { ref: m[1][1] === 'r' || m[1] === 'sunrise' ? 'sr' : 'ss', min: m[2] === '-' ? -n : n };
    }
    const u = /^(\d\d):?(\d\d)$/.exec(t) || (hh && /^(\d\d)$/.exec(t));
    if (!u) return null;
    const h = Number(u[1]), mi = u[2] ? Number(u[2]) : 0;
    if (h > 24 || mi > 59 || (h === 24 && mi)) return null;
    return { ref: 'utc', min: (h * 60 + mi) % 1440 };
  };
  for (let w of String(text || '').toLowerCase().split(/[,;]/)) {
    w = w.replace(/\s+/g, '');
    if (!w || w === 'always') continue;
    if (w === 'night') { out.push([{ ref: 'ss', min: 0 }, { ref: 'sr', min: 0 }]); continue; }
    if (w === 'day') { out.push([{ ref: 'sr', min: 0 }, { ref: 'ss', min: 0 }]); continue; }
    if (w === 'grayline' || w === 'greyline') {
      out.push([{ ref: 'sr', min: -60 }, { ref: 'sr', min: 60 }], [{ ref: 'ss', min: -60 }, { ref: 'ss', min: 60 }]);
      continue;
    }
    let a, b;
    if (w.includes('..')) {
      const [x, y] = w.split('..');
      a = end(x, false); b = end(y, false);
    } else {
      const parts = w.split('-');
      if (parts.length !== 2) return null;
      const hh = parts[0].length === 2 && parts[1].length === 2;
      a = end(parts[0], hh); b = end(parts[1], hh);
      if (a && b && (a.ref !== 'utc' || b.ref !== 'utc')) return null;
    }
    if (!a || !b) return null;
    out.push([a, b]);
  }
  return out.length > 6 ? null : out;
}
const schedSun = (w) => w.some(([a, b]) => a.ref !== 'utc' || b.ref !== 'utc');
function schedOn(w, m, rise, set) {
  if (!w || !w.length) return true;
  const at = (e) => (e.ref === 'sr' ? rise + e.min : e.ref === 'ss' ? set + e.min : e.min);
  return w.some(([x, y]) => {
    const a = at(x);
    let b = at(y);
    if (b <= a) b += 1440;
    if (b - a >= 1440) return true;
    return [-1, 0, 1].some((k) => m + k * 1440 >= a && m + k * 1440 < b);
  });
}
const hhmm = (m) => { const v = ((m % 1440) + 1440) % 1440; return `${String(Math.floor(v / 60)).padStart(2, '0')}:${String(v % 60).padStart(2, '0')}`; };
function sunText() {
  const sun = status && status.sun, loc = ($('[name="station.locator"]').value || '').slice(0, 4).toUpperCase();
  if (!loc) return 'no locator (Station → Locator): a sun window cannot be read';
  if (!sun) return `the sun at ${loc} — after a save IonoSpotter works it out`;
  if (sun.rise_min >= 1440) return `the sun at ${loc} today: it does not rise (polar night)`;
  if (sun.set_min >= 1440 && sun.rise_min <= 0) return `the sun at ${loc} today: it does not set`;
  return `the sun at ${loc} today: rises ${hhmm(sun.rise_min)}, sets ${hhmm(sun.set_min)} UTC`;
}
const rowByName = (name) => [...document.querySelectorAll('#band-rows tr')].find((tr) => rowName(tr) === name);
// OHF's dials as Settings → Decoders → OHF has them (blank: the band plans' list, "none": none);
// the same reading as ohf_dials.c: MHz under 1000, kHz under 10^6, else Hz, an n after = narrow,
// a d = the Deep-SNR beacons (OHFD) too (a band plan's dial has them where OHF_DIALS says, any narrow one)
const ohfWord = (w) => {
  const m = /^(\d+(?:\.\d*)?)(n|d|nd|dn)?$/i.exec(w);    // as g_ascii_strtod takes it whole (ohf_dials.c)
  if (!m) return null;
  const v = parseFloat(m[1]), hz = !(v > 0) ? 0 : Math.round(v < 1000 ? v * 1e6 : v < 1e6 ? v * 1e3 : v);
  const suf = (m[2] || '').toLowerCase();
  return hz > 0 ? { hz, narrow: suf.includes('n'), deep: suf.includes('d') } : null;
};
const ohfWords = (t) => (/^none$/i.test(String(t || '').trim()) ? [] : String(t || '').split(/[\s,;]+/).filter(Boolean));
function ohfDialsEdited() {
  const t = (($('[name="ohf.dials"]') || {}).value || '').trim();
  if (!t) return OHF_DIALS.map(([, d]) => d);
  return ohfWords(t).map(ohfWord).filter(Boolean).map((x) => x.hz);
}
// The table of the band plans' frequencies, a tick each (Dan, 2026-12-15: "do settings ohf seznam
// kmitoctu a zaskrtavatko pro enable"), and the dials of one's own beside it — both one key,
// [ohf] dials: blank = every band plan dial ticked and none of one's own (a new band plan's dial
// comes by itself), else the dials ticked and one's own, written out ("none" = nothing).
const ohfMhz = (hz) => (hz / 1e6).toFixed(4).replace(/(\.\d{3})0$/, '$1');
function ohfDialsFill() {
  const t = $('#ohf-dials'), hid = $('[name="ohf.dials"]');
  if (!t || !hid) return;
  const v = hid.value.trim(), words = ohfWords(v), on = new Set(), other = [];
  for (const w of words) {
    const x = ohfWord(w), d = x && !x.deep && OHF_DIALS.find(([, hz, n]) => hz === x.hz && n === x.narrow);
    if (d) on.add(d[1]); else other.push(w);
  }
  let prev = '';
  t.innerHTML = '<thead><tr><th title="every frequency on / off"><input type="checkbox" id="ohf-all" aria-label="every frequency"></th>' +
    '<th class="l">band</th><th class="k">dial, kHz</th>' +
    '<th title="the Deep-SNR beacons (OHFD30/60/120, 2500–2700 Hz above the dial) are called here — decoded with \'Deep-SNR beacons\' on">OHFD</th>' +
    '<th class="l">band plans</th>' +
    '<th title="a dot: decoded now · a ring: a band ticked for OHF takes it (decoded once saved) · – no band ticked for OHF receives it at its rate (its tip says why)">now</th>' +
    '</tr></thead><tbody>' +
    OHF_DIALS.map(([band, hz, narrow, who, tip, deep]) => {
      const first = band !== prev;
      prev = band;
      return `<tr data-hz="${hz}"${first ? ' class="bs"' : ''} title="${esc(tip)}"><td><input type="checkbox" class="ohf-on" aria-label="${esc(`${band} ${fmtKhz(hz / 1000, 1)} kHz ${who}`)}"${!v || on.has(hz) ? ' checked' : ''}></td>` +
        `<td class="l">${first ? esc(band) : ''}</td><td class="k">${esc(fmtKhz(hz / 1000, 1))}${narrow ? '<span class="n">n</span>' : ''}</td>` +
        `<td class="dp">${deep ? 'D' : ''}</td>` +
        `<td class="l w">${esc(who)}</td><td class="now"></td></tr>`;
    }).join('') + '</tbody>';
  $('#ohf-other').value = other.join(' ');
  ohfDialsMark();
}
function ohfDialsMark() {
  const rows = [...document.querySelectorAll('#ohf-dials tbody tr')], all = $('#ohf-all');
  for (const tr of rows) tr.classList.toggle('off', !tr.querySelector('.ohf-on').checked);
  if (!all) return;
  const n = rows.filter((tr) => tr.querySelector('.ohf-on').checked).length;
  all.checked = n === rows.length;
  all.indeterminate = n > 0 && n < rows.length;
}
function ohfDialsCompose() {
  const hid = $('[name="ohf.dials"]');
  const rows = [...document.querySelectorAll('#ohf-dials tbody tr')];
  const ticked = rows.filter((tr) => tr.querySelector('.ohf-on').checked).map((tr) => Number(tr.dataset.hz));
  const other = ohfWords($('#ohf-other').value);
  const v = ticked.length === rows.length && !other.length ? ''
    : [...ticked.map((hz) => `${ohfMhz(hz)}${(OHF_DIALS.find((d) => d[1] === hz) || [])[2] ? 'n' : ''}`), ...other].join(' ') || 'none';
  ohfDialsMark();
  if (hid.value === v) return;
  hid.value = v;
  hid.dispatchEvent(new Event('input', { bubbles: true }));
}
on('#ohf-dials', 'change', (e) => {
  if (e.target.id === 'ohf-all') for (const c of document.querySelectorAll('#ohf-dials .ohf-on')) c.checked = e.target.checked;
  ohfDialsCompose();
});
on('#ohf-other', 'input', ohfDialsCompose);
// the saved summary: the dials that go on and off ("14 115.0, 7 044.0 n"), and how many are left
function ohfDialsSet(v) {
  v = String(v || '').trim();
  if (!v) return new Set(OHF_DIALS.map(([, hz, n]) => `${hz}${n ? 'n' : ''}`));
  return new Set(ohfWords(v).map(ohfWord).filter(Boolean).map((x) => `${x.hz}${x.narrow ? 'n' : ''}${x.deep ? 'd' : ''}`));
}
function ohfDialsDiff(a, b) {
  const s0 = ohfDialsSet(a), s1 = ohfDialsSet(b);
  const name = (k) => `${fmtKhz(parseInt(k, 10) / 1000, 1)}${/n/.test(k) ? ' n' : ''}${/d/.test(k) ? ' d' : ''}`;
  const on = [...s1].filter((k) => !s0.has(k)), off = [...s0].filter((k) => !s1.has(k));
  const list = (x) => (x.length > 4 ? `${x.slice(0, 4).map(name).join(', ')} and ${x.length - 4} more` : x.map(name).join(', '));
  return [on.length ? `on ${list(on)}` : '', off.length ? `off ${list(off)}` : ''].filter(Boolean).join('; ') +
    ` — ${ohfDialsWords(b)}`;
}
function ohfDialsWords(v) {
  v = String(v || '').trim();
  if (!v) return `all ${OHF_DIALS.length} of the band plans`;
  if (/^none$/i.test(v)) return 'none';
  const on = new Set(), other = [];
  for (const w of ohfWords(v)) {
    const x = ohfWord(w), d = x && !x.deep && OHF_DIALS.find(([, hz, n]) => hz === x.hz && n === x.narrow);
    if (d) on.add(d[1]); else other.push(w);
  }
  const off = OHF_DIALS.filter(([, hz]) => !on.has(hz)).map(([, hz]) => fmtKhz(hz / 1000, 1));
  const plan = !on.size ? 'none of the band plans' : off.length <= 3 ? `the band plans' but ${off.join(', ')}`
    : `${on.size} of the band plans' ${OHF_DIALS.length}`;
  return other.length ? `${plan} + ${other.join(' ')}` : plan;
}
// Does band b (its centre, its rate) hold a dial of this mode?
function mxDial(k, b) {
  const hz = bandHz(b), rate = bandOwnRate(b);
  if (!Number.isFinite(hz) || hz <= 0) return true;
  if (k === 'wspr') return wsprDials([hz], rate).length > 0;
  if (k === 'ft8' || k === 'ft4') {
    const num = (n, d) => { const v = Number(($(`[name="ft8.${n}"]`) || {}).value); return Number.isFinite(v) && v > 0 ? v : d; };
    return ft8Dials([hz], rate, num('lo_hz', 200), num('hi_hz', 3500), { FT8: k === 'ft8', FT4: k === 'ft4' }).length > 0;
  }
  if (k === 'jtty' || k === 'ohf') {               // WSJT-X's / OHF's dials, dial + 200…2800 Hz
    const edge = 0.45 * rate;
    const list = k === 'jtty' ? JTTY_DIALS.map(([, d]) => d) : ohfDialsEdited();
    return list.some((d) => d + 200 >= hz - edge && d + 2800 <= hz + edge);
  }
  if (k === 'js8') {
    const num = (n, d) => { const v = Number(($(`[name="js8.${n}"]`) || {}).value); return Number.isFinite(v) && v > 0 ? v : d; };
    const lo = num('lo_hz', 200), hi = num('hi_hz', 3500), edge = 0.45 * rate;
    return JS8_DIALS.some(([, d]) => d + lo >= hz - edge && d + hi <= hz + edge);
  }
  return true;
}
// The time signals' row: one tick for all of them, which its rate holds
function timeCell(b, now, dis) {
  const got = timeHere().filter(([, f]) => timeHeld(b, f)), out = timeHere().filter(([, f]) => !timeHeld(b, f));
  const names = (l) => l.map(([n, f]) => `${n} ${fmtKhz(f / 1000, f % 1000 ? 1 : 0)}`).join(' · ');
  const more = MX_MODES.filter(([k]) => b[k]).map(([, l]) => l);
  return `<td class="mx-c mx-time${b.time ? ' on' : ''}${now ? ' now-off' : ''}" colspan="${MX_MODES.length}"><div><label class="check"><input type="checkbox" data-band="${esc(b.name)}" data-mx="time"` +
    `${b.time ? ' checked' : ''}${dis}> Time signals</label> <span class="mut">${got.length ? `${esc(names(got))} kHz` : 'none inside the band at its rate'}` +
    `${more.length ? ` — and ${esc(more.join(', '))}` : ''}</span>${out.length ? ` <span class="warn">${esc(names(out))} outside: all six need 192 kHz</span>` : ''}</div></td>`;
}
function drawMatrix() {
  const t = $('#matrix');
  if (!t || !cfg.data) return;
  const may = cfg.data.may_change, dis = may ? '' : ' disabled';
  const all = readBands().filter((b) => b.on && b.name), list = all.filter((b) => !isTime(b));
  const offNow = (status && status.sched_off) || {}, rests = rotOn() && status && status.rotation ? status.rotation.off : [];
  const wcol = wkCol();
  const clock = (band, mode, w) => `<button type="button" class="mx-t${w ? ' set' : ''}" data-band="${esc(band)}" data-mode="${mode}"` +
    ` title="${w ? `schedule: ${esc(w)}` : 'a schedule (always now)'}${mode === 'cw' ? ' · the CW engine' : mode === 'rtty' ? ' · the RTTY engine' : ''}" aria-label="schedule"${dis}>${SkTheme.icon('time')}</button>`;
  // each column's own switch (Dan, 2026-12-02): on = the mode on every band,
  // off = on none; half-checked while some bands have it
  const colState = (k) => (list.length && list.every((b) => b[k]) ? 'all' : list.some((b) => b[k]) ? 'some' : 'none');
  const defCw = $('[name="decode.engine"]').value || 'v4', defRtty = $('[name="decode.rtty_engine"]').value || 'classic';
  const both = (b) => rpOn() && (b.ip === 'ab' || b.input === 12);     // a band on both antennas
  const digiWay = ($('[name="phase.digital"]') || {}).value || 'combined';
  let h = `<thead><tr><th>band</th>${MX_MODES.map(([k, l]) => `<th><label class="mx-col" title="${esc(l)} on every band, or on none"><span>${l}</span>` +
    `<input type="checkbox" data-col="${k}"${colState(k) === 'all' ? ' checked' : ''}${dis || (list.length ? '' : ' disabled')}></label></th>`).join('')}</tr></thead><tbody>`;
  for (const b of [...all].reverse()) {                  /* top-down, as the bands above */
    const off = offNow[b.name] || [], sb = (b.sched || {}).band || '';
    h += `<tr><th class="mx-b${off.includes('band') || rests.includes(b.name) ? ' now-off' : ''}${b.worker ? ' wk' : ''}"${b.worker ? ` style="--wk:${wcol.get(b.worker)}"` : ''}` +
      `${off.includes('band') ? ' title="off now: its schedule"' : rests.includes(b.name) ? ' title="off now: it rests in the band rotation"' : ''}>` +
      `${esc(b.name)} ${clock(b.name, 'band', sb)}${sb ? `<small>${esc(sb)}</small>` : ''}` +
      `${b.worker ? `<small class="wk-to" title="decoded by ${esc(b.worker === 'auto' ? 'a helper that joins by itself' : b.worker)}">→ ${esc(b.worker === 'auto' ? 'helper' : b.worker)}</small>` : ''}</th>`;
    if (isTime(b)) { h += `${timeCell(b, off.includes('band'), dis)}</tr>`; continue; }
    for (const [k, l] of MX_MODES) {
      const w = (b.sched || {})[k] || '', dial = mxDial(k, b), now = b[k] && off.includes(k);
      // the engine in sight under a CW or RTTY tick (Dan, 2026-12-05: the choice hid behind ⏱): the band's own
      // (accent) or the default's name — a click opens the cell's panel, where it is chosen
      const own = k === 'cw' ? b.engine : k === 'rtty' ? b.rtty_engine : '';
      const engName = k === 'cw' ? ENGINE_SHORT[own || defCw] || own || defCw
        : k === 'rtty' ? RTTY_ENGINE_SHORT[own || defRtty] || own || defRtty : '';
      // … and under a digital mode's tick how deep its decoder goes (one setting for every band; in the accent
      // where it is off its default), with ×3 / A·B on a band on both antennas whose digital modes are decoded
      // on each antenna too ([phase] digital for FT8, FT4 and JS8; merged_wspr, merged_jtty — 2026-12-09; merged_ohf — 2026-12-11)
      const dig = b[k] ? digDepth(k) : null;
      const way = b[k] && both(b) ? digiWay : '';
      const mgField = k === 'wspr' ? $('[name="phase.merged_wspr"]') : k === 'jtty' ? $('[name="phase.merged_jtty"]')
        : k === 'ohf' ? $('[name="phase.merged_ohf"]') : null;
      const x3 = !!way && (mgField ? !!mgField.checked : k !== 'cw' && k !== 'rtty' && way === 'merged');
      const x3Cost = x3 ? costOf(mgField || $('[name="phase.digital"]')) : '';
      const cost = dig ? [dig.cost, x3Cost].filter(Boolean).join('; ') : '';
      const more = x3 ? [' ×3', ` · here decoded three times — the combination and each antenna alone, the ${k === 'jtty' ? 'transmissions' : k === 'ohf' ? 'bursts' : 'messages'} merged (${mgField ? `${{ wspr: 'WSPR', jtty: 'JTTY', ohf: 'OHF' }[k]} merged too` : 'FT8, FT4 and JS8 on both antennas'}, under the bands\' table)`]
        : way === 'window' && (k === 'ft8' || k === 'ft4') ? [' A·B', ' · here each cycle on the antenna its own window hears better (FT8, FT4 and JS8 on both antennas, under the bands\' table)'] : ['', ''];
      // an engine that costs CPU (DeepCW, DeepRTTY) is marked as a costly setting is (costShow): the default's
      // select carries what each costs
      const engCost = (k === 'cw' || k === 'rtty') && b[k] ? costOfValue($(`[name="decode.${k === 'cw' ? 'engine' : 'rtty_engine'}"]`), own || (k === 'cw' ? defCw : defRtty)) : '';
      const eng = (k === 'cw' || k === 'rtty') && b[k]
        ? `<button type="button" class="mx-t mx-eng${own ? ' own' : ''}${engCost ? ' cost' : ''}" data-band="${esc(b.name)}" data-mode="${k}"` +
          ` title="${esc(`${own ? 'this band\'s own engine' : 'the default engine (Decoders)'} — click to choose this band\'s${engCost ? ` · costs CPU: ${engCost}` : ''}`)}"${dis}>${esc(engName)}</button>`
        : dig ? `<button type="button" class="mx-t mx-eng mx-dig${dig.def ? '' : ' own'}${cost ? ' cost' : ''}" data-band="${esc(b.name)}" data-mode="${k}"` +
          ` title="${esc(`${dig.tip} — one setting for every band${dig.def ? '' : ', not the default'}; click to change it${more[1]}${cost ? ` · costs CPU: ${cost}` : ''}`)}"${dis}>${esc(dig.text + more[0])}</button>`
        : x3 ? `<span class="mx-t mx-eng mx-dig cost" title="${esc(`${more[1].slice(3)} · costs CPU: ${x3Cost}`)}">×3</span>` : '';
      h += `<td class="mx-c${b[k] ? ' on' : ''}${now ? ' now-off' : ''}${dial ? '' : ' nodial'}"` +
        ` title="${esc(`${b.name} ${l}`)}${dial ? '' : ' — no frequency of this mode inside the band at its rate'}${now ? ' — off now: its schedule' : ''}">` +
        `<input type="checkbox" aria-label="${esc(`${b.name} ${l}`)}" data-band="${esc(b.name)}" data-mx="${k}"${b[k] ? ' checked' : ''}${dis}>${k === 'jtty' || k === 'ohf' ? '' : clock(b.name, k, w)}` +   /* JTTY, OHF: the band's schedule only, for now */
        `${eng}${w ? `<small>${esc(w)}</small>` : ''}</td>`;
    }
    h += '</tr>';
  }
  t.innerHTML = `${h}</tbody>`;
  for (const c of t.querySelectorAll('input[data-col]')) c.indeterminate = colState(c.dataset.col) === 'some';
  const n = list.reduce((a, b) => a + MX_MODES.filter(([k]) => b[k]).length, 0);
  $('#mx-sub').textContent = list.length ? `${n} of ${list.length * MX_MODES.length} on` : all.length ? '' : 'no band on';
  if (!all.length) t.innerHTML = '<tbody><tr><td class="mut">tick a band in the table above</td></tr></tbody>';
}
function mxSet(band, fn) {
  const tr = rowByName(band);
  if (!tr) return;
  const m = modesOf(tr);
  fn(m);
  tr.dataset.modes = JSON.stringify(m);
  setDirty(true);
  const b = document.querySelector('#set-tabs button[data-pane="bands"]');
  if (b) b.classList.add('chg');
}
on('#matrix', 'change', (e) => {
  const col = e.target.dataset && e.target.dataset.col;
  if (col) {                                             // the column's switch
    for (const b of readBands().filter((x) => x.on && x.name && !isTime(x))) mxSet(b.name, (m) => { m[col] = e.target.checked; });
    drawMatrix();
    wsprShow();
    inlineWarn();
    return;
  }
  const k = e.target.dataset && e.target.dataset.mx;
  if (!k) return;
  mxSet(e.target.dataset.band, (m) => { m[k] = e.target.checked; });
  drawMatrix();
  wsprShow();
  inlineWarn();
});
on('#matrix', 'click', (e) => {
  const c = e.target.closest('.mx-t');
  if (c) mxOpen(c);
});
// The cell's panel: its schedule (and CW's engine)
let mxCell = null;
function mxOpen(btn) {
  const band = btn.dataset.band, mode = btn.dataset.mode, tr = rowByName(band);
  if (!tr) return;
  mxCell = { band, mode };
  const m = modesOf(tr), pop = $('#mx-pop');
  $('#mx-pop-title').textContent = `${band} · ${mode === 'band' ? 'the whole band' : MX_MODES.find(([k]) => k === mode)[1]}`;
  $('#mx-pop-eng').hidden = mode !== 'cw' && mode !== 'rtty';
  $('#mx-pop-eng-l').textContent = mode === 'rtty' ? 'RTTY engine' : 'CW engine';
  if (mode === 'rtty') {
    $('#mx-pop-engine').innerHTML = `<option value="">${esc(defaultRttyEngineText())}</option>` +
      '<option value="classic">classic</option><option value="deep">DeepRTTY (neural, on the CPU)</option>';
    $('#mx-pop-engine').value = m.rtty_engine || '';
  }
  if (mode === 'cw') {
    $('#mx-pop-engine').innerHTML = `<option value="">${esc(defaultEngineText())}</option><option value="v3">v3.1</option>` +
      '<option value="v4">v4.1 DeepCW</option><option class="adv" value="v2">v2</option>';
    $('#mx-pop-engine').value = m.engine || '';
  }
  const dig = $('#mx-pop-dig');
  dig.innerHTML = digPanel(mode);
  dig.hidden = !dig.innerHTML;
  if (!cfg.data.may_change) for (const x of dig.querySelectorAll('input, select')) x.disabled = true;
  $('#mx-pop-sched').value = (m.sched || {})[mode] || '';
  $('#mx-pop-sun').textContent = sunText();
  $('#mx-pop-err').textContent = '';
  pop.hidden = false;
  const card = $('#mx-card').getBoundingClientRect(), r = btn.getBoundingClientRect();
  pop.style.top = `${r.bottom - card.top + 4}px`;
  pop.style.left = `${Math.max(8, Math.min(r.left - card.left - 20, card.width - pop.offsetWidth - 8))}px`;
  (btn.classList.contains('mx-dig') ? dig.querySelector('input, select') || $('#mx-pop-sched')
    : btn.classList.contains('mx-eng') ? $('#mx-pop-engine') : $('#mx-pop-sched')).focus();
}
// the panel's digital setting → the Decoders field it stands for (as typed
// there: the form goes unsaved, Save lists it, the matrix redraws)
on('#mx-pop-dig', 'change', (e) => {
  const t = e.target;
  const put = (inp, fn) => {
    if (!inp) return;
    fn(inp);
    for (const ev of ['input', 'change']) inp.dispatchEvent(new Event(ev, { bubbles: true }));
  };
  if (t.dataset.dig) {
    put($(`[name="${t.dataset.dig}"]`), (inp) => { if (inp.type === 'checkbox') inp.checked = t.checked; else inp.value = t.value; });
  } else if (t.dataset.sub) {
    const boxes = [...$('#mx-pop-dig').querySelectorAll('input[data-sub]')];
    if (!boxes.some((x) => x.checked)) { t.checked = true; return; }       // one at least: an empty list means all four
    const set = boxes.filter((x) => x.checked).map((x) => x.dataset.sub);
    put($('[name="js8.submodes"]'), (inp) => { inp.value = set.length === boxes.length ? '' : set.join(','); });
  }
});
function mxSchedInput() {
  if (!mxCell) return;
  const v = $('#mx-pop-sched').value.trim(), w = schedParse(v);
  const loc = ($('[name="station.locator"]').value || '').trim();
  $('#mx-pop-err').textContent = w === null ? 'windows like 2000-0600, sunset-60..sunrise+60, night, day, grayline — at most 6'
    : schedSun(w) && !loc ? 'the sun needs the station\'s locator (Station → Locator)' : '';
  if (w === null) return;
  const { band, mode } = mxCell;
  mxSet(band, (m) => { m.sched = { ...(m.sched || {}) }; if (v) m.sched[mode] = v; else delete m.sched[mode]; });
  const sun = status && status.sun;
  if (v && sun) {
    const now = new Date(), mi = now.getUTCHours() * 60 + now.getUTCMinutes();
    $('#mx-pop-sun').textContent = `${sunText()} · now ${schedOn(w, mi, sun.rise_min, sun.set_min) ? 'on' : 'off'}`;
  } else {
    $('#mx-pop-sun').textContent = sunText();
  }
}
on('#mx-pop-sched', 'input', mxSchedInput);
on('#mx-pop', 'click', (e) => {
  const pre = e.target.closest('[data-pre]');
  if (pre) { $('#mx-pop-sched').value = pre.dataset.pre; mxSchedInput(); return; }
  if (e.target.closest('#mx-pop-close')) { $('#mx-pop').hidden = true; mxCell = null; drawMatrix(); }
});
on('#mx-pop-engine', 'change', () => {
  if (!mxCell) return;
  const v = $('#mx-pop-engine').value;
  if (mxCell.mode === 'rtty') { mxSet(mxCell.band, (m) => { m.rtty_engine = v; }); return; }
  mxSet(mxCell.band, (m) => { m.engine = v; });
});
addEventListener('keydown', (e) => {                 // #mx-pop: a manager's page only (Settings)
  if (e.key === 'Escape' && $('#mx-pop') && !$('#mx-pop').hidden) { $('#mx-pop').hidden = true; mxCell = null; drawMatrix(); }
});
// a band of its own renamed: its row in the matrix follows
on('#band-rows', 'input', (e) => { if (e.target.dataset && e.target.dataset.k === 'name') drawMatrix(); });

// IP B has a receiver free (another program not holding it)
function b8Room(list) {
  const known = !!(($('[name="rp.b_host"]').value || '').trim() || (rp.d && rp.d.ips && rp.d.ips[1] && rp.d.ips[1].host));
  if (!known) return false;                          // no second IP known (no decoder agent, no address)
  const busyB = rp.d && rp.d.ips && rp.d.ips[1] && rp.d.ips[1].state === 'busy' && !list.some((b) => b.on && (b.ip === 'b' || b.ip === 'ab'));
  return !busyB && rotMost(list, useIp('b')) < maxOn('b');
}
// ticking a band on or off renumbers the receivers; a ninth stays off
on('#band-rows', 'change', (e) => {
  const k = e.target.dataset && e.target.dataset.k, tr = e.target.closest('tr');
  if (k === 'worker') { e.target.dataset.v = e.target.value; wk.sig = ''; wkRefresh(); drawMatrix(); return; }
  if (k === 'input' && tr) antPicked(tr);
  // a choice the board cannot carry: the row goes back to what it had
  const undo = () => {
    if (k === 'on') { e.target.checked = false; return; }
    if (k !== 'ip' && k !== 'input') return;
    tr.querySelector('[data-k=ip]').value = tr.dataset.ip0;
    tr.querySelector('[data-k=input]').value = tr.dataset.in0;
  };
  // the time signals' band turned on: 192 kHz of its own where a band may have it — all of them in it
  if (k === 'on' && e.target.checked && tr.dataset.seg === LF && ownRates({ seg: true, name: LF }) && bandRate() < 192000) {
    const r = tr.querySelector('[data-k=rate]');
    if (!r.value) r.value = '192000';
  }
  if (skrsOn() && (k === 'on' || k === 'ip' || k === 'input' || k === 'rate')) {
    const list = readBands();
    if (rotMost(list, useSlots) > slotsMax() && !rotWanted() && (k !== 'on' || e.target.checked)) {
      undo();
      drawBands(readBands(), `the bitstream has ${slotsMax()} slots (a band on both antennas takes two): turn one off first, or let bands take turns (Band rotation, below)`);
      return;
    }
    drawBands(list);
    return;
  }
  if (k === 'on' || k === 'ip' || k === 'input') {
    const list = readBands();
    const ip = tr.querySelector('[data-k=ip]').value;
    if (ip === 'ab' && ipRate('a') !== ipRate('b') && (k !== 'on' || e.target.checked)) {
      undo();
      drawBands(readBands(), `both antennas over A + B need one rate on both IPs: ${ipRate('a') / 1000} and ${ipRate('b') / 1000} kHz now`);
      return;
    }
    const full = (ip === 'ab' ? ['a', 'b'] : [ip]).find((x) => rotMost(list, useIp(x)) > maxOn(x));
    // a band ticked on with IP A full: IP B takes it when it has room (Dan,
    // 2026-11-27 — 12 m used to stay off with the board's second IP empty)
    if (k === 'on' && e.target.checked && full === 'a' && ip === 'a' && !rotWanted() && rpOn() && !rpSplit() && b8Room(list)) {
      tr.querySelector('[data-k=ip]').value = 'b';
      drawBands(readBands(), `IP A is full — ${rowName(tr)} goes on IP B (the board's second address)`);
      return;
    }
    if ((k !== 'on' || e.target.checked) && full && !rotWanted()) {
      undo();
      drawBands(readBands(), `IP ${full.toUpperCase()} takes ${maxOn(full)} receivers at ${ipRate(full) / 1000} kHz: turn one off first, or let bands take turns (Band rotation, below)`);
      return;
    }
    drawBands(list);
  }
});
// a centre typed: its span follows
on('#band-rows', 'input', (e) => {
  if (!e.target.dataset || e.target.dataset.k !== 'khz') return;
  const tr = e.target.closest('tr'), rate = bandRate();
  const hz = e.target.value.trim() ? Math.round(parseKhz(e.target.value) * 1000) : Number(tr.dataset.def);
  tr.querySelector('.span').textContent = Number.isFinite(hz) && hz > 0
    ? `${fmtKhz((hz - rate / 2) / 1000, 0, ' ')} – ${fmtKhz((hz + rate / 2) / 1000, 0, ' ')}` : '–';
  wsprShow();
});
on('#band-rows', 'click', (e) => {
  if (!(e.target.dataset && e.target.dataset.a === 'del')) return;
  const list = readBands();
  const rows = [...$('#band-rows').children];
  list.splice(rows.length - 1 - rows.indexOf(e.target.closest('tr')), 1);
  drawBands(list);
  setDirty(true);
});
on('#band-add', 'click', () => {
  const list = readBands();
  const on = rotWanted() || list.filter((b) => b.on && b.ip !== 'b').length < MAX_BANDS;   // a ninth on A starts off
  list.push({ seg: false, def: 0, name: '', khz: '', ...defModes(), on, ip: 'a', input: 1 });
  drawBands(list);
  setDirty(true);
  // no centre yet: it stands on top (the list is top-down) — there to be named
  const nm = $('#band-rows tr:first-child [data-k=name]');
  if (nm) nm.focus();
});
// From CW Skimmer: the rate and the segments CW Skimmer Server has on (its
// SkimSrv.ini, [Skimmer]: Rate=0/1/2 = 48/96/192 kHz, CenterFreqs48/96/192 the
// centres in Hz, SegmentSel48/96/192 a 0/1 each). The skimmer finds the file
// under wine on its PC (/api/skimsrv, the band keys only); else one is chosen.
// The segments CW Skimmer has on go on (8 at most), the rest off; a band that
// was on keeps its modes, one newly on gets CW and RTTY as most bands had it;
// a centre no segment here has becomes a band of its own. Nothing is saved
// until Save.
function skimsrvParse(text) {
  const kv = {};
  let inS = false;
  for (const raw of String(text).split(/\r?\n/)) {
    const l = raw.trim();
    if (l.startsWith('[')) { inS = /^\[skimmer\]$/i.test(l); continue; }
    const i = l.indexOf('=');
    if (inS && i > 0) kv[l.slice(0, i).trim()] = l.slice(i + 1).trim();
  }
  const rate = [48000, 96000, 192000][Number(kv.Rate)];
  if (!rate || kv.Rate === '') return null;
  const k = rate / 1000;
  const cen = (kv[`CenterFreqs${k}`] || '').split(',').map(Number);
  const sel = kv[`SegmentSel${k}`] || '';
  return { rate, on: cen.filter((hz, i) => hz > 0 && sel[i] === '1'), cal: kv.FreqCalibration || '' };
}
// the band of `list` a centre of CW Skimmer's is, made when there is none (before the bands are turned off: who was on)
function skimsrvPick(list) {
  const wasOn = list.filter((b) => b.on), was = new Set(wasOn.map((b) => b.name));
  const rtty = wasOn.length > 0 && wasOn.filter((b) => b.rtty).length * 2 >= wasOn.length;
  return (hz) => {
    let b = list.find((x) => x.seg && x.def === hz);
    if (b) b.khz = '';                                 // the segment, at its own centre
    else b = list.find((x) => bandHz(x) === hz);
    if (!b) {                                          // a centre of CW Skimmer's own
      const band = [...SEG_BANDS].reverse().find((s) => hz >= s[1] && hz < s[1] + 2e6);
      let name = band ? band[0] : `${Math.round(hz / 1000)}k`, n = 2;
      while (list.some((x) => x.name === name)) name = `${band ? band[0] : Math.round(hz / 1000) + 'k'}-${n++}`;
      b = { seg: false, def: 0, name, khz: fmtKhz(hz / 1000, null, ' '), ...defModes(), rtty, on: false, worker: '' };
      list.push(b);
    }
    if (!was.has(b.name)) { was.add(b.name); b.cw = true; b.rtty = rtty; }
    return b;
  };
}
function skimsrvApply(r, from) {
  $('[name="radio.rate"]').value = String(r.rate);
  const list = withSegments(readBands(), r.rate), pick = skimsrvPick(list);
  for (const b of list) b.on = false;
  const want = r.on.slice(0, MAX_BANDS);
  for (const hz of want) pick(hz).on = true;
  list.sort((a, b) => (bandHz(a) || Infinity) - (bandHz(b) || Infinity));
  drawBands(list);
  setDirty(true);
  $('#band-from').textContent = `taken from ${from}: ${r.rate / 1000} kHz, ${want.length} segment${want.length === 1 ? '' : 's'} on` +
    (r.on.length > MAX_BANDS ? ` (it has ${r.on.length}: the first ${MAX_BANDS})` : '') +
    (r.cal ? ` · its FreqCalibration ${r.cal} is not taken (Clock ppm is measured here)` : '') + ' — check, then Save';
}
on('#band-skimsrv', 'click', async () => {
  $('#band-from').textContent = 'looking for SkimSrv.ini …';
  let j = null;
  try { j = await getJSON('api/skimsrv'); } catch (e) { /* choose a file */ }
  const r = j && j.found ? skimsrvParse(j.ini) : null;
  if (r) { skimsrvApply(r, j.path.split('/').slice(-6).join('/')); return; }
  $('#band-from').textContent = j && j.found ? 'SkimSrv.ini found, but without a rate — choose another'
    : 'no SkimSrv.ini on this PC (wine) — choose the file';
  $('#band-skimsrv-file').click();
});
on('#band-skimsrv-file', 'change', async (e) => {
  const f = e.target.files && e.target.files[0];
  e.target.value = '';
  if (!f) return;
  const r = skimsrvParse(await f.text());
  if (r) skimsrvApply(r, f.name);
  else $('#band-from').textContent = `${f.name}: no Rate in its [Skimmer] — not a SkimSrv.ini?`;
});
// ---- [rotation]: sets of bands that take turns (docs/ROTATION.md; Dan, 2027-01-01) ----
// The sets as the form has them: {id, name, ref: utc|sr|ss, val: as typed (HH:MM, or minutes off the
// sun), weekend}. A band carries the ids of its sets with its modes (b.rot, tr.dataset.modes), so it
// keeps them under another name; a band in no set is received all the time. While the rotation is on, the
// board's receivers are counted set by set, as config.c counts them, and a band ticked over them
// is not refused: it may yet go into a set. What the config would refuse stands under the table.
const rot = { sets: [], id: 0, agg: null, skim: new Map() };
const rotWanted = () => !!($('[name="rotation.enabled"]') || {}).checked;
const rotOn = () => rotWanted() && rot.sets.length > 0;
const rotOf = (b) => rot.sets.filter((s) => (b.rot || []).includes(s.id));
const rotIn = (b, s) => { const in_ = rotOf(b); return !in_.length || in_.includes(s); };
// the bands received together: each set's, or all of them
const rotLists = (list) => (rotOn() ? rot.sets.map((s) => list.filter((b) => rotIn(b, s))) : [list]);
const rotMost = (list, use) => Math.max(...rotLists(list).map((l) => l.reduce((n, b) => n + (b.on ? use(b) : 0), 0)));
// what a band takes: slots of IonoSpotter's own bitstream, receivers of an IP
const useSlots = (b) => (b.ip === 'ab' || b.input === 12 ? 2 : 1);
const useIp = (ip) => (b) => ((b.ip === 'b' ? 'b' : 'a') === ip || b.ip === 'ab' ? 1 : 0) + ((b.ip === 'b' ? 'b' : 'a') === ip && b.ip !== 'ab' && b.input === 12 && !rpSplit() ? 1 : 0);
const rotNew = (o) => ({ id: ++rot.id, name: '', ref: 'utc', val: '', weekend: false, ...o });
// a set's start as the config has it ("1700", "sunrise-30") from what is chosen and typed, and back
function rotStart(s) {
  const v = s.val.replace(/\s+/g, '').replace(/[−–]/g, '-');
  return s.ref === 'utc' ? v : `${s.ref === 'sr' ? 'sunrise' : 'sunset'}${!v || /^[+-]?0+$/.test(v) ? '' : /^[+-]/.test(v) ? v : `+${v}`}`;
}
function rotFrom(text) {
  const s = SkRot.start(text) || { ref: 'utc', min: 0 };
  return { ref: s.ref, val: s.ref === 'utc' ? hhmm(s.min) : s.min ? `${s.min > 0 ? '+' : ''}${s.min}` : '' };
}
// the sets as [rotation]'s lines; kept = the bands that go into [bands] (a set may name no other)
const rotLines = (kept) => rot.sets.map((s) => { const at = SkRot.start(rotStart(s));
  return `${s.name.trim()}=${at ? SkRot.startText(at) : rotStart(s)}${s.weekend ? ' weekend' : ''} ${kept.filter((b) => (b.rot || []).includes(s.id)).map((b) => b.name).join(',')}`.trim(); });
// … and one in words, for the list of what Save changes
function rotWords(line) {
  if (!line) return 'no such set';
  const t = line.split(' '), at = SkRot.start(t[0]), we = t[1] === 'weekend', b = t[we ? 2 : 1] || '';
  return `from ${at ? SkRot.startWords(at) : t[0]}${we ? ', weekend' : ''}: ${b ? b.split(',').reverse().join(', ') : 'no band'}`;
}
// a set's start today in UTC where the sun gives it
function rotToday(s) {
  const at = SkRot.start(rotStart(s)), sun = status && status.sun;
  if (!at || at.ref === 'utc') return '';
  return sun && sun.rise_min < 1440 && sun.set_min < 1440 ? `today ${hhmm((at.ref === 'sr' ? sun.rise_min : sun.set_min) + at.min)} UTC` : at.min ? SkRot.startWords(at) : '';
}
// what a set takes of the board → {text, over}
function rotUse(list, s) {
  const mine = list.filter((b) => b.on && rotIn(b, s)), sum = (use) => mine.reduce((n, b) => n + use(b), 0);
  if (skrsOn()) { const n = sum(useSlots); return { text: `${n} of ${slotsMax()} slots`, over: n > slotsMax() }; }
  const a = sum(useIp('a')), b = sum(useIp('b'));
  return b ? { text: `IP A ${a} of ${maxOn('a')}, B ${b} of ${maxOn('b')}`, over: a > maxOn('a') || b > maxOn('b') }
    : { text: `${a} of ${maxOn('a')} receivers`, over: a > maxOn('a') };
}
// what the config would refuse, in words ([] = nothing): under the table, and before Save
function rotWrong(list = readBands()) {
  if (!rotOn()) return [];
  const on = list.filter((b) => b.on && b.name), out = SkRot.wrong(rot.sets.map((s) => ({ name: s.name.trim(), start: rotStart(s), weekend: s.weekend, n: on.filter((b) => rotIn(b, s)).length })),
    ($('[name="station.locator"]').value || '').trim());
  for (const s of rot.sets) { const u = rotUse(on, s); if (u.over) out.push(`${s.name}: ${u.text} — take a band out of it`); }
  if (rpOn() && !skrsOn()) for (const s of rot.sets) { const m = on.filter((b) => rotIn(b, s)); if (m.length && m.every((b) => b.ip === 'b')) out.push(`${s.name}: every band is on IP B — one has to be on IP A`); }
  if (on.length > 16) out.push(`${on.length} bands are on: 16 at most, in all the sets together`);
  return out;
}
function rotCheck(list) {
  const el = $('#rot-err'), w = rotWrong(list);
  if (!el) return w;
  el.innerHTML = w.map((t) => `<div>${esc(t)}</div>`).join('');
  el.classList.toggle('bad', w.length > 0);
  el.hidden = !w.length;
  return w;
}
// the set on now and the next one (status.json), beside the tile's name
function rotNow(d) {
  const el = $('#rot-sub');
  if (!el) return;
  el.textContent = d && d.rotation ? `now: ${rotWhen()}` : '';
}
function drawRot(list = readBands()) {
  const t = $('#rot-tab');
  if (!t || !cfg.data) return;
  const dis = cfg.data.may_change ? '' : ' disabled', on = list.filter((b) => b.on && b.name), S = rot.sets;
  const had = t.contains(document.activeElement) ? document.activeElement.dataset.f : '';   // the field being used keeps the focus
  rotNow(status);
  $('#rot-add').disabled = !!dis || S.length >= SkRot.MAX;
  if (!S.length) {
    t.innerHTML = '<tbody><tr><td class="mut">no set yet</td></tr></tbody>';
    rotCheck(list);
    return;
  }
  const now = (status && status.rotation) || {}, per = (fn) => S.map((s, i) => fn(s, i)).join('');
  const f = (s, k) => ` data-set="${s.id}" data-k="${k}" data-f="${s.id}.${k}"`;
  let h = `<thead><tr><th>set</th>${per((s) => `<th class="rot-s${now.set === s.name && rotOn() ? ' on' : ''}"><div class="rot-n"><input${f(s, 'name')} value="${esc(s.name)}" maxlength="23" spellcheck="false" autocomplete="off" aria-label="the set's name"${dis}>` +
      `<button type="button" data-del="${s.id}" title="remove this set" aria-label="remove the set ${esc(s.name)}"${dis}>${SkTheme.icon('trash')}</button></div></th>`)}</tr>` +
    `<tr><th>starts</th>${per((s) => `<th class="rot-s"><div class="rot-n"><select${f(s, 'ref')} aria-label="${esc(s.name)}: what it starts by"${dis}>` +
      [['utc', 'at, UTC'], ['sr', 'sunrise'], ['ss', 'sunset']].map(([v, l]) => `<option value="${v}"${v === s.ref ? ' selected' : ''}>${l}</option>`).join('') +
      `</select><input${f(s, 'val')} value="${esc(s.val)}" placeholder="${s.ref === 'utc' ? '18:00' : '± min'}" spellcheck="false" autocomplete="off" ` +
      `aria-label="${esc(s.name)}: ${s.ref === 'utc' ? 'its start, HH:MM in UTC' : 'minutes after (or -, before) it'}" title="${s.ref === 'utc' ? 'HH:MM in UTC' : 'minutes: -30 = half an hour before, 30 = after; empty = just then'}"${dis}></div><small data-today="${s.id}">${esc(rotToday(s))}</small></th>`)}</tr>` +
    `<tr><th title="from Saturday 00:00 to Monday 00:00 UTC these sets take turns, the others on the other days">weekend only</th>${per((s) => `<th class="rot-s"><input type="checkbox"${f(s, 'weekend')} aria-label="${esc(s.name)}: on Saturday and Sunday only"${s.weekend ? ' checked' : ''}${dis}></th>`)}</tr></thead><tbody>`;
  for (const b of [...on].reverse()) {
    const none = !rotOf(b).length, off = rotOn() && (now.off || []).includes(b.name);
    h += `<tr><th class="mx-b${off ? ' now-off' : ''}"${off ? ' title="rests now"' : ''}>${esc(b.name)}${none ? '<small title="in no set: received in every one of them">always on</small>' : ''}</th>` +
      `${per((s) => { const y = (b.rot || []).includes(s.id); return `<td class="mx-c${y ? ' on' : ''}"><input type="checkbox" data-band="${esc(b.name)}" data-set="${s.id}" data-f="${s.id}.${esc(b.name)}" aria-label="${esc(`${b.name} in ${s.name}`)}"${y ? ' checked' : ''}${dis}></td>`; })}</tr>`;
  }
  h += `</tbody><tfoot><tr><th>it takes</th>${per((s) => { const u = rotUse(on, s); return `<td${u.over ? ' class="bad"' : ''}>${esc(u.text)}</td>`; })}</tr></tfoot>`;
  t.innerHTML = h;
  rotCheck(list);
  const back = had && [...t.querySelectorAll('[data-f]')].find((x) => x.dataset.f === had);
  if (back) back.focus({ preventScroll: true });
}
function rotChanged() {
  setDirty(true);
  const b = document.querySelector('#set-tabs button[data-pane="bands"]');
  if (b) b.classList.add('chg');
}
// two sets to begin with: the day's bands from sunrise, the night's from sunset (40 to 20 m in both)
function rotSeed() {
  const sun = !!($('[name="station.locator"]').value || '').trim();
  const day = rotNew({ name: 'day', ref: sun ? 'sr' : 'utc', val: sun ? '' : '06:00' }), night = rotNew({ name: 'night', ref: sun ? 'ss' : 'utc', val: sun ? '' : '18:00' });
  rot.sets = [day, night];
  for (const b of readBands()) {
    const hz = bandHz(b), to = isTime(b) ? [] : [...(hz > 6.9e6 ? [day.id] : []), ...(hz < 14.5e6 ? [night.id] : [])];
    mxSet(b.name, (m) => { m.rot = to; });
  }
}
on('[name="rotation.enabled"]', 'change', () => {
  if (!cfg.data) return;
  if (rotWanted() && !rot.sets.length) rotSeed();
  drawBands(readBands());
});
on('#rot-tab', 'input', (e) => {                     // typed: taken as it stands, the table left alone
  const s = rot.sets.find((x) => String(x.id) === e.target.dataset.set), k = e.target.dataset.k;
  if (!s || (k !== 'name' && k !== 'val')) return;
  s[k] = e.target.value;
  const at = $(`#rot-tab [data-today="${s.id}"]`);
  if (at) at.textContent = rotToday(s);
  rotChanged();
  rotCheck();
});
on('#rot-tab', 'change', (e) => {
  const el = e.target, s = rot.sets.find((x) => String(x.id) === el.dataset.set), k = el.dataset.k;
  if (!s) return;
  if (el.dataset.band) mxSet(el.dataset.band, (m) => { m.rot = [...(m.rot || []).filter((x) => x !== s.id), ...(el.checked ? [s.id] : [])]; });
  else if (k === 'weekend') s.weekend = el.checked;
  else if (k === 'ref') { s.ref = el.value; s.val = s.ref === 'utc' ? '18:00' : ''; }
  else return;
  rotChanged();
  drawBands(readBands());
});
on('#rot-tab', 'click', (e) => {
  const d = e.target.closest('[data-del]');
  if (!d) return;
  rot.sets = rot.sets.filter((s) => String(s.id) !== d.dataset.del);
  rotChanged();
  drawBands(readBands());
});
on('#rot-add', 'click', () => {
  const has = (n) => rot.sets.some((s) => s.name === n), last = rot.sets[rot.sets.length - 1];
  let n = rot.sets.length + 1, h = 12;
  while (has(`set${n}`)) n++;
  while (rot.sets.some((s) => s.ref === 'utc' && s.val === `${String(h % 24).padStart(2, '0')}:00`)) h++;
  const s = rotNew({ name: `set${n}`, val: `${String(h % 24).padStart(2, '0')}:00` });
  rot.sets.push(s);                                  // with the bands of the set before it
  if (last) for (const b of readBands()) if ((b.rot || []).includes(last.id)) mxSet(b.name, (m) => { m.rot = [...m.rot, s.id]; });
  $('[name="rotation.enabled"]').checked = true;
  tileSwitches();
  rotChanged();
  drawBands(readBands());
  const nm = $(`#rot-tab [data-f="${s.id}.name"]`);
  if (nm) { nm.focus(); nm.select(); }
});
// From RBN Aggregator (rotation.js reads its files): Aggregator.ini says when, the SkimSrv .ini
// files it names say which bands. They seldom lie in one folder, so the files are gathered over
// as many choices as it takes; what is still missing is named. Nothing but these is let in
// (SkRot.sift; Dan, 2027-01-01): the rest is named with its reason. Nothing is saved until Save.
on('#rot-import', 'click', () => $('#rot-file').click());
on('#rot-file', 'change', async (e) => {
  const files = [...(e.target.files || [])], other = [];
  e.target.value = '';
  for (const f of files) {
    const x = await f.text(), a = SkRot.aggregator(x);
    if (a) rot.agg = a;
    else other.push({ name: f.name, skim: skimsrvParse(x) });
  }
  const s = SkRot.sift(rot.agg, other);
  for (const f of s.take) rot.skim.set(f.name.toLowerCase(), f);
  if (files.length) rotImport(s.no);
});
function rotImport(no) {
  // the files turned away, a line a reason
  const why = new Map(), say = [];
  for (const f of no) why.set(f.why, [...(why.get(f.why) || []), f.name]);
  for (const [w, names] of why) say.push(`<span class="warn">not taken: ${esc(names.join(', '))} — ${esc(w)}</span>`);
  if (rot.agg) {
    const p = SkRot.plan(rot.agg, [...rot.skim.values()]);
    if (!p.missing.length && p.sets.length) { rotTake(p, say); return; }
    say.push(!p.missing.length ? esc(p.notes.join('; '))
      : `Aggregator.ini is read. Choose the files it names too: <b>${p.missing.map((m) => esc(m.split(/[\\/]/).pop())).join(', ')}</b> <span class="mut">(there: ${esc(p.missing[0])})</span>` +
        (p.sets.length ? ` <button type="button" class="small" data-go>Take the ${p.sets.length} chosen</button>` : ''));
  }
  $('#rot-from').innerHTML = say.join('<br>');
}
on('#rot-from', 'click', (e) => { if (e.target.closest('[data-go]')) rotTake(SkRot.plan(rot.agg, [...rot.skim.values()]), []); });
function rotTake(p, say) {
  const rate = Math.max(...p.sets.map((s) => s.rate));
  $('[name="radio.rate"]').value = String(rate);
  const list = withSegments(readBands(), rate), pick = skimsrvPick(list), other = p.sets.filter((s) => s.rate !== rate);
  for (const b of list) { b.on = false; b.rot = []; }
  rot.sets = p.sets.map((s) => rotNew({ name: s.name, weekend: s.weekend, ...rotFrom(s.start) }));
  p.sets.forEach((s, i) => {
    for (const hz of s.on) {
      // a file at another rate: the segment of this rate its own lies in
      const b = (s.rate !== rate && list.find((x) => x.seg && Math.abs(hz - bandHz(x)) < rate / 2)) || pick(hz);
      b.on = true;
      if (!b.rot.includes(rot.sets[i].id)) b.rot.push(rot.sets[i].id);
    }
  });
  list.sort((a, b) => (bandHz(a) || Infinity) - (bandHz(b) || Infinity));
  $('[name="rotation.enabled"]').checked = true;
  tileSwitches();
  drawBands(list);
  rotChanged();
  $('#rot-from').innerHTML = [...say, esc(`taken from Aggregator.ini and ${[...new Set(p.sets.map((s) => s.file))].join(', ')}: ${p.sets.length} set${p.sets.length === 1 ? '' : 's'}, ${rate / 1000} kHz` +
    (other.length ? `; ${other.map((s) => `${s.file} is at ${s.rate / 1000} kHz`).join(', ')}: the ${rate / 1000}-kHz segments its own lie in` : '') +
    (p.missing.length ? `; without ${p.missing.map((m) => m.split(/[\\/]/).pop()).join(', ')}` : '') + (p.notes.length ? `; ${p.notes.join('; ')}` : '') + ' — check, then Save')].join('<br>');
  rot.agg = null;
  rot.skim.clear();
}
// another rate, other segments: the bands move to the new rate's segment of
// the same name, a centre of their own kept
on('[name="radio.rate"]', 'change', () => {
  if (!cfg.data) return;
  drawBands(withSegments(readBands(), bandRate()));
});
// the source, the layout, IP B's rate: the bands' columns, spans and inputs follow
function rpLayout() {
  $('#settings').classList.toggle('no-rp', !rpOn());
  showPane(setPane);
}
for (const n of ['radio.type', 'rp.mode', 'rp.stream', 'rp.b_rate', 'rp.board']) {
  on(`[name="${n}"]`, 'change', () => {
    if (!cfg.data) return;
    boardUi();
    rpLayout();
    drawBands(readBands());
    rpRefresh();
  });
}
// A browser's password manager fills in what it saved for this page (Dan,
// 2026-12-04, 0.10.2: Chrome put the manager's setup code into Address IP B
// beside the Red Pitaya's password field, and every load was "unsaved"):
// passwords are never the config, and a field the browser filled in gets the
// config's value back instead of marking the form changed.
const autofilled = (t) => {
  for (const sel of [':autofill', ':-webkit-autofill']) {
    try { if (t.matches(sel)) return true; } catch (e) { /* not this browser's */ }
  }
  return false;
};
on('#settings', 'input', (e) => {
  const t = e.target;
  if (t.type === 'password' || t.classList.contains('pw-user')) return;
  if (t.name && cfg.data && autofilled(t) && t.name in cfg.data.values) {
    t.value = cfg.data.values[t.name];
    return;
  }
  setDirty(true);
});

// The callsign filter, as IP-rotator's DX filter (its DXC page): plain text
// (part of a call, any case) or, with Regex, a regular expression ignoring
// case. (Its preset regex went in v0.8.13: it missed calls — Bad calls, the
// tile below, leaves calls out by prefix, call or country.)
function filterCheck() {
  const inp = $('#filter-call'), re = $('#filter-regex').checked;
  let ok = true;
  if (re && inp.value.trim()) { try { new RegExp(inp.value.trim(), 'i'); } catch (e) { ok = false; } }
  inp.classList.toggle('bad', !ok);
  $('#filter-bad').hidden = ok;
  return ok;
}
on('#filter-call', 'input', filterCheck);
on('#filter-regex', 'change', filterCheck);
// Bad calls: comma-separated; each a prefix or a call (A-Z, 0-9, /), or —
// four letters and more — a country's name (config.c says the same)
function badCallsCheck() {
  const toks = $('#filter-bad-calls').value.split(/[,;]/).map((t) => t.trim()).filter(Boolean);
  const ok = toks.every((t) => /^[A-Z0-9/]+$/i.test(t) || (/^[A-Z .'-]+$/i.test(t) && t.replace(/[^A-Z]/gi, '').length >= 4));
  $('#filter-bad-calls').classList.toggle('bad', !ok);
  $('#filter-bad-calls-bad').hidden = ok;
  return ok;
}
on('#filter-bad-calls', 'input', badCallsCheck);
// Good calls (Dan, 2026-12-02): the typed list's shape, and the file's state
function goodCallsCheck() {
  const toks = $('#filter-good').value.split(/[\s,;]+/).filter(Boolean);
  const ok = toks.every((t) => /^[A-Z0-9/]{3,15}$/i.test(t) && /\d/.test(t) && /[A-Z]/i.test(t));
  $('#filter-good').classList.toggle('bad', !ok);
  $('#filter-good-bad').hidden = ok;
  return ok;
}
on('#filter-good', 'input', goodCallsCheck);
function goodShow(j, err) {
  const el = $('#good-state');
  if (!el) return;
  if (err) { el.innerHTML = `<span class="bad">${esc(err)}</span>`; return; }
  if (!j) return;
  el.textContent = `${j.on === false ? 'off — ' : ''}${j.file ? `the file: ${fmt(j.file)} calls` : 'no file'} · the list: ${fmt(j.list)} · ` +
    `the database: ${fmt(j.dict)} calls`;
  $('#good-remove').hidden = !j.file;
}
function goodRefresh() { getJSON('api/goodcalls').then((j) => goodShow(j)).catch(() => {}); }

// Access → Measure the connection: M-Lab's ndt7 on IonoSpotter's side
// (/api/speedtest); from the upload, how many windows the visitors may hold.
const SPEED_WIN = 0.4;                      // Mbit/s a window: the waterfall (fast top) + the sound
let speedTimer = 0;
function speedFill(up) {
  const users = Math.max(1, Math.min(500, Math.floor(up * 0.75 / SPEED_WIN)));
  const set = (k, v) => {
    const el = $(`[name="${k}"]`);
    if (!el || el.value === String(v)) return;
    el.value = String(v);
    el.dispatchEvent(new Event('input', { bubbles: true }));
  };
  set('access.users', users);
  if (users < 10) set('access.per_ip', 1);
  // the IonoSpotter Server's upload cap from the same measurement (Dan,
  // 2026-12-09: no cap fixed in the code — the server takes users too)
  set('server.kbps', Math.max(1, Math.min(100000, Math.round(up * 750))));
  return users;
}
function speedShow(j, filled) {
  // Settings → Visitors → Access and the guide's server step show the same
  document.querySelectorAll('.speed-run').forEach((b) => { b.disabled = !!(j && j.running); });
  document.querySelectorAll('.speed-state').forEach((el) => speedShow1(el, j, filled));
  if (j && !j.running && $('#wizard') && $('#wizard').open) wzShow();
}
function speedShow1(el, j, filled) {
  if (!el || !j) return;
  const mb = (v) => v == null ? '–' : v >= 100 ? v.toFixed(0) : v.toFixed(1);
  if (j.running) {
    const what = { locate: 'finding the nearest server…', download: 'download', upload: 'upload' }[j.phase] || j.phase;
    el.textContent = `${what}${j.live != null ? ` ${mb(j.live)} Mbit/s` : ''}`;
    return;
  }
  if (j.phase === 'error') { el.innerHTML = `<span class="bad">${esc(j.error || 'failed')}</span>`; return; }
  if (j.up == null) { el.textContent = ''; return; }
  const when = j.t ? new Date(j.t * 1000).toISOString().slice(0, 16).replace('T', ' ') + 'Z' : '';
  el.textContent = `↓ ${mb(j.down)} · ↑ ${mb(j.up)} Mbit/s${j.server ? ` (${j.server}, ${when})` : ''}` +
    (filled ? ` → ${filled} visitor${filled === 1 ? '' : 's'}` : '');
}
function speedErr(err) {
  document.querySelectorAll('.speed-state').forEach((el) => { el.innerHTML = `<span class="bad">${esc(err.message)}</span>`; });
}
function speedPoll(fill) {
  clearTimeout(speedTimer);
  getJSON('api/speedtest').then((j) => {
    if (j.running) { speedShow(j); speedTimer = setTimeout(() => speedPoll(fill), 700); return; }
    speedShow(j, fill && j.phase === 'done' && j.up != null ? speedFill(j.up) : 0);
  }).catch(() => {});
}
async function speedStart() {
  try { speedShow(await post('api/speedtest', new URLSearchParams({ action: 'start' }))); speedPoll(true); }
  catch (err) { speedErr(err); }
}
on('#speed-run', 'click', speedStart);
on('#wz-speed-run', 'click', speedStart);
on('#good-upload', 'click', () => $('#good-file').click());
on('#good-file', 'change', async (e) => {
  const f = e.target.files && e.target.files[0];
  e.target.value = '';
  if (!f) return;
  // the form's body as it goes (a line's end is three bytes there) — a
  // manager's POST takes 1 MB at most (web.c BODY_MAX)
  const body = f.size <= 1024 * 1024 ? new URLSearchParams({ text: await f.text() }) : null;
  if (!body || body.toString().length > 1024 * 1024) { goodShow(null, 'the file is larger than 1 MB'); return; }
  try { goodShow(await post('api/goodcalls', body)); }
  catch (err) { goodShow(null, err.message); }
});
on('#good-remove', 'click', async () => {
  try { goodShow(await post('api/goodcalls', new URLSearchParams({ remove: '1' }))); }
  catch (err) { goodShow(null, err.message); }
});
// the own call's filter names the call it compares with (Station → Call)
function mycallShow() {
  const c = $('[name="feed.call"]').value.trim().toUpperCase();
  $('#filter-mycall-call').textContent = c ? `(${c})` : '(no call set)';
  const d = $('#filter-mycall-diff').value.trim();
  const ok = d === '' || /^[0-3]$/.test(d);
  $('#filter-mycall-diff').classList.toggle('bad', !ok);
  return ok;
}
on('[name="feed.call"]', 'input', mycallShow);
on('#filter-mycall-diff', 'input', mycallShow);
on('#filter-clear', 'click', () => {
  $('#filter-call').value = '';
  $('#filter-regex').checked = false;
  setDirty(true);
  filterCheck();
});

// a tile with its own switch (data-tile): its other fields dimmed while it is off
function tileSwitches() {
  for (const sw of document.querySelectorAll('#settings input[data-tile]')) {
    const lab = sw.closest('label');
    if (lab) lab.classList.add('tile-sw');
    const fs = sw.closest('fieldset');
    fs.classList.toggle('tile-off', !sw.checked || fs.classList.contains('tile-na'));
  }
}
// Fast RX needs the bitstream with the fast receivers: while the form's Stream is another one,
// its tile takes no change and says why; the values stay as they are (Dan, 2027-01-01)
function fastShow() {
  const fs = $('#fastrx-card'), why = $('#fastrx-why');
  if (!fs || !cfg.data) return;
  const can = fastOn();
  fs.classList.toggle('tile-na', !can);
  $('[name="fastrx.enabled"]').disabled = !can || !cfg.data.may_change;
  $('[name="fastrx.access"]').disabled = !can;       // read-only: a list still opens (applyLock)
  why.hidden = can;
  why.textContent = can ? '' : rpOn() ? 'Needs the bitstream with the fast receivers: choose it in Stream above, then Install.'
    : 'Needs a Red Pitaya as this spotter\'s own Source (above): the fast receivers are on the board.';
  tileSwitches();
}
on('#settings', 'change', (e) => { if (e.target.matches && e.target.matches('input[data-tile]')) tileSwitches(); });
// the console switched on over a 0 of before: the default seconds
on('[name="status.console"]', 'change', (e) => {
  const sec = $('[name="status.console_s"]');
  if (e.target.checked && sec && sec.value.trim() === '0') sec.value = '';
});
function fillSettings(d) {
  cfg.data = d;
  setDirty(false);
  paneMark('chg', []);
  paneMark('err', []);
  const f = $('#settings');
  for (const [k, v] of Object.entries(d.values)) {
    const inp = f.elements[k];
    if (!inp) continue;
    if (inp.type === 'checkbox') inp.checked = v === '' ? inp.dataset.default === 'true' : v === 'true' || v === '1';
    else if (inp.tagName === 'SELECT') {
      inp.value = v || inp.dataset.default || inp.options[0].value;
      // a value no longer offered (extractor=current before 2026-12-04): the default
      if (inp.selectedIndex < 0 && inp.dataset.default) inp.value = inp.dataset.default;
    }
    // a text of several lines (the page's words): the file keeps \n and \\ (config.c)
    else if (inp.tagName === 'TEXTAREA') inp.value = String(v || '').replace(/\\(n|\\)/g, (m, c) => (c === 'n' ? '\n' : '\\'));
    else inp.value = v;
  }
  // shadow 1 left blank beside Strict in use is v2 (config.c), not its Strict
  if (!d.values['decode.extractor_shadow'] && f.elements['decode.extractor'] &&
      f.elements['decode.extractor'].value === 'strict' && f.elements['decode.extractor_shadow']) {
    f.elements['decode.extractor_shadow'].value = 'v2';
  }
  ohfDialsFill();                                    // its table from [ohf] dials, before the lock
  if (d.may_change) { goodRefresh(); speedPoll(false); }
  // [record] without enabled= (an older config): on while bands names any
  if (f.elements['record.enabled'] && !d.values['record.enabled']) {
    f.elements['record.enabled'].checked = !!String(d.values['record.bands'] || '').trim();
  }
  // each tile's switch (Dan, 2026-12-04) without its key: as config.c reads the file of before
  const has = (k) => !!String(d.values[k] || '').trim();
  const DERIVED = {
    'archive.enabled': () => has('archive.dir'),
    'rotation.enabled': () => (d.rotation || []).length > 0,
    'mqtt.enabled': () => has('mqtt.broker'),
    'inbox.enabled': () => true,                     // on unless the file says off
    'db.enabled': () => true,                        // on unless the file says off
    'db.analysis': () => true,
    'filter.call_enabled': () => has('filter.call') || ['true', '1'].includes(d.values['filter.mycall']),
    'filter.bad_enabled': () => has('filter.bad'),
    'peers.enabled': () => has('peers.hosts'),
    'hub.enabled': () => String(d.values['hub.port'] || '').trim() !== '0',
    'status.console': () => String(d.values['status.console_s'] || '').trim() !== '0',
  };
  for (const [k, fn] of Object.entries(DERIVED)) if (f.elements[k] && !d.values[k]) f.elements[k].checked = fn();
  if (f.elements['server.url'] && (!d.values['server.url'] || d.panorama_was)) f.elements['server.url'].value = panoPreset();
  inboxPrefill(d);
  tileSwitches();
  for (const inp of upperFields()) inp.value = inp.value.toUpperCase();
  for (const [t] of ROUTE_TO) {                       // the keys of before taken over (config.c)
    const inp = f.elements[`feed.${t}`];
    if (inp && d.routes && d.routes[t]) inp.value = d.routes[t].modes || 'none';
  }
  drawRoutes();
  aprsPassShow();
  ohfdTokShow();
  cpuShow(d.cpu);
  applyLock(f, d.may_change);
  f.classList.toggle('locked', !d.may_change);
  $('#set-export').disabled = false;                 // anyone may read the file
  $('#lan-find').disabled = false;                   // a search changes nothing
  const fileEngine = d.values['decode.engine'] || 'v4';
  rot.sets = (d.rotation || []).map((s) => rotNew({ name: s.name, weekend: !!s.weekend, ...rotFrom(s.start) }));   // before the bands: they carry their sets
  const inSets = (name) => rot.sets.filter((s, i) => d.rotation[i].bands.includes(name)).map((s) => s.id);
  drawBands(withSegments(d.bands.map((b) => ({ name: b.name, khz: fmtKhz(b.centre_hz / 1000, null, ' '), cw: b.cw,
                                  engine: b.engine === fileEngine ? '' : b.engine, rtty: b.rtty,
                                  rtty_engine: b.rtty_engine || '', ft8: !!b.ft8,
                                  ft4: !!b.ft4, js8: !!b.js8, wspr: !!b.wspr, jtty: !!b.jtty, ohf: !!b.ohf, time: !!b.time, sched: b.sched || {}, on: b.on !== false,
                                  worker: b.worker || '', ip: b.ip || 'a', input: b.input || 1,
                                  rate: b.rate || 0, phase: b.phase || '', rot: inSets(b.name) })), bandRate()));
  rpLayout();
  $('#band-from').textContent = '';
  if ($('#rot-from')) $('#rot-from').textContent = '';
  rot.agg = null;                                    // files chosen for an import not finished
  rot.skim.clear();
  const lock = $('#set-lock');
  lock.hidden = d.may_change;
  if (!d.may_change) {
    const host = location.hostname, port = location.port || '80';
    lock.innerHTML = `Settings are read-only from this address — only ${d.settings_from.map(esc).join(', ')} ` +
      'may change them (<code>[web] settings_from</code> in the config file). From another machine, open a tunnel: ' +
      `<code>ssh -L ${esc(port)}:127.0.0.1:${esc(port)} ${esc(host)}</code> and use <code>http://localhost:${esc(port)}/</code>.`;
  }
  const err = $('#set-error');
  err.hidden = !d.file_error;
  if (d.file_error) err.textContent = `The config file does not parse: ${d.file_error}`;
  $('#set-ro').innerHTML = Object.entries(d.readonly).map(([k, v]) =>
    `<dt>${esc(k)}</dt><dd>${esc(v) || '<span class="mut">(empty)</span>'}</dd>`).join('') ||
    '<dt>—</dt><dd class="mut">nothing beyond the form</dd>';
  $('#set-path').textContent = `config file: ${d.path} · start switches (SKIM_*) win over it`;
  $('#set-baks').innerHTML = '<tr><th>saved</th><th>file</th><th></th></tr>' + (d.backups.length ? d.backups.map((b) =>
    `<tr><td>${esc(new Date(b.time * 1000).toISOString().replace('T', ' ').slice(0, 19))} UTC</td><td>${esc(b.name)}</td>` +
    `<td><button type="button" class="small" data-restore="${esc(b.name)}"${d.may_change ? '' : ' disabled'}>Restore</button></td></tr>`).join('')
    : '<tr><td colspan="3" class="mut">none yet — every save keeps the previous file</td></tr>');
  $('#set-msg').textContent = '';
  filterCheck();
  badCallsCheck();
  mycallShow();
  if (status) { renderDcw(status.deepcw); renderV4(status.v4); }
  rpRefresh();
  ppmRefresh();
  showPane(setPane);
  advApply();
  boardUi();
  inlineWarn();
  saveBase = saveSnap();                             // what Save compares the form with
  // a new spotter (no call yet): the setup guide opens by itself, once a visit
  if (d.may_change && !(d.values['feed.call'] || '').trim() && !wzAuto) {
    wzAuto = true;
    setTimeout(wzOpen, 300);
  }
}

function formBody() {
  const f = $('#settings'), p = new URLSearchParams();
  for (const k of Object.keys(cfg.data.values)) {
    const inp = f.elements[k];
    if (!inp) continue;
    p.set(k, inp.type === 'checkbox' ? String(inp.checked) : inp.value.trim());
  }
  if (p.has('inbox.calls') && inboxList(p.get('inbox.calls')) === inboxList(inboxBase())) p.set('inbox.calls', '');   // = the station's call: follows it
  if (p.get('server.url') === panoPreset()) p.set('server.url', '');          // the preset: the file names none, a later release may move it
  const lines = [], sched = [], kept = [];
  for (const b of readBands()) {
    if (!b.name && !b.khz) continue;
    if (!b.on && !setUp(b)) continue;               // a segment off, nothing set: not a line
    kept.push(b);
    const hz = bandHz(b);
    const modes = [];
    if (b.cw) modes.push(b.engine ? `cw:${b.engine}` : 'cw');
    if (b.rtty) modes.push(b.rtty_engine ? `rtty:${b.rtty_engine}` : 'rtty');
    for (const k of ['ft8', 'ft4', 'js8', 'wspr', 'jtty', 'ohf', 'time']) if (b[k]) modes.push(k);
    if (!modes.length) modes.push('none');          // received, nothing decoded
    for (const [k, v] of Object.entries(b.sched || {})) {
      if (v) sched.push(`${b.name}${k === 'band' ? '' : `.${k}`}=${v}`);
    }
    if (!b.on) modes.push('off');
    if (b.worker) modes.push(`@${b.worker}`);
    if (rpOn() && !skrsOn() && b.ip === 'b') modes.push('ip=b');
    if (rpOn() && b.ip === 'ab') modes.push('ip=ab');
    if (rpOn() && !rpSplit() && b.ip !== 'ab' && b.input === 12) modes.push('in=12');
    if (rpOn() && (b.ip === 'ab' || b.input === 12) && b.phase) modes.push(`phase=${b.phase}`);
    if (rpOn() && !rpSplit() && b.ip !== 'ab' && b.input === 2) modes.push('in=2');
    if (ownRates(b) && b.rate) modes.push(`rate=${b.rate / 1000}`);
    lines.push(`${b.name}=${Number.isFinite(hz) ? hz : b.khz}${modes.length ? ` ${modes.join(',')}` : ''}`);
  }
  p.set('bands', lines.join('\n'));
  p.set('schedule', sched.join('\n'));
  p.set('rotation', rotLines(kept).join('\n'));
  // the file's keys of before, in step with the matrix (a file whose lines
  // name no digital mode is read the old way — config.c); the decoders'
  // own call and locator gave way to Feed's
  const any = (k) => kept.some((b) => b.on && b[k]);
  const keep = { 'ft8.enabled': any('ft8') || any('ft4'), 'ft8.ft8': any('ft8') || !any('ft4'), 'ft8.ft4': any('ft4') || !any('ft8'),
    'ft8.bands': '', 'ft8.call': '', 'ft8.locator': '', 'js8.enabled': any('js8'), 'js8.bands': '',
    'wspr.enabled': any('wspr'), 'wspr.call': '', 'wspr.locator': '' };
  // … and with the matrix of Feed: the switches of before ([feed] rtty, [ft8]/[js8]
  // feed and upload, [wspr] upload) as it says — the matrix's keys win
  const rs = (t, ...m) => m.some((x) => routeSet(t).has(x));
  Object.assign(keep, { 'feed.rtty': rs('telnet', 'RTTY'), 'ft8.feed': rs('telnet', 'FT8', 'FT4'), 'js8.feed': rs('telnet', 'JS8'),
    'ft8.upload': rs('pskreporter', 'FT8', 'FT4'), 'js8.upload': rs('pskreporter', 'JS8'), 'wspr.upload': rs('wsprnet', 'WSPR') });
  for (const [k, v] of Object.entries(keep)) if (k in cfg.data.values) p.set(k, String(v));
  return p;
}

async function post(url, body) {
  const r = await fetch(url, { method: 'POST', body, cache: 'no-store' });
  const j = await r.json().catch(() => ({ error: `HTTP ${r.status}` }));
  if (!r.ok) throw new Error(j.error || `HTTP ${r.status}`);
  return j;
}

// After a restart: wait for a NEW process (uptime falls), then carry on.
async function waitRestart(what, newPort) {
  const ov = $('#overlay');
  $('#overlay-text').textContent = `${what} — restarting…`;
  $('#overlay-sub').textContent = '';
  ov.hidden = false;
  const base = newPort && String(newPort) !== (location.port || '80')
    ? `${location.protocol}//${location.hostname}:${newPort}/` : '';
  const old = status ? status.started_us : 0, t0 = Date.now();
  while (Date.now() - t0 < 60000) {
    await new Promise((r) => setTimeout(r, 1000));
    try {
      const d = await getJSON(`${base}status.json`);
      if (d.started_us !== old) {
        if (base) { location.href = base; return; }
        ov.hidden = true;
        renderStatus(d);
        if (tab === 'settings') tabs.settings.refresh(true);
        return;
      }
    } catch (e) { $('#overlay-sub').textContent = 'waiting for IonoSpotter…'; }
  }
  $('#overlay-text').textContent = 'IonoSpotter has not come back within 60 s.';
  $('#overlay-sub').innerHTML = 'Check its log on the machine; an earlier config can be restored under Settings once it answers.';
}

// Saving: every field checked first. A wrong one turns red with what is
// wrong under it (and the bar on top says how many); a refusal from the
// skimmer names its key ("[hub] port: …") or its band, and that field turns
// red the same way. An empty field whose hint is the default takes the hint
// (the skimmer reads a blank value as the default too), so a part that is
// not used — the hub, the RBN — never asks to be filled in.
const HINT_IS_DEFAULT = ['radio.host', 'radio.clock_ppm', 'feed.port', 'rbn.port', 'rbn.delay_s', 'rbn.ft_port',
  'hub.port', 'status.http_port', 'status.https_port', 'filter.mycall_diff', 'record.minutes'];
const int = (lo, hi, what) => (v) => (/^\d+$/.test(v) && +v >= lo && +v <= hi ? '' : what);
const FIELD_CHECK = {
  'radio.clock_ppm': (v) => (/^[+-]?\d+([.,]\d+)?$/.test(v) && Math.abs(parseFloat(v.replace(',', '.'))) <= 200
    ? '' : 'ppm: a number, e.g. 3.81 or -1.2'),
  'feed.port': int(0, 65535, '0 (off) to 65535'),
  'rbn.port': int(1, 65535, '1 to 65535'),
  'rbn.delay_s': int(0, 99, 'whole seconds, 0 to 99'),
  'rbn.ft_port': int(0, 65535, '0 (none) to 65535'),
  'rbn.ft_host': (v) => (/^[A-Za-z0-9.:_-]{0,253}$/.test(v.trim()) ? '' : 'an address or a host name, no port'),
  'hub.port': int(0, 65535, '0 (no hub) to 65535'),
  'status.console_s': int(0, 86400, 'whole seconds, 0 = quiet'),
  'status.http_port': int(1, 65535, '1 to 65535'),
  'status.https_port': int(0, 65535, '0 (off) to 65535'),
  'filter.mycall_diff': int(0, 3, '0 to 3'),
  'station.locator': (v) => (/^[A-Ra-r]{2}[0-9]{2}([A-Xa-x]{2})?$/.test(v) ? '' : 'a Maidenhead locator: JN18 or JN18EU'),
  'hub.name': (v) => (/^[A-Za-z0-9._-]+$/.test(v) ? '' : 'letters, digits, - _ . only'),
  'rbn.name': (v) => (/^[\x20-\x2b\x2d-\x7e]{0,40}$/.test(v) ? '' : '40 characters at most — English letters, digits, spaces, no comma'),
  'rbn.qth': (v) => (/^[\x20-\x27\x2a-\x7e]{0,40}$/.test(v) ? '' : '40 characters at most — English letters, digits, spaces, no brackets'),
  'rbn.level': (v) => (/^[A-Za-z0-9._-]{0,24}$/.test(v.trim()) ? '' : 'one word, 24 characters at most — English letters, digits, . _ -'),
  'record.minutes': (v) => (/^\d+([.,]\d+)?$/.test(v) && parseFloat(v.replace(',', '.')) > 0 ? '' : 'minutes, more than 0'),
  'record.start_utc': (v) => (/^([01]?\d|2[0-3]):[0-5]\d$/.test(v) ? '' : 'HH:MM in UTC'),
};
function fieldBad(inp, msg) {
  const lab = inp.closest('label, .filter-row') || inp.parentNode;
  let note = lab.querySelector(':scope > .ferr');
  inp.classList.toggle('bad', !!msg);
  if (!msg) { if (note) note.remove(); return; }
  if (!note) { note = document.createElement('small'); note.className = 'ferr'; lab.appendChild(note); }
  note.textContent = msg;
}
function clearBad() {
  for (const n of document.querySelectorAll('#settings .ferr')) n.remove();
  for (const i of document.querySelectorAll('#settings .bad')) if (i.tagName === 'INPUT' || i.tagName === 'SELECT') i.classList.remove('bad');
}
// the form's own checks: the wrong fields, marked
function checkFields() {
  const f = $('#settings'), wrong = [];
  for (const [k, test] of Object.entries(FIELD_CHECK)) {
    const inp = f.elements[k];
    if (!inp) continue;
    const v = inp.value.trim(), msg = v === '' ? '' : test(v);
    fieldBad(inp, msg);
    if (msg) wrong.push(inp);
  }
  // OHF's dials of one's own: every word a frequency
  const oo = $('#ohf-other');
  if (oo) {
    const no = ohfWords(oo.value).find((w) => !ohfWord(w));
    fieldBad(oo, no ? `not a frequency: ${no}` : '');
    if (no) wrong.push(oo);
  }
  // the band rotation: what the config would refuse stands under its table
  if (rotCheck().length) wrong.push($('#rot-err'));
  // recording on wants its bands
  const rb = f.elements['record.bands'], re = f.elements['record.enabled'];
  if (rb && re && re.checked && !rb.value.trim()) { fieldBad(rb, 'the bands to record'); wrong.push(rb); }
  for (const tr of document.querySelectorAll('#band-rows tr')) {
    const name = tr.querySelector('[data-k=name]'), khz = tr.querySelector('[data-k=khz]');
    if (tr.dataset.seg && !khz.value.trim()) { khz.classList.remove('bad'); continue; }   // the segment's centre
    if (name && !name.value.trim() && !khz.value.trim()) continue;
    const kv = parseKhz(khz.value);
    const nm = !name || name.value.trim() ? '' : 'a name';
    const km = Number.isFinite(kv) && kv > 0 ? '' : 'kHz';
    if (name) name.classList.toggle('bad', !!nm);
    khz.classList.toggle('bad', !!km);
    if (nm) wrong.push(name);
    if (km) wrong.push(khz);
  }
  return wrong;
}
// the skimmer's refusal names a key or a band: mark that field
function markRefusal(msg) {
  const f = $('#settings');
  const b = /band (\S+?):/.exec(msg);             // a band's line first ("band 20m: … [hub] port is 0")
  if (b) {
    const tr = [...document.querySelectorAll('#band-rows tr')]
      .find((r) => rowName(r) === b[1]);
    if (tr) { for (const i of tr.querySelectorAll('input:not([type=checkbox])')) i.classList.add('bad'); return tr; }
  }
  const k = /\[(\w+)\] (\w+)/.exec(msg);
  if (k && f.elements[`${k[1]}.${k[2]}`]) {
    let inp = f.elements[`${k[1]}.${k[2]}`];
    if (inp.name === 'ohf.dials' && $('#ohf-other')) inp = $('#ohf-other');   // its table's words are right: one's own
    fieldBad(inp, msg.slice(k.index + k[0].length).replace(/^[:\s]+/, '') || 'refused');
    return inp;
  }
  return null;
}
function notSaved(text, first) {
  const box = $('#set-error');
  box.hidden = false;
  box.textContent = `Not saved: ${text}`;
  $('#set-msg').textContent = '';
  paneMark('err', document.querySelectorAll('#settings .bad, #settings .ferr'));
  if (paneOf(first)) showPane(paneOf(first).dataset.pane);   // the tab with the first wrong field
  if (first) { first.scrollIntoView({ block: 'center', behavior: 'smooth' }); if (first.focus) first.focus({ preventScroll: true }); }
}
on('#settings', 'input', (e) => {                 // typing in a red field clears it
  const t = e.target;
  if (t.classList && t.classList.contains('bad') && (t.name || t.id === 'ohf-other')) fieldBad(t, '');
  else if (t.classList) t.classList.remove('bad');
});

// ---- Save and restart: what changes, shown before it does (Dan, 2026-12-05) ----
// The form as it was filled in (in formBody's own words) against the form
// now: each changed field as "tab › tile › label: before → now", a band's
// line and a schedule in the table's words, a password never shown. Nothing
// here decides what is saved — the server's check and its "changed" stay.
let saveBase = null;
// the file's keys of before, which follow the matrix and the routes by themselves
const SAVE_DERIVED = new Set(['ft8.enabled', 'ft8.ft8', 'ft8.ft4', 'ft8.bands', 'ft8.call', 'ft8.locator', 'js8.enabled', 'js8.bands',
  'wspr.enabled', 'wspr.call', 'wspr.locator', 'feed.rtty', 'ft8.feed', 'js8.feed', 'ft8.upload', 'js8.upload', 'wspr.upload']);
const SAVE_LABEL = { 'ft8.lo_hz': 'Audio from, Hz', 'ft8.hi_hz': 'Audio to, Hz', 'js8.lo_hz': 'Audio from, Hz', 'js8.hi_hz': 'Audio to, Hz',
  'filter.mycall': 'drop my call and the calls close to it', 'filter.mycall_diff': 'characters off my call',
  'ohf.dials': 'Frequencies', 'share.bands': 'The bands shared',
  'mqtt.prefix': 'Before the first value', 'mqtt.suffix': 'After the first value',
  'mqtt.prefix2': 'Before the second value', 'mqtt.suffix2': 'After the second value' };
function saveSnap(body) {
  const m = new Map(body || formBody()), f = $('#settings');
  for (const k of HINT_IS_DEFAULT) {                 // an empty field takes its hint at Save: no change by itself
    const inp = f.elements[k];
    if (m.get(k) === '' && inp && inp.placeholder) m.set(k, inp.placeholder);
  }
  return m;
}
const saveCut = (t, n = 48) => { t = String(t).replace(/\s+/g, ' ').trim(); return t.length > n ? `${t.slice(0, n - 1)}…` : t; };
const saveTab = (pane) => { const b = document.querySelector(`#set-tabs button[data-pane="${pane}"]`); return b ? b.textContent.trim() : 'Settings'; };
// a field's name as the page shows it: its tab, its tile, its label
function setText(el) {
  const c = el.cloneNode(true);
  for (const x of c.querySelectorAll('small, input, select, textarea, details, button, .mut, .cost-note, .note-rest, .note-more')) x.remove();
  return c.textContent.replace(/\s+/g, ' ').replace(/^[\s…—–-]+|[\s:…—–-]+$/g, '');
}
function saveName(inp, k) {
  const pane = paneOf(inp), tab = saveTab(pane ? pane.dataset.pane : ''), text = setText;
  const fs = inp.closest('fieldset'), lg = fs && fs.querySelector(':scope > legend'), l = inp.closest('label');
  const tile = lg ? text(lg) : '', lab = saveCut(SAVE_LABEL[k] || (l && text(l)) || k, 56);
  const same = (a, b) => a.toLowerCase() === b.toLowerCase();
  return [tab, tile && !same(tile, tab) && !same(tile, lab) ? tile : '', lab].filter(Boolean).join(' › ');
}
function saveVal(inp, k, v) {
  if (inp.type === 'password' || /pass|secret|token/i.test(k)) return v ? '••••••' : '(empty)';
  if (k === 'ohf.dials') return saveCut(ohfDialsWords(v), 64);
  if (inp.type === 'checkbox') return v === 'true' ? 'on' : 'off';
  if (inp.tagName === 'SELECT') {
    const o = [...inp.options].find((x) => x.value === v);
    return saveCut(o ? o.textContent.split(' — ')[0] : v || '(empty)', 44);
  }
  return v === '' ? '(empty)' : saveCut(v);
}
// a destination's modes ("CW,RTTY", "none") as a set in the table's order
const saveRoute = (v) => { const got = new Set(String(v || '').split(',').map((x) => x.trim().toUpperCase())); return ROUTE_MODES.map(([m]) => m).filter((m) => got.has(m)).join(', ') || 'nothing'; };
// a band's line of the file ("14045500 cw:v4,rtty,ip=ab") in the table's words; side = that side's receiver
function saveBand(line, side) {
  const [hz, rest = ''] = line.split(' '), t = rest.split(',').filter(Boolean);
  const has = (x) => t.includes(x), val = (pre) => { const x = t.find((y) => y.startsWith(pre)); return x ? x.slice(pre.length) : ''; };
  const both = has('ip=ab') || has('in=12');
  const modes = MX_MODES.map(([k, l]) => {
    const x = t.find((y) => y === k || y.startsWith(`${k}:`)), e = x && x.split(':')[1];
    return !x ? '' : e ? `${l} (${(k === 'cw' ? ENGINE_SHORT : RTTY_ENGINE_SHORT)[e] || e})` : l;
  }).filter(Boolean);
  return {
    on: !has('off'),
    'centre kHz': Number.isFinite(Number(hz)) ? fmtKhz(Number(hz) / 1000, null, ' ') : hz,
    decodes: [...modes, ...(has('time') ? ['time signals'] : [])].join(', ') || 'nothing',
    antenna: !side.rp ? '' : both ? (has('time') && !modes.length ? 'both — the better' : 'both — combined Φ') : has('in=2') || (side.split && has('ip=b')) ? 'IN2' : 'IN1',
    IP: !side.p1 ? '' : has('ip=ab') ? 'A + B · 1 on each' : `${has('ip=b') ? 'B' : 'A'}${both ? ' · 2 receivers' : ''}`,
    rate: val('rate=') ? `${val('rate=')} kHz` : 'default',
    'decoded by': val('@') || 'this PC',
  };
}
const saveLines = (v) => new Map(String(v || '').split('\n').filter(Boolean).map((l) => { const i = l.indexOf('='); return [l.slice(0, i), l.slice(i + 1)]; }));
// → [{ k: 'Station › Call', a: 'before', b: 'now' }, …] in the tabs' order
function saveChanges(body) {
  const f = $('#settings'), now = saveSnap(body), was = saveBase || new Map();
  const by = {}, add = (pane, k, a, b) => { (by[pane] = by[pane] || []).push({ k, a, b }); };
  const side = (m) => { const rp = (m.get('radio.type') || 'hpsdr-p1') === 'hpsdr-p1', p1 = rp && !/^skrs(-fast)?$/.test(m.get('rp.stream') || ''); return { rp, p1, split: p1 && m.get('rp.mode') === 'extended' }; };
  // the bands' table: a band on or off in a line, else what differs
  const bt = saveTab('bands'), b0 = saveLines(was.get('bands')), b1 = saveLines(now.get('bands')), s0 = side(was), s1 = side(now);
  for (const name of new Set([...b1.keys(), ...b0.keys()])) {
    if (b0.get(name) === b1.get(name) && s0.split === s1.split) continue;
    const o = b0.has(name) ? saveBand(b0.get(name), s0) : null, n = b1.has(name) ? saveBand(b1.get(name), s1) : null;
    const oOn = !!(o && o.on), nOn = !!(n && n.on);
    if (!oOn && !nOn) continue;
    if (!nOn) { add('bands', `${bt} › ${name}`, 'received', 'off'); continue; }
    if (!oOn) {
      add('bands', `${bt} › ${name}`, 'off', `received — ${n['centre kHz']} kHz, ${n.decodes}${n.antenna && n.antenna !== 'IN1' ? `, ${n.antenna}` : ''}`);
      continue;
    }
    for (const a of Object.keys(n)) {
      if (a === 'on' || o[a] === n[a] || (a === 'IP' && !(s0.p1 && s1.p1))) continue;
      add('bands', `${bt} › ${name} › ${a}`, o[a] || '–', n[a] || '–');
    }
  }
  // the fields, as they stand on the page
  const seen = new Set(['bands', 'schedule', 'rotation']);
  for (const inp of f.elements) {
    const k = inp.name;
    if (!k || seen.has(k) || !now.has(k)) continue;
    seen.add(k);
    if (SAVE_DERIVED.has(k) || was.get(k) === now.get(k)) continue;
    const pane = paneOf(inp), pn = pane ? pane.dataset.pane : '';
    const route = /^feed\.(\w+)$/.exec(k), dest = route && inp.type === 'hidden' && ROUTE_TO.find((x) => x[0] === route[1]);
    if (dest) {
      const a = saveRoute(was.get(k)), b = saveRoute(now.get(k));
      if (a !== b) add(pn, `${saveTab(pn)} › Where the spots go › ${dest[1]}`, a, b);
    } else if (k === 'ohf.dials') add(pn, saveName(inp, k), ohfDialsWords(was.get(k)), ohfDialsDiff(was.get(k), now.get(k)));
    else if (k === 'share.bands') add(pn, saveName(inp, k), shareWords(was.get(k)), shareDiff(was.get(k), now.get(k)));
    else add(pn, saveName(inp, k), saveVal(inp, k, was.get(k) || ''), saveVal(inp, k, now.get(k)));
  }
  // the schedules: a band's own, a mode's
  const c0 = saveLines(was.get('schedule')), c1 = saveLines(now.get('schedule'));
  for (const key of new Set([...c1.keys(), ...c0.keys()])) {
    if (c0.get(key) === c1.get(key)) continue;
    const [band, mode] = key.split('.'), ml = mode ? (MX_MODES.find(([m]) => m === mode) || [0, mode])[1] : 'the whole band';
    add('bands', `${bt} › ${band} › schedule, ${ml}`, c0.get(key) || 'always', c1.get(key) || 'always');
  }
  // the rotation's sets
  const r0 = saveLines(was.get('rotation')), r1 = saveLines(now.get('rotation'));
  for (const name of new Set([...r1.keys(), ...r0.keys()])) {
    if (r0.get(name) !== r1.get(name)) add('bands', `${bt} › Band rotation › ${name}`, rotWords(r0.get(name)), r1.has(name) ? rotWords(r1.get(name)) : 'removed');
  }
  const out = [];
  for (const b of document.querySelectorAll('#set-tabs button[data-pane]')) out.push(...(by[b.dataset.pane] || []));
  out.push(...(by[''] || []));
  // nothing a field shows, yet the body differs (a key that follows another): as the file names it
  if (!out.length) for (const [k, v] of now) if (was.get(k) !== v) out.push({ k, a: saveCut(was.get(k) || '(empty)'), b: saveCut(v || '(empty)') });
  return out;
}
// the summary, and the answer: true = save
function saveAsk(body) {
  const dlg = $('#save-sum');
  if (!dlg || !dlg.showModal || !saveBase) return Promise.resolve(true);   // no <dialog> here: as before
  const ch = saveChanges(body);
  $('#ss-lead').textContent = ch.length ? `${ch.length === 1 ? 'One change' : `${ch.length} changes`} to save:`
    : 'Nothing was changed — there is nothing to save.';
  $('#ss-list').innerHTML = ch.map((c) => `<li><span class="ss-k">${esc(c.k)}</span> <span class="ss-a">${esc(c.a)}</span> → <b>${esc(c.b)}</b></li>`).join('');
  $('#ss-list').hidden = !ch.length;
  $('#ss-note').hidden = !ch.length;
  $('#ss-go').hidden = !ch.length;
  if (!ch.length) { setDirty(false); paneMark('chg', []); }
  return new Promise((done) => {
    dlg.returnValue = '';
    dlg.addEventListener('close', () => done(dlg.returnValue === 'go'), { once: true });
    dlg.showModal();
    (ch.length ? $('#ss-go') : $('#ss-back')).focus();
  });
}
on('#ss-go', 'click', () => $('#save-sum').close('go'));
on('#ss-back', 'click', () => $('#save-sum').close(''));
on('#ss-close', 'click', () => $('#save-sum').close(''));
on('#save-sum', 'click', (e) => { if (e.target === e.currentTarget) e.currentTarget.close(''); });

on('#settings', 'submit', async (e) => {
  e.preventDefault();
  if (!cfg.data || !cfg.data.may_change) return;
  clearBad();
  $('#set-error').hidden = true;
  const wrong = checkFields();
  if (!filterCheck()) wrong.push($('#filter-call'));      // its own note under it
  if (!badCallsCheck()) wrong.push($('#filter-bad-calls'));
  if (!goodCallsCheck()) wrong.push($('#filter-good'));
  if (wrong.length) {
    notSaved(`${wrong.length === 1 ? 'one field is' : `${wrong.length} fields are`} not right — marked red below.`, wrong[0]);
    return;
  }
  const f = $('#settings');
  for (const k of HINT_IS_DEFAULT) {              // an empty field takes its hint
    const inp = f.elements[k];
    if (inp && !inp.value.trim() && inp.placeholder) inp.value = inp.placeholder;
  }
  if (v4Chosen() && v4Short() &&
      !confirm('The compute check says this machine is short of compute for v4.1 DeepCW on these bands. ' +
               'Under load the governor will pause the quietest bands. Save with v4 anyway?')) return;
  const body = formBody();
  $('#set-msg').textContent = '';
  if (!(await saveAsk(body))) return;                // the summary of what changes: Back
  $('#set-msg').textContent = 'checking…';
  try {
    const j = await post('api/config', body);
    setDirty(false);                               // saved: leaving is fine now
    if (!j.changed) { $('#set-msg').textContent = 'nothing changed'; return; }
    const port = body.get('status.http_port');
    await waitRestart('Saved', port || '8074');
  } catch (err) {
    const at = markRefusal(err.message);
    notSaved(`${err.message}${at ? ' — marked red below' : ''}`, at && at.tagName === 'TR' ? at.querySelector('input') : at);
  }
});
on('#set-reset', 'click', () => tabs.settings.refresh(true));
on('#set-restart', 'click', async () => {
  if (cfg.dirty && !confirm('Restart without the unsaved changes in the form? They are lost.')) return;
  setDirty(false);
  try { await post('api/restart', new URLSearchParams()); await waitRestart('Restart'); }
  catch (err) { $('#set-msg').textContent = err.message; }
});
// Export (Dan, 2026-12-04: the whole setup): a tar of the config file on
// disk as it is (what a restart would run), the page's picture (one
// uploaded, not the block diagram) and the good-calls file, named after the
// day. Import: such a tar, or a bare .ini as before — the picture and the
// good calls first (each at once, as their own buttons), then the config:
// the skimmer keeps its own [web] settings_from, checks the file with the
// start's parser and restarts. What the tar lacks is left as it is here.
const TAR_INI = 'headless.ini', TAR_PIC = 'banner.img', TAR_GOOD = 'good-calls.txt';
function tarBuild(files) {                       // [{ name, data: Uint8Array }] → a ustar Blob
  const enc = new TextEncoder(), parts = [];
  const put = (h, off, len, s) => { const b = enc.encode(s); h.set(b.subarray(0, len), off); };
  const oct = (n, len) => n.toString(8).padStart(len - 1, '0') + '\0';
  for (const f of files) {
    const h = new Uint8Array(512);
    put(h, 0, 100, f.name);
    put(h, 100, 8, '0000644\0');
    put(h, 108, 8, oct(0, 8)); put(h, 116, 8, oct(0, 8));
    put(h, 124, 12, oct(f.data.length, 12));
    put(h, 136, 12, oct(Math.floor(Date.now() / 1000), 12));
    h.fill(32, 148, 156);                        // the checksum counts its own field as spaces
    h[156] = 48;                                 // '0': a file
    put(h, 257, 6, 'ustar\0'); put(h, 263, 2, '00');
    let sum = 0;
    for (const x of h) sum += x;
    put(h, 148, 8, sum.toString(8).padStart(6, '0') + '\0 ');
    parts.push(h, f.data);
    const pad = (512 - (f.data.length % 512)) % 512;
    if (pad) parts.push(new Uint8Array(pad));
  }
  parts.push(new Uint8Array(1024));
  return new Blob(parts, { type: 'application/x-tar' });
}
function tarRead(buf) {                          // ArrayBuffer → { name: Uint8Array }, null when no tar
  const u = new Uint8Array(buf), dec = new TextDecoder(), out = {};
  if (u.length < 512 || dec.decode(u.subarray(257, 262)) !== 'ustar') return null;
  for (let o = 0; o + 512 <= u.length;) {
    const h = u.subarray(o, o + 512);
    if (h.every((x) => x === 0)) break;
    const name = dec.decode(h.subarray(0, 100)).replace(/\0.*$/s, '').replace(/^.*\//, '');
    const size = parseInt(dec.decode(h.subarray(124, 136)).replace(/\0.*$/s, '').trim() || '0', 8);
    if (!(size >= 0) || o + 512 + size > u.length) throw new Error('a broken tar');
    if (h[156] === 48 || h[156] === 0) out[name] = u.slice(o + 512, o + 512 + size);
    o += 512 + Math.ceil(size / 512) * 512;
  }
  return out;
}
on('#set-export', 'click', async () => {
  try {
    const enc = new TextEncoder(), c = await getJSON('api/config');
    const files = [{ name: TAR_INI, data: enc.encode(c.ini) }];
    const what = ['the config'];
    if (banner.d && banner.d.own) {              // the uploaded picture (the diagram is built in)
      const r = await fetch(`banner.img?v=${Number(banner.d.v) || 0}`, { cache: 'no-store' });
      if (!r.ok) throw new Error(`the picture: HTTP ${r.status}`);
      files.push({ name: TAR_PIC, data: new Uint8Array(await r.arrayBuffer()) });
      what.push('the picture');
    }
    const g = await getJSON('api/goodcalls?text=1');
    if (g.text) { files.push({ name: TAR_GOOD, data: enc.encode(g.text) }); what.push('the good calls'); }
    const a = document.createElement('a');
    a.href = URL.createObjectURL(tarBuild(files));
    a.download = `ionospotter-setup-${new Date().toISOString().slice(0, 10)}.tar`;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    $('#set-msg').textContent = `Exported: ${what.join(', ')}`;
  } catch (err) { $('#set-msg').textContent = `Not exported: ${err.message}`; }
});
on('#set-import', 'click', () => $('#set-import-file').click());
on('#set-import-file', 'change', async (e) => {
  const file = e.target.files[0];
  e.target.value = '';
  if (!file || !cfg.data || !cfg.data.may_change) return;
  if (cfg.dirty && !confirm('Discard the unsaved changes in the form?')) return;
  let tar = null;
  try { tar = tarRead(await file.arrayBuffer()); } catch (err) { $('#set-msg').textContent = `Not imported: ${err.message}`; return; }
  if (tar && !tar[TAR_INI]) { $('#set-msg').textContent = `Not imported: no ${TAR_INI} in ${file.name}`; return; }
  const also = tar ? [tar[TAR_PIC] && 'the page\'s picture', tar[TAR_GOOD] && 'the good-calls file'].filter(Boolean) : [];
  if (!confirm(`Use ${file.name} as the config${also.length ? ` (and ${also.join(' and ')}, at once)` : ''} and restart? ` +
               'The current file is kept as a backup (Earlier configs), and [web] settings_from stays as it is on this machine.')) return;
  try {
    if (tar && tar[TAR_GOOD]) {
      try { goodShow(await post('api/goodcalls', new URLSearchParams({ text: new TextDecoder().decode(tar[TAR_GOOD]) }))); }
      catch (err) { throw new Error(`the good calls: ${err.message}`); }
    }
    if (tar && tar[TAR_PIC]) {
      const r = await fetch('api/banner', { method: 'POST', body: new Blob([tar[TAR_PIC]]) });
      const j = await r.json();
      if (!r.ok) throw new Error(`the picture: ${j.error || `HTTP ${r.status}`}`);
      banner.d = j;
      bannerShow();
    }
    const text = tar ? new TextDecoder().decode(tar[TAR_INI]) : await file.text();
    const j = await post('api/config/import', new URLSearchParams({ ini: text }));
    if (!j.changed) {
      $('#set-msg').textContent = `the imported file is the config already${also.length ? ` — ${also.join(' and ')} taken` : ''}`;
      return;
    }
    const port = /^\s*http_port\s*=\s*(\d+)/m.exec(text);   // the page may move with it
    await waitRestart('Imported', port && port[1] !== '0' ? port[1] : '8074');
  } catch (err) {
    const box = $('#set-error');
    box.hidden = false;
    box.textContent = `Not imported: ${err.message}`;
  }
});

async function restore(name) {
  if (!confirm(`Put ${name} back as the config and restart?`)) return;
  try { await post('api/rollback', new URLSearchParams({ name })); await waitRestart('Restored'); }
  catch (err) { alert(`Not restored: ${err.message}`); }
}
on('#set-baks', 'click', (e) => { if (e.target.dataset.restore) restore(e.target.dataset.restore); });

// Skimmers on the LAN: a search, and what each found one can be used for here
async function findSpotters() {
  $('#lan-msg').textContent = 'searching…';
  $('#lan-find').disabled = true;
  try {
    const d = await getJSON('api/spotters');
    $('#lan-self').textContent = `${d.self.name}${d.self.call ? ` (${d.self.call})` : ''}`;
    const may = cfg.data && cfg.data.may_change;
    const peersIn = $('[name="peers.hosts"]');
    const have = new Set(peersIn.value.split(/[\s,]+/).filter(Boolean));
    $('#lan-list').innerHTML = '<tr><th>address</th><th class="l">name</th><th class="l">role</th><th class="l">call</th>' +
      '<th class="l">bands</th><th></th></tr>' + (d.found.length ? d.found.map((s, i) => {
        const feed = s.feed_port ? `${s.addr}:${s.feed_port}` : '';
        const bands = (s.bands || []).map((b) => `${b.name}${b.modes && b.modes !== 'cw' ? ` ${b.modes}` : ''}`).join(', ');
        return `<tr><td><a href="http://${esc(s.addr)}:${esc(s.http_port)}/" target="_blank" rel="noopener">${esc(s.addr)}:${esc(s.http_port)}</a></td>` +
          `<td class="l">${esc(s.name)}</td><td class="l">${esc(s.role)}</td><td class="l">${esc(s.call || '–')}</td>` +
          `<td class="l">${esc(bands)}</td><td>` +
          (feed ? `<button type="button" class="small" data-peer="${esc(feed)}"${may && !have.has(feed) ? '' : ' disabled'}>` +
                  `${have.has(feed) ? 'a peer already' : 'Add as peer'}</button>` : '<span class="mut">no feed</span>') +
          (s.hub_port && s.role !== 'worker'
            ? ` <button type="button" class="small" data-hub="${esc(`${s.addr}:${s.hub_port}`)}"${may ? '' : ' disabled'} ` +
              `title="this spotter becomes its worker: it decodes the bands that hub assigns to ${esc(d.self.name)}">Use as hub</button>` : '') +
          '</td></tr>';
      }).join('') : '<tr><td colspan="6" class="mut">no other spotter answered</td></tr>');
    $('#lan-msg').textContent = `${d.found.length} found`;
    wk.lan = d.found;
    wk.lanAt = Date.now();
    wkRefresh();
  } catch (err) {
    $('#lan-msg').textContent = err.message;
  } finally {
    $('#lan-find').disabled = false;
  }
}
on('#lan-find', 'click', findSpotters);
on('#lan', 'toggle', () => { if ($('#lan').open) findSpotters(); });
on('#lan-list', 'click', (e) => {
  const hub = e.target.dataset && e.target.dataset.hub;
  if (hub) {
    $('[name="radio.type"]').value = 'hub';
    $('[name="radio.host"]').value = hub;
    setDirty(true);
    e.target.disabled = true;
    e.target.textContent = 'set as the hub — Save to apply';
    return;
  }
  const peer = e.target.dataset && e.target.dataset.peer;
  if (!peer) return;
  const inp = $('[name="peers.hosts"]');
  inp.value = [...inp.value.split(/[\s,]+/).filter(Boolean), peer].join(', ');
  setDirty(true);
  e.target.disabled = true;
  e.target.textContent = 'added — Save to apply';
});

tabs.settings = {
  enter() { this.refresh(!cfg.dirty); },             // an edit not saved stays
  async refresh(force) {
    if (!force) {                              // never overwrite the user's edits
      if (setPane === 'log') await logRefresh();
      return;
    }
    $('#set-error').hidden = true;
    fillSettings(await getJSON('api/config'));
    loadUpd();
  },
};

// A start that saved a new config and does not stream a minute later:
// offer the config it replaced.
let rbChecked = 0;
// ---- a new version (Dan, 2026-12-07) ------------------------------------------------
// The page remembers the build that served it (status.json build: version +
// commit). When IonoSpotter comes back as another one — an update at night,
// a manager's install — the page's own files are the old ones: it reloads
// itself, as nobody edits anything on it but a manager in Settings. Not while
// something is in progress — unsaved Settings, a dialog (the guide), the tour,
// a restart's overlay, listening, typing in a field: then a bar offers the
// reload, and the page takes it by itself once that is over (unsaved Settings
// only by the button: the changes would be lost). The tab, the filters and
// the search are kept by the browser, so a reload loses nothing else.
const newver = { build: '' };
function newVersionBusy() {
  if (cfg.dirty) return 'dirty';
  if (document.querySelector('dialog[open]') || document.body.classList.contains('touring') || !$('#overlay').hidden) return 'busy';
  if (typeof Wf !== 'undefined' && Wf.state().on) return 'listen';
  const a = document.activeElement;
  if (a && (a.tagName === 'TEXTAREA' || (a.tagName === 'INPUT' && /^(text|search|password|number|)$/.test(a.type || '')))) return 'busy';
  return '';
}
// The reload is Ctrl-F5's (hardreload.js); the files the page fetches only
// later — workers, worklets, weights — are named here (a new one goes in).
// CWformer's model, start state and WebAssembly (50 MB) are not: their URLs
// carry their SHA-256 (cwformer-worker.js PIN), a new pin is a new URL.
const HARD_EXTRA = ['cw/deepcw-worker.js', 'cw/deepcw-v4-narrow.bin', 'cw/cwformer-worker.js',
  'cwformer/receiver.mjs', 'cwformer/vendor/ort.wasm.min.mjs', 'cwformer/vendor/ort-wasm-simd-threaded.mjs',
  'drtty/deeprtty-worker.js',
  'drtty/deeprtty.bin', 'js8/js8-jsc.bin', 'jtty/jtty-modem.js', 'jtty/jtty-codec.js',
  'ohf/ohf-modem.js', 'ohf/ohf-core.js', 'ohf/ohf-phy.js', 'ohf/ohf-demod.js', 'ohf/ohf-deep.js',
  'neteq/player-worklet.js', 'rx.html', 'rx.js', 'rx-dsp.js', 'rx-worklet.js'];
const hardReload = () => window.skHardReload(HARD_EXTRA);
function newVersion(d) {
  if (!d || !d.build) return;
  if (!newver.build) { newver.build = d.build; return; }
  if (d.build === newver.build) { $('#newver').hidden = true; return; }
  const why = newVersionBusy();
  if (!why) { hardReload(); return; }
  $('#newver-text').textContent = `IonoSpotter now runs v${d.version} — this page is the earlier one. ` +
    (why === 'dirty' ? 'Reloading drops the unsaved changes in Settings.'
      : why === 'listen' ? 'It reloads by itself once you stop listening.'
        : 'It reloads by itself once you are done.');
  $('#newver').hidden = false;
}
on('#newver-go', 'click', () => hardReload());

async function checkRollback(d) {
  const box = $('#rollback');
  if (d.streaming || d.uptime_s < 60) { box.hidden = true; return; }
  if (Date.now() - rbChecked < 15000) return;
  rbChecked = Date.now();
  try {
    const c = await getJSON('api/config');
    const b = c.backups[0];
    if (!b || b.time < c.started - 120) { box.hidden = true; return; }
    box.hidden = false;
    box.innerHTML = `The radio has not streamed since this start, right after the config was changed. ` +
      (c.may_change ? `<button type="button" class="small" id="rb-go">Restore the previous config</button> (${esc(b.name)})`
                    : `The previous config is ${esc(b.name)} — restore it under Settings from an allowed address.`);
    const go = $('#rb-go');
    if (go) go.addEventListener('click', () => restore(b.name));
  } catch (e) { /* the next poll tries again */ }
}

// ---- waterfall -------------------------------------------------------------------
// waterfall.js loads after this file (deferred): reach it when the tab opens.
tabs.waterfall = {
  // from the top: the page may come scrolled down (the DX cluster's speaker),
  // and the waterfall takes its height from where it starts on the screen
  enter() { scrollTo(0, 0); if (typeof Wf !== 'undefined') Wf.enter(); else setTimeout(() => tab === 'waterfall' && Wf.enter(), 300); },
  leave() { if (typeof Wf !== 'undefined') Wf.leave(); },
};
// the DX cluster's speaker: the waterfall, listening to that spot
window.addEventListener('sk-listen', (e) => {
  if (typeof Wf === 'undefined') return;
  show('waterfall');
  Wf.listen(e.detail.band, e.detail.hz, e.detail.mode);
});
// ---- the link to another web application (link.js, docs/LINK.md) ----------------
// a frequency an application asks to see: the waterfall there, listening
function linkTune(hz, mode) {
  if (typeof Wf === 'undefined' || !status) return 'the page is not ready yet';
  const b = (status.bands || []).find((x) => x.centre_hz && x.ksps && Math.abs(hz - x.centre_hz) < x.ksps * 500);
  if (!b) return 'not in a band this spotter receives';
  show('waterfall');
  Wf.listen(b.band, hz, mode);
  return '';
}
function linkShow() {
  const s = IonoLink.state(), a = $('#link-app'), st = $('#link-state');
  let host = '';
  try { host = s.app ? new URL(s.app).host : ''; } catch (e) { /* the server checked it */ }
  a.hidden = !host;
  if (host) {
    a.innerHTML = `<span class="mut">app</span> ${esc(host)}${s.peers.length ? ' <span class="mut">· linked</span>' : ''}`;
  }
  if (st) {                                           // Settings → Spots out → Link (a manager's page only)
    st.textContent = !s.on ? 'Now: off.'
      : `Now, in this window: ${s.peers.length ? `linked with ${s.peers.map((p) => (p.app ? `${p.app} (${p.origin})` : p.origin)).join(', ')}` : 'no application has said hello'}`
        + `${s.refused.length ? `; not listed and not answered: ${s.refused.join(', ')}` : ''}.`;
  }
}
window.addEventListener('DOMContentLoaded', () => {
  if (typeof IonoLink === 'undefined') return;
  IonoLink.start({ role: 'page', tune: linkTune, change: linkShow });
  $('#link-app').addEventListener('click', (e) => {
    e.preventDefault();
    const s = IonoLink.state();
    if (s.app) IonoLink.opened(window.open(s.app, 'ionospotter-app'));   // no noopener: the two windows must reach each other
  });
});
// The map in an application's frame (linkmap.html) shows what this page's map
// does. A frame of another site cannot read this browser's choices, so a
// signed-in manager's page keeps them on the server: at a change, and once
// where there are none yet. Not the watched calls: every visitor could read them.
let linkViewT = 0, linkViewLast = '';
function linkView(first) {
  clearTimeout(linkViewT);
  linkViewT = setTimeout(async () => {
    if (!mgrState || !mgrState.in || typeof IonoLink === 'undefined' || !IonoLink.state().on) return;
    try {
      const get = (k) => localStorage.getItem(k) || '{}';
      const v = JSON.stringify({ skmap: get('skmap'), skdxc: get('skdxc'), skvoa: get('skvoa') });
      if (v === linkViewLast) return;
      if (first && (await getJSON('api/link/view')).skdxc) return;
      const r = await fetch('api/link/view', { method: 'POST', body: v, headers: { 'Content-Type': 'application/json' } });
      if (r.ok) linkViewLast = v;
    } catch (e) { /* the next change tries again */ }
  }, first ? 5000 : 1500);
}
window.addEventListener('sk-filter', () => linkView());
window.addEventListener('sk-view', () => linkView());
linkView(true);
window.addEventListener('sk-spot', (e) => { if (typeof IonoLink !== 'undefined') IonoLink.click(e.detail); });
// a hidden window watches nothing: the skimmer stops computing for it
document.addEventListener('visibilitychange', () => {
  if (tab !== 'waterfall' || typeof Wf === 'undefined') return;
  if (document.hidden) Wf.leave(); else Wf.enter();
});

// ---- log: the last part of Settings (showPane), under no Save -----------------------
// the cluster: a worker's log at its hub (LOG lines, /api/log?worker=)
let logWorker = '';
function logSources() {
  const names = status && status.hub ? status.hub.workers.map((w) => w.name) : [];
  if (logWorker && !names.includes(logWorker)) names.push(logWorker);
  const box = $('#log-src');
  box.hidden = !names.length;
  if (!names.length) return;
  box.innerHTML = 'log of <span class="seg">' + ['', ...names].map((n) =>
    `<button type="button" data-w="${esc(n)}" class="${n === logWorker ? 'on' : ''}">${n ? esc(n) : 'this PC'}</button>`).join('') +
    '</span> <span class="mut">a worker sends its log here every 10 s; its warnings also show in this PC\'s, under its name</span>';
}
async function logRefresh() {
  logSources();
  const lines = await getJSON(logWorker ? `api/log?worker=${encodeURIComponent(logWorker)}` : 'api/log');
  const el = $('#log');
  const atEnd = el.scrollTop + el.clientHeight >= el.scrollHeight - 8;
  el.innerHTML = lines.map((l) =>
    `<span class="${esc(l.level)}">${esc(l.t)} ${esc(l.text)}</span>`).join('\n');
  if (atEnd) el.scrollTop = el.scrollHeight;
  if (Date.now() - visitorsAt > 15000) { visitorsAt = Date.now(); renderVisitors(await getJSON('api/visitors')); }
}
let visitorsAt = 0;
document.addEventListener('click', (e) => {
  const b = e.target.closest('#log-src button[data-w]');
  const a = e.target.closest('a.wlog[data-worker]');
  if (!b && !a) return;
  e.preventDefault();
  logWorker = b ? b.dataset.w : a.dataset.worker;
  if (tab !== 'settings') show('settings');
  showPane('log');
});
// the visitors' log for the managers: who is here now, the last visits, the refusals
function renderVisitors(v) {
  $('#visitors-box').hidden = !!v.off;
  if (v.off) return;
  const t = (s) => esc(String(s || '').replace('T', ' ').replace('Z', ''));
  const freqs = (f) => esc(f || '').replace(/,/g, ', ').replace(/=(\d+)/g, ' $1 s');
  const dur = (s) => { s = Number(s) || 0; return s >= 3600 ? `${Math.floor(s / 3600)} h ${Math.floor(s / 60) % 60} min` : s >= 60 ? `${Math.floor(s / 60)} min ${s % 60} s` : `${s} s`; };
  const addr = (r) => `${esc(r.addr)}${r.fwd ? ` <span class="mut">for ${esc(r.fwd)}</span>` : ''}`;
  $('#visitors').innerHTML = '<tr><th class="l">start UTC</th><th>call</th><th>time</th><th class="l">address</th><th class="l">watched on the waterfall (10 s or more)</th></tr>' +
    (v.open || []).map((r) => `<tr class="ok"><td class="l">${t(r.start)} <b>now</b></td><td>${esc(r.call)}</td><td>${dur(r.secs)}</td><td class="l">${addr(r)}</td><td class="l">${freqs(r.freqs)}</td></tr>`).join('') +
    (v.visits || []).map((r) => `<tr><td class="l">${t(r.start)}</td><td>${esc(r.call)}</td><td>${dur(r.secs)}</td><td class="l">${addr(r)}</td><td class="l">${freqs(r.freqs)}</td></tr>`).join('') +
    (!(v.open || []).length && !(v.visits || []).length ? '<tr><td colspan="5" class="mut">no visitor yet</td></tr>' : '');
  $('#visitors-top').innerHTML = visTopRows(v);
  $('#visitors-failed').innerHTML = '<tr><th class="l">time UTC</th><th class="l">address</th><th class="l">typed</th><th class="l">why</th></tr>' +
    (v.failed || []).map((r) => `<tr><td class="l">${t(r.time)}</td><td class="l">${addr(r)}</td><td class="l">${esc(r.typed)}</td><td class="l">${esc(r.why)}</td></tr>`).join('') +
    (!(v.failed || []).length ? '<tr><td colspan="4" class="mut">none</td></tr>' : '');
}

// The tables at the foot of Statistics start folded; one opened stays open
// in this browser (localStorage).
(() => {
  let open = [];
  try { open = JSON.parse(localStorage.getItem('ionospotter-open') || '[]'); } catch (e) { /* private */ }
  for (const d of document.querySelectorAll('details.keep')) {
    if (open.includes(d.id)) d.open = true;
    d.addEventListener('toggle', () => {
      open = open.filter((x) => x !== d.id).concat(d.open ? [d.id] : []);
      try { localStorage.setItem('ionospotter-open', JSON.stringify(open)); } catch (e) { /* private */ }
    });
  }
})();

// ---- a window refused ([access], Dan 2026-12-04) ---------------------------------
// One window an address, so many visitors in all, so long a visit: a window
// turned away sees why over the page's picture, with the way to an
// IonoSpotter of one's own. Refused as full or as a second window it tries
// again every 15 s by itself; a visit whose time is up comes back on a click
// (as a new window). Once it has its seat again, the card goes.
const access = { on: false, why: '', next: 0 };
function accessShow(j) {
  const was = access.on;
  access.on = true;
  access.why = j.why;
  access.next = j.why === 'time' ? Infinity : Date.now() + 15000;
  const mins = (m) => `${m} minute${m === 1 ? '' : 's'}`;
  const head = { ip: 'This page is already open from your address',
    full: 'All places are taken', time: 'Your visit has ended' }[j.why] || 'Not now';
  const why = {
    ip: `Each address may have ${j.per_ip === 1 ? 'one window' : `${j.per_ip} windows`} of this page open at a time —
      the web page or its waterfall stream. Close the other window or tab, and this one comes in by itself.`,
    full: `${j.users} visitors are watching right now, as many as this spotter takes.` +
      (j.busy_min ? ` While every place is taken, a visit lasts at most ${mins(j.busy_min)} — the oldest goes first,
      so a place frees soon.` : ''),
    time: (j.max_min ? `A visit here lasts at most ${mins(j.max_min)}` : 'A visit here is short while the spotter is full') +
      (j.busy_min && j.users ? ` (${mins(j.busy_min)} while every place is taken and someone waits)` : '') +
      ', so that others get their turn too.',
  }[j.why] || '';
  $('#access-head').textContent = head;
  $('#access-why').textContent = why;
  $('#access-retry').textContent = j.why === 'time' ? '' : 'This page tries again every 15 seconds.';
  $('#access-back').hidden = j.why !== 'time';
  $('#access').hidden = false;
  if (!was && typeof Wf !== 'undefined' && tab === 'waterfall') Wf.leave();
}
function accessHide() {
  if (!access.on) return;
  access.on = false;
  $('#access').hidden = true;
  if (tab === 'waterfall' && typeof Wf !== 'undefined') Wf.enter();
}
on('#access-back', 'click', () => {             // a new window: a new seat, if one is free
  seat.fresh();
  access.next = 0;
  poll();
});

// ---- each band's conditions by its own history (Dan, 2026-12-07; prop.h) ----------
// The ladder's "cond." column: the band's last closed opening as five
// segments in its category's colour (status.json bands[].prop); a click opens
// the palette — the openings of 60 days as dots, their 7-opening mean as a
// line (the trend), and the last one mode by mode against its usual. The
// index (idx) is the band's score (raw: its modes' ranks against their own
// openings, averaged) ranked once more among every band's of 30 days, so the
// categories are fifths (Dan, 2026-12-22; prop.c pool_fill).
const PROP_CAT = ['', 'poor', 'below usual', 'usual', 'good', 'excellent'];
const PROP_FIFTH = ['', 'the worst fifth', 'the second worst fifth', 'the middle fifth', 'the second best fifth', 'the best fifth'];
const propHm = (t) => new Date(t * 1000).toISOString().slice(11, 16);
const propDay = (t) => new Date(t * 1000).toISOString().slice(5, 10);
function propCell(band, p) {
  if (!p) return '<td class="pc"></td>';
  const learning = p.idx == null;
  const segs = [1, 2, 3, 4, 5].map((k) => `<i class="${!learning && k <= p.cat ? `on c${p.cat}` : ''}"></i>`).join('');
  const tip = learning
    ? `${band}: learning — ${p.n < 5 ? `${p.n} of 5 openings known so far` : `${p.n} openings known, the next one is the first judged`}. Its ${p.night ? 'night' : 'day'} opening closes at ${propHm(p.next)} UTC.`
    : `${band}, the opening that closed ${propDay(p.t)} ${propHm(p.t)} UTC: ${PROP_CAT[p.cat]} — ${PROP_FIFTH[p.cat]} of all bands' openings in 30 days, ` +
      `each against its own band's usual (${Math.round(p.idx)} of 100)` +
      `${p.partial ? ' — partial: decoded for less than 60 % of it' : ''}${p.contest ? ' — a contest: ranked by SNR and distance' : ''}. ` +
      `The next closes at ${propHm(p.next)} UTC. Click: the trend.`;
  return `<td class="pc"><button type="button" class="pc-bar${p.partial ? ' part' : ''}${learning ? ' learn' : ''}" data-prop="${esc(band)}" ` +
    `title="${esc(tip)}" aria-label="${esc(tip)}">${learning ? '<small>…</small>' : segs}</button></td>`;
}
async function propOpen(band) {
  const dlg = $('#prop-pal');
  $('#prop-title').textContent = `${band} — conditions`;
  $('#prop-body').innerHTML = '<p class="mut">loading…</p>';
  if (!dlg.open) dlg.showModal();
  let d;
  try { d = await getJSON(`api/prop?band=${encodeURIComponent(band)}&days=60`); } catch (e) {
    $('#prop-body').innerHTML = `<p class="bad">${esc(e.message)}</p>`;
    return;
  }
  $('#prop-body').innerHTML = propChart(d) + propTable(d);
}
on('#prop-close', 'click', () => $('#prop-pal').close());
function propChart(d) {
  const s = d.sessions || [], W = 600, H = 200, l = 30, r = 78, t = 18, b = 22, pw = W - l - r, ph = H - t - b;
  const full = s.filter((x) => x.idx != null);
  // the time fits the openings too: from the first one judged (a day before)
  // to now, a week at least, the 60 days asked at most
  const t1 = Math.max(Date.now() / 1000, ...s.map((x) => x.t));
  const t0 = Math.max(t1 - 60 * 86400, Math.min(t1 - 7 * 86400, ...full.map((x) => x.t - 86400)));
  // the trend: the mean of the last 7 full openings at each one
  const ok = full.filter((x) => !x.partial);
  const ma = ok.map((x, i) => { const w = ok.slice(Math.max(0, i - 6), i + 1); return [x.t, w.reduce((a, v) => a + v.idx, 0) / w.length]; });
  // the scale fits the openings shown (Dan, 2026-12-22: "graf zabírá sotva 40 %
  // rozsahu"): a mean of several ranks stays near 50 by itself, so 0–100 left
  // most of the chart empty. Whole tens, 40–60 (the usual) always in it.
  const vs = [...full.map((x) => x.idx), ...ma.map(([, v]) => v)];
  const lo = vs.length ? Math.max(0, Math.min(40, Math.floor((Math.min(...vs) - 4) / 10) * 10)) : 0;
  const hi = vs.length ? Math.min(100, Math.max(60, Math.ceil((Math.max(...vs) + 4) / 10) * 10)) : 100;
  const X = (v) => l + ((v - t0) / (t1 - t0)) * pw, Y = (v) => t + ph - ((v - lo) / (hi - lo)) * ph;
  // the five categories' zones, cut to the scale, each named at the right
  const zones = [[0, 20, 1], [20, 40, 2], [40, 60, 3], [60, 80, 4], [80, 100, 5]].filter(([a, z]) => z > lo && a < hi).map(([a, z, c]) => {
    const ya = Y(Math.max(a, lo)), yz = Y(Math.min(z, hi));
    return `<rect class="pcg c${c}" x="${l}" y="${yz}" width="${pw}" height="${ya - yz}"/>` +
      (ya - yz >= 12 ? `<text class="pcz c${c}" x="${l + pw + 6}" y="${((ya + yz) / 2 + 4).toFixed(1)}">${PROP_CAT[c]}</text>` : '');
  }).join('');
  const step = hi - lo > 60 ? 20 : 10, grid = [];
  for (let v = lo; v <= hi; v += step) {
    grid.push(`<line class="pcy${v === 50 ? ' mid' : ''}" x1="${l}" x2="${l + pw}" y1="${Y(v)}" y2="${Y(v)}"/>` +
      `<text x="${l - 4}" y="${Y(v) + 4}" text-anchor="end">${v}</text>`);
  }
  const days = [], dstep = [1, 2, 7].find((k) => (k * 86400 * pw) / (t1 - t0) >= 38) || 14;
  for (let x = Math.ceil(t0 / (dstep * 86400)) * dstep * 86400; x <= t1; x += dstep * 86400) {
    days.push(`<line class="pcx" x1="${X(x)}" x2="${X(x)}" y1="${t}" y2="${t + ph}"/><text x="${X(x)}" y="${H - 6}" text-anchor="middle">${propDay(x)}</text>`);
  }
  const line = ma.length > 1 ? `<path class="pcl" d="${ma.map(([x, v], i) => `${i ? 'L' : 'M'}${X(x).toFixed(1)},${Y(v).toFixed(1)}`).join('')}"/>` : '';
  const dots = full.map((x) => `<circle class="pcd${x.partial ? ' part' : ''}${x.contest ? ' cont' : ''}" cx="${X(x.t).toFixed(1)}" cy="${Y(x.idx).toFixed(1)}" r="3.5">` +
    `<title>${propDay(x.t)} ${propHm(x.t)} UTC: ${Math.round(x.idx)} — ${PROP_CAT[catOf(x.idx)]}${x.partial ? ' (partial)' : ''}${x.contest ? ' (a contest)' : ''}` +
    `${x.raw != null ? `; its score against its own openings ${Math.round(x.raw)}` : ''}</title></circle>`).join('');
  // in words: the line through the openings of the range (its change a
  // month), and the mean of the last 7
  const m = (a) => (a.length ? a.reduce((x, v) => x + v.idx, 0) / a.length : null);
  const now7 = m(ok.slice(-7));
  let perMonth = null;
  if (ok.length >= 10) {
    const mx = ok.reduce((a, v) => a + v.t, 0) / ok.length, my = m(ok);
    const sxy = ok.reduce((a, v) => a + (v.t - mx) * (v.idx - my), 0), sxx = ok.reduce((a, v) => a + (v.t - mx) ** 2, 0);
    perMonth = sxx ? (sxy / sxx) * 30 * 86400 : 0;
  }
  const sg = (v) => `${v >= 0 ? '+' : '−'}${Math.abs(Math.round(v))}`;
  // what the next opening is judged against: its full openings so far, 30 at most
  const known = s.filter((x) => !x.partial).length;
  const trend = now7 == null ? (known < 5 ? `learning: ${known} of 5 openings known` : `learning: ${known} openings known — the next one is the first judged`)
    : perMonth == null ? `the last openings: ${PROP_CAT[catOf(now7)]} on average (${Math.round(now7)})`
    : `${perMonth >= 6 ? 'improving' : perMonth <= -6 ? 'getting worse' : 'steady'}: ${sg(perMonth)} a month over ${ok.length} openings` +
      ` — the last 7 at ${Math.round(now7)}, ${PROP_CAT[catOf(now7)]}`;
  const last = s.length ? s[s.length - 1].t : d.next, full30 = propDay(last + (30 - known) * 86400);
  const against = known >= 30 ? 'Judged against its last 30 full openings.'
    : known < 5 ? `An opening is judged once 5 full ones are known, steadily once 30 are (about ${full30}).`
    : `Judged against its first ${known} full openings so far — steadier with each one, all 30 from about ${full30}.`;
  return `<p class="pc-trend"><b>${esc(trend)}</b><br><span class="mut">${d.night ? 'A night band: an opening ends an hour after sunrise' : 'A day band: an opening ends an hour after sunset'}` +
    ` — the next at ${propHm(d.next)} UTC. ${esc(against)}</span></p>` +
    `<svg class="pc-chart" viewBox="0 0 ${W} ${H}" role="img" aria-label="${esc(trend)}">${zones}${days.join('')}${grid.join('')}` +
    `<text x="${l - 4}" y="${t - 7}" text-anchor="end">index</text>${line}${dots}</svg>` +
    '<p class="pc-key mut"><span><i class="pk-dot"></i> an opening</span> <span><i class="pk-dot part"></i> partial</span> <span><i class="pk-dot cont"></i> a contest</span> <span><i class="pk-line"></i> the trend (mean of 7)</span></p>' +
    '<p class="pc-how mut">The index: each mode the band decodes is ranked against its own last 30 openings — the stations heard, their SNR, ' +
    'the distance, the countries and the share of minutes with a spot — and the modes are averaged into the band\'s score, each by the stations ' +
    'it usually hears there (one or two hardly count, from about a hundred alike: its weight in the table). The NCDXF beacons take part as one more mode: always there with the ' +
    'same power, whether anybody calls or not, so each one heard weighs as ten stations, and each is ranked against its own past. That score is then placed among ' +
    'the scores of all bands in the 30 days before it. 0 worse than all of them, 100 better than all: the five zones are fifths, ' +
    `<i>poor</i> the worst fifth of the openings, <i>excellent</i> the best${vs.length && hi - lo < 100 ? ` (the scale fits the openings shown, ${lo}–${hi})` : ''}.</p>`;
}
const catOf = (v) => (v == null ? 0 : v < 20 ? 1 : v < 40 ? 2 : v < 60 ? 3 : v < 80 ? 4 : 5);
function propTable(d) {
  const s = d.sessions || [], last = s[s.length - 1], ty = d.typical || {}, now = (d.now && d.now) || {};
  const modes = [...new Set([...Object.keys((last && last.modes) || {}), ...Object.keys(ty), ...Object.keys(now)])];
  if (!modes.length) return '<p class="mut">No spots counted on this band yet.</p>';
  const f = (v, k) => (v == null ? '–' : fmt(v, k));
  const pctA = (m) => (m && m.on ? `${Math.round((100 * m.act) / m.on)} %` : '–');
  // each mode's part of the band's score (prop.c band_score): its weight by
  // the stations it usually hears, over the modes that counted — the full
  // ones when there are any; none weighing anything = alike
  const lm = (last && last.modes) || {}, scored = Object.keys(lm).filter((k) => lm[k].raw != null);
  const anyFull = scored.some((k) => !lm[k].partial), counted = scored.filter((k) => !anyFull || !lm[k].partial);
  const sw = counted.reduce((a, k) => a + (lm[k].w || 0), 0);
  const part = (k) => (!counted.includes(k) ? '–' : `${Math.round((100 * (sw > 0 ? lm[k].w || 0 : 1)) / (sw > 0 ? sw : counted.length))} %`);
  const rows = modes.map((k) => {
    const m = last && last.modes ? last.modes[k] : null, u = ty[k], n = now[k];
    return `<tr><td class="l"${k === 'NCDXF' ? ' title="the NCDXF beacons: each ranked against its own last 30 openings here, the middle one of these ranks is the index. Calls: the beacons heard in four turns or more; SNR and km: theirs; active: the share of all their turns that were heard"' : ''}><b>${k}</b></td><td>${m && m.idx != null ? `<span class="pc-n c${catOf(m.idx)}">${Math.round(m.idx)}</span>` : '–'}</td>` +
      `<td class="mut">${part(k)}</td>` +
      `<td>${f(m && m.calls)} <small class="mut">${u ? f(u.calls) : ''}</small></td>` +
      `<td>${f(m && m.snr, 1)} <small class="mut">${u ? f(u.snr, 1) : ''}</small></td>` +
      `<td>${f(m && m.km)} <small class="mut">${u ? f(u.km) : ''}</small></td>` +
      `<td>${k === 'NCDXF' ? '–' : `${f(m && m.dxcc)} <small class="mut">${u ? f(u.dxcc) : ''}</small>`}</td>` +
      `<td>${pctA(m)} <small class="mut">${u && u.act != null ? `${Math.round(u.act * 100)} %` : ''}</small></td>` +
      `<td class="mut">${n ? `${fmt(n.calls)} ${k === 'NCDXF' ? 'beacons' : 'calls'}` : '–'}</td></tr>`;
  }).join('');
  return `<h4 class="pc-h4">The last opening${last ? `, closed ${propDay(last.t)} ${propHm(last.t)} UTC` : ''} <small class="mut">— in grey the usual (the median of its last full openings)</small></h4>` +
    '<div class="tbl"><table class="pc-tab"><tr><th class="l">mode</th><th title="its ranks against its own last 30 openings, placed among the same mode\'s on all bands in 30 days: 0–100, the colours fifths">index</th>' +
    '<th title="its part of the band\'s score: by the stations it usually hears here, n / (n + 20) — a mode heard by one or two stations hardly counts, the well-heard ones about alike">weight</th><th title="stations heard">calls</th>' +
    '<th title="the median of the stations\' mean SNR (those heard twice)">SNR dB</th><th title="the median distance of their DXCCs">km</th><th>DXCC</th>' +
    '<th title="the share of the minutes it decoded that had a spot">active</th><th title="the opening running now, so far">now</th></tr>' + rows + '</table></div>';
}

// ---- the loop --------------------------------------------------------------------
async function poll() {
  if (visitor.need) return;                     // nothing until the visitor signs in
  if (access.on && Date.now() < access.next) return;
  try {
    await tabs.status.refresh();
    newVersion(status);
    accessHide();
    offline.fails = 0;
    offlineShow(status.offline || null);
    checkRollback(status);
    panoSync();
    coachSync(true);
    if (tab === 'settings') wkRefresh();
    if (tab !== 'status' && tabs[tab] && tabs[tab].refresh) await tabs[tab].refresh();
  } catch (e) {
    if (visitor.need || access.on) return;
    $('#radio .dot').className = 'dot bad';
    $('#radio-text').textContent = `no answer from IonoSpotter (${e.message})`;
    $('#radio').title = '';
    // three polls (6 s) without an answer, and no restart the page asked for
    if (++offline.fails >= 3 && $('#overlay').hidden) {
      offlineShow({ why: 'down', since: offline.lastSeen || Date.now() / 1000 });
    }
  }
}

// ---- three tips for a newcomer, each at its place (Dan, 2026-12-04, -05, -06) -----
// The first time this browser sees the page: the eye filters, the speaker
// listens — until 2026-12-05 a dialog over the page, which fought the page's
// picture and the manager's dialog for the first seconds. Now a small callout
// at the thing itself (the first band's eye, then the first speaker of the DX
// cluster), one at a time, and only once the page is calm: on Status, signed
// in, the picture folded, no dialog, card or tour over it — two polls in a
// row. "Got it" goes to the next tip, × ends them; using the eye or the
// speaker ends its tip too. The third (2026-12-06): the age buttons over the
// map — 5 min shows who is on the air now. Once a browser: localStorage
// skhints = the keys read, comma-separated; "1" (both of the first two read,
// the old dialog's "seen" too) still means eye + spk, so a returning
// visitor gets only the new tip.
const SPK_SVG = SkTheme.icon('sound');
const COACH = [
  { key: 'eye', ico: () => EYE_ON, anchor: () => document.querySelector('#ladder td.eye button'),
    html: '<b>The eye filters.</b> Click an eye beside a mode, a band or a continent: <i>OFF</i> leaves it out, <i>ONLY</i> keeps ' +
      'it alone, <i>ALL</i> brings everything back. The map, the bands, the heat map and the DX cluster all follow one filter.' },
  { key: 'spk', ico: () => SPK_SVG, anchor: () => document.querySelector('#dxc .dxc-play'),
    html: '<b>The speaker listens.</b> The speaker beside a spot opens the waterfall and plays that spot\'s frequency — CW and ' +
      'RTTY are decoded in the browser too.' },
  { key: 'age', ico: () => '<svg viewBox="0 0 20 20" aria-hidden="true"><circle cx="10" cy="10" r="7" stroke="currentColor" stroke-width="1.6" fill="none"/><path d="M10 6v4.4l2.8 1.8" stroke="currentColor" stroke-width="1.6" fill="none" stroke-linecap="round"/></svg>',
    anchor: () => document.querySelector('#map-age button[data-age="5"]'),
    html: '<b>5 minutes: who is on the air now.</b> The page shows the spots of the last 30 minutes; <i>5</i> keeps only ' +
      'the newest — the map, the bands, the heat map and the DX cluster with it. 10, 15 and 30 widen it again.' },
];
const coach = { done: { eye: true, spk: true, age: true }, el: null, ring: null, key: '', calm: 0, timer: 0 };
try {
  const v = localStorage.getItem('skhints') || '';
  const read = new Set(v === '1' ? ['eye', 'spk'] : v.split(',').filter(Boolean));
  coach.done = Object.fromEntries(COACH.map((c) => [c.key, read.has(c.key)]));
} catch (e) { /* a private window: no tips, they would come back at every look */ }
function coachSave() {
  const read = COACH.filter((c) => coach.done[c.key]).map((c) => c.key).join(',');
  try { localStorage.setItem('skhints', read); } catch (e) { /* private */ }
}
// nothing else asks for the visitor's eyes now
function coachCalm() {
  if (visitor.need || access.on || tab !== 'status') return false;
  for (const id of ['#signin', '#offline', '#access', '#overlay']) { const x = $(id); if (x && !x.hidden) return false; }
  const bn = $('#banner');
  if (bn && !bn.hidden) return false;                 // the page's picture first: it folds by itself
  const pa = $('#pano-ask');
  if (pa && !pa.hidden) return false;                 // one thing at a time
  return !document.querySelector('dialog[open]') && !document.body.classList.contains('touring');
}
function coachHide() {
  clearInterval(coach.timer);
  coach.timer = 0;
  if (coach.el) { coach.el.remove(); coach.ring.remove(); coach.el = coach.ring = null; }
  coach.key = '';
}
// read: "Got it" — the next tip at once; else (the eye or the speaker was
// used) the next one waits for the page to be calm again
function coachDone(key, read) {
  if (key === '*') { for (const c of COACH) coach.done[c.key] = true; }
  else if (coach.done[key]) return;
  else coach.done[key] = true;
  coachSave();
  if (coach.el && (key === '*' || coach.key === key)) coachHide();
  if (!read) coach.calm = 0;
  coachSync(false);
}
// the callout under its anchor, its arrow at the anchor's middle; the ring
// around the anchor — in the page (they scroll with it, under the top bar)
function coachPlace(a) {
  const r = a.getBoundingClientRect(), el = coach.el, w = el.offsetWidth;
  const cx = r.left + r.width / 2 + scrollX;
  const left = Math.max(8, Math.min(document.documentElement.clientWidth + scrollX - w - 8, cx - 30));
  el.style.left = `${Math.round(left)}px`;
  el.style.top = `${Math.round(r.bottom + scrollY + 11)}px`;
  el.style.setProperty('--arrow', `${Math.round(Math.max(12, Math.min(w - 12, cx - left)))}px`);
  const d = Math.max(r.width, r.height) + 10;
  coach.ring.style.width = coach.ring.style.height = `${Math.round(d)}px`;
  coach.ring.style.left = `${Math.round(cx - d / 2)}px`;
  coach.ring.style.top = `${Math.round(r.top + r.height / 2 + scrollY - d / 2)}px`;
}
// fromPoll: the 2-s loop's call — it counts the calm polls; the others
// (the timer, a tip read) only follow what is there
function coachSync(fromPoll) {
  const todo = COACH.filter((c) => !coach.done[c.key]);
  if (!todo.length) { coachHide(); return; }
  if (!coachCalm()) { coach.calm = 0; coachHide(); return; }
  if (fromPoll) coach.calm++;
  if (coach.calm < 2) return;
  const c = todo[0], a = c.anchor();
  if (!a || !a.getClientRects().length) { coachHide(); return; }      // no band, no spot yet
  if (coach.key !== c.key) {
    coachHide();
    const n = COACH.indexOf(c) + 1, last = todo.length === 1;
    coach.ring = document.createElement('div');
    coach.ring.className = 'coach-ring';
    coach.el = document.createElement('div');
    coach.el.className = 'coach';
    coach.el.setAttribute('role', 'note');
    coach.el.innerHTML = `<span class="coach-ico">${c.ico()}</span><div class="coach-txt"><div>${c.html}</div>` +
      `<div class="coach-btns"><span class="mut">tip ${n} of ${COACH.length}</span>` +
      (last && typeof Tour !== 'undefined' ? '<button type="button" data-coach="tour">The guided tour</button>' : '') +
      `<button type="button" class="primary" data-coach="ok">Got it</button></div></div>` +
      '<button type="button" class="coach-x" data-coach="x" title="no more tips" aria-label="no more tips">' + SkTheme.icon('close') + '</button>';
    coach.el.addEventListener('click', (e) => {
      const b = e.target.closest('button[data-coach]');
      if (!b) return;
      const what = b.dataset.coach;
      coachDone(what === 'ok' ? c.key : '*', true);
      if (what === 'tour' && typeof Tour !== 'undefined') Tour.start('status');
    });
    document.body.append(coach.ring, coach.el);
    coach.key = c.key;
    // the ladder is drawn anew with every status, the page's parts move
    // (the picture rolls up, the line between is dragged): keep to the anchor
    coach.timer = setInterval(() => coachSync(false), 300);
    coachPlace(a);
    coachReveal(a);
    return;
  }
  coachPlace(a);
}
// a phone or a tablet shows a part of the page: a tip under the ladder or
// the DX cluster opened below the screen's edge, where nobody looked (Dan,
// 2026-12-06) — bring the anchor and its callout into what the screen shows
// (the visual viewport: pinch-zoomed too), once, as the tip appears
function coachReveal(a) {
  const vv = window.visualViewport;
  const vt = vv ? vv.offsetTop : 0, vh = vv ? vv.height : innerHeight;
  const vl = vv ? vv.offsetLeft : 0, vw = vv ? vv.width : innerWidth;
  const ra = a.getBoundingClientRect(), rc = coach.el.getBoundingClientRect();
  const bar = document.querySelector('header');
  const top = vt + (bar && getComputedStyle(bar).position.match(/sticky|fixed/) ? bar.getBoundingClientRect().height : 0);
  if (ra.top - 8 >= top && rc.bottom + 8 <= vt + vh && rc.left >= vl && rc.right <= vl + vw) return;
  const calm = matchMedia('(prefers-reduced-motion: reduce)').matches;
  coach.el.scrollIntoView({ block: 'center', inline: 'nearest', behavior: calm ? 'auto' : 'smooth' });
}
window.addEventListener('sk-listen', () => coachDone('spk'));        // the speaker's tip: the speaker is found
window.addEventListener('resize', () => { if (coach.el) coachSync(false); });

// ---- the receiver offline (Dan, 2026-12-01) --------------------------------------
// The radio does not stream (status.json "offline": why and since when — the
// skimmer keeps trying every minute), or the skimmer itself does not answer:
// over the page's picture a card with the logo says so, why, and sorry. A
// start's first search (a few seconds) shows nothing; "show the page anyway"
// hides it until the receiver is back.
const OFFLINE_WHY = {
  busy: 'Its receiver, a Red Pitaya, is in use by another program at the moment, and IonoSpotter never takes it away from it.',
  silent: 'Its receiver, a Red Pitaya, does not answer on the network — it may be switched off, restarting or disconnected.',
  lost: 'The stream from its receiver, a Red Pitaya, was interrupted — the receiver left the network or another program took it.',
  search: 'IonoSpotter is looking for its receiver, a Red Pitaya, on the network.',
  hub: 'The computer that has the receiver does not send this spotter its signal at the moment.',
  down: 'IonoSpotter itself does not answer — the computer it runs on may be restarting, switched off or offline.',
};
// the manager's words for the card ([page] offline_text): status.json's,
// kept in this browser — when the whole spotter is down no status comes
function offlineNote() {
  let t = status && typeof status.offline_text === 'string' ? status.offline_text : null;
  try {
    if (t !== null) localStorage.setItem('skofftxt', t); else t = localStorage.getItem('skofftxt') || '';
  } catch (e) { t = t || ''; }
  const n = $('#offline-note');
  n.textContent = t.replace(/\\n/g, '\n');
  n.hidden = !t.trim();
}
function offlineShow(o) {
  const now = Date.now() / 1000;
  if (!o) {
    offline.lastSeen = now;
    offline.dismissed = false;
    offline.want = false;
    offlineApply();
    return;
  }
  // a start's first search: a few seconds, nothing to apologise for yet
  if (o.why === 'search' && o.since && now - o.since < 20) { offline.want = false; offlineApply(); return; }
  $('#offline-why').textContent = OFFLINE_WHY[o.why] || OFFLINE_WHY.search;
  offlineNote();
  const t = o.since ? new Date(o.since * 1000) : null;
  $('#offline-since').textContent = t ? `Offline since ${t.toISOString().slice(11, 16)} UTC` +
    (t.toISOString().slice(0, 10) !== new Date().toISOString().slice(0, 10) ? ` on ${t.toISOString().slice(0, 10)}` : '') +
    (o.why === 'down' ? '' : ' · IonoSpotter tries again every minute') : '';
  offline.want = true;
  offlineApply();
}
// Settings is where the receiver is put right (an unconfigured spotter is
// offline by nature): the card never covers it (Dan, 2026-12-02)
function offlineApply() {
  $('#offline').hidden = !offline.want || offline.dismissed || tab === 'settings';
}
on('#offline-dismiss', 'click', () => { offline.dismissed = true; $('#offline').hidden = true; });

// a page opened anew starts on Status; a reload (a restart after Save) stays
// on its tab — kept for this browser tab only
let saved = 'status';
try { saved = sessionStorage.getItem('ionospotter-tab') || 'status'; } catch (e) { /* private window */ }
if (saved === 'log') { saved = 'settings'; if ($('#settings')) showPane('log'); }   // a page of its own until v0.22.3
show(document.getElementById(`tab-${saved}`) ? saved : 'status');
// a new spotter (no call yet) opened by a manager: straight to Settings, where
// the setup guide opens by itself (fillSettings) — once a browser tab
// (Dan, 2026-12-02: the first look at an unconfigured spotter is the guide)
if (tab === 'status' && document.getElementById('tab-settings')) {
  let asked = false;
  try { asked = sessionStorage.getItem('ionospotter-newsetup') === '1'; } catch (e) { /* private window */ }
  if (!asked) {
    getJSON('api/config').then((d) => {
      if (!d || !d.may_change || (d.values['feed.call'] || '').trim()) return;
      try { sessionStorage.setItem('ionospotter-newsetup', '1'); } catch (e) { /* private window */ }
      if (tab === 'status') show('settings');
    }).catch(() => {});
  }
}
// ---- sharing on an IonoSpotter Panorama: asked, never assumed (docs/SERVER.md "Asking") ----
// Dan, 2026-12-27: "přimět uživatele sdílet data … ale nedělat jim to za
// zády". The station says whether to ask (GET /api/panorama, pano_ask.c: a
// manager, once; "later" once more after 30 days) and gives the very
// messages that would go; the page asks the Panorama itself nothing.
// Sharing is one decision, the spots and the RX, and it is saved as any
// setting is: Save's list of what changes comes first.
const panoTell = (d) => `<div class="pano-tell">
  <div><h4>What you get</h4><ul>
    <li>A comparison: what only you heard, and what the others heard and you did not.</li>
    <li>Your Status, Statistics and waterfall (and Time signals, if a band decodes them) open to others, with no public address and no port opened here.</li>
    <li>Your spots on one map, in one DX cluster and on one telnet port with every other station's.</li></ul></div>
  <div><h4>What goes out</h4><ul>
    <li>Your call, the first 4 characters of the locator, a name you choose, the version. Once you disconnect, its list shows them as offline, with the date.</li>
    <li>The bands, modes, decoders and extractors as set, and which decode now.</li>
    <li>Every spot of this spotter and its workers, with a digital mode's message. The Panorama keeps them a year unless its manager set another time.</li>
    <li>RX: this page as a visitor from outside sees it, the waterfall and its sound${d && d.users ? `, for ${d.users} at once at most (Settings → Visitors → Access)` : ''}.</li></ul></div>
  </div>
  <p class="mut small">Never: Settings, the log, passwords, the full locator, the messages to the station. This PC's address is
    not shown there; the Panorama's manager sees it, as the owner of any site does.</p>
  <div data-pano-raw></div>`;
// the messages themselves, as the uplink's own code writes them for this station
function panoRaw(d) {
  if (!d || !(d.sample || []).length) return '';
  const spots = d.sample.filter((m) => /^{"t":"spot"/.test(m)).length;
  return `<details class="pano-more"><summary>The messages, as this station ${d.on ? 'sends' : 'would send'} them</summary>
    <pre class="pano-raw">${d.sample.map(esc).join('\n')}</pre>
    <p class="mut small">hello once a connection, band when it changes, state every minute, spot for each one
      ${spots ? `(here the last ${spots === 1 ? 'one' : spots})` : '(none heard yet)'}. The key and the signature are made at the first connection.</p></details>`;
}
function panoFill() {
  for (const el of document.querySelectorAll('[data-pano-tell]')) el.innerHTML = panoTell(pano.d);
  for (const el of document.querySelectorAll('[data-pano-raw]')) el.innerHTML = panoRaw(pano.d);
}
async function panoLoad() {
  try { panoTake(await getJSON('api/panorama')); } catch (e) { /* an older IonoSpotter */ }
}
function panoTake(d) {
  pano.d = d;
  panoFill();
  if (pano.d.ask) {
    $('#pano-ask [data-pano="later"]').hidden = pano.d.last;
    $('#pano-note').textContent = pano.d.last
      ? 'You said later a while ago. This is the last time the page asks; Settings → Spots out turns it on whenever you like.'
      : `Later: the page asks once more in ${pano.d.again_days} days, then never. Settings → Spots out turns it on whenever you like.`;
  }
  panoSync();
}
// Shown once the page is calm, then left there until it is answered: on
// Status alone, never over the offline card or during the tour.
function panoSync() {
  const el = $('#pano-ask');
  if (!el || !pano.d) return;
  if (!pano.shown && pano.d.ask && coachCalm()) pano.shown = true;
  const off = $('#offline');
  el.hidden = !(pano.d.ask && pano.shown && tab === 'status' && !(off && !off.hidden) && !document.body.classList.contains('touring'));
}
async function panoAnswer(answer) {
  const j = await post('api/panorama', new URLSearchParams({ answer }));
  if (pano.d) { pano.d.answer = j.answer; pano.d.ask = false; }
  panoSync();
}
// "Share": the form filled in, then its own Save — the list of changes, the restart
async function panoShare() {
  show('settings');
  if (!cfg.dirty) await tabs.settings.refresh(true);
  const f = (n) => $(`[name="${n}"]`), tick = (n) => { f(n).checked = true; f(n).dispatchEvent(new Event('change', { bubbles: true })); };
  if (!f('server.name').value) f('server.name').value = f('station.locator').value.slice(0, 4).toUpperCase();
  tick('server.enabled');
  tick('server.waterfall');
  setDirty(true);
  showPane('spots');
  $('#settings').requestSubmit();
}
on('#pano-ask', 'click', async (e) => {
  const b = e.target.closest('button[data-pano]');
  if (!b) return;
  try { await (b.dataset.pano === 'yes' ? panoShare() : panoAnswer(b.dataset.pano)); }
  catch (err) { $('#pano-note').textContent = err.message; $('#pano-note').className = 'small bad'; }
});

// ---- the manager (manager.c): an address in [web] settings_from AND the password ----------
async function mgrPost(fields) {
  const r = await fetch('api/manager', { method: 'POST', body: new URLSearchParams(fields), cache: 'no-store',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' } });
  let j = {};
  try { j = await r.json(); } catch (e) { /* none */ }
  return { ok: r.ok, ...j };
}
function mgrDialog(st) {
  const d = $('#mgr');
  $('#mgr-login').hidden = !st.set;
  $('#mgr-setup').hidden = !!st.set;
  if (st.setup_file) $('#mgr-setup-file').textContent = st.setup_file;
  if (!d.open) d.showModal();
  setTimeout(() => (st.set ? $('#mgr-pw') : $('#mgr-code')).focus(), 0);
}
let mgrState = null;
async function mgrCheck() {
  try { mgrState = await getJSON('api/manager'); } catch (e) { return; }   // an old IonoSpotter
  // the button where this address may sign in but has not; with no password yet the
  // dialog opens by itself — nobody can change anything before one is set
  $('#mgr-open').hidden = !(mgrState.may && !mgrState.in);
  if (mgrState.may && !mgrState.in && !mgrState.set) mgrDialog(mgrState);
  if (mgrState.in) panoLoad();
}
on('#mgr-open', 'click', () => { if (mgrState) mgrDialog(mgrState); });
on('#mgr-close', 'click', () => $('#mgr').close());
on('#mgr', 'click', (e) => { if (e.target === e.currentTarget) e.currentTarget.close(); });
on('#mgr-login', 'submit', async (e) => {
  e.preventDefault();
  const err = $('#mgr-login-err');
  const r = await mgrPost({ action: 'login', password: $('#mgr-pw').value });
  $('#mgr-pw').value = '';
  if (!r.ok) { err.hidden = false; err.textContent = r.error || 'not signed in'; return; }
  location.reload();                     // Settings and Log come with the page itself
});
on('#mgr-setup', 'submit', async (e) => {
  e.preventDefault();
  const err = $('#mgr-setup-err'), a = $('#mgr-new').value, b = $('#mgr-new2').value;
  if (a !== b) { err.hidden = false; err.textContent = 'the two passwords differ'; return; }
  const r = await mgrPost({ action: 'set', code: $('#mgr-code').value, password: a });
  if (!r.ok) { err.hidden = false; err.textContent = r.error || 'not set'; return; }
  $('#mgr-new').value = $('#mgr-new2').value = '';
  location.reload();
});
// Settings → Visitors → Manager: never part of the config form (no names, no "unsaved")
on('.mgr-set', 'input', (e) => e.stopPropagation());
on('#mgr-change', 'click', async () => {
  const msg = $('#mgr-chg-msg'), a = $('#mgr-chg').value, b = $('#mgr-chg2').value;
  msg.className = 'small';
  if (a !== b) { msg.classList.add('bad'); msg.textContent = 'the two new passwords differ'; return; }
  const r = await mgrPost({ action: 'set', old: $('#mgr-old').value, password: a });
  $('#mgr-old').value = $('#mgr-chg').value = $('#mgr-chg2').value = '';
  if (!r.ok) { msg.classList.add('bad'); msg.textContent = r.error || 'not changed'; return; }
  msg.textContent = 'changed — other browsers sign in again';
});
on('#mgr-out', 'click', async () => { await mgrPost({ action: 'logout' }); location.reload(); });

bannerLoad();
mgrCheck();
visitorCheck().then(poll);
setInterval(poll, 2000);

// ---- Settings → Receiver → Red Pitaya: the board over SSH (/api/redpitaya, rp_manage.c) ----------
// The state comes from the skimmer (its key, the board, the job running);
// the diagram from the form as edited (the bands' IPs and inputs, the
// layout) and the IPs' state. Every action is a button — nothing on the
// board changes otherwise.
const rp = { d: null, timer: 0 };
const svgEsc = (t) => esc(String(t));
// ---- the board's diagram (Settings → Receiver and → Bands & modes) ----
// Drawn, not written: each antenna in its input's colour, each receiver (or
// SKRS slot) a cell in its band's colour with a stripe of the input it hears,
// a phased band's two cells joined by Φ, then the IPs and who takes them.
const IN_COL = [SkTheme.c('--in1'), SkTheme.c('--in2')];                // IN1, IN2
const antLabel = (k) => (($(`[name="rp.in${k + 1}_name"]`) || {}).value || '').trim() || antName(k);
// Where each band on sits: P1 → two rows of receivers (IP A, IP B), SKRS →
// the 24 slots. A cell: {band, input 1|2, pair: '' | 'ab' | '12', over}; pair
// '' and each: on both antennas, nothing combined (the time signals).
function rxPlan(list) {
  const split = rpSplit();
  if (skrsOn()) {
    const slots = [];
    for (const b of list) {
      const each = timeOnly(b), pair = each ? '' : '12';
      if (b.ip === 'ab' || b.input === 12) slots.push({ band: b.name, input: 1, pair, each }, { band: b.name, input: 2, pair, each });
      else slots.push({ band: b.name, input: b.input === 2 ? 2 : 1, pair: '' });
    }
    slots.forEach((c, i) => { c.over = i >= slotsMax(); });
    return { skrs: true, slots };
  }
  const rows = { a: [], b: [] };
  for (const b of list) {
    const own = b.ip === 'b' ? 'b' : 'a', each = timeOnly(b);
    if (b.ip === 'ab') { rows.a.push({ band: b.name, input: 1, pair: each ? '' : 'ab', each }); rows.b.push({ band: b.name, input: 2, pair: each ? '' : 'ab', each }); continue; }
    if (split) { rows[own].push({ band: b.name, input: own === 'b' ? 2 : 1, pair: '' }); continue; }
    if (b.input === 12) { rows[own].push({ band: b.name, input: 1, pair: each ? '' : '12', each }, { band: b.name, input: 2, pair: each ? '' : '12', each }); continue; }
    rows[own].push({ band: b.name, input: b.input === 2 ? 2 : 1, pair: '' });
  }
  for (const k of ['a', 'b']) rows[k].forEach((c, i) => { c.over = i >= maxOn(k); });
  return { skrs: false, rows };
}
// an antenna: a mast with its elements, in its input's colour
const antIcon = (x, y, col, on) => `<g class="ant${on ? ' on' : ''}" style="--c:${col}"><path d="M${x} ${y + 16} L${x} ${y - 16} M${x - 10} ${y - 12} L${x} ${y - 4} L${x + 10} ${y - 12} M${x - 7} ${y - 18} L${x} ${y - 11} L${x + 7} ${y - 18}"/>` +
  `<circle cx="${x}" cy="${y + 18}" r="3"/></g>`;
function cellSvg(c, x, y, w, h) {
  if (!c) return `<rect class="cell free" x="${x}" y="${y}" width="${w}" height="${h}" rx="3"/>`;
  const col = typeof SkMap !== 'undefined' ? SkMap.bandColor(c.band) : SkTheme.c('--link');
  return `<g class="cell${c.over ? ' over' : ''}"><title>${svgEsc(`${c.band} · ${antIn(c.input - 1)}${c.pair ? ' · both antennas, combined (Φ)' : c.each ? ' · both antennas, each decoded by itself' : ''}${c.over ? ' · no receiver left' : ''}`)}</title>` +
    `<rect x="${x}" y="${y}" width="${w}" height="${h}" rx="3" style="fill:${col};stroke:${col}"/>` +
    `<rect class="stripe" x="${x}" y="${y}" width="${w}" height="5" rx="2" style="fill:${IN_COL[c.input - 1]}"/>` +
    `<text x="${x + w / 2}" y="${y + h / 2 + 7}" text-anchor="middle">${svgEsc(c.band)}</text></g>`;
}
// The inputs of an IP this decoder takes no band from — what another
// program streaming from it gets (Dan, 2026-11-28: the diagram had IP B on
// IN2): Split gives IP B IN2; else the board's input select (the agent's
// sel=, bit r = RX r on IN2); without it Pavel Demin's start.sh, which puts
// every receiver of both IPs on IN1 (sdr-receiver-hpsdr eth0|mvl0 1 1 1 1 1 1 1 1).
function otherInputs(k) {
  if (rpSplit()) return [k === 'b' ? 2 : 1];
  const sel = ((rp.d && rp.d.board && rp.d.board.sel) || '').split(',');
  const m = parseInt(sel[k === 'b' ? 1 : 0], 16) & 0xff || 0;
  return m === 0 ? [1] : m === 0xff ? [2] : [1, 2];
}
// who takes an IP: this decoder, another program, nobody
function ipWho(k, ours) {
  const st = (rp.d && rp.d.ips) || [];
  const missing = (status && status.bands || []).some((b) => b.phase && b.phase.b_missing);
  if (ours && k === 1 && missing) return ['busy', 'another program', 'holds it — phasing on IN1 alone'];
  if (ours) return ['on', 'this spotter', ''];
  if (st[k] && st[k].state === 'busy') return ['busy', 'another program', 'e.g. CW Skimmer Server'];
  return ['off', 'free', 'for another program'];
}
function boardSvg(list) {
  const plan = rxPlan(list), W = 900;
  const host = (k) => { const st = (rp.d && rp.d.ips) || []; return (st[k] && st[k].host) || (k ? ($('[name="rp.b_host"]').value.trim() || 'IP B') : (($('[name="radio.host"]').value.split(',')[0] || '').split('@')[0].trim() || 'IP A')); };
  const used = [false, false];
  let g = '', H;
  const cw = 54, ch = 34, gap = 5, gx = 150;
  if (plan.skrs) {
    const rows = Math.max(1, Math.ceil(slotsMax() / 8)), y0 = 40;   // 8 a row: 24 → 3, a TRX-duo's 8 → 1
    for (const c of plan.slots) used[c.input - 1] = true;
    const at = (i) => [gx + (i % 8) * (cw + gap), y0 + Math.floor(i / 8) * (ch + 20)];
    g += `<text class="mut cap" x="22" y="14">antennas</text>` +
         `<text class="mut cap" x="${gx}" y="14">the board's slots — one band each, either antenna (the stripe)</text>` +
         `<text class="mut cap" x="${gx + 8 * (cw + gap) + 22}" y="14">network</text><text class="mut cap" x="${gx + 8 * (cw + gap) + 108}" y="14">streams to</text>`;
    for (let i = 0; i < slotsMax(); i++) {
      const [x, y] = at(i);
      g += cellSvg(plan.slots[i], x, y, cw, ch);
      if (!plan.slots[i]) g += `<text class="mut free-t" x="${x + cw / 2}" y="${y + ch / 2 + 4}" text-anchor="middle">free</text>`;
    }
    // every slot takes either input: the antennas come to a bus along them (IN2's 70 px under IN1's)
    g += `<path class="bus-v" d="M${gx - 10} ${y0} L${gx - 10} ${Math.max(y0 + rows * (ch + 20) - 20, y0 + ch / 2 + 70)}"/>`;
    plan.slots.forEach((c, i) => {                    // a phased band: Φ under its two slots
      if (c.pair && plan.slots[i + 1] && plan.slots[i + 1].band === c.band && c.input === 1 && i % 8 !== 7) {
        const [x, y] = at(i);
        g += `<path class="phi" d="M${x + cw / 2} ${y + ch + 2} L${x + cw / 2} ${y + ch + 6} L${x + cw + gap + cw / 2} ${y + ch + 6} L${x + cw + gap + cw / 2} ${y + ch + 2}"/>` +
             `<text class="phi" x="${x + cw + gap / 2}" y="${y + ch + 17}" text-anchor="middle">Φ</text>`;
      }
    });
    const gy = rows > 1 ? y0 + (rows * (ch + 20)) / 2 - 10 : y0 + ch / 2, right = gx + 8 * (cw + gap);
    for (let i = 0; i < 2; i++) {                     // the antennas feed the slots' bus
      const y = y0 + ch / 2 + i * 70;
      g += antIcon(40, y, IN_COL[i], used[i]) + `<text class="ant-n" x="62" y="${y - 4}">IN${i + 1}</text>` +
           `<text class="mut ant-n" x="62" y="${y + 10}">${svgEsc((antLabel(i) || '').slice(0, 11))}</text>` +
           (used[i] ? `<path class="bus" style="stroke:${IN_COL[i]}" d="M124 ${y} L${gx - 10} ${y}"/>` : '');
    }
    const n = plan.slots.length, ours = n > 0;
    const [cls, who, sub] = ipWho(0, ours);
    g += `<path class="${cls}" d="M${right} ${gy} L ${right + 22} ${gy}"/>` +
         `<rect class="box ${cls}" x="${right + 22}" y="${gy - 24}" width="78" height="48" rx="4"/>` +
         `<text x="${right + 61}" y="${gy - 3}" text-anchor="middle">IP A</text><text class="mut" x="${right + 61}" y="${gy + 13}" text-anchor="middle">${svgEsc(host(0))}</text>` +
         `<text class="who ${cls}" x="${right + 108}" y="${gy - 3}">${who}</text><text class="mut" x="${right + 108}" y="${gy + 13}">${n} of ${slotsMax()} slots</text>`;
    H = Math.max(y0 + rows * (ch + 20) + 22, y0 + ch / 2 + 70 + 44);
    const bd = boardNow();
    g += `<text class="mut legend" x="${gx}" y="${H - 6}">IonoSpotter's own bitstream${bd ? ` on the ${svgEsc(boardShort(bd))}` : ''} · ${fastOn() ? `${slotsMax()} slots + ${(bd && bd.fast) || 4} fast receivers` : `${slotsMax()} slots`}, each its own antenna, frequency and rate · one stream</text>`;
  } else {
    // Read left to right (Dan, 2026-11-30: without the context the dashed
    // line into an empty row of cells meant nothing): the antennas, the
    // board's receivers on each IP — a band each, the stripe its input —, the
    // IP, who streams from it. A row this decoder takes no band from is one
    // box that says so: its receivers are another program's, on the input
    // they hear (the dashed line).
    const ys = [44, 44 + ch + 44];
    for (const k of ['a', 'b']) for (const c of plan.rows[k]) used[c.input - 1] = true;
    const x8 = (i) => gx + i * (cw + gap), right = x8(8);
    g += `<text class="mut cap" x="22" y="14">antennas</text>` +
         `<text class="mut cap" x="${gx}" y="14">the board's receivers — one band each, the stripe its antenna</text>` +
         `<text class="mut cap" x="${right + 22}" y="14">network</text><text class="mut cap" x="${right + 108}" y="14">streams to</text>`;
    const inName = (list) => list.map((i) => `IN${i}${antLabel(i - 1) && antLabel(i - 1) !== `IN${i}` ? ` (${antLabel(i - 1)})` : ''}`).join(' and ');
    const ipKeys = twoIps() ? ['a', 'b'] : ['a'];      // a 125-MHz board's own receiver: one IP
    ipKeys.forEach((k, r) => {
      const row = plan.rows[k], n = Math.max(maxOn(k), row.length);
      if (!row.length) {                               // not ours: one box, what it is
        const busy = ipWho(r, false)[0] === 'busy', ins = otherInputs(k);
        const wBox = x8(8) - gap - gx;
        g += `<rect class="cell other" x="${gx}" y="${ys[r]}" width="${wBox}" height="${ch}" rx="3"/>` +
             `<text class="mut" x="${gx + wBox / 2}" y="${ys[r] + 14}" text-anchor="middle">${busy ? 'taken by another program' : 'not used by this spotter'} — ${maxOn(k)} receivers for another program</text>` +
             `<text class="mut" x="${gx + wBox / 2}" y="${ys[r] + 27}" text-anchor="middle">${svgEsc(`they hear ${inName(ins)}${rpSplit() ? ' (inputs split)' : rp.d && rp.d.board && rp.d.board.sel ? ' (the board\'s input select)' : ' (Pavel Demin\'s start.sh)'}`)}</text>`;
      } else {
        for (let i = 0; i < Math.min(n, 8); i++) {
          g += cellSvg(row[i], x8(i), ys[r], cw, ch);
          if (!row[i]) g += `<text class="mut free-t" x="${x8(i) + cw / 2}" y="${ys[r] + ch / 2 + 4}" text-anchor="middle">free</text>`;
        }
      }
      row.forEach((c, i) => {                          // in=12: Φ under its two receivers
        if (c.pair === '12' && c.input === 1 && row[i + 1] && row[i + 1].band === c.band && i < 7) {
          g += `<path class="phi" d="M${x8(i) + cw / 2} ${ys[r] + ch + 2} L${x8(i) + cw / 2} ${ys[r] + ch + 6} L${x8(i + 1) + cw / 2} ${ys[r] + ch + 6} L${x8(i + 1) + cw / 2} ${ys[r] + ch + 2}"/>` +
               `<text class="phi" x="${x8(i) + cw + gap / 2}" y="${ys[r] + ch + 15}" text-anchor="middle">Φ</text>`;
        }
      });
      const ours = row.length > 0, [cls, who, sub] = ipWho(r, ours), yc = ys[r] + ch / 2;
      g += `<path class="${cls}" d="M${right} ${yc} L ${right + 22} ${yc}"/>` +
           `<rect class="box ${cls}" x="${right + 22}" y="${yc - 22}" width="78" height="44" rx="4"/>` +
           `<text x="${right + 61}" y="${yc - 3}" text-anchor="middle">IP ${k.toUpperCase()}</text><text class="mut" x="${right + 61}" y="${yc + 12}" text-anchor="middle">${svgEsc(host(r))}</text>` +
           `<text class="who ${cls}" x="${right + 108}" y="${yc - 3}">${who}</text>` +
           `<text class="mut" x="${right + 108}" y="${yc + 12}">${svgEsc(sub || (ours ? `${Math.min(row.length, maxOn(k))} of ${maxOn(k)} receivers · ${ipRate(k) / 1000} kHz` : ''))}</text>`;
    });
    plan.rows.a.forEach((c, i) => {                    // ip=ab: Φ between its receiver on A and on B
      if (c.pair !== 'ab' || ipKeys.length < 2) return;
      const j = plan.rows.b.findIndex((d) => d.pair === 'ab' && d.band === c.band);
      if (j < 0 || i > 7 || j > 7) return;
      const xa = x8(i) + cw / 2, xb = x8(j) + cw / 2, y1 = ys[0] + ch, y2 = ys[1];
      g += `<path class="phi" d="M${xa} ${y1} C ${xa} ${y1 + 16}, ${xb} ${y2 - 16}, ${xb} ${y2}"/>` +
           `<text class="phi" x="${(xa + xb) / 2 + 7}" y="${(y1 + y2) / 2 + 4}">Φ</text>`;
    });
    // the antennas, a line to each row they feed: ours solid; an IP this
    // decoder leaves to another program (or free) dashed, from the input its
    // receivers take — the same IN1 as IP A on Pavel Demin's start.sh
    const other = { a: plan.rows.a.length ? [] : otherInputs('a'), b: plan.rows.b.length ? [] : otherInputs('b') };
    for (let i = 0; i < 2; i++) {
      const y = ys[i] + ch / 2, feedsOther = other.a.includes(i + 1) || other.b.includes(i + 1);
      g += antIcon(40, y, IN_COL[i], used[i] || feedsOther) + `<text class="ant-n" x="62" y="${y - 4}">IN${i + 1}</text>` +
           `<text class="mut ant-n" x="62" y="${y + 10}">${svgEsc((antLabel(i) || '').slice(0, 11))}</text>`;
      for (let r = 0; r < ipKeys.length; r++) {
        const k = r ? 'b' : 'a', row = plan.rows[k], ours = row.length > 0;
        if (ours ? !row.some((c) => c.input === i + 1) : !other[k].includes(i + 1)) continue;
        const yr = ys[r] + ch / 2;
        g += `<path class="bus${ours ? '' : ' other'}" style="stroke:${IN_COL[i]}" d="M124 ${y} C 136 ${y}, 132 ${yr}, ${gx - 4} ${yr + (i ? 5 : -5)}"/>`;
      }
    }
    H = ys[1] + ch + 30;
    const bd = boardNow();
    g += `<text class="mut legend" x="${gx}" y="${H - 6}">${!bd || bd.key === '122-16' ? 'Pavel Demin\'s original bitstream · 8 receivers on each IP, each on IN1 or IN2'
      : `${svgEsc(stockName(bd))} · 8 receivers, one IP, ${bd.stock_rate_max / 1000} kHz at most`}${rpSplit() ? ` · inputs split: IN1 → IP A, IN2 → IP B` : ''}</text>`;
  }
  return `<svg class="rp-diagram board" viewBox="0 0 ${W} ${H}" role="img" aria-label="the board: antennas, receivers, IPs">${g}</svg>`;
}
function rpDiagram() {
  if (!cfg.data) return;
  // bands that take turns: the set on now, or the first — one set is what the board holds at a time
  const now = (status && status.rotation) || {}, s = rotOn() ? rot.sets.find((x) => x.name === now.set) || rot.sets[0] : null;
  const list = readBands().filter((b) => b.on && (!s || rotIn(b, s)));
  const which = s ? `<p class="mut">The set <b>${esc(s.name)}</b>${s.name === now.set ? ', on now' : ''} (Band rotation).</p>` : '';
  for (const id of ['#rp-diagram', '#bands-diagram']) {
    const el = $(id);
    if (el) el.innerHTML = rpOn() ? which + boardSvg(list) : '';
  }
}
// the bitstream Stream asks for: Pavel Demin's, IonoSpotter's own, its fast variant
const rpBitWant = () => (fastOn() ? 'ionospotter-fast' : skrsOn() ? 'ionospotter' : 'stock');
const rpBitName = (x) => (x === 'ionospotter-fast' ? 'IonoSpotter\'s own bitstream with the fast receivers'
  : x === 'ionospotter' ? 'IonoSpotter\'s own bitstream' : (boardNow() || { key: '122-16' }).key === '122-16' ? 'Pavel Demin\'s original bitstream' : stockName());
// The IPs another program (CW Skimmer Server …) may stream from. P1: an IP no
// band of ours is on. IonoSpotter's own bitstream: the agent gives SKRS the
// slots 16 … first, then IP A's eight (unless another client streams there),
// then IP B's (ionospotter-rp.c skrs_start_locked) — the bands' IP column
// means nothing there, so count the slots (Dan, 2026-12-08: IP B was offered
// with every slot taken).
function rpFreeIps(list) {
  if (!skrsOn()) return (twoIps() ? ['a', 'b'] : ['a']).filter((ip) => !list.some((x) => (x.ip === 'b' ? 'b' : 'a') === ip));
  const need = rotMost(list, useSlots);
  // a bitstream of 8 slots (a TRX-duo, a 125-14) has IP A's eight only
  const n = slotsMax(), spill = Math.max(0, need - Math.max(0, n - 16));
  if (n < 16) return spill > 0 ? [] : ['a'];
  return spill > 8 ? [] : spill > 0 ? ['b'] : ['a', 'b'];
}

function rpRender() {
  const d = rp.d;
  if (!d) return;
  const b = d.board || {};
  const sub = !d.ssh ? 'ssh is not installed on this PC (openssh-client)'
    : !d.connected ? (d.key ? 'not connected' : 'not connected yet — Connect puts IonoSpotter\'s key there')
    : `${b.name || b.hw || '?'} · Alpine ${b.alpine || '?'} · ${b.installed && b.agent ? b.agent.replace('ionospotter-rp', 'agent') : b.stock ? stockName(boardByKey(b.key) || undefined) : 'no servers running'}` +
      (b.installed && b.fpga === 'ionospotter' ? ' · IonoSpotter\'s own bitstream'
        : b.installed && b.fpga === 'ionospotter-fast' ? ' · IonoSpotter\'s own bitstream, fast variant' : '');
  $('#rp-sub').textContent = sub;
  const busy = !!d.job;
  const stEl = $('#rp-state');
  // the bitstream step 2 asks for, and what the board runs now; Install's own
  // words stay while it runs or after it stopped at a step
  const want = rpBitWant(), has = /^ionospotter(-fast)?$/.test(b.fpga || '') ? b.fpga : 'stock';
  const mismatch = !busy && d.connected && b.installed && !rpUpToDate(d, want);
  const held = rpRun.on || Object.values(rpRun.msg).some((m) => m && m[0] === 'fail');
  if (!held || busy) {
    stEl.classList.toggle('bad', !busy && !!d.error);
    stEl.textContent = busy ? `${d.job}: ${d.step || '…'}` : d.error ||
      (mismatch ? `the board runs ${has === want ? 'an older version of ' : ''}${rpBitName(has)}${has !== want ? `; step 2 asks for ${rpBitName(want)}` : ''} — Install puts it right`
        : d.connected ? 'connected' : '');
    stEl.classList.toggle('warn', mismatch && !d.error);
  }
  const may = cfg.data && cfg.data.may_change;
  // Pavel Demin's image comes with root / changeme: filled in while asked for
  // and empty, typed over when the board has another (Dan, 2026-12-04)
  const pwEl = $('#rp-pw');
  if (d.need_password && pwEl.hidden && !pwEl.value) pwEl.value = RP_PW_DEFAULT;
  pwEl.hidden = !d.need_password;
  $('#rp-connect').disabled = !may || busy || !d.ssh;
  // the board rp_manage found (docs/BOARDS.md); the job itself says why not
  const supported = !!b.key && b.why !== 'unsupported' && !b.zynq_conflict && b.xdevcfg && !b.needs_reboot &&
    (!!b.stock_app || b.key === '125-14-z20');
  $('#rp-install').disabled = !may || busy || !d.connected || !supported || !d.agent_file;
  $('#rp-install').title = !d.agent_file ? 'this build carries no Red Pitaya agent'
    : b.needs_reboot ? 'the board asks to be switched off and on first (/tmp/needs-reboot)'
    : !supported && d.connected ? 'a STEMlab 122.88-16, 125-14 or TRX-duo on its own Alpine image'
    : b.key === '122-16' ? 'IonoSpotter\'s agent in place of Pavel Demin\'s two servers (his start.sh kept)'
    : `IonoSpotter's agent on the ${b.name} (its own start.sh kept)`;
  $('#rp-install').textContent = `${b.installed ? 'Reinstall' : 'Install'} the agent + ${rpBitName(want)}`;
  if ((want === 'ionospotter' && !d.bit_file) || (want === 'ionospotter-fast' && !d.bit_fast_file)) {
    $('#rp-install').disabled = true;
    $('#rp-install').title = `this build does not carry ${rpBitName(want)}`;
  }
  $('#rp-uninstall').disabled = !may || busy || !d.connected || !b.backup;
  $('.rp-take').classList.toggle('hi', /another client/.test(d.error || ''));
  // inputs for another client: on an IP this skimmer takes no band from
  const list = cfg.data ? readBands().filter((x) => x.on) : [];
  const free = rpFreeIps(list);
  const ext = $('#rp-ext');
  ext.hidden = !(b.installed && d.connected && free.length);
  if (!ext.hidden) {
    const sel = (b.sel || '').split(',').map((v) => parseInt(v, 16) || 0);
    $('#rp-ext-rows').innerHTML = free.map((ip) => {
      const m = sel[ip === 'b' ? 1 : 0] || 0;
      return `<div class="rp-ext-row" data-ip="${ip}"><b>IP ${ip.toUpperCase()}</b>` +
        [...Array(8).keys()].map((r) => `<label><input type="checkbox" data-r="${r}"${m >> r & 1 ? ' checked' : ''}> RX${r + 1} IN2</label>`).join('') + '</div>';
    }).join('');
  }
  boardUi();
  rpSteps();
  rpDiagram();
  inlineWarn();
}
// Receiver → Board and what follows from it (docs/BOARDS.md): the auto
// choice names the board found, Stream's choices and the 384 kHz rate as
// the board has them, its inputs, the S-meter's scale (its placeholder)
function boardUi() {
  const sel = $('[name="rp.board"]');
  if (!sel || !cfg.data) return;
  const found = boardFound(), bd = boardNow();
  const auto = sel.querySelector('option[value=""]');
  if (auto) auto.textContent = found ? `auto — found: ${found.name}` : 'auto — found when IonoSpotter connects to it';
  const note = $('#rp-board-note');
  if (note) {
    note.textContent = !bd ? 'Not known yet: Connect (step 1) finds it — by its Zynq and its EEPROM.'
      : `${bd.adc_bits}-bit ADC at ${bd.adc_hz / 1e6} MHz, up to ${(bd.f_max / 1e6).toFixed(2)} MHz` +
        ` · its own receiver: ${bd.stock === 'none' ? 'none' : `${stockName(bd)}, up to ${bd.stock_rate_max / 1000} kHz`}` +
        ` · IonoSpotter's own bitstream: ${bd.slots} slots${bd.fast ? (bd.fast_slots ? ` (or ${bd.fast_slots} + ${bd.fast} fast receivers)` : ` (or ${bd.fast} fast receivers alone)`) : ''}` +
        (bd.zynq === 10 ? ' — a Zynq-7010: no Fast RX' : '');
  }
  const opt = (n, v) => $(`[name="${n}"] option[value="${v}"]`);
  const keepText = (o) => { if (o && !o.dataset.orig) o.dataset.orig = o.textContent; return o; };
  const p1 = keepText(opt('rp.stream', 'p1')), sk = keepText(opt('rp.stream', 'skrs')), fs = keepText(opt('rp.stream', 'skrs-fast'));
  const cur = ($('[name="rp.stream"]') || {}).value;
  if (p1) {
    p1.textContent = !bd || bd.key === '122-16' ? p1.dataset.orig
      : bd.stock === 'none' ? `${bd.name}: no receiver of its own` : `${stockName(bd)} (Protocol 1) — 8 receivers on one IP, up to ${bd.stock_rate_max / 1000} kHz`;
    p1.disabled = !!bd && bd.stock === 'none' && cur !== 'p1';
  }
  if (sk) sk.textContent = !bd ? sk.dataset.orig : `IonoSpotter's own bitstream — ${bd.slots} slots, each band its own antenna and rate`;
  if (fs) {
    fs.hidden = fs.disabled = !!bd && !bd.bit_fast && cur !== 'skrs-fast';
    if (bd && bd.bit_fast) fs.textContent = bd.fast_slots ? `IonoSpotter's own bitstream with the fast receivers — ${bd.fast_slots} slots + ${bd.fast} Fast RX`
      : `IonoSpotter's own bitstream with the fast receivers alone — ${bd.fast} Fast RX, no band decoded`;
    else if (!bd) fs.textContent = fs.dataset.orig;
  }
  // the 384 kHz rate: not on a 125-MHz board's own receiver (it ignores the code: 192 stays)
  const top = rpOn() && !skrsOn() ? stockRateMax() : 384000;
  for (const n of ['radio.rate', 'rp.b_rate']) {
    const o = opt(n, '384000'), el = $(`[name="${n}"]`);
    if (o) o.disabled = top > 0 && top < 384000 && el.value !== '384000';
  }
  // the inputs: where they are on a 122-16; another board's note
  const w1 = $('#ant-where1'), w2 = $('#ant-where2');
  if (w1) w1.textContent = !bd || bd.key === '122-16' ? ' — the rightmost input' : '';
  if (w2) w2.textContent = !bd || bd.key === '122-16' ? ' — the second from the right' : '';
  const an = $('#ant-board-note');
  if (an) an.textContent = bd && bd.key !== '122-16' && bd.inputs ? `${bd.name}: ${bd.inputs}.` : '';
  const fsd = $('[name="rp.fs_dbm"]');
  if (fsd) fsd.placeholder = bd ? `${bd.fs_dbm} (the ${boardShort(bd)}'s)` : 'the board\'s';
  // Install's words by the board: the agent replaces Pavel Demin's servers on a
  // 122.88-16; elsewhere the board's own receiver stays and the agent watches it
  const inote = $('#rp-install-note');
  if (inote && !inote.dataset.orig) inote.dataset.orig = inote.innerHTML;
  if (inote) inote.innerHTML = !bd || bd.key === '122-16' ? inote.dataset.orig
    : `The agent goes beside ${esc(stockName(bd))} (the board's start.sh kept as start.sh.stock): with the board's own receiver ` +
      'it only watches it — the temperature, the hardware watchdog — and the receiver streams as before; with IonoSpotter\'s own ' +
      'bitstream it serves the stream itself. The board\'s streams stop for about a minute. Skipped when the board already runs ' +
      'exactly this build\'s agent and bitstream. <i>Uninstall</i> puts the board\'s own start back. A board that asks to be ' +
      'switched off and on first (the TRX-duo image\'s /tmp/needs-reboot) is never restarted from here: switch it off and on by hand.';
  const fc = $('#fastrx-card');
  if (fc) fc.hidden = !!bd && !bd.bit_fast;              // Fast RX: a board with a fast variant only
}
// ---- the four steps and Install (Dan, 2026-12-08: "nemá tápat, má se to stát samo") ----
// Each step says where it stands; Install runs them in order (rpGo), each
// step's own button runs it alone.
const rpHost = () => ((($('[name="radio.host"]') || {}).value || '').split(',')[0] || '').split('@')[0].trim();
// the board runs exactly what this build carries for the chosen stream: the
// agent and (on IonoSpotter's bitstream) the bitstream, by SHA-256
// the card's own choices beside the bitstream: a tick says what the card has
// until somebody touches it (then `rpAsk` holds the word until it is there)
const rpAsk = { one: null, key: null };
function rpOneIpMay(d, want) {
  const b = (d && d.board) || {}, x = boardByKey(b.key);
  return want !== 'stock' && !(x && x.slots < 16);
}
const rpOneIs = (b) => b.second_ip === '0', rpKeyIs = (b) => b.key_only === '1';
function rpChoices(d, want) {
  const o = {};
  const b = (d && d.board) || {};
  if (rpAsk.one != null && rpAsk.one !== rpOneIs(b) && rpOneIpMay(d, want)) o.second_ip = rpAsk.one ? '0' : '1';
  if (rpAsk.key != null && rpAsk.key !== rpKeyIs(b)) o.key_only = rpAsk.key ? '1' : '0';
  return o;
}
// a start.sh that is not as IonoSpotter wrote it, or one the board's boot
// script checks: what the question before Install and Uninstall says of it
function rpReplaces(d) {
  const b = (d && d.board) || {};
  if (b.boot_guard) return `${b.boot_guard} on the board checks start.sh by its SHA-256: with another start.sh the board receives nothing after its next start, until you change that file too.`;
  if (b.start_sh === 'changed') return 'The card\'s start.sh was changed by hand since IonoSpotter wrote it. It will be replaced; a copy stays beside it as start.sh.keptN.';
  if (b.start_sh === 'other') return 'The card\'s start.sh is somebody\'s own, not IonoSpotter\'s. It will be replaced; a copy stays beside it as start.sh.keptN.';
  return '';
}
function rpUpToDate(d, want) {
  const b = (d && d.board) || {};
  if (!d || !d.connected || !b.installed) return false;
  const has = /^ionospotter(-fast)?$/.test(b.fpga || '') ? b.fpga : 'stock';
  if (has !== want) return false;
  if (d.agent_sha && b.sha_agent && d.agent_sha !== b.sha_agent) return false;
  if (want === 'ionospotter' && d.bit_sha && b.sha_bit !== d.bit_sha) return false;
  if (want === 'ionospotter-fast' && d.bit_fast_sha && b.sha_bit_fast !== d.bit_fast_sha) return false;
  if (d === rp.d && Object.keys(rpChoices(d, want)).length) return false;
  return true;
}
const rpSaved = () => (cfg.data && cfg.data.values ? cfg.data.values['rp.stream'] || 'p1' : 'p1');
const rpRun = { on: false, at: null, msg: {} };   // Install running: the step it is on, each step's words
function rpStep(k, cls, text) {
  const li = document.querySelector(`.rp-steps li[data-step="${k}"]`);
  if (!li) return;
  li.classList.remove('run', 'ok', 'fail');
  if (cls) li.classList.add(cls);
  li.querySelector('.rp-st').textContent = text || '';
}
function rpSteps() {
  const d = rp.d;
  if (!d || !document.querySelector('.rp-steps')) return;
  const b = d.board || {}, want = rpBitWant(), host = rpHost();
  $('#rp-host').textContent = host && host !== 'auto' ? host : (d.host ? `${d.host} (found)` : 'none yet — type it in Hosts');
  const m = rpRun.msg;
  // 1 the board
  if (m.board) rpStep('board', m.board[0], m.board[1]);
  else if (d.job === 'connect') rpStep('board', 'run', d.step || 'connecting…');
  else if (d.connected) rpStep('board', 'ok', `connected · ${b.hw || 'board'}`);
  else rpStep('board', d.error && !d.job ? 'fail' : '', d.need_password ? 'needs the root password' : 'not connected');
  // 2 the choice
  rpStep('stream', 'ok', rpBitName(want) + (($('[name="rp.stream"]') || {}).value !== rpSaved() ? ' — not saved yet' : ''));
  // 3 on the board
  const up = rpUpToDate(d, want);
  if (m.install) rpStep('install', m.install[0], m.install[1]);
  else if (d.job === 'install' || d.job === 'uninstall') rpStep('install', 'run', d.step || '…');
  else if (!d.connected) rpStep('install', '', 'connect first');
  else if (up) rpStep('install', 'ok', 'the board runs this build\'s agent and bitstream');
  else {
    const has = /^ionospotter(-fast)?$/.test(b.fpga || '') ? b.fpga : 'stock';
    rpStep('install', 'fail', !b.installed ? 'not installed' : has !== want ? `the board runs ${rpBitName(has)}`
      : Object.keys(rpChoices(d, want)).length ? 'a tick here is not on the board yet' : 'the board runs an older version');
  }
  // … what the card has beside it, and what the board or the agent's update says
  $('#rp-one-ip-l').hidden = !rpOneIpMay(d, want);
  $('#rp-one-ip').checked = rpAsk.one != null ? rpAsk.one : rpOneIs(b);
  $('#rp-key-only').checked = rpAsk.key != null ? rpAsk.key : rpKeyIs(b);
  const said = [], u = d.update, st = d.status || {};
  if (u && u.state === 'done') said.push(['', `the agent was updated by itself, ${u.from} → ${u.to}`]);
  if (u && u.state === 'waiting') said.push(['warn', `the agent's update ${u.from} → ${u.to} waits: ${u.why}`]);
  if (u && u.state === 'failed') said.push(['warn', `the agent's update ${u.from} → ${u.to} failed and is not tried again by itself: ${u.why}`]);
  if (st.start_notes) said.push(['', `the board's start: ${st.start_notes}`]);
  if (st.hw && st.hw.eeprom_crc === false) said.push(['', 'the board\'s EEPROM has a wrong checksum — its model may be read wrong']);
  const saidEl = $('#rp-said');
  saidEl.hidden = !said.length;
  saidEl.innerHTML = said.map(([c, t]) => `<span${c ? ` class="${c}"` : ''}>${esc(t)}</span>`).join('');
  // 4 saved
  const dirty = cfg.dirty || ($('[name="rp.stream"]') || {}).value !== rpSaved();
  if (m.save) rpStep('save', m.save[0], m.save[1]);
  else rpStep('save', dirty ? '' : 'ok', dirty ? 'unsaved changes' : 'saved');
  const may = cfg.data && cfg.data.may_change;
  $('#rp-go').disabled = !may || rpRun.on || !!d.job || !d.ssh;
  $('#rp-go').textContent = rpRun.on ? 'Installing…' : up && !dirty ? 'Install again' : 'Install';
  $('#rp-save').disabled = !may || rpRun.on;
}
const rpWait = async () => {                           // the board's job done → its state
  for (let i = 0; i < 900; i++) {
    rp.d = await getJSON('api/redpitaya');
    rpRender();
    if (!rp.d.job) return rp.d;
    await new Promise((r) => setTimeout(r, 1000));
  }
  throw new Error('the Red Pitaya does not answer');
};
async function rpGo() {
  if (rpRun.on) return;
  const want = rpBitWant();
  rpRun.on = true;
  rpRun.msg = {};
  const say = (k, cls, t) => { rpRun.msg[k] = [cls, t]; rpSteps(); };
  const fail = (k, t) => { say(k, 'fail', t); $('#rp-state').textContent = `stopped at step ${{ board: 1, install: 3, save: 4 }[k]}: ${t}`; $('#rp-state').classList.add('bad'); };
  $('#rp-state').textContent = ''; $('#rp-state').classList.remove('bad', 'warn');
  try {
    // 1 connect
    let d = await rpWait();
    const host = rpHost();
    if (!d.connected || (host && host !== 'auto' && d.host && d.host !== host)) {
      const h = host && host !== 'auto' ? host : d.host;
      if (!h) { fail('board', 'type the board\'s address in Hosts (Source, above), then Install again'); return; }
      say('board', 'run', `connecting to ${h}…`);
      const pwEl = $('#rp-pw');
      let pw = pwEl.value || (d.need_password ? RP_PW_DEFAULT : '');
      pwEl.value = '';                                 // typed once, never kept here
      await post('api/redpitaya', new URLSearchParams({ action: 'connect', host: h, ...(pw ? { password: pw } : {}) }));
      d = await rpWait();
      // no key there yet: once more with the password — typed, else Pavel
      // Demin's image's own (changeme); only a refusal of that asks for it
      if (!d.connected && d.need_password && !pw) {
        pw = RP_PW_DEFAULT;
        say('board', 'run', `first time: putting IonoSpotter's key on ${h}…`);
        await post('api/redpitaya', new URLSearchParams({ action: 'connect', host: h, password: pw }));
        d = await rpWait();
      }
      if (!d.connected) {
        fail('board', d.need_password ? 'the board asks for its root password: type it beside Connect, then Install again'
          : d.error || 'the board did not answer');
        if (d.need_password) { $('#rp-pw').hidden = false; $('#rp-pw').focus(); }
        return;
      }
    }
    say('board', 'ok', `connected · ${(d.board && d.board.hw) || 'board'}`);
    // 3 put it on the board (2 is the choice itself)
    if (rpUpToDate(d, want)) {
      say('install', 'ok', 'already there — skipped');
    } else {
      const take = $('#rp-take').checked, over = rpReplaces(d), choices = rpChoices(d, want);
      if (!confirm(`Put IonoSpotter's agent and ${rpBitName(want)} on the Red Pitaya?\n\n` + (over ? `${over}\n\n` : '') +
                   'The board\'s streams stop for about a minute' + (take ? ' — another client\'s too.' : '.') +
                   ' Pavel Demin\'s start.sh is kept and comes back with Uninstall.')) { say('install', '', 'not done (cancelled)'); return; }
      say('install', 'run', 'installing…');
      await post('api/redpitaya', new URLSearchParams({ action: 'install', fpga: want, ...choices, ...(over ? { replace: '1' } : {}), ...(take ? { take_over: '1' } : {}) }));
      d = await rpWait();
      if (d.error) { fail('install', d.error); return; }
      rpAsk.one = rpAsk.key = null;
      if (!rpUpToDate(d, want)) { fail('install', 'installed, but the board does not report this build\'s files'); return; }
      say('install', 'ok', 'done');
    }
    // 4 save → restart (the summary of what changes first)
    const dirty = cfg.dirty || ($('[name="rp.stream"]') || {}).value !== rpSaved();
    if (!dirty) { say('save', 'ok', 'nothing to save'); $('#rp-state').textContent = 'done — the board runs what Settings ask for'; return; }
    say('save', 'run', 'saving — the summary of what changes, then IonoSpotter restarts');
    const f = $('#settings');
    if (f.requestSubmit) f.requestSubmit(); else $('#set-save').click();
  } catch (e) {
    const k = rpRun.msg.install && rpRun.msg.install[0] === 'run' ? 'install' : rpRun.msg.board && rpRun.msg.board[0] === 'run' ? 'board' : 'install';
    fail(k, e.message);
  } finally {
    rpRun.on = false;
    // a step's words stay until the board's state says more (the next refresh after a minute)
    setTimeout(() => { if (!rpRun.on) { rpRun.msg = {}; rpSteps(); } }, 60000);
    rpSteps();
  }
}
on('#rp-go', 'click', rpGo);
on('#rp-save', 'click', () => { const f = $('#settings'); if (f.requestSubmit) f.requestSubmit(); else $('#set-save').click(); });
on('#settings', 'change', (e) => { if (e.target && e.target.name === 'rp.stream') rpSteps(); });
async function rpRefresh() {
  clearTimeout(rp.timer);
  if (!cfg.data || !cfg.data.may_change || !rpOn()) return;
  try { rp.d = await getJSON('api/redpitaya'); rpRender(); } catch (e) { $('#rp-state').textContent = e.message; }
  // a job: follow it closely; otherwise now and then while Settings is open
  const visible = !!($('#rp-card') && $('#rp-card').offsetParent);
  if (rp.d && rp.d.job) rp.timer = setTimeout(rpRefresh, 1000);
  else if (visible) rp.timer = setTimeout(rpRefresh, 10000);
}
async function rpAction(fields) {
  try {
    await post('api/redpitaya', new URLSearchParams(fields));
  } catch (e) {
    $('#rp-state').textContent = e.message;
    $('#rp-state').classList.add('bad');
  }
  rpRefresh();
}
const RP_PW_DEFAULT = 'changeme';             /* Pavel Demin's Alpine image's root password */
on('#rp-pw', 'focus', (e) => { if (e.target.value === RP_PW_DEFAULT) e.target.select(); });
on('#rp-connect', 'click', () => {
  let host = rpHost();
  if ((!host || host === 'auto') && rp.d && rp.d.host) host = rp.d.host;
  if (!host || host === 'auto') {
    $('#rp-state').textContent = 'put the board\'s address in Hosts first (not auto)';
    $('#rp-state').classList.add('bad');
    return;
  }
  const pw = $('#rp-pw').value;
  $('#rp-pw').value = '';                               // typed once, never kept here
  rpAction({ action: 'connect', host, ...(pw ? { password: pw } : {}) });
});
on('#rp-pw', 'keydown', (e) => { if (e.key === 'Enter') { e.preventDefault(); $('#rp-connect').click(); } });
on('#rp-install', 'click', () => {
  const take = $('#rp-take').checked, over = rpReplaces(rp.d), choices = rpChoices(rp.d, rpBitWant());
  if (!confirm(`Install IonoSpotter's agent on the Red Pitaya, on ${rpBitName(rpBitWant())}${fastOn() ? ' (16 slots + 4 fast receivers)' : ''}?\n\n` + (over ? `${over}\n\n` : '') +
               'Pavel Demin\'s start.sh is kept (start.sh.pavel) and comes back with Uninstall. ' +
               'Both IPs\' streams stop for a moment while the agent takes over' + (take ? ' — including another client\'s.' : '.'))) return;
  // the bitstream follows Stream (Dan, 2026-11-27): SKRS needs the decoder's, Original runs on Pavel Demin's
  const fpga = rpBitWant();
  rpAsk.one = rpAsk.key = null;                         // from here the card's word again
  rpAction({ action: 'install', ...choices, ...(over ? { replace: '1' } : {}), ...(take ? { take_over: '1' } : {}), fpga });
});
on('#rp-one-ip', 'change', (e) => { rpAsk.one = e.target.checked; rpSteps(); });
on('#rp-key-only', 'change', (e) => { rpAsk.key = e.target.checked; rpSteps(); });
on('#rp-uninstall', 'click', () => {
  const take = $('#rp-take').checked, over = rpReplaces(rp.d);
  if (!confirm('Put Pavel Demin\'s start.sh back and run it? IonoSpotter\'s agent leaves the board.' + (over ? `\n\n${over}` : ''))) return;
  rpAction({ action: 'uninstall', ...(over ? { replace: '1' } : {}), ...(take ? { take_over: '1' } : {}) });
});
on('#rp-ext-apply', 'click', () => {
  const sel = (rp.d && rp.d.board && rp.d.board.sel || '').split(',').map((v) => parseInt(v, 16) || 0);
  for (const row of document.querySelectorAll('#rp-ext-rows .rp-ext-row')) {
    let m = 0;
    for (const c of row.querySelectorAll('input[data-r]')) if (c.checked) m |= 1 << Number(c.dataset.r);
    sel[row.dataset.ip === 'b' ? 1 : 0] = m;
  }
  rpAction({ action: 'sel', sel_a: String(sel[0] || 0), sel_b: String(sel[1] || 0), persist: '1' });
});

// ---- Statistics → Red Pitaya: the board (status.redpitaya, from the skimmer's
// agent on it) and its history (rp_temp, rp_mbps_a/b; rp_peak1/2 and
// rp_clip1/2 on the skimmer's bitstream, rp_ovf the FIFO overflows). From outside the LAN
// without addresses, load and memory (status_public); no agent: no card.
function renderRp(x, g) {
  const r = status && status.redpitaya;
  const has = (a) => a && a.some((v) => v != null);
  const card = $('#card-rp');
  card.hidden = !(r && r.managed) && !has(g.rp_temp) && !has(g.rp_mbps_a) && !has(g.rp_mbps_b) && !has(g.rp_ovf);
  if (card.hidden) return;
  const css = SkTheme.c;
  const fpgaClass = (t) => (t >= 85 ? 'hot' : t >= 75 ? 'warm' : 'cool');
  $('#rp-card-sub').textContent = r ? `${r.board || ''}${r.firmware ? ` · ${r.firmware.replace('ionospotter-rp', 'agent')}` : ''}` : '';
  const tiles = [];
  const tile = (k, v, title = '') => tiles.push(`<div class="tile"${title ? ` title="${esc(title)}"` : ''}><div class="k">${esc(k)}</div><div class="v">${v}</div></div>`);
  const rb0 = status && status.rp_board;               // the board (docs/BOARDS.md)
  if (rb0) tile('board', `${esc(rb0.name.replace(' (Red Pitaya-compatible)', ''))}<br><small>${rb0.adc_bits} bit · ${fmt(rb0.adc_hz / 1e6, 2)} MHz</small>`,
    `${rb0.name}: its ADC ${rb0.adc_bits} bits at ${rb0.adc_hz / 1e6} MHz, received up to ${(rb0.f_max / 1e6).toFixed(2)} MHz` +
    ` — ${rb0.from === 'agent' ? 'as its agent says' : rb0.from === 'config' ? 'as Settings → Receiver → Board says' : 'as IonoSpotter found it'}`);
  if (r && r.fpga_c != null) tile('FPGA', `<b class="temp ${fpgaClass(r.fpga_c)}">${fmt(r.fpga_c)} °C</b>`, 'the Zynq\'s own sensor (XADC); rated to 85 °C');
  if (r && r.uptime_s != null) tile('up', `${fmt(r.uptime_s / 86400, 1)} days`);
  if (r && r.rp_load != null) tile('load', fmt(r.rp_load, 2), 'the board\'s 1-minute load average (2 cores)');
  if (r && r.watchdog === 'armed' && r.watchdog_reset !== true) {
    // agent 0.12 (2026-12-17): cadence_wdt resets the board only where the
    // device tree says so — Pavel Demin's does not, the watchdog only interrupted
    const av = /(\d+)\.(\d+)/.exec(r.firmware || ''), old = av && (+av[1] === 0 && +av[2] < 12);
    tile('watchdog', `<span class="warn">${r.watchdog_reset === false ? 'no reset' : 'armed?'}</span>`,
      r.watchdog_reset === false
        ? 'the board\'s hardware watchdog is fed, but it is not running as it should: a hung board would NOT restart by itself — see the agent\'s log'
        : old ? 'the board\'s hardware watchdog is fed, but an agent before 0.12 left the reset to the kernel, which on Pavel Demin\'s image only raises an interrupt: a hung board does NOT restart by itself — install the agent again (Settings → Receiver → Red Pitaya)'
          : 'the board\'s hardware watchdog is fed, but the agent cannot tell whether it resets the board (not the Zynq\'s own watchdog?) — see the agent\'s log');
  } else if (r && r.watchdog && r.watchdog !== 'off') {
    const W = { armed: ['armed', 'the board\'s hardware watchdog: fed by the agent while it runs; a hung board restarts by itself within about 40 s (agent 0.12)'],
      waiting: ['arms in 2 min', 'the agent arms the hardware watchdog after 2 minutes of running, so an agent that crashes at boot cannot make the board restart over and over'],
      refused: ['not armed', 'this board\'s kernel would not let a clean stop disarm the watchdog (or does not say), so the agent leaves it off — see the agent\'s log'] };
    const [v, t] = W[r.watchdog] || [r.watchdog, ''];
    tile('watchdog', esc(v), t);
  }
  if (r && /^skrf/.test(r.bitstream || '')) {
    const db = (p) => (p > 0 ? `${fmt(Math.min(0, Math.round(200 * Math.log10(p / 32768)) / 10) || 0, 1)} dBFS` : '–');
    // a tile an input (Dan, 2026-12-05: one tile for both wrapped and
    // stretched the row): its peak, and when it last clipped — the newest
    // bucket of the range with clipped windows, "N min ago"
    const ago = (series) => {
      const v = series || [];
      for (let i = v.length - 1; i >= 0; i--) {
        if (v[i] > 0) {
          const s = Math.max(0, Date.now() / 1000 - (x.t[i] + x.step));
          return s < 90 ? 'now' : s < 5400 ? `${Math.round(s / 60)} min ago` : s < 172800 ? `${Math.round(s / 3600)} h ago` : `${Math.round(s / 86400)} d ago`;
        }
      }
      return null;
    };
    for (const [k, peak, bit, series] of [[0, r.peak_in1, 1, g.rp_clip1], [1, r.peak_in2, 2, g.rp_clip2]]) {
      const when = ago(series), sticky = !!(r.clips & bit);
      const note = when ? `<small class="temp hot">clipped ${esc(when)}</small>` : sticky ? '<small class="temp hot">clipped</small>' : '';
      tile(`ADC ${antIn(k)}`, `${db(peak)}${note ? `<br>${note}` : ''}`,
        `IonoSpotter's own bitstream: the input's peak over the last 5 ms${when ? `; it last clipped ${when} (the newest bucket of the range with a clipped 5-ms window — the chart below has them)` : ''}` +
        `${sticky ? '; the board saw a full-scale sample since its last sync' : ''} (a null needs both inputs unclipped)`);
    }
    // the fast variant before 0.7 computed its fast receivers while nobody
    // listened (FASTRX.md "Off is off"): hotter — a reinstall puts 0.7 on
    const oldFast = r.bitstream === 'skrf-fast' && r.bit_version && Number(r.bit_version.split('.')[1]) < 7 && r.bit_version.startsWith('0.');
    tile('bitstream', `decoder${r.bit_version ? ` ${esc(r.bit_version)}` : ''} · ${r.slots || (rb0 && rb0.slots) || 24} slots${r.bitstream === 'skrf-fast' ? ' + 4 fast RX' : ''}` +
      (oldFast ? '<br><small class="temp hot">old — reinstall</small>' : ''),
      oldFast ? 'this fast bitstream computes its fast receivers even while nobody listens, so the board runs hotter: Settings → Receiver → Red Pitaya → Reinstall the agent + IonoSpotter\'s own bitstream with the fast receivers (docs/FASTRX.md)' : 'docs/FPGA.md');
  }
  if (r && r.lag_ms != null) {
    // agent 0.14: a ring that ran over is always seen; before it nearly none was
    const over = r.overruns || 0, near = r.ring_ms > 0 && r.lag_max_ms > r.ring_ms / 2;
    tile('reader', `${near || over ? '<span class="warn">' : ''}${fmt(r.lag_ms)} ms${near || over ? '</span>' : ''}<br>` +
      `<small${over ? ' class="temp hot"' : ''}>${over ? `ran over ${fmt(over)}×` : r.ring_ms > 0 ? `of ${fmt(r.ring_ms)} ms` : 'late'}</small>`,
      `how late the board's reader got to the samples: at worst ${fmt(r.lag_ms, 1)} ms in the last minutes, ${fmt(r.lag_max_ms, 1)} ms since the agent started. ` +
      `The board's memory holds ${r.ring_ms > 0 ? `${fmt(r.ring_ms)} ms` : 'some 250 ms'} at this rate; past that samples are lost and every band starts anew — ${over ? `${fmt(over)}× since the agent started` : 'never since the agent started'}`);
  }
  const rb = status && status.rp_bands;
  if (rb && rb.length) {
    const total = rb.reduce((a, b) => a + b.slots, 0), on = rb.reduce((a, b) => a + (b.on ? b.slots : 0), 0);
    tile('slots on', `${on} of ${total}`, 'IonoSpotter\'s own bitstream: a band IonoSpotter does not use now has its slots off on the board — no DSP, no DMA, no datagram (a thermal guard, a closed band, its schedule, the band rotation)');
  }
  for (const [k, ip] of ((r && r.ips) || []).entries()) {
    const name = `IP ${k ? 'B' : 'A'}`;
    const skrsHere = !k && rb && rb.length && !ip.streaming;   /* SKRS goes out from IP A */
    const what = ip.streaming
      ? `${ip.receivers} × ${fmt((ip.rate || 0) / 1000)} kHz${ip.mbps != null ? `<br><small>${fmt(ip.mbps, 1)} Mb/s</small>` : ''}`
      : skrsHere ? `${ip.mbps != null ? `${fmt(ip.mbps, 1)} <small>Mb/s</small>` : '–'}<br><small>own bitstream</small>` : '<span class="mut">idle</span>';
    tile(name, what, `${ip.host || ''}${ip.client ? ` → ${ip.client}` : ''}${ip.link_mbps ? ` · link ${ip.link_mbps} Mb/s` : ''}` +
      `${ip.overflows ? ` · FIFO overflows ${ip.overflows}` : ''}${ip.orphan_stops ? ` · orphans stopped ${ip.orphan_stops}` : ''}`);
  }
  // the FIFO overflows since the agent started, both IPs — the history below
  const ovf = ((r && r.ips) || []).reduce((a, ip) => (ip.overflows == null ? a : (a || 0) + ip.overflows), null);
  if (ovf != null) {
    tile('overflows', ovf ? `<b class="temp hot">${fmt(ovf)}</b>` : '0',
      'FIFO overflows since the agent started (both IPs): IQ the board dropped before it was sent — the chart below has them by time');
  }
  $('#rp-tiles').innerHTML = tiles.join('');
  const slotsEl = $('#rp-slots');
  slotsEl.hidden = !(rb && rb.length);
  if (rb && rb.length) {
    slotsEl.innerHTML = rb.map((b) => `<span class="rp-slot ${b.on ? 'on' : offClass(b.why)}" title="${esc(b.on ? 'on' : pausedText(b.why === 'unused' ? 'unused' : b.why))}">` +
      `${esc(b.band)}${b.slots > 1 ? ' ×2' : ''} ${b.on ? SkTheme.icon('filled') : `${SkTheme.icon('ring')} ${esc(b.why === 'unused' ? '(nothing decodes it)' : pausedShort(b.why))}`}</span>`).join('');
  }
  const ramp = [[55, css('--ok')], [70, css('--ok')], [78, css('--warn')], [85, css('--bad')]];
  $('#legend-rptemp').innerHTML = '<span><i class="ramp" style="background:linear-gradient(90deg,var(--ok),var(--ok) 35%,var(--warn) 65%,var(--bad))"></i>FPGA, the hottest minute</span>';
  // its restarts (Dan, 2026-12-02): a red ↻ on the temperature's chart —
  // the uptime fell, or both IPs were silent ≥ 90 s and came back
  const boots = (g.rp_boot || []).map((v, i) => [v, i]).filter(([v]) => v > 0);
  const nBoot = boots.reduce((a2, [v]) => a2 + v, 0);
  $('#legend-rptemp').innerHTML += nBoot
    ? `<span><i class="line dash" style="border-color:var(--bad);opacity:1"></i>↻ the board restarted — ${fmt(nBoot)}× in the range</span>`
    : (g.rp_boot && g.rp_boot.some((v) => v != null) ? '<span class="mut">no restart in the range</span>' : '');
  Charts.line($('#chart-rptemp'), x, g.rp_temp || x.t.map(() => null),
    { name: 'FPGA, the hottest minute', color: css('--ok'), ramp, fmtV: (v) => `${fmt(v)} °C`,
      fmtTick: (v) => `${fmt(v)} °C`, height: 110, minSpan: 20, mark: { value: 85, label: 'rated 85 °C' },
      events: boots.map(([v, i]) => ({ i, short: `Red Pitaya restarted${v > 1 ? ` ${fmt(v)}×` : ''}`, label: `${x.label(i)} — the Red Pitaya restarted${v > 1 ? ` (${fmt(v)}×)` : ''}: ` +
        'its uptime fell, or both its IPs did not answer for 90 s or more and then came back (a boot takes ~3 min)' })) });
  const a = g.rp_mbps_a || x.t.map(() => null), b = g.rp_mbps_b || x.t.map(() => null);
  const layers = [{ name: 'IP A', color: Charts.seriesColor(0), values: a }, { name: 'IP B', color: Charts.seriesColor(1), values: b }];
  $('#legend-rpnet').innerHTML = layers.map((l) => `<span><i style="background:${l.color}"></i>${l.name}</span>`).join('') + '<span><i class="line"></i>both</span>';
  Charts.area($('#chart-rpnet'), x, layers, a.map((v, i) => (v == null && b[i] == null ? null : (v || 0) + (b[i] || 0))),
    (v) => `${fmt(v, 1)} Mb/s`, 'Mb/s from the board');
  // the ADC (the skimmer's bitstream only): each input's loudest peak
  const nul = x.t.map(() => null), p1 = g.rp_peak1 || nul, p2 = g.rp_peak2 || nul;
  $('#rp-adc').hidden = !has(p1) && !has(p2);
  if (!$('#rp-adc').hidden) {
    const c1 = Charts.seriesColor(0), c2 = Charts.seriesColor(1);
    $('#legend-rppeak').innerHTML = `<span><i style="background:${c1}"></i>${esc(antIn(0))}</span><span><i style="background:${c2}"></i>${esc(antIn(1))}</span>`;
    Charts.line($('#chart-rppeak'), x, p1, { name: `${antIn(0)}, the loudest peak`, color: c1, fmtV: (v) => `${fmt(v, 1)} dBFS`,
      fmtTick: (v) => `${fmt(v)} dB`, height: 110, minSpan: 20, mark: { value: 0, label: 'full scale (0 dBFS)' },
      more: [{ name: `${antIn(1)}, the loudest peak`, color: c2, values: p2 }] });
  }
  // clipped windows (stacked, left) and the FIFO overflows (right)
  const k1 = g.rp_clip1 || nul, k2 = g.rp_clip2 || nul, ov = g.rp_ovf || nul;
  $('#rp-ev').hidden = !has(k1) && !has(k2) && !has(ov);
  if (!$('#rp-ev').hidden) {
    const evLayers = [{ name: `${antIn(0)} clipped`, color: css('--warn'), values: k1 }, { name: `${antIn(1)} clipped`, color: css('--bad'), values: k2 }];
    $('#legend-rpev').innerHTML = evLayers.map((l) => `<span><i style="background:${l.color}"></i>${esc(l.name)}</span>`).join('') +
      `<span><i class="line" style="border-color:${css('--accent')};opacity:1"></i>FIFO overflows (right)</span>` +
      '<span><i class="line"></i>clipped, both</span>';
    Charts.area($('#chart-rpev'), x, evLayers, k1.map((v, i) => (v == null && k2[i] == null ? null : (v || 0) + (k2[i] || 0))),
      (v) => `${fmt(v)} window${v === 1 ? '' : 's'}`, 'clipped, both inputs',
      { name: 'FIFO overflows', color: css('--accent'), values: ov, fmtV: (v) => fmt(v), fmtTick: (v) => (Number.isInteger(v) ? fmt(v) : '') });
  }
  $('#rp-card-note').textContent = r && r.age_s > 60 ? `the board's last status is ${Math.round(r.age_s)} s old` : '';
}

// ---- the setup guide (Settings → Setup guide; Dan, 2026-11-27: "kolik máš
// antén, pásem, dekodérů… a provést uživatele") ----
// Plain questions → a plan (the stream, each band's receivers and input,
// the modes) shown in words and in the board's diagram → the settings' form
// filled in. Its last step saves by the form's own way (Save and start: the
// checks, the summary of what changes, the restart), or only fills the tabs
// in to be looked over (review first). The call and the locator come first
// (Dan, 2026-12-05): they are what every newcomer has ready.
const WZ_STEPS = ['station', 'radio', 'board', 'ant', 'share', 'stream', 'bands', 'modes', 'server', 'plan'];
// The board step (Dan, 2026-12-14: "source v setup by měl mít podrobně
// rozepsané jednotlivé konfigurace hw"): one card a board from /api/config's
// boards (rp_boards.c — the numbers never typed here), what was found and
// how, Detect it over SSH (rp_manage's probe), and every board side by side.
const WZ_BOARD_SUB = {
  '122-16': 'Red Pitaya\'s SDR board (also sold as SDRlab 122-16) — the board IonoSpotter was made on',
  '125-14': 'the common STEMlab, with the Zynq-7010 chip — not its LL, TI or 4-Input versions',
  '125-14-z20': 'the same STEMlab with the larger Zynq-7020 chip — not its LL, TI or 4-Input versions',
  'trx-duo': 'a Red Pitaya-compatible SDR board, on Franco Venturi\'s image',
};
// a card's title: the Settings → Board list's words (the 125-14 with its chip)
const wzBoardTitle = (b) => (b.key === '125-14' ? 'STEMlab 125-14 (Zynq-7010)' : b.name);
const wzMHz = (hz) => `${+(hz / 1e6).toFixed(2)} MHz`;
const wzStockText = (b) => (b.stock === 'none' ? 'no HPSDR receiver of its own — IonoSpotter\'s bitstream only'
  : `${b.stock_name}: 8 receivers on ${b.stock === 'p1-122' ? 'each of its two IPs' : 'one IP'}, up to ${b.stock_rate_max / 1000} kHz`);
const wzOwnText = (b) => `IonoSpotter's bitstream: ${b.slots} slots, each band its own width` +
  (b.fast ? (b.fast_slots ? `; or ${b.fast_slots} slots + ${b.fast} Fast RX` : `; or the ${b.fast} Fast RX receivers alone, no band`) : '');
// a board found: the agent's word, rp_manage's probe or the last time, or the radios' list (the agent's reply)
const wzRadioBoards = {};
function wzFound() {
  const s = typeof status !== 'undefined' && status && status.rp_board, p = rpG.d && rpG.d.board;
  if (p && p.why && p.why !== 'config' && (p.key || p.why === 'unsupported')) return { key: p.key || '', how: p.why, hw: p.hw };
  if (s && s.from !== 'config' && s.key) return { key: s.key, how: s.from };
  const h = $('#wz-host').value.trim();
  if (wzRadioBoards[h]) return { key: wzRadioBoards[h], how: 'agent' };
  return null;
}
const WZ_HOW = {
  agent: 'IonoSpotter\'s agent on the board says so', hw_rev: 'by its EEPROM and its Zynq chip',
  zynq: 'by its Zynq-7010 chip and the TRX-duo image on its card', image: 'by the TRX-duo image on its card (its EEPROM says STEMlab 125-14)',
  probe: 'by looking at the board over SSH', last: 'as IonoSpotter found it the last time it reached the board',
  guess: 'a guess only — please check it below', conflict: 'its EEPROM and its chip disagree (the chip wins) — please check it below',
};
function wzBoardShow() {
  const f = wzFound(), tab = boardTab();
  const fb = f && f.key ? boardByKey(f.key) : null;
  $('#wz-bd-found').innerHTML = f && f.how === 'unsupported'
    ? `<span class="bad">The board says it is ${esc(f.hw || 'a Red Pitaya')} — a model IonoSpotter does not run (the 125-14 LL, TI and 4-Input, the 125-10, 250-12, 65-16 have other converters).</span>`
    : fb ? `Found: <b>${esc(wzBoardTitle(fb))}</b> — ${esc(WZ_HOW[f.how] || f.how)}.`
    : 'Not found yet: the board\'s own receiver answers the network as every Red Pitaya does.';
  $('#wz-bd-detect').hidden = !!(f && f.how === 'agent');
  $('#wz-bd-pw-l').hidden = !!(rpG.d && rpG.d.connected);
  // nothing picked yet: the board found, unless that is only a guess
  const cur = wzVal('wz-board') || (fb && !['guess', 'conflict'].includes(f.how) ? fb.key : '');
  $('#wz-bd-list').innerHTML = tab.map((b) => `<label class="wz-opt wz-bd"><input type="radio" name="wz-board" value="${esc(b.key)}"${b.key === cur ? ' checked' : ''}>` +
    ` <b>${esc(wzBoardTitle(b))}</b>${fb && fb.key === b.key ? ' <span class="rec">found</span>' : ''}` +
    ` <span class="wz-bd-chk ${b.checked === 'board' ? 'ok' : 'warn'}">${b.checked === 'board' ? 'run on a real one' : 'not yet run on a real one'}</span>` +
    `<small>${esc(WZ_BOARD_SUB[b.key] || '')}<br>${b.adc_bits}-bit ADCs at ${wzMHz(b.adc_hz)} · inputs: ${esc(b.inputs || '')}<br>` +
    `its own receiver: ${esc(wzStockText(b))}<br>${esc(wzOwnText(b))}` +
    `${b.fpga_temp === false ? '<br>no FPGA temperature (its XADC reads 0): the FPGA thermal guard has nothing to go by' : ''}</small></label>`).join('');
  const yes = (v) => (v ? 'yes' : '—');
  const row = (label, fn) => `<tr><th>${label}</th>${tab.map((b) => `<td>${fn(b)}</td>`).join('')}</tr>`;
  $('#wz-bd-table').innerHTML = `<table class="wz-bd-tab"><thead><tr><th></th>${tab.map((b) => `<th>${esc(boardShort(b))}</th>`).join('')}</tr></thead><tbody>` +
    row('chip', (b) => `Zynq-70${b.zynq === 20 ? '20' : '10'}`) +
    row('ADC', (b) => `${b.adc_bits} bit, ${wzMHz(b.adc_hz)}`) +
    row('inputs', (b) => esc(b.inputs || '')) +
    row('its own receiver', (b) => (b.stock === 'none' ? 'none' : `${esc(b.stock_name)}<br>${b.stock === 'p1-122' ? '2 IPs × 8' : '1 IP × 8'}, ≤ ${b.stock_rate_max / 1000} kHz`)) +
    row('IonoSpotter\'s bitstream', (b) => `${b.slots} slots, 48–384 kHz each`) +
    row('… with the fast receivers', (b) => (!b.fast ? '—' : b.fast_slots ? `${b.fast_slots} slots + ${b.fast} Fast RX` : `${b.fast} Fast RX alone, no band`)) +
    row('another program beside it', (b) => (b.stock === 'p1-122' ? 'yes, on its second IP' : '—')) +
    row('two antennas, phasing', () => 'yes') +
    row('FPGA temperature', (b) => yes(b.fpga_temp !== false)) +
    row('S-meter full scale', (b) => `${b.fs_dbm > 0 ? '+' : ''}${b.fs_dbm} dBm`) +
    row('IonoSpotter on a real one', (b) => (b.checked === 'board' ? 'yes' : 'not yet')) +
    '</tbody></table>';
  $('#wz-next').disabled = !cur;
  $('#wz-next').title = cur ? '' : 'pick the board';
}
// Detect it over SSH: rp_manage's connect (the key put there once) and its probe
on('#wz-bd-go', 'click', async () => {
  const msg = $('#wz-bd-msg');
  const typed = $('#wz-host').value.trim();
  const host = typed && typed !== 'auto' ? typed : (rpG.d && rpG.d.host) || '';
  if (!host) { msg.textContent = 'type its address in the step before (or Find it there)'; return; }
  const pw = $('#wz-bd-pw').value;
  $('#wz-bd-go').disabled = true;
  msg.textContent = `looking at ${host}…`;
  try {
    await post('api/redpitaya', new URLSearchParams({ action: 'connect', host, ...(pw ? { password: pw } : {}) }));
    const d = await rpIdle();
    if (!d.connected) {
      msg.textContent = d.need_password ? 'the board asks for its root password — type it beside the button' : d.error || 'the board did not answer';
    } else {
      msg.textContent = '';
      const f = wzFound();
      if (f && f.key) for (const r of document.querySelectorAll('input[name="wz-board"]')) r.checked = r.value === f.key;
    }
  } catch (e) { msg.textContent = e.message; }
  $('#wz-bd-pw').value = RP_PW_DEFAULT;                // typed once, never kept here
  $('#wz-bd-go').disabled = false;
  wzShow();
});
// a step the answers so far leave out
function wzSkip(step) {
  const src = wzVal('wz-src'), b = boardNow();
  if (step === 'board' || step === 'stream') return src !== 'hpsdr-p1';
  // another program beside this spotter: only on a second IP (Pavel Demin's 122.88 receiver's)
  if (step === 'share') return src !== 'hpsdr-p1' || (!!b && b.stock !== 'p1-122');
  if (step === 'ant') return src === 'hub';
  if (step === 'server') return !wzSrvAsked(src);
  // the fast receivers alone (a Zynq-7010's fast variant): no band, nothing to decode
  if (step === 'bands' || step === 'modes') return src === 'hpsdr-p1' && wzVal('wz-stream') === 'skrs-fast' && !!b && !b.fast_slots;
  return false;
}
// the guide's slots: the board's bitstream, or its fast variant's beside the fast receivers
const wzSlots = (st) => { const b = boardNow(); return st.fast ? (b ? b.fast_slots : 16) : (b ? b.slots : 24); };
// the IonoSpotter Panorama a new spotter is offered: asked, nothing chosen
// for them, the spots and the RX one decision (Dan, 2026-12-27; both were
// ticked in advance before)
// (the address is a preset, config.h SKIM_HD_SERVER_URL: it fills the field, the file keeps none)
const panoPreset = () => (cfg.data && cfg.data.panorama) || '';
const panoAnswered = () => !!((pano.d && pano.d.answer) || (cfg.data && cfg.data.values['server.url']));
// SKRS, each band as wide as its CW and digital part (docs/FPGA.md "Why"): its rate
const WZ_FIT = { '160m': 48000, '80m': 192000, '60m': 48000, '40m': 96000, '30m': 96000, '20m': 192000, '17m': 48000, '15m': 192000,
  '12m': 48000, '10m': 384000, '6m': 384000 };
const WZ_BANDS = SEG_BANDS.map((b) => b[0]);
const WZ_CPU = { cw: 0.13, rtty: 0.075, ft8: 0.12, ft4: 0.08, js8: 0.03, wspr: 0.02, jtty: 0.03, ohf: 0.03 };   // cores a band at 96 kHz, rough
let wzAt = 0, wzAuto = false;
const wzVal = (name) => (document.querySelector(`input[name="${name}"]:checked`) || {}).value;
// shared with another program: asked only where the board has a second IP to leave it
let wzAlone = '';                                    // the stream chosen before "another program uses it too" took it away
const wzShared = () => wzVal('wz-share') === '1' && !wzSkip('share');
function wzState() {
  return {
    src: wzVal('wz-src'), host: $('#wz-host').value.trim() || 'auto', ant: Number(wzVal('wz-ant')),
    phase: wzVal('wz-ph') === '1', share: wzShared(),
    bands: wzSkip('bands') ? [] : [...document.querySelectorAll('#wz-bands input:checked')].map((c) => c.value),
    rate: Number(wzVal('wz-rate')), eng: wzVal('wz-eng'),
    // the receiver (Dan, 2026-11-30: the guide chose it by itself): SKRS only
    // with the board this skimmer's alone
    stream: wzShared() ? 'p1' : (wzVal('wz-stream') || 'p1').replace(/-fast$/, ''), skw: wzVal('wz-skw') || 'fit',
    fast: !wzShared() && wzVal('wz-stream') === 'skrs-fast',
    modes: Object.fromEntries(MX_MODES.map(([k]) => [k, !!(document.querySelector(`#wz-modes input[value="${k}"]`) || {}).checked])),
    n1: $('#wz-n1').value.trim(), n2: $('#wz-n2').value.trim(),
    call: $('#wz-call').value.trim().toUpperCase(), loc: $('#wz-loc').value.trim().toUpperCase(),
    srv: { said: !!wzVal('wz-srv'), on: wzVal('wz-srv') === '1', url: $('#wz-srv-url').value.trim(), name: $('#wz-srv-name').value.trim(),
           wf: wzVal('wz-srv') === '1' && !wzSrvSpots },
  };
}
// how many may watch at once and the server's upload cap: the form's
// Visitors → Access and server.kbps (what Measure the connection filled in)
function wzSrvCap() {
  const on = $('[name="access.enabled"]'), num = (n, d) => {
    const e = $(`[name="${n}"]`), v = e && e.value.trim();
    return v === '' || v == null ? d : Number(v) || 0;
  };
  const acc = !on || on.checked;
  return { users: acc ? num('access.users', 20) : 0, perIp: acc ? num('access.per_ip', 1) : 0, kbps: num('server.kbps', 0) };
}
// what is wrong with the server's fields ('' = nothing) — config.c's rules
// a worker's spots go out through its hub; a test signal's stations are not on the air: never sent (synthetic_mute, headless_main.c)
const wzSrvAsked = (src) => src === 'hpsdr-p1';
let wzSrvSpots = false;                               // shared now with the waterfall off (Settings): the guide leaves it so
function wzSrvBad(s) {
  if (!s.said) return 'choose one: share, or not now';
  if (!s.on) return '';
  if (!/^wss?:\/\/[^\s"'<>/]+/i.test(s.url) || s.url.length > 200) return 'the Panorama address is wss://host/up';
  return '';
}
function wzPlan(st) {
  const rp = st.src === 'hpsdr-p1', per = rp && st.ant === 2 && st.phase ? 2 : 1, n = st.bands.length;
  // the board's own receiver: two IPs of 8 (4 at 384 kHz) on a 122.88-16, one on a 125-MHz board — shared, nothing left there
  const ipCap = st.rate === 384000 ? 4 : 8, p1Cap = twoIps() ? (st.share ? 1 : 2) * ipCap : st.share ? 0 : ipCap, need = n * per;
  const stream = rp ? st.stream : 'p1';
  const fits = !rp || need <= (stream === 'skrs' ? wzSlots(st) : p1Cap);
  // a band's own rate (SKRS fitted) and its centre: the segment from the band's low edge
  const rateOf = (name) => (rp && stream === 'skrs' && st.skw === 'fit' && WZ_FIT[name]) || st.rate;
  const bands = [];
  let a = 0;
  for (const name of st.bands) {
    let ip = 'a', input = 1;
    if (rp && stream === 'skrs') input = per === 2 ? 12 : 1;
    else if (rp && per === 2) {
      if (st.share) input = 12;                       // both antennas on IP A, IP B left to the other program
      else ip = 'ab';                                 // one receiver on each IP
    } else if (rp && !st.share && a >= ipCap && twoIps()) ip = 'b';
    if (rp) a += per === 2 && st.share ? 2 : 1;
    const r = rateOf(name), seg = SEG_BANDS.find((b) => b[0] === name);
    bands.push({ name, ip, input, rate: r !== st.rate ? r : 0, hz: seg && r !== st.rate ? Math.round(seg[1] + (r * 91) / 96 / 2) : 0 });
  }
  const cpu = st.bands.reduce((sum, name) => sum + Object.entries(WZ_CPU).reduce((t, [k, c]) => t + (st.modes[k]
    ? c * (k === 'cw' && st.eng === 'v4' ? 3 : 1) * (k === 'cw' || k === 'rtty' ? (rateOf(name) / 96000) * (per === 2 ? 1.3 : 1) : 1) : 0), 0), 0);
  return { stream, fast: rp && stream === 'skrs' && st.fast, bands, fits, need, cap: stream === 'skrs' ? wzSlots(st) : p1Cap, per, cpu, p1Cap };
}
function wzShow() {
  const st = wzState(), step = WZ_STEPS[wzAt];
  for (const s of document.querySelectorAll('.wz-step')) s.hidden = s.dataset.step !== step;
  $('#wz-step-n').textContent = `${wzAt + 1} of ${WZ_STEPS.length}`;
  $('#wz-back').disabled = wzAt === 0;
  $('#wz-next').textContent = step === 'plan' ? 'Save and start' : 'Next';
  $('#wz-next').disabled = false;
  $('#wz-next').title = '';
  $('#wz-review').hidden = step !== 'plan';
  $('#wz-host-l').hidden = st.src !== 'hpsdr-p1';
  $('#wz-find-b').hidden = st.src !== 'hpsdr-p1';
  $('#wz-n2-l').hidden = st.ant !== 2;
  $('#wz-phase-q').hidden = st.ant !== 2;
  const plan = wzPlan(st);
  // the receiver: SKRS only with the board this skimmer's alone
  const skIn = document.querySelector('input[name="wz-stream"][value="skrs"]');
  const faIn = document.querySelector('input[name="wz-stream"][value="skrs-fast"]');
  skIn.disabled = st.share;
  faIn.disabled = st.share;
  $('#wz-skrs-l').classList.toggle('dis', st.share);
  $('#wz-fast-l').classList.toggle('dis', st.share);
  if (st.share && (skIn.checked || faIn.checked)) {   // … and back to what was chosen, once the board is this spotter's again
    wzAlone = wzVal('wz-stream');
    document.querySelector('input[name="wz-stream"][value="p1"]').checked = true;
  } else if (!st.share && wzAlone) {
    (wzAlone === 'skrs-fast' ? faIn : skIn).checked = true;
    wzAlone = '';
    wzShow();
    return;
  }
  if (step === 'board') wzBoardShow();
  // the board (docs/BOARDS.md): its own receiver's name and size, its bitstream's slots
  const wbd = boardNow(), p1In = document.querySelector('input[name="wz-stream"][value="p1"]');
  const p1Sub = $('#wz-p1-sub');
  if (p1Sub && !p1Sub.dataset.orig) p1Sub.dataset.orig = p1Sub.innerHTML;
  $('#wz-p1-name').textContent = !wbd || wbd.key === '122-16' ? 'Pavel Demin\'s original' : stockName(wbd).replace(/^the /, 'The ');
  if (p1Sub) p1Sub.innerHTML = !wbd || wbd.key === '122-16' ? p1Sub.dataset.orig
    : wbd.stock === 'none' ? `the ${esc(wbd.name)} has none — IonoSpotter's own bitstream only`
    : `nothing to install — the board as it comes; 8 receivers on its one IP, up to ${wbd.stock_rate_max / 1000} kHz, one width for every band`;
  const noStock = !!wbd && wbd.stock === 'none';
  p1In.disabled = noStock;
  $('#wz-p1-l').classList.toggle('dis', noStock);
  if (noStock && p1In.checked && !st.share) skIn.checked = true;
  $('#wz-skrs-n').textContent = String((wbd || { slots: 24 }).slots);
  $('#wz-skrs-back').textContent = !wbd || wbd.key === '122-16' ? 'Pavel Demin\'s receiver' : wbd.stock === 'none' ? 'the card\'s own start' : stockName(wbd);
  // the fast variant (FASTRX.md): beside 16 slots, or alone on a Zynq-7010
  $('#wz-fast-l').hidden = !!wbd && !wbd.bit_fast;
  const fs = wbd ? wbd.fast_slots : 16, fn = (wbd && wbd.fast) || 4;
  $('#wz-fast-sub').innerHTML = fs
    ? `${fs} slots for the bands + ${fn} fast receivers of their own (Fast RX in the menu): each from both antennas, phased on the board, heard with about a tenth of the waterfall's delay. Fewer bands than without them; installed by the guide as the bitstream above`
    : `<b>the ${fn} fast receivers alone</b>: on this board's Zynq-7010 no band slot fits beside them — nothing is decoded or spotted, the board is a receiver to listen to (Fast RX ↗, each from both antennas, phased on the board). A choice for listening, not for a spotter`;
  // the inputs, where they matter
  $('#wz-ant-note').innerHTML = wbd && st.src === 'hpsdr-p1' && wbd.inputs
    ? `<span class="${/1 MΩ/.test(wbd.inputs) ? 'warn' : 'mut'}">${esc(boardShort(wbd))}: ${esc(wbd.inputs)}.</span>` : '';
  if (step === 'stream') {
    const p1need = st.bands.length * plan.per;
    $('#wz-rec-skrs').hidden = st.share;             // the one recommended (Dan, 2027-01-01), where it can be had
    $('#wz-stream-note').innerHTML = st.share ? 'The board is shared (the step before): Pavel Demin\'s receiver keeps its second IP for the other program.'
      : plan.fast && !plan.cap ? '<span class="warn">With the fast receivers alone this spotter decodes no band and sends no spot.</span>'
      : st.stream === 'p1' && p1need > plan.p1Cap ? `<span class="warn">${p1need} receivers for the bands chosen now — more than ${esc(stockName())}'s ${plan.p1Cap}: IonoSpotter's own bitstream takes up to ${wzSlots({ fast: false })}.</span>` : '';
  }
  $('#wz-skw-q').hidden = st.stream !== 'skrs' || st.src !== 'hpsdr-p1';
  $('#wz-rate-q').hidden = st.stream === 'skrs' && st.src === 'hpsdr-p1' && st.skw === 'fit';
  if (step === 'bands') {
    $('#wz-cap').innerHTML = st.src !== 'hpsdr-p1' ? '' : plan.fits
      ? `${plan.need} of ${plan.cap} ${plan.stream === 'skrs' ? 'slots of IonoSpotter\'s own bitstream' : `receivers${st.share ? ' of the first IP' : ''}`}` +
        `${plan.per === 2 ? ' — a band on both antennas takes two' : ''}`
      : `<span class="bad">${plan.need} receivers needed, ${st.share ? `8 left beside the other program${plan.per === 2 ? ' (4 bands on both antennas)' : ''}`
        : plan.stream === 'skrs' ? `${plan.cap} at most` : `${esc(stockName())} has ${plan.p1Cap} — take some bands off, or go back and choose IonoSpotter's own bitstream (${wzSlots({ fast: false })})`}</span>`;
  }
  $('#wz-srv-f').hidden = !st.srv.on;
  $('#wz-srv-wf-f').hidden = !st.srv.wf;
  if (step === 'server') {
    // the name follows the locator's square until typed in
    const nm = $('#wz-srv-name');
    if (nm.dataset.auto === '1') nm.value = st.loc.slice(0, 4);
    const bad = wzSrvBad(st.srv);
    const cap = wzSrvCap(), was = !!($('[name="server.enabled"]') || {}).checked, p = pano.d || {};
    $('#wz-srv-no').textContent = was ? 'the sharing stops; what was sent stays on the Panorama until its time is up'
      : `nothing goes out${p.answer !== 'later' && panoAnswered() ? '' : p.answer === 'later' ? '; the page asks one last time later'
        : `; the page asks once more in ${p.again_days || 30} days, then never`}`;
    $('#wz-srv-cap').innerHTML = `At once: <b>${cap.users ? `${cap.users} viewer${cap.users === 1 ? '' : 's'}` : 'no limit'}</b>` +
      `${cap.users && cap.perIp ? `, ${cap.perIp} from one address` : ''} — here and through the Panorama alike ` +
      `(Visitors → Access; it takes the same number). Upload to it: <b>${cap.kbps ? `${cap.kbps} kbit/s at most` : 'no cap'}</b>.`;
    $('#wz-srv-note').innerHTML = !st.srv.said ? 'Choose one to go on. Either can be changed later in Settings → Spots out → IonoSpotter Panorama.'
      : bad ? `<span class="bad">${esc(bad)}</span>`
      : !st.srv.on ? 'Settings → Spots out → IonoSpotter Panorama turns it on whenever you like.'
      : `${wzSrvSpots ? 'Now the spots alone are shared, as set in Settings → Spots out; the guide leaves the waterfall off. ' : ''}On the Panorama as <b>${esc(st.call || 'your call')}</b>${st.srv.name ? ` · ${esc(st.srv.name)}` : ''}. The first connection binds the call to this ` +
        'installation (its key in the state directory); after a reinstall the Panorama\'s manager releases it. Only released versions take part.';
    $('#wz-next').disabled = !!bad;
    $('#wz-next').title = bad;
  }
  if (step === 'modes') $('#wz-cpu').textContent = `≈ ${plan.cpu.toFixed(1)} CPU cores for ${st.bands.length} band${st.bands.length === 1 ? '' : 's'} (a rough figure; Statistics shows the real one)`;
  if (step === 'plan') {
    const rp = st.src === 'hpsdr-p1', li = [];
    if (!rp) li.push(st.src === 'hub' ? 'The bands come from the hub — it decides them; this PC decodes.' : 'A test without a radio: a synthetic CW and RTTY signal.');
    if (rp) {
      const wbd = boardNow();
      li.push(`The ${wbd ? esc(wbd.name) : 'Red Pitaya'} at <b>${esc(st.host)}</b>, with <b>${plan.stream === 'skrs' ? `IonoSpotter's own bitstream (${plan.fast ? (plan.cap ? `${plan.cap} slots + ${(wbd && wbd.fast) || 4} fast receivers` : `the ${(wbd && wbd.fast) || 4} fast receivers alone — no band`) : `${plan.cap} slots`})` : `${esc(stockName(wbd || undefined))} (Protocol 1)`}</b>` +
        `${wzFpga(plan).need ? ' — <b>the guide installs it on the board</b> (below)' : plan.stream === 'skrs' ? ' — already on the board' : ' — nothing to install'}.`);
      if (plan.fast && !plan.cap) li.push(st.ant === 2 ? 'Both antennas reach every fast receiver, phased on the board as each listener chooses.' : 'One antenna, on IN1.');
      else li.push(st.ant === 2 ? (st.phase ? `Both antennas on every band, combined (phasing) — ${st.share ? 'both on the board\'s first IP, two of its receivers per band; the second IP stays for the other program' : plan.stream === 'skrs' ? 'two slots per band' : 'one receiver on each IP per band'}.`
        : 'Two antennas, each band on IN1 for now — choose a band\'s antenna in Bands & modes → antenna.') : 'One antenna, on IN1.');
    }
    const own = plan.bands.filter((b) => b.rate);
    if (plan.fast && !plan.cap) li.push('No band, nothing decoded: the fast receivers are listened to in <b>Fast RX</b> (the menu).');
    else li.push(`${st.bands.length} band${st.bands.length === 1 ? '' : 's'}: <b>${st.bands.map(esc).join(', ') || 'none'}</b>, ` +
      (own.length ? `each its own width: ${plan.bands.map((b) => `${esc(b.name)} ${(b.rate || st.rate) / 1000} k`).join(', ')}.` : `${st.rate / 1000} kHz each.`));
    if (!(plan.fast && !plan.cap)) li.push(`Decoded: <b>${MX_MODES.filter(([k]) => st.modes[k]).map(([, l]) => l).join(', ') || 'nothing'}</b>${st.modes.cw ? `, CW with ${st.eng === 'v4' ? 'v4.1 DeepCW' : 'v3.1'}` : ''} — about ${plan.cpu.toFixed(1)} CPU cores. Per band and with schedules: Bands & modes → Modes and schedules.`);
    li.push(st.call ? `Spots under <b>${esc(st.call)}</b>${st.loc ? ` from ${esc(st.loc)}` : ''}.` : '<span class="bad">No call yet — the spots need one.</span>');
    if (st.src === 'mock') li.push('Nothing is sent out — not to PSK Reporter, the RBN, a Panorama or any other service: these stations are not on the air.');
    if (wzSrvAsked(st.src)) {
      li.push(st.srv.on ? `The spots also to the <b>IonoSpotter Panorama</b> at ${esc(st.srv.url.replace(/^wss?:\/\//i, '').replace(/\/up$/, ''))}` +
        `${st.srv.name ? ` as “${esc(st.srv.name)}”` : ''}${st.srv.wf ? (() => { const c = wzSrvCap(); return `, the waterfall shared through it (${c.users ? `${c.users} viewer${c.users === 1 ? '' : 's'} at once, with this page's` : 'no limit on viewers'}${c.kbps ? `, ${c.kbps} kbit/s at most` : ''})`; })() : ''}.`
        : 'Not on an IonoSpotter Panorama.');
    }
    if (rp && !plan.fits) li.push('<span class="bad">Too many bands for the receivers — go back and take some off.</span>');
    $('#wz-plan').innerHTML = `<ul>${li.map((x) => `<li>${x}</li>`).join('')}</ul>`;
    $('#wz-diagram').innerHTML = rp ? wzDiagram(st, plan) : '';
    const fp = rp ? wzFpga(plan) : { need: false };
    $('#wz-fpga').hidden = !fp.need;
    if (fp.need) {
      $('#wz-fpga-what').innerHTML = fp.known
        ? `The board runs <b>${esc(rpBitName(fp.has))}</b>; this plan needs <b>${esc(rpBitName(fp.want))}</b>.`
        : `This plan needs <b>${esc(rpBitName(fp.want))}</b> on the board (not there, or the board not reached yet).`;
      $('#wz-fpga-pw-l').hidden = !!(rpG.d && rpG.d.connected);
    }
    // Save and start needs a plan that can run: a call, and bands that fit the board (the red lines above say so);
    // "review first" stays, as before
    const why = !st.call ? 'the spots need a call — the first step' : rp && !plan.fits ? 'too many bands for the receivers — go back and take some off'
      : wzSrvAsked(st.src) && wzSrvBad(st.srv) ? `${wzSrvBad(st.srv)} — the step before` : '';
    $('#wz-next').disabled = !!why;
    $('#wz-next').title = why;
  }
}
// the bitstream the plan needs vs what the board runs (Dan, 2026-12-04: a
// bitstream other than the installed one is installed by the guide itself;
// the fast variant is the stream step's third choice since 2026-12-14)
const rpG = rp;                                      // the module's rp (a block below shadows the name)
function wzFpga(plan) {
  const d = rpG.d, b = (d && d.board) || {}, known = !!(d && d.connected);
  const want = plan.stream === 'skrs' ? (plan.fast ? 'ionospotter-fast' : 'ionospotter') : 'stock';
  const has = b.installed && /^ionospotter(-fast)?$/.test(b.fpga || '') ? b.fpga : 'stock';
  // Pavel Demin's receiver: nothing to do unless the board runs ours; SKRS: unless it is there
  const need = want !== 'stock' ? !(known && has === want) : known && has !== 'stock';
  return { want, has, known, need };
}
const rpIdle = async () => {                          // the board's job (connect, install) done
  for (let i = 0; i < 600; i++) {
    rpG.d = await getJSON('api/redpitaya');
    if (!rpG.d.job) return rpG.d;
    rpRender();
    await new Promise((r) => setTimeout(r, 1000));
  }
  throw new Error('the Red Pitaya does not answer');
};
// connect (the root password once, never kept) if needed, then install the
// agent with the bitstream the plan needs and wait for it; Settings →
// Receiver shows its steps. → true when the board has it
async function wzInstallFpga(host, pw, fpga) {
  const say = (t, bad) => { $('#rp-state').textContent = t; $('#rp-state').classList.toggle('bad', !!bad); };
  try {
    let d = await rpIdle();
    if (!d.connected) {
      if (!host || host === 'auto') host = d.host || '';
      if (!host) { say('the guide: put the board\'s address in Hosts, then Install the agent', true); return false; }
      await post('api/redpitaya', new URLSearchParams({ action: 'connect', host, ...(pw ? { password: pw } : {}) }));
      d = await rpIdle();
      if (!d.connected) { rpRender(); return false; }
    }
    await post('api/redpitaya', new URLSearchParams({ action: 'install', fpga }));
    d = await rpIdle();                              // a minute or so: the card shows each step
    rpRender();
    if (d.error) return false;
  } catch (e) { say(e.message, true); return false; }
  rpRefresh();
  return true;
}
// the plan's diagram: the board drawn as it would be (the form's own fields
// stand in for a moment, then go back)
function wzDiagram(st, plan) {
  const keep = { stream: $('[name="rp.stream"]').value, mode: $('[name="rp.mode"]').value, type: $('[name="radio.type"]').value, rate: $('[name="radio.rate"]').value };
  $('[name="rp.stream"]').value = plan.stream; $('[name="rp.mode"]').value = 'p1'; $('[name="radio.type"]').value = 'hpsdr-p1';
  $('[name="radio.rate"]').value = String(st.rate);
  const svg = boardSvg(plan.bands.map((b) => ({ ...b, on: true })));
  $('[name="rp.stream"]').value = keep.stream; $('[name="rp.mode"]').value = keep.mode; $('[name="radio.type"]').value = keep.type;
  $('[name="radio.rate"]').value = keep.rate;
  return svg;
}
function wzOpen() {
  if (!cfg.data) return;
  rpRefresh();                                       // what the board runs, for the plan
  const f = (n) => ($(`[name="${n}"]`) || {}).value || '';
  const on = readBands().filter((b) => b.on);
  const src = f('radio.type') || 'hpsdr-p1';
  for (const r of document.querySelectorAll('input[name="wz-src"]')) r.checked = r.value === src;
  $('#wz-host').value = (f('radio.host').split(',')[0] || '').split('@')[0].trim();
  const two = on.some((b) => b.ip === 'ab' || b.input === 12 || b.input === 2) || !!f('rp.in2_name');
  for (const r of document.querySelectorAll('input[name="wz-ant"]')) r.checked = r.value === (two ? '2' : '1');
  const ph = on.some((b) => !timeOnly(b) && (b.ip === 'ab' || b.input === 12));
  for (const r of document.querySelectorAll('input[name="wz-ph"]')) r.checked = r.value === (ph || !two ? '1' : '0');
  $('#wz-n1').value = f('rp.in1_name');
  $('#wz-n2').value = f('rp.in2_name');
  const busyB = rp.d && rp.d.ips && rp.d.ips[1] && rp.d.ips[1].state === 'busy' && !on.some((b) => b.ip === 'b' || b.ip === 'ab');
  for (const r of document.querySelectorAll('input[name="wz-share"]')) r.checked = r.value === (busyB ? '1' : '0');
  const skrsNow = /^skrs(-fast)?$/.test(f('rp.stream'));
  // a new spotter: IonoSpotter's own bitstream (Dan, 2027-01-01); a running one keeps what it has
  for (const r of document.querySelectorAll('input[name="wz-stream"]')) r.checked = r.value === (skrsNow ? f('rp.stream') : f('feed.call') ? 'p1' : 'skrs');
  wzAlone = '';
  // the board: the form's, else the one found (the board step draws its cards)
  $('#wz-bd-list').innerHTML = '';
  $('#wz-bd-msg').textContent = '';
  const bk = f('rp.board') || (boardFound() || {}).key || '';
  if (bk) $('#wz-bd-list').innerHTML = `<input type="radio" name="wz-board" value="${esc(bk)}" checked hidden>`;
  for (const r of document.querySelectorAll('input[name="wz-skw"]')) r.checked = r.value === (!skrsNow || on.some((b) => b.rate) ? 'fit' : 'one');
  const names = new Set(on.map((b) => b.name.replace(/-\d+$/, '')));
  $('#wz-bands').innerHTML = WZ_BANDS.map((n) => `<label><input type="checkbox" value="${n}"${names.size ? (names.has(n) ? ' checked' : '') : n !== '6m' && n !== '60m' ? ' checked' : ''}> ${n}</label>`).join('');
  for (const r of document.querySelectorAll('input[name="wz-rate"]')) r.checked = r.value === String(Number(f('radio.rate')) === 192000 ? 192000 : 96000);
  const any = (k) => !on.length || on.some((b) => b[k]);
  const tips = { cw: 'Morse', rtty: '45.45 Bd', ft8: '15 s cycles', ft4: '7.5 s cycles', js8: 'all 4 speeds', wspr: 'beacons, 2 min', jtty: 'WSJT-X 3.3 keyboard', ohf: 'open-hf-2800 data' };
  $('#wz-modes').innerHTML = MX_MODES.map(([k, l]) => `<label><input type="checkbox" value="${k}"${any(k) ? ' checked' : ''}> ${l}<small>${tips[k]}</small></label>`).join('');
  for (const r of document.querySelectorAll('input[name="wz-eng"]')) r.checked = r.value === (!f('feed.call') || f('decode.engine') === 'v4' ? 'v4' : 'v3');   /* a new spotter: DeepCW (Dan, 2026-12-04) */
  $('#wz-call').value = f('feed.call');
  $('#wz-loc').value = f('station.locator');
  // the Panorama: as the config has it; off = "not now" once it was answered
  // (here, on the page's card, or it was shared once and turned off), else
  // nothing chosen
  const chk = (n) => !!($(`[name="${n}"]`) || {}).checked;
  const srv = chk('server.enabled') ? '1' : panoAnswered() ? '0' : '';
  for (const r of document.querySelectorAll('input[name="wz-srv"]')) r.checked = r.value === srv;
  wzSrvSpots = chk('server.enabled') && !chk('server.waterfall');
  $('#wz-srv-url').value = f('server.url') || panoPreset();
  $('#wz-srv-name').value = f('server.name') || (f('station.locator') || '').slice(0, 4).toUpperCase();
  $('#wz-srv-name').dataset.auto = !f('server.name') ? '1' : '';
  panoFill();
  speedPoll(false);                                  // the last measurement, if any
  wzAt = 0;
  wzShow();
  $('#wizard').showModal();
}
function wzApply() {
  const st = wzState(), plan = wzPlan(st);
  const set = (n, v) => { const e = $(`[name="${n}"]`); if (e) { e.value = v; } };
  set('radio.type', st.src);
  if (st.src === 'hpsdr-p1') {
    const cur = $('[name="radio.host"]').value, ppm = /@([+-]?[\d.]+)/.exec(cur);
    set('radio.host', st.host === 'auto' ? 'auto' : `${st.host}${ppm && cur.startsWith(st.host) ? `@${ppm[1]}` : ''}`);
    set('rp.stream', plan.fast ? 'skrs-fast' : plan.stream);
    // the board as the guide's step named it: no "auto" left (a stock reply cannot tell them apart)
    if (wzVal('wz-board')) { set('rp.board', wzVal('wz-board')); }
    if (plan.fast) {
      const e = $('[name="fastrx.enabled"]');
      if (e && !e.checked) { e.checked = true; e.dispatchEvent(new Event('change', { bubbles: true })); }
    }
    set('rp.mode', 'p1');
    set('rp.b_rate', '');
  } else if (st.src === 'hub') set('radio.host', st.host === 'auto' ? 'auto' : st.host);
  set('radio.rate', String(st.rate));
  set('rp.in1_name', st.n1);
  set('rp.in2_name', st.ant === 2 ? st.n2 : '');
  if (st.modes.cw) set('decode.engine', st.eng);
  set('feed.call', st.call);
  set('station.locator', st.loc);
  if (wzSrvAsked(st.src)) {
    const tick = (n, v) => { const e = $(`[name="${n}"]`); if (e) { e.checked = v; e.dispatchEvent(new Event('change', { bubbles: true })); } };
    tick('server.enabled', st.srv.on);
    if (st.srv.on) {
      set('server.url', st.srv.url);
      set('server.name', st.srv.name);
      tick('server.waterfall', st.srv.wf);   // viewers and upload cap: Access and Measure the connection
    }
  }
  rpLayout();
  const want = new Map(plan.bands.map((b) => [b.name, b]));
  const list = readBands().map((b) => {
    const w = want.get(b.name);
    if (!w) return { ...b, on: false };
    return { ...b, on: true, ip: w.ip, input: w.input, rate: w.rate, khz: w.hz ? fmtKhz(w.hz / 1000, null, ' ') : '',
             ...Object.fromEntries(MX_MODES.map(([k]) => [k, st.modes[k]])), engine: '' };
  });
  for (const [name, w] of want) {                    // a band not in the list yet (another rate's segments)
    if (!list.some((b) => b.name === name)) list.push({ seg: false, def: 0, name, khz: w.hz ? fmtKhz(w.hz / 1000, null, ' ') : '', ...defModes(), ...Object.fromEntries(MX_MODES.map(([k]) => [k, st.modes[k]])), on: true, ip: w.ip, input: w.input, rate: w.rate, worker: '' });
  }
  drawBands(withSegments(list, st.rate));
  setDirty(true);
  for (const p of ['station', 'receiver', 'bands', 'decoders', ...(wzSrvAsked(st.src) ? ['spots'] : [])]) {
    const b = document.querySelector(`#set-tabs button[data-pane="${p}"]`);
    if (b) b.classList.add('chg');
  }
  const fp = st.src === 'hpsdr-p1' ? wzFpga(plan) : { need: false };
  const doFpga = fp.need && $('#wz-fpga-do').checked;
  const pw = $('#wz-fpga-pw').value;
  $('#wz-fpga-pw').value = RP_PW_DEFAULT;               // typed once, never kept here
  $('#wizard').close();
  return doFpga ? { host: st.host, pw, fpga: fp.want } : null;   // what is left to do on the board
}
// The guide's end. The form is filled in either way; then the bitstream the
// plan needs goes on the board (when asked), and with "Save and start" the
// form saves by its own way — its checks, the summary of what changes, the
// restart. A board that did not take the bitstream: nothing is saved, the
// form stays filled in.
async function wzFinish(save) {
  // "not now" said for the first time: kept by the station, so neither the
  // guide nor the page takes it for never asked
  const sv = wzState().srv, p = pano.d;
  if (wzSrvAsked(wzVal('wz-src')) && sv.said && !sv.on && p && !p.on && !panoAnswered()) panoAnswer('later').catch(() => {});
  const inst = wzApply(), msg = $('#set-msg');
  if (inst) {
    showPane('receiver');
    if (save) msg.textContent = 'the guide: installing on the Red Pitaya (Receiver) — then it saves';
    const ok = await wzInstallFpga(inst.host, inst.pw, inst.fpga);
    if (!save) return;
    if (!ok) { msg.textContent = 'the guide: not saved — the Red Pitaya did not take the bitstream (Receiver says why); then Save and restart'; return; }
    msg.textContent = '';
  }
  showPane('bands');
  if (!save) return;
  const f = $('#settings');
  if (f.requestSubmit) f.requestSubmit(); else $('#set-save').click();
}
on('#wz-review', 'click', () => wzFinish(false));
on('#wz-open', 'click', wzOpen);
on('#wz-close', 'click', () => $('#wizard').close());
on('#wz-back', 'click', () => {
  if (wzAt === 0) return;
  do { wzAt--; } while (wzAt > 0 && wzSkip(WZ_STEPS[wzAt]));
  wzShow();
});
on('#wz-next', 'click', () => {
  if (WZ_STEPS[wzAt] === 'plan') { wzFinish(true); return; }
  do { wzAt++; } while (wzAt < WZ_STEPS.length - 1 && wzSkip(WZ_STEPS[wzAt]));   // a worker has no antennas nor a board of its own
  wzShow();
});
on('#wizard', 'change', wzShow);
on('#wizard', 'input', (e) => {
  if (e.target.classList && e.target.classList.contains('upper')) e.target.value = e.target.value.toUpperCase();
  if (e.target.id === 'wz-srv-name') e.target.dataset.auto = '';    // typed: no longer the locator's square
  if (e.target.closest && e.target.closest('[data-step="server"]')) wzShow();
});

// ---- the clock's ppm measured against the RBN (Receiver → Clock ppm) ----
let ppmTimer = 0;
const ppmNow = () => {                               // the ppm in force for the first radio
  const h = ($('[name="radio.host"]').value.split(',')[0] || '').trim(), at = /@([+-]?[\d.]+)/.exec(h);
  return at ? Number(at[1]) : Number(($('[name="radio.clock_ppm"]').value || '0').replace(',', '.')) || 0;
};
function ppmShow(d) {
  clearTimeout(ppmTimer);
  const st = $('#ppm-state');
  if (!d || !st) return;
  const left = Math.max(0, d.ends - Date.now() / 1000);
  $('#ppm-stop').hidden = !d.running;
  $('#ppm-start').disabled = d.running || !(cfg.data && cfg.data.may_change);
  const has = d.suggested_ppm != null;
  st.className = d.error ? 'bad' : 'mut';
  st.textContent = d.error ? d.error
    : !d.started ? ''
    : `${d.running ? `${Math.ceil(left / 60)} min left · ` : 'done · '}${d.rbn_spots} RBN spots, ${d.own_spots} of ours, ${d.pairs} pairs` +
      (has ? ` · this spotter ${d.offset_ppm >= 0 ? '+' : ''}${d.offset_ppm.toFixed(2)} ± ${d.error_ppm.toFixed(2)} ppm off the RBN (now ${d.ppm_now.toFixed(2)})`
        : d.pairs < 20 ? ' — 20 pairs at least for a figure' : '');
  const use = $('#ppm-use');
  use.hidden = !has || d.running || Math.abs(d.offset_ppm) < 0.1;
  if (has) use.textContent = `Use ${d.suggested_ppm.toFixed(2)} ppm`, use.dataset.v = d.suggested_ppm.toFixed(2);
  if (d.running) ppmTimer = setTimeout(async () => { try { ppmShow(await getJSON('api/ppm')); } catch (e) { /* next time */ } }, 5000);
}
on('#ppm-start', 'click', async () => {
  try { ppmShow(await post('api/ppm', new URLSearchParams({ action: 'start', minutes: $('#ppm-min').value }))); }
  catch (e) { $('#ppm-state').textContent = e.message; $('#ppm-state').className = 'bad'; }
});
on('#ppm-stop', 'click', async () => { try { ppmShow(await post('api/ppm', new URLSearchParams({ action: 'stop' }))); } catch (e) { /* shown next poll */ } });
on('#ppm-use', 'click', () => {
  const v = $('#ppm-use').dataset.v, hosts = $('[name="radio.host"]');
  const parts = hosts.value.split(',');
  if (/@/.test(parts[0])) {                          // the radio's own @ppm wins over clock_ppm: set that one
    parts[0] = parts[0].replace(/@[+-]?[\d.]+/, `@${v}`);
    hosts.value = parts.join(',');
    hosts.dispatchEvent(new Event('input', { bubbles: true }));
  } else {
    const f = $('[name="radio.clock_ppm"]');
    f.value = v;
    f.dispatchEvent(new Event('input', { bubbles: true }));
  }
  $('#ppm-state').textContent = `${v} ppm put in — Save and restart to use it`;
});
async function ppmRefresh() {
  if (!cfg.data || !cfg.data.may_change || !$('#ppm-start')) return;
  try { ppmShow(await getJSON('api/ppm')); } catch (e) { /* an older IonoSpotter */ }
}

// ---- basic / advanced settings (Settings: "advanced settings") ----
// The expert settings (class adv) stay hidden until asked for; hidden, they
// keep their values and still go into the file. The choice is this
// browser's. A tab left with nothing on it hides too.
function advApply() {
  let on = false;
  try { on = localStorage.getItem('skadv') === '1'; } catch (e) { /* private window */ }
  const box = $('#adv-on');
  if (box) box.checked = on;
  const f = $('#settings');
  if (!f) return;
  f.classList.toggle('adv-on', on);
  for (const b of document.querySelectorAll('#set-tabs button[data-pane]')) {
    const pane = document.querySelector(`.set-pane[data-pane="${b.dataset.pane}"]`);
    if (!pane || b.classList.contains('rp-only')) continue;
    const parts = [...pane.querySelectorAll('fieldset, details')];
    b.hidden = !on && parts.length > 0 && parts.every((x) => x.classList.contains('adv') || x.closest('.adv'));
  }
}
on('#adv-on', 'change', () => {
  try { localStorage.setItem('skadv', $('#adv-on').checked ? '1' : '0'); } catch (e) { /* private window */ }
  advApply();
  showPane(setPane);                                 // the open tab may have gone: the first one left
});
advApply();

// ---- the search over Settings: any piece of a setting's name leads to it (Dan, 2026-12-29) ----
// What can be found: the tabs, the tiles, every field and tick, the buttons, the folded parts and the tables'
// columns — by the name on the page, the key of the config file ([feed] address = feed.address), a choice's words or
// the note under it, in that order. The list is read off the page at each focus, so a new setting is in it by
// itself. A hit opens its tab, turns the advanced settings on when it is one of them, unfolds what it stands in and
// lights it up; a part the present receiver does not have leads to the tile it belongs to.
const SetFind = (() => {
  const box = $('#set-find'), list = $('#set-found'), form = $('#settings'), MAX = 12;
  if (!box || !list || !form) return null;
  const plain = (s) => String(s || '').normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase().replace(/\s+/g, ' ').trim();
  let items = [], found = [], at = -1;
  function read() {
    items = [];
    const seen = new Set();
    const add = (el, name, o = {}) => {
      name = saveCut(name, 72);
      const pane = paneOf(el), tab = saveTab(pane ? pane.dataset.pane : ''), fs = el.closest('fieldset');
      const lg = fs && fs.querySelector(':scope > legend'), tile = o.tile === undefined ? (lg ? setText(lg) : '') : o.tile;
      const id = [tab, tile, name].join('|');
      if (!pane || name.length < 2 || seen.has(id)) return;
      seen.add(id);
      items.push({ el, name, pane: pane.dataset.pane, tab, tile: tile === name ? '' : tile, adv: !!el.closest('.adv'), note: o.note || '',
        in: [plain(name), plain(o.key), plain(`${tile} ${tab}`), plain(o.choices), plain(o.note)] });
    };
    for (const p of form.querySelectorAll('.set-pane')) add(p, saveTab(p.dataset.pane), { tile: '' });
    for (const lg of form.querySelectorAll('.set-pane legend')) add(lg.closest('fieldset'), setText(lg), { tile: '' });
    for (const inp of form.querySelectorAll('.set-pane :is(input, select, textarea)')) {
      const l = inp.closest('label'), k = inp.name || '';
      if (inp.type === 'hidden' || inp.closest('td')) continue;
      add(l || inp, SAVE_LABEL[k] || (l && setText(l)) || inp.getAttribute('aria-label') || k, { key: k ? `${k} [${k.replace('.', '] ')}` : '',
        choices: inp.tagName === 'SELECT' ? [...inp.options].map((x) => x.textContent).join(' ') : '',
        note: l ? [...l.querySelectorAll(':scope > small')].map((n) => n.textContent.replace(/\s+/g, ' ').trim()).join(' ') : '' });
    }
    for (const b of form.querySelectorAll('.set-pane :is(button, summary, th, h3)')) {
      if (!b.closest('tbody td, .seg, .mx-pop, [data-pane=log]') && !b.classList.contains('note-more')) add(b, b.textContent.replace(/\s+/g, ' ').trim());
    }
  }
  // every word somewhere: the name first (a word's start before its middle), then the key, the tile, the choices, the note
  function score(it, words) {
    let sum = 0;
    for (const w of words) {
      const i = it.in.findIndex((t) => t.includes(w));
      if (i < 0) return -1;
      sum += i ? 2 + i * i : it.in[0].startsWith(w) ? 0 : it.in[0].includes(` ${w}`) ? 1 : 2;
    }
    return sum;
  }
  const mark = (t, words) => {                       // the pieces typed, lit in the name
    const p = plain(t);
    if (p.length !== t.length) return esc(t);
    const on = new Array(t.length).fill(false);
    for (const w of words) for (let i = p.indexOf(w); i >= 0; i = p.indexOf(w, i + 1)) on.fill(true, i, i + w.length);
    return [...t].map((c, i) => `${on[i] && !on[i - 1] ? '<mark>' : ''}${esc(c)}${on[i] && !on[i + 1] ? '</mark>' : ''}`).join('');
  };
  function snippet(it, words) {                      // why it is here, when only its note has the word
    const n = it.note, w = words.find((x) => !it.in.slice(0, 4).some((t) => t.includes(x))), i = w && n ? plain(n).indexOf(w) : -1;
    return i < 0 ? '' : `${i > 30 ? '…' : ''}${n.slice(Math.max(0, i - 30), i + 50).trim()}…`;
  }
  const open = (on) => { list.hidden = !on; box.setAttribute('aria-expanded', String(on)); };
  function pick(i) {
    at = i;
    [...list.querySelectorAll('[role=option]')].forEach((b, k) => { b.setAttribute('aria-selected', String(k === i)); if (k === i) b.scrollIntoView({ block: 'nearest' }); });
    if (i >= 0) box.setAttribute('aria-activedescendant', `sf-${i}`); else box.removeAttribute('aria-activedescendant');
  }
  function draw() {
    const words = plain(box.value).split(' ').filter(Boolean);
    if (!words.length) { found = []; open(false); return; }
    const all = items.map((it, i) => ({ it, i, s: score(it, words) })).filter((x) => x.s >= 0).sort((a, b) => a.s - b.s || a.i - b.i);
    found = all.slice(0, MAX).map((x) => x.it);
    list.innerHTML = found.map((it, i) => { const why = snippet(it, words); return `<button type="button" role="option" id="sf-${i}" data-i="${i}" tabindex="-1" aria-selected="false">` +
      `<b>${mark(it.name, words)}</b><span>${[it.tab !== it.name ? it.tab : 'the tab', it.tile].filter(Boolean).map(esc).join(' › ')}${it.adv ? ' · advanced' : ''}</span>${why ? `<small>${esc(why)}</small>` : ''}</button>`; }).join('') +
      (all.length > MAX ? `<p>${all.length - MAX} more: type another piece of the name</p>` : !all.length ? '<p>No setting has that in its name, its key or its note.</p>' : '');
    open(true);
    pick(found.length ? 0 : -1);
  }
  let lit = null, litOff = 0;
  function go(it) {
    open(false);
    box.value = '';
    if (it.adv && !$('#adv-on').checked) { $('#adv-on').checked = true; $('#adv-on').dispatchEvent(new Event('change', { bubbles: true })); }
    showPane(it.pane);
    for (let d = it.el; d; d = d.parentElement) if (d.tagName === 'DETAILS') d.open = true;
    let el = it.el;
    while (el && !el.getClientRects().length) el = el.parentElement;       // hidden with this receiver: what it stands in
    if (!el || el.matches('.set-pane')) { document.querySelector('#set-tabs button.on')?.focus(); $('#set-tabs').scrollIntoView({ block: 'nearest' }); return; }
    el.scrollIntoView({ block: el.offsetHeight > innerHeight * 0.6 ? 'start' : 'center' });
    const f = el === it.el && (el.matches('input, select, textarea, button, summary') ? el : el.matches('label') ? el.querySelector('input, select, textarea') : null);
    if (f && !f.disabled) f.focus({ preventScroll: true });
    if (lit) lit.classList.remove('sf-lit');
    clearTimeout(litOff);
    lit = el;
    lit.classList.add('sf-lit');
    litOff = setTimeout(() => { lit.classList.remove('sf-lit'); lit = null; }, 2600);
  }
  box.addEventListener('focus', () => { read(); draw(); });
  box.addEventListener('input', () => draw());
  box.addEventListener('keydown', (e) => {
    if (e.key === 'Escape') { if (!list.hidden) e.stopPropagation(); open(false); }
    else if (e.key === 'Enter') { e.preventDefault(); if (!list.hidden && found[at]) go(found[at]); }
    else if ((e.key === 'ArrowDown' || e.key === 'ArrowUp') && found.length) {
      e.preventDefault();
      if (list.hidden) open(true);
      pick((at + (e.key === 'ArrowDown' ? 1 : found.length - 1)) % found.length);
    }
  });
  list.addEventListener('mousedown', (e) => e.preventDefault());       // the field keeps the focus until the click
  list.addEventListener('click', (e) => { const b = e.target.closest('[data-i]'); if (b) go(found[Number(b.dataset.i)]); });
  document.addEventListener('click', (e) => { if (!e.target.closest('.set-find')) open(false); });
  document.addEventListener('keydown', (e) => {                        // "/" anywhere on Settings, but in a field
    if (e.key !== '/' || tab !== 'settings' || e.ctrlKey || e.metaKey || e.altKey || document.querySelector('dialog[open]') ||
        /^(INPUT|TEXTAREA|SELECT)$/.test(document.activeElement?.tagName || '')) return;
    e.preventDefault();
    box.focus();
  });
  return { read, find: (t) => { read(); const w = plain(t).split(' ').filter(Boolean); return items.filter((it) => score(it, w) >= 0).map((it) => it.name); } };
})();

// ---- Settings → Receiver → Find Red Pitayas ----
on('#radio-find', 'click', async () => {
  const msg = $('#radio-find-msg'), list = $('#radio-list');
  msg.textContent = 'looking…';
  list.innerHTML = '';
  try {
    const d = await getJSON('api/radios');
    const here = ($('[name="radio.host"]').value.split(',')[0] || '').split('@')[0].trim();
    msg.textContent = d.radios.length ? `${d.radios.length} found — a click puts it in Hosts`
      : 'none answered — is it on, on this network? One on another subnet: type its address';
    // an IonoSpotter sharing its IQ (docs/SHARE.md) is a receiver, not a board:
    // its own share is listed, never taken
    const shareRow = (r) => `<button type="button" class="radio-row" data-host="${esc(r.host)}"${r.own ? ' disabled title="this spotter\'s own shared IQ — it cannot be its own receiver"' : ''}>` +
      `<b>${esc(r.host)}</b> <span class="mut">IonoSpotter ${esc(r.share_version)} sharing its IQ · ${r.bands} band${r.bands === 1 ? '' : 's'} · ${r.clients} of ${r.clients_max} clients</span> ` +
      `<span class="${r.own || r.busy ? 'warn' : 'ok'}">${r.own ? 'this spotter\'s own' : r.busy ? 'no room' : 'free'}</span></button>`;
    list.innerHTML = d.radios.map((r) => r.share ? shareRow(r) : `<button type="button" class="radio-row" data-host="${esc(r.host)}"${r.agent && r.inst === 1 ? ' title="the board\'s second IP — Hosts takes the first"' : ''}>` +
      `<b>${esc(r.host)}</b> <span class="mut">${esc(r.name)} · ${r.nrx} RX${r.agent ? ` · agent ${esc(r.agent_version)}${r.inst === 1 ? ' · second IP' : ''}${r.slots ? ' · IonoSpotter\'s own bitstream' : ''}` : ''}</span> ` +
      `<span class="${r.busy ? 'warn' : 'ok'}">${r.busy ? (r.host === here ? 'streaming (this spotter, or another program)' : 'busy — another program streams from it') : 'free'}</span></button>`).join('');
  } catch (e) { msg.textContent = e.message; }
});
on('#radio-list', 'click', (e) => {
  const b = e.target.closest('.radio-row');
  if (!b || b.disabled) return;
  const h = $('[name="radio.host"]'), cur = h.value.split(',')[0] || '', ppm = /@[+-]?[\d.]+/.exec(cur);
  h.value = `${b.dataset.host}${ppm && cur.startsWith(b.dataset.host) ? ppm[0] : ''}`;
  h.dispatchEvent(new Event('input', { bubbles: true }));
  $('#radio-find-msg').textContent = `${b.dataset.host} put in Hosts — Save and restart to use it`;
});

// ---- warnings where the field is (Dan, 2026-11-27: G) ----
// A setting that needs another one says so beside itself, at once — not
// only when Save is refused.
// ---- Settings → Spots out: where each mode goes (Dan, 2026-11-28) -----------------------
// A column a destination ([feed] telnet, rbn, pskreporter, wsprnet, archive:
// the modes it gets, "none" = nothing), a row a mode; a cell a destination
// cannot take is "—". /api/config gives what the file asks for (the keys of
// before taken over) and what each can take; every mode everywhere by default.
const ROUTE_TO = [['telnet', 'Telnet feed'], ['rbn', 'RBN Aggregator'], ['pskreporter', 'PSK Reporter'],
  ['wsprnet', 'WSPRnet'], ['archive', 'Spot archive'], ['server', 'IonoSpotter Panorama'], ['aprsis', 'APRS-IS'],
  ['sondehub', 'SondeHub'], ['ohfd_org', 'ohfd.org']];
const ROUTE_MODES = [['CW', 'cw'], ['RTTY', 'rtty'], ['FT8', 'ft8'], ['FT4', 'ft4'], ['JS8', 'js8'], ['WSPR', 'wspr'], ['JTTY', 'jtty'], ['OHF', 'ohf']];
const routeSet = (t) => new Set((($(`[name="feed.${t}"]`) || {}).value || '').split(',')
  .map((x) => x.trim().toUpperCase()).filter((x) => x && x !== 'NONE'));
const routeCan = (t) => new Set(((cfg.data && cfg.data.routes && cfg.data.routes[t] && cfg.data.routes[t].can) || '').split(',').filter(Boolean));
// The test signal's stations are not on the air: nothing goes to another's
// service (synthetic_mute, headless_main.c), whatever is ticked here
const routeMuted = (t) => t !== 'telnet' && t !== 'archive' && ($('[name="radio.type"]') || {}).value === 'mock';
// a destination's state under its name: off, or what it still needs
function routeState(t) {
  const val = (n) => (($(`[name="${n}"]`) || {}).value || '').trim();
  const chk = (n) => !!($(`[name="${n}"]`) || {}).checked;
  const call = val('feed.call'), loc = val('station.locator');
  if (routeMuted(t)) return ['off', 'off — the test signal'];
  if (t === 'telnet') return val('feed.port') === '0' ? ['off', 'off (Port 0)'] : !call ? ['warn', 'needs Call'] : null;
  if (t === 'rbn') return !chk('rbn.enabled') ? ['off', 'off — Reverse Beacon Network below'] : !call ? ['warn', 'needs Call']
    : loc.length !== 6 ? ['warn', 'needs a 6-character Locator'] : null;
  if (t === 'archive') return !val('archive.dir') ? ['off', 'off — no Directory (advanced settings)'] : null;
  if (t === 'server') return !chk('server.enabled') ? ['off', 'off — IonoSpotter Panorama below'] : !call ? ['warn', 'needs Call'] : null;
  if (t === 'aprsis') {
    const ps = cfg.data && cfg.data.aprsis && cfg.data.aprsis.pass;
    return !chk('aprsis.enabled') ? ['off', 'off — APRS-IS and SondeHub below'] : !call && !val('aprsis.call') ? ['warn', 'needs Call']
      : ps !== 'set' ? ['warn', 'needs its passcode'] : null;
  }
  if (t === 'sondehub') return !chk('sondehub.enabled') ? ['off', 'off — APRS-IS and SondeHub below']
    : !call || loc.length < 4 ? ['warn', `needs ${[!call ? 'Call' : '', loc.length < 4 ? 'Locator' : ''].filter(Boolean).join(' and ')}`] : null;
  if (t === 'ohfd_org') return !chk('ohfd_org.enabled') ? ['off', 'off — OHFD Skimmer Directory below']
    : !call || loc.length < 4 ? ['warn', `needs ${[!call ? 'Call' : '', loc.length < 4 ? 'Locator' : ''].filter(Boolean).join(' and ')}`] : null;
  return !call || !loc ? ['warn', `needs ${[!call ? 'Call' : '', !loc ? 'Locator' : ''].filter(Boolean).join(' and ')}`] : null;
}
function drawRoutes() {
  const el = $('#routes');
  if (!el || !cfg.data) return;
  const head = ROUTE_TO.map(([t, name]) => {
    const st = routeState(t);
    return `<th><button type="button" data-route-col="${t}" title="${name}: tick or clear every mode it takes">${name}</button>` +
      `${st ? `<small class="${st[0] === 'warn' ? 'warn' : ''}">${esc(st[1])}</small>` : ''}</th>`;
  }).join('');
  const rows = ROUTE_MODES.map(([m, cls]) => `<tr><td class="m"><i class="m-${cls}"></i>${m}</td>${ROUTE_TO.map(([t, name]) => {
    if (!routeCan(t).has(m)) return `<td class="no" title="${m} does not go to ${name}">—</td>`;
    const st = routeState(t), on = routeSet(t).has(m);
    return `<td${st && st[0] === 'off' ? ' class="off"' : ''}><input type="checkbox" data-route="${t}" data-rmode="${m}"${on ? ' checked' : ''} ` +
      `aria-label="${m} to ${name}" title="${m} to ${name}"></td>`;
  }).join('')}</tr>`).join('');
  el.innerHTML = `<thead><tr><th></th>${head}</tr></thead><tbody>${rows}</tbody>`;
}
function routeWrite(t) {
  const on = [...document.querySelectorAll(`#routes input[data-route="${t}"]`)].filter((x) => x.checked).map((x) => x.dataset.rmode);
  $(`[name="feed.${t}"]`).value = on.length ? on.join(',') : 'none';
}
on('#routes', 'change', (e) => {
  const x = e.target.closest('input[data-route]');
  if (x) routeWrite(x.dataset.route);
});
on('#routes', 'click', (e) => {                       // a destination's name: its whole column
  const b = e.target.closest('button[data-route-col]');
  if (!b) return;
  const t = b.dataset.routeCol, boxes = [...document.querySelectorAll(`#routes input[data-route="${t}"]`)];
  const all = boxes.every((x) => x.checked);
  for (const x of boxes) x.checked = !all;
  routeWrite(t);
  setDirty(true);
  paneChanged({ target: b });
  inlineWarn();
});
// the states under the names follow the fields they read
on('#settings', 'input', (e) => { if (/^(feed\.(call|port)|station\.locator|archive\.dir)$/.test(e.target.name || '')) drawRoutes(); });
on('#settings', 'change', (e) => {
  if (['rbn.enabled', 'server.enabled', 'aprsis.enabled', 'sondehub.enabled', 'ohfd_org.enabled', 'radio.type'].includes(e.target.name)) drawRoutes();
});
on('#settings', 'input', (e) => { if (e.target.name === 'aprsis.call') drawRoutes(); });
// ---- Settings → Spots out → APRS-IS (igate.h): the passcode, posted on its own,
// never part of the form (the settings file's text goes into the datalog) ----
function aprsPassShow(j, err) {
  const el = $('#aprs-pass-state');
  if (!el) return;
  if (j && cfg.data) cfg.data.aprsis = j;
  const a = (cfg.data && cfg.data.aprsis) || {};
  el.innerHTML = err ? `<span class="bad">${esc(err)}</span>`
    : a.pass === 'set' ? `<span class="ok">passcode set</span> for <b>${esc(a.call || '')}</b>`
    : a.pass === 'wrong' ? `<span class="bad">the passcode kept is not ${esc(String(a.call || '').replace(/-.*/, ''))}'s</span> — set it again`
    : `<span class="mut">no passcode${a.call ? ` for ${esc(a.call)}` : ''}</span>`;
  drawRoutes();
}
on('#aprs-pass-set', 'click', async () => {
  const f = $('#aprs-pass'), v = (f.value || '').trim();
  if (!/^\d{1,5}$/.test(v)) { aprsPassShow(null, 'the passcode is digits, 5 at most'); return; }
  try {
    aprsPassShow(await post('api/aprsis', new URLSearchParams({ pass: v })));
    f.value = '';
  } catch (e) { aprsPassShow(null, e.message || String(e)); }
});
on('#aprs-pass-del', 'click', async () => {
  try { aprsPassShow(await post('api/aprsis', new URLSearchParams({ remove: '1' }))); } catch (e) { aprsPassShow(null, e.message || String(e)); }
});
// ---- Settings → Spots out → OHFD Skimmer Directory: the ownership token, posted on its
// own as the passcode, never part of the form, never shown again ----
function ohfdTokShow(j, err) {
  const el = $('#ohfd-tok-state');
  if (!el) return;
  if (j && cfg.data) cfg.data.ohfd_org = j;
  const o = (cfg.data && cfg.data.ohfd_org) || {};
  el.innerHTML = err ? `<span class="bad">${esc(err)}</span>`
    : o.token === 'set' ? '<span class="ok">token set</span> — sent with every heartbeat'
    : '<span class="mut">no token</span> — the call is listed without one (until someone claims it)';
}
on('#ohfd-tok-set', 'click', async () => {
  const f = $('#ohfd-tok'), v = (f.value || '').trim();
  if (!/^[\x21-\x7e]{8,128}$/.test(v)) { ohfdTokShow(null, 'a token is 8 to 128 characters — letters, digits, punctuation, no spaces'); return; }
  try {
    ohfdTokShow(await post('api/ohfd_org', new URLSearchParams({ token: v })));
    f.value = '';
  } catch (e) { ohfdTokShow(null, e.message || String(e)); }
});
on('#ohfd-tok-new', 'click', () => {             // a random one, to be kept by its owner
  const b = new Uint8Array(18);
  crypto.getRandomValues(b);
  const f = $('#ohfd-tok');
  f.type = 'text';
  f.value = Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
  ohfdTokShow(null, null);
});
on('#ohfd-tok-del', 'click', async () => {
  try { ohfdTokShow(await post('api/ohfd_org', new URLSearchParams({ remove: '1' }))); } catch (e) { ohfdTokShow(null, e.message || String(e)); }
});
function renderOhfd(o) {
  const box = $('#ohfd-state');
  if (!box) return;
  if (!o) { box.innerHTML = '<span class="mut">ohfd.org: off</span>'; return; }
  if (o.state === 'off') { box.innerHTML = `ohfd.org: <span class="warn">not sending</span> — ${esc(o.why || '')}`; return; }
  const st = o.state === 'idle' ? '<span class="mut">waiting — OHFD is not scanned on a directory frequency now</span>'
    : o.state === 'online' ? `<span class="ok">online</span> as <b>${esc(o.call || '')}</b>${o.claimed ? ' (claimed)' : ''}`
    : o.state === 'refused' ? '<span class="bad">the heartbeat refused</span>'
    : `<span class="warn">${esc(o.state || 'starting')}</span>`;
  const dials = (o.dials || []).map((hz) => fmtKhz(hz / 1e3)).join(', ');
  box.innerHTML = `ohfd.org: ${st}<small class="mut">${dials ? ` · ${dials}` : ''}` +
    `${o.hb_t ? ` · the last heartbeat ${igateAgo(o.hb_t)}` : ''} · ${o.spots ? `${fmt(o.sent || 0)} spots sent` +
      `${o.deduped ? `, ${fmt(o.deduped)} the directory had` : ''}` : 'heartbeats only'}` +
    `${o.waiting ? ` · ${fmt(o.waiting)} waiting` : ''}${o.dropped ? ` · ${fmt(o.dropped)} dropped` : ''}` +
    `${o.skipped ? ` · ${fmt(o.skipped)} not for it` : ''}${o.last_t ? ` · the last ${esc(o.last || '')} ${igateAgo(o.last_t)}` : ''}</small>` +
    (o.error ? `<div class="bad">${esc(o.error)}</div>` : '');
}
// the igate's state (status.json aprsis / sondehub) under the tile
function igateAgo(t) {
  if (!t) return '';
  const s = Math.max(0, Date.now() / 1000 - t);
  return s < 90 ? `${Math.round(s)} s ago` : s < 5400 ? `${Math.round(s / 60)} min ago` : `${(s / 3600).toFixed(1)} h ago`;
}
function renderIgate(a, sh) {
  const box = $('#igate-state');
  if (!box) return;
  const one = (name, x, up) => !x ? `<span class="mut">${name}: off</span>`
    : x.state === 'off' ? `${name}: <span class="warn">not sending</span> — ${esc(x.why || '')}`
    : `${name}: ${up(x)}<small class="mut"> · ${fmt(x.sent || 0)} sent since the start` +
      `${x.waiting ? ` · ${fmt(x.waiting)} waiting` : ''}${x.dropped ? ` · ${fmt(x.dropped)} dropped` : ''}` +
      `${x.last_t ? ` · the last ${igateAgo(x.last_t)}` : ''}</small>` +
      (x.last ? `<br><code class="igate-last">${esc(x.last)}</code>` : '') + (x.error ? `<div class="bad">${esc(x.error)}</div>` : '');
  box.innerHTML = one('APRS-IS', a, (x) => x.state === 'verified'
    ? `<span class="ok">logged in</span> as <b>${esc(x.call || '')}</b>${x.peer || x.server ? ` at ${esc(x.peer || x.server)}` : ''}`
    : x.state === 'unverified' ? `<span class="bad">the server did not take the passcode</span> for ${esc(x.call || '')}`
    : `<span class="warn">${esc(x.state || 'connecting')}</span>${x.server ? ` to ${esc(x.server)}` : ''}`) +
    '<br>' + one('SondeHub', sh, (x) => `<span class="ok">on</span> as <b>${esc(x.uploader || '')}</b>`);
}
// ---- Settings → System → CPU (Dan, 2026-11-28): what the CPU runs at now,
// whether the skimmer may set it, and if not the one-time root command ----
function cpuShow(c) {
  const el = $('#cpu-state');
  if (!el) return;
  cfg.cpu = c || null;
  if (!c || (!c.driver && c.turbo == null)) { el.innerHTML = 'this machine shows no CPU frequency switches (no cpufreq)'; return; }
  $('#cpu-range').textContent = `MHz, ${fmt(c.hw_min_mhz)}–${fmt(c.hw_max_mhz)} on this CPU now (with the turbo as it is); 0 = the CPU's own top; empty = left as it is`;
  el.innerHTML = `now: <b>${esc(c.driver || 'cpufreq')}</b> · turbo <b>${c.turbo == null ? 'no switch' : c.turbo ? 'on' : 'off'}</b>` +
    ` · top <b>${fmt(c.max_mhz)} MHz</b>${c.policies > 1 ? ` · ${c.policies} policies` : ''}` +
    (c.writable ? ' · <span class="ok">IonoSpotter may set them</span>'
      : `<br><span class="warn">IonoSpotter may not set them yet.</span> Once, in a terminal on this machine (sudo asks for your password):` +
        `<code>${esc(c.grant || '')}</code><button type="button" class="small" data-copy>copy</button>`);
}
function warnAt(el, id, text) {
  if (!el) return;
  let w = document.getElementById(id);
  if (!text) { if (w) w.remove(); return; }
  if (!w) { w = document.createElement('small'); w.id = id; w.className = 'warn inline-w'; el.after(w); }
  w.textContent = text;
}
function inlineWarn() {
  if (!cfg.data) return;
  const val = (n) => (($(`[name="${n}"]`) || {}).value || '').trim();
  const chk = (n) => !!($(`[name="${n}"]`) || {}).checked;
  const call = val('feed.call'), loc = val('station.locator');
  const need = !call || !loc ? `needs ${[!call ? 'Station → Call' : '', !loc ? 'Station → Locator' : ''].filter(Boolean).join(' and ')}` : '';
  const ups = ['pskreporter', 'wsprnet'].filter((t) => routeSet(t).size).map((t) => ROUTE_TO.find((x) => x[0] === t)[1]);
  const mock = val('radio.type') === 'mock', muted = 'nothing is sent: the source is the test signal (Receiver → Source)';
  warnAt($('#routes') && $('#routes').closest('.routes-wrap'), 'w-up', mock
    ? 'the source is the test signal (Receiver → Source): only the telnet feed and the archive get its spots, nothing goes out to a service'
    : ups.length && need ? `${ups.join(' and ')}: nothing is sent — it ${need}` : '');
  const cpuSet = val('cpu.turbo') || val('cpu.max_mhz');
  const ct = $('[name="cpu.turbo"]');
  warnAt(ct && ct.closest('label'), 'w-cpu', cpuSet && cfg.cpu && !cfg.cpu.writable
    ? 'IonoSpotter may not set the CPU yet — the command below, once, as root' : '');
  const shs = $('[name="share.enabled"]');
  warnAt(shs && shs.closest('label'), 'w-share', chk('share.enabled') && !document.querySelector('#share-rows .sh-in:checked')
    ? 'no band is ticked: the programs find this PC, but every receiver gets zeros' : '');
  const nts = $('[name="ntp.enabled"]');
  warnAt(nts && nts.closest('label'), 'w-ntp', !chk('ntp.enabled') ? '' : !readBands().some((x) => x.on && x.time)
    ? 'no band receives the time signals: Bands & modes, a band of 192 kHz around 138 kHz with TIME ticked' : !loc ? 'the signals\' ways here need Station → Locator'
    : mock ? 'the source is the test signal (Receiver → Source): it answers this computer alone' : '');
  const srv = $('[name="server.enabled"]');
  warnAt(srv && srv.closest('label'), 'w-srv', chk('server.enabled') && mock ? muted : '');
  const rbn = $('[name="rbn.enabled"]');
  warnAt(rbn && rbn.closest('label'), 'w-rbn', !chk('rbn.enabled') ? '' : mock ? muted
    : !call ? 'the RBN needs Station → Call (the spots go out under it)'
    : loc.length !== 6 ? 'the RBN Aggregator asks for a 6-character Station → Locator (JN18EU) — the RBN\'s node list shows it' : '');
  // the matrix: a sun window without a locator
  const sun = readBands().some((b) => b.on && Object.values(b.sched || {}).some((w) => { const p = schedParse(w); return p && schedSun(p); }));
  rotCheck();                                        // the rotation's sets by the sun as well
  warnAt($('#matrix'), 'w-sun', sun && !loc ? 'a schedule follows the sun, and the sun needs Station → Locator' : '');
  // SKRS without the decoder bitstream on the board
  const b = rp.d && rp.d.board, st = $('[name="rp.stream"]');
  warnAt(st && st.closest('label'), 'w-skrs', skrsOn() && rp.d && rp.d.connected && b && b.installed && b.fpga !== rpBitWant()
    ? (b.fpga === 'ionospotter' || b.fpga === 'ionospotter-fast'
      ? `the board runs IonoSpotter's ${b.fpga === 'ionospotter-fast' ? 'fast variant' : `${(boardNow() || { slots: 24 }).slots}-slot bitstream`} — Install the agent (below) puts the one Stream asks for there, then save`
      : `the board runs ${rpBitName('stock')} — Install the agent (below) puts IonoSpotter's own bitstream there, then save`) : '');
  // the board named or found against the form (config.c skim_hd_config_board_misfit)
  const bd = boardNow(), found = boardFound(), bsel = $('[name="rp.board"]');
  let mis = '';
  if (rpOn() && bd) {
    const on = readBands().filter((x) => x.on), rateB = Number(val('rp.b_rate')) || bandRate();
    if (skrsOn()) {
      if (fastOn() && !bd.bit_fast) mis = `IonoSpotter's bitstream has no fast variant for the ${boardShort(bd)} — Stream: IonoSpotter's own bitstream`;
    } else if (bd.stock === 'none') {
      mis = `the ${boardShort(bd)} has no receiver of its own — Stream: IonoSpotter's own bitstream`;
    } else if (!twoIps() && (rpSplit() || on.some((x) => x.ip === 'b' || x.ip === 'ab'))) {
      mis = `${stockName(bd)} has one IP — no band on IP B or on A + B, no Split (both antennas on one IP: “A · 2 receivers”)`;
    } else if (bd.stock === 'p1-125' && Math.max(bandRate(), twoIps() ? rateB : 0) > bd.stock_rate_max) {
      mis = `${stockName(bd)} gives ${bd.stock_rate_max / 1000} kHz at most — 384 kHz is IonoSpotter's own bitstream's`;
    }
  }
  if (!mis && rpOn() && found && val('rp.board') && found.key !== val('rp.board')) {
    mis = `IonoSpotter found a ${found.name} there — Board says ${(boardByKey(val('rp.board')) || {}).name || val('rp.board')}`;
  }
  warnAt(bsel && bsel.closest('label'), 'w-board', mis);
  // a 125-14's inputs: 1 MΩ with an LV/HV jumper — an antenna wants LV and 50 Ω
  const ac = $('#ant-card legend');
  warnAt(ac, 'w-ant125', rpOn() && bd && /^125-14/.test(bd.key) ? `the ${boardShort(bd)}'s inputs: ${bd.inputs}` : '');
  recShow();
  costShow();
  fastShow();
}
// The phasing choices off their recommended setting stand out (Dan,
// 2026-12-05: "měly by být zvýrazněné, pokud nejsou v doporučeném nastavení"):
// a select with data-rec — its box in the warning colour and a line that says
// so, with the way back (data-default is the value, data-rec the word for it)
// A setting that costs CPU as it stands says so: a "CPU" mark and what it
// costs under the control (index.html data-cost="VALUE=what;;VALUE=what", a
// tick's values are on and off), an amber edge, and it stays in sight
// without "advanced settings" (Dan, 2026-12-05: "nastaveni, ktera maji
// negativni dopad na vykon maji byt zvyraznene, aby se user orientoval" —
// his spotter ran JS8 started anew every period and FT8 at Deep, eight cores
// of helper decoders, and nothing on the page said which setting it was).
// The figures are measured ones: docs and CLAUDE.md name the recordings.
function costOfValue(el, v) {
  if (!el || !el.dataset || !el.dataset.cost) return '';
  for (const part of el.dataset.cost.split(';;')) {
    const i = part.indexOf('=');
    if (i > 0 && part.slice(0, i) === v) return part.slice(i + 1);
  }
  return '';
}
const costOf = (el) => (el ? costOfValue(el, el.type === 'checkbox' ? (el.checked ? 'on' : 'off') : el.value) : '');
const costHtml = (what) => `<b>CPU</b>${esc(what)}`;
// … the same line for a panel that edits the setting from elsewhere (the matrix's)
const costNote = (name) => { const what = costOf($(`[name="${name}"]`)); return `<span class="cost-note" data-cost-of="${esc(name)}"${what ? '' : ' hidden'}>${what ? costHtml(what) : ''}</span>`; };
function costShow() {
  for (const el of document.querySelectorAll('#settings [data-cost]')) {
    const l = el.closest('label');
    if (!l) continue;
    const what = costOf(el);
    l.classList.toggle('costly', !!what);
    let n = l.querySelector(':scope > .cost-note');
    if (!what) { if (n) n.remove(); continue; }
    if (!n) {
      n = document.createElement('span');
      n.className = 'cost-note';
      if (el.type === 'checkbox') l.append(n); else (l.querySelector(':scope > .rec-note') || el).after(n);
    }
    const html = costHtml(what);
    if (n.innerHTML !== html) n.innerHTML = html;
  }
  for (const n of document.querySelectorAll('[data-cost-of]')) {
    const what = costOf($(`[name="${n.dataset.costOf}"]`));
    n.hidden = !what;
    const html = what ? costHtml(what) : '';
    if (n.innerHTML !== html) n.innerHTML = html;
  }
}
function recShow() {
  for (const s of document.querySelectorAll('#settings select[data-rec]')) {
    const l = s.closest('label'), def = s.dataset.default;
    if (!l) continue;
    const off = s.value !== def;
    l.classList.toggle('off-rec', off);
    let n = l.querySelector('.rec-note');
    if (!off) { if (n) n.remove(); continue; }
    if (!n) { n = document.createElement('span'); n.className = 'rec-note'; s.after(n); }
    const o = [...s.options].find((x) => x.value === def);
    const name = (o ? o.textContent : def).replace(/\s*\(recommended\)$/, '');
    const html = `not the ${esc(s.dataset.rec)} setting <button type="button" class="small rec-back" data-rec-back="${esc(s.name)}"` +
      `${cfg.data && cfg.data.may_change ? '' : ' disabled'} title="${esc(`set it back to: ${name}`)}">back to “${esc(name)}”</button>`;
    if (n.innerHTML !== html) n.innerHTML = html;
  }
}
on('#settings', 'click', (e) => {
  const b = e.target.closest && e.target.closest('button[data-rec-back]');
  if (!b) return;
  e.preventDefault();
  const s = $(`[name="${b.dataset.recBack}"]`);
  if (!s) return;
  s.value = s.dataset.default;
  for (const ev of ['input', 'change']) s.dispatchEvent(new Event(ev, { bubbles: true }));
});
on('#settings', 'input', inlineWarn);
on('#settings', 'change', inlineWarn);
on('#wz-find', 'click', async () => {
  const msg = $('#wz-find-msg'), list = $('#wz-radios');
  msg.textContent = 'looking…';
  list.innerHTML = '';
  try {
    const d = await getJSON('api/radios');
    // a board's second IP: not a board of its own; an IonoSpotter sharing its IQ:
    // no board to set up (Settings → Receiver takes its address)
    const first = d.radios.filter((r) => !(r.agent && r.inst === 1) && !r.share);
    const shares = d.radios.filter((r) => r.share && !r.own).length;
    msg.textContent = (first.length ? 'a click takes it' : 'none answered — type its address') +
      (shares ? ` · ${shares} IonoSpotter${shares === 1 ? '' : 's'} sharing IQ: Settings → Receiver → Find Red Pitayas` : '');
    for (const r of first) if (r.board) wzRadioBoards[r.host] = r.board;
    list.innerHTML = first.map((r) => `<button type="button" class="radio-row" data-host="${esc(r.host)}"><b>${esc(r.host)}</b> ` +
      `<span class="mut">${r.board && boardByKey(r.board) ? `${esc(boardByKey(r.board).name)} · ` : `${esc(r.name)} · `}${r.nrx} RX${r.agent ? ` · agent ${esc(r.agent_version)}` : ''}</span> ` +
      `<span class="${r.busy ? 'warn' : 'ok'}">${r.busy ? 'streaming now' : 'free'}</span></button>`).join('');
    // a board streaming to another program: the guide's next question answers itself
    const pick = (host) => {
      $('#wz-host').value = host;
      const r = d.radios.find((x) => x.host === host);
      const peer = r && r.agent && d.radios.find((x) => x.host === r.peer);
      if (peer && peer.busy) for (const i of document.querySelectorAll('input[name="wz-share"]')) i.checked = i.value === '1';
      msg.textContent = `${host} taken`;
    };
    list.onclick = (e) => { const b = e.target.closest('.radio-row'); if (b) pick(b.dataset.host); };
  } catch (e) { msg.textContent = e.message; }
});

// Fast RX opens as a popup of its own, as small as the page (Dan, 2026-12-08:
// "at se přijímač otevře v novém panelu", as IP-rotator's DXC); dxc.js's ⚡ the same.
// From a page that is no secure context (http:// on a LAN address) it opens
// on the spotter's https port where it has one ([status] https_port): there
// its sound runs in an AudioWorklet — a self-signed certificate is warned
// about once by the browser.
// This page in a window of its own (Dan, 2026-12-22: "odkaz, který ji otevře znovu v novém okně bez menu —
// viz odkaz na Fast RX"): the footer's link, a popup as Fast RX's — the first time over the top half of the
// screen (the low, wide window it was asked for), then where and as large as that window was last; the
// window itself keeps that (localStorage skownwin) and has no such link.
const OWN_WIN = 'ionospotter-page';
function openOwnWindow() {
  let w = null;
  try { w = JSON.parse(localStorage.getItem('skownwin') || 'null'); } catch (e) { /* private */ }
  const sc = window.screen, ok = w && w.w >= 400 && w.h >= 200;
  const f = ok ? { left: w.x, top: w.y, width: w.w, height: w.h }
    : { left: sc.availLeft || 0, top: sc.availTop || 0, width: sc.availWidth, height: Math.round(sc.availHeight / 2) };
  const win = window.open(location.pathname, OWN_WIN, `popup,width=${f.width},height=${f.height},left=${f.left},top=${f.top},menubar=no,location=no,status=no,toolbar=no`);
  if (win) win.focus();
}
{
  const a = document.querySelector('#own-win');
  if (a && window.name === OWN_WIN) { a.hidden = true; $('#own-win-sep').hidden = true; }   // already in it
  else if (a) a.addEventListener('click', (e) => { e.preventDefault(); openOwnWindow(); });
  if (window.name === OWN_WIN) {
    let t = 0;
    const keep = () => {
      clearTimeout(t);
      try { localStorage.setItem('skownwin', JSON.stringify({ x: screenX, y: screenY, w: innerWidth, h: innerHeight })); } catch (e) { /* private */ }
    };
    addEventListener('resize', () => { clearTimeout(t); t = setTimeout(keep, 500); });
    addEventListener('pagehide', keep);
  }
}
function openFastRx(qs) {
  const https = !window.isSecureContext && status && status.https_port;
  const url = https ? `https://${location.hostname}:${status.https_port}/rx.html${qs ? `?${qs}` : ''}`
    : `rx.html${qs ? `?${qs}` : ''}`;
  window.open(url, 'ionofastrx', 'popup,width=600,height=520,left=40,top=40,menubar=no,location=no,status=no,toolbar=no');
}
{
  const fx = document.querySelector('#nav-fastrx');
  if (fx) fx.addEventListener('click', (e) => { e.preventDefault(); openFastRx(''); });
}
