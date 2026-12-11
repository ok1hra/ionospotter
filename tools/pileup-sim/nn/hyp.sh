#!/bin/sh
# hyp.sh VARIANT SCENEDIR… — the learned extractor's rows (SKIM_CALLEV_HYP):
# ionospotter-callev-replay with VARIANT's knobs (tools/pileup-sim/variants.txt)
# writes SCENEDIR/hyp-VARIANT.tsv (every decision's rows) beside
# SCENEDIR/spots-VARIANT.jsonl (the rules' own spots, the comparison).
# Environment: BUILD (the build dir), VARIANTS, PARALLEL (4).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
BUILD=${BUILD:-$HERE/../../../builddir}
VARIANTS=${VARIANTS:-$HERE/../variants.txt}
VAR=$1; shift
LINE=$(awk -v v="$VAR" '$1==v' "$VARIANTS")
[ -n "$LINE" ] || { echo "hyp.sh: no variant $VAR in $VARIANTS" >&2; exit 2; }
export BUILD VAR LINE
printf '%s\n' "$@" | xargs -P "${PARALLEL:-4}" -I{} sh -c '
  D={}
  SCP=$(python3 -c "import json;print(json.load(open(\"$D/scene.json\"))[\"scp\"])")
  set -- $LINE; shift; P=$1; shift
  k=""; for kv in "$@"; do k="$k --knob $kv"; done
  SKIM_CALLEV_HYP="$D/hyp-$VAR.tsv" "$BUILD/ionospotter-callev-replay" --preset "$P" --scp "$SCP" --p $k "$D" \
    > "$D/spots-$VAR.jsonl" 2>/dev/null'
