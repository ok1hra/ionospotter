// server.mjs — the page straight from web/ (no build after an edit), its data
// from somewhere else. For looking at the design only: 127.0.0.1, no TLS.
//
//   node tools/design/server.mjs --station URL [--password P] [--data URL]
//                                [--snap DIR] [--viewer manager|lan] [--port N]
//                                [--site server]   (web-server/ instead of web/)
//
// --station: a running IonoSpotter everything else goes to (station.sh starts
//   a mock one). With --password the server signs in as its manager, so
//   Settings and Log are there.
// --data: another IonoSpotter whose PUBLIC data (DATA below, GET only, never
//   a POST, never a socket) fills Status and Statistics; each answer is taken
//   once and kept in --snap, so every run sees the same minute of the air.
//   The snapshot holds a real station's data: it stays out of git.
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
import http from 'node:http';
import net from 'node:net';
import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync, mkdirSync, existsSync } from 'node:fs';
import { dirname, join, resolve, extname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { answer, contest } from './fakeserver.mjs';

export const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '../..');
const TYPES = { '.js': 'text/javascript', '.mjs': 'text/javascript', '.css': 'text/css', '.html': 'text/html', '.svg': 'image/svg+xml',
  '.ttf': 'font/ttf', '.woff2': 'font/woff2', '.json': 'application/json', '.wasm': 'application/wasm', '.bin': 'application/octet-stream',
  '.png': 'image/png', '.jpg': 'image/jpeg' };
// what may be asked of --data: public, read-only, no visitors, no log, no config
const DATA = /^\/(status\.json|stats\.json|banner\.img|api\/(spots|spotters|time|prop|wspr|ft8|js8|jtty|ohf|banner|voacap|phase_hist|extcmp|db\/(info|search|counts|call|spot|summary)))(\?|$)/;

// the files as the program serves them: the GResource's list, aliases and all
function resources(xml) {
  const dir = dirname(join(ROOT, xml)), out = new Map();
  if (!existsSync(join(ROOT, xml))) return out;
  const text = readFileSync(join(ROOT, xml), 'utf8').replace(/<!--[\s\S]*?-->/g, '');
  for (const m of text.matchAll(/<file([^>]*)>([^<]+)<\/file>/g)) {
    const a = /alias="([^"]+)"/.exec(m[1]);
    out.set(`/${a ? a[1] : m[2].trim()}`, join(dir, m[2].trim()));
  }
  return out;
}

