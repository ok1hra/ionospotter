// rtty-merge.js — the RTTY palette's merge: several decoders read the same
// audio (DeepRTTY, WIFILT's classic one, IonoTTY's A and B), and this picks
// for the operator what to take from which (Dan, 2026-12-11: "automatický
// merge … který bude za operátora vybírat, co z kterého dekodéru vytáhnout").
//
// Every decoder counts the same audio samples, so a character decoded by
// several of them carries nearly the same `t` (its start bit). Characters
// are gathered into SLOTS by time — one slot one character on the air, a
// decoder at most once in a slot — and each slot is voted:
//
//  - each candidate (a character, or none) is scored by how likely every
//    decoder's output is if it were the truth: a decoder that wrote the
//    candidate adds log P(right | its certainty), one that wrote another
//    character log P(wrong)/K, one that wrote nothing while writing around
//    the slot log P(it misses one); for "none", a character written is
//    log P(it makes one up). P(right | certainty) is measured per decoder
//    (ACC below: synthetic RTTY from +10 to −11 dB and in fading against the
//    characters sent) — DeepRTTY's own probability, A/B's weakest bit, the
//    classic one's tone ratio, each calibrated on its own;
//  - a decoder whose squelch is shut (nothing within three slots either way)
//    is no evidence at all, so a deep decoder alone under the noise is not
//    outvoted by the shallow ones' silence;
//  - the best score wins; a tie goes to the deeper decoder.
//
// Then by words: where one decoder's text over a word's slots holds a call
// the palette knows (spotted on the band, or the merged text's own call
// heard twice) and the vote made something else of it, that decoder's
// characters are taken for those slots whole — a call is not stitched from
// letters of different decoders.
//
// A slot is final once every decoder in use has passed its time (each one's
// delay is learnt: DeepRTTY reads 12-s windows, so it lags by seconds); until
// then the vote may still change. Each decoder's share is counted over the
// final slots against the vote of the OTHER decoders, without it (Dan,
// 2026-12-13: against the merge DeepRTTY stood at 100 % for good, with
// visibly less text — the merge follows it, so it was measured against
// itself): TOTAL = the characters the others' vote printed, AGREE = those it
// read the same, ONLY = the merged characters it alone had. A decoder silent
// where the others read text loses there; one reading alone under the noise
// neither wins nor loses (the others' vote is empty).
//
// A line feed is a character of its own ('\n', a CR is dropped): the tape
// starts a new line on it. IonoTTY's A and B print a space for it, so a
// space and a line feed are the same reading in the vote, and a line feed
// wins a tie.
//
// What it gives, measured 2026-12-11 on synthetic RTTY (tests/rtty-synth.js,
// 42 runs of 9 contest lines: +10 … −11 dB, flat fading 0.8 Hz and selective
// fading 1.5 Hz at +9 … 0 dB; the palette's decoders as it drives them,
// tests/rtty-merge-run.js), CER of the merged text against each decoder's:
//   all four:     merged 18.2 %, DeepRTTY 18.2 %, classic 46.5 %, A 48.6 %, B 48.8 %
//   without Deep: merged 44.0 % — the best of the three alone 46.5 %
// DeepRTTY reads what the others read and more, in every condition tried, so
// with it on the merge follows it and takes from the others only where it
// wrote nothing or was unsure and they were sure (as IonoTTY measured: on
// its −6…−10 dB set DeepRTTY 179 calls of 270, A and B 64). What the others
// bring there is speed (their text at once, DeepRTTY's seconds later) and a
// reading where DeepRTTY is off, slow or loading. Real air is not synthetic:
// the shares on the tape say what each decoder gave on the station heard.
//
// Pure (no DOM): the tape (rtty-tape.js) draws it, the gate rtty-merge runs
// it in node.
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

