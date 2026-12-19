#!/usr/bin/env bash
# p1-share-e2e: the shared IQ end to end (docs/SHARE.md). The agent's
# simulated board (ionospotter-rp-host --sim) on 127.0.0.6 is the radio of
# IonoSpotter A, which records 20m ([record]) and shares it ([share], on
# 127.0.0.1:<port> by SKIM_SHARE_BIND — a board's 1024 is not ours in a gate):
#   - ionospotter-hpsdr-probe through the share: its IQ is A's recording,
#     byte for byte; A's status.json shows it while it streams, not after
#   - IonoSpotter B naming the share as its radio streams from it, and A's
#     share is not reconfigured by it; host=auto says the share once and
#     never starts on it
#   - B phases over the share: A receives 40m on both inputs and shares IN1
#     and IN2; B's in=12 band, then its ip=ab band (IP B's receiver taken
#     from the share's one address), asks for the agent's stamps and pairs
#     them — the sim's common noise coherent; with IP A full and [rp]
#     b_host naming the share, the IN2 receiver finds no room and no second
#     stream is taken for it (another clock's epochs): 40m on IN1 alone
#   - a raw program that sent its layout and start once (HermesIntf) gets
#     its packets on over A's restart from the page — the seq never back
#
#   p1-share.sh <ionospotter> <ionospotter-rp-host> <ionospotter-hpsdr-probe> <ionospotter-p1share-test>
set -uo pipefail

HL=$1 AG=$2 PR=$3 PT=$4
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-p1share.XXXXXX")
PID= APID= BPID= CPID=
cleanup() {
  for p in $PID $BPID $CPID $APID; do kill "$p" 2>/dev/null; done
  wait 2>/dev/null
  rm -rf "$T"
}
trap cleanup EXIT

fails=0
check() {  # what, condition-exit-code
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); fi
}
freeport() {  # tcp|udp
  python3 -c 'import socket,sys; s=socket.socket(socket.AF_INET, socket.SOCK_DGRAM if sys.argv[1]=="udp" else socket.SOCK_STREAM); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])' "$1"
}
waitlog() {  # file pattern tenths
  for _ in $(seq "${3:-100}"); do grep -Eq "$2" "$1" 2>/dev/null && return 0; sleep 0.1; done
  return 1
}
py() { python3 -c "import json,sys; d=json.loads(sys.argv[1]); print($1)" "$2"; }
is() {  # what, expression, json, wanted — and what came when it is not
  local got; got=$(py "$2" "$3" 2>&1)
  if [[ $got == "$4" ]]; then check "$1" 0; else check "$1 — got: ${got:0:300}" 1; fi
}

P=$(freeport udp) SP=$(freeport udp) HTTP=$(freeport tcp) HTTPB=$(freeport tcp)
"$AG" serve --sim --bind 127.0.0.6:$P --ctl "$T/ctl.sock" --orphan-s 2 > "$T/agent.log" 2>&1 &
APID=$!
for _ in $(seq 50); do [[ -S $T/ctl.sock ]] && break; sleep 0.1; done

