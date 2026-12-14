// rtty-merge-run.js — the RTTY palette's four decoders and its merge on an
// audio buffer, the way rtty-palette.js drives them (20-ms packets of the
// waterfall's 8 kHz audio): DeepRTTY's 12-s windows every 4 s (answered
// `deepMs` later), WIFILT's classic decoder (at the bit's centre, or
// averaging), IonoTTY's A and B. For the gate rtty-merge and the bench.
//
//   run(x, { net, deepMs, classic: 'centre'|'average', known(call), use })
//     → { text: {D, W, A, B, M}, merge, events }
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';
const path = require('path');
const web = path.join(__dirname, '..', 'web');
const DeepRtty = require(path.join(web, 'drtty', 'deeprtty.js'));
const RttyCodec = require(path.join(web, 'rtty', 'rtty-codec.js'));
const IonoRtty = require(path.join(web, 'ionotty', 'rtty-dec.js'));
const RttyMerge = require(path.join(web, 'rtty-merge.js'));

const TONE = 600, PKT = 160;
const { DEEP_T, CLASSIC_T } = RttyMerge;

function run(x, o = {}) {
  const use = o.use || ['D', 'W', 'A', 'B'];
  const events = [];
  const text = { D: '', W: '', A: '', B: '', M: '' };
  const add = (k, ch, t, p, at) => { if (ch) { events.push({ k, ch, t, p, at }); text[k] += ch; } };
  // classic: WIFILT's decoder
  const W = new RttyCodec.Decoder(8000, o.classic === 'average'
    ? { toneHz: TONE, usos: true, squelchDb: 0, bitDecision: 'integrate', dpll: true }
    : { toneHz: TONE, usos: true, squelchDb: 0 });
  let at = 0;
  W.onChar((ch, meta) => {
    add('W', ch === '\r' ? '' : ch === '\n' ? ' ' : ch, meta.t - CLASSIC_T, Math.min(1, Math.abs(meta.snrDb || 0) / 15), at);
  });
  const A = IonoRtty.create('A', { toneHz: TONE }), B = IonoRtty.create('B', { toneHz: TONE });
  // DeepRTTY as the palette runs it
  const net = o.net;
  const deepMs = o.deepMs === undefined ? 1500 : o.deepMs;
  const DEEP_WIN = 24 + 6 * 1600, GRID = 12, FIRST = 4 * 800;
  const da = DeepRtty.audio(TONE), dm = DeepRtty.merger(), dd = DeepRtty.ita2(true);
  const re = [], im = [];
  let lastEnd = 0, pendingAt = Infinity, pend = null;
  const deepChars = (toks, when) => {
    for (const t of toks) {
      const ch = dd.step(t.code);
      add('D', ch === '\r' ? '' : ch === '\n' ? ' ' : ch, Math.round(t.sample * 2.5) - DEEP_T, t.score, when);
    }
  };
  const deepRun = (s, n) => {
    const { tile, T } = DeepRtty.tileFromIq(Float32Array.from(re.slice(s, s + n)), Float32Array.from(im.slice(s, s + n)), 0, false, 1601);
    DeepRtty.normalize(tile, T);
    const lp = DeepRtty.run(net, tile, T);
    const start = 4 * s + 48, T1 = (T + 1) >> 1;
    return dm.push(start, (T - 1) * 24, DeepRtty.tokens(lp, T1, start));
  };
  for (let i = 0; i < x.length; i += PKT) {
    const blk = x.subarray(i, i + PKT);
    at = i + blk.length;
    if (use.includes('W')) W.pushSamples(blk);
    if (use.includes('A')) for (const c of A.push(blk)) add('A', c.ch, c.t, c.p, at);
    if (use.includes('B')) for (const c of B.push(blk)) add('B', c.ch, c.t, c.p, at);
    if (net && use.includes('D')) {
      const [r, j] = da.push(blk);
      for (let k = 0; k < r.length; k++) { re.push(r[k]); im.push(j[k]); }
      if (pend && at >= pendingAt) { deepChars(pend, pendingAt); pend = null; }
      if (!pend) {
        const total = re.length, hopS = Math.min(10.5, Math.max(4, 1.3 * deepMs / 1000));
        const hop = Math.max(GRID, Math.round(hopS * 800 / GRID) * GRID);
        if (total - lastEnd >= (lastEnd === 0 ? FIRST : hop)) {
          let s = Math.max(0, total - DEEP_WIN);
          s -= s % GRID;
          lastEnd = total;
          pend = deepRun(s, total - s);
          pendingAt = at + Math.round(deepMs * 8);
        }
      }
    }
  }
  if (net && use.includes('D')) {
    if (pend) deepChars(pend, pendingAt);
    deepChars(dm.finish(), x.length + 8000);
  }
  // the merge, fed in the order the palette sees the characters
  events.sort((a, b) => a.at - b.at);
  const m = RttyMerge.create({ known: o.known });
  m.setActive(use);
  let ei = 0;
  const end = x.length + 40 * 8000;
  for (let now = 0; now <= end; now += PKT) {
    while (ei < events.length && events[ei].at <= now) { const e = events[ei++]; m.push(e.k, e.ch, e.t, e.p, e.at); }
    m.update(now);
  }
  text.M = m.text();
  return { text, merge: m, events };
}

module.exports = { run };
