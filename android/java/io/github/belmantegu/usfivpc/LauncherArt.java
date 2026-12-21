package io.github.belmantegu.usfivpc;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The game's own pictures and fonts for the launcher (LauncherMenu, after docs/mockups/launcher-game.html), made on
 * the phone from the player's game folder into the app's private storage, under the mock-up's names:
 * ui_extract/<folder>/<emz name>_<n>.png (tools/ui_extract.py's) and fonts/<font name>.ttf (tools/font_extract.py's).
 * What to make is read from a text naming them (MenuArt.needs() writes its list so; the mock-up's own code reads the
 * same, which tools/android/art_test.sh uses on the PC): every
 * "<folder>/<name>.png" written out, and every "<folder>/<name>_${...}.png" built in the JS with the numbers in its
 * ${...}; every "fonts/<name>.ttf". A folder name gives its .emz: "04_ae2__main_menu__vfx__main_menu" is
 * dlc/04_ae2/ui/main_menu/vfx/main_menu.emz, "patch_ae2__..." is under patch_ae2/ui, the rest under resource/ui.
 * Made once: stamp.txt keeps the game folder and the list; a different folder or list (a new APK) makes it again.
 * What it does not do: ship anything (nothing of the game is in the APK or in git), or keep pictures the list no
 * longer names (the folder is emptied first). Pure Java (JVM-testable: tools/android/art_test.sh).
 */
final class LauncherArt {
    static final int VERSION = 1;
    static final String FONTS_GFX = "resource/ui/fonts/BRA/fonts.gfx";   /* BRA: every accented letter */

    /** Progress: done of total files. */
    interface Progress { void report(int done, int total); }

    /** What the launcher names: folder -> picture names ("title_1"), and the font files ("FOT-Seurat_Pro_DB.ttf"). */
    static final class Needs {
        final TreeMap<String, TreeSet<String>> pictures = new TreeMap<>();
        final TreeSet<String> fonts = new TreeSet<>();

        int count() { int n = fonts.size(); for (Set<String> s : pictures.values()) n += s.size(); return n; }

        List<String> files() {
            List<String> out = new ArrayList<>();
            for (Map.Entry<String, TreeSet<String>> e : pictures.entrySet())
                for (String n : e.getValue()) out.add("ui_extract/" + e.getKey() + "/" + n + ".png");
            for (String f : fonts) out.add("fonts/" + f);
            return out;
        }
    }

    private static final String NAME = "([A-Za-z0-9]+(?:_[A-Za-z0-9]+)*__[A-Za-z0-9_]+)/";
    private static final Pattern LITERAL = Pattern.compile(NAME + "([A-Za-z0-9_]+)\\.png");
    private static final Pattern BUILT = Pattern.compile(NAME + "([A-Za-z0-9_]+_)\\$\\{([^}]*)\\}\\.png");
    private static final Pattern FONT = Pattern.compile("fonts/([A-Za-z0-9_.-]+\\.ttf)");
    private static final Pattern NUMBER = Pattern.compile("\\b\\d+\\b");

    private LauncherArt() {}

    static Needs needs(List<String> texts) {
        Needs n = new Needs();
        for (String s : texts) {
            Matcher m = LITERAL.matcher(s);
            while (m.find()) add(n, m.group(1), m.group(2));
            m = BUILT.matcher(s);
            while (m.find()) {
                Matcher k = NUMBER.matcher(m.group(3));
                while (k.find()) add(n, m.group(1), m.group(2) + k.group());
            }
            m = FONT.matcher(s);
            while (m.find()) n.fonts.add(m.group(1));
        }
        return n;
    }

    private static void add(Needs n, String folder, String name) {
        String base = folder.substring(folder.lastIndexOf("__") + 2);
        if (!name.startsWith(base + "_")) return;           /* not <emz name>_<n>: not one of the tool's pictures */
        try { Integer.parseInt(name.substring(base.length() + 1)); } catch (NumberFormatException e) { return; }
        n.pictures.computeIfAbsent(folder, k -> new TreeSet<>()).add(name);
    }

