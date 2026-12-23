#!/usr/bin/env python3
# gate_ports.py — N consecutive ports for a gate, free and held for it
# (tests/ports.sh's gate_ports; src/test_ports.h is the same for a C gate).
#
#   gate_ports.py N PID      prints the first port; holds the N until PID ends
#
# Free: nothing bound on any of them, TCP or UDP, IPv4 or IPv6 (a bind to
# the wildcard would fail on 127.0.0.8:P too). Below the kernel's ephemeral
# range (ip_local_port_range, 32768 on Linux): a client's connection — a curl
# of another gate — never takes one. Held: an abstract unix socket a port,
# "\0ionospotter-gate-port-P", which only one process can bind: two gates
# picking at once never get the same port, even before either has bound it.
# The holder is a child that lives until PID (the gate's shell) ends; the
# kernel drops the names with it — nothing on the disk.
#
# Why (2026-12-23, Dan: "napiš funkci pro volné porty a převeď gaty"): the
# gates took RANDOM bases in overlapping ranges from 20000 to 50000, half of
# them in the ephemeral range, and never looked whether a port was free —
# v0.18.4's CI lost hub-join to a web port another gate held.
#
#   GATE_PORTS_RANGE=LO-HI   the first ports to pick from (the gate-ports gate)
#   GATE_PORTS_NS=NAME       a namespace of names of its own (the same)
#
# Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
import os
import random
import select
import socket
import sys
import time

os.closerange(3, 4096)                    # nothing of the gate's (a socket it closes later)

NS = b"ionospotter-gate-port-" + (os.environ.get("GATE_PORTS_NS", "").encode() + b"-" if os.environ.get("GATE_PORTS_NS") else b"")
FIRST = 20000                             # below: well-known and the programs' own ports


def window(n):
    """the first ports to try, [lo, hi]"""
    r = os.environ.get("GATE_PORTS_RANGE")
    if r:
        lo, hi = (int(x) for x in r.split("-"))
        return lo, hi - n + 1
    try:
        with open("/proc/sys/net/ipv4/ip_local_port_range") as f:
            elo, ehi = (int(x) for x in f.read().split())
    except (OSError, ValueError):
        elo, ehi = 32768, 60999
    if elo - FIRST >= n + 1000:
        return FIRST, elo - n
    if 65535 - ehi >= n + 1000:
        return ehi + 1, 65536 - n
    return FIRST, 30000


def reserve(b, n):
    held = []
    for p in range(b, b + n):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            s.bind(b"\0" + NS + str(p).encode())
        except OSError:
            s.close()
            for h in held:
                h.close()
            return None
        held.append(s)
    return held


def free(p):
    for fam, addr in ((socket.AF_INET, "0.0.0.0"), (socket.AF_INET6, "::")):
        for typ in (socket.SOCK_STREAM, socket.SOCK_DGRAM):
            try:
                s = socket.socket(fam, typ)
            except OSError:               # no IPv6 here: nothing to clash with
                continue
            try:
                if fam == socket.AF_INET6:
                    s.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
                s.bind((addr, p))
            except OSError:
                return False
            finally:
                s.close()
    return True


def main():
    n, pid = int(sys.argv[1]), int(sys.argv[2])
    if n < 1 or n > 1000:
        sys.exit("gate_ports: 1 … 1000 ports")
    lo, hi = window(n)
    if hi < lo:
        sys.exit("gate_ports: no room for %d ports" % n)
    count = hi - lo + 1
    for b in random.sample(range(lo, hi + 1), min(count, 500)):
        held = reserve(b, n)
        if held is None:
            continue
        if all(free(p) for p in range(b, b + n)):
            break
        for h in held:
            h.close()
    else:
        sys.exit("gate_ports: no %d free ports from %d to %d" % (n, lo, hi + n - 1))
    if os.fork():
        print(b, flush=True)
        os._exit(0)
    # the holder: no pipe of the gate's kept open (its $( ) and meson wait for them)
    nul = os.open(os.devnull, os.O_RDWR)
    for fd in (0, 1, 2):
        os.dup2(nul, fd)
    until = time.monotonic() + 6 * 3600   # a reused PID cannot keep them for ever
    try:
        pfd = os.pidfd_open(pid)
    except (AttributeError, OSError):
        pfd = None
    while time.monotonic() < until:
        if pfd is not None:
            if select.select([pfd], [], [], 60)[0]:
                break
            continue
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            break
        except PermissionError:
            pass
        time.sleep(0.5)
    os._exit(0)


main()
