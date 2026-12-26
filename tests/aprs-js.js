// aprs-js.js — gate aprs-js: the packets that went to APRS-IS as the page
// reads them (web/aprs.js): the lines src/igate_test.c has igate.c write
// (OHF's schemas, JS8's @APRSIS), a compressed position, an object, an item;
// the links to aprs.fi; nothing thrown on a torn line.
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
console.log(fail ? `${fail} failed` : 'aprs-js: all passed');
process.exit(fail ? 1 : 0);
