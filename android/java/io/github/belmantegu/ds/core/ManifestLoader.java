package io.github.belmantegu.ds.core;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Builds a GameManifest from a game's JSON (schema in docs/ANDROID.md, example assets/game/usfiv.json). Pure
 * Java: MiniJson reads the text, the design system's TabSpec / OptionSpec / GameTheme come out, and every text
 * the Options screen shows goes into the manifest's TextBundle under the names the engine expects
 * (opt_&lt;key&gt;, opt_&lt;key&gt;_sub, tab_&lt;id&gt;, val_&lt;key&gt;_&lt;value&gt;). `platform` is "android" or "desktop":
 * rows marked only for the other one are left out.
 */
public final class ManifestLoader {
    private ManifestLoader() {}

    public static GameManifest load(String json, String platform) {
        Map<String, Object> o = MiniJson.parseObject(json);
        GameManifest m = new GameManifest();
        m.id = str(o, "id", "");
        if (m.id.isEmpty()) throw new IllegalArgumentException("manifest: no id");
        m.brand = str(o, "brand", m.id);
        m.version = str(o, "version", "");
        m.perfTag = str(o, "perfTag", "");
        Map<String, Object> ini = map(o.get("ini"));
        m.iniName = str(ini, "name", m.id + "_settings.ini");
        m.envPrefix = str(ini, "envPrefix", m.id.toUpperCase(Locale.ROOT) + "_");
        m.iniEnv = str(ini, "env", m.id.toUpperCase(Locale.ROOT) + "_SETTINGS");
        m.theme = theme(m, map(o.get("theme")));
        m.padA = color(map(o.get("theme")), "padA", GameTheme.PAD_A);
        m.padB = color(map(o.get("theme")), "padB", GameTheme.PAD_B);
        Map<String, Object> art = map(o.get("art"));
        m.artVideo = str(art, "video", "");
        m.artImage = str(art, "image", "");
        m.artLogo = str(art, "logo", "");
        for (Object t : list(o.get("title"))) m.title.add(String.valueOf(t));
        m.files = map(o.get("files"));
        addText(m, "publisher", o.get("publisher"));
        addText(m, "subtitle", o.get("subtitle"));
        m.publisher = TextBundleEn.en(o.get("publisher"));

        // Words shared by the choices' labels ("off", "high"...).
        Map<String, Object> words = map(o.get("words"));

        // ---- Game settings tabs ----
        for (Object t : list(o.get("tabs"))) {
            Map<String, Object> tab = map(t);
            addTab(m, tab, platform, words, true);
            if (tab.containsKey("preset")) m.presetKey = str(tab, "preset", "");
        }
        Map<String, Object> drivers = map(o.get("drivers"));
        // Android only: the drivers are libadrenotools' (Adreno), the desktop build has the system's.
        if (MiniJson.bool(drivers, "enabled", false) && "android".equals(platform)) addDrivers(m, drivers, platform, words);
        for (Map.Entry<String, Object> e : map(o.get("presets")).entrySet()) {
            Map<String, String> p = new java.util.LinkedHashMap<>();
            for (Map.Entry<String, Object> v : map(e.getValue()).entrySet()) p.put(v.getKey(), scalar(v.getValue()));
            m.presets.put(e.getKey(), p);
        }

        // ---- Controls (touch) and About tabs ----
        Map<String, Object> touch = map(o.get("touch"));
        if (!touch.isEmpty()) {
            Map<String, Object> tab = new java.util.LinkedHashMap<>(map(touch.get("tab")));
            tab.put("rows", touch.get("options"));
            addTab(m, tab, platform, words, false);
            for (Object a : list(touch.get("actions"))) {
                Map<String, Object> am = map(a);
                GameManifest.TouchAction ta = new GameManifest.TouchAction();
                ta.id = str(am, "id", "");
                ta.label = str(am, "label", ta.id);
                ta.color = str(am, "color", "#ffffff");
                ta.system = str(am, "system", "");
                for (Object b : list(am.get("buttons"))) ta.buttons.add(String.valueOf(b));
                m.touchActions.add(ta);
                addText(m, "touch_action_" + ta.id, am.get("label"));
            }
            // The layouts' and the colour schemes' names (the editor's Layout and Style lists): touch_preset_<id>, touch_scheme_<id>.
            for (Object p : list(touch.get("presets"))) {
                Map<String, Object> pm = map(p);
                addText(m, "touch_preset_" + str(pm, "id", ""), pm.get("name"));
            }
            for (Object p : list(touch.get("schemes"))) {
                Map<String, Object> pm = map(p);
                addText(m, "touch_scheme_" + str(pm, "id", ""), pm.get("name"));
            }
            m.touchPresets = touch;
        }
        if (o.containsKey("about")) addTab(m, map(o.get("about")), platform, words, false);

        // ---- Home, pause, channels, stats ----
        m.homeLayout = str(o, "homeLayout", "left");
        for (Object i : list(o.get("home"))) {
            Map<String, Object> im = map(i);
            String key = str(im, "key", "");
            addText(m, GameManifest.homeText(key), im.get("label"));
            m.home.add(new GameManifest.Item(key, str(im, "icon", ""), str(im, "hint", ""), ""));
        }
        Map<String, Object> pause = map(o.get("pause"));
        addText(m, "pause_title", pause.get("title"));
        addText(m, "pause_pill", pause.get("pill"));
        m.pauseBack = str(pause, "back", "continue");
        for (Object i : list(pause.get("items"))) {
            Map<String, Object> im = map(i);
            String key = str(im, "key", "");
            addText(m, GameManifest.pauseText(key), im.get("label"));
            m.pause.add(new GameManifest.Item(key, str(im, "icon", ""), str(im, "hint", ""), str(im, "when", "")));
        }
        for (Object k : list(pause.get("info"))) m.pauseInfo.add(String.valueOf(k));
        Map<String, Object> ch = map(o.get("channels"));
        addText(m, "channels_caption", ch.get("caption"));
        for (Object c : list(ch.get("items"))) {
            Map<String, Object> cm = map(c);
            GameManifest.Channel x = new GameManifest.Channel();
            x.name = str(cm, "name", "");
            x.handle = str(cm, "handle", "");
            x.url = str(cm, "url", "");
            x.image = str(cm, "image", "");
            x.credit = str(cm, "credit", "");
            if (!x.name.isEmpty() && !x.url.isEmpty() && m.channels.size() < 4) m.channels.add(x);
        }
        for (Object s : list(o.get("stats"))) {
            Map<String, Object> sm = map(s);
            GameManifest.Stat st = new GameManifest.Stat();
            st.id = str(sm, "id", "");
            st.kind = str(sm, "kind", "gauge");
            st.unit = str(sm, "unit", "");
            addText(m, "stat_" + st.id, sm.get("label"));
            m.stats.add(st);
        }
        addText(m, "files_needs", m.files.get("needs"));
        // ---- Diagnostics and the optional feedback report ----
        Map<String, Object> diag = map(o.get("diagnostics"));
        for (Object l : list(diag.get("logs"))) m.diagLogs.add(String.valueOf(l));
        for (Object t : list(diag.get("logTags"))) m.diagTags.add(String.valueOf(t));
        if (!m.perfTag.isEmpty() && !m.diagTags.contains(m.perfTag)) m.diagTags.add(m.perfTag);
        Map<String, Object> fb = map(o.get("feedback"));
        m.feedbackEndpoint = str(fb, "endpoint", "").trim();
        m.feedbackEmail = str(fb, "email", "").trim();
        // The Restore defaults row every tab ends with.
        addText(m, "opt_reset", map("en", "Restore defaults", "pt-BR", "Restaurar padrões"));
        addText(m, "opt_reset_sub", map("en", "Put every option of this tab back to its default.",
                "pt-BR", "Volta todas as opções desta aba ao padrão."));
        return m;
    }

