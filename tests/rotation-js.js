// rotation-js.js — gate rotation-js: the page's side of [rotation]
// (web/rotation.js): a start read and written as the config has it, the
// sets the config would refuse, the RBN Aggregator's rotation from its
// Aggregator.ini and the SkimSrv .ini files it names.
//
//   node rotation-js.js <web/rotation.js>
//
// Copyright (C) 2027 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';
const R = require(require('path').resolve(process.argv[2]));
let fail = 0;
const check = (ok, what) => { console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) fail++; };
const eq = (got, want, what) => { const g = JSON.stringify(got), w = JSON.stringify(want); check(g === w, `${what}${g === w ? '' : `: got ${g}, want ${w}`}`); };

for (const [t, want] of [['0600', '0600'], ['17:05', '1705'], ['Sunrise - 30', 'sunrise-30'], ['ss+1h', 'sunset+60'], ['sunset', 'sunset'], ['sr−15', 'sunrise-15']]) {
  const s = R.start(t);
  eq(s && R.startText(s), want, `start "${t}"`);
}
for (const t of ['', '6', '2460', '2400', 'noon', 'sunset+721', '40m']) check(R.start(t) === null, `start "${t}" does not read`);
eq([R.startWords(R.start('0705')), R.startWords(R.start('sunrise-30')), R.startWords(R.start('sunset'))], ['07:05 UTC', '30 min before sunrise', 'sunset'], 'in words');

const set = (name, start, n = 3, weekend = false) => ({ name, start, weekend, n });
eq(R.wrong([set('day', 'sunrise'), set('night', '1700')], 'JN79'), [], 'two good sets: nothing wrong');
for (const [sets, loc, want] of [
  [[set('day', 'sunrise'), set('night', '1700')], '', 'Locator'],
  [[set('my day', '0600')], 'JN79', 'without spaces'],
  [[set('enabled', '0600')], 'JN79', 'name'],
  [[set('a', '0600'), set('a', '0700')], 'JN79', 'two sets are named a'],
  [[set('a', '0600'), set('b', '06:00')], 'JN79', 'a and b start at the same time'],
  [[set('a', '0600'), set('b', '25')], 'JN79', 'b: its start'],
  [[set('a', '0600', 0)], 'JN79', 'no band'],
  [[set('a', '0600', 2, true)], 'JN79', 'Monday to Friday'],
]) { const w = R.wrong(sets, loc); check(w.length === 1 && w[0].includes(want), `wrong: ${want}${w.length === 1 ? '' : ` (${JSON.stringify(w)})`}`); }
eq(R.wrong([set('a', '0600'), set('we', '0600', 2, true)], ''), [], 'a weekday and a weekend set may start at one time');

// the Aggregator writes CRLF, all eight entries, the keys with the entry's number
const agg = (weekend, list) => ['[General]', 'Callsign=OK1TST', '[ini Files]', 'Start Rotation Automatically=True', `Switch Rotations On Weekends=${weekend}`,
  'Skimmer .exe Location=C:\\Program Files (x86)\\Afreet\\SkimSrv\\SkimSrv.exe',
  ...[1, 2, 3, 4, 5, 6, 7, 8].flatMap((n) => { const e = list[n] || [false, 0, 0, '', 'UTC']; return [`[ini Files - ini ${n}]`, `.ini ${n} Active=${e[0] ? 'True' : 'False'}`, `.ini ${n} Hours=${e[1]}`, `.ini ${n} Minutes=${e[2]}`, `.ini ${n} Location=${e[3]}`, `.ini ${n} Use=${e[4]}`]; })].join('\r\n');
const D = 'C:\\Users\\x\\AppData\\Roaming\\Afreet\\Products\\SkimSrv\\';
const text = agg('True', { 1: [true, 0, 30, `${D}SkimSrv-Day.ini`, 'SR-'], 2: [true, 1, 0, `${D}SkimSrv2.ini`, 'SS+'], 3: [false, 3, 0, `${D}old.ini`, 'UTC'], 5: [true, 0, 0, `${D}CQWW.ini`, 'UTC'] });
const a = R.aggregator(text);
eq(a, { weekend: true, ini: [{ n: 1, contest: false, start: 'sunrise-30', file: 'SkimSrv-Day.ini', path: `${D}SkimSrv-Day.ini` },
  { n: 2, contest: false, start: 'sunset+60', file: 'SkimSrv2.ini', path: `${D}SkimSrv2.ini` }, { n: 5, contest: true, start: '0000', file: 'CQWW.ini', path: `${D}CQWW.ini` }] }, 'Aggregator.ini: the active entries');
check(R.aggregator('[Skimmer]\r\nRate=2\r\n') === null, 'a SkimSrv.ini is no Aggregator.ini');
const sk = [{ name: 'skimsrv-day.ini', rate: 192000, on: [14091000] }, { name: 'SkimSrv2.ini', rate: 192000, on: [3591000] }, { name: 'CQWW.ini', rate: 192000, on: [7091000] }];
eq(R.plan(a, sk).sets.map((s) => [s.name, s.start, s.weekend, s.on[0]]), [['Day', 'sunrise-30', false, 14091000], ['set2', 'sunset+60', false, 3591000], ['CQWW', '0000', true, 7091000]],
  'the sets: names from the files, the contest\'s for the weekend');
eq(R.plan(a, sk.slice(0, 1)).missing, [`${D}SkimSrv2.ini`, `${D}CQWW.ini`], 'the files not chosen are named');
const b = R.plan(R.aggregator(text.replace('Weekends=True', 'Weekends=False')), sk);
check(b.sets.length === 2 && /left out/.test(b.notes[0]), 'no weekend switch: the contest rotation left out, and said');
eq(R.plan(R.aggregator(agg('False', { 6: [true, 5, 0, 'a.ini', 'UTC'] })), [{ name: 'a.ini', rate: 96000, on: [1] }]).sets.map((s) => [s.name, s.weekend]), [['a', false]], 'contest entries alone: a plain rotation');
check(/active/.test(R.plan(R.aggregator(agg('False', {})), sk).notes[0]), 'nothing active: said');
// only Aggregator.ini and what it names are let in
const f = (name, good = true) => ({ name, skim: good ? { rate: 192000, on: [1] } : null }), why = (s) => s.no.map((x) => [x.name, /first/.test(x.why) ? 'first' : /not a file of/.test(x.why) ? 'not named' : /Rate/.test(x.why) ? 'no SkimSrv' : '?']);
let s = R.sift(a, [f('SKIMSRV-day.ini'), f('SkimSrv3.ini'), f('old.ini'), f('CQWW.ini', false), f('notes.ini', false), f('SkimSrv2.ini')]);
eq(s.take.map((x) => x.name), ['SKIMSRV-day.ini', 'SkimSrv2.ini'], 'let in: the files Aggregator.ini names, whatever the case');
eq(why(s), [['SkimSrv3.ini', 'not named'], ['old.ini', 'not named'], ['CQWW.ini', 'no SkimSrv'], ['notes.ini', 'not named']], 'turned away: another SkimSrv .ini, a switched-off entry\'s, one that reads as none, a strange one');
s = R.sift(null, [f('SkimSrv-Day.ini'), f('notes.ini', false)]);
eq([s.take.length, why(s)], [0, [['SkimSrv-Day.ini', 'first'], ['notes.ini', 'first']]], 'without Aggregator.ini nothing is');

console.log(fail ? `FAIL (${fail})` : 'PASS');
process.exit(fail ? 1 : 0);
