// jtty-browser gate: JTTY decoded in the browser (jtty-palette.js HERE,
// docs/MANUAL.md) the two ways the page feeds WIFILT's receiver
// (web/jtty/jtty-modem.js, the same WSJT-X pin as ionospotter-jttyd):
//   the waterfall — its 8 kHz audio packets (µ-law), USB on the dial;
//   Fast RX — its 12 kHz IQ made into USB audio by RxDsp.feed (rx-dsp.js).
// WSJT-X's own modulator (ionospotter-sjtty) makes the transmission, at
// 1500 Hz, −10 dB in 2500 Hz; each way must bring the message back whole.
//
//   node tests/jtty-browser.js <ionospotter-sjtty> <web dir>
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const { execFileSync } = require('child_process');

const [sjtty, web] = process.argv.slice(2);
const RxDsp = require(path.resolve(web, 'rx-dsp.js'));
const JttyModem = require(path.resolve(web, 'jtty/jtty-modem.js'));
const MSG = 'CQ CQ DE OK1HRA OK1HRA K';

let fails = 0;
const check = (what, ok) => { console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) fails++; };

// the transmission (as the jtty gate makes it)
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'jtty-browser-'));
execFileSync(path.resolve(sjtty), [MSG, '1500', '0.5', '0.0', '1', '384', '1', '-10'], { cwd: dir, stdio: 'ignore' });
const wav = fs.readFileSync(path.join(dir, '000000_000001.wav'));
fs.rmSync(dir, { recursive: true, force: true });
const n12 = (wav.length - 44) >> 1;
const a12 = new Float32Array(n12);
for (let i = 0; i < n12; i++) a12[i] = wav.readInt16LE(44 + 2 * i) / 32768;
check(`sjtty made ${(n12 / 12000).toFixed(1)} s of audio`, n12 > 12000 * 5);

function decode(push) {
  const rx = new JttyModem.Receiver({});
  const got = new Map();
  push((chunk) => { for (const u of rx.push(chunk)) got.set(u.id, u); });
  for (const u of rx.push(new Float32Array(8000 * 4))) got.set(u.id, u);   // 4 s more: the end flushed
  return [...got.values()];
}
const whole = (ms) => ms.find((u) => u.text.trim() === MSG && Math.abs(u.audioHz - 1500) < 20);

// the waterfall: 12 → 8 kHz, µ-law (G.711), 20-ms packets
const MU = (x) => {
  const s = Math.sign(x), m = Math.min(1, Math.abs(x));
  const y = s * Math.log1p(255 * m) / Math.log1p(255);
  const q = Math.round(y * 127) / 127;                                      // 8 bits
  return Math.sign(q) * (Math.pow(256, Math.abs(q)) - 1) / 255;
};
const n8 = Math.floor(n12 * 2 / 3), a8 = new Float32Array(n8);
for (let k = 0; k < n8; k++) {
  const t = k * 1.5, i = Math.floor(t), f = t - i;
  a8[k] = MU(0.5 * ((a12[i] || 0) * (1 - f) + (a12[i + 1] || 0) * f));
}
const w = decode((take) => { for (let k = 0; k < n8; k += 160) take(a8.subarray(k, Math.min(n8, k + 160))); });
check(`the waterfall's 8 kHz µ-law packets: "${MSG}" back (${w.map((u) => `${u.audioHz} Hz "${u.text}"`).join('; ')})`, !!whole(w));

// Fast RX: the receiver's IQ — the analytic signal of the USB audio, the
// dial at 0 Hz (a 255-tap Hilbert transformer), 12 samples a datagram —
// made into USB audio by RxDsp.feed as rx.js does for the palette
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
const f = decode((take) => {
  const feed = RxDsp.feed(1650, 1400, 1650, () => true, (out) => take(Float32Array.from(out)));
  for (let n = 0; n < n12; n += 12) feed.push(iq.subarray(2 * n, 2 * Math.min(n12, n + 12)), Math.min(12, n12 - n));
});
check(`Fast RX's IQ through RxDsp.feed (USB): "${MSG}" back (${f.map((u) => `${u.audioHz} Hz "${u.text}"`).join('; ')})`, !!whole(f));

// the same feed as CW's (a 600 Hz tone, ± 650 Hz) does not reach 1500 Hz: the
// JTTY palette needs its own
const c = decode((take) => {
  const feed = RxDsp.feed(0, 650, 600, () => true, (out) => take(Float32Array.from(out)));
  for (let n = 0; n < n12; n += 12) feed.push(iq.subarray(2 * n, 2 * Math.min(n12, n + 12)), Math.min(12, n12 - n));
});
check('the CW feed (± 650 Hz around the tuned frequency) hears none of it', !whole(c));

console.log(fails ? `jtty-browser: ${fails} failed` : 'jtty-browser: all ok');
process.exit(fails ? 1 : 0);
