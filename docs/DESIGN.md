# The design of IonoSpotter's web page

How the page looks and why, and how a change of its look is made and
checked. It holds for every page of the project: the station's (`web/`),
Fast RX (`rx.html`), the extractors' comparison (`extractors.html`), the
map in a frame (`linkmap.html`) and the IonoSpotter Panorama's
(`web-server/`). How the page is built is [WEB.md](WEB.md).

**Read this before any change to a stylesheet, to the page's HTML or to
what a script draws. After it: lint, render, look, fix, again** ("The
workflow"). The skill `ionospotter-design`
(`.claude/skills/ionospotter-design/SKILL.md`) is that procedure for
Claude Code.

## The system: Carbon, theme Gray 100

Chosen 2026-12-26 out of four (Dan: "vyber nejvhodnější podle zaměření
produktu, cílových uživatelů a technologického stacku").

| | what it is made for | here |
|---|---|---|
| Apple HIG | an app on Apple's devices: few things at once, the system's own controls and font | the page is neither; its fonts may not be shipped |
| Material 3 | a consumer app, touch first: large shapes, colour from the user's wallpaper, elevation | the canonical layouts fit, the density does not: its table row is 52 px, the DX cluster's 24 |
| Fluent 2 | an app beside Office on Windows, built in React | the tokens fit, the components are a library the page cannot take |
| **Carbon** | **a professional's tool: data read for hours** | **the choice** |

- **The product**: live tables, charts and a waterfall, all at once.
  Carbon is the one with a data table in five densities, chart colours and
  a "productive" type set (14 px body) as a part of the system.
- **The users**: radio operators, technical, at night, for hours. Gray 100
  is a dark theme whose inks are made for its grounds (4.5 : 1 and more); the waterfall and the map stay the brightest things on it.
- **The stack**: plain HTML, CSS and JS, no library, no build step,
  offline (WEB.md, "Rules"). Carbon's values are plain numbers; its fonts
  (IBM Plex, OFL) and icons (Apache-2.0) may be built in.

Taken from the others, because Carbon says little about them: Material's
*supporting pane* (the map beside the bands and the cluster), *list and
detail* (Settings) and *rail → bottom bar*; Apple's rule that a small
window has the same functions as a large one, only arranged otherwise;
Fluent's 40–44-px target under a finger.

What was read: the four systems' pages on layout and spacing as far as they
open without a browser (Apple's as JSON, Material's through Android's
documentation of the same layouts), and Carbon's values from its packages
(`@carbon/themes` 11.88, `layout` 11.65, `type` 11.73, `colors` 11.64), not
from memory.

**One theme, dark.** A light one would need every data colour chosen anew
(the bands, the modes, the ramps); nothing in the page reads
`prefers-color-scheme`.

## The tokens

`web/tokens.css` is the only place where a colour, a size, a space, a
radius, a shadow or a layer number is written. A script that draws asks for
them by name: `SkTheme.c('--ok')`, `SkTheme.a('--ok', .3)`,
`SkTheme.font(12, true)` (`web/theme.js`). `node tools/design/lint.mjs`
finds what does not; a line that must differ carries `design-ok: why` in a
comment.

| | tokens | values |
|---|---|---|
| Type | `--type-label-*` `body` `lead` `title` `figure` | 12/16 · 14/20 (18 in a row) · 16/22 · 20/28 · 28/36 |
| | `--weight-regular`, `--weight-strong` | 400, 600; no other |
| | `--font-sans`, `--font-mono` | IBM Plex Sans Condensed; Plex Mono for the log, code and decoded text |
| Space | `--space-1` … `--space-10` | 2 4 8 12 16 24 32 40 48 64 |
| Size | `--ctl` · `--ctl-dense` · `--row` | 32 · 24 · 24; **40 each under a finger** (`pointer: coarse`) |
| Shape | `--radius-mark` · `-tag` · `-round` | 2 · 24 · 50 %; everything else is square |
| Elevation | `--layer-1` … `-3`; `--shadow-menu`, `-float` | higher = lighter; a shadow only under what floats |
| Motion | `--motion-fast`, `--motion-moderate` | 110, 150 ms; none with `prefers-reduced-motion` |
| Layers | `--z-shell` `float` `menu` `veil` `tour` | 10 20 30 40 1000 |

### What a colour means

**Blue acts, green receives, yellow asks, red is lost.** A colour that says
something else is a data colour.

- `--accent*`: what can be pressed, what is selected. One filled blue
  button a view: the step that finishes it (Save and restart, search).
- `--ok`: receiving, connected, no loss. `--warn`: changed and not saved, a
  filter that hides something, a value to look at. `--bad`: lost, failed,
  offline. Never the colour alone: a word or a shape says it too.
- **A mode has one colour everywhere** (`--cw`, `--rtty`, `--ft8` …: the
  ladder, the charts, the palettes' heads, the waterfall's buttons), **a band another** (`--band-…`,
  `SkMap.bandColor`: the map, the ladder, Statistics, the search), the board's inputs a third (`--in1` blue, `--in2`
  orange, their combination `--phase` yellow).
- These are steps of Carbon's ramps, picked by calculation, not by eye:
  neighbours in a stack at least ΔE 8 apart (OKLab × 100) for the common
  colour blindnesses and about 15 for the rest, each ≥ 4.5 : 1 on a tile.
  A new mode or band goes through the same check before it gets a colour.
- Exceptions, left as data: the waterfall's own palettes (`PIC_FLOOR` in
  waterfall.js), the phase wheel, VOACAP's ramp (`--ramp-voacap`).

