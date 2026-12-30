# The `ohf` gate's inputs

`src/ohf/` is open-hf-2800's PHY (Jason Milldrum NT7S, MIT,
https://github.com/NT7S/open-hf-2800) ported to C from WIFILT's JavaScript port
(ok1hra/wifilt `data/ohf-{core,phy,demod,modem}.js`, its commit in
`web/ohf/VENDOR.md`), which follows upstream v0.7.1-beta.2, commit **fe174cd**
(fe174cd9a12f5e241c39877482543a87e2d057dd, `OHF_UPSTREAM_COMMIT`). The
captures and `ohf-extra.json` below were made at the earlier pin 5ae4fb7: the
wire of their gears did not change since.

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
  `golden_l1_l2_v2.json` is v0.7.1-beta.2's: the same vectors plus, since
  v0.6.1, the bursts of the gears N0 N1H N2H N4 N5, since v0.7.0 of G1H,
  and the two Compact Narrow Short-SACKs (`ssack` lines; their fields are
  `native/scripts/export_golden_vectors.py`'s, written into `convert.py`).
- `rx/*.cf32` — upstream's own RX fixtures, copied unchanged from open-hf-2800
  915d574 `native/test_vectors/rx_fixtures/` (complex float32 little endian at
  19.2 kHz, made by its Python transmitter for the Rust receiver's
  `golden_parity.rs`); the checks and tolerances are those of
  `golden_l1_l2_v2.json`'s `rx_fixtures`. sha256:
  beacon_wide `d614b47229da129ef6c22798fffbdce2a5df2e7acfbd768c31659f178999d950`,
  chase_hdr_0 `cb006a47f04e4088e216953e4fea41a36835c7708fdfffe470ca51ab866b6143`,
  chase_hdr_1 `3ba0be919539a708161c342dfee732db7938e496fa7bba6367e8e896b3793a40`,
  g4_harq_rv0 `cb4b884f7a95a4882bab00031195bf6264bf52f29786e4afdc653037188cdd6e`,
  g4_harq_rv1 `6a8af9c20087c4414f5b4ad1379bd43d08b4ab2aded26351c766b23ce9119e41`,
  g4_hostile `7254bb22940100b5ea2b00dbcf1bdce9e8d453603daf0ce6f5ab66d4ce4fcefb`,
  g7_hum120 `4b2e8842fa9c7c5c8c1af8de33c108c7ff08d5d70b5166a00c779ff4639ed452`,
  n3_narrow `c2d7d2c07baac273bd62b9783e613a0460b8afd2f3ea6727179d94f9d199a3b9`.
- `ohf-js.js`, the `ohf-js` gate: runs WIFILT's JS Receiver — the browser's own
  copy in `web/ohf/` (unchanged, `web/ohf/VENDOR.md`) — on the 12 kHz
  stream the C gate writes (`ionospotter-ohf-test DIR --emit OUT`) and wants the
  C's bursts.
- `ohfd-js.js`, the `ohfd-js` gate: the browser's OHFD scanner
  (`web/ohf/ohf-deep.js`) against `ionospotter-ohfd --deep` on upstream's eleven
  vectors and the reference air (`ionospotter-ohfd-test --gen`) at 12 and 8 kHz,
  frame for frame. It needs no file here; the C's own OHFD gate is `ohfd`.

What `ionospotter-ohf-test` checks: the vectors and captures above; the receiver
checks of WIFILT's `tools/ohf-demod-test.js` (loopback of every gear at 16 kHz at
its SNR, CFO 17.5 Hz, the same xorshift noise; IR-HARQ: rv0 at 10.5 dB fails, rv1
combined decodes); upstream's RX fixtures (`rx/`: a G4 burst with 87.5 Hz CFO,
55 ppm SRO and two paths, G7 under 120 Hz hum, a wide beacon with a portable
call, an IR-HARQ pair, N3 found by Auto, a beacon header repaired by Chase
combining at −5 dB); v0.5.4's narrow UW estimate debiased (upstream's own
test, `ohf_uw_cir_probe`); v0.5's receiver fixes — a header whose block count does
not add up (`ohf_tx_burst_claim`) refused, a G4 burst under a CW carrier 6 dB
over it decoded once notched; v0.6.1's receiver — upstream modem.rs's sharp
2.4 kHz SSB filter (HB9AK-13's measured taps) under G4: noiseless with an EVM
under −25 dB, +16 dB, a CW carrier notched, an RV0 at +9.5 dB that fails and
its RV1 combined — all through the preamble's 25-tap CIR (without it the UW FDE
stops at −9.4 dB) —, a Short-SACK fast and robust from a short capture and
from a long one (the header tried first and failed), and a stream with a
Short-SACK followed 0.68 s later by a data burst on the same slot, both
decoded; and the streaming Receiver at 12 kHz — every gear G0–G7,
N1–N3, N0 N1H N2H N4 N5, G1H and two beacons in one continuous stream, wide carrier
and the four narrow slots, AWGN, CFOs of ±1.5–7 Hz, random gaps (any start
phase), 100-ms chunks.
`--bench SECONDS` = the Receiver's CPU on noise at 12 kHz.
