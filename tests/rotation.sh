#!/usr/bin/env bash
# Rotation gate ([rotation], docs/ROTATION.md): more bands than the board has
# receivers, in sets that take turns. Three stations at once, each with a set
# that ends at the same full minute:
#  - SKRS on a simulated TRX-duo (8 slots): ten bands, one of them on both
#    antennas; the board's streams are the one set's, then the other's; the
#    RBN port's SKIMMER/SETT names the bands of every set;
#  - Protocol 1 on both IPs of a board: the receivers of each IP anew;
#  - a hub on the mock source and its worker: a worker whose bands rest is not
#    offline.
# About a minute: it waits for a full one.
#
#   rotation.sh <ionospotter> <ionospotter-rp-host>
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

HL=$1 AG=$2
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-rotation.XXXXXX")
PIDS=()
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; wait 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT

fails=0
check() {  # what, condition-exit-code
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi
}
eq() {  # what, got, want
  if [[ $2 == "$3" ]]; then echo "  ok   $1"; else echo "  FAIL $1 (got $2, want $3)"; fails=$((fails + 1)); fi
}

GP=$(gate_ports 12) || exit 1
AP=$GP                                    # the SKRS agent
BP=$((GP + 1))                            # the P1 agent
H1=$((GP + 2)) H2=$((GP + 3)) H3=$((GP + 4)) H4=$((GP + 5))    # the pages
HUBP=$((GP + 6)) RBNP=$((GP + 7))

export SKIM_SCP_URL=http://127.0.0.1:9/ SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_NCDXF_URL=http://127.0.0.1:9/
"$AG" serve --sim-skrf --sim-board trx-duo --bind 127.0.0.8:$AP,127.0.0.9:$AP --ctl "$T/a.sock" > "$T/a.log" 2>&1 &
PIDS+=($!)
"$AG" serve --sim --bind 127.0.0.6:$BP,127.0.0.7:$BP --ctl "$T/b.sock" > "$T/b.log" 2>&1 &
PIDS+=($!)
for _ in $(seq 50); do [[ -S $T/a.sock && -S $T/b.sock ]] && break; sleep 0.1; done

# the sets change at the next full minute that leaves time for a start
s=$(date -u +%-S)
[[ $s -gt 46 ]] && sleep $((61 - s))
now=$(date -u +%s)
hm() { date -u -d "@$1" +%H%M; }
ONE=$(hm $((now - 600))) TWO=$(hm $((now + 60)))
at=$(((now / 60 + 1) * 60))

common() {  # http port
cat <<INI
[feed]
call=OK1TST
port=0
[status]
console_s=0
http_port=$1
https_port=0
[web]
settings_from=127.0.0.1
[update]
mode=off
INI
}
{ cat <<INI
[hub]
port=0
[radio]
type=hpsdr-p1
host=127.0.0.8
rate=48000
[rp]
stream=skrs
[rbn]
enabled=true
port=$RBNP
[bands]
160m=1830000 cw
80m=3550000 cw in=12
40m=7040000 cw
30m=10120000 cw
20m=14050000 cw
17m=18090000 cw
15m=21040000 cw
12m=24910000 cw
10m=28040000 cw
6m=50060000 cw
[rotation]
day=$TWO 30m,20m,17m,15m,12m,10m,6m
night=$ONE 160m,80m,30m
INI
common $H1; } > "$T/skrs.ini"
{ cat <<INI
[hub]
port=0
[radio]
type=hpsdr-p1
host=127.0.0.6
rate=48000
[bands]
20m=14045500 cw
40m=7025000 cw
30m=10120000 cw
15m=21045500 cw ip=b
10m=28045500 cw ip=b
[rotation]
two=$TWO 40m,30m,10m
one=$ONE 20m,15m
INI
common $H2; } > "$T/p1.ini"
{ cat <<INI
[radio]
type=mock
rate=48000
[hub]
name=central
port=$HUBP
allow=127.0.0.0/8
[bands]
40m=7025000 cw
20m=14045500 cw @w
15m=21045500 cw
[rotation]
two=$TWO 15m
one=$ONE 20m
INI
common $H3; } > "$T/hub.ini"
{ printf '[radio]\ntype=hub\nhost=127.0.0.1:%s\n[hub]\nname=w\nport=0\n' "$HUBP"; common $H4; } > "$T/w.ini"

run() {  # name agent-address
  XDG_CONFIG_HOME=$T/$1/cfg XDG_DATA_HOME=$T/$1/data XDG_STATE_HOME=$T/$1/state SKIM_DISCOVERY_PORT=$((GP + 8)) \
    SKIM_HPSDR_DISCOVER=$2 "$HL" --config "$T/$1.ini" > "$T/$1.log" 2>&1 &
  PIDS+=($!)
}
"$HL" --config "$T/skrs.ini" --check-config > "$T/cc" 2>&1
check "--check-config: ten bands (11 slots) in sets pass, the sets listed" \
  $(grep -q "set    night from $ONE: 160m 80m 40m 30m$" "$T/cc"; echo $?)
run skrs 127.0.0.8:$AP
run p1 127.0.0.6:$BP
run hub 127.0.0.1:9
for _ in $(seq 50); do grep -q "radio: streaming" "$T/hub.log" && break; sleep 0.1; done
run w 127.0.0.1:9
for _ in $(seq 120); do
  grep -q "radio: streaming" "$T/skrs.log" && grep -q "IP B streaming" "$T/p1.log" &&
    grep -q "worker w from 127.0.0.1 connected" "$T/hub.log" && break
  sleep 0.1
