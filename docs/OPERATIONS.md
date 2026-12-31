# Running it: the service, updates, restarts and the guards

How `ionospotter` behaves as a long-running program on someone's PC: what
its exit codes promise a supervisor, how it restarts and updates itself
without dropping its telnet clients, what it does while the receiver is
away, the rules the build keeps (the GLib floor, GIO's types before any
thread), and the parts that change what decodes on their own — the CPU's
turbo, the thermal guard, adaptive RTTY — and the connection test that sets
how many may watch. The user's side of the same is in README.md ("As a
service", "Updates", "When IonoSpotter turns a mode off", "The station's
PTT"); the web page's rules are in [WEB-SECURITY.md](WEB-SECURITY.md).

## Exit codes and the service contract

The exit codes are the contract with whatever runs the program
(`src/headless_main.c`, `EXIT_*`):

| Exit | Meaning |
|---|---|
| 0 | stopped (SIGTERM, Ctrl+C) |
| 2 | the config is wrong (`EXIT_CONFIG`; also a bad `--db-*` argument) |
| 3 | no radio ever (`EXIT_NO_RADIO`: a source's `gave_up`) — no source sets it now; a busy, silent or lost radio is retried in the process ("The receiver offline" below) |
| 75 | restart, only for a supervisor that sets `SKIM_SUPERVISED=1` |

`--install-service` (`src/headless/service.c`) writes the systemd user unit
on them: `Restart=on-failure`, `RestartSec=60` (a crash and exit 3 start
again after a minute), `RestartPreventExitStatus=2` (a wrong config stays
down until it is fixed), `RestartForceExitStatus=75`,
`StartLimitIntervalSec=0` (a radio that is off for hours never exhausts
systemd's start limit), `TimeoutStopSec=20`, and `KillMode=process`: the
SIGTERM goes to IonoSpotter alone — an AppImage's FUSE server in the same
cgroup unmounts on its own SIGTERM, and IonoSpotter, still exiting from that
mount, died of SIGBUS; the server goes by itself once IonoSpotter is gone,
the decoder helpers die with it. The unit reads `headless.env`
(`EnvironmentFile=-`, the `SKIM_*` variables, all commented out). The same
run offers the two root settings it needs once: `net.core.rmem_max`
(`rmem_offer`) and the CPU's switches (`cpu_offer`, below).

A restart the program decides itself — Save on the page, an update —
(`restart_soon`: `EXIT_RESTART`) never goes through the supervisor unless
`SKIM_SUPERVISED=1` says one wants it: main tears everything down and execs
itself in place (`execv("/proc/self/exe")`, or the new AppImage after an
update), so under systemd it does not wait out `RestartSec`, and the PID
stays (which is what lets the telnet sockets go on, below).

## The receiver offline

(Dan, 2026-12-01.) A busy or silent Red Pitaya, or a stream lost later, no
longer ends the process with exit 3: `source_hpsdr_p1.c` searches again
every `RADIO_RETRY_S` (60 s), and the process and its page stay up.
status.json `offline` = `{why, since}` while it does not stream (null while
it does); `why` is `busy` (another client streams from it — never taken
away from it), `silent` (no answer), `lost` (our stream broke — searched
again first), `search` (the start's search), `hub` (a worker whose hub sends
nothing). analysis.db keeps it as events `offline` (on, why / off). A helper
that may join a hub does so from a `busy`, `silent` or `search` source
([HUB.md](HUB.md), "Helpers that join by themselves").

The page (`offlineShow`, `OFFLINE_WHY` in app.js) puts a card over the
page's picture (the uploaded banner, else the block diagram): the logo,
"The receiver is offline", the reason by `why`, an apology, since when, and
the manager's own words (`[page] offline_text`, kept in the browser as
`skofftxt` for when the whole spotter is down). Three polls (6 s) without an
answer, and no restart the page asked for, show it as `down` — IonoSpotter
itself does not answer. A start's first search (`search`, under 20 s) shows
nothing; "show the page anyway" hides it until the receiver is back; it
never covers Settings, where the receiver is put right (an unconfigured
spotter is offline by nature).

## Updates

The managed board follows: an agent older than the one the new version
carries is updated by itself after the restart (`[rp] auto_update`,
REDPITAYA.md "The agent follows IonoSpotter"). A version swapped back out
leaves the newer agent on the board: the older IonoSpotter runs with it.

(`[update]`, `src/headless/update.c`, `update.h`; 2026-11-22 at Dan's
request.) `mode` auto (default) | notify | off, `hour_utc` 3. Once a day
(the last check's time is kept: a restart sends no extra request; a failed
check again after an hour, 4 times, then the next day) the GitHub API's
latest release of `ok1hra/ionospotter` — drafts and prereleases are never
"latest". A newer one, in auto:

1. is downloaded beside the running AppImage (`$APPIMAGE`), streamed to
   disk, its size and the sha256 GitHub publishes for the asset checked — a
   release without that digest is refused;
2. must carry `<asset>.minisig`, signed with a key built into this program
   (`src/headless/minisign.c`, keys in `src/headless/release_keys.h`), whose
   trusted comment names the asset — one signature cannot be shown again
   under another version's name; checked **before the file is ever run**
   (the audit of 2026-12-03: the digest alone let whoever could publish a
   release run anything on every IonoSpotter — WEB-SECURITY.md);
3. is run once as a preflight: `--version` must name the release and
   `--check-config --config <this config>` must pass (60 s each);
4. at `hour_utc` (Install now: at once) is renamed over the running file —
   never a moment without one —, the old file kept as `<file>.prev`, and
   the program restarts into it.

Every failure before the swap leaves the running version and its file as
they were. After it, a version that crashes 3 times (`SKIM_HD_UPDATE_CRASHES`)
before it ran 15 min (`SKIM_HD_UPDATE_ACCEPT_S`) is swapped back out and not
tried again — the next release is; that needs something that starts it again
after a crash (the unit, a supervisor). Only a release AppImage in a
writable directory updates itself: a development build (`-Dbuild_suffix`,
which `packaging/appimage/build.sh` sets to `-g<commit>` — `-dirty` added
for uncommitted edits — unless HEAD is exactly a tag and the tree clean; any
build without `-Drelease_build=true` that is given none says `-dev`) or a
binary from a build tree only reports. The asset's exact name
and the release's flags are the release's rules (README "Making a release").

Two rules the code keeps:

- **The download is opened close-on-exec** (`g_fopen(part, "wbe")`): a
  decoder helper started while it downloaded (ft8d, wsprd, jttyd, ohfd …)
  inherited the write descriptor and kept it, and running the file then
  failed "Text file busy" (0.15.4, three times in a row).
- **`skim_hd_update_exec` marks every fd close-on-exec** before it execs the
  new file, so the old AppImage's FUSE mount goes with the old process;
  only the telnet sockets go on (`skim_handoff_export`, next section).
  `APPDIR` is unset.

`GET`/`POST /api/update` are the manager's (check, install, back to the
kept version). A hub's workers follow its version (`[update] follow_hub`,
`skim_hd_updater_follow`): [HUB.md](HUB.md), "The same version". The
IonoSpotter Panorama updates itself the same way ([SERVER.md](SERVER.md)).
Gates `update` (a `file://` mirror via `SKIM_UPDATE_URL`, a fake AppImage:
digest, signature, size, preflight, the hour, a crash loop rolled back, the
rollback asked for) and `minisign`.

