// rtty-merge.js — gate rtty-merge: the RTTY palette's merge
// (web/rtty-merge.js) and IonoTTY's decoders A and B in JavaScript
// (web/ionotty/rtty-dec.js).
//
//  A. IonoTTY's A and B on synthetic RTTY at the waterfall's 8 kHz: the
//     message whole at +10 dB, and the characters and their confidence the
//     C build gave (ok2zaw/IonoTTY c5d6a1c, rtty_dec.c + front.c with gcc;
//     tests/rtty-merge/ionotty-c.txt) at +10, −3 and −6 dB.
//  B. The merge on made-up characters: a slot a character, the deeper
//     decoder taking a tie, a lone classical decoder's noise not printed
//     while DeepRTTY is silent, DeepRTTY alone under the noise not outvoted
//     by the others' shut squelch, the classical decoders' common error not
//     outvoting a sure DeepRTTY, a known call taken whole from one decoder,
//     the shares and "only" counted on final slots, a late DeepRTTY window
//     still landing in its slots. The tape's calls (web/rtty-tape.js spans):
//     each decoder's own, a known one glued to its neighbours, a pause.
//  C. The palette's four decoders and the merge on synthetic audio
//     (tests/rtty-merge-run.js): at +10 dB the merged text whole; at −9 dB
//     and in selective fading at +9 dB the merged text no worse than the best
//     single decoder's (two characters of the line: on one line the merge
//     and DeepRTTY part by a character or two either way).
//
//   node rtty-merge.js <web dir> <deeprtty.bin> <tests/rtty-merge dir>
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';
const fs = require('fs'), path = require('path');
const [webDir, blob, dir] = process.argv.slice(2);
const IonoRtty = require(path.resolve(webDir, 'ionotty', 'rtty-dec.js'));
const RttyMerge = require(path.resolve(webDir, 'rtty-merge.js'));
const DeepRtty = require(path.resolve(webDir, 'drtty', 'deeprtty.js'));
const { synth, cer } = require('./rtty-synth.js');
const { run } = require('./rtty-merge-run.js');
let fail = 0;
const check = (ok, what) => { console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) fail++; };
const norm = (s) => s.replace(/\s+/g, ' ').trim();
const MSG = 'CQ TEST JA1ABC JA1ABC TEST  DL5XYZ DL5XYZ  JA1ABC 599 015 015 DL5XYZ  TU 73 OK1HRA/P TEST';
const PAR = 'CQ TEST JA1ABC JA1ABC DL5XYZ 599 015 015 TU OK1HRA/P TEST RYRYRY THE QUICK BROWN FOX 1234567890';

console.log('[A] IonoTTY\'s A and B in JavaScript');
const decode = (which, x) => {
  const d = IonoRtty.create(which, { toneHz: 600 });
  const out = [];
  for (let i = 0; i < x.length; i += 160) out.push(...d.push(x.subarray(i, i + 160)));
  return out;
};
for (const which of ['A', 'B']) {
  const got = norm(decode(which, synth(PAR, 10).x).map((c) => c.ch).join(''));
  check(got.endsWith(PAR.slice(2)), `${which} +10 dB: "${got.slice(0, 40)}…"`);
}
// the C build's output: "<case> <A|B> <conf> <char>" lines
const want = {};
for (const line of fs.readFileSync(path.join(dir, 'ionotty-c.txt'), 'utf8').split('\n')) {
  if (!line || line[0] === '#') continue;
  const m = /^(\S+) ([AB]) (\d+) (.)$/.exec(line);
  if (!m) continue;
  (want[`${m[1]} ${m[2]}`] = want[`${m[1]} ${m[2]}`] || []).push({ conf: +m[3], ch: m[4] === '_' ? ' ' : m[4] });
}
for (const [name, snr, seed] of [['p10', 10, 4242], ['m3', -3, 4242], ['m6', -6, 4242]]) {
  const x = synth(PAR, snr, { seed }).x;
  for (const which of ['A', 'B']) {
    const w = want[`${name} ${which}`] || [], got = decode(which, x);
    let same = got.length === w.length, dc = 0;
    for (let i = 0; same && i < w.length; i++) {
      if (got[i].ch !== w[i].ch) same = false;
      dc = Math.max(dc, Math.abs(got[i].conf - w[i].conf));
    }
    check(same && dc <= 1, `${which} ${snr > 0 ? '+' : ''}${snr} dB against the C build: ${got.length} characters, ` +
                           `${same ? 'the same' : 'DIFFERENT'}, confidence within ${dc}`);
  }
}

