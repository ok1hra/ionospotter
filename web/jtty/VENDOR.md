# web/jtty — the JTTY receiver and receive log from WIFILT

Copies (not a submodule) of WIFILT's browser modules, used unchanged by
the JTTY palette (`web/jtty-palette.js`, the waterfall and Fast RX). The
palette shows what the station decodes on a dial (STATION: the server's
`ionospotter-jttyd`, WSJT-X's own receiver — `vendor/wsjtx-jtty` — through
`/api/jtty`) or decodes the sound heard in the browser itself (HERE, since
2026-12-08, Dan: "JTTY dekódování v prohlížeči pro waterfall i fastrx"):
WIFILT's JavaScript port of the same receiver, at the same WSJT-X pin, in a
Web Worker, on 8 kHz USB audio — the waterfall's audio packets, or Fast
RX's IQ made into USB audio by `RxDsp.feed` (`rx-dsp.js`, from `rx.js`).

| file           | what                                                        |
|----------------|-------------------------------------------------------------|
| jtty-rxlog.js  | `JttyRxLog`: the message store (by id, updated in place) and the view (lines, tokens, growing/expired marks) |
| jtty-rx.js     | `JttyRx`: the page's side — the receiver in its own Web Worker, the audio batched (200 ms), its message updates back |
| jtty-modem.js  | `JttyModem`: the receiver (sync search, 4-GFSK demod, TBCC list decoder, CRC-12, message assembly) — library and worker script; 8 kHz input, WSJT-X's constants rescaled from 12 kHz |
| jtty-codec.js  | `JttyCodec`: the 34-bit frame payload ↔ text (loaded by the worker) |

- Upstream: https://github.com/ok1hra/wifilt, `data/` (© 2026 RemoteQTH.com)
- Pinned commit: c5239a9e9c52f6982faf5ea3eb38f095439e2d3f (2026-12-24) —
  WIFILT's JTTY receiver follows WSJT-X v3.3.0-beta14 70cbf732, the
  same pin as `vendor/wsjtx-jtty` (its codec v3.3.0-beta5, unchanged since)
- sha256: jtty-rxlog.js `d1144e1bc161a0ce5e51a0ec3b232b585dee5b846ba6e808fdf9be3aff4cea18`,
  jtty-rx.js `4fe4f4c4007863d9e847a29147369f11beafcbcaa6d110d153c2a6d29cda81fe`,
  jtty-modem.js `edbaba64f9f0409a7d979f2813d868bba314760b8e15875300e146d5a1f022f6`,
  jtty-codec.js `b57af7312a6a491028adbb6c2d22eef4d713f7bcbd8df3b886b2e13e9535e500`
- License: GPL-3.0-or-later, the same as this project.

Do not edit it here: a fix goes to WIFILT first and is copied back (as
`web/rtty/`, `web/js8/`). The palette — polling, the dial, the
waterfall's stamps, the audio fed to the receiver — is IonoSpotter's own, in
`web/jtty-palette.js`.
