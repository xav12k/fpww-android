#!/usr/bin/env python3
"""Online-match sync check: compares the screen hashes two instances of the port logged during the same match.

What it is for: the runtime logs "usf: scene <frame> <hash>" for the frames listed in USF_SCENE_HASH, a hash of the
screen's middle band (fighters and stage, without the HUD rows whose "YOU" marker and names differ per player;
runtime/src/d3d9/dxvk_present.c). In a lockstep match both instances simulate the same frames from the same inputs,
so the same simulation frame is drawn to the same pixels on both sides. Not every presented frame has a twin (a side
waiting for the other's input presents in between, and some stage animation follows the presented frames), but the
twins keep coming as long as the two simulations agree. A desync cannot heal: once the fighters stand in different
places no frame ever matches again. So the check is that twins keep appearing up to the end of the logs (a long
stretch without twins in the middle, e.g. during the fighters' intros, with twins after it, is not a desync).
What it does not do: read the game's memory; frames that were not hashed prove nothing.

usage: python3 -I tools/net_sync_check.py <log of instance 1> <log of instance 2> [end window in frames, default 120]
"""
import re
import sys
from collections import Counter

LINE = re.compile(r'usf: scene (\d+) ([0-9a-f]{16})')


def read(path):
    out = []
    with open(path, errors='replace') as f:
        for line in f:
            m = LINE.search(line)
            if m:
                out.append((int(m.group(1)), m.group(2)))
    return out


def main():
    if len(sys.argv) not in (3, 4):
        print(__doc__.strip().splitlines()[-1])
        return 2
    max_gap = int(sys.argv[3]) if len(sys.argv) == 4 else 120
    a, b = read(sys.argv[1]), read(sys.argv[2])
    if not a or not b:
        print('no scene hashes in one of the logs (USF_SCENE_HASH not set, or the match was not reached)')
        return 1
    where_b = {}
    for frame, h in b:
        where_b.setdefault(h, []).append(frame)
    hits, offsets = [], Counter()
    for frame, h in a:
        if h in where_b:
            hits.append(frame)
            offsets[min(where_b[h], key=lambda f: abs(f - frame)) - frame] += 1
    print(f'instance 1: {len(a)} frames hashed ({a[0][0]}..{a[-1][0]}); instance 2: {len(b)} ({b[0][0]}..{b[-1][0]})')
    print(f'instance 1 frames whose scene is also on instance 2: {len(hits)} of {len(a)} ({100.0 * len(hits) / len(a):.1f}%)')
    if not hits:
        print('verdict: NOT in sync (no frame in common)')
        return 1
    common = ', '.join(f'{o:+d}: {n}' for o, n in offsets.most_common(4))
    edges = [a[0][0]] + hits + [a[-1][0]]
    gap = max(y - x for x, y in zip(edges, edges[1:]))
    print(f'offsets of the twins (instance 2 - instance 1): {common}')
    print(f'first / last twin: frames {hits[0]} / {hits[-1]} of instance 1; longest stretch without one: {gap} frames')
    end = a[-1][0]
    recent = [f for f in hits if f > end - 300]
    print(f'twins in the last 300 hashed frames: {len(recent)}')
    ok = end - hits[-1] <= max_gap and len(recent) >= 10
    print('verdict:', f'in sync to the end (last twin {end - hits[-1]} frames before the end)' if ok else 'NOT in sync')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
