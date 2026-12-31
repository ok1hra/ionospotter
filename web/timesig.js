// The page Time signals (#tab-time; docs/TIMESIGNALS.md): the long-wave time
// signals one band holds — each station's clock as it is read, how far its
// second is from the reference's and from the station's computer's, the minute as it
// comes, and those distances over time. Everything from GET /api/time
// (timesig.h) and status.json's "timesig"; the page is in the rail while a
// band decodes them. Plain JS, uses app.js's $, on, esc, fmt, fmtKhz,
// getJSON, tabs, tab and status, charts.js and map.js.
'use strict';

const TimeSig = (() => {
  const S = { d: null, hist: null, histAt: 0, at: 0, off: 0, hours: 6, ref: '', busy: false, timer: 0 };
  const STATE = { nothing: ['no carrier', '', 'its carrier is not heard now'],
    carrier: ['carrier', '', 'the carrier is there; its seconds are not found yet'],
    seconds: ['seconds', '', 'its seconds are found; the minute is being read'],
    time: ['read once', 'warn', 'a whole code read; a second one must say the same'],
    locked: ['locked', 'ok', 'two codes in a row said the same time'] };
  const two = (n) => String(n).padStart(2, '0');
  const WD = ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat', 'Sun'];
  // a time between two clocks: µs up to 10 ms, then ms
  function span(us, coarse) {
    if (us === null || us === undefined) return '–';
    const sign = us > 0 ? '+' : us < 0 ? '−' : '';
    const a = Math.abs(us);
    if (coarse || a >= 10000) return `${sign}${fmt(a / 1000, coarse ? 0 : 1)} ms`;
    return `${sign}${fmt(a, a < 10 ? 1 : 0)} µs`;
  }
  const signed = (v, d) => (v === null || v === undefined ? '–' : `${v > 0 ? '+' : v < 0 ? '−' : ''}${fmt(Math.abs(v), d)}`);
  const name = (k) => ((S.d && S.d.stations.find((s) => s.key === k)) || { name: k }).name;
  const hms = (ms) => new Date(ms).toISOString().slice(11, 19);
  const utcOf = (s) => (s.utc ? s.utc * 1000 + (Date.now() + S.off - s.utc_at) : null);

  // ---- the clocks and what they differ by ----------------------------------------
  // the newest minute's distance, and beside it how sure it is
  function rows(d) {
    return d.stations.map((s) => {
      const hz = `<small class="mut">${esc(fmtKhz(Math.round(s.hz) / 1000, null))} kHz</small>`;
      const who = `<td class="l"><b>${esc(s.name)}</b> ${hz}</td>`;
      if (!s.rx) return `<tr class="off">${who}<td class="l mut" colspan="7">outside the band at its rate</td><td class="l mut">${esc(s.place)}</td></tr>`;
      const [word, cls, tip] = STATE[s.state] || [s.state, '', ''];
      const m = s.min, ref = d.ref === s.key;
      const off = m && m.seconds_off;
      return `<tr${s.state === 'nothing' ? ' class="off"' : ''}>${who}` +
        `<td class="l"><span class="ts-st ${cls}" title="${esc(tip)}">${esc(word)}</span></td>` +
        `<td class="ts-dev">${!m ? '–' : ref ? '<span class="mut">reference</span>' : off ? `<span class="bad">${signed(off, 0)} s</span>` : `<b>${span(m.dev_us, d.coarse)}</b>`}</td>` +
        `<td>${m && m.se_us !== null ? `±${fmt(m.se_us, m.se_us < 10 ? 1 : 0)}` : '–'}</td>` +
        `<td>${m ? span(m.pc_us, d.coarse) : '–'}</td>` +
        `<td class="ts-clock" data-ts="${esc(s.key)}">${s.utc ? hms(utcOf(s)) : '–'}</td>` +
        `<td>${m && !ref ? signed(m.carrier_ppb, 1) : '–'}</td>` +
        `<td>${s.state === 'nothing' ? '–' : fmt(s.snr)}</td>` +
        `<td class="l mut">${esc(s.place)}${s.km !== undefined ? ` · ${fmt(s.km)} km` : ''}</td></tr>`;
    }).join('');
  }
  function said(l) {                                // what the last code said, in words
    if (!l) return '';
    const o = l.offset_min, z = `UTC${o < 0 ? '−' : '+'}${Math.floor(Math.abs(o) / 60)}${o % 60 ? `:${two(Math.abs(o) % 60)}` : ''}`;
    return [`${WD[l.wday] || ''} ${l.local.slice(0, 16)} ${z}`, l.dut1_ms !== null && l.dut1_ms !== undefined ? `DUT1 ${signed(l.dut1_ms, 0)} ms` : '',
      l.dst_change ? 'the summer time changes within the hour' : '', l.leap ? 'a leap second is coming' : '',
      l.fixed ? 'put right by its error correction' : ''].filter(Boolean).join(' · ');
  }
  function codes(d) {
    return d.stations.filter((s) => s.rx).map((s) =>
      `<tr><td class="l"><b>${esc(s.name)}</b></td><td class="l says">${esc(said(s.last)) || '<span class="mut">nothing read yet</span>'}</td>` +
      `<td>${fmt(s.ok)}</td><td>${fmt(s.bad)}</td><td class="l ts-bits">${esc(s.bits || '') || '<span class="mut">–</span>'}</td></tr>`).join('');
  }
  function drawNow() {
    const d = S.d;
    if (!d || !d.on) return;
    const b = d.bands[0] || {}, rx = d.stations.filter((s) => s.rx && s.key !== 'dcf77p');
    const lk = rx.filter((s) => s.state === 'locked').length;
    $('#time-note').textContent = `${b.band || ''}: ${fmtKhz((b.centre_hz - b.rate / 2) / 1000, 0)}–${fmtKhz((b.centre_hz + b.rate / 2) / 1000, 0)} kHz · ` +
      `${lk} of ${rx.length} stations locked` + (d.measured ? ` · measured over the minute around ${hms(d.measured * 1000)}` : ' · the first measurement takes three minutes');
    $('#time-now').innerHTML = `<thead><tr><th class="l">station</th><th class="l">state</th>` +
      `<th title="its second against the reference's, both signals' ways here taken off: + = late">late by</th><th title="the measurement's own scatter over the minute (standard error, µs)">± µs</th>` +
      `<th title="its second against the clock of the station's computer, its way here taken off; the network's and the board's delay stay in">late here</th><th title="the time it sends, UTC">UTC</th>` +
      `<th title="its carrier against the reference's carrier, parts in 10⁹">carrier ppb</th><th title="the carrier over the noise of 2500 Hz, dB">SNR</th><th class="l">transmitter</th></tr></thead><tbody>${rows(d)}</tbody>`;
    $('#time-codes').innerHTML = `<thead><tr><th class="l">station</th><th class="l">the last whole code said</th>` +
      `<th title="codes read whole, their checks right">read</th><th title="codes whose checks failed">failed</th><th class="l" title="the minute as it is being received (PCSK225 sends short frames instead)">this minute, second by second</th></tr></thead><tbody>${codes(d)}</tbody>`;
    const sel = $('#time-ref');
    const opts = d.stations.filter((s) => s.rx);
    if (sel.dataset.sig !== opts.map((s) => s.key).join()) {
      sel.dataset.sig = opts.map((s) => s.key).join();
      sel.innerHTML = `<option value="">the best received</option>${opts.map((s) => `<option value="${esc(s.key)}">${esc(s.name)}</option>`).join('')}`;
      sel.value = S.ref;
    }
    const clk = d.clock_ppm;
    $('#time-sub').textContent = `Late by: against ${d.ref ? name(d.ref) : 'the best received'}, each signal's way here taken off` +
      `${d.place ? '' : ' (not now: the station has no locator)'}. Late here: against the clock of the station's computer, with the delay of the network and the board in it.` +
      `${clk === null ? '' : ` By all the carriers the board's clock runs ${signed(clk, 3)} ppm.`}${d.coarse ? ' From outside the times are whole milliseconds.' : ''}`;
  }
  function clocks() {                               // the clocks go on between two answers
    for (const c of document.querySelectorAll('#time-now .ts-clock')) {
      const s = S.d && S.d.stations.find((x) => x.key === c.dataset.ts);
      const t = s && s.utc ? hms(utcOf(s)) : '–';
      if (c.textContent !== t) c.textContent = t;
    }
  }

  // ---- over time: a plot a station, each on its own scale -------------------------
  function drawHist() {
    const h = S.hist && S.hist.hist, box = $('#time-hist');
    if (!h || !S.d) return;
    const what = $('#time-what .on').dataset.w, coarse = S.hist.coarse;
    const t = Array.from({ length: h.n }, (_, i) => h.t0 + i * h.step);
    const site = typeof spots !== 'undefined' && spots && spots.centre ? spots.centre : null;
    const label = (i) => `${new Date(t[i] * 1000).toISOString().slice(5, 16).replace('T', ' ')} UTC`;
    const x = { t, spanH: S.hours, label, step: h.step, site, sun: typeof SkMap !== 'undefined' ? { at: SkMap.subsolar, alt: SkMap.sunAlt } : null };
    const set = h[what] || {}, keys = S.d.stations.filter((s) => s.rx && set[s.key] && !(what === 'dev' && S.hist.ref === s.key)).map((s) => s.key);
    const sig = `${what}|${keys.join()}`;
    if (box.dataset.sig !== sig) {
      box.dataset.sig = sig;
      box.innerHTML = keys.map((k) => `<div class="ts-line"><div class="ts-name"><b>${esc(name(k))}</b><span class="mut" data-m="${esc(k)}"></span></div>` +
        `<div class="chart" data-c="${esc(k)}"></div></div>`).join('');
    }
    const us = what === 'dev' || what === 'pc';
    for (const k of keys) {
      const v = set[k], got = v.filter((y) => y !== null).sort((a, b) => a - b);
      const med = got.length ? got[Math.floor(got.length / 2)] : null;
      const say = (y) => (us ? span(y, coarse) : what === 'clock' ? `${signed(y, 3)} ppm` : `${fmt(y, 1)} dB-Hz`);
      box.querySelector(`[data-m="${k}"]`).textContent = med === null ? 'nothing in this range' : `median ${say(med)}`;
      // a clock's ppm would sit in one step of ten: its plot counts in ppb
      const val = what === 'clock' ? v.map((y) => (y === null ? null : y * 1000)) : v;
      Charts.line(box.querySelector(`[data-c="${k}"]`), x, val, { name: name(k), color: SkTheme.c('--accent'), height: 84, minSpan: coarse && us ? 4000 : 40,
        fmtV: (y) => say(what === 'clock' ? y / 1000 : y),
        fmtTick: (y) => (what === 'clock' ? fmt(y / 1000, 2) : us && Math.abs(y) >= 10000 ? `${fmt(y / 1000, 0)} ms` : fmt(y)) });
    }
    const unit = { dev: `late against ${S.hist.ref ? name(S.hist.ref) : 'the reference'}, µs — the ways here taken off`, pc: 'late against the clock of the station\'s computer, µs — the ways here taken off',
      clock: 'the board\'s clock as each carrier says it, ppm: where one goes apart from the rest, its transmitter does', cn0: 'the carrier over the noise in 1 Hz, dB' }[what];
    $('#time-hist-sub').textContent = `${unit}. ${h.step === 60 ? 'A point a minute' : `A point the median of ${h.step / 60} minutes`}, each station on a scale of its own.`;
  }

  // ---- asking -----------------------------------------------------------------------
  async function load(force) {
    if (S.busy) return;
    S.busy = true;
    const withHist = force || Date.now() - S.histAt > 60000;
    try {
      const q = new URLSearchParams();
      if (withHist) q.set('hours', String(S.hours));
      if (S.ref) q.set('ref', S.ref);
      const d = await getJSON(`api/time${q.toString() ? `?${q}` : ''}`);
      S.off = d.now ? d.now - Date.now() : 0;
      S.d = d;
      S.at = Date.now();
      if (withHist && d.hist) { S.hist = d; S.histAt = Date.now(); }
      drawNow();
      if (withHist && d.hist) drawHist();
    } catch (e) { /* the page's own poll says what is wrong */ }
    S.busy = false;
  }
  tabs.time = {
    enter() { load(true); clearInterval(S.timer); S.timer = setInterval(clocks, 250); },
    leave() { clearInterval(S.timer); S.timer = 0; },
    refresh() { return Date.now() - S.at > 4500 ? load(false) : null; },
  };
  on('#time-range', 'click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    S.hours = Number(b.dataset.h);
    for (const o of document.querySelectorAll('#time-range button')) o.classList.toggle('on', o === b);
    load(true);
  });
  on('#time-what', 'click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    for (const o of document.querySelectorAll('#time-what button')) o.classList.toggle('on', o === b);
    drawHist();
  });
  on('#time-ref', 'change', (e) => { S.ref = e.target.value; load(true); });
  let rs = 0;
  addEventListener('resize', () => { clearTimeout(rs); rs = setTimeout(() => { if (tab === 'time') drawHist(); }, 150); });
  if (tab === 'time') tabs.time.enter();
  return { state: S, span };
})();
