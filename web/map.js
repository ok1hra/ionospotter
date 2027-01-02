// map.js — the status page's azimuthal map: the stations spotted in the last
// half hour around the station (a call once, at its newest spot — app.js), the way IP-rotator draws its map (web/map/ has the
// data): an azimuthal equidistant projection — distance and bearing true from
// the centre — land, borders, DXCC prefixes, the grey line, range rings.
//
// AUTO zooms to about 2000 km and widens as far as the farthest spot shown,
// so the end stations stay on the map (a ladder of steps, so it does not
// twitch at every refresh); the wheel takes over, AUTO gives it back. The
// centre is the station's locator (Settings; /api/spots gives it as numbers:
// whole on the LAN, from outside a cell of 3 × 3 subsquares — its text there
// is the square, four characters), or without one the DXCC of the station's call, or
// Paris (JN18) without either. A spot is placed by its DXCC
// (the prefix's label point), so the spots of one country share a point:
// they are fanned out around it, a dot each. The cursor reads azimuth,
// distance and locator. HEAT shows the DXCCs as a heat map instead (spots
// weighted by SNR), alone: the other layers go off and come back after.
// VOACAP (while the server has a prediction, voacap.js) does the same with
// the predicted reliability of a CW signal from every DXCC on one band at
// one UTC hour (now, or the slider's); a click on it opens a DXCC's day.
// Per-viewer choices (layers, zoom) are kept in localStorage.
'use strict';

