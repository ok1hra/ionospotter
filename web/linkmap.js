// linkmap.js — the status page's map in another application's frame
// (linkmap.html, docs/LINK.md "The map in a frame").
//
// The map, its layers and its filters are the page's own files (map.js,
// dxc.js, voacap.js), and so are its settings: window.SkView hands them what
// the page's map is set to — from this browser where the frame can read it
// (an application on the same host), else what a manager's page left on the
// server (/api/link/view) — and nothing is ever written back. Only the age
// and the zoom are set here too; such a choice holds until the page's own
// changes. A click goes to the application as "pick" with the mouse button;
// the calls shown go to it as "shown", and those it answers "worked" are grey.
//
// A visitor who has to sign in does it here: the page's cookie does not come
// to another site's frame, so the token is kept here and sent as a header.
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

// map.js and voacap.js use these of app.js's
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
function fmtKhz(khz) {
  const [i, f] = Number(khz).toFixed(1).split('.');
  return `${i.replace(/\B(?=(\d{3})+(?!\d))/g, '\u00a0')}.${f}`;
}

(() => {
  const $ = (s) => document.querySelector(s);
  const KEYS = ['skmap', 'skdxc', 'skwatch', 'skvoa'], POLL_MS = 10000, VIEW_MS = 30000;
  const FILES = ['map/map50.js', 'map/dxcc_prefix_aliases.js', 'map/dxcc_more.js', 'map/states.js', 'theme.js', 'map.js', 'cont.js', 'dxc.js', 'voacap.js'];
  const kept = (k) => { try { return localStorage.getItem(k) || ''; } catch (e) { return ''; } };
  const keep = (k, v) => { try { localStorage.setItem(k, v); } catch (e) { /* no storage in this frame */ } };
  let token = kept('sklinkmap-visitor'), visitor = '', appCall = '', ready = false, viewText = '';
  let data = null, worked = new Set(), shownKey = null, workersKnown = [], statusAt = 0, viewAt = 0;
  // own: { age, ageOf, zoom, zoomOf } — a choice made here and the page's it was made over
  const own = (() => { try { return JSON.parse(kept('sklinkmap') || '{}') || {}; } catch (e) { return {}; } })();

  const headers = () => (token ? { 'X-Sk-Visitor': token } : {});
  const get = (url) => IonoLink.get(url);
  function say(text, form) {
    $('#lm-msg').hidden = !text;
    $('#lm-text').textContent = text || '';
    $('#lm-sign').hidden = !form;
    if (form && !$('#lm-sign').call.value) $('#lm-sign').call.value = appCall;
  }

  // ---- the page's settings ---------------------------------------------------------
  const local = () => !!(kept('skmap') || kept('skdxc'));      // this frame reads the page's own storage
  async function readView() {
    const o = {};
    if (local()) for (const k of KEYS) o[k] = kept(k);
    else {
      const r = await get('api/link/view');
      if (!r.ok) throw new Error(`HTTP ${r.status}`);
      const v = await r.json();
      for (const k of KEYS) if (typeof v[k] === 'string') o[k] = v[k];
    }
    return o;
  }
  const field = (k, f, d) => { try { const v = JSON.parse(window.SkView[k] || '{}')[f]; return v === undefined ? d : v; } catch (e) { return d; } };
  // a change on the page: this small page starts over with it
  function changed(o) { if (viewText && JSON.stringify(o) !== viewText) location.reload(); }
  window.addEventListener('storage', (e) => {
    if (ready && KEYS.includes(e.key)) setTimeout(() => readView().then(changed).catch(() => {}), 500);
  });

  function ages() { for (const b of document.querySelectorAll('#lm-age button')) b.classList.toggle('on', Number(b.dataset.age) === Dxc.age()); }
  function zooms() { $('#lm-zoom [data-z="0"]').classList.toggle('on', !SkMap.zoomKm()); }

  // ---- drawing -----------------------------------------------------------------------
  const plain = (band) => String(band || '').replace(/-\d+$/, '');      // 80m-2 is 80m
  function draw() {
    if (!ready || !data) return;
    const now = Date.now() / 1000 + data.skew, last = new Map();
    // as the page: what its filters leave, a call once at its newest spot
    for (const s of data.spots) {
      const x = { ...s, age: Math.max(0, now - s.t) }, o = last.get(s.call);
      if (Dxc.passes(x) && (!o || s.t > o.t)) last.set(s.call, x);
    }
    const list = [...last.values()];
    SkMap.update(list.map((s) => ({ ...s, watch: Dxc.watched(s.call), worked: worked.has(`${s.call}|${plain(s.band)}`) })), data.station);
    $('#lm-n').textContent = `${list.length} station${list.length === 1 ? '' : 's'}`;
    const shown = list.map((s) => ({ call: s.call, band: plain(s.band), hz: Math.round(s.khz * 1000) }));
    const key = shown.map((s) => `${s.call}|${s.band}`).sort().join();
    if (key !== shownKey) { shownKey = key; IonoLink.send('shown', { spots: shown }); }
  }

  async function poll() {
    try {
      if (!document.hidden) {
        const r = await get('api/spots?minutes=30');
        if (r.status === 401) { token = ''; keep('sklinkmap-visitor', ''); await signIn(); }
        else if (r.status === 429) say('This spotter has no free place for another window now.');
        else if (!r.ok) throw new Error(`HTTP ${r.status}`);
        else {
          const d = await r.json();
          if (Date.now() - statusAt > 60000) {
            const st = await get('status.json');
            if (st.ok) {
              const j = await st.json();
              statusAt = Date.now();
              workersKnown = j.hub ? j.hub.workers.map((w) => w.name) : [];
              Voacap.setStatus(j.voacap, j.locator);
            }
          }
          Dxc.update([], [], workersKnown);
          const station = { locator: d.locator, centre: d.centre || null, call: d.call, visitor };
          if (!data) SkMap.update([], station);         // the centre before the filters by distance
          data = { spots: d.spots, station, skew: d.now - Date.now() / 1000 };
          say('');
          draw();
        }
        if (Date.now() - viewAt > VIEW_MS) { viewAt = Date.now(); changed(await readView()); }
      }
    } catch (e) {
      if (!data) say('IonoSpotter does not answer. Trying again…');
    }
    setTimeout(poll, POLL_MS);
  }

  // ---- signing in ----------------------------------------------------------------------
  let signed = null;
  async function signIn() {
    const v = await (await get('api/visitor')).json();
    visitor = v.call || '';
    if (!v.need) return;
    say('This spotter asks its visitors for their call. It keeps a log of who watched and when.', true);
    IonoLink.send('error', { error: 'login', text: 'the map asks for a sign-in' });
    await new Promise((ok) => { signed = ok; });
  }
  $('#lm-sign').addEventListener('submit', async (e) => {
    e.preventDefault();
    try {
      const r = await fetch('api/visitor', { method: 'POST', cache: 'no-store', body: new URLSearchParams({ call: e.target.call.value, token: '1' }) });
      const j = await r.json().catch(() => ({}));
      if (!r.ok || !j.token) { say(j.error || 'not signed in', true); return; }
      token = j.token; visitor = j.call;
      keep('sklinkmap-visitor', token);
      say('…');
      if (signed) signed();
    } catch (err) { say('IonoSpotter does not answer.', true); }
  });

  // ---- the start -----------------------------------------------------------------------
  const load = (src) => new Promise((ok, no) => {
    const s = document.createElement('script');
    s.src = src; s.onload = ok; s.onerror = () => no(new Error(src));
    document.head.appendChild(s);
  });
  async function start() {
    await IonoLink.start({
      role: 'map', headers,
      hello: (a) => {
        appCall = a.call;
        const inp = $('#lm-sign').call;
        if (!inp.value) inp.value = appCall;
        shownKey = null; draw();                        // it asks anew: the calls again
      },
      worked: (list) => {
        worked = new Set((Array.isArray(list) ? list : []).map((s) => `${s && s.call}|${s && s.band}`));
        draw();
      },
    });
    if (!IonoLink.state().on) { say('The link is off in this spotter: Settings → Spots out → Link.'); return; }
    await signIn();
    const v = await readView();
    viewText = JSON.stringify(v); viewAt = Date.now();
    window.SkView = v;
    for (const f of FILES) await load(f);
    const zoomOf = field('skmap', 'zoom', 0), ageOf = field('skdxc', 'age', 30);
    if (own.zoomOf === zoomOf && own.zoom !== undefined) SkMap.setZoom(own.zoom);
    if (own.ageOf === ageOf && own.age) Dxc.setAge(own.age);
    const keepOwn = () => keep('sklinkmap', JSON.stringify(own));
    SkMap.mount($('#skmap'), {
      pick: (s, button) => IonoLink.send('pick', { button, call: s.call, hz: Math.round(s.khz * 1000), mode: s.mode, band: plain(s.band), snr_db: s.snr }),
      zoomed: (km) => { own.zoom = km; own.zoomOf = zoomOf; keepOwn(); zooms(); },
    });
    $('#lm-zoom').addEventListener('click', (e) => { if (e.target.dataset.z) SkMap.zoom(Number(e.target.dataset.z)); });
    $('#lm-age').addEventListener('click', (e) => {
      const a = Number(e.target.dataset.age);
      if (!a) return;
      Dxc.setAge(a);
      own.age = a; own.ageOf = ageOf; keepOwn(); ages(); draw();
    });
    ready = true;
    ages(); zooms();
    let raf = 0;
    new ResizeObserver(() => { cancelAnimationFrame(raf); raf = requestAnimationFrame(() => SkMap.redraw()); }).observe($('#skmap'));
    setInterval(draw, 60000);                            // the ages, the night
    poll();
  }
  const go = () => start().catch(() => { say('IonoSpotter does not answer. Trying again…'); setTimeout(() => location.reload(), 15000); });
  go();
})();
