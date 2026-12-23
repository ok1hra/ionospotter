# Contributing

Thanks for your interest. Issues and pull requests are both welcome on
[ok1hra/ionospotter](https://github.com/ok1hra/ionospotter), the fork Dan,
OK1HRA, maintains; upstream (OK1BR/skimmer-for-linux) is not the place for
the fork's problems.

## Issues: bugs, bad spots, ideas

Bugs go to [the issues](https://github.com/ok1hra/ionospotter/issues).

- **Bad decodes and false spots** — the single most useful report. Say
  which callsign IonoSpotter spotted, what was actually sent, and the mode,
  speed and signal level if you know them.
- **Recorded off-air IQ** (`[record]`) — a segment that decodes badly is
  worth more than any patch: it goes into the replay corpus and every
  future decoder change is measured against it.
- **Bug reports** — with your distro, the `ionospotter` version, the board
  (which Red Pitaya, and whether it runs Pavel Demin's receiver or
  IonoSpotter's own bitstream), and steps to reproduce. The log helps a lot
  (the page's Log tab, or `journalctl --user -u ionospotter` for the
  service).
- **Feature requests** — especially from real operating experience
  (contesting, DXing, digimodes).

## Pull requests

A pull request is reviewed and measured before it is merged:

- C with GLib, built with meson — no other primary language; DSP from the
  in-tree WDSP, not reimplemented.
- `meson test` green. The golden gate replays recorded air through the whole
  engine and must stay byte-identical; a change that means to alter what is
  decoded says so and regenerates the reference (`--update`) in a commit of
  its own, with the reason.
- A decoder or extractor change comes with its numbers on recorded off-air
  IQ (calls, busts, held — the benches in `tools/`), against the build
  before it. A patch that looks correct in isolation can quietly cost
  precision on real signals, and that only shows up in the replay harness.
- GPL-3.0-or-later, as the rest of IonoSpotter.

## Why so strict?

The decoder is measured, not argued about: over a hundred gates in
`meson test` — the golden one replays recorded air through the whole engine
and must stay byte-identical — plus benches that push recorded band
segments through the real pipeline many times faster than realtime, so that
a change either improves the numbers on the corpus or does not ship. That
discipline is why the callsign pipeline holds RBN-grade precision. Reports,
recordings and on-air testing are where outside help moves this project
forward the most.
