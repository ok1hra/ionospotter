// time-dial.js — the three pictures at the top of the page Time signals
// (docs/TIMESIGNALS.md "The page"; timesig.js gives them what to draw):
//   dial    a studio clock: the time in lamps, a lamp a second round it
//   tape    the minute as each station's code is read, a bar a second
//   spread  where each station puts the beginning of the second against the
//           averaged clock, and how surely that is known
// The tape and the spread stand over each other: one gutter for the names, one
// right edge. Colours and fonts from theme.js, nothing is asked for here.
'use strict';

const TimeDial = (() => {
  const calm = matchMedia('(prefers-reduced-motion: reduce)');
  const esc = (s) => String(s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const NARROW = 500, EDGE = 12;
  const gutter = (w) => (w < NARROW ? 64 : 88);
  // a canvas as large as its place, h px high, cleared; null while it has no place
  function canvas(cv, h) {
    const w = cv.clientWidth, k = Math.min(3, devicePixelRatio || 1);
    if (!w || !h) return null;
    if (cv.width !== Math.round(w * k) || cv.height !== Math.round(h * k)) { cv.width = Math.round(w * k); cv.height = Math.round(h * k); }
    const g = cv.getContext('2d');
    g.setTransform(k, 0, 0, k, 0, 0);
    g.clearRect(0, 0, w, h);
    return [g, w];
  }

  // ---- the studio clock -------------------------------------------------------------
  // a digit: seven rows of five lamps, a bit a lamp
  const GLYPH = { 0: [14, 17, 17, 17, 17, 17, 14], 1: [4, 12, 4, 4, 4, 4, 14], 2: [14, 17, 1, 2, 4, 8, 31], 3: [31, 2, 4, 2, 1, 17, 14], 4: [2, 6, 10, 18, 31, 2, 2],
    5: [31, 16, 30, 1, 1, 17, 14], 6: [6, 8, 16, 30, 17, 17, 14], 7: [31, 1, 2, 4, 8, 8, 8], 8: [14, 17, 17, 14, 17, 17, 14], 9: [14, 17, 17, 15, 1, 2, 12], '-': [0, 0, 0, 14, 0, 0, 0] };
  // o: t 'HH:MM:SS' ('--:--:--' = no time), ms within the second, tone a token
  function dial(cv, o) {
    const colon = calm.matches || o.ms < 500, sig = [o.t, colon, o.tone, cv.clientWidth, devicePixelRatio].join();
    if (cv.dataset.sig === sig) return;
    const f = canvas(cv, cv.clientWidth);
    if (!f) return;
    cv.dataset.sig = sig;
    const [g, w] = f, c = w / 2, none = o.t[0] === '-', sec = none ? -1 : Number(o.t.slice(6));
    const lit = SkTheme.c(o.tone), halo = SkTheme.a(o.tone, 0.16), off = SkTheme.a(o.tone, 0.11);
    const disc = (x, y, r, fill) => { g.fillStyle = fill; g.beginPath(); g.arc(x, y, r, 0, 2 * Math.PI); g.fill(); };
    const lamp = (x, y, r, on) => { if (on) disc(x, y, 1.75 * r, halo); disc(x, y, r, on ? lit : off); };
    for (let s = 0; s < 60; s++) {
      const a = (s - 15) * Math.PI / 30, at = (r) => [c + Math.cos(a) * w * r, c + Math.sin(a) * w * r];
      lamp(...at(0.405), w * 0.0105, s <= sec);
      if (s % 5 === 0) lamp(...at(0.455), w * 0.0105, !none);
    }
    const put = (text, top, p) => {
      const cols = [...text].reduce((n, ch) => n + (ch === ':' ? 2 : 6), -1);
      let x = c - (cols - 1) * p / 2;
      for (const ch of text) {
        if (ch === ':') {
          for (const y of [2, 4]) lamp(x, top + y * p, 0.4 * p, !none && colon);
          x += 2 * p;
          continue;
        }
        GLYPH[ch].forEach((row, y) => { for (let b = 0; b < 5; b++) lamp(x + b * p, top + y * p, 0.4 * p, !!((row >> (4 - b)) & 1)); });
        x += 6 * p;
      }
    };
    const p = 0.0245 * w;
    put(o.t.slice(0, 5), c - 5.6 * p, p);
    put(o.t.slice(6), c + 3.4 * p, 0.78 * p);
    g.fillStyle = SkTheme.c('--text-3'); g.font = SkTheme.font(Math.max(12, Math.round(0.036 * w)), true);
    g.textAlign = 'center'; g.textBaseline = 'middle';
    g.fillText('UTC', c, c - 8.3 * p);
  }

  // ---- the minute's tape ------------------------------------------------------------
  const TOP = 24, ROW = 24, FOOT = 22;
  const WIDE = { 0: 0.2, 1: 0.62, 2: 0.8, 3: 0.8, M: 1 };   // how much of its second a symbol's bar takes; '-', the missing mark: nothing
  const SHORT = { wday: 3, mon: 3 }, SMALL = { min: 'min', mon: 'mon' };   // letters of a value, a name where there is little room
  // o: rows [{ name, on, step, now, was }] — a character a step of so many seconds, now = this minute's so far;
  //    parts [{ from, to, grp, name, says }] of `who`'s code (TimePal.parts), sec 0…59
  function tape(box, o) {
    const cv = box.querySelector('canvas'), h = TOP + ROW * o.rows.length + FOOT;
    cv.style.height = `${h}px`;
    const f = canvas(cv, h);
    if (!f) return;
    const [g, w] = f, small = w < NARROW, x0 = gutter(w), cw = (w - x0 - EDGE) / 60, X = (s) => x0 + s * cw;
    const text = (s, x, y, ink, al = 'left', strong = false) => { g.font = SkTheme.font(12, strong); g.textAlign = al; g.textBaseline = 'middle'; g.fillStyle = SkTheme.c(ink); g.fillText(s, x, y); };
    // what the first row's code says where, each part once it is read whole
    if (o.parts.length && !small) text(`${o.who} says`, 0, 8, '--text-3');
    for (const p of o.parts) {
      const a = X(p.from), b = X(p.to + 1), says = SHORT[p.grp] ? p.says.slice(0, SHORT[p.grp]) : p.says, bare = SHORT[p.grp] || p.grp === 'year';
      const long = says && !bare ? `${p.name} ${says}` : says || p.name;
      g.font = SkTheme.font(12, !!says);
      const fits = (s) => g.measureText(s).width <= b - a - 2;
      const t = [long, says ? (p.grp === 'year' ? says.slice(2) : says) : SMALL[p.grp]].find((s) => s && fits(s));
      g.strokeStyle = SkTheme.c(says ? '--text-3' : '--line-2'); g.lineWidth = 1;
      g.beginPath(); g.moveTo(a + 0.5, 21); g.lineTo(a + 0.5, 17.5); g.lineTo(b - 1.5, 17.5); g.lineTo(b - 1.5, 21); g.stroke();
      if (t) text(t, (a + b) / 2, 8, says ? '--text' : '--text-3', 'center', !!says);
    }
    o.rows.forEach((r, i) => {
      const y = TOP + i * ROW;
      text(r.name, 0, y + ROW / 2, r.on ? '--text' : '--text-3', 'left', r.on);
      g.fillStyle = SkTheme.c('--bg'); g.fillRect(x0, y + 1, 60 * cw, ROW - 3);
      const full = cw * r.step - (small ? 1 : 2), got = r.now.trimEnd().length;
      for (let q = 0; q < 60 / r.step; q++) {
        const read = q < got && r.now[q] !== ' ', c = read ? r.now[q] : r.was[q];
        // a frame of three seconds: its time read from it, or nothing
        const k = r.step > 1 ? (c === '1' ? 1 : c === '0' ? 0.07 : 0) : WIDE[c] || 0;
        if (!k) continue;
        g.fillStyle = !read ? SkTheme.a('--line-strong', 0.3) : q === got - 1 && r.step === 1 ? SkTheme.c('--text') : c === '0' ? SkTheme.a('--time', 0.62) : SkTheme.c('--time');
        g.fillRect(X(q * r.step) + 1, y + 1, Math.max(1, full * k), ROW - 3);
      }
    });
    const yb = TOP + ROW * o.rows.length;
    for (let s = 0; s <= 60; s += small ? 15 : 10) if (Math.abs(s - o.sec - 0.5) * cw > 22 + cw) text(String(s), X(s), yb + 12, '--text-3', s ? 'center' : 'left');
    hand(box.querySelector('.ts-hand'), o.sec, X, yb);
  }
  // the second going on along the tape: each second it sets off for the next one's place, and is there when that begins
  function hand(el, sec, X, h) {
    el.style.top = `${TOP - 2}px`;
    el.style.height = `${h - TOP + 2}px`;
    el.firstElementChild.textContent = String(sec).padStart(2, '0');
    const key = `${sec}|${Math.round(X(60))}`;
    if (el.dataset.at === key) return;
    const on = el.dataset.at === `${sec - 1}|${Math.round(X(60))}`;
    el.dataset.at = key;
    if (!on || calm.matches) {                         // the minute's beginning, a first look, another width: there at once
      el.classList.remove('glide');
      el.style.transform = `translateX(${X(sec)}px)`;
      if (calm.matches) return;
      void el.offsetWidth;
    }
    el.classList.add('glide');
    el.style.transform = `translateX(${X(sec + 1)}px)`;
  }

  // ---- where each station puts the second ----------------------------------------------
  const SROW = 22, STEPS = [1000, 2000, 5000, 1e4, 2e4, 5e4, 1e5, 2e5, 5e5];
  // the scale, µs to each side: ±1 ms, more when the clock's own σ or a station that counts would not fit
  const scale = (o) => { const need = Math.max(o.sigma, ...o.rows.filter((r) => r.in).map((r) => Math.abs(r.off) + r.sd)); return STEPS.find((s) => s >= need) || need; };
  const ms = (us) => String(+(us / 1000).toFixed(us < 1e4 ? 2 : 0));
  // o: rows [{ name, on, off, sd, in, tip }] (off null = says nothing now), sigma, tone ok | warn, pc how much later
  //    this computer's second begins, pcTip, label
  function spread(box, o) {
    const W = box.clientWidth;
    if (!W) return;
    const R = scale(o), small = W < NARROW, x0 = gutter(W), x1 = W - EDGE, mid = (x0 + x1) / 2, half = (x1 - x0) / 2, X = (us) => mid + half * us / R;
    const H = SROW * (o.rows.length + 1) + 8, n = (v) => v.toFixed(1);
    const line = (c, xa, ya, xb, yb) => `<line class="${c}" x1="${n(xa)}" y1="${n(ya)}" x2="${n(xb)}" y2="${n(yb)}"/>`;
    // … past the scale's end: an arrow there, and how far it is
    const gone = (us, y, c) => { const s = Math.sign(us), e = s > 0 ? x1 - 3 : x0 + 3; return `<path class="${c}" d="M${n(e)} ${n(y)}l${-9 * s} -5v10z"/><text class="far" x="${n(e - 14 * s)}" y="${n(y)}" text-anchor="${s > 0 ? 'end' : 'start'}">${ms(Math.abs(us))} ms ${s > 0 ? 'late' : 'early'}</text>`; };
    const row = (i, name, on, tip, marks) => { const y = 4 + SROW * i; return `<g${on ? '' : ' class="off"'}><title>${esc(tip)}</title><rect class="hit" x="0" y="${y}" width="${n(x1)}" height="${SROW}"/><text class="nm" x="0" y="${y + SROW / 2}">${esc(name)}</text>${marks(y + SROW / 2)}</g>`; };
    const svg = `<svg width="${W}" height="${H + 20}" viewBox="0 0 ${W} ${H + 20}" role="img" aria-label="${esc(o.label)}"><rect class="bg" x="${x0}" y="0" width="${n(x1 - x0)}" height="${H}"/>` +
      `<rect class="band" x="${n(Math.max(x0, X(-o.sigma)))}" y="0" width="${n(Math.min(x1, X(o.sigma)) - Math.max(x0, X(-o.sigma)))}" height="${H}"/>` +
      [-3, -2, -1, 1, 2, 3].map((k) => line('gl', X(k * R / 4), 0, X(k * R / 4), H)).join('') + line('mid', mid, 0, mid, H) +
      o.rows.map((r, i) => row(i, r.name, r.on, r.tip, (y) => {
        if (r.off === null) return '';
        if (Math.abs(r.off) > R) return gone(r.off, y, r.in ? 'pt' : 'pt out');
        const a = Math.max(x0, X(r.off - r.sd)), b = Math.min(x1, X(r.off + r.sd));
        return line('bar', a, y, b, y) + (r.off - r.sd >= -R ? line('bar', a, y - 4, a, y + 4) : '') + (r.off + r.sd <= R ? line('bar', b, y - 4, b, y + 4) : '') +
          `<circle class="pt${r.in ? '' : ' out'}" cx="${n(X(r.off))}" cy="${n(y)}" r="5"/>`;
      })).join('') +
      row(o.rows.length, 'computer', false, o.pcTip, (y) => (Math.abs(o.pc) > R ? gone(o.pc, y, 'pc') : `<rect class="pc" x="${n(X(o.pc) - 5)}" y="${n(y - 5)}" width="10" height="10"/>`)) +
      (small ? [-2, 0, 2] : [-2, -1, 0, 1, 2]).map((k) => `<text class="ax" x="${n(X(k * R / 2))}" y="${H + 12}" text-anchor="${k === -2 ? 'start' : k === 2 ? 'end' : 'middle'}">${k ? ms(Math.abs(k) * R / 2) : '0'}${k === -2 ? ' ms early' : k === 2 ? ' ms late' : ''}</text>`).join('') + '</svg>';
    if (box.dataset.sig === svg) return;
    box.dataset.sig = svg;
    box.innerHTML = svg;
    box.classList.toggle('warn', o.tone === 'warn');
  }
  // the second begins: the averaged clock's own band lights up for it
  function beat(box) {
    const b = box.querySelector('.band');
    if (b && !calm.matches && b.animate) b.animate([{ fillOpacity: 0.46 }, { fillOpacity: 0.16 }], { duration: 400, easing: 'ease-out' });
  }

  return { dial, tape, spread, beat };
})();
