// admin.js — the IonoSpotter Server's manager (docs/SERVER.md "The manager"):
// sign-in, the server's state, the stations kept (release a key, block,
// drop), the visitors, the log of requests, the password. Every answer of /api/admin is the
// manager's only; this page holds no data of its own.
'use strict';

const $ = (q) => document.querySelector(q);
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const when = (t) => (t ? new Date(t * 1000).toISOString().slice(0, 16).replace('T', ' ') : '–');
const SPK = '<svg class="ico" aria-hidden="true"><use href="icons.svg#i-sound"/></svg>';
const A = { log: [], timer: 0 };

async function api(path, body) {
  const r = await fetch(`api/admin/${path}`, body ? {
    method: 'POST', body: new URLSearchParams(body), headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    cache: 'no-store',
  } : { cache: 'no-store' });
  let d = null;
  try { d = await r.json(); } catch (e) { d = { ok: false, error: `${r.status}` }; }
  d.status = r.status;
  return d;
}

function show(which) {
  for (const id of ['adm-far', 'adm-in', 'adm-main']) $(`#${id}`).hidden = id !== which;
  $('#adm-out').hidden = which !== 'adm-main';
}

async function start() {
  const s = await api('state');
  if (!s.ok && s.status === 403) { show('adm-far'); $('#adm-strip').textContent = 'not from this address'; return; }
  if (!s.manager) {
    show('adm-in');
    const first = !s.password;
    $('#adm-login-h').textContent = first ? 'Set the manager\'s password' : 'Sign in';
    $('#adm-setup-l').hidden = !first;
    $('#adm-again-l').hidden = !first;
    $('#adm-strip').textContent = first ? 'no password yet' : 'signed out';
    return;
  }
  show('adm-main');
  drawServer(s.server);
  drawNote(s.note);
  await Promise.all([loadClients(), loadVisitors(), loadLog()]);
  clearInterval(A.timer);
  A.timer = setInterval(refresh, 15000);
}

async function refresh() {
  const s = await api('state');
  if (!s.manager) { clearInterval(A.timer); start(); return; }
  drawServer(s.server);
  loadClients();
  loadVisitors();
}

function drawServer(v) {
  if (!v) return;
  const n = (v.stations || []).length;
  $('#adm-strip').innerHTML = `<b>${n}</b> station${n === 1 ? '' : 's'} online · <b>${v.relay_viewers}</b> watching through it · <b>${v.telnet_clients}</b> on telnet`;
  const u = v.update || {};
  $('#adm-server').innerHTML = [
    ['version', esc(v.version)],
    ['stations online', n],
    ['waterfalls watched through it', v.relay_viewers],
    ['telnet clients', v.telnet_clients],
    ['kept since the start', `${v.db_spots} spots, ${v.db_intervals} decoding intervals`],
    ['update', updText(u)],
  ].map(([k, x]) => `<span class="k">${k}</span><span>${x}</span>`).join('');
  drawUpd(u);
}