### Symbols

Only from `web/icons.svg` (`<svg class="ico"><use href="icons.svg#i-…"/>`,
`SkTheme.icon('…')` in a script), 16 px, 20 in the rail. A character the
built-in font does not have (✉ ⚙ ▾ ● 🔊 …) is drawn from whatever font the
visitor has, or as a box: the lint fails on it. In a long table's every row a symbol is a mask, `SkTheme.mark('…')` (one
element; an `<svg><use>` is eight, and the DX cluster has two thousand
rows). Arrows (→ ↗ ←) are in Plex
and may stand in a text. A new icon comes from Carbon's set, unchanged but
for its colour. A button with an icon alone has an `aria-label` and a
`title`.

## The layout

Breakpoints are Carbon's (`--bp-*`): **672, 1056, 1312, 1584**. No other
width in a media query.

| window | the shell | Status | Settings | charts |
|---|---|---|---|---|
| < 672, a phone | top bar in two lines, the pages along the bottom, the rest under *More* | one column: map, numbers, bands, cluster | the parts in a row that scrolls | one column |
| 672–1055, a tablet | top bar, rail at the left | one column | as above | one column |
| ≥ 1056, a desktop | the same | the map stays beside the bands and the cluster, its width dragged | the parts a list at the left | pairs |
| ≥ 1312 and low | rail by icons, the bar folded | three columns, each scrolling on its own (WEB.md, "A low, wide window") | | |

- **The order is the order of importance**, top left first: what the
  station hears now, then how it does, then what can be set.
- The rail and the top bar are the same on every page and never scroll.
  The page's own controls stand over what they change.
- Every function is reachable at every size. A narrow window moves a
  control or lets its row scroll; it never drops it.
- The page itself never scrolls sideways. A wide table does, in its
  `.wrap`.
- Text lines at most ~80 characters (notes `max-width`).
- Tiles in a row start at the same height and end where they end.

## The components

