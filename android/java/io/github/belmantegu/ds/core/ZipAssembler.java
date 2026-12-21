package io.github.belmantegu.ds.core;

import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * Builds the diagnostics ZIP (pure Java, JVM-tested; the Diablo III port's diag/ZipAssembler): text entries, the
 * tail of a log (the end of a long log is what matters), whole small files. Nothing leaves the phone from here: the
 * caller hands in the stream (the file the player picked, or the one the share sheet sends).
 */
public final class ZipAssembler {
    /** The last bytes of a log that go in. */
    public static final long LOG_TAIL = 2L << 20;
    /** Small files (the settings file, args.txt) go in whole; bigger ones are skipped. */
    public static final long WHOLE_MAX = 1L << 20;

    public interface Item {
        /** Writes the entry; false when there is nothing to write (a missing file): no entry is made. */
        boolean writeTo(ZipOutputStream zip) throws IOException;
    }

    private ZipAssembler() {}

    public static void write(OutputStream out, List<Item> items) throws IOException {
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            for (Item item : items) item.writeTo(zip);
        }
    }

    /** "<id>-diagnostico-AAAAMMDD-HHMM.zip" (Portuguese) or "<id>-diagnostics-...". */
    public static String fileName(String gameId, Date when, boolean portuguese) {
        return gameId + (portuguese ? "-diagnostico-" : "-diagnostics-") + new SimpleDateFormat("yyyyMMdd-HHmm", Locale.US).format(when) + ".zip";
    }

    public static Item text(String name, String body) {
        return zip -> {
            if (body == null) return false;
            zip.putNextEntry(new ZipEntry(name));
            zip.write(body.getBytes(StandardCharsets.UTF_8));
            zip.closeEntry();
            return true;
        };
    }

    /** The last `max` bytes of a file, under `name`; absent or empty files add nothing. */
    public static Item tail(String name, File file, long max) {
        return zip -> {
            if (file == null || !file.isFile() || file.length() == 0) return false;
            try (RandomAccessFile in = new RandomAccessFile(file, "r")) {
                in.seek(Math.max(0, in.length() - max));
                zip.putNextEntry(new ZipEntry(name));
                byte[] buf = new byte[1 << 16];
                int n;
                while ((n = in.read(buf)) > 0) zip.write(buf, 0, n);
                zip.closeEntry();
            }
            return true;
        };
    }

    /** A small file in whole; one over `max` bytes is skipped. */
    public static Item whole(String name, File file, long max) {
        return zip -> file != null && file.isFile() && file.length() <= max && tail(name, file, max).writeTo(zip);
    }

    /** The last `limit` bytes of a text file as a string, from a line start when it was cut ("" when missing). */
    public static String tailText(File f, long limit) {
        if (f == null || !f.isFile()) return "";
        try (RandomAccessFile in = new RandomAccessFile(f, "r")) {
            long len = in.length(), start = Math.max(0, len - limit);
            in.seek(start);
            byte[] data = new byte[(int) (len - start)];
            in.readFully(data);
            String s = new String(data, StandardCharsets.UTF_8);
            if (start > 0) {
                int nl = s.indexOf('\n');
                if (nl >= 0 && nl < s.length() - 1) s = s.substring(nl + 1);
            }
            return s;
        } catch (IOException e) {
            return "";
        }
    }

    /** The first `limit` bytes of a text file ("" when missing): the runtime names the GPU at start. */
    public static String headText(File f, int limit) {
        if (f == null || !f.isFile()) return "";
        try (RandomAccessFile in = new RandomAccessFile(f, "r")) {
            byte[] data = new byte[(int) Math.min(limit, in.length())];
            in.readFully(data);
            return new String(data, StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }
}
