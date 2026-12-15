#!/usr/bin/env bash
# rp-slot-check.sh HOST CARRIER_HZ BIT [STARTS] [OUTDIR]
#
# IonoSpotter's own bitstream on a real board, start after start (docs/BOARDS.md
# "Live checks"): does every slot keep its own frequency at every sync, are two
# slots on one frequency bit-identical, how do IN1 and IN2 compare on one carrier.
#
#   HOST        the board (root over ssh with IonoSpotter's key: connect it
#               once first — ionospotter --redpitaya connect HOST)
#   CARRIER_HZ  one steady carrier both inputs hear: a time signal, a broadcast
#               station's carrier, best a generator (split to IN1 and IN2 for
#               the phase); it must stand ≥ 15 dB over the noise at 48 kHz
#   BIT         the bitstream to test (fpga/bin/ionospotter_rp_<board>[_fast].bit)
#   STARTS      syncs to try (default 6); OUTDIR (default ./slot-check-<time>)
#
# On the board: the agent and the board's own servers are stopped (a clean stop:
# the watchdog disarmed), BIT is loaded from RAM, rp/spike/skrf records the
# slots, and at the end the card's start.sh runs again — what the board runs
# after a boot comes back. The FPGA is reloaded twice: someone should be near
# the board the first time it is done on a board of a new kind. Never reboots.
#
# Needs: skrf for ARM (SKRF=…, default builddir/skrf-armhf; built here by
# rp/build-arm.sh when missing — podman), cc + libfftw3f for tools/skrf-check.c.
# Exit 0: every start had every slot right and the twins identical.
set -u
HOST=${1:?HOST}; CARRIER=${2:?CARRIER_HZ}; BIT=${3:?BIT}; STARTS=${4:-6}
OUT=${5:-slot-check-$(date -u +%Y%m%dT%H%MZ)}
top=$(cd "$(dirname "$0")/.." && pwd)
state=${IONO_STATE:-${XDG_STATE_HOME:-$HOME/.local/state}/ionospotter}
KEY=${SSH_KEY:-$state/rp/id_ed25519}; KH=${KNOWN_HOSTS:-$state/rp/known_hosts}
SSH=(ssh -i "$KEY" -o UserKnownHostsFile="$KH" -o BatchMode=yes -o ConnectTimeout=8 "root@$HOST")
SCP=(scp -q -i "$KEY" -o UserKnownHostsFile="$KH" -o BatchMode=yes)
mkdir -p "$OUT"; exec > >(tee -a "$OUT/log.txt") 2>&1
echo "rp-slot-check $(date -u +%FT%TZ): $HOST, carrier $CARRIER Hz, $(basename "$BIT"), $STARTS starts"

SKRF=${SKRF:-$top/builddir/skrf-armhf}
if [[ ! -s $SKRF ]]; then
  echo "building skrf for ARM (rp/build-arm.sh, podman)…"
  "$top/rp/build-arm.sh" "$top/rp/spike/skrf.c" "$SKRF" || { echo "no skrf: build it (rp/build-arm.sh) or set SKRF="; exit 2; }
fi
CHK=$OUT/skrf-check
cc -O2 -o "$CHK" "$top/tools/skrf-check.c" -lfftw3f -lm || { echo "skrf-check did not build (libfftw3f?)"; exit 2; }
[[ -s $BIT ]] || { echo "$BIT: no such bitstream"; exit 2; }
"${SSH[@]}" true || { echo "no ssh to $HOST with $KEY (ionospotter --redpitaya connect $HOST first)"; exit 2; }

echo "== stopping what runs on the board, loading $(basename "$BIT")"
"${SCP[@]}" "$SKRF" "root@$HOST:/tmp/skrf" && "${SCP[@]}" "$BIT" "root@$HOST:/tmp/slotcheck.bit" || exit 2
"${SSH[@]}" 'for s in /media/mmcblk0p1/apps/*/stop.sh; do sh $s >/dev/null 2>&1; done; sleep 2
  chmod +x /tmp/skrf; cat /tmp/slotcheck.bit > /dev/xdevcfg && /tmp/skrf info' | tee "$OUT/info.txt"
