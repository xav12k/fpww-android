#!/bin/sh
# Links libmain.so for Android arm64: the converted game (objects made by the private pipeline) + what build_libs.sh made.
#   NDK=<ndk> sh tools/android/link_game.sh <libs folder> <objects folder> <out folder>
set -e
L=$1; OBJ=$2; OUT=$3; mkdir -p "$OUT"
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
ls "$OBJ"/*.o > "$OUT/objects.txt" 2>/dev/null || echo "no converted code: the game runs interpreted"
"$TC/clang++" --target=aarch64-linux-android29 -shared -fuse-ld=lld -o "$OUT/libmain.so" @"$OUT/objects.txt" \
  -Wl,--whole-archive "$L/libruntime.a" -Wl,--no-whole-archive "$L/libadrenotools.a" "$L/liblinkernsbypass.a" \
  -L"$L" -lSDL3 -lvulkan -landroid -llog -lz -lm -ldl -static-libstdc++ \
  -Wl,-Bsymbolic -Wl,--exclude-libs,ALL -Wl,-z,max-page-size=16384 -Wl,--pack-dyn-relocs=android -Wl,--no-undefined
rm "$OUT/objects.txt"
cp "$OUT/libmain.so" "$OUT/../libmain-symbols.so"                # with symbols, to read crash addresses
"$TC/llvm-strip" --strip-unneeded "$OUT/libmain.so"
cp "$L"/*.so "$OUT/"
ls -la "$OUT"