export async function serve(opt) {
  const kind = opt.site === 'server' ? 'web-server/server.gresource.xml' : 'web/web.gresource.xml';
  const files = () => new Map([...(opt.site === 'server' ? [] : resources('web/cwformer.gresource.xml')), ...resources(kind)]);
  const stationFiles = () => new Map([...resources('web/cwformer.gresource.xml'), ...resources('web/web.gresource.xml')]);
  const snap = opt.snap ? resolve(opt.snap) : null;
  if (snap) mkdirSync(snap, { recursive: true });
  let cookie = '';
  if (opt.password) {
    const r = await fetch(`${opt.station}/api/manager`, { method: 'POST', body: new URLSearchParams({ action: 'login', password: opt.password }) });
    cookie = (r.headers.getSetCookie() || []).map((c) => c.split(';')[0]).join('; ');
    if (!r.ok || !cookie) throw new Error(`the station refused the manager's password: HTTP ${r.status}`);
  }
  const at = new URL(opt.station);

  async function data(path) {                 // --data, once
    const f = snap && join(snap, createHash('sha256').update(path).digest('hex').slice(0, 20));
    if (f && existsSync(f)) {
      const { status, type } = JSON.parse(readFileSync(`${f}.json`, 'utf8'));
      return { status, type, body: readFileSync(f) };
    }
    const r = await fetch(opt.data + path);
    const out = { status: r.status, type: r.headers.get('content-type') || 'application/json', body: Buffer.from(await r.arrayBuffer()) };
    if (f) {
      writeFileSync(f, out.body);
      writeFileSync(`${f}.json`, JSON.stringify({ path, status: out.status, type: out.type }));
      const t = join(snap, 'taken.json');
      if (!existsSync(t)) writeFileSync(t, JSON.stringify({ ms: Date.now() }));
    }
    return out;
  }
  const headers = (req) => {
    const h = { ...req.headers, host: at.host };
    if (h.origin) h.origin = opt.station;
    delete h.referer;
    delete h['accept-encoding'];
    if (cookie) h.cookie = [h.cookie, cookie].filter(Boolean).join('; ');
    return h;
  };

  const srv = http.createServer(async (req, res) => {
    try {
      // a station's own page through the server (relay.c): /rx/CALL/… is the station's, its files web/'s
      const rx = opt.site === 'server' && /^\/rx\/[^/]+(\/.*)$/.exec(req.url);
      if (rx) req.url = rx[1];
      const path = req.url.split('?')[0];
      const crowd = /[?&]crowd\b/.test(req.headers.referer || '');      // a page opened with ?crowd: a contest's spots (fakeserver.mjs)
      const f = (rx ? stationFiles() : files()).get(path === '/' ? '/index.html' : path);
      if (f && req.method === 'GET') {
        let b = readFileSync(f);
        if (path === '/' || path === '/index.html') {
          let t = b.toString();
          if (opt.viewer !== 'manager') t = t.replace(/<!--admin-->[\s\S]*?<!--\/admin-->/g, '');
          b = Buffer.from(t);
        }
        res.writeHead(200, { 'Content-Type': TYPES[extname(f)] || 'application/octet-stream', 'Cache-Control': 'no-store' });
        res.end(b);
        return;
      }
      if (opt.site === 'server' && !rx && path.startsWith('/api/')) {   // no server behind it: fakeserver.mjs answers
        const s = opt.data ? JSON.parse((await data('/api/spots?minutes=30')).body) : await (await fetch(`${opt.station}/api/spots?minutes=30`)).json();
        req.resume();
        const a = answer(req.url, req.method, s, crowd);
        res.writeHead(a.ok === false ? 404 : 200, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' });
        res.end(JSON.stringify(a));
        return;
      }
      if (crowd && path === '/api/spots') {
        const now = Date.now() / 1000;
        req.resume();
        res.writeHead(200, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' });
        res.end(JSON.stringify({ now, minutes: 30, call: 'OK1TST', locator: 'JN79', centre: { lat: 49.5, lon: 15 }, spots: contest(now).map(({ reporters, n, src, ...s }) => ({ ...s, src: '' })) }));
        return;
      }
      if (opt.data && req.method === 'GET' && DATA.test(req.url)) {
        const d = await data(req.url);
        let { body } = d;
        if (path === '/status.json' && d.status === 200) {      // who looks is this server's choice
          const j = JSON.parse(body);
          j.viewer = opt.viewer === 'manager' ? 'manager' : 'lan';
          if (typeof j.locator === 'string') j.locator = j.locator.slice(0, 4);   // a picture may get out: 4 characters
          body = Buffer.from(JSON.stringify(j));
        }
        if (path === '/api/time' && d.status === 200) {         // … and no distance to a transmitter: three of them say where it stands
          const j = JSON.parse(body);
          for (const s of j.stations || []) delete s.km;
          body = Buffer.from(JSON.stringify(j));
        }
        res.writeHead(d.status, { 'Content-Type': d.type, 'Cache-Control': 'no-store' });
        res.end(body);
        return;
      }
      const up = http.request({ host: at.hostname, port: at.port, method: req.method, path: req.url, headers: headers(req) }, (r) => {
        res.writeHead(r.statusCode, r.headers);
        r.pipe(res);
      });
      up.on('error', () => { if (!res.headersSent) res.writeHead(502); res.end(); });
      req.pipe(up);
    } catch (e) {
      if (!res.headersSent) res.writeHead(500);
      res.end(String(e));
    }
  });
  srv.on('upgrade', (req, sock, head) => {     // the waterfall's and Fast RX's sockets: the station's only
    if (opt.site === 'server') req.url = req.url.replace(/^\/rx\/[^/]+/, '');
    const up = net.connect(Number(at.port), at.hostname, () => {
      const h = headers(req);
      up.write(`${req.method} ${req.url} HTTP/1.1\r\n${Object.entries(h).map(([k, v]) => `${k}: ${v}\r\n`).join('')}\r\n`);
      up.write(head);
      up.pipe(sock);
      sock.pipe(up);
    });
    for (const s of [up, sock]) s.on('error', () => { up.destroy(); sock.destroy(); });
  });
  await new Promise((r) => srv.listen(opt.port || 0, '127.0.0.1', r));
  return {
    url: `http://127.0.0.1:${srv.address().port}`,
    // the moment the snapshot was taken: the page's clock is set to it, so ages stay true
    taken: () => (snap && existsSync(join(snap, 'taken.json')) ? JSON.parse(readFileSync(join(snap, 'taken.json'))).ms : null),
    stop: () => new Promise((r) => { srv.closeAllConnections(); srv.close(r); }),
  };
}

export function args(argv, names) {
  const o = { _: [] };
  for (let i = 0; i < argv.length; i++) {
    const m = /^--([a-z-]+)$/.exec(argv[i]);
    if (!m) { o._.push(argv[i]); continue; }
    if (!(m[1] in names)) throw new Error(`unknown option --${m[1]}`);
    o[m[1]] = names[m[1]] ? argv[++i] : true;
  }
  return o;
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const o = args(process.argv.slice(2), { station: 1, password: 1, data: 1, snap: 1, viewer: 1, port: 1, site: 1 });
  if (!o.station) { console.error('server.mjs: --station URL is needed (tools/design/station.sh starts a mock one)'); process.exit(2); }
  const s = await serve({ viewer: 'manager', ...o, port: Number(o.port) || 0 });
  console.log(s.url);
}
