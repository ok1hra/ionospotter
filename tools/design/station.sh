#!/usr/bin/env bash
# station.sh — a mock IonoSpotter to look at the page with: no radio, no
# network, its own directory. It prints "URL PASSWORD" and runs until its
# stdin closes or it is signalled, so whoever starts it takes it down.
#
#   tools/design/station.sh <ionospotter> [spots-dir]
#
# Eight bands and every mode are on, so the page has all its parts; the
# manager's password is made here, for this run.
#
# Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
set -uo pipefail
HL=${1:?the ionospotter binary}
. "$(dirname "$0")/../../tests/ports.sh"
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-design-st.XXXXXX")
PID=
cleanup() { [[ -n $PID ]] && kill "$PID" 2>/dev/null && wait "$PID" 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
trap 'exit 0' INT TERM HUP
GP=$(gate_ports 24) || exit 1
HTTP=$((GP + 1))
cat > "$T/headless.ini" <<EOF
[station]
locator=JN79
[radio]
type=mock
rate=48000
[bands]
160m=1840000 cw:v2,wspr
80m=3530000 cw:v2,rtty
40m=7045500 cw:v2,rtty,ft8,js8,wspr
30m=10120000 cw:v2,wspr
20m=14045500 cw:v2,rtty,ft8,ft4,js8,jtty,ohf,wspr
17m=18090000 cw:v2
15m=21045000 cw:v2,rtty
10m=28045000 cw:v2
[feed]
call=OK1TST
port=$GP
address=ionospotter.example.net:7300
[rbn]
enabled=true
port=$((GP + 2))
ft_port=$((GP + 8))
[status]
console_s=0
http_port=$HTTP
https_port=0
[hub]
enabled=false
[peers]
enabled=false
[voacap]
enabled=false
[update]
mode=off
[link]
origins=https://log.example.org
[inbox]
calls=OK1TST
EOF
export XDG_CONFIG_HOME=$T/cfg XDG_DATA_HOME=$T/data XDG_STATE_HOME=$T/state
export SKIM_SCP_URL=http://127.0.0.1:9/ SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_PPM_RBN_HOST=127.0.0.1:9
export SKIM_DISCOVERY_PORT=$((GP + 5)) SKIM_DISK_FIRST_S=0
unset INVOCATION_ID JOURNAL_STREAM SKIM_SUPERVISED SKIM_CW_ENGINE
mkdir -p "$T/state/ionospotter"
export SKIM_PANO_TEST=1                        # the question about the Panorama has its screens here …
printf '[ask]\nanswer=no\n' > "$T/state/ionospotter/panorama.ini"   # … but asks only in its own scenes
[[ -n ${2:-} && -f $2/spots.tsv ]] && cp "$2/spots.tsv" "$T/state/ionospotter/"
PW=$(head -c 12 /dev/urandom | base64 | tr -dc 'A-Za-z0-9')Aa1
printf '%s\n%s\n' "$PW" "$PW" | "$HL" --config "$T/headless.ini" --set-password > "$T/pw.log" 2>&1 || { cat "$T/pw.log" >&2; exit 1; }
nice -n 10 "$HL" --config "$T/headless.ini" > "$T/log" 2>&1 &
PID=$!
for _ in $(seq 100); do
  curl -sf -o /dev/null "http://127.0.0.1:$HTTP/status.json" && break
  kill -0 "$PID" 2>/dev/null || { tail -20 "$T/log" >&2; exit 1; }
  sleep 0.2
done
echo "http://127.0.0.1:$HTTP $PW"
read -r _ || true
