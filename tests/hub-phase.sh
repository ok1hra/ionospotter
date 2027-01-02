#!/usr/bin/env bash
# Hub phasing gate — a phased band decoded on a worker (2026-12-17, Dan: "v
# návrhu sdílení pásem na workery v síti je chyba, ignoruje fázování"). The
# hub runs the mock source with 20m on two antennas (ip=ab, the mock's
# second antenna: the station 3 dB weaker and 70° ahead on B, its own noise)
# passed to the worker "pc2", and 40m unphased, decoded here. The worker said
# ab=1: its fragment has 20m phased with the hub's [phase] and [phase.20m],
# both antennas come in one frame (hub.h SKIM_HD_HUB_F_AB — twice the Mb/s
# of an unphased band) and the worker phases the band channel by channel, as
# the hub would have: its status.json shows 20m phased, B there, the
# combiner updating; its spot of the band reaches the hub's /api/spots with
# what phasing gave (Φ dB, A|B %, how — SPOTX), the hub's own 40m without.
# The hub's page on it: its /api/phase is pc2's, a try and a Save on it run
# there, its waterfall's Σ is the band as pc2 combines it, its Statistics →
# Phasing keeps pc2's minutes. FT8 on both antennas merged ([phase] digital):
# pc2 decodes the three streams, each stream's cycle comes up (FT8X with its
# stream), the hub merges and counts them as pc2 does — status.json ft8
# rx[].div, its window's B against A, Statistics → Phasing's FT8 cycles.
#
#   hub-phase.sh <ionospotter>
set -uo pipefail
. "$(dirname "$0")/ports.sh"   # gate_ports: this gate's free ports

HL=$1
T=$(mktemp -d "${TMPDIR:-/tmp}/ionospotter-hub-phase.XXXXXX")
HPID= WPID=
cleanup() { for p in $HPID $WPID; do kill "$p" 2>/dev/null; done; rm -rf "$T"; }
trap cleanup EXIT

fails=0
check() {
  if [[ $2 == 0 ]]; then echo "  ok   $1"; else echo "  FAIL $1${3:+ (got: $3)}"; fails=$((fails + 1)); fi
}

R=$(gate_ports 8) || exit 1               # R … R+7, offsets below
HFEED=$R HHTTP=$((R + 1)) HUB=$((R + 2)) WHTTP=$((R + 4))
export SKIM_DISCOVERY_PORT=$((R + 5)) SKIM_SCP_URL=http://127.0.0.1:9/
export SKIM_EXTCMP_RBN=127.0.0.1:9 SKIM_PATT3CH_URL=http://127.0.0.1:9/ SKIM_NCDXF_URL=http://127.0.0.1:9/   # the shadows run by default: never the real RBN
unset SKIM_CW_ENGINE SKIM_DEEPCW_MODEL

mkdir -p "$T/h/cfg/ionospotter" "$T/w"
printf '# the hub'"'"'s MASTER.SCP\nOK1MCK\nOK1HUB\n' > "$T/h/cfg/ionospotter/master.scp"
cat > "$T/h/headless.ini" <<EOF
[radio]
type=mock
[bands]
40m=7045500 cw
20m=14045500 cw ft8 ip=ab @pc2
[phase]
mode=mrc
digital=merged
[phase.20m]
m1=3.00,45.0
[feed]
call=OK1HUB
port=$HFEED
settle_nodict_s=0
[hub]
name=central
port=$HUB
allow=127.0.0.0/8
[status]
console_s=0
http_port=$HHTTP
https_port=0
EOF
cat > "$T/w/headless.ini" <<EOF
[radio]
type=hub
host=127.0.0.1:$HUB
[hub]
name=pc2
port=0
[status]
console_s=0
http_port=$WHTTP
https_port=0
EOF

