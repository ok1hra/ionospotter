#!/usr/bin/env python3
"""Convert WIFILT's OHF fixtures (tools/fixtures/ohf/*.json: upstream
open-hf-2800's own golden vectors at 5ae4fb7 + the extras WIFILT exported from
the pinned upstream with numpy) into the plain text + raw PCM the C gate reads
(no JSON parser in the project). Run once; its output is committed.

Usage: convert.py WIFILT/tools/fixtures/ohf OUTDIR
(golden_l1_l2_v2.json there at upstream v0.7.1-beta.2, fe174cd: v0.6.1's gears N0
N1H N2H N4 N5 and Short-SACKs, v0.7.0's G1H; the rest unchanged since 5ae4fb7)"""
import base64, json, os, sys

src, out = sys.argv[1], sys.argv[2]
gold = json.load(open(os.path.join(src, "golden_l1_l2_v2.json")))
gold1 = json.load(open(os.path.join(src, "golden_l1_v2_vectors.json")))
extra = json.load(open(os.path.join(src, "ohf-extra.json")))
L = []
def f(x): return repr(float(x))
def lst(v): return ",".join(f(x) for x in v)
for rate, v in gold["ldpc"].items():
    L.append("ldpc %s %d %d %s %s" % (rate, v["n_bits"], v["k_bits"], v["coded_hex"], v["coded_sha256"]))
for rate, rvs in gold["harq"].items():
    for rvk, v in rvs.items():
        L.append("harq %s %s %d %s %s" % (rate, rvk[2:], v["n_bits"], v["sha256"], v["prefix_hex"]))
for k, v in gold["interleavers"].items():
    n, tag = k[1:].split("_tag")
    L.append("ilv %s %s %s %s" % (n, tag, v["sha256"], ",".join(str(x) for x in v["first_16"])))
for k, hx in gold["filler"].items():
    L.append("filler %s %s" % (k[2:], hx))
L.append("preamble wide %s" % gold["preambles"]["wide_sha256"])
L.append("preamble narrow %s" % gold["preambles"]["narrow_sha256"])
for name, h in gold["l1_headers"].items():
    b = h.get("beacon") or {}
    L.append("hdr %s %s %s %d %d %d %s %d %d %d %s %d %d %d" % (
        name, h["hex"], h["gear_id"], int(h["narrow_mode"]), h["n_payload_blocks"], h["payload_len"],
        h["callsign"] or "-", h["seq_num"], h["rv"], int(h["is_beacon"]),
        (b.get("grid") or "-"), b.get("pwr_dbm", 0), b.get("caps", 0), b.get("beacon_seq", 0)))
for name, t in extra["constellations"].items():
    L.append("const %s %s %s" % (name, lst(t["re"]), lst(t["im"])))
d = extra["demap_16apsk"]
L.append("demap16 %s %s %s %s" % (f(d["nvar"]), lst(d["y_re"]), lst(d["y_im"]), lst(d["llr"])))
for rate, v in extra["ldpc_decode"].items():
    L.append("ldpcdec %s %d %s %s" % (rate, int(v["converged"]), v["decoded_hex"], lst(v["llr"])))
for k, v in gold["bursts"].items():
    L.append("burst %s %s %d %d %s" % (k, v["header_hex"], v["n_payload_blocks"], v["n_bb_samples"], v["bb_sha256"]))
# v0.6.1: the Compact Narrow Short-SACKs — their fields are export_golden_vectors.py's (the
# vectors hold only the bytes): session ack ok next_rv sub_count bitmap rec_gear snr evm robust
SSACK_FIELDS = {
    "fast_qpsk": "0x5150 73 1 0 5 0 N2H 13.5 -16.5 0",
    "robust_bpsk": "0xBEEF 421 0 1 6 0x2D N0 2.5 -4.0 1",
}
for k, v in sorted(gold.get("short_sacks", {}).items()):
    L.append("ssack %s %s %d %s %s" % (k, v["packed_hex"], v["n_bb_samples"], v["bb_sha256"], SSACK_FIELDS[k]))
for k in ("narrow_beacon", "wide_beacon"):
    v = gold1["bursts"].get(k)
    if v: L.append("beacon %s %s %s" % (k, v["header_hex"], v["bb_sha256"]))
for k, c in extra["rx_captures"].items():
    pcm = base64.b64decode(c["pcm16_b64"])
    open(os.path.join(out, "cap-%s.s16" % k), "wb").write(pcm)
    if k == "beacon":
        L.append("cap %s %d beacon %s %d %d %d" % (k, c["fs"], c["grid"], c["pwr_dbm"], c["caps"], c["seq"]))
    else:
        L.append("cap %s %d %s %s %s %s" % (k, c["fs"], c["gear"], f(c["snr_db"]), f(c["cfo_hz"]), c["payload_hex"]))
open(os.path.join(out, "vectors.txt"), "w").write("\n".join(L) + "\n")
print(len(L), "lines; upstream", extra.get("upstream_commit"))
