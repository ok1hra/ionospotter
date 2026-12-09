#!/bin/bash
# What phasing really gave, measured on the samples (docs/PHASING.md, "The
# truth bench"): every recorded pair of a directory ([record] of a phased
# band: X.cf32 + X-b.cf32) replayed phased through the whole CW pipeline
# with the combiner's tap on (SKIM_DUMP_PHASE), then ionospotter-phase-truth
# over each dump — per transmission the SNR of antenna A, of antenna B and
# of the combiner's output on the very same samples, what one weight could
# have given, and what the combiner's own numbers and every station report
# said beside it. phase-calls-bench.sh counts what a spotter is for; this
# says where the dB went, a transmission at a time.
#
#   tools/phase-truth-bench.sh BUILDDIR PAIRDIR [OUTDIR]
#   tools/phase-truth-sum.py OUTDIR [OUTDIR2 …]       the tables; several runs
#                                                     side by side on the first's
#                                                     transmissions
#
#   MODE=auto          the phased mode (auto, mvdr, mrc, a, b)
#   ENGINE=v4          the CW engine
#   EXTRACT=balanced   the extractor (current = the text extractor: many more
#                      station reports to judge)
#   OPT=               SKIM_REPLAY_PHASE_OPT, e.g. "layer2=0" or "tc=2"
#   JOBS=4             pairs side by side
#   KEEP=1             keep the dumps (about 1.2 GB a 3-minute pair at 96 kHz)
#
# The fixtures are not touched; OUTDIR (default: a new one under $TMPDIR)
# gets <pair>.truth, <pair>.out / .err and all.truth — every pair it holds,
# so a second PAIRDIR run into the same OUTDIR is added to the first.
set -u
B=${1:?usage: phase-truth-bench.sh BUILDDIR PAIRDIR [OUTDIR]}
D=${2:?usage: phase-truth-bench.sh BUILDDIR PAIRDIR [OUTDIR]}
OUT=${3:-$(mktemp -d "${TMPDIR:-/tmp}/phase-truth.XXXXXX")}
MODE=${MODE:-auto}
ENGINE=${ENGINE:-v4}
EXTRACT=${EXTRACT:-balanced}
OPT=${OPT:-}
JOBS=${JOBS:-4}
KEEP=${KEEP:-}
B=$(cd "$B" && pwd)
D=$(cd "$D" && pwd)
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
for x in ionospotter-replay ionospotter-phase-truth; do
  [ -x "$B/$x" ] || { echo "$B/$x: not built" >&2; exit 2; }
done

pairs=()
for a in "$D"/*.cf32; do
  case $a in *-b.cf32) continue ;; esac
  [ -f "${a%.cf32}-b.cf32" ] && [ -f "$a.meta" ] && pairs+=("$a")
done
[ ${#pairs[@]} -gt 0 ] || { echo "no pairs (X.cf32 + X-b.cf32 + X.cf32.meta) in $D" >&2; exit 2; }

one() {          # A-file
  local a=$1 base d
  base=$(basename "${a%.cf32}")
  d="$OUT/$base.dump"
  rm -rf "$d"
  mkdir -p "$d"
  # the replay finds B by the .meta's pair_b, beside A: run on links of our own
  ln -sf "$a" "$d/a.cf32"
  ln -sf "${a%.cf32}-b.cf32" "$d/a-b.cf32"
  sed -e 's/^pair_b:.*/pair_b: a-b.cf32/' "$a.meta" > "$d/a.cf32.meta"
  ( cd "$d" && env SKIM_CW_ENGINE="$ENGINE" SKIM_EXTRACT="$EXTRACT" SKIM_REPLAY_PHASE="$MODE" \
      SKIM_REPLAY_PHASE_OPT="$OPT" SKIM_REPLAY_FEED=new SKIM_DUMP_PHASE="$d" \
      "$B/ionospotter-replay" a.cf32 > "$OUT/$base.out" 2> "$OUT/$base.err" )
  "$B/ionospotter-phase-truth" "$d" --label "$base" > "$OUT/$base.truth" 2>> "$OUT/$base.err"
  cp "$d/ev.tsv" "$OUT/$base.ev.tsv" 2>/dev/null     # what every station report was told
  [ -n "$KEEP" ] || rm -rf "$d"
}

n=0
for a in "${pairs[@]}"; do
  one "$a" &
  n=$((n + 1))
  [ $((n % JOBS)) -eq 0 ] && wait
done
wait
# every pair OUTDIR holds (a second PAIRDIR into the same OUTDIR adds to it)
for f in "$OUT"/*.truth; do
  [ "$(basename "$f")" = all.truth ] || cat "$f"
done > "$OUT/all.truth.tmp" && mv "$OUT/all.truth.tmp" "$OUT/all.truth"
echo "phase-truth-bench: ${#pairs[@]} pairs of $D, mode $MODE, CW $ENGINE → $OUT ($(grep -c '^T' "$OUT/all.truth") transmissions)"
here=$(dirname "$0")
[ -x "$here/phase-truth-sum.py" ] && "$here/phase-truth-sum.py" "$OUT"