const SkMap = (() => {
  const R = 6371, rad = (d) => (d * Math.PI) / 180, deg = (r) => (r * 180) / Math.PI;
  // a band's colour: tokens.css's --band-<name>, the same on every page; "40m-1" is 40m's
  const bandColor = (b) => SkTheme.c(`--band-${b}`) || SkTheme.c(`--band-${String(b).replace(/-\d+$/, '')}`) || SkTheme.c('--band-other');

  // ---- geography --------------------------------------------------------------------
  function locToLL(l) {
    l = String(l || '').toUpperCase();
    if (!/^[A-R]{2}[0-9]{2}([A-X]{2})?$/.test(l)) return null;
    const six = l.length === 6;
    return {
      lon: (l.charCodeAt(0) - 65) * 20 - 180 + Number(l[2]) * 2 + (six ? (l.charCodeAt(4) - 65 + 0.5) / 12 : 1),
      lat: (l.charCodeAt(1) - 65) * 10 - 90 + Number(l[3]) + (six ? (l.charCodeAt(5) - 65 + 0.5) / 24 : 0.5),
    };
  }
  function llToLoc(lat, lon) {
    lon = ((lon + 180) % 360 + 360) % 360; lat = Math.min(89.9999, Math.max(-89.9999, lat)) + 90;
    const A = (n) => String.fromCharCode(65 + n);
    const fl = Math.floor(lon / 20), fa = Math.floor(lat / 10);
    lon -= fl * 20; lat -= fa * 10;
    const sl = Math.floor(lon / 2), sa = Math.floor(lat);
    lon -= sl * 2; lat -= sa;
    return A(fl) + A(fa) + sl + sa + A(Math.min(23, Math.floor(lon * 12))).toLowerCase() + A(Math.min(23, Math.floor(lat * 24))).toLowerCase();
  }
  function geo(from, lat, lon) {                    // distance (km) and bearing (°)
    const p1 = rad(from.lat), p2 = rad(lat), dl = rad(lon - from.lon);
    const c = Math.acos(Math.min(1, Math.max(-1, Math.sin(p1) * Math.sin(p2) + Math.cos(p1) * Math.cos(p2) * Math.cos(dl))));
    const az = (deg(Math.atan2(Math.sin(dl) * Math.cos(p2), Math.cos(p1) * Math.sin(p2) - Math.sin(p1) * Math.cos(p2) * Math.cos(dl))) + 360) % 360;
    return { km: R * c, az };
  }
  // a call's DXCC: the longest prefix (after IP-rotator's aliases) among the dataset's labels.
  // Since 2026-12-15 (Dan: "oprav KH6 a KP4") a label the call itself begins with
  // outranks the alias's when it is not shorter: the aliases ("K", "F", "VK", "PY",
  // "YU"'s "4O" …) had taken KH6, KP4, FG, FR, VK9N, PY0F, HB0, 4O … — 62 of the
  // 342 DXCCs were never found. The US territories go by their own prefix: AH, KH,
  // NH, WH + digit (KH7 is Hawaii, KH7K Kure), KP, NP, WP 1–5 (3 is Puerto Rico);
  // KG4 is Guantanamo only with a 2-letter suffix. dxcc.c's locate() is the same.
  const usTerritory = (s) => {
    let m = /^[AKNW]H(\d)/.exec(s);
    if (m) return /^KH7K/.test(s) ? 'KH7K' : m[1] === '7' ? 'KH6' : `KH${m[1]}`;
    m = /^[KNW]P([1-5])/.exec(s);
    return m ? `KP${m[1] === '3' ? '4' : m[1]}` : '';
  };
  const labelOf = (c) => {
    if (!c) return null;
    if (PFX[c]) return PFX[c];
    for (let n = Math.min(4, c.length); n >= 1; n--) if (PFX[c.slice(0, n)]) return PFX[c.slice(0, n)];
    return null;
  };
  let PFX = null;
  const MORE = new Map();                          // map/dxcc_more.js: a prefix → its label's
  let FIRST = null;                                // … and its DXCC_FIRST: one expression, a group a label
  const AREA = new Map();                          // a DXCC's area in square degrees of a plain latitude × longitude grid
  function locate(call) {
    if (typeof DXCC_PREFIX_LABELS === 'undefined') return null;
    if (!PFX) {
      PFX = {};
      for (const [la, lo, p, area, name] of DXCC_PREFIX_LABELS) if (!PFX[p]) { PFX[p] = { lat: la / 100, lon: lo / 100, name, prefix: p }; AREA.set(p, area / 100); }
      for (const [p, l] of Object.entries(typeof DXCC_MORE !== 'undefined' ? DXCC_MORE : {})) for (const x of l.split(' ')) MORE.set(x, p);
      const first = typeof DXCC_FIRST !== 'undefined' ? DXCC_FIRST : {};
      FIRST = { labels: Object.keys(first), re: new RegExp(`^(?:${Object.values(first).map((x) => `(${x.replace(/\(/g, '(?:')})`).join('|') || '$.'})`) };
    }
    // a portable call's country is its shorter part — 9A/OK1XYZ and OK1XYZ/9A are
    // Croatia (Dan, 2026-11-27); a call alone is itself. What only says how it is
    // operated, or where in its own country, is no country: /P, /QRP,
    // /digits anywhere (/4, /250); after the first part also /MM, /AM (before it MM
    // is Scotland, AM Spain: MM/OZ2I — Dan, 2026-12-26), any single character, /LH and three letters or more (/QRPP, /BCN, /LGT) — K/SM5U is the USA,
    // SM5U/K Sweden (Dan, 2026-12-22: /K had made it the USA, /A, /B, /R no country
    // at all, /LH and /LGT Norway) — and a digit with two letters or more that is
    // no label (America 250's W1AW/1NH, /8MI — 8M had made it Japan; a prefix is a
    // digit and one letter, 9A, or ends in a digit, 3B8; 3DA, eSwatini's, stays —
    // Dan, 2026-12-24) — and two letters that are no DXCC's own prefix: /OE is Austria,
    // but /NP, /PK (a park), /NC, /AE, /MI say nothing of a country, though a call may begin
    // so (Dan, 2027-01-01: EA6AOY/NP was the USA). A part after the call that gives no
    // country leaves the call its own (JR2JWI/2K had none); one before it does not (T2/OM2X
    // is no Slovak). dxcc.c's locate() is the same.
    const all = String(call).toUpperCase().split('/').filter((x) => x), parts = all.filter((x, i) => !/^(P|QRP|\d+)$/.test(x) &&
      !(i > 0 && (/^(.|LH|MM|AM|[A-Z]{3,})$/.test(x) || (/^(\d[A-Z]{2,}|[A-Z]{2})$/.test(x) && !PFX[x]))));
    for (const p of parts.sort((a, b) => a.length - b.length)) {
      const d = partLand(p);
      if (d || p === all[0]) return d;
    }
    return null;
  }
  function partLand(base) {                        // one part's DXCC (locate)
    const norm = base.replace(/[^A-Z0-9/]/g, '');
    const fm = FIRST.re.exec(norm), fl = fm && PFX[FIRST.labels[fm.findIndex((x, i) => i && x !== undefined) - 1]];
    if (fl) return fl;                             // the prefixes the aliases give to another country (EC8, CQ3, R2F …)
    const terr = usTerritory(norm);
    if (terr && PFX[terr]) return PFX[terr];
    const canon = window.canonicalizeDxccPrefixAlias ? window.canonicalizeDxccPrefixAlias(base) : base;
    const via = labelOf(canon), own = labelOf(norm);
    if (own && own !== via && (!via || own.prefix.length >= via.prefix.length) &&
        !(own.prefix === 'KG4' && !/^KG4[A-Z]{2}$/.test(norm))) return own;
    return via || labelOf(base) || moreOf(norm);
  }
  function moreOf(c) {                             // the prefixes those two files lack (9W, BX, ZM, 4K …)
    for (let n = Math.min(6, c.length); n; n--) if (MORE.has(c.slice(0, n))) return PFX[MORE.get(c.slice(0, n))] || null;
    return null;
  }
  // A station's own locator, when its message names one — JS8 "@HB EM24", "CQ CQ
  // EM24", "GRID EM24AB" (the frame's sender is the spot's call); FT8 / FT4 "CQ
  // F4HDR JO10", "K8Y K1INE EL88", "… R EN37" (the spot's call is the sender, its
  // locator the message's last word; RR73 and reports are none); WSPR "EA5UV IM99
  // 23", "CT1ETL/1 IM58OB 37" (the call, its locator, dBm): the map puts it
  // there and the distance is counted to it, not to its DXCC's middle (Dan,
  // 2026-12-13: JS8, then FT8, then WSPR). The DXCC stays its country (name, prefix: the
  // Country column, its filter, VOACAP).
  const GRID_MODES = new Set(['JS8', 'FT8', 'FT4', 'WSPR']);
  const GRID_RE = /(?:^|[\s,])([A-R]{2}[0-9]{2}(?:[A-X]{2})?)(?=[\s,]|$)/;
  function gridOf(s) {
    if (!s || !GRID_MODES.has(s.mode) || !s.msg) return null;
    const m = String(s.msg).toUpperCase().match(GRID_RE);
    return m && m[1] !== 'RR73' && m[1] !== String(s.call).toUpperCase() ? m[1] : null;
  }
  function place(s) {
    const d = locate(s.call), g = gridOf(s), ll = g && locToLL(g);
    if (!ll) return d;
    return { lat: ll.lat, lon: ll.lon, name: d ? d.name : g, prefix: d ? d.prefix : '', grid: g };
  }
  // the sun: subsolar point and altitude (IP-rotator's formulae)
  function subsolar(t) {
    const jd = t / 86400 + 2440587.5, n = jd - 2451545;
    const L = ((280.46 + 0.9856474 * n) % 360 + 360) % 360, g = rad(((357.528 + 0.9856003 * n) % 360 + 360) % 360);
    const lam = rad(L + 1.915 * Math.sin(g) + 0.02 * Math.sin(2 * g)), eps = rad(23.439 - 0.0000004 * n);
    const dec = Math.asin(Math.sin(eps) * Math.sin(lam)), ra = deg(Math.atan2(Math.cos(eps) * Math.sin(lam), Math.cos(lam)));
    const gmst = ((280.46061837 + 360.98564736629 * n) % 360 + 360) % 360;
    return { lat: deg(dec), lon: ((ra - gmst + 540) % 360) - 180 };
  }
  function sunAlt(lat, lon, s) {
    const v = Math.sin(rad(lat)) * Math.sin(rad(s.lat)) + Math.cos(rad(lat)) * Math.cos(rad(s.lat)) * Math.cos(rad(lon - s.lon));
    return deg(Math.asin(Math.min(1, Math.max(-1, v))));
  }

  // ---- state ----------------------------------------------------------------------------
  // (window.SkView: the map in another application's frame, linkmap.js — the
  // choices are read from there and never written)
  // (<html data-map>: another name for them, a page whose map is not a station's: the Panorama's)
  const KEY = document.documentElement.dataset.map || 'skmap';
  const store = (() => { try { return JSON.parse((window.SkView ? SkView.skmap : localStorage.getItem(KEY)) || '{}'); } catch (e) { return {}; } })();
  // every layer on by default; a viewer's choices are kept (v2: SNR joined them, on)
  if (!(store.v >= 2) && KEY === 'skmap') store.db = true;
  // v3: HEAT no longer turns borders and DXCC off — a map left in HEAT by
  // v2 gets them back as they were before it
  if (!(store.v >= 3) && store.heatKeep) {
    for (const k of ['borders', 'prefixes']) { if (k in store.heatKeep) store[k] = store.heatKeep[k]; delete store.heatKeep[k]; }
    if (store.heat) { store.dots = false; store.heatKeep.dots = true; }   // DOTS came with v3
  }
  // v4: CALLS on by default (Dan, 2026-12-06) — a map kept with the old
  // default (calls off) gets them once
  if (!(store.v >= 4)) store.calls = true;
  store.v = 4;
  const opt = { grayline: true, borders: true, prefixes: true, lines: true, dots: true, calls: true, db: false, zoom: 0, heat: false, ncdxf: true, bcn: '',
                voacap: false, voaBand: '', voaHour: null, ...store };   // a new viewer: calls, no SNR, no heat (Dan, 2026-11-27; calls 2026-12-06)
  // HEAT hides the spots' layers (and the grayline) and keeps what they were,
  // to give them back when it goes off; borders and DXCC stay as they are
  const LAYERS = ['grayline', 'borders', 'prefixes', 'lines', 'dots', 'calls', 'db', 'ncdxf'];
  const HEAT_OFF = ['grayline', 'lines', 'dots', 'calls', 'db', 'ncdxf'];
  // the two layers that stand alone, HEAT and VOACAP: one at a time
  const OVER = ['heat', 'voacap'];
  const voaOn = () => opt.voacap && typeof Voacap !== 'undefined' && Voacap.on();
  delete opt.center;                               // a typed-in centre (before v0.8.4) is gone
  // embed: linkmap.js's { pick(spot, button), zoomed(km or 0) } — no bar, the map as large as its frame
  let embed = null;
  const save = () => { if (window.SkView) { if (embed) embed.zoomed(opt.zoom); return; } try { localStorage.setItem(KEY, JSON.stringify(opt)); } catch (e) { /* private window */ } window.dispatchEvent(new Event('sk-view')); };
  let visitorCall = '';
  // over: what the page draws over the map itself (update's station.over; worldmap.js: the Panorama's QTHs) —
  // { under(g, view, boxes, lines), draw(g), hover(x, y) → html or '', more(spot) → html, click(x, y) → taken, lines() → why not or '' };
  // the centre is then the viewer's own place, no station: no lines go from it
  let over = null;
  let el = null, home = '', homeCall = '', homeLL = null, spots = [], view = null, baseKey = '', base = null, grayKey = '', gray = null;

  const css = (n) => getComputedStyle(document.documentElement).getPropertyValue(n).trim();
  // the centre: the server's (ll — the locator to the precision this viewer
  // gets), else the locator, else the call's DXCC, else Paris — and what it is
  function centerFor(loc, call, ll) {
    if (ll && Number.isFinite(ll.lat) && Number.isFinite(ll.lon)) return { ll: { lat: ll.lat, lon: ll.lon }, what: loc || 'the station' };
    const l = locToLL(loc);
    if (l) return { ll: l, what: loc };
    const d = call && locate(call);
    if (d) return { ll: { lat: d.lat, lon: d.lon }, what: `${d.name} — ${call}'s DXCC (no locator in Settings)` };
    return { ll: locToLL('JN18'), what: 'JN18 (Paris — no locator and no call in Settings)' };
  }
  function centerOf() { return centerFor(home, homeCall, homeLL); }
  function centerLL() { return centerOf().ll; }

  // ---- projection for the current view ----------------------------------------------------
  function makeView(size, zoom) {
    const c = centerLL(), cx = size / 2, cy = size / 2, rr = size / 2 - 2;
    const p1 = rad(c.lat), sp1 = Math.sin(p1), cp1 = Math.cos(p1);
    return {
      size, zoom, c, cx, cy, rr,
      P(lat, lon) {
        const p2 = rad(lat), dl = rad(lon - c.lon), sp2 = Math.sin(p2), cp2 = Math.cos(p2), cdl = Math.cos(dl);
        const k = Math.acos(Math.min(1, Math.max(-1, sp1 * sp2 + cp1 * cp2 * cdl)));
        const th = Math.atan2(Math.sin(dl) * cp2, cp1 * sp2 - sp1 * cp2 * cdl);
        const r = ((R * k) / zoom) * rr;
        return [cx + Math.sin(th) * r, cy - Math.cos(th) * r];
      },
      inv(x, y) {                                   // pixel → lat/lon (null outside)
        const dx = x - cx, dy = cy - y, rho = Math.hypot(dx, dy);
        if (rho > rr) return null;
        if (rho < 1e-6) return { lat: c.lat, lon: c.lon };
        const k = (rho / rr) * (zoom / R), sk = Math.sin(k), ck = Math.cos(k);
        const lat = deg(Math.asin(ck * sp1 + (dy * sk * cp1) / rho));
        let lon = c.lon + deg(Math.atan2(dx * sk, rho * cp1 * ck - dy * sp1 * sk));
        lon = ((lon + 540) % 360) - 180;
        return { lat, lon };
      },
    };
  }

  // ---- layers --------------------------------------------------------------------------
  function polyline(g, v, line, close) {
    let pen = false, prev = null;
    g.beginPath();
    for (const [la, lo] of line) {
      const p = v.P(la / 100, lo / 100);
      if (prev && Math.hypot(p[0] - prev[0], p[1] - prev[1]) > v.rr * 0.5) { if (close) return false; pen = false; }
      if (pen) g.lineTo(p[0], p[1]); else g.moveTo(p[0], p[1]);
      pen = true; prev = p;
    }
    if (close) g.closePath();
    return true;
  }
  function drawBase(v) {
    const key = [v.size, v.zoom.toFixed(0), v.c.lat.toFixed(3), v.c.lon.toFixed(3), opt.borders, opt.prefixes, devicePixelRatio].join('|');
    if (key === baseKey) return base;
    const dpr = devicePixelRatio || 1, cv = document.createElement('canvas');
    cv.width = cv.height = v.size * dpr;
    const g = cv.getContext('2d');
    g.scale(dpr, dpr);
    g.save();
    g.beginPath(); g.arc(v.cx, v.cy, v.rr, 0, Math.PI * 2); g.fillStyle = SkTheme.c('--map-sea'); g.fill(); g.clip();
    if (typeof LAND_OUTLINES !== 'undefined') {
      g.fillStyle = SkTheme.c('--map-land'); g.strokeStyle = SkTheme.c('--map-border'); g.lineWidth = 0.7;
      for (const line of LAND_OUTLINES) {
        if (line.length < 3 || line[0][0] < -6000) continue;     // Antarctica wraps the rim
        if (polyline(g, v, line, true)) { g.fill(); g.stroke(); }
      }
    }
    if (opt.borders && typeof COUNTRY_BORDERS !== 'undefined') {
      g.strokeStyle = SkTheme.a('--text-3', 0.32); g.lineWidth = 0.6;
      for (const line of COUNTRY_BORDERS) { polyline(g, v, line, false); g.stroke(); }
    }
    // range rings with their distance, bearing spokes every 30°
    const ring = v.zoom <= 2500 ? 500 : v.zoom <= 5000 ? 1000 : v.zoom <= 10000 ? 2000 : 5000;
    g.strokeStyle = SkTheme.a('--text-3', 0.16); g.fillStyle = SkTheme.c('--text-3'); g.font = SkTheme.font(12); g.lineWidth = 1;
    for (let km = ring; km < v.zoom; km += ring) {
      const r = (km / v.zoom) * v.rr;
      g.beginPath(); g.arc(v.cx, v.cy, r, 0, Math.PI * 2); g.stroke();
      g.fillText(`${km >= 1000 ? `${km / 1000}k` : km} km`, v.cx + 3, v.cy - r - 3);
    }
    for (let a = 0; a < 360; a += 30) {
      g.beginPath(); g.moveTo(v.cx, v.cy); g.lineTo(v.cx + Math.sin(rad(a)) * v.rr, v.cy - Math.cos(rad(a)) * v.rr); g.stroke();
    }
    if (opt.prefixes && typeof DXCC_PREFIX_LABELS !== 'undefined') {
      // a small map, smaller and fewer (2026-12-22, Dan: "na malé mapě zmenši prefixy … jsou moc výrazné"):
      // the size by the square root of the diameter, the count by the area, fainter — 800 px and over as before
      const k = Math.min(1, v.size / 800);
      const fs = Math.max(8, Math.round((v.zoom <= 3500 ? 12 : v.zoom <= 8000 ? 11 : 10) * Math.sqrt(k) * 2) / 2);
      const max = Math.max(8, Math.round((v.zoom <= 3500 ? 82 : v.zoom <= 8000 ? 68 : v.zoom <= 14000 ? 34 : 22) * k * k));
      const fade = 0.75 + 0.25 * k;
      const cand = DXCC_PREFIX_LABELS.map((r) => ({ p: v.P(r[0] / 100, r[1] / 100), t: r[2], a: r[3] }));
      if (v.zoom <= 8000 && typeof STATE_ABBR_LABELS !== 'undefined') {
        for (const r of STATE_ABBR_LABELS) cand.push({ p: v.P(r[0] / 100, r[1] / 100), t: r[2], a: r[3] * 40, st: true });
      }
      cand.sort((a, b) => b.a - a.a);
      g.font = SkTheme.font(fs, true); g.textAlign = 'center'; g.textBaseline = 'middle';
      const placed = [];
      for (const c of cand) {
        if (placed.length >= max) break;
        const w = g.measureText(c.t).width + 8, h = fs + 4, b = [c.p[0] - w / 2, c.p[1] - h / 2, c.p[0] + w / 2, c.p[1] + h / 2];
        if (Math.hypot(c.p[0] - v.cx, c.p[1] - v.cy) > v.rr - 8) continue;
        if (placed.some((o) => b[0] < o[2] && b[2] > o[0] && b[1] < o[3] && b[3] > o[1])) continue;
        placed.push(b);
        g.fillStyle = SkTheme.a('--text-2', ((c.st ? 0.38 : 0.55) * fade).toFixed(3));
        g.fillText(c.t, c.p[0], c.p[1]);
      }
      g.textAlign = 'start'; g.textBaseline = 'alphabetic';
    }
    g.restore();
    g.strokeStyle = SkTheme.c('--map-border'); g.lineWidth = 1.5; g.beginPath(); g.arc(v.cx, v.cy, v.rr, 0, Math.PI * 2); g.stroke();
    // compass letters at the rim
    g.fillStyle = SkTheme.c('--text-3'); g.font = SkTheme.font(12, true); g.textAlign = 'center'; g.textBaseline = 'middle';
    [['N', 0], ['E', 90], ['S', 180], ['W', 270]].forEach(([t, a]) => g.fillText(t, v.cx + Math.sin(rad(a)) * (v.rr - 10), v.cy - Math.cos(rad(a)) * (v.rr - 10)));
    baseKey = key; base = cv;
    return cv;
  }
  function drawGray(v) {                            // night, shaded by the sun's altitude
    const minute = Math.floor(Date.now() / 60000);
    const key = [v.size, v.zoom.toFixed(0), v.c.lat.toFixed(3), v.c.lon.toFixed(3), minute].join('|');
    if (key === grayKey) return gray;
    const cv = document.createElement('canvas'); cv.width = cv.height = v.size;
    const g = cv.getContext('2d'), s = subsolar(minute * 60), step = 4;
    for (let y = 0; y < v.size; y += step) {
      for (let x = 0; x < v.size; x += step) {
        const q = v.inv(x + step / 2, y + step / 2);
        if (!q) continue;
        const alt = sunAlt(q.lat, q.lon, s);
        if (alt >= 1) continue;
        g.fillStyle = SkTheme.a('--well', (alt <= -5 ? 0.5 : 0.5 * (1 - alt) / 6).toFixed(3));
        g.fillRect(x, y, step, step);
      }
    }
    const sp = geo(v.c, s.lat, s.lon);
    if (sp.km < v.zoom) {                            // the subsolar point
      const p = v.P(s.lat, s.lon);
      g.fillStyle = SkTheme.c('--watch'); g.beginPath(); g.arc(p[0], p[1], 5, 0, 7); g.fill();
    }
    grayKey = key; gray = cv;
    return cv;
  }

  // ---- the visitor ------------------------------------------------------------------------
  // A visitor signed in from another country is marked on the map — a star at
  // their call's DXCC, its call beside it — and AUTO zooms out to keep it on.
  // Not for a call of the station's own DXCC (or the centre's, without a call).
  function visitorAt() {
    if (!visitorCall) return null;
    const w = locate(visitorCall);
    if (!w) return null;
    const mine = homeCall && locate(homeCall);
    if (mine ? mine.name === w.name : (() => { const c = centerLL(); return Math.abs(c.lat - w.lat) < 0.01 && Math.abs(c.lon - w.lon) < 0.01; })()) return null;
    return w;
  }
  function star(g, x, y, r) {
    g.beginPath();
    for (let k = 0; k < 10; k++) {
      const a = -Math.PI / 2 + (k * Math.PI) / 5, rr = k % 2 ? r * 0.45 : r;
      g.lineTo(x + rr * Math.cos(a), y + rr * Math.sin(a));
    }
    g.closePath();
  }
  // where the star and its call go (their box keeps the spots' labels off), or null
  function placeVisitor(g, v, boxes) {
    const w = visitorAt();
    if (!w) return null;
    const d = geo(v.c, w.lat, w.lon);
    if (d.km > v.zoom) return null;                  // off the map (a zoom by hand)
    const [x, y] = v.P(w.lat, w.lon);
    g.font = SkTheme.font(14, true);
    const tw = g.measureText(visitorCall).width;
    const lx = x + 15 + tw > v.size - 4 ? x - 15 - tw : x + 15;
    boxes.push([Math.min(x - 12, lx), y - 12, Math.max(x + 12, lx + tw), y + 12]);
    return { x, y, lx, w, km: d.km };
  }
  function paintVisitor(g, p) {                      // on top of everything
    g.save();
    g.shadowColor = SkTheme.a('--well', 0.6); g.shadowBlur = 6;
    star(g, p.x, p.y, 11);
    g.fillStyle = SkTheme.c('--text'); g.fill();
    g.shadowBlur = 0;
    g.lineWidth = 2.5; g.strokeStyle = css('--accent') || SkTheme.c('--ok'); g.stroke();
    g.font = SkTheme.font(14, true);
    g.textAlign = 'left'; g.textBaseline = 'middle';
    g.lineWidth = 4; g.strokeStyle = SkTheme.a('--well', 0.85); g.strokeText(visitorCall, p.lx, p.y);
    g.fillStyle = SkTheme.c('--text'); g.fillText(visitorCall, p.lx, p.y);
    g.restore();
  }

  // ---- a crowd ---------------------------------------------------------------------------
  // More stations than a country has room for on the map (a contest heard by several
  // stations: Dan, 2027-01-01, "mnoho evropských stanic, které se nevejdou do Evropy"):
  // each DXCC gets as many dots as fit about its own place and no more, the rest are
  // in its number (placeCounts) and come as the map is zoomed in. Both maps lay their
  // dots here — the world's too (web-server/worldmap.js).
  //   list: the spots placed; o: { P(lat, lon) → [x, y] or null = off the map, k: px a
  //   degree of latitude, wide(lat) → how much wider than high a degree is drawn there,
  //   pitch: the widest the dots stand apart — closer and smaller where a country needs it }
  // → { dots: [{ s, x, y, r, th, n }], counts: [{ name, prefix, n, drawn, x, y, R }] }, n = its DXCC's stations
  // The dots stand on a sunflower spiral about their place. Every DXCC's strongest goes
  // first, then every one's second … — so a crowd next door never takes the only station
  // of a small country —, the marked and the watched calls before all; those, and a
  // DXCC's first, always have their dot. docs/WEB.md "A crowd on the map".
  const pitchOf = (k) => Math.min(8, Math.max(2.6, 2 + 0.85 * k));
  const mustDraw = (s) => (s.hi ? 2 : 0) + (s.watch ? 1 : 0);
  const unitOf = (w) => { const a = rad(w.lat), b = rad(w.lon); return [Math.cos(a) * Math.cos(b), Math.cos(a) * Math.sin(b), Math.sin(a)]; };
  function crowd(list, o) {
    const most = Math.max(pitchOf(o.k), o.pitch || 0), least = Math.max(2.6, 0.72 * pitchOf(o.k)), apart = 1.35 * most;
    const lands = new Map(), places = new Map();
    for (const s of list) {
      const w = s.where;
      if (!w) continue;
      const id = w.prefix || `${w.lat},${w.lon}`;
      if (!lands.has(id)) lands.set(id, { id, name: w.name, prefix: w.prefix, at: (w.prefix && PFX && PFX[w.prefix]) || w, all: [], drawn: 0 });
      lands.get(id).all.push(s);
    }
    // a country's room: its own size; a small one with no other heard near it more — an island in the sea
    for (const c of lands.values()) c.u = unitOf(c.at);
    for (const c of lands.values()) {
      let dot = -1;
      for (const d of lands.values()) if (d !== c) dot = Math.max(dot, c.u[0] * d.u[0] + c.u[1] * d.u[1] + c.u[2] * d.u[2]);
      const next = deg(Math.acos(Math.min(1, dot))), own = Math.sqrt(((AREA.get(c.id) || 0) * Math.cos(rad(c.at.lat))) / Math.PI);
      c.R = Math.max(1.1 * own * o.k, Math.min(6 * most, 0.6 * next * o.k));
      c.pitch = Math.min(most, Math.max(least, c.R / Math.sqrt(c.all.length)));
      c.all.sort((a, b) => mustDraw(b) - mustDraw(a) || (!!a.worked - !!b.worked) || (b.snr ?? -99) - (a.snr ?? -99));
    }
    const placeAt = (s, c) => {
      const w = s.where, id = `${w.lat},${w.lon}`;
      if (!places.has(id)) {
        const p = o.P(w.lat, w.lon);
        // a station at its own locator stays about its square
        places.set(id, p && { id, x: p[0], y: p[1], R: w.grid ? Math.max(0.5 * o.k, 1.5 * c.pitch) : c.R, pitch: c.pitch, wide: o.wide ? o.wide(w.lat) : 1, j: 0 });
      }
      return places.get(id);
    };
    const cells = new Map(), cell = (i, j) => i * 8192 + j;
    const free = (x, y, own) => {                    // clear of the dots of every other place; those of its own are apart by the spiral
      const i = Math.floor(x / apart), j = Math.floor(y / apart);
      for (let a = i - 1; a <= i + 1; a++) {
        for (let b = j - 1; b <= j + 1; b++) for (const d of cells.get(cell(a, b)) || []) if (d.p !== own && Math.hypot(d.x - x, d.y - y) < 0.675 * (d.p.pitch + own.pitch)) return false;
      }
      return true;
    };
    const dots = [], todo = [...lands.values()].flatMap((c) => c.all.map((s, i) => ({ s, c, rank: mustDraw(s) ? -mustDraw(s) : i })));
    todo.sort((a, b) => a.rank - b.rank || (b.s.snr ?? -99) - (a.s.snr ?? -99));
    for (const { s, c, rank } of todo) {
      const p = placeAt(s, c), must = rank <= 0;
      if (!p) { c.off = (c.off || 0) + 1; continue; }
      let at = null;
      for (let r = p.pitch * Math.sqrt(p.j); !at && r <= p.R * p.wide; r = p.pitch * Math.sqrt(p.j)) {
        const th = p.j++ * 2.39996, dx = r * Math.cos(th), dy = r * Math.sin(th);          // the golden angle
        if (Math.hypot(dx / p.wide, dy) <= p.R && free(p.x + dx, p.y + dy, p)) at = { x: p.x + dx, y: p.y + dy, th };
      }
      if (!at && !must) continue;
      if (!at) { const th = p.j++ * 2.39996; at = { x: p.x + p.pitch * Math.cos(th), y: p.y + p.pitch * Math.sin(th), th }; }
      const d = { s, ...at, p, r: (2.5 + Math.max(0, s.snr || 0) / 12) * Math.min(1, Math.max(0.5, p.pitch / 7)), n: c.all.length, c }, k = cell(Math.floor(d.x / apart), Math.floor(d.y / apart));
      if (!cells.has(k)) cells.set(k, []);
      cells.get(k).push(d);
      dots.push(d);
      c.drawn++;
    }
    const counts = [];
    for (const c of lands.values()) {
      const n = c.all.length - (c.off || 0), p = c.drawn < n && o.P(c.at.lat, c.at.lon);
      if (p) counts.push(c.count = { name: c.name, prefix: c.prefix || c.name, n, drawn: c.drawn, x: p[0], y: p[1], R: c.R });
    }
    return { dots, counts: counts.sort((a, b) => (b.n - b.drawn) - (a.n - a.drawn)) };
  }
  // The numbers of the countries that have more stations than dots ("DL 75": all of them),
  // the most left out first: each in the nearest free place outwards from the crowd — on its
  // country's side of it —, a leader to its country. inside(box): on the map, k: px a degree.
  // Never further than 26° of the map (56 px on a small one, 130 on any), nor nearer to the
  // stations of another part of the world than to its own country: "PA 66" stood over North
  // America (Dan, 2027-01-01). At most ten, and none for a few left out beside hundreds:
  // those, and one with no room near it, are in the tip of their dots.
  const TRY = [];                                    // where a number may stand: [px from its country, angle from outwards], the best first
  for (let d = 12; d <= 130; d += 4) for (let a = -180; a < 180; a += 12) TRY.push([d, rad(a)]);
  TRY.sort((a, b) => a[0] + 16 * Math.abs(a[1]) - b[0] - 16 * Math.abs(b[1]));
  const gap = (b, x, y) => Math.hypot(Math.max(b[0] - x, 0, x - b[2]), Math.max(b[1] - y, 0, y - b[3]));
  function placeCounts(g, counts, dots, boxes, leaders, inside, k) {
    const out = [], h = 16, left = counts.reduce((a, c) => a + c.n - c.drawn, 0);
    if (!counts.length) return out;
    const sum = counts.reduce((a, c) => a + c.n, 0), mx = counts.reduce((a, c) => a + c.x * c.n, 0) / sum, my = counts.reduce((a, c) => a + c.y * c.n, 0) / sum;
    const hit = (b) => boxes.some((q) => b[0] < q[2] && b[2] > q[0] && b[1] < q[3] && b[3] > q[1]) ||
      dots.some((m) => b[0] < m.x + m.r && b[2] > m.x - m.r && b[1] < m.y + m.r && b[3] > m.y - m.r);
    for (const c of counts.slice(0, 10)) {
      if (c.n - c.drawn < 0.03 * left) break;
      g.font = SkTheme.font(12);
      const wp = g.measureText(`${c.prefix} `).width;
      g.font = SkTheme.font(12, true);
      const w = wp + g.measureText(String(c.n)).width + 8, away = Math.hypot(c.x - mx, c.y - my), phi = away < 2 ? -Math.PI / 2 : Math.atan2(c.y - my, c.x - mx);
      const reach = Math.min(130, Math.max(56, 26 * k, c.R + 20)), side = away < 6 ? 4 : 1.95;
      const other = dots.filter((m) => m.c.count !== c && Math.hypot(m.x - c.x, m.y - c.y) > 1.5 * reach);
      let box = null, line = null;
      for (const [d, f] of TRY) {
        if (d > reach || Math.abs(f) > side) continue;
        const a = phi + f, ux = Math.cos(a), uy = Math.sin(a), ax = c.x + ux * d, ay = c.y + uy * d;
        const x = ux < -0.2 ? ax - w : ux > 0.2 ? ax : ax - w / 2, y = Math.abs(ux) > 0.2 ? ay - h / 2 : uy < 0 ? ay - h : ay, b = [x, y, x + w, y + h];
        if (!inside(b) || hit(b) || leaders.some(([p, q]) => cross(p, q, [c.x, c.y], [ax, ay]) || segBox(p, q, b))) continue;
        if (other.some((m) => gap(b, m.x, m.y) < gap(b, c.x, c.y))) continue;
        box = b; line = [[c.x, c.y], [ax, ay]];
        break;
      }
      if (!box) continue;
      leaders.push(line); boxes.push([box[0] - 3, box[1] - 2, box[2] + 3, box[3] + 2]);
      out.push({ ...c, box, line, wp });
    }
    return out;
  }
  function drawCounts(g, list) {
    g.textBaseline = 'middle';
    for (const c of list) {
      g.strokeStyle = SkTheme.a('--text', 0.55); g.lineWidth = 1;
      g.beginPath(); g.moveTo(...c.line[0]); g.lineTo(...c.line[1]); g.stroke();
    }
    for (const c of list) {
      const [x, y, x2, y2] = c.box;
      g.fillStyle = SkTheme.a('--layer-3', 0.92); g.fillRect(x, y, x2 - x, y2 - y);
      g.font = SkTheme.font(12); g.fillStyle = SkTheme.c('--text-2'); g.fillText(c.prefix, x + 4, (y + y2) / 2 + 0.5);
      g.font = SkTheme.font(12, true); g.fillStyle = SkTheme.c('--text'); g.fillText(String(c.n), x + 4 + c.wp, (y + y2) / 2 + 0.5);
    }
    g.textBaseline = 'alphabetic';
  }
  const SOME = 'drawn on this part of the map, of all: a country gets as many dots as it has room for, the strongest stations first — a number beside it says how many it has. Zoom in for more; the DX cluster lists them all';
  const countAt = (list, x, y) => (list || []).find((c) => x >= c.box[0] && x <= c.box[2] && y >= c.box[1] && y <= c.box[3]) || null;
  const countText = (c) => `<span class="spot"><b>${esc(c.prefix)}</b> ${esc(c.name)} · <b>${c.n}</b> stations, room for <b>${c.drawn}</b> of them here: zoom in for more</span>`;

  // ---- drawing ---------------------------------------------------------------------------
  const ZOOM_STEPS = [2000, 2500, 3000, 3500, 4000, 5000, 6000, 7000, 8000, 10000, 12000, 14000, 16000, 18000, 20000];
  function autoZoom() {
    const c = centerLL();
    const vis = visitorAt();
    const far = Math.max(0, ...spots.filter((s) => s.where).map((s) => geo(c, s.where.lat, s.where.lon).km),
                         vis ? geo(c, vis.lat, vis.lon).km : 0);
    const want = far * 1.1 + 200;                   // the farthest dot and its call inside the rim
    return ZOOM_STEPS.find((z) => z >= want) || 20000;
  }
  // ---- the labels -------------------------------------------------------------------------
  // Each call (with SNR its SNR in dB; SNR without calls: the number alone)
  // beside its dot when there is room, on the side away from the centre first.
  // Else it moves out along the line from the map's centre through its dot —
  // the leaders fan out from the centre like the spots' own lines — tried a
  // little to either side of it and further out step by step. A place is free
  // when the label is clear of the labels and leaders placed, of the dots and
  // of the rim, and its straight leader crosses no other leader and no label
  // (it may pass over a dot of a crowded country). Without dots a label
  // sits at the end of its line. The marked station goes first, then the strongest. A label
  // with no free place is left out (its dot and hover stay).
  const OUT = [16, 28, 42, 58, 76, 96, 120, 150, 185, 225];
  const WATCH = SkTheme.c('--watch');                         // a watched call (the DX cluster's Watch calls)
  const WORKED = SkTheme.c('--text-off');                        // already in the application's log on this band (linkmap.js)
  const colorOf = (s) => (s.worked ? WORKED : bandColor(s.band));
  const FAN = [0, 10, -10, 20, -20, 32, -32, 45, -45, 60, -60, 75, -75, 90, -90].map((d) => (d * Math.PI) / 180);
  function cross(p, q, r, t) {                     // segments pq and rt properly intersect
    const o = (a, b, c) => Math.sign((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]));
    return o(p, q, r) * o(p, q, t) < 0 && o(r, t, p) * o(r, t, q) < 0;
  }
  function segBox(p, q, b) {                       // segment pq touches box b
    const inside = (x) => x[0] >= b[0] && x[0] <= b[2] && x[1] >= b[1] && x[1] <= b[3];
    if (inside(p) || inside(q)) return true;
    const c = [[b[0], b[1]], [b[2], b[1]], [b[2], b[3]], [b[0], b[3]]];
    return c.some((x, i) => cross(p, q, x, c[(i + 1) % 4]));
  }
  // first: the marked and the watched calls alone, before the countries' numbers; then the others
  function placeLabels(g, marks, boxes, leaders, first) {
    const hit = (b, own) => boxes.some((o) => b[0] < o[2] && b[2] > o[0] && b[1] < o[3] && b[3] > o[1]) ||
      leaders.some(([p, q]) => segBox(p, q, b)) ||
      marks.some((m) => m !== own && b[0] < m.x + m.r && b[2] > m.x - m.r && b[1] < m.y + m.r && b[3] > m.y - m.r) ||
      [[b[0], b[1]], [b[2], b[1]], [b[0], b[3]], [b[2], b[3]]].some(([px, py]) => Math.hypot(px - view.cx, py - view.cy) > view.rr - 2);
    // (a watched call's leader may start under a QTH's diamond or its plate: the call must come out of there)
    const leaderFree = (p, q) => !leaders.some(([r, t]) => cross(p, q, r, t)) && (first || !boxes.some((o) => segBox(p, q, o)));
    // the marked station first, then the watched calls (Dxc.watched), then the strongest —
    // those of a country all of whose stations have a dot before a crowd's: the DX keep their calls
    const todo = marks.filter((m) => (first ? m.s.hi || m.s.watch : (opt.calls || opt.db) && !m.s.hi && !m.s.watch))
      .sort((a, b) => (b.s.hi - a.s.hi) || (!!b.s.watch - !!a.s.watch) || (!!a.s.worked - !!b.s.worked) || (!!a.c.count - !!b.c.count) || (b.s.snr - a.s.snr));
    for (const m of todo) {
      const s = m.s, col = s.hi ? SkTheme.c('--text') : s.worked ? WORKED : s.watch ? WATCH : bandColor(s.band);
      const call = opt.calls || s.hi || s.watch ? s.call : '';   // SNR alone: the number only
      g.font = SkTheme.font(12, true);
      const wc = call ? g.measureText(call).width : 0;
      const db = opt.db && s.snr != null ? `${call ? ' ' : ''}${Math.round(s.snr)}` : '';
      if (!call && !db) continue;
      g.font = SkTheme.font(12);
      const w = wc + (db ? g.measureText(db).width : 0) + 2, h = 13;
      const phi = Math.hypot(m.x - view.cx, m.y - view.cy) < 1 ? 0 : Math.atan2(m.y - view.cy, m.x - view.cx);
      let spot = null;
      // beside the dot: the outer side first
      for (const left of Math.cos(phi) < 0 ? [true, false] : [false, true]) {
        const bx = left ? m.x - m.r - 4 - w : m.x + m.r + 3;
        const b = [bx, m.y - h / 2 - 1, bx + w, m.y + h / 2 - 1];
        if (!hit(b, m)) { spot = { b, ay: m.y }; break; }
      }
      // out along the centre's ray through the dot, fanned a little
      // (on a crowded map not far: a country with more stations than dots near it only, its number says the rest)
      for (const rad of OUT) {
        if (spot || (!first && rad > (m.c.count ? 58 : view.counts.length ? 96 : 225))) break;
        for (const d of FAN) {
          const a = phi + d, ux = Math.cos(a), uy = Math.sin(a);
          const ax = m.x + ux * rad, ay = m.y + uy * rad, left = ux < -0.2;
          const bx = left ? ax - w : ux > 0.2 ? ax : ax - w / 2;
          const by = Math.abs(ux) > 0.2 ? ay - h / 2 - 1 : uy < 0 ? ay - h : ay;
          const b = [bx, by, bx + w, by + h];
          const p = [m.x + ux * (m.r + 1), m.y + uy * (m.r + 1)], q = [ax, ay];
          if (!hit(b, m) && leaderFree(p, q)) { spot = { b, ay: by + h / 2 + 1, leader: [p, q] }; break; }
        }
      }
      if (!spot && !s.hi && !s.watch) continue;
      if (!spot) spot = { b: [m.x + m.r + 3, m.y - 8, m.x + m.r + 3 + w, m.y + 5], ay: m.y };
      boxes.push(spot.b);
      g.globalAlpha = 1 - Math.min(1, s.age / 1800) * 0.55;
      if (spot.leader) {                                   // a straight leader, out from the centre
        const [p, q] = spot.leader;
        leaders.push(spot.leader);
        g.strokeStyle = col; g.lineWidth = 0.8;
        g.beginPath(); g.moveTo(p[0], p[1]); g.lineTo(q[0], q[1]); g.stroke();
      }
      g.fillStyle = col; g.textBaseline = 'middle';
      if (call) { g.font = SkTheme.font(12, true); g.fillText(call, spot.b[0] + 1, spot.ay); }
      if (db) { g.font = SkTheme.font(12); g.fillText(db, spot.b[0] + 1 + wc, spot.ay); }
      g.textBaseline = 'alphabetic';
      g.globalAlpha = 1;
    }
  }

  // ---- the heat map ------------------------------------------------------------------------
  // Each DXCC's weight: its spots, each counted by its SNR (0.5 at 0 dB or
  // less, 1.5 at 40 dB and more). A Gaussian round each DXCC's point — its
  // width in km grows with the zoom, so neighbours run into each other — summed
  // on a coarse grid, on a log scale (a DXCC of one spot still shows beside
  // a crowd of hundreds): blue, green, yellow, red, see-through so the map
  // stays readable under it.
  const HEAT_RAMP = [[0, [43, 108, 255]], [0.35, [24, 190, 200]], [0.55, [60, 200, 90]],
                     [0.75, [235, 215, 50]], [1, [255, 70, 50]]];
  function heatColor(t) {
    let i = 1;
    while (i < HEAT_RAMP.length - 1 && t > HEAT_RAMP[i][0]) i++;
    const [t0, a] = HEAT_RAMP[i - 1], [t1, b] = HEAT_RAMP[i], f = Math.max(0, Math.min(1, (t - t0) / (t1 - t0)));
    return a.map((v, k) => Math.round(v + (b[k] - v) * f));
  }
  const unit = (lat, lon) => [Math.cos(rad(lat)) * Math.cos(rad(lon)), Math.cos(rad(lat)) * Math.sin(rad(lon)), Math.sin(rad(lat))];
  function heatGroups() {
    const by = new Map();
    for (const s of spots) {
      if (!s.where) continue;
      const k = `${s.where.lat},${s.where.lon}`;
      if (!by.has(k)) by.set(k, { lat: s.where.lat, lon: s.where.lon, name: s.where.name, prefix: s.where.prefix, n: 0, w: 0, snr: 0 });
      const d = by.get(k), snr = Number(s.snr) || 0;
      d.n += 1; d.snr += snr; d.w += 0.5 + Math.max(0, Math.min(40, snr)) / 40;
    }
    return [...by.values()].map((d) => ({ ...d, snr: d.snr / d.n, u: unit(d.lat, d.lon) }));
  }
  function drawHeat(g, v) {
    const groups = heatGroups();
    view.heat = groups.map((d) => { const [x, y] = v.P(d.lat, d.lon); return { ...d, x, y }; });
    if (!groups.length) return;
    const sigma = Math.max(250, v.zoom * 0.05) / R;             // radians on the sphere
    const k2 = 1 / (2 * sigma * sigma), cut = Math.cos(Math.min(Math.PI, 4 * sigma));
    const step = Math.max(3, Math.round(v.size / 220)), n = Math.ceil(v.size / step);
    const H = new Float32Array(n * n);
    let max = 0;
    for (let j = 0; j < n; j++) {
      for (let i = 0; i < n; i++) {
        const q = v.inv((i + 0.5) * step, (j + 0.5) * step);
        if (!q) continue;
        const [x, y, z] = unit(q.lat, q.lon);
        let h = 0;
        for (const d of groups) {
          const dot = x * d.u[0] + y * d.u[1] + z * d.u[2];
          if (dot < cut) continue;
          h += d.w * Math.exp(-(2 - 2 * dot) * k2);          // chord² ≈ angle² near the point
        }
        H[j * n + i] = h;
        if (h > max) max = h;
      }
    }
    if (!(max > 0)) return;
    const c = document.createElement('canvas');
    c.width = c.height = n;
    const cg = c.getContext('2d'), img = cg.createImageData(n, n), lm = Math.log1p(max);
    for (let p = 0; p < n * n; p++) {
      const t = Math.log1p(H[p]) / lm;
      if (t < 0.02) continue;
      const [r, gg, b] = heatColor(t);
      img.data.set([r, gg, b, Math.round(255 * Math.min(0.62, 0.18 + 0.5 * t) * Math.min(1, t / 0.08))], p * 4);
    }
    cg.putImageData(img, 0, 0);
    g.save();
    g.imageSmoothingEnabled = true;
    g.drawImage(c, 0, 0, n * step, n * step);
    g.restore();
  }

  // ---- the VOACAP layer ------------------------------------------------------------------
  // Each DXCC's predicted reliability (REL %) at its point; between the points
  // a Gaussian-weighted mean (not a sum: REL is no count), fading out where no
  // point is near — the map's heat colours, under 8 % nothing (faded in to 18 %).
  function voaBand() {
    const bs = Voacap.bands();
    if (opt.voaBand && bs.includes(opt.voaBand)) return opt.voaBand;
    // the band with the most spots on the map now, else 20 m
    const n = new Map();
    for (const s of spots) { const b = Voacap.bandOf(s.band); if (b) n.set(b, (n.get(b) || 0) + 1); }
    let best = '', most = 0;
    for (const [b, k] of n) if (k > most) { best = b; most = k; }
    return best || (bs.includes('20m') ? '20m' : bs[0] || '');
  }
  const voaHour = () => (opt.voaHour == null ? new Date().getUTCHours() : opt.voaHour);
  function drawVoacap(g, v, band, hour) {
    const d = Voacap.layer(band, hour, () => draw());
    view.voa = d ? d.pts.map(([p, lat, lon, rel, snr, muf]) => { const [x, y] = v.P(lat, lon); return { p, lat, lon, rel, snr, muf, x, y }; }) : [];
    if (!d || !d.pts.length) return d;
    const pts = d.pts.map(([, lat, lon, rel]) => ({ rel, u: unit(lat, lon) }));
    const sigma = Math.max(350, v.zoom * 0.04) / R;
    const k2 = 1 / (2 * sigma * sigma), cut = Math.cos(Math.min(Math.PI, 3.5 * sigma));
    const step = Math.max(3, Math.round(v.size / 220)), n = Math.ceil(v.size / step);
    const c = document.createElement('canvas');
    c.width = c.height = n;
    const cg = c.getContext('2d'), img = cg.createImageData(n, n);
    for (let j = 0; j < n; j++) {
      for (let i = 0; i < n; i++) {
        const q = v.inv((i + 0.5) * step, (j + 0.5) * step);
        if (!q) continue;
        const [x, y, z] = unit(q.lat, q.lon);
        let sw = 0, sr = 0;
        for (const o of pts) {
          const dot = x * o.u[0] + y * o.u[1] + z * o.u[2];
          if (dot < cut) continue;
          const w = Math.exp(-(2 - 2 * dot) * k2);
          sw += w; sr += w * o.rel;
        }
        if (sw < 0.02) continue;
        const rel = sr / sw;
        if (rel < 8) continue;
        const t = rel / 100, [r, gg, b] = heatColor(t);
        const fade = Math.min(1, sw / 0.5) * Math.min(1, (rel - 8) / 10);
        img.data.set([r, gg, b, Math.round(255 * Math.min(0.62, 0.2 + 0.45 * t) * fade)], (j * n + i) * 4);
      }
    }
    cg.putImageData(img, 0, 0);
    g.save();
    g.imageSmoothingEnabled = true;
    g.drawImage(c, 0, 0, n * step, n * step);
    g.restore();
    return d;
  }
  // the VOACAP bar: the band, the hour (now or chosen), the scale
  function voaBar() {
    const bar = el.querySelector('.map-voa'), show = voaOn();
    bar.hidden = !show;
    el.querySelector('[data-o=voacap]').hidden = !opt.voacap && (typeof Voacap === 'undefined' || !Voacap.on());
    if (!show) return;
    const sel = bar.querySelector('[data-v=band]'), bs = Voacap.bands(), b = voaBand();
    if (sel.dataset.list !== bs.join()) {
      sel.innerHTML = bs.map((x) => `<option value="${x}">${x}</option>`).join('');
      sel.dataset.list = bs.join();
    }
    sel.value = b;
    const h = voaHour(), rng = bar.querySelector('[data-v=hour]');
    if (document.activeElement !== rng) rng.value = h;
    bar.querySelector('[data-v=hl]').textContent = `${String(h).padStart(2, '0')} UTC`;
    bar.querySelector('[data-v=now]').classList.toggle('on', opt.voaHour == null);
    const ch = Voacap.choice();
    for (const x of bar.querySelectorAll('button[data-k]')) x.classList.toggle('on', ch[x.dataset.k] === x.dataset.v);
  }

  // ---- the NCDXF beacons ------------------------------------------------------------------
  // The eighteen beacons where they stand (Dan, 2027-01-02): a mast, filled where its last
  // turn was heard, an outline where it was heard within the hour but not then, small and
  // faint where it was not; in the colour of the band that carries it best (or of the one
  // picked). Every ten seconds the schedule moves on: on each band measured the beacon whose
  // turn it is gets a ring in that band's colour and its call. They lie on a canvas of their
  // own over the map, so a turn redraws nothing else. Data: ncdxf.js (SkMap.beacons).
  const BCN = ['20m', '17m', '15m', '12m', '10m'];   // the schedule's order
  let bcn = null, bcnT = 0;
  const bcnSlot = () => Math.floor((Date.now() + (bcn.off || 0)) / 10000);
  const bcnBands = () => { const l = bcn.bands.map((b) => b.band); return l.includes(opt.bcn) ? [opt.bcn] : l; };
  const db1 = (v) => `${v > 0 ? '+' : v < 0 ? '−' : ''}${Math.abs(Math.round(v))} dB`;
  // how it came on the bands looked at: best = the band, st = 2 its last turn there, 1 within the hour, 0 not
  function bcnHow(b) {
    let best = null;
    for (const k of bcnBands()) {
      const s = b.on[k];
      if (!s || s.snr == null) continue;
      const x = { k, s, st: s.st === 'h' ? 2 : 1 };
      if (!best || x.st > best.st || (x.st === best.st && s.snr > best.s.snr)) best = x;
    }
    return best || { k: '', s: null, st: 0 };
  }
  // the bands whose turn is this beacon's now (the list stands in the schedule's order)
  const bcnNow = (i, slot) => bcnBands().filter((k) => (((slot - BCN.indexOf(k)) % 18) + 18) % 18 === i);
  // where they go on this view; their marks and, where there is room, the calls of those heard keep the rest off
  function placeBeacons(v, boxes) {
    v.bcn = [];
    if (!bcn || !opt.ncdxf || bcn.beacons.length !== 18) return;
    bcn.beacons.forEach((b, i) => {
      const how = bcnHow(b);
      if (geo(v.c, b.lat, b.lon).km > v.zoom || (opt.bcn === 'heard' && !how.st)) return;
      const [x, y] = v.P(b.lat, b.lon);
      v.bcn.push({ b, i, x, y, ...how });
      boxes.push([x - 7, y - 8, x + 7, y + 6]);
    });
  }
  function nameBeacons(g, v, boxes) {                // the spots' labels are placed: what is left
    g.font = SkTheme.font(12, true);
    for (const m of v.bcn) {
      const w = g.measureText(m.b.call).width, own = [m.x - 7, m.y - 8, m.x + 7, m.y + 6];
      const free = (b) => Math.hypot(Math.max(Math.abs(b[0] - v.cx), Math.abs(b[2] - v.cx)), Math.max(Math.abs(b[1] - v.cy), Math.abs(b[3] - v.cy))) < v.rr &&
        !boxes.some((o) => (o[0] !== own[0] || o[1] !== own[1]) && b[0] < o[2] && b[2] > o[0] && b[1] < o[3] && b[3] > o[1]);
      const at = [[m.x + 9, m.y], [m.x - 9 - w, m.y], [m.x - w / 2, m.y + 13], [m.x - w / 2, m.y - 15]].map(([x, y]) => [x, y - 7, x + w, y + 6]);
      const b = at.find(free);
      m.name = b || at[m.x + 9 + w > v.size - 4 ? 1 : 0];   // for its turn: over whatever is there
      m.room = !!b && m.st > 0 && (opt.calls || opt.bcn);
      if (m.room) boxes.push(b);
    }
  }
  function mast(g, x, y, r) { g.beginPath(); g.moveTo(x, y - r); g.lineTo(x + r * 0.9, y + r * 0.7); g.lineTo(x - r * 0.9, y + r * 0.7); g.closePath(); }
  function drawBeacons() {
    clearTimeout(bcnT);
    const cv = el && el.querySelector('.map-bcn');
    if (!cv || !view) return;
    const dpr = devicePixelRatio || 1, px = view.size * dpr;
    if (cv.width !== px) { cv.width = cv.height = px; cv.style.width = cv.style.height = `${view.size}px`; }
    const g = cv.getContext('2d');
    g.setTransform(1, 0, 0, 1, 0, 0);
    g.clearRect(0, 0, px, px);
    if (!view.bcn || !view.bcn.length) return;
    g.scale(dpr, dpr);
    const slot = bcnSlot();
    g.lineJoin = 'round';
    for (const pass of [0, 1]) for (const m of view.bcn) {
      const turn = bcnNow(m.i, slot);
      if (!!turn.length !== !!pass) continue;        // those whose turn it is over the others
      const col = m.st ? bandColor(m.k) : SkTheme.c('--text-3'), r = m.st ? 6.5 : 4.5;
      if (m.st || pass) { mast(g, m.x, m.y, r + 1.5); g.fillStyle = SkTheme.a('--well', 0.75); g.fill(); }
      mast(g, m.x, m.y, r);
      if (m.st === 2) { g.fillStyle = col; g.fill(); }
      g.globalAlpha = m.st || pass ? 1 : 0.6;
      g.strokeStyle = m.st === 2 ? SkTheme.c('--text') : col; g.lineWidth = m.st ? 1.5 : 1; g.stroke();
      g.globalAlpha = 1;
      turn.forEach((k, q) => { g.strokeStyle = bandColor(k); g.lineWidth = 2; g.beginPath(); g.arc(m.x, m.y, 11 + 3.5 * q, 0, 7); g.stroke(); });
      if (!m.name || !(m.room || pass)) continue;
      g.font = SkTheme.font(12, true); g.textAlign = 'left'; g.textBaseline = 'middle';
      g.lineWidth = 3; g.strokeStyle = SkTheme.a('--well', 0.85); g.strokeText(m.b.call, m.name[0], m.name[1] + 7);
      g.fillStyle = pass ? SkTheme.c('--text') : col; g.fillText(m.b.call, m.name[0], m.name[1] + 7);
    }
    bcnT = setTimeout(() => { if (!document.hidden) drawBeacons(); else bcnT = setTimeout(drawBeacons, 10000); }, 10000 - ((Date.now() + (bcn.off || 0)) % 10000) + 30);
  }
  const bcnAt = (x, y) => (view && view.bcn || []).reduce((a, m) => { const q = Math.hypot(m.x - x, m.y - y); return q < 10 && (!a || q < a.q) ? { m, q } : a; }, null);
  const WATT = ['100 W', '10 W', '1 W', '0.1 W'];
  function bcnText(m) {
    const now = (Date.now() + (bcn.off || 0)) / 1000, turn = bcnNow(m.i, Math.floor(now / 10));
    const on = bcn.bands.map(({ band: k }) => {
      const s = m.b.on[k], col = `<b style="color:${bandColor(k)}">${esc(k)}</b> `;
      if (!s) return `${col}not measured yet`;
      if (s.snr == null) return `${col}not heard`;
      const min = Math.round((now - s.heard) / 60), w = (s.w || []).map((v, q) => `${WATT[q]} ${db1(v).replace(' dB', '')}`).join(', ');
      return `${col}<b>${w ? `${w} dB` : db1(s.snr)}</b>${s.st === 'h' ? '' : ` ${min} min ago`}`;
    });
    return `<span class="spot"><b>${esc(m.b.call)}</b> NCDXF beacon · ${esc(m.b.place)}${m.b.km == null ? '' : ` · ${fmtKm(m.b.km)} ${m.b.az}° <span class="arr" style="transform:rotate(${m.b.az}deg)">↑</span>`}${turn.length ? ` · sends now on ${turn.join(', ')}` : ''}</span>` +
      on.map((t) => `<span class="spot">${t}</span>`).join('') + (m.b.off ? '<span class="spot">off the air by NCDXF\'s list</span>' : '');
  }
  function beacons(d) {                              // null: none measured — no layer
    bcn = d;
    if (!el) return;
    bcnUi();
    if (view) draw();
  }
  function bcnUi() {
    const b = el.querySelector('[data-o=ncdxf]'), sel = el.querySelector('.map-bcn-sel');
    if (!b) return;
    b.hidden = !bcn;
    sel.hidden = !bcn || !opt.ncdxf;
    if (!bcn) return;
    const keys = bcn.bands.map((x) => x.band).join();
    if (sel.dataset.k !== keys) {
      sel.dataset.k = keys;
      sel.innerHTML = '<option value="">all beacons</option><option value="heard">heard only</option>' + bcn.bands.map((x) => `<option value="${esc(x.band)}">on ${esc(x.band)}</option>`).join('');
    }
    sel.value = opt.bcn || '';
    if (sel.selectedIndex < 0) sel.value = '';
  }

  function middle(g) {                               // the centre: the station, or the viewer's own place
    g.beginPath(); g.arc(view.cx, view.cy, 4, 0, 7);
    if (!over) { g.fillStyle = SkTheme.c('--ok'); g.fill(); return; }
    g.fillStyle = SkTheme.c('--text'); g.fill();
    g.strokeStyle = SkTheme.c('--text'); g.lineWidth = 1.5; g.beginPath(); g.arc(view.cx, view.cy, 8, 0, 7); g.stroke();
  }
  function draw() {
    if (!el || (over && !el.clientWidth)) return;      // the page shows its other map
    voaBar();
    el.querySelector('.map-menu .ml').textContent = voaOn() ? ` · VOACAP ${voaBand()} ${String(voaHour()).padStart(2, '0')} UTC`
      : opt.heat ? ' · heat' : '';
    const box = el.querySelector('.map-canvas');
    const size = embed ? Math.max(120, Math.min(1600, box.clientWidth, box.clientHeight)) : Math.max(260, Math.min(1600, box.clientWidth));
    const cv = box.querySelector('canvas'), dpr = devicePixelRatio || 1;
    if (cv.width !== size * dpr) { cv.width = cv.height = size * dpr; cv.style.width = cv.style.height = `${size}px`; }
    const zoom = opt.zoom || autoZoom();
    view = makeView(size, zoom);
    const g = cv.getContext('2d');
    g.setTransform(1, 0, 0, 1, 0, 0);
    g.clearRect(0, 0, cv.width, cv.height);
    g.drawImage(drawBase(view), 0, 0);
    g.scale(dpr, dpr);
    if (opt.grayline) {
      g.save(); g.beginPath(); g.arc(view.cx, view.cy, view.rr, 0, Math.PI * 2); g.clip();
      g.drawImage(drawGray(view), 0, 0); g.restore();
    }
    g.save(); g.beginPath(); g.arc(view.cx, view.cy, view.rr, 0, Math.PI * 2); g.clip();
    const boxes = [];
    view.marks = [];
    view.bcn = [];
    view.heat = null;
    view.voa = null;
    if (voaOn()) {                                   // VOACAP: alone, as the heat map
      const band = voaBand(), hour = voaHour();
      const d = drawVoacap(g, view, band, hour);
      view.visitor = placeVisitor(g, view, boxes);
      if (view.visitor) paintVisitor(g, view.visitor);
      g.restore();
      middle(g);
      drawBeacons();
      const st = Voacap.status();
      foot(zoom, d ? `VOACAP ${band} ${String(hour).padStart(2, '0')} UTC: a CW signal's reliability from each DXCC · ${Voacap.label()} · SSN ${st.ssn} (${st.month}) · `
        : 'VOACAP: reading the prediction… · ');
      return;
    }
    if (opt.heat) {                                  // the heat map: no lines, dots or labels
      drawHeat(g, view);
      view.visitor = placeVisitor(g, view, boxes);
      if (view.visitor) paintVisitor(g, view.visitor);
      g.restore();
      middle(g);
      drawBeacons();
      foot(zoom, `heat: ${(view.heat || []).length} DXCC — stations weighted by their SNR, log scale · `);
      return;
    }
    view.visitor = placeVisitor(g, view, boxes);    // its label keeps the spots' labels off
    placeBeacons(view, boxes);
    if (over) over.under(g, view, boxes, opt.lines);
    // the spots of one DXCC share its point: fanned out about it, as many as it has room for
    const placed = spots.filter((s) => s.where);
    const { dots, counts } = crowd(placed, { P: (la, lo) => (geo(view.c, la, lo).km <= zoom * 1.05 ? view.P(la, lo) : null), k: (view.rr / zoom) * ((R * Math.PI) / 180), pitch: 8 });
    // lines and dots first (the strongest on top), the labels after them
    dots.sort((a, b) => (!!b.s.worked - !!a.s.worked) || (a.s.snr - b.s.snr));
    for (const { s, x, y, r, c } of dots) {
      const col = colorOf(s);
      g.globalAlpha = 1 - Math.min(1, s.age / 1800) * 0.65;
      if (opt.lines && !over) {
        g.strokeStyle = col; g.lineWidth = 0.6;
        g.beginPath(); g.moveTo(view.cx, view.cy); g.lineTo(x, y); g.stroke();
      }
      if (!opt.dots && !s.hi && !s.watch) {               // DOTS off: a line only (its hover and label stay)
        view.marks.push({ x, y, r: 0, s, c });
        g.globalAlpha = 1;
        continue;
      }
      if (s.nocq || s.de) {                               // heard, not calling (or a digital DE): a ring
        g.strokeStyle = col; g.lineWidth = 1.6; g.beginPath(); g.arc(x, y, Math.max(1.5, r - 0.8), 0, 7); g.stroke();
      } else { g.fillStyle = col; g.beginPath(); g.arc(x, y, r, 0, 7); g.fill(); }
      if (s.hi) { g.strokeStyle = SkTheme.c('--text'); g.lineWidth = 1.5; g.beginPath(); g.arc(x, y, r + 4, 0, 7); g.stroke(); }
      if (s.watch) { g.strokeStyle = WATCH; g.lineWidth = 2; g.beginPath(); g.arc(x, y, r + (s.hi ? 7 : 4), 0, 7); g.stroke(); }
      view.marks.push({ x, y, r, s, c });
      g.globalAlpha = 1;
    }
    const onMap = ([x1, y1, x2, y2]) => [[x1, y1], [x2, y1], [x1, y2], [x2, y2]].every(([px, py]) => Math.hypot(px - view.cx, py - view.cy) <= view.rr - 2);
    const leaders = [];
    placeLabels(g, view.marks, boxes, leaders, true);
    view.counts = placeCounts(g, counts, view.marks, boxes, leaders, onMap, (view.rr / zoom) * ((R * Math.PI) / 180));
    view.drawn = dots.length;
    placeLabels(g, view.marks, boxes, leaders, false);
    nameBeacons(g, view, boxes);
    drawCounts(g, view.counts);
    if (view.visitor) paintVisitor(g, view.visitor);
    if (over) over.draw(g);
    g.restore();
    middle(g);
    drawBeacons();
    foot(zoom, '');
  }
  function foot(zoom, note) {
    el.querySelector('[data-k=zoom]').textContent = opt.zoom ? `${fmtKm(zoom)}` : `auto · ${fmtKm(zoom)}`;
    el.querySelector('[data-o=auto]').classList.toggle('on', !opt.zoom);
    const un = spots.filter((s) => !s.where).length;
    const some = view.drawn < spots.length - un;     // not all of them have a dot here
    const n = el.querySelector('.mc-n');
    n.textContent = `${some ? `${view.drawn} of ` : ''}${spots.length} station${spots.length === 1 ? '' : 's'}`;
    n.title = some ? SOME : '';
    el.querySelector('.mc-rest').textContent = ` · ${note}${un ? `${un} unplaced · ` : ''}centre ${centerOf().what}`;
  }
  const fmtKm = (km) => `${Math.round(km).toLocaleString('en-US')} km`;

  // ---- the cursor ------------------------------------------------------------------------
  const markAt = (x, y, r) => (view && view.marks || []).reduce((b, m) => {   // the nearest one within r px
    const d = Math.hypot(m.x - x, m.y - y);
    return d < r && (!b || d < b.d) ? { m, d } : b;
  }, null);
  // in a frame: over a spot its frequency, mode and SNR beside the cursor, nothing
  // else — the mode in its own colour (the bands table's and the DX cluster's)
  function hoverSpot(e) {
    const cv = e.currentTarget, r = cv.getBoundingClientRect(), out = el.querySelector('.map-read');
    const x = e.clientX - r.left, y = e.clientY - r.top, near = markAt(x, y, 10);
    cv.style.cursor = near ? 'pointer' : '';
    out.hidden = !near;
    if (!near) return;
    const s = near.m.s;
    const mode = String(s.mode || ''), key = mode.toLowerCase().replace(/[^a-z0-9]/g, '');
    out.innerHTML = `<span>${fmtKhz(s.khz)}</span><b style="color:var(--${key}, var(--text))">${esc(mode)}</b>` +
      (s.snr == null ? '' : `<span>${Math.round(s.snr)} dB</span>`);
    const w = out.offsetWidth, h = out.offsetHeight, box = el.getBoundingClientRect();
    const px = e.clientX - box.left, py = e.clientY - box.top;
    out.style.left = `${Math.max(0, px + 14 + w > box.width ? px - 10 - w : px + 14)}px`;
    out.style.top = `${Math.max(0, py + 12 + h > box.height ? py - 8 - h : py + 12)}px`;
  }
  function hover(e) {
    if (!view) return;
    const r = e.currentTarget.getBoundingClientRect(), x = e.clientX - r.left, y = e.clientY - r.top;
    const q = view.inv(x, y), out = el.querySelector('.map-read');
    if (!q) { out.hidden = true; return; }
    const d = geo(view.c, q.lat, q.lon);
    const own = over && !view.heat ? over.hover(x, y) : '';
    const number = own ? null : countAt(view.counts, x, y);
    const bm = own || number ? null : bcnAt(x, y);
    const near = own || number || bm ? null : (view.marks || []).find((m) => Math.hypot(m.x - x, m.y - y) < 8);
    const vd = (view.voa || []).reduce((b, h) => { const dd = Math.hypot(h.x - x, h.y - y); return dd < 24 && (!b || dd < b.dd) ? { h, dd } : b; }, null);
    const vName = vd && PFX ? (PFX[vd.h.p] || {}).name || '' : '';
    const hd = (view.heat || []).reduce((b, h) => { const dd = Math.hypot(h.x - x, h.y - y); return dd < 24 && (!b || dd < b.dd) ? { h, dd } : b; }, null);
    out.hidden = false;
    const vv = view.visitor && Math.hypot(view.visitor.x - x, view.visitor.y - y) < 12 ? view.visitor : null;
    out.innerHTML = `<span>AZ <b>${Math.round(d.az)}°</b></span><span>QRB <b>${fmtKm(d.km)}</b></span><span>LOC <b>${llToLoc(q.lat, q.lon)}</b></span>` +
      (vv ? `<span class="spot">you: <b>${esc(visitorCall)}</b> · ${esc(vv.w.name)} · ${fmtKm(vv.km)}</span>` : '') +
      (vd ? `<span class="spot"><b>${esc(vd.h.p)}</b> ${esc(vName)} · REL <b>${vd.h.rel} %</b> · SNR <b>${vd.h.snr} dB</b> · MUF <b>${vd.h.muf} MHz</b> — click: its day</span>` : '') +
      (hd ? `<span class="spot"><b>${esc(hd.h.prefix || '')}</b> ${esc(hd.h.name || '')} · <b>${hd.h.n}</b> spot${hd.h.n === 1 ? '' : 's'} · mean SNR <b>${Math.round(hd.h.snr)} dB</b></span>` : '') +
      (near ? `<span class="spot" style="color:${bandColor(near.s.band)}"><b>${esc(near.s.call)}</b> ${fmtKhz(near.s.khz)} ${esc(near.s.mode)}${near.s.nocq || near.s.de ? " (not calling CQ)" : ""} ${esc(near.s.snr)} dB${near.s.where ? ` · ${esc(near.s.where.name)}` : ''}</span>${over ? over.more(near.s) : ''}${near.c && near.c.count ? countText(near.c.count) : ''}` : '') +
      (bm ? bcnText(bm.m) : '') + (number ? countText(number) : '') + own;
  }

  // ---- mounting --------------------------------------------------------------------------
  function mount(container, o) {
    el = container;
    embed = o || null;
    el.innerHTML = `
      <div class="map-tl"></div>
      <div class="map-bar">
        <button type="button" class="map-menu" aria-expanded="false" title="the map's layers: zoom, grayline, borders, DXCC, lines, dots, calls, SNR, the NCDXF beacons, heat, VOACAP"><svg
          viewBox="0 0 20 20" width="15" height="15" aria-hidden="true"><path d="M10 3l7 3.5-7 3.5-7-3.5zM3 10l7 3.5 7-3.5M3 13.5l7 3.5 7-3.5"
          fill="none" stroke="currentColor" stroke-width="1.6" stroke-linejoin="round" stroke-linecap="round"/></svg>layers<span class="ml"></span></button>
        <span class="seg">
          <button type="button" data-o="auto" title="about 2,000 km, wider as far as the farthest spot shown">auto</button>
          <button type="button" data-o="grayline">grayline</button>
          <button type="button" data-o="borders">borders</button>
          <button type="button" data-o="prefixes">DXCC</button>
          <button type="button" data-o="lines">lines</button>
          <button type="button" data-o="dots" title="a dot at each spot — off, the lines alone (a contest's crowd)">dots</button>
          <button type="button" data-o="calls">calls</button>
          <button type="button" data-o="db" title="the spot's SNR in dB — behind its call, or alone without calls">SNR</button>
          <button type="button" data-o="ncdxf" hidden title="the NCDXF / IARU beacons where they stand: a filled mast = heard in its last turn, an outline = within the hour, faint = not heard, in the colour of the band that carries it best; a ring = it sends now, on the ring's band — the schedule moves on every ten seconds. Click one for its history">NCDXF</button>
          <button type="button" data-o="heat" title="a heat map of the DXCCs: how many spots and how strong — the spots' layers and the grayline go off while it is on and come back after">heat</button>
          <button type="button" data-o="voacap" hidden title="the VOACAP prediction: how reliably a CW signal from each DXCC reaches this station on one band at one UTC hour (a median day of the month) — click a DXCC for its whole day; the spots' layers go off while it is on and come back after">VOACAP</button>
        </span>
        <select class="map-bcn-sel" hidden aria-label="which beacons" title="the beacons shown: all of them, only those heard within the hour, or as one band has them"></select>
        <span class="mut" data-k="zoom"></span>
      </div>
      <div class="map-voa" hidden>
        <select data-v="band" title="the band predicted (auto: the band with the most spots on the map)"></select>
        <button type="button" data-v="now" title="the UTC hour now, following the clock">now</button>
        <input type="range" data-v="hour" min="0" max="23" step="1" title="another UTC hour of the day">
        <span data-v="hl" class="voa-hl"></span>
        <span class="seg"><button type="button" data-k="path" data-v="sp" title="the short path: the great circle's shorter way">SP</button>
        <button type="button" data-k="path" data-v="lp" title="the long path: round the other side of the Earth">LP</button></span>
        <span class="seg"><button type="button" data-k="size" data-v="s" title="a small station and antenna (10 dB under the medium one)">small</button>
        <button type="button" data-k="size" data-v="m" title="a medium station and antenna ([voacap] power and gain)">medium</button>
        <button type="button" data-k="size" data-v="b" title="a big station and antenna (10 dB over the medium one)">big</button></span>
        <span class="voa-scale" title="the reliability: the share of the month's days the signal reaches the SNR a CW signal needs"><span class="mut">REL</span> 8 % <i></i> 100 %</span>
      </div>
      <div class="map-canvas"><canvas></canvas><canvas class="map-bcn" aria-hidden="true"></canvas><div class="map-read" hidden></div></div>
      <div class="map-foot"><span class="map-count mut"><span class="mc-n"></span><span class="mc-rest"></span></span><span class="mut">wheel over the circle: zoom · auto: 2,000 km or out to the farthest spot</span></div>`;
    const buttons = () => {
      for (const k of [...LAYERS, ...OVER]) el.querySelector(`[data-o=${k}]`).classList.toggle('on', !!opt[k]);
      bcnUi();
    };
    buttons();
    el.querySelector('.map-bcn-sel').addEventListener('change', (e) => { opt.bcn = e.target.value; save(); draw(); });
    const bar = el.querySelector('.map-bar'), menu = el.querySelector('.map-menu');
    menu.addEventListener('click', () => menuOpen(!bar.classList.contains('open')));
    document.addEventListener('click', (e) => { if (bar.classList.contains('open') && !bar.contains(e.target)) menuOpen(false); });
    document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && bar.classList.contains('open')) { menuOpen(false); menu.focus(); } });
    bar.addEventListener('click', (e) => {
      const o = e.target.dataset && e.target.dataset.o;
      if (!o) return;
      if (o === 'auto') opt.zoom = 0;
      else if (OVER.includes(o) && !opt[o] && OVER.some((k) => opt[k])) {
        OVER.forEach((k) => { opt[k] = k === o; });  // HEAT ↔ VOACAP: the layers stay off
      } else if (OVER.includes(o) && !opt[o]) {      // on: the spots' layers off, remembered
        opt.heatKeep = Object.fromEntries(HEAT_OFF.map((k) => [k, !!opt[k]]));
        HEAT_OFF.forEach((k) => { opt[k] = false; });
        opt[o] = true;
      } else if (OVER.includes(o) || (OVER.some((k) => opt[k]) && HEAT_OFF.includes(o))) {
        // off (or a layer HEAT/VOACAP hides pressed meanwhile): the layers as
        // they were — the pressed one on — and the spots back
        Object.assign(opt, opt.heatKeep || Object.fromEntries(HEAT_OFF.map((k) => [k, true])));
        delete opt.heatKeep;
        OVER.forEach((k) => { opt[k] = false; });
        if (!OVER.includes(o)) opt[o] = true;
      } else opt[o] = !opt[o];
      buttons(); save(); draw();
    });
    const vb = el.querySelector('.map-voa');
    vb.querySelector('[data-v=band]').addEventListener('change', (e) => { opt.voaBand = e.target.value; save(); draw(); });
    vb.querySelector('[data-v=hour]').addEventListener('input', (e) => { opt.voaHour = Number(e.target.value); save(); draw(); });
    vb.querySelector('[data-v=now]').addEventListener('click', () => { opt.voaHour = null; save(); draw(); });
    vb.addEventListener('click', (e) => {                // SP/LP and the size: voacap.js keeps them (the wheel's too)
      const x = e.target.closest('button[data-k]');
      if (x) { Voacap.choose(x.dataset.k, x.dataset.v); draw(); }
    });
    const cv = el.querySelector('canvas');
    cv.addEventListener('wheel', (e) => {
      // the wheel zooms inside the map's circle only; outside it the page scrolls
      const r = cv.getBoundingClientRect();
      if (!view || Math.hypot(e.clientX - r.left - view.cx, e.clientY - r.top - view.cy) > view.rr) return;
      e.preventDefault();
      const z = opt.zoom || autoZoom();
      opt.zoom = Math.min(20000, Math.max(800, z * (e.deltaY > 0 ? 1.2 : 1 / 1.2)));
      save(); draw();
    }, { passive: false });
    if (embed) {
      // the three buttons pick the spot under them; the middle one must not start the autoscroll
      const pick = (e) => {
        const r = cv.getBoundingClientRect(), near = markAt(e.clientX - r.left, e.clientY - r.top, 10);
        if (e.type === 'contextmenu') e.preventDefault();
        if (near) { e.preventDefault(); embed.pick(near.m.s, e.type === 'contextmenu' ? 2 : e.button); }
      };
      cv.addEventListener('mousedown', (e) => { if (e.button === 1) e.preventDefault(); });
      cv.addEventListener('click', pick);
      cv.addEventListener('auxclick', (e) => { if (e.button === 1) pick(e); });
      cv.addEventListener('contextmenu', pick);
      cv.addEventListener('mousemove', hoverSpot);
      cv.addEventListener('mouseleave', () => { el.querySelector('.map-read').hidden = true; });
      return;                                      // its size is the frame's: linkmap.js redraws
    }
    cv.addEventListener('mousemove', hover);
    cv.addEventListener('mouseleave', () => { el.querySelector('.map-read').hidden = true; });
    cv.addEventListener('click', (e) => {
      const r = cv.getBoundingClientRect(), x = e.clientX - r.left, y = e.clientY - r.top;
      if (over && view && !view.heat && over.click(x, y)) return;
      const bm = bcnAt(x, y);
      if (bm) { window.dispatchEvent(new CustomEvent('skmap-beacon', { detail: { call: bm.m.b.call, band: bm.m.k } })); return; }
      const near = (view && view.marks || []).find((m) => Math.hypot(m.x - x, m.y - y) < 8);
      if (near) window.dispatchEvent(new CustomEvent('skmap-spot', { detail: near.s.call }));
      // on the VOACAP layer: the nearest DXCC's day
      const vd = (view && view.voa || []).reduce((b, h) => { const dd = Math.hypot(h.x - x, h.y - y); return dd < 24 && (!b || dd < b.dd) ? { h, dd } : b; }, null);
      if (vd) Voacap.open({ prefix: vd.h.p, band: voaBand() });
    });
    addEventListener('resize', () => draw());
    addEventListener('sk-fonts', () => draw());   // theme.js: the labels in the page's font from the first look on
  }

  // A low, wide window (app.js stLayout, Dan 2026-12-22): the bar a menu in the
  // map's top right corner (the VOACAP bar inside it), the count in its bottom
  // right corner, the top left one the page's (.map-tl: the age) — so the map
  // takes the window's whole height. Returns that corner.
  let compactOn = false;
  function menuOpen(on) {
    const bar = el.querySelector('.map-bar');
    bar.classList.toggle('open', on);
    el.querySelector('.map-menu').setAttribute('aria-expanded', String(on));
  }
  function compact(on) {
    if (!el) return null;
    on = !!on;
    if (on !== compactOn) {
      compactOn = on;
      el.classList.toggle('compact', on);
      const bar = el.querySelector('.map-bar'), voa = el.querySelector('.map-voa');
      if (on) bar.append(voa); else bar.after(voa);
      menuOpen(false);
    }
    return el.querySelector('.map-tl');
  }

  // spots: [{ call, khz, mode, snr, band, age, hi }] — placed here by their DXCC;
  // station: { locator, centre, call, visitor } — the centre, and the visitor signed in (or none)
  function update(list, station) {
    if (station) {
      home = station.locator || ''; homeLL = station.centre || null;
      homeCall = station.call || ''; visitorCall = station.visitor || '';
      over = station.over || null;
      const lines = over && el.querySelector('[data-o=lines]'), why = lines ? over.lines() : '';
      if (lines) { lines.disabled = !!why; lines.title = why; lines.classList.toggle('on', opt.lines && !why); }
    }
    spots = list.map((s) => ({ ...s, where: s.where !== undefined ? s.where : place(s) }));
    draw();
  }

  // site: where the station is for a locator and a call, as the map's centre
  // (Statistics shades the night there); subsolar, sunAlt: the sun, for it
  // zoom: -1 closer, 1 wider, 0 auto (linkmap.js's buttons)
  function zoom(d) {
    opt.zoom = d ? Math.min(20000, Math.max(800, (opt.zoom || autoZoom()) * (d > 0 ? 1.4 : 1 / 1.4))) : 0;
    save(); draw();
  }
  return { beacons, beaconsOn: () => !!el && opt.ncdxf && !opt.heat && !voaOn(), mount, update, redraw: () => draw(), zoom, zoomKm: () => opt.zoom, setZoom: (km) => { opt.zoom = km; }, compact, locate, place, gridOf, geo, locToLL, llToLoc, bandColor, heatColor, center: centerLL,
           crowd, placeCounts, drawCounts, countAt, countText, someText: SOME,
           site: (loc, call) => centerFor(loc, call).ll, subsolar, sunAlt };
})();
