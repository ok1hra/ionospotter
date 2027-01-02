#!/usr/bin/env bash
# station.sh — a mock IonoSpotter to look at the page with: no radio, no
# network, its own directory. It prints "URL PASSWORD" and runs until its
# stdin closes or it is signalled, so whoever starts it takes it down.
#
#   tools/design/station.sh <ionospotter> [spots-dir]
#
# Seven bands and every mode are on, and the long-wave time signals, so the
# page has all its parts; the manager's password is made here, for this run.
# STATION_LOCATOR=EN34 puts it elsewhere (WWVB in MSF's place).
#
# Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
set -uo pipefail
HL=${1:?the ionospotter binary}
. "$(dirname "$0")/../../tests/ports.sh"
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-design-st.XXXXXX")
PID=
cleanup() { [[ -n $PID ]] && kill "$PID" 2>/dev/null && wait "$PID" 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
trap 'exit 0' INT TERM HUP
GP=$(gate_ports 24) || exit 1
HTTP=$((GP + 1))
cat > "$T/headless.ini" <<EOF
[station]
locator=${STATION_LOCATOR:-JN79}
[radio]
type=mock
rate=48000
[bands]
LF=138000 time,rate=192
160m=1840000 cw:v2,wspr
80m=3530000 cw:v2,rtty
40m=7045500 cw:v2,rtty,ft8,js8,wspr
30m=10120000 cw:v2,wspr,off
20m=14045500 cw:v2,rtty,ft8,ft4,js8,jtty,ohf,wspr
17m=18090000 cw:v2,wspr
15m=21045000 cw:v2,rtty
10m=28045000 cw:v2
[feed]
call=OK1TST
port=$GP
address=ionospotter.example.net:7300
[rbn]
enabled=true
port=$((GP + 2))
ft_port=$((GP + 8))
[status]
console_s=0
http_port=$HTTP
https_port=0
[hub]
enabled=false
[peers]
enabled=false
[ntp]
enabled=true
port=$((GP + 9))
[voacap]
enabled=false
[update]
mode=off
[link]
origins=https://log.example.org
[inbox]
calls=OK1TST
EOF
export XDG_CONFIG_HOME=$T/cfg XDG_DATA_HOME=$T/data XDG_STATE_HOME=$T/state
export SKIM_SCP_URL=http://127.0.0.1:9/ SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_NCDXF_URL=http://127.0.0.1:9/ SKIM_PPM_RBN_HOST=127.0.0.1:9
export SKIM_DISCOVERY_PORT=$((GP + 5)) SKIM_DISK_FIRST_S=0
unset INVOCATION_ID JOURNAL_STREAM SKIM_SUPERVISED SKIM_CW_ENGINE
mkdir -p "$T/state/ionospotter"
export SKIM_MOCK_OUT=1                        # the question about the Panorama has its screens here …
printf '[ask]\nanswer=no\n' > "$T/state/ionospotter/panorama.ini"   # … but asks only in its own scenes
# what the igate passed on before (igate_hist.h) and two messages in the inbox (inbox.h): invented
NOW=$(date +%s)
D0=$(date -u +%F) D1=$(date -u -d yesterday +%F)
{ printf '# ionospotter igate v1\tsince\t%d\n' $((NOW - 9 * 86400))
  printf '%s\t9\t2\t1\t9\t0\t%d\t%d\t%d\t%d\t0\n' "$D1" $((NOW - 86400)) $((NOW - 86400)) $((NOW - 86400)) $((NOW - 86400))
  printf '%s\t4\t2\t1\t4\t1\t%d\t%d\t%d\t%d\t%d\n' "$D0" $((NOW - 240)) $((NOW - 700)) $((NOW - 1500)) $((NOW - 240)) $((NOW - 900))
} > "$T/state/ionospotter/igate-hist.tsv"
{ echo '# ionospotter igate packets v1'
  m() { printf '%d\t%s\t%s\n' $((NOW - $1)) "$2" "$3"; }      # s ago, kind and id, what was sent
  spot() { printf '{"tx_call":"%s","tx_ssid":%d,"tx_grid":"%s","tx_pwr_dbm":%d,"tier":"%s","schema_id":%d%s,"rx_call":"OK1TST","rx_grid":"JN79","freq_hz":%d,"snr_db":%s,"ts_utc":"2026-12-28T12:00:00Z"}' "$@"; }
  P=APOHF1,qAO,OK1TST-10
  m 90000 '1 0' 'OK2TST>APJ8CL,qAO,OK1TST-10:=4926.25N/01637.50EG#JS8 7.079000MHz -12dB'
  m 86400 '0 11' "W1TST>$P:!4503.75N/12307.50W-OHFD60 -19.7dB +40dBm -0.7Hz/m 14.0876MHz"
  m 86398 '3 11' "$(spot W1TST 0 CN85kb 40 OHFD60 0 '' 14087600 -19.7)"
  m 5200 '3 12' "$(spot DL0TST/P 0 JO62qm 10 OHFD120 4 ',"telemetry":{"category":1,"text":"CQ POTA DE-0001"}' 7046520 -24.1)"
  m 1500 '0 13' "VK3TST-11>$P:!3743.75S/14507.50EO/A=039370 -40C, 3.30V OHFD60 -17.0dB +20dBm 14.0876MHz"
  m 1499 '2 13' '[{"software_name":"IonoSpotter","uploader_callsign":"OK1TST","snr":-17.0,"frequency":14.087600,"modulation":"OHFD60","payload_callsign":"VK3TST-11","lat":-37.729167,"lon":145.125000,"alt":12000.0,"frame":5,"temp":-40,"batt":3.300,"vel_h":20.578}]'
  m 1498 '3 13' "$(spot VK3TST 11 QF22ng 20 OHFD60 1 ',"telemetry":{"altitude_m":12000,"temp_c":-40,"voltage_v":3.3,"speed_kt":40,"gps_live":true}' 14087600 -17.0)"
  m 1200 '3 16' "$(spot N0TST 0 EN34ab 37 OHFD60 5 ',"telemetry":{"freq_hz":14062000,"band":"20m","mode":"CW","activity":"POTA","activity_ref":3186}' 14087600 -18.4)"
  m 1100 '3 17' "$(spot W2TST 7 FN20ab 40 OHFD30 7 ',"telemetry":{"sub_id":1,"kind":"sitrep","severity":2,"needs_mask":5,"headcount_bucket":1,"battery_v":12.4,"net_freq_hz":7110000,"net_band":"40m","net_mode_label":"OHF2800"}' 7046500 -9.6)"
  m 901 '0 14' "G0TST-2>$P:!5003.75N/01422.50E_.../012g...t068h55b10132 13.2V OHFD30 -8.7dB 14.0875MHz"
  m 900 '4 14' "$(spot G0TST 2 JO70ee 37 OHFD30 2 ',"telemetry":{"voltage_v":13.2,"temp_c":20,"pressure_hpa":1013,"humidity_pct":55,"wind_kt":10}' 14087500 -8.7)"
  m 700 '1 0' 'OK2TST>APJ8CL,qAO,OK1TST-10::SMSGTE   :@5551234 on my way'
  m 241 '0 15' "GM0TST>$P:!5726.25N/00152.50W-OHFD30 -11.2dB +43dBm -0.8Hz/m 7.0465MHz"
  m 240 '3 15' "$(spot GM0TST 0 IO97bk 43 OHFD30 0 '' 7046500 -11.2)"
} > "$T/state/ionospotter/igate-packets.tsv"
{ printf '# ionospotter inbox v1 next=5\n'
  printf '2\t%d\t%d\tJS8\t40m\t7079500\t-12\tOK2TST\tOK1TST\t-\tMSG\t0\t0\t%s\t-\n' $((NOW - 9000)) $((NOW - 9000)) "$(printf 'SEE YOU ON 40M TONIGHT' | base64 -w0)"
  printf '4\t%d\t%d\tOHF\t20m\t14116500\t3\tDL0TST\tOK1TST\t-\tFILE\t8\t0\t%s\t%s\n' $((NOW - 600)) $((NOW - 600)) "$(printf 'log.adi · 2600 B' | base64 -w0)" "$(printf 'files/x/log.adi' | base64 -w0)"
} > "$T/state/ionospotter/inbox.tsv"
# the time signals of the last day (timesig.c's day files): invented — each late by its way from
# JN79 and a wander of its own, one off the air for an hour, one that goes in and out by day
mkdir -p "$T/state/ionospotter/timesig"
LC_ALL=C awk -v now="$NOW" -v dir="$T/state/ionospotter/timesig" 'BEGIN {
  srand(5); pi = atan2(0, -1)
  n = split("rtz msf rbu dcf77 dcf77p als162 pcsk225", K, " ")
  split("19390 4596 5677 1447 1447 3267 1509", W, " "); split("35 -12 60 96 0 -28 5480", D, " ")
  split("40 14 45 5 1 11 70", N, " "); split("26 41 33 58 58 61 57", C, " ")
  for (t = now - 86340; t < now - 600; t += 60) {
    h = (t % 86400) / 3600; night = 0.5 + 0.5 * cos(2 * pi * (h - 0.5) / 24)
    f = dir "/" strftime("%Y-%m-%d", t, 1) ".tsv"
    if (rand() < 0.02) jump = (int(rand() * 3) - 1) * 250
    for (i = 1; i <= n; i++) {
      if (K[i] == "rtz" && night < 0.35 + 0.1 * rand()) continue
      if (K[i] == "als162" && h > 7.2 && h < 8.1) continue
      g = N[i] * sqrt(-2 * log(1 - rand())) * cos(2 * pi * rand())
      sky = (K[i] == "msf" || K[i] == "rbu" || K[i] == "rtz") ? 55 * night * sin(2 * pi * h / 5) : 0
      d = D[i] + sky + g + (K[i] == "pcsk225" ? jump : 0)
      printf "%d\t7\t%s\t%.2f\t%.1f\t-1\t%.2f\t%.1f\t%.4f\t60\n", t, K[i], 250000 + W[i] + d, W[i] + d + 2300 + 500 * sin(2 * pi * h / 9), N[i] / 2 + 0.5, C[i] + 6 * night + rand(), 2.6 + 0.02 * sin(2 * pi * h / 24) + 0.0008 * g / N[i] > f
    }
  }
}'
[[ -n ${2:-} && -f $2/spots.tsv ]] && cp "$2/spots.tsv" "$T/state/ionospotter/"
PW=$(head -c 12 /dev/urandom | base64 | tr -dc 'A-Za-z0-9')Aa1
printf '%s\n%s\n' "$PW" "$PW" | "$HL" --config "$T/headless.ini" --set-password > "$T/pw.log" 2>&1 || { cat "$T/pw.log" >&2; exit 1; }
nice -n 10 "$HL" --config "$T/headless.ini" > "$T/log" 2>&1 &
PID=$!
for _ in $(seq 100); do
  curl -sf -o /dev/null "http://127.0.0.1:$HTTP/status.json" && break
  kill -0 "$PID" 2>/dev/null || { tail -20 "$T/log" >&2; exit 1; }
  sleep 0.2
done
echo "http://127.0.0.1:$HTTP $PW"
read -r _ || true
