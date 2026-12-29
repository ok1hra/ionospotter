// dxc.js — the status page's DX cluster: the feed's spots of the last half
// hour as a table, in the manner of IP-rotator's and wifilt's DXC page.
//
// Every column has its filter in its header (▾): the bands, the call (text or
// a regular expression), distance, bearing, dB, speed, mode, country, who
// made the spot. Columns can be switched off. dB is a meter coloured by the
// strength. The rows the filters leave are what the map draws too; a click on
// a row marks the station on the map, a click on the map marks its row.
// The speaker between kHz and DX opens the waterfall there, listening (a
// peer's spot has none: its band is not received here); an RTTY spot opens
// the RTTY palette over it too ([rtty_palette] open_on_spot).
// Filters and columns are kept in the browser. The Mode and age filters are
// the page's own: the band ladder's legend (its eyes) and the map's age
// buttons set the same ones (modeOn/setMode, setAge; 'sk-filter' on a change),
// and so are the continents: the eyes over the heat map (contOn/setCont), in
// the Country column's menu here.
'use strict';

const Dxc = (() => {
  // wifilt's DX cluster's columns in its alignment (UTC, kHz, DX, km with the
  // bearing's arrow, spotter, SNR — wifilt's dB, SNR since 2026-11-27, Dan —, WPM), then band, mode (after the band since
  // 2026-11-27, Dan), country
  const COLS = [
    ['time', 'UTC'], ['khz', 'kHz'], ['play', ''], ['call', 'DX'], ['km', 'km'], ['src', 'From'],
    ['db', 'SNR'], ['phase', 'Φ dB'], ['mix', 'A|B %'], ['ab', 'A↔B'], ['speed', 'WPM'], ['band', 'Band'], ['mode', 'Mode'], ['country', 'Country'],
  ];
  // Φ dB: what phasing gave a phased band's spot (its SNR over the better
  // antenna alone); the column is there only while a spot of a phased band
  // is. All three phasing columns — Φ dB, A|B %, A↔B — are on at a first look
  // (Dan, 2026-12-05: "defaultně zapni všechny fázovací sloupce"); each goes
  // off under "columns", and the Φ dB cell's tip says the other two in words
  // after the call: the VOACAP wheel of its DXCC, while the server has a prediction
  const VOA_ICON = '<svg viewBox="0 0 16 16" width="12" height="12" aria-hidden="true"><circle cx="8" cy="8" r="6.5" fill="none" stroke="currentColor" stroke-width="1.4"/>' +
    '<circle cx="8" cy="8" r="2.6" fill="none" stroke="currentColor" stroke-width="1.2"/><path d="M8 1.5V5.4M8 10.6v3.9M1.5 8h3.9M10.6 8h3.9" stroke="currentColor" stroke-width="1.2"/></svg>';
  const voaIcon = (s) => (typeof Voacap !== 'undefined' && Voacap.on() && s.where && s.where.prefix
    ? `<button type="button" class="dxc-voa" data-p="${esc(s.where.prefix)}" data-call="${esc(s.call)}" data-band="${esc(s.band || '')}" ` +
      `title="VOACAP: the day from ${esc(s.where.name)} to here — 24 UTC hours × the bands, ${esc(s.band || '')} and the hour now marked" aria-label="VOACAP">${VOA_ICON}</button>`
    : '');
  const phaseSeen = () => rows.some((s) => 'phase' in s || 'phase_a' in s);
  // a digital mode's message (FT8, FT4, JS8, JTTY, WSPR — they are not
  // phased): over the phasing columns, empty on its row (Dan, 2026-12-05)
  const msgRow = (s) => !!s.msg && !('phase' in s) && !('phase_a' in s);
  const PCOLS = new Set(['phase', 'mix', 'ab']);
  const pcolsOn = () => phaseSeen() || rows.some(msgRow);
  // What combined the station, an icon in A↔B instead of the phase's arrow
  // (Dan, 2026-12-05) — MRC adds the two antennas, MVDR also puts a null on
  // what interferes, A or B is that antenna alone, F a hand-set weight. The
  // spot's own "how" (v0.11.2: what its channel's weight was when it was
  // spotted — Auto resolved, Dan: "namísto auto skutečně použitá metoda");
  // a spot without it: the phasing the band runs now (status.json
  // bands[].phase.mode), nothing where that is Auto
  const bandPhase = (band) => {
    const st = typeof status !== 'undefined' ? status : null;
    const b = st && (st.bands || []).find((x) => x.band === band);
    return (b && b.phase && b.phase.mode) || '';
  };
  const PH_ICON = {
    mrc: '<g class="ph-mrc"><path d="M62 2.5 L69 7 L62 11.5 M69 7 H76 M73.5 4.5 L76 7 L73.5 9.5"/></g>',
    mvdr: '<g class="ph-mvdr"><path d="M66 7 C69 1.5 77 1.5 77 7 C77 12.5 69 12.5 66 7 Z"/><path d="M60 4.5 L64 9.5 M64 4.5 L60 9.5"/></g>',
  };
  const PH_NAME = { mrc: 'MRC — the two antennas added, each by how well it hears the station',
                    mvdr: 'MVDR — the antennas added for the station, with a null on what interferes',
                    fixed: 'Fixed — a hand-set gain and phase on B', a: 'A alone', b: 'B alone' };
  const HOW_SHORT = { mrc: 'MRC', mvdr: 'MVDR (a null)', fixed: 'a hand-set weight', a: 'antenna A alone', b: 'antenna B alone' };
  const sgn = (v) => `${v > 0 ? '+' : v < 0 ? '−' : '±'}${Math.abs(v).toFixed(1)}`;
  // Merged decoding (Dan, 2026-12-11): a digital spot the band's combination
  // did not decode — an antenna alone did (/api/spots "alone": a, b or ab).
  // A mast and the antenna's letter in its input's colour, at the right end
  // of the message — where A↔B's icon stands on a CW row
  // on the server (SRV) the row's station's antennas: their names are not known here
  const aloneText = (s) => (SRV
    ? `merged decoding at ${s.src}: only its ${s.alone === 'ab' ? 'two antennas each alone' : `antenna ${s.alone === 'b' ? 'B' : 'A'}`} decoded it, its combination did not${s.n > 1 ? ' (the other stations\' own in the +N list)' : ''}`
    : `merged decoding: only ${s.alone === 'ab' ? `the two antennas each alone (${antA()} and ${antB()})`
      : s.alone === 'b' ? `antenna B (${antB()})` : `antenna A (${antA()})`} decoded it — the combination did not; without merging this spot would not be here`);
  const aloneIcon = (s) => {
    if (!s.alone) return '';
    const L = (k, x) => `<text x="${x}" y="11.5" class="al-${k}">${k.toUpperCase()}</text>`;
    const w = s.alone === 'ab' ? 30 : 21;
    return `<svg class="dx-alone" viewBox="0 0 ${w} 14" width="${w}" height="14" role="img" aria-label="${esc(aloneText(s))}">` +
      '<path d="M4.5 13.5 V4.5 M1 1 L4.5 4.5 L8 1"/>' +
      (s.alone === 'ab' ? L('a', 11) + L('b', 20.5) : L(s.alone === 'b' ? 'b' : 'a', 11)) + '</svg>';
  };
  const antA = () => (typeof antIn === 'function' ? antIn(0) : 'IN1');
  const antB = () => (typeof antIn === 'function' ? antIn(1) : 'IN2');
  // an antenna in a sentence: its name where it has one ("RX Loop"), else its input
  const antShort = (k) => (typeof antName === 'function' && antName(k)) || `IN${k + 1}`;
  const DEF = { bands: {}, call: '', regex: false, kmMin: 0, kmMax: 20000, azMin: 0, azMax: 360,
                dbMin: -30, dbMax: 60, spMin: 0, spMax: 99,
                // on a page's first look the keyboard modes (Dan, 2026-12-05): CW, RTTY, JTTY, JS8 —
                // WSPR, FT8 and FT4 a click away (they would bury the rest); OHF on too (Dan, 2026-12-11)
                modes: { CW: true, RTTY: true, JTTY: true, JS8: true, OHF: true, WSPR: false, FT8: false, FT4: false }, country: '',
                src: { here: true, worker: true, peer: true }, srcOnly: '', conts: {}, age: 30,
                hidden: { src: true, speed: true, band: true }, nocq: false };
  // every mode on: what "clear", ALL and a column's reset mean — DEF.modes is
  // only a page's first look
  const ALL_MODES = Object.fromEntries(Object.keys(DEF.modes).map((m) => [m, true]));
  // window.SkView: the map in another application's frame (linkmap.js) — read from there, never written
  const kept = (k) => (window.SkView ? SkView[k] : localStorage.getItem(k)) || '{}';
  // the server's page keeps its filter under its own name (<html data-dxc>): the stations' own pages stand in its
  // frame, on the same address, with theirs
  const KEY = document.documentElement?.dataset?.dxc || 'skdxc';
  const load = () => { try { return JSON.parse(kept(KEY)); } catch (e) { return {}; } };
  const F = { ...JSON.parse(JSON.stringify(DEF)), ...load() };
  if (!(F.age > 0 && F.age <= 30)) F.age = 30;            // the status page keeps half an hour
  // v2: FT8/FT4 (WSJT-X's SNR goes down to −24 dB) — the old floor of −10 dB
  // was the default, not a choice: it moves down with it
  if (!(F.v >= 2)) {
    if (F.dbMin === -10) F.dbMin = -30;
    F.modes = { ...DEF.modes, ...(F.modes || {}) };
  }
  F.conts = F.conts || {};
  // v4: the stations heard not calling CQ are hidden by default (Dan,
  // 2026-12-04) — the old "shown" was the default, not a choice
  if (!(F.v >= 4)) F.nocq = false;
  // v5 (Dan, 2026-12-05): the new first look once — CW, RTTY, JTTY, JS8 on,
  // the columns From, WPM and Band off; a browser's choices after it stay
  if (!(F.v >= 5)) {
    F.modes = { ...DEF.modes };
    F.hidden = { ...(F.hidden || {}), ...DEF.hidden };
  }
  // v6 (Dan, 2026-12-05): one phasing column — Φ dB stays (shown again where
  // it was off), A|B % and A↔B go off once; every other choice stays
  if (!(F.v >= 6)) F.hidden = { ...(F.hidden || {}), phase: false, mix: true, ab: true };
  // v7 (Dan, 2026-12-05): every phasing column on — Φ dB, A|B % and A↔B shown
  // once (v6 had put the last two off); switched off after it, they stay off
  if (!(F.v >= 7)) F.hidden = { ...(F.hidden || {}), phase: false, mix: false, ab: false };
  // v8 (Dan, 2026-12-11): OHF, a new mode, shown once — off after it, it stays off
  if (!(F.v >= 8)) F.modes = { ...(F.modes || {}), OHF: true };
  delete F.de;                                             // its own switch until 2026-12-10
  F.v = 8;
  // every change is the user's: the ladder and the map's age buttons follow
  const save = () => {
    try { if (!window.SkView) localStorage.setItem(KEY, JSON.stringify(F)); } catch (e) { /* private window */ }
    window.dispatchEvent(new Event('sk-filter'));
  };
  // Watch calls (Dan, 2026-12-02): calls typed on Status; a spot of one is
  // marked in the cluster and on the map, a new one sounds, and "only these"
  // is one more filter. Kept in this browser.
  const W = (() => {
    try { const w = JSON.parse(kept('skwatch')); return { calls: w.calls || [], only: !!w.only, sound: w.sound !== false }; }
    catch (e) { return { calls: [], only: false, sound: true }; }
  })();
  const wsave = () => {
    try { if (!window.SkView) localStorage.setItem('skwatch', JSON.stringify(W)); } catch (e) { /* private window */ }
    window.dispatchEvent(new Event('sk-filter'));
  };
  // a watched call, also with a portable part (OK1ABC watches OK1ABC/P, DL/OK1ABC)
  const watched = (call) => !!call && W.calls.length > 0 &&
    (W.calls.includes(call) || String(call).split('/').some((p) => W.calls.includes(p)));
  const seen = new Set();
  let primed = false, actx = null;
  function beep() {
    if (!W.sound) return;
    try {
      actx = actx || new (window.AudioContext || window.webkitAudioContext)();
      if (actx.state === 'suspended') actx.resume();
      const t = actx.currentTime;
      [[880, 0], [1320, 0.16]].forEach(([f, d]) => {
        const o = actx.createOscillator(), g = actx.createGain();
        o.frequency.value = f;
        g.gain.setValueAtTime(0.0001, t + d);
        g.gain.exponentialRampToValueAtTime(0.25, t + d + 0.02);
        g.gain.exponentialRampToValueAtTime(0.0001, t + d + 0.14);
        o.connect(g).connect(actx.destination);
        o.start(t + d); o.stop(t + d + 0.15);
      });
    } catch (e) { /* no audio here */ }
  }
  // the spots of watched calls not met before: a sound (not for those already
  // there when the page opened or the call was typed)
  function watchNew(list) {
    let fresh = 0;
    for (const s of list) {
      if (!watched(s.call)) continue;
      const k = `${s.call}|${s.band}|${s.mode}|${s.t}`;
      if (!seen.has(k)) { seen.add(k); if (primed) fresh++; }
    }
    primed = true;
    if (fresh) {
      beep();
      window.dispatchEvent(new CustomEvent('sk-watch', { detail: fresh }));
    }
  }
  const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  let el = null, rows = [], bandsKnown = [], workers = new Set(), onChange = () => {}, marked = '', menu = null;

  // As wifilt's DX cluster (ok1hra/wifilt data/dxc.html, valueTone and
  // meterBars): distance and dB as a green from dark to bright, scaled from
  // the lowest to the highest value among the rows shown (so the farthest
  // and the loudest on screen are the brightest), and dB's meter of 6 bars
  // on the same scale; one value, or none apart, keeps the plain colour.
  const ratio = (v, r) => (r && r.hi > r.lo ? Math.max(0, Math.min(1, (v - r.lo) / (r.hi - r.lo))) : null);
  const tone = (v, r) => { const x = ratio(v, r); return x == null ? '' : ` style="color:color-mix(in srgb, var(--text) ${(x * 100).toFixed(0)}%, var(--text-3))"`; };
  const meter = (v, r) => { const x = ratio(v, r); return '|'.repeat(x == null ? 6 : Math.max(1, Math.round(x * 6))); };
  const spanOf = (vals) => (vals.length ? { lo: Math.min(...vals), hi: Math.max(...vals) } : null);
  let kmR = null, dbR = null;                        // the rows shown, set by draw()
  const thousands = (v) => String(v).replace(/\B(?=(\d{3})+(?!\d))/g, ' ');
  const utc = (t) => { const d = new Date(t * 1000); return `${String(d.getUTCHours()).padStart(2, '0')}:${String(d.getUTCMinutes()).padStart(2, '0')}`; };
  const SPK = SkTheme.mark('sound');
  // the IonoSpotter Server's page (docs/SERVER.md; setServer): in place of
  // From how many stations heard the spot (Dan, 2026-12-27), its filter the
  // stations; a click lists them in a palette the page draws
  // ('sk-reporters'); no speaker or Fast RX (the server has no
  // receiver of its own)
  const colName = (c, n) => (SRV && c === 'src' ? 'Heard by' : n);
  let SRV = null, SRV_WF = new Set(), SRV_LL = new Map(), SRV_ON = new Map(), raw = [];
  // the server's stations: those online, and those the spots name (one that has just left)
  const srvKeys = () => [...new Set([...SRV, ...raw.flatMap((s) => (s.reporters || []).map((r) => r.src))])];
  // "only this station" holds while others come and go: a station new since the click is left out too
  function holdOnly() {
    if (F.srcOnly) F.src = Object.fromEntries([...new Set([...srvKeys(), F.srcOnly])].map((k) => [k, k === F.srcOnly]));
  }
  // one station's own spot of an entry: its time, frequency, SNR …, the distance and bearing from its QTH
  function ofStation(s, r) {
    const v = { ...s, src: r.src, t: r.t, khz: r.khz, snr: r.snr, speed: r.speed, phase: r.phase, how: r.how, alone: r.alone, nocq: r.nocq,
                age: s.age + (s.t - r.t) };
    for (const k of ['speed', 'phase', 'how', 'alone', 'nocq']) if (v[k] === undefined) delete v[k];
    return fromQth(v);
  }
  function fromQth(s) {
    const o = SRV_LL.get(s.src), g = o && s.where ? SkMap.geo(o, s.where.lat, s.where.lon) : null;
    return { ...s, km: g ? g.km : null, az: g ? g.az : null };
  }
  // the server's rows: an entry as its first station gave it — with stations filtered out, as the first of
  // those left (until 2026-12-27 an entry another station had heard first was gone with that one)
  function srvRows() {
    holdOnly();
    const some = srvKeys().some((k) => F.src[k] === false);
    rows = raw.map((s) => {
      const on = some ? (s.reporters || []).filter((x) => F.src[x.src] !== false) : [];
      if (!on.length) return fromQth(s);
      const v = ofStation(s, on[0]), t = Math.max(...on.map((r) => r.t));   // its time: the newest of those left, as the server's
      return { ...v, t, age: v.age - (t - v.t) };
    });
  }
  // the one station the page is filtered to, or ''
  function srcOnly() {
    if (!SRV) return '';
    if (F.srcOnly) return F.srcOnly;
    const all = srvKeys(), on = all.filter((k) => F.src[k] !== false);
    return on.length === 1 && all.length > 1 ? on[0] : '';
  }
  // what the stations counted supply (Dan, 2026-12-27: "přizpůsobit tomu, co dodává tato značka"): the bands ('band')
  // or modes ('mode') they decode now or have spots of here — the page offers no filter for anything else
  function supplied(kind) {
    const out = new Set(), i = kind === 'band' ? 0 : 1, on = (k) => F.src[k] !== false;
    for (const k of srvKeys()) if (on(k)) for (const x of SRV_ON.get(k) || []) out.add(x.split(':')[i]);
    for (const s of raw) if ((s.reporters || []).some((r) => on(r.src))) out.add(s[kind]);
    return out;
  }
  const srcKind = (s) => (SRV ? s.src || '' : !s.src ? 'here' : workers.has(s.src) ? 'worker' : 'peer');

  function callRe() {
    if (!F.call) return null;
    if (!F.regex) return F.call.toUpperCase();
    try { return new RegExp(F.call, 'i'); } catch (e) { return false; }
  }
  // the filters a spot passes; skip names the ones left to the caller (the
  // ladder shows a band or a mode left out its own way)
  function pass(s, skip) {
    const no = (k) => !(skip && skip.has(k));
    const re = no('call') && callRe();
    if (re && re !== false && (typeof re === 'string' ? !s.call.includes(re) : !re.test(s.call))) return false;
    if (no('band') && s.band && F.bands[s.band] === false) return false;
    if (no('mode') && F.modes[s.mode] === false) return false;
    if (no('age') && s.age > F.age * 60) return false;
    if (no('db') && (s.snr < F.dbMin || s.snr > F.dbMax)) return false;
    if (no('speed') && s.speed && (s.speed < F.spMin || s.speed > F.spMax)) return false;
    if (s.km != null && (s.km < F.kmMin || s.km > F.kmMax)) return false;
    if (s.az != null && (F.azMin <= F.azMax ? (s.az < F.azMin || s.az > F.azMax) : (s.az < F.azMin && s.az > F.azMax))) return false;
    if (F.country && !(s.where && s.where.name.toUpperCase().includes(F.country.toUpperCase()))) return false;
    if (no('cont') && contOff()) {                 // a call of no known continent stays
      const c = typeof Cont !== 'undefined' ? Cont.of(s.call) : '';
      if (c && F.conts[c] === false) return false;
    }
    if (no('src') && F.src[srcKind(s)] === false) return false;
    if (no('watch') && W.only && W.calls.length && !watched(s.call)) return false;
    // heard, not calling (2026-12-02) — a digital DE spot with them, one
    // switch as for CW (Dan, 2026-12-10; its own "digital DE" until then)
    if (no('nocq') && (s.nocq || s.de) && !F.nocq) return false;
    return true;
  }
  const CONTS = [['EU', 'Europe'], ['NA', 'North America'], ['SA', 'South America'], ['AS', 'Asia'], ['AF', 'Africa'], ['OC', 'Oceania']];
  const contOff = () => Object.values(F.conts).some((v) => v === false);
  // a spot (or a WSPR station) from elsewhere on the page, with its place
  const placeCache = new Map();
  function placed(s) {
    if (s.where !== undefined) return s;
    const key = `${s.call}|${SkMap.gridOf(s) || ''}`;     // a JS8 / FT8 / FT4 / WSPR station's own locator places it
    let p = placeCache.get(key);
    if (!p) {
      const where = SkMap.place(s), g = where ? SkMap.geo(SkMap.center(), where.lat, where.lon) : null;
      p = { where, km: g ? g.km : null, az: g ? g.az : null };
      if (placeCache.size > 5000) placeCache.clear();
      placeCache.set(key, p);
    }
    return { ...s, ...p };
  }
  const active = {
    khz: () => Object.values(F.bands).some((v) => v === false),
    call: () => !!F.call, km: () => F.kmMin > 0 || F.kmMax < 20000 || F.azMin > 0 || F.azMax < 360,
    db: () => F.dbMin > DEF.dbMin || F.dbMax < DEF.dbMax, speed: () => F.spMin > 0 || F.spMax < 99,
    mode: () => Object.values(F.modes).some((v) => v === false), country: () => !!F.country || contOff(), src: () => (SRV ? srvKeys().some((k) => F.src[k] === false) : Object.values(F.src).some((v) => !v)),
    band: () => Object.values(F.bands).some((v) => v === false), time: () => F.age !== 30,
  };

  // ---- the filter menus ---------------------------------------------------------------
  function menuHtml(c) {
    const range = (a, b, lo, hi, step, unit) => `<div class="fm-range"><input type="number" data-f="${a}" value="${esc(F[a])}" min="${lo}" max="${hi}" step="${step}">` +
      `<span>to</span><input type="number" data-f="${b}" value="${esc(F[b])}" min="${lo}" max="${hi}" step="${step}"><span>${unit}</span></div>`;
    const checks = (obj, keys, label = (k) => k) => keys.map((k) =>
      `<label><input type="checkbox" data-obj="${obj}" data-key="${esc(k)}"${F[obj][k] !== false ? ' checked' : ''}> ${esc(label(k))}</label>`).join('');
    switch (c) {
      case 'khz': case 'band':
        return `<div class="fm-t">Bands</div><div class="fm-grid">${checks('bands', SRV ? [...supplied('band')].sort((a, b) => parseInt(b, 10) - parseInt(a, 10)) : bandsKnown)}</div>` +
          '<div class="fm-act"><button type="button" data-all="bands">all</button><button type="button" data-none="bands">none</button></div>';
      case 'call': {
        const bad = callRe() === false;
        return `<div class="fm-t">DX filter</div><input data-f="call" value="${esc(F.call)}" placeholder="Callsign, text, or regex" spellcheck="false" autocomplete="off" class="${bad ? 'bad' : ''}">` +
          `<label><input type="checkbox" data-flag="regex"${F.regex ? ' checked' : ''}> Regex</label>` +
          (bad ? '<div class="bad">not a valid expression — ignored</div>' : '') +
          '<div class="fm-note">Without Regex, this matches plain text. With Regex enabled, it uses a JavaScript ' +
          'regular expression and ignores letter case.</div>';
      }
      case 'km': return `<div class="fm-t">Distance</div>${range('kmMin', 'kmMax', 0, 20000, 100, 'km')}` +
        `<div class="fm-t">Bearing (a sector; 300 to 60 crosses north)</div>${range('azMin', 'azMax', 0, 360, 5, '°')}`;
      case 'db': return `<div class="fm-t">Signal (FT8/FT4, JS8: the SNR in 2500 Hz)</div>${range('dbMin', 'dbMax', -30, 60, 1, 'dB')}`;
      case 'speed': return `<div class="fm-t">Speed (WPM; RTTY: baud)</div>${range('spMin', 'spMax', 0, 99, 1, '')}`;
      case 'mode': return `<div class="fm-t">Mode</div>${checks('modes', ['CW', 'RTTY', 'JTTY', 'JS8', 'OHF', 'WSPR', 'FT8', 'FT4'].filter((m) => !SRV || supplied('mode').has(m)))}` +
        '<div class="fm-note">The same switches as the eyes in the Bands legend: a mode left out is out of the ' +
        'bands\' counts, the heat map, the map and this table. WSPR: a row a station and band in 10 min, as FT8.</div>';
      case 'country': return `<div class="fm-t">Country contains</div><input data-f="country" value="${esc(F.country)}" placeholder="Japan, Russia…">` +
        `<div class="fm-t">Continents</div><div class="fm-grid">${checks('conts', CONTS.map(([c]) => c), (c) => CONTS.find(([k]) => k === c)[1])}</div>` +
        '<div class="fm-note">The same switches as the eyes over the Bands\' heat map: a continent left out is out of the ' +
        'bands\' counts, the heat map, the map and this table.</div>';
      case 'src': return SRV
        ? `<div class="fm-t">Station</div><div class="fm-grid">${checks('src', SRV)}</div>` +
          '<div class="fm-act"><button type="button" data-all="src">all</button><button type="button" data-none="src">none</button></div>'
        : `<div class="fm-t">Made by</div>${checks('src', ['here', 'worker', 'peer'], (k) => ({ here: 'this spotter', worker: 'a worker', peer: 'a peer' }[k]))}`;
      case 'time': return `<div class="fm-t">Age</div><div class="fm-act">${[5, 10, 15, 30].map((a) => `<button type="button" data-age="${a}" class="${F.age === a ? 'on' : ''}">${a} min</button>`).join('')}</div>`;
      default: return '';
    }
  }
  function openMenu(c, btn) {
    closeMenu();
    menu = document.createElement('div');
    menu.className = 'fmenu';
    menu.dataset.c = c;
    menu.innerHTML = `${menuHtml(c)}<div class="fm-act"><button type="button" data-reset="${c}">reset</button><button type="button" data-close>close</button></div>`;
    document.body.appendChild(menu);
    const r = btn.getBoundingClientRect();
    menu.style.left = `${Math.max(8, Math.min(innerWidth - menu.offsetWidth - 8, r.left + scrollX))}px`;
    menu.style.top = `${r.bottom + scrollY + 4}px`;
    const first = menu.querySelector('input:not([type=checkbox])');
    if (first) first.focus();
  }
  function closeMenu() { if (menu) { menu.remove(); menu = null; } }
  function resetCol(c) {
    const keys = { khz: ['bands'], band: ['bands'], call: ['call', 'regex'], km: ['kmMin', 'kmMax', 'azMin', 'azMax'],
                   db: ['dbMin', 'dbMax'], speed: ['spMin', 'spMax'], mode: ['modes'], country: ['country', 'conts'], src: ['src', 'srcOnly'], time: ['age'] }[c] || [];
    for (const k of keys) F[k] = k === 'modes' ? { ...ALL_MODES } : JSON.parse(JSON.stringify(DEF[k]));
  }
  function menuEvent(e) {
    if (!menu || !menu.contains(e.target)) return;
    const t = e.target, c = menu.dataset.c;
    if (t.dataset.close !== undefined) { closeMenu(); return; }
    if (t.dataset.reset) resetCol(t.dataset.reset);
    if ([t.dataset.all, t.dataset.none, t.dataset.obj].includes('src')) F.srcOnly = '';
    if (t.dataset.all === 'src' && SRV) SRV.forEach((k) => { F.src[k] = true; });
    else if (t.dataset.all) bandsKnown.forEach((b) => { F.bands[b] = true; });
    if (t.dataset.none === 'src' && SRV) SRV.forEach((k) => { F.src[k] = false; });
    else if (t.dataset.none) bandsKnown.forEach((b) => { F.bands[b] = false; });
    if (t.dataset.age) F.age = Number(t.dataset.age);
    if (t.dataset.obj) F[t.dataset.obj][t.dataset.key] = t.checked;
    if (t.dataset.flag) F[t.dataset.flag] = t.checked;
    if (t.dataset.f) F[t.dataset.f] = t.type === 'number' ? Number(t.value) : t.value.trim();
    save();
    if (e.type === 'click' && (t.dataset.reset || t.dataset.all || t.dataset.none || t.dataset.age)) {
      const btn = el.querySelector(`th[data-c="${c}"] .fbtn`);
      openMenu(c, btn);
    }
    draw();
    if (t.dataset.flag || (t.dataset.f === 'call')) {     // the regex state shows at once
      const inp = menu.querySelector('[data-f=call]');
      if (inp) inp.classList.toggle('bad', callRe() === false);
    }
  }

  // ---- the table ------------------------------------------------------------------------
  // a measured gain taken apart (combiner.h SkimCombinerSplit, from the
  // spot's own numbers): combining gives at most (SNR_A + SNR_B) / the
  // better's — +3 dB where both hear it alike, +0.8 dB where one is 7 dB
  // worse; anything over that is noise both antennas hear alike, cancelled.
  // Rounded so the two parts add up to the gain shown. null: nothing to take
  // apart (an estimate, or within the bound)
  function phaseCanc(s) {
    if (!s.meas || s.phase == null || s.ab_db == null) return null;
    const bound = 10 * Math.log10(1 + Math.pow(10, -Math.abs(s.ab_db) / 10));
    if (s.phase - bound < 0.5) return null;
    const b = Math.round(bound * 10) / 10;
    return { bound: b, canc: Math.round(s.phase * 10) / 10 - b };
  }
  // The Φ dB cell's tip: a short line a fact, for a page that has the other
  // two phasing columns (A↔B, A|B %) off
  function phaseTip(s) {
    const A = antShort(0), B = antShort(1), g = s.phase, r = s.ab_db, a = s.share_a;
    const t = [g != null ? `Φ ${sgn(g)} dB over the better antenna${s.meas ? '' : ' (estimate, not measured)'}` : 'Φ: no reading'];
    const c = phaseCanc(s);
    if (c) t.push(`${sgn(c.bound)} dB combining (the most two antennas can give)`,
      `${sgn(c.canc)} dB cancelled noise (a local noise both antennas hear)`);
    if (r != null) t.push(Math.abs(r) < 0.5 ? `${A} and ${B} hear it alike` : `${r > 0 ? B : A} hears it ${Math.abs(r).toFixed(1)} dB better`);
    if (a != null && s.held === false) {
      t.push(`not held by the combiner${a >= 0.995 ? ` — ${A} alone went out` : ''}`);
    } else if (a != null) {
      const pa = Math.round(100 * a), pb = 100 - pa;
      t.push(Math.min(pa, pb) === 0 ? `out: ${pb > pa ? B : A} alone` : `out: ${A} ${pa} % · ${B} ${pb} %`);
    }
    if (s.how) t.push(`method: ${HOW_SHORT[s.how] || s.how}`);
    if (s.phase_a != null) t.push(`over ${A} alone (unphased) ${sgn(s.phase_a)} dB`);
    return t.join('\n');
  }
  // Fast RX (rx.html, docs/FASTRX.md): a CW or RTTY spot gets a ⚡ beside its
  // speaker while this viewer may tune one of the board's fast receivers
  let FAST = false;
  const BOLT = SkTheme.mark('fast');
  function setFast(on) {
    if (FAST === !!on) return;
    FAST = !!on;
    draw();
  }
  const fastBtn = (s) => (!SRV && FAST && (s.mode === 'CW' || s.mode === 'RTTY') && srcKind(s) !== 'peer'
    ? `<button type="button" class="dxc-fast" data-khz="${s.khz}" data-mode="${esc(s.mode)}" data-call="${esc(s.call)}" title="Fast RX: ${esc(s.call)} on ${fmtKhz(s.khz)} kHz in a window of its own — both antennas phased on the board, heard with little delay" aria-label="Fast RX">${BOLT}</button>` : '');
  function cell(c, s) {
    switch (c) {
      case 'time': return `<td class="c-time">${utc(s.t)}</td>`;
      case 'khz': return `<td class="c-khz">${fmtKhz(s.khz)}</td>`;
      case 'play': if (SRV) {
        const by = (s.reporters || []).filter((r) => SRV_WF.has(r.src));
        return `<td class="c-play">${by.length ? `<button type="button" class="dxc-play-srv" data-call="${esc(s.call)}" data-band="${esc(s.band || '')}" data-mode="${esc(s.mode)}" data-khz="${s.khz}" ` +
          `title="${esc(`listen through the Panorama: ${by.map((r) => r.src).join(', ')} heard ${s.call} and share${by.length === 1 ? 's' : ''} the waterfall — pick one`)}" aria-label="listen">${SPK}</button>` : ''}</td>`;
      }
      return `<td class="c-play">${s.band && srcKind(s) !== 'peer'
        ? `<button type="button" class="dxc-play" data-band="${esc(s.band)}" data-khz="${s.khz}" data-mode="${esc(s.mode)}" title="${s.mode === 'FT8' || s.mode === 'FT4' ? `the FT8 palette: ${esc(s.mode)} at ${fmtKhz(s.khz)} kHz, its dial on the waterfall` : s.mode === 'JS8' ? `the JS8 palette: JS8 at ${fmtKhz(s.khz)} kHz, what its frames say, its dial on the waterfall` : s.mode === 'JTTY' ? `the JTTY palette: JTTY at ${fmtKhz(s.khz)} kHz, its messages, its dial on the waterfall` : s.mode === 'OHF' ? `the OHF palette: open-hf-2800 at ${fmtKhz(s.khz)} kHz, its bursts and frames, its dial on the waterfall` : `listen on the waterfall: ${fmtKhz(s.khz)} kHz${s.mode === 'RTTY' ? ' — the RTTY palette decodes it' : ''}`}" aria-label="listen">${SPK}</button>` : ''}${fastBtn(s)}</td>`;
      case 'call': return `<td class="c-call">${esc(s.call)}${voaIcon(s)}</td>`;
      // as wifilt: the distance in thousands, the bearing as an arrow turned to it
      case 'km': return s.km != null ? `<td class="c-km"${tone(s.km, kmR)} title="${Math.round(s.az)}°${SRV ? ` from ${esc(s.src)}` : ''}"><span class="km">${thousands(Math.round(s.km))}</span>` +
        `<span class="arr" style="transform:rotate(${Math.round(s.az)}deg)">↑</span></td>` : '<td class="c-km"></td>';
      case 'db': return `<td class="c-db"${tone(s.snr, dbR)}><span class="m">${meter(s.snr, dbR)}</span><span class="v">${s.snr}</span></td>`;
      case 'phase': {
        if (!('phase' in s) && !('phase_a' in s)) return '<td class="c-phase"></td>';
        const g = s.phase, ga = s.phase_a;
        const v = g != null ? g : ga;
        const cls = v == null || Math.abs(v) < 0.5 ? 'z' : v > 0 ? 'up' : 'dn';
        // measured over the station's own keying, or only the combiner's
        // estimate (2026-12-09): an estimate is drawn fainter, slanted
        // over what combining can give: the two parts, "+2.9 ⊘+1.9"
        const c = phaseCanc(s);
        const txt = c ? `${sgn(c.bound)} <span class="cx">${SkTheme.mark('cancel')}${sgn(c.canc)}</span>` : v == null ? '–' : sgn(Math.round(v * 10) / 10);
        return `<td class="c-phase ${cls}${v != null && !s.meas ? ' est' : ''}" title="${esc(phaseTip(s))}">${txt}</td>`;
      }
      // A|B % (Dan, 2026-12-04): each antenna's part of the station in what
      // phasing sends on — "20|80" = a fifth from A, four fifths from B
      case 'mix': {
        const a = s.share_a;
        if (a == null) return `<td class="c-mix">${'share_a' in s ? '–' : ''}</td>`;
        // the combiner did not hold the station (Dan, 2026-12-05): its weight
        // there is the noise's — MRC sends A alone — so no share of the station
        if (s.held === false) {
          const aOnly = a >= 0.995, bOnly = a <= 0.005;
          return `<td class="c-mix" title="${esc(`the combiner did not hold this station when it was spotted: the channel's weight was the noise's${aOnly ? ` — A (${antA()}) alone` : bOnly ? ` — B (${antB()}) alone` : ''}, not set for the station`)}">${aOnly ? '<span class="mx-a">A</span>' : bOnly ? '<span class="mx-b">B</span>' : '–'}</td>`;
        }
        const pa = Math.round(100 * a), pb = 100 - pa;
        return `<td class="c-mix${s.meas ? '' : ' est'}" title="${esc(`the station's signal in the combination: ${pa} % of it from A (${antA()}), ${pb} % from B (${antB()}) — the two add in voltage; ${s.meas ? 'measured over its own keying, with the weights that were in use then' : 'the combiner\'s estimate (not measured on its keying)'}`)}">` +
          `<span class="mx-a">${pa}</span>|<span class="mx-b">${pb}</span></td>`;
      }
      // A↔B (Dan, 2026-11-27): how the two antennas hear the station — a bar
      // from the middle, left = A stronger, right = B stronger (±12 dB full,
      // in the inputs' colours as the board's diagram), and its phase on B
      // against A as a triangle (up = in phase, down = opposite)
      case 'ab': {
        if (!('ab_db' in s) && !('ab_deg' in s)) return '<td class="c-ab"></td>';
        const r = s.ab_db, d = s.ab_deg;
        const tip = [r != null ? (Math.abs(r) < 0.5 ? 'both antennas hear it alike' : `${r > 0 ? `B (${antB()})` : `A (${antA()})`} hears it ${Math.abs(r).toFixed(1)} dB stronger`) : 'no level on both antennas yet',
                     d != null ? `its phase on B ${d >= 0 ? `${Math.round(d)}° ahead of` : `${Math.round(-d)}° behind`} A` : 'no phase yet (the station not locked)',
                     s.meas ? 'measured on the station\'s own keying: its marks against the spaces between them, each antenna in the same moments'
                     : s.held === true ? `the combiner's estimate, the one A|B % follows${s.ab_meter != null ? ` (the meters' longer view: ${Math.abs(s.ab_meter) < 0.5 ? 'alike' : `${s.ab_meter > 0 ? 'B' : 'A'} +${Math.abs(s.ab_meter).toFixed(1)} dB`})` : ''}`
                       : s.held === false ? 'the meters\' estimate (the combiner did not hold the station)' : null].filter(Boolean).join(' · ');
        const w = r == null ? 0 : Math.max(-1, Math.min(1, r / 12)) * 28;
        const bar = r == null ? '' : `<rect x="${w < 0 ? 30 + w : 30}" y="3" width="${Math.max(1.5, Math.abs(w))}" height="8" fill="${w < 0 ? SkTheme.c('--in1') : SkTheme.c('--in2')}"/>`;
        const pm = bandPhase(s.band), how = s.how || '';
        const key = how || (pm !== 'auto' ? pm : '');
        const icon = PH_ICON[key] || (key ? `<text x="69" y="11" text-anchor="middle" class="ph-l ph-${esc(key)}">${key === 'fixed' ? 'F' : esc(key.toUpperCase())}</text>` : '');
        // one antenna alone under a combining mode: why
        const alone = (k) => `${antShort(k)} (${'AB'[k]}) alone${pm === 'a' || pm === 'b' || pm === 'fixed' ? ''
          : ' — the combination measured or estimated under it, or nobody held the station yet'}`;
        const by = { mrc: PH_NAME.mrc, mvdr: PH_NAME.mvdr, fixed: 'a hand-set gain and phase on B', a: alone(0), b: alone(1) };
        const tip2 = how ? `${tip} · combined by ${by[how] || how}${pm === 'auto' ? ' (Auto\'s choice for this station)' : ''}`
          : pm ? `${tip} · the band's phasing now: ${pm === 'auto' ? 'Auto — what it chose for this spot was not recorded' : PH_NAME[pm] || pm}` : tip;
        return `<td class="c-ab" title="${esc(tip2)}"><svg viewBox="0 0 78 14" width="78" height="14" aria-hidden="true">` +
          `<line x1="30" y1="1" x2="30" y2="13" class="mid"/>${bar}${icon}</svg></td>`;
      }
      case 'speed': return `<td class="c-speed">${s.speed || ''}</td>`;
      case 'mode': return `<td class="c-mode${s.mode && s.mode !== 'CW' ? ` mc mc-${esc(s.mode.toLowerCase())}` : ''}">${esc(s.mode)}${s.nocq ? '<small class="nocq" title="heard, not calling CQ (a caller, or a station in a QSO) — shown here and kept in the archive, never sent to the telnet feed, the RBN or PSK Reporter">·DE</small>' : s.de ? '<small class="nocq" title="the sender is not calling CQ (it answers, or sends in a QSO) — on the telnet feed as a DE spot">·DE</small>' : ''}</td>`;
      case 'band': return `<td class="c-band">${esc(s.band)}</td>`;
      case 'country': return `<td class="c-country">${s.where ? esc(s.where.name) : ''}${s.where && s.where.grid
        ? ` <span class="mut" title="its own locator, from its message: the map and the distance use it">${esc(s.where.grid)}</span>` : ''}</td>`;
      case 'src': {
        if (!SRV) return `<td class="c-src">${s.src ? esc(s.src) : '—'}</td>`;
        const by = (s.reporters || []).map((r) => r.src), n = s.n || by.length;
        return `<td class="c-src"><button type="button" class="dxc-more" title="${esc(`heard by ${by.join(', ')} — click: each one's time, frequency, SNR`)}" aria-label="${esc(`${s.call} heard by ${n}: ${by.join(', ')}`)}">${n}</button></td>`;
      }
      default: return '<td></td>';
    }
  }
  function draw() {
    if (SRV) srvRows();
    if (!el) return;
    const vis = COLS.filter(([c]) => !F.hidden[c] && (!PCOLS.has(c) || pcolsOn()));
    const pvis = vis.filter(([c]) => PCOLS.has(c)).map(([c]) => c);
    // a row's cells; a digital mode's message spans the phasing columns
    const cells = (s) => vis.map(([c]) => {
      if (!PCOLS.has(c) || !msgRow(s)) return cell(c, s);
      return c === pvis[0] ? `<td class="c-msg" colspan="${pvis.length}" title="${esc(`${s.mode}: ${s.msg}${s.alone ? ` — ${aloneText(s)}` : ''}`)}">${aloneIcon(s)}${esc(s.msg)}</td>` : '';
    }).join('');
    const shown = rows.filter((s) => pass(s));
    kmR = spanOf(shown.filter((s) => s.km != null).map((s) => s.km));
    dbR = spanOf(shown.filter((s) => Number.isFinite(s.snr)).map((s) => s.snr));
    el.querySelector('.dxc-count').textContent = `${shown.length} of ${rows.length}`;
    el.querySelector('.dxc-clear').disabled = !ownFiltered();
    el.querySelector('.dxc-nocq-in').checked = F.nocq !== false;
    const nn = rows.filter((x) => x.nocq || x.de).length;
    el.querySelector('.dxc-nocq').hidden = !nn && !F.nocq;               // shown once there are any (or they are shown)
    const wo = el.querySelector('.dxc-watch-only');
    wo.classList.toggle('on', W.only && W.calls.length > 0);
    wo.disabled = !W.calls.length;
    const nw = rows.filter((x) => watched(x.call));
    el.querySelector('.dxc-watch-n').textContent = W.calls.length ? `${new Set(nw.map((x) => x.call)).size} of ${W.calls.length} heard` : '';
    el.querySelector('thead').innerHTML = `<tr>${vis.map(([c, n]) => c === 'play' ? '<th class="c-play"></th>' :
      c === 'phase' ? (phaseSeen()
        ? `<th class="c-phase" title="what combining the two antennas gave the station: its SNR over the better single antenna (+ better, − worse); a phased band's spots only. A cell's tip says which antenna heard it better, whose signal went out and what combined it — A|B % and A↔B show that as columns. A digital mode's message is written here too">${n}</th>`
        : '<th class="c-phase c-msgh" title="what the station sent: a digital mode\'s message (FT8, FT4, JS8, JTTY, WSPR); OHF: only what kind and how big, never what">message</th>') :
      c === 'mix' ? `<th class="c-mix" title="where the station came from in the combination: A's (${esc(antA())}) and B's (${esc(antB())}) part of its signal in what phasing sends on, in % — 20|80 = mostly B. Measured over the station's own keying (the two antennas' signals add in voltage: two that hear it alike give 50|50, one 6 dB better gives 80|20); a fainter, slanted number is the combiner's estimate. A phased band's spots only">${n}</th>` :
      c === 'ab' ? `<th class="c-ab" title="how the two antennas hear the station — its signal over each antenna's own noise, not the level an S-meter shows: the bar from the middle — left ${esc(antA())} (A) better, right ${esc(antB())} (B) better, ±12 dB to the end; the sign after it — what combined the station when it was spotted: joined arrows = MRC (the two added), a lobe with a cross = MVDR (added, with a null on what interferes), A or B = that antenna alone, F = a hand-set weight; a phased band's spots only">${n}</th>` :
      `<th data-c="${c}" class="c-${c}"${SRV && c === 'src' ? ' title="how many QTHs heard it, those the filter leaves out too"' : ''}><span>${colName(c, n)}</span><button type="button" class="fbtn${active[c] && active[c]() ? ' on' : ''}" title="filter" aria-label="filter ${colName(c, n) || c}" aria-haspopup="menu">${SkTheme.icon('down')}</button></th>`).join('')}</tr>`;
    el.querySelector('tbody').innerHTML = shown.length ? shown.map((s) =>
      `<tr data-call="${esc(s.call)}" data-khz="${s.khz}" data-mode="${esc(s.mode)}" data-band="${esc(s.band || '')}" class="${s.age > 900 ? 'old' : ''}${s.call === marked ? ' hi' : ''}${watched(s.call) ? ' watch' : ''}${s.nocq || s.de ? ' nocq' : ''}">${cells(s)}</tr>`).join('')
      : `<tr class="dxc-none"><td colspan="${vis.length}" class="mut">${rows.length
        ? `no spots pass the filters — ${rows.length} left out <button type="button" class="small dxc-clearall" title="every filter off: the modes, the bands, the continents, the age and the columns' own — the page shows everything again">clear all</button>`
        : 'no spots in the last half hour'}</td></tr>`;
    el.querySelector('.dxc-cols').innerHTML = COLS.filter(([c]) => !PCOLS.has(c) || pcolsOn()).map(([c, n]) =>
      `<label><input type="checkbox" data-col="${c}"${F.hidden[c] ? '' : ' checked'}> ${c === 'play' ? 'listen' : c === 'km' ? 'km, bearing' : colName(c, n)}</label>`).join('');
    onChange(shown, marked);
  }

  function mount(container, cb) {
    el = container;
    onChange = cb || onChange;
    el.innerHTML = `
      <div class="dxc-bar"><h2>DX cluster <span class="mut">this spotter's spots · the arrow in a column's head filters by it</span></h2>
        <span class="dxc-count mut" title="the spots shown, of all the spots of the last half hour — the rest is left out by the filters (named under the bands' legend, each with its ×)"></span>
        <button type="button" class="small dxc-clear" title="the cluster's own column filters off: DX, km and bearing, SNR, WPM, the country's words, From — the modes, bands, continents and the age stay (they are the whole page's: their chips and clear all, under the bands' legend)">clear column filters</button>
        <details class="dxc-colmenu"><summary class="small">columns</summary><div class="dxc-cols"></div></details></div>
      <div class="dxc-watch">
        <label title="calls you wait for, separated by spaces: a spot of one is marked here and on the map, and a new one sounds (a call also matches with a /P or a DL/ before it); kept in this browser">Watch calls
          <input class="dxc-watch-in upper" spellcheck="false" autocomplete="off" autocapitalize="characters" placeholder="e.g. 3Y0J VP8A"></label>
        <button type="button" class="small dxc-watch-only" title="show only the watched calls — in the cluster, on the map and in the bands' counts (one more filter; its chip under the bands' legend, or clear all, puts it off)">only these</button>
        <button type="button" class="small dxc-watch-snd" title="a sound when a watched call is spotted anew"></button>
        <span class="dxc-watch-n mut small"></span>
        <label class="dxc-nocq small" title="stations heard NOT calling CQ, marked ·DE — CW callers and stations in a QSO (shown on this page and kept in the archive, never sent to the telnet feed, the RBN or PSK Reporter), and FT8, FT4, JS8, JTTY and OHF senders answering or in a QSO (on the telnet feed as DE spots)"><input type="checkbox" class="dxc-nocq-in"> not calling CQ</label>
      </div>
      <div class="wrap"><table class="dxc"><thead></thead><tbody></tbody></table></div>`;
    // the row picked — marked, or its speaker: the link tells the application
    // open beside this page (link.js)
    const picked = (tr) => {
      if (!tr || !tr.dataset.call || !(Number(tr.dataset.khz) > 0)) return;
      window.dispatchEvent(new CustomEvent('sk-spot', { detail: { call: tr.dataset.call, hz: Number(tr.dataset.khz) * 1000,
        mode: tr.dataset.mode || '', band: tr.dataset.band || '' } }));
    };
    el.querySelector('thead').addEventListener('click', (e) => {
      const b = e.target.closest('.fbtn');
      if (!b) return;
      e.stopPropagation();
      const c = b.closest('th').dataset.c;
      if (menu && menu.dataset.c === c) closeMenu(); else openMenu(c, b);
    });
    el.querySelector('tbody').addEventListener('click', (e) => {
      const ps = e.target.closest('.dxc-play-srv');
      if (ps) {                                        // the server's page: whose waterfall
        const tr = ps.closest('tr');
        const s = rows.find((x) => x.call === tr.dataset.call && x.band === tr.dataset.band && x.mode === tr.dataset.mode &&
          String(x.khz) === tr.dataset.khz);
        if (s) window.dispatchEvent(new CustomEvent('sk-listen-srv', { detail: { spot: s, anchor: ps, wf: [...SRV_WF] } }));
        return;
      }
      const more = e.target.closest('.dxc-more');
      if (more) {                                      // the server's page: the other stations
        const tr = more.closest('tr');
        const s = rows.find((x) => x.call === tr.dataset.call && x.band === tr.dataset.band && x.mode === tr.dataset.mode &&
          String(x.khz) === tr.dataset.khz);
        if (s) window.dispatchEvent(new CustomEvent('sk-reporters', { detail: { spot: s, anchor: more } }));
        return;
      }
      const voa = e.target.closest('.dxc-voa');
      if (voa) {                                       // the DXCC's VOACAP day (voacap.js)
        Voacap.open({ prefix: voa.dataset.p, call: voa.dataset.call, band: voa.dataset.band });
        return;
      }
      const fast = e.target.closest('.dxc-fast');
      if (fast) {                                      // Fast RX in its own window (rx.html)
        const u = new URLSearchParams({ hz: Math.round(Number(fast.dataset.khz) * 1000), mode: fast.dataset.mode.toLowerCase(), call: fast.dataset.call });
        if (typeof openFastRx === 'function') openFastRx(String(u)); else window.open(`rx.html?${u}`, 'ionofastrx');   // a popup of its own, https where the spotter has it (app.js)
        picked(fast.closest('tr'));
        return;
      }
      const play = e.target.closest('.dxc-play');
      if (play) {                                      // to the waterfall (app.js), still in the click
        window.dispatchEvent(new CustomEvent('sk-listen', { detail: { band: play.dataset.band, hz: Number(play.dataset.khz) * 1000, mode: play.dataset.mode } }));
        picked(play.closest('tr'));
        return;
      }
      if (e.target.closest('.dxc-clearall')) { clear(); return; }
      const tr = e.target.closest('tr[data-call]');
      if (!tr) return;
      marked = marked === tr.dataset.call ? '' : tr.dataset.call;
      if (marked) picked(tr);
      draw();
    });
    el.querySelector('.dxc-clear').addEventListener('click', clearOwn);
    const win = el.querySelector('.dxc-watch-in'), snd = el.querySelector('.dxc-watch-snd');
    win.value = W.calls.join(' ');
    // nothing to watch = nothing to sound: grey, the choice kept for when calls come (Dan, 2026-12-04)
    const sndUi = () => {
      const none = !W.calls.length, on = W.sound && !none;
      snd.innerHTML = on ? `${SkTheme.icon('bell')} sound` : `${SkTheme.icon('belloff')} silent`;
      snd.classList.toggle('on', on);
      snd.disabled = none;
      snd.title = none ? 'a sound when a watched call is spotted anew — type a call first' : 'a sound when a watched call is spotted anew';
    };
    sndUi();
    win.addEventListener('input', () => {
      W.calls = [...new Set(win.value.toUpperCase().split(/[\s,;]+/).filter((c) => /^[A-Z0-9/]{2,15}$/.test(c)))];
      // the spots already there make no sound: only what comes after the typing
      primed = false; watchNew(rows);
      if (!actx && W.sound) { try { actx = new (window.AudioContext || window.webkitAudioContext)(); } catch (e) { /* none */ } }
      sndUi(); wsave(); draw();
    });
    el.querySelector('.dxc-watch-only').addEventListener('click', () => { W.only = !W.only; wsave(); draw(); });
    el.querySelector('.dxc-nocq-in').addEventListener('change', (e) => { F.nocq = e.target.checked; save(); draw(); });
    snd.addEventListener('click', () => {
      if (!W.calls.length) return;
      W.sound = !W.sound; sndUi(); wsave();
      if (W.sound) { primed = true; beep(); }                // the click lets the page play; a sample
    });
    el.querySelector('.dxc-cols').addEventListener('change', (e) => {
      const c = e.target.dataset.col;
      if (!c) return;
      F.hidden[c] = !e.target.checked;
      save(); draw();
    });
    document.addEventListener('click', (e) => {
      if (menu && !menu.contains(e.target) && !e.target.closest('.fbtn')) closeMenu();
    });
    document.addEventListener('click', menuEvent);
    document.addEventListener('change', menuEvent);
    document.addEventListener('input', (e) => { if (e.target.dataset && e.target.dataset.f && e.target.type !== 'number') menuEvent(e); });
    document.addEventListener('keydown', (e) => { if (e.key === 'Escape') closeMenu(); });
    window.addEventListener('skmap-spot', (e) => {
      marked = e.detail;
      draw();
      // (the server's map stands over the page: its click marks the station there, the page stays)
      const tr = SRV ? null : el.querySelector(`tr[data-call="${CSS.escape(marked)}"]`);
      if (tr) tr.scrollIntoView({ block: 'nearest' });
    });
  }

  // spots: from /api/spots, with age; bands: the skimmer's; workerNames: its workers
  function update(spots, bands, workerNames) {
    bandsKnown = bands;
    workers = new Set(workerNames || []);
    if (SRV) {
      raw = spots.map((s) => ({ ...s, where: SkMap.place(s) }));
      srvRows();
    } else {
      const c = SkMap.center();
      rows = spots.map((s) => {
        const where = SkMap.place(s), g = where ? SkMap.geo(c, where.lat, where.lon) : null;
        return { ...s, where, km: g ? g.km : null, az: g ? g.az : null };
      });
    }
    if (!el) return;                                     // the filters alone (linkmap.js)
    watchNew(SRV ? raw : rows);
    if (!menu) draw(); else onChange(rows.filter((s) => pass(s)), marked);   // keep an open menu's focus
  }

  // the page's other inputs for the same filters
  // every filter back to its default (the columns shown stay): the DX
  // cluster's button, and the one beside the ladder's modes
  function clear() {
    const hidden = F.hidden;
    // every mode on: "clear" shows everything — a first look's modes (DEF)
    // would leave FT8, FT4 and WSPR out again and the page still filtered
    Object.assign(F, JSON.parse(JSON.stringify(DEF)), { hidden, modes: { ...ALL_MODES } });
    W.only = false;
    wsave(); save(); closeMenu();
    if (el) draw();
  }
  // the cluster's own columns only (Dan, 2026-12-02: two "clear filters" on
  // one page): the modes, bands, continents and age are the whole page's
  // filters, cleared by the bands table's button
  const OWN = ['call', 'regex', 'kmMin', 'kmMax', 'azMin', 'azMax', 'dbMin', 'dbMax', 'spMin', 'spMax', 'country', 'src', 'srcOnly', 'nocq'];
  function ownFiltered() { return active.call() || active.km() || active.db() || active.speed() || !!F.country || active.src() || (W.only && W.calls.length > 0) || F.nocq !== DEF.nocq; }
  function clearOwn() {
    const d = JSON.parse(JSON.stringify(DEF));
    for (const k of OWN) F[k] = d[k];
    W.only = false;
    wsave();
    save(); closeMenu();
    if (el) draw();
  }
  function setMode(m, on) {
    F.modes[m] = !!on;
    if (menu && menu.dataset.c === 'mode') closeMenu();
    save();
    if (el) draw();
  }
  function setBand(b, on) {
    F.bands[b] = !!on;
    if (menu && (menu.dataset.c === 'khz' || menu.dataset.c === 'band')) closeMenu();
    save();
    if (el) draw();
  }
  function setCont(c, on) {
    F.conts[c] = !!on;
    if (menu && menu.dataset.c === 'country') closeMenu();
    save();
    if (el) draw();
  }
  function setSrc(k, on) {                               // the server's page: one station in or out
    F.srcOnly = '';
    F.src[k] = !!on;
    if (menu && menu.dataset.c === 'src') closeMenu();
    save();
    if (el) draw();
  }
  function setAge(a) {
    if (![5, 10, 15, 30].includes(a)) return;
    F.age = a;
    if (menu && menu.dataset.c === 'time') closeMenu();
    save();
    if (el) draw();
  }
  // the eyes' menu (the ladder's legend, its bands, the heat map's
  // continents): only this one of its group on, or the whole group on.
  // ONLY puts off every mode, every continent, and every band the page
  // knows — the skimmer's, the spots' (a peer's) and any set before.
  const GROUP = { mode: ['modes', ['mode']], band: ['bands', ['khz', 'band']], cont: ['conts', ['country']], src: ['src', ['src']] };
  const groupKeys = (g) => (g === 'modes' ? Object.keys(DEF.modes) : g === 'conts' ? CONTS.map(([c]) => c)
    : g === 'src' ? (SRV ? srvKeys() : [...new Set([...rows.map((s) => s.src), ...Object.keys(F.src)].filter(Boolean))])
    : [...new Set([...bandsKnown, ...rows.map((s) => s.band), ...Object.keys(F.bands)].filter(Boolean))]);
  function setGroup(kind, only) {
    const [g, cols] = GROUP[kind] || [];
    if (!g) return;
    if (g === 'src') F.srcOnly = SRV && only != null ? only : '';
    F[g] = only == null ? (g === 'modes' ? { ...ALL_MODES } : {})
      : Object.fromEntries([...new Set([...groupKeys(g), only])].map((k) => [k, k === only]));
    if (menu && cols.includes(menu.dataset.c)) closeMenu();
    save();
    if (el) draw();
  }
  // What is filtered now, as words (Dan, 2026-12-05: a first look leaves FT8,
  // FT4 and WSPR out, and an eye or a column filter can empty the page without
  // saying why): one entry a restriction — { id, text, tip } — for the row of
  // chips under the bands' legend (app.js); unchip(id) lifts just that one.
  // modesShown: the modes the page has (the ladder's legend, the spots') — a
  // mode nobody decodes here is no chip.
  // eachMode: the modes one chip each, never "every mode hidden" or "only …"
  // — the caller shows the rest of the modes itself (the bands' legend: a
  // "hidden" tag under each of its own) and passes only what it has not.
  function chips(modesShown, eachMode) {
    const out = [], db = (v) => String(v).replace('-', '−');
    const group = (kind, keys, isOn, label, every, each) => {
      const off = keys.filter((k) => !isOn(k)), onK = keys.filter((k) => isOn(k));
      if (!off.length) return;
      if (each) {
        for (const k of off) {
          out.push({ id: `${kind}:${k}`, text: `${label(k)} hidden`,
                     tip: `${label(k)} is left out of the map, the bands' counts and the DX cluster — × brings it back` });
        }
      } else if (!onK.length) {
        out.push({ id: `${kind}:*`, text: `${every} hidden`, tip: `${every} is left out — × brings them all back` });
      } else if (onK.length <= 2 && onK.length < off.length) {
        out.push({ id: `${kind}:*`, text: `only ${onK.map(label).join(', ')}`,
                   tip: `${off.map(label).join(', ')} left out of the map, the bands' counts and the DX cluster — × brings ${every} back` });
      } else {
        for (const k of off) {
          out.push({ id: `${kind}:${k}`, text: `${label(k)} hidden`,
                     tip: `${label(k)} is left out of the map, the bands' counts and the DX cluster — × brings it back` });
        }
      }
    };
    const modes = Object.keys(DEF.modes).filter((m) => !modesShown || modesShown.includes(m));
    group('mode', modes, (m) => F.modes[m] !== false, (m) => m, 'every mode', !!eachMode);
    const bands = [...new Set([...bandsKnown, ...rows.map((s) => s.band)].filter(Boolean))];
    group('band', bands, (b) => F.bands[b] !== false, (b) => b, 'every band');
    group('cont', CONTS.map(([c]) => c), (c) => F.conts[c] !== false, (c) => CONTS.find(([k]) => k === c)[1], 'every continent');
    if (F.age !== 30) out.push({ id: 'age', text: `last ${F.age} min`, tip: `only the spots of the last ${F.age} min — × back to 30 min` });
    if (W.only && W.calls.length) out.push({ id: 'watch', text: 'only watched calls', tip: `only ${W.calls.join(', ')} — × shows every call again` });
    if (F.call) out.push({ id: 'call', text: F.regex ? `DX /${F.call}/` : `DX “${F.call}”`, tip: 'the DX column\'s filter: only calls that match — × shows every call' });
    if (F.kmMin > 0 || F.kmMax < 20000) {
      out.push({ id: 'km', text: F.kmMin > 0 && F.kmMax < 20000 ? `${F.kmMin}–${F.kmMax} km` : F.kmMin > 0 ? `over ${F.kmMin} km` : `under ${F.kmMax} km`,
                 tip: 'the km column\'s filter: only this distance — × shows every distance' });
    }
    if (F.azMin > 0 || F.azMax < 360) out.push({ id: 'az', text: `bearing ${F.azMin}–${F.azMax}°`, tip: 'the km column\'s filter: only this sector — × shows every bearing' });
    if (F.dbMin > DEF.dbMin || F.dbMax < DEF.dbMax) {
      out.push({ id: 'db', text: F.dbMin > DEF.dbMin && F.dbMax < DEF.dbMax ? `SNR ${db(F.dbMin)} to ${db(F.dbMax)} dB` : F.dbMin > DEF.dbMin ? `SNR from ${db(F.dbMin)} dB` : `SNR to ${db(F.dbMax)} dB`,
                 tip: 'the SNR column\'s filter — × shows every signal' });
    }
    if (F.spMin > 0 || F.spMax < 99) out.push({ id: 'speed', text: `${F.spMin}–${F.spMax} WPM`, tip: 'the WPM column\'s filter — × shows every speed' });
    if (F.country) out.push({ id: 'country', text: `country “${F.country}”`, tip: 'the Country column\'s filter: only countries whose name has these letters — × shows every country' });
    if (SRV && F.srcOnly) {
      out.push({ id: 'src:*', text: `only ${F.srcOnly}`, tip: `only what ${F.srcOnly} heard, everywhere on the page — × shows every station's spots again` });
    } else if (SRV) {
      group('src', srvKeys(), (k) => F.src[k] !== false, (k) => k, 'every station');
    } else {
      for (const [k, n] of [['here', 'this spotter\'s own spots'], ['worker', 'the workers\' spots'], ['peer', 'the peers\' spots']]) {
        if (F.src[k] === false) out.push({ id: `src:${k}`, text: `${n} hidden`, tip: `the From column's filter: ${n} are left out — × brings them back` });
      }
    }
    return out;
  }
  function unchip(id) {
    const i = id.indexOf(':'), k = i < 0 ? id : id.slice(0, i), v = i < 0 ? '' : id.slice(i + 1);
    const d = JSON.parse(JSON.stringify(DEF));
    switch (k) {
      case 'mode': if (v === '*') F.modes = { ...ALL_MODES }; else F.modes[v] = true; break;
      case 'band': if (v === '*') F.bands = {}; else F.bands[v] = true; break;
      case 'cont': if (v === '*') F.conts = {}; else F.conts[v] = true; break;
      case 'age': F.age = 30; break;
      case 'watch': W.only = false; wsave(); break;
      case 'call': F.call = ''; F.regex = false; break;
      case 'km': F.kmMin = d.kmMin; F.kmMax = d.kmMax; break;
      case 'az': F.azMin = d.azMin; F.azMax = d.azMax; break;
      case 'db': F.dbMin = d.dbMin; F.dbMax = d.dbMax; break;
      case 'speed': F.spMin = d.spMin; F.spMax = d.spMax; break;
      case 'country': F.country = ''; break;
      case 'src': F.srcOnly = ''; if (v === '*') F.src = {}; else F.src[v] = true; break;
      default: return;
    }
    closeMenu();
    save();
    if (el) draw();
  }
  // the spots other parts of the page count (the band ladder, its heat map)
  // pass the same filters — skip: the ones they show their own way
  const passes = (s, skip) => pass(placed(s), skip);
  // the server's page: the rows as the filters leave their stations (each passes or not: skip as in pass) …
  const srvShown = (skip) => rows.filter((s) => pass(s, skip));
  // … and every station's own spots, whichever stations are filtered: call → [spot]
  function perStation(skip) {
    const out = new Map(), no = new Set([...(skip || []), 'src']);
    for (const s of raw) {
      for (const r of s.reporters || []) {
        const v = ofStation(s, r);
        if (!pass(v, no)) continue;
        if (!out.has(r.src)) out.set(r.src, []);
        out.get(r.src).push(v);
      }
    }
    return out;
  }
  return { mount, update, age: () => F.age, modeOn: (m) => F.modes[m] !== false, setMode, setAge,
           bandOn: (b) => F.bands[b] !== false, setBand, contOn: (c) => F.conts[c] !== false, setCont,
           setOnly: (kind, k) => setGroup(kind, k), setAll: (kind) => setGroup(kind, null), passes,
           clear, filtered: () => Object.values(active).some((f) => f()) || (W.only && W.calls.length > 0), watched,
           chips, unchip, setFast,
           // stations: the calls online; wf: those that share their waterfall; at: call → { lat, lon }, kept for
           // one that goes offline while its spots are still here; on: call → what it decodes now, "20m:CW" …
           setServer: (stations, wf, at, on) => {
             SRV = [...(stations || [])];
             SRV_WF = new Set(wf || []);
             for (const [k, v] of at || []) SRV_LL.set(k, v);
             SRV_ON = new Map(on || []);
             if (!F.srvSeen) {                       // the server's first look: the column on — it is the point there
               F.srvSeen = true;
               F.hidden.src = false;
               save();
             }
             const m = el && el.querySelector('.dxc-bar h2 .mut');
             if (m) {
               m.textContent = 'every station\'s spots, a station heard once a row · km from the QTH that heard it first · the arrow in a column\'s head filters by it';
               // the filters' chips stand over the map there, not under a legend
               for (const x of el.querySelectorAll('.dxc-bar [title], .dxc-watch [title]')) x.title = x.title.replace(/under the bands' legend/g, 'over the map').replace("country's words, From", "country's words, Heard by");
             }
             if (el) draw();
           },
           srcOn: (k) => F.src[k] !== false, setSrc, srcOnly, supplied, srvShown, perStation };
})();
