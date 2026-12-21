package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.net.Uri;

import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * The achievement pack's import (CONQUISTAS, IMPORTAR PACOTE): the zip that tools/achievements_pack.py --zip makes on
 * the player's PC from their own Steam (pack.json, UserGameStatsSchema_45760.bin, icons/<sha1>.jpg|.ppm), unpacked
 * into <data>/achievements/, where the runtime reads the names, descriptions and icons (steam_schema.c, ach_export.c,
 * the toast). Without it the achievements show their ids made readable and no icon, and Station-Z gets no images.
 * Checks: pack.json must name Steam app 45760; only the schema and image files with plain names are taken (nothing
 * else in the zip, no paths, no "..": a zip cannot write outside the folder), each file at most 4 MB and 64 MB in all.
 * The new files go into a staging folder first and replace the old ones only when the whole zip was read: a broken zip
 * leaves the old pack as it was.
 * The pack may also travel in the game folder as conquistas.zip (the phone package carries it): autoInstall puts it
 * in place before the game starts, when none is installed yet.
 * What it does not do: download anything, or touch the player's unlocks (achievements/state.json stays).
 */
final class AchPack {
    static final String SCHEMA = "UserGameStatsSchema_45760.bin";
    private static final long MAX_FILE = 4L << 20, MAX_TOTAL = 64L << 20;

    private AchPack() {}

    /** Whether the pack is in place (the schema file is there). */
    static boolean installed(File dataDir) {
        return new File(dataDir, "achievements/" + SCHEMA).isFile();
    }

    /** The pack's name when it travels inside the game folder (the phone package's zip carries it). */
    static final String IN_GAME = "conquistas.zip";

    /**
     * The pack found in the game folder (gameDir/conquistas.zip, put there with the game's zip) installed without
     * asking, once: only when no pack is installed yet, so one imported by hand is never replaced. Never throws: a
     * broken pack only leaves the achievements without names (logged).
     */
    static void autoInstall(Context c, File gameDir, File dataDir) {
        File zip = gameDir == null ? null : new File(gameDir, IN_GAME);
        if (zip == null || !zip.isFile() || installed(dataDir)) return;
        try {
            int n = importZip(c, Uri.fromFile(zip), dataDir);
            android.util.Log.i("usfiv-launcher", "achievement pack from the game folder: " + n + " icons");
        } catch (IOException | RuntimeException e) {
            android.util.Log.w("usfiv-launcher", "achievement pack in the game folder", e);
        }
    }

    /**
     * Unpacks the pack at [uri] into dataDir/achievements/.
     *
     * @return how many icons came with it
     * @throws IOException not a pack of this game, a broken zip, or too big (the message says which)
     */
    static int importZip(Context c, Uri uri, File dataDir) throws IOException {
        File dest = new File(dataDir, "achievements");
        File stage = new File(dataDir, "achievements.import");
        deleteTree(stage);
        if (!new File(stage, "icons").mkdirs()) throw new IOException("cannot write " + stage);
        boolean pack = false, schema = false;
        int icons = 0;
        long total = 0;
        try (InputStream raw = c.getContentResolver().openInputStream(uri)) {
            if (raw == null) throw new IOException("cannot read the file");
            ZipInputStream zip = new ZipInputStream(raw);
            for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
                if (e.isDirectory()) continue;
                String name = e.getName();
                File out;
                if (name.equals("pack.json")) {
                    JSONObject j = parse(read(zip, 64 * 1024));
                    if (j == null || j.optInt("steamAppId") != 45760) throw new IOException(Texts.get(c, "achPackOther"));
                    pack = true;
                    continue;
                } else if (name.equals(SCHEMA)) {
                    out = new File(stage, SCHEMA);
                    schema = true;
                } else if (name.startsWith("icons/") && isIcon(name.substring(6))) {
                    out = new File(stage, name);
                    icons++;
                } else {
                    continue;                                       /* anything else in the zip is ignored */
                }
                byte[] b = read(zip, MAX_FILE);
                total += b.length;
                if (total > MAX_TOTAL) throw new IOException(Texts.get(c, "achPackBig"));
                try (FileOutputStream f = new FileOutputStream(out)) { f.write(b); }
            }
        } catch (IOException e) {
            deleteTree(stage);
            throw e;
        } catch (RuntimeException e) {                              /* a zip that is not one: IllegalArgumentException */
            deleteTree(stage);
            throw new IOException(Texts.get(c, "achPackOther"));
        }
        if (!pack || !schema) {
            deleteTree(stage);
            throw new IOException(Texts.get(c, "achPackOther"));
        }
        /* swap in: the schema and the icons only (state.json, the unlocks, stays where it is) */
        if (!dest.isDirectory() && !dest.mkdirs()) throw new IOException("cannot write " + dest);
        deleteTree(new File(dest, "icons"));
        File oldSchema = new File(dest, SCHEMA);
        if (oldSchema.exists() && !oldSchema.delete()) throw new IOException("cannot replace " + oldSchema);
        if (!new File(stage, "icons").renameTo(new File(dest, "icons")) || !new File(stage, SCHEMA).renameTo(oldSchema)) {
            deleteTree(stage);
            throw new IOException("cannot move the pack into " + dest);
        }
        deleteTree(stage);
        return icons;
    }

    /** An icon file name the pack may carry: letters, digits, '_' or '-', then .jpg or .ppm (no folders). */
    static boolean isIcon(String n) {
        return n.matches("[A-Za-z0-9_-]{1,80}\\.(jpg|ppm)");
    }

    /** The current entry's bytes, at most [max] (more: the pack is refused as too big). */
    private static byte[] read(InputStream in, long max) throws IOException {
        java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[16384];
        for (int n; (n = in.read(buf)) > 0; ) {
            b.write(buf, 0, n);
            if (b.size() > max) throw new IOException("file too big in the pack");
        }
        return b.toByteArray();
    }

    private static JSONObject parse(byte[] b) {
        try { return new JSONObject(new String(b, StandardCharsets.UTF_8)); } catch (Exception e) { return null; }
    }

    private static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }
}
