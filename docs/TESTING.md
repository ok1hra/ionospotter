# The gates — `meson test`

Every milestone and feature has an offline gate: a test that runs without a
radio, a network or the live station. This file is how the gates are built
and what they must not do. The golden gate's own rules are in CLAUDE.md
("Ground rules") and `tests/golden/README.md`.

## What runs where

`meson test -C builddir` runs every gate `meson.build` registers (`test(`);
the count changes with every feature, so it is not written down here. Some
exist only where their tools are:

- **gfortran** (meson's `ft8_enabled`): `ft8d`, `ft8`, `osd-c`,
  `osd-c-k77`, `jtty` (and `jtty-browser`, which needs node too).
- **node**: `cw-palette-net`, `rtty-palette-net`, `rtty-merge`, `neteq-js`,
  `link-js`, `jtty-browser`, `ohf-js`, `ohfd-js`, `ohf-browser`, `fastrx`,
  `rx-dsp`, `wf-listen`, `server-page`, `map-crowd`, `design-lint` (the page's look
  itself needs a Chromium and is no gate: `tools/design/check.mjs`,
  DESIGN.md).
- **C++20 and the Boost headers** (`js8_enabled`): `js8`.
- **numpy**: `fpga-chain125`.
- **Inputs outside git** skip, not fail: DeepCW without its model, `golden`
  without `/var/tmp/skimmer-iq/golden` (`tests/golden/README.md`),
  `ohf-ref`, `ohf-ref-tx` and `ohf-ref-noisy` without libohf
  (`tools/fetch-libohf.sh`).

`headless-mock` runs the whole `ionospotter` on `[radio] type=mock` (no
radio): the page, its restart, the telnet feed, a stand-in MQTT broker.

On the live station's machine (hra3) a full build and gate run competes
with the service: `ninja -j4`, gates `-j1`, and look at the service's
`pipe_drop` afterwards.

## A check's result, before its words

`check "… ($(grep …))" $?` tells what the command inside the words gave, not
the one that was checked: the shell runs it first and only then reads `$?`.
Such a check cannot fail, or fails for nothing (2026-12-28: one failed for
nothing in `headless-mock`, six more found in four gates). With a `$(…)` in
the words: `res=$?` first, then `check "…" $res`.

## A gate leaves nothing in /tmp

Dan, 2026-12-16: "oprav úklid dočasných adresářů v gatech" — hra3's `/tmp`
is a 15-GB tmpfs and the gates had left 126 MB in it.

- A C gate takes its directory from `skim_test_tmpdir` (`src/test_tmp.h`):
  removed whole at exit, passed or failed (gate `test-tmp`).
- A node gate takes it from `tests/test-tmp.js`, removed on `"exit"` —
  never a `finally` around `process.exit()` (it does not run).
- A shell gate has `trap … EXIT`. It ends every job still running, waits
  for them, and only then removes the directory (`cleanup` in
  `headless-mock.sh`, over `jobs -pr`, not a list of pids to keep in step).
  A `headless-mock` cut short once left its v4 instance running with its
  config already gone: it wrote the default one (a Red Pitaya,
  `host=auto`), waited 14 hours and took the live station's board when
  that restarted (2026-12-28).
- `SKIM_TEST_KEEP=1` keeps them and says where, to look at a failure.

A full run with its own `TMPDIR` must leave that directory empty.

## A gate's ports come from `gate_ports`

Dan, 2026-12-23: "napiš funkci pro volné porty a převeď gaty". A shell gate
calls `tests/ports.sh` (which runs `tests/gate_ports.py`), a C gate
`skim_test_ports` (`src/test_ports.h`); gate `gate-ports`.

It gives N consecutive ports that nothing has bound (TCP and UDP, IPv4 and
IPv6), from 20000 up, below the kernel's ephemeral range. Each is held by
an abstract unix socket `\0ionospotter-gate-port-P` until the gate's shell
ends (its holder watches the PID) or the C process exits — so two gates
running in parallel never get the same port, and nothing is left on the
disk.

One call a gate, the other ports as offsets from it. Never a `RANDOM` base
and never a port bound to 0 and let go: v0.18.4's CI lost `hub-join` to a
web port another gate held; 11 gates had `RANDOM` bases in overlapping
ranges up to 50000, half of them in the ephemeral range.

## Stand-ins for the outside world

A gate never reaches the internet. Tests that start the product point
`SKIM_EXTCMP_RBN`, `SKIM_PATT3CH_URL` and `SKIM_NCDXF_URL` at 127.0.0.1:9; the other
services have their own stand-in variables (`SKIM_NDT7_LOCATE`,
`SKIM_PPM_RBN_HOST`, `pskreporter=host:port`, a `file://` update mirror,
a Python MQTT broker in `headless-mock`). A new outside service gets one
too. Nor does it reach the LAN's Red Pitaya: `headless-mock` keeps
`SKIM_HPSDR_DISCOVER` at 127.0.0.1:9 wherever no stand-in board is up.
