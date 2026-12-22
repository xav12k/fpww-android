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
        web = new WebView(this);
        web.setBackgroundColor(0xFF000000);
        web.getSettings().setJavaScriptEnabled(true);
        web.getSettings().setAllowFileAccess(true);
        web.getSettings().setTextZoom(100);
        web.setVerticalScrollBarEnabled(false);
        web.setHorizontalScrollBarEnabled(false);
        web.addJavascriptInterface(new Bridge(), "Android");
        web.loadUrl("file:///android_asset/launcher/index.html");
        setContentView(web);
        hideBars();
    }

    @Override protected void onResume() {
        super.onResume();
        if (!gamePath.isEmpty() && !isGame(new File(gamePath))) gamePath = "";
        if (gamePath.isEmpty()) scan();
        push();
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
    private void push() { js("window.setState&&setState(" + state() + ")"); }
    private void say(String s) { js("window.say&&say(" + JSONObject.quote(s) + ")"); }

    private String state() {
        JSONObject o = new JSONObject();
        try {
            o.put("found", !gamePath.isEmpty());
            o.put("path", gamePath);
            o.put("access", access());
            o.put("scanning", scanning);
            o.put("res", prefs.getInt("lines", 720) + "p");
            o.put("meter", prefs.getBoolean("meter", true) ? "On" : "Off");
            o.put("touch", prefs.getString("touch", "auto"));
            o.put("opacity", prefs.getInt("opacity", 70) + "%");
            o.put("padsize", prefs.getInt("padsize", 100) + "%");
            o.put("ver", getPackageManager().getPackageInfo(getPackageName(), 0).versionName);
        } catch (Exception ignored) { }
        return o.toString();
    }

    private static int next(int[] all, int now) {
        for (int i = 0; i < all.length; i++) if (all[i] > now) return all[i];
        return all[0];
    }

    final class Bridge {
        @JavascriptInterface public String getState() { return state(); }
        @JavascriptInterface public void play() { ui.post(Launcher.this::play); }
        @JavascriptInterface public void findGame() { ui.post(() -> { if (!access()) askAccess(); else { gamePath = ""; scan(); push(); } }); }
        @JavascriptInterface public String cycle(String k) {
            SharedPreferences.Editor e = prefs.edit();
            switch (k) {
                case "res": e.putInt("lines", next(new int[] {540, 720, 900, 1080}, prefs.getInt("lines", 720))); break;
                case "meter": e.putBoolean("meter", !prefs.getBoolean("meter", true)); break;
                case "touch": { String t = prefs.getString("touch", "auto"); e.putString("touch", t.equals("auto") ? "on" : t.equals("on") ? "off" : "auto"); break; }
                case "opacity": e.putInt("opacity", next(new int[] {30, 50, 70, 85, 100}, prefs.getInt("opacity", 70))); break;
                case "padsize": e.putInt("padsize", next(new int[] {80, 90, 100, 110, 120}, prefs.getInt("padsize", 100))); break;
                default: return state();
            }
            e.commit();
            return state();
        }
        @JavascriptInterface public void copyLog() { ui.post(Launcher.this::copyLog); }
        @JavascriptInterface public void saveLog() { ui.post(Launcher.this::saveLog); }
        @JavascriptInterface public void openUrl(String u) { ui.post(() -> { try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(u))); } catch (Exception ignored) { } }); }
        @JavascriptInterface public void quit() { ui.post(Launcher.this::finish); }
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
        int lines = prefs.getInt("lines", 720);
        File env = new File(dataDir(), "env.txt");
        try (FileWriter w = new FileWriter(env)) {
            w.write("# written by the launcher at each start; your own lines go into env_user.txt\n");
            w.write("USF_SCREEN=" + (lines * 16 / 9 / 2 * 2) + "x" + lines + "\n");
        } catch (IOException e) { say("Cannot write the settings: " + e.getMessage()); return; }
        startActivity(new Intent(this, GameActivity.class).putExtra("game", gamePath).putExtra("data", dataDir().getAbsolutePath()));
    }

    /* ---- the log of the last run ---- */
    private String log() {
        StringBuilder s = new StringBuilder("Fire Pro Wrestling World for Android\n" + Build.MANUFACTURER + " " + Build.MODEL + ", Android "
                + Build.VERSION.RELEASE + ", " + (Build.VERSION.SDK_INT >= 31 ? Build.SOC_MODEL : Build.HARDWARE) + "\n" + state() + "\n\n");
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
            ContentValues v = new ContentValues();
            v.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
            v.put(MediaStore.MediaColumns.MIME_TYPE, "text/plain");
            v.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS);
            Uri u = getContentResolver().insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
            try (OutputStream o = getContentResolver().openOutputStream(u)) { o.write(s); }
            say("Saved in Download: " + name);
        } catch (Exception e) {
            try (FileOutputStream o = new FileOutputStream(new File(dataDir(), "fpww_log.txt"))) { o.write(log().getBytes(StandardCharsets.UTF_8)); say("Saved in the app's data folder"); }
            catch (IOException x) { say("Could not save the log: " + x.getMessage()); }
        }
    }

    @Override public boolean onKeyDown(int c, KeyEvent e) {
        String k = c == KeyEvent.KEYCODE_DPAD_LEFT ? "left" : c == KeyEvent.KEYCODE_DPAD_RIGHT ? "right" : c == KeyEvent.KEYCODE_DPAD_UP ? "up"
                : c == KeyEvent.KEYCODE_DPAD_DOWN ? "down" : c == KeyEvent.KEYCODE_BUTTON_A || c == KeyEvent.KEYCODE_BUTTON_START ? "enter"
                : c == KeyEvent.KEYCODE_BUTTON_B ? "back" : null;
        if (k == null) return super.onKeyDown(c, e);
        js("nav('" + k + "')");
        return true;
    }
    @SuppressWarnings("deprecation")
    @Override public void onBackPressed() { js("nav('back')"); }
}
