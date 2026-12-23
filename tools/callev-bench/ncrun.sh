#!/bin/bash
# ncrun.sh NAME [KNOB=V…] — callev-replay (balanced + knobs) on the 2026-12-03 off-contest 80/40 m dumps
N=$1; shift; K=""; for kv in "$@"; do K="$K --knob $kv"; done
B=${BIN:-/var/tmp/skimmer-iq/cqww/bin/ionospotter-callev-replay}; SCP=/var/tmp/skimmer-iq/callev/40m-20261203-18/master.scp
[ -d "$B" ] && B=$B/ionospotter-callev-replay   # BIN: the binary, or a build dir holding it
for b in 40m 80m; do mkdir -p /var/tmp/skimmer-iq/nc/$b
  chrt -i 0 $B --preset balanced --scp $SCP $K /home/dan/skimmer-cqww2026/extract-bench/nc/$b > /var/tmp/skimmer-iq/nc/$b/$N.jsonl 2>/dev/null & done; wait