N=$(sed -n 's/^SKRF [0-9.]*, \([0-9]*\) slots.*/\1/p' "$OUT/info.txt")
VER=$(sed -n 's/^SKRF \([0-9.]*\),.*/\1/p' "$OUT/info.txt")
if [[ -z $N ]]; then echo "the bitstream did not answer as IonoSpotter's (skrf info)"; N=-1; fi
if [[ $N == 0 ]]; then echo "no band slot (a Zynq-7010's fast variant: its fast receivers alone) — nothing for this check"; fi
restore() {
  echo "== the card's start.sh again (what the board runs after a boot)"
  "${SSH[@]}" 'rm -f /tmp/skrf /tmp/slotcheck.bit /tmp/sc-*; setsid /media/mmcblk0p1/start.sh </dev/null >/dev/null 2>&1 &'
}
trap restore EXIT
[[ $N -gt 0 ]] || exit $(( N < 0 ))
echo "bitstream $VER, $N slots"

# the steps: N carriers' offsets inside each rate's passband
s384=$(( 150000 / N / 100 * 100 )); (( s384 > 5000 )) && s384=5000
s48=$(( 20000 / N / 100 * 100 )); (( s48 > 2500 )) && s48=2500
bad=0
run_map() {   # RATE_K STEP TAG
  local rk=$1 st=$2 tag=$3 args="" s
  for ((s = 0; s < N; s++)); do args+=" $((CARRIER - st * (s + 1))):$rk:1"; done
  "${SSH[@]}" "cd /tmp && ./skrf run 2 /tmp/sc-$tag $args | tail -2" >> "$OUT/skrf.txt"
  "${SCP[@]}" "root@$HOST:/tmp/sc-$tag-s*.cf32" "$OUT/" && "${SSH[@]}" "rm -f /tmp/sc-$tag-*"
  local files=() ; for ((s = 0; s < N; s++)); do files+=("$OUT/sc-$tag-s$s.cf32"); done
  echo "-- $tag: $rk kHz, slot s at carrier − $st·(s+1) Hz"
  "$CHK" xmap $((rk * 1000)) "$st" "${files[@]}" || bad=$((bad + 1))
  rm -f "${files[@]}" "$OUT"/sc-$tag-s*.meta
}
for ((i = 1; i <= STARTS; i++)); do
  echo "== start $i"
  run_map 384 "$s384" "384-$i"
  run_map 48 "$s48" "48-$i"
  if (( N >= 4 )); then           # twins: two slots on IN1, two on IN2, one frequency
    f=$((CARRIER - 5000))
    "${SSH[@]}" "cd /tmp && ./skrf run 2 /tmp/sc-tw $f:96:1 $f:96:1 $f:96:2 $f:96:2 >/dev/null"
    "${SCP[@]}" "root@$HOST:/tmp/sc-tw-s[0-3].cf32" "$OUT/" && "${SSH[@]}" "rm -f /tmp/sc-tw-*"
    # past the first 0.25 s: the filters' memory of the run before (other frequencies)
    for p in "0 1" "2 3"; do
      set -- $p
      echo -n "IN$(( $1 / 2 + 1 )) "; "$CHK" same "$OUT/sc-tw-s$1.cf32" "$OUT/sc-tw-s$2.cf32" 24000 || bad=$((bad + 1))
    done
    rm -f "$OUT"/sc-tw-*
  fi
done

echo "== IN1 against IN2 on the carrier (meaningful with one signal split to both)"
"${SSH[@]}" "cd /tmp && ./skrf run 10 /tmp/sc-ph $((CARRIER - 5000)):96:1 $((CARRIER - 5000)):96:2 | tail -1"
"${SCP[@]}" "root@$HOST:/tmp/sc-ph-s[01].cf32" "$OUT/" && "${SSH[@]}" "rm -f /tmp/sc-ph-*"
"$CHK" phase "$OUT/sc-ph-s0.cf32" "$OUT/sc-ph-s1.cf32" 96000 -5000 | tee "$OUT/phase.txt"
rm -f "$OUT"/sc-ph-s*.cf32 "$OUT"/sc-ph-s*.meta "$CHK"

echo "== skrf's own words (peaks of 32768, CPU, how far behind):"; cat "$OUT/skrf.txt"
if (( bad == 0 )); then echo "RESULT: PASS — $STARTS starts, every slot its own, twins identical"; else echo "RESULT: FAIL — $bad checks wrong (above)"; fi
exit $(( bad > 0 ))
