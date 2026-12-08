#!/usr/bin/env python3
# tools/manual-fastrx-chain.py docs/manual/fastrx-chain.svg — draws the manual's Fast RX infographic
# Fast RX infographic for docs/MANUAL.md: what runs in the FPGA, on the board's ARM,
# in IonoSpotter on the PC and in the web application.
import html, sys
W, H = 1240, 900
out = []
E = lambda s: html.escape(s, quote=True)
def T(x, y, s, size=13, fill="#e6edf5", anchor="start", bold=False, italic=False):
    out.append(f'<text x="{x}" y="{y}" fill="{fill}" font-size="{size}" text-anchor="{anchor}"'
               f'{" font-weight=\"bold\"" if bold else ""}{" font-style=\"italic\"" if italic else ""}>{E(s)}</text>')
cols = [
  dict(x=20,  w=280, c="#c39bff", bg="#1d1830", title="FPGA", sub="Red Pitaya's logic · every sample, 122.88 MHz",
       steps=[("IN1 · IN2", ["16-bit ADCs, 122.88 MS/s, both antennas"]),
              ("one DDS, two mixers", ["the tuned frequency on IN1 and on IN2:", "coherent by construction · off = held"]),
              ("CIC → CIC → FIR → half-bands", ["the shared chain, as the band slots", "do it, down to 48 kHz"]),
              ("two half-bands 48 → 24 → 12 kHz", ["only the receivers that are on —", "nobody listening = nothing runs"]),
              ("y = ca·A + cb·B", ["the phasing, sample by sample,", "with the weights the ARM wrote"]),
              ("A, B and y into the DMA ring", ["tagged words, each 12 kHz vector"])],
       delay="filters ≈ 3.6 ms"),
  dict(x=320, w=280, c="#ffb88a", bg="#2a1d16", title="the agent on the ARM", sub="ionospotter-rp · Linux on the board",
       steps=[("reads the ring", ["each receiver's A, B and y"]),
              ("spectra, 20 times a second", ["256-point FFT of A and B, the bins'", "covariances over 0.5 s"]),
              ("the weights", ["Gain: MRC, MVDR when the noise is one", "source, never 1 dB under the better", "antenna · Null · Fixed · IN1 · IN2"]),
              ("ca, cb → the FPGA", ["turned at most 10° a step, taken", "at the next 12 kHz vector"]),
              ("SKRX: y, 12 samples a datagram", ["1 ms of sound, sent the moment it is in"]),
              ("SKRM: the meters, 10 a second", ["SNR of A, B and y · gain · coherence", "· the weight"])],
       delay="datagram 1 ms"),
  dict(x=640, w=270, c="#8fb9ff", bg="#151f2e", title="IonoSpotter", sub="the program on the PC · passes it on",
       steps=[("UDP receive thread", ["SKRX, SKRM straight on — no blocks", "of 2048 samples, no decoder"]),
              ("fastrx.c — a receiver a page", ["takes one of the four, gives it back", "(off on the board) · [fastrx] access"]),
              ("/ws/fastrx", ["binary: 12 × int16 I/Q + its shift", "· the meters as JSON · pong"]),
              ("the web server", ["http :8074 · https :8443 — https", "gives the page its low-delay sound"])],
       delay="LAN ≈ 1 ms"),
  dict(x=950, w=270, c="#39d98a", bg="#13251c", title="the web application", sub="rx.html in the browser",
       steps=[("jitter buffer", ["as short as the packets' spread", "allows: 6–20 ms on a LAN"]),
              ("AudioWorklet — its own thread", ["sinc resampler → IIR filter (CW", "Butterworth 4, SSB/AM Chebyshev 8)", "→ CW · USB · LSB · AM → AGC"]),
              ("the speaker", ["+ the sound card (shown apart)"]),
              ("spectrum + short waterfall", ["1024-point FFT every 80 ms"]),
              ("S-meters IN1 · IN2, Φ, the arrow", ["from the board's meters; the green", "mark = where phasing puts it"]),
              ("decoders, only while open", ["CW DeepCW · RTTY DeepRTTY + classic", "· JTTY WSJT-X's receiver · in workers"])],
       delay="filter 3.8 ms (CW 250 Hz)"),
]
out.append(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" font-family="RC, Roboto Condensed, Arial Narrow, sans-serif">')
out.append('<title>Fast RX — what runs in the FPGA, on the board\'s ARM, in IonoSpotter and in the web application</title>')
out.append('<defs>' + ''.join(
  f'<marker id="m{i}" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" markerHeight="7" orient="auto-start-reverse"><path d="M0,0 L10,5 L0,10 z" fill="{c}"/></marker>'
  for i, c in enumerate(["#c39bff", "#ffb88a", "#8fb9ff", "#39d98a", "#f2b33d"])) + '</defs>')
out.append(f'<rect width="{W}" height="{H}" fill="#0f1621"/>')
T(20, 36, "Fast RX — from both antennas to your speaker in about 25 ms", 22, bold=True)
T(20, 60, "One of the board's four fast receivers. The FPGA tunes and phases it, the ARM works out the weights, IonoSpotter only passes it on, your browser filters and plays it.", 14, "#9fb0c4")
top = 84
boxes = []
for ci, col in enumerate(cols):
    x, w, c = col["x"], col["w"], col["c"]
    out.append(f'<rect x="{x}" y="{top}" width="{w}" height="{H - top - 180}" rx="10" fill="{col["bg"]}" stroke="{c}" stroke-width="2"/>')
    T(x + w / 2, top + 28, col["title"], 19, c, "middle", True)
    T(x + w / 2, top + 48, col["sub"], 13, "#9fb0c4", "middle")
    y = top + 64
    bx = []
    for si, (head, lines) in enumerate(col["steps"]):
        h = 26 + 16 * len(lines)
        out.append(f'<rect x="{x + 12}" y="{y}" width="{w - 24}" height="{h}" rx="6" fill="#1b2533" stroke="{c}" stroke-opacity="0.55"/>')
        T(x + 22, y + 19, head, 14, "#e6edf5", bold=True)
        for li, l in enumerate(lines):
            T(x + 22, y + 36 + 16 * li, l, 12.5, "#b8c6d6")
        bx.append((y, h))
        if si < len(col["steps"]) - 1:
            out.append(f'<line x1="{x + w / 2}" y1="{y + h}" x2="{x + w / 2}" y2="{y + h + 14}" stroke="{c}" stroke-width="2" marker-end="url(#m{ci})"/>')
        y += h + 16
    boxes.append(bx)
    T(x + w / 2, H - 192, f"delay: {col['delay']}", 13, "#f2b33d", "middle", True)

def mid(ci, si): y, h = boxes[ci][si]; return y + h / 2
# between the columns: the ring → the agent; SKRX/SKRM → IonoSpotter; /ws → the page
def link(ci, si, cj, sj, color_i, label, sub=None):
    x1 = cols[ci]["x"] + cols[ci]["w"] - 12; x2 = cols[cj]["x"] + 12
    y1, y2 = mid(ci, si), mid(cj, sj)
    xm = (x1 + x2) / 2
    out.append(f'<path d="M{x1},{y1} C{xm},{y1} {xm},{y2} {x2},{y2}" stroke="{["#c39bff","#ffb88a","#8fb9ff","#39d98a"][color_i]}" stroke-width="3" fill="none" marker-end="url(#m{color_i})"/>')
link(0, 5, 1, 0, 0, "")
link(1, 4, 2, 0, 1, "")
link(1, 5, 2, 0, 1, "")
link(2, 2, 3, 0, 2, "")
# the weights back to the FPGA (inside the board): agent's "ca, cb" → FPGA's combiner
x1 = cols[1]["x"] + 12; x2 = cols[0]["x"] + cols[0]["w"] - 12
y1, y2 = mid(1, 3), mid(0, 4)
out.append(f'<path d="M{x1},{y1} C{(x1+x2)/2},{y1} {(x1+x2)/2},{y2} {x2},{y2}" stroke="#ffb88a" stroke-width="2" stroke-dasharray="6 4" fill="none" marker-end="url(#m1)"/>')

# the control path along the bottom: the page → the board
cy = H - 152
out.append(f'<path d="M{cols[3]["x"] + cols[3]["w"] / 2},{H - 180} L{cols[3]["x"] + cols[3]["w"] / 2},{cy} L{cols[0]["x"] + cols[0]["w"] / 2},{cy} L{cols[0]["x"] + cols[0]["w"] / 2},{H - 180}" stroke="#9fb0c4" stroke-width="2" stroke-dasharray="7 5" fill="none" marker-end="url(#m4)"/>')
T(W / 2, cy + 20, "your tuning, mode, width and antennas: the page → /ws/fastrx (f=…&mode=gain|null|fixed|a|b&lo=&hi=) → IonoSpotter → SKRC 5 → the agent → the DDS and the weights", 13, "#9fb0c4", "middle")
# the delay strip
dy = H - 98
out.append(f'<rect x="20" y="{dy}" width="{W - 40}" height="72" rx="8" fill="#1b2533" stroke="#f2b33d" stroke-opacity="0.7"/>')
T(36, dy + 24, "The delay, antenna → sound card (CW 250 Hz, on a LAN, https):", 15, "#f2b33d", bold=True)
T(36, dy + 46, "FPGA filters 3.6 + a datagram 1 + network ≈ 1 + jitter buffer 6–20 + filter 3.8 + resampler 0.7 + the audio block 2.7  ≈  22–35 ms,", 14, "#e6edf5")
T(36, dy + 64, "plus what the sound card adds (the page shows it apart). The waterfall's sound takes 110–260 ms: blocks of 2048 samples, an STFT, a linear-phase filter and NetEq's buffer.", 13, "#9fb0c4")
out.append('</svg>')
open(sys.argv[1], 'w').write('\n'.join(out) + '\n')
