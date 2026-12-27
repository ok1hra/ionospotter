// cwformer-web.mjs — gate cwformer-web: the CW palette's second decoder,
// CWformer (web/cwformer/, upstream's files unchanged) through its worker
// (web/cw/cwformer-worker.js), here in node with the worker's own code:
//
//  - every file of web/cwformer/VENDOR.md's table has the SHA-256 it lists,
//    the worker's PIN (its URLs' hashes) is those files', and the resources
//    serve all the worker fetches;
//  - the worker loads (from fetch, with force-cache and the pinned URLs),
//    says ready, and reads synthetic CW at the waterfall's 8 kHz — plain and
//    through a 250 Hz filter (the palette's passband) — to the text sent;
//    a stream the page restarted answers its old blocks unread, and the
//    start of a new one flushes the old one's last characters;
//  - a character comes 0.1–0.35 s after its last element ends (the
//    palette's F_DELAY, 0.2 s, puts it into its transmission's row).
//
//   node cwformer-web.mjs <web dir>
//
// No file written, no port, no internet. Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { pathToFileURL, fileURLToPath } from 'node:url';

const WEB = path.resolve(process.argv[2] || 'web');
const CWF = path.join(WEB, 'cwformer');
let fail = 0;
const check = (ok, what) => { console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}`); if (!ok) fail++; };
const sha = (f) => crypto.createHash('sha256').update(fs.readFileSync(f)).digest('hex');

// ---- the pins ------------------------------------------------------------------------
const vendor = fs.readFileSync(path.join(CWF, 'VENDOR.md'), 'utf8');
const listed = [...vendor.matchAll(/^\| ([\w./-]+) \|.*\| `([0-9a-f]{64})` \|$/gm)].map((m) => [m[1], m[2]]);
check(listed.length === 10, `VENDOR.md lists 10 files (${listed.length})`);
for (const [f, h] of listed) check(fs.existsSync(path.join(CWF, f)) && sha(path.join(CWF, f)) === h, `${f} is the pinned file`);
const wsrc = fs.readFileSync(path.join(WEB, 'cw', 'cwformer-worker.js'), 'utf8');
const pin = Object.fromEntries([...wsrc.matchAll(/^\s+(onnx|initial|json|wasm): '([0-9a-f]{64})',$/gm)].map((m) => [m[1], m[2]]));
for (const [k, f] of [['onnx', 'int8.onnx'], ['initial', 'initial.bin'], ['json', 'receiver.json'], ['wasm', 'vendor/ort-wasm-simd-threaded.wasm']]) {
  check(pin[k] === sha(path.join(CWF, f)), `the worker's PIN.${k} is ${f}'s`);
}
const res = fs.readFileSync(path.join(WEB, 'cwformer.gresource.xml'), 'utf8');
for (const f of ['receiver.mjs', 'receiver.json', 'initial.bin', 'int8.onnx', 'vendor/ort.wasm.min.mjs',
  'vendor/ort-wasm-simd-threaded.mjs', 'vendor/ort-wasm-simd-threaded.wasm']) {
  check(res.includes(`<file>cwformer/${f}</file>`), `cwformer.gresource.xml serves cwformer/${f}`);
}
check(fs.readFileSync(path.join(WEB, 'web.gresource.xml'), 'utf8').includes('<file>cw/cwformer-worker.js</file>'),
  'web.gresource.xml serves cw/cwformer-worker.js');

// ---- the worker, in node --------------------------------------------------------------
const out = [];
let wake = null;
const fetched = [];
globalThis.onmessage = null;
globalThis.postMessage = (m) => { out.push(m); if (wake) wake(); };
globalThis.fetch = async (u, opt) => {
  const x = new URL(u);
  fetched.push({ file: path.relative(WEB, fileURLToPath(x.origin === 'null' ? `file://${x.pathname}` : x.href.split('?')[0])),
                 v: x.searchParams.get('v'), cache: opt && opt.cache });
  const f = fileURLToPath(`file://${x.pathname}`);
  if (!fs.existsSync(f)) return new Response('', { status: 404 });
  const b = fs.readFileSync(f);
  return new Response(b, { status: 200, headers: { 'content-length': String(b.length) } });
};
const until = async (pred, ms, what) => {
  const end = Date.now() + ms;
  for (;;) {
    const i = out.findIndex(pred);
    if (i >= 0) return out.splice(i, 1)[0];
    if (Date.now() > end) throw new Error(`no ${what} within ${ms / 1000} s`);
    await new Promise((ok) => { wake = ok; setTimeout(ok, 200); });
    wake = null;
  }
};
await import(pathToFileURL(path.join(WEB, 'cw', 'cwformer-worker.js')).href);
const ready = await until((m) => m.type === 'ready' || m.type === 'error', 180000, 'ready');
check(ready.type === 'ready', `the worker is ready (${ready.type === 'ready' ? `${ready.ms} ms` : ready.message})`);
if (ready.type !== 'ready') { console.log(`${fail} failed`); process.exit(1); }
const prog = out.filter((m) => m.type === 'progress');
check(prog.length > 0 && prog[prog.length - 1].got === prog[prog.length - 1].total, 'its load is counted to the end');
out.length = 0;
const big = fetched.filter((f) => f.file !== path.join('cwformer', 'receiver.mjs'));
check(big.length === 4 && big.every((f) => f.cache === 'force-cache' && f.v && pin[{ 'int8.onnx': 'onnx', 'initial.bin': 'initial',
  'receiver.json': 'json', 'ort-wasm-simd-threaded.wasm': 'wasm' }[path.basename(f.file)]].startsWith(f.v)),
  `the model, its state, its tokens and the WebAssembly come from the cache by their pins (${big.map((f) => path.basename(f.file)).join(', ')})`);

