"""The game's UI fonts (its Scaleform fonts.gfx) as TrueType files, from the user's own Steam copy.

What it does: fonts.gfx is a compressed Flash file ("CFX": zlib after 8 bytes); each DefineFont3 tag holds a font's
glyph outlines (quadratic curves, 20480 units to the em, y down), its character codes, advances and ascent/descent.
Each becomes <out>/<font name>.ttf (fontTools), 1024 units to the em. The Portuguese folder (BRA) has every accented
letter. FOT-Rodin NTLG Pro B is the menus' items, FOT-Seurat Pro DB the descriptions, FOT-Rodin NTLG Pro M the rest.
What it does not do: put the fonts in git (they are Fontworks' commercial fonts: the files are made from the user's
copy, under private/), or kerning.
usage: .venv/bin/python -I tools/font_extract.py [--game DIR] [--lang BRA] [--out private/fonts]
"""
import argparse
import os
import struct
import sys
import zlib

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen


class Bits:
    def __init__(self, b, p):
        self.b, self.p, self.bit = b, p, 0

    def ub(self, n):
        v = 0
        for _ in range(n):
            byte = self.b[self.p]
            v = (v << 1) | ((byte >> (7 - self.bit)) & 1)
            self.bit += 1
            if self.bit == 8:
                self.bit, self.p = 0, self.p + 1
        return v

    def sb(self, n):
        v = self.ub(n)
        return v - (1 << n) if n and v & (1 << (n - 1)) else v


def shape_contours(b, p):
    """a SHAPE's contours: lists of ("L", x, y) / ("Q", cx, cy, x, y), starting with ("M", x, y); SWF units"""
    r = Bits(b, p)
    nfill, nline = r.ub(4), r.ub(4)
    x = y = 0
    contours, cur = [], None
    while True:
        if r.ub(1) == 0:                                    # style change / end
            flags = r.ub(5)
            if flags == 0:
                break
            if flags & 1:                                   # moveTo
                n = r.ub(5)
                x, y = r.sb(n), r.sb(n)
                cur = [("M", x, y)]
                contours.append(cur)
            if flags & 2: r.ub(nfill)
            if flags & 4: r.ub(nfill)
            if flags & 8: r.ub(nline)
            if flags & 16:
                raise ValueError("new styles in a glyph")
        elif r.ub(1):                                       # straight edge
            n = r.ub(4) + 2
            if r.ub(1):
                x += r.sb(n); y += r.sb(n)
            elif r.ub(1):
                y += r.sb(n)
            else:
                x += r.sb(n)
            if cur is None: cur = [("M", 0, 0)]; contours.append(cur)
            cur.append(("L", x, y))
        else:                                               # curved edge
            n = r.ub(4) + 2
            cx, cy = x + r.sb(n), y + r.sb(n)
            x, y = cx + r.sb(n), cy + r.sb(n)
            if cur is None: cur = [("M", 0, 0)]; contours.append(cur)
            cur.append(("Q", cx, cy, x, y))
    return contours


def define_font3(b, p, end):
    fid, flags, _lang, nl = struct.unpack_from("<HBBB", b, p)
    name = b[p + 5:p + 5 + nl].decode("latin1").strip().rstrip("\0")
    q = p + 5 + nl
    ng = struct.unpack_from("<H", b, q)[0]; q += 2
    wide = flags & 8
    fmt, size = ("<I", 4) if wide else ("<H", 2)
    base = q
    offs = [struct.unpack_from(fmt, b, q + i * size)[0] for i in range(ng)]
    code_off = struct.unpack_from(fmt, b, q + ng * size)[0]
    glyphs = [shape_contours(b, base + o) for o in offs]
    q = base + code_off
    codes = [struct.unpack_from("<H", b, q + 2 * i)[0] for i in range(ng)]
    q += 2 * ng
    asc = desc = 0
    adv = [0] * ng
    if flags & 0x80:
        asc, desc, _lead = struct.unpack_from("<hhh", b, q); q += 6
        adv = [struct.unpack_from("<h", b, q + 2 * i)[0] for i in range(ng)]
    return name, glyphs, codes, adv, asc, desc


def build_ttf(name, glyphs, codes, adv, asc, desc, path):
    k = 1 / 20.0                                            # 20480 -> 1024 units to the em
    order = [".notdef"]
    cmap, metrics, outlines = {}, {".notdef": (512, 0)}, {".notdef": TTGlyphPen(None).glyph()}
    for i, (contours, code) in enumerate(zip(glyphs, codes)):
        gname = "uni%04X" % code
        if gname in metrics:
            continue
        pen = TTGlyphPen(None)
        for c in contours:
            if len(c) < 2:
                continue
            pen.moveTo((round(c[0][1] * k), round(-c[0][2] * k)))
            for seg in c[1:]:
                if seg[0] == "L":
                    pen.lineTo((round(seg[1] * k), round(-seg[2] * k)))
                else:
                    pen.qCurveTo((round(seg[1] * k), round(-seg[2] * k)), (round(seg[3] * k), round(-seg[4] * k)))
            pen.closePath()
        g = pen.glyph()
        order.append(gname)
        cmap[code] = gname
        outlines[gname] = g
        metrics[gname] = (max(0, round(adv[i] * k)), 0)
    fb = FontBuilder(1024, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap(cmap)
    fb.setupGlyf(outlines)
    for gname, g in outlines.items():
        g.recalcBounds(fb.font["glyf"])
        metrics[gname] = (metrics[gname][0], getattr(g, "xMin", 0))
    fb.setupHorizontalMetrics(metrics)
    a, d = round(asc * k) or 880, round(desc * k) or 200
    fb.setupHorizontalHeader(ascent=a, descent=-d)
    fb.setupNameTable({"familyName": name, "styleName": "Regular"})
    fb.setupOS2(sTypoAscender=a, sTypoDescender=-d, usWinAscent=a, usWinDescent=d)
    fb.setupPost()
    fb.save(path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game", default=os.path.expanduser(
        "~/.local/share/Steam/steamapps/common/Super Street Fighter IV - Arcade Edition"))
    ap.add_argument("--lang", default="BRA")
    ap.add_argument("--out", default="private/fonts")
    a = ap.parse_args()
    d = open(os.path.join(a.game, "resource", "ui", "fonts", a.lang, "fonts.gfx"), "rb").read()
    b = d[:8] + zlib.decompress(d[8:]) if d[:3] in (b"CFX", b"CWS") else d
    p = 8 + (5 + 4 * (b[8] >> 3) + 7) // 8 + 4
    os.makedirs(a.out, exist_ok=True)
    while p < len(b):
        code = struct.unpack_from("<H", b, p)[0]; p += 2
        t, l = code >> 6, code & 63
        if l == 63:
            l = struct.unpack_from("<I", b, p)[0]; p += 4
        if t == 75:
            name, glyphs, codes, adv, asc, desc = define_font3(b, p, p + l)
            path = os.path.join(a.out, name.replace(" ", "_") + ".ttf")
            build_ttf(name, glyphs, codes, adv, asc, desc, path)
            print("%-28s %d glyphs -> %s" % (name, len(glyphs), path))
        p += l
        if t == 0:
            break


if __name__ == "__main__":
    sys.exit(main())
