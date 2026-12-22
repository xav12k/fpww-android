package com.fpww.volvisionmods;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.HashSet;

/**
 * Updates from this project's GitHub releases. At every start of the launcher it asks for the newest release (not
 * pre-releases or drafts; tag "v1.2.3") and, when that is newer than this app, tells the page: version, size and the
 * release's text as "what's new". The player decides; then the APK is downloaded, checked (size, SHA-256 from GitHub,
 * package name, same signing key as this app) and handed to Android's installer, which asks once more.
 * After an update the first start shows the same text again.
 * What it does not do: install anything without being asked, send anything about the player.
 */
final class Updater {
    static final String REPO = "xav12k/fpww-android";
    private static final long LATER = 20L * 3600 * 1000;      /* "Later" is quiet until about the next day */

    interface Page {
        void update(String json);                             /* {mode: "available" | "news", version, notes, size} */
        void progress(int percent, String text);              /* 0..100; -1: over, text says why */
    }

    private final Activity a;
    private final Page page;
    private final SharedPreferences p;
    private volatile JSONObject found;
    private volatile boolean busy;
    private BroadcastReceiver receiver;

    Updater(Activity a, Page page) {
        this.a = a;
        this.page = page;
        p = a.getSharedPreferences("updates", Context.MODE_PRIVATE);
    }

    static String version(Context c) {
        try { return c.getPackageManager().getPackageInfo(c.getPackageName(), 0).versionName; } catch (Exception e) { return "0"; }
    }

    /** "0.10.2" is newer than "0.9.9"; anything after the numbers ("-beta") does not count */
    static int compare(String x, String y) {
        String[] s = x.replaceFirst("^[vV]", "").split("[^0-9]+"), t = y.replaceFirst("^[vV]", "").split("[^0-9]+");
        for (int i = 0; i < Math.max(s.length, t.length); i++) {
            int u = i < s.length && !s[i].isEmpty() ? Integer.parseInt(s[i]) : 0, v = i < t.length && !t[i].isEmpty() ? Integer.parseInt(t[i]) : 0;
            if (u != v) return u < v ? -1 : 1;
        }
        return 0;
    }

    /** the page is ready: what's new after an update, else a look for a newer release */
    void start() {
        String me = version(a), seen = p.getString("seen", null);
        p.edit().putString("seen", me).apply();
        new File(a.getCacheDir(), "update.apk").delete();
        if (seen != null && compare(me, seen) > 0) {
            new Thread(() -> {
                String notes = p.getString("notes_" + me, "");
                try { if (notes.isEmpty()) notes = get("https://api.github.com/repos/" + REPO + "/releases/tags/v" + me).optString("body"); } catch (Exception ignored) { }
                if (!notes.isEmpty()) send("news", me, notes, 0); else check(false);
            }).start();
            return;
        }
        check(false);
    }

    /** asked: by the player, so every answer is shown */
    void check(boolean asked) {
        new Thread(() -> {
            try {
                JSONObject r = get("https://api.github.com/repos/" + REPO + "/releases/latest");
                String v = r.optString("tag_name").replaceFirst("^[vV]", "");
                JSONObject apk = null;
                JSONArray as = r.optJSONArray("assets");
                for (int i = 0; as != null && i < as.length(); i++) if (as.getJSONObject(i).optString("name").endsWith(".apk")) apk = as.getJSONObject(i);
                if (apk == null || compare(v, version(a)) <= 0) { if (asked) page.progress(-1, "You have the newest version (" + version(a) + ")"); return; }
                if (!apk.optString("browser_download_url").startsWith("https://github.com/" + REPO + "/releases/download/")) throw new IOException("unexpected address");
                apk.put("version", v);
                found = apk;
                String notes = r.optString("body");
                p.edit().putString("notes_" + v, notes).apply();
                if (!asked && v.equals(p.getString("later", "")) && System.currentTimeMillis() - p.getLong("later_at", 0) < LATER) return;
                send("available", v, notes, apk.optLong("size"));
            } catch (Exception e) {
                if (asked) page.progress(-1, "Could not look for updates. Check your internet connection.");
            }
        }).start();
    }

    void later() {
        JSONObject f = found;
        if (f != null) p.edit().putString("later", f.optString("version")).putLong("later_at", System.currentTimeMillis()).apply();
    }

