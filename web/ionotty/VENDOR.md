# web/ionotty — IonoTTY's RTTY decoders A and B, ported to JavaScript

`rtty-dec.js` is a port of two C files of OK2ZAW's IonoTTY, the Windows
RTTY decoder that stands in for MMTTY:

| C file            | here                       | what                                         |
|-------------------|----------------------------|----------------------------------------------|
| `core/rtty_dec.c` | `Decoder`                  | the decoder: pair finder, tones, ATC or ML slicer, soft frame sync, Bayes timing, squelch |
| `core/front.c`    | `Front`                    | audio → complex baseband at the pair's centre |
| `win/main.c`      | `PRESETS`, `create()`      | the parameters of its decoders A and B (MMTTY mode) |

- Upstream: https://github.com/ok2zaw/IonoTTY
- Pinned commit: c5d6a1c9e09ea9b39ee25a17ece9038b575cdda4 (2026-12-11)
- License: GPL-3.0-or-later, the same as this project. `rtty_dec.c` is
  itself a port of this project's `src/engine/decode_rtty.c`; what IonoTTY
  added — the tuned mode, the soft frame sync with its flywheel, the ML
  slicer, the Bayes timing, the squelch on the bits' certainty — is Jan
  OK2ZAW's.

The port is step for step: the C file's `float` arrays are `Float32Array`,
its float arithmetic goes through `Math.fround`. On synthetic RTTY at +10,
−3, −6 and −9 dB and in fading it gives the C build's characters and their
confidence byte for byte (checked 2026-12-11 against `rtty_dec.c` and
`front.c` compiled with gcc, both decoders; the gate `rtty-merge` keeps
the C build's characters at +10, −3 and −6 dB,
`tests/rtty-merge/ionotty-c.txt`). What the port adds: each
character's `t`, the audio sample its start bit began at — the clock the
palette's other decoders count, so the merge (`web/rtty-merge.js`) can line
them up.

A fix to the decoding goes to IonoTTY first and is ported back with a new
pin; what is IonoSpotter's own — the audio source, the merge — lives
outside this directory.
