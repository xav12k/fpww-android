package io.github.belmantegu.usfivpc;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.DataFormatException;
import java.util.zip.Inflater;

/**
 * The game's UI fonts from its Scaleform fonts.gfx, as tools/font_extract.py reads them: a compressed Flash file
 * ("CFX" / "CWS": zlib after 8 bytes) whose DefineFont3 tags hold each font's glyph outlines (quadratic curves,
 * 20480 units to the em, y down), character codes, advances and ascent / descent. TtfWriter makes them TrueType.
 * What it does not do: kerning, the fonts' bounds tables, any other tag. Pure Java (JVM-testable).
 */
final class SwfFonts {
    /** A contour's segments: {0, x, y} the start, {1, x, y} a line to, {2, cx, cy, x, y} a curve to; SWF units. */
    static final class Font {
        String name;
        final List<List<int[]>> glyphs = new ArrayList<>();   /* per glyph: SwfFonts.shape's list */
        int[] codes, advances;
        int ascent, descent;
    }

    private SwfFonts() {}

    /** Every DefineFont3 of the file, in its order. */
    static List<Font> read(byte[] d) throws IOException {
        byte[] b = d;
        if (d.length > 8 && d[0] == 'C' && ((d[1] == 'F' && d[2] == 'X') || (d[1] == 'W' && d[2] == 'S'))) {
            Inflater inf = new Inflater();
            inf.setInput(d, 8, d.length - 8);
            ByteArrayOutputStream out = new ByteArrayOutputStream(d.length * 3);
            out.write(d, 0, 8);
            byte[] buf = new byte[1 << 16];
            try {
                while (!inf.finished()) {
                    int n = inf.inflate(buf);
                    if (n == 0 && inf.needsInput()) break;
                    out.write(buf, 0, n);
                }
            } catch (DataFormatException e) {
                throw new IOException("bad fonts.gfx: " + e.getMessage());
            } finally {
                inf.end();
            }
            b = out.toByteArray();
        }
        List<Font> fonts = new ArrayList<>();
        int p = 8 + (5 + 4 * ((b[8] & 255) >> 3) + 7) / 8 + 4;   /* after the frame RECT, the rate and the count */
        while (p + 2 <= b.length) {
            int code = u16(b, p), t = code >> 6, l = code & 63;
            p += 2;
            if (l == 63) { l = s32(b, p); p += 4; }
            if (t == 75) fonts.add(defineFont3(b, p));
            p += l;
            if (t == 0) break;
        }
        return fonts;
    }

    private static int u16(byte[] b, int p) { return (b[p] & 255) | (b[p + 1] & 255) << 8; }
    private static int s16(byte[] b, int p) { return (short) u16(b, p); }
    private static int s32(byte[] b, int p) { return u16(b, p) | u16(b, p + 2) << 16; }

    private static Font defineFont3(byte[] b, int p) {
        Font f = new Font();
        int flags = b[p + 2] & 255, nl = b[p + 4] & 255;
        f.name = new String(b, p + 5, nl, StandardCharsets.ISO_8859_1).trim().replaceAll("\0+$", "");
        int q = p + 5 + nl, ng = u16(b, q);
        q += 2;
        boolean wide = (flags & 8) != 0;
        int size = wide ? 4 : 2, base = q;
        int[] offs = new int[ng];
        for (int i = 0; i < ng; i++) offs[i] = wide ? s32(b, q + i * size) : u16(b, q + i * size);
        int codeOff = wide ? s32(b, q + ng * size) : u16(b, q + ng * size);
        for (int i = 0; i < ng; i++) f.glyphs.add(shape(b, base + offs[i]));
        q = base + codeOff;
        f.codes = new int[ng];
        for (int i = 0; i < ng; i++) f.codes[i] = u16(b, q + 2 * i);
        q += 2 * ng;
        f.advances = new int[ng];
        if ((flags & 0x80) != 0) {
            f.ascent = s16(b, q); f.descent = s16(b, q + 2);
            q += 6;
            for (int i = 0; i < ng; i++) f.advances[i] = s16(b, q + 2 * i);
        }
        return f;
    }

    /** Reads bits from the top of each byte down (SWF's bit fields). */
    private static final class Bits {
        final byte[] b;
        int p, bit;
        Bits(byte[] b, int p) { this.b = b; this.p = p; }

        int ub(int n) {
            int v = 0;
            for (int i = 0; i < n; i++) {
                v = v << 1 | ((b[p] >> (7 - bit)) & 1);
                if (++bit == 8) { bit = 0; p++; }
            }
            return v;
        }

        int sb(int n) {
            int v = ub(n);
            return n > 0 && (v & (1 << (n - 1))) != 0 ? v - (1 << n) : v;
        }
    }

    /** A glyph's SHAPE as its contours, one after the other, each starting with {0, x, y} (the tool's shape_contours). */
    static List<int[]> shape(byte[] b, int p) {
        Bits r = new Bits(b, p);
        int nfill = r.ub(4), nline = r.ub(4), x = 0, y = 0;
        List<int[]> contours = new ArrayList<>();
        boolean open = false;
        while (true) {
            if (r.ub(1) == 0) {                             /* a style change, or the end */
                int flags = r.ub(5);
                if (flags == 0) break;
                if ((flags & 1) != 0) {                     /* move to */
                    int n = r.ub(5);
                    x = r.sb(n); y = r.sb(n);
                    contours.add(new int[] {0, x, y});
                    open = true;
                }
                if ((flags & 2) != 0) r.ub(nfill);
                if ((flags & 4) != 0) r.ub(nfill);
                if ((flags & 8) != 0) r.ub(nline);
                if ((flags & 16) != 0) throw new IllegalStateException("new styles in a glyph");
            } else if (r.ub(1) == 1) {                      /* a straight edge */
                int n = r.ub(4) + 2;
                if (r.ub(1) == 1) { x += r.sb(n); y += r.sb(n); }
                else if (r.ub(1) == 1) y += r.sb(n);
                else x += r.sb(n);
                if (!open) { contours.add(new int[] {0, 0, 0}); open = true; }
                contours.add(new int[] {1, x, y});
            } else {                                        /* a curved edge */
                int n = r.ub(4) + 2;
                int cx = x + r.sb(n), cy = y + r.sb(n);
                x = cx + r.sb(n); y = cy + r.sb(n);
                if (!open) { contours.add(new int[] {0, 0, 0}); open = true; }
                contours.add(new int[] {2, cx, cy, x, y});
            }
        }
        return contours;
    }
}
