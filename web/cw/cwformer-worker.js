// cwformer-worker.js — the CW palette's second decoder, CWformer (Harris
// Butler's field v5 receiver, github.com/parsimo2010/CWformer, MIT): a
// streaming Conformer that reads the 8 kHz audio itself, wideband, and
// writes each character once its inter-character space is heard. It runs
// here, off the page's thread, through ONNX Runtime Web (onnxruntime-web
// 1.31.1, MIT) — the one library of the page (Dan, 2026-12-24: plain
// JavaScript would not keep up; web/cwformer/VENDOR.md).
//
// The streaming code is upstream's own, unchanged (../cwformer/receiver.mjs,
// its Receiver class); only the loading is ours: the model, its start state
// and ONNX Runtime's WebAssembly are fetched once from the browser's cache
// (force-cache), their URLs carrying their SHA-256 (PIN) so a new pin is a
// new download and nothing else ever is — the page's files go out no-cache
// with no validator, and these are 50 MB.
//
// Messages in:  {type:'start', gen}             a new stream (the old one flushed first)
//               {type:'block', gen, t, samples} 960 samples (120 ms); t = the page's clock at their end
//               {type:'flush', gen, t}          the stream's last characters (320 ms of quiet)
// Messages out: {type:'progress', got, total}   bytes loaded
//               {type:'ready', ms}
//               {type:'text', of, gen, t, em:[{text, confidence}], ms, final, skipped}
//                 of: the message it answers ('block', 'flush', or 'start': the old stream's end)
//               {type:'error', message}
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
import * as ort from '../cwformer/vendor/ort.wasm.min.mjs';
import { Receiver } from '../cwformer/receiver.mjs';

// the vendored files' SHA-256 (web/cwformer/VENDOR.md; gate cwformer-web
// checks these against the files themselves)
const PIN = {
  onnx: 'fc96173577699aa58a8a4e281f6bee64e079fb223b458b019f28488d6fa06322',
  initial: 'be1d1b2e30f73f48f10ef776c8eb9dda30604f19de23a69c47dba6500301c51c',
  json: '16ee91711bc3ced18981f6e245009cea1901b1ac5031983e70ac6f7d4f7d9be5',
  wasm: '4b884c203b0fa48d057be3332c65513ff85aa3c5bddd6946acc0fab7ecda001d',
};
const url = (f, pin) => new URL(`../cwformer/${f}?v=${pin.slice(0, 16)}`, import.meta.url).href;

// gen: the stream being read; want: the newest the page started (set as
// its message comes in, while older blocks may still wait in the chain)
let model = null, stream = null, gen = -1, want = -1, loaded = 0, total = 0;

// a file as bytes, counting what came in (the page shows how far the load is)
async function bytes(u, size) {
  const r = await fetch(u, { cache: 'force-cache', credentials: 'same-origin' });
  if (!r.ok) throw new Error(`${u.split('?')[0].split('/').pop()}: HTTP ${r.status}`);
  if (!r.body || !r.body.getReader) { const b = await r.arrayBuffer(); loaded += size; return b; }
  const out = new Uint8Array(+r.headers.get('content-length') || size);
  const rd = r.body.getReader();
  let n = 0, last = 0, buf = out;
  for (;;) {
    const { done, value } = await rd.read();
    if (done) break;
    if (n + value.length > buf.length) { const g = new Uint8Array(Math.max(buf.length * 2, n + value.length)); g.set(buf.subarray(0, n)); buf = g; }
    buf.set(value, n);
    n += value.length; loaded += value.length;
    if (loaded - last > 1 << 20) { last = loaded; postMessage({ type: 'progress', got: loaded, total }); }
  }
  return buf.byteLength === n ? buf.buffer : buf.slice(0, n).buffer;
}

async function load() {
  const t0 = performance.now();
  // the sizes, for the progress only (the bytes count, not these)
  total = 34413831 + 963796 + 14848852;
  const [json, init, wasm, onnx] = await Promise.all([
    fetch(url('receiver.json', PIN.json), { cache: 'force-cache' }).then((r) => { if (!r.ok) throw new Error(`receiver.json: HTTP ${r.status}`); return r.json(); }),
    bytes(url('initial.bin', PIN.initial), 963796),
    bytes(url('vendor/ort-wasm-simd-threaded.wasm', PIN.wasm), 14848852),
    bytes(url('int8.onnx', PIN.onnx), 34413831),
  ]);
  postMessage({ type: 'progress', got: total, total });
  ort.env.wasm.numThreads = 1;                 // no SharedArrayBuffer: the page is not cross-origin isolated
  ort.env.wasm.wasmBinary = wasm;              // our bytes, not ONNX Runtime's own (uncached) fetch
  const session = await ort.InferenceSession.create(onnx, { executionProviders: ['wasm'] });
  // upstream's loadModel(), the same tensors from the same bytes
  let off = 0;
  const initial = {};
  for (const [name, dims] of Object.entries(json.state)) {
    const n = dims.reduce((a, b) => a * b, 1);
    initial[name] = new ort.Tensor('float32', new Float32Array(init, off, n), dims);
    off += n * 4;
  }
  if (off !== init.byteLength) throw new Error('initial.bin does not fit receiver.json');
  model = { session, initial, tokens: json.tokens };
  await new Receiver(model).feed(new Float32Array(960));   // the first run compiles: not on the air's time
  postMessage({ type: 'ready', ms: Math.round(performance.now() - t0) });
}

async function handle(d) {
  if (d.type === 'start') {
    if (stream && !stream.finished) {
      const a = performance.now(), em = await stream.feed(new Float32Array(0), true);
      postMessage({ type: 'text', of: 'start', gen, t: d.t, em, ms: performance.now() - a, final: true });
    }
    gen = d.gen;
    stream = new Receiver(model);
  } else if (d.type === 'block' || d.type === 'flush') {
    // a block of a stream the page has restarted since (it fell behind, a
    // tuning): answered at once, never read
    if (d.gen !== want || d.gen !== gen || !stream || stream.finished) {
      postMessage({ type: 'text', of: d.type, gen: d.gen, t: d.t, em: [], ms: 0, final: false, skipped: true });
      return;
    }
    const a = performance.now();
    const em = await stream.feed(d.type === 'flush' ? new Float32Array(0) : d.samples, d.type === 'flush');
    postMessage({ type: 'text', of: d.type, gen, t: d.t, em, ms: performance.now() - a, final: d.type === 'flush' });
  }
}

// one message after the other: a step's state is the next step's input
const ready = load();
let chain = ready;
ready.catch((e) => postMessage({ type: 'error', message: (e && e.message) || String(e) }));
onmessage = (ev) => {
  const d = ev.data || {};
  if (d.type === 'start') want = d.gen;
  chain = chain.then(() => handle(d)).catch((e) => {
    postMessage({ type: 'error', message: (e && e.message) || String(e) });
  });
};
