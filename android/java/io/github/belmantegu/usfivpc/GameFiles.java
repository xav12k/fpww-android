package io.github.belmantegu.usfivpc;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * The player's files on the device: where the game and the saves live, and how the game gets there. From the CoD2 /
 * Diablo III ports' shared home screen, for a PC game: the Steam folder ("Super Street Fighter IV - Arcade Edition",
 * 16 GB) copied anywhere on the phone is read where it is (Options, Game folder: it needs "access to all files"
 * once), or a .zip of it (Game files) / the OBB of an XAPK is extracted into the app's own folder (files/game).
 * Every method that copies runs on a worker thread of the caller's.
 */
final class GameFiles {
    /** Progress of a copy: a line of text and a fraction (negative: unknown). */
    interface Progress {
        void report(String line, float fraction);
    }

    private final Activity activity;

    GameFiles(Activity activity) {
        this.activity = activity;
    }

    private SharedPreferences prefs() { return activity.getSharedPreferences("launcher", Activity.MODE_PRIVATE); }

    /** Where a .zip or the OBB is extracted: the app's own folder (no permission needed). */
    File appGameDir() { return new File(activity.getExternalFilesDir(null), "game"); }

    /** The game folder in use: the one the player chose (read in place), else the app's own. */
    File gameDir() {
        String chosen = prefs().getString("game", "");
        if (!chosen.isEmpty() && isGame(new File(chosen))) return new File(chosen);
        File app = appGameDir();
        File root = findExecutableDir(app, 0);
        return root != null ? root : app;
    }

    void setGameDir(File dir) { prefs().edit().putString("game", dir.getPath()).apply(); }

    /** Everything the game writes (the runtime's data folder: drive_c with the save, remote, the game's own files). */
    File saveDir() { File d = new File(activity.getExternalFilesDir(null), "data"); d.mkdirs(); return d; }

    boolean gameReady() { return isGame(gameDir()); }

    /**
     * Whether the folder's SSFIV.exe is the one the port is recompiled from: the Steam build of 21 April 2015 (the
     * last Ultra update; PE timestamp 0x5536698C, entry 0x4CCC2B). Another build (an older patch, a repack) has its
     * code elsewhere: the game stopped at its first instruction and the app closed without a word (two Xiaomi
     * reports, entry 0x4C522B). Reads the header only. True when the file cannot be read (the game then says why).
     */
    static boolean exeSupported(File dir) {
        File exe = null;
        String[] names = dir == null ? null : dir.list();
        if (names != null) for (String n : names) if (n.equalsIgnoreCase("SSFIV.exe")) exe = new File(dir, n);
        if (exe == null) return true;
        try (java.io.RandomAccessFile f = new java.io.RandomAccessFile(exe, "r")) {
            f.seek(0x3C);
            int pe = Integer.reverseBytes(f.readInt());
            f.seek(pe + 8);
            int stamp = Integer.reverseBytes(f.readInt());
            f.seek(pe + 24 + 16);
            int entry = Integer.reverseBytes(f.readInt());
            return stamp == 0x5536698C && entry == 0x4CCC2B;
        } catch (IOException | RuntimeException e) {
            return true;
        }
    }

    /**
     * Which copy of the game the folder is: "full" (the Steam folder, about 16 GB), "lite" (the phone package of
     * tools/pack_game.py, about 6 GB: without the costume packs dlc/02_costume and dlc/04_costume, movies re-encoded)
     * or "noultra" (no dlc/04_ae2: Arcade Edition only).
     */
    static String edition(File dir) {
        if (!GameFile.isDir(dir, "dlc/04_ae2")) return "noultra";
        return GameFile.isDir(dir, "dlc/02_costume") && GameFile.isDir(dir, "dlc/04_costume") ? "full" : "lite";
    }

    /** A folder holding SSFIV.exe (any case). */
    static boolean isGame(File dir) {
        String[] names = dir == null ? null : dir.list();
        if (names == null) return false;
        for (String n : names) if (n.equalsIgnoreCase("SSFIV.exe")) return true;
        return false;
    }

    /** Whether the game folder is outside the app's own storage (then it needs "access to all files"). */
    boolean outsideApp() { return !gameDir().getPath().startsWith(activity.getExternalFilesDir(null).getPath()); }

