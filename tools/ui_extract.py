"""The game's UI pictures (its .emz files) as PNGs, from the user's own Steam copy, for mockups and the launcher.

What it does: a .emz is "#EMZ", a checksum, the unpacked size, then raw deflate; the unpacked data is the game's EMB
container holding DDS textures (DXT1/3/5 or plain RGBA). Each DDS found is written as <out>/<emz name>_<n>.png (and
the .dds as it is). Default: the main menu's files (resource/ui/main_menu, its localized titles and vfx).
What it does not do: put anything in git (the output goes under private/), or read the Scaleform layouts (.gfx).
usage: .venv/bin/python -I tools/ui_extract.py [--game DIR] [--ui resource/ui] [--out private/ui_extract] [files or folders under it]
"""
import argparse
import io
import os
import struct
import sys
import zlib

from PIL import Image


def emz_unpack(data):
    if data[:4] != b"#EMZ":
        return data
    return zlib.decompress(data[16:], -15)


def dds_size(buf, at):
    """the byte size of the DDS at buf[at:] (header + every mip level), or 0"""
    if buf[at:at + 4] != b"DDS " or at + 128 > len(buf):
        return 0
    h, w = struct.unpack_from("<II", buf, at + 12)
    mips = max(1, struct.unpack_from("<I", buf, at + 28)[0])
    flags, fourcc, bits = struct.unpack_from("<I4sI", buf, at + 80)
    total = 128
    for m in range(mips):
        mw, mh = max(1, w >> m), max(1, h >> m)
        if flags & 4:                                       # DDPF_FOURCC
            bsize = 8 if fourcc == b"DXT1" else 16
            total += max(1, (mw + 3) // 4) * max(1, (mh + 3) // 4) * bsize
        else:
            total += mw * mh * max(1, bits // 8)
    return min(total, len(buf) - at)


def extract(path, out):
    data = emz_unpack(open(path, "rb").read())
    base = os.path.splitext(os.path.basename(path))[0]
    n, at, written = 0, 0, []
    while True:
        at = data.find(b"DDS ", at)
        if at < 0:
            break
        size = dds_size(data, at)
        if not size:
            at += 4
            continue
        dds = data[at:at + size]
        name = os.path.join(out, "%s_%d" % (base, n))
        open(name + ".dds", "wb").write(dds)
        try:
            Image.open(io.BytesIO(dds)).save(name + ".png")
            written.append(name + ".png")
        except Exception as e:                              # a format Pillow does not read: the .dds stays
            print("  %s_%d: %s" % (base, n, e))
        n += 1
        at += size
    return written


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game", default=os.path.expanduser(
        "~/.local/share/Steam/steamapps/common/Super Street Fighter IV - Arcade Edition"))
    ap.add_argument("--out", default="private/ui_extract")
    ap.add_argument("--ui", default="resource/ui", help="the UI folder under the game: resource/ui, patch_ae2/ui, dlc/04_ae2/ui")
    ap.add_argument("items", nargs="*", default=["main_menu"])
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    for item in a.items:
        root = os.path.join(a.game, a.ui, item)
        files = [root] if os.path.isfile(root) else [
            os.path.join(d, f) for d, _, fs in os.walk(root) for f in sorted(fs) if f.endswith(".emz")]
        for f in files:
            rel = os.path.relpath(f, os.path.join(a.game, a.ui)).replace("/", "__")
            if a.ui != "resource/ui": rel = a.ui.split("/")[-2] + "__" + rel
            sub = os.path.join(a.out, os.path.splitext(rel)[0])
            os.makedirs(sub, exist_ok=True)
            got = extract(f, sub)
            print("%-50s %d picture(s)" % (rel, len(got)))


if __name__ == "__main__":
    sys.exit(main())
