// Fast RX gate's page side (tests/fastrx.sh): /ws/fastrx as rx.html uses it.
//   node --experimental-websocket fastrx-client.js PORT
// The simulated board (ionospotter-rp-host --sim-skrf-fast) puts a station
// 700 Hz above the tuned frequency (on B 70° ahead) and a carrier at
// +1500 Hz (9 dB over it; on B 0.8 × at −110°) in each receiver's 12 kHz.
'use strict';
const port = process.argv[2];
const url = `ws://127.0.0.1:${port}/ws/fastrx`;
let fails = 0;
const check = (what, ok, more) => {
  console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}${more ? ' — ' + more : ''}`);
  if (!ok) { fails++; }
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function open() {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(url, { headers: { Origin: `http://127.0.0.1:${port}` } });
    ws.binaryType = 'arraybuffer';
    const s = { ws, msgs: [], meters: null, iq: [], arrivals: [], hello: null, lost: 0 };
    ws.onmessage = (e) => {
      if (typeof e.data === 'string') {
        const m = JSON.parse(e.data);
        if (m.type === 'meters') { s.meters = m; } else { s.msgs.push(m); }
        if (m.type === 'hello') { s.hello = m; resolve(s); }
        return;
      }
      const d = new DataView(e.data);
      if (d.getUint8(0) !== 6) { return; }
      const shift = d.getUint8(3), n = d.getUint16(8, true);
      if (d.getUint8(2) & 1) { s.lost++; }
      const k = Math.pow(2, shift) / 8388608;
      for (let i = 0; i < n; i++) {
        s.iq.push(d.getInt16(12 + 4 * i, true) * k, d.getInt16(14 + 4 * i, true) * k);
      }
      s.arrivals.push(performance.now());
    };
    ws.onerror = (e) => reject(new Error('socket: ' + (e.message || 'error')));
    ws.onclose = (e) => { s.closed = e.reason || e.code; if (!s.hello) { reject(new Error('closed ' + s.closed)); } };
  });
}
const send = (s, t) => s.ws.send(t);
const last = (s, type) => s.msgs.filter((m) => m.type === type).pop();

// the power of the last n samples at f Hz (a single DFT bin, Hann)
function tone(iq, f, n = 4096) {
  const a = iq.length / 2 - n;
  let re = 0, im = 0;
  for (let k = 0; k < n; k++) {
    const w = 0.5 - 0.5 * Math.cos(2 * Math.PI * (k + 0.5) / n);
    const ph = -2 * Math.PI * f * k / 12000;
    const x = iq[2 * (a + k)], y = iq[2 * (a + k) + 1];
    re += w * (x * Math.cos(ph) - y * Math.sin(ph));
    im += w * (x * Math.sin(ph) + y * Math.cos(ph));
  }
  return 10 * Math.log10((re * re + im * im) / n / n + 1e-30);
}

(async () => {
  const s = await open();
  check('hello: 4 receivers at 12 kHz', s.hello.receivers === 4 && s.hello.rate === 12000, JSON.stringify(s.hello));
  // antenna A alone: the reference levels
  send(s, 'f=7030000&mode=a&lo=150&hi=3000');
  await sleep(1500);
  const t = last(s, 'tuned');
  check('tuned on receiver 0', t && t.rx === 0 && t.hz === 7030000, JSON.stringify(t));
  const aSt = tone(s.iq, 700), aCr = tone(s.iq, 1500);
  check('A: the station at +700 Hz, the carrier 9 dB over it', Math.abs(aCr - aSt - 8.9) < 1.5,
        `station ${aSt.toFixed(1)} dB, carrier ${aCr.toFixed(1)} dB`);
  // the cadence: a packet a millisecond, 12 samples each — over 3 s, as the
  // simulated board makes its samples by the clock and a busy machine (CI)
  // has it catch up in bursts
  const n0 = s.arrivals.length, q0 = s.iq.length, t0 = performance.now();
  await sleep(3000);
  const secs = (performance.now() - t0) / 1000;
  const per = (s.arrivals.length - n0) / secs, rate = (s.iq.length - q0) / 2 / secs;
  const gaps = [];
  for (let i = n0 + 1; i < s.arrivals.length; i++) { gaps.push(s.arrivals[i] - s.arrivals[i - 1]); }
  gaps.sort((x, y) => x - y);
  const p99 = gaps[Math.floor(gaps.length * 0.99)] || 0;
  check('12 kHz in packets of about a millisecond', rate > 8400 && rate < 15600 && Math.abs(rate / per - 12) < 0.5,
        `${per.toFixed(0)} packets/s, ${rate.toFixed(0)} samples/s, 99 % within ${p99.toFixed(1)} ms`);
  // null: the carrier goes, the station stays
  send(s, 'f=7030000&mode=null&lo=150&hi=3000');
  await sleep(3000);
  const nSt = tone(s.iq, 700), nCr = tone(s.iq, 1500);
  check('null: the carrier ≥ 20 dB down against A', aCr - nCr >= 20, `carrier ${(nCr - aCr).toFixed(1)} dB`);
  check('null: the station kept (≥ −3 dB against A)', nSt - aSt >= -3, `station ${(nSt - aSt).toFixed(1)} dB`);
  check('null: its meters', s.meters && s.meters.mode === 'null' && s.meters.drop > 3, JSON.stringify(s.meters));
  // gain: the station's passband alone (MRC: +3 dB in theory)
  send(s, 'f=7030000&mode=gain&lo=550&hi=850');
  await sleep(3000);
  check('gain: ≥ +2 dB over the better antenna, measured', s.meters && s.meters.mode === 'gain' && s.meters.gain >= 2,
        s.meters ? `gain ${s.meters.gain} dB, estimate ${s.meters.est} dB` : 'no meters');
  // the ping
  send(s, 'p=7');
  await sleep(200);
  check('a ping answered', (last(s, 'pong') || {}).p === 7);
  // four receivers, the fifth refused
  const more = [];
  for (let i = 0; i < 4; i++) {
    const o = await open();
    send(o, `f=${14025000 + 1000 * i}&mode=gain&lo=-150&hi=150`);
    more.push(o);
  }
  await sleep(800);
  const took = more.map((o) => (last(o, 'tuned') || {}).rx);
  const err = more.map((o) => (last(o, 'error') || {}).why);
  check('three more take receivers 1–3, the fifth page is refused (busy)',
        JSON.stringify(took.slice(0, 3)) === '[1,2,3]' && err[3] === 'busy', `rx ${JSON.stringify(took)}, errors ${JSON.stringify(err)}`);
  more.forEach((o) => o.ws.close());
  send(s, 'off');
  await sleep(500);
  check('off: the receiver given back', (last(s, 'tuned') || {}).rx === null);
  s.ws.close();
  await sleep(500);
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.log('  FAIL ' + e.message); process.exit(1); });
