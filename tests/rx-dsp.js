// Fast RX's sound in the browser (web/rx-dsp.js), without a browser:
//   node tests/rx-dsp.js web/rx-dsp.js
// the channel filters (CW keeps its width, SSB the right sideband and the
// tone where it belongs), their delay, and the jitter buffer under a link
// that jitters: no gap once it plays, the buffer at its target.
'use strict';
const { Rx, groupDelay } = require(require('path').resolve(process.argv[2]));

let fails = 0;
const check = (what, ok, more) => {
  console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}${more ? ' — ' + more : ''}`);
  if (!ok) { fails++; }
};
const FS = 48000;

// IQ of tones (f Hz, amplitude a) at 12 kHz, n samples from sample t0
function tones(list, n, t0 = 0) {
  const iq = new Float32Array(2 * n);
  for (let k = 0; k < n; k++) {
    for (const [f, a] of list) {
      const ph = 2 * Math.PI * f * (t0 + k) / 12000;
      iq[2 * k] += a * Math.cos(ph);
      iq[2 * k + 1] += a * Math.sin(ph);
    }
  }
  return iq;
}

// the output's power at f (a DFT bin over the last n samples) and in all
function bin(out, f, n = 16384) {
  const a = out.length - n;
  let re = 0, im = 0, all = 0;
  for (let k = 0; k < n; k++) {
    const w = 0.5 - 0.5 * Math.cos(2 * Math.PI * (k + 0.5) / n);
    re += w * out[a + k] * Math.cos(2 * Math.PI * f * k / FS);
    im += w * out[a + k] * Math.sin(2 * Math.PI * f * k / FS);
    all += out[a + k] * out[a + k];
  }
  return { db: 10 * Math.log10((re * re + im * im) / (n * n) + 1e-30), rms: Math.sqrt(all / n) };
}

// a receiver fed `list` for s seconds, its output (the AGC held still: a
// fixed gain, so levels compare)
function run(mode, bw, list, s = 1.5, setup) {
  const rx = new Rx(FS);
  rx.setMode(mode, bw, 600, 150);
  if (setup) setup(rx);
  const out = new Float32Array(Math.round(s * FS));
  const iq = tones(list, Math.round(s * 12000));
  rx.push(iq, iq.length / 2, 0);
  rx.target = iq.length / 2 - 40;              // all of it in hand: played through
  rx.agc = 0.05;
  const agcHold = rx.demod.bind(rx);
  rx.demod = (i, q) => { const a = rx.agc; const o = agcHold(i, q); rx.agc = a; return o; };
  rx.render(out, out.length);
  return out;
}

// CW 250 Hz: a station on the frequency, another 400 Hz off
{
  const inside = bin(run('cw', 250, [[30, 0.01]]), 630).db;
  const outside = bin(run('cw', 250, [[400, 0.01]]), 1000).db;
  check('CW 250 Hz: 400 Hz off ≥ 40 dB down', inside - outside >= 40, `${(inside - outside).toFixed(1)} dB`);
  const rx = new Rx(FS);
  rx.setMode('cw', 250, 600, 0);
  check('CW 250 Hz: the filter delays ≤ 5 ms', rx.delayS <= 0.005, `${(1000 * rx.delayS).toFixed(2)} ms`);
  rx.setMode('cw', 50, 600, 0);
  check('CW 50 Hz: ≤ 20 ms (the waterfall\'s FIR: 132)', rx.delayS <= 0.020, `${(1000 * rx.delayS).toFixed(2)} ms`);
}
// USB / LSB: the sideband and the tone's place (the output's power in all)
{
  const pw = (out) => 20 * Math.log10(bin(out, 0).rms + 1e-30);
  const u = pw(run('usb', 2700, [[1000, 0.01]])), um = pw(run('usb', 2700, [[-1000, 0.01]]));
  check('USB: −1000 Hz ≥ 60 dB under +1000 Hz', u - um >= 60, `${(u - um).toFixed(1)} dB`);
  const uf = bin(run('usb', 2700, [[1000, 0.01]]), 1000).db, uo = bin(run('usb', 2700, [[1000, 0.01]]), 1300).db;
  check('USB: +1000 Hz heard at 1000 Hz', uf - uo >= 30, `${(uf - uo).toFixed(1)} dB over 1300 Hz`);
  const l = pw(run('lsb', 2700, [[-1000, 0.01]])), lm = pw(run('lsb', 2700, [[1000, 0.01]]));
  check('LSB: +1000 Hz ≥ 60 dB under −1000 Hz', l - lm >= 60, `${(l - lm).toFixed(1)} dB`);
  const near = pw(run('usb', 2700, [[-300, 0.01]]));
  check('USB: −300 Hz (450 Hz past the edge) ≥ 35 dB down', u - near >= 35, `${(u - near).toFixed(1)} dB`);
  const off = pw(run('usb', 2700, [[4500, 0.01]]));
  check('USB: 4.5 kHz (past the passband) ≥ 60 dB down', u - off >= 60, `${(u - off).toFixed(1)} dB`);
  const rx = new Rx(FS);
  rx.setMode('usb', 2700, 600, 150);
  check('SSB 2.7 kHz: the filter delays ≤ 2 ms (the waterfall\'s FIR: 16.5)', rx.delayS <= 0.002,
        `${(1000 * rx.delayS).toFixed(2)} ms at 100 Hz into its passband`);
}
// AM: a carrier with 1 kHz on it
{
  const n = 18000, iq = new Float32Array(2 * n);
  for (let k = 0; k < n; k++) {
    const m = 0.01 * (1 + 0.5 * Math.cos(2 * Math.PI * 1000 * k / 12000));
    iq[2 * k] = m; iq[2 * k + 1] = 0;
  }
  const rx = new Rx(FS);
  rx.setMode('am', 6000, 600, 0);
  rx.push(iq, n, 0);
  rx.target = n - 40;
  const out = new Float32Array(FS);
  rx.render(out, out.length);
  const a = bin(out, 1000).db, b = bin(out, 1700).db;
  check('AM: the 1 kHz modulation heard', a - b >= 30, `${(a - b).toFixed(1)} dB over 1.7 kHz`);
}
// the delay end to end: a key-down's arrival → half its level out
{
  const rx = new Rx(FS);
  rx.setMode('cw', 250, 600, 0);
  rx.target = 0.012 * 12000;                     // 12 ms of buffer
  rx.agc = 0.005;
  const hold = rx.demod.bind(rx);
  rx.demod = (i, q) => { const o = hold(i, q); rx.agc = 0.005; return o; };
  const out = [];
  const blk = new Float32Array(128);
  // 1 ms packets at real time; the card pulls 128 frames as they are due
  let sent = 0, played = 0, keyAt = null, heardAt = null;
  for (let ms = 0; ms < 600; ms++) {
    const on = ms >= 300;
    const iq = tones(on ? [[0, 0.004]] : [], 12, sent);
    if (on && keyAt === null) keyAt = ms;
    rx.push(iq, 12, sent);
    sent += 12;
    while ((played + 128) / FS * 1000 <= ms + 1) {
      rx.render(blk, 128);
      for (const v of blk) out.push(v);
      played += 128;
    }
  }
  let peak = 0;
  for (let k = out.length - 4800; k < out.length; k++) peak = Math.max(peak, Math.abs(out[k]));
  for (let k = Math.floor(keyAt * FS / 1000); k < out.length; k++) {
    if (Math.abs(out[k]) >= peak / 2) { heardAt = k / FS * 1000; break; }
  }
  const d = heardAt - keyAt;
  check('a key-down heard ≤ 12 ms (buffer) + 6 ms after it came', d > 0 && d <= 18,
        `${d.toFixed(1)} ms (filter ${(1000 * rx.delayS).toFixed(1)} ms, resampler 0.7, the card's block 2.7)`);
}
// the jitter buffer: 1 ms packets arriving up to 8 ms late, a 15 ms target
{
  const rx = new Rx(FS);
  rx.setMode('usb', 2700, 600, 150);
  rx.target = 0.015 * 12000;
  let seed = 7;
  const rnd = () => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed / 0x7fffffff; };
  // over TCP the order holds: a late packet holds up the ones behind it
  const due = [];
  for (let p = 0, last = 0; p < 20000; p++) { last = Math.max(last, p + 8 * rnd() * rnd()); due.push({ at: last, p }); }
  const blk = new Float32Array(128);
  let played = 0, qi = 0, fills = [], started = null;
  const iq = tones([[1000, 0.01]], 12);
  for (let t = 0; t < 20000; t += 0.25) {
    while (qi < due.length && due[qi].at <= t) { rx.push(iq, 12, due[qi].p * 12); qi++; }
    while ((played + 128) / FS * 1000 <= t) {
      rx.render(blk, 128);
      played += 128;
      if (rx.playing && started === null) started = rx.under;
      if (t > 2000) fills.push(rx.stats().fill_ms);
    }
  }
  fills.sort((a, b) => a - b);
  const med = fills[fills.length >> 1];
  const st = rx.stats();
  check('a jittering link (≤ 8 ms late): no gap once playing', st.under - started === 0, `under-runs ${st.under - started}`);
  check('… the buffer at its target (15 ms)', Math.abs(med - 15) < 3, `median ${med.toFixed(1)} ms, ratio ${st.ratio.toFixed(4)}`);
}
// the 1 ms packets' order lost: a gap filled by the index
{
  const rx = new Rx(FS);
  rx.push(new Float32Array(24), 12, 0);
  rx.push(new Float32Array(24), 12, 36);
  check('a lost packet: its samples counted, the timeline kept', rx.drops === 24 && rx.w === 48, `drops ${rx.drops}, w ${rx.w}`);
}
console.log(`rx-dsp: ${fails} failed`);
process.exit(fails ? 1 : 0);
