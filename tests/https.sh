#!/usr/bin/env bash
# HTTPS gate ([status] https_port, tls_cert.h): ionospotter on the mock
# source serves its page over TLS beside http — a self-signed certificate
# made once (EC P-256, this machine's addresses as subjectAltName, the key
# 0600), the same one at the next start, status.json naming the port on both,
# a client that talks plain http to the TLS port changing nothing, a PEM
# pair of one's own served instead, and https_port=0 = no TLS port.
#
#   https.sh <ionospotter>
set -uo pipefail

HL=$1
command -v openssl >/dev/null || { echo "https: no openssl — skipped"; exit 77; }
command -v curl >/dev/null || { echo "https: no curl — skipped"; exit 77; }
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-https.XXXXXX")
PID=
cleanup() { [[ -n $PID ]] && kill "$PID" 2>/dev/null; wait 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
unset INVOCATION_ID JOURNAL_STREAM SKIM_SUPERVISED

fails=0
check() { if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi; }

HTTP=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
TLS=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
export XDG_CONFIG_HOME=$T/cfg XDG_DATA_HOME=$T/data XDG_STATE_HOME=$T/state
export SKIM_SCP_URL=http://127.0.0.1:9/ SKIM_DISCOVERY_PORT=$((40000 + RANDOM % 5000))
export SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/   # the shadows run by default: never the real RBN
ini() {  # https_port [cert key]
cat <<INI
[radio]
type=mock
rate=48000
[bands]
40m=7045500
[feed]
port=0
[status]
console_s=0
http_port=$HTTP
https_port=$1
https_cert=${2:-}
https_key=${3:-}
[db]
enabled=false
[voacap]
enabled=false
INI
}
start() {
  ini "$@" > "$T/headless.ini"
  "$HL" --config "$T/headless.ini" > "$T/log" 2>&1 &
  PID=$!
  for _ in $(seq 100); do curl -s -o /dev/null "http://127.0.0.1:$HTTP/status.json" && break; sleep 0.1; done
}
stop() { kill "$PID" 2>/dev/null; wait "$PID" 2>/dev/null; PID=; }
py() { python3 -c "import json,sys; d=json.loads(sys.argv[1]); print($1)" "$2"; }

start "$TLS"
grep -q "has no TLS" "$T/log" && { echo "https: this system's GIO has no TLS (glib-networking) — skipped"; exit 77; }
D=$T/state/ionospotter/tls
s=$(curl -sk "https://127.0.0.1:$TLS/status.json")
[[ $(py 'd.get("https_port")' "$s" 2>/dev/null) == "$TLS" ]]
check "status.json over https, naming the https port" $?
s=$(curl -s "http://127.0.0.1:$HTTP/status.json")
[[ $(py 'd.get("https_port")' "$s" 2>/dev/null) == "$TLS" ]]
check "… and over http" $?
[[ -f $D/cert.pem && $(stat -c %a "$D/key.pem") == 600 ]]
check "a self-signed pair in the state directory, the key 0600" $?
openssl x509 -in "$D/cert.pem" -noout -ext subjectAltName 2>/dev/null | grep -q "IP Address:127.0.0.1"
check "its subjectAltName names this machine's addresses" $?
FP=$(openssl x509 -in "$D/cert.pem" -noout -fingerprint -sha256 | cut -d= -f2)
grep -q "web: https://<this machine>:$TLS/ . a self-signed certificate .*SHA-256 $FP" "$T/log"
check "the log names it and its fingerprint" $?
served=$(echo | openssl s_client -connect "127.0.0.1:$TLS" 2>/dev/null | openssl x509 -noout -fingerprint -sha256 | cut -d= -f2)
[[ $served == "$FP" ]]
check "that certificate is served" $?
curl -s -m 3 -o /dev/null "http://127.0.0.1:$TLS/" ; curl -sk -o /dev/null -w '%{http_code}' "https://127.0.0.1:$TLS/rx.html" | grep -q 200
check "plain http on the TLS port changes nothing; rx.html over https" $?
stop

start "$TLS"
[[ $(openssl x509 -in "$D/cert.pem" -noout -fingerprint -sha256 | cut -d= -f2) == "$FP" ]] &&
  curl -sk -o /dev/null "https://127.0.0.1:$TLS/status.json"
check "the next start serves the same certificate" $?
stop

openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 2 -subj /CN=own.example \
  -keyout "$T/own.key" -out "$T/own.pem" 2>/dev/null
start "$TLS" "$T/own.pem" "$T/own.key"
echo | openssl s_client -connect "127.0.0.1:$TLS" 2>/dev/null | openssl x509 -noout -subject | grep -q own.example
check "a PEM pair of one's own is served instead" $?
stop

start 0
! curl -sk -m 2 -o /dev/null "https://127.0.0.1:$TLS/status.json" &&
  [[ $(py 'd.get("https_port")' "$(curl -s "http://127.0.0.1:$HTTP/status.json")") == None ]]
check "https_port=0: no TLS port, none in status.json" $?
stop

[[ $fails == 0 ]] && echo "https: all ok" || { echo "https: $fails failed"; tail -20 "$T/log"; }
exit $(( fails > 0 ))
