#!/bin/sh
# set.sh OUTDIR [dev|test] — the scene set (tools/pileup-sim/README.md): every
# kind, several seeds; then run.sh on each (PARALLEL scenes at once) and
# sum.py over the verdicts. The test set uses other seeds and the other
# half of MASTER.SCP's calls; it is locked: run it once a candidate.
# MODE=rtty: the same set in RTTY (scene.py --mode rtty; no cwt — a CW kind;
# 20 m's RTTY part, variants-rtty.txt).
set -eu
OUT=$1
SPLIT=${2:-dev}
HERE=$(cd "$(dirname "$0")" && pwd)
PARALLEL=${PARALLEL:-4}
export IDLE
mkdir -p "$OUT"
S=1; [ "$SPLIT" = test ] && S=100001
S=${SEED:-$S}   # a new locked set: other seeds (SEED=200001 — the second one, 2026-12-11)
MODE=${MODE:-cw}
gen() { # name args…
  n=$1; shift
  if [ "$MODE" = rtty ]; then
    [ "${n%%-*}" = cwt ] && return 0
    set -- "$@" --mode rtty --center 14085000
  fi
  [ -s "$OUT/$n/scene.json" ] || python3 "$HERE/scene.py" "$OUT/$n" --split "$SPLIT" "$@"
}
N=${N:-1}   # scale: N=3 = three times the scenes of each kind
i=0; while [ $i -lt $((4 * N)) ]; do
  gen contest-$i --kind contest --seed $((S + i)) --runs 10 --activity 1.0 --snr=-3:25 --hoppers 2 --qsy
  i=$((i + 1)); done
i=0; while [ $i -lt $((2 * N)) ]; do
  gen cwt-$i --kind cwt --seed $((S + 1000 + i)) --runs 8 --activity 0.8 --snr=-3:25
  gen ragchew-$i --kind ragchew --seed $((S + 2000 + i)) --runs 6 --snr=0:25 --nonscp 0.3
  i=$((i + 1)); done
i=0; while [ $i -lt $N ]; do
  gen split-$i --kind split --seed $((S + 3000 + i)) --runs 6 --activity 1.5 --snr=0:25
  gen skip-$i --kind skip --seed $((S + 4000 + i)) --runs 6 --snr=0:25
  gen flutter-$i --kind contest --seed $((S + 5000 + i)) --runs 8 --snr=5:30 --presets ccir-flutter,midlat-moderate
  i=$((i + 1)); done
IDLE=""; command -v chrt >/dev/null && IDLE="chrt -i 0"   # SCHED_IDLE: the live service first
ls -d "$OUT"/*/ | xargs -P "$PARALLEL" -I{} sh -c 'STAGE=${STAGE:-render} JOBS=2 $IDLE "$0" {} > {}/run.out 2>&1 || echo "FAIL {}"' "$HERE/run.sh"
V=$HERE/variants.txt; [ "$MODE" = rtty ] && V=$HERE/variants-rtty.txt
python3 "$HERE/sum.py" "$OUT"/*/ --variants "${VARIANTS:-$V}"
