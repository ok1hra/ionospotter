// admin.js — the IonoSpotter Server's manager (docs/SERVER.md "The manager"):
// sign-in, the server's state, the stations kept (release a key, block,
// drop), the visitors' log, the password. Every answer of /api/admin is the
// manager's only; this page holds no data of its own.
'use strict';

const $ = (q) => document.querySelector(q);
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const when = (t) => (t ? new Date(t * 1000).toISOString().slice(0, 16).replace('T', ' ') : '–');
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
  await Promise.all([loadClients(), loadLog()]);
  clearInterval(A.timer);
  A.timer = setInterval(refresh, 15000);
}

async function refresh() {
  const s = await api('state');
  if (!s.manager) { clearInterval(A.timer); start(); return; }
  drawServer(s.server);
  loadClients();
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
    ['update', esc([u.mode, u.latest ? `latest ${u.latest}` : '', u.newer ? 'a newer one waits' : '', u.result,
      u.why_not ? `this copy only reports: ${u.why_not}` : ''].filter(Boolean).join(' · ') || '–')],
  ].map(([k, x]) => `<span class="k">${k}</span><span>${x}</span>`).join('');
}

async function loadClients() {
  const d = await api('clients');
  if (!d.ok) return;
  const on = new Map((d.online || []).map((s) => [s.call, s]));
  const rows = (d.kept || []).sort((a, b) => (on.has(b.call) - on.has(a.call)) || a.call.localeCompare(b.call));
  $('#adm-st').innerHTML = '<thead><tr><th>Station</th><th>key</th><th>first seen (UTC)</th><th>now</th><th></th></tr></thead><tbody>' +
    rows.map((c) => {
      const o = on.get(c.call);
      const now = c.blocked ? '<span class="bad">blocked</span>'
        : o ? `<span class="ok">online</span> since ${when(o.since)} · ${esc(o.version)} · ${o.spots} spots${o.dropped ? `, <span class="warn">${o.dropped} dropped</span>` : ''}${o.wf ? ' · 🔊 shares its waterfall' : ''}`
        : '<span class="mut">offline</span>';
      const b = (act, label, tip) => `<button type="button" class="small" data-act="${act}" data-call="${esc(c.call)}" title="${esc(tip)}">${label}</button>`;
      return `<tr><td class="l"><b>${esc(c.call)}</b>${o && o.name ? ` <small class="mut">${esc(o.name)}</small>` : ''}</td>` +
        `<td><code>${c.fingerprint ? esc(c.fingerprint) : '<span class="mut">released</span>'}</code></td><td>${when(c.first)}</td>` +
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
  $('#adm-log').innerHTML = '<thead><tr><th>UTC</th><th>address</th><th></th><th>path</th><th>status</th><th>browser</th></tr></thead><tbody>' +
    rows.slice(0, 1000).map(([t, ip, m, p, st, ua]) => `<tr><td>${new Date(t * 1000).toISOString().slice(11, 19)}</td><td class="l">${esc(ip)}</td>` +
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
