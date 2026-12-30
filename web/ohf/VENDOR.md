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
| ohf-deep.js  | `OhfDeep`: OHFD30/60/120, open-hf-2800 0.6's Deep-SNR beacons — pack/unpack, LDPC BP + OSD, the decimator, the tier search, the 130-s rolling `Scanner` (WIFILT's port of `src/ohf/ohf_deep.c`) |
| ohf-modem.js | `OhfModem`: the receiver behind one API — library and Web Worker script (with ohf-deep.js loaded, `deep: true` also scans for OHFD frames, `bursts: false` OHFD alone) |
| ohf-rx.js    | `OhfRx`: the page's side — the receiver in its own worker, the audio batched (200 ms) |
| ohf-l2.js    | `OhfL2`: L2 Wire v2 frames, addresses, CBOR, compression (the palette reads a payload's kind and size; the text only for the manager) |
| ohf-zlib.js  | `OhfZlib`: inflate/deflate for ohf-l2.js |
| ohf-files.js | `OhfFiles`: the file stream's header and receiver (kept for completeness; the station puts the files together) |

- Upstream of the port: https://github.com/ok1hra/wifilt, `data/` (© 2026 RemoteQTH.com)
- Pinned commit: e74465adf33fd7bfa007eadec4bc1c43fc2416d8 (2026-12-30, "OHF: open-hf-2800
  v0.7.1-beta.2 receiver: G1H, the new OHFD schemas") — upstream
  v0.7.1-beta.2 (commit fe174cd9a12f5e241c39877482543a87e2d057dd,
  `OHF_UPSTREAM_COMMIT`): ohf-core.js the wide gear G1H (index 16, in the
  header 8 without the narrow flag); ohf-deep.js v0.7's schemas 1, 2, 5, 6
  and 7, the blanking by 2-s blocks and our `blankWide` before it, the LLR
  cap, BP's channel input clamped, the SNR over the quiet bins, and faster
  with the same decodes: BP's check nodes by exp and log, a pair's
  likelihoods by one exp each, OSD's byte tables (`src/ohf/ohf_deep.c` the
  same, docs/OHF.md "v0.7.1's price"); ohf-l2.js the flags WIDE_G1H and
  FAST_TURN, a SACK's G1H. Not taken: v0.7.0's rework of the burst
  equaliser (docs/OHF.md "Not ported"). Also in these files, from WIFILT's
  380b129 and 0d8fdda (a transmitting station's; the receiver unchanged):
  ohf-demod.js the BUSY floor falls only to a level that lasted 0.5 s,
  ohf-modem.js and ohf-phy.js send Short-SACKs.
- Before: 82ca7c381a097dd70b5d006fa775167127dfe68d (2026-12-23, "OHF:
  open-hf-2800 v0.6.1-beta.3 receiver: split-geometry narrow gears,
  Short-SACK") — upstream
  v0.6.1-beta.3 (commit 50a75f4d113e393e40cf5f72cabbd670d8cf8165,
  `OHF_UPSTREAM_COMMIT`): ohf-core.js the five OHF500 split-geometry
  narrow gears N0, N1H, N2H, N4, N5 (ids 11–15, their payload's own block
  size under the narrow header), the payload geometry and the 12-byte
  Compact Narrow Short-SACK (pack/unpack, CRC-24Q); ohf-phy.js the split
  framing and the Short-SACK's two bursts (fast QPSK R1/2 in 8 blocks,
  robust π/2-BPSK R2/3 in 12 — for the tests: IonoSpotter never
  transmits); ohf-demod.js the equaliser's coherence on Re(), the TV
  threshold 0.996, the narrow debias up to 48 data symbols, the header
  combining's 45 s, the notch frequencies applied to the preamble too, the
  wide preamble's 25-tap channel (PRE25: a burst behind a sharp SSB filter
  — both band edges down — decoded where the UW estimate walls at
  −9 dB EVM), the HARQ decoder's Short-SACK try (a capture too short for a
  header, or after a header that failed, the slot's combining restored)
  and the streaming detector's early Short-SACK and the burst's end by the
  payload's geometry; ohf-l2.js `FLAG.NARROW_V2` (0x20: a SACK's Phase B
  recommended gear, read, never acted on); ohf-modem.js a Short-SACK as a
  burst with `shortSack` (no call, no payload; counted apart). The C port
  (`src/ohf/`) the same, function for function: `ohf-js` holds burst for
  burst on the stream with the new gears in it, `ohf` checks the Short-SACK
  vectors and the sharp filter, `ohf-ref` the C against libohf 0.6.1
  (110/110 each way, 312 = 312 noisy). The palette names a Short-SACK
  ("Short-SACK · an acknowledgement, no call"), the station counts it in
  status.json `ohf.sacks`. Also in these files, from WIFILT's e56783e
  (2026-12-20): ohf-demod.js the BUSY detector's exclusion of the OHFD
  sub-band (a transmitting station's; the receiver unchanged), ohf-files.js
  a bare file name as upstream's v0.6.0-beta.4 sanitize, ohf-rx.js its
  `busy.exclude` message.
- Before: 5303489 (2026-12-20, "OHF: open-hf-2800 v0.6.0-beta.3:
  OHFD receiver, band plans") — ohf-deep.js new, ohf-modem.js its hook; the
  other files here as 8a3dc1b's (its ohf-bandplan.js, regenerated from 0.6's
  profiles there, is not copied: the dials are `src/headless/ohf_dials.c` and
  app.js's `OHF_DIALS`, from `tools/ohf-dials.py`). Upstream v0.6.0-beta.3 (commit
  d9922de405ca2808432cf4409247b60154f776a7, `OHF_UPSTREAM_COMMIT`) changed
  nothing in the bursts' receiver (its libohf decodes as `src/ohf/`, gate
  `ohf-ref`) and added OHFD (`native/crates/ohf-phy/src/deep_snr.rs`, the
  daemon's scan in `ohfd.rs`): ohf-deep.js follows IonoSpotter's C port
  (`src/ohf/ohf_deep.c`) function for function, gate `ohfd-js` (upstream's
  8 vectors, the reference air of `ionospotter-ohfd-test --gen` at 12 and
  8 kHz: frame for frame with `ionospotter-ohfd --deep`, SNR within 0.05 dB);
  `ohf-browser` reads its frames through the waterfall's µ-law and Fast RX.
  The palette runs it in a worker of its own on the dials the band plans
  call OHFD on (~12–14 % of a core in the browser, 1.45 × the C's).
  Before: 8a3dc1b (2026-12-18, "OHF: open-hf-2800 v0.5.4-beta.1: narrow
  debias, band plans, file abort", upstream v0.5.4-beta.1 c1f4a3d). Before it: 1b34d67 (2026-12-15,
  upstream v0.5.2-beta.3 915d574), dee586d (2026-12-11, upstream 5ae4fb7).
  What 8a3dc1b changed in the files here: ohf-demod.js — a narrow burst's UW
  channel estimate debiased as upstream's 57656a8 (each tap's prior from the
  UW power-delay profile less its noise gain, a per-tap regularisation, the
  SNR from the debiased power; `src/ohf/ohf_demod.c` the same, so `ohf-js`
  holds); ohf-files.js — the receiver's `abort()` (v0.5.3's file transfer
  abort; IonoSpotter puts the files together in `src/headless/ohf_l2.c`,
  which reads the abort itself). The link engine's abort (ohf-link.js) and
  the new band plans (ohf-bandplan.js) are not copied: IonoSpotter only
  listens. 1b34d67 brought the receiver's fixes of upstream v0.5 (a burst
  header whose block count does not add up is refused, a CW carrier in the
  2.8 kHz channel notched, the coherence over the active taps debiased, each
  HARQ candidate tried on its own copy) in ohf-core.js / ohf-demod.js;
  QSY_REQ / QSY_ACK, the BULLETIN and RELAY streams and the 16 KiB cap a
  subframe in ohf-l2.js / ohf-zlib.js. ohf-phy.js, ohf-modem.js, ohf-rx.js
  are unchanged since dee586d. WIFILT's `data/ohf-bandplan.js` (the band
  plan profiles, for a transmitting station's dial menu and bandplan
  warning) is not copied: IonoSpotter's dials — every profile's calling
  frequencies — are `src/headless/ohf_dials.c` and `OHF_DIALS` in
  `web/app.js`, made by `tools/ohf-dials.py` from the same upstream profiles.
