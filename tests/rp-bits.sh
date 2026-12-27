#!/usr/bin/env bash
# rp-bits gate: the bitstreams this build ships (docs/BOARDS.md, F8).
#
#   tests/rp-bits.sh SRCDIR BUILDDIR
#
# Every file rp/agent/boards.h names (a board's bitstream, its fast variant)
# is in fpga/bin with its .sha256, the hash holds, nothing else lies there
# unnamed, the build has each one byte for byte (meson's configure_file —
# rp_manage takes them from beside the binary), and the AppImage's
# inside.sh copies them all (its glob). A bitstream rebuilt without its
# .sha256, a board added to the table without its file, or a .bit left in
# fpga/bin that no board takes fails here, not on a manager's Install.
set -u
SRC=$1 B=$2
fails=0
check() { if [[ $2 == 0 ]]; then echo "ok   $1"; else echo "FAIL $1"; fails=$((fails + 1)); fi; }

named=$(grep -o '"ionospotter_rp_[a-z0-9_]*\.bit"' "$SRC/rp/agent/boards.h" | tr -d '"' | sort -u)
[[ $(wc -w <<< "$named") -ge 5 ]]; res=$?
check "boards.h names $(wc -w <<< "$named") bitstreams: $(echo $named)" $res

for f in $named; do
  bin=$SRC/fpga/bin/$f
  [[ -s $bin && -s $bin.sha256 ]]; check "$f: in fpga/bin with its .sha256" $?
  [[ -s $bin.sha256 ]] || continue
  read -r sum name < "$bin.sha256"
  [[ $name == "$f" ]]; check "$f.sha256 names $f (not a path: '$name')" $?
  [[ $(sha256sum "$bin" | cut -c1-64) == "$sum" ]]; check "$f: its sha256 holds" $?
  cmp -s "$bin" "$B/$f"; check "$f: in the build, byte for byte" $?
  [[ $f == ionospotter_rp_*.bit ]]; check "$f: taken by inside.sh's ionospotter_rp_*.bit" $?
done

# nothing in fpga/bin that no board takes (an old name would ship unused)
for bin in "$SRC"/fpga/bin/*.bit; do
  f=${bin##*/}
  grep -qx "$f" <<< "$named"; check "fpga/bin/$f: a board's (boards.h)" $?
done
grep -q 'b/ionospotter_rp_\*\.bit' "$SRC/packaging/appimage/inside.sh"
check "inside.sh copies b/ionospotter_rp_*.bit into the AppImage" $?

echo "rp-bits: $fails failed"
exit $((fails > 0))
