#!/usr/bin/env bash
# SKRS gate: ionospotter with [rp] stream=skrs on the skimmer's own
# bitstream — the real agent (ionospotter-rp-host --sim-skrf: docs/FPGA.md) on
# 127.0.0.8: every band one stream at its own rate (rate=48…384) and input,
# a phased band two (IN1, IN2) lined up by the board's hardware index —
# the common noise coherent and nulled, as on two IPs; the P1 instance whose
# slots SKRS holds answers busy; SIGTERM stops SKRS (no stream left). A
# config past the slots is refused, rate= without stream=skrs too. A
# TRX-duo's 8 slots (docs/BOARDS.md): more refused by the source, by name;
# status.json "rp_board" from its agent.
#
#   rp-skrs.sh <ionospotter> <ionospotter-rp-host>
set -uo pipefail

HL=$1 AG=$2
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-rp-skrs.XXXXXX")
PID= APID= WPID=
cleanup() { for p in $PID $APID $WPID; do kill "$p" 2>/dev/null; done; rm -rf "$T"; }
trap cleanup EXIT

fails=0
check() {  # what, condition-exit-code
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi
}

P=$((35000 + RANDOM % 5000))
HTTP=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
"$AG" serve --sim-skrf --bind 127.0.0.8:$P,127.0.0.9:$P --ctl "$T/ctl.sock" > "$T/agent.log" 2>&1 &
APID=$!
for _ in $(seq 50); do [[ -S $T/ctl.sock ]] && break; sleep 0.1; done
st() { "$AG" ctl --ctl "$T/ctl.sock" status; }
py() { python3 -c "import json,sys; d=json.loads(sys.argv[1]); print($1)" "$2"; }

