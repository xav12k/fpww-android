package io.github.belmantegu.usfivpc;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;

/**
 * The phone's launcher art code (LauncherArt, EmzPictures, PngWriter, SwfFonts, TtfWriter, GameFile) run on the PC:
 * reads the launcher mock-up's HTML / CSS / JS (they name a superset of MenuArt's list), lists what they name and
 * makes it from a game folder, as the app does after the player picks the folder. tools/android/art_test.sh compiles it and compares the result with the Python
 * tools' (private/ui_extract, private/fonts).
 * usage: java io.github.belmantegu.usfivpc.ArtTest GAME_DIR OUT_DIR WEB_FILE...
 */
public final class ArtTest {
    public static void main(String[] a) throws Exception {
        List<String> texts = new ArrayList<>();
        for (int i = 2; i < a.length; i++) texts.add(new String(Files.readAllBytes(new File(a[i]).toPath()), StandardCharsets.UTF_8));
        LauncherArt.Needs n = LauncherArt.needs(texts);
        File game = new File(a[0]), out = new File(a[1]);
        System.out.println("named by the page: " + n.count() + " files (" + n.pictures.size() + " .emz, " + n.fonts.size() + " fonts)");
        for (String f : n.files()) System.out.println("  " + f);
        long t0 = System.nanoTime();
        List<String> missing = LauncherArt.make(game, out, n, null);
        System.out.printf("made in %.2f s; missing: %s%n", (System.nanoTime() - t0) / 1e9, missing);
        System.out.println("current: " + LauncherArt.current(game, out, n) + "; for another folder: " + LauncherArt.current(new File("/nowhere"), out, n));
    }
}