    /** The game's path of a folder's .emz (tools/ui_extract.py's naming, backwards). */
    static String emzPath(String folder) {
        String[] parts = folder.split("__");
        String ui = "resource/ui/";
        int from = 0;
        if (parts[0].equals("04_ae2")) { ui = "dlc/04_ae2/ui/"; from = 1; }
        else if (parts[0].equals("patch_ae2")) { ui = "patch_ae2/ui/"; from = 1; }
        StringBuilder b = new StringBuilder(ui);
        for (int i = from; i < parts.length; i++) b.append(i > from ? "/" : "").append(parts[i]);
        return b.append(".emz").toString();
    }

    private static String stamp(File game, Needs n) {
        return "launcher art " + VERSION + "\n" + game.getAbsolutePath() + "\n" + String.join("\n", n.files()) + "\n";
    }

    /** Whether out already holds this game folder's pictures for this list. */
    static boolean current(File game, File out, Needs n) {
        try {
            if (!new String(Files.readAllBytes(new File(out, "stamp.txt").toPath()), StandardCharsets.UTF_8).equals(stamp(game, n))) return false;
        } catch (IOException e) {
            return false;
        }
        return true;
    }

    /**
     * Makes every file of the list into out (emptied first) and then the stamp. A picture or font the game folder
     * does not have (an install without the Ultra DLC) is left out and listed in the result; the launcher shows what it
     * has. The stamp is written even then, so a phone without the DLC does not redo it at each start.
     */
    static List<String> make(File game, File out, Needs n, Progress progress) throws IOException {
        deleteTree(out);
        if (!out.mkdirs() && !out.isDirectory()) throw new IOException("cannot create " + out);
        List<String> missing = new ArrayList<>();
        int done = 0, total = n.count();
        for (Map.Entry<String, TreeSet<String>> e : n.pictures.entrySet()) {
            String folder = e.getKey();
            byte[] emz = GameFile.read(game, emzPath(folder));
            if (emz == null) {
                for (String name : e.getValue()) missing.add("ui_extract/" + folder + "/" + name + ".png");
                done += e.getValue().size();
                continue;
            }
            String base = folder.substring(folder.lastIndexOf("__") + 2);
            Set<Integer> want = new TreeSet<>();
            for (String name : e.getValue()) want.add(Integer.parseInt(name.substring(base.length() + 1)));
            List<EmzPictures.Picture> pics = EmzPictures.pictures(EmzPictures.unpack(emz), want);
            File dir = new File(out, "ui_extract/" + folder);
            dir.mkdirs();
            for (int i : want) {
                EmzPictures.Picture p = i < pics.size() ? pics.get(i) : null;
                String rel = "ui_extract/" + folder + "/" + base + "_" + i + ".png";
                if (p == null) missing.add(rel);
                else writeAtomically(new File(out, rel), o -> PngWriter.write(p, o));
                if (progress != null) progress.report(++done, total);
            }
        }
        if (!n.fonts.isEmpty()) {
            byte[] gfx = GameFile.read(game, FONTS_GFX);
            List<SwfFonts.Font> fonts = gfx == null ? new ArrayList<>() : SwfFonts.read(gfx);
            File dir = new File(out, "fonts");
            dir.mkdirs();
            for (String file : n.fonts) {
                SwfFonts.Font font = null;
                for (SwfFonts.Font f : fonts) if ((f.name.replace(" ", "_") + ".ttf").equals(file)) font = f;
                if (font == null) missing.add("fonts/" + file);
                else { final byte[] ttf = TtfWriter.build(font); writeAtomically(new File(dir, file), o -> o.write(ttf)); }
                if (progress != null) progress.report(++done, total);
            }
        }
        writeAtomically(new File(out, "stamp.txt"), o -> o.write(stamp(game, n).getBytes(StandardCharsets.UTF_8)));
        return missing;
    }

    private interface Writer { void write(OutputStream o) throws IOException; }

    private static void writeAtomically(File f, Writer w) throws IOException {
        File tmp = new File(f.getPath() + ".tmp");
        try (OutputStream o = new java.io.BufferedOutputStream(new FileOutputStream(tmp), 1 << 16)) { w.write(o); }
        if (!tmp.renameTo(f)) { tmp.delete(); throw new IOException("cannot write " + f); }
    }

    static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        f.delete();
    }
}
