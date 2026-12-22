package com.fpww.volvisionmods;

import android.content.Context;
import android.net.Uri;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * GPU drivers the player installs (Turnip zips: meta.json + the library), one folder each in files/gpu_drivers. The file
 * "selected" there (folder, then the library's name) is what gpu_driver.c opens; no file: the phone's own driver.
 */
final class Drivers {
    private static File root(Context c) { return new File(c.getFilesDir(), "gpu_drivers"); }
    private static JSONObject meta(File d) {
        try { return new JSONObject(new String(Files.readAllBytes(new File(d, "meta.json").toPath()), StandardCharsets.UTF_8)); }
        catch (Exception e) { return null; }
    }

    static String list(Context c) {
        JSONArray a = new JSONArray();
        try {
            a.put(new JSONObject().put("id", "system").put("name", "System driver").put("info", "Built-in"));
            File[] all = root(c).listFiles(File::isDirectory);
            if (all != null) for (File d : all) {
                JSONObject m = meta(d);
                if (m != null) a.put(new JSONObject().put("id", d.getName()).put("name", m.optString("name", d.getName())).put("info", m.optString("description", "")));
            }
        } catch (Exception ignored) { }
        return a.toString();
    }
    static String selected(Context c) {
        try { return Files.readAllLines(new File(root(c), "selected").toPath()).get(0); } catch (Exception e) { return "system"; }
    }
    static void select(Context c, String id) {
        File sel = new File(root(c), "selected");
        JSONObject m = id.equals("system") ? null : meta(new File(root(c), id));
        new File(root(c), "trial").delete();
        if (m == null) { sel.delete(); return; }
        try { Files.write(sel.toPath(), (id + "\n" + m.optString("libraryName") + "\n").getBytes(StandardCharsets.UTF_8)); } catch (IOException ignored) { }
    }
    private static void wipe(File d) {
        File[] in = d.listFiles();
        if (in != null) for (File f : in) wipe(f);
        d.delete();
    }
    static void delete(Context c, String id) {
        if (id.equals("system") || id.contains("/") || id.startsWith(".")) return;
        if (selected(c).equals(id)) select(c, "system");
        wipe(new File(root(c), id));
    }

    /** null, or what went wrong */
    static String install(Context c, Uri u) {
        File d = new File(root(c), "driver_" + System.currentTimeMillis() / 1000);
        d.mkdirs();
        try (ZipInputStream z = new ZipInputStream(c.getContentResolver().openInputStream(u))) {
            for (ZipEntry e; (e = z.getNextEntry()) != null; ) {
                String n = new File(e.getName()).getName();            /* no folders: the files lie side by side */
                if (!e.isDirectory() && !n.isEmpty()) Files.copy(z, new File(d, n).toPath(), StandardCopyOption.REPLACE_EXISTING);
            }
        } catch (Exception e) { wipe(d); return "This file could not be read"; }
        JSONObject m = meta(d);
        if (m == null || !new File(d, m.optString("libraryName", "?")).isFile()) { wipe(d); return "This is not a GPU driver .zip (no meta.json)"; }
        select(c, d.getName());
        return null;
    }
}
