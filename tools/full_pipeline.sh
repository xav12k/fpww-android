#!/bin/sh
# The whole chain for SSFIV.exe: function discovery, call-site table, lift, compile check (x86-64 + arm64), runtime.
# (cryptopp.dll has its own steps, see the README.) ~15 minutes on 12 threads.
set -e
.venv/bin/python -I tools/funcs/discover.py > private/analysis/discover.txt 2>&1
grep -E "^functions|switch_tables|unclaimed" private/analysis/discover.txt | head -4
.venv/bin/python -I tools/funcs/callsites.py | head -1
.venv/bin/python -I tools/lift/lift.py > private/lift_census.txt 2>&1; head -1 private/lift_census.txt
sh tools/lift/build_check.sh 12 | head -2
rm -f private/obj/x64/lifted_table.o
sh runtime/build.sh | tail -1
