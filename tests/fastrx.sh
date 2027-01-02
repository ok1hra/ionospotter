#!/usr/bin/env bash
# Fast RX gate (docs/FASTRX.md): ionospotter on the fast variant of its own
# bitstream — the real agent (ionospotter-rp-host --sim-skrf-fast: 16 slots
# + 4 fast receivers, the fast block simulated) on 127.0.0.8 — and a page on
# /ws/fastrx (tests/fastrx-client.js): a receiver tuned, its samples a
# millisecond at a time, the carrier nulled, the station's gain, four
# receivers and the fifth refused, each off on the board once given back;
# status.json's fastrx; [fastrx] access=manager shuts the LAN out.
#
#   fastrx.sh <ionospotter> <ionospotter-rp-host> <node>
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

HL=$1 AG=$2 NODE=$3
# node's WebSocket: built in from node 22, behind a flag in 20.10+; none = skip
NF=()
if ! "$NODE" -e 'process.exit(typeof WebSocket === "function" ? 0 : 1)' 2>/dev/null; then
  if "$NODE" --experimental-websocket -e 'process.exit(typeof WebSocket === "function" ? 0 : 1)' 2>/dev/null; then
    NF=(--experimental-websocket)
  else
    echo "fastrx: this node has no WebSocket — skipped"; exit 77
  fi
fi
D=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-fastrx.XXXXXX")
PID= APID=
cleanup() { [[ -n $PID ]] && kill "$PID" 2>/dev/null; [[ -n $APID ]] && kill "$APID" 2>/dev/null; wait 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT

fails=0
check() {
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi
}

GP=$(gate_ports 3) || exit 1              # the agent, the page, discovery
P=$GP
HTTP=$((GP + 1))
"$AG" serve --sim-skrf-fast --bind 127.0.0.8:$P,127.0.0.9:$P --ctl "$T/ctl.sock" > "$T/agent.log" 2>&1 &
APID=$!
for _ in $(seq 50); do [[ -S $T/ctl.sock ]] && break; sleep 0.1; done
st() { "$AG" ctl --ctl "$T/ctl.sock" status; }
py() { python3 -c "import json,sys; d=json.loads(sys.argv[1]); print($1)" "$2"; }

ini() {  # access
cat <<INI
[radio]
type=hpsdr-p1
host=127.0.0.8
rate=96000
[rp]
stream=skrs
[fastrx]
access=$1
[feed]
port=0
[status]
console_s=0
http_port=$HTTP
[web]
settings_from=127.0.0.1
[bands]
40m=7040000
20m=14050000 rate=48
INI
}
export XDG_CONFIG_HOME=$T/cfg XDG_DATA_HOME=$T/data XDG_STATE_HOME=$T/state
export SKIM_SCP_URL=http://127.0.0.1:9/ SKIM_HPSDR_DISCOVER=127.0.0.8:$P
export SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_NCDXF_URL=http://127.0.0.1:9/   # the shadows run by default: never the real RBN
export SKIM_DISCOVERY_PORT=$((GP + 2))
start() {
  ini "$1" > "$T/headless.ini"
  "$HL" --config "$T/headless.ini" > "$T/log" 2>&1 &
  PID=$!
  for _ in $(seq 100); do grep -q "radio: streaming" "$T/log" && break; sleep 0.1; done
}
start lan
grep -q "radio: streaming .* 2 streams of 16 slots" "$T/log"
check "SKRS on the fast variant (16 slots)" $?
s=$(curl -s "http://127.0.0.1:$HTTP/status.json")
[[ $(py 'd["fastrx"]' "$s") == "{'receivers': 4, 'busy': 0, 'rate': 12000}" ]]
check "status.json fastrx: 4 receivers, none busy" $?

"$NODE" "${NF[@]}" --no-warnings "$D/fastrx-client.js" "$HTTP"
check "the page's side (fastrx-client.js)" $?

sleep 1
[[ $(py '[x["on"] for x in d["fast"]["rx"]]' "$(st)") == "[False, False, False, False]" ]]
check "every receiver off on the board once given back" $?
grep -q "fastrx: .* took receiver 0" "$T/log" && grep -q "fastrx: .* gave receiver 0 back" "$T/log"
check "the log names who took and gave back" $?

kill "$PID"; wait "$PID" 2>/dev/null; PID=
start manager
s=$(curl -s "http://127.0.0.1:$HTTP/status.json")
[[ $(py 'd["fastrx"]' "$s") == "None" ]]
check "access=manager: the LAN sees no fast receivers" $?
r=$("$NODE" "${NF[@]}" --no-warnings -e '
const ws = new WebSocket("ws://127.0.0.1:'"$HTTP"'/ws/fastrx", { headers: { Origin: "http://127.0.0.1:'"$HTTP"'" } });
ws.onclose = (e) => { console.log(e.reason); process.exit(0); };
setTimeout(() => { console.log("open"); process.exit(0); }, 3000);')
[[ $r == access ]]
check "… and its socket is closed (access)" $?

echo "fastrx: $fails failed"
exit $((fails > 0))
