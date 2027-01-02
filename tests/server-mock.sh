#!/usr/bin/env bash
# Gate `server-mock` (docs/SERVER.md): the whole ionospotter on the mock
# source sends its spots to a running ionospotter-server — the station is
# online there, its spots are in /api/spots under its call, the
# installation's key file is 0600, and its status says connected.
#
# The release check: this build's version signed with a key made here
# (minisign), passed to the server as [clients] release_keys, the .minisig
# found through release_url = file://. A build that is no release (its
# version with a suffix) is refused first, then let in by allow_dev.
# Without minisign: skipped (77).
#
# Copyright (C) 2026 Dan Pech OK1HRA.
# Part of IonoSpotter. GPL-3.0-or-later.
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

HL=$1
SRV=$2
PROBE=${3:-}
command -v minisign >/dev/null || { echo "minisign not installed: skipped"; exit 77; }
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-srv.XXXXXX")
PIDS=()
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; wait 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
unset INVOCATION_ID JOURNAL_STREAM SKIM_SUPERVISED

fails=0
check() { if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi; }

VB=$("$HL" --version 2>/dev/null | grep -oE '[0-9]+\.[0-9]+\.[0-9]+[^ ]*' | head -1)
V=${VB%%-*}                                # … and what stands after it: a development build
[[ -n $V ]] || { echo "no version from $HL"; exit 1; }

# the release key and the version's signature
minisign -G -W -p "$T/k.pub" -s "$T/k.key" >/dev/null 2>&1
mkdir -p "$T/rel"
echo x > "$T/ionospotter-$V-x86_64.AppImage"
minisign -S -W -s "$T/k.key" -m "$T/ionospotter-$V-x86_64.AppImage" -x "$T/rel/$V.minisig" >/dev/null 2>&1
PUB=$(sed -n 2p "$T/k.pub")

GP=$(gate_ports 5) || exit 1              # the server, its telnet, the station's feed and page, discovery
SP=$GP
TP=$((GP + 1))
FEED=$((GP + 2))
HTTP=$((GP + 3))
cat > "$T/server.ini" <<EOF
[server]
listen=127.0.0.1:$SP
host=127.0.0.1
name=gate server
[clients]
release_url=file://$T/rel/{v}.minisig
release_keys=$PUB
[telnet]
listen=127.0.0.1
port=$TP
EOF
server_up() {
  SKIM_UPDATE_URL=http://127.0.0.1:9 "$SRV" --config "$T/server.ini" --state "$T/srv-state" >> "$T/srv.log" 2>&1 &   # the updater: nowhere
  SRVPID=$!
  PIDS+=("$SRVPID")
}
server_up

cat > "$T/headless.ini" <<EOF
[radio]
type=mock
rate=96000
[bands]
40m=7045500 cw:v2,rtty
LF=138000 time,rate=192
[feed]
call=OK1GAT
port=$FEED
settle_nodict_s=0
server=CW,RTTY
[status]
console_s=0
http_port=$HTTP
[server]
enabled=true
url=ws://127.0.0.1:$SP/up
name=mock station
waterfall=true
[access]
users=1
EOF
export XDG_CONFIG_HOME=$T/cfg XDG_DATA_HOME=$T/data XDG_STATE_HOME=$T/state
export SKIM_SCP_URL=http://127.0.0.1:9/ SKIM_DISCOVERY_PORT=$((GP + 4))
export SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_NCDXF_URL=http://127.0.0.1:9/   # the shadows run by default: never the real RBN
station_up() {
  "$HL" --config "$T/headless.ini" >> "$T/hl.log" 2>&1 &
  HLPID=$!
  PIDS+=("$HLPID")
}
station_up
# the test signal is never sent: no connection, no key made, the reason in the status and the log
no=1
for _ in $(seq 60); do
  s=$(curl -s "http://127.0.0.1:$HTTP/status.json")
  [[ $s == *'"uplink":{"on":false,"why":"the test signal'* ]] && { no=0; break; }
  sleep 0.2
