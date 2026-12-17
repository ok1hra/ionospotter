#!/usr/bin/env bash
# tools/board-facts.sh HOST OUTDIR — what a board is, read over ssh and
# nothing written on it (docs/BOARDS.md "Live checks", step 1).
#
# For a board IonoSpotter has not met yet (the TRX-duo): the Zynq's id, the
# EEPROM (all 8 kB, and the hw_rev the U-Boot environment holds), the image,
# its apps and start scripts, fventuri's /tmp/needs-reboot, the watchdog,
# the XADC, the network, the FPGA manager, what runs. Every command only
# reads: cat, ls, od, devmem (a read of SLCR PSS_IDCODE), fw_printenv,
# dmesg, ps. ssh asks for the root password itself (typed, never stored);
# the board's host key goes to OUTDIR/known_hosts, not to ~/.ssh.
#
# Out: OUTDIR/facts.txt (everything), OUTDIR/eeprom-<n>.bin (the raw dump),
# and a summary of what decides the board on the terminal.
set -u
HOST=${1:?HOST}
OUT=${2:?OUTDIR}
mkdir -p "$OUT"
SSH=(ssh -o UserKnownHostsFile="$OUT/known_hosts" -o StrictHostKeyChecking=accept-new
     -o PubkeyAuthentication=no -o ConnectTimeout=10 "root@$HOST")

remote='
set +e
sec() { echo; echo "== $1"; }
sec uname;      uname -a
sec image;      cat /etc/alpine-release 2>/dev/null; grep PRETTY /etc/os-release 2>/dev/null
sec hostname;   hostname
sec idcode;     devmem 0xF8000530 32 2>&1
sec soc_id;     cat /sys/devices/soc0/family /sys/devices/soc0/revision /sys/devices/soc0/soc_id 2>&1
sec hw_rev;     fw_printenv -n hw_rev 2>&1
sec env;        fw_printenv 2>&1 | head -40
sec eeprom
for e in /sys/bus/i2c/devices/*-0050/eeprom; do
  [ -r "$e" ] || continue
  echo "@@ $e"; od -An -tx1 -v "$e" | head -n 512; echo "@@ end"
done
sec mounts;     cat /proc/mounts | grep -E "mmcblk|media"
sec card;       for d in /media/mmcblk0p1 /media/mmcblk0; do [ -d $d ] && ls -la $d $d/apps 2>&1; done
sec start;      for f in /media/mmcblk0p1/start.sh /media/mmcblk0p1/start.sh.* ; do [ -f "$f" ] && { echo "-- $f"; cat "$f"; }; done
sec apps;       for f in /media/mmcblk0p1/apps/*/start.sh /media/mmcblk0p1/apps/*/*.bit; do [ -e "$f" ] && ls -la "$f"; done
sec app-start;  for f in /media/mmcblk0p1/apps/*/start.sh; do [ -f "$f" ] && { echo "-- $f"; cat "$f"; }; done
sec apkovl;     ls -la /media/mmcblk0p1/*.apkovl.tar.gz 2>&1; cat /etc/lbu/lbu.conf 2>&1 | grep -v "^#"
sec needs-reboot; [ -e /tmp/needs-reboot ] && { echo YES; ls -la /tmp/needs-reboot; } || echo no
sec watchdog;   ls -la /dev/watchdog* 2>&1
for d in /sys/class/watchdog/watchdog*; do for k in identity timeout nowayout state status; do [ -r $d/$k ] && echo "$d/$k $(cat $d/$k)"; done; done
grep -o "[^ ]*wdt[^ ]*\|nowayout[^ ]*" /proc/cmdline
# does the kernel let the Zynq SWDT reset the board? (agent 0.12 sets RSTEN itself where not)
for n in /proc/device-tree/amba/watchdog@*; do [ -d "$n" ] && { [ -e "$n/reset-on-timeout" ] && echo "$n reset-on-timeout" || echo "$n interrupt-only"; }; done
sec cmdline;    cat /proc/cmdline
sec xadc
for d in /sys/bus/iio/devices/iio:device*; do
  echo "$d $(cat $d/name 2>/dev/null)"
  for k in in_temp0_raw in_temp0_offset in_temp0_scale; do [ -r $d/$k ] && echo "  $k $(cat $d/$k)"; done
done
sec fpga;       ls -la /dev/xdevcfg 2>&1; for d in /sys/class/fpga_manager/*; do [ -d $d ] && echo "$d $(cat $d/name 2>/dev/null) $(cat $d/state 2>/dev/null)"; done
cat /sys/devices/soc0/*/prog_done 2>/dev/null
sec net;        ip -o link 2>&1; ip -o addr 2>&1
sec dmesg;      dmesg 2>/dev/null | grep -i -E "phy|macb|eth|xdevcfg|fpga|wdt|watchdog|xadc|i2c|eeprom|at24" | tail -60
sec cpu;        grep -E "model name|Hardware|Revision|processor" /proc/cpuinfo; free
sec ps;         ps 2>/dev/null || ps w
sec listen;     netstat -lnup 2>/dev/null || ss -lnup 2>/dev/null
'
echo "board-facts: $HOST — ssh asks for the root password (reads only)"
if ! "${SSH[@]}" "sh -s" <<< "$remote" > "$OUT/facts.txt" 2> "$OUT/ssh.err"; then
  echo "board-facts: ssh failed — $(tail -2 "$OUT/ssh.err")"; exit 1
