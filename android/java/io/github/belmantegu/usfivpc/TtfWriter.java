package io.github.belmantegu.usfivpc;

import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * A game font (SwfFonts.Font) as a TrueType file, the same font tools/font_extract.py makes with fontTools: 1024
 * units to the em (the SWF's 20480 / 20, rounded half to even like Python's round), y up, the glyphs' quadratic
 * outlines as they are (a contour's last point dropped when it is its first, as fontTools' pen does), named
 * "uniXXXX" by their code (a repeated code: the first glyph), .notdef empty and 512 wide. Tables: cmap (format 4),
 * glyf / loca (long), head, hhea, hmtx, maxp, name, OS/2 (version 4), post (version 3: no glyph names).
 * What it does not do: hinting, kerning, codes above U+FFFF (the game's codes are 16-bit). Pure Java (JVM-testable).
 */
final class TtfWriter {
    private static final double K = 1 / 20.0;
    private static final int DATE = (int) 3850070400L;      /* seconds since 1904: a fixed date, the same file each time */

    private TtfWriter() {}

    /** One glyph's TrueType points. */
    private static final class Glyph {
        final List<int[]> pts = new ArrayList<>();          /* {x, y, onCurve} */
        final List<Integer> ends = new ArrayList<>();
        int adv, xMin, yMin, xMax, yMax;
    }

    private static int r(double v) { return (int) Math.rint(v); }

    private static Glyph outline(List<int[]> segs, int advance) {
        Glyph g = new Glyph();
        g.adv = advance;
        int i = 0;
        while (i < segs.size()) {
            int j = i + 1;
            while (j < segs.size() && segs.get(j)[0] != 0) j++;
            if (j - i >= 2) {                               /* the tool skips a lone move */
                int start = g.pts.size();
                int[] m = segs.get(i);
                g.pts.add(new int[] {r(m[1] * K), r(-m[2] * K), 1});
                for (int s = i + 1; s < j; s++) {
                    int[] e = segs.get(s);
                    if (e[0] == 1) g.pts.add(new int[] {r(e[1] * K), r(-e[2] * K), 1});
                    else { g.pts.add(new int[] {r(e[1] * K), r(-e[2] * K), 0}); g.pts.add(new int[] {r(e[3] * K), r(-e[4] * K), 1}); }
                }
                int end = g.pts.size() - 1;                  /* fontTools' TTGlyphPen.closePath */
                int[] a = g.pts.get(start), z = g.pts.get(end);
                if (end > start && a[0] == z[0] && a[1] == z[1]) { g.pts.remove(end); end--; }
                g.ends.add(end);
            }
            i = j;
        }
        if (!g.pts.isEmpty()) {
            g.xMin = g.yMin = Integer.MAX_VALUE; g.xMax = g.yMax = Integer.MIN_VALUE;
            for (int[] p : g.pts) {
                g.xMin = Math.min(g.xMin, p[0]); g.xMax = Math.max(g.xMax, p[0]);
                g.yMin = Math.min(g.yMin, p[1]); g.yMax = Math.max(g.yMax, p[1]);
            }
        }
        return g;
    }

    static byte[] build(SwfFonts.Font f) throws IOException {
        List<Glyph> glyphs = new ArrayList<>();
        Glyph notdef = new Glyph();
        notdef.adv = 512;
        glyphs.add(notdef);
        TreeMap<Integer, Integer> cmap = new TreeMap<>();
        for (int i = 0; i < f.glyphs.size(); i++) {
            int code = f.codes[i];
            if (cmap.containsKey(code) || code == 0xFFFF) continue;
            cmap.put(code, glyphs.size());
            glyphs.add(outline(f.glyphs.get(i), Math.max(0, r(f.advances[i] * K))));
        }
        int asc = r(f.ascent * K), desc = r(f.descent * K);
        if (asc == 0) asc = 880;
        if (desc == 0) desc = 200;

        /* glyf, loca and the totals the other tables need */
        ByteArrayOutputStream glyf = new ByteArrayOutputStream();
        DataOutputStream gd = new DataOutputStream(glyf);
        int[] loca = new int[glyphs.size() + 1];
        int maxPts = 0, maxCont = 0, advMax = 0, minLsb = Integer.MAX_VALUE, minRsb = Integer.MAX_VALUE, maxExt = Integer.MIN_VALUE;
        int bxMin = Integer.MAX_VALUE, byMin = Integer.MAX_VALUE, bxMax = Integer.MIN_VALUE, byMax = Integer.MIN_VALUE;
        long advSum = 0;
        int advCount = 0;
        for (int i = 0; i < glyphs.size(); i++) {
            Glyph g = glyphs.get(i);
            loca[i] = glyf.size();
            advMax = Math.max(advMax, g.adv);
            if (g.adv > 0) { advSum += g.adv; advCount++; }
            if (!g.pts.isEmpty()) {
                maxPts = Math.max(maxPts, g.pts.size());
                maxCont = Math.max(maxCont, g.ends.size());
                minLsb = Math.min(minLsb, g.xMin);
                minRsb = Math.min(minRsb, g.adv - g.xMax);
                maxExt = Math.max(maxExt, g.xMax);
                bxMin = Math.min(bxMin, g.xMin); byMin = Math.min(byMin, g.yMin);
                bxMax = Math.max(bxMax, g.xMax); byMax = Math.max(byMax, g.yMax);
                gd.writeShort(g.ends.size());
                gd.writeShort(g.xMin); gd.writeShort(g.yMin); gd.writeShort(g.xMax); gd.writeShort(g.yMax);
                for (int e : g.ends) gd.writeShort(e);
                gd.writeShort(0);                           /* no instructions */
                for (int[] p : g.pts) gd.writeByte(p[2]);   /* on-curve bit; x and y as 16-bit deltas */
                int last = 0;
                for (int[] p : g.pts) { gd.writeShort(p[0] - last); last = p[0]; }
                last = 0;
                for (int[] p : g.pts) { gd.writeShort(p[1] - last); last = p[1]; }
                while (glyf.size() % 4 != 0) gd.writeByte(0);
            }
        }
        loca[glyphs.size()] = glyf.size();
        if (bxMin == Integer.MAX_VALUE) { bxMin = byMin = bxMax = byMax = 0; minLsb = minRsb = maxExt = 0; }
        int n = glyphs.size();

        Map<String, byte[]> t = new LinkedHashMap<>();
        t.put("OS/2", os2(advCount == 0 ? 0 : (int) (advSum / advCount), cmap, asc, desc));
        t.put("cmap", cmap(cmap));
        t.put("glyf", glyf.toByteArray());
        Buf h = new Buf();                                  /* head */
        h.i32(0x00010000); h.i32(0x00010000); h.i32(0); h.i32(0x5F0F3CF5);
        h.u16(3); h.u16(1024); h.i32(0); h.i32(DATE); h.i32(0); h.i32(DATE);   /* created, modified: 2026-01-01 */
        h.u16(bxMin); h.u16(byMin); h.u16(bxMax); h.u16(byMax);
        h.u16(0); h.u16(8); h.u16(2); h.u16(1); h.u16(0);
        t.put("head", h.bytes());
        Buf hh = new Buf();                                 /* hhea */
        hh.i32(0x00010000); hh.u16(asc); hh.u16(-desc); hh.u16(0); hh.u16(advMax);
        hh.u16(minLsb); hh.u16(minRsb); hh.u16(maxExt); hh.u16(1); hh.u16(0); hh.u16(0);
        for (int i = 0; i < 5; i++) hh.u16(0);
        hh.u16(n);
        t.put("hhea", hh.bytes());
        Buf hm = new Buf();                                 /* hmtx: the left side bearing is xMin */
        for (Glyph g : glyphs) { hm.u16(g.adv); hm.u16(g.pts.isEmpty() ? 0 : g.xMin); }
        t.put("hmtx", hm.bytes());
        Buf lo = new Buf();
        for (int v : loca) lo.i32(v);
        t.put("loca", lo.bytes());
        Buf mx = new Buf();                                 /* maxp 1.0 */
        mx.i32(0x00010000); mx.u16(n); mx.u16(maxPts); mx.u16(maxCont); mx.u16(0); mx.u16(0); mx.u16(2);
        for (int i = 0; i < 8; i++) mx.u16(0);
        t.put("maxp", mx.bytes());
        t.put("name", name(f.name));
        Buf po = new Buf();                                 /* post 3.0 */
        po.i32(0x00030000); po.i32(0); po.u16(-100); po.u16(50); po.i32(0); po.i32(0); po.i32(0); po.i32(0); po.i32(0);
        t.put("post", po.bytes());
        return assemble(t);
    }

    /** Big-endian bytes. */
    private static final class Buf {
        final ByteArrayOutputStream b = new ByteArrayOutputStream();
        void u16(int v) { b.write(v >> 8); b.write(v); }
        void i32(int v) { u16(v >>> 16); u16(v & 0xFFFF); }
        byte[] bytes() { return b.toByteArray(); }
    }

    /** Format 4: runs of codes whose glyphs follow each other share a segment (idDelta), then the 0xFFFF end. */
    private static byte[] cmap(TreeMap<Integer, Integer> map) {
        List<int[]> segs = new ArrayList<>();               /* {start, end, delta} */
        for (Map.Entry<Integer, Integer> e : map.entrySet()) {
            int c = e.getKey(), g = e.getValue();
            int[] last = segs.isEmpty() ? null : segs.get(segs.size() - 1);
            if (last != null && last[1] == c - 1 && ((last[2] + c) & 0xFFFF) == g) last[1] = c;
            else segs.add(new int[] {c, c, (g - c) & 0xFFFF});
        }
        segs.add(new int[] {0xFFFF, 0xFFFF, 1});
        int sc = segs.size(), sr = 2 * Integer.highestOneBit(sc), es = Integer.numberOfTrailingZeros(sr / 2);
        Buf s = new Buf();
        s.u16(4); s.u16(16 + 8 * sc); s.u16(0);
        s.u16(2 * sc); s.u16(sr); s.u16(es); s.u16(2 * sc - sr);
        for (int[] g : segs) s.u16(g[1]);
        s.u16(0);
        for (int[] g : segs) s.u16(g[0]);
        for (int[] g : segs) s.u16(g[2]);
        for (int i = 0; i < sc; i++) s.u16(0);
        Buf c = new Buf();
        c.u16(0); c.u16(1); c.u16(3); c.u16(1); c.i32(12);
        c.b.write(s.bytes(), 0, s.b.size());
        return c.bytes();
    }

    private static byte[] name(String family) {
        String ps = family.replaceAll("[^A-Za-z0-9-]", "");
        String[] s = {family, "Regular", family + " Regular", family, "Version 1.0", ps.isEmpty() ? "Font" : ps};
        int[] ids = {1, 2, 3, 4, 5, 6};
        Buf b = new Buf();
        b.u16(0); b.u16(ids.length); b.u16(6 + 12 * ids.length);
        int off = 0;
        List<byte[]> data = new ArrayList<>();
        for (int i = 0; i < ids.length; i++) {
            byte[] d = s[i].getBytes(StandardCharsets.UTF_16BE);
            b.u16(3); b.u16(1); b.u16(0x409); b.u16(ids[i]); b.u16(d.length); b.u16(off);
            off += d.length;
            data.add(d);
        }
        for (byte[] d : data) b.b.write(d, 0, d.length);
        return b.bytes();
    }

    private static byte[] os2(int avg, TreeMap<Integer, Integer> map, int asc, int desc) {
        Buf o = new Buf();
        o.u16(4); o.u16(avg); o.u16(400); o.u16(5); o.u16(0);
        o.u16(665); o.u16(716); o.u16(0); o.u16(143); o.u16(665); o.u16(716); o.u16(0); o.u16(491);
        o.u16(51); o.u16(265); o.u16(0);
        for (int i = 0; i < 10; i++) o.b.write(0);          /* panose */
        o.i32(1); o.i32(0); o.i32(0); o.i32(0);              /* Unicode ranges: Basic Latin (the font covers more) */
        o.b.write('N'); o.b.write('O'); o.b.write('N'); o.b.write('E');
        o.u16(0x40);                                        /* regular */
        o.u16(map.isEmpty() ? 0 : Math.min(map.firstKey(), 0xFFFF)); o.u16(map.isEmpty() ? 0 : Math.min(map.lastKey(), 0xFFFF));
        o.u16(asc); o.u16(-desc); o.u16(0); o.u16(asc); o.u16(desc);
        o.i32(1); o.i32(0);                                  /* code pages: Latin 1 */
        o.u16(0); o.u16(0); o.u16(0); o.u16(32); o.u16(0);
        return o.bytes();
    }

    /** The table directory (tags sorted), each table 4-byte aligned, then head's checkSumAdjustment. */
    private static byte[] assemble(Map<String, byte[]> tables) throws IOException {
        TreeMap<String, byte[]> t = new TreeMap<>(tables);
        int n = t.size(), sr = 16 * Integer.highestOneBit(n), es = Integer.numberOfTrailingZeros(Integer.highestOneBit(n));
        Buf out = new Buf();
        out.i32(0x00010000); out.u16(n); out.u16(sr); out.u16(es); out.u16(16 * n - sr);
        int off = 12 + 16 * n, headAt = 0;
        for (Map.Entry<String, byte[]> e : t.entrySet()) {
            byte[] d = e.getValue();
            for (char ch : e.getKey().toCharArray()) out.b.write(ch);
            out.i32((int) sum(d));
            out.i32(off);
            out.i32(d.length);
            if (e.getKey().equals("head")) headAt = off;
            off += (d.length + 3) & ~3;
        }
        for (byte[] d : t.values()) { out.b.write(d); for (int i = d.length; i % 4 != 0; i++) out.b.write(0); }
        byte[] font = out.bytes();
        int adj = (int) (0xB1B0AFBAL - sum(font));
        font[headAt + 8] = (byte) (adj >> 24); font[headAt + 9] = (byte) (adj >> 16);
        font[headAt + 10] = (byte) (adj >> 8); font[headAt + 11] = (byte) adj;
        return font;
    }

    private static long sum(byte[] d) {
        long s = 0;
        for (int i = 0; i < d.length; i += 4) {
            long v = 0;
            for (int k = 0; k < 4; k++) v = v << 8 | (i + k < d.length ? d[i + k] & 255 : 0);
            s += v;
        }
        return s & 0xFFFFFFFFL;
    }
}
