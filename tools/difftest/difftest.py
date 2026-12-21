#!/usr/bin/env python3
"""Differential test driver: the original x86 code (oracle32) against the lifted C (lifted64), same inputs.

What it does: picks functions (a random sample of the lifted ones, or a list), several seeds each, runs both programs
in parallel shards, and compares the result lines: status, the 8 registers, x87 TOP and st(0), an xmm hash and a
memory hash (scratch, stack, .data). A sample counts only when the original completed ("ok"). Prints the summary and
the mismatching functions, writes private/difftest/report.json.
What it does not do: explain a mismatch (rerun one sample by hand: `echo '<func> <seed>' | private/difftest/lifted64`).

usage: .venv/bin/python -I tools/difftest/difftest.py [--funcs 3000] [--seeds 3] [--only 0x401000,...] [--jobs 12]
"""
import argparse
import collections
import json
import os
import random
import subprocess
import sys
import time

GAME = os.path.expanduser("~/.local/share/Steam/steamapps/common/Super Street Fighter IV - Arcade Edition/SSFIV.exe")
FIELDS = ("eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "top", "st0", "xmm", "mem")


def run_shards(prog, samples, jobs):
    shards = [samples[i::jobs] for i in range(jobs)]
    procs = []
    for sh in shards:
        p = subprocess.Popen([prog, GAME], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                             text=True)
        p.stdin.write("".join("%x %x\n" % s for s in sh))
        p.stdin.close()
        procs.append(p)
    out = {}
    for p in procs:
        for line in p.stdout:
            parts = line.split()
            out[(int(parts[0], 16), int(parts[1], 16))] = parts[2:]
        p.wait()
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--funcs", type=int, default=3000)
    ap.add_argument("--seeds", type=int, default=3)
    ap.add_argument("--only")
    ap.add_argument("--jobs", type=int, default=os.cpu_count())
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    census = json.load(open("private/lifted/census.json"))
    stubs = {int(x, 16) for x, _ in census["failed_list"]}
    funcs = [f["start"] for f in json.load(open("private/analysis/functions.json"))["functions"]
             if f["start"] not in stubs]
    rnd = random.Random(a.seed)
    if a.only:
        chosen = [int(x, 16) for x in a.only.split(",")]
    else:
        chosen = rnd.sample(funcs, min(a.funcs, len(funcs)))
    samples = [(f, rnd.getrandbits(48)) for f in chosen for _ in range(a.seeds)]
    t0 = time.time()
    orig = run_shards("private/difftest/oracle32", samples, a.jobs)
    lift = run_shards("private/difftest/lifted64", samples, a.jobs)
    counts = collections.Counter()
    bad_funcs = collections.defaultdict(list)
    field_bad = collections.Counter()
    for s in samples:
        o, l = orig.get(s, ["missing"]), lift.get(s, ["missing"])
        if o[0] != "ok":
            counts["original did not complete (%s)" % o[0]] += 1
            continue
        if l[0] == "outside":
            counts["not comparable (original read outside the guest)"] += 1
            continue
        if l[0] != "ok":
            counts["MISMATCH: original ok, lifted %s" % l[0]] += 1
            bad_funcs[s[0]].append((s[1], "lifted " + l[0]))
            continue
        diff = [FIELDS[i] for i in range(len(FIELDS)) if o[1 + i] != l[1 + i]]
        if diff:
            counts["MISMATCH: different state"] += 1
            field_bad.update(diff)
            bad_funcs[s[0]].append((s[1], ",".join(diff)))
        else:
            counts["match"] += 1
    ran = counts["match"] + sum(v for k, v in counts.items() if k.startswith("MISMATCH"))
    funcs_ran = len({s[0] for s in samples if orig.get(s, ["x"])[0] == "ok"})
    print("functions sampled: %d, samples: %d, %.0f s" % (len(chosen), len(samples), time.time() - t0))
    for k, v in sorted(counts.items()):
        print("  %-45s %6d" % (k, v))
    print("compared: %d samples in %d functions; identical: %d (%.2f%%); functions with a mismatch: %d" % (
        ran, funcs_ran, counts["match"], 100.0 * counts["match"] / max(ran, 1), len(bad_funcs)))
    if field_bad:
        print("fields that differ: " + ", ".join("%s %d" % kv for kv in field_bad.most_common()))
    for f, lst in sorted(bad_funcs.items())[:25]:
        print("  %08x  %s" % (f, "; ".join("%x:%s" % x for x in lst[:3])))
    os.makedirs("private/difftest", exist_ok=True)
    json.dump({"counts": counts, "mismatches": {"%08x" % f: [["%x" % s, w] for s, w in l] for f, l in bad_funcs.items()}},
              open("private/difftest/report.json", "w"), indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
