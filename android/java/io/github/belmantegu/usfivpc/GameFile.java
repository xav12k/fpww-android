package io.github.belmantegu.usfivpc;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.zip.GZIPInputStream;

/**
 * A file of the player's game folder by the path the game uses (resource/ui/option/option.emz), as the runtime finds
 * it: every folder and the name matched in any case (a copy made on Windows or on a FAT card can change it), and
 * `name.usz` (gzip of `name`, tools/pack_game.py) read as `name` (runtime/src/packfile.c does the same for the game).
 * What it does not do: write, or look anywhere but under the folder it is given. Pure java.io (JVM-testable).
 */
final class GameFile {
    private GameFile() {}

    /** The file on disk for rel ("a/b/c.emz"): the plain one, else its .usz; null when neither is there. */
    static File find(File root, String rel) {
        String[] parts = rel.split("/");
        File dir = root;
        for (int i = 0; i < parts.length - 1 && dir != null; i++) dir = child(dir, parts[i], true);
        if (dir == null) return null;
        String name = parts[parts.length - 1];
        File f = child(dir, name, false);
        return f != null ? f : child(dir, name + ".usz", false);
    }

    /** Whether rel is a folder of the game (any case). */
    static boolean isDir(File root, String rel) {
        File dir = root;
        for (String p : rel.split("/")) { dir = child(dir, p, true); if (dir == null) return false; }
        return true;
    }

    /** The whole file, inflated when it is stored as .usz; null when it is not there. */
    static byte[] read(File root, String rel) throws IOException {
        File f = find(root, rel);
        if (f == null) return null;
        try (InputStream raw = new FileInputStream(f);
             InputStream in = f.getName().toLowerCase(java.util.Locale.ROOT).endsWith(".usz") ? new GZIPInputStream(raw, 65536) : raw) {
            ByteArrayOutputStream out = new ByteArrayOutputStream((int) Math.min(Integer.MAX_VALUE - 8, f.length() * 2));
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
            return out.toByteArray();
        }
    }

    /** dir's entry called name in any case (the exact name first: no listing needed then). */
    private static File child(File dir, String name, boolean wantDir) {
        File exact = new File(dir, name);
        if (wantDir ? exact.isDirectory() : exact.isFile()) return exact;
        String[] names = dir.list();
        if (names == null) return null;
        for (String n : names) {
            if (!n.equalsIgnoreCase(name)) continue;
            File f = new File(dir, n);
            if (wantDir ? f.isDirectory() : f.isFile()) return f;
        }
        return null;
    }
}
