#!/bin/sh
# Builds the PC (Linux x86-64) test program: the runtime with the interpreter and no lifted code, so the game's own x86
# code runs interpreted. Slow, but it needs no lifting, and it is the reference when lifted code misbehaves.
#   SDL=<SDL3 install> sh runtime/build_pc.sh    -> $OUT/fpww   (run: FPWW_GAME=<game folder> USF_HEADLESS=1 $OUT/fpww)
set -e
cd "$(dirname "$0")/.."
OUT=${OUT:-private/build}; SDL=${SDL:-/usr/local}; JOBS=${JOBS:-$(nproc)}
mkdir -p "$OUT/obj"
CF="-O2 -g -D_GNU_SOURCE -Wall -Wno-unused-parameter -Wno-bitwise-instead-of-logical -ffp-contract=off -fwrapv -fno-strict-aliasing -mllvm -fixup-byte-word-insts=0 -Iruntime/include -Iruntime/src -Iruntime/src/d3d9 -I$SDL/include"
export CF OUT
ls runtime/src/*.c runtime/src/d3d9/*.c ${EXTRA_SRC:-} | grep -v gpu_driver.c | xargs -P "$JOBS" -I{} sh -c 'o=$OUT/obj/$(basename "$1" .c).o; if [ ! -e "$o" ] || [ -n "$(find runtime "$1" -newer "$o" \( -name "*.h" -o -path "$1" \) -print -quit)" ]; then clang $CF -c "$1" -o "$o"; fi' _ {}
clang -no-pie -o "$OUT/fpww" "$OUT"/obj/*.o -L"$SDL/lib" -Wl,-rpath,"$SDL/lib" -lSDL3 -lm -lpthread -ldl
echo "built $OUT/fpww"
