package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.content.SharedPreferences;

/**
 * The app's settings as text, by the keys the pages use (MenuPages: the launcher's Options and the pause): the game's
 * (language, anime movies, FPS counter, open directly), the graphics (Graphics.java: the mode, the driver, the scale
 * and the game's own options), the touch pad (TouchLayout's contract) and online play (on, the name in lobbies, the
 * other player's address). The game and app values live in preferences "usfiv_app"; GameActivity turns the
 * restart-only ones into the runtime's switches at start (USF_NO_MOVIES, USF_LINES, Graphics.env, Online.env).
 * What it does not do: describe the rows (MenuPages) or check an address (the runtime resolves it).
 */
final class Settings {
    static final String APP = Texts.PREFS;
    /** the longest online name (the runtime keeps 63 bytes; 32 letters fit any lobby line) */
    static final int NAME_MAX = 32;

    private Settings() {}

    static SharedPreferences app(Context c) { return c.getSharedPreferences(APP, Context.MODE_PRIVATE); }

    /** The stored value as text (a toggle "true" / "false", a range its number, a choice its key, a text its words). */
    static String get(Context c, String key) {
        if (Graphics.handles(key) || key.equals("scale")) return Graphics.get(c, key);
        switch (key) {
            case "lang": return app(c).getString("lang", "auto");
            case "movies": return String.valueOf(app(c).getBoolean("movies", true));
            case "fps": return app(c).getString("fps", "off");
            case "autostart": return String.valueOf(app(c).getBoolean("autostart", false));
            case "touch": return String.valueOf(TouchLayout.visible(c));
            case "hide": return String.valueOf(TouchLayout.autoHide(c));
            case "opacity": return String.valueOf(TouchLayout.opacity(c));
            case "size": return String.valueOf(TouchLayout.scale(c));
            case "haptics": return String.valueOf(TouchLayout.haptics(c));
            case "letters": return String.valueOf(TouchLayout.letters(c));
            case "extras": return String.valueOf(TouchLayout.extras(c));
            case "net": return String.valueOf(app(c).getBoolean("net", true));
            case "netname": { String n = app(c).getString("netname", ""); return n.isEmpty() ? Online.defaultName() : n; }
            case "netpeer": return app(c).getString("netpeer", "");
            default: return "";
        }
    }

    static void set(Context c, String key, String v) {
        if (Graphics.handles(key)) { Graphics.set(c, key, v); return; }
        if (key.equals("scale")) { Graphics.set(c, "scale", v); return; }   /* a scale of its own makes the mode Custom */
        SharedPreferences.Editor a = app(c).edit(), t = TouchLayout.prefs(c).edit();
        switch (key) {
            case "lang": case "fps": a.putString(key, v); break;
            case "movies": case "autostart": case "net": a.putBoolean(key, v.equals("true")); break;
            case "netname": a.putString(key, clean(v, NAME_MAX)); break;           /* "": the device's name again */
            case "netpeer": a.putString(key, v.trim().replace(" ", "")); break;
            case "touch": t.putBoolean(TouchLayout.KEY_VISIBLE, v.equals("true")); break;
            case "hide": t.putString(TouchLayout.KEY_AUTOHIDE, v); break;
            case "opacity": t.putInt(TouchLayout.KEY_OPACITY, Integer.parseInt(v)); break;
            case "size": t.putInt(TouchLayout.KEY_SCALE, Integer.parseInt(v)); break;
            case "haptics": t.putBoolean(TouchLayout.KEY_HAPTICS, v.equals("true")); break;
            case "letters": t.putBoolean(TouchLayout.KEY_LETTERS, v.equals("true")); break;
            case "extras": t.putBoolean(TouchLayout.KEY_EXTRAS, v.equals("true")); break;
            default: return;
        }
        a.commit();
        t.commit();
    }

    /** A name as the lobby shows it: one line, no control characters, at most max letters (code points). */
    static String clean(String v, int max) {
        StringBuilder b = new StringBuilder();
        v.trim().codePoints().filter(cp -> cp >= 0x20 && cp != 0x7F).limit(max).forEach(b::appendCodePoint);
        return b.toString().trim();
    }

    /** The runtime's lines for the resolution scale ("s720" -> 720). */
    static int lines(Context c) {
        try { return Integer.parseInt(get(c, "scale").substring(1)); } catch (RuntimeException e) { return 720; }
    }
}