export SKIM_SCP_URL=http://127.0.0.1:9/
export SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/   # the shadows run by default: never the real RBN
mkdir -p "$T/rec"
cat > "$T/a.ini" <<INI
[radio]
type=hpsdr-p1
host=127.0.0.6
rate=48000
[bands]
20m=14045500
40m=7045500 in=12
[feed]
port=0
[status]
console_s=0
http_port=$HTTP
https_port=0
[web]
settings_from=127.0.0.1
[hub]
enabled=false
[record]
enabled=true
bands=20m
minutes=30
dir=$T/rec
[share]
enabled=true
INI
# A: its own dirs, the board's port, the share's port
# (exec: the PID a background start gives is the program's, not a subshell's)
runa() {
  exec env XDG_CONFIG_HOME="$T/a/cfg" XDG_DATA_HOME="$T/a/data" XDG_STATE_HOME="$T/a/state" \
    SKIM_HPSDR_DISCOVER=127.0.0.6:$P SKIM_SHARE_BIND=127.0.0.1:$SP SKIM_SHARE_ORPHAN_S=2 \
    SKIM_DISCOVERY_PORT="$(freeport udp)" "$HL" "$@"
}
(runa --set-password > /dev/null 2>&1 <<< 'gate-secret')
runa --config "$T/a.ini" > "$T/a.log" 2>&1 &
PID=$!
U=http://127.0.0.1:$HTTP
curl -s -c "$T/jar" -H "Origin: $U" -d 'action=login&password=gate-secret' "$U/api/manager" > /dev/null
waitlog "$T/a.log" "radio: streaming" 150
waitlog "$T/a.log" "share: this PC answers as a Red Pitaya on UDP $SP"
check "A streams from the board and answers as a Red Pitaya on UDP $SP" $?
sj() { curl -s -b "$T/jar" "$U/status.json"; }
for _ in $(seq 50); do [[ $(curl -s -c "$T/jar" -b "$T/jar" -H "Origin: $U" -d 'action=login&password=gate-secret' -o /dev/null -w '%{http_code}' "$U/api/manager") == 200 ]] && break; sleep 0.2; done
s=$(sj)
is "status.json share: the port, 20m on IN1, 40m on IN1 and IN2, no client" '(d["share"]["port"], [(b["band"], b["in"]) for b in d["share"]["bands"]], d["share"]["clients"])' "$s" "($SP, [('20m', [1]), ('40m', [1, 2])], [])"

# ---- the probe through the share: A's recording, byte for byte ----------------
"$PR" 127.0.0.1:$SP 48000 14045500 3 "$T/probe.cf32" > "$T/probe.log" 2>&1 &
PRPID=$!
sleep 1.5
s=$(sj)
is "while the probe streams: one client, 1 RX × 48 kHz, an IonoSpotter, pass-through, no stamps (it phases nothing)" '[(c["nrx"], c["rate"], c["ionospotter"], [r["how"] for r in c["rx"]], c["stamped"]) for c in d["share"]["clients"]]' "$s" "[(1, 48000, True, ['pass'], False)]"
wait $PRPID
check "the probe: discovery (a share), 3 s streamed, stopped" $?
grep -q "shared IQ: IonoSpotter" "$T/probe.log" && grep -q "after stop: idle" "$T/probe.log"
check "… it read the share's SKSH, and after its stop the share is idle" $?
sleep 0.5
s=$(sj)
[[ $(py 'len(d["share"]["clients"])' "$s") == 0 ]]
check "after the probe's stop: no client" $?
sleep 0.5                                       # the recording's last blocks on disk
python3 - "$T/probe.cf32" "$T/rec" > "$T/cmp.out" <<'PY'
import glob, os, struct, sys
probe = open(sys.argv[1], "rb").read()
rec = b"".join(open(f, "rb").read() for f in sorted(glob.glob(os.path.join(sys.argv[2], "*-20m-*.cf32"))))
p0 = 0                                          # the zeros before the share had the band's IQ (Q a -0.0)
while p0 + 8 <= len(probe) and struct.unpack_from("<2f", probe, p0) == (0.0, 0.0):
    p0 += 8
key = probe[p0:p0 + 512]
off = rec.find(key) if len(key) == 512 else -1
while off >= 0 and off % 8:
    off = rec.find(key, off + 1)
if off < 0:
    print(f"not found: probe {len(probe)} B (zeros {p0}), recording {len(rec)} B"); sys.exit(1)
n = min(len(probe) - p0, len(rec) - off, 2 * 48000 * 8)
same = probe[p0:p0 + n] == rec[off:off + n]
print(f"{n // 8} frames compared ({n / 8 / 48000:.2f} s) at recording frame {off // 8}: {'same' if same else 'DIFFERENT'}")
sys.exit(0 if same and n >= 1.5 * 48000 * 8 else 1)
PY
rc=$?
check "the probe's IQ = A's recording of 20m, byte for byte ($(cat "$T/cmp.out"))" $rc