// ---- the updater: what it knows, and the station's three buttons -------------------
function updText(u) {
  const hh = String(u.hour_utc ?? 3).padStart(2, '0');
  return esc([u.mode,
    u.latest ? `latest ${u.latest}${u.newer ? ' — newer' : ' — up to date'}` : '',
    u.ready ? `${u.ready} downloaded and checked${u.mode === 'auto' && !u.why_not ? `, goes in at ${hh}:00 UTC` : ''}` : '',
    u.skip && u.skip === u.latest ? `${u.skip} went back once, not tried again` : '',
    u.busy ? 'checking…' : u.result,
    u.why_not ? `this copy only reports: ${u.why_not}` : ''].filter(Boolean).join(' · ') || '–');
}
function drawUpd(u) {
  const box = $('#adm-upd');
  if (!box) return;
  const canInstall = !u.why_not && (u.ready || (u.newer && u.latest !== u.skip));
  const html = `<button type="button" class="small" data-upd="check"${u.busy ? ' disabled' : ''}>Check now</button>` +
    `<button type="button" class="small primary" data-upd="install"${!u.busy && canInstall ? '' : ' disabled'}` +
    ` title="${esc(u.ready ? `${u.ready} in place of ${u.version}, then a restart` : 'the newer release downloaded, checked, put in place, then a restart')}">Install now</button>` +
    (u.prev ? `<button type="button" class="small" data-upd="rollback"${u.busy ? ' disabled' : ''}>Back to ${esc(u.prev)}</button>` : '') +
    ` <span id="adm-upd-msg" class="mut">${esc(A.updMsg || '')}</span>`;
  if (box.dataset.html !== html) { box.dataset.html = html; box.innerHTML = html; }
  A.upd = u;
}
// the server restarts into the new file: wait until it answers again, with its version
async function updWait(before) {
  A.updMsg = 'restarting…';
  if ($('#adm-upd-msg')) $('#adm-upd-msg').textContent = A.updMsg;
  for (let i = 0; i < 180; i++) {
    await new Promise((r) => setTimeout(r, 2000));
    let s = null;
    try { s = await api('state'); } catch (e) { continue; }
    if (s && s.ok && s.server && s.server.version !== before) {
      A.updMsg = `now ${s.server.version}`;
      if ($('#adm-upd-msg')) $('#adm-upd-msg').textContent = A.updMsg;
      window.skHardReload();             // the new version's own page, Ctrl-F5's way (hardreload.js)
      return;
    }
  }
  A.updMsg = 'no answer with a new version yet — reload the page';
  if ($('#adm-upd-msg')) $('#adm-upd-msg').textContent = A.updMsg;
}
$('#adm-upd').addEventListener('click', async (e) => {
  const b = e.target.closest('button[data-upd]');
  if (!b || !A.upd) return;
  const act = b.dataset.upd, u = A.upd;
  if (act === 'install' && !confirm(`Install ${u.ready || u.latest} and restart the Panorama? The stations reconnect by themselves and send what they kept meanwhile.`)) return;
  if (act === 'rollback' && !confirm(`Put ${u.prev} back in place of ${u.version} and restart? ${u.version} is then not installed again — the next release is.`)) return;
  b.disabled = true;
  const d = await api('update', { action: act });
  if (!d.ok) { A.updMsg = d.error || 'refused'; drawUpd(u); return; }
  if (act === 'check') {
    A.updMsg = '';
    for (let i = 0; i < 60; i++) {           // until the look is done
      await new Promise((r) => setTimeout(r, 1000));
      const s = await api('state');
      if (!s.server) return;
      drawServer(s.server);
      if (!s.server.update || !s.server.update.busy) return;
    }
    return;
  }
  if (act === 'rollback') { await updWait(u.version); return; }
  // install: at once when staged, else after the download and its checks
  A.updMsg = u.ready ? '' : 'downloading and checking…';
  drawUpd(u);
  for (let i = 0; i < 600; i++) {
    await new Promise((r) => setTimeout(r, 1000));
    let s = null;
    try { s = await api('state'); } catch (err) { await updWait(u.version); return; }
    if (!s || !s.ok || !s.server) { await updWait(u.version); return; }
    const n = s.server.update || {};
    if (n.installed_at !== u.installed_at || s.server.version !== u.version) { await updWait(u.version); return; }
    if (!n.busy) { A.updMsg = ''; drawServer(s.server); return; }   // landed without an install: its result says why
  }
});

// ---- the note: a strip on the public page (/api/stations "note" while it is on) -------
function drawNote(n) {
  const f = $('#adm-note');
  if (!n || !f || f.dataset.edited) return;     // never over what the manager is typing
  f.on.checked = !!n.on;
  f.text.value = n.text || '';
}
$('#adm-note').addEventListener('input', (e) => { e.currentTarget.dataset.edited = '1'; $('#adm-note-msg').textContent = 'not saved'; });
$('#adm-note').addEventListener('submit', async (e) => {
  e.preventDefault();
  const f = e.target;
  const d = await api('note', { on: f.on.checked ? '1' : '0', text: f.text.value });
  if (!d.ok) { $('#adm-note-msg').innerHTML = `<span class="bad">${esc(d.error || 'refused')}</span>`; return; }
  delete f.dataset.edited;
  f.on.checked = !!d.on;
  $('#adm-note-msg').innerHTML = d.on ? '<span class="ok">saved — shown on the public page</span>' : 'saved — not shown';
});