    // ---- Theme ----

    private static GameTheme theme(GameManifest m, Map<String, Object> t) {
        GameTheme d = GameTheme.dmc();  // a colour the JSON leaves out is the DMC family's
        return new GameTheme(m.id, m.brand, color(t, "bg", d.bg), color(t, "side", d.side), color(t, "surface", d.surface),
                color(t, "surface2", d.surface2), color(t, "line", d.line), color(t, "fg", d.fg), color(t, "dim", d.dim),
                color(t, "accent", d.accent), color(t, "accentFg", d.accentFg), color(t, "focus", d.focus),
                color(t, "warn", d.warn), color(t, "danger", d.danger),
                (float) MiniJson.num(t, "rSm", d.rSm), (float) MiniJson.num(t, "rMd", d.rMd), (float) MiniJson.num(t, "rLg", d.rLg),
                MiniJson.bool(t, "upperTitle", d.upperTitle), (float) MiniJson.num(t, "titleSpacing", d.titleSpacing),
                color(t, "selA", d.selA), color(t, "selB", d.selB), color(t, "selC", d.selC), color(t, "bar", d.bar), color(t, "ok", d.ok));
    }

    /** "#rrggbb" or "#aarrggbb" as an ARGB int. */
    public static int parseColor(String s) {
        String h = s.startsWith("#") ? s.substring(1) : s;
        long v = Long.parseLong(h, 16);
        return h.length() <= 6 ? (int) (0xFF000000L | v) : (int) v;
    }

