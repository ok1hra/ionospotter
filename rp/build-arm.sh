#!/bin/sh
# build-arm.sh SRC.c OUT — a static armhf binary for the Red Pitaya (Alpine,
# musl — so static glibc, no shared libs) in a debian:12 podman container.
# The toolchain image is built once and cached as ionospotter-rp-cross.
set -eu
src=$(realpath "$1"); out=$(realpath -m "$2")
if ! podman image exists localhost/ionospotter-rp-cross; then
  podman build -t ionospotter-rp-cross - <<'DOCKER'
FROM docker.io/library/debian:12
RUN apt-get update && apt-get install -y --no-install-recommends gcc-arm-linux-gnueabihf libc6-dev-armhf-cross && rm -rf /var/lib/apt/lists/*
DOCKER
fi
# the whole tree: the agent includes src/engine/phase2x2.h
top=$(realpath "$(dirname "$0")/..")
case $src in "$top"/*) rel=${src#"$top"/} ;; *) echo "build-arm.sh: $src is outside $top" >&2; exit 2 ;; esac
podman run --rm -v "$top":/src:ro,Z -v "$(dirname "$out")":/out:Z ionospotter-rp-cross \
  arm-linux-gnueabihf-gcc -O2 -Wall -Wextra -static -march=armv7-a -mfpu=neon -mfloat-abi=hard -s \
  -o "/out/$(basename "$out")" "/src/$rel" -lm