const M = { A: '.-', B: '-...', C: '-.-.', D: '-..', E: '.', F: '..-.', G: '--.', H: '....', I: '..', J: '.---',
  K: '-.-', L: '.-..', M: '--', N: '-.', O: '---', P: '.--.', Q: '--.-', R: '.-.', S: '...', T: '-', U: '..-',
  V: '...-', W: '.--', X: '-..-', Y: '-.--', Z: '--..', 0: '-----', 1: '.----', 2: '..---', 3: '...--', 4: '....-',
  5: '.....', 6: '-....', 7: '--...', 8: '---..', 9: '----.', '/': '-..-.', '?': '..--..' };
let seed = 12345;
const rnd = () => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed / 0x7fffffff; };
const gauss = () => Math.sqrt(-2 * Math.log(rnd() + 1e-12)) * Math.cos(2 * Math.PI * rnd());
// CW at 8 kHz in noise (0.3), the end of each character's last element
function synth(text, wpm, amp, f, secs) {
  const rate = 8000, n = secs * rate, x = new Float32Array(n), dot = 1.2 / wpm * rate, key = new Uint8Array(n), ends = [];
  let t = 0.5 * rate;
  for (const ch of text) {
    if (ch === ' ') { t += 4 * dot; continue; }
    for (const s of M[ch]) {
      const len = (s === '.' ? 1 : 3) * dot;
      for (let i = Math.round(t); i < Math.min(n, t + len); i++) key[i] = 1;
      t += len + dot;
    }
    ends.push((t - dot) / rate);
    t += 2 * dot;
  }
  let env = 0;
  for (let i = 0; i < n; i++) { env += (key[i] - env) * 0.02; x[i] = amp * env * Math.sin(2 * Math.PI * f * i / rate) + 0.3 * gauss(); }
  return { x, ends };
}
// the palette's passband: two band-passes (RBJ) 250 Hz wide at the pitch, to a 0.5 peak
function passband(x, pitch) {
  const w = 2 * Math.PI * pitch / 8000, q = pitch / 250, al = Math.sin(w) / (2 * q), a0 = 1 + al;
  const b0 = al / a0, b2 = -al / a0, a1 = -2 * Math.cos(w) / a0, a2 = (1 - al) / a0;
  for (let pass = 0; pass < 2; pass++) {
    let x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (let i = 0; i < x.length; i++) { const v = x[i], y = b0 * v + b2 * x2 - a1 * y1 - a2 * y2; x2 = x1; x1 = v; y2 = y1; y1 = y; x[i] = y; }
  }
  let m = 0;
  for (const v of x) m = Math.max(m, Math.abs(v));
  for (let i = 0; i < x.length; i++) x[i] *= 0.5 / m;
  return x;
}

