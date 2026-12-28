#!/usr/bin/env bash
# The agent's log and the kernel's, sent to the PC (ionospotter-rp.c "the
# log, kept and sent to the PC"): `ctl log` names a listener — every line
# kept comes, then each new one at once; from a SEQ of the same run only what
# follows, of another run all; a wrong token or port is refused; the kernel's
# records from a stand-in (--kmsg) with their level, their details left out,
# a flood cut; more lines than are kept: the oldest go, the header says so;
# the server's loop standing (ctl sim-stand) is told with every thread's
# place, before a watchdog of 30 s would restart the board; and the
# simulations read no kernel log of this machine.
#
#   rp-log.sh <ionospotter-rp-host>
#
# Four parts, each with an agent and listeners of its own, at the same time:
# they mostly wait.
#
# Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-rp-log.XXXXXX") || exit 1
cleanup() {
  local f
  for f in "$T"/*/pid; do [[ -s $f ]] && kill -9 "$(cat "$f")" 2>/dev/null; done
  rm -rf "$T"
}
trap cleanup EXIT
P=$(gate_ports 12) || exit 1

cat > "$T/part.py" <<'PY'
import json, socket, subprocess, sys, time

ag, T, port, part = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
fails = 0

def check(what, ok, more=""):
    global fails
    print(("  ok   " if ok else "  FAIL ") + what + ("" if ok or not more else f" — {more}"), flush=True)
    fails += not ok

def ctl(*a):
    r = subprocess.run([ag, "ctl", "--ctl", f"{T}/ctl.sock", *a], capture_output=True, text=True)
    return r.stdout.strip()

def start(*more):
    p = subprocess.Popen([ag, "serve", "--sim", "--bind", f"127.0.0.9:{port}", "--ctl", f"{T}/ctl.sock", *more],
                         stdout=subprocess.DEVNULL, stderr=open(f"{T}/agent.log", "w"))
    open(f"{T}/pid", "w").write(str(p.pid))
    for _ in range(100):
        if ctl("version"): break
        time.sleep(0.05)
    return p

def stop(p):
    p.terminate(); p.wait(); open(f"{T}/pid", "w").close()

class Listener:
    def __init__(self, port, token):
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.bind(("127.0.0.1", port))
        self.port, self.token, self.lines, self.heads = port, token, {}, []
    def ask(self, run="0", seq=0):
        return ctl("log", "127.0.0.1", str(self.port), self.token, run, str(seq))
    def hear(self, secs, until=None):
        """the lines that come within secs, or until one has that text"""
        new, end = [], time.time() + secs
        while time.time() < end:
            self.s.settimeout(max(0.01, end - time.time()))
            try: d = self.s.recv(4096).decode()
            except socket.timeout: break
            head, *rows = d.rstrip("\n").split("\n")
            self.heads.append(head.split(" "))
            for r in rows:
                q, ms, src, text = r.split(" ", 3)
                new.append((int(q), int(ms), src, text)); self.lines[int(q)] = (src, text)
            if until and any(until in x[3] for x in new): break
        return new

TOK = "0123456789abcdef" * 2
kmsg = f"{T}/kmsg"
kseq = 0
def kernel(text, pri=6):
    global kseq
    kseq += 1
    with open(kmsg, "a") as f: f.write(f"{pri},{kseq},{int(time.monotonic() * 1e6)},-;{text}\n SUBSYSTEM=x\n")

def lines_part():
    kernel("Booting Linux on physical CPU 0x0")
    kernel("macb e000b000.ethernet eth0: link up (1000/Full)", 3)
    p = start("--kmsg", kmsg)
    st = json.loads(ctl("status"))
    check("status: the log's run and lines, nobody listens",
          st["log"]["lines"] >= 1 and st["log"]["listeners"] == 0 and len(st["log"]["run"]) == 8, st.get("log"))
    L = Listener(port + 1, TOK)
    check("ctl log: ok", L.ask() == "ok")
    got = L.hear(0.7)
    seqs = [x[0] for x in got]
    check("every line kept comes, from 1 on, in order", bool(seqs) and seqs == list(range(1, len(seqs) + 1)), seqs)
    check("the agent's own start among them", any(x[2] == "a" and "orphan stop after" in x[3] for x in got), got)
    check("the kernel's, with their level", ("k6", "Booting Linux on physical CPU 0x0") in [x[2:] for x in got] and
          any(x[2] == "k3" and "link up" in x[3] for x in got), got)
    check("a record's details are left out", not any("SUBSYSTEM" in x[3] for x in got))
    h = L.heads[-1]
    check("the header: SKRL1, the token, the run, the uptime, the oldest line kept",
          h[0] == "SKRL1" and h[1] == TOK and h[2] == st["log"]["run"] and
          abs(int(h[3]) - time.monotonic() * 1000) < 5000 and h[4] == "1", h)
    check("status: one listens, and it is no line of its own",
          json.loads(ctl("status"))["log"]["listeners"] == 1 and L.hear(0.3) == [])
    ctl("sel", "a", "0x02")
    got = L.hear(1.0, "inputs 0x02")
    check("a new line comes by itself, alone", len(got) == 1 and "inputs 0x02" in got[0][3], got)
    last, run = max(L.lines), h[2]
    L.ask(run, last)
    check("asked again from the last line: nothing twice", L.hear(0.4) == [])
    L.ask(run, last - 2)
    check("from two lines back: those two", [x[0] for x in L.hear(0.4)] == [last - 1, last])
    L.ask("deadbeef", last)
    check("a seq of another run: everything from 1", [x[0] for x in L.hear(0.4)] == list(range(1, last + 1)))
    for bad in (("127.0.0.1", "0", TOK), ("127.0.0.1", "70000", TOK), ("pc", str(port + 1), TOK),
                ("127.0.0.1", str(port + 1), "short"), ("127.0.0.1", str(port + 1), "Z" * 32)):
        check(f"refused: {' '.join(bad)[:40]}", ctl("log", *bad, "0", "0").startswith("error"))
    M = Listener(port + 2, "f" * 32)
    M.ask()
    kernel("a line for both")
    check("a second listener: both get the line", L.hear(1.5, "for both") != [] and M.hear(1.5, "for both") != [])
    stop(p)
    for x in (L, M): x.s.close()
    p = start()
    N = Listener(port + 1, "a" * 32)
    N.ask(run, 5)
    got = N.hear(0.7)
    check("the agent started again: another run, all its lines",
          bool(got) and got[0][0] == 1 and N.heads[-1][2] != run, N.heads[-1:])
    check("a simulation without --kmsg reads no kernel's log", not any(x[2].startswith("k") for x in got) and
          not any("kernel's messages" in x[3] for x in got), got)
    stop(p)

def stand_part():
    p = start()
    L = Listener(port + 1, TOK)
    L.ask()
    L.hear(0.5)
    t0 = time.time()
    ctl("sim-stand", "5")
    got = L.hear(5, "threads:")
    check("the server's loop standing: told within 5 s, with the threads",
          any("has stood for 3 s" in x[3] for x in got) and time.time() - t0 < 5, got)
    got += L.hear(0.3)
    th = " ".join(x[3] for x in got if x[3].startswith("threads:"))
    check("… each by its name", "server-A" in th and "log-send" in th and "stand" in th, th)
    got = L.hear(5, "goes on after")
    check("… and that it goes on", any("the server's loop goes on after" in x[3] for x in got), got)
    stop(p)

def flood_part():
    kernel("Booting")
    p = start("--kmsg", kmsg, "--kmsg-window", "1000")
    L = Listener(port + 1, TOK)
    L.ask()
    L.hear(1.3)                                  # the first window over: it takes the whole boot
    with open(kmsg, "a") as f:
        for i in range(700): f.write(f"4,{100 + i},1,-;flood {i}\n")
    L.hear(1.5)
    kernel("after the flood")
    got = L.hear(2, "after the flood")
    n = sum(1 for x in L.lines.values() if x[1].startswith("flood"))
    check(f"a flood of the kernel's: cut ({n} of 700), how many said",
          0 < n <= 200 and any("came too fast, not kept" in x[1] for x in L.lines.values()), n)
    check("… and the next line comes", any(x[3] == "after the flood" for x in got), got)
    stop(p)

def full_part():
    p = start()
    for i in range(600): ctl("sel", "a", hex(i % 256))
    top = json.loads(ctl("status"))["log"]["lines"]
    L = Listener(port + 1, TOK)
    L.ask()
    L.hear(0.7)
    check("more than are kept: the last 512, the header names the oldest",
          sorted(L.lines) == list(range(top - 511, top + 1)) and {h[4] for h in L.heads} == {str(top - 511)},
          (min(L.lines), max(L.lines), len(L.lines), top))
    stop(p)

{"lines": lines_part, "stand": stand_part, "flood": flood_part, "full": full_part}[part]()
sys.exit(1 if fails else 0)
PY

parts=(lines stand flood full)
pids=()
for i in "${!parts[@]}"; do
  d=$T/${parts[$i]}
  mkdir "$d"
  python3 -I "$T/part.py" "$1" "$d" $((P + 3 * i)) "${parts[$i]}" > "$d/out" 2>&1 &
  pids+=($!)
done
bad=0
for i in "${!parts[@]}"; do
  wait "${pids[$i]}" || bad=$((bad + 1))
  echo "${parts[$i]}:"
  cat "$T/${parts[$i]}/out"
done
[[ $bad == 0 ]] && echo "rp-log: all passed" || { echo "rp-log: $bad of ${#parts[@]} parts FAILED"; exit 1; }