## Telnet connections over an exec

(Dan, 2026-12-11: "upgradovat aplikaci tak, aby se nerozpadla telnet
připojení? týká se i serveru"; `src/engine/handoff.c`, `handoff.h`.) An
update and a restart from the page exec the program in place. Without more,
every telnet client — a logger, a cluster node, the RBN Aggregator — lost
its connection, and many never come back on their own. Now:

- The process is **armed** (`skim_handoff_arm`) when it will exec itself
  after its teardown: ionospotter on `EXIT_RESTART` without
  `SKIM_SUPERVISED`, the server when its updater swapped the file
  (`exec_new`). A feed freed while armed — every `SkimRbnFeed` (the telnet
  feed, the RBN Aggregator's port) and the server's telnet port — gives a
  dup of its listener and of each client's socket with its login (keys
  `telnet:<port>`, `srvtelnet:<addr>:<port>`, the port actually bound — a
  port asked as 0 is never taken back).
- **`skim_handoff_export`**, right before `execv` (in `skim_hd_update_exec`
  and before the `/proc/self/exe` exec), clears their close-on-exec and
  names them in `IONOSPOTTER_HANDOFF`. Async-unsafe: on the thread that
  execs, the others quiet.
- The new process, **`skim_handoff_init` first in main**, takes them back by
  key: the listener answers on the same port (a connection made meanwhile
  waits in its queue), every client stays logged in, sees no greeting, and
  one at the prompt stays at it. `skim_handoff_close_rest` shuts down what
  nobody took (a port changed or switched off).
- **A socket is `shutdown()` before it is closed** (`skim_handoff_shutdown`):
  the AppImage runtime keeps a copy of every inherited fd (FUSE: its
  server; extract-and-run: the process that waits for the program — both
  seen in /proc, 2026-12-11), and a plain close() then sends no FIN.

Spots of the restart's seconds (and lines a delay held) are lost. A crash,
a restart by systemd or a supervisor (exit 75) and a reboot still drop the
connections — nothing execs there. Gates `telnet-handoff` (two phases across
an exec, a holder process with copies), `headless-mock` (a client through
the page's restart).

## A port under 1024

`[ntp]`'s 123 is the only one the program ever wants. It runs without: the
reason stands on the page with the command that gives the right, and it is
tried every minute. A system unit takes
`CAP_NET_BIND_SERVICE` in both `CapabilityBoundingSet=` and
`AmbientCapabilities=`; the user unit `--install-service` writes must not have
them (a user's systemd cannot give rights, the unit would not start), there it
is the sysctl `net.ipv4.ip_unprivileged_port_start`. → NTP.md ("Port 123").

## Building: the GLib floor and the AppImage's libraries

**GLib 2.74 is the floor** — Debian 12, the AppImage's base. `meson.build`
sets `GLIB_VERSION_MIN_REQUIRED` and `GLIB_VERSION_MAX_ALLOWED` to 2.74 with
`-Werror=deprecated-declarations`: newer API is a compile error, not a crash
on the target. `meson test` does not relink every binary (a program a gate's
script runs without naming it is not rebuilt): run `ninja -C builddir`
first.

**What the AppImage takes from the system** (since 0.11, the audit of
2026-12-03; `SYSTEM_LIBS` in `packaging/appimage/inside.sh`): GLib/GIO,
libsoup 3, libcurl, OpenSSL, SQLite, zlib and everything they bring are the
system's — their security fixes come with the system's updates.
`packaging/install.sh` installs them (also glib-networking, for the https
port); `packaging/appimage/AppRun` names what is missing and exits 127
instead of the loader's bare error. Bundled stay those the system may lack
or has under another soname: FFTW, libgfortran/quadmath, ONNX Runtime and
libwebsockets (soname 17 on Debian 12, 19 on 13; the TCI client's — it
takes the system's libssl.so.3).

## GIO's types before any thread

(2026-12-23, Dan: "najdi příčinu zaseknutí"; `src/headless/gio_types.h`,
gate `gio-types`.) **`skim_gio_types_ready()` is the first call of
ionospotter's and the server's main**, and of any new program of ours that
starts threads.

GLib's type system deadlocks two threads that make types at once: one
initialises a class (holding the class-init lock) whose signals or
properties name a type the other is registering at that moment, and the
other, registering it, adds an interface — `g_type_add_interface_static`
wants the class-init lock. It hung a start after a page restart (CI's
appimage job, then 1 start of ~30 in a loop of the `headless-mock` gate
under load): the main thread in `skim_rbn_feed_new`'s
`g_socket_service_new` (GSocketListener's class names `G_TYPE_SOCKET`), the
extractors' comparison's thread in `g_socket_client_connect_to_host` → the
default proxy resolver → GNOME's proxy module → dconf → `g_socket_get_type`
→ `g_type_add_interface_static`. Such a process hangs for good: no page, no
signal handler, and systemd waits for an exit that never comes.

`skim_gio_types_ready()` registers GIO's interfaces and makes the classes
(sockets, addresses, listeners and services, streams, tasks, subprocess,
TLS) on the main thread before any other thread exists; a class once made
is never finalised. A type a thread of ours makes later may still be
registered on that thread — it waits for no class of the main thread any
more. **A new GIO object type made on the main thread while threads run (a
service, a listener, a stream) goes into its list.**

## The station's PTT: how the decoders are held

(S53ZO's pull request #1, merged 2026-12-15 with Dan's changes.) Who may
send `POST /api/ptt` is in [WEB-SECURITY.md](WEB-SECURITY.md) ("The
station's PTT"), how a controller uses it in README ("The station's PTT").
The engine's side:

- The hold is the engine's TX hold of the TCI days
  (`skim_pipeline_set_tx_hold`, pipeline.h): blocks swallowed, every
  decoder's time constants frozen, a bit-level resync ~300 ms after the
  release (`HOLD_GRACE_S`), a 30-s cap (`HOLD_CAP_S`) for a hold never
  released.
- **A block takes the state as it comes in** (`IqBlock.tx`, the PR's): the
  engine thread may be seconds behind. `rx_iq2_cb` sets each pipeline's hold
  before every push, so a decoder started mid-over holds too.
- A hub passes it in the IQ frame's flags (`SKIM_HD_HUB_F_TX`, bit 0,
  hub.h); the worker's `source_hub` calls its `tx_cb` before the block, so
  the controller talks to the hub alone.
- Only CW and RTTY are held — the digital modes and the waterfall are not.
- The pipeline's hold and release lines are `g_debug` (thousands an hour in
  a contest); the first over is logged once a start. status.json `ptt` =
  `{tx, n, last, via: "http"|"hub", holding, of}`; Status → Details
  "station PTT".

Gates `headless-mock`, `hub`, `hub-mock`.

## The CPU's turbo and top frequency

(2026-11-28 at Dan's request: a hot PC decodes as well a little slower, and
its thermal guard then pauses no band for it; `src/headless/cpu_ctl.c`,
Settings → System → CPU, gate `cpu-ctl`.) `[cpu] turbo=on|off`, `max_mhz=`
(0 = the CPU's own top); a key left empty leaves the machine as it is.

Set once at the start (`skim_hd_cpu_apply`), **nothing put back** when it
stops — they are the machine's settings. The turbo is intel_pstate's
`no_turbo`, else cpufreq's `boost` (acpi-cpufreq, amd-pstate); the top
frequency is every cpufreq policy's `scaling_max_freq`, clamped to
`cpuinfo_max_freq` after the turbo is set. A switch the machine lacks is no
error. The files are root's: a one-time
`/etc/tmpfiles.d/ionospotter-cpu.conf` (`z <file> 0664 root <group> -`,
written by the command `skim_hd_cpu_grant_command` gives) lets the user's
group write them at every boot; `/api/config` `cpu` shows the state and that
command, the log warns, `--install-service` offers it. `SKIM_CPU_SYSFS` = the
gate's stand-in for `/sys/devices/system/cpu`.

## The thermal guard

(`[thermal] enabled`, default off; `src/headless/governor.c`, its whole
statement in `governor.h`; gate `governor`. The user's table: README "When
IonoSpotter turns a mode off".)

- **The mean, never the peak.** The hottest CPU sensor, averaged over
  `average_min` (5) minutes — the heat sink's own pace. hra2, 2026-11-20:
  the mean ~78 °C, minute peaks up to 100 °C; a peak guard would pause
  bands all the time.
- `limit_c`: empty = the sensor's critical − 15 °C (85 °C on coretemp),
  80 °C where the sensor gives none (headless_main.c).
- **Hot = over the limit now and for 3 of the last 5 minutes**, counted in a
  window: a dip under the limit does not start the count again. Counted on
  end, a mean that hovered at the limit, mostly over it, held one band off
  for 70 min and never paused the next (2026-11-20).
- It pauses the band **decoded here** (not a worker's) with the fewest spots
  a minute — CW and RTTY, over the minutes of the last 30 it decoded —, 10
  minutes later the next if still hot. **One band always stays.**
- The drop each pause brought (measured 10 min after it) is its
  hysteresis: a band comes back last-in first-out once the mean has held at
  or under limit − max(its drop, 5 °C) − `restore_margin_c` (3) for 20
  minutes, at most one every 20 minutes — the reserve must exceed what the
  band itself costs, or it heats the CPU straight back over the limit. The
  FPGA's guard (`[thermal] fpga_limit_c`, [FPGA.md](FPGA.md)) runs the same
  code with a 1 °C floor (`SKIM_GOV_FPGA_MIN_DROP_C`) and its own margin; the
  two guards never pick a band the other has off.

**The rotation** (2026-11-22 at Dan's request; `probe_every_min` 30, 0 =
off, `probe_min` 5): a paused band has no spots, so on a machine hot all
day it could never show that its band opened and stayed off. A band paused
that long (since its pause or its last test) is on for 5 min in place of
the band decoding now with the fewest spots a minute (the same CPU); it
stays if it spotted more a minute than that band did and 2 spots at least
(the two change places, the pause keeping its drop and its place in the
order of return), else each goes back. One test at a time, the band waiting
longest first; pausing and bringing back wait meanwhile. Five minutes
because an open band spots in its first minute (hra2 2026-11-22 after a
restart: 80 m and 40 m 10+ in it). The Status table's status column says
"thermal test till HH:MM · N spots" (status.json `thermal.probe`).

## Adaptive RTTY

(`[decode] rtty_adaptive`, default off; `rtty_adaptive_minutes` 2,
`rtty_adaptive_spots` 100; `governor.c`, gate `governor`.) The RTTY decoders
cost CPU on every band all the time and copy little outside a contest. With
it on they run only while one does: a test at each full UTC hour and at the
start — the RTTY decoders on for `rtty_adaptive_minutes` whole minutes; more
than `rtty_adaptive_spots` RTTY spots on all bands together keeps them on,
else off until the next full hour. The test repeats each hour while on too,
so a contest's end is seen within the hour; the start tests at once (a
restart from the page mid-contest must not lose the hour). Status says
`(no contest)`.

How any paused mode is paused (this guard's, the thermal guard's, the v4
load guard's): it gets no IQ — `rx_iq2_cb` skips a `Dec` whose `paused` is
set, its engine thread idles and its stations age out — and its minutes are
NaN in the statistics (a gap in the history, not a quiet minute).

## The connection's speed test

(2026-12-04, Dan; Settings → Visitors → Access → Measure the connection, and
the setup guide's server step; `src/headless/speedtest.c`, gate
`speedtest`.) **M-Lab's ndt7**, never Ookla — its terms forbid other
clients. One thread a test with its own GMainContext and SoupSession: the
locate API (`locate.measurementlab.net/v2/nearest/ndt/ndt7`), a WebSocket
download (the server's messages counted, ~10 s) and an upload (64-KiB
messages for ~10 s, at most 16 MiB beyond what the server last said it took
in; its speed = the server's `TCPInfo.BytesReceived` over its
`ElapsedTime` — libsoup's WebSocket has no buffered amount). One test at a
time (409 while one runs); `GET`/`POST /api/speedtest` are the manager's (it
reaches the internet); the last result in `<state>/speedtest.json`.
`SKIM_NDT7_LOCATE` = the gate's stand-in. **M-Lab publishes every test as
open data with the PC's IP address** — the tile and the guide say so.

What the page makes of it (`speedFill` in app.js), into the form, unsaved
until Save: `[access] users` = ¾ of the upload over 0.4 Mbit/s a window
(`SPEED_WIN`: the waterfall with its fast top and the sound; 1–500),
`per_ip` 1 when that is under 10, and `[server] kbps` = ¾ of the upload.
It is the one number for everyone on the way — no viewer cap is fixed in
the code (Dan, 2026-12-09): the IonoSpotter Panorama takes the same `users`
and `per_ip` from the uplink's hello ([SERVER.md](SERVER.md), "How many
watch at once"), and the seats are [WEB-SECURITY.md](WEB-SECURITY.md)'s
("What one client may hold").
