#!/usr/bin/env bash
# Hub gate — a hub and a worker on this machine, no radio. The hub runs the
# mock source with 40m decoded here and 20m passed to the worker "pc2"; the
# worker ([radio] type=hub) gets its band and policy from the hub, decodes
# the IQ it is sent and its spot leaves on the HUB's feed under the hub's
# call. The worker runs no telnet feed of its own (the cluster: every
# outward service at the hub — docs/HUB.md), whatever its file says. Then
# the hub assigns 40m to pc2 too: the worker restarts by
# itself and decodes both. Discovery lists the hub and the worker in their
# roles; SIGTERM stops both cleanly. The cluster's development data: the
# hub's [datalog] on, the worker keeps its session in its own dir and ships
# it to the hub (dlship.h) — the hub's copy a prefix of the worker's file;
# the worker's shadow extractors' events in the hub's analysis.db (EVT),
# its extractors' spots judged by the hub's comparison (XSPOT); its log at
# the hub (LOG). The hub's files — MASTER.SCP, good calls, patt3ch.lst, the
# own dictionary — at the worker as it connects, a change at once.
#
#   hub-mock.sh <ionospotter>
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

HL=$1
T=$(mktemp -d "${TMPDIR:-/tmp}/skimmer-hub-mock.XXXXXX")
HPID= WPID=
cleanup() { for p in $HPID $WPID; do kill "$p" 2>/dev/null; done; rm -rf "$T"; }
trap cleanup EXIT

fails=0
check() {
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1${3:+ (got: $3)}"; fails=$((fails + 1)); fi
}

R=$(gate_ports 8) || exit 1               # R … R+7, offsets below
HFEED=$R HHTTP=$((R + 1)) HUB=$((R + 2)) WFEED=$((R + 3)) WHTTP=$((R + 4))
export SKIM_DISCOVERY_PORT=$((R + 5)) SKIM_SCP_URL=http://127.0.0.1:9/
export SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_NCDXF_URL=http://127.0.0.1:9/   # the shadows run by default: never the real RBN
export SKIM_DL_DISK_PCT=50   # [datalog]: the disk as if half full (a gate's /tmp may hold more than 80 %)
unset SKIM_CW_ENGINE SKIM_DEEPCW_MODEL

mkdir -p "$T/h" "$T/w"
cat > "$T/h/headless.ini" <<EOF
[radio]
type=mock
[bands]
40m=7045500 cw
20m=14045500 cw @pc2
[feed]
call=OK1HUB
port=$HFEED
settle_nodict_s=0
[hub]
name=central
port=$HUB
allow=127.0.0.0/8
[status]
console_s=0
http_port=$HHTTP
[datalog]
enabled=true
dir=$T/h/dl
what=meta,spots,decodes,trace
EOF
cat > "$T/w/headless.ini" <<EOF
[radio]
type=hub
host=127.0.0.1:$HUB
[feed]
port=$WFEED
[hub]
name=pc2
port=0
[status]
console_s=0
http_port=$WHTTP
[datalog]
dir=$T/w/dl
EOF

# the hub's own files, which a worker decodes with too (hub.h "SKFL"): its
# MASTER.SCP, good calls, patt3ch.lst and a day of its own dictionary
mkdir -p "$T/h/cfg/ionospotter" "$T/h/state/ionospotter/own-calls"
python3 - "$T/h" <<'PY'
import itertools, sys
h = sys.argv[1]
with open(h + "/cfg/ionospotter/master.scp", "w") as f:
    f.write("# the hub's MASTER.SCP\nOK1MCK\nOK1HUB\n")
    for a, b in itertools.product("ABCDEFGHIJKLMNOPQRSTUVWXYZ", repeat=2): f.write(f"DL1A{a}{b}\n")
with open(h + "/state/ionospotter/patt3ch.lst", "w") as f:
    n = 0
    for k in range(3, 14):
        for p in itertools.product("@#", repeat=k):
            f.write(("+ " if n % 3 else "  ") + "".join(p) + "\n"); n += 1
with open(h + "/state/ionospotter/own-calls/20261215.tsv", "w") as f:
    f.write("OK1MCK\t8\t0\nS59ABC\t0\t1\n")