mlogin() {  # port jar
  curl -s -c "$2" -H "Origin: http://127.0.0.1:$1" -d 'action=login&password=gate-secret' \
    "http://127.0.0.1:$1/api/manager" > /dev/null
}
start() {  # dir — in the background, $! = its pid
  printf 'gate-secret\n' | XDG_STATE_HOME=$T/$1/state "$HL" --set-password > /dev/null 2>&1
  XDG_CONFIG_HOME=$T/$1/cfg XDG_DATA_HOME=$T/$1/data XDG_STATE_HOME=$T/$1/state \
    "$HL" --config "$T/$1/headless.ini" > "$T/$1/log" 2>&1 &
}
py() { python3 -c "import json,sys; d=json.loads(sys.argv[1]); print($2)" "$1" 2>&1; }

start h; HPID=$!
sleep 1
start w; WPID=$!
for _ in $(seq 100); do grep -q "hub: worker pc2 from 127.0.0.1 connected" "$T/h/log" && break; sleep 0.1; done
grep -q "hub: worker pc2 from 127.0.0.1 connected" "$T/h/log" && ! grep -q "takes one antenna only" "$T/h/log"
check "the hub takes a phased band named for a worker; pc2 takes both antennas" $?

# the worker's 20m phased: B there, the combiner updating (MRC: the hub's [phase] mode)
mlogin "$HHTTP" "$T/jarh"; mlogin "$WHTTP" "$T/jarw"
wph() { curl -s -b "$T/jarw" "http://127.0.0.1:$WHTTP/status.json" |
        python3 -c "import json,sys; d=json.load(sys.stdin); b=[x for x in d['bands'] if x['band']=='20m'][0]['phase']; print($1)" 2>&1; }
ok=1
for _ in $(seq 150); do
  [[ $(wph 'b is not None and b["mode"] == "mrc" and not b["b_missing"] and b["updates"] >= 2') == True ]] && { ok=0; break; }
  sleep 0.2
done
check "worker: 20m phased — MRC, B there, the combiner updating" $ok "$(wph b)"
# MRC of the station on A and 3 dB weaker on B, each antenna's own noise:
# +1.7 dB over A, measured on the worker's own CW marks and spaces — B is
# there, at the same instants as A
v=
for _ in $(seq 150); do
  v=$(wph '"%.2f" % b["meas_db"] if b["meas_db"] is not None else ""')
  [[ -n $v ]] && python3 -c "import sys; sys.exit(0 if 1.0 < float(sys.argv[1]) < 2.5 else 1)" "$v" && break
  sleep 0.2
done
python3 -c "import sys; sys.exit(0 if 1.0 < float(sys.argv[1]) < 2.5 else 1)" "${v:-0}"
check "… phasing measured on its keying: +${v:-?} dB over the better antenna (+1.7 to have)" $?
wcfg=$(curl -s -b "$T/jarw" "http://127.0.0.1:$WHTTP/api/phase?band=20m")
[[ $(py "$wcfg" 'd["phased"], d["mem"][0]') == "True [3.0, 45.0]" ]]
check "… with the hub's [phase.20m] (its memory M1)" $? "$(py "$wcfg" 'd.get("mem")')"

sh=$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/status.json")
v=$(py "$sh" '[(w["name"], w["ab"], w["bands"]) for w in d["hub"]["workers"]]')
[[ $v == "[('pc2', True, [1])]" ]]; check "hub status: pc2 takes both antennas of 20m" $? "$v"
[[ $(py "$sh" 'd["hub"]["workers"][0]["mbps"] > 7 and d["hub"]["workers"][0]["dropped"] == 0') == True ]]
check "… IQ at ~9.2 Mb/s (A and B, 12 bytes a frame at 96 kHz), nothing dropped" $? "$(py "$sh" 'd["hub"]["workers"][0]["mbps"]')"
v=
for _ in $(seq 60); do          # its STATUS every 10 s
  v=$(py "$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/status.json")" \
    '[b for b in d["hub"]["workers"][0]["status"]["bands"] if b["band"] == "20m"][0]["phase"]["mode"]')
  [[ $v == mrc ]] && break
  sleep 0.5
done
[[ $v == mrc ]]; check "… the worker's phasing in its status at the hub (the Status table's)" $? "$v"

