#!/usr/bin/env python3
"""The 125-MHz boards' chain to an exact 768 kHz (docs/BOARDS.md, FPGA.md).

The STEMlab 125-14 and the TRX-duo sample at 125 MHz; the PC keeps
48/96/192/384 kHz exact, and 125e6/768e3 = 15625/96 = 5^6/(2^5*3), so a
rational stage is unavoidable. The chain:

    125 MHz -> CIC /25 (a slot's own, 4 stages)   -> 5 MS/s
            -> CIC /5  (shared, 6 stages)          -> 1 MS/s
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
FRAC_BITS = 23                      # COEFFICIENT_FRACTIONAL_BITS of every FIR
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


def quantize(h):
    return np.round(h * (1 << FRAC_BITS)) / (1 << FRAC_BITS)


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
    st = [("dec", fs, 8, lambda f: cic(f, fs, 8, 3)),
          ("dec", fs / 8, 20, lambda f: cic(f, fs / 8, 20, 6))]
    return fs, st


def chain_125(frac0, frac1):
    fs = 125e6
    st = [("dec", fs, 25, lambda f: cic(f, fs, 25, 4)),
          ("dec", fs / 25, 5, lambda f: cic(f, fs / 25, 5, 6)),
          ("frac", 1e6, 24, 25, Table(frac0, 24e6)),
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
        out[r] = (p.max(), p.min(), a.max())
        print(f"  {name} {r / 1e3:6.0f} kHz: passband {p.max():+.4f}/{p.min():+.4f} dB, "
              f"worst alias in it {a.max():7.1f} dB")
    return out


def tcl_list(h):
    return ", ".join(f"{x:.10e}" for x in h)


def main():
    check = "--check" in sys.argv
    write = "--no-write" not in sys.argv and not check

    # exact
    num, den = 125_000_000 * 24 * 4, 25 * 5 * 25 * 5
    assert num % den == 0 and num // den == 768_000, "the chain is not 768 kHz exactly"

    # frac_0: 24/25, at 24 MHz; it must kill what folds into the final band
    # at 960 kHz (f >= 960 - 192 = 768 kHz), the rest goes later
    A = 100.0
    fp0, fs0 = 190e3, 700e3
    L0 = kaiser_len(A, fp0, fs0, 24e6)
    frac0 = quantize(design(L0, 24e6, fp0, fs0, A, gain=24.0))
    # frac_1: 4/5, at 3.84 MHz; it kills what folds below 202 kHz at 768 kHz
    # (f >= 768 - 202 = 566 kHz)
    fp1, fs1 = 190e3, 556e3
    L1 = kaiser_len(A, fp1, fs1, 3.84e6)
    frac1 = quantize(design(L1, 3.84e6, fp1, fs1, A, gain=4.0))

    # fir_0 for this chain: compensate both CICs and both fractional FIRs
    def droop(f):
        return (cic(f, 125e6, 25, 4) * cic(f, 5e6, 5, 6)
                * mag(frac0, f, 24e6) / 24 * mag(frac1, f, 3.84e6) / 4)
    L_f = 271                               # as fir.tcl's
    fir0 = quantize(design(L_f, 768e3, PASS * 768e3, STOP * 768e3, 101.0,
                           desired=lambda f: 1.0 / np.maximum(droop(f), 1e-6)))

    # today's filters, as built
    ns = {}
    exec(open(os.path.join(HERE, "fir.tcl")).read().replace("set fir_coef {", "fir_coef = [").replace("}\n", "]\n")
         .replace("#", "# "), ns)
    exec(open(os.path.join(HERE, "hb.tcl")).read().replace("set hb_coef {", "hb_coef = [").replace("}\n", "]\n"), ns)
    fir0_122 = quantize(np.array(ns["fir_coef"]))
    hb = quantize(np.array(ns["hb_coef"]))

    for nm, h in (("frac_0 (24/25)", frac0), ("frac_1 (4/5)", frac1), ("fir_0 (125)", fir0)):
        print(f"{nm}: {len(h)} taps, max |h| {np.abs(h).max():.4f}")
        assert np.abs(h).max() < 1.0, f"{nm}: a coefficient beyond the 24-bit range"

    rates = [384e3, 192e3, 96e3, 48e3]
    fs122, st122 = chain_122()
    fs125, st125 = chain_125(frac0, frac1)
    print("tracing (1 kHz steps over the ADC's band) …")
    r122 = report("122.88", trace(fs122, st122 + tail(fir0_122, hb), 1e3, 1201, rates))
    r125 = report("125   ", trace(fs125, st125 + tail(fir0, hb), 1e3, 1201, rates))

    bad = []
    for r in rates:
        pmax, pmin, amax = r125[r]
        if pmax - pmin > 0.05:
            bad.append(f"{r / 1e3:.0f} kHz: passband {pmax - pmin:.3f} dB")
        if amax > r122[r][2] + 1.0:
            bad.append(f"{r / 1e3:.0f} kHz: alias {amax:.1f} dB vs {r122[r][2]:.1f}")

    if write:
        with open(os.path.join(HERE, "frac125.tcl"), "w") as o:
            o.write("# generated by chain125.py — do not edit\n")
            o.write(f"# frac_0: 24/25 at 24 MHz, {len(frac0)} taps, pass {fp0 / 1e3:.0f} k, stop {fs0 / 1e3:.0f} k, {A:.0f} dB, sum 24\n")
            o.write("set frac0_coef {" + tcl_list(frac0) + "}\n")
            o.write(f"# frac_1: 4/5 at 3.84 MHz, {len(frac1)} taps, pass {fp1 / 1e3:.0f} k, stop {fs1 / 1e3:.0f} k, {A:.0f} dB, sum 4\n")
            o.write("set frac1_coef {" + tcl_list(frac1) + "}\n")
        with open(os.path.join(HERE, "fir125.tcl"), "w") as o:
            o.write("# generated by chain125.py — do not edit\n")
            o.write(f"# L={L_f}: CIC /25x4 + /5x6 + frac 24/25, 4/5 compensated to {PASS}, stop {STOP} of 768 kHz\n")
            o.write("set fir_coef {" + tcl_list(fir0) + "}\n")
        print("wrote frac125.tcl, fir125.tcl")
    if bad:
        print("FAIL: " + "; ".join(bad))
        return 1
    print("PASS: 125e6 x 24/25 x 4/5 / 125 = 768000 exactly; flat; aliases no worse than 122.88's")
    return 0


if __name__ == "__main__":
    sys.exit(main())
