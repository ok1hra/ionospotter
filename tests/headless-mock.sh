#!/usr/bin/env bash
# Headless gate — the whole ionospotter with no radio: [radio] type=mock
# keys "CQ CQ DE OK1MCK OK1MCK K" on two bands in real time, and sends "CQ CQ
# DE OK1RTY OK1RTY K" in RTTY on the band that decodes RTTY. The gate checks
# that the config is read (band modes, per-band engine), the source streams,
# both spots reach the telnet feed at the right frequency, /status.json says
# so (with the built-in gate and the SKIM_* switches), the feed answers the
# RBN Aggregator's SKIMMER/SETT with both bands, SIGTERM stops it
# cleanly, and a bad config stops the start with exit 2. [ft8] takes both
# bands' FT8 and FT4 dials and decodes their cycles, [js8] both bands' JS8
# dials in all four submodes. 20m asks for
# DeepCW, which has no model here: it runs v2 and says why; the model
# fetch (web and --fetch-deepcw-model) refuses a file that is not the
# pinned one, and installs the real one from a local mirror when this
# machine has it. [mqtt] subscribes to two topics of a stand-in broker:
# their values in status.json for everyone, the broker and topics for the
# manager only. [ohfd_org] without a locator says why; its token is posted
# on its own and kept in the state dir only.
#
#   headless-mock.sh <ionospotter>
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

HL=$1
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-mock.XXXXXX")
# Every job still running goes, whichever it is, and its folder only after it: a
# run cut short left the v4 instance behind (no pid of it here), its v4.ini gone
# before it was read — so it wrote the default one, a real Red Pitaya with
# host=auto, and took the live station's board 14 h later (2026-12-28)
cleanup() {
  local p
  for p in $(jobs -pr); do kill "$p" 2>/dev/null; done
  for _ in $(seq 100); do [[ -z $(jobs -pr) ]] && break; sleep 0.1; done
  for p in $(jobs -pr); do pkill -KILL -P "$p"; kill -KILL "$p" 2>/dev/null; done   # -P: a timeout's program
  rm -rf "$T"
}
trap cleanup EXIT

fails=0
failed=()
check() {  # what, condition-exit-code
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1"; fails=$((fails + 1)); failed+=("$1"); fi
}

# the gate checks the start without a supervisor: a shell started by systemd
# (GitHub's runner is a service, so is a desktop's terminal under systemd
# --user) hands down INVOCATION_ID and JOURNAL_STREAM, and the skimmer would
# take itself for a systemd service ("supervisor": "systemd", no exec restart)
unset INVOCATION_ID JOURNAL_STREAM SKIM_SUPERVISED

# its ports: GP … GP+39 — the feed, the page (and +1 for a second run), the
# RBN port, the MQTT stand-in, discovery, the fresh starts', the 4th run's,
# the orphan's; the FT# sources from GP+16 a dial up
GP=$(gate_ports 40) || exit 1
FEED=$GP
HTTP=$((GP + 1))
RBNP=$((GP + 3))
MQP=$((GP + 4))
FTP=$((GP + 16))
# a stand-in MQTT broker: CONNACK, SUBACK (a code a filter), a retained
# message on each of two topics, PINGRESPs
cat > "$T/broker.py" <<'PY'
import socket, sys, threading
def rd(c, n):
    b = b""
    while len(b) < n:
        x = c.recv(n - len(b))
        if not x: raise EOFError
        b += x
    return b
def pk(c):
    first = rd(c, 1)[0]; n = 0; mul = 1
    while True:
        d = rd(c, 1)[0]; n += (d & 127) * mul; mul *= 128
        if d < 128: break
    return first, rd(c, n)
def serve(c):
    try:
        f, _ = pk(c); assert f == 0x10
        c.sendall(bytes([0x20, 2, 0, 0]))
        f, b = pk(c); assert f == 0x82
        n, i = 0, 2
        while i < len(b): i += 2 + int.from_bytes(b[i:i + 2], "big") + 1; n += 1
        c.sendall(bytes([0x90, 2 + n, b[0], b[1]] + [0] * n))
        for t, v in ((b"shack/attic/temp", b"21.5"), (b"rotator/az", b"123")):
            body = len(t).to_bytes(2, "big") + t + v
            c.sendall(bytes([0x31, len(body)]) + body)
        while True:
            f, _ = pk(c)
            if f == 0xc0: c.sendall(bytes([0xd0, 0]))
            if f == 0xe0: break
    except (EOFError, OSError, AssertionError):
        pass
    c.close()
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", int(sys.argv[1]))); s.listen(4)
while True:
    c, _ = s.accept()
    threading.Thread(target=serve, args=(c,), daemon=True).start()
PY
python3 -I "$T/broker.py" "$MQP" > "$T/broker.log" 2>&1 &
cat > "$T/headless.ini" <<EOF
[radio]
type=mock
rate=96000
[bands]
20m=14045500 cw:deepcw
40m=7045500 cw:v2,rtty
[decode]
suppress_cw_on_rtty=true
[feed]
call=TEST
port=$FEED
settle_nodict_s=0
rbn=CW,RTTY,FT8,FT4
[rbn]
enabled=true
port=$RBNP
ft_port=$FTP
[status]
console_s=0
http_port=$HTTP
[ft8]
enabled=true
[js8]
enabled=true
[db]
candidates=true
[link]
origins=https://log.example.org HTTP://192.168.1.20:8080/
app=http://app.example.net:8073/log/index.html
[mqtt]
broker=127.0.0.1:$MQP
topic=shack/+/temp
prefix=Shack
suffix=°C
topic2=rotator/az
prefix2=Az
suffix2=°
[ohfd_org]
enabled=true
url=http://127.0.0.1:9
[inbox]
calls=ok1tst
groups=@emcomm
EOF

# the pinned DeepCW model, if this machine has one: the mirror for the
# fetch's good path (looked up before XDG_DATA_HOME moves)
C=8e264d243bbd4467bd19f3f28292219405b47e0e
REAL=${SKIM_DEEPCW_MODEL:-${XDG_DATA_HOME:-$HOME/.local/share}/ionospotter/models/deepcw/model.onnx}
mkdir -p "$T/bad/$C" "$T/good/$C"
have_model=
if [[ -f $REAL && -f $REAL.json && -f $(dirname "$REAL")/LICENSE ]] &&
   [[ $(sha256sum < "$REAL") == ef120799457bca042d4690944f0faf93268eb4654e7f50f28784ad63bdc1fe02* ]]; then
  ln -s "$REAL" "$T/good/$C/model.onnx"; ln -s "$REAL.json" "$T/good/$C/model.onnx.json"
  ln -s "$(dirname "$REAL")/LICENSE" "$T/good/$C/LICENSE"
  have_model=1
fi
# the bad mirror: right names and sizes, wrong bytes
head -c 946 /dev/zero > "$T/bad/$C/model.onnx.json"
head -c 34523 /dev/zero > "$T/bad/$C/LICENSE"
head -c 15139839 /dev/zero > "$T/bad/$C/model.onnx"

# no network in the gate: the MASTER.SCP updater gets a dead URL, the
# DeepCW fetch the bad mirror; no model where the engine looks
export XDG_CONFIG_HOME=$T/cfg XDG_DATA_HOME=$T/data XDG_STATE_HOME=$T/state
export SKIM_SCP_URL=http://127.0.0.1:9/ SKIM_DEEPCW_URL=file://$T/bad
export SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_NCDXF_URL=http://127.0.0.1:9/   # the shadows run by default: never the real RBN
export SKIM_DISCOVERY_PORT=$((GP + 5))   # never the LAN's instances
NORADIO=127.0.0.1:9                      # never the LAN's Red Pitaya, whatever config a run ends up with
export SKIM_HPSDR_DISCOVER=$NORADIO
export SKIM_DISK_FIRST_S=0                              # the disk's first sample at once
export SKIM_MOCK_OUT=1                                  # what the mock gives may go out — to stand-ins; and the question about the Panorama here too
unset SKIM_DEEPCW_MODEL SKIM_CW_ENGINE
# [inbox] (inbox.h): two messages kept from before — JS8 to the call, an OHF file
# to its /P — and the id given last (after a message deleted)
mkdir -p "$T/state/ionospotter"
{ printf '# ionospotter inbox v1 next=5\n'
  printf '2\t1798000000\t1798000000\tJS8\t40m\t7079500\t-12\tOK2ABC\tOK1TST\t-\tMSG\t0\t0\t%s\t-\n' "$(printf 'SEE YOU ON 40M <b>' | base64 -w0)"
  printf '4\t1798000100\t1798000100\tOHF\t20m\t14116500\t3\tOK2DGR\tOK1TST/P\t-\tFILE\t8\t0\t%s\t%s\n' "$(printf 'log.adi · 2600 B' | base64 -w0)" "$(printf 'files/20261224/101010-OK2DGR-log.adi.incomplete' | base64 -w0)"
} > "$T/state/ionospotter/inbox.tsv"
# what the igate sent before (igate_hist.h): two days, the older one's line twice (its counts grew)
printf '%s\n' $'# ionospotter igate v1\tsince\t1798000000' $'2026-12-23\t1\t0\t0\t0\t0\t1798020000\t0\t0\t0\t0' \
  $'2026-12-23\t2\t0\t1\t0\t0\t1798020060\t0\t1798020070\t0\t0' $'2026-12-24\t0\t3\t0\t0\t0\t0\t1798100000\t0\t0\t0' \
  > "$T/state/ionospotter/igate-hist.tsv"
# … and the messages, the older first: a frame that went to two services (one id), a packet as 0.20.3 kept it (no id)
printf '%s\n' '# ionospotter igate packets v1' $'1798020060\t0 1798020060000001\tNT7S-11>APOHF1,qAO,OK1TST-10:!4503.75N/12307.50W-POTA' \
  $'1798020061\t3 1798020060000001\t{"tx_call":"NT7S","tx_ssid":11}' \
  $'1798100000\t1\tOK2ABC>APJ8CL,qAO,OK1TST-10::SMSGTE   :@5551234 hi' > "$T/state/ionospotter/igate-packets.tsv"
"$HL" --config "$T/headless.ini" > "$T/log" 2>&1 &
PID=$!

# A feed line from fd $1 into $line, 5 s at most. bash's read keeps what it
# took when its timeout fires mid-line (a line that arrives just then, or a
# loaded machine that runs the reader late) — dropped, that cut the line's
# head off ("X de TEST-#: …"). The piece waits here for the rest instead.
partial=
feed_line() {
  local part rc
  IFS= read -r -t 5 part <&"$1"
  rc=$?
  if ((rc == 0)); then line=$partial$part; partial=; return 0; fi
  ((rc > 128)) && partial+=$part
  return 1
}

# the telnet feed: log in, wait for the mock's calls (≤ 90 s: two readings,
# 8 s settle, one 8 s message per round)
got= rgot= sett= partial=
for _ in $(seq 50); do
  if { exec 3<>/dev/tcp/127.0.0.1/$FEED; } 2>/dev/null; then break; fi
  sleep 0.2
done
if { true >&3; } 2>/dev/null; then
  printf 'TEST\r\nSKIMMER/SETT\r\n' >&3
  end=$((SECONDS + 90))
  while ((SECONDS < end)) && [[ -z $got || -z $rgot ]]; do
    if feed_line 3; then
      [[ $line == *OK1MCK* && -z $got ]] && got=$line
      [[ $line == *OK1RTY* && -z $rgot ]] && rgot=$line
      [[ $line == SETT:* && -z $sett ]] && sett=${line%$'\r'}
    fi
  done
  exec 3>&-
