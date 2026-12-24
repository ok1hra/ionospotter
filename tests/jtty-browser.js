// jtty-browser gate: JTTY decoded in the browser (jtty-palette.js HERE,
// docs/MANUAL.md) the two ways the page feeds WIFILT's receiver
// (web/jtty/jtty-modem.js, the same WSJT-X pin as ionospotter-jttyd):
//   the waterfall — its 8 kHz audio packets (µ-law), USB on the dial;
//   Fast RX — its 12 kHz IQ made into USB audio by RxDsp.feed (rx-dsp.js).
// WSJT-X's own modulator (ionospotter-sjtty) makes the transmission, at
// 1500 Hz, −10 dB in 2500 Hz; each way must bring the message back whole.
// Then the band the station searches (200–2800 Hz, the palette's own setting):
// stations over all of it at once, among them two in the fixed channels —
// the first of the two used to stop the receiver for good (until WSJT-X
// v3.3.0-beta14's port). And the palette's sender rule, the station's.
//
//   node tests/jtty-browser.js <ionospotter-sjtty> <web dir>
'use strict';
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const [sjtty, web] = process.argv.slice(2);
const RxDsp = require(path.resolve(web, 'rx-dsp.js'));
const JttyModem = require(path.resolve(web, 'jtty/jtty-modem.js'));
const MSG = 'CQ CQ DE OK1HRA OK1HRA K';

let fails = 0;
const check = (what, ok) => { console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) fails++; };

// the transmission (as the jtty gate makes it)
const dir = require('./test-tmp.js').tmpdir('jtty-browser-');       // gone when the gate ends
execFileSync(path.resolve(sjtty), [MSG, '1500', '0.5', '0.0', '1', '384', '1', '-10'], { cwd: dir, stdio: 'ignore' });
const wav = fs.readFileSync(path.join(dir, '000000_000001.wav'));
const n12 = (wav.length - 44) >> 1;
const a12 = new Float32Array(n12);
for (let i = 0; i < n12; i++) a12[i] = wav.readInt16LE(44 + 2 * i) / 32768;
check(`sjtty made ${(n12 / 12000).toFixed(1)} s of audio`, n12 > 12000 * 5);

// the palette's own settings, read from it
const vm = require('vm');
const src = fs.readFileSync(path.resolve(web, 'jtty-palette.js'), 'utf8');
const cfgText = /config: (\{ searchLowHz[^}]*\})/.exec(src);
check('the palette searches 200–2800 Hz, as the station', !!cfgText && /searchLowHz: 200, searchHighHz: 2800/.test(cfgText[1]));
const CONFIG = vm.runInNewContext(`(${cfgText ? cfgText[1] : '{}'})`);
const senderOf = vm.runInNewContext(`${src}\nJttyPal.senderOf`, { localStorage: { getItem: () => null, setItem() {} }, console });

function decode(push, config = CONFIG) {
  const rx = new JttyModem.Receiver(config);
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

// the whole band: WSJT-X's modulator at each frequency, all on the air at once
const F = [260, 620, 1300, 1500, 1720, 2100, 2650];
const sum = new Float32Array(8000 * 12);
F.forEach((hz, i) => {
  execFileSync(path.resolve(sjtty), [`CQ OK1H${'ABCDEFG'[i]}A CQ`, String(hz), '0', '0.0', '0', '384', '1', '99'], { cwd: dir, stdio: 'ignore' });
  const b = fs.readFileSync(path.join(dir, '000000_000001.wav')), n = (b.length - 44) >> 1;
  const at = 4000 + 1300 * i;
  let peak = 1;
  for (let k = 0; k < n; k++) peak = Math.max(peak, Math.abs(b.readInt16LE(44 + 2 * k)));
  // 12 → 8 kHz: a windowed sinc at 3.6 kHz (linear would alias at 2650 Hz)
  for (let k = 0; at + k < sum.length && 1.5 * k < n; k++) {
    const t = 1.5 * k, i0 = Math.floor(t);
    let s = 0;
    for (let j = Math.max(0, i0 - 24); j <= Math.min(n - 1, i0 + 24); j++) {
      const d = t - j, a = Math.PI * 0.6 * d;
      s += b.readInt16LE(44 + 2 * j) * 0.6 * (d === 0 ? 1 : Math.sin(a) / a) * (0.5 + 0.5 * Math.cos(Math.PI * d / 25));
    }
    sum[at + k] += 0.1 * s / peak;
  }
});
const all = decode((take) => { for (let k = 0; k < sum.length; k += 1600) take(sum.subarray(k, k + 1600)); });
check(`seven stations over 260–2650 Hz at once, each once (${all.map((u) => `${u.audioHz} "${u.text}"`).join('; ')})`,
  all.length === F.length && F.every((hz, i) => all.some((u) => u.text.trim() === `CQ OK1H${'ABCDEFG'[i]}A CQ` && Math.abs(u.audioHz - hz) < 3)));

// the sender: the same answers as skim_jtty_sender (src/jtty_test.c)
const SENDERS = [
  ['CQ CQ DE OK1HRA OK1HRA K', true, 'OK1HRA'], ['WB9XYZ DE KA1ABC', true, 'KA1ABC'], ['CQ KA1ABC CQ', true, 'KA1ABC'],
  ['CQ TEST OK1ABC OK1ABC', true, 'OK1ABC'], ['TU KA1ABC CQ', true, 'KA1ABC'], ['599 057', true, ''], ['CQ CQ', true, ''],
  ['EI5DS DE OK7P', false, ''], ['EI5DS DE OK7PM 73', false, 'OK7PM'], ['CQ CQ I4K', false, ''],
  ['OK1HRA: GOOD EVENING ALL', true, 'OK1HRA'], ['OK1HRA: TU KA1ABC CQ', true, 'OK1HRA'], ['OK1HRA: C', false, ''],
  ['QTH: PRAGUE', true, ''], ['OK2PDH PD1ADA +12 OPR GEERT', true, 'PD1ADA'], ['W8KMX WA8ZKR TOO BROKEN UP', false, 'WA8ZKR'],
  ['OK1HRA OK1HRA OK2ABC', true, 'OK2ABC'], ['K1ABC K1ABC', true, 'K1ABC'], ['OK2PDH PD1ADA 73 DE JOE', true, 'PD1ADA'],
  ['OK2PDH 100W 40M', true, ''], ['OK2PDH 5NN JN79', true, ''], ['TNX OK2PDH PD1ADA', true, ''],
  ['OK1HRA OK1HRA', false, ''], ['OK1HRA OK1HRA D', false, ''], ['OK1HRA OK3XYZ DE OK2A', false, ''],
  ['OK2PDH PD1ADA ', false, ''], ['OK2PDH PD1ADA R', false, 'PD1ADA'],
];
const bad = SENDERS.filter(([t, w, want]) => senderOf(t, w) !== want).map(([t, w, want]) => `"${t}" ${w}: ${senderOf(t, w)}, not ${want}`);
check(`the palette's sender rule is the station's (${SENDERS.length} texts)${bad.length ? `: ${bad.join('; ')}` : ''}`, !bad.length);

console.log(fails ? `jtty-browser: ${fails} failed` : 'jtty-browser: all ok');
process.exit(fails ? 1 : 0);
