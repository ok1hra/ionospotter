#!/bin/bash
# fullrun.sh NAME [KNOB=V…] — callev-replay (balanced + knobs) on every CQWW band-hour (extract-full),
# 3 at once under SCHED_IDLE, into /var/tmp/skimmer-iq/cqww/NAME/<piece>.jsonl (resumable)
N=$1; shift; O=/var/tmp/skimmer-iq/cqww/$N; mkdir -p $O
B=${BIN:-/var/tmp/skimmer-iq/cqww/bin/ionospotter-callev-replay}
[ -d "$B" ] && B=$B/ionospotter-callev-replay   # BIN: the binary, or a build dir holding it
SCP=/var/tmp/skimmer-iq/callev/20m-20261128-19/master.scp
K=""; for kv in "$@"; do K="$K --knob $kv"; done
export B SCP K O
ls -d /home/dan/skimmer-cqww2026/extract-full/*/ | while read d; do n=$(basename $d); [ -f $d/done ] && [ ! -f $O/$n.jsonl ] && echo $d; done |
  xargs -P ${NPROC:-3} -I{} bash -c 'n=$(basename {}); chrt -i 0 $B --preset balanced --scp $SCP $K {} > $O/$n.jsonl.tmp 2>/dev/null && mv $O/$n.jsonl.tmp $O/$n.jsonl'
echo "done $N $(ls $O/*.jsonl | wc -l)"