done
[[ $no == 0 && ! -e $T/state/ionospotter/uplink.key && $(curl -s "http://127.0.0.1:$SP/api/stations") == *'"stations":[]'* ]] &&
  grep -q 'server: the test signal .* not connected' "$T/hl.log"
check "the synthetic source is never sent to a Panorama, though [server] is on" $?
kill "$HLPID"; wait "$HLPID" 2>/dev/null
PIDS=("$SRVPID")
export SKIM_MOCK_OUT=1                    # … from here on it is: this server is a stand-in
station_up

# a build that is no release (any but build.sh's of a tag): refused, though its version is signed; then
# let in by allow_dev for the rest of the gate. A release's build goes the signed version's way instead
if [[ $VB != "$V" ]]; then
  dev=1
  for _ in $(seq 60); do
    s=$(curl -s "http://127.0.0.1:$HTTP/status.json")
    [[ $s == *'"uplink":{"on":true'*'"state":"refused"'*'a development build'* ]] && { dev=0; break; }
    sleep 0.5
  done
  check "a development build ($VB) of a signed version is refused" $dev
  [[ $(curl -s "http://127.0.0.1:$SP/api/stations") == *'"stations":[]'* ]]
  check "… and is not among the stations" $?
  kill "$HLPID" "$SRVPID"; wait "$HLPID" "$SRVPID" 2>/dev/null
  PIDS=()
  sed -i 's/^\[clients\]$/&\nallow_dev=true/' "$T/server.ini"
  server_up
  station_up
fi

# the telnet port: logged in before the spots come
for _ in $(seq 50); do { exec 3<>/dev/tcp/127.0.0.1/$TP; } 2>/dev/null && break; sleep 0.2; done
printf 'OK9LOG\r\n' >&3
online=1 spot=1
end=$((SECONDS + 120))
while ((SECONDS < end)); do
  st=$(curl -s "http://127.0.0.1:$SP/api/stations")
  [[ $st == *'"call":"OK1GAT"'* ]] && online=0
  sp=$(curl -s "http://127.0.0.1:$SP/api/spots")
  [[ $sp == *'"call":"OK1MCK"'*'"src":"OK1GAT"'* ]] && spot=0
  ((online == 0 && spot == 0)) && break
  sleep 1
done
check "the station is online on the server" $online
check "its CW spot is there under its call" $spot
[[ $st == *'"name":"mock station"'* && $st == *'"on":["40m:CW"'* ]]
check "its name and what it decodes (40m:CW …)" $?
k=$(stat -c %a "$T/state/ionospotter/uplink.key" 2>/dev/null)
[[ $k == 600 ]]
check "the installation's key is 0600 ($k)" $?
s=$(curl -s "http://127.0.0.1:$HTTP/status.json")
[[ $s == *'"uplink":{"on":true'*'"state":"connected"'* ]]
check "the station's status: connected" $?
[[ $(cat "$T/srv-state/clients.tsv" 2>/dev/null) == *OK1GAT* ]]
check "the server bound OK1GAT to its key" $?
tline=
end=$((SECONDS + 20))
while ((SECONDS < end)) && IFS= read -r -t 5 l <&3; do
  [[ $l == *"DX de OK1GAT-#:"*OK1MCK* ]] && { tline=$l; break; }
done
[[ -n $tline ]]
check "the telnet port: the spot under the station ($tline)" $?
[[ $st == *'"telnet":1'* && $st != *telnet_at* ]]
check "the page is told of its clients, and of no address while it listens on this machine alone" $?

