package io.github.belmantegu.usfivpc;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.zip.DataFormatException;
import java.util.zip.Inflater;

/**
 * The game's UI pictures (its .emz files) as pixels, as tools/ui_extract.py makes them for the browser's mock-up:
 * a .emz is "#EMZ", a checksum, the unpacked size, then raw deflate; the unpacked data is the game's EMB container
 * holding DDS textures. The n-th DDS found (any offset, the same scan as the tool's) is picture n, so the names the
 * launcher uses (<emz name>_<n>.png) mean the same pictures on the phone. DXT1 / DXT3 / DXT5 are decoded the way
 * Pillow does (the tool's decoder: 5/6-bit colours widened, the in-between colours and alphas by integer division),
 * the plain ones (A8R8G8B8 and other bit masks) by their masks.
 * What it does not do: the mip levels (only the full size), cube maps or the DX10 formats (the launcher uses none;
 * such a picture is null, as the tool leaves it a .dds). Pure Java (JVM-testable).
 */
final class EmzPictures {
    /** A picture: non-premultiplied ARGB, one int per pixel, rows from the top. */
    static final class Picture {
        final int w, h;
        final int[] argb;
        Picture(int w, int h) { this.w = w; this.h = h; argb = new int[w * h]; }
    }

    private EmzPictures() {}

    /** The EMB inside a .emz (raw deflate after 16 bytes); anything else is returned as it is. */
    static byte[] unpack(byte[] data) throws IOException {
        if (data.length < 16 || data[0] != '#' || data[1] != 'E' || data[2] != 'M' || data[3] != 'Z') return data;
        Inflater inf = new Inflater(true);
        inf.setInput(data, 16, data.length - 16);
        ByteArrayOutputStream out = new ByteArrayOutputStream(data.length * 4);
        byte[] buf = new byte[1 << 16];
        try {
            while (!inf.finished()) {
                int n = inf.inflate(buf);
                if (n == 0 && (inf.needsInput() || inf.needsDictionary())) break;   /* truncated: what came out */
                out.write(buf, 0, n);
            }
        } catch (DataFormatException e) {
            throw new IOException("bad .emz: " + e.getMessage());
        } finally {
            inf.end();
        }
        return out.toByteArray();
    }

    /** The pictures of an unpacked EMB (or a bare DDS), in the tool's order; null entries for formats not decoded. */
    static java.util.List<Picture> pictures(byte[] buf, java.util.Set<Integer> only) {
        java.util.List<Picture> out = new java.util.ArrayList<>();
        int at = 0;
        while ((at = indexOf(buf, at)) >= 0) {
            int size = ddsSize(buf, at);
            if (size == 0) { at += 4; continue; }
            out.add(only == null || only.contains(out.size()) ? decode(buf, at) : null);
            at += size;
        }
        return out;
    }

    private static int indexOf(byte[] b, int from) {
        for (int i = Math.max(0, from); i + 4 <= b.length; i++)
            if (b[i] == 'D' && b[i + 1] == 'D' && b[i + 2] == 'S' && b[i + 3] == ' ') return i;
        return -1;
    }

    private static int u32(byte[] b, int p) { return (b[p] & 255) | (b[p + 1] & 255) << 8 | (b[p + 2] & 255) << 16 | (b[p + 3] & 255) << 24; }
    private static int u16(byte[] b, int p) { return (b[p] & 255) | (b[p + 1] & 255) << 8; }
    private static boolean fourcc(byte[] b, int p, String s) {
        for (int i = 0; i < 4; i++) if (b[p + i] != s.charAt(i)) return false;
        return true;
    }

    /** The byte size of the DDS at at (header + every mip level), or 0 (the tool's dds_size). */
    static int ddsSize(byte[] b, int at) {
        if (at + 128 > b.length) return 0;
        long h = u32(b, at + 12) & 0xFFFFFFFFL, w = u32(b, at + 16) & 0xFFFFFFFFL;
        int mips = Math.max(1, u32(b, at + 28));
        int flags = u32(b, at + 80), bits = u32(b, at + 88);
        long total = 128;
        for (int m = 0; m < mips && total < b.length; m++) {
            long mw = Math.max(1, w >> Math.min(m, 62)), mh = Math.max(1, h >> Math.min(m, 62));
            if ((flags & 4) != 0) {
                int bsize = fourcc(b, at + 84, "DXT1") ? 8 : 16;
                total += Math.max(1, (mw + 3) / 4) * Math.max(1, (mh + 3) / 4) * bsize;
            } else {
                total += mw * mh * Math.max(1, bits / 8);
            }
        }
        return (int) Math.min(total, b.length - at);
    }

