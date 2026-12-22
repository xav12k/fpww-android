#!/bin/sh
# Builds d3dtest.c as a 32-bit Windows program into <out>/FireProWrestlingW.exe (the name the runtime starts).
#   sh tools/d3d9test/build.sh <dxvk source folder> <out folder>       needs clang, lld-link, llvm-dlltool
set -e
H=$(cd "$(dirname "$0")" && pwd); D=$1/include/native; OUT=$2; T=$(mktemp -d)
mkdir -p "$OUT" "$T/w"
cp "$D"/windows/*.h "$T/w/"
# the headers are made for native Linux code: give them back Windows' calling convention and C's "This" argument
sed -i -e 's/^#define STDMETHODCALLTYPE$/#define STDMETHODCALLTYPE __stdcall/' -e '/^#define __stdcall$/d' -e 's/^#define WINAPI$/#define WINAPI __stdcall/' \
  -e 's/^#define THIS_$/#define THIS_ INTERFACE *This,/' -e 's/^#define THIS$/#define THIS INTERFACE *This/' "$T/w/windows_base.h"
cat > "$T/w/stdint.h" <<'X'
#pragma once
typedef signed char int8_t; typedef unsigned char uint8_t; typedef short int16_t; typedef unsigned short uint16_t;
typedef int int32_t; typedef unsigned uint32_t; typedef long long int64_t; typedef unsigned long long uint64_t;
typedef unsigned uintptr_t; typedef int intptr_t; typedef unsigned size_t; typedef unsigned short wchar_t;
X
for h in string.h wchar.h stdlib.h stddef.h; do echo '#include <stdint.h>' > "$T/w/$h"; done
lib() { n=$1; shift; { echo "LIBRARY $n"; echo EXPORTS; for f in "$@"; do echo "$f"; done; } > "$T/$n.def"; llvm-dlltool -m i386 -k -d "$T/$n.def" -D "$n" -l "$T/$n.lib"; }
lib kernel32.dll ExitProcess@4 LoadLibraryA@4 GetProcAddress@8 GetStdHandle@4 WriteFile@20 CreateFileA@28 CloseHandle@4 GetModuleHandleA@4 GetTickCount@0
lib user32.dll RegisterClassW@4 CreateWindowExW@48 DefWindowProcW@16 ShowWindow@8 PeekMessageW@20 DispatchMessageW@4
clang --target=i686-pc-windows-msvc -O1 -march=pentium4 -nostdinc -fno-builtin -fshort-wchar -Wno-everything -I"$T/w" -I"$D/directx" -c "$H/d3dtest.c" -o "$T/d3dtest.obj"
lld-link /nologo /machine:x86 /subsystem:windows /entry:start /nodefaultlib /base:0x400000 /fixed /safeseh:no "/out:$OUT/FireProWrestlingW.exe" "$T/d3dtest.obj" "$T/kernel32.dll.lib" "$T/user32.dll.lib"
rm -rf "$T"
echo "built $OUT/FireProWrestlingW.exe"
