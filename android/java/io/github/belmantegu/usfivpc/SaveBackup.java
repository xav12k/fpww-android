package io.github.belmantegu.usfivpc;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/** Save backup and restore as pure file logic (java.io / java.util.zip only, JVM-testable). */
final class SaveBackup {
    private SaveBackup() {}

    /** Writes every file and directory under {@code dir} to {@code out} as a zip (the stream is finished, not closed). */
    static void zip(File dir, OutputStream out) throws IOException {
        ZipOutputStream zip = new ZipOutputStream(out);
        zipDir(dir, "", zip);
        zip.finish();
        zip.flush();
    }

    private static void zipDir(File dir, String prefix, ZipOutputStream zip) throws IOException {
        File[] files = dir.listFiles();
        if (files == null) return;
        for (File f : files) {
            String name = prefix + f.getName();
            if (f.isDirectory()) {
                zip.putNextEntry(new ZipEntry(name + "/"));
                zip.closeEntry();
                zipDir(f, name + "/", zip);
            } else {
                zip.putNextEntry(new ZipEntry(name));
                try (InputStream in = new FileInputStream(f)) {
                    copy(in, zip);
                }
                zip.closeEntry();
            }
        }
    }

    /**
     * Extracts the backup next to {@code saves}, then swaps it in: a failure
     * midway leaves the current saves untouched.
     */
    static void restore(File saves, InputStream zipIn) throws IOException {
        File parent = saves.getParentFile();
        File incoming = new File(parent, saves.getName() + ".restore"), old = new File(parent, saves.getName() + ".old");
        deleteTree(incoming);
        deleteTree(old);
        int files = 0;
        try (ZipInputStream in = new ZipInputStream(zipIn)) {
            ZipEntry e;
            while ((e = in.getNextEntry()) != null) {
                String name = e.getName();
                if (!safe(name)) continue;
                File out = new File(incoming, name);
                if (e.isDirectory()) { out.mkdirs(); continue; }
                out.getParentFile().mkdirs();
                try (OutputStream o = new FileOutputStream(out)) {
                    copy(in, o);
                }
                ++files;
            }
        } catch (IOException e) {
            deleteTree(incoming);
            throw e;
        } catch (RuntimeException e) {
            // a damaged header (bad UTF-8 name, ...) is an unchecked IllegalArgumentException
            deleteTree(incoming);
            throw new IOException("the backup is damaged", e);
        }
        if (files == 0) {
            deleteTree(incoming);
            throw new IOException("the backup has no saves in it");
        }
        parent.mkdirs();
        if (saves.exists() && !saves.renameTo(old)) {
            deleteTree(incoming);
            throw new IOException("cannot move the current saves aside");
        }
        if (!incoming.renameTo(saves)) {
            old.renameTo(saves);  // put the current saves back
            throw new IOException("cannot put the backup in place");
        }
        deleteTree(old);
    }

    /** False for absolute names and any ".." path segment (either separator); "a..b" is a fine name. */
    /**
     * Restores from a .zip on disk, after checking the whole archive: opened as a ZipFile its central directory must
     * be there and every entry readable. A backup cut short (a copy that ran out of space) used to restore the
     * entries that were complete, silently; now it is refused and the current saves stay as they are.
     */
    static void restoreFile(File saves, File zip) throws IOException {
        try (java.util.zip.ZipFile z = new java.util.zip.ZipFile(zip)) {
            byte[] buf = new byte[1 << 16];
            for (java.util.Enumeration<? extends java.util.zip.ZipEntry> e = z.entries(); e.hasMoreElements(); ) {
                java.util.zip.ZipEntry entry = e.nextElement();
                if (entry.isDirectory()) continue;
                try (InputStream in = z.getInputStream(entry)) {
                    while (in.read(buf) > 0) { /* CRC and length are checked at the end of each entry */ }
                }
            }
        } catch (IOException | RuntimeException e) {
            throw new IOException("the backup is damaged or incomplete", e);
        }
        try (InputStream in = new java.io.FileInputStream(zip)) {
            restore(saves, in);
        }
    }

    static boolean safe(String name) {
        if (name.isEmpty() || name.startsWith("/") || name.startsWith("\\")) return false;
        for (String part : name.split("[/\\\\]")) if (part.equals("..")) return false;
        return true;
    }

    static void deleteTree(File f) {
        File[] children = f.listFiles();
        if (children != null) for (File c : children) deleteTree(c);
        f.delete();
    }

    private static long copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[1 << 16];
        long n = 0;
        for (int r; (r = in.read(buf)) > 0; ) { out.write(buf, 0, r); n += r; }
        return n;
    }
}
