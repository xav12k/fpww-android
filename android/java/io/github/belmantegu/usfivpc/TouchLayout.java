package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONObject;

/**
 * The touch pad's settings contract (preferences "controls"), written by Options and the layout editor, read by
 * TouchPad: visible, autohide ("true" / "false"), opacity (int %), scale (int %), haptics (bool), letters (bool),
 * and "layout" = {name: [x, y]} with the centres as fractions of the screen's width and height. Names: stick, LP, MP,
 * HP, 3P (the three punches), LK, MK, HK, 3K (the three kicks), START, BACK, MENU, FOCUS (MP + MK: Focus Attack, for
 * dash cancels) and THROW (LP + LK); "extras" (bool) shows FOCUS and THROW. A name missing from "layout" is at its
 * default place (the arcade stick of docs/mockups/touchpad.html): a layout saved before FOCUS / THROW keeps them there.
 */
final class TouchLayout {
    static final String PREFS = "controls";
    static final String KEY_VISIBLE = "visible", KEY_AUTOHIDE = "autohide", KEY_OPACITY = "opacity", KEY_SCALE = "scale",
            KEY_HAPTICS = "haptics", KEY_LETTERS = "letters", KEY_LAYOUT = "layout", KEY_EXTRAS = "extras";
    static final String[] NAMES = {"stick", "LP", "MP", "HP", "3P", "LK", "MK", "HK", "3K", "START", "BACK", "MENU", "FOCUS", "THROW"};

    private TouchLayout() {}

    static SharedPreferences prefs(Context c) { return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE); }

    /** The original place of each control (docs/mockups/touchpad.html: the 1170 x 540 stage), as fractions. */
    private static final float[][] DEFAULTS = {
        {190, 372},                                             /* stick */
        {816, 368}, {900, 344}, {986, 352}, {1072, 362},        /* LP MP HP 3P */
        {816, 454}, {900, 430}, {986, 438}, {1072, 448},        /* LK MK HK 3K */
        {998, 30}, {68, 30}, {1116, 30},                        /* START BACK MENU */
        {943, 262}, {858, 276}};                                /* FOCUS THROW: over MP / HP and LP / MP */

    static float[] defaultPx(String name, int w, int h) {
        for (int i = 0; i < NAMES.length; i++)
            if (NAMES[i].equals(name)) return new float[] {DEFAULTS[i][0] / 1170f * w, DEFAULTS[i][1] / 540f * h};
        return new float[] {w / 2f, h / 2f};
    }

    /** Where a control is, in pixels: the saved fraction, or the default. */
    static float[] px(Context c, String name, int w, int h) {
        try {
            JSONArray a = new JSONObject(prefs(c).getString(KEY_LAYOUT, "{}")).optJSONArray(name);
            if (a != null && a.length() == 2) return new float[] {(float) a.getDouble(0) * w, (float) a.getDouble(1) * h};
        } catch (Exception ignored) { }
        return defaultPx(name, w, h);
    }

    /** Saves every control's centre (pixels on a w x h screen) as fractions. */
    static void save(Context c, float[][] centres, int w, int h) {
        JSONObject o = new JSONObject();
        try {
            for (int i = 0; i < NAMES.length; i++) o.put(NAMES[i], new JSONArray().put(centres[i][0] / w).put(centres[i][1] / h));
        } catch (Exception ignored) { }
        prefs(c).edit().putString(KEY_LAYOUT, o.toString()).apply();
    }

    static void reset(Context c) { prefs(c).edit().remove(KEY_LAYOUT).apply(); }

    static boolean visible(Context c) { return prefs(c).getBoolean(KEY_VISIBLE, true); }
    static boolean autoHide(Context c) { return !"false".equals(String.valueOf(prefs(c).getAll().get(KEY_AUTOHIDE))); }
    static int opacity(Context c) { return prefs(c).getInt(KEY_OPACITY, 100); }
    static int scale(Context c) { return prefs(c).getInt(KEY_SCALE, 100); }
    static boolean haptics(Context c) { return prefs(c).getBoolean(KEY_HAPTICS, true); }
    static boolean letters(Context c) { return prefs(c).getBoolean(KEY_LETTERS, true); }
    static boolean extras(Context c) { return prefs(c).getBoolean(KEY_EXTRAS, true); }
}
