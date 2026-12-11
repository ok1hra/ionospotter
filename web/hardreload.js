// hardreload.js — the reload a new version asks for, Ctrl-F5's and not F5's
// (Dan, 2026-12-11: a plain reload kept the old files). A page cannot ask for
// a hard reload (location.reload(true) is ignored), so every file of the page
// — the ones it loaded, and those it fetches only later (workers, worklets,
// weights: `extra`, relative to the page) — is fetched past the browser's
// cache first (cache: 'reload' puts the new copy into it), then the page
// reloads. Data (status.json, api/…) is never cached, never fetched here.
// Shared by the station's page (app.js), the server's page (server-app.js)
// and the server's manager page (admin.js).
'use strict';
window.skHardReload = (() => {
  let on = false;
  const FILE = /\.(m?js|css|html|svg|bin|woff2?|ttf|otf|png|jpe?g|webp|gif|wasm)$/;
  return async function skHardReload(extra = []) {
    if (on) return;
    on = true;
    const urls = new Set([location.href.split('#')[0]]);
    const add = (u) => {
      try {
        const x = new URL(u, location.href);
        if (x.origin === location.origin && FILE.test(x.pathname)) urls.add(x.href);
      } catch (e) { /* not a URL */ }
    };
    try { performance.getEntriesByType('resource').forEach((e) => add(e.name)); } catch (e) { /* none */ }
    document.querySelectorAll('script[src], link[href], img[src]').forEach((el) => add(el.src || el.href));
    extra.forEach(add);
    const one = (u) => fetch(u, { cache: 'reload', credentials: 'same-origin' }).then((r) => r.arrayBuffer()).catch(() => null);
    await Promise.race([Promise.all([...urls].map(one)), new Promise((ok) => setTimeout(ok, 20000))]);
    location.reload();
  };
})();
