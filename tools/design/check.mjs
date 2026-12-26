#!/usr/bin/env node
// check.mjs — the design's check: render the page, photograph it, measure it.
//
//   node tools/design/check.mjs [--scenes status,stats] [--views desktop,mobile]
//        [--out DIR] [--bin builddir/ionospotter] [--data URL --snap DIR]
//        [--jobs 4] [--quiet]
//
// It starts a mock station (station.sh) and serves web/ over it (server.mjs),
// so an edit shows at the next run with no build. Each scene × window gives a
// PNG and the audit's findings (audit.js); all of them go into OUT/report.json
// and OUT/index.html, a sheet of the pictures with what was found under each.
// Exit 1 while anything is a `fail`.
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
import { setPriority } from 'node:os';
import { spawn } from 'node:child_process';
import { readFileSync, writeFileSync, mkdirSync, existsSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { Browser } from './cdp.mjs';
import { serve, args, ROOT } from './server.mjs';
import { SCENES, VIEWS, STORE } from './scenes.mjs';
import { scale } from './tokens.mjs';

// the browser and the mock station inherit it: the machine may be receiving, and its decoders come first
try { setPriority(19); } catch { /* as it is */ }

const o = args(process.argv.slice(2), { scenes: 1, views: 1, out: 1, bin: 1, data: 1, snap: 1, jobs: 1, quiet: 0 });
const out = resolve(o.out || join(ROOT, 'builddir/design'));
const bin = resolve(o.bin || join(ROOT, 'builddir/ionospotter'));
const only = (s, all) => (s ? s.split(',') : all);
const scenes = only(o.scenes, Object.keys(SCENES)), views = only(o.views, Object.keys(VIEWS));
for (const s of scenes) if (!SCENES[s]) { console.error(`no scene ${s}; there are: ${Object.keys(SCENES).join(', ')}`); process.exit(2); }
for (const v of views) if (!VIEWS[v]) { console.error(`no view ${v}; there are: ${Object.keys(VIEWS).join(', ')}`); process.exit(2); }
if (!existsSync(bin)) { console.error(`${bin} is not built: ninja -C builddir ionospotter ionospotter-dbq`); process.exit(2); }
mkdirSync(out, { recursive: true });

const st = spawn(join(ROOT, 'tools/design/station.sh'), [bin], { stdio: ['pipe', 'pipe', 'inherit'] });
const line = await new Promise((ok, no) => {
  let b = '';
  st.stdout.on('data', (d) => { b += d; if (b.includes('\n')) ok(b.split('\n')[0]); });
  st.on('exit', () => no(new Error('the mock station did not start')));
});
const [station, password] = line.split(' ');
const site = {};
const browser = await Browser.start();
const audit = readFileSync(join(ROOT, 'tools/design/audit.js'), 'utf8');
const pause = (ms) => new Promise((r) => setTimeout(r, ms));
const results = [];
let code = 0;
try {
  for (const viewer of ['manager', 'lan']) site[viewer] = await serve({ station, password, viewer, data: o.data, snap: o.snap });
  site.server = await serve({ station, site: 'server', data: o.data, snap: o.snap });
  const sc = scale();
  // the scenes side by side, a page and a storage of its own each: the whole set in about a minute
  const jobs = [];
  for (const name of scenes) for (const v of SCENES[name].views.filter((x) => views.includes(x))) jobs.push({ name, v, i: jobs.length });
  const one = async ({ name, v, i }) => {
    const s = SCENES[name];
    const { w, h, touch } = VIEWS[v];
    const web = site[s.viewer || 'manager'];
    const p = await browser.page();
    await p.view(w, h, touch);
    p.touch = touch;
    const taken = web.taken();
    const store = { ...STORE, ...(s.store || {}) };
    await p.before(`for (const [k, v] of Object.entries(${JSON.stringify(store)})) { try { if (v === null) localStorage.removeItem(k); else localStorage.setItem(k, v); } catch (e) {} }
      ${taken ? `{ const D = Date, off = ${taken} - D.now(); Date = class extends D { constructor(...a) { if (a.length) super(...a); else super(D.now() + off); } static now() { return D.now() + off; } }; }` : ''}`);
    const r = { scene: name, view: v, w, h, file: `${name}-${v}.png`, findings: [] };
    try {
      await p.go(web.url + (s.path || '/'));
      if (s.run) await s.run(p);
      if (s.ready && !(await p.until(s.ready))) r.findings.push({ rule: 'not-ready', level: 'fail', el: name, what: `never came: ${s.ready}` });
      await p.eval('document.fonts.ready.then(() => 1)');
      await pause(s.wait || 600);
      r.findings.push(...await p.eval(`(${audit})(${JSON.stringify({ touch: !!touch, ...sc })})`));
      writeFileSync(join(out, r.file), await p.shot(s.full && v !== 'low' ? s.tall || 2600 : 0));
    } catch (e) { r.findings.push({ rule: 'broken', level: 'fail', el: name, what: e.message }); }
    for (const e of new Set(p.errors)) r.findings.push({ rule: 'script-error', level: 'fail', el: name, what: e });
    await p.close();
    results[i] = r;
    const f = r.findings.filter((x) => x.level === 'fail').length, wn = r.findings.length - f;
    console.log([`${f ? 'FAIL' : ' ok '} ${name} ${v} (${w}×${h}): ${f} to fix, ${wn} to look at`,
      ...(o.quiet ? [] : r.findings.filter((y) => y.level === 'fail').slice(0, 12).map((x) => `       ${x.rule}: ${x.el} — ${x.what}`))].join('\n'));
    if (f) code = 1;
  };
  await Promise.all(Array.from({ length: Math.max(1, Number(o.jobs) || 4) }, async () => { for (let j; (j = jobs.shift());) await one(j); }));
} finally {
  await browser.stop();
  for (const x of Object.values(site)) await x.stop();
  st.stdin.end();
  await new Promise((r) => { st.on('exit', r); setTimeout(() => { st.kill('SIGTERM'); r(); }, 8000); });
}
writeFileSync(join(out, 'report.json'), JSON.stringify(results, null, 1));
const e = (t) => String(t).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
writeFileSync(join(out, 'index.html'), `<!doctype html><meta charset="utf-8"><title>IonoSpotter design check</title><style>
body{margin:24px;background:#161616;color:#f4f4f4;font:14px/20px system-ui}h2{font-size:16px;margin:32px 0 8px}
.r{display:flex;flex-wrap:wrap;gap:16px;align-items:flex-start}figure{margin:0;max-width:640px}img{max-width:100%;max-height:560px;border:1px solid #393939}
li.fail{color:#ff8389}li.warn{color:#c6c6c6}ul{padding-left:18px;max-height:220px;overflow:auto}</style>` +
  [...new Set(results.map((r) => r.scene))].map((s) => `<h2>${e(s)}</h2><div class="r">${results.filter((r) => r.scene === s).map((r) =>
    `<figure><a href="${r.file}"><img src="${r.file}" loading="lazy"></a><figcaption>${r.view} ${r.w}×${r.h}<ul>${r.findings.map((f) => `<li class="${f.level}">${e(f.rule)}: ${e(f.el)} — ${e(f.what)}</li>`).join('')}</ul></figcaption></figure>`).join('')}</div>`).join(''));
const n = (l) => results.reduce((a, r) => a + r.findings.filter((f) => f.level === l).length, 0);
console.log(`${results.length} pictures in ${out}: ${n('fail')} to fix, ${n('warn')} to look at — ${join(out, 'index.html')}`);
process.exit(code);
