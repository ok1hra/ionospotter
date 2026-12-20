// ohf-browser gate: OHF decoded in the browser (ohf-palette.js HERE,
// docs/MANUAL.md) the two ways the page feeds WIFILT's receiver
// (web/ohf/ohf-modem.js, the same upstream pin as ionospotter-ohfd):
//   the waterfall — its 8 kHz audio packets (µ-law), USB tuned 200 Hz under
//     the dial (the carrier at 1700 Hz, the slots 200 Hz up: OhfPal.OFF);
//   Fast RX — its 12 kHz IQ made into the same audio by RxDsp.feed (rx.js).
// The air: the C gate's 12 kHz stream (ionospotter-ohf-test --emit) — every
// gear G0–G7, N1–N3 and two beacons, in noise, on the wide carrier and the
// four narrow slots; each way must read every burst the C receiver read.
// Then OHFD (open-hf-2800 0.6's Deep-SNR beacons, ohf-deep.js in its own
// worker as hereStart has it): the reference air of ionospotter-ohfd-test
// --gen (four frames, OHFD30/60/120, down to −25 dB, and a drifting birdie)
// the same two ways — the frames ionospotter-ohfd --deep read, byte for byte.
//
//   node tests/ohf-browser.js <ionospotter-ohf-test> <tests/ohf> <web dir>
//                             [<ionospotter-ohfd-test> <ionospotter-ohfd>]
'use strict';
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const [gate, tdir, web, deepGen, ohfd] = process.argv.slice(2);
const RxDsp = require(path.resolve(web, 'rx-dsp.js'));
const OhfModem = require(path.resolve(web, 'ohf/ohf-modem.js'));
const OFF = 200;

let fails = 0;
const check = (what, ok) => { console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) fails++; };

const out = require('./test-tmp.js').tmpdir('ohf-browser-');        // gone when the gate ends
let a12, want;
{
  execFileSync(path.resolve(gate), [path.resolve(tdir), '--emit', out], { stdio: 'ignore' });
  const buf = fs.readFileSync(path.join(out, 'stream-12k.f32'));
  a12 = new Float32Array(buf.buffer.slice(buf.byteOffset, buf.byteOffset + buf.length));
  want = fs.readFileSync(path.join(out, 'c-decodes.txt'), 'utf8').trim().split('\n').map((l) => l.split(' '))
    .map((f) => `${f[0]} ${f[1]} ${f[3]}`);                    // gear, call, payload ok
}
check(`the C gate's stream: ${(a12.length / 12000).toFixed(1)} s, ${want.length} bursts`, a12.length > 12000 * 30 && want.length >= 10);

// the palette's receiver (ohf-palette.js hereStart)
function decode(push) {
  const rx = new OhfModem.Receiver({ fsAudio: 8000, wide: true, narrowSlots: true,
    narrowSlotsHz: [600, 1150, 1700, 2250].map((x) => x + OFF), wideCarrierHz: 1500 + OFF });
  const got = [];
  const take = (chunk) => { for (const e of rx.push(chunk)) if (e.headerOk) got.push(`${e.header.gearId} ${e.header.callsign} ${e.payloadOk ? 1 : 0}`); };
  push(take);
  take(new Float32Array(8000 * 3));
  return got;
}
const same = (got) => want.every((w) => got.includes(w)) && got.length === want.length;

// the analytic signal of the 12 kHz audio (a 255-tap Hilbert transformer):
// the IQ with the dial at 0 Hz
const HT = 127, h = new Float64Array(2 * HT + 1);
for (let k = -HT; k <= HT; k++) {
  if (k % 2 === 0) continue;
  const win = 0.42 + 0.5 * Math.cos(Math.PI * k / (HT + 1)) + 0.08 * Math.cos(2 * Math.PI * k / (HT + 1));
  h[k + HT] = (2 / (Math.PI * k)) * win;
}
function analytic(a) {
  const n12 = a.length, iq = new Float32Array(2 * n12);
  for (let n = 0; n < n12; n++) {
    let q = 0;
    for (let k = -HT; k <= HT; k += 2) { const j = n - k; if (j >= 0 && j < n12) q += h[k + HT] * a[j]; }
    iq[2 * n] = a[n]; iq[2 * n + 1] = q;
  }
  return iq;
}