let gen = 0;
const send = (d) => globalThis.onmessage({ data: d });
// a stream: start, its blocks (t = their end), then the next start flushes it
async function read(x) {
  const g = ++gen;
  send({ type: 'start', gen: g, t: 0 });
  let n = 0;
  for (let i = 0; i < x.length; i += 960) {
    const b = x.slice(i, i + 960), blk = new Float32Array(960);
    blk.set(b);
    send({ type: 'block', gen: g, t: i + b.length, samples: blk });
    n++;
  }
  const em = [];
  for (let k = 0; k < n; k++) {
    const m = await until((r) => r.type === 'text' && r.of === 'block' && r.gen === g, 60000, `block ${k} of stream ${g}`);
    for (const e of m.em) em.push({ ...e, t: m.t / 8000 });
  }
  // the next stream once these are read (a start drops what still waits)
  send({ type: 'start', gen: g + 1, t: x.length });
  gen = g + 1;
  const fin = await until((r) => r.type === 'text' && r.of === 'start' && r.gen === g, 60000, `the end of stream ${g}`);
  for (const e of fin.em) em.push({ ...e, t: fin.t / 8000, fin: true });
  return em;
}

// text, WPM, amplitude (noise 0.3), tone Hz, seconds, through the passband: the
// waterfall's pitches (300 … 1200 Hz, 500 the default), 600 as Fast RX hands it
const cases = [['CQ DE OK1HRA OK1HRA K', 25, 0.5, 600, 12, false], ['R 599 TU', 18, 1.0, 590, 6, false],
  ['CQ TEST S51DX', 28, 0.3, 600, 8, false], ['5NN 15 TU', 35, 0.3, 640, 6, false],
  ['CQ DE OK1HRA OK1HRA K', 25, 0.5, 600, 12, true], ['CQ TEST S51DX', 28, 0.3, 600, 8, true],
  ['CQ DE OK1HRA OK1HRA K', 25, 0.5, 500, 12, true], ['CQ TEST S51DX', 28, 0.3, 500, 8, true], ['CQ DE OK1HRA OK1HRA K', 25, 0.5, 300, 12, true],
  ['CQ DE OK1HRA OK1HRA K', 25, 0.5, 1200, 12, true]];
const delays = [];
for (const [text, wpm, amp, f, secs, bp] of cases) {
  const { x, ends } = synth(text, wpm, amp, f, secs);
  const em = await read(bp ? passband(x, f) : x);
  const got = em.map((e) => e.text).join('').replace(/ +/g, ' ').trim();
  check(got === text, `"${text}" ${wpm} WPM at ${f} Hz${bp ? ', 250 Hz passband' : ''}: "${got}"`);
  const keys = em.filter((e) => e.text.trim());
  if (got === text && keys.length === ends.length) keys.forEach((e, i) => { if (!e.fin) delays.push(e.t - ends[i]); });
}
delays.sort((a, b) => a - b);
const med = delays.length ? delays[delays.length >> 1] : NaN;
check(delays.length > 30 && med >= 0.1 && med <= 0.35,
  `a character comes ${med.toFixed(2)} s after its end (median of ${delays.length}; ${delays.length ? `${delays[0].toFixed(2)}–${delays[delays.length - 1].toFixed(2)}` : ''})`);

// a stream restarted with its blocks still waiting: they are answered unread
{
  const g = ++gen;
  send({ type: 'start', gen: g, t: 0 });
  const blk = () => { const b = new Float32Array(960); for (let i = 0; i < 960; i++) b[i] = 0.3 * gauss(); return b; };
  for (let k = 0; k < 3; k++) send({ type: 'block', gen: g, t: 960 * (k + 1), samples: blk() });
  send({ type: 'start', gen: g + 1, t: 2880 });
  for (let k = 0; k < 3; k++) send({ type: 'block', gen: g, t: 3840 + 960 * k, samples: blk() });
  gen = g + 1;
  const old = [];
  for (let k = 0; k < 3; k++) old.push(await until((r) => r.type === 'text' && r.of === 'block' && r.gen === g && r.t >= 3840, 60000, 'an old block'));
  check(old.every((r) => r.skipped && !r.em.length), 'blocks of a stream restarted since are answered unread');
}
console.log(fail ? `${fail} failed` : 'cwformer-web: all passed');
process.exit(fail ? 1 : 0);
