#!/usr/bin/env python3
"""The 125-MHz boards' chain to an exact 768 kHz (docs/BOARDS.md, FPGA.md).

The STEMlab 125-14 and the TRX-duo sample at 125 MHz; the PC keeps
48/96/192/384 kHz exact, and 125e6/768e3 = 15625/96 = 5^6/(2^5*3), so a
rational stage is unavoidable. The chain:

    125 MHz -> CIC /5  (a slot's own, 3 stages)    -> 25 MS/s
            -> CIC /25 (shared by 4 channels, 6)   -> 1 MS/s
            -> FIR 24/25 (frac_0)                  -> 960 kS/s
            -> FIR 4/5   (frac_1)                  -> 768 kS/s
            -> the FIR /2 and three half-bands of the 122.88 chain

This script
  - designs frac_0 and frac_1 (Kaiser-windowed frequency sampling, as
    fir.py; each phase of the polyphase filter at unity gain: sum(h) = L)
    and fir_0 for this chain (the CICs' droop and the fractional FIRs'
    passband compensated to 0.237 of 768 kHz, stop from 0.263) and writes
    frac125.tcl and fir125.tcl;
  - quantizes every filter as the FIR Compiler will (24-bit coefficients,
    23 fractional bits) and traces a tone at every input frequency through
    both chains, 122.88 MHz and 125 MHz, to every output rate: the
    passband's flatness and the worst alias that lands in it;
  - with --check, fails unless the 125 chain is exact, flat and aliases no
    worse than the 122.88 chain (1 dB of slack) at every rate.

    python3 chain125.py [--check] [--no-write]
"""
import os, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
FRAC_BITS = 23                      # COEFFICIENT_FRACTIONAL_BITS of fir_0 and the half-bands
# the fractional FIRs' coefficients: 18 bits (17 fractional), one DSP48E1
# (25 x 18) a product where 24 bits take two; their gain L spreads over all
# the taps, so the rounding stays under -105 dB (measured below)
FRAC_W, FRAC_FRAC = 18, 17
# the CICs (block_design.tcl CHAIN 125 takes these): the first a slot's own
# at 125 MHz, the second shared by 4 channels at 25 MS/s (4 x 25 = 100 M
# a second at a 125-MHz clock). 2026-12-11: /25 x 4 then /5 x 6 cost 478
# LUTs a channel and did not fit the Zynq-7010 with 8 slots
R1, S1, R2, S2 = 5, 3, 25, 6


def cic_gain(r, stages, w_in, w_out_max=24):
    """A CIC's gain as the design takes it: w_in-bit input, full precision
    W = w_in + ceil(stages * log2 r) bits truncated to O = min(W, w_out_max),
    the output read as a 24-bit fraction by the next block:
    y = x * r^stages / 2^(W - O + 24 - w_in). Returns (gain, O)."""
    w_full = w_in + int(np.ceil(stages * np.log2(r) - 1e-12))
    w_out = min(w_out_max, w_full)
    return r ** stages / 2.0 ** (w_full - w_out + 24 - w_in), w_out


# the 125 chain's level as the 122.88 chain's (dBFS the same on every
# board): the first fractional FIR's window takes one bit more (x2, its
# skr_win LSB = FRAC_FRAC - 1), fir_0 the rest as its DC gain
FRAC0_SHIFT = 1
PASS, STOP = 0.237, 0.263           # of a filter's input rate (fir.py, hb.py)


def kaiser_beta(a):
    return 0.1102 * (a - 8.7) if a > 50 else 0.5842 * (a - 21) ** 0.4 + 0.07886 * (a - 21)


def kaiser_len(a, fp, fs, rate):
    """Taps for attenuation a (dB) over the transition fp..fs (Hz) at rate."""
    n = int(np.ceil((a - 7.95) / (2.285 * 2 * np.pi * (fs - fp) / rate))) + 1
    return n | 1


