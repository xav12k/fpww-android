package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.content.SharedPreferences;

/**
 * Options, Graphics: a mode (Quality, Balanced, Performance) sets the game's own graphics options (its config.ini
 * [GRAPHICS] keys), the resolution scale and DXVK's lean sampling at once; changing one of them makes the mode Custom.
 * The GPU driver is chosen here too. GameActivity hands them to the runtime at start as USF_GFX_<key> (the runtime
 * answers the game's config.ini reads with them: runtime/src/hle_k32_file.c), USF_GPU_DRIVER (gpu_driver.c) and
 * DXVK_LEAN_SAMPLING.
 * Performance was measured on a Galaxy Tab S6 Lite (Adreno 618) fight: 59-60 fps at 540 lines with Turnip; Quality is
 * the game's own defaults.
 */
final class Graphics {
    /** the game's keys, in the order of the rows; each with its values (the game's own words, lower case) */
    static final String[][] KEYS = {
        {"gshadow", "SelfShadowQuality", "off", "low", "middle", "high"},
        {"gsoft", "SoftShadowQuality", "off", "low", "middle", "high"},
        {"gblur", "MotionBlurQuality", "off", "low", "middle", "high"},
        {"gdof", "DOF", "off", "on"},
        {"gparticle", "ParticleQuality", "low", "middle", "high"},
        {"gmodel", "ModelQuality", "low", "middle", "high"},
        {"gstage", "StageQuality", "low", "middle", "high"},
    };
    static final String[] MODES = {"quality", "balanced", "performance", "custom"};
    static final String[] DRIVERS = {"auto", "system", "turnip"};
    /** Frame rate, apart from the modes: the drawing at 60 or held at an even 30 (USF_FPS: on a 60 Hz panel each frame
     *  shown for 2 vblanks, runtime/src/d3d9/dxvk_bridge.c). The game's logic always keeps its 60 steps a second (its
     *  FrameRate stays FIXED: at 30 it runs 2 steps per frame; checked on the PC, the attract demo's fight starts at
     *  the same second at 30 and at 60). For phones that draw 40-50: an even 30 instead of jerks. */
    static final String[] FRAMES = {"f60", "f30", "f120"};   /* f120: 60 frames of the game, 120 shown (interpolated) */
    /** VSYNC: on, the panel paces the frames (60 Hz asked by GameActivity; 30 = 2 vblanks a frame); off, DXVK's time
     *  limiter does (USF_VSYNC_OFF), without waiting for the panel (MAILBOX: still no tearing). */
    static final String[] VSYNC = {"on", "off"};
    /** GPU compatibility (off by default: every phone tested is fine without it): turns off DXVK's two Android
     *  speed-ups that touch how passes wait for each other, the fragment-only barriers (DXVK_FRAG_BARRIERS=0) and the
     *  framebuffer cache (DXVK_FB_CACHE=0), and the depth detach (DXVK_DS_DETACH=0). For the noise seen on a Galaxy S23 over the online RECORDS screen. */
    static final String[] COMPAT = {"off", "on"};

    /** a mode's values: the 7 game keys, then the resolution scale and lean sampling */
    private static String[] preset(String mode) {
        switch (mode) {
            case "quality": return new String[] {"high", "high", "high", "on", "high", "high", "high", "s720", "false"};
            case "balanced": return new String[] {"middle", "low", "low", "on", "middle", "high", "high", "s720", "true"};
            default: return new String[] {"low", "off", "off", "off", "low", "high", "high", "s540", "true"};   /* performance */
        }
    }

    private static SharedPreferences app(Context c) { return c.getSharedPreferences(Settings.APP, Context.MODE_PRIVATE); }

    static boolean handles(String key) { return key.startsWith("g") && (key.equals("gmode") || key.equals("gdriver") || key.equals("gframes") || key.equals("gvsync") || key.equals("gcompat") || key.equals("glean") || index(key) >= 0); }