    /** the player pressed "Update": download, check, install */
    void install() {
        JSONObject f = found;
        if (f == null || busy) return;
        if (!a.getPackageManager().canRequestPackageInstalls()) {
            page.progress(-1, "Allow installing for this app, come back and press Update again");
            try { a.startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + a.getPackageName()))); } catch (Exception ignored) { }
            return;
        }
        busy = true;
        new Thread(() -> {
            File apk = new File(a.getCacheDir(), "update.apk");
            try {
                download(f, apk);
                verify(apk);
                page.progress(100, "Opening Android's installer");
                hand(apk);
            } catch (Exception e) {
                apk.delete();
                page.progress(-1, "Update failed: " + e.getMessage());
            }
            busy = false;
        }).start();
    }

    private void send(String mode, String v, String notes, long size) {
        try { page.update(new JSONObject().put("mode", mode).put("version", v).put("notes", notes).put("size", size).toString()); } catch (Exception ignored) { }
    }

    private static HttpURLConnection open(String url) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(10000);
        c.setReadTimeout(20000);
        c.setRequestProperty("User-Agent", REPO);
        if (c.getResponseCode() != 200) throw new IOException("GitHub answered " + c.getResponseCode());
        return c;
    }
    private static JSONObject get(String url) throws Exception {
        HttpURLConnection c = open(url);
        try (InputStream in = c.getInputStream()) {
            ByteArrayOutputStream o = new ByteArrayOutputStream();
            byte[] b = new byte[16384];
            for (int n; (n = in.read(b)) > 0 && o.size() < 4 << 20; ) o.write(b, 0, n);
            return new JSONObject(new String(o.toByteArray(), StandardCharsets.UTF_8));
        } finally { c.disconnect(); }
    }

    private void download(JSONObject f, File to) throws Exception {
        long size = f.optLong("size"), got = 0;
        MessageDigest sha = MessageDigest.getInstance("SHA-256");
        HttpURLConnection c = open(f.getString("browser_download_url"));
        int said = -1;
        try (InputStream in = c.getInputStream(); OutputStream o = new FileOutputStream(to)) {
            byte[] b = new byte[1 << 16];
            for (int n; (n = in.read(b)) > 0; ) {
                o.write(b, 0, n);
                sha.update(b, 0, n);
                got += n;
                int pc = size > 0 ? (int) (got * 99 / size) : 0;
                if (pc != said) { said = pc; page.progress(pc, "Downloading " + pc + "%"); }
            }
        } finally { c.disconnect(); }
        if (got != size) throw new IOException("the download was cut off");
        StringBuilder h = new StringBuilder("sha256:");
        for (byte x : sha.digest()) h.append(String.format("%02x", x));
        String want = f.isNull("digest") ? "" : f.optString("digest");
        if (want.startsWith("sha256:") && !want.equalsIgnoreCase(h.toString())) throw new IOException("the download is damaged");
    }

    private static HashSet<Signature> signers(PackageInfo i) {
        HashSet<Signature> s = new HashSet<>();
        if (i != null && i.signingInfo != null && i.signingInfo.getApkContentsSigners() != null) s.addAll(Arrays.asList(i.signingInfo.getApkContentsSigners()));
        return s;
    }
    private void verify(File apk) throws Exception {
        PackageManager m = a.getPackageManager();
        PackageInfo n = m.getPackageArchiveInfo(apk.getPath(), PackageManager.GET_SIGNING_CERTIFICATES);
        if (n == null || !a.getPackageName().equals(n.packageName)) throw new IOException("this is not an update of this app");
        HashSet<Signature> mine = signers(m.getPackageInfo(a.getPackageName(), PackageManager.GET_SIGNING_CERTIFICATES));
        if (mine.isEmpty() || !mine.equals(signers(n))) throw new IOException("it was not signed by the maker of this app");
    }

    private void hand(File apk) throws Exception {
        PackageInstaller pi = a.getPackageManager().getPackageInstaller();
        PackageInstaller.SessionParams sp = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        sp.setAppPackageName(a.getPackageName());
        sp.setSize(apk.length());
        String action = a.getPackageName() + ".INSTALL";
        listen(action);
        int id = pi.createSession(sp);
        try (PackageInstaller.Session s = pi.openSession(id)) {
            try (InputStream in = new FileInputStream(apk); OutputStream o = s.openWrite("base.apk", 0, apk.length())) {
                byte[] b = new byte[1 << 16];
                for (int n; (n = in.read(b)) > 0; ) o.write(b, 0, n);
                s.fsync(o);
            }
            int fl = PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0);
            s.commit(PendingIntent.getBroadcast(a, id, new Intent(action).setPackage(a.getPackageName()), fl).getIntentSender());
        }
        apk.delete();
    }

    @SuppressWarnings("deprecation")
    private void listen(String action) {
        if (receiver != null) return;
        receiver = new BroadcastReceiver() {
            @Override public void onReceive(Context c, Intent i) {
                int st = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
                if (st == PackageInstaller.STATUS_PENDING_USER_ACTION) {
                    Intent ask = i.getParcelableExtra(Intent.EXTRA_INTENT);
                    if (ask != null) a.startActivity(ask);
                } else if (st == PackageInstaller.STATUS_FAILURE_ABORTED) page.progress(-1, "Update cancelled");
                else if (st != PackageInstaller.STATUS_SUCCESS) page.progress(-1, "Android did not install it: " + i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
            }
        };
        if (Build.VERSION.SDK_INT >= 33) a.registerReceiver(receiver, new IntentFilter(action), Context.RECEIVER_NOT_EXPORTED);
        else a.registerReceiver(receiver, new IntentFilter(action));
    }
    void close() { if (receiver != null) { a.unregisterReceiver(receiver); receiver = null; } }
}
