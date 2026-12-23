# Contributing

Thanks for your interest — but please read this before opening anything.

## Pull requests are not accepted

This project does **not** accept pull requests. Every decoder change is
A/B-tested against yesterday's build on the same corpus of recorded off-air
IQ before it ships, on top of the gates that run in `meson test`. A patch
that looks correct in isolation can quietly cost precision on real signals,
and that only shows up in the replay harness. Unsolicited PRs will be closed
without review, regardless of quality.

## What IS welcome: reports

GitHub issues are off on ok1hra/ionospotter. Reports go to Dan, OK1HRA, who
maintains this fork (https://hra.remoteqth.com/ — the page's About links
there); upstream (OK1BR/skimmer-for-linux) is not the place for the fork's
problems.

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

## Why so strict?

The decoder is measured, not argued about: over a hundred gates in
`meson test` — the golden one replays recorded air through the whole engine
and must stay byte-identical — plus benches that push recorded band
segments through the real pipeline many times faster than realtime, so that
a change either improves the numbers on the corpus or does not ship. That
discipline is incompatible with drive-by code contributions — but it is why
the callsign pipeline holds RBN-grade precision. Reports, recordings and
on-air testing are where outside help genuinely moves this project forward.