# the waterfall through the server: the station's page as a visitor from
# outside gets it, never what only its manager may; its socket. Asked as
# apache passes it on (VIA): the manager's own address gets no such page —
# code a station wrote, on the origin of admin.html (2026-12-29)
VIA='X-Forwarded-For: 127.0.0.1'
o="Origin: http://127.0.0.1:$SP"
# a visitor signs in with a callsign first (visits.c, 2026-12-29): the page and
# the files come to anybody, no data, no station's page, no socket
S=http://127.0.0.1:$SP
code=$(curl -s -o "$T/idx.html" -w '%{http_code}' -H "$VIA" "$S/")
[[ $code == 200 ]] && grep -q 'id="signin"' "$T/idx.html"
check "sign-in: the page itself comes, with the card ($code)" $?
got=
for p in /api/stations /api/online '/api/spots?minutes=30' '/api/station?call=OK1GAT' '/api/compare?st=OK1GAT,OK1TWO' /api/compare/stations \
         /rx/OK1GAT/status.json '/rx/OK1GAT/stats.json?hours=24' /rx/OK1GAT/api/spots /rx/OK1GAT/api/ft8; do
  got+="$(curl -s -w '%{http_code} ' -H "$VIA" "$S$p")"
done
[[ $got == "$(printf '{"error":"login"}401 %.0s' {1..10})" ]]
res=$?
check "sign-in: no data before it, ten of ten 401 ($got)" $res
h=$(curl -s -o /dev/null -D - -H "$VIA" "$S/rx/OK1GAT/" | tr -d '\r')
[[ $h == *" 302 "* && $h == *$'\nLocation: /#st/OK1GAT/status'* ]]
check "sign-in: a station's page leads to the Panorama's" $?
v=$(curl -s -H "$VIA" "$S/api/visitor")
[[ $v == '{"login":true,"free":false,"need":true,"call":null}' ]]
check "sign-in: needed ($v)" $?
v=$(curl -s "$S/api/visitor")
[[ $v == '{"login":true,"free":true,"need":false,"call":null}' ]]
check "sign-in: not through the manager's tunnel ($v)" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -H "$VIA" -H 'Origin: https://evil.example' -d 'call=OK1VIS' "$S/api/visitor")
[[ $code == 403 ]]
check "sign-in: not from another site's page ($code)" $?
code=$(head -c 300000 /dev/zero | curl -s -o /dev/null -w '%{http_code}' -H "$VIA" -H "$o" --data-binary @- "$S/api/visitor")
[[ $code == 413 ]]
check "sign-in: a long body refused unread ($code)" $?
v=$(curl -s -w ' %{http_code}' -H "$VIA" -H "$o" -d 'call=hello' "$S/api/visitor")
[[ $v == *'a digit and a letter'*' 400' ]] && grep -qP '^\S+\t127\.0\.0\.1\t-\thello\t' "$T/srv-state/visitors-failed.tsv"
check "sign-in: no callsign, refused and logged ($v)" $?
v=$(curl -s -c "$T/vjar" -D "$T/v.h" -H "$VIA" -H "$o" -d 'call=ok1vis' "$S/api/visitor")
[[ $v == '{"need":false,"call":"OK1VIS"}' ]] && grep -qi '^set-cookie: skpv=OK1VIS\..*HttpOnly; SameSite=Strict' "$T/v.h" && ! grep -qi secure "$T/v.h"
check "sign-in: OK1VIS ($v)" $?
COOKIE="skpv=$(awk '$6 == "skpv" { print $7 }' "$T/vjar")"
h=$(curl -s -o /dev/null -D - -H 'X-Forwarded-For: 203.0.113.7' -H 'X-Forwarded-Proto: https' -H "$o" -d 'call=W1VIS' "$S/api/visitor" | tr -d '\r')
[[ $h == *'skpv=W1VIS.'*'; Secure'* ]]
check "sign-in: behind https the cookie is for https alone" $?
[[ $(curl -s -b "$T/vjar" -H "$VIA" "$S/api/stations") == *'"call":"OK1GAT"'* && $(curl -s -b "${COOKIE%?}x" -H "$VIA" "$S/api/stations") == '{"error":"login"}' ]]
check "sign-in: the data then; a cookie changed by a letter is none" $?
# who is connected now (2026-12-30): the calls alone, for everybody signed in; a telnet login that is
# no callsign is counted, not shown; no address, nor who was here before
exec 4<>/dev/tcp/127.0.0.1/$TP
printf 'HELLO-THERE\r\n' >&4
sleep 0.5
n=$(curl -s -b "$T/vjar" -H "$VIA" "$S/api/online")
[[ $n == '{"now":'*',"login":true,"page":{"n":2,"nameless":0,"calls":[['*'"telnet":{"n":1,"nameless":1,"calls":[["OK9LOG",'[1-9]*']]}}' &&
   $n == *'["OK1VIS",'[1-9]* && $n == *'["W1VIS",'[1-9]* && $n != *HELLO* && $n != *127.0.0.1* && $n != *203.0.113* ]]
