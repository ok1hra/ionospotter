#!/usr/bin/env node
// ohf-js: WIFILT's JS Receiver (web/ohf/ — the browser's, the source of the C port) against the C
// Receiver on the same 12 kHz stream. The C gate writes the stream and its own
// decodes (ionospotter-ohf-test DIR --emit OUT); this runs the JS on the same
// samples in the same 100-ms chunks and wants the same bursts: gear, call, seq,
// carrier, beacon fields, payload bytes, and the SNR within 0.05 dB (the JS's
// Math.sin/cos/log are V8's, not glibc's: last-ulp differences).
//   node ohf-js.js IONOSPOTTER-OHF-TEST TESTDIR
"use strict";
const fs = require("fs"), os = require("os"), path = require("path"), cp = require("child_process");
const [exe, dir] = process.argv.slice(2);
const out = fs.mkdtempSync(path.join(os.tmpdir(), "ohf-js-"));
try {
  const r = cp.spawnSync(exe, [dir, "--emit", out], {env: Object.assign({}, process.env, {OHF_ONLY_STREAM: "1"}), encoding: "utf8"});
  if (r.status !== 0) { console.log(r.stdout, r.stderr); console.log("FAIL the C gate"); process.exit(1); }
  const M = require(path.join(__dirname, "..", "..", "web", "ohf", "ohf-modem.js"));
  const buf = fs.readFileSync(path.join(out, "stream-12k.f32"));
  const x = new Float32Array(buf.buffer, buf.byteOffset, buf.length / 4);
  const rx = new M.Receiver({fsAudio: 12000});
  const lines = [];
  const t0 = process.cpuUsage();
  for (let i = 0; i < x.length; i += 1200) {
    for (const b of rx.push(Float64Array.from(x.subarray(i, Math.min(i + 1200, x.length))))) {
      if (!b.headerOk) continue;
      const h = b.header, bc = h.beacon || {};
      lines.push([h.gearId, h.callsign, h.isBeacon ? bc.beaconSeq ?? bc.seq : h.seqNum, b.payloadOk ? 1 : 0, b.carrierHz.toFixed(0),
        h.isBeacon ? 1 : 0, h.isBeacon ? bc.grid : "-", b.snrDb, b.payloadOk && b.payload ? Buffer.from(b.payload).toString("hex") : "-",
        h.isBeacon ? bc.pwrDbm : 0, h.isBeacon ? bc.caps : 0]);
    }
  }
  const u = process.cpuUsage(t0), cpu = (u.user + u.system) / 1e6;
  const c = fs.readFileSync(path.join(out, "c-decodes.txt"), "utf8").trim().split("\n").map(l => l.split(" "));
  let pass = 0, fail = 0, dmax = 0;
  const n = Math.max(c.length, lines.length);
  for (let i = 0; i < n; i++) {
    const a = c[i], b = lines[i];
    const ok = a && b && [0, 1, 2, 3, 4, 5, 6, 8, 9, 10].every(k => String(a[k]) === String(b[k])) && Math.abs(+a[7] - b[7]) < 0.05;
    if (a && b) dmax = Math.max(dmax, Math.abs(+a[7] - b[7]));
    if (ok) pass++;
    else { fail++; console.log("FAIL burst", i, "C:", a && a.join(" "), "JS:", b && b.join(" ")); }
  }
  console.log(`ohf-js: ${pass}/${n} bursts the same, max |ΔSNR| ${dmax.toExponential(1)} dB (JS CPU ${cpu.toFixed(2)} s on ${(x.length / 12000).toFixed(1)} s)`);
  process.exit(fail || !n ? 1 : 0);
} finally { fs.rmSync(out, {recursive: true, force: true}); }
