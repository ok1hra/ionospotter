// scenes.mjs — what check.mjs looks at: every screen of the page, each brought
// to the state worth looking at. `run` gets the page (cdp.mjs Page) as soon as it
// is loaded; `ready` is waited for after it, then `wait` ms.
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
const tab = (name) => async (p) => {
  await p.eval(`(document.querySelector('nav [data-tab="${name}"]') || { click() {} }).click()`);
};
const pause = (ms) => new Promise((r) => setTimeout(r, ms));
// a card the page itself hides again at its next status: held open
const hold = (sel) => `{ const e = document.querySelector('${sel}'); e.removeAttribute('hidden'); Object.defineProperty(e, 'hidden', { get: () => false, set() {} }); }`;
const settings = (pane) => async (p) => {
  await tab('settings')(p);
  await p.until("document.querySelector('#set-tabs button')");
  await p.eval(`document.querySelector('#set-tabs [data-pane="${pane}"]').click()`);
  await pause(1200);
};

const change = async (p) => {
  await p.eval("{ const i = document.querySelector('[name=\"feed.address\"]'); i.value = 'test.example.net:7300'; for (const t of ['input', 'change']) i.dispatchEvent(new Event(t, { bubbles: true })); }");
  await pause(300);
};

// the long-wave time signals as they are once read — the mock's stations need three minutes for it —, one of them off the
// air: over the page's own /api/time
const TIME_READ = `{
  const M = { rtz: [41.2, 12.1, 3.1, 24, '1300100010201000000000213000100130'], msf: [-18.4, 7.3, -0.4, 14, 'M00000000200000000010011010010110'], rbu: [71.9, 25.7, 12.6, 6, '300100010201000000000213000100130'],
    dcf77: [94.8, 8.3, 0.2, 21, '0000000000000000001010010110101'], dcf77p: [0, 1.6, 0, 21, '1111111111000000001010010110101'], pcsk225: [5488.2, 67.3, -0.7, 24, ''] };
  const real = getJSON; getJSON = async (u, ...a) => {
    const d = await real(u, ...a);
    if (!u.startsWith('api/time') || !d.on) return d;
    const s0 = Math.floor(d.now / 1000);
    Object.assign(d, { ref: 'dcf77p', measured: s0 - 47, clock_ppm: 2.613 });
    for (const s of d.stations) {
      const m = M[s.key];
      if (!m) continue;
      const loc = { rtz: 180, rbu: 180, msf: 0 }[s.key] ?? 60, w = new Date((s0 - s0 % 60 + loc * 60) * 1000).toISOString().slice(0, 19).replace('T', ' ');
      Object.assign(s, { state: s.key === 'rbu' ? 'time' : 'locked', snr: m[3], ok: s.key === 'pcsk225' ? 5210 : 873, bad: s.key === 'rbu' ? 41 : 2, bits: m[4], utc: s0, utc_at: s0 * 1000 + 4,
        last: { utc: s0 - s0 % 60, local: w, wday: new Date((s0 + loc * 60) * 1000).getUTCDay(), offset_min: loc, dst: false, dst_change: false, leap: false, fixed: s.key === 'pcsk225', dut1_ms: { msf: -100, rbu: -80, rtz: -80 }[s.key] ?? null },
        min: { dev_us: m[0], pc_us: m[0] + 2310, se_us: m[1], clock_ppm: 2.613, carrier_ppb: m[2], marks: 60, seconds_off: 0 } });
    }
    // … and as a visitor from outside gets them (window.TIME_MS): whole milliseconds, no scatter
    if (window.TIME_MS) {
      const ms = (v) => (v === null || v === undefined ? v : 1000 * Math.round(v / 1000));
      d.coarse = true;
      for (const s of d.stations) if (s.min) Object.assign(s.min, { dev_us: ms(s.min.dev_us), pc_us: ms(s.min.pc_us), se_us: null });
      for (const w of d.hist ? [d.hist.dev, d.hist.pc] : []) for (const k of Object.keys(w)) w[k] = w[k].map(ms);
    }
    return d;
  };
}`;
export const VIEWS = {
  desktop: { w: 1440, h: 900 },
  wide: { w: 1920, h: 1080 },
  low: { w: 1920, h: 440 },
  tablet: { w: 820, h: 1180, touch: true },
  mobile: { w: 390, h: 844, touch: true },
};
const MAIN = ['desktop', 'tablet', 'mobile'];
export const SCENES = {
  status: { views: [...MAIN, 'wide', 'low'], ready: "document.querySelectorAll('#ladder tr').length > 4 && document.querySelector('#dxc table')" },
  visitor: { views: MAIN, viewer: 'lan', store: { skwhat: null, skhints: null }, ready: "document.querySelectorAll('#ladder tr').length > 4", wait: 1500 },
  stats: { views: MAIN, full: true, run: tab('stats'), ready: "document.querySelector('#chart-spots svg')", wait: 1500 },
  // Statistics → Red Pitaya, the board's tiles: its reader fell behind once
  'stats-board': { views: MAIN, ready: "document.querySelectorAll('#rp-tiles .tile').length > 5", wait: 300,
    run: async (p) => {
      await tab('stats')(p); await p.until("document.querySelector('#chart-spots svg')");
      await p.eval(`{
        const r = { managed: true, board: 'STEM_122-16SDR_v1.1', firmware: 'ionospotter-rp 0.14', bitstream: 'skrf', bit_version: '0.9', slots: 24, peak_in1: 2100, peak_in2: 900, clips: 0,
          fpga_c: 61, uptime_s: 410000, rp_load: 1.2, watchdog: 'armed', watchdog_reset: true, overruns: 1, lag_ms: 11.4, lag_max_ms: 301.2, ring_ms: 248,
          ips: [{ host: '192.0.2.21', streaming: false, mbps: 158.2, overflows: 0 }, { host: '192.0.2.71', streaming: false, overflows: 0 }] };
        const real = renderRp; renderRp = (x, g) => { status.redpitaya = r; real(x, g); };
        document.querySelector('nav [data-tab="stats"]').click(); }`);
      await p.until("document.querySelectorAll('#rp-tiles .tile').length > 5", 15000);
      await p.eval("document.querySelector('#card-rp').scrollIntoView()");
    } },
  search: { views: MAIN, full: true, ready: "document.querySelector('#dbs-form') && !document.querySelector('#dbs').hidden",
    run: async (p) => { await p.until("!document.querySelector('#dbs').hidden", 5000); await p.eval("document.querySelector('#dbs-call').value = 'OK1*'; document.querySelector('.dbs-go').click()"); await pause(1500); } },
  waterfall: { views: [...MAIN, 'wide'], run: async (p) => { await tab('waterfall')(p); await pause(4000); } },
  palette: { views: ['desktop', 'tablet', 'mobile'], run: async (p) => { await tab('waterfall')(p); await pause(1500); await p.eval("document.querySelector('#wf-cw').click()"); await pause(2500); } },
  // the RTTY palette: the decoders' columns over the merge, as high as the waterfall
  rtty: { views: MAIN, run: async (p) => { await tab('waterfall')(p); await pause(1500); await p.eval("document.querySelector('#wf-rtty').click()"); await pause(2500); } },
  // the long-wave time signals: the clocks, how far apart they are over a day (station.sh's are invented), the codes
  time: { views: MAIN, full: true, ready: "document.querySelectorAll('#time-hist svg').length > 5 && document.querySelectorAll('#time-now tbody tr').length === 7", wait: 800,
    run: async (p) => {
      await p.until("document.querySelector('#nav-time') && !document.querySelector('#nav-time').hidden", 8000);
      await p.eval(TIME_READ);
      await tab('time')(p); await p.until("document.querySelector('#time-hist svg')", 8000); await p.eval("document.querySelector('#time-range [data-h=\"24\"]').click()"); await pause(1500); } },
  'set-station': { views: MAIN, full: true, run: settings('station') },
  'set-receiver': { views: MAIN, full: true, run: settings('receiver') },
  // the card of a managed Red Pitaya (the mock station has none): one with an
  // agent whose update waits, the choices beside the bitstream, what start.sh said
  'set-board': { views: MAIN, ready: "document.querySelector('#rp-said:not([hidden])')", wait: 500,
    run: async (p) => {
      await settings('receiver')(p);
      await p.eval(`{
        const d = { ssh: true, agent_file: true, bit_file: true, bit_fast_file: true, agent_sha: 'b', bit_sha: 'c', host: '192.0.2.21', key: true, connected: true,
          need_password: false, host_key_changed: false, job: null, step: null, error: null, boards: (typeof status !== 'undefined' && status && status.boards) || [],
          board: { hw: 'STEM_122-16SDR_v1.1', alpine: '3.12.0', agent: 'ionospotter-rp 0.13', sel: '0x00,0x00', eth0: '192.0.2.21', mvl0: '192.0.2.71', fpga: 'ionospotter',
            sha_agent: 'a', sha_bit: 'c', key: '122-16', name: 'STEMlab 122.88-16 SDR', why: 'hw_rev', stock_app: 'sdr_receiver_hpsdr_122_88', backup: 'start.sh.pavel',
            start_sh: 'changed', boot_guard: '', second_ip: '1', key_only: '0', xdevcfg: true, installed: true, stock: false, needs_reboot: false },
          update: { state: 'waiting', from: '0.13', to: '0.14', why: 'the card\\'s start.sh is not as IonoSpotter wrote it — Install updates the agent, by your word' },
          status: { start_notes: 'the FPGA was loaded 2 times since the board started (ionospotter_rp_122_88.bit last)' }, ips: [] };
        const real = getJSON; getJSON = async (u, ...a) => (u === 'api/redpitaya' ? d : real(u, ...a));
        for (const [n, v] of [['radio.type', 'hpsdr-p1'], ['rp.stream', 'skrs']]) { const e = document.querySelector('[name="' + n + '"]'); e.value = v; e.dispatchEvent(new Event('change', { bubbles: true })); }
        const adv = document.querySelector('#adv-on, #set-adv'); if (adv && !adv.checked) adv.click();
        rp.d = d; rpRender(); document.querySelector('#rp-card').scrollIntoView(); }`);
      await pause(1500);
      await p.eval("rpRender(); document.querySelector('#rp-card').scrollIntoView()");
    } },
  'set-bands': { views: MAIN, full: true, run: settings('bands') },
  'set-decoders': { views: MAIN, full: true, run: settings('decoders') },
  // station.sh runs the test signal, which goes nowhere (synthetic_mute): the form as a Red Pitaya's here, the test signal's beside it
  'set-spots': { views: MAIN, full: true, run: async (p) => { await settings('spots')(p); await p.eval("document.querySelector('[name=\"radio.type\"]').value = 'hpsdr-p1'; drawRoutes(); inlineWarn()"); await pause(300); } },
  // a setting looked for by a piece of its name, then the one it led to (an advanced one, on another tab)
  'set-find': { views: MAIN, ready: "document.querySelector('#set-found:not([hidden]) [role=option]')", wait: 300,
    run: async (p) => { await settings('station')(p); await p.eval("{ const i = document.querySelector('#set-find'); i.focus(); i.value = 'addr'; i.dispatchEvent(new Event('input')); }"); } },
  'set-found': { views: MAIN, ready: "document.querySelector('.sf-lit')", wait: 300,
    run: async (p) => { await settings('station')(p); await p.eval("{ const i = document.querySelector('#set-find'); i.focus(); i.value = 'upload cap'; i.dispatchEvent(new Event('input')); document.querySelector('#set-found [role=option]').click(); }"); } },
  'set-spots-mock': { views: MAIN, full: true, run: settings('spots') },
  'set-visitors': { views: MAIN, full: true, run: settings('visitors') },
  'set-system': { views: MAIN, full: true, run: settings('system') },
  // a setting changed: the bar over every page, then the list of what is saved
  unsaved: { views: MAIN, run: async (p) => { await settings('station')(p); await change(p); } },
  saving: { views: MAIN, run: async (p) => { await settings('station')(p); await change(p); await p.eval("document.querySelector('#settings .actions .primary').click()"); await pause(500); } },
  // a band's conditions, out of its row in the ladder
  conditions: { views: MAIN, run: async (p) => { await p.until("document.querySelector('#ladder button[data-prop]')"); await p.eval("document.querySelector('#ladder button[data-prop]').click()"); await p.until("document.querySelector('#prop-body svg')", 5000); await pause(300); } },
  log: { views: MAIN, run: async (p) => { await tab('log')(p); await pause(1200); } },
  // Statistics → Passed on, the messages opened (station.sh's are invented)
  passed: { views: MAIN, ready: "document.querySelectorAll('#igate-msgs-t tr').length > 6", wait: 600,
    run: async (p) => { await tab('stats')(p); await p.until("document.querySelector('#chart-spots svg') && !document.querySelector('#card-igate').hidden"); await p.eval("document.querySelector('#igate-msgs').open = true"); await pause(800); await p.eval("document.querySelector('#card-igate').scrollIntoView()"); } },
  // the station's messages, out of the header; its × closes them (2026-12-28 it did not)
  inbox: { views: MAIN, ready: "document.querySelector('#inbox[open] .ib-msg')", wait: 300,
    run: async (p) => {
      await p.until("document.querySelector('#inbox-note') && !document.querySelector('#inbox-note').hidden");
      await p.eval("document.querySelector('#inbox-note').click()");
      await p.until("document.querySelector('#inbox[open] .ib-msg')");
      await p.eval("document.querySelector('#ib-close').click(); document.querySelector('#ohf-saved').showModal(); document.querySelector('#os-close').click()");
      if (await p.eval("document.querySelectorAll('dialog[open]').length")) throw new Error('a dialog its × does not close');
      await p.eval("document.querySelector('#inbox-note').click()");
    } },
  about: { views: MAIN, run: async (p) => { await p.eval("document.querySelector('#about-open').click()"); await pause(300); } },
  signin: { views: MAIN, viewer: 'lan', run: async (p) => { await p.eval(hold('#signin')); await pause(300); } },
  offline: { views: MAIN, viewer: 'lan', run: async (p) => { await p.eval(`${hold('#offline')} document.querySelector('#offline-why').textContent = 'The Red Pitaya does not answer.'`); await pause(300); } },
  access: { views: MAIN, viewer: 'lan', run: async (p) => { await p.eval(`${hold('#access')} document.querySelector('#access-head').textContent = 'Every place is taken'; document.querySelector('#access-why').textContent = 'Twenty visitors watch this station now.'`); await pause(300); } },
  wizard: { views: MAIN, run: async (p) => { await settings('station')(p); await p.eval("document.querySelector('#wz-open').click()"); await pause(500); } },
  // the guide's step about the IonoSpotter Panorama: nothing chosen yet, then "share"
  'wizard-share': { views: MAIN, run: async (p) => { await settings('station')(p); await p.eval("pano.d.answer = null; wzOpen(); document.querySelector('input[name=\"wz-src\"][value=\"hpsdr-p1\"]').checked = true; wzAt = WZ_STEPS.indexOf('server'); wzShow()"); await pause(500); } },
  'wizard-shared': { views: MAIN, run: async (p) => { await settings('station')(p); await p.eval("pano.d.answer = null; wzOpen(); document.querySelector('input[name=\"wz-src\"][value=\"hpsdr-p1\"]').checked = true; wzAt = WZ_STEPS.indexOf('server'); document.querySelector('input[name=\"wz-srv\"][value=\"1\"]').click()"); await pause(300); await p.eval("document.querySelector('#wz-srv-note').scrollIntoView({ block: 'end' })"); await pause(300); } },
  // the same question on Status, for a station never asked (station.sh's has said no: taken back here), what goes out opened, and "share" at Save's list
  panorama: { views: [...MAIN, 'low'], ready: "document.querySelectorAll('#ladder tr').length > 4 && document.querySelector('#pano-ask:not([hidden])')", wait: 600,
    run: async (p) => { await p.until('pano.d'); await p.eval('panoTake({ ...pano.d, answer: null, ask: true })'); } },
  'panorama-more': { views: MAIN, ready: "document.querySelector('#pano-ask:not([hidden])')", wait: 300,
    run: async (p) => { await p.until('pano.d'); await p.eval('panoTake({ ...pano.d, answer: null, ask: true }); for (const x of document.querySelectorAll("#pano-ask details")) x.open = true'); } },
  'panorama-save': { views: MAIN, ready: "document.querySelector('#save-sum[open]')", wait: 300,
    run: async (p) => { await p.until('pano.d'); await p.eval('panoShare()'); } },
  'stats-visitor': { views: ['desktop'], viewer: 'lan', full: true, run: tab('stats'), ready: "document.querySelector('#chart-spots svg')", wait: 1500 },
  fastrx: { views: MAIN, path: '/rx.html', wait: 1500 },
  extractors: { views: MAIN, path: '/extractors.html', full: true, wait: 2000 },
  linkmap: { views: ['desktop', 'mobile'], path: '/linkmap.html', wait: 2000 },
  // the IonoSpotter Server's pages (web-server/), their data from fakeserver.mjs
  server: { views: [...MAIN, 'wide', 'low'], viewer: 'server', full: true, ready: "document.querySelector('#qth tbody tr')", wait: 1200 },
  // … filtered to one QTH beside the map: its paths on the map, its numbers in the modes' table
  'server-one': { views: MAIN, viewer: 'server', ready: "document.querySelector('#side li.hi')", wait: 600,
    run: async (p) => { await p.until("document.querySelector('#side li button')"); await p.eval("document.querySelector('#side li[data-st=\"W1TST\"] button').click()"); } },
  // … the azimuthal map: its centre asked for, then around it, then one QTH's paths on it
  'server-az-ask': { views: MAIN, viewer: 'server', ready: "document.querySelector('#az-ask:not([hidden])')", wait: 400,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("document.querySelector('[data-map=\"az\"]').click()"); } },
  'server-az': { views: [...MAIN, 'wide', 'low'], viewer: 'server', store: { skpmap: '{"az":true,"loc":"JN79"}' }, ready: "document.querySelector('#qth tbody tr') && document.querySelector('#azmap canvas')", wait: 1200 },
  'server-az-one': { views: ['desktop'], viewer: 'server', store: { skpmap: '{"az":true,"loc":"FN42"}' }, ready: "document.querySelector('#side li.hi')", wait: 800,
    run: async (p) => { await p.until("document.querySelector('#side li')"); await p.eval("document.querySelector('#side li[data-st=\"DL0TST\"] button').click()"); } },
  // … its first look, the logo's card, About, the phone's More
  'server-hello': { views: MAIN, viewer: 'server', store: { skphello: null }, ready: "document.querySelector('#hello[open]')", wait: 500 },
  // before any data: who is watching
  'server-signin': { views: [...MAIN, 'low'], viewer: 'server', run: async (p) => { await p.eval(hold('#signin')); await pause(300); } },
  'server-brand': { views: MAIN, viewer: 'server', ready: "document.querySelector('#brand-card[open]')", wait: 400,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("document.querySelector('#brand').click()"); } },
  'server-about': { views: MAIN, viewer: 'server', ready: "document.querySelector('#about[open]')", wait: 400,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("document.querySelector('#about-open').click()"); } },
  // who is connected now (telnet N, OPs N in the top bar)
  'server-who': { views: MAIN, viewer: 'server', ready: "document.querySelector('#who[open] li')", wait: 400,
    run: async (p) => { await p.until("document.querySelector('#srv-strip [data-who]')"); await p.eval("document.querySelector('#srv-strip [data-who=\"ops\"]').click()"); } },
  'server-tour': { views: MAIN, viewer: 'server', ready: "document.querySelector('.tour:not([hidden])')", wait: 700,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("document.querySelector('#tour-open').click(); document.querySelector('.tour-next').click(); document.querySelector('.tour-next').click(); document.querySelector('.tour-next').click()"); } },
  // … a station's own pages in the server's frame, the message where one cannot be shown, its bands and decoders
  'server-st': { views: [...MAIN, 'low'], viewer: 'server', path: '/#st/OK1TST/status', ready: "document.querySelector('.st-frame.on')?.contentDocument.querySelectorAll('#ladder tr').length > 4", wait: 1500 },
  'server-st-stats': { views: MAIN, viewer: 'server', path: '/#st/OK1TST/stats', ready: "document.querySelector('.st-frame.on')?.contentDocument.querySelector('#chart-spots svg')", wait: 1500 },
  'server-st-wf': { views: MAIN, viewer: 'server', path: '/#st/OK1TST/waterfall', ready: "document.querySelector('.st-frame.on')", wait: 4000 },
  'server-st-time': { views: [...MAIN, 'low'], viewer: 'server', path: '/#st/OK1TST/time', ready: "document.querySelector('.st-frame.on')?.contentDocument.querySelectorAll('#time-hist svg').length > 5", wait: 1200,
    run: async (p) => {
      const st = "document.querySelector('.st-frame.on')?.contentDocument";
      await p.until(`${st}?.querySelector('#time-now tbody tr')`, 15000);
      await p.eval(`document.querySelector('.st-frame').contentWindow.eval(${JSON.stringify(`window.TIME_MS = true; ${TIME_READ}`)})`);
      await p.eval(`${st}.querySelector('#time-range [data-h="24"]').click()`); await pause(1500); } },
  'server-st-notime': { views: ['desktop'], viewer: 'server', path: '/#st/DL0TST/time', ready: "document.querySelector('#st-msg [data-home]')", wait: 400 },
  'server-st-no': { views: MAIN, viewer: 'server', path: '/#st/W1TST/stats', ready: "document.querySelector('#st-msg [data-home]')", wait: 400 },
  'server-info': { views: MAIN, viewer: 'server', ready: "document.querySelector('#st-dlg[open]')", wait: 400,
    run: async (p) => { await p.until("document.querySelector('#qth tbody tr')"); await p.eval("document.querySelector('#qth button[data-info=\"OK1TST\"]').click()"); } },
  compare: { views: MAIN, viewer: 'server', full: true, path: '/#compare?st=OK1TST,DL0TST,G0TST&hours=168', ready: "document.querySelector('#cmp-out svg')", wait: 800 },
  // … its SNR by direction, in the window
  'compare-dir': { views: MAIN, viewer: 'server', path: '/#compare?st=OK1TST,DL0TST,G0TST&hours=168', ready: "document.querySelector('#cmp-dir svg')", wait: 600,
    run: async (p) => { await p.until("document.querySelector('#cmp-dir svg')"); await p.eval("document.querySelector('#cmp-dir').scrollIntoView()"); } },
  admin: { views: MAIN, viewer: 'server', full: true, path: '/admin.html', ready: "document.querySelector('#adm-st td')", wait: 500 },
};
// the browser as someone who has been here before: no first-visit tips, the picture folded
export const STORE = { skbanner: 'folded', skhints: 'eye,spk,age', skwhat: '1', skwfhint: '1', skadv: '0', skphello: '1' };
