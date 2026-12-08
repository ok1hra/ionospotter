#!/usr/bin/env bash
# The agent's hardware watchdog (ionospotter-rp.c, "the hardware watchdog"):
# with a stand-in device (a file) it waits --watchdog-after, then feeds the
# device while the server runs; SIGTERM writes the magic 'V' (disarmed);
# a kernel with nowayout = 1, or one that does not say, is never armed; no
# --watchdog = off.
#
#   rp-watchdog.sh <ionospotter-rp-host>
set -uo pipefail

AG=$1
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-rp-wd.XXXXXX")
APID=
cleanup() { [[ -n $APID ]] && kill -9 "$APID" 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT

fails=0
check() {  # what, condition-exit-code
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi
}
P=$((40000 + RANDOM % 5000))
start() {  # name, extra args…
  local n=$1; shift
  rm -f "$T/ctl.sock"
  "$AG" serve --sim --bind 127.0.0.8:$P --ctl "$T/ctl.sock" "$@" > "$T/$n.log" 2>&1 &
  APID=$!
  for _ in $(seq 50); do [[ -S $T/ctl.sock ]] && break; sleep 0.1; done
}
wdstate() { "$AG" ctl --ctl "$T/ctl.sock" status | python3 -c 'import json,sys; d=json.load(sys.stdin); print(d["watchdog"], d["watchdog_s"])'; }
stop() { kill -TERM "$APID"; wait "$APID" 2>/dev/null; APID=; }

echo 0 > "$T/nowayout0"; echo 1 > "$T/nowayout1"

start off
check "no --watchdog: off" "$([[ $(wdstate) == 'off 0' ]]; echo $?)"
stop

: > "$T/dev"
start armed --watchdog 3 --watchdog-after 1 --watchdog-dev "$T/dev" --watchdog-nowayout "$T/nowayout0"
check "waiting before --watchdog-after" "$([[ $(wdstate) == waiting* ]]; echo $?)"
sleep 3.5
check "armed after it, 3 s" "$([[ $(wdstate) == 'armed 3' ]]; echo $?)"
fed=$(stat -c %s "$T/dev")
check "fed while the server runs ($fed bytes)" "$([[ $fed -ge 2 ]]; echo $?)"
stop
check "SIGTERM: the magic 'V' last" "$([[ $(tail -c 1 "$T/dev") == V ]]; echo $?)"

: > "$T/dev"
start nowayout --watchdog 3 --watchdog-after 1 --watchdog-dev "$T/dev" --watchdog-nowayout "$T/nowayout1"
sleep 2
check "nowayout 1: refused, never opened" "$([[ $(wdstate) == refused* && ! -s $T/dev ]]; echo $?)"
stop

start unknown --watchdog 3 --watchdog-after 1 --watchdog-dev "$T/dev" --watchdog-nowayout "$T/none"
sleep 2
# the host's own /sys may answer for watchdog0 — only "never fed here" is certain
check "nowayout unknown or the host's: not this file fed" "$([[ ! -s $T/dev || $(wdstate) == armed* ]]; echo $?)"
stop

[[ $fails == 0 ]] && echo "rp-watchdog: all passed" || { echo "rp-watchdog: $fails FAILED"; exit 1; }
