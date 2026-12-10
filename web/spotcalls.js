// spotcalls.js — the calls the spotter's own extractor named, for the
// decoder palettes (Dan, 2026-12-08: "dekodéry CW, RTTY a JTTY mají
// zobrazovat značku, kterou vyhodnotil extraktor, jinou barvou").
//
// A palette's text is the browser's own decode (CW, RTTY) or the station's
// JTTY receiver; the call in it the extractor accepted is the one that went
// out as a spot. So: the spots of the last 30 min (/api/spots), by mode, a
// set of calls; a palette colours a word of its text that is one of them.
// Fetched every 10 s only while a palette asks (want), never otherwise.
//
// Copyright (C) 2026 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
'use strict';

const SkCalls = (() => {
  let calls = new Map();                       // mode → Set of calls
  let wants = 0, busy = false, headers = () => ({});
  const subs = new Set();
  async function poll() {
    if (!wants || busy || document.hidden) return;
    busy = true;
    try {
      const r = await fetch('api/spots?minutes=30', { cache: 'no-store', headers: headers() });
      if (r.ok) {
        const d = await r.json(), m = new Map();
        for (const s of d.spots || []) {
          const mode = String(s.mode || '').toUpperCase(), c = String(s.call || '').toUpperCase();
          if (!c) continue;
          if (!m.has(mode)) m.set(mode, new Set());
          m.get(mode).add(c);
        }
        calls = m;
        for (const f of subs) { try { f(); } catch (e) { /* a palette's own */ } }
      }
    } catch (e) { /* the next round */ }
    busy = false;
  }
  setInterval(poll, 10000);
  // a word of the text against the spotted calls of a mode: whole, or its
  // longest part around a / (OK1ABC/P, DL/OK1ABC)
  function has(word, mode) {
    const set = calls.get(mode);
    if (!set || !word) return false;
    const w = String(word).toUpperCase().replace(/^[^A-Z0-9/]+|[^A-Z0-9/]+$/g, '');
    if (w.length < 3 || !/\d/.test(w) || !/[A-Z]/.test(w)) return false;
    if (set.has(w)) return true;
    const base = w.split('/').sort((a, b) => b.length - a.length)[0];
    return base !== w && set.has(base);
  }
  return {
    want(on) { wants = Math.max(0, wants + (on ? 1 : -1)); if (on) poll(); },
    has,
    onChange(f) { subs.add(f); return () => subs.delete(f); },
    setHeaders(f) { headers = f; },
  };
})();