check "who is connected now: the calls on the page and on telnet, no address ($n)" $?
exec 4>&-
for _ in $(seq 11); do code=$(curl -s -o /dev/null -w '%{http_code}' -H 'X-Forwarded-For: 198.51.100.9' -H "$o" -d 'call=x' "$S/api/visitor"); done
[[ $code == 429 && $(curl -s -o /dev/null -w '%{http_code}' -H 'X-Forwarded-For: 198.51.100.10' -H "$o" -d 'call=x' "$S/api/visitor") == 400 ]]
check "sign-in: ten a minute from an address, another one not held up ($code)" $?
code=$(curl -s -o "$T/rx.html" -w '%{http_code}' "http://127.0.0.1:$SP/rx/OK1GAT/")
[[ $code == 403 ]] && grep -q "public address" "$T/rx.html"
check "no station's page at the manager's address ($code)" $?
code=$(curl -s -o "$T/rx.html" -w '%{http_code} %{content_type}' -b "$T/vjar" -H "$VIA" "http://127.0.0.1:$SP/rx/OK1GAT/")
[[ $code == "200 text/html"* ]] && ! grep -q 'data-tab="settings"' "$T/rx.html"
check "the station's page through the server, without Settings ($code)" $?
s=$(curl -s -b "$T/vjar" -H "$VIA" "http://127.0.0.1:$SP/rx/OK1GAT/status.json")
[[ $s == *'"bands"'* && $s != *'"url":"ws'* && $s != *'"fingerprint":"'[0-9a-f]* ]]
check "its status.json as a visitor's (no server address, no key)" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -b "$T/vjar" -H "$VIA" "http://127.0.0.1:$SP/rx/OK1GAT/api/config")
[[ $code == 403 ]]
check "its /api/config refused by the station ($code)" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -b "$T/vjar" -H "$VIA" "http://127.0.0.1:$SP/rx/OK1GAT/api/log")
[[ $code == 403 ]]
check "its /api/log refused ($code)" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -X POST -d 'call=X' -b "$T/vjar" -H "$VIA" "http://127.0.0.1:$SP/rx/OK1GAT/status.json")
[[ $code == 405 ]]
check "a POST refused by the server ($code)" $?
v=$(curl -s -b "$T/vjar" -H "$VIA" "http://127.0.0.1:$SP/rx/OK1GAT/api/visitor")
[[ $v == '{"login":true,"free":false,"need":false,"call":"OK1VIS"}' ]]
check "its page asks who watches: the Panorama's sign-in ($v)" $?
# its Statistics page's data (2026-12-27: the station refused stats.json to
# the server, the page stayed empty): packed for who takes gzip, plain for who
# does not; the server's own page may show the station's in a frame, no other
R=http://127.0.0.1:$SP/rx/OK1GAT
[[ $(curl -s "http://127.0.0.1:$SP/api/stations") == *'"stats":true'* ]]
check "the server knows the station passes its statistics" $?
code=$(curl -s -o "$T/stats.json" -D "$T/stats.h" -w '%{http_code}' -b "$T/vjar" -H "$VIA" "$R/stats.json?hours=24")
[[ $code == 200 && $(head -c1 "$T/stats.json") == '{' ]] && ! grep -qi '^content-encoding' "$T/stats.h"
check "stats.json through the server ($code)" $?
code=$(curl -s -o "$T/stats.gz" -D "$T/stats.h" -H 'Accept-Encoding: gzip' -w '%{http_code}' -b "$T/vjar" -H "$VIA" "$R/stats.json?hours=24")
[[ $code == 200 ]] && grep -qi '^content-encoding: gzip' "$T/stats.h" && [[ $(gzip -dc "$T/stats.gz" | head -c1) == '{' ]]
res=$?
check "… packed for who takes gzip ($code, $(stat -c %s "$T/stats.gz") of $(stat -c %s "$T/stats.json") B)" $res
# its Time signals page's data (2026-12-31): the band's hello says there is one; a visitor of the
# Panorama gets what any from outside does — whole milliseconds, the way from the square's middle
[[ $(curl -s "http://127.0.0.1:$SP/api/stations") == *'"time":true'* ]]
check "the server knows the station decodes time signals" $?
ta=$(curl -s -b "$T/vjar" -H "$VIA" "$R/api/time?hours=1" | python3 -I -c "
import json,sys
d=json.load(sys.stdin); print(d['on'], d['coarse'], len(d['stations']), 'hist' in d, all((s.get('min') or {}).get('se_us') is None for s in d['stations']), 'ntp' in d)")
[[ $ta == 'True True 7 True True False' ]]
check "api/time through the server, as a visitor's from outside ($ta)" $?
curl -s -o "$T/app.js" -D "$T/app.h" -b "$T/vjar" -H "$VIA" "$R/app.js"
tag=$(tr -d '\r' < "$T/app.h" | sed -n 's/^[Ee][Tt]ag: //p')
code=$(curl -s -o /dev/null -w '%{http_code}' -H "If-None-Match: $tag" -b "$T/vjar" -H "$VIA" "$R/app.js")
[[ -n $tag && $code == 304 && $(stat -c %s "$T/app.js") -gt 100000 ]]
check "a file of its page kept by the server: $tag, then $code" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -b "$T/vjar" -H "$VIA" "$R/wspr-palette.js")
[[ $code == 200 ]]
check "a file whose name begins as the socket's path ($code)" $?
h=$(curl -s -o /dev/null -D - -b "$T/vjar" -H "$VIA" "$R/" | tr -d '\r')
[[ $h == *"frame-ancestors 'self'"* ]]
check "the station's page may stand in the server's own page" $?
h=$(curl -s -o /dev/null -D - "http://127.0.0.1:$SP/" | tr -d '\r')
[[ $h == *"frame-ancestors 'none'"* ]]
check "the server's page in nobody's" $?
b=$(curl -s "http://127.0.0.1:$SP/api/station?call=OK1GAT")
[[ $b == *'"bands":[{"band":"40m","lo":6997500,"hi":7093500,"in":1,"modes":"CW=cw-v2 RTTY=rtty '*'","ext":""}'* ]]
check "how its bands are set, no extractor behind v2 and the classic RTTY ($b)" $?
[[ $b == *'"band":"LF","lo":42000,"hi":234000,"in":1,"modes":"TIME=50000,60000,66667,77500,162000,225000 '* ]]
check "… and the long-wave band by its time signals' carriers" $?
code=$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:$SP/api/station?call=OK9NIC")
[[ $code == 404 ]]
check "a station not online has none ($code)" $?

