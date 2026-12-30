#!/usr/bin/env node
// ohfd-js: the browser's OHFD receiver (WIFILT's data/ohf-deep.js, web/ohf/ohf-deep.js
// here — a JS port of src/ohf/ohf_deep.c) against the C on the same audio:
//   1. upstream's eleven vectors (ohfd_test.c's VECS): pack + encodeSymbols give their
//      symbols, unpack the fields back; the payload's JSON, brief and bytes as the C
//      writes them — the C's from ionospotter-ohfd --deep on audio of the eleven frames
//      (upstream's data symbols, OHFD30's Costas arrays), which the JS scanner reads too
//   2. ionospotter-ohfd-test --gen at 12 kHz: ionospotter-ohfd --deep (SKIM_OHFD_SCAN_S=15)
//      and OhfDeep.Scanner({fsAudio: 12000, fixedSec: 15}) fed the same floats in the
//      same 200-ms chunks: the same frames in the same order — t, hz, drift, SNR to the
//      C's printed digits (%.3f, %.2f, %.2f, %.1f), every other field equal
//   3. --gen at 8 kHz, the sub-band at 2800 Hz (the browser's audio: the dial 200 Hz up):
//      the JS alone hears the same four frames (same bytes), SNR within 1 dB of the
//      12-kHz C's — the in-band noise is another draw (the C's own 8-kHz reading at
//      2600 Hz is up to 0.7 dB off its 12-kHz one); and the 8-kHz path against the C
//      (the first 100 s of --gen 8000 2600) as in 2
//   4. CPU: the JS's for 280 s at 12 and 8 kHz beside the C helper's
// JS and C differ in the last ulp (V8's Math.sin/cos/log/tanh are not glibc's, the
// FFTs are not FFTW's); the C keeps the spectrogram in float, and so does the JS.
//   node ohfd-js.js IONOSPOTTER-OHFD-TEST IONOSPOTTER-OHFD [OHF-DEEP.JS]
// (default web/ohf/ohf-deep.js; its ohf-core.js is loaded from beside it)
"use strict";
const fs = require("fs"), path = require("path"), cp = require("child_process");
const [testExe, helperExe, jsArg] = process.argv.slice(2);
if (!testExe || !helperExe) { console.log("usage: node ohfd-js.js IONOSPOTTER-OHFD-TEST IONOSPOTTER-OHFD [OHF-DEEP.JS]"); process.exit(2); }
const D = require(path.resolve(jsArg || path.join(__dirname, "..", "..", "web", "ohf", "ohf-deep.js")));
const tmp = require(path.join(__dirname, "..", "test-tmp.js")).tmpdir("ohfd-js-");   // gone when the gate ends
const T = n => path.join(tmp, n);

let failed = 0;
function check(ok, msg) { console.log((ok ? "ok " : "FAIL ") + msg); if (!ok) failed++; }

