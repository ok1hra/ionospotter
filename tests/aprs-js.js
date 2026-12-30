// aprs-js.js — gate aprs-js: the messages the igate passed on as the page
// reads them (web/aprs.js): the lines src/igate_test.c has igate.c write
// (OHF's schemas, JS8's @APRSIS), a compressed position, an object, an item;
// SondeHub's and ohfd.org's JSON; where each went and the links there;
// nothing thrown on a torn line.
//
//   node aprs-js.js <web/aprs.js>
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';
const A = require(require('path').resolve(process.argv[2]));
let fail = 0;
const check = (ok, what) => { console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) fail++; };
const P = 'APOHF1,qAO,OK1HRA-10';
const show = (r) => (r ? `${r.from}${r.name !== r.from ? ` (${r.name})` : ''} ${r.kind}${r.to ? ` → ${r.to}` : ''}` +
  `${r.lat == null ? '' : ` ${r.lat.toFixed(3)},${r.lon.toFixed(3)}`} "${r.text}"${r.cut ? ' cut' : ''}` : 'null');
for (const [line, want] of [
  [`NT7S-11>${P}:!4503.75N/12307.50W-POTA 14.0875MHz`, 'NT7S-11 position 45.063,-123.125 "POTA 14.0875MHz"'],
  [`VK3ABC-11>${P}:!3743.75S/14507.50EO/A=039370 -40C, 3.30V`, 'VK3ABC-11 balloon -37.729,145.125 "/A=039370 -40C, 3.30V"'],
  [`OK1WX>${P}:!5003.75N/01422.50E_.../012g...t068h55b10132`, 'OK1WX weather 50.063,14.375 ".../012g...t068h55b10132"'],
  [`OK1MOB>${P}:!5003.75N/01422.50E>090/012 21C`, 'OK1MOB position, moving 50.063,14.375 "090/012 21C"'],
  [`W7AW-9>${P}:>hello`, 'W7AW-9 status "hello"'],
  [`W7AW>${P}:T#005,010,020,030,040,000,11000000`, 'W7AW telemetry "005,010,020,030,040,000,11000000"'],
  ['OK2ABC>APJ8CL,qAO,OK1HRA-10:=4926.25N/01637.50EG#JS8 7.079000MHz -12dB', 'OK2ABC position 49.438,16.625 "#JS8 7.079000MHz -12dB"'],
  ['OK2ABC>APJ8CL,qAO,OK1HRA-10::SMSGTE   :@5551234 hi: there', 'OK2ABC message → SMSGTE "@5551234 hi: there"'],
  ['OK2ABC>APJ8CL,qAO,OK1HRA-10::SMSGTE   :', 'OK2ABC message → SMSGTE "" cut'],
  [`N0AAA>${P}:/092345z4903.50N/07201.75W>`, 'N0AAA position, moving 49.058,-72.029 ""'],
  [`N0AAA>${P}:=/5L!!<*e7>{?!`, 'N0AAA position, moving 49.500,-72.750 ""'],          // APRS101 chapter 9's own example
  [`N0AAA>${P}:;LEADER   *092345z4903.50N/07201.75W>088/036`, 'N0AAA (LEADER) object 49.058,-72.029 "088/036"'],
  [`N0AAA>${P}:)AID #2!4903.50N/07201.75WA`, 'N0AAA (AID #2) object 49.058,-72.029 ""'],
  [`N0AAA>${P}:!not a position`, 'N0AAA other "not a position"'],
  [`N0AAA>${P}:!9903.50N/07201.75W-`, 'N0AAA other "9903.50N/07201.75W-"'],
  ['N0AAA', 'null'], ['', 'null'], [`N0AAA>${P}:`, 'N0AAA other ""'],
]) {
  const got = show(A.read(line));
  check(got === want, `${line.replace(`>${P}`, '>…')} → ${got}${got === want ? '' : ` (want ${want})`}`);
}
for (const [line, want] of [
  [`OK1WX>${P}:!5003.75N/01422.50E_.../012g...t068h55b10132`, '20 °C, 55 %, 1013.2 hPa, wind 19 km/h'],
  [`OK1WX>${P}:!5003.75N/01422.50E_220/004g005t-07h00b09900 OHF`, '-22 °C, 100 %, 990.0 hPa, wind 6 km/h, gusts 8 km/h, OHF'],
  [`VK3ABC-11>${P}:!3743.75S/14507.50EO/A=039370 -40C, 3.30V`, '12000 m high, -40C, 3.30V'],
  [`W7AW-9>${P}:>hello  there`, 'hello there'],
]) check(A.say(A.read(line)) === want, `says: ${A.say(A.read(line))}`);
const href = (l) => A.link(A.read(l)).href;
check(href(`NT7S-11>${P}:!4503.75N/12307.50W-`) === 'https://aprs.fi/?call=NT7S-11&timerange=604800', 'a position: the station on the map');
check(A.link(A.read(`NT7S-11>${P}:!4503.75N/12307.50W-`), 8 * 86400).href === 'https://aprs.fi/info/NT7S-11', 'an older one: its page, the map no longer shows it');
check(href(`N0AAA>${P}:)AID #2!4903.50N/07201.75WA`) === 'https://aprs.fi/?call=AID%20%232&timerange=604800', 'an item: by its own name');
check(href('OK2ABC>APJ8CL,qAO,OK1HRA-10::SMSGTE   :hi') === 'https://aprs.fi/info/OK2ABC', 'a message: its sender\'s page');
// a message: what each service got ([kind, text], igate_hist.h's kinds), put together
const beacon = `GM0DYU>${P}:!5726.25N/00152.50W-OHFD30 -8.7dB +43dBm +6.8Hz/m 14.0875MHz`;
const spot = (o) => JSON.stringify({ tx_call: 'GM0DYU', tx_ssid: 0, tx_grid: 'IO97bk', tx_pwr_dbm: 43, tier: 'OHFD30', schema_id: 0, rx_call: 'OK1HRA', rx_grid: 'JO60', freq_hz: 14087548, snr_db: -8.7, ts_utc: '2026-12-28T12:41:08Z', ...o });
const sonde = (o) => JSON.stringify([{ software_name: 'IonoSpotter', uploader_callsign: 'OK1HRA', snr: -17, frequency: 14.0876, modulation: 'OHFD60', payload_callsign: 'VK3ABC-11', lat: -37.7293, lon: 145.1246, alt: 12000, temp: -40, batt: 3.3, vel_h: 20.578, ...o }]);
const msg = (parts, age) => { const m = A.message(parts, age || 0);
  return `${m.name} ${m.js8 ? 'JS8' : 'OHF'} ${m.kind}${m.to ? ` → ${m.to}` : ''} ${m.lat == null ? m.grid || '-' : `${m.lat.toFixed(2)},${m.lon.toFixed(2)}`} "${m.says}"${m.cut ? ' cut' : ''} | ` +
    m.sent.map((x) => `${x.to}${x.had ? ' (had)' : ''} ${x.href}`).join(' | '); };