console.log('[B] the merge on made-up characters');
const C = RttyMerge.CHAR;
// feed [k, ch, slot, p, lagSlots] and run to the end; returns the merge
function feed(items, o = {}) {
  const m = RttyMerge.create(o);
  m.setActive(o.use || ['D', 'W', 'A', 'B']);
  if (o.lagD) m.setLag('D', o.lagD);
  const ev = items.map(([k, ch, n, p, lag]) => ({ k, ch, t: Math.round(8000 + n * C), p, at: Math.round(8000 + (n + (lag || 1)) * C) }))
    .sort((a, b) => a.at - b.at);
  let i = 0;
  const end = 8000 + (items.reduce((a, x) => Math.max(a, x[2] + (x[4] || 1)), 0) + 200) * C;
  for (let now = 0; now <= end; now += 160) {
    while (i < ev.length && ev[i].at <= now) { const e = ev[i++]; m.push(e.k, e.ch, e.t, e.p, e.at); }
    m.update(now);
  }
  return m;
}
// a decoder's word: DeepRTTY's comes whole after its window (lag after the
// word's end), the others' a character at a time (lag after each)
const word = (k, s, n0, p, lag, jitter = 0) => [...s].map((ch, i) =>
  [k, ch, n0 + i + (i % 2 ? jitter : -jitter), p, k === 'D' ? s.length - i + lag : lag]);
{
  // everyone reads the same: one slot a character, the text whole
  const items = [...word('D', 'CQ TEST', 0, 1, 40), ...word('W', 'CQ TEST', 0, 0.9, 1, 0.1),
                 ...word('A', 'CQ TEST', 0, 0.9, 10), ...word('B', 'CQ TEST', 0, 0.9, 10)];
  const m = feed(items);
  check(m.text() === 'CQ TEST' && m.slots().length === 7, `all agree: "${m.text()}", ${m.slots().length} slots`);
  const st = m.stats();
  check(['D', 'W', 'A', 'B'].every((k) => st[k].total === 6 && st[k].agree === 6 && st[k].only === 0),
        `shares: ${['D', 'W', 'A', 'B'].map((k) => `${k} ${st[k].agree}/${st[k].total}·${st[k].only}`).join(' ')}`);
}
{
  // DeepRTTY alone under the noise, the others' squelch shut: printed, its share "only"
  const m = feed(word('D', 'DL5XYZ', 0, 0.9, 40));
  check(m.text() === 'DL5XYZ' && m.stats().D.only === 6, `DeepRTTY alone: "${m.text()}", only ${m.stats().D.only}`);
}
{
  // a share is against the OTHER decoders' vote, not the merge (which
  // follows DeepRTTY): DeepRTTY silent over a word the three classical
  // decoders read alike loses there, they keep theirs whole
  const items = [...word('D', 'CQ', 0, 0.98, 40), ...word('D', 'TEST', 10, 0.98, 40),
                 ...['W', 'A', 'B'].flatMap((k) => [...word(k, 'CQ', 0, 0.97, 1), ...word(k, 'OK1ABC', 4, 0.97, 1), ...word(k, 'TEST', 10, 0.97, 1)])];
  const st = feed(items).stats();
  check(st.D.total > st.D.agree && ['W', 'A', 'B'].every((k) => st[k].total > 0 && st[k].agree === st[k].total),
        `shares by the others' vote: ${['D', 'W', 'A', 'B'].map((k) => `${k} ${st[k].agree}/${st[k].total}`).join(' ')}`);
}
{
  // a line feed: DeepRTTY's and the classic's '\n', A's and B's space (IonoTTY
  // prints one for it) — the merge keeps the line feed
  const items = [...word('D', 'CQ\nTEST', 0, 0.98, 40), ...word('W', 'CQ\nTEST', 0, 0.9, 1),
                 ...word('A', 'CQ TEST', 0, 0.9, 10), ...word('B', 'CQ TEST', 0, 0.9, 10)];
  const out = feed(items).slots().map((x) => x.out).join('');
  const noD = feed(items, { use: ['W', 'A', 'B'] }).slots().map((x) => x.out).join('');
  check(out === 'CQ\nTEST' && noD === 'CQ\nTEST', `a line feed kept: ${JSON.stringify(out)}, without DeepRTTY ${JSON.stringify(noD)}`);
}
{
  // the classic decoder's noise while DeepRTTY, A and B are silent: not printed
  const m = feed(word('W', 'XQ3JE', 0, 0.4, 1));
  check(m.text().trim() === '', `classic noise alone: "${m.text()}"`);
}
{
  // the classical decoders' common error (one noise, the same bit flip) against a sure DeepRTTY
  const items = [...word('D', 'DL5XYZ', 0, 1, 40), ...word('W', 'DL9XYZ', 0, 0.6, 1), ...word('A', 'DL9XYZ', 0, 0.7, 10),
                 ...word('B', 'DL9XYZ', 0, 0.6, 10)];
  check(feed(items).text() === 'DL5XYZ', `a common classical error: "${feed(items).text()}"`);
}
{
  // DeepRTTY unsure where A and B are sure: theirs
  const items = [...word('D', 'JA1AOC', 0, 0.97, 40).map((x, i) => (i === 4 ? ['D', 'O', 4, 0.3, x[4]] : x)),
                 ...word('A', 'JA1ABC', 0, 0.98, 10), ...word('B', 'JA1ABC', 0, 0.97, 10)];
  check(feed(items).text() === 'JA1ABC', `an unsure DeepRTTY character, sure A and B: "${feed(items).text()}"`);
}
{
  // a known call taken whole from the decoder that read it: DeepRTTY sure of a wrong last letter
  const items = [...word('D', 'W1AX', 0, 0.97, 40), ...word('A', 'W1AW', 0, 0.5, 10)];
  const plain = feed(items, { use: ['D', 'A'] }).text(), m = feed(items, { use: ['D', 'A'], known: (c) => c === 'W1AW' });
  check(plain === 'W1AX' && m.text() === 'W1AW' && m.slots()[3].why === 'A',
        `a known call whole from A: "${m.text()}" (unknown: "${plain}")`);
}
{
  // DeepRTTY's late window (11 s after the word's start) still lands in its own slots: nothing doubled
  const items = [...word('W', 'TEST TEST', 0, 0.9, 1), ...word('D', 'TEST TEST', 0, 1, 60)];
  const m = feed(items);
  check(m.text() === 'TEST TEST' && m.slots().every((s) => s.by.D && s.by.W),
        `DeepRTTY 11 s late: "${m.text()}", ${m.slots().length} slots`);
  // … and later still on a slow computer, once the palette says how long its windows take
  const items2 = [...word('W', 'TEST TEST', 0, 0.9, 1), ...word('D', 'TEST TEST', 0, 1, 120)];
  const m2 = feed(items2, { lagD: 22 * 8000 });
  check(m2.text() === 'TEST TEST' && m2.slots().every((s) => s.by.D && s.by.W),
        `DeepRTTY 20 s late, said: "${m2.text()}", ${m2.slots().length} slots`);
}

