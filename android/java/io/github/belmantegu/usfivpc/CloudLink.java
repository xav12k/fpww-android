package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.util.Log;

import br.com.stationz.cloud.StationCloud;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Iterator;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * The game's side of the Station-Z cloud saves (library br.com.stationz.cloud, copied from the StationZ repository's
 * sdk/android/stationz-cloud). LauncherActivity asks the cloud (StationCloudGate, for a result) before the game reads
 * its save; when the player took the cloud's save, this class adds back the achievements of the save that was on the
 * phone: the union of both `achievements/state.json`, each with its earliest unlock time, so restoring an older save
 * never takes an achievement away.
 * What it does not do: talk to the network or to the Station-Z app (the library does), or touch any other file.
 */
final class CloudLink {
    private static final String TAG = "usfiv-cloud";
    /** the achievements store inside the save (SAVE_DIR + SAVE_PATHS in the manifest) */
    private static final String STATE = "achievements/state.json";

    private CloudLink() {}

    /**
     * After a restore: merges the phone's previous `state.json` (from the library's last backup zip) into the
     * restored one. Never throws: a failure only leaves the restored store as it is.
     *
     * @param c   the activity (for the library's backup and the save folder)
     * @param dataDir the game's data folder (Android/data/&lt;package&gt;/files/data), the save's base
     */
    static void mergeAfterRestore(Context c, File dataDir) {
        try {
            File zip = StationCloud.lastBackup(c);
            if (zip == null || !zip.isFile()) return;
            JSONObject before;
            try (ZipFile z = new ZipFile(zip)) {
                ZipEntry e = z.getEntry("save/" + STATE);
                if (e == null) return;
                try (InputStream in = z.getInputStream(e)) { before = new JSONObject(read(in)); }
            }
            File cur = new File(dataDir, STATE);
            JSONObject now = cur.isFile()
                    ? new JSONObject(new String(Files.readAllBytes(cur.toPath()), StandardCharsets.UTF_8))
                    : new JSONObject().put("version", 1).put("unlocked", new JSONObject());
            JSONObject merged = union(now, before);
            File tmp = new File(cur.getPath() + ".tmp");
            //noinspection ResultOfMethodCallIgnored
            cur.getParentFile().mkdirs();
            try (FileOutputStream out = new FileOutputStream(tmp)) {
                out.write(merged.toString(2).getBytes(StandardCharsets.UTF_8));
            }
            if (!tmp.renameTo(cur)) Log.w(TAG, "could not replace " + cur);
            Log.i(TAG, "achievements merged after restore: " + merged.getJSONObject("unlocked").length());
        } catch (Exception e) {
            Log.w(TAG, "merge after restore", e);
        }
    }

    /**
     * The union of two stores: every unlocked id of either, with the earliest time when both have it.
     *
     * @return a new store (`version` of a, `unlocked` merged)
     */
    static JSONObject union(JSONObject a, JSONObject b) throws org.json.JSONException {
        JSONObject ua = a.optJSONObject("unlocked"), ub = b.optJSONObject("unlocked");
        JSONObject out = new JSONObject();
        if (ua != null) for (Iterator<String> it = ua.keys(); it.hasNext(); ) { String k = it.next(); out.put(k, ua.getLong(k)); }
        if (ub != null) for (Iterator<String> it = ub.keys(); it.hasNext(); ) {
            String k = it.next();
            long t = ub.getLong(k);
            out.put(k, out.has(k) ? Math.min(out.getLong(k), t) : t);
        }
        return new JSONObject().put("version", a.optInt("version", 1)).put("unlocked", out);
    }

    private static String read(InputStream in) throws java.io.IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        for (int n; (n = in.read(buf)) > 0; ) b.write(buf, 0, n);
        return b.toString("UTF-8");
    }
}
