#!/bin/sh
# Builds both sides of the differential test into private/difftest/: oracle32 (original code, 32-bit native) and
# lifted64 (all lifted C objects from tools/lift/build_check.sh plus the address table).
# usage: sh tools/difftest/build.sh
set -e
mkdir -p private/difftest
clang -m32 -O1 -no-pie -fno-pic -Wall -o private/difftest/oracle32 tools/difftest/oracle32.c tools/difftest/common.c
FLAGS="-O2 -ffp-contract=off -fwrapv -fno-strict-aliasing -Iruntime/include -Iprivate/lifted"
clang $FLAGS -c private/lifted/lifted_table.c -o private/obj/x64/lifted_table.o
clang $FLAGS -Wall -o private/difftest/lifted64 tools/difftest/lifted64.c tools/difftest/common.c \
    private/obj/x64/lifted_[0-9]*.o private/obj/x64/lifted_table.o -lm
echo "built private/difftest/oracle32 and private/difftest/lifted64"
