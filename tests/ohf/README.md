# The `ohf` gate's inputs

`src/ohf/` is open-hf-2800's PHY (Jason Milldrum NT7S, MIT,
https://github.com/NT7S/open-hf-2800) ported to C from WIFILT's JavaScript port
(ok1hra/wifilt `data/ohf-{core,phy,demod,modem}.js`, commit **dee586d**), which
follows upstream at commit **5ae4fb7** (5ae4fb74898c8bf1ef182fb4c71feef60c900533).

- `vectors.txt`, `cap-*.s16` — converted once by `convert.py` from WIFILT's
  `tools/fixtures/ohf/`:
  - `golden_l1_l2_v2.json`, `golden_l1_v2_vectors.json` — upstream's own golden
    vectors (L1 parts: LDPC, IR-HARQ RVs, interleavers, filler, preambles, L1
    headers, every gear's burst baseband sha256, the beacons);
  - `ohf-extra.json` — what WIFILT exported from the pinned upstream with numpy:
    the APSK constellations, LDPC decodes of noisy LLRs, 16-APSK demapper LLRs,
    and five over-the-air-style RX captures (16 kHz PCM16, `cap-*.s16`, little
    endian: G4, G2, N1, G1 and a beacon).
  `python3 convert.py WIFILT/tools/fixtures/ohf tests/ohf` writes them again.
- `ohf-js.js`, the `ohf-js` gate: runs WIFILT's JS Receiver — the browser's own
  copy in `web/ohf/` (dee586d, unchanged, `web/ohf/VENDOR.md`) — on the 12 kHz
  stream the C gate writes (`ionospotter-ohf-test DIR --emit OUT`) and wants the
  C's bursts.

What `ionospotter-ohf-test` checks: the vectors and captures above; the receiver
checks of WIFILT's `tools/ohf-demod-test.js` (loopback of every gear at 16 kHz at
its SNR, CFO 17.5 Hz, the same xorshift noise; IR-HARQ: rv0 at 10.5 dB fails, rv1
combined decodes); and the streaming Receiver at 12 kHz — every gear G0–G7,
N1–N3 and two beacons in one continuous stream, wide carrier and the four narrow
slots, AWGN, CFOs of ±2–7 Hz, random gaps (any start phase), 100-ms chunks.
`--bench SECONDS` = the Receiver's CPU on noise at 12 kHz.
