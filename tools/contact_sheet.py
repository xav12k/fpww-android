#!/usr/bin/env python3
"""Contact sheet of the renderer screenshots (s-*.jpg in a folder): 4 per row, 320x180 each, frame numbers drawn.

usage: .venv/bin/python -I tools/contact_sheet.py <folder> <out.jpg>
"""
import glob
import os
import sys

from PIL import Image, ImageDraw

src, out = sys.argv[1], sys.argv[2]
fs = sorted(glob.glob(os.path.join(src, "s-*.jpg")))
if not fs:
    print("no screenshots")
    sys.exit(0)
W = 4
sheet = Image.new("RGB", (320 * W, 180 * ((len(fs) + W - 1) // W)), (20, 20, 24))
d = ImageDraw.Draw(sheet)
for i, f in enumerate(fs):
    x, y = (i % W) * 320, (i // W) * 180
    sheet.paste(Image.open(f).resize((320, 180)), (x, y))
    d.text((x + 4, y + 4), "frame " + os.path.basename(f)[2:-4].lstrip("0"), fill=(255, 255, 0))
sheet.save(out, "JPEG", quality=85)
print("wrote %s (%d shots)" % (out, len(fs)))
