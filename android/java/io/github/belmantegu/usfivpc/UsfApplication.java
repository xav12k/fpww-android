package io.github.belmantegu.usfivpc;

import android.app.Application;
import android.content.Context;
import android.graphics.Typeface;

import io.github.belmantegu.ds.android.DsConfig;
import io.github.belmantegu.ds.core.GameManifest;
import io.github.belmantegu.ds.core.TextBundle;

/**
 * The game's one line of design-system setup: the theme and the texts of its manifest (assets/game/&lt;id&gt;.json),
 * and its typefaces: Anton for titles and Barlow Semi Condensed for the rest (res/font, SIL OFL). Everything
 * in io.github.belmantegu.ds reads these from DsConfig and TextBundle, never from the game.
 */
public final class UsfApplication extends Application {
    @Override
    public void onCreate() {
        super.onCreate();
        GameManifest m = Game.manifest(this);
        TextBundle.install(m.texts);
        DsConfig.install(m.theme, new DsConfig.Fonts() {
            @Override public Typeface title(Context c) { return c.getResources().getFont(R.font.anton); }

            @Override public Typeface body(Context c) { return c.getResources().getFont(R.font.barlow_semi_condensed_semibold); }
        });
    }
}
