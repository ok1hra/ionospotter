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
| ohf-files.js | `OhfFiles`: the file stream's header and receiver (kept for completeness; the station puts the files together) |

- Upstream of the port: https://github.com/ok1hra/wifilt, `data/` (© 2026 RemoteQTH.com)
- Pinned commit: 8a3dc1b (2026-12-18, "OHF: open-hf-2800 v0.5.4-beta.1:
  narrow debias, band plans, file abort") — its OHF port follows open-hf-2800
  v0.5.4-beta.1, commit c1f4a3df25d26b20d1cae2ab399588998aa36ea7, the same
  pin as `src/ohf/` (`OHF_UPSTREAM_COMMIT`). Before it: 1b34d67 (2026-12-15,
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
  ohf-core.js `8ca9b33d1708cd0798519238e5c6f6081215b4ee72d5719cbc3159d224baea39`,
  ohf-phy.js `d78c100156474c323746a73cc65dc5742b98755b0756e1d5ffeb7fc9a4c08558`,
  ohf-demod.js `6d8aac662b725a18959e2737de9969938e659672b2e539d0a6bbe3730f498b0b`,
  ohf-modem.js `d9060fc7f06eda055535abaed50701bb7df4e674795a0cf7c468d4377149dc18`,
  ohf-rx.js `7c9bf8ec573a9a8fc58fab0dde113297d5bf556d66ba68803b433db8c2c1fa08`,
  ohf-l2.js `01367c5958e3441cddea6065207dbacdf7ce5be419e5f49d4c57211961d6b8e8`,
  ohf-zlib.js `d85ad1d250649620db8f0d19dfc7b3101d24e695d3499cef731df199f261cd9f`,
  ohf-files.js `709347c038b07e00c3e1559bef3a4eb9eabbc36cb02285588d14a52c02781e09`
- License: WIFILT's port GPL-3.0-or-later (as this project); open-hf-2800
  itself (Jason Milldrum NT7S) MIT — `LICENSE-open-hf-2800` here.

Do not edit it here: a fix goes to WIFILT first and is copied back (as
`web/jtty/`, `web/rtty/`); a change that alters a decode must reach
`src/ohf/` too, or `ohf-js` fails. The palette — the dial, HERE/STATION, the
waterfall's stamps, the audio fed to the receiver — is IonoSpotter's own, in
`web/ohf-palette.js`.
