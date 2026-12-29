#!/usr/bin/env node
// lint.mjs — the design's rules in the source: a value that belongs into
// web/tokens.css written somewhere else, a token that does not exist, a
// character the built-in fonts do not have, a part of the page under its
// scripts (docs/DESIGN.md).
//
//   node tools/design/lint.mjs [--list-unused]
//
// Needs node alone (no browser, no network). Exit 1 on any finding. A line
// that must differ says so itself: a comment with "design-ok: why" on it.
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
import { readFileSync, readdirSync } from 'node:fs';
import { brotliDecompressSync } from 'node:zlib';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '../..');
const read = (f) => readFileSync(join(ROOT, f), 'utf8');
const TOKENS = 'web/tokens.css';
// not the page's look: the link's own frame page (another application's window, no stylesheet)
const SKIP = new Set(['web/link.html', TOKENS]);
const files = ['web', 'web-server'].flatMap((d) => readdirSync(join(ROOT, d)).filter((f) => /\.(css|js|html)$/.test(f)).map((f) => `${d}/${f}`)).filter((f) => !SKIP.has(f));
const found = [];
const add = (file, line, rule, what) => found.push({ file, line, rule, what });

// comments blanked, the lines kept: a rule never reads a comment
const blank = (s) => s.replace(/[^\n]/g, ' ');
const noComments = (f, s) => {
  let t = s.replace(/\/\*[\s\S]*?\*\//g, blank);
  if (f.endsWith('.html')) t = t.replace(/<!--[\s\S]*?-->/g, blank);
  if (!f.endsWith('.css')) t = t.replace(/(^|[\s;{})])\/\/[^\n]*/g, (m, a) => a + blank(m.slice(a.length)));
  return t;
};

