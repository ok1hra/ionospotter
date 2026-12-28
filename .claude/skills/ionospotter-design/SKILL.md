---
name: ionospotter-design
description: The design rules of IonoSpotter's web page and the loop every change of its look goes through — read DESIGN.md, change, lint, render on desktop, tablet and phone, look at the pictures, fix, render again. Use BEFORE editing anything in web/ or web-server/ that is seen (CSS, HTML, or a script that draws or writes HTML), when adding a control, table, chart, dialog, palette or page, and when asked to check, review or fix how the page looks (layout, spacing, colours, overflow, a phone or a tablet).
---

# IonoSpotter's page: design, render, look, fix

The rules are `docs/DESIGN.md`, the values `web/tokens.css`. This file is
the order of the work. Do every step; a step that could not be done is said
in the report, never left out in silence.

## 1. Read first

1. `docs/DESIGN.md`, whole, before the first edit of a session.
2. `web/tokens.css`: the names you will use.
3. The part of `docs/WEB.md` about what you change (the low window, Settings,
   the top bar and the waterfall have rules of their own), and
   `docs/WATERFALL.md` for a palette.

Then say in one or two lines what will change and which screens it touches.

## 2. Change

- Values only by token: `var(--space-5)`, `SkTheme.c('--ok')`. No token
  fits = the design is off, not the scale. A new token is a decision: it goes
  into `tokens.css` under its heading, with what it is for, and into
  DESIGN.md's table when it opens a new kind.
- Use a component that exists (DESIGN.md, "The components") before writing
  a rule for a new one. Search `app.css` for its class first.
- Symbols: `icons.svg` only, never a character or an emoji for one.
- Every function stays reachable at every size.
- Not yours to restyle: `web/rtty/`, `ionotty/`, `jtty/`, `ohf/`, `js8/`,
  `cw/`, `cwformer/`, `neteq/`, `drtty/` are other projects' files, kept
  byte for byte. Their look comes from the palettes around them.
- What both headers show is changed in both (`renderStatus` in app.js,
  `drawHead` in web-server/server-app.js). HTML for the manager stays
  between `<!--admin-->` and `<!--/admin-->`.
- A new file of the page: `web/web.gresource.xml` (and
  `web-server/server.gresource.xml` when the server's page takes it).
- A new screen, dialog or palette: its scene in `tools/design/scenes.mjs`.

## 3. Lint

```
node tools/design/lint.mjs
```

Must end with `ok`. `design-ok: why` on a line only for what truly is no
part of the look (a picture's own data colour, the tab's title).

## 4. Render: three sizes, always

```
node tools/design/check.mjs --scenes <the screens touched> --views desktop,tablet,mobile
```

- Scenes: `status visitor stats passed inbox search waterfall palette set-station
  set-receiver set-bands set-decoders set-spots set-visitors set-system log
  about signin offline access wizard wizard-share panorama fastrx extractors linkmap server server-one
  compare admin`. A change in `tokens.css` or a shared rule of `app.css` = all of them
  (no `--scenes`).
- Status, the server's page and anything about their columns: also `--views wide,low`.
- It needs `builddir/ionospotter` built once
  (`nice -n 19 ninja -j4 -C builddir ionospotter ionospotter-dbq`), not after
  each edit: the page is served from `web/`. And a Chromium
  (`chromium-headless-shell`, or `CHROMIUM=/path`).
- It starts its own mock station and stops it. Never point it at, stop or
  restart a running IonoSpotter. `--data http://127.0.0.1:8074 --snap
  <a scratch directory>` only reads a running station's public data for full
  tables; the snapshot never goes into git.
- One check at a time, and never beside a build: on 2026-12-26 three at once
  cost the live station on the same PC blocks on 10 and 15 m. Many screens =
  several calls one after another (`--scenes`), each about a minute.

Every `fail` is fixed. A `warn` is looked at and either fixed or left with a
reason.

## 5. Look

Open the PNGs it wrote (`builddir/design/<scene>-<view>.png`) with the Read
tool: **each touched screen in each of the three sizes**. The audit measures
boxes; these it cannot see:

- Is the most important thing first and the largest? Does the order hold?
- Does a heading belong to what stands under it (closer to it than to what
  is above)?
- Do columns line up: heads over their values, numbers right, words left?
- An empty half, a lone button on its own line, a table cut at its edge, a
  legend over a plot, a label broken in the middle of a word?
- Is something missing that was there before? (Compare with the picture
  from before the change, or the running page.)
- On the phone: is what the screen is for in the first window, or only its
  controls?

Write down what you saw for each picture, also "nothing".

## 6. Fix, and again from 3

Until the lint is `ok`, the check has no `fail` and the eye finds nothing.
A thing the eye found and the audit could have measured becomes a rule in
`tools/design/audit.js`. Look at the picture again after the fix: a fix that
was not rendered is not done.

## 7. Before the commit

- `node tools/design/check.mjs` on every scene, and `lint.mjs`.
- The behaviour, not only the look: click through what you changed on the
  mock (`tools/design/station.sh` + `server.mjs`), and the gates
  `design-lint`, `headless-mock`, `server-page`, `link-js` (`meson test -C
  builddir <name>`, one at a time).
- MANUAL.md: a section or a picture that shows the change; WEB.md: a rule,
  an id or a file that changed.

The report says: what changed, the screens and sizes looked at, what was
found and fixed, what is left.
