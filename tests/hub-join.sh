#!/usr/bin/env bash
# Hub join gate — a spotter that finds no free Red Pitaya becomes, by
# itself, the helper of a hub that offers bands (@auto), and leaves it again
# when the hub goes. The hub runs the mock source: 40m decoded there, 20m and
# 15m offered. The other one is an ordinary spotter (type=hpsdr-p1,
# host=auto) whose search finds no board (SKIM_HPSDR_DISCOVER points at a
# dead port); it looks on the LAN, notes the hub, restarts as its helper —
# its own [bands] (15m) only as the band it would like — gets 15m and its
# spot leaves on the hub's feed under the hub's call. The hub lists it as a
# helper, the discovery answer offers 20m alone. The hub stops: the helper
# forgets it and runs its own config again. Its file is never changed.
#
#   hub-join.sh <ionospotter>
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

HL=$1
T=$(mktemp -d "${TMPDIR:-/tmp}/skimmer-hub-join.XXXXXX")
HPID= WPID=
cleanup() { for p in $HPID $WPID; do kill "$p" 2>/dev/null; done; rm -rf "$T"; }
trap cleanup EXIT

fails=0
check() {
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1${3:+ (got: $3)}"; fails=$((fails + 1)); fi
}

R=$(gate_ports 8) || exit 1               # R … R+7, offsets below
HFEED=$R HHTTP=$((R + 1)) HUB=$((R + 2)) WHTTP=$((R + 4))
export SKIM_DISCOVERY_PORT=$((R + 5)) SKIM_SCP_URL=http://127.0.0.1:9/
export SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_NCDXF_URL=http://127.0.0.1:9/   # the shadows run by default: never the real RBN
export SKIM_HPSDR_DISCOVER=127.0.0.1:$((R + 6)) SKIM_HUB_JOIN_S=3,3,8
unset SKIM_CW_ENGINE SKIM_DEEPCW_MODEL

mkdir -p "$T/h" "$T/w"
cat > "$T/h/headless.ini" <<EOF
[radio]
type=mock
[bands]
40m=7045500 cw
20m=14045500 cw @auto
15m=21045500 cw @auto
[feed]
call=OK1HUB
port=$HFEED
settle_nodict_s=0
[hub]
name=central
port=$HUB
[status]
console_s=0
http_port=$HHTTP
EOF
cat > "$T/w/headless.ini" <<EOF
[radio]
type=hpsdr-p1
host=auto
[bands]
15m=21045500 cw
[feed]
port=0
[hub]
name=pc3
port=0
join_bands=1
[status]
console_s=0
http_port=$WHTTP
EOF
cp "$T/w/headless.ini" "$T/w/before.ini"

mlogin() {  # port jar
  curl -s -c "$2" -H "Origin: http://127.0.0.1:$1" -d 'action=login&password=gate-secret' \
    "http://127.0.0.1:$1/api/manager" > /dev/null
}
start() {  # dir — in the background, $! = its pid
  printf 'gate-secret\n' | XDG_STATE_HOME=$T/$1/state "$HL" --set-password > /dev/null 2>&1
  XDG_CONFIG_HOME=$T/$1/cfg XDG_DATA_HOME=$T/$1/data XDG_STATE_HOME=$T/$1/state \
    "$HL" --config "$T/$1/headless.ini" > "$T/$1/log" 2>&1 &
}
py() { python3 -c "import json,sys; d=json.loads(sys.argv[1]); print($2)" "$1" 2>&1; }

start h; HPID=$!
sleep 1
out=$("$HL" --find-spotters 2>&1)
[[ $out == *"central"* ]]; check "the hub answers on the LAN" $?
start w; WPID=$!

