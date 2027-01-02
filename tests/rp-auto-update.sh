#!/usr/bin/env bash
# The board's agent follows IonoSpotter's upgrade ([rp] auto_update): the
# real ionospotter against rp_manage_test's fake board (its ssh, card and
# start.sh), whose agent calls itself 0.12. Off: it stays. On: the agent is
# brought to this build's within the first minutes, the stream goes and comes
# back by itself, the process lives through it.
#
#   rp-auto-update.sh <ionospotter> <ionospotter-rp-host> <ionospotter-rp-manage-test>
set -uo pipefail
. "$(dirname "$0")/ports.sh"

HL=$1 AG=$(realpath "$2") MT=$3
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-rp-auto.XXXXXX")
PID=
cleanup() {
  [[ -n $PID ]] && kill "$PID" 2>/dev/null
  [[ -f $T/root/agent.pid ]] && kill "$(cat "$T/root/agent.pid")" 2>/dev/null
  rm -rf "$T"
}
trap cleanup EXIT
fails=0
check() { if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi; }

export XDG_CONFIG_HOME=$T/cfg XDG_DATA_HOME=$T/data XDG_STATE_HOME=$T/state
mkdir -p "$T/state/ionospotter"
"$MT" "$AG" board "$T" > "$T/env" 2> "$T/env.log"
check "a board of IonoSpotter's bitstream with an agent 0.12" $?
set -a; . <(grep -E "^[A-Z0-9_]+='" "$T/env"); set +a
card=$T/root/media/mmcblk0p1/apps/ionospotter_rp/ionospotter-rp
export SKIM_RP_AGENT=$AG SKIM_RP_UPD_WAIT_S=4
HTTP=$(gate_ports 3) || exit 1
export SKIM_SCP_URL=http://127.0.0.1:9/ SKIM_HPSDR_DISCOVER=127.0.0.4:$SKIM_RP_P1_PORT
export SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_NCDXF_URL=http://127.0.0.1:9/
export SKIM_DISCOVERY_PORT=$((HTTP + 1))
ini() {  # auto_update
  cat > "$T/headless.ini" <<INI
[radio]
type=hpsdr-p1
host=127.0.0.4
rate=48000
[rp]
stream=skrs
auto_update=$1
[bands]
20m=14045500
[feed]
port=0
[update]
mode=off
hour_utc=$(( (10#$(date -u +%H) + 12) % 24 ))
[status]
console_s=0
http_port=$HTTP
https_port=0
[hub]
port=$((HTTP + 2))
INI
}
streaming() { curl -s "http://127.0.0.1:$HTTP/status.json" | grep -q '"streaming":true'; }
run() { "$HL" --config "$T/headless.ini" > "$T/log" 2>&1 & PID=$!; }

ini false
run
for _ in $(seq 100); do streaming && break; sleep 0.1; done
streaming; check "it streams" $?
sleep 7
! grep -q "agent is older" "$T/log" && grep -q "0.12" "$card"
check "auto_update=false: the agent stays as it is" $?
kill "$PID"; wait "$PID" 2>/dev/null; PID=
sleep 1

ini true
run
for _ in $(seq 100); do streaming && break; sleep 0.1; done
streaming; check "auto_update=true: it streams" $?
for _ in $(seq 300); do grep -q "updated by itself\|update .* failed\|update .* waits" "$T/log" && break; sleep 0.1; done
grep -q "the agent updated by itself, 0.12 " "$T/log"
check "the agent brought up by itself, right after the start" $?
cmp -s "$card" "$AG"; check "… the card has this build's" $?
for _ in $(seq 450); do [[ $(grep -c "SKRS: .* streams\|radio: streaming" "$T/log") -ge 2 ]] && streaming && break; sleep 0.1; done
streaming && [[ $(grep -c "radio: streaming" "$T/log") -ge 2 ]]
check "the stream is back by itself" $?
kill -0 "$PID" 2>/dev/null; check "… in the same process" $?
! grep -q "hub join\|agent.s update .* waits" "$T/log"; check "… which did not take the board for lost" $?
if [[ $fails != 0 ]]; then echo "--- log"; tail -40 "$T/log" | cut -c1-300; tail -5 "$T/env.log" | cut -c1-300; fi
echo "rp-auto-update: $([[ $fails == 0 ]] && echo "all passed" || echo "$fails FAILED")"
exit $((fails > 0))
