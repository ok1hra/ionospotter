#!/bin/bash
# panorama-check.sh — is an IonoSpotter Panorama served as it should be
# (docs/SERVER.md "Install", "Moving to another name")? Looks from outside
# only: the certificate, the page, the stations' uplink, telnet, the manager's
# page shut. Nothing is changed. Since 0.21.1 the page's data come after a
# visitor's callsign: CALL=OK1XYZ in the environment signs in with it (it goes
# into the Panorama's log of visitors) and looks at them too.
#
#   tools/panorama-check.sh HOST              as the DNS has it
#   tools/panorama-check.sh HOST IP           before the DNS says so: HOST at IP
#   tools/panorama-check.sh HOST[:PORT] IP OLDHOST:PORT   … and the address of
#                                             before still takes the stations
# Exit 0 = everything holds. Copyright (C) 2026 Dan Pech OK1HRA. GPL-3.0-or-later.
set -u
[[ ${1:-} =~ ^[A-Za-z0-9.-]+(:[0-9]+)?$ ]] || { sed -n '2,15s/^# \{0,1\}//p' "$0"; exit 2; }
H=${1%%:*} P=443 IP=${2:-} OLD=${3:-} TP=${TELNET_PORT:-7300} bad=0
[[ $1 == *:* ]] && P=${1##*:}
B=https://$H; [[ $P == 443 ]] || B+=:$P
ask=(curl -sS --max-time 8)
[[ -n $IP ]] && ask+=(--resolve "$H:$P:$IP" --resolve "$H:80:$IP")

ok() { printf '  ok      %s\n' "$1"; }
no() { printf '  NOT OK  %s\n' "$1"; bad=$((bad + 1)); }
is() { if [[ $1 == 0 ]]; then ok "$2"; else no "$2${3:+ — $3}"; fi; }

# the first message of an uplink: the Panorama's challenge (URL, more of curl)
challenge() {
  "${ask[@]}" --http1.1 --max-time 3 -N -H 'Connection: Upgrade' -H 'Upgrade: websocket' -H 'Sec-WebSocket-Version: 13' \
    -H 'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==' -H 'Sec-WebSocket-Protocol: ionospotter-up.1' "$1" 2>&1 | tr -d '\0' | grep -a -q '"t":"challenge"'
}

now=$(getent ahostsv4 "$H" | awk '{print $1; exit}')
echo "$B — the DNS: ${now:-no address}${IP:+, asked at $IP}"
[[ -z $IP || $now == "$IP" ]] || echo "  note    the DNS does not point there yet"
IP=${IP:-$now}

e=$("${ask[@]}" -o /dev/null "$B/" 2>&1); cert=$?
is $cert "the certificate is $H's and a browser takes it" "${e%%$'\n'*}"
end=$(echo | timeout 8 openssl s_client -connect "$IP:$P" -servername "$H" 2>/dev/null | openssl x509 -noout -enddate 2>/dev/null)
[[ $cert == 0 && -n $end ]] && (( $(date -d "${end#*=}" +%s) - $(date +%s) > 14 * 86400 )); is $? "… for 14 days at least${end:+ (${end#*=})}"
page=$("${ask[@]}" -k "$B/" 2>&1); [[ $page == *"<title>IonoSpotter Panorama"* ]]; is $? "the page is the Panorama's" "another program answers there"
if [[ $P == 443 ]]; then
  r=$("${ask[@]}" -o /dev/null -w '%{http_code} %{redirect_url}' "http://$H/" 2>&1); [[ $r == "301 https://$H/" ]]; is $? "http:// goes to https://" "$r"
fi
st=$("${ask[@]}" -k "$B/api/stations" 2>&1)
if [[ $st == '{"error":"login"}' ]]; then
  ok "no data before a visitor's callsign"
  if [[ -n ${CALL:-} ]]; then
    r=$("${ask[@]}" -k -D - -H "Origin: $B" --data-urlencode "call=$CALL" "$B/api/visitor" 2>&1 | tr -d '\r')
    ck=$(sed -n 's/^set-cookie: \(skpv=[^;]*\);.*; Secure.*/\1/Ip' <<< "$r")
    [[ -n $ck ]]; is $? "signed in as $CALL, the cookie for https alone" "$(tail -1 <<< "$r")"
    st=$("${ask[@]}" -k -b "$ck" "$B/api/stations" 2>&1)
  fi
fi
if [[ $st == '{"error":"login"}' ]]; then
  echo "  note    CALL=YOURCALL $0 … looks at the stations and the telnet address behind it too"
else
  at=$(grep -o '"telnet_at":"[^"]*"' <<< "$st" | cut -d'"' -f4)
  [[ $st == '{"name":'* ]]; is $? "/api/stations answers ($(grep -o '"since":' <<< "$st" | wc -l) stations online)" "${st:0:100}"
  [[ $at == "$H:$TP" ]]; is $? "it gives its telnet as $H:$TP" "it says '${at:-nothing}': $H first in [server] host"
fi
challenge "$B/up"; is $? "wss://${B#https://}/up: the stations' uplink answers" "no challenge"
for p in /admin.html /admin.js /api/admin/state; do
  c=$("${ask[@]}" -k -o /dev/null -w '%{http_code}' "$B$p" 2>&1); [[ $c == 403 || $c == 404 ]]; is $? "$p is shut from outside ($c)"
done
g=$(timeout 5 bash -c 'exec 3<>"/dev/tcp/$1/$2" && timeout 2 cat <&3' _ "$IP" "$TP" 2>/dev/null | tr -d '\0')
[[ $g == "IonoSpotter Panorama"* || $g == *"every station's spots"* ]]; is $? "telnet $H $TP greets as the Panorama" "${g:-nothing answers}"
if [[ -n $OLD ]]; then
  ask+=(--resolve "$OLD:$IP"); challenge "https://$OLD/up"; is $? "wss://$OLD/up: the stations of before still connect" "no challenge"
fi
if [[ $bad == 0 ]]; then echo "all of it holds"; else echo "$bad not as it should be"; exit 1; fi
