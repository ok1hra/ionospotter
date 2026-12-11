// rtty-tape.js — the RTTY palette's tape: each decoder's text on a line of
// its own and under them the merge (rtty-merge.js), all on one time grid, so
// a character every decoder read stands in one column (Dan, 2026-12-11:
// "automatický merge pod dva RTTY dekodéry … zvýraznění a oddělení značek …
// v jednotlivých dekodérech přidat za každý řádek %").
//
//  - a block is one stretch of the air as wide as the palette: a line a
//    decoder in use (its letter at the left, dim; a character the merge did
//    not take on an amber ground), then the merged line (bright). A slot is
//    one character on the air; a pause of up to three characters stays as
//    blanks, a longer one starts a new block under a rule.
//  - each decoder's line ends with its share of the block: the merged
//    characters it had the same (rtty-merge.js share()); the head keeps the
//    whole count since tuning — that share and how many it alone had.
//  - the merged line: what is not final yet (a slower decoder may still
//    change it) grey; a call in a box — bold in the call colour when the
//    spotter has it on the band (spotcalls.js), a known call glued to the
//    words around it boxed on its own; a call taken whole from one decoder
//    marked with that decoder's letter in its tip.
//  - CLEAN: the merged text alone, running, calls with a space either side.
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
  const esc = (s) => s.replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

  // o.el: the scrolling box; o.merge: RttyMerge; o.name(k): a decoder's name;
  // o.known(call): the spotter has it
  function create(o) {
    const el = o.el, merge = o.merge;
    const name = o.name || ((k) => RttyMerge.DEC[k].name);
    const known = o.known || (() => false);
    let clean = false, lines = true;
    el.classList.add('rt-tape');
    el.innerHTML = '<div class="rt-head"></div><div class="rt-empty">Waiting for signal…</div>' +
                   '<div class="rt-body"></div><span class="rt-probe" aria-hidden="true">0000000000</span>';
    const head = el.querySelector('.rt-head'), body = el.querySelector('.rt-body');
    const empty = el.querySelector('.rt-empty'), probe = el.querySelector('.rt-probe');
    let rows = [];                   // { sig, el }
    let width = 0, headSig = '';

    function columns() {
      const ch = probe.getBoundingClientRect().width / 10;
      const w = body.clientWidth || el.clientWidth;
      // the line's letter (2 characters) and its share (5) beside the text
      return ch > 0 && w > 0 ? Math.max(12, Math.floor(w / ch) - 7) : 40;
    }

    // the slots into blocks: { from, to, cells: [slot index | -1], rule }
    function layout(W) {
      const s = merge.slots(), out = [];
      let cur = null, col = 0, prevT = null;
      for (let i = 0; i < s.length; i++) {
        let rule = false;
        if (prevT !== null) {
          const gap = (s[i].t - prevT) / CHAR;
          if (gap > PAUSE) { cur = null; rule = true; }
          // one character's time with nothing printed is a FIGS/LTRS code: no blank
          else col += gap < RttyMerge.WORD_GAP / CHAR ? 1 : Math.min(MAX_SKIP + 1, Math.round(gap));
        }
        if (!cur || col >= W) {
          cur = { from: i, to: i, cells: new Array(W).fill(-1), rule };
          out.push(cur);
          col = 0;
        }
        cur.cells[col] = i;
        cur.to = i;
        prevT = s[i].t;
      }
      return out;
    }

    // the merged line's words over a block's cells → [{ a, b, call, known, why }]
    function marks(cells, s) {
      const res = [];
      let a = -1, w = '', at = [];
      const flush = () => {
        if (a < 0) return;
        if (RttyMerge.isCallShape(w)) {
          res.push({ a: at[0], b: at[at.length - 1], known: known(w) });
        } else {
          // a known call glued to its neighbours ("DEJA1ABC", "JA1ABC599")
          for (let L = Math.min(13, w.length - 1); L >= 3; L--) {
            let hit = false;
            for (let p = 0; p + L <= w.length; p++) {
              const c = w.slice(p, p + L);
              if (RttyMerge.isCallShape(c) && known(c)) {
                res.push({ a: at[p], b: at[p + L - 1], known: true });
                hit = true;
                break;
              }
            }
            if (hit) break;
          }
        }
        a = -1; w = ''; at = [];
      };
      for (let c = 0; c < cells.length; c++) {
        const i = cells[c], ch = i >= 0 ? s[i].out : '';
        if (!ch || ch === ' ') { flush(); continue; }
        if (a < 0) a = c;
        w += ch; at.push(c);
      }
      flush();
      return res;
    }

    function lineHtml(cells, s, k, W) {
      let h = '';
      for (let c = 0; c < W; c++) {
        const i = cells[c];
        if (i < 0) { h += ' '; continue; }
        const x = s[i].by[k];
        if (!x) { h += ' '; continue; }
        const o = s[i].out;
        const ch = x.ch === ' ' ? ' ' : esc(x.ch);
        h += o === x.ch || (x.ch === ' ' && !o) ? ch : `<span class="rt-diff">${ch}</span>`;
      }
      return h;
    }
    function mergedHtml(cells, s, W) {
      const m = marks(cells, s);
      let h = '', mi = 0;
      for (let c = 0; c < W; c++) {
        if (mi < m.length && c === m[mi].a) {
          const k = m[mi], from = [];
          for (let x = k.a; x <= k.b; x++) { const i = cells[x]; if (i >= 0 && s[i].why) from.push(s[i].why); }
          const tip = (k.known ? 'a call the spotter has on this band' : 'a call') +
                      (from.length ? ` — taken whole from ${name(from[0])}` : '');
          h += `<span class="rt-call${k.known ? ' sk-call' : ''}" title="${esc(tip)}">`;
        }
        const i = cells[c];
        const ch = i >= 0 && s[i].out ? s[i].out : ' ';
        h += i >= 0 && !s[i].final && ch !== ' ' ? `<span class="rt-prov">${esc(ch)}</span>` : esc(ch);
        if (mi < m.length && c === m[mi].b) { h += '</span>'; mi++; }
      }
      return h;
    }

    function render() {
      const s = merge.slots(), act = merge.active();
      empty.hidden = s.length > 0;
      renderHead(act);
      if (clean) { renderClean(s); return; }
      const W = columns();
      if (W !== width) { width = W; body.textContent = ''; rows = []; }
      const blocks = layout(W);
      const atEnd = el.scrollHeight - el.scrollTop - el.clientHeight < 40;
      const show = lines && act.length > 1 ? act : [];
      for (let r = 0; r < blocks.length; r++) {
        const b = blocks[r];
        let sig = `${b.rule ? 1 : 0}|${show.join('')}|`;
        for (let c = 0; c < W; c++) {
          const i = b.cells[c];
          if (i < 0) { sig += '.'; continue; }
          const x = s[i];
          sig += `${x.out || '_'}${x.final ? 1 : 0}${x.why}`;
          for (const k of show) sig += x.by[k] ? x.by[k].ch : '_';
        }
        const shares = show.map((k) => merge.share(k, b.from, b.to));
        for (const sh of shares) sig += `|${sh.agree}/${sh.total}/${sh.wait ? 1 : 0}`;
        if (rows[r] && rows[r].sig === sig) continue;
        let h = '';
        show.forEach((k, n) => {
          const sh = shares[n];
          const pct = sh.total ? `${Math.round(100 * sh.agree / sh.total)}%` : sh.wait ? '…' : '';
          const tip = sh.total ? `${sh.agree} of the ${sh.total} merged characters of this line read the same` +
                                 (sh.wait ? `; ${sh.wait} not reached yet` : '') : 'not reached this line yet';
          h += `<div class="rt-line rt-${k}"><b title="${esc(name(k))}">${LETTER[k]}</b><span class="rt-t">${lineHtml(b.cells, s, k, W)}</span>` +
               `<i title="${esc(name(k))}: ${tip}">${pct}</i></div>`;
        });
        h += `<div class="rt-line rt-m"><b title="the merge: what the decoders agree on, weighed by how sure each one was">${show.length ? 'Σ' : ''}</b>` +
             `<span class="rt-t">${mergedHtml(b.cells, s, W)}</span><i></i></div>`;
        let row = rows[r];
        if (!row) {
          row = { el: document.createElement('div') };
          rows[r] = row;
          body.appendChild(row.el);
        }
        row.sig = sig;
        row.el.className = `rt-block${b.rule ? ' rt-rule' : ''}`;
        row.el.innerHTML = h;
      }
      while (rows.length > blocks.length) rows.pop().el.remove();
      if (atEnd) el.scrollTop = el.scrollHeight;
    }

    function renderHead(act) {
      const st = merge.stats();
      const parts = act.length > 1 ? act.map((k) => {
        const x = st[k], pct = x.total ? `${Math.round(100 * x.agree / x.total)} %` : '–';
        return `<span class="rt-h rt-${k}" title="${esc(name(k))}: since tuning it read ${x.agree} of the ${x.total} merged characters the same; ${x.only} of them it alone had">` +
               `<b>${LETTER[k]}</b> ${esc(name(k).replace(/^[A-Z] · /, ''))} ${pct}<small>· ${x.only}</small></span>`;
      }) : [`<span class="rt-h">${esc(act.length ? name(act[0]) : '')}</span>`];
      const sig = parts.join('');
      if (sig !== headSig) { headSig = sig; head.innerHTML = sig; }
    }

    // CLEAN: the merged text alone, running; a call with a space either side
    function renderClean(s) {
      const atEnd = el.scrollHeight - el.scrollTop - el.clientHeight < 40;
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
        w.push({ ch: x.out, final: x.final });
      }
      flush();
      h = h.replace(/ {2,}/g, ' ');
      if (rows.length || body.dataset.clean !== '1') { body.textContent = ''; rows = []; width = 0; body.dataset.clean = '1'; }
      if (body.innerHTML !== h) body.innerHTML = h;
      if (atEnd) el.scrollTop = el.scrollHeight;
    }

    return {
      render,
      setClean(v) {
        clean = !!v;
        el.classList.toggle('rt-clean', clean);
        body.textContent = ''; rows = []; width = 0; delete body.dataset.clean;
      },
      setLines(v) { lines = !!v; body.textContent = ''; rows = []; width = 0; },
      clear() { body.textContent = ''; rows = []; width = 0; headSig = ''; },
    };
  }

  return { create, LETTER };
})();

if (typeof module !== 'undefined' && module.exports) module.exports = RttyTape;
