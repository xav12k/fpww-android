#!/bin/sh
# Builds everything for Android arm64 that contains nothing of the game: SDL3 (window, sound, input), DXVK (Direct3D 9 on
# Vulkan), libadrenotools (the player's own GPU driver) and our runtime as a static library. The private step links the
# converted game code with them (tools/android/link_game.sh).
#   NDK=<ndk folder> sh tools/android/build_libs.sh <out folder>      needs cmake, ninja, git
set -e
OUT=$(mkdir -p "$1" && cd "$1" && pwd)
cd "$(dirname "$0")/../.."
W=${WORK:-$PWD/private/android}; mkdir -p "$W"
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
API=29
SDL_COMMIT=3f7e0f5ec4db032411d99c5b672f75e190a2c42b            # release-3.4.x
ADT_COMMIT=8fae8ce254dfc1344527e05301e43f37dea2df80            # libadrenotools
fetch() {                                                      # url commit folder
  [ -d "$3/.git" ] && return
  git init -q "$3"; git -C "$3" fetch -q --depth 1 "$1" "$2"; git -C "$3" checkout -q FETCH_HEAD
}
CM="-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API"
PAGES="-Wl,-z,max-page-size=16384"

fetch https://github.com/libsdl-org/SDL.git $SDL_COMMIT "$W/SDL3"
cmake -S "$W/SDL3" -B "$W/sdl3" $CM -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF "-DCMAKE_SHARED_LINKER_FLAGS=$PAGES" > "$W/sdl3.log"
ninja -C "$W/sdl3" SDL3-shared >> "$W/sdl3.log"
cp "$W/sdl3/libSDL3.so" "$OUT/"
rm -rf "$OUT/sdl-java"; cp -r "$W/SDL3/android-project/app/src/main/java" "$OUT/sdl-java"

[ -d "$W/dxvk-src" ] || sh gfx/fetch_dxvk.sh "$W/dxvk-src"
cmake -S gfx -B "$W/dxvk" $CM -DANDROID_STL=c++_static -DDXVK_SOURCE="$W/dxvk-src" -DSDL3_INCLUDE_DIR="$W/SDL3/include" \
  -DSDL3_LIBRARY="$W/sdl3/libSDL3.so" -DVULKAN_LIBRARY=vulkan > "$W/dxvk.log"
ninja -C "$W/dxvk" >> "$W/dxvk.log" 2>&1 || { grep -E "error|FAILED" "$W/dxvk.log" | head -30; exit 1; }
"$TC/llvm-strip" --strip-unneeded -o "$OUT/libdxvk_d3d9.so" "$W/dxvk/libdxvk_d3d9.so"

fetch https://github.com/bylaws/libadrenotools.git $ADT_COMMIT "$W/adrenotools-src"
git -C "$W/adrenotools-src" submodule update -q --init --depth 1
cmake -S "$W/adrenotools-src" -B "$W/adrenotools" $CM -DANDROID_STL=c++_static -DCMAKE_POSITION_INDEPENDENT_CODE=ON "-DCMAKE_SHARED_LINKER_FLAGS=$PAGES" > "$W/adt.log"
ninja -C "$W/adrenotools" >> "$W/adt.log"
cp "$W"/adrenotools/src/hook/lib*_hook.so "$W/adrenotools/src/hook/libhook_impl.so" "$OUT/"
cp "$W/adrenotools/libadrenotools.a" "$W/adrenotools/lib/linkernsbypass/liblinkernsbypass.a" "$OUT/"

O=$W/rt; rm -rf "$O"; mkdir -p "$O"
CC="$TC/clang --target=aarch64-linux-android$API"
CF="-O2 -g -fPIC -Wall -Wno-unused-parameter -Wno-bitwise-instead-of-logical -ffp-contract=off -fwrapv -fno-strict-aliasing -D_GNU_SOURCE
    -Iruntime/include -Iruntime/src -Iruntime/src/d3d9 -I$W/SDL3/include -I$W/adrenotools-src/include"
export CC CF O
ls runtime/src/*.c runtime/src/d3d9/*.c | xargs -P "${JOBS:-4}" -I{} sh -c '$CC $CF -c "$1" -o "$O/$(basename "$1" .c).o"' _ {}
# etcpak: DXT textures as ETC2 on GPUs without DXT (Mali; runtime/src/d3d9/dxvk_bcemu.c)
fetch https://github.com/wolfpld/etcpak.git a43d6925bee49277945cf3e311e4a022ae0c2073 "$W/etcpak"
for f in "$W/etcpak/ProcessRGB.cpp" "$W/etcpak/Tables.cpp" "$W/etcpak/Dither.cpp" runtime/src/d3d9/etc2_encode.cpp; do
  "$TC/clang++" --target=aarch64-linux-android$API -O3 -fPIC -std=c++20 -w -I"$W/etcpak" -c "$f" -o "$O/etc_$(basename "$f" .cpp).o"
done
rm -f "$OUT/libruntime.a"; "$TC/llvm-ar" rcs "$OUT/libruntime.a" "$O"/*.o
ls -la "$OUT"
