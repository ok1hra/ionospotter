# ports.sh — sourced by a shell gate: its ports, free and its own.
#
#   . "$(dirname "$0")/ports.sh"
#   B=$(gate_ports 8) || exit 1     # B … B+7: free, below the ephemeral range,
#                                   # held for this gate until its shell ends
#
# Never a port of RANDOM's: two gates in parallel took the same one, or one a
# curl's connection had (tests/gate_ports.py says how and why). A port a gate
# hands its program and the stand-ins it starts comes from here — one call
# for all of them, the rest as offsets. A C gate has src/test_ports.h.
#
# Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.

_gate_ports_py=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/gate_ports.py

gate_ports() {  # N → the first of N ports
  local b
  b=$(python3 -I "$_gate_ports_py" "${1:-1}" "$$" < /dev/null) || return 1
  [[ $b =~ ^[0-9]+$ ]] || { echo "gate_ports: no answer" >&2; return 1; }
  echo "$b"
}