    /** Android 11+: "access to all files", asked once (the settings screen opens); true when it is granted. */
    boolean storageAllowed() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R || Environment.isExternalStorageManager()) return true;
        try {
            activity.startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + activity.getPackageName())));
        } catch (Exception ex) {
            activity.startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
        return false;
    }

    /**
     * Looks for the game folder (one holding SSFIV.exe) on the phone's storage and memory cards, at most [depth]
     * folders down, skipping `Android/` and hidden folders; null when none. Why: the system's folder picker refuses
     * the storage's root and the Download folder (Android 11+), and on some phones (POCO F7, HyperOS) it shows the
     * root empty, so a player could not reach the game's folder. With "access to all files" the app can just look.
     */
    static File findGame(int depth) {
        java.util.List<File> roots = new java.util.ArrayList<>();
        roots.add(Environment.getExternalStorageDirectory());
        File[] vols = new File("/storage").listFiles();
        if (vols != null) for (File v : vols) if (!v.getName().equals("emulated") && !v.getName().equals("self")) roots.add(v);
        for (File r : roots) {
            File f = findIn(r, depth);
            if (f != null) return f;
        }
        return null;
    }

    private static File findIn(File dir, int depth) {
        if (isGame(dir)) return dir;
        if (depth <= 0) return null;
        File[] kids = dir.listFiles();
        if (kids == null) return null;
        java.util.Arrays.sort(kids);
        for (File k : kids) {
            String n = k.getName();
            if (!k.isDirectory() || n.startsWith(".") || n.equals("Android")) continue;
            File f = findIn(k, depth - 1);
            if (f != null) return f;
        }
        return null;
    }

    /** content://...tree/primary:Games/USFIV -> /storage/emulated/0/Games/USFIV (or /storage/XXXX-XXXX/... on a card) */
    static File treeToPath(Uri tree) {
        String id = DocumentsContract.getTreeDocumentId(tree);
        int c = id.indexOf(':');
        String vol = c < 0 ? id : id.substring(0, c), rel = c < 0 ? "" : id.substring(c + 1);
        String base = vol.equalsIgnoreCase("primary") ? Environment.getExternalStorageDirectory().getPath() : "/storage/" + vol;
        return new File(rel.isEmpty() ? base : base + "/" + rel);
    }

    /**
     * The phone's copy against a file list packed in the APK (assets/gamefiles.tsv: size TAB path), when there is
     * one: a file that is missing or of another size. null without a list (this port's builds carry none yet).
     */
    static final class Check {
        int expected;
        long expectedBytes, repairBytes;
        final java.util.List<String> missing = new java.util.ArrayList<>(), wrongSize = new java.util.ArrayList<>();

        boolean ok() { return missing.isEmpty() && wrongSize.isEmpty(); }

        /** The first problems, one per line, for a dialog. */
        String sample(int max) {
            StringBuilder s = new StringBuilder();
            int n = 0;
            for (String m : missing) { if (n++ >= max) break; s.append("✗ ").append(m).append('\n'); }
            for (String w : wrongSize) { if (n++ >= max) break; s.append("≠ ").append(w).append('\n'); }
            int more = missing.size() + wrongSize.size() - max;
            if (more > 0) s.append("… +").append(more);
            return s.toString().trim();
        }
    }

    Check verify() {
        Check c = new Check();
        File dir = gameDir();
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.InputStreamReader(
                activity.getAssets().open("gamefiles.tsv"), java.nio.charset.StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) {
                if (line.startsWith("#") || line.isEmpty()) continue;
                int tab = line.indexOf('\t');
                if (tab <= 0) continue;
                long size = Long.parseLong(line.substring(0, tab));
                String path = line.substring(tab + 1);
                c.expected++;
                c.expectedBytes += size;
                File f = new File(dir, path);
                if (!f.isFile()) { c.missing.add(path); c.repairBytes += size; }
                else if (f.length() != size) { c.wrongSize.add(path + "  (" + f.length() + " / " + size + ")"); c.repairBytes += size; }
            }
        } catch (IOException | NumberFormatException e) {
            return null;
        }
        return c;
    }

    /** Free space where a .zip is extracted, in bytes. */
    long freeBytes() {
        File parent = appGameDir().getParentFile();
        return parent != null ? parent.getUsableSpace() : 0;
    }

    /** Files and bytes under the game folder: {count, bytes}. */
    long[] tally() {
        long[] totals = new long[2];
        tally(gameDir(), totals);
        return totals;
    }

    private static void tally(File dir, long[] totals) {
        File[] files = dir.listFiles();
        if (files == null) return;
        for (File f : files) {
            if (f.isDirectory()) tally(f, totals);
            else { totals[0]++; totals[1] += f.length(); }
        }
    }

    // ---- The game: from a .zip or the OBB of an XAPK ----

    /** The Game files picker: a .zip of the game folder (told apart by its first bytes, not its name). */
    void importAny(Uri uri, Progress progress) throws IOException {
        try (InputStream in = activity.getContentResolver().openInputStream(uri)) {
            byte[] head = new byte[2];
            if (in == null || in.read(head) != 2 || head[0] != 'P' || head[1] != 'K')
                throw new IOException(Texts.get(activity, "notGame"));
        }
        long total = 0;
        try (android.database.Cursor c = activity.getContentResolver().query(
                uri, new String[] {android.provider.OpenableColumns.SIZE}, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) total = c.getLong(0);
        }
        unzip(activity.getContentResolver().openInputStream(uri), total, progress);
    }

    /** An XAPK holds the APK and the game's .zip as Android/obb/<package>/main.<version>.<package>.obb. */
    File findObb() {
        File dir = activity.getObbDir();
        File[] files = dir != null ? dir.listFiles() : null;
        if (files == null) return null;
        for (File f : files) if (f.isFile() && f.getName().endsWith(".obb")) return f;
        return null;
    }

    void unzip(File zip, Progress progress) throws IOException {
        unzip(new java.io.FileInputStream(zip), zip.length(), progress);
    }

    private void unzip(InputStream source, long size, Progress progress) throws IOException {
        File dest = appGameDir();
        long copied = 0;
        dest.mkdirs();
        String destPath = dest.getCanonicalPath();
        if (size > 0 && size > dest.getParentFile().getUsableSpace()) {
            source.close();
            throw new IOException(Texts.f(activity, "space", size / 1073741824.0,
                    dest.getParentFile().getUsableSpace() / 1073741824.0));
        }
        try (ZipInputStream in = new ZipInputStream(new java.io.BufferedInputStream(source, 1 << 20))) {
            ZipEntry e;
            byte[] buf = new byte[1 << 20];
            while ((e = in.getNextEntry()) != null) {
                File out = new File(dest, e.getName());
                if (!out.getCanonicalPath().startsWith(destPath)) continue;           /* "../" in a name */
                if (e.isDirectory()) { out.mkdirs(); continue; }
                out.getParentFile().mkdirs();
                try (OutputStream o = new FileOutputStream(out)) {                    /* report while a big file is copied */
                    int n;
                    long last = copied;
                    while ((n = in.read(buf)) > 0) {
                        o.write(buf, 0, n);
                        copied += n;
                        if (copied - last >= (32 << 20)) { last = copied; report(progress, out.getName(), copied, size); }
                    }
                }
                report(progress, out.getName(), copied, size);
            }
        }
        File root = findExecutableDir(dest, 0);
        if (root != null) setGameDir(root);                                        /* the folder inside the pack with SSFIV.exe */
    }

    private File findExecutableDir(File dir, int depth) {
        if (isGame(dir)) return dir;
        File[] kids = depth < 4 ? dir.listFiles() : null;
        if (kids != null) for (File k : kids) {
            File r = k.isDirectory() ? findExecutableDir(k, depth + 1) : null;
            if (r != null) return r;
        }
        return null;
    }

    /** What the game folder holds, for the "not found" message (top level names only). */
    String describeGameDir() {
        File[] top = gameDir().listFiles();
        if (top == null || top.length == 0) return "(empty)";
        java.util.Arrays.sort(top);
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < top.length && i < 8; i++) sb.append(i > 0 ? ", " : "").append(top[i].getName()).append(top[i].isDirectory() ? "/" : "");
        if (top.length > 8) sb.append(", ... (").append(top.length).append(")");
        return sb.toString();
    }

    private static void report(Progress progress, String name, long copied, long size) {
        float fraction = size > 0 ? Math.min(1f, (float) copied / size) : -1;
        progress.report(size > 0
                ? (copied >> 20) + " / " + (size >> 20) + " MB  (" + Math.round(fraction * 100) + "%)"
                : name + "  (" + (copied >> 20) + " MB)", fraction);
    }

    // ---- Saves: back up to a .zip, restore from one ----

    boolean hasSaves() {
        File[] saves = saveDir().listFiles();
        return saves != null && saves.length > 0;
    }

    void zipSaves(Uri uri) throws IOException {
        OutputStream raw = activity.getContentResolver().openOutputStream(uri);
        if (raw == null) throw new IOException("cannot write the backup");
        try (OutputStream out = raw) {
            SaveBackup.zip(saveDir(), out);
        }
    }

    /** Extracts the backup next to the saves, then swaps it in: a failure midway leaves the current saves untouched. */
    void restoreSaves(Uri uri) throws IOException {
        File tmp = File.createTempFile("saves", ".zip", activity.getCacheDir());   /* the whole archive is checked first */
        try {
            try (InputStream raw = activity.getContentResolver().openInputStream(uri); OutputStream out = new FileOutputStream(tmp)) {
                if (raw == null) throw new IOException("cannot read the backup");
                byte[] buf = new byte[1 << 20];
                for (int n; (n = raw.read(buf)) > 0; ) out.write(buf, 0, n);
            }
            SaveBackup.restoreFile(saveDir(), tmp);
        } finally {
            if (!tmp.delete()) tmp.deleteOnExit();
        }
    }
}
