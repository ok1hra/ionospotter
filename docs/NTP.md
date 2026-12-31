# The NTP server (`[ntp]`)

Dan, 2026-12-31: "dodej do ionospotteru sluzbu ntp serveru, ktery bude
distribuovat hodiny po siti synchronizovaneho na zprumerovane prijmace, ktere
budou brat v uvahu vzdalenost k vysilaci a zpozdeni prijimaci cesty". Off by
default. The clock it gives is TIMESIGNALS.md's ("The averaged clock"); this
file is about giving it.

| | |
|---|---|
| Config | `[ntp] enabled=false`, `port=123`, `path_us=` (blank = worked out) — Settings → System → NTP server |
| Code | `src/headless/ntpd.c`/`.h` (the socket's thread `skim-ntp`, the packet); `ntp_clock()` in headless_main.c hands it the clock |
| Shown | status.json `ntp` (LAN), `GET /api/time` `ntp` (LAN; the clients' addresses to the manager), Time signals, Settings |
| Gate | `ntp` (the packet field by field, the server over the loopback, what it must not answer, the limit, a taken port), `config` |

## What it answers

RFC 5905's server mode and no more: a 48-byte client question (mode 3,
version 1–4) gets a 48-byte answer. No control or monitoring messages (modes
6 and 7: what NTP floods are made of), no symmetric or broadcast mode, no
signatures: a question with one gets the plain answer.

| field | value |
|---|---|
| stratum | 1: a radio clock. 0 with leap 3 and `INIT` while there is no clock |
| reference | `DCF`, `MSF`, `TDF` (ALS162), `RBU`, `RTZ`, `PCSK`: the station that weighs the most |
| root dispersion | 3 σ of the averaged clock — it grows while no station is measured |
| reference time | the last measured minute's middle |
| leap | 1 on the day whose end has a leap second, once the stations announce it |
| receive time | the kernel's stamp of the packet (`SO_TIMESTAMPNS`), moved onto the averaged clock |

The time is the averaged clock's straight from `CLOCK_MONOTONIC_RAW`. **This
computer's clock is never set by it and never asked**: wrong or stepped, it
changes nothing in the answers (gate `timesig-ab` sets it 0.3 s ahead half way
through). So this computer may itself be a client (`server 127.0.0.1`): there is no loop.

It has no time to give (leap 3) before three measured minutes, without the
station's locator (the ways are not known), four hours after the last station
was measured, and round a leap second (from its second until 5 min later).

## Who gets one

- Private addresses alone: 127/8, 10/8, 172.16/12, 192.168/16, 169.254/16,
  ::1, fe80::/10, fc00::/7. Anything else is dropped unread, whatever the
  other lists say. Fixed in the code.
- An address: 24 questions at once, then 2 a second. All together 400 a
  second. The rest is dropped, not answered: an answer is never longer than
  its question, so the server amplifies nothing.
- `[radio] type=mock`: this computer alone, always ("The test signal goes
  nowhere"): its time is made up.
- A hub's worker runs none: `[ntp]` is the PC's with the radio
  (`SKIM_HD_CLUSTER_KEEP`).

## Port 123

Under 1024, so it needs a right the service does not have. Without it the page
says so ("UDP port 123 needs a right this service does not have"), tries again
every minute, and everything else runs. One of:

- **a system unit** (README "Running it on a public address"): root,
  `systemctl edit ionospotter`

  ```ini
  [Service]
  CapabilityBoundingSet=CAP_NET_BIND_SERVICE
  AmbientCapabilities=CAP_NET_BIND_SERVICE
  ```

  then `systemctl restart ionospotter`. It works with `NoNewPrivileges=yes`.
- **a user unit** (`--install-service`): a user's systemd cannot give rights,
  and a unit that asks for them does not start. So for the whole computer,
  root, once:
  `echo net.ipv4.ip_unprivileged_port_start=123 > /etc/sysctl.d/60-ionospotter-ntp.conf; sysctl --system`
  — any program may then take the ports from 123 up.
- another port (`port=1123`) for clients that can be told one (chrony
  `server HOST port 1123`; Windows and most devices cannot).

"UDP port 123 is taken": another NTP server runs here (chronyd or ntpd
that serves; systemd-timesyncd takes no port). The firewall must let UDP 123
in from the LAN.

## A client

chrony: `server HOST iburst`; `chronyc sources -v` shows `DCF` under the
reference. systemd-timesyncd: `NTP=HOST` in `/etc/systemd/timesyncd.conf`.
Beside other servers a client weighs this one by its dispersion (some
±0.6 ms): on a wired LAN it is better than most servers over the internet,
whose ways there and back differ by as much.

## Rejected

- Setting this computer's clock: another program does that, and a wrong
  receive path would then spoil the spots' times too.
- `gpsd`'s shared memory or a PPS for a local ntpd: a program more, and the
  computer would still not serve what the page shows.
- Stratum 2 or higher to be modest: a client takes the stratum for the
  distance from the reference, and the dispersion says how good it is.
