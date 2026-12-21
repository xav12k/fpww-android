package io.github.belmantegu.usfivpc;

import android.content.Intent;
import android.net.Uri;
import android.os.Environment;

import io.github.belmantegu.ds.android.Diagnostics;
import io.github.belmantegu.ds.android.DsDialog;
import io.github.belmantegu.ds.android.PerfLog;
import io.github.belmantegu.ds.core.SessionStats;

import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Iterator;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * What the launcher's items do (LauncherMenu.Host), on the main thread: the game folder (the system's folder
 * picker, read where it is, after "access to all files"), JOGAR (GameActivity), SAIR, the button editor, the saves'
 * backup / restore and the diagnostics (the system's file pickers), the achievements (<data>/achievements/state.json,
 * the titles from the runtime's exported conquistas.json) and the statistics (PerfLog:
 * play time, sessions, the last session's average and 1% low), the ONLINE page's texts (TextAsk) and this device's
 * addresses (Online). The settings themselves are written by MenuPages through Settings.java.
 * Slow work (a zip, an OBB) runs on a worker; the result comes back as a message on the screen.
 * What it does not do: draw (LauncherMenu), or touch any file but these.
 */
final class LauncherHost implements LauncherMenu.Host {
    private final LauncherActivity a;
    private boolean busy;

    LauncherHost(LauncherActivity a) { this.a = a; }

    @Override public boolean gameReady() { return a.files.gameReady(); }
    @Override public boolean artBusy() { return a.artBusy(); }
    @Override public String cannotPlay() { return busy ? "…" : a.cannotPlay(); }
    @Override public void play() { a.startGame(); }
    @Override public void quit() { a.finishAffinity(); }

    /** The system's folder picker ("ESCOLHER PASTA", Import again); "access to all files" first. */
    @Override
    public void pickFolder() {
        if (busy) return;
        if (!a.files.storageAllowed()) { a.say(Texts.get(a, "allowShort")); return; }
        // First look for the game's folder by itself (GameFiles.findGame); the system's picker only when none is found.
        busy = true;
        a.say(Texts.get(a, "searching"));
        new Thread(() -> {
            File found = null;
            try { found = GameFiles.findGame(4); } catch (RuntimeException ignored) { /* unreadable storage: the picker */ }
            final File dir = found;
            a.runOnUiThread(() -> {
                busy = false;
                if (dir != null) {
                    a.gameChosen(dir);
                    return;
                }
                a.say(Texts.get(a, "pickInside"));
                try { a.startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), LauncherActivity.PICK_FOLDER); }
                catch (RuntimeException e) { a.alert(String.valueOf(e.getMessage())); }
            });
        }, "find-game").start();
    }

    /** An XAPK's OBB, the first time the home screen shows without the game: extracted into the app, then the art. */
    boolean importFromObbIfPresent() {
        if (busy || a.files.gameReady()) return false;
        final File obb = a.files.findObb();
        if (obb == null) return false;
        work(() -> {
            a.files.unzip(obb, (line, f) -> a.status(Texts.get(a, "busyInstall") + (f >= 0 ? String.format(Locale.ROOT, " %d%%", Math.round(f * 100)) : ""), false));
            if (a.files.gameReady() && !obb.delete()) obb.deleteOnExit();
        }, () -> { if (a.files.gameReady()) a.gameChosen(a.files.gameDir()); else a.makeArt(); });
        return true;
    }

    // ---- The pages' info rows ----

    @Override
    public Map<String, String> info() {
        Map<String, String> o = new HashMap<>();
        boolean ready = a.files.gameReady();
        File dir = a.files.gameDir();
        boolean res = ready && GameFile.isDir(dir, "resource"), ultra = ready && GameFile.isDir(dir, "dlc/04_ae2");
        o.put("name", ready ? dir.getName() : "");
        o.put("ultra", String.valueOf(ultra));
        o.put("version", BuildConfig.VERSION_NAME);
        o.put("gamever", !ready ? "—" : ultra ? "ULTRA 1.05" : "ARCADE EDITION");
        String root = Environment.getExternalStorageDirectory().getPath() + "/";
        o.put("f_dir", !ready ? MenuText.get(a, "none") : dir.getPath().startsWith(root) ? dir.getPath().substring(root.length()) : dir.getName());
        o.put("f_exe", MenuText.get(a, ready ? "yes" : "no"));
        o.put("f_res", MenuText.get(a, res ? "yes" : "no"));
        o.put("f_ultra", MenuText.get(a, ultra ? "yes" : "no"));
        o.put("f_edition", !ready ? "—" : MenuText.get(a, "ed_" + GameFiles.edition(dir)));
        long[] t = {0, 0};
        walk(a.files.saveDir(), t);
        o.put("savedir", (t[0] == 0 ? Texts.get(a, "savesNone") : Texts.f(a, "savesSummary", (int) t[0], t[1] / 1024.0)).toUpperCase(Locale.ROOT));
        long pt = PerfLog.playTime(a);
        List<SessionStats.Session> hist = PerfLog.history(a);
        SessionStats.Session last = hist.isEmpty() ? null : hist.get(hist.size() - 1);
        o.put("s_time", String.format(Locale.ROOT, "%d h %02d", pt / 3600, pt / 60 % 60));
        o.put("s_sessions", String.valueOf(PerfLog.sessions(a)));
        o.put("s_avg", last != null && last.hasFrames() ? String.format(Locale.ROOT, "%.1f", last.avg) : "—");
        o.put("s_low", last != null && last.hasFrames() ? String.format(Locale.ROOT, "%.1f", last.low) : "—");
        achievements(o);
        o.put("a_pack", Texts.get(a, AchPack.installed(a.files.saveDir()) ? "achPackYes" : "achPackNo"));
        o.put("netip", Online.shownAddresses(a));
        return o;
    }

    private static void walk(File f, long[] t) {
        File[] kids = f.listFiles();
        if (kids == null) return;
        for (File k : kids) { if (k.isDirectory()) walk(k, t); else { t[0]++; t[1] += k.length(); } }
    }

    /** The runtime's export of the achievements (runtime/src/ach_export.c), where it writes it on Android. */
    private File exported() {
        File[] where = {new File(Environment.getExternalStorageDirectory(), "Documents/Stationz/ultra-street-fighter-iv/conquistas.json"),
                        new File(a.files.saveDir(), "export/conquistas.json")};
        for (File f : where) if (f.canRead()) return f;
        return null;
    }

    private static JSONObject readJson(File f) {
        try (InputStream in = new FileInputStream(f)) {
            return new JSONObject(new String(LauncherActivity.readAll(in), StandardCharsets.UTF_8));
        } catch (Exception e) {
            return null;
        }
    }

    /** a_count "unlocked / all", a_last: the latest one's title (the export's), else its id. */
    private void achievements(Map<String, String> o) {
        JSONObject state = readJson(new File(a.files.saveDir(), "achievements/state.json"));
        JSONObject unlocked = state == null ? null : state.optJSONObject("unlocked");
        int n = unlocked == null ? 0 : unlocked.length();
        String lastId = null;
        long lastT = 0;
        if (unlocked != null) for (Iterator<String> it = unlocked.keys(); it.hasNext(); ) {
            String id = it.next();
            long t = unlocked.optLong(id, 0);
            if (t >= lastT) { lastT = t; lastId = id; }
        }
        File ex = exported();
        JSONObject export = ex == null ? null : readJson(ex);
        org.json.JSONArray all = export == null ? null : export.optJSONArray("conquistas");
        String lastTitle = lastId;
        if (all != null && lastId != null)
            for (int i = 0; i < all.length(); i++) {
                JSONObject c = all.optJSONObject(i);
                if (c != null && lastId.equals(c.optString("id"))) lastTitle = c.optString("titulo", lastId);
            }
        o.put("a_count", all != null ? n + " / " + all.length() : state != null ? String.valueOf(n) : "— / —");
        o.put("a_last", lastTitle == null ? "—" : lastTitle.toUpperCase(Locale.ROOT));
    }

    // ---- Actions (rows of type ACTION) ----

    @Override
    public void action(String key) {
        if (busy) return;
        switch (key) {
            case "edit": a.openEditor(); break;
            case "reset": TouchLayout.reset(a); a.say(Texts.get(a, "layoutReset")); break;
            case "backup":
                if (!a.files.hasSaves()) { a.say(Texts.get(a, "noSaves")); break; }
                create("application/zip", "USFIV-saves-" + new java.text.SimpleDateFormat("yyyy-MM-dd", Locale.US).format(new java.util.Date()) + ".zip",
                        LauncherActivity.EXPORT_SAVES);
                break;
            case "restore": {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/zip");
                i.putExtra(Intent.EXTRA_MIME_TYPES, new String[] {"application/zip", "application/x-zip-compressed", "application/octet-stream"});
                start(i, LauncherActivity.PICK_SAVES);
                break;
            }
            case "a_import": {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/zip");
                i.putExtra(Intent.EXTRA_MIME_TYPES, new String[] {"application/zip", "application/x-zip-compressed", "application/octet-stream"});
                start(i, LauncherActivity.PICK_ACH_PACK);
                break;
            }
            case "diag": create("application/zip", Diagnostics.fileName(a, diagInput()), LauncherActivity.EXPORT_DIAG); break;
            case "a_export":
                if (exported() == null) a.say(Texts.get(a, "achNone"));
                else create("application/json", "conquistas.json", LauncherActivity.EXPORT_ACH);
                break;
            case "f_again": pickFolder(); break;
            case "netname": case "netpeer": TextAsk.row(a, a.art(), key, a::refresh); break;
            default: break;
        }
    }

    private void create(String type, String name, int request) {
        start(new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(type).putExtra(Intent.EXTRA_TITLE, name), request);
    }

    private void start(Intent i, int request) {
        try { a.startActivityForResult(i, request); } catch (RuntimeException e) { a.alert(String.valueOf(e.getMessage())); }
    }

    private Diagnostics.Input diagInput() {
        return Game.diagnostics(a, (a.files.gameReady() ? "ready" : "not found") + " in " + a.files.gameDir().getPath() + " (native launcher)");
    }

    /** A file the player picked or named for an action (from onActivityResult). */
    void picked(int request, Uri uri) {
        switch (request) {
            case LauncherActivity.EXPORT_SAVES: work(() -> a.files.zipSaves(uri), () -> a.say(Texts.get(a, "saved"))); break;
            case LauncherActivity.PICK_SAVES:
                DsDialog.with(a).message(Texts.get(a, "confirmRestore"))
                        .button(Texts.get(a, "restore"), () -> work(() -> a.files.restoreSaves(uri), () -> a.say(Texts.get(a, "restored"))))
                        .button(Texts.get(a, "cancel"), null).show();
                break;
            case LauncherActivity.PICK_ACH_PACK: {
                final int[] icons = new int[1];
                work(() -> icons[0] = AchPack.importZip(a, uri, a.files.saveDir()), () -> a.say(Texts.f(a, "achPackDone", icons[0])));
                break;
            }
            case LauncherActivity.EXPORT_DIAG: {
                final Diagnostics.Input in = diagInput();
                work(() -> { try (OutputStream out = open(uri)) { Diagnostics.writeZip(a, in, "", out); } }, () -> a.say(Texts.get(a, "diagSaved")));
                break;
            }
            case LauncherActivity.EXPORT_ACH: {
                final File src = exported();
                work(() -> { try (OutputStream out = open(uri); InputStream in = new FileInputStream(src)) { out.write(LauncherActivity.readAll(in)); } },
                     () -> a.say(Texts.get(a, "achSaved")));
                break;
            }
            default: break;
        }
    }

    private OutputStream open(Uri uri) throws java.io.IOException {
        OutputStream out = a.getContentResolver().openOutputStream(uri);
        if (out == null) throw new java.io.IOException("cannot write the file");
        return out;
    }

    private interface Task { void run() throws Exception; }

    /** A slow task on a worker; then done (main thread), or the error in a dialog. */
    private void work(Task task, Task done) {
        busy = true;
        new Thread(() -> {
            String error = null;
            try { task.run(); } catch (Exception e) { error = String.valueOf(e.getMessage()); }
            final String message = error;
            a.runOnUiThread(() -> {
                busy = false;
                if (message != null) a.alert(Texts.f(a, "diagFailed", message));
                else try { done.run(); } catch (Exception e) { a.alert(String.valueOf(e.getMessage())); }
                a.refresh();
            });
        }, "launcher-task").start();
    }
}
