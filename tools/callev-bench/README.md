# callev-bench — the evidence extractor on real air (F0 of extractor v2)

The recordings: `~/skimmer-cqww2026` on hra3 — a link to `/mnt/hra2/skimmer-cqww2026`, hra2's NFS: mount
it first — (CQ WW CW 2026, 254 band-hours of CW v4 word dumps in
`extract-full/`, the bench of 2026-12-01…04 in `extract-bench/`; README.txt there) and the off-contest
80/40 m dumps of 2026-12-03 (`extract-bench/nc/`). The referee is skimmer-compare's (RBN, CW Skimmer
Server as W) on its logs (`skimmer-compare/logs`, session 20261123-222135).

    tools/callev-bench/fullrun.sh NAME [KNOB=V…]   # every CQWW band-hour → /var/tmp/skimmer-iq/cqww/NAME/
    tools/callev-bench/ncrun.sh NAME [KNOB=V…]     # 80 m + 40 m off a contest → /var/tmp/skimmer-iq/nc/{80m,40m}/NAME.jsonl
    tools/callev-bench/rttyrun.sh NAME [PRESET] [KNOB=V…]   # JARTS 2026 40 m RTTY, 13 band-hours → /var/tmp/skimmer-iq/rtty-bench/NAME/

The first two run a frozen copy of ionospotter-callev-replay (`BIN` — in all three the binary or a
build dir holding it —, default /var/tmp/skimmer-iq/cqww/bin/ionospotter-callev-replay; fullrun.sh 3 band-hours at once, `NPROC`) under
SCHED_IDLE, MASTER.SCP of the time (the callev fixtures'). The scorers are extract-bench's
`scorefull.py` and `nc/score_nc.py` with three paths changed for hra3: their `sys.path` to
`~/skimmer-cqww2026/extract-bench`, `FULL`/sets.txt/nc dirs to where the data is, and the compare
config to a copy of `skimmer-compare/compare.ini` in `/var/tmp/skimmer-iq/cqww/cfg/` (logs absolute,
`headless_ini` = the recording's `config/headless.ini.now`, `scp` the CQWW fixture's; a `web` link
beside `cfg/` for the map data). Today's balanced reproduces EXTRACTOR.md: CQWW recall 87.4, held 1.6,
bust 0.3 (W 80.5 / 1.1 / 3.0); off a contest 79.9 / 5.1 / 1.3 (W 74.1 / 0 / 1.5).

rttyrun.sh runs `--rtty` on DeepRTTY word dumps of the recording hd-40m-20261017-201737Z (`F`, default
/var/tmp/skimmer-iq/f8c), scores each hour with `rtty_referee.py` against the RBN's archive of the two
days (`RBN`, /var/tmp/skimmer-iq/rbn); its `BIN` defaults to the tree's builddir.
`rttysum.py OUT/NAME…` prints the table: dev hours 0 2 4 6 8 10, holdouts 1 5 9 12 and 3 7 11.
