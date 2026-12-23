#!/bin/bash
# rttyrun.sh NAME [PRESET] [KNOB=V…] — the RTTY evidence extractor on real air:
# JARTS WW RTTY 2026, 40 m, 13 band-hours (2026-10-17 21Z … 10-18 09Z) of
# DeepRTTY word dumps, each hour through ionospotter-callev-replay --rtty,
# then rtty_referee.py against the RBN (docs/EXTRACTOR.md, "RTTY").
#   → $OUT/NAME/h<H>.jsonl (spots), $OUT/NAME/score.jsonl (a line an hour);
#   rttysum.py $OUT/NAME … prints the table (dev hours 0 2 4 6 8 10, holdouts
#   1 5 9 12 and 3 7 11 — choose on dev only).
# The dumps (f8_dumps2.sh of 2026-12-03, the recording hd-40m-20261017-201737Z):
#   $F/deep-h<H>/words.wtap(.map); RBN's raw archive of the two days in $RBN.
# Environment: F (dumps), RBN (zips), SCP, BIN (a build dir, or the binary), OUT, HOURS, JOBS.
set -eu
NAME=$1; shift
PRESET=balanced
case "${1:-}" in fast|balanced|strict|v2) PRESET=$1; shift;; esac
HERE=$(cd "$(dirname "$0")" && pwd)
F=${F:-/var/tmp/skimmer-iq/f8c}
RBN=${RBN:-/var/tmp/skimmer-iq/rbn}
SCP=${SCP:-/var/tmp/skimmer-iq/golden/scp/master.scp}
BIN=${BIN:-$HERE/../../builddir}
R=$BIN; [ -d "$R" ] && R=$R/ionospotter-callev-replay
OUT=${OUT:-/var/tmp/skimmer-iq/rtty-bench}
JOBS=${JOBS:-4}
S0=1792268257.306                   # the recording's start (unix)
D=$OUT/$NAME; mkdir -p "$D"
k=""; for kv in "$@"; do k="$k --knob $kv"; done
for h in ${HOURS:-$(seq 0 12)}; do
  while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do sleep 1; done
  # shellcheck disable=SC2086
  ( nice -n 10 "$R" --rtty --preset "$PRESET" --scp "$SCP" --p $k "$F/deep-h$h" \
      > "$D/h$h.jsonl" 2> /dev/null ) &
done
wait
: > "$D/score.jsonl"
for h in ${HOURS:-$(seq 0 12)}; do
  t0=$(python3 -c "print($S0+2543+3600*$h)"); t1=$(python3 -c "print($S0+2543+3600*($h+1))")
  r=$(python3 -I "$HERE/rtty_referee.py" --rbn "$RBN/20261017.zip" "$RBN/20261018.zip" --scp "$SCP" \
        --lo 7002 --hi 7089 --t0 "$t0" --t1 "$t1" --spots "$D/h$h.jsonl" --json)
  echo "{\"h\":$h,\"run\":\"$NAME\",\"r\":$r}" >> "$D/score.jsonl"
done
echo "$D/score.jsonl"
