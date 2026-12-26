// cdp.mjs — a headless Chromium driven over a pipe (--remote-debugging-pipe):
// no npm, no port, and the browser ends with this process — a pipe that
// closes is a browser that exits, so no run leaves one behind.
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const NAMES = [process.env.CHROMIUM, '/usr/bin/chromium-headless-shell', '/usr/bin/chromium', '/usr/bin/chromium-browser',
  '/usr/bin/google-chrome', '/usr/bin/google-chrome-stable'];

export function findChromium() {
  const p = NAMES.find((x) => x && existsSync(x));
  if (!p) throw new Error('no Chromium found: install chromium-headless-shell, or set CHROMIUM=/path/to/it');
  return p;
}

export class Browser {
  static async start() {
    const b = new Browser();
    b.dir = mkdtempSync(join(process.env.TMPDIR || tmpdir(), 'ionospotter-design.'));
    b.id = 0;
    b.wait = new Map();
    b.on = new Map();
    b.proc = spawn(findChromium(), ['--headless', '--remote-debugging-pipe', `--user-data-dir=${b.dir}`, '--no-first-run',
      '--no-default-browser-check', '--disable-background-networking', '--disable-gpu', '--hide-scrollbars', '--mute-audio',
      '--force-color-profile=srgb', '--font-render-hinting=none', 'about:blank'],
    { stdio: ['ignore', 'ignore', 'ignore', 'pipe', 'pipe'], detached: true });
    let buf = Buffer.alloc(0);
    b.proc.stdio[4].on('data', (d) => {
      buf = Buffer.concat([buf, d]);
      for (let i; (i = buf.indexOf(0)) >= 0; buf = buf.subarray(i + 1)) b.#take(JSON.parse(buf.subarray(0, i).toString()));
    });
    b.proc.stdio[3].on('error', () => {});
    b.proc.on('exit', () => { b.dead = true; for (const w of b.wait.values()) w.no(new Error('the browser ended')); b.wait.clear(); });
    await b.send('Browser.getVersion');
    return b;
  }
  #take(m) {
    if (m.id) {
      const w = this.wait.get(m.id);
      this.wait.delete(m.id);
      if (w) { if (m.error) w.no(new Error(`${w.method}: ${m.error.message}`)); else w.ok(m.result); }
      return;
    }
    const f = this.on.get(m.sessionId);
    if (f) f(m.method, m.params);
  }
  send(method, params = {}, sessionId = undefined) {
    if (this.dead) return Promise.reject(new Error('the browser ended'));
    const id = ++this.id;
    return new Promise((ok, no) => {
      this.wait.set(id, { ok, no, method });
      this.proc.stdio[3].write(`${JSON.stringify({ id, method, params, sessionId })}\0`);
    });
  }
  // a page of its own storage: localStorage never carries over between scenes
  async page() {
    const { browserContextId } = await this.send('Target.createBrowserContext');
    const { targetId } = await this.send('Target.createTarget', { url: 'about:blank', browserContextId });
    const { sessionId } = await this.send('Target.attachToTarget', { targetId, flatten: true });
    const p = new Page(this, sessionId, browserContextId);
    await p.init();
    return p;
  }
  async stop() {
    try { await Promise.race([this.send('Browser.close'), new Promise((r) => setTimeout(r, 1500))]); } catch { /* it is gone */ }
    if (!this.dead) { try { process.kill(-this.proc.pid, 'SIGKILL'); } catch { /* gone */ } }
    await new Promise((r) => setTimeout(r, 150));
    try { rmSync(this.dir, { recursive: true, force: true, maxRetries: 5 }); } catch { /* a file still held */ }
  }
}

export class Page {
  constructor(b, sessionId, ctx) { this.b = b; this.s = sessionId; this.ctx = ctx; this.errors = []; this.failed = []; }
  send(m, p) { return this.b.send(m, p, this.s); }
  async init() {
    this.b.on.set(this.s, (m, p) => {
      if (m === 'Runtime.exceptionThrown') {
        const e = p.exceptionDetails;
        this.errors.push(`${(e.exception && e.exception.description) || e.text}`.split('\n').slice(0, 3).join(' | '));
      } else if (m === 'Runtime.consoleAPICalled' && p.type === 'error') {
        this.errors.push(`console: ${p.args.map((a) => a.value ?? a.description).join(' ')}`);
      } else if (m === 'Network.loadingFailed' && !p.canceled) this.failed.push(p.errorText);
      else if (m === 'Page.loadEventFired' && this.loaded) this.loaded();
      else if (m === 'Page.javascriptDialogOpening') this.send('Page.handleJavaScriptDialog', { accept: true }).catch(() => {});
    });
    await this.send('Page.enable');
    await this.send('Runtime.enable');
    await this.send('Network.enable');
  }
  async view(w, h, touch = false, dpr = 1) {
    await this.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: dpr, mobile: touch });
    await this.send('Emulation.setTouchEmulationEnabled', { enabled: touch });
    this.w = w; this.h = h; this.touch = touch;
  }
  before(source) { return this.send('Page.addScriptToEvaluateOnNewDocument', { source }); }
  async go(url) {
    const l = new Promise((r) => { this.loaded = r; });
    const r = await this.send('Page.navigate', { url });
    if (r.errorText) throw new Error(`${url}: ${r.errorText}`);
    await Promise.race([l, new Promise((_, no) => setTimeout(() => no(new Error(`${url}: not loaded in 30 s`)), 30000))]);
    // the mouse out of the top left corner, where a page opens its tips and its folded bar
    if (this.w) await this.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: this.w - 2, y: this.h - 2 });
  }
  async eval(expr) {
    const r = await this.send('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true, userGesture: true });
    if (r.exceptionDetails) throw new Error((r.exceptionDetails.exception && r.exceptionDetails.exception.description) || r.exceptionDetails.text);
    return r.result.value;
  }
  async until(expr, ms = 15000) {
    const end = Date.now() + ms;
    for (;;) {
      if (await this.eval(`!!(${expr})`).catch(() => false)) return true;
      if (Date.now() > end) return false;
      await new Promise((r) => setTimeout(r, 100));
    }
  }
  // tall: the page's own height up to so many px, else the window
  async shot(tall = 0) {
    const o = { format: 'png', captureBeyondViewport: false };
    if (tall) {
      const { cssContentSize: c } = await this.send('Page.getLayoutMetrics');
      const h = Math.max(this.h, Math.min(Math.ceil(c.height), tall));
      await this.send('Emulation.setDeviceMetricsOverride', { width: this.w, height: h, deviceScaleFactor: 1, mobile: false });
      await new Promise((r) => setTimeout(r, 350));
      const r = await this.send('Page.captureScreenshot', o);
      await this.view(this.w, this.h, this.touch);
      return Buffer.from(r.data, 'base64');
    }
    return Buffer.from((await this.send('Page.captureScreenshot', o)).data, 'base64');
  }
  async close() {
    this.b.on.delete(this.s);
    await this.b.send('Target.disposeBrowserContext', { browserContextId: this.ctx }).catch(() => {});
  }
}
