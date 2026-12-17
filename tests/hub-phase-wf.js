// The hub's waterfall of a phased band a worker decodes (tests/hub-phase.sh):
// three viewers at once — the combination (Σ: the worker's coefficients,
// PHC, a second or two after a viewer takes it), antenna A and antenna B —
// each acknowledges its rows, as the page does, for 12 s. Prints the rows
// each got, {"s":…,"a":…,"b":…}. (The mock's station is over the picture's
// scale, and the band's combination keeps A's noise level: what Σ is, the
// hub's log says — "this waterfall's Σ is the worker's combination".)
//   node --experimental-websocket hub-phase-wf.js PORT BAND_INDEX STATION_HZ
'use strict';
const [port, band, fArg] = process.argv.slice(2);
const F = Number(fArg);
const url = `ws://127.0.0.1:${port}/ws/waterfall`;

function watch(src) {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(url, { headers: { Origin: `http://127.0.0.1:${port}` } });
    ws.binaryType = 'arraybuffer';
    let rows = 0;
    const t = setTimeout(() => { ws.close(); resolve(rows); }, 12000);
    ws.onmessage = (e) => {
      if (typeof e.data === 'string') {
        const m = JSON.parse(e.data);
        if (m.type === 'hello') ws.send(`band=${band}&lo=${F - 500}&hi=${F + 500}&w=500&rate=5&src=${src}`);
        return;
      }
      const d = new DataView(e.data);
      if (d.getUint8(0) !== 1) return;                 // a row (not the history)
      ws.send(`a=${d.getUint32(4, true)}`);
      rows++;
    };
    ws.onerror = () => { clearTimeout(t); reject(new Error('socket')); };
  });
}

Promise.all(['s', 'a', 'b'].map(watch))
  .then(([s, a, b]) => console.log(JSON.stringify({ s, a, b })))
  .catch((e) => { console.log(JSON.stringify({ error: e.message })); process.exit(1); });