# ---- IonoSpotter B: the share as its radio ------------------------------------
cat > "$T/b.ini" <<INI
[radio]
type=hpsdr-p1
host=127.0.0.1
rate=48000
[bands]
20m=14045500
[feed]
port=0
[status]
console_s=0
http_port=$HTTPB
https_port=0
[web]
settings_from=127.0.0.1
[hub]
enabled=false
INI
runb() {
  exec env XDG_CONFIG_HOME="$T/b/cfg" XDG_DATA_HOME="$T/b/data" XDG_STATE_HOME="$T/b/state" \
    SKIM_HPSDR_DISCOVER=127.0.0.1:$SP SKIM_DISCOVERY_PORT="$(freeport udp)" "$HL" "$@"
}
runb --config "$T/b.ini" > "$T/b.log" 2>&1 &
BPID=$!
waitlog "$T/b.log" "radio: streaming .{1,3} .*127\.0\.0\.1" 150
check "B streams from A's share (host named)" $?
sleep 3
! grep -qi "reconfigured" "$T/b.log" && ! grep -qi "reconfigured" "$T/a.log"
check "… nobody reconfigured anybody's receiver (A's board, B's share)" $?
s=$(sj)
is "A's share: B as an IonoSpotter keeping its stream alive, pass-through" '[(c["ionospotter"], c["alive"], [r["how"] for r in c["rx"]]) for c in d["share"]["clients"]]' "$s" "[(True, 'keepalive', ['pass'])]"
kill "$BPID"; wait "$BPID" 2>/dev/null; BPID=
sleep 1
s=$(sj)
[[ $(py 'len(d["share"]["clients"])' "$s") == 0 ]]
check "B stopped: its stream ended at A's share" $?
sed -i 's/^host=127.0.0.1$/host=auto/' "$T/b.ini"
runb --config "$T/b.ini" > "$T/b2.log" 2>&1 &
BPID=$!
waitlog "$T/b2.log" "is an IonoSpotter sharing its IQ" 100
check "B with host=auto: the share said once, as one to name" $?
sleep 2
s=$(sj)
! grep -q "radio: streaming" "$T/b2.log" && [[ $(py 'len(d["share"]["clients"])' "$s") == 0 ]] &&
  [[ $(grep -c "is an IonoSpotter sharing its IQ" "$T/b2.log") == 1 ]]
check "… and never started on it" $?
kill "$BPID"; wait "$BPID" 2>/dev/null; BPID=