    private static int index(String key) {
        for (int i = 0; i < KEYS.length; i++) if (KEYS[i][0].equals(key)) return i;
        return -1;
    }

    static String mode(Context c) { return app(c).getString("gmode", "performance"); }

    /** a graphics key's value: stored, else the current mode's */
    static String get(Context c, String key) {
        if (key.equals("gmode")) return mode(c);
        if (key.equals("gdriver")) return app(c).getString("gdriver", "auto");
        if (key.equals("gframes")) return app(c).getString("gframes", "f60");
        if (key.equals("gvsync")) return app(c).getString("gvsync", "on");
        if (key.equals("gcompat")) return app(c).getString("gcompat", "off");
        String m = mode(c), def;
        String[] p = preset(m.equals("custom") ? "performance" : m);
        if (key.equals("glean")) def = p[8];
        else if (key.equals("scale")) def = p[7];
        else { int i = index(key); def = i >= 0 ? p[i] : ""; }
        return m.equals("custom") ? app(c).getString(key, def) : def;
    }

    static void set(Context c, String key, String v) {
        SharedPreferences.Editor e = app(c).edit();
        if (key.equals("gmode")) {
            e.putString("gmode", v);
            if (!v.equals("custom")) {                    /* the mode's values become the custom starting point */
                String[] p = preset(v);
                for (int i = 0; i < KEYS.length; i++) e.putString(KEYS[i][0], p[i]);
                e.putString("scale", p[7]);
                e.putString("glean", p[8]);
            }
        } else if (key.equals("gdriver") || key.equals("gframes") || key.equals("gvsync") || key.equals("gcompat")) {
            e.putString(key, v);
        } else {
            if (!mode(c).equals("custom")) {              /* keep the other values of the mode left */
                for (String[] k : KEYS) e.putString(k[0], get(c, k[0]));
                e.putString("glean", get(c, "glean"));
                e.putString("scale", get(c, "scale"));
            }
            e.putString("gmode", "custom");
            e.putString(key, v);
        }
        e.commit();
    }

    static String[] values(String key) {
        if (key.equals("gmode")) return MODES;
        if (key.equals("gdriver")) return DRIVERS;
        if (key.equals("gframes")) return FRAMES;
        if (key.equals("gvsync")) return VSYNC;
        if (key.equals("gcompat")) return COMPAT;
        int i = index(key);
        String[] v = new String[KEYS[i].length - 2];
        System.arraycopy(KEYS[i], 2, v, 0, v.length);
        return v;
    }

    /** The runtime's switches for these options, as name / value pairs (GameActivity sets them before the game). */
    static String[][] env(Context c) {
        String[][] out = new String[KEYS.length + 8][];
        for (int i = 0; i < KEYS.length; i++) out[i] = new String[] {"USF_GFX_" + KEYS[i][1], get(c, KEYS[i][0]).toUpperCase()};
        out[KEYS.length] = new String[] {"USF_GPU_DRIVER", get(c, "gdriver")};
        out[KEYS.length + 1] = new String[] {"DXVK_LEAN_SAMPLING", get(c, "glean").equals("true") ? "1" : "0"};
        out[KEYS.length + 2] = new String[] {"USF_FPS", get(c, "gframes").equals("f30") ? "30" : null};
        out[KEYS.length + 7] = new String[] {"USF_INTERP", get(c, "gframes").equals("f120") ? "1" : null};
        out[KEYS.length + 3] = new String[] {"USF_VSYNC_OFF", get(c, "gvsync").equals("off") ? "1" : null};
        boolean compat = get(c, "gcompat").equals("on");
        out[KEYS.length + 4] = new String[] {"DXVK_FRAG_BARRIERS", compat ? "0" : null};
        out[KEYS.length + 5] = new String[] {"DXVK_FB_CACHE", compat ? "0" : null};
        out[KEYS.length + 6] = new String[] {"DXVK_DS_DETACH", compat ? "0" : null};
        return out;
    }
}
