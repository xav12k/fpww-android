#!/usr/bin/env python3
"""The achievement pack: the names, descriptions and icons of the achievements, made from the user's own Steam.

What it does: copies the user's Steam schema (UserGameStatsSchema_45760.bin: names and descriptions in 13 languages,
the icons' file names) into <out>/, downloads the icons it names from Steam's public CDN (the URLs Steam's own pages
use) into <out>/icons/<sha1>.jpg, and writes each unlocked-state icon also as <out>/icons/<sha1>.ppm (the toast reads
that; the runtime has no JPEG decoder). <out> defaults to the PC data folder's achievements/ (the runtime reads it
there: runtime/src/steam_schema.c, ach_export.c, d3d9/ach_toast.c). --zip also writes the pack as one zip
(pack.json + the schema + icons/) for the Android launcher's import.
What it does not do: put anything in git (it refuses an output inside the repository outside private/), or read the
user's own Steam unlocks.
usage: .venv/bin/python -I tools/achievements_pack.py [--schema FILE] [--out DIR] [--zip FILE] [--no-icons]
needs: Pillow for the .ppm copies (skipped without it)
"""
import argparse
import datetime
import json
import os
import struct
import sys
import urllib.request
import zipfile

APP = 45760
NAME = "UserGameStatsSchema_%d.bin" % APP
CDN = "https://cdn.akamai.steamstatic.com/steamcommunity/public/images/apps/%d/" % APP


def kv_icons(b):
    """(id, icon, icon_gray) of every achievement in a binary KeyValues schema"""
    out, p = [], [0]

    def cstr():
        e = b.index(b"\0", p[0])
        s = b[p[0]:e].decode("utf-8", "replace")
        p[0] = e + 1
        return s

    def section(path):
        node = {}
        while True:
            t = b[p[0]]
            p[0] += 1
            if t == 8:
                return node
            k = cstr()
            if t == 0:
                node[k] = section(path + [k])
            elif t == 1:
                node[k] = cstr()
            elif t in (2, 3, 4):
                node[k] = struct.unpack_from("<i", b, p[0])[0]
                p[0] += 4
            elif t == 7:
                p[0] += 8
            else:
                raise ValueError("KeyValues type %d" % t)

    if b[0] != 0:
        raise ValueError("not a binary KeyValues file")
    p[0] = 1
    cstr()
    root = section([])
    for stat in root.get("stats", {}).values():
        if not isinstance(stat, dict):
            continue
        for bit in stat.get("bits", {}).values():
            disp = bit.get("display", {})
            if "name" in bit:
                out.append((bit["name"], disp.get("icon"), disp.get("icon_gray")))
    return root.get("version"), out


def fetch(name, dst):
    if os.path.isfile(dst) and os.path.getsize(dst) > 0:
        return True
    req = urllib.request.Request(CDN + name, headers={"User-Agent": "achievements-pack/1"})
    try:
        with urllib.request.urlopen(req, timeout=20) as r:
            data = r.read()
    except OSError as e:
        print("  %s: %s" % (name, e))
        return False
    with open(dst + ".tmp", "wb") as f:
        f.write(data)
    os.replace(dst + ".tmp", dst)
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--schema", default=os.path.expanduser("~/.local/share/Steam/appcache/stats/" + NAME))
    ap.add_argument("--out", default=os.path.join(os.environ.get("USF_DATA") or os.path.expanduser("~/.local/share/usfiv-pc"),
                                                  "achievements"))
    ap.add_argument("--zip")
    ap.add_argument("--no-icons", action="store_true")
    a = ap.parse_args()
    repo = os.path.realpath(os.path.join(os.path.dirname(__file__), ".."))
    for path in [a.out] + ([a.zip] if a.zip else []):
        real = os.path.realpath(path)
        if real.startswith(repo + os.sep) and not real.startswith(os.path.join(repo, "private") + os.sep):
            sys.exit("refusing to write game data inside the repository (outside private/): " + path)
    with open(a.schema, "rb") as f:
        schema = f.read()
    version, achs = kv_icons(schema)
    print("%s: %d achievements (schema version %s)" % (a.schema, len(achs), version))
    os.makedirs(os.path.join(a.out, "icons"), exist_ok=True)
    with open(os.path.join(a.out, NAME + ".tmp"), "wb") as f:
        f.write(schema)
    os.replace(os.path.join(a.out, NAME + ".tmp"), os.path.join(a.out, NAME))
    icons = 0
    if not a.no_icons:
        try:
            from PIL import Image
        except ImportError:
            Image = None
            print("no Pillow: the toast will show no icons (.ppm not written)")
        for aid, icon, gray in achs:
            for name, colour in ((icon, True), (gray, False)):
                if not name:
                    continue
                jpg = os.path.join(a.out, "icons", name)
                if not fetch(name, jpg):
                    continue
                icons += 1
                ppm = os.path.splitext(jpg)[0] + ".ppm"
                if colour and Image and not os.path.isfile(ppm):
                    Image.open(jpg).convert("RGB").save(ppm)
        print("%d icons in %s" % (icons, os.path.join(a.out, "icons")))
    if a.zip:
        with zipfile.ZipFile(a.zip + ".tmp", "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("pack.json", json.dumps({"packVersion": 1, "steamAppId": APP, "schemaVersion": version,
                                                "createdAt": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
                                                "icons": icons}))
            z.write(os.path.join(a.out, NAME), NAME)
            for n in sorted(os.listdir(os.path.join(a.out, "icons"))):
                z.write(os.path.join(a.out, "icons", n), "icons/" + n)
        os.replace(a.zip + ".tmp", a.zip)
        print("pack:", a.zip)


if __name__ == "__main__":
    main()
