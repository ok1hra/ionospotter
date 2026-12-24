// make-inbox-vectors.js — the inbox gate's JS8 vectors (tests/js8/inbox-vectors.txt)
// from WIFILT's own js8-protocol.js (web/js8/, copied unchanged): messages as
// WIFILT builds them for the air — directed to a call, to a group, relayed,
// left with another station (MSG TO:), single frames — each frame's text as
// its decodeFrame reads it, the finished message as its ActivityStore puts
// it together (the same line shapes as make-aprs-vectors.js).
//
//   node tests/js8/make-inbox-vectors.js web/js8 > tests/js8/inbox-vectors.txt
//
// Lines: M <name> <frames> <from> <to> <command, _ for a space> <payload b64> <checksumOk>
//        F <raw> <frameType> <text b64>    (the message's frames, in order)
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
  if (!msg) for (const e of store.expire(1798000000000 + 3600000)) if (e.type === 'message') msg = e.message;
  const dd = msg && msg.directed;
  console.log(`M ${name} ${frames.length} ${dd ? dd.from : '-'} ${dd ? dd.to : '-'} ` +
              `${dd ? dd.command.trim().replace(/ /g, '_') || '-' : '-'} ${b64(msg ? msg.payload : '') || '-'} ${msg ? (msg.checksumOk ? 1 : 0) : 0}`);
  for (const l of lines) console.log(l);
}

message('text', { myCall: 'OK2ABC', toCall: 'OK1HRA', text: 'HELLO DAN HOW ARE YOU', mode: 0 });
message('text-fast', { myCall: 'OK2ABC', toCall: 'OK1HRA', text: 'HELLO DAN HOW ARE YOU', mode: 1 });
message('msg', { myCall: 'OK2ABC', toCall: 'OK1HRA', text: 'MSG SEE YOU ON 40M', mode: 0 });
message('snr-query', { myCall: 'OK2ABC', toCall: 'OK1HRA', text: 'SNR?', mode: 0 });
message('snr', { myCall: 'OK2ABC', toCall: 'OK1HRA', text: 'SNR -12', mode: 0 });
message('hb-ack', { myCall: 'OK2ABC', toCall: 'OK1HRA', text: 'HEARTBEAT SNR -10', mode: 0 });
message('msg-to', { myCall: 'OK2ABC', toCall: 'OK1XYZ', text: 'MSG TO:OK1HRA PSE QSY 7078', mode: 0 });
message('relay', { myCall: 'OK2ABC', toCall: 'OK1XYZ', text: '>OK1HRA HELLO VIA RELAY', mode: 0 });
message('relay-hop', { myCall: 'OK2ABC', toCall: 'OK1XYZ', text: '>OK1HRA>OK7DEF HI TOM', mode: 0 });
message('relayed', { myCall: 'OK1XYZ', toCall: 'OK1HRA', text: '>HELLO VIA RELAY DE OK2ABC', mode: 0 });
message('portable', { myCall: 'OK2ABC', toCall: 'OK1HRA/P', text: 'HELLO PORTABLE', mode: 0 });
message('compound-to', { myCall: 'OK2ABC', toCall: 'PA/OK1HRA', grid: 'JO70', text: 'HELLO HOLLAND', mode: 0 });
message('group', { myCall: 'OK2ABC', toCall: '@EMCOMM', text: 'NET AT 1900Z', mode: 0 });
message('other', { myCall: 'OK2ABC', toCall: 'OK1XYZ', text: 'HELLO', mode: 0 });
message('other-msg', { myCall: 'OK2ABC', toCall: 'OK1XYZ', text: 'MSG HELLO TOM', mode: 0 });
message('from-portable', { myCall: 'OK2ABC/P', toCall: 'OK1HRA', text: 'HI FROM THE HILL', mode: 0 });
message('long', { myCall: 'OK2ABC', toCall: 'OK1HRA', text: 'THE QUICK BROWN FOX JUMPS OVER THE LAZY DOG 0123456789 73', mode: 0 });