fi
echo "  feed: ${got:-nothing}"
echo "  feed: ${rgot:-nothing}"
[[ $got == "DX de TEST-#:"*OK1MCK*CW*CQ* ]]; check "the mock's CQ is spotted on the telnet feed" $?
[[ $got == *" 14046.5 "* || $got == *" 7046.5 "* ]]; check "… at centre + 1 kHz" $?
[[ $rgot == "DX de TEST-#:"*" 7035.6 "*OK1RTY*RTTY*"45 BPS"*CQ* ]]   # the pair at centre - 10 kHz, spotted on its mark (+85 Hz)
check "the RTTY CQ is spotted too, 40m only, on its mark (centre - 10 kHz + 85 Hz), 45 BPS" $?
echo "  feed: ${sett:-no SETT answer}"
[[ $sett == "SETT: vltext 7000.0-7091.0,14000.0-14091.0" ]]   # no CW v4 band: the text extractor
check "SKIMMER/SETT: both bands, 91/96 of the rate around each centre, ascending; the extractor in use as the level" $?

# ---- the link (docs/LINK.md): whom it answers, and the one page they may frame ----------
LK=http://127.0.0.1:$HTTP
lk=$(curl -s "$LK/api/link")
echo "  link: $lk"
[[ $lk == '{"origins":["https://log.example.org","http://192.168.1.20:8080","http://app.example.net:8073"],"app":"http://app.example.net:8073/log/index.html"}' ]]
check "link: /api/link names the origins as a browser writes them, the application's own among them" $?
hb=$(curl -s -D - -o /dev/null "$LK/link.html" | tr -d '\r')
hp=$(curl -s -D - -o /dev/null "$LK/" | tr -d '\r')
[[ $hb == *"frame-ancestors https://log.example.org http://192.168.1.20:8080 http://app.example.net:8073;"* && $hb != *X-Frame-Options* &&
   $hp == *"frame-ancestors 'none';"* && $hp == *"X-Frame-Options: DENY"* ]]
check "link: the bridge (link.html) may be framed by those applications alone; the page itself by nobody" $?
[[ $(curl -s "$LK/link.js" | grep -c 'const IonoLink') == 1 && $(curl -s "$LK/link.html" | grep -c 'data-link="bridge"') == 1 ]]
check "link: link.js and the bridge are served" $?
hm=$(curl -s -D - -o /dev/null "$LK/linkmap.html" | tr -d '\r')
[[ $hm == *"frame-ancestors https://log.example.org http://192.168.1.20:8080 http://app.example.net:8073;"* && $hm != *X-Frame-Options* &&
   $(curl -s "$LK/linkmap.js" | grep -c 'IonoLink.start') == 1 && $(curl -s "$LK/api/link/view") == '{}' ]]
check "link: the map (linkmap.html) is served and framed by those alone; no view kept yet" $?
[[ $(curl -s -o /dev/null -w '%{http_code}' -H "Origin: $LK" -d '{"skmap":"{}"}' "$LK/api/link/view") == 403 ]]
check "link: the map's view is a manager's to keep" $?

# ---- the manager: an address in settings_from AND the password (manager.c) -------------
M=http://127.0.0.1:$HTTP
m0=$(curl -s "$M/api/manager")
l0=$(curl -s -w ' %{http_code}' "$M/api/log")
[[ $m0 == '{"may":true,"set":false,"in":false,"setup_file":"'*manager-setup.code'"}' && $l0 == *"sign in as the manager first"*403 ]]
check "manager: no password yet — the log refused (403), the setup code's file named" $?
SC=$(cat "$T/state/ionospotter/manager-setup.code" 2>/dev/null)
grep -q "manager: no password yet .* the setup code $SC " "$T/log"; check "log: the setup code" $?
w0=$(curl -s -o /dev/null -w '%{http_code}' -H "Origin: $M" -d 'action=set&code=AAAAA-BBBBB&password=gate-secret' "$M/api/manager")
w1=$(curl -s -o /dev/null -w '%{http_code}' -H "Origin: http://evil.example" -d "action=set&code=$SC&password=gate-secret" "$M/api/manager")
w2=$(curl -s -c "$T/jar" -H "Origin: $M" -d "action=set&code=$SC&password=gate-secret" "$M/api/manager")
[[ $w0 == 403 && $w1 == 403 && $w2 == '{"in":true}' && $(stat -c %a "$T/state/ionospotter/manager.pw") == 600 &&
   ! -e $T/state/ionospotter/manager-setup.code ]]
