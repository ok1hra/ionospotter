// tokens.mjs — web/tokens.css read as data: the scales the audit and the lint
// hold the page to come from the file itself, never from a copy.
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
import { readFileSync, existsSync } from 'node:fs';
import { join } from 'node:path';
import { ROOT } from './server.mjs';

export function tokens(file = join(ROOT, 'web/tokens.css')) {
  const t = new Map();
  if (!existsSync(file)) return t;
  for (const m of readFileSync(file, 'utf8').replace(/\/\*[\s\S]*?\*\//g, '').matchAll(/(--[a-z0-9-]+)\s*:\s*([^;}]+)[;}]/g)) {
    if (!t.has(m[1])) t.set(m[1], m[2].trim());
  }
  return t;
}
const px = (v) => { const m = /^(-?[\d.]+)(px|rem)?$/.exec(v); return m ? Number(m[1]) * (m[2] === 'rem' ? 16 : 1) : NaN; };
export function scale() {
  const t = [...tokens()];
  const of = (re) => [...new Set(t.filter(([k]) => re.test(k)).map(([, v]) => px(v)).filter((v) => !Number.isNaN(v)))];
  return { spacing: [1, ...of(/^--space-/)], sizes: of(/^--type-[a-z0-9-]+-size$/) };
}
