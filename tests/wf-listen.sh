#!/usr/bin/env bash
# The waterfall's listeners (2026-12-09, Dan: no cap fixed in the code):
# ionospotter on the mock source and pages on /ws/waterfall
# (tests/wf-listen-client.js) — eight listeners at once, each its sound, the
# audio threads' load in status.json; then with a costly listener
# (SKIM_WF_AUDIO_SLOW_US) the next one only while measured room is left.
#
#   wf-listen.sh <ionospotter> <node>
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

HL=$1 NODE=$2
NF=()
if ! "$NODE" -e 'process.exit(typeof WebSocket === "function" ? 0 : 1)' 2>/dev/null; then
  if "$NODE" --experimental-websocket -e 'process.exit(typeof WebSocket === "function" ? 0 : 1)' 2>/dev/null; then
    NF=(--experimental-websocket)
  else
    echo "wf-listen: this node has no WebSocket — skipped"; exit 77
  fi
fi
D=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-wflisten.XXXXXX")
PID=
cleanup() { [[ -n $PID ]] && kill "$PID" 2>/dev/null; wait 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT

fails=0
check() {
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi
}
py() { python3 -c "import json,sys; d=json.loads(sys.argv[1]); print($1)" "$2"; }

start() {   # extra env…
  GP=$(gate_ports 2) || exit 1            # the page, discovery
  HTTP=$GP
  printf '[radio]\ntype=mock\nrate=96000\n[bands]\n40m=7045500 none\n[feed]\nport=0\n[status]\nconsole_s=0\nhttp_port=%s\nhttps_port=0\n[hub]\nenabled=false\n[db]\nenabled=false\n' \
    "$HTTP" > "$T/h.ini"
  env XDG_CONFIG_HOME="$T/cfg" XDG_STATE_HOME="$T/state" XDG_DATA_HOME="$T/data" SKIM_SCP_URL=http://127.0.0.1:9/ SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_NCDXF_URL=http://127.0.0.1:9/ \
    SKIM_DISCOVERY_PORT=$((GP + 1)) "$@" "$HL" --config "$T/h.ini" > "$T/hl.log" 2>&1 &
  PID=$!
  for _ in $(seq 100); do curl -s "http://127.0.0.1:$HTTP/status.json" | grep -q '"bands"' && return 0; sleep 0.2; done
  echo "  FAIL ionospotter did not come up"; tail -5 "$T/hl.log"; exit 1
}
stop() { kill "$PID" 2>/dev/null; wait "$PID" 2>/dev/null; PID=; }

echo "== eight listeners at once"
start
HOLD_MS=2500 "$NODE" "${NF[@]}" "$D/wf-listen-client.js" "$HTTP" many 8 > "$T/c.out" 2>&1 &
CP=$!
for _ in $(seq 150); do grep -q HOLDING "$T/c.out" && break; sleep 0.1; done
s=$(curl -s "http://127.0.0.1:$HTTP/status.json")
wait $CP; rc=$?
grep -v HOLDING "$T/c.out"
check "the client" $rc
r=$(py 'd["waterfall_listeners"], d["waterfall_audio_cpu"] > 0, d["waterfall_audio_dropped"]' "$s")
[[ $r == "8 True 0" ]]
check "status.json: 8 listening, the audio threads' load measured, nothing dropped ($r)" $?
stop

echo "== a costly listener: the next only while measured room is left"
start SKIM_WF_AUDIO_SLOW_US=2000
"$NODE" "${NF[@]}" "$D/wf-listen-client.js" "$HTTP" cap
check "the client" $?
grep -q "may not listen" "$T/hl.log"
res=$?
check "the log says why ($(grep -o 'may not listen.*' "$T/hl.log" | head -1))" $res
stop

echo
if ((fails)); then echo "FAIL ($fails)"; exit 1; fi
echo PASS