fi

# the raw EEPROM(s) out of the od lines
awk -v out="$OUT" '/^@@ end/{f=0; next} /^@@ /{n++; f=1; next} f{print > (out "/eeprom-" n ".hex")}' "$OUT/facts.txt"
for h in "$OUT"/eeprom-*.hex; do
  [[ -f $h ]] || continue
  python3 -I -c 'import sys; open(sys.argv[2], "wb").write(bytes.fromhex(open(sys.argv[1]).read()))' "$h" "${h%.hex}.bin" && rm "$h"
done

sec() { awk -v s="== $1" '$0==s{f=1; next} /^== /{f=0} f' "$OUT/facts.txt"; }
id=$(sec idcode | grep -o '0x[0-9A-Fa-f]*' | head -1)
# no devmem in busybox (fventuri's image): the kernel's soc_id = PSS_IDCODE 16:12
[[ -z $id ]] && sid=$(sec soc_id | grep -o '^0x[0-9A-Fa-f]*' | tail -1) && [[ -n $sid ]] && id=$(printf '0x%08x' $(( (sid & 0x1f) << 12 )))
part=?; [[ -n $id ]] && case $(( (id >> 12) & 0x1f )) in 2) part=xc7z010 ;; 7) part=xc7z020 ;; *) part="other ($(( (id >> 12) & 0x1f )))" ;; esac
echo "  Zynq        ${id:-?} → $part"
echo "  hw_rev      $(sec hw_rev | head -1)"
for b in "$OUT"/eeprom-*.bin; do
  [[ -f $b ]] && echo "  EEPROM      ${b##*/}: $(stat -c %s "$b") B, $(tr -c '[:print:]' '\n' < "$b" | grep -E '^.{6,}' | grep -m3 -E 'hw_rev|STEM|=' | tr '\n' ' ')"
done
echo "  hostname    $(sec hostname | head -1)"
echo "  image       $(sec image | head -1)"
echo "  apps        $(sec apps | grep -o 'apps/[^/]*' | sort -u | cut -d/ -f2 | tr '\n' ' ')"
echo "  needs-reboot $(sec needs-reboot | head -1)"
echo "  watchdog    $(sec watchdog | grep -E 'identity|nowayout|reset-on-timeout|interrupt-only' | awk '{print $NF}' | tr '\n' ' ')"
echo "  XADC        $(sec xadc | grep -c in_temp0_raw) temperature channel(s)"
echo "board-facts: everything in $OUT/facts.txt"