async function loadClients() {
  const d = await api('clients');
  if (!d.ok) return;
  const on = new Map((d.online || []).map((s) => [s.call, s]));
  const rows = (d.kept || []).sort((a, b) => (on.has(b.call) - on.has(a.call)) || a.call.localeCompare(b.call));
  $('#adm-st').innerHTML = '<thead><tr><th>Station</th><th class="l">key</th><th>first seen (UTC)</th><th class="l">now</th><th></th></tr></thead><tbody>' +
    rows.map((c) => {
      const o = on.get(c.call);
      const now = c.blocked ? '<span class="bad">blocked</span>'
        : o ? `<span class="ok">online</span> since ${when(o.since)} · ${esc(o.version)} · ${o.spots} spots${o.dropped ? `, <span class="warn">${o.dropped} dropped</span>` : ''}${o.wf ? ' · '+SPK+' shares its waterfall' : ''}`
        : '<span class="mut">offline</span>';
      const b = (act, label, tip) => `<button type="button" class="small" data-act="${act}" data-call="${esc(c.call)}" title="${esc(tip)}">${label}</button>`;
      return `<tr><td class="l"><b>${esc(c.call)}</b>${o && o.name ? ` <small class="mut">${esc(o.name)}</small>` : ''}</td>` +
        `<td class="l"><code>${c.fingerprint ? esc(c.fingerprint) : '<span class="mut">released</span>'}</code></td><td>${when(c.first)}</td>` +
        `<td class="l">${now}</td><td>${c.fingerprint ? b('release', 'release key', 'its next connection binds anew (a reinstall)') : ''}` +
        `${c.blocked ? b('unblock', 'unblock', 'it may connect again') : b('block', 'block', 'refused from now on, dropped at once')}` +
        `${o ? b('drop', 'drop', 'this connection ends; it connects again by itself') : ''}</td></tr>`;
    }).join('') + '</tbody>';
}

$('#adm-st').addEventListener('click', async (e) => {
  const b = e.target.closest('button[data-act]');
  if (!b) return;
  const { act, call } = b.dataset;
  const ask = { release: `Release ${call}'s key? Its next connection — from any installation — binds the call anew.`,
                block: `Block ${call}? It is dropped now and refused until unblocked.` }[act];
  if (ask && !confirm(ask)) return;
  const d = await api('client', { call, action: act });
  if (!d.ok && d.error) alert(d.error);
  loadClients();
});