// ohfd_test.c's VECS: upstream's C99 reference encoder's vectors (call, suffix, grid,
// ssid, power (NA = none), seq, schema, p38, tier, the 172 symbols)
const NA = 127;
const VECS = [
  ["NT7S", "", "CN85kc", 0, 10, 3, 0, 0x0ADA65E2EA, 0,
    "0153624115454637611267535327226441456315730353577271011015362457303747754612277026411020171556317344714207661101536246202135572020577214537147272362731103223223175060153624"],
  ["VK2FABC", "", "QF56od", 11, -10, 7, 1, 0x2EBE6A25B7, 1,
    "0164352651316056350066525562654112440046625174624223532016435262206741565362604226327164574676514407041310403201643525314643237426254511705433320320014024526214410720164352"],
  ["4U1UN", "", "", 13, NA, 0, 2, 0x2020FA88E5, 2,
    "1325604222162565557136516066015274346502747547207750255132560452160405213761644600043051315313203277265051434513256044453160442217326066522460524224036407544667413661325604"],
  ["W0/AA0NT", "", "DM79lv", 7, -30, 2, 3, 0x03203FC02A, 0,
    "0153624222133025624474020364364145120462546404455521557015362410465647500731054716241253106543663560104105476701536247650315467625352745154741047046516557072253712040153624"],
  ["DL0NGCAT", "", "JO62qm", 15, 60, 5, 4, 0x17DD102247, 1,
    "0164352455550303653113477742736547011372340613526543353016435215017415724530546454236277155656170635057575616001643523441652533022721562177060226764766263160501726010164352"],
  ["NT7S/P", "", "CN85kc", 0, 37, 1, 5, 0x18DC000C72, 0,
    "0153624045512011162432244210366455047211701033313045174015362464152573754071763106310445661610773646013007132401536246703233551650405261575531614327707021306404215660153624"],
  ["GB100BBC", "", "IO91wm", 9, 23, 4, 6, 0x269FB272D2, 0,
    "0153624650063470736642766125552362016673570702363554305015362431216056444411232264603135543610121032555776745101536247236472343001431705260154070407012216772603063150153624"],
  ["K7ACK", "", "CN85kb", 0, 37, 1, 7, 0x03A8D4F9A4, 0,
    "0153624107222632710710754156125242245277004772725064607015362466363243631174642661743615307552115661274235562301536245630462551400702452002132047106352704050236667160153624"],
  ["W7EM", "", "CN85kc", 1, 30, 2, 7, 0x092A63EF48, 1,
    "0164352075477617507533545010214235403717702162674116466016435236435026542735673441640751060532271370272504074101643527303557730113720117033024620427161467401273677230164352"],
  ["VP2E/W1A", "B/P", "FK88lf", 15, 37, 1, 7, 0x124A420D23, 2,
    "1325604051524722000351071157356702155315725440002727501132560475317272256106413237350435340417247223561646503413256046552133366734460515423537563200100674045455744241325604"],
  ["K1ABC/P", "", "FN42gv", 1, 0, 6, 7, 0x3D55AA1234, 1,
    "0164352663544072732172536207636660336261556156714207417016435275042735371174705413512256577613356020037565111601643525517313241740323723557701577315053305716445536760164352"],
];
const vecFrame = v => D.newFrame({call: v[0], suffix: v[1], grid: v[2], ssid: v[3], hasPower: v[4] !== NA,
  powerDbm: v[4] !== NA ? v[4] : 0, seq: v[5], schema: v[6], p38: v[7]});

// ── the audio ──────────────────────────────────────────────────────────
function gen(file, args) {
  const r = cp.spawnSync(testExe, ["--gen", file, ...args.map(String)], {encoding: "utf8"});
  if (r.status !== 0) { console.log(r.stdout, r.stderr); console.log(`FAIL ionospotter-ohfd-test --gen ${args.join(" ")}`); process.exit(1); }
}
gen(T("a12.s16"), [12000]);
gen(T("a8.s16"), [8000, 2800]);
gen(T("a8c.s16"), [8000, 2600]);
fs.truncateSync(T("a8c.s16"), 100 * 8000 * 2);             // its first 100 s: two frames, the birdie

