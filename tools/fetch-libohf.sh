#!/usr/bin/env bash
# Fetch open-hf-2800's C ABI SDK (libohf, Jason Milldrum NT7S, MIT) for
# ionospotter-ohf-ref and the gate ohf-ref: the C port against upstream's own
# Rust modem. A reference only — IonoSpotter never links it, never ships it.
#
#   tools/fetch-libohf.sh [DIR]     (default /var/tmp/skimmer-iq/libohf/<version>)
#
# The release asset is pinned by its sha256 (upstream's SHA256SUMS.txt of the
# release); a new version = a new VER and SHA here, and the bench's ABI check
# (ohf_ref.c LIBOHF_ABI) and default path.
set -euo pipefail
VER=0.6.1-beta.3
SHA=cbf748a320e19d5ce06a1d424060cc81e5af13812b1f877746fc2d92074bb2f5
ASSET=open-hf-2800-$VER-linux-x86_64-sdk.tar.gz    # "-sdk-linux-x86_64" until 0.5.4
URL=https://github.com/NT7S/open-hf-2800/releases/download/v$VER/$ASSET
DIR=${1:-/var/tmp/skimmer-iq/libohf/$VER}
[ "$(uname -m)" = x86_64 ] || { echo "the pinned SDK is linux-x86_64 only" >&2; exit 1; }
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
curl -fsSL --max-time 300 -o "$T/$ASSET" "$URL"
echo "$SHA  $T/$ASSET" | sha256sum -c --quiet
mkdir "$T/x"
tar -xzf "$T/$ASSET" -C "$T/x"
SRC="$T/x/${ASSET%.tar.gz}"
[ -f "$SRC/lib/libohf.so" ] && [ -f "$SRC/include/ohf.h" ] || { echo "no lib/libohf.so in $ASSET" >&2; exit 1; }
mkdir -p "$DIR"
cp -a "$SRC/." "$DIR/"
echo "libohf $VER in $DIR — ionospotter-ohf-ref and 'meson test ohf-ref' find it there"
