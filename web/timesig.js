// The page Time signals (#tab-time; docs/TIMESIGNALS.md): UTC averaged from
// them all on a studio clock, the minute as it is read, where each station puts
// the second (the three drawn by time-dial.js) and who the NTP server gives the
// time to (docs/NTP.md); then the
// long-wave time signals one band holds, the strongest first, the best one lit
// — each station's clock as it is read, how far its
// second is from the reference's and from the station's computer's, the minute as it
// comes, and those distances over time; of a band on both antennas also which
// one each is taken from, and how the other hears it. A station's name leads to
// the waterfall, its palette TIME (time-palette.js). Everything from GET /api/time
// (timesig.h) and status.json's "timesig"; the page is in the rail while a
// band decodes them. Plain JS, uses app.js's $, on, esc, fmt, fmtKhz,
// getJSON, tabs, tab, status and antIn, charts.js and map.js.
'use strict';

const TimeSig = (() => {
  const S = { d: null, hist: null, histAt: 0, at: 0, off: 0, asked: [], hours: 6, ref: '', busy: false, timer: 0, sec: -1, lanes: [], min: null, minAt: 0, asking: false };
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
  const round = (us, coarse) => (us < 1000 ? `${fmt(us)}\u00a0µs` : `${fmt(us / 1000, coarse || us > 1e6 ? 0 : 1)}\u00a0ms`);   // about how much
  const signed = (v, d) => (v === null || v === undefined ? '–' : `${v > 0 ? '+' : v < 0 ? '−' : ''}${fmt(Math.abs(v), d)}`);
  const name = (k) => ((S.d && S.d.stations.find((s) => s.key === k)) || { name: k }).name;
  const twoAnts = (d) => !!d && d.bands.some((b) => b.ants === 2);
  const antTag = (k) => (k === 0 || k === 1 ? `<b class="ts-in${k + 1}">IN${k + 1}</b>` : '–');
  const hms = (ms) => new Date(ms).toISOString().slice(11, 19);
  const utcOf = (s) => (s.utc ? s.utc * 1000 + (Date.now() + S.off - s.utc_at) : null);

  // ---- the order: the strongest first, as its SNR is shown; then what is not heard, then what the band has not
  const db = (s) => (!s.rx ? -2e3 : s.state === 'nothing' || s.snr === null || s.snr === undefined ? -1e3 : Math.round(s.snr));
  const sorted = (d) => d.stations.map((s, i) => [s, i]).sort((a, b) => db(b[0]) - db(a[0]) || a[1] - b[1]).map(([s]) => s);
  // the best: the strongest that is locked, else the strongest read once
  function best(d) {
    const l = sorted(d).filter((s) => s.rx);
    return (l.find((s) => s.state === 'locked') || l.find((s) => s.state === 'time') || { key: '' }).key;
  }
  const tag = (d, s) => (best(d) === s.key ? ' <span class="ts-tag" title="the strongest signal that is read">best</span>' : '');
  const list = (d, keys) => keys.map((k) => name(k)).join(', ');

  // ---- the averaged clock, large ---------------------------------------------------
  const MONTH = ['January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'];
  const DAY = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'];
  // UTC now, ms: the averaged clock's; before it runs the best station's own; null = neither
  function utcNow() {
    const d = S.d;
    if (!d || !d.on) return null;
    if (d.avg && d.avg.utc_ms) return d.avg.utc_ms + (Date.now() + S.off - d.now);
    const s = d.stations.find((x) => x.key === best(d));
    return s && s.utc ? utcOf(s) : null;
  }
  const tone = () => ['ok', 'warn'].find((k) => $('#time-clock').classList.contains(k)) || 'text';
  function bigClock() {
    const c = $('#time-clock'), ms = utcNow(), x = ms === null ? null : new Date(ms);
    TimeDial.dial($('#time-dial'), { t: x ? hms(ms) : '--:--:--', ms: x ? x.getUTCMilliseconds() : 0, tone: `--${tone()}` });
    const t = x ? hms(ms) : '--:--:--', dt = x ? `${DAY[x.getUTCDay()]} ${x.getUTCDate()} ${MONTH[x.getUTCMonth()]} ${x.getUTCFullYear()} · UTC` : 'no station read yet';
    if (c.textContent !== t) c.textContent = t;
    if ($('#time-date').textContent !== dt) $('#time-date').textContent = dt;
  }
  function drawAvg(d) {
    const a = d.avg, s = d.stations.find((x) => x.key === best(d));
    let t = '';
    // green: averaged from what is measured now; yellow: going on without a station; plain: one station's time as read
    const c = $('#time-clock').classList, sure = $('#time-sure'), runs = !!a && (a.state === 'on' || a.state === 'hold');
    c.toggle('ok', runs && a.state === 'on'); c.toggle('warn', runs && a.state === 'hold');
    sure.hidden = !(runs && a.sigma_us);
    if (!sure.hidden) sure.innerHTML = `<b>±${round(a.sigma_us)}</b> <span class="mut">against true UTC</span>`;
    if (a && (a.state === 'on' || a.state === 'hold')) {
      const who = a.used.filter((k) => !(k === 'dcf77' && a.used.includes('dcf77p')));
      const pc = Math.abs(a.pc_us) < (d.coarse ? 1000 : 50) ? 'The clock of the station\'s computer agrees with it' : `The clock of the station's computer is ${round(Math.abs(a.pc_us), d.coarse)} ${a.pc_us > 0 ? 'ahead' : 'behind'}`;
      t = (a.state === 'hold' ? `<b class="warn">No station is measured now</b> — the clock goes on by the last ${fmt(a.minutes)} minutes of them, ${a.age_s < 5400 ? `${fmt(a.age_s / 60)} minutes` : `${fmt(a.age_s / 3600, 1)} hours`} ago. `
        : `<b>Averaged from ${esc(list(d, who))}</b> over ${fmt(a.minutes)} minute${a.minutes === 1 ? '' : 's'}${who.length > 1 ? `, ${esc(name(a.best))} counting the most` : ''}; each signal's way here and the receiver's own delay are taken off. `) +
        `${pc}.`;
    } else if (a && a.state === 'place') {
      t = `${s ? `This is ${esc(s.name)}'s time as it is read. ` : ''}An average needs the station's locator: without it the signals' ways here are not known.`;
    } else {
      t = s ? `This is ${esc(s.name)}'s time as it is read${a ? `; the average of all of them runs once ${fmt(a.need)} minutes are measured (${fmt(Math.min(a.minutes, a.need))} so far)` : ''}.`
        : 'The clock runs once a station is read: two whole minutes of a code that say the same.';
    }
    $('#time-avg').innerHTML = t;
  }

  // ---- the minute as it is read, and where each station puts the second -----------------
  // A row a transmitter: DCF77 is one, by its amplitude or its phase. Those read now, those the clock stood on last.
  const READS = new Set(['seconds', 'time', 'locked']);
  function lanes(d) {
    const a = d.avg || {}, says = a.says || {}, used = a.used || [], of = (k) => d.stations.find((s) => s.key === k);
    const read = (s) => !!s && READS.has(s.state);
    const l = sorted(d).filter((s) => s.rx && s.key !== 'dcf77p').map((s) => {
      const p = s.key === 'dcf77' ? of('dcf77p') : null;
      return { key: s.key, code: !read(s) && read(p) ? p.key : s.key, name: s.name, on: read(s) || read(p), how: says[s.key] || (p && says[p.key]) || null, phase: !!(p && says[p.key]),
        was: used.includes(s.key) || !!(p && used.includes(p.key)) };
    }).filter((x) => x.on || x.was);
    // the surest first; two about as sure do not change places with every minute. Where that is not told (from outside,
    // before the average runs) the one whose code is written over the tape, then the strongest
    const had = S.lanes.map((x) => x.key), sd = (x) => (x.how ? x.how.sd_us : 1e9);
    l.sort((x, y) => (had.includes(x.key) ? had.indexOf(x.key) : 99) - (had.includes(y.key) ? had.indexOf(y.key) : 99));
    for (let moved = true; moved;) {
      moved = false;
      for (let i = 1; i < l.length; i++) if (sd(l[i - 1]) > 1.25 * sd(l[i])) { [l[i - 1], l[i]] = [l[i], l[i - 1]]; moved = true; }
    }
    const k = l.findIndex(told);
    if (!a.says && k > 0) l.unshift(...l.splice(k, 1));
    return l;
  }
  const told = (l) => l.on && typeof TimePal !== 'undefined' && TimePal.parts(l.code, '').length > 0;      // its code's parts are known here
  function drawTape() {
    const ms = utcNow(), none = ms === null || !S.lanes.length;
    $('#time-min').hidden = none;
    if (none) return;
    const sec = Math.floor(ms / 1000) % 60, late = Date.now() - S.minAt > 10000;
    const rows = S.lanes.map((l) => {
      const m = !late && l.on && S.min ? S.min.get(l.code) : null;
      // a symbol is read some seconds after it was sent: just after a minute began the answer is still the one before
      const same = m && m.sec <= sec;
      return { name: l.name, code: l.code, on: l.on, step: m ? m.step : 1, now: same ? m.bits : '', was: !m ? '' : same ? m.was : m.bits };
    });
    const r = rows.find(told);
    const box = $('#time-tape');
    for (const k of ['ok', 'warn']) box.classList.toggle(k, tone() === k);
    TimeDial.tape(box, { rows, sec, who: r ? r.name : '', parts: r ? TimePal.parts(r.code, r.now) : [] });
  }
  // … its symbols, once a second while the page is looked at
  async function askMinute() {
    if (S.asking || document.hidden || !S.lanes.some((l) => l.on)) return;
    S.asking = true;
    try {
      const m = await getJSON('api/time?minute=1');
      if (m.on) { S.min = new Map(m.stations.map((s) => [s.key, s])); S.minAt = Date.now(); drawTape(); }
    } catch (e) { /* the page's own poll says what is wrong */ }
    S.asking = false;
  }
  // each station's second against the averaged clock's: from outside its microseconds are not told, so not drawn
  function drawSpread() {
    const d = S.d, a = d && d.avg, on = !!a && (a.state === 'on' || a.state === 'hold') && !d.coarse && !!S.lanes.length;
    $('#time-spread').hidden = !on;
    if (!on) return;
    const sure = round(a.sigma_us), side = (us) => (us > 0 ? 'later' : 'earlier');
    $('#time-spread-sub').textContent = a.state === 'hold' ? `none is measured now; the band: how sure the clock still is, ±${sure}` : `the bar: how surely that is known; the band: the averaged clock itself, ±${sure}`;
    const rows = S.lanes.map((l) => {
      const h = a.state === 'on' ? l.how : null;
      return { name: l.name, on: !!h, off: h ? h.off_us : null, sd: h ? h.sd_us : 0, in: !!h && h.in,
        tip: !h ? `${l.name}: not measured this minute` : `${l.name}${l.phase ? ', by its phase' : ''}: its second begins ${round(Math.abs(h.off_us))} ${side(h.off_us)} than the averaged clock's, known to ±${round(h.sd_us)}; its way here and what its signal is known to come late by are taken off${h.in ? '' : ' — too far from the others, left out'}` };
    });
    TimeDial.spread($('#time-spread-p'), { rows, sigma: a.sigma_us, tone: a.state === 'hold' ? 'warn' : 'ok', pc: -a.pc_us,
      pcTip: `the clock of the station's computer: its second begins ${round(Math.abs(a.pc_us))} ${side(-a.pc_us)}`,
      label: `Where each station puts the beginning of the second against the averaged clock: ${rows.filter((r) => r.off !== null).map((r) => `${r.name} ${span(r.off)}`).join(', ') || 'none measured now'}; the station's computer ${span(-a.pc_us)}; + is late` });
  }
  // the NTP server's state: the home network and the manager alone get it
  function drawNtp(d) {
    const n = d.ntp, p = $('#time-ntp'), rows = (n && n.on && n.list) || [];
    p.hidden = !n;
    $('#time-ntp-w').hidden = !rows.length;
    if (!n) return;
    p.classList.toggle('warn', !!(n.on && !n.up)); p.classList.toggle('mut', !(n.on && !n.up));
    p.textContent = !n.on ? 'NTP server: off — Settings → System turns it on, and the home network can take this time.'
      : !n.up ? `NTP server: not running — ${n.why || 'it is starting'}${status && status.ntp_grant ? ' (Settings → System → NTP server has the command that gives it)' : ''}`
      : `NTP server: UDP port ${n.port}${n.this_pc ? ', this computer alone (the test signal\'s time)' : ''} · ${n.synced ? `gives this time, sure to ±${fmt(n.disp_us / 1000, 1)} ms` : 'tells its clients it has no time yet'} · ${fmt(n.clients)} client${n.clients === 1 ? '' : 's'} in the last hour.`;
    if (rows.length) {
      $('#time-ntp-t').innerHTML = '<thead><tr><th class="l">NTP client</th><th title="questions since this run began">asked</th><th title="UTC">last</th><th title="the NTP version it speaks">version</th></tr></thead><tbody>' +
        rows.map((r) => `<tr><td class="l">${esc(r.addr)}</td><td>${fmt(r.n)}</td><td>${hms(r.last)}</td><td>${r.v}</td></tr>`).join('') + '</tbody>';
    }
  }

  // ---- the clocks and what they differ by ----------------------------------------
  // the newest minute's distance, and beside it how sure it is
  function rows(d) {
    const ab = twoAnts(d);
    return sorted(d).map((s) => {
      const hz = `<small class="mut">${esc(fmtKhz(Math.round(s.hz) / 1000, null))} kHz</small>`;
      const pal = typeof TimePal !== 'undefined' && TimePal.has(s.key);
      const who = `<td class="l">${s.rx ? `<a class="ts-wf" href="#listen=${Math.round(s.hz)}&amp;mode=TIME" data-wf="${esc(s.key)}" title="${pal ? 'the waterfall on its carrier, with the palette TIME: how it is read' : 'the waterfall on its carrier'}">${SkTheme.icon('waterfall')}<b>${esc(s.name)}</b></a>` : `<b>${esc(s.name)}</b>`} ${hz}${tag(d, s)}</td>`;
      if (!s.rx) return `<tr class="off">${who}<td class="l mut" colspan="${ab ? 8 : 7}">outside the band at its rate</td><td class="l mut">${esc(s.place)}</td></tr>`;
      const [word, cls, tip] = STATE[s.state] || [s.state, '', ''];
      const m = s.min, ref = d.ref === s.key;
      const off = m && m.seconds_off;
      return `<tr${s.state === 'nothing' ? ' class="off"' : tag(d, s) ? ' class="ts-best"' : ''}>${who}` +
        `<td class="l"><span class="ts-st ${cls}" title="${esc(tip)}">${esc(word)}</span></td>` +
        `<td class="ts-dev">${!m ? '–' : ref ? '<span class="mut">reference</span>' : off ? `<span class="bad">${signed(off, 0)} s</span>` : `<b>${span(m.dev_us, d.coarse)}</b>`}</td>` +
        `<td>${m && m.se_us !== null ? `±${fmt(m.se_us, m.se_us < 10 ? 1 : 0)}` : '–'}</td>` +
        `<td>${m ? span(m.pc_us, d.coarse) : '–'}</td>` +
        `<td class="ts-clock" data-ts="${esc(s.key)}">${s.utc ? hms(utcOf(s)) : '–'}</td>` +
        `<td>${m && !ref ? signed(m.carrier_ppb, 1) : '–'}</td>` +
        `<td>${s.state === 'nothing' ? '–' : fmt(s.snr)}</td>` +
        (ab ? `<td class="l">${s.state === 'nothing' ? '–' : antTag(m ? m.ant : s.ant)}</td>` : '') +
        `<td class="l mut">${esc(s.place)}${s.km !== undefined ? ` · ${fmt(s.km)} km` : ''}</td></tr>`;
    }).join('');
  }
  function said(l, key) {                              // what the last code said, in words
    if (!l) return '';
    const o = l.offset_min, z = `UTC${o < 0 ? '−' : '+'}${Math.floor(Math.abs(o) / 60)}${o % 60 ? `:${two(Math.abs(o) % 60)}` : ''}`;
    return [`${WD[l.wday] || ''} ${l.local.slice(0, 16)} ${z}`, l.dut1_ms !== null && l.dut1_ms !== undefined ? `DUT1 ${signed(l.dut1_ms, 0)} ms` : '',
      l.dst_change ? (key === 'wwvb' ? 'the US summer time changes today' : 'the summer time changes within the hour') : '', l.leap ? 'a leap second is coming' : '',
      l.fixed ? 'put right by its error correction' : ''].filter(Boolean).join(' · ');
  }
  // a code of its own or nothing: a station not heard, or one nothing was read of yet, is no row but a name under the table
  const hasCode = (s) => s.rx && s.state !== 'nothing' && !!(s.last || (s.bits || '').trim());
  function codes(d) {
    return sorted(d).filter(hasCode).map((s) =>
      `<tr${tag(d, s) ? ' class="ts-best"' : ''}><td class="l"><b>${esc(s.name)}</b>${tag(d, s)}</td><td class="l says">${esc(said(s.last, s.key)) || '<span class="mut">nothing read yet</span>'}</td>` +
      `<td>${fmt(s.ok)}</td><td>${fmt(s.bad)}</td><td class="l ts-bits">${esc(s.bits || '') || '<span class="mut">–</span>'}</td></tr>`).join('');
  }
  // a band on both antennas: each station as either hears it, and how far apart the two bring its second
  function drawAnts(d) {
    const ab = twoAnts(d);
    $('#time-ants').hidden = !ab;
    if (!ab) return;
    $('#time-ants-sub').textContent = `${antIn(0)} and ${antIn(1)}: each has decoders of its own, nothing is combined. A station is taken from the antenna whose second scatters less over the last 15 minutes, ` +
      'and leaves it only for one clearly better; a minute the chosen one did not measure comes from the other.';
    const half = (s, k) => {
      const a = s.ants[k], [word, cls, tip] = STATE[a.state] || [a.state, '', ''], none = a.state === 'nothing';
      return `<td class="l${none ? ' mut' : ''}"><span class="ts-st ${cls}" title="${esc(tip)}">${esc(word)}</span></td><td>${none ? '–' : fmt(a.snr)}</td>` +
        `<td>${a.se_us === null ? '–' : `±${fmt(a.se_us, a.se_us < 10 ? 1 : 0)}`}</td>`;
    };
    const heads = (k) => `<th class="l"><span class="ts-in${k + 1}">IN${k + 1}</span></th><th title="the carrier over the noise of 2500 Hz, dB">SNR</th>` +
      '<th title="the measurement\'s own scatter over the minute (standard error, µs)">± µs</th>';
    $('#time-ants-t').innerHTML = `<thead><tr><th class="l">station</th><th class="l" title="the antenna its time and its second are taken from">taken from</th>${heads(0)}${heads(1)}` +
      '<th title="how much later its second comes from IN2 than from IN1: the median of the last 15 minutes both measured">IN2 after IN1</th></tr></thead><tbody>' +
      sorted(d).filter((s) => s.rx && s.ants && s.state !== 'nothing').map((s) => `<tr${tag(d, s) ? ' class="ts-best"' : ''}><td class="l"><b>${esc(s.name)}</b>${tag(d, s)}</td>` +
        `<td class="l">${s.state === 'nothing' ? '–' : antTag(s.min ? s.min.ant : s.ant)}</td>${half(s, 0)}${half(s, 1)}<td>${span(s.ab_us, false)}</td></tr>`).join('') + '</tbody>';
  }
  function drawNow() {
    const d = S.d;
    if (!d || !d.on) return;
    const b = d.bands[0] || {}, rx = d.stations.filter((s) => s.rx && s.key !== 'dcf77p');
    const lk = rx.filter((s) => s.state === 'locked').length;
    $('#time-note').textContent = `${b.band || ''}: ${fmtKhz((b.centre_hz - b.rate / 2) / 1000, 0)}–${fmtKhz((b.centre_hz + b.rate / 2) / 1000, 0)} kHz · ` +
      `${lk} of ${rx.length} stations locked` + (d.measured ? ` · measured over the minute around ${hms(d.measured * 1000)}` : ' · the first measurement takes three minutes');
    const gone = d.bands.some((x) => x.b_missing);
    $('#time-gone').hidden = !gone;
    $('#time-gone').textContent = gone ? `${antIn(1)} does not come: ${antIn(0)} alone` : '';
    $('#time-now').innerHTML = `<thead><tr><th class="l">station</th><th class="l">state</th>` +
      `<th title="its second against the reference's, both signals' ways here taken off: + = late">late by</th><th title="the measurement's own scatter over the minute (standard error, µs)">± µs</th>` +
      `<th title="its second against the clock of the station's computer, its way here taken off; the network's and the board's delay stay in">late here</th><th title="the time it sends, UTC">UTC</th>` +
      `<th title="its carrier against the reference's carrier, parts in 10⁹">carrier ppb</th><th title="the carrier over the noise of 2500 Hz, dB">SNR</th>${twoAnts(d) ? '<th class="l" title="the antenna it is taken from: the card The antennas compares them">antenna</th>' : ''}<th class="l">transmitter</th></tr></thead><tbody>${rows(d)}</tbody>`;
    $('#time-codes').innerHTML = `<thead><tr><th class="l">station</th><th class="l">the last whole code said</th>` +
      `<th title="codes read whole, their checks right">read</th><th title="codes whose checks failed">failed</th><th class="l" title="the minute as it is being received (PCSK225 sends short frames instead)">this minute, second by second</th></tr></thead><tbody>${codes(d)}</tbody>`;
    const no = sorted(d).filter((s) => s.rx && !hasCode(s));
    $('#time-codes-no').hidden = !no.length;
    $('#time-codes-no').textContent = no.length ? `Not here: ${no.map((s) => `${s.name} (${s.state === 'nothing' ? 'no carrier' : 'nothing read yet'})`).join(', ')}.` : '';
    drawAnts(d);
    drawAvg(d);
    drawNtp(d);
    S.lanes = lanes(d);
    bigClock();
    drawTape();
    drawSpread();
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
  function clocks() {                               // the clocks go on between two answers, each second as it begins (and its half: the colon)
    clearTimeout(S.timer);
    const ms = utcNow(), sec = ms === null ? -1 : Math.floor(ms / 1000);
    S.timer = setTimeout(clocks, ms === null ? 250 : 503 - (((ms % 500) + 500) % 500));
    bigClock();
    if (ms !== null && sec === S.sec) { askMinute(); return; }
    S.sec = sec;
    drawTape();
    TimeDial.beat($('#time-spread-p'));
    for (const c of document.querySelectorAll('#time-now .ts-clock')) {
      const s = S.d && S.d.stations.find((x) => x.key === c.dataset.ts);
      const t = s && s.utc ? hms(utcOf(s)) : '–';
      if (c.textContent !== t) c.textContent = t;
    }
  }

  // ---- over time: a plot a station, each on its own scale -------------------------
  function pickWhat(w) { for (const o of document.querySelectorAll('#time-what button')) o.classList.toggle('on', o.dataset.w === w); }
  function drawHist() {
    const h = S.hist && S.hist.hist, box = $('#time-hist');
    if (!h || !S.d) return;
    const some = (v) => !!v && v.some((y) => y !== null);
    // one station alone has nothing to be compared with (North America's WWVB): until a plot is picked, against the computer's clock
    const ref = S.hist.ref, alone = !!ref && some((h.pc || {})[ref]) && !Object.keys(h.dev || {}).some((k) => k !== ref && some(h.dev[k]));
    if (!S.picked) pickWhat(alone ? 'pc' : 'dev');
    const what = $('#time-what .on').dataset.w, coarse = S.hist.coarse;
    const t = Array.from({ length: h.n }, (_, i) => h.t0 + i * h.step);
    const site = typeof spots !== 'undefined' && spots && spots.centre ? spots.centre : null;
    const label = (i) => `${new Date(t[i] * 1000).toISOString().slice(5, 16).replace('T', ' ')} UTC`;
    const x = { t, spanH: S.hours, label, step: h.step, site, sun: typeof SkMap !== 'undefined' ? { at: SkMap.subsolar, alt: SkMap.sunAlt } : null };
    // both antennas: the signal as each hears it, and which one the others are taken from
    const two = what === 'cn0' && h.cn0_a, from = what !== 'cn0' && h.ant;
    const set = h[what] || {}, all = sorted(S.d).filter((s) => s.rx && set[s.key] && !(what === 'dev' && S.hist.ref === s.key)).map((s) => s.key);
    // a plot only for a station that has something in this range; the others by name
    const keys = all.filter((k) => some(set[k]) || (two && (some(h.cn0_a[k]) || some(h.cn0_b[k])))), none = all.filter((k) => !keys.includes(k));
    const why = what === 'dev' && alone ? `${name(ref)} is the reference, and nothing else was measured in this range to compare it with. ` : '';
    $('#time-hist-no').hidden = !none.length && !why;
    $('#time-hist-no').textContent = `${why}${none.length ? `Nothing in this range from ${none.map((k) => name(k)).join(', ')}.` : ''}`;
    const top = best(S.d), sig = `${what}|${keys.join()}|${top}`;
    if (box.dataset.sig !== sig) {
      box.dataset.sig = sig;
      box.innerHTML = keys.map((k) => `<div class="ts-line"><div class="ts-name"><b>${esc(name(k))}</b>${k === top ? ' <span class="ts-tag">best</span>' : ''}<span class="mut" data-m="${esc(k)}"></span></div>` +
        `<div class="chart" data-c="${esc(k)}"></div></div>`).join('');
    }
    const us = what === 'dev' || what === 'pc';
    for (const k of keys) {
      const v = set[k], got = v.filter((y) => y !== null).sort((a, b) => a - b);
      const med = got.length ? got[Math.floor(got.length / 2)] : null;
      const say = (y) => (us ? span(y, coarse) : what === 'clock' ? `${signed(y, 3)} ppm` : `${fmt(y, 1)} dB-Hz`);
      const mid = (a) => { const g = (a || []).filter((y) => y !== null).sort((p, q) => p - q); return g.length ? g[Math.floor(g.length / 2)] : null; };
      const used = from && from[k] ? from[k].filter((y) => y !== null) : [], in2 = used.length ? used.reduce((p, y) => p + y, 0) / used.length : null;
      const src = in2 === null ? '' : in2 === 0 ? ' · from IN1' : in2 === 1 ? ' · from IN2' : ` · from IN2 ${fmt(Math.min(99, Math.max(1, 100 * in2)))} %`;
      const lab = box.querySelector(`[data-m="${k}"]`);
      if (two && two[k]) {
        const each = [mid(h.cn0_a[k]), mid(h.cn0_b[k])].map((y, i) => (y === null ? '' : `IN${i + 1} ${fmt(y, 1)}`)).filter(Boolean);
        lab.textContent = each.length ? `median ${each.join(', ')}` : 'nothing in this range';
        Charts.line(box.querySelector(`[data-c="${k}"]`), x, h.cn0_a[k], { name: 'IN1', color: SkTheme.c('--in1'), height: 84, minSpan: 40, fmtV: say, fmtEnd: (y) => fmt(y, 1), fmtTick: (y) => fmt(y), ends: {},
          more: [{ name: 'IN2', color: SkTheme.c('--in2'), values: h.cn0_b[k] }] });
        continue;
      }
      lab.textContent = med === null ? 'nothing in this range' : `median ${say(med)}${src}`;
      // a clock's ppm would sit in one step of ten: its plot counts in ppb
      const val = what === 'clock' ? v.map((y) => (y === null ? null : y * 1000)) : v;
      Charts.line(box.querySelector(`[data-c="${k}"]`), x, val, { name: name(k), color: SkTheme.c('--accent'), height: 84, minSpan: coarse && us ? 4000 : 40,
        fmtV: (y) => say(what === 'clock' ? y / 1000 : y),
        fmtTick: (y) => (what === 'clock' ? fmt(y / 1000, 2) : us && Math.abs(y) >= 10000 ? `${fmt(y / 1000, 0)} ms` : fmt(y)) });
    }
    const unit = { dev: `late against ${S.hist.ref ? name(S.hist.ref) : 'the reference'}, µs — the ways here taken off`, pc: 'late against the clock of the station\'s computer, µs — the ways here taken off',
      clock: 'the board\'s clock as each carrier says it, ppm: where one goes apart from the rest, its transmitter does', cn0: 'the carrier over the noise in 1 Hz, dB' }[what] + (two ? `: ${antIn(0)} and ${antIn(1)}` : '');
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
      const t0 = performance.now(), d = await getJSON(`api/time${q.toString() ? `?${q}` : ''}`), rtt = performance.now() - t0;
      // the station's clock against this browser's, by the quickest of the last ten answers: half its way is the least wrong
      if (d.now) {
        S.asked = [...S.asked, { rtt, off: d.now + rtt / 2 - Date.now() }].slice(-10);
        S.off = S.asked.reduce((p, x) => (x.rtt < p.rtt ? x : p)).off;
      }
      S.d = d;
      S.at = Date.now();
      if (withHist && d.hist) { S.hist = d; S.histAt = Date.now(); }
      drawNow();
      if (withHist && d.hist) drawHist();
    } catch (e) { /* the page's own poll says what is wrong */ }
    S.busy = false;
  }
  tabs.time = {
    enter() { S.asked = []; load(true); clocks(); },
    leave() { clearTimeout(S.timer); S.timer = 0; },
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
    S.picked = true;
    pickWhat(b.dataset.w);
    drawHist();
  });
  // a station's name: the waterfall on it, the palette open (a new tab gets the same by the link)
  on('#time-now', 'click', (e) => {
    const a = e.target.closest('[data-wf]'), s = a && S.d && S.d.stations.find((x) => x.key === a.dataset.wf);
    if (!s || e.ctrlKey || e.metaKey || e.shiftKey || typeof Wf === 'undefined') return;
    const b = S.d.bands.find((x) => Math.abs(s.hz - x.centre_hz) < x.rate / 2);   // not status.json's ksps: 0 until the radio streams
    if (!b) return;
    e.preventDefault();
    show('waterfall');
    Wf.listen(b.band, s.hz, 'TIME', s.key);
  });
  on('#time-ref', 'change', (e) => { S.ref = e.target.value; load(true); });
  let rs = 0;
  addEventListener('resize', () => { clearTimeout(rs); rs = setTimeout(() => { if (tab === 'time') { bigClock(); drawTape(); drawSpread(); drawHist(); } }, 150); });
  addEventListener('sk-fonts', () => { delete $('#time-dial').dataset.sig; if (tab === 'time') { bigClock(); drawTape(); } });
  if (tab === 'time') tabs.time.enter();
  return { state: S, span };
})();
