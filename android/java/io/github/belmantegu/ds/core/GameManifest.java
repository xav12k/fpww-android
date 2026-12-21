package io.github.belmantegu.ds.core;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Everything a game declares as data (pure Java), built from its JSON by ManifestLoader: the theme, the texts,
 * the Options tabs and the data behind them (defaults, presets, which store keeps a value), the home and pause
 * items, the channels, the touch actions and presets, the statistics. A new game is a new JSON.
 */
public final class GameManifest {
    /** One setting as the JSON declares it. */
    public static final class Row {
        public String key, type, store = "ini", tab = "", only = "", when = "", icon = "", caption = "open", url = "", fmt = "{v}";
        public String def = "", androidDef;
        public boolean live, restart, experimental, signed;
        /** A chooser whose values the app supplies at run time (the installed GPU drivers), drawn as a select box with `icon`. */
        public boolean dynamic;
        public String control = "";
        /** control "cards": one icon per value (Lucide name); the second lines are the texts card_&lt;key&gt;_&lt;i&gt;. */
        public List<String> cardIcons = new ArrayList<>();
        public List<String> vals = new ArrayList<>();
        public List<String> soon = new ArrayList<>();
        public double[] steps = new double[0];
        public int min, max, step = 1;
        public double mul = 1;
        public int dec = -1;
        public Map<String, Map<String, String>> map = new LinkedHashMap<>();

        public boolean isNumber() { return type.equals("stepper") || type.equals("range"); }

        public boolean isBool() { return type.equals("toggle"); }

        public boolean isSetting() { return !type.equals("action") && !type.equals("info"); }

        /** The default for a platform ("android" or "desktop"), as the stored text. */
        public String defaultFor(String platform) { return "android".equals(platform) && androidDef != null ? androidDef : def; }
    }

    /**
     * The GPU driver menu (the manifest's "drivers" section): the property that names the driver, where the packages live,
     * the online catalog and what the phone must be. The texts are in the manifest's TextBundle as drv_&lt;name&gt;.
     */
    public static final class Drivers {
        /** The settings-file property (a string row of the Options tab) holding the selected driver's id; "" = the system driver. */
        public String key = "vk_driver";
        /** The folder under the app's external files directory where the game's native loader reads the packages. */
        public String dir = "gpu_drivers";
        /** The hardware the drivers need: "qualcomm" (Adreno). */
        public String requires = "qualcomm";
        public int maxPackageMb = 200;
        /** The short value of the "Recommended" row (the packages that fit), "" when the game has no recommendation. */
        public String recommended = "";
        /** The catalog: {GitHub "owner/name", title, name of the text that is its one-line note}. */
        public final List<String[]> catalog = new ArrayList<>();
    }

    public static final class Channel {
        public String name, handle, url, image, credit;
    }

    /** A touch action: a button the player can press. `buttons` are SDL gamepad button names. */
    public static final class TouchAction {
        public String id, label, color, system = "";
        public List<String> buttons = new ArrayList<>();
    }

    public static final class Stat {
        public String id, kind, unit = "";
    }

    public static final class Item {
        public final String key, icon, hint, when;

        public Item(String key, String icon, String hint, String when) {
            this.key = key;
            this.icon = icon;
            this.hint = hint;
            this.when = when;
        }
    }

    public String id, brand, publisher, iniName, iniEnv, envPrefix, perfTag, version;
    public GameTheme theme;
    public int padA, padB;
    public final TextBundle texts = new TextBundle();
    public final List<TabSpec> tabs = new ArrayList<>();
    public final Map<String, Row> rows = new LinkedHashMap<>();
    public final Map<String, List<String>> tabRows = new LinkedHashMap<>();
    /** The GPU driver menu, or null when the game does not declare one. */
    public Drivers drivers;
    public String presetKey = "";
    public final Map<String, Map<String, String>> presets = new LinkedHashMap<>();
    public String artVideo = "", artImage = "", artLogo = "";
    /** The home screen's layout: "left" (the menu down the left edge, the default) or "split-right" (the menu in a column on the right). */
    public String homeLayout = "left";
    public List<String> title = new ArrayList<>();
    public final List<Item> home = new ArrayList<>(), pause = new ArrayList<>();
    public String pauseBack = "continue";
    public final List<String> pauseInfo = new ArrayList<>();
    public final List<Channel> channels = new ArrayList<>();
    public final List<TouchAction> touchActions = new ArrayList<>();
    public Map<String, Object> touchPresets = new LinkedHashMap<>();
    public final List<Stat> stats = new ArrayList<>();
    public Map<String, Object> files = new LinkedHashMap<>();
    /** Save diagnostics: the game's own log files (names in its files folder) and the Android log tags to collect. */
    public final List<String> diagLogs = new ArrayList<>(), diagTags = new ArrayList<>();
    /** The optional feedback report: an https endpoint (upload) and / or an e-mail address; both empty = save / share only. */
    public String feedbackEndpoint = "", feedbackEmail = "";

    /** The app-level switch that makes the launcher start the game at once (docs/ANDROID.md, "Open game directly"). */
    public static final String AUTOSTART_KEY = "app_autostart";

    /** The row declared for `key`, or null. */
    public Row row(String key) { return rows.get(key); }

    /** The text names of an item list ("home_play", "pause_continue"). */
    public static String homeText(String key) { return "home_" + key; }

    public static String pauseText(String key) { return "pause_" + key; }
}