    private static int color(Map<String, Object> t, String key, int def) {
        Object v = t.get(key);
        return v instanceof String ? parseColor((String) v) : def;
    }

    // ---- Tabs and rows ----

    private static void addTab(GameManifest m, Map<String, Object> tab, String platform, Map<String, Object> words, boolean gameProps) {
        String id = str(tab, "id", "");
        addText(m, "tab_" + id, tab.get("name"));
        addText(m, "tab_" + id + "_sub", tab.get("sub"));
        TabSpec spec = new TabSpec(id, str(tab, "icon", "info"));
        List<String> keys = new ArrayList<>();
        for (Object r : list(tab.get("rows"))) {
            Map<String, Object> rm = map(r);
            String only = str(rm, "only", "");
            if (!only.isEmpty() && !only.equals(platform)) continue;
            GameManifest.Row row = row(m, rm, words);
            row.tab = id;
            m.rows.put(row.key, row);
            keys.add(row.key);
            OptionSpec spec1 = spec(m, row, gameProps);
            spec.add(spec1);
        }
        boolean hasSetting = false;
        for (String k : keys) if (m.rows.get(k).isSetting()) hasSetting = true;
        if (hasSetting) {
            // Restore defaults is there whenever one of the tab's settings is (in the pause menu, only the live ones are).
            OptionSpec reset = OptionSpec.action("reset", "rotate-ccw", "restore");
            boolean anyInGame = false;
            for (OptionSpec o : spec.rows) if (o.kind != OptionsEngine.Kind.ACTION && o.kind != OptionsEngine.Kind.INFO && !"home".equals(o.when)) anyInGame = true;
            if (!anyInGame) reset.when("home");
            spec.add(reset);
        }
        m.tabRows.put(id, keys);
        m.tabs.add(spec);
    }

    // ---- GPU drivers (the "drivers" section) ----

    /** The rows of the Driver tab, in order: {key, type, icon, caption (actions)}; the key of the first is the section's "key". */
    private static final String[][] DRIVER_ROWS = {
        {"", "choice", "memory-stick", ""}, {"driver_status", "info", "", ""}, {"driver_retry", "action", "refresh-cw", "retry"},
        {"driver_hint", "info", "", ""}, {"driver_download", "action", "download", "download"}, {"driver_import", "action", "upload", "import"},
        {"driver_installed", "action", "cpu", "view"}, {"driver_delete", "action", "trash-2", "delete"}};

