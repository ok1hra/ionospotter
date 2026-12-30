// aprs.js — a message the igate passed on, read for the page: whose it is,
// what it says, which services got it and where it stands there (Statistics →
// Passed on; Dan, 2026-12-27: "není jasné co se odesílá do aprs-is, a pokud je
// to třeba poloha, kde tu stanici v aprs.fi najdu"; 2026-12-28 SondeHub and
// ohfd.org too: "jejich obsah, kam se odeslaly, odkazy na data").
//
// The packets are the station's own (igate.c): SRC>TOCALL,qAO,IGATE:payload.
// The payload's first character says its kind (APRS101): a position ! = / @,
// an object ;, an item ), a status >, a message :, telemetry T#, weather _.
// Positions plain (DDMM.mmN/DDDMM.mmW) and compressed (base 91).
//
// SondeHub and ohfd.org got JSON (igate.c skim_igate_sondehub, _ohfd_spot):
// a frame that went to APRS-IS too is read from its packet, its kind from the
// JSON (a beacon with a grid is a plain position on APRS-IS).
//
// The links: aprs.fi's are the ones it documents (aprs.fi/page/linking) — the
// map on one station (?call=, timerange in seconds), a station's page (/info/);
// ohfd.org/s/CALL[-SSID] is a transmitter's page there (its Atom feed names it
// so; spots are kept 30 days); amateur.sondehub.org/CALL sends on to the map
// with that balloon alone (its last 12 hours, until more is picked there).
//
// Pure (no DOM): the gate aprs-js runs it in node.
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

