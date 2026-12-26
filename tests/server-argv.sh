#!/usr/bin/env bash
# Gate `server-argv` (docs/SERVER.md "Install", docs/OPERATIONS.md "Updates"):
# the IonoSpotter Server restarts into another version with the command line
# it was started with. GOption takes what it parsed out of argv: up to
# 0.20.0 an update started the new file bare, without its --config — with
# the unit of --install-service it wrote a default server.ini in the state
# directory, ended with 2 and stayed down (RestartPreventExitStatus=2).
#
# Both ways into skim_hd_update_exec, no release and no signature needed:
# back to .prev at the start after three crashes, and the updater's restart
# of a running server (the manager's "Back to …"). The file swapped in is a
# script that writes down its arguments.
#
# Copyright (C) 2026 Dan Pech OK1HRA.
# Part of IonoSpotter. GPL-3.0-or-later.
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

SRV=$1
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-srvargv.XXXXXX")
PID=
cleanup() { [[ -n $PID ]] && kill "$PID" 2>/dev/null; wait 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
unset INVOCATION_ID JOURNAL_STREAM SKIM_SUPERVISED CONFIGURATION_DIRECTORY STATE_DIRECTORY
export HOME="$T/home" XDG_CONFIG_HOME="$T/home/.config" XDG_STATE_HOME="$T/home/.state"   # where a bare start would go
export SKIM_UPDATE_URL=http://127.0.0.1:9                                                 # the updater: nowhere
export APPIMAGE="$T/ionospotter-server-x86_64.AppImage"
mkdir -p "$HOME" "$T/with space"

fails=0
check() { if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi; }

V=$("$SRV" --version | grep -oE '[0-9]+\.[0-9]+\.[0-9]+' | head -1)
[[ -n $V ]] || { echo "no version from $SRV"; exit 1; }
PORT=$(gate_ports 1) || exit 1
INI="$T/with space/server.ini"
cat > "$INI" <<INI
[server]
listen=127.0.0.1:$PORT
host=127.0.0.1
[telnet]
port=0
[update]
mode=off
INI

# the running file and the one it goes back to: the latter writes its
# arguments, one a line, whole or not at all
swap_files() {
  rm -f "$T/args"
  printf '#!/bin/sh\nexit 9\n' > "$APPIMAGE"
  printf '#!/bin/sh\nprintf "%%s\\n" "$@" > "%s/args.new"\nmv "%s/args.new" "%s/args"\n' "$T" "$T" "$T" > "$APPIMAGE.prev"
  chmod +x "$APPIMAGE" "$APPIMAGE.prev"
}
same_args() {  # the arguments wanted
  local want got
  want=$(printf '%s\n' "$@"); got=$(cat "$T/args" 2>/dev/null || echo "(never started)")
  [[ $got == "$want" ]] || { echo "       got:  ${got//$'\n'/ | }"; echo "       want: ${want//$'\n'/ | }"; return 1; }
}

echo "three crashes after an update: back at the start"
swap_files
ST="$T/crashed"
mkdir -p "$ST"
cat > "$ST/update.state" <<STATE
[update]
pending_path=$APPIMAGE
pending_from=0.0.1
pending_to=$V
running=$APPIMAGE
crashes=2
STATE
timeout 20 "$SRV" --config "$INI" --state "$ST" > "$T/crash.log" 2>&1
grep -q 'starting the earlier version again' "$T/crash.log"
check "it goes back" $?
same_args --config "$INI" --state "$ST"
check "with --config and --state as given" $?

echo "the updater restarts a running server"
swap_files
ST="$T/run state"
"$SRV" -c "$INI" "--state=$ST" > "$T/run.log" 2>&1 &
PID=$!
A=http://127.0.0.1:$PORT/api/admin
o="Origin: http://127.0.0.1:$PORT"
up=1
for _ in $(seq 100); do curl -s -m 2 -o /dev/null "$A/state" && { up=0; break; }; sleep 0.1; done
check "it runs" $up
curl -s -m 5 -c "$T/jar" -H "$o" -X POST --data-urlencode "setup=$(cat "$ST/manager-setup.code" 2>/dev/null)" \
  --data-urlencode 'password=gate-pass-1' "$A/login" > /dev/null
u=$(curl -s -m 5 -b "$T/jar" -H "$o" -X POST -d 'action=rollback' "$A/update")
[[ $u == '{"ok":true}' ]]
check "back to the earlier version, asked for ($u)" $?
for _ in $(seq 100); do [[ -e $T/args ]] && break; sleep 0.1; done
same_args -c "$INI" "--state=$ST"
check "with -c and --state= as given" $?
wait "$PID"; rc=$?; PID=
((rc == 0))
check "in place: the same process ends as the new file does ($rc)" $?

if ((fails)); then
  echo "--- log, the crashes"; tail -5 "$T/crash.log"; echo "--- log, running"; tail -10 "$T/run.log"
  echo "server-argv: $fails failed"; exit 1
fi
echo "server-argv: all passed"