    /** Adds the Driver tab and the texts of the "drivers" section: drivers.text entries become drv_<name>, the row labels opt_<key>. */
    private static void addDrivers(GameManifest m, Map<String, Object> dr, String platform, Map<String, Object> words) {
        GameManifest.Drivers d = new GameManifest.Drivers();
        d.key = str(dr, "key", "vk_driver");
        d.dir = str(dr, "dir", "gpu_drivers");
        d.requires = str(dr, "requires", "qualcomm");
        d.maxPackageMb = (int) MiniJson.num(dr, "maxPackageMB", 200);
        d.recommended = TextBundleEn.en(map(dr.get("recommended")).get("value"));
        Map<String, Object> text = map(dr.get("text"));
        // Every text is reachable as drv_<name> (the dialogs); the captions of the action rows as cap_<name>.
        for (Map.Entry<String, Object> e : text.entrySet()) addText(m, "drv_" + e.getKey(), e.getValue());
        addText(m, "cap_download", text.get("cap_download"));
        addText(m, "cap_retry", text.get("cap_retry"));
        int n = 0;
        for (Object s : list(dr.get("catalog"))) {
            Map<String, Object> sm = map(s);
            String repo = str(sm, "repo", "");
            if (repo.isEmpty()) continue;
            String note = "drv_note_" + n++;
            addText(m, note, sm.get("note"));
            d.catalog.add(new String[] {repo, str(sm, "title", repo), note});
        }
        Map<String, Object> tab = new java.util.LinkedHashMap<>();
        tab.put("id", str(dr, "tab", "driver"));
        tab.put("icon", str(dr, "icon", "memory-stick"));
        tab.put("name", text.get("tab"));
        tab.put("sub", text.get("tab_sub"));
        List<Object> rows = new ArrayList<>();
        for (String[] spec : DRIVER_ROWS) {
            String key = spec[0].isEmpty() ? d.key : spec[0];
            if (key.equals("driver_hint") && d.recommended.isEmpty()) continue;
            String role = spec[0].isEmpty() ? "select" : spec[0].substring("driver_".length());
            Map<String, Object> r = new java.util.LinkedHashMap<>();
            r.put("key", key);
            r.put("type", spec[1]);
            r.put("label", text.get(role));
            r.put("sub", text.get(role + "_sub"));
            if (!spec[2].isEmpty()) r.put("icon", spec[2]);
            if (!spec[3].isEmpty()) r.put("caption", spec[3]);
            if (spec[1].equals("choice")) {
                r.put("dynamic", Boolean.TRUE);
                r.put("control", "select");
                r.put("restart", Boolean.TRUE);
                r.put("def", "");
            }
            rows.add(r);
        }
        tab.put("rows", rows);
        addTab(m, tab, platform, words, true);
        m.drivers = d;
    }

