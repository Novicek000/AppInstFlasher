#!/bin/sh
# Builds the helper for every CPU and packs dist/AppInstFlasher.zip.
# Needs: zig (0.13+), zip.   ZIG=/path/to/zig ./build.sh
set -e
cd "$(dirname "$0")"
ZIG=${ZIG:-zig}
SRC="src/main.c src/apk.c src/takeover.c src/display.c src/input.c src/ui.c src/third_party/miniz.c"
build() {   # folder, zig target
    mkdir -p "zip/aif/$1"
    # shellcheck disable=SC2086
    "$ZIG" cc -target "$2" -static -O2 -s -fno-sanitize=all -D_GNU_SOURCE \
        -Wall -Wno-unused-function -o "zip/aif/$1/aif" $SRC
}
build arm64  aarch64-linux-musl & a=$!
build arm    arm-linux-musleabi & b=$!
build x86_64 x86_64-linux-musl & c=$!
wait $a; wait $b; wait $c
chmod 755 zip/aif/*/aif zip/META-INF/com/google/android/update-binary
mkdir -p dist
rm -f dist/AppInstFlasher.zip
(cd zip && zip -qrX9 ../dist/AppInstFlasher.zip META-INF aif apk config.txt README.txt)
ls -l dist/AppInstFlasher.zip
