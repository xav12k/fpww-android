#!/bin/sh
# The Android launcher's art code on the PC: compiles the pure-Java part (android/.../usfivpc: LauncherArt,
# EmzPictures, PngWriter, SwfFonts, TtfWriter, GameFile) with tools/android/ArtTest.java, makes the launcher's
# pictures and fonts from the Steam folder into OUT, then compares them with the Python tools' (private/ui_extract,
# private/fonts: run tools/ui_extract.py and tools/font_extract.py first): every pixel, and every glyph's points,
# advance and character code.
# usage: sh tools/android/art_test.sh [OUT]            (GAME=... for another game folder)
set -e
JDK=${JDK:-$HOME/Documentos/Projetos/Recomps/Skullgirls/deps/jdk}
GAME=${GAME:-$HOME/.local/share/Steam/steamapps/common/Super Street Fighter IV - Arcade Edition}
OUT=${1:-private/android/art_test}
J=android/java/io/github/belmantegu/usfivpc
rm -rf "$OUT"; mkdir -p "$OUT/classes"
$JDK/bin/javac -nowarn --release 17 -d "$OUT/classes" tools/android/ArtTest.java \
  $J/LauncherArt.java $J/EmzPictures.java $J/PngWriter.java $J/SwfFonts.java $J/TtfWriter.java $J/GameFile.java
nice -n 19 $JDK/bin/java -cp "$OUT/classes" io.github.belmantegu.usfivpc.ArtTest "$GAME" "$OUT/art" \
  docs/mockups/launcher-game.html docs/mockups/launcher-game.css docs/mockups/launcher-game.js docs/mockups/launcher-game-ui.js
.venv/bin/python -I - "$OUT/art" <<'EOF'
import glob, os, sys
from PIL import Image, ImageChops
from fontTools.ttLib import TTFont
art, bad = sys.argv[1], 0
pngs = sorted(glob.glob(art + "/ui_extract/*/*.png"))
for p in pngs:
    ref = "private/" + p[len(art) + 1:]
    if not os.path.exists(ref):
        print("no reference:", ref); continue
    a, b = Image.open(p).convert("RGBA"), Image.open(ref).convert("RGBA")
    if a.size != b.size or ImageChops.difference(a, b).getbbox():
        print("DIFFERENT:", p); bad += 1
print("%d pictures compared with the Python tool's" % len(pngs))
for p in sorted(glob.glob(art + "/fonts/*.ttf")):
    j, r = TTFont(p), TTFont("private/fonts/" + os.path.basename(p))
    jc, rc = j.getBestCmap(), r.getBestCmap()            # ours has no glyph names (post 3.0): by glyph id
    if {c: j.getGlyphID(n) for c, n in jc.items()} != {c: r.getGlyphID(n) for c, n in rc.items()}:
        print("cmap differs:", p); bad += 1
    jg, rg = j["glyf"], r["glyf"]
    for code, name in rc.items():
        jn = jc.get(code, ".notdef")
        a, b = jg[jn], rg[name]
        pa = list(zip(*a.getCoordinates(jg)[::2])) if a.numberOfContours else []
        pb = list(zip(*b.getCoordinates(rg)[::2])) if b.numberOfContours else []
        ea = list(a.endPtsOfContours) if a.numberOfContours else []
        eb = list(b.endPtsOfContours) if b.numberOfContours else []
        if pa != pb or ea != eb or j["hmtx"][jn] != r["hmtx"][name]:
            print("glyph differs: %s U+%04X" % (p, code)); bad += 1; break
    print("%s: %d glyphs compared" % (os.path.basename(p), len(rc)))
sys.exit(1 if bad else 0)
EOF
