// rtty-tape.js — the RTTY palette's tape: each decoder's text in a column
// of its own and under them the merge (rtty-merge.js), all on one time grid,
// so a character every decoder read stands at one height (Dan, 2026-12-11:
// "automatický merge pod dva RTTY dekodéry … zvýraznění a oddělení značek …
// v jednotlivých dekodérech přidat za každý řádek %").
//
//  - the decoders in use stand side by side, a column each (Dan, 2026-12-12:
//    "4 dekodéry jako 4 sloupce a pod nimi sum jako okénko přes všechny
//    čtyři"): its letter, name and share since tuning over it, its text
//    dim, a character the merge did not take on an amber ground. A row is
//    one stretch of the air as wide as a column, the same in every column,
//    so a character every decoder read stands at the same height in each;
//    a pause of up to three characters stays as blanks, a longer one starts
//    a new row under a rule, and so does the merge's line feed (Dan,
//    2026-12-13: "v textu nevidim zadne entry"), without one. A row's share
//    (of the characters the other decoders' vote read without it, those it
//    read the same, rtty-merge.js share()) is in its tip. The calls each
//    decoder read are boxed in its own column too, as in Σ (Dan, 2026-12-27:
//    "detektor značek nejenom v merge okně ale i v jednotlivých
//    dekodérech"): read from that decoder's text alone, over its rows' ends
//    (a column is narrow: every other call runs into the next row).
//  - under the columns, as wide as all of them, the window Σ: the merged
//    text (bright), a line a stretch of the air as wide as the window. What
//    is not final yet (a slower decoder may still change it) grey; a call in
//    a box — bold in the call colour when the spotter has it on the band
//    (spotcalls.js), a known call glued to the words around it boxed on its
//    own; a call taken whole from one decoder marked with that decoder's
//    letter in its tip. DEC off or one decoder: Σ alone.
//  - CLEAN (on by default since 2026-12-13): Σ as running text, a line feed
//    a new line, calls with a space either side.
//
// Plain DOM, no library. The palette (rtty-palette.js) owns the decoders and
// the merge; this only draws.
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