const RttyMerge = (() => {
  const CHAR = 8000 / 45.45 * 7.5;            // one character in audio samples (1.5 stop bits)
  // the decoders, deepest first (the order breaks a tie):
  //   acc   P(the character is right) by its certainty, in the bins of BINS
  //   wc    P(it writes something) where a character was sent, and
  //   wn    … where none was (a LTRS/FIGS code), both by how sure its
  //         characters around were (their mean certainty, NB bins) — so the
  //         silence of a decoder sure of itself is strong evidence, that of
  //         one guessing is little
  //   sc    P(it writes nothing at all around) where a character was sent,
  //   sn    … where no signal was (DeepRTTY has no squelch: its silence
  //         means no signal; A's and B's squelch shut means the same, less sure)
  //   lag   the least delay assumed, whatever was measured (audio samples):
  //         DeepRTTY's window is 12 s, and its merger holds a window's end back
  //         for the next one, so its first window comes early and the second late
  // Measured 2026-12-11 on 16 synthetic runs (+0 … −11 dB, fading 0.8 Hz at
  // +6 … −3 dB; 3232 characters sent; tests/rtty-synth.js, the gate's
  // tests/rtty-merge-run.js): a certainty bin's share of right characters.
  const BINS = [0.2, 0.4, 0.6, 0.8, 0.9, 0.95];
  const NB = [0.5, 0.7, 0.85, 0.95];
  const DEC = {
    D: { name: 'DeepRTTY', acc: [0.21, 0.22, 0.39, 0.60, 0.70, 0.86, 0.99],
         wc: [0.555, 0.744, 0.885, 0.959, 0.997], wn: [0.229, 0.158, 0.149, 0.031, 0.004], sc: 0.03, sn: 0.96, lag: 12.5 * 8000 },
    A: { name: 'A · ML', acc: [0.51, 0.73, 0.85, 0.91, 0.97, 0.99, 0.995],
         wc: [0.782, 0.811, 0.927, 0.922, 0.954], wn: [0.148, 0.067, 0.02, 0.02, 0.01], sc: 0.30, sn: 0.95, lag: 1.5 * 8000 },
    B: { name: 'B · Bayes', acc: [0.48, 0.72, 0.93, 0.98, 0.99, 0.995, 0.995],
         wc: [0.823, 0.91, 0.957, 0.96, 0.96], wn: [0.111, 0.02, 0.02, 0.018, 0.01], sc: 0.25, sn: 0.94, lag: 1.5 * 8000 },
    W: { name: 'Classic', acc: [0.18, 0.29, 0.49, 0.67, 0.74, 0.74, 0.83],
         wc: [0.846, 0.905, 0.96, 0.988, 0.995], wn: [0.55, 0.36, 0.094, 0.018, 0.005], sc: 0.01, sn: 0.76, lag: 0.6 * 8000 },
  };
  const K = 6;                                // a wrong character: one of about this many (a bit or two off)
  // the classical demodulators (the classic one, A, B): one noise makes them
  // read the same wrong character and miss the same one, so they are not
  // independent witnesses (measured: three of them outvoted a right DeepRTTY
  // 72 times in 1818 characters when summed as independent). The group's
  // score is its best member's + BETA × the others', × GAMMA against
  // DeepRTTY's (both tuned on the runs above: BETA lets two agreeing
  // classical decoders outweigh one where DeepRTTY is off, GAMMA keeps them
  // from outvoting it where it is on)
  const GROUP = { W: 1, A: 1, B: 1 };
  const BETA = 0.45, GAMMA = 0.35;
  const bin = (edges, v) => { let b = 0; while (b < edges.length && v >= edges[b]) b++; return b; };
  // How the classical decoders do NOW: their agreement with DeepRTTY where it
  // was sure (p ≥ ANCHOR), over about the last 20 such characters. A
  // decoder's certainty is no better than that — in fading the classic
  // one's "sure" characters were right 15 % of the time (93 % without), so
  // its own certainty cannot say it, the conditions can.
  const ANCHOR = 0.95, R_RATE = 0.05;
  const ORDER = ['D', 'A', 'B', 'W'];
  // each decoder's character time on one clock, the start bit's first sample
  // (measured on synthetic RTTY against the sent characters, tests/rtty-synth.js):
  // DeepRTTY's token at model sample s is at s × 2.5 − DEEP_T audio samples (its
  // spike sits 0.3 of a character in, the 121-tap low-pass 60 samples late);
  // WIFILT's frameStartSample is CLASSIC_T late; IonoTTY's A and B within 15.
  const DEEP_T = 756, CLASSIC_T = 100;
  const TOL = 0.5 * CHAR;                     // a character this near a slot belongs to it
  const OFF_MAX = 0.25 * CHAR;                 // how far a decoder's clock may be learnt off
  const NEAR = 3;                             // slots either way that say a decoder is writing
  const KEEP = 4000;                          // slots kept
  const LAG_WIN = 60 * 8000;
  // characters this near are one word: a FIGS/LTRS code takes a character's
  // time on the air and prints nothing ("OK" FIGS "1" LTRS "RTY")
  const WORD_GAP = 2.6 * CHAR;                  // a decoder's delay: the most within this (audio samples)

  // An amateur call as it stands alone: a prefix with a digit, letters after
  // (W1AW, OK1HRA/P, 9A1A, 3D2XX, VP2E/W1XX)
  const CALL = /^(?:[A-Z0-9]{1,4}\/)?(?:[A-Z]{1,2}|[A-Z][0-9]|[0-9][A-Z])[0-9]{1,4}[A-Z]{1,4}(?:\/[A-Z0-9]{1,4})?$/;
  const isCallShape = (w) => w.length >= 3 && w.length <= 13 && CALL.test(w);
  // a space or a line feed: between words
  const sep = (c) => c === ' ' || c === '\n';
  const same = (a, b) => a === b || (sep(a) && sep(b));

  // opts.known(call) → true for a call the palette knows (spotted calls)
  function create(opts = {}) {
    const known = opts.known || (() => false);
    const beta = Number.isFinite(opts.beta) ? opts.beta : BETA;
    const gamma = Number.isFinite(opts.gamma) ? opts.gamma : GAMMA;
    const rel = {};                           // a decoder's agreement with sure DeepRTTY characters, lately
    const accOf = (k, p) => Math.min(DEC[k].acc[bin(BINS, p)], rel[k] === undefined ? 1 : Math.max(0.05, rel[k]));
    let slots = [];                           // sorted by t: { t, by: {k: {ch, p, t}}, out, final, why, act }
    let active = new Set(ORDER);
    const off = {}, lag = {}, last = {}, lags = {}, floor = {};
    const stats = {};
    let base = 0;                             // stats since (a slot index never goes below)
    const heard = new Map();                  // call → times the final merged text had it
    let dirty = Infinity;                     // the first slot whose output may have changed
    let nFinal = 0;                           // the final slots: always the first ones
    let now = 0;
    function resetStats() { for (const k of ORDER) stats[k] = { agree: 0, total: 0, only: 0 }; }
    resetStats();
    for (const k of ORDER) { off[k] = 0; lag[k] = floor[k] = DEC[k].lag; last[k] = -Infinity; lags[k] = []; }

    const g = (k, p) => (Number.isFinite(p) ? Math.max(0, Math.min(1, p)) : 0.5);

    function findSlot(k, t) {
      // binary search for the first slot at or after t − TOL
      let lo = 0, hi = slots.length;
      while (lo < hi) { const m = (lo + hi) >> 1; if (slots[m].t < t - TOL) lo = m + 1; else hi = m; }
      let best = -1, bd = Infinity;
      for (let i = lo; i < slots.length && slots[i].t <= t + TOL; i++) {
        const s = slots[i];
        if (i < nFinal || s.by[k]) continue;
        const d = Math.abs(s.t - t);
        if (d < bd) { bd = d; best = i; }
      }
      return { at: best, ins: lo };
    }

    // a decoder's character: ch (one character, ' ' a space), t (audio
    // sample of its start bit), p (its certainty 0..1), at (when it came)
    function push(k, ch, t, p, at) {
      if (!DEC[k] || !ch || ch === '\r') return;
      now = Math.max(now, at);
      // how late this decoder hands a character over: the most of the last
      // minute (DeepRTTY's first characters of a window come 10 s late, its
      // last ones 2 s — a mean would close slots its next window still fills)
      const L = lags[k];
      L.push([at, at - t]);
      while (L.length && L[0][0] < at - LAG_WIN) L.shift();
      lag[k] = L.reduce((m, x) => Math.max(m, x[1]), floor[k]);
      last[k] = Math.max(last[k], t);
      const tc = t - off[k];
      const { at: i, ins } = findSlot(k, tc);
      let s;
      if (i >= 0) {
        s = slots[i];
        // the decoder's clock against the others' where it reads the same
        const others = Object.keys(s.by).filter((o) => s.by[o].ch === ch);
        if (others.length) {
          const ref = others.reduce((a, o) => a + s.by[o].t - off[o], 0) / others.length;
          off[k] = Math.max(-OFF_MAX, Math.min(OFF_MAX, off[k] + 0.05 * (t - ref - off[k])));
        }
        s.by[k] = { ch, p: g(k, p), t };
        const ks = Object.keys(s.by);
        s.t = ks.reduce((a, o) => a + s.by[o].t - off[o], 0) / ks.length;
        markDirty(i);
      } else {
        // a slot among the final ones cannot be made any more: past the horizon
        if (ins < nFinal) return;
        s = { t: tc, by: { [k]: { ch, p: g(k, p), t } }, out: '', final: false, why: '' };
        slots.splice(ins, 0, s);
        markDirty(ins);
      }
    }
    function markDirty(i) { if (i < dirty) dirty = i; }

    // decoder k around slot i: the mean certainty of its characters within
    // NEAR slots either way, or −1 when it has fewer than two there (silent)
    function around(k, i) {
      let n = 0, sp = 0;
      for (let j = Math.max(0, i - NEAR); j <= Math.min(slots.length - 1, i + NEAR); j++) {
        if (j !== i && slots[j].by[k]) { n++; sp += slots[j].by[k].p; }
      }
      return n >= 2 ? sp / n : -1;
    }
    // one decoder's log-likelihood of its output in slot i if the truth were c ('' = none)
    function ll(k, i, c) {
      const x = slots[i].by[k];
      // where it has not delivered yet (DeepRTTY seconds behind), its silence is no evidence
      if (!x && slots[i].t > Math.max(last[k], now - lag[k])) return 0;
      const nb = around(k, i);
      if (!x && nb < 0) return Math.log(c ? DEC[k].sc : DEC[k].sn);
      const b = bin(NB, nb < 0 ? 0 : nb);
      const wc = DEC[k].wc[b], wn = DEC[k].wn[b];
      if (!x) return Math.log(1 - (c ? wc : wn));
      if (!c) return Math.log(wn / K);
      const a = accOf(k, x.p);
      return Math.log(wc) + (same(x.ch, c) ? Math.log(a) : Math.log((1 - a) / K));
    }
    function score(i, c, ks) {
      let v = 0;
      const cl = [];
      for (const k of ks) { if (GROUP[k]) cl.push(ll(k, i, c)); else v += ll(k, i, c); }
      if (cl.length) {
        // the classical decoders err together (the same noise, the same bit
        // flips): the one that fits best counts whole, the others BETA
        cl.sort((x, y) => y - x);
        let g = cl[0];
        for (let j = 1; j < cl.length; j++) g += beta * cl[j];
        v += gamma * g;
      }
      return v;
    }
    function vote(i, ks) {
      const s = slots[i];
      const cands = [];
      for (const k of ks) if (s.by[k] && !cands.includes(s.by[k].ch)) cands.push(s.by[k].ch);
      // a line feed and a space score the same: the line feed first, it wins the tie
      const lf = cands.indexOf('\n');
      if (lf > 0) { cands.splice(lf, 1); cands.unshift('\n'); }
      let best = '', bs = score(i, '', ks);
      for (const c of cands) {
        const v = score(i, c, ks);
        if (v > bs) { bs = v; best = c; }
      }
      return best;
    }
    // slot i voted: the merge, and for each decoder the others' vote without it (s.lo)
    function voteAll(i) {
      const s = slots[i], ks = ORDER.filter((k) => active.has(k));
      s.lo = {};
      if (ks.length > 1) for (const k of ks) s.lo[k] = vote(i, ks.filter((x) => x !== k));
      return vote(i, ks);
    }

    // a word's slots [i, j]: a decoder's text over them holding a known call
    // that the vote made something else of → that decoder's characters
    function words(from) {
      let i = from;
      while (i > 0 && slots[i - 1].out && !sep(slots[i - 1].out)) i--;
      for (; i < slots.length;) {
        if (!slots[i].out || sep(slots[i].out)) { i++; continue; }
        let j = i;
        while (j + 1 < slots.length && slots[j + 1].out && !sep(slots[j + 1].out) && slots[j + 1].t - slots[j].t < WORD_GAP) j++;
        wordFix(i, j);
        i = j + 1;
      }
    }
    function textOf(k, i, j) {
      let s = '';
      const at = [];
      for (let x = i; x <= j; x++) { const c = slots[x].by[k]; if (c && !sep(c.ch)) { s += c.ch; at.push(x); } }
      return { s, at };
    }
    function wordFix(i, j) {
      // widen by a slot each side: a call may have one character outside the vote's word
      const a = Math.max(0, i - 1), b = Math.min(slots.length - 1, j + 1);
      let w = '';
      for (let x = i; x <= j; x++) w += slots[x].out;
      for (const k of ORDER) {
        if (!active.has(k)) continue;
        const { s, at } = textOf(k, a, b);
        if (s.length < 3) continue;
        for (const call of callsIn(s)) {
          if (w.includes(call)) return;        // the vote has it already
          const p = s.indexOf(call);
          const x0 = at[p], x1 = at[p + call.length - 1];
          if (x0 < nFinal) return;
          for (let x = x0; x <= x1; x++) {
            const c = slots[x].by[k];
            slots[x].out = c ? c.ch : '';
            slots[x].why = k;
          }
          return;
        }
      }
    }
    // known calls inside a string (whole, or glued to its neighbours: "DEJA1ABC")
    function callsIn(s) {
      const out = [];
      for (let L = Math.min(13, s.length); L >= 3; L--) {
        for (let p = 0; p + L <= s.length; p++) {
          const c = s.slice(p, p + L);
          if (isCallShape(c) && (known(c) || (heard.get(c) || 0) >= 2)) out.push(c);
        }
        if (out.length) return out;
      }
      return out;
    }

    // re-vote what changed, finalize what every decoder has passed; returns
    // the first slot index whose output changed (Infinity: none)
    function update(at) {
      if (Number.isFinite(at)) now = Math.max(now, at);
      const changed = dirty;
      if (Number.isFinite(dirty)) {
        const from = Math.max(0, dirty - NEAR - 1);
        for (let i = Math.max(from, nFinal); i < slots.length; i++) { slots[i].v = slots[i].out = voteAll(i); slots[i].why = ''; }
        words(from);
        dirty = Infinity;
      }
      // the horizon: the slowest decoder in use
      let h = 0;
      for (const k of active) h = Math.max(h, lag[k]);
      const edge = now - h - CHAR;
      // what becomes final is voted once more now that every decoder has
      // passed it: a silence voted on before DeepRTTY's window got there counts now
      let j = nFinal, rv = Infinity;
      while (j < slots.length && slots[j].t < edge) j++;
      for (let i = nFinal; i < j; i++) {
        const o = voteAll(i);
        if (o !== slots[i].v) { slots[i].v = slots[i].out = o; slots[i].why = ''; rv = Math.min(rv, i); }
      }
      if (rv < Infinity) words(Math.max(0, rv - NEAR - 1));
      let fin = -1;
      while (nFinal < slots.length && slots[nFinal].t < edge) { finalize(nFinal); fin = nFinal; nFinal++; }
      if (slots.length > KEEP) { const cut = slots.length - KEEP; slots.splice(0, cut); nFinal = Math.max(0, nFinal - cut); return 0; }
      return Math.min(changed, rv, fin >= 0 ? fin : Infinity);
    }
    function finalize(i) {
      const s = slots[i];
      s.final = true;
      s.act = [...active];
      const d = s.by.D;
      if (d && d.p >= ANCHOR && !sep(d.ch)) {
        for (const k of s.act) {
          if (k === 'D' || !s.by[k]) continue;
          const r = rel[k] === undefined ? 0.9 : rel[k];
          rel[k] = r + R_RATE * ((s.by[k].ch === d.ch ? 1 : 0) - r);
        }
      }
      const o = s.out;
      if (o && !sep(o)) {
        let n = 0;
        for (const k of s.act) if (s.by[k] && s.by[k].ch === o) n++;
        if (n === 1) for (const k of s.act) if (s.by[k] && s.by[k].ch === o) stats[k].only++;
      }
      for (const k of s.act) {
        const lo = s.lo && s.lo[k];
        if (!lo || sep(lo)) continue;
        stats[k].total++;
        if (s.by[k] && s.by[k].ch === lo) stats[k].agree++;
      }
      // the merged text's calls, to know a call heard twice
      if (!o || sep(o)) {
        let w = '', j = i - 1;
        while (j >= 0 && slots[j].out && !sep(slots[j].out) && slots[j].final &&
               (j === i - 1 || slots[j + 1].t - slots[j].t < WORD_GAP)) { w = slots[j].out + w; j--; }
        if (isCallShape(w)) heard.set(w, (heard.get(w) || 0) + 1);
      }
    }

    // decoder k's share of slots i…j (provisional ones too): of the
    // characters the others' vote printed without it, those it has passed
    // (total) and read the same (agree), and how many it has not reached yet
    // (wait: DeepRTTY seconds behind)
    function share(k, i, j) {
      let agree = 0, total = 0, wait = 0;
      for (let x = i; x <= j; x++) {
        const s = slots[x], o = s.lo && s.lo[k];
        if (!o || sep(o)) continue;
        if (!s.by[k] && !s.final && s.t > Math.max(last[k], now - lag[k])) { wait++; continue; }
        total++;
        if (s.by[k] && s.by[k].ch === o) agree++;
      }
      return { agree, total, wait };
    }

    return {
      push, update, share,
      resetStats,
      setActive(ks) { active = new Set(ks.filter((k) => DEC[k])); markDirty(0); },
      active: () => ORDER.filter((k) => active.has(k)),
      slots: () => slots,
      stats: () => stats,
      lag: (k) => lag[k],
      offset: (k) => off[k],
      reliability: (k) => rel[k],
      // the least delay to wait for decoder k (DeepRTTY on a slow computer:
      // its window, 12 s, and what one takes to compute)
      setLag(k, samples) {
        floor[k] = Math.max(DEC[k].lag, samples);
        lag[k] = Math.max(floor[k], lags[k].reduce((m, x) => Math.max(m, x[1]), 0));
      },
      clear() { slots = []; nFinal = 0; heard.clear(); resetStats(); dirty = Infinity; for (const k of ORDER) { off[k] = 0; last[k] = -Infinity; } },
      // the merged text (final and not), for the gate and the palette over another tab
      // the merged text; a pause on the air (over a word's gap) is a space
      text() {
        let s = '', pt = null;
        for (const x of slots) {
          if (!x.out) continue;
          const c = x.out === '\n' ? ' ' : x.out;
          if (pt !== null && x.t - pt > WORD_GAP && c !== ' ' && s[s.length - 1] !== ' ') s += ' ';
          s += c; pt = x.t;
        }
        return s;
      },
    };
  }

  return { create, DEC, ORDER, CHAR, WORD_GAP, isCallShape, sep, DEEP_T, CLASSIC_T };
})();

if (typeof module !== 'undefined' && module.exports) module.exports = RttyMerge;