# ---- B phases over the share ----------------------------------------------------
phb() {  # an expression of B's 40m phase (b)
  curl -s "http://127.0.0.1:$HTTPB/status.json" |
    python3 -c "import json,sys; d=json.load(sys.stdin); b=[x for x in d['bands'] if x['band']=='40m'][0]['phase']; print($1)"
}
coherent() {  # B's 40m: phased, B there, the combiner updating, the common noise coherent
  local v
  for _ in $(seq 40); do
    v=$(phb 'b is not None and not b["b_missing"] and b["updates"] >= 2 and (b["coherence"] or 0) > 0.9' 2>/dev/null)
    [[ $v == True ]] && return 0
    sleep 0.25
  done
  return 1
}
sed -e 's/^host=auto$/host=127.0.0.1/' -e 's/^20m=14045500$/40m=7045500 in=12/' "$T/b.ini" > "$T/b12.ini"
runb --config "$T/b12.ini" > "$T/b12.log" 2>&1 &
BPID=$!
waitlog "$T/b12.log" "radio: streaming .{1,3} .*127\.0\.0\.1" 150
check "B (40m in=12) streams from A's share" $?
coherent
check "… 40m phased over the share: IN1 and IN2 paired, the common noise coherent (|γ|² $(phb '"%.3f" % (b["coherence"] or 0)' 2>/dev/null))" $?
s=$(sj)
is "… A's share: B's two receivers IN1 and IN2 of 40m, pass-through, stamped" '[([(r["band"], r["in"], r["how"]) for r in c["rx"]], c["stamped"]) for c in d["share"]["clients"]]' "$s" "[([('40m', 1, 'pass'), ('40m', 2, 'pass')], True)]"
! grep -qi "reconfigured\|stamps" "$T/b12.log"
check "… no word of another client or of missing stamps in B's log" $?
kill "$BPID"; wait "$BPID" 2>/dev/null; BPID=
sed -e 's/^40m=7045500 in=12$/40m=7045500 ip=ab/' "$T/b12.ini" > "$T/bab.ini"
runb --config "$T/bab.ini" > "$T/bab.log" 2>&1 &
BPID=$!
waitlog "$T/bab.log" "radio: streaming .{1,3} .*127\.0\.0\.1" 150
grep -Eq "127\.0\.0\.1 is a shared IQ .{1,3} one address: 40m takes IP B's receivers from it beside IP A's" "$T/bab.log"
check "B (40m ip=ab): IP B's receiver taken from the share's one address, beside IP A's" $?
coherent
check "… 40m phased: A and B paired over the share, coherent (|γ|² $(phb '"%.3f" % (b["coherence"] or 0)' 2>/dev/null))" $?
s=$(sj)
is "… A's share: one client, IN1 and IN2 of 40m, stamped" '[([(r["band"], r["in"]) for r in c["rx"]], c["stamped"]) for c in d["share"]["clients"]]' "$s" "[([('40m', 1), ('40m', 2)], True)]"
! grep -q "IP B streaming" "$T/bab.log"
check "… no IP B of its own looked for" $?
kill "$BPID"; wait "$BPID" 2>/dev/null; BPID=
# IP A full and [rp] b_host naming the share again: 40m's IN2 finds no room,
# and no second stream is taken for it — its epochs and indexes would be
# another clock's, the pairer would line up samples that are not simultaneous
sed -e 's/^40m=7045500 ip=ab$/40m=7045500 ip=ab cw\n160m=1840000 none\n80m=3550000 none\n30m=10120000 none\n20m=14045500 none\n17m=18090000 none\n15m=21050000 none\n12m=24910000 none/' \
    -e 's/^\[bands\]$/[rp]\nb_host=127.0.0.1\n[bands]/' "$T/bab.ini" > "$T/bfull.ini"
runb --config "$T/bfull.ini" > "$T/bfull.log" 2>&1 &
BPID=$!
waitlog "$T/bfull.log" "radio: streaming .{1,3} .*127\.0\.0\.1" 150
grep -Eq "is a shared IQ .{1,3} one address, and 40m finds no room beside IP A's receivers \(8 of 8\): no IQ for it" "$T/bfull.log"
check "B (40m ip=ab, IP A full): its IN2 finds no room beside IP A's receivers, said" $?
waitlog "$T/bfull.log" "IP B none: a shared IQ is one stream .{1,3} no room beside IP A's, never \[rp\] b_host" 50
check "… IP B never taken from [rp] b_host beside the share" $?
ok=1
for _ in $(seq 60); do
  [[ $(phb 'b is not None and b["b_missing"]' 2>/dev/null) == True ]] && { ok=0; break; }
  sleep 0.25
done
check "… 40m on IN1 alone" $ok
sleep 4
s=$(sj)
is "… A's share: B one client of 8 receivers, no second stream" '[c["nrx"] for c in d["share"]["clients"]]' "$s" "[8]"
kill "$BPID"; wait "$BPID" 2>/dev/null; BPID=

# ---- a raw program over A's restart --------------------------------------------
"$PT" --client 127.0.0.1:$SP 16 0 14045500 > "$T/cli.out" 2>&1 &
CPID=$!
sleep 3
s=$(sj)
is "a raw program (layout and start once): pass-through, no sign of life it gives" '[(c["ionospotter"], c["alive"], [r["how"] for r in c["rx"]]) for c in d["share"]["clients"]]' "$s" "[(False, 'none', ['pass'])]"
u0=$(py 'd["started_us"]' "$s")
code=$(curl -s -b "$T/jar" -o "$T/r.json" -w '%{http_code}' -H "Origin: $U" --data-urlencode 'share.clients=5' "$U/api/config")
[[ $code == 200 ]] && grep -q '"restart":true' "$T/r.json"
check "A's settings saved from the page (200, restart)" $?
ok=1
for _ in $(seq 60); do
  sleep 0.25
  s=$(sj 2>/dev/null) || continue
  u=$(py 'd["started_us"]' "$s" 2>/dev/null) || continue
  [[ -n $u && $u != "$u0" ]] && { ok=0; break; }