const RttyTape = (() => {
  const CHAR = RttyMerge.CHAR;
  const PAUSE = 12;                  // characters of silence that start a new block (~2 s)
  const MAX_SKIP = 3;                // a shorter pause is kept as blanks, up to this many
  const LETTER = { D: 'D', W: 'C', A: 'A', B: 'B' };
  const GAP_PX = 8;                  // between two decoders' columns (app.css .rt-row gap)
  const esc = (s) => s.replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

  // the calls in one text of the slots — get(slot): its character there ('' none):
  // a slot's index → { a, b, call, known }, a and b its first and last slot. A
  // word is what stands between spaces, line feeds and pauses (WORD_GAP), so
  // it may run over a row's end; a slot this text has nothing in is no gap (a
  // FIGS code of another decoder's). A known call glued to the words around it
  // ("DEJA1ABC", "JA1ABC599") is found inside, the longest first.
  function spans(s, get, inWord) {
    const res = new Map();
    let w = '', at = [], pt = null;
    const flush = () => {
      const c = w.length >= 3 ? inWord(w) : null;
      if (c) {
        const m = { a: at[c.p], b: at[c.p + c.n - 1], call: w.slice(c.p, c.p + c.n), known: c.known };
        for (let i = m.a; i <= m.b; i++) res.set(i, m);
      }
      w = ''; at = [];
    };
    for (let i = 0; i < s.length; i++) {
      const ch = get(s[i]);
      if (!ch) continue;
      if (RttyMerge.sep(ch) || (pt !== null && s[i].t - pt >= RttyMerge.WORD_GAP)) flush();
      pt = s[i].t;
      if (!RttyMerge.sep(ch)) { w += ch; at.push(i); }
    }
    flush();
    return res;
  }
  // a word's call: { p, n, known } — itself, or a known one inside it
  function callIn(w, known) {
    if (RttyMerge.isCallShape(w)) return { p: 0, n: w.length, known: known(w) };
    for (let L = Math.min(13, w.length - 1); L >= 3; L--) {
      for (let p = 0; p + L <= w.length; p++) {
        const c = w.slice(p, p + L);
        if (RttyMerge.isCallShape(c) && known(c)) return { p, n: L, known: true };
      }
    }
    return null;
  }

  // o.el: the scrolling box; o.merge: RttyMerge; o.name(k): a decoder's name;
  // o.known(call): the spotter has it
  function create(o) {
    const el = o.el, merge = o.merge;
    const name = o.name || ((k) => RttyMerge.DEC[k].name);
    const known = o.known || (() => false);
    let clean = false, lines = true;
    el.classList.add('rt-tape');
    el.innerHTML = '<div class="rt-head"></div><div class="rt-empty">Waiting for signal…</div>' +
                   '<div class="rt-cols" hidden></div>' +
                   '<div class="rt-sumh" hidden title="the merge: what the decoders agree on, weighed by how sure each one was">Σ merge</div>' +
                   '<div class="rt-body"></div><span class="rt-probe" aria-hidden="true">0000000000</span>';
    const head = el.querySelector('.rt-head'), body = el.querySelector('.rt-body');
    const cols = el.querySelector('.rt-cols'), sumHead = el.querySelector('.rt-sumh');
    const empty = el.querySelector('.rt-empty'), probe = el.querySelector('.rt-probe');
    let rows = [], crows = [];       // { sig, el }: Σ's lines, the columns' rows
    let width = 0, colW = 0, colKeys = '', headSig = '', wasSplit = false;

    // Σ's characters a line
    function columns() {
      const ch = probe.getBoundingClientRect().width / 10;
      const w = body.clientWidth || el.clientWidth;
      return ch > 0 && w > 0 ? Math.max(12, Math.floor(w / ch) - 1) : 40;
    }

    // the slots into blocks: { from, to, cells: [slot index | -1], rule }
    function layout(W) {
      const s = merge.slots(), out = [];
      let cur = null, col = 0, prevT = null, lf = false, held = false;
      for (let i = 0; i < s.length; i++) {
        let rule = held;
        if (prevT !== null) {
          const gap = (s[i].t - prevT) / CHAR;
          if (gap > PAUSE) { cur = null; rule = true; }
          // one character's time with nothing printed is a FIGS/LTRS code: no blank
          else col += gap < RttyMerge.WORD_GAP / CHAR ? 1 : Math.min(MAX_SKIP + 1, Math.round(gap));
        }
        prevT = s[i].t;
        // the merge's line feed: the next character on a new row (a row
        // already new stays; the line feed itself takes no cell)
        if (s[i].out === '\n') { if (cur) lf = true; held = rule; continue; }
        if (lf && cur) cur = null;
        lf = held = false;
        if (!cur || col >= W) {
          cur = { from: i, to: i, cells: new Array(W).fill(-1), rule };
          out.push(cur);
          col = 0;
        }
        cur.cells[col] = i;
        cur.to = i;
      }
      return out;
    }

    // a word's call, remembered for a few seconds: the same words come at every
    // drawing, the calls known change with the spots (spotcalls.js, 10 s)
    let words = new Map(), wordsAt = 0;
    function inWord(w) {
      if (!words.has(w)) words.set(w, callIn(w, known));
      return words.get(w);
    }
    // the calls of Σ and of the columns shown: text's letter → spans()
    function marksOf(s, show) {
      if (Date.now() - wordsAt > 3000) { words = new Map(); wordsAt = Date.now(); }
      const m = { S: spans(s, (x) => x.out, inWord) };
      for (const k of show) m[k] = spans(s, (x) => (x.by[k] ? x.by[k].ch : ''), inWord);
      return m;
    }
    // a cell's letter in its row's signature: a call begins, or stops, being one
    const markSig = (m, i) => { const k = m.get(i); return k ? (k.known ? '!' : '^') : ''; };
    // a row's cells: each one's html, a call's in its box (its part, where it
    // runs over the row's end)
    function boxed(cells, W, m, cell, tip) {
      let h = '', cur = null;
      for (let c = 0; c < W; c++) {
        const i = cells[c], k = (i >= 0 && m.get(i)) || null;
        if (k !== cur) {
          if (cur) h += '</span>';
          if (k) h += `<span class="rt-call${k.known ? ' sk-call' : ''}" title="${esc(tip(k))}">`;
          cur = k;
        }
        h += cell(i);
      }
      return cur ? `${h}</span>` : h;
    }

    function lineHtml(cells, s, k, W, m) {
      return boxed(cells, W, m, (i) => {
        const x = i >= 0 ? s[i].by[k] : null;
        if (!x) return ' ';
        const o = s[i].out, sp = RttyMerge.sep(x.ch);
        const ch = sp ? ' ' : esc(x.ch);
        return o === x.ch || (sp && (!o || RttyMerge.sep(o))) ? ch : `<span class="rt-diff">${ch}</span>`;
      }, (c) => `${name(k)} read ${c.call}${c.known ? ' — a call the spotter has on this band' : ''}`);
    }
    function mergedHtml(cells, s, W, m) {
      return boxed(cells, W, m, (i) => {
        const ch = i >= 0 && s[i].out && s[i].out !== '\n' ? s[i].out : ' ';
        return i >= 0 && !s[i].final && ch !== ' ' ? `<span class="rt-prov">${esc(ch)}</span>` : esc(ch);
      }, (c) => {
        let from = '';
        for (let x = c.a; x <= c.b && !from; x++) from = s[x].why;
        return (c.known ? 'a call the spotter has on this band' : 'a call') + (from ? ` — taken whole from ${name(from)}` : '');
      });
    }

    // the decoders' columns: a row of every column is the same stretch of
    // the air (layout() at one column's width), so a character every decoder
    // read stands at the same height in each; a row's share in its tip
    function colWidth(n) {
      const ch = probe.getBoundingClientRect().width / 10;
      const w = cols.clientWidth || el.clientWidth;
      const per = (w - (n - 1) * GAP_PX) / n - 6;       // the column's left rule and padding
      return ch > 0 && per > 0 ? Math.max(6, Math.floor(per / ch)) : 12;
    }
    function renderCols(s, show, m) {
      const W = colWidth(show.length);
      if (W !== colW || show.join('') !== colKeys) { colW = W; colKeys = show.join(''); cols.textContent = ''; crows = []; }
      cols.style.setProperty('--rt-n', show.length);
      const blocks = layout(W);
      const atEnd = cols.scrollHeight - cols.scrollTop - cols.clientHeight < 30;
      for (let r = 0; r < blocks.length; r++) {
        const b = blocks[r];
        let sig = `${b.rule ? 1 : 0}|`;
        for (let c = 0; c < W; c++) {
          const i = b.cells[c];
          if (i < 0) { sig += '.'; continue; }
          sig += s[i].out || '_';
          for (const k of show) sig += (s[i].by[k] ? s[i].by[k].ch : '_') + markSig(m[k], i);
        }
        const shares = show.map((k) => merge.share(k, b.from, b.to));
        for (const sh of shares) sig += `|${sh.agree}/${sh.total}/${sh.wait ? 1 : 0}`;
        if (crows[r] && crows[r].sig === sig) continue;
        let h = '';
        show.forEach((k, n) => {
          const sh = shares[n];
          const tip = sh.total ? `${Math.round(100 * sh.agree / sh.total)} % — of the ${sh.total} characters the other decoders read in this row without it, ${sh.agree} read the same` +
                                 (sh.wait ? `; ${sh.wait} not reached yet` : '') : sh.wait ? 'not reached this row yet' : 'the others read nothing in this row';
          h += `<span class="rt-c rt-${k}" title="${esc(name(k))}: ${tip}">${lineHtml(b.cells, s, k, W, m[k])}</span>`;
        });
        let row = crows[r];
        if (!row) { row = { el: document.createElement('div') }; crows[r] = row; cols.appendChild(row.el); }
        row.sig = sig;
        row.el.className = `rt-row${b.rule ? ' rt-rule' : ''}`;
        row.el.innerHTML = h;
      }
      while (crows.length > blocks.length) crows.pop().el.remove();
      if (atEnd) cols.scrollTop = cols.scrollHeight;
    }

    // Σ: the merged line alone, a line a stretch of the air as wide as the window
    function renderSum(s, m) {
      if (clean) { renderClean(s); return; }
      const W = columns();
      if (W !== width || body.dataset.clean === '1') { width = W; body.textContent = ''; rows = []; delete body.dataset.clean; }
      const blocks = layout(W);
      const atEnd = body.scrollHeight - body.scrollTop - body.clientHeight < 30;
      for (let r = 0; r < blocks.length; r++) {
        const b = blocks[r];
        let sig = `${b.rule ? 1 : 0}|`;
        for (let c = 0; c < W; c++) {
          const i = b.cells[c];
          if (i < 0) { sig += '.'; continue; }
          const x = s[i];
          sig += `${x.out || '_'}${x.final ? 1 : 0}${x.why}${markSig(m, i)}`;
        }
        if (rows[r] && rows[r].sig === sig) continue;
        let row = rows[r];
        if (!row) { row = { el: document.createElement('div') }; rows[r] = row; body.appendChild(row.el); }
        row.sig = sig;
        row.el.className = `rt-sline${b.rule ? ' rt-rule' : ''}`;
        row.el.innerHTML = mergedHtml(b.cells, s, W, m);
      }
      while (rows.length > blocks.length) rows.pop().el.remove();
      if (atEnd) body.scrollTop = body.scrollHeight;
    }

    function render() {
      const s = merge.slots(), act = merge.active();
      const show = lines && act.length > 1 ? act : [];
      const split = show.length > 0;
      if (split !== wasSplit) { wasSplit = split; el.classList.toggle('rt-split', split); cols.hidden = !split; sumHead.hidden = !split; }
      empty.hidden = s.length > 0;
      renderHead(act, show);
      const m = marksOf(s, show);
      if (split) renderCols(s, show, m);
      renderSum(s, m.S);
    }

    // over the columns: each decoder's name, its share since tuning (against
    // the others' vote without it — not against the merge, which follows the
    // deepest decoder) and how many characters it alone gave; without the
    // columns the same in a row
    function renderHead(act, show) {
      const st = merge.stats();
      const parts = act.length > 1 ? act.map((k) => {
        const x = st[k], pct = x.total ? `${Math.round(100 * x.agree / x.total)} %` : '–';
        return `<span class="rt-h rt-${k}" title="${esc(name(k))}: since tuning the other decoders read ${x.total} characters without it, it read ${x.agree} of them the same; ${x.only} characters of the merge it alone had">` +
               `<b>${LETTER[k]}</b> ${esc(name(k).replace(/^[A-Z] · /, ''))} ${pct}<small>· ${x.only}</small></span>`;
      }) : [`<span class="rt-h">${esc(act.length ? name(act[0]) : '')}</span>`];
      const sig = `${show.length}|${parts.join('')}`;
      if (sig !== headSig) {
        headSig = sig;
        head.classList.toggle('rt-hcols', show.length > 0);
        head.style.setProperty('--rt-n', show.length || 1);
        head.innerHTML = parts.join('');
      }
    }

    // CLEAN: the merged text alone, running; a call with a space either side
    function renderClean(s) {
      const atEnd = body.scrollHeight - body.scrollTop - body.clientHeight < 30;
      let h = '', w = [], prevT = null;
      const flush = () => {
        if (!w.length) return;
        const word = w.map((x) => x.ch).join('');
        const prov = w.some((x) => !x.final);
        let inner = esc(word);
        if (RttyMerge.isCallShape(word)) inner = ` <span class="rt-call${known(word) ? ' sk-call' : ''}">${inner}</span> `;
        h += prov ? `<span class="rt-prov">${inner}</span>` : inner;
        w = [];
      };
      for (const x of s) {
        if (prevT !== null && (x.t - prevT) / CHAR > PAUSE) { flush(); h += '\n'; }
        else if (prevT !== null && x.t - prevT > RttyMerge.WORD_GAP) { flush(); h += ' '; }
        prevT = x.t;
        if (!x.out) continue;
        if (x.out === ' ') { flush(); h += ' '; continue; }
        if (x.out === '\n') { flush(); h += '\n'; continue; }
        w.push({ ch: x.out, final: x.final });
      }
      flush();
      // one line feed for CR LF LF and a pause together; no blanks at a line's ends
      h = h.replace(/ {2,}/g, ' ').replace(/ *\n[ \n]*/g, '\n').replace(/^\n/, '');
      if (rows.length || body.dataset.clean !== '1') { body.textContent = ''; rows = []; width = 0; body.dataset.clean = '1'; }
      if (body.innerHTML !== h) body.innerHTML = h;
      if (atEnd) body.scrollTop = body.scrollHeight;
    }

    const reset = () => { body.textContent = ''; rows = []; width = 0; delete body.dataset.clean;
                          cols.textContent = ''; crows = []; colW = 0; };
    return {
      render,
      setClean(v) {
        clean = !!v;
        el.classList.toggle('rt-clean', clean);
        reset();
      },
      setLines(v) { lines = !!v; reset(); },
      clear() { reset(); headSig = ''; },
    };
  }

  return { create, spans, callIn, LETTER };
})();

if (typeof module !== 'undefined' && module.exports) module.exports = RttyTape;