// the tape's calls (rtty-tape.js): in Σ and in each decoder's own text
global.RttyMerge = RttyMerge;
const RttyTape = require(path.resolve(webDir, 'rtty-tape.js'));
{
  const known = (c) => c === 'JA1ABC', inWord = (w) => RttyTape.callIn(w, known);
  const read = (m, k) => {
    const s = m.slots(), sp = RttyTape.spans(s, (x) => (k ? (x.by[k] ? x.by[k].ch : '') : x.out), inWord);
    return [...new Set(sp.values())].map((c) => `${c.call}${c.known ? '!' : ''}@${c.a}-${c.b}`).join(' ');
  };
  const m = feed([...word('D', 'CQ OK1HRA TEST', 0, 1, 60), ...word('A', 'CQ OK1HRB TEST', 0, 0.5, 2), ...word('W', 'CQ XX1 TESTT', 0, 0.5, 1)]);
  check(read(m, 'D') === 'OK1HRA@3-8' && read(m, 'A') === 'OK1HRB@3-8' && read(m, 'W') === '' && read(m) === 'OK1HRA@3-8',
        `each decoder's own call: D ${read(m, 'D')}, A ${read(m, 'A')}, C "${read(m, 'W')}", merge ${read(m)}`);
  const g = feed([...word('A', 'DEJA1ABC599 K', 0, 1, 2)], { use: ['A'] });
  check(read(g, 'A') === 'JA1ABC!@2-7', `a known call glued to its neighbours: ${read(g, 'A')}`);
  // two calls 3 characters of silence apart are two words, a FIGS code's time inside one is none
  const p = feed([...word('A', 'OK1AB', 0, 1, 2), ...word('A', 'OK2CD', 8, 1, 2), ...word('A', 'OK', 20, 1, 2), ...word('A', '1EF', 23, 1, 2)], { use: ['A'] });
  check(read(p, 'A') === 'OK1AB@0-4 OK2CD@5-9 OK1EF@10-14', `a pause parts two calls, a shift code does not: ${read(p, 'A')}`);
}

if (process.env.RTTY_MERGE_QUICK) { console.log(fail ? `${fail} failed` : 'rtty-merge: A and B passed'); process.exit(fail ? 1 : 0); }
console.log('[C] the palette\'s decoders and the merge on audio');
const b = fs.readFileSync(blob);
const net = DeepRtty.load(b.buffer.slice(b.byteOffset, b.byteOffset + b.length));
for (const [what, snr, o, maxCer] of [['+10 dB', 10, {}, 0], ['−9 dB', -9, { seed: 303 }, null],
                                     ['selective fading at +9 dB', 9, { fadeHz: 1.5, selective: true, seed: 310 }, null]]) {
  const t0 = Date.now();
  const { x } = synth(MSG, snr, { lead: 1.5, tail: 3, ...o });
  const r = run(x, { net, deepMs: 1500 });
  const c = {};
  for (const k of ['D', 'W', 'A', 'B', 'M']) c[k] = cer(norm(r.text[k]), norm(MSG));
  const best = Math.min(c.D, c.W, c.A, c.B);
  const ok = maxCer === null ? c.M <= best + 2 / norm(MSG).length + 1e-9 : c.M <= maxCer;
  check(ok, `${what}: merged CER ${(100 * c.M).toFixed(1)} % (D ${(100 * c.D).toFixed(1)}, classic ${(100 * c.W).toFixed(1)}, ` +
            `A ${(100 * c.A).toFixed(1)}, B ${(100 * c.B).toFixed(1)}; ${Date.now() - t0} ms)`);
}
console.log(fail ? `${fail} failed` : 'rtty-merge: all passed');
process.exit(fail ? 1 : 0);