// ---- the tokens ----
const tokens = new Map();
for (const m of noComments(TOKENS, read(TOKENS)).matchAll(/(--[a-z0-9-]+)\s*:\s*([^;]+);/g)) if (!tokens.has(m[1])) tokens.set(m[1], m[2].trim());
const bp = [...tokens].filter(([k]) => k.startsWith('--bp-')).map(([, v]) => parseInt(v, 10));
const widths = new Set(bp.flatMap((v) => [v, v - 1]));
const used = new Set();
for (const m of read(TOKENS).matchAll(/var\((--[a-z0-9-]+)/g)) used.add(m[1]);

// ---- the characters of the built-in fonts: the cmap of a WOFF2 ----
function chars(file) {
  const b = readFileSync(join(ROOT, file));
  if (b.toString('latin1', 0, 4) !== 'wOF2') throw new Error(`${file}: not a WOFF2`);
  const n = b.readUInt16BE(12), size = b.readUInt32BE(20), tab = [];
  let p = 48;
  const num = () => { let v = 0; for (;;) { const x = b[p++]; v = v * 128 + (x & 127); if (!(x & 128)) return v; } };
  for (let i = 0; i < n; i++) {
    const fl = b[p++], id = fl & 63, ver = fl >> 6;
    let tag = String(id);                                  // 0 = cmap, 10 = glyf, 11 = loca (the format's list)
    if (id === 63) { tag = b.toString('latin1', p, p + 4); p += 4; }
    const len = num(), glyf = id === 10 || id === 11;
    tab.push({ tag, len: (glyf ? ver !== 3 : ver !== 0) ? num() : len });
  }
  const d = brotliDecompressSync(b.subarray(p, p + size)), set = new Set();
  let o = 0;
  for (const t of tab) { if (t.tag === '0' || t.tag === 'cmap') break; o += t.len; }
  for (let i = 0; i < d.readUInt16BE(o + 2); i++) {
    const s = o + d.readUInt32BE(o + 4 + 8 * i + 4), fmt = d.readUInt16BE(s);
    if (fmt === 12) {
      for (let g = 0; g < d.readUInt32BE(s + 12); g++) for (let c = d.readUInt32BE(s + 16 + 12 * g); c <= d.readUInt32BE(s + 20 + 12 * g); c++) set.add(c);
    } else if (fmt === 4) {
      const seg = d.readUInt16BE(s + 6) / 2;
      for (let g = 0; g < seg; g++) {
        const end = d.readUInt16BE(s + 14 + 2 * g), beg = d.readUInt16BE(s + 16 + 2 * (seg + g));
        for (let c = beg; c <= end && c < 0xffff; c++) set.add(c);
      }
    }
  }
  return set;
}
const have = chars('web/fonts/IBMPlexSansCondensed-Regular.woff2');
if (have.size < 200 || !have.has(0x41)) throw new Error('the font\'s characters could not be read');

// ---- the files ----
const local = new Set();                                    // a component's own variable, set where it is used
const texts = new Map(files.map((f) => [f, noComments(f, read(f))]));
for (const t of [...texts.values()]) {
  for (const m of t.matchAll(/(--[a-z0-9-]+)\s*:/g)) local.add(m[1]);
  for (const m of t.matchAll(/setProperty\(\s*['"`](--[a-z0-9-]+)/g)) local.add(m[1]);
}
const COLOUR = /(?<![\w&/#-])#(?:[0-9a-f]{8}|[0-9a-f]{6}|[0-9a-f]{3,4})(?![\w-])|\b(?:rgba?|hsla?|oklch|oklab)\(\s*[\d.]/i;
for (const f of files) {
  const raw = read(f).split('\n'), lines = texts.get(f).split('\n'), js = f.endsWith('.js');
  lines.forEach((l, i) => {
    const at = (rule, what) => { if (!/design-ok:/.test(raw[i])) add(f, i + 1, rule, what); };
    for (const m of l.matchAll(/(?:var\(\s*|(?:SkTheme|T)\.(?:c|a|rgb)\(\s*['"`])(--[a-z0-9-]+)(?![a-z0-9$-])/g)) {
      used.add(m[1]);
      if (!tokens.has(m[1]) && !local.has(m[1]) && !/\$\{/.test(l.slice(m.index, m.index + m[0].length + 2))) at('no-such-token', m[1]);
    }
    for (const m of l.matchAll(/['"`](--[a-z0-9-]+)['"`]/g)) used.add(m[1]);
    for (const m of l.matchAll(/(--[a-z0-9-]+-)\$\{/g)) for (const k of tokens.keys()) if (k.startsWith(m[1])) used.add(k);
    for (const m of l.matchAll(/--s\$\{/g)) for (const k of tokens.keys()) if (/^--s\d$/.test(k)) used.add(k);
    // a colour: only as a token
    const plain = l.replace(/url\([^)]*\)/g, '').replace(/(?:href|src)=(["'])#?[^"']*\1/g, '');
    const c = COLOUR.exec(plain);
    if (c && !(js && /icons\.svg|location\.hash|\$\(|querySelector|startsWith\(/.test(l))) at('colour', c[0]);
    // the scales, in the stylesheets and the style attributes
    const decls = js || f.endsWith('.html') && !/^\s*[.#@a-z*:[]/.test(l) ? [...l.matchAll(/style="([^"]*)"/g)].map((m) => m[1]).join(';') : l;
    for (const m of decls.matchAll(/(?<![\w-])(font-size|font|margin(?:-[a-z]+)?|padding(?:-[a-z]+)?|gap|row-gap|column-gap|border-radius|box-shadow|z-index|font-family)\s*:\s*([^;{}]+)/g)) {
      const [, prop, val] = m, px = [...val.replace(/var\([^()]*(?:\([^()]*\))?[^()]*\)|\$\{[^}]*\}/g, '').matchAll(/(-?[\d.]+)(px|em|rem)\b/g)].map((x) => ({ n: Math.abs(Number(x[1])), u: x[2], s: x[0] }));
      if (/^font(-size)?$/.test(prop) && px.length) at('type', `${prop}: ${val.trim()}`);
      if (/^(margin|padding|gap|row-gap|column-gap)/.test(prop) && px.some((x) => x.u === 'px' && x.n > 1)) at('space', `${prop}: ${val.trim()}`);
      if (prop === 'border-radius' && px.some((x) => x.n > 0)) at('radius', `${prop}: ${val.trim()}`);
      if (prop === 'box-shadow' && !/inset|var\(--shadow/.test(val) && px.length > 2 && px[2].n > 0) at('shadow', `${prop}: ${val.trim()}`);
      if (prop === 'z-index' && Number(val) > 9) at('z-index', `${prop}: ${val.trim()}`);
      if (prop === 'font-family' && !/var\(|inherit/.test(val)) at('type', `${prop}: ${val.trim()}`);
    }
    // `x ~ *` looks back over all the siblings of every element there is: 23,000 cells of a chart took 2.5 s (2026-12-29)
    if (f.endsWith('.css') && /~\s*\*/.test(l)) at('slow-selector', `${l.trim().slice(0, 60)} — name the element after the ~, or ask its parent`);
    if (/@media|matchMedia\(/.test(l)) {
      for (const m of l.matchAll(/(?:min|max)-(?:width|height):\s*(\d+)px/g)) if (!widths.has(Number(m[1]))) at('breakpoint', `${m[0]} — there are ${bp.join(', ')}`);
    }
    // a character the built-in font does not have comes from who knows where, or as a box
    for (const ch of l) {
      const cp = ch.codePointAt(0);
      if (cp > 126 && !have.has(cp) && cp !== 0xa0 && cp !== 0x202f && cp !== 0x200b && cp !== 0xfeff) at('character', `${ch} (U+${cp.toString(16).toUpperCase().padStart(4, '0')}): the built-in font has none — an icon of icons.svg, or words`);
    }
  });
}

// ---- the page's parts stand over its scripts: one without defer runs where it stands, and looks for them once ----
for (const f of files.filter((x) => x.endsWith('.html'))) {
  const t = texts.get(f), body = Math.max(t.indexOf('<body'), 0);
  const last = [...t.slice(body).matchAll(/<script\b(?![^>]*\b(?:defer|async|module)\b)[^>]*\bsrc=[^>]*>/g)].pop();
  if (!last) continue;
  const end = body + last.index;
  for (const m of t.slice(end).matchAll(/<[a-z][^>]*\sid="([^"]+)"/g)) {
    add(f, t.slice(0, end + m.index).split('\n').length, 'under-the-scripts', `#${m[1]}: not there yet when the script over it runs — its buttons do nothing`);
  }
}

// ---- the icons: each one asked for is there, each one there is asked for ----
const have_i = new Set([...read('web/icons.svg').matchAll(/<symbol id="i-([a-z0-9-]+)"/g)].map((m) => m[1]));
const have_m = new Set([...read('web/icons.svg').matchAll(/<svg id="m-([a-z0-9-]+)"[^>]*><use href="#i-\1"/g)].map((m) => m[1]));     // the same as masks
const all = [...texts.values()].join('\n');
for (const f of files) {
  texts.get(f).split('\n').forEach((l, i) => {
    for (const m of l.matchAll(/icons\.svg#i-([a-z0-9-]+)(?!\$)|SkTheme\.icon\('([a-z0-9-]+)'/g)) if (!have_i.has(m[1] || m[2])) add(f, i + 1, 'no-such-icon', m[1] || m[2]);
    for (const m of l.matchAll(/icons\.svg#m-([a-z0-9-]+)|SkTheme\.mark\('([a-z0-9-]+)'/g)) if (!have_m.has(m[1] || m[2])) add(f, i + 1, 'no-such-mask', m[1] || m[2]);
  });
}
for (const n of have_i) if (!new RegExp(`['"\`#]${n.includes('-') ? n : `(?:i-)?${n}`}['"\`]`).test(all)) add('web/icons.svg', 0, 'unused-icon', n);

if (process.argv.includes('--list-unused')) for (const k of tokens.keys()) if (!used.has(k) && !k.startsWith('--bp-')) console.log(`unused token ${k}`);
for (const x of found) console.log(`${x.file}:${x.line}: ${x.rule}: ${x.what}`);
console.log(`${files.length} files, ${tokens.size} tokens, ${have_i.size} icons, ${have.size} characters in the font: ${found.length ? `${found.length} to fix` : 'ok'}`);
process.exit(found.length ? 1 : 0);
