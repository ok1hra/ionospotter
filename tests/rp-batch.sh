#!/usr/bin/env bash
# rp-batch gate: the agent's ring reader shows its slots' positions to the
# other threads once a batch of 16 bursts (rp/agent/ionospotter-rp.c
# SK_BATCH_BURSTS, docs/REDPITAYA.md "Positions seen once a batch"), and
# nothing else may differ from showing them at every sample: the datagrams
# byte for byte (and as agent 0.14 sent them: the hash), the ends of a batch,
# a ring that ran over inside one, random words. And it must save: far fewer
# positions, with the fast variant's helper words among them too.
#
#   rp-batch.sh <ionospotter-rp-batch-0-test> <ionospotter-rp-batch-16-test>
#
# The replay and the edges are Pavel OK2PMU's (src/rp_batch_test.c).
# Part of IonoSpotter. GPL-3.0-or-later.
set -uo pipefail
B0=$1 B16=$2
AS_014=3e94574ab378853ce83fc4680a69dd8367f88a480b56076207afc1847fec8aff
SEEDS=24

T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-rp-batch.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
fails=0
check() { if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi; }
num() { awk -v k="$1" '{ for (i = 1; i < NF; i++) if ($i == k) { print $(i + 1); exit } }' "$2"; }

echo "22 streams, 4512 kS/s:"
"$B0" replay "$T/0.skrs" > "$T/r0" 2> "$T/err"; res=$?
"$B16" replay "$T/16.skrs" > "$T/r16" 2>> "$T/err"; res=$((res + $?))
check "both run: every sample at its place, no position before its sample" $res
[[ $res == 0 ]] || cat "$T/err"
[[ $(sha256sum < "$T/0.skrs" | cut -c1-64) == "$AS_014" ]]; check "at every sample: the datagrams are agent 0.14's" $?
cmp "$T/0.skrs" "$T/16.skrs"; res=$?
check "once a batch: the same datagrams, $(num datagrams "$T/r16")" $res
n=$(num samples "$T/r0") p0=$(num positions "$T/r0") p16=$(num positions "$T/r16")
[[ ${n:-0} -gt 0 && ${p0:-0} -ge $n && $((${p16:-$n} * 10)) -lt $n ]]
check "positions shown for $n samples: $p0, once a batch $p16" $?

echo "the ends of a batch, and ticks missing inside one:"
for c in "1 4" "0 40" "14 40" "15 40" "16 40" "31 40" "39 40"; do
  set -- $c
  res=0
  for gap in 15 16; do
    for b in "$B0" "$B16"; do "$b" edge $gap "$1" "$2" 2> "$T/err" || { res=1; cat "$T/err"; }; done
  done
  check "burst $1 of $2: 15 missing = read on, 16 = lapped, a new sync" $res
done

echo "random words, the whole state after every look at the ring:"
same=0
for ((s = 1; s <= SEEDS; s++)); do
  "$B0" fuzz $s > "$T/f0" 2> "$T/err" && "$B16" fuzz $s > "$T/f16" 2>> "$T/err" && cmp "$T/f0" "$T/f16" &&
    same=$((same + 1)) || { echo "  seed $s:"; grep -v "ran over" "$T/err" | head -3; }
  tail -1 "$T/f0" >> "$T/last"
done
[[ $same == "$SEEDS" ]]; check "$same of $SEEDS sequences the same" $?
read -r missing unknown overruns < <(awk '{ m += $3; u += $6; o += $7 } END { print m, u, o }' "$T/last")
[[ $missing -gt 0 && $unknown -gt 0 && $overruns -gt 0 ]]
check "… with gaps ($missing samples), unknown words ($unknown) and a ring that ran over ($overruns)" $?

"$B0" round 2> "$T/err" && "$B16" round 2>> "$T/err"; res=$?
check "a slot back when its index has gone 2^32 on: a new timeline" $res
[[ $res == 0 ]] || cat "$T/err"

"$B0" heads > "$T/w0" 2> "$T/err" && "$B16" heads > "$T/w16" 2>> "$T/err" && cmp "$T/w0" "$T/w16"; res=$?
check "a word of each of the 65536 beginnings: the same state" $res

echo "48 kHz slots alone on the fast variant, its packer kept going:"
"$B0" helpers > "$T/h0" && "$B16" helpers > "$T/h16"; check "both run" $?
h0=$(num positions "$T/h0") h16=$(num positions "$T/h16")
[[ $(num samples "$T/h0") == $(num samples "$T/h16") && ${h16:-0} -gt 0 && $((h16 * 4)) -lt ${h0:-0} ]]
check "a word nobody wants ends no batch: positions $h0, once a batch $h16" $?

if [[ $fails == 0 ]]; then echo "rp-batch: all passed"; else echo "rp-batch: $fails failed"; exit 1; fi
