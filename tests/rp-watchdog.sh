#!/usr/bin/env bash
# The agent's hardware watchdog (ionospotter-rp.c, "the hardware watchdog"):
# with a stand-in device (a file) it waits --watchdog-after, then feeds the
# device while the server runs; SIGTERM writes the magic 'V' (disarmed);
# a kernel with nowayout = 1, or one that does not say, is never armed; no
# --watchdog = off. 0.12: armed, it makes the Zynq's SWDT reset the board —
# a file stands in for its registers (--watchdog-regs): the mode register
# 0x35 (WDEN, IRQEN: Pavel Demin's kernel) becomes 0x33 written with the key
# 0xABC, again when something rewrites it; one not running is left alone; a
# device that is not the SWDT says nothing (null).
#
#   rp-watchdog.sh <ionospotter-rp-host>
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

AG=$1
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-rp-wd.XXXXXX")
APID=
cleanup() { [[ -n $APID ]] && kill -9 "$APID" 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT

fails=0
check() {  # what, condition-exit-code
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi
}
P=$(gate_ports 1) || exit 1
start() {  # name, extra args…
  local n=$1; shift
  rm -f "$T/ctl.sock"
  "$AG" serve --sim --bind 127.0.0.8:$P --ctl "$T/ctl.sock" "$@" > "$T/$n.log" 2>&1 &
  APID=$!
  for _ in $(seq 50); do [[ -S $T/ctl.sock ]] && break; sleep 0.1; done
}
wdreset() { "$AG" ctl --ctl "$T/ctl.sock" status | python3 -c 'import json,sys; print(json.dumps(json.load(sys.stdin).get("watchdog_reset")))'; }
zmr() { od -An -tx4 -N4 "$T/regs" | tr -d ' '; }
regs() { python3 -c 'import struct,sys; open(sys.argv[1],"wb").write(struct.pack("<I",int(sys.argv[2],16))+bytes(4092))' "$T/regs" "$1"; }
setzmr() { python3 -c 'import struct,sys; f=open(sys.argv[1],"r+b"); f.write(struct.pack("<I",int(sys.argv[2],16)))' "$T/regs" "$1"; }
wdstate() { "$AG" ctl --ctl "$T/ctl.sock" status | python3 -c 'import json,sys; d=json.load(sys.stdin); print(d["watchdog"], d["watchdog_s"])'; }
stop() { kill -TERM "$APID"; wait "$APID" 2>/dev/null; APID=; }

echo 0 > "$T/nowayout0"; echo 1 > "$T/nowayout1"

start off
check "no --watchdog: off" "$([[ $(wdstate) == 'off 0' ]]; echo $?)"
stop

: > "$T/dev"
regs 35
start armed --watchdog 3 --watchdog-after 1 --watchdog-dev "$T/dev" --watchdog-nowayout "$T/nowayout0" --watchdog-regs "$T/regs"
check "waiting before --watchdog-after" "$([[ $(wdstate) == waiting* ]]; echo $?)"
check "  the registers untouched meanwhile" "$([[ $(zmr) == 00000035 ]]; echo $?)"
sleep 3.5
check "armed after it, 3 s" "$([[ $(wdstate) == 'armed 3' ]]; echo $?)"
check "  RSTEN on, IRQEN off, the key: 0x35 → 0x00abc033 ($(zmr))" "$([[ $(zmr) == 00abc033 ]]; echo $?)"
check "  watchdog_reset true" "$([[ $(wdreset) == true ]]; echo $?)"
setzmr 35
sleep 2.5
check "  rewritten under it: set again ($(zmr))" "$([[ $(zmr) == 00abc033 && $(wdreset) == true ]]; echo $?)"
fed=$(stat -c %s "$T/dev")
check "fed while the server runs ($fed bytes)" "$([[ $fed -ge 2 ]]; echo $?)"
stop
check "SIGTERM: the magic 'V' last" "$([[ $(tail -c 1 "$T/dev") == V ]]; echo $?)"

: > "$T/dev"
regs 34
start notrunning --watchdog 3 --watchdog-after 1 --watchdog-dev "$T/dev" --watchdog-nowayout "$T/nowayout0" --watchdog-regs "$T/regs"
sleep 2.5
check "an SWDT not running (0x34): left alone, watchdog_reset false" "$([[ $(zmr) == 00000034 && $(wdreset) == false ]]; echo $?)"
stop

: > "$T/dev"
start notswdt --watchdog 3 --watchdog-after 1 --watchdog-dev "$T/dev" --watchdog-nowayout "$T/nowayout0"
sleep 2.5
check "not the SWDT (a file): armed, watchdog_reset null" "$([[ $(wdstate) == 'armed 3' && $(wdreset) == null ]]; echo $?)"
check "  and the log says why" "$(grep -q "not the Zynq's SWDT" "$T/notswdt.log"; echo $?)"
stop
start off2
r=$(wdreset)
stop
check "off: watchdog_reset null" "$([[ $r == null ]]; echo $?)"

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
