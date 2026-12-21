#!/bin/sh
# Builds the Vulkan 1.1 DXVK for Android arm64 (dxvk-native 1.9.2b with the mobile-GPU patches of
# ttom795/Skyrim_Android, its window system moved to SDL3; the tree the Sonic & All-Stars Racing Transformed port
# made, copied to private/deps/dxvk-mobile) as private/android/lib/arm64-v8a/libdxvk_d3d9.so. build_apk.sh packs every
# .so there; the runtime dlopens it by name (runtime/src/d3d9/dxvk_bridge.c). Runs on the Galaxy S23 (Adreno 740).
# usage: sh tools/android/build_dxvk_mobile.sh      needs: NDK r28c, cmake, ninja, the SDL3 3.4 Android build
set -e
NDK=${NDK:-$HOME/Android/Sdk/ndk/28.2.13676358}
SDL3_SRC=${SDL3_SRC:-$PWD/private/deps/SDL3-3.4.0}
SDL3_ANDROID=${SDL3_ANDROID:-$PWD/private/deps/sdl3-android}
SRC=$PWD/private/deps/dxvk-mobile
B=$PWD/private/android/dxvk-mobile
OUT=$PWD/private/android/lib/arm64-v8a
[ -d $SRC ] || { echo "private/deps/dxvk-mobile missing (copy it from the Sonic port's private/deps)"; exit 1; }
cmake -S $SRC -B $B -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static \
  -DSDL3_INCLUDE_DIR=$SDL3_SRC/include -DSDL3_LIBRARY=$SDL3_ANDROID/libSDL3.so \
  -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-z,max-page-size=16384" > /dev/null
nice -n 19 ninja -j4 -C $B 2>&1 | grep -E "error|FAILED" | head -20
mkdir -p $OUT
cp $B/libdxvk_d3d9.so $OUT/libdxvk_d3d9.so
$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip --strip-unneeded $OUT/libdxvk_d3d9.so
ls -la $OUT/libdxvk_d3d9.so