if [[ -n $PROBE ]]; then
  out=$("$PROBE" "http://127.0.0.1:$SP" OK1GAT 2>&1)
  [[ $out == *"closed: login"* ]]
  check "the waterfall's socket: sign in first ($out)" $?
  export SKIM_PROBE_COOKIE=$COOKIE
  out=$("$PROBE" "http://127.0.0.1:$SP" OK1GAT 2>&1)
  [[ $out == "hello rows="* ]]
  check "the waterfall's socket through the server: $out" $?
  out=$("$PROBE" "http://127.0.0.1:$SP" OK1GAT http://evil.example 2>&1)
  [[ $out == *"another origin"* ]]
  check "another origin refused: $out" $?
  out=$(SKIM_PROBE_DIRECT=1 "$PROBE" "http://127.0.0.1:$SP" OK1GAT 2>&1)
  [[ $out == *"manager's address"* ]]
  check "nor its socket at the manager's address: $out" $?
  # how many watch at once is the station's [access] users (1 here), told
  # in its hello: the server itself refuses a second viewer meanwhile
  SKIM_PROBE_HOLD=6 "$PROBE" "http://127.0.0.1:$SP" OK1GAT > "$T/hold.out" 2>&1 &
  hp=$!
  for _ in $(seq 100); do grep -q holding "$T/hold.out" 2>/dev/null && break; sleep 0.1; done
  out=$("$PROBE" "http://127.0.0.1:$SP" OK1GAT 2>&1)
  [[ $out == *"closed: busy"* ]]
  check "a second viewer over the station's users=1 refused by the server: $out" $?
  wait $hp
  out=$("$PROBE" "http://127.0.0.1:$SP" OK1GAT 2>&1)
  [[ $out == "hello rows="* ]]
  check "the seat free again once the first left: $out" $?
fi

# the manager (admin.c): never through a proxy, a POST from its own page
# only, the first password with the setup code; then the station blocked —
# dropped and refused — and unblocked
A=http://127.0.0.1:$SP/api/admin
code=$(curl -s -o /dev/null -w '%{http_code}' -H 'X-Forwarded-For: 1.2.3.4' "$A/state")
[[ $code == 403 ]]
check "the manager: never through the proxy ($code)" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -H "Host: evil.example:$SP" "$A/state")
[[ $code == 403 ]]
check "nor by another name that leads here ($code)" $?
st=$(curl -s "$A/state")
[[ $st == *'"allowed":true'*'"manager":false'*'"password":false'* ]]
check "the manager: from here, signed out, no password yet ($st)" $?
setup=$(cat "$T/srv-state/manager-setup.code" 2>/dev/null)
code=$(curl -s -o /dev/null -w '%{http_code}' -X POST --data-urlencode "setup=$setup" --data-urlencode 'password=gate-pass-1' "$A/login")
[[ $code == 403 ]]
check "a POST without its own page's Origin refused ($code)" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -H "$o" -X POST --data-urlencode 'setup=WRONG' --data-urlencode 'password=gate-pass-1' "$A/login")
[[ $code == 403 ]]
check "a wrong setup code refused ($code)" $?
curl -s -c "$T/jar" -H "$o" -X POST --data-urlencode "setup=$setup" --data-urlencode 'password=gate-pass-1' "$A/login" > "$T/login"
[[ $(cat "$T/login") == '{"ok":true}' ]] && grep -q skm "$T/jar"
check "the first password set with the setup code, signed in" $?
c=$(curl -s -b "$T/jar" "$A/clients")
[[ $c == *'"kept":[{"call":"OK1GAT"'* && $c == *'"online":[{"call":"OK1GAT"'* ]]
check "the stations kept and online" $?
code=$(curl -s -o /dev/null -w '%{http_code}' "$A/clients")
[[ $code == 401 ]]
check "without the cookie: sign in ($code)" $?
curl -s -b "$T/jar" -H "$o" -X POST -d 'call=OK1GAT&action=block' "$A/client" > /dev/null
off=1
for _ in $(seq 25); do
  [[ $(curl -s "http://127.0.0.1:$SP/api/stations") != *'"call":"OK1GAT"'* ]] && { off=0; break; }
  sleep 0.2