const FI = (c) => `APRS-IS https://aprs.fi/?call=${c}&timerange=604800`;
for (const [parts, want, age] of [
  [[[0, beacon], [3, spot()]], `GM0DYU OHF beacon 57.44,-1.88 "OHFD30 -8.7dB +43dBm +6.8Hz/m 14.0875MHz" | ${FI('GM0DYU')} | ohfd.org https://ohfd.org/s/GM0DYU`],
  [[[0, beacon]], `GM0DYU OHF position 57.44,-1.88 "OHFD30 -8.7dB +43dBm +6.8Hz/m 14.0875MHz" | ${FI('GM0DYU')}`],
  [[[0, beacon], [4, spot()]], 'GM0DYU OHF beacon 57.44,-1.88 "OHFD30 -8.7dB +43dBm +6.8Hz/m 14.0875MHz" | APRS-IS https://aprs.fi/info/GM0DYU | ohfd.org (had) https://ohfd.org/s/GM0DYU', 8 * 86400],
  [[[3, spot({ telemetry: { tag: 'POTA' } })]], 'GM0DYU OHF beacon IO97bk "POTA, OHFD30, -8.7 dB, 43 dBm, 14.0875 MHz" | ohfd.org https://ohfd.org/s/GM0DYU'],
  [[[3, spot({ tx_call: 'NT7S/P', tx_ssid: 2, tx_grid: undefined, tx_pwr_dbm: undefined, schema_id: 2, telemetry: { voltage_v: 13.2, temp_c: 0, pressure_hpa: 1013, humidity_pct: 55, wind_kt: 10, alarm_flags: 3 } })]],
    'NT7S/P-2 OHF weather - "0 °C, 55 %, 1013 hPa, wind 19 km/h, 13.2 V, OHFD30, -8.7 dB, 14.0875 MHz" | ohfd.org https://ohfd.org/s/NT7S%2FP-2'],
  [[[3, spot({ schema_id: 4, telemetry: { category: 1, text: 'CQ POTA' } })]], 'GM0DYU OHF text IO97bk "CQ POTA, OHFD30, -8.7 dB, 43 dBm, 14.0875 MHz" | ohfd.org https://ohfd.org/s/GM0DYU'],
  [[[3, spot({ schema_id: 5, telemetry: { freq_hz: 14062300, band: '20m', mode: 'CW', activity: 'US-3186', activity_ref: 3186 } })]],
    'GM0DYU OHF self-spot IO97bk "on 14.0623 MHz, CW, US-3186, OHFD30, -8.7 dB, 43 dBm, 14.0875 MHz" | ohfd.org https://ohfd.org/s/GM0DYU'],
  [[[3, spot({ schema_id: 6, telemetry: { course_deg: 96, speed_kt: 12, voltage_v: 3.6, temp_c: 5, check_in_status: 5, check_in_status_label: 'LOW_BATT', lat_sub7: 1, lon_sub7: 2 } })]],
    'GM0DYU OHF position IO97bk "low batt, 5 °C, 22 km/h, 3.6 V, OHFD30, -8.7 dB, 43 dBm, 14.0875 MHz" | ohfd.org https://ohfd.org/s/GM0DYU'],
  [[[3, spot({ schema_id: 7, telemetry: { sub_id: 0, kind: 'page_ack', target_call: 'NT7S', reason: 3, reason_label: 'SKED_NOW' } })]],
    'GM0DYU OHF page IO97bk "for NT7S, sked now, OHFD30, -8.7 dB, 43 dBm, 14.0875 MHz" | ohfd.org https://ohfd.org/s/GM0DYU'],
  [[[3, spot({ schema_id: 7, telemetry: { sub_id: 1, kind: 'sitrep', severity: 2, needs_mask: 5, headcount_bucket: 3, battery_v: 12.8, net_freq_hz: 7110000, net_band: '40m', net_mode_label: 'SSB' } })]],
    'GM0DYU OHF situation report IO97bk "severity 2, net on 7.1100 MHz, SSB, 12.8 V, OHFD30, -8.7 dB, 43 dBm, 14.0875 MHz" | ohfd.org https://ohfd.org/s/GM0DYU'],
  [[[0, `VK3ABC-11>${P}:!3743.75S/14507.50EO/A=039370 -40C, 3.30V`], [2, sonde()], [3, spot({ tx_call: 'VK3ABC', tx_ssid: 11, schema_id: 1 })]],
    `VK3ABC-11 OHF balloon -37.73,145.13 "12000 m high, -40C, 3.30V" | ${FI('VK3ABC-11')} | SondeHub https://amateur.sondehub.org/VK3ABC-11 | ohfd.org https://ohfd.org/s/VK3ABC-11`],
  [[[2, sonde()]], 'VK3ABC-11 OHF balloon -37.73,145.12 "12000 m high, -40 °C, 3.3 V, 74 km/h, OHFD60, -17 dB, 14.0876 MHz" | SondeHub https://amateur.sondehub.org/VK3ABC-11'],
  [[[1, 'OK2ABC>APJ8CL,qAO,OK1HRA-10::SMSGTE   :']], 'OK2ABC JS8 message → SMSGTE - "" cut | APRS-IS https://aprs.fi/info/OK2ABC'],
  [[[3, '{"tx_call":"GM0D']], ' OHF other - "{"tx_call":"GM0D" | ohfd.org https://ohfd.org'],
  [[[2, 'null'], [0, 'torn']], ' OHF other - "null torn" | SondeHub https://amateur.sondehub.org/ | APRS-IS https://aprs.fi'],
]) {
  const got = msg(parts, age);
  check(got === want, `${got}${got === want ? '' : `\n       want ${want}`}`);
}
console.log(fail ? `${fail} failed` : 'aprs-js: all passed');
process.exit(fail ? 1 : 0);