# the spots: pc2's 20m with what phasing gave it, the hub's 40m without
got=
for _ in $(seq 100); do
  got=$(py "$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/api/spots")" \
    '[(x["band"], x["src"], x.get("phase") is not None, x.get("share_a") is not None, x.get("how")) for x in d["spots"] if x["call"] == "OK1MCK"]')
  [[ $got == *"('20m', 'pc2', True, True"* && $got == *"('40m', '', False, False, None)"* ]] && break
  sleep 1
done
[[ $got == *"('20m', 'pc2', True, True"* && $got == *"('40m', '', False, False, None)"* ]]
check "hub /api/spots: pc2's 20m spot with Φ dB, A|B % and how; the hub's own 40m unphased" $? "$got"
# MRC's A|B % is SNR_A : SNR_B — 1 : 0.49 = 67 %; A↔B the 70° the mock puts on B
sp=$(py "$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/api/spots")" \
  '[(x["share_a"], x["ab_deg"], x["how"]) for x in d["spots"] if x["call"] == "OK1MCK" and x["band"] == "20m"][0]')
python3 -c "import sys; a, deg, how = eval(sys.argv[1]); sys.exit(0 if 0.6 < a < 0.75 and abs(deg - 70) <= 10 and how == 'mrc' else 1)" "$sp"
check "… as the antennas give it: A|B 67 % (B 3 dB weaker), B 70° ahead, MRC" $? "$sp"