with open(h + "/cfg/ionospotter/good-calls.txt", "w") as f:
    f.write("S59ABC\nOK2XYZ\n")
PY

# the manager's password, set before the start; its session for every call
# below (they read the manager's status.json and post as the manager)
mlogin() {  # port jar
  curl -s -c "$2" -H "Origin: http://127.0.0.1:$1" -d 'action=login&password=gate-secret' \
    "http://127.0.0.1:$1/api/manager" > /dev/null
}
start() {  # dir — in the background, $! = its pid
  printf 'gate-secret\n' | XDG_STATE_HOME=$T/$1/state "$HL" --set-password > /dev/null 2>&1
  XDG_CONFIG_HOME=$T/$1/cfg XDG_DATA_HOME=$T/$1/data XDG_STATE_HOME=$T/$1/state \
    "$HL" --config "$T/$1/headless.ini" > "$T/$1/log" 2>&1 &
}
start h; HPID=$!
sleep 1
start w; WPID=$!

# A feed line from fd $1 into $line, 5 s at most. bash's read keeps what it
# took when its timeout fires mid-line (a line that arrives just then, or a
# loaded machine that runs the reader late) — dropped, that cut the line's
# head off ("X de TEST-#: …"). The piece waits here for the rest instead.
partial=
feed_line() {
  local part rc
  IFS= read -r -t 5 part <&"$1"
  rc=$?
  if ((rc == 0)); then line=$partial$part; partial=; return 0; fi
  ((rc > 128)) && partial+=$part
  return 1
}

# the hub's feed: log in, wait for both calls (the hub's own 40m, pc2's 20m)
for _ in $(seq 50); do { exec 3<>/dev/tcp/127.0.0.1/$HFEED; } 2>/dev/null && break; sleep 0.2; done
got40= got20= partial=
if { true >&3; } 2>/dev/null; then
  IFS= read -r -t 3 -d ':' _ <&3
  printf 'TEST\r\n' >&3
  end=$((SECONDS + 100))
  while (( SECONDS < end )) && [[ -z $got40 || -z $got20 ]]; do
    feed_line 3 || continue
    [[ $line == *"OK1HUB-#:"*" 7046.5 "*"OK1MCK"* ]] && got40=1
    [[ $line == *"OK1HUB-#:"*"14046.5 "*"OK1MCK"* ]] && got20=1
    echo "$line" >> "$T/feed"
  done
fi
[[ -n $got40 ]]; check "the hub's own band (40m) is spotted on its feed" $?
[[ -n $got20 ]]; check "pc2's band (20m) is spotted on the hub's feed, under the hub's call" $?
sleep 3
[[ $(grep -c "14046.5" "$T/feed") == 1 ]]; check "… once" $?

mlogin "$HHTTP" "$T/jarh"; mlogin "$WHTTP" "$T/jarw"
sh=$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/status.json")
py() { python3 -c "import json,sys; d=json.loads(sys.argv[1]); print($2)" "$1" 2>&1; }
v=$(py "$sh" 'd["hub"]["workers"][0]["name"], d["hub"]["workers"][0]["bands"]')
[[ $v == "pc2 [1]" ]]; check "hub status: the worker pc2 with band 20m" $? "$v"
[[ $(py "$sh" 'd["hub"]["workers"][0]["mbps"] > 3 and d["hub"]["workers"][0]["dropped"] == 0') == True ]]
check "… IQ at ~4.6 Mb/s, nothing dropped" $?
v=$(py "$sh" '[b.get("worker") for b in d["bands"]], d["bands"][1]["remote_spots"] >= 1')
[[ $v == "[None, 'pc2'] True" ]]; check "… 20m decoded by pc2, its spots counted" $? "$v"
! { exec 4<>/dev/tcp/127.0.0.1/$WFEED; } 2>/dev/null
check "… the worker runs no telnet feed of its own (its file's port: the hub's feed only)" $?
exec 4>&- 2>/dev/null
[[ $(py "$sh" 'd["hub"]["workers"][0]["status"]["bands"][0]["band"]') == 20m ]]
check "… the worker's own status comes with it" $?
ws=$(curl -s -b "$T/jarw" "http://127.0.0.1:$WHTTP/status.json")
v=$(py "$ws" '"streaming from the hub" in d["radio"], d["streaming"], [b["band"] for b in d["bands"]]')
[[ $v == "True True ['20m']" ]]; check "worker status: streaming from the hub, the one band" $? "$v"
# the hub's version reaches the worker (HELLO ver=1), and the same version is
# not followed — nothing to install, no "follow" (2026-12-19)
v=$(py "$ws" 'd["hub_version"] == d["version"], d["follow"]')
[[ $v == "True None" ]]; check "… it knows the hub's version (its own: nothing followed)" $? "$v"
v=$(py "$sh" '"hub_version" in d, "follow" in d')
[[ $v == "False False" ]]; check "… the hub's own status.json says neither (a hub follows nobody)" $? "$v"
grep -q "hub link: 127.0.0.1:$HUB assigns 1 band to pc2" "$T/w/log"; check "worker log: the band assigned" $?

