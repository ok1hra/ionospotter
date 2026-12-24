# Vendored WSJT-X JTTY receiver — SUBSET

The JTTY receiver of WSJT-X 3.3 (Fortran): JTTY is K1JT and the WSJT-X
team's asynchronous 4-GFSK keyboard mode (31.25 Bd, 1.888 s frames of 13
sync + 46 coded symbols, a tail-biting convolutional code with list
decoding, CRC-12; `jtty/jtty_design.md` upstream). **We do not reimplement
the decoder and we do not modify these sources** (warnings are silenced in
`meson.build`, never patched). `ionospotter` hands each JTTY dial's
12 kHz USB audio to `ionospotter-jttyd` on its stdin as it comes, the helper
prints the messages as they grow.

## Source of truth

| | |
|---|---|
| Authors | Joe Taylor K1JT and the WSJT-X team (upstream's `AUTHORS`; the contributors are in WSJT-X's Help → About) |
| Upstream | WSJT-X, https://github.com/WSJTX/wsjtx (`lib/`) |
| Pinned | tag `v3.3.0-beta14`, commit `70cbf732fa41e1fbe00746afaf083b750ef8fd7c` — the same one WIFILT's browser port of this receiver is pinned at (`web/jtty/VENDOR.md`), so the server and the palette decode alike |
| Vendored on | 2026-12-24 (first 2026-11-30, at `v3.3.0-beta5`) |
| License | GPL-3 (`COPYING`, WSJT-X's) — compatible with this project's GPL-3.0-or-later |

Each `.f90` / `.f03` / `.c` here is byte-identical to upstream's `lib/` at
the same relative path (`jtty/`, `77bit/`, `ft8/` kept as subdirectories).
The subset is what the receive context reaches, resolved by its modules and
its link (30 files, and the `fftw3.f03` that `fftw3mod.f90` includes),
plus four for `sjtty`. One file is ours:

- **`jttyd_main.c`**: the program `ionospotter-jttyd`. It drives the GUI's own
  receive path — `jtty/jtty_receive_context.f90`'s C entry points
  (`jtty_rx_create/begin/process/take_updates/end`) — the way WSJT-X 3.3's
  stream session does (`lib/streaming_jtty.f90`: a decoder step while a
  search window is there, the updates after each, the final window at the
  end), without the rest of `wsjt-codec` (every other mode, its control
  frames, the encoder). Its line: `U id state freq snr start latest text`.

Test-only: `ionospotter-sjtty` is upstream's `jtty/sjtty.f90` (a message as a
JTTY WAV, with noise) — the `jtty` gate synthesizes its signals with WSJT-X's
own modulator.

What the decoder searches (upstream's rule): its own channel F0 ± FTOL (the
spotter passes 1500 ± 300 Hz: the whole calling window, 1200–1800 Hz, at a
lower sync gate) and, since `v3.3.0-beta8`, fixed channels of about 300 Hz
that tile the whole of NFA … NFB (200 … 2800 Hz: nine), each 10 Hz past its
edges; `v3.3.0-beta5` had two of them, on 1350 and 1650 Hz. Nothing whose
lowest tone is above ~2950 Hz. The C interface, the code, the frames and the
dials are beta5's; what beta14 decodes against it, measured:
`docs/DIGITAL.md` ("JTTY").

Two build notes: `waveform_kernels.f90`'s sine table needs
`-fmax-array-constructor=65536`, and `ft8var/ft8_tsan.c` holds only the
thread sanitizer's hooks `fftw_tsan.f90` calls (empty without it).

## Files (sha256)