check "manager: a wrong code and another page refused, the code sets the password (0600), the code gone" $?
[[ $(curl -s -b "$T/jar" "$M/api/manager") == '{"may":true,"set":true,"in":true}' ]]; check "manager: signed in" $?
v0=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Origin: $M" -d '{"skmap":"{\"heat\":true}"}' "$M/api/link/view")
v1=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Origin: $M" -d 'x=1' "$M/api/link/view")
v2=$(head -c 9000 /dev/zero | curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Origin: $M" --data-binary @- "$M/api/link/view")
[[ $v0 == 200 && $v1 == 400 && $v2 == 413 && $(curl -s "$M/api/link/view") == '{"skmap":"{\"heat\":true}"}' ]]
check "link: the manager's map view is kept and given back; no object 400, over 8 kB 413 ($v0 $v1 $v2)" $?
[[ $(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H 'Sec-Fetch-Site: cross-site' "$M/api/config") == 403 &&
   $(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H 'Sec-Fetch-Site: same-origin' "$M/api/config") == 200 ]]
check "manager: another site's request refused (Sec-Fetch-Site), the page's own served" $?
big=$(head -c 2000000 /dev/zero | curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Origin: $M" --data-binary @- "$M/api/config")
gb=$(curl -s -o /dev/null -w '%{http_code}' -X GET -d 'x=1' "$M/status.json")
ch=$(curl -s -o /dev/null -w '%{http_code}' -H 'Transfer-Encoding: chunked' -H "Origin: $M" -d 'call=OK1ABC' "$M/api/visitor")
nb=$(head -c 300 /dev/zero | curl -s -o /dev/null -w '%{http_code}' -H "Origin: $M" --data-binary @- "$M/api/visitor")
[[ $big == 413 && $gb == 413 && $ch == 411 && $nb == 413 ]]
check "web: bodies judged by their length before they are read (2 MB 413, a GET's 413, chunked 411, 300 B sign-in 413)" $?
tl=$(python3 - "$FEED" <<'PY'
import socket,sys,time
s=socket.create_connection(("127.0.0.1",int(sys.argv[1]))); s.settimeout(3); s.recv(200)
try:
    s.sendall(b"A"*4000)
    time.sleep(0.5)
    print("closed" if s.recv(100)==b"" else "open")
except (ConnectionResetError, BrokenPipeError): print("closed")
except socket.timeout: print("open")
PY
)
[[ $tl == closed ]]; check "telnet feed: a 4000-byte line drops the client" $?
# a page's burst of requests: each connection counts only until it is answered
# (from this machine's LAN address where it has one: loopback has no limit)
LANIP=$(hostname -I 2>/dev/null | tr ' ' '\n' | grep -m1 -E '^[0-9]+\.' || true)
BU=http://${LANIP:-127.0.0.1}:$HTTP
burst=$(for _ in $(seq 60); do curl -s -o /dev/null -w '%{http_code}\n' "$BU/api/visitor"; done | sort | uniq -c | tr -s ' ')
[[ $burst == " 60 200" ]]; check "web: 60 requests one after another all answered ($burst)" $?
sleep 1.5                                    # the status snapshot is 1 Hz
json=$(curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/status.json" || true)
py() { python3 -c "import json,sys; d=json.loads(sys.argv[1]); print($1)" "$json" 2>/dev/null; }
[[ $(py 'd["streaming"]') == True ]]; check "status: streaming" $?
[[ $(py 'd["radio"]') == *mock* ]]; check "status: the radio is the mock" $?
[[ $(py '",".join(b["band"] + ":" + b["engine"] + ":" + b["engine_wanted"] for b in d["bands"])') == "20m:cw-v3.1:deepcw,40m:cw-v2:v2" ]]
check "status: both bands, each with its engine (20m asks for DeepCW, runs v3; 40m names v2)" $?
[[ $(py 'd["deepcw"]["wanted"], d["deepcw"]["model_ok"], d["deepcw"]["fetch"]["state"], d["deepcw"]["runtime"]') == "True False idle None" &&
   $(py 'd["deepcw"]["fallback"]') == "no model at $T/data/ionospotter/models/deepcw/model.onnx"* ]]
check "status: DeepCW not available — no model, the reason given" $?
[[ $(py 'd["bands"][0]["rtty"], d["bands"][1]["rtty"]["engine"], d["bands"][1]["rtty"]["spots"] > 0, d["feed_rtty"]') == "None rtty True True" ]]
check "status: RTTY on 40m only, with its spots" $?
[[ $(py 'd["suppress_cw_on_rtty"], d["bands"][1]["rtty_suppressed"] > 0, d["bands"][0]["rtty_suppressed"]') == "True True 0" ]]
check "status: 40m CW kept off the mock's RTTY (decodes dropped), 20m untouched" $?
[[ $(py '"feed_gate" in d') == False ]]
check "status: no learned gate (gone 2026-12-24)" $?
[[ $(py 'd["switches"]["SKIM_SCP_URL"]') == http://127.0.0.1:9/ ]]
check "status: the SKIM_* switches of the start" $?
[[ $(py 'd["supervisor"]') == None ]]; check "status: no supervisor" $?
[[ $(py 'sum(b["spots"] for b in d["bands"]) > 0') == True ]]; check "status: spots counted" $?
# [ft8]: both bands' FT8 and FT4 dials, WSJT-X's decoder found, cycles decoded
# (the mock sends no FT8: noise, nothing decoded, no error)
[[ $(py 'd["ft8"]["on"], d["ft8"]["decoder"], ",".join(x["band"] + x["mode"] for x in d["ft8"]["dials"])') == "True True 20mFT8,20mFT4,40mFT8,40mFT4" ]]
check "status: [ft8] on, the decoder there, 20m and 40m FT8 + FT4" $?
for _ in $(seq 40); do
  fj=$(curl -s "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; f=json.load(sys.stdin)['ft8']; print(f['cycles'] >= 4, f['decodes'], f['error'])" 2>/dev/null)
  [[ $fj == "True "* ]] && break
  sleep 0.5
done
[[ $fj == "True 0 None" ]]; check "status: [ft8] cycles decoded, nothing in the mock's noise, no error ($fj)" $?
grep -q "ft8: decoding 20m FT8 14074.0, 20m FT4 14080.0, 40m FT8 7074.0, 40m FT4 7047.5 (depth 2, $(nproc) threads); senders to the feed" "$T/log"
check "log: the FT8/FT4 dials taken" $?
fj=$(curl -s "http://127.0.0.1:$HTTP/api/ft8?dial=14074000")
[[ $fj == '{"now":'*',"decodes":[]}' ]]; check "web: /api/ft8 — the decodes of a dial (none in the mock's noise)" $?
[[ $(curl -s "http://127.0.0.1:$HTTP/" ) == *ft8-palette.js* && $(curl -s "http://127.0.0.1:$HTTP/ft8-palette.js") == *"const Ft8Pal"* ]]
check "web: the FT8 palette is on the page" $?
# [js8]: both bands' JS8 dials in all four submodes, the decoder found (kept
# running), periods decoded — the mock sends no JS8: nothing, no error
[[ $(py 'd["js8"]["on"], d["js8"]["decoder"], d["js8"]["serve"], ",".join(x["band"] for x in d["js8"]["dials"]), ",".join(x["name"] for x in d["js8"]["submodes"])') == "True True True 20m,40m normal,fast,turbo,slow" ]]
check "status: [js8] on, the decoder there (kept running), 20m and 40m, all four submodes" $?
# up to 60 s: four submodes' periods on a slow or loaded machine (hra2 with
# its turbo off, the AppImage's container) take longer than 20 s to reach 6
for _ in $(seq 120); do
  jj=$(curl -s "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; f=json.load(sys.stdin)['js8']; print(f['cycles'] >= 6, f['decodes'], f['error'])" 2>/dev/null)
  [[ $jj == "True "* ]] && break
  sleep 0.5
done
[[ $jj == "True 0 None" ]]; check "status: [js8] periods decoded, nothing in the mock's noise, no error ($jj)" $?
grep -q "js8: decoding 20m 14078.0, 40m 7078.0 (normal/fast/turbo/slow, one decoder a dial kept running, $(nproc) threads, clean from quality 0.80); confirmed senders to the feed" "$T/log"
check "log: the JS8 dials taken" $?
jf=$(curl -s "http://127.0.0.1:$HTTP/api/js8?dial=14078000")
[[ $jf == '{"now":'*',"frames":[]}' ]]; check "web: /api/js8 — the frames of a dial (none in the mock's noise)" $?
page=$(curl -s "http://127.0.0.1:$HTTP/")
[[ $page == *"<title>IonoSpotter</title>"* ]]; check "web: the page" $?
[[ $(curl -s -o /dev/null -w '%{http_code} %{content_type}' "http://127.0.0.1:$HTTP/app.js") == "200 text/javascript"* ]]
check "web: app.js" $?
stj=$(curl -s "http://127.0.0.1:$HTTP/stats.json?hours=6")
# (rtty: null until a minute with RTTY was recorded, and then never on 20m)
[[ $(python3 -c "import json,sys; d=json.loads(sys.argv[1]); r=d['rtty']; print(d['bands'], d['n'], d['step_min'], r is None or all(v is None for v in r['spots']['20m']), len(d['cw']['spots']['20m']), sorted(d['global']), d['ft8'] is None or len(d['ft8']['active']['40m']), 'js8' in d and (d['js8'] is None or len(d['js8']['active']['40m'])))" "$stj" 2>&1) == "['20m', '40m'] 360 1 True 360 ['clients', 'cpu', 'cpu_cw', 'cpu_helpers', 'cpu_rtty', 'cpu_temp', 'digi_drop', 'digi_drop_mean', 'ft8_cycles', 'ft8_skip', 'js8_periods', 'js8_skip', 'lost', 'lost_mean', 'mem_anon', 'mem_cgroup', 'mem_free', 'mem_helpers', 'mem_huge', 'mem_limit', 'mem_swap', 'mem_used', 'pipe_blocks', 'pipe_drop', 'radio', 'rp_boot', 'rp_clip1', 'rp_clip2', 'rp_load', 'rp_mbps_a', 'rp_mbps_b', 'rp_ovf', 'rp_peak1', 'rp_peak2', 'rp_pkts', 'rp_temp', 'streaming', 'v4_late', 'v4_late_mean'] "*" "* ]]
check "web: stats.json (6 h, both bands, the global series, the helpers' CPU, FT8, JS8, the losses, the memory)" $?
# the disk its data takes (diskuse.c): to the LAN in stats.json, on the same buckets
[[ $(python3 -c "import json,sys; d=json.loads(sys.argv[1]); k=d['disk']; print(k['cats'], len(k['db']) == d['n'], k['now']['db'] > 0, 0 <= k['now']['free'] <= k['now']['total'])" "$stj" 2>&1) == "['db', 'analysis', 'archive', 'record', 'datalog', 'stats', 'other', 'ohf'] True True True" ]]
check "web: stats.json's disk (the categories, the buckets, the spot database counted, free of total)" $?
# the header's CPU is the process and its helper programs (v0.11.2): the helpers' part over the last half minute
hc=$(curl -s "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); h=d['cpu_helpers_pct']; print(h is not None and 0 <= h < 100 * d['cpus'] and d['cpu_pct'] >= 0, h)")
[[ $hc == "True "* ]]; check "status.json: the helper programs' CPU beside the process's ($hc)" $?
# the memory (memuse.c, 2026-12-19): malloc's in use / free and the kernel's
# resident, swap and huge pages, a reading a minute (the first at the start)
mu=$(curl -s "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; m=json.load(sys.stdin)['memory']; print(m['in_use'] > 0 and m['free'] >= 0 and m['arena'] >= m['free'], m['rss_anon'] > 0 and m['swap'] >= 0 and m['anon_huge'] >= 0, m['in_use'] >> 20)" 2>&1)
[[ $mu == "True True "* ]]; check "status.json: the memory — malloc's in use and free, resident, swap, huge pages (${mu##* } MiB in use)" $?
# from outside (a proxy), signed in as a visitor: the CPU load and IQ lost go
# out since 2026-12-17, the other machine readings stay null
XF='X-Forwarded-For: 198.51.100.7'
curl -s -o /dev/null -c "$T/jarv" -H "$XF" -H "Origin: $M" -d 'call=OK1ABC' "$M/api/visitor"
vo=$(curl -s -b "$T/jarv" -H "$XF" "$M/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); print(d['cpu_pct'] is not None and d['cpus'] > 0 and d['cpu_helpers_pct'] is not None, d['lost_pct'] is not None, d['packets_per_s'])" 2>&1)
# (packets/s null: only a client from outside gets it so — this one is)
[[ $vo == "True True None" ]]; check "status.json from outside: the CPU load and IQ lost, no packets/s ($vo)" $?
[[ $(curl -s -b "$T/jarv" -H "$XF" "$M/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); print(d['memory'], d['ntp'], d['lf_clock'], 'ntp_grant' in d)" 2>&1) == "None None None False" ]]
check "status.json from outside: no memory readings, nothing of the NTP server" $?
[[ $(curl -s -b "$T/jarv" -H "$XF" "$M/stats.json?hours=1" | python3 -c "import json,sys; g=json.load(sys.stdin)['global']; print([k for k in g if k.startswith('mem_') and g[k] is not None], g['rp_load'], g['cpu'] is not None)" 2>&1) == "[] None True" ]]
check "stats.json from outside: the memory's series null (the CPU there)" $?
# what the igate sent (igate_hist.c): kept from the runs before, for everyone as status.json's counts
igw="{'since': 1798000000, 'total': [2, 3, 1, 0, 0], 'last': [1798020060, 1798100000, 1798020070, None, None], 'days': [['2026-12-24', 0, 3, 0, 0, 0], ['2026-12-23', 2, 0, 1, 0, 0]], 'messages': [[1798100000, [1, 'OK2ABC>APJ8CL,qAO,OK1TST-10::SMSGTE   :@5551234 hi']], [1798020060, [0, 'NT7S-11>APOHF1,qAO,OK1TST-10:!4503.75N/12307.50W-POTA'], [3, '{\"tx_call\":\"NT7S\",\"tx_ssid\":11}']]]}"
ig() { python3 -c "import json,sys; d=json.load(sys.stdin); print(d.get('igate'), 'disk' in d)" 2>&1; }
igl=$(curl -s "$M/stats.json?hours=1" | ig)
igo=$(curl -s -b "$T/jarv" -H "$XF" "$M/stats.json?hours=1" | ig)
[[ $igl == "$igw True" && $igo == "${igw/@5551234 hi/} False" ]]; check "stats.json: what the igate sent, kept over a restart — at home and from outside, a message's text only at home ($igl / $igo)" $?
# [mqtt]: the stand-in broker's retained values, one a topic in the config's
# order — for everyone, the broker and the topics for the manager only
mq() { python3 -c "import json,sys; m=json.load(sys.stdin)['mqtt']; print(m['up'], m.get('broker'), m.get('state'), ' | '.join(' '.join(str(x) for x in (v['prefix'], v['value'], v['suffix'], v.get('topic'), v.get('from'))) for v in m['values']))" 2>&1; }
for _ in $(seq 50); do
  mql=$(curl -s "$M/status.json" | mq); [[ $mql == *"Az 123 °"* ]] && break; sleep 0.2
done
mqm=$(curl -s -b "$T/jar" "$M/status.json" | mq)
mqo=$(curl -s -b "$T/jarv" -H "$XF" "$M/status.json" | mq)
[[ $mql == "True None None Shack 21.5 °C None None | Az 123 ° None None" && $mqo == "$mql" &&
   $mqm == "True 127.0.0.1:$MQP subscribed Shack 21.5 °C shack/+/temp shack/attic/temp | Az 123 ° rotator/az rotator/az" ]]
check "status.json mqtt: both topics' values with their words for the LAN and from outside, the broker and topics for the manager only ($mql | $mqm)" $?

# [inbox] (inbox.h, 2026-12-24): the station's messages — the LAN and the
# manager only (Dan: "lokálně nebo po zalogování managerem"): status.json's
# summary null from outside, /api/inbox 403 from outside and for another site's
# page, the kept file's path for the manager alone, deleting the manager's
ib() { python3 -c "import json,sys; i=json.load(sys.stdin)['inbox']; print(i and (i['calls'], i['n'], i['last'], i['last_from'], i['last_mode']))" 2>&1; }
il=$(curl -s "$M/status.json" | ib)
io=$(curl -s -b "$T/jarv" -H "$XF" "$M/status.json" | ib)
[[ $il == "(['OK1TST', '@EMCOMM'], 2, 4, 'OK2DGR', 'OHF')" && $io == None ]]
check "status.json inbox: the calls and groups watched, the two kept, the newest — for the LAN; null from outside ($il | $io)" $?
ia=$(curl -s "$M/api/inbox")
im=$(curl -s -b "$T/jar" "$M/api/inbox?after=2")
[[ $ia == *'"msgs":[{"id":4,'*'"to":"OK1TST/P"'*'"flags":["incomplete"],"file":true}'*'"text":"SEE YOU ON 40M <b>"'* && $ia != *files/2026* &&
   $im == *'"file":"files/20261224/101010-OK2DGR-log.adi.incomplete"'* && $im != *'"id":2,'* ]]
check "/api/inbox: the LAN gets the messages (the file's path not), the manager the path; after= the newer only" $?
i1=$(curl -s -o /dev/null -w '%{http_code}' -b "$T/jarv" -H "$XF" "$M/api/inbox")
i2=$(curl -s -o /dev/null -w '%{http_code}' -H 'Sec-Fetch-Site: cross-site' "$M/api/inbox")
i3=$(curl -s -o /dev/null -w '%{http_code}' -H 'Host: evil.example' "$M/api/inbox")
i4=$(curl -s -o /dev/null -w '%{http_code}' -H "Origin: $M" -d 'delete=4' "$M/api/inbox")
[[ $i1 == 403 && $i2 == 403 && $i3 == 403 && $i4 == 403 ]]
check "/api/inbox refused from outside (signed in), for another site's page, under another name; deleting not for the LAN ($i1 $i2 $i3 $i4)" $?
i5=$(curl -s -b "$T/jar" -H "Origin: $M" -d 'delete=4' "$M/api/inbox")
i6=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Origin: $M" -d 'delete=x' "$M/api/inbox")
[[ $i5 == '{"deleted":true,"inbox":{"calls":["OK1TST","@EMCOMM"],"n":1,"last":2,'* && $i6 == 400 ]] &&
  grep -q 'inbox: messages to OK1TST, @EMCOMM on JS8 and OHF kept in' "$T/log" && grep -q 'inbox: a message deleted on the web page' "$T/log"
check "/api/inbox: the manager deletes one ($i5)" $?
grep -q '^# ionospotter inbox v1 next=5$' "$T/state/ionospotter/inbox.tsv" && [[ $(grep -vc '^#' "$T/state/ionospotter/inbox.tsv") == 1 ]] &&
  [[ $(stat -c %a "$T/state/ionospotter/inbox.tsv") == 600 ]]
check "… inbox.tsv: one left, the next id kept, 0600" $?

# [ohfd_org] (igate.h, 2026-12-24): no locator here — off and why, for
# everyone; its token posted on its own: kept 0600 in the state dir, never in
# the config or status.json, its state only in /api/config, forgotten again
od() { python3 -c "import json,sys; o=json.load(sys.stdin)['ohfd_org']; print(o and o['state'], o and o.get('why'))" 2>&1; }
o1=$(curl -s "$M/status.json" | od)
t1=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Origin: $M" --data-urlencode 'token=short' "$M/api/ohfd_org")
t2=$(curl -s -b "$T/jar" -H "Origin: $M" --data-urlencode 'token=gate-Tok3n-xyz' "$M/api/ohfd_org")
t3=$(curl -s -o /dev/null -w '%{http_code}' -H "Origin: $M" --data-urlencode 'token=gate-Tok3n-abc' "$M/api/ohfd_org")
TF=$T/state/ionospotter/ohfd_org.token
tm=$(stat -c %a "$TF" 2>&1); tc=$(cat "$TF" 2>&1)
tj=$(curl -s -b "$T/jar" "$M/api/config" | python3 -c "import json,sys; print(json.load(sys.stdin)['ohfd_org']['token'])" 2>&1)
tl=$(curl -s -b "$T/jar" "$M/status.json"; curl -s -b "$T/jar" "$M/api/config"; cat "$T/headless.ini")
t4=$(curl -s -b "$T/jar" -H "Origin: $M" -d 'remove=1' "$M/api/ohfd_org")
[[ $o1 == "off needs Locator" && $t1 == 400 && $t2 == '{"token":"set"}' && $t3 != 200 && $tm == 600 &&
   $tc == gate-Tok3n-xyz && $tj == set && $tl != *Tok3n* && $t4 == '{"token":"none"}' && ! -e $TF ]]
check "ohfd.org: off without a locator ($o1); the token refused short, set 0600 by a manager only, never shown, forgotten ($t1 $t2 $t3 $tm $tj $t4)" $?

# the question about the IonoSpotter Panorama (pano_ask.h, 2026-12-27): the
# manager's alone; asked while never answered, with the messages that would go
# — the hello without a key made, the state, a band each, the last spots —;
# "later" kept in the state dir, "no" for good; the config untouched
pa() { python3 -c "
import json,sys
d=json.load(sys.stdin); s=[json.loads(m) for m in d['sample']]
print(d['on'], d['answer'], d['ask'], d['last'], s[0]['t'], s[0]['call'], s[0]['wf'], s[0]['pk'], s[1]['t'], sum(m['t'] == 'band' for m in s), 1 <= sum(m['t'] == 'spot' for m in s) <= 3)" 2>&1; }
cm=$(md5sum < "$T/headless.ini")
p0=$(curl -s -o /dev/null -w '%{http_code}' "$M/api/panorama"; curl -s -o /dev/null -w ' %{http_code}' -H "Origin: $M" -d 'answer=no' "$M/api/panorama"
     curl -s -o /dev/null -w ' %{http_code}' -b "$T/jar" -H 'Sec-Fetch-Site: cross-site' "$M/api/panorama")
p1=$(curl -s -b "$T/jar" "$M/api/panorama" | pa)
[[ $p0 == "403 403 403" && $p1 == "False None True False hello TEST True (public key) state 2 True" && ! -e $T/state/ionospotter/uplink.key ]]
check "panorama: the manager's alone; asked, with what would go, no key made yet ($p0 | $p1)" $?
p2=$(curl -s -o /dev/null -w '%{http_code}' -b "$T/jar" -H "Origin: $M" -d 'answer=yes' "$M/api/panorama")
p3=$(curl -s -b "$T/jar" -H "Origin: $M" -d 'answer=later' "$M/api/panorama"; curl -s -b "$T/jar" "$M/api/panorama" | pa)
p4=$(curl -s -b "$T/jar" -H "Origin: $M" -d 'answer=no' "$M/api/panorama")
[[ $p2 == 400 && $p3 == '{"answer":"later"}False later False False hello '* && $p4 == '{"answer":"no"}' &&
   $(md5sum < "$T/headless.ini") == "$cm" ]] && grep -q '^answer=no$' "$T/state/ionospotter/panorama.ini"
check "panorama: \"yes\" is no answer here (400), later and no kept in the state dir, the config untouched ($p2 | $p3 | $p4)" $?

# spots to the RBN (2026-12-20, Dan): the call an RBN Aggregator logs in with
# on the [rbn] port is status.json rbn.call — Status links the RBN's page of
# it — for everyone, null again once the Aggregator has gone
rc() { curl -s "$@" | python3 -c "import json,sys; r=json.load(sys.stdin)['rbn']; print(r and r['call'])" 2>&1; }
r1= r2= r3= r4=
if exec 8<>"/dev/tcp/127.0.0.1/$RBNP"; then
  printf 'ok1abc-1\r\nSKIMMER/SETT\r\n' >&8
  for _ in $(seq 30); do
    r1=$(rc "$M/status.json"); [[ $r1 == OK1ABC-1 ]] && break; sleep 0.2
  done
  r2=$(rc -b "$T/jarv" -H "$XF" "$M/status.json")
  # FT8/FT4 to its FT# tab (2026-12-20): a dial a port, from ft_port up by frequency
  r4=$(curl -s "$M/status.json" | python3 -c "
import json,sys
f=json.load(sys.stdin)['rbn']['ft']; d=f['dials']; p=$FTP
k=[(x['band'],x['mode'],x['dial']) for x in d]
ok=(f['port']==p and [x['port'] for x in d]==list(range(p,p+len(d))) and [x['dial'] for x in d]==sorted(x['dial'] for x in d)
    and ('40m','FT4',7047500) in k and ('40m','FT8',7074000) in k and ('20m','FT8',14074000) in k and ('20m','FT4',14080000) in k
    and f['sent']==0)
print('ok' if ok else f)" 2>&1)
  exec 8>&-
  for _ in $(seq 30); do
    r3=$(rc "$M/status.json"); [[ $r3 == None ]] && break; sleep 0.2
  done
fi
[[ $r1 == OK1ABC-1 && $r2 == OK1ABC-1 && $r3 == None ]]
check "status.json: rbn.call = the call the RBN Aggregator logged in with, from outside too, null once it left ($r1 $r2 $r3)" $?
[[ $r4 == ok ]]
check "status.json: rbn.ft — the FT8/FT4 dials on ports from [rbn] ft_port up, by frequency ($r4)" $?
grep -q "rbn: FT8/FT4 dials to the Aggregator's FT# sources: UDP $FTP " "$T/log"
check "log: the FT# sources' ports" $?
[[ $(curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/api/log") == '[{"t":'*'"text":"ionospotter '* ]]; check "web: the log" $?
[[ $(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' --path-as-is "http://127.0.0.1:$HTTP/../headless.ini") == 404 ]]
check "web: no path out of the page" $?
spj=$(curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/api/spots?minutes=10")
[[ $(python3 -c "import json,sys; d=json.loads(sys.argv[1]); s=[x for x in d['spots'] if x['call']=='OK1MCK']; print(d['minutes'], bool(s) and s[0]['band'] in ('20m','40m') and s[0]['mode']=='CW' and s[0]['src']=='')" "$spj" 2>&1) == "10 True" ]]
check "web: /api/spots — the feed's spots, each with its band, made here" $?
out=$("$HL" --find-spotters 2>&1)
[[ $out == *" solo "*"TEST"*"web :$HTTP"*"feed $FEED"* ]]; check "--find-spotters: this instance, its call and ports" $?
grep -q "decode: 40m CW, engine cw-v2 + RTTY$" "$T/log" && grep -q "decode: 20m CW, engine cw-v3.1$" "$T/log" &&
  grep -q "decode: 40m CW stays off the RTTY stations RTTY copies" "$T/log"
check "log: what each band decodes" $?
grep -q "switch: SKIM_SCP_URL=http://127.0.0.1:9/ (system)" "$T/log"
check "log: the switch with its kind" $?
grep -q "decode: DeepCW asked for, not available (no model at" "$T/log"
check "log: DeepCW asked for, not available, why" $?

# ---- the station's PTT (S53ZO's PR #1): two CW pipelines and one RTTY held ---------
# the local network without a sign-in (no cookie here), never through a proxy
# nor from another site's page; each block takes the state as it comes in
ptt=http://127.0.0.1:$HTTP/api/ptt
ptt_code() { curl -s -o /dev/null -w '%{http_code}' "$@" "$ptt"; }
pttj() {  # a python expression over status.json's ptt object (p)
  curl -s "http://127.0.0.1:$HTTP/status.json" |
    python3 -c "import json,sys; p=json.load(sys.stdin)['ptt']; print($1)" 2>/dev/null
}
[[ $(pttj 'p["tx"], p["n"], p["last"], p["via"], p["holding"], p["of"]') == "False 0 None None 0 3" ]]
check "ptt: status.json — nothing yet, 3 pipelines that a PTT would hold" $?
[[ $(ptt_code --json '{"tx":"true"}') == 400 && $(ptt_code --json '{"tx":true}x') == 400 ]]
check "ptt: refuses a non-boolean or trailing data" $?
[[ $(ptt_code -d 'tx=true') == 415 ]]; check "ptt: requires JSON" $?
[[ $(ptt_code -H 'Origin: http://other.example' --json '{"tx":true}') == 403 &&
   $(ptt_code -H 'Sec-Fetch-Site: cross-site' --json '{"tx":true}') == 403 ]]
check "ptt: refuses another site's page" $?
[[ $(ptt_code -H 'X-Forwarded-For: 203.0.113.9' --json '{"tx":true}') == 403 ]]
check "ptt: refuses a request through a proxy (its address is the proxy's)" $?
[[ $(ptt_code -H 'Host: evil.example' --json '{"tx":true}') == 403 ]]
check "ptt: refuses a Host that is not this machine (DNS rebinding)" $?
[[ $(ptt_code --json "{\"tx\":$(printf 'false %.0s' {1..20})}") == 413 ]]
check "ptt: a body over 64 bytes is refused before it is read" $?
[[ $(pttj 'p["n"], p["holding"]') == "0 0" ]]; check "ptt: … none of them took effect" $?
[[ $(curl -s --json '{ "tx" : true }' "$ptt") == '{"tx":true}' ]]
check "ptt: key-down from the local network, no sign-in" $?
wait_ptt() {  # the expected "holding of" pair
  for _ in $(seq 40); do
    [[ $(pttj 'p["holding"], p["of"]') == "$1" ]] && return 0
    sleep 0.1
  done
  return 1
}
wait_ptt "3 3"; check "ptt: both CW bands and RTTY held" $?
[[ $(pttj 'p["tx"], p["n"], p["via"], p["last"] > 0') == "True 1 http True" ]]
check "ptt: status.json — transmitting, the first over, over HTTP" $?
grep -q "ptt: the station transmits (POST /api/ptt from 127.0.0.1)" "$T/log"
check "ptt: the first over said in the log, with its address" $?
[[ $(curl -s --json '{"tx":false}' "$ptt") == '{"tx":false}' ]]
check "ptt: key-up" $?
wait_ptt "0 3"; check "ptt: all three pipelines resume" $?
curl -s -o /dev/null --json '{"tx":true}' "$ptt"; curl -s -o /dev/null --json '{"tx":true}' "$ptt"
wait_ptt "3 3" && curl -s -o /dev/null --json '{"tx":false}' "$ptt" && wait_ptt "0 3" &&
  [[ $(pttj 'p["n"]') == 2 && $(grep -c "ptt: the station transmits" "$T/log") == 1 &&
     $(grep -c "TX hold — decode frozen" "$T/log") == 0 ]]
check "ptt: a second over counted once (TX twice), the log quiet" $?

# ---- the DeepCW model from the web page: the bad mirror is refused -------------------
code=$(curl -s -b "$T/jar" -o "$T/r.json" -w '%{http_code}' -H "Origin: http://evil.example" -X POST "http://127.0.0.1:$HTTP/api/deepcw")
[[ $code == 403 ]]; check "web: a page from another origin may not fetch the model (403)" $?
[[ $(curl -s -b "$T/jar" -X POST "http://127.0.0.1:$HTTP/api/deepcw") == '{"ok":true,"state":"running"}' ]]
check "web: the model fetch starts" $?
for _ in $(seq 50); do                       # (the snapshot is 1 Hz)
  st=$(curl -s -b "$T/jar" "http://127.0.0.1:$HTTP/status.json" | python3 -c "import json,sys; f=json.load(sys.stdin)['deepcw']['fetch']; print(f['state'], f['error'])" 2>/dev/null)
  [[ $st == running* || $st == idle* ]] || break; sleep 0.2
done
[[ $st == "failed model.onnx.json: sha256 "*"not installed" && ! -e $T/data/ionospotter/models ]]
check "web: a file that is not the pinned one is refused, nothing installed ($st)" $?

# ---- settings: read, refuse, save + restart, restore -----------------------------
U=http://127.0.0.1:$HTTP
started() { curl -s -b "$T/jar" "$U/status.json" | python3 -c "import json,sys; print(json.load(sys.stdin)['started_us'])" 2>/dev/null || echo -1; }
nbands() { curl -s -b "$T/jar" "$U/status.json" | python3 -c "import json,sys; print(len(json.load(sys.stdin)['bands']))" 2>/dev/null || echo -1; }
restarted() {  # wait for a new start: started_us moves on
  local before=$1
  for _ in $(seq 40); do
    sleep 0.5; local u; u=$(started)
    [[ $u != -1 && $u != "$before" ]] && return 0
  done
  return 1
}
cj=$(curl -s -b "$T/jar" "$U/api/config")
[[ $(python3 -c "import json,sys; d=json.loads(sys.argv[1]); print(d['may_change'], len(d['bands']), d['values']['feed.port'], d['readonly'].get('feed.settle_nodict_s'))" "$cj") == "True 2 $FEED 0" ]]
check "settings: read (may change from 127.0.0.1, bands, values, the read-only rest)" $?
code=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Origin: http://evil.example" -d 'feed.call=X' "$U/api/config")
[[ $code == 403 ]]; check "settings: a page from another origin is refused (403)" $?
before=$(md5sum < "$T/headless.ini")
code=$(curl -s -b "$T/jar" -o "$T/r.json" -w '%{http_code}' --data-urlencode 'bands=20m=14045500 psk' "$U/api/config")
[[ $code == 400 && $(md5sum < "$T/headless.ini") == "$before" ]] && grep -q psk "$T/r.json"
check "settings: a bad band is refused (400, the reason, the file untouched)" $?
rcode=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Host: evil.example:$HTTP" -H "Origin: http://evil.example:$HTTP" \
        --data-urlencode 'feed.call=EVIL' "$U/api/config")
[[ $rcode == 403 ]]; check "settings: a page under another name pointed here (DNS rebinding) may not post (403)" $?
# the page's picture: the block diagram until one is uploaded; PNG/JPEG/
# WebP/GIF only (never SVG), from a manager only, removed again
b0=$(curl -s -b "$T/jar" "$U/api/banner")
bt=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code} %{content_type}' "$U/banner.img")
printf '\x89PNG\r\n\x1a\n\0\0\0\rIHDR' > "$T/pic.png"; printf '<svg onload="x()"/>' > "$T/pic.svg"
bup=$(curl -s -b "$T/jar" -H "Origin: $U" --data-binary @"$T/pic.png" "$U/api/banner")
bt2=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code} %{content_type}' "$U/banner.img")
bsv=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Origin: $U" --data-binary @"$T/pic.svg" "$U/api/banner")
bev=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' -H "Host: evil.example:$HTTP" --data-binary @"$T/pic.png" "$U/api/banner")
brm=$(curl -s -b "$T/jar" -H "Origin: $U" -X POST "$U/api/banner?remove=1")
[[ $b0 == *'"own":false'* && $bt == "200 image/svg+xml" && $bup == *'"own":true'* && $bt2 == "200 image/png" &&
   $bsv == 415 && $bev == 403 && $brm == *'"own":false'* ]]
check "the page's picture: the diagram, a PNG uploaded and served, an SVG refused (415), another Host 403, removed" $?
# a telnet client logged in before the restart (handoff.h)
tn_ok=1
if exec 7<>"/dev/tcp/127.0.0.1/$FEED"; then
  IFS= read -r -t 5 -d ':' _ <&7 && printf 'OK1TN\r\n' >&7 &&
    IFS= read -r -t 5 tl <&7 && [[ $tl == *"Hello OK1TN"* ]] && tn_ok=0
fi
u0=$(started)
code=$(curl -s -b "$T/jar" -o "$T/r.json" -w '%{http_code}' -H "Origin: $U" \
       --data-urlencode $'bands=20m=14045500\n40m=7045500 cw:v2,rtty\n17m=18113500' "$U/api/config")
[[ $code == 200 ]] && grep -q '"restart":true' "$T/r.json"; check "settings: saved (200, restart)" $?
restarted "$u0"; check "settings: the skimmer restarted itself (exec, no supervisor)" $?
# … still on: nothing (no EOF, no greeting) in a second, then "bye" is read
# by the new process, which closes it
if [[ $tn_ok == 0 ]]; then
  while :; do                                  # spots may come; a greeting or EOF may not
    IFS= read -r -t 1 tl <&7; st=$?
    if [[ $st -gt 128 ]]; then break; fi
    if [[ $st != 0 || $tl == *"call:"* || $tl == *"telnet feed"* ]]; then tn_ok=1; echo "telnet: [$st] $tl"; break; fi
  done
  grep -q "telnet: port $FEED .* 1 connection kept over the restart" "$T/log" || tn_ok=2
  printf 'bye\r\n' >&7 2>/dev/null; IFS= read -r -t 5 _ <&7; [[ $? == 1 ]] || tn_ok=3
fi
exec 7<&- 7>&- 2>/dev/null
[[ $tn_ok == 0 ]]; check "settings: a telnet client logged in before the restart is still on after it ($tn_ok)" $?
[[ $(nbands) == 3 ]]; check "settings: … and runs the new config (3 bands)" $?
bak=$(cd "$T" && ls headless.ini.bak-* 2>/dev/null | head -1)
[[ -n $bak ]] && ! grep -q 17m "$T/$bak"; check "settings: the previous file kept as $bak" $?
u0=$(started)
code=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' --data-urlencode "name=$bak" "$U/api/rollback")
[[ $code == 200 ]] && restarted "$u0" && [[ $(nbands) == 2 ]]
check "settings: restoring it puts 2 bands back (restart)" $?
code=$(curl -s -b "$T/jar" -o /dev/null -w '%{http_code}' --data-urlencode "name=../../headless.ini" "$U/api/rollback")
[[ $code == 400 ]]; check "settings: restore refuses a name that is no backup" $?

# wrong passwords: five a minute from one address, then 429 even for the right one.
# The limit counts a clock minute (manager.c: now / 60) — seven tries that
# cross into the next minute see six of them through (CI, local, 2026-12-23):
# never start them in its last 15 s.
s=$(date +%-S); (( s >= 45 )) && sleep $((61 - s))
wp=$(for _ in 1 2 3 4 5 6; do curl -s -o /dev/null -w '%{http_code} ' -H "Origin: $U" -d 'action=login&password=nope-nope' "$U/api/manager"; done)
rp=$(curl -s -o /dev/null -w '%{http_code}' -H "Origin: $U" -d 'action=login&password=gate-secret' "$U/api/manager")
[[ $wp == "403 403 403 403 403 429 " && $rp == 429 ]]; check "manager: five wrong passwords a minute, then 429 ($wp$rp)" $?

# [db] through the sandboxed helper (ionospotter-dbq): the LAN may search, the
# manager's questions need the manager
sleep 2.5                                    # the writer's next transaction
dc=$(curl -s "$M/api/db/counts")
ds=$(curl -s "$M/api/db/search?call=ok1mck")
d4=$(curl -s -o /dev/null -w '%{http_code}' "$M/api/db/search?call=*")
dp=$(curl -s -o /dev/null -w '%{http_code}' "$M/api/db/spot?id=1")
dm=$(curl -s -b "$T/jar" -H 'Sec-Fetch-Site: same-origin' "$M/api/db/spot?id=1")
dn=$(curl -s -o /dev/null -w '%{http_code}' "$M/api/db/drop")
di=$(curl -s "$M/api/db/info")
[[ $dc == '{"ok":true,"spots":'* && $ds == *'"OK1MCK"'* && $d4 == 400 && $dp == 403 &&
   $dm == '{"ok":true,'*'"spot":[['* && $dn == 404 && $di == *'"bytes_per_spot":'* ]]
check "db: /api/db/ — counts, a search by call, * refused (400), a spot's context for the manager only (403), unknown 404" $?
grep -q "dbq: public, sandbox: limits on" "$T/log" && grep -q "dbq: manager, sandbox: limits on" "$T/log"
check "log: both query helpers shut in (their sandbox's line)" $?

kill -TERM "$PID"
rc=0; wait "$PID" || rc=$?
[[ $rc == 0 ]]; check "SIGTERM stops it cleanly (exit 0, got $rc)" $?
grep -q "stopped" "$T/log"; check "log: stopped" $?
# [db] (on by default): every spot of the run in the state dir's spots.db,
# written at the stop; the totals in status.json while it ran
DB=$T/state/ionospotter/db/spots.db
dbq() { python3 -I -c "import sqlite3,sys; c=sqlite3.connect('file:'+sys.argv[1]+'?mode=ro', uri=True); print(c.execute(sys.argv[2]).fetchone()[0])" "$DB" "$1" 2>/dev/null; }
[[ $(dbq "SELECT count(*) FROM spots s JOIN calls c ON c.id=s.call_id WHERE c.call='OK1MCK'") -ge 1 &&
   $(dbq "SELECT count(*) FROM spots s JOIN calls c ON c.id=s.call_id JOIN dict m ON m.id=s.mode_id WHERE c.call='OK1RTY' AND m.name='RTTY'") -ge 1 &&
   $(dbq "SELECT sum(n_spots) FROM hourly") == $(dbq "SELECT count(*) FROM spots") ]]
check "db: the run's spots in spots.db (OK1MCK CW, OK1RTY RTTY), the hourly aggregate agrees" $?
ADB=$T/state/ionospotter/db/analysis.db
adbq() { python3 -I -c "import sqlite3,sys; c=sqlite3.connect('file:'+sys.argv[1]+'?mode=ro', uri=True); c.execute(\"ATTACH 'file:'||?||'?mode=ro' AS a\", (sys.argv[2],)); print(c.execute(sys.argv[3]).fetchone()[0])" "$DB" "$ADB" "$1" 2>/dev/null; }
[[ $(adbq "SELECT count(*) FROM a.spot_ctx x JOIN spots s ON s.id=x.spot_id JOIN calls c ON c.id=s.call_id JOIN dict e ON e.id=x.engine_id WHERE c.call='OK1MCK' AND e.name LIKE 'cw-%' AND x.score > 0") -ge 1 &&
   $(adbq "SELECT diff IS NULL AND origin='start' FROM a.config ORDER BY id LIMIT 1") == 1 &&
   $(adbq "SELECT count(*) FROM a.sessions WHERE t_end IS NULL OR version = ''") == 0 ]]
check "db: analysis.db — OK1MCK's context (its CW engine, score), the first start's config, every session ended" $?
[[ $(py 'd["db"]["spots"] >= 0, d["db"]["path"].endswith("/spots.db"), d["db"]["error"]') == "True True None" ]]
check "status: db — its totals, its file, no error" $?
[[ $(py 'd["db"]["candidates"] >= 0 and d["db"]["cand_folded"] >= 0') == True &&
   $(adbq "SELECT count(*) FROM a.sqlite_master WHERE name='candidates'") == 1 ]]
check "db: [db] candidates — counted in status.json, the table there" $?

# settings_from that does not hold this machine: read-only
H2=$((HTTP + 1))
printf '[radio]\ntype=mock\nrate=48000\n[bands]\nLF=138000 time,rate=192\n20m=14045500\n17m=18100000\n[feed]\nport=0\n[status]\nconsole_s=1\nhttp_port=%s\n[web]\nsettings_from=10.0.0.0/8\n[ntp]\nenabled=true\nport=%s\n' "$H2" $((GP + 11)) > "$T/ro.ini"
# … and as the systemd unit runs it (INVOCATION_ID): no console table
INVOCATION_ID=gate "$HL" --config "$T/ro.ini" > "$T/ro.log" 2>&1 &
P2=$!
for _ in $(seq 20); do curl -s -o /dev/null "http://127.0.0.1:$H2/status.json" && break; sleep 0.2; done
code=$(curl -s -o "$T/r.json" -w '%{http_code}' -d 'feed.call=X' "http://127.0.0.1:$H2/api/config")
gets=$(for e in api/config api/log api/spotters; do curl -s -o /dev/null -w '%{http_code} ' "http://127.0.0.1:$H2/$e"; done)
page=$(curl -s "http://127.0.0.1:$H2/")
pub=$(curl -s "http://127.0.0.1:$H2/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); print(d['host'] == '' and d['switches'] == {})")
sup=$(curl -s "http://127.0.0.1:$H2/status.json" | python3 -c "import json,sys; print(json.load(sys.stdin)['supervisor'])")
# the long-wave time signals (docs/TIMESIGNALS.md): the band, its stations, not for a stranger
ts=$(curl -s "http://127.0.0.1:$H2/status.json" | python3 -c "
import json,sys
d=json.load(sys.stdin); print(d['timesig']['on'], d['timesig']['band'], d['timesig']['stations'], [b.get('time_only', False) for b in d['bands']])")
ta=$(curl -s "http://127.0.0.1:$H2/api/time?hours=1" | python3 -c "
import json,sys
d=json.load(sys.stdin); print(d['on'], len(d['stations']), sum(s['rx'] for s in d['stations']), d['bands'][0]['rate'], d['coarse'], d['hist']['n'] >= 60)")
tx=$(curl -s -o /dev/null -w '%{http_code}' -H 'X-Forwarded-For: 198.51.100.7' "http://127.0.0.1:$H2/api/time")
# … what a decoder sees, and the NTP server (docs/NTP.md): nothing read yet, so leap 3, stratum 0; no addresses for a viewer
to=$(curl -s "http://127.0.0.1:$H2/api/time?scope=pcsk225" | python3 -c "
import json,sys
d=json.load(sys.stdin); print(d['station'], d['kind'], d['rx'], isinstance(d['frames'], list))"; curl -s "http://127.0.0.1:$H2/api/time?scope=x" | python3 -c "import json,sys; print(json.load(sys.stdin)['station'])")
tn=$(python3 - $((GP + 11)) <<'PY'
import socket, sys
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.settimeout(3)
s.sendto(bytes([0x23]) + bytes(47), ('127.0.0.1', int(sys.argv[1])))
d = s.recv(200); print(len(d), d[0], d[1], d[12:16].decode())
PY
)
tm=$(curl -s "http://127.0.0.1:$H2/api/time" | python3 -c "
import json,sys
d=json.load(sys.stdin); n=d['ntp']; print(n['up'], n['this_pc'], n['synced'], n['clients'], 'list' in n, d['avg']['state'])")
ti=$(curl -s "http://127.0.0.1:$H2/api/time?minute=1" | python3 -c "
import json,sys
d=json.load(sys.stdin); print(sorted(d), d['on'], isinstance(d['stations'], list))")
# the NCDXF beacons (docs/NCDXF.md): 17 m holds 18110 kHz; a slot of ten seconds measured, for a stranger once signed in
nx=$(curl -s -o /dev/null -w '%{http_code}' -H 'X-Forwarded-For: 198.51.100.7' "http://127.0.0.1:$H2/api/ncdxf")
nc=
for _ in $(seq 50); do
  nc=$(curl -s "http://127.0.0.1:$H2/api/ncdxf?t0=$(( $(date +%s) / 180 * 180 - 1620 ))&step=180&n=$(( 10 + SECONDS % 2 ))&call=oh2b" | python3 -c "
import json,sys
d=json.load(sys.stdin); print(d['on'], [b['band'] for b in d['bands']], d['band'], len(d['beacons']), d['one']['call'], list(d['one']['bands']), any(c in 'h-' for b in d['beacons'] for c in b['st']), d['off_at'] == '')")
  [[ $nc == *"True True" ]] && break; sleep 0.5
done
ns=$(curl -s "http://127.0.0.1:$H2/status.json" | python3 -c "
import json,sys
d=json.load(sys.stdin)['ncdxf']; print(d['on'], [b['khz'] for b in d['bands']])")
kill -TERM $P2; wait $P2 2>/dev/null
[[ $nc == "True ['17m'] 17m 18 OH2B ['17m'] True True" && $nx == 401 && $ns == "True [18110]" ]]
check "the NCDXF beacons: on the band that holds their frequency, a slot measured, a stranger signs in first ($nc; $nx; $ns)" $?
[[ $ti == "['on', 'stations'] True True" ]]; check "… the minute's symbols for its tape ($ti)" $?
[[ $to == $'pcsk225 frame True True\nNone' && $tn == "48 228 0 INIT" && $tm == "True True False 1 False place" ]]
check "… the palette's view of a station, the NTP server answers that it has no time yet ($to; $tn; $tm)" $?
[[ $code == 403 ]] && grep -q settings_from "$T/r.json"
check "settings: an address outside settings_from may not change them (403)" $?
[[ $gets == "403 403 403 " ]]; check "… nor read the config, the log or the LAN search (403 403 403)" $?
[[ $page != *tab-settings* && $page != *'data-pane="log"'* && $page != *'id="log"'* && $page == *tab-waterfall* ]]
check "… its page has no Settings and no Log, not even hidden" $?
[[ $pub == True ]]; check "… its status.json without the radio's address and the switches" $?
[[ $ts == "True LF 6 [True, False, False]" && $ta == "True 7 7 192000 False True" && $tx == 401 ]]
check "the time signals: a band of six stations at its own rate, /api/time, a stranger signs in first ($ts; $ta; $tx)" $?
[[ $sup == systemd ]] && grep -q "service: running under systemd .*console table off" "$T/ro.log" &&
  ! grep -q "band  mode  centre kHz" "$T/ro.log"
check "under systemd: supervisor \"systemd\", no console table" $?

printf '[bands]\n20m=14045500 psk\n' > "$T/bad.ini"
rc=0; "$HL" --config "$T/bad.ini" > "$T/bad.log" 2>&1 || rc=$?
[[ $rc == 2 ]] && grep -q '"psk"' "$T/bad.log"; check "a bad config stops the start: exit 2, the reason named" $?

# captured first: grep -q quitting early under pipefail failed the pipe (SIGPIPE)
sw=$("$HL" --list-switches); grep -q "^SKIM_V2_EDGE behaviour$" <<< "$sw"; check "--list-switches" $?
out=$("$HL" --check-config --config "$T/headless.ini" 2>&1); rc=$?
[[ $rc == 0 && $out == *"RX2    40m   7045.5 kHz  cw:v2,rtty"* && $out == *"telnet CW,RTTY,"* ]]
check "--check-config: fine, the bands listed" $?
printf '[bands]\n40m=7045500 rtty\n[feed]\nrtty=false\n' > "$T/cwonly.ini"
out=$("$HL" --check-config --config "$T/cwonly.ini" 2>&1); rc=$?
[[ $rc == 0 && $out == *"40m   7045.5 kHz  rtty"* && $out == *"telnet CW,FT8,"* ]]
check "--check-config: an RTTY-only band, [feed] rtty=false (RTTY off the telnet feed: the matrix from it)" $?
printf '[bands]\n40m=7045500\n[feed]\nrtty=maybe\n' > "$T/badbool.ini"
rc=0; "$HL" --check-config --config "$T/badbool.ini" > "$T/bad.log" 2>&1 || rc=$?
[[ $rc == 2 ]] && grep -q "rtty: true or false" "$T/bad.log"; check "[feed] rtty=maybe: exit 2" $?
rc=0; "$HL" --check-config --config "$T/none.ini" > /dev/null 2>&1 || rc=$?
[[ $rc == 2 && ! -e $T/none.ini ]]; check "--check-config on a missing file: exit 2, nothing written" $?
printf '[bands]\n20m=14045500 cw:deepcw\n' > "$T/dcw.ini"
out=$("$HL" --check-config --config "$T/dcw.ini" 2>&1); rc=$?
[[ $rc == 0 && $out == *"deepcw NOT AVAILABLE, those bands run v3: no model at"* ]]
check "--check-config: a DeepCW band without the model starts on v3, says why" $?

# ---- --fetch-deepcw-model ------------------------------------------------------------
M=$T/data/ionospotter/models/deepcw
rc=0; "$HL" --fetch-deepcw-model > "$T/f.log" 2>&1 || rc=$?
[[ $rc == 1 && ! -e $M ]] && grep -q "sha256 .*not installed" "$T/f.log"
check "--fetch-deepcw-model: the bad mirror refused (exit 1), nothing installed" $?
if [[ -n $have_model ]]; then
  rc=0; SKIM_DEEPCW_URL=file://$T/good "$HL" --fetch-deepcw-model > "$T/f.log" 2>&1 || rc=$?
  [[ $rc == 0 && $(sha256sum < "$M/model.onnx") == ef120799* && -f $M/model.onnx.json && -f $M/LICENSE ]] &&
    grep -q "AGPL-3.0-only" "$M/NOTICE" && grep -q "$C" "$M/NOTICE"
  check "--fetch-deepcw-model: the pinned model installed, LICENSE and NOTICE beside it" $?
  "$HL" --fetch-deepcw-model | grep -q "nothing to fetch"
  check "--fetch-deepcw-model: a model in place is not fetched again" $?
else
  echo "  skip --fetch-deepcw-model good path: no pinned model on this machine"
fi

# ---- --install-service / --uninstall-service (a fake systemctl logs its calls) -------
mkdir -p "$T/bin"
printf '#!/bin/sh\necho "$*" >> "%s/calls"\n' "$T" > "$T/bin/systemctl"
chmod +x "$T/bin/systemctl"
UNIT=$T/cfg/systemd/user/ionospotter.service
out=$(PATH=$T/bin:$PATH "$HL" --install-service --config "$T/headless.ini"); rc=$?
[[ $rc == 0 && -f $UNIT && -f $T/cfg/ionospotter/headless.env ]] &&
  grep -qx "ExecStart=\"$(readlink -f "$HL")\" --config \"$T/headless.ini\"" "$UNIT" &&
  grep -qx "EnvironmentFile=-$T/cfg/ionospotter/headless.env" "$UNIT" &&
  grep -qx "Restart=on-failure" "$UNIT" && grep -qx "RestartSec=60" "$UNIT" &&
  grep -qx "RestartPreventExitStatus=2" "$UNIT" && grep -qx "RestartForceExitStatus=75" "$UNIT" &&
  grep -qx "KillMode=process" "$UNIT" &&
  [[ $(cat "$T/calls") == "--user daemon-reload" ]] &&
  [[ $out == *"systemctl --user enable --now ionospotter"* ]]
check "--install-service: the unit (this binary, the config, restart policy, KillMode), headless.env, daemon-reload, nothing started" $?
echo "SKIM_X=1" >> "$T/cfg/ionospotter/headless.env"
out=$(PATH=$T/bin:$PATH "$HL" --install-service); rc=$?
[[ $rc == 0 && $out == *updated* && $out == *"(kept)"* ]] && grep -q SKIM_X "$T/cfg/ionospotter/headless.env" &&
  grep -qx "ExecStart=\"$(readlink -f "$HL")\"" "$UNIT"
check "--install-service again: the unit updated (default config), headless.env kept" $?
: > "$T/calls"
out=$(PATH=$T/bin:$PATH "$HL" --uninstall-service); rc=$?
[[ $rc == 0 && ! -e $UNIT && -f $T/cfg/ionospotter/headless.env ]] &&
  [[ $(cat "$T/calls") == $'--user disable --now ionospotter\n--user daemon-reload' ]]
check "--uninstall-service: stopped, disabled, removed; headless.env stays" $?

# ---- the radios on the LAN: a fake Red Pitaya that answers discovery "busy" -------
python3 - "$T/fakerp.port" <<'PY' &
import socket, sys, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("127.0.0.1", 0))
open(sys.argv[1], "w").write(str(s.getsockname()[1]))
s.settimeout(0.5)
end = time.time() + 60
while time.time() < end:
    try:
        d, a = s.recvfrom(2048)
    except socket.timeout:
        continue
    if d[:3] == b"\xef\xfe\x02":
        s.sendto(b"\xef\xfe\x03" + bytes([0, 0x11, 0x22, 0x33, 0x44, 0x55, 30, 6]) + b"R_PITAYA" + bytes([8]) + bytes(40), a)
PY
FAKE=$!
for _ in $(seq 50); do [[ -s $T/fakerp.port ]] && break; sleep 0.1; done
export SKIM_HPSDR_DISCOVER=127.0.0.1:$(cat "$T/fakerp.port")
out=$("$HL" --find-radios 2>&1)
[[ $out == *"127.0.0.1"*"R_PITAYA, 8 RX, busy"*"host=auto"* ]]; check "--find-radios: the radio, its address, busy" $?
# a first start with no config: the default written (the radio noted in it), host=auto
# finds the radio busy → it keeps running, tries again every minute, and its
# page says the receiver is offline because the radio is busy (no exit 3)
mkdir -p "$T/fresh"
HF=$((GP + 6))
XDG_CONFIG_HOME=$T/fresh timeout -s TERM 25 "$HL" --http-port $HF --status-every 0 > "$T/fresh.log" 2>&1 &
FPID=$!
for _ in $(seq 150); do grep -q "no free radio" "$T/fresh.log" && break; kill -0 $FPID 2>/dev/null || break; sleep 0.1; done
off=$(curl -s "http://127.0.0.1:$HF/status.json" | python3 -c "import json,sys; d=json.load(sys.stdin); o=d['offline']; print(d['streaming'], o['why'], o['since'] > 0)" 2>/dev/null)
alive=0; kill -0 $FPID 2>/dev/null && alive=1
kill -TERM $FPID 2>/dev/null; wait $FPID 2>/dev/null
F=$T/fresh/ionospotter/headless.ini
[[ $alive == 1 && -f $F ]] && grep -q ": stopped$" "$T/fresh.log" && grep -q "^#   127.0.0.1 .*R_PITAYA, 8 RX, busy" "$F" && grep -qx "host=auto" "$F" &&
  grep -qE "no free radio \(127\.0\.0\.1 busy\) .{1,3} trying again every minute" "$T/fresh.log" && [[ $off == "False busy True" ]]
check "first start: default ini (radio noted, host=auto), the busy radio found → keeps running, offline: busy ($off)" $?
kill $FAKE 2>/dev/null; wait $FAKE 2>/dev/null
export SKIM_HPSDR_DISCOVER=$NORADIO

# ---- an IonoSpotter sharing its IQ (docs/SHARE.md): listed, never taken by host=auto --
# a fake share: Pavel's reply to a plain discovery, busy + SKSH to an IonoSpotter's
# (SKRP) — idle by its own word; every start it gets is written down
python3 - "$T/fakesh.port" "$T/fakesh.starts" <<'PY' &
import socket, sys, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("127.0.0.1", 0))
open(sys.argv[1], "w").write(str(s.getsockname()[1]))
s.settimeout(0.5)
end = time.time() + 60
while time.time() < end:
    try:
        d, a = s.recvfrom(2048)
    except socket.timeout:
        continue
    if d[:3] == b"\xef\xfe\x02":
        r = bytearray(b"\xef\xfe\x02" + bytes([0, 0x13, 0x22, 0x33, 0x44, 0x55, 25, 1]) + b"R_PITAYA" + bytes([8]) + bytes(40))
        if d[4:8] == b"SKRP":
            r[2] = 3
            r[0x14:0x18] = b"SKSH"
            r[0x18] = 1; r[0x19] = 0; r[0x1A] = 0; r[0x1B] = 4
            r[0x1C:0x24] = bytes(range(0xB0, 0xB8))
            r[0x24:0x27] = bytes([0, 18, 0]); r[0x27] = 3
        s.sendto(bytes(r), a)
    elif d[:3] == b"\xef\xfe\x04" and len(d) > 3 and d[3] != 0:
        open(sys.argv[2], "a").write("start\n")
PY
FAKE=$!
for _ in $(seq 50); do [[ -s $T/fakesh.port ]] && break; sleep 0.1; done
export SKIM_HPSDR_DISCOVER=127.0.0.1:$(cat "$T/fakesh.port")
out=$("$HL" --find-radios 2>&1)
[[ $out == *"127.0.0.1"*"IonoSpotter 0.18.0 sharing its IQ"*"3 bands, 0 of 4 clients"* ]]
check "--find-radios: an IonoSpotter sharing its IQ, as such" $?
mkdir -p "$T/fresh-sh"
HF=$((GP + 7))
XDG_CONFIG_HOME=$T/fresh-sh timeout -s TERM 25 "$HL" --http-port $HF --status-every 0 > "$T/fresh-sh.log" 2>&1 &
FPID=$!
# (a dash of the log's comes out as "?" in the C locale)
for _ in $(seq 150); do grep -qE "sharing its IQ .{1,3} host=auto leaves it" "$T/fresh-sh.log" && break; kill -0 $FPID 2>/dev/null || break; sleep 0.1; done
sleep 1
alive=0; kill -0 $FPID 2>/dev/null && alive=1
kill -TERM $FPID 2>/dev/null; wait $FPID 2>/dev/null
[[ $alive == 1 && ! -s $T/fakesh.starts ]] && grep -qE "127\.0\.0\.1 is an IonoSpotter sharing its IQ .{1,3} host=auto leaves it" "$T/fresh-sh.log" &&
  [[ $(grep -cE "sharing its IQ .{1,3} host=auto leaves it" "$T/fresh-sh.log") == 1 ]]
check "host=auto: a share is said once and never started on" $?
kill $FAKE 2>/dev/null; wait $FAKE 2>/dev/null
export SKIM_HPSDR_DISCOVER=$NORADIO

# ---- CW v4 on the mock: both bands, the network built in, the compute check -------
# … and what a user's mock may send out (synthetic_mute; no SKIM_MOCK_OUT in this
# run): nothing, with every destination on. Each is a stand-in on one port, TCP
# and UDP, that writes down whoever comes
F4=$((GP + 8)) H4=$((GP + 9)) R4=$((GP + 38)) O4=$((GP + 39))
cat > "$T/out.py" <<'PY'
import select, socket, sys
t = socket.create_server(("127.0.0.1", int(sys.argv[1])))
u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); u.bind(("127.0.0.1", int(sys.argv[1])))
f = open(sys.argv[2], "a", buffering=1); f.write("ready\n")
while True:
    for s in select.select([t, u], [], [])[0]:
        if s is u: f.write("udp %r\n" % u.recv(2048)[:4])
        else:
            c = t.accept()[0]; c.settimeout(1)
            try: f.write("tcp %r\n" % c.recv(200)[:60])
            except OSError: f.write("tcp\n")
            c.close()
PY
python3 "$T/out.py" "$O4" "$T/out.txt" &
OUTPID=$!
for _ in $(seq 50); do [[ -s $T/out.txt ]] && break; sleep 0.1; done
cat > "$T/v4.ini" <<EOF
[radio]
type=mock
rate=96000
[bands]
20m=14045500 cw:v4
40m=7045500 cw:v4,wspr
[decode]
v4_workers=2
[station]
locator=JO70AB
[feed]
call=TEST
port=$F4
settle_nodict_s=0
rbn=CW,RTTY,FT8,FT4
pskreporter=CW,RTTY,WSPR
[rbn]
enabled=true
port=$R4
ft_port=$O4
ft_host=127.0.0.1
[ft8]
pskreporter=127.0.0.1:$O4
[wspr]
upload_url=http://127.0.0.1:$O4/
[aprsis]
enabled=true
call=OK1TST
server=127.0.0.1:$O4
[sondehub]
enabled=true
url=http://127.0.0.1:$O4
[ohfd_org]
enabled=true
url=http://127.0.0.1:$O4
[server]
enabled=true
url=ws://127.0.0.1:$O4/up
[status]
console_s=0
http_port=$H4
EOF
# the manager's password from the console, before the start (no setup code then)
spw=$(printf 'gate-secret-4\n' | XDG_STATE_HOME=$T/state4 "$HL" --set-password 2>&1)
[[ $spw == *"password is set"* && -f $T/state4/ionospotter/manager.pw && ! -e $T/state4/ionospotter/manager-setup.code ]]
check "--set-password: from stdin, no setup code left" $?
XDG_STATE_HOME=$T/state4 env -u SKIM_MOCK_OUT "$HL" --config "$T/v4.ini" > "$T/v4.log" 2>&1 &
P4=$!
g4= partial=
for _ in $(seq 50); do
  if { exec 4<>/dev/tcp/127.0.0.1/$F4; } 2>/dev/null; then break; fi
  sleep 0.2
done
if { true >&4; } 2>/dev/null; then
  printf 'TEST\r\n' >&4
  end=$((SECONDS + 120))
  while ((SECONDS < end)) && [[ -z $g4 ]]; do
    if feed_line 4; then [[ $line == *OK1MCK* ]] && g4=$line; fi
  done
  exec 4>&-
fi
echo "  v4 feed: ${g4:-nothing}"
[[ $g4 == "DX de TEST-#:"*OK1MCK*CW*CQ* ]]; check "v4: the mock's CQ is spotted on the feed by CW v4" $?
d4=$(curl -s "http://127.0.0.1:$H4/status.json")
py4() { python3 -c "import json,sys; d=json.loads(sys.argv[1]); print($1)" "$d4" 2>&1; }
[[ $(py4 '",".join(b["band"] + ":" + b["engine"] + ":" + b["engine_wanted"] for b in d["bands"])') == "20m:cw-v4.1:v4,40m:cw-v4.1:v4" ]]
check "v4: status — both bands run cw-v4.1" $?
[[ $(py4 'd["v4"]["running"], d["v4"]["workers"], d["v4"]["windows"] > 0, d["v4"]["error"], d["v4_guard"]["state"] in ("ok", "late", "paused")') == "True 2 True None True" ]]
check "v4: status — running on 2 workers, windows read, the load guard on" $?
for _ in $(seq 30); do
  d4=$(curl -s "http://127.0.0.1:$H4/status.json")
  [[ $(py4 'd["v4"]["bench_state"]') == done ]] && break
  sleep 0.5
done
[[ $(py4 'd["v4"]["bench_state"], d["v4"]["bench_wps"] > 0, d["v4"]["capacity"] > 0, d["v4"]["need"] == 300, d["v4"]["verdict"] in ("ok", "tight", "short")') == "done True True True True" ]]
check "v4: the compute check measured, a capacity, need 2 × 150 (no history), a verdict" $?
[[ -f $T/state4/ionospotter/v4-bench.ini ]]; check "v4: the measurement cached in the state dir" $?
code=$(curl -s -o /dev/null -w '%{http_code}' -H "Origin: http://evil.example" -X POST "http://127.0.0.1:$H4/api/v4bench")
[[ $code == 403 ]]; check "v4: /api/v4bench refused from another origin" $?
curl -s -c "$T/jar4" -H "Origin: http://127.0.0.1:$H4" -d 'action=login&password=gate-secret-4' "http://127.0.0.1:$H4/api/manager" > /dev/null
[[ $(curl -s -b "$T/jar4" -X POST "http://127.0.0.1:$H4/api/v4bench") == '{"ok":true,"state":"running","started":'* ]]
check "v4: /api/v4bench measures again for a manager" $?
grep -q "decode: CW v4 (DeepCW v2 narrow) on " "$T/v4.log"; check "v4: the log names what runs" $?
# the CQ above reached the telnet feed; nothing reached a service, and every place says why
mu=$(curl -s "http://127.0.0.1:$H4/status.json" | python3 -c "
import json,sys
d=json.load(sys.stdin); w='the test signal'
print(d['muted'].startswith(w), d['rbn'], d['pskreporter']['on'], d['wspr']['upload'], d['uplink']['on'], d['uplink']['why'].startswith(w),
      *(d[k]['state'] == 'off' and d[k]['why'].startswith(w) for k in ('aprsis', 'sondehub', 'ohfd_org')))" 2>&1)
[[ $mu == "True None False False False True True True True" ]]
check "the test signal: status.json — no RBN port, no upload, no Panorama, no igate, and why ($mu)" $?
! { exec 5<>/dev/tcp/127.0.0.1/$R4; } 2>/dev/null; check "the test signal: nobody listens on the RBN Aggregator's port" $?
ml=0; for w in "rbn:" "uploads:" "server:" "aprs-is: off" "sondehub: off" "ohfd.org: off"; do grep -q "$w.* the test signal (no radio) is never sent out" "$T/v4.log" || { ml=1; echo "  no line: $w"; }; done
check "the test signal: the log says it of each destination that is on" $ml
tries=$(grep -vc '^ready$' "$T/out.txt")
[[ $(cat "$T/out.txt") == ready && ! -e $T/state4/ionospotter/uplink.key ]]
check "the test signal: with every destination on, nothing left ($tries tries)" $?
kill $P4 $OUTPID 2>/dev/null; wait $P4 $OUTPID 2>/dev/null
out=$("$HL" --config "$T/v4.ini" --check-config 2>&1)
[[ $out == *"v4 DeepCW v2 narrow, built in, on "*"2 workers"* ]]; check "v4: --check-config names the network" $?

# ---- our own orphan: a run that died left the radio streaming to its port -------
# The fake radio streams to a port nothing listens on (the dead run's, noted in
# <state>/hpsdr-streams) and answers busy until a stop comes FROM that port.
python3 - "$T/orphan" "$((GP + 10))" <<'PY' &
import socket, sys, time, os
d = sys.argv[1]; os.makedirs(d, exist_ok=True)
orphan = int(sys.argv[2])              # the dead run's port: this gate's, free
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("127.0.0.1", 0))
s.setblocking(False)
target = ("127.0.0.1", orphan); seq = 0; log = open(d + "/events", "w", buffering=1)
open(d + "/ports", "w").write("%d %d" % (s.getsockname()[1], orphan))
end = time.time() + 40; nxt = time.time()
while time.time() < end:
    try:
        b, a = s.recvfrom(2048)
        if b[:3] == b"\xef\xfe\x02":
            s.sendto(b"\xef\xfe" + bytes([3 if target else 2]) + bytes([0, 0x11, 0x22, 0x33, 0x44, 0x55, 30, 6]) + b"R_PITAYA" + bytes([8]) + bytes(40), a)
        elif b[:4] == b"\xef\xfe\x04\x00":
            log.write("stop from %d%s\n" % (a[1], " (streaming there)" if target and a[1] == target[1] else ""))
            if target and a == target: target = None
        elif b[:4] == b"\xef\xfe\x04\x01":
            log.write("start from %d\n" % a[1]); target = a
        continue
    except BlockingIOError:
        pass
    if target and time.time() >= nxt:
        for _ in range(20):
            s.sendto(b"\xef\xfe\x01\x06" + seq.to_bytes(4, "big") + bytes(1024), target); seq += 1
        nxt = time.time() + 0.01
    else:
        time.sleep(0.001)
PY
FAKE=$!
for _ in $(seq 50); do [[ -s $T/orphan/ports ]] && break; sleep 0.1; done
read RPP ORPH < "$T/orphan/ports"
mkdir -p "$T/state/ionospotter"
echo "127.0.0.1 $ORPH" > "$T/state/ionospotter/hpsdr-streams"
export SKIM_HPSDR_DISCOVER=127.0.0.1:$RPP
mkdir -p "$T/orph"
XDG_CONFIG_HOME=$T/orph timeout -s TERM 12 "$HL" --http-port 0 --status-every 0 > "$T/orph.log" 2>&1 &
OPID=$!
for _ in $(seq 100); do grep -q "radio: streaming" "$T/orph.log" && break; sleep 0.1; done
sleep 1
NEWP=$(sed -n 's/^start from //p' "$T/orphan/events" | head -1)
grep -q "orphan stream is stopped" "$T/orph.log" && grep -q "radio: streaming" "$T/orph.log" &&
  grep -qx "stop from $ORPH (streaming there)" "$T/orphan/events" && [[ -n $NEWP && $NEWP != "$ORPH" ]] &&
  [[ $(cat "$T/state/ionospotter/hpsdr-streams") == "127.0.0.1 $NEWP" ]]
check "our orphan: the stop sent from its port, the radio started anew, the new stream noted" $?
kill -TERM $OPID 2>/dev/null; wait $OPID 2>/dev/null
grep -qx "stop from $NEWP (streaming there)" "$T/orphan/events" && [[ ! -e $T/state/ionospotter/hpsdr-streams ]]
check "a clean stop: the stop sent, the note gone" $?
# someone else's stream (it goes to another port, which is free here): never stopped
python3 -c "import socket,sys; s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.bind(('127.0.0.1',0)); s.sendto(bytes([0xEF,0xFE,4,1])+bytes(60),('127.0.0.1',$RPP)); print(s.getsockname()[1])" > "$T/orphan/other"
OTHER=$(cat "$T/orphan/other")
echo "127.0.0.1 $(( OTHER == 65535 ? 65534 : OTHER + 1 ))" > "$T/state/ionospotter/hpsdr-streams"
XDG_CONFIG_HOME=$T/orph timeout -s TERM 25 "$HL" --http-port 0 --status-every 0 > "$T/orph2.log" 2>&1 &
O2PID=$!
for _ in $(seq 150); do grep -q "no free radio" "$T/orph2.log" && break; kill -0 $O2PID 2>/dev/null || break; sleep 0.1; done
alive=0; kill -0 $O2PID 2>/dev/null && alive=1
kill -TERM $O2PID 2>/dev/null; wait $O2PID 2>/dev/null
[[ $alive == 1 ]] && grep -q ": stopped$" "$T/orph2.log" && grep -q "busy, not our orphan: no stream" "$T/orph2.log" &&
  ! grep -q "stop from $OTHER" "$T/orphan/events" && [[ ! -e $T/state/ionospotter/hpsdr-streams ]]
check "someone else's stream (a noted port it does not come to): left alone, the skimmer keeps running, the note gone" $?
kill $FAKE 2>/dev/null; wait $FAKE 2>/dev/null

# ---- a stream lost while we run, still ours: this process stalled ---------------
# (hra2 2026-11-24 07:37: out of memory, the client's watchdog judged the radio
# taken, the radio streamed on to the closed port, every restart gave up.) The
# fake radio goes quiet 2 s into the stream — the watchdog drops it — and on
# the search's discovery streams on to the old port, busy, as the radio did.
python3 - "$T/stall" <<'PY' &
import socket, sys, time, os
d = sys.argv[1]; os.makedirs(d, exist_ok=True)
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("127.0.0.1", 0))
s.setblocking(False)
target = None; seq = 0; log = open(d + "/events", "w", buffering=1)
open(d + "/port", "w").write("%d" % s.getsockname()[1])
end = time.time() + 30; nxt = time.time(); quiet_at = None; quiet = False; starts = 0
while time.time() < end:
    try:
        b, a = s.recvfrom(2048)
        if b[:3] == b"\xef\xfe\x02":
            if quiet:
                log.write("discovery while quiet: streaming on to %d\n" % target[1]); quiet = False
            s.sendto(b"\xef\xfe" + bytes([3 if target else 2]) + bytes([0, 0x11, 0x22, 0x33, 0x44, 0x55, 30, 6]) + b"R_PITAYA" + bytes([8]) + bytes(40), a)
        elif b[:4] == b"\xef\xfe\x04\x00":
            log.write("stop from %d%s\n" % (a[1], " (streaming there)" if target and a[1] == target[1] else ""))
            if target and a == target: target = None
        elif b[:4] == b"\xef\xfe\x04\x01":
            starts += 1; log.write("start from %d\n" % a[1]); target = a
            if starts == 1: quiet_at = time.time() + 2
        continue
    except BlockingIOError:
        pass
    if quiet_at and time.time() >= quiet_at:
        quiet_at = None; quiet = True; log.write("quiet\n")
    if target and not quiet and time.time() >= nxt:
        for _ in range(20):
            s.sendto(b"\xef\xfe\x01\x06" + seq.to_bytes(4, "big") + bytes(1024), target); seq += 1
        nxt = time.time() + 0.01
    else:
        time.sleep(0.001)
PY
FAKE=$!
for _ in $(seq 50); do [[ -s $T/stall/port ]] && break; sleep 0.1; done
export SKIM_HPSDR_DISCOVER=127.0.0.1:$(cat "$T/stall/port")
rm -f "$T/state/ionospotter/hpsdr-streams"
XDG_CONFIG_HOME=$T/orph timeout -s TERM 25 "$HL" --http-port 0 --status-every 0 > "$T/stall.log" 2>&1 &
SPID=$!
for _ in $(seq 150); do (( $(grep -c "radio: streaming" "$T/stall.log") >= 2 )) && break; kill -0 $SPID 2>/dev/null || break; sleep 0.1; done
P1ST=$(sed -n 's/^start from //p' "$T/stall/events" | sed -n 1p)
P2ST=$(sed -n 's/^start from //p' "$T/stall/events" | sed -n 2p)
grep -q "stream lost from 127.0.0.1" "$T/stall.log" && grep -q "orphan stream is stopped" "$T/stall.log" &&
  (( $(grep -c "radio: streaming" "$T/stall.log") >= 2 )) && kill -0 $SPID 2>/dev/null &&
  grep -qx "stop from $P1ST (streaming there)" "$T/stall/events" && [[ -n $P2ST && $P2ST != "$P1ST" ]]
check "a lost stream still coming to our port: stopped from it, the radio started anew, no exit 3" $?
kill -TERM $SPID 2>/dev/null; wait $SPID 2>/dev/null
kill $FAKE 2>/dev/null; wait $FAKE 2>/dev/null
export SKIM_HPSDR_DISCOVER=$NORADIO

if ((fails)); then
  echo "--- log"; cat "$T/log"
  [[ -f $T/v4.log ]] && { echo "--- v4 log"; cat "$T/v4.log"; }
  # the failed checks once more at the very end: meson --print-errorlogs
  # (and so CI) shows only the last 100 lines, after the logs above
  echo "--- failed"; printf '  FAIL %s\n' "${failed[@]}"
  echo "FAIL ($fails)"; exit 1
fi
echo "PASS"