// the waterfall: tuned 200 Hz under the dial (everything 200 Hz up), 12 → 8 kHz, µ-law, 20-ms packets
const MU = (x) => {
  const s = Math.sign(x), m = Math.min(1, Math.abs(x));
  const y = s * Math.log1p(255 * m) / Math.log1p(255);
  const q = Math.round(y * 127) / 127;
  return Math.sign(q) * (Math.pow(256, Math.abs(q)) - 1) / 255;
};
function waterfall(iq) {
  const n12 = iq.length / 2, up = new Float32Array(n12);
  let peak = 0;
  for (let n = 0; n < n12; n++) {
    const w = 2 * Math.PI * OFF * n / 12000;
    up[n] = iq[2 * n] * Math.cos(w) - iq[2 * n + 1] * Math.sin(w);
    peak = Math.max(peak, Math.abs(up[n]));
  }
  // 12 → 8 kHz through a windowed-sinc low-pass at 3.6 kHz (the server's WDSP
  // resampler is a proper filter too; a linear interpolation's images broke G7)
  const n8 = Math.floor(n12 * 2 / 3), a8 = new Float32Array(n8), TAP = 48, FC = 3600 / 12000;
  for (let k = 0; k < n8; k++) {
    const t = k * 1.5, c = Math.floor(t);
    let acc = 0;
    for (let i = c - TAP + 1; i <= c + TAP; i++) {
      if (i < 0 || i >= n12) continue;
      const d = t - i, x = 2 * FC * d;
      const sinc = x === 0 ? 1 : Math.sin(Math.PI * x) / (Math.PI * x);
      const win = 0.42 + 0.5 * Math.cos(Math.PI * d / TAP) + 0.08 * Math.cos(2 * Math.PI * d / TAP);
      acc += up[i] * 2 * FC * sinc * win;
    }
    a8[k] = MU((0.7 / peak) * acc);
  }
  return (take) => { for (let k = 0; k < n8; k += 160) take(a8.subarray(k, Math.min(n8, k + 160))); };
}
// Fast RX: the IQ through RxDsp.feed as rx.js does for the OHF palette
const fastRx = (iq) => (take) => {
  const n12 = iq.length / 2, feed = RxDsp.feed(1500, 1450, 1500 + OFF, () => true, (o) => take(Float32Array.from(o)));
  for (let n = 0; n < n12; n += 12) feed.push(iq.subarray(2 * n, 2 * Math.min(n12, n + 12)), Math.min(12, n12 - n));
};

{
  const iq = analytic(a12);
  const w = decode(waterfall(iq));
  check(`the waterfall's 8 kHz µ-law packets: ${w.length} bursts, as the station's C receiver`, same(w));
  if (!same(w)) console.log('    want', want.join(' | '), '\n    got ', w.join(' | '));
  const fr = decode(fastRx(iq));
  check(`Fast RX's IQ through RxDsp.feed: ${fr.length} bursts, as the station's C receiver`, same(fr));
  if (!same(fr)) console.log('    want', want.join(' | '), '\n    got ', fr.join(' | '));
}

// OHFD: the palette's second worker (ohf-palette.js hereStart: bursts off, deep on, the sub-band 200 Hz up)
if (deepGen && ohfd) {
  const gen = path.join(out, 'ohfd-12k.s16');
  execFileSync(path.resolve(deepGen), ['--gen', gen], { stdio: 'ignore' });
  const raw = fs.readFileSync(gen), a = new Float32Array(raw.length / 2);
  for (let i = 0; i < a.length; i++) a[i] = raw.readInt16LE(2 * i) / 32768;
  // stdin the file itself: a replay waits for its scans (from a pipe the helper lets audio go it is behind on)
  const fd = fs.openSync(gen, 'r');
  const dl = execFileSync(path.resolve(ohfd), ['--rate', '12000', '--deep'], { stdio: [fd, 'pipe', 'ignore'], maxBuffer: 1 << 26,
    env: Object.assign({}, process.env, { SKIM_OHFD_SCAN_S: '15' }) }).toString().split('\n').filter((l) => l.startsWith('D\t'));
  fs.closeSync(fd);
  const dwant = dl.map((l) => { const f = l.split('\t'); return `${f[3]} ${f[7]} ${f[12]}`; }).sort();   // tier, call, raw
  check(`the reference air: ${a.length / 12000} s, ionospotter-ohfd --deep read ${dwant.length} frames`, dwant.length === 4);
  const deepDecode = (push) => {
    const rx = new OhfModem.Receiver({ fsAudio: 8000, bursts: false, deep: true, deepCenterHz: 2600 + OFF,
      deepFixedSec: 15 });                     // as the helper's SKIM_OHFD_SCAN_S: the same windows every run
    const got = [];
    const take = (chunk) => { for (const e of rx.push(chunk)) if (e.type === 'ohfd') got.push(`${e.tier} ${e.call} ${e.raw}`); };
    push(take);
    take(new Float32Array(8000 * 3));
    for (const f of rx.dscan.flush()) got.push(`${f.tier} ${f.call} ${f.raw}`);
    return got.sort();
  };
  const dsame = (got) => got.length === dwant.length && dwant.every((x, i) => x === got[i]);
  const iq = analytic(a);
  const t0 = process.cpuUsage();
  const w = deepDecode(waterfall(iq));
  const u = process.cpuUsage(t0);
  check(`OHFD from the waterfall's µ-law: ${w.length} frames, as ionospotter-ohfd (${((u.user + u.system) / 1e6).toFixed(1)} s CPU)`, dsame(w));
  if (!dsame(w)) console.log('    want', dwant.join(' | '), '\n    got ', w.join(' | '));
  const fr = deepDecode(fastRx(iq));
  check(`OHFD from Fast RX's IQ: ${fr.length} frames, as ionospotter-ohfd`, dsame(fr));
  if (!dsame(fr)) console.log('    want', dwant.join(' | '), '\n    got ', fr.join(' | '));
}

console.log(fails ? `ohf-browser: ${fails} failed` : 'ohf-browser: all ok');
process.exit(fails ? 1 : 0);