```
3ffeb7bc24779eec02799835ffba8e36ee55960a9df12f72b72d6fc5cf5043ca  ./chkcall.f90
144b3bfe8618d5e8f50d6fa212a891ee294b05cb877dbfc9fe3899fa7f1e84ad  ./db.f90
d027338eeca9fada15e5eec32f35f2dcfe644125aa20bd07eb990aa134035383  ./fftw3.f03
242d1dca4a9bbf7abae5bb6db27ee4da29230185f4ca807f97da5c4204133a5f  ./fftw3mod.f90
61bcf0ed516a12528354c06648ebc2506a08235e244d6f583946dc7cbd9e151a  ./fftw_tsan.f90
2c48cb2c52a544453a8c198264e4572f2f20875d5b28871ce50bfd7797961d17  ./four2a.f90
277e69e30e5e4bb05815f13cd2c26797d278486774a9dc7a77dc1e341c544824  ./ft8/gen_ft8wave.f90
aca4022484e016edc900715e70b391ae66803342204dea02f3f5379e9c08c64f  ./ft8/watterson.f90
b8243ba39afd4e28d914bd23d877ebd8abbeaf2a8b486fdae7391fe97b2f0238  ./ft8var/ft8_tsan.c
2f17dc3eaa2a9a93e53df79459404abf6ddddf5e0ae2c47167540aeda5c9940f  ./gfsk_pulse.f90
760767656a8594399c6d40c73f2c495a62820f531671c976089776e17054c341  ./gran.c
8417496a9a1cc1c1087db1128cdd5e5a92b342690f4f98389c63814debc363ec  ./jtty/ana64a.f90
ff5585682c53a09c962a0af625e24fb32d5c5a6c013ce6a718cd34667106f441  ./jtty/gen_jttywave.f90
63bc6b1ce167ceebf4bd7978f3c9bf70a5d6c14e4da0288e677968287236c7f1  ./jtty/gen_syncwave.f90
ad0afee7bd8c43276f70b506ffb7f88a3eb7452120a1ccfdc5c49d769ba39a28  ./jtty/jtty_fec_mod.f90
5c82d9a41842b2f55f7aa63dc22333b1f2751f3aaa149a9e575e48128f032096  ./jtty/jtty_filler.f90
bedf4ad3b8b614da00881152131074ef6175f1cd91ba2db1dd31d364688a8de3  ./jtty/jtty_frequency_mixer.f90
8715d5977fe72f4cf9bbd486ceab29fd921facaa9af250a52b7ffbcd130e1691  ./jtty/jtty_mdecode.f90
1aa0ce300592dc6e079cd212a53d41d38b68c9065e8e1d868c99c63c5acf9379  ./jtty/jtty_mod.f90
71ff24a603226d24caf023e8d46e010f0e01ea648643d49382715130af354bc2  ./jtty/jtty_payload_correlators.f90
a15c4399c11f85719e68104c0306202ef3339a15510b8a08a99d944d04674249  ./jtty/jtty_peakup.f90
a6fe24c1a95d1b99b4ea8d7174ed8847e93afc599701203266d0bb6640154eaa  ./jtty/jtty_receive_context.f90
fbaa0588afea0d3bdd0218f3bb8730aa3f62e3b87ebe9ff4851064d36aa43b5a  ./jtty/jtty_source_codec.f90
9429c79d2aa242b81c474d3b191479fc967455fb9aa72628dba13aa1d7766211  ./jtty/jtty_tbcc_code_profile.f90
4cd16d4357a0a89ec4281103c7032ea4638f798c1da0b5b51203a9ef50888b4a  ./jtty/jtty_tbcc_decoder.f90
ba051e7ffc5378dcafee2318f50b5a25832381288b371756a11e9aac9119b3bd  ./jtty/jtty_tbcc_list_decoder.f90
8b470d85a5f85490ba68295eabac1eed596cb7699b9e80e0393d5c1cc22b38cc  ./jtty/sjtty.f90
239c11badb96bbd910ca4d5847029b70812267ca3395c1e1f4585f82c55739a2  ./jtty/subtract_jtty.f90
40babc8afe96bed03d39246879387e717ad7e9db3d229f9f12305332bcf6cf48  ./jtty/tbcc.f90
1bf848b53bb2e288c6c9d6e05ef98e6cc8ac46208313f1991173a498e25eeb35  ./twkfreq.f90
55eeccfddb493012ea370b3a20a67d0d5655bc6a67dad411468a2cff84c31144  ./waveform_kernels.f90
3b02c92d32ecb0f4896946959f87273baecd22dfd8b4e2bc108dcde244e58e94  ./wavhdr.f90
8b9010d3d3e630d7f44a49d8e18edd05d45c7f7f5a9434d4ead55f1960a96107  ./77bit/packjt77.f90
0acb3f2ae372037ceda38e87cdec3890d00999f48cfee70eaf3d95380adc36b4  ./77bit/packjt77_grammar.f90
fd95d99b6eb1440b9bbb0949ded84f365cdadd398acc27f81da7f42bed549a1e  ./77bit/packjt77_schema.f90
```
