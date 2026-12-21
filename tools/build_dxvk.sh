#!/bin/sh
# Builds DXVK's Direct3D 9 as a native Linux library (DXVK 3.1.1, dxvk-native, SDL3 window system) for the PC build:
# private/dxvk/libdxvk_d3d9.so, which the runtime loads (runtime/src/d3d9/dxvk_bridge.c: private/build/usfiv ->
# ../dxvk/libdxvk_d3d9.so; USF_DXVK_LIB to use another). The same setup as the Sonic & All-Stars Racing Transformed
# PC port. The source goes to private/deps/dxvk (git clone of DXVK v3.1.1 the first time).
# usage: sh tools/build_dxvk.sh        needs: meson, ninja, glslang, SDL3 (pkg-config sdl3)
set -e
SRC=private/deps/dxvk
[ -d $SRC ] || git clone --branch v3.1.1 --depth 1 --recurse-submodules https://github.com/doitsujin/dxvk.git $SRC
cd $SRC
[ -d build-native ] || meson setup build-native --buildtype release -Denable_d3d9=true -Denable_d3d8=false \
  -Denable_d3d10=false -Denable_d3d11=false -Denable_dxgi=false -Dnative_sdl3=enabled -Dnative_sdl2=disabled \
  -Dnative_glfw=disabled > /dev/null
nice -n 19 ninja -j4 -C build-native src/d3d9/libdxvk_d3d9.so.0 | tail -2
cd - > /dev/null
mkdir -p private/dxvk
cp -L $SRC/build-native/src/d3d9/libdxvk_d3d9.so.0 private/dxvk/libdxvk_d3d9.so
ls -la private/dxvk/libdxvk_d3d9.so