# the station's PTT at the hub (S53ZO's PR #1): its own 40m held, and pc2's
# 20m too — the flag rides in the hub's IQ frames, the worker holds its CW
wptt() {  # host port "holding of" — waits for that pair
  for _ in $(seq 50); do
    [[ $(curl -s "http://127.0.0.1:$1/status.json" |
         python3 -c "import json,sys; p=json.load(sys.stdin)['ptt']; print(p['holding'], p['of'])" 2>/dev/null) == "$2" ]] && return 0
    sleep 0.1
  done
  return 1
}
[[ $(curl -s --json '{"tx":true}' "http://127.0.0.1:$HHTTP/api/ptt") == '{"tx":true}' ]] &&
  wptt "$HHTTP" "1 1" && wptt "$WHTTP" "1 1"
check "PTT at the hub: its 40m held, and pc2's 20m through the hub's frames" $?
v=$(py "$(curl -s "http://127.0.0.1:$WHTTP/status.json")" 'd["ptt"]["tx"], d["ptt"]["n"], d["ptt"]["via"]')
[[ $v == "True 1 hub" ]]; check "… the worker's status.json: transmitting, one over, from the hub" $? "$v"
curl -s -o /dev/null --json '{"tx":false}' "http://127.0.0.1:$HHTTP/api/ptt"
wptt "$HHTTP" "0 1" && wptt "$WHTTP" "0 1"; check "… and both resume after it" $?

v=$(py "$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/api/spots")" '[(x["band"], x["src"]) for x in d["spots"] if x["call"] == "OK1MCK"]')
[[ $v == *"('20m', 'pc2')"* && $v == *"('40m', '')"* ]]
check "hub /api/spots: 20m made by pc2, 40m here" $? "$v"

# the worker's spot whole in the hub's database: with what its decoder knew
# (SPOTX: the engine and extractor that made it — analysis.db spot_ctx)
sid=
for _ in $(seq 30); do
  sid=$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/api/db/search?call=OK1MCK" | python3 -c '
import json, sys
def rows(x):
    if isinstance(x, list):
        if x and all(isinstance(r, list) for r in x): yield from x
        for r in x: yield from rows(r)
    elif isinstance(x, dict):
        for v in x.values(): yield from rows(v)
for r in rows(json.load(sys.stdin)):
    if len(r) > 8 and r[2] == "OK1MCK" and r[4] == "20m": print(r[0]); break' 2>/dev/null)
  [[ -n $sid ]] && break
  sleep 0.5
done
v=$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/api/db/spot?id=$sid" |
    python3 -c 'import json,sys; c=json.load(sys.stdin)["ctx"][0]; print(c[0], c[1], c[4])' 2>&1)
[[ -n $sid && $v == cw-* ]]; check "hub database: pc2's spot with its decoder's context (engine, extractor, hearings)" $? "$v"

# the hub's files at the worker, the same bytes, taken
same=1
for f in cfg/ionospotter/master.scp state/ionospotter/patt3ch.lst state/ionospotter/own-calls/20261215.tsv; do
  cmp -s "$T/h/$f" "$T/w/$f" || { same=; echo "    differs: $f"; }
