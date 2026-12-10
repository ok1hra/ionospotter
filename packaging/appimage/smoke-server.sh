#!/usr/bin/env bash
# Smoke test of the IonoSpotter Server's AppImage (docs/SERVER.md) — on this
# machine, or with --container in a clean debian:12 (--image debian:13):
# AppRun names the system libraries it lacks, the installer puts them in,
# then the server runs from the AppImage: --version, --apache-config, the
# first start writes its config and stops (exit 2), a configured start
# answers its page and /api/stations, its helper is there.
#
#   packaging/appimage/smoke-server.sh <AppImage> [--container [--image debian:13]]
#
# Copyright (C) 2026 Dan Pech OK1HRA.
# Part of IonoSpotter. GPL-3.0-or-later.
set -uo pipefail

AI=$(readlink -f "$1"); shift
CONTAINER= IMAGE=debian:12 INSTALL=
while (($#)); do
  case $1 in
    --container) CONTAINER=1 ;;
    --image) IMAGE=$2; shift ;;
    --install) INSTALL=$2; shift ;;
  esac
  shift
done
if [[ -n $CONTAINER ]]; then
  HERE=$(cd "$(dirname "$0")" && pwd)
  exec "${SKIM_CONTAINER:-podman}" run --rm -v "$AI:/app/$(basename "$AI"):ro" \
    -v "$HERE/smoke-server.sh:/smoke.sh:ro" -v "$HERE/../install.sh:/install.sh:ro" "docker.io/library/$IMAGE" bash -c \
    "bash /smoke.sh '/app/$(basename "$AI")' --install /install.sh"
fi

export APPIMAGE_EXTRACT_AND_RUN=1
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-server-smoke.XXXXXX")
PID=
cleanup() { [[ -n $PID ]] && kill "$PID" 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
export HOME=$T TMPDIR=$T
fails=0
check() { if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi; }
get() {  # port path → status line and body (HTTP/1.0 over bash's /dev/tcp)
  exec 3<>"/dev/tcp/127.0.0.1/$1" || return 1
  printf 'GET %s HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n' "$2" >&3
  cat <&3
  exec 3>&-
}
echo "smoke: $(basename "$AI") on $(. /etc/os-release && echo "$PRETTY_NAME")"

if [[ -n $INSTALL ]]; then
  out=$("$AI" --version 2>&1); rc=$?
  [[ $rc == 127 && $out == *"this system lacks"* ]]
  check "a clean system: AppRun names the missing libraries (exit 127)" $?
  bash "$INSTALL" --deps-only > "$T/deps.log" 2>&1
  check "the installer puts them in" $?
fi
v=$("$AI" --version 2>&1)
[[ $v == "ionospotter-server "[0-9]* ]]
check "--version: $v" $?
a=$("$AI" --apache-config spots.example.org 2>&1)
[[ $a == *"ServerName spots.example.org"* && $a == *"upgrade=websocket"* ]]
check "--apache-config prints a vhost" $?
"$AI" --config "$T/server.ini" --state "$T/state" > "$T/first.log" 2>&1
rc=$?
[[ $rc == 2 && -f $T/server.ini ]]
check "the first start writes its config and stops (exit $rc)" $?
P=$((32000 + RANDOM % 3000))
sed -i "s/^host =.*/host = 127.0.0.1/; s/^listen =.*/listen = 127.0.0.1:$P/; s/^port = 7300/port = 0/" "$T/server.ini"
"$AI" --config "$T/server.ini" --state "$T/state" > "$T/run.log" 2>&1 &
PID=$!
up=1
for _ in $(seq 100); do
  if get "$P" /api/stations 2>/dev/null | grep -q '"stations":\[\]'; then up=0; break; fi
  sleep 0.2
done
check "it answers /api/stations" $up
get "$P" / 2>/dev/null | grep -q 'server-app.js'
check "it serves its page" $?
get "$P" / 2>/dev/null | grep -qi '^Content-Security-Policy:'
check "with its security headers" $?
! grep -q "server-q not found" "$T/run.log"
check "its comparison helper is in the AppImage" $?
if ((fails)); then
  echo "--- the server's log"; cat "$T/first.log" "$T/run.log"
  echo "smoke: $fails failed"; exit 1
fi
echo "smoke: all passed"