// the eleven vectors in 12 kHz USB audio: upstream's data symbols with OHFD30's Costas
// arrays (the data does not depend on the tier), three at a time at -90 / -30 / +30 Hz
// from 2600, at 1, 31, 61, 91 s, -12 dB in 2500 Hz each, noise sigma 0.05 (as --gen's)
{
  const fs12 = 12000, n = 122 * fs12, sig = 0.05, aud = new Float64Array(n);
  let s = 0x5DEECE66Dn;                                      // xorshift64 + Box-Muller
  const M = (1n << 64n) - 1n;
  const urand = () => { s ^= (s << 13n) & M; s ^= s >> 7n; s ^= (s << 17n) & M; return Number(s >> 11n) / 2 ** 53; };
  for (let i = 0; i < n; i += 2) {
    const u1 = Math.max(urand(), 1e-12), u2 = urand(), g = Math.sqrt(-2 * Math.log(u1));
    aud[i] = g * Math.cos(2 * Math.PI * u2) * sig;
    if (i + 1 < n) aud[i + 1] = g * Math.sin(2 * Math.PI * u2) * sig;
  }
  const costas30 = VECS[0][9].slice(0, 7), offs = [-90, -30, 30];
  VECS.forEach((v, k) => {
    const sy = v[9].split("").map(Number);
    for (const p of [0, 55, 110, 165]) for (let j = 0; j < 7; j++) sy[p + j] = +costas30[j];
    const sp = Math.round(0.16 * fs12), total = 172 * sp, df = 6.25, carrier = 2600 + offs[k % 3];
    const ramp = Math.round(0.01 * fs12), amp = Math.sqrt(2 * sig * sig * 5000 / fs12 * 10 ** (-12 / 10));
    const at = (1 + 30 * Math.floor(k / 3)) * fs12;
    let ph = 0;
    for (let i = 0; i < total; i++) {
      const f = carrier + sy[Math.floor(i / sp)] * df;
      let a = 1;
      if (i < ramp) a = 0.5 * (1 - Math.cos(Math.PI * i / ramp));
      else if (i >= total - ramp) a = 0.5 * (1 - Math.cos(Math.PI * (total - 1 - i) / ramp));
      aud[at + i] += amp * a * Math.cos(ph);
      ph = (ph + 2 * Math.PI * f / fs12) % (2 * Math.PI);
    }
  });
  const q = new Int16Array(n);
  for (let i = 0; i < n; i++) q[i] = Math.round(Math.max(-32767, Math.min(32767, aud[i] * 32767)));
  fs.writeFileSync(T("vec.s16"), Buffer.from(q.buffer));
}

// ── the C, in the background while the JS runs (its output to files: no pipe to fill) ──
// sh's `times`: the children's CPU (user, system) on its second line
const jobs = [
  ["c12", "12000", "--deep", "a12.s16"], ["c12n", "12000", "", "a12.s16"],
  ["c8c", "8000", "--deep", "a8c.s16"], ["cvec", "12000", "--deep", "vec.s16"],
];
const script = jobs.map(([o, r, d, i]) =>
  `SKIM_OHFD_SCAN_S=15 "$0" --rate ${r} ${d} < "${T(i)}" > "${T(o + ".txt")}" || echo fail > "${T(o + ".err")}"; times > "${T(o + ".times")}"`).join("\n");
const bg = cp.spawn("/bin/sh", ["-c", script, helperExe], {stdio: ["ignore", "ignore", "inherit"]});
const bgDone = new Promise(res => bg.on("exit", res));
const cpuOf = name => {        // the children's user + system s so far, minus the jobs' before it
  const m = [...fs.readFileSync(T(name + ".times"), "utf8").split("\n")[1].matchAll(/(\d+)m([\d.]+)s/g)];
  return m.reduce((a, x) => a + 60 * +x[1] + +x[2], 0);
};

// ── the JS ──────────────────────────────────────────────────────────────
function readS16(file) {
  const b = fs.readFileSync(file), s = new Int16Array(b.buffer, b.byteOffset, b.length >> 1), x = new Float32Array(s.length);
  for (let i = 0; i < s.length; i++) x[i] = s[i] / 32768.0;     // ohfd_main.c's: s16 / 32768 as a float
  return x;
}
function runJs(file, rate, center) {
  const x = readS16(file), sc = new D.Scanner({fsAudio: rate, centerHz: center, fixedSec: 15}), blk = Math.trunc(rate / 5), out = [];
  const t0 = process.cpuUsage();
  for (let p = 0; p < x.length; p += blk) for (const h of sc.push(x.subarray(p, Math.min(p + blk, x.length)))) out.push(h);
  for (const h of sc.flush()) out.push(h);
  const u = process.cpuUsage(t0);
  return {frames: out, cpu: (u.user + u.system) / 1e6, sec: x.length / rate, stats: sc.stats()};
}