done
check "blocked: the station dropped, and out of the list of those offline too" $off
said=1
for _ in $(seq 25); do                          # (its status.json: a snapshot a second)
  s=$(curl -s "http://127.0.0.1:$HTTP/status.json")
  [[ $s == *'"state":"refused"'*'"why":"blocked'* ]] && { said=0; break; }
  sleep 0.2
done
check "… and the station says why" $said
curl -s -b "$T/jar" -H "$o" -X POST -d 'call=OK1GAT&action=unblock' "$A/client" > /dev/null
[[ $(curl -s -b "$T/jar" "$A/clients") == *'"blocked":false'* ]]
check "unblocked" $?
s=$(curl -s "http://127.0.0.1:$SP/api/stations")
[[ $s == *'"stations":[],"offline":[{"call":"OK1GAT","loc":"'*'","name":"mock station","version":"'*'","last":'[1-9]* ]]
check "offline: it stays in the list, with when it was last here ($s)" $?
l=$(curl -s -b "$T/jar" "$A/access")
[[ $l == *'"lines":[['*'"127.0.0.1","GET","/rx/OK1GAT/",200,"curl/'*'","OK1VIS"]'* ]]
check "the log of requests for the manager, with the call" $?
code=$(curl -s -o /dev/null -w '%{http_code}' "$A/visitors")
l=$(curl -s -b "$T/jar" "$A/visitors")
[[ $code == 401 && $l == '{"ok":true,"open":[{'*'"call":"W1VIS","addr":"203.0.113.7"'* && $l == *'"call":"OK1VIS","addr":"127.0.0.1"'* && $l == *'"typed":"hello"'* ]]
check "the visitors for the manager alone: who, from which address, the refused ($code)" $?
v=$(curl -s -c "$T/vjar" -b "$T/vjar" -H "$VIA" -H "$o" -d 'logout=1' "$S/api/visitor")
[[ $v == '{"need":true}' && $(curl -s -b "$T/vjar" -H "$VIA" "$S/api/stations") == '{"error":"login"}' ]] && grep -qP '^\S+Z\t\S+Z\t\d+\tOK1VIS\t127\.0\.0\.1\t-\t' "$T/srv-state/visitors.tsv"
check "signed out: no data, the visit in visitors.tsv" $?
sleep 0.6
n=$(curl -s "$S/api/online")
[[ $n == *'"login":true,"page":'* && $n != *OK1VIS* && $(curl -s -b "$T/jar" "$A/visitors") == *'"visits":['*'"call":"OK1VIS"'* ]]
check "… and off the list of those connected now; that it was here the manager alone sees ($n)" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -b "$T/jar" -H "$VIA" "$A/visitors")
[[ $code == 40[134] ]]
check "… not through the public address, even with the manager's cookie ($code)" $?
# the note (2026-12-11): the manager's only, on /api/stations while it is on
code=$(curl -s -o /dev/null -w '%{http_code}' -H "$o" -X POST -d 'on=1&text=x' "$A/note")
[[ $code == 401 ]]
check "note: without the cookie, sign in ($code)" $?
n=$(curl -s -b "$T/jar" -H "$o" -X POST --data-urlencode 'on=1' --data-urlencode $'text=Down on Saturday\r\n08-10 UTC "x"' "$A/note")
s=$(curl -s "http://127.0.0.1:$SP/api/stations")
[[ $n == *'"on":true'* && $s == *'"note":"Down on Saturday\u000a08-10 UTC \"x\""'* ]] && grep -q 'on=true' "$T/srv-state/note.ini"
check "note: shown on /api/stations, kept in note.ini ($s)" $?
st=$(curl -s -b "$T/jar" "$A/state")
[[ $st == *'"note":{"on":true,"text":"Down on Saturday'* ]]
check "note: in the manager's state" $?
curl -s -b "$T/jar" -H "$o" -X POST -d 'on=0&text=kept' "$A/note" > /dev/null
[[ $(curl -s "http://127.0.0.1:$SP/api/stations") != *'"note"'* ]]
check "note: off = not on /api/stations" $?
# the updater's buttons (2026-12-10): the manager only, from its own page; a
# copy that is no AppImage says why it does not install; Check now looks
code=$(curl -s -o /dev/null -w '%{http_code}' -H "$o" -X POST -d 'action=check' "$A/update")
[[ $code == 401 ]]
check "update: without the cookie, sign in ($code)" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -b "$T/jar" -X POST -d 'action=check' "$A/update")
[[ $code == 403 ]]
check "update: not from its own page ($code)" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -b "$T/jar" -H "$o" -X POST -d 'action=wipe' "$A/update")
[[ $code == 400 ]]
check "update: an unknown action ($code)" $?
u=$(curl -s -w ' %{http_code}' -b "$T/jar" -H "$o" -X POST -d 'action=install' "$A/update")
[[ $u == *'"ok":false'*' 409' ]]
check "update: Install now refused with the reason here ($u)" $?
u=$(curl -s -b "$T/jar" -H "$o" -X POST -d 'action=check' "$A/update")
done_=1
for _ in $(seq 50); do
  s=$(curl -s -b "$T/jar" "$A/state")
  [[ $s == *'"busy":false'* && $s == *'"result_at":'[1-9]* ]] && { done_=0; break; }
  sleep 0.2
