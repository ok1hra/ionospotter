# web/ohf — open-hf-2800's receiver in the browser, from WIFILT

Copies (not a submodule) of WIFILT's browser modules, used unchanged by the
OHF palette (`web/ohf-palette.js`, the waterfall and Fast RX) to decode the
sound heard in the browser itself (HERE, Dan 2026-12-11: "wifilt portovanou
do js do prohlížeče"), and by the `ohf-js` gate, which runs them against the
station's C port (`src/ohf/`, which follows them function for function) on
the same stream. STATION in the palette is the station's own
`ionospotter-ohfd` through `/api/ohf`.

| file         | what                                                          |
|--------------|---------------------------------------------------------------|
| ohf-core.js  | `OhfCore`: QC-LDPC + IR-HARQ graphs, constellations, interleaver, preambles, CRCs, the 18-byte burst header, the DSP kit |
| ohf-phy.js   | `OhfPhy`: the transmitter (loaded by the worker; IonoSpotter never transmits) |
| ohf-demod.js | `OhfDemod`: the burst detector (wide + four 500 Hz slots), acquisition, equaliser, HARQ decoder |
| ohf-modem.js | `OhfModem`: the receiver behind one API — library and Web Worker script |
| ohf-rx.js    | `OhfRx`: the page's side — the receiver in its own worker, the audio batched (200 ms) |
| ohf-l2.js    | `OhfL2`: L2 Wire v2 frames, addresses, CBOR, compression (the palette reads a payload's kind and size; the text only for the manager) |
| ohf-zlib.js  | `OhfZlib`: inflate/deflate for ohf-l2.js |
| ohf-files.js | `OhfFiles`: the file stream's header (kept for completeness; the station puts the files together) |

- Upstream of the port: https://github.com/ok1hra/wifilt, `data/` (© 2026 RemoteQTH.com)
- Pinned commit: dee586d6748d8afb1ea3b2fbb65010c160ce30ff (2026-12-11) — its
  OHF port follows open-hf-2800 commit 5ae4fb74898c8bf1ef182fb4c71feef60c900533,
  the same pin as `src/ohf/` (`OHF_UPSTREAM_COMMIT`)
- sha256:
  ohf-core.js `9ab9c368b4555c70b4c991e1d8dd1891ce363c949d2a09ac35e756c0f0c25c89`,
  ohf-phy.js `d78c100156474c323746a73cc65dc5742b98755b0756e1d5ffeb7fc9a4c08558`,
  ohf-demod.js `33ad5e7f9e6c4fa855256275109e9c1922d9957634adebf3271009fdd6a0098f`,
  ohf-modem.js `d9060fc7f06eda055535abaed50701bb7df4e674795a0cf7c468d4377149dc18`,
  ohf-rx.js `7c9bf8ec573a9a8fc58fab0dde113297d5bf556d66ba68803b433db8c2c1fa08`,
  ohf-l2.js `1e9e29cbf6a84d782f41a9af6729d640480e6d54d41525b17a346bf45ea6b08d`,
  ohf-zlib.js `c18d6027352d087c7bbdb2c5611384ef93b24d2687c1060edb1c8136f8988fa2`,
  ohf-files.js `a8864f3f09197c779159bf01f231c9e184feb5617b70b5f4a58446575a4905d0`
- License: WIFILT's port GPL-3.0-or-later (as this project); open-hf-2800
  itself (Jason Milldrum NT7S) MIT — `LICENSE-open-hf-2800` here.

Do not edit it here: a fix goes to WIFILT first and is copied back (as
`web/jtty/`, `web/rtty/`); a change that alters a decode must reach
`src/ohf/` too, or `ohf-js` fails. The palette — the dial, HERE/STATION, the
waterfall's stamps, the audio fed to the receiver — is IonoSpotter's own, in
`web/ohf-palette.js`.
