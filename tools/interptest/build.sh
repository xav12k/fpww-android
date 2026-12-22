#!/bin/sh
# Builds and runs the interpreter's differential test (x86-64 Linux). usage: sh tools/interptest/build.sh [rounds] [only]
set -e
D=$(cd "$(dirname "$0")" && pwd); R="$D/../../runtime"; O=${TMPDIR:-/tmp}/interptest
CC=${CC:-clang}
$CC -O2 -fno-strict-aliasing -fwrapv -ffp-contract=off -D_GNU_SOURCE -DUSF_VAR_BASE -mllvm -fixup-byte-word-insts=0 -no-pie -I"$R/include" -I"$R/src" -o "$O" "$D/test.c" "$D/stub.S" "$R/src/x86interp.c" "$R/src/f80.c" -lm -lpthread
"$O" "$@"
