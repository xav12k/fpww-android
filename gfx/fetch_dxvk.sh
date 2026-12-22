#!/bin/sh
# Fetches the DXVK source (dxvk-native 1.9.2b patched for mobile GPUs, zlib licence) from ttom795/Skyrim_Android at a
# fixed commit into the folder given, and applies the fixes gfx/patches/*.patch.   usage: sh gfx/fetch_dxvk.sh <dir>
set -e
PIN=93a5eb5ed58044bab52778bc7a74394a8a971e1e
OUT=${1:?folder}
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d)
git init -q "$T/r"
git -C "$T/r" fetch -q --depth 1 https://github.com/ttom795/Skyrim_Android.git $PIN
git -C "$T/r" checkout -q FETCH_HEAD -- android/app/jni/dxvk
rm -rf "$OUT"; mkdir -p "$(dirname "$OUT")"
mv "$T/r/android/app/jni/dxvk" "$OUT"
rm -rf "$T"
for p in "$HERE"/patches/*.patch; do [ -e "$p" ] && patch -s -p1 -d "$OUT" < "$p"; done
cp "$HERE"/generated/*.h "$OUT/generated/"      # the shaders the patches add: glslangValidator -V --vn <name>
echo "DXVK source in $OUT"
