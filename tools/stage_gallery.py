#!/usr/bin/env python3
"""Stage gallery from a stage sweep (tools/stage_sweep.sh): one mid-fight picture per stage, and one grid of them.

What it does: for every private/sweep/stage_NN/, takes the stage-select picture (the first shot, with the stage's name)
and the fight shot at position --pick among the fight shots (or the one given per stage with --override NN=frame),
writes them as <out>/stage_NN.jpg (fight, 960x540) and <out>/select_NN.jpg (the name, cropped), and a grid
<out>/../stages-sheet.jpg labelled with the stage numbers.
What it does not do: judge the pictures; the status in docs/STAGES.md is written by looking at them.

usage: .venv/bin/python -I tools/stage_gallery.py [--sweep private/sweep] [--out docs/media/stages] [--pick 3]
                                                 [--override 05=7820 ...]
"""
import argparse
import glob
import os

from PIL import Image, ImageDraw


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sweep", default="private/sweep")
    ap.add_argument("--out", default="docs/media/stages")
    ap.add_argument("--pick", type=int, default=3)
    ap.add_argument("--override", nargs="*", default=[])
    a = ap.parse_args()
    over = dict(o.split("=") for o in a.override)
    os.makedirs(a.out, exist_ok=True)
    picks = []
    for d in sorted(glob.glob(os.path.join(a.sweep, "stage_[0-9][0-9]"))):
        k = d[-2:]
        shots = sorted(glob.glob(os.path.join(d, "s-*.jpg")))
        if len(shots) < 2:
            print("stage %s: no fight shots" % k)
            continue
        fights = shots[1:]
        f = os.path.join(d, "s-%05d.jpg" % int(over[k])) if k in over else fights[min(a.pick, len(fights) - 1)]
        Image.open(f).convert("RGB").resize((960, 540)).save(os.path.join(a.out, "stage_%s.jpg" % k), "JPEG", quality=85)
        Image.open(shots[0]).convert("RGB").crop((640, 380, 1280, 540)).save(
            os.path.join(a.out, "select_%s.jpg" % k), "JPEG", quality=85)
        picks.append((k, f))
    W = 4
    sheet = Image.new("RGB", (320 * W, 180 * ((len(picks) + W - 1) // W)), (20, 20, 24))
    dr = ImageDraw.Draw(sheet)
    for i, (k, f) in enumerate(picks):
        x, y = (i % W) * 320, (i // W) * 180
        sheet.paste(Image.open(f).resize((320, 180)), (x, y))
        dr.rectangle((x + 2, y + 2, x + 64, y + 16), fill=(0, 0, 0))
        dr.text((x + 6, y + 4), "stage %s" % k, fill=(255, 255, 0))
    out = os.path.join(os.path.dirname(a.out.rstrip("/")), "stages-sheet.jpg")
    sheet.save(out, "JPEG", quality=85)
    print("wrote %d stages, %s" % (len(picks), out))


if __name__ == "__main__":
    main()
