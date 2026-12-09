// The waterfall's listeners (tests/wf-listen.sh): /ws/waterfall as the page
// listens, from this machine (no seats).
//   node --experimental-websocket wf-listen-client.js PORT many N
//     N listeners at once, each its µ-law at ~8 kB/s, none refused
//   node --experimental-websocket wf-listen-client.js PORT cap
//     (the spotter run with SKIM_WF_AUDIO_SLOW_US: a costly listener) one
//     more only while measured room is left: 1 and 2 come, the 3rd is
//     refused, a retune of one already listening is not
'use strict';
const [port, what, nArg] = process.argv.slice(2);
const url = `ws://127.0.0.1:${port}/ws/waterfall`;
const AF = 7045500;
let fails = 0;
const check = (w, ok, more) => {
  console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${w}${more ? ' — ' + more : ''}`);
  if (!ok) { fails++; }
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function open() {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(url, { headers: { Origin: `http://127.0.0.1:${port}` } });
    ws.binaryType = 'arraybuffer';
    const s = { ws, bytes: 0, errors: [] };
    ws.onmessage = (e) => {
      if (typeof e.data === 'string') {
        const m = JSON.parse(e.data);
        if (m.type === 'hello') { ws.send('band=0&w=200&rate=5'); resolve(s); }
        if (m.type === 'audio' && m.error) { s.errors.push(m.error); }
        return;
      }
      const d = new DataView(e.data);
      if (d.getUint8(0) === 4) { s.bytes += d.getUint16(2, true); }
    };
    ws.onerror = (e) => reject(new Error('socket: ' + (e.message || 'error')));
    ws.onclose = (e) => { s.closed = e.reason || e.code; };
  });
}
const listen = (s, af = AF) => s.ws.send(`audio=1&af=${af}&bw=250`);

(async () => {
  if (what === 'many') {
    const n = Number(nArg) || 8;
    const all = [];
    for (let i = 0; i < n; i++) { all.push(await open()); }
    all.forEach((s, i) => listen(s, AF + 100 * i));
    await sleep(1000);
    all.forEach((s) => { s.bytes = 0; });
    await sleep(3000);
    const rates = all.map((s) => Math.round(s.bytes / 3));
    check(`${n} listeners at once (4 at most until 2026-12-09), each its sound`,
      all.every((s) => !s.errors.length && s.bytes / 3 > 6000), `B/s ${rates.join(' ')}`);
    console.log('HOLDING');
    await sleep(Number(process.env.HOLD_MS || 0));
    all.forEach((s) => s.ws.close());
  } else {
    const a = await open(), b = await open(), c = await open();
    listen(a);
    await sleep(5000);
    listen(b, AF + 200);
    await sleep(5000);
    listen(c, AF + 400);
    await sleep(1500);
    check('two costly listeners come, by the measured load', !a.errors.length && !b.errors.length,
      `${a.errors} ${b.errors}`);
    check('the third is refused: no room left on the band\'s audio thread', c.errors.length === 1 &&
      /too many listeners/.test(c.errors[0]), c.errors.join(', ') || 'none');
    a.bytes = 0;
    listen(a, AF + 600);                                  // a retune
    await sleep(1500);
    check('a retune of one already listening is not refused', !a.errors.length && a.bytes > 6000,
      `${a.errors} ${a.bytes} B`);
    [a, b, c].forEach((s) => s.ws.close());
  }
  await sleep(300);
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.log('  FAIL ' + e.message); process.exit(1); });
