#!/bin/bash
# extcmp-retro.sh — the extractors' comparison against the RBN after the fact,
# from [datalog] sessions (2026-12-13, Dan: "udělej zpětné srovnání z datalogu").
#
#   tools/extcmp-retro.sh BUILDDIR OUTDIR SCP PATT3CH X CALL SESSION_DIR...
#
# PATT3CH: the RBN's patt3ch.lst for the Gated Rule ("-" = none: MASTER.SCP);
# X: the extractors, e.g. strict,v2,gated; CALL: "-" = the first session's
# [feed] call.
#
# Each session (a [datalog] dir: words-cw.wtap, words-<band>.map, meta.jsonl,
# rbn-*.txt — [datalog] with the words and rbn= on) → its spots of every
# extractor named (ionospotter-extcmp-retro spots, four sessions at a time,
# nice 15; the session's own [filter] from its meta.jsonl) → one judge over all
# of them in time order → OUTDIR/extcmp.tsv, as the live comparison writes it
# (src/headless/extcmp.c). The first named is "in use", the others shadow 1 and
# 2. CALL = the RBN login whose own spots are left out.
#
# The file goes into the state dir (<state>/ionospotter/extcmp.tsv) only while
# no IonoSpotter with a shadow runs there: a running one rewrites it from what
# it holds.
set -u
if [[ $# -lt 7 ]]; then
  echo "usage: $0 BUILDDIR OUTDIR SCP PATT3CH|- X CALL|- SESSION_DIR..." >&2
  exit 2
fi
B=$1 OUT=$2 SCP=$3 PATT=$4 X=$5 CALL=$6
shift 6
[[ $PATT == - ]] && PATT=""
[[ $CALL == - ]] && CALL=""
mkdir -p "$OUT/sp"
export B OUT SCP PATT X
one() {
  local d=$1 n; n=$(basename "$d")
  python3 -I -c 'import json,sys; d=json.loads(open(sys.argv[1]).readline()); open(sys.argv[2],"w").write(d["data"]["config"])' \
    "$d/meta.jsonl" "$OUT/sp/$n.ini" || return 1
  nice -n 15 "$B/ionospotter-extcmp-retro" spots --x "$X" --scp "$SCP" ${PATT:+--patterns "$PATT"} \
    --config "$OUT/sp/$n.ini" "$d" > "$OUT/sp/$n.tsv" 2> "$OUT/sp/$n.err"
  tail -n1 "$OUT/sp/$n.err"
}
export -f one
printf '%s\n' "$@" | sort | xargs -P 4 -I{} bash -c 'one "$@"' _ {}
if [[ -z $CALL ]]; then
  first=$(printf '%s\n' "$@" | sort | head -1)
  CALL=$(sed -n 's/^call=\(.*\)/\1/p' "$OUT/sp/$(basename "$first").ini" | head -1)
fi
args=()
for d in $(printf '%s\n' "$@" | sort); do args+=("$d=$OUT/sp/$(basename "$d").tsv"); done
rm -f "$OUT/extcmp.tsv"
nice -n 15 "$B/ionospotter-extcmp-retro" judge --call "$CALL" --out "$OUT" "${args[@]}"
echo "$OUT/extcmp.tsv: $(grep -vc '^#' "$OUT/extcmp.tsv") rows"