base() {
cat <<INI
[radio]
type=hpsdr-p1
host=127.0.0.8
rate=96000
[rp]
stream=skrs
[phase]
mode=mvdr
[feed]
port=0
[status]
console_s=0
http_port=$HTTP
[web]
settings_from=127.0.0.1
INI
}
{ base; cat <<INI
[bands]
160m=1830000 rate=48
80m=3550000 rate=192
40m=7040000 ip=ab
30m=10120000 utc=$(printf '%02d-%02d' $(( ($(date -u +%-H) + 2) % 24 )) $(( ($(date -u +%-H) + 3) % 24 )))
20m=14050000 rate=192 in=2
17m=18090000 rate=48
15m=21075000 rate=192
12m=24910000 rate=48
10m=28100000 rate=384
6m=50160000 rate=384
INI
} > "$T/headless.ini"
export XDG_CONFIG_HOME=$T/cfg XDG_DATA_HOME=$T/data XDG_STATE_HOME=$T/state
export SKIM_SCP_URL=http://127.0.0.1:9/ SKIM_HPSDR_DISCOVER=127.0.0.8:$P
export SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/   # the shadows run by default: never the real RBN
export SKIM_DISCOVERY_PORT=$((40000 + RANDOM % 5000))
# the manager's password, set before the start; its session for every call
# below (they read the manager's status.json and post as the manager)
mlogin() {  # port jar
  curl -s -c "$2" -H "Origin: http://127.0.0.1:$1" -d 'action=login&password=gate-secret' \
    "http://127.0.0.1:$1/api/manager" > /dev/null
}
printf 'gate-secret\n' | "$HL" --set-password > /dev/null 2>&1
"$HL" --config "$T/headless.ini" > "$T/log" 2>&1 &
PID=$!
for _ in $(seq 100); do grep -q "radio: streaming" "$T/log" && break; sleep 0.1; done
grep -Eq "radio: streaming .{1,3} Red Pitaya 127.0.0.8, IonoSpotter's own bitstream, 11 streams of 24 slots \(10 bands, phased ones twice\)" "$T/log"
check "10 bands as 11 SKRS streams (40m phased: two)" $?
sleep 4
s=$(st)
want="[(1830000, 48000, 1), (3550000, 192000, 1), (7040000, 96000, 1), (7040000, 96000, 2), (10120000, 96000, 1), (14050000, 192000, 2), (18090000, 48000, 1), (21075000, 192000, 1), (24910000, 48000, 1), (28100000, 384000, 1), (50160000, 384000, 1)]"
[[ $(py '[(x["hz"], x["rate"], x["input"]) for x in d["skrs"]["streams"]]' "$s") == "$want" ]]
check "the agent: each band at its own rate and input (40m twice, IN1 and IN2)" $?
mlogin "$HTTP" "$T/jar"
sj=$(curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/status.json")
ph() { curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); b=[x for x in d['bands'] if x['band']=='40m'][0]['phase']; print($1)"; }
[[ $(ph 'b is not None and b["mode"] == "mvdr" and not b["b_missing"] and b["updates"] >= 2') == True ]]
check "status.json: 40m phased (mvdr, IN2 there, the combiner updating)" $?
v=$(ph '"%.3f %.1f" % (b["coherence"] or 0, b["drop_db"] or 0)')
read -r coh drop <<< "$v"
python3 -c "import sys; sys.exit(0 if float(sys.argv[1]) > 0.9 and float(sys.argv[2]) > 10 else 1)" "$coh" "$drop"
check "IN1 and IN2 lined up by the hardware index: the common noise coherent (|γ|² $coh), nulled ($drop dB)" $?
[[ $(python3 -c "
import socket,sys
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.settimeout(1)
s.sendto(bytes([0xEF,0xFE,2])+bytes(60),('127.0.0.8',$P))
d=s.recv(100); print(d[2])") == 3 ]]
check "instance A answers busy: SKRS holds its slots" $?
[[ $(py '[x["active"] for x in d["skrs"]["streams"] if x["hz"] == 10120000]' "$(st)") == "[False]" &&
   $(py '[x["active"] for x in d["skrs"]["streams"] if x["hz"] != 10120000] == [True] * 10' "$(st)") == True ]]
check "30m outside its utc= window: its slot off on the board, the other 10 streams on" $?
[[ $(curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); print([b['paused'] for b in d['bands'] if b['band']=='30m'][0])") == schedule ]]
check "status.json: 30m paused (schedule)" $?
[[ $(curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); r={b['band']: (b['slots'], b['on'], b['why']) for b in d['rp_bands']}; print(r['30m'] == (1, False, 'schedule') and r['40m'] == (2, True, None) and sum(b['on'] for b in d['rp_bands']) == 9)") == True ]]
check "status.json rp_bands: 30m's slot off (schedule), 40m two slots on, 9 bands on" $?
[[ $(curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); print(d['rmem_max'] == int(open('/proc/sys/net/core/rmem_max').read()) and d['rmem_min'] == 8 << 20 and 'sysctl' in d['rmem_command'])") == True ]]
check "status.json: the UDP buffer (net.core.rmem_max) and the command that sets it" $?
kill "$PID"; wait "$PID" 2>/dev/null; PID=
sleep 0.5
s=$(st)
[[ $(py 'd["skrs"]["streaming"]' "$s") == False ]]
check "SIGTERM stopped SKRS" $?

# one worker, bands of several rates (2026-12-17, Dan: "160m and 10m: one
# worker (@hra2) takes one rate — they come at 48000 and 384000 Hz"): the
# hub receives each at its own rate= and passes it at that rate; the worker
# (no [rp] of its own) decodes both — until then refused, and a band with
# its own rate= never reached a worker at all
free_port() { python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'; }
HUBP=$(free_port) WHTTP=$(free_port)
cat > "$T/hub.ini" <<INI
[radio]
type=hpsdr-p1
host=127.0.0.8
rate=96000
[rp]
stream=skrs
[feed]
port=0
[hub]
name=central
port=$HUBP
allow=127.0.0.0/8
[status]
console_s=0
http_port=$HTTP
https_port=0
[bands]
160m=1830000 cw rate=48 @w
40m=7040000 cw
10m=28100000 cw rate=384 @w
INI
mkdir -p "$T/w"
cat > "$T/w/headless.ini" <<INI
[radio]
type=hub
host=127.0.0.1:$HUBP
[hub]
name=w
port=0
[status]
console_s=0
http_port=$WHTTP
https_port=0
INI
"$HL" --config "$T/hub.ini" --check-config > "$T/hub.out" 2>&1
check "a hub: one worker's bands at 48 and 384 kHz pass the config check" $?
"$HL" --config "$T/hub.ini" > "$T/hlog" 2>&1 &
PID=$!
for _ in $(seq 100); do grep -q "radio: streaming" "$T/hlog" && break; sleep 0.1; done
XDG_CONFIG_HOME=$T/w/cfg XDG_DATA_HOME=$T/w/data XDG_STATE_HOME=$T/w/state "$HL" --config "$T/w/headless.ini" > "$T/wlog" 2>&1 &
WPID=$!
for _ in $(seq 100); do grep -q "hub: worker w from 127.0.0.1 connected" "$T/hlog" && break; sleep 0.1; done
grep -q "hub: worker w from 127.0.0.1 connected$" "$T/hlog" && ! grep -q "takes one rate only" "$T/hlog"
check "… the worker connects and takes both" $?
wk() { curl -s "http://127.0.0.1:$WHTTP/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); k={b['band']: b['ksps'] for b in d['bands']}; print(k.get('160m', 0), k.get('10m', 0))" 2>/dev/null; }
ok=1 got=
for _ in $(seq 40); do
  got=$(wk)
  read -r a b <<< "${got:-0 0}"
  python3 -c "import sys; a, b = map(float, sys.argv[1:]); sys.exit(0 if abs(a - 48) < 5 and abs(b - 384) < 30 else 1)" "$a" "$b" && { ok=0; break; }
  sleep 0.5
done
check "… its 160m at 48 kS/s and 10m at 384 kS/s (got: $got)" $ok
grep -Eq "hub link: .* assigns 2 bands to w" "$T/wlog" && ! grep -q "rate= is IonoSpotter's own" "$T/wlog"
check "… its config takes each band's rate= (no [rp] of its own)" $?
kill "$WPID" "$PID"; wait "$WPID" "$PID" 2>/dev/null; WPID= PID=

{ base; echo "[bands]"; for i in $(seq 1 13); do echo "b$i=$((1800000 + i * 1000000)) ip=ab"; done; } > "$T/many.ini"
"$HL" --config "$T/many.ini" --check-config > "$T/many.out" 2>&1
[[ $? == 2 ]] && grep -q "24 slots" "$T/many.out"
check "13 phased bands (26 slots) refused: the bitstream has 24" $?
{ base | sed 's/^stream=skrs$//'; printf '[bands]\n20m=14050000 rate=192\n'; } > "$T/rate.ini"
"$HL" --config "$T/rate.ini" --check-config > "$T/rate.out" 2>&1
[[ $? == 2 ]] && grep -q "stream=skrs" "$T/rate.out"
check "rate= without stream=skrs refused" $?
{ base; printf '[bands]\n20m=14050000 utc=0600-0600\n'; } > "$T/utc.ini"
"$HL" --config "$T/utc.ini" --check-config > "$T/utc.out" 2>&1
[[ $? == 2 ]] && grep -q "utc=HHMM-HHMM" "$T/utc.out"
check "utc= with no window refused" $?

# a TRX-duo (docs/BOARDS.md): its bitstream has 8 slots; the config's ten
# bands (11 streams) do not fit — the source says so; three do, and
# status.json names the board as its agent says it
kill "$APID"; wait "$APID" 2>/dev/null
rm -f "$T/ctl.sock"
"$AG" serve --sim-skrf --sim-board trx-duo --bind 127.0.0.8:$P,127.0.0.9:$P --ctl "$T/ctl.sock" > "$T/agent.log" 2>&1 &
APID=$!
for _ in $(seq 50); do [[ -S $T/ctl.sock ]] && break; sleep 0.1; done
"$HL" --config "$T/headless.ini" > "$T/log" 2>&1 &
PID=$!
for _ in $(seq 50); do grep -q "slots (a phased band two)" "$T/log" && break; sleep 0.1; done
grep -q "the bands take 11 slots (a phased band two), the bitstream on the TRX-duo (Red Pitaya-compatible) has 8" "$T/log"
check "TRX-duo: 11 streams on its 8 slots refused, by name" $?
kill "$PID"; wait "$PID" 2>/dev/null; PID=
{ base; printf '[bands]\n40m=7040000 ip=ab\n20m=14050000 rate=192\n'; } > "$T/trx.ini"
"$HL" --config "$T/trx.ini" > "$T/log" 2>&1 &
PID=$!
for _ in $(seq 100); do grep -q "radio: streaming" "$T/log" && break; sleep 0.1; done
grep -Eq "radio: streaming .{1,3} Red Pitaya 127.0.0.8, IonoSpotter's own bitstream, 3 streams of 8 slots" "$T/log"
check "TRX-duo: 2 bands (3 streams) on its 8 slots" $?
sleep 2
mlogin "$HTTP" "$T/jar"
[[ $(curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; b=json.load(sys.stdin)['rp_board']; print((b['key'], b['from'], b['adc_bits'], b['adc_hz'], b['f_max'], b['fs_dbm'], b['slots']))") == "('trx-duo', 'agent', 16, 125000000, 62500000, -2.0, 8)" ]]
check "status.json rp_board: the TRX-duo as its agent says, 16 bits, 125 MHz, −2 dBm full scale" $?
kill "$PID"; wait "$PID" 2>/dev/null; PID=

# [rp] board (F5): the manager's word counts the bands against the board's
# slots before anything runs; fs_dbm moves the S-meter's scale
{ base | sed 's/^stream=skrs$/stream=skrs\nboard=trx-duo/'; printf '[bands]\n'; for i in $(seq 1 9); do echo "b$i=$((1800000 + i * 1000000))"; done; } > "$T/trx9.ini"
"$HL" --config "$T/trx9.ini" --check-config > "$T/trx9.out" 2>&1
[[ $? == 2 ]] && grep -q "band b9: the bitstream on the TRX-duo (Red Pitaya-compatible) has 8 slots" "$T/trx9.out"
check "[rp] board=trx-duo: a ninth band refused by --check-config" $?
{ base | sed 's/^stream=skrs$/stream=skrs\nboard=trx-duo\nfs_dbm=-3.5/'; printf '[bands]\n40m=7040000 ip=ab\n20m=14050000 rate=192\n'; } > "$T/trxb.ini"
"$HL" --config "$T/trxb.ini" > "$T/log" 2>&1 &
PID=$!
for _ in $(seq 100); do grep -q "radio: streaming" "$T/log" && break; sleep 0.1; done
sleep 1
mlogin "$HTTP" "$T/jar"
[[ $(curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); b=d['rp_board']; print((b['key'], b['fs_dbm'], b['fs_dbm_board'], b['misfit'], d['fs_dbm']))") == "('trx-duo', -3.5, -2.0, None, -3.5)" ]]
check "[rp] board=trx-duo, fs_dbm=-3.5: status.json's scale -3.5 (the board's -2), the config fits" $?
kill "$PID"; wait "$PID" 2>/dev/null; PID=

if [[ $fails -gt 0 ]]; then
  echo "--- headless log"; tail -20 "$T/log"; echo "--- agent log"; tail -5 "$T/agent.log"
fi
echo
[[ $fails == 0 ]] && echo PASS || echo "FAIL ($fails)"
exit $(( fails > 0 ))