- sha256:
  ohf-core.js `750750136e84fdf30a1b28d71543443ed216ea898a3f161b59b0165fedee2569`,
  ohf-phy.js `9e42632878ac7a12f097b670328879776b7af301576a9fc275aacf33d94837e3`,
  ohf-deep.js `79db957800a56bb1d297f0a9f7e203c32da515092ac760a06653193e7fa1adf4`,
  ohf-demod.js `18b37f68dbd1c3fc3e227a094587e759804acbeb87d98ab6b91b215b0b7d9e13`,
  ohf-modem.js `88daf94d989b380b2ceeb35d1993a9d43872602883db3b43e022522dc47f6ada`,
  ohf-rx.js `144f7c36dda6c33f4b219d8cfd7e24b546d11d002e0e8804b5413df363c1c3ee`,
  ohf-l2.js `766714ecc10f24dfe8774fe510ac9a89b8e207731d2e24cf45b1877596731f23`,
  ohf-zlib.js `d85ad1d250649620db8f0d19dfc7b3101d24e695d3499cef731df199f261cd9f`,
  ohf-files.js `b31ffc386f84e9e2c812e7438052e6702554e94a798e11f0d18b0cf9a5967dfc`
- License: WIFILT's port GPL-3.0-or-later (as this project); open-hf-2800
  itself (Jason Milldrum NT7S) MIT — `LICENSE-open-hf-2800` here.

Do not edit it here: a fix goes to WIFILT first and is copied back (as
`web/jtty/`, `web/rtty/`); a change that alters a decode must reach
`src/ohf/` too, or `ohf-js` fails. The palette — the dial, HERE/STATION, the
waterfall's stamps, the audio fed to the receiver — is IonoSpotter's own, in
`web/ohf-palette.js`.