done
[[ $u == '{"ok":true}' ]] && ((done_ == 0))
check "update: Check now looked (and its result is in the state)" $?

# offline over a restart of the server (2026-12-28), and one bound before the
# server kept when it was last here: that from spots.db, by the helper
kill "$HLPID"; wait "$HLPID" 2>/dev/null
offline_as() {     # $1 = what /api/stations must hold, within 15 s
  for _ in $(seq 75); do
    s=$(curl -s "http://127.0.0.1:$SP/api/stations")
    [[ $s == *$1* ]] && return 0
    sleep 0.2
  done
  return 1
}
last=$(curl -s "http://127.0.0.1:$SP/api/stations" | grep -oE '"last":[0-9]+')
kill "$SRVPID"; wait "$SRVPID" 2>/dev/null
server_up
offline_as '"name":"mock station"' && [[ -n $last && $s == *"$last}"* ]]
check "offline: the same after the server's restart ($last)" $?
kill "$SRVPID"; wait "$SRVPID" 2>/dev/null
grep -qP '\tW1VIS\t203\.0\.113\.7\t' "$T/srv-state/visitors.tsv"
check "a visit open when the server stopped is logged too" $?
printf '[visitors]\nlogin = maybe\n' >> "$T/server.ini"
"$SRV" --config "$T/server.ini" --state "$T/srv-state" --check-config > /dev/null 2>&1; code=$?
[[ $code == 2 ]]
check "[visitors] login: neither true nor false = a bad config ($code)" $?
sed -i 's/^login = maybe/login = false/' "$T/server.ini"
cut -f1-4 "$T/srv-state/clients.tsv" > "$T/four" && cp "$T/four" "$T/srv-state/clients.tsv"
server_up
offline_as '"offline":[{"call":"OK1GAT","loc":"","name":"","version":"","last":1' && [[ $(cut -f2 "$T/four" | tail -1) == $(cut -f2 "$T/srv-state/clients.tsv" | tail -1) ]]
check "offline: a file of before, when it was last here from spots.db, its key kept ($(grep -oE '"offline":[^]]*' <<< "$s"))" $?

[[ $(curl -s -H "$VIA" "$S/api/stations") == *'"offline":[{"call":"OK1GAT"'* && $(curl -s -H "$VIA" "$S/api/visitor") == '{"login":false,"free":true,"need":false,"call":null}' && $(curl -s -b "$T/jar" "$A/visitors") == '{"ok":true,"off":true}' ]]
check "[visitors] login = false: open to everybody" $?
[[ $(curl -s -H "$VIA" "$S/api/online") == *'"login":false,"page":{"n":0,"nameless":0,"calls":[]},"telnet":'* ]]
check "… and no callsigns of the page to list" $?

if ((fails)); then
  echo "--- server log"; tail -20 "$T/srv.log"; echo "--- station log"; grep -i server "$T/hl.log" | tail -10
  echo "server-mock: $fails failed"; exit 1
fi
echo "server-mock: all passed"