done
sleep 2
[[ $(date -u +%s) -lt $at ]]
check "every station started before the change" $?

ag() { "$AG" ctl --ctl "$T/$1.sock" status | python3 -c "import json,sys; d=json.load(sys.stdin); print($2)"; }
js() { curl -s "http://127.0.0.1:$1/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); print($2)"; }
sett() { python3 - "$RBNP" <<'PY'
import socket, sys, time
s = socket.create_connection(("127.0.0.1", int(sys.argv[1])), 3); s.settimeout(0.3)
def rd(t):
    b = b""; end = time.time() + t
    while time.time() < end:
        try: b += s.recv(4096)
        except OSError: pass
    return b
rd(0.5); s.sendall(b"OK1TST\r\n"); rd(0.5); s.sendall(b"SKIMMER/SETT\r\n")
print(" ".join(rd(0.8).decode("latin1").split()))
PY
}
HZ='[x["hz"] for x in d["skrs"]["streams"]]'
KS='{b["band"]: b["ksps"] > 20 for b in d["bands"]}'
eq "SKRS: the night set's five streams on the board (80m two), 40m always" "$(ag a "$HZ")" "[1830000, 3550000, 3550000, 7040000, 10120000]"
eq "status.json: the set on, the next and when, the bands that rest" \
  "$(js $H1 '(d["rotation"]["set"], d["rotation"]["next"], d["rotation"]["off"])')" \
  "('night', {'set': 'day', 'at': $at}, ['20m', '17m', '15m', '12m', '10m', '6m'])"
eq "… the bands at rest say why; rp_bands too" \
  "$(js $H1 '([b["paused"] for b in d["bands"] if b["band"] in ("20m", "80m")], [(b["on"], b["why"]) for b in d["rp_bands"] if b["band"] == "20m"], d["sched_off"])')" \
  "([None, 'rotation'], [(False, 'rotation')], {})"
a=$(sett)
[[ $a == *1807.2-1852.8* && $a == *10097.2-10142.8* && $a == *14027.2-14072.8* ]]
check "SKIMMER/SETT: the ranges of every set (the Aggregator asks once)" $?
eq "P1: one receiver on each IP" "$(ag b '[(i["streaming"], i["receivers"]) for i in d["inst"]]')" "[(True, 1), (True, 1)]"
eq "the hub: 40m and the worker's 20m come, 15m rests" "$(js $H3 "$KS")" "{'40m': True, '20m': True, '15m': False}"
eq "the worker: its 20m comes" "$(js $H4 "($KS, d['streaming'], d['rotation']['set'])")" "({'20m': True}, True, 'one')"

while [[ $(date -u +%s) -lt $((at + 6)) ]]; do sleep 0.5; done
eq "SKRS: the day set's streams now (40m still, 80m's two slots free)" "$(ag a "$HZ")" \
  "[7040000, 10120000, 14050000, 18090000, 21040000, 24910000, 28040000, 50060000]"
eq "… every one active, decoded at 48 kS/s; the night's bands silent" \
  "$(ag a 'all(x["active"] for x in d["skrs"]["streams"])') $(js $H1 "sorted(k for k, v in $KS.items() if v)")" \
  "True ['10m', '12m', '15m', '17m', '20m', '30m', '40m', '6m']"
eq "status.json: day is on, the next is tomorrow's night" \
  "$(js $H1 '(d["streaming"], d["rotation"]["set"], d["rotation"]["next"]["set"], d["rotation"]["off"])')" \
  "(True, 'day', 'night', ['160m', '80m'])"
grep -Eq "radio: other bands after [01]\.[0-9] s" "$T/skrs.log"
check "SKRS: back within two seconds ($(grep -o 'bands after .*' "$T/skrs.log" | head -1))" $?
eq "P1: two receivers on IP A, 10m alone on IP B" "$(ag b '[(i["streaming"], i["receivers"]) for i in d["inst"]]') $(js $H2 "sorted(k for k, v in $KS.items() if v)")" \
  "[(True, 2), (True, 1)] ['10m', '30m', '40m']"
grep -Eq "radio: other bands after [0-3]\.[0-9] s" "$T/p1.log"
check "P1: back within a few seconds ($(grep -o 'bands after .*' "$T/p1.log" | head -1))" $?
eq "the hub: 15m comes, the worker's 20m rests" "$(js $H3 "$KS")" "{'40m': True, '20m': False, '15m': True}"
eq "the worker: its only band rests — and it is not offline" \
  "$(js $H4 "($KS, d['streaming'], [b['paused'] for b in d['bands']], d['rotation']['set'])")" \
  "({'20m': False}, True, ['rotation'], 'two')"
! grep -hiE 'CRITICAL|assert|stream lost|no free radio' "$T"/{skrs,p1,hub,w}.log
check "no stream lost, no radio searched for, no critical" $?

if [[ $fails -gt 0 ]]; then
  for l in skrs p1 hub w; do echo "--- $l"; grep -E 'rotation|radio|hub|config' "$T/$l.log" | tail -12; done
fi
echo
[[ $fails == 0 ]] && echo PASS || echo "FAIL ($fails)"
exit $(( fails > 0 ))