const SkAprs = (() => {
  const WEEK_S = 7 * 86400;            // how far back aprs.fi's map looks for the station
  const b91 = (s) => [...s].reduce((a, c) => a * 91 + c.charCodeAt(0) - 33, 0);
  // the position a text begins with: { lat, lon, sym (table + code), rest } or null
  function position(s) {
    // plain: a blank digit is one the station left out on purpose
    let m = /^(\d\d)([0-5 ][\d ])\.([\d ]{2})([NS])(.)(\d{3})([0-5 ][\d ])\.([\d ]{2})([EW])(.)/.exec(s);
    if (m) {
      const z = (x) => Number(x.replace(/ /g, '0'));
      const lat = Number(m[1]) + z(`${m[2]}.${m[3]}`) / 60, lon = Number(m[6]) + z(`${m[7]}.${m[8]}`) / 60;
      if (lat > 90 || lon > 180) return null;
      return { lat: m[4] === 'S' ? -lat : lat, lon: m[9] === 'W' ? -lon : lon, sym: m[5] + m[10], rest: s.slice(m[0].length) };
    }
    m = /^([/\\A-Za-j])([!-{]{4})([!-{]{4})([!-~])(?:[ -~]{3})/.exec(s);
    if (m) {
      const lat = 90 - b91(m[2]) / 380926, lon = -180 + b91(m[3]) / 190463;
      if (lat < -90 || lon > 180) return null;
      return { lat, lon, sym: m[1] + m[4], rest: s.slice(13) };
    }
    return null;
  }
  const SYM = { _: 'weather', O: 'balloon', '>': 'position, moving' };
  // { from, name, kind, to, lat, lon, text, cut } — from: who sent it; name: what
  // aprs.fi shows it under (an object or an item has a name of its own); to: a
  // message's addressee; lat, lon: null without a position; cut: a message
  // whose text this viewer does not get (stats.json from outside)
  function read(line) {
    const m = /^([^>\s]+)>([^:]*):(.*)$/.exec(String(line || ''));
    if (!m) return null;
    const r = { from: m[1], name: m[1], kind: 'other', to: '', lat: null, lon: null, text: '', cut: false };
    const d = m[3][0] || '', body = m[3].slice(1);
    const place = (s, kind) => {
      const p = position(s);
      if (!p) { r.kind = kind || 'other'; r.text = s; return; }
      r.lat = p.lat; r.lon = p.lon;
      r.kind = kind || (SYM[p.sym[1]] && p.sym[0] === '/' ? SYM[p.sym[1]] : 'position');
      r.text = p.rest;
    };
    if (d === '!' || d === '=') place(body);
    else if (d === '/' || d === '@') place(body.slice(7));      // its time first
    else if (d === ';') { r.name = body.slice(0, 9).trim(); place(body.slice(17), 'object'); }
    else if (d === ')') {
      const e = body.search(/[!_]/);
      if (e >= 3 && e <= 9) { r.name = body.slice(0, e); place(body.slice(e + 1), 'object'); } else r.text = body;
    } else if (d === '>') { r.kind = 'status'; r.text = body; }
    else if (d === ':' && body[9] === ':') {
      r.to = body.slice(0, 9).trim();
      r.kind = /^BLN/.test(r.to) ? 'bulletin' : 'message';
      r.text = body.slice(10);
      r.cut = !r.text;
    } else if (d === 'T') { r.kind = 'telemetry'; r.text = body.replace(/^#/, ''); }
    else if (d === '_') { r.kind = 'weather'; r.text = body.slice(8); }
    else r.text = m[3];
    r.text = r.text.trim();
    return r;
  }
  // what it says, in words: a weather station's fields and a height read, the rest as it stands
  function say(r) {
    const alt = /\/A=(-?\d{5,6})/.exec(r.text), out = [];
    let s = r.text;
    if (alt) { out.push(`${Math.round(Number(alt[1]) * 0.3048)} m high`); s = s.replace(alt[0], ' '); }
    if (r.kind === 'weather') {
      const f = (re) => { const m = re.exec(s); if (!m) return null; s = s.replace(m[0], ' '); return m[1] === undefined || /^[. ]+$/.test(m[1]) ? null : Number(m[1]); };
      f(/^[\d. c]{3,4}(?=[/s])/);                              // the wind's direction
      const wind = f(/[/s]([\d. ]{3})/), gust = f(/g([\d. ]{3})/), t = f(/t(-\d\d|[\d. ]{3})/), h = f(/h([\d. ]{2})/), b = f(/b([\d. ]{5})/);
      if (t != null) out.push(`${Math.round((t - 32) / 1.8)} °C`);
      if (h != null) out.push(`${h || 100} %`);
      if (b != null) out.push(`${(b / 10).toFixed(1)} hPa`);
      if (wind != null) out.push(`wind ${Math.round(wind * 1.609)} km/h`);
      if (gust != null) out.push(`gusts ${Math.round(gust * 1.609)} km/h`);
    }
    s = s.replace(/\s+/g, ' ').trim();
    return out.concat(s ? [s] : []).join(', ');
  }
  // where it is on aprs.fi: { href, map } — on its map with a position not
  // older than the map looks back (age_s), else the station's own page
  function link(r, age_s) {
    const c = encodeURIComponent(r.name);
    return r.lat != null && !(age_s > WEEK_S) ? { href: `https://aprs.fi/?call=${c}&timerange=${WEEK_S}`, map: true }
      : { href: `https://aprs.fi/info/${encodeURIComponent(r.from)}`, map: false };
  }
  // ---- SondeHub's and ohfd.org's JSON ----
  const SCHEMA = ['beacon', 'balloon', 'weather', 'telemetry', 'text', 'self-spot', 'position', 'control'];   // OHFD's (igate.h)
  const CONTROL = { page_ack: 'page', sitrep: 'situation report', extended_call: 'beacon' };   // schema 7's, by its kind
  const json = (s) => { try { const j = JSON.parse(s), o = Array.isArray(j) ? j[0] : j; return o && typeof o === 'object' ? o : null; } catch (e) { return null; } };
  const has = (v) => v != null && v !== '';
  const list = (...x) => x.filter(([v]) => has(v)).map(([v, f]) => f(v)).join(', ');
  const words = (v) => String(v).toLowerCase().replace(/_/g, ' ');   // LOW_BATT, SKED_NOW
  const mhz = (v) => `${Number(v).toFixed(4)} MHz`;
  // { from, name, kind, grid, lat, lon, text } or null, as read() gives; grid: the
  // locator it said, where there is no more
  function spot(body) {
    const j = json(body), t = (j && j.telemetry) || {};
    if (!j || !j.tx_call) return null;
    const from = j.tx_call + (j.tx_ssid ? `-${j.tx_ssid}` : '');
    return { from, name: from, kind: CONTROL[t.kind] || SCHEMA[j.schema_id] || 'other', to: '', lat: null, lon: null, grid: j.tx_grid || '', cut: false,
      text: list([t.tag, String], [t.text, String], [t.target_call, (v) => `for ${v}`], [t.reason_label, words],
        [t.freq_hz, (v) => `on ${mhz(v / 1e6)}`], [t.mode, String], [t.activity, String], [t.check_in_status_label, words],
        [t.severity, (v) => `severity ${v}`], [t.net_freq_hz, (v) => `net on ${mhz(v / 1e6)}`], [t.net_mode_label, String], [t.altitude_m, (v) => `${v} m high`], [t.temp_c, (v) => `${v} °C`], [t.humidity_pct, (v) => `${v} %`],
        [t.pressure_hpa, (v) => `${v} hPa`], [t.wind_kt, (v) => `wind ${Math.round(v * 1.852)} km/h`], [t.speed_kt, (v) => `${Math.round(v * 1.852)} km/h`],
        [has(t.voltage_v) ? t.voltage_v : t.battery_v, (v) => `${v} V`], [t.channels && t.channels.join(' '), (v) => `channels ${v}`],
        [j.tier, String], [j.snr_db, (v) => `${v} dB`], [j.tx_pwr_dbm, (v) => `${v} dBm`], [j.freq_hz, (v) => mhz(v / 1e6)]) };
  }
  function balloon(body) {
    const j = json(body);
    if (!j || !j.payload_callsign) return null;
    return { from: j.payload_callsign, name: j.payload_callsign, kind: 'balloon', to: '', lat: has(j.lat) ? j.lat : null, lon: has(j.lon) ? j.lon : null, grid: '', cut: false,
      text: list([j.alt, (v) => `${Math.round(v)} m high`], [j.temp, (v) => `${v} °C`], [j.batt, (v) => `${v} V`], [j.vel_h, (v) => `${Math.round(v * 3.6)} km/h`],
        [j.modulation, String], [j.snr, (v) => `${v} dB`], [j.frequency, mhz]) };
  }
  // a message (stats.json igate.messages): what each service got, [[kind, text], …]
  // with igate_hist.h's kinds — { from, name, kind, to, lat, lon, grid, says, cut,
  // js8, sent: [{ to, href, what, had, raw }] }; age_s: how long ago it went
  function message(parts, age_s) {
    let a = null, s = null, b = null;
    const sent = parts.map(([k, raw]) => {
      if (k <= 1) {
        a = read(raw);
        const l = a && link(a, age_s);
        return { to: 'APRS-IS', href: l ? l.href : 'https://aprs.fi', what: !l ? 'aprs.fi' : l.map ? `${a.name} on the map of aprs.fi` : `the page of ${a.from} on aprs.fi`, had: false, raw };
      }
      if (k === 2) {
        b = balloon(raw);
        return { to: 'SondeHub', href: `https://amateur.sondehub.org/${b ? encodeURIComponent(b.name) : ''}`, had: false, raw,
          what: b ? `${b.name} on the map of SondeHub Amateur: it opens with the last 12 hours, a longer time is picked there` : 'SondeHub Amateur' };
      }
      s = spot(raw);
      return { to: 'ohfd.org', href: s ? `https://ohfd.org/s/${encodeURIComponent(s.from)}` : 'https://ohfd.org', had: k === 4, raw,
        what: s ? `the page of ${s.from} on ohfd.org: who heard it in the last 30 days, and what it sent` : 'ohfd.org' };
    });
    const r = a || s || b;
    if (!r) return { from: '', name: '', kind: 'other', to: '', lat: null, lon: null, grid: '', says: parts.map((p) => p[1]).join(' '), cut: false, js8: false, sent };
    const at = [a, b].find((x) => x && x.lat != null) || r;
    return { from: r.from, name: r.name, kind: (s || b || r).kind, to: r.to, lat: at.lat, lon: at.lon, grid: (s && s.grid) || '',
      says: r === a ? say(a) : r.text, cut: r.cut, js8: parts.some(([k]) => k === 1), sent };
  }
  return { read, position, say, link, message };
})();

if (typeof module !== 'undefined' && module.exports) module.exports = SkAprs;