    /** The full-size level of the DDS at at; null for a format not handled or a cut-short file. */
    static Picture decode(byte[] b, int at) {
        int h = u32(b, at + 12), w = u32(b, at + 16), flags = u32(b, at + 80);
        if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return null;
        int p = at + 128;
        Picture pic = new Picture(w, h);
        if ((flags & 4) != 0) {
            int kind = fourcc(b, at + 84, "DXT1") ? 1 : fourcc(b, at + 84, "DXT3") ? 3 : fourcc(b, at + 84, "DXT5") ? 5 : 0;
            if (kind == 0) return null;
            int bs = kind == 1 ? 8 : 16, bw = (w + 3) / 4, bh = (h + 3) / 4;
            if (p + (long) bw * bh * bs > b.length) return null;
            int[] block = new int[16];
            for (int by = 0; by < bh; by++)
                for (int bx = 0; bx < bw; bx++, p += bs) {
                    if (kind == 1) color(b, p, false, block);
                    else { color(b, p + 8, true, block); if (kind == 3) alpha3(b, p, block); else alpha5(b, p, block); }
                    for (int i = 0; i < 16; i++) {
                        int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                        if (x < w && y < h) pic.argb[y * w + x] = block[i];
                    }
                }
            return pic;
        }
        int bits = u32(b, at + 88), bpp = bits / 8;
        if (bpp < 1 || bpp > 4 || p + (long) w * h * bpp > b.length) return null;
        int[] mask = {u32(b, at + 92), u32(b, at + 96), u32(b, at + 100), (flags & 1) != 0 ? u32(b, at + 104) : 0};
        boolean rgb = (flags & 0x40) != 0 || mask[0] != 0;
        for (int i = 0; i < w * h; i++, p += bpp) {
            int v = 0;
            for (int k = 0; k < bpp; k++) v |= (b[p + k] & 255) << (8 * k);
            int r = channel(v, mask[0]), g = rgb ? channel(v, mask[1]) : r, bl = rgb ? channel(v, mask[2]) : r;
            int a = mask[3] != 0 ? channel(v, mask[3]) : 255;
            pic.argb[i] = a << 24 | r << 16 | g << 8 | bl;
        }
        return pic;
    }

    /** A masked channel widened to 8 bits. */
    private static int channel(int v, int mask) {
        if (mask == 0) return 0;
        int shift = Integer.numberOfTrailingZeros(mask), width = Integer.bitCount(mask);
        int c = (v & mask) >>> shift;
        if (width >= 8) return c >>> (width - 8);
        return c * 255 / ((1 << width) - 1);
    }

    /** A DXT colour block: 4 colours (or 3 and transparent black, DXT1 with c0 <= c1), 2 bits per pixel. */
    private static void color(byte[] b, int p, boolean separateAlpha, int[] out) {
        int c0 = u16(b, p), c1 = u16(b, p + 2), lut = u32(b, p + 4);
        int[] r = new int[4], g = new int[4], bl = new int[4], a = {255, 255, 255, 255};
        r[0] = wide5(c0 >> 11); g[0] = wide6(c0 >> 5); bl[0] = wide5(c0);
        r[1] = wide5(c1 >> 11); g[1] = wide6(c1 >> 5); bl[1] = wide5(c1);
        if (c0 > c1 || separateAlpha) {
            r[2] = (2 * r[0] + r[1]) / 3; g[2] = (2 * g[0] + g[1]) / 3; bl[2] = (2 * bl[0] + bl[1]) / 3;
            r[3] = (r[0] + 2 * r[1]) / 3; g[3] = (g[0] + 2 * g[1]) / 3; bl[3] = (bl[0] + 2 * bl[1]) / 3;
        } else {
            r[2] = (r[0] + r[1]) / 2; g[2] = (g[0] + g[1]) / 2; bl[2] = (bl[0] + bl[1]) / 2;
            a[3] = 0;                                       /* r, g, b of colour 3 stay 0 */
        }
        for (int i = 0; i < 16; i++) {
            int k = (lut >>> (2 * i)) & 3;
            out[i] = a[k] << 24 | r[k] << 16 | g[k] << 8 | bl[k];
        }
    }

    private static int wide5(int v) { v &= 31; return v << 3 | v >> 2; }
    private static int wide6(int v) { v &= 63; return v << 2 | v >> 4; }

    /** DXT3: 4 bits of alpha per pixel. */
    private static void alpha3(byte[] b, int p, int[] px) {
        for (int i = 0; i < 16; i++) {
            int v = (b[p + i / 2] >> ((i & 1) * 4)) & 15;
            px[i] = (px[i] & 0xFFFFFF) | (v << 4 | v) << 24;
        }
    }

    /** DXT5: two alphas and 6 (or 4, 0 and 255) between them, 3 bits per pixel. */
    private static void alpha5(byte[] b, int p, int[] px) {
        int a0 = b[p] & 255, a1 = b[p + 1] & 255;
        int[] a = new int[8];
        a[0] = a0; a[1] = a1;
        if (a0 > a1) for (int i = 2; i < 8; i++) a[i] = ((8 - i) * a0 + (i - 1) * a1) / 7;
        else { for (int i = 2; i < 6; i++) a[i] = ((6 - i) * a0 + (i - 1) * a1) / 5; a[6] = 0; a[7] = 255; }
        long lut = 0;
        for (int i = 0; i < 6; i++) lut |= (long) (b[p + 2 + i] & 255) << (8 * i);
        for (int i = 0; i < 16; i++) px[i] = (px[i] & 0xFFFFFF) | a[(int) (lut >>> (3 * i)) & 7] << 24;
    }
}
