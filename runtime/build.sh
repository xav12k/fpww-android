#!/bin/sh
# Builds the PC (Linux x86-64) executable: the runtime (runtime/src) linked with the lifted game code
# (private/obj/x64, from tools/lift/build_check.sh) into private/build/usfiv. Run it with the Steam folder:
#   private/build/usfiv ["<Steam folder>"]        (USF_LOG=1 logs every Windows call)
# JOBS=n (default 4) limits the parallel compiles (the PC must stay usable); OUT=dir builds into dir/usfiv and
# dir/obj instead of private/build (a second binary while another one is in use).
set -e
JOBS=${JOBS:-4}
OUT=${OUT:-private/build}
rm -rf "$OUT/obj"   # no objects of removed sources
mkdir -p "$OUT/obj"
CFLAGS="-O2 -g -Wall -Wno-unused-parameter -ffp-contract=off -fwrapv -fno-strict-aliasing -Iruntime/include -Iruntime/src -Iprivate/include $(pkg-config --cflags sdl3 libavformat)"
# Vulkan headers: private/include/vulkan -> the NDK's copy (same headers for the PC and Android builds)
[ -e private/include/vulkan ] || { mkdir -p private/include; ln -sfn "$HOME/Android/Sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include/vulkan" private/include/vulkan; ln -sfn "$HOME/Android/Sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include/vk_video" private/include/vk_video; }
export CFLAGS OUT
for f in runtime/src/*.c runtime/src/d3d9/*.c runtime/src/vk/*.c; do echo "$f"; done |
  xargs -P "$JOBS" -I{} sh -c 'clang $CFLAGS -c "$1" -o "$OUT/obj/$(basename "$1" .c).o"' _ {}
clang -O2 -ffp-contract=off -fwrapv -fno-strict-aliasing -Iruntime/include -Iprivate/lifted -c private/lifted/lifted_table.c -o "$OUT/obj/lifted_table.o"
EXTRA=""
if [ -d private/obj_cryptopp/x64 ]; then                     # the lifted cryptopp.dll (tools: --exe cryptopp.dll)
  clang -O2 -ffp-contract=off -fwrapv -fno-strict-aliasing -Iruntime/include -Iprivate/lifted_cryptopp -c private/lifted_cryptopp/lifted_table.c -o "$OUT/obj/lifted_table_cryptopp.o"
  EXTRA="private/obj_cryptopp/x64/lifted_[0-9]*.o"
fi
clang -o "$OUT/usfiv" "$OUT"/obj/*.o private/obj/x64/lifted_[0-9]*.o $EXTRA -lm -lz -lpthread -lvulkan -lshaderc_shared $(pkg-config --libs sdl3 libavformat libavcodec libswscale libswresample libavutil)
echo "built $OUT/usfiv"
