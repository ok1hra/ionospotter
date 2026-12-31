// audit.js — runs INSIDE the page (check.mjs evaluates it): what a look at a
// picture misses, measured on the elements as laid out. Returns findings
// {rule, level: 'fail' | 'warn', el, what}. The rules are DESIGN.md's.
(({ touch, spacing, sizes }) => {
  const out = [];
  const name = (e) => {
    let s = e.tagName.toLowerCase();
    if (e.id) s += `#${e.id}`;
    else if (e.classList.length) s += `.${[...e.classList].slice(0, 3).join('.')}`;
    const p = e.parentElement;
    if (!e.id && p && p !== document.body) s = `${p.tagName.toLowerCase()}${p.id ? `#${p.id}` : p.classList.length ? `.${p.classList[0]}` : ''} > ${s}`;
    return s;
  };
  const add = (rule, level, e, what) => out.push({ rule, level, el: typeof e === 'string' ? e : name(e), what });
  const vis = (e) => {
    if (e.checkVisibility && !e.checkVisibility({ opacityProperty: true, visibilityProperty: true, contentVisibilityAuto: true })) return false;
    const r = e.getBoundingClientRect();
    return r.width > 0 && r.height > 0;
  };
  const W = document.documentElement.clientWidth, H = innerHeight;
  const all = [...document.body.querySelectorAll('*')].filter((e) => !e.closest('svg') || e.tagName.toLowerCase() === 'svg');
  const shown = all.filter(vis);
  const st = new Map(shown.map((e) => [e, getComputedStyle(e)]));
  const css = (e) => st.get(e) || getComputedStyle(e);

  // 1. the page is never wider than the window
  const sw = document.scrollingElement.scrollWidth;
  if (sw > W + 1) add('page-overflow', 'fail', 'html', `the page is ${sw} px wide in a ${W}-px window`);

  // 2. nothing sticks out of the window unless a box of its own scrolls or cuts it
  const boxed = (e) => { for (let p = e.parentElement; p && p !== document.body; p = p.parentElement) { if (css(p).overflowX !== 'visible') return p; } return null; };
  const sticks = [];
  for (const e of shown) {
    const r = e.getBoundingClientRect();
    if (r.right <= W + 1 && r.left >= -1) continue;
    if (boxed(e) || css(e).position === 'fixed' && r.left > W) continue;
    if (sticks.some((s) => s.contains(e))) continue;
    sticks.push(e);
    add('sticks-out', 'fail', e, `${Math.round(r.left)} … ${Math.round(r.right)} px of ${W}`);
  }

  // 2b. a page's button in the rail or the phone's bar holds its symbol and its words: a label of two lines pushed the
  // symbol out of the bar (2026-12-31, Time signals on a phone)
  for (const e of shown) {
    if (!e.matches('nav button, nav a')) continue;
    const r = e.getBoundingClientRect(), c = [...e.children].filter(vis).map((x) => x.getBoundingClientRect());
    if (!c.length) continue;
    const top = Math.min(...c.map((x) => x.top)), bottom = Math.max(...c.map((x) => x.bottom)), pad = Math.min(top - r.top, r.bottom - bottom);
    if (pad < 1) add('sticks-out', 'fail', e, `${Math.round(bottom - top)} px of symbol and words in ${Math.round(r.height)}: "${e.textContent.trim().slice(0, 40)}"`);
  }

  // 3. text cut with no sign of it: hidden overflow without an ellipsis (a name for screen readers alone is a 1-px box)
  for (const e of shown) {
    const s = css(e);
    if (e.clientWidth <= 1 && e.clientHeight <= 1) continue;
    if (!e.childNodes.length || ![...e.childNodes].some((n) => n.nodeType === 3 && n.data.trim())) continue;
    if (/hidden|clip/.test(s.overflowX) && e.scrollWidth > e.clientWidth + 1 && s.textOverflow !== 'ellipsis' && e.clientWidth > 0) {
      add('text-cut', 'fail', e, `${e.scrollWidth} px of text in ${e.clientWidth}: "${e.textContent.trim().slice(0, 40)}"`);
    }
    if (/hidden|clip/.test(s.overflowY) && e.scrollHeight > e.clientHeight + 3 && s.webkitLineClamp === 'none' && !/auto|scroll/.test(s.overflowY)) {
      add('text-cut', 'warn', e, `${e.scrollHeight} px tall text in ${e.clientHeight}: "${e.textContent.trim().slice(0, 40)}"`);
    }
  }

  // 3b. a box squeezed to nothing: what is in it holds its height and cannot be seen
  for (const e of all) {
    if (e.checkVisibility() && /auto|scroll|hidden/.test(css(e).overflowX) && e.clientWidth < 32 && e.clientHeight > 40 && e.scrollWidth > 4 * Math.max(e.clientWidth, 8) && e.textContent.trim()) {
      add('squeezed', 'fail', e, `${e.clientWidth} px wide with ${e.scrollWidth} px of content`);
    }
  }

  // 4. controls that cover each other
  const ctl = shown.filter((e) => e.matches('button, a[href], input:not([type=hidden]), select, textarea, summary') && !e.disabled);
  const rects = ctl.map((e) => ({ e, r: e.getBoundingClientRect() })).filter(({ r }) => r.bottom > 0 && r.top < H && r.right > 0 && r.left < W);
  const layer = (e) => { for (let p = e; p && p !== document.body; p = p.parentElement) { const q = css(p); if (q.position === 'fixed' || (q.position === 'absolute' && q.zIndex !== 'auto') || p.tagName === 'DIALOG' || q.position === 'sticky') return p; } return null; };
  for (let i = 0; i < rects.length; i++) {
    for (let j = i + 1; j < rects.length; j++) {
      const a = rects[i], b = rects[j];
      if (a.e.contains(b.e) || b.e.contains(a.e) || layer(a.e) !== layer(b.e)) continue;
      // a link in a text is as many boxes as it has lines: those are compared, not the box around them all
      let w = 0, h = 0;
      if (Math.min(a.r.right, b.r.right) - Math.max(a.r.left, b.r.left) > 2 && Math.min(a.r.bottom, b.r.bottom) - Math.max(a.r.top, b.r.top) > 2) {
        // what is scrolled away inside a box of its own is not on the screen: each only as far as its box shows it
        const part = (e) => {
          const box = boxed(e), c = box && box.getBoundingClientRect(), l = [...e.getClientRects()];
          return !c ? l : l.map((r) => ({ left: Math.max(r.left, c.left), right: Math.min(r.right, c.right), top: Math.max(r.top, c.top), bottom: Math.min(r.bottom, c.bottom) }));
        };
        for (const p of part(a.e)) for (const q of part(b.e)) {
          const x = Math.min(p.right, q.right) - Math.max(p.left, q.left), y = Math.min(p.bottom, q.bottom) - Math.max(p.top, q.top);
          if (x > 2 && y > 2 && x * y > w * h) { w = x; h = y; }
        }
      }
      if (w > 2 && h > 2) add('overlap', 'fail', a.e, `covers ${name(b.e)} by ${Math.round(w)}×${Math.round(h)} px`);
    }
  }

  // 5. a control big enough to hit: 24 px with a mouse (WCAG 2.5.8), 40 under a finger — an inline link is text
  const min = touch ? 40 : 24, seenT = new Map();
  for (const e of ctl) {
    if (e.tagName === 'A' && css(e).display === 'inline') continue;
    if (e.matches('input[type=checkbox], input[type=radio]') && e.closest('label')) continue;
    if (e.closest('[data-dense]')) continue;
    const r = e.getBoundingClientRect(), a = getComputedStyle(e, '::after');
    // a target may be larger than its picture: a ::before/::after spread over it (.hit)
    const grow = a.content !== 'none' && a.position === 'absolute' && a.inset && a.inset.includes('-') ? 2 * Math.abs(parseFloat(a.top)) : 0;
    const w = r.width + grow, h = r.height + grow;
    if (h + 0.5 < min || w + 0.5 < Math.min(min, 24)) {
      const k = `${e.tagName}.${[...e.classList].join('.')}|${e.parentElement.className}`;
      seenT.set(k, { e, w, h, n: ((seenT.get(k) || {}).n || 0) + 1 });
    }
  }
  for (const { e, w, h, n } of seenT.values()) add('target', h + 0.5 < 24 || w + 0.5 < 24 ? 'fail' : 'warn', e, `${Math.round(w)}×${Math.round(h)} px${n > 1 ? `, ${n} like it` : ''}`);

  // 5b. a button nobody styled: the browser's own grey one
  const bare = document.createElement('button');
  bare.style.all = 'revert';
  document.body.append(bare);
  const plain = getComputedStyle(bare).backgroundColor, corner = getComputedStyle(bare).borderTopLeftRadius;
  for (const e of shown) {
    if (e.tagName === 'BUTTON' && css(e).backgroundColor === plain && css(e).borderTopLeftRadius === corner) add('unstyled', 'fail', e, `the browser's own button: "${e.textContent.trim().slice(0, 30)}"`);
  }
  bare.remove();

  // 5c. a table's head stands as its column: words left over words, numbers right over numbers
  const side = (e) => ({ start: 'left', end: 'right', '-webkit-center': 'center', '-webkit-left': 'left', '-webkit-right': 'right' }[css(e).textAlign] || css(e).textAlign);
  for (const t of document.querySelectorAll('table')) {
    if (!t.checkVisibility() || t.closest('[data-free-head]')) continue;
    const plainRow = (r) => [...r.cells].every((c) => c.colSpan === 1);
    const rows = [...t.rows], head = rows.filter((r) => r.cells.length > 1 && [...r.cells].every((c) => c.tagName === 'TH') && plainRow(r)).pop();
    const body = head && rows.find((r) => r.rowIndex > head.rowIndex && r.cells.length === head.cells.length && plainRow(r) && r.querySelector('td'));
    if (!body || !head.checkVisibility()) continue;                      // no head on show (a phone's cards): nothing to stand over
    const off = [...head.cells].map((h, i) => [h, body.cells[i]]).filter(([h, c]) => h.textContent.trim() && (c.textContent.trim() || c.querySelector('input, select, svg, button')) && side(h) !== side(c));
    if (off.length) add('head-column', 'fail', t, off.map(([h, c]) => `"${h.textContent.trim().slice(0, 16)}" ${side(h)} over ${side(c)}`).join(', '));
  }

  // 6. text one can read: 4.5 : 1, large text 3 : 1 — over a picture or a canvas it cannot be computed
  const rgb = (c) => { const m = /rgba?\(([^)]+)\)/.exec(c); if (m) { const v = m[1].split(/[ ,/]+/).filter(Boolean).map(Number); return [v[0], v[1], v[2], v[3] === undefined ? 1 : v[3]]; }
    const s = /color\(srgb ([^)]+)\)/.exec(c); if (s) { const v = s[1].split(/[ /]+/).filter(Boolean).map(Number); return [v[0] * 255, v[1] * 255, v[2] * 255, v[3] === undefined ? 1 : v[3]]; } return null; };
  const over = (f, b) => [0, 1, 2].map((i) => f[i] * f[3] + b[i] * (1 - f[3])).concat(1);
  const lum = (c) => { const [r, g, b] = c.map((v) => { const x = v / 255; return x <= 0.03928 ? x / 12.92 : ((x + 0.055) / 1.055) ** 2.4; }); return 0.2126 * r + 0.7152 * g + 0.0722 * b; };
  const ratio = (a, b) => { const x = lum(a), y = lum(b); return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05); };
  const ground = (e) => {
    const stack = [];
    for (let p = e; p; p = p.parentElement) {
      const s = css(p);
      if (s.backgroundImage !== 'none' && !/^linear-gradient\(rgb/.test(s.backgroundImage)) return null;
      const c = rgb(s.backgroundColor);
      if (c && c[3] > 0) { stack.push(c); if (c[3] === 1) break; }
      if (s.position === 'absolute' && p.parentElement && p.parentElement.querySelector(':scope > canvas')) return null;
    }
    let g = [0, 0, 0, 1];
    for (const c of stack.reverse()) g = over(c, g);
    return g;
  };
  const bad = new Map();
  for (const e of shown) {
    if (![...e.childNodes].some((n) => n.nodeType === 3 && n.data.trim())) continue;
    if (e.disabled || e.closest('[disabled], [aria-disabled=true], .tile-off, tr.off, tr.old, tr.off-map, tr.paused')) continue;
    const s = css(e), g = ground(e);
    let f = rgb(s.color);
    if (!g || !f) continue;
    let op = 1;
    for (let p = e; p; p = p.parentElement) op *= Number(css(p).opacity);
    if (op < 0.3) continue;
    f = over([f[0], f[1], f[2], f[3] * op], g);
    const px = parseFloat(s.fontSize), big = px >= 24 || (px >= 18.66 && Number(s.fontWeight) >= 600), need = big ? 3 : 4.5, r = ratio(f, g);
    if (r + 0.05 < need) {
      const k = `${s.color}|${g.map(Math.round)}|${e.tagName}.${[...e.classList].join('.')}`;
      if (!bad.has(k)) bad.set(k, { e, r, need, t: e.textContent.trim().slice(0, 30), n: 0 });
      bad.get(k).n++;
    }
  }
  for (const { e, r, need, t, n } of bad.values()) add('contrast', 'fail', e, `${r.toFixed(2)} : 1, needs ${need} — "${t}"${n > 1 ? ` (${n}×)` : ''}`);

  // 7. the type scale and the spacing scale: what the page really uses, not what the stylesheet says
  const fs = new Map(), sp = new Map();
  for (const e of shown) {
    const s = css(e);
    if ([...e.childNodes].some((n) => n.nodeType === 3 && n.data.trim())) {
      const px = Math.round(parseFloat(s.fontSize) * 10) / 10;
      if (!sizes.includes(px)) { if (!fs.has(px)) fs.set(px, { e, n: 0 }); fs.get(px).n++; }
    }
    for (const k of ['marginTop', 'marginBottom', 'paddingTop', 'paddingRight', 'paddingBottom', 'paddingLeft', 'columnGap', 'rowGap']) {
      const v = parseFloat(s[k]);
      if (!v || Number.isNaN(v)) continue;
      const a = Math.round(Math.abs(v) * 10) / 10;
      if (a > 64 || spacing.includes(a)) continue;
      const key = `${k} ${a}`;
      if (!sp.has(key)) sp.set(key, { e, n: 0 });
      sp.get(key).n++;
    }
  }
  for (const [px, { e, n }] of fs) add('type-scale', px < 11 ? 'fail' : 'warn', e, `${px} px is not in the type scale (${n}×)`);
  for (const [k, { e, n }] of sp) add('spacing-scale', 'warn', e, `${k} px is not a spacing token (${n}×)`);

  // 8. one h1, and an accessible name on every control
  for (const e of ctl) {
    const t = (e.getAttribute('aria-label') || e.title || e.textContent || e.placeholder || '').trim() ||
      (e.labels && [...e.labels].map((l) => l.textContent).join('').trim()) || (e.getAttribute('aria-labelledby') ? 'x' : '');
    if (!t && !e.closest('[aria-hidden=true]')) add('no-name', 'warn', e, 'a control with no accessible name');
  }
  return out;
})
