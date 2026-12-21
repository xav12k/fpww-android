"""The phone package of the user's own game folder: under 6 GB installed, playable as it is.

What it does: copies the Steam folder "Super Street Fighter IV - Arcade Edition" to OUT without the costume packs
(dlc/02_costume, dlc/04_costume: the additional content), re-encodes the movies (.wmv: H.264 + AAC stereo; .wma
soundtracks: AAC) keeping their names (the runtime's FFmpeg finds the format from the content) and stores every
other file that gzip makes 10% smaller or more as `name.usz` (the runtime inflates it in memory when the game opens
`name`: runtime/src/packfile.c). Resumable: files already in OUT are kept. Runs at low priority (nice 19, -j jobs).
What it does not do: change any file the game reads (other than the movies' encoding), or leave OUT in git
(private/).
usage: .venv/bin/python -I tools/pack_game.py [--src DIR] [--out private/pack/USFIV] [-j 3] [--crf 31]
"""
import argparse
import gzip
import os
import shutil
import subprocess
import sys
from concurrent.futures import ProcessPoolExecutor

SKIP = ("dlc/02_costume", "dlc/04_costume")
RATIO = 0.90


def movie(src, dst, low, crf):
    tmp = dst + ".part"
    if src.lower().endswith(".wma"):
        args = ["-i", src, "-map", "0:a:0", "-c:a", "aac", "-b:a", "64k", "-ac", "2"]
    else:
        args = ["-i", src, "-map", "0:v:0", "-map", "0:a:0?", "-c:v", "libx264", "-preset", "medium",
                "-crf", str(crf + 2 if low else crf), "-pix_fmt", "yuv420p", "-threads", "2",
                "-c:a", "aac", "-b:a", "80k", "-ac", "2"]
    r = subprocess.run(["nice", "-n", "19", "ffmpeg", "-v", "error", "-y"] + args + ["-movflags", "+faststart", "-f", "mp4", tmp])
    if r.returncode:
        raise RuntimeError("ffmpeg failed: " + src)
    os.replace(tmp, dst)


def one(job):
    src, rel, out, crf = job
    low = rel.lower()
    if low.endswith((".wmv", ".wma")):
        dst = os.path.join(out, rel)
        if not os.path.exists(dst):
            movie(src, dst, "_low" in low, crf)
        return rel, os.path.getsize(src), os.path.getsize(dst), "movie"
    dst, dz = os.path.join(out, rel), os.path.join(out, rel) + ".usz"
    if os.path.exists(dz):
        return rel, os.path.getsize(src), os.path.getsize(dz), "usz"
    if os.path.exists(dst):
        return rel, os.path.getsize(src), os.path.getsize(dst), "copy"
    data = open(src, "rb").read()
    raw = low.endswith((".exe", ".dll"))                 # the runtime loads these itself (the launcher looks for SSFIV.exe)
    z = gzip.compress(data, 9, mtime=0) if len(data) >= 4096 and not raw else None
    if z is not None and len(z) < len(data) * RATIO:
        with open(dz + ".part", "wb") as f:
            f.write(z)
        os.replace(dz + ".part", dz)
        return rel, len(data), len(z), "usz"
    shutil.copyfile(src, dst + ".part")
    os.replace(dst + ".part", dst)
    return rel, len(data), len(data), "copy"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=os.path.expanduser(
        "~/.local/share/Steam/steamapps/common/Super Street Fighter IV - Arcade Edition"))
    ap.add_argument("--out", default="private/pack/USFIV")
    ap.add_argument("-j", type=int, default=3)
    ap.add_argument("--crf", type=int, default=31, help="x264 quality of the movies (higher: smaller)")
    a = ap.parse_args()
    jobs = []
    for root, dirs, files in os.walk(a.src):
        rel_root = os.path.relpath(root, a.src)
        if any(rel_root == s or rel_root.startswith(s + "/") for s in SKIP):
            dirs[:] = []
            continue
        os.makedirs(os.path.join(a.out, rel_root), exist_ok=True)
        for f in files:
            if f.lower().endswith(".log"):                 # logs of earlier runs, not the game's
                continue
            rel = os.path.normpath(os.path.join(rel_root, f))
            jobs.append((os.path.join(root, f), rel, a.out, a.crf))
    jobs.sort(key=lambda j: not j[1].lower().endswith((".wmv", ".wma")))   # the long movie encodes first
    tot = {"movie": [0, 0], "usz": [0, 0], "copy": [0, 0]}
    done = 0
    with ProcessPoolExecutor(a.j) as ex:
        for rel, n_in, n_out, kind in ex.map(one, jobs):
            tot[kind][0] += n_in
            tot[kind][1] += n_out
            done += 1
            if done % 500 == 0 or kind == "movie":
                print("%5d/%d %s %s" % (done, len(jobs), kind, rel), flush=True)
    for k, (i, o) in tot.items():
        print("%-6s %7.0f MB -> %7.0f MB" % (k, i / 2**20, o / 2**20))
    print("total %.2f GB in %s" % (sum(o for _, o in tot.values()) / 2**30, a.out))


if __name__ == "__main__":
    sys.exit(main())
