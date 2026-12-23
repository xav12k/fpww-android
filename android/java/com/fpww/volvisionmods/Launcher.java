package com.fpww.volvisionmods;

import android.Manifest;
import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentValues;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.MediaStore;
import android.provider.Settings;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebView;
import android.widget.Toast;

import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.FileWriter;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;

/**
 * The home screen: finds the player's game folder (the one with FireProWrestlingW.exe and FireProWrestlingW_Data), keeps
 * the settings and starts GameActivity. The look is a web page (assets/launcher/index.html) that talks to Bridge.
 */
public class Launcher extends Activity {
    static final String PREFS = "fpww";
    private final Handler ui = new Handler(Looper.getMainLooper());
    private WebView web;
    private SharedPreferences prefs;
    private volatile String gamePath = "";
    private volatile boolean scanning;
    /** the public APK (tools/android/build_apk.sh, PUBLIC=1): no game code inside, updates from GitHub. null otherwise */
    private Updater updater;

    private File dataDir() { return new File(getExternalFilesDir(null), "data"); }

    static boolean isGame(File d) {
        return new File(d, "FireProWrestlingW_Data/globalgamemanagers").isFile() && new File(d, "FireProWrestlingW.exe").isFile();
    }

    private boolean access() {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        gamePath = prefs.getString("game", "");
        dataDir().mkdirs();
        if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams l = getWindow().getAttributes();
            l.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(l);
        }
        try (java.io.InputStream in = getAssets().open("public.txt")) {
            updater = new Updater(this, new Updater.Page() {
                @Override public void update(String json) { js("onUpdate(" + json + ")"); }
                @Override public void progress(int percent, String text) { js("onUpdateProgress(" + percent + "," + JSONObject.quote(text) + ")"); }
            });
        } catch (IOException ignored) { }
        web = new WebView(this);
        web.setBackgroundColor(0xFF000000);
        web.getSettings().setJavaScriptEnabled(true);
        web.getSettings().setAllowFileAccess(true);
        web.getSettings().setDomStorageEnabled(true);
        web.getSettings().setTextZoom(100);
        web.setVerticalScrollBarEnabled(false);
        web.setHorizontalScrollBarEnabled(false);
        web.addJavascriptInterface(new Bridge(), "Android");
        web.loadUrl("file:///android_asset/launcher/index.html");
        setContentView(web);
        hideBars();
    }

    @Override protected void onDestroy() { if (updater != null) updater.close(); super.onDestroy(); }

    @Override protected void onResume() {
        super.onResume();
        if (!gamePath.isEmpty() && !isGame(new File(gamePath))) gamePath = "";
        if (gamePath.isEmpty()) scan();
        js("window.onGameExit&&onGameExit()");
    }

    @Override public void onWindowFocusChanged(boolean f) { super.onWindowFocusChanged(f); if (f) hideBars(); }

    @SuppressWarnings("deprecation")
    private void hideBars() {
        if (Build.VERSION.SDK_INT >= 30) {
            getWindow().setDecorFitsSystemWindows(false);
            if (getWindow().getInsetsController() != null) getWindow().getInsetsController().hide(WindowInsets.Type.systemBars());
        } else {
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        }
    }

    /* ---- the game folder ---- */
    private void scan() {
        if (scanning) return;
        scanning = true;
        new Thread(() -> {
            ArrayDeque<File> todo = new ArrayDeque<>();
            ArrayDeque<Integer> depth = new ArrayDeque<>();
            for (File f : getExternalFilesDirs(null)) if (f != null) { todo.add(new File(f, "game")); depth.add(0); }
            File sd = Environment.getExternalStorageDirectory();
            if (access()) {
                for (String s : new String[] {"Download", "Games", "Documents", ""}) { todo.add(new File(sd, s)); depth.add(s.isEmpty() ? 2 : 0); }
                File[] vol = new File("/storage").listFiles();
                if (vol != null) for (File v : vol) if (!v.getName().equals("emulated") && !v.getName().equals("self")) { todo.add(v); depth.add(0); }
            }
            String found = "";
            for (int n = 0; !todo.isEmpty() && n < 6000 && found.isEmpty(); n++) {
                File d = todo.poll();
                int k = depth.poll();
                if (isGame(d)) { found = d.getAbsolutePath(); break; }
                File[] in = k < 4 && !d.getName().startsWith(".") ? d.listFiles(File::isDirectory) : null;
                if (in != null) for (File f : in) if (!f.getPath().endsWith("/Android")) { todo.add(f); depth.add(k + 1); }
            }
            if (!found.isEmpty()) { gamePath = found; prefs.edit().putString("game", found).apply(); }
            scanning = false;
            ui.post(this::push);
        }).start();
    }

    /* ---- the page ---- */
    private void js(String code) { if (web != null) web.post(() -> web.evaluateJavascript(code, null)); }
    private void push() { js("window.onGameStatus&&onGameStatus(" + JSONObject.quote(gameInfo()) + ")"); }
    private void say(String s) { js("window.say&&say(" + JSONObject.quote(s) + ")"); }

    private String gameInfo() {
        JSONObject o = new JSONObject();
        try {
            o.put("chosen", !gamePath.isEmpty());
            o.put("type", "");
            o.put("name", gamePath.isEmpty() ? "" : "Fire Pro Wrestling World");
            o.put("path", gamePath);
            java.util.List<String> dlc = gamePath.isEmpty() ? null : Dlc.of(gamePath, dataDir());
            if (dlc != null) o.put("dlc", new org.json.JSONArray(dlc));
        } catch (Exception ignored) { }
        return o.toString();
    }
    private String version() { try { return getPackageManager().getPackageInfo(getPackageName(), 0).versionName; } catch (Exception e) { return "?"; } }

    /** the settings the page may change: its names, and what is kept */
    private static final String[] SETTINGS = {"preset", "fps", "res", "fpsMeter", "volume", "touch", "vibration", "tsize", "topacity", "fastcode", "compat"};
    static int number(SharedPreferences p, String k, int def) { try { return Integer.parseInt(p.getString("s_" + k, "")); } catch (NumberFormatException e) { return def; } }
    static boolean on(SharedPreferences p, String k, boolean def) { return Boolean.parseBoolean(p.getString("s_" + k, String.valueOf(def))); }

    private File saves() { return new File(dataDir(), "game"); }

    final class Bridge {
        @JavascriptInterface public String getGameInfo() { return gameInfo(); }
        @JavascriptInterface public String getSetupStatus() {
            return "{\"game\":" + !gamePath.isEmpty() + ",\"code\":true,\"graphics\":true}";
        }
        @JavascriptInterface public String getVersion() { return version(); }
        @JavascriptInterface public String getSettings() {
            JSONObject o = new JSONObject();
            try {
                for (String k : SETTINGS) {
                    String v = prefs.getString("s_" + k, null);
                    if (v == null) continue;
                    if (v.equals("true") || v.equals("false")) o.put(k, v.equals("true"));
                    else if (v.matches("[0-9]{1,6}")) o.put(k, Integer.parseInt(v));
                    else o.put(k, v);
                }
            } catch (Exception ignored) { }
            return o.toString();
        }
        @JavascriptInterface public void setSetting(String k, String v) {
            for (String n : SETTINGS) if (n.equals(k)) prefs.edit().putString("s_" + k, v).commit();
        }
        @JavascriptInterface public String getLayout() { return prefs.getString("layout", ""); }
        @JavascriptInterface public void setLayout(String j) { prefs.edit().putString("layout", j).commit(); }
        @JavascriptInterface public String getSaveInfo() {
            File f = new File(saves(), "savedata.dat");
            if (!f.isFile()) return "{\"hasSave\":false}";
            long m = Math.max(0, System.currentTimeMillis() - f.lastModified()) / 60000;
            String ago = m < 60 ? m + " min ago" : m < 2880 ? m / 60 + " h ago" : m / 1440 + " days ago";
            return "{\"hasSave\":true,\"slot\":\"Save data\",\"ago\":\"" + ago + "\"}";
        }
        @JavascriptInterface public void launchGame(String how) { ui.post(Launcher.this::play); }
        @JavascriptInterface public void autoDetect() { ui.post(() -> { if (!access()) askAccess(); else { gamePath = ""; scan(); } }); }
        @JavascriptInterface public void pickFolder() { ui.post(() -> {
            if (!access()) { askAccess(); return; }
            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_FOLDER);
        }); }
        @JavascriptInterface public void addDlc() { ui.post(() -> { if (!access()) askAccess(); else new Thread(Launcher.this::findDlc).start(); }); }
        @JavascriptInterface public void exportSave() { new Thread(Launcher.this::exportSave).start(); }
        @JavascriptInterface public void importSave() { ui.post(() -> startActivityForResult(
                new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_SAVE)); }
        @JavascriptInterface public void installDriver() { ui.post(() -> startActivityForResult(
                new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_DRIVER)); }
        @JavascriptInterface public String getDrivers() { return Drivers.list(Launcher.this); }
        @JavascriptInterface public String getDriver() { return Drivers.selected(Launcher.this); }
        @JavascriptInterface public void setDriver(String id) { Drivers.select(Launcher.this, id); }
        @JavascriptInterface public void deleteDriver(String id) { Drivers.delete(Launcher.this, id); }
        @JavascriptInterface public void clearShaderCache() {
            File[] all = dataDir().listFiles();
            if (all != null) for (File f : all) if (f.getName().endsWith(".dxvk-cache") || f.getName().contains("pipeline")) f.delete();
        }
        @JavascriptInterface public String getLogs() { String s = log(); return s.length() > 40000 ? s.substring(s.length() - 40000) : s; }
        @JavascriptInterface public void clearLogs() { new File(dataDir(), "log.txt").delete(); }
        @JavascriptInterface public String copyText(String t) { ui.post(Launcher.this::copyLog); return "1"; }
        @JavascriptInterface public void saveLog() { ui.post(Launcher.this::saveLog); }
        @JavascriptInterface public void openUrl(String u) { ui.post(() -> { try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(u))); } catch (Exception ignored) { } }); }
        @JavascriptInterface public String updates() { return updater != null ? "1" : ""; }
        @JavascriptInterface public void onLauncherReady() { ui.post(() -> { if (updater != null) updater.start(); }); }
        @JavascriptInterface public void checkUpdate() { if (updater != null) updater.check(true); }
        @JavascriptInterface public void updateNow() { ui.post(() -> { if (updater != null) updater.install(); }); }
        @JavascriptInterface public void updateLater() { if (updater != null) updater.later(); }
        @JavascriptInterface public void quit() { ui.post(Launcher.this::finish); }
    }

    /* ---- files the player picks ---- */
    private static final int PICK_FOLDER = 11, PICK_SAVE = 12, PICK_DRIVER = 13, PICK_DLC = 14;
    @Override protected void onActivityResult(int what, int result, Intent i) {
        super.onActivityResult(what, result, i);
        Uri u = i == null ? null : i.getData();
        if (result != RESULT_OK || u == null) return;
        if (what == PICK_FOLDER) {
            String id = android.provider.DocumentsContract.getTreeDocumentId(u);        /* "primary:Download/x" or "1234-ABCD:x" */
            int c = id.indexOf(':');
            File root = c < 0 || id.startsWith("primary:") ? Environment.getExternalStorageDirectory() : new File("/storage/" + id.substring(0, c));
            File d = new File(root, id.substring(c + 1)), g = isGame(d) ? d : null;
            File[] in = g == null ? d.listFiles(File::isDirectory) : null;                /* the folder above it is fine too */
            if (in != null) for (File f : in) if (isGame(f)) g = f;
            if (g == null) { say("FireProWrestlingW.exe is not in this folder"); return; }
            gamePath = g.getAbsolutePath();
            prefs.edit().putString("game", gamePath).apply();
            push();
        } else if (what == PICK_SAVE) new Thread(() -> importSave(u)).start();
        else if (what == PICK_DLC) new Thread(() -> addDlc(u)).start();
        else if (what == PICK_DRIVER) new Thread(() -> {
            String err = Drivers.install(this, u);
            if (err != null) say(err);
            js("window.onDrivers&&onDrivers(" + JSONObject.quote(Drivers.list(this)) + ")");
        }).start();
    }

    private OutputStream download(String name, String type) throws IOException {
        ContentValues v = new ContentValues();
        v.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
        v.put(MediaStore.MediaColumns.MIME_TYPE, type);
        v.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS);
        Uri u = getContentResolver().insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
        if (u == null) throw new IOException("Download is not writable");
        return getContentResolver().openOutputStream(u);
    }

    /** what the game wrote (saves, edited wrestlers) as a zip in Download */
    private void exportSave() {
        boolean ok = false;
        try (java.util.zip.ZipOutputStream z = new java.util.zip.ZipOutputStream(download("fpww_save.zip", "application/zip"))) {
            ArrayDeque<File> todo = new ArrayDeque<>();
            todo.add(saves());
            int root = saves().getPath().length() + 1;
            while (!todo.isEmpty()) {
                File[] in = todo.poll().listFiles();
                if (in != null) for (File f : in) {
                    if (f.isDirectory()) { todo.add(f); continue; }
                    z.putNextEntry(new java.util.zip.ZipEntry(f.getPath().substring(root)));
                    java.nio.file.Files.copy(f.toPath(), z);
                    z.closeEntry();
                    ok = true;
                }
            }
        } catch (IOException e) { ok = false; }
        js("window.onSaveStatus&&onSaveStatus('export'," + ok + ")");
    }
    private void importSave(Uri u) {
        boolean ok = false;
        String root = saves().getPath() + File.separator;
        try (java.util.zip.ZipInputStream z = new java.util.zip.ZipInputStream(getContentResolver().openInputStream(u))) {
            for (java.util.zip.ZipEntry e; (e = z.getNextEntry()) != null; ) {
                File f = new File(saves(), e.getName());
                if (e.isDirectory() || !f.getCanonicalPath().startsWith(new File(root).getCanonicalPath() + File.separator)) continue;
                f.getParentFile().mkdirs();
                java.nio.file.Files.copy(z, f.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                ok = true;
            }
        } catch (Exception e) { ok = false; }
        js("window.onSaveStatus&&onSaveStatus('import'," + ok + ")");
    }

    /** Steam's list of the player's downloads, kept with our data */
    /** ADD DLC: Steam's list is looked for on the phone; only when it is not there the player picks it */
    private void findDlc() {
        File f = Dlc.find(new File(gamePath.isEmpty() ? "/" : gamePath), Environment.getExternalStorageDirectory());
        if (f != null) try (java.io.InputStream in = new java.io.FileInputStream(f)) { if (addDlc(in)) return; } catch (IOException ignored) { }
        say("Copy " + Dlc.FILE + " from Steam on your PC to the phone, then pick it here");
        ui.post(() -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_DLC));
    }
    private void addDlc(Uri u) {
        try (java.io.InputStream in = getContentResolver().openInputStream(u)) {
            if (!addDlc(in)) say("This is not the Steam file. Pick " + Dlc.FILE);
        } catch (Exception e) { say("Could not read the file"); }
    }
    private boolean addDlc(java.io.InputStream in) throws IOException {
        java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream();
        byte[] b = new byte[8192];
        for (int n; (n = in.read(b)) > 0 && o.size() < 1 << 18; ) o.write(b, 0, n);
        java.util.List<String> l = Dlc.names(new String(o.toByteArray(), StandardCharsets.UTF_8));
        if (l == null) return false;
        try (FileOutputStream f = new FileOutputStream(new File(dataDir(), Dlc.FILE))) { f.write(o.toByteArray()); }
        say(l.isEmpty() ? "No DLC in this Steam list" : l.size() + (l.size() == 1 ? " DLC pack added" : " DLC packs added"));
        push();
        return true;
    }

    private void askAccess() {
        if (Build.VERSION.SDK_INT >= 30) {
            Toast.makeText(this, "Turn on \"Allow access to manage all files\", then come back", Toast.LENGTH_LONG).show();
            try { startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName()))); }
            catch (Exception e) { startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)); }
        } else requestPermissions(new String[] {Manifest.permission.READ_EXTERNAL_STORAGE}, 1);
    }
    @Override public void onRequestPermissionsResult(int c, String[] p, int[] r) { super.onRequestPermissionsResult(c, p, r); scan(); push(); }

    private void play() {
        if (gamePath.isEmpty()) { if (!access()) askAccess(); else { say("Game folder not found. It must hold FireProWrestlingW.exe and FireProWrestlingW_Data."); scan(); } return; }
        String res = prefs.getString("s_res", "1280x720");
        if (!res.matches("[0-9]{3,4}x[0-9]{3,4}")) res = "1280x720";
        File env = new File(dataDir(), "env.txt");
        try (FileWriter w = new FileWriter(env)) {
            w.write("# written by the launcher at each start; your own lines go into env_user.txt\n");
            w.write("USF_SCREEN=" + res + "\nUSF_FPS=" + number(prefs, "fps", 60) + "\nUSF_VOLUME=" + number(prefs, "volume", 100) + "\n");
            String compat = prefs.getString("s_compat", "auto");
            if (!compat.equals("auto")) w.write("USF_GPU_COMPAT=" + (compat.equals("on") ? 1 : 0) + "\n");
            /* (the public APK translates all of the game's code on the phone: without that it would crawl) */
            if (updater == null && !on(prefs, "fastcode", true)) w.write("USF_JIT=0\n");
        } catch (IOException e) { say("Cannot write the settings: " + e.getMessage()); return; }
        startActivity(new Intent(this, GameActivity.class).putExtra("game", gamePath).putExtra("data", dataDir().getAbsolutePath()));
    }

    /* ---- the log of the last run ---- */
    private String log() {
        StringBuilder s = new StringBuilder("Fire Pro Wrestling World for Android\n" + Build.MANUFACTURER + " " + Build.MODEL + ", Android "
                + Build.VERSION.RELEASE + ", " + (Build.VERSION.SDK_INT >= 31 ? Build.SOC_MODEL : Build.HARDWARE) + ", app " + version()
                + "\nresolution " + prefs.getString("s_res", "1280x720") + ", game " + gamePath + "\n\n");
        File f = new File(dataDir(), "log.txt");
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            long n = r.length(), max = 900000;
            r.seek(Math.max(0, n - max));
            byte[] b = new byte[(int) Math.min(n, max)];
            r.readFully(b);
            s.append(new String(b, StandardCharsets.UTF_8));
        } catch (IOException e) { s.append("no log yet: ").append(e.getMessage()); }
        return s.toString();
    }
    private void copyLog() {
        String s = log();
        if (s.length() > 200000) s = s.substring(0, 3000) + "\n...\n" + s.substring(s.length() - 190000);
        ((ClipboardManager) getSystemService(CLIPBOARD_SERVICE)).setPrimaryClip(ClipData.newPlainText("FPWW log", s));
        say("Log copied");
    }
    private void saveLog() {
        try {
            byte[] s = log().getBytes(StandardCharsets.UTF_8);
            String name = "fpww_log.txt";
            try (OutputStream o = download(name, "text/plain")) { o.write(s); }
            say("Saved in Download: " + name);
        } catch (Exception e) {
            try (FileOutputStream o = new FileOutputStream(new File(dataDir(), "fpww_log.txt"))) { o.write(log().getBytes(StandardCharsets.UTF_8)); say("Saved in the app's data folder"); }
            catch (IOException x) { say("Could not save the log: " + x.getMessage()); }
        }
    }

    /** controller buttons as the keys the page knows */
    @Override public boolean onKeyDown(int c, KeyEvent e) {
        String k = c == KeyEvent.KEYCODE_DPAD_LEFT ? "ArrowLeft" : c == KeyEvent.KEYCODE_DPAD_RIGHT ? "ArrowRight" : c == KeyEvent.KEYCODE_DPAD_UP ? "ArrowUp"
                : c == KeyEvent.KEYCODE_DPAD_DOWN ? "ArrowDown" : c == KeyEvent.KEYCODE_BUTTON_A ? "Enter" : c == KeyEvent.KEYCODE_BUTTON_B ? "Escape"
                : c == KeyEvent.KEYCODE_BUTTON_X || c == KeyEvent.KEYCODE_BUTTON_START ? "x" : c == KeyEvent.KEYCODE_BUTTON_Y ? "y"
                : c == KeyEvent.KEYCODE_BUTTON_L1 ? "PageUp" : c == KeyEvent.KEYCODE_BUTTON_R1 ? "PageDown" : null;
        if (k == null) return super.onKeyDown(c, e);
        js("document.dispatchEvent(new KeyboardEvent('keydown',{key:'" + k + "',bubbles:true,cancelable:true}))");
        return true;
    }
    @SuppressWarnings("deprecation")
    @Override public void onBackPressed() { js("window.onBack&&onBack()"); }
}
