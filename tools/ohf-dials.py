#!/usr/bin/env python3
"""OHF's default dials from open-hf-2800's band plan profiles.

    python3 -I tools/ohf-dials.py UPSTREAM_CHECKOUT

Reads UPSTREAM_CHECKOUT/profiles/*.toml (schema_version 1: every band's
[[bands.calling]] presets) and prints the union of their calling
frequencies — a spotter listens to every region's, not one profile's — as
src/headless/ohf_dials.c's SKIM_OHF_DIALS and web/app.js's OHF_DIALS want
them. A dial is narrow (`n`: the four 500 Hz slots only) when every profile
that names it calls it narrow; one that names it wide makes it whole (wide +
slots). A dial carries the Deep-SNR beacons (OHFD30/60/120, v0.6.0) when it
is narrow or a profile's note names OHFD there ("500 Hz + OHFD", "quiet
shared Narrow/OHFD"). Bands the receivers cannot take (above 6 m) are left
out.

Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
"""
import pathlib
import subprocess
import sys
import tomllib

SHORT = {"iaru-r1": "R1", "iaru-r2": "R2", "iaru-r3": "R3", "uk-rsgb": "UK", "us-fcc": "US", "unrestricted": "any"}
BANDS = ["160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m", "6m"]


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__.strip().splitlines()[2].strip(), file=sys.stderr)
        return 2
    root = pathlib.Path(sys.argv[1])
    dials: dict[int, dict] = {}
    revs = []
    for path in sorted((root / "profiles").glob("*.toml")):
        prof = tomllib.loads(path.read_text(encoding="utf-8"))
        revs.append(f"{prof['id']} {prof.get('revision', '?')}")
        for band in prof.get("bands", []):
            if band["band"] not in BANDS:
                continue
            for c in band.get("calling", []):
                d = dials.setdefault(int(c["dial_hz"]), {"band": band["band"], "narrow": True, "ohfd": False,
                                                         "who": [], "tip": []})
                d["narrow"] = d["narrow"] and c.get("mode") == "narrow"
                d["ohfd"] = d["ohfd"] or "OHFD" in c.get("note", "")
                d["who"].append(prof["id"])
                d["tip"].append(f"{prof.get('name', prof['id'])}: {c.get('label', '')}, {c.get('mode', '')}"
                                f"{' — ' + c['note'] if c.get('note') else ''}")
    try:
        commit = subprocess.run(["git", "-C", str(root), "rev-parse", "--short=7", "HEAD"], capture_output=True,
                                text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        commit = "?"
    print(f"/* open-hf-2800 {commit}, profiles/: {', '.join(revs)} */")
    def deep(d):
        return d["narrow"] or d["ohfd"]
    for hz in sorted(dials):
        d = dials[hz]
        print(f'  {{ "{d["band"]}", {hz}, {"TRUE" if d["narrow"] else "FALSE"}, {"TRUE" if deep(d) else "FALSE"} }},'
              f'   /* {", ".join(d["who"])} */')
    print()
    # web/app.js: [band, Hz, narrow, the band plans in short, each one's own words, OHFD]
    def short(who):
        if len(who) == len(revs):
            return "all"
        return " ".join(SHORT[w] for w in sorted(who, key=list(SHORT).index))

    def js(t):
        return t.replace("\\", "\\\\").replace("'", "\\'")
    print("const OHF_DIALS = [")
    for hz in sorted(dials):
        d = dials[hz]
        print(f"  ['{d['band']}', {hz}, {'true' if d['narrow'] else 'false'}, '{short(d['who'])}',"
              f" '{js(chr(10).join(d['tip']))}', {'true' if deep(d) else 'false'}],".replace("\n", "\\n"))
    print("];")
    print()
    print(" ".join(f"{hz / 1e6:g}{'n' if dials[hz]['narrow'] else ''}" for hz in sorted(dials)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
