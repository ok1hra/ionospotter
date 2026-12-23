#!/usr/bin/env bash
# gate-ports — a gate's ports (tests/ports.sh, tests/gate_ports.py,
# src/test_ports.h): below the ephemeral range, held, never the same for two
# gates at once, a port something holds never handed out, given back when the
# gate's shell ends, a C gate's and a shell gate's apart.
#
#   tests/gate-ports.sh TEST_PORTS_TEST
#
# Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
set -uo pipefail
. "$(dirname "$0")/ports.sh"
CT=${1:?ionospotter-test-ports-test}
D=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-gate-ports.XXXXXX")
HOLD=
cleanup() { [[ -n $HOLD ]] && kill "$HOLD" 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT

fails=0
check() { if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1${3:+ (got: $3)}"; fails=$((fails + 1)); fi; }
# names: how many of the N from B are held (an abstract name nobody else may bind)
held() {  # B N [NS]
  python3 -I -c '
import socket, sys
b, n, ns = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
h = 0
for p in range(b, b + n):
    s = socket.socket(socket.AF_UNIX)
    try: s.bind(b"\0ionospotter-gate-port-" + (ns.encode() + b"-" if ns else b"") + str(p).encode())
    except OSError: h += 1
    s.close()
print(h)' "$1" "$2" "${3:-}"
}
read -r ELO _ < /proc/sys/net/ipv4/ip_local_port_range

# 1. ten ports: in the window, held
B=$(gate_ports 10)
check "gate_ports 10: a base from 20000, below the ephemeral range ($ELO)" \
  $([[ $B =~ ^[0-9]+$ ]] && (( B >= 20000 && B + 10 <= ELO )); echo $?) "$B"
check "… all ten held" $([[ $(held "$B" 10) == 10 ]]; echo $?) "$(held "$B" 10)"

# 2. 24 gates at once, 25 ports each: every block whole and apart
pids=()
for i in $(seq 24); do ( gate_ports 25 > "$T/p.$i" ) & pids+=($!); done
wait "${pids[@]}"
r=$(python3 -I - "$T" "$B" <<'PY'
import os, sys
d, b0 = sys.argv[1], int(sys.argv[2])
taken = set(range(b0, b0 + 10)); bad = []
for f in sorted(os.listdir(d)):
    if not f.startswith("p."): continue
    t = open(os.path.join(d, f)).read().strip()
    if not t.isdigit(): bad.append(f + " none"); continue
    blk = set(range(int(t), int(t) + 25))
    if blk & taken: bad.append(f + " overlaps")
    taken |= blk
print("ok" if not bad and len(taken) == 10 + 24 * 25 else bad)
PY
)
check "24 gates at once, 25 ports each: 24 blocks, none sharing a port" $([[ $r == ok ]]; echo $?) "$r"

# 3. given back once the gate's shell ends
CB=$(bash -c '. "$1/ports.sh"; gate_ports 5' _ "$D")
ok=1
for _ in $(seq 30); do [[ $(held "$CB" 5) == 0 ]] && { ok=0; break; }; sleep 0.1; done
check "a gate's ports given back within 3 s of its shell's end" $ok "$(held "$CB" 5) still held"

# 4. a port in use never handed out; no room = a refusal. A window of 30 of
# this gate's own ports, a TCP listener on its 16th and a UDP socket on its
# 17th: one block of 10 fits on each side of them, a third does not.
W=$(gate_ports 30)
python3 -I -c '
import socket, sys, time
p = int(sys.argv[1])
t = socket.socket(); t.bind(("127.0.0.1", p)); t.listen()
u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); u.bind(("127.0.0.1", p + 1))
print("up", flush=True); time.sleep(60)' "$((W + 15))" > "$T/hold" &
HOLD=$!
for _ in $(seq 50); do grep -q up "$T/hold" && break; sleep 0.1; done
export GATE_PORTS_NS=t$$ GATE_PORTS_RANGE=$W-$((W + 29))
a=$(gate_ports 10); b=$(gate_ports 10); c=$(gate_ports 10 2> /dev/null); rc=$?
unset GATE_PORTS_NS GATE_PORTS_RANGE
r=$(python3 -I -c '
import sys
w, a, b = (int(x) for x in sys.argv[1:4])
A, B = set(range(a, a + 10)), set(range(b, b + 10)); busy = {w + 15, w + 16}
print("ok" if not (A & B) and not ((A | B) & busy) and (A | B) <= set(range(w, w + 30)) else (a, b))' "$W" "${a:-0}" "${b:-0}")
check "a TCP listener's and a UDP socket's ports never handed out" $([[ $r == ok ]]; echo $?) "$r"
check "… no room left for a third block: refused, nothing printed" $([[ $rc != 0 && -z $c ]]; echo $?) "rc $rc '$c'"
kill "$HOLD" 2>/dev/null; wait "$HOLD" 2>/dev/null; HOLD=

# 5. a C gate's ports (test_ports.h) and a shell gate's: apart
coproc CP { "$CT" 20; }
read -r -t 5 CPB <&"${CP[0]}"
check "test_ports.h: 20 ports, from 20000, below the ephemeral range, held" \
  $([[ ${CPB:-} =~ ^[0-9]+$ ]] && (( CPB >= 20000 && CPB + 20 <= ELO )) && [[ $(held "$CPB" 20) == 20 ]]; echo $?) "${CPB:-none}"
pids=()
for i in $(seq 12); do ( gate_ports 30 > "$T/c.$i" ) & pids+=($!); done
wait "${pids[@]}"           # never a bare wait: the C side runs as a coproc
r=$(python3 -I - "$T" "$CPB" <<'PY'
import os, sys
d, c = sys.argv[1], set(range(int(sys.argv[2]), int(sys.argv[2]) + 20))
bad = [f for f in os.listdir(d) if f.startswith("c.") and
       (not open(os.path.join(d, f)).read().strip().isdigit() or
        c & set(range(int(open(os.path.join(d, f)).read()), int(open(os.path.join(d, f)).read()) + 30)))]
print("ok" if not bad else bad)
PY
)
check "… a shell gate's never among them" $([[ $r == ok ]]; echo $?) "$r"
eval "exec ${CP[1]}>&-"
wait "$CP_PID" 2>/dev/null
check "… given back when that gate ends" $([[ $(held "$CPB" 20) == 0 ]]; echo $?) "$(held "$CPB" 20) held"

if (( fails )); then echo "FAIL ($fails)"; exit 1; fi
echo PASS
