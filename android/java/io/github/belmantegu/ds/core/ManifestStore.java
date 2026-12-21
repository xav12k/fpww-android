package io.github.belmantegu.ds.core;

import java.util.Map;

/**
 * The ValueStore of a manifest game (pure Java): values are read as default, then the selected preset, then
 * what the player set; and written to the place the row says. A row's "store" is "ini" (a game property: the
 * game's settings file, only what the player set) or "app" (the app's own preferences: touch controls, the
 * FPS counter). The two places are Backends the app provides (a settings file, SharedPreferences) or a test
 * provides (maps). Choosing a preset forgets the player's own values of the properties the presets set. Stored texts are the game's: "true" / "false", numbers shortest ("0.67"); the engine's are
 * "1" / "0".
 */
public final class ManifestStore implements ValueStore {
    /** A place that keeps strings by key (null when the key was never set). */
    public interface Backend {
        String get(String key);

        void put(String key, String value);

        void remove(String key);
    }

    private final GameManifest m;
    private final String platform;
    private final Backend ini, app;

    public ManifestStore(GameManifest manifest, String platform, Backend ini, Backend app) {
        this.m = manifest;
        this.platform = platform;
        this.ini = ini;
        this.app = app;
    }

    private Backend backend(GameManifest.Row r) { return r.store.equals("app") ? app : ini; }

    /** True when the player set this row (it is in its store). */
    public boolean isSet(String key) {
        GameManifest.Row r = m.row(key);
        return r != null && backend(r).get(key) != null;
    }

    /** The selected preset's name (the preset row's value), "" when the game has none. */
    public String presetName() {
        if (m.presetKey.isEmpty()) return "";
        GameManifest.Row p = m.row(m.presetKey);
        String v = ini.get(m.presetKey);
        return v != null ? v : p == null ? "" : p.defaultFor(platform);
    }

    /** The value in the game's own text ("true", "0.67"): player, else preset, else default. */
    public String effective(String key) {
        GameManifest.Row r = m.row(key);
        if (r == null) return "";
        String raw = backend(r).get(key);
        if (raw == null && r.store.equals("ini") && !key.equals(m.presetKey)) {
            Map<String, String> p = m.presets.get(presetName());
            if (p != null && p.containsKey(key)) raw = p.get(key);
        }
        if (raw == null) raw = r.defaultFor(platform);
        return r.isNumber() ? ManifestLoader.canon(raw) : r.isBool() ? String.valueOf(truthy(raw)) : raw;
    }

    /** Where the value comes from: "user", "preset" or "default". */
    public String source(String key) {
        GameManifest.Row r = m.row(key);
        if (r == null) return "default";
        if (backend(r).get(key) != null) return "user";
        Map<String, String> p = m.presets.get(presetName());
        return r.store.equals("ini") && p != null && p.containsKey(key) && !key.equals(m.presetKey) ? "preset" : "default";
    }

    static boolean truthy(String s) {
        String v = s.trim().toLowerCase(java.util.Locale.ROOT);
        return v.equals("true") || v.equals("1") || v.equals("on") || v.equals("yes");
    }

    @Override public String get(String key) {
        GameManifest.Row r = m.row(key);
        if (r == null) return "";
        String v = effective(key);
        return r.isBool() ? (v.equals("true") ? "1" : "0") : v;
    }

    @Override public void set(String key, String value) {
        GameManifest.Row r = m.row(key);
        if (r == null) return;
        String v = r.isBool() ? (value.equals("1") || truthy(value) ? "true" : "false") : r.isNumber() ? ManifestLoader.canon(value) : value;
        // Picking a preset starts from it: what the player set by hand on a property any preset sets would otherwise
        // override the new preset (a "potato" with the shadows left at "low"), so those overrides are forgotten.
        if (key.equals(m.presetKey)) clearPresetOverrides();
        // A text row set to "" while "" is its default is not a choice worth keeping (the driver back to the system's).
        if (r.type.equals("choice") && v.isEmpty() && r.defaultFor(platform).isEmpty()) backend(r).remove(key);
        else backend(r).put(key, v);
    }

    /** Every property some preset sets (the union of the presets' keys). */
    public java.util.Set<String> presetKeys() {
        java.util.Set<String> keys = new java.util.TreeSet<>();
        for (Map<String, String> p : m.presets.values()) keys.addAll(p.keySet());
        return keys;
    }

    /** Forgets the player's own value of every property a preset sets (not the preset row itself), so the chosen preset decides them. */
    public void clearPresetOverrides() {
        for (String k : presetKeys()) {
            GameManifest.Row pr = m.row(k);
            if (pr != null && pr.store.equals("ini") && !k.equals(m.presetKey) && ini.get(k) != null) ini.remove(k);
        }
    }

    /** Restore defaults: every row of the tab forgets what the player set (the file keeps only real choices). */
    @Override public boolean resetTab(String tabKey) {
        java.util.List<String> keys = m.tabRows.get(tabKey);
        if (keys == null) return false;
        for (String k : keys) {
            GameManifest.Row r = m.row(k);
            if (r != null && r.isSetting()) backend(r).remove(k);
        }
        return true;
    }

    /** Every setting the player set, back to its default (all tabs). */
    public void resetAll() {
        for (String tab : m.tabRows.keySet()) resetTab(tab);
    }
}
