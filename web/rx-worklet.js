// rx-worklet.js — Fast RX's sound on the audio thread (rx-dsp.js does the
// work; loaded into the same AudioWorkletGlobalScope first). The page posts
// the board's packets and its settings; the processor answers with its
// buffer, the S-meter and its counters ten times a second.
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

class FastRxProcessor extends AudioWorkletProcessor {
  constructor() {
    super();
    this.rx = new globalThis.RxDsp.Rx(sampleRate);
    this.n = 0;
    this.port.onmessage = (e) => {
      const m = e.data;
      if (m.t === 'iq') this.rx.push(m.iq, m.n, m.idx);
      else if (m.t === 'mode') this.rx.setMode(m.mode, m.bw, m.pitch, m.lo);
      else if (m.t === 'target') this.rx.target = Math.max(24, Math.round(m.ms * 12));
      else if (m.t === 'vol') this.rx.gain = m.v;
      else if (m.t === 'mute') this.rx.mute = !!m.on;
      else if (m.t === 'flush') { this.rx.r = this.rx.w - this.rx.target; this.rx.lastIdx = null; }
    };
  }
  process(inputs, outputs) {
    const out = outputs[0];
    const ch = out[0];
    this.rx.render(ch, ch.length);
    for (let c = 1; c < out.length; c++) out[c].set(ch);
    this.n += ch.length;
    if (this.n >= sampleRate / 10) {
      this.n = 0;
      const s = this.rx.stats();
      s.t = 'stats';
      s.level = this.rx.level();
      this.port.postMessage(s);
    }
    return true;
  }
}

registerProcessor('fastrx', FastRxProcessor);
