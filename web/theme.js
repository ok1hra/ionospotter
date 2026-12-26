// theme.js — the design tokens (tokens.css) for what is drawn, not styled: the
// canvases and the SVG charts. A colour or a font written in a script would be
// a second source; the script asks here by the token's name.
//   SkTheme.c('--ok')        the colour          SkTheme.a('--ok', .3)   the same, see-through
//   SkTheme.font(12, true)   a canvas font       SkTheme.icon('sound')   an icon of icons.svg (HTML)
//                                                   SkTheme.mark('sound')   the same in a table's every row
'use strict';
const SkTheme = (() => {
  const kept = new Map();
  let st = null;
  const c = (n) => {
    if (kept.has(n)) return kept.get(n);
    if (!st) st = getComputedStyle(document.documentElement);
    const v = st.getPropertyValue(n).trim();
    if (v) kept.set(n, v);                 // before the stylesheet is there: asked again
    return v;
  };
  const rgb = (n) => {
    const v = c(n), h = /^#([0-9a-f]{6})$/i.exec(v);
    if (h) return [0, 2, 4].map((i) => parseInt(h[1].slice(i, i + 2), 16));
    return (v.match(/[\d.]+/g) || [0, 0, 0]).slice(0, 3).map(Number);
  };
  const a = (n, alpha) => `rgba(${rgb(n).join(',')},${alpha})`;
  const font = (px, strong = false) => `${c(strong ? '--weight-strong' : '--weight-regular') || 400} ${px}px ${c('--font-sans') || 'sans-serif'}`;
  const icon = (name, cls = '') => `<svg class="ico${cls ? ` ${cls}` : ''}" aria-hidden="true"><use href="icons.svg#i-${name}"/></svg>`;
  // the same as a mask, for a symbol in every row of a long table: one element, not a tree (app.css .ico-m)
  const mark = (name) => `<i class="ico-m m-${name}" aria-hidden="true"></i>`;
  // a canvas does not wait for a font and is not drawn again when it comes: both weights asked for at once, and
  // `sk-fonts` says they are here (map.js, waterfall.js draw again)
  if (document.fonts && document.fonts.load) {
    Promise.all(['400', '600'].map((w) => document.fonts.load(`${w} 12px "IBM Plex Sans Condensed"`)))
      .then(() => window.dispatchEvent(new Event('sk-fonts')), () => {});
  }
  return { c, a, rgb, font, icon, mark };
})();