# (the log's dashes are "?" in the C locale: the greps leave them out)
# the helper: finds no board, looks, restarts as the hub's helper
for _ in $(seq 60); do grep -q "hub link: .* assigns 1 band to pc3" "$T/w/log" && break; sleep 0.5; done
grep -q "hub join: the Red Pitaya is not found and the hub at [0-9.]*:$HUB offers bands" "$T/w/log"
check "the spotter without a board finds the hub's offer and restarts" $?
grep -q "hub join: a helper of the hub at [0-9.]*:$HUB (up to 1 band, preferring 15m)" "$T/w/log"
check "… as its helper, preferring its own band 15m" $?
grep -q "hub link: .* assigns 1 band to pc3" "$T/w/log"; check "… and the hub assigns it one band" $?

# the hub's feed: the helper's 15m spot under the hub's call
for _ in $(seq 50); do { exec 3<>/dev/tcp/127.0.0.1/$HFEED; } 2>/dev/null && break; sleep 0.2; done
got15=
if { true >&3; } 2>/dev/null; then
  IFS= read -r -t 3 -d ':' _ <&3
  printf 'TEST\r\n' >&3
  end=$((SECONDS + 100))
  while (( SECONDS < end )) && [[ -z $got15 ]]; do
    IFS= read -r -t 5 line <&3 || continue
    [[ $line == *"OK1HUB-#:"*"21046.5 "*"OK1MCK"* ]] && got15=1
  done
fi
[[ -n $got15 ]]; check "the helper's band (15m) is spotted on the hub's feed, under the hub's call" $?

mlogin "$HHTTP" "$T/jarh"; mlogin "$WHTTP" "$T/jarw"
sh=$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/status.json")
v=$(py "$sh" 'd["hub"]["workers"][0]["name"], d["hub"]["workers"][0]["auto"], d["hub"]["workers"][0]["bands"]')
[[ $v == "pc3 True [2]" ]]; check "hub status: the helper pc3 (auto) with band 15m" $? "$v"
v=$(py "$sh" '[(b["band"], b.get("worker"), b.get("offered")) for b in d["bands"]]')
[[ $v == "[('40m', None, None), ('20m', 'auto', True), ('15m', 'pc3', True)]" ]]
check "… 20m offered and waiting, 15m on pc3" $? "$v"
v=$(py "$sh" '[(o["band"], o["worker"]) for o in d["hub"]["offer"]]')
[[ $v == "[(1, ''), (2, 'pc3')]" ]]; check "… the offer list with its holders" $? "$v"
ws=$(curl -s -b "$T/jarw" "http://127.0.0.1:$WHTTP/status.json")
v=$(py "$ws" 'd["hub_joined"], d["streaming"], [b["band"] for b in d["bands"]]')
[[ $v == "True True ['15m']" ]]; check "helper status: joined, streaming, the one band" $? "$v"
cmp -s "$T/w/headless.ini" "$T/w/before.ini"; check "… its config file unchanged" $?
fd=$("$HL" --find-spotters 2>&1)
[[ $fd == *"central"*" hub "* && $fd == *"pc3"*" worker "* ]]; check "--find-spotters: the hub, and pc3 as a worker" $?

# the hub goes: the helper forgets it and runs its own config again
kill "$HPID"; wait "$HPID" 2>/dev/null; HPID=
for _ in $(seq 60); do grep -q "back to this spotter's own config" "$T/w/log" && break; sleep 0.5; done
grep -q "hub join: no IQ from the hub .* back to this spotter's own config" "$T/w/log"
check "the hub gone: the helper goes back to its own config" $?
sleep 3
[[ ! -e $T/w/state/ionospotter/hub-join ]]; check "… the note forgotten" $?
ws=$(curl -s -b "$T/jarw" "http://127.0.0.1:$WHTTP/status.json")
v=$(py "$ws" 'd["hub_joined"], [b["band"] for b in d["bands"]]')
[[ $v == "False ['15m']" ]]; check "… its own bands, not joined" $? "$v"

kill "$WPID"; wait "$WPID" 2>/dev/null; WPID=
echo
if ((fails)); then
  echo "FAIL ($fails)"; echo "--- hub log"; tail -20 "$T/h/log"; echo "--- helper log"; tail -40 "$T/w/log"; exit 1
fi
echo PASS