# the hub's page on pc2's phasing (docs/HUB.md "A phased band on a worker"):
# the waterfall's Φ panel asks the hub, the hub asks pc2 (PHW) and answers
# with pc2's own answer (PHJ)
hp() { curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/api/phase?band=20m&hz=14046500"; }
v=
for _ in $(seq 40); do
  v=$(py "$(hp)" 'd["phased"] and d["mode"] == "mrc" and d["mem"][0] == [3.0, 45.0] and d.get("chan") is not None')
  [[ $v == True ]] && break
  sleep 0.25
done
[[ $v == True ]]; check "hub /api/phase of 20m: pc2's own answer (MRC, M1, the tuned channel)" $? "$(hp | head -c 200)"
# a try on the hub's panel runs on pc2's pipelines
pp() { curl -s -b "$T/jarh" -H "Origin: http://127.0.0.1:$HHTTP" -d "$1" "http://127.0.0.1:$HHTTP/api/phase"; }
wp() { py "$(curl -s -b "$T/jarw" "http://127.0.0.1:$WHTTP/api/phase?band=20m")" "$1"; }
r=$(pp 'band=20m&mode=fixed&gain_db=2&phase_deg=30')
for _ in $(seq 40); do
  v=$(wp 'd["mode"], d["fixed_gain_db"], d["fixed_phase_deg"], d["live"]')
  [[ $v == "fixed 2.0 30.0 True" ]] && break
  sleep 0.25
done
[[ $v == "fixed 2.0 30.0 True" ]]; check "a try on the hub's panel (Fixed +2 dB 30°) runs on pc2" $? "$r / $v"
for _ in $(seq 20); do          # one question behind: pc2 answers each look
  v=$(py "$(hp)" 'd["mode"], d["fixed_gain_db"]')
  [[ $v == "fixed 2.0" ]] && break
  sleep 0.25
done
[[ $v == "fixed 2.0" ]]; check "… and the hub's panel shows it" $? "$v"
# Save: into the hub's config; pc2 takes it as configured, its own file untouched
r=$(pp 'band=20m&mode=fixed&gain_db=2.5&phase_deg=-20&m1=3.00,45.0&action=save')
grep -A4 '^\[phase.20m\]' "$T/h/headless.ini" | grep -q '^fixed_gain_db=2.50' && ! grep -q phase "$T/w/headless.ini"
check "… Save: the hub's [phase.20m] Fixed 2.5 dB, pc2's file untouched" $? "$r"
for _ in $(seq 40); do grep -q "the hub saved the fixed weight" "$T/w/log" && break; sleep 0.25; done
grep -q "phase: 20m .* the hub saved the fixed weight 2.50 dB -20.0" "$T/w/log"
check "… pc2 takes it as configured" $?
pp 'band=20m&mode=mrc' > /dev/null

# the hub's waterfall: a viewer of 20m's Σ gets the band as pc2 combines it
# (its coefficients, PHC — the log says so), one of A or B the antenna alone
if command -v node > /dev/null; then
  wf=$(node --experimental-websocket "$(dirname "$0")/hub-phase-wf.js" "$HHTTP" 1 14046500 2> /dev/null)
  python3 -c "import json,sys; d=json.loads(sys.argv[1]); sys.exit(0 if min(d['s'], d['a'], d['b']) >= 40 else 1)" "$wf" &&
    grep -q "phase: 20m .* this waterfall's .* is the worker's combination" "$T/h/log"
  check "hub waterfall 20m: Σ is pc2's combination (its coefficients), A and B alone" $? "$wf"
else
  echo "  skip hub waterfall's Σ (no node)"
fi
! grep -q "watchdog" "$T/h/log"; check "… the hub's own watchdog leaves pc2's band alone" $?

# the phasing history: pc2's minutes in the hub's Statistics → Phasing (PHS)
v=
for _ in $(seq 100); do
  v=$(py "$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/api/phase_hist?band=20m&hours=1")" \
    'len([x for x in d.get("sum", {}).get("gain_db", []) if x is not None])')
  [[ $v =~ ^[1-9] ]] && break
  sleep 1
done
[[ $v =~ ^[1-9] ]]; check "hub Statistics → Phasing: pc2's minutes of 20m ($v)" $? "$v"
# all bands side by side (the page's default view): the phased bands only,
# their channels averaged into the columns asked, rows of the quiet
# channels' drop (pc2 writes them so; quiet 1)
v=$(py "$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/api/phase_hist?band=all&hours=1&cols=64")" \
  '[(b["band"], b["h"]["nchan"] <= 64, b["h"]["rows"] > 0, 1 in b["h"]["quiet"]) for b in d["bands"]]')
[[ $v == "[('20m', True, True, True)]" ]]
check "… every band side by side: 20m alone (40m is not phased), ≤ 64 columns, the quiet channels' rows" $? "$v"

# FT8 merged on pc2: the hub merges its three streams' cycles itself
f8() { curl -s -b "$1" "http://127.0.0.1:$2/status.json" |
       python3 -c "import json,sys; d=json.load(sys.stdin)['ft8']; r=[x for x in d['rx'] if x['band']=='20m'][0]; s=[x for x in d['dials'] if x['band']=='20m' and x['mode']=='FT8'][0]; print($3)" 2>&1; }
v=
for _ in $(seq 120); do
  v=$(f8 "$T/jarh" "$HHTTP" 'r["div"] is not None and r["div"]["mode"] == "merged" and r["div"]["cycles"] >= 1')
  [[ $v == True ]] && break
  sleep 0.5
done
# (the mock's air has no FT8 station: the window's B against A is none —
# the hub's the same as pc2's)
hc=$(f8 "$T/jarh" "$HHTTP" 'r["div"]["cycles"], s.get("win_ba_db")')
wc=$(f8 "$T/jarw" "$WHTTP" 'r["div"]["cycles"], s.get("win_ba_db")')
python3 -c "import sys; (h, hw), (w, ww) = sys.argv[1].split(), sys.argv[2].split(); sys.exit(0 if 1 <= int(h) <= int(w) and hw == ww else 1)" "$hc" "$wc"
check "hub FT8 on pc2's 20m merged: cycles all three decoded, the window measured — as pc2's own" $? "$hc / $wc"
v=$(py "$(curl -s -b "$T/jarh" "http://127.0.0.1:$HHTTP/api/phase_hist?digi=1&hours=1")"   '[b["ft8"]["cycles"] for b in d["bands"] if b["band"] == "20m"]')
[[ $v =~ ^\[[1-9] ]]; check "… kept in the hub's Statistics → Phasing ($v FT8 cycles)" $? "$v"

kill "$WPID" "$HPID"; wait "$WPID" "$HPID" 2>/dev/null; WPID= HPID=
if ((fails)); then
  echo "hub-phase: $fails FAILED"
  echo "--- hub log"; tail -n 25 "$T/h/log"; echo "--- worker log"; tail -n 25 "$T/w/log"
  exit 1
fi
echo "hub-phase: all passed"
