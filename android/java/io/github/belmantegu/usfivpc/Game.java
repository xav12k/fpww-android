package io.github.belmantegu.usfivpc;

import android.content.Context;

import io.github.belmantegu.ds.core.GameManifest;
import io.github.belmantegu.ds.core.IniFile;
import io.github.belmantegu.ds.core.ManifestLoader;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;

/**
 * The game's data for the design system pieces the launcher still uses (its dialogs, PerfLog, Diagnostics): the
 * manifest assets/game/usfiv.json (theme, perf log tag, diagnostics tags) and the settings file it names.
 */
final class Game {
    static final String PLATFORM = "android";

    private static volatile GameManifest manifest;

    private Game() {}

    static GameManifest manifest(Context c) {
        GameManifest m = manifest;
        if (m == null) {
            synchronized (Game.class) {
                if (manifest == null) {
                    try (InputStream in = c.getAssets().open("game/" + BuildConfig.MENU_GAME + ".json")) {
                        ByteArrayOutputStream b = new ByteArrayOutputStream();
                        byte[] buf = new byte[8192];
                        for (int n; (n = in.read(buf)) > 0; ) b.write(buf, 0, n);
                        manifest = ManifestLoader.load(b.toString("UTF-8"), PLATFORM);
                    } catch (IOException e) {
                        throw new IllegalStateException("cannot read assets/game/" + BuildConfig.MENU_GAME + ".json", e);
                    }
                }
                m = manifest;
            }
        }
        return m;
    }

    static IniFile ini(Context c) {
        return new IniFile(new File(c.getExternalFilesDir(null), manifest(c).iniName), manifest(c).iniName + ": written by the app");
    }

    /** What Save diagnostics collects (the design system's Diagnostics). */
    static io.github.belmantegu.ds.android.Diagnostics.Input diagnostics(android.app.Activity a, String filesStatus) {
        GameManifest m = manifest(a);
        io.github.belmantegu.ds.android.Diagnostics.Input in = new io.github.belmantegu.ds.android.Diagnostics.Input();
        in.gameId = m.id;
        in.brand = m.brand;
        in.appVersion = BuildConfig.VERSION_NAME;
        in.build = (BuildConfig.DEBUG ? "debug" : "release") + " · " + m.id;
        in.filesStatus = filesStatus;
        in.iniFile = ini(a).file();
        in.logDir = a.getExternalFilesDir(null);
        in.logs.addAll(m.diagLogs);
        in.tags.addAll(m.diagTags);
        in.prefs.add(TouchLayout.PREFS);
        in.prefs.add(Settings.APP);
        in.extras.add("data/env.txt");
        return in;
    }
}
