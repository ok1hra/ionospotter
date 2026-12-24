# web/cwformer — CWformer's web receiver and ONNX Runtime Web

A copy (not a submodule) of Harris Butler's (parsimo2010) CWformer field v5
web receiver and the ONNX Runtime Web build it runs on, used unchanged by
the CW palette's second decoder (column F beside DeepCW; `web/cw-palette.js`,
`web/cw/cwformer-worker.js`). Dan, 2026-12-24: "implementuj nový CW dekodér
CWformer do webové paletky vedle DeepCW".

The one library of the page (docs/WEB.md "Rules"): CWformer is a 12-block
Conformer (d 256, ~20 M weights); ported to plain JavaScript as DeepCW was,
it would need ~0.6 s for a second of audio on a Ryzen 9 9955HX and over a
second on an ordinary laptop. ONNX Runtime's WebAssembly reads it in
0.15–0.25 s (one thread). Dan chose the copy of both over a port of our own
(2026-12-24).

| file | what | sha256 |
|------|------|--------|
| int8.onnx | the field v5 acoustic model, 72 projections int8 (34.4 MB) | `fc96173577699aa58a8a4e281f6bee64e079fb223b458b019f28488d6fa06322` |
| initial.bin | its streaming state after the 160 ms quiet lead-in (float32) | `be1d1b2e30f73f48f10ef776c8eb9dda30604f19de23a69c47dba6500301c51c` |
| receiver.json | the state tensors' shapes and the CTC tokens | `16ee91711bc3ced18981f6e245009cea1901b1ac5031983e70ac6f7d4f7d9be5` |
| receiver.mjs | upstream's streaming receiver (`Receiver`: 1392-sample windows every 960, greedy CTC) | `f377182624a1ccde24f406831106f5fa399b66ab4c41c89a88ab335af3d3d2ae` |
| LICENSE | CWformer's MIT licence | `738e65f4bf38b8b2a51fc183bb3379f90e3224edf841494c97772e2a25726b48` |
| vendor/ort.wasm.min.mjs | onnxruntime-web 1.31.1, `dist/` | `c21d9c326d453a4a61398270c804d5979e118540597cb0c07f7b3d64e6098234` |
| vendor/ort-wasm-simd-threaded.mjs | onnxruntime-web 1.31.1, `dist/` | `30ed0b5cd1182ede931fea448afb567d4dc705ec957af09f108a2be5f770dac3` |
| vendor/ort-wasm-simd-threaded.wasm | onnxruntime-web 1.31.1, `dist/` (14.8 MB) | `4b884c203b0fa48d057be3332c65513ff85aa3c5bddd6946acc0fab7ecda001d` |
| vendor/LICENSE | ONNX Runtime's MIT licence (Microsoft) | `2f07c72751aed99790b8a4869cf2311df85a860b22ded05fa22803587a48922c` |
| vendor/ThirdPartyNotices | ONNX Runtime's third-party notices | `143764b952fdb1a7c69ce653bfba74a7744d6a8a573bfb73e235fba356c83de3` |

- Upstream: https://github.com/parsimo2010/CWformer, `web/` (its Pages
  site, https://parsimo2010.github.io/CWformer/), release v0.5.0 "streaming
  field receiver".
- Pinned commit: 69847598b2dd9b40a7a308636c61131979e59842 (2026-12-20).
- The three `vendor/` program files are byte for byte the npm package
  `onnxruntime-web@1.31.1`'s `dist/` (checked 2026-12-24 against
  registry.npmjs.org's tarball), as upstream's `web/vendor/` says.
- Licence: MIT (CWformer, © 2026 parsimo2010; ONNX Runtime, © Microsoft
  Corporation). GPL-3.0's IonoSpotter may carry both.

Do not edit these files here. A change of upstream's receiver goes to
CWformer first and is copied back; a new pin means all of them together
(upstream: "copy the selected int8.onnx, initial.bin and receiver.json
together"), the table above, and the `PIN` in `web/cw/cwformer-worker.js`
(its URLs carry the hashes, so a browser fetches a new model once and never
an old one again). Gate `cwformer-web` checks the table and the PIN against
the files and reads synthetic CW through the worker itself.

What is IonoSpotter's own: the worker (`web/cw/cwformer-worker.js` — the
loading, from the browser's cache, and the messages; the streaming is
upstream's `Receiver`), the palette's column and rows (`web/cw-palette.js`),
and the serving (`web/cwformer.gresource.xml`, a resource of its own that
only the `ionospotter` binary links; `.mjs`, `.wasm`, `.json` and `.onnx`
types and the WebAssembly gzipped in `src/headless/web.c`; the page's CSP
allows WebAssembly, `'wasm-unsafe-eval'`).
