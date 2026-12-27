// Fast RX gate's page side (tests/fastrx.sh): /ws/fastrx as rx.html uses it.
//   node --experimental-websocket fastrx-client.js PORT
// The simulated board (ionospotter-rp-host --sim-skrf-fast) puts a station
// 700 Hz above the tuned frequency (on B 70° ahead) and a carrier at
// +1500 Hz (9 dB over it; on B 0.8 × at −110°) in each receiver's 12 kHz;
// tuned on 160 m broadband pulses besides (1.5 s every 8 s, 18 dB over the
// noise, B 60° ahead), on 80 m a local noise both antennas hear (6 dB over
// their own, B 0.9 × at −100°).
'use strict';
const port = process.argv[2];
const url = `ws://127.0.0.1:${port}/ws/fastrx`;
let fails = 0;
const check = (what, ok, more) => {
  console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}${more ? ' — ' + more : ''}`);
  if (!ok) { fails++; }
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
// an answer is waited for, not given a fixed time: on CI's shared machine one
// came later than the 200 ms it had (v0.20.1's first build). → ms it took, or
// null after 5 s without it
async function until(cond, ms = 5000) {
  const t0 = performance.now();
  while (!cond()) {
    if (performance.now() - t0 > ms) { return null; }
    await sleep(5);
  }
  return Math.round(performance.now() - t0);
}

function open() {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(url, { headers: { Origin: `http://127.0.0.1:${port}` } });
    ws.binaryType = 'arraybuffer';
    const s = { ws, msgs: [], meters: null, mlog: [], iq: [], arrivals: [], hello: null, lost: 0 };
    ws.onmessage = (e) => {
      if (typeof e.data === 'string') {
        const m = JSON.parse(e.data);
        if (m.type === 'meters') { s.meters = m; s.mlog.push(m); } else { s.msgs.push(m); }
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
  // … taken apart (agent 0.11): the noise independent, so all of it is
  // combining — within (SNR_A + SNR_B) / max, +3 dB for a station heard alike
  const g7 = s.meters || {};
  check('gain: all of it combining, within the bound, nothing cancelled',
        g7.div != null && g7.canc < 0.5 && g7.bound > 2.5 && g7.bound < 3.02 && Math.abs(g7.div + g7.canc - g7.gain) < 0.02 && g7.off == null,
        `gain ${g7.gain}, combining ${g7.div} (bound ${g7.bound}), cancelled ${g7.canc}, best ${g7.best}`);
  // an empty passband: no station on either antenna — no gain (until 0.11 the
  // ratio of two near-zero SNRs)
  send(s, 'f=7030000&mode=gain&lo=-1000&hi=-700');
  await sleep(2500);
  const ge = s.meters || {};
  check('an empty passband: no gain measured', ge.mode === 'gain' && ge.gain == null && ge.div == null,
        `gain ${ge.gain}, SNR ${ge.snr_a} / ${ge.snr_b} / ${ge.snr_y} dB`);
  // 80 m: a local noise both antennas hear — its phase across them lies 170°
  // from the station's, so the weight for the station takes most of it out
  // even before Auto adds its correlation (MVDR, after 2 s of coherence):
  // the gain over what combining can give is the cancelled part
  send(s, 'f=3530000&mode=gain&lo=550&hi=850');
  await sleep(5000);
  const g8 = s.meters || {};
  check('a local noise: the gain over the bound cancelled, within what one weight gives',
        g8.gain > g8.bound + 0.5 && g8.canc >= 1 && Math.abs(g8.div - g8.bound) < 0.02 && g8.best >= g8.gain - 1 && g8.off == null,
        `gain ${g8.gain}, combining ${g8.div} (bound ${g8.bound}), cancelled ${g8.canc}, best ${g8.best}, coherence ${g8.coh_noise}${g8.corr ? ', MVDR' : ''}`);
  // 160 m: broadband pulses from near the station's direction — a pulse
  // teaches nothing (the weight holds), never nulled, the gain kept (learnt,
  // 2026-12-15: 26 meters of 169 with a null, the gain down to −0.35 dB, the
  // weight's phase over 355°)
  send(s, 'f=1830000&mode=gain&lo=550&hi=850');
  await sleep(2500);
  const k0 = s.mlog.length;
  await sleep(17000);
  const ml = s.mlog.slice(k0).filter((m) => m.mode === 'gain');
  const held = ml.filter((m) => m.pulse).length, corr = ml.filter((m) => m.corr).length;
  const gs = ml.map((m) => m.gain).filter((v) => v != null);
  const ws = ml.map((m) => m.w_deg).filter((v) => v != null);
  const wSpan = ws.length ? Math.max(...ws) - Math.min(...ws) : NaN;
  check('pulses: held (nothing learnt), never nulled, the gain and the weight steady',
        ml.length > 100 && held >= 4 && corr === 0 && gs.length > 0.9 * ml.length && Math.min(...gs) >= 1.5 && wSpan < 10,
        `${ml.length} meters, ${held} held for a pulse, ${corr} with a null, gain ${Math.min(...gs).toFixed(2)}…${Math.max(...gs).toFixed(2)} dB, the weight's phase over ${wSpan.toFixed(1)}°`);
  // the ping
  send(s, 'p=7');
  const pong = await until(() => last(s, 'pong'));
  check('a ping answered', (last(s, 'pong') || {}).p === 7, pong == null ? 'nothing in 5 s' : `${pong} ms`);
  // four receivers, the fifth refused
  const more = [];
  for (let i = 0; i < 4; i++) {
    const o = await open();
    send(o, `f=${14025000 + 1000 * i}&mode=gain&lo=-150&hi=150`);
    more.push(o);
  }
  await until(() => more.every((o) => last(o, 'tuned') || last(o, 'error')));
  const took = more.map((o) => (last(o, 'tuned') || {}).rx);
  const err = more.map((o) => (last(o, 'error') || {}).why);
  check('three more take receivers 1–3, the fifth page is refused (busy)',
        JSON.stringify(took.slice(0, 3)) === '[1,2,3]' && err[3] === 'busy', `rx ${JSON.stringify(took)}, errors ${JSON.stringify(err)}`);
  more.forEach((o) => o.ws.close());
  send(s, 'off');
  await until(() => (last(s, 'tuned') || {}).rx === null);
  check('off: the receiver given back', (last(s, 'tuned') || {}).rx === null);
  s.ws.close();
  await sleep(500);
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.log('  FAIL ' + e.message); process.exit(1); });
