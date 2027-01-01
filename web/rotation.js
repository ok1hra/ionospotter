// rotation.js — [rotation] for the page: a set's start as the config writes it
// (rotation.h), what is wrong with the sets as they stand in the form, and the
// RBN Aggregator's "ini rotation" read from its own files (Settings → Bands &
// modes → Band rotation; Dan, 2027-01-01). Nothing here touches the page.
//
// Aggregator.ini (6.x): [ini Files] "Switch Rotations On Weekends", then
// [ini Files - ini N], N = 1…8: ".ini N Active", "Hours", "Minutes",
// "Location" (the SkimSrv .ini CW Skimmer Server is started with) and "Use" =
// UTC, SR+, SR-, SS+ or SS- (the hours and minutes after or before the sun).
// 1–4 are its normal rotation, 5–8 the contests' — on from Saturday 00:00 to
// Monday 00:00 UTC with the weekend switch. Each runs until the next begins.
//
// Copyright (C) 2027 Dan Pech OK1HRA.
// Part of IonoSpotter. GPL-3.0-or-later.
const SkRot = (() => {
  const MAX = 8, OFF_MAX = 720;                       // sets; minutes off the sun (schedule.c)
  const two = (n) => String(n).padStart(2, '0');
  // "0600", "06:00", "sunrise-30", "ss+1h" → {ref: 'utc'|'sr'|'ss', min}; null = does not read
  function start(text) {
    const t = String(text || '').toLowerCase().replace(/\s+/g, '').replace(/[−–]/g, '-');
    const s = /^(sunrise|sunset|sr|ss)(?:([+-])(\d+)(h|m)?)?$/.exec(t);
    if (s) {
      const n = s[3] ? Number(s[3]) * (s[4] === 'h' ? 60 : 1) : 0;
      return n > OFF_MAX ? null : { ref: s[1] === 'sunrise' || s[1] === 'sr' ? 'sr' : 'ss', min: s[2] === '-' ? -n : n };
    }
    const u = /^(\d\d):?(\d\d)$/.exec(t);
    return u && Number(u[1]) < 24 && Number(u[2]) < 60 ? { ref: 'utc', min: Number(u[1]) * 60 + Number(u[2]) } : null;
  }
  const startText = (s) => (s.ref === 'utc' ? `${two(Math.floor(s.min / 60))}${two(s.min % 60)}`
    : `${s.ref === 'sr' ? 'sunrise' : 'sunset'}${s.min ? `${s.min > 0 ? '+' : '-'}${Math.abs(s.min)}` : ''}`);
  const startWords = (s) => (s.ref === 'utc' ? `${two(Math.floor(s.min / 60))}:${two(s.min % 60)} UTC`
    : s.min ? `${Math.abs(s.min)} min ${s.min < 0 ? 'before' : 'after'} ${s.ref === 'sr' ? 'sunrise' : 'sunset'}` : s.ref === 'sr' ? 'sunrise' : 'sunset');
  const goodName = (n) => /^[A-Za-z0-9_-]{1,23}$/.test(n) && n !== 'enabled';

  // What the config would refuse in these sets ({name, start: text, weekend, n: its bands}), in words; [] = nothing
  function wrong(sets, locator) {
    const out = [], by = {};
    for (const s of sets) {
      const at = start(s.start);
      if (!goodName(s.name)) out.push(`"${s.name}": a set's name is letters, digits, - and _, without spaces`);
      else if (by[s.name]) out.push(`two sets are named ${s.name}`);
      by[s.name] = true;
      if (!at) out.push(`${s.name}: its start is a time like 17:00, or minutes off sunrise or sunset (at most ${OFF_MAX})`);
      else if (at.ref !== 'utc' && !locator) out.push(`${s.name}: sunrise and sunset need Station → Locator`);
      if (!s.n) out.push(`${s.name}: no band is received in it`);
      const twin = at && sets.slice(0, sets.indexOf(s)).find((o) => { const x = start(o.start); return x && !!o.weekend === !!s.weekend && x.ref === at.ref && x.min === at.min; });
      if (twin) out.push(`${twin.name} and ${s.name} start at the same time`);
    }
    if (sets.length && sets.every((s) => s.weekend)) out.push('every set is for the weekend: one for Monday to Friday is missing');
    return out;
  }

  // ---- the Aggregator's files ----
  function groups(text) {
    const g = {};
    let cur = null;
    for (const raw of String(text).replace(/^\uFEFF/, '').split(/\r?\n/)) {
      const l = raw.trim(), h = /^\[(.*)\]$/.exec(l), i = l.indexOf('=');
      if (h) cur = g[h[1].trim().toLowerCase()] = g[h[1].trim().toLowerCase()] || {};
      else if (cur && i > 0) cur[l.slice(0, i).trim().toLowerCase()] = l.slice(i + 1).trim();
    }
    return g;
  }
  const yes = (v) => /^(true|yes|-?1)$/i.test(v || '');
  const base = (p) => String(p || '').split(/[\\/]/).pop();
  // → {weekend: the switch, ini: [{n, contest, start: text, file: its name, path}]} of the entries switched on; null = no Aggregator.ini
  function aggregator(text) {
    const g = groups(text);
    if (!g['ini files'] && !Object.keys(g).some((k) => /^ini files - ini \d$/.test(k))) return null;
    const ini = [];
    for (let n = 1; n <= MAX; n++) {
      const e = g[`ini files - ini ${n}`] || {}, v = (k) => e[`.ini ${n} ${k}`] || '';
      if (!yes(v('active'))) continue;
      const min = (Number(v('hours')) || 0) * 60 + (Number(v('minutes')) || 0), u = /^(sr|ss)\s*([+-])/i.exec(v('use'));
      const s = u ? { ref: u[1].toLowerCase(), min: (u[2] === '-' ? -1 : 1) * Math.min(min, OFF_MAX) } : { ref: 'utc', min: min % 1440 };
      ini.push({ n, contest: n > 4, start: startText(s), file: base(v('location')), path: v('location') });
    }
    return { weekend: yes((g['ini files'] || {})['switch rotations on weekends']), ini };
  }
  // A set's name from its file: "SkimSrv-Day.ini" → Day; nothing left of it (or a number) → set1, contest1
  function nameOf(file, k, contest, taken) {
    let n = base(file).replace(/\.ini$/i, '').replace(/^(cw)?skim(mer|srv)?(srv|server)?/i, '').replace(/[^A-Za-z0-9_-]+/g, '-').replace(/^[-_]+|[-_]+$/g, '').slice(0, 20);
    if (!/[A-Za-z]/.test(n) || !goodName(n)) n = `${contest ? 'contest' : 'set'}${k}`;
    let out = n;
    for (let i = 2; taken.has(out); i++) out = `${n}-${i}`;
    taken.add(out);
    return out;
  }
  // What of the chosen files is let in beside Aggregator.ini: only the SkimSrv .ini files it names for its active
  // entries. files = [{name, skim: {rate, on} or null = it reads as none}] → {take: [{name, rate, on}], no: [{name, why}]}
  function sift(agg, files) {
    const out = { take: [], no: [] }, named = new Set(agg ? agg.ini.map((e) => e.file.toLowerCase()) : []);
    for (const f of files) {
      const why = !agg ? 'choose Aggregator.ini first, it names the files of its rotation'
        : !named.has(f.name.toLowerCase()) ? 'not a file of the rotation in Aggregator.ini'
          : !f.skim ? 'no Rate in its [Skimmer], not a SkimSrv .ini' : '';
      if (why) out.no.push({ name: f.name, why });
      else out.take.push({ name: f.name, rate: f.skim.rate, on: f.skim.on });
    }
    return out;
  }
  // The sets of the files let in: agg = aggregator()'s answer, skim = [{name: the file's, rate, on: [Hz]}]
  // → {sets: [{name, start, weekend, rate, on, file}], missing: [paths], notes: [words]}
  function plan(agg, skim) {
    const out = { sets: [], missing: [], notes: [] }, taken = new Set(), file = new Map(skim.map((s) => [s.name.toLowerCase(), s]));
    const normal = agg.ini.filter((e) => !e.contest), contest = agg.ini.filter((e) => e.contest);
    let take = normal;
    if (agg.weekend && normal.length) take = [...normal, ...contest];
    else if (!normal.length) take = contest;
    else if (contest.length) out.notes.push('its contest rotation (.ini 5–8) is left out: "Switch Rotations On Weekends" is off there');
    for (const e of take) {
      const s = file.get(e.file.toLowerCase());
      if (!s) { if (!out.missing.includes(e.path || `.ini ${e.n}`)) out.missing.push(e.path || `.ini ${e.n}`); continue; }
      out.sets.push({ name: nameOf(e.file, e.contest ? e.n - 4 : e.n, e.contest, taken), start: e.start,
        weekend: e.contest && take.length > contest.length, rate: s.rate, on: s.on, file: e.file });
    }
    if (!take.length) out.notes.push('no .ini of its rotation is active (Aggregator → .ini Files)');
    return out;
  }
  return { MAX, start, startText, startWords, goodName, wrong, aggregator, sift, plan };
})();

if (typeof module !== 'undefined' && module.exports) module.exports = SkRot;
