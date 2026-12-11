// rtty-synth.js — synthetic RTTY at the waterfall's 8 kHz audio for the RTTY
// palette's gates and bench: the tuned frequency at a 600 Hz tone, the mark
// 85 Hz above it (reversed: below), 45.45 Bd, 1.5 stop bits, continuous
// phase; white noise for an SNR in 2500 Hz; optional flat Rayleigh-like
// fading (a slow complex Gaussian gain), a frequency offset and a slower
// sender (2 stop bits).
//
//   synth(text, snrDb, { reversed, fadeHz, selective, offsetHz, stop, seed, lead, tail })
//     selective: the mark and the space fade each on its own (HF's selective
//     fading, what ATC was made for)
//     → { x: Float32Array, chars: [{ ch, t }] } — t = the start bit's sample
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

const LTR = '\0E\nA SIU\rDRJNFCKTZLWHYPQOBG\0MXV\0', FIG = '\x003\n- \x0787\r$4\',!:(5")2#6019?&\0./;\0';

// text → [{ code, ch }] with LTRS/FIGS where needed (ch '' for a shift)
function codes(text) {
  const c = [{ code: 31, ch: '' }];
  let figs = false;
  for (const ch of text) {
    if (ch === ' ') { c.push({ code: 4, ch: ' ' }); figs = false; continue; }
    let k = LTR.indexOf(ch, 1);
    if (k > 0 && k !== 4) { if (figs) { c.push({ code: 31, ch: '' }); figs = false; } c.push({ code: k, ch }); continue; }
    k = FIG.indexOf(ch, 1);
    if (k > 0) { if (!figs) { c.push({ code: 27, ch: '' }); figs = true; } c.push({ code: k, ch }); }
  }
  return c;
}

function rng(seed) {
  let s = seed >>> 0 || 1;
  const rnd = () => { s = (Math.imul(s, 1103515245) + 12345) & 0x7fffffff; return (s + 0.5) / 0x80000000; };
  const gauss = () => Math.sqrt(-2 * Math.log(rnd())) * Math.cos(2 * Math.PI * rnd());
  return { rnd, gauss };
}

function synth(text, snr, o = {}) {
  const rate = 8000, bit = rate / 45.45, stop = o.stop || 1.5;
  const { gauss } = rng(o.seed || 4242);
  const level = [], chars = [];
  const lead = Math.round((o.lead === undefined ? 1 : o.lead) * rate);
  for (let i = 0; i < lead; i++) level.push(1);
  let acc = level.length;
  for (const { code, ch } of codes(text)) {
    if (ch) chars.push({ ch, t: Math.round(acc) });
    for (let b = 0; b < 7; b++) {
      const v = b === 0 ? 0 : b === 6 ? 1 : (code >> (b - 1)) & 1;
      acc += (b === 6 ? stop : 1) * bit;
      while (level.length < Math.round(acc)) level.push(v);
    }
  }
  const tail = Math.round((o.tail === undefined ? 2 : o.tail) * rate);
  for (let i = 0; i < tail; i++) level.push(1);
  const sd = Math.sqrt(0.5 / Math.pow(10, snr / 10) * (rate / 2) / 2500);
  const x = new Float32Array(level.length);
  // fading: a complex Gaussian gain low-passed to fadeHz (one pole twice), scaled to mean power 1
  const fade = () => {
    const k = 1 - Math.exp(-2 * Math.PI * o.fadeHz / rate);
    const G = new Float32Array(2 * x.length);
    let ar = gauss(), ai = gauss(), br = ar, bi = ai, pw = 0;
    for (let i = 0; i < x.length; i++) {
      ar += k * (gauss() - ar); ai += k * (gauss() - ai);
      br += k * (ar - br); bi += k * (ai - bi);
      G[2 * i] = br; G[2 * i + 1] = bi; pw += br * br + bi * bi;
    }
    const sc = 1 / Math.sqrt(pw / x.length);
    for (let i = 0; i < G.length; i++) G[i] *= sc;
    return G;
  };
  const Gm = o.fadeHz ? fade() : null, Gs = o.fadeHz ? (o.selective ? fade() : Gm) : null;
  let ph = 0;
  for (let i = 0; i < x.length; i++) {
    const mark = level[i] === 1 !== !!o.reversed;
    ph += 2 * Math.PI * ((mark ? 685 : 515) + (o.offsetHz || 0)) / rate;
    const G = level[i] === 1 ? Gm : Gs;
    const s = G ? G[2 * i] * Math.sin(ph) + G[2 * i + 1] * Math.cos(ph) : Math.sin(ph);
    x[i] = s + sd * gauss();
  }
  return { x, chars };
}

// the edit distance over the reference's length
function cer(a, b) {
  const d = Array.from({ length: b.length + 1 }, (_, j) => j);
  for (let i = 1; i <= a.length; i++) {
    let p = d[0]; d[0] = i;
    for (let j = 1; j <= b.length; j++) { const t = d[j]; d[j] = Math.min(d[j] + 1, d[j - 1] + 1, p + (a[i - 1] !== b[j - 1])); p = t; }
  }
  return b.length ? d[b.length] / b.length : a.length ? 1 : 0;
}

module.exports = { synth, codes, cer, rng };