done
check "A restarted itself (exec)" $ok
waitlog "$T/a.log" "share: 127\.0\.0\.1:[0-9]+ streams on after a restart" 100
check "… its share took the raw program back from its file" $?
for _ in $(seq 50); do curl -s -c "$T/jar" -b "$T/jar" -H "Origin: $U" -d 'action=login&password=gate-secret' -o /dev/null "$U/api/manager" && break; sleep 0.2; done
s=$(sj)
is "… status.json: resumed after a restart" '[(c["resumed"], c["alive"]) for c in d["share"]["clients"]]' "$s" "[(True, 'none')]"
old_key=$(py 'd["share"]["clients"][0]["addr"] if d["share"]["clients"] else ""' "$s")
wait "$CPID"; CPID=
r=$(cat "$T/cli.out")
python3 - "$r" <<'PY'
import sys
d = dict(kv.split("=") for kv in sys.argv[1].split())
v = {k: float(x) for k, x in d.items()}
ok = v["bad"] == 0 and v["seq_back"] == 0 and v["first_data"] > 0 and v["longest_gap_ms"] < 8000 \
     and abs(v["last3"] - 3 * v["pps"]) <= 0.03 * 3 * v["pps"]
sys.exit(0 if ok else 1)
PY
check "the raw program streamed on over the restart: the last 3 s at the pace, the seq never back ($r)" $?

# ---- the manager's Stop ---------------------------------------------------------
# (the program before: its port closed, it goes by port-unreachable in 2 s —
# and only it, the new one from the same address streams on)
"$PT" --client 127.0.0.1:$SP 10 0 14045500 > "$T/cli2.out" 2>&1 &
CPID=$!
key=
for _ in $(seq 40); do
  sleep 0.25
  s=$(sj)
  [[ $(py 'len(d["share"]["clients"])' "$s") == 1 ]] || continue
  key=$(py 'd["share"]["clients"][0]["addr"]' "$s")
  [[ $key != "$old_key" ]] && break
  key=
done
sleep 0.5
s=$(sj)
[[ -n $key ]] && [[ $(py '[c["addr"] for c in d["share"]["clients"]]' "$s") == "['$key']" ]]
check "the program before gone by port-unreachable, the new one from the same address still streaming" $?
c1=$(curl -s -o /dev/null -w '%{http_code}' -H "Origin: $U" -d "stop=$key" "$U/api/share")
c2=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Origin: $U" -d "stop=$key" "$U/api/share")
c3=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Origin: $U" -d "stop=$key" "$U/api/share")
sleep 0.5
s=$(sj)
[[ -n $key && $c1 == 40[13] && $c2 == 200 && $c3 == 404 ]] && [[ $(py 'len(d["share"]["clients"])' "$s") == 0 ]]
check "the manager's Stop: not without the manager ($c1), the stream ended ($c2), once more: no such program ($c3)" $?
wait "$CPID"; CPID=
grep -q " last3=0 " "$T/cli2.out"
check "… the program got nothing after it ($(cat "$T/cli2.out"))" $?

kill "$PID"; wait "$PID" 2>/dev/null; PID=
if [[ $fails != 0 ]]; then
  echo "--- A's log (tail)"; tail -n 40 "$T/a.log"
  for f in b b12 bab bfull; do echo "--- $f's log (tail)"; tail -n 20 "$T/$f.log" 2>/dev/null; done
  echo "--- probe"; cat "$T/probe.log"
fi
echo
if [[ $fails == 0 ]]; then echo PASS; else echo "FAIL ($fails)"; exit 1; fi
