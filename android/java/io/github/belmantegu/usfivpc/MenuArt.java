package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffXfermode;
import android.graphics.RadialGradient;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.util.DisplayMetrics;

import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The game's own pieces for the launcher (LauncherMenu): the pictures and the two fonts the approved mock-up uses
 * (docs/mockups/launcher-game.css), made from the player's game folder into files/launcher_art by LauncherArt (EMZ ->
 * PNG, fonts.gfx -> TTF), and decoded here once, at the size they are drawn at on this screen (a power-of-two
 * inSampleSize when the screen is small; the city at half size, which is the mock-up's blur(3px)).
 * Without them (no folder chosen yet, or an install without the Ultra DLC) the launcher is drawn plain: bare() is
 * true and the bundled OFL fonts (Montserrat, Barlow, Anton: res/font) stand in for the game's.
 * The pause (PauseMenu) loads only its own few (PAUSE) while the game runs: the options' wall at half size, made into
 * its multiply factor (pause-game.css #z-wall: multiply at .3, drawn with BlendMode.MODULATE as "pwall").
 * What it does not do: ship anything of the game (nothing is in the APK or in git), or keep the launcher's pictures
 * while the game runs (release()).
 */
final class MenuArt {
    /** short name, the picture under ui_extract/ (tools/ui_extract.py's naming), its largest drawn size (1080p units) */
    private static final Object[][] PICS = {
        {"wall", "04_ae2__advertise__title__title/title_1", 3072, 1536},
        {"sm1", "04_ae2__advertise__title__title/title_2", 1100, 1100},
        {"sm2", "04_ae2__advertise__title__title/title_3", 1100, 1100},
        {"sm3", "04_ae2__advertise__title__title/title_4", 1100, 1100},
        {"logoshadow", "04_ae2__advertise__title__title/title_25", 1472, 823},
        {"logo", "04_ae2__advertise__title__title/title_26", 1472, 823},
        {"press_en", "04_ae2__advertise__title__title/title_11", 741, 104},
        {"press_pt", "04_ae2__advertise__title__title/title_12", 741, 104},
        {"city", "04_ae2__main_menu__vfx__main_menu/main_menu_5", 1070, 715},       /* half: the CSS blur */
        {"glow", "04_ae2__main_menu__vfx__main_menu/main_menu_4", 1250, 1250},
        {"rays", "04_ae2__main_menu__vfx__main_menu/main_menu_10", 1500, 750},
        {"burst", "04_ae2__main_menu__vfx__main_menu/main_menu_15", 1300, 650},
        {"stroke", "04_ae2__main_menu__vfx__main_menu/main_menu_7", 2100, 2100},
        {"ryu", "04_ae2__main_menu__vfx__main_menu/main_menu_11", 1720, 1720},
        {"blast", "04_ae2__main_menu__vfx__main_menu/main_menu_6", 1500, 750},
        {"paper", "04_ae2__main_menu__vfx__main_menu/main_menu_2", 1920, 1080},
        {"wire0", "04_ae2__main_menu__vfx__main_menu/main_menu_0", 2048, 256},
        {"wire1", "04_ae2__main_menu__vfx__main_menu/main_menu_1", 2048, 256},
        {"bush", "04_ae2__main_menu__item/item_4", 2100, 1050},
        {"item", "04_ae2__main_menu__item/item_1", 973, 160},
        {"tstroke", "04_ae2__main_menu__title/title_1", 1380, 345},
        {"brush_en", "04_ae2__main_menu__title/title_0", 1600, 1600},
        {"brush_pt", "04_ae2__main_menu__page_title__title_bra/title_bra_0", 1600, 1600},
        {"badge", "04_ae2__edition_mark__edition_mark/edition_mark_2", 187, 187},
        {"owall", "option__option_bg/option_bg_0", 3260, 1630},
        {"obush", "option__option/option_8", 2200, 1100},
        {"arrow", "option__option/option_1", 64, 20},
        {"ldot", "now_loading__now_loading/now_loading_17", 70, 70},
        {"lword_pt", "now_loading__now_loading/now_loading_0", 512, 64},
        {"lword_en", "now_loading__now_loading/now_loading_9", 512, 64},
    };
    static final String RODIN = "FOT-RodinNTLG_Pro_B.ttf", SEURAT = "FOT-Seurat_Pro_DB.ttf";
    /** what the pause draws (pause-game.html's pictures) */
    static final java.util.Set<String> PAUSE = new java.util.HashSet<>(java.util.Arrays.asList("owall", "obush", "tstroke", "brush_pt",
            "brush_en", "item", "badge", "arrow", "ldot", "lword_pt", "lword_en"));

    private final Map<String, Bitmap> bmp = new HashMap<>();
    /** the item / title face (RodinB) and the description / hint face (Seurat DB); the plain look's own title face */
    Typeface rodin, seurat, poster;
    private boolean gameFonts;

    /** What LauncherArt makes for the launcher: its list of files (and so its stamp). */
    static LauncherArt.Needs needs() {
        StringBuilder b = new StringBuilder();
        for (Object[] p : PICS) b.append(p[1]).append(".png ");
        b.append("fonts/").append(RODIN).append(" fonts/").append(SEURAT);
        return LauncherArt.needs(Collections.singletonList(b.toString()));
    }

    /** The bundled fonts only: the plain look until load() has the game's. */
    MenuArt(Context c) {
        Look k = Look.of(c);
        rodin = k.m800;
        seurat = k.barlow;
        poster = k.anton;
    }

    /**
     * Decodes what dir holds (on a worker: about a second for all of it on a weak phone). Pictures that are not there
     * stay null and their layer is not drawn.
     */
    void load(Context c, File dir) { load(c, dir, false); }

    /** pause: only PAUSE's pictures, the wall as the pause's faint multiply ("pwall") */
    void load(Context c, File dir, boolean pause) {
        DisplayMetrics m = c.getResources().getDisplayMetrics();
        float dw = Math.max(m.widthPixels, m.heightPixels), dh = Math.min(m.widthPixels, m.heightPixels);
        float s = dw / dh >= 16f / 9 ? dh / 1080 : dw / 1920, k = Math.max(1, dw / s / 1920);  /* LauncherMenu's stage */
        Map<String, Bitmap> got = new HashMap<>();
        for (Object[] p : PICS) {
            String name = (String) p[0];
            if (pause && !PAUSE.contains(name)) continue;
            File f = new File(dir, "ui_extract/" + p[1] + ".png");
            if (!f.isFile()) continue;
            float half = pause && name.equals("owall") ? .5f : 1;        /* at .3 under the blurred fight: half is plenty */
            Bitmap b = decode(f, (int) p[2] * s * k * half, (int) p[3] * s * half);
            if (b == null) continue;
            if (pause && name.equals("owall")) { b = multiply(b, .3f); name = "pwall"; }
            else if (name.startsWith("sm")) b = multiply(b, .35f);
            else if (name.equals("paper")) b = multiply(b, .25f);
            else if (name.equals("city")) b = bake(b, MenuAnim.chain(MenuAnim.saturate(1.1f), MenuAnim.contrast(.85f)), null);
            else if (name.equals("rays")) b = bake(b, MenuAnim.chain(MenuAnim.sepia(1), MenuAnim.saturate(2.5f), MenuAnim.hueRotate(-10)), null);
            else if (name.equals("owall")) b = bake(b, MenuAnim.saturate(.9f), null);
            else if (name.equals("bush")) b = bake(b, null, new LinearGradient(0, 0, .45f, 0, 0x66000000, 0xFF000000, Shader.TileMode.CLAMP));
            else if (name.equals("glow")) {                 /* two masks of one picture: radial-gradient(circle, #000 40% / 35%, transparent 70%) */
                Bitmap g = b.copy(Bitmap.Config.ARGB_8888, false);
                got.put("glow40", bake(g, null, radial(.4f)));
                b = bake(b, null, radial(.35f));
                name = "glow35";
            }
            got.put(name, b);
        }
        Typeface r = font(new File(dir, "fonts/" + RODIN)), se = font(new File(dir, "fonts/" + SEURAT));
        synchronized (this) {
            bmp.clear();                                   /* the old ones may still be in a drawn frame: the GC frees them */
            bmp.putAll(got);
            if (r != null) rodin = r;
            if (se != null) seurat = se;
            gameFonts = r != null && se != null;
        }
    }

    private static Typeface font(File f) {
        try { return f.isFile() ? Typeface.createFromFile(f) : null; } catch (RuntimeException e) { return null; }
    }

    /** The picture at a power-of-two fraction that is still at least the drawn size (never smaller). */
    private static Bitmap decode(File f, float w, float h) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(f.getPath(), o);
        int sample = 1;
        while (o.outWidth / (sample * 2) >= w && o.outHeight / (sample * 2) >= h) sample *= 2;
        o = new BitmapFactory.Options();
        o.inSampleSize = sample;
        o.inPreferredConfig = Bitmap.Config.ARGB_8888;
        try { return BitmapFactory.decodeFile(f.getPath(), o); } catch (OutOfMemoryError e) { return null; }
    }

    /**
     * A picture the CSS lays on with mix-blend-mode: multiply at an opacity, made into the factor each pixel
     * multiplies what is under it by: 1 - opacity * alpha * (1 - colour), opaque. Drawn with BlendMode.MODULATE it
     * gives the same result, and modulate is a plain blend the GPU does at no cost, where multiply makes it copy the
     * screen for each picture (5 ms a frame on the Galaxy Tab S6 Lite's title screen).
     */
    private static Bitmap multiply(Bitmap b, float opacity) {
        int w = b.getWidth(), h = b.getHeight();
        int[] px = new int[w * h];
        b.getPixels(px, 0, w, 0, 0, w, h);
        for (int i = 0; i < px.length; i++) {
            int c = px[i];
            float a = opacity * (c >>> 24) / 255f;
            int r = Math.round(255 * (1 - a * (1 - ((c >> 16) & 255) / 255f)));
            int g = Math.round(255 * (1 - a * (1 - ((c >> 8) & 255) / 255f)));
            int bl = Math.round(255 * (1 - a * (1 - (c & 255) / 255f)));
            px[i] = 0xFF000000 | (r << 16) | (g << 8) | bl;
        }
        Bitmap out = Bitmap.createBitmap(px, w, h, Bitmap.Config.ARGB_8888);
        b.recycle();
        return out;
    }

    /**
     * A CSS filter (a colour matrix) and a mask-image (a shader over the unit square, its alpha kept) put into the
     * picture once, so drawing it is a plain textured quad: the main menu's intro is drawn at 60 fps on weak GPUs.
     */
    private static Bitmap bake(Bitmap b, android.graphics.ColorMatrix filter, Shader unitMask) {
        Bitmap out = Bitmap.createBitmap(b.getWidth(), b.getHeight(), Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(out);
        Paint p = new Paint(Paint.FILTER_BITMAP_FLAG);
        if (filter != null) p.setColorFilter(new ColorMatrixColorFilter(filter));
        c.drawBitmap(b, 0, 0, p);
        if (unitMask != null) {
            Matrix m = new Matrix();
            m.setScale(b.getWidth(), b.getHeight());
            unitMask.setLocalMatrix(m);
            Paint mp = new Paint();
            mp.setShader(unitMask);
            mp.setXfermode(new PorterDuffXfermode(PorterDuff.Mode.DST_IN));
            c.drawRect(0, 0, b.getWidth(), b.getHeight(), mp);
        }
        b.recycle();
        return out;
    }

    /** radial-gradient(circle, #000 a, transparent 70%) on the unit square (farthest-corner: a radius of 0.707) */
    private static Shader radial(float a) {
        return new RadialGradient(.5f, .5f, (float) Math.sqrt(.5), new int[] {0xFF000000, 0xFF000000, 0, 0},
                new float[] {0, a, .7f, 1}, Shader.TileMode.CLAMP);
    }

    synchronized Bitmap get(String name) { return bmp.get(name); }

    /** No game art: the plain look (the mock-up's "bare" page). The brush under the items stands for the Ultra DLC's
     *  menu pictures, the wall for the game's own (the pause has its wall as "pwall"). */
    synchronized boolean bare() { return bmp.get("item") == null || (bmp.get("owall") == null && bmp.get("pwall") == null); }

    synchronized boolean gameFonts() { return gameFonts; }

    /** Every picture, now (the game is starting: its memory is the game's); only once the view is gone. */
    synchronized void release() {
        List<Bitmap> all = new ArrayList<>(bmp.values());
        bmp.clear();
        for (Bitmap b : all) b.recycle();
    }
}
