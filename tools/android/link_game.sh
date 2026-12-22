#!/bin/sh
# Links libmain.so for Android arm64: the converted game (objects made by the private pipeline) + what build_libs.sh made.
#   NDK=<ndk> sh tools/android/link_game.sh <libs folder> <objects folder> <out folder>
set -e
L=$1; OBJ=$2; OUT=$3; mkdir -p "$OUT"
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
ls "$OBJ"/*.o > "$OUT/objects.txt" 2>/dev/null || echo "no converted code: the game runs interpreted"
# only what Android looks up by name is visible: SDL's entry point and the functions Java calls
echo '{ global: SDL_main; JNI_OnLoad; Java_*; local: *; };' > "$OUT/exports.txt"
"$TC/clang++" --target=aarch64-linux-android29 -shared -fuse-ld=lld -o "$OUT/libmain.so" @"$OUT/objects.txt" \
  -Wl,--whole-archive "$L/libruntime.a" -Wl,--no-whole-archive "$L/libadrenotools.a" "$L/liblinkernsbypass.a" \
  -L"$L" -lSDL3 -lvulkan -landroid -llog -lz -lm -ldl -static-libstdc++ \
  -Wl,-Bsymbolic -Wl,--version-script="$OUT/exports.txt" -Wl,-z,max-page-size=16384 -Wl,--pack-dyn-relocs=android -Wl,--no-undefined
rm "$OUT/objects.txt" "$OUT/exports.txt"
for f in SDL_main nativeSetPad nativeFrames; do
  "$TC/llvm-readelf" --dyn-syms "$OUT/libmain.so" | grep -v UND | grep -q "$f" || { echo "libmain.so does not export $f"; exit 1; }
done
cp "$OUT/libmain.so" "$OUT/../libmain-symbols.so"                # with symbols, to read crash addresses
"$TC/llvm-strip" --strip-unneeded "$OUT/libmain.so"
cp "$L"/*.so "$OUT/"
ls -la "$OUT"