    private static GameManifest.Row row(GameManifest m, Map<String, Object> rm, Map<String, Object> words) {
        GameManifest.Row r = new GameManifest.Row();
        r.key = str(rm, "key", "");
        r.type = str(rm, "type", "info");
        r.store = str(rm, "store", "ini");
        r.live = MiniJson.bool(rm, "live", false);
        r.restart = MiniJson.bool(rm, "restart", false);
        r.experimental = MiniJson.bool(rm, "experimental", false);
        r.signed = MiniJson.bool(rm, "signed", false);
        r.only = str(rm, "only", "");
        r.when = str(rm, "when", "");
        r.icon = str(rm, "icon", "");
        r.caption = str(rm, "caption", "open");
        r.url = str(rm, "url", "");
        r.dynamic = MiniJson.bool(rm, "dynamic", false);
        r.control = str(rm, "control", "");
        List<Object> cards = list(rm.get("cards"));
        for (int i = 0; i < cards.size(); ++i) {
            Map<String, Object> c = map(cards.get(i));
            r.cardIcons.add(str(c, "icon", ""));
            addText(m, "card_" + r.key + "_" + i, c.get("sub"));
        }
        r.fmt = str(rm, "fmt", "{v}");
        r.mul = MiniJson.num(rm, "mul", 1);
        r.dec = rm.containsKey("dec") ? (int) MiniJson.num(rm, "dec", 0) : (r.mul != 1 ? 0 : -1);
        addText(m, "opt_" + r.key, rm.get("label"));
        addText(m, "opt_" + r.key + "_sub", rm.get("sub"));
        for (Object s : list(rm.get("soon"))) r.soon.add(String.valueOf(s));
        Object def = rm.get("def"), androidDef = rm.get("androidDef");
        if (r.isBool()) {
            r.def = Boolean.TRUE.equals(def) ? "true" : "false";
        } else if (def != null) {
            r.def = scalar(def);
        }
        if (androidDef != null) r.androidDef = scalar(androidDef);
        // `map` entries of a number: the text shown instead of the formatted one ("0" -> "none").
        for (Map.Entry<String, Object> e : map(rm.get("map")).entrySet()) {
            Map<String, String> t = new java.util.LinkedHashMap<>();
            Object v = e.getValue();
            if (v instanceof Map) for (Map.Entry<String, Object> x : map(v).entrySet()) t.put(x.getKey(), String.valueOf(x.getValue()));
            else t.put("en", String.valueOf(v));
            r.map.put(canon(e.getKey()), t);
        }
        switch (r.type) {
            case "choice": {
                Map<String, Object> labels = map(rm.get("labels"));
                for (Object v : list(rm.get("vals"))) {
                    String value = String.valueOf(v);
                    if (r.soon.contains(value)) continue;  // not in the game yet: not offered
                    r.vals.add(value);
                    Object label = labels.get(value);
                    if (label == null) label = words.get(value);
                    if (label == null) label = nice(value);
                    addText(m, valName(r.key, value), label);
                }
                if (r.def.isEmpty() && !r.vals.isEmpty()) r.def = r.vals.get(0);
                break;
            }
            case "stepper": {
                List<Object> steps = list(rm.get("steps"));
                r.steps = new double[steps.size()];
                for (int i = 0; i < r.steps.length; ++i) r.steps[i] = ((Number) steps.get(i)).doubleValue();
                for (double s : r.steps) {
                    String value = numText(s);
                    r.vals.add(value);
                    m.texts.put(valName(r.key, value), "en", format(r, s, "en"));
                    if (!mapTexts(r, value).isEmpty()) m.texts.put(valName(r.key, value), "pt-BR", format(r, s, "pt-BR"));
                }
                if (r.def.isEmpty() && r.steps.length > 0) r.def = numText(r.steps[0]);
                break;
            }
            case "range":
                r.min = (int) MiniJson.num(rm, "min", 0);
                r.max = (int) MiniJson.num(rm, "max", 100);
                r.step = (int) MiniJson.num(rm, "step", 1);
                if (r.def.isEmpty()) r.def = String.valueOf(r.min);
                break;
            default:
                break;
        }
        return r;
    }

    private static Map<String, String> mapTexts(GameManifest.Row r, String value) {
        Map<String, String> t = r.map.get(value);
        return t == null ? new java.util.LinkedHashMap<String, String>() : t;
    }

    private static OptionSpec spec(GameManifest m, GameManifest.Row r, boolean gameProps) {
        OptionSpec s;
        switch (r.type) {
            case "toggle": s = OptionSpec.bool(r.key).def(r.def.equals("true") ? "1" : "0"); break;
            case "choice": case "stepper": {
                OptionSpec.Choice[] cs = new OptionSpec.Choice[r.vals.size()];
                for (int i = 0; i < cs.length; ++i) cs[i] = OptionSpec.c(r.vals.get(i), "@" + valName(r.key, r.vals.get(i)));
                s = OptionSpec.choice(r.key, cs).def(r.defaultFor("android"));
                break;
            }
            case "range": {
                String unit = r.fmt.startsWith("{v}") ? r.fmt.substring(3) : "";
                s = OptionSpec.range(r.key, r.min, r.max, r.step, unit).def(r.def);
                break;
            }
            case "action": s = OptionSpec.action(r.key, r.icon, r.caption); break;
            default: s = OptionSpec.info(r.key); break;
        }
        if (r.dynamic) s.dynamic();
        if (r.control.equals("select")) s.select();
        if (r.control.equals("cards") && !r.cardIcons.isEmpty()) {
            OptionSpec.Card[] cs = new OptionSpec.Card[r.cardIcons.size()];
            for (int i = 0; i < cs.length; ++i) cs[i] = new OptionSpec.Card(r.cardIcons.get(i), cardSubToken(r.key, i));
            s.cards(cs);
        }
        if (!r.icon.isEmpty() && r.type.equals("choice")) s.icon(r.icon);
        if (r.restart) s.restart();
        if (r.experimental) s.experimental();
        // In the pause menu only the rows that apply while playing are there.
        String when = r.when;
        if (gameProps && !r.live && when.isEmpty()) when = "home";
        if (!when.isEmpty()) s.when(when);
        return s;
    }