def design(L, rate, fp, fs, a, desired=None, gain=1.0):
    """fir2 as fir.py: the desired response on a dense grid (a step at the
    middle of the transition), inverse FFT, Kaiser window; sum(h) = gain."""
    nfft = 1 << 18
    f = np.linspace(0, 0.5, nfft // 2 + 1) * rate
    d = np.where(f <= (fp + fs) / 2, 1.0, 0.0)
    if desired is not None:
        d = d * desired(f)
    h = np.fft.irfft(d, nfft)
    h = np.roll(h, (L - 1) // 2)[:L] * np.kaiser(L, kaiser_beta(a))
    return h * (gain / h.sum())


def quantize(h, bits=FRAC_BITS):
    return np.round(h * (1 << bits)) / (1 << bits)


def mag(h, f, rate):
    """|H(f)| of taps h at rate, f in Hz (any shape)."""
    f = np.asarray(f, float)
    out = np.zeros(f.shape)
    n = np.arange(len(h)) - (len(h) - 1) / 2
    flat = f.reshape(-1)
    res = np.empty(flat.shape)
    for i in range(0, flat.size, 4096):
        w = 2 * np.pi * flat[i:i + 4096, None] / rate
        res[i:i + 4096] = np.abs(np.cos(w * n) @ h) if np.allclose(h, h[::-1]) else \
            np.abs(np.exp(-1j * w * n) @ h)
    out[...] = res.reshape(f.shape)
    return out


def cic(f, rate, r, stages):
    x = np.pi * np.asarray(f, float) / rate
    with np.errstate(invalid="ignore", divide="ignore"):
        h = np.where(np.abs(np.sin(x)) < 1e-15, 1.0, np.sin(r * x) / (r * np.sin(x)))
    return np.abs(h) ** stages


def fold(f, rate):
    return (f + rate / 2) % rate - rate / 2


class Table:
    """|H| of an FIR on a dense grid over one period, looked up by
    interpolation — exact enough for a response in dB, and fast."""

    def __init__(self, h, rate, n=1 << 20):
        self.rate = rate
        H = np.abs(np.fft.fft(h, n))
        self.H = np.concatenate([H, H[:1]])
        self.n = n

    def __call__(self, f):
        x = (np.asarray(f, float) % self.rate) / self.rate * self.n
        i = np.floor(x).astype(np.int64)
        t = x - i
        return self.H[i] * (1 - t) + self.H[np.minimum(i + 1, self.n)] * t


# ---------------------------------------------------------------- the chains

def chain_122():
    """Today's chain (block_design.tcl, fir.py): 122.88 -> /8 -> /20 -> 768 k."""
    fs = 122.88e6
    g1, g2 = cic_gain(8, 3, 16)[0], cic_gain(20, 6, 24)[0]
    st = [("dec", fs, 8, lambda f: g1 * cic(f, fs, 8, 3)),
          ("dec", fs / 8, 20, lambda f: g2 * cic(f, fs / 8, 20, 6))]
    return fs, st


def chain_125(frac0, frac1):
    fs = 125e6
    g1, g2 = cic_gain(R1, S1, 16)[0], cic_gain(R2, S2, 24)[0]
    t0 = Table(frac0, 24e6)
    st = [("dec", fs, R1, lambda f: g1 * cic(f, fs, R1, S1)),
          ("dec", fs / R1, R2, lambda f: g2 * cic(f, fs / R1, R2, S2)),
          ("frac", 1e6, 24, 25, lambda f: 2 ** FRAC0_SHIFT * t0(f)),
          ("frac", 960e3, 4, 5, Table(frac1, 3.84e6))]
    return fs, st


def tail(fir0, hb):
    """The common part from 768 kHz: fir_0 /2, then the half-bands."""
    st = [("dec", 768e3, 2, Table(fir0, 768e3))]
    rate = 384e3
    for _ in range(3):
        st.append(("dec", rate, 2, Table(hb, rate)))
        rate /= 2
    return st


def trace(fs_adc, stages, step, out_bins, rates):
    """Every input tone at offset f (step apart over the ADC's whole band)
    through the stages. For each output rate (after the stage that gives
    it): the gain a tone at x itself gets (the passband) and the largest
    gain of any OTHER input frequency that lands within a bin of x (the
    worst alias), on out_bins points of the passband."""
    # the passband at output rate r: to PASS of the last filter's input rate 2r
    res = {r: {"x": np.linspace(-PASS * 2 * r, PASS * 2 * r, out_bins),
               "alias": np.zeros(out_bins)} for r in rates}
    f_all = np.arange(-fs_adc / 2, fs_adc / 2, step)
    for c0 in range(0, f_all.size, 20000):
        f0 = f_all[c0:c0 + 20000]
        src = f0.copy()                       # the input frequency of each component
        f = f0.copy()
        g = np.ones_like(f0)
        for s in stages:
            if s[0] == "dec":
                _, rin, R, H = s
                g = g * H(f)
                f = fold(f, rin / R)
                rout = rin / R
            else:
                _, rin, L, M, H = s
                rint = rin * L
                fs_, gs_, ss_ = [], [], []
                for k in range(-(L // 2) - 1, L // 2 + 2):
                    fk = f + k * rin
                    ok = np.abs(fk) < rint / 2
                    if not ok.any():
                        continue
                    fs_.append(fk[ok]); gs_.append(g[ok] * H(fk[ok]) / L); ss_.append(src[ok])
                f, g, src = np.concatenate(fs_), np.concatenate(gs_), np.concatenate(ss_)
                rout = rint / M
                f = fold(f, rout)
            keep = g > 1e-12                  # -240 dB: nothing below it matters
            f, g, src = f[keep], g[keep], src[keep]
            if rout in res:
                R_ = res[rout]
                x = R_["x"]
                binw = x[1] - x[0]
                inb = np.abs(f) <= x[-1] + binw / 2
                fi, gi, si = f[inb], g[inb], src[inb]
                # not the tone itself: its input frequency differs from where it lands
                al = np.abs(si - fi) > 2 * step
                idx = np.clip(np.round((fi[al] - x[0]) / binw).astype(int), 0, x.size - 1)
                np.maximum.at(R_["alias"], idx, gi[al])
    for r in rates:
        x = res[r]["x"]
        # the passband: a tone at x itself through every stage up to rate r
        f = x.copy(); g = np.ones_like(x)
        for s in stages:
            if s[0] == "dec":
                g = g * s[3](f)
                rout = s[1] / s[2]
            else:
                g = g * s[4](f) / s[2]
                rout = s[1] * s[2] / s[3]
            if rout == r:
                break
        res[r]["pass"] = g
    return res


def report(name, res):
    out = {}
    for r in sorted(res, reverse=True):
        p = 20 * np.log10(res[r]["pass"])
        a = 20 * np.log10(res[r]["alias"] + 1e-300) - p
        out[r] = (p.max(), p.min(), a.max())   # the level: p.min()
        print(f"  {name} {r / 1e3:6.0f} kHz: passband {p.max():+.4f}/{p.min():+.4f} dB, "
              f"worst alias in it {a.max():7.1f} dB")
    return out


def tcl_list(h):
    return ", ".join(f"{x:.10e}" for x in h)


def main():
    check = "--check" in sys.argv
    write = "--no-write" not in sys.argv and not check

    # exact
    num, den = 125_000_000 * 24 * 4, R1 * R2 * 25 * 5
    assert num % den == 0 and num // den == 768_000, "the chain is not 768 kHz exactly"

    # frac_0: 24/25, at 24 MHz; it must kill what folds into the final band
    # at 960 kHz (f >= 960 - 192 = 768 kHz), the rest goes later
    A = 100.0
    fp0, fs0 = 190e3, 700e3
    L0 = kaiser_len(A, fp0, fs0, 24e6)
    frac0 = quantize(design(L0, 24e6, fp0, fs0, A, gain=24.0), FRAC_FRAC)
    # frac_1: 4/5, at 3.84 MHz; it kills what folds below 202 kHz at 768 kHz
    # (f >= 768 - 202 = 566 kHz)
    fp1, fs1 = 190e3, 556e3
    L1 = kaiser_len(A, fp1, fs1, 3.84e6)
    frac1 = quantize(design(L1, 3.84e6, fp1, fs1, A, gain=4.0), FRAC_FRAC)

    # fir_0 for this chain: compensate both CICs and both fractional FIRs
    def droop(f):
        return (cic(f, 125e6, R1, S1) * cic(f, 125e6 / R1, R2, S2)
                * mag(frac0, f, 24e6) / 24 * mag(frac1, f, 3.84e6) / 4)
    L_f = 271                               # as fir.tcl's
    # the level: the 122.88 chain's CICs (16-bit mixer) against these
    g122 = cic_gain(8, 3, 16)[0] * cic_gain(20, 6, 24)[0]
    g1, w1 = cic_gain(R1, S1, 16)
    g125 = g1 * cic_gain(R2, S2, 24)[0] * 2 ** FRAC0_SHIFT
    fir0_dc = g122 / g125
    print(f"level: 122.88 CICs x{g122:.4f}, 125 CICs + window x{g125:.4f} -> fir_0 DC gain {fir0_dc:.4f}"
          f" (first CIC {w1} bits)")
    fir0 = quantize(design(L_f, 768e3, PASS * 768e3, STOP * 768e3, 101.0,
                           desired=lambda f: 1.0 / np.maximum(droop(f), 1e-6), gain=fir0_dc))

    # today's filters, as built
    ns = {}
    exec(open(os.path.join(HERE, "fir.tcl")).read().replace("set fir_coef {", "fir_coef = [").replace("}\n", "]\n")
         .replace("#", "# "), ns)
    exec(open(os.path.join(HERE, "hb.tcl")).read().replace("set hb_coef {", "hb_coef = [").replace("}\n", "]\n"), ns)
    fir0_122 = quantize(np.array(ns["fir_coef"]))
    hb = quantize(np.array(ns["hb_coef"]))

    for nm, h in (("frac_0 (24/25)", frac0), ("frac_1 (4/5)", frac1), ("fir_0 (125)", fir0)):
        print(f"{nm}: {len(h)} taps, max |h| {np.abs(h).max():.4f}")
        assert np.abs(h).max() < 1.0, f"{nm}: a coefficient beyond its range"

    rates = [384e3, 192e3, 96e3, 48e3]
    fs122, st122 = chain_122()
    fs125, st125 = chain_125(frac0, frac1)
    print("tracing (1 kHz steps over the ADC's band) …")
    r122 = report("122.88", trace(fs122, st122 + tail(fir0_122, hb), 1e3, 1201, rates))
    r125 = report("125   ", trace(fs125, st125 + tail(fir0, hb), 1e3, 1201, rates))

    bad = []
    for r in rates:
        if abs(r125[r][1] - r122[r][1]) > 0.02:
            bad.append(f"{r / 1e3:.0f} kHz: level {r125[r][1]:+.3f} dB vs {r122[r][1]:+.3f}")
        pmax, pmin, amax = r125[r]
        if pmax - pmin > 0.05:
            bad.append(f"{r / 1e3:.0f} kHz: passband {pmax - pmin:.3f} dB")
        if amax > r122[r][2] + 1.0:
            bad.append(f"{r / 1e3:.0f} kHz: alias {amax:.1f} dB vs {r122[r][2]:.1f}")

    if write:
        with open(os.path.join(HERE, "frac125.tcl"), "w") as o:
            o.write("# generated by chain125.py — do not edit\n")
            o.write("# the CICs before them (block_design.tcl): rate, stages; rate, stages, 4 channels\n")
            o.write(f"set cic125 {{{R1} {S1} {R2} {S2}}}\nset cic125_w1 {w1}\n")
            o.write(f"# frac_0's window one bit up (x2): the level as the 122.88 chain's, fir_0 the rest\n")
            o.write(f"set frac0_shift {FRAC0_SHIFT}\n")
            o.write(f"set frac_w {FRAC_W}\nset frac_frac {FRAC_FRAC}\n")
            o.write(f"# frac_0: 24/25 at 24 MHz, {len(frac0)} taps, pass {fp0 / 1e3:.0f} k, stop {fs0 / 1e3:.0f} k, {A:.0f} dB, sum 24\n")
            o.write("set frac0_coef {" + tcl_list(frac0) + "}\n")
            o.write(f"# frac_1: 4/5 at 3.84 MHz, {len(frac1)} taps, pass {fp1 / 1e3:.0f} k, stop {fs1 / 1e3:.0f} k, {A:.0f} dB, sum 4\n")
            o.write("set frac1_coef {" + tcl_list(frac1) + "}\n")
        with open(os.path.join(HERE, "fir125.tcl"), "w") as o:
            o.write("# generated by chain125.py — do not edit\n")
            o.write(f"# L={L_f}: CIC /{R1}x{S1} + /{R2}x{S2} + frac 24/25, 4/5 compensated to {PASS}, stop {STOP} of 768 kHz\n")
            o.write("set fir_coef {" + tcl_list(fir0) + "}\n")
        print("wrote frac125.tcl, fir125.tcl")
    if bad:
        print("FAIL: " + "; ".join(bad))
        return 1
    print("PASS: 125e6 x 24/25 x 4/5 / 125 = 768000 exactly; flat; the 122.88 chain's level; aliases no worse")
    return 0


if __name__ == "__main__":
    sys.exit(main())