done
[[ -n $same ]]; check "cluster files: pc2 has the hub's MASTER.SCP, patt3ch.lst and own dictionary's day, byte for byte" $?
grep -qE "MASTER.SCP: the hub's \(6[78][0-9] calls loaded\) .{1,3} its own updates off" "$T/w/log" &&
  grep -q "patt3ch.lst: the hub's, " "$T/w/log" && grep -q "good calls: the hub's, 2 " "$T/w/log"
check "… taken at once: MASTER.SCP (its own updater off), the Gated Rule's patterns, the good calls" $?
grep -q "hub: [0-9]* files to pc2" "$T/h/log"; check "… the hub's log says it sent them" $?
code=$(curl -s -b "$T/jarh" -o /dev/null -w '%{http_code}' --data-urlencode $'text=S59ABC
OK2XYZ
OK3NEW'        "http://127.0.0.1:$HHTTP/api/goodcalls")
for _ in $(seq 20); do grep -q "good calls: the hub's, 3 " "$T/w/log" && break; sleep 0.5; done
[[ $code == 200 ]] && grep -q "good calls: the hub's, 3 " "$T/w/log"
check "… a good call added on the hub's page reaches pc2 at once, no restart" $? "$code"
! grep -q "not known here" "$T/w/log"; check "… and no file it did not know" $?

# the worker's [datalog] session at the hub, as it is written
hm= wm=
for _ in $(seq 40); do
  hm=$(ls "$T"/h/dl/workers/pc2/*/meta.jsonl 2>/dev/null | head -1)
  [[ -n $hm ]] && hs=$(ls "$(dirname "$hm")"/spots-*.tsv 2>/dev/null) && grep -q "OK1MCK" $hs 2>/dev/null && break
  sleep 0.5
done
sess=$(basename "$(dirname "$hm")" 2>/dev/null)
wm=$T/w/dl/$sess/meta.jsonl
hn=$(stat -c %s "$hm" 2>/dev/null || echo 0)
[[ -n $hm && -f $wm ]] && (( hn > 0 )) && cmp -s -n "$hn" "$hm" "$wm"
check "datalog: pc2's session at the hub (workers/pc2/$sess/), its meta.jsonl a prefix of pc2's own" $?
grep -q "14046.5" "$T"/h/dl/workers/pc2/"$sess"/spots-*.tsv 2>/dev/null
check "… its spots-*.tsv holds its 20m spot" $?
ls "$T"/h/dl/workers/pc2/"$sess"/callev-*.jsonl > /dev/null 2>&1 || ls "$T"/h/dl/workers/pc2/"$sess"/decodes-* > /dev/null 2>&1
check "… and its decoders' files (callev trace / decodes)" $?
v=$(py "$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/status.json")" 'd["datalog"]["workers"]["pc2"]["bytes"] > 0')
[[ $v == True ]]; check "… the hub's status.json counts what pc2 shipped" $? "$v"

# the worker's log at the hub (LOG): the Log tab's "pc2"
v=
for _ in $(seq 30); do
  v=$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/api/log?worker=pc2" |
      python3 -c 'import json,sys; l=json.load(sys.stdin); print(sum("assigns 1 band to pc2" in x["text"] for x in l), len(l) > 5)' 2>/dev/null)
  [[ $v == "1 True" ]] && break
  sleep 0.5
done
[[ $v == "1 True" ]]; check "the hub's /api/log?worker=pc2: pc2's own log, its start included" $? "$v"
v=$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:$HHTTP/api/log?worker=pc2")
[[ $v == 403 ]]; check "… for the manager only" $? "$v"
v=$(py "$sh" 'd["hub"]["workers"][0]["status"]["build"] == d["build"]')
[[ $v == True ]]; check "… and its version beside the hub's (the same build)" $? "$v"

# the worker's shadow extractors in the hub's analysis.db (EVT)
adb=$(find "$T/h/state" -name analysis.db 2>/dev/null | head -1)
v=
for _ in $(seq 40); do
  v=$(python3 -c 'import sqlite3,sys
c=sqlite3.connect("file:"+sys.argv[1]+"?mode=ro", uri=True)
print(c.execute("SELECT count(*) FROM events WHERE kind=? AND band=? AND json LIKE ?", ("shadow","20m","%\"worker\":\"pc2\"%")).fetchone()[0])' "$adb" 2>/dev/null)
  [[ -n $v && $v != 0 ]] && break
  sleep 0.5
done
[[ -n $v && $v != 0 ]]; check "analysis.db: pc2's shadow extractors' events on 20m, marked pc2" $? "$v"

out=$("$HL" --find-spotters 2>&1)
[[ $out == *"central"*" hub "*"OK1HUB"* && $out == *"pc2"*" worker "* ]]
check "--find-spotters: the hub and the worker in their roles" $?

# the worker's machine in the hub's history (whist.h, MING at the worker's
# minute's end): at home whole; from outside (a proxy, a visitor signed in)
# since 2026-12-21 its load, temperature and losses, its memory null as this
# PC's — the disk still left out
HM=http://127.0.0.1:$HHTTP
wst() { python3 -c 'import json,sys
d=json.load(sys.stdin); w=(d.get("workers") or {}).get("pc2")
some=lambda k: w is not None and w.get(k) is not None and any(v is not None for v in w[k])
print(w is not None, some("cpu"), some("cpu_temp"), some("pipe_drop"), some("mem_anon"), "disk" in d)' 2>&1; }
v=
for _ in $(seq 75); do
  v=$(curl -s -b "$T/jarh" "$HM/stats.json?hours=1" | wst)
  [[ $v == "True True "* ]] && break
  sleep 1
done
# (the temperature where the machine has a sensor: a CI runner may have none;
# the disk only once the hub has walked it)
read -r w0 c0 t0 l0 m0 _ <<< "$v"
[[ "$w0 $c0 $l0 $m0" == "True True True True" ]]
check "stats.json at home: pc2's machine — load, losses, memory (temperature $t0)" $? "$v"
XF='X-Forwarded-For: 198.51.100.7'
curl -s -o /dev/null -c "$T/jarv" -H "$XF" -H "Origin: $HM" -d 'call=OK1ABC' "$HM/api/visitor"
v=$(curl -s -b "$T/jarv" -H "$XF" "$HM/stats.json?hours=1" | wst)
[[ $v == "True True $t0 True False False" ]]; check "… from outside: its load, temperature and losses, no memory, no disk" $? "$v"

# the hub assigns 40m to pc2 too: the hub restarts, the worker follows
code=$(curl -s -b "$T/jarh" -o "$T/post" -w '%{http_code}' --data-urlencode $'bands=40m=7045500 cw @pc2\n20m=14045500 cw @pc2' \
       "http://127.0.0.1:$HHTTP/api/config")
[[ $code == 200 ]]; check "hub: 40m moved to pc2 (saved, restart)" $?
two=
for _ in $(seq 40); do
  sleep 1
  n=$(py "$(curl -s -b "$T/jarw" "http://127.0.0.1:$WHTTP/status.json")" 'len(d["bands"])')
  [[ $n == 2 ]] && { two=1; break; }
done
[[ -n $two ]]; check "the worker restarted by itself and decodes both bands" $?
grep -q "restart: the hub assigns other bands" "$T/w/log"; check "… and its log says why" $?

kill -TERM "$WPID"; wait "$WPID"; wrc=$?
kill -TERM "$HPID"; wait "$HPID"; hrc=$?
[[ $wrc == 0 && $hrc == 0 ]]; check "SIGTERM stops both cleanly (worker $wrc, hub $hrc)" $?
HPID= WPID=
xs=$(find "$T/h/state" -name extcmp-state.tsv 2>/dev/null | head -1)
grep -qP '^E\t.*\t20m\tOK1MCK$' "$xs" 2>/dev/null
check "the extractors' comparison at the hub: pc2's 20m spots waiting for their judgment (XSPOT)" $?
! find "$T/w/state" -name 'extcmp*.tsv' 2>/dev/null | grep -q .
check "… and none at pc2 (one RBN login, the hub's)" $?

if (( fails )); then
  echo "--- hub log"; tail -30 "$T/h/log"; echo "--- worker log"; tail -30 "$T/w/log"
  echo "--- datalog"; find "$T/h/dl" "$T/w/dl" -maxdepth 4 2>&1 | head -40
fi
echo
(( fails )) && { echo "FAIL ($fails)"; exit 1; }
echo PASS
