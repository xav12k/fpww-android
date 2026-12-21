#!/usr/bin/env python3
"""Converts the renderer's screenshots (USF_SHOT=frames USF_SHOT_DIR=dir: frame_NNNNN.ppm) to JPEG for docs/media.

usage: .venv/bin/python -I tools/shots_to_jpg.py <dir with .ppm> <out prefix, e.g. docs/media/m6-title>
"""
import os
import sys

from PIL import Image

src, prefix = sys.argv[1], sys.argv[2]
for f in sorted(os.listdir(src)):
    if f.endswith(".ppm"):
        out = "%s-%s.jpg" % (prefix, f[6:-4])
        Image.open(os.path.join(src, f)).convert("RGB").save(out, "JPEG", quality=88)
        print("wrote", out)
