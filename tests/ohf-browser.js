// ohf-browser gate: OHF decoded in the browser (ohf-palette.js HERE,
// docs/MANUAL.md) the two ways the page feeds WIFILT's receiver
// (web/ohf/ohf-modem.js, the same upstream pin as ionospotter-ohfd):
//   the waterfall — its 8 kHz audio packets (µ-law), USB tuned 200 Hz under
//     the dial (the carrier at 1700 Hz, the slots 200 Hz up: OhfPal.OFF);
//   Fast RX — its 12 kHz IQ made into the same audio by RxDsp.feed (rx.js).
// The air: the C gate's 12 kHz stream (ionospotter-ohf-test --emit) — every
// gear G0–G7, N1–N3 and two beacons, in noise, on the wide carrier and the
// four narrow slots; each way must read every burst the C receiver read.
//
//   node tests/ohf-browser.js <ionospotter-ohf-test> <tests/ohf> <web dir>
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const { execFileSync } = require('child_process');

const [gate, tdir, web] = process.argv.slice(2);
const RxDsp = require(path.resolve(web, 'rx-dsp.js'));
const OhfModem = require(path.resolve(web, 'ohf/ohf-modem.js'));
const OFF = 200;

let fails = 0;
const check = (what, ok) => { console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) fails++; };

const out = fs.mkdtempSync(path.join(os.tmpdir(), 'ohf-browser-'));
let a12, want;
try {
  execFileSync(path.resolve(gate), [path.resolve(tdir), '--emit', out], { stdio: 'ignore' });
  const buf = fs.readFileSync(path.join(out, 'stream-12k.f32'));
  a12 = new Float32Array(buf.buffer.slice(buf.byteOffset, buf.byteOffset + buf.length));
  want = fs.readFileSync(path.join(out, 'c-decodes.txt'), 'utf8').trim().split('\n').map((l) => l.split(' '))
    .map((f) => `${f[0]} ${f[1]} ${f[3]}`);                    // gear, call, payload ok
} finally { fs.rmSync(out, { recursive: true, force: true }); }
const n12 = a12.length;
check(`the C gate's stream: ${(n12 / 12000).toFixed(1)} s, ${want.length} bursts`, n12 > 12000 * 30 && want.length >= 10);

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
const iq = new Float32Array(2 * n12);
for (let n = 0; n < n12; n++) {
  let q = 0;
  for (let k = -HT; k <= HT; k += 2) { const j = n - k; if (j >= 0 && j < n12) q += h[k + HT] * a12[j]; }
  iq[2 * n] = a12[n]; iq[2 * n + 1] = q;
}

// the waterfall: tuned 200 Hz under the dial (everything 200 Hz up), 12 → 8 kHz, µ-law, 20-ms packets
const MU = (x) => {
  const s = Math.sign(x), m = Math.min(1, Math.abs(x));
  const y = s * Math.log1p(255 * m) / Math.log1p(255);
  const q = Math.round(y * 127) / 127;
  return Math.sign(q) * (Math.pow(256, Math.abs(q)) - 1) / 255;
};
const up = new Float32Array(n12);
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
const w = decode((take) => { for (let k = 0; k < n8; k += 160) take(a8.subarray(k, Math.min(n8, k + 160))); });
check(`the waterfall's 8 kHz µ-law packets: ${w.length} bursts, as the station's C receiver`, same(w));
if (!same(w)) console.log('    want', want.join(' | '), '\n    got ', w.join(' | '));

// Fast RX: the IQ through RxDsp.feed as rx.js does for the OHF palette
const fr = decode((take) => {
  const feed = RxDsp.feed(1500, 1450, 1500 + OFF, () => true, (o) => take(Float32Array.from(o)));
  for (let n = 0; n < n12; n += 12) feed.push(iq.subarray(2 * n, 2 * Math.min(n12, n + 12)), Math.min(12, n12 - n));
});
check(`Fast RX's IQ through RxDsp.feed: ${fr.length} bursts, as the station's C receiver`, same(fr));
if (!same(fr)) console.log('    want', want.join(' | '), '\n    got ', fr.join(' | '));

console.log(fails ? `ohf-browser: ${fails} failed` : 'ohf-browser: all ok');
process.exit(fails ? 1 : 0);