    /** The text token of the second line of a card of a "cards" row (the manifest's card_&lt;key&gt;_&lt;i&gt;). */
    public static String cardSubToken(String key, int index) { return "@card_" + key + "_" + index; }

    // ---- Number text and format templates ----

    /** A number as its stored text: whole numbers without a point, the rest shortest (0.67, -0.5). */
    public static String numText(double v) {
        if (v == Math.rint(v) && Math.abs(v) < 1e12) return String.valueOf((long) v);
        String s = String.format(Locale.ROOT, "%.4f", v);
        while (s.endsWith("0")) s = s.substring(0, s.length() - 1);
        return s.endsWith(".") ? s.substring(0, s.length() - 1) : s;
    }

    /** The canonical text of a stored number ("1.0" -> "1"); other text unchanged. */
    public static String canon(String raw) {
        try {
            return numText(Double.parseDouble(raw.trim()));
        } catch (NumberFormatException e) {
            return raw;
        }
    }

    /** The shown text of a number: the row's map entry for the language, else its template. */
    public static String format(GameManifest.Row r, double v, String lang) {
        Map<String, String> special = r.map.get(numText(v));
        if (special != null) {
            String l = lang.toLowerCase(Locale.ROOT);
            for (Map.Entry<String, String> e : special.entrySet()) if (e.getKey().toLowerCase(Locale.ROOT).equals(l)) return e.getValue();
            String en = special.get("en");
            if (en != null) return en;
        }
        double x = v * r.mul;
        String num;
        if (r.dec >= 0) num = String.format(Locale.ROOT, "%." + r.dec + "f", x);
        else num = numText(x);
        if (r.signed && x > 0) num = "+" + num;
        return r.fmt.replace("{v}", num);
    }

    public static String valName(String key, String value) {
        StringBuilder b = new StringBuilder("val_").append(key).append('_');
        for (char c : value.toCharArray()) {
            if (Character.isLetterOrDigit(c) && c < 128 || c == '_') b.append(c);
            else if (c == '-') b.append('m');
            else if (c == '.') b.append('p');
            else b.append('_');
        }
        return b.toString();
    }

    static String nice(String v) {
        String s = v.replace('_', ' ');
        return s.isEmpty() ? s : Character.toUpperCase(s.charAt(0)) + s.substring(1);
    }

    // ---- i18n text fields ----

    /** A text field: a plain string (English) or {"en": .., "pt-BR": ..}. */
    static void addText(GameManifest m, String name, Object field) {
        if (field instanceof String) m.texts.put(name, "en", (String) field);
        else if (field instanceof Map) for (Map.Entry<String, Object> e : map(field).entrySet()) m.texts.put(name, e.getKey(), String.valueOf(e.getValue()));
    }

    /** The English text of a field. */
    static final class TextBundleEn {
        static String en(Object field) {
            if (field instanceof String) return (String) field;
            if (field instanceof Map) {
                Object e = ((Map<?, ?>) field).get("en");
                return e == null ? "" : String.valueOf(e);
            }
            return "";
        }
    }

    // ---- JSON helpers ----

    @SuppressWarnings("unchecked")
    static Map<String, Object> map(Object o) {
        return o instanceof Map ? (Map<String, Object>) o : new java.util.LinkedHashMap<String, Object>();
    }

    static Map<String, Object> map(String... kv) {
        Map<String, Object> m = new java.util.LinkedHashMap<>();
        for (int i = 0; i + 1 < kv.length; i += 2) m.put(kv[i], kv[i + 1]);
        return m;
    }

    @SuppressWarnings("unchecked")
    static List<Object> list(Object o) {
        return o instanceof List ? (List<Object>) o : new ArrayList<Object>();
    }

    static String str(Map<String, Object> m, String key, String def) { return MiniJson.str(m, key, def); }

    /** A JSON scalar as the text a settings file holds: numbers shortest, booleans true / false. */
    static String scalar(Object v) {
        if (v instanceof Number) return numText(((Number) v).doubleValue());
        return String.valueOf(v);
    }
}
