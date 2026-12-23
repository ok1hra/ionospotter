// make-aprs-vectors.js — the JS8 @APRSIS gate's vectors (tests/js8/aprs-vectors.txt)
// from WIFILT's own js8-protocol.js (web/js8/, copied unchanged): messages as
// WIFILT builds them for the air, each frame's text as its decodeFrame reads
// it, the finished message (payload, checksum) as its ActivityStore puts it
// together; and frames of JSC dictionary words, as JS8Call packs a text,
// read back by WIFILT's JscDictionary.
//
//   node tests/js8/make-aprs-vectors.js web/js8 > tests/js8/aprs-vectors.txt
//
// Lines: M <name> <frames> <from> <to> <command> <payload b64> <checksumOk>
//        F <raw> <frameType> <text b64>    (the message's frames, in order)
//        W <raw> <frameType> <text b64>    (a JSC word frame alone)
//        C <text b64 or -> <checksum16>
'use strict';
const path = require('path');
const fs = require('fs');
const dir = process.argv[2] || 'web/js8';
const P = require(path.resolve(dir, 'js8-protocol.js'));
const dict = new P.JscDictionary(fs.readFileSync(path.resolve(dir, 'js8-jsc.bin')));
const b64 = (s) => Buffer.from(s, 'latin1').toString('base64');

function message(name, req) {
  const frames = P.buildTxFrames(req);
  const store = new P.ActivityStore(dict);
  let msg = null;
  const lines = [];
  frames.forEach((f, i) => {
    const fr = { raw: f.raw, frameType: f.frameType, submode: req.mode || 0, offsetHz: 1500,
                 slotUtcMs: 1798000000000 + i * 15000, snr: -12, dtMs: 0, quality: 1 };
    const d = P.decodeFrame(fr, dict);
    lines.push(`F ${f.raw} ${f.frameType} ${b64(d.text || '')}`);
    for (const e of store.push(fr)) if (e.type === 'message') msg = e.message;
  });
  const dd = msg && msg.directed;
  console.log(`M ${name} ${frames.length} ${dd ? dd.from : '-'} ${dd ? dd.to : '-'} ` +
              `${dd ? dd.command.trim() || '-' : '-'} ${b64(msg ? msg.payload : '')} ${msg ? (msg.checksumOk ? 1 : 0) : 0}`);
  for (const l of lines) console.log(l);
}

message('grid', { myCall: 'OK2ABC', toCall: '@APRSIS', text: 'GRID JN79FX', mode: 0 });
message('grid-fast', { myCall: 'OK2ABC', toCall: '@APRSIS', text: 'GRID JN79FX', mode: 1 });
message('grid-portable', { myCall: 'OK2ABC/P', toCall: '@APRSIS', text: 'GRID JO70FD12 HELLO', mode: 0 });
message('cmd', { myCall: 'OK2ABC', toCall: '@APRSIS', text: 'CMD :OK1HRA   :HELLO DAN, 73', mode: 0 });
message('cmd-turbo', { myCall: 'W1AW', toCall: '@APRSIS', text: 'CMD :EMAIL-2  :TEST@EXAMPLE.COM HI', mode: 2 });
message('not-aprs', { myCall: 'OK2ABC', toCall: 'OK1HRA', text: 'MSG HELLO', mode: 0 });

// JSC words: the codeword of an index (JSC::compress), a separator bit after
// each terminal value (1 = a space follows), the frame padded as a data frame
function codeword(index, space) {
  const parts = [{ v: (index % 7) << 1 | (space ? 1 : 0), w: 5 }];
  let q = Math.floor(index / 7);
  while (q > 0) { q -= 1; parts.unshift({ v: (q % 9) + 7, w: 4 }); q = Math.floor(q / 9); }
  const bits = [];
  for (const p of parts) for (let s = p.w - 1; s >= 0; s--) bits.push((p.v >> s) & 1);
  return bits;
}
function wordFrame(idxs, fast) {
  const bits = fast ? [] : [1, 1];
  idxs.forEach((x, i) => bits.push(...codeword(x, i < idxs.length - 1)));
  if (bits.length >= 72) throw new Error('too long');
  const used = bits.length;
  while (bits.length < 72) bits.push(bits.length !== used ? 1 : 0);
  let v = 0n;
  for (const b of bits) v = (v << 1n) | BigInt(b);
  const raw = P.pack72(v);
  const fr = { raw, frameType: fast ? 4 : 0 };
  const d = P.decodeFrame(fr, dict);
  console.log(`W ${raw} ${fr.frameType} ${b64(d.text || '')}`);
}
wordFrame([500, 1200], false);
wordFrame([70, 71, 72], false);
wordFrame([4000], true);
wordFrame([100000, 6], false);
wordFrame([262000], true);
wordFrame([0, 1, 2, 3, 4, 5], false);
// checksum16 (CMD and MSG payloads): C <text b64> <its 3 characters>
for (const t of ['', 'A', 'HELLO', ':OK1HRA   :HELLO DAN, 73', ':EMAIL-2  :TEST@EXAMPLE.COM HI', 'JS8 ROCKS 0123456789'])
  console.log(`C ${b64(t) || '-'} ${P.checksum16(t)}`);