| | rule |
|---|---|
| **Tile** (`fieldset`, `.chart-card`, `.card`) | `--layer-1`, padding `--space-5`, no border, no radius; between tiles `--space-5` |
| **Heading** | `--type-lead` strong; what explains it beside it in `--type-label`, `--text-2` (`.mut`) |
| **Button** | `.small` = `--layer-2`; `.primary` = `--accent-fill`, one a view; a switch of one choice = `.seg`, the chosen one filled; several at once (the map's layers) = lit and underlined |
| **Field** | `--layer-2` on a tile, a line under it, its label over it in `--type-label`, its note under it; an error red with the reason under it |
| **Tick** | the page's own box, 16 px in a 24-px target; the words beside it are the label |
| **Data table** (`.grid`) | head `--layer-2`, label size strong; rows `--row` (live) or 32; a line between rows; **numbers right, words left, the head as its column**; `tabular-nums` |
| **The best of a table** (`.ts-best`, `.ts-tag`) | the row on `--accent-soft` with a blue edge, and the word *best* by its name: the one the station itself chose, not one that was picked (`--selected`) |
| **The one clock** (`.ts-dial`, `.ts-sure`; time-dial.js) | Time signals' studio clock, lamps on `--well`, drawn on a canvas, its time in the page as a text too; `--ok` while it is measured, `--warn` while it goes on without a station, else `--text`, the words beside it say the same; how sure it is in `--type-figure` strong beside the date. Its tape's hand glides a second long: a clock's hand, not a transition; it steps with `prefers-reduced-motion` |
| **Tag** (`.fchip`, `.lg-tag`, `.rec`) | `--radius-tag`; yellow while it says that something is hidden; its × removes it. *recommended* (`.rec`): dark on solid `--ok`, since it stands on a chosen row too |
| **Menu, tip** | `--layer-2`, `--shadow-menu`, `--z-menu` |
| **Palette** (`.rtty-pal`, `.ft8-pal`) | one frame for all: a head with the mode in its colour, its tools, gear and close; `--z-float` |
| **Dialog** (`dialog.about`) | title `--type-title`, close at the corner, the finishing step bottom right; a phone gives it the whole width |
| **Card over the page** (sign-in, offline, no seat) | one card on `--veil`, the page's picture behind it |
| **Chart** | `Charts` (charts.js): one frame, grid `--grid`, ticks `--tick`; the legend over it, a caption over the plot, never on it |

States: hover = `--hover` over the ground; focus = a 2-px `--focus`
outline, inside the control where its edge is cut; selected =
`--selected` and a blue edge; disabled = half opacity, never hidden
without a word why.

Accessibility: ink on ground ≥ 4.5 : 1 (3 : 1 from 24 px up), a target ≥
24 px with a mouse and 40 with a finger, everything by keyboard, meaning
never by colour alone. The check measures the first two.

Do not: a new shade "just here"; a border around a tile; a round corner on
a box; centred body text; an ALL-CAPS label (a mode's or a button's own
name aside); a second filled button; an emoji.

## The workflow

```
1  read      this file; the tokens; the part of WEB.md it touches
2  change    web/*.css, *.html, *.js (web-server/ for the server's page)
3  lint      node tools/design/lint.mjs
4  render    node tools/design/check.mjs --scenes status --views desktop,tablet,mobile
5  look      open the pictures it names, each of the three sizes
6  fix       what the check or the eye found, and back to 3
7  all       node tools/design/check.mjs            every screen, before a commit
```

- **lint.mjs** (node alone; gate `design-lint`): a colour, type size,
  space, radius, shadow, layer or breakpoint outside the tokens; a token or
  an icon that does not exist; a character the built-in font lacks; a part
  of the page under its scripts (2026-12-28: the inbox stood there, so
  app.js never found its × and it could not be closed); a universal sibling
  rule, `x ~ *` (2026-12-29: `legend ~ *` cost every drawing of Statistics
  2.5 s, its heat map has 23 000 cells beside each other).
- **check.mjs** (node and a headless Chromium; needs a built
  `builddir/ionospotter` once, not after each edit): starts a mock station
  (`station.sh`, no radio, no network, its own directory), serves `web/`
  over it (`server.mjs`), brings every screen of `scenes.mjs` to its state
  and photographs it. The views: desktop 1440 × 900, tablet 820 × 1180,
  mobile 390 × 844, and for Status wide 1920 × 1080 and low 1920 × 440.
  `audit.js` measures each: the page wider than the window, a box out of
  it, a cut text, a table squeezed to nothing, controls over each other,
  a target too small, a page's button too low for its symbol and words,
  a button nobody styled, a contrast too low, a size or
  a space off the scale. `fail` = to fix, exit 1; `warn` = to look at. The
  pictures and the findings: `builddir/design/index.html`,
  `report.json`.
- **The eye is a step, not a formality.** The audit does not see a chaotic
  order, an empty half of a page or a heading far from its text. 2026-12-26
  it let through two tables of Settings that had vanished (that is why
  "squeezed" exists) and heads that did not stand over their columns
  ("head-column"): a thing the eye finds and the audit could have measured
  becomes a rule in `audit.js`.
- **A new screen or dialog** goes into `scenes.mjs`, or nobody checks it.
- `--data http://127.0.0.1:8074 --snap DIR` fills Status and Statistics
  with a running station's public data (GET only, each answer taken once,
  the locator cut to 4 characters): the mock's two stations say little
  about a full table. DIR stays out of git.
- **One check at a time, never beside a build**, on a PC that receives: on
  2026-12-26 three at once fell together with some 11 500 blocks the live
  station's 10 and 15 m let go. The check runs at the lowest priority.
- The server's page has no server behind it here: `fakeserver.mjs` answers
  with invented stations.
- A change that a section or a picture of MANUAL.md shows: that too
  (WEB.md, "Checking the page and its screenshots").