// 1. the vectors, the JS alone
VECS.forEach((v, i) => {
  const f = vecFrame(v), syms = D.encodeSymbols(f, v[8]), raw = D.pack(f), back = raw && D.unpack(raw);
  check(syms && Array.from(syms).join("") === v[9], `vector ${i} (${v[0]}, schema ${v[6]}, ${D.tierName(v[8])}): upstream's symbols`);
  const same = back && ["call", "suffix", "ssid", "hasPower", "seq", "schema", "p38"].every(k => back[k] === f[k]) &&
    back.grid.toUpperCase() === f.grid.toUpperCase() && (!f.hasPower || back.powerDbm === f.powerDbm);
  check(same, `vector ${i}: pack -> unpack gives the fields back`);
});

const js12 = runJs(T("a12.s16"), 12000, 2600);
const js8 = runJs(T("a8.s16"), 8000, 2800);
const js8c = runJs(T("a8c.s16"), 8000, 2600);
const jsVec = runJs(T("vec.s16"), 12000, 2600);

bgDone.then(() => {
  for (const [o] of jobs) if (fs.existsSync(T(o + ".err"))) { console.log(`FAIL ionospotter-ohfd (${o}) did not run`); process.exit(1); }
  const cLines = name => fs.readFileSync(T(name + ".txt"), "utf8").split("\n").filter(l => l.startsWith("D\t")).map(l => l.split("\t"));
  const eLast = name => { const e = fs.readFileSync(T(name + ".txt"), "utf8").split("\n").filter(l => l.startsWith("E\t")).pop(); return e ? e.split("\t") : null; };
  const c12 = cLines("c12"), c8c = cLines("c8c"), cVec = cLines("cvec");

  // 1. the payload as the C writes it: the C's lines for the vector audio, by call
  VECS.forEach((v, i) => {
    const f = D.unpack(D.pack(vecFrame(v))), call = D.fullCall(f), c = cVec.find(l => l[7] === call);
    if (!c) { check(false, `vector ${i}: the C did not decode ${call} from the vector audio`); return; }
    const js = [call, f.grid || "-", f.hasPower ? String(f.powerDbm) : "-", String(f.seq), String(f.schema), D.hex(D.pack(f)),
      D.payloadBrief(f), D.payloadJson(f)];
    const cf = c.slice(7, 15), bad = js.map((x, k) => x === cf[k] ? null : `${x} != ${cf[k]}`).filter(Boolean);
    check(!bad.length, `vector ${i}: JSON, brief, bytes as the C's — ${f.schema === 0 || f.schema > 4 ? D.payloadBrief(f) + " " : ""}${D.payloadJson(f)}${bad.length ? " | " + bad.join("; ") : ""}`);
  });

  // 2. the same frames, field for field (the C's printed digits)
  function compare(label, js, c) {
    const fx = (x, d) => x.toFixed(d);
    let dt = 0, dhz = 0, ddr = 0, dsnr = 0, bad = 0;
    const n = Math.max(js.length, c.length);
    for (let i = 0; i < n; i++) {
      const a = js[i], b = c[i];
      if (!a || !b) { bad++; console.log(`FAIL ${label} frame ${i}: JS ${a ? a.call + " " + a.tier : "none"}, C ${b ? b[7] + " " + b[3] : "none"}`); continue; }
      dt = Math.max(dt, Math.abs(a.t - +b[1])); dhz = Math.max(dhz, Math.abs(a.hz - +b[2]));
      dsnr = Math.max(dsnr, Math.abs(a.snrDb - +b[4])); ddr = Math.max(ddr, Math.abs(a.drift - +b[5]));
      const mine = [fx(a.t, 3), fx(a.hz, 2), a.tier, fx(a.snrDb, 1), fx(a.drift, 2), a.stage, a.call, a.grid || "-",
        a.pwr === null ? "-" : String(a.pwr), String(a.seq), String(a.schema), a.raw || "-", a.brief, a.json];
      const diff = mine.map((x, k) => x === b[k + 1] ? null : `${x} != ${b[k + 1]}`).filter(Boolean);
      const close = Math.abs(a.t - +b[1]) <= 0.002 && Math.abs(a.hz - +b[2]) <= 0.05 && Math.abs(a.drift - +b[5]) <= 0.05 &&
        Math.abs(a.snrDb - +b[4]) <= 0.05 + 1e-6;
      const exact = [2, 5, 6, 7, 8, 9, 10, 11, 12, 13].every(k => mine[k] === b[k + 1]);
      if (!(close && exact)) { bad++; console.log(`FAIL ${label} frame ${i} ${a.call}: ${diff.join("; ")}`); }
      else if (diff.length) console.log(`  ${label} frame ${i} ${a.call}: printed differently, within the bounds: ${diff.join("; ")}`);
    }
    check(!bad && n > 0, `${label}: ${n - bad}/${n} frames the C's (${js.map(h => h.tier + " " + h.call).join(", ")}); ` +
      `largest |dt| ${dt.toFixed(4)} s, |dhz| ${dhz.toFixed(3)}, |ddrift| ${ddr.toFixed(3)}, |dSNR| ${dsnr.toFixed(3)} dB against the C's printed values`);
  }
  check(c12.length === 4, `12 kHz: the C hears ${c12.length} frames (--gen sends 4)`);
  compare("12 kHz", js12.frames, c12);
  compare("vector audio", jsVec.frames, cVec);

  // 3. the browser's 8 kHz audio, the sub-band at 2800
  {
    const a = js8.frames;
    const same = a.length === c12.length && a.every((h, i) => h.raw === c12[i][12] && h.tier === c12[i][3] && h.call === c12[i][7]);
    const d = a.map((h, i) => c12[i] ? h.snrDb - +c12[i][4] : NaN), worst = Math.max(...d.map(Math.abs));
    check(same && worst <= 1.0, `8 kHz at 2800 Hz: the JS hears ${a.map(h => h.tier + " " + h.call).join(", ")} — the same bytes as the 12-kHz C; ` +
      `SNR - C's ${d.map(x => (x >= 0 ? "+" : "") + x.toFixed(2)).join(" ")} dB, ` +
      `t - C's ${a.map((h, i) => c12[i] ? (h.t - +c12[i][1]).toFixed(3) : "?").join(" ")} s, ` +
      `hz - 2800 ${a.map(h => (h.hz - 2800).toFixed(2)).join(" ")} (C's - 2600 ${c12.map(l => (+l[2] - 2600).toFixed(2)).join(" ")})`);
  }
  compare("8 kHz at 2600 Hz (100 s)", js8c.frames, c8c);

  // 4. CPU
  const cpu12 = cpuOf("c12"), cpu12n = cpuOf("c12n") - cpu12, e12 = eLast("c12");
  console.log(`cpu: JS ${js12.cpu.toFixed(1)} s for ${js12.sec.toFixed(0)} s at 12 kHz (${(100 * js12.cpu / js12.sec).toFixed(1)} % of a core; ` +
    `${js12.stats.scans} scans, ${(js12.stats.scanMs / 1e3).toFixed(1)} s in them), ` +
    `${js8.cpu.toFixed(1)} s for ${js8.sec.toFixed(0)} s at 8 kHz (${(100 * js8.cpu / js8.sec).toFixed(1)} %; ${(js8.stats.scanMs / 1e3).toFixed(1)} s in scans)`);
  console.log(`cpu: C ionospotter-ohfd --deep ${cpu12.toFixed(1)} s for 280 s at 12 kHz (${(100 * cpu12 / 280).toFixed(1)} %), ` +
    `of it the bursts' receiver ~${cpu12n.toFixed(1)} s (the helper without --deep), OHFD ~${(cpu12 - cpu12n).toFixed(1)} s ` +
    `(${e12 ? e12[1] + " scans, " + (+e12[2] / 1e3).toFixed(1) + " s in them" : "?"}); JS / C OHFD ${(js12.cpu / Math.max(cpu12 - cpu12n, 1e-3)).toFixed(2)}`);

  if (failed) { console.log(`${failed} failed`); process.exit(1); }
  console.log("PASS");
  process.exit(0);
});
