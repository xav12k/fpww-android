package io.github.belmantegu.usfivpc;

import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.util.zip.CRC32;
import java.util.zip.Deflater;
import java.util.zip.DeflaterOutputStream;

/**
 * A picture (EmzPictures.Picture) as an 8-bit RGBA PNG, with each row's filter picked by the usual smallest-sum
 * guess. Written here rather than through android.graphics.Bitmap so the alpha is kept exactly (a Bitmap is
 * premultiplied: faint pixels would come back changed) and so the same code runs in the PC test.
 * What it does not do: palettes, interlacing, colour profiles. Pure Java (JVM-testable).
 */
final class PngWriter {
    private PngWriter() {}

    static void write(EmzPictures.Picture pic, OutputStream out) throws IOException {
        int w = pic.w, h = pic.h, stride = w * 4;
        ByteArrayOutputStream idat = new ByteArrayOutputStream(stride * h / 3 + 64);
        Deflater def = new Deflater(6);
        try (DeflaterOutputStream z = new DeflaterOutputStream(idat, def, 1 << 16)) {
            byte[] prev = new byte[stride], cur = new byte[stride], best = new byte[stride + 1], tryRow = new byte[stride + 1];
            for (int y = 0; y < h; y++) {
                for (int x = 0; x < w; x++) {
                    int c = pic.argb[y * w + x];
                    cur[4 * x] = (byte) (c >> 16); cur[4 * x + 1] = (byte) (c >> 8); cur[4 * x + 2] = (byte) c; cur[4 * x + 3] = (byte) (c >>> 24);
                }
                long bestSum = Long.MAX_VALUE;
                for (int f = 0; f < 5; f++) {
                    long sum = filter(f, cur, prev, tryRow);
                    if (sum < bestSum) { bestSum = sum; byte[] t = best; best = tryRow; tryRow = t; }
                }
                z.write(best, 0, stride + 1);
                byte[] t = prev; prev = cur; cur = t;
            }
        } finally {
            def.end();
        }
        DataOutputStream d = new DataOutputStream(out);
        d.write(new byte[] {(byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'});
        ByteArrayOutputStream ihdr = new ByteArrayOutputStream();
        DataOutputStream ih = new DataOutputStream(ihdr);
        ih.writeInt(w); ih.writeInt(h);
        ih.write(new byte[] {8, 6, 0, 0, 0});                /* 8 bits, RGBA, deflate, adaptive filters, no interlace */
        chunk(d, "IHDR", ihdr.toByteArray());
        chunk(d, "IDAT", idat.toByteArray());
        chunk(d, "IEND", new byte[0]);
        d.flush();
    }

    /** One row through filter f (0 none, 1 sub, 2 up, 3 average, 4 Paeth) into out (filter byte first); the sum of
     *  the bytes as signed values, the smaller the better. */
    private static long filter(int f, byte[] cur, byte[] prev, byte[] out) {
        out[0] = (byte) f;
        long sum = 0;
        for (int i = 0; i < cur.length; i++) {
            int x = cur[i] & 255, a = i >= 4 ? cur[i - 4] & 255 : 0, b = prev[i] & 255, c = i >= 4 ? prev[i - 4] & 255 : 0;
            int v;
            switch (f) {
                case 1: v = x - a; break;
                case 2: v = x - b; break;
                case 3: v = x - ((a + b) >> 1); break;
                case 4: {
                    int p = a + b - c, pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c);
                    v = x - (pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
                    break;
                }
                default: v = x;
            }
            out[i + 1] = (byte) v;
            sum += Math.abs((byte) v);
        }
        return sum;
    }

    private static void chunk(DataOutputStream d, String type, byte[] data) throws IOException {
        byte[] t = type.getBytes(java.nio.charset.StandardCharsets.US_ASCII);
        d.writeInt(data.length);
        d.write(t);
        d.write(data);
        CRC32 crc = new CRC32();
        crc.update(t);
        crc.update(data);
        d.writeInt((int) crc.getValue());
    }
}