// ---- the visitors: open now, then the visits ended (visits.c), each with its address ----
const dur = (s) => { s = Number(s) || 0; return s >= 3600 ? `${Math.floor(s / 3600)} h ${Math.floor(s / 60) % 60} min` : s >= 60 ? `${Math.floor(s / 60)} min ${s % 60} s` : `${s} s`; };
async function loadVisitors() {
  const d = await api('visitors');
  if (!d.ok) return;
  $('#adm-vis-off').hidden = !d.off;
  $('#adm-vis-box').hidden = $('#adm-ref').hidden = !!d.off;
  if (d.off) return;
  const t = (s) => esc(String(s || '').slice(0, 19).replace('T', ' '));
  const wf = (f) => esc(f || '').replace(/wf:/g, '').replace(/,/g, ', ').replace(/=(\d+)/g, (_, s) => ` ${dur(s)}`) || '–';
  const row = (r, now) => `<tr><td>${t(r.start)}</td><td class="l"><b>${esc(r.call)}</b>${now ? ' <span class="ok">here now</span>' : ''}</td><td>${dur(r.secs)}</td><td class="l">${esc(r.addr)}</td><td class="l">${wf(r.freqs)}</td></tr>`;
  const open = [...(d.open || [])].sort((a, b) => b.start.localeCompare(a.start));
  $('#adm-vis').innerHTML = '<thead><tr><th>since (UTC)</th><th class="l">call</th><th>stayed</th><th class="l">address</th><th class="l">waterfall of</th></tr></thead><tbody>' +
    (open.map((r) => row(r, true)).join('') + (d.visits || []).map((r) => row(r)).join('') || '<tr><td class="l mut" colspan="5">no visitor yet</td></tr>') + '</tbody>';
  $('#adm-ref-n').textContent = (d.failed || []).length;
  $('#adm-failed').innerHTML = '<thead><tr><th>UTC</th><th class="l">address</th><th class="l">typed</th><th class="l">why</th></tr></thead><tbody>' +
    ((d.failed || []).map((r) => `<tr><td>${t(r.time)}</td><td class="l">${esc(r.addr)}</td><td class="l">${esc(r.typed)}</td><td class="l">${esc(r.why)}</td></tr>`).join('') || '<tr><td class="l mut" colspan="4">none</td></tr>') + '</tbody>';
}

async function loadLog(day) {
  const d = await api(`access${day ? `?day=${encodeURIComponent(day)}` : ''}`);
  if (!d.ok) return;
  const sel = $('#adm-day');
  sel.innerHTML = [...d.days].reverse().map((x) => `<option${x === d.day ? ' selected' : ''}>${x}</option>`).join('');
  A.log = d.lines || [];
  drawLog();
}
function drawLog() {
  const q = $('#adm-q').value.trim().toLowerCase();
  const rows = A.log.filter((l) => !q || l.join(' ').toLowerCase().includes(q)).reverse();
  $('#adm-n').textContent = `${rows.length} of ${A.log.length} lines (the day's last ${A.log.length >= 2000 ? 2000 : A.log.length})`;
  $('#adm-log').innerHTML = '<thead><tr><th>UTC</th><th class="l">call</th><th class="l">address</th><th></th><th class="l">path</th><th>status</th><th class="l">browser</th></tr></thead><tbody>' +
    rows.slice(0, 1000).map(([t, ip, m, p, st, ua, call]) => `<tr><td>${new Date(t * 1000).toISOString().slice(11, 19)}</td><td class="l">${esc(call || '–')}</td><td class="l">${esc(ip)}</td>` +
      `<td>${esc(m)}</td><td class="l">${esc(p)}</td><td>${st}</td><td class="l mut small">${esc(ua)}</td></tr>`).join('') + '</tbody>';
}
$('#adm-day').addEventListener('change', (e) => loadLog(e.target.value));
$('#adm-q').addEventListener('input', drawLog);

$('#adm-login').addEventListener('submit', async (e) => {
  e.preventDefault();
  const f = new FormData(e.target);
  if (!$('#adm-again-l').hidden && f.get('password') !== f.get('again')) { $('#adm-err').textContent = 'the two passwords differ'; return; }
  const body = { password: f.get('password') };
  if (!$('#adm-setup-l').hidden) body.setup = f.get('setup');
  const d = await api('login', body);
  if (!d.ok) { $('#adm-err').textContent = d.error || 'refused'; return; }
  $('#adm-err').textContent = '';
  e.target.reset();
  start();
});
$('#adm-out').addEventListener('click', async () => { await api('logout', {}); start(); });
$('#adm-pw').addEventListener('submit', async (e) => {
  e.preventDefault();
  const f = new FormData(e.target);
  if (f.get('password') !== f.get('again')) { $('#adm-pw-msg').textContent = 'the two new passwords differ'; return; }
  const d = await api('password', { old: f.get('old'), password: f.get('password') });
  $('#adm-pw-msg').innerHTML = d.ok ? '<span class="ok">changed — every other session ended</span>' : `<span class="bad">${esc(d.error || 'refused')}</span>`;
  if (d.ok) e.target.reset();
});

start();
